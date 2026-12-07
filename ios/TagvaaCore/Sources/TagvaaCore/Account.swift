import Foundation

public struct TeamContext: Equatable, Sendable {
    public var team: String
    public var name: String
    public var isAdmin: Bool
    public var keys: TeamKeys
    /// An admin whose Keychain holds the admin key.
    public var canClaim: Bool

    public init(team: String, name: String, isAdmin: Bool, keys: TeamKeys, canClaim: Bool) {
        self.team = team
        self.name = name
        self.isAdmin = isAdmin
        self.keys = keys
        self.canClaim = canClaim
    }
}

public enum TeamState: Equatable, Sendable {
    case signedOut, noTeam, pending(String), pick([String]), keysMissing, ready(TeamContext)
}

public enum LinkOutcome: Equatable, Sendable { case restored(TeamState), refused, needsName }

public enum AccountError: Error, Equatable { case lastAdmin, nameTooLong }

/// Sign-in and the one team this version handles (spec "Keys and sign-in", "Team").
public final class Account {
    public static let nameMax = 60
    static let currentKey = "currentTeam"
    /// The current team's last service entry (its name is sealed), for opening offline.
    static let entryKey = "currentTeamEntry"
    static let userKey = "userId"

    public let client: ServiceClient
    private let keys: KeyStore
    private let defaults: UserDefaults

    public init(client: ServiceClient, keys: KeyStore, defaults: UserDefaults) {
        self.client = client
        self.keys = keys
        self.defaults = defaults
        client.token = keys.token()
    }

    private var current: String? {
        get { defaults.string(forKey: Self.currentKey) }
        set {
            defaults.set(newValue, forKey: Self.currentKey)
            if newValue == nil { defaults.removeObject(forKey: Self.entryKey) }
        }
    }

    private func ready(_ t: TeamEntry, _ k: TeamKeys) -> TeamState {
        defaults.set(try? JSONEncoder().encode(t), forKey: Self.entryKey)
        return .ready(context(t, k))
    }

    /// Offline: the team this device was last ready in, if its keys are still here.
    private func lastReady() throws -> TeamState? {
        guard let cur = current, let data = defaults.data(forKey: Self.entryKey),
              let t = try? JSONDecoder().decode(TeamEntry.self, from: data), t.team == cur,
              let k = try stored(cur)?.keys else { return nil }
        return .ready(context(t, k))
    }

    private func stored(_ team: String) throws -> StoredTeam? { try keys.teams().first { $0.keys.team == team } }

    private func text(_ blob: Data, _ keys: TeamKeys, _ purpose: Purpose) -> String {
        (try? openBlob(blob, dataKeys: keys.dataKeys, purpose: purpose)).flatMap { String(data: $0, encoding: .utf8) } ?? "?"
    }

    private func seal(_ s: String, _ keys: TeamKeys, _ purpose: Purpose) throws -> Data {
        try sealBlob(Data(s.utf8), keys: keys, purpose: purpose)
    }

    private func context(_ t: TeamEntry, _ k: TeamKeys) -> TeamContext {
        TeamContext(team: t.team, name: text(t.name, k, .teamName), isAdmin: t.role == "admin", keys: k,
                    canClaim: t.role == "admin" && k.adminKey != nil)
    }

    static let namesPrefix = "memberNames."
    static let healthPrefix = "healthSaved."

    /// The team's member names (user id to name) as last read, for reading crews offline.
    public func cachedMemberNames(_ team: String) -> [String: String] {
        defaults.dictionary(forKey: Self.namesPrefix + team) as? [String: String] ?? [:]
    }

    public func cacheMemberNames(_ team: String, _ names: [String: String]) { defaults.set(names, forKey: Self.namesPrefix + team) }

    /// The team's outings this phone saved to Apple Health.
    public func healthSaved(_ team: String) -> Set<String> { Set(defaults.stringArray(forKey: Self.healthPrefix + team) ?? []) }

    public func markHealthSaved(_ team: String, outing: String) {
        defaults.set(healthSaved(team).union([outing]).sorted(), forKey: Self.healthPrefix + team)
    }

