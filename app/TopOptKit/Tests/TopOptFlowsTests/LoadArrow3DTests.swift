// LoadArrow3DTests — track "Loads and lists" step 6 (his go 2026-11-30, plan §5): a real 3D arrow per load, in the scene; its
// tip on the load's faces for a Push (its tail there for a Pull); the primitives' handle at its free end; one arrow per load in
// the group's colour. Red control: before, the arrow was a flat 2D shaft over the scene (`controlFlatArrows` keeps it).
import XCTest
import simd
import TopOptKit
import TopOptDesign
@testable import TopOptFlows

@MainActor
final class LoadArrow3DTests: XCTestCase {

    /// The 10 mm slab of SeveralLoadsTests: face 0 its top (+z), 1 its bottom, 2 a side (+x). Gravity −z.
    private func project() -> ProjectModel {
        var v: [Float] = []
        func V(_ x: Float, _ y: Float, _ z: Float) { v += [x, y, z] }
        V(0, 0, 10); V(10, 0, 10); V(10, 10, 10); V(0, 10, 10)
        V(0, 0, 0); V(0, 10, 0); V(10, 10, 0); V(10, 0, 0)
        V(10, 0, 0); V(10, 10, 0); V(10, 10, 10); V(10, 0, 10)
        let p = ProjectModel(id: UUID(), name: "Slab", material: "PLA", process: .fdm, importedFile: nil, importedMesh: nil)
        p.viewerMesh = ViewerMesh(vertices: v, indices: [0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 8, 9, 10, 8, 10, 11], faceIDs: [0, 0, 1, 1, 2, 2])
        p.force.setGravity(direction: SIMD3(0, 0, -1))
        return p
    }

    /// The shaft and cone: only the faces looking at the camera, lit from it in the group's colour, the farther piece first.
    func testTheArrowIsASolidLitForItsCamera() {
        let a = LoadArrow3D(anchor: SIMD3(0, 0, 10), direction: SIMD3(0, 0, -1), tipAtAnchor: true, length: 20,
                            colour: RGBA(255, 127.5, 0))
        XCTAssertEqual(a.tip, SIMD3(0, 0, 10), "★ a Push: its tip on the faces")
        XCTAssertEqual(a.tail, SIMD3(0, 0, 30))
        XCTAssertEqual(a.freeEnd, a.tail, "the handle's end: the tail")
        let side = a.faces(toCamera: SIMD3(1, 0, 0))
        XCTAssertEqual(side.count % 7, 0)
        let tris = side.count / 21
        XCTAssertGreaterThan(tris, 0)
        XCTAssertLessThan(tris, LoadArrow3D.sides * 5, "★ the faces looking away are not drawn")
        for i in stride(from: 0, to: side.count, by: 7) {
            XCTAssertLessThanOrEqual(side[i + 3], 1.0001); XCTAssertLessThanOrEqual(side[i + 4], 0.5001)
            XCTAssertEqual(side[i + 5], 0, accuracy: 1e-6, "lit in its colour")
            XCTAssertEqual(side[i + 6], 1, "solid")
        }
        // from the tip's side the cone is nearer: it comes last (drawn over the shaft)
        let below = a.faces(toCamera: SIMD3(0, 0.3, -1))
        let lastZ = below[below.count - 7 + 2]
        XCTAssertLessThan(lastZ, a.tip.z + a.headLength - 1e-3, "★ the nearer piece (the cone, ending on its tip) is drawn last")
        XCTAssertTrue(LoadArrow3D(anchor: .zero, direction: .zero, tipAtAnchor: true, length: 5, colour: RGBA(255, 255, 255))
            .faces(toCamera: SIMD3(0, 0, 1)).isEmpty, "no direction: nothing drawn")
        let pull = LoadArrow3D(anchor: SIMD3(0, 0, 10), direction: SIMD3(0, 0, 1), tipAtAnchor: false, length: 20,
                               colour: RGBA(255, 255, 255))
        XCTAssertEqual(pull.tail, SIMD3(0, 0, 10), "★ a Pull: its tail on the faces")
        XCTAssertEqual(pull.freeEnd, pull.tip)
    }

