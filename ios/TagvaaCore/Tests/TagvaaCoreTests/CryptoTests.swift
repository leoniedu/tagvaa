import Foundation
import XCTest
@testable import TagvaaCore

final class CryptoTests: XCTestCase {
    let challenge = bytes(0xa0...0xaf)
    let phoneNonce = bytes(0xb0...0xbf)

    func testRFC8439() throws {
        let text = Data("Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.".utf8)
        let s = try chachaSeal(key: bytes(0x80...0x9f), nonce: Data(hex: "070000004041424344454647")!,
                               plaintext: text, aad: Data(hex: "50515253c0c1c2c3c4c5c6c7")!)
        XCTAssertEqual(s.suffix(16).hex, "1ae10b594f09e26a7e902ecbd0600691")
        XCTAssertEqual(s.prefix(16).hex, "d31a8d34648e60db7b86afbc53ef7ec2")
        XCTAssertEqual(try chachaOpen(key: bytes(0x80...0x9f), nonce: Data(hex: "070000004041424344454647")!,
                                      sealed: s, aad: Data(hex: "50515253c0c1c2c3c4c5c6c7")!), text)
    }

    func testDerivedKeys() {
        XCTAssertEqual(derive(dataKey00, Info.outing).hex, "a7a9e4474c15bc48461115347c3e8dd4c220adb84743754260b21b649784dcfe")
        XCTAssertEqual(derive(dataKey00, Info.auth).hex, "f1b0901178443c707ebd35427fce7da4cd5b018db1fca58f8807befd8d131ad5")
        XCTAssertEqual(derive(adminKey20, Info.admin).hex, "3d3a1817cd7261c9a4f18c2fe10d3ea855f0aec665a01de7edddf3d105a806ab")
        XCTAssertEqual(derive(adminKey20, Info.rekey).hex, "2c8e9800beda74103a5a3d05b4ad1335aafda93b36ff8a343392cd601ad46842")
    }

    func testAuthMACs() {
        XCTAssertEqual(authMAC(key: derive(dataKey00, Info.auth), challenge: challenge, phoneNonce: phoneNonce, role: .data).hex,
                       "a19d5e63f6e6a567a0aeee5e3a21d7d9617e3ebd7ac94b7d3542705b85009df5")
        XCTAssertEqual(authMAC(key: derive(adminKey20, Info.admin), challenge: challenge, phoneNonce: phoneNonce, role: .admin).hex,
                       "aa8d5ffe202f74c16021ce3cfb980d3effafd916f251db8ab92856fbe7feb7ab")
    }

    func testClaim() throws {
        let alice = Data(hex: "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a")!
        let bobPub = Data(hex: "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f")!
        XCTAssertEqual(try phonePublicKey(alice).hex, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a")
        XCTAssertEqual(try claimSealed(phoneSecret: alice, tagPublic: bobPub, keys: testKeys).hex,
                       "7615be6432889f5c58e4c3d75f16ef8798e0e01aff6b5541ce6161653679c9fc8e13d0317ef712b2de7b2abf82e2418"
                       + "3c7a5070cd8582e5e416a27b855f122c0cf2d0e6fc3032d13b77a1fe6c19f45e709a3b564")
    }

    func testDataHelpers() {
        var d = Data([0xff])
        d.append(u16: 0x0201)
        d.append(u32: 0x06050403)
        d.append(u64: 0x0e0d0c0b0a090807)
        let slice = d.dropFirst()
        XCTAssertEqual(slice.u16(0), 0x0201)
        XCTAssertEqual(slice.u32(2), 0x06050403)
        XCTAssertEqual(slice.u64(6), 0x0e0d0c0b0a090807)
        XCTAssertEqual(Data([0xfe, 0xff, 0xff, 0xff]).i32(0), -2)
        XCTAssertEqual(Data(hex: "00ff10"), Data([0, 255, 16]))
        XCTAssertNil(Data(hex: "0g"))
        XCTAssertNil(Data(hex: "abc"))
        XCTAssertEqual(Data([0xfb, 0xff]).base64url, "-_8")
        XCTAssertEqual(Data(base64url: "-_8"), Data([0xfb, 0xff]))
    }
}
