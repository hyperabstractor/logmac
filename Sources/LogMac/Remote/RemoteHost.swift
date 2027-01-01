import Foundation
import Network
import Observation

/// A paired Mac this one watches. Keeps a connection open, preferring the LAN and falling back to Tailscale.
@MainActor
@Observable
final class RemoteHost: Identifiable {
    enum Route: String {
        case lan = "LAN"
        case tailscale = "Tailscale"
    }

    enum State: Equatable {
        case connecting
        case connected(Route)
        case offline
        /// The other Mac no longer accepts our token (it removed us).
        case unpaired
    }

    static let connectTimeout: TimeInterval = 5
    static let staleAfter: TimeInterval = 8
    static let maxRetryDelay: TimeInterval = 15

    let id: String
    private(set) var info: DeviceInfo
    private(set) var state: State = .connecting
    private(set) var stats: RemoteStats?
    private(set) var lastSeen: Date?
    private(set) var alerts = AlertTracker()
    private(set) var address: String?
    /// What the other Mac answers beyond stats (`RemoteProtocol.features`); empty for older builds.
    private(set) var features: Set<String> = []

    private(set) var canSleep = false
    private(set) var canRelay = false
    private(set) var wakeAddress: Data?
    private(set) var powerMessage: String?
    private(set) var powerBusy = false
    @ObservationIgnored private var lastStatus = Date.distantPast
    @ObservationIgnored private var pendingPower: (counter: UInt64, action: PowerAction, completion: (PowerReply.Result?) -> Void)?

    /// The open process list for this Mac, if any; receives verified replies.
    @ObservationIgnored weak var processSource: RemoteProcessSource?

    @ObservationIgnored weak var monitor: RemoteMonitor?
    @ObservationIgnored private let token: Data
    @ObservationIgnored let manualHost: String?
    @ObservationIgnored private let port: NWEndpoint.Port
    /// This connection's challenge, which signed requests and replies are bound to.
    @ObservationIgnored private var challenge = Data()
    @ObservationIgnored private var counter: UInt64 = 0
    @ObservationIgnored private var connection: LineConnection?
    @ObservationIgnored private var retry: DispatchWorkItem?
    @ObservationIgnored private var watchdog: Timer?
    @ObservationIgnored private var failures = 0
    @ObservationIgnored private var stopped = false

    init(_ paired: PairedHost, monitor: RemoteMonitor) {
        id = paired.info.id
        info = paired.info
        token = paired.token
        wakeAddress = paired.wakeAddress.flatMap { PowerAction.validAddress($0) ? $0 : nil }
        manualHost = paired.manualHost
        port = paired.port.flatMap(NWEndpoint.Port.init(rawValue:)) ?? RemoteProtocol.port
        self.monitor = monitor
    }

    var paired: PairedHost {
        PairedHost(info: info, token: token, manualHost: manualHost, port: port == RemoteProtocol.port ? nil : port.rawValue, wakeAddress: wakeAddress)
    }

    var supportsProcesses: Bool {
        isConnected && features.contains("processes")
    }

    var supportsQuit: Bool {
        isConnected && features.contains("quit")
    }

    /// Asks for the top processes; returns the request's counter, or nil when not connected.
    func requestProcesses(metric: Metric, grouped: Bool) -> UInt64? {
        guard supportsProcesses, let connection else { return nil }
        counter += 1
        connection.send(Message(type: .processes, counter: counter, metric: metric.rawValue, grouped: grouped))
        return counter
    }

    /// Sends a signed Quit or Force Quit; returns the request's counter, or nil when not connected.
    func requestQuit(_ entry: ProcessEntry, force: Bool) -> UInt64? {
        guard supportsQuit, let connection else { return nil }
        counter += 1
        connection.send(Message(
            type: .quit,
            proof: RequestSigning.quitProof(
                token: token, challenge: challenge, counter: counter,
                pid: entry.pid, startTime: entry.startTime, force: force),
            counter: counter,
            pid: entry.pid,
            startTime: entry.startTime,
            force: force
        ))
        return counter
    }

    var isConnected: Bool {
        if case .connected = state { return true }
        return false
    }

    func value(_ metric: Metric) -> Double? {
        isConnected ? stats?.value(metric) : nil
    }

    /// Opens Screen Sharing to this Mac over whichever route is working.
    var screenSharingURL: URL? {
        let host: String? = switch state {
        case .connected(.tailscale): address ?? info.tailscaleIP
        default: info.localHostName.map { "\($0).local" } ?? info.tailscaleIP ?? manualHost
        }
        return host.flatMap { URL(string: "vnc://\($0)") }
    }

    func connect() {
        guard connection == nil, !stopped else { return }
        retry?.cancel()
        attempt(routes()[...])
    }

