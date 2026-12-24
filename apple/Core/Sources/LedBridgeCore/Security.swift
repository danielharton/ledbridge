import Crypto
import Foundation
import NIOCore
import SwiftASN1
import X509

public func sha256(_ data: Data) -> String { hex(SHA256.hash(data: data)) }
public func randomHex(_ bytes: Int) -> String {
    hex((0..<bytes).map { _ in UInt8.random(in: .min ... .max) })
}
/// What a server answers to prove it knows the client's token and owns this certificate.
public func helloProof(tokenHash: String, client: String, nonce: String, certificate: String)
    -> String
{
    let text = "LedBridge hello\n\(client)\n\(nonce)\n\(certificate)"
    return hex(
        HMAC<SHA256>.authenticationCode(
            for: Data(text.utf8), using: SymmetricKey(data: unhex(tokenHash) ?? [])))
}

/// A self-signed certificate that stays the same, so that clients can pin it.
public struct ServerIdentity: Codable, Equatable {
    public let key, certificate: Data

    public init() throws {
        let private_ = P256.Signing.PrivateKey()
        let name = try DistinguishedName { CommonName("LED Bridge") }
        let now = Date()
        let made = try Certificate(
            version: .v3, serialNumber: Certificate.SerialNumber(),
            publicKey: Certificate.PublicKey(private_.publicKey),
            notValidBefore: now.addingTimeInterval(-86400),
            notValidAfter: now.addingTimeInterval(20 * 365 * 86400), issuer: name, subject: name,
            signatureAlgorithm: .ecdsaWithSHA256,
            extensions: try Certificate.Extensions {
                Critical(BasicConstraints.notCertificateAuthority)
            },
            issuerPrivateKey: Certificate.PrivateKey(private_))
        var serializer = DER.Serializer()
        try serializer.serialize(made)
        certificate = Data(serializer.serializedBytes)
        key = private_.derRepresentation
    }
    public var fingerprint: String { sha256(certificate) }
    /// What curl's --pinnedpubkey expects after "sha256//".
    public var publicKeyPin: String {
        guard let k = try? P256.Signing.PrivateKey(derRepresentation: key) else { return "" }
        return Data(SHA256.hash(data: k.publicKey.derRepresentation)).base64EncodedString()
    }
}

/// Decides which peers count as local.
public enum Lan {
    public static let apiPort = 43330

    static func bits(_ text: String) -> UInt32? {
        let parts = text.split(separator: ".", omittingEmptySubsequences: false).map { UInt8($0) }
        guard parts.count == 4, !parts.contains(nil) else { return nil }
        return parts.reduce(UInt32(0)) { $0 << 8 | UInt32($1!) }
    }
    static func isPrivate(_ ip: UInt32) -> Bool {
        ip >> 24 == 10 || ip >> 20 == 0xac1 || ip >> 16 == 0xc0a8
    }
    struct Network {
        let name: String
        let ip, mask: UInt32
        let text: String
    }
    static func networks() -> [Network] {
        let devices = (try? System.enumerateDevices()) ?? []
        return devices.compactMap { (device: NIONetworkDevice) -> Network? in
            guard let text = device.address?.ipAddress, let ip = bits(text), isPrivate(ip),
                let mask = device.netmask?.ipAddress.flatMap(bits)
            else { return nil }
            return Network(name: device.name, ip: ip, mask: mask, text: text)
        }
    }
    static func allowed(_ remote: String?) -> Bool {
        guard let ip = remote.flatMap(bits) else { return false }
        if ip >> 24 == 127 { return true }
        return isPrivate(ip) && networks().contains { $0.ip & $0.mask == ip & $0.mask }
    }
    /// Wi-Fi and cable are called en0, en1, ...; virtual machines and VPNs are not.
    public static func address() -> String? {
        let all = networks()
        return (all.filter { $0.name.hasPrefix("en") }.min { $0.name < $1.name } ?? all.first)?.text
    }
}
