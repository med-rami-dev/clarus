// The AI models behind live captions and voice commands. None of them is in
// the installer: each downloads the first time it is needed, with its size
// shown first and progress while it comes. They live in
// %LOCALAPPDATA%\Clarus\models\<id>\, and can be deleted from Settings.
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use serde_json::{json, Value};
use tauri::{AppHandle, Emitter};

const HF: &str = "https://huggingface.co";

/// Where a model's files come from. `zip` files are unpacked into the model's folder;
/// `optional` files may be missing (404) without failing the download.
#[derive(Default)]
pub struct Part {
    pub url: String,
    pub file: &'static str,
    pub zip: bool,
    pub optional: bool,
    /// Tried in order when `url` isn't there (404).
    pub mirrors: Vec<String>,
    /// Pinned files are checked against this SHA-256 before they're used.
    pub sha256: Option<&'static str>,
}

pub struct Model {
    pub id: &'static str,
    pub kind: &'static str, // whisper, vad, translate, vosk, voskLib, pack
    pub name: &'static str,
    pub size_mb: u32,
    pub licence: &'static str,
    /// What it needs to run well. The app warns below this; it never refuses.
    pub ram_mb: u32,
    pub vram_mb: u32,
    pub note: &'static str,
    pub parts: Vec<Part>,
}

fn hf(repo: &str, file: &'static str) -> Part {
    Part { url: format!("{HF}/{repo}/resolve/main/{file}"), file, ..Default::default() }
}

/// The public GitHub repo that holds Clarus's releases (installers, clarus-feed.json
/// and the extra downloads), the same one as the code. Clarus 1.0.0 and 1.0.1 look in
/// med-rami-dev/clarus-releases instead, so each release also updates the feed file there.
/// Change this one line (and the updater
/// endpoint in tauri.conf.json, which the workflow also rewrites from
/// RELEASES_REPO) to move releases somewhere else.
pub const RELEASES_REPO: &str = "med-rami-dev/clarus";
pub const LLAMA_TAG: &str = "b9628";
const LLAMA_SHA256: &str = "0545d862acf0940288a13cd4eb1e9c995fb0c42db86d011eabc54fd886cd044e";

/// Programs built by Clarus's own release workflow (the GPU helper and llama.cpp),
/// attached to the GitHub release of this version; the newest release is tried next.
fn release(file: &'static str) -> Part {
    let v = env!("CARGO_PKG_VERSION");
    Part { url: format!("https://github.com/{RELEASES_REPO}/releases/download/v{v}/{file}"), file, zip: true,
           mirrors: vec![format!("https://github.com/{RELEASES_REPO}/releases/latest/download/{file}")], ..Default::default() }
}

