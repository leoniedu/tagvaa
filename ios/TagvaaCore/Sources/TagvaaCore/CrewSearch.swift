import Foundation

/// Who to offer when adding to an outing's crew: members not aboard whose name has, for every word of the
/// query, a word starting with it (case and accents ignored); who paddled in more of `recentCrews` first, then by name.
public func crewSuggestions(_ query: String, members: [String: String], aboard: Set<String>, recentCrews: [[String]]) -> [String] {
    let words = { (s: String) in
        s.folding(options: [.caseInsensitive, .diacriticInsensitive], locale: nil).split(whereSeparator: \.isWhitespace)
    }
    let wanted = words(query)
    var outings: [String: Int] = [:]
    for crew in recentCrews { for user in Set(crew) { outings[user, default: 0] += 1 } }
    return members.filter { user, name in
        let have = words(name)
        return !aboard.contains(user) && wanted.allSatisfy { w in have.contains { $0.hasPrefix(w) } }
    }
    .sorted { a, b in
        let (na, nb) = (outings[a.key] ?? 0, outings[b.key] ?? 0)
        if na != nb { return na > nb }
        let byName = a.value.localizedCaseInsensitiveCompare(b.value)
        return byName == .orderedSame ? a.key < b.key : byName == .orderedAscending
    }
    .map(\.key)
}
