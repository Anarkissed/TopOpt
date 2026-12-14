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
        // ★ round 3 (his 12-11: "the arrow tips should be about the same size, but their shafts should be what cascade"): every
        // head and shaft the picked one's size, only the shafts' lengths stepping
        let lengths = all.map(\.arrow.length).sorted()
        for (a, b) in zip(lengths, lengths.dropFirst()) { XCTAssertGreaterThan(b, a + 1e-4, "★ each shaft a step longer") }
        for s in all {
            XCTAssertEqual(s.arrow.headLength, picked.arrow.headLength, accuracy: 1e-5, "★ the same tip")
            XCTAssertEqual(s.arrow.headRadius, picked.arrow.headRadius, accuracy: 1e-5, "★ the same tip")
            XCTAssertEqual(s.arrow.shaftRadius, picked.arrow.shaftRadius, accuracy: 1e-5, "the same shaft thickness")
        }
        XCTAssertEqual(picked.arrow.headLength, picked.arrow.length * 0.28, accuracy: 1e-4, "the picked arrow keeps its own size")
        // a ghost's faces: its glow first, then its see-through body
        var ghost = all[1].arrow; ghost.ghost = true
        let f = ghost.faces(toCamera: SIMD3(1, 0, 0))
        let alphas = Set(stride(from: 6, to: f.count, by: 7).map { f[$0] })
        XCTAssertTrue(alphas.contains(LoadArrow3D.ghostOpacity), "★ see-through")
        XCTAssertGreaterThanOrEqual(LoadArrow3D.ghostOpacity, 0.75, "★ round 3: much more visible (it was 0.4)")
        XCTAssertTrue(alphas.contains { $0 < 0.2 }, "★ a soft glow")
        XCTAssertTrue(alphas.contains { $0 > 0.2 && $0 < 0.3 }, "★ round 3: a stronger glow (its inner shell was 0.10)")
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
        // ★ round 3, the number beside an arrowhead (inline): how far the load sits that way from the middle of its faces — it
        // shows that, and a typed one puts it there, the rest of its move kept; in inches, Up 0.5 is 12.7 mm
        let at = 12 * side.up + 10 * side.right + 3 * side.look
        XCTAssertEqual(LoadGizmoMath.along(.up, offset: at, side: side, unit: .millimetres), 12, accuracy: 1e-5, "★ Up shows 12.0")
        XCTAssertEqual(LoadGizmoMath.along(.down, offset: at, side: side, unit: .millimetres), -12, accuracy: 1e-5)
        XCTAssertEqual(LoadGizmoMath.along(.right, offset: at, side: side, unit: .millimetres), 10, accuracy: 1e-5)
        XCTAssertEqual(LoadGizmoMath.along(.left, offset: at, side: side, unit: .millimetres), -10, accuracy: 1e-5)
        var o = LoadGizmoMath.typed(.up, value: 15, start: at, side: side, unit: .millimetres)
        XCTAssertEqual(simd_dot(o, side.up), 15, accuracy: 1e-5, "★ Up 15 → it sits 15 mm up")
        XCTAssertEqual(simd_dot(o, side.right), 10, accuracy: 1e-5, "the move across kept")
        XCTAssertEqual(simd_dot(o, side.look), 3, accuracy: 1e-5, "the move along the look kept")
        o = LoadGizmoMath.typed(.down, value: 5, start: o, side: side, unit: .millimetres)
        XCTAssertEqual(simd_dot(o, side.up), -5, accuracy: 1e-5, "★ Down 5 → 5 mm down")
        o = LoadGizmoMath.typed(.left, value: 2, start: o, side: side, unit: .millimetres)
        XCTAssertEqual(simd_dot(o, side.right), -2, accuracy: 1e-5, "★ Left 2 → 2 mm left")
        o = LoadGizmoMath.typed(.right, value: 10, start: o, side: side, unit: .millimetres)
        o = LoadGizmoMath.typed(.up, value: 12, start: o, side: side, unit: .millimetres)
        XCTAssertEqual(simd_length(o - at), 0, accuracy: 1e-5, "★ and back")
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
        // ★ round 3 (his drawing): one gizmo — the dot (a free move), the ring (a turn), four arrowheads; each a finger (44 pt)
        let g0 = CGPoint(x: 300, y: 300)
        XCTAssertEqual(LoadGizmoMath.handle(at: g0, centre: g0), .dot)
        XCTAssertEqual(LoadGizmoMath.handle(at: CGPoint(x: 300, y: 300 - LoadGizmoMath.dotHit + 0.5), centre: g0), .dot)
        XCTAssertGreaterThanOrEqual(2 * LoadGizmoMath.dotHit, 44, "★ the dot: a finger")
        XCTAssertGreaterThanOrEqual(LoadGizmoMath.ringHit.upperBound - LoadGizmoMath.ringHit.lowerBound, 44, "★ the ring: a finger deep")
        XCTAssertGreaterThanOrEqual(2 * LoadGizmoMath.headHit, 44, "★ an arrowhead: a finger")
        XCTAssertTrue(LoadGizmoMath.ringHit.contains((LoadGizmoMath.ringOuter + LoadGizmoMath.ringInner) / 2), "the ring drawn in its band")
        for t in stride(from: CGFloat(0.4), to: 6.2, by: 0.8) {   // round the ring, off the axes
            let r = (LoadGizmoMath.ringOuter + LoadGizmoMath.ringInner) / 2
            XCTAssertEqual(LoadGizmoMath.handle(at: CGPoint(x: 300 + cos(t) * r, y: 300 + sin(t) * r), centre: g0), .ring, "★ the ring at \(t)")
        }
        for a in LoadGizmoAxis.allCases {
            let edge = LoadGizmoMetrics.full.headCentre + AimPopupLayer.button(.full) - 4   // the drawn button's outer edge
            let tipAt = CGPoint(x: 300 + a.screen.dx * edge, y: 300 + a.screen.dy * edge)
            XCTAssertEqual(LoadGizmoMath.handle(at: tipAt, centre: g0), .arrow(a), "★ \(a.title)'s arrowhead")
        }
        XCTAssertNil(LoadGizmoMath.handle(at: CGPoint(x: 300 + 90, y: 300 + 90), centre: g0), "between the arrows: nothing (a ghost behind takes it)")
        XCTAssertLessThanOrEqual(LoadGizmoMath.ringHit.upperBound, LoadGizmoMath.radius - LoadGizmoMath.headHit + 0.01, "the targets never overlap")
        // its colours: the model's axes it lies along, as the 3D gizmo's (X red, Y green, Z blue) — on Left: across Y, up Z, the
        // ring about X
        XCTAssertEqual(LoadGizmoLook.tint(side.right), LoadGizmoLook.y, "★ Left: left / right green")
        XCTAssertEqual(LoadGizmoLook.tint(side.up), LoadGizmoLook.z, "★ up / down blue")
        XCTAssertEqual(LoadGizmoLook.tint(side.look), LoadGizmoLook.x, "★ the ring red")
        // ★ the redesign: tuned for the dark page — each axis colour reads well on the canvas (WCAG's 4.5 : 1, more than a
        // control needs), each lighter than the load's own blue so the up / down arrowheads never read as the load
        func lum(_ c: RGBA) -> Double {
            func l(_ v: Double) -> Double { v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4) }
            return 0.2126 * l(c.r) + 0.7152 * l(c.g) + 0.0722 * l(c.b)
        }
        for (name, t) in [("X", LoadGizmoLook.x), ("Y", LoadGizmoLook.y), ("Z", LoadGizmoLook.z)] {
            XCTAssertGreaterThanOrEqual((lum(t.core) + 0.05) / (lum(AimPopupLayer.canvasFill) + 0.05), 4.5, "★ \(name) reads on the dark canvas")
            XCTAssertGreaterThan(lum(t.core), lum(DS.Color.Role.load), "★ \(name) lighter than the load's blue")
        }
        XCTAssertNotEqual(LoadGizmoLook.z.core, DS.Color.Role.load, "★ the up / down blue is not the load's")
    }

    /// ★ The redesign, his 9c ("a page looks IDENTICAL on every screen size; same ratios"): the gizmo's drawing is the 13-inch
    /// iPad's scaled evenly with the screen (never bigger), and its touch targets stay a finger (44 pt) — each drawn handle inside
    /// its own target, no two targets overlapping — on the 13″, the 11″ and the iPad mini, both ways up.
    func testTheGizmoScalesEvenlyWithThePage() {
        let full = LoadGizmoMetrics.full
        for (name, screen) in Self.screens {
            let m = LoadGizmoMetrics(screen: screen), short = min(screen.width, screen.height)
            XCTAssertLessThanOrEqual(m.k, 1, "\(name): never bigger")
            for (what, a, b) in [("arrowheads' middles", m.headCentre, full.headCentre), ("ring", m.ringOuter, full.ringOuter),
                                 ("dot", m.dot, full.dot), ("arrowhead's button", AimPopupLayer.button(m), AimPopupLayer.button(full)),
                                 ("arrow", m.arrowMost, full.arrowMost)] {
                XCTAssertEqual(a / short, b / LoadGizmoMetrics.referenceSide, accuracy: 1e-9, "★ \(name): the \(what) keeps its share of the screen")
            }
            XCTAssertGreaterThanOrEqual(2 * m.dotHit, 44, "★ \(name): the dot, a finger")
            XCTAssertGreaterThanOrEqual(2 * m.headHit, 44, "★ \(name): an arrowhead, a finger")
            XCTAssertGreaterThanOrEqual(m.ringHit.upperBound - m.ringHit.lowerBound, 44, "★ \(name): the ring, a finger deep")
            XCTAssertLessThanOrEqual(m.ringHit.upperBound, m.radius - m.headHit + 1e-9, "★ \(name): the ring's band and the arrowheads apart")
            XCTAssertGreaterThanOrEqual(m.ringHit.lowerBound, m.dotHit - 1e-9, "\(name): the dot and the ring apart")
            // ★ (the review of 06487648, N2) the Dial's arrowhead as drawn — a round button `button` across, its middle `headCentre`
            // out — wholly inside its 44 pt target (`headHit` round the target's centre, `radius` out)
            XCTAssertLessThanOrEqual(abs(m.headCentre - m.radius) + AimPopupLayer.button(m), m.headHit + 1e-9,
                                     "★ \(name): the arrowhead's button drawn inside its target")
            XCTAssertTrue(m.ringHit.contains(m.ringOuter) && m.ringHit.contains(m.ringInner), "★ \(name): the ring drawn in its band")
            XCTAssertLessThanOrEqual(m.dot, m.dotHit, "\(name): the dot drawn in its target")
            // the arrow is long enough that its round end (a finger's target) clears the arrowheads' even pointing straight along one
            XCTAssertGreaterThanOrEqual(m.arrowLeast, m.radius + m.headHit + DragHandle.size / 2 + LoadGizmoMath.targetGap,
                                        "★ \(name): the round end clear of the gizmo")
        }
    }

    /// ★ Round 3 (his his-triangle-dashed-arc.png): the protractor — a dashed arc on the arrow's round end, out to its tip, from
    /// the straight-in leg round to the arrow — spans the angle shown, Push or Pull, either way round.
    func testTheProtractorAtTheBase() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let r = LoadWizardMath.reference(straightIn: straight, side: side)
        let fit = AimPopupLayer.Fit(box: (lo: SIMD2(-50, -50), hi: SIMD2(50, 50)), size: CGSize(width: 800, height: 600))
        for deg: Float in [30, -45, 75, 0, 150] {
            for push in [true, false] {
                // ★ his 9b: each load's angle from its own resting direction — a Push straight in, a Pull straight out
                let rest = AimPopupLayer.rest(straightIn: straight, tipAtPoint: push)
                let d = LoadWizardMath.direction(angle: deg, current: rest, straightIn: rest, side: side)
                let shown = LoadWizardMath.angle(d, straightIn: rest, side: side)
                XCTAssertEqual(shown, deg, accuracy: 1e-3, "★ \(deg)° (\(push ? "push" : "pull")) reads \(deg)°")
                let p2 = SIMD2<Float>(10, 12), d2 = side.project(d)
                let free2 = p2 + (push ? -d2 : d2) * 20   // the round end: a Push's tail, a Pull's tip
                let a = LoadGizmoMath.protractor(base: fit.pt(free2), point: fit.pt(p2), reference: r)
                XCTAssertEqual(abs(a.sweep) * 180 / .pi, abs(CGFloat(shown)), accuracy: 1e-3, "★ \(deg)° (\(push ? "push" : "pull")): the arc spans it")
                if abs(deg) > 1, abs(deg) < 179 { XCTAssertEqual(a.sweep * 180 / .pi, -CGFloat(shown), accuracy: 1e-3, "turned the screen's way") }
                XCTAssertEqual(a.radius, CGFloat(20 * fit.scale), accuracy: 1e-3, "★ out to the arrow's other end")
                let end = CGPoint(x: fit.pt(free2).x + cos(a.start + a.sweep) * a.radius, y: fit.pt(free2).y + sin(a.start + a.sweep) * a.radius)
                XCTAssertEqual(hypot(end.x - fit.pt(p2).x, end.y - fit.pt(p2).y), 0, accuracy: 1e-2, "★ it ends on the arrow")
            }
        }
        // the 30° of his drawing: the arc leaves straight down from the round end (the upright leg)
        let d30 = LoadWizardMath.direction(angle: 30, current: straight, straightIn: straight, side: side)
        let p2 = SIMD2<Float>(10, 12), free2 = p2 - side.project(d30) * 20
        let a = LoadGizmoMath.protractor(base: fit.pt(free2), point: fit.pt(p2), reference: r)
        XCTAssertEqual(a.start, .pi / 2, accuracy: 1e-5, "★ from the upright leg (straight down the screen)")
        // ★ his 9b: an untouched Pull (straight out of its faces) reads 0°, not 180°, and its arc is empty; its arc starts on the
        // leg as a Push's does
        let out = -straight
        XCTAssertEqual(LoadWizardMath.angle(out, straightIn: AimPopupLayer.rest(straightIn: straight, tipAtPoint: false), side: side), 0,
                       accuracy: 1e-4, "★ an untouched Pull: 0°")
        let pullEnd = p2 + side.project(out) * 20   // its round end: its tip, straight out
        let pa = LoadGizmoMath.protractor(base: fit.pt(pullEnd), point: fit.pt(p2), reference: r)
        XCTAssertEqual(pa.sweep, 0, accuracy: 1e-5, "★ no arc")
        XCTAssertEqual(pa.start, .pi / 2, accuracy: 1e-5, "★ on the leg")
        // the round end's drag, the ring and the typed angle share that zero: the round end dragged 37° off rest clicks to 30°
        let rest = AimPopupLayer.rest(straightIn: straight, tipAtPoint: false)
        let t = Float(37) * .pi / 180, rr = LoadWizardMath.reference(straightIn: rest, side: side)
        let q = SIMD2<Float>(rr.x * cos(t) - rr.y * sin(t), rr.x * sin(t) + rr.y * cos(t))
        let dragged = try? XCTUnwrap(LoadWizardMath.dragged(handle: q * 20, point: .zero, tipAtPoint: false, current: out,
                                                            straightIn: rest, side: side))
        XCTAssertEqual(LoadWizardMath.angle(dragged ?? .zero, straightIn: rest, side: side), 30, accuracy: 1e-3, "★ a Pull's drag: 30°")
        XCTAssertEqual(LoadGizmoMath.turned(startAngle: 0, centre: .zero, from: SIMD2(1, 0), to: SIMD2(cos(t), sin(t))), 30,
                       accuracy: 1e-4, "★ its ring from the same 0°")
    }

    /// ★ His 9a: the wizard's arrow is a fixed length in mm, so the triangle's legs (measured from its round end) are the load's
    /// own — the same on the 13″, the 11″ and the mini, both ways up, at any zoom — and the arrow still reads between its least
    /// and most length on the screen, however far the load is moved.
    func testTheArrowIsAFixedLengthInMillimetres() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let centre = SIMD3<Float>(0, 0, 20)
        let L = LoadArrow3D.length(forRadius: 71)   // his pad's
        let d30 = LoadWizardMath.direction(angle: 30, current: straight, straightIn: straight, side: side)
        let o = 12 * side.up + 10 * side.right
        var legs: [(Float, Float)] = []
        for (name, screen) in Self.screens {
            let m = LoadGizmoMetrics(screen: screen), size = Self.wizardCanvas(screen)
            let pl = AimPopupLayer.placed(side: side, point: centre + o, centre: centre, dir: d30, tipAtPoint: true, straightIn: straight,
                                          near: centre + o - 12 * side.up, angle: 30, arrowLength: L, size: size, metrics: m)
            legs.append((pl.tri.upLeg, pl.tri.acrossLeg))
            XCTAssertEqual(pl.tri.upLeg, 12 + L * cos(Float.pi / 6), accuracy: 1e-3, "★ \(name): the upright leg, 12 + L cos 30°")
            XCTAssertEqual(pl.tri.acrossLeg, abs(10 - L * sin(Float.pi / 6)), accuracy: 1e-3, "★ \(name): the leg along the faces")
            let shown = hypot(pl.freeAt.x - pl.at.x, pl.freeAt.y - pl.at.y)
            XCTAssertEqual(shown, CGFloat(L * pl.fit.scale), accuracy: 1e-3, "★ \(name): the arrow L mm long at this zoom")
            for far in [SIMD3<Float>.zero, 3 * side.up, 70 * side.up + 35 * side.right, 200 * side.right, 120 * side.up] {
                let q = AimPopupLayer.placed(side: side, point: centre + far, centre: centre, dir: d30, tipAtPoint: true, straightIn: straight,
                                             near: nil, angle: 30, arrowLength: L, size: size, metrics: m)
                let len = hypot(q.freeAt.x - q.at.x, q.freeAt.y - q.at.y)
                XCTAssertGreaterThanOrEqual(len, m.arrowLeast - 0.5, "★ \(name), moved \(far): the arrow long enough to read")
                XCTAssertLessThanOrEqual(len, m.arrowMost + 0.5, "\(name), moved \(far): never too long")
                XCTAssertTrue(CGRect(origin: .zero, size: size).insetBy(dx: -0.5, dy: -0.5).contains(q.freeAt), "★ \(name): the round end in the view")
                let g = q.at
                XCTAssertTrue(CGRect(origin: .zero, size: size).insetBy(dx: m.outer - 0.5, dy: m.outer - 0.5).contains(g),
                              "★ \(name), moved \(far): the gizmo in the view")
            }
        }
        for l in legs { XCTAssertEqual(l.0, legs[0].0, accuracy: 1e-4); XCTAssertEqual(l.1, legs[0].1, accuracy: 1e-4) }
    }

    /// ★ His 9f (and B1 of the review of 5817fcfb): the angle sits beside the arrow's round end, about 75 pt from it on the 13″
    /// and that scaled with the page on a smaller iPad (his ruling H1), stepped out only where its box would reach the round
    /// end's touch target — straight in, turned 15° and his 30° load — never on a touch target.
    func testTheAngleSitsBesideTheRoundEnd() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let centre = SIMD3<Float>(0, 0, 20)
        let L = LoadArrow3D.length(forRadius: 71)
        for (name, screen) in Self.screens {
            let m = LoadGizmoMetrics(screen: screen), size = Self.wizardCanvas(screen)
            for (deg, o) in [(Float(0), SIMD3<Float>.zero), (15, .zero), (30, 12 * side.up + 10 * side.right), (-30, .zero), (45, .zero)] {
                for push in [true, false] {
                    let rest = AimPopupLayer.rest(straightIn: straight, tipAtPoint: push)
                    let dir = LoadWizardMath.direction(angle: deg, current: rest, straightIn: rest, side: side)
                    let pl = AimPopupLayer.placed(side: side, point: centre + o, centre: centre, dir: dir, tipAtPoint: push,
                                                  straightIn: straight, near: centre + o - side.up * simd_dot(o, side.up), angle: deg,
                                                  arrowLength: L, size: size, metrics: m)
                    let a = pl.marks.angle, what = "\(name), \(Int(deg))° \(push ? "push" : "pull")"
                    let d = hypot(a.x - pl.freeAt.x, a.y - pl.freeAt.y), t = atan2(a.y - pl.freeAt.y, a.x - pl.freeAt.x)
                    XCTAssertEqual(d, AimPopupLayer.angleFromEnd(along: t, box: pl.angleBox, metrics: m), accuracy: 6,
                                   "★ \(what): beside the round end, about 75 pt from it on the 13″, scaled with the page (H1)")
                    XCTAssertGreaterThanOrEqual(d, m.angleFromEnd - 6, "★ \(what): never nearer the round end than the page's share of 75 pt")
                    XCTAssertGreaterThanOrEqual(AimPopupLayer.targets(point: pl.at, base: pl.freeAt, metrics: m).clearance(a, pl.angleBox),
                                                LoadGizmoMath.targetGap, "★ \(what): never on a touch target")
                }
            }
        }
    }

    /// ★ (The independent review of 06487648, B3) His 9f with the load moved far off its faces — 1 to 4 of the part's radii (its
    /// move's limit), every way: where the round end lacks its room the view moves to give it (the gizmo kept in), so the angle
    /// still sits beside the round end, about 75 pt from it on the 13″ and that scaled with the page on a smaller iPad (his
    /// ruling H1; stepped out only off the round end's target), never round the gizmo; never on a touch target, wholly in the view. Every 15°
    /// (and the review's −48° and 130°), Push and Pull, on the 13″, the 11″ and the mini, both ways up.
    func testTheAngleStaysBesideTheRoundEndMovedFarOff() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let centre = SIMD3<Float>(0, 0, 20)
        let r: Float = 71, L = LoadArrow3D.length(forRadius: r)   // his pad's
        var moves: [SIMD3<Float>] = [99 * side.right + 199 * side.up, -71 * side.right + 114 * side.up]   // the review's two
        let ways: [(Float, Float)] = [(0, 1), (1, 1), (-1, 1), (1, 0), (-1, 0), (1, -1), (-1, -1), (0, -1)]
        for n: Float in [1, 2, 3, 4] {
            for (x, y) in ways { moves.append(n * r * simd_normalize(x * side.right + y * side.up)) }
        }
        var degs = Array(stride(from: Float(-180), through: 180, by: 15)); degs += [-48, 130]
        var checked = 0, far: [String] = []
        for (name, screen) in Self.screens {
            let m = LoadGizmoMetrics(screen: screen), size = Self.wizardCanvas(screen)
            let view = CGRect(origin: .zero, size: size).insetBy(dx: -0.5, dy: -0.5)
            for deg in degs {
                for push in [true, false] {
                    let rest = AimPopupLayer.rest(straightIn: straight, tipAtPoint: push)
                    let dir = LoadWizardMath.direction(angle: deg, current: rest, straightIn: rest, side: side)
                    for o in moves {
                        // the part's nearest point: on its top face, under the load as far as the face goes
                        let across = min(max(simd_dot(o, side.right), -r), r)
                        let pl = AimPopupLayer.placed(side: side, point: centre + o, centre: centre, dir: dir, tipAtPoint: push,
                                                      straightIn: straight, near: centre + across * side.right, angle: deg,
                                                      arrowLength: L, size: size, metrics: m)
                        let a = pl.marks.angle, ab = pl.angleBox
                        let what = "\(name), \(Int(deg))° \(push ? "push" : "pull"), moved \(o)"
                        let d = hypot(a.x - pl.freeAt.x, a.y - pl.freeAt.y), t = atan2(a.y - pl.freeAt.y, a.x - pl.freeAt.x)
                        let want = AimPopupLayer.angleFromEnd(along: t, box: ab, metrics: m)
                        if abs(d - want) > 6 || d < m.angleFromEnd - 6 { far.append("\(what): \(Int(d)) pt, not \(Int(want))") }
                        XCTAssertGreaterThanOrEqual(AimPopupLayer.targets(point: pl.at, base: pl.freeAt, metrics: m).clearance(a, ab),
                                                    LoadGizmoMath.targetGap, "★ \(what): never on a touch target")
                        XCTAssertTrue(view.contains(CGRect(x: a.x - ab.width / 2, y: a.y - ab.height / 2, width: ab.width, height: ab.height)),
                                      "★ \(what): the angle in the view")
                        checked += 1
                    }
                }
            }
        }
        XCTAssertEqual(checked, 6 * 27 * 2 * 34)
        XCTAssertTrue(far.isEmpty, "★ beside the round end, about 75 pt from it on the 13″, scaled with the page — \(far.count) not: \(far.prefix(8))")
    }

    /// ★ His ruling H1 (12-12): the angle's way from the arrow's round end scales with the page, as the gizmo does — its share
    /// of the gizmo on the 11″ and the mini the 13″'s (within the angle's 6 pt), stepped out only where its box (a 44 pt
    /// target as it opens) would otherwise reach the round end's 44 pt target, and then only as far as that needs. Each way up:
    /// straight in, 15°, his 30° load moved off its faces, −30° and 45°, Push and Pull. Red control: the old fixed 75 pt puts
    /// the angle 8 to 9 pt further out than that on the 11″ and the mini.
    func testTheAngleKeepsItsShareOfTheGizmoOnEverySize() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let centre = SIMD3<Float>(0, 0, 20)
        let L = LoadArrow3D.length(forRadius: 71)
        var checked = 0, off: [String] = [], stepped: [String] = []
        for landscape in [true, false] {
            let sizes = Self.screens.filter { ($0.1.width > $0.1.height) == landscape }
            XCTAssertEqual(sizes.count, 3)
            for (deg, o) in [(Float(0), SIMD3<Float>.zero), (15, .zero), (30, 12 * side.up + 10 * side.right), (-30, .zero), (45, .zero)] {
                for push in [true, false] {
                    let rest = AimPopupLayer.rest(straightIn: straight, tipAtPoint: push)
                    let dir = LoadWizardMath.direction(angle: deg, current: rest, straightIn: rest, side: side)
                    var share13: CGFloat?   // the 13″'s angle's way over its gizmo's size (its arrowheads' middles)
                    for (name, screen) in sizes {
                        let m = LoadGizmoMetrics(screen: screen), size = Self.wizardCanvas(screen)
                        let pl = AimPopupLayer.placed(side: side, point: centre + o, centre: centre, dir: dir, tipAtPoint: push,
                                                      straightIn: straight, near: centre + o - side.up * simd_dot(o, side.up), angle: deg,
                                                      arrowLength: L, size: size, metrics: m)
                        let a = pl.marks.angle, d = hypot(a.x - pl.freeAt.x, a.y - pl.freeAt.y)
                        let t = atan2(a.y - pl.freeAt.y, a.x - pl.freeAt.x)
                        let what = "\(name), \(Int(deg))° \(push ? "push" : "pull")"
                        guard let s13 = share13 else {
                            XCTAssertEqual(d, LoadGizmoMetrics.angleFromEnd, accuracy: 6, "\(what): 75 pt on the 13″")
                            share13 = d / m.headCentre
                            continue
                        }
                        // its share of this gizmo, or — only where that box would reach the round end's target — the least way clear
                        let share = s13 * m.headCentre
                        let want = AimPopupLayer.angleFromEnd(along: t, box: pl.angleBox, metrics: m, at: share)
                        if abs(d - want) > 6 { off.append("\(what): \(Int(d)) pt, not \(Int(want)) (its share \(Int(share)))") }
                        if want > share + 6 { stepped.append("\(what): \(Int(want.rounded())) pt (its share \(Int(share.rounded())))") }
                        checked += 1
                    }
                }
            }
        }
        XCTAssertEqual(checked, 2 * 5 * 2 * 2)
        XCTAssertTrue(off.isEmpty, "★ the angle's share of the gizmo as on the 13″ (H1), stepped out only off the round end's target — \(off.count) not: \(off)")
        print("H1 stepped out for the round end's 44 pt target: \(stepped.count) of \(checked): \(stepped.prefix(4))")
    }

    /// ★ (The independent review of 17980dbe, B4) His screen rule ("nothing that fits on the larger screen is pushed out on a
    /// smaller one"): the view's framing is the 13-inch iPad's on the 11″ and the mini — the gizmo at the same place in the
    /// canvas (within about 1 % of it: the room the view keeps round the gizmo is its touch targets', a finger on every iPad,
    /// so on the mini, where they stop shrinking, the gizmo can sit up to 1.5 % off), and no edge of his pad (100 mm across, 20 mm deep under the faces) that the 13″ shows pushed
    /// out of view — straight in, his 30° load moved off its faces, and 90° (the arrow along the faces: the review of b12cd961,
    /// B5), Push and Pull, each way up. (The round end's room for the angle moves the view only where the angle cannot sit
    /// beside the round end on the fit's own framing: a load moved far off its faces.)
    func testTheFramingIsTheSameOnEverySize() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let centre = SIMD3<Float>(0, 0, 20)
        let L = LoadArrow3D.length(forRadius: 71)
        let pad: [SIMD3<Float>] = [(-50, -20), (50, -20), (-50, 0), (50, 0)].map { centre + Float($0.0) * side.right + Float($0.1) * side.up }
        let names = ["left", "right", "top", "bottom"]
        var checked = 0
        for landscape in [true, false] {
            let sizes = Self.screens.filter { ($0.1.width > $0.1.height) == landscape }
            XCTAssertEqual(sizes.count, 3)
            for (state, deg, o) in [("straight in", Float(0), SIMD3<Float>.zero), ("his 30°", 30, 12 * side.up + 10 * side.right),
                                    ("90°", 90, .zero)] {
                for push in [true, false] {
                    let rest = AimPopupLayer.rest(straightIn: straight, tipAtPoint: push)
                    let dir = LoadWizardMath.direction(angle: deg, current: rest, straightIn: rest, side: side)
                    var at13: (gizmo: CGPoint, edges: [CGFloat])?
                    for (name, screen) in sizes {
                        let m = LoadGizmoMetrics(screen: screen), size = Self.wizardCanvas(screen)
                        let pl = AimPopupLayer.placed(side: side, point: centre + o, centre: centre, dir: dir, tipAtPoint: push,
                                                      straightIn: straight, near: centre + o - side.up * simd_dot(o, side.up), angle: deg,
                                                      arrowLength: L, size: size, metrics: m)
                        let gizmo = CGPoint(x: pl.at.x / size.width, y: pl.at.y / size.height)
                        let q = pad.map { pl.fit.pt(side.project($0)) }
                        let xs = q.map(\.x), ys = q.map(\.y)
                        // how far each of the pad's edges sits inside the canvas (pt; below zero, cut off)
                        let edges = [xs.min()!, size.width - xs.max()!, ys.min()!, size.height - ys.max()!]
                        let what = "\(name), \(state) \(push ? "push" : "pull")"
                        // ★ (the review of b12cd961, B5) on or near its faces the angle sits beside the round end on the fit's
                        // own framing, so the view never moves for its room — on any iPad, either way up
                        XCTAssertFalse(pl.roomMade, "★ \(what): the view moved for the angle's room, which a load on its faces never needs")
                        // (at 90° the arrow lies along the faces, so the gizmo's room — its 44 pt touch targets, which stop
                        // shrinking on the mini — sets the framing across: the fit's own drift there is 1.6 %, the view unmoved)
                        let tol: CGFloat = deg == 90 ? 0.02 : 0.015
                        if let f = at13 {
                            XCTAssertEqual(gizmo.x, f.gizmo.x, accuracy: tol, "★ \(what): the gizmo across the canvas as on the 13″")
                            XCTAssertEqual(gizmo.y, f.gizmo.y, accuracy: tol, "★ \(what): the gizmo down the canvas as on the 13″")
                            for (i, e) in edges.enumerated() where f.edges[i] >= 4 {
                                XCTAssertGreaterThanOrEqual(e, 0, "★ \(what): the pad's \(names[i]) edge, shown on the 13″, cut off (\(e) pt)")
                            }
                        } else {
                            at13 = (gizmo, edges)
                            // (at 90° the arrow lies along the faces, so the 13″ may frame the pad's bottom closer than 4 pt)
                            if deg != 90 { XCTAssertGreaterThanOrEqual(edges[3], 4, "\(what): the pad's bottom edge in view on the 13″") }
                        }
                        checked += 1
                    }
                }
            }
        }
        XCTAssertEqual(checked, 2 * 3 * 2 * 3)
    }

    /// ★ (The independent review of 06487648, B2) His screen rule ("a smaller screen is the larger screen scaled evenly; no
    /// reflow"): every label's distances are the 13-inch iPad's scaled with the page, so each sits on the same side of its line
    /// on the 13″, the 11″ and the mini — the angle beside the arrow, each leg's length beside its leg — and as far off its leg
    /// in the page's own measure. Straight in, 15°, his 30° load moved off its faces, −30° and 45°, Push and Pull, each way up.
    /// (Those states only: the 44 pt guards can still move a label to its other side on a smaller iPad for some other angles
    /// and moves. The angle's way from the round end is testTheAngleKeepsItsShareOfTheGizmoOnEverySize's: his ruling H1.)
    func testTheLabelsKeepTheirSidesOnEverySize() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let centre = SIMD3<Float>(0, 0, 20)
        let L = LoadArrow3D.length(forRadius: 71)
        func cross(_ a: CGPoint, _ z: CGPoint, _ q: CGPoint) -> CGFloat { (z.x - a.x) * (q.y - a.y) - (z.y - a.y) * (q.x - a.x) }
        /// The side of the line `a`→`z` that `q` is on, and how far off it, in the 13-inch iPad's points.
        func off(_ a: CGPoint, _ z: CGPoint, _ q: CGPoint, k: CGFloat) -> (side: Bool, by: CGFloat) {
            let c = cross(a, z, q), l = max(hypot(z.x - a.x, z.y - a.y), 1e-6)
            return (c > 0, abs(c) / l / k)
        }
        var checked = 0
        for landscape in [true, false] {
            let sizes = Self.screens.filter { ($0.1.width > $0.1.height) == landscape }
            XCTAssertEqual(sizes.count, 3)
            for (deg, o) in [(Float(0), SIMD3<Float>.zero), (15, .zero), (30, 12 * side.up + 10 * side.right), (-30, .zero), (45, .zero)] {
                for push in [true, false] {
                    let rest = AimPopupLayer.rest(straightIn: straight, tipAtPoint: push)
                    let dir = LoadWizardMath.direction(angle: deg, current: rest, straightIn: rest, side: side)
                    var first: [String: (side: Bool, by: CGFloat)] = [:]
                    for (name, screen) in sizes {
                        let m = LoadGizmoMetrics(screen: screen), size = Self.wizardCanvas(screen)
                        let pl = AimPopupLayer.placed(side: side, point: centre + o, centre: centre, dir: dir, tipAtPoint: push,
                                                      straightIn: straight, near: centre + o - side.up * simd_dot(o, side.up), angle: deg,
                                                      arrowLength: L, size: size, metrics: m)
                        var labels = ["the angle": off(pl.freeAt, pl.at, pl.marks.angle, k: m.k)]
                        if AimPopupLayer.legShown(pl.freeAt, pl.cornerAt, length: pl.tri.upLeg, metrics: m) {
                            labels["the upright leg's length"] = off(pl.freeAt, pl.cornerAt, pl.marks.up, k: m.k)
                        }
                        if AimPopupLayer.legShown(pl.cornerAt, pl.facesAt, length: pl.tri.acrossLeg, metrics: m) {
                            labels["the faces' leg's length"] = off(pl.cornerAt, pl.facesAt, pl.marks.across, k: m.k)
                        }
                        let what = "\(name), \(Int(deg))° \(push ? "push" : "pull")"
                        for (label, now) in labels {
                            guard let was = first[label] else { first[label] = now; continue }
                            XCTAssertEqual(now.side, was.side, "★ \(what): \(label) on the other side of its line from the 13″'s")
                            if label != "the angle" {   // (the angle's way: its share of the gizmo, stepped out off the round end's target: H1)
                                XCTAssertEqual(now.by, was.by, accuracy: 2, "★ \(what): \(label) as far off its leg as on the 13″, scaled")
                            }
                            checked += 1
                        }
                    }
                }
            }
        }
        XCTAssertGreaterThan(checked, 40)
    }

    /// ★ Round 3 (his his-triangle-dashed-arc.png): the triangle at the arrow's round end (its base) — the upright leg from the
    /// base down to the faces' level, the leg along the faces to their middle, the square at that corner straight below the base,
    /// the slant; the legs are the base's own offsets from the faces' middle (X / Y / Z place the tip). They sway a little and
    /// slowly, and not at all with Reduce Motion.
    func testTheBlueprintLines() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let r = LoadWizardMath.reference(straightIn: straight, side: side)
        let offset = 12 * side.up + 10 * side.right + 3 * side.look   // the look's part is out of the view
        let centre = SIMD3<Float>(5, -7, 20)
        let d30 = LoadWizardMath.direction(angle: 30, current: straight, straightIn: straight, side: side)
        let tip = centre + offset, base = tip - d30 * 15   // a Push, 15 mm long in the view: its base up the arrow
        let b = LoadBlueprint(base: side.project(base), faces: side.project(centre), reference: r)
        let baseOff = side.project(base) - side.project(centre)
        XCTAssertEqual(b.upLeg, abs(baseOff.y), accuracy: 1e-4, "★ the upright leg: the base's height over the faces")
        XCTAssertEqual(b.upLeg, 12 + 15 * cos(Float.pi / 6), accuracy: 1e-3, "… 12 + 15 cos 30°")
        XCTAssertEqual(b.acrossLeg, abs(baseOff.x), accuracy: 1e-4, "★ the leg along the faces: the base's move across")
        XCTAssertEqual(b.acrossLeg, abs(10 - 15 * sin(Float.pi / 6)), accuracy: 1e-3, "… 10 − 15 sin 30°")
        XCTAssertEqual(b.slant, simd_length(baseOff), accuracy: 1e-4, "★ the slant: base to the faces' middle")
        XCTAssertEqual(b.corner.x, b.base.x, accuracy: 1e-5, "★ the square: straight below the base")
        XCTAssertEqual(b.corner.y, b.faces.y, accuracy: 1e-5, "… level with the faces")
        let rd = LoadGizmoMath.readout(offset: offset, side: side, unit: .millimetres)
        XCTAssertNotEqual(Float(rd.up), b.upLeg, "the legs measure from the base; X / Y / Z (and the gizmo's numbers) the tip")
        // a load on a side face: the leg runs along its straight-in way (across the view), the other along the face
        let sideways = LoadBlueprint(base: SIMD2(30, 8), faces: SIMD2(0, 0), reference: SIMD2(-1, 0))
        XCTAssertEqual(sideways.corner, SIMD2<Float>(0, 8), "★ any face: the corner where the straight-in leg meets the face")
        XCTAssertEqual(sideways.upLeg, 30, accuracy: 1e-5); XCTAssertEqual(sideways.acrossLeg, 8, accuracy: 1e-5)
        // the drift: small, slow, smooth; still with Reduce Motion
        let a = LoadBlueprint.sway(t: 1, phase: 0, length: 200, still: false)
        let a2 = LoadBlueprint.sway(t: 1.7, phase: 0, length: 200, still: false)
        XCTAssertLessThanOrEqual(abs(a), LoadBlueprint.drift)
        XCTAssertNotEqual(a, a2, "★ it moves")
        XCTAssertLessThan(abs(LoadBlueprint.sway(t: 1 + 1 / 30, phase: 0, length: 200, still: false) - a), 0.2, "★ a drift, never a flicker")
        XCTAssertEqual(LoadBlueprint.sway(t: 1.7, phase: 0, length: 200, still: true), 0, "★ Reduce Motion: still")
    }

    /// ★ Round 3 (his 12-11 words on the hold): "different coloured shafts" — each load of a group its own shade (the first the
    /// group's colour), and "literally just a scroll bar": up the bar is up the cascade, a stop a load, the finger's slide picks.
    func testTheShadesAndTheHoldBar() throws {
        let blue = RGBA(47, 128, 255)
        XCTAssertEqual(LoadArrowLayout.shade(blue, index: 0), blue, "★ the first load: the group's colour")
        let shades = (0..<6).map { LoadArrowLayout.shade(blue, index: $0) }
        for i in shades.indices { for j in shades.indices where j > i {
            let d = abs(shades[i].r - shades[j].r) + abs(shades[i].g - shades[j].g) + abs(shades[i].b - shades[j].b)
            XCTAssertGreaterThan(d, 0.05, "★ loads \(i) and \(j): their own shades")
        } }
        for i in 1..<shades.count {
            XCTAssertGreaterThan(shades[i].r + shades[i].g, shades[i - 1].r + shades[i - 1].g, "★ each further load a step lighter (seen on the dark scene)")
        }
        // the project's loads wear them
        let p = project()
        let g = load(p, [0], .push)
        _ = try XCTUnwrap(p.force.addExtraLoad(g)); _ = try XCTUnwrap(p.force.addExtraLoad(g))
        let group = try XCTUnwrap(p.selection.groups.first)
        let colours = p.loadArrows3D([group]).map(\.arrow.colour)
        XCTAssertEqual(colours, (0..<3).map { LoadArrowLayout.shade(p.force.tint(for: group), index: $0) }, "★ each its shade")
        // the bar: a slide of a stop up is the next longer shaft; it holds at the ends
        XCTAssertEqual(LoadHoldBar.index(start: 1, translation: 0, count: 3), 1)
        XCTAssertEqual(LoadHoldBar.index(start: 1, translation: -LoadHoldBar.step, count: 3), 2, "★ up the bar: the longer shaft")
        XCTAssertEqual(LoadHoldBar.index(start: 1, translation: LoadHoldBar.step * 0.6, count: 3), 0, "★ down: the shorter")
        XCTAssertEqual(LoadHoldBar.index(start: 1, translation: -10 * LoadHoldBar.step, count: 3), 2, "held at the top")
        XCTAssertEqual(LoadHoldBar.index(start: 1, translation: 10 * LoadHoldBar.step, count: 3), 0, "held at the bottom")
        // beside the finger, its start stop level with it; in the view
        let view = CGRect(x: 0, y: 0, width: 1000, height: 800)
        let c = LoadHoldBar.centre(at: CGPoint(x: 400, y: 300), count: 3, start: 1, bounds: view)
        XCTAssertEqual(c.x, 400 + LoadHoldBar.beside, accuracy: 1e-6, "★ beside the pile")
        XCTAssertEqual(c.y, 300, accuracy: 1e-6, "★ its middle stop under the finger")
        let edge = LoadHoldBar.centre(at: CGPoint(x: 990, y: 790), count: 3, start: 0, bounds: view)
        XCTAssertLessThan(edge.x, 990, "at the right edge: on the other side")
        XCTAssertLessThanOrEqual(edge.y + 1.5 * LoadHoldBar.step, view.maxY, "inside the view")
        // the layout lifts the presented shaft and shows it solid
        _ = c
    }

    /// The placing view's canvas (pt) on a screen: the card 0.9 of it, less its padding, its two rows above and the fields
    /// column beside, all scaled evenly with the page (★ his screen rule) but the rows' 44 pt targets (LoadPlacementHostedTests
    /// checks this against the page).
    static func wizardCanvas(_ screen: CGSize) -> CGSize {
        let k = LoadGizmoMetrics(screen: screen).k
        let pad = 2 * DS.Space.xl * k, rows = 2 * (44 + 4 * k) + 2 * DS.Space.m * k
        return CGSize(width: screen.width * AimPopupLayer.share - pad - AimPopupLayer.fieldsWidth * k - DS.Space.m * k,
                      height: screen.height * AimPopupLayer.share - pad - rows)
    }

    /// The iPads: 13″, 11″ and the mini, each both ways up (pt).
    static let screens: [(String, CGSize)] = [("13 landscape", CGSize(width: 1376, height: 1032)), ("13 portrait", CGSize(width: 1032, height: 1376)),
                                              ("11 landscape", CGSize(width: 1180, height: 820)), ("11 portrait", CGSize(width: 820, height: 1180)),
                                              ("mini landscape", CGSize(width: 1133, height: 744)), ("mini portrait", CGSize(width: 744, height: 1133))]

    /// ★ (The independent review of round 3, findings 1 and 4; its missing test (a)) In the placing view, the angle by the arc
    /// and each arrowhead's number box opened in place keep clear of every touch target there — the gizmo's dot and ring's band,
    /// its four arrowheads, the arrow's round end, and, for a box, the angle — and lie wholly in the view: every 15° from −180°
    /// to 180°, Push and Pull, on the load's faces and moved off them, on the 13″, the 11″ and the iPad mini, both ways up.
    func testTheAngleAndTheBoxesClearTheTouchTargets() {
        let side = LoadWizardView.left.side(up: SIMD3(0, 0, 1))
        let straight = SIMD3<Float>(0, 0, -1)
        let centre = SIMD3<Float>(0, 0, 20)
        let offsets: [SIMD3<Float>] = [.zero, 12 * side.up + 10 * side.right, 3 * side.up, -18 * side.right, 40 * side.up - 25 * side.right,
                                       70 * side.up + 35 * side.right]
        let arrowLength = LoadArrow3D.length(forRadius: 71)   // his pad's
        var checked = 0
        for (name, screen) in Self.screens {
            let size = Self.wizardCanvas(screen), m = LoadGizmoMetrics(screen: screen)
            let view = CGRect(origin: .zero, size: size).insetBy(dx: -0.5, dy: -0.5)
            for deg in stride(from: Float(-180), through: 180, by: 15) {
                let dir = LoadWizardMath.direction(angle: deg, current: straight, straightIn: straight, side: side)
                for push in [true, false] {
                    for o in offsets {
                        let near = centre + o - side.up * simd_dot(o, side.up)   // the faces under it (a broad top face)
                        let shown = LoadWizardMath.angle(dir, straightIn: AimPopupLayer.rest(straightIn: straight, tipAtPoint: push), side: side)
                        let pl = AimPopupLayer.placed(side: side, point: centre + o, centre: centre, dir: dir, tipAtPoint: push,
                                                      straightIn: straight, near: near, angle: shown, arrowLength: arrowLength, size: size,
                                                      metrics: m)
                        let what = "\(name), \(Int(deg))° \(push ? "push" : "pull"), moved \(o)"
                        let targets = AimPopupLayer.targets(point: pl.at, base: pl.freeAt, metrics: m)
                        let a = pl.marks.angle, ab = pl.angleBox
                        XCTAssertGreaterThanOrEqual(ab.height, 44, "the angle's box: a finger tall")
                        XCTAssertGreaterThanOrEqual(targets.clearance(a, ab), 0, "★ \(what): the angle on a touch target")
                        let angleRect = CGRect(x: a.x - ab.width / 2, y: a.y - ab.height / 2, width: ab.width, height: ab.height)
                        XCTAssertTrue(view.contains(angleRect), "★ \(what): the angle in the view (\(angleRect), \(size))")
                        for axis in LoadGizmoAxis.allCases {
                            let v = LoadGizmoMath.along(axis, offset: o, side: side, unit: .millimetres)
                            let box = AimPopupLayer.fieldBox(FlexNumberSpec.format(v, decimals: 1), unit: "mm", k: m.k)
                            let at = AimPopupLayer.fieldSpot(axis, point: pl.at, base: pl.freeAt, angle: a, angleBox: ab, box: box, size: size,
                                                             metrics: m)
                            var all = targets
                            all.boxes.append(angleRect)
                            XCTAssertGreaterThanOrEqual(all.clearance(at, box), 0, "★ \(what): the \(axis.title) box on a touch target")
                            XCTAssertTrue(view.contains(CGRect(x: at.x - box.width / 2, y: at.y - box.height / 2, width: box.width, height: box.height)),
                                          "★ \(what): the \(axis.title) box in the view")
                            checked += 1
                        }
                    }
                }
            }
        }
        XCTAssertEqual(checked, 6 * 25 * 2 * 6 * 4)
        // the clearance itself: a box and a disc, a box and a box
        XCTAssertEqual(LoadGizmoMath.clearance(CGPoint(x: 100, y: 0), CGSize(width: 40, height: 20), disc: .zero, 66), 14, accuracy: 1e-9)
        XCTAssertEqual(LoadGizmoMath.clearance(CGPoint(x: 30, y: 40), CGSize(width: 20, height: 20), disc: .zero, 10), hypot(20, 30) - 10, accuracy: 1e-9)
        XCTAssertLessThan(LoadGizmoMath.clearance(CGPoint(x: 70, y: 0), CGSize(width: 20, height: 20), disc: .zero, 66), 0, "overlapping")
        XCTAssertEqual(LoadGizmoMath.clearance(CGPoint(x: 50, y: 0), CGSize(width: 20, height: 20), box: CGRect(x: 0, y: -10, width: 20, height: 20)), 20,
                       accuracy: 1e-9)
        XCTAssertLessThan(LoadGizmoMath.clearance(CGPoint(x: 25, y: 0), CGSize(width: 20, height: 20), box: CGRect(x: 0, y: -10, width: 20, height: 20)), 0)
    }

    /// ★ (The independent review of round 3, finding 5) The picked load's "+" and wizard button keep clear of every other load's
    /// free end by its whole touch target (a finger) and the gap — not only its drawn disc — at 8 camera angles.
    func testTheButtonsClearTheGhostsTouchTargets() throws {
        let p = project()
        let g = load(p, [0], .push)
        p.force.setAim(g, .vector(simd_normalize(SIMD3(0.3, 0.2, -1))))
        for _ in 0..<3 { let e = try XCTUnwrap(p.force.addExtraLoad(g)); p.force.setExtraDirection(g, e, .push) }
        let bounds = CGRect(origin: .zero, size: size)
        let t = LoadArrowLayout.touch
        for k in 0..<8 {
            let proj = camera(az: Float(k) * .pi / 4, el: 0.45)
            let all = screens(p, picked: g.uuidString, proj)
            let s = try XCTUnwrap(all.first { $0.picked })
            XCTAssertTrue(s.load.isAim)
            let slots = LoadArrowLayout.buttonSlots(for: s, in: all, bounds: bounds)
            let buttons = [try XCTUnwrap(slots.wizard, "★ an Aim load: its wizard button"), slots.plus]
                .map { CGRect(x: $0.x - t / 2, y: $0.y - t / 2, width: t, height: t) }
            XCTAssertFalse(buttons[0].intersects(buttons[1]), "angle \(k * 45)°: the two buttons apart")
            for ghost in all where ghost.id != s.id {
                let target = CGRect(x: ghost.tag.x - t / 2, y: ghost.tag.y - t / 2, width: t, height: t)
                for b in buttons {
                    XCTAssertFalse(b.intersects(target.insetBy(dx: -LoadArrowLayout.gap + 0.01, dy: -LoadArrowLayout.gap + 0.01)),
                                   "★ angle \(k * 45)°: a button on a ghost's 44 pt target (or within the gap)")
                }
            }
        }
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
