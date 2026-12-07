import Foundation
import XCTest
@testable import TagvaaCore

final class TagSessionTests: XCTestCase {
    var sim: TagSim!
    var s: TagSession!

    override func setUpWithError() throws {
        sim = try TagSim()
        s = TagSession(sim)
    }

    override func tearDown() {
        s = nil
        sim = nil
    }

    func claimed() async throws {
        _ = try await s.hello()
        try await s.claim(keys: testKeys)
    }

    func authed() async throws {
        _ = try await s.hello()
        try await s.auth(role: .data, key: derive(dataKey00, Info.auth))
    }

    func testHelloOnABlankTag() async throws {
        let h = try await s.hello()
        XCTAssertFalse(h.claimed)
        XCTAssertEqual(h.tagId, "665544332211")
        XCTAssertEqual(h.proto, 1)
        XCTAssertEqual(h.fw, 0x0701)
        XCTAssertGreaterThan(h.blocksTotal, 0)
        XCTAssertEqual(h.challenge.count, 16)
        XCTAssertEqual(s.lastHello, h)
    }

    func testClaimThenAuth() async throws {
        try await claimed()
        let h = try await s.hello()
        XCTAssertTrue(h.claimed)
        XCTAssertEqual(h.keyGen, 1)
        try await s.auth(role: .data, key: derive(dataKey00, Info.auth))
        _ = try await s.hello()
        await XCTAssertThrowsAsync(try await s.auth(role: .data, key: derive(adminKey20, Info.auth)), TagError.status(.auth, .authFailed))
        await XCTAssertThrowsAsync(try await s.claim(keys: testKeys), TagError.status(.claimBegin, .alreadyClaimed))
    }

    func testPullSeveralOutingsAtBothLinkSizes() async throws {
        try await claimed()
        sim.send("R 300")
        sim.send("R 120")
        sim.send("R 60")
        sim.send("M 182")
        try await authed()
        let entries = try await s.list()
        XCTAssertEqual(entries.count, 3)
        XCTAssertTrue(entries.allSatisfy { $0.closed && !$0.confirmed && $0.hasEnd && $0.keyGen == 1 })
        XCTAssertEqual(entries.map(\.firstBlockSeq), entries.map(\.firstBlockSeq).sorted())
        var bodies: [Data] = []
        for (e, n) in zip(entries, [300, 120, 60]) {
            let p = try await s.pull(e, dataKeys: testKeys.dataKeys)
            XCTAssertTrue(p.complete)
            XCTAssertEqual(p.blocks.count, Int(e.blocks))
            let o = try decodeOuting(p.body, dataKeys: testKeys.dataKeys)
            XCTAssertEqual(o.seconds.count, n)
            XCTAssertEqual(o.outingId, e.outingId)
            bodies.append(p.body)
        }
        XCTAssertEqual(s.reads, 3)
        sim.send("M 244")
        let again = try await s.pull(entries[0], dataKeys: testKeys.dataKeys)
        XCTAssertEqual(again.body, bodies[0])
    }

    func testConfirm() async throws {
        try await claimed()
        sim.send("R 30")
        sim.send("R 30")
        try await authed()
        let entries = try await s.list()
        try await s.confirm(outingId: entries[0].outingId)
        let after = try await s.list()
        XCTAssertEqual(after.map(\.confirmed), [true, false])
        try await s.confirm(outingId: entries[0].outingId)
        await XCTAssertThrowsAsync(try await s.confirm(outingId: 0xdead), TagError.status(.confirm, .notFound))
    }

    func testCorruptedFrameIsReadAgain() async throws {
        try await claimed()
        sim.send("R 300")
        try await authed()
        let e = try await s.list()[0]
        var done = false
        sim.tamper = { p in
            if !done, case .frame(var f) = p, f.u32(0) == 1, f.u16(4) == 0 {
                done = true
                f[f.startIndex + 10] ^= 1
                return .frame(f)
            }
            return p
        }
        let pulled = try await s.pull(e, dataKeys: testKeys.dataKeys)
        XCTAssertTrue(done)
        XCTAssertTrue(pulled.complete)
        XCTAssertEqual(s.reads, 2)
        XCTAssertEqual(pulled.blocks.count, Int(e.blocks))
        XCTAssertNoThrow(try openBlock(pulled.blocks[1]!, dataKeys: testKeys.dataKeys))
    }

    func testLostBlockIsReadAgain() async throws {
        try await claimed()
        sim.send("R 300")
        try await authed()
        let e = try await s.list()[0]
        var firstRead = true
        sim.tamper = { p in
            if case .response(let r) = p, r.first == 0x84 { firstRead = false }
            if firstRead, case .frame(let f) = p, f.u32(0) == 0 { return nil }
            return p
        }
        let pulled = try await s.pull(e, dataKeys: testKeys.dataKeys)
        XCTAssertTrue(pulled.complete)
        XCTAssertEqual(s.reads, 2)
        XCTAssertNotNil(pulled.blocks[0])
        XCTAssertEqual(pulled.blocks.count, Int(e.blocks))
    }

    func testBusyIsReported() async throws {
        try await claimed()
        try await authed()
        sim.busyOnce = [.list]
        await XCTAssertThrowsAsync(try await s.list(), TagError.status(.list, .busy))
        let entries = try await s.list()
        XCTAssertEqual(entries, [])
    }

    func testWrappedStoreIsNotReRead() async throws {
        try await claimed()
        sim.send("R 20000")
        try await authed()
        XCTAssertEqual(s.lastHello?.lostOutings, 1)
        let entries = try await s.list()
        XCTAssertEqual(entries.count, 1)
        XCTAssertLessThan(entries[0].blocks, 128)
        let pulled = try await s.pull(entries[0], dataKeys: testKeys.dataKeys)
        XCTAssertTrue(pulled.complete)
        XCTAssertEqual(s.reads, 1)
        XCTAssertGreaterThan(pulled.blocks.keys.min()!, 0)
        XCTAssertEqual(pulled.blocks.count, Int(entries[0].blocks))
    }

    func testClosedLinkThrows() async throws {
        sim.tamper = { [unowned sim] _ in
            sim!.close()
            return nil
        }
        await XCTAssertThrowsAsync(try await s.hello(), TagError.closed)
        await XCTAssertThrowsAsync(try await s.hello(), TagError.closed)
    }
}
