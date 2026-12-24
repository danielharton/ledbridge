import CoreImage.CIFilterBuiltins
import LedBridgeCore
import SwiftUI

struct MainView: View {
    private enum Sheet: String, Identifiable {
        case strip, pairing
        var id: String { rawValue }
    }
    private static let swatches = [
        0xffffff, 0xffb46b, 0xff0000, 0xff7a00, 0xffff00, 0x00ff00, 0x00ffff, 0x0000ff, 0xff00ff,
    ]
    @EnvironmentObject private var model: LightModel
    @State private var sheet: Sheet?
    @State private var address = ""
    @State private var tokenName = ""
    @State private var command: String?

    var body: some View {
        Form {
            Section {
                VStack(alignment: .leading, spacing: 4) {
                    Text(verbatim: model.strip ?? "LED Bridge").font(.headline)
                    Text(verbatim: model.status).foregroundColor(.secondary)
                }
                .accessibilityElement(children: .combine)
            }
            Section { controls }.disabled(!model.connected)
            Section(header: Text(verbatim: L("Connect to"))) { route }
            Section(header: Text(verbatim: L("API for other devices"))) { api }
        }
        .formStyle(.grouped)
        .sheet(item: $sheet) { which in
            switch which {
            case .strip: StripSheet().environmentObject(model)
            case .pairing: PairingSheet(code: model.pairingCode)
            }
        }
        .onAppear {
            address = model.saved.phoneAddress
            if model.needsStrip { sheet = .strip }
        }
    }

    @ViewBuilder private var controls: some View {
        HStack {
            Button(L("Light on")) { model.set(LightState(power: true)) }
            Spacer()
            Button(L("Light off")) { model.set(LightState(power: false)) }
        }
        .buttonStyle(.bordered)
        if model.family?.hasColor ?? true {
            ColorWheel(rgb: model.light.color) { model.set(LightState(color: $0)) }
                .frame(maxWidth: .infinity)
                .frame(height: 260)
                .opacity(model.connected ? 1 : 0.35)
            HStack {
                ForEach(MainView.swatches, id: \.self) { rgb in
                    Button {
                        model.set(LightState(color: rgb))
                    } label: {
                        Circle().fill(Color(rgb: rgb)).overlay(Circle().stroke(.secondary))
                            .frame(width: 26, height: 26)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(Text(verbatim: LightState.formatColor(rgb)))
                    .frame(maxWidth: .infinity)
                }
            }
        }
        PercentSlider(title: L("Brightness"), value: model.light.brightness ?? 100) {
            model.set(LightState(brightness: $0))
        }
        if let effects = model.family?.effects, !effects.isEmpty {
            Picker(L("Effect"), selection: effect) {
                Text(verbatim: L("None (solid color)")).tag(-1)
                ForEach(effects) { Text(verbatim: $0.name(romanian: isRomanian)).tag($0.id) }
            }
            PercentSlider(title: L("Effect speed"), value: model.light.speed ?? 50) {
                model.set(LightState(speed: $0))
            }
        }
    }
    private var effect: Binding<Int> {
        Binding(
            get: { model.light.effect ?? -1 },
            set: { model.set($0 < 0 ? LightState(color: 0xffffff) : LightState(effect: $0)) })
    }

    @ViewBuilder private var route: some View {
        Picker(
            L("Connection"),
            selection: Binding(get: { model.saved.usesPhone }, set: { model.usePhone($0) })
        ) {
            Text(verbatim: L("Strip, directly")).tag(false)
            Text(verbatim: L("Phone, over LAN")).tag(true)
        }
        if model.saved.usesPhone {
            TextField(L("Address of the phone"), text: $address)
                .onSubmit { model.setPhoneAddress(address) }
                .autocorrectionDisabled()
            Button(L("Connect")) { model.setPhoneAddress(address) }
            Button(L("Show the pairing code")) { sheet = .pairing }
        } else {
            Button(L("Choose LED strip")) { sheet = .strip }
        }
    }

    @ViewBuilder private var api: some View {
        Toggle(
            L("Let other devices use the API"),
            isOn: Binding(get: { model.saved.apiEnabled }, set: { model.enableApi($0) }))
        if model.saved.apiEnabled {
            Text(verbatim: model.apiProblem ?? L("The API runs at %@", model.apiAddress))
                .textSelection(.enabled)
            Text(verbatim: L("It works while this app is open.")).foregroundColor(.secondary)
            ForEach(model.saved.apiClients) { client in
                HStack {
                    Text(verbatim: client.name)
                    Spacer()
                    Button(L("Remove"), role: .destructive) { model.removeClient(client) }
                }
            }
            TextField(L("Name of the device or script"), text: $tokenName)
            Button(L("Create API token")) {
                let name = tokenName.trimmingCharacters(in: .whitespaces)
                command = model.createToken(name.isEmpty ? L("API token") : name)
                tokenName = ""
            }
            if let command {
                Text(verbatim: L("The token is shown only once. This command turns the light on:"))
                Text(verbatim: command).font(.footnote.monospaced()).textSelection(.enabled)
                Button(L("Copy command")) {
                    copy(command)
                    self.command = nil
                }
            }
        }
    }
}

/// Sends while dragging, and shows what the light reports the rest of the time.
struct PercentSlider: View {
    let title: String
    let value: Int
    let changed: (Int) -> Void
    @State private var dragged: Double?

