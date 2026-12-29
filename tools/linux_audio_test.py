"""Tests Clarus's Linux sound against a running PipeWire or PulseAudio.

    python3 tools/linux_audio_test.py path/to/clarus_engine

Needs pactl, parec and pacat (pulseaudio-utils) and numpy. It makes a pretend mic that
plays a tone, sends it through the engine, records "Clarus Mic" the way Discord would,
and checks the tone arrives whole. It also checks the default mic, Hear myself and an
unplugged mic. With --restart CMD it runs CMD to restart the sound server too.
"""
import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time

import numpy as np

RATE = 48000
TONE = 440.0
failures = []


def check(name, ok, detail=''):
    print(f"{'ok  ' if ok else 'FAIL'} {name}{'  ' + str(detail) if detail != '' else ''}", flush=True)
    if not ok:
        failures.append(name)


def pactl(*args):
    return subprocess.run(['pactl', *args], capture_output=True, text=True, timeout=10).stdout.strip()


def default_source(what='Source'):
    return next((l.split(':', 1)[1].strip() for l in pactl('info').splitlines() if l.startswith('Default ' + what)), '')


class Engine:
    def __init__(self, path):
        self.p = subprocess.Popen([path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.events = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.p.stdout:
            self.events.put(json.loads(line))

    def send(self, **command):
        self.p.stdin.write(json.dumps(command) + '\n')
        self.p.stdin.flush()

    def wait(self, *names, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            try:
                e = self.events.get(timeout=max(0.01, end - time.time()))
            except queue.Empty:
                break
            if e['event'] in names:
                return e
            if e['event'] in ('error', 'log'):
                print('     engine:', e['message'], flush=True)
        return None

    def quit(self):
        self.p.stdin.close()
        return self.p.wait(timeout=10)


class PretendMic:
    """An output whose monitor is offered as a mic, with a steady tone playing into it."""

    def __init__(self):
        self.sink = pactl('load-module', 'module-null-sink', 'sink_name=test_mic_feed', 'rate=48000',
                          "sink_properties=device.description=TestFeed")
        self.mic = pactl('load-module', 'module-remap-source', 'master=test_mic_feed.monitor', 'source_name=test_mic',
                         "source_properties=device.description=TestMic")
        t = np.arange(RATE * 120) / RATE
        self.file = tempfile.NamedTemporaryFile(suffix='.raw')
        (0.25 * np.sin(2 * np.pi * TONE * t)).astype('<f4').tofile(self.file.name)
        self.play = subprocess.Popen(['pacat', '--playback', '-d', 'test_mic_feed', '--format=float32le', '--rate=48000',
                                      '--channels=1', '--latency-msec=60', self.file.name])

    def unplug(self):
        pactl('unload-module', self.mic)

    def close(self):
        self.play.kill()
        pactl('unload-module', self.mic)
        pactl('unload-module', self.sink)


def record(source, seconds):
    p = subprocess.Popen(['parec', '-d', source, '--format=float32le', '--rate=48000', '--channels=1', '--latency-msec=40'],
                         stdout=subprocess.PIPE)
    data = b''
    want = int(seconds * RATE) * 4
    threading.Timer(seconds + 8, p.kill).start()
    while len(data) < want:
        chunk = p.stdout.read(min(65536, want - len(data)))
        if not chunk:
            break
        data += chunk
    p.kill()
    return np.frombuffer(data[:len(data) // 4 * 4], dtype='<f4')


def tone_report(x):
    """Level of the tone, and how many 10 ms pieces are not a clean tone (gaps, clicks)."""
    x = x[RATE // 2:]   # the recorder's own start
    size = 480
    n = len(x) // size
    if n < 10:
        return 0.0, n, n
    t = np.arange(size) / RATE
    basis = np.stack([np.sin(2 * np.pi * TONE * t), np.cos(2 * np.pi * TONE * t)], 1)
    parts = x[:n * size].reshape(n, size)
    fit = np.linalg.lstsq(basis, parts.T, rcond=None)[0]
    left = np.sqrt(np.mean((parts.T - basis @ fit) ** 2, 0))
    level = np.hypot(*fit)
    typical = float(np.median(level))
    bad = int(np.sum((left > 0.05 * max(typical, 1e-3)) | (np.abs(level - typical) > 0.1 * max(typical, 1e-3))))
    return typical, bad, n


def main():
    engine_path = os.path.abspath(sys.argv[1])
    restart = sys.argv[sys.argv.index('--restart') + 1] if '--restart' in sys.argv else None
    seconds = float(os.environ.get('SECONDS_TO_RECORD', '10'))
    print(next((l for l in pactl('info').splitlines() if l.startswith('Server Name')), 'no server'))

    mic = PretendMic()
    pactl('set-default-source', 'test_mic')
    e = Engine(engine_path)
    check('engine starts', e.wait('ready') is not None)
    e.send(cmd='listDevices')
    d = e.wait('devices') or {}
    check('lists the mic', 'TestMic' in d.get('inputs', []), d.get('inputs'))
    check('makes the virtual mic', 'Clarus Mic' in d.get('inputs', []) and 'Clarus Send' in d.get('outputs', []), d.get('outputs'))
    check('no monitors among the mics', not any('Monitor' in n for n in d.get('inputs', [])))
    check('default devices left alone', default_source() == 'test_mic', default_source())
    check('the default mic is first', d.get('inputs', [''])[0] == 'TestMic', d.get('inputs'))
    check('the server does not play sound into the mic', default_source('Sink') != 'clarus_send', default_source('Sink'))
    check('default output is not the virtual mic', d.get('defaultOutput') != 'Clarus Send', d.get('defaultOutput'))

    # The effects would treat a steady tone as noise: only the path is tested here
    for name in ('denoise', 'hum', 'gate', 'comp', 'deess', 'limiter', 'eq', 'lowcut', 'dereverb', 'color', 'changer'):
        e.send(cmd='set', param=name + '.enabled', value=False)
    e.send(cmd='open', input='TestMic', output='Clarus Send')
    s = e.wait('started') or {}
    check('opens at 48 kHz', s.get('sampleRate') == 48000, f"{s.get('bufferSize')} samples, {s.get('latencyMs')} ms")
    e.send(cmd='mic.default', on=True)
    check('becomes the default mic', (e.wait('defaultMic') or {}).get('ok') is True and default_source() == 'clarus_mic', default_source())

    time.sleep(1)
    level, bad, n = tone_report(record('clarus_mic', seconds))
    check('the voice reaches Clarus Mic', level > 0.05, f'level {level:.3f}')
    check('without gaps or clicks', n > 0 and bad <= n * 0.005, f'{bad} of {n} pieces of 10 ms')

    e.send(cmd='monitor', outputs=[{'name': 'NoSuchOutput', 'gain': 0}])
    extra = pactl('load-module', 'module-null-sink', 'sink_name=test_phones', 'sink_properties=device.description=TestPhones')
    time.sleep(0.5)
    e.send(cmd='monitor', outputs=[{'name': 'TestPhones', 'gain': 0}])
    time.sleep(1)
    level, bad, n = tone_report(record('test_phones.monitor', 4))
    check('Hear myself plays', level > 0.05 and bad <= n * 0.01, f'level {level:.3f}, {bad} of {n} pieces')
    e.send(cmd='monitor', outputs=[])

    if restart:
        subprocess.run(restart, shell=True, timeout=30)
        time.sleep(1)
        check('the virtual mic comes back after a sound server restart',
              any('clarus_mic' in pactl('list', 'short', 'sources') or time.sleep(0.5) for _ in range(20)))
        mic.play.kill()
        while e.wait('started', timeout=0.1):
            pass
        mic = PretendMic()   # only now: real mics also come back a moment after the server
        extra = ''
        check('opens again by itself', e.wait('started') is not None)
        time.sleep(1)
        level, bad, n = tone_report(record('clarus_mic', 4))
        check('and the voice is back', level > 0.05 and bad <= n * 0.01, f'level {level:.3f}, {bad} of {n} pieces')

    e.send(cmd='close')
    e.wait('stopped')
    pactl('set-default-source', 'test_mic')
    e.send(cmd='open', input='TestMic', output='Clarus Send')
    check('opens again', e.wait('started') is not None)
    e.send(cmd='mic.default', on=True)
    e.wait('defaultMic')
    e.send(cmd='mic.default', on=False)
    e.wait('defaultMic')
    check('puts the old default mic back', default_source() == 'test_mic', default_source())
    e.send(cmd='mic.default', on=True)
    e.wait('defaultMic')

    other = pactl('load-module', 'module-null-sink', 'sink_name=test_other_feed')
    pactl('load-module', 'module-remap-source', 'master=test_other_feed.monitor', 'source_name=test_other')
    mic.unplug()
    time.sleep(1)
    e.send(cmd='ping')
    check('survives an unplugged mic', e.wait('pong') is not None)
    check('quits cleanly', e.quit() == 0)
    check('default mic is a real one after quitting', default_source() == 'test_other', default_source())
    # Signing out stops the engine with a signal instead
    pactl('set-default-source', 'test_other')
    e = Engine(engine_path)
    e.wait('ready')
    e.send(cmd='mic.default', on=True)
    e.wait('defaultMic')
    e.p.terminate()
    check('puts the default mic back at sign-out too', e.p.wait(timeout=10) == 0 and default_source() == 'test_other', default_source())

    mic.close()
    pactl('unload-module', other)
    if extra:
        pactl('unload-module', extra)
    print('All good' if not failures else f'{len(failures)} failed')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
