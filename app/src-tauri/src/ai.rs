// Live captions and voice commands, app side.
//
//  clarus_ai (C++, engine/AiSource): hears Discord or the game, cuts phrases with
//      Silero VAD, writes them down with whisper.cpp; listens for "Clarus" on the
//      mic (which the engine sends it) and recognises the command with Vosk.
//  Translation: TranslateGemma 4B through llama.cpp's llama-server, or m2m100
//      through clarus_mt (CTranslate2). Both run as their own programs here.
//  The overlay: a see-through, always-on-top window that clicks pass through.
//
// Nothing is refused because of the PC: the app suggests models for the PC it
// sees and warns when a choice is likely too heavy, then does what you picked.
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::mpsc;
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use serde_json::{json, Value};
use tauri::{AppHandle, Emitter, Manager, WebviewUrl, WebviewWindowBuilder};

use crate::models;

// ---- a child program that speaks JSON lines ------------------------------------

// The helper and the translators run through crate::child, whose sends never wait.
type Proc = crate::child::JsonChild;

// ---- state ------------------------------------------------------------------------

#[derive(Default)]
pub struct Ai {
    helper: Proc,
    helper_lock: Mutex<()>,
    helper_gpu: AtomicBool,
    port: AtomicU64,
    hw: Mutex<Value>,
    pub downloads: Arc<models::Downloads>,
    translator: Mutex<Option<mpsc::Sender<Job>>>,
    translator_proc: Arc<Proc>,
    /// which translator is running ("translategemma|gpu|4"), so turning captions
    /// on again while it waits for an app doesn't restart a loaded model
    translator_key: Mutex<String>,
    /// the translator that ended before it was ready; not started again until
    /// captions are turned off and on (no endless restarts)
    translator_failed: Mutex<Option<String>>,
    captions: Mutex<CaptionCfg>,
    wake_cfg: Mutex<Option<Value>>,
    wake_cmd: Mutex<Option<Value>>,
    captions_on: AtomicBool,
    /// the window was told this run that lines already in the caption language
    /// are shown as they are (once per captions start)
    same_told: AtomicBool,
}

#[derive(Default, Clone)]
struct CaptionCfg {
    target: String, // language to show captions in, e.g. "en"
    translator: String, // "m2m100", "translategemma" or "" (no translation)
    #[allow(dead_code)]
    show_original: bool,
    /// translate the live words too (only when the translator is quick: TranslateGemma on the graphics card)
    live_mt: bool,
    /// names and game words to keep as they are (the user's list)
    terms: String,
    /// the dialect they speak, e.g. "ar-dz" (Whisper hears it as "ar")
    dialect: String,
    /// leave out the game's own voice lines ("Spike planted"): see callouts.rs
    skip_game: bool,
    /// the user's own lines to leave out
    skip_own: Vec<String>,
}

struct Job {
    id: u64,
    text: String,
    src: String,
    tgt: String,
    asr_ms: i64,
    /// how long the line waited for the speech model before it was written down
    wait_ms: i64,
    delay_ms: i64,
    started: Instant,
    /// false: the words so far, while the person is still talking
    done: bool,
    terms: String,
    dialect: String,
    /// which start of captions this line belongs to
    run: u64,
}

/// Counts the starts of captions. A line still being translated when captions
/// start again belongs to the old start and is not shown (its number may be
/// used again by the new start).
static CAPTION_RUN: AtomicU64 = AtomicU64::new(0);

fn exe(app: &AppHandle, name: &str) -> PathBuf {
    crate::engine::resource(app, &["engine-bin", &crate::util::exe_name(name)])
}

// ---- hardware and tiers -------------------------------------------------------------

/// Light, balanced or high, from what the PC has. It only picks defaults.
pub fn recommend(hw: &Value) -> Value {
    let ram = hw["ramMB"].as_u64().unwrap_or(8000);
    let threads = hw["threads"].as_u64().unwrap_or(4);
    let cores = hw["cores"].as_u64().unwrap_or(threads / 2);
    let gpu = hw["gpus"].as_array().and_then(|g| g.iter().filter(|g| !g["integrated"].as_bool().unwrap_or(false)).max_by_key(|g| g["vramMB"].as_u64().unwrap_or(0)).cloned());
    let vram = gpu.as_ref().and_then(|g| g["vramMB"].as_u64()).unwrap_or(0);
    let (tier, whisper, translator, use_gpu) = if vram >= 7500 && ram >= 15000 {
        ("high", "whisper-turbo", "translategemma", true)
    } else if vram >= 3500 && ram >= 12000 {
        ("balanced", "whisper-small", if vram >= 4500 { "translategemma" } else { "m2m100" }, true)
    } else if ram >= 12000 && cores >= 6 {
        ("balanced", "whisper-small", "m2m100", vram >= 2000)
    } else {
        // a small card still takes Whisper off the CPU, which the game needs more
        ("light", "whisper-base", "m2m100", vram >= 2000)
    };
    // the graphics card build of the speech helper needs AVX2 too
    let use_gpu = use_gpu && hw["avx2"].as_bool() != Some(false);
    json!({ "tier": tier, "whisper": whisper, "translator": translator, "gpu": use_gpu, "vramMB": vram,
            "gpuName": gpu.map(|g| g["name"].clone()).unwrap_or(Value::Null),
            "threads": (cores.max(2) - 1).min(8) })
}

/// What might go wrong with a choice on this PC, in plain words. Empty = fine.
pub fn warnings(hw: &Value, whisper: &str, translator: &str, use_gpu: bool) -> Vec<String> {
    let mut out = vec![];
    let ram = hw["ramMB"].as_u64().unwrap_or(8000);
    let cores = hw["cores"].as_u64().unwrap_or(4);
    let rec = recommend(hw);
    let vram = rec["vramMB"].as_u64().unwrap_or(0);
    let gpu_on = use_gpu && vram > 0;
    if hw["avx2"].as_bool() == Some(false) {
        out.push("This CPU is older (no AVX2), so speech to text runs 2 to 3 times slower.".into());
    }
    match whisper {
        "whisper-turbo" if !gpu_on => out.push("Large v3 Turbo without a graphics card will likely lag several seconds behind and take a lot of CPU while you play.".into()),
        "whisper-turbo" if vram < 2000 => out.push("Large v3 Turbo needs about 2 GB of graphics memory; your card may run short alongside a game.".into()),
        "whisper-small" if !gpu_on && cores < 6 => out.push("Whisper Small on a CPU with fewer than 6 cores may lag behind and can lower your game's frame rate.".into()),
        _ => {}
    }
    match translator {
        "translategemma" if !gpu_on => out.push("TranslateGemma on the CPU takes several seconds per line and a lot of CPU. The light translator is a better fit for this PC.".into()),
        "translategemma" if vram < 4500 => out.push(format!("TranslateGemma needs about 3.5 GB of graphics memory and your card has {:.0} GB, shared with the game. It may stutter or fall back to the CPU.", vram as f64 / 1024.0)),
        "translategemma" if ram < 12000 => out.push("TranslateGemma with less than 12 GB of RAM may make Windows slow while a game runs.".into()),
        "m2m100" if ram < 6000 => out.push("With less than 6 GB of RAM, translation may make the game stutter.".into()),
        _ => {}
    }
    if gpu_on && whisper == "whisper-turbo" && translator == "translategemma" && vram > 0 && vram < 7000 {
        out.push(format!("Large v3 Turbo and TranslateGemma together use about 5 GB of graphics memory, and your card has {:.0} GB shared with the game. If captions get slow, pick the light translator.", vram as f64 / 1024.0));
    }
    if ram < 8000 {
        out.push("With less than 8 GB of RAM, live captions may slow your game down.".into());
    }
    out
}

// ---- languages ----------------------------------------------------------------------

/// The languages offered for captions: in both Whisper and m2m100 (TranslateGemma
/// covers them too). Code -> English name, used in TranslateGemma's prompt.
pub const LANGS: [(&str, &str); 40] = [
    ("en", "English"), ("ar", "Arabic"), ("fr", "French"), ("es", "Spanish"), ("pt", "Portuguese"), ("de", "German"),
    ("it", "Italian"), ("ru", "Russian"), ("tr", "Turkish"), ("pl", "Polish"), ("nl", "Dutch"), ("sv", "Swedish"),
    ("uk", "Ukrainian"), ("ro", "Romanian"), ("el", "Greek"), ("cs", "Czech"), ("hu", "Hungarian"), ("fi", "Finnish"),
    ("da", "Danish"), ("no", "Norwegian"), ("he", "Hebrew"), ("fa", "Persian"), ("ur", "Urdu"), ("hi", "Hindi"),
    ("bn", "Bengali"), ("id", "Indonesian"), ("ms", "Malay"), ("tl", "Filipino"), ("vi", "Vietnamese"), ("th", "Thai"),
    ("zh", "Chinese"), ("ja", "Japanese"), ("ko", "Korean"), ("sr", "Serbian"), ("hr", "Croatian"), ("bg", "Bulgarian"),
    ("sk", "Slovak"), ("lt", "Lithuanian"), ("sw", "Swahili"), ("ta", "Tamil"),
];

