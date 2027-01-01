import SwiftUI

/// Show the routes that can actually send the packet, without assuming that offline means asleep.
struct PowerControls: View {
    let host: RemoteHost
    @State private var confirmingSleep = false

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            if host.canSleep && host.isConnected {
                Button("Sleep", systemImage: "moon") { confirmingSleep = true }
                    .accessibilityIdentifier("sleep-computer")
                    .alert("Sleep \(host.info.name)?", isPresented: $confirmingSleep) {
                        Button("Sleep", role: .destructive) { host.requestSleep() }
                        Button("Cancel", role: .cancel) {}
                    } message: {
                        Text(warning)
                    }
            } else if host.canWake {
                #if os(iOS)
                if host.wakeHelpers.isEmpty {
                    Label("To wake this computer, allow a paired Mac on its network to relay wake requests and keep it awake.", systemImage: "sunrise")
                        .font(.caption).foregroundStyle(.secondary)
                } else {
                    wakeMenu
                }
                #else
                wakeMenu
                #endif
            }
            if let message = host.powerMessage {
                Text(message).font(.caption).foregroundStyle(.secondary)
            }
        }
        .disabled(host.powerBusy)
        .fixedSize(horizontal: false, vertical: true)
    }

    private var wakeMenu: some View {
        Menu {
            #if os(macOS)
            Button("On this network") { host.wakeOnLAN() }
            #endif
            ForEach(host.wakeHelpers) { helper in
                Button("Via \(helper.info.name)") { host.requestWake(via: helper) }
            }
        } label: {
            Label("Wake", systemImage: "sunrise")
        }
        .accessibilityIdentifier("wake-computer")
    }

    private var warning: String {
        if host.wakeAddress == nil {
            return "This interrupts active work. No wake address is available. You may need physical access to wake it."
        }
        if host.wakeHelpers.isEmpty {
            return "This interrupts active work. No wake helper is online. You may need physical access to wake it."
        }
        return "This interrupts active work. Remote wake depends on network and hardware support."
    }
}
