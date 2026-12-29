import Foundation
import Combine
import CoreBluetooth

public struct Device: Identifiable {
    public let id: UUID
    public let name: String
    public let rssi: Int
    public init(id: UUID, name: String, rssi: Int) {
        self.id = id; self.name = name; self.rssi = rssi
    }
}

public enum Phase {
    case idle, scanning, connecting, inspecting, negotiating, waiting, sending, verifying, ready, rebooting, ended, cancelled, failed
}

public struct Metrics {
    public var sent = 0, consumed = 0, length = 0, packets = 0, polls = 0
    public var stalls = 0, window = 0, payload = 0
    public var blocked = 0.0, elapsed = 0.0, receiving = 0.0, rate = 0.0
    public var encoding = ""
    public init() {}
    public var line: String {
        String(format: "%@ ack=%d/%d sent=%d packets=%d window=%d payload=%d wire=%.2f KiB/s backpressure=%d/%.3fs polls=%d",
               encoding, consumed, length, sent, packets, window, payload, rate, stalls, blocked, polls)
    }
}

private func uuid(_ n: String) -> CBUUID { CBUUID(string: "fbb1000\(n)-29dc-4d46-b1f4-6c527632b45d") }
private var now: Double { ProcessInfo.processInfo.systemUptime }

/// UI sessions stay on the main queue. The CLI creates an unobserved session
/// on its own serial queue and dispatches all session operations there.
public final class Engine: NSObject, ObservableObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    @Published public private(set) var devices: [Device] = []
    @Published public private(set) var phase: Phase = .idle
    @Published public private(set) var message = ""
    @Published public private(set) var metrics = Metrics()
    /// CLI callers may leave immediately after a verified READY without waiting for automatic reboot.
    public var exitAtReady = false
    public var report: (String) -> Void = { _ in }
    public var discovered: (Device) -> Void = { _ in }
    public var completed: (Bool) -> Void = { _ in }
    public var canCancel: Bool { [.scanning,.connecting,.inspecting,.negotiating,.waiting,.sending].contains(phase) }

    private var turbo = false, reversed = false, rvSupported = false
    private var rendezvous: CBPeripheralManager?
    private let token = UUID()
    private var switchingRoles = false, oldDisconnected = false, subscribed = false
    private var central: CBCentralManager?
    private var found: [UUID: CBPeripheral] = [:]
    private var peer: CBPeripheral?
    private var chars: [CBUUID: CBCharacteristic] = [:]
    private var reads: [CBUUID] = []
    private var retry = InitialLinkRetry()
    private var reconnectPending = false
    private var initial: Status?
    private var caps = Capabilities()
    private var preErase = false
    private var image: Firmware!
    private var deltaSidecar: Data?
    private var xzSidecar: Data?
    private var mode = Mode.auto
    private var transfer: Transfer!
    private let prepareQueue = DispatchQueue(label: "ota.prepare", qos: .userInitiated)
    private var compression: FullImageCompression!
    private var precomputeTime = 0.0
    private var flow = Window(fast: false, requested: 64)
    private var requested = 64
    private var autoReboot = false
    private var control: UInt8?
    private var backpressure = BackpressureRecovery()
    private var secondHeaderSent = false, received = false, finished = false
    private let sessionQueue: DispatchQueue
    private var timer: DispatchSourceTimer?
    public override init() {
        sessionQueue = .main
        super.init()
    }
    public init(cliQueue: DispatchQueue) {
        sessionQueue = cliQueue
        super.init()
    }
    private var deadline = 0.0, begin = 0.0, receive = 0.0, lastProgress = 0.0
    private var connectRequested = 0.0, finishRequested = 0.0
    private var lastPoll = 0.0, lastDisplay = 0.0, lastReport = 0.0
    private var blockedAt: Double?
    private var blockedTime = 0.0, stalls = 0, polls = 0
    private var mtu = 0
    private var boardState: BoardState?
    private let dataUUID = uuid("3")
    private var service: CBUUID { uuid("1") }

    public func scan() {
        guard phase == .idle else { return }
        change(.scanning, tr("Scanning for nearby boards…", "正在搜索附近的开发板…"))
        central = CBCentralManager(delegate: self, queue: sessionQueue)
        let source = DispatchSource.makeTimerSource(queue: sessionQueue)
        source.schedule(deadline: .now() + .milliseconds(100), repeating: .milliseconds(100))
        source.setEventHandler { [weak self] in self?.tick() }
        timer = source
        source.resume()
    }

    public func start(id: UUID, target: Firmware, delta: Data?, xz: Data? = nil,
                      mode: Mode, window: Int, reboot: Bool, turbo: Bool = false) {
        guard phase == .scanning, let device = found[id], (1...64).contains(window) else {
            fail(tr("Select a discovered board and window 1–64", "请选择已发现的设备，窗口范围为 1–64")); return
        }
        central?.stopScan()
        image = target; deltaSidecar = delta; xzSidecar = xz
        compression = FullImageCompression(target)
        self.mode = mode; requested = window; autoReboot = reboot; self.turbo = turbo
        peer = device; device.delegate = self
        connectRequested = now
        deadline = connectRequested + 25
        change(.connecting, tr("Connecting to the selected board…", "正在连接选中的开发板…"))
        central?.connect(device)
    }

    public func cancel() {
        guard canCancel else { return }
        if begin > 0 {
            // Queue behind any pending header. No data is sent once cancelled.
            peer?.writeValue(Data([4]), for: chars[uuid("2")]!, type: .withResponse)
            deadline = now + 2
            change(.cancelled, tr("Stopping transfer…", "正在停止传输…"))
        } else {
            change(.cancelled, tr("Cancelled", "已取消"))
            finish(false)
        }
    }

    public func reboot() {
        guard phase == .ready, !finished, peer?.state == .connected else { return }
        if control != nil { autoReboot = true; return }
        change(.rebooting, tr("Reboot requested. Check the first boot on the board.", "已请求重启，请在开发板上检查首次启动结果。"))
        deadline = now + 3
        write(Data([5]))
    }

    private func change(_ next: Phase, _ text: String) {
        phase = next; message = text; report(text)
    }
    private func fail(_ text: String) {
        guard !finished else { return }
        let hint = turbo && begin == 0 ? tr(" Try normal mode.", " 可改用普通模式。") : ""
        change(.failed, text + hint)
        finish(false)
    }
    private func finish(_ success: Bool) {
        guard !finished else { return }
        finished = true; timer?.cancel()
        if let manager = rendezvous, manager.state == .poweredOn {
            manager.stopAdvertising()
            manager.removeAllServices()
        }
        rendezvous = nil
        central?.stopScan()
        if let peer { central?.cancelPeripheralConnection(peer) }
        completed(success)
    }
    private func tick() {
        guard !finished else { return }
        let t = now
        if deadline > 0 && t >= deadline {
            switch phase {
            case .cancelled: change(.cancelled, tr("Cancelled locally", "本地已取消")); finish(false)
            case .ready:
                change(.ended, tr("READY observed. Check the first boot on the board.", "已收到 READY，请在开发板上核实首次启动。"))
                finish(true)
            case .rebooting: fail(tr("READY observed. Reboot request unconfirmed.", "已收到 READY，重启请求未获确认。"))
            default: fail(tr("Timed out during ", "操作超时 ") + String(describing: phase))
            }
            return
        }
        if phase == .sending { pump(); if phase == .sending { display() } }
        if [.waiting,.sending,.verifying].contains(phase),
           t - lastProgress > 0.45, t - lastPoll > 0.75 {
            lastPoll = t; polls += 1
            peer?.readValue(for: chars[uuid("4")]!)
        }
    }

    public func centralManagerDidUpdateState(_ central: CBCentralManager) {
        guard !finished else { return }
        switch central.state {
        case .poweredOn:
            if phase == .scanning { central.scanForPeripherals(withServices: [service]) }
        case .unknown, .resetting: break
        case .unauthorized: fail(tr("Allow Bluetooth in Privacy & Security", "请在隐私与安全性中允许蓝牙访问"))
        default: fail(tr("Bluetooth unavailable. Check system settings.", "蓝牙不可用，请检查系统设置。"))
        }
    }
    public func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                               advertisementData: [String: Any], rssi RSSI: NSNumber) {
        guard phase == .scanning, found[peripheral.identifier] == nil else { return }
        found[peripheral.identifier] = peripheral
        let device = Device(id: peripheral.identifier,
                            name: advertisementData[CBAdvertisementDataLocalNameKey] as? String ?? peripheral.name ?? "FastOTA",
                            rssi: RSSI.intValue)
        devices.append(device); discovered(device)
    }
    private func retryInitialLink(_ disconnected: CBPeripheral) -> Bool {
        guard !finished, phase == .connecting || phase == .inspecting, let peer,
              peer === disconnected, let central else { return false }
        if reconnectPending { return true }
        guard let wait = retry.delay(selected: peer.identifier, disconnected: disconnected.identifier,
                                     started: begin > 0, handoff: switchingRoles || reversed),
              now + wait < deadline else { return false }
        chars.removeAll(); reads.removeAll(); initial = nil; caps = Capabilities()
        rvSupported = false; control = nil; reconnectPending = true
        change(.connecting, tr("Reconnecting to the same board before BEGIN…",
                               "正在重新连接原开发板，尚未发送 BEGIN…"))
        sessionQueue.asyncAfter(deadline: .now() + wait) { [weak self] in
            guard let self, !self.finished, self.phase == .connecting, self.reconnectPending,
                  self.peer === peer, self.begin == 0, now < self.deadline else { return }
            self.reconnectPending = false
            central.connect(peer)
        }
        return true
    }

    public func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        guard !finished, !reconnectPending, phase == .connecting, peer === peripheral else { return }
        change(.inspecting, tr("Checking device and image…", "正在核对设备与镜像…"))
        peripheral.discoverServices([service])
    }
    public func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        guard !finished, peer === peripheral, !retryInitialLink(peripheral) else { return }
        fail(error?.localizedDescription ?? tr("Connection failed", "连接失败"))
    }
    public func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        guard !finished else { return }
        if switchingRoles && peripheral.identifier == peer?.identifier && !oldDisconnected {
            oldDisconnected = true
            report("RV01 initial link closed")
            reconnectIfReady()
            return
        }
        guard peer === peripheral, !retryInitialLink(peripheral) else { return }
        if phase == .cancelled { change(.cancelled, tr("Cancelled", "已取消")); finish(false) }
        else if phase == .ready || phase == .rebooting {
            change(.ended, tr("READY observed. Disconnected. First boot unknown.", "已收到 READY，连接已断开，首次启动结果未知。"))
            finish(false)
        }
        else { fail(tr("Disconnected. Outcome unconfirmed. Scan again.", "连接已断开，结果未确认，请重新搜索。")) }
    }
    public func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard !finished, phase == .inspecting else { return }
        guard error == nil, let s = p.services?.first(where: { $0.uuid == service }) else {
            fail(error?.localizedDescription ?? tr("Missing FastOTA service", "缺少 FastOTA 服务")); return
        }
        p.discoverCharacteristics(["2","3","4","5","6","9","a","b","c","e","f"].map(uuid), for: s)
    }
    public func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        guard !finished, phase == .inspecting else { return }
        for c in s.characteristics ?? [] { chars[c.uuid] = c }
        guard error == nil, let status = chars[uuid("4")], status.properties.contains([.read,.notify]),
              chars[uuid("2")]?.properties.contains(.write) == true,
              chars[uuid("3")]?.properties.contains(.writeWithoutResponse) == true,
              chars[uuid("b")]?.properties.contains(.read) == true else {
            fail(error?.localizedDescription ?? tr("Missing required GATT characteristics", "缺少必需的 GATT 特征")); return
        }
        p.setNotifyValue(true, for: status)
    }
    public func peripheral(_ p: CBPeripheral, didUpdateNotificationStateFor c: CBCharacteristic, error: Error?) {
        guard !finished, phase == .inspecting else { return }
        guard error == nil, c.isNotifying else { fail(tr("Status subscription failed", "状态订阅失败")); return }
        // Read the running digest and patch format only for a possible delta.
        let inspectDelta = deltaSidecar != nil && (mode == .auto || mode == .delta)
        let finalReads = inspectDelta ? ["4","b","5","6","9","a","e"] : ["4","b","5","9","e"]
        preErase = false
        let codecs = mode == .raw || mode == .delta || image.size < 65536 ? finalReads : finalReads + ["f"]
        reads = (turbo && !reversed ? ["4","b","c"] : codecs).map(uuid).filter {
            chars[$0]?.properties.contains(.read) == true
        }
        p.readValue(for: c)
    }
    public func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        guard !finished, phase != .cancelled else { return }
        do {
            let d = c.value ?? Data()
            if phase == .inspecting {
                guard reads.first == c.uuid else { return }
                if error != nil && (c.uuid == uuid("4") || c.uuid == uuid("b")) { throw error! }
                if error == nil {
                    switch c.uuid {
                    case uuid("4"): initial = try Status(d)
                    case uuid("b"): caps.product = String(data: d, encoding: .ascii) ?? ""
                    case uuid("c"): rvSupported = d == Data("RV01".utf8)
                    case uuid("5"): caps.zlib = d == Data("ZL01".utf8)
                    case uuid("6"): if d.count == 36 && d.prefix(4) == Data("DP01".utf8) { caps.base = Data(d.suffix(32)) }
                    case uuid("9"):
                        caps.fast = d.count == 10 && d.prefix(4) == Data("FT01".utf8)
                        if caps.fast { report("FT01 interval=\(Double(d.le(4,2))*1.25)ms phy=\(d[6])/\(d[7]) dle=\(d.le(8,2))") }
                    case uuid("a"): caps.compact = d == Data("DP02".utf8)
                    case uuid("f"): preErase = d == Data("PE01".utf8)
                    case uuid("e"): caps.xz = d == Data("XZ01".utf8)
                    default: break
                    }
                }
                reads.removeFirst()
                if let next = reads.first { p.readValue(for: chars[next]!) }
                else if turbo && !reversed { try negotiate() }
                else { try beginTransfer(p) }
            } else if c.uuid == uuid("4"), [.waiting,.sending,.verifying].contains(phase) {
                if let error { throw error }
                backpressure.statusArrived()
                try consume(Status(d))
            }
        } catch { fail(error.localizedDescription) }
    }
    private func beginTransfer(_ p: CBPeripheral) throws {
        guard let status = initial, status.state == .idle || status.state == .error else {
            throw Failure("Board is busy. Reconnect after reset.", "设备正在工作，请复位后重新连接。")
        }
        let requestedAt = now
        let target = compression!, patch = deltaSidecar, sidecar = xzSidecar, selected = mode, features = caps
        prepareQueue.async { [weak self] in
            let start = now
            let result = Result {
                try Transfer(target.image, deltaSidecar: patch, xzSidecar: sidecar, mode: selected,
                             caps: features, capacity: status.capacity, prepared: target)
            }
            let elapsed = now - start
            self?.sessionQueue.async { [weak self] in
                guard let self, !self.finished, self.phase == .inspecting, self.peer === p,
                      self.begin == 0, p.state == .connected else { return }
                do {
                    self.transfer = try result.get()
                    self.report(String(format: "PREPARE total=%.1fms wait=%.1fms",
                                       1000 * (self.precomputeTime + elapsed), 1000 * (now - requestedAt)))
                    self.sendHeader(p, status)
                } catch { self.fail(error.localizedDescription) }
            }
        }
    }

    private func sendHeader(_ p: CBPeripheral, _ status: Status) {
        flow = Window(fast: caps.fast, requested: requested)
        backpressure = BackpressureRecovery()
        mtu = p.maximumWriteValueLength(for: .withoutResponse)
        metrics.encoding = String(describing: transfer.encoding).uppercased()
        metrics.length = transfer.wire.count
        report("product=\(caps.product) slot=\(status.slot) capacity=\(status.capacity) ATTmax=\(mtu) FT01=\(caps.fast) base=\(caps.base?.hex ?? "-")")
        report("BEGIN \(metrics.encoding) wire=\(metrics.length) target=\(image.size) SHA256=\(image.fingerprint)")
        change(.waiting, tr("Compare the digest and press the physical button on the board.", "请核对摘要，并按下开发板上的实体确认键。"))
        begin = now; lastProgress = begin; deadline = begin + 150
        write(transfer.header(fast: caps.fast)[0])
    }
    private func write(_ d: Data) {
        control = d[0]
        peer?.writeValue(d, for: chars[uuid("2")]!, type: .withResponse)
    }
    public func peripheral(_ p: CBPeripheral, didWriteValueFor c: CBCharacteristic, error: Error?) {
        guard !finished else { return }
        if c.uuid == dataUUID {
            guard backpressure.awaitingResponse else { return }
            backpressure.responseWriteCompleted()
            if phase == .cancelled { return }
            if let error { fail(error.localizedDescription); return }
            pump()
            return
        }
        guard c.uuid == uuid("2") else { return }
        if phase == .cancelled {
            if control != nil { control = nil; return }
            change(.cancelled, tr("Cancelled", "已取消")); finish(false); return
        }
        if let error { fail(error.localizedDescription); return }
        guard let command = control else { return }
        control = nil
        switch command {
        case 9:
            report("RV01 switch acknowledged")
            // Once the board has acknowledged the handoff it can start
            // scanning on disconnect. Keep its timer as a fallback.
            if phase == .negotiating && switchingRoles && !oldDisconnected && peer === p {
                central?.cancelPeripheralConnection(p)
            }
        case 2: pump()
        case 3: if phase == .ready && autoReboot { reboot() }
        case 5:
            change(.ended, tr("Reboot request acknowledged. Check the first boot on the board.", "设备已应答重启请求，请在开发板上核实首次启动。"))
            finish(true)
        default:
            secondHeaderSent = true
            var second = transfer.header(fast: caps.fast)[1]
            if preErase && (transfer.encoding == .xz01 || transfer.encoding == .zl01) &&
                p.maximumWriteValueLength(for: .withResponse) >= 134 && mtu >= 134 {
                second.append(.word(image.size))
                second.append(image.data.prefix(112))
                report("PE01 target=\(image.size)")
            }
            write(second)
        }
    }
    private func consume(_ s: Status) throws {
        if s.state == .error || s.error != 0 {
            let names = ["unknown","protocol","length","cancel/disconnect","flash","SHA-256","image","resources","boot",
                         "missing or stale inputs","motion detected","power mode","insufficient power","device busy","device fault"]
            let zh = ["未知","协议","长度","取消或断开","闪存","摘要","镜像","资源","启动分区",
                      "状态缺失或过期","设备正在移动","电源模式不允许升级","供电不足","设备忙","设备故障"]
            let i = Int(s.error) < names.count ? Int(s.error) : 0
            throw Failure("Board error \(s.error) · \(names[i])", "设备错误 \(s.error) · \(zh[i])")
        }
        if s.state != boardState {
            boardState = s.state; report("state=\(String(describing: s.state).uppercased())")
        }
        if s.state == .confirm && phase == .waiting {
            message = tr("Press the board button to approve ", "请按开发板上的实体键确认 ") + image.fingerprint
        }
        if s.state == .prepare && phase == .waiting { message = tr("Preparing the inactive slot…", "正在准备备用分区…") }
        if s.state == .receive && phase != .verifying {
            guard secondHeaderSent, s.length == transfer.wire.count, s.capacity == initial?.capacity, s.slot == initial?.slot else { throw Failure("Unexpected RECEIVE", "接收状态或传输长度异常") }
            if !received {
                received = true; receive = now; lastProgress = receive
                change(.sending, tr("Transferring firmware", "正在发送固件"))
            }
            let previous = flow.ack
            try flow.update(s, mtu: mtu)
            if flow.ack > previous { lastProgress = now }
            deadline = lastProgress + 20
            pump()
        }
        if s.state == .ready {
            guard phase == .verifying, s.length == transfer.wire.count, s.ack == s.length else {
                throw Failure("Unexpected READY", "READY 状态异常")
            }
            display(force: true)
            report(String(format: "CONNECT→BEGIN=%.3fs RECEIVE→FINISH=%.3fs FINISH→READY=%.3fs",
                          begin - connectRequested, finishRequested - receive, now - finishRequested))
            report(String(format: "BEGIN→READY=%.3fs RECEIVE→READY=%.3fs target=%.2f KiB/s",
                          metrics.elapsed, metrics.receiving, Double(image.size)/1024/metrics.receiving))
            change(.ready, tr("READY · Verified and selected. First boot still pending.", "READY · 已验证并选定分区，尚待首次启动。"))
            deadline = now + 8
            if autoReboot && control == nil { reboot() }
            else if !autoReboot && exitAtReady { finish(true) }
        }
    }
    public func peripheralIsReady(toSendWriteWithoutResponse peripheral: CBPeripheral) { if peripheral === peer { pump() } }
    private func pump() {
        guard !finished, phase == .sending, control == nil, let p = peer, p.state == .connected else { return }
        guard !backpressure.awaitingResponse, let data = chars[dataUUID] else { return }
        while flow.writable(transfer.wire) {
            if !p.canSendWriteWithoutResponse {
                if blockedAt == nil { blockedAt = now; stalls += 1 }
                backpressure.queueBlocked(at: now)
                break
            }
            if let start = blockedAt { blockedTime += now-start; blockedAt = nil }
            backpressure.queueWritable()
            p.writeValue(flow.next(transfer.wire), for: data, type: .withoutResponse)
        }
        if flow.ack == transfer.wire.count {
            display(force: true)
            change(.verifying, tr("Verifying flash contents…", "正在回读校验闪存…"))
            finishRequested = now; lastProgress = finishRequested; deadline = lastProgress + 30
            write(Data([3]))
            return
        }
        guard backpressure.recoveryDue(at: now), data.properties.contains(.write) else { return }
        if backpressure.statusConfirmed {
            if backpressure.beginResponseWrite(at: now, allSentDataAcknowledged: flow.ack == flow.sent) {
                p.writeValue(flow.next(transfer.wire), for: data, type: .withResponse)
            }
            return
        }
        if backpressure.requestStatusIfDue(at: now) {
            lastPoll = now; polls += 1
            p.readValue(for: chars[uuid("4")]!)
        }
    }
    private func display(force: Bool = false) {
        let t = now
        guard force || t-lastDisplay >= 0.2 else { return }
        lastDisplay = t
        var m = metrics
        m.sent = flow.sent; m.consumed = flow.ack; m.packets = flow.packets
        m.window = flow.limit; m.payload = flow.payload; m.polls = polls
        m.stalls = stalls; m.blocked = blockedTime + (blockedAt.map { t-$0 } ?? 0)
        m.elapsed = t-begin; m.receiving = t-receive
        m.rate = Double(m.consumed)/1024/max(m.receiving,0.000001)
        metrics = m
        if force || t-lastReport >= 1 { lastReport = t; report(m.line) }
    }
}

