// Start with Windows: the entry "Clarus" under HKCU\...\CurrentVersion\Run, plus
// Task Manager's on/off switch under StartupApproved\Run.
#[cfg(windows)]
mod imp {
    use std::fs;
    use winreg::enums::*;
    use winreg::RegKey;

    const RUN_KEY: &str = r"Software\Microsoft\Windows\CurrentVersion\Run";
    const APPROVED_KEY: &str = r"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run";
    const NAME: &str = "Clarus";

    fn exe() -> String {
        std::env::current_exe().map(|p| p.display().to_string()).unwrap_or_default()
    }

    fn command_line() -> String {
        format!("\"{}\" --autostart", exe())
    }

    fn hkcu() -> RegKey {
        RegKey::predef(HKEY_CURRENT_USER)
    }

    fn run_value(name: &str) -> Option<String> {
        hkcu().open_subkey(RUN_KEY).ok()?.get_value::<String, _>(name).ok()
    }

    /// Task Manager stores an even first byte (02, 06) for on and an odd one (03, 07) for off.
    fn switched_off(name: &str) -> bool {
        let Ok(key) = hkcu().open_subkey(APPROVED_KEY) else { return false };
        match key.get_raw_value(name) {
            Ok(v) => v.bytes.first().map(|b| b % 2 == 1).unwrap_or(false),
            Err(_) => false,
        }
    }

    fn write(enabled_in_task_manager: bool) {
        if let Ok((run, _)) = hkcu().create_subkey(RUN_KEY) {
            let _ = run.set_value(NAME, &command_line());
        }
        if let Ok((approved, _)) = hkcu().create_subkey(APPROVED_KEY) {
            let mut bytes = vec![0u8; 12];
            bytes[0] = if enabled_in_task_manager { 2 } else { 3 };
            let _ = approved.set_raw_value(NAME, &winreg::RegValue { vtype: REG_BINARY, bytes });
        }
    }

    fn remove(name: &str) {
        if let Ok(run) = hkcu().open_subkey_with_flags(RUN_KEY, KEY_SET_VALUE) {
            let _ = run.delete_value(name);
        }
        if let Ok(approved) = hkcu().open_subkey_with_flags(APPROVED_KEY, KEY_SET_VALUE) {
            let _ = approved.delete_value(name);
        }
    }

    pub fn supported() -> bool {
        !cfg!(debug_assertions) // a development build would register the wrong program
    }

    pub fn enabled() -> bool {
        run_value(NAME).is_some() && !switched_off(NAME)
    }

    pub fn set(enabled: bool) {
        if enabled { write(true) } else { remove(NAME) }
    }

    /// Start with Windows is on by default: the first time a new install opens (no
    /// saved settings yet), Clarus adds its startup entry. A marker file makes this
    /// happen only once, so turning it off later sticks.
    pub fn apply_default() {
        if !supported() {
            return;
        }
        let marker = crate::settings::data_dir().join("startup-default-applied");
        if marker.exists() {
            return;
        }
        if !crate::settings::any_saved() {
            set(true);
        }
        let _ = fs::create_dir_all(crate::settings::data_dir());
        let _ = fs::write(marker, format!("{}\n", env!("CARGO_PKG_VERSION")));
    }
}

#[cfg(not(windows))]
mod imp {
    pub fn supported() -> bool { false }
    pub fn enabled() -> bool { false }
    pub fn set(_enabled: bool) {}
    pub fn apply_default() {}
}

pub use imp::*;