/// Spoken dialects (only for "They speak"): Whisper hears them as the base
/// language, nudged by a few everyday words in the dialect's own spelling, and
/// TranslateGemma is told the dialect by name so it reads it as such.
pub const DIALECTS: [(&str, &str, &str); 4] = [
    ("ar-dz", "Algerian Arabic (Darija)", "واش راك خويا، كيما حبيت، بزاف، ماكانش مشكل، نروحو، صحا."),
    ("ar-ma", "Moroccan Arabic (Darija)", "واش نتا لاباس، بغيت، دابا، بزاف، مزيان، صافي."),
    ("ar-tn", "Tunisian Arabic", "شنوة، برشا، باهي، توة، نحب، يعيشك."),
    ("ar-eg", "Egyptian Arabic", "ازيك يا صاحبي، عايز، كده، أوي، ماشي، يلا."),
];

fn lang_name(code: &str) -> String {
    if let Some(d) = DIALECTS.iter().find(|d| d.0 == code) {
        return d.1.to_string();
    }
    LANGS.iter().find(|l| l.0 == code).map(|l| l.1.to_string()).unwrap_or_else(|| code.to_string())
}

// ---- the helper (clarus_ai) ------------------------------------------------------------

impl Ai {
    fn ensure_helper(&self, app: &AppHandle, want_gpu: bool) -> Result<(), String> {
        // captions and voice commands can both ask at once; one helper is started
        let _one = self.helper_lock.lock().unwrap_or_else(|e| e.into_inner());
        let gpu_exe = models::path_of("ai-vulkan").map(|d| d.join(crate::util::exe_name("clarus_ai_vulkan")));
        // the GPU build is made for AVX2 CPUs too; older CPUs keep the compatible CPU build
        let avx2 = self.hw.lock().unwrap()["avx2"].as_bool() != Some(false);
        let use_gpu = want_gpu && avx2 && gpu_exe.as_ref().is_some_and(|p| p.exists());
        if self.helper.running() && self.helper_gpu.load(Ordering::SeqCst) == use_gpu {
            return Ok(());
        }
        // CPU builds: AVX2 for most PCs, a compatible one for older CPUs
        let cpu_file = if !avx2 { exe(app, "clarus_ai_compat") } else { exe(app, "clarus_ai") };
        let mut ok = false;
        if use_gpu {
            ok = self.spawn_helper(app, &gpu_exe.unwrap(), true)?;
            if !ok {
                // e.g. no Vulkan driver on this PC: speech runs on the CPU instead
                crate::log::write("ai helper", "the graphics card helper did not start; using the CPU one");
                let _ = app.emit("ai-event", json!({ "event": "gpuFallback" }));
            }
        }
        if !ok && !self.spawn_helper(app, &cpu_file, false)? {
            return Err("The AI helper did not start. See the log in Settings > Reset > Log file.".into());
        }
        // a new helper (e.g. switched to the graphics card for captions) must pick
        // voice commands up again where the old one was
        let wake = self.wake_cmd.lock().unwrap().clone();
        if let Some(cmd) = wake {
            self.helper.send(&cmd);
            let state = app.state::<crate::AppState>();
            let port = self.port.load(Ordering::SeqCst);
            if port > 0 {
                state.engine.send(&json!({ "cmd": "ai.connect", "port": port }));
            }
        }
        Ok(())
    }

    /// Starts one helper build and waits for its "ready" (which carries the mic
    /// link's port). False if it ended or never answered.
    fn spawn_helper(&self, app: &AppHandle, file: &PathBuf, gpu: bool) -> Result<bool, String> {
        self.port.store(0, Ordering::SeqCst);
        let app2 = app.clone();
        let app3 = app.clone();
        self.helper.start("ai helper", file, &[], move |v| on_helper_event(&app2, v), move |exit| {
            let _ = app3.emit("ai-event", json!({ "event": "helperExit", "code": exit.code, "asked": exit.asked }));
        })?;
        self.helper_gpu.store(gpu, Ordering::SeqCst);
        let deadline = Instant::now() + Duration::from_secs(10);
        while self.port.load(Ordering::SeqCst) == 0 && Instant::now() < deadline {
            if !self.helper.running() {
                return Ok(false);
            }
            thread::sleep(Duration::from_millis(20));
        }
        if self.port.load(Ordering::SeqCst) == 0 {
            self.helper.stop(500);
            return Ok(false);
        }
        Ok(true)
    }

    fn translator_running_or_captions(&self) -> bool {
        self.captions_on.load(Ordering::SeqCst)
    }

    pub fn stop_all(&self) {
        self.helper.stop(1500);
        self.translator_proc.end();
    }
}

fn on_helper_event(app: &AppHandle, v: Value) {
    let ai = &app.state::<crate::AppState>().ai;
    match v["event"].as_str().unwrap_or("") {
        "ready" => {
            ai.port.store(v["port"].as_u64().unwrap_or(0), Ordering::SeqCst);
            return;
        }
        "hw" => {
            *ai.hw.lock().unwrap() = v.clone();
        }
        "caption" => {
            let cfg = ai.captions.lock().unwrap().clone();
            let src = v["lang"].as_str().unwrap_or("").to_string();
            let text = v["text"].as_str().unwrap_or("").to_string();
            let id = v["id"].as_u64().unwrap_or(0);
            let done = v["final"].as_bool().unwrap_or(true);
            if done && text.is_empty() {
                // the live words shown for this line turned out to be nothing
                show_caption(app, json!({ "id": id, "text": "", "final": true }));
                return;
            }
            if let Some(line) = crate::callouts::matches(&text, cfg.skip_game, &cfg.skip_own) {
                // the game's own voice ("Spike planted") or a line the user chose to skip:
                // not captioned, not translated
                if done {
                    crate::log::write("captions", &format!("line {id} not shown: a game voice line or one you skip (heard \"{}\", matches \"{line}\")",
                        text.chars().take(80).collect::<String>()));
                    show_caption(app, json!({ "id": id, "text": "", "final": true }));
                }
                return;
            }
            let needs = !cfg.translator.is_empty() && !cfg.target.is_empty() && src != cfg.target && !text.is_empty()
                && (done || cfg.live_mt);
            if needs {
                if let Some(tx) = ai.translator.lock().unwrap().as_ref() {
                    let _ = tx.send(Job { id, text, src, tgt: cfg.target.clone(), asr_ms: v["asrMs"].as_i64().unwrap_or(0), wait_ms: v["waitMs"].as_i64().unwrap_or(0),
                                          delay_ms: v["delayMs"].as_i64().unwrap_or(0), started: Instant::now(), done,
                                          terms: cfg.terms.clone(), dialect: cfg.dialect.clone(), run: CAPTION_RUN.load(Ordering::SeqCst) });
                    return;
                }
            }
            if done {
                // why it isn't translated, so the log never leaves it a mystery
                let why = if cfg.translator.is_empty() || cfg.target.is_empty() {
                    "no translation picked".to_string()
                } else if src == cfg.target {
                    format!("already in the caption language ({src})")
                } else {
                    "the translator isn't running".to_string()
                };
                crate::log::write("captions", &format!("line {id}: {:.1} s of speech in {}, written down in {} ms, waited {} ms for the speech model, on screen {} ms after they stopped (not translated: {why})",
                    v["audioMs"].as_i64().unwrap_or(0) as f64 / 1000.0, if src.is_empty() { "?" } else { &src },
                    v["asrMs"].as_i64().unwrap_or(0), v["waitMs"].as_i64().unwrap_or(0), v["delayMs"].as_i64().unwrap_or(0)));
                if src == cfg.target && !cfg.translator.is_empty() && !ai.same_told.swap(true, Ordering::SeqCst) {
                    let _ = app.emit("ai-event", json!({ "event": "captions.sameLanguage", "lang": src }));
                }
            }
            show_caption(app, json!({ "id": id, "text": text, "lang": src, "original": Value::Null, "final": done,
                                      "delayMs": v["delayMs"], "asrMs": v["asrMs"], "mtMs": 0 }));
            return;
        }
        "caption.dropped" => {
            crate::log::write("captions", &format!("line {} not shown: {}{}", v["id"].as_i64().unwrap_or(0), v["reason"].as_str().unwrap_or("?"),
                match v["text"].as_str() { Some(t) if !t.is_empty() => format!(" (heard \"{}\")", t.chars().take(80).collect::<String>()), _ => String::new() }));
            return;
        }
        // voice commands: what was heard and why it did or didn't run, so a missed
        // command can be traced in clarus.log
        ev @ ("wake" | "wake.near" | "wake.rejected" | "command" | "command.fail" | "command.cancel" | "command.end") => {
            let num = |k: &str| v[k].as_f64().unwrap_or(0.0);
            let heard = v["heard"].as_str().unwrap_or("").chars().take(80).collect::<String>();
            let line = match ev {
                "wake" if v["test"].as_bool() == Some(true) => "Test: listening for a command".to_string(),
                "wake" => format!("heard \"Clarus\" (score {:.2}, voice match {:.2}), listening for the command", num("score"), num("voice")),
                "wake.near" => format!("\"Clarus\" nearly counted (score {:.2}, needs {:.2}); a higher Sensitivity would take it", num("score"), num("threshold")),
                "wake.rejected" => format!("heard \"Clarus\" (score {:.2}) but it didn't sound like your taught voice (match {:.2}, needs {:.2})", num("score"), num("voice"), num("match")),
                "command" => format!("command {} (heard \"{heard}\")", v["id"].as_str().unwrap_or("?")),
                "command.fail" => format!("heard \"{heard}\", which isn't one of the commands"),
                "command.cancel" => format!("no command after \"Clarus\" ({} ms of voice)", num("voiceMs") as i64),
                _ => format!("stopped listening after {} ms ({}), voice above {:.0} dB", num("listenedMs") as i64, v["endedBy"].as_str().unwrap_or("?"), num("voiceDb")),
            };
            crate::log::write("voice commands", &line);
        }
        ev @ ("captions.started" | "captions.error" | "captions.stopped" | "captions.slow" | "captions.model" | "wake.ready" | "wake.error" | "gpuFallback") => {
            let msg = v["message"].as_str().unwrap_or("");
            crate::log::write("ai helper", &format!("{ev} {msg}").trim().to_string());
        }
        _ => {}
    }
    let _ = app.emit("ai-event", v);
}

