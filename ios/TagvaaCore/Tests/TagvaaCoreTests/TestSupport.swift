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
