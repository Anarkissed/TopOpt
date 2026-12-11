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
            // a typed move reaches the load, and the blueprint lines' hypotenuse carries its length
            let l = try XCTUnwrap(p.loads(of: try XCTUnwrap(p.selection.groups.first { $0.id == top })).first)
            p.setLoadPoint(l, offset: SIMD3(6.35, 0, 12.7))
            h.pump(1.5)
            _ = try h.onScreen("loadWizardGapLabel", "\(what): ★ the hypotenuse's label")
            // ★ round 2: the 2D gizmo on the arrow — four arrows and the protractor, 44 pt each, the numbers on it; a tap opens
            // its field (Up: a move that far up; the protractor: the angle)
            for a in LoadGizmoAxis.allCases { _ = try h.probe("loadGizmo-\(a.rawValue)", "\(what): ★ \(a.title)", minHit: 44) }
            _ = try h.probe("loadGizmoProtractor", "\(what): ★ the protractor", minHit: 44)
            _ = try h.onScreen("loadGizmoNumber-up", "\(what): ★ the move up, on the gizmo")
            _ = try h.onScreen("loadGizmoNumber-across", "\(what): ★ the move across, on the gizmo")
            try h.tap("loadGizmo-up", "\(what): Up", settle: 0.8)
            XCTAssertEqual(AimPopups.shared.gizmoField, .move(.up), "\(what): ★ the Up field opens")
            _ = try h.onScreen("loadGizmoField", "\(what): ★ its small field")
            try h.tap("loadGizmoProtractor", "\(what): the protractor", settle: 0.8)
            XCTAssertEqual(AimPopups.shared.gizmoField, .angle, "\(what): ★ the angle field opens")
            AimPopups.shared.gizmoField = nil
            h.pump(0.5)
            try h.tap("aimDone", "\(what): ★ Done", settle: 1)
            XCTAssertNil(AimPopups.shared.open, "\(what): ★ back to the main view")
            _ = try h.onScreen("loadWizardButton-\(top.uuidString)", "\(what): ★ the button is there to open it again")
            p.force.setPlaceUnit(.millimetres)
        }
    }

    /// ★ A ghost is tappable: its tag picks it (and its group).
    func testAGhostsTagPicksIt() throws {
        let (h, p, top) = try page()
        p.force.setDirection(top, .push)
        let e = try XCTUnwrap(p.force.addExtraLoad(top))
        p.force.setExtraDirection(top, e, .push)
        p.selection.setActive(top)
        AimPopups.shared.picked = top.uuidString
        h.pump(1)
        let ghostID = top.uuidString + "-" + e.uuidString
        let ghost = try h.onScreen("loadTag-\(ghostID)", "★ the second load's tag (a ghost)")
        let first = try h.onScreen("loadTag-\(top.uuidString)", "the picked load's tag")
        XCTAssertGreaterThanOrEqual(hypot(ghost.midX - first.midX, ghost.midY - first.midY), LoadArrowLayout.touch - 0.5,
                                    "★ the pile cascades: a finger apart")
        AimPopups.shared.picked = nil   // the first load stays the picked one (its group's first); nil after = the click missed
        h.pump(0.5)
        h.click(CGPoint(x: ghost.midX, y: ghost.midY), settle: 1)
        XCTAssertEqual(AimPopups.shared.picked, ghostID, "★ the tap on the ghost picks it (ghost \(ghost), first \(first))")
        XCTAssertEqual(p.selection.activeGroupID, top)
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
        // his (a): the load 12 mm above its face (and 10 mm along it), pointing 30° off straight in
        p.force.setAim(top, .vector(LoadWizardMath.direction(angle: 30, current: -n, straightIn: -n, side: side)))
        p.setLoadPoint(try XCTUnwrap(p.loads(of: tg).first), offset: 12 * side.up + 10 * side.right)
        p.selection.setActive(top)
        AimPopups.shared.picked = top.uuidString
        AimPopups.shared.view = .left
        AimPopups.shared.show(try XCTUnwrap(p.loads(of: tg).first))
        var by = Date().addingTimeInterval(30)
        while h.frames.all["loadGizmo-up"] == nil, Date() < by { h.pump(0.5) }
        h.pump(1.5)
        try shot(h, dir, "a-left-gizmo-blueprint.png")
        try shot(h, dir, "f1-jiggle-now.png")
        h.pump(0.9)
        try shot(h, dir, "f2-jiggle-a-moment-later.png")
        AimPopups.shared.gizmoField = .move(.up)
        h.pump(1)
        try shot(h, dir, "b-up-field-open.png")
        AimPopups.shared.gizmoField = .angle
        h.pump(1)
        try shot(h, dir, "c-protractor-field-open.png")
        AimPopups.shared.gizmoField = nil
        AimPopups.shared.view = .top
        h.pump(1)
        by = Date().addingTimeInterval(30)
        while h.frames.all["loadGizmo-up"] == nil, Date() < by { h.pump(0.5) }
        h.pump(1.5)
        try shot(h, dir, "d-top-view.png")
        AimPopups.shared.done()
        AimPopups.shared.view = .left
        h.pump(2)
        try shot(h, dir, "e-3d-after-done.png")
    }

    /// The page as he sees it: the part by the page's own renderer at the page's size, the page's chrome over it.
    private func shot(_ h: AppBuildHost, _ dir: String, _ name: String) throws {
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
        let img = try XCTUnwrap(octx.makeImage())
        try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
        let dest = try XCTUnwrap(CGImageDestinationCreateWithURL(URL(fileURLWithPath: dir).appendingPathComponent(name) as CFURL,
                                                                 "public.png" as CFString, 1, nil))
        CGImageDestinationAddImage(dest, img, nil)
        XCTAssertTrue(CGImageDestinationFinalize(dest))
    }
}
#endif
