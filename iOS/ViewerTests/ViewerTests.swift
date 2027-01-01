import CryptoKit
import Network
import XCTest

/// A loopback-only peer. Never samples or sends a signal to a real process.
private final class Fixture {
    let listener: NWListener
    private var token = Data()
    private let key = Curve25519.KeyAgreement.PrivateKey()
    private let nonce = Data((0..<32).map { _ in UInt8.random(in: 0...255) })
    private var code: String?
    var comparison: String? { queue.sync { code } }
    let canQuit: Bool
    var onSleep: (() -> Void)?
    var onWake: (() -> Void)?
    var id: String { onWake == nil ? "test" : "helper" }
    var name: String { onWake == nil ? "Studio" : "Helper" }
    let onQuit: () -> Void
    private var connection: NWConnection?
    private var buffer = Data()
    private let challenge = Data(repeating: 7, count: 32)
    private let queue = DispatchQueue(label: "viewer.loopback")

    init(canQuit: Bool, onQuit: @escaping () -> Void) throws {
        self.canQuit = canQuit
        self.onQuit = onQuit
        let parameters = NWParameters.tcp
        parameters.requiredLocalEndpoint = .hostPort(host: "127.0.0.1", port: .any)
        listener = try NWListener(using: parameters)
    }

    func start(_ ready: XCTestExpectation) {
        listener.stateUpdateHandler = { state in if case .ready = state { ready.fulfill() } }
        listener.newConnectionHandler = { [weak self] c in
            guard let self else { return }
            self.connection = c
            self.buffer = Data()
            c.start(queue: self.queue)
            let server = self.key.publicKey.rawRepresentation
            self.send(["type":"hello", "id":self.id, "challenge":self.challenge.base64EncodedString(),
                       "publicKey":server.base64EncodedString(),
                       "commit":Data(SHA256.hash(data: server + self.nonce)).base64EncodedString()])
            self.read(c)
        }
        listener.start(queue: queue)
    }

    func stop() { listener.cancel(); connection?.cancel() }

    private func send(_ message: [String:Any]) {
        let bytes = try! JSONSerialization.data(withJSONObject: message) + Data([10])
        connection?.send(content: bytes, completion: .idempotent)
    }

    private func read(_ c: NWConnection) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 65536) { [weak self] bytes, _, ended, error in
            guard let self, c === self.connection, error == nil else { return }
            if let bytes { self.buffer.append(bytes) }
            while let i = self.buffer.firstIndex(of: 10) {
                let row = self.buffer.prefix(upTo: i)
                self.buffer.removeSubrange(...i)
                self.handle(try! JSONSerialization.jsonObject(with: row) as! [String:Any])
            }
            if !ended { self.read(c) }
        }
    }

    private func signature(_ data: Data) -> String {
        Data(HMAC<SHA256>.authenticationCode(for: data, using: SymmetricKey(data: token))).base64EncodedString()
    }

    private func handle(_ message: [String:Any]) {
        func encoded(_ number: UInt64) -> Data { withUnsafeBytes(of: number.bigEndian) { Data($0) } }
        let counter = (message["counter"] as? NSNumber)?.uint64Value ?? 0
        switch message["type"] as? String {
        case "pair":
            let pub = Data(base64Encoded: message["publicKey"] as! String)!
            let clientNonce = Data(base64Encoded: message["nonce"] as! String)!
            let peer = try! Curve25519.KeyAgreement.PublicKey(rawRepresentation: pub)
            let secret = try! key.sharedSecretFromKeyAgreement(with: peer)
            let derived = secret.hkdfDerivedSymmetricKey(using: SHA256.self, salt: challenge + clientNonce + nonce,
                                                         sharedInfo: Data("logmac-pairing".utf8), outputByteCount: 32)
            token = derived.withUnsafeBytes { Data($0) }
            let digest = SHA256.hash(data: pub + key.publicKey.rawRepresentation + clientNonce + nonce)
            let number = digest.prefix(4).reduce(0) { ($0 << 8) | Int($1) } % 1_000_000
            code = String(format: "%03d %03d", number / 1000, number % 1000)
            send(["type":"reveal","nonce":nonce.base64EncodedString()])
        case "confirm":
            send(["type":"confirm"])
            send(["type":"welcome","info":["id":self.id,"name":self.name,"product":"Mac mini","chip":"M4"]])
        case "auth":
            XCTAssertEqual(message["proof"] as? String, signature(challenge))
            send(["type":"welcome","features":["processes","quit","power-v1"]])
            stats()
        case "power":
            let action = Data(base64Encoded: message["payload"] as! String)!
            XCTAssertEqual(message["proof"] as? String,
                           signature(Data("logmac-power".utf8) + challenge + encoded(counter) + action))
            if action.first == 2 {
                XCTAssertNotNil(onWake)
                XCTAssertEqual(action, Data([2, 2, 1, 2, 3, 4, 5]))
                onWake?()
            } else if action == Data([1]) {
                XCTAssertNotNil(onSleep)
                onSleep?()
            } else { XCTAssertEqual(action, Data([0])) }
            let bytes = onSleep == nil ? Data([0, onWake == nil ? 0 : 2]) : Data([0, 1, 2, 1, 2, 3, 4, 5])
            let proof = signature(Data("logmac-power-result".utf8) + challenge + encoded(counter) + bytes)
            send(["type":"powerResult","counter":counter,"proof":proof,"payload":bytes.base64EncodedString()])
        case "processes":
            stats()
            let payload = Data(#"[{"id":"case","name":"Test Editor","pid":42,"startTime":150,"cpu":28.5,"memory":104857600,"count":1}]"#.utf8)
            let mac = signature(Data("logmac-processes".utf8) + challenge + encoded(counter) + payload)
            send(["type":"processes","counter":counter,"proof":mac,"payload":payload.base64EncodedString(),"hasCPU":true,"allowsQuit":canQuit])
        case "quit":
            XCTAssertTrue(canQuit)
            XCTAssertEqual(message["pid"] as? Int,42)
            XCTAssertEqual(message["startTime"] as? Int,150)
            XCTAssertEqual(message["force"] as? Bool,false)
            let data = Data("logmac-quit".utf8) + challenge + encoded(counter) + encoded(42) + encoded(150) + Data([0])
            XCTAssertEqual(message["proof"] as? String,signature(data))
            onQuit()
            send(["type":"quitResult","counter":counter,"outcome":"done"])
        default: XCTFail("Unexpected message")
        }
    }

    private func stats() {
        let stats: [String:Any] = ["values":["cpu":30,"ram":54,"gpu":18,"ssd":64],"memUsed":8600000000,"memTotal":16000000000,"diskUsed":320000000000,"diskTotal":500000000000,"cpuTemp":41]
        send(["type":"stats","stats":stats])
    }
}

