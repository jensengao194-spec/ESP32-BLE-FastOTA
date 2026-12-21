import Foundation
import CryptoKit
import zlib

public func tr(_ en: String, _ zh: String) -> String {
    Locale.preferredLanguages.first?.hasPrefix("zh") == true ? zh : en
}

struct Failure: LocalizedError {
    let errorDescription: String?
    init(_ en: String, _ zh: String) { errorDescription = tr(en, zh) }
}

extension Data {
    func le(_ i: Int, _ n: Int = 4) -> Int {
        var value = 0
        for k in 0..<n { value |= Int(self[startIndex+i+k]) << (8*k) }
        return value
    }
    static func word(_ x: Int) -> Data {
        withUnsafeBytesOf(UInt32(x).littleEndian)
    }
    var digest: Data { Data(SHA256.hash(data: self)) }
    var hex: String { map { String(format: "%02X", $0) }.joined() }

    func compressedZlib() throws -> Data {
        var length = compressBound(UInt(count))
        var result = Data(count: Int(length))
        let rc = result.withUnsafeMutableBytes { dst in
            withUnsafeBytes { src in
                compress2(dst.bindMemory(to: UInt8.self).baseAddress, &length,
                          src.bindMemory(to: UInt8.self).baseAddress, UInt(count), 9)
            }
        }
        guard rc == Z_OK else { throw Failure("zlib compression failed", "压缩失败") }
        result.count = Int(length)
        return result
    }
}

private func withUnsafeBytesOf(_ word: UInt32) -> Data {
    Swift.withUnsafeBytes(of: word) { Data($0) }
}

public struct Firmware {
    let data, digest: Data
    public let product, version: String
    public var fingerprint: String { digest.prefix(8).hex }
    public var size: Int { data.count }

    public init(_ bytes: Data) throws {
        let bad = Failure("Invalid ESP32-C3 application image", "无效的 ESP32-C3 应用镜像")
        let d = Data(bytes)
        guard d.count >= 144, d.count <= Int(UInt32.max), d[0] == 0xe9,
              (1...16).contains(d[1]), d.le(12,2) == 5, d[23] == 1,
              d.le(32) == 0xabcd5432, d.le(28) >= 80 else { throw bad }
        var i = 24, xor: UInt8 = 0xef
        for _ in 0..<d[1] {
            guard i+8 <= d.count else { throw bad }
            let size = d.le(i+4)
            i += 8
            guard size % 4 == 0, i+size <= d.count else { throw bad }
            xor = d[i..<i+size].reduce(xor, ^)
            i += size
        }
        let checksum = i | 15
        guard checksum+33 == d.count, d[checksum] == xor,
              d.prefix(checksum+1).digest == d.suffix(32) else {
            throw Failure("Image length, checksum or embedded SHA-256 mismatch", "镜像长度、校验和或内嵌 SHA-256 不匹配")
        }
        func field(_ start: Int) throws -> String {
            let field = d[start..<start+32]
            guard let end = field.firstIndex(of: 0), end > start,
                  let text = String(data: field[..<end], encoding: .utf8),
                  text.rangeOfCharacter(from: .controlCharacters) == nil else { throw bad }
            return text
        }
        version = try field(48)
        product = try field(80)
        data = d
        digest = d.digest
    }
}

/// Validates the self-contained XZ01 release sidecar without adding an XZ runtime
/// dependency. The client checks its framing, checksums, index and LZMA2 limits;
/// the board remains responsible for decoding and comparing the final image.
public enum XZ01Sidecar {
    private struct Block {
        let unpadded: UInt64
        let unpacked: UInt64
    }

    private static func crc(_ data: Data) -> UInt32 {
        data.withUnsafeBytes { bytes in
            UInt32(zlib.crc32(uLong(0), bytes.bindMemory(to: Bytef.self).baseAddress, uInt(data.count)))
        }
    }

