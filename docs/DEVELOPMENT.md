# Developing Clarus

How Clarus is put together, how to build it and how to test the sound processing. To publish a version, see [Releasing](RELEASING.md).

## How it is built

- `engine/` is the audio engine, in C++ on [JUCE](https://juce.com), using
  WASAPI on Windows and PipeWire or PulseAudio on Linux. It is a small program with no window.
- `app/` is the interface: HTML and JavaScript in `app/renderer`, shown in a
  [Tauri](https://tauri.app) window. The Rust side in `app/src-tauri` starts the
  engine and talks to it with one JSON message per line (commands in, events
  out), and runs the tray, Start with Windows, the quick mute shortcut, the
  phone USB links and the updater. On Windows the window uses Microsoft Edge
  WebView2, which Windows 10 and 11 already have; the installer fetches it on the
  rare PC that doesn't.

All the processing code is in `engine/Source/DspChain.h`; the profiles, Smart setup and
the other tools of the Voice effects page are in `app/renderer/profiles.js`; the mixer is in
`engine/Source/TrackMix.h`, `engine/Source/AppAudio.h` and `engine/Source/AppRouter.h`;
the phone mic receiver is in `engine/Source/PhoneMic.h`, the Android app
is in `phone-app/android` and the iPhone app in `phone-app/ios`.

## Build on Windows

Install once:

1. Visual Studio 2022 Build Tools, with "Desktop development with C++"
2. CMake
3. Git
4. Node.js 20 or newer
5. Rust, from [rustup.rs](https://rustup.rs) (the default "stable-msvc" choice)

**To make the installer** (this is what you give to other people), run in the
project folder:

```powershell
powershell -ExecutionPolicy Bypass -File build-installer.ps1
```

It produces `Clarus_<version>_x64-setup.exe` in
`app\src-tauri\target\release\bundle\nsis`. Running that installs
Clarus like any other program, with a Start menu shortcut. The installer is
not code-signed, so Windows SmartScreen shows a warning the first time; choose
"More info", then "Run anyway".

**To run it straight from the source** while developing:

```powershell
powershell -ExecutionPolicy Bypass -File build-windows.ps1
```

This builds the app without an installer in `app\src-tauri\target\release` and
starts `clarus.exe` from there. Close Clarus before you run it again, or
Windows won't let it replace the program. Task Manager shows Clarus as
`clarus.exe`, its engine as `clarus_engine.exe`, and the window's WebView2
helpers as `msedgewebview2.exe` under Clarus. `npm run dev` in `app` runs a
quick development build of the same app.

The first build downloads JUCE and the Rust crates and takes a few minutes. If you push the
project to GitHub, the included workflow builds the installer for you on every
push (Actions tab, "Build (Windows)").

## Build on Linux

Clarus needs PipeWire (with `pipewire-pulse`) or PulseAudio, which every current desktop
has. On Ubuntu 22.04 or newer, or Debian 12 or newer, install once:

```
sudo apt install build-essential cmake git pkg-config libpulse-dev libasound2-dev libfreetype6-dev \
  libwebkit2gtk-4.1-dev libayatana-appindicator3-dev librsvg2-dev libxdo-dev libssl-dev patchelf gstreamer1.0-plugins-base gstreamer1.0-plugins-good
```

plus Node.js 20 or newer and Rust from [rustup.rs](https://rustup.rs). Then, in the project folder:

```
sh build-linux.sh
```

It makes a `.deb` and an `.AppImage` under `app/src-tauri/target/release/bundle`. The
"Build (Linux)" workflow does the same on Ubuntu 22.04.

There is no driver to install: the engine asks the sound server for two devices, "Clarus Send"
(where Clarus sends the voice) and "Clarus Mic" (the mic games and Discord pick). They stay until
you sign out. See `engine/Source/PulseAudio.h`.

What is different from Windows:

- Program volumes, moving programs to another output and translated captions are not available yet.
- AI voices run on the CPU only.
- Clarus does not update itself: download the new version from the releases page.
- Start at sign-in is off until you turn it on in Settings.
- The mute shortcut works on X11. On Wayland, most desktops don't let a program see keys pressed in other windows.
- GNOME shows tray icons only with the AppIndicator extension (Ubuntu has it). Without it, open Clarus again to get its window back.

`tools/linux_audio_test.py` checks the sound path end to end with a pretend mic. It uses your running
sound server and changes the default mic while it runs:

```
python3 tools/linux_audio_test.py app/engine-bin/clarus_engine
```

## Test the processing without a microphone

```
clarus_engine --process noisy.wav cleaned.wav
clarus_engine --process noisy.wav cleaned.wav denoise.amount=0.8 hum.enabled=true hum.harmonics=6
```

`tools/make_test_signal.py` makes a test recording with hum and hiss and
measures how much the engine removed. `tools/room_echo_test.py` puts a dry voice
recording in a simulated empty room, then checks that Room echo keeps the voice
whole and measures how much echo it takes out:

```
python tools/room_echo_test.py make dry.wav room.wav
clarus_engine --process room.wav off.wav
clarus_engine --process room.wav cleaned.wav dereverb.enabled=true dereverb.amount=0.5
python tools/room_echo_test.py check voice.wav room.wav cleaned.wav off.wav
clarus_engine --roomcheck room.wav    # what Check my room would pick for this recording
```

`tools/voice_changer_hiss_test.py` runs a recording through every built-in voice still
in the engine (the app no longer offers them) and shows how much hiss each one adds on vowels and in pauses,
next to the voice changer off:

```
python tools/voice_changer_hiss_test.py clarus_engine noisy.wav
```
