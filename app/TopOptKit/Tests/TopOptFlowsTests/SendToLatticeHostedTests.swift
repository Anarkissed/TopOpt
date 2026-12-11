// SendToLatticeHostedTests — release 30, stage 7 step 22 (his 12-10 ruling "Definitely A"): a finished pick gets "Send to
// Lattice", which opens the Lattice stage on THAT shape through the existing "Lattice this variant" path — the shape drawn,
// face tapping off (zone boxes place the lattice). The button on today's Results is TEMPORARY (step 21's results screen
// calls `sendToLattice` itself); these tests drive it with real clicks, as every hosted test does.
//
// The pick here is today's Topology result's version (its run's design.bin, a lookalike container written below: never his
// files). The new engine's pick (stage 7 step 14's one-block design.bin) goes through the same function; its own reading is
// SendToLatticeTests'.
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class SendToLatticeHostedTests: XCTestCase {
    static let key = "topopt.computeLocation.v1"
    /// The app of the last `results(...)`.
    var app: AppModel!

    override func setUp() async throws {
        let saved = UserDefaults.standard.data(forKey: Self.key)
        addTeardownBlock { @MainActor in
            if let saved { UserDefaults.standard.set(saved, forKey: Self.key) } else { UserDefaults.standard.removeObject(forKey: Self.key) }
            ComputeLocationModel.hostedTestDiscovery = nil
            AppPopups.shared.current = nil
        }
    }

    /// A Mac chosen in Compute (the lattice job runs on one; the entry is gated on it, as "Lattice this variant" is).
    func chooseAMac(_ yes: Bool) throws {
        if yes {
            UserDefaults.standard.set(try JSONEncoder().encode(ComputeChoice.worker(name: "Test Mac")), forKey: Self.key)
        } else {
            UserDefaults.standard.set(try JSONEncoder().encode(ComputeChoice.local), forKey: Self.key)
        }
    }

    /// His A1 lookalike on Structural with a finished Topology result (3 versions at 0.5) and that run's kept files.
    func results(mac: Bool, field: Bool = false, typeChosen: Bool = true,
                 outcome given: OptimizeOutcome? = nil) throws -> (AppBuildHost, ProjectModel) {
        try chooseAMac(mac)
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: true)
        let p = r.project
        app = r.app
        p.lattice.flexible = nil
        p.lattice.chooseLatticeType(.structural)
        if !typeChosen { p.lattice.clearLatticeType() }   // a project whose Lattice stage has not asked yet
        if let c = p.selection.groups.first(where: { $0.name == "Group C" }) { p.force.makeAnchor(c.id) }   // no group pending
        let o = SendToLatticeTests.remoteOutcome()
        // `field`: each version carries its own stress field (the old entry builds its page only then)
        p.run.restoreOutcome(given ?? (!field ? o : OptimizeOutcome(variants: o.variants.map { v in
            OptimizeVariant(requestedVolumeFraction: v.requestedVolumeFraction, achievedVolumeFraction: v.achievedVolumeFraction,
                            massGrams: v.massGrams, supportVolumeVoxels: 0, meshTriangleCount: 1, worstCaseMargin: 2,
                            accepted: true, v3Passes: true, meshVertices: v.meshVertices, meshIndices: v.meshIndices,
                            vonMisesField: [1, 2, 3, 4, 5, 6, 7, 8])
        }, stoppedOnMargin: false, cancelled: false, acceptedCount: 3, voxelVolumeMM3: 1, gridNx: 2, gridNy: 2, gridNz: 2,
           gridOrigin: .zero, spacing: 1, computedRemotely: true, solvedBy: "Test Mac")))
        // the retained job: the one this setup sends (the worker's own document), never his files
        p.relatticeArtifacts = RelatticeArtifacts(jobJSON: try RemoteRun.buildJobJSON(try XCTUnwrap(r.app.makeRunRequest())),
                                                  designBin: SendToLatticeTests.design(fractions: [0.5]))
        // ★ his 12-10: Send to Lattice is live once a shape is picked — this version in the Library, its result b picked
        r.app.library.refresh()
        _ = r.app.library.proposal()
        try r.app.library.group(projectName: "Test project", partIDs: nil)
        r.app.library.pick(folder: p.id, result: 1)
        XCTAssertEqual(r.app.library.chosenResult(folder: p.id), 1, "premise: a shape is picked")
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: AppBuildHost.landscape13, test: self)
        h.pump(3)
        try h.tap("capsuleResults", "Topology's Results", settle: 2)
        return (h, p)
    }

    @discardableResult
    func waitFor(_ h: AppBuildHost, _ key: String, seconds: Double = 10) -> CGRect? {
        var waited = 0.0
        while h.frames.all[key] == nil, waited < seconds { h.pump(0.25); waited += 0.25 }
        return h.frames.all[key]
    }

    /// ★ His 12-11 ("Not if you've seen it before and selected one. If you already have a Lattice open/selected/worked on, it
    /// should open that and create a new version"): a type already chosen → no splash; that lattice opens on THE SENT shape
    /// (the "Working on" bar names it, face tapping off, Results stepped aside) on the NEXT version, the old one kept.
    func testWithATypeChosenTheSendOpensThatLatticeOnTheShapeAsANewVersion() throws {
        let (h, p) = try results(mac: true)
        XCTAssertEqual(p.lattice.stageMode, .structural, "premise: a type is chosen")
        let old = p.id
        let before = try XCTUnwrap(app.library.version(old)?.number, "premise: a Library version")
        let send = try h.probe("resultsSendToLattice", "★ Send to Lattice on Results")
        _ = try h.onScreen("resultsSendToLatticeInfo", "★ its (i)")
        XCTAssertNil(h.frames.all["resultsSendToLatticeGrey"], "★ a shape is picked: live")
        try h.picture("1_results_send_to_lattice.png")
        XCTAssertLessThanOrEqual(SendToLatticeCopy.title.split(separator: " ").count, 5, "his rule: 5 words or fewer")
        h.click(CGPoint(x: send.midX, y: send.midY), settle: 2)
        XCTAssertNotEqual(AppPopups.shared.current?.title, SendToLatticeCopy.title, "★ nothing blocks it")
        XCTAssertNotNil(waitFor(h, "latticeWorkingOn"), "★ that lattice's page is up, working on the sent shape")
        XCTAssertNil(h.frames.all["latticeModeModal"], "★ no splash: the type was chosen before")
        XCTAssertNotNil(h.frames.all["latticeWorkingOnNoFaceTaps"], "★ face tapping is off on the shape (zone boxes place it)")
        XCTAssertNil(h.frames.all["resultsExport"], "★ Results stepped aside")
        XCTAssertEqual(p.lattice.stageMode, .structural, "★ the same lattice")
        XCTAssertNotEqual(p.id, old, "★ a new version")
        XCTAssertGreaterThan(app.library.version(p.id)?.number ?? 0, before, "★ the next number")
        XCTAssertTrue(app.library.store.holdsProject(id: old), "★ the old version is kept")
        try h.picture("3_lattice_on_the_sent_shape_new_version.png")
    }

    /// ★ His 12-11: no lattice type chosen yet → the Lattice splash asks (today's first-visit rule) with the shape held; the
    /// pick opens that lattice's page on the sent shape.
    func testWithNoTypeTheSplashAsksAndThePickOpensThePageOnTheSentShape() throws {
        let (h, p) = try results(mac: true, typeChosen: false)
        XCTAssertNil(p.lattice.stageMode, "premise: no type yet")
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotEqual(AppPopups.shared.current?.title, SendToLatticeCopy.title, "★ nothing blocks it")
        XCTAssertNotNil(waitFor(h, "latticeModeModal"), "★ the splash asks which lattice")
        XCTAssertNil(h.frames.all["latticeWorkingOn"], "★ no page before the pick")
        try h.picture("2_splash_on_send.png")
        try h.tap("latticeModeUse-structural", "Use Structural", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeWorkingOn"), "★ the pick opens the page, working on the sent shape")
        XCTAssertNil(h.frames.all["latticeModeModal"], "★ the splash is gone")
        XCTAssertNotNil(h.frames.all["latticeWorkingOnNoFaceTaps"], "★ face tapping is off on the shape")
        XCTAssertEqual(p.lattice.stageMode, .structural)
    }

    /// The splash's "Exit without selection" on a send does what it does today (`exitLatticeWithoutType`): no lattice, back on
    /// Topology, no page; the held shape is let go.
    func testExitingTheSplashOnASendDoesWhatItDoesToday() throws {
        let (h, p) = try results(mac: true, typeChosen: false)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeModeModal"), "★ the splash")
        try h.tap("latticeModeExit", "Exit without selection", settle: 2)
        XCTAssertNil(h.frames.all["latticeModeModal"], "★ the splash is gone")
        XCTAssertNil(h.frames.all["latticeWorkingOn"], "★ no page")
        XCTAssertFalse(p.lattice.enabled, "★ today's exit: the lattice is off")
    }

    /// ★ His 12-11 ("lattices ... run on the iPad alone as well"): with no Mac chosen nothing blocks Send to Lattice.
    func testWithNoMacSendToLatticeOpensTheShape() throws {
        let (h, _) = try results(mac: false)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotEqual(AppPopups.shared.current?.title, SendToLatticeCopy.title, "★ no Mac is no longer a block")
        XCTAssertNotNil(waitFor(h, "latticeWorkingOn"), "★ the page on the sent shape")
    }

    /// A shut gate (the run's kept files are gone): nothing opens, and the centred pop-up says why.
    func testABlockedEntrySaysWhyInTheCentredPopUpAndNothingOpens() throws {
        let (h, p) = try results(mac: true)
        p.relatticeArtifacts = nil
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 1.5)
        let shown = try XCTUnwrap(AppPopups.shared.current, "★ a centred pop-up, never a note at the bottom")
        XCTAssertEqual(shown.title, SendToLatticeCopy.title)
        XCTAssertFalse(shown.text.isEmpty)
        XCTAssertNil(h.frames.all["latticeWorkingOn"], "★ a blocked entry opens nothing (AJ2)")
    }

    /// ★ His 12-11 — THE ROUTING. No Mac chosen: "Lattice this variant" starts THIS device's run with the lattice_variant job
    /// (not remote). A Mac chosen: no on-device run starts (the worker path, as before — it looks for the Mac first).
    func testLatticeThisVariantRunsOnThisIPadWithNoMacAndOnTheMacWithOne() throws {
        final class Seen { var requests: [RunRequest] = [] }
        for mac in [false, true] {
            let seen = Seen()
            RunModel.hostedTestRunner = { req, _, _ in
                seen.requests.append(req)
                return OptimizeOutcome(variants: [], stoppedOnMargin: false, cancelled: false, acceptedCount: 0)
            }
            defer { RunModel.hostedTestRunner = nil }
            let (h, _) = try results(mac: mac)
            try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
            XCTAssertNotNil(waitFor(h, "latticeWorkingOn"), "the page on the sent shape (mac: \(mac))")
            try h.tap("latticeThisVariant", "Lattice this variant", settle: 2)
            h.pump(1)
            if mac {
                XCTAssertFalse(seen.requests.contains { $0.jobMode == "lattice_variant" }, "★ a Mac chosen: no run here")
            } else {
                let r = try XCTUnwrap(seen.requests.last, "★ no Mac: this device's run started (toast: \(app.toast ?? "none"))")
                XCTAssertEqual(r.jobMode, "lattice_variant", "★ the lattice_variant job")
            }
        }
    }

    /// ★ #362 (12-11): a re-lattice result on Results as the Mac's path builds it (made data only) — read through
    /// `RelatticeStated`: none stated (no receipt, no provenance) shows no made-up margin and no tick; a stated pass shows
    /// core's own number.
    func testTheWorkerRelatticeResultShowsOnlyWhatCoreStated() throws {
        func outcome(_ stated: RelatticeStated.Facts) -> OptimizeOutcome {
            let verdict = RelatticeStated.verdict(stated)
            var v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5,
                                    massGrams: stated.massGrams > 0 ? stated.massGrams : 11, supportVolumeVoxels: 0,
                                    meshTriangleCount: 1, worstCaseMargin: verdict.margin, accepted: verdict.accepted,
                                    v3Passes: verdict.accepted, meshVertices: [0, 0, 0, 1, 0, 0, 0, 1, 0], meshIndices: [0, 1, 2])
            v.marginEffective = RelatticeStated.shownMargin(stated)   // as `drive` sets it
            return OptimizeOutcome(variants: [v], stoppedOnMargin: false, cancelled: false, acceptedCount: v.accepted ? 1 : 0,
                                   voxelVolumeMM3: 1, gridNx: 2, gridNy: 2, gridNz: 2, gridOrigin: .zero, spacing: 1,
                                   computedRemotely: true)
                .withLatticeReport(LatticeReport(topologyID: "octet", cellMM: 7, generateRelativeDensity: 0.3,
                                                 minRelativeDensity: 0.05, maxRelativeDensity: 0.9, regionScoped: true))
        }
        let unknown = RelatticeStated.facts(receipt: nil, provenance: nil)
        let (h, _) = try results(mac: true, outcome: outcome(unknown))
        h.pump(2)
        try h.picture("6_worker_relattice_after.png")
        try h.picture("7_relattice_no_layer_warning.png")   // ★ #362 (12-11): no interlayer number stated → no layer check
        try h.picture("9_checks_header_unknown.png")   // ★ #362: the same result, its Checks header no longer "All good"
        let stated = RelatticeStated.facts(
            receipt: Data(#"{"lattice_margin_worst_case": 1.8, "lattice_accepted": true, "lattice_mass_grams": 7.5}"#.utf8),
            provenance: nil)
        let (h2, _) = try results(mac: true, outcome: outcome(stated))
        h2.pump(2)
        try h2.picture("6b_worker_relattice_after_stated.png")
    }

    /// ★ #362 (12-11): the Library tile of a re-lattice result that states no margin reads "n/a" with the words' mark, never
    /// "Strong enough" (made data only: a Library of one part, its version holding that result).
    func testTheLibraryTileOfAnUnstatedResultReadsUnknown() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("s2l-tile-\(UUID().uuidString)", isDirectory: true)
        addTeardownBlock { try? FileManager.default.removeItem(at: root) }
        let store = ProjectStore(rootDir: root.appendingPathComponent("store", isDirectory: true))
        let src = root.appendingPathComponent("import", isDirectory: true)
        try FileManager.default.createDirectory(at: src, withIntermediateDirectories: true)
        let model = src.appendingPathComponent("Bracket.stl")
        try ParityLibraryShots.boxSTL(SIMD3(60, 30, 20)).write(to: model, atomically: true, encoding: .utf8)
        let snap = ProjectSnapshot(id: UUID(), name: "Bracket", material: "PA12", process: .fdm, modelFileName: "model.stl",
                                   originalFileName: "Bracket.stl", savedAt: Date(timeIntervalSince1970: 100),
                                   selection: SelectionModel(), force: ForceModel(), quality: .fast, optimized: true)
        try store.save(snap, modelSource: model)
        let unknown = RelatticeStated.facts(receipt: nil, provenance: nil)
        let verdict = RelatticeStated.verdict(unknown)
        let v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 11, supportVolumeVoxels: 0,
                                meshTriangleCount: 12, worstCaseMargin: verdict.margin, accepted: verdict.accepted,
                                v3Passes: verdict.accepted, meshVertices: AppBuildFixtures.outcome().variants[0].meshVertices,
                                meshIndices: AppBuildFixtures.outcome().variants[0].meshIndices)
        let o = OptimizeOutcome(variants: [v], stoppedOnMargin: false, cancelled: false, acceptedCount: 1, computedRemotely: true)
        try store.saveResults(try OutcomeCodec.encode(OutcomeCodec.dto(from: o)), id: snap.id)
        let core = FlexibleHisProject.repoRoot.appendingPathComponent("core")
        let app = AppModel(materialsPath: core.appendingPathComponent("src/materials/materials.json").path, store: store)
        app.loadMaterials()
        app.library.refresh()
        _ = app.library.proposal()
        try app.library.group(projectName: "Test project", partIDs: nil)
        app.library.route = .part(try XCTUnwrap(app.library.index.part(containing: snap.id)).id)
        let h = AppBuildHost(AppBuildRoot(model: app), size: AppBuildHost.landscape13, test: self)
        var waited = 0.0
        while app.library.version(snap.id)?.summary == nil, waited < 10 { h.pump(0.25); waited += 0.25 }
        h.pump(1)
        let s = try XCTUnwrap(app.library.version(snap.id)?.summary?.first, "the tile's summary")
        XCTAssertEqual(s.marginWords, "n/a", "★ unknown")
        XCTAssertNotEqual(LibraryStyle.verdictSymbol(s).label, "Strong enough")
        try h.picture("8_library_tile_unknown.png")
    }

    /// ★ #362 (12-11): two clicks in a row on Send to Lattice make ONE version and open ONE page. (Here the second click lands once
    /// Results has stepped aside, so only one call arrives; the repeat call itself is pinned by
    /// SendToLatticeTests.testARepeatSendForTheShapeStillOpeningIsIgnored.)
    func testTwoSendsInARowMakeOneVersionAndASendAfterClosingStillWorks() throws {
        let (h, p) = try results(mac: true)
        let v1 = p.id
        XCTAssertEqual(app.library.version(v1)?.number.description, "1", "premise: v1")
        let send = try h.probe("resultsSendToLattice", "Send to Lattice")
        // two clicks sent back to back, with no pump between them
        let loc = NSPoint(x: send.midX, y: h.size.height - send.midY)
        for _ in 0..<2 {
            for t in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
                h.window.sendEvent(NSEvent.mouseEvent(with: t, location: loc, modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime,
                                                      windowNumber: h.window.windowNumber, context: nil, eventNumber: 0, clickCount: 1,
                                                      pressure: 1)!)
            }
        }
        h.pump(2)
        XCTAssertNotNil(waitFor(h, "latticeWorkingOn"), "★ the page is up on the shape")
        let v2 = p.id
        XCTAssertNotEqual(v2, v1)
        XCTAssertEqual(app.library.version(v2)?.number.description, "2", "★ ONE new version, not two")
        let numbers = try XCTUnwrap(app.library.index.part(containing: v2)).versions.map(\.number.description).sorted()
        XCTAssertEqual(numbers, ["1", "2"], "★ only v2 was made")
    }

    /// ★ #362 (12-11): a send whose page opened and was closed is no longer in flight — the next send opens the page again, as
    /// today (and, as today, as its own new version).
    func testASendAfterThePageWasClosedStillWorks() throws {
        let (h, p) = try results(mac: true)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeWorkingOn"), "the first send's page")
        try h.tap("latticePageClose", "the page's close", settle: 1.5)
        XCTAssertNil(h.frames.all["latticeWorkingOn"], "the page is closed")
        try reachResultsAgain(h, p, via: { try h.pickFromMenu("capsuleMenu", "Topology", what: "back to Topology") })
        try h.tap("resultsSendToLattice", "Send to Lattice again", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeWorkingOn"), "★ a later send still opens the page")
        XCTAssertEqual(app.library.version(p.id)?.number.description, "3", "★ as today: the later send is its own version")
    }

    /// ★ #362 (12-11): a send that was left at the splash ("Exit without selection") is no longer in flight — the next send asks
    /// again, as today.
    func testASendAfterTheSplashWasLeftStillWorks() throws {
        let (h, p) = try results(mac: true, typeChosen: false)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeModeModal"), "the splash")
        try h.tap("latticeModeExit", "Exit without selection", settle: 2)
        try reachResultsAgain(h, p, via: {})
        try h.tap("resultsSendToLattice", "Send to Lattice again", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeModeModal"), "★ the later send asks again")
    }

    /// Back to Topology's Results for a second send. This fixture's result and kept run files live in memory only (never saved to
    /// the version), so a stage move that re-reads the version leaves Topology with neither: the same ones are put back, the pick
    /// kept — as a saved version would give them.
    private func reachResultsAgain(_ h: AppBuildHost, _ p: ProjectModel, via go: () throws -> Void) throws {
        try go()
        h.pump(2)
        if p.run.outcome(lattice: false) == nil { p.run.restoreOutcome(SendToLatticeTests.remoteOutcome()); h.pump(2) }
        p.relatticeArtifacts = RelatticeArtifacts(jobJSON: try RemoteRun.buildJobJSON(try XCTUnwrap(app.makeRunRequest())),
                                                  designBin: SendToLatticeTests.design(fractions: [0.5]))
        if app.library.chosenResult(folder: p.id) != 1 { app.library.pick(folder: p.id, result: 1); h.pump(1) }
        try h.tap("capsuleResults", "Topology's Results", settle: 2)
    }

    /// The SAME variant page opened the OLD way (the Lattice ⌃'s "Lattice an optimized result ›", `openLatticePage`), for
    /// comparison with Send to Lattice's picture (both on the Lattice stage). The result carries a field, as the old entry needs.
    func testTheOldEntryOpensTheSameVariantPage() throws {
        let (h, _) = try results(mac: true, field: true)
        try h.pickFromMenu("capsuleMenu", "Structural", what: "the stage menu")
        h.pump(1)
        try h.tap("latticeSplitMore", "the Lattice ⌃", settle: 1)
        try h.tap("lattice-split-result", "Lattice an optimized result ›", settle: 1)
        try h.tap("lattice-split-result-1", "its result b", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeWorkingOn"), "★ the old entry's variant page is up")
        try h.picture("2b_old_entry_same_variant_page.png")
    }

    /// ★ His 12-10 words: grey until a shape is picked (Pick this), live once one is. Results as the workspace mounts it.
    func testGreyUntilAShapeIsPickedThenItSendsThePickedShape() throws {
        let ui = LoadScenarioHostedTests()
        final class Sent { var all: [Int] = [] }
        for picked in [nil, 1] as [Int?] {
            let sent = Sent()
            let o = SendToLatticeTests.remoteOutcome()
            let rm = ResultsModel(projectName: "Send", outcome: o)
            let h = ui.host(ResultsScreen(projectName: "Send", outcome: o, onLattice: { sent.all.append($0) },
                                          undo: {}, redo: {}, resultsModel: rm, version: "v1", pickedVariant: picked,
                                          onPick: { _ in })
                                .frame(width: AppBuildHost.landscape13.width, height: AppBuildHost.landscape13.height),
                            size: AppBuildHost.landscape13)
            ui.pump(2)
            let f = try XCTUnwrap(h.frames.all["resultsSendToLattice"], "Send to Lattice is drawn (\(String(describing: picked)))")
            ui.click(h, CGPoint(x: f.midX, y: f.midY))
            if picked == nil {
                XCTAssertNotNil(h.frames.all["resultsSendToLatticeGrey"], "★ grey with no shape picked")
                XCTAssertEqual(sent.all, [], "★ a grey button sends nothing")
            } else {
                XCTAssertNil(h.frames.all["resultsSendToLatticeGrey"], "★ live once a shape is picked")
                XCTAssertEqual(sent.all, [1], "★ it sends the PICKED shape")
            }
        }
    }

    /// The Lattice stage's own Results (a print file's) have no Send to Lattice: it is Topology's result that is sent.
    func testTheButtonIsTopologysOnly() throws {
        let ws = try FlexibleSource.code("WorkspacePlaceholder.swift")
        XCTAssertTrue(ws.contains("onLattice: stage == .topology ? { (idx: Int) in sendTopologyResultToLattice(idx) } : nil,"))
    }
}
#endif