    var body: some View {
        VStack(alignment: .leading) {
            Text(verbatim: "\(title): \(Int(dragged ?? Double(value)))")
            Slider(
                value: Binding(
                    get: { dragged ?? Double(value) },
                    set: {
                        if Int($0) != Int(dragged ?? Double(value)) { changed(Int($0)) }
                        dragged = $0
                    }), in: 0...100
            ) { editing in
                if !editing { dragged = nil }
            }
            .accessibilityLabel(Text(verbatim: title))
        }
    }
}

extension Color {
    init(rgb: Int) {
        self.init(
            red: Double(rgb >> 16 & 255) / 255, green: Double(rgb >> 8 & 255) / 255,
            blue: Double(rgb & 255) / 255)
    }
}

/// Hue around the circle, saturation from the center. Brightness has its own slider.
struct ColorWheel: View {
    let rgb: Int?
    let picked: (Int) -> Void
    @State private var dragged: Int?

    private static let hues: [Color] = (0...12).map {
        Color(rgb: ColorWheel.color(hue: Double($0) / 12, saturation: 1))
    }
    static func color(hue: Double, saturation: Double) -> Int {
        func channel(_ n: Double) -> Int {
            let k = (n + hue * 6).truncatingRemainder(dividingBy: 6)
            return Int((255 * (1 - saturation * max(0, min(k, 4 - k, 1)))).rounded())
        }
        return channel(5) << 16 | channel(3) << 8 | channel(1)
    }
    static func hueAndSaturation(_ rgb: Int) -> (hue: Double, saturation: Double) {
        let r = Double(rgb >> 16 & 255)
        let g = Double(rgb >> 8 & 255)
        let b = Double(rgb & 255)
        let high = max(r, g, b)
        let range = high - min(r, g, b)
        guard range > 0 else { return (0, 0) }
        var h: Double
        if high == r {
            h = (g - b) / range
        } else if high == g {
            h = 2 + (b - r) / range
        } else {
            h = 4 + (r - g) / range
        }
        if h < 0 { h += 6 }
        return (h / 6, range / high)
    }

