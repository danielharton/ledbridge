import Foundation
import LedBridgeCore

/// The light, reached directly or through a phone, for both the window and the API. Used on the
/// main queue only.
final class LightModel: ObservableObject, ApiBackend {
    struct Found: Identifiable {
        let name: String
        var signal: Int?
        var id: String { name }
    }

    @Published private(set) var saved = Store.load() {
        didSet { Store.save(saved) }
    }
    @Published private(set) var light = LightState()
    @Published private(set) var status = ""
    @Published private(set) var connected = false
    @Published private(set) var found: [Found] = []
    @Published private(set) var apiProblem: String?
    @Published private(set) var strip: String?

    private let connection = StripConnection()
    private var phone: PhoneClient?
    private var phoneTurn = 0
    private var server: ApiServer?
    private var pending: LightState?
    private var waiting: [(Result<Void, ApiFailure>) -> Void] = []
    private var busy = false

    init() {
        connection.onStatus = { [weak self] _ in self?.showStrip() }
        connection.onFound = { [weak self] name, signal in self?.add(name, signal) }
        connect()
        if saved.apiEnabled { startApi() }
    }

    var family: Family? { LedProtocol.family(strip) }
    var needsStrip: Bool { !saved.usesPhone && saved.strip == nil }

    // MARK: Choosing how to reach the light

    private func connect() {
        phoneTurn += 1
        phone = nil
        light = LightState()
        connected = false
        if saved.usesPhone {
            strip = nil
            status = L("Connecting…")
            connection.use(nil, password: saved.password)
            pollPhone(phoneTurn)
        } else {
            strip = saved.strip
            connection.use(saved.strip, password: saved.password)
            showStrip()
        }
    }
    func useStrip(_ name: String, password: String) {
        saved.strip = name
        saved.password = password
        saved.usesPhone = false
        connect()
    }
    func usePhone(_ on: Bool) {
        guard on != saved.usesPhone else { return }
        saved.usesPhone = on
        connect()
    }
    func setPhoneAddress(_ address: String) {
        saved.phoneAddress = address.trimmingCharacters(in: .whitespaces)
        if saved.usesPhone { connect() }
    }

    // MARK: Directly to the strip

    func search(_ on: Bool) {
        if on {
            // A connected strip stops announcing itself, so the search alone would not show it.
            found = saved.strip.map { [Found(name: $0, signal: nil)] } ?? []
        }
        connection.list(on)
    }
    /// The rows never move, so nothing jumps under the finger.
    private func add(_ name: String, _ signal: Int) {
        if let i = found.firstIndex(where: { $0.name == name }) {
            if found[i].signal != signal { found[i].signal = signal }
        } else {
            found.append(Found(name: name, signal: signal))
        }
    }
    private func showStrip() {
        guard !saved.usesPhone else { return }
        connected = connection.status == .ready
        switch connection.status {
        case .off: status = L("Bluetooth is off.")
        case .notAllowed: status = L("LED Bridge may not use Bluetooth. Allow it in the settings.")
        case .noStrip: status = L("Choose your LED strip.")
        case .searching:
            status = L("Looking for %@. Is it on, nearby, and not connected to a phone?", strip ?? "")
        case .connecting: status = L("Connecting…")
        case .ready: status = L("Connected directly.")
        }
        if connected { pump() }
    }

    // MARK: Through a phone

    /// What the phone scans to allow this device, as in API.md.
    var pairingCode: String {
        let code: [String: JSONValue] = [
            "app": .string("LedBridge"), "version": .int(1), "id": .string(saved.id),
            "name": .string(deviceName), "token": .string(saved.token),
        ]
        return String(decoding: JSONValue.object(code).data, as: UTF8.self)
    }
    private func pollPhone(_ turn: Int) {
        guard turn == phoneTurn, saved.usesPhone else { return }
        let again = { [weak self] (seconds: Double) in
            DispatchQueue.main.asyncAfter(deadline: .now() + seconds) { self?.pollPhone(turn) }
        }
        guard !saved.phoneAddress.isEmpty else {
            status = L("Enter the address that LED Bridge shows on the phone.")
            return
        }
        if let phone {
            guard !busy else { return again(1) }
            phone.request("GET", "/v1/state", token: saved.token) { [weak self] result in
                guard let self, turn == self.phoneTurn else { return }
                if !self.busy { self.showPhone(result) }
                again(3)
            }
            return
        }
        let parts = saved.phoneAddress.replacingOccurrences(of: "https://", with: "")
            .split(separator: ":")
        let port = parts.count > 1 ? Int(parts[1]) : nil
        let candidate = PhoneClient(host: String(parts.first ?? ""), port: port ?? Lan.apiPort)
        candidate.authenticate(id: saved.id, token: saved.token) { [weak self] result in
            guard let self, turn == self.phoneTurn else { return }
            switch result {
            case .success:
                self.phone = candidate
                again(0)
            case .failure(let e):
                self.lost(e)
                again(2)
            }
        }
    }
    private func lost(_ error: PhoneError) {
        phone = nil
        connected = false
        switch error {
        case .unreachable: status = L("The phone does not answer. Is LED Bridge running on it?")
        case .notAllowed: status = L("The phone has not allowed this device yet. Show it the code.")
        case .otherDevice: status = L("Another device answered instead of the paired phone.")
        }
    }
    @discardableResult
    private func showPhone(_ result: Result<(status: Int, json: JSONValue), PhoneError>)
        -> Result<Void, ApiFailure>
    {
        switch result {
        case .failure(let e):
            lost(e)
            return .failure(.notConnected)
        case .success(let answer) where answer.status == 200:
            strip = answer.json["strip"].asString
            connected = answer.json["connected"].asBool ?? false
            light = LightState(state: answer.json)
            status =
                connected
                ? L("Connected through the phone.") : L("The phone is not connected to the strip.")
            return .success(())
        case .success(let answer):
            if answer.status == 401 { lost(.notAllowed) }
            return .failure(ApiFailure(answer.status, answer.json["error"].asString ?? ""))
        }
    }