pub fn catalog() -> Vec<Model> {
    let w = "ggerganov/whisper.cpp";
    let m2m = "jncraton/m2m100_418M-ct2-int8";
    let vosk = |name: &'static str| Part { url: format!("https://alphacephei.com/vosk/models/{name}.zip"), file: name, zip: true, ..Default::default() };
    let mut all = vec![
        // ---- speech to text (whisper.cpp, MIT; OpenAI's Whisper weights, MIT) ----
        Model { id: "whisper-base", kind: "whisper", name: "Whisper Base", size_mb: 60, licence: "MIT", ram_mb: 500, vram_mb: 0,
            note: "Fast on any PC. Good for clear voices; mixes up more words in noisy games.",
            parts: vec![hf(w, "ggml-base-q5_1.bin")] },
        Model { id: "whisper-small", kind: "whisper", name: "Whisper Small", size_mb: 190, licence: "MIT", ram_mb: 1000, vram_mb: 0,
            note: "Clearly better than Base. Wants a 6-core CPU or a graphics card.",
            parts: vec![hf(w, "ggml-small-q5_1.bin")] },
        Model { id: "whisper-turbo", kind: "whisper", name: "Whisper Large v3 Turbo", size_mb: 574, licence: "MIT", ram_mb: 2000, vram_mb: 2000,
            note: "The most accurate, many languages. Made for a graphics card; slow on a CPU.",
            parts: vec![hf(w, "ggml-large-v3-turbo-q5_0.bin")] },
        // ---- phrase cutting (Silero VAD, MIT) ----
        Model { id: "silero-vad", kind: "vad", name: "Silero VAD", size_mb: 1, licence: "MIT", ram_mb: 50, vram_mb: 0,
            note: "Cuts the sound into phrases.",
            parts: vec![hf("ggml-org/whisper-vad", "ggml-silero-v5.1.2.bin")] },
        // ---- translation ----
        Model { id: "m2m100", kind: "translate", name: "Light (m2m100 418M)", size_mb: 500, licence: "MIT", ram_mb: 1200, vram_mb: 0,
            note: "About 100 languages, runs on the CPU. Good for short game talk; less natural than Gemma.",
            parts: vec![hf(m2m, "model.bin"), hf(m2m, "config.json"), hf(m2m, "sentencepiece.bpe.model"),
                        Part { optional: true, ..hf(m2m, "shared_vocabulary.json") },
                        Part { optional: true, ..hf(m2m, "shared_vocabulary.txt") }] },
        Model { id: "translategemma", kind: "translate", name: "High quality (TranslateGemma 4B)", size_mb: 2490, licence: "Gemma Terms of Use", ram_mb: 6000, vram_mb: 4000,
            note: "55 languages at high quality. Wants a graphics card with 4 GB or more; on a CPU each line takes seconds.",
            parts: vec![hf("42ailab/TranslateGemma-4B-GGUF", "translategemma-4b-it-Q4_K_M.gguf")] },
        // ---- runners for the models above, built by Clarus's release workflow ----
        // llama.cpp's own Windows build (ggml-org, MIT), pinned to one release and
        // checked by SHA-256 (the same hash winget lists for ggml.llamacpp b9628).
        // The Vulkan build also runs on the CPU, so one download serves both.
        Model { id: "llama-cpp", kind: "pack", name: "TranslateGemma runner (llama.cpp b9628)", size_mb: 50, licence: "MIT", ram_mb: 0, vram_mb: 0,
            note: "From llama.cpp's own release. Uses the graphics card (NVIDIA, AMD, Intel) or the CPU.",
            parts: vec![Part { url: format!("https://github.com/ggml-org/llama.cpp/releases/download/{LLAMA_TAG}/llama-{LLAMA_TAG}-bin-win-vulkan-x64.zip"),
                               file: "llama-win-vulkan-x64.zip", zip: true, sha256: Some(LLAMA_SHA256), ..Default::default() }] },
        Model { id: "ai-vulkan", kind: "pack", name: "Graphics card speech helper (whisper.cpp, Vulkan)", size_mb: 45, licence: "MIT", ram_mb: 0, vram_mb: 0,
            note: "Runs Whisper on the graphics card.", parts: vec![release("clarus-ai-vulkan-win-x64.zip")] },
        // ---- AI voices (RVC): the two shared parts every RVC voice uses, from the RVC project ----
        Model { id: "rvc-hubert", kind: "rvc", name: "AI voices: speech reader (ContentVec)", size_mb: 181, licence: "MIT", ram_mb: 800, vram_mb: 0,
            note: "Hears what you say, in any language, so an AI voice can say it.",
            parts: vec![hf("lj1995/VoiceConversionWebUI", "hubert_base.pt")] },
        Model { id: "rvc-rmvpe", kind: "rvc", name: "AI voices: pitch tracker (RMVPE)", size_mb: 173, licence: "Apache 2.0", ram_mb: 700, vram_mb: 0,
            note: "Follows the melody of your voice, so an AI voice keeps it.",
            parts: vec![hf("lj1995/VoiceConversionWebUI", "rmvpe.pt")] },
        // ---- voice commands (Vosk, Apache 2.0) ----
        Model { id: "vosk-lib", kind: "voskLib", name: "Vosk", size_mb: 14, licence: "Apache 2.0", ram_mb: 0, vram_mb: 0,
            note: "Understands the command after \"Clarus\".",
            #[cfg(target_os = "linux")]
            parts: vec![Part { url: "https://files.pythonhosted.org/packages/fc/ca/83398cfcd557360a3d7b2d732aee1c5f6999f68618d1645f38d53e14c9ff/vosk-0.3.45-py3-none-manylinux_2_12_x86_64.manylinux2010_x86_64.whl".into(),
                               file: "vosk.whl", zip: true, sha256: Some("25e025093c4399d7278f543568ed8cc5460ac3a4bf48c23673ace1e25d26619f"), ..Default::default() }],
            #[cfg(not(target_os = "linux"))]
            parts: vec![Part { url: "https://files.pythonhosted.org/packages/c0/4c/deb0861f7da9696f8a255f1731bb73e9412cca29c4b3888a3fcb2a930a59/vosk-0.3.45-py3-none-win_amd64.whl".into(),
                               file: "vosk.whl", zip: true, ..Default::default() }] },
        Model { id: "vosk-en", kind: "vosk", name: "English commands", size_mb: 40, licence: "Apache 2.0", ram_mb: 300, vram_mb: 0, note: "", parts: vec![vosk("vosk-model-small-en-us-0.15")] },
        Model { id: "vosk-fr", kind: "vosk", name: "French commands", size_mb: 41, licence: "Apache 2.0", ram_mb: 300, vram_mb: 0, note: "", parts: vec![vosk("vosk-model-small-fr-0.22")] },
        Model { id: "vosk-ar", kind: "vosk", name: "Arabic commands", size_mb: 318, licence: "Apache 2.0", ram_mb: 1500, vram_mb: 0,
            note: "Vosk has no small Arabic model, so this one is bigger and slower to load.", parts: vec![vosk("vosk-model-ar-mgb2-0.4")] },
    ];
    all.extend(extra_vosk());
    all
}