fn show_caption(app: &AppHandle, c: Value) {
    let _ = app.emit("caption", c);
}

// ---- translation ------------------------------------------------------------------------

fn start_translator(app: &AppHandle, which: &str, use_gpu: bool, threads: u64) -> Result<(), String> {
    let ai = &app.state::<crate::AppState>().ai;
    let key = format!("{which}|{use_gpu}|{threads}");
    // Already running with the same settings (captions start again every few
    // seconds while they wait for the app to open): keep the loaded model.
    if !which.is_empty() && *ai.translator_key.lock().unwrap() == key && ai.translator_proc.running() && ai.translator.lock().unwrap().is_some() {
        return Ok(());
    }
    ai.translator_proc.end();
    *ai.translator.lock().unwrap() = None;
    *ai.translator_key.lock().unwrap() = key.clone();
    if which.is_empty() {
        return Ok(());
    }
    // It ended before it was ready last time: captions show the original words
    // until they're turned off and on again, instead of restarting it forever.
    if ai.translator_failed.lock().unwrap().as_deref() == Some(key.as_str()) {
        translator_failed(app, which);
        return Ok(());
    }
    let model = models::path_of(which).ok_or("The translation model is not downloaded yet")?;
    let (tx, rx) = mpsc::channel::<Job>();
    let app2 = app.clone();
    if which == "m2m100" {
        // clarus_mt: one JSON line per sentence
        let (rtx, rrx) = mpsc::channel::<Value>();
        let proc = ai.translator_proc.clone();
        proc.start("translator", &exe(app, "clarus_mt"), &["--model".into(), model.display().to_string(), "--threads".into(), threads.min(4).to_string()],
                   move |v| { let _ = rtx.send(v); }, |_| {})?;
        thread::spawn(move || {
            while let Ok(first) = rx.recv() {
              for job in batch(&app2, first, &rx) {
                if !proc.running() {
                    finish(&app2, &job, None); // show the original words
                    continue;
                }
                proc.send(&json!({ "id": job.id, "text": job.text, "src": job.src, "tgt": job.tgt }));
                // wait for its answer (skip "ready" and late answers to older lines)
                let answer = loop {
                    match rrx.recv_timeout(Duration::from_secs(8)) {
                        Ok(v) if v["id"].as_u64() == Some(job.id) => break Some(v),
                        Ok(_) => continue,
                        Err(_) => break None,
                    }
                };
                if answer.is_none() && job.done {
                    crate::log::write("captions", &format!("line {}: the translator didn't answer in 8 s, shown untranslated", job.id));
                }
                finish(&app2, &job, answer.and_then(|a| a["text"].as_str().map(String::from)));
              }
            }
        });
    } else {
        // llama-server from the downloaded pack, on the graphics card if wanted
        let dir = models::path_of("llama-cpp").ok_or("The TranslateGemma runner is not downloaded yet")?;
        let port = 47700 + (std::process::id() % 90) as u16;
        // --no-jinja: Clarus writes TranslateGemma's prompt itself and calls
        // /completion, so llama-server must not parse the model's chat template
        // (its strict format makes llama-server quit on load); the plain built-in
        // gemma template stands in for it. One slot and no
        // prompt cache keep memory low while a game runs.
        let mut args = vec!["-m".to_string(), model.display().to_string(), "--host".into(), "127.0.0.1".into(), "--port".into(), port.to_string(),
                            "-c".into(), "3072".into(), "-np".into(), "1".into(), "-t".into(), threads.to_string(),
                            "--no-jinja".into(), "--chat-template".into(), "gemma".into(), "--cache-ram".into(), "0".into(), "--no-ui".into()];
        // the same llama.cpp build does both; -ngl 0 keeps every layer on the CPU
        args.extend(["-ngl".into(), (if use_gpu { "99" } else { "0" }).into()]);
        let proc = ai.translator_proc.clone();
        let server = models::find_file(&dir, &crate::util::exe_name("llama-server"))
            .ok_or("The TranslateGemma runner is incomplete (llama-server is missing). Delete it in Settings and download it again.")?;
        proc.start("translator", &server, &args, |_| {}, |_| {})?;
        let which2 = which.to_string();
        thread::spawn(move || {
            let http = reqwest::blocking::Client::builder().timeout(Duration::from_secs(30)).build().unwrap();
            // wait until the model is loaded, or until llama-server ends
            let t0 = Instant::now();
            let mut ready = false;
            while t0.elapsed() < Duration::from_secs(120) && proc.running() {
                if http.get(format!("http://127.0.0.1:{port}/health")).send().map(|r| r.status().is_success()).unwrap_or(false) {
                    ready = true;
                    break;
                }
                thread::sleep(Duration::from_millis(300));
            }
            let ai = &app2.state::<crate::AppState>().ai;
            if ready {
                crate::log::write("translator", &format!("ready after {} ms", t0.elapsed().as_millis()));
                let _ = app2.emit("ai-event", json!({ "event": "translator.ready", "loadMs": t0.elapsed().as_millis() as u64 }));
            } else if *ai.translator_key.lock().unwrap() == key {
                // ended or never answered: no restart loop, captions go on untranslated
                proc.end();
                *ai.translator_failed.lock().unwrap() = Some(key.clone());
                crate::log::write("translator", "did not get ready; captions show the original words");
                translator_failed(&app2, &which2);
            }
            // The conversation so far: TranslateGemma sees the last few lines and
            // its own translations as earlier turns, so it follows the topic, a
            // sentence cut in two, and keeps names the same. llama-server keeps
            // those turns in memory between lines, so they cost little.
            let mut history: Vec<Turn> = Vec::new();
            let mut last_line = Instant::now();
            while let Ok(first) = rx.recv() {
              for job in batch(&app2, first, &rx) {
                if !ready || !proc.running() {
                    finish(&app2, &job, None); // show the original words right away
                    continue;
                }
                if last_line.elapsed() > Duration::from_secs(90) || history.last().is_some_and(|h| h.tgt != job.tgt) {
                    history.clear(); // a new conversation (or another language to show)
                }
                // Greedy (temperature 0) and a length cap that follows the line: the
                // model can't wander off and write more than was said.
                let ask = |hist: &[Turn]| -> Option<String> {
                    let body = json!({ "prompt": gemma_prompt(hist, &job), "n_predict": max_tokens(&job.text),
                                       "temperature": 0.0, "top_k": 1, "repeat_penalty": 1.0, "cache_prompt": true,
                                       "stop": ["<end_of_turn>", "<start_of_turn>", "\n\n"] });
                    http.post(format!("http://127.0.0.1:{port}/completion")).json(&body).send().ok()
                        .and_then(|r| r.json::<Value>().ok()).and_then(|v| v["content"].as_str().map(clean_output))
                };
                let mut out = ask(&history);
                let mut told = false;
                // Made up? Far longer than what was said, or the answer to an
                // earlier line again: ask once more without the earlier lines,
                // and if that is still wrong, show the spoken words instead.
                if let Some(why) = out.as_deref().and_then(|t| invented(&job.text, t, &history)) {
                    let again = ask(&[]);
                    let still = again.as_deref().and_then(|t| invented(&job.text, t, &[]));
                    if job.done {
                        crate::log::write("captions", &format!("line {}: translation looked made up ({why}); {}", job.id,
                            if still.is_none() { "asked again without the earlier lines" } else { "shown untranslated" }));
                    }
                    told = job.done;
                    out = if still.is_none() { again } else { None };
                }
                if out.is_none() && job.done && !told {
                    crate::log::write("captions", &format!("line {}: TranslateGemma gave no answer, shown untranslated", job.id));
                }
                if job.done {
                    last_line = Instant::now();
                    if let Some(t) = out.as_ref().filter(|t| !t.is_empty()) {
                        history.push(Turn { src: job.src.clone(), tgt: job.tgt.clone(), text: job.text.clone(), out: t.clone() });
                        // keep 2 to 4 lines: dropping 2 at once keeps the start of
                        // the prompt the same most of the time (nothing to redo)
                        if history.len() > 4 {
                            history.drain(..2);
                        }
                    }
                }
                finish(&app2, &job, out);
              }
            }
        });
    }
    *ai.translator.lock().unwrap() = Some(tx);
    Ok(())
}

