import SwiftUI
import UniformTypeIdentifiers
#if SWIFT_PACKAGE
import FastOTAKit
#endif

@main
struct FastOTAApp: App {
    var body: some Scene {
        #if os(macOS)
        SwiftUI.Window("FastOTA", id: "sender") {
            Root().frame(minWidth: 540, minHeight: 630)
        }
        .defaultSize(width: 620, height: 750)
        .windowResizability(.contentMinSize)
        #else
        WindowGroup { Root() }
        #endif
    }
}

struct Root: View {
    @State private var engine = Engine()
    var body: some View {
        ScrollView {
            SenderView(engine: engine) {
                let next = Engine()
                engine = next
                next.scan()
            }
            .frame(maxWidth: 680)
            .frame(maxWidth: .infinity)
        }
        .background(Color.secondary.opacity(0.055))
    }
}

struct SenderView: View {
    @ObservedObject var engine: Engine
    let scan: () -> Void
    @Environment(\.colorScheme) private var scheme
    @State private var selected: UUID?
    @State private var firmware: Firmware?
    @State private var filename = ""
    @State private var delta: Data?
    @State private var deltaName = ""
    @State private var xz: Data?
    @State private var xzName = ""
    @State private var mode = Mode.auto
    @State private var window = 64
    @State private var turbo = false
    @State private var choosingDelta = false
    @State private var choosingXZ = false
    @State private var importing = false
    @State private var error = ""
    private var editable: Bool { [.idle,.scanning,.failed,.cancelled,.ended].contains(engine.phase) }
    private var m: Metrics { engine.metrics }
    private var accent: Color {
        scheme == .dark ? Color(red: 0.30, green: 0.83, blue: 0.79) : Color(red: 0.02, green: 0.40, blue: 0.42)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 15) {
            HStack(spacing: 12) {
                Image(systemName: "antenna.radiowaves.left.and.right")
                    .font(.title).foregroundStyle(scheme == .dark ? Color.black : Color.white)
                    .frame(width: 48, height: 48)
                    .background(accent, in: RoundedRectangle(cornerRadius: 14))
                VStack(alignment: .leading, spacing: 3) {
                    Text("FastOTA").font(.title.bold())
                    Text(tr("Bluetooth firmware update", "蓝牙固件更新")).foregroundStyle(.secondary)
                }
                Spacer()
                Text("ESP32-C3").font(.caption.monospaced().bold()).foregroundStyle(.secondary)
            }
            panel(tr("Nearby boards", "附近的开发板"), symbol: "dot.radiowaves.left.and.right") {
                HStack {
                    Text(engine.devices.isEmpty ? tr("Scan, then select one board.", "搜索并选择一块开发板。") :
                            tr("Match the device identifier.", "请核对设备标识。"))
                        .foregroundStyle(.secondary)
                    Spacer()
                    Button(engine.phase == .scanning ? tr("Stop", "停止") : tr("Scan", "搜索")) {
                        selected = nil
                        if engine.phase == .scanning { engine.cancel() } else { scan() }
                    }.disabled(!editable)
                }
                if engine.phase != .cancelled {
                    ForEach(engine.devices) { device in
                        Button {
                            selected = device.id
                        } label: {
                            HStack {
                                Image(systemName: selected == device.id ? "checkmark.circle.fill" : "circle")
                                    .foregroundStyle(accent)
                                VStack(alignment: .leading) {
                                    Text(device.name).fontWeight(.medium)
                                    Text(device.id.uuidString).font(.caption.monospaced()).foregroundStyle(.secondary)
                                        .textSelection(.enabled)
                                }
                                Spacer()
                                Text("\(device.rssi) dBm").font(.caption.monospacedDigit())
                            }.contentShape(Rectangle())
                        }.buttonStyle(.plain).disabled(engine.phase != .scanning)
                    }
                }
            }
            panel(tr("Firmware", "固件文件"), symbol: "doc.badge.arrow.up") {
                fileRow(tr("Application .bin", "应用镜像 .bin"), filename, 0)
                if let fw = firmware {
                    Text("\(fw.product)  ·  \(fw.version)  ·  \(fw.size) B").font(.callout)
                    Text("SHA-256   \(fw.fingerprint)").font(.body.monospaced().bold()).textSelection(.enabled)
                }
                Divider()
                fileRow(tr("Optional delta .dp / .dp2", "可选差分 .dp / .dp2"), deltaName, 1)
                fileRow(tr("Optional XZ01 .fxz", "可选 XZ01 .fxz"), xzName, 2)
                if !error.isEmpty { Text(error).foregroundStyle(.red) }
            }.disabled(!editable)
            panel(tr("Transfer", "传输设置"), symbol: "slider.horizontal.3") {
                Picker(tr("Mode", "模式"), selection: $mode) {
                    Text(tr("Auto", "自动压缩")).tag(Mode.auto)
                    Text(tr("Raw", "原始")).tag(Mode.raw)
                    Text(tr("Full", "完整镜像")).tag(Mode.full)
                    Text(tr("Delta", "差分")).tag(Mode.delta)
                }.pickerStyle(.segmented).labelsHidden()
                if mode == .auto {
                    Text(tr("Choose a .bin. Compression is automatic when supported.",
                            "选择 .bin 即可，设备支持时会自动压缩。"))
                        .font(.caption).foregroundStyle(.secondary)
                }
                Stepper(value: $window, in: 1...64) {
                    HStack { Text(tr("Packet window", "发送窗口")); Text("\(window)").monospacedDigit().bold() }
                }
                Toggle(tr("Turbo · reverse link (RV01)", "极速模式 · 反向连接（RV01）"), isOn: $turbo)
                if mode == .delta && delta == nil {
                    Text(tr("Choose a delta file to continue.", "请先选择差分文件。")).font(.callout)
                }
            }.disabled(!editable)
            status
            HStack {
                if engine.canCancel && engine.phase != .scanning {
                    Button(tr("Cancel", "取消"), role: .destructive) { engine.cancel() }
                }
                Spacer()
                if engine.phase == .ready {
                    Button(tr("Reboot now", "立即重启")) { engine.reboot() }
                        .buttonStyle(.borderedProminent).controlSize(.large)
                } else {
                    Button(tr("Start update", "开始更新")) {
                        guard let selected, let firmware else { return }
                        engine.start(id: selected, target: firmware, delta: delta, xz: xz,
                                     mode: mode, window: window, reboot: false, turbo: turbo)
                    }
                    .buttonStyle(.borderedProminent).controlSize(.large)
                    .disabled(engine.phase != .scanning || selected == nil || firmware == nil || (mode == .delta && delta == nil))
                }
            }
        }
        .tint(accent).padding(22)
        .fileImporter(isPresented: $importing, allowedContentTypes: [.data]) { result in
            do {
                let url = try result.get()
                let scoped = url.startAccessingSecurityScopedResource()
                defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                let bytes = try Data(contentsOf: url)
                if choosingDelta {
                    delta = bytes; deltaName = url.lastPathComponent
                } else if choosingXZ {
                    xz = bytes; xzName = url.lastPathComponent
                } else {
                    firmware = try Firmware(bytes); filename = url.lastPathComponent
                    delta = nil; deltaName = ""; xz = nil; xzName = ""
                }
                error = ""
            } catch {
                if choosingDelta { delta = nil; deltaName = "" }
                else if choosingXZ { xz = nil; xzName = "" }
                else { firmware = nil; filename = ""; delta = nil; deltaName = ""; xz = nil; xzName = "" }
                self.error = error.localizedDescription
            }
        }
    }

    @ViewBuilder private var status: some View {
        VStack(alignment: .leading, spacing: 8) {
            Label(engine.message.isEmpty ? tr("A button press on the board is required after starting.", "开始后需按下开发板上的实体确认键。") : engine.message,
                  systemImage: engine.phase == .failed ? "exclamationmark.triangle.fill" : "info.circle")
                .foregroundStyle(engine.phase == .failed ? Color.red : Color.primary)
                .fixedSize(horizontal: false, vertical: true)
            if m.length > 0 {
                ProgressView(value: Double(m.consumed), total: Double(m.length))
                Text(String(format: "%@   %d / %d B   ·   %.1f KiB/s", m.encoding, m.consumed, m.length, m.rate))
                    .font(.callout.monospacedDigit())
                Text(tr("Backpressure", "背压") + String(format: "  %d / %.3f s  ·  ", m.stalls, m.blocked) +
                     tr("Status reads", "状态回读") + "  \(m.polls)").font(.caption)
                if m.receiving > 0 {
                    let endpoint = [.ready, .ended, .rebooting].contains(engine.phase) ? "→READY" : ""
                    Text(String(format: "BEGIN%@ %.2f s   ·   RECEIVE%@ %.2f s", endpoint, m.elapsed, endpoint, m.receiving)).font(.caption)
                }
            }
            Text(tr("READY selects the new slot. The board reboots in 8 seconds. Check self-test and final confirmation on the board. A failed trial boot may roll back.",
                    "READY 表示新分区已选定，设备将在 8 秒后重启。试启动自检通过后才会正式确认，失败可能回滚。请在开发板上核实结果。"))
                .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
    }

    private func fileRow(_ title: String, _ name: String, _ kind: Int) -> some View {
        HStack {
            Text(name.isEmpty ? title : name).lineLimit(2).truncationMode(.middle)
            Spacer()
            if kind == 1 && !name.isEmpty {
                Button(tr("Clear", "清除")) { delta = nil; deltaName = "" }
            } else if kind == 2 && !name.isEmpty {
                Button(tr("Clear", "清除")) { xz = nil; xzName = "" }
            }
            Button(tr("Choose…", "选择…")) {
                choosingDelta = kind == 1
                choosingXZ = kind == 2
                importing = true
            }
        }
    }

    private func panel<Content: View>(_ title: String, symbol: String, @ViewBuilder content: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            Label(title, systemImage: symbol).font(.headline).foregroundStyle(accent)
            content()
        }
        .padding(16).frame(maxWidth: .infinity, alignment: .leading)
        .background(.background, in: RoundedRectangle(cornerRadius: 15))
        .overlay(RoundedRectangle(cornerRadius: 15).stroke(Color.secondary.opacity(0.14)))
    }
}
