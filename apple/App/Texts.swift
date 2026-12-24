import Foundation

/// The language is that of the device, or the one chosen for this app in the system's settings.
func L(_ english: String, _ values: String...) -> String {
    let text = Bundle.main.localizedString(forKey: english, value: english, table: nil)
    let arguments: [CVarArg] = values.map { $0 as NSString }
    return arguments.isEmpty ? text : String(format: text, arguments: arguments)
}
var isRomanian: Bool { Bundle.main.preferredLocalizations.first?.hasPrefix("ro") == true }
