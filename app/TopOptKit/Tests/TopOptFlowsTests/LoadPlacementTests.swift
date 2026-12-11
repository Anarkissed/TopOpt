// LoadPlacementTests — release 30, the load placement rework (his 12-09 notes on screenshots 1–5, his answers of 12-10; plan
// agent-scratch/load-review-1209/plan/load-placement-plan.md "Tests"). The pure parts headless: the arrows' screen size and
// cascade, a touch on them, the wizard button's place at 8 camera angles, the notches (1 mm, 0.05 in, 15°), the wizard's views,
// gap and zoom, the fields against the drag, and the job's bytes. The screens themselves in LoadPlacementHostedTests.
// Red control: before release 30 an arrow was capped at 74 pt and only the selected group's showed, there was no move off the
// faces (no `point_offset_mm` in any job), and no tag, ghost, wizard button or always-on gizmo.
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import simd
import TopOptKit
import TopOptDesign
@testable import TopOptFlows

@MainActor
final class LoadPlacementTests: XCTestCase {

    /// The 10 mm slab of SeveralLoadsTests: face 0 its top (+z), face 1 its bottom (−z), face 2 a side (+x). Gravity −z.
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

    private func load(_ p: ProjectModel, _ faces: [FaceID], _ d: LoadDirection, kg: Double = 5) -> UUID {
        let g = p.selection.addGroup()
        p.selection.pickFaces(faces)
        p.force.makeLoad(g)
        p.force.setDirection(g, d)
        p.force.setWeight(g, kg: kg)
        return g
    }

    private let size = CGSize(width: 1000, height: 800)

    /// A camera round the slab: `az` about the world's +Y, `el` up from level.
    private func camera(distance: Float = 60, az: Float = 0, el: Float = 0) -> CameraProjection {
        CameraProjection(camera: OrbitCamera(target: SIMD3(5, 5, 5), distance: distance, azimuth: az, elevation: el), viewportSize: size)
    }

    /// The layout as the workspace makes it (no settle).
    private func screens(_ p: ProjectModel, picked: String?, presented: String? = nil, _ proj: CameraProjection) -> [LoadArrowScreen] {
        var items: [(load: GroupLoad, arrow: LoadArrow3D, letter: String, name: String)] = []
        for g in p.selection.groups where p.force.kind(for: g.id).isLoad {
            let ls = p.loads(of: g)
            for a in p.loadArrows3D([g]) {
                let i = ls.firstIndex { $0.id == a.load.id } ?? 0
                items.append((a.load, a.arrow, LoadArrowLayout.letter(groupName: g.name, loadIndex: i), g.name))
            }
        }
        return LoadArrowLayout.layout(items, picked: picked, presented: presented, viewHeight: size.height) { proj.project($0) }
    }

    private func dist(_ a: CGPoint, _ b: CGPoint) -> CGFloat { hypot(a.x - b.x, a.y - b.y) }

    // MARK: arrows

    /// ★ "The arrow should be a lot bigger": a sixth of the view's height at any zoom, its tip on its true point.
    func testArrowsKeepOneScreenSizeAndTheirTipOnTheirPoint() throws {
        let p = project()
        let g = load(p, [2], .push)
        p.force.setAim(g, .axis(1))   // along −Y: square to a level camera
        for d: Float in [30, 60, 240] {
            let proj = camera(distance: d)
            let s = try XCTUnwrap(screens(p, picked: g.uuidString, proj).first)
            XCTAssertEqual(dist(s.anchorPt, s.freePt), size.height / 6, accuracy: size.height / 6 * 0.04,
                           "★ one size on screen, at distance \(d)")
            XCTAssertEqual(s.arrow.tip, s.arrow.anchor, "★ a Push: its tip on the point")
            let truePoint = try XCTUnwrap(proj.project(try XCTUnwrap(p.loadAnchorModel(try XCTUnwrap(p.selection.groups.first)))))
            XCTAssertEqual(dist(s.anchorPt, truePoint), 0, accuracy: 0.01, "★ the tip on its true point")
            XCTAssertEqual(s.letter, "A", "★ its group's letter")
            XCTAssertFalse(s.ghost, "the picked one is solid")
        }
        // thicker than before (0.045 of the length)
        let a = LoadArrow3D(anchor: .zero, direction: SIMD3(0, 0, -1), tipAtAnchor: true, length: 100, colour: RGBA(255, 0, 0))
        XCTAssertEqual(a.shaftRadius, 6, accuracy: 1e-4, "★ a thicker shaft")
        XCTAssertEqual(LoadArrowLayout.letter(groupName: "Group C", loadIndex: 1), "C2", "a further load: its number")
        XCTAssertEqual(LoadArrowLayout.letter(groupName: "Top", loadIndex: 0), "T")
    }