    private func forgetCaches(team: String?) {
        let keys = defaults.dictionaryRepresentation().keys
        for key in keys where key.hasPrefix(Self.namesPrefix) || key.hasPrefix(Self.healthPrefix) {
            if team == nil || key == Self.namesPrefix + team! || key == Self.healthPrefix + team! { defaults.removeObject(forKey: key) }
        }
    }

    /// The signed-in user's id on the service, kept from sign-in until sign-out or account deletion.
    public var userId: String? { defaults.string(forKey: Self.userKey) }

    public func signIn(identityToken: String) async throws {
        let user = try await client.signIn(identityToken: identityToken)
        try keys.setToken(client.token)
        defaults.set(user, forKey: Self.userKey)
    }

    /// The service's teams, or signed out when the service refuses the token.
    private func serviceTeams() async throws -> [TeamEntry]? {
        guard client.token != nil else { return nil }
        do {
            return try await client.teams()
        } catch let e as ServiceError where e.status == 401 {
            client.token = nil
            try keys.setToken(nil)
            return nil
        }
    }

    /// The account's team state; offline or when the service cannot be read (a captive portal, an outage), the team this device was last ready in.
    public func refresh() async throws -> TeamState {
        let teams: [TeamEntry]
        do {
            guard let t = try await serviceTeams() else { return .signedOut }
            teams = t
        } catch {
            guard let last = try lastReady() else { throw error }
            return last
        }
        let stored = Dictionary(try keys.teams().map { ($0.keys.team, $0.keys) }, uniquingKeysWith: { a, _ in a })
        if let cur = current {
            if let t = teams.first(where: { $0.team == cur }) {
                if t.pending { return .pending(cur) }
                if let k = stored[cur] { return ready(t, k) }
                return .keysMissing
            }
            current = nil
        }
        let approved = teams.filter { !$0.pending }
        let withKeys = approved.filter { stored[$0.team] != nil }
        if withKeys.count == 1 {
            current = withKeys[0].team
            return ready(withKeys[0], stored[withKeys[0].team]!)
        }
        if withKeys.count > 1 { return .pick(withKeys.map(\.team).sorted()) }
        if !approved.isEmpty { return .keysMissing }
        if let p = teams.first(where: { $0.pending && stored[$0.team] != nil }) {
            current = p.team
            return .pending(p.team)
        }
        return .noTeam
    }

    public func pick(_ team: String) { current = team }

    public func createTeam(name: String, memberName: String) async throws -> TeamState {
        guard name.count <= Self.nameMax, memberName.count <= Self.nameMax else { throw AccountError.nameTooLong }
        var k = TeamKeys.random()
        let team = try await client.createTeam(name: seal(name, k, .teamName), memberName: seal(memberName, k, .memberName))
        k.team = team
        try keys.save(StoredTeam(keys: k, inviteURL: nil))
        current = team
        return try await refresh()
    }

    /// A member link: restores keys for a team the account is already in, refuses another team, else asks a name.
    public func openLink(_ link: InviteLink) async throws -> LinkOutcome {
        let approved = try await client.teams().filter { !$0.pending }
        let linkKeys = [link.keyGen: link.dataKey]
        guard let t = approved.first(where: { (try? openBlob($0.name, dataKeys: linkKeys, purpose: .teamName)) != nil }) else {
            return approved.isEmpty ? .needsName : .refused
        }
        let old = try stored(t.team)
        let adminKey = old?.keys.keyGen == link.keyGen ? old?.keys.adminKey : nil
        try keys.save(StoredTeam(keys: TeamKeys(team: t.team, keyGen: link.keyGen, dataKey: link.dataKey, adminKey: adminKey),
                                 inviteURL: old?.inviteURL))
        current = t.team
        return .restored(try await refresh())
    }