/// Command languages added in commands.json ("languages": { "de": { "name": "German",
/// "vosk": "vosk-model-small-de-0.15", "sizeMb": 45 } }) download like the built-in ones,
/// so a new language needs no new version of Clarus.
fn extra_vosk() -> Vec<Model> {
    let Ok(text) = fs::read_to_string(crate::ai::commands_file()) else { return vec![] };
    let Ok(v) = serde_json::from_str::<Value>(&text) else { return vec![] };
    let mut out = vec![];
    if let Some(langs) = v["languages"].as_object() {
        for (code, l) in langs {
            let Some(model) = l["vosk"].as_str() else { continue };
            // only a Vosk model name from alphacephei.com, and a plain language code
            let name_ok = model.starts_with("vosk-model-") && !model.contains("..") && model.chars().all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '.');
            let code_ok = (2..=5).contains(&code.len()) && code.chars().all(|c| c.is_ascii_lowercase() || c == '-');
            if ["en", "fr", "ar"].contains(&code.as_str()) || !name_ok || !code_ok {
                continue;
            }
            let file = intern(model);
            out.push(Model { id: intern(&format!("vosk-{code}")), kind: "vosk", name: intern(&format!("{} commands", l["name"].as_str().unwrap_or(code))),
                size_mb: l["sizeMb"].as_u64().unwrap_or(50) as u32, licence: "Apache 2.0", ram_mb: 300, vram_mb: 0, note: "",
                parts: vec![Part { url: format!("https://alphacephei.com/vosk/models/{file}.zip"), file, zip: true, ..Default::default() }] });
        }
    }
    out
}

/// Names read from commands.json live as long as the app: each distinct one is kept once.
fn intern(s: &str) -> &'static str {
    static SEEN: Mutex<Vec<&'static str>> = Mutex::new(Vec::new());
    let mut seen = SEEN.lock().unwrap();
    if let Some(x) = seen.iter().find(|x| **x == s) {
        return x;
    }
    let x: &'static str = Box::leak(s.to_string().into_boxed_str());
    seen.push(x);
    x
}

pub fn root() -> PathBuf {
    if let Ok(p) = std::env::var("CLARUS_MODELS") {
        return PathBuf::from(p);
    }
    let base = std::env::var_os(if cfg!(windows) { "LOCALAPPDATA" } else { "XDG_DATA_HOME" })
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".local/share")))
        .unwrap_or_default();
    base.join("Clarus").join("models")
}

pub fn dir(id: &str) -> PathBuf {
    root().join(id)
}

/// clarus_ai_vulkan.exe built on this PC and put next to Clarus by the build
/// script (when the Vulkan SDK is installed): then nothing has to be downloaded.
static BUNDLED_AI_VULKAN: std::sync::OnceLock<PathBuf> = std::sync::OnceLock::new();

pub fn set_bundled_ai_vulkan(engine_bin: PathBuf) {
    if engine_bin.join(crate::util::exe_name("clarus_ai_vulkan")).exists() {
        let _ = BUNDLED_AI_VULKAN.set(engine_bin);
    }
}

pub fn installed(id: &str) -> bool {
    dir(id).join(".done").exists() || (id == "ai-vulkan" && BUNDLED_AI_VULKAN.get().is_some())
}