    private static func varint(_ data: Data, _ cursor: inout Int, _ end: Int) throws -> UInt64 {
        var value: UInt64 = 0
        for byteIndex in 0..<10 {
            guard cursor < end else { throw Failure("Truncated XZ index or block header", "XZ 索引或块头被截断") }
            let byte = data[cursor]
            cursor += 1
            let part = UInt64(byte & 0x7f)
            guard byteIndex < 9 || part <= 1 else { throw Failure("Invalid XZ variable integer", "XZ 可变长整数无效") }
            value |= part << (byteIndex * 7)
            if byte & 0x80 == 0 {
                guard byteIndex == 0 || part != 0 else { throw Failure("Non-canonical XZ variable integer", "XZ 可变长整数编码无效") }
                return value
            }
        }
        throw Failure("Invalid XZ variable integer", "XZ 可变长整数无效")
    }

    private static func validateStream(_ stream: Data, targetSize: Int) throws {
        func bad(_ stage: String) -> Failure {
            Failure("Invalid or unsupported XZ stream: \(stage)", "XZ 数据流无效或不受支持（\(stage)）")
        }
        let signature = Data([0xfd,0x37,0x7a,0x58,0x5a,0x00])
        guard stream.count >= 40, stream.count % 4 == 0,
              stream.prefix(6) == signature,
              stream[6] == 0, stream[7] == 1,
              stream.le(8) == Int(crc(Data(stream[6..<8]))) else { throw bad("header") }

        let footer = stream.count - 12
        guard stream[footer+8] == 0, stream[footer+9] == 1,
              stream[footer+10] == 0x59, stream[footer+11] == 0x5a,
              stream.le(footer) == Int(crc(Data(stream[(footer+4)..<(footer+10)]))) else { throw bad("footer") }
        let backward = UInt64(stream.le(footer+4))
        guard backward < UInt64(Int.max / 4) else { throw bad("backward") }
        let indexSize = Int((backward + 1) * 4)
        guard indexSize >= 8, indexSize <= footer - 12 else { throw bad("index size") }
        let indexStart = footer - indexSize
        guard indexStart >= 12 else { throw bad("index start") }
        let index = Data(stream[indexStart..<footer])
        guard index.first == 0, index.le(index.count - 4) == Int(crc(Data(index.dropLast(4)))) else { throw bad("index crc") }

        var cursor = 1
        let indexEnd = index.count - 4
        let count = try varint(index, &cursor, indexEnd)
        guard count > 0, count <= UInt64(indexEnd / 2), count <= UInt64(targetSize) else { throw bad("index count") }
        var blocks: [Block] = []
        blocks.reserveCapacity(Int(count))
        var totalUnpacked: UInt64 = 0
        for _ in 0..<count {
            let unpadded = try varint(index, &cursor, indexEnd)
            let unpacked = try varint(index, &cursor, indexEnd)
            guard unpadded >= 12, unpacked > 0, totalUnpacked <= UInt64.max - unpacked else { throw bad("index record") }
            totalUnpacked += unpacked
            blocks.append(Block(unpadded: unpadded, unpacked: unpacked))
        }
        while cursor < indexEnd {
            guard index[cursor] == 0 else { throw bad("index padding") }
            cursor += 1
        }
        guard cursor == indexEnd, totalUnpacked == UInt64(targetSize) else { throw bad("index output") }

        var blockStart = 12
        for block in blocks {
            guard blockStart < indexStart else { throw bad("block start") }
            let headerSize = (Int(stream[blockStart]) + 1) * 4
            guard headerSize >= 8, blockStart + headerSize <= indexStart,
                  stream.le(blockStart + headerSize - 4) == Int(crc(Data(stream[blockStart..<(blockStart + headerSize - 4)]))) else { throw bad("block crc") }
            let flags = stream[blockStart+1]
            guard flags & 0x3c == 0, (flags & 0x03) == 0 else { throw bad("block flags") }
            var headerCursor = blockStart + 2
            let headerEnd = blockStart + headerSize - 4
            let compressedSize = flags & 0x40 != 0 ? try varint(stream, &headerCursor, headerEnd) : nil
            let unpackedSize = flags & 0x80 != 0 ? try varint(stream, &headerCursor, headerEnd) : nil
            let filter = try varint(stream, &headerCursor, headerEnd)
            let propertyLength = try varint(stream, &headerCursor, headerEnd)
            guard filter == 0x21, propertyLength == 1, headerCursor < headerEnd else { throw bad("filter") }
            let property = stream[headerCursor]
            headerCursor += 1
            guard property <= 18 else { throw bad("dictionary") }
            while headerCursor < headerEnd {
                guard stream[headerCursor] == 0 else { throw bad("block header padding") }
                headerCursor += 1
            }
            if let unpackedSize, unpackedSize != block.unpacked { throw bad("block output") }
            let headerLength = UInt64(headerSize)
            guard block.unpadded >= headerLength + 4 else { throw bad("block size") }
            let inferredCompressedSize = block.unpadded - headerLength - 4
            guard inferredCompressedSize > 0,
                  compressedSize == nil || compressedSize == inferredCompressedSize else { throw bad("compressed size") }
            let padded = block.unpadded + ((4 - block.unpadded % 4) % 4)
            guard padded <= UInt64(indexStart - blockStart) else { throw bad("block boundary") }
            let paddedEnd = blockStart + Int(padded)
            let paddingStart = blockStart + Int(headerLength + inferredCompressedSize)
            let checkStart = paddedEnd - 4
            guard paddingStart <= checkStart,
                  (paddingStart..<checkStart).allSatisfy({ stream[$0] == 0 }) else { throw bad("block padding") }
            blockStart = paddedEnd
        }
        guard blockStart == indexStart else { throw bad("block index gap") }
    }

