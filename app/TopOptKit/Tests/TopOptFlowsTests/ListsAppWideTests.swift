// ListsAppWideTests — track "Loads and lists" step 4 (his go 2026-11-30, plan §4): every list works the same way, Flexible's
// too ("No, turn it on for Flexible too", "Make sure these changes are app wide"): press an eye and drag to flip many; tap a
// name to rename it; hold a row and drag it to move it, the order saved in the project.
// A drag or a hold cannot be synthesised on the Mac host (EyeSweepHostedTests), so: the landing rule and the saved order
// headless; the rows that carry the hold ("-reorders"), the name's tap (clicked) and the lists' sweep, hosted and in source.
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
@testable import TopOptFlows
@testable import TopOptKit
import TopOptDesign

@MainActor
final class ListsAppWideTests: XCTestCase {

    // MARK: the landing rule and the saved order

    func testARowLandsWhereItIsDropped() {
        let a = UUID(), b = UUID(), c = UUID(), d = UUID()
        let order = [a, b, c, d]
        let mids: [UUID: CGFloat] = [a: 24, b: 72, c: 120, d: 168]
        XCTAssertEqual(ListReorder.landing(dragged: a, mids: mids, fingerY: 130, order: order), .before(d), "★ down: past b and c")
        XCTAssertEqual(ListReorder.landing(dragged: d, mids: mids, fingerY: 50, order: order), .before(b), "★ up: past c and b")
        XCTAssertEqual(ListReorder.landing(dragged: b, mids: mids, fingerY: 400, order: order), .before(nil), "★ past the last: the end")
        XCTAssertEqual(ListReorder.landing(dragged: b, mids: mids, fingerY: 80, order: order), .unchanged, "a nudge moves nothing")
        // a folder's rows (b, c) inside a longer list: past its last row it lands just after that row, never past the folder
        let folder: [UUID: CGFloat] = [b: 72, c: 120]
        XCTAssertEqual(ListReorder.landing(dragged: b, mids: folder, fingerY: 300, order: order), .before(d), "★ stays in its folder")
        XCTAssertEqual(ListReorder.landing(dragged: c, mids: folder, fingerY: 10, order: order), .before(b))
    }

    func testTheOrderIsSavedInTheProject() throws {
        var s = SelectionModel()
        let a = s.addGroup(); s.pickFaces([1])
        let b = s.addGroup(); s.pickFaces([2])
        let c = s.addGroup(); s.pickFaces([3])
        let enc = JSONEncoder(); enc.outputFormatting = .sortedKeys   // (JSONEncoder orders keys freely without it)
        let before = try enc.encode(s)
        s.moveGroup(c, before: a)
        XCTAssertEqual(s.groups.map(\.id), [c, a, b], "★ moved to the top")
        s.moveGroup(c, before: nil)
        XCTAssertEqual(s.groups.map(\.id), [a, b, c], "★ and to the end")
        XCTAssertEqual(try enc.encode(s), before, "back where it was: the same bytes (nothing else changed)")
        s.moveGroup(a, before: c)
        let back = try JSONDecoder().decode(SelectionModel.self, from: try JSONEncoder().encode(s))
        XCTAssertEqual(back.groups.map(\.id), [b, a, c], "★ the order is what the project saves")
        var same = s
        same.moveGroup(UUID(), before: a)
        XCTAssertEqual(same, s, "an unknown row moves nothing")
    }

    // MARK: every list, in source (the lists the hosted test below does not draw)