/// A file anywhere in a folder (packs may unpack into a subfolder).
pub fn find_file(dir: &Path, name: &str) -> Option<PathBuf> {
    let direct = dir.join(name);
    if direct.is_file() {
        return Some(direct);
    }
    for e in fs::read_dir(dir).ok()?.flatten() {
        let p = e.path();
        if p.is_dir() {
            if let Some(f) = find_file(&p, name) {
                return Some(f);
            }
        } else if p.file_name().is_some_and(|n| n.to_string_lossy().eq_ignore_ascii_case(name)) {
            return Some(p);
        }
    }
    None
}

/// The file (or folder) to hand to the program that uses the model.
pub fn path_of(id: &str) -> Option<PathBuf> {
    if !installed(id) {
        return None;
    }
    if id == "ai-vulkan" && !dir(id).join(".done").exists() {
        return BUNDLED_AI_VULKAN.get().cloned();
    }
    let m = catalog().into_iter().find(|m| m.id == id)?;
    let d = dir(id);
    Some(match m.kind {
        "vosk" => d.join(m.parts[0].file), // the zip holds one folder named like the model
        "voskLib" => d.join("vosk"),
        "translate" if id == "m2m100" => d,
        "pack" => d,
        _ => d.join(m.parts[0].file),
    })
}

pub fn describe(id: &str) -> Value {
    let Some(m) = catalog().into_iter().find(|m| m.id == id) else { return Value::Null };
    json!({ "id": m.id, "kind": m.kind, "name": m.name, "sizeMb": m.size_mb, "licence": m.licence,
            "ramMb": m.ram_mb, "vramMb": m.vram_mb, "note": m.note, "installed": installed(m.id) })
}

pub fn list() -> Value {
    Value::Array(catalog().iter().map(|m| describe(m.id)).collect())
}

pub fn delete(id: &str) {
    if catalog().iter().any(|m| m.id == id) {
        let _ = fs::remove_dir_all(dir(id));
    }
}

// ---- downloads ----------------------------------------------------------------

#[derive(Default)]
pub struct Downloads {
    running: Mutex<Vec<(String, Arc<AtomicBool>)>>,
}

impl Downloads {
    pub fn cancel(&self, id: &str) {
        for (i, flag) in self.running.lock().unwrap().iter() {
            if i == id {
                flag.store(true, Ordering::SeqCst);
            }
        }
    }

    /// Downloads in the background; progress goes to the window as "model-progress".
    pub fn start(self: &Arc<Self>, app: &AppHandle, id: &str) {
        let Some(model) = catalog().into_iter().find(|m| m.id == id) else { return };
        if installed(id) || self.running.lock().unwrap().iter().any(|(i, _)| i == id) {
            return;
        }
        let cancel = Arc::new(AtomicBool::new(false));
        self.running.lock().unwrap().push((id.to_string(), cancel.clone()));
        let me = self.clone();
        let app = app.clone();
        std::thread::spawn(move || {
            let result = fetch(&app, &model, &cancel);
            me.running.lock().unwrap().retain(|(i, _)| i != model.id);
            let _ = match result {
                Ok(()) => app.emit("model-progress", json!({ "id": model.id, "done": true, "model": describe(model.id) })),
                Err(e) => app.emit("model-progress", json!({ "id": model.id, "error": e, "cancelled": cancel.load(Ordering::SeqCst) })),
            };
        });
    }
}

pub(crate) fn client() -> Result<reqwest::blocking::Client, String> {
    reqwest::blocking::Client::builder()
        .user_agent(concat!("Clarus/", env!("CARGO_PKG_VERSION")))
        .connect_timeout(Duration::from_secs(20))
        .build()
        .map_err(|e| e.to_string())
}

