import Foundation
import XCTest
@testable import TagvaaCore

/// Forwards requests to the real service; runs `beforeBoatsPut` once before the next boats-record write.
final class Interleave: URLProtocol {
    nonisolated(unsafe) static var beforeBoatsPut: (() async throws -> Void)?
    nonisolated(unsafe) static var beforeCrewPut: (() async throws -> Void)?
    /// When set, every request gets this status and an HTML page instead of reaching the service (a captive portal).
    nonisolated(unsafe) static var portal: Int?

    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}

    override func startLoading() {
        if let status = Self.portal, let url = request.url {
            let response = HTTPURLResponse(url: url, statusCode: status, httpVersion: nil, headerFields: ["Content-Type": "text/html"])!
            client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
            client?.urlProtocol(self, didLoad: Data("<html>Wi-Fi do clube</html>".utf8))
            client?.urlProtocolDidFinishLoading(self)
            return
        }
        var r = request
        if r.httpBody == nil, let stream = r.httpBodyStream {
            var body = Data()
            var buffer = [UInt8](repeating: 0, count: 4096)
            stream.open()
            while true {
                let n = stream.read(&buffer, maxLength: buffer.count)
                if n <= 0 { break }
                body.append(buffer, count: n)
            }
            stream.close()
            r.httpBodyStream = nil
            r.httpBody = body
        }
        var hook: (() async throws -> Void)?
        if r.httpMethod == "PUT", r.url?.path.hasSuffix("/records/boats") == true {
            hook = Self.beforeBoatsPut
            Self.beforeBoatsPut = nil
        }
        if r.httpMethod == "PUT", r.url?.path.hasSuffix("/crew") == true {
            hook = Self.beforeCrewPut
            Self.beforeCrewPut = nil
        }
        Task {
            do {
                try await hook?()
                let (data, response) = try await URLSession.shared.data(for: r)
                client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
                client?.urlProtocol(self, didLoad: data)
                client?.urlProtocolDidFinishLoading(self)
            } catch {
                client?.urlProtocol(self, didFailWithError: error)
            }
        }
    }
}

final class AccountTests: XCTestCase {
    var svc: TestService!
    var suites: [String] = []

    override func setUpWithError() throws { svc = try TestService.start() }

    override func tearDown() {
        svc?.stop()
        for s in suites { UserDefaults().removePersistentDomain(forName: s) }
        Interleave.beforeBoatsPut = nil
        Interleave.portal = nil
    }

    func freshDefaults() -> UserDefaults {
        let name = "tagvaa-test-" + UUID().uuidString
        suites.append(name)
        return UserDefaults(suiteName: name)!
    }

    /// A device: its own client, key store (unless shared, as iCloud Keychain does) and defaults; signed in.
    func device(_ sub: String, keys: KeyStore = MemoryKeyStore(), session: URLSession = .shared) async throws -> Account {
        let account = Account(client: ServiceClient(baseURL: svc.baseURL, session: session), keys: keys, defaults: freshDefaults())
        try await account.signIn(identityToken: svc.appleToken(sub))
        return account
    }

    func ready(_ s: TeamState, file: StaticString = #filePath, line: UInt = #line) throws -> TeamContext {
        guard case .ready(let c) = s else {
            XCTFail("not ready: \(s)", file: file, line: line)
            throw FormatError.malformed
        }
        return c
    }

    func link(_ a: Account, _ c: TeamContext) async throws -> InviteLink {
        let url = try await a.inviteURL(c, renew: false)
        return try XCTUnwrap(InviteLink.parse(url))
    }

    /// An admin's team with an approved member b; (admin's context, b's account).
    func teamWithMember() async throws -> (Account, TeamContext, Account) {
        let a = try await device("a")
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        let b = try await device("b")
        let link = try await link(a, c)
        _ = try await b.join(link, memberName: "Bia")
        try await a.decide(c, user: try await a.members(c).requests[0].user, approve: true)
        return (a, c, b)
    }

    func testCreateTeamIsReady() async throws {
        let keys = MemoryKeyStore()
        let a = try await device("a", keys: keys)
        let before = try await a.refresh()
        XCTAssertEqual(before, .noTeam)
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        XCTAssertEqual(c.name, "Crew")
        XCTAssertTrue(c.isAdmin)
        XCTAssertTrue(c.canClaim)
        XCTAssertEqual(try keys.teams().map(\.keys), [c.keys])
        XCTAssertEqual(c.keys.team, c.team)
        XCTAssertNotNil(keys.token())
        let members = try await a.members(c)
        XCTAssertEqual(members.members.map(\.name), ["Ana"])
        XCTAssertEqual(members.members.map(\.isAdmin), [true])
    }