    /// Returns the length-prefixed XZ01 wire after verifying its release wrapper.
    /// The returned bytes still require device-side XZ decoding and image readback.
    @discardableResult
    public static func validate(_ sidecar: Data, for target: Firmware) throws -> Int {
        let bad = Failure("Invalid XZ01 sidecar for this .bin", "XZ01 旁路文件无效或与此 .bin 不匹配")
        guard sidecar.count >= 68 + 4 + 40,
              sidecar.prefix(4) == Data("XZ01".utf8),
              sidecar[4..<36] == target.digest else { throw bad }
        let wire = Data(sidecar.dropFirst(68))
        guard wire.count <= Int(UInt32.max),
              sidecar[36..<68] == wire.digest,
              wire.le(0) == target.size else { throw bad }
        try validateStream(Data(wire.dropFirst(4)), targetSize: target.size)
        return wire.count
    }
}

public enum DeltaSidecar {
    /// Structural check for a distribution file. Only a connected board can
    /// establish its active image identity and the actual source length.
    public static func inspect(_ file: Data, for target: Firmware) throws
        -> (format: String, wireBytes: Int, baseDigest: String) {
        guard file.count > 104 else { throw Failure("Truncated delta file", "差分文件不完整") }
        let base = Data(file.dropFirst(72).prefix(32))
        let slot = target.product == "fastota_app" ? 0x1c0000 : 0x1f0000
        let capabilities = Capabilities(product: target.product, compact: true, base: base)
        let plan = try Transfer(target, deltaSidecar: file, xzSidecar: nil, mode: .delta,
                                caps: capabilities, capacity: slot)
        return (plan.encoding == .dp02 ? "DP02" : "DP01", plan.wire.count, base.hex)
    }
}

public enum Mode: String, CaseIterable, Identifiable {
    case auto, raw, full, delta
    public var id: String { rawValue }
}

enum Encoding: UInt8 {
    case raw = 1, zl01 = 6, dp01 = 7, dp02 = 8, xz01 = 10
}

struct Capabilities {
    var product = ""
    var zlib = false, compact = false, xz = false, fast = false
    var base: Data?
}

struct Transfer {
    let encoding: Encoding
    let wire: Data
    let digest: Data

