#!/usr/bin/env python3
"""Make synthetic training audio for the "Clarus" wake word.

Speaks "Clarus" (and many words that are NOT "Clarus") with every offline
voice on the machine (espeak-ng, its mbrola voices and festival), then
mixes them into 2-second clips with noise, room echo and level changes.

Real recordings make a much better model. Put your own 16 kHz mono WAVs in
  tools/wakeword/real/positive/   ("Clarus" said once per file)
  tools/wakeword/real/negative/   (anything else: game chat, music...)
and they are used too (each file 3x with different noise).

Needs on Linux: espeak-ng, mbrola + voices, festival (see README.md).
Output: data/clips_<split>.npz with x (int16, N x 32000) and y (0/1).
"""
import os, sys, random, subprocess, tempfile, glob, json
import numpy as np
import soundfile as sf
from scipy.signal import resample_poly, fftconvolve, butter, sosfilt
from multiprocessing import Pool

SR = 16000
CLIP = 32000                     # 2.0 s, the detector's view
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "data")
rng = random.Random(1234)

POS = {
    "en": ["Clarus", "Klarus", "Clairus", "Klahrus", "Claruss", "Clar-us", "Klahr-us"],
    "fr": ["Klarousse", "Klaroussse"],
    "ar": ["كلاروس"],
    "de": ["Klarus"], "es": ["Klarus"], "it": ["Klarus"],
}
CONFUSE = {
    "en": ["Clara", "Claris", "Clarice", "Clarissa", "Claire", "Clark", "Clarke",
           "chorus", "Carlos", "Klaus", "clarity", "clear us", "clarify", "Clarion",
           "class", "glass", "glorious", "Laurus", "Taurus", "Horus", "Icarus",
           "Lazarus", "Marcus", "Cyrus", "Darius", "virus", "Sirius", "Pharos",
           "Clorox", "cluster", "colors", "Corolla", "clarinet", "car us", "carrots",
           "Claude", "claws", "clear", "close", "Klara's", "Larus", "Paris", "Harris",
           "Doris", "Boris", "chorus line", "Clarus" [:-1] + "a", "Clarity now",
           "careless", "Caleb", "Arras", "Aurus", "clamorous", "Carla", "Klarna"],
    "fr": ["Clara", "Clarisse", "clairement", "Carlos", "clarté", "Claude", "carrosse", "Larousse", "Klaus", "colosse"],
    "ar": ["كلارا", "كاروس", "قاروس", "كلاس", "كارلوس"],
    "de": ["Klara", "Klaus", "klar", "Karus"], "es": ["Clara", "Carlos", "claro"], "it": ["Clara", "chiaro", "Carlo"],
}
GAME = ["reload", "enemy left", "push now", "one shot", "nice one", "go go go", "behind you",
        "careful", "I'm down", "revive me", "cover me", "on your right", "need ammo",
        "they're camping", "rotate", "flank them", "good game", "what the hell", "drop here",
        "mute", "unmute", "Goth Mommy", "Grandpa", "Deep Man", "Girl", "Grandma", "normal voice",
        "share music", "stop music", "music up", "music down", "record", "stop recording",
        "take note", "play airhorn", "hello", "can you hear me", "wait for me", "loot the house",
        "car outside", "one more game", "I'm reloading", "he's cracked", "class is ready",
        "clear the room", "clear right", "clear left", "all clear"]
CMDS = ["mute", "unmute", "Goth Mommy", "Grandpa", "Deep Man", "share music", "stop music",
        "music up", "record", "take note", "normal voice", "Girl", "Grandma"]

def espeak_voices():
    natives = {"en": ["en-us", "en-gb", "en-gb-x-gbclan", "en-gb-x-rp", "en-gb-x-gbcwmd",
                      "en-029", "en-us-nyc", "en-gb-scotland"],
               "fr": ["fr", "fr-be"], "ar": ["ar"], "de": ["de"], "es": ["es", "es-419"], "it": ["it"]}
    mb = {"en": ["mb-us1", "mb-us2", "mb-us3", "mb-en1", "mb-de1-en", "mb-de2-en", "mb-de3-en",
                 "mb-de4-en", "mb-fr1-en", "mb-fr4-en"],
          "fr": ["mb-fr1", "mb-fr4"], "ar": ["mb-ar1", "mb-ar2"], "de": ["mb-de1", "mb-de2", "mb-de3", "mb-de4"],
          "es": ["mb-es1"], "it": ["mb-it3"]}
    variants = [os.path.basename(p) for p in glob.glob("/usr/lib/x86_64-linux-gnu/espeak-ng-data/voices/!v/*")]
    variants = [v for v in variants if v not in ("whisper", "whisperf", "croak", "Demonic", "UniRobot", "anikaRobot")]
    return natives, mb, variants

