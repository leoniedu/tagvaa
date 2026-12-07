import CryptoKit
import Foundation

public struct TeamKeys: Codable, Equatable, Sendable {
    public var team: String
    public var keyGen: UInt32
    public var dataKey: Data
    public var adminKey: Data?

    public init(team: String, keyGen: UInt32, dataKey: Data, adminKey: Data?) {
        self.team = team
        self.keyGen = keyGen
        self.dataKey = dataKey
        self.adminKey = adminKey
    }

    public var dataKeys: [UInt32: Data] { [keyGen: dataKey] }

    /// A new team's keys: generation 1, both keys random.
    public static func random(team: String = "") -> TeamKeys {
        func key() -> Data { SymmetricKey(size: .bits256).withUnsafeBytes { Data($0) } }
        return TeamKeys(team: team, keyGen: 1, dataKey: key(), adminKey: key())
    }
}
