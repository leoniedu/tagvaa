import Foundation

/// Where an outing pulled from a Tag stands: kept here, on the service, or confirmed on the Tag.
public enum SyncState: String, Codable, Sendable { case pulled, uploaded, confirmed }

public struct ListedOuting: Codable, Equatable, Sendable {
    public var outing: String
    public var tag: String
    public var blocks: Int
    public var summary: OutingSummary?

    public init(outing: String, tag: String, blocks: Int, summary: OutingSummary?) {
        self.outing = outing
        self.tag = tag
        self.blocks = blocks
        self.summary = summary
    }
}

/// The phone's copy: `index.json` (list position, the team's outings, local sync states) and `<outing>.blocks`.
public final class OutingStore {
    struct Local: Codable {
        var tag: String
        var state: SyncState?
    }

    struct Index: Codable {
        var seq = 0
        var listed: [ListedOuting] = []
        var local: [String: Local] = [:]
    }

    private let directory: URL
    private var index = Index()

    public var seq: Int {
        get { index.seq }
        set { index.seq = newValue }
    }

    public var listed: [ListedOuting] {
        get { index.listed }
        set { index.listed = newValue }
    }

    public init(directory: URL) throws {
        self.directory = directory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        if let data = try? Data(contentsOf: indexURL) { index = try JSONDecoder().decode(Index.self, from: data) }
    }

    private var indexURL: URL { directory.appendingPathComponent("index.json") }
    private func blocksURL(_ outing: String) -> URL { directory.appendingPathComponent(outing + ".blocks") }

    private func write(_ data: Data, to url: URL) throws {
        #if os(iOS)
        try data.write(to: url, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
        #else
        try data.write(to: url, options: .atomic)
        #endif
    }

    public func save() throws { try write(JSONEncoder().encode(index), to: indexURL) }

    public func saveBlocks(_ outing: String, tag: String, body: Data) throws {
        try write(body, to: blocksURL(outing))
        if index.local[outing] == nil { index.local[outing] = Local(tag: tag) }
        try save()
    }

    public func blocks(_ outing: String) -> Data? { try? Data(contentsOf: blocksURL(outing)) }

    public func state(_ outing: String) -> SyncState? { index.local[outing]?.state }

    public func setState(_ outing: String, tag: String, _ s: SyncState) throws {
        index.local[outing] = Local(tag: tag, state: s)
        try save()
    }

    public func outings(in s: SyncState) -> [(outing: String, tag: String)] {
        index.local.filter { $0.value.state == s }.map { ($0.key, $0.value.tag) }.sorted { $0.outing < $1.outing }
    }

    public func remove(_ outing: String) throws {
        try? FileManager.default.removeItem(at: blocksURL(outing))
        index.local[outing] = nil
        try save()
    }
}
