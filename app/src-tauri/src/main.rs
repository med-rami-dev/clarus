// Clarus - the desktop app (Tauri). Starts the audio engine as a child process and
// relays JSON messages between it and the window. The window (renderer/) talks to
// this side only through window.clarus, defined in renderer/bridge.js.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod ai;
mod callouts;
mod child;
mod engine;
mod log;
mod media;
mod models;
mod phone;
mod settings;
mod startup;
mod tray;
mod updater;
mod util;
mod voices;

use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};

use serde_json::{json, Value};
use tauri::{AppHandle, Emitter, Manager, RunEvent, WebviewUrl, WebviewWindowBuilder, WindowEvent};
use tauri_plugin_dialog::DialogExt;
use tauri_plugin_global_shortcut::{GlobalShortcutExt, Shortcut, ShortcutState};
use tauri_plugin_opener::OpenerExt;

#[derive(Clone)]
pub struct Ui {
    pub accent: String, // app colour: orange, blue or red; the icons follow it
    pub mic_muted: bool,
    pub mic_running: bool,
    pub has_tray: bool,
    pub keep_in_tray: bool,
    pub mode: Option<String>,
    pub texts: HashMap<String, String>, // English text -> the window's language, see ui_text
}

pub struct AppState {
    pub engine: engine::Engine,
    pub ai: ai::Ai,
    pub phone: Arc<phone::PhoneUsb>,
    pub updates: updater::Updates,
    pub ui: Mutex<Ui>,
    quitting: AtomicBool,
    shortcut: Mutex<Option<Shortcut>>,
    launched_at_login: bool,
}

// ---- window -----------------------------------------------------------------

pub fn show_window(app: &AppHandle) {
    if let Some(win) = app.get_webview_window("main") {
        let _ = win.unminimize();
        let _ = win.show();
        let _ = win.set_focus();
    }
}

/// Puts every program's sound back (the engine does that as it quits) and leaves
/// the phones as they were.
pub fn stop_everything(app: &AppHandle) {
    let state = app.state::<AppState>();
    state.quitting.store(true, Ordering::SeqCst);
    let _ = app.global_shortcut().unregister_all();
    if state.phone.is_watching() {
        state.phone.stop();
    }
    state.ai.stop_all();
    state.engine.stop(4000);
}

/// Quit from the tray (or closing the window when there is no tray). A downloaded
/// update installs now if "Install when I quit Clarus" is on.
pub fn quit(app: &AppHandle) {
    let state = app.state::<AppState>();
    if state.updates.has_ready() && *state.updates.install_on_quit.lock().unwrap() && state.updates.install(app, false) {
        return; // the installer has taken over
    }
    stop_everything(app);
    app.exit(0);
}

const SIZES: [(&str, f64, f64, f64, f64); 2] = [("compact", 380.0, 720.0, 340.0, 480.0), ("full", 1240.0, 780.0, 960.0, 600.0)];

// ---- commands from the window ------------------------------------------------

#[tauri::command]
fn renderer_ready(app: AppHandle, state: tauri::State<AppState>) {
    if !state.engine.is_running() {
        state.engine.start(&app);
    } else {
        state.engine.send(&json!({ "cmd": "listDevices" }));
    }
}

#[tauri::command]
fn engine_command(state: tauri::State<AppState>, command: Value) {
    state.engine.send(&command);
}

/// Your press of Start when the engine is not running (it stopped and was not
/// restarted): starts a new one. The window opens the mic once it is "ready".
#[tauri::command]
fn engine_restart(app: AppHandle, state: tauri::State<AppState>) -> bool {
    if state.engine.is_running() {
        return false;
    }
    log::write("engine", "started again from the Start button");
    state.engine.start(&app);
    true
}

#[tauri::command]
fn log_path() -> String {
    log::path().display().to_string()
}

#[tauri::command]
fn settings_load() -> Value {
    settings::load()
}

#[tauri::command]
fn settings_save(settings: Value) {
    settings::save(&settings);
}

#[tauri::command]
fn set_mode(app: AppHandle, state: tauri::State<AppState>, mode: String) {
    let Some(&(_, w, h, min_w, min_h)) = SIZES.iter().find(|s| s.0 == mode) else { return };
    let first = {
        let mut ui = state.ui.lock().unwrap();
        if ui.mode.as_deref() == Some(mode.as_str()) {
            return;
        }
        ui.mode.replace(mode.clone()).is_none()
    };
    if first && mode == "full" {
        return; // the window already opens at full size
    }
    if let Some(win) = app.get_webview_window("main") {
        if win.is_maximized().unwrap_or(false) {
            let _ = win.unmaximize();
        }
        let _ = win.set_min_size(Some(tauri::LogicalSize::new(min_w, min_h)));
        let _ = win.set_size(tauri::LogicalSize::new(w, h));
    }
}