    /// ★ One arrow per load, from the middle of the faces, in the group's colour, each pointing where the job sends it.
    func testEachLoadHasItsArrowPointingWhereTheJobSendsIt() throws {
        let p = project()
        let g = p.selection.addGroup()
        p.selection.pickFaces([2])
        p.force.makeLoad(g)
        p.force.setDirection(g, .push)
        let e = try XCTUnwrap(p.force.addExtraLoad(g))   // Gravity
        let group = try XCTUnwrap(p.selection.groups.first)
        let arrows = p.loadArrows3D([group])
        XCTAssertEqual(arrows.count, 2, "★ one arrow per load")
        XCTAssertEqual(arrows[0].load.load, nil); XCTAssertEqual(arrows[1].load.load, e)
        for (i, a) in arrows.enumerated() {
            XCTAssertEqual(a.arrow.anchor, try XCTUnwrap(p.loadAnchorModel(group)), "from the middle of the faces")
            // ★ round 3 (his "different coloured shafts"): the first in the group's colour, each further load its own shade of it
            XCTAssertEqual(a.arrow.colour, LoadArrowLayout.shade(group.color, index: i), "★ the group's colour, its own shade")
        }
        XCTAssertEqual(arrows[0].arrow.colour, group.color, "★ the first: the group's colour")
        XCTAssertNotEqual(arrows[1].arrow.colour, group.color, "★ the second: its own shade")
        XCTAssertEqual(arrows[0].arrow.direction, SIMD3(-1, 0, 0), "the push, into the side")
        XCTAssertTrue(arrows[0].arrow.tipAtAnchor, "★ its tip on the faces")
        XCTAssertEqual(arrows[1].arrow.direction, SIMD3(0, 0, -1), "the weight, along gravity")
        // its direction is the job's: aimed, the arrow turns with the vector
        p.force.setAim(g, .axis(1))
        let turned = try XCTUnwrap(p.loadArrows3D([group]).first).arrow.direction
        XCTAssertEqual(turned, SIMD3(0, -1, 0))
        // a Pull: the tail on the faces
        p.force.setDirection(g, .pull)
        XCTAssertFalse(try XCTUnwrap(p.loadArrows3D([group]).first).arrow.tipAtAnchor)
        // setLoadAim writes the force direction back in the Push sense (a Pull turns it round)
        let pullLoad = try XCTUnwrap(p.loads(of: group).first)
        p.setLoadAim(pullLoad, force: SIMD3(0, 0, 1))
        XCTAssertEqual(p.force.aim(for: g), .vector(SIMD3(0, 0, -1)))
        guard case .vector(let f)? = p.loadDirection(for: g) else { return XCTFail("a vector") }
        XCTAssertEqual(simd_normalize(f - SIMD3<Float>(0, 0, -1) * Float(ForceModel.defaultWeightKg * ForceModel.gravityAccel)).z, 1,
                       accuracy: 1e-4, "★ the pull's force points where it was aimed")
    }

    /// The scene draws them: the workspace hands the arrows to the 3D view, the flat shafts are the red control only, and each
    /// Push / Pull load's handle is the primitives' round handle.
    func testTheWorkspaceDrawsThemInTheScene() throws {
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<3 { u.deleteLastPathComponent() }
        let ws = try String(contentsOf: u.appendingPathComponent("Sources/TopOptFlows/WorkspacePlaceholder.swift"), encoding: .utf8)
        XCTAssertTrue(ws.contains(".loadArrows(loadArrowFaces)"), "★ in the scene")
        XCTAssertTrue(ws.contains("guard Self.controlFlatArrows, let mesh = viewerMesh"), "★ the flat shafts: the red control only")
        // ★ release 30 (his 12-09: "The rotation icon should not exist"): no round handle on the arrow; every load's arrow takes a
        // touch and wears its tag, the picked Aim load its gizmo and wizard button, the picked load its "+"
        XCTAssertFalse(ws.contains("aimHandle(g, l, arrow: arrow, proj: proj)"), "★ the rotate handle is gone")
        XCTAssertTrue(ws.contains("LoadArrowTag(letter: s.letter, colour: s.arrow.colour, solid: !s.ghost)"), "★ the picked load's tag")
        XCTAssertTrue(ws.contains("            if s.picked {\n                Button { if !aimPopups.holdJustEnded { pickLoad(s.load) } } label: {\n                    LoadArrowTag("),
                      "★ round 3: a tag on the picked load only (no tags on ghosts)")
        XCTAssertTrue(ws.contains("addLoadOnArrow(g, at: slots.plus)"), "★ the + by the arrow")
        let mv = try String(contentsOf: u.appendingPathComponent("Sources/TopOptFlows/MetalMeshView.swift"), encoding: .utf8)
        XCTAssertTrue(mv.contains("encodeVolume(enc: enc, mvp: uniforms.mvp, faceBuffer: loadArrowFaceBuffer"), "★ drawn depth-tested")
    }
}