    func testJoinWaitsThenIsReady() async throws {
        let a = try await device("a")
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        let b = try await device("b")
        let link = try await link(a, c)
        let opened = try await b.openLink(link)
        XCTAssertEqual(opened, .needsName)
        let joined = try await b.join(link, memberName: "Bia")
        XCTAssertEqual(joined, .pending(c.team))
        let requests = try await a.members(c).requests
        XCTAssertEqual(requests.map(\.name), ["Bia"])
        try await a.decide(c, user: requests[0].user, approve: true)
        let bc = try ready(try await b.refresh())
        XCTAssertEqual(bc.team, c.team)
        XCTAssertEqual(bc.name, "Crew")
        XCTAssertFalse(bc.isAdmin)
        XCTAssertFalse(bc.canClaim)
        XCTAssertNil(bc.keys.adminKey)
    }

    func testOldLinkRestoresKeysWithoutTheService() async throws {
        let (a, c, _) = try await teamWithMember()
        let old = try await link(a, c)
        let b2 = try await device("b")
        let lost = try await b2.refresh()
        XCTAssertEqual(lost, .keysMissing)
        let renewed = try await a.inviteURL(c, renew: true)
        XCTAssertNotEqual(InviteLink.parse(renewed)?.code, old.code)
        let restored = try await b2.openLink(old)
        guard case .restored(let state) = restored else { return XCTFail("\(restored)") }
        XCTAssertEqual(try ready(state).team, c.team)
        let again = try await b2.refresh()
        XCTAssertEqual(try ready(again).name, "Crew")
    }

    func testOpeningTheLinkAgainKeepsTheAdminKey() async throws {
        let keys = MemoryKeyStore()
        let a = try await device("a", keys: keys)
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        let link = try await link(a, c)
        let outcome = try await a.openLink(link)
        guard case .restored(let state) = outcome else { return XCTFail("\(outcome)") }
        XCTAssertTrue(try ready(state).canClaim)
        XCTAssertEqual(try keys.teams().first?.keys.adminKey, c.keys.adminKey)
    }

    func testLinkToAnotherTeamIsRefused() async throws {
        let (_, _, b) = try await teamWithMember()
        let other = try await device("c")
        let c2 = try ready(try await other.createTeam(name: "Other", memberName: "Cy"))
        let link = try await link(other, c2)
        let outcome = try await b.openLink(link)
        XCTAssertEqual(outcome, .refused)
    }

    func testSeveralTeamsAsksToPick() async throws {
        let keys = MemoryKeyStore()
        let a = try await device("a", keys: keys)
        let one = try ready(try await a.createTeam(name: "One", memberName: "Ana")).team
        let two = try ready(try await a.createTeam(name: "Two", memberName: "Ana")).team
        let other = try await device("a", keys: keys)
        let state = try await other.refresh()
        XCTAssertEqual(state, .pick([one, two].sorted()))
        other.pick(two)
        let picked = try await other.refresh()
        XCTAssertEqual(try ready(picked).name, "Two")
    }

    func testAdminWithoutAdminKeyCannotClaim() async throws {
        let a = try await device("a")
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        let keys = MemoryKeyStore()
        var dataOnly = c.keys
        dataOnly.adminKey = nil
        try keys.save(StoredTeam(keys: dataOnly, inviteURL: nil))
        let other = try await device("a", keys: keys)
        let oc = try ready(try await other.refresh())
        XCTAssertTrue(oc.isAdmin)
        XCTAssertFalse(oc.canClaim)
    }

    func testStoredInviteNeverMakesALink() async throws {
        let a = try await device("a")
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        let link = try await self.link(a, c)
        let keys = MemoryKeyStore()
        try keys.save(StoredTeam(keys: c.keys, inviteURL: nil))
        let restored = try await device("a", keys: keys)
        XCTAssertNil(try restored.storedInvite(c))
        let b = try await device("b")
        let state = try await b.join(link, memberName: "Bia")
        XCTAssertEqual(state, .pending(c.team))
        let stored = try a.storedInvite(c)
        let current = try await a.inviteURL(c, renew: false)
        XCTAssertEqual(stored, current)
    }

