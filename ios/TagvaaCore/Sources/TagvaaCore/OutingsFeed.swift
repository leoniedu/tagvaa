import Foundation

/// The team's outings: follows the service's change list into the store, and opens outings for viewing.
public final class OutingsFeed {
    private let client: ServiceClient
    private let store: OutingStore
    private let team: String
    private let keys: TeamKeys

    public init(client: ServiceClient, store: OutingStore, team: String, keys: TeamKeys) {
        self.client = client
        self.store = store
        self.team = team
        self.keys = keys
    }

    func openSummary(_ blob: Data?, _ outing: String) -> OutingSummary? {
        guard let blob, let json = try? openBlob(blob, dataKeys: keys.dataKeys, purpose: .summary(outing: outing)) else { return nil }
        return try? JSONDecoder().decode(OutingSummary.self, from: json)
    }

    public func refresh() async throws {
        var page: OutingPage
        repeat {
            page = try await client.outings(team: team, since: store.seq)
            var listed = store.listed
            for e in page.outings {
                let item = ListedOuting(outing: e.outing, tag: e.tag, blocks: e.blocks, summary: openSummary(e.summary, e.outing))
                if let i = listed.firstIndex(where: { $0.outing == e.outing }) { listed[i] = item } else { listed.append(item) }
            }
            let deleted = Set(page.deleted)
            listed.removeAll { deleted.contains($0.outing) }
            for d in deleted { try store.remove(d) }
            store.listed = listed
            store.seq = page.seq
            try store.save()
        } while page.more
    }

    /// Outings with paddling, newest first.
    public var visible: [ListedOuting] {
        store.listed.filter { ($0.summary?.paddling ?? 0) > 0 }.sorted { $0.summary!.start > $1.summary!.start }
    }

    public func serviceBlocks(_ outing: String) -> Int? { store.listed.first { $0.outing == outing }?.blocks }

    /// Listed outings whose summary is missing or from an older analysis.
    public func needsSummary() -> [String] {
        store.listed.filter { ($0.summary?.a ?? -1) < analysisVersion }.map(\.outing)
    }

    /// Decodes and analyses an outing, from local blocks when they are complete, else from the service.
    /// Writes the summary when the service's is missing, older or different; offline, that waits for the next open.
    public func open(_ outing: String) async throws -> (DecodedOuting, OutingAnalysis) {
        let item = store.listed.first { $0.outing == outing }
        var body: Data
        if let local = store.blocks(outing), !local.isEmpty, local.count / blockSize >= (item?.blocks ?? 0) {
            body = local
        } else {
            body = try await client.download(team: team, outing: outing)
            try store.saveBlocks(outing, tag: item?.tag ?? "", body: body)
        }
        let decoded = try decodeOuting(body, dataKeys: keys.dataKeys)
        let analysis = analyse(decoded)
        if let item, item.summary != analysis.summary, (item.summary?.a ?? -1) <= analysisVersion,
           body.count / blockSize == item.blocks {
            let sealed = try sealBlob(JSONEncoder().encode(analysis.summary), keys: keys, purpose: .summary(outing: outing))
            if (try? await client.putSummary(team: team, outing: outing, summary: sealed)) != nil,
               let i = store.listed.firstIndex(where: { $0.outing == outing }) {
                store.listed[i].summary = analysis.summary
                try store.save()
            }
        }
        return (decoded, analysis)
    }
}

/// Outings by the local date their summary starts on, newest day first; order within a day is kept.
public func groupByDay(_ items: [ListedOuting], timeZone: TimeZone) -> [(day: DateComponents, items: [ListedOuting])] {
    var calendar = Calendar(identifier: .gregorian)
    calendar.timeZone = timeZone
    var days: [(day: DateComponents, items: [ListedOuting])] = []
    for item in items {
        guard let s = item.summary else { continue }
        let day = calendar.dateComponents([.year, .month, .day], from: Date(timeIntervalSince1970: TimeInterval(s.start)))
        if let i = days.firstIndex(where: { $0.day == day }) { days[i].items.append(item) } else { days.append((day, [item])) }
    }
    return days.sorted { ($0.day.year!, $0.day.month!, $0.day.day!) > ($1.day.year!, $1.day.month!, $1.day.day!) }
}
