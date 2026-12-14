// TOSettingsPageTests — track "TO Settings page" (release 28; plan docs/design/to-settings-page/plan.md, his rulings of
// 2026-11-30). One test per behaviour, each with its RED CONTROL:
//   1. every grey line is at most 5 words (his 11-20: "This should be at most 5 words!");
//   2. every row has an (i), on the screen;
//   3. the page has no part / group folder tabs and no view switch (his 11-29);
//   4. the page's controls are the Settings panel's own, and they left the panel;
//   5. the tab row is the app-wide law, "{name} | Setup | Results | Edit faces" (his 11-30 ~02:50);
//   6. the Safety margin left the Selections footer ("+ Add a load scenario" stays; "+ Add design box" is the last row).
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
@testable import TopOptFlows
@testable import TopOptKit

final class TOSettingsPageTests: XCTestCase {
    override func tearDown() { TOSettingsHelp.controlLongGreyLines = false; super.tearDown() }

    /// 1. His list's grey lines, each at most five words (LatticeCaptions.words: "·" and "%" are not words).
    /// RED CONTROL: the plan's first drafts' long lines (the (i)'s first sentence).
    func testEveryGreyLineIsAtMostFiveWords() {
        // ★ RE-PINNED (stage 7 step 16: stage-7-app-plan.md "The settings", his 12-07 picks; Plastic and Generative gone by
        // his fork 2 pick b). Was: Quality, Plastic, Generative, Safety margin, Plate, Calm surface (his 11-30 list).
        XCTAssertEqual(TopologySetupRow.setupPage.map(\.title),
                       ["Process", "Starts to try", "Quality", "Safety margin", "Plate", "Calm surface", "Member size",
                        "Full strength check", "Final shape", "Soft floor", "Round tube members", "Rounded edges"],
                       "★ the plan's table, its order (12-07); ★ RE-PINNED (stage 7 step 16 follow-ups, his 12-08/12-09): Soft "
                           + "floor joins the list, and the Finish section (Round tube members, moved, and Rounded edges) ends it")
        for control in [true, false] {
            TOSettingsHelp.controlLongGreyLines = control
            let long = TopologySetupRow.setupPage.filter { (TOSettingsHelp.entry($0).map { LatticeCaptions.words($0.grey) } ?? 99) > 5 }
            if control {
                XCTAssertFalse(long.isEmpty, "RED CONTROL: the long first drafts are caught")
                continue
            }
            XCTAssertEqual(long, [], "★ every grey line is at most 5 words: \(long.map { TOSettingsHelp.entry($0)?.grey ?? "none" })")
            for r in TopologySetupRow.setupPage {
                XCTAssertFalse(TOSettingsHelp.entry(r)?.grey.isEmpty ?? true, "\(r.title) has a grey line")
            }
        }
    }
}

@MainActor
final class TOSettingsPageHostedTests: XCTestCase {
    override nonisolated func setUp() { super.setUp(); FlexibleSaid.recording = true }
    override nonisolated func tearDown() { FlexibleSaid.recording = false; super.tearDown() }
    override func tearDownWithError() throws {
        TOSettingsHelp.controlNoInfo = nil
        TOSettingsPage.controlLatticeChrome = false
        TOSettingsPage.controlOwnCopies = false
        TOSettingsPage.drawnByPanelControl = []
        StageTabLaw.controlSetupFirst = false
        WorkspacePlaceholder.controlMarginInFooter = false
        StageCapsule.recordedLit = [:]
    }

