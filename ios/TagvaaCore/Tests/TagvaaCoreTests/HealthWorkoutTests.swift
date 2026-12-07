import Foundation
import XCTest
@testable import TagvaaCore

final class HealthWorkoutTests: XCTestCase {
    let t0: UInt32 = 1765000000

    func second(_ i: Int, fix: Bool = true, transport: Bool = false) -> TrackSecond {
        TrackSecond(utc: t0 + UInt32(i), fix: fix, lat: -12.97 + Double(i) * 0.00002, lon: -38.5, speed: 2.2, sats: 9,
                    hdop: 0.9, rate: 60, transport: transport)
    }

    func outing(_ s: [TrackSecond]) -> DecodedOuting { DecodedOuting(outingId: 1, seconds: s) }

    func date(_ utc: UInt32) -> Date { Date(timeIntervalSince1970: TimeInterval(utc)) }

    func testWorkoutSpansTheOuting() {
        let d = outing((0..<120).map { second($0) })
        let a = analyse(d)
        let w = healthWorkout(d, a)
        XCTAssertEqual(a.start, t0)
        XCTAssertEqual(w.start, date(a.start))
        XCTAssertEqual(w.end, date(a.end))
    }

    func testMetersAreTheAnalysisDistance() {
        let d = outing((0..<120).map { second($0) })
        let a = analyse(d)
        XCTAssertGreaterThan(a.distance, 0)
        XCTAssertEqual(healthWorkout(d, a).meters, a.distance)
    }

    func testRouteKeepsOnlyFixes() {
        let s = (0..<60).map { second($0, fix: $0 % 10 != 3) }
        let d = outing(s.reversed())
        let w = healthWorkout(d, analyse(d))
        XCTAssertEqual(w.route.count, 54)
        XCTAssertEqual(w.route.map(\.time), w.route.map(\.time).sorted())
        XCTAssertEqual(w.route.first, RoutePoint(lat: s[0].lat, lon: s[0].lon, time: date(t0)))
        XCTAssertFalse(w.route.contains { $0.time == date(t0 + 3) })
    }

    func testRouteSkipsTransport() {
        let d = outing((0..<60).map { second($0) } + (60..<120).map { second($0, transport: true) })
        let w = healthWorkout(d, analyse(d))
        XCTAssertEqual(w.route.count, 60)
        XCTAssertEqual(w.route.last?.time, date(t0 + 59))
    }

    func testNoFixesGivesNoRoute() {
        let d = outing((0..<60).map { second($0, fix: false) })
        XCTAssertEqual(healthWorkout(d, analyse(d)).route, [])
    }
}
