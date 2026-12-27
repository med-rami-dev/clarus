# Clarus Mic (Android)

The phone side of Clarus's Phone mic page. It records the phone's mic at
48 kHz mono and sends it to Clarus on the PC, over Wi-Fi or a USB cable.
Android 6 (API 23) or newer. Written in Kotlin. Beyond the Android framework
and the Kotlin standard library it uses only ZXing core (Apache 2.0) to read
the QR code that Clarus shows.

Crafted by Mohamed Rami.

## Build

The app targets Android 16 (API 36), which Google Play asks for from
August 31, 2026, and still runs on Android 6 and up.

**Android Studio:** open this folder (`phone-app/android`) and run the `app`
configuration. Gradle 8.11.1, the Android Gradle Plugin 8.10.1 and Kotlin 2.1.21
are set in the project; Android Studio downloads them, together with the
Android 16 SDK (Tools > SDK Manager > Android 16, API 36) if it is missing.
Release builds turn on shrinking, which keeps the app small. The Gradle wrapper
jar is not included, so let Android Studio create it (or run
`gradle wrapper` once).

**Without Gradle:** `build-apk.sh` builds a signed APK and an unsigned app
bundle with the SDK tools, the Kotlin compiler (`kotlinc`) and ProGuard, which
drops the parts of the Kotlin library and ZXing the app doesn't use. ZXing's
`core-3.5.3.jar` is on Maven Central (`com.google.zxing:core`). ProGuard needs
`proguard-core` in the same folder as `proguard-base`. Point it at the tools
with environment variables:

```sh
ANDROID_JAR=$ANDROID_HOME/platforms/android-36/android.jar \
KOTLIN_STDLIB=/path/to/kotlin-stdlib-2.0.21.jar \
ZXING=/path/to/core-3.5.3.jar \
PROGUARD=/path/to/proguard-base-7.6.1.jar \
KOTLINC=/path/to/kotlinc/bin/kotlinc \
AAPT2=$ANDROID_HOME/build-tools/36.0.0/aapt2 \
DX=$ANDROID_HOME/build-tools/36.0.0/d8 \
ZIPALIGN=$ANDROID_HOME/build-tools/36.0.0/zipalign \
APKSIGNER=$ANDROID_HOME/build-tools/36.0.0/apksigner \
./build-apk.sh
```

It writes two files:

- `build/clarus-mic.apk`, to install by hand. The first run makes a signing key
  in `keystore/clarus-mic.jks` with the password `clarusmic`. That is only a
  test key: never use it for Google Play. Copy the APK to `../clarus-mic.apk`
  so the Clarus build includes it.
- `build/clarus-mic-unsigned.aab`, the app bundle for Google Play. Sign it with
  your own upload key first, as the next section says.

## Publishing on Google Play

Google Play takes an app bundle (`.aab`) signed with your **upload key**.
Google then signs the copies it sends to phones with its own key (Play App
Signing, on by default for new apps), so the upload key only proves to Google
that the upload came from you.

1. Make the upload key once, and keep the file and its password safe (a
   password manager and a backup copy). Use the same key for every update.

   ```sh
   keytool -genkeypair -v -keystore clarus-upload.jks -alias upload \
     -keyalg RSA -keysize 2048 -validity 10000
   ```

2. Sign the bundle with it, then check the signature:

   ```sh
   jarsigner -keystore clarus-upload.jks -sigalg SHA256withRSA -digestalg SHA-256 \
     -signedjar ClarusMic-1.3.aab clarus-mic-unsigned.aab upload
   jarsigner -verify ClarusMic-1.3.aab
   ```

   The check ends with "jar verified." Its warnings about a self-signed
   certificate and a missing timestamp are normal for an upload key.
   `keytool` and `jarsigner` come with the JDK (Android Studio has one in its
   `jbr` folder).

3. In Play Console, upload `ClarusMic-1.3.aab` to a release (internal testing
   is a good first step). Play reads the version, the Android 16 target and
   the permissions from the bundle.

**Or in Android Studio:** Build > Generate Signed App Bundle or APK > Android
App Bundle, create the upload key there (Create new...), pick `release`, and it
writes `app/release/app-release.aab`, already signed.

If you lose the upload key, Play Console can reset it (Setup > App signing),
so the app itself is not lost. A phone that has the hand-installed test APK
must uninstall it before installing Clarus Mic from Google Play, because the
two are signed with different keys.

## Android 15 and 16

Apps that target Android 15 or newer are drawn under the status bar, the
navigation bar and the keyboard. `EdgeToEdge.kt` pads each screen so its content
stays clear of them, and keeps the main screen and the privacy pages to a
readable column on tablets, where Android 16 ignores the portrait lock. Back
uses Android's predictive back animation.

## How it talks to Clarus

- UDP 47810: the app broadcasts `{"clarus":"discover","v":1}` and every PC
  running Clarus with Let my phone connect on answers with its name.
- TCP 47811: the app sends one JSON line,
  `{"clarus":1,"name":"<phone>","code":"<4 digits>","rate":48000,"formats":["f32","s16"]}`,
  Clarus answers `{"ok":true,"pc":"<name>","format":"f32"}` (or `{"ok":false,"reason":"code"}`),
  then the app streams 48 kHz mono samples: 32-bit little-endian floats when the
  answer says `"format":"f32"` (Clarus 1.5.21 and newer), otherwise 16-bit
  little-endian, so older Clarus versions still work.
- Sound quality (1.3): the app records in 32-bit float where the phone allows it,
  from the plainest mic input the phone offers (UNPROCESSED, else VOICE_RECOGNITION),
  keeps up to 1 second of sound in hand during a Wi-Fi stall, holds the Wi-Fi in
  high-performance and low-latency mode while streaming, and marks its packets as voice.
- QR code: Clarus shows `clarusmic://connect?host=<addresses>&code=<4 digits>&name=<pc>`.
  **Scan QR code** reads it with the camera, picks the address on the phone's
  network and connects. The app also opens for that link from the camera app.
- USB: Clarus runs `adb reverse tcp:47811 tcp:47811`, and the app connects
  to 127.0.0.1. Those connections need no code.

## Files

The code is in `app/src/main/kotlin/dev/medrami/clarusmic`:


- `MicService.kt`: the foreground service that records and sends, with
  automatic reconnect and Mute and Stop in its notification.
- `MainActivity.kt`: the screen.
- `Discovery.kt`: finds PCs on the Wi-Fi.
- `MicButton.kt`: the big mic button with its level ring.
- `ScanActivity.kt`: the camera screen that reads the QR code.
- `PairLink.kt`: reads the link in the QR code.
- `EdgeToEdge.kt`: keeps the screens clear of the system bars and the keyboard.
- `LegalActivity.kt`: shows the privacy policy and terms of service, opened from
  the links at the bottom of the main screen. Their text is in
  `app/src/main/res/raw/privacy.txt` and `terms.txt`.

## Privacy policy and terms on the web

Google Play asks for the privacy policy at a public web address. After you change
`privacy.txt` or `terms.txt`, run `python3 tools/make_legal_pages.py`: it writes
`../legal/privacy.html` and `../legal/terms.html` from the same text, so the app
and the web pages always say the same thing. Put those two files on any web host
(GitHub Pages works) and give Play the address of `privacy.html`.

The icons are Material Design icons by Google, Apache License 2.0.
