import Foundation
import zlib
#if SWIFT_PACKAGE
import XCTest
@testable import FastOTAKit
#else
// The standalone runner uses only Foundation on Command Line Tools hosts.
class XCTestCase {}
func XCTAssertEqual<T: Equatable>(_ a: T, _ b: T, line: UInt = #line) { precondition(a == b, "line \(line)") }
func XCTAssertLessThan(_ a: Int, _ b: Int) { precondition(a < b) }
func XCTAssertTrue(_ value: Bool, line: UInt = #line) { precondition(value, "line \(line)") }
func XCTAssertFalse(_ value: Bool, line: UInt = #line) { precondition(!value, "line \(line)") }
func XCTAssertThrowsError<T>(_ expression: @autoclosure () throws -> T, line: UInt = #line) {
    do { _ = try expression(); fatalError("Expected error at line \(line)") } catch {}
}
#endif

final class ProtocolTests: XCTestCase {
    func testInitialLinkRetry() {
        let a = UUID(), b = UUID()
        var retry = InitialLinkRetry()
        XCTAssertEqual(retry.delay(selected: a, disconnected: b, started: false, handoff: false), nil)
        XCTAssertEqual(retry.delay(selected: a, disconnected: a, started: true, handoff: false), nil)
        XCTAssertEqual(retry.delay(selected: a, disconnected: a, started: false, handoff: true), nil)
        XCTAssertEqual(retry.delay(selected: a, disconnected: a, started: false, handoff: false), 0.45)
        XCTAssertEqual(retry.delay(selected: a, disconnected: a, started: false, handoff: false), 1.20)
        XCTAssertEqual(retry.delay(selected: a, disconnected: a, started: false, handoff: false), nil)
    }

    private func image(noisy: Bool = false) -> Data {
        let segmentSize = noisy ? 944 : 240
        let checksum = (32 + segmentSize) | 15
        var d = Data(count: checksum + 1)
        d[0] = 0xe9; d[1] = 1; d[12] = 5; d[23] = 1
        d[28..<32] = .word(segmentSize)
        d[32..<36] = .word(0xabcd5432)
        if noisy {
            var value: UInt32 = 0x12345678
            for i in 36..<(32 + segmentSize) {
                value = value &* 1664525 &+ 1013904223
                let byte = UInt8(truncatingIfNeeded: value >> 24)
                d[i] = (48..<79).contains(i) || (80..<111).contains(i) ? 33 + byte % 94 : byte
            }
            d[79] = 0; d[111] = 0
        }
        d[48] = 49; d[80..<84] = Data("demo".utf8)
        d[checksum] = d[32..<(32 + segmentSize)].reduce(0xef, ^)
        return d + d.digest
    }
    private func xzStream() -> Data {
        // XZ CRC32 + LZMA2(2 MiB) stream for image() above.
        let hex = "fd377a585a0000016922de3604c04dc002210112000000000000000043708f91e0013f00455d0074803c1a09573317fa2a40a55fd648557390202400f0608bbcdde204d6f1ceebbfe9f9eddfa58b4f385070b2c5603926475ddbbec0c9b842d4fe5bfee0d1f602d4b76ee400000000000377e285000165c002000000646a70d83e300d8b020000000001595a"
        var bytes = Data()
        var cursor = hex.startIndex
        while cursor < hex.endIndex {
            let next = hex.index(cursor, offsetBy: 2)
            bytes.append(UInt8(hex[cursor..<next], radix: 16)!)
            cursor = next
        }
        return bytes
    }
    private func xzSidecar(_ fw: Firmware, stream: Data? = nil) -> Data {
        let wire = Data.word(fw.size) + (stream ?? xzStream())
        return Data("XZ01".utf8) + fw.digest + wire.digest + wire
    }
    private func resealWireDigest(_ sidecar: inout Data) {
        let wireDigest = Data(sidecar.dropFirst(68)).digest
        sidecar[36..<68] = wireDigest
    }
    private func crc32(_ data: Data) -> UInt32 {
        data.withUnsafeBytes { bytes in
            UInt32(zlib.crc32(uLong(0), bytes.bindMemory(to: Bytef.self).baseAddress, uInt(data.count)))
        }
    }
    private func status(ack: Int, window: UInt8 = 100) throws -> Status {
        var data = Data([1,4,0,window])
        data += Data.word(ack); data += Data.word(128000); data += Data.word(0x1f0000)
        data += Data([0xff,0,1,0xc3])
        return try Status(data)
    }
    func testImage() throws {
        let raw = image(), fw = try Firmware(raw)
        XCTAssertEqual(fw.version, "1")
        XCTAssertEqual(fw.product, "demo")
        XCTAssertEqual(fw.fingerprint, String(raw.digest.hex.prefix(16)))
        for i in [0,1,12,23,28,32,48,80,287,319] {
            var bad = raw; bad[i] ^= 0xff
            XCTAssertThrowsError(try Firmware(bad))
        }
        for n in 0..<raw.count { XCTAssertThrowsError(try Firmware(raw.prefix(n))) }
        XCTAssertThrowsError(try Firmware(raw + Data([0])))
    }
    func testModesAndHeader() throws {
        let fw = try Firmware(image())
        var caps = Capabilities(product: "demo")
        XCTAssertEqual(try Transfer(fw, deltaSidecar: nil, xzSidecar: nil, mode: .full, caps: caps, capacity: 320).encoding, .raw)
        XCTAssertThrowsError(try Transfer(fw, deltaSidecar: nil, xzSidecar: nil, mode: .auto, caps: caps, capacity: 319))
        XCTAssertThrowsError(try Transfer(fw, deltaSidecar: nil, xzSidecar: nil, mode: .raw, caps: Capabilities(), capacity: 320))
        let raw = try Transfer(fw, deltaSidecar: nil, xzSidecar: nil, mode: .auto, caps: caps, capacity: 320)
        let header = raw.header(fast: true)
        XCTAssertEqual(header.map(\.count), [20,18])
        XCTAssertEqual(header[0].prefix(5), Data([129,64,1,0,0]))
        XCTAssertEqual(header[1].first, 2)
        XCTAssertEqual(Data(header[0].dropFirst(5)) + header[1].dropFirst(), image().digest)
        XCTAssertEqual(raw.wire, image())
        caps.zlib = true
        let compressed = try Transfer(fw, deltaSidecar: nil, xzSidecar: nil, mode: .full, caps: caps, capacity: 320)
        XCTAssertEqual(compressed.header(fast: false)[0][0], 6)
        XCTAssertEqual(compressed.wire.le(0), 320)
        XCTAssertLessThan(compressed.wire.count, 320)

        let noisy = try Firmware(image(noisy: true))
        let bounded = try Transfer(noisy, deltaSidecar: nil, xzSidecar: nil, mode: .full,
                                   caps: Capabilities(product: noisy.product, zlib: true), capacity: noisy.size)
        XCTAssertEqual(bounded.encoding, .raw)
        XCTAssertTrue(bounded.wire.count <= noisy.size)
    }
    func testXZ01ValidationAndSelection() throws {
        let fw = try Firmware(image()), sidecar = xzSidecar(try Firmware(image()))
        XCTAssertEqual(try XZ01Sidecar.validate(sidecar, for: fw), sidecar.count - 68)
        let noSupport = try Transfer(fw, deltaSidecar: nil, xzSidecar: sidecar, mode: .full,
                                     caps: Capabilities(product: "demo"), capacity: fw.size)
        XCTAssertEqual(noSupport.encoding, .raw)
        let supported = try Transfer(fw, deltaSidecar: nil, xzSidecar: sidecar, mode: .full,
                                     caps: Capabilities(product: "demo", xz: true), capacity: fw.size)
        XCTAssertEqual(supported.encoding, .xz01)
        XCTAssertEqual(supported.wire.count, sidecar.count - 68)
        XCTAssertEqual(supported.header(fast: true)[0][0], 0x8a)

        var bad = sidecar; bad[0] ^= 1
        XCTAssertThrowsError(try XZ01Sidecar.validate(bad, for: fw))
        bad = sidecar; bad[4] ^= 1
        XCTAssertThrowsError(try XZ01Sidecar.validate(bad, for: fw))
        bad = sidecar; bad[36] ^= 1
        XCTAssertThrowsError(try XZ01Sidecar.validate(bad, for: fw))
        bad = sidecar; bad[68] ^= 1; resealWireDigest(&bad)
        XCTAssertThrowsError(try XZ01Sidecar.validate(bad, for: fw))
        bad = sidecar; bad[68 + 4 + 7] = 0; resealWireDigest(&bad)
        XCTAssertThrowsError(try XZ01Sidecar.validate(bad, for: fw))
        bad = sidecar; bad[68 + 4 + 8] ^= 1; resealWireDigest(&bad)
        XCTAssertThrowsError(try XZ01Sidecar.validate(bad, for: fw))
        bad = sidecar
        let streamStart = 72
        bad[streamStart + 19] = 19
        bad[streamStart + 28..<streamStart + 32] = .word(Int(crc32(Data(bad[(streamStart + 12)..<(streamStart + 28)]))))
        resealWireDigest(&bad)
        XCTAssertThrowsError(try XZ01Sidecar.validate(bad, for: fw))

        bad = sidecar
        bad[68..<72] = .word(fw.size + 1)
        resealWireDigest(&bad)
        let fallback = try Transfer(fw, deltaSidecar: nil, xzSidecar: bad, mode: .auto,
                                    caps: Capabilities(product: "demo", xz: true), capacity: fw.size)
        XCTAssertEqual(fallback.encoding, .xz01)
        XCTAssertThrowsError(try XZ01Sidecar.validate(bad, for: fw))
        let caps = Capabilities(product: fw.product, zlib: true, xz: true)
        let built = try Transfer(fw, deltaSidecar: nil, xzSidecar: nil, mode: .auto,
                                 caps: Capabilities(product: fw.product, xz: true), capacity: fw.size)
        XCTAssertEqual(built.encoding, .xz01)
        XCTAssertEqual(built.wire, fallback.wire)
        XCTAssertLessThan(built.wire.count, fw.size)
        let generated = Data("XZ01".utf8) + fw.digest + built.wire.digest + built.wire
        XCTAssertEqual(try XZ01Sidecar.validate(generated, for: fw), built.wire.count)
        var corrupt = generated
        corrupt[72+30] ^= 1
        resealWireDigest(&corrupt)
        XCTAssertThrowsError(try XZ01Sidecar.validate(corrupt, for: fw))
        XCTAssertEqual(try Transfer(fw, deltaSidecar: nil, xzSidecar: nil, mode: .raw,
                                    caps: caps, capacity: fw.size).encoding, .raw)
        XCTAssertEqual(XZ01Sidecar.encode(Data(count: (2 << 20) + 1)), nil)
        XCTAssertEqual(XZ01Sidecar.encode(Data()), nil)
    }
    func testDelta() throws {
        let fw = try Firmware(image()), base = Data(repeating: 7, count: 32)
        let record = Data.word(0x80000000) + Data([64,1])
        let wire = try Data.word(fw.size) + base + record.compressedZlib()
        let file = Data("DP02".utf8) + fw.digest + wire.digest + wire
        func select(_ bytes: Data, _ mode: Mode) throws -> Transfer {
            try Transfer(fw, deltaSidecar: bytes, xzSidecar: xzSidecar(fw), mode: mode,
                         caps: Capabilities(product: "demo", compact: true, xz: true, base: base), capacity: 320)
        }
        let inspected = try DeltaSidecar.inspect(file, for: fw)
        XCTAssertEqual(inspected.format, "DP02")
        XCTAssertEqual(inspected.wireBytes, wire.count)
        XCTAssertEqual(inspected.baseDigest, base.hex)
        XCTAssertThrowsError(try DeltaSidecar.inspect(Data(file.prefix(104)), for: fw))
        XCTAssertEqual(try select(file, .auto).wire, wire)
        XCTAssertEqual(try select(file, .delta).encoding, .dp02)
        XCTAssertEqual(try select(file, .full).encoding, .xz01)
        for i in [0,4,35,36,67,68,72,103,104] {
            var bad = file; bad[i] ^= 1
            XCTAssertThrowsError(try DeltaSidecar.inspect(bad, for: fw))
            XCTAssertThrowsError(try select(bad, .delta))
            XCTAssertEqual(try select(bad, .auto).encoding, .xz01)
        }
        let literal = Data.word(0xffffffff) + Data([64,1]) + fw.data
        let dp1 = try Data.word(fw.size) + base + literal.compressedZlib()
        let legacyFile = Data("DP01".utf8) + fw.digest + dp1.digest + dp1
        XCTAssertEqual(try DeltaSidecar.inspect(legacyFile, for: fw).format, "DP01")
        XCTAssertEqual(try select(legacyFile, .delta).wire, dp1)
        for invalid in [Data([1]), Data.word(0x80000001) + Data([64,1]), record + record,
                        Data.word(0) + Data([0,0]), Data(literal.dropLast())] {
            XCTAssertFalse(Transfer.validRecords(try invalid.compressedZlib(), compact: true, targetSize: 320, capacity: 320))
        }
    }
    func testWindow() throws {
        let wire = Data((0..<128009).map { UInt8(truncatingIfNeeded: $0) }).dropFirst(9)
        for fast in [true,false] {
            var w = Window(fast: fast, requested: 64)
            try w.update(status(ack: 0), mtu: 244)
            let n = fast ? 243 : 240
            XCTAssertEqual(w.payload, n)
            XCTAssertEqual(w.limit, fast ? 64 : 32)
            for i in 0..<w.limit {
                let packet = w.next(wire)
                XCTAssertEqual(packet.count, 244)
                XCTAssertEqual(packet.le(0,fast ? 1 : 4), fast ? i : i*n)
                XCTAssertEqual(packet.suffix(n), wire.dropFirst(i*n).prefix(n))
            }
            XCTAssertFalse(w.writable(wire))
            try w.update(status(ack: n-1), mtu: 244)
            XCTAssertFalse(w.writable(wire))
            try w.update(status(ack: n), mtu: 244)
            try w.update(status(ack: 0), mtu: 244)
            XCTAssertEqual(w.ack,n)
            XCTAssertTrue(w.writable(wire))
            XCTAssertThrowsError(try w.update(status(ack: w.sent+1), mtu: 244))
            while w.sent < wire.count {
                try w.update(status(ack: w.sent, window: 1), mtu: 244)
                let seq = UInt8(truncatingIfNeeded: w.packets)
                let pos = w.sent
                let packet = w.next(wire)
                XCTAssertEqual(packet.dropFirst(fast ? 1 : 4), wire.dropFirst(pos).prefix(n))
                if fast { XCTAssertEqual(packet.first, seq) }
                XCTAssertFalse(w.writable(wire))
            }
            XCTAssertEqual(w.sent, wire.count)
        }
    }
    func testBackpressureRecovery() throws {
        let wire = Data(repeating: 0xa5, count: 1000)
        var flow = Window(fast: true, requested: 4)
        try flow.update(status(ack: 0), mtu: 244)
        var recovery = BackpressureRecovery()
        recovery.queueBlocked(at: 20)
        let first = flow.next(wire)
        XCTAssertEqual(first.first, 0)
        XCTAssertFalse(recovery.requestStatusIfDue(at: 20.179))
        XCTAssertTrue(recovery.requestStatusIfDue(at: 20.18))
        recovery.statusArrived()
        XCTAssertFalse(recovery.beginResponseWrite(at: 20.18, allSentDataAcknowledged: flow.ack == flow.sent))
        XCTAssertFalse(recovery.awaitingResponse)

        try flow.update(status(ack: flow.sent), mtu: 244)
        XCTAssertTrue(recovery.requestStatusIfDue(at: 20.36))
        recovery.statusArrived()
        XCTAssertTrue(recovery.beginResponseWrite(at: 20.36, allSentDataAcknowledged: flow.ack == flow.sent))

        var time = 20.36
        var responseWrites = 0
        while flow.sent < wire.count {
            XCTAssertTrue(recovery.awaitingResponse)
            let sequence = UInt8(truncatingIfNeeded: flow.packets)
            let packet = flow.next(wire)
            XCTAssertEqual(packet.first, sequence)
            responseWrites += 1
            recovery.responseWriteCompleted()
            try flow.update(status(ack: flow.sent), mtu: 244)
            if flow.sent < wire.count {
                time += 0.18
                XCTAssertTrue(recovery.requestStatusIfDue(at: time))
                recovery.statusArrived()
                XCTAssertTrue(recovery.beginResponseWrite(at: time, allSentDataAcknowledged: flow.ack == flow.sent))
            }
        }
        XCTAssertEqual(responseWrites, 4)
        XCTAssertEqual(flow.ack, wire.count)
        XCTAssertEqual(flow.sent, wire.count)
        XCTAssertEqual(flow.packets, 5)
    }
    func testReverseOrder() {
        let token = UUID(uuidString: "00112233-4455-6677-8899-AABBCCDDEEFF")!
        XCTAssertEqual(reverseCommand(token).hex, "0900112233445566778899AABBCCDDEEFF")
    }
    func testMalformedStatus() {
        XCTAssertThrowsError(try Status(Data(count: 19)))
        XCTAssertThrowsError(try Status(Data(count: 20)))
    }
}
