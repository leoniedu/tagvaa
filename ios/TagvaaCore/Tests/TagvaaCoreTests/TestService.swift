import Foundation
import XCTest
@testable import TagvaaCore

/// The team service (service/test/serve.js) under Bun, with in-memory storage and a fake Apple.
final class TestService {
    let baseURL: URL
    private let process = Process()

    static func bun() -> URL? {
        let path = ProcessInfo.processInfo.environment["PATH"] ?? ""
        let dirs = path.split(separator: ":").map(String.init) + ["/opt/homebrew/bin", NSHomeDirectory() + "/.bun/bin"]
        return dirs.map { URL(fileURLWithPath: $0).appendingPathComponent("bun") }
            .first { FileManager.default.isExecutableFile(atPath: $0.path) }
    }

    static func start() throws -> TestService { try TestService() }

    private init() throws {
        guard let bun = Self.bun() else { throw XCTSkip("bun not found") }
        process.executableURL = bun
        process.arguments = ["service/test/serve.js", "0"]
        process.currentDirectoryURL = repoRoot
        let out = Pipe()
        process.standardOutput = out
        try process.run()
        var text = ""
        while !text.contains("\n") {
            let more = out.fileHandleForReading.availableData
            guard !more.isEmpty else { throw XCTSkip("serve.js exited: \(text)") }
            text += String(decoding: more, as: UTF8.self)
        }
        guard let line = text.split(separator: "\n").first, line.hasPrefix("listening "),
              let port = Int(line.dropFirst("listening ".count)) else { throw XCTSkip("serve.js said: \(text)") }
        baseURL = URL(string: "http://127.0.0.1:\(port)")!
    }

    deinit { stop() }

    func stop() {
        if process.isRunning { process.terminate() }
    }

    func appleToken(_ sub: String) async throws -> String {
        var r = URLRequest(url: baseURL.appendingPathComponent("test/apple-token"))
        r.httpMethod = "POST"
        r.httpBody = try JSONEncoder().encode(["sub": sub])
        let (data, _) = try await URLSession.shared.data(for: r)
        return try JSONDecoder().decode([String: String].self, from: data)["identityToken"]!
    }

    func signedIn(_ sub: String) async throws -> ServiceClient {
        let c = ServiceClient(baseURL: baseURL)
        _ = try await c.signIn(identityToken: appleToken(sub))
        return c
    }

    /// A call the app does not make; its HTTP status.
    func raw(_ method: String, _ path: String, token: String?) async throws -> Int {
        var r = URLRequest(url: URL(string: baseURL.absoluteString + path)!)
        r.httpMethod = method
        if let token { r.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization") }
        let (_, response) = try await URLSession.shared.data(for: r)
        return (response as! HTTPURLResponse).statusCode
    }
}
