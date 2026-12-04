// FlexibleMainPageHookTests — the hooks batch B lays in #354's files, pinned by text (task
// 2026-09-29-flexible-screens, round 3 batch B). Each is one line (or a one-line edit) whose
// logic lives in a track file; the handoff lists every one with its anchor and ± lines.
//   H1  WorkspacePlaceholder: `@StateObject flexibleMain` (the ONE model per project)
//   H2  WorkspacePlaceholder: FlexibleStagePage over the shared model; onExit builds
//   H3  WorkspacePlaceholder: `flexibleLattice:` on the main MetalMeshView
//   H4  WorkspacePlaceholder: mesh / vertexTints / settle / stressTints / dents / bodyAlpha
//   H5  WorkspacePlaceholder: the Flexible view toggles replace viewModeToggles under Flexible
//   H10 WorkspacePlaceholder: the status pill replaces the octet Lattice run under Flexible
//   P   WorkspacePlaceholder: the squish player slot (inside `!fullScreenPageUp`)
//   H12 LatticeSettings.previewBakeInputs drops `flexible`
// The strings other suites pin in the same lines stay (LatticePreviewBodyAlphaTests'
// `latticeLayer: latticeLayerIsDrawn`, the viewModeToggles cube, SmoothingPageRound2Tests'
// fullScreenPageUp predicate) — asserted here too, so a hook cannot eat them.
import XCTest
@testable import TopOptFlows

final class FlexibleMainPageHookTests: XCTestCase {