#[tauri::command]
fn set_theme(app: AppHandle, theme: String) {
    let light = theme == "light";
    if let Some(win) = app.get_webview_window("main") {
        // keeps the title bar in step with the theme
        let _ = win.set_theme(Some(if light { tauri::Theme::Light } else { tauri::Theme::Dark }));
        let colour = if light { tauri::window::Color(0xe4, 0xe7, 0xeb, 255) } else { tauri::window::Color(0, 0, 0, 255) };
        let _ = win.set_background_color(Some(colour));
    }
}

/// A text shown by Windows itself (tray menu, file windows) in the window's language.
/// English until the window has sent its translations (renderer.js, NATIVE_TEXTS).
pub fn ui_text(app: &AppHandle, english: &str) -> String {
    app.state::<AppState>().ui.lock().unwrap().texts.get(english).cloned().unwrap_or_else(|| english.to_string())
}

#[tauri::command]
fn set_texts(app: AppHandle, state: tauri::State<AppState>, texts: HashMap<String, String>) {
    state.ui.lock().unwrap().texts = texts;
    tray::refresh(&app);
}

#[tauri::command]
fn set_accent(app: AppHandle, state: tauri::State<AppState>, accent: String) {
    if !["orange", "blue", "red"].contains(&accent.as_str()) {
        return;
    }
    {
        let mut ui = state.ui.lock().unwrap();
        if ui.accent == accent {
            return;
        }
        ui.accent = accent.clone();
    }
    if let Some(win) = app.get_webview_window("main") {
        let _ = win.set_icon(tray::window_icon(&accent));
    }
    tray::refresh(&app);
}

// The only web pages the app ever opens, always in the default browser:
// VB-Audio's own download page for the VB-CABLE driver (the fallback when the copy
// that came with the installer is missing), VB-CABLE's credit link, and the links in
// Settings > About ("credits" is website/credit.html, published at clarusmic.com).
// "voicemodels" is the AI voices panel's link to a site with voice files.
const LINKS: [(&str, &str); 8] = [
    ("cable", "https://vb-audio.com/Cable/"),
    ("vbcable", "https://www.vb-cable.com/"),
    ("platformtools", "https://developer.android.com/tools/releases/platform-tools"),
    ("instagram", "https://www.instagram.com/med.rami.dev/"),
    ("github", "https://github.com/med-rami-dev"),
    ("credits", "https://clarusmic.com/credit"),
    ("voicemodels", "https://voice-models.com/"),
    ("vctk", "https://datashare.ed.ac.uk/handle/10283/3443"),
];

#[tauri::command]
fn open_link(app: AppHandle, name: String) {
    if let Some((_, url)) = LINKS.iter().find(|l| l.0 == name) {
        let _ = app.opener().open_url(*url, None::<&str>);
    }
}

/// VB-Audio's own VB-CABLE setup, shipped unchanged with the installer in
/// resources\vbcable (see tools\vbcable.ps1), if this copy has it.
fn cable_setup(app: &AppHandle) -> Option<PathBuf> {
    let dir = app.path().resource_dir().ok()?.join("vbcable");
    let names: &[&str] = if cfg!(target_pointer_width = "64") { &["VBCABLE_Setup_x64.exe", "VBCABLE_Setup.exe"] } else { &["VBCABLE_Setup.exe"] };
    names.iter().map(|n| dir.join(n)).find(|p| p.exists())
}

#[tauri::command]
fn cable_bundled(app: AppHandle) -> bool {
    cfg!(windows) && cable_setup(&app).is_some()
}

/// Runs VB-Audio's VB-CABLE setup as it is (it installs a driver, so Windows asks
/// for permission). Answers 0 finished, 1 prompt cancelled, 2 no setup in this copy.
#[tauri::command]
async fn cable_install(app: AppHandle) -> i32 {
    if !cfg!(windows) {
        return 2;
    }
    let Some(setup) = cable_setup(&app) else { return 2 };
    let exe = setup.display().to_string().replace('\'', "''");
    log::write("app", &format!("installing VB-CABLE with {exe}"));
    // Passes VB-Audio's setup's own exit code back (1223 = the permission prompt was turned down)
    let script = format!("try {{ $p = Start-Process -FilePath '{exe}' -ArgumentList '-i','-h' -Verb RunAs -Wait -PassThru; exit $p.ExitCode }} catch {{ exit 1223 }}");
    let code = tauri::async_runtime::spawn_blocking(move || {
        util::command("powershell.exe").args(["-NoProfile", "-NonInteractive", "-Command", &script]).status().ok().and_then(|s| s.code()).unwrap_or(1223)
    })
    .await
    .unwrap_or(1223);
    log::write("app", &format!("VB-CABLE setup returned {code}"));
    if code == 1223 {
        1
    } else {
        0
    }
}

