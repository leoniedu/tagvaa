import Foundation
import XCTest
@testable import TagvaaCore

final class FitTests: XCTestCase {
    let start: UInt32 = 1765000000

    /// Writes the FIT file and reads it back with fitdecode (tests/fit_read.py).
    func readBack(_ fit: Data) throws -> [String: Any] {
        let python = repoRoot.appendingPathComponent(".venv/bin/python")
        guard FileManager.default.isExecutableFile(atPath: python.path) else { throw XCTSkip(".venv/bin/python not found") }
        let file = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString + ".fit")
        try fit.write(to: file)
        defer { try? FileManager.default.removeItem(at: file) }
        let p = Process()
        p.executableURL = python
        p.arguments = ["-I", repoRoot.appendingPathComponent("ios/TagvaaCore/Tests/fit_read.py").path, file.path]
        let out = Pipe(), err = Pipe()
        p.standardOutput = out
        p.standardError = err
        try p.run()
        let data = out.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        let message = String(data: err.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
        XCTAssertEqual(p.terminationStatus, 0, message)
        return try JSONSerialization.jsonObject(with: data) as! [String: Any]
    }

    func testFitReadsBackWithFitdecode() throws {
        let body = testOutingBody(outingId: 1, start: start, seconds: 300, speed: 3, rate: 60, transport: Set(290..<300))
        let o = try decodeOuting(body, dataKeys: [1: dataKey00])
        let a = analyse(o)
        let r = try readBack(FitWriter.activity(o, a))
        let fileId = r["file_id"] as! [String: Any]
        XCTAssertEqual(fileId["type"] as? String, "activity")
        XCTAssertEqual(fileId["manufacturer"] as? String, "development")
        let records = r["records"] as! [[String: Any]]
        XCTAssertEqual(records.count, 290)
        XCTAssertEqual(Double(records[0]["position_lat"] as! Int) * 180 / pow(2, 31), -12.97, accuracy: 1e-6)
        XCTAssertEqual(Double(records[0]["position_long"] as! Int) * 180 / pow(2, 31), -38.51, accuracy: 1e-6)
        XCTAssertEqual(records[0]["timestamp"] as? String, "2025-12-06T05:46:40+00:00")
        XCTAssertEqual(records.last!["distance"] as! Double, a.distance, accuracy: 0.01)
        XCTAssertEqual(records[10]["speed"] as! Double, 3.0, accuracy: 0.001)
        XCTAssertEqual(records[10]["cadence"] as? Int, 60)
        let events = r["events"] as! [[String: String]]
        XCTAssertEqual(events, [["event": "timer", "event_type": "start"], ["event": "timer", "event_type": "stop_all"]])
        XCTAssertEqual(r["laps"] as? Int, 1)
        let session = r["session"] as! [String: Any]
        XCTAssertEqual(session["sport"] as? String, "paddling")
        XCTAssertEqual(session["total_distance"] as! Double, a.distance, accuracy: 0.01)
        XCTAssertEqual(session["total_elapsed_time"] as! Double, 289, accuracy: 0.001)
        XCTAssertEqual(session["num_laps"] as? Int, 1)
        XCTAssertEqual((r["activity"] as! [String: Any])["num_sessions"] as? Int, 1)
    }

    func testCadenceMissingWhenRateNotValid() throws {
        let o = try decodeOuting(testOutingBody(outingId: 2, start: start, seconds: 30, rate: nil), dataKeys: [1: dataKey00])
        let records = try readBack(FitWriter.activity(o, analyse(o)))["records"] as! [[String: Any]]
        XCTAssertEqual(records.count, 30)
        XCTAssertTrue(records.allSatisfy { $0["cadence"] is NSNull })
    }

    func testEmptyOutingWritesAValidFile() throws {
        let o = DecodedOuting(outingId: 3, seconds: [])
        let r = try readBack(FitWriter.activity(o, analyse(o)))
        XCTAssertEqual((r["records"] as! [[String: Any]]).count, 0)
        XCTAssertEqual((r["activity"] as! [String: Any])["num_sessions"] as? Int, 1)
    }

    func testBackwardClockStepWritesAValidFile() throws {
        let t = Array(0..<20) + Array(10..<30)
        let seconds = t.map { TrackSecond(utc: start + UInt32($0), fix: true, lat: -12.97 + 0.00003 * Double($0), lon: -38.51, speed: 3) }
        let o = DecodedOuting(outingId: 4, seconds: seconds)
        let r = try readBack(FitWriter.activity(o, analyse(o)))
        XCTAssertEqual((r["records"] as! [[String: Any]]).count, 40)
        XCTAssertEqual((r["session"] as! [String: Any])["total_elapsed_time"] as? Double, 29)
    }

    func testFileName() {
        XCTAssertEqual(fitFileName(boat: "Canoa Águia", start: 1765098300, timeZone: TimeZone(identifier: "America/Bahia")!),
                       "tagvaa-Canoa_Águia-2025-12-07-0605.fit")
        XCTAssertEqual(fitFileName(boat: "a/b:c", start: 1765098300, timeZone: TimeZone(identifier: "UTC")!),
                       "tagvaa-a_b_c-2025-12-07-0905.fit")
    }
}
