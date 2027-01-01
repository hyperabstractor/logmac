import Darwin
import Foundation
import IOKit.pwr_mgt
import SystemConfiguration

/// OS operations are injected into the server so loopback tests never sleep a real Mac.
struct PowerSystem {
    var address: () -> Data?
    var sleep: () -> Bool
    var wake: (Data) -> Bool

    static let live = PowerSystem(address: { interface()?.address }, sleep: {
        let connection = IOPMFindPowerManagement(kIOMainPortDefault)
        guard connection != 0 else { return false }
        defer { IOServiceClose(connection) }
        return IOPMSleepSystem(connection) == kIOReturnSuccess
    }, wake: sendWake)

    static func packet(_ address: Data) -> Data? {
        guard PowerAction.validAddress(address) else { return nil }
        var data = Data(repeating: 0xff, count: 6)
        for _ in 0..<16 { data.append(address) }
        return data
    }

    /// Use the primary physical LAN. Never accept a destination, port or interface from a peer.
    private static func interface() -> (address: Data, broadcast: sockaddr_in)? {
        guard let state = SCDynamicStoreCopyValue(nil, "State:/Network/Global/IPv4" as CFString) as? [String: Any],
              let name = state["PrimaryInterface"] as? String, name.hasPrefix("en") else { return nil }
        var list: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&list) == 0, let first = list else { return nil }
        defer { freeifaddrs(first) }
        var address: Data?
        var broadcast: sockaddr_in?
        for item in sequence(first: first, next: { $0.pointee.ifa_next }) {
            let entry = item.pointee
            guard String(cString: entry.ifa_name) == name, let addr = entry.ifa_addr,
                  entry.ifa_flags & UInt32(IFF_UP) != 0 else { continue }
            switch Int32(addr.pointee.sa_family) {
            case AF_LINK:
                let link = UnsafeRawPointer(addr).assumingMemoryBound(to: sockaddr_dl.self)
                let offset = MemoryLayout<sockaddr_dl>.offset(of: \.sdl_data)! + Int(link.pointee.sdl_nlen)
                guard link.pointee.sdl_alen == 6, offset + 6 <= Int(link.pointee.sdl_len) else { continue }
                address = Data(bytes: UnsafeRawPointer(addr).advanced(by: offset), count: 6)
            case AF_INET:
                guard entry.ifa_flags & UInt32(IFF_BROADCAST) != 0, let dst = entry.ifa_dstaddr else { continue }
                broadcast = dst.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { $0.pointee }
            default: break
            }
        }
        guard let address, PowerAction.validAddress(address), let broadcast else { return nil }
        return (address, broadcast)
    }

    static func sendWake(_ address: Data) -> Bool {
        guard let packet = packet(address), var destination = interface()?.broadcast else { return false }
        let fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)
        guard fd >= 0 else { return false }
        defer { close(fd) }
        var enabled: Int32 = 1
        guard setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &enabled, socklen_t(MemoryLayout.size(ofValue: enabled))) == 0 else { return false }
        destination.sin_port = UInt16(9).bigEndian
        return withUnsafePointer(to: &destination) { pointer in
            pointer.withMemoryRebound(to: sockaddr.self, capacity: 1) { target in
                packet.withUnsafeBytes { bytes in
                    sendto(fd, bytes.baseAddress, bytes.count, 0, target, socklen_t(MemoryLayout<sockaddr_in>.size)) == bytes.count
                }
            }
        }
    }
}
