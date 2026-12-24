import XCTest

@testable import LedBridgeCore

private let ble = LedProtocol.family("LEDBLE-01-ABCD")!

final class CoreTests: XCTestCase {
    private func file(_ path: String) throws -> Data {
        let folder = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
        return try Data(contentsOf: folder.appendingPathComponent("../../../../" + path))
    }

    /// vectors.json is also what the other LED Bridge apps are tested against.
    func testCommandsMatchTheOriginalApp() throws {
        let vectors = JSONValue.parse(try file("protocol/test/vectors.json"))!
        let color = LightState.parseColor(vectors["color"].asString!)!
        let families = vectors["families"].asArray!
        XCTAssertGreaterThan(families.count, 10)
        for v in families {
            let name = v["name"].asString!
            let family = try XCTUnwrap(LedProtocol.family(name), name)
            XCTAssertTrue(LedProtocol.accepted(name))
            XCTAssertEqual(hex(family.power(true)), v["powerOn"].asString, name)
            XCTAssertEqual(hex(family.brightness(60)), v["brightness60"].asString, name)
            XCTAssertEqual(hex(family.speed(100)), v["speed100"].asString, name)
            XCTAssertEqual(family.hasColor ? hex(family.color(color)) : nil, v["color"].asString, name)
            XCTAssertEqual(family.effects.count, v["effects"].asInt, name)
            XCTAssertEqual(
                family.effects.first.map { hex(family.effectBytes($0.id)) },
                v["firstEffect"].asString, name)
        }
        for v in vectors["unsupported"].asArray! {
            XCTAssertTrue(LedProtocol.accepted(v.asString!))
            XCTAssertNil(LedProtocol.family(v.asString!))
        }
        for v in vectors["ignored"].asArray! { XCTAssertFalse(LedProtocol.accepted(v.asString!)) }
        XCTAssertEqual(ble.effect(139)?.name(romanian: true), "Pulsație roșie")
    }
    func testLoginCarriesPasswordAndClock() {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        func login(_ day: Int, _ hour: Int, _ minute: Int) -> String {
            let c = DateComponents(year: 2026, month: 12, day: day, hour: hour, minute: minute)
            return hex(
                LedProtocol.login(
                    password: "A1234567", now: calendar.date(from: c)!, calendar: calendar))
        }
        XCTAssertEqual(login(23, 21, 5), "2a02a12345677505af")  // Wednesday
        XCTAssertEqual(login(27, 0, 0), "2a02a1234567e000af")  // Sunday is day 7.
        XCTAssertFalse(LedProtocol.validPassword("A123456"))
        XCTAssertFalse(LedProtocol.validPassword("A123456z"))
    }
    func testChoosingAColorTurnsTheLightOn() {
        let red = LightState(color: 0xff0000)
        XCTAssertEqual(red.resolved(against: LightState(power: false)).commands(ble).count, 2)
        XCTAssertEqual(red.resolved(against: LightState(power: true)).commands(ble).count, 1)
        var pending = LightState(power: false)
        pending.merge(red)
        XCTAssertEqual(pending, LightState(power: true, color: 0xff0000))
        pending.merge(LightState(effect: 140))
        XCTAssertEqual(pending, LightState(power: true, effect: 140))
    }
    func testChangesAreCheckedAgainstTheStrip() {
        func failure(_ json: String, _ strip: String = "LEDBLE-01-1") -> String? {
            do {
                _ = try LightState(
                    change: JSONValue.parse(Data(json.utf8)) ?? .null,
                    family: LedProtocol.family(strip)!)
                return nil
            } catch { return (error as? ApiFailure)?.message ?? "\(error)" }
        }
        XCTAssertNil(failure(##"{"color":"#FF0000","power":true,"speed":0}"##))
        XCTAssertNotNil(failure(##"{"color":"#ff0000"}"##, "LEDSUN-1"))
        XCTAssertNil(failure(#"{"effect":157}"#))
        XCTAssertNotNil(failure(#"{"effect":158}"#))
        XCTAssertNil(failure(#"{"effect":255}"#, "LEDDMX-00-1"))
        for bad in [
            #"{"power":1}"#, #"{"brightness":true}"#, #"{"brightness":101}"#, #"{"speed":1.5}"#,
            #"{"color":"red"}"#, #"{"x":1}"#, "{}", "[]", "nonsense",
            ##"{"color":"#ff0000","effect":140}"##,
        ] { XCTAssertNotNil(failure(bad), bad) }
    }
    /// The same values are checked by the tests of the other apps.
    func testProofMatchesTheOtherApps() {
        let token = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
        XCTAssertEqual(
            helloProof(
                tokenHash: sha256(Data(token.utf8)), client: "0123456789abcdef0123456789abcdef",
                nonce: "ffeeddccbbaa99887766554433221100",
                certificate: "aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11aa11"),
            "f275ac2092e87fd58107e0b54dcea33ba0695857e2bc01d18b5ef38d96f6dcdb")
    }
    func testOnlyPrivateAddressesAreLocal() {
        for ip in ["10.1.2.3", "172.16.0.1", "172.31.0.1", "192.168.43.7"] {
            XCTAssertTrue(Lan.isPrivate(Lan.bits(ip)!), ip)
        }
        for ip in ["8.8.8.8", "172.32.0.1", "192.169.0.1", "100.64.0.1"] {
            XCTAssertFalse(Lan.isPrivate(Lan.bits(ip)!), ip)
        }
        XCTAssertTrue(Lan.allowed("127.0.0.1"))
        XCTAssertFalse(Lan.allowed("8.8.8.8"))
        XCTAssertFalse(Lan.allowed("::1"))
        XCTAssertFalse(Lan.allowed(nil))
    }
    /// Every text the app shows must have a Romanian translation, and no translation is left over.
    func testEveryTextIsTranslated() throws {
        let app = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .appendingPathComponent("../../../App").standardized
        let call = try NSRegularExpression(pattern: #"\bL\(\s*"((?:[^"\\]|\\.)*)""#)
        var used = Set<String>()
        for url in try FileManager.default.contentsOfDirectory(
            at: app, includingPropertiesForKeys: nil) where url.pathExtension == "swift"
        {
            let text = try String(contentsOf: url, encoding: .utf8)
            for m in call.matches(in: text, range: NSRange(text.startIndex..., in: text)) {
                used.insert(String(text[Range(m.range(at: 1), in: text)!]))
            }
        }
        XCTAssertGreaterThan(used.count, 30)
        func table(_ language: String) throws -> [String: String] {
            let file = app.appendingPathComponent("\(language).lproj/Localizable.strings")
            let list = try PropertyListSerialization.propertyList(
                from: Data(contentsOf: file), format: nil)
            let strings = try XCTUnwrap(list as? [String: String])
            XCTAssertEqual(used.subtracting(strings.keys), [], language)
            XCTAssertEqual(Set(strings.keys).subtracting(used), [], language)
            return strings
        }
        for (key, english) in try table("en") { XCTAssertEqual(key, english) }
        let romanian = try table("ro")
        for (en, ro) in romanian {
            XCTAssertEqual(en.contains("%@"), ro.contains("%@"), en)
        }
    }
}

private final class FakeBackend: ApiBackend {
    var apiClients: [ApiClient] = []
    var light = LightState(power: false)
    var connected = true
    var family: Family? { ble }
    var apiState: JSONValue {
        .object(light.fields.merging(["strip": .string("LEDBLE-01-ABCD")]) { a, _ in a })
    }
    func apply(_ change: LightState, completion: @escaping (Result<Void, ApiFailure>) -> Void) {
        guard connected else { return completion(.failure(.notConnected)) }
        light.merge(change)
        completion(.success(()))
    }
}

/// The real server and the real client, over TLS on this Mac.
final class ApiServerTests: XCTestCase {
    private let backend = FakeBackend()
    private let token = randomHex(32)
    private var server: ApiServer!
    private var identity: ServerIdentity!
    private var port = 0

    override func setUpWithError() throws {
        identity = try ServerIdentity()
        backend.apiClients = [ApiClient(id: "me", name: "test", token: token)]
        let api = Api(backend: backend, name: "Mac", certificate: identity.fingerprint)
        server = try ApiServer(api: api, identity: identity)
        let started = expectation(description: "started")
        server.start(port: 0) { result in
            if case .success(let p) = result { self.port = p }
            started.fulfill()
        }
        wait(for: [started], timeout: 5)
        XCTAssertGreaterThan(port, 0)
    }
    override func tearDown() { server.stop() }

    private func authenticate(_ client: PhoneClient, id: String = "me") -> PhoneError? {
        var failure: PhoneError?
        let done = expectation(description: "authenticated")
        client.authenticate(id: id, token: token) { result in
            if case .failure(let e) = result { failure = e }
            done.fulfill()
        }
        wait(for: [done], timeout: 10)
        return failure
    }
    private func request(
        _ client: PhoneClient, _ method: String, _ path: String, token: String? = nil,
        body: String? = nil
    ) -> Result<(status: Int, json: JSONValue), PhoneError> {
        var answer: Result<(status: Int, json: JSONValue), PhoneError> = .failure(.unreachable)
        let done = expectation(description: path)
        client.request(
            method, path, token: token ?? self.token,
            body: body.flatMap { JSONValue.parse(Data($0.utf8)) }
        ) {
            answer = $0
            done.fulfill()
        }
        wait(for: [done], timeout: 10)
        return answer
    }

    func testWholeApi() throws {
        let client = PhoneClient(host: "127.0.0.1", port: port)
        guard case .failure(.otherDevice) = request(client, "GET", "/v1/state") else {
            return XCTFail("A token was sent to a server that had not proved who it is")
        }
        XCTAssertNil(authenticate(client))
        XCTAssertEqual(client.certificate, identity.fingerprint)

        var r = try request(client, "GET", "/v1/state").get()
        XCTAssertEqual(r.status, 200)
        XCTAssertEqual(r.json["strip"].asString, "LEDBLE-01-ABCD")
        XCTAssertEqual(try request(client, "GET", "/v1/effects").get().json["effects"].asArray?.count, 23)
        r = try request(client, "POST", "/v1/state", body: ##"{"color":"#ff0050"}"##).get()
        XCTAssertEqual(r.json["color"].asString, "#ff0050")
        XCTAssertEqual(r.json["power"].asBool, true)
        XCTAssertEqual(try request(client, "POST", "/v1/state", body: "{}").get().status, 400)
        XCTAssertEqual(try request(client, "DELETE", "/v1/state").get().status, 405)
        XCTAssertEqual(try request(client, "GET", "/v1/nothing").get().status, 404)
        XCTAssertEqual(
            try request(client, "GET", "/v1/state", token: randomHex(32)).get().status, 401)
        backend.connected = false
        XCTAssertEqual(
            try request(client, "POST", "/v1/state", body: #"{"power":true}"#).get().status, 503)
    }
    func testStrangersAreRefused() {
        XCTAssertEqual(
            authenticate(PhoneClient(host: "127.0.0.1", port: port), id: "other"), .notAllowed)
        let pinned = PhoneClient(
            host: "127.0.0.1", port: port, pinned: String(repeating: "a", count: 64))
        guard case .failure(.otherDevice) = request(pinned, "GET", "/v1/state") else {
            return XCTFail("Accepted a wrong certificate")
        }
        guard case .failure(.unreachable) = request(
            PhoneClient(host: "127.0.0.1", port: 1, pinned: identity.fingerprint), "GET", "/")
        else { return XCTFail("Nothing listens on port 1") }
    }
    func testIdentitySurvivesSaving() throws {
        let saved = try JSONEncoder().encode(identity)
        let again = try JSONDecoder().decode(ServerIdentity.self, from: saved)
        XCTAssertEqual(again, identity)
        XCTAssertEqual(again.fingerprint, identity.fingerprint)
        XCTAssertEqual(Data(base64Encoded: again.publicKeyPin)?.count, 32)
    }
}
