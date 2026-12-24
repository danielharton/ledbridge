import Foundation

/// What an API client gets instead of a result.
public struct ApiFailure: Error, Equatable {
    public let status: Int
    public let message: String

    public init(_ status: Int, _ message: String) {
        self.status = status
        self.message = message
    }
    public static let notConnected = ApiFailure(503, "The LED strip is not connected")
}

/// What the light should do. Nil means "unknown" in the current state and "leave alone" in a
/// change. The strip cannot be read back, so the state is whatever was last sent.
public struct LightState: Equatable {
    public var power: Bool?
    public var color, effect, brightness, speed: Int?

    public init(
        power: Bool? = nil, color: Int? = nil, effect: Int? = nil, brightness: Int? = nil,
        speed: Int? = nil
    ) {
        self.power = power
        self.color = color
        self.effect = effect
        self.brightness = brightness
        self.speed = speed
    }

    public var isEmpty: Bool { self == LightState() }

    public mutating func merge(_ newer: LightState) {
        if let p = newer.power {
            power = p
        } else if power == false && (newer.color != nil || newer.effect != nil) {
            power = true
        }
        if let c = newer.color {
            color = c
            effect = nil
        }
        if let e = newer.effect {
            effect = e
            color = nil
        }
        brightness = newer.brightness ?? brightness
        speed = newer.speed ?? speed
    }
    /// Choosing a color or effect also switches the light on unless the change says otherwise.
    public func resolved(against current: LightState) -> LightState {
        var s = self
        if power == nil && (color != nil || effect != nil) && current.power != true {
            s.power = true
        }
        return s
    }
    public func commands(_ family: Family) -> [[UInt8]] {
        var out: [[UInt8]] = []
        if power == true { out.append(family.power(true)) }
        if let color { out.append(family.color(color)) }
        if let effect { out.append(family.effectBytes(effect)) }
        if let brightness { out.append(family.brightness(brightness)) }
        if let speed { out.append(family.speed(speed)) }
        if power == false { out.append(family.power(false)) }
        return out
    }

    public static func parseColor(_ text: String) -> Int? {
        guard text.count == 7, text.hasPrefix("#"), let rgb = unhex(String(text.dropFirst()))
        else { return nil }
        return Int(rgb[0]) << 16 | Int(rgb[1]) << 8 | Int(rgb[2])
    }
    public static func formatColor(_ rgb: Int) -> String { String(format: "#%06x", rgb & 0xffffff) }

    /// Checks an API client's change. The messages are those of the phone's API.
    public init(change json: JSONValue, family: Family) throws {
        self.init()
        guard case .object(let fields) = json else {
            throw ApiFailure(400, "The body must be a JSON object")
        }
        func percent(_ key: String, _ value: JSONValue) throws -> Int {
            guard let v = value.asInt, (0...100).contains(v) else {
                throw ApiFailure(400, "\(key) must be a whole number from 0 to 100")
            }
            return v
        }
        for (key, value) in fields {
            switch key {
            case "power":
                guard let v = value.asBool else {
                    throw ApiFailure(400, "power must be true or false")
                }
                power = v
            case "color":
                guard let v = value.asString.flatMap(LightState.parseColor) else {
                    throw ApiFailure(400, "color must look like #ff8800")
                }
                guard family.hasColor else { throw ApiFailure(400, "This strip has no colors") }
                color = v
            case "effect":
                guard let v = value.asInt, family.effect(v) != nil else {
                    throw ApiFailure(400, "Unknown effect; see /v1/effects")
                }
                effect = v
            case "brightness": brightness = try percent(key, value)
            case "speed": speed = try percent(key, value)
            default: throw ApiFailure(400, "Unknown field: \(key)")
            }
        }
        if color != nil && effect != nil {
            throw ApiFailure(400, "Send either color or effect, not both")
        }
        if isEmpty { throw ApiFailure(400, "Nothing to change") }
    }
    /// Reads the answer of another LED Bridge.
    public init(state json: JSONValue) {
        self.init(
            power: json["power"].asBool, color: json["color"].asString.flatMap(LightState.parseColor),
            effect: json["effect"].asInt, brightness: json["brightness"].asInt, speed: json["speed"].asInt)
    }
    public var fields: [String: JSONValue] {
        [
            "power": power.map(JSONValue.bool) ?? JSONValue.null,
            "color": color.map { JSONValue.string(LightState.formatColor($0)) } ?? JSONValue.null,
            "effect": effect.map(JSONValue.int) ?? JSONValue.null,
            "brightness": brightness.map(JSONValue.int) ?? JSONValue.null,
            "speed": speed.map(JSONValue.int) ?? JSONValue.null,
        ]
    }
    /// Without the fields that stay as they are.
    public var changeJSON: JSONValue { .object(fields.filter { $0.value != .null }) }
}