    func testEveryListSweepsItsEyesRenamesOnATapAndMovesOnAHold() throws {
        let list = try FlexibleSource.code("SelectionsList.swift")
        XCTAssertTrue(list.contains(".environment(\\.eyeSweep, sweep)"), "★ Topology's and Lattice's lists sweep")
        XCTAssertFalse(list.contains("usesLatticeList ? sweep : nil"), "★ no longer Lattice Setup's only")
        XCTAssertTrue(list.contains("RenameNameTap(name: g.name, key: renameKey)"), "★ a group's name: a tap renames")
        XCTAssertTrue(list.contains(".holdToReorder(g.id, key: \"selGroup-"), "★ a group's row moves")
        let flex = try FlexibleSource.code("FlexibleSelectionsList.swift")
        XCTAssertTrue(flex.contains(".eyeSweepList()"), "★ Flexible's list sweeps its eyes")
        XCTAssertTrue(flex.contains("RenameNameTap(name: g.name, key: renameKey)"), "★ Flexible: a tap renames")
        XCTAssertTrue(flex.contains(".holdToReorder(g.id, key: \"flexSelGroup-"), "★ Flexible: a row moves")
        let parts = try FlexibleSource.code("DesignParts.swift")
        XCTAssertTrue(parts.contains("RenameNameTap(name: name, key: key) { nameText }"), "★ every DSRow: a tap on the name renames")
        let ws = try FlexibleSource.code("WorkspacePlaceholder.swift")
        XCTAssertTrue(ws.contains(".eyeSweep(\"designRowEye-"), "★ the design primitives' eyes")
        XCTAssertTrue(ws.contains(".eyeSweep(\"piece-eye-"), "★ a piece's eye")
        XCTAssertTrue(ws.contains(".holdToReorder(z.id, key: \"latticeZone-"), "★ a zone moves")
        let layout = try FlexibleSource.code("SelectionsLayout.swift")
        XCTAssertFalse(layout.contains("LongPressGesture(minimumDuration: 0.5).onEnded { _ in RenameInPlace.shared.start"),
                       "★ the hold no longer renames (it moves the row)")
    }

    // MARK: on the page — his A1 pad on Structural (SelectionsNotes1122Tests' stage)

    private func stage(_ size: CGSize) throws -> (AppBuildHost, ProjectModel, SelectionGroup) {
        SelectionsLayout.shared.reset()
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        p.lattice.clearLatticeType()
        p.lattice.chooseLatticeType(.structural)
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: size, test: self)
        h.pump(3)
        try h.pickFromMenu("capsuleMenu", "Structural", what: "\(size): the stage menu")
        h.pump(1)
        for g in p.selection.groups.prefix(2) {
            guard let f = g.faces.first else { continue }
            _ = p.latticeStageTap(face: f, loop: [f])
            if let l = p.latticeList.activeGroupID { p.lattice.groupRoles[l] = .include }
            var l = p.latticeList; l.clearActive(); p.latticeList = l
        }
        p.lattice.enabled = true
        h.pump(1)
        return (h, p, try XCTUnwrap(p.latticeFaceGroups.first, "Group 1"))
    }

    func testATapOnANameRenamesAndEachRowCarriesTheHold() throws {
        addTeardownBlock { @MainActor in RenameInPlace.shared.key = nil; SelectionsLayout.shared.reset() }
        let (h, p, g) = try stage(AppBuildHost.landscape13)
        XCTAssertGreaterThanOrEqual(p.latticeFaceGroups.count, 2, "premise: two lattice groups")
        for x in p.latticeFaceGroups {
            _ = try h.onScreen("selGroup-\(x.id.uuidString)-reorders", "★ \(x.name)'s row moves on a hold")
        }
        let key = "lattice-sel-group-\(g.id.uuidString)"
        try h.tap(key + "-name", "★ the group's name")
        XCTAssertEqual(RenameInPlace.shared.key, key, "★ a tap on the name opens its rename field")
        XCTAssertNotEqual(p.latticeList.activeGroupID, g.id, "the tap renames; it does not pick (the line's pick is beside it)")
        RenameInPlace.shared.key = nil
        h.pump(0.5)
        try h.tap("selPick-\(g.id.uuidString)", "the line beside the name")
        XCTAssertEqual(p.latticeList.activeGroupID, g.id, "★ the rest of the line still picks the group")
        XCTAssertNil(RenameInPlace.shared.key, "and renames nothing")
    }
}
#endif
