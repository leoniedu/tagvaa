import Foundation

public enum BoatClass: String, Codable, CaseIterable, Sendable { case OC1, OC2, OC6, V1, V3 }

/// One claimed Tag in the team's boats record.
public struct BoatEntry: Codable, Equatable, Sendable {
    public var tag: String
    public var boat: String
    public var boatClass: BoatClass

    enum CodingKeys: String, CodingKey {
        case tag, boat
        case boatClass = "class"
    }

    public init(tag: String, boat: String, boatClass: BoatClass) {
        self.tag = tag
        self.boat = boat
        self.boatClass = boatClass
    }
}

/// The boats record, sealed with `.boats`: `{"tags":[…]}`.
struct BoatsRecord: Codable {
    var tags: [BoatEntry]
}
