// AI voices (RVC): the voice files you add live in %LOCALAPPDATA%\Clarus\voices\.
// Each voice is an RVC v2 model (name.pth) and, if it came with one, its feature
// index (name.index). Clarus ships none: you add the ones you have the rights to.
// The engine runs them (engine/Source/AiVoice.h); this file only keeps the folder.
use std::fs;
use std::path::{Path, PathBuf};

use serde_json::{json, Value};
use tauri::{AppHandle, Manager};

use crate::models;

pub fn dir() -> PathBuf {
    models::root().parent().map(Path::to_path_buf).unwrap_or_else(models::root).join("voices")
}

/// A voice name as a safe file name: letters, digits, space, - and _ only.
fn clean_name(stem: &str) -> String {
    let s: String = stem.chars().map(|c| if c.is_alphanumeric() || c == ' ' || c == '-' || c == '_' { c } else { '_' }).collect();
    let s = s.trim().chars().take(60).collect::<String>();
    if s.is_empty() { "voice".into() } else { s }
}

fn voice_file(name: &str) -> Option<PathBuf> {
    let name = clean_name(name);
    let p = dir().join(format!("{name}.pth"));
    p.is_file().then_some(p)
}

pub fn list() -> Value {
    let mut out = vec![];
    if let Ok(rd) = fs::read_dir(dir()) {
        let mut files: Vec<PathBuf> = rd.flatten().map(|e| e.path())
            .filter(|p| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("pth"))).collect();
        files.sort_by_key(|p| p.file_name().map(|n| n.to_string_lossy().to_lowercase()));
        for p in files {
            let name = p.file_stem().map(|s| s.to_string_lossy().to_string()).unwrap_or_default();
            let size = fs::metadata(&p).map(|m| m.len()).unwrap_or(0);
            out.push(json!({ "name": name, "sizeMb": (size as f64 / 1_048_576.0).round(),
                             "hasIndex": p.with_extension("index").is_file() }));
        }
    }
    Value::Array(out)
}

/// Copies the picked files into the voices folder. A .pth makes a voice; an .index picked
/// with it goes along under the same name. Returns the new list and what was added.
fn add_files(paths: &[PathBuf]) -> Result<Value, String> {
    let models: Vec<&PathBuf> = paths.iter().filter(|p| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("pth"))).collect();
    let indexes: Vec<&PathBuf> = paths.iter().filter(|p| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("index"))).collect();
    if models.is_empty() {
        return Err("Pick an RVC voice file (.pth). Its .index file can come along, picked together with it.".into());
    }
    fs::create_dir_all(dir()).map_err(|e| e.to_string())?;
    let mut added = vec![];
    for m in &models {
        // RVC v2 checkpoints are zip files (PyTorch's format) of a few dozen MB
        let size = fs::metadata(m).map(|x| x.len()).unwrap_or(0);
        let zip = fs::File::open(m).ok().and_then(|mut f| {
            use std::io::Read;
            let mut head = [0u8; 2];
            f.read_exact(&mut head).ok().map(|_| &head == b"PK")
        }).unwrap_or(false);
        if !zip || size < 1_000_000 {
            return Err(format!("{} isn't an RVC voice file.", m.file_name().unwrap_or_default().to_string_lossy()));
        }
        let name = clean_name(&m.file_stem().unwrap_or_default().to_string_lossy());
        fs::copy(m, dir().join(format!("{name}.pth"))).map_err(|e| e.to_string())?;
        // the index that belongs to it: the only one picked, or one whose name holds the voice's name
        let idx = if models.len() == 1 && indexes.len() == 1 { Some(indexes[0]) }
                  else { indexes.iter().copied().find(|i| i.file_stem().is_some_and(|s| s.to_string_lossy().to_lowercase().contains(&name.to_lowercase()))) };
        if let Some(i) = idx {
            fs::copy(i, dir().join(format!("{name}.index"))).map_err(|e| e.to_string())?;
        }
        crate::log::write("voices", &format!("added {name}{}", if idx.is_some() { " with its index" } else { "" }));
        added.push(name);
    }
    Ok(json!({ "voices": list(), "added": added }))
}

