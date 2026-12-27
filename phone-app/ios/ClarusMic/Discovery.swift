import Foundation
import Darwin

/// Finds PCs running Clarus on the same Wi-Fi.
///
/// Android sends one broadcast, but iOS only lets an app broadcast with a special
/// Apple permission (the multicast entitlement). So Clarus Mic asks every address
/// of the phone's own Wi-Fi network one by one instead, which needs no such
/// permission. iOS asks the user once to allow "Local Network" access for it.
final class Discovery {

    struct Pc: Identifiable, Equatable {
        let name: String
        let address: String
        let port: Int
        var id: String { address }
    }

    /// Called on the main thread with the PCs that answered lately.
    var onChange: (([Pc]) -> Void)?

    private let lock = NSLock()
    private var running = false
    private var generation = 0

    func start() {
        lock.lock()
        if running { lock.unlock(); return }
        running = true
        generation += 1
        let g = generation
        lock.unlock()
        let thread = Thread { [weak self] in self?.loop(g) }
        thread.name = "clarus-discovery"
        thread.start()
    }

    func stop() {
        lock.lock()
        running = false
        generation += 1
        lock.unlock()
    }

    private func alive(_ g: Int) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return running && generation == g
    }

    private func loop(_ g: Int) {
        var seen: [String: (pc: Pc, at: Date)] = [:]
        while alive(g) {
            let fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)
            if fd >= 0 {
                var on: Int32 = 1
                setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, socklen_t(MemoryLayout<Int32>.size))
                var wait = timeval(tv_sec: 0, tv_usec: 200_000)
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, socklen_t(MemoryLayout<timeval>.size))

                for target in Discovery.targets(Network.localIPv4()) where alive(g) {
                    Discovery.send(fd, to: target)
                }

                let until = Date().addingTimeInterval(1.5)
                var buffer = [UInt8](repeating: 0, count: 512)
                let capacity = buffer.count
                while alive(g) && Date() < until {
                    var from = sockaddr_in()
                    var length = socklen_t(MemoryLayout<sockaddr_in>.size)
                    let got: Int = buffer.withUnsafeMutableBytes { bytes in
                        withUnsafeMutablePointer(to: &from) { p in
                            p.withMemoryRebound(to: sockaddr.self, capacity: 1) { sa in
                                recvfrom(fd, bytes.baseAddress, capacity, 0, sa, &length)
                            }
                        }
                    }
                    guard got > 0, let here = ClarusProtocol.parseHere(Data(buffer[0..<got])) else { continue }
                    let address = Network.text(from.sin_addr)
                    let name = here.name.isEmpty ? address : here.name
                    seen[address] = (Pc(name: name, address: address, port: here.port), Date())
                }
                close(fd)
            }

            // Forget PCs that stopped answering
            let now = Date()
            seen = seen.filter { now.timeIntervalSince($0.value.at) < 7 }
            let list = seen.values.map { $0.pc }.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
            DispatchQueue.main.async { [weak self] in
                guard let self = self, self.alive(g) else { return }
                self.onChange?(list)
            }

            for _ in 0..<10 where alive(g) { usleep(200_000) }
        }
    }

    /// Every address to ask: each host of the phone's Wi-Fi network, plus its
    /// broadcast address in case iOS lets it through.
    static func targets(_ networks: [(address: UInt32, mask: UInt32)]) -> [UInt32] {
        var out: [UInt32] = []
        var done = Set<UInt32>()
        for n in networks {
            for host in sweep(ip: n.address, mask: n.mask) where done.insert(host).inserted {
                out.append(host)
            }
        }
        return out
    }

    /// The hosts of one network. A big network (more than about 1000 addresses)
    /// is cut down to the 254 addresses around the phone.
    static func sweep(ip: UInt32, mask: UInt32) -> [UInt32] {
        var m = mask
        if m.leadingZeroBitCount != 0 || m.nonzeroBitCount < 22 { m = 0xFFFF_FF00 }
        if m.nonzeroBitCount > 30 { return [] }
        let net = ip & m
        let broadcast = net | ~m
        var out: [UInt32] = []
        var h = net &+ 1
        while h < broadcast {
            if h != ip { out.append(h) }
            h &+= 1
        }
        out.append(broadcast)
        return out
    }

    private static func send(_ fd: Int32, to host: UInt32) {
        var a = sockaddr_in()
        a.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        a.sin_family = sa_family_t(AF_INET)
        a.sin_port = ClarusProtocol.discoveryPort.bigEndian
        a.sin_addr = in_addr(s_addr: host.bigEndian)
        let ask = ClarusProtocol.discoverAsk
        _ = ask.withUnsafeBytes { bytes in
            withUnsafePointer(to: &a) { p in
                p.withMemoryRebound(to: sockaddr.self, capacity: 1) { sa in
                    sendto(fd, bytes.baseAddress, bytes.count, 0, sa, socklen_t(MemoryLayout<sockaddr_in>.size))
                }
            }
        }
    }
}

/// The phone's own Wi-Fi addresses.
enum Network {
    /// IPv4 address and netmask of each Wi-Fi or hotspot interface that is up,
    /// most significant byte first. Mobile data (pdp_ip) is left out.
    static func localIPv4() -> [(address: UInt32, mask: UInt32)] {
        var result: [(address: UInt32, mask: UInt32)] = []
        var list: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&list) == 0, let first = list else { return [] }
        defer { freeifaddrs(list) }
        for p in sequence(first: first, next: { $0.pointee.ifa_next }) {
            let i = p.pointee
            guard let addr = i.ifa_addr, let mask = i.ifa_netmask,
                  addr.pointee.sa_family == sa_family_t(AF_INET) else { continue }
            let name = String(cString: i.ifa_name)
            guard name.hasPrefix("en") || name.hasPrefix("bridge") else { continue }
            let flags = i.ifa_flags
            guard flags & UInt32(IFF_UP) != 0, flags & UInt32(IFF_LOOPBACK) == 0 else { continue }
            let ip = addr.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { UInt32(bigEndian: $0.pointee.sin_addr.s_addr) }
            let m = mask.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { UInt32(bigEndian: $0.pointee.sin_addr.s_addr) }
            if ip >> 16 == 0xA9FE { continue }     // 169.254.x.x: no real network yet
            result.append((ip, m))
        }
        return result
    }

    static func text(_ address: in_addr) -> String {
        var a = address
        var out = [CChar](repeating: 0, count: Int(INET_ADDRSTRLEN))
        let size = socklen_t(out.count)
        _ = inet_ntop(AF_INET, &a, &out, size)
        return String(cString: out)
    }
}
