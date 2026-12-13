// LatticeTriangleTreeHostedTests.swift — ★★ R30, a real carve's lattice preview (his 12-13: "Yes. Absolutely fix this for
// R30"). The reviewer's condition: a NORMAL part's lattice preview looks the same before and after. An imported part (the
// fixture, Lattice faces marked) on the Lattice stage, drawn twice as the app draws it (11", dark): with the tree forced off
// (today's code) and on. An imported part's lattice is the NEW engine's (Install 3); the old bake, where the tree is, never
// runs for it — so the pictures differ only in the engine's own "Laid in … s" time. (A sent shape, which the old bake does
// lay: SendToLatticeHostedTests.testASentShapesLatticeIsTheSameThroughTheTree.) Pictures only (APP_BUILD_SHOT_DIR).
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import ImageIO
import SwiftUI
import AppKit
import TopOptKit
@testable import TopOptFlows

@MainActor
final class LatticeTriangleTreeHostedTests: XCTestCase {

    override func tearDown() { LatticeTriangleTree.forced = nil; super.tearDown() }

    private func pixels(_ url: URL) throws -> (CGImage, Data) {
        let src = try XCTUnwrap(CGImageSourceCreateWithURL(url as CFURL, nil), "\(url.lastPathComponent) reads")
        let img = try XCTUnwrap(CGImageSourceCreateImageAtIndex(src, 0, nil))
        return (img, try XCTUnwrap(img.dataProvider?.data as Data?))
    }

    func testANormalPartsLatticePreviewIsTheSameBeforeAndAfter() throws {
        guard let dir = ProcessInfo.processInfo.environment["APP_BUILD_SHOT_DIR"] else { throw XCTSkip("pictures only") }
        var latticed: [Int] = []   // the old bake's count: -1, never run
        for (tree, name) in [(false, "before_normal_part_lattice_preview_scatter_3d.png"),
                             (true, "after_normal_part_lattice_preview_tree_3d.png")] {
            LatticeTriangleTree.forced = tree
            let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: true)
            let p = r.project
            p.name = "Normal part"
            p.lattice.flexible = nil
            p.lattice.chooseLatticeType(.aesthetic)
            if let c = p.selection.groups.first(where: { $0.name == "Group C" }) { p.force.makeAnchor(c.id) }
            let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: AppBuildHost.landscape11, test: self)
            h.pump(3)
            if h.frames.all["capsuleLattice"] == nil { try h.pickFromMenu("capsuleMenu", "Aesthetic", what: "the Lattice stage"); h.pump(1) }
            if h.frames.all["latticeSettingsPanel"] != nil { try h.tap("capsuleLattice", "the page's Save", settle: 1.5) }
            LatticeLayoutPreview.oldEngineBakeLatticed = -1
            if h.frames.all["view-Lattice preview-on"] == nil { try h.tap("view-Lattice preview", "the lattice preview", settle: 1.5) }
            if h.frames.all["latticeSettingsPanel"] != nil { try h.tap("capsuleLattice", "the page's Save", settle: 1.5) }
            h.pump(20)   // the new engine lays it (0.3 s in Release)
            XCTAssertEqual(LatticeLayoutPreview.oldEngineBakeLatticed, -1,
                           "★ premise (Install 3): the new engine draws an imported part; the old bake, where the tree is, never runs")
            latticed.append(LatticeLayoutPreview.oldEngineBakeLatticed)
            try CarvePickHostedTests.shot3D(h, name)
        }
        LatticeTriangleTree.forced = nil
        let d = URL(fileURLWithPath: dir)
        let (img, a) = try pixels(d.appendingPathComponent("before_normal_part_lattice_preview_scatter_3d.png"))
        let (_, b) = try pixels(d.appendingPathComponent("after_normal_part_lattice_preview_tree_3d.png"))
        XCTAssertEqual(a.count, b.count)
        var lowestRow = Int.max, differ = 0
        for k in 0..<Swift.min(a.count, b.count) where a[k] != b[k] { differ += 1; lowestRow = Swift.min(lowestRow, k / img.bytesPerRow) }
        print("NORMAL PART BEFORE/AFTER: \(differ) of \(a.count) bytes differ, from row \(lowestRow) of \(img.height)")
        XCTAssertTrue(differ == 0 || lowestRow > Int(0.96 * Double(img.height)),
                      "★ the same picture but the engine's \"Laid in … s\" line at the bottom")
    }
}
#endif