FEST = ["kal_diphone", "ked_diphone", "rab_diphone", "don_diphone", "en1_mbrola",
        "us1_mbrola", "us2_mbrola", "us3_mbrola", "cmu_us_slt_arctic_hts"]
# voices only used for testing, so the score shows how it does on a voice it never heard
HOLDOUT = {"mb-us3", "en-gb-scotland", "rab_diphone", "cmu_us_slt_arctic_hts", "mb-fr4", "mb-ar2"}

def tts(job):
    kind, voice, text, speed, pitch = job
    fd, path = tempfile.mkstemp(suffix=".wav"); os.close(fd)
    try:
        if kind == "espeak":
            r = subprocess.run(["espeak-ng", "-v", voice, "-s", str(speed), "-p", str(pitch), "-w", path, text],
                               capture_output=True, timeout=30)
        else:
            scm = f'(voice_{voice})'
            r = subprocess.run(["text2wave", "-eval", scm, "-o", path], input=text.encode(),
                               capture_output=True, timeout=60)
        if r.returncode != 0 or os.path.getsize(path) < 1000:
            return None
        x, sr = sf.read(path, dtype="float32")
        if x.ndim > 1: x = x.mean(1)
        if sr != SR:
            from math import gcd
            g = gcd(sr, SR); x = resample_poly(x, SR // g, sr // g).astype(np.float32)
        # trim silence
        e = np.abs(x) > 0.02 * (np.abs(x).max() + 1e-9)
        if not e.any(): return None
        i0 = max(0, np.argmax(e) - 160); i1 = min(len(x), len(x) - np.argmax(e[::-1]) + 160)
        x = x[i0:i1]
        if len(x) < 1600 or len(x) > 6 * SR: return None
        return (voice, text, (x / (np.abs(x).max() + 1e-9)).astype(np.float32))
    finally:
        os.unlink(path)

def jobs_for(texts_by_lang, n_per_text_voice, seed):
    r = random.Random(seed)
    natives, mb, variants = espeak_voices()
    jobs = []
    for lang, texts in texts_by_lang.items():
        for t in texts:
            for v in natives.get(lang, []):
                for _ in range(n_per_text_voice):
                    vv = v + "+" + r.choice(variants) if r.random() < 0.8 else v
                    jobs.append(("espeak", vv, t, r.randint(110, 210), r.randint(15, 85)))
            for v in mb.get(lang, []):
                for _ in range(max(1, n_per_text_voice // 3)):
                    jobs.append(("espeak", v, t, r.randint(110, 200), r.randint(20, 80)))
            if lang == "en":
                for v in FEST:
                    jobs.append(("fest", v, t, 0, 0))
    return jobs

def base_voice(v):
    return v.split("+")[0]

# ---------- mixing ----------
def pink(n, r):
    w = r.standard_normal(n); f = np.fft.rfft(w); k = np.arange(len(f)); k[0] = 1
    return np.fft.irfft(f / np.sqrt(k), n)

def brown(n, r):
    x = np.cumsum(r.standard_normal(n)); x -= np.convolve(x, np.ones(800) / 800, "same"); return x

def noise(n, r, speech_pool):
    k = r.integers(0, 6)
    if k == 0: x = r.standard_normal(n)
    elif k == 1: x = pink(n, r)
    elif k == 2: x = brown(n, r)
    elif k == 3 and speech_pool:            # babble: several talkers
        x = np.zeros(n)
        for _ in range(r.integers(2, 6)):
            s = speech_pool[r.integers(len(speech_pool))]
            o = r.integers(-len(s), n)
            a, b = max(0, o), min(n, o + len(s))
            if b > a: x[a:b] += s[a - o:b - o] * r.uniform(0.3, 1)
    elif k == 4:                             # hum + fan
        t = np.arange(n) / SR
        x = np.sin(2 * np.pi * r.choice([50, 60]) * t) * 0.5 + pink(n, r) * 0.5
    else:                                    # clicks (keyboard, mouse)
        x = r.standard_normal(n) * 0.02
        for _ in range(r.integers(5, 40)):
            p = r.integers(0, n - 200); x[p:p + 200] += r.standard_normal(200) * np.exp(-np.arange(200) / 30)
    return x / (np.sqrt(np.mean(x ** 2)) + 1e-9)

def room(r):
    t60 = r.uniform(0.15, 0.7); n = int(t60 * SR)
    h = r.standard_normal(n) * np.exp(-6.9 * np.arange(n) / n); h[0] = 1.0 / r.uniform(0.3, 1.0)
    return h / np.abs(h).max()

def colour(x, r):
    lo = r.uniform(60, 350); hi = r.uniform(3000, 7800)
    sos = butter(2, [lo, hi], btype="band", fs=SR, output="sos")
    return sosfilt(sos, x)

def speed(x, r):
    f = r.uniform(0.85, 1.18)
    up = 100; down = int(round(100 * f))
    return resample_poly(x, up, down)

def augment(x, r, speech_pool):
    if r.random() < 0.45: x = fftconvolve(x, room(r))[:len(x)]
    if r.random() < 0.7: x = colour(x, r)
    x = x / (np.sqrt(np.mean(x ** 2)) + 1e-9)
    if r.random() < 0.85:
        snr = r.uniform(-3, 30)
        x = x + noise(len(x), r, speech_pool) * 10 ** (-snr / 20)
    level = 10 ** (r.uniform(-38, -10) / 20)
    x = x / (np.sqrt(np.mean(x ** 2)) + 1e-9) * level
    if r.random() < 0.05: x = np.clip(x * 4, -0.5, 0.5)
    return x

def place(word, r, before_pool, after_pool, end_lo=800, end_hi=4800):
    """Put `word` so it ends 50-300 ms before the clip's end, with speech/silence around it."""
    clip = np.zeros(CLIP)
    end = CLIP - r.integers(end_lo, end_hi)
    w = word[-end:] if len(word) > end else word
    start = end - len(w)
    clip[start:end] = w
    if before_pool and r.random() < 0.5:
        s = before_pool[r.integers(len(before_pool))] * r.uniform(0.4, 1.2)
        gap = r.integers(800, 8000); e2 = start - gap
        if e2 > 0:
            seg = s[-e2:]; clip[e2 - len(seg):e2] += seg
    if after_pool and r.random() < 0.5:
        s = after_pool[r.integers(len(after_pool))] * r.uniform(0.6, 1.1)
        st = end + r.integers(0, 2400)
        if st < CLIP:
            seg = s[:CLIP - st]; clip[st:st + len(seg)] += seg
    return clip

def main():
    os.makedirs(OUT, exist_ok=True)
    cache = os.path.join(OUT, "tts_cache.npz")
    if not os.path.exists(cache):
        pos_jobs = jobs_for(POS, 26, 1)
        conf_jobs = jobs_for(CONFUSE, 4, 2)
        game_jobs = jobs_for({"en": GAME, "fr": ["salut", "attends", "recharge", "à droite", "c'est bon"],
                              "ar": ["يا خويا", "روح", "ارجع", "صحيت"]}, 2, 3)
        cmd_jobs = jobs_for({"en": CMDS}, 2, 4)
        words = [w.strip() for w in open("/usr/share/dict/words") if w.strip().isalpha() and w.strip().islower()]
        r = random.Random(5)
        sent = [" ".join(r.choice(words) for _ in range(r.randint(3, 9))) for _ in range(1400)]
        sent_jobs = []
        natives, mb, variants = espeak_voices()
        en_voices = natives["en"] + mb["en"]
        for s in sent:
            sent_jobs.append(("espeak", r.choice(en_voices) + ("+" + r.choice(variants) if r.random() < .5 else ""), s,
                              r.randint(120, 200), r.randint(20, 80)))
        for s in sent[:120]:
            sent_jobs.append(("fest", r.choice(FEST), s, 0, 0))
        allj = [("pos", j) for j in pos_jobs] + [("conf", j) for j in conf_jobs] + \
               [("game", j) for j in game_jobs] + [("cmd", j) for j in cmd_jobs] + [("sent", j) for j in sent_jobs]
        print("tts jobs", {k: sum(1 for a, _ in allj if a == k) for k in ["pos", "conf", "game", "cmd", "sent"]}, flush=True)
        with Pool(os.cpu_count()) as p:
            res = p.map(tts, [j for _, j in allj], chunksize=8)
        store = {}
        for (cat, _), r_ in zip(allj, res):
            if r_ is None: continue
            store.setdefault(cat, []).append(r_)
        np.savez_compressed(cache, **{cat: np.array([(v, t) for v, t, _ in L], dtype=object) for cat, L in store.items()},
                            **{cat + "_audio": np.array([a for _, _, a in L], dtype=object) for cat, L in store.items()})
        print("tts done", {k: len(v) for k, v in store.items()}, flush=True)
    d = np.load(cache, allow_pickle=True)
    cats = {}
    for cat in ["pos", "conf", "game", "cmd", "sent"]:
        meta = d[cat]; aud = d[cat + "_audio"]
        cats[cat] = [(m[0], m[1], a) for m, a in zip(meta, aud)]

    for split in ["train", "test"]:
        if os.path.exists(os.path.join(OUT, f"clips_{split}.npz")) and split == "train":
            continue
        r = np.random.default_rng(10 if split == "train" else 20)
        def sel(cat):
            return [a for v, t, a in cats[cat] if (base_voice(v) in HOLDOUT) == (split == "test")]
        pos, conf, game, cmd, sent = map(sel, ["pos", "conf", "game", "cmd", "sent"])
        speech = sent + game
        X, Y = [], []
        class _L(list):
            def append(self, v):   # keep clips as int16 to save memory
                super().append((np.clip(v, -1, 1) * 32767).astype(np.int16))
        X = _L()
        reps = 3 if split == "train" else 2
        for w in pos:
            for _ in range(reps):
                X.append(augment(place(speed(w, r), r, speech, cmd), r, speech)); Y.append(1)
        for w in conf:
            for _ in range(3):
                X.append(augment(place(speed(w, r), r, speech, cmd), r, speech)); Y.append(0)
        for w in game + cmd:
            for _ in range(2):
                X.append(augment(place(speed(w, r), r, speech, speech), r, speech)); Y.append(0)
        for w in sent:
            for _ in range(2):
                c = np.zeros(CLIP); o = r.integers(-len(w) + 1600, CLIP - 1600)
                a, b = max(0, o), min(CLIP, o + len(w)); c[a:b] = w[a - o:b - o]
                X.append(augment(c, r, speech)); Y.append(0)
        n_noise = len(X) // 8
        for _ in range(n_noise):
            X.append(augment(np.zeros(CLIP) + 1e-4 * r.standard_normal(CLIP), r, speech) if r.random() < .3
                     else noise(CLIP, r, speech) * 10 ** (r.uniform(-50, -15) / 20)); Y.append(0)
        # partial word: only "Cla-" or cut "Clarus" -> must not fire (helps timing)
        for w in pos[: len(pos) // 2]:
            cut = w[: int(len(w) * r.uniform(0.35, 0.6))]
            X.append(augment(place(cut, r, speech, None), r, speech)); Y.append(0)
        X = np.stack(X); Y = np.array(Y)
        np.savez_compressed(os.path.join(OUT, f"clips_{split}.npz"), x=X, y=Y)
        print(split, X.shape, "positives", int(Y.sum()), flush=True)
        del X
        # a long stream of only non-wake speech, for false alarms per hour
        if split == "test":
            allneg = [a for v, t, a in cats["sent"] + cats["game"] + cats["conf"] + cats["cmd"]]
            r.shuffle(allneg)
            stream = []
            for w in allneg:
                stream.append(augment(np.concatenate([w, np.zeros(r.integers(1600, 12000))]), r, speech))
            s = np.concatenate(stream)
            np.save(os.path.join(OUT, "neg_stream.npy"), (np.clip(s, -1, 1) * 32767).astype(np.int16))
            print("neg stream minutes", len(s) / SR / 60)

if __name__ == "__main__":
    main()
