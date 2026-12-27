"""Train one Clarus AI voice (RVC v2, 48 kHz, with pitch) from a folder of clean speech.

Run from anywhere:
  python clarus_train_voice.py --rvc RVC_ROOT --name clarus-woman-1 --wavs DIR --out DIR [--epochs 150] [--batch 8] [--device cuda|cpu]

Steps: cut the recordings into short pieces, find the pitch (RMVPE), read the speech
features (HuBERT), write the file list and settings, train, then build a small search index.
Training can be stopped and started again: it carries on from the last saved checkpoint
in RVC_ROOT/logs/NAME (keep that folder, for example on Google Drive).
Writes NAME.pth and NAME.index into --out.
"""
import argparse, glob, json, os, random, shutil, subprocess, sys
import numpy as np

def run(cmd, cwd):
    print("\n>>", " ".join(cmd), flush=True)
    env = dict(os.environ)
    env["PYTHONPATH"] = cwd + os.pathsep + env.get("PYTHONPATH", "")
    env["PYTHONSAFEPATH"] = "1"   # RVC has train/train.py next to the train package
    r = subprocess.run(cmd, cwd=cwd, env=env)
    if r.returncode != 0:
        sys.exit("Step failed (exit code %d): %s" % (r.returncode, " ".join(cmd)))

