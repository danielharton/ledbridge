import CoreBluetooth
import Foundation
import LedBridgeCore

/// Finds LED controllers nearby and keeps a connection to the chosen one. Everything happens on
/// the main queue.
final class StripConnection: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    enum Status: Equatable {
        case off, notAllowed, noStrip, searching, connecting, ready
    }
    var onStatus: ((Status) -> Void)?
    var onFound: ((_ name: String, _ signal: Int) -> Void)?

    private static let service = CBUUID(string: "FFE0")
    private static let characteristic = CBUUID(string: "FFE1")

    private var central: CBCentralManager?
    private var peripheral: CBPeripheral?
    private var output: CBCharacteristic?
    private var wanted: String?
    private var password = LedProtocol.defaultPassword
    private var listing = false
    private var attempt = 0
    private(set) var status = Status.searching {
        didSet { if status != oldValue { onStatus?(status) } }
    }

    /// Asks for the Bluetooth permission the first time.
    private func start() {
        if central == nil { central = CBCentralManager(delegate: self, queue: .main) }
    }
    /// A nil name lets go of the strip.
    func use(_ name: String?, password: String) {
        wanted = name
        self.password = password
        disconnect()
        status = name == nil ? .noStrip : .searching
        start()
        update()
    }
    func list(_ on: Bool) {
        listing = on
        start()
        update()
    }

    private func disconnect() {
        attempt += 1
        output = nil
        if let p = peripheral {
            peripheral = nil
            p.delegate = nil
            central?.cancelPeripheralConnection(p)
        }
    }
    private func update() {
        guard let central else { return }
        switch central.state {
        case .poweredOn: break
        case .unauthorized:
            status = .notAllowed
            return
        case .poweredOff, .unsupported:
            status = .off
            return
        default: return
        }
        let searching = wanted != nil && peripheral == nil
        if listing || searching {
            // Restarting makes a running search report known devices again.
            central.scanForPeripherals(
                withServices: nil, options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
        } else {
            central.stopScan()
        }
        if wanted == nil {
            status = .noStrip
        } else if searching {
            status = .searching
        }
    }
    private func retry() {
        disconnect()
        update()
    }

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        if central.state != .poweredOn { disconnect() }
        update()
    }
    func centralManager(
        _ central: CBCentralManager, didDiscover found: CBPeripheral,
        advertisementData: [String: Any], rssi: NSNumber
    ) {
        let advertised = advertisementData[CBAdvertisementDataLocalNameKey] as? String
        guard let name = advertised ?? found.name, LedProtocol.accepted(name) else { return }
        if listing { onFound?(name, rssi.intValue) }
        guard name == wanted, peripheral == nil else { return }
        peripheral = found
        found.delegate = self
        status = .connecting
        if !listing { central.stopScan() }
        central.connect(found)
        attempt += 1
        let current = attempt
        DispatchQueue.main.asyncAfter(deadline: .now() + 15) { [weak self] in
            guard let self, self.attempt == current, self.status != .ready else { return }
            self.retry()
        }
    }
    func centralManager(_ central: CBCentralManager, didConnect p: CBPeripheral) {
        p.discoverServices([StripConnection.service])
    }
    func centralManager(
        _ central: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?
    ) {
        if p === peripheral { retry() }
    }
    func centralManager(
        _ central: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?
    ) {
        if p === peripheral { retry() }
    }
    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard let s = p.services?.first(where: { $0.uuid == StripConnection.service }) else {
            return retry()
        }
        p.discoverCharacteristics([StripConnection.characteristic], for: s)
    }
    func peripheral(
        _ p: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?
    ) {
        let all = service.characteristics ?? []
        guard let c = all.first(where: { $0.uuid == StripConnection.characteristic }) else {
            return retry()
        }
        // The original app also waits before logging in; the controller needs a moment.
        let current = attempt
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in
            guard let self, self.attempt == current, p === self.peripheral else { return }
            let login = LedProtocol.login(
                password: self.password, now: Date(), calendar: Calendar(identifier: .gregorian))
            p.writeValue(Data(login), for: c, type: .withoutResponse)
            self.output = c
            self.status = .ready
        }
    }

    /// Like the original app, leaves 50 ms between commands.
    func send(_ commands: [[UInt8]], completion: @escaping (Bool) -> Void) {
        guard let output, let peripheral, status == .ready else { return completion(false) }
        guard let first = commands.first else { return completion(true) }
        peripheral.writeValue(Data(first), for: output, type: .withoutResponse)
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.05) { [weak self] in
            guard let self else { return completion(false) }
            self.send(Array(commands.dropFirst()), completion: completion)
        }
    }
}
