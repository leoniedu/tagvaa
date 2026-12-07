import Foundation

public let blockSize = 512
let blockHeaderSize = 32
let blockTagAt = 496
let blockPlaintextMax = 464

public struct BlockHeader: Equatable, Sendable {
    public var flags: UInt8
    public var blockSeq: UInt32
    public var keyGen: UInt32
    public var outingId: UInt64
    public var chunk: UInt32
    public var ptLen: UInt16

    public init(flags: UInt8, blockSeq: UInt32, keyGen: UInt32, outingId: UInt64, chunk: UInt32, ptLen: UInt16) {
        self.flags = flags
        self.blockSeq = blockSeq
        self.keyGen = keyGen
        self.outingId = outingId
        self.chunk = chunk
        self.ptLen = ptLen
    }
}

/// The outing id as the service and tag_sync.py write it: the u64, 16 hex digits.
public func outingHex(_ id: UInt64) -> String { String(format: "%016llx", id) }

/// Checks and decrypts one 512-byte block (docs/tag_protocol.md, "Block").
public func openBlock(_ block: Data, dataKeys: [UInt32: Data]) throws -> (BlockHeader, Data) {
    guard block.count == blockSize, block[block.startIndex] == 0xa7, block[block.startIndex + 1] == 1 else {
        throw FormatError.malformed
    }
    let h = BlockHeader(flags: block[block.startIndex + 2], blockSeq: block.u32(4), keyGen: block.u32(8),
                        outingId: block.u64(12), chunk: block.u32(20), ptLen: block.u16(24))
    guard h.ptLen > 0, Int(h.ptLen) <= blockPlaintextMax else { throw FormatError.malformed }
    guard let dataKey = dataKeys[h.keyGen] else { throw FormatError.noKey }
    let start = block.startIndex
    let sealed = block[(start + blockHeaderSize)..<(start + blockHeaderSize + Int(h.ptLen))] + block[(start + blockTagAt)...]
    do {
        let pt = try chachaOpen(key: derive(dataKey, Info.outing), nonce: block[(start + 12)..<(start + 24)],
                                sealed: Data(sealed), aad: block.prefix(blockHeaderSize))
        return (h, pt)
    } catch {
        throw FormatError.refused
    }
}
