import Foundation
import XCTest
@testable import TagvaaCore

final class SyncTests: XCTestCase {
    let tagId = "665544332211"
    var svc: TestService!
    var sim: TagSim!
    var dirs: [URL] = []
    var suites: [String] = []

    override func setUpWithError() throws {
        svc = try TestService.start()
        sim = try TagSim()
    }

    override func tearDown() {
        svc?.stop()
        sim = nil
        for d in dirs { try? FileManager.default.removeItem(at: d) }
        for s in suites { UserDefaults().removePersistentDomain(forName: s) }
    }

    struct Phone {
        var account: Account
        var context: TeamContext
        var store: OutingStore
        var feed: OutingsFeed
        var syncer: Syncer
        var client: ServiceClient { account.client }
    }

    func account(_ sub: String) async throws -> Account {
        let suite = "tagvaa-test-" + UUID().uuidString
        suites.append(suite)
        let a = Account(client: ServiceClient(baseURL: svc.baseURL), keys: MemoryKeyStore(), defaults: UserDefaults(suiteName: suite)!)
        try await a.signIn(identityToken: svc.appleToken(sub))
        return a
    }

    func phone(_ account: Account, _ state: TeamState) throws -> Phone {
        guard case .ready(let c) = state else { throw FormatError.malformed }
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        dirs.append(dir)
        let store = try OutingStore(directory: dir)
        let feed = OutingsFeed(client: account.client, store: store, team: c.team, keys: c.keys)
        return Phone(account: account, context: c, store: store, feed: feed,
                     syncer: Syncer(client: account.client, store: store, feed: feed, context: c))
    }

    func admin() async throws -> Phone {
        let a = try await account("a")
        return try phone(a, try await a.createTeam(name: "Crew", memberName: "Ana"))
    }

    /// b joins the admin's team and is approved.
    func member(of admin: Phone) async throws -> Phone {
        let b = try await account("b")
        let url = try await admin.account.inviteURL(admin.context, renew: false)
        _ = try await b.join(XCTUnwrap(InviteLink.parse(url)), memberName: "Bia")
        let requests = try await admin.account.members(admin.context).requests
        try await admin.account.decide(admin.context, user: requests[0].user, approve: true)
        return try phone(b, try await b.refresh())
    }

    /// A new connection to the simulated Tag.
    func connect() -> TagSession {
        sim.reconnect()
        return TagSession(sim)
    }

    func claim(_ p: Phone) async throws {
        _ = try await claimTag(connect(), account: p.account, client: p.client, context: p.context, boat: "Honu", boatClass: .OC6)
    }

    func visit(_ p: Phone) async throws -> VisitOutcome {
        try await p.syncer.visit(connect(), teamTags: [tagId])
    }

    func tagList(_ p: Phone) async throws -> [ListEntry] {
        let s = connect()
        _ = try await s.hello()
        try await s.auth(role: .data, key: derive(p.context.keys.dataKey, Info.auth))
        return try await s.list()
    }

    func counts(_ o: VisitOutcome) -> [Int] {
        guard case .synced(_, let pulled, let confirmed) = o else { return [] }
        return [pulled, confirmed]
    }

    func testClaimRegistersAndNamesTheTag() async throws {
        let a = try await admin()
        let h = try await claimTag(connect(), account: a.account, client: a.client, context: a.context, boat: "Honu", boatClass: .OC6)
        XCTAssertTrue(h.claimed)
        XCTAssertEqual(h.tagId, tagId)
        XCTAssertEqual(h.keyGen, 1)
        let tags = try await a.client.tags(team: a.context.team)
        XCTAssertEqual(tags.map(\.tag), [tagId])
        XCTAssertEqual(tags.map(\.keyGen), [1])
        let boats = try await a.account.boats(a.context)
        XCTAssertEqual(boats, [BoatEntry(tag: tagId, boat: "Honu", boatClass: .OC6)])
        let s = connect()
        let after = try await s.hello()
        XCTAssertTrue(after.claimed)
        try await s.auth(role: .data, key: derive(a.context.keys.dataKey, Info.auth))
    }

