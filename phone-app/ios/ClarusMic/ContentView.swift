import SwiftUI

struct ContentView: View {
    @EnvironmentObject private var mic: MicController
    @Environment(\.scenePhase) private var scenePhase
    @State private var scanning = false
    @FocusState private var focus: Field?

    enum Field { case host, code }

    var body: some View {
        ScrollView {
            VStack(spacing: 12) {
                header
                statusCard
                modePicker
                if mic.usb { usbCard } else { wifiCard }
                cleanupCard
                Text("Crafted by Mohamed Rami  ·  \(version)")
                    .font(.footnote)
                    .foregroundColor(Palette.muted)
                    .padding(.top, 6)
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 16)
        }
        .background(Palette.bg.ignoresSafeArea())
        .scrollDismissesKeyboard(.interactively)
        .onAppear { mic.appeared(true) }
        .onDisappear { mic.appeared(false) }
        .onChange(of: scenePhase) { phase in mic.appeared(phase == .active) }
        .onChange(of: mic.phase) { phase in if phase == .wrongCode { focus = .code } }
        .fullScreenCover(isPresented: $scanning) {
            QRScannerSheet { text in mic.usePairLink(text) }
        }
        .overlay(alignment: .bottom) { noticeBanner }
    }

    private var version: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
    }

    // MARK: Parts

    private var header: some View {
        HStack(spacing: 12) {
            Image("Logo")
                .resizable()
                .frame(width: 40, height: 40)
                .clipShape(RoundedRectangle(cornerRadius: 10))
            VStack(alignment: .leading, spacing: 2) {
                Text("Clarus Mic").font(.system(size: 22, weight: .semibold)).foregroundColor(Palette.text)
                Text("Your phone as the mic of your PC").font(.system(size: 13)).foregroundColor(Palette.muted)
            }
            Spacer()
        }
        .padding(.top, 4)
    }

    private var statusCard: some View {
        let (title, detail) = message
        return VStack(spacing: 0) {
            MicButtonView(look: look, level: mic.level) { mic.toggle() }
                .frame(width: 168, height: 168)
                .accessibilityLabel(mic.phase.running ? "Stop" : "Connect")
            Text(title)
                .font(.system(size: 18, weight: .semibold))
                .foregroundColor(Palette.text)
                .multilineTextAlignment(.center)
                .padding(.top, 16)
            Text(detail)
                .font(.system(size: 13.5))
                .foregroundColor(Palette.muted)
                .multilineTextAlignment(.center)
                .padding(.top, 4)
                .fixedSize(horizontal: false, vertical: true)
            if mic.phase == .live {
                Button { mic.toggleMute() } label: {
                    Label(mic.muted ? "Unmute" : "Mute", systemImage: mic.muted ? "mic.fill" : "mic.slash.fill")
                }
                .buttonStyle(PillButtonStyle())
                .padding(.top, 14)
            }
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 22)
        .padding(.horizontal, 16)
        .card()
    }

    private var modePicker: some View {
        HStack(spacing: 0) {
            segment("Wi-Fi", icon: "wifi", on: !mic.usb) { mic.setUsb(false) }
            segment("USB cable", icon: "cable.connector", on: mic.usb) { mic.setUsb(true) }
        }
        .padding(3)
        .frame(height: 52)
        .background(RoundedRectangle(cornerRadius: 14).fill(Palette.panel))
        .overlay(RoundedRectangle(cornerRadius: 14).stroke(Palette.line, lineWidth: 1))
    }

    private func segment(_ title: String, icon: String, on: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 8) {
                Image(systemName: icon).font(.system(size: 16, weight: .medium))
                Text(title).font(.system(size: 15, weight: .medium))
            }
            .foregroundColor(on ? Palette.onAccent : Palette.muted)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(RoundedRectangle(cornerRadius: 11).fill(on ? Palette.accent : Color.clear))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? .isSelected : [])
    }

    private var wifiCard: some View {
        VStack(alignment: .leading, spacing: 0) {
            Button { scanning = true } label: {
                Label("Scan QR code", systemImage: "qrcode.viewfinder")
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(PillButtonStyle(filled: true))
            Text("Fastest: in Clarus on the PC, open the Phone mic page and scan its QR code. Clarus Mic connects right away.")
                .font(.system(size: 12.5))
                .foregroundColor(Palette.muted)
                .padding(.top, 8)
                .fixedSize(horizontal: false, vertical: true)

            Rectangle().fill(Palette.line).frame(height: 1).padding(.vertical, 14)

            Text(mic.found.isEmpty
                 ? "Looking for Clarus on this Wi-Fi… In Clarus on the PC, open the Phone mic page and turn on Let my phone connect."
                 : "Or tap your PC:")
                .font(.system(size: 13.5))
                .foregroundColor(Palette.muted)
                .fixedSize(horizontal: false, vertical: true)
            ForEach(mic.found) { pc in
                let chosen = pc.address == mic.host.trimmingCharacters(in: .whitespaces)
                Button {
                    mic.pick(pc)
                    if mic.code.count < 4 { focus = .code }
                } label: {
                    HStack(spacing: 12) {
                        Image(systemName: "desktopcomputer").foregroundColor(chosen ? Palette.accent : Palette.muted)
                        Text(pc.name).font(.system(size: 15)).foregroundColor(Palette.text).lineLimit(1)
                        Spacer()
                        Text(pc.address).font(.system(size: 12.5)).foregroundColor(Palette.muted)
                    }
                    .padding(.horizontal, 14)
                    .frame(height: 54)
                    .background(RoundedRectangle(cornerRadius: 12).fill(Palette.field))
                    .overlay(RoundedRectangle(cornerRadius: 12).stroke(chosen ? Palette.accent : Palette.line, lineWidth: chosen ? 1.5 : 1))
                }
                .buttonStyle(.plain)
                .padding(.top, 8)
            }

            HStack(spacing: 10) {
                field("PC address", text: $mic.host, prompt: "192.168.1.20", keyboard: .decimalPad, which: .host)
                field("Code", text: $mic.code, prompt: "0000", keyboard: .numberPad, which: .code)
                    .frame(width: 96)
            }
            .padding(.top, 14)
        }
        .padding(16)
        .card()
    }

    private func field(_ label: String, text: Binding<String>, prompt: String, keyboard: UIKeyboardType, which: Field) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(label).font(.system(size: 12.5)).foregroundColor(Palette.muted)
            TextField(prompt, text: text)
                .keyboardType(keyboard)
                .textInputAutocapitalization(.never)
                .disableAutocorrection(true)
                .focused($focus, equals: which)
                .font(.system(size: 16, weight: .regular, design: which == .code ? .monospaced : .default))
                .foregroundColor(Palette.text)
                .padding(.horizontal, 12)
                .frame(height: 46)
                .background(RoundedRectangle(cornerRadius: 10).fill(Palette.field))
                .overlay(RoundedRectangle(cornerRadius: 10).stroke(focus == which ? Palette.accent : Palette.line, lineWidth: 1))
                .disabled(mic.phase.running)
        }
    }

    private var usbCard: some View {
        VStack(alignment: .leading, spacing: 8) {
            Label("Connect by USB cable", systemImage: "cable.connector")
                .font(.system(size: 15, weight: .semibold))
                .foregroundColor(Palette.text)
            Text("Plug the iPhone into your PC with its cable, tap Trust on the iPhone if it asks, then tap the mic. In Clarus on the PC, the Phone mic page shows when the iPhone is ready.")
                .font(.system(size: 13.5))
                .foregroundColor(Palette.muted)
                .fixedSize(horizontal: false, vertical: true)
            Text("USB needs Apple's iPhone driver on the PC (from the Apple Devices app or iTunes) and the free iproxy tool. Clarus tells you if one is missing.")
                .font(.system(size: 12.5))
                .foregroundColor(Palette.muted)
                .fixedSize(horizontal: false, vertical: true)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(16)
        .card()
    }

    private var cleanupCard: some View {
        Toggle(isOn: $mic.phoneClean) {
            VStack(alignment: .leading, spacing: 3) {
                Text("Use the iPhone's own noise reduction")
                    .font(.system(size: 15)).foregroundColor(Palette.text)
                Text("Leave it off when Clarus cleans your voice on the PC. Turn it on for a noisy room or speakers.")
                    .font(.system(size: 12.5)).foregroundColor(Palette.muted)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .tint(Palette.accent)
        .padding(16)
        .card()
    }

    @ViewBuilder private var noticeBanner: some View {
        if let notice = mic.notice {
            Text(notice)
                .font(.system(size: 14))
                .foregroundColor(Palette.text)
                .multilineTextAlignment(.center)
                .padding(.horizontal, 16)
                .padding(.vertical, 12)
                .background(Capsule().fill(Palette.field))
                .overlay(Capsule().stroke(Palette.line, lineWidth: 1))
                .padding(.horizontal, 24)
                .padding(.bottom, 24)
                .transition(.move(edge: .bottom).combined(with: .opacity))
                .onAppear {
                    DispatchQueue.main.asyncAfter(deadline: .now() + 2.6) {
                        withAnimation { if mic.notice == notice { mic.notice = nil } }
                    }
                }
                .onTapGesture { withAnimation { mic.notice = nil } }
        }
    }

    // MARK: State to words

    private var look: MicButtonView.Look {
        switch mic.phase {
        case .connecting, .retrying: return .waiting
        case .live: return mic.muted || mic.paused ? .muted : .live
        default: return .off
        }
    }

    private var pc: String {
        mic.pcName.isEmpty ? mic.savedName(mic.runningUsb ? "" : mic.host.trimmingCharacters(in: .whitespaces)) : mic.pcName
    }

    private var message: (String, String) {
        let usb = mic.runningUsb
        switch mic.phase {
        case .connecting:
            return ("Connecting…", usb ? "Waiting for Clarus over the USB cable." : "Looking for Clarus at \(pc).")
        case .retrying:
            return ("Waiting for Clarus…", usb
                    ? "Check that the cable is plugged in, the iPhone trusts this PC, and the Phone mic page in Clarus says Ready."
                    : "Check that Clarus is open, Let my phone connect is on, and both are on the same Wi-Fi.")
        case .live:
            if mic.paused { return ("Paused", "A call or another app is using the mic. Clarus Mic carries on when it is free.") }
            return (mic.muted ? "Muted" : "Your phone is the mic",
                    (usb ? "Sending by USB to " : "Sending over Wi-Fi to ") + pc + ". Tap the mic to stop.")
        case .wrongCode:
            return ("Wrong code", "Type the code shown in Clarus on the Phone mic page, or scan its QR code, then tap the mic again.")
        case .refused:
            return ("Clarus did not accept this phone", "Update Clarus on the PC and Clarus Mic on the phone, then try again.")
        case .micBusy:
            return ("The mic is busy", "Another app is using the iPhone's mic, for example a call. Close it and tap the mic again.")
        case .noPermission:
            return ("Clarus Mic needs the microphone", "Allow the microphone for Clarus Mic in Settings > Privacy & Security > Microphone, then tap the mic again.")
        case .idle:
            return ("Ready", mic.usb ? "Plug the iPhone into your PC, then tap the mic." : "Scan your PC's QR code, or pick your PC and type its code, then tap the mic.")
        }
    }
}

private extension View {
    func card() -> some View {
        background(RoundedRectangle(cornerRadius: 18).fill(Palette.panel))
            .overlay(RoundedRectangle(cornerRadius: 18).stroke(Palette.line, lineWidth: 1))
    }
}

/// The big round button: a mic in a circle, with a ring that follows the voice level.
struct MicButtonView: View {
    enum Look { case off, waiting, live, muted }
    let look: Look
    let level: Float
    let action: () -> Void

    @State private var spin = false

    /// Peak level on a dB-like scale so normal speech fills about half the ring.
    private var fill: CGFloat {
        guard look == .live, level > 0.0001 else { return 0 }
        let db = 20 * log10(level)
        return CGFloat(min(max((db + 60) / 60, 0), 1))
    }

    var body: some View {
        Button(action: action) {
            ZStack {
                Circle().stroke(Palette.line, lineWidth: 3).padding(6)
                if look == .live {
                    Circle()
                        .trim(from: 0, to: fill)
                        .stroke(Palette.accent, style: StrokeStyle(lineWidth: 6, lineCap: .round))
                        .rotationEffect(.degrees(-90))
                        .padding(6)
                        .animation(.easeOut(duration: 0.12), value: fill)
                } else if look == .waiting {
                    Circle()
                        .trim(from: 0, to: 0.2)
                        .stroke(Palette.accent, style: StrokeStyle(lineWidth: 6, lineCap: .round))
                        .rotationEffect(.degrees(spin ? 270 : -90))
                        .padding(6)
                        .animation(.linear(duration: 1).repeatForever(autoreverses: false), value: spin)
                        .onAppear { spin = true }
                        .onDisappear { spin = false }
                }
                Circle()
                    .fill(look == .live ? Palette.accent : Palette.field)
                    .overlay(Circle().stroke(look == .muted ? Palette.bad : (look == .live ? Color.clear : Palette.line), lineWidth: 3))
                    .padding(18)
                Image(systemName: look == .muted ? "mic.slash.fill" : "mic.fill")
                    .font(.system(size: 44, weight: .medium))
                    .foregroundColor(look == .live ? Palette.onAccent : (look == .muted ? Palette.bad : Palette.text))
            }
        }
        .buttonStyle(.plain)
    }
}