#[tauri::command]
pub fn voices_list() -> Value {
    list()
}

#[tauri::command]
pub async fn voices_add(app: AppHandle) -> Result<Value, String> {
    use tauri_plugin_dialog::DialogExt;
    let mut dialog = app.dialog().file().set_title(crate::ui_text(&app, "Add an AI voice (RVC .pth, and its .index if it has one)"))
        .add_filter(crate::ui_text(&app, "RVC voice"), &["pth", "index"]);
    if let Some(win) = app.get_webview_window("main") {
        dialog = dialog.set_parent(&win);
    }
    let Some(picked) = dialog.blocking_pick_files() else { return Ok(json!({ "voices": list(), "added": [] })) };
    let paths: Vec<PathBuf> = picked.into_iter().filter_map(|p| p.into_path().ok()).collect();
    add_files(&paths)
}

#[tauri::command]
pub fn voices_remove(name: String) -> Value {
    if let Some(p) = voice_file(&name) {
        let _ = fs::remove_file(p.with_extension("index"));
        let _ = fs::remove_file(&p);
        crate::log::write("voices", &format!("removed {}", clean_name(&name)));
    }
    list()
}

/// Everything the engine needs to run a voice, or what is missing.
#[tauri::command]
pub fn voices_paths(name: String) -> Result<Value, String> {
    let voice = voice_file(&name).ok_or("That voice file is gone. Add it again.")?;
    let hubert = models::path_of("rvc-hubert").ok_or("The AI voice parts aren't downloaded yet")?;
    let rmvpe = models::path_of("rvc-rmvpe").ok_or("The AI voice parts aren't downloaded yet")?;
    let index = voice.with_extension("index");
    Ok(json!({
        "voice": voice.display().to_string(),
        "index": if index.is_file() { index.display().to_string() } else { String::new() },
        "hubert": hubert.display().to_string(),
        "rmvpe": rmvpe.display().to_string(),
    }))
}

// ---- Clarus's ready voices ---------------------------------------------------------
// Voices trained for Clarus (see ai-voices-training/ in the source) and published on
// the GitHub release "ai-voices" of RELEASES_REPO, with a voices.json that lists them.
// They stand in for the built-in Woman, Goth Mommy, Grandma, Man and Grandpa once
// downloaded. They live in voices\ready\<id>.pth (+ .index, + .json with what the app needs).

pub const READY_TAG: &str = "ai-voices";
/// The built-in voices a ready voice may stand in for.
const READY_FOR: [&str; 5] = ["woman", "goth", "grandma", "man", "grandpa"];

fn ready_url(file: &str) -> String {
    format!("https://github.com/{}/releases/download/{READY_TAG}/{file}", models::RELEASES_REPO)
}

pub fn ready_dir() -> PathBuf {
    dir().join("ready")
}

#[derive(Clone, Debug, PartialEq)]
pub struct ReadyVoice {
    pub id: String,
    pub name: String,
    pub gender: String,
    pub for_: Vec<String>,
    pub f0: f64,
    pub file: String,
    pub bytes: u64,
    pub sha256: String,
    pub index: String,
    pub index_bytes: u64,
    pub index_sha256: String,
    pub credit: String,
}

fn is_hex64(s: &str) -> bool {
    s.len() == 64 && s.chars().all(|c| c.is_ascii_hexdigit())
}