    func testClaimRefusesAnotherTeamsTag() async throws {
        let a = try await admin()
        try await claim(a)
        let c = try await account("c")
        let o = try phone(c, try await c.createTeam(name: "Outra", memberName: "Caio"))
        await XCTAssertThrowsAsync(try await claimTag(connect(), account: o.account, client: o.client, context: o.context,
                                                      boat: "Lua", boatClass: .OC1), ClaimError.alreadyClaimed)
        let theirs = try await o.account.boats(o.context)
        XCTAssertEqual(theirs, [])
    }

    func testClaimingAgainByTheSameTeamSucceeds() async throws {
        let a = try await admin()
        try await claim(a)
        let h = try await claimTag(connect(), account: a.account, client: a.client, context: a.context,
                                   boat: "Honu 2", boatClass: .OC2)
        XCTAssertTrue(h.claimed)
        XCTAssertEqual(h.tagId, tagId)
        let boats = try await a.account.boats(a.context)
        XCTAssertEqual(boats, [BoatEntry(tag: tagId, boat: "Honu 2", boatClass: .OC2)])
        let tags = try await a.client.tags(team: a.context.team)
        XCTAssertEqual(tags.map(\.tag), [tagId])
    }

    func testClaimNeedsTheAdminKey() async throws {
        var a = try await admin()
        a.context.keys.adminKey = nil
        await XCTAssertThrowsAsync(try await claimTag(connect(), account: a.account, client: a.client, context: a.context,
                                                      boat: "Honu", boatClass: .OC6), ClaimError.noAdminKey)
        XCTAssertEqual(sim.wroteOps, [])
    }

    func testVisitPullsUploadsThenConfirms() async throws {
        let a = try await admin()
        try await claim(a)
        sim.send("R 300")
        sim.send("R 120")
        let first = try await visit(a)
        XCTAssertEqual(counts(first), [2, 0])
        XCTAssertEqual(a.store.outings(in: .pulled).count, 2)
        let listed = try await tagList(a)
        XCTAssertEqual(listed.map(\.confirmed), [false, false])
        let uploaded = await a.syncer.uploadPending()
        XCTAssertEqual(uploaded, 2)
        XCTAssertEqual(a.store.outings(in: .uploaded).count, 2)
        XCTAssertTrue(a.syncer.hasUnconfirmed(tag: tagId))
        XCTAssertFalse(a.syncer.hasUnconfirmed(tag: "aabbccddeeff"))
        try await a.feed.refresh()
        XCTAssertEqual(a.store.listed.compactMap(\.summary?.paddling).sorted(), [120, 300])
        let second = try await visit(a)
        XCTAssertEqual(counts(second), [0, 2])
        let after = try await tagList(a)
        XCTAssertEqual(after.map(\.confirmed), [true, true])
        XCTAssertEqual(a.store.outings(in: .confirmed).count, 2)
        XCTAssertFalse(a.syncer.hasUnconfirmed(tag: tagId))
    }

    func testUploadedButConfirmedElsewhereIsDone() async throws {
        let a = try await admin()
        try await claim(a)
        sim.send("R 60")
        _ = try await visit(a)
        _ = await a.syncer.uploadPending()
        XCTAssertTrue(a.syncer.hasUnconfirmed(tag: tagId))
        let b = try await member(of: a)
        try await b.feed.refresh()
        let byB = try await b.syncer.visit(connect(), teamTags: [tagId])
        XCTAssertEqual(counts(byB), [0, 1])
        let again = try await visit(a)
        XCTAssertEqual(counts(again), [0, 0])
        XCTAssertFalse(a.syncer.hasUnconfirmed(tag: tagId))
        XCTAssertEqual(a.store.outings(in: .confirmed).count, 1)
    }

    func testUploadedButOverwrittenIsDone() async throws {
        let a = try await admin()
        try await claim(a)
        sim.send("R 60")
        _ = try await visit(a)
        _ = await a.syncer.uploadPending()
        sim.send("R 20000")
        let again = try await visit(a)
        XCTAssertEqual(counts(again), [1, 0])
        XCTAssertFalse(a.syncer.hasUnconfirmed(tag: tagId))
    }

    func testVisitReportsWhatItWillPull() async throws {
        let a = try await admin()
        try await claim(a)
        sim.send("R 60")
        sim.send("R 30")
        var reported: [(String, Int)] = []
        let outcome = try await a.syncer.visit(connect(), teamTags: [tagId]) { reported.append(($0, $1)) }
        XCTAssertEqual(counts(outcome), [2, 0])
        XCTAssertEqual(reported.map(\.0), [tagId])
        XCTAssertEqual(reported.map(\.1), [2])
    }

