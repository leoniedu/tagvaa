import Foundation

/// Which Tag in range to visit next, while the app is open.
public struct VisitPlanner {
    public enum Kind: Equatable, Sendable { case unknown, team(String), foreign, unclaimed(String) }

    static let seenWindow: TimeInterval = 60
    static let busyWait: TimeInterval = 20
    static let revisit: TimeInterval = 300

    struct Tag {
        var kind = Kind.unknown
        var lastSeen: Date
        var lastVisit: Date?
        var busyAt: Date?
        var keysDoNotMatch = false
    }

    private var tags: [UUID: Tag] = [:]

    public init() {}

    public mutating func seen(_ id: UUID, at: Date) {
        tags[id, default: Tag(lastSeen: at)].lastSeen = at
    }

    public mutating func visited(_ id: UUID, _ outcome: VisitOutcome, at: Date) {
        var t = tags[id] ?? Tag(lastSeen: at)
        switch outcome {
        case .unclaimed(let h): t.kind = .unclaimed(h.tagId)
        case .foreign: t.kind = .foreign
        case .keysDoNotMatch(let h), .synced(let h, _, _): t.kind = .team(h.tagId)
        }
        if case .keysDoNotMatch = outcome { t.keysDoNotMatch = true } else { t.keysDoNotMatch = false }
        t.lastVisit = at
        t.busyAt = nil
        tags[id] = t
    }

    public mutating func busy(_ id: UUID, at: Date) { tags[id]?.busyAt = at }

    /// Leaving the foreground: foreign Tags and visit times are forgotten.
    public mutating func reset() {
        for id in tags.keys {
            tags[id]?.kind = .unknown
            tags[id]?.lastVisit = nil
            tags[id]?.busyAt = nil
        }
    }

    /// Never visited first, then team Tags with work, then team Tags not visited for five minutes.
    public func next(at now: Date, hasWork: (String) -> Bool) -> UUID? {
        let candidates = tags.filter { _, t in
            now.timeIntervalSince(t.lastSeen) <= Self.seenWindow
                && t.kind != .foreign
                && !(t.busyAt.map { now.timeIntervalSince($0) < Self.busyWait } ?? false)
        }
        .sorted { $0.key.uuidString < $1.key.uuidString }
        if let new = candidates.first(where: { $0.value.lastVisit == nil }) { return new.key }
        func team(_ t: Tag) -> String? {
            if case .team(let tag) = t.kind { return tag }
            return nil
        }
        if let work = candidates.first(where: { !$0.value.keysDoNotMatch && (team($0.value).map(hasWork) ?? false) }) { return work.key }
        return candidates.first { c in
            team(c.value) != nil && c.value.lastVisit.map { now.timeIntervalSince($0) >= Self.revisit } ?? true
        }?.key
    }

    /// Unclaimed Tags seen in the last minute, for admins to claim.
    public func unclaimed(at now: Date) -> [(id: UUID, tag: String)] {
        tags.compactMap { id, t -> (id: UUID, tag: String)? in
            guard case .unclaimed(let tag) = t.kind, now.timeIntervalSince(t.lastSeen) <= Self.seenWindow else { return nil }
            return (id, tag)
        }
        .sorted { $0.tag < $1.tag }
    }
}
