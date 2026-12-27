import AVFoundation
import Foundation
import Network
import UIKit

/// Connects to Clarus on the PC and streams the mic, over Wi-Fi or the USB cable.
/// Keeps trying while it is on, like the Android app.
final class MicController: ObservableObject {

    enum Phase: Equatable {
        case idle, connecting, live, retrying, wrongCode, refused, micBusy, noPermission
        var running: Bool { self == .connecting || self == .live || self == .retrying }
    }

    // What the screen shows
    @Published private(set) var phase: Phase = .idle
    @Published private(set) var muted = false
    @Published private(set) var paused = false
    @Published private(set) var pcName = ""
    @Published private(set) var level: Float = 0
    @Published private(set) var found: [Discovery.Pc] = []
    @Published var notice: String?
    @Published private(set) var runningUsb = false

    // What the user picked, kept between launches
    @Published var usb: Bool {
        didSet { defaults.set(usb, forKey: "usb"); updateDiscovery() }
    }
    @Published var host: String {
        didSet {
            let h = host.trimmingCharacters(in: .whitespaces)
            defaults.set(h, forKey: "host")
            // Each PC has its own code: bring back the one used with this PC
            if let saved = defaults.string(forKey: "code_\(h)"), saved != code { code = saved }
        }
    }
    @Published var code: String {
        didSet {
            let digits = String(code.filter { $0.isASCII && $0.isNumber }.prefix(4))
            if digits != code { code = digits; return }
            defaults.set(code, forKey: "code_\(host.trimmingCharacters(in: .whitespaces))")
        }
    }
    @Published var phoneClean: Bool {
        didSet {
            defaults.set(phoneClean, forKey: "phoneClean")
            if phase.running { notice = "Applies the next time you connect" }
        }
    }

    private let defaults = UserDefaults.standard
    private let discovery = Discovery()
    private let capture = MicCapture()
    private var onScreen = false
    private var token = 0                          // main thread: which run the screen shows
    private var deviceName = "iPhone"

    // Network side, only touched on `net`
    private let net = DispatchQueue(label: "dev.medrami.clarusmic.net", qos: .userInteractive)
    private var active = false
    private var run = 0
    private var conn: NWConnection?
    private var listener: NWListener?
    private var wifiHost = ""
    private var wifiCode = ""
    private var useUsb = false

    // Shared with the audio thread
    private let sinkLock = NSLock()
    private var sink: NWConnection?
    private var inFlight = 0
    private var floats = false                    // send 32-bit floats (Clarus 1.5.21+) or 16-bit
    private var silent = false

    // Audio thread only
    private var peak: Float = 0
    private var levelAt: TimeInterval = 0
    private var stalledSince: TimeInterval = 0

    init() {
        usb = defaults.bool(forKey: "usb")
        let savedHost = defaults.string(forKey: "host") ?? ""
        host = savedHost
        code = defaults.string(forKey: "code_\(savedHost)") ?? ""
        phoneClean = defaults.bool(forKey: "phoneClean")

        discovery.onChange = { [weak self] pcs in self?.found = pcs }
        capture.onFrame = { [weak self] frame in self?.deliver(frame) }
        capture.onPaused = { [weak self] on in self?.paused = on }
    }

    // MARK: Screen

    func appeared(_ visible: Bool) {
        onScreen = visible
        updateDiscovery()
        if visible { capture.resumeIfNeeded() }
    }

    private func updateDiscovery() {
        if onScreen && !usb { discovery.start() } else { discovery.stop() }
    }

    func pick(_ pc: Discovery.Pc) {
        host = pc.address
        defaults.set(pc.name, forKey: "name_\(pc.address)")
    }

    func savedName(_ address: String) -> String {
        if address.isEmpty || address == "127.0.0.1" { return "your PC" }
        return defaults.string(forKey: "name_\(address)") ?? address
    }

    func setUsb(_ on: Bool) {
        if phase.running && on != usb {
            notice = "Stop first to switch between Wi-Fi and USB"
            return
        }
        usb = on
    }

    /// A QR code from Clarus, scanned in the app or opened from the Camera app.
    func usePairLink(_ text: String) {
        guard let link = PairLink.parse(text) else {
            notice = "That is not a Clarus code. Scan the QR code on the Phone mic page in Clarus."
            return
        }
        if phase.running { stop() }
        usb = false
        let address = link.bestHost(phone: Network.localIPv4())
        if !link.name.isEmpty { defaults.set(link.name, forKey: "name_\(address)") }
        host = address
        code = link.code
        toggle()
    }

    func toggle() {
        if phase.running { stop(); return }
        let h = host.trimmingCharacters(in: .whitespaces)
        if !usb {
            if h.isEmpty { notice = "Tap your PC, scan its QR code, or type the address shown in Clarus"; return }
            if code.count != 4 { notice = "Type the 4-digit code shown in Clarus"; return }
        }
        askForMic { [weak self] granted in
            guard let self = self else { return }
            if granted { self.start() } else { self.phase = .noPermission }
        }
    }