    /// Called when the LAN view changes, e.g. the Mac just appeared on Bonjour.
    func networkChanged() {
        guard !isConnected, connection == nil, state != .unpaired else { return }
        failures = 0
        connect()
    }

    func resume() {
        guard state != .unpaired else { return }
        stopped = false
        failures = 0
        connect()
    }

    func stop() {
        stopped = true
        if state != .unpaired { state = .offline }
        stats = nil
        retry?.cancel()
        watchdog?.invalidate()
        connection?.close()
    }

    private func routes() -> [NWEndpoint] {
        var endpoints: [NWEndpoint] = []
        if let bonjour = monitor?.bonjourEndpoint(for: id) {
            endpoints.append(bonjour)
        }
        var hosts: [String] = []
        if let ip = info.tailscaleIP { hosts.append(ip) }
        if let manualHost, !hosts.contains(manualHost) { hosts.append(manualHost) }
        endpoints += hosts.map { .hostPort(host: NWEndpoint.Host($0), port: port) }
        return endpoints
    }

    private func attempt(_ remaining: ArraySlice<NWEndpoint>) {
        guard let endpoint = remaining.first else {
            if state != .unpaired { state = .offline }
            alerts = AlertTracker()
            scheduleRetry()
            return
        }

        let connection = LineConnection(to: endpoint)
        self.connection = connection
        var sentProof = false
        var authenticated = false

        let timeout = DispatchWorkItem { [weak connection] in connection?.close() }
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.connectTimeout, execute: timeout)

        connection.onMessage = { [weak self, weak connection] message in
            guard let self, let connection else { return }
            switch message.type {
            case .hello:
                // A different Mac answering at this address (e.g. a reused IP) isn't ours to talk to.
                guard !sentProof, message.id == self.id, let challenge = message.challenge,
                      challenge.count == PairingCrypto.length, let deviceID = self.monitor?.deviceID
                else { return connection.close() }
                // The counter keeps rising across connections, so an open process list never sees it go back.
                sentProof = true
                self.challenge = challenge
                connection.send(Message(
                    type: .auth, id: deviceID, proof: PairingCrypto.authProof(token: self.token, challenge: challenge)))

            case .welcome:
                guard sentProof, !authenticated, message.info == nil || message.info?.id == self.id
                else { return connection.close() }
                authenticated = true
                timeout.cancel()
                self.failures = 0
                self.address = connection.remoteAddress
                let onTailscale = self.address.map(DeviceInfo.isTailscale(address:)) ?? false
                self.state = .connected(onTailscale ? .tailscale : .lan)
                self.lastSeen = Date()
                if let info = message.info, info != self.info {
                    self.info = info
                    self.monitor?.persist(self)
                }
                self.features = Set(message.features ?? [])
                self.powerMessage = nil
                if !self.features.contains("power-v1") { self.clearWakeAddress() }
                self.refreshPower()
                self.startWatchdog()

            case .stats:
                guard authenticated, let stats = message.stats else { return }
                self.stats = stats
                if Date().timeIntervalSince(self.lastStatus) >= 6 { self.refreshPower() }
                self.lastSeen = Date()
                if let monitor = self.monitor {
                    self.alerts.update(values: stats.metricValues, threshold: monitor.threshold, now: Date())
                }

            case .processes:
                // Only a list signed with our token for this connection; anything else may have been altered.
                guard authenticated, let counter = message.counter, let payload = message.payload,
                      let proof = message.proof,
                      RequestSigning.isValidProcesses(
                          proof, token: self.token, challenge: self.challenge, counter: counter, payload: payload),
                      let entries = try? JSONDecoder().decode([ProcessEntry].self, from: payload)
                else { return }
                self.processSource?.receive(
                    counter: counter, entries: entries,
                    hasCPU: message.hasCPU ?? false, allowsQuit: message.allowsQuit ?? false)

            case .powerResult:
                if authenticated { self.receivePower(message) }

            case .quitResult:
                guard authenticated, let counter = message.counter else { return }
                self.processSource?.receiveQuitResult(counter: counter, outcome: message.outcome ?? .failed)

            case .error where message.reason == RejectReason.unauthorized:
                self.state = .unpaired
                self.clearWakeAddress()

            default:
                break
            }
        }

