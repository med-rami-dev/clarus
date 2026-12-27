import Foundation

/// The way Clarus Mic talks to Clarus on the PC. It is the same as the Android
/// app and the Clarus engine (engine/Source/PhoneMic.h):
///
///   phone -> PC  {"clarus":1,"name":"iPhone","code":"4821","rate":48000}\n
///   PC -> phone  {"ok":true,"pc":"DESKTOP-1","format":"f32"}\n   or {"ok":false,"reason":"code"}\n
///   phone -> PC  mono samples at 48 kHz, 10 ms at a time: 32-bit little-endian floats
///                when the reply says "format":"f32", otherwise 16-bit little-endian.
///
/// Since Clarus Mic 1.3 the hello also says "formats":["f32","s16"]. Clarus 1.5.21 and
/// newer answer "format":"f32"; older Clarus answers without "format", so the phone
/// sends 16-bit and still works.
///
/// Finding PCs: the phone sends {"clarus":"discover","v":1} to UDP port 47810 and
/// every Clarus with "Let my phone connect" on answers {"clarus":"here","name":...}.
enum ClarusProtocol {
    static let micPort: UInt16 = 47811
    static let discoveryPort: UInt16 = 47810
    /// Over USB the PC connects to this port on the iPhone through Apple's usbmux
    /// (iproxy, run by Clarus), and Clarus passes it on to its own port 47811.
    static let usbPort: UInt16 = 47813
    static let rate = 48000
    static let frame = 480                       // 10 ms
    /// Bytes in one 10 ms frame: 4 per sample as floats, 2 as 16-bit.
    static func frameBytes(floats: Bool) -> Int { frame * (floats ? 4 : 2) }

    static func hello(name: String, code: String) -> Data {
        let fields: [String: Any] = ["clarus": 1, "name": String(name.prefix(60)), "code": code, "rate": rate,
                                     "formats": ["f32", "s16"]]
        var data = (try? JSONSerialization.data(withJSONObject: fields, options: [.withoutEscapingSlashes])) ?? Data()
        data.append(0x0A)
        return data
    }

    enum Reply: Equatable {
        case ok(pc: String, floats: Bool)
        case wrongCode
        case refused
    }

    static func parseReply(_ line: Data) -> Reply {
        guard let o = (try? JSONSerialization.jsonObject(with: line)) as? [String: Any] else { return .refused }
        if (o["ok"] as? Bool) == true { return .ok(pc: o["pc"] as? String ?? "", floats: (o["format"] as? String) == "f32") }
        return (o["reason"] as? String) == "code" ? .wrongCode : .refused
    }

    static let discoverAsk = Data(#"{"clarus":"discover","v":1}"#.utf8)

    static func parseHere(_ data: Data) -> (name: String, port: Int)? {
        guard let o = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              (o["clarus"] as? String) == "here" else { return nil }
        let port = (o["port"] as? NSNumber)?.intValue ?? Int(micPort)
        return (o["name"] as? String ?? "", port)
    }
}

/// What the QR code on Clarus's Phone mic page holds:
///   clarusmic://connect?host=192.168.1.20,10.0.0.5&code=4821&name=DESKTOP-1
/// The phone camera opens Clarus Mic with it too, because the app owns clarusmic://.
struct PairLink: Equatable {
    var hosts: [String]
    var code: String
    var name: String
    var port: Int

    static func parse(_ text: String) -> PairLink? {
        guard let parts = URLComponents(string: text.trimmingCharacters(in: .whitespacesAndNewlines)),
              parts.scheme?.lowercased() == "clarusmic" else { return nil }
        var fields: [String: String] = [:]
        for item in parts.queryItems ?? [] { fields[item.name] = item.value ?? "" }
        let hosts = (fields["host"] ?? "").split(separator: ",")
            .map { $0.trimmingCharacters(in: .whitespaces) }
            .filter { isIPv4($0) }
        let code = (fields["code"] ?? "").trimmingCharacters(in: .whitespaces)
        guard !hosts.isEmpty, code.count == 4, code.allSatisfy({ $0.isASCII && $0.isNumber }) else { return nil }
        let port = Int(fields["port"] ?? "") ?? Int(ClarusProtocol.micPort)
        return PairLink(hosts: hosts, code: code, name: String((fields["name"] ?? "").prefix(60)), port: port)
    }

    /// The PC address on the same network as the phone, or the first one.
    func bestHost(phone: [(address: UInt32, mask: UInt32)]) -> String {
        for host in hosts {
            guard let h = PairLink.number(host) else { continue }
            if phone.contains(where: { $0.mask != 0 && ($0.address & $0.mask) == (h & $0.mask) }) { return host }
        }
        return hosts[0]
    }

    static func isIPv4(_ s: String) -> Bool { number(s) != nil }

    /// "192.168.1.20" as a number, most significant byte first.
    static func number(_ s: String) -> UInt32? {
        let parts = s.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 4 else { return nil }
        var n: UInt32 = 0
        for p in parts {
            guard !p.isEmpty, p.count <= 3, let v = UInt32(p), v <= 255 else { return nil }
            n = n << 8 | v
        }
        return n
    }
}
