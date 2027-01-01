import Foundation

/// A Mac allowed to watch this one.
struct PairedViewer: Codable, Identifiable {
    var id: String
    var name: String
    var token: Data
    var pairedAt: Date
    /// Whether this viewer may quit processes here. Optional so pairings saved before it decode; nil means no.
    var allowsQuit: Bool?
    var allowsPower: Bool?
    var allowsWakeRelay: Bool?
}

/// A Mac this one watches.
struct PairedHost: Codable {
    var info: DeviceInfo
    var token: Data
    /// Tailscale name or IP typed in when pairing, if any.
    var manualHost: String?
    /// Port for `manualHost`, when not the default (the self-test uses a loopback port).
    var port: UInt16?
    /// Cached only from a signed reply, so wake remains available while the host is offline.
    var wakeAddress: Data?
}

struct PairingData: Codable {
    var deviceID: String
    var viewers: [PairedViewer] = []
    var hosts: [PairedHost] = []
}

/// Persists this Mac's ID and pairings to a user-only JSON file in Application Support.
@MainActor
final class PairingStore {
    private(set) var data: PairingData
    private let url: URL

    init(directory: URL? = nil) {
        let dir = directory
            ?? ProcessInfo.processInfo.environment["LOGMAC_DATA_DIR"].map { URL(fileURLWithPath: $0) }
            ?? FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("LogMac")
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        url = dir.appendingPathComponent("pairings.json")

        if let raw = try? Data(contentsOf: url), let decoded = try? JSONDecoder().decode(PairingData.self, from: raw) {
            data = decoded
        } else {
            data = PairingData(deviceID: UUID().uuidString)
            save()
        }
    }

    func update(_ change: (inout PairingData) -> Void) {
        change(&data)
        save()
    }

    /// Never show a successful change to a power grant until it survives a restart.
    func savePermission(_ change: (inout PairingData) -> Void) -> Bool {
        var next = data
        change(&next)
        guard save(next) else { return false }
        data = next
        return true
    }

    @discardableResult
    private func save(_ candidate: PairingData? = nil) -> Bool {
        guard let raw = try? JSONEncoder().encode(candidate ?? data) else { return false }
        #if os(iOS)
        do { try raw.write(to: url, options: [.atomic, .completeFileProtection]) } catch { return false }
        var protectedURL = url
        var flags = URLResourceValues()
        flags.isExcludedFromBackup = true
        try? protectedURL.setResourceValues(flags)
        #else
        do { try raw.write(to: url, options: .atomic) } catch { return false }
        #endif
        try? FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: url.path)
        return true
    }
}
