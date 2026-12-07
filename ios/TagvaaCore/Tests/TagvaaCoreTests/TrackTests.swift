import Foundation
import XCTest
@testable import TagvaaCore

final class TrackTests: XCTestCase {
    let header = Data(hex: "a701010007000000010000008877665544332211020000000400000000000000")!

    var vectorBlock: Data {
        header + Data(hex: "3d3daf47")! + Data(repeating: 0xff, count: 460) + Data(hex: "24fa7be978eb2cb87c67bcd05faac2f8")!
    }

    func testBlockVector() throws {
        XCTAssertEqual(vectorBlock.count, 512)
        let (h, pt) = try openBlock(vectorBlock, dataKeys: [1: dataKey00])
        XCTAssertEqual(h, BlockHeader(flags: 1, blockSeq: 7, keyGen: 1, outingId: 0x1122334455667788, chunk: 2, ptLen: 4))
        XCTAssertEqual(pt.hex, "10203040")
        XCTAssertEqual(outingHex(h.outingId), "1122334455667788")
        XCTAssertEqual(outingHex(0xA1), "00000000000000a1")
    }

    func testOpenBlockRefuses() {
        var wrongType = vectorBlock
        wrongType[0] = 0xa6
        var ptZero = vectorBlock
        ptZero[24] = 0
        var ptTooLong = vectorBlock
        ptTooLong[24] = 0xd1
        ptTooLong[25] = 0x01
        var flipped = vectorBlock
        flipped[500] ^= 1
        for bad in [wrongType, ptZero, ptTooLong, vectorBlock.dropLast(), flipped] {
            XCTAssertThrowsError(try openBlock(bad, dataKeys: [1: dataKey00]))
        }
        XCTAssertThrowsError(try openBlock(vectorBlock, dataKeys: [2: dataKey00])) { XCTAssertEqual($0 as? FormatError, .noKey) }
    }

    func frames(_ chunk: UInt32, _ block: Data) -> [Data] {
        stride(from: 0, to: 512, by: 176).map { off in
            var f = Data()
            f.append(u32: chunk)
            f.append(u16: UInt16(off))
            return f + block.dropFirst(off).prefix(176)
        }
    }

    func testFrameAssembler() {
        let block = Data((0..<512).map { UInt8($0 % 251) })
        var a = FrameAssembler()
        for f in frames(4, block) + frames(5, block) { a.add(f) }
        a.finish()
        XCTAssertEqual(a.blocks.keys.sorted(), [4, 5])
        XCTAssertEqual(a.blocks[4], block)
        XCTAssertEqual(a.blocks[5], block)
        XCTAssertEqual(a.partial, [])

        var b = FrameAssembler()
        var four = frames(4, block)
        four.remove(at: 1)
        for f in four + frames(5, block) { b.add(f) }
        b.finish()
        XCTAssertEqual(b.blocks.keys.sorted(), [5])
        XCTAssertEqual(b.partial, [4])

        var c = FrameAssembler()
        for f in frames(6, block).dropLast() { c.add(f) }
        c.finish()
        XCTAssertEqual(c.blocks, [:])
        XCTAssertEqual(c.partial, [6])
    }