extension Engine: CBPeripheralManagerDelegate {
    private func negotiate() throws {
        guard rvSupported, let initial, initial.state == .idle, caps.product == image.product,
              image.size <= initial.capacity else {
            throw Failure("RV01 unavailable, board busy or image incompatible.", "设备不支持 RV01、正在工作或镜像不匹配。")
        }
        change(.negotiating, tr("Turbo · Waiting for the selected board to reconnect…", "极速模式 · 等待所选开发板反向连接…"))
        // Overlap ordinary .bin compression with the RV01 handoff. Re-read
        // capabilities and validate the selected board on the final link.
        if (mode == .auto || mode == .full), deltaSidecar == nil {
            let target = compression!
            let warmXZ = xzSidecar == nil && chars[uuid("e")]?.properties.contains(.read) == true
            let warmZlib = chars[uuid("5")]?.properties.contains(.read) == true
            prepareQueue.async { [weak self] in
                let start = now
                if warmXZ { _ = target.xz }
                if warmZlib { _ = target.zlib }
                let elapsed = now - start
                self?.sessionQueue.async { [weak self] in self?.precomputeTime = elapsed }
            }
        }
        deadline = now + 15
        rendezvous = CBPeripheralManager(delegate: self, queue: sessionQueue)
    }

    public func peripheralManagerDidUpdateState(_ manager: CBPeripheralManager) {
        guard !finished, phase == .negotiating else { return }
        switch manager.state {
        case .poweredOn:
            let service = CBMutableService(type: CBUUID(nsuuid: token), primary: true)
            service.characteristics = [CBMutableCharacteristic(type: uuid("d"), properties: [.notify],
                                                               value: nil, permissions: [])]
            manager.add(service)
        case .unknown, .resetting: break
        default: fail(tr("Cannot advertise via Bluetooth.", "无法通过蓝牙广播。"))
        }
    }
    public func peripheralManager(_ manager: CBPeripheralManager, didAdd service: CBService, error: Error?) {
        guard !finished, phase == .negotiating, service.uuid == CBUUID(nsuuid: token) else { return }
        if let error { fail(error.localizedDescription); return }
        manager.startAdvertising([CBAdvertisementDataServiceUUIDsKey: [service.uuid]])
    }
    public func peripheralManagerDidStartAdvertising(_ manager: CBPeripheralManager, error: Error?) {
        guard !finished, phase == .negotiating, !switchingRoles else { return }
        if let error { fail(error.localizedDescription); return }
        switchingRoles = true
        report("RV01 advertising · sending 09")
        write(reverseCommand(token))
    }
    public func peripheralManager(_ manager: CBPeripheralManager, central subscriber: CBCentral,
                                  didSubscribeTo characteristic: CBCharacteristic) {
        guard !finished, phase == .negotiating, switchingRoles, characteristic.uuid == uuid("d"),
              subscriber.identifier == peer?.identifier, !subscribed else { return }
        manager.stopAdvertising()
        subscribed = true
        report("RV01 subscription from selected board")
        reconnectIfReady()
    }
    // Either callback can arrive first. Do not start a new connection until the old one has closed.
    private func reconnectIfReady() {
        guard oldDisconnected, subscribed, !reversed, let central, let id = peer?.identifier else { return }
        guard let device = central.retrievePeripherals(withIdentifiers: [id]).first(where: { $0.identifier == id }) else {
            fail(tr("Could not retrieve the selected board.", "无法重新取得所选设备。")); return
        }
        reversed = true; switchingRoles = false
        chars.removeAll(); reads.removeAll(); initial = nil; caps = Capabilities(); control = nil
        peer = device; device.delegate = self
        change(.connecting, tr("Turbo · Opening reverse link…", "极速模式 · 正在建立反向连接…"))
        central.connect(device)
    }
}