    /// ★ His design (12-10): piled arrows cascade — each ghost drawn longer, its tag back along its line, a finger apart — and
    /// every tip stays on its own true point. A ghost is see-through and glows; the picked arrow paints last.
    func testPiledGhostsCascadeAFingerApart() throws {
        let p = project()
        let g = load(p, [0], .push)
        p.force.setAim(g, .axis(1))
        for _ in 0..<3 {
            let e = try XCTUnwrap(p.force.addExtraLoad(g))
            p.force.setExtraDirection(g, e, .push)
            p.force.setExtraAim(g, e, .axis(1))   // all four on one spot, one way: a pile
        }
        let proj = camera()
        let all = screens(p, picked: g.uuidString, proj)
        XCTAssertEqual(all.count, 4)
        for i in all.indices { for j in all.indices where j > i {
            XCTAssertGreaterThanOrEqual(dist(all[i].tag, all[j].tag), LoadArrowLayout.touch - 0.01, "★ tags a finger apart")
        } }
        let spot = all[0].anchorPt
        for s in all { XCTAssertEqual(dist(s.anchorPt, spot), 0, accuracy: 0.01, "★ every tip on the true point") }
        XCTAssertEqual(all.filter(\.ghost).count, 3, "★ the others are ghosts")
        let picked = try XCTUnwrap(all.first { $0.picked })
        for s in all where s.ghost { XCTAssertGreaterThan(s.arrow.length, picked.arrow.length, "★ a ghost is drawn longer") }
        // a ghost's faces: its glow first, then its see-through body
        var ghost = all[1].arrow; ghost.ghost = true
        let f = ghost.faces(toCamera: SIMD3(1, 0, 0))
        let alphas = Set(stride(from: 6, to: f.count, by: 7).map { f[$0] })
        XCTAssertTrue(alphas.contains(LoadArrow3D.ghostOpacity), "★ see-through")
        XCTAssertTrue(alphas.contains { $0 < 0.2 }, "★ a soft glow")
        XCTAssertFalse(alphas.contains(1), "nothing solid")
        let mixed = LoadArrow3D.faces([picked.arrow, ghost], toCamera: SIMD3(1, 0, 0))
        XCTAssertEqual(mixed.last, 1, "★ the picked arrow paints over the ghosts")
        // the presented one (under the hold list's highlight) lifts along its own line and is solid; its tip stays
        let lifted = screens(p, picked: g.uuidString, presented: all[2].id, proj)
        let l = try XCTUnwrap(lifted.first { $0.id == all[2].id })
        XCTAssertFalse(l.ghost, "★ presented: solid")
        XCTAssertGreaterThan(dist(l.tag, l.anchorPt), dist(all[2].tag, all[2].anchorPt) + LoadArrowLayout.liftPoints - 1, "★ lifted")
        XCTAssertEqual(dist(l.anchorPt, spot), 0, accuracy: 0.01, "its tip still on the point")
    }

