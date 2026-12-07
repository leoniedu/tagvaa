import Foundation
import XCTest
@testable import TagvaaCore

/// The firmware's sync port, engine, block store and recorder (test/host/tag_sim.cpp) as a TagTransport.
/// Its Tag id is 665544332211; its store has 128 blocks.
final class TagSim: TagTransport {
    private(set) var packets: AsyncStream<TagPacket>
    private var continuation: AsyncStream<TagPacket>.Continuation
    private let process = Process()
    private let input = Pipe(), output = Pipe()
    private var buffer = Data()
    private var closed = false
    var tamper: ((TagPacket) -> TagPacket?)?
    var busyOnce: Set<Op> = []
    private(set) var writes: [Data] = []

    private static var built: Result<URL, Error>?

    static func binary() throws -> URL {
        if let built { return try built.get() }
        let result = Result { () throws -> URL in
            for tool in ["/usr/bin/cc", "/usr/bin/c++"] where !FileManager.default.isExecutableFile(atPath: tool) {
                throw XCTSkip("\(tool) not found")
            }
            let source = try String(contentsOf: repoRoot.appendingPathComponent("test/host/tag_sim.cpp"), encoding: .utf8)
            let commands = source.split(separator: "\n").filter { $0.hasPrefix("// cc ") || $0.hasPrefix("// c++ ") }
                .map { String($0.dropFirst(3)) }
            for command in commands {
                let p = Process()
                p.executableURL = URL(fileURLWithPath: "/bin/sh")
                p.arguments = ["-c", "mkdir -p .pio && " + command]
                p.currentDirectoryURL = repoRoot
                try p.run()
                p.waitUntilExit()
                guard p.terminationStatus == 0 else { throw XCTSkip("tag_sim did not build") }
            }
            return repoRoot.appendingPathComponent(".pio/tag_sim")
        }
        built = result
        return try result.get()
    }

    init() throws {
        (packets, continuation) = AsyncStream.makeStream(of: TagPacket.self)
        process.executableURL = try Self.binary()
        process.standardInput = input
        process.standardOutput = output
        try process.run()
    }

    deinit {
        continuation.finish()
        try? input.fileHandleForWriting.close()
        process.terminate()
    }

    private func readLine() -> String {
        while true {
            if let nl = buffer.firstIndex(of: 0x0a) {
                let line = String(decoding: buffer[buffer.startIndex..<nl], as: UTF8.self)
                buffer = Data(buffer[(nl + 1)...])
                return line
            }
            let more = output.fileHandleForReading.availableData
            if more.isEmpty { return "." }
            buffer.append(more)
        }
    }

    /// One simulator command (`W <hex>`, `R <n>`, `M <n>`, `D`); its reply lines.
    @discardableResult
    func send(_ line: String) -> [(kind: Character, payload: Data)] {
        input.fileHandleForWriting.write(Data((line + "\n").utf8))
        var out: [(Character, Data)] = []
        while true {
            let reply = readLine()
            if reply == "." { return out }
            out.append((reply.first!, Data(hex: String(reply.dropFirst(2))) ?? Data()))
        }
    }

    func write(_ request: Data) async throws {
        guard !closed else { throw TagError.closed }
        writes.append(request)
        if let op = Op(rawValue: request[request.startIndex]), busyOnce.remove(op) != nil {
            continuation.yield(.response(Data([op.rawValue | 0x80, TagStatus.busy.rawValue])))
            return
        }
        for (kind, payload) in send("W " + request.hex) {
            let packet: TagPacket = kind == "I" ? .response(payload) : .frame(payload)
            if let t = tamper {
                if let p = t(packet) { continuation.yield(p) }
            } else {
                continuation.yield(packet)
            }
        }
    }

    func close() {
        closed = true
        continuation.finish()
    }

    /// The phone disconnected and connected again: the Tag forgets the session, the link gets a new stream
    /// and `writes` starts over.
    func reconnect() {
        continuation.finish()
        send("D")
        (packets, continuation) = AsyncStream.makeStream(of: TagPacket.self)
        closed = false
        tamper = nil
        writes = []
    }

    var wroteOps: [Op] { writes.compactMap { Op(rawValue: $0[$0.startIndex]) } }
}