/// Renames the VB-Cable devices to "Clarus Mic" / "Clarus Send" (or back). Windows only
/// allows this as administrator, so the engine runs once through a permission prompt.
/// Answers 0 renamed, 1 prompt cancelled, 2 VB-Cable not found, 3 not allowed, 4 other error.
#[tauri::command]
async fn cable_rename(app: AppHandle, restore: bool) -> i32 {
    if !cfg!(windows) {
        return 4;
    }
    let exe = engine::engine_path(&app).display().to_string().replace('\'', "''");
    let flag = if restore { "--restore-cable" } else { "--rename-cable" };
    let script = format!("try {{ $p = Start-Process -FilePath '{exe}' -ArgumentList '{flag}' -Verb RunAs -WindowStyle Hidden -Wait -PassThru; exit $p.ExitCode }} catch {{ exit 1 }}");
    tauri::async_runtime::spawn_blocking(move || {
        util::command("powershell.exe").args(["-NoProfile", "-NonInteractive", "-Command", &script]).status().ok().and_then(|s| s.code()).unwrap_or(4)
    })
    .await
    .unwrap_or(4)
}

#[tauri::command]
fn startup_get(state: tauri::State<AppState>) -> Value {
    let supported = startup::supported();
    json!({ "supported": supported, "enabled": supported && startup::enabled(), "launchedAtLogin": state.launched_at_login })
}

#[tauri::command]
fn startup_set(enabled: bool) {
    if startup::supported() {
        startup::set(enabled);
    }
}

#[tauri::command]
fn tray_set(state: tauri::State<AppState>, enabled: bool) {
    state.ui.lock().unwrap().keep_in_tray = enabled;
}

#[tauri::command]
fn app_version(app: AppHandle) -> String {
    app.package_info().version.to_string()
}

#[tauri::command]
async fn choose_record_path(app: AppHandle) -> Option<String> {
    choose_wav(&app, format!("Clarus {}.wav", util::stamp())).map(|p| p.display().to_string())
}

/// Before / after: saves one of the two recordings, both in one file, or the video, where you choose. False when you cancel.
#[tauri::command]
async fn preview_save(app: AppHandle, kind: String, data: Vec<u8>) -> Result<bool, String> {
    let picked = match kind.as_str() {
        "video" => {
            let folder = app.path().video_dir().unwrap_or_default();
            choose_save(&app, format!("Clarus before and after {}.mp4", util::stamp()), folder, "MP4 video", "mp4")
        }
        "before" => choose_wav(&app, format!("Clarus before {}.wav", util::stamp())),
        "both" => choose_wav(&app, format!("Clarus before and after {}.wav", util::stamp())),
        _ => choose_wav(&app, format!("Clarus after {}.wav", util::stamp())),
    };
    let Some(path) = picked else { return Ok(false) };
    std::fs::write(&path, data).map_err(|_| path.display().to_string())?;
    Ok(true)
}

fn choose_wav(app: &AppHandle, name: String) -> Option<PathBuf> {
    choose_save(app, name, app.path().audio_dir().unwrap_or_default(), "WAV audio", "wav")
}

fn choose_save(app: &AppHandle, name: String, folder: PathBuf, what: &str, extension: &str) -> Option<PathBuf> {
    let mut dialog = app.dialog().file().set_title(ui_text(app, "Save recording")).set_file_name(name).add_filter(ui_text(app, what), &[extension]);
    if folder.exists() {
        dialog = dialog.set_directory(folder);
    }
    if let Some(win) = app.get_webview_window("main") {
        dialog = dialog.set_parent(&win);
    }
    dialog.blocking_save_file().and_then(|p| p.into_path().ok())
}

