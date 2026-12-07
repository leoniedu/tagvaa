import Foundation

/// Bumped when the analysis changes, so phones rewrite older summaries.
public let analysisVersion = 1

public struct OutingSummary: Codable, Equatable, Sendable {
    public var a: Int
    public var start: UInt32
    public var end: UInt32
    public var paddling: Int
    /// whole metres
    public var distance: Int

    public init(a: Int, start: UInt32, end: UInt32, paddling: Int, distance: Int) {
        self.a = a
        self.start = start
        self.end = end
        self.paddling = paddling
        self.distance = distance
    }
}

public struct Bin: Equatable, Sendable {
    public var start: UInt32
    public var speed: Double?
    public var rate: Double?
}

public struct SpeedScale: Equatable, Sendable {
    public var low: Double
    public var high: Double

    /// Five equal steps from low to high, clamped; a flat outing is all band 2.
    public func band(_ speed: Double) -> Int {
        guard high - low >= 0.1 else { return 2 }
        return min(4, max(0, Int((speed - low) / ((high - low) / 5))))
    }
}

public struct Coordinate: Equatable, Sendable {
    public var lat: Double
    public var lon: Double
}

public struct Segment: Equatable, Sendable {
    public enum Kind: Equatable, Sendable { case paddling(band: Int), transport }
    public var kind: Kind
    public var points: [Coordinate]
}

public struct OutingAnalysis: Equatable, Sendable {
    public var start: UInt32
    public var end: UInt32
    public var duration: Int
    public var paddlingSeconds: Int
    /// metres
    public var distance: Double
    /// m/s over paddling time
    public var averageSpeed: Double?
    public var bins: [Bin]
    public var scale: SpeedScale
    public var segments: [Segment]
    public var summary: OutingSummary
}

let binSeconds: UInt32 = 15
let bridgeSeconds: UInt32 = 10
/// Two days of bins at most, whatever a wrong clock says.
let maxBins = 2 * 24 * 3600 / Int(binSeconds)

/// Whether a track continues from one second to the next: forward and at most `bridgeSeconds` later.
func bridges(_ a: UInt32, _ b: UInt32) -> Bool { b >= a && b - a <= bridgeSeconds }

func greatCircle(_ a: TrackSecond, _ b: TrackSecond) -> Double {
    let r = 6_371_000.0, rad = Double.pi / 180
    let dLat = (b.lat - a.lat) * rad, dLon = (b.lon - a.lon) * rad
    let h = sin(dLat / 2) * sin(dLat / 2) + cos(a.lat * rad) * cos(b.lat * rad) * sin(dLon / 2) * sin(dLon / 2)
    return 2 * r * asin(min(1, sqrt(h)))
}

func nearestRank(_ sorted: [Double], _ p: Double) -> Double {
    sorted[max(0, min(sorted.count - 1, Int((p * Double(sorted.count)).rounded(.up)) - 1))]
}

public func analyse(_ o: DecodedOuting) -> OutingAnalysis {
    let seconds = o.seconds
    let start = seconds.map(\.utc).min() ?? 0
    let latest = seconds.map(\.utc).max() ?? 0
    let end = max(o.end?.utc ?? latest, latest)
    let paddling = seconds.filter { $0.fix && !$0.transport }

    var distance = 0.0
    for (a, b) in zip(paddling, paddling.dropFirst()) where bridges(a.utc, b.utc) { distance += greatCircle(a, b) }

    var bins: [Bin] = []
    if !seconds.isEmpty {
        let count = min(Int((latest - start) / binSeconds) + 1, maxBins)
        var speeds = [[Double]](repeating: [], count: count), rates = [[Double]](repeating: [], count: count)
        for s in seconds {
            let k = Int((s.utc - start) / binSeconds)
            guard k < count else { continue }
            if s.fix && !s.transport { speeds[k].append(s.speed) }
            if !s.transport, let r = s.rate { rates[k].append(r) }
        }
        func mean(_ v: [Double]) -> Double? { v.count >= 5 ? v.reduce(0, +) / Double(v.count) : nil }
        bins = (0..<count).map { Bin(start: start + UInt32($0) * binSeconds, speed: mean(speeds[$0]), rate: mean(rates[$0])) }
    }

    let binSpeeds = bins.compactMap(\.speed).sorted()
    let scale = binSpeeds.isEmpty ? SpeedScale(low: 0, high: 0)
        : SpeedScale(low: nearestRank(binSpeeds, 0.05), high: nearestRank(binSpeeds, 0.95))

    var segments: [Segment] = []
    var current: Segment?
    var prev: UInt32 = 0
    for s in seconds where s.fix {
        let k = Int((s.utc - start) / binSeconds)
        let speed = k < bins.count ? bins[k].speed ?? s.speed : s.speed
        let kind: Segment.Kind = s.transport ? .transport : .paddling(band: scale.band(speed))
        let point = Coordinate(lat: s.lat, lon: s.lon)
        if var c = current, bridges(prev, s.utc), c.kind == kind {
            c.points.append(point)
            current = c
        } else if var c = current, bridges(prev, s.utc), case .paddling = c.kind, case .paddling = kind {
            c.points.append(point)
            segments.append(c)
            current = Segment(kind: kind, points: [point])
        } else {
            if let c = current { segments.append(c) }
            current = Segment(kind: kind, points: [point])
        }
        prev = s.utc
    }
    if let c = current { segments.append(c) }

    let summary = OutingSummary(a: analysisVersion, start: start, end: end, paddling: paddling.count,
                                distance: Int(distance.rounded()))
    return OutingAnalysis(start: start, end: end, duration: Int(end) - Int(start), paddlingSeconds: paddling.count,
                          distance: distance, averageSpeed: paddling.isEmpty ? nil : distance / Double(paddling.count),
                          bins: bins, scale: scale, segments: segments, summary: summary)
}