    func header(fast: Bool) -> [Data] {
        [Data([encoding.rawValue | (fast ? 128 : 0)]) + .word(wire.count) + digest.prefix(15),
         Data([2]) + digest.suffix(17)]
    }

    init(_ target: Firmware, deltaSidecar: Data?, xzSidecar: Data?, mode: Mode, caps: Capabilities, capacity: Int) throws {
        guard target.product.utf8.elementsEqual(caps.product.utf8) else {
            throw Failure("Product mismatch (\(caps.product) / \(target.product))", "产品不匹配（\(caps.product) / \(target.product)）")
        }
        guard target.size <= capacity else { throw Failure("Application exceeds slot capacity", "应用超过分区容量") }
        digest = target.digest
        var candidates: [(Encoding, Data)] = [(.raw, target.data)]
        if mode != .raw && mode != .delta {
            if caps.zlib {
                let full = try Data.word(target.size) + target.data.compressedZlib()
                if full.count <= capacity && full.count <= Int(UInt32.max) { candidates.append((.zl01, full)) }
            }
            if caps.xz, let xzSidecar, let count = try? XZ01Sidecar.validate(xzSidecar, for: target) {
                let wire = Data(xzSidecar.dropFirst(68))
                if count <= capacity && count <= Int(UInt32.max) { candidates.append((.xz01, wire)) }
            }
        }
        guard let fullBest = candidates.min(by: { $0.1.count < $1.1.count }) else { throw Failure("No full encoding fits the slot", "没有适合槽容量的完整编码") }
        var best = fullBest.1, method = fullBest.0
        if mode == .delta || mode == .auto {
            if let file = deltaSidecar, let base = caps.base, file.count > 104,
               file.count-68 <= capacity, file.count-68 <= Int(UInt32.max),
               let tag = String(data: file.prefix(4), encoding: .ascii),
               tag == "DP01" || (tag == "DP02" && caps.compact),
               file.dropFirst(4).prefix(32) == digest, file.le(68) == target.size,
               file.dropFirst(72).prefix(32) == base,
               file.dropFirst(68).digest == file.dropFirst(36).prefix(32),
               mode == .delta || file.count-68 < best.count,
               Self.validRecords(Data(file.dropFirst(104)), compact: tag == "DP02",
                                 targetSize: target.size, capacity: capacity) {
                best = Data(file.dropFirst(68))
                method = tag == "DP02" ? .dp02 : .dp01
            } else if mode == .delta {
                throw Failure("Invalid or incompatible delta / base image", "差分文件无效或与设备基线不匹配")
            }
        }
        encoding = method
        wire = best
    }

    // The device alone knows the exact active image length. Also check slot bounds here.
    static func validRecords(_ stream: Data, compact: Bool, targetSize: Int, capacity: Int) -> Bool {
        var size = UInt(targetSize + 8192*6), input = UInt(stream.count)
        var records = Data(count: Int(size))
        let rc = records.withUnsafeMutableBytes { dst in
            stream.withUnsafeBytes { src in
                uncompress2(dst.bindMemory(to: UInt8.self).baseAddress, &size,
                            src.bindMemory(to: UInt8.self).baseAddress, &input)
            }
        }
        guard rc == Z_OK, input == stream.count else { return false }
        var pos = 0, written = 0, count = 0
        while pos < size {
            guard count < 8192, pos+6 <= size else { return false }
            let source = records.le(pos), n = records.le(pos+4,2)
            guard n > 0, written+n <= targetSize else { return false }
            let literal = source == 0xffffffff
            let copy = compact && !literal && source & 0x80000000 != 0
            let offset = copy ? source & 0x7fffffff : source
            guard literal || offset+n <= capacity else { return false }
            pos += 6 + (copy ? 0 : n)
            written += n
            count += 1
        }
        return pos == size && written == targetSize
    }
}

enum BoardState: UInt8 {
    case idle, header, confirm, prepare, receive, verify, ready, error
}

