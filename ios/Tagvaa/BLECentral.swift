import CoreBluetooth
import Foundation
import TagvaaCore

enum BLEError: Error { case off, notFound, timeout, failed }

/// A connected Tag's sync service: Control writes with response; Control indications and Data
/// notifications come out as packets, in arrival order. Its state is touched on the main queue only.
final class BLETransport: TagTransport, @unchecked Sendable {
    let packets: AsyncStream<TagPacket>
    private let continuation: AsyncStream<TagPacket>.Continuation
    private let peripheral: CBPeripheral
    private let control: CBCharacteristic
    private var pendingWrite: CheckedContinuation<Void, Error>?
    private var closed = false

    init(peripheral: CBPeripheral, control: CBCharacteristic) {
        (packets, continuation) = AsyncStream.makeStream(of: TagPacket.self)
        self.peripheral = peripheral
        self.control = control
    }

    func write(_ request: Data) async throws {
        try await withCheckedThrowingContinuation { (c: CheckedContinuation<Void, Error>) in
            DispatchQueue.main.async { [self] in
                guard !closed else { return c.resume(throwing: TagError.closed) }
                pendingWrite = c
                peripheral.writeValue(request, for: control, type: .withResponse)
            }
        }
    }

    func received(_ p: TagPacket) { continuation.yield(p) }

    func wrote(_ error: Error?) {
        let c = pendingWrite
        pendingWrite = nil
        if let error { c?.resume(throwing: error) } else { c?.resume() }
    }

    func close() {
        closed = true
        continuation.finish()
        wrote(TagError.closed)
    }
}

/// Finds Tags advertising the sync service and opens their links, on the main queue.
@MainActor
final class BLECentral: NSObject {
    nonisolated static let service = CBUUID(string: "5a1d0001-7c4e-4f0b-9b8e-74616776610a")
    nonisolated static let control = CBUUID(string: "5a1d0002-7c4e-4f0b-9b8e-74616776610a")
    nonisolated static let data = CBUUID(string: "5a1d0003-7c4e-4f0b-9b8e-74616776610a")
    static let connectTimeout: TimeInterval = 15

    private var central: CBCentralManager?
    private var onSeen: (@MainActor (UUID) -> Void)?
    private var onState: (@MainActor (CBManagerState) -> Void)?
    private var opening: [UUID: CheckedContinuation<TagTransport, Error>] = [:]
    private var found: [UUID: (control: CBCharacteristic, data: CBCharacteristic)] = [:]
    private var links: [UUID: BLETransport] = [:]

    /// Scans for the sync service; `seen` gets each advertisement's peripheral, `state` each change of Bluetooth's state.
    /// The first start creates the manager, which is when iOS asks for Bluetooth permission.
    func start(_ seen: @escaping @MainActor (UUID) -> Void, state: @escaping @MainActor (CBManagerState) -> Void) {
        onSeen = seen
        onState = state
        guard let central else {
            central = CBCentralManager(delegate: self, queue: .main)
            return
        }
        state(central.state)
        if central.state == .poweredOn { scan() }
    }

    func stop() {
        onSeen = nil
        if central?.state == .poweredOn { central?.stopScan() }
    }

    private func scan() {
        central?.scanForPeripherals(withServices: [Self.service], options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
    }

    /// Connects, finds both characteristics and subscribes to them.
    func connect(_ id: UUID) async throws -> TagTransport {
        guard let central, central.state == .poweredOn else { throw BLEError.off }
        guard let p = central.retrievePeripherals(withIdentifiers: [id]).first else { throw BLEError.notFound }
        return try await withCheckedThrowingContinuation { c in
            opening[id] = c
            p.delegate = self
            central.connect(p)
            DispatchQueue.main.asyncAfter(deadline: .now() + Self.connectTimeout) { [weak self] in
                MainActor.assumeIsolated { self?.fail(p, BLEError.timeout) }
            }
        }
    }

    func disconnect(_ id: UUID) {
        if let central, let p = central.retrievePeripherals(withIdentifiers: [id]).first { central.cancelPeripheralConnection(p) }
        ended(id)
    }

    func disconnectAll() {
        for id in Set(opening.keys).union(links.keys) { disconnect(id) }
    }

    private func fail(_ p: CBPeripheral, _ error: Error) {
        guard let c = opening.removeValue(forKey: p.identifier) else { return }
        found[p.identifier] = nil
        central?.cancelPeripheralConnection(p)
        c.resume(throwing: error)
    }

    private func ended(_ id: UUID) {
        found[id] = nil
        opening.removeValue(forKey: id)?.resume(throwing: BLEError.failed)
        links.removeValue(forKey: id)?.close()
    }
}

extension BLECentral: CBCentralManagerDelegate {
    nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        MainActor.assumeIsolated {
            onState?(central.state)
            if central.state == .poweredOn {
                if onSeen != nil { scan() }
            } else {
                for id in Set(opening.keys).union(links.keys) { ended(id) }
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                                    advertisementData: [String: Any], rssi RSSI: NSNumber) {
        let id = peripheral.identifier
        MainActor.assumeIsolated { onSeen?(id) }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        peripheral.discoverServices([Self.service])
    }

    nonisolated func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated { fail(peripheral, error ?? BLEError.failed) }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral,
                                    error: Error?) {
        let id = peripheral.identifier
        MainActor.assumeIsolated { ended(id) }
    }
}

extension BLECentral: CBPeripheralDelegate {
    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        MainActor.assumeIsolated {
            guard error == nil, let s = peripheral.services?.first(where: { $0.uuid == Self.service }) else {
                return fail(peripheral, error ?? BLEError.failed)
            }
            peripheral.discoverCharacteristics([Self.control, Self.data], for: s)
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        MainActor.assumeIsolated {
            let cs = service.characteristics ?? []
            guard error == nil, let control = cs.first(where: { $0.uuid == Self.control }),
                  let data = cs.first(where: { $0.uuid == Self.data }) else { return fail(peripheral, error ?? BLEError.failed) }
            found[peripheral.identifier] = (control, data)
            peripheral.setNotifyValue(true, for: control)
            peripheral.setNotifyValue(true, for: data)
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic,
                                error: Error?) {
        MainActor.assumeIsolated {
            let id = peripheral.identifier
            guard error == nil else { return fail(peripheral, error!) }
            guard let f = found[id], f.control.isNotifying, f.data.isNotifying,
                  let c = opening.removeValue(forKey: id) else { return }
            let t = BLETransport(peripheral: peripheral, control: f.control)
            links[id] = t
            c.resume(returning: t)
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated {
            guard error == nil, let t = links[peripheral.identifier], let value = characteristic.value else { return }
            if characteristic.uuid == Self.control {
                t.received(.response(value))
            } else if characteristic.uuid == Self.data {
                t.received(.frame(value))
            }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated { links[peripheral.identifier]?.wrote(error) }
    }
}
