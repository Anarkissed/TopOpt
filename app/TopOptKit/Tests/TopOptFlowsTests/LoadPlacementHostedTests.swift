// LoadPlacementHostedTests — release 30, the load placement rework (his 12-09 notes, his answers of 12-10; plan
// load-placement-plan.md "Tests"), on his A1 pad's real page (AppBuildHost: the whole workspace offscreen, real clicks).
// The wizard button only on the picked Aim load, beside its arrow; the gizmo there with no wizard first; the wizard's Left /
// Right / Top, its fields and its mm / in; a ghost's tag picks it; "+" brings the new load to the middle of the Selections list.
// (A synthesised drag or hold never reaches a gesture in the offscreen window: those are LoadPlacementTests' maths.)
// Red control: before release 30 there was no tag, no wizard button and no gizmo before the wizard; "+" left the list alone.
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
import MetalKit
import ImageIO
import simd
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class LoadPlacementHostedTests: XCTestCase {

    func page(_ size: CGSize = AppBuildHost.landscape13) throws -> (AppBuildHost, ProjectModel, UUID) {
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        let top = try XCTUnwrap(p.selection.groups.first { $0.name == "Top" }).id   // his 10 kg load on the pad's top
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: size, test: self)
        addTeardownBlock { @MainActor in AimPopups.shared.close(); AimPopups.shared.view = .left; AimPopups.shared.picked = nil }
        h.pump(3)
        return (h, p, top)
    }

    func testTheWizardButtonAndTheGizmoOnTheAimLoadOnly() throws {
        for size in [AppBuildHost.landscape13, AppBuildHost.portrait11] {
            let (h, p, top) = try page(size)
            let what = "\(size)"
            p.force.setDirection(top, .push)
            p.selection.setActive(top)
            h.pump(1)
            _ = try h.onScreen("loadTag-\(top.uuidString)", "\(what): ★ the arrow's lettered tag")
            XCTAssertNil(h.frames.all["loadWizardButton-\(top.uuidString)"], "\(what): ★ a Push into its face: no wizard button")
            XCTAssertNil(h.frames.all["loadAimGizmo"], "\(what): ★ nor a gizmo")
            // made an Aim load: the gizmo and the wizard button, no wizard needed first
            p.force.setAim(top, .vector(simd_normalize(SIMD3(0.4, 0.1, -1))))
            h.pump(1)
            let button = try h.probe("loadWizardButton-\(top.uuidString)", "\(what): ★ the wizard button", minHit: 44)
            let tag = try h.onScreen("loadTag-\(top.uuidString)", "\(what): its tag")
            XCTAssertFalse(button.intersects(tag), "\(what): ★ beside the arrow, not on its tag")
            _ = try h.onScreen("loadAimGizmo", "\(what): ★ the gizmo, always there on the picked Aim load")
            XCTAssertNil(h.frames.all["aimHandle-\(top.uuidString)"], "\(what): ★ no rotate icon")
            // the button opens the wizard: one flat view at a time, Left / Right / Top
            h.click(CGPoint(x: button.midX, y: button.midY), settle: 1)
            XCTAssertEqual(AimPopups.shared.open?.group, top, "\(what): ★ the wizard opens")
            let drawnBy = Date().addingTimeInterval(30)
            while h.frames.all["aimHandle"] == nil, Date() < drawnBy { h.pump(0.5) }
            for v in LoadWizardView.allCases { _ = try h.probe("loadWizardView-\(v.rawValue)", "\(what): ★ \(v.title)", minHit: 44) }
            try h.tap("loadWizardView-top", "\(what): Top", settle: 1)
            XCTAssertEqual(AimPopups.shared.view, .top, "\(what): ★ the top view")
            while h.frames.all["aimHandle"] == nil, Date() < drawnBy { h.pump(0.5) }
            for f in ["angle", "x", "y", "z"] { _ = try h.onScreen("loadWizardField-\(f)", "\(what): ★ the \(f) field") }
            _ = try h.onScreen("loadWizardGap", "\(what): ★ the gap")
            // the unit: millimetres (a STEP part), switched to inches and kept in the project
            XCTAssertEqual(p.force.placeUnitShown, .millimetres)
            try h.tap("loadWizardUnit-in", "\(what): ★ in", settle: 0.6)
            XCTAssertEqual(p.force.placeUnit, .inches, "\(what): ★ remembered in the project")
            // his 30° load, 12 mm up and 10 mm across, on Left
            let tg = try XCTUnwrap(p.selection.groups.first { $0.id == top })
            let n = try XCTUnwrap(p.loadArrowNormal(tg, aim: nil))
            let side = LoadWizardView.left.side(up: -(p.force.gravity.map { simd_normalize($0) } ?? SIMD3<Float>(0, 0, -1)))
            p.force.setAim(top, .vector(LoadWizardMath.direction(angle: 30, current: -n, straightIn: -n, side: side)))
            try h.tap("loadWizardView-left", "\(what): Left", settle: 1)
            while h.frames.all["aimHandle"] == nil, Date() < drawnBy { h.pump(0.5) }
            let l = try XCTUnwrap(p.loads(of: tg).first)
            p.setLoadPoint(l, offset: 12 * side.up + 10 * side.right)
            h.pump(1.5)
            // ★ round 3 (his drawings): the triangle at the arrow's round end, each leg with its length; no line from the tip
            _ = try h.onScreen("loadWizardLeg-up", "\(what): ★ the upright leg's length")
            _ = try h.onScreen("loadWizardLeg-across", "\(what): ★ the length of the leg along the faces")
            XCTAssertNil(h.frames.all["loadWizardGapLabel"], "\(what): ★ the tip's lines are gone")
            // ★ one gizmo (his drawing): four arrowheads, the ring and the dot round the point, each a finger; no numbers at rest
            var heads: [LoadGizmoAxis: CGRect] = [:]
            for a in LoadGizmoAxis.allCases { heads[a] = try h.probe("loadGizmo-\(a.rawValue)", "\(what): ★ \(a.title)", minHit: 44) }
            let ring = try h.onScreen("loadGizmoRing", "\(what): ★ the ring")
            let dot = try h.probe("aimMoveHandle", "\(what): ★ the dot", minHit: 44)
            let m = LoadGizmoMetrics(screen: size)   // ★ his 9c: the gizmo scaled evenly with the page, its targets a finger still
            XCTAssertGreaterThanOrEqual(ring.width, 2 * m.ringHit.upperBound - 1, "\(what): ★ the ring's band, a finger deep")
            XCTAssertEqual(dot.midX, ring.midX, accuracy: 1, "\(what): the dot in the ring's middle")
            XCTAssertEqual(dot.midY, ring.midY, accuracy: 1)
            for (a, f) in heads {
                XCTAssertEqual(hypot(f.midX - dot.midX, f.midY - dot.midY), m.radius, accuracy: 1, "\(what): \(a.title) on its line")
            }
            _ = try h.probe("loadGizmoProtractor", "\(what): ★ the angle by the arc", minHit: 44)
            XCTAssertNil(h.frames.all["loadGizmoNumber-up"], "\(what): ★ no numbers on the gizmo at rest")
            // ★ a tap on an arrowhead: its number in place beside it (no card); on the angle: its number in place
            try h.tap("loadGizmo-up", "\(what): Up", settle: 0.8)
            XCTAssertEqual(AimPopups.shared.gizmoField, .move(.up), "\(what): ★ the Up number opens")
            let field = try h.onScreen("loadGizmoInline-up", "\(what): ★ its number, in place")
            let up = try XCTUnwrap(heads[.up])
            XCTAssertLessThan(hypot(field.midX - up.midX, field.midY - up.midY), 130, "\(what): ★ beside the Up arrowhead")
            XCTAssertFalse(field.intersects(up.insetBy(dx: 4, dy: 4)), "\(what): not over it")
            XCTAssertNil(h.frames.all["loadGizmoField"], "\(what): ★ no card")
            let angleMark = try h.onScreen("loadGizmoProtractor", "\(what): the angle")
            try h.tap("loadGizmoProtractor", "\(what): the angle", settle: 0.8)
            XCTAssertEqual(AimPopups.shared.gizmoField, .angle, "\(what): ★ the angle's number opens")
            let angleField = try h.onScreen("loadGizmoInline-angle", "\(what): ★ the angle's number, in place")
            XCTAssertLessThan(hypot(angleField.midX - angleMark.midX, angleField.midY - angleMark.midY), 2, "\(what): ★ where the angle was")
            AimPopups.shared.gizmoField = nil
            h.pump(0.5)
            try h.tap("aimDone", "\(what): ★ Done", settle: 1)
            XCTAssertNil(AimPopups.shared.open, "\(what): ★ back to the main view")
            _ = try h.onScreen("loadWizardButton-\(top.uuidString)", "\(what): ★ the button is there to open it again")
            p.force.setPlaceUnit(.millimetres)
        }
    }

    /// ★ (The independent review of round 3, findings 1 and 4) On the page, on the 13″, the 11″ and the iPad mini: the placing
    /// view's canvas is the one LoadPlacementTests sweeps; for a load just made Aim (straight in, on its faces) and his 30° load
    /// moved off them, the angle by the arc and each arrowhead's number opened in place keep clear of the gizmo's touch targets,
    /// the round end's and the angle's, and are no bigger than the room kept for them.
    func testTheAngleAndTheBoxesOnThePage() throws {
        var at13: [String: CGSize] = [:]   // each number box as drawn on the 13-inch iPad
        for screen in [AppBuildHost.landscape13, AppBuildHost.landscape11, CGSize(width: 744, height: 1133)] {
            let (h, p, top) = try page(screen)
            p.force.setDirection(top, .push)
            let tg = try XCTUnwrap(p.selection.groups.first { $0.id == top })
            let n = try XCTUnwrap(p.loadArrowNormal(tg, aim: nil))
            let side = LoadWizardView.left.side(up: -(p.force.gravity.map { simd_normalize($0) } ?? SIMD3<Float>(0, 0, -1)))
            func set(_ deg: Float, _ offset: SIMD3<Float>?) throws {
                p.force.setAim(top, .vector(LoadWizardMath.direction(angle: deg, current: -n, straightIn: -n, side: side)))
                p.setLoadPoint(try XCTUnwrap(p.loads(of: tg).first), offset: offset)
            }
            try set(0, nil)
            p.selection.setActive(top)
            AimPopups.shared.picked = top.uuidString
            AimPopups.shared.view = .left
            AimPopups.shared.show(try XCTUnwrap(p.loads(of: tg).first))
            let by = Date().addingTimeInterval(30)
            while h.frames.all["loadGizmo-up"] == nil, Date() < by { h.pump(0.5) }
            h.pump(1)
            let canvas = try h.onScreen("aimCanvas", "\(screen): the placing view")
            let sized = LoadPlacementTests.wizardCanvas(screen)
            XCTAssertEqual(canvas.width, sized.width, accuracy: 1.5, "\(screen): ★ the canvas LoadPlacementTests sweeps")
            XCTAssertEqual(canvas.height, sized.height, accuracy: 1.5, "\(screen): ★ the canvas LoadPlacementTests sweeps")
            // ★ his screen rule: the fields column and the Done pill the 13-inch iPad's scaled evenly; their targets 44 pt
            let k = LoadGizmoMetrics(screen: screen).k
            let column = try h.onScreen("loadWizardFields", "\(screen): the fields column")
            XCTAssertEqual(column.width, AimPopupLayer.fieldsWidth * k, accuracy: 1.5, "\(screen): ★ the fields column scales")
            for f in ["angle", "x", "y", "z"] {
                let row = try h.onScreen("loadWizardField-\(f)", "\(screen): the \(f) row")
                XCTAssertGreaterThanOrEqual(row.height, 44 - 0.5, "\(screen): ★ the \(f) row a finger tall")
            }
            let done = try h.onScreen("aimDone", "\(screen): Done")
            XCTAssertGreaterThanOrEqual(done.height, 44 - 0.5, "\(screen): ★ Done a finger tall")
            XCTAssertGreaterThanOrEqual(done.width, 44, "\(screen): ★ Done a finger wide")
            for (state, deg, offset) in [("straight in", Float(0), SIMD3<Float>?.none), ("his 30°", 30, 12 * side.up + 10 * side.right)] {
                try set(deg, offset)
                h.pump(1.2)
                let what = "\(screen), \(state)"
                // the touch targets, as drawn: the ring's band (with the dot) and each arrowhead, discs; the round end's
                let ring = try h.onScreen("loadGizmoRing", what)
                var discs: [(CGPoint, CGFloat)] = [(CGPoint(x: ring.midX, y: ring.midY), ring.width / 2)]
                for a in LoadGizmoAxis.allCases {
                    let f = try h.probe("loadGizmo-\(a.rawValue)", "\(what): \(a.title)", minHit: 44)
                    discs.append((CGPoint(x: f.midX, y: f.midY), f.width / 2))
                }
                let end = try h.probe("aimHandle", "\(what): the round end", minHit: 44)
                discs.append((CGPoint(x: end.midX, y: end.midY), end.width / 2))
                let angle = try h.probe("loadGizmoProtractor", "\(what): the angle", minHit: 44)
                let targets = LoadGizmoMath.Targets(discs: discs)
                XCTAssertGreaterThanOrEqual(targets.clearance(CGPoint(x: angle.midX, y: angle.midY), angle.size), 0,
                                            "★ \(what): the angle \(angle) on a touch target")
                let room = AimPopupLayer.angleBox(Float(deg), k: k)
                XCTAssertLessThanOrEqual(angle.width, room.width + 0.5, "\(what): the angle within its room")
                XCTAssertLessThanOrEqual(angle.height, room.height + 0.5)
                for a in LoadGizmoAxis.allCases {
                    AimPopups.shared.gizmoField = .move(a)
                    h.pump(0.6)
                    let box = try h.onScreen("loadGizmoInline-\(a.rawValue)", "\(what): ★ the \(a.title) number, in place")
                    var all = targets
                    all.boxes.append(angle)
                    XCTAssertGreaterThanOrEqual(all.clearance(CGPoint(x: box.midX, y: box.midY), box.size), 0,
                                                "★ \(what): the \(a.title) number \(box) on a touch target")
                    let l = try XCTUnwrap(p.loads(of: tg).first)
                    let v = LoadGizmoMath.along(a, offset: l.activeOffset, side: side, unit: .millimetres)
                    let kept = AimPopupLayer.fieldBox(FlexNumberSpec.format(v, decimals: 1), unit: "mm", k: k)
                    XCTAssertLessThanOrEqual(box.width, kept.width + 0.5, "\(what): the \(a.title) number within its room")
                    XCTAssertLessThanOrEqual(box.height, kept.height + 0.5)
                    // ★ (the review of 06487648, B1) the box as drawn is the 13-inch iPad's scaled by the page's k — its number
                    // never bigger, the same ratios — and its target still a finger tall
                    let face = try XCTUnwrap(h.frames.all["numberFieldBox-loadGizmo-\(a.rawValue)"], "\(what): the \(a.title) box's face")
                    XCTAssertEqual(face.height, NumberField.height * k, accuracy: 0.5, "★ \(what): the \(a.title) box \(k) of its 13″ height")
                    let id = "\(state) \(a.rawValue)"
                    if let w = at13[id] {   // (small type sets a little wider than its share, its optical size: within 4 %)
                        XCTAssertEqual(face.width, w.width * k, accuracy: max(1.5, 0.04 * w.width * k),
                                       "★ \(what): the \(a.title) box \(k) of its 13″ width")
                    } else {
                        at13[id] = face.size
                    }
                    let target = try XCTUnwrap(h.frames.all["numberField-loadGizmo-\(a.rawValue)"], "\(what): the \(a.title) box's target")
                    XCTAssertGreaterThanOrEqual(target.height, 44 - 0.5, "★ \(what): the \(a.title) box a finger tall")
                    AimPopups.shared.gizmoField = nil
                    h.pump(0.3)
                }
            }
            AimPopups.shared.close()
            h.pump(0.5)
        }
    }

    /// ★ A ghost is tappable: its free end picks it (and its group). ★ Round 3 (his 12-11): no tag on a ghost — only the picked
    /// load's; a hold shows only a slim bar beside the pile, and the shaft under its thumb lifts.
    func testAGhostsTagPicksIt() throws {
        let (h, p, top) = try page()
        p.force.setDirection(top, .push)
        let e = try XCTUnwrap(p.force.addExtraLoad(top))
        p.force.setExtraDirection(top, e, .push)
        p.selection.setActive(top)
        AimPopups.shared.picked = top.uuidString
        h.pump(1)
        let ghostID = top.uuidString + "-" + e.uuidString
        XCTAssertNil(h.frames.all["loadTag-\(ghostID)"], "★ round 3: no tag on a ghost")
        let ghost = try h.probe("loadGhostEnd-\(ghostID)", "★ the ghost's free end: a finger's target", minHit: 44)
        let first = try h.onScreen("loadTag-\(top.uuidString)", "the picked load's tag")
        XCTAssertGreaterThanOrEqual(hypot(ghost.midX - first.midX, ghost.midY - first.midY), LoadArrowLayout.touch - 0.5,
                                    "★ the pile cascades: a finger apart")
        AimPopups.shared.picked = nil   // the first load stays the picked one (its group's first); nil after = the click missed
        h.pump(0.5)
        h.click(CGPoint(x: ghost.midX, y: ghost.midY), settle: 1)
        XCTAssertEqual(AimPopups.shared.picked, ghostID, "★ the tap on the ghost picks it (ghost \(ghost), first \(first))")
        XCTAssertEqual(p.selection.activeGroupID, top)
        h.pump(0.6)
        _ = try h.onScreen("loadTag-\(ghostID)", "★ picked: its tag")
        XCTAssertNil(h.frames.all["loadTag-\(top.uuidString)"], "★ the other is a ghost now: no tag")
        // ★ the hold: only a slim bar beside the pile (no names list); the shaft under its thumb lifts
        let end = try h.onScreen("loadGhostEnd-\(top.uuidString)", "the first load's free end")
        let at = CGPoint(x: ghost.midX, y: ghost.midY)
        AimPopups.shared.hold = .init(ids: [ghostID, top.uuidString], index: 1, start: 0, at: at)
        h.pump(1.2)
        let bar = try h.onScreen("loadHoldBar", "★ the hold's bar")
        XCTAssertNil(h.frames.all["loadHoldList"], "★ no names list")
        XCTAssertNil(h.frames.all["loadAddOnArrow-\(top.uuidString)"], "★ only the bar is added: the + waits till the hold ends")
        XCTAssertLessThanOrEqual(bar.width, 24, "★ slim")
        XCTAssertEqual(abs(bar.midX - at.x), LoadHoldBar.beside, accuracy: 1, "★ beside the pile")
        let lifted = try h.onScreen("loadGhostEnd-\(top.uuidString)", "the presented load's free end")
        XCTAssertGreaterThan(hypot(lifted.midX - end.midX, lifted.midY - end.midY), LoadArrowLayout.liftPoints - 3, "★ under the thumb: lifted")
        AimPopups.shared.hold = nil
    }

    /// ★ His 12-09 note on img 1: "When tapping on the "+" it should always centre the new load in the Selections modal."
    func testPlusCentresTheNewLoadInTheList() throws {
        let (h, p, top) = try page()
        p.force.setDirection(top, .push)
        p.selection.setActive(top)
        h.pump(1.5)
        let plus = try h.probe("loadAddOnArrow-\(top.uuidString)", "★ the + by the arrow", minHit: 44)
        h.click(CGPoint(x: plus.midX, y: plus.midY), settle: 1.5)
        let e = try XCTUnwrap(p.force.extraLoads(top).last?.id, "★ a load added")
        XCTAssertEqual(SelectionsScroll.shared.last, ExtraLoadRows.scrollID(e), "★ the list is asked to centre it")
        XCTAssertEqual(AimPopups.shared.picked, top.uuidString + "-" + e.uuidString, "★ and it is picked")
        let rows = try h.onScreen("selectionsRows", "the list's rows")
        let block = try XCTUnwrap(h.frames.all["loadExtra-\(e.uuidString)"], "★ the new load's block is drawn")
        XCTAssertTrue(rows.insetBy(dx: -1, dy: -1).contains(CGPoint(x: block.midX, y: block.midY)), "★ in sight in the list")
        // centred where the list can scroll that far: its middle within a row of the window's middle, or the list at an end
        let centred = abs(block.midY - rows.midY) <= 44
        let atAnEnd = block.minY >= rows.minY - 1 && block.maxY <= rows.maxY + 1
        XCTAssertTrue(centred || atAnEnd, "★ brought to the middle: block \(block), rows \(rows)")
        // the Lattice stage's list is the same component (SelectionsList), so it centres the same way
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<3 { u.deleteLastPathComponent() }
        let ws = try String(contentsOf: u.appendingPathComponent("Sources/TopOptFlows/WorkspacePlaceholder.swift"), encoding: .utf8)
        XCTAssertTrue(ws.contains("var latticeSelectionsList: some View {\n        VStack(alignment: .leading, spacing: DS.Space.s) {\n            SelectionsList("),
                      "★ Lattice's list is SelectionsList: the centring and the free scroll are its too")
        let list = try String(contentsOf: u.appendingPathComponent("Sources/TopOptFlows/ListReorder.swift"), encoding: .utf8)
        XCTAssertTrue(list.contains("content.gesture(HoldRecognizer("), "★ the iPad's row hold is UIKit's long press: the list scrolls")
    }

    // MARK: the pictures for his report (opt-in: LOADPLACE_PICS=<dir>; dark, offscreen — the part and its arrows by the page's
    // own renderer, the page's chrome over them; the gizmo's own Metal view draws nothing offscreen)

    func testPicturesForHim() throws {
        guard let dir = ProcessInfo.processInfo.environment["LOADPLACE_PICS"] else { throw XCTSkip("opt-in: LOADPLACE_PICS") }
        let (h, p, top) = try page(AppBuildHost.landscape13)
        p.force.setDirection(top, .push)
        let tg = try XCTUnwrap(p.selection.groups.first { $0.id == top })
        let n = try XCTUnwrap(p.loadArrowNormal(tg, aim: nil))   // the top face's outward normal
        let up = -(p.force.gravity.map { simd_normalize($0) } ?? SIMD3<Float>(0, 0, -1))
        let side = LoadWizardView.left.side(up: up)
        // (1) the load 12 mm up and 10 mm across its face, pointing 30° off straight in: his gizmo, the triangle at the arrow's
        // round end, the dashed protractor with its angle
        p.force.setAim(top, .vector(LoadWizardMath.direction(angle: 30, current: -n, straightIn: -n, side: side)))
        p.setLoadPoint(try XCTUnwrap(p.loads(of: tg).first), offset: 12 * side.up + 10 * side.right)
        p.selection.setActive(top)
        AimPopups.shared.picked = top.uuidString
        AimPopups.shared.view = .left
        AimPopups.shared.show(try XCTUnwrap(p.loads(of: tg).first))
        let by = Date().addingTimeInterval(30)
        while h.frames.all["loadGizmo-up"] == nil, Date() < by { h.pump(0.5) }
        h.pump(1.5)
        try shot(h, dir, "1-left-gizmo-triangle.png")
        // (2) an arrowhead's number open, in place
        AimPopups.shared.gizmoField = .move(.up)
        h.pump(1)
        try shot(h, dir, "2-up-number-inline.png")
        AimPopups.shared.gizmoField = nil
        // (5) the 3D view after Done
        AimPopups.shared.done()
        h.pump(2)
        try shot(h, dir, "5-3d-after-done.png")
        // (3) three loads on one spot, not held: one size of tip, the shafts cascading, each its own shade
        p.setLoadPoint(try XCTUnwrap(p.loads(of: tg).first), offset: nil)
        p.force.setAim(top, nil)
        for _ in 0..<2 {
            let e = try XCTUnwrap(p.force.addExtraLoad(top))
            p.force.setExtraDirection(top, e, .push)
        }
        let ids = p.loads(of: try XCTUnwrap(p.selection.groups.first { $0.id == top })).map(\.id)
        p.selection.setActive(top)
        AimPopups.shared.picked = ids[0]
        h.pump(2)
        try shot(h, dir, "3-cascade-three-loads.png")
        // (4) held: the slim bar beside the pile, its thumb one stop up, that shaft lifted and solid
        let tag = try h.onScreen("loadTag-\(ids[0])", "the picked tag")
        AimPopups.shared.hold = .init(ids: ids, index: 1, start: 0, at: CGPoint(x: tag.midX, y: tag.midY))
        h.pump(1.5)
        try shot(h, dir, "4-cascade-held.png")
        AimPopups.shared.hold = nil
    }

    /// ★ The independent review of round 3 (findings 1 and 4): the placing view at 11″, dark — the angle by the arc and the
    /// Left / Right numbers opened in place, against the gizmo's handles. Opt-in: LOADPLACE_PICS11=<dir>; each picture is the
    /// placing view's canvas.
    func testPicturesAt11() throws {
        guard let dir = ProcessInfo.processInfo.environment["LOADPLACE_PICS11"] else { throw XCTSkip("opt-in: LOADPLACE_PICS11") }
        let (h, p, top) = try page(AppBuildHost.landscape11)
        p.force.setDirection(top, .push)
        let tg = try XCTUnwrap(p.selection.groups.first { $0.id == top })
        let n = try XCTUnwrap(p.loadArrowNormal(tg, aim: nil))
        let side = LoadWizardView.left.side(up: -(p.force.gravity.map { simd_normalize($0) } ?? SIMD3<Float>(0, 0, -1)))
        func set(_ deg: Float, _ offset: SIMD3<Float>?) throws {
            p.force.setAim(top, .vector(LoadWizardMath.direction(angle: deg, current: -n, straightIn: -n, side: side)))
            p.setLoadPoint(try XCTUnwrap(p.loads(of: tg).first), offset: offset)
        }
        try set(0, nil)
        p.selection.setActive(top)
        AimPopups.shared.picked = top.uuidString
        AimPopups.shared.view = .left
        AimPopups.shared.show(try XCTUnwrap(p.loads(of: tg).first))
        let by = Date().addingTimeInterval(30)
        while h.frames.all["loadGizmo-up"] == nil, Date() < by { h.pump(0.5) }
        h.pump(1.5)
        let canvas = try h.onScreen("aimCanvas", "the placing view")
        // (1) a load just made Aim: straight in, on its faces
        try shot(h, dir, "1-straight-in.png", crop: canvas)
        // (2) its Right number, open in place
        AimPopups.shared.gizmoField = .move(.right)
        h.pump(1)
        try shot(h, dir, "2-straight-in-right-number.png", crop: canvas)
        AimPopups.shared.gizmoField = nil
        // (3) turned 15°
        try set(15, nil)
        h.pump(1.5)
        try shot(h, dir, "3-turned-15.png", crop: canvas)
        // (4) his 30° load, 12 mm up and 10 mm across, its Left number open in place
        try set(30, 12 * side.up + 10 * side.right)
        h.pump(1.5)
        AimPopups.shared.gizmoField = .move(.left)
        h.pump(1)
        try shot(h, dir, "4-30-left-number.png", crop: canvas)
        AimPopups.shared.gizmoField = nil
    }

    /// ★ The redesign (his 12-12: "re-make this but professionally"; his pick, the Dial): the placing view, dark — straight in, and
    /// his 30° load with its Left number open — at 11″ and 13″ landscape (the even scaling: the whole card the same ratios). Opt-in:
    /// LOADPLACE_FINAL=<dir>; each picture is the whole card (`aimPopup`), as <dir>/<11in|13in|mini>-<scene>.png (the mini
    /// landscape too, to set beside the others: the review of 06487648, B2).
    func testFinalPictures() throws {
        guard let dir = ProcessInfo.processInfo.environment["LOADPLACE_FINAL"] else { throw XCTSkip("opt-in: LOADPLACE_FINAL") }
        for (name, size) in [("11in", AppBuildHost.landscape11), ("13in", AppBuildHost.landscape13), ("mini", CGSize(width: 1133, height: 744))] {
            let (h, p, top) = try page(size)
            p.force.setDirection(top, .push)
            let tg = try XCTUnwrap(p.selection.groups.first { $0.id == top })
            let n = try XCTUnwrap(p.loadArrowNormal(tg, aim: nil))
            let side = LoadWizardView.left.side(up: -(p.force.gravity.map { simd_normalize($0) } ?? SIMD3<Float>(0, 0, -1)))
            func set(_ deg: Float, _ offset: SIMD3<Float>?) throws {
                p.force.setAim(top, .vector(LoadWizardMath.direction(angle: deg, current: -n, straightIn: -n, side: side)))
                p.setLoadPoint(try XCTUnwrap(p.loads(of: tg).first), offset: offset)
            }
            try set(0, nil)
            p.selection.setActive(top)
            AimPopups.shared.picked = top.uuidString
            AimPopups.shared.view = .left
            AimPopups.shared.show(try XCTUnwrap(p.loads(of: tg).first))
            let by = Date().addingTimeInterval(30)
            while h.frames.all["loadGizmo-up"] == nil, Date() < by { h.pump(0.5) }
            h.pump(1.5)
            let card = try h.onScreen("aimPopup", "the placing view's card")
            try shot(h, dir, "\(name)-1-straight-in.png", crop: card)
            try set(30, 12 * side.up + 10 * side.right)
            h.pump(1.5)
            AimPopups.shared.gizmoField = .move(.left)
            h.pump(1)
            try shot(h, dir, "\(name)-2-30-left-number.png", crop: card)
            AimPopups.shared.gizmoField = nil
            AimPopups.shared.close()
            h.pump(0.5)
        }
    }

    /// The page as he sees it: the part by the page's own renderer at the page's size, the page's chrome over it; `crop`, a part
    /// of the page only (pt).
    private func shot(_ h: AppBuildHost, _ dir: String, _ name: String, crop: CGRect? = nil) throws {
        func renderer(_ v: NSView) -> MeshRenderer? {
            if let m = v as? MTKView, let r = m.delegate as? MeshRenderer { return r }
            for s in v.subviews { if let r = renderer(s) { return r } }
            return nil
        }
        h.view.layoutSubtreeIfNeeded()
        let rep = try XCTUnwrap(h.view.bitmapImageRepForCachingDisplay(in: h.view.bounds))
        h.view.cacheDisplay(in: h.view.bounds, to: rep)
        let page = try XCTUnwrap(rep.cgImage)
        let W = page.width, H = page.height
        var pg = [UInt8](repeating: 0, count: W * H * 4)
        let cs = CGColorSpaceCreateDeviceRGB()
        let pctx = try XCTUnwrap(CGContext(data: &pg, width: W, height: H, bitsPerComponent: 8, bytesPerRow: W * 4, space: cs,
                                           bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        pctx.draw(page, in: CGRect(x: 0, y: 0, width: W, height: H))
        let bg = (pg[4 * (W + 1)], pg[4 * (W + 1) + 1], pg[4 * (W + 1) + 2])
        var out = [UInt8](repeating: 0, count: W * H * 4)
        if let mr = renderer(h.view),
           let bgra = mr.renderOffscreen(width: W, height: H, clear: MTLClearColor(red: Double(bg.0) / 255, green: Double(bg.1) / 255,
                                                                                   blue: Double(bg.2) / 255, alpha: 1)) {
            for i in stride(from: 0, to: min(bgra.count, out.count), by: 4) {
                out[i] = bgra[i + 2]; out[i + 1] = bgra[i + 1]; out[i + 2] = bgra[i]; out[i + 3] = 255
            }
        }
        for i in stride(from: 0, to: pg.count, by: 4) {
            let isBg = abs(Int(pg[i]) - Int(bg.0)) <= 3 && abs(Int(pg[i + 1]) - Int(bg.1)) <= 3 && abs(Int(pg[i + 2]) - Int(bg.2)) <= 3
            if !isBg || out[i + 3] == 0 { out[i] = pg[i]; out[i + 1] = pg[i + 1]; out[i + 2] = pg[i + 2]; out[i + 3] = 255 }
        }
        let octx = try XCTUnwrap(CGContext(data: &out, width: W, height: H, bitsPerComponent: 8, bytesPerRow: W * 4, space: cs,
                                           bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue))
        var img = try XCTUnwrap(octx.makeImage())
        if let crop {
            let k = CGFloat(W) / h.size.width
            img = try XCTUnwrap(img.cropping(to: CGRect(x: crop.minX * k, y: crop.minY * k, width: crop.width * k, height: crop.height * k)))
        }
        try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
        let dest = try XCTUnwrap(CGImageDestinationCreateWithURL(URL(fileURLWithPath: dir).appendingPathComponent(name) as CFURL,
                                                                 "public.png" as CFString, 1, nil))
        CGImageDestinationAddImage(dest, img, nil)
        XCTAssertTrue(CGImageDestinationFinalize(dest))
    }
}
#endif