/// Room for the translation: about twice the line's length in tokens (a token is
/// 3 to 4 characters), so a short line can't turn into a paragraph.
fn max_tokens(text: &str) -> u64 {
    (text.chars().count() as u64 * 2 / 3 + 16).min(160)
}

/// What the model wrote, without a label or quotes it sometimes puts around it.
fn clean_output(raw: &str) -> String {
    let mut t = raw.trim();
    for label in ["Translation:", "Traduction :", "Translation :", "English:", "الترجمة:"] {
        if let Some(rest) = t.strip_prefix(label) { t = rest.trim(); }
    }
    let t = t.lines().next().unwrap_or("").trim();
    t.trim_matches(|c| c == '"' || c == '«' || c == '»' || c == '“' || c == '”').trim().to_string()
}

/// Why a translation looks invented, if it does: much longer than the words that
/// were said, the same as an earlier line's translation (the model repeated
/// itself), or the same few words over and over.
fn invented(src: &str, out: &str, history: &[Turn]) -> Option<String> {
    let (n_in, n_out) = (src.chars().count(), out.chars().count());
    if n_out > n_in * 3 + 25 {
        return Some(format!("{n_out} characters for {n_in} said"));
    }
    if n_out > 12 && history.iter().any(|h| h.out.trim() == out.trim() && h.text.trim() != src.trim()) {
        return Some("same as an earlier line".into());
    }
    let words: Vec<&str> = out.split_whitespace().collect();
    if words.len() >= 8 {
        let mut uniq: Vec<&str> = words.iter().map(|w| w.trim_matches(|c: char| !c.is_alphanumeric())).collect();
        uniq.sort_unstable();
        uniq.dedup();
        if uniq.len() * 3 < words.len() {
            return Some("the same words over and over".into());
        }
    }
    None
}

/// One earlier line of the conversation and how it was translated.
struct Turn {
    src: String,
    tgt: String,
    text: String,
    out: String,
}

/// The user's names and game words: one line, comma separated, at most 200 characters.
fn clean_terms(v: &Value) -> String {
    let raw = v.as_str().unwrap_or("");
    let parts: Vec<&str> = raw.split([',', ';', '\n']).map(|p| p.trim()).filter(|p| !p.is_empty()).collect();
    let mut out = parts.join(", ");
    if out.chars().count() > 200 {
        out = out.chars().take(200).collect();
    }
    out
}

/// TranslateGemma's own request, with a little more to go on: the line comes
/// from a voice chat and may be half a sentence, so it reads the earlier lines
/// (sent as earlier turns) and translates the meaning, not word for word.
fn gemma_ask(src: &str, tgt: &str, terms: &str, dialect: &str, text: &str) -> String {
    // heard as Arabic and set to Algerian Arabic: say so, it changes the meaning of many words
    let src = if !dialect.is_empty() && dialect.split('-').next() == Some(src) { dialect } else { src };
    let (sn, tn) = (lang_name(src), lang_name(tgt));
    let keep = if terms.is_empty() { String::new() } else { format!("Keep these names and words exactly as they are: {terms}.\n") };
    format!("<start_of_turn>user\nYou are a professional {sn} ({src}) to {tn} ({tgt}) translator. Your goal is to accurately convey the meaning and nuances of the original {sn} text while adhering to {tn} grammar, vocabulary, and cultural sensitivities.\n\
The text is spoken in a live voice chat and may be half a sentence. The earlier lines are only there to help you understand it: translate this text alone, naturally, not word for word. Never add words, sentences, answers or questions that are not in it. If it is only a few words, the translation is only a few words.\n\
{keep}Produce only the {tn} translation, without any additional explanations or commentary. Please translate the following {sn} text into {tn}:\n\n\n{text}<end_of_turn>\n")
}

fn gemma_prompt(history: &[Turn], job: &Job) -> String {
    // stay well inside the 3072-token window (about 4 characters a token)
    let mut from = 0;
    let size = |h: &[Turn]| h.iter().map(|t| 560 + t.text.len() + t.out.len()).sum::<usize>();
    while from < history.len() && size(&history[from..]) > 7000 {
        from += 1;
    }
    let mut p = String::new();
    for h in &history[from..] {
        p += &gemma_ask(&h.src, &h.tgt, &job.terms, &job.dialect, &h.text);
        p += &format!("<start_of_turn>model\n{}<end_of_turn>\n", h.out);
    }
    p += &gemma_ask(&job.src, &job.tgt, &job.terms, &job.dialect, &job.text);
    p += "<start_of_turn>model\n";
    p
}

fn translator_failed(app: &AppHandle, which: &str) {
    let name = if which == "m2m100" { "The light translator" } else { "TranslateGemma" };
    let _ = app.emit("ai-event", json!({ "event": "translator.error",
        "message": format!("{name} couldn't start, so captions show the original words. The log in Settings > Reset has the details.") }));
}

/// What to translate next. Live words are only worth translating if nothing newer
/// is waiting; finished lines are all translated, in order. Only if the
/// translator falls more than 3 lines behind are the oldest shown untranslated
/// (and logged), so captions never lag further and further.
fn batch(app: &AppHandle, first: Job, rx: &mpsc::Receiver<Job>) -> Vec<Job> {
    let mut all = vec![first];
    while let Ok(next) = rx.try_recv() {
        all.push(next);
    }
    let last = all.len() - 1;
    let mut out: Vec<Job> = all.into_iter().enumerate().filter(|(i, j)| j.done || *i == last).map(|(_, j)| j).collect();
    let finals = out.iter().filter(|j| j.done).count();
    if finals > 3 {
        let mut skip = finals - 3;
        out.retain(|j| {
            if j.done && skip > 0 {
                skip -= 1;
                crate::log::write("captions", &format!("line {}: translator behind, shown untranslated", j.id));
                finish(app, j, None);
                return false;
            }
            true
        });
    }
    out
}

fn finish(app: &AppHandle, job: &Job, translated: Option<String>) {
    if job.run != CAPTION_RUN.load(Ordering::SeqCst) {
        return; // from before captions started again
    }
    let mt = job.started.elapsed().as_millis() as i64;
    let ok = translated.as_ref().is_some_and(|t| !t.is_empty());
    let (text, original) = match translated {
        Some(t) if !t.is_empty() => (t, Value::String(job.text.clone())),
        _ => (job.text.clone(), Value::Null), // show the original rather than nothing
    };
    if job.done {
        crate::log::write("captions", &format!("line {} in {}: written down in {} ms, waited {} ms for the speech model, translated to {} in {} ms{}, on screen {} ms after they stopped",
            job.id, job.src, job.asr_ms, job.wait_ms, job.tgt, mt, if ok { "" } else { " (failed)" }, job.delay_ms + mt));
    }
    show_caption(app, json!({ "id": job.id, "text": text, "lang": job.src, "original": original, "final": job.done,
                              "asrMs": job.asr_ms, "mtMs": mt, "delayMs": job.delay_ms + mt }));
}