    /// ★ "Tap a ghost (shaft or tag) to pick it"; "Tap-and-hold on a pile shows a small scroll list of the loads there".
    func testATouchPicksAGhostAndAHoldListsThePile() throws {
        let p = project()
        let a = load(p, [0], .push)
        p.force.setAim(a, .axis(1))
        let e = try XCTUnwrap(p.force.addExtraLoad(a))
        p.force.setExtraDirection(a, e, .push); p.force.setExtraAim(a, e, .axis(1))
        p.selection.clearActive()
        let b = load(p, [2], .push)   // a load elsewhere
        let proj = camera(az: 0.4, el: 0.3)
        let all = screens(p, picked: a.uuidString, proj)
        let ghost = try XCTUnwrap(all.first { $0.load.load == e })
        XCTAssertEqual(LoadArrowLayout.hits(ghost.tag, in: all).first?.id, ghost.id, "★ a tap on a ghost's tag picks it")
        let pile = LoadArrowLayout.pile(at: ghost.tag, in: all)
        XCTAssertEqual(Set(pile.map(\.id)), Set([a.uuidString, ghost.id]), "★ the pile: the loads on that spot, not b's")
        XCTAssertEqual(pile.first?.id, a.uuidString, "cascade order: the shortest first")
        XCTAssertTrue(LoadArrowLayout.hits(CGPoint(x: -500, y: -500), in: all).isEmpty, "nothing off the arrows")
        _ = b
        // ★ the gizmo takes touches only on its handles: its box's middle (the hub) is its own; a corner of the box is not
        let rot = matrix_identity_float3x3
        let box = CGRect(x: 0, y: 0, width: 297, height: 297)
        let shape = GizmoHandleShape(rotation: rot).path(in: box)
        XCTAssertTrue(shape.contains(CGPoint(x: 148.5, y: 148.5)), "★ the hub takes the touch")
        XCTAssertFalse(shape.contains(CGPoint(x: 10, y: 287)), "★ empty box space does not: a ghost behind it takes it")
    }

    /// ★ His "a singular button ... that does *not* cover the actual arrow and has a buffer around it at all times": never on
    /// its arrow's screen box at 8 camera angles, a gap clear, and only on an Aim load.
    func testTheWizardButtonNeverCoversItsArrow() throws {
        let p = project()
        let g = load(p, [0], .push)
        let l0 = try XCTUnwrap(p.loads(of: try XCTUnwrap(p.selection.groups.first)).first)
        XCTAssertFalse(l0.isAim, "★ a Push into its face is not an Aim load: no button, no gizmo")
        p.force.setAim(g, .axis(2))
        XCTAssertFalse(try XCTUnwrap(p.loads(of: try XCTUnwrap(p.selection.groups.first)).first).isAim, "nor one along an axis")
        p.force.setAim(g, .vector(simd_normalize(SIMD3(0.3, 0.2, -1))))
        XCTAssertTrue(try XCTUnwrap(p.loads(of: try XCTUnwrap(p.selection.groups.first)).first).isAim, "★ an Aim load")
        let bounds = CGRect(origin: .zero, size: size)
        for k in 0..<8 {
            let proj = camera(az: Float(k) * .pi / 4, el: 0.45)
            let s = try XCTUnwrap(screens(p, picked: g.uuidString, proj).first)
            let c = LoadArrowLayout.buttonSlot(for: s, avoid: [], bounds: bounds)
            let rect = CGRect(x: c.x - 22, y: c.y - 22, width: 44, height: 44)
            XCTAssertGreaterThanOrEqual(LoadArrowLayout.rectSegmentDistance(rect, s.anchorPt, s.freePt),
                                        s.halfWidth + LoadArrowLayout.gap - 0.01, "★ angle \(k * 45)°: clear of its arrow, a gap round it")
            let t = LoadArrowLayout.tagSize
            XCTAssertFalse(rect.intersects(CGRect(x: s.tag.x - t / 2, y: s.tag.y - t / 2, width: t, height: t)), "nor on its tag")
            XCTAssertTrue(bounds.contains(rect), "on the screen")
        }
    }

