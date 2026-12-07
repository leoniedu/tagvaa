import Foundation
import XCTest
@testable import TagvaaCore

final class FormatsTests: XCTestCase {
    let fragment = "AQEBAAAAAAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8"

    func testSealedBlobVector() throws {
        let b = try sealBlob(Data("Crew".utf8), keys: testKeys, purpose: .teamName, nonce: bytes(0xc0...0xcb))
        XCTAssertEqual(derive(dataKey00, Info.record).hex, "6b453ee3d942a60e49dbe05cd4b44d17a180e37c5f43c15beb1cee91ee72941c")
        XCTAssertEqual(b.hex, "0101000000c0c1c2c3c4c5c6c7c8c9cacbdcc63521d2f9de7f70b0e1c382b12b3e92a39126")
        XCTAssertEqual(try openBlob(b, dataKeys: testKeys.dataKeys, purpose: .teamName), Data("Crew".utf8))
    }

    func testSealedBlobRefusesAnotherPlace() throws {
        let one = Purpose.summary(outing: "0000000000000001")
        let b = try sealBlob(Data("x".utf8), keys: testKeys, purpose: one)
        XCTAssertEqual(try openBlob(b, dataKeys: testKeys.dataKeys, purpose: one), Data("x".utf8))
        XCTAssertThrowsError(try openBlob(b, dataKeys: testKeys.dataKeys, purpose: .summary(outing: "0000000000000002")))
        XCTAssertThrowsError(try openBlob(b, dataKeys: testKeys.dataKeys, purpose: .boats))
        XCTAssertThrowsError(try openBlob(b, dataKeys: [2: dataKey00], purpose: one)) { XCTAssertEqual($0 as? FormatError, .noKey) }
        XCTAssertThrowsError(try openBlob(b, dataKeys: [1: adminKey20], purpose: one)) { XCTAssertEqual($0 as? FormatError, .refused) }
        XCTAssertThrowsError(try openBlob(b.prefix(20), dataKeys: testKeys.dataKeys, purpose: one))
    }

    func testCrewBlobRefusesAnotherOuting() throws {
        let b = try sealBlob(Data("[]".utf8), keys: testKeys, purpose: .crew(outing: "000000000000000a"))
        XCTAssertEqual(try openBlob(b, dataKeys: testKeys.dataKeys, purpose: .crew(outing: "000000000000000a")), Data("[]".utf8))
        XCTAssertThrowsError(try openBlob(b, dataKeys: testKeys.dataKeys, purpose: .crew(outing: "000000000000000b"))) {
            XCTAssertEqual($0 as? FormatError, .refused)
        }
        XCTAssertThrowsError(try openBlob(b, dataKeys: testKeys.dataKeys, purpose: .summary(outing: "000000000000000a")))
    }

    func testRandomKeys() {
        let k = TeamKeys.random()
        XCTAssertEqual(k.keyGen, 1)
        XCTAssertEqual(k.dataKey.count, 32)
        XCTAssertEqual(k.adminKey?.count, 32)
        XCTAssertNotEqual(k.dataKey, TeamKeys.random().dataKey)
        XCTAssertEqual(testKeys.dataKeys, [1: dataKey00])
    }

    func testInviteFragment() {
        XCTAssertEqual(InviteLink.fragment(keyGen: 1, dataKey: dataKey00), fragment)
        let url = URL(string: "https://svc.example/j/ABCDEFGHIJKLMNOPQRSTUV#\(fragment)")!
        XCTAssertEqual(InviteLink.parse(url), InviteLink(code: "ABCDEFGHIJKLMNOPQRSTUV", keyGen: 1, dataKey: dataKey00))
        XCTAssertEqual(InviteLink.url("https://svc.example/j/ABCDEFGHIJKLMNOPQRSTUV", keyGen: 1, dataKey: dataKey00), url)
    }

    func testInviteRefusesMalformed() {
        func frag(_ version: UInt8, _ role: UInt8, extra: Int = 0) -> String {
            var d = Data([version, role])
            d.append(u32: 1)
            d.append(dataKey00)
            if extra < 0 { d.removeLast(-extra) } else { d.append(Data(repeating: 0, count: extra)) }
            return d.base64url
        }
        let code = "ABCDEFGHIJKLMNOPQRSTUV"
        for s in ["https://svc.example/j/\(code)",
                  "https://svc.example/j/\(code)#\(frag(2, 1))",
                  "https://svc.example/j/\(code)#\(frag(1, 2))",
                  "https://svc.example/j/\(code)#\(frag(1, 1, extra: -1))",
                  "https://svc.example/j/\(code)#\(frag(1, 1, extra: 1))",
                  "https://svc.example/x/\(code)#\(fragment)",
                  "https://svc.example/j/\(code.dropLast())#\(fragment)"] {
            XCTAssertNil(InviteLink.parse(URL(string: s)!), s)
        }
    }
}
