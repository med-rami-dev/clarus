// A child program that speaks JSON lines: the audio engine, the AI helper and the
// translators. Nothing here ever blocks the caller:
//  - lines to the program go through a writer thread, so a program that stops
//    reading (hung, or crashed but not yet gone) can't freeze the window;
//  - the program's exit is watched without holding a lock, so stop() can always
//    kill it.
use std::io::{BufRead, BufReader, Write};
use std::path::Path;
use std::process::{Child, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::mpsc::{self, SyncSender, TrySendError};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::log;

struct Inner {
    name: &'static str,
    tx: Mutex<Option<SyncSender<String>>>,
    child: Mutex<Option<Child>>,
    running: AtomicBool,
    stopping: AtomicBool,
    last_line: AtomicU64, // ms since `born`
    born: Instant,
    pid: u32,
}

impl Inner {
    fn kill(&self) {
        if let Some(c) = self.child.lock().unwrap().as_mut() {
            let _ = c.kill();
        }
    }
}

#[derive(Default)]
pub struct JsonChild {
    cur: Mutex<Option<Arc<Inner>>>,
}

/// How a program ended: its exit code (None if it was killed or crashed hard) and
/// whether Clarus asked it to stop.
pub struct Exit {
    pub code: Option<i32>,
    pub asked: bool,
}

impl JsonChild {
    fn inner(&self) -> Option<Arc<Inner>> {
        self.cur.lock().unwrap().clone()
    }

    pub fn running(&self) -> bool {
        self.inner().is_some_and(|i| i.running.load(Ordering::SeqCst))
    }

    /// Starts the program (stopping one that runs). `on_line` gets each JSON line,
    /// `on_exit` is called once when it ends, for any reason.
    pub fn start(
        &self,
        name: &'static str,
        file: &Path,
        args: &[String],
        on_line: impl Fn(Value) + Send + 'static,
        on_exit: impl FnOnce(Exit) + Send + 'static,
    ) -> Result<(), String> {
        self.stop(1500);
        let mut child = crate::util::command(file)
            .args(args)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()
            .map_err(|e| {
                log::write(name, &format!("did not start ({}): {e}", file.display()));
                format!("{} did not start: {e}", file.display())
            })?;
        let mut stdin = child.stdin.take().unwrap();
        let stdout = child.stdout.take().unwrap();
        let stderr = child.stderr.take().unwrap();
        let pid = child.id();
        // a full queue means the program stopped reading: further lines are dropped
        let (tx, rx) = mpsc::sync_channel::<String>(512);
        let inner = Arc::new(Inner {
            name,
            tx: Mutex::new(Some(tx)),
            child: Mutex::new(Some(child)),
            running: AtomicBool::new(true),
            stopping: AtomicBool::new(false),
            last_line: AtomicU64::new(0),
            born: Instant::now(),
            pid,
        });
        *self.cur.lock().unwrap() = Some(inner.clone());
        log::write(name, &format!("started (pid {pid}) {}", file.display()));

        // writer: ends when the sender is dropped (stop) or the pipe breaks; dropping
        // stdin then tells the program to finish
        thread::spawn(move || {
            while let Ok(line) = rx.recv() {
                if writeln!(stdin, "{line}").and_then(|_| stdin.flush()).is_err() {
                    break;
                }
            }
        });

        let i2 = inner.clone();
        thread::spawn(move || {
            for line in BufReader::new(stderr).lines().map_while(Result::ok) {
                let line = line.trim();
                if !line.is_empty() {
                    log::write(i2.name, line);
                }
            }
        });

        let i3 = inner;
        thread::spawn(move || {
            for line in BufReader::new(stdout).lines() {
                let Ok(line) = line else { break };
                i3.last_line.store(i3.born.elapsed().as_millis() as u64, Ordering::SeqCst);
                // anything that is not JSON is ignored
                if let Ok(v) = serde_json::from_str::<Value>(&line) {
                    on_line(v);
                }
            }
            // the output closed: the program is ending. Wait for it without holding
            // the lock for long, and kill it if it lingers.
            let t0 = Instant::now();
            let code = loop {
                {
                    let mut g = i3.child.lock().unwrap();
                    match g.as_mut().map(|c| c.try_wait()) {
                        Some(Ok(Some(s))) => {
                            g.take();
                            break s.code();
                        }
                        Some(Ok(None)) => {
                            if t0.elapsed() > Duration::from_secs(3) {
                                if let Some(mut c) = g.take() {
                                    let _ = c.kill();
                                    let _ = c.wait();
                                }
                                break None;
                            }
                        }
                        _ => {
                            g.take();
                            break None;
                        }
                    }
                }
                thread::sleep(Duration::from_millis(50));
            };
            i3.running.store(false, Ordering::SeqCst);
            *i3.tx.lock().unwrap() = None;
            let asked = i3.stopping.load(Ordering::SeqCst);
            log::write(i3.name, &format!("ended (pid {}, code {}){}", i3.pid,
                code.map(|c| format!("{c} / 0x{:08X}", c as u32)).unwrap_or_else(|| "none".into()),
                if asked { "" } else { " without being asked" }));
            on_exit(Exit { code, asked });
        });
        Ok(())
    }

    /// Queues a line for the program. Never waits; false if it isn't running or
    /// has stopped reading.
    pub fn send(&self, v: &Value) -> bool {
        let Some(inner) = self.inner() else { return false };
        let g = inner.tx.lock().unwrap();
        let Some(tx) = g.as_ref() else { return false };
        match tx.try_send(v.to_string()) {
            Ok(()) => true,
            Err(TrySendError::Full(_)) => {
                log::write(inner.name, "not reading its input; a command was dropped");
                false
            }
            Err(TrySendError::Disconnected(_)) => false,
        }
    }

    /// Milliseconds since the program last wrote a line (or since it started).
    pub fn quiet_ms(&self) -> u64 {
        let Some(i) = self.inner() else { return 0 };
        i.born.elapsed().as_millis() as u64 - i.last_line.load(Ordering::SeqCst)
    }

    /// Asks the program to quit, waits at most `timeout_ms`, then kills it.
    pub fn stop(&self, timeout_ms: u64) {
        let Some(inner) = self.inner() else { return };
        if !inner.running.load(Ordering::SeqCst) {
            return;
        }
        inner.stopping.store(true, Ordering::SeqCst);
        if let Some(tx) = inner.tx.lock().unwrap().take() {
            let _ = tx.try_send(json!({ "cmd": "quit" }).to_string());
        } // dropping the sender closes its input once the queue is written
        let deadline = Instant::now() + Duration::from_millis(timeout_ms);
        while inner.running.load(Ordering::SeqCst) && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(20));
        }
        if inner.running.load(Ordering::SeqCst) {
            log::write(inner.name, "did not quit in time; ending it");
            inner.kill();
            let deadline = Instant::now() + Duration::from_millis(1500);
            while inner.running.load(Ordering::SeqCst) && Instant::now() < deadline {
                thread::sleep(Duration::from_millis(20));
            }
        }
    }

    /// Ends a program that has nothing to save and reads no commands (llama-server):
    /// asking it to quit only adds a wait, so it is ended straight away.
    pub fn end(&self) {
        let Some(inner) = self.inner() else { return };
        if !inner.running.load(Ordering::SeqCst) {
            return;
        }
        inner.stopping.store(true, Ordering::SeqCst);
        inner.tx.lock().unwrap().take();
        inner.kill();
        let deadline = Instant::now() + Duration::from_millis(1500);
        while inner.running.load(Ordering::SeqCst) && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(20));
        }
    }

    /// Ends a program that stopped answering. Its on_exit runs as for a crash.
    pub fn kill(&self, why: &str) {
        if let Some(inner) = self.inner() {
            log::write(inner.name, &format!("ending it: {why}"));
            inner.kill();
        }
    }
}
