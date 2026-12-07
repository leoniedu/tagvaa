import CryptoKit
import Foundation

// The phone's side of the Tag sync protocol (docs/tag_protocol.md), a port of Session in scripts/tag_sync.py.

public enum Op: UInt8, Sendable { case hello = 0x01, auth, list, read, confirm, claimBegin = 0x10, claimKeys, rekey, release }

public enum TagStatus: UInt8, Sendable {
    case ok, badRequest, notAuthenticated, authFailed, notClaimed, alreadyClaimed, notFound, staleKeyGen, busy, storeError
}

public struct Hello: Equatable, Sendable {
    public var proto: UInt8
    public var fw: UInt16
    public var tagId: String
    public var claimed: Bool
    public var keyGen: UInt32
    public var challenge: Data
    public var blocksUsed: UInt16
    public var blocksTotal: UInt16
    public var lostOutings: UInt16
}

public struct ListEntry: Equatable, Sendable {
    public var outingId: UInt64
    public var firstBlockSeq: UInt32
    public var blocks: UInt16
    public var keyGen: UInt32
    public var confirmed: Bool
    public var closed: Bool
    public var hasEnd: Bool

    public init(outingId: UInt64, firstBlockSeq: UInt32, blocks: UInt16, keyGen: UInt32, confirmed: Bool, closed: Bool,
                hasEnd: Bool) {
        self.outingId = outingId
        self.firstBlockSeq = firstBlockSeq
        self.blocks = blocks
        self.keyGen = keyGen
        self.confirmed = confirmed
        self.closed = closed
        self.hasEnd = hasEnd
    }
}

/// Control indications arrive as `.response`, Data notifications as `.frame`, in arrival order.
public enum TagPacket: Sendable { case response(Data), frame(Data) }

/// A connected Tag. The packet stream finishing means the link is gone.
public protocol TagTransport: AnyObject {
    var packets: AsyncStream<TagPacket> { get }
    func write(_ request: Data) async throws
}

public enum TagError: Error, Equatable { case status(Op, TagStatus), timeout(Op), malformed(String), closed }

public struct ReadResult: Sendable {
    public var blocks: [UInt32: Data]
    public var partial: Set<UInt32>
    public var chunksSent: UInt32
}

public struct PulledOuting: Equatable, Sendable {
    public var outingId: UInt64
    public var blocks: [UInt32: Data]
    public var complete: Bool

    /// The blocks in chunk order, as uploaded.
    public var body: Data { blocks.keys.sorted().reduce(into: Data()) { $0.append(blocks[$1]!) } }
}

actor PacketInbox {
    enum Next { case packet(TagPacket), timeout, closed }

    private var queue: [TagPacket] = []
    private var finished = false
    private var waiter: (id: Int, continuation: CheckedContinuation<Next, Never>)?
    private var waits = 0

    func push(_ p: TagPacket) {
        if let w = waiter {
            waiter = nil
            w.continuation.resume(returning: .packet(p))
        } else {
            queue.append(p)
        }
    }

    func finish() {
        finished = true
        if let w = waiter {
            waiter = nil
            w.continuation.resume(returning: .closed)
        }
    }

    func drain() { queue.removeAll() }

    func next(within timeout: Duration) async -> Next {
        if !queue.isEmpty { return .packet(queue.removeFirst()) }
        if finished { return .closed }
        waits += 1
        let id = waits
        let timer = Task { [weak self] in
            try? await Task.sleep(for: timeout)
            await self?.expire(id)
        }
        defer { timer.cancel() }
        return await withCheckedContinuation { waiter = (id, $0) }
    }

    private func expire(_ id: Int) {
        guard let w = waiter, w.id == id else { return }
        waiter = nil
        w.continuation.resume(returning: .timeout)
    }
}

public final class TagSession {
    private let transport: TagTransport
    private let inbox = PacketInbox()
    private let pump: Task<Void, Never>
    private var frames: [Data] = []
    public private(set) var lastHello: Hello?
    /// READs sent in this session.
    public private(set) var reads = 0

    public init(_ transport: TagTransport) {
        self.transport = transport
        let packets = transport.packets, inbox = inbox
        pump = Task {
            for await p in packets { await inbox.push(p) }
            await inbox.finish()
        }
    }

    deinit { pump.cancel() }

    /// Writes `[op][payload]` and waits for its response, collecting Data frames meanwhile.
    func request(_ op: Op, _ payload: Data = Data(), timeout: Duration = .seconds(10)) async throws -> Data {
        await inbox.drain()
        frames = []
        try await transport.write(Data([op.rawValue]) + payload)
        let clock = ContinuousClock()
        let deadline = clock.now + timeout
        while true {
            switch await inbox.next(within: max(.zero, deadline - clock.now)) {
            case .closed: throw TagError.closed
            case .timeout: throw TagError.timeout(op)
            case .packet(.frame(let f)): frames.append(f)
            case .packet(.response(let r)):
                guard r.count >= 2, r[r.startIndex] == op.rawValue | 0x80 else { continue }
                guard let status = TagStatus(rawValue: r[r.startIndex + 1]) else {
                    throw TagError.malformed("status \(r[r.startIndex + 1])")
                }
                guard status == .ok else { throw TagError.status(op, status) }
                return Data(r.dropFirst(2))
            }
        }
    }