    /// ★ His answer 5: moves click every 1 mm (0.05 in), turns every 15°.
    func testTheGizmoNotches() throws {
        let down = SIMD3<Double>(0, 0, -1)
        let move = PrimitiveGizmo.Drag(handle: .axis(SIMD3(1, 0, 0)), startCenter: .zero, startAxis: SIMD3(0, 0, -1),
                                       grab: .init(origin: SIMD3(0, 0, 10), dir: down))
        let to = PrimitiveGizmo.Ray(origin: SIMD3(2.6, 0, 10), dir: down)
        XCTAssertEqual(LoadPlacementMath.notchedMove(move, currentRay: to, startOffset: .zero, unit: .millimetres), SIMD3(3, 0, 0),
                       "★ 2.6 mm dragged: 3 mm")
        let inch = LoadPlacementMath.notchedMove(move, currentRay: to, startOffset: SIMD3(0, 0, 1), unit: .inches)
        XCTAssertEqual(inch.x, 2.54, accuracy: 1e-4, "★ in inches: 2 × 0.05 in")
        XCTAssertEqual(inch.z, 1, "the move it started with is kept")
        let turn = PrimitiveGizmo.Drag(handle: .rotate(SIMD3(0, 0, 1)), startCenter: .zero, startAxis: SIMD3(1, 0, 0),
                                       grab: .init(origin: SIMD3(10, 0, 5), dir: down))
        let t20 = 20 * Double.pi / 180
        let t = try XCTUnwrap(LoadPlacementMath.notchedTurn(turn, currentRay: .init(origin: SIMD3(10 * cos(t20), 10 * sin(t20), 5), dir: down)))
        XCTAssertEqual(t.deg, 15, "★ 20° dragged: 15°")
        XCTAssertEqual(t.dir.x, cos(Double.pi / 12), accuracy: 1e-6)
        XCTAssertEqual(t.dir.y, sin(Double.pi / 12), accuracy: 1e-6)
        XCTAssertEqual(LoadPlacementMath.notched(deg: 37), 30)
        XCTAssertEqual(LoadPlacementMath.notched(deg: 38), 45)
    }

    /// ★ The wizard: Left / Right / Top; the gap equals the distance to the part within 0.1 mm; the zoom keeps the part and the
    /// arrow in frame, and grows with the gap.
    func testTheWizardsViewsGapAndZoom() throws {
        XCTAssertEqual(LoadWizardView.allCases.map(\.title), ["Left", "Right", "Top"], "★ his names")
        let up = SIMD3<Float>(0, 0, 1)
        let top = LoadWizardView.top.side(up: up), left = LoadWizardView.left.side(up: up), right = LoadWizardView.right.side(up: up)
        XCTAssertEqual(top.look, -up, "★ Top looks straight down")
        XCTAssertEqual(simd_dot(left.look, up), 0, accuracy: 1e-6, "Left looks across")
        XCTAssertEqual(left.up, up, "the part's up is up")
        XCTAssertEqual(right.look, -left.look, "Right is Left from the other side")
        XCTAssertEqual(top.right, left.look, "Top's right is the way Left looks: the three agree")
        // the gap: a load moved 5 mm up off the slab's top
        let p = project()
        let g = load(p, [0], .push)
        p.force.setAim(g, .vector(SIMD3(0, 0, -1)))
        let group = try XCTUnwrap(p.selection.groups.first)
        p.setLoadPoint(try XCTUnwrap(p.loads(of: group).first), offset: SIMD3(1, 2, 5))
        let l = try XCTUnwrap(p.loads(of: group).first)
        let point = try XCTUnwrap(p.loadAnchorModel(group)) + l.activeOffset
        let mesh = try XCTUnwrap(p.viewerMesh)
        XCTAssertEqual(LoadPlacementMath.gap(mesh, from: point), 5, accuracy: 0.1, "★ the gap, within 0.1 mm")
        XCTAssertEqual(try XCTUnwrap(LoadPlacementMath.nearestOnPart(mesh, to: point)).z, 10, accuracy: 1e-4, "on the top face")
        XCTAssertEqual(LoadPlacementMath.gap(mesh, from: SIMD3(5, 5, 10)), 0, accuracy: 1e-4, "on the face: no gap")
        XCTAssertEqual(p.loadArrows3D([group]).first?.arrow.anchor, point, "★ the 3D arrow stands where it acts")
        // the zoom: the part's box and the arrow in frame, the frame growing with the gap
        let part = (lo: SIMD2<Float>(0, 0), hi: SIMD2<Float>(10, 10))
        let near = LoadWizardMath.frame(part: part, points: [SIMD2(5, 15), SIMD2(5, 25)], margin: 2)
        let far = LoadWizardMath.frame(part: part, points: [SIMD2(5, 45), SIMD2(5, 55)], margin: 2)
        for (f, pts) in [(near, [SIMD2<Float>(5, 15), SIMD2(5, 25)]), (far, [SIMD2<Float>(5, 45), SIMD2(5, 55)])] {
            for q in pts + [part.lo, part.hi] {
                XCTAssertTrue(q.x >= f.lo.x && q.x <= f.hi.x && q.y >= f.lo.y && q.y <= f.hi.y, "★ \(q) in frame")
            }
        }
        XCTAssertGreaterThan(far.hi.y - far.lo.y, near.hi.y - near.lo.y, "★ the view zooms out as the gap grows")
    }

