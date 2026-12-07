import CryptoKit
import Foundation

public enum FormatError: Error, Equatable { case malformed, noKey, refused }

/// What a sealed blob is for; part of its AAD, so a blob cannot be moved to another field or outing.
public enum Purpose: Equatable {
    case teamName, memberName, boats, summary(outing: String), crew(outing: String)

    public var label: String {
        switch self {
        case .teamName: "team name"
        case .memberName: "member name"
        case .boats: "boats"
        case .summary(let outing): "summary \(outing)"
        case .crew(let outing): "crew \(outing)"
        }
    }
}

/// `1 ‖ keyGen u32 ‖ nonce 12 ‖ ciphertext ‖ tag 16`, sealed with derive(dataKey, "tagvaa record v1").
public func sealBlob(_ plaintext: Data, keys: TeamKeys, purpose: Purpose, nonce: Data? = nil) throws -> Data {
    var head = Data([1])
    head.append(u32: keys.keyGen)
    let n = nonce ?? SymmetricKey(size: .bits128).withUnsafeBytes { Data($0.prefix(12)) }
    let sealed = try chachaSeal(key: derive(keys.dataKey, Info.record), nonce: n, plaintext: plaintext,
                                aad: head + Data(purpose.label.utf8))
    return head + n + sealed
}

public func openBlob(_ blob: Data, dataKeys: [UInt32: Data], purpose: Purpose) throws -> Data {
    guard blob.count >= 1 + 4 + 12 + 16, blob[blob.startIndex] == 1 else { throw FormatError.malformed }
    guard let key = dataKeys[blob.u32(1)] else { throw FormatError.noKey }
    let head = blob.prefix(5)
    do {
        return try chachaOpen(key: derive(key, Info.record), nonce: blob.dropFirst(5).prefix(12), sealed: blob.dropFirst(17),
                              aad: head + Data(purpose.label.utf8))
    } catch {
        throw FormatError.refused
    }
}