final class ViewerTests: XCTestCase {
    @MainActor
    func testInspectAndQuit() throws { try exercise(canQuit: true) }
    @MainActor
    func testReadOnly() throws { try exercise(canQuit: false) }

    @MainActor
    private func pair(_ peer: Fixture, in app: XCUIApplication) throws {
        app.buttons["add-computer"].tap()
        let address = app.textFields["Hostname or IP address"]
        XCTAssertTrue(address.waitForExistence(timeout: 5))
        address.tap()
        address.typeText("127.0.0.1:" + String(try XCTUnwrap(peer.listener.port).rawValue))
        app.buttons["Connect"].tap()
        let confirm = app.buttons["Codes match · Pair"]
        XCTAssertTrue(confirm.waitForExistence(timeout: 6))
        XCTAssertTrue(app.staticTexts[try XCTUnwrap(peer.comparison)].exists)
        confirm.tap()
    }

    @MainActor
    func testWakeThroughHelper() throws {
        continueAfterFailure = false
        let target = try Fixture(canQuit: false) { XCTFail("Unexpected quit") }
        target.onSleep = { XCTFail("Unexpected sleep") }
        let helper = try Fixture(canQuit: false) { XCTFail("Unexpected quit") }
        let woke = expectation(description: "Helper received one signed wake request")
        helper.onWake = { woke.fulfill() }
        let ready = expectation(description: "Two loopback hosts")
        ready.expectedFulfillmentCount = 2
        target.start(ready)
        helper.start(ready)
        defer { target.stop(); helper.stop() }
        wait(for: [ready], timeout: 5)
        let app = XCUIApplication()
        app.launchArguments = ["--isolated-viewer-test"]
        app.launch()
        defer { app.terminate() }
        try pair(target, in: app)
        XCTAssertTrue(app.buttons["sleep-computer"].waitForExistence(timeout: 6))
        try pair(helper, in: app)
        XCTAssertTrue(app.staticTexts["Helper"].waitForExistence(timeout: 6))
        target.stop()
        let wake = app.buttons["wake-computer"]
        XCTAssertTrue(wake.waitForExistence(timeout: 8))
        wake.tap()
        app.buttons["Via Helper"].tap()
        wait(for: [woke], timeout: 5)
        XCTAssertTrue(app.staticTexts["Wake packet sent. Waiting for a connection…"].waitForExistence(timeout: 4))
    }

    @MainActor
    private func exercise(canQuit: Bool) throws {
        continueAfterFailure = false
        let online = expectation(description: "Listening")
        let quit = canQuit ? expectation(description: "Received confirmed Quit") : nil
        let peer = try Fixture(canQuit: canQuit) { quit?.fulfill() }
        let sleep = canQuit ? expectation(description: "One confirmed sleep") : nil
        if let sleep { peer.onSleep = { sleep.fulfill() } }
        peer.start(online)
        defer { peer.stop() }
        wait(for: [online], timeout: 4)
        let app = XCUIApplication()
        app.launchArguments = ["--isolated-viewer-test"]
        app.launch()
        defer { app.terminate() }
        try pair(peer, in: app)
        let row = app.descendants(matching: .any)["open-cpu"].firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "Computer"
        capture.lifetime = .keepAlways
        add(capture)
        let power = app.buttons["sleep-computer"]
        if let sleep {
            XCTAssertTrue(power.waitForExistence(timeout: 4))
            power.tap()
            app.alerts.buttons["Cancel"].tap()
            power.tap()
            app.alerts.buttons["Sleep"].tap()
            wait(for: [sleep], timeout: 5)
            XCTAssertTrue(app.staticTexts["Sleep requested."].waitForExistence(timeout: 3))
        } else { XCTAssertFalse(power.exists) }
        row.tap()
        XCTAssertTrue(app.staticTexts["Test Editor"].waitForExistence(timeout: 6))
        app.segmentedControls.buttons["Memory"].tap()
        XCTAssertTrue(app.staticTexts["100 MB"].waitForExistence(timeout: 6))
        let button = app.buttons["Quit Test Editor"]
        if canQuit {
            button.tap()
            let dialog = XCTAttachment(screenshot: app.screenshot())
            dialog.name = "Quit confirmation"
            dialog.lifetime = .keepAlways
            add(dialog)
            app.alerts.buttons["Cancel"].tap()
            button.tap()
            app.alerts.buttons["Quit"].tap()
            wait(for: [quit!], timeout: 5)
            XCTAssertTrue(app.staticTexts["Quit request accepted for Test Editor."].waitForExistence(timeout: 4))
        } else {
            XCTAssertFalse(button.exists)
        }
    }
}
