import Foundation
import Security
import TagvaaCore

/// Team keys in the iCloud Keychain (shared by the person's devices); the session token on this device only.
final class KeychainKeyStore: KeyStore {
    struct KeychainError: Error { var status: OSStatus }

    private let teamService = "tagvaa.team"
    private let sessionService = "tagvaa.session"

    private func query(_ service: String, account: String?, synchronizable: Bool) -> [String: Any] {
        var q: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrSynchronizable as String: synchronizable,
            kSecUseDataProtectionKeychain as String: true,
        ]
        if let account { q[kSecAttrAccount as String] = account }
        return q
    }

    private func put(_ data: Data, _ service: String, account: String, synchronizable: Bool, accessible: CFString) throws {
        let q = query(service, account: account, synchronizable: synchronizable)
        var status = SecItemUpdate(q as CFDictionary, [kSecValueData as String: data] as CFDictionary)
        if status == errSecItemNotFound {
            var add = q
            add[kSecValueData as String] = data
            add[kSecAttrAccessible as String] = accessible
            status = SecItemAdd(add as CFDictionary, nil)
        }
        guard status == errSecSuccess else { throw KeychainError(status: status) }
    }

    private func delete(_ service: String, account: String, synchronizable: Bool) throws {
        let status = SecItemDelete(query(service, account: account, synchronizable: synchronizable) as CFDictionary)
        guard status == errSecSuccess || status == errSecItemNotFound else { throw KeychainError(status: status) }
    }

    func teams() throws -> [StoredTeam] {
        var q = query(teamService, account: nil, synchronizable: true)
        q[kSecMatchLimit as String] = kSecMatchLimitAll
        q[kSecReturnAttributes as String] = true
        q[kSecReturnData as String] = true
        var result: CFTypeRef?
        let status = SecItemCopyMatching(q as CFDictionary, &result)
        if status == errSecItemNotFound { return [] }
        guard status == errSecSuccess, let items = result as? [[String: Any]] else { throw KeychainError(status: status) }
        return items.compactMap { ($0[kSecValueData as String] as? Data).flatMap { try? JSONDecoder().decode(StoredTeam.self, from: $0) } }
            .sorted { $0.keys.team < $1.keys.team }
    }

    func save(_ t: StoredTeam) throws {
        try put(JSONEncoder().encode(t), teamService, account: t.keys.team, synchronizable: true,
                accessible: kSecAttrAccessibleAfterFirstUnlock)
    }

    func remove(team: String) throws { try delete(teamService, account: team, synchronizable: true) }

    func token() -> String? {
        var q = query(sessionService, account: "token", synchronizable: false)
        q[kSecReturnData as String] = true
        var result: CFTypeRef?
        guard SecItemCopyMatching(q as CFDictionary, &result) == errSecSuccess, let data = result as? Data else { return nil }
        return String(data: data, encoding: .utf8)
    }

    func setToken(_ t: String?) throws {
        guard let t else { return try delete(sessionService, account: "token", synchronizable: false) }
        try put(Data(t.utf8), sessionService, account: "token", synchronizable: false,
                accessible: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly)
    }
}
