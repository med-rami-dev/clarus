//! clarus_mt: the light translation helper for Clarus captions.
//! Runs Meta's m2m100 418M (MIT) through CTranslate2 (MIT), CPU int8.
//! Reads JSON lines on stdin: {"id":1,"text":"hello","src":"en","tgt":"fr"}
//! and writes {"id":1,"text":"bonjour","ms":123} on stdout.
//! Usage: clarus_mt --model <dir with model.bin + sentencepiece.bpe.model> [--threads N]
use anyhow::{Context, Result};
use ct2rs::{Config, ComputeType, Device, TranslationOptions, Translator};
use sentencepiece::SentencePieceProcessor;
use serde_json::{json, Value};
use std::io::{BufRead, Write};
use std::path::{Path, PathBuf};
use std::time::Instant;

/// m2m100's tokenizer: sentencepiece pieces + "</s>"; the language tokens
/// (__en__, __fr__...) are added as prefixes and taken out of the output.
struct M2mTok {
    sp: SentencePieceProcessor,
}
impl ct2rs::Tokenizer for M2mTok {
    fn encode(&self, input: &str) -> Result<Vec<String>> {
        let mut v: Vec<String> = self.sp.encode(input)?.iter().map(|p| p.piece.to_string()).collect();
        v.push("</s>".into());
        Ok(v)
    }
    fn decode(&self, tokens: Vec<String>) -> Result<String> {
        let keep: Vec<String> = tokens
            .into_iter()
            .filter(|t| !(t.starts_with("__") && t.ends_with("__")) && t != "</s>")
            .collect();
        Ok(self.sp.decode_pieces(&keep)?)
    }
}

fn arg(name: &str) -> Option<String> {
    let a: Vec<String> = std::env::args().collect();
    a.iter().position(|x| x == name).and_then(|i| a.get(i + 1).cloned())
}

fn main() -> Result<()> {
    let model = PathBuf::from(arg("--model").context("--model <dir> is needed")?);
    let threads: usize = arg("--threads").and_then(|v| v.parse().ok()).unwrap_or(4);
    let max_len: usize = arg("--max-len").and_then(|v| v.parse().ok()).unwrap_or(128);
    let mut cfg = Config::default();
    cfg.device = Device::CPU;
    cfg.compute_type = ComputeType::INT8;
    cfg.num_threads_per_replica = threads;
    let t0 = Instant::now();
    let sp = SentencePieceProcessor::open(Path::new(&model).join("sentencepiece.bpe.model"))
        .context("sentencepiece.bpe.model")?;
    let tr = Translator::with_tokenizer(&model, M2mTok { sp }, &cfg)?;
    let out = std::io::stdout();
    let mut o = out.lock();
    writeln!(o, "{}", json!({"event":"ready","load_ms": t0.elapsed().as_millis() as u64}))?;
    o.flush()?;
    let opts = TranslationOptions::<String, String> {
        beam_size: 2,
        max_decoding_length: max_len,
        repetition_penalty: 1.1,
        ..Default::default()
    };
    for line in std::io::stdin().lock().lines() {
        let line = line?;
        let v: Value = match serde_json::from_str(&line) { Ok(v) => v, Err(_) => continue };
        if v["cmd"] == "quit" { break; }
        let id = v["id"].clone();
        let text = v["text"].as_str().unwrap_or("").to_string();
        let src = format!("__{}__", v["src"].as_str().unwrap_or("en"));
        let tgt = format!("__{}__", v["tgt"].as_str().unwrap_or("en"));
        let t = Instant::now();
        let res = tr.translate_batch_with_source_and_target_prefix(
            &[text], &[vec![src]], &[vec![tgt]], &opts, None);
        let msg = match res {
            Ok(r) => json!({"id": id, "text": r.get(0).map(|x| x.0.trim().to_string()).unwrap_or_default(),
                            "ms": t.elapsed().as_millis() as u64}),
            Err(e) => json!({"id": id, "error": e.to_string()}),
        };
        writeln!(o, "{}", msg)?;
        o.flush()?;
    }
    Ok(())
}
