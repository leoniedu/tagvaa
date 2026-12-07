import CryptoKit
import Foundation

// The Tag's crypto (docs/tag_protocol.md, "Crypto").
public enum Info {
    public static let outing = "tagvaa outing v1"
    public static let auth = "tagvaa auth v1"
    public static let admin = "tagvaa admin v1"
    public static let rekey = "tagvaa rekey v1"
    public static let claim = "tagvaa claim v1"
    public static let record = "tagvaa record v1"
}

public func derive(_ ikm: Data, _ info: String) -> Data {
    let key = HKDF<SHA512>.deriveKey(inputKeyMaterial: SymmetricKey(data: ikm), info: Data(info.utf8), outputByteCount: 32)
    return key.withUnsafeBytes { Data($0) }
}

/// Ciphertext followed by the 16-byte tag.
public func chachaSeal(key: Data, nonce: Data, plaintext: Data, aad: Data) throws -> Data {
    let box = try ChaChaPoly.seal(plaintext, using: SymmetricKey(data: key), nonce: ChaChaPoly.Nonce(data: nonce),
                                  authenticating: aad)
    return box.ciphertext + box.tag
}

public func chachaOpen(key: Data, nonce: Data, sealed: Data, aad: Data) throws -> Data {
    guard sealed.count >= 16 else { throw FormatError.malformed }
    let box = try ChaChaPoly.SealedBox(nonce: ChaChaPoly.Nonce(data: nonce), ciphertext: sealed.dropLast(16),
                                       tag: sealed.suffix(16))
    return try ChaChaPoly.open(box, using: SymmetricKey(data: key), authenticating: aad)
}

public enum AuthRole: UInt8 { case data = 1, admin = 2 }

public func authMAC(key: Data, challenge: Data, phoneNonce: Data, role: AuthRole) -> Data {
    let mac = HMAC<SHA512>.authenticationCode(for: challenge + phoneNonce + Data([role.rawValue]), using: SymmetricKey(data: key))
    return Data(mac).prefix(32)
}

public func phonePublicKey(_ secret: Data) throws -> Data {
    try Curve25519.KeyAgreement.PrivateKey(rawRepresentation: secret).publicKey.rawRepresentation
}

/// CLAIM_KEYS payload: the team's keys sealed under K_claim (84 bytes).
public func claimSealed(phoneSecret: Data, tagPublic: Data, keys: TeamKeys) throws -> Data {
    guard let adminKey = keys.adminKey else { throw FormatError.noKey }
    let secret = try Curve25519.KeyAgreement.PrivateKey(rawRepresentation: phoneSecret)
    let shared = try secret.sharedSecretFromKeyAgreement(with: Curve25519.KeyAgreement.PublicKey(rawRepresentation: tagPublic))
    let k = derive(shared.withUnsafeBytes { Data($0) } + tagPublic + secret.publicKey.rawRepresentation, Info.claim)
    var pt = keys.dataKey + adminKey
    pt.append(u32: keys.keyGen)
    return try chachaSeal(key: k, nonce: Data(count: 12), plaintext: pt, aad: Data("tagvaa claim".utf8))
}
