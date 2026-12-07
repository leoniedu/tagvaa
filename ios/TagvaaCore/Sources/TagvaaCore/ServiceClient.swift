import Foundation

// The team service's API (service/src/worker.js). Blob fields travel as base64 and decode to Data.

public struct ServiceError: Error, Equatable {
    public var status: Int
    public var code: String

    public init(status: Int, code: String) {
        self.status = status
        self.code = code
    }
}

public struct TeamEntry: Codable, Equatable, Sendable {
    public var team: String
    public var role: String
    public var name: Data
    public var pending: Bool

    public init(team: String, role: String, name: Data, pending: Bool) {
        self.team = team
        self.role = role
        self.name = name
        self.pending = pending
    }
}

public struct Member: Decodable, Equatable, Sendable {
    public var user: String
    public var role: String
    public var name: Data
    public var joinedAt: Int
}

public struct JoinRequest: Decodable, Equatable, Sendable {
    public var user: String
    public var role: String
    public var name: Data
    public var at: Int
}

public struct TagEntry: Decodable, Equatable, Sendable {
    public var tag: String
    public var keyGen: UInt32
    public var lastSeen: Int?

    public init(tag: String, keyGen: UInt32, lastSeen: Int?) {
        self.tag = tag
        self.keyGen = keyGen
        self.lastSeen = lastSeen
    }
}

public struct OutingEntry: Decodable, Equatable, Sendable {
    public var outing: String
    public var tag: String
    public var blocks: Int
    public var bytes: Int
    public var uploadedAt: Int
    public var uploadedBy: String
    public var summary: Data?
    public var crew: Data?
    public var crewVersion: Int

    public init(outing: String, tag: String, blocks: Int, bytes: Int, uploadedAt: Int, uploadedBy: String, summary: Data?,
                crew: Data? = nil, crewVersion: Int = 0) {
        self.outing = outing
        self.tag = tag
        self.blocks = blocks
        self.bytes = bytes
        self.uploadedAt = uploadedAt
        self.uploadedBy = uploadedBy
        self.summary = summary
        self.crew = crew
        self.crewVersion = crewVersion
    }

    enum CodingKeys: String, CodingKey { case outing, tag, blocks, bytes, uploadedAt, uploadedBy, summary, crew, crewVersion }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        outing = try c.decode(String.self, forKey: .outing)
        tag = try c.decode(String.self, forKey: .tag)
        blocks = try c.decode(Int.self, forKey: .blocks)
        bytes = try c.decode(Int.self, forKey: .bytes)
        uploadedAt = try c.decode(Int.self, forKey: .uploadedAt)
        uploadedBy = try c.decode(String.self, forKey: .uploadedBy)
        summary = try c.decodeIfPresent(Data.self, forKey: .summary)
        crew = try c.decodeIfPresent(Data.self, forKey: .crew)
        crewVersion = try c.decodeIfPresent(Int.self, forKey: .crewVersion) ?? 0
    }
}

public struct OutingPage: Decodable, Sendable {
    public var seq: Int
    public var more: Bool
    public var outings: [OutingEntry]
    public var deleted: [String]
}

public struct UploadResult: Equatable, Sendable {
    public var blocks: Int
    public var deleted: Bool

    public init(blocks: Int, deleted: Bool) {
        self.blocks = blocks
        self.deleted = deleted
    }
}

public enum RecordKind: String, Sendable { case boats, keys }

public final class ServiceClient {
    public static let policyVersion = "1"

    public let baseURL: URL
    private let session: URLSession
    public var token: String?

    public init(baseURL: URL, session: URLSession = .shared) {
        self.baseURL = baseURL
        self.session = session
    }

    private struct Empty: Decodable {}
    private struct ErrorBody: Decodable { var error: String? }

