import Foundation
import XCTest
@testable import TagvaaCore

final class OutingsFeedTests: XCTestCase {
    let tag = "665544332211"
    var svc: TestService!
    var admin: ServiceClient!
    var team: String!
    var dir: URL!

    override func setUp() async throws {
        svc = try TestService.start()
        admin = try await svc.signedIn("a")
        team = try await admin.createTeam(name: Data("n".utf8), memberName: Data("m".utf8))
        dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    }

    override func tearDown() {
        Interleave.beforeCrewPut = nil
        svc?.stop()
        if let dir { try? FileManager.default.removeItem(at: dir) }
    }

    func sealedSummary(_ s: OutingSummary, _ outing: String) throws -> Data {
        try sealBlob(JSONEncoder().encode(s), keys: testKeys, purpose: .summary(outing: outing))
    }

    /// Uploads an outing (and its summary, if given); its id.
    @discardableResult
    func upload(_ id: UInt64, start: UInt32 = 1765000000, seconds: Int = 120, transport: Set<Int> = [],
                summary: OutingSummary? = nil) async throws -> (outing: String, body: Data) {
        let outing = outingHex(id)
        let body = testOutingBody(outingId: id, start: start, seconds: seconds, transport: transport)
        _ = try await admin.upload(team: team, outing: outing, tag: tag, body: body)
        if let summary { try await admin.putSummary(team: team, outing: outing, summary: sealedSummary(summary, outing)) }
        return (outing, body)
    }

    /// b joins the admin's team and is approved; b's client and user id.
    func member() async throws -> (client: ServiceClient, user: String) {
        let b = ServiceClient(baseURL: svc.baseURL)
        let user = try await b.signIn(identityToken: svc.appleToken("b"))
        let url = try await admin.makeInvite(team: team)
        _ = try await b.join(code: XCTUnwrap(URL(string: url)).lastPathComponent, memberName: Data("b".utf8))
        try await admin.decide(team: team, user: user, approve: true)
        return (b, user)
    }

    /// Another phone's feed, with its own store.
    func phone(_ client: ServiceClient, _ name: String) throws -> (OutingStore, OutingsFeed) {
        let store = try OutingStore(directory: dir.appendingPathComponent(name))
        return (store, OutingsFeed(client: client, store: store, team: team, keys: testKeys))
    }

    func crew(_ store: OutingStore, _ outing: String) -> [String]? { store.listed.first { $0.outing == outing }?.crew }

    func feed() throws -> (OutingStore, OutingsFeed) {
        let store = try OutingStore(directory: dir)
        return (store, OutingsFeed(client: admin, store: store, team: team, keys: testKeys))
    }

    func serviceSummary(_ outing: String) async throws -> OutingSummary? {
        let page = try await admin.outings(team: team, since: 0)
        guard let blob = page.outings.first(where: { $0.outing == outing })?.summary else { return nil }
        return try JSONDecoder().decode(OutingSummary.self,
                                        from: openBlob(blob, dataKeys: testKeys.dataKeys, purpose: .summary(outing: outing)))
    }

    func testRefreshFollowsChangesAndDeletions() async throws {
        let s = OutingSummary(a: 1, start: 1765000000, end: 1765000120, paddling: 120, distance: 357)
        let (one, oneBody) = try await upload(0xA1, summary: s)
        try await upload(0xA2, summary: s)
        try await upload(0xA3)
        let (store, feed) = try feed()
        try await feed.refresh()
        XCTAssertEqual(Set(store.listed.map(\.outing)), [outingHex(0xA1), outingHex(0xA2), outingHex(0xA3)])
        XCTAssertEqual(store.listed.first { $0.outing == one }?.summary, s)
        XCTAssertNil(store.listed.first { $0.outing == outingHex(0xA3) }?.summary)
        XCTAssertEqual(feed.serviceBlocks(one), oneBody.count / 512)
        XCTAssertNil(feed.serviceBlocks("ffffffffffffffff"))
        XCTAssertGreaterThan(store.seq, 0)

        try store.saveBlocks(one, tag: tag, body: oneBody)
        XCTAssertEqual(store.blocks(one), oneBody)
        let status = try await svc.raw("DELETE", "/v1/teams/\(team!)/outings/\(one)", token: admin.token)
        XCTAssertEqual(status, 200)
        try await feed.refresh()
        XCTAssertEqual(store.listed.count, 2)
        XCTAssertFalse(store.listed.contains { $0.outing == one })
        XCTAssertNil(store.blocks(one))
        XCTAssertFalse(FileManager.default.fileExists(atPath: dir.appendingPathComponent(one + ".blocks").path))

        let again = try OutingStore(directory: dir)
        XCTAssertEqual(again.seq, store.seq)
        XCTAssertEqual(again.listed, store.listed)
    }

