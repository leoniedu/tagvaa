import Foundation

public struct TrackSecond: Equatable, Sendable {
    public var utc: UInt32
    public var fix: Bool
    public var lat: Double
    public var lon: Double
    /// m/s
    public var speed: Double
    public var course: Double
    public var sats: Int
    public var hdop: Double
    /// strokes per minute
    public var rate: Double?
    /// seconds into the second
    public var strokes: [Double]
    public var transport: Bool

    public init(utc: UInt32, fix: Bool, lat: Double = 0, lon: Double = 0, speed: Double = 0, course: Double = 0,
                sats: Int = 0, hdop: Double = 0, rate: Double? = nil, strokes: [Double] = [], transport: Bool = false) {
        self.utc = utc
        self.fix = fix
        self.lat = lat
        self.lon = lon
        self.speed = speed
        self.course = course
        self.sats = sats
        self.hdop = hdop
        self.rate = rate
        self.strokes = strokes
        self.transport = transport
    }
}

public struct TrackEnd: Equatable, Sendable {
    public var reason: UInt8
    public var utc: UInt32
}

/// Track format v1 (docs/tag_protocol.md), a port of `decode_chunk` in scripts/tag_sync.py.
public func decodeChunk(_ data: Data) throws -> (seconds: [TrackSecond], end: TrackEnd?) {
    let pt = Data(data)
    var seconds: [TrackSecond] = []
    var seenKey = false, prevFix = false
    var prevUTC: UInt32 = 0
    var refLat: Int32 = 0, refLon: Int32 = 0
    var i = 0
    let n = pt.count
    while i < n {
        let head = pt[i]
        var s = TrackSecond(utc: 0, fix: false)
        var strokes = 0
        if head == 0x01 {
            guard n - i >= 20 else { throw FormatError.malformed }
            let flags = pt[i + 1]
            strokes = Int(pt[i + 19])
            guard strokes <= 3 else { throw FormatError.malformed }
            s.fix = flags & 1 != 0
            s.transport = flags & 4 != 0
            s.utc = pt.u32(i + 2)
            if s.fix {
                refLat = pt.i32(i + 6)
                refLon = pt.i32(i + 10)
                s.speed = Double(pt.u16(i + 14)) / 100
                s.course = Double(pt[i + 16]) * 360 / 256
                s.sats = Int(pt[i + 18] >> 4)
                s.hdop = Double(pt[i + 18] & 15) / 2
            }
            if flags & 2 != 0 { s.rate = Double(pt[i + 17]) / 2 }
            i += 20
            seenKey = true
        } else if head & 0x80 != 0 {
            strokes = Int(head & 3)
            let fix = head & 0x40 != 0, rateValid = head & 0x20 != 0
            let length = 1 + (fix ? 5 : 0) + (rateValid ? 1 : 0) + strokes
            guard seenKey, head & 0x1c == 0, prevUTC != 0, !(fix && !prevFix) else { throw FormatError.malformed }
            guard n - i >= length else { throw FormatError.malformed }
            var d = i + 1
            s.fix = fix
            s.utc = prevUTC &+ 1
            if fix {
                refLat += 10 * Int32(Int8(bitPattern: pt[d]))
                refLon += 10 * Int32(Int8(bitPattern: pt[d + 1]))
                s.speed = Double(pt[d + 2]) * 0.05
                s.course = Double(pt[d + 3]) * 360 / 256
                s.sats = Int(pt[d + 4] >> 4)
                s.hdop = Double(pt[d + 4] & 15) / 2
                d += 5
            }
            if rateValid { s.rate = Double(pt[d]) / 2 }
            i += length - strokes
        } else if head == 0x02 {
            guard n - i == 6 else { throw FormatError.malformed }
            return (seconds, TrackEnd(reason: pt[i + 1], utc: pt.u32(i + 2)))
        } else {
            throw FormatError.malformed
        }
        guard i + strokes <= n else { throw FormatError.malformed }
        s.strokes = (0..<strokes).map { Double(pt[i + $0]) / 256 }
        i += strokes
        if s.fix {
            s.lat = Double(refLat) / 1e7
            s.lon = Double(refLon) / 1e7
        }
        prevUTC = s.utc
        prevFix = s.fix
        seconds.append(s)
    }
    return (seconds, nil)
}

public struct DecodedOuting: Equatable, Sendable {
    public var outingId: UInt64
    public var seconds: [TrackSecond]
    public var end: TrackEnd?
    public var chunks: [UInt32]

    public init(outingId: UInt64, seconds: [TrackSecond], end: TrackEnd? = nil, chunks: [UInt32] = []) {
        self.outingId = outingId
        self.seconds = seconds
        self.end = end
        self.chunks = chunks
    }
}

/// An outing as stored: blocks back to back. Blocks that do not open or decode are left out (a gap).
public func decodeOuting(_ body: Data, dataKeys: [UInt32: Data]) throws -> DecodedOuting {
    guard !body.isEmpty, body.count % blockSize == 0 else { throw FormatError.malformed }
    var byChunk: [UInt32: (seconds: [TrackSecond], end: TrackEnd?)] = [:]
    for at in stride(from: body.startIndex, to: body.endIndex, by: blockSize) {
        guard let (h, pt) = try? openBlock(body[at..<(at + blockSize)], dataKeys: dataKeys),
              let decoded = try? decodeChunk(pt) else { continue }
        byChunk[h.chunk] = decoded
    }
    var outing = DecodedOuting(outingId: body.u64(12), seconds: [])
    for chunk in byChunk.keys.sorted() {
        let c = byChunk[chunk]!
        outing.chunks.append(chunk)
        outing.seconds += c.seconds.filter { $0.utc != 0 }
        if let e = c.end { outing.end = e }
    }
    return outing
}
