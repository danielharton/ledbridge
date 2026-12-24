import LedBridgeCore
import SwiftUI

@main
struct LedBridgeApp: App {
    @StateObject private var model = LightModel()

    var body: some Scene {
        #if os(macOS)
            Window("LED Bridge", id: "main") {
                MainView().environmentObject(model).frame(minWidth: 380, minHeight: 620)
            }
            .defaultSize(width: 420, height: 760)
        #else
            WindowGroup { MainView().environmentObject(model) }
        #endif
    }
}

#if os(macOS)
    var deviceName: String { Host.current().localizedName ?? "Mac" }
    func copy(_ text: String) {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
    }
#else
    var deviceName: String { UIDevice.current.name }
    func copy(_ text: String) { UIPasteboard.general.string = text }
#endif
