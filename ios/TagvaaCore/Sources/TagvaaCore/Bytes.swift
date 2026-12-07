import Foundation

// Little-endian fields and the text forms the app uses. Offsets count from startIndex, so slices work.
public extension Data {
    init?(hex: String) {
        guard hex.count % 2 == 0 else { return nil }
        var out = Data(capacity: hex.count / 2)
        var i = hex.startIndex
        while i < hex.endIndex {
            let j = hex.index(i, offsetBy: 2)
            guard let b = UInt8(hex[i..<j], radix: 16) else { return nil }
            out.append(b)
            i = j
        }
        self = out
    }

    var hex: String { map { String(format: "%02x", $0) }.joined() }

    init?(base64url: String) {
        var s = base64url.replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        while s.count % 4 != 0 { s += "=" }
        guard let d = Data(base64Encoded: s) else { return nil }
        self = d
    }

    var base64url: String {
        base64EncodedString().replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_")
            .replacingOccurrences(of: "=", with: "")
    }

    private func le(_ at: Int, _ n: Int) -> UInt64 {
        var v: UInt64 = 0
        for k in 0..<n { v |= UInt64(self[startIndex + at + k]) << (8 * k) }
        return v
    }

    func u16(_ at: Int) -> UInt16 { UInt16(le(at, 2)) }
    func u32(_ at: Int) -> UInt32 { UInt32(le(at, 4)) }
    func u64(_ at: Int) -> UInt64 { le(at, 8) }
    func i32(_ at: Int) -> Int32 { Int32(bitPattern: u32(at)) }

    mutating func append(u16 v: UInt16) { for k in 0..<2 { append(UInt8(truncatingIfNeeded: v >> (8 * k))) } }
    mutating func append(u32 v: UInt32) { for k in 0..<4 { append(UInt8(truncatingIfNeeded: v >> (8 * k))) } }
    mutating func append(u64 v: UInt64) { for k in 0..<8 { append(UInt8(truncatingIfNeeded: v >> (8 * k))) } }
}
