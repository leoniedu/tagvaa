import Foundation
import XCTest
@testable import TagvaaCore

final class ServiceClientTests: XCTestCase {
    var svc: TestService!

    override func setUpWithError() throws { svc = try TestService.start() }

    override func tearDown() {
        svc?.stop()
        svc = nil
    }

    func team(_ admin: ServiceClient) async throws -> String {
        try await admin.createTeam(name: Data("n".utf8), memberName: Data("m".utf8))
    }

    /// b joins a's team through a member link and a approves; b's user id.
    func approvedMember(_ admin: ServiceClient, _ team: String, _ sub: String) async throws -> (ServiceClient, String) {
        let b = try await svc.signedIn(sub)
        let url = try await admin.makeInvite(team: team)
        _ = try await b.join(code: URL(string: url)!.lastPathComponent, memberName: Data("b".utf8))
        let user = try await admin.members(team: team).requests[0].user
        try await admin.decide(team: team, user: user, approve: true)
        return (b, user)
    }

    func testSignInCreateAndList() async throws {
        let admin = try await svc.signedIn("a")
        let team = try await team(admin)
        XCTAssertEqual(team.count, 22)
        let teams = try await admin.teams()
        XCTAssertEqual(teams, [TeamEntry(team: team, role: "admin", name: Data("n".utf8), pending: false)])
    }

    func testInviteJoinApprove() async throws {
        let admin = try await svc.signedIn("a")
        let team = try await team(admin)
        let url = try await admin.makeInvite(team: team)
        XCTAssertTrue(url.hasPrefix(svc.baseURL.absoluteString + "/j/"))
        let b = try await svc.signedIn("b")
        let joined = try await b.join(code: URL(string: url)!.lastPathComponent, memberName: Data("b".utf8))
        XCTAssertEqual(joined.team, team)
        XCTAssertTrue(joined.pending)
        let pendingTeams = try await b.teams()
        XCTAssertEqual(pendingTeams.map(\.pending), [true])
        let requests = try await admin.members(team: team).requests
        XCTAssertEqual(requests.count, 1)
        XCTAssertEqual(requests[0].name, Data("b".utf8))
        XCTAssertEqual(requests[0].role, "member")
        try await admin.decide(team: team, user: requests[0].user, approve: true)
        let teams = try await b.teams()
        XCTAssertEqual(teams.map(\.pending), [false])
        let members = try await admin.members(team: team)
        XCTAssertEqual(members.members.map(\.role), ["admin", "member"])
        XCTAssertEqual(members.requests, [])
    }

    func testRecordVersions() async throws {
        let admin = try await svc.signedIn("a")
        let team = try await team(admin)
        let empty = try await admin.record(team: team, kind: .boats)
        XCTAssertEqual(empty.version, 0)
        XCTAssertNil(empty.body)
        let v = try await admin.putRecord(team: team, kind: .boats, version: 0, body: Data("x".utf8))
        XCTAssertEqual(v, 1)
        await XCTAssertThrowsAsync(try await admin.putRecord(team: team, kind: .boats, version: 0, body: Data("y".utf8)),
                                   ServiceError(status: 409, code: "conflict"))
        let got = try await admin.record(team: team, kind: .boats)
        XCTAssertEqual(got.version, 1)
        XCTAssertEqual(got.body, Data("x".utf8))
    }

    func testTagsUploadSummaryListDownload() async throws {
        let admin = try await svc.signedIn("a")
        let team = try await team(admin)
        try await admin.registerTag(team: team, tag: "665544332211", keyGen: 1)
        let tags = try await admin.tags(team: team)
        XCTAssertEqual(tags, [TagEntry(tag: "665544332211", keyGen: 1, lastSeen: nil)])
        let body = testOutingBody(outingId: 0xA1, start: 1765000000, seconds: 60)
        let outing = outingHex(0xA1)
        let up = try await admin.upload(team: team, outing: outing, tag: "665544332211", body: body)
        XCTAssertEqual(up, UploadResult(blocks: body.count / 512, deleted: false))
        let again = try await admin.upload(team: team, outing: outing, tag: "665544332211", body: body.prefix(512))
        XCTAssertEqual(again, UploadResult(blocks: body.count / 512, deleted: false))
        try await admin.putSummary(team: team, outing: outing, summary: Data("s".utf8))
        let page = try await admin.outings(team: team, since: 0)
        XCTAssertEqual(page.outings.count, 1)
        XCTAssertEqual(page.outings[0].outing, outing)
        XCTAssertEqual(page.outings[0].tag, "665544332211")
        XCTAssertEqual(page.outings[0].blocks, body.count / 512)
        XCTAssertEqual(page.outings[0].summary, Data("s".utf8))
        XCTAssertGreaterThan(page.seq, 0)
        XCTAssertFalse(page.more)
        XCTAssertEqual(page.deleted, [])
        let downloaded = try await admin.download(team: team, outing: outing)
        XCTAssertEqual(downloaded, body)
        let later = try await admin.outings(team: team, since: page.seq)
        XCTAssertEqual(later.outings, [])
    }

    func testDeletedOutingIsListedAndUploadSaysSo() async throws {
        let admin = try await svc.signedIn("a")
        let team = try await team(admin)
        try await admin.registerTag(team: team, tag: "665544332211", keyGen: 1)
        let body = testOutingBody(outingId: 0xA2, start: 1765000000, seconds: 30)
        let outing = outingHex(0xA2)
        _ = try await admin.upload(team: team, outing: outing, tag: "665544332211", body: body)
        let status = try await svc.raw("DELETE", "/v1/teams/\(team)/outings/\(outing)", token: admin.token)
        XCTAssertEqual(status, 200)
        let page = try await admin.outings(team: team, since: 0)
        XCTAssertEqual(page.outings, [])
        XCTAssertEqual(page.deleted, [outing])
        let up = try await admin.upload(team: team, outing: outing, tag: "665544332211", body: body)
        XCTAssertEqual(up, UploadResult(blocks: 0, deleted: true))
    }

    func testErrorsCarryTheCode() async throws {
        let b = try await svc.signedIn("b")
        await XCTAssertThrowsAsync(try await b.join(code: String(repeating: "A", count: 22), memberName: Data("b".utf8)),
                                   ServiceError(status: 404, code: "not_found"))
        let anonymous = ServiceClient(baseURL: svc.baseURL)
        await XCTAssertThrowsAsync(try await anonymous.teams(), ServiceError(status: 401, code: "unauthorized"))
    }

    func testSignOutForgetsTheToken() async throws {
        let a = try await svc.signedIn("a")
        let token = a.token
        try await a.signOut()
        XCTAssertNil(a.token)
        let status = try await svc.raw("GET", "/v1/teams", token: token)
        XCTAssertEqual(status, 401)
    }

    func testLastAdminCannotLeave() async throws {
        let admin = try await svc.signedIn("a")
        let team = try await team(admin)
        _ = try await approvedMember(admin, team, "b")
        await XCTAssertThrowsAsync(try await admin.deleteAccount(), ServiceError(status: 409, code: "last_admin"))
        try await admin.deleteTeam(team)
        try await admin.deleteAccount()
        XCTAssertNil(admin.token)
    }
}