    /// ★ "both done by dragging and done by inputting a number into a field": the fields read what the drag writes, and a typed
    /// angle is the angle the drag shows.
    /// ★ Round 2 (his 12-11): the flat view's gizmo — a drag reads live on its numbers, a typed Up / Down / Left / Right moves that
    /// far that way, the protractor turns in 15° notches and its typed angle is the angle shown; mm or in, 1 mm or 0.05 in notches.
    func testTheFlatGizmo() throws {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        // a drag on the up arrow, 11.6 mm up and 3 mm across: along its line only, notched — and the numbers read it live
        let up = LoadGizmoMath.dragged(.up, start: .zero, by: SIMD2(3, 11.6), side: side, unit: .millimetres)
        let r0 = LoadGizmoMath.readout(offset: up, side: side, unit: .millimetres)
        XCTAssertEqual(r0.up, 12, accuracy: 1e-4, "★ 12 mm up, on its notch")
        XCTAssertEqual(r0.across, 0, accuracy: 1e-4, "★ the up arrow never moves it across")
        let right = LoadGizmoMath.dragged(.right, start: up, by: SIMD2(-4.4, 9), side: side, unit: .millimetres)
        let r1 = LoadGizmoMath.readout(offset: right, side: side, unit: .millimetres)
        XCTAssertEqual(r1.across, -4, accuracy: 1e-4, "★ a side arrow moves either way along its line")
        XCTAssertEqual(r1.up, 12, accuracy: 1e-4)
        // typed: Up 5 is 5 up, Down 5 back, Left 2 and Right 2 cancel; in inches, Up 0.5 is 12.7 mm
        var o = LoadGizmoMath.typed(.up, value: 5, start: SIMD3(0, 0, 1), side: side, unit: .millimetres)
        XCTAssertEqual(simd_dot(o - SIMD3(0, 0, 1), side.up), 5, accuracy: 1e-5, "★ Up 5 → 5 mm up")
        o = LoadGizmoMath.typed(.down, value: 5, start: o, side: side, unit: .millimetres)
        o = LoadGizmoMath.typed(.left, value: 2, start: o, side: side, unit: .millimetres)
        XCTAssertEqual(simd_dot(o, side.right), -2, accuracy: 1e-5, "★ Left 2 → 2 mm left")
        o = LoadGizmoMath.typed(.right, value: 2, start: o, side: side, unit: .millimetres)
        XCTAssertEqual(simd_length(o - SIMD3(0, 0, 1)), 0, accuracy: 1e-5, "★ and back")
        let inch = LoadGizmoMath.typed(.up, value: 0.5, start: .zero, side: side, unit: .inches)
        XCTAssertEqual(simd_dot(inch, side.up), 12.7, accuracy: 1e-4, "★ in inches")
        XCTAssertEqual(LoadGizmoMath.readout(offset: inch, side: side, unit: .inches).up, 0.5, accuracy: 1e-5, "★ read in inches")
        let inchDrag = LoadGizmoMath.dragged(.up, start: .zero, by: SIMD2(0, 2), side: side, unit: .inches)
        XCTAssertEqual(simd_dot(inchDrag, side.up), 2.54, accuracy: 1e-4, "★ 0.05 in notches")
        // the protractor: the finger round the point 40° from 0° clicks onto 45°; typed 30° shows 30°
        let c = SIMD2<Float>(10, 10)
        let from = c + SIMD2(20, 0), to = c + 20 * SIMD2(cos(40 * Float.pi / 180), sin(40 * Float.pi / 180))
        XCTAssertEqual(LoadGizmoMath.turned(startAngle: 0, centre: c, from: from, to: to), 45, accuracy: 1e-4, "★ 15° notches")
        XCTAssertEqual(LoadGizmoMath.turned(startAngle: 170, centre: c, from: from, to: to), -150, accuracy: 1e-4, "★ within ±180")
        let d30 = LoadWizardMath.direction(angle: 30, current: straight, straightIn: straight, side: side)
        XCTAssertEqual(LoadWizardMath.angle(d30, straightIn: straight, side: side), 30, accuracy: 1e-3, "★ the typed angle")
        // the protractor sits in the corner clear of the arrow (up-right here) and of the faces (below)
        let q = LoadGizmoMath.protractorQuadrant(body: CGVector(dx: 80, dy: -80), faces: CGVector(dx: 0, dy: 60))
        XCTAssertLessThan(q.dx, 0, "★ not where the arrow is")
        XCTAssertLessThan(q.dy, 0, "★ nor towards the faces")
    }

