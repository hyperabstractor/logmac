import SwiftUI

@main
@MainActor
struct LogMacApp: App {
    @State private var monitor: RemoteMonitor

    init() {
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--isolated-viewer-test") {
            let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
            _monitor = State(initialValue: RemoteMonitor(store: PairingStore(directory: folder)))
            return
        }
        #endif
        _monitor = State(initialValue: RemoteMonitor(store: PairingStore()))
    }
    @Environment(\.scenePhase) private var phase

    var body: some Scene {
        WindowGroup {
            Computers(monitor: monitor)
                .onChange(of: phase, initial: true) { _, new in
                    switch new {
                    case .active: monitor.start()
                    case .background: monitor.suspend()
                    default: break
                    }
                }
        }
    }
}

struct Computers: View {
    let monitor: RemoteMonitor
    @State private var pairing = false
    @State private var removing: RemoteHost?
    @Environment(\.dynamicTypeSize) private var type

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(alignment: .leading, spacing: 18) {
                    if monitor.hosts.isEmpty {
                        welcome
                    } else {
                        let live = monitor.hosts.filter(\.isConnected).count
                        HStack {
                            Image(systemName: "waveform.path.ecg").foregroundStyle(.blue)
                            Text("\(live) of \(monitor.hosts.count) online")
                            Spacer()
                            Text("Live stats").foregroundStyle(.secondary)
                        }.font(.subheadline.weight(.medium)).padding(.horizontal, 4)
                        LazyVGrid(columns: [GridItem(.adaptive(minimum: type.isAccessibilitySize ? 540 : 320), spacing: 16)], spacing: 16) {
                            ForEach(monitor.hosts) { host in
                                ComputerCard(host: host) { removing = host }
                            }
                        }
                    }
                }
                .frame(maxWidth: 1040)
                .padding()
                .frame(maxWidth: .infinity)
            }
            .background(Color(.systemGroupedBackground))
            .navigationTitle("LogMac")
            .toolbar {
                ToolbarItem(placement: .primaryAction) {
                    Button("Add computer", systemImage: "plus") { pairing = true }.accessibilityIdentifier("add-computer")
                }
            }
            .sheet(isPresented: $pairing) { AddComputer(monitor: monitor) }
            .alert("Remove \(removing?.info.name ?? "computer")?", isPresented: Binding(
                get: { removing != nil }, set: { if !$0 { removing = nil } }
            ), presenting: removing) { host in
                Button("Remove", role: .destructive) { monitor.remove(host) }
                Button("Cancel", role: .cancel) {}
            } message: { _ in
                Text("You’ll need to pair again to see its stats on this device.")
            }
        }
    }

    private var welcome: some View {
        VStack(spacing: 24) {
            VStack(spacing: 12) {
                Image(systemName: "desktopcomputer")
                    .font(.system(size: 58, weight: .medium))
                    .foregroundStyle(.blue)
                    .overlay(alignment: .bottomTrailing) {
                        Image(systemName: "waveform.path.ecg")
                            .font(.title3.bold()).foregroundStyle(.white)
                            .padding(7).background(.blue, in: Circle()).offset(x: 10, y: 4)
                    }.padding(.bottom, 8)
                Text("Add your first computer").font(.title2.bold())
                Text("See live system stats and find the apps using the most CPU and memory.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }.multilineTextAlignment(.center)
            VStack(alignment: .leading, spacing: 16) {
                Label("Open LogMac settings on your Mac.", systemImage: "1.circle.fill")
                Label("Turn on Share this Mac’s stats and choose Pair new Mac.", systemImage: "2.circle.fill")
                Label("Add the computer here and compare the codes on both screens.", systemImage: "3.circle.fill")
            }
            .labelStyle(.titleAndIcon).font(.subheadline).tint(.blue)
            .frame(maxWidth: .infinity, alignment: .leading).padding(20)
            .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 22))
            Button { pairing = true } label: {
                Label("Add computer", systemImage: "plus").font(.headline).frame(maxWidth: .infinity)
            }.buttonStyle(.borderedProminent).controlSize(.large)
        }.frame(maxWidth: 450).frame(maxWidth: .infinity).padding(.top, 30)
    }
}

