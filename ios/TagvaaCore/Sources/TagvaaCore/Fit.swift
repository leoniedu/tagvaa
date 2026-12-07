import Foundation

/// A FIT activity file (FIT protocol 1.0): one record per paddling second, one lap, one session.
public enum FitWriter {
    static let epoch: UInt32 = 631_065_600

    enum Base: UInt8 {
        case enumeration = 0x00, uint8 = 0x02, uint16 = 0x84, sint32 = 0x85, uint32 = 0x86

        var size: Int {
            switch self {
            case .enumeration, .uint8: 1
            case .uint16: 2
            case .sint32, .uint32: 4
            }
        }
    }

    typealias Field = (num: UInt8, base: Base, value: Int64)

    struct Writer {
        var data = Data()
        var defined: Set<UInt8> = []

        mutating func message(local: UInt8, global: UInt16, _ fields: [Field]) {
            if !defined.contains(local) {
                data.append(0x40 | local)
                data.append(contentsOf: [0, 0])
                data.append(u16: global)
                data.append(UInt8(fields.count))
                for f in fields { data.append(contentsOf: [f.num, UInt8(f.base.size), f.base.rawValue]) }
                defined.insert(local)
            }
            data.append(local)
            for f in fields {
                let bits = UInt64(bitPattern: f.value)
                for k in 0..<f.base.size { data.append(UInt8(truncatingIfNeeded: bits >> (8 * k))) }
            }
        }
    }

    static let crcTable: [UInt16] = [0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401,
                                     0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4400]

    static func crc(_ data: Data, _ start: UInt16 = 0) -> UInt16 {
        data.reduce(start) { crc, byte in
            var c = crc
            c = ((c >> 4) & 0x0FFF) ^ crcTable[Int(c & 0xF)] ^ crcTable[Int(byte & 0xF)]
            c = ((c >> 4) & 0x0FFF) ^ crcTable[Int(c & 0xF)] ^ crcTable[Int(byte >> 4)]
            return c
        }
    }

    /// Seconds since the FIT epoch; 0 for a time before it.
    static func fitTime(_ utc: UInt32) -> Int64 { max(0, Int64(utc) - Int64(epoch)) }

    static func semicircles(_ degrees: Double) -> Int64 { Int64((degrees * 2_147_483_648 / 180).rounded()) }

    public static func activity(_ o: DecodedOuting, _ a: OutingAnalysis) -> Data {
        let paddling = o.seconds.filter { $0.fix && !$0.transport }
        let first = fitTime(paddling.map(\.utc).min() ?? a.start)
        let last = fitTime(paddling.map(\.utc).max() ?? a.start)
        let elapsed = min((last - first) * 1000, 0xFFFF_FFFE)
        var w = Writer()
        w.message(local: 0, global: 0, [(0, .enumeration, 4), (1, .uint16, 255), (2, .uint16, 1), (4, .uint32, first)])
        w.message(local: 1, global: 21, [(253, .uint32, first), (0, .enumeration, 0), (1, .enumeration, 0)])
        var distance = 0.0
        var prev: TrackSecond?
        for s in paddling {
            if let p = prev, bridges(p.utc, s.utc) { distance += greatCircle(p, s) }
            prev = s
            let cadence = s.rate.map { Int64(min(254, max(0, $0.rounded()))) } ?? 0xFF
            w.message(local: 2, global: 20, [
                (253, .uint32, fitTime(s.utc)), (0, .sint32, semicircles(s.lat)), (1, .sint32, semicircles(s.lon)),
                (5, .uint32, Int64((distance * 100).rounded())), (6, .uint16, Int64(min(65534, (s.speed * 1000).rounded()))),
                (4, .uint8, cadence),
            ])
        }
        w.message(local: 1, global: 21, [(253, .uint32, last), (0, .enumeration, 0), (1, .enumeration, 4)])
        let total = Int64((a.distance * 100).rounded())
        w.message(local: 3, global: 19, [
            (253, .uint32, last), (2, .uint32, first), (7, .uint32, elapsed), (8, .uint32, elapsed), (9, .uint32, total),
            (0, .enumeration, 9), (1, .enumeration, 1),
        ])
        w.message(local: 4, global: 18, [
            (253, .uint32, last), (2, .uint32, first), (7, .uint32, elapsed), (8, .uint32, elapsed), (9, .uint32, total),
            (5, .enumeration, 19), (6, .enumeration, 0), (25, .uint16, 0), (26, .uint16, 1),
            (0, .enumeration, 8), (1, .enumeration, 1),
        ])
        w.message(local: 5, global: 34, [
            (253, .uint32, last), (0, .uint32, elapsed), (1, .uint16, 1), (2, .enumeration, 0),
            (3, .enumeration, 26), (4, .enumeration, 1),
        ])
        var header = Data([14, 0x10])
        header.append(u16: 2132)
        header.append(u32: UInt32(w.data.count))
        header.append(Data(".FIT".utf8))
        header.append(u16: crc(header))
        var file = header + w.data
        file.append(u16: crc(file))
        return file
    }
}

/// `tagvaa-<boat>-<yyyy-MM-dd-HHmm>.fit`, in the given time zone.
public func fitFileName(boat: String, start: UInt32, timeZone: TimeZone) -> String {
    let f = DateFormatter()
    f.locale = Locale(identifier: "en_US_POSIX")
    f.timeZone = timeZone
    f.dateFormat = "yyyy-MM-dd-HHmm"
    let name = boat.map { " /:".contains($0) ? "_" : String($0) }.joined()
    return "tagvaa-\(name)-\(f.string(from: Date(timeIntervalSince1970: TimeInterval(start)))).fit"
}