    func testInviteURLIsKeptUntilRenewed() async throws {
        let a = try await device("a")
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        let first = try await a.inviteURL(c, renew: false)
        let second = try await a.inviteURL(c, renew: false)
        XCTAssertEqual(first, second)
        let renewed = try await a.inviteURL(c, renew: true)
        let p1 = try XCTUnwrap(InviteLink.parse(first)), p2 = try XCTUnwrap(InviteLink.parse(renewed))
        XCTAssertNotEqual(p1.code, p2.code)
        XCTAssertEqual(p1.dataKey, c.keys.dataKey)
        XCTAssertEqual(p2.keyGen, c.keys.keyGen)
    }

    func testSetBoatReplacesAndSurvivesAConflict() async throws {
        let keys = MemoryKeyStore()
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [Interleave.self]
        let a = try await device("a", keys: keys, session: URLSession(configuration: config))
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        let empty = try await a.boats(c)
        XCTAssertEqual(empty, [])
        try await a.setBoat(c, BoatEntry(tag: "665544332211", boat: "Honu", boatClass: .OC6))
        try await a.setBoat(c, BoatEntry(tag: "665544332211", boat: "Honu 2", boatClass: .OC2))
        let renamed = try await a.boats(c)
        XCTAssertEqual(renamed, [BoatEntry(tag: "665544332211", boat: "Honu 2", boatClass: .OC2)])

        let other = try await device("a", keys: keys)
        Interleave.beforeBoatsPut = { try await other.setBoat(c, BoatEntry(tag: "aabbccddeeff", boat: "Va'a", boatClass: .V1)) }
        try await a.setBoat(c, BoatEntry(tag: "112233445566", boat: "Lua", boatClass: .OC1))
        XCTAssertNil(Interleave.beforeBoatsPut)
        let boats = try await a.boats(c)
        XCTAssertEqual(boats.map(\.boat), ["Honu 2", "Va'a", "Lua"])
    }

