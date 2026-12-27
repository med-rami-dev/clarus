// The audio engine runs as its own program (engine/, C++). Clarus starts it and
// passes JSON lines both ways: commands to its stdin, events from its stdout.
use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use serde_json::{json, Value};
use tauri::{AppHandle, Emitter, Manager};

use crate::child::JsonChild;
use crate::log;

#[derive(Default)]
pub struct Engine {
    proc: JsonChild,
    restarts: Mutex<Vec<Instant>>,
    gen: Arc<AtomicU64>,
}

pub fn engine_path(app: &AppHandle) -> PathBuf {
    if let Ok(p) = std::env::var("CLARUS_ENGINE") {
        return PathBuf::from(p);
    }
    resource(app, &["engine-bin", &crate::util::exe_name("clarus_engine")])
}

/// A file that the installer puts next to Clarus (bundle.resources in tauri.conf.json).
pub fn resource(app: &AppHandle, parts: &[&str]) -> PathBuf {
    let mut p = app.path().resource_dir().unwrap_or_default();
    for part in parts {
        p.push(part);
    }
    p
}

impl Engine {
    pub fn is_running(&self) -> bool {
        self.proc.running()
    }

    pub fn start(&self, app: &AppHandle) {
        let file = engine_path(app);
        if !file.exists() {
            log::write("engine", &format!("not found at {}", file.display()));
            let _ = app.emit("engine-event", json!({ "event": "error", "message": format!("Audio engine not found at {}", file.display()) }));
            return;
        }
        let gen = self.gen.fetch_add(1, Ordering::SeqCst) + 1;
        let app2 = app.clone();
        let app3 = app.clone();
        let started = self.proc.start("engine", &file, &[], move |message| {
            // Lines the engine wants kept in clarus.log (like slow High quality frames)
            if message["event"] == "log" {
                log::write("engine", message["message"].as_str().unwrap_or(""));
                return;
            }
            let _ = app2.emit("engine-event", message);
        }, move |exit| on_exit(&app3, gen, exit));
        if let Err(err) = started {
            let _ = app.emit("engine-event", json!({ "event": "error", "message": format!("Audio engine failed to start: {err}") }));
            return;
        }
        // Watchdog: the engine answers "ping" from the same thread that runs every
        // other command. If it stops answering for 20 s it is stuck (or crashed and
        // Windows is holding it); it is ended, and on_exit starts a new one.
        let app4 = app.clone();
        let gens = self.gen.clone();
        thread::spawn(move || loop {
            thread::sleep(Duration::from_secs(3));
            if gens.load(Ordering::SeqCst) != gen {
                return;
            }
            let Some(state) = app4.try_state::<crate::AppState>() else { return };
            let e = &state.engine;
            if !e.is_running() {
                return;
            }
            e.send(&json!({ "cmd": "ping" }));
            if e.proc.quiet_ms() > 20_000 {
                e.proc.kill("it stopped answering for 20 seconds");
                return;
            }
        });
    }

    /// Never waits: a line the engine can't take right now is dropped.
    pub fn send(&self, command: &Value) {
        self.proc.send(command);
    }

    /// Asks the engine to put every program's sound back and stop, then waits for it
    /// at most `timeout_ms` (and ends it if it doesn't).
    pub fn stop(&self, timeout_ms: u64) {
        self.gen.fetch_add(1, Ordering::SeqCst);
        self.proc.stop(timeout_ms);
    }
}

/// The engine ended. If nobody asked it to (a crash, or the watchdog ended it), a
/// new one starts a second later, at most 3 times a minute, so a crash on one
/// setting can't loop forever. The window reopens the mic when "ready" comes.
fn on_exit(app: &AppHandle, gen: u64, exit: crate::child::Exit) {
    let Some(state) = app.try_state::<crate::AppState>() else { return };
    let engine = &state.engine;
    let current = engine.gen.load(Ordering::SeqCst) == gen;
    let quitting = state.quitting.load(Ordering::SeqCst);
    let mut restarting = false;
    if current && !exit.asked && !quitting {
        let mut r = engine.restarts.lock().unwrap();
        r.retain(|t| t.elapsed() < Duration::from_secs(60));
        if r.len() < 3 {
            r.push(Instant::now());
            restarting = true;
        } else {
            log::write("engine", "stopped 3 times in a minute; not restarting it again");
        }
    }
    let _ = app.emit("engine-event", json!({ "event": "engineExit", "code": exit.code, "restarting": restarting }));
    if restarting {
        let app2 = app.clone();
        thread::spawn(move || {
            thread::sleep(Duration::from_millis(1000));
            let state = app2.state::<crate::AppState>();
            if state.quitting.load(Ordering::SeqCst) || state.engine.is_running() || state.engine.gen.load(Ordering::SeqCst) != gen {
                return;
            }
            log::write("engine", "restarting it");
            state.engine.start(&app2);
        });
    }
}
