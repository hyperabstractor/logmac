import SwiftUI

struct ProcessScreen: View {
    let host: RemoteHost
    @State private var metric: Metric

    init(host: RemoteHost, initialMetric: Metric) {
        self.host = host
        _metric = State(initialValue: initialMetric)
    }

    var body: some View {
        VStack(spacing: 0) {
            Picker("Rank by", selection: $metric) {
                Text("CPU").tag(Metric.cpu)
                Text("Memory").tag(Metric.ram)
            }.pickerStyle(.segmented).padding()
            RankedProcesses(host: host, metric: metric).id(metric)
        }
        .background(Color(.systemGroupedBackground))
        .navigationTitle(host.info.name).navigationBarTitleDisplayMode(.inline)
    }
}

@MainActor
private struct RankedProcesses: View {
    let host: RemoteHost
    @State private var source: RemoteProcessSource
    @State private var selection: ProcessEntry?
    @State private var notice: String?
    @Environment(\.scenePhase) private var phase

    init(host: RemoteHost, metric: Metric) {
        self.host = host
        _source = State(initialValue: RemoteProcessSource(host: host, metric: metric))
    }

    var body: some View {
        @Bindable var model = source
        List {
            Section {
                Toggle("Group app helpers", isOn: $model.grouped)
            } footer: {
                if source.hasReply, let reason = source.quitUnavailableReason { Text(reason) }
            }
            if let feedback = notice ?? source.quitMessage ?? source.quitReceipt {
                Section { Text(feedback).font(.subheadline).foregroundStyle(.secondary) }
            }
            if let status = source.statusMessage {
                Text(status)
            } else if source.isMeasuring {
                ProgressView("Measuring…")
            } else {
                Section {
                    ForEach(source.top) { process in
                        HStack(spacing: 10) {
                            VStack(alignment: .leading, spacing: 4) {
                                Text(process.name).font(.body.weight(.medium)).lineLimit(2)
                                Text("PID \(String(process.pid))" + (process.count > 1 ? " · \(process.count) processes" : ""))
                                    .font(.caption).foregroundStyle(.secondary)
                            }
                            Spacer(minLength: 4)
                            Text(reading(process)).monospacedDigit().font(.subheadline.bold())
                            if source.quitUnavailableReason == nil && process.pid > 1 && process.startTime > 0 {
                                Button { selection = process } label: {
                                    Image(systemName: "xmark.circle").font(.title3).frame(width: 40, height: 44)
                                }.buttonStyle(.borderless).accessibilityLabel("Quit \(process.name)")
                            }
                        }
                    }
                    if source.top.isEmpty { Text("No processes reported.") }
                } header: { Text("Top processes by \(source.metric.title)") } footer: {
                    if source.metric == .cpu { Text("100% represents one CPU core.") }
                }
            }
        }
        .onAppear { source.start() }
        .onDisappear { source.stop() }
        .onChange(of: phase) { _, next in if next == .background { selection = nil } }
        .onChange(of: host.isConnected) { _, online in if !online { selection = nil } }
        .onChange(of: source.allowsQuit) { _, allowed in if !allowed { selection = nil } }
        .alert("Quit \(selection?.name ?? "app") on \(host.info.name)?", isPresented: Binding(
            get: { selection != nil }, set: { if !$0 { selection = nil } }
        ), presenting: selection) { process in
            Button("Quit", role: .destructive) {
                guard host.isConnected, source.quitUnavailableReason == nil,
                      source.top.contains(where: { $0.pid == process.pid && $0.startTime == process.startTime && $0.name == process.name })
                else { notice = "The process list changed. Check the current list and try again."; return }
                notice = nil
                source.quit(process, force: false)
            }
            Button("Cancel", role: .cancel) {}
        } message: { process in
            Text("This requests a normal quit for PID \(String(process.pid)). You may need to save work on that computer.")
        }
    }

    private func reading(_ process: ProcessEntry) -> String {
        if source.metric == .cpu { return process.cpu.formatted(.number.precision(.fractionLength(1))) + "%" }
        return ByteCountFormatter.string(fromByteCount: Int64(clamping: process.memory), countStyle: .memory)
    }
}