    /// ★ Round 2: the blueprint lines — the up / down leg is the move up the view, the left / right leg the move across it, the
    /// hypotenuse the direct line; they sway a little and slowly, and not at all with Reduce Motion.
    func testTheBlueprintLines() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let offset = 12 * side.up + 10 * side.right + 3 * side.look   // the look's part is out of the view
        let centre = SIMD3<Float>(5, -7, 20)
        let b = LoadBlueprint(point: side.project(centre + offset), faces: side.project(centre))
        XCTAssertEqual(b.upLeg, 12, accuracy: 1e-4, "★ the up / down leg")
        XCTAssertEqual(b.acrossLeg, 10, accuracy: 1e-4, "★ the left / right leg")
        XCTAssertEqual(b.hypotenuse, (144 + 100 as Float).squareRoot(), accuracy: 1e-4, "★ the hypotenuse")
        XCTAssertEqual(b.corner.x, b.point.x, accuracy: 1e-6, "the corner: straight below the point")
        XCTAssertEqual(b.corner.y, b.faces.y, accuracy: 1e-6, "… and level with the faces")
        let r = LoadGizmoMath.readout(offset: offset, side: side, unit: .millimetres)
        XCTAssertEqual(Float(r.up), b.upLeg, accuracy: 1e-4, "★ the gizmo's numbers are the legs")
        XCTAssertEqual(Float(r.across), b.acrossLeg, accuracy: 1e-4)
        // the drift: small, slow, smooth; still with Reduce Motion
        let a = LoadBlueprint.sway(t: 1, phase: 0, length: 200, still: false)
        let a2 = LoadBlueprint.sway(t: 1.7, phase: 0, length: 200, still: false)
        XCTAssertLessThanOrEqual(abs(a), LoadBlueprint.drift)
        XCTAssertNotEqual(a, a2, "★ it moves")
        XCTAssertLessThan(abs(LoadBlueprint.sway(t: 1 + 1 / 30, phase: 0, length: 200, still: false) - a), 0.2, "★ a drift, never a flicker")
        XCTAssertEqual(LoadBlueprint.sway(t: 1.7, phase: 0, length: 200, still: true), 0, "★ Reduce Motion: still")
    }

    func testTheFieldsAndTheDragAgree() throws {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let d30 = LoadWizardMath.direction(angle: 30, current: straight, straightIn: straight, side: side)
        XCTAssertEqual(LoadWizardMath.angle(d30, straightIn: straight, side: side), 30, accuracy: 1e-3, "★ typed 30°, shown 30°")
        XCTAssertEqual(LoadWizardMath.angle(straight, straightIn: straight, side: side), 0, accuracy: 1e-4, "straight in: 0°")
        // the handle dragged to 37° off straight in (a Push: the handle sits up the arrow, behind the point) clicks onto 30°
        let r = LoadWizardMath.reference(straightIn: straight, side: side)
        let t = Float(37) * .pi / 180
        let q = SIMD2<Float>(r.x * cos(t) - r.y * sin(t), r.x * sin(t) + r.y * cos(t))
        let dragged = try XCTUnwrap(LoadWizardMath.dragged(handle: -q * 20, point: .zero, tipAtPoint: true, current: straight,
                                                           straightIn: straight, side: side))
        XCTAssertEqual(LoadWizardMath.angle(dragged, straightIn: straight, side: side), 30, accuracy: 1e-3, "★ the drag: in 15° notches")
        // a move dragged 2.6 mm right and 1.2 mm down on Left: notched, and the X / Y / Z fields read it
        let o = LoadWizardMath.moved(start: SIMD3(0, 0, 4), by: SIMD2(2.6, -1.2), side: side, unit: .millimetres)
        XCTAssertEqual(o, SIMD3<Float>(0, 0, 4) + LoadPlacementMath.notched(2.6 * side.right - 1.2 * side.up, unit: .millimetres))
        for i in 0..<3 { XCTAssertEqual(o[i], o[i].rounded(), accuracy: 1e-5, "★ whole mm: \(o)") }
        let p = project()
        let g = load(p, [0], .push)
        p.force.setAim(g, .vector(straight))
        let group = try XCTUnwrap(p.selection.groups.first)
        p.setLoadPoint(try XCTUnwrap(p.loads(of: group).first), offset: o)
        XCTAssertEqual(try XCTUnwrap(p.loads(of: group).first).activeOffset, o, "★ the field's numbers are the drag's")
        XCTAssertEqual(PartUnit.inches.shown(25.4), 1, accuracy: 1e-6, "inches shown")
        XCTAssertEqual(PartUnit.inches.mm(0.05), 1.27, accuracy: 1e-5)
        // the unit: millimetres until set, and kept in the project
        XCTAssertEqual(p.force.placeUnitShown, .millimetres)
        p.force.setPlaceUnit(.inches)
        let back = try JSONDecoder().decode(ForceModel.self, from: JSONEncoder().encode(p.force))
        XCTAssertEqual(back.placeUnitShown, .inches, "★ the mm / in switch is remembered in the project")
    }

    /// ★ A project with no Aim loads writes today's bytes; an Aim load at a point writes core's `point_offset_mm`; and an old
    /// project decodes unchanged.
    func testTheJobBytes() throws {
        let p = project()
        let g = load(p, [0], .push)
        let enc = JSONEncoder(); enc.outputFormatting = .sortedKeys
        let file = try enc.encode(p.force)
        let today = p.loadCase().loadGroups
        XCTAssertEqual(today.count, 1)
        XCTAssertNil(today[0].pointOffsetMM, "★ no Aim load: no point")
        // aimed but not moved: one entry, no point; moved back to zero: the same
        p.force.setAim(g, .vector(SIMD3(0, 0, -1)))
        let group = try XCTUnwrap(p.selection.groups.first)
        XCTAssertNil(p.loadCase().loadGroups[0].pointOffsetMM)
        p.setLoadPoint(try XCTUnwrap(p.loads(of: group).first), offset: SIMD3(0, 0, 12))
        let moved = p.loadCase().loadGroups
        XCTAssertEqual(moved.count, 1)
        XCTAssertEqual(moved[0].pointOffsetMM, SIMD3(0, 0, 12), "★ the move reaches the job")
        XCTAssertEqual(moved[0].force, today[0].force, "the force is the same")
        // switched back to Into the face, the load acts on its faces again (its move is kept for when it is aimed again)
        p.force.setAim(g, nil)
        XCTAssertNil(p.loadCase().loadGroups[0].pointOffsetMM, "★ only an Aim load acts off its faces")
        p.force.setAim(g, .vector(SIMD3(0, 0, -1)))
        // a further load left on the faces: two entries on the same faces, adding to the group's sum
        let e = try XCTUnwrap(p.force.addExtraLoad(g))
        let two = p.loadCase().loadGroups
        XCTAssertEqual(two.count, 2, "★ one entry per place")
        XCTAssertEqual(two.map(\.faceIDs), [today[0].faceIDs, today[0].faceIDs])
        guard case .vector(let sum)? = p.loadDirection(for: g) else { return XCTFail("a vector") }
        XCTAssertLessThan(simd_distance(two[0].force + two[1].force, SIMD3<Double>(sum)), 1e-3, "★ they add to the group's sum")
        XCTAssertEqual(two.compactMap(\.pointOffsetMM), [SIMD3(0, 0, 12)])
        p.force.removeExtraLoad(g, e)
        p.setLoadPoint(try XCTUnwrap(p.loads(of: group).first), offset: nil)
        p.force.setAim(g, nil)
        XCTAssertEqual(try enc.encode(p.force), file, "★ undone: the project's bytes are today's (no loadPoints, no placeUnit)")
        XCTAssertFalse(String(decoding: file, as: UTF8.self).contains("loadPoints"))
        // an extra load with no point writes no key, and such a file (an old project's) decodes unchanged
        _ = p.force.addExtraLoad(g)
        let old = try enc.encode(p.force)
        XCTAssertFalse(String(decoding: old, as: UTF8.self).contains("\"point\""), "★ no point: no key")
        let decoded = try JSONDecoder().decode(ForceModel.self, from: old)
        XCTAssertNil(decoded.loadPoints); XCTAssertNil(decoded.placeUnit)
        XCTAssertNil(decoded.extraLoads(g).first?.point, "★ an old project decodes unchanged")
        XCTAssertEqual(decoded, p.force)
    }

    /// ★ The whole job on his A1 pad: no Aim load sends today's bytes; an Aim load at a point sends core's key.
    func testTheWholeJobOnHisPad() throws {
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        if !p.selection.groups.contains(where: { p.force.kind(for: $0.id).isLoad }), let first = p.selection.groups.first {
            p.force.makeLoad(first.id)
        }
        let lg = try XCTUnwrap(p.selection.groups.first { p.force.kind(for: $0.id).isLoad })
        let was = try XCTUnwrap(p.force.kind(for: lg.id).loadDirection)
        let before = try RemoteRun.buildJobJSON(try XCTUnwrap(r.app.makeRunRequest(lattice: false)))
        XCTAssertFalse(String(decoding: before, as: UTF8.self).contains("point_offset_mm"), "★ no Aim load: no key")
        p.force.setDirection(lg.id, .push)
        p.force.setAim(lg.id, .vector(SIMD3(0, 0, -1)))
        p.setLoadPoint(try XCTUnwrap(p.loads(of: lg).first), offset: SIMD3(0, 3, 20))
        let with = try RemoteRun.buildJobJSON(try XCTUnwrap(r.app.makeRunRequest(lattice: false)))
        let job = try XCTUnwrap(try JSONSerialization.jsonObject(with: with) as? [String: Any])
        let groups = try XCTUnwrap((job["loads"] as? [String: Any])?["groups"] as? [[String: Any]])
        let offsets = groups.compactMap { $0["point_offset_mm"] as? [Double] }
        XCTAssertEqual(offsets, [[0, 3, 20]], "★ the Aim load at a point writes core's point_offset_mm")
        p.setLoadPoint(try XCTUnwrap(p.loads(of: lg).first), offset: nil)
        p.force.setAim(lg.id, nil)
        p.force.setDirection(lg.id, was)
        let after = try RemoteRun.buildJobJSON(try XCTUnwrap(r.app.makeRunRequest(lattice: false)))
        XCTAssertEqual(try AppSettingsUnitsAccentHostedTests.differing(before, after), [], "★ undone: the job's bytes are today's")
    }
}
#endif