    public func hello() async throws -> Hello {
        let p = try await request(.hello)
        guard p.count >= 36 else { throw TagError.malformed("HELLO is \(p.count) bytes") }
        let h = Hello(proto: p[0], fw: p.u16(1), tagId: Data(p[3..<9].reversed()).hex, claimed: p[9] != 0, keyGen: p.u32(10),
                      challenge: Data(p[14..<30]), blocksUsed: p.u16(30), blocksTotal: p.u16(32), lostOutings: p.u16(34))
        lastHello = h
        return h
    }

    /// AUTH against the last HELLO's challenge; `key` is K_auth or K_admin.
    public func auth(role: AuthRole, key: Data) async throws {
        guard let h = lastHello else { throw TagError.malformed("AUTH before HELLO") }
        let nonce = SymmetricKey(size: .bits128).withUnsafeBytes { Data($0) }
        _ = try await request(.auth, Data([role.rawValue]) + nonce
            + authMAC(key: key, challenge: h.challenge, phoneNonce: nonce, role: role))
    }

    public func list() async throws -> [ListEntry] {
        var out: [ListEntry] = []
        while true {
            var start = Data()
            start.append(u16: UInt16(out.count))
            let p = try await request(.list, start)
            guard p.count >= 3 else { throw TagError.malformed("LIST is \(p.count) bytes") }
            let total = Int(p.u16(0)), n = Int(p[2])
            guard p.count >= 3 + 20 * n else { throw TagError.malformed("LIST is \(p.count) bytes for \(n)") }
            for j in 0..<n {
                let at = 3 + 20 * j, flags = p[at + 18]
                out.append(ListEntry(outingId: p.u64(at), firstBlockSeq: p.u32(at + 8), blocks: p.u16(at + 12),
                                     keyGen: p.u32(at + 14), confirmed: flags & 1 != 0, closed: flags & 2 != 0,
                                     hasEnd: flags & 4 != 0))
            }
            if n == 0 || out.count >= total { return out }
        }
    }

    public func read(outingId: UInt64, fromChunk: UInt32) async throws -> ReadResult {
        var payload = Data()
        payload.append(u64: outingId)
        payload.append(u32: fromChunk)
        reads += 1
        let p = try await request(.read, payload, timeout: .seconds(120))
        guard p.count >= 12 else { throw TagError.malformed("READ is \(p.count) bytes") }
        var a = FrameAssembler()
        for f in frames { a.add(f) }
        a.finish()
        return ReadResult(blocks: a.blocks, partial: a.partial, chunksSent: p.u32(8))
    }

    public func confirm(outingId: UInt64) async throws {
        var payload = Data()
        payload.append(u64: outingId)
        _ = try await request(.confirm, payload)
    }

    /// CLAIM_BEGIN with a fresh key pair, then CLAIM_KEYS with the team's keys sealed to the Tag.
    public func claim(keys: TeamKeys) async throws {
        let secret = Curve25519.KeyAgreement.PrivateKey()
        let tagPublic = try await request(.claimBegin, secret.publicKey.rawRepresentation)
        guard tagPublic.count == 32 else { throw TagError.malformed("CLAIM_BEGIN is \(tagPublic.count) bytes") }
        let sealed = try claimSealed(phoneSecret: secret.rawRepresentation, tagPublic: tagPublic, keys: keys)
        _ = try await request(.claimKeys, sealed, timeout: .seconds(40))
    }

    /// Reads an outing's blocks, reading again from the first gap or bad chunk, at most three READs.
    public func pull(_ entry: ListEntry, dataKeys: [UInt32: Data]) async throws -> PulledOuting {
        var kept: [UInt32: Data] = [:]
        var from: UInt32 = 0
        var short = true
        for _ in 0..<3 {
            let r = try await read(outingId: entry.outingId, fromChunk: from)
            var bad = r.partial
            var valid: UInt32 = 0
            for (chunk, block) in r.blocks {
                if let (h, _) = try? openBlock(block, dataKeys: dataKeys), h.outingId == entry.outingId, h.chunk == chunk {
                    kept[chunk] = block
                    valid += 1
                } else {
                    bad.insert(chunk)
                }
            }
            short = valid < r.chunksSent || !bad.isEmpty
            if !short { break }
            if let b = bad.min() {
                from = b
            } else {
                while kept[from] != nil { from += 1 }
            }
        }
        return PulledOuting(outingId: entry.outingId, blocks: kept, complete: !short)
    }
}