/// Reads voices.json. Anything odd in it is refused, so a damaged or tampered list can't
/// name other files or other places: the files always come from the same release, named
/// after the voice's id, and must match their SHA-256.
pub fn parse_ready(v: &Value) -> Result<Vec<ReadyVoice>, String> {
    if v["format"].as_u64() != Some(1) {
        return Err("The list of Clarus voices is in a newer format. Update Clarus to get them.".into());
    }
    let list = v["voices"].as_array().ok_or("The list of Clarus voices is empty")?;
    let mut out = vec![];
    for x in list.iter().take(20) {
        let s = |k: &str| x[k].as_str().unwrap_or("").to_string();
        let id = s("id");
        if id.is_empty() || id.len() > 40 || !id.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-') {
            return Err(format!("A voice in the list has a bad id: {id}"));
        }
        let file = s("file");
        if file != format!("clarus-{id}.pth") || !is_hex64(&s("sha256")) {
            return Err(format!("The voice {id} in the list isn't valid"));
        }
        let index = s("index");
        if !index.is_empty() && (index != format!("clarus-{id}.index") || !is_hex64(&s("indexSha256"))) {
            return Err(format!("The index of voice {id} in the list isn't valid"));
        }
        let bytes = x["bytes"].as_u64().unwrap_or(0);
        let index_bytes = x["indexBytes"].as_u64().unwrap_or(0);
        if bytes < 1_000_000 || bytes > 400_000_000 || index_bytes > 400_000_000 {
            return Err(format!("The voice {id} in the list has an odd size"));
        }
        let for_: Vec<String> = x["for"].as_array().map(|a| a.iter().filter_map(|f| f.as_str())
            .filter(|f| READY_FOR.contains(f)).map(String::from).collect()).unwrap_or_default();
        let f0 = x["f0"].as_f64().unwrap_or(0.0);
        let gender = if s("gender") == "F" { "F" } else { "M" }.to_string();
        out.push(ReadyVoice {
            name: clean_name(&s("name")),
            credit: s("credit").chars().filter(|c| !c.is_control()).take(200).collect(),
            f0: if (50.0..=500.0).contains(&f0) { f0 } else { 0.0 },
            id, gender, for_, file, bytes, sha256: s("sha256").to_lowercase(), index, index_bytes,
            index_sha256: s("indexSha256").to_lowercase(),
        });
    }
    Ok(out)
}

fn ready_installed(r: &ReadyVoice) -> bool {
    let d = ready_dir();
    d.join(format!("{}.pth", r.id)).is_file() && (r.index.is_empty() || d.join(format!("{}.index", r.id)).is_file())
}

fn describe_ready(list: &[ReadyVoice], credits: &str) -> Value {
    json!({
        "available": !list.is_empty(),
        "credits": credits,
        "voices": list.iter().map(|r| json!({
            "id": r.id, "name": r.name, "gender": r.gender, "for": r.for_, "f0": r.f0,
            "sizeMb": ((r.bytes + r.index_bytes) as f64 / 1_000_000.0).round(),
            "installed": ready_installed(r), "credit": r.credit,
        })).collect::<Vec<_>>(),
    })
}

fn load_cached_ready() -> Option<Value> {
    fs::read_to_string(ready_dir().join("voices.json")).ok().and_then(|t| serde_json::from_str(&t).ok())
}

/// The list of Clarus voices: from GitHub, or the copy saved last time when offline.
#[tauri::command]
pub async fn voices_ready() -> Value {
    let fetched = tauri::async_runtime::spawn_blocking(|| -> Result<Value, String> {
        let http = models::client()?;
        let resp = http.get(ready_url("voices.json")).send().map_err(|e| e.to_string())?;
        if resp.status().as_u16() == 404 {
            return Err("not published".into());
        }
        if !resp.status().is_success() {
            return Err(format!("{}", resp.status()));
        }
        let text = resp.text().map_err(|e| e.to_string())?;
        let v: Value = serde_json::from_str(&text).map_err(|e| e.to_string())?;
        parse_ready(&v)?;
        let _ = fs::create_dir_all(ready_dir());
        let _ = fs::write(ready_dir().join("voices.json"), &text);
        Ok(v)
    }).await.unwrap_or_else(|e| Err(e.to_string()));
    let (v, note) = match fetched {
        Ok(v) => (Some(v), String::new()),
        Err(e) => {
            if e != "not published" { crate::log::write("voices", &format!("Clarus voices list: {e}")); }
            (load_cached_ready(), e)
        }
    };
    let Some(v) = v else {
        return json!({ "available": false, "voices": [], "notPublished": note == "not published", "error": if note == "not published" { String::new() } else { note } });
    };
    match parse_ready(&v) {
        Ok(list) => describe_ready(&list, v["credits"].as_str().unwrap_or("")),
        Err(e) => json!({ "available": false, "voices": [], "error": e }),
    }
}