    private func send(_ method: String, _ path: String, query: [URLQueryItem] = [], json: [String: Any]? = nil,
                      raw: Data? = nil) async throws -> Data {
        var components = URLComponents(url: baseURL.appendingPathComponent(path), resolvingAgainstBaseURL: false)!
        if !query.isEmpty { components.queryItems = query }
        var r = URLRequest(url: components.url!)
        r.httpMethod = method
        if let token { r.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization") }
        if let json {
            r.setValue("application/json", forHTTPHeaderField: "Content-Type")
            r.httpBody = try JSONSerialization.data(withJSONObject: json)
        } else if let raw {
            r.setValue("application/octet-stream", forHTTPHeaderField: "Content-Type")
            r.httpBody = raw
        }
        let (data, response) = try await session.data(for: r)
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        guard (200..<300).contains(status) else {
            throw ServiceError(status: status, code: (try? JSONDecoder().decode(ErrorBody.self, from: data))?.error ?? "")
        }
        return data
    }

    private func call<T: Decodable>(_ type: T.Type, _ method: String, _ path: String, query: [URLQueryItem] = [],
                                    json: [String: Any]? = nil, raw: Data? = nil) async throws -> T {
        try JSONDecoder().decode(T.self, from: await send(method, path, query: query, json: json, raw: raw))
    }

    /// Signs in with Apple's identity token; the user id. Accepts privacy policy version `policyVersion`.
    public func signIn(identityToken: String) async throws -> String {
        struct R: Decodable { var token: String; var user: String }
        let r = try await call(R.self, "POST", "v1/session",
                               json: ["identityToken": identityToken, "policyVersion": Self.policyVersion])
        token = r.token
        return r.user
    }

    public func signOut() async throws {
        _ = try await send("DELETE", "v1/session")
        token = nil
    }

    public func deleteAccount() async throws {
        _ = try await send("DELETE", "v1/account")
        token = nil
    }

    public func createTeam(name: Data, memberName: Data) async throws -> String {
        struct R: Decodable { var team: String }
        return try await call(R.self, "POST", "v1/teams",
                              json: ["name": name.base64EncodedString(), "memberName": memberName.base64EncodedString()]).team
    }

    public func teams() async throws -> [TeamEntry] {
        struct R: Decodable { var teams: [TeamEntry] }
        return try await call(R.self, "GET", "v1/teams").teams
    }

    public func join(code: String, memberName: Data) async throws -> (team: String, pending: Bool) {
        struct R: Decodable { var team: String; var status: String }
        let r = try await call(R.self, "POST", "v1/join", json: ["code": code, "memberName": memberName.base64EncodedString()])
        return (r.team, r.status == "pending")
    }

    /// The team's member link (without the key fragment); the previous member link stops working.
    public func makeInvite(team: String) async throws -> String {
        struct R: Decodable { var url: String }
        return try await call(R.self, "POST", "v1/teams/\(team)/invites", json: ["role": "member"]).url
    }

    public func members(team: String) async throws -> (members: [Member], requests: [JoinRequest]) {
        struct R: Decodable { var members: [Member]; var requests: [JoinRequest]? }
        let r = try await call(R.self, "GET", "v1/teams/\(team)/members")
        return (r.members, r.requests ?? [])
    }

    public func decide(team: String, user: String, approve: Bool) async throws {
        _ = try await send("POST", "v1/teams/\(team)/requests/\(user)", json: ["approve": approve])
    }

    public func deleteTeam(_ team: String) async throws {
        _ = try await send("DELETE", "v1/teams/\(team)")
    }

    public func record(team: String, kind: RecordKind) async throws -> (version: Int, body: Data?) {
        struct R: Decodable { var version: Int; var body: Data? }
        let r = try await call(R.self, "GET", "v1/teams/\(team)/records/\(kind.rawValue)")
        return (r.version, r.body)
    }

    /// Writes the record over `version`; its new version. A stale version throws 409 conflict.
    public func putRecord(team: String, kind: RecordKind, version: Int, body: Data) async throws -> Int {
        struct R: Decodable { var version: Int }
        return try await call(R.self, "PUT", "v1/teams/\(team)/records/\(kind.rawValue)",
                              json: ["version": version, "body": body.base64EncodedString()]).version
    }

    public func tags(team: String) async throws -> [TagEntry] {
        struct R: Decodable { var tags: [TagEntry] }
        return try await call(R.self, "GET", "v1/teams/\(team)/tags").tags
    }

    public func registerTag(team: String, tag: String, keyGen: UInt32) async throws {
        _ = try await send("PUT", "v1/teams/\(team)/tags/\(tag)", json: ["keyGen": keyGen])
    }

    /// Stores the outing's blocks; the service keeps the longer copy and answers with the blocks it holds.
    public func upload(team: String, outing: String, tag: String, body: Data) async throws -> UploadResult {
        struct R: Decodable { var blocks: Int; var deleted: Bool? }
        let r = try await call(R.self, "PUT", "v1/teams/\(team)/outings/\(outing)", query: [URLQueryItem(name: "tag", value: tag)],
                               raw: body)
        return UploadResult(blocks: r.blocks, deleted: r.deleted ?? false)
    }

    public func putSummary(team: String, outing: String, summary: Data) async throws {
        _ = try await send("PUT", "v1/teams/\(team)/outings/\(outing)/summary", json: ["summary": summary.base64EncodedString()])
    }

    /// Writes the outing's crew over `version`; its new version. A stale version throws 409 conflict.
    public func putCrew(team: String, outing: String, version: Int, crew: Data) async throws -> Int {
        struct R: Decodable { var version: Int }
        return try await call(R.self, "PUT", "v1/teams/\(team)/outings/\(outing)/crew",
                              json: ["version": version, "crew": crew.base64EncodedString()]).version
    }

    public func outings(team: String, since: Int) async throws -> OutingPage {
        try await call(OutingPage.self, "GET", "v1/teams/\(team)/outings", query: [URLQueryItem(name: "since", value: String(since))])
    }

    public func download(team: String, outing: String) async throws -> Data {
        try await send("GET", "v1/teams/\(team)/outings/\(outing)")
    }
}
