import Foundation
import XCTest
@testable import TagvaaCore

final class VisitPlannerTests: XCTestCase {
    let t0 = Date(timeIntervalSince1970: 1765000000)
    let a = UUID(), b = UUID()

    func at(_ s: TimeInterval) -> Date { t0.addingTimeInterval(s) }

    func hello(_ tagId: String, claimed: Bool = true) -> Hello {
        Hello(proto: 1, fw: 0x0701, tagId: tagId, claimed: claimed, keyGen: claimed ? 1 : 0, challenge: Data(count: 16),
              blocksUsed: 0, blocksTotal: 128, lostOutings: 0)
    }

    func synced(_ tagId: String) -> VisitOutcome { .synced(hello(tagId), pulled: 0, confirmed: 0) }

    func testNewTagsComeFirst() {
        var p = VisitPlanner()
        p.seen(a, at: at(0))
        p.visited(a, synced("aaaaaaaaaaaa"), at: at(0))
        p.seen(b, at: at(1))
        XCTAssertEqual(p.next(at: at(2), hasWork: { _ in true }), b)
        p.visited(b, synced("bbbbbbbbbbbb"), at: at(2))
        XCTAssertEqual(p.next(at: at(3), hasWork: { $0 == "aaaaaaaaaaaa" }), a)
    }

    func testTeamTagWithWorkIsVisitedAgain() {
        var p = VisitPlanner()
        p.seen(a, at: at(0))
        p.visited(a, synced("aaaaaaaaaaaa"), at: at(0))
        XCTAssertEqual(p.next(at: at(10), hasWork: { $0 == "aaaaaaaaaaaa" }), a)
        XCTAssertNil(p.next(at: at(10), hasWork: { _ in false }))
        p.seen(a, at: at(299))
        XCTAssertNil(p.next(at: at(299), hasWork: { _ in false }))
        XCTAssertEqual(p.next(at: at(300), hasWork: { _ in false }), a)
    }

    func testKeysThatDoNotMatchAreTriedAgainLater() {
        var p = VisitPlanner()
        p.seen(a, at: at(0))
        p.visited(a, .keysDoNotMatch(hello("aaaaaaaaaaaa")), at: at(0))
        XCTAssertNil(p.next(at: at(10), hasWork: { _ in false }))
        p.seen(a, at: at(300))
        XCTAssertEqual(p.next(at: at(300), hasWork: { _ in false }), a)
    }

    func testForeignIsSkippedUntilReset() {
        var p = VisitPlanner()
        p.seen(a, at: at(0))
        p.visited(a, .foreign(hello("aaaaaaaaaaaa")), at: at(0))
        XCTAssertNil(p.next(at: at(1), hasWork: { _ in true }))
        p.seen(a, at: at(400))
        XCTAssertNil(p.next(at: at(400), hasWork: { _ in true }))
        p.reset()
        XCTAssertEqual(p.next(at: at(401), hasWork: { _ in false }), a)
    }

    func testBusyWaitsTwentySeconds() {
        var p = VisitPlanner()
        p.seen(a, at: at(0))
        p.busy(a, at: at(0))
        XCTAssertNil(p.next(at: at(19), hasWork: { _ in true }))
        XCTAssertEqual(p.next(at: at(20), hasWork: { _ in true }), a)
    }

    func testUnseenForAMinuteIsDropped() {
        var p = VisitPlanner()
        p.seen(a, at: at(0))
        p.seen(b, at: at(0))
        p.visited(b, .unclaimed(hello("bbbbbbbbbbbb", claimed: false)), at: at(0))
        XCTAssertEqual(p.next(at: at(60), hasWork: { _ in true }), a)
        XCTAssertEqual(p.unclaimed(at: at(60)).map(\.tag), ["bbbbbbbbbbbb"])
        XCTAssertNil(p.next(at: at(61), hasWork: { _ in true }))
        XCTAssertTrue(p.unclaimed(at: at(61)).isEmpty)
    }

    func testUnclaimedIsListedNotRevisited() {
        var p = VisitPlanner()
        p.seen(a, at: at(0))
        p.visited(a, .unclaimed(hello("665544332211", claimed: false)), at: at(0))
        let listed = p.unclaimed(at: at(5))
        XCTAssertEqual(listed.map(\.id), [a])
        XCTAssertEqual(listed.map(\.tag), ["665544332211"])
        XCTAssertNil(p.next(at: at(5), hasWork: { _ in true }))
        p.visited(a, synced("665544332211"), at: at(6))
        XCTAssertTrue(p.unclaimed(at: at(7)).isEmpty)
    }
}
