import Foundation

public enum ClaimError: Error, Equatable { case noAdminKey, alreadyClaimed, keysDidNotTake }

/// Registers a blank Tag with the team, names its boat, gives it the team's keys and proves they took (spec "Claim").
/// Claiming again after a failure repeats every step; registering and naming are idempotent.
public func claimTag(_ s: TagSession, account: Account, client: ServiceClient, context: TeamContext, boat: String,
                     boatClass: BoatClass) async throws -> Hello {
    guard context.keys.adminKey != nil else { throw ClaimError.noAdminKey }
    let h = try await s.hello()
    guard !h.claimed else { throw ClaimError.alreadyClaimed }
    try await client.registerTag(team: context.team, tag: h.tagId, keyGen: context.keys.keyGen)
    try await account.setBoat(context, BoatEntry(tag: h.tagId, boat: boat, boatClass: boatClass))
    do {
        try await s.claim(keys: context.keys)
    } catch TagError.status(.claimBegin, .alreadyClaimed) {
        throw ClaimError.alreadyClaimed
    }
    let after = try await s.hello()
    do {
        try await s.auth(role: .data, key: derive(context.keys.dataKey, Info.auth))
    } catch TagError.status(.auth, .authFailed) {
        throw ClaimError.keysDidNotTake
    }
    return after
}
