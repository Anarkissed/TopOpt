import XCTest
@testable import TopOptFlows

/// ★ Track "Loads and lists" step 2 (his go 2026-11-30, plan §2): "Show it" on a load that has no direction (or an empty
/// piece, or lost faces) opens the scenario the group belongs to before it picks the group. Before, it picked a group of a
/// scenario that was not open: nothing showed. Red control: on the old code `scenarioToShow` did not exist and
/// `fixTopologyBlock` never opened a scenario for these blocks.
final class ShowItScenarioTests: XCTestCase {

    func testShowItOpensTheGroupsScenario() {
        var f = ForceModel()
        let first = UUID()
        f.makeLoad(first)                       // Scenario 1's load
        let s2 = f.addScenario()                // Scenario 2 is open
        let second = UUID()
        f.makeLoad(second)                      // Scenario 2's load
        XCTAssertEqual(f.activeScenarioID, s2)
        let s1 = f.scenarioList[0].id
        XCTAssertEqual(f.scenarioToShow(first), s1, "★ Scenario 1's load: Scenario 1 opens")
        XCTAssertNil(f.scenarioToShow(second), "its own scenario is open already")
        f.openScenario(s1)
        XCTAssertEqual(f.scenarioToShow(second), s2, "★ Scenario 2's load: Scenario 2 opens")
        // a shared anchor shows in every scenario: nothing to open
        let anchor = UUID()
        f.makeAnchor(anchor)
        XCTAssertNil(f.scenarioToShow(anchor))
        // one scenario: nothing to open
        var one = ForceModel()
        let g = UUID(); one.makeLoad(g)
        XCTAssertNil(one.scenarioToShow(g))
    }

    /// The block's one tap opens it before it picks the group (source: the call sits before `setActive`).
    func testFixTopologyBlockOpensTheScenarioBeforeItPicks() throws {
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<3 { u.deleteLastPathComponent() }
        let ws = try String(contentsOf: u.appendingPathComponent("Sources/TopOptFlows/WorkspacePlaceholder.swift"), encoding: .utf8)
        let block = try XCTUnwrap(ws.range(of: "case .noDirection(let g, _), .emptyPiece(let g), .lostFaces(let g, _):"))
        let tail = ws[block.upperBound...]
        let open = try XCTUnwrap(tail.range(of: "if let s = force.scenarioToShow(g) { force.openScenario(s) }"))
        let pick = try XCTUnwrap(tail.range(of: "selection.setActive(g)"))
        XCTAssertLessThan(open.lowerBound, pick.lowerBound, "★ the scenario opens first")
    }
}
