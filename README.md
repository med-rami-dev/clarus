<div align="center">

<a href="https://clarusmic.com"><img src="website/img/icon.png" width="112" alt="Clarus icon"></a>

# Your mic, clean and clear.

Welcome to **Clarus**, the free Windows app that removes hiss, buzz and room echo from any microphone.<br>
Sound good in Discord, OBS and your games.

<a href="https://clarusmic.com/"><img src="docs/img/button-website.svg" height="52" alt="Visit clarusmic.com"></a>
&nbsp;
<a href="https://clarusmic.com/#difference"><img src="docs/img/button-listen.svg" height="52" alt="Hear the difference"></a>

Free and open source · Light, built with Rust and Tauri · No account · Windows 10 or 11, 64-bit

[![Latest version](https://img.shields.io/github/v/release/med-rami-dev/clarus?label=version&color=f7782f)](https://github.com/med-rami-dev/clarus/releases/latest)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-blue)](LICENSE)

<a href="https://clarusmic.com"><img src="docs/img/voice-effects.gif" width="820" alt="Picking a voice profile and moving points on the equalizer in Clarus"></a>

**[See everything Clarus can do →](https://clarusmic.com/#features)**

<br>

## Hear it before you install it

These are real recordings, one with Clarus off and one with Clarus on. Press play on the website and listen for yourself.

<a href="https://clarusmic.com/#difference"><img src="docs/img/before-after.gif" width="820" alt="Sound levels of two recordings: with Clarus off there is noise between the words, with Clarus on the pauses are quiet"></a>

**[Listen on clarusmic.com →](https://clarusmic.com/#difference)**

<br>

## Set up in one short test

Stay quiet for 3 seconds, talk for 8, and **Smart setup** shows what is wrong and fixes it.

<a href="https://clarusmic.com/#smart-setup"><img src="docs/img/smart-setup.gif" width="820" alt="Smart setup listening to a mic, finding a low level, noise and echo, and applying the right settings"></a>

**[See how Smart setup works →](https://clarusmic.com/#smart-setup)**

<br>

## Your game, music and chat, in balance

Five tracks, with separate levels for you and your stream.

<a href="https://clarusmic.com/#mixer"><img src="docs/img/mixer.gif" width="820" alt="Turning the music down, sharing it and muting another track in the mixer"></a>

**[Explore the mixer →](https://clarusmic.com/#mixer)**

<br>

## Understand every teammate

Live translated captions on top of your game.

<a href="https://clarusmic.com/#ai"><img src="docs/img/captions.gif" width="820" alt="Illustration: translated captions showing on top of a game"></a>

**[See live captions →](https://clarusmic.com/#ai)**

<br>

## Say it, and Clarus does it

Say **“Clarus”**, then a command, and keep your hands on the game.<br>
“Clarus, mute” · “Clarus, music down” · “Clarus, share music” · “Clarus, start recording”

<a href="https://clarusmic.com/#ai"><img src="docs/img/voice-commands.gif" width="820" alt="Illustration: spoken commands turning the music down, sharing it and muting the mic in Clarus"></a>

Your friends don't hear the command, and you can add your own.

**[See voice commands →](https://clarusmic.com/#ai)**

<br>

## Light on your PC

Clarus is built with **Rust** and **Tauri**, so it stays light and leaves more of your PC for your game.<br>
The AI features, which need more power, are off until you turn them on.

**[See why it is light →](https://clarusmic.com/#why)**

<br>

## And there is more

| Feature | What it does |
|---|---|
| **[Phone mic](https://clarusmic.com/#phone)** | Use your Android phone as a microphone, over Wi-Fi or a USB cable. The iPhone app has to be [built with Xcode](phone-app/ios/README.md) for now |
| **[Voice changer](https://clarusmic.com/#features)** | Use AI voices you add yourself |
| **[Private](https://clarusmic.com/#why)** | Your voice is processed on your own PC and is never sent to a server |
| **20 languages** | The Clarus window speaks yours |

**Want to see everything?** Visit the website for all the features, pictures and sound examples.

<a href="https://clarusmic.com/#features"><img src="docs/img/button-features.svg" height="52" alt="See all features on clarusmic.com"></a>

<br>

## Ready to sound better?

<a href="https://clarusmic.com/#download"><img src="docs/img/button-download.svg" height="52" alt="Download for Windows"></a>

Run the installer, accept the free **VB-CABLE** driver when it is offered,<br>
then choose **Clarus Mic** as the microphone in Discord, OBS or your game.

<sub>The installer isn't code-signed yet, so Windows may show a warning: choose <b>More info</b>, then <b>Run anyway</b>.</sub>

[Questions and answers](https://clarusmic.com/#faq) · [User guide](docs/GUIDE.md) · [Tuning tips](docs/GUIDE.md#tuning-tips) · [Report a bug](https://github.com/med-rami-dev/clarus/issues)

<a href="https://www.instagram.com/med.rami.dev/"><img src="docs/img/instagram.svg" width="26" height="26" alt="Instagram"></a>
&nbsp;&nbsp;
<a href="https://github.com/med-rami-dev"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/img/github-dark.svg"><img src="docs/img/github.svg" width="26" height="26" alt="GitHub"></picture></a>

</div>

---

<details>
<summary><b>For developers</b>: how it is built, documents and roadmap</summary>

<br>

The audio engine is C++ on [JUCE](https://juce.com). The app is HTML and JavaScript in a
[Tauri](https://tauri.app) (Rust) window.

| Document | What is in it |
|---|---|
| [Development](docs/DEVELOPMENT.md) | How Clarus is built, how to build it on Windows, and how to test the sound processing |
| [Releasing](docs/RELEASING.md) | How updates work and how to publish a new version |
| [Android app](phone-app/android/README.md) and [iPhone app](phone-app/ios/README.md) | The Clarus Mic phone apps |
| [Website](website/README.md) | The files behind clarusmic.com |

**Roadmap**

- Our own virtual microphone driver (based on Microsoft's SysVAD sample)
- Several mics at once
- Hum tracking that follows small changes in mains frequency
- macOS support

</details>

Clarus is licensed under [AGPL-3.0-or-later](LICENSE). It is built with the work of many other projects:
see [third-party parts and licences](docs/THIRD-PARTY.md) or the [credits page](https://clarusmic.com/credit).

Crafted by Mohamed Rami.
