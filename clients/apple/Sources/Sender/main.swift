import Foundation
import FastOTAKit
import Darwin

let usage = """
fastota --scan [--timeout 15]
fastota --check --bin APP.bin [--xz APP.fxz] [--delta PATCH.dp2]
fastota --device UUID --bin APP.bin [--delta PATCH.dp2] [--xz APP.fxz] [--mode auto|raw|full|delta]
        [--window 1..64] [--timeout 15] [--yes] [--reboot] [--turbo]
UUID = CoreBluetooth peripheral identifier from --scan. Timeout is for discovery only.
Auto compression is on by default. A .bin alone is enough. --xz and --delta are optional.
--yes skips the local prompt only. Always press the physical button on the board.
--turbo negotiates RV01. --reboot sends 05 after READY. Ctrl-C cancels before commit. --check runs offline.
"""
func log(_ s: String) { print(s); fflush(stdout) }
func die(_ s: String) -> Never { FileHandle.standardError.write(Data((s+"\n").utf8)); exit(2) }
var args = CommandLine.arguments.dropFirst()
if args.isEmpty || args.contains("--help") { log(usage); exit(0) }
var values: [String: String] = [:]
while let key = args.popFirst() {
    guard values[key] == nil else { die("Duplicate: " + key) }
    if ["--scan","--yes","--reboot","--check","--turbo"].contains(key) { values[key] = "1" }
    else if ["--timeout","--device","--bin","--delta","--xz","--mode","--window"].contains(key),
            let arg = args.popFirst(), !arg.hasPrefix("--") { values[key] = arg }
    else { die(usage) }
}
let scan = values["--scan"] != nil
let id = values["--device"].flatMap(UUID.init(uuidString:))
guard let timeout = Int(values["--timeout"] ?? "15"), (1...600).contains(timeout),
      let window = Int(values["--window"] ?? "64"), (1...64).contains(window),
      let mode = Mode(rawValue: values["--mode"] ?? "auto") else { die(usage) }
var target: Firmware?
var delta: Data?
var xz: Data?
if scan {
    guard Set(values.keys).isSubset(of: ["--scan","--timeout"]) else { die(usage) }
} else {
    guard let path = values["--bin"] else { die(usage) }
    do {
        let image = try Firmware(Data(contentsOf: URL(fileURLWithPath: path)))
        log("product=\(image.product) version=\(image.version) size=\(image.size) SHA256=\(image.fingerprint)")
        target = image
        if let path = values["--xz"] { xz = try Data(contentsOf: URL(fileURLWithPath: path)) }
        if let file = values["--delta"] { delta = try Data(contentsOf: URL(fileURLWithPath: file)) }
        if values["--check"] != nil {
            guard Set(values.keys).isSubset(of: ["--check","--bin","--xz","--delta"]) else { die(usage) }
            if let delta {
                let info = try DeltaSidecar.inspect(delta, for: image)
                log("\(info.format) wire=\(info.wireBytes) base=\(info.baseDigest)")
            }
            if let xz {
                let wire = try XZ01Sidecar.validate(xz, for: image)
                log("XZ01 sidecar valid; wire=\(wire) bytes")
            }
            log(try XZ01Sidecar.preview(image, sidecar: xz))
            exit(0)
        }
    } catch { die(error.localizedDescription) }
    guard let id, mode != .delta || delta != nil else { die(usage) }
    if values["--yes"] == nil {
        log(tr("Start update on \(id)? Type YES to continue.", "更新设备 \(id)？输入 YES 继续。"))
        guard readLine() == "YES" else { exit(130) }
    }
}
let bleQueue = DispatchQueue(label: "fastota.bluetooth", qos: .userInteractive)
let engine = Engine(cliQueue: bleQueue)
engine.exitAtReady = true
engine.report = log
engine.discovered = { device in
    log("\(device.id)  \(device.rssi) dBm  \(device.name)")
    if let target, device.id == id {
        engine.start(id: device.id, target: target, delta: delta, xz: xz, mode: mode, window: window,
                     reboot: values["--reboot"] != nil, turbo: values["--turbo"] != nil)
    }
}
engine.completed = { ok in exit(ok ? 0 : (engine.phase == .cancelled ? 130 : 1)) }
signal(SIGINT, SIG_IGN)
signal(SIGTERM, SIG_IGN)
let signals = [SIGINT,SIGTERM].map { number -> DispatchSourceSignal in
    let source = DispatchSource.makeSignalSource(signal: number, queue: bleQueue)
    source.setEventHandler {
        if engine.canCancel { engine.cancel() }
        else { log("Commit already sent. Waiting for the result.") }
    }
    source.resume()
    return source
}
bleQueue.asyncAfter(deadline: .now() + .seconds(timeout)) {
    if engine.phase == .scanning {
        if scan { exit(0) }
        log("Selected UUID not discovered"); exit(1)
    }
}
bleQueue.async { engine.scan() }
RunLoop.main.run()