    func testBoatsRecordJSON() throws {
        let json = try JSONEncoder().encode(BoatEntry(tag: "t", boat: "b", boatClass: .V3))
        let keys = try (JSONSerialization.jsonObject(with: json) as! [String: Any]).keys.sorted()
        XCTAssertEqual(keys, ["boat", "class", "tag"])
        let decoded = try JSONDecoder().decode(BoatEntry.self, from: Data(#"{"tag":"t","boat":"b","class":"OC1","x":1}"#.utf8))
        XCTAssertEqual(decoded, BoatEntry(tag: "t", boat: "b", boatClass: .OC1))
    }

    func testDeleteAccountAsLastAdmin() async throws {
        let keys = MemoryKeyStore()
        let a = try await device("a", keys: keys)
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        let b = try await device("b")
        _ = try await b.join(try await link(a, c), memberName: "Bia")
        try await a.decide(c, user: try await a.members(c).requests[0].user, approve: true)
        await XCTAssertThrowsAsync(try await a.deleteAccount(), AccountError.lastAdmin)
        try await a.deleteTeam(c)
        XCTAssertEqual(try keys.teams(), [])
        let after = try await a.refresh()
        XCTAssertEqual(after, .noTeam)
        try await a.deleteAccount()
        let gone = try await a.refresh()
        XCTAssertEqual(gone, .signedOut)
        XCTAssertNil(keys.token())
    }

    func testUserIdFollowsSignIn() async throws {
        let defaults = freshDefaults()
        let account = Account(client: ServiceClient(baseURL: svc.baseURL), keys: MemoryKeyStore(), defaults: defaults)
        XCTAssertNil(account.userId)
        try await account.signIn(identityToken: svc.appleToken("a"))
        let a = try XCTUnwrap(account.userId)
        let c = try ready(try await account.createTeam(name: "Crew", memberName: "Ana"))
        let members = try await account.members(c).members
        XCTAssertEqual(members.map(\.user), [a])
        let relaunched = Account(client: ServiceClient(baseURL: svc.baseURL), keys: MemoryKeyStore(), defaults: defaults)
        XCTAssertEqual(relaunched.userId, a)
        await account.signOut()
        XCTAssertNil(account.userId)
        try await account.signIn(identityToken: svc.appleToken("b"))
        let b = try XCTUnwrap(account.userId)
        XCTAssertNotEqual(a, b)
    }

    func testDeletingTheTeamForgetsNamesAndHealthSaves() async throws {
        let a = try await device("a")
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        a.cacheMemberNames(c.team, ["u1": "Ana"])
        a.markHealthSaved(c.team, outing: "01")
        XCTAssertEqual(a.cachedMemberNames(c.team), ["u1": "Ana"])
        XCTAssertEqual(a.healthSaved(c.team), ["01"])
        try await a.deleteTeam(c)
        XCTAssertEqual(a.cachedMemberNames(c.team), [:])
        XCTAssertEqual(a.healthSaved(c.team), [])
    }

    func testDeletingTheAccountForgetsEveryTeamsNamesAndHealthSaves() async throws {
        let defaults = freshDefaults()
        let a = Account(client: ServiceClient(baseURL: svc.baseURL), keys: MemoryKeyStore(), defaults: defaults)
        try await a.signIn(identityToken: svc.appleToken("a"))
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        a.cacheMemberNames(c.team, ["u1": "Ana"])
        a.cacheMemberNames("an-old-team", ["u2": "Bia"])
        a.markHealthSaved("an-old-team", outing: "02")
        try await a.deleteAccount()
        XCTAssertEqual(a.cachedMemberNames(c.team), [:])
        XCTAssertEqual(a.cachedMemberNames("an-old-team"), [:])
        XCTAssertEqual(a.healthSaved("an-old-team"), [])
        XCTAssertFalse(defaults.dictionaryRepresentation().keys.contains { $0.hasPrefix("memberNames.") || $0.hasPrefix("healthSaved.") })
    }

    func testDeleteAccountClearsUserId() async throws {
        let a = try await device("a")
        XCTAssertNotNil(a.userId)
        try await a.deleteAccount()
        XCTAssertNil(a.userId)
    }

    func testSignOutKeepsTheKeys() async throws {
        let keys = MemoryKeyStore()
        let a = try await device("a", keys: keys)
        _ = try await a.createTeam(name: "Crew", memberName: "Ana")
        await a.signOut()
        let state = try await a.refresh()
        XCTAssertEqual(state, .signedOut)
        XCTAssertNil(keys.token())
        XCTAssertEqual(try keys.teams().count, 1)
    }

    func testRefusedTokenSignsOut() async throws {
        let keys = MemoryKeyStore()
        try keys.setToken("not-a-token")
        let a = Account(client: ServiceClient(baseURL: svc.baseURL), keys: keys, defaults: freshDefaults())
        let state = try await a.refresh()
        XCTAssertEqual(state, .signedOut)
        XCTAssertNil(keys.token())
    }

    func testOfflineRefreshKeepsTheLastReadyTeam() async throws {
        let a = try await device("a")
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        svc.stop()
        let offline = try await a.refresh()
        XCTAssertEqual(offline, .ready(c))
    }

    func testCaptivePortalOrServiceErrorKeepsTheLastReadyTeam() async throws {
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [Interleave.self]
        let a = try await device("a", session: URLSession(configuration: config))
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        for status in [200, 302, 503] {
            Interleave.portal = status
            let state = try await a.refresh()
            XCTAssertEqual(state, .ready(c), "status \(status)")
        }
    }

    func testOfflineWithoutAReadyTeamThrows() async throws {
        let a = try await device("a")
        svc.stop()
        do {
            _ = try await a.refresh()
            XCTFail("no error")
        } catch is URLError {}
    }

    func testOfflineAfterDeletingTheTeamThrows() async throws {
        let a = try await device("a")
        let c = try ready(try await a.createTeam(name: "Crew", memberName: "Ana"))
        try await a.deleteTeam(c)
        svc.stop()
        do {
            _ = try await a.refresh()
            XCTFail("no error")
        } catch is URLError {}
    }

    func testNamesAreCapped() async throws {
        let a = try await device("a")
        await XCTAssertThrowsAsync(try await a.createTeam(name: String(repeating: "x", count: 61), memberName: "Ana"),
                                   AccountError.nameTooLong)
        await XCTAssertThrowsAsync(try await a.createTeam(name: "Crew", memberName: String(repeating: "x", count: 61)),
                                   AccountError.nameTooLong)
        let c = try ready(try await a.createTeam(name: String(repeating: "🛶", count: 60), memberName: "Ana"))
        XCTAssertEqual(c.name.count, 60)
    }
}
