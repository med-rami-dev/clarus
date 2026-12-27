// The tray shows whether the mic is muted, and its menu can mute it too.
use tauri::image::Image;
use tauri::menu::{CheckMenuItem, Menu, MenuItem, PredefinedMenuItem};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Emitter, Manager};

macro_rules! png {
    ($name:literal) => {
        include_bytes!(concat!("../../assets/", $name))
    };
}

/// The app's icons, built in, one per colour
pub fn window_icon(accent: &str) -> Image<'static> {
    let bytes: &'static [u8] = match accent {
        "blue" => png!("icon-blue.png"),
        "red" => png!("icon-red.png"),
        _ => png!("icon-orange.png"),
    };
    Image::from_bytes(bytes).expect("icon")
}

fn tray_icon(accent: &str, muted: bool) -> Image<'static> {
    // the @2x pictures, so the icon stays sharp on scaled screens
    let bytes: &'static [u8] = match (accent, muted) {
        ("blue", false) => png!("tray-blue@2x.png"),
        ("blue", true) => png!("tray-blue-muted@2x.png"),
        ("red", false) => png!("tray-red@2x.png"),
        ("red", true) => png!("tray-red-muted@2x.png"),
        (_, true) => png!("tray-orange-muted@2x.png"),
        _ => png!("tray-orange@2x.png"),
    };
    Image::from_bytes(bytes).expect("tray icon")
}

fn menu(app: &AppHandle) -> tauri::Result<Menu<tauri::Wry>> {
    let state = app.state::<crate::AppState>();
    let ui = state.ui.lock().unwrap().clone();
    let menu = Menu::new(app)?;
    menu.append(&MenuItem::with_id(app, "open", crate::ui_text(app, "Open Clarus"), true, None::<&str>)?)?;
    menu.append(&CheckMenuItem::with_id(app, "mute", crate::ui_text(app, "Mute mic"), ui.mic_running, ui.mic_muted, None::<&str>)?)?;
    // Opens Settings at Updates; the restart itself still waits for Update now there
    if let Some(version) = state.updates.ready_version() {
        menu.append(&MenuItem::with_id(app, "update", crate::ui_text(app, "Update ready ({0})…").replace("{0}", &version), true, None::<&str>)?)?;
    }
    menu.append(&PredefinedMenuItem::separator(app)?)?;
    menu.append(&MenuItem::with_id(app, "quit", crate::ui_text(app, "Quit"), true, None::<&str>)?)?;
    Ok(menu)
}

fn tooltip(app: &AppHandle) -> String {
    let state = app.state::<crate::AppState>();
    let muted = state.ui.lock().unwrap().mic_muted;
    match (muted, state.updates.ready_version()) {
        (true, Some(v)) => crate::ui_text(app, "Clarus (mic muted, update {0} ready)").replace("{0}", &v),
        (true, None) => crate::ui_text(app, "Clarus (mic muted)"),
        (false, Some(v)) => crate::ui_text(app, "Clarus (update {0} ready)").replace("{0}", &v),
        (false, None) => "Clarus".into(),
    }
}

pub fn create(app: &AppHandle) {
    let accent = app.state::<crate::AppState>().ui.lock().unwrap().accent.clone();
    let built = menu(app).and_then(|m| {
        TrayIconBuilder::with_id("main")
            .icon(tray_icon(&accent, false))
            .tooltip(tooltip(app))
            .menu(&m)
            .show_menu_on_left_click(false)
            .on_menu_event(|app, event| match event.id().as_ref() {
                "open" => crate::show_window(app),
                // the page keeps the mute state; the tray only asks it to switch
                "mute" => {
                    let _ = app.emit("toggle-mute", ());
                    refresh(app); // the page answers with the new state
                }
                "update" => {
                    crate::show_window(app);
                    let _ = app.emit("show-updates", ());
                }
                "quit" => crate::quit(app),
                _ => {}
            })
            .on_tray_icon_event(|tray, event| {
                if let TrayIconEvent::Click { button: MouseButton::Left, button_state: MouseButtonState::Up, .. } = event {
                    crate::show_window(tray.app_handle());
                }
            })
            .build(app)
    });
    match built {
        Ok(_) => app.state::<crate::AppState>().ui.lock().unwrap().has_tray = true,
        // no tray on this system: closing the window quits as usual
        Err(err) => eprintln!("Tray not available: {err}"),
    }
}

pub fn refresh(app: &AppHandle) {
    let Some(tray) = app.tray_by_id("main") else { return };
    let (accent, muted) = {
        let state = app.state::<crate::AppState>();
        let ui = state.ui.lock().unwrap();
        (ui.accent.clone(), ui.mic_muted)
    };
    let _ = tray.set_icon(Some(tray_icon(&accent, muted)));
    let _ = tray.set_tooltip(Some(tooltip(app)));
    if let Ok(m) = menu(app) {
        let _ = tray.set_menu(Some(m));
    }
}
