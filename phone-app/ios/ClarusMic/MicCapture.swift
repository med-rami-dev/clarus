import AVFoundation

/// Records the iPhone's mic and hands out 10 ms frames of 48 kHz mono sound as 32-bit floats.
/// iOS records in floats already, so nothing is rounded to 16 bits on the phone.
final class MicCapture {

    enum Failure: Error { case noInput, busy }

    /// Called on the audio thread with exactly 480 samples.
    var onFrame: (([Float]) -> Void)?
    /// Called on the main thread when a call or another app takes the mic (true)
    /// and when Clarus Mic has it back (false).
    var onPaused: ((Bool) -> Void)?

    private let engine = AVAudioEngine()
    private let outFormat = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: Double(ClarusProtocol.rate),
                                          channels: 1, interleaved: true)!
    private var converter: AVAudioConverter?
    private var pending: [Float] = []          // audio thread only
    private var phoneClean = false
    private(set) var running = false
    private var observers: [NSObjectProtocol] = []

    init() {
        let center = NotificationCenter.default
        observers.append(center.addObserver(forName: AVAudioSession.interruptionNotification, object: nil, queue: .main) { [weak self] note in
            self?.interrupted(note)
        })
        observers.append(center.addObserver(forName: AVAudioSession.mediaServicesWereResetNotification, object: nil, queue: .main) { [weak self] _ in
            guard let self = self, self.running else { return }
            self.teardown()
            try? self.start(phoneClean: self.phoneClean)
        })
        observers.append(center.addObserver(forName: .AVAudioEngineConfigurationChange, object: engine, queue: .main) { [weak self] _ in
            // The input changed (for example a headset was plugged in): set the tap up again
            guard let self = self, self.running else { return }
            self.teardown()
            try? self.start(phoneClean: self.phoneClean)
        })
    }

    deinit {
        observers.forEach { NotificationCenter.default.removeObserver($0) }
    }

    /// phoneClean: use the iPhone's own call processing (noise and echo reduction).
    /// Off, the sound is left plain so Clarus on the PC does the cleaning.
    func start(phoneClean: Bool) throws {
        if running { return }
        self.phoneClean = phoneClean
        let session = AVAudioSession.sharedInstance()
        try session.setCategory(.playAndRecord, mode: phoneClean ? .voiceChat : .measurement,
                                options: [.mixWithOthers, .defaultToSpeaker])
        try? session.setPreferredSampleRate(Double(ClarusProtocol.rate))
        try? session.setPreferredIOBufferDuration(0.01)
        try? session.setPreferredInputNumberOfChannels(1)
        do {
            try session.setActive(true)
        } catch {
            throw Failure.busy
        }

        let input = engine.inputNode
        try? input.setVoiceProcessingEnabled(phoneClean)
        let inFormat = input.outputFormat(forBus: 0)
        guard inFormat.sampleRate > 0, inFormat.channelCount > 0,
              let converter = AVAudioConverter(from: inFormat, to: outFormat) else { throw Failure.noInput }
        self.converter = converter
        pending.removeAll(keepingCapacity: true)

        input.installTap(onBus: 0, bufferSize: 1024, format: inFormat) { [weak self] buffer, _ in
            self?.convert(buffer)
        }
        engine.prepare()
        do {
            try engine.start()
        } catch {
            input.removeTap(onBus: 0)
            throw Failure.busy
        }
        running = true
    }

    func stop() {
        guard running else { return }
        teardown()
        try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
    }

    private func teardown() {
        running = false
        engine.inputNode.removeTap(onBus: 0)
        engine.stop()
        converter = nil
    }

    private func interrupted(_ note: Notification) {
        guard running,
              let raw = note.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt,
              let type = AVAudioSession.InterruptionType(rawValue: raw) else { return }
        switch type {
        case .began:
            onPaused?(true)
        case .ended:
            // Take the mic back, for example after a call
            teardown()
            do {
                try start(phoneClean: phoneClean)
                onPaused?(false)
            } catch {
                running = true          // try again when the app comes back to the front
            }
        @unknown default:
            break
        }
    }

    /// After an interruption that could not be ended right away.
    func resumeIfNeeded() {
        guard running, !engine.isRunning else { return }
        teardown()
        if (try? start(phoneClean: phoneClean)) != nil { onPaused?(false) }
    }

    // Audio thread
    private func convert(_ buffer: AVAudioPCMBuffer) {
        guard let converter = converter else { return }
        let ratio = outFormat.sampleRate / buffer.format.sampleRate
        let capacity = AVAudioFrameCount(Double(buffer.frameLength) * ratio + 64)
        guard let out = AVAudioPCMBuffer(pcmFormat: outFormat, frameCapacity: capacity) else { return }

        var fed = false
        var error: NSError?
        let status = converter.convert(to: out, error: &error) { _, inputStatus in
            if fed {
                inputStatus.pointee = .noDataNow
                return nil
            }
            fed = true
            inputStatus.pointee = .haveData
            return buffer
        }
        guard status != .error, out.frameLength > 0, let samples = out.floatChannelData else { return }
        pending.append(contentsOf: UnsafeBufferPointer(start: samples[0], count: Int(out.frameLength)))

        let frame = ClarusProtocol.frame
        var start = 0
        while pending.count - start >= frame {
            onFrame?(Array(pending[start..<start + frame]))
            start += frame
        }
        if start > 0 { pending.removeFirst(start) }
    }
}
