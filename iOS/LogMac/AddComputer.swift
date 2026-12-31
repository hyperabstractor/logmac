import SwiftUI
import Network

struct AddComputer: View {
    let monitor: RemoteMonitor
    @Environment(\.dismiss) private var dismiss
    @Environment(\.scenePhase) private var phase
    @State private var address = ""
    @State private var attempt: PairingAttempt?
    private var trimmed: String { address.trimmingCharacters(in: .whitespacesAndNewlines) }

    private var target: PairingAttempt.Target? {
        guard !trimmed.isEmpty, !trimmed.contains("/"), !trimmed.contains(where: \.isWhitespace) else { return nil }
        let parts = trimmed.split(separator: ":", omittingEmptySubsequences: false)
        if parts.count == 1 { return .host(trimmed) }
        if parts.count > 2, IPv6Address(trimmed) != nil { return .host(trimmed) }
        guard parts.count == 2, !parts[0].isEmpty,
              let number = UInt16(parts[1]), number > 0, let port = NWEndpoint.Port(rawValue: number)
        else { return nil }
        return .host(String(parts[0]), port: port)
    }

    var body: some View {
        NavigationStack {
            Form {
                if let attempt {
                    Section(attempt.targetName) {
                        switch attempt.state {
                        case .connecting: ProgressView("Connecting…")
                        case .confirm(let code), .waiting(let code):
                            VStack(spacing: 20) {
                                Text("Check that both screens show the same code.")
                                Text(code).font(.system(.largeTitle, design: .monospaced).bold()).foregroundStyle(.blue)
                                if case .confirm = attempt.state {
                                    Button("Codes match · Pair") { attempt.confirm() }.buttonStyle(.borderedProminent)
                                } else {
                                    ProgressView("Confirm on the computer…")
                                }
                            }.multilineTextAlignment(.center).frame(maxWidth: .infinity).padding(.vertical)
                        case .failed(let error):
                            Text(error.message)
                            Button("Go back") { self.attempt = nil }
                        case .cancelled: Text("Pairing cancelled")
                        case .paired: Label("Paired", systemImage: "checkmark.circle.fill")
                        }
                    }
                } else {
                    Section {
                        ForEach(monitor.discovered) { machine in
                            Button { attempt = monitor.beginPairing(with: .discovered(machine)) } label: {
                                Label(machine.displayName, systemImage: "desktopcomputer")
                            }
                        }
                        if monitor.discovered.isEmpty {
                            HStack { ProgressView(); Text("Looking on your network…").foregroundStyle(.secondary) }
                        }
                    } header: { Text("Nearby") } footer: {
                        Text("On your Mac, open LogMac settings, turn on sharing and choose Pair new Mac. Allow local network access on this device for discovery.")
                    }
                    Section {
                        TextField("Hostname or IP address", text: $address)
                            .autocorrectionDisabled().textInputAutocapitalization(.never).keyboardType(.URL)
                        Button("Connect") { if let target { attempt = monitor.beginPairing(with: target) } }
                            .disabled(target == nil)
                    } header: { Text("Enter address") } footer: {
                        Text("Enter a local or Tailscale address. For Windows, open pairing in LogMac Companion first.")
                    }
                }
            }
            .navigationTitle("Add computer").navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() } } }
            .onChange(of: attempt?.state) { _, state in if state == .paired { dismiss() } }
            .onChange(of: phase) { _, state in if state == .background { attempt?.cancel(); attempt = nil } }
            .onDisappear { attempt?.cancel() }
        }
    }
}
