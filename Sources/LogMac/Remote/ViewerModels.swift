import Foundation
import SwiftUI

enum Metric: String, CaseIterable, Identifiable {
    case cpu, gpu, ram, ssd

    var id: String { rawValue }

    /// Single letter under each menu bar bar.
    var letter: String {
        switch self {
        case .cpu: "C"
        case .gpu: "G"
        case .ram: "R"
        case .ssd: "S"
        }
    }

    var label: String {
        switch self {
        case .cpu: "CPU"
        case .gpu: "GPU"
        case .ram: "RAM"
        case .ssd: "SSD"
        }
    }

    var title: String {
        switch self {
        case .cpu: "CPU"
        case .gpu: "GPU"
        case .ram: "Memory"
        case .ssd: "Disk"
        }
    }

    var symbol: String {
        switch self {
        case .cpu: "cpu"
        case .gpu: "cube.transparent"
        case .ram: "memorychip"
        case .ssd: "internaldrive"
        }
    }

    /// Whether clicking the metric opens a per-process breakdown.
    var hasProcessList: Bool {
        self == .cpu || self == .ram
    }

    var defaultThreshold: Double {
        switch self {
        case .cpu, .gpu, .ram: 85
        case .ssd: 90
        }
    }
}

struct Snapshot {
    /// Utilization per metric, 0–100.
    var values: [Metric: Double] = [:]
    /// Temperatures in °C.
    var cpuTemp: Double?
    var gpuTemp: Double?
    var hottestTemp: Double?
    var memUsed: UInt64 = 0
    var memTotal: UInt64 = 0
    var diskUsed: Int64 = 0
    var diskTotal: Int64 = 0
    /// Bytes per second.
    var netIn: Double = 0
    var netOut: Double = 0
}

enum Level {
    case normal, warm, alert

    /// Metrics within this many points of their threshold show as "warm".
    static let warmBand: Double = 15
    /// CPU temperature bands, in °C.
    static let tempWarm: Double = 80
    static let tempHot: Double = 95

    var dotColor: Color {
        switch self {
        case .normal: .green
        case .warm: .orange
        case .alert: .red
        }
    }

    var barColor: Color {
        switch self {
        case .normal: .blue
        case .warm: .orange
        case .alert: .red
        }
    }

    static func of(value: Double?, threshold: Double, alerting: Bool) -> Level {
        if alerting { return .alert }
        guard let value else { return .normal }
        return value >= threshold - warmBand ? .warm : .normal
    }

    static func ofTemperature(_ celsius: Double?) -> Level {
        guard let celsius else { return .normal }
        if celsius >= tempHot { return .alert }
        if celsius >= tempWarm { return .warm }
        return .normal
    }
}

/// Debounced threshold alerts: a metric must stay over its threshold before alerting,
/// and clearly below it before the alert clears, so the menu bar doesn't flicker.
struct AlertTracker {
    /// A metric must stay above its threshold this long before the menu bar expands.
    static let engageDelay: TimeInterval = 3
    /// And below (threshold - hysteresis) this long before it collapses again.
    static let releaseDelay: TimeInterval = 8
    static let hysteresis: Double = 5

    private(set) var alerting: Set<Metric> = []
    private var aboveSince: [Metric: Date] = [:]
    private var belowSince: [Metric: Date] = [:]

    mutating func update(values: [Metric: Double], threshold: (Metric) -> Double, now: Date) {
        for metric in Metric.allCases {
            guard let value = values[metric] else { continue }
            let limit = threshold(metric)

            if alerting.contains(metric) {
                if value < limit - Self.hysteresis {
                    let since = belowSince[metric] ?? now
                    belowSince[metric] = since
                    if now.timeIntervalSince(since) >= Self.releaseDelay {
                        alerting.remove(metric)
                        belowSince[metric] = nil
                    }
                } else {
                    belowSince[metric] = nil
                }
            } else if value >= limit {
                let since = aboveSince[metric] ?? now
                aboveSince[metric] = since
                // Disk usage moves slowly, so there's no point debouncing it.
                let delay = metric == .ssd ? 0 : Self.engageDelay
                if now.timeIntervalSince(since) >= delay {
                    alerting.insert(metric)
                    aboveSince[metric] = nil
                }
            } else {
                aboveSince[metric] = nil
            }
        }
    }
}

/// One row of a process list. Codable so a paired Mac can send its list over the network.
struct ProcessEntry: Identifiable, Equatable, Codable {
    let id: String
    let name: String
    /// The process this row stands for: its icon, and what Quit acts on (the app, for grouped helpers).
    let pid: pid_t
    let path: String?
    /// When `pid` started, so Quit can tell if the pid now belongs to a different process.
    var startTime: UInt64 = 0
    /// For apps; lets another Mac show the right icon.
    var bundleID: String?
    /// Percent of one core, like Activity Monitor, so it can exceed 100.
    var cpu: Double
    /// Physical footprint in bytes, Activity Monitor's "Memory" column.
    var memory: UInt64
    /// Number of processes folded into this row.
    var count: Int

    /// The largest entries by CPU or memory.
    static func top(_ entries: [ProcessEntry], by metric: Metric, limit: Int) -> [ProcessEntry] {
        let sorted = metric == .cpu
            ? entries.sorted { $0.cpu > $1.cpu }
            : entries.sorted { $0.memory > $1.memory }
        return Array(sorted.prefix(limit))
    }
}

/// What happened to a Quit or Force Quit request. Raw values go over the network.
enum QuitOutcome: String, Codable {
    case done
    /// The process had already exited, or its pid now belongs to a different process.
    case gone
    case protected
    case notAllowed = "not-allowed"
    case failed
}

/// Where a process list comes from: this Mac, or a paired Mac over the network.
@MainActor
protocol ProcessSource: AnyObject {
    var top: [ProcessEntry] { get }
    /// True until there's something meaningful to show (CPU needs two samples).
    var isMeasuring: Bool { get }
    var grouped: Bool { get set }
    /// Shown instead of the list, e.g. when the other Mac isn't connected.
    var statusMessage: String? { get }
    /// Why Quit isn't available, or nil when it is.
    var quitUnavailableReason: String? { get }
    /// The outcome of the last Quit, when it didn't simply work.
    var quitMessage: String? { get }
    /// Whether rows come from another Mac, so icons are looked up by bundle ID instead of pid.
    var isRemote: Bool { get }
    func quit(_ entry: ProcessEntry, force: Bool)
}

extension QuitOutcome {
    /// Feedback for an outcome other than `.done`.
    func message(for name: String, on host: String? = nil) -> String? {
        switch self {
        case .done: nil
        case .gone: "\(name) had already quit."
        case .protected: "\(name) can't be quit from here."
        case .notAllowed: "\(host ?? "That Mac") doesn't allow this device to quit apps. Turn it on in LogMac settings there."
        case .failed: "Couldn't quit \(name)."
        }
    }
}
