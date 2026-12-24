import Foundation
import LedBridgeCore

/// Everything the app remembers, in one file that only this user can read.
struct Saved: Codable {
    var strip: String?
    var password = LedProtocol.defaultPassword
    var usesPhone = false
    var phoneAddress = ""
    var id = randomHex(16)
    var token = randomHex(32)
    var apiEnabled = false
    var apiClients: [ApiClient] = []
    var identity: ServerIdentity?
}
enum Store {
    private static var file: URL {
        let folder = FileManager.default.urls(
            for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return folder.appendingPathComponent("LedBridge/settings.json")
    }
    static func load() -> Saved {
        guard let data = try? Data(contentsOf: file),
            let saved = try? JSONDecoder().decode(Saved.self, from: data)
        else { return Saved() }
        return saved
    }
    static func save(_ saved: Saved) {
        do {
            let folder = file.deletingLastPathComponent()
            try FileManager.default.createDirectory(
                at: folder, withIntermediateDirectories: true,
                attributes: [.posixPermissions: 0o700])
            try JSONEncoder().encode(saved).write(to: file, options: .atomic)
            try FileManager.default.setAttributes(
                [.posixPermissions: 0o600], ofItemAtPath: file.path)
        } catch {
            NSLog("LED Bridge cannot save its settings: \(error)")
        }
    }
}
