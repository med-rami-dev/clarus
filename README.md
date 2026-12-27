# Clarus

Open-source microphone cleanup for Windows, for any mic (USB mics such as
Fifine included). Pick your mic, and Clarus removes electrical buzz and
hiss, then shapes and levels the sound.

**Status: version 1.0.1, for real-world testing.** It builds and runs on Windows. The sound
processing is tested on recordings; tuning on real mics is still going on.

## What it does

Your mic goes through this chain, in this order. The mic gain comes before it, the output volume and
limiter after it:

| Stage | What it is for |
|---|---|
| Room echo | The echo a bare or empty room adds to the voice. It takes away only what it judges to be echo, gently, so soft words and word endings stay whole. Off by default. **Check my room** sets it in one click: talk for 8 seconds and Clarus measures the room's echo (no AI model, nothing to download) and picks the strength, or leaves it off in a dry room. Amount still sets how strong an echo it expects |
| Denoiser | Hiss, static and electrical buzz. Two stages: a noise-profile filter that learns the noise while you are silent, then a voice model ([RNNoise](https://github.com/xiph/rnnoise)). Both ease off while you speak, so the voice keeps its top end, and close fully between words. Quality: Light uses RNNoise; Strong runs the noise-profile filter first (steady hiss and buzz), then [DeepFilterNet](https://github.com/Rikorose/DeepFilterNet), which also removes keyboard clicks and fan noise, at about 5 times the CPU and about 20 ms more delay. For a clear voice it mixes in the Light result (or, on a mic with no audible noise, the original), so the voice stays natural. Best for streaming or recording |
| High-pass filter | Rumble, desk bumps, pops. Cut-off from 20 to 300 Hz, slope 12 or 24 dB per octave |
| Noise gate | Turns the background down between words. Threshold and Range; it opens in about 2 ms and waits 150 ms before it closes, so word endings stay whole. Off by default |
| Voice changer | Plays the AI voices you add (next row). There are no built-in voices |
| AI voices | RVC voice models you add (.pth, with its .index if it has one), in the Voice changer card. Your words and melody stay yours; the voice changes, in any language. Runs on the graphics card (DirectML: NVIDIA, AMD, Intel) or the CPU through [rvc-native](https://github.com/w-okada/voice-changer) (MIT), no Python. The two shared parts (ContentVec and RMVPE, about 354 MB) download on first use. Key, Delay (Low 0.08 s, Normal 0.12 s, Steady 0.2 s chunks; about 0.26 / 0.34 / 0.5 s in all) and Runs on settings. Clarus ships no voices. A three-step guide (**Set up**) has the own-risk notice, the download and the steps to add a voice from [voice-models.com](https://voice-models.com/), a separate site Clarus has no tie to. Downloading and using voices is at your own risk: you need the rights to the voices you use |
| Equalizer | Ten points on a live graph of your voice, 20 Hz to 20 kHz. Drag one anywhere: left and right for the frequency, up and down for the gain; scroll over it for its width, double-click to put it back. The line under the graph has the exact numbers and the shape (bell, low shelf, high shelf), and says what the point does to your voice. A list of presets, and your own next to them |
| Voice color | A two-way pad: warmer or brighter, more presence or a short echo; radio voice, room, pitch. With the Equalizer on too, the two never boost one sound more than the stronger of them alone, and the graph shows what they do together: a curve over a live, moving wave of your cleaned mic. The line under it says when Voice color is turned down so no sound is boosted twice. Reset turns both off |
| Compressor | Evens out loud and quiet speech (a slider, with Off, Light, Medium and Heavy as quick picks) |
| De-esser | Softens piercing "s" and "sh" sounds |
| Limiter | A ceiling so the output never clips. Ceiling (−12 to 0 dB) and Release (20 to 500 ms) |

On top of the Voice effects page:

- **Voice profiles** (Natural, Clear for games, Podcast, Radio host, Noisy room, and your
  own, saved with **+**) are a menu; one sets the whole chain in one click. Mic gain, Room echo, Output and
  the noise removal quality stay as they are: they belong to your mic, room, mixer and PC.
- **Auto-switch** turns a profile on while a program is open (Discord, OBS, a game) and puts
  your own settings back when it closes, unless you changed something meanwhile.
- **Smart setup** listens to 3 seconds of quiet and 8 seconds of talking, then shows what is
  wrong (clipping, level, background noise, echo). Fix one problem at a time, or apply
  everything: gain, denoiser, room echo, gate, equalizer and compressor.
- **Before / after** (its own button, next to Tools) records 5 seconds and shows both waveforms, untouched and cleaned; you can
  switch while it plays and download either one, or both together as a WAV file or a video.
  The video is made on your PC (packed with mp4-muxer by Vanilagy, MIT), and you see it before
  you save it. Tell your friends you got a new mic, then post both and their reaction with
  **#ClarusMic**. What you do not save stays in memory and is dropped when you close it.
- **Basic / Advanced**: Basic shows only the steps most people need.

Plus a five-track mixer (your mic and four tracks for programs, see below),
a Phone mic page that turns an Android phone or an iPhone into the mic over Wi-Fi or USB, a
live spectrum that shows the raw mic against the cleaned result (the wave
button in the bottom bar hides it), In and Out level meters built into the mic
and output pickers, mute (also from a keyboard shortcut you choose), and recording the
cleaned sound to a WAV file.

The window has a full view and a compact view (a narrow strip to keep beside a
game or a call), and a separate Settings screen (the gear icon) with dark and
light themes, an app colour (orange, blue or red), startup and tray options,
the mute shortcut, recording, the virtual mic name, reset,
and About.

The engine also contains a mains-hum notch filter. It has no control in the
window but can be used from the command line (see below).

## How it is built

- `engine/` is the audio engine, in C++ on [JUCE](https://juce.com), using
  WASAPI on Windows. It is a small program with no window.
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

## Updates

The code lives in `med-rami-dev/clarus`; releases live in a separate repo,
`med-rami-dev/clarus-releases`. The installed Clarus updates itself
and downloads its extras (the graphics card speech helper) from the releases
repo. That name is set in one place, `RELEASES_REPO` in
`app/src-tauri/src/models.rs`; the release workflow reads it from there and
also writes it into the updater address in `tauri.conf.json`. The releases repo
has to be public, because installed copies download from it without signing
in. Every update is signed with your update key, and Clarus
deletes a download whose signature doesn't match, so nobody else can push an
update to your users.

- Clarus looks for a new version 20 seconds after it opens and then every 4
  hours, and downloads it quietly in the background.
- It **never restarts by itself**. When the download is done, an **Update
  ready** button shows in the top bar and in the tray menu. Settings >
  Updates shows the version and what's new, and **Update now** installs it.
  While the mic is live, Update now asks once more first, because the restart
  stops the mic and the sound Clarus moves for a few seconds.
- With **Install when I quit Clarus** on (the default), a downloaded update
  installs when you quit Clarus from the tray, and Clarus doesn't open again on
  its own.
- **Check for updates automatically** can be switched off; **Check for
  updates** in Settings still works.

### Releasing

Once, before your first release:

1. On GitHub, create a **public** repo named `clarus-releases`, ticking
   **Add a README file** (the release tags are made on its `main` branch, so it
   needs one commit).
2. Make a token that can publish there: your profile picture > Settings >
   Developer settings > Personal access tokens > **Fine-grained tokens** >
   Generate new token. Repository access: **Only select repositories** >
   `clarus-releases`. Permissions > Repository permissions > **Contents: Read
   and write**. Pick an expiry and copy the token.
3. Make your update key on your own PC (skip if you already have one):
   `npx tauri signer generate -w %USERPROFILE%\.tauri\clarus.key` (run it in
   `app`). Pick a password. It writes `clarus.key` (private) and `clarus.key.pub`
   (public).
4. In the **code** repo `clarus`, open Settings > Secrets and variables > Actions:
   - secret `RELEASES_TOKEN`: the token from step 2
   - secret `TAURI_SIGNING_PRIVATE_KEY`: the whole text of `clarus.key`
   - secret `TAURI_SIGNING_PRIVATE_KEY_PASSWORD`: its password
   - variable (Variables tab) `TAURI_UPDATER_PUBKEY`: the whole text of `clarus.key.pub`
5. Keep `clarus.key` and its password somewhere safe besides your PC. If you
   lose them, copies already installed can never update again and people have
   to reinstall by hand. Never commit the key or put it in a zip.

When the token expires, make a new one the same way and replace the
`RELEASES_TOKEN` secret; a tag pushed without it stops with a clear message.

Each release:

1. Set the same version in `app/src-tauri/tauri.conf.json`,
   `app/src-tauri/Cargo.toml` and `app/package.json`.
2. Commit, then push a tag with that number:
   `git tag v1.0.0 && git push origin v1.0.0`.
3. The workflow builds and signs the installer in the code repo and
   publishes the release in `clarus-releases` with:
   - `Clarus_<version>_x64-setup.exe`, the installer people download
   - `clarus-feed.json` and the `.sig` file, which installed Clarus reads to update
   - `clarus-ai-vulkan-win-x64.zip`, the graphics card speech helper that
     Clarus downloads when someone turns the graphics card on

An installed Clarus only takes a version higher than its own.

Clarus started again at 1.0.0 twice: after 1.7.33 and after 1.1.1. Copies from
before the last restart (1.7.x, and the first 1.0.0 to 1.1.1) won't update to the
new 1.0.0: uninstall them and install it by hand once. Each restart uses a new
update file name: 1.7.x read `latest.json`, the first 1.0.0 to 1.1.1 read
`clarus-update.json`, and Clarus now reads `clarus-feed.json`. Older releases in
clarus-releases don't have that file, so they can never be offered to a new
install as an "update". When a release has no `clarus-feed.json`, Clarus just
says it's up to date.

Only the release marked "Latest" on GitHub is checked. Publish every Clarus
release with "Set as the latest release" ticked, and any other release (such as
`ai-voices`, the ready AI voices) with it unticked, or update checks find no
`clarus-feed.json` and stop offering updates.

### Releasing from your PC (no GitHub Actions)

If GitHub Actions can't run (for example, the account's billing is locked), build
and sign the release on your own PC instead. You need the update key from step 3
above (`%USERPROFILE%\.tauri\clarus.key` and `clarus.key.pub`); the token and the
repo secrets aren't used.

1. Set the same version in `app/src-tauri/tauri.conf.json`,
   `app/src-tauri/Cargo.toml` and `app/package.json`. It must be higher than the
   version people have installed.
2. In the project folder run
   `powershell -ExecutionPolicy Bypass -File release-local.ps1`.
   It asks for the key's password and a line on what's new, builds the signed
   installer, and puts every file the release needs in `release\v<version>`.
   `tauri.conf.json` is put back afterwards, so git shows no change.
3. If the GitHub CLI (`gh`) is installed and signed in, the script offers to
   publish the release in `clarus-releases` for you. Otherwise open
   `https://github.com/med-rami-dev/clarus-releases/releases/new`, make the tag
   `v<version>`, drag in every file from `release\v<version>`, and press
   **Publish release**.

The first copy built with your key has to be installed by hand once (a copy built
without the key can't check signatures). After that, every release you publish
this way reaches installed copies as an update. You can switch the workflow off
in the code repo (Actions > Build (Windows) > ... > Disable workflow) so pushes
stop starting runs that fail.

A build without the key (a fork, a pull request, or `build-installer.ps1` without
`TAURI_SIGNING_PRIVATE_KEY` set) still works, but cannot update itself.

The Clarus that is running from the source folder (`npm run dev`,
`build-windows.ps1`) does not update itself.

## Running in the background

In Settings:

- **Start with Windows** opens Clarus in the tray when you sign in
  (installed app only). It is on by default for a new install; updates keep
  whatever you chose.
- **Start the mic automatically** begins cleaning as soon as Clarus opens.
- **Keep running in the tray** leaves it working when you close the window;
  quit it from the tray icon.

With all three on, the cleaned mic is simply there after every restart.

## Languages

The window is in 20 languages: English, Arabic, Chinese (Simplified and
Traditional), Dutch, French, German, Hindi, Indonesian, Italian, Japanese, Korean,
Persian, Polish, Portuguese (Brazil), Russian, Spanish, Turkish, Ukrainian and
Vietnamese. It starts in the language of Windows; **Settings > Appearance >
Language** changes it at once. The tray menu and file windows follow. Arabic and
Persian lay the window out from right to left.

The page and its scripts are written in English. `app/renderer/i18n.js` swaps each
text for the one in `app/renderer/i18n/<language>.js`, whose keys are the English
texts (the top of `i18n.js` explains them). Messages from the engine and from Rust
are translated the same way, when they show in the window.

- **A new or changed text**: add it (or change its key) in every language file.
  Until then it shows in English.
- **A new language**: add its name to `LANGS` in `i18n.js` and a file next to the others.
- `node tools/i18n-check.mjs` lists what is missing or does not match.

The website works the same way with `website/js/i18n.js` (a copy of the same file) and
`website/i18n/`.

## Mute shortcut

Settings > Shortcut lets you pick keys that mute and unmute the mic from
anywhere, even while a game or Discord is in front:

1. Click the key field and press the keys, for example Ctrl + Alt + M.
   Esc stops without changing anything.
2. Use Ctrl, Alt or the Windows key with an ordinary key, so the shortcut does
   not get in the way of typing. F1 to F24 and Scroll Lock also work alone.
3. **Clear** removes the shortcut.

While the shortcut is set, Windows gives those keys to Clarus, so other apps
no longer see them. If Windows or another app already uses them, Settings says
so and keeps your previous keys. Pick a combination your games don't use.

When the mic mutes you hear a short falling tone, and a rising one when it
comes back (**Play a sound** turns this off). The tones never go into the
mic. They play where System sound plays in the mixer (or on the Windows output
when System sound is on no track), whether or not Clarus is on a track itself. The tray icon turns grey with a
red slash while the mic is muted, and its menu has a **Mute mic** item too. The shortcut
only works while the mic is running.

## Using the cleaned mic in Discord, OBS or games

Clarus has no virtual microphone of its own yet, so it uses the free
[VB-Cable](https://vb-audio.com/Cable/) driver. The app checks for it and
walks you through it:

1. If VB-Cable is missing, the Clarus installer offers to install it. You can also
   do it later from Settings > Virtual mic, or get it from VB-Audio's page.
   See [VB-CABLE](#vb-cable-the-virtual-mic) below.
2. Click "Use virtual mic", or pick "Clarus virtual mic" as the Output.
3. The first time Clarus sees VB-Cable, it renames its two devices to
   "Clarus Mic" and "Clarus Send" (instead of "CABLE Output" and
   "CABLE Input"). Windows asks for permission once. Only the name changes,
   the same as editing it in the Sound control panel. If you turn the prompt
   down, it does not ask again; Settings > Virtual mic name switches between
   "Clarus Mic" and "Original" at any time. Some apps still add
   "(VB-Audio Virtual Cable)" after the name.
4. In Discord, OBS or your game, choose "Clarus Mic" as the microphone.

Clarus picks the virtual mic as its **Output** by itself, until you choose
another Output (or None) yourself.

To hear yourself, open **Mixer** and switch on **Hear myself** on the Mic strip,
then pick your headset or speakers. Speakers that the mic can hear may cause
an echo, so keep them low.

## Mixer: your mic plus four tracks for programs

Open **Mixer** at the top of the window (next to **Voice effects**). It has
five strips, like a hardware mixer:

- **Mic**: your cleaned voice. Its fader is the Output level, Mute is the same
  as the Mute button, and **Hear myself** plays your voice back to you on the
  output you pick.
- **Game**, **Music**, **Chat** and **Other**: tracks for programs. Click a
  name to rename it. Add programs that are playing sound from the list on each
  strip; a program plays on one track at a time. Click a track's icon to
  give it another one (games, music, chat, video, Discord, Spotify and more).
- **Test**, next to Your output, plays two short notes on that output while Clarus
  is on, so you can tell whether sound comes out there at all. The track also
  warns when that output is muted or at 0 % in Windows, and names any program
  that still plays somewhere else (it picked a device of its own and moves
  after a restart).

The first time you open a tab (Voice effects, Mixer, Phone mic or Live AI), a
short walkthrough points at its main controls in turn. **Skip** ends it, and
the **?** button in the top bar plays the current tab's walkthrough again.

**Playing now**, above the tracks, shows every program that is playing sound and
is on no track of its own. Drag one onto a track, drag it from one track to
another, or drag it back there to take it off (Escape cancels).

A track does nothing until it has a program on it: drag one there, or pick one in the list at the
top of the strip (a program shows there once it is playing sound). An empty
track shows only a place to drop a program and the list. Hover a control for a short explanation.

**System sound**, at the top of each track's list, puts every program that is
not on a track of its own on that track, including programs you start later.
Call and voice chat apps (Discord, Teams, Zoom, Skype, TeamSpeak, Slack and the
like) are left out of it, so if To Clarus Mic is on, friends never hear their own
voices back. Windows' own programs (anything in the Windows folder) are left
out too, so system sounds stay where Windows plays them. You can still put one
of those on a track by name.

Each program track then has:

- **Volume and Mute**: turn the program down from its own volume in Windows
  (the one the Windows Volume mixer shows) and mute it there. At 0 dB, Clarus
  leaves that volume alone. Windows hands Clarus the program's sound after
  that volume, so you and the people who hear it in the Clarus mic get the
  same level.
- **Colours**: each channel has its own colour. The meter beside a fader shows how loud
  the sound is right now: green is fine, yellow (above -12 dB) is loud, red (above
  -3 dB) is too loud. Double-click a fader to put it back to 0 dB.
- **Your output**: moves the program to that output (headset, speakers, ...), the
  same as Output device in Windows Settings > System > Sound > Volume mixer.
  Every track can use a different output. **Same as Windows** leaves the
  program where it is. Most programs switch at once; some games only after a
  restart.
- **To Clarus Mic**: adds the track to the Clarus mic, so people on a call hear it
  with your voice. Off until you switch it on.

### Streamer mode

**Streamer mode**, at the top of the mixer, gives each program track two faders:
**You** (what you hear) and **Stream** (what your viewers hear). **To stream**
puts a track in the stream mix, and **Mute** then mutes it for you only. Your
mic has one level for both. **Stream goes to** picks where the stream mix plays:

- **The Clarus mic**: the least to set up. In OBS, add Audio Input Capture and pick the
  Clarus mic. People on a call hear the same mix, so Clarus warns you when a call
  app such as Discord is on it: your friends would hear themselves.
- **Another output**: one you do not listen on (a second virtual cable, an
  unused HDMI or digital output). In OBS, add Audio Output Capture and pick it. The
  Clarus mic then stays separate, with **To Clarus Mic** as usual, so viewers can
  hear Discord without your friends hearing themselves.

**Hear your stream** plays the stream mix to you, voice included, on the output
you already listen on, so you can set the Stream faders by ear. Until you press
**Stop listening**, programs on a track are turned down for you only, or you would
hear them twice; your viewers and friends on a call hear no difference apart from
a dip of about 0.1 s when you start or stop. Programs on no track play as usual.

Switch off Desktop Audio in OBS, or programs are heard twice.

Windows hands Clarus a program's sound after its Windows volume, which is what
the You fader sets, so the stream mix undoes that volume first (`BoostDelay` and
`TrackMix::beginBlock` in `engine/Source/TrackMix.h`). A program you mute stays
at -80 dB in Windows instead of really muted. A volume change takes about 0.1 s
to arrive, so a big, sudden move of the You fader makes the stream dip for a
moment; it never gets louder.

When you pick **Same as Windows**, take a program off a track, or close
Clarus, the program goes back to the output and volume it had before: Clarus
first moves it to the output Windows uses right now (a running program follows
that at once), then clears its setting so it follows Windows again. Windows
remembers these settings per program even after Clarus has gone, so Clarus also
writes what it changed to `%APPDATA%\Clarus\put-back.json`; if Clarus is
killed or crashes, the next start puts those programs back. A program that was
moved and then closed while Clarus was running keeps that output in Windows, so
the mixer also has **Put every program back** (Windows 11): it sets every track
to Same as Windows and clears the output Windows remembers for every program,
including ones you picked yourself in the Windows Volume mixer. It does the same
as Windows Settings > System > Sound > Volume mixer > **Reset**.

What others hear is your voice exactly as before plus only the tracks you
send. Programs that are on no track, such as the call app itself, are never
included, so nobody hears their own voice back. To Clarus Mic works with no
setup: Windows lets Clarus take a copy of one program's sound (Windows 10 build
20348 or newer, or Windows 11), with no extra driver.

Clarus takes each program's sound together with its child processes. When a
program's helper processes (or a launcher and its game) each play sound,
Clarus takes the sound once, from the top one, so nothing plays twice. The
program's sound arrives on its own device's clock; Clarus follows that clock
by reading up to 0.1% faster or slower, so the sound never skips
(`DriftBuffer` in `engine/Source/AppAudio.h`).

Moving a program to another output uses the interface the Windows 11 volume
mixer itself uses (the same one EarTrumpet and SoundSwitch use); Windows does
not document it, and Clarus looks for the Windows 11 version of it
(`engine/Source/AppRouter.h`). On older Windows, **Your output** instead makes
Clarus play a copy of the track on that output, and the program also keeps
playing where Windows sends it; set its output in the Windows Volume mixer to
stop hearing it twice. Never choose the cable that the Clarus mic uses there.

Programs you used with "App sound" in 1.5.4 and older are moved to the Music
track, with To Clarus Mic on, so nothing changes for your friends.

## Phone mic: use an Android phone or an iPhone as the mic

Open **Phone mic** at the top of the window (next to **Mixer**). Your phone's
microphone then feeds Clarus like any other mic, so the cleanup, the mixer and
the virtual mic all work on it. Android 6 or newer, or iPhone with iOS 16 or
newer, over Wi-Fi or a USB cable.

1. Turn on **Let my phone connect**.
2. **Get the app.** Android: Clarus shows a link such as
   `http://192.168.1.20:47812`. Open it in the phone's browser to download the
   **Clarus Mic** app, or plug the phone in by USB and press **Install on
   phone**. Android asks once to allow installs from the browser.
   iPhone: build the app from `phone-app/ios` with Xcode on a Mac and install
   it on the iPhone (steps in `phone-app/ios/README.md`).
3. **Wi-Fi:** the phone and the PC must be on the same network. In Clarus Mic,
   tap **Scan QR code** and point it at the QR code in Clarus: it fills in the
   PC and the code and connects. The phone's own camera app can scan it too.
   Or pick the PC in the list (or type the address shown) and type the 4-digit
   code. **New code** makes a fresh code and QR code.
4. **USB, Android:** turn on USB debugging on the phone once (Settings > About phone,
   tap Build number 7 times, then Developer options > USB debugging), plug it
   in and tap Allow. Clarus needs `adb.exe` from Google's Platform-Tools; it
   finds it in the usual places, or press **Find adb.exe**.
   **USB, iPhone:** the PC needs Apple's iPhone driver (the Apple Devices app
   from the Microsoft Store, or iTunes) and the free `iproxy` tool from
   libimobiledevice (a Windows build with `iproxy.exe` and `idevice_id.exe`);
   press **Find iproxy.exe** if Clarus doesn't find it. Tap Trust on the iPhone.
   When the phone shows Ready, pick USB cable in Clarus Mic and tap the mic.
   No code is needed over USB, and it has the least delay.
5. Press **Use phone as mic** (or pick "Phone (Clarus Mic app)" as the mic).

Windows asks once whether to let Clarus through the firewall; allow it on
private networks, or Wi-Fi phones can't reach it. The sound goes straight from
the phone to your PC and nowhere else; nothing is sent over the internet.
The QR code holds the PC's address and the code, so keep it to yourself.

How it works: the phone sends raw 48 kHz mono sound over TCP port 47811; UDP
port 47810 is for finding the PC; port 47812 serves the app download while
Let my phone connect is on. The QR code is a link like
`clarusmic://connect?host=192.168.1.20&code=4821&name=DESKTOP`, which both apps
open. Over USB, Clarus runs `adb reverse tcp:47811 tcp:47811` for Android. For
an iPhone, the app listens on port 47813 on the phone, Clarus runs
`iproxy 47813:47813` to reach it over the cable and passes the sound to the
engine. The receiver is in `engine/Source/PhoneMic.h` and the iPhone USB bridge
in `app/src-tauri/src/phone.rs`. The Android app's source (Kotlin) is in `phone-app/android`;
`phone-app/clarus-mic.apk` is the built app that the installer includes. The
iPhone app's source (Swift) is in `phone-app/ios`. The QR code is drawn with
qrcode-generator by Kazuhiko Arase (MIT) and read on Android with ZXing
(Apache 2.0).

## Live AI: translated captions and voice commands

The **Live AI** tab has two features. Both run on the PC, with no account and
nothing sent to the internet; their models download once, the first time you
turn a feature on, with the size shown first and a progress bar.

**Translated captions** listen to All sound (the default: every program except
Clarus and its helpers, through Windows process loopback in exclude mode) or to
one program picked in Listen to, with the same per-program capture the mixer uses.
A picked program is heard with every process it starts (a browser's or Discord's
sound plays in a child process), and it is looked up again every 5 seconds, so a
program that restarts or opens later is heard too. Silero VAD cuts the sound into
phrases, whisper.cpp writes down each phrase and tells which language it is, and
a translator turns it into your language. A see-through box that clicks pass
through shows the line on top of the game, about 1 to 3 seconds after the
speaker stops. "Move the caption box" lets you drag it, then Done saves the place.
"Leave out game voice lines" (on by default) skips what the game itself says, like
"Spike planted", "Last enemy standing" or "Double kill" (a built-in list for Valorant,
Counter-Strike, League of Legends, Dota 2, Overwatch, PUBG, Fortnite, Apex Legends and
Call of Duty, matched loosely so small mishearings still count), so they are neither
captioned nor translated. A teammate's longer sentence with such words in it is kept.
"Also leave out" takes your own lines, and Skip next to a line under Latest lines adds it.
Skipped lines are written to clarus.log. The lists are in `app/src-tauri/src/callouts.rs`.

**Voice commands** listen for "Clarus" on your mic. When it hears it, Clarus
holds your mic so friends don't hear the command, and Vosk listens until you
pause after the command (you may pause up to 2 seconds after "Clarus" before you
say it; 3.5 seconds at most in all). It matches what you said against the command
list, Clarus does it, and beeps in your headphones only (one high beep: done; two
low ones: didn't understand). Then the mic is released. What it heard, and why a
command didn't run, is written to clarus.log ("voice commands").

- The word "Clarus" itself is spoken before anything can react, so friends
  normally hear it. "Hide the word Clarus too" keeps your voice 0.8 seconds
  behind so the word can be cut out as well; it is off by default because of
  that delay.
- "Teach Clarus your voice" records "Clarus" 4 times. Clarus then answers your
  voice only, which cuts false starts from teammates, the game or similar words.
- The commands live in `%APPDATA%\Clarus\commands.json` (Edit commands opens
  it). It has phrases in English, French, Arabic, Chinese, Dutch, German, Hindi,
  Italian, Japanese, Korean, Persian, Polish, Portuguese, Russian, Spanish, Turkish,
  Ukrainian and Vietnamese (Vosk has no Indonesian model). New commands and languages need no
  code. A language whose Vosk model is not built in can be added under
  `languages` with the model's name and size, and Clarus offers to download it.
- "Play [sound]" plays a file from `Documents\Clarus\Sounds` by its file name;
  "take note" records a 10-second voice note to `Documents\Clarus\Notes`;
  "record" records to `Documents\Clarus\Recordings`.

**Models and PC size.** Clarus reads the CPU, RAM and graphics card and suggests
models that fit; any model can still be picked, with a plain warning when it
looks heavy for the PC.

| PC | Speech to text | Translation | Where |
|---|---|---|---|
| Graphics card with 8 GB or more, 16 GB RAM | Whisper Large v3 Turbo | TranslateGemma 4B | graphics card |
| Graphics card with 4 GB or more, 12 GB RAM | Whisper Small | TranslateGemma with 4.5 GB or more, otherwise the light translator | graphics card |
| No such card, 12 GB RAM and 6 cores | Whisper Small | light translator (m2m100) | CPU, or a 2 GB+ card |
| Anything smaller | Whisper Base | light translator (m2m100) | CPU, or a 2 GB+ card |

The graphics card path uses Vulkan, so it works on NVIDIA, AMD and Intel cards.
CPUs without AVX2 get a compatible (slower) build of the speech helper.

**Pieces.** `engine/AiSource` is `clarus_ai.exe` (whisper.cpp, Silero VAD, the
wake word and Vosk, loaded at run time). It gets your mic from the engine over a
local link (`engine/Source/Main.cpp`, `AiLink`), and tells the engine when to
hold and release the mic. `tools/clarus_mt` is the light translator
(CTranslate2). TranslateGemma runs in llama.cpp's `llama-server`, downloaded
straight from llama.cpp's own release (ggml-org/llama.cpp, tag `b9628`, the
Windows Vulkan build, which also runs on the CPU). The file is checked against
its SHA-256 before use (`LLAMA_TAG` and `LLAMA_SHA256` in `models.rs`; the hash
is the one winget lists for `ggml.llamacpp` b9628). Clarus starts it with `--no-jinja --chat-template gemma`
and writes TranslateGemma's prompt itself (`/completion`): the model's own chat template
is too strict for llama-server and makes it quit on load. If it still ends before it is
ready, captions go on in the spoken words and it isn't started again until captions are
turned off and on. `app/src-tauri/src/ai.rs` and `models.rs` do the downloads, the PC
check, the translation and the caption window (`app/renderer/overlay.*`).

**Speech on the graphics card.** `clarus_ai_vulkan.exe` is Clarus's own program
(whisper.cpp with Vulkan inside the helper), so no other project publishes it;
whisper.cpp's own Windows downloads have no Vulkan build. Clarus gets it in one
of three ways, in this order:
1. Built on your PC: `build-installer.ps1`, `build-windows.ps1` and
   `release-local.ps1` build it and put it in the installer when the Vulkan SDK
   is installed (the helper is built in `C:\cav`, because its folders are too deep
   for Windows inside a Desktop folder). They look for it in the registry and in `C:\VulkanSDK` too (a
   window opened before the install doesn't see it otherwise), and when it's
   missing they offer to install it with winget (`KhronosGroup.VulkanSDK`). The
   end of the build says whether the helper is included. `release-local.ps1`
   also puts `clarus-ai-vulkan-win-x64.zip` in the release, so copies installed
   from GitHub can download it.
2. Downloaded from Clarus's GitHub release for this version (or the newest
   release): the release workflow builds `clarus-ai-vulkan-win-x64.zip` and
   attaches it.
3. Neither: speech runs on the CPU and the Live AI page says so. TranslateGemma
   still uses the graphics card.

## VB-CABLE (the virtual mic)

Clarus's virtual mic is VB-Audio's VB-CABLE, a donationware (www.vb-cable.com).
VB-Audio allows the regular VB-CABLE package to ship "as is" with an app, free or
sold, and to be installed silently, as long as people can see it's VB-Audio's
donationware (https://vb-audio.com/Services/licensing.htm). Only the regular
VB-CABLE may be bundled, never VB-CABLE A+B or C+D. Where the end users can't see
VB-CABLE or donate (for example a company rolling Clarus out to its staff), VB-Audio
asks the distributor to buy VB-CABLE licences from its webshop.

- `build-installer.ps1` runs `tools/vbcable.ps1`, which downloads
  `VBCABLE_Driver_Pack46.zip` from VB-Audio's server, checks that the setup programs
  carry a valid Windows signature, records the zip's SHA-256 in
  `tools/vbcable-pack.sha256` the first time (and refuses a different zip after
  that), and puts the files, unchanged, in `app/src-tauri/vbcable`. If any of that
  fails, the installer is built without VB-CABLE.
- The installer (`app/src-tauri/windows/hooks.nsh`) checks for the VB-CABLE driver
  and, when it's missing, shows VB-Audio's credit and asks whether to install it.
  VB-Audio's setup then runs as it is (`-i -h`), with Windows' permission prompt.
  Silent runs (updates) never install it. Uninstalling Clarus leaves VB-CABLE.
  It counts VB-CABLE as installed once Windows lists a recording device whose
  driver is "VB-Audio Virtual Cable" (it waits up to 20 seconds for it), and writes
  what VB-Audio's setup returned to `%LOCALAPPDATA%\Clarus\logs\vbcable-install.log`.
- Inside Clarus the virtual mic is called "Clarus Mic"; Windows keeps calling it
  CABLE Output. Settings > Virtual mic shows the credit, an Install VB-CABLE button
  (VB-Audio's setup from the installer) and a Get VB-CABLE button (VB-Audio's page).

**When something goes wrong.** Clarus writes a log to
`%LOCALAPPDATA%\Clarus\logs\clarus.log` (Settings > Reset > Open log folder):
when the audio engine and the AI helpers start and stop, their exit codes and
errors. If the audio engine crashes or stops answering for 20 seconds, Clarus
ends it and starts a new one (up to 3 times a minute) and turns the mic back on.

## Tuning tips

- **If the voice sounds dull or "underwater":** lower the Denoiser. Low settings
  keep the voice natural and still silence the gaps between words; high
  settings clean harder under the voice at the cost of some top end.
- **Denoiser:** start at 50 %. Stay silent for a second after pressing Start so
  it can learn the noise. It adds about 30 ms of delay. The voice model needs
  the mic to run at 48 kHz; at other sample rates only the noise-profile stage
  runs.
- **A "zzz" buzz on a USB mic or headset** is usually electrical noise riding on
  the USB power. The Denoiser handles it. Fixing it at the source works better
  still: a rear USB 2.0 port, a powered USB hub or a USB isolator, and the mic
  gain no higher than needed.
- **In an empty or bare room** (hard walls, little furniture) your voice
  bounces back and sounds far away. Press **Check my room** on the Room echo
  card and talk normally for 8 seconds: Clarus measures the echo and sets Room
  echo for you (check again if you move the mic or change rooms). You can still
  move the slider afterwards. It adds about 10 ms of delay
  while it is on. Soft things in the room
  (a rug, curtains, a sofa) still help more than any filter.
- Double-click a slider to put it back to its default.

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

## Roadmap

- Our own virtual microphone driver (based on Microsoft's SysVAD sample)
- Several mics at once
- Hum tracking that follows small changes in mains frequency
- macOS support

## License

Settings > About links to the credits page, https://clarusmic.com/credit
(`website/credit.html`), which lists the projects below. It is part of the website and
uses its fonts and images, so copy the whole `website` folder into `docs` in the public
`clarus-releases` repo whenever it changes; Cloudflare publishes it from there (see
`website/README.md`).

RNNoise is bundled in `engine/thirdparty/rnnoise` under its BSD licence.

DeepFilterNet (libDF 0.5.6 and the DeepFilterNet3 model, by Hendrik Schröter) is
bundled in `engine/thirdparty/deepfilternet` under the MIT licence or the Apache
License 2.0, at your choice. Clarus changed one thing in it so quiet sounds are
still cleaned; `engine/thirdparty/deepfilternet/CLARUS-NOTES.txt` says what and
how to rebuild `clarus_df.dll`. The credits page names both.

AI voices: rvc-native (from w-okada/voice-changer, MIT) is bundled in
`engine/thirdparty/rvc-native` and built into `clarus_rvc.dll` with MinGW
(`build-dll.sh`; see `CLARUS-NOTES.txt` there). The two shared models download
on first use: ContentVec (`hubert_base.pt`, MIT) and RMVPE (`rmvpe.pt`,
Apache-2.0), both from the RVC project. Voice models are the user's own.

The Live AI models and programs, all downloaded on first use except the wake
word and whisper.cpp, which are built in:

- whisper.cpp and the Whisper models (OpenAI): MIT
- Silero VAD: MIT
- TranslateGemma 4B (Google): Gemma Terms of Use and the Gemma Prohibited Use
  Policy, which allow commercial use; the credits page links both.
  The GGUF file comes from the 42ailab/TranslateGemma-4B-GGUF repository.
- m2m100 418M (Meta): MIT; CTranslate2: MIT; llama.cpp: MIT
- Vosk and its small models: Apache License 2.0
- The wake word: openWakeWord's feature code (Apache 2.0) and Google's speech
  embedding model (Apache 2.0), with Clarus's own "Clarus" model. openWakeWord's
  ready-made models are under a non-commercial licence, so none are included.

The Inter typeface, and Rubik for Arabic and Persian, are bundled in
`app/renderer/fonts` under the SIL Open Font License.

The interface icons are [Uicons by Flaticon](https://www.flaticon.com/uicons)
(Regular Rounded, Solid Rounded and Brands), used under the free Flaticon License, which asks
for this credit; it is on the credits page. They are bundled as path
data in `app/renderer/icons.js` so the app works offline;
`tools/extract_uicons.py` makes that file from the `@flaticon/flaticon-uicons`
npm package.

The Clarus Mic app uses Material Design icons by Google under the Apache
License 2.0.

The Clarus logo is a hand-drawn microphone with sound lines above it.
`tools/make_logo.py` draws it and writes the app and installer icon
(`app/src-tauri/icons/icon.ico`), the window and tray icons for each app colour
(`app/assets/`) and the SVG in Settings > About (`app/renderer/logo.js`).
Small sizes use a bolder version with fewer sound lines so they stay readable.

## Credits

Crafted by Mohamed Rami.
[Instagram](https://www.instagram.com/med.rami.dev/) ·
[GitHub](https://github.com/med-rami-dev)

Clarus is licensed under AGPL-3.0-or-later; see [LICENSE](LICENSE). JUCE is used
under its AGPLv3 option. The bundled third-party parts keep their own licences,
listed under [License](#license).
