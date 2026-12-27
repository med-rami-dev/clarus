// Settings live in %APPDATA%\Clarus\settings.json, the same file the Electron
// version used, so nothing is lost when Clarus moves to Tauri.
use std::fs;
use std::path::PathBuf;

use serde_json::Value;

pub fn data_dir() -> PathBuf {
    if let Ok(home) = std::env::var("CLARUS_HOME") {
        return PathBuf::from(home); // for testing
    }
    app_data().join("Clarus")
}

fn app_data() -> PathBuf {
    if let Ok(home) = std::env::var("CLARUS_HOME") {
        return PathBuf::from(home).join("..");
    }
    // %APPDATA% on Windows, ~/.config elsewhere: Electron's appData
    std::env::var_os(if cfg!(windows) { "APPDATA" } else { "XDG_CONFIG_HOME" })
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".config")))
        .unwrap_or_default()
}

pub fn settings_file() -> PathBuf {
    data_dir().join("settings.json")
}

/// Before 1.5 the app was called MicForge (and, in 1.1.0, MicFog) and kept its
/// settings under those names.
pub fn old_settings_files() -> Vec<PathBuf> {
    ["MicForge", "MicFog"].iter().map(|name| app_data().join(name).join("settings.json")).collect()
}

pub fn load() -> Value {
    let mut files = vec![settings_file()];
    files.extend(old_settings_files());
    for file in files {
        if let Ok(text) = fs::read_to_string(&file) {
            if let Ok(value) = serde_json::from_str::<Value>(&text) {
                return value;
            }
        }
    }
    Value::Object(Default::default())
}

pub fn save(settings: &Value) {
    let file = settings_file();
    let result = fs::create_dir_all(data_dir()).and_then(|_| {
        // write next to it first, so a crash never leaves half a file
        let tmp = file.with_extension("json.tmp");
        fs::write(&tmp, serde_json::to_string_pretty(settings).unwrap_or_default())?;
        fs::rename(&tmp, &file)
    });
    if let Err(err) = result {
        eprintln!("Could not save settings: {err}");
    }
}

#[allow(dead_code)]
pub fn any_saved() -> bool {
    settings_file().exists() || old_settings_files().iter().any(|f| f.exists())
}
