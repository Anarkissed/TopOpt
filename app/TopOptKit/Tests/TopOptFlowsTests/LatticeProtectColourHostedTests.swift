// LatticeProtectColourHostedTests — release 29 item 1, Topology's colours on the Lattice stage. His answer of 12-09 on Topology's
// Protect colour there: "remove it"; then his 12-09: "You should see only the topology colours when the topology selections modal
// is open" (the reviewer's reading, 12-09): on Lattice Setup the faces wear ONE stage's colours — Topology's (Protect included)
// while its Topology panel is open, the Lattice stage's own (no Topology colour, no Protect) while it is closed. Topology's own
// page is unchanged (it keeps the mint-teal crosshatch on the faces Protect holds); Flexible is unchanged. Display only.
// The page records the faces it last drew in Topology's group colours (`LatticeSetupHandles.topologyTinted`), in the Protect
// colour (`protectTinted`) and in the Lattice stage's own group colours (`latticeTinted`, TopologyInLatticeNotes1122Tests): a
// hosted test cannot read the Metal view's tints.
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
            LatticeSetupHandles.topologyTinted = []
            HardwareKeyboard.override = nil
        }
        try await super.tearDown()
    }

    /// ★ On ParityTopologyShots' pad (Top: Anchor + Protect; Bottom: Anchor; Group C: the load) with one Lattice group (Protect
    /// skin: its colour) on a face Topology does not hold. Lattice Setup, its Topology panel closed: the Lattice group's colour
    /// alone — no Topology colour, no Protect. Panel open: Topology's colours, the Protect's included, and no Lattice colour.
    /// Closed again: the Lattice colour alone. The Protect stays on throughout (display only). CONTROL: Topology's page draws
    /// the Protect colour, before and after (the record is live).
    func testTheFacesWearTheOpenPanelsColours() throws {
        let (h, p, _) = try ParityTopologyShots.pad(AppBuildHost.landscape13, scenarios: false, test: self)
        let protected = p.selection.groups.filter { p.force.isProtected($0.id) }
        XCTAssertFalse(protected.isEmpty, "premise: the pad's Protect (on Top)")
        let faces = Set(protected.flatMap(\.faces))
        XCTAssertFalse(faces.isEmpty, "premise: the Protect holds faces")
        let topo = Set(p.selection.groups.flatMap(\.faces))
        let roleOnly = topo.subtracting(faces)
        XCTAssertFalse(roleOnly.isEmpty, "premise: Topology faces with a role and no Protect (Bottom, Group C)")
        h.pump(1)
        XCTAssertTrue(faces.isSubset(of: LatticeSetupHandles.protectTinted),
                      "control: Topology's page draws the Protect colour on its faces: \(LatticeSetupHandles.protectTinted.sorted())")

        p.lattice.clearLatticeType()
        p.lattice.chooseLatticeType(.structural)
        try h.pickFromMenu("capsuleMenu", "Structural", what: "the stage menu")
        h.pump(1.5)
        XCTAssertTrue(p.usesLatticeList, "premise: the Lattice stage's own list (Structural)")
        // one Lattice group, Protect skin (a colour, not a prism), on a face Topology does not hold
        let mesh = try XCTUnwrap(p.viewerMesh)
        let free = try XCTUnwrap(Set(mesh.faceIDs).subtracting(topo).sorted().first, "premise: a face Topology does not hold")
        let g = try XCTUnwrap(p.latticeStageTap(face: free, loop: [free]), "a Lattice group")
        p.lattice.skinGroups.insert(g)
        p.lattice.groupRoles[g] = .exclude
        p.latticeList.clearActive()
        h.pump(1.5)

        func closed(_ what: String) {
            XCTAssertTrue(LatticeSetupHandles.latticeTinted.contains(free),
                          "★ \(what): the Lattice group's colour: \(LatticeSetupHandles.latticeTinted.sorted())")
            XCTAssertTrue(LatticeSetupHandles.topologyTinted.isEmpty,
                          "★ \(what): no Topology colour: \(LatticeSetupHandles.topologyTinted.sorted())")
            XCTAssertTrue(LatticeSetupHandles.protectTinted.isEmpty,
                          "★ \(what): no Protect colour: \(LatticeSetupHandles.protectTinted.sorted())")
        }
        closed("Lattice Setup, Topology's panel closed")
        XCTAssertTrue(protected.allSatisfy { p.force.isProtected($0.id) }, "★ display only: Topology's Protect is still on")

        try h.tap("latticeTopologyPanelHeader", "Topology's header", settle: 1.2)
        XCTAssertTrue(faces.isSubset(of: LatticeSetupHandles.protectTinted),
                      "★ panel open: Topology's Protect colour on its faces: \(LatticeSetupHandles.protectTinted.sorted())")
        XCTAssertTrue(roleOnly.isSubset(of: LatticeSetupHandles.topologyTinted),
                      "★ panel open: Topology's group colours: \(LatticeSetupHandles.topologyTinted.sorted())")
        XCTAssertTrue(LatticeSetupHandles.latticeTinted.isEmpty,
                      "★ panel open: no Lattice colour: \(LatticeSetupHandles.latticeTinted.sorted())")

        try h.tap("latticeTopologyPanelHeader", "Topology's header again", settle: 1.2)
        closed("Topology's panel closed again")

        try h.pickFromMenu("capsuleMenu", "Topology", what: "the stage menu")
        h.pump(1.2)
        XCTAssertTrue(faces.isSubset(of: LatticeSetupHandles.protectTinted), "★ Topology's page keeps the Protect colour")
        XCTAssertTrue(roleOnly.isSubset(of: LatticeSetupHandles.topologyTinted), "★ and its group colours")
    }
}
#endif