fn ready_by_id(id: &str) -> Result<ReadyVoice, String> {
    let v = load_cached_ready().ok_or("The list of Clarus voices isn't here yet. Check your internet connection.")?;
    parse_ready(&v)?.into_iter().find(|r| r.id == id).ok_or_else(|| format!("There's no Clarus voice called {id}"))
}

fn download_checked(app: &AppHandle, id: &str, file: &str, sha: &str, done_before: u64, total: u64) -> Result<u64, String> {
    use std::io::{Read, Write};
    use tauri::Emitter;
    let d = ready_dir();
    fs::create_dir_all(&d).map_err(|e| e.to_string())?;
    let ext = Path::new(file).extension().map(|e| e.to_string_lossy().to_string()).unwrap_or_default();
    let target = d.join(format!("{id}.{ext}"));
    let tmp = d.join(format!("{id}.{ext}.part"));
    let http = models::client()?;
    let mut resp = http.get(ready_url(file)).send().map_err(|e| format!("Download failed: {e}"))?;
    if !resp.status().is_success() {
        return Err(format!("Download failed ({}) for {file}", resp.status()));
    }
    let mut out = fs::File::create(&tmp).map_err(|e| e.to_string())?;
    let mut buf = vec![0u8; 256 * 1024];
    let mut got = 0u64;
    let mut last = std::time::Instant::now();
    loop {
        let n = resp.read(&mut buf).map_err(|e| format!("Download stopped: {e}"))?;
        if n == 0 { break; }
        out.write_all(&buf[..n]).map_err(|e| format!("Can't save: {e}"))?;
        got += n as u64;
        if last.elapsed().as_millis() > 250 {
            last = std::time::Instant::now();
            let _ = app.emit("voice-progress", json!({ "id": id, "got": done_before + got, "total": total }));
        }
    }
    drop(out);
    let have = models::sha256_file(&tmp).map_err(|e| e.to_string())?;
    if !have.eq_ignore_ascii_case(sha) {
        let _ = fs::remove_file(&tmp);
        crate::log::write("voices", &format!("{file} has the wrong SHA-256: {have}, expected {sha}"));
        return Err(format!("{file} didn't match its checksum, so it was deleted. Try again later."));
    }
    fs::rename(&tmp, &target).map_err(|e| e.to_string())?;
    Ok(got)
}

/// Downloads one Clarus voice in the background; "voice-progress" events report how it goes.
#[tauri::command]
pub fn voices_ready_get(app: AppHandle, id: String) -> Result<(), String> {
    let r = ready_by_id(&id)?;
    std::thread::spawn(move || {
        use tauri::Emitter;
        let total = r.bytes + r.index_bytes;
        let result = download_checked(&app, &r.id, &r.file, &r.sha256, 0, total).and_then(|got| {
            if r.index.is_empty() { Ok(()) } else { download_checked(&app, &r.id, &r.index, &r.index_sha256, got, total).map(|_| ()) }
        }).and_then(|_| {
            fs::write(ready_dir().join(format!("{}.json", r.id)), json!({ "f0": r.f0, "for": r.for_, "name": r.name }).to_string())
                .map_err(|e| e.to_string())
        });
        let _ = match result {
            Ok(()) => {
                crate::log::write("voices", &format!("got the Clarus voice {}", r.id));
                app.emit("voice-progress", json!({ "id": r.id, "done": true }))
            }
            Err(e) => {
                crate::log::write("voices", &format!("Clarus voice {}: {e}", r.id));
                app.emit("voice-progress", json!({ "id": r.id, "error": e }))
            }
        };
    });
    Ok(())
}

#[tauri::command]
pub fn voices_ready_remove(id: String) {
    if id.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-') && !id.is_empty() {
        for ext in ["pth", "index", "json"] {
            let _ = fs::remove_file(ready_dir().join(format!("{id}.{ext}")));
        }
        crate::log::write("voices", &format!("removed the Clarus voice {id}"));
    }
}