    var body: some View {
        GeometryReader { area in
            let side = min(area.size.width, area.size.height)
            let radius = side / 2
            let shown = dragged ?? rgb ?? 0xffffff
            let mark = ColorWheel.hueAndSaturation(shown)
            let angle: Double = mark.hue * 2 * Double.pi
            let distance: Double = mark.saturation * Double(radius)
            ZStack {
                Circle().fill(AngularGradient(colors: ColorWheel.hues, center: .center))
                Circle().fill(
                    RadialGradient(
                        colors: [Color.white, Color.white.opacity(0)], center: .center, startRadius: 0,
                        endRadius: radius))
                Circle().fill(Color(rgb: shown)).frame(width: 22, height: 22)
                    .overlay(Circle().stroke(.white, lineWidth: 3)).shadow(radius: 2)
                    .offset(x: CGFloat(cos(angle) * distance), y: CGFloat(sin(angle) * distance))
            }
            .frame(width: side, height: side)
            .contentShape(Circle())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { drag in
                        let x = Double(drag.location.x - radius)
                        let y = Double(drag.location.y - radius)
                        let turn: Double = atan2(y, x) / (2 * Double.pi)
                        let c = ColorWheel.color(
                            hue: turn < 0 ? turn + 1 : turn,
                            saturation: min(1, hypot(x, y) / Double(radius)))
                        if c != dragged { picked(c) }
                        dragged = c
                    }
                    .onEnded { _ in dragged = nil }
            )
            .position(x: area.size.width / 2, y: area.size.height / 2)
        }
        .accessibilityLabel(Text(verbatim: L("Color wheel")))
    }
}

struct StripSheet: View {
    @EnvironmentObject private var model: LightModel
    @Environment(\.dismiss) private var dismiss
    @State private var chosen: String?
    @State private var password = LedProtocol.defaultPassword

    private func detail(_ f: LightModel.Found) -> String {
        if LedProtocol.family(f.name) == nil { return L("Not supported") }
        guard let signal = f.signal else { return L("Current strip") }
        return signal > -65
            ? L("Strong signal") : signal > -80 ? L("Medium signal") : L("Weak signal")
    }
    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(verbatim: L("LED strips nearby")).font(.headline)
            Text(
                verbatim: L(
                    "Devices whose name starts with LED. If yours is missing, close other apps connected to it and move closer."
                )
            ).font(.subheadline)
            List(model.found) { f in
                Button {
                    chosen = f.name
                } label: {
                    HStack {
                        VStack(alignment: .leading) {
                            Text(verbatim: f.name)
                            Text(verbatim: detail(f)).font(.caption).foregroundColor(.secondary)
                        }
                        Spacer()
                        if chosen == f.name { Image(systemName: "checkmark") }
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .disabled(LedProtocol.family(f.name) == nil)
            }
            .frame(minHeight: 180)
            Text(verbatim: L("Password (most strips use A1234567)"))
            TextField(L("Password"), text: $password).textFieldStyle(.roundedBorder)
                .autocorrectionDisabled()
            HStack {
                Button(L("Cancel")) { dismiss() }
                Spacer()
                Button(L("Use this strip")) {
                    if let chosen { model.useStrip(chosen, password: password) }
                    dismiss()
                }
                .buttonStyle(.borderedProminent)
                .disabled(chosen == nil || !LedProtocol.validPassword(password))
            }
        }
        .padding()
        .frame(minWidth: 320, minHeight: 420)
        .onAppear {
            chosen = model.saved.strip
            password = model.saved.password
            model.search(true)
        }
        .onDisappear { model.search(false) }
    }
}

struct PairingSheet: View {
    let code: String
    @Environment(\.dismiss) private var dismiss

    private var image: CGImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(code.utf8)
        filter.correctionLevel = "M"
        guard
            let output = filter.outputImage?.transformed(by: CGAffineTransform(scaleX: 8, y: 8))
        else { return nil }
        return CIContext().createCGImage(output, from: output.extent)
    }
    var body: some View {
        VStack(spacing: 16) {
            Text(
                verbatim: L(
                    "In LED Bridge on your phone, tap “Pair a computer” and scan this code. Keep the code private."
                ))
            if let image {
                Image(decorative: image, scale: 1).interpolation(.none).resizable().scaledToFit()
                    .padding().background(Color.white).frame(maxWidth: 320)
            }
            Button(L("Close")) { dismiss() }
        }
        .padding()
        .frame(minWidth: 320)
    }
}
