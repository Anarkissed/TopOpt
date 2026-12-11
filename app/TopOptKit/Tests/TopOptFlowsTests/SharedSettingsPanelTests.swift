// SharedSettingsPanelTests — release 28 (362, 2026-11-30): the corner's Settings panel is SHARED by the Topology and Lattice
// stages. The TO Settings page moved Quality, Plastic, Generative, Safety margin, Plate and Calm surface off it (and the Design
// box to Selections) — on Topology, which is the stage he named. The Lattice stage's panel keeps release 27's rows.
// Red control (`TopologySetupRow.controlPanelDropsEverywhere`): the merged panel dropped them on the Lattice stage too.
import XCTest
@testable import TopOptFlows

final class SharedSettingsPanelTests: XCTestCase {

    override func tearDown() { TopologySetupRow.controlPanelDropsEverywhere = false; super.tearDown() }

    func testOnlyTopologysPanelLosesThePageRows() throws {
        TopologySetupRow.controlPanelDropsEverywhere = true
        let red = TopologySetupRow.visible(protectCount: 0, isStep: false, designBoxDrawn: false, strengthen: true, topologyStage: false)
        XCTAssertFalse(red.contains(.quality), "the control: the Lattice stage lost Quality")
        TopologySetupRow.controlPanelDropsEverywhere = false
        let lattice = TopologySetupRow.visible(protectCount: 0, isStep: false, designBoxDrawn: false, strengthen: true,
                                               topologyStage: false)
        XCTAssertEqual(lattice.map(\.title), ["Quality", "Plate", "Gravity", "Runs on", "Units", "Plastic", "Generative",
                                              "Calm surface", "Print parameters", "Material"], "★ the Lattice stage: release 27's rows")
        XCTAssertTrue(TopologySetupRow.visible(protectCount: 0, isStep: false, designBoxDrawn: true, topologyStage: false)
            .contains(.designBox), "★ and its Design box where the stage draws it")
        let topology = TopologySetupRow.visible(protectCount: 0, isStep: false, designBoxDrawn: true, strengthen: true)
        XCTAssertEqual(topology.map(\.title), ["Gravity", "Runs on", "Units", "Print parameters", "Material"],
                       "★ Topology's panel: the page rows left it (his ruling)")
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<3 { u.deleteLastPathComponent() }
        let ws = try String(contentsOf: u.appendingPathComponent("Sources/TopOptFlows/WorkspacePlaceholder.swift"), encoding: .utf8)
        XCTAssertTrue(ws.contains("topologyStage: stage == .topology)"), "★ the panel is told its stage")
    }
}