    func testOutingOnTheServiceIsConfirmedWithoutReading() async throws {
        let a = try await admin()
        try await claim(a)
        sim.send("R 60")
        _ = try await visit(a)
        _ = await a.syncer.uploadPending()
        let b = try await member(of: a)
        try await b.feed.refresh()
        let s = connect()
        let outcome = try await b.syncer.visit(s, teamTags: [tagId])
        XCTAssertEqual(counts(outcome), [0, 1])
        XCTAssertEqual(s.reads, 0)
        let after = try await tagList(a)
        XCTAssertEqual(after.map(\.confirmed), [true])
    }

    func testSummaryOnlyFromTheUploadTheServiceKept() async throws {
        let a = try await admin()
        try await claim(a)
        sim.send("R 300")
        _ = try await visit(a)
        _ = await a.syncer.uploadPending()
        let (outing, tag) = try XCTUnwrap(a.store.outings(in: .uploaded).first)
        let before = try await a.client.outings(team: a.context.team, since: 0).outings[0].summary
        XCTAssertNotNil(before)

        let b = try await member(of: a)
        let full = try XCTUnwrap(a.store.blocks(outing))
        try b.store.saveBlocks(outing, tag: tag, body: full.dropLast(512))
        try b.store.setState(outing, tag: tag, .pulled)
        let uploaded = await b.syncer.uploadPending()
        XCTAssertEqual(uploaded, 1)
        XCTAssertEqual(b.store.state(outing), .uploaded)
        let page = try await a.client.outings(team: a.context.team, since: 0)
        XCTAssertEqual(page.outings[0].summary, before)
        XCTAssertEqual(page.outings[0].blocks, full.count / 512)
    }

    func testInterruptedVisitConfirmsNothing() async throws {
        let a = try await admin()
        try await claim(a)
        sim.send("R 300")
        let s = connect()
        sim.tamper = { [unowned sim] p in
            if case .frame = p {
                sim!.close()
                return nil
            }
            return p
        }
        await XCTAssertThrowsAsync(try await a.syncer.visit(s, teamTags: [tagId]), TagError.closed)
        XCTAssertEqual(a.store.outings(in: .pulled).count, 0)
        let listed = try await tagList(a)
        XCTAssertEqual(listed.map(\.confirmed), [false])
        let next = try await visit(a)
        XCTAssertEqual(counts(next), [1, 0])
    }

    func testKeysDoNotMatch() async throws {
        var a = try await admin()
        try await claim(a)
        sim.send("R 60")
        a.context.keys.keyGen = 2
        let syncer = Syncer(client: a.client, store: a.store, feed: a.feed, context: a.context)
        sim.reconnect()
        let outcome = try await syncer.visit(TagSession(sim), teamTags: [tagId])
        guard case .keysDoNotMatch(let h) = outcome else { return XCTFail("\(outcome)") }
        XCTAssertEqual(h.keyGen, 1)
        XCTAssertFalse(sim.wroteOps.contains(.auth))
        XCTAssertEqual(a.store.outings(in: .pulled).count, 0)
    }

    func testOfflineUploadStaysPending() async throws {
        let a = try await admin()
        try await claim(a)
        sim.send("R 60")
        _ = try await visit(a)
        svc.stop()
        let uploaded = await a.syncer.uploadPending()
        XCTAssertEqual(uploaded, 0)
        XCTAssertEqual(a.store.outings(in: .pulled).count, 1)
        let next = try await visit(a)
        XCTAssertEqual(counts(next), [0, 0])
        let listed = try await tagList(a)
        XCTAssertEqual(listed.map(\.confirmed), [false])
    }

    func testForeignAndUnclaimed() async throws {
        let a = try await admin()
        let blank = try await visit(a)
        guard case .unclaimed(let h) = blank else { return XCTFail("\(blank)") }
        XCTAssertEqual(h.tagId, tagId)
        try await claim(a)
        let foreign = try await a.syncer.visit(connect(), teamTags: [])
        guard case .foreign = foreign else { return XCTFail("\(foreign)") }
        XCTAssertFalse(sim.wroteOps.contains(.auth))
    }
}