/// What the engine needs to run a Clarus voice.
#[tauri::command]
pub fn voices_ready_paths(id: String) -> Result<Value, String> {
    if id.is_empty() || !id.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-') {
        return Err("Unknown voice".into());
    }
    let voice = ready_dir().join(format!("{id}.pth"));
    if !voice.is_file() {
        return Err("That voice isn't downloaded. Get it again in AI voices.".into());
    }
    let hubert = models::path_of("rvc-hubert").ok_or("The AI voice parts aren't downloaded yet")?;
    let rmvpe = models::path_of("rvc-rmvpe").ok_or("The AI voice parts aren't downloaded yet")?;
    let index = voice.with_extension("index");
    Ok(json!({
        "voice": voice.display().to_string(),
        "index": if index.is_file() { index.display().to_string() } else { String::new() },
        "hubert": hubert.display().to_string(),
        "rmvpe": rmvpe.display().to_string(),
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_safe_file_names() {
        assert_eq!(clean_name("Anime Girl v2"), "Anime Girl v2");
        assert_eq!(clean_name("..\\..\\evil"), "______evil");
        assert_eq!(clean_name("a/b:c"), "a_b_c");
        assert_eq!(clean_name("   "), "voice");
    }

    #[test]
    fn adds_a_voice_with_its_index() {
        let tmp = std::env::temp_dir().join(format!("clarus-voices-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&tmp);
        fs::create_dir_all(tmp.join("src")).unwrap();
        std::env::set_var("CLARUS_MODELS", tmp.join("models"));
        let pth = tmp.join("src").join("My Voice.pth");
        let mut bytes = b"PK\x03\x04".to_vec();
        bytes.resize(2_000_000, 0);
        fs::write(&pth, &bytes).unwrap();
        let idx = tmp.join("src").join("added_IVF256_Flat_nprobe_1_My Voice_v2.index");
        fs::write(&idx, b"index").unwrap();
        let r = add_files(&[pth.clone(), idx]).unwrap();
        assert_eq!(r["added"], json!(["My Voice"]));
        assert_eq!(r["voices"][0]["hasIndex"], json!(true));
        assert!(add_files(&[tmp.join("src").join("nothing.index")]).is_err());
        fs::write(tmp.join("src").join("bad.pth"), b"not a model").unwrap();
        assert!(add_files(&[tmp.join("src").join("bad.pth")]).is_err());
        assert_eq!(voices_remove("My Voice".into()), json!([]));
        let _ = fs::remove_dir_all(&tmp);
    }

    fn manifest() -> Value {
        json!({ "format": 1, "voices": [
            { "id": "woman-1", "name": "Woman 1", "gender": "F", "for": ["woman", "grandma", "dragon"], "f0": 205.5,
              "file": "clarus-woman-1.pth", "bytes": 57_000_000, "sha256": "a".repeat(64),
              "index": "clarus-woman-1.index", "indexBytes": 31_000_000, "indexSha256": "B".repeat(64), "credit": "VCTK speaker p225" } ] })
    }

    #[test]
    fn reads_the_ready_list() {
        let list = parse_ready(&manifest()).unwrap();
        assert_eq!(list.len(), 1);
        assert_eq!(list[0].for_, vec!["woman".to_string(), "grandma".to_string()]);   // unknown roles dropped
        assert_eq!(list[0].index_sha256, "b".repeat(64));
        assert_eq!(list[0].f0, 205.5);
    }

    #[test]
    fn refuses_odd_ready_lists() {
        let mut m = manifest();
        m["voices"][0]["file"] = json!("../../evil.pth");
        assert!(parse_ready(&m).is_err());
        let mut m = manifest();
        m["voices"][0]["id"] = json!("Woman 1");
        assert!(parse_ready(&m).is_err());
        let mut m = manifest();
        m["voices"][0]["sha256"] = json!("123");
        assert!(parse_ready(&m).is_err());
        let mut m = manifest();
        m["format"] = json!(2);
        assert!(parse_ready(&m).is_err());
    }
}
