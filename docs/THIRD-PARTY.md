# Third-party parts and licences

Clarus itself is licensed under AGPL-3.0-or-later (see [LICENSE](../LICENSE)). JUCE is used under its
AGPLv3 option. The parts below keep their own licences.

## The credits page

Settings > About links to the credits page, https://clarusmic.com/credit
(`website/credit.html`), which lists the projects below. It is part of the website and
uses its fonts and images. Cloudflare publishes the `website` folder of this repo (see
`website/README.md`).

## Parts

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
