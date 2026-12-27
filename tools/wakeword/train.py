#!/usr/bin/env python3
"""Train the "Clarus" wake word head on top of openWakeWord's features.
  python train.py --mel melspectrogram.onnx --emb embedding_model.onnx
Reads data/clips_train.npz and data/clips_test.npz (make_data.py) and writes
clarus_ww.bin, the file Clarus loads (models/wakeword/clarus_ww.bin).
"""
import argparse, os, struct, json
import numpy as np
from openwakeword.utils import AudioFeatures
from sklearn.neural_network import MLPClassifier

HERE = os.path.dirname(os.path.abspath(__file__))
ap = argparse.ArgumentParser()
ap.add_argument("--mel", required=True); ap.add_argument("--emb", required=True)
ap.add_argument("--out", default=os.path.join(HERE, "clarus_ww.bin"))
ap.add_argument("--hidden", type=int, default=64)
a = ap.parse_args()

F = AudioFeatures(melspec_model_path=a.mel, embedding_model_path=a.emb, ncpu=os.cpu_count())

def feats(path):
    cache = path.replace(".npz", "_feat.npy")
    d = np.load(path)
    if os.path.exists(cache):
        return np.load(cache), d["y"]
    x = d["x"]
    parts = []
    for i in range(0, len(x), 2000):          # int16 PCM, in parts to save memory
        e = F.embed_clips(x[i:i + 2000], batch_size=256, ncpu=os.cpu_count())   # (n, 16, 96)
        parts.append(e[:, -16:, :].reshape(len(e), -1).astype(np.float32))
        print("features", i + len(e), "/", len(x), flush=True)
    e = np.concatenate(parts)
    np.save(cache, e)
    return e, d["y"]

Xtr, ytr = feats(os.path.join(HERE, "data/clips_train.npz"))
Xte, yte = feats(os.path.join(HERE, "data/clips_test.npz"))
print("train", Xtr.shape, ytr.sum(), "test", Xte.shape, yte.sum(), flush=True)

# Everyday speech, run through the C++ front end (ww_embed) as 80 ms windows:
# without these the head fires on the end of almost any word.
import glob
def windows(e, step=2):
    return np.stack([e[i - 15:i + 1].reshape(-1) for i in range(15, len(e), step)])
stream = [windows(np.fromfile(f, np.float32).reshape(-1, 97)[:, :96]) for f in sorted(glob.glob(os.path.join(HERE, "data/stream*.emb")))]
if stream:
    Xs = np.concatenate(stream)
    Xtr = np.concatenate([Xtr, Xs]); ytr = np.concatenate([ytr, np.zeros(len(Xs), int)])
    print("everyday speech windows", len(Xs), flush=True)

mu = Xtr.mean(0); sd = Xtr.std(0) + 1e-3
def norm(x): return (x - mu) / sd

rng = np.random.default_rng(0)
w = np.where(ytr == 1, 4.0, 1.0)
for rnd in range(2):
    # resample: more of the positives and of the negatives the last round got wrong
    p = w / w.sum()
    idx = rng.choice(len(ytr), size=min(len(ytr), 200000), p=p)
    clf = MLPClassifier(hidden_layer_sizes=(a.hidden, a.hidden), alpha=1e-2, batch_size=512,
                        learning_rate_init=1e-3, max_iter=60, early_stopping=True, random_state=rnd)
    clf.fit(norm(Xtr[idx]), ytr[idx])
    s = clf.predict_proba(norm(Xtr))[:, 1]
    w = np.where(ytr == 1, 4.0, 1.0)
    w[(ytr == 0) & (s > 0.1)] *= 10.0
    st = clf.predict_proba(norm(Xte))[:, 1]
    for th in (0.5, 0.7, 0.85):
        print(f"round {rnd} th {th}: test recall {np.mean(st[yte == 1] > th):.3f}  "
              f"test false accepts {np.mean(st[yte == 0] > th):.4f} of {int((yte == 0).sum())}", flush=True)

# write: standardisation folded into the first layer; the mean goes at the end
# (CWH2) for the "your voice" check, which compares centred windows
W = [c.T.astype(np.float32) for c in clf.coefs_]          # (out, in)
B = [b.astype(np.float32) for b in clf.intercepts_]
W[0] = W[0] / sd[None, :]
B[0] = B[0] - W[0] @ mu
acts = [1] * (len(W) - 1) + [2]
with open(a.out, "wb") as f:
    f.write(b"CWH2"); f.write(struct.pack("<i", len(W)))
    for w_, b_, act in zip(W, B, acts):
        f.write(struct.pack("<3i", w_.shape[1], w_.shape[0], act))
        f.write(np.ascontiguousarray(w_).tobytes()); f.write(b_.tobytes())
    f.write(mu.astype(np.float32).tobytes())
print("wrote", a.out, os.path.getsize(a.out), "bytes")