    func testSummaryThatDoesNotOpenCountsAsMissing() async throws {
        let (outing, _) = try await upload(0xA4)
        try await admin.putSummary(team: team, outing: outing, summary: Data("not sealed".utf8))
        let (store, feed) = try feed()
        try await feed.refresh()
        XCTAssertEqual(store.listed.count, 1)
        XCTAssertNil(store.listed[0].summary)
        XCTAssertEqual(feed.needsSummary(), [outing])
    }

    func testOpenDownloadsAndWritesAMissingSummary() async throws {
        let (outing, body) = try await upload(0xB1)
        let (store, feed) = try feed()
        try await feed.refresh()
        XCTAssertEqual(feed.needsSummary(), [outing])
        let (decoded, analysis) = try await feed.open(outing)
        XCTAssertEqual(decoded.outingId, 0xB1)
        XCTAssertEqual(analysis.paddlingSeconds, 120)
        XCTAssertEqual(store.blocks(outing), body)
        XCTAssertNil(store.state(outing))
        XCTAssertEqual(store.listed[0].summary, analysis.summary)
        try await feed.refresh()
        XCTAssertEqual(store.listed[0].summary, analysis.summary)
        let written = try await serviceSummary(outing)
        XCTAssertEqual(written, analysis.summary)
        XCTAssertEqual(feed.needsSummary(), [])
    }

    func testOpenUsesCompleteLocalBlocks() async throws {
        let (outing, body) = try await upload(0xC1)
        let (store, feed) = try feed()
        try await feed.refresh()
        try store.saveBlocks(outing, tag: tag, body: body)
        svc.stop()
        let (_, analysis) = try await feed.open(outing)
        XCTAssertEqual(analysis.paddlingSeconds, 120)
        XCTAssertEqual(feed.needsSummary(), [outing])
    }

    func testOpenDownloadsWhenLocalBlocksAreShort() async throws {
        let (outing, body) = try await upload(0xC2)
        let (store, feed) = try feed()
        try await feed.refresh()
        try store.saveBlocks(outing, tag: tag, body: body.prefix(512))
        let (decoded, _) = try await feed.open(outing)
        XCTAssertEqual(decoded.seconds.count, 120)
        XCTAssertEqual(store.blocks(outing), body)
    }

    func testOpenRewritesAnOlderSummary() async throws {
        let old = OutingSummary(a: 0, start: 1765000000, end: 1765000120, paddling: 1, distance: 1)
        let (outing, _) = try await upload(0xD1, summary: old)
        let (_, feed) = try feed()
        try await feed.refresh()
        XCTAssertEqual(feed.needsSummary(), [outing])
        _ = try await feed.open(outing)
        let written = try await serviceSummary(outing)
        XCTAssertEqual(written?.a, 1)
        XCTAssertEqual(written?.paddling, 120)
    }

    func testVisibleHidesOutingsWithoutPaddling() async throws {
        let (car, _) = try await upload(0xE1, seconds: 60, transport: Set(0..<60))
        let (early, _) = try await upload(0xE2, start: 1765000000)
        let (late, _) = try await upload(0xE3, start: 1765090000)
        let (_, feed) = try feed()
        try await feed.refresh()
        XCTAssertEqual(feed.visible, [])
        for o in [car, early, late] { _ = try await feed.open(o) }
        XCTAssertEqual(feed.visible.map(\.outing), [late, early])
    }

    func testGroupsByLocalDay() {
        func item(_ outing: String, _ start: UInt32) -> ListedOuting {
            ListedOuting(outing: outing, tag: tag, blocks: 1,
                         summary: OutingSummary(a: 1, start: start, end: start + 60, paddling: 60, distance: 100))
        }
        let evening = item("a", 1765067400), morning = item("b", 1765098000)
        let days = groupByDay([morning, evening], timeZone: TimeZone(identifier: "America/Bahia")!)
        XCTAssertEqual(days.map { [$0.day.year, $0.day.month, $0.day.day] }, [[2025, 12, 7], [2025, 12, 6]])
        XCTAssertEqual(days.map { $0.items.map(\.outing) }, [["b"], ["a"]])
        let utc = groupByDay([morning, evening], timeZone: TimeZone(identifier: "UTC")!)
        XCTAssertEqual(utc.count, 1)
        XCTAssertEqual(utc[0].items.map(\.outing), ["b", "a"])
    }