def count(d, pattern="*"):
    return len(glob.glob(os.path.join(d, pattern)))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rvc", required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--wavs", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--epochs", type=int, default=150)
    ap.add_argument("--save-every", type=int, default=10)
    ap.add_argument("--batch", type=int, default=8)
    ap.add_argument("--device", default="cuda")
    ap.add_argument("--no-pretrained", action="store_true", help="only for a quick test")
    ap.add_argument("--index-size", type=int, default=10000, help="most vectors kept in the index")
    a = ap.parse_args()

    root = os.path.abspath(a.rvc)
    py = sys.executable
    exp = os.path.join(root, "logs", a.name)
    os.makedirs(exp, exist_ok=True)
    os.makedirs(a.out, exist_ok=True)
    cpus = max(1, min(8, os.cpu_count() or 1))
    gpu = a.device.startswith("cuda")

    # 1. Cut into pieces, resampled to 48 kHz (skipped if already done)
    if count(os.path.join(exp, "0_gt_wavs"), "*.wav") == 0:
        run([py, "train/preprocess.py", os.path.abspath(a.wavs), "48000", str(cpus), exp, "False", "3.7"], root)
    # 2. Pitch
    if count(os.path.join(exp, "2b-f0nsf")) < count(os.path.join(exp, "1_16k_wavs")):
        if gpu:
            run([py, "train/dataset/extract_f0.py", "cuda", "1", "0", "0", exp, "true"], root)
        else:
            run([py, "train/dataset/extract_f0.py", "cpu", exp, str(cpus), "rmvpe"], root)
    # 3. Speech features
    if count(os.path.join(exp, "3_feature768")) < count(os.path.join(exp, "1_16k_wavs")):
        if gpu:
            run([py, "train/dataset/extract_hubert_feature.py", "cuda:0", "1", "0", "0", exp, "v2", "true"], root)
        else:
            run([py, "train/dataset/extract_hubert_feature.py", "cpu", "1", "0", exp, "v2", "false"], root)

    # The voice's usual pitch, so Clarus can set the key by itself
    f0s = [np.load(f) for f in glob.glob(os.path.join(exp, "2b-f0nsf", "*.wav.npy"))]
    f0 = np.concatenate([v[v > 0] for v in f0s if v.size]) if f0s else np.array([])
    f0_median = float(np.median(f0)) if f0.size else 0.0
    print("Usual pitch of this voice: %.0f Hz" % f0_median, flush=True)

    # 4. File list and settings, as RVC's own training page writes them (one speaker, id 0)
    def names(sub, strip):
        return {f[: -len(strip)] for f in os.listdir(os.path.join(exp, sub)) if f.endswith(strip)}
    keep = names("0_gt_wavs", ".wav") & names("3_feature768", ".npy") & names("2a_f0", ".wav.npy") & names("2b-f0nsf", ".wav.npy")
    if not keep:
        sys.exit("No usable pieces after preparing the recordings")
    lines = ["%s/0_gt_wavs/%s.wav|%s/3_feature768/%s.npy|%s/2a_f0/%s.wav.npy|%s/2b-f0nsf/%s.wav.npy|0"
             % (exp, n, exp, n, exp, n, exp, n) for n in sorted(keep)]
    mute = os.path.join(root, "logs", "mute")
    for _ in range(2):
        lines.append("%s/0_gt_wavs/mute48k.wav|%s/3_feature768/mute.npy|%s/2a_f0/mute.wav.npy|%s/2b-f0nsf/mute.wav.npy|0"
                     % (mute, mute, mute, mute))
    random.shuffle(lines)
    open(os.path.join(exp, "filelist.txt"), "w", encoding="utf8").write("\n".join(lines))
    cfg_path = os.path.join(exp, "config.json")
    if not os.path.exists(cfg_path):
        cfg = json.load(open(os.path.join(root, "configs", "v2", "48k.json"), encoding="utf8"))
        cfg.pop("speaker_info", None)
        json.dump(cfg, open(cfg_path, "w", encoding="utf8"), ensure_ascii=False, indent=4, sort_keys=True)
    print("Pieces to learn from:", len(keep), flush=True)

    # 5. Train (carries on from logs/NAME/G_*.pth if a session was cut off)
    final = os.path.join(root, "assets", "weights", a.name + ".pth")
    if not os.path.exists(final):
        cmd = [py, "train/train.py", "-e", a.name, "-sr", "48k", "-f0", "1", "-bs", str(a.batch),
               "-te", str(a.epochs), "-se", str(a.save_every), "-l", "1", "-c", "0", "-sw", "0", "-v", "v2"]
        if gpu:
            cmd[cmd.index("-te"):cmd.index("-te")] = ["-g", "0"]
        if not a.no_pretrained:
            cmd += ["-pg", "assets/pretrained_v2/f0G48k.pth", "-pd", "assets/pretrained_v2/f0D48k.pth"]
        os.makedirs(os.path.join(root, "assets", "weights"), exist_ok=True)
        run(cmd, root)
    if not os.path.exists(final):
        sys.exit("Training ended without a finished voice (%s)" % final)
    shutil.copy(final, os.path.join(a.out, a.name + ".pth"))

    # 6. Search index: the voice's own sounds, kept small (at most --index-size vectors, about 30 MB)
    import faiss
    feats = [np.load(f) for f in sorted(glob.glob(os.path.join(exp, "3_feature768", "*.npy")))]
    big = np.concatenate(feats, 0).astype(np.float32)
    np.random.default_rng(0).shuffle(big)
    if big.shape[0] > a.index_size:
        from sklearn.cluster import MiniBatchKMeans
        big = MiniBatchKMeans(n_clusters=a.index_size, batch_size=256 * cpus, compute_labels=False,
                              init="random", n_init=1, random_state=0).fit(big).cluster_centers_.astype(np.float32)
    n_ivf = max(1, min(int(16 * np.sqrt(big.shape[0])), big.shape[0] // 39))
    index = faiss.index_factory(768, "IVF%d,Flat" % n_ivf)
    faiss.extract_index_ivf(index).nprobe = 1
    index.train(big)
    for s in range(0, big.shape[0], 8192):
        index.add(big[s: s + 8192])
    faiss.write_index(index, os.path.join(a.out, a.name + ".index"))
    import soundfile
    seconds = sum(soundfile.info(f).duration for f in glob.glob(os.path.join(exp, "0_gt_wavs", "*.wav")))
    json.dump({"name": a.name, "f0": round(f0_median, 1), "epochs": a.epochs, "trainedSeconds": round(seconds)},
              open(os.path.join(a.out, a.name + ".json"), "w"), indent=2)
    print("\nDone:", os.path.join(a.out, a.name + ".pth"), "and", a.name + ".index", flush=True)

if __name__ == "__main__":
    main()
