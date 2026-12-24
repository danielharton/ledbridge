import Foundation
import NIOCore
import NIOHTTP1
import NIOPosix
import NIOSSL

public enum PhoneError: Error, Equatable {
    case unreachable
    case otherDevice
    case notAllowed
}

/// Talks to LED Bridge on a phone. Its certificate is self-signed, so instead of asking a
/// certificate authority it is compared with the pinned one before the token is sent.
public final class PhoneClient {
    public let host: String
    public let port: Int
    private let lock = NSLock()
    private var pinned: String?

    public init(host: String, port: Int = Lan.apiPort, pinned: String? = nil) {
        self.host = host
        self.port = port
        self.pinned = pinned
    }
    public var certificate: String? {
        lock.lock()
        defer { lock.unlock() }
        return pinned
    }
    private func pin(_ fingerprint: String) {
        lock.lock()
        pinned = fingerprint
        lock.unlock()
    }

    /// The phone must prove it was paired with us, for exactly the certificate it presented. Only
    /// then is that certificate pinned.
    public func authenticate(
        id: String, token: String, completion: @escaping (Result<Void, PhoneError>) -> Void
    ) {
        let nonce = randomHex(16)
        exchange("GET", "/v1/hello?client=\(id)&nonce=\(nonce)", token: nil, body: nil, pin: nil) {
            result in
            completion(
                result.flatMap { (status, json, seen) -> Result<Void, PhoneError> in
                    if status == 404 { return .failure(.notAllowed) }
                    let proof = helloProof(
                        tokenHash: sha256(Data(token.utf8)), client: id, nonce: nonce,
                        certificate: seen)
                    guard status == 200, json["certificate"].asString == seen,
                        json["proof"].asString == proof
                    else { return .failure(.otherDevice) }
                    self.pin(seen)
                    return .success(())
                })
        }
    }
    /// The completion runs on the main queue. Fails unless authenticate() has succeeded before.
    public func request(
        _ method: String, _ path: String, token: String, body: JSONValue? = nil,
        completion: @escaping (Result<(status: Int, json: JSONValue), PhoneError>) -> Void
    ) {
        guard let pin = certificate else { return completion(.failure(.otherDevice)) }
        exchange(method, path, token: token, body: body?.data, pin: pin) { result in
            completion(result.map { (status: $0.0, json: $0.1) })
        }
    }

    private typealias Exchange = Result<(Int, JSONValue, String), PhoneError>

    private func exchange(
        _ method: String, _ path: String, token: String?, body: Data?, pin: String?,
        completion: @escaping (Exchange) -> Void
    ) {
        let loop = MultiThreadedEventLoopGroup.singleton.next()
        let answer = loop.makePromise(of: (Int, JSONValue, String).self)
        answer.futureResult.whenComplete { result in
            DispatchQueue.main.async {
                completion(result.mapError { $0 as? PhoneError ?? .unreachable })
            }
        }
        var headers = HTTPHeaders([("Host", host), ("Connection", "close")])
        if let token { headers.add(name: "Authorization", value: "Bearer \(token)") }
        headers.add(name: "Content-Length", value: "\(body?.count ?? 0)")
        let head = HTTPRequestHead(
            version: .http1_1, method: HTTPMethod(rawValue: method), uri: path, headers: headers)
        let context: NIOSSLContext
        do {
            var configuration = TLSConfiguration.makeClientConfiguration()
            configuration.certificateVerification = .noHostnameVerification
            context = try NIOSSLContext(configuration: configuration)
        } catch {
            return answer.fail(error)
        }
        ClientBootstrap(group: loop)
            .connectTimeout(.seconds(3))
            .channelInitializer { channel in
                channel.eventLoop.makeCompletedFuture {
                    let handler = AnswerHandler(head: head, body: body, answer: answer)
                    let tls = try NIOSSLClientHandler(
                        context: context, serverHostname: nil,
                        customVerificationCallback: { certificates, verdict in
                            let der = (try? certificates.first?.toDERBytes()) ?? []
                            let fingerprint = sha256(Data(der))
                            if der.isEmpty || (pin != nil && pin != fingerprint) {
                                answer.fail(PhoneError.otherDevice)
                                verdict.succeed(.failed)
                            } else {
                                handler.certificate = fingerprint
                                verdict.succeed(.certificateVerified)
                            }
                        })
                    let pipeline = channel.pipeline.syncOperations
                    try pipeline.addHandler(IdleStateHandler(allTimeout: .seconds(9)))
                    try pipeline.addHandler(tls)
                    try pipeline.addHTTPClientHandlers()
                    try pipeline.addHandler(handler)
                }
            }
            .connect(host: host, port: port)
            .whenFailure { _ in answer.fail(PhoneError.unreachable) }
    }
}

private final class AnswerHandler: ChannelInboundHandler {
    typealias InboundIn = HTTPClientResponsePart
    typealias OutboundOut = HTTPClientRequestPart

    var certificate = ""
    private let head: HTTPRequestHead
    private let body: Data?
    private let answer: EventLoopPromise<(Int, JSONValue, String)>
    private var status = 0
    private var received = Data()

    init(head: HTTPRequestHead, body: Data?, answer: EventLoopPromise<(Int, JSONValue, String)>) {
        self.head = head
        self.body = body
        self.answer = answer
    }
    /// TLS holds these back until the certificate has been checked.
    func channelActive(context: ChannelHandlerContext) {
        context.write(wrapOutboundOut(.head(head)), promise: nil)
        if let body {
            context.write(
                wrapOutboundOut(.body(.byteBuffer(ByteBuffer(bytes: body)))), promise: nil)
        }
        context.writeAndFlush(wrapOutboundOut(.end(nil)), promise: nil)
        context.fireChannelActive()
    }
    func channelRead(context: ChannelHandlerContext, data: NIOAny) {
        switch unwrapInboundIn(data) {
        case .head(let h): status = Int(h.status.code)
        case .body(let part):
            received.append(contentsOf: part.readableBytesView)
            if received.count > 65536 { context.close(promise: nil) }
        case .end:
            answer.succeed((status, JSONValue.parse(received) ?? .null, certificate))
            context.close(promise: nil)
        }
    }
    func userInboundEventTriggered(context: ChannelHandlerContext, event: Any) {
        if event is IdleStateHandler.IdleStateEvent {
            context.close(promise: nil)
        } else {
            context.fireUserInboundEventTriggered(event)
        }
    }
    func errorCaught(context: ChannelHandlerContext, error: Error) { context.close(promise: nil) }
    func channelInactive(context: ChannelHandlerContext) {
        answer.fail(PhoneError.unreachable)
        context.fireChannelInactive()
    }
}
