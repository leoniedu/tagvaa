import Foundation
import XCTest
@testable import TagvaaCore

final class AnalysisTests: XCTestCase {
    let start: UInt32 = 1765000000
    let step = 3.0 * 180 / (Double.pi * 6_371_000)

    /// One second at offset t, 3 m/s north of (−12.97, −38.51) by t × 3 m.
    func second(_ t: Int, speed: Double = 3, rate: Double? = 60, transport: Bool = false, fix: Bool = true) -> TrackSecond {
        TrackSecond(utc: start + UInt32(t), fix: fix, lat: fix ? -12.97 + step * Double(t) : 0, lon: fix ? -38.51 : 0,
                    speed: fix ? speed : 0, rate: rate, transport: transport)
    }

    func outing(_ seconds: [TrackSecond], end: UInt32? = nil) -> DecodedOuting {
        DecodedOuting(outingId: 1, seconds: seconds, end: end.map { TrackEnd(reason: 1, utc: $0) })
    }

    func testStraightRun() throws {
        let o = try decodeOuting(testOutingBody(outingId: 1, start: start, seconds: 300, speed: 3), dataKeys: [1: dataKey00])
        let a = analyse(o)
        XCTAssertEqual(a.start, start)
        XCTAssertEqual(a.end, start + 300)
        XCTAssertEqual(a.duration, 300)
        XCTAssertEqual(a.paddlingSeconds, 300)
        XCTAssertEqual(a.distance, 897, accuracy: 1)
        XCTAssertEqual(a.averageSpeed!, 897.0 / 300, accuracy: 0.01)
        XCTAssertEqual(a.bins.count, 20)
        XCTAssertEqual(a.bins.first?.start, start)
        XCTAssertEqual(a.bins.last?.start, start + 285)
        for b in a.bins {
            XCTAssertEqual(b.speed!, 3, accuracy: 0.001)
            XCTAssertEqual(b.rate, 60)
        }
        XCTAssertEqual(a.summary, OutingSummary(a: 1, start: start, end: start + 300, paddling: 300, distance: 897))
        XCTAssertEqual(a.segments.count, 1)
        XCTAssertEqual(a.segments[0].kind, .paddling(band: 2))
        XCTAssertEqual(a.segments[0].points.count, 300)
    }

    func testGapOverTenSecondsAddsNothing() {
        let a = analyse(outing((0..<100).map { second($0) } + (120..<220).map { second($0) }))
        XCTAssertEqual(a.distance, 2 * 99 * 3, accuracy: 0.1)
        XCTAssertEqual(a.segments.count, 2)
        XCTAssertEqual(a.end, start + 219)
    }

    func testGapOfTenSecondsIsBridged() {
        let a = analyse(outing((0..<100).map { second($0) } + (109..<209).map { second($0) }))
        XCTAssertEqual(a.distance, 2 * 99 * 3 + 30, accuracy: 0.1)
        XCTAssertEqual(a.segments.count, 1)
    }

    func testTransportAndNoFix() {
        let seconds = (0..<60).map { second($0) } + (60..<90).map { second($0, rate: nil, transport: true) }
            + (90..<100).map { second($0, rate: nil, fix: false) }
        let a = analyse(outing(seconds))
        XCTAssertEqual(a.paddlingSeconds, 60)
        XCTAssertEqual(a.distance, 59 * 3, accuracy: 0.1)
        XCTAssertEqual(a.segments.map(\.kind), [.paddling(band: 2), .transport])
        XCTAssertEqual(a.segments[1].points.count, 30)
        XCTAssertEqual(a.duration, 99)
    }

    func testBinNeedsFiveSeconds() {
        let seconds = (0..<4).map { second($0) } + (15..<30).map { second($0, rate: $0 < 19 ? 60 : nil) }
        let a = analyse(outing(seconds))
        XCTAssertEqual(a.bins.count, 2)
        XCTAssertNil(a.bins[0].speed)
        XCTAssertNil(a.bins[0].rate)
        XCTAssertEqual(a.bins[1].speed!, 3, accuracy: 1e-9)
        XCTAssertNil(a.bins[1].rate)
    }

    func testScaleAndBands() {
        let seconds = (0..<300).map { second($0, speed: Double($0 / 15 + 1)) }
        let a = analyse(outing(seconds))
        XCTAssertEqual(a.scale.low, 1)
        XCTAssertEqual(a.scale.high, 19)
        XCTAssertEqual(a.scale.band(0.5), 0)
        XCTAssertEqual(a.scale.band(1), 0)
        XCTAssertEqual(a.scale.band(10), 2)
        XCTAssertEqual(a.scale.band(19), 4)
        XCTAssertEqual(a.scale.band(20), 4)
        XCTAssertEqual(a.segments.first?.kind, .paddling(band: 0))
        XCTAssertEqual(a.segments.last?.kind, .paddling(band: 4))
        for (x, y) in zip(a.segments, a.segments.dropFirst()) { XCTAssertEqual(x.points.last, y.points.first) }

        let flat = analyse(outing((0..<60).map { second($0) }))
        XCTAssertEqual(flat.scale.band(3), 2)
        XCTAssertEqual(flat.scale.band(30), 2)
    }

    func testSummaryJSONKeys() throws {
        let json = try JSONEncoder().encode(OutingSummary(a: 1, start: 1, end: 2, paddling: 3, distance: 4))
        let keys = try (JSONSerialization.jsonObject(with: json) as! [String: Any]).keys.sorted()
        XCTAssertEqual(keys, ["a", "distance", "end", "paddling", "start"])
    }

    func testBackwardClockStepIsAGap() {
        let seconds = (0..<20).map { second($0) } + (10..<30).map { second($0) }
        let a = analyse(outing(seconds))
        XCTAssertEqual(a.start, start)
        XCTAssertEqual(a.end, start + 29)
        XCTAssertEqual(a.duration, 29)
        XCTAssertEqual(a.distance, 2 * 19 * 3, accuracy: 0.1)
        XCTAssertEqual(a.segments.count, 2)
        XCTAssertEqual(a.bins.count, 2)
    }

    func testFarFutureSecondDoesNotBlowUpTheBins() {
        var far = second(0)
        far.utc = UInt32.max
        let a = analyse(outing((0..<20).map { second($0) } + [far]))
        XCTAssertLessThanOrEqual(a.bins.count, 2 * 24 * 3600 / 15)
        XCTAssertEqual(a.distance, 19 * 3, accuracy: 0.1)
    }

    func testNoSeconds() {
        let a = analyse(outing([]))
        XCTAssertEqual(a.paddlingSeconds, 0)
        XCTAssertEqual(a.distance, 0)
        XCTAssertEqual(a.bins, [])
        XCTAssertEqual(a.segments, [])
        XCTAssertNil(a.averageSpeed)
        XCTAssertEqual(a.summary.paddling, 0)
    }
}