/// The window names keys the way Electron did ("Ctrl+Alt+M", "numadd"); the
/// shortcut library has its own names for a few of them.
fn to_shortcut(accelerator: &str) -> Option<Shortcut> {
    let parts: Vec<String> = accelerator
        .split('+')
        .map(|p| match p.to_lowercase().as_str() {
            "nummult" => "NumpadMultiply".to_string(),
            "numsub" => "NumpadSubtract".to_string(),
            "numdiv" => "NumpadDivide".to_string(),
            "numdec" => "NumpadDecimal".to_string(),
            "control" | "ctrl" => "Ctrl".to_string(),
            "commandorcontrol" | "cmdorctrl" => "Ctrl".to_string(),
            _ => p.to_string(),
        })
        .collect();
    if parts.iter().any(|p| p.is_empty()) {
        return None;
    }
    parts.join("+").parse::<Shortcut>().ok()
}

/// A global shortcut works while another app has focus, such as a game or Discord.
/// The page keeps the mute state, so the shortcut and the tray only ask it to switch.
#[tauri::command]
fn shortcut_set(app: AppHandle, state: tauri::State<AppState>, accelerator: String) -> Value {
    let next = accelerator.trim();
    let gs = app.global_shortcut();
    if let Some(old) = state.shortcut.lock().unwrap().take() {
        let _ = gs.unregister(old);
    }
    if next.is_empty() {
        return json!({ "ok": true });
    }
    let Some(shortcut) = to_shortcut(next) else {
        return json!({ "ok": false, "reason": "invalid" }); // keys it cannot read
    };
    let registered = gs.on_shortcut(shortcut, |app, _shortcut, event| {
        if event.state() == ShortcutState::Pressed {
            let _ = app.emit("toggle-mute", ());
        }
    });
    if registered.is_err() {
        return json!({ "ok": false, "reason": "taken" }); // Windows or another app already uses them
    }
    *state.shortcut.lock().unwrap() = Some(shortcut);
    json!({ "ok": true })
}

#[tauri::command]
fn mute_state(app: AppHandle, state: tauri::State<AppState>, muted: bool, running: bool) {
    {
        let mut ui = state.ui.lock().unwrap();
        ui.mic_muted = muted;
        ui.mic_running = running;
    }
    tray::refresh(&app);
}

#[tauri::command]
fn phone_usb_watch(app: AppHandle, state: tauri::State<AppState>, on: bool, adb_path: String, iproxy_path: String) {
    state.phone.watch(&app, on, adb_path, iproxy_path);
}

async fn pick_file(app: &AppHandle, title: &str, name: &str) -> Option<PathBuf> {
    let mut dialog = app.dialog().file().set_title(ui_text(app, title));
    if cfg!(windows) {
        dialog = dialog.add_filter(name, &["exe"]);
    }
    if let Some(win) = app.get_webview_window("main") {
        dialog = dialog.set_parent(&win);
    }
    dialog.blocking_pick_file().and_then(|p| p.into_path().ok())
}

#[tauri::command]
async fn pick_adb(app: AppHandle) -> Value {
    let Some(file) = pick_file(&app, "Find adb", "adb").await else { return json!({ "picked": false }) };
    let f = file.clone();
    if !tauri::async_runtime::spawn_blocking(move || phone::adb_works(&f)).await.unwrap_or(false) {
        return json!({ "picked": true, "ok": false });
    }
    let state = app.state::<AppState>();
    state.phone.use_adb(file.clone());
    state.phone.refresh(&app);
    json!({ "picked": true, "ok": true, "path": file.display().to_string() })
}

#[tauri::command]
async fn pick_iproxy(app: AppHandle) -> Value {
    let Some(file) = pick_file(&app, "Find iproxy", "iproxy").await else { return json!({ "picked": false }) };
    let folder = file.parent().map(|p| p.to_path_buf()).unwrap_or_default();
    let f = folder.clone();
    let Some(tools) = tauri::async_runtime::spawn_blocking(move || phone::iproxy_tools(&f)).await.ok().flatten() else {
        return json!({ "picked": true, "ok": false });
    };
    let state = app.state::<AppState>();
    state.phone.use_iproxy(&folder, tools);
    state.phone.refresh(&app);
    json!({ "picked": true, "ok": true, "path": folder.display().to_string() })
}

/// Installs the Clarus Mic app that comes with Clarus on a plugged-in phone
#[tauri::command]
async fn phone_install_app(app: AppHandle, serial: String) -> Value {
    let phone = app.state::<AppState>().phone.clone();
    let app2 = app.clone();
    tauri::async_runtime::spawn_blocking(move || phone.install_app(&app2, &serial)).await.unwrap_or_else(|_| json!({ "ok": false, "message": "" }))
}

