// Small helpers shared by the rest of the app.
use std::ffi::OsStr;
use std::io::Read;
use std::process::{Command, Stdio};
use std::sync::mpsc;
use std::thread;
use std::time::{Duration, Instant};

/// A command that opens no console window on Windows.
pub fn command(program: impl AsRef<OsStr>) -> Command {
    #[allow(unused_mut)]
    let mut c = Command::new(program);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        c.creation_flags(CREATE_NO_WINDOW);
    }
    c
}

pub struct ToolOut {
    pub ok: bool,
    /// stdout and stderr together, trimmed
    pub out: String,
    pub stdout: String,
}

fn read_all(mut r: impl Read + Send + 'static) -> mpsc::Receiver<Vec<u8>> {
    let (tx, rx) = mpsc::channel();
    thread::spawn(move || {
        let mut buf = Vec::new();
        let _ = r.read_to_end(&mut buf);
        let _ = tx.send(buf);
    });
    rx
}

/// Runs a program and waits for it, at most `timeout_ms`: like Node's execFile.
pub fn run_tool(file: impl AsRef<OsStr>, args: &[&str], timeout_ms: u64) -> ToolOut {
    let failed = ToolOut { ok: false, out: String::new(), stdout: String::new() };
    let mut child = match command(file).args(args).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn() {
        Ok(c) => c,
        Err(_) => return failed,
    };
    let so = read_all(child.stdout.take().unwrap());
    let se = read_all(child.stderr.take().unwrap());
    let deadline = Instant::now() + Duration::from_millis(timeout_ms);
    let status = loop {
        match child.try_wait() {
            Ok(Some(s)) => break Some(s),
            Ok(None) if Instant::now() < deadline => thread::sleep(Duration::from_millis(20)),
            _ => {
                let _ = child.kill();
                let _ = child.wait();
                break None;
            }
        }
    };
    // A program can leave a helper running that keeps the pipes open (adb starts its
    // server that way), so the output is only waited for a moment after the exit.
    let grace = Duration::from_millis(500);
    let stdout = String::from_utf8_lossy(&so.recv_timeout(grace).unwrap_or_default()).to_string();
    let stderr = String::from_utf8_lossy(&se.recv_timeout(grace).unwrap_or_default()).to_string();
    ToolOut {
        ok: status.map(|s| s.success()).unwrap_or(false),
        out: format!("{stdout}{stderr}").trim().to_string(),
        stdout: stdout.trim().to_string(),
    }
}

/// The first line `where` (Windows) or `which` finds for a program, or "".
pub fn on_path(name: &str) -> String {
    let finder = if cfg!(windows) { "where" } else { "which" };
    let r = run_tool(finder, &[name], 5000);
    if !r.ok {
        return String::new();
    }
    r.stdout.lines().map(|l| l.trim()).find(|l| !l.is_empty()).unwrap_or("").to_string()
}

pub fn exe_name(name: &str) -> String {
    if cfg!(windows) { format!("{name}.exe") } else { name.to_string() }
}

pub fn now_ms() -> u64 {
    std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as u64).unwrap_or(0)
}

/// "2026-12-17-23-41-05" in UTC, like the Electron version's file names.
pub fn stamp() -> String {
    let secs = (now_ms() / 1000) as i64;
    let (days, rem) = (secs.div_euclid(86_400), secs.rem_euclid(86_400));
    // Howard Hinnant's civil-from-days
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + if m <= 2 { 1 } else { 0 };
    format!("{y:04}-{m:02}-{d:02}-{:02}-{:02}-{:02}", rem / 3600, rem % 3600 / 60, rem % 60)
}
