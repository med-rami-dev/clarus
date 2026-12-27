// Updates come from GitHub releases (clarus-feed.json, written by the release workflow)
// and download in the background. Clarus never restarts by itself: the update
// installs when you press Update now (Settings > Updates), or, if you allow it,
// when you quit Clarus from the tray. Restarting cuts the mic and the sound Clarus
// moves for a few seconds, so that is always your call, never mid-game.
//
// Every download is checked against the release's signature (the public key in
// tauri.conf.json); one that does not match is never installed.
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Mutex;
use std::time::Duration;

use serde_json::{json, Value};
use tauri::{AppHandle, Emitter, Manager};
use tauri_plugin_updater::{Update, UpdaterExt};

const FIRST_CHECK: Duration = Duration::from_secs(20); // after start, once the mic is up
const EVERY: Duration = Duration::from_secs(4 * 60 * 60); // then every 4 hours

pub struct Updates {
    pub info: Mutex<Value>,
    auto: Mutex<bool>,
    pub install_on_quit: Mutex<bool>,
    configured: Mutex<bool>,
    timers: AtomicU64, // bumps to stop old timers
    ready: Mutex<Option<(Update, Vec<u8>)>>,
}

impl Default for Updates {
    fn default() -> Self {
        Updates {
            info: Mutex::new(json!({ "status": "idle" })),
            auto: Mutex::new(true),
            install_on_quit: Mutex::new(true),
            configured: Mutex::new(false),
            timers: AtomicU64::new(0),
            ready: Mutex::new(None),
        }
    }
}

fn pubkey(app: &AppHandle) -> String {
    if let Ok(key) = std::env::var("CLARUS_UPDATE_PUBKEY") {
        return key; // for testing against a local server
    }
    app.config().plugins.0.get("updater").and_then(|u| u.get("pubkey")).and_then(|k| k.as_str()).unwrap_or("").trim().to_string()
}

/// Only the installed Windows app updates itself, and only once a signing key is set.
pub fn supported(app: &AppHandle) -> bool {
    if std::env::var("CLARUS_UPDATE_FEED").is_ok() {
        return true;
    }
    cfg!(windows) && !cfg!(debug_assertions) && !pubkey(app).is_empty()
}

/// The update file in each release. Clarus started again at 1.0.0 twice, each time with a
/// new file name: 1.7.x read latest.json, and the first 1.0.0 to 1.1.1 clarus-update.json.
/// Releases from before the restart don't have this one, so they can never be offered to a
/// new install (a missing file just means "You're up to date").
pub const FEED_FILE: &str = "clarus-feed.json";

fn builder(app: &AppHandle) -> tauri_plugin_updater::UpdaterBuilder {
    let mut b = app.updater_builder().pubkey(pubkey(app)).timeout(Duration::from_secs(60));
    // The feed comes from models::RELEASES_REPO, so that one constant moves
    // updates too. CLARUS_UPDATE_FEED still overrides it for testing.
    let feed = std::env::var("CLARUS_UPDATE_FEED").unwrap_or_else(|_| {
        format!("https://github.com/{}/releases/latest/download/{}", crate::models::RELEASES_REPO, FEED_FILE)
    });
    if let Ok(url) = feed.parse() {
        b = b.endpoints(vec![url]).expect("feed url");
    }
    b
}

/// Release notes from GitHub; the window shows them as plain text only.
pub fn plain_notes(notes: &str) -> String {
    let mut text = String::with_capacity(notes.len());
    let mut rest = notes;
    while let Some(start) = rest.find('<') {
        text.push_str(&rest[..start]);
        let Some(end) = rest[start..].find('>') else {
            text.push_str(&rest[start..]);
            rest = "";
            break;
        };
        let tag = rest[start + 1..start + end].trim().to_lowercase();
        let name = tag.trim_start_matches('/').split(|c: char| c.is_whitespace() || c == '/').next().unwrap_or("");
        if tag.starts_with("br") || (tag.starts_with('/') && matches!(name, "p" | "li" | "h1" | "h2" | "h3" | "h4" | "h5" | "h6")) {
            text.push('\n');
        } else if name == "li" && !tag.starts_with('/') {
            text.push_str("• ");
        }
        rest = &rest[start + end + 1..];
    }
    text.push_str(rest);
    let text = text.replace("&amp;", "&").replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&#39;", "'").replace("\r\n", "\n");
    let mut out = String::new();
    let mut blank = 0;
    for line in text.trim().lines() {
        if line.trim().is_empty() {
            blank += 1;
            if blank > 1 {
                continue;
            }
        } else {
            blank = 0;
        }
        out.push_str(line);
        out.push('\n');
    }
    out.trim().chars().take(4000).collect()
}