        connection.onClose = { [weak self] in
            guard let self else { return }
            timeout.cancel()
            self.connection = nil
            self.canSleep = false
            self.canRelay = false
            self.finishPower(nil)
            self.stats = nil
            self.processSource?.disconnected()
            self.watchdog?.invalidate()
            guard !self.stopped else { return }

            if self.state == .unpaired {
                self.alerts = AlertTracker()
            } else if authenticated {
                // Dropped after working, e.g. left home: reconnect over whatever route is available now.
                self.state = .connecting
                self.alerts = AlertTracker()
                DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [weak self] in self?.connect() }
            } else {
                self.attempt(remaining.dropFirst())
            }
        }
        connection.start()
    }

    private func scheduleRetry() {
        let delay = min(Self.maxRetryDelay, 2 * pow(2, Double(failures)))
        failures += 1
        let work = DispatchWorkItem { [weak self] in self?.connect() }
        retry = work
        DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
    }

    /// TCP can take minutes to notice a vanished peer (sleep, Wi-Fi change); stats stopping is a faster signal.
    private func startWatchdog() {
        watchdog?.invalidate()
        let timer = Timer(timeInterval: 2, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, let lastSeen = self.lastSeen else { return }
                if Date().timeIntervalSince(lastSeen) > Self.staleAfter { self.connection?.close() }
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        watchdog = timer
    }
}

extension RemoteHost {
    var canWake: Bool { !isConnected && state != .unpaired && wakeAddress != nil }

    var wakeHelpers: [RemoteHost] {
        monitor?.hosts.filter { $0.id != id && $0.isConnected && $0.canRelay } ?? []
    }

    private func clearWakeAddress() {
        guard wakeAddress != nil else { return }
        wakeAddress = nil
        monitor?.persist(self)
    }

    func refreshPower() {
        guard pendingPower == nil, features.contains("power-v1"), isConnected else { return }
        lastStatus = Date()
        sendPower(.status) { _ in }
    }

    func requestSleep() {
        guard isConnected, canSleep, !powerBusy else { return }
        powerMessage = "Requesting sleep…"
        powerBusy = true
        sendPower(.sleep) { [weak self] result in
            self?.powerBusy = false
            self?.powerMessage = Self.feedback(result, success: "Sleep requested.")
        }
    }

    func requestWake(via helper: RemoteHost) {
        guard canWake, let address = wakeAddress, !powerBusy,
              wakeHelpers.contains(where: { $0 === helper }) else { return }
        powerBusy = true
        powerMessage = "Sending wake request…"
        helper.sendPower(.wake(address)) { [weak self] result in
            guard let self else { return }
            self.powerBusy = false
            guard !self.isConnected else { return }
            self.powerMessage = Self.feedback(result, success: "Wake packet sent. Waiting for a connection…")
            if result == .accepted { self.networkChanged() }
        }
    }

    #if os(macOS)
    func wakeOnLAN() {
        guard canWake, !powerBusy, let address = wakeAddress else { return }
        let sent = PowerSystem.sendWake(address)
        powerMessage = sent ? "Wake packet sent. Waiting for a connection…" : "Couldn’t send a wake packet on this network."
        if sent { networkChanged() }
    }
    #endif

    private static func feedback(_ result: PowerReply.Result?, success: String) -> String {
        switch result {
        case .accepted: success
        case .failed: "The computer couldn’t perform this action."
        case .denied: "Permission was denied. Check LogMac on the computer."
        case .busy: "Try again in a few seconds."
        case nil: "No confirmation received. Check the computer’s status."
        }
    }

    private func sendPower(_ action: PowerAction, completion: @escaping (PowerReply.Result?) -> Void) {
        guard isConnected, features.contains("power-v1"), let connection else { return completion(nil) }
        // An explicit action may supersede a status poll, never another explicit action.
        if let pendingPower, pendingPower.action != .status { return completion(.busy) }
        counter += 1
        let number = counter
        pendingPower = (number, action, completion)
        let proof = RequestSigning.powerProof(token: token, challenge: challenge, counter: number,
                                              payload: action.payload, reply: false)
        connection.send(Message(type: .power, proof: proof, counter: number, payload: action.payload))
        DispatchQueue.main.asyncAfter(deadline: .now() + 5) { [weak self] in
            guard let self, self.pendingPower?.counter == number else { return }
            self.finishPower(nil)
        }
    }

    private func receivePower(_ message: Message) {
        guard let pendingPower, message.counter == pendingPower.counter,
              let payload = message.payload, let reply = PowerReply(payload: payload),
              let proof = message.proof, RequestSigning.isValidPower(proof, token: token, challenge: challenge,
                counter: pendingPower.counter, payload: payload, reply: true) else { return }
        canSleep = reply.canSleep
        canRelay = reply.canRelay
        if wakeAddress != reply.address {
            wakeAddress = reply.address
            monitor?.persist(self)
        }
        finishPower(reply.result)
    }

    private func finishPower(_ result: PowerReply.Result?) {
        let pending = pendingPower
        pendingPower = nil
        pending?.completion(result)
    }
}
