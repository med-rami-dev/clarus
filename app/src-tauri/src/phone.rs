// Phone mic over USB.
//
// Android: the engine listens for the Clarus Mic app on port 47811. Over USB,
// Android's own adb tool carries that connection: "adb reverse tcp:47811 tcp:47811"
// makes 127.0.0.1:47811 on the phone lead to this PC. Clarus does not ship adb; it
// uses the one already on the PC (Android Studio, platform-tools, or one you pick).
//
// iPhone: there is no adb. Apple's own USB link (usbmuxd, installed with the Apple
// Devices app or iTunes) can reach a port on the iPhone, and the free iproxy tool
// from libimobiledevice turns that into a port on this PC. Clarus Mic on the iPhone
// listens on port 47813 while it waits for the cable; Clarus connects to it through
// iproxy and passes the connection on to the engine at 127.0.0.1:47811, where it
// counts as USB, so no code is needed. Clarus does not ship iproxy.
use std::collections::{HashMap, HashSet};
use std::io::{Read, Write};
use std::net::{Shutdown, SocketAddr, TcpStream};
use std::path::{Path, PathBuf};
use std::process::{Child, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

use serde_json::{json, Value};
use tauri::{AppHandle, Emitter};

use crate::util::{exe_name, now_ms, on_path, run_tool};

pub const PHONE_PORT: u16 = 47811;
const IPHONE_PORT: u16 = 47813; // Clarus Mic's port on the iPhone
const IPHONE_LOCAL_PORT: u16 = 47813; // iproxy's port on this PC

#[derive(Clone)]
pub struct IproxyTools {
    iproxy: PathBuf,
    idevice_id: PathBuf,
    idevice_info: Option<PathBuf>,
    new_syntax: bool,
}

#[derive(Default)]
struct Inner {
    adb: Option<PathBuf>,
    saved_adb: String,
    reversed: HashSet<String>,
    last: String,
    // iPhone
    tools: Option<IproxyTools>,
    saved_folder: String,
    looked_at: u64,
    proxy: Option<Child>,
    proxy_udid: String,
    names: HashMap<String, String>,
}

/// One running pipe between the iPhone (through iproxy) and the engine
struct Bridge {
    id: u64,
    phone: TcpStream,
    engine: TcpStream,
}

#[derive(Default)]
pub struct PhoneUsb {
    inner: Mutex<Inner>,
    watching: AtomicBool,
    generation: AtomicU64, // bumps on every start, so old timer threads end
    busy: Mutex<()>,
    bridge: Arc<Mutex<Option<Bridge>>>,
    trying: AtomicBool,
}

fn resource_base(app: &AppHandle) -> PathBuf {
    crate::engine::resource(app, &["engine-bin"])
}

pub fn phone_app_file(app: &AppHandle) -> PathBuf {
    resource_base(app).join("phone-app").join("clarus-mic.apk")
}

pub fn adb_works(file: &Path) -> bool {
    if file.as_os_str().is_empty() || !file.exists() {
        return false;
    }
    let r = run_tool(file, &["version"], 5000);
    r.ok && r.stdout.to_lowercase().contains("android debug bridge")
}

fn find_adb(app: &AppHandle, saved: &str) -> Option<PathBuf> {
    let exe = exe_name("adb");
    let mut candidates = vec![PathBuf::from(saved), resource_base(app).join("adb").join(&exe), PathBuf::from(on_path("adb"))];
    let roots = [
        std::env::var("LOCALAPPDATA").ok().map(|l| PathBuf::from(l).join("Android").join("Sdk")),
        std::env::var("ANDROID_HOME").ok().map(PathBuf::from),
        std::env::var("ANDROID_SDK_ROOT").ok().map(PathBuf::from),
    ];
    for root in roots.into_iter().flatten() {
        candidates.push(root.join("platform-tools").join(&exe));
    }
    candidates.into_iter().find(|f| adb_works(f))
}

/// Lines of "adb devices -l": "R5CT123  device product:x model:SM_S911B device:y transport_id:1"
pub fn parse_devices(text: &str) -> Vec<Value> {
    let mut devices = Vec::new();
    for line in text.lines().skip(1) {
        let mut parts = line.split_whitespace();
        let (Some(serial), Some(state)) = (parts.next(), parts.next()) else { continue };
        if serial.starts_with('*') {
            continue;
        }
        let model = parts.find_map(|p| p.strip_prefix("model:")).unwrap_or("").replace('_', " ");
        devices.push(json!({ "serial": serial, "state": state, "model": model }));
    }
    devices
}

/// iproxy 2.x takes "LOCAL:DEVICE -u UDID"; older Windows builds take "LOCAL DEVICE UDID"
pub fn iproxy_tools(folder: &Path) -> Option<IproxyTools> {
    let iproxy = folder.join(exe_name("iproxy"));
    let idevice_id = folder.join(exe_name("idevice_id"));
    if !iproxy.exists() || !idevice_id.exists() {
        return None;
    }
    let help = run_tool(&iproxy, &["-h"], 4000).out.to_uppercase();
    let info = folder.join(exe_name("ideviceinfo"));
    Some(IproxyTools {
        new_syntax: help.contains("LOCAL_PORT:DEVICE_PORT") || help.contains("LOCAL_TCP_PORT:DEVICE_TCP_PORT") || help.contains("[OPTIONS] LOCAL"),
        iproxy,
        idevice_id,
        idevice_info: info.exists().then_some(info),
    })
}

fn find_iproxy(app: &AppHandle, saved_folder: &str) -> Option<IproxyTools> {
    let mut folders = vec![PathBuf::from(saved_folder), resource_base(app).join("libimobiledevice")];
    let found = on_path(&exe_name("iproxy"));
    if !found.is_empty() {
        if let Some(parent) = Path::new(&found).parent() {
            folders.push(parent.to_path_buf());
        }
    }
    folders.into_iter().filter(|f| !f.as_os_str().is_empty()).find_map(|f| iproxy_tools(&f))
}

fn looks_like_udid(s: &str) -> bool {
    s.len() >= 20 && s.chars().all(|c| c.is_ascii_hexdigit() || c == '-')
}

impl PhoneUsb {
    fn adb(&self, args: &[&str], timeout_ms: u64) -> crate::util::ToolOut {
        let adb = self.inner.lock().unwrap().adb.clone();
        match adb {
            Some(adb) => run_tool(adb, args, timeout_ms),
            None => crate::util::ToolOut { ok: false, out: String::new(), stdout: String::new() },
        }
    }

    pub fn adb_found(&self) -> bool {
        self.inner.lock().unwrap().adb.is_some()
    }

    pub fn watch(self: &Arc<Self>, app: &AppHandle, on: bool, saved_adb: String, saved_iproxy: String) {
        {
            let mut i = self.inner.lock().unwrap();
            if saved_adb != i.saved_adb {
                i.saved_adb = saved_adb;
                i.adb = None;
            }
            if saved_iproxy != i.saved_folder {
                i.saved_folder = saved_iproxy;
                i.tools = None;
                i.looked_at = 0;
            }
        }
        if !on {
            let me = self.clone();
            thread::spawn(move || me.stop());
            return;
        }
        {
            let mut i = self.inner.lock().unwrap();
            i.last.clear();
            i.looked_at = 0;
        }
        if !self.watching.swap(true, Ordering::SeqCst) {
            let generation = self.generation.fetch_add(1, Ordering::SeqCst) + 1;
            let (me, app2) = (self.clone(), app.clone());
            thread::spawn(move || {
                while me.watching.load(Ordering::SeqCst) && me.generation.load(Ordering::SeqCst) == generation {
                    me.poll(&app2);
                    thread::sleep(Duration::from_millis(2000));
                }
            });
            let me = self.clone();
            thread::spawn(move || {
                while me.watching.load(Ordering::SeqCst) && me.generation.load(Ordering::SeqCst) == generation {
                    thread::sleep(Duration::from_millis(1500));
                    me.try_iphone_bridge();
                }
            });
        } else {
            let (me, app2) = (self.clone(), app.clone());
            thread::spawn(move || me.poll(&app2));
        }
    }

    pub fn is_watching(&self) -> bool {
        self.watching.load(Ordering::SeqCst)
    }

    /// Asks for a fresh look right away, e.g. after picking adb or iproxy
    pub fn refresh(self: &Arc<Self>, app: &AppHandle) {
        self.inner.lock().unwrap().last.clear();
        if self.is_watching() {
            let (me, app2) = (self.clone(), app.clone());
            thread::spawn(move || me.poll(&app2));
        }
    }

    pub fn use_adb(&self, file: PathBuf) {
        let mut i = self.inner.lock().unwrap();
        i.saved_adb = file.display().to_string();
        i.adb = Some(file);
    }

    pub fn use_iproxy(&self, folder: &Path, tools: IproxyTools) {
        let mut i = self.inner.lock().unwrap();
        i.saved_folder = folder.display().to_string();
        i.tools = Some(tools);
    }

    pub fn install_app(&self, app: &AppHandle, serial: &str) -> Value {
        if !self.adb_found() {
            return json!({ "ok": false, "message": "adb not found" });
        }
        let apk = phone_app_file(app);
        if !apk.exists() {
            return json!({ "ok": false, "message": "The app file is not included in this copy of Clarus." });
        }
        let apk = apk.display().to_string();
        let r = self.adb(&["-s", serial, "install", "-r", &apk], 120_000);
        let ok = r.ok && r.out.to_lowercase().contains("success");
        json!({ "ok": ok, "message": r.out.lines().last().unwrap_or("") })
    }

    fn poll(&self, app: &AppHandle) {
        if !self.is_watching() {
            return;
        }
        let Ok(_busy) = self.busy.try_lock() else { return };
        let (has_adb, saved) = {
            let i = self.inner.lock().unwrap();
            (i.adb.is_some(), i.saved_adb.clone())
        };
        if !has_adb {
            let found = find_adb(app, &saved);
            self.inner.lock().unwrap().adb = found;
        }
        let adb = self.inner.lock().unwrap().adb.clone();
        let mut info = json!({
            "adb": adb.as_ref().map(|p| p.display().to_string()),
            "devices": [],
            "app": phone_app_file(app).exists(),
        });
        if adb.is_some() {
            let listed = self.adb(&["devices", "-l"], 8000);
            if !listed.ok {
                info["error"] = json!("adb did not answer");
                let found = find_adb(app, &saved); // it may have moved or been deleted
                self.inner.lock().unwrap().adb = found;
            } else {
                let mut devices = parse_devices(&listed.out);
                let present: HashSet<String> = devices.iter().filter_map(|d| d["serial"].as_str().map(String::from)).collect();
                self.inner.lock().unwrap().reversed.retain(|s| present.contains(s));
                for d in devices.iter_mut() {
                    if d["state"] != "device" {
                        continue;
                    }
                    let serial = d["serial"].as_str().unwrap_or("").to_string();
                    let done = self.inner.lock().unwrap().reversed.contains(&serial);
                    if !done {
                        let port = format!("tcp:{PHONE_PORT}");
                        if self.adb(&["-s", &serial, "reverse", &port, &port], 8000).ok {
                            self.inner.lock().unwrap().reversed.insert(serial.clone());
                        }
                    }
                    d["ready"] = json!(self.inner.lock().unwrap().reversed.contains(&serial));
                }
                info["devices"] = Value::Array(devices);
            }
        }
        info["iphone"] = self.poll_iphone(app);
        let text = info.to_string();
        let changed = {
            let mut i = self.inner.lock().unwrap();
            let changed = text != i.last;
            i.last = text;
            changed
        };
        if changed && self.is_watching() {
            let _ = app.emit("phone-usb", info);
        }
    }

    pub fn stop(&self) {
        self.watching.store(false, Ordering::SeqCst);
        self.generation.fetch_add(1, Ordering::SeqCst);
        self.stop_iproxy();
        // Leave the phones as they were
        let serials: Vec<String> = {
            let mut i = self.inner.lock().unwrap();
            i.last.clear();
            i.reversed.drain().collect()
        };
        let port = format!("tcp:{PHONE_PORT}");
        for serial in serials {
            self.adb(&["-s", &serial, "reverse", "--remove", &port], 3000);
        }
    }

    // ---- iPhone ----

    fn stop_iproxy(&self) {
        let mut i = self.inner.lock().unwrap();
        if let Some(mut child) = i.proxy.take() {
            let _ = child.kill();
            let _ = child.wait();
        }
        i.proxy_udid.clear();
        drop(i);
        self.close_bridge();
    }

    fn start_iproxy(&self, tools: &IproxyTools, udid: &str) {
        self.stop_iproxy();
        let (local, device) = (IPHONE_LOCAL_PORT.to_string(), IPHONE_PORT.to_string());
        let args: Vec<String> = if tools.new_syntax {
            vec![format!("{local}:{device}"), "-u".into(), udid.into()]
        } else {
            vec![local, device, udid.into()]
        };
        let child = crate::util::command(&tools.iproxy).args(&args).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).spawn();
        if let Ok(child) = child {
            let mut i = self.inner.lock().unwrap();
            i.proxy = Some(child);
            i.proxy_udid = udid.to_string();
        }
    }

    /// True while iproxy runs; also notices when it has quit by itself
    fn proxy_alive(&self) -> bool {
        let mut i = self.inner.lock().unwrap();
        let alive = match i.proxy.as_mut() {
            Some(child) => matches!(child.try_wait(), Ok(None)),
            None => false,
        };
        if !alive && i.proxy.is_some() {
            i.proxy = None;
            i.proxy_udid.clear();
        }
        alive
    }

    fn close_bridge(&self) {
        if let Some(b) = self.bridge.lock().unwrap().take() {
            let _ = b.phone.shutdown(Shutdown::Both);
            let _ = b.engine.shutdown(Shutdown::Both);
        }
    }

    /// Knocks on Clarus Mic's port through iproxy. iproxy closes the connection at
    /// once when the app is not waiting, so this is cheap to repeat. When the app is
    /// there it sends its hello first, and only then is the engine connection opened.
    fn try_iphone_bridge(&self) {
        if !self.proxy_alive() || self.bridge.lock().unwrap().is_some() || self.trying.swap(true, Ordering::SeqCst) {
            return;
        }
        let result = (|| -> std::io::Result<()> {
            let addr = SocketAddr::from(([127, 0, 0, 1], IPHONE_LOCAL_PORT));
            let mut phone = TcpStream::connect_timeout(&addr, Duration::from_millis(1000))?;
            phone.set_nodelay(true)?;
            phone.set_read_timeout(Some(Duration::from_millis(4000)))?;
            let mut first = vec![0u8; 64 * 1024];
            let n = phone.read(&mut first)?;
            if n == 0 {
                return Ok(()); // closed: the app is not waiting
            }
            phone.set_read_timeout(None)?;
            let mut engine = TcpStream::connect_timeout(&SocketAddr::from(([127, 0, 0, 1], PHONE_PORT)), Duration::from_millis(2000))?;
            engine.set_nodelay(true)?;
            engine.write_all(&first[..n])?;
            let id = now_ms();
            *self.bridge.lock().unwrap() = Some(Bridge { id, phone: phone.try_clone()?, engine: engine.try_clone()? });
            pipe(id, phone.try_clone()?, engine.try_clone()?, self.bridge.clone());
            pipe(id, engine, phone, self.bridge.clone());
            Ok(())
        })();
        let _ = result;
        self.trying.store(false, Ordering::SeqCst);
    }

    fn poll_iphone(&self, app: &AppHandle) -> Value {
        let (need_look, saved_folder) = {
            let i = self.inner.lock().unwrap();
            (i.tools.is_none() && now_ms().saturating_sub(i.looked_at) > 10_000, i.saved_folder.clone())
        };
        if need_look {
            self.inner.lock().unwrap().looked_at = now_ms();
            let tools = find_iproxy(app, &saved_folder);
            self.inner.lock().unwrap().tools = tools;
        }
        let tools = self.inner.lock().unwrap().tools.clone();
        let mut info = json!({ "tools": tools.is_some(), "devices": [], "driver": true });
        let Some(tools) = tools else {
            self.stop_iproxy();
            return info;
        };
        let listed = run_tool(&tools.idevice_id, &["-l"], 6000);
        if !listed.ok {
            // usbmuxd is not running: Apple's iPhone driver is missing
            info["driver"] = json!(false);
            self.stop_iproxy();
            return info;
        }
        let mut udids: Vec<String> = Vec::new();
        for line in listed.stdout.lines() {
            if let Some(first) = line.split_whitespace().next() {
                if looks_like_udid(first) && !udids.iter().any(|u| u == first) {
                    udids.push(first.to_string());
                }
            }
        }
        let alive = self.proxy_alive();
        let bridged = self.bridge.lock().unwrap().is_some();
        let mut devices = Vec::new();
        for udid in &udids {
            let mut name = self.inner.lock().unwrap().names.get(udid).cloned();
            let mut trusted = true;
            if name.is_none() {
                if let Some(info_tool) = &tools.idevice_info {
                    let r = run_tool(info_tool, &["-u", udid, "-k", "DeviceName"], 6000);
                    if r.ok && !r.stdout.is_empty() {
                        let n = r.stdout.lines().next().unwrap_or("").to_string();
                        self.inner.lock().unwrap().names.insert(udid.clone(), n.clone());
                        name = Some(n);
                    } else {
                        let out = r.out.to_lowercase();
                        if ["pair", "trust", "password", "lockdown"].iter().any(|w| out.contains(w)) {
                            trusted = false;
                        }
                    }
                }
            }
            let proxy_udid = self.inner.lock().unwrap().proxy_udid.clone();
            devices.push(json!({
                "udid": udid,
                "name": name.unwrap_or_else(|| "iPhone".into()),
                "trusted": trusted,
                "live": bridged && proxy_udid == *udid,
            }));
        }
        match udids.first() {
            None => self.stop_iproxy(),
            Some(want) => {
                let current = self.inner.lock().unwrap().proxy_udid.clone();
                if !alive || &current != want {
                    self.start_iproxy(&tools, want);
                }
            }
        }
        let (alive, proxy_udid) = (self.proxy_alive(), self.inner.lock().unwrap().proxy_udid.clone());
        for d in devices.iter_mut() {
            let ready = alive && d["udid"] == proxy_udid.as_str() && d["trusted"] == true;
            d["ready"] = json!(ready);
        }
        info["devices"] = Value::Array(devices);
        info
    }
}

/// Copies one direction of the iPhone bridge; when either side closes, the whole
/// bridge closes, the same as the Electron version.
fn pipe(id: u64, mut from: TcpStream, mut to: TcpStream, bridge: Arc<Mutex<Option<Bridge>>>) {
    thread::spawn(move || {
        let mut buf = vec![0u8; 16 * 1024];
        loop {
            match from.read(&mut buf) {
                Ok(0) | Err(_) => break,
                Ok(n) => {
                    if to.write_all(&buf[..n]).is_err() {
                        break;
                    }
                }
            }
        }
        let _ = from.shutdown(Shutdown::Both);
        let _ = to.shutdown(Shutdown::Both);
        let mut b = bridge.lock().unwrap();
        if b.as_ref().map(|current| current.id == id).unwrap_or(false) {
            *b = None;
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn devices() {
        let d = parse_devices("List of devices attached\nR5CT123        device product:x model:SM_S911B device:y transport_id:1\nemulator-5554 unauthorized\n* daemon started\n");
        assert_eq!(d.len(), 2);
        assert_eq!(d[0]["model"], "SM S911B");
        assert_eq!(d[1]["state"], "unauthorized");
    }
}