// ---- the overlay window --------------------------------------------------------------------

fn overlay(app: &AppHandle, show: bool, pos: Option<(i32, i32)>) -> Result<(), String> {
    if let Some(w) = app.get_webview_window("captions") {
        if show {
            let was = w.is_visible().unwrap_or(false);
            let _ = w.show();
            keep_on_screen(&w);
            pin_on_top(&w);
            if !was { log_overlay(&w, "shown"); }
            keep_overlay_up(app);
        } else if w.is_visible().unwrap_or(false) {
            let _ = w.hide();
            crate::log::write("captions", "caption box hidden");
        }
        return Ok(());
    }
    if !show {
        return Ok(());
    }
    let w = WebviewWindowBuilder::new(app, "captions", WebviewUrl::App("overlay.html".into()))
        .title("Clarus captions")
        .inner_size(900.0, 200.0)
        .decorations(false)
        .transparent(true)
        .shadow(false)
        .always_on_top(true)
        .skip_taskbar(true)
        .focused(false)
        .resizable(false)
        .visible(false)
        .build()
        .map_err(|e| e.to_string())?;
    // where you last arranged it, else bottom middle of the screen above the taskbar
    if let Some((x, y)) = pos {
        let _ = w.set_position(tauri::PhysicalPosition::new(x, y));
    } else if let Ok(Some(m)) = w.primary_monitor() {
        let (s, p, f) = (m.size(), m.position(), m.scale_factor());
        let (ww, wh) = (900.0 * f, 200.0 * f);
        let _ = w.set_position(tauri::PhysicalPosition::new(p.x + ((s.width as f64 - ww) / 2.0) as i32, p.y + (s.height as f64 * 0.78 - wh / 2.0) as i32));
    }
    let _ = w.set_ignore_cursor_events(true); // clicks go to the game
    let _ = w.show();
    keep_on_screen(&w);
    pin_on_top(&w);
    log_overlay(&w, "shown");
    keep_overlay_up(app);
    Ok(())
}

fn log_overlay(w: &tauri::WebviewWindow, what: &str) {
    let pos = w.outer_position().map(|p| format!("{}, {}", p.x, p.y)).unwrap_or_else(|_| "?".into());
    let size = w.outer_size().map(|s| format!("{}x{}", s.width, s.height)).unwrap_or_else(|_| "?".into());
    let screen = w.current_monitor().ok().flatten().map(|m| format!("{}x{}", m.size().width, m.size().height))
        .unwrap_or_else(|| "no screen".into());
    crate::log::write("captions", &format!("caption box {what} at {pos} ({size}), screen {screen}"));
}

/// A saved place can be off every screen after a game changes the resolution or a
/// monitor is unplugged: then the box goes back to the bottom middle of the main one.
fn keep_on_screen(w: &tauri::WebviewWindow) {
    let (Ok(p), Ok(sz)) = (w.outer_position(), w.outer_size()) else { return };
    let mons = w.available_monitors().unwrap_or_default();
    let cx = p.x + sz.width as i32 / 2;
    let cy = p.y + sz.height as i32 / 2;
    let inside = mons.iter().any(|m| {
        let (mp, ms) = (m.position(), m.size());
        cx >= mp.x && cx < mp.x + ms.width as i32 && cy >= mp.y && cy < mp.y + ms.height as i32
    });
    if inside || mons.is_empty() {
        return;
    }
    if let Ok(Some(m)) = w.primary_monitor() {
        let (s, mp) = (m.size(), m.position());
        let x = mp.x + (s.width as i32 - sz.width as i32) / 2;
        let y = mp.y + (s.height as f64 * 0.78) as i32 - sz.height as i32 / 2;
        let _ = w.set_position(tauri::PhysicalPosition::new(x, y));
        crate::log::write("captions", &format!("caption box was off the screen at {}, {}; moved to {x}, {y}", p.x, p.y));
    }
}

/// Puts the box back at the top of the always-on-top windows, without taking
/// focus from the game. A game that comes to the front can push it down, so this
/// runs every 2 seconds while the box is shown. It never touches the game itself
/// (no hooks or injection, which anti-cheat like Riot Vanguard would flag).
#[cfg(windows)]
fn pin_on_top(w: &tauri::WebviewWindow) {
    use windows_sys::Win32::UI::WindowsAndMessaging::*;
    let Ok(h) = w.hwnd() else { return };
    let hwnd = h.0 as windows_sys::Win32::Foundation::HWND;
    unsafe {
        let ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        let want = ex | (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) as isize;
        if want != ex {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, want);
        }
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

#[cfg(not(windows))]
fn pin_on_top(w: &tauri::WebviewWindow) {
    let _ = w.set_always_on_top(true);
}

/// Is a program running in exclusive fullscreen (Direct3D)? Nothing outside the
/// game can draw over that, so Clarus says how to switch the game to windowed
/// fullscreen instead.
#[cfg(windows)]
fn exclusive_fullscreen() -> bool {
    use windows_sys::Win32::UI::Shell::{SHQueryUserNotificationState, QUNS_RUNNING_D3D_FULL_SCREEN};
    let mut state = 0;
    unsafe { SHQueryUserNotificationState(&mut state) == 0 && state == QUNS_RUNNING_D3D_FULL_SCREEN }
}

#[cfg(not(windows))]
fn exclusive_fullscreen() -> bool {
    false
}

static OVERLAY_KEEPER: AtomicBool = AtomicBool::new(false);
static FULLSCREEN_TOLD: AtomicBool = AtomicBool::new(false);

fn keep_overlay_up(app: &AppHandle) {
    if OVERLAY_KEEPER.swap(true, Ordering::SeqCst) {
        return; // already running
    }
    let app = app.clone();
    thread::spawn(move || {
        let mut fullscreen = false;
        loop {
            thread::sleep(Duration::from_secs(2));
            let Some(w) = app.get_webview_window("captions") else { break };
            if !w.is_visible().unwrap_or(false) {
                break;
            }
            keep_on_screen(&w);
            pin_on_top(&w);
            let now = exclusive_fullscreen();
            if now != fullscreen {
                fullscreen = now;
                crate::log::write("captions", if now {
                    "a program is in exclusive fullscreen; the caption box can't show over it"
                } else {
                    "no exclusive fullscreen program now; the caption box can show"
                });
                if now && !FULLSCREEN_TOLD.swap(true, Ordering::SeqCst) {
                    let _ = app.emit("ai-event", json!({ "event": "overlay.fullscreen" }));
                }
            }
        }
        OVERLAY_KEEPER.store(false, Ordering::SeqCst);
    });
}

// ---- commands from the window -------------------------------------------------------------------

#[tauri::command]
pub async fn ai_hardware(app: AppHandle) -> Value {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<crate::AppState>();
        let have = state.ai.hw.lock().unwrap().clone();
        let hw = if have.is_object() {
            have
        } else {
            // --hw runs on any CPU: the compatible build first
            let mut out = Value::Null;
            for name in ["clarus_ai_compat", "clarus_ai"] {
                let r = crate::util::run_tool(exe(&app, name), &["--hw"], 8000);
                if let Ok(v) = serde_json::from_str::<Value>(r.stdout.trim()) {
                    out = v;
                    break;
                }
            }
            *state.ai.hw.lock().unwrap() = out.clone();
            out
        };
        json!({ "hw": hw, "recommended": recommend(&hw) })
    })
    .await
    .unwrap_or(Value::Null)
}

#[tauri::command]
pub fn ai_warnings(state: tauri::State<crate::AppState>, whisper: String, translator: String, gpu: bool) -> Vec<String> {
    let hw = state.ai.hw.lock().unwrap().clone();
    warnings(&hw, &whisper, &translator, gpu)
}

#[tauri::command]
pub fn ai_languages() -> Value {
    let mut all: Vec<Value> = LANGS.iter().map(|(c, n)| json!({ "code": c, "name": n })).collect();
    // spoken only: offered under "They speak", never as a language to show
    all.extend(DIALECTS.iter().map(|(c, n, _)| json!({ "code": c, "name": n, "spokenOnly": true })));
    Value::Array(all)
}