    func testTheWorkspaceHooksAreInPlace() throws {
        let ws = try FlexibleSource.text("WorkspacePlaceholder.swift")
        let pins: [(String, String)] = [
            ("H1", "@StateObject private var flexibleMain = FlexibleMainStage()"),
            ("H2", "FlexibleStagePage(project: project, model: flexibleMain.model(for: project, materialsPath: FlexibleResources.materialsPath,"),
            ("H2", "onExit: { showFlexiblePage = false; latticeSettingsSavedThisSession = true; flexibleMain.didExitSettings(solver: FlexibleStressSolver(app: model, sim: latticeSim)) })"),   // ★ re-pinned (batch C verification): the solver on the first Exit
            ("H3", "flexibleLattice: flexibleMain.layer(project, stage: stage, pageUp: fullScreenPageUp))"),
            ("H4", "MetalMeshView(mesh: flexibleMain.mesh(project, on: stage) ?? stageMesh,"),
            // ★ batch C (re-pinned on purpose): the ONE tint array composes Stress and the group colours too
            // ★ RE-PINNED (release (4), his 11-09 glow): the thin-wall glow sits before Flexible's tints; it is up only on
            // Lattice Setup (`latticeThinWallGlowUp` reads `latticeSetupUp`, false whenever Flexible owns the stage)
            ("H4", "vertexTints: visible.surfaceEditing ? surfaceVertexTints : latticeThinWallGlowUp ? latticeThinWallTints : flexibleMain.tints(project, on: stage, roles: roleTints, stress: latticeStressField),"),
            ("H4", "settleAnimated: !reduceMotion && !flexibleMain.owns(project, stage),"),
            ("H4", "stressTints: flexibleMain.owns(project, stage) ? nil : stageSurfaceTints,"),
            ("H4", "flexDisplacements: flexibleMain.dents(project, on: stage), flexScale: flexibleMain.dentScale(project, on: stage),"),
            ("H4", "bodyAlpha: flexibleMain.bodyAlpha(project, on: stage) ?? latticePreviewBodyAlpha,"),
            // ★ batch C (re-pinned on purpose): the toggles gain Stress, solved directly (FlexibleBatchCHookTests pins the whole line)
            // ★ RE-PINNED (the redesign P5; H60 / H61 approved in the overnight release ruling of 2026-10-26): the positive owns() gates carry `!editFaces.isEditing` (Flexible is off under Edit faces), and H27 / H36 hand Edit faces its closure.
            ("H5", "if flexibleMain.owns(project, stage), !editFaces.isEditing { FlexibleMainViewToggles(main: flexibleMain, solver: FlexibleStressSolver(app: model, sim: latticeSim), openSettings: { showFlexiblePage = true }) }"),   // ★ re-pinned (batch C verification; round 4 C2: openSettings)
            // ★ batch B review: from Topology the pill goes to the Lattice stage first (Exit then shows the lattice)
            // ★ re-pinned (round 4 C2 verification): "Building…" on another stage goes to the Lattice stage only
            ("H10", "if project.lattice.flexible == nil { latticeThisButton } else { FlexibleMainStatusPill(main: flexibleMain, open: { if stage != .lattice { goToStage(.lattice) }; showFlexiblePage = true }, goToLattice: { if stage != .lattice { goToStage(.lattice) } }) }"),
            // ★ batch B review: the player clears the bottom-right chip column (Gravity …) in its row
            // ★ RE-PINNED (round 7, R7-D1 — H34, approved 2026-10-14 19:45): no chip column on the Flexible stage (H24), the
            // corner pair rides the bar's clearance: chipColumnWidth 0. Was: the column's width.
            ("P", "if flexibleMain.owns(project, stage), !editFaces.isEditing { FlexibleMainPlayerSlot(main: flexibleMain, bottomClearance: bottomBarClearance, chipColumnWidth: 0) }"),
        ]
        for (h, pin) in pins {
            XCTAssertEqual(ws.components(separatedBy: pin).count - 1, 1, "\(h) must appear exactly once: \(pin)")
        }
        // H5's else keeps #354's viewModeToggles exactly as it was
        XCTAssertTrue(ws.contains("\n                else if viewerMesh != nil, visible.wireframe, !visible.surfaceEditing {\n                    viewModeToggles"),
                      "H5: every other stage keeps viewModeToggles")
        // the strings other suites pin in the same lines are untouched
        XCTAssertTrue(ws.contains("latticeLayer: latticeLayerIsDrawn"))
        XCTAssertTrue(ws.contains("latticeLayerDrawn: latticeLayerIsDrawn"))
        XCTAssertTrue(ws.contains("if visible.latticeControls {\n                viewModeButton(\"cube.transparent\""))
        // ★ RE-PINNED (UI-Notes B4, plan.md §B4: "The Smooth page is deleted"; core finishes every result, E1), #362's OK 00:47Z
        // ★ RE-PINNED (release 28, the TO Settings page — his 11-30 rulings: Topology reads Optimize | Setup | Results | ✂):
        // Topology's Setup page is a full-screen page too (`topologySetupPageUp`: Topology only, never while Flexible owns the
        // stage, so the player and the legends hide exactly as before). Was: `… || showFlexiblePage }`.
        XCTAssertTrue(ws.contains("private var fullScreenPageUp: Bool { showLatticePage || showLatticeWizard || showFlexiblePage || topologySetupPageUp }"))
        XCTAssertTrue(ws.contains("&& !flexibleMain.owns(project, stage) && !(topologyResultsPageUp)"),
                      "the Topology Setup page is never up while Flexible owns the stage")
        // ★ the player slot sits inside a `!fullScreenPageUp` scope (no chrome under a page)
        let slot = try XCTUnwrap(ws.range(of: "FlexibleMainPlayerSlot(main: flexibleMain"))
        let before = String(ws[..<slot.lowerBound].suffix(1400))
        XCTAssertTrue(before.contains("if !fullScreenPageUp {\n                bottomBar"), "the player hides under a full-screen page (the bottom bar's scope)")
    }

