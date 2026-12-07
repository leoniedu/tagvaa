import Foundation

/// A team's keys and, for admins, the member link made for it.
public struct StoredTeam: Codable, Equatable, Sendable {
    public var keys: TeamKeys
    public var inviteURL: String?

    public init(keys: TeamKeys, inviteURL: String?) {
        self.keys = keys
        self.inviteURL = inviteURL
    }
}

/// Team keys (shared across the person's devices) and the session token (this device only).
public protocol KeyStore: AnyObject {
    func teams() throws -> [StoredTeam]
    func save(_ t: StoredTeam) throws
    func remove(team: String) throws
    func token() -> String?
    func setToken(_ t: String?) throws
}

public final class MemoryKeyStore: KeyStore {
    private var stored: [String: StoredTeam] = [:]
    private var session: String?

    public init() {}

    public func teams() throws -> [StoredTeam] { stored.values.sorted { $0.keys.team < $1.keys.team } }
    public func save(_ t: StoredTeam) throws { stored[t.keys.team] = t }
    public func remove(team: String) throws { stored[team] = nil }
    public func token() -> String? { session }
    public func setToken(_ t: String?) throws { session = t }
}