#[tauri::command]
pub fn models_list() -> Value {
    models::list()
}

#[tauri::command]
pub fn model_download(app: AppHandle, state: tauri::State<crate::AppState>, id: String) {
    state.ai.downloads.start(&app, &id);
}

#[tauri::command]
pub fn model_cancel(state: tauri::State<crate::AppState>, id: String) {
    state.ai.downloads.cancel(&id);
}

#[tauri::command]
pub fn model_delete(id: String) -> Value {
    models::delete(&id);
    models::describe(&id)
}

/// Changes which lines captions leave out, at once (no restart): the game's own voice
/// lines, and the user's own list (comma separated).
#[tauri::command]
pub fn captions_skip(app: AppHandle, game: bool, own: String) {
    let ai = &app.state::<crate::AppState>().ai;
    let mut c = ai.captions.lock().unwrap();
    c.skip_game = game;
    c.skip_own = crate::callouts::parse_list(&own);
}

/// cfg: { whisper, translator ("" = none), target, source ("auto" or a code),
///        gpu, fast, threads, pids: [..], showOriginal }
#[tauri::command]
pub async fn captions_start(app: AppHandle, cfg: Value) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<crate::AppState>();
        let ai = &state.ai;
        let vad = models::path_of("silero-vad").ok_or("The phrase detector is not downloaded yet")?;
        let gpu = cfg["gpu"].as_bool().unwrap_or(false);
        ai.ensure_helper(&app, gpu)?;
        let speech_gpu = ai.helper_gpu.load(Ordering::SeqCst);
        // Large v3 Turbo on the CPU writes a line down slower than people speak:
        // without the graphics card helper, captions use Whisper Small (or Base)
        let mut whisper_id = cfg["whisper"].as_str().unwrap_or("").to_string();
        if whisper_id == "whisper-turbo" && !speech_gpu {
            if let Some(alt) = ["whisper-small", "whisper-base"].into_iter().find(|id| models::path_of(id).is_some()) {
                crate::log::write("captions", &format!("speech runs on the CPU, so {alt} is used instead of Large v3 Turbo"));
                let _ = app.emit("ai-event", json!({ "event": "captions.model", "used": alt, "wanted": whisper_id }));
                whisper_id = alt.to_string();
            }
        }
        let whisper = models::path_of(&whisper_id).ok_or("The speech model is not downloaded yet")?;
        let translator = cfg["translator"].as_str().unwrap_or("").to_string();
        // a dialect: Whisper listens for the base language with the dialect's words as a hint
        let source = cfg["source"].as_str().unwrap_or("auto").to_string();
        let dialect = DIALECTS.iter().find(|d| d.0 == source);
        let whisper_lang = dialect.map(|d| d.0.split('-').next().unwrap_or("ar").to_string()).unwrap_or(source.clone());
        let terms = clean_terms(&cfg["terms"]);
        let whisper_terms = match dialect { Some(d) => format!("{} {}", d.2, terms).trim().to_string(), None => terms.clone() };
        // "Wait for whole sentences": the pause that ends a line, and how long a line may run
        let (end_ms, soft_ms, max_ms) = match cfg["wait"].as_str().unwrap_or("normal") {
            "quick" => (380, 4500, 7000),
            "careful" => (900, 8000, 12000),
            _ => (600, 6000, 9000),
        };
        *ai.captions.lock().unwrap() = CaptionCfg { target: cfg["target"].as_str().unwrap_or("en").to_string(), translator: translator.clone(),
                                                    show_original: cfg["showOriginal"].as_bool().unwrap_or(false),
                                                    live_mt: translator == "translategemma" && gpu && speech_gpu, terms: terms.clone(),
                                                    dialect: dialect.map(|d| d.0.to_string()).unwrap_or_default(),
                                                    skip_game: cfg["skipGame"].as_bool().unwrap_or(true),
                                                    skip_own: crate::callouts::parse_list(cfg["skip"].as_str().unwrap_or("")) };
        let threads = cfg["threads"].as_u64().unwrap_or(4);
        // Whisper on the CPU gets every core but one; the game keeps that one
        let hw_threads = ai.hw.lock().unwrap()["threads"].as_u64().unwrap_or(4);
        let asr_threads = if speech_gpu { threads } else { threads.max((hw_threads / 2).max(2)).min(8) };
        crate::log::write("captions", &format!("start: they speak {source}, wait {end_ms} ms, speech model {whisper_id} on the {}, {asr_threads} threads, translator {}{}",
            if speech_gpu { "graphics card" } else { "CPU" }, if translator.is_empty() { "none" } else { &translator },
            if translator == "translategemma" && gpu && speech_gpu { " on the graphics card (live words translated too)" }
            else if translator == "translategemma" && gpu { " on the graphics card (finished lines only, so they don't wait behind live words)" } else { "" }));
        start_translator(&app, &translator, gpu, threads)?;
        // "any language": Whisper picks only between the languages they may speak
        let langs: Vec<String> = if source == "auto" {
            cfg["likely"].as_array().map(|a| a.iter().filter_map(|v| v.as_str())
                .map(|c| c.split('-').next().unwrap_or(c).to_string()).filter(|c| !c.is_empty()).take(5).collect()).unwrap_or_default()
        } else { vec![] };
        if !langs.is_empty() {
            crate::log::write("captions", &format!("they may speak: {} (Whisper picks only between these)", langs.join(", ")));
        }
        let mut cmd = json!({ "cmd": "captions.start", "whisper": whisper, "vad": vad, "lang": whisper_lang, "langs": langs,
                              "threads": asr_threads, "gpu": speech_gpu, "fast": cfg["fast"].as_bool().unwrap_or(false), "partials": cfg["partials"].as_bool().unwrap_or(true),
                              "terms": whisper_terms,
                              "endSilenceMs": end_ms, "softMaxMs": soft_ms, "maxPhraseMs": max_ms,
                              "pids": cfg["pids"], "apps": cfg["apps"],
                              // "All sound" hears everything except Clarus and its helpers
                              "excludePid": std::process::id() });
        if let Some(f) = cfg["file"].as_str() {
            cmd["file"] = json!(f); // testing with a recording
        }
        // line numbers start again from 1: the caption box forgets the old ones
        CAPTION_RUN.fetch_add(1, Ordering::SeqCst);
        let _ = app.emit("caption-reset", json!({}));
        crate::log::write("captions", "caption box cleared for the new start");
        ai.helper.send(&cmd);
        ai.captions_on.store(true, Ordering::SeqCst);
        ai.same_told.store(false, Ordering::SeqCst);
        overlay(&app, true, saved_pos(&cfg["overlayPos"]))?;
        Ok(())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
pub async fn captions_stop(app: AppHandle, keep_translator: Option<bool>) {
    {
        let state = app.state::<crate::AppState>();
        state.ai.helper.send(&json!({ "cmd": "captions.stop" }));
        state.ai.captions_on.store(false, Ordering::SeqCst);
    }
    // a setting changed and captions start again at once: keep the loaded model
    if keep_translator.unwrap_or(false) {
        let _ = overlay(&app, false, None);
        return;
    }
    {
        let state = app.state::<crate::AppState>();
        *state.ai.translator.lock().unwrap() = None;
        state.ai.translator_key.lock().unwrap().clear();
        *state.ai.translator_failed.lock().unwrap() = None;
    }
    let _ = overlay(&app, false, None);
    // stopping the translator can take a moment; never on the window's thread
    let app2 = app.clone();
    let _ = tauri::async_runtime::spawn_blocking(move || {
        let ai = &app2.state::<crate::AppState>().ai;
        // captions may already be on again (a setting changed): that start has
        // replaced the translator itself, so leave the new one running
        if ai.translator_key.lock().unwrap().is_empty() {
            ai.translator_proc.end();
        }
    }).await;
}

fn saved_pos(v: &Value) -> Option<(i32, i32)> {
    Some((v["x"].as_i64()? as i32, v["y"].as_i64()? as i32))
}

/// Look of the overlay: size, position, background; passed on to overlay.html.
/// `arrange` true shows it and lets you drag it with the mouse until you press
/// Done; then its place is returned so it opens there next time.
#[tauri::command]
pub fn captions_overlay(app: AppHandle, look: Value) -> Value {
    let arrange = look["arrange"].as_bool().unwrap_or(false);
    let running = app.state::<crate::AppState>().ai.translator_running_or_captions();
    if arrange {
        let _ = overlay(&app, true, saved_pos(&look["pos"]));
    }
    let mut place = Value::Null;
    if let Some(w) = app.get_webview_window("captions") {
        let _ = w.set_ignore_cursor_events(!arrange);
        if let Ok(p) = w.outer_position() {
            place = json!({ "x": p.x, "y": p.y });
        }
        if !arrange && !running {
            let _ = w.hide(); // only opened to arrange it
        }
    }
    let _ = app.emit("caption-look", look);
    place
}

