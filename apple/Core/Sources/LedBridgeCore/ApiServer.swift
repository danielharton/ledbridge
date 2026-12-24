import Foundation
import NIOCore
import NIOHTTP1
import NIOPosix
import NIOSSL

/// Serves the API over HTTPS to this device and its local network. It only accepts connections.
public final class ApiServer {
    private let api: Api
    private let context: NIOSSLContext
    private let lock = NSLock()
    private var channel: Channel?
    private var stopped = false
    private var clients: [ObjectIdentifier: Channel] = [:]

    public init(api: Api, identity: ServerIdentity) throws {
        self.api = api
        let certificate = try NIOSSLCertificate(bytes: Array(identity.certificate), format: .der)
        let key = try NIOSSLPrivateKey(bytes: Array(identity.key), format: .der)
        var configuration = TLSConfiguration.makeServerConfiguration(
            certificateChain: [.certificate(certificate)], privateKey: .privateKey(key))
        configuration.minimumTLSVersion = .tlsv12
        context = try NIOSSLContext(configuration: configuration)
    }

    /// Reports the port on the main queue, or why the API cannot be reached.
    public func start(port: Int = Lan.apiPort, completion: @escaping (Result<Int, Error>) -> Void) {
        let api = self.api
        let context = self.context
        ServerBootstrap(group: MultiThreadedEventLoopGroup.singleton)
            .serverChannelOption(ChannelOptions.backlog, value: 8)
            .serverChannelOption(ChannelOptions.socketOption(.so_reuseaddr), value: 1)
            .childChannelInitializer { [weak self] child in
                guard let self, Lan.allowed(child.remoteAddress?.ipAddress), self.track(child)
                else { return child.close() }
                return child.eventLoop.makeCompletedFuture {
                    let pipeline = child.pipeline.syncOperations
                    try pipeline.addHandler(IdleStateHandler(allTimeout: .seconds(60)))
                    try pipeline.addHandler(NIOSSLServerHandler(context: context))
                    try pipeline.configureHTTPServerPipeline(withErrorHandling: true)
                    try pipeline.addHandler(RequestHandler(api: api))
                }
            }
            .bind(host: "0.0.0.0", port: port)
            .whenComplete { [weak self] result in
                if case .success(let c) = result { self?.opened(c) }
                DispatchQueue.main.async {
                    completion(result.map { $0.localAddress?.port ?? port })
                }
            }
    }
    private func opened(_ c: Channel) {
        lock.lock()
        channel = c
        let late = stopped
        lock.unlock()
        if late { c.close(promise: nil) }
    }
    private func track(_ child: Channel) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        guard clients.count < 16 else { return false }
        let id = ObjectIdentifier(child)
        clients[id] = child
        child.closeFuture.whenComplete { [weak self] _ in self?.forget(id) }
        return true
    }
    private func forget(_ id: ObjectIdentifier) {
        lock.lock()
        clients[id] = nil
        lock.unlock()
    }
    /// Ends every connection, e.g. after a client was removed; the others simply reconnect.
    public func dropClients() {
        lock.lock()
        let all = Array(clients.values)
        lock.unlock()
        all.forEach { $0.close(promise: nil) }
    }
    public func stop() {
        lock.lock()
        stopped = true
        let c = channel
        lock.unlock()
        c?.close(promise: nil)
        dropClients()
    }
}

private final class RequestHandler: ChannelInboundHandler {
    typealias InboundIn = HTTPServerRequestPart
    typealias OutboundOut = HTTPServerResponsePart
    private static let maxBody = 4096

    private let api: Api
    private var head: HTTPRequestHead?
    private var body = Data()
    private var tooLarge = false

    init(api: Api) { self.api = api }

    func channelRead(context: ChannelHandlerContext, data: NIOAny) {
        switch unwrapInboundIn(data) {
        case .head(let h):
            head = h
            body = Data()
            tooLarge = false
        case .body(let part):
            if body.count + part.readableBytes > RequestHandler.maxBody {
                tooLarge = true
            } else {
                body.append(contentsOf: part.readableBytesView)
            }
        case .end:
            guard let head else { return }
            let channel = context.channel
            let keepAlive = head.isKeepAlive && !tooLarge
            if tooLarge {
                RequestHandler.write(
                    .failure(413, "The request body is too large"), to: channel, keepAlive: false)
                return
            }
            let request = ApiRequest(
                method: head.method.rawValue, uri: head.uri,
                authorization: head.headers.first(name: "authorization"), body: body)
            let api = self.api
            DispatchQueue.main.async {
                api.handle(request) { answer in
                    RequestHandler.write(answer, to: channel, keepAlive: keepAlive)
                }
            }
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

    private static func write(_ answer: ApiAnswer, to channel: Channel, keepAlive: Bool) {
        let data = answer.body.data
        var headers = HTTPHeaders()
        headers.add(name: "Content-Type", value: "application/json")
        headers.add(name: "Cache-Control", value: "no-store")
        headers.add(name: "Content-Length", value: "\(data.count)")
        headers.add(name: "Connection", value: keepAlive ? "keep-alive" : "close")
        let head = HTTPResponseHead(
            version: .http1_1, status: HTTPResponseStatus(statusCode: answer.status),
            headers: headers)
        channel.write(HTTPServerResponsePart.head(head), promise: nil)
        channel.write(
            HTTPServerResponsePart.body(.byteBuffer(ByteBuffer(bytes: data))), promise: nil)
        channel.writeAndFlush(HTTPServerResponsePart.end(nil)).whenComplete { _ in
            if !keepAlive { channel.close(promise: nil) }
        }
    }
}