    // MARK: Changing the light

    /// Changes made while one is being sent are merged, so a slider always ends on its last value.
    func set(_ change: LightState) { enqueue(change, nil) }

    func apply(_ change: LightState, completion: @escaping (Result<Void, ApiFailure>) -> Void) {
        guard connected else { return completion(.failure(.notConnected)) }
        enqueue(change, completion)
    }
    private func enqueue(
        _ change: LightState, _ completion: ((Result<Void, ApiFailure>) -> Void)?
    ) {
        var merged = pending ?? LightState()
        merged.merge(change)
        pending = merged
        if let completion { waiting.append(completion) }
        pump()
    }
    private func pump() {
        guard !busy, let change = pending else { return }
        let callers = waiting
        pending = nil
        waiting = []
        let finish = { [weak self] (result: Result<Void, ApiFailure>) in
            callers.forEach { $0(result) }
            self?.busy = false
            self?.pump()
        }
        guard connected, let family else {
            callers.forEach { $0(.failure(.notConnected)) }
            return
        }
        busy = true
        if saved.usesPhone, let phone {
            let turn = phoneTurn
            phone.request("POST", "/v1/state", token: saved.token, body: change.changeJSON) {
                [weak self] result in
                guard let self, turn == self.phoneTurn else {
                    return finish(.failure(.notConnected))
                }
                finish(self.showPhone(result))
            }
            return
        }
        let resolved = change.resolved(against: light)
        connection.send(resolved.commands(family)) { [weak self] sent in
            if sent { self?.light.merge(resolved) }
            finish(sent ? .success(()) : .failure(.notConnected))
        }
    }

    // MARK: This device's own API

    var apiClients: [ApiClient] { saved.apiClients }
    var apiState: JSONValue {
        var fields = light.fields
        let status = connected ? "ready" : needsStrip ? "no_strip" : "searching"
        let via = saved.usesPhone ? "phone" : "strip"
        fields["strip"] = strip.map(JSONValue.string) ?? JSONValue.null
        fields["connected"] = JSONValue.bool(connected)
        fields["status"] = JSONValue.string(status)
        fields["via"] = connected ? JSONValue.string(via) : JSONValue.null
        return .object(fields)
    }
    var apiAddress: String { "https://\(Lan.address() ?? "127.0.0.1"):\(Lan.apiPort)" }

    func enableApi(_ on: Bool) {
        saved.apiEnabled = on
        server?.stop()
        server = nil
        apiProblem = nil
        if on { startApi() }
    }
    private func startApi() {
        do {
            let identity = try saved.identity ?? ServerIdentity()
            if saved.identity == nil { saved.identity = identity }
            let api = Api(backend: self, name: deviceName, certificate: identity.fingerprint)
            let made = try ApiServer(api: api, identity: identity)
            server = made
            made.start { [weak self] result in
                if case .failure = result {
                    self?.apiProblem = L("Another program uses port %@.", "\(Lan.apiPort)")
                }
            }
        } catch {
            apiProblem = error.localizedDescription
        }
    }
    /// Returns a ready-made command that turns the light on. The token is not kept.
    func createToken(_ name: String) -> String {
        let token = randomHex(32)
        saved.apiClients.append(ApiClient(name: String(name.prefix(64)), token: token))
        return "curl -k --pinnedpubkey \"sha256//\(saved.identity?.publicKeyPin ?? "")\" "
            + "-H \"Authorization: Bearer \(token)\" --json \"{\\\"power\\\":true}\" "
            + "\(apiAddress)/v1/state"
    }
    func removeClient(_ client: ApiClient) {
        saved.apiClients.removeAll { $0.id == client.id }
        server?.dropClients()
    }
}