/// Settings > Show a test line: the caption box shows one line for 6 seconds, so
/// you can check it appears over a game without anyone speaking.
#[tauri::command]
pub fn captions_test_line(app: AppHandle, look: Value) {
    let _ = overlay(&app, true, saved_pos(&look["pos"]));
    if let Some(w) = app.get_webview_window("captions") {
        let _ = w.set_ignore_cursor_events(true);
    }
    let _ = app.emit("caption-look", look);
    crate::log::write("captions", "test line shown");
    show_caption(&app, json!({ "id": 0, "text": "This is how captions look over your game", "lang": "en",
                               "original": Value::Null, "final": true, "test": true }));
    let app2 = app.clone();
    thread::spawn(move || {
        thread::sleep(Duration::from_secs(6));
        if !app2.state::<crate::AppState>().ai.translator_running_or_captions() {
            let _ = overlay(&app2, false, None);
        }
    });
}

#[tauri::command]
pub fn overlay_drag(app: AppHandle) {
    if let Some(w) = app.get_webview_window("captions") {
        let _ = w.start_dragging();
    }
}

/// cfg: { lang ("en"/"fr"/"ar"), threshold, match, hide, hideWord, commands: [{id, phrases}] }
#[tauri::command]
pub async fn wake_start(app: AppHandle, cfg: Value) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<crate::AppState>();
        let ai = &state.ai;
        let lang = cfg["lang"].as_str().unwrap_or("en");
        let lib = models::path_of("vosk-lib").ok_or("Vosk is not downloaded yet")?;
        let vmodel = models::path_of(&format!("vosk-{lang}")).ok_or("The command language is not downloaded yet")?;
        let gpu = ai.helper_gpu.load(Ordering::SeqCst);
        ai.ensure_helper(&app, gpu)?;
        let profile = crate::settings::data_dir().join("voice").join("clarus-voice.bin");
        // hiding the word needs hiding the command: with "Hide commands from others"
        // off the engine must not hold the mic back at all
        let hide = cfg["hide"].as_bool().unwrap_or(true);
        let hide_word = hide && cfg["hideWord"].as_bool().unwrap_or(false);
        let cmd = json!({ "cmd": "wake.start",
            "base": crate::engine::resource(&app, &["engine-bin", "wakeword", "oww_base.bin"]),
            "head": crate::engine::resource(&app, &["engine-bin", "wakeword", "clarus_ww.bin"]),
            "threshold": cfg["threshold"], "match": cfg["match"], "hide": hide, "hideWord": hide_word,
            "profile": profile, "voskLib": lib, "voskModel": vmodel, "commands": cfg["commands"] });
        ai.helper.send(&cmd);
        *ai.wake_cmd.lock().unwrap() = Some(cmd);
        *ai.wake_cfg.lock().unwrap() = Some(cfg.clone());
        // the engine sends the mic to the helper
        let port = ai.port.load(Ordering::SeqCst);
        if port == 0 {
            return Err("The voice command helper did not answer. Try again, or see the log in Settings.".to_string());
        }
        state.engine.send(&json!({ "cmd": "ai.connect", "port": port }));
        state.engine.send(&json!({ "cmd": "ai.hideWord", "on": hide_word }));
        Ok(())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[tauri::command]
pub fn wake_stop(state: tauri::State<crate::AppState>) {
    state.ai.helper.send(&json!({ "cmd": "wake.stop" }));
    state.engine.send(&json!({ "cmd": "ai.disconnect" }));
    state.engine.send(&json!({ "cmd": "ai.hideWord", "on": false }));
    *state.ai.wake_cfg.lock().unwrap() = None;
    *state.ai.wake_cmd.lock().unwrap() = None;
}

/// "listen" (Test button), "enroll" (teach Clarus your voice), "forget".
#[tauri::command]
pub fn wake_action(state: tauri::State<crate::AppState>, action: String) {
    let cmd = match action.as_str() {
        "listen" => json!({ "cmd": "wake.listen" }),
        "enroll" => json!({ "cmd": "wake.enroll", "takes": 4 }),
        "forget" => json!({ "cmd": "wake.forget" }),
        _ => return,
    };
    state.ai.helper.send(&cmd);
}

#[tauri::command]
pub fn wake_has_voice() -> bool {
    crate::settings::data_dir().join("voice").join("clarus-voice.bin").exists()
}

/// When the engine restarts it forgets the link; the window calls this on "ready".
#[tauri::command]
pub fn ai_engine_ready(state: tauri::State<crate::AppState>) {
    let cfg = state.ai.wake_cfg.lock().unwrap().clone();
    if let Some(cfg) = cfg {
        let port = state.ai.port.load(Ordering::SeqCst);
        if port > 0 && state.ai.helper.running() {
            let hide_word = cfg["hide"].as_bool().unwrap_or(true) && cfg["hideWord"].as_bool().unwrap_or(false);
            state.engine.send(&json!({ "cmd": "ai.connect", "port": port }));
            state.engine.send(&json!({ "cmd": "ai.hideWord", "on": hide_word }));
        }
    }
}

// ---- the commands file, sounds and notes ---------------------------------------------------

/// %APPDATA%\Clarus\commands.json: which words do what, per language. Editing it
/// adds commands and languages without a new version of Clarus.
pub fn commands_file() -> PathBuf {
    crate::settings::data_dir().join("commands.json")
}

#[tauri::command]
pub fn commands_load(app: AppHandle) -> Value {
    let default = crate::engine::resource(&app, &["engine-bin", "wakeword", "commands.json"]);
    if let Ok(t) = std::fs::read_to_string(commands_file()) {
        if let Ok(mut v) = serde_json::from_str::<Value>(&t) {
            // a newer Clarus ships more phrases: add them, keeping your own edits
            if let Some(d) = std::fs::read_to_string(&default).ok().and_then(|d| serde_json::from_str::<Value>(&d).ok()) {
                if merge_commands(&mut v, &d) {
                    if let Ok(out) = serde_json::to_string_pretty(&v) {
                        let _ = std::fs::write(commands_file(), out);
                    }
                }
            }
            return v;
        }
    }
    // first time: the default list, shipped with the app
    let text = std::fs::read_to_string(default).unwrap_or_else(|_| "{}".into());
    let _ = std::fs::create_dir_all(crate::settings::data_dir());
    let _ = std::fs::write(commands_file(), &text);
    serde_json::from_str(&text).unwrap_or(Value::Null)
}

/// Adds what a newer default list has (commands, phrases, languages) to your
/// commands.json when its "version" is lower. Nothing of yours is removed.
fn merge_commands(mine: &mut Value, default: &Value) -> bool {
    let (mv, dv) = (mine["version"].as_u64().unwrap_or(0), default["version"].as_u64().unwrap_or(0));
    if dv <= mv || !mine.is_object() {
        return false;
    }
    if let (Some(ml), Some(dl)) = (mine["languages"].as_object().cloned(), default["languages"].as_object()) {
        let mut ml = ml;
        for (k, v) in dl {
            ml.entry(k.clone()).or_insert_with(|| v.clone());
        }
        mine["languages"] = Value::Object(ml);
    }
    let mut cmds = mine["commands"].as_array().cloned().unwrap_or_default();
    for dc in default["commands"].as_array().into_iter().flatten() {
        let id = dc["id"].as_str().unwrap_or("");
        match cmds.iter_mut().find(|c| c["id"].as_str() == Some(id)) {
            None => cmds.push(dc.clone()),
            Some(c) => {
                for (lang, dp) in dc["phrases"].as_object().into_iter().flatten() {
                    let mut list = c["phrases"][lang].as_array().cloned().unwrap_or_default();
                    for p in dp.as_array().into_iter().flatten() {
                        if !list.contains(p) {
                            list.push(p.clone());
                        }
                    }
                    if !c["phrases"].is_object() {
                        c["phrases"] = json!({});
                    }
                    c["phrases"][lang] = Value::Array(list);
                }
            }
        }
    }
    mine["commands"] = Value::Array(cmds);
    mine["version"] = json!(dv);
    true
}

#[tauri::command]
pub fn commands_open(app: AppHandle) {
    use tauri_plugin_opener::OpenerExt;
    let _ = commands_load(app.clone());
    let _ = app.opener().open_path(commands_file().display().to_string(), None::<&str>);
}