fn fetch(app: &AppHandle, m: &Model, cancel: &AtomicBool) -> Result<(), String> {
    let d = dir(m.id);
    fs::create_dir_all(&d).map_err(|e| format!("Can't create {}: {e}", d.display()))?;
    let http = client()?;
    let total_expected = m.size_mb as u64 * 1_000_000;
    let mut done_bytes = 0u64;
    let mut last = Instant::now() - Duration::from_secs(1);
    for part in &m.parts {
        let target = d.join(part.file);
        let tmp = d.join(format!("{}.part", part.file));
        // resume a half-finished file
        let mut have = fs::metadata(&tmp).map(|x| x.len()).unwrap_or(0);
        let urls: Vec<String> = std::iter::once(part.url.clone()).chain(part.mirrors.iter().cloned()).collect();
        let mut i = 0;
        let (mut resp, status) = loop {
            let url = urls[i].clone();
            let mut req = http.get(&url);
            if have > 0 {
                req = req.header("Range", format!("bytes={have}-"));
            }
            let resp = req.send().map_err(|e| format!("Download failed: {e}"))?;
            let status = resp.status();
            if status.as_u16() != 404 {
                break (resp, status);
            }
            crate::log::write("download", &format!("not found: {url}"));
            if i + 1 < urls.len() {
                i += 1;
                have = 0;
                continue;
            }
            break (resp, status);
        };
        if status.as_u16() == 404 && part.optional {
            continue;
        }
        if status.as_u16() == 404 && m.kind == "pack" {
            return Err(not_published(part.file));
        }
        if status.as_u16() == 416 {
            // already complete
        } else if !status.is_success() {
            crate::log::write("download", &format!("{status} for {}", part.file));
            return Err(format!("Download failed ({status}) for {}", part.file));
        }
        if status.as_u16() == 200 {
            have = 0; // the server ignored the range: start over
        }
        let mut out = fs::OpenOptions::new().create(true).append(have > 0).write(true).truncate(have == 0).open(&tmp).map_err(|e| e.to_string())?;
        let mut buf = vec![0u8; 256 * 1024];
        loop {
            if cancel.load(Ordering::SeqCst) {
                return Err("Cancelled".into());
            }
            let n = resp.read(&mut buf).map_err(|e| format!("Download stopped: {e}"))?;
            if n == 0 {
                break;
            }
            out.write_all(&buf[..n]).map_err(|e| format!("Can't save: {e}"))?;
            have += n as u64;
            if last.elapsed() > Duration::from_millis(250) {
                last = Instant::now();
                let _ = app.emit("model-progress", json!({ "id": m.id, "got": done_bytes + have, "total": total_expected }));
            }
        }
        drop(out);
        done_bytes += have;
        if let Some(want) = part.sha256 {
            let got = sha256_file(&tmp).map_err(|e| format!("Can't check {}: {e}", part.file))?;
            if !got.eq_ignore_ascii_case(want) {
                let _ = fs::remove_file(&tmp);
                crate::log::write("download", &format!("{} has the wrong SHA-256: {got}, expected {want}", part.file));
                return Err(format!("{} did not match its expected checksum, so it was deleted. Try again later.", part.file));
            }
        }
        if part.zip {
            unzip(&tmp, &d, m.kind == "voskLib").map_err(|e| format!("Can't unpack {}: {e}", part.file))?;
            let _ = fs::remove_file(&tmp);
        } else {
            fs::rename(&tmp, &target).map_err(|e| e.to_string())?;
        }
    }
    fs::write(d.join(".done"), m.size_mb.to_string()).map_err(|e| e.to_string())?;
    Ok(())
}

pub(crate) fn sha256_file(p: &Path) -> std::io::Result<String> {
    use sha2::{Digest, Sha256};
    let mut f = fs::File::open(p)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 20];
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(h.finalize().iter().map(|b| format!("{b:02x}")).collect())
}

/// What to tell you when a graphics card part isn't on GitHub yet.
pub fn not_published(file: &str) -> String {
    let v = env!("CARGO_PKG_VERSION");
    format!("{file} isn't published yet. It comes from Clarus's own GitHub release v{v} (github.com/{RELEASES_REPO}/releases), which the release \
             workflow builds, or build it on this PC with the Vulkan SDK installed (see README). Until then speech runs on the CPU; \
             TranslateGemma still uses the graphics card.")
}

/// Unpacks a zip. For the Vosk wheel only its vosk\ folder (the DLLs) is kept.
fn unzip(file: &Path, into: &Path, only_vosk: bool) -> Result<(), String> {
    let f = fs::File::open(file).map_err(|e| e.to_string())?;
    let mut z = zip::ZipArchive::new(f).map_err(|e| e.to_string())?;
    for i in 0..z.len() {
        let mut e = z.by_index(i).map_err(|e| e.to_string())?;
        let Some(name) = e.enclosed_name() else { continue }; // no "..\" tricks
        if only_vosk && !name.starts_with("vosk") {
            continue;
        }
        let out = into.join(&name);
        if e.is_dir() {
            fs::create_dir_all(&out).map_err(|e| e.to_string())?;
            continue;
        }
        if let Some(p) = out.parent() {
            fs::create_dir_all(p).map_err(|e| e.to_string())?;
        }
        let mut w = fs::File::create(&out).map_err(|e| e.to_string())?;
        std::io::copy(&mut e, &mut w).map_err(|e| e.to_string())?;
    }
    Ok(())
}
