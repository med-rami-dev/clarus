"""Room echo test for Clarus. Puts a dry voice recording in a simulated empty
room, and checks two things after the engine: that the voice is kept whole, and
how much of the echo was taken away.
Usage:
    python room_echo_test.py make  dry.wav room.wav [T60 seconds, default 0.7] [echo dB, default -6]
    python room_echo_test.py check voice.wav room.wav processed.wav [compare.wav]
"make" also writes voice.wav next to room.wav: the voice as the mic hears it
without the echo (direct sound and first reflections). "check" compares the
processed file with the room recording, or with compare.wav when given (for
example the engine's output with Room echo off, so other stages are left out).
Needs numpy and scipy."""
import os
import sys
import numpy as np
from scipy.io import wavfile
from scipy.signal import fftconvolve, resample_poly

SR = 48000
EARLY_MS = 20   # reflections within 20 ms count as part of the voice


def load(path):
    sr, raw = wavfile.read(path)
    x = raw.astype(float)
    if x.ndim > 1:
        x = x.mean(axis=1)
    if np.issubdtype(raw.dtype, np.integer):
        x = x / float(np.iinfo(raw.dtype).max)
    if sr != SR:
        g = np.gcd(sr, SR)
        x = resample_poly(x, SR // g, sr // g)
    return x


def save(path, x):
    wavfile.write(path, SR, (np.clip(x, -1, 1) * 32767).astype(np.int16))


def room_response(t60, echo_db, rng):
    """Direct sound and first reflections, then a dense echo that dies away by 60 dB in t60 s."""
    n = int(SR * t60 * 1.2)
    early = np.zeros(n)
    early[0] = 1.0
    for ms, a in [(3.1, .45), (5.9, -.38), (9.4, .33), (13.2, -.27), (19.8, .22)]:
        early[int(SR * ms / 1000)] += a
    t = np.arange(n) / SR
    late = rng.normal(0, 1, n) * np.exp(-6.9078 * t / t60) * np.minimum(1, t / 0.01)
    late[: int(SR * 0.004)] = 0
    late *= np.sqrt(10 ** (echo_db / 10) / np.sum(late ** 2))
    return early, late


def make(dry_path, room_path, t60=0.7, echo_db=-6.0):
    rng = np.random.default_rng(7)
    dry = load(dry_path)
    dry = np.concatenate([np.zeros(SR // 2), dry, np.zeros(SR)])
    early, late = room_response(t60, echo_db, rng)
    voice = fftconvolve(dry, early)[: dry.size]
    wet = voice + fftconvolve(dry, late)[: dry.size]
    scale = 0.5 / np.abs(wet).max()
    wet = wet * scale + rng.normal(0, 0.0003, wet.size)   # a quiet mic preamp hiss
    save(os.path.join(os.path.dirname(room_path) or '.', 'voice.wav'), voice * scale)
    save(room_path, wet)


def lag(ref, x):
    n = min(ref.size, x.size, SR * 4)
    c = fftconvolve(x[: n + 8000], ref[:n][::-1])
    return int(np.argmax(np.abs(c[n - 1:])))


def frames(x, n=960):
    m = x.size // n
    return 10 * np.log10(np.mean(x[: m * n].reshape(m, n) ** 2, 1) + 1e-14)


def check(voice, room, proc, compare=None):
    ref = room if compare is None else compare
    ref = ref[lag(room, ref):]
    proc = proc[lag(room, proc):]
    m = min(voice.size, room.size, ref.size, proc.size)
    fv, fe = frames(voice[:m]), frames(room[:m] - voice[:m])
    fr, fp = frames(ref[:m]), frames(proc[:m])
    top = np.percentile(fv, 99)
    talking = (fv > fe + 6) & (fv > top - 45)   # the voice is clearly louder than the echo
    echo = (fe > fv + 6) & (fe > top - 40)       # only echo is left
    shift = np.median((fp - fr)[fv > top - 10])  # a plain change of volume is not a cut
    d = fp - shift - fr
    print(f'voice kept: middle {np.median(d[talking]):+.1f} dB, quietest 5 % {np.percentile(d[talking], 5):+.1f} dB, '
          f'{100 * np.mean(d[talking] < -3):.1f} % of it more than 3 dB down')
    print(f'echo taken away: {-np.median(d[echo]):.1f} dB where only echo is left')


if __name__ == '__main__':
    if sys.argv[1] == 'make':
        make(sys.argv[2], sys.argv[3], *(float(a) for a in sys.argv[4:6]))
    else:
        check(load(sys.argv[2]), load(sys.argv[3]), load(sys.argv[4]), load(sys.argv[5]) if len(sys.argv) > 5 else None)