    func testStoreStates() throws {
        let store = try OutingStore(directory: dir)
        try store.saveBlocks("01", tag: tag, body: Data([1]))
        try store.setState("01", tag: tag, .pulled)
        try store.setState("02", tag: tag, .uploaded)
        XCTAssertEqual(store.state("01"), .pulled)
        XCTAssertEqual(store.outings(in: .pulled).map(\.outing), ["01"])
        XCTAssertEqual(store.outings(in: .uploaded).map(\.tag), [tag])
        try store.setState("01", tag: tag, .confirmed)
        XCTAssertEqual(store.outings(in: .pulled).count, 0)
        let again = try OutingStore(directory: dir)
        XCTAssertEqual(again.state("01"), .confirmed)
        XCTAssertEqual(again.blocks("01"), Data([1]))
        try again.remove("01")
        XCTAssertNil(again.state("01"))
        XCTAssertNil(again.blocks("01"))
    }

    func testTickShowsOnAnotherPhone() async throws {
        let (outing, _) = try await upload(0xC1)
        let b = try await member()
        let (_, feedA) = try feed()
        try await feedA.refresh()
        try await feedA.setAboard(outing, user: b.user, true)
        let (storeB, feedB) = try phone(b.client, "b")
        try await feedB.refresh()
        XCTAssertEqual(crew(storeB, outing), [b.user])
    }

    func testUntickRemoves() async throws {
        let (outing, _) = try await upload(0xC2)
        let (store, feed) = try feed()
        try await feed.refresh()
        try await feed.setAboard(outing, user: "u2", true)
        try await feed.setAboard(outing, user: "u1", true)
        try await feed.setAboard(outing, user: "u1", true)
        XCTAssertEqual(crew(store, outing), ["u1", "u2"])
        try await feed.setAboard(outing, user: "u1", false)
        XCTAssertEqual(crew(store, outing), ["u2"])
        let (fresh, freshFeed) = try phone(admin, "fresh")
        try await freshFeed.refresh()
        XCTAssertEqual(crew(fresh, outing), ["u2"])
    }

    func testConcurrentCrewEditsBothLand() async throws {
        let (outing, _) = try await upload(0xC3)
        let b = try await member()
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [Interleave.self]
        let a = ServiceClient(baseURL: svc.baseURL, session: URLSession(configuration: config))
        let aUser = try await a.signIn(identityToken: svc.appleToken("a"))
        let (_, feedA) = try phone(a, "a")
        let (storeB, feedB) = try phone(b.client, "b")
        try await feedA.refresh()
        try await feedB.refresh()
        Interleave.beforeCrewPut = { try await feedB.setAboard(outing, user: b.user, true) }
        try await feedA.setAboard(outing, user: aUser, true)
        try await feedB.refresh()
        XCTAssertEqual(crew(storeB, outing), [aUser, b.user].sorted())
    }

    func testUntickAnIdNotInTheTeam() async throws {
        let (outing, _) = try await upload(0xC4)
        let (store, feed) = try feed()
        try await feed.refresh()
        try await feed.setAboard(outing, user: "left-the-team", true)
        XCTAssertEqual(crew(store, outing), ["left-the-team"])
        try await feed.setAboard(outing, user: "left-the-team", false)
        XCTAssertEqual(crew(store, outing), [])
    }

    func testUnreadableCrewIsReplaced() async throws {
        let (outing, _) = try await upload(0xC5)
        let wrong = try sealBlob(Data(#"{"members":["x"]}"#.utf8), keys: testKeys, purpose: .crew(outing: "ffffffffffffffff"))
        _ = try await admin.putCrew(team: team, outing: outing, version: 0, crew: wrong)
        let (store, feed) = try feed()
        try await feed.refresh()
        XCTAssertEqual(crew(store, outing), [])
        XCTAssertEqual(store.listed.first { $0.outing == outing }?.crewVersion, 1)
        try await feed.setAboard(outing, user: "u1", true)
        XCTAssertEqual(crew(store, outing), ["u1"])
    }

    func testOldIndexDecodes() throws {
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let old = #"{"seq":3,"listed":[{"outing":"0000000000000001","tag":"665544332211","blocks":2}],"local":{}}"#
        try Data(old.utf8).write(to: dir.appendingPathComponent("index.json"))
        let store = try OutingStore(directory: dir)
        XCTAssertEqual(store.listed.map(\.outing), ["0000000000000001"])
        XCTAssertEqual(store.listed.first?.crew, [])
        XCTAssertEqual(store.listed.first?.crewVersion, 0)
    }
}
