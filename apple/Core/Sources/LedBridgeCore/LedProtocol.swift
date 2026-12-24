import Foundation

public struct Effect: Equatable, Identifiable {
    public let id: Int
    public let english: String
    public let romanian: String

    public func name(romanian wanted: Bool) -> String { wanted ? romanian : english }
}

public func hex<S: Sequence>(_ bytes: S) -> String where S.Element == UInt8 {
    bytes.map { String(format: "%02x", $0) }.joined()
}
public func unhex(_ text: String) -> [UInt8]? {
    let digits = Array(text.utf8)
    guard digits.count % 2 == 0 else { return nil }
    var out: [UInt8] = []
    for i in stride(from: 0, to: digits.count, by: 2) {
        guard let pair = String(bytes: digits[i...i + 1], encoding: .ascii),
            pair.allSatisfy({ $0.isHexDigit }), let byte = UInt8(pair, radix: 16)
        else { return nil }
        out.append(byte)
    }
    return out
}

/// One kind of controller and its nine-byte commands.
public final class Family {
    public let effects: [Effect]
    let prefixes: [String]
    private let powerCommand, brightnessCommand, speedCommand: String
    private let colorCommand, effectCommand: String?

    init(_ row: FamilyTable.Row, effects: [Effect]) {
        prefixes = row.prefixes
        powerCommand = row.power
        colorCommand = row.color
        brightnessCommand = row.brightness
        speedCommand = row.speed
        effectCommand = row.effect
        self.effects = effects
    }

    public var hasColor: Bool { colorCommand != nil }
    public func effect(_ id: Int) -> Effect? { effects.first { $0.id == id } }
    public func power(_ on: Bool) -> [UInt8] { fill(powerCommand, on ? 1 : 0) }
    public func brightness(_ percent: Int) -> [UInt8] { fill(brightnessCommand, percent) }
    public func speed(_ percent: Int) -> [UInt8] { fill(speedCommand, percent) }
    public func effectBytes(_ id: Int) -> [UInt8] { effectCommand.map { fill($0, id) } ?? [] }
    public func color(_ rgb: Int) -> [UInt8] {
        guard let command = colorCommand else { return [] }
        return unhex(
            command.replacingOccurrences(of: "RR", with: hex([UInt8(rgb >> 16 & 255)]))
                .replacingOccurrences(of: "GG", with: hex([UInt8(rgb >> 8 & 255)]))
                .replacingOccurrences(of: "BB", with: hex([UInt8(rgb & 255)]))) ?? []
    }
    private func fill(_ command: String, _ value: Int) -> [UInt8] {
        // DMX controllers also want the brightness on a scale of 32.
        unhex(
            command.replacingOccurrences(of: "SS", with: hex([UInt8(value * 32 / 100 & 255)]))
                .replacingOccurrences(of: "NN", with: hex([UInt8(value & 255)]))) ?? []
    }
}

struct FamilyTable: Decodable {
    struct Row: Decodable {
        let prefixes: [String]
        let power, brightness, speed: String
        let color, effect, effects: String?
    }
    struct Range: Decodable {
        let from, to: Int
        let en, ro: String
    }
    let namePrefix: String
    let families: [Row]
    let effects: [String: [Range]]
}

public enum LedProtocol {
    public static let defaultPassword = "A1234567"

    private static let table: FamilyTable = {
        // Part of the app itself, so a failure here is a broken build.
        let url = Bundle.module.url(forResource: "families", withExtension: "json")!
        return try! JSONDecoder().decode(FamilyTable.self, from: Data(contentsOf: url))
    }()
    private static let families: [Family] = {
        let lists = table.effects.mapValues { ranges in
            ranges.flatMap { r in
                (r.from...r.to).map { id in
                    Effect(
                        id: id, english: r.en.replacingOccurrences(of: "#", with: "\(id)"),
                        romanian: r.ro.replacingOccurrences(of: "#", with: "\(id)"))
                }
            }
        }
        return table.families.map { row in
            Family(row, effects: row.effects.flatMap { lists[$0] } ?? [])
        }
    }()

    /// Whether the original app would list a device with this name.
    public static func accepted(_ name: String) -> Bool { name.hasPrefix(table.namePrefix) }
    /// Nil for controllers whose commands are not known. The most specific prefixes come first.
    public static func family(_ name: String?) -> Family? {
        guard let name else { return nil }
        return families.first { $0.prefixes.contains { name.hasPrefix($0) } }
    }
    public static func validPassword(_ password: String) -> Bool {
        password.count == 8 && unhex(password) != nil
    }
    /// Sent once per connection: the controller's password plus the clock for its own timers.
    public static func login(password: String, now: Date, calendar: Calendar) -> [UInt8] {
        let c = calendar.dateComponents([.weekday, .hour, .minute], from: now)
        let day = c.weekday == 1 ? 7 : (c.weekday ?? 2) - 1
        return [0x2a, 0x02] + (unhex(password) ?? [0, 0, 0, 0])
            + [UInt8(day << 5 | (c.hour ?? 0)), UInt8(c.minute ?? 0), 0xaf]
    }
}
