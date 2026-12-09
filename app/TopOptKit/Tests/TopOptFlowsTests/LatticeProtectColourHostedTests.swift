// LatticeProtectColourHostedTests — release 29 item 1, his answer of 12-09 on Topology's Protect colour on the Lattice stage:
// "remove it". Display only: Topology's page keeps the mint-teal crosshatch on the faces Protect holds; the Lattice stage (Lattice
// Setup, its Topology panel) and its preview draw none — the Lattice stage reads only Topology's loads and anchors.
// The page records the faces it last drew in the Protect colour (`LatticeSetupHandles.protectTinted`: a hosted test cannot read
// the Metal view's tints), as it records the Lattice stage's own group colours (`latticeTinted`, TopologyInLatticeNotes1122Tests).
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class LatticeProtectColourHostedTests: XCTestCase {

    override func setUp() async throws {
        try await super.setUp()
        await MainActor.run {
            LatticeSetupHandles.recordLive = true
            HardwareKeyboard.override = false
        }
    }

    override func tearDown() async throws {
        await MainActor.run {
            LatticeSetupHandles.recordLive = false
            LatticeSetupHandles.protectTinted = []
            LatticeSetupHandles.latticeTinted = []
            HardwareKeyboard.override = nil
        }
        try await super.tearDown()
    }

    /// ★ "remove it": on ParityTopologyShots' pad (its second hold carries the Protect), Topology's page draws the Protect colour
    /// on the Protect's faces; Lattice Setup, and its Topology panel, draw it on none — the Protect still on (display only);
    /// back on Topology, the colour is back. CONTROL: Topology's page draws it (the record is live).
    func testNoProtectColourIsDrawnOnTheLatticeStage() throws {
        let (h, p, _) = try ParityTopologyShots.pad(AppBuildHost.landscape13, scenarios: false, test: self)
        let protected = p.selection.groups.filter { p.force.isProtected($0.id) }
        XCTAssertFalse(protected.isEmpty, "premise: the pad's Protect (Group D)")
        let faces = Set(protected.flatMap(\.faces))
        XCTAssertFalse(faces.isEmpty, "premise: the Protect holds faces")
        h.pump(1)
        XCTAssertTrue(faces.isSubset(of: LatticeSetupHandles.protectTinted),
                      "control: Topology's page draws the Protect colour on its faces: \(LatticeSetupHandles.protectTinted.sorted())")

        p.lattice.clearLatticeType()
        p.lattice.chooseLatticeType(.structural)
        try h.pickFromMenu("capsuleMenu", "Structural", what: "the stage menu")
        h.pump(1.5)
        XCTAssertTrue(p.usesLatticeList, "premise: the Lattice stage's own list (Structural)")
        XCTAssertTrue(LatticeSetupHandles.protectTinted.isEmpty,
                      "★ Lattice Setup draws no Protect colour: \(LatticeSetupHandles.protectTinted.sorted())")
        XCTAssertTrue(protected.allSatisfy { p.force.isProtected($0.id) }, "★ display only: Topology's Protect is still on")

        try h.tap("latticeTopologyPanelHeader", "Topology's header", settle: 1.2)
        XCTAssertTrue(LatticeSetupHandles.protectTinted.isEmpty,
                      "★ nor its Topology panel (the Lattice stage): \(LatticeSetupHandles.protectTinted.sorted())")
        try h.tap("latticeTopologyPanelHeader", "Topology's header again", settle: 1.2)

        try h.pickFromMenu("capsuleMenu", "Topology", what: "the stage menu")
        h.pump(1.2)
        XCTAssertTrue(faces.isSubset(of: LatticeSetupHandles.protectTinted), "★ Topology's page keeps the Protect colour")
    }
}
#endif