#[tauri::command]
fn update_get(app: AppHandle, state: tauri::State<AppState>) -> Value {
    state.updates.get(&app)
}

#[tauri::command]
fn update_config(app: AppHandle, state: tauri::State<AppState>, config: Value) {
    state.updates.configure(&app, &config);
}

#[tauri::command]
fn update_check(app: AppHandle, state: tauri::State<AppState>) {
    state.updates.check(&app);
}

/// Only ever from your own press of Update now in Settings
#[tauri::command]
async fn update_install(app: AppHandle) {
    let app2 = app.clone();
    let _ = tauri::async_runtime::spawn_blocking(move || {
        let state = app2.state::<AppState>();
        if state.updates.ready_version().is_some() && !state.updates.install(&app2, true) {
            // could not start the installer: Clarus keeps running
            state.quitting.store(false, Ordering::SeqCst);
        }
    })
    .await;
}

// ---- start -------------------------------------------------------------------

fn create_window(app: &AppHandle, visible: bool, accent: &str) -> tauri::Result<()> {
    let win = WebviewWindowBuilder::new(app, "main", WebviewUrl::App("index.html".into()))
        .title("Clarus")
        .inner_size(1240.0, 780.0)
        .min_inner_size(960.0, 600.0)
        .background_color(tauri::window::Color(0, 0, 0, 255))
        .visible(visible)
        .icon(tray::window_icon(accent))?
        // The quick mute beeps play from the window, often while it is hidden and
        // nobody has clicked it, so its sound may start without a click.
        .additional_browser_args("--autoplay-policy=no-user-gesture-required --disable-features=msWebOOUI,msPdfOOUI,msSmartScreenProtection")
        .build()?;
    let app2 = app.clone();
    win.on_window_event(move |event| {
        // Closing the window keeps Clarus working in the tray, unless that is switched off.
        if let WindowEvent::CloseRequested { api, .. } = event {
            let state = app2.state::<AppState>();
            if state.quitting.load(Ordering::SeqCst) {
                return;
            }
            let ui = state.ui.lock().unwrap().clone();
            api.prevent_close();
            if ui.keep_in_tray && ui.has_tray {
                if let Some(w) = app2.get_webview_window("main") {
                    let _ = w.hide();
                }
            } else {
                let app3 = app2.clone();
                std::thread::spawn(move || quit(&app3));
            }
        }
    });
    Ok(())
}

/// Windows is shutting down or signing out: there is no normal quit then, so the engine
/// is asked to stop here. It puts the default mic and every program's sound back.
#[cfg(windows)]
unsafe extern "system" fn on_session_end(
    hwnd: windows_sys::Win32::Foundation::HWND,
    msg: u32,
    wparam: usize,
    lparam: isize,
    _id: usize,
    app: usize,
) -> isize {
    use windows_sys::Win32::UI::WindowsAndMessaging::WM_ENDSESSION;
    if msg == WM_ENDSESSION && wparam != 0 {
        let app = &*(app as *const AppHandle);
        if let Some(state) = app.try_state::<AppState>() {
            if !state.quitting.swap(true, Ordering::SeqCst) {
                state.engine.stop(3000);
            }
        }
    }
    windows_sys::Win32::UI::Shell::DefSubclassProc(hwnd, msg, wparam, lparam)
}

#[cfg(windows)]
fn watch_session_end(app: &AppHandle) {
    let Some(hwnd) = app.get_webview_window("main").and_then(|w| w.hwnd().ok()) else { return };
    // kept for as long as Clarus runs, like the window
    let data = Box::into_raw(Box::new(app.clone())) as usize;
    unsafe {
        windows_sys::Win32::UI::Shell::SetWindowSubclass(hwnd.0 as _, Some(on_session_end), 1, data);
    }
}

/// The same ID as the installer's shortcuts, so the taskbar and Windows settings
/// group Clarus under its own name.
#[cfg(windows)]
fn set_app_id() {
    let id: Vec<u16> = "org.clarus.app".encode_utf16().chain(std::iter::once(0)).collect();
    unsafe {
        windows_sys::Win32::UI::Shell::SetCurrentProcessExplicitAppUserModelID(id.as_ptr());
    }
}