fn documents() -> PathBuf {
    std::env::var_os("USERPROFILE").or_else(|| std::env::var_os("HOME")).map(PathBuf::from).unwrap_or_default().join("Documents").join("Clarus")
}

/// Documents\Clarus\Sounds: what "Clarus, play <name>" can play.
#[tauri::command]
pub fn sounds_list() -> Value {
    let dir = documents().join("Sounds");
    let _ = std::fs::create_dir_all(&dir);
    let mut out = vec![];
    if let Ok(rd) = std::fs::read_dir(&dir) {
        for e in rd.flatten() {
            let p = e.path();
            let ext = p.extension().and_then(|x| x.to_str()).unwrap_or("").to_lowercase();
            if ["wav", "mp3", "flac", "ogg", "aiff"].contains(&ext.as_str()) {
                if let Some(stem) = p.file_stem().and_then(|s| s.to_str()) {
                    out.push(json!({ "name": stem.replace(['_', '-'], " ").to_lowercase(), "path": p }));
                }
            }
        }
    }
    json!({ "folder": dir, "sounds": out })
}

/// A new file for "Clarus, take note" (Documents\Clarus\Notes) or "Clarus, record"
/// (Documents\Clarus\Recordings): a voice command can't stop to ask where.
#[tauri::command]
pub fn notes_path(kind: String) -> String {
    let (folder, name) = if kind == "recording" { ("Recordings", "Recording") } else { ("Notes", "Note") };
    let dir = documents().join(folder);
    let _ = std::fs::create_dir_all(&dir);
    dir.join(format!("{name} {}.wav", crate::util::stamp().replace(':', "-"))).display().to_string()
}

#[tauri::command]
pub fn open_folder(app: AppHandle, which: String) {
    use tauri_plugin_opener::OpenerExt;
    let dir = match which.as_str() {
        "sounds" => documents().join("Sounds"),
        "notes" => documents().join("Notes"),
        "recordings" => documents().join("Recordings"),
        "logs" => crate::log::dir(),
        _ => return,
    };
    let _ = std::fs::create_dir_all(&dir);
    let _ = app.opener().open_path(dir.display().to_string(), None::<&str>);
}

#[cfg(test)]
mod merge_tests {
    use super::*;
    #[test]
    fn only_picked_programs_open() {
        let s = json!({ "voice": { "custom": [ { "phrase": "gaming mode", "steps": [ { "do": "mute" }, { "do": "open", "value": "C:\\Games\\game.exe" } ] } ] } });
        assert_eq!(picked_programs(&s), vec!["C:\\Games\\game.exe".to_string()]);
        assert!(picked_programs(&json!({})).is_empty());
    }

    #[test]
    fn adds_new_phrases_keeps_mine() {
        let mut mine = json!({"version":1,"languages":{"en":{"name":"English"}},"commands":[{"id":"unmute","phrases":{"en":["unmute","mic on","my own"]}}]});
        let d = json!({"version":2,"languages":{"en":{"name":"English"},"fr":{"name":"French"}},"commands":[{"id":"unmute","phrases":{"en":["unmute","turn mic on"],"fr":["active le micro"]}},{"id":"mute","phrases":{"en":["mute"]}}]});
        assert!(merge_commands(&mut mine, &d));
        assert_eq!(mine["commands"][0]["phrases"]["en"], json!(["unmute","mic on","my own","turn mic on"]));
        assert_eq!(mine["commands"][0]["phrases"]["fr"], json!(["active le micro"]));
        assert_eq!(mine["commands"][1]["id"], "mute");
        assert!(mine["languages"]["fr"].is_object());
        assert!(!merge_commands(&mut mine, &d));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pc(cores: u64, ram: u64, gpu: Option<(&str, u64)>, avx2: bool) -> Value {
        let gpus = match gpu { Some((n, v)) => json!([{ "name": n, "vramMB": v, "integrated": false }]), None => json!([]) };
        json!({ "cpu": "test", "cores": cores, "threads": cores * 2, "ramMB": ram, "avx2": avx2, "gpus": gpus })
    }

    #[test]
    fn tiers_for_common_pcs() {
        let cases = [
            ("RTX 4070 12GB, 32GB, 8 cores", pc(8, 32000, Some(("NVIDIA GeForce RTX 4070", 12282)), true), "high"),
            ("RTX 3060 12GB, 16GB, 6 cores", pc(6, 16300, Some(("NVIDIA GeForce RTX 3060", 12288)), true), "high"),
            ("RX 5500 XT 4GB, 16GB, Ryzen 5 5600", pc(6, 16300, Some(("AMD Radeon RX 5500 XT", 4080)), true), "balanced"),
            ("GTX 1650 4GB, 8GB, 4 cores", pc(4, 8000, Some(("NVIDIA GeForce GTX 1650", 4096)), true), "light"),
            ("RX 580 8GB, 8GB RAM, 4 cores", pc(4, 8000, Some(("AMD Radeon RX 580", 8192)), true), "light"),
            ("no GPU, 16GB, 6 cores", pc(6, 16000, None, true), "balanced"),
            ("Intel laptop, 8GB, 4 cores", pc(4, 8000, None, true), "light"),
            ("old i5, no AVX2, 8GB", pc(4, 8000, None, false), "light"),
        ];
        for (name, hw, want) in cases {
            let r = recommend(&hw);
            println!("{name}: {r}");
            let wh = r["whisper"].as_str().unwrap();
            let tr = r["translator"].as_str().unwrap();
            println!("   suggested warnings: {:?}", warnings(&hw, wh, tr, r["gpu"].as_bool().unwrap()));
            println!("   Gemma+Turbo on GPU: {:?}", warnings(&hw, "whisper-turbo", "translategemma", true));
            assert_eq!(r["tier"], want, "{name}");
        }
    }
}

// ---- custom voice commands: opening a program ----------------------------------------------

/// "Open a program" in your own voice commands: you pick the program here, in
/// Windows' own file window. Nothing else can choose what gets opened.
#[tauri::command]
pub async fn program_pick(app: AppHandle) -> Option<String> {
    use tauri_plugin_dialog::DialogExt;
    let mut dialog = app.dialog().file().set_title(crate::ui_text(&app, "Pick a program for this voice command"))
        .add_filter(crate::ui_text(&app, "Programs and shortcuts"), &["exe", "lnk", "bat", "cmd", "url"]);
    if let Some(win) = app.get_webview_window("main") {
        dialog = dialog.set_parent(&win);
    }
    dialog.blocking_pick_file().and_then(|p| p.into_path().ok()).map(|p| p.display().to_string())
}

/// The programs you picked for your voice commands, as saved in your settings.
fn picked_programs(settings: &Value) -> Vec<String> {
    let mut out = Vec::new();
    for c in settings["voice"]["custom"].as_array().into_iter().flatten() {
        for step in c["steps"].as_array().into_iter().flatten() {
            if step["do"] == "open" {
                if let Some(p) = step["value"].as_str() {
                    out.push(p.to_string());
                }
            }
        }
    }
    out
}

/// Opens a program from one of your voice commands. Only a path that is in your
/// saved commands (so one you picked yourself) is opened, the way a double-click
/// in Explorer would open it.
#[tauri::command]
pub fn program_open(app: AppHandle, path: String) -> Result<(), String> {
    use tauri_plugin_opener::OpenerExt;
    if !picked_programs(&crate::settings::load()).iter().any(|p| p == &path) {
        return Err("That program isn't one you picked for a voice command.".into());
    }
    if !std::path::Path::new(&path).exists() {
        return Err(format!("{path} isn't there any more. Pick the program again in Voice commands."));
    }
    crate::log::write("voice commands", &format!("opening {path}"));
    app.opener().open_path(path, None::<&str>).map_err(|e| e.to_string())
}

#[cfg(test)]
mod invent_tests {
    use super::*;
    #[test]
    fn spots_made_up_translations() {
        assert!(invented("salam", "Hello, how are you doing today my friend? I hope everything is going well with you and your family.", &[]).is_some());
        assert!(invented("wesh rak khouya", "How are you, brother?", &[]).is_none());
        let h = vec![Turn { src: "ar".into(), tgt: "en".into(), text: "yallah nroho".into(), out: "Come on, let's go there now".into() }];
        assert!(invented("rani hna", "Come on, let's go there now", &h).is_some());
        assert!(invented("go go go", "go go go go go go go go go go", &[]).is_some());
        assert_eq!(clean_output("Translation: \"Let's go\"\nmore"), "Let's go");
        assert!(max_tokens("ok") <= 20);
    }
}
