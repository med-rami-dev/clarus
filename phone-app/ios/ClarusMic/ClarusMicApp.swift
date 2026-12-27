import SwiftUI

@main
struct ClarusMicApp: App {
    @StateObject private var mic = MicController()

    var body: some Scene {
        WindowGroup {
            ContentView()
                .environmentObject(mic)
                .preferredColorScheme(.dark)
                // A QR code scanned with the Camera app opens clarusmic://connect?...
                .onOpenURL { url in mic.usePairLink(url.absoluteString) }
        }
    }
}

enum Palette {
    static let bg = Color(hex: 0x0B0B0C)
    static let panel = Color(hex: 0x131417)
    static let field = Color(hex: 0x1A1C20)
    static let line = Color(hex: 0x2A2C31)
    static let text = Color(hex: 0xF2F3F5)
    static let muted = Color(hex: 0x8A8F9A)
    static let accent = Color(hex: 0xF7782F)
    static let onAccent = Color(hex: 0x16120F)
    static let good = Color(hex: 0x3DDC97)
    static let warn = Color(hex: 0xF5C451)
    static let bad = Color(hex: 0xFF5D5D)
}

extension Color {
    init(hex: UInt32) {
        self.init(red: Double((hex >> 16) & 0xFF) / 255, green: Double((hex >> 8) & 0xFF) / 255, blue: Double(hex & 0xFF) / 255)
    }
}

struct PillButtonStyle: ButtonStyle {
    var filled = false
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: 15, weight: .medium))
            .foregroundColor(filled ? Palette.onAccent : Palette.text)
            .padding(.horizontal, 18)
            .frame(minHeight: 44)
            .background(Capsule().fill(filled ? Palette.accent : Palette.field))
            .overlay(Capsule().stroke(filled ? Color.clear : Palette.line, lineWidth: 1))
            .opacity(configuration.isPressed ? 0.75 : 1)
    }
}
