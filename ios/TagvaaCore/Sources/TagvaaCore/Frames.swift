import Foundation

/// Rebuilds blocks from READ's Data frames `[chunk u32][offset u16][bytes]`. A chunk whose frames do not
/// line up ends in `partial` instead of `blocks`.
public struct FrameAssembler {
    public private(set) var blocks: [UInt32: Data] = [:]
    public private(set) var partial: Set<UInt32> = []
    private var open: (chunk: UInt32, bytes: Data)?

    public init() {}

    public mutating func add(_ frame: Data) {
        guard frame.count > 6 else { return }
        let chunk = frame.u32(0)
        let offset = Int(frame.u16(4))
        let payload = frame.dropFirst(6)
        if let o = open, o.chunk == chunk, offset == o.bytes.count {
            open?.bytes.append(payload)
        } else {
            if let o = open { partial.insert(o.chunk) }
            open = nil
            if offset == 0 { open = (chunk, Data(payload)) } else { partial.insert(chunk) }
        }
        if let o = open, o.bytes.count >= blockSize {
            if o.bytes.count == blockSize { blocks[o.chunk] = o.bytes } else { partial.insert(o.chunk) }
            open = nil
        }
    }

    public mutating func finish() {
        if let o = open { partial.insert(o.chunk) }
        open = nil
        partial.subtract(blocks.keys)
    }
}
