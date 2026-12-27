import AVFoundation
import SwiftUI
import UIKit

/// A full-screen camera that reads the QR code on Clarus's Phone mic page.
struct QRScannerSheet: View {
    let onCode: (String) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var cameraDenied = false

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            if cameraDenied {
                VStack(spacing: 14) {
                    Image(systemName: "camera.fill").font(.system(size: 36)).foregroundColor(Palette.muted)
                    Text("Clarus Mic needs the camera to scan the code")
                        .font(.headline).foregroundColor(Palette.text).multilineTextAlignment(.center)
                    Text("Allow the camera for Clarus Mic in Settings, or close this and type the address and code instead.")
                        .font(.subheadline).foregroundColor(Palette.muted).multilineTextAlignment(.center)
                    Button("Open Settings") {
                        if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) }
                    }
                    .buttonStyle(PillButtonStyle())
                }
                .padding(28)
            } else {
                CameraView(onCode: { text in
                    onCode(text)
                    dismiss()
                }, onDenied: { cameraDenied = true })
                .ignoresSafeArea()
                // The frame to aim with
                RoundedRectangle(cornerRadius: 22)
                    .stroke(Palette.accent, lineWidth: 3)
                    .frame(width: 240, height: 240)
                VStack {
                    Spacer()
                    Text("Point the camera at the QR code on the Phone mic page in Clarus")
                        .font(.subheadline).foregroundColor(.white).multilineTextAlignment(.center)
                        .padding(.horizontal, 32).padding(.bottom, 40)
                }
            }
            VStack {
                HStack {
                    Spacer()
                    Button { dismiss() } label: {
                        Image(systemName: "xmark").font(.system(size: 17, weight: .semibold))
                            .foregroundColor(.white).frame(width: 44, height: 44)
                            .background(Circle().fill(Color.black.opacity(0.55)))
                    }
                    .accessibilityLabel("Close")
                }
                Spacer()
            }
            .padding(16)
        }
    }
}

private struct CameraView: UIViewControllerRepresentable {
    let onCode: (String) -> Void
    let onDenied: () -> Void

    func makeUIViewController(context: Context) -> CameraController {
        let c = CameraController()
        c.onCode = onCode
        c.onDenied = onDenied
        return c
    }

    func updateUIViewController(_ controller: CameraController, context: Context) {}
}

final class CameraController: UIViewController, AVCaptureMetadataOutputObjectsDelegate {
    var onCode: ((String) -> Void)?
    var onDenied: (() -> Void)?
    private let session = AVCaptureSession()
    private let sessionQueue = DispatchQueue(label: "dev.medrami.clarusmic.camera")
    private var preview: AVCaptureVideoPreviewLayer?
    private var done = false

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black
        switch AVCaptureDevice.authorizationStatus(for: .video) {
        case .authorized:
            configure()
        case .notDetermined:
            AVCaptureDevice.requestAccess(for: .video) { granted in
                DispatchQueue.main.async { granted ? self.configure() : self.onDenied?() }
            }
        default:
            DispatchQueue.main.async { self.onDenied?() }
        }
    }

    private func configure() {
        guard let camera = AVCaptureDevice.default(for: .video),
              let input = try? AVCaptureDeviceInput(device: camera),
              session.canAddInput(input) else { onDenied?(); return }
        session.addInput(input)
        let output = AVCaptureMetadataOutput()
        guard session.canAddOutput(output) else { return }
        session.addOutput(output)
        output.setMetadataObjectsDelegate(self, queue: .main)
        if output.availableMetadataObjectTypes.contains(.qr) { output.metadataObjectTypes = [.qr] }

        let layer = AVCaptureVideoPreviewLayer(session: session)
        layer.videoGravity = .resizeAspectFill
        layer.frame = view.bounds
        view.layer.addSublayer(layer)
        preview = layer
        sessionQueue.async { self.session.startRunning() }
    }

    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        preview?.frame = view.bounds
    }

    override func viewWillDisappear(_ animated: Bool) {
        super.viewWillDisappear(animated)
        sessionQueue.async { if self.session.isRunning { self.session.stopRunning() } }
    }

    func metadataOutput(_ output: AVCaptureMetadataOutput, didOutput objects: [AVMetadataObject], from connection: AVCaptureConnection) {
        guard !done else { return }
        for object in objects {
            guard let code = object as? AVMetadataMachineReadableCodeObject, let text = code.stringValue,
                  PairLink.parse(text) != nil else { continue }
            done = true
            UINotificationFeedbackGenerator().notificationOccurred(.success)
            onCode?(text)
            return
        }
    }
}