    func testBuoyTurnFixture() throws {
        let fixtures = repoRoot.appendingPathComponent("test/host/fixtures")
        let (seconds, end) = try decodeChunk(Data(contentsOf: fixtures.appendingPathComponent("buoy_turn_chunk.bin")))
        let lines = try String(contentsOf: fixtures.appendingPathComponent("buoy_turn_chunk.csv"), encoding: .utf8)
            .split(separator: "\n").map { $0.split(separator: ",", omittingEmptySubsequences: false).map(String.init) }
        let names = lines[0]
        let rows = lines.dropFirst().map { Dictionary(uniqueKeysWithValues: zip(names, $0)) }
        XCTAssertNil(end)
        XCTAssertEqual(seconds.count, 56)
        XCTAssertEqual(seconds.count, rows.count)
        for (s, r) in zip(seconds, rows) {
            XCTAssertEqual(s.utc, UInt32(r["utc"]!))
            XCTAssertEqual(s.fix, r["fix"] == "1")
            XCTAssertEqual(s.lat, Double(r["lat"]!)!, accuracy: 1e-7)
            XCTAssertEqual(s.lon, Double(r["lon"]!)!, accuracy: 1e-7)
            XCTAssertEqual(s.speed, Double(r["speed_ms"]!)!, accuracy: 0.006)
            XCTAssertEqual(s.course, Double(r["course_deg"]!)!, accuracy: 1e-4)
            XCTAssertEqual(s.sats, Int(r["sats"]!))
            XCTAssertEqual(s.hdop, Double(r["hdop"]!)!, accuracy: 1e-6)
            XCTAssertEqual(s.rate, r["rate_valid"] == "1" ? Double(r["rate"]!) : nil)
            XCTAssertEqual(s.strokes.count, Int(r["strokes"]!))
            if let first = s.strokes.first { XCTAssertEqual(Int(first * 256), Int(r["stroke_at"]!)) }
            XCTAssertEqual(s.transport, r["transport"] == "1")
        }
    }

    func testEndAndErrors() throws {
        var key = Data([1, 3])
        key.append(u32: 1765000000)
        key.append(u32: UInt32(bitPattern: -129700000))
        key.append(u32: UInt32(bitPattern: -385100000))
        key.append(u16: 200)
        key.append(contentsOf: [64, 120, 0x92, 0])
        let delta = Data([0x80 | 0x40 | 0x20, 3, 0xfd, 40, 64, 0x92, 120])
        var end = Data([2, 1])
        end.append(u32: 1765000002)
        let (s, e) = try decodeChunk(key + delta + end)
        XCTAssertEqual(s.count, 2)
        XCTAssertEqual(e, TrackEnd(reason: 1, utc: 1765000002))
        XCTAssertEqual(s[1].lat, -12.97 + 3e-6, accuracy: 1e-9)
        XCTAssertEqual(s[1].lon, -38.51 - 3e-6, accuracy: 1e-9)
        XCTAssertEqual(s[1].utc, 1765000001)
        XCTAssertEqual(s[1].speed, 2.0, accuracy: 1e-9)
        XCTAssertEqual(s[1].rate, 60)
        XCTAssertThrowsError(try decodeChunk(delta))
        XCTAssertThrowsError(try decodeChunk((key + delta).dropLast()))
        XCTAssertThrowsError(try decodeChunk(key + end + delta))
        XCTAssertThrowsError(try decodeChunk(Data([0x03])))
    }

    func testDeltaAfterTheLastSecondDoesNotTrap() throws {
        var key = Data([1, 0])
        key.append(u32: UInt32.max)
        key.append(Data(count: 13))
        key.append(0)
        let (s, _) = try decodeChunk(key + Data([0x80]))
        XCTAssertEqual(s.map(\.utc), [UInt32.max, 0])
    }

    func testDecodeOuting() throws {
        let body = testOutingBody(outingId: 0xA1, start: 1765000000, seconds: 100, missingChunks: [2], leadingUnknown: 2)
        let o = try decodeOuting(body, dataKeys: [1: dataKey00])
        XCTAssertEqual(o.outingId, 0xA1)
        XCTAssertEqual(o.chunks, [0, 1, 3, 4])
        XCTAssertFalse(o.seconds.contains { $0.utc == 0 })
        XCTAssertEqual(o.seconds.count, 78)
        XCTAssertTrue(zip(o.seconds, o.seconds.dropFirst()).allSatisfy { $0.utc < $1.utc })
        XCTAssertFalse(o.seconds.contains { (1765000042...1765000063).contains($0.utc) })
        XCTAssertEqual(o.end?.utc, 1765000100)
    }

    func testDecodeOutingSkipsBlocksThatDoNotOpen() throws {
        var body = testOutingBody(outingId: 0xA2, start: 1765000000, seconds: 50)
        body[512 + 40] ^= 1
        let o = try decodeOuting(body, dataKeys: [1: dataKey00])
        XCTAssertEqual(o.chunks, [0, 2])
        XCTAssertEqual(o.seconds.count, 28)
    }
}
