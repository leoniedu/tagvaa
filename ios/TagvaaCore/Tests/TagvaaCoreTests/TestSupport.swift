import Foundation
import XCTest
@testable import TagvaaCore

func bytes(_ r: ClosedRange<UInt8>) -> Data { Data(r) }

let dataKey00 = bytes(0x00...0x1f)
let adminKey20 = bytes(0x20...0x3f)
var testKeys: TeamKeys { TeamKeys(team: "t", keyGen: 1, dataKey: dataKey00, adminKey: adminKey20) }

var repoRoot: URL {
    var url = URL(fileURLWithPath: #filePath)
    for _ in 0..<5 { url.deleteLastPathComponent() }
    return url
}

func XCTAssertThrowsAsync<T, E: Error & Equatable>(
    _ body: @autoclosure () async throws -> T, _ expected: E, file: StaticString = #filePath, line: UInt = #line
) async {
    do {
        _ = try await body()
        XCTFail("no error thrown, expected \(expected)", file: file, line: line)
    } catch let error as E {
        XCTAssertEqual(error, expected, file: file, line: line)
    } catch {
        XCTFail("threw \(error), expected \(expected)", file: file, line: line)
    }
}

// MARK: - Blocks and tracks

func sealTestBlock(outingId: UInt64, chunk: UInt32, keyGen: UInt32 = 1, flags: UInt8, plaintext: Data,
                   dataKey: Data = dataKey00) -> Data {
    var header = Data([0xa7, 1, flags, 0])
    header.append(u32: chunk + 1)
    header.append(u32: keyGen)
    header.append(u64: outingId)
    header.append(u32: chunk)
    header.append(u16: UInt16(plaintext.count))
    header.append(Data(count: 6))
    var nonce = Data()
    nonce.append(u64: outingId)
    nonce.append(u32: chunk)
    let sealed = try! chachaSeal(key: derive(dataKey, Info.outing), nonce: nonce, plaintext: plaintext, aad: header)
    var block = header + sealed.dropLast(16)
    block.append(Data(repeating: 0xff, count: 496 - block.count))
    return block + sealed.suffix(16)
}

func keyRecord(utc: UInt32, lat: Double, lon: Double, speed: Double, rate: Double?, transport: Bool = false,
               fix: Bool = true) -> Data {
    var d = Data([1, (fix ? 1 : 0) | (rate != nil ? 2 : 0) | (transport ? 4 : 0)])
    d.append(u32: utc)
    d.append(u32: UInt32(bitPattern: fix ? Int32((lat * 1e7).rounded()) : 0))
    d.append(u32: UInt32(bitPattern: fix ? Int32((lon * 1e7).rounded()) : 0))
    d.append(u16: fix ? UInt16((speed * 100).rounded()) : 0)
    d.append(contentsOf: [0, UInt8(((rate ?? 0) * 2).rounded()), fix ? 0xa2 : 0])
    d.append(contentsOf: rate != nil ? [1, 64] : [0])
    return d
}

func endRecord(utc: UInt32) -> Data {
    var d = Data([2, 1])
    d.append(u32: utc)
    return d
}

/// An outing as uploaded: blocks back to back, KEY records only, moving north at `speed` m/s.
func testOutingBody(outingId: UInt64, start: UInt32, seconds: Int, speed: Double = 3.0, rate: Double? = 60,
                    transport: Set<Int> = [], missingChunks: Set<UInt32> = [], leadingUnknown: Int = 0) -> Data {
    let step = speed * 180 / (Double.pi * 6_371_000)
    var records = (0..<leadingUnknown).map { _ in keyRecord(utc: 0, lat: 0, lon: 0, speed: 0, rate: nil, fix: false) }
    for t in 0..<seconds {
        records.append(keyRecord(utc: start + UInt32(t), lat: -12.97 + step * Double(t), lon: -38.51, speed: speed,
                                 rate: rate, transport: transport.contains(t)))
    }
    var chunks = stride(from: 0, to: records.count, by: 22).map { records[$0..<min($0 + 22, records.count)].reduce(Data(), +) }
    let end = endRecord(utc: start + UInt32(seconds))
    if let last = chunks.last, last.count + end.count <= 464 { chunks[chunks.count - 1] = last + end } else { chunks.append(end) }
    var body = Data()
    for (i, pt) in chunks.enumerated() where !missingChunks.contains(UInt32(i)) {
        let flags: UInt8 = (i == 0 ? 1 : 0) | (i == chunks.count - 1 ? 2 : 0)
        body.append(sealTestBlock(outingId: outingId, chunk: UInt32(i), flags: flags, plaintext: pt))
    }
    return body
}