    public func join(_ link: InviteLink, memberName: String) async throws -> TeamState {
        guard memberName.count <= Self.nameMax else { throw AccountError.nameTooLong }
        var k = TeamKeys(team: "", keyGen: link.keyGen, dataKey: link.dataKey, adminKey: nil)
        let r = try await client.join(code: link.code, memberName: seal(memberName, k, .memberName))
        k.team = r.team
        let old = try stored(r.team)
        if old?.keys.keyGen == k.keyGen { k.adminKey = old?.keys.adminKey }
        try keys.save(StoredTeam(keys: k, inviteURL: old?.inviteURL))
        current = r.team
        return try await refresh()
    }

    public func members(_ c: TeamContext) async throws
        -> (members: [(user: String, name: String, isAdmin: Bool)], requests: [(user: String, name: String)]) {
        let r = try await client.members(team: c.team)
        return (r.members.map { ($0.user, text($0.name, c.keys, .memberName), $0.role == "admin") },
                r.requests.map { ($0.user, text($0.name, c.keys, .memberName)) })
    }

    public func decide(_ c: TeamContext, user: String, approve: Bool) async throws {
        try await client.decide(team: c.team, user: user, approve: approve)
    }

    /// The team's member link with its key fragment: the stored one, or a new one (cancelling the old) when asked or lost.
    /// The member link this device keeps for the team, if any; never makes one (making one cancels the old link).
    public func storedInvite(_ c: TeamContext) throws -> URL? { try stored(c.team)?.inviteURL.flatMap { URL(string: $0) } }

    public func inviteURL(_ c: TeamContext, renew: Bool) async throws -> URL {
        let old = try stored(c.team)
        if !renew, let s = old?.inviteURL, let url = URL(string: s) { return url }
        let base = try await client.makeInvite(team: c.team)
        guard let url = InviteLink.url(base, keyGen: c.keys.keyGen, dataKey: c.keys.dataKey) else { throw FormatError.malformed }
        try keys.save(StoredTeam(keys: old?.keys ?? c.keys, inviteURL: url.absoluteString))
        return url
    }

    public func boats(_ c: TeamContext) async throws -> [BoatEntry] {
        try readBoats(c, try await client.record(team: c.team, kind: .boats).body)
    }

    private func readBoats(_ c: TeamContext, _ body: Data?) throws -> [BoatEntry] {
        guard let body else { return [] }
        return try JSONDecoder().decode(BoatsRecord.self, from: openBlob(body, dataKeys: c.keys.dataKeys, purpose: .boats)).tags
    }

    /// Replaces the boat entry for the same Tag, or adds it; re-reads and retries on a conflicting write, three tries.
    public func setBoat(_ c: TeamContext, _ e: BoatEntry) async throws {
        for attempt in 1...3 {
            let (version, body) = try await client.record(team: c.team, kind: .boats)
            var tags = try readBoats(c, body)
            if let i = tags.firstIndex(where: { $0.tag == e.tag }) { tags[i] = e } else { tags.append(e) }
            let sealed = try sealBlob(JSONEncoder().encode(BoatsRecord(tags: tags)), keys: c.keys, purpose: .boats)
            do {
                _ = try await client.putRecord(team: c.team, kind: .boats, version: version, body: sealed)
                return
            } catch let err as ServiceError where err == ServiceError(status: 409, code: "conflict") && attempt < 3 {
                continue
            }
        }
    }

    public func deleteTeam(_ c: TeamContext) async throws {
        try await client.deleteTeam(c.team)
        try keys.remove(team: c.team)
        forgetCaches(team: c.team)
        if current == c.team { current = nil }
    }

    public func deleteAccount() async throws {
        do {
            try await client.deleteAccount()
        } catch let e as ServiceError where e == ServiceError(status: 409, code: "last_admin") {
            throw AccountError.lastAdmin
        }
        for t in try keys.teams() { try keys.remove(team: t.keys.team) }
        try keys.setToken(nil)
        current = nil
        defaults.removeObject(forKey: Self.userKey)
        forgetCaches(team: nil)
    }

    /// Signs out on the service when it can; the keys stay.
    public func signOut() async {
        try? await client.signOut()
        client.token = nil
        try? keys.setToken(nil)
        defaults.removeObject(forKey: Self.userKey)
    }
}