struct Status {
    let state: BoardState
    let error, slot: UInt8
    let window, ack, length, capacity, payload: Int
    init(_ d: Data) throws {
        guard d.count == 20, d[0] == 1, let state = BoardState(rawValue: d[1]),
              d[19] == 0xc3, d[18] <= 1, d.le(12) > 0 else {
            throw Failure("Incompatible status or chip", "设备状态或芯片不兼容")
        }
        self.state = state
        error = d[2]; slot = d[18]; window = Int(d[3]); ack = d.le(4)
        length = d.le(8); capacity = d.le(12); payload = d.le(16,2)
    }
}

struct Window {
    let fast: Bool
    let requested: Int
    private(set) var sent = 0, ack = 0, packets = 0
    private(set) var ends: [Int] = []
    var limit = 0, payload = 0
    mutating func update(_ s: Status, mtu: Int) throws {
        guard s.ack <= sent else { throw Failure("ACK exceeds sent data", "设备确认量超出已发送量") }
        guard s.ack >= ack else { return }
        ack = s.ack
        ends.removeAll { $0 <= ack }
        limit = min(requested, s.window, fast ? 64 : 32)
        payload = min(s.payload, mtu - (fast ? 1 : 4))
        guard limit > 0, payload > 0 else { throw Failure("Invalid window or payload", "窗口或载荷长度无效") }
    }
    func writable(_ wire: Data) -> Bool { sent < wire.count && ends.count < limit }
    mutating func next(_ wire: Data) -> Data {
        precondition(writable(wire))
        let end = min(sent+payload, wire.count)
        var packet = fast ? Data([UInt8(truncatingIfNeeded: packets)]) : Data.word(sent)
        packet.append(wire[sent..<end])
        ends.append(end); sent = end; packets += 1
        return packet
    }
}

/// Gates the one-at-a-time response-write recovery path. Sequence accounting
/// remains owned by Window, so an uncertain write can never be replayed here.
struct BackpressureRecovery {
    private(set) var blockedAt: Double?
    private(set) var statusReadPending = false
    private(set) var statusConfirmed = false
    private(set) var responseWritePending = false
    private var lastStatusRead = -Double.infinity

    var awaitingResponse: Bool { responseWritePending }

    mutating func queueBlocked(at time: Double) {
        if blockedAt == nil { blockedAt = time }
    }

    mutating func queueWritable() {
        blockedAt = nil
        statusReadPending = false
        statusConfirmed = false
    }

    func recoveryDue(at time: Double) -> Bool {
        guard let blockedAt else { return false }
        return time >= blockedAt + 0.18
    }

    mutating func requestStatusIfDue(at time: Double) -> Bool {
        guard recoveryDue(at: time), !statusReadPending, !statusConfirmed,
              !responseWritePending, time >= lastStatusRead + 0.18 else { return false }
        lastStatusRead = time
        statusReadPending = true
        return true
    }

    mutating func statusArrived() {
        guard statusReadPending else { return }
        statusReadPending = false
        statusConfirmed = true
    }

    mutating func discardStatusConfirmation() { statusConfirmed = false }

    mutating func beginResponseWrite(at time: Double, allSentDataAcknowledged: Bool) -> Bool {
        guard recoveryDue(at: time), statusConfirmed, !statusReadPending, !responseWritePending else { return false }
        statusConfirmed = false
        guard allSentDataAcknowledged else { return false }
        responseWritePending = true
        return true
    }

    mutating func responseWriteCompleted() { responseWritePending = false }
}

func reverseCommand(_ token: UUID) -> Data {
    withUnsafeBytes(of: token.uuid) { Data([9]) + Data($0) }
}

// A cached CoreBluetooth connection can briefly survive a board reboot.
// No command or data may be replayed across links.
struct InitialLinkRetry {
    private(set) var count = 0

    mutating func delay(selected: UUID, disconnected: UUID, started: Bool, handoff: Bool) -> Double? {
        guard !started, !handoff, selected == disconnected, count < 2 else { return nil }
        count += 1
        return count == 1 ? 0.45 : 1.20
    }
}
