// Clarus's log file: %LOCALAPPDATA%\Clarus\logs\clarus.log. It records when the
// audio engine and the AI helpers start and end (with their exit codes), what
// they print as errors, restarts, and crashes of the app itself, so a problem on
// someone's PC can be looked at afterwards. Kept small: at 1 MB it moves to
// clarus.old.log and a new one starts.
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::sync::Mutex;

static LOCK: Mutex<()> = Mutex::new(());
const MAX: u64 = 1024 * 1024;

pub fn dir() -> PathBuf {
    if let Ok(p) = std::env::var("CLARUS_LOGS") {
        return PathBuf::from(p);
    }
    crate::models::root().parent().map(|p| p.join("logs")).unwrap_or_else(|| PathBuf::from("logs"))
}

pub fn path() -> PathBuf {
    dir().join("clarus.log")
}

pub fn write(tag: &str, msg: &str) {
    let _g = LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let file = path();
    let _ = fs::create_dir_all(dir());
    if fs::metadata(&file).map(|m| m.len() > MAX).unwrap_or(false) {
        let _ = fs::rename(&file, dir().join("clarus.old.log"));
    }
    if let Ok(mut f) = OpenOptions::new().create(true).append(true).open(&file) {
        let msg: String = msg.chars().take(2000).collect();
        let _ = writeln!(f, "{} [{tag}] {msg}", crate::util::stamp());
    }
    if cfg!(debug_assertions) {
        eprintln!("[{tag}] {msg}");
    }
}

/// A panic anywhere in the app is written to the log before the usual handling.
pub fn catch_panics() {
    let prev = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        write("app", &format!("crashed: {info}"));
        prev(info);
    }));
}
