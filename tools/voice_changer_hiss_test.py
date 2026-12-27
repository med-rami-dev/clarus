"""Measures how much hiss ("ssss") each voice changer voice adds.

    python tools/voice_changer_hiss_test.py <clarus_engine> <voice recording.wav>

Runs the recording through the engine with each voice, then compares the top of
the spectrum (7 to 14 kHz) on vowels, and the top (4 to 12 kHz) in the pauses,
with the voice changer off. A voice that adds hiss shows several dB more than "off".
Use a real recording with some room noise in it; needs numpy, scipy and soundfile.
"""
import os, subprocess, sys, tempfile
import numpy as np, soundfile as sf
from scipy.signal import butter, sosfilt

VOICES = [('off', None), ('Woman', 14), ('Goth Mommy', 15), ('Man', 10), ('Girl', 8), ('Boy', 9),
          ('Grandma', 12), ('Grandpa', 11), ('Robot', 0), ('Monster', 1), ('Chipmunk', 2),
          ('Alien', 3), ('Ghost', 13), ('Phone', 4), ('Walkie', 5), ('Megaphone', 6), ('Cave', 7)]
F = 960  # 20 ms frames at 48 kHz

def band(x, sr, lo, hi):
    y = sosfilt(butter(4, [lo / (sr / 2), hi / (sr / 2)], 'band', output='sos'), x)
    n = len(y) // F
    return np.sqrt(np.mean(y[:n * F].reshape(n, F) ** 2, 1) + 1e-20)

def db(v):
    return 20 * np.log10(np.mean(v) + 1e-12)

def main():
    engine, wav = sys.argv[1], sys.argv[2]
    x, sr = sf.read(wav)
    if x.ndim > 1: x = x.mean(1)
    body, top = band(x, sr, 100, 1500), band(x, sr, 4000, 12000)
    whole = np.sqrt(np.mean(x[:len(x) // F * F].reshape(-1, F) ** 2, 1) + 1e-20)
    vowel = (body > 0.25 * body.max()) & (top < 0.1 * body)
    pause = whole < 1.5 * np.percentile(whole, 10)   # the quiet between words
    print(f'{"voice":12} {"hiss on vowels":>15} {"hiss in pauses":>15}')
    with tempfile.TemporaryDirectory() as d:
        for name, effect in VOICES:
            out = os.path.join(d, 'out.wav')
            args = [engine, '--process', wav, out, 'denoise.enabled=true', 'deess.enabled=true']
            args += ['changer.enabled=false'] if effect is None else ['changer.enabled=true', f'changer.effect={effect}', 'changer.amount=0.6']
            subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            y, _ = sf.read(out)
            ye = np.sqrt(np.mean(y[:len(y) // F * F].reshape(-1, F) ** 2, 1) + 1e-20)
            hi, top_y = band(y, sr, 7000, 14000), band(y, sr, 4000, 12000)
            m = min(len(hi), len(vowel))
            # the engine's own delay is a few frames at most; it barely moves 20 ms averages
            print(f'{name:12} {db(hi[:m][vowel[:m]]) - db(ye[:m][vowel[:m]]):12.1f} dB {db(top_y[:m][pause[:m]]):12.1f} dB')

if __name__ == '__main__':
    main()
