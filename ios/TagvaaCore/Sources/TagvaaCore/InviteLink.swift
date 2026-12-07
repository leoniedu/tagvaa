import Foundation

/// A member link: `<service>/j/<code>#<fragment>`, the fragment carrying the data key (never sent to the service).
public struct InviteLink: Equatable, Sendable {
    public var code: String
    public var keyGen: UInt32
    public var dataKey: Data

    public init(code: String, keyGen: UInt32, dataKey: Data) {
        self.code = code
        self.keyGen = keyGen
        self.dataKey = dataKey
    }

    /// base64url of `version 1 ‖ role 1 ‖ keyGen u32 ‖ dataKey 32`.
    public static func fragment(keyGen: UInt32, dataKey: Data) -> String {
        var d = Data([1, 1])
        d.append(u32: keyGen)
        d.append(dataKey)
        return d.base64url
    }

    public static func url(_ serviceURL: String, keyGen: UInt32, dataKey: Data) -> URL? {
        URL(string: serviceURL + "#" + fragment(keyGen: keyGen, dataKey: dataKey))
    }

    public static func parse(_ url: URL) -> InviteLink? {
        let parts = url.path.split(separator: "/")
        guard parts.count == 2, parts[0] == "j", parts[1].count == 22,
              parts[1].allSatisfy({ $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-" || $0 == "_") }),
              let frag = url.fragment, let d = Data(base64url: frag), d.count == 38,
              d[d.startIndex] == 1, d[d.startIndex + 1] == 1 else { return nil }
        return InviteLink(code: String(parts[1]), keyGen: d.u32(2), dataKey: d.dropFirst(6))
    }
}
