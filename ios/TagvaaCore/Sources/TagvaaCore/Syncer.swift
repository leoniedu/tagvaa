import Foundation

public enum VisitOutcome: Equatable, Sendable {
    case unclaimed(Hello), foreign(Hello), keysDoNotMatch(Hello), synced(Hello, pulled: Int, confirmed: Int)
}

/// One visit to a Tag and the uploads after it (spec "Sync, while the app is open").
public final class Syncer {
    private let client: ServiceClient
    private let store: OutingStore
    private let feed: OutingsFeed
    private let context: TeamContext

    public init(client: ServiceClient, store: OutingStore, feed: OutingsFeed, context: TeamContext) {
        self.client = client
        self.store = store
        self.feed = feed
        self.context = context
    }

    /// Confirms what the service already holds and pulls the rest into the store, oldest first.
    public func visit(_ s: TagSession, teamTags: Set<String>,
                      progress: (_ tag: String, _ toPull: Int) -> Void = { _, _ in }) async throws -> VisitOutcome {
        let h = try await s.hello()
        guard h.claimed else { return .unclaimed(h) }
        guard teamTags.contains(h.tagId) else { return .foreign(h) }
        guard h.keyGen == context.keys.keyGen else { return .keysDoNotMatch(h) }
        try await s.auth(role: .data, key: derive(context.keys.dataKey, Info.auth))
        let keys = context.keys.dataKeys
        let listed = try await s.list()
        let open = Set(listed.filter { !$0.confirmed }.map { outingHex($0.outingId) })
        for (outing, tag) in store.outings(in: .uploaded) where tag == h.tagId && !open.contains(outing) {
            try store.setState(outing, tag: tag, .confirmed)
        }
        let entries = listed.filter { $0.closed && !$0.confirmed && keys[$0.keyGen] != nil }
            .sorted { $0.firstBlockSeq < $1.firstBlockSeq }
        progress(h.tagId, entries.filter { willPull($0) }.count)
        var pulled = 0, confirmed = 0
        for e in entries {
            let outing = outingHex(e.outingId)
            let state = store.state(outing)
            if state == .uploaded || state == .confirmed || (feed.serviceBlocks(outing) ?? -1) >= Int(e.blocks) {
                try await s.confirm(outingId: e.outingId)
                try store.setState(outing, tag: h.tagId, .confirmed)
                confirmed += 1
            } else if willPull(e) {
                let p = try await s.pull(e, dataKeys: keys)
                guard !p.blocks.isEmpty else { continue }
                try store.saveBlocks(outing, tag: h.tagId, body: p.body)
                try store.setState(outing, tag: h.tagId, .pulled)
                pulled += 1
            }
        }
        return .synced(h, pulled: pulled, confirmed: confirmed)
    }

    private func willPull(_ e: ListEntry) -> Bool {
        let outing = outingHex(e.outingId)
        let state = store.state(outing)
        return state == nil && (feed.serviceBlocks(outing) ?? -1) < Int(e.blocks)
    }

    /// Uploads every pulled outing; how many the service now holds. Failures stay pulled for the next try.
    public func uploadPending() async -> Int {
        var done = 0
        for (outing, tag) in store.outings(in: .pulled) {
            guard let body = store.blocks(outing), !body.isEmpty,
                  let r = try? await client.upload(team: context.team, outing: outing, tag: tag, body: body) else { continue }
            let mine = body.count / blockSize
            guard r.deleted || r.blocks >= mine, (try? store.setState(outing, tag: tag, .uploaded)) != nil else { continue }
            done += 1
            guard !r.deleted, r.blocks == mine, let decoded = try? decodeOuting(body, dataKeys: context.keys.dataKeys),
                  let sealed = try? sealBlob(JSONEncoder().encode(analyse(decoded).summary), keys: context.keys,
                                             purpose: .summary(outing: outing)) else { continue }
            try? await client.putSummary(team: context.team, outing: outing, summary: sealed)
        }
        return done
    }

    /// Outings this phone uploaded that the Tag has not been told to confirm yet.
    public func hasUnconfirmed(tag: String) -> Bool { store.outings(in: .uploaded).contains { $0.tag == tag } }
}
