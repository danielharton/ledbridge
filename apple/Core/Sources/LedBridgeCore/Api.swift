import Foundation

public struct ApiClient: Codable, Equatable, Identifiable {
    public let id, name, tokenHash: String

    public init(id: String = randomHex(16), name: String, token: String) {
        self.id = id
        self.name = name
        tokenHash = sha256(Data(token.utf8))
    }
}
/// What the API controls. It is only called on the main queue.
public protocol ApiBackend: AnyObject {
    var apiClients: [ApiClient] { get }
    var apiState: JSONValue { get }
    var family: Family? { get }
    func apply(_ change: LightState, completion: @escaping (Result<Void, ApiFailure>) -> Void)
}
public struct ApiRequest {
    public var method, path: String
    public var query: [String: String] = [:]
    public var token: String?
    public var body = Data()

    public init(method: String, uri: String, authorization: String? = nil, body: Data = Data()) {
        self.method = method
        self.body = body
        let parts = uri.split(separator: "?", maxSplits: 1, omittingEmptySubsequences: false)
        path = String(parts.first ?? "")
        for pair in (parts.count > 1 ? parts[1] : "").split(separator: "&") {
            let kv = pair.split(separator: "=", maxSplits: 1, omittingEmptySubsequences: false)
            if kv.count == 2 { query[String(kv[0])] = String(kv[1]) }
        }
        if let a = authorization, a.lowercased().hasPrefix("bearer ") {
            token = a.dropFirst(7).trimmingCharacters(in: .whitespaces)
        }
    }
}
public struct ApiAnswer: Equatable {
    public let status: Int
    public let body: JSONValue

    init(_ status: Int, _ body: JSONValue) {
        self.status = status
        self.body = body
    }
    static func failure(_ status: Int, _ message: String) -> ApiAnswer {
        ApiAnswer(status, .object(["error": .string(message)]))
    }
}

/// The endpoints of the phone's API, documented in API.md.
public final class Api {
    private weak var backend: ApiBackend?
    private let name, certificate: String

    public init(backend: ApiBackend, name: String, certificate: String) {
        self.backend = backend
        self.name = name
        self.certificate = certificate
    }

    public func handle(_ r: ApiRequest, answer: @escaping (ApiAnswer) -> Void) {
        guard let backend else { return answer(.failure(503, "The app is closing")) }
        if r.path == "/v1/hello" {
            return answer(r.method == "GET" ? hello(r, backend) : .failure(405, "Use GET"))
        }
        guard let hash = r.token.map({ sha256(Data($0.utf8)) }), backend.apiClients.contains(where: { $0.tokenHash == hash }) else {
            return answer(.failure(401, "Unknown or missing token"))
        }
        switch (r.path, r.method) {
        case ("/v1/state", "GET"): answer(ApiAnswer(200, backend.apiState))
        case ("/v1/state", "POST"): change(r, backend, answer)
        case ("/v1/state", _): answer(.failure(405, "Use GET or POST"))
        case ("/v1/effects", "GET"):
            let all = (backend.family?.effects ?? []).map {
                JSONValue.object(["id": .int($0.id), "name": .string($0.english)])
            }
            answer(ApiAnswer(200, .object(["effects": .array(all)])))
        case ("/v1/effects", _): answer(.failure(405, "Use GET"))
        default: answer(.failure(404, "No such endpoint"))
        }
    }
    private func hello(_ r: ApiRequest, _ backend: ApiBackend) -> ApiAnswer {
        var out: [String: JSONValue] = ["app": .string("LedBridge"), "version": .int(1)]
        if r.query["client"] == nil && r.query["nonce"] == nil {
            return ApiAnswer(200, .object(out))
        }
        guard let id = r.query["client"], let nonce = r.query["nonce"], (32...64).contains(nonce.count),
            nonce.allSatisfy({ "0123456789abcdef".contains($0) })
        else {
            return .failure(400, "Send both client and nonce, the nonce as 32-64 hex digits")
        }
        guard let client = backend.apiClients.first(where: { $0.id == id }) else {
            return .failure(404, "This device is not paired")
        }
        out["name"] = .string(name)
        out["certificate"] = .string(certificate)
        out["proof"] = .string(
            helloProof(
                tokenHash: client.tokenHash, client: id, nonce: nonce, certificate: certificate))
        return ApiAnswer(200, .object(out))
    }
    private func change(
        _ r: ApiRequest, _ backend: ApiBackend, _ answer: @escaping (ApiAnswer) -> Void
    ) {
        guard let family = backend.family else {
            return answer(.failure(503, ApiFailure.notConnected.message))
        }
        do {
            let change = try LightState(change: JSONValue.parse(r.body) ?? .null, family: family)
            backend.apply(change) { [weak backend] result in
                switch result {
                case .success: answer(ApiAnswer(200, backend?.apiState ?? .null))
                case .failure(let e): answer(.failure(e.status, e.message))
                }
            }
        } catch let e as ApiFailure {
            answer(.failure(e.status, e.message))
        } catch {
            answer(.failure(500, "Internal error"))
        }
    }
}