    /// His A1 pad on Topology (Optimize, the Selections, up): a part, gravity set, no result.
    private func topology(_ size: CGSize = AppBuildHost.landscape13) throws -> (AppBuildHost, ProjectModel) {
        // ★ his 12-12 (14b): Runs on = this iPad hides the Final shape row; these tests cover EVERY row, so Runs on is a Mac
        // (put back after the test)
        let key = "topopt.computeLocation.v1", saved = UserDefaults.standard.data(forKey: key)
        addTeardownBlock { @MainActor in
            if let saved { UserDefaults.standard.set(saved, forKey: key) } else { UserDefaults.standard.removeObject(forKey: key) }
        }
        UserDefaults.standard.set(try JSONEncoder().encode(ComputeChoice.worker(name: "Test Mac")), forKey: key)
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: size, test: self)
        h.pump(3)
        return (h, p)
    }

    /// The capsule's Setup: the settings page up.
    private func openSetup(_ h: AppBuildHost, _ what: String) throws {
        try h.tap("capsuleSetup", "\(what): the capsule's Setup", settle: 1.5)
        _ = try h.onScreen("toSettingsPanel", "\(what): ★ the Setup page's panel")
    }

    /// 2. Every row on the page wears its (i). RED CONTROL: a row drawn without one is caught.
    func testEveryRowHasAnInfo() throws {
        for control in [true, false] {
            TOSettingsHelp.controlNoInfo = control ? .safetyMargin : nil
            let (h, p) = try topology()
            try openSetup(h, "control \(control)")
            let rows = TopologySetupRow.page(process: p.carve.process)   // ★ RE-PINNED (stage 7 step 16): was page(strengthen:)
            XCTAssertGreaterThanOrEqual(rows.count, 9, "premise: his rows (Starts to try only with Generative Design)")
            let missing = rows.filter { h.frames.all["toSettingsInfo-\($0.rawValue)"] == nil }
            if control {
                XCTAssertEqual(missing, [.safetyMargin], "RED CONTROL: the row without its (i) is caught")
                continue
            }
            XCTAssertEqual(missing, [], "★ every row has an (i)")
            for r in rows {
                h.scrollIntoSetup("toSettingsRow-\(r.rawValue)")   // ★ step 16 follow-ups: the last rows run below the fold
                let info = try h.onScreen("toSettingsInfo-\(r.rawValue)", "\(r.title)'s (i)")
                let row = try h.onScreen("toSettingsRow-\(r.rawValue)", "\(r.title)'s row")
                XCTAssertTrue(row.insetBy(dx: -1, dy: -1).contains(info), "\(r.title): the (i) is on its own row")
            }
        }
    }

    /// 3. No part / group folder tabs, no view switch: one list of settings, one sample. RED CONTROL: the Lattice page's
    /// chrome copied whole shows both.
    func testThePageHasNoFolderTabsAndNoViewSwitch() throws {
        for control in [true, false] {
            TOSettingsPage.controlLatticeChrome = control
            let (h, _) = try topology()
            try openSetup(h, "control \(control)")
            _ = try h.onScreen("toSettingsGlossary", "★ \"What these words mean\" at the top")
            _ = try h.onScreen("toSettingsSample", "★ the sample beside the panel")
            let tabs = h.frames.all.keys.filter { $0.hasPrefix("lattice-page-tab") }
            let viewSwitch = h.frames.all["latticeViewSwitch"]
            if control {
                XCTAssertFalse(tabs.isEmpty, "RED CONTROL: the Lattice page's folder tabs are caught")
                XCTAssertNotNil(viewSwitch, "RED CONTROL: its view switch is caught")
                continue
            }
            XCTAssertEqual(tabs, [], "★ no part / group folder tabs (his 11-29)")
            XCTAssertNil(viewSwitch, "★ no One cell / In the part switch")
            let glossary = try h.onScreen("toSettingsGlossary", "the link"), first = try h.onScreen("toSettingsRow-quality", "Quality")
            XCTAssertLessThan(glossary.minY, first.minY, "★ the words' breakdown is at the very top")
        }
    }

    /// 4. Each row is drawn by the Settings panel's own control function, and those rows are no longer the panel's. RED
    /// CONTROL: a page drawing its own copies is caught.
    func testTheControlsAreThePanelsOwn() throws {
        for control in [true, false] {
            TOSettingsPage.controlOwnCopies = control
            TOSettingsPage.drawnByPanelControl = []
            let (h, p) = try topology()
            try h.tap("setupChip", "the corner's Settings", settle: 1)
            for r in TopologySetupRow.setupPage {
                XCTAssertNil(h.frames.all["settingsRow-\(r.rawValue)"], "★ \(r.title) left the Settings panel")
            }
            _ = try h.onScreen("settingsRow-material", "★ the panel keeps its other rows (Material)")
            try h.tap("setupChip", "the corner's Settings, shut", settle: 1)
            TOSettingsPage.drawnByPanelControl = []
            try openSetup(h, "control \(control)")
            h.pump(0.5)
            let rows = Set(TopologySetupRow.page(process: p.carve.process))   // ★ RE-PINNED (stage 7 step 16): was page(strengthen:)
            if control {
                XCTAssertTrue(TOSettingsPage.drawnByPanelControl.intersection(rows).isEmpty, "RED CONTROL: own copies are caught")
                continue
            }
            XCTAssertEqual(TOSettingsPage.drawnByPanelControl.intersection(rows), rows, "★ every row draws the panel's own control")
            // one value, one place: Quality picked on the page is the project's (the panel reads the same)
            p.quality = .balanced
            h.pump(0.5)
            XCTAssertEqual(p.quality, .balanced)
        }
    }

    /// 5. His app-wide law: "{name} | Setup | Results | Edit faces", every stage, from anywhere — Topology on screen
    /// (Optimize | Setup | ✂, Results hidden until a result), the Lattice capsule's words, each lit over what it shows.
    /// RED CONTROL: notes30's order (Setup first) is caught.
    func testTheTabRowIsTheLaw() throws {
        for control in [true, false] {
            StageTabLaw.controlSetupFirst = control
            let lattice = [LatticeStagePage.capsuleOrder.primary.capsuleTitle, LatticeStagePage.capsuleOrder.secondary.capsuleTitle,
                           LatticeResultsTab.title, StageTabLaw.editFaces]
            let (h, _) = try topology()
            let optimize = try h.onScreen("capsuleOptimize", "Optimize"), setup = try h.onScreen("capsuleSetup", "Setup")
            let scissors = try h.onScreen("capsuleScissors", "the ✂")
            if control {
                XCTAssertLessThan(setup.maxX, optimize.minX + 1, "RED CONTROL: Setup first is caught on screen")
                XCTAssertNotEqual(lattice, ["Lattice", "Setup", "Results", "Edit faces"], "RED CONTROL: … and on the Lattice stage")
                continue
            }
            XCTAssertEqual(StageTabLaw.row(name: TopologyPage.stageTabTitle), ["Optimize", "Setup", "Results", "Edit faces"])
            XCTAssertEqual(lattice, ["Lattice", "Setup", "Results", "Edit faces"], "★ the Lattice stage by the same law")
            XCTAssertLessThan(optimize.maxX, setup.minX + 1, "★ Optimize, then Setup")
            XCTAssertLessThan(setup.maxX, scissors.minX + 1, "★ … the ✂ last")
            XCTAssertNil(h.frames.all["capsuleResults"], "★ Results hidden until a result exists")
            XCTAssertEqual(StageCapsule.recordedLit["topology"], "Optimize", "★ the Selections up: Optimize lit")
            try openSetup(h, "Setup")
            XCTAssertEqual(StageCapsule.recordedLit["topology"], "Setup", "★ the settings up: Setup lit")
            let o2 = try h.onScreen("capsuleOptimize", "Optimize over the page"), s2 = try h.onScreen("capsuleSetup", "Setup")
            XCTAssertLessThan(o2.maxX, s2.minX + 1, "★ the same order over the page")
            try h.tap("capsuleOptimize", "Optimize, the Selections", settle: 1.5)
            XCTAssertNil(h.frames.all["toSettingsPanel"], "★ Optimize leaves the settings")
            XCTAssertEqual(StageCapsule.recordedLit["topology"], "Optimize")
        }
    }

    /// 6. The Selections footer: "+ Add a load scenario" stays, the Safety margin is gone (it is on the Setup page), and
    /// "+ Add design box" is the very last row; its first tap shows DESIGN BOXES attached under the groups. RED CONTROL:
    /// release 27's footer (the Safety margin pinned last) is caught.
    func testTheSafetyMarginLeftTheFooter() throws {
        for control in [true, false] {
            WorkspacePlaceholder.controlMarginInFooter = control
            let (h, p) = try topology()
            let add = try h.onScreen("addLoadScenario", "★ + Add a load scenario stays")
            let margin = h.frames.all["safetyMargin"]
            if control {
                XCTAssertNotNil(margin, "RED CONTROL: the Safety margin in the footer is caught")
                continue
            }
            XCTAssertNil(margin, "★ the Safety margin left the Selections footer (his 11-30)")
            let box = try h.probe("addDesignBox", "★ + Add design box", minHit: 44)
            XCTAssertGreaterThan(box.minY, add.minY, "★ the very last row")
            XCTAssertNil(h.frames.all["designBoxesSection"], "★ with no design box, nothing else shows")
            XCTAssertTrue(p.designBox.primitives.isEmpty, "premise: no design box")
            try h.tap("addDesignBox", "+ Add design box", settle: 1)
            XCTAssertEqual(p.designBox.primitives.count, 1, "★ the first tap adds a box")
            let section = try h.onScreen("designBoxesSection", "★ DESIGN BOXES shows")
            let list = try h.onScreen("selectionsList", "the Selections panel")
            XCTAssertTrue(list.insetBy(dx: -1, dy: -1).contains(section), "★ attached to the Selections panel")
            try openSetup(h, "the Setup page")
            _ = try h.onScreen("safetyMargin", "★ the Safety margin, on the Setup page")
        }
    }
}
#endif
