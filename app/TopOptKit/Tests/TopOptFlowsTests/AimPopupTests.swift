// AimPopupTests — track "Loads and lists" step 7 (his go 2026-11-30, plan §6): the aim pop-up. "for the 2D view, make it a
// pop-up that fills most of the screen, with a ghost outline of the actual 3d model"; "There should be detents at every 45°";
// "I think having the *option* to switch to a second side view is a good call". The geometry headless here; the pop-up on his
// pad (it opens when the load is made a Push, Other side, Done and the gizmo) in LoadDirectionHostedTests.
// Red control: before, there was no pop-up (the aim was the menu and the arrow's 15° handle only).
import XCTest
import simd
import TopOptKit
@testable import TopOptFlows

final class AimPopupTests: XCTestCase {

    func testDetentsEvery45Degrees() {
        XCTAssertEqual(AimPopupMath.detent(44), 45, "★ near a detent: it clicks into place")
        XCTAssertEqual(AimPopupMath.detent(-41), -45)
        XCTAssertEqual(AimPopupMath.detent(87), 90)
        XCTAssertEqual(AimPopupMath.detent(30), 30, "★ free between")
        XCTAssertEqual(AimPopupMath.detent(97), 97)
    }

    /// The first side looks across the load (straight in from the top: a side view); "Other side" is it turned 90° about the
    /// load; both see the load's direction in their plane.
    func testTheSidesLookAcrossTheLoad() {
        let d = SIMD3<Float>(0, 0, -1)
        let up = SIMD3<Float>(0, 0, 1)
        let a = AimPopupMath.firstSide(load: d, up: up) { _ in 0 }
        XCTAssertEqual(abs(simd_dot(a.look, d)), 0, accuracy: 1e-6, "★ across the load")
        XCTAssertEqual(a.look, SIMD3(0, -1, 0), "ties: the front view")
        XCTAssertEqual(a.up, up, "the part's up is up")
        let b = AimPopupMath.otherSide(a, around: d, up: up)
        XCTAssertEqual(abs(simd_dot(b.look, a.look)), 0, accuracy: 1e-5, "★ a quarter round")
        XCTAssertEqual(abs(simd_dot(b.look, d)), 0, accuracy: 1e-5, "still across the load")
        // a view that sees the faces better wins a tie
        let seen = AimPopupMath.firstSide(load: d, up: up) { $0 == SIMD3(1, 0, 0) ? 1 : 0 }
        XCTAssertEqual(seen.look, SIMD3(1, 0, 0), "★ the side that sees its faces")
        // a sideways load: never a view along it
        let x = AimPopupMath.firstSide(load: SIMD3(1, 0, 0), up: up) { _ in 0 }
        XCTAssertEqual(abs(simd_dot(x.look, SIMD3(1, 0, 0))), 0, accuracy: 1e-6)
    }

    /// ★ The handle aims in the side's plane, clicking every 45°, and keeps what lies along the look — so the two sides set the
    /// full 3D direction between them.
    func testTheTwoSidesSetTheDirectionIn3D() throws {
        let up = SIMD3<Float>(0, 0, 1)
        let d0 = SIMD3<Float>(0, 0, -1)   // straight into the top
        let a = AimPopupMath.firstSide(load: d0, up: up) { _ in 0 }
        let anchor = SIMD2<Float>(0, 0)
        // a Push (tip on the faces): the handle up and to the left, 1° off the diagonal → the force down-right at 45°
        let h = SIMD2<Float>(-cos(46 * .pi / 180), sin(46 * .pi / 180)) * 10
        let d1 = try XCTUnwrap(AimPopupMath.aimed(current: d0, side: a, handle: h, anchor: anchor, tipAtAnchor: true))
        XCTAssertEqual(AimPopupMath.screenAngle(d1, side: a).deg, -45, accuracy: 1e-3, "★ onto the 45° detent")
        XCTAssertEqual(simd_dot(d1, a.look), 0, accuracy: 1e-5, "nothing along the look (there was none)")
        // the other side: its look lies along a's plane, so d1 has a part along it, kept; the handle sets the rest
        let b = AimPopupMath.otherSide(a, around: d0, up: up)
        let kept = simd_dot(d1, b.look)
        XCTAssertGreaterThan(abs(kept), 0.5, "premise: the first side's aim lies across the second")
        let d2 = try XCTUnwrap(AimPopupMath.aimed(current: d1, side: b, handle: SIMD2(-10, 3), anchor: anchor, tipAtAnchor: true))
        XCTAssertEqual(simd_dot(d2, b.look), kept, accuracy: 1e-5, "★ what lies along the look is kept")
        XCTAssertEqual(simd_length(d2), 1, accuracy: 1e-5)
        XCTAssertTrue(abs(d2.x) > 0.05 && abs(d2.y) > 0.05 && abs(d2.z) > 0.05, "★ a direction in full 3D: \(d2)")
        // a Pull (tail on the faces): the force points from the anchor to the handle
        let pull = try XCTUnwrap(AimPopupMath.aimed(current: d0, side: a, handle: SIMD2(0, 10), anchor: anchor, tipAtAnchor: false))
        XCTAssertEqual(simd_dot(pull, a.up), 1, accuracy: 1e-5)
    }

    /// The ghost outline: the part's edges, not its triangles' (a cube: its 12 edges; the faces' diagonals are not drawn).
    func testTheGhostOutlineIsThePartsEdges() {
        var v: [Float] = [], idx: [Int32] = [], ids: [Int32] = []
        let c: [SIMD3<Float>] = [SIMD3(0, 0, 0), SIMD3(1, 0, 0), SIMD3(1, 1, 0), SIMD3(0, 1, 0),
                                 SIMD3(0, 0, 1), SIMD3(1, 0, 1), SIMD3(1, 1, 1), SIMD3(0, 1, 1)]
        let quads = [[0, 3, 2, 1], [4, 5, 6, 7], [0, 1, 5, 4], [2, 3, 7, 6], [1, 2, 6, 5], [0, 4, 7, 3]]
        for (f, q) in quads.enumerated() {   // each face its own corners, as a STEP tessellation gives them
            let base = Int32(v.count / 3)
            for k in q { v += [c[k].x, c[k].y, c[k].z] }
            idx += [base, base + 1, base + 2, base, base + 2, base + 3]
            ids += [Int32(f), Int32(f)]
        }
        let mesh = ViewerMesh(vertices: v, indices: idx, faceIDs: ids)
        let side = AimSide(look: SIMD3(0, -1, 0), preferredUp: SIMD3(0, 0, 1))
        XCTAssertEqual(AimPopupMath.outline(mesh, side: side).count, 12, "★ the cube's 12 edges")
        XCTAssertEqual(AimPopupMath.faceTriangles(mesh, faces: [1], side: side).count, 2, "the load's face, highlighted")
        XCTAssertGreaterThan(AimPopupMath.seen(mesh, faces: [1], look: SIMD3(0, 0, -1)),
                             AimPopupMath.seen(mesh, faces: [0], look: SIMD3(0, 0, -1)), "★ the top is seen from above, the bottom is not")
    }
}
