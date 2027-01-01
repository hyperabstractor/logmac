import Foundation

/// The signed payload is binary so the two hosts never depend on JSON key order.
enum PowerAction: Equatable {
    case status, sleep, wake(Data)

    var payload: Data {
        switch self {
        case .status: Data([0])
        case .sleep: Data([1])
        case .wake(let address): Data([2]) + address
        }
    }

    init?(payload: Data) {
        if payload == Data([0]) { self = .status }
        else if payload == Data([1]) { self = .sleep }
        else if payload.first == 2, Self.validAddress(payload.dropFirst()) {
            self = .wake(Data(payload.dropFirst()))
        } else { return nil }
    }

    static func validAddress(_ bytes: Data) -> Bool {
        guard bytes.count == 6, let first = bytes.first else { return false }
        return first & 1 == 0 && bytes.contains { $0 != 0 }
    }
}

struct PowerReply {
    enum Result: UInt8 { case accepted, denied, failed, busy }
    let result: Result
    let canSleep: Bool
    let canRelay: Bool
    let address: Data?

    init(_ result: Result, canSleep: Bool, canRelay: Bool, address: Data?) {
        self.result = result
        self.canSleep = canSleep
        self.canRelay = canRelay
        self.address = canSleep ? address : nil
    }

    init?(payload: Data) {
        guard payload.count == 2 || payload.count == 8,
              let result = Result(rawValue: payload[0]), payload[1] <= 3 else { return nil }
        let canSleep = payload[1] & 1 != 0
        var address: Data?
        if payload.count == 8 {
            guard canSleep, PowerAction.validAddress(payload.suffix(6)) else { return nil }
            address = Data(payload.suffix(6))
        }
        self.init(result, canSleep: canSleep, canRelay: payload[1] & 2 != 0, address: address)
    }

    var payload: Data {
        Data([result.rawValue, (canSleep ? 1 : 0) | (canRelay ? 2 : 0)]) + (address ?? Data())
    }
}