    func toggleMute() {
        muted.toggle()
        sinkLock.lock(); silent = muted; sinkLock.unlock()
    }

    private func askForMic(_ done: @escaping (Bool) -> Void) {
        let answer: (Bool) -> Void = { granted in DispatchQueue.main.async { done(granted) } }
        if #available(iOS 17.0, *) {
            AVAudioApplication.requestRecordPermission(completionHandler: answer)
        } else {
            AVAudioSession.sharedInstance().requestRecordPermission(answer)
        }
    }

    private func start() {
        muted = false
        paused = false
        pcName = ""
        sinkLock.lock(); silent = false; sink = nil; inFlight = 0; sinkLock.unlock()
        deviceName = UIDevice.current.name

        // The mic runs from the start, so iOS keeps the app going in the background
        // while it waits for the PC.
        do {
            try capture.start(phoneClean: phoneClean)
        } catch {
            phase = .micBusy
            return
        }

        token += 1
        let t = token
        let h = host.trimmingCharacters(in: .whitespaces)
        let c = code
        let viaUsb = usb
        runningUsb = viaUsb
        phase = .connecting
        net.async {
            self.active = true
            self.run = t
            self.useUsb = viaUsb
            self.wifiHost = h
            self.wifiCode = c
            if viaUsb { self.listen() } else { self.dial() }
        }
    }

    func stop() {
        token += 1
        net.async { self.teardown() }
        capture.stop()
        muted = false
        paused = false
        level = 0
        phase = .idle
    }

    /// Shows a change from the network side, unless the user has stopped since.
    private func post(_ run: Int, _ change: @escaping (MicController) -> Void) {
        DispatchQueue.main.async { [weak self] in
            guard let self = self, self.token == run else { return }
            change(self)
        }
    }

    /// Clarus said no, or something else that trying again would not fix.
    private func end(_ phase: Phase) {
        let r = run
        teardown()
        DispatchQueue.main.async { [weak self] in
            guard let self = self, self.token == r else { return }
            self.token += 1
            self.capture.stop()
            self.muted = false
            self.level = 0
            self.phase = phase
        }
    }

    // MARK: Network (on `net`)

    private func teardown() {
        active = false
        conn?.cancel()
        conn = nil
        listener?.cancel()
        listener = nil
        sinkLock.lock(); sink = nil; inFlight = 0; sinkLock.unlock()
    }

    private func tcpParameters() -> NWParameters {
        let tcp = NWProtocolTCP.Options()
        tcp.noDelay = true
        tcp.connectionTimeout = 3
        let params = NWParameters(tls: nil, tcp: tcp)
        // Marks the packets as voice, so routers that honour it send them first
        params.serviceClass = .interactiveVoice
        return params
    }

    /// Wi-Fi: connect to the PC.
    private func dial() {
        guard active, let port = NWEndpoint.Port(rawValue: ClarusProtocol.micPort) else { return }
        let params = tcpParameters()
        params.prohibitedInterfaceTypes = [.cellular]
        let c = NWConnection(host: NWEndpoint.Host(wifiHost), port: port, using: params)
        conn = c
        c.stateUpdateHandler = { [weak self] state in
            guard let self = self else { return }
            switch state {
            case .ready: self.handshake(c, code: self.wifiCode)
            case .waiting, .failed: self.lost(c)
            default: break
            }
        }
        c.start(queue: net)
    }

    /// USB: wait for Clarus to reach the phone through the cable.
    private func listen() {
        guard active, let port = NWEndpoint.Port(rawValue: ClarusProtocol.usbPort) else { return }
        let r = run
        let params = tcpParameters()
        params.requiredInterfaceType = .loopback      // only through the cable, never from the Wi-Fi
        params.allowLocalEndpointReuse = true
        guard let l = try? NWListener(using: params, on: port) else {
            net.asyncAfter(deadline: .now() + 1.5) { [weak self] in
                guard let self = self, self.active, self.run == r else { return }
                self.listen()
            }
            return
        }
        listener = l
        l.newConnectionHandler = { [weak self] c in self?.accept(c) }
        l.stateUpdateHandler = { [weak self] state in
            guard let self = self, case .failed = state, self.listener === l else { return }
            l.cancel()
            self.listener = nil
            self.net.asyncAfter(deadline: .now() + 1.5) { [weak self] in
                guard let self = self, self.active, self.run == r, self.listener == nil else { return }
                self.listen()
            }
        }
        l.start(queue: net)
    }

    private func accept(_ c: NWConnection) {
        guard active, conn == nil, MicController.isLoopback(c.endpoint) else { c.cancel(); return }
        conn = c
        c.stateUpdateHandler = { [weak self] state in
            guard let self = self else { return }
            switch state {
            case .ready: self.handshake(c, code: "")
            case .waiting, .failed: self.lost(c)
            default: break
            }
        }
        c.start(queue: net)
    }

    static func isLoopback(_ endpoint: NWEndpoint) -> Bool {
        guard case let .hostPort(host, _) = endpoint else { return false }
        switch host {
        case .ipv4(let a): return a.isLoopback
        case .ipv6(let a): return a.isLoopback || a == IPv6Address("::ffff:127.0.0.1")
        case .name(let n, _): return n == "localhost" || n.hasPrefix("127.")
        @unknown default: return false
        }
    }

    private func handshake(_ c: NWConnection, code: String) {
        c.send(content: ClarusProtocol.hello(name: deviceName, code: code), completion: .contentProcessed { _ in })
        let timeout = DispatchWorkItem { [weak self] in self?.lost(c) }
        net.asyncAfter(deadline: .now() + 5, execute: timeout)
        readLine(c, Data()) { [weak self] line in
            timeout.cancel()
            guard let self = self, self.active, self.conn === c else { return }
            guard let line = line else { self.lost(c); return }
            switch ClarusProtocol.parseReply(line) {
            case .ok(let pc, let floats): self.goLive(c, pc: pc, floats: floats)
            case .wrongCode: self.end(.wrongCode)
            case .refused: self.end(.refused)
            }
        }
    }

    private func readLine(_ c: NWConnection, _ buffer: Data, _ done: @escaping (Data?) -> Void) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 2048) { [weak self] data, _, complete, error in
            var line = buffer
            if let data = data { line.append(data) }
            if let newline = line.firstIndex(of: 0x0A) {
                done(line.subdata(in: line.startIndex..<newline))
            } else if error != nil || complete || line.count >= 2048 || self == nil {
                done(nil)
            } else {
                self?.readLine(c, line, done)
            }
        }
    }

    private func goLive(_ c: NWConnection, pc: String, floats: Bool) {
        sinkLock.lock(); sink = c; inFlight = 0; self.floats = floats; sinkLock.unlock()
        post(run) { me in
            me.pcName = pc
            me.phase = .live
        }
        watch(c)
    }

    /// Clarus sends nothing more, so any end of the stream means the PC is gone.
    private func watch(_ c: NWConnection) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 512) { [weak self] _, _, complete, error in
            guard let self = self else { return }
            if error != nil || complete { self.lost(c) } else { self.watch(c) }
        }
    }

    /// Clarus is not listening yet, the Wi-Fi dropped or the cable was pulled: keep trying.
    private func lost(_ c: NWConnection) {
        guard active, conn === c else { return }
        c.cancel()
        conn = nil
        sinkLock.lock(); if sink === c { sink = nil }; inFlight = 0; sinkLock.unlock()
        let r = run
        post(r) { me in
            me.level = 0
            me.phase = .retrying
        }
        if useUsb { return }       // the listener waits for the next connection
        net.asyncAfter(deadline: .now() + 1) { [weak self] in
            guard let self = self, self.active, self.run == r, self.conn == nil else { return }
            self.dial()
        }
    }

    // MARK: Audio thread

    private func deliver(_ frame: [Float]) {
        sinkLock.lock()
        let target = sink
        let mute = silent
        let asFloats = floats
        let bytes = ClarusProtocol.frameBytes(floats: asFloats)
        let full = inFlight > 32 * 1024 * (asFloats ? 2 : 1)   // about a third of a second waiting: keep the delay short
        if target != nil && !full { inFlight += bytes }
        sinkLock.unlock()

        var loudest: Float = 0
        for s in frame {
            let a = abs(s)
            if a > loudest { loudest = a }
        }
        showLevel(mute ? 0 : min(loudest, 1))

        guard let c = target else { stalledSince = 0; return }
        let now = Date.timeIntervalSinceReferenceDate
        if full {
            // Nothing has gone out for 3 seconds: the Wi-Fi is gone
            if stalledSince == 0 { stalledSince = now }
            else if now - stalledSince > 3 { stalledSince = 0; net.async { [weak self] in self?.lost(c) } }
            return
        }
        stalledSince = 0
        let data: Data
        if mute {
            data = Data(count: bytes)
        } else if asFloats {
            // iPhones are little-endian, the order Clarus reads
            data = frame.withUnsafeBufferPointer { Data(buffer: $0) }
        } else {
            let shorts = frame.map { Int16(max(-32768, min(32767, ($0 * 32768).rounded()))) }
            data = shorts.withUnsafeBufferPointer { Data(buffer: $0) }
        }
        c.send(content: data, completion: .contentProcessed { [weak self] error in
            guard let self = self else { return }
            self.sinkLock.lock(); if self.sink === c { self.inFlight -= bytes }; self.sinkLock.unlock()
            if error != nil { self.lost(c) }
        })
    }

    private func showLevel(_ value: Float) {
        if value > peak { peak = value }
        let now = Date.timeIntervalSinceReferenceDate
        guard now - levelAt > 0.05 else { return }
        let shown = peak
        peak = 0
        levelAt = now
        DispatchQueue.main.async { [weak self] in
            guard let self = self, self.phase == .live else { return }
            self.level = shown
        }
    }
}
