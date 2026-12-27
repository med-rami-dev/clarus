"""Makes a test recording: voice-like bursts + mains hum + hiss, then measures
what the engine removed. Usage:
    python make_test_signal.py make  noisy.wav
    python make_test_signal.py check noisy.wav cleaned.wav
Needs numpy and scipy."""
import sys
import numpy as np
from scipy.io import wavfile

SR, MAINS = 48000, 50.0
DELAY = 560  # engine latency in samples at 48 kHz (noise reduction 512 + limiter 48)


def voice(t):
    """Harmonic bursts (0.6 s on, 0.6 s off) standing in for speech."""
    f0 = 140 + 20 * np.sin(2 * np.pi * 0.7 * t)
    phase = 2 * np.pi * np.cumsum(f0) / SR
    v = sum(np.sin(k * phase) / k ** 1.2 for k in range(1, 25))
    gate = ((t % 1.2) < 0.6).astype(float)
    gate = np.convolve(gate, np.ones(480) / 480, mode="same")
    return 0.12 * v * gate, gate


def make(path):
    t = np.arange(SR * 8) / SR
    v, _ = voice(t)
    hum = sum(a * np.sin(2 * np.pi * MAINS * k * t + k)
              for k, a in [(1, .02), (2, .012), (3, .015), (4, .006), (5, .008), (7, .004)])
    hiss = np.random.default_rng(1).normal(0, 0.004, t.size)
    x = v + hum + hiss
    wavfile.write(path, SR, (x * 32767).astype(np.int16))


def load(path):
    sr, x = wavfile.read(path)
    if x.dtype == np.int16:
        x = x / 32768.0
    elif x.dtype == np.int32:
        x = x / 2147483648.0
    return x.astype(float)


def tone_db(x, f):
    n = np.arange(x.size)
    w = np.hanning(x.size)
    return 20 * np.log10(abs(np.sum(x * w * np.exp(-2j * np.pi * f * n / SR))) / np.sum(w) * 2 + 1e-12)


def rms_db(x):
    return 20 * np.log10(np.sqrt(np.mean(x ** 2)) + 1e-12)


def check(a_path, b_path):
    a, b = load(a_path), load(b_path)
    b = b[DELAY:]
    n = min(a.size, b.size)
    a, b = a[:n], b[:n]
    t = np.arange(n) / SR
    _, gate = voice(t)
    start = 3 * SR  # let the noise tracker settle
    quiet = (gate < 0.001) & (t > 3)
    loud = (gate > 0.999) & (t > 3)

    print("Hum level (dB), before -> after")
    for k in (1, 2, 3, 4, 5, 7):
        f = MAINS * k
        print(f"  {f:5.0f} Hz: {tone_db(a[start:], f):6.1f} -> {tone_db(b[start:], f):6.1f}")
    print(f"Noise in the gaps between words: {rms_db(a[quiet]):.1f} -> {rms_db(b[quiet]):.1f} dB")
    print(f"Level while 'speaking':          {rms_db(a[loud]):.1f} -> {rms_db(b[loud]):.1f} dB")
    print(f"Output peak: {20 * np.log10(np.max(np.abs(b))):.1f} dBFS")


if __name__ == "__main__":
    make(sys.argv[2]) if sys.argv[1] == "make" else check(sys.argv[2], sys.argv[3])
