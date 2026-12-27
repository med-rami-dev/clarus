# Clarus Mic for iPhone

Turns an iPhone into the mic of a Windows PC running Clarus, over Wi-Fi or a USB cable.
It speaks the same protocol as the Android app: same pairing code, same QR code.

Native Swift and SwiftUI, iOS 16 or newer, no extra libraries.
Crafted by Mohamed Rami.

## Build and install it on your iPhone

You need a Mac with Xcode 15 or newer and a free Apple ID. No paid developer account is needed.

1. Copy this `ios` folder to the Mac and open `ClarusMic.xcodeproj` in Xcode.
2. In Xcode, sign in once: **Xcode › Settings › Accounts › +** and add your Apple ID.
3. Click **ClarusMic** at the top of the file list, choose the **ClarusMic** target, open
   **Signing & Capabilities** and pick your name under **Team**. If Xcode says the bundle
   identifier is taken, change `dev.medrami.clarusmic` to something of your own, like
   `dev.yourname.clarusmic`.
4. Plug the iPhone into the Mac, unlock it and tap **Trust**.
5. On the iPhone, turn on **Settings › Privacy & Security › Developer Mode** (iOS 16 and up)
   and let it restart. The switch shows up after the phone has been plugged into Xcode once.
6. In Xcode, pick your iPhone in the device menu at the top and press **Run** (⌘R).
7. The first time, the iPhone refuses to open the app. Go to **Settings › General ›
   VPN & Device Management**, tap your Apple ID and tap **Trust**. Then open Clarus Mic.

With a free Apple ID the app works for 7 days. After that, plug the iPhone in and press
Run in Xcode again to renew it. A paid developer account removes this limit.

The first time you use it, iPhone asks three things. Allow all three:
- **Local Network**, so it can find Clarus on your Wi-Fi
- **Microphone**, to send your voice
- **Camera**, only when you tap Scan QR code

## Use it over Wi-Fi

1. In Clarus on the PC, open **Phone mic** and turn on **Let my phone connect**.
2. In Clarus Mic, tap **Scan QR code** and point the camera at the QR code in Clarus.
   It fills in the PC and the code and connects.

You can also scan the QR code with the iPhone's own Camera app: it offers to open Clarus Mic.
Or pick your PC in the list and type the 4-digit code.

The app keeps sending when the screen is locked or you switch to another app.

## Use it over a USB cable

iPhones cannot use Android's adb, so Clarus talks to the iPhone through Apple's own USB
service. The PC needs two things once:

1. **Apple's iPhone driver**: install the **Apple Devices** app from the Microsoft Store
   (or iTunes). Plug the iPhone in and tap **Trust** on the phone.
2. **iproxy** from libimobiledevice, a free open-source tool. Get a Windows build that has
   `iproxy.exe` and `idevice_id.exe`, put the folder somewhere, and in Clarus press
   **Find iproxy.exe** on the Phone mic page and pick `iproxy.exe`. Clarus also looks in the
   PATH and in `engine-bin/libimobiledevice` next to the app.

Then in Clarus Mic choose **USB cable** and tap the mic. Clarus shows the iPhone as Ready.

How it works: in USB mode the app listens on port 47813 on the iPhone itself. Clarus runs
`iproxy 47813:47813` to reach that port over the cable, and passes the audio on to the
Clarus engine as a USB phone, so no code is needed.

## Files

- `ClarusMic/Protocol.swift`: hello message, replies, discovery, and the QR link
- `ClarusMic/Discovery.swift`: finds Clarus on the Wi-Fi
- `ClarusMic/MicCapture.swift`: records the mic at 48 kHz, 10 ms at a time
- `ClarusMic/MicController.swift`: connects over Wi-Fi or USB, retries, mute
- `ClarusMic/QRScanner.swift`: the camera screen for the QR code
- `ClarusMic/ContentView.swift`, `ClarusMicApp.swift`: the screen
- `project.yml`: backup to remake the Xcode project with XcodeGen, if ever needed

## What was tested

The Swift code was written without a Mac, so it has not been compiled or run on an
iPhone yet. Its syntax was checked with a Swift parser, the Xcode project file and
Info.plist were checked, and the protocol, the USB bridge in Clarus and the QR code were
tested against the real Clarus engine with a stand-in for the iPhone. If Xcode shows an
error on the first build, it is most likely a small one: send it over and it gets fixed.