fn main() {
    #[cfg(windows)]
    set_app_id();
    log::catch_panics();
    log::write("app", &format!("Clarus {} starting", env!("CARGO_PKG_VERSION")));

    // Windows starts Clarus with this flag when "Start with Windows" is on;
    // the window then stays in the tray until the user opens it.
    let launched_at_login = std::env::args().any(|a| a == "--autostart");
    let saved = settings::load();
    let accent = saved.get("accent").and_then(|a| a.as_str()).filter(|a| ["orange", "blue", "red"].contains(a)).unwrap_or("orange").to_string();

    let app = tauri::Builder::default()
        // Only one Clarus at a time: a second launch just brings the first to the front.
        .plugin(tauri_plugin_single_instance::init(|app, _args, _cwd| show_window(app)))
        .plugin(tauri_plugin_global_shortcut::Builder::new().build())
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_opener::init())
        .plugin(tauri_plugin_updater::Builder::new().build())
        .manage(AppState {
            engine: Default::default(),
            ai: Default::default(),
            phone: Default::default(),
            updates: Default::default(),
            ui: Mutex::new(Ui { accent: accent.clone(), mic_muted: false, mic_running: false, has_tray: false, keep_in_tray: true, mode: None, texts: HashMap::new() }),
            quitting: AtomicBool::new(false),
            shortcut: Mutex::new(None),
            launched_at_login,
        })
        .invoke_handler(tauri::generate_handler![
            renderer_ready,
            engine_command,
            engine_restart,
            log_path,
            settings_load,
            settings_save,
            set_mode,
            set_theme,
            set_accent,
            set_texts,
            open_link,
            cable_rename,
            cable_bundled,
            cable_install,
            startup_get,
            startup_set,
            tray_set,
            app_version,
            choose_record_path,
            preview_save,
            shortcut_set,
            mute_state,
            phone_usb_watch,
            pick_adb,
            pick_iproxy,
            phone_install_app,
            update_get,
            update_config,
            update_check,
            update_install,
            ai::ai_hardware,
            ai::ai_warnings,
            ai::ai_languages,
            ai::ai_engine_ready,
            ai::models_list,
            ai::model_download,
            ai::model_cancel,
            ai::model_delete,
            ai::captions_start,
            ai::captions_stop,
            ai::captions_skip,
            ai::captions_overlay,
            ai::overlay_drag,
            ai::captions_test_line,
            ai::wake_start,
            ai::wake_stop,
            ai::wake_action,
            ai::wake_has_voice,
            ai::commands_load,
            ai::commands_open,
            ai::sounds_list,
            ai::notes_path,
            ai::open_folder,
            ai::program_pick,
            ai::program_open,
            media::media_control,
            voices::voices_list,
            voices::voices_add,
            voices::voices_remove,
            voices::voices_paths,
            voices::voices_ready,
            voices::voices_ready_get,
            voices::voices_ready_remove,
            voices::voices_ready_paths,
        ])
        .setup(move |app| {
            let handle = app.handle().clone();
            models::set_bundled_ai_vulkan(engine::resource(&handle, &["engine-bin"]));
            startup::apply_default(); // before the window asks whether it is on
            create_window(&handle, !launched_at_login, &accent)?;
            #[cfg(windows)]
            watch_session_end(&handle);
            tray::create(&handle);
            Ok(())
        })
        .build(tauri::generate_context!())
        .expect("error while starting Clarus");

    app.run(|app, event| {
        if let RunEvent::Exit = event {
            let state = app.state::<AppState>();
            if !state.quitting.load(Ordering::SeqCst) {
                stop_everything(app);
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn shortcuts() {
        for ok in ["Ctrl+Alt+M", "Ctrl+Shift+F5", "F9", "Scrolllock", "Super+Shift+Space", "Ctrl+numadd", "Alt+nummult", "Ctrl+num7", "Ctrl+Up", "Ctrl+PageDown", "Ctrl+-", "Ctrl+=", "Ctrl+[", "Ctrl+\\", "Ctrl+;", "Ctrl+'", "Ctrl+,", "Ctrl+.", "Ctrl+/", "Ctrl+`", "Ctrl+numdec", "Ctrl+numdiv", "Ctrl+numsub", "PrintScreen", "Ctrl+F24", "Alt+Insert", "Ctrl+Backspace", "Ctrl+Tab", "Ctrl+Enter", "Ctrl+Home", "Ctrl+End", "Ctrl+Delete", "Ctrl+0"] {
            assert!(to_shortcut(ok).is_some(), "{ok}");
        }
        assert!(to_shortcut("Ctrl+").is_none());
        assert!(to_shortcut("Ctrl+Banana").is_none());
    }
    #[test]
    fn stamp() {
        let s = util::stamp();
        assert_eq!(s.len(), 19);
        assert!(s.starts_with("20"));
    }
}