    /// ★ The Settings page's Exit consults the readiness (item 9.3), a new blocking issue opens
    /// the pop-up, and the page never builds (Save & Exit does, on the main page).
    func testTheExitButtonAndThePageConsultTheReadiness() throws {
        let page = try FlexibleSource.code("FlexibleStagePage.swift")
        // ★ RE-PINNED (round 5, S9): the button reads "Exit" until something changed, "Save & Exit" after,
        // "Fix 1 thing" only when changed AND blocked — FlexibleSettingsExit wraps the same readiness rule
        // ★ RE-PINNED (round 7 batch F, his answer 3: "Allow an *empty* setup after reset all."): the same readiness rule, with
        // whether the setup is empty (FlexibleSettingsExit.emptyLeaves)
        // ★ RE-PINNED (round 7, R7-D1 — his pick 1, A2's capsule on the Squish page too): Exit, the capsule's Lattice and its
        // menu's Topology / Surface are ONE way off the page, leave(then:), which runs Save & Exit's own check
        // (FlexibleSquishLeave.run → FlexibleSettingsExit.decide). Was: the switch inline in the Exit button.
        // ★ RE-PINNED (B9, R6's foot: "Cancel │ Save … Save matches the Lattice page"): the Exit button is the panel foot's Save;
        // it runs the same leave(then:), and the same title rule names its fix chip ("Fix 1 thing") while a change is blocked.
        XCTAssertTrue(page.contains("return .init(save: { leave(then: nil) }, cancel: { cancel() }, fix: blocked ? t : nil)"),
                      "Save consults the readiness")
        XCTAssertTrue(page.contains("_ = FlexibleSquishLeave.run(model.readiness, modified: FlexibleSettingsExit.modified(model.settings, since: opened),"))
        XCTAssertTrue(try FlexibleSource.code("FlexibleStageCapsule.swift").contains("FlexibleSettingsExit.decide(r, modified: modified, empty: empty)"))
        XCTAssertTrue(page.contains("FlexibleSettingsExit.title(model.readiness, modified: FlexibleSettingsExit.modified(model.settings, since: opened),"),
                      "Save's fix chip says \"Fix 1 thing\" while blocked")
        XCTAssertTrue(page.contains("let modified = FlexibleSettingsExit.modified(model.settings, since: opened)"), "…and whether anything changed")
        XCTAssertTrue(page.contains("settled: !r.designing && model.sceneState == .ready && !model.designsInFlight),"),
                      "a new blocking issue opens the pop-up at once (settled: the scene open, nothing in flight)")
        // ★ batch B review: a blocker standing when the page opens pops once; the pop-up shows
        // the issue AS IT IS NOW; the top line, the pop-up and the legend are placed by the
        // functions FlexibleLegendPlacementTests measure (not by 180 pt of padding)
        XCTAssertTrue(page.contains("prompt = FlexibleFixPrompt(actionSerial: model.actionSerial, popExisting: model.pendingFix == nil)"))
        // ★ RE-PINNED (round 7 · U21 batch E, his Img11/12/14): the pop-up shows the issue as it is now, else a tap's no-lattice
        // notice (popUpIssue). Was: `if let shown = fixShown, let issue = FlexibleFixPrompt.live(shown, in: model.readiness) {`.
        XCTAssertTrue(page.contains("if let issue = Self.popUpIssue(shown: fixShown, model: model) {"))
        XCTAssertTrue(page.contains("if let shown, let live = FlexibleFixPrompt.live(shown, in: m.readiness) { return live }"))
        // ★ RE-PINNED (round 7, R7-D1): the band also clears the Squish page's capsule. Was: the Exit row alone.
        XCTAssertTrue(page.contains("FlexibleLegendPlacement.noticeBand(viewport: size, exitRow: exitRowLocal(),"))
        XCTAssertTrue(page.contains("FlexibleLegendPlacement.popUp(viewport: geo.size, notice: noticeBand(geo.size),"))
        XCTAssertTrue(page.contains("let r = FlexibleLegendPlacement.legend(size: measured, viewport: size,"))
        XCTAssertFalse(page.contains(".padding(.horizontal, 180)"), "no line or pop-up laid out by blind padding")
        XCTAssertFalse(page.contains("flexible-generate"), "no Generate button (item 7.1)")
        XCTAssertFalse(page.contains("model.generateLattice()"), "the page never builds — Save & Exit does, on the main page")
    }

    func testPreviewBakeInputsDropFlexible() throws {
        let ls = try FlexibleSource.code("LatticeSettings.swift")
        let body = try XCTUnwrap(ls.range(of: "public var previewBakeInputs: LatticeSettings {"))
        let text = String(ls[body.upperBound...].prefix(260))
        XCTAssertTrue(text.contains("s.flexible = nil"), "H12: a Flexible edit never re-keys the octet bake")
    }
}
