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

    func testSpanLeavesOutTransport() {
        let s = (0..<60).map { second($0, transport: true) } + (60..<180).map { second($0) }
            + (180..<240).map { second($0, transport: true) }
        let d = outing(s)
        let w = healthWorkout(d, analyse(d))
        XCTAssertEqual(w.start, date(t0 + 60))
        XCTAssertEqual(w.end, date(t0 + 179))
    }

    func testAllTransportKeepsTheOutingSpan() {
        let d = outing((0..<60).map { second($0, transport: true) })
        let a = analyse(d)
        let w = healthWorkout(d, a)
        XCTAssertEqual([w.start, w.end], [date(a.start), date(a.end)])
    }

    final class Sink: WorkoutSink {
        var calls: [String] = []
        var syncs: [HealthSync] = []
        var failAt: String?
        func step(_ name: String) throws {
            calls.append(name)
            if name == failAt { throw HealthTestError.denied }
        }
        func begin(at start: Date) async throws { try step("begin") }
        func addDistance(_ meters: Double, start: Date, end: Date, sync: HealthSync) async throws {
            syncs.append(sync)
            try step("distance \(Int(meters))")
        }
        func addIdentity(externalID: String, sync: HealthSync) async throws {
            syncs.append(sync)
            try step("id \(externalID)")
        }
        func finish(at end: Date) async throws { try step("finish") }
        func discard() { calls.append("discard") }
        func addRoute(_ route: [RoutePoint], sync: HealthSync) async throws {
            syncs.append(sync)
            try step("route \(route.count)")
        }
    }

    enum HealthTestError: Error { case denied }

    func workout(meters: Double = 500, points: Int = 3) -> HealthWorkout {
        HealthWorkout(start: date(t0), end: date(t0 + 600), meters: meters,
                      route: (0..<points).map { RoutePoint(lat: 0, lon: 0, time: date(t0 + UInt32($0))) })
    }

    func testSavesTheWorkoutThenItsRoute() async throws {
        let sink = Sink()
        let r = try await saveWorkout(workout(), outing: "01", to: sink)
        XCTAssertEqual(r, .saved)
        XCTAssertEqual(sink.calls, ["begin", "distance 500", "id tagvaa-01", "finish", "route 3"])
    }

    func testSavingAgainReplacesTheEarlierSave() async throws {
        let (first, again, other) = (Sink(), Sink(), Sink())
        _ = try await saveWorkout(workout(), outing: "01", savedAt: date(t0 + 1000), to: first)
        _ = try await saveWorkout(workout(), outing: "01", savedAt: date(t0 + 1001), to: again)
        _ = try await saveWorkout(workout(), outing: "02", savedAt: date(t0 + 1000), to: other)
        XCTAssertEqual(first.syncs.map(\.id), ["tagvaa-01-distance", "tagvaa-01", "tagvaa-01-route"])
        XCTAssertEqual(again.syncs.map(\.id), first.syncs.map(\.id))
        XCTAssertEqual(Set(first.syncs.map(\.version)), [Int(t0 + 1000) * 1000])
        XCTAssertEqual(Set(again.syncs.map(\.version)), [Int(t0 + 1001) * 1000])
        XCTAssertEqual(other.syncs.map(\.id), ["tagvaa-02-distance", "tagvaa-02", "tagvaa-02-route"])
    }

    func testARouteThatFailsKeepsTheWorkout() async throws {
        let sink = Sink()
        sink.failAt = "route 3"
        let r = try await saveWorkout(workout(), outing: "01", to: sink)
        XCTAssertEqual(r, .savedWithoutRoute)
        XCTAssertFalse(sink.calls.contains("discard"))
    }

    func testAFailureBeforeFinishingDiscards() async throws {
        let sink = Sink()
        sink.failAt = "distance 500"
        do {
            _ = try await saveWorkout(workout(), outing: "01", to: sink)
            XCTFail("saved")
        } catch {}
        XCTAssertEqual(sink.calls, ["begin", "distance 500", "discard"])
    }

    func testNoDistanceOrRouteWhenThereIsNone() async throws {
        let sink = Sink()
        let r = try await saveWorkout(workout(meters: 0, points: 0), outing: "02", to: sink)
        XCTAssertEqual(r, .saved)
        XCTAssertEqual(sink.calls, ["begin", "id tagvaa-02", "finish"])
    }
}
