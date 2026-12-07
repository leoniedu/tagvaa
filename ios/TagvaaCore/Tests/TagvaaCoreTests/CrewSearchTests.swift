import XCTest
@testable import TagvaaCore

final class CrewSearchTests: XCTestCase {
    let members = ["u1": "José Antônio", "u2": "Ana Paula Silva", "u3": "Mariana", "u4": "Bia", "u5": "Ana Clara"]

    func testMatchesAnyWordIgnoringCaseAndAccents() {
        XCTAssertEqual(crewSuggestions("anto", members: members, aboard: [], recentCrews: []), ["u1"])
        XCTAssertEqual(crewSuggestions("JOSE", members: members, aboard: [], recentCrews: []), ["u1"])
        XCTAssertEqual(crewSuggestions("sil", members: members, aboard: [], recentCrews: []), ["u2"])
        XCTAssertEqual(crewSuggestions("ana", members: members, aboard: [], recentCrews: []), ["u5", "u2"])
        XCTAssertEqual(crewSuggestions("ana sil", members: members, aboard: [], recentCrews: []), ["u2"])
        XCTAssertEqual(crewSuggestions("  bia ", members: members, aboard: [], recentCrews: []), ["u4"])
        XCTAssertEqual(crewSuggestions("xyz", members: members, aboard: [], recentCrews: []), [])
    }

    func testUsualPaddlersComeFirst() {
        let recent = [["u4", "u3"], ["u3"], ["u3", "u3"], ["gone"]]
        XCTAssertEqual(crewSuggestions("", members: members, aboard: [], recentCrews: recent), ["u3", "u4", "u5", "u2", "u1"])
        XCTAssertEqual(crewSuggestions("a", members: members, aboard: [], recentCrews: [["u2"]]), ["u2", "u5", "u1"])
    }

    func testLeavesOutWhoIsAboard() {
        XCTAssertEqual(crewSuggestions("ana", members: members, aboard: ["u5"], recentCrews: []), ["u2"])
        XCTAssertEqual(crewSuggestions("", members: ["u1": "José"], aboard: ["u1"], recentCrews: []), [])
    }
}