fn is_network_error(e: &str) -> bool {
    ["dns", "connect", "timed out", "timeout", "error sending request", "network", "unreachable", "reset"].iter().any(|w| e.contains(w))
}

/// No published release, or a release without clarus-feed.json, isn't a problem for the
/// person using Clarus: there is simply nothing newer to install yet.
fn is_no_release(err: &str) -> bool {
    let e = err.to_lowercase();
    !is_network_error(&e) && ["404", "valid release json", "not found"].iter().any(|w| e.contains(w))
}

fn friendly_error(err: &str) -> String {
    let e = err.to_lowercase();
    let has = |words: &[&str]| words.iter().any(|w| e.contains(w));
    if has(&["dns", "connect", "timed out", "timeout", "error sending request", "network", "unreachable", "reset"]) {
        return "Clarus could not reach the update server. Check your internet connection and try again.".into();
    }
    if has(&["404", "valid release json", "not found"]) {
        return "No update information was found on the server yet. Try again later.".into();
    }
    if has(&["signature", "minisign", "checksum", "signed version"]) {
        return "The download did not pass its safety check, so Clarus deleted it. Try again.".into();
    }
    if has(&["space", "disk full"]) {
        return "There is not enough free disk space to download the update.".into();
    }
    "Something went wrong while looking for updates. Try again later.".into()
}

impl Updates {
    pub fn get(&self, app: &AppHandle) -> Value {
        if !supported(app) {
            return json!({ "status": "unsupported" });
        }
        self.info.lock().unwrap().clone()
    }

    fn status(&self) -> String {
        self.info.lock().unwrap()["status"].as_str().unwrap_or("").to_string()
    }

    fn set(&self, app: &AppHandle, next: Value) {
        *self.info.lock().unwrap() = next.clone();
        let _ = app.emit("update-state", next);
        crate::tray::refresh(app);
    }

    pub fn ready_version(&self) -> Option<String> {
        let info = self.info.lock().unwrap();
        (info["status"] == "ready").then(|| info["version"].as_str().unwrap_or("").to_string())
    }

    pub fn check(&self, app: &AppHandle) {
        if !supported(app) || ["checking", "available", "downloading", "ready", "installing"].contains(&self.status().as_str()) {
            return;
        }
        self.set(app, json!({ "status": "checking" }));
        let app = app.clone();
        tauri::async_runtime::spawn(async move {
            let me = app.state::<crate::AppState>();
            let me = &me.updates;
            let fail = |err: String| {
                crate::log::write("update", &format!("update check failed: {err}"));
                me.set(&app, json!({ "status": "error", "message": friendly_error(&err) }));
            };
            let updater = match builder(&app).build() {
                Ok(u) => u,
                Err(err) => return fail(err.to_string()),
            };
            let update = match updater.check().await {
                Ok(Some(u)) => u,
                Ok(None) => return me.set(&app, json!({ "status": "latest", "checkedAt": crate::util::now_ms() })),
                Err(err) if is_no_release(&err.to_string()) => {
                    crate::log::write("update", &format!("no update information on the server yet, so this is the latest version: {err}"));
                    return me.set(&app, json!({ "status": "latest", "checkedAt": crate::util::now_ms() }));
                }
                Err(err) => return fail(err.to_string()),
            };
            let notes = plain_notes(update.body.as_deref().unwrap_or(""));
            let version = update.version.clone();
            me.set(&app, json!({ "status": "available", "version": version, "notes": notes, "percent": 0 }));
            let mut got: u64 = 0;
            let mut last_sent = 0u64;
            let bytes = update
                .download(
                    |chunk, total| {
                        got += chunk as u64;
                        let total = total.unwrap_or(0);
                        let now = crate::util::now_ms();
                        if now - last_sent >= 250 || (total > 0 && got >= total) {
                            last_sent = now;
                            let percent = if total > 0 { got as f64 * 100.0 / total as f64 } else { 0.0 };
                            me.set(&app, json!({ "status": "downloading", "version": version, "notes": notes, "percent": percent, "transferred": got, "total": total }));
                        }
                    },
                    || {},
                )
                .await;
            match bytes {
                Ok(bytes) => {
                    *me.ready.lock().unwrap() = Some((update, bytes));
                    me.set(&app, json!({ "status": "ready", "version": version, "notes": notes }));
                }
                Err(err) => fail(err.to_string()),
            }
        });
    }