struct ComputerCard: View {
    let host: RemoteHost
    let remove: () -> Void
    @Environment(\.dynamicTypeSize) private var type

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 12) {
                Image(systemName: host.info.product.contains("Book") ? "laptopcomputer" : "desktopcomputer")
                    .font(.title2).foregroundStyle(.blue)
                    .frame(width: 44, height: 44).background(.blue.opacity(0.10), in: RoundedRectangle(cornerRadius: 13))
                VStack(alignment: .leading, spacing: 3) {
                    Text(host.info.name).font(.headline)
                    Text(host.info.displayName).font(.caption).foregroundStyle(.secondary)
                }
                Spacer(minLength: 0)
                Menu {
                    Button("Remove computer", systemImage: "trash", role: .destructive, action: remove)
                } label: {
                    Image(systemName: "ellipsis").frame(width: 36, height: 44).contentShape(Rectangle())
                }.accessibilityLabel("Options for \(host.info.name)")
            }
            HStack {
                Circle().fill(host.isConnected ? Color.green : Color.secondary).frame(width: 8, height: 8)
                switch host.state {
                case .connected(let route): Text("Online · \(route.rawValue)")
                case .connecting: Text("Connecting…")
                case .offline: Text("Offline")
                case .unpaired: Text("Pairing revoked")
                }
                Spacer()
                if host.isConnected, let temp = host.stats?.cpuTemp, temp.isFinite {
                    Label("\(temp.formatted(.number.precision(.fractionLength(0)))) °C", systemImage: "thermometer.medium")
                        .foregroundStyle(Level.ofTemperature(temp) == .normal ? Color.secondary : Level.ofTemperature(temp).dotColor)
                }
            }.font(.subheadline).foregroundStyle(.secondary)
            Divider()
            if host.isConnected {
                if let stats = host.stats {
                    ForEach([Metric.cpu, .ram, .gpu, .ssd]) { metric in
                        if metric.hasProcessList && host.supportsProcesses {
                            NavigationLink {
                                ProcessScreen(host: host, initialMetric: metric)
                            } label: { reading(metric, stats: stats, opens: true) }
                            .buttonStyle(.plain).accessibilityIdentifier("open-" + metric.rawValue)
                        } else {
                            reading(metric, stats: stats, opens: false)
                        }
                    }
                } else { ProgressView("Waiting for stats…") }
            } else if host.state == .unpaired {
                Text("Add this computer again to reconnect.").foregroundStyle(.secondary)
            } else {
                if let date = host.lastSeen { Text("Last seen \(date, style: .relative) ago").foregroundStyle(.secondary) }
                Button("Reconnect") { host.connect() }.disabled(host.state == .connecting)
            }
            if host.canSleep || host.canWake || host.powerMessage != nil {
                PowerControls(host: host).buttonStyle(.bordered)
            }
        }
        .padding(18)
        .background(Color(.secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 24))
    }

    private func reading(_ metric: Metric, stats: RemoteStats, opens: Bool) -> some View {
        let value = stats.value(metric).flatMap { $0.isFinite && (0...100).contains($0) ? $0 : nil }
        let color = Level.of(value: value, threshold: metric.defaultThreshold, alerting: host.alerts.alerting.contains(metric)).barColor
        return VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 5) {
                Label(metric.title, systemImage: metric.symbol).font(.subheadline.weight(.medium))
                Spacer(minLength: 4)
                if !type.isAccessibilitySize {
                    if metric == .ram { capacity(stats.memUsed, stats.memTotal) }
                    if metric == .ssd { capacity(stats.diskUsed, stats.diskTotal) }
                }
                Text(value.map { "\(Int($0.rounded()))%" } ?? "—").font(.body.weight(.semibold)).monospacedDigit()
                if opens { Image(systemName: "chevron.right").font(.caption.bold()).foregroundStyle(.tertiary) }
            }
            ProgressView(value: value ?? 0, total: 100).tint(color).accessibilityHidden(true)
        }.frame(minHeight: 44).contentShape(Rectangle()).accessibilityElement(children: .combine)
    }

    private func capacity<T: BinaryInteger>(_ used: T, _ total: T) -> some View {
        Text("\((Double(used) / 1e9).formatted(.number.precision(.fractionLength(1)))) / \((Double(total) / 1e9).formatted(.number.precision(.fractionLength(0)))) GB")
            .font(.caption).foregroundStyle(.secondary).minimumScaleFactor(0.8)
    }
}