    pub fn configure(&self, app: &AppHandle, config: &Value) {
        *self.auto.lock().unwrap() = config.get("auto") != Some(&json!(false));
        *self.install_on_quit.lock().unwrap() = config.get("installOnQuit") != Some(&json!(false));
        if !supported(app) {
            return;
        }
        let generation = self.timers.fetch_add(1, Ordering::SeqCst) + 1;
        let first = !std::mem::replace(&mut *self.configured.lock().unwrap(), true);
        if !*self.auto.lock().unwrap() {
            return;
        }
        let app = app.clone();
        tauri::async_runtime::spawn(async move {
            let alive = |app: &AppHandle| app.state::<crate::AppState>().updates.timers.load(Ordering::SeqCst) == generation;
            if first {
                tokio_sleep(FIRST_CHECK).await;
                if !alive(&app) {
                    return;
                }
                app.state::<crate::AppState>().updates.check(&app);
            }
            loop {
                tokio_sleep(EVERY).await;
                if !alive(&app) {
                    return;
                }
                app.state::<crate::AppState>().updates.check(&app);
            }
        });
    }

    /// Installs the downloaded update. `restart` opens Clarus again afterwards (Update
    /// now); quitting from the tray installs it without opening Clarus again.
    /// On Windows this ends Clarus; it returns only if the update could not start.
    pub fn install(&self, app: &AppHandle, restart: bool) -> bool {
        let Some((update, bytes)) = self.ready.lock().unwrap().clone() else { return false };
        let info = self.info.lock().unwrap().clone();
        let mut installing = info.clone();
        installing["status"] = json!("installing");
        self.set(app, installing);
        crate::stop_everything(app);
        // The installer is told to open Clarus again without the arguments this copy
        // was started with (a start with Windows opens hidden in the tray).
        let mut b = builder(app);
        if restart {
            b = b.installer_arg("/R");
        }
        let fresh = b.build().ok().and_then(|u| u.restore_update(update.raw_json.clone()).ok().flatten());
        let result = match fresh {
            Some(u) => u.restart_after_install(false).install(&bytes),
            None => update.clone().restart_after_install(restart).install(&bytes),
        };
        if let Err(err) = result {
            eprintln!("[update] install failed: {err}");
            self.set(app, json!({ "status": "error", "message": friendly_error(&err.to_string()) }));
            return false;
        }
        true
    }

    pub fn has_ready(&self) -> bool {
        self.ready.lock().unwrap().is_some()
    }
}

async fn tokio_sleep(d: Duration) {
    tokio::time::sleep(d).await;
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn notes() {
        assert_eq!(plain_notes("<h2>New</h2><ul><li>Faster &amp; smaller</li><li>Fix</li></ul>"), "New\n• Faster & smaller\n• Fix");
        assert_eq!(plain_notes("## Changes\r\n\r\n\r\n- one"), "## Changes\n\n- one");
    }
}

#[cfg(test)]
mod no_release_tests {
    use super::is_no_release;

    #[test]
    fn no_release_is_not_an_error() {
        assert!(is_no_release("Could not fetch a valid release JSON from the remote"));
        assert!(is_no_release("http status 404 Not Found"));
        assert!(!is_no_release("error sending request for url: dns error: host not found"));
        assert!(!is_no_release("operation timed out"));
        assert!(!is_no_release("signature verification failed"));
    }
}
