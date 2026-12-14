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
import CryptoKit
import ImageIO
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
    /// The face `results(protect: true)` set Protect on (a face no other group holds).
    var protectedFace: FaceID?

    func results(mac: Bool, field: Bool = false, typeChosen: Bool = true, protect: Bool = false, flexible: Bool = false,
                 flexibleSetup: FlexibleStageSettings? = nil, outcome given0: OptimizeOutcome? = nil,
                 shape: ((ProjectModel) throws -> OptimizeOutcome)? = nil,
                 size: CGSize = AppBuildHost.landscape13) throws -> (AppBuildHost, ProjectModel) {
        try chooseAMac(mac)
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: true)
        let p = r.project
        app = r.app
        p.lattice.flexible = nil
        p.lattice.chooseLatticeType(.structural)
        if !typeChosen { p.lattice.clearLatticeType() }   // a project whose Lattice stage has not asked yet
        if flexible { p.lattice.clearLatticeType(); p.lattice.flexible = flexibleSetup ?? .newSetup() }   // a Flexible project
        if let c = p.selection.groups.first(where: { $0.name == "Group C" }) { p.force.makeAnchor(c.id) }   // no group pending
        if protect {   // Topology's Protect on a face of its own, before the kept job is built (so the kept job carries it)
            let used = Set(p.selection.groups.flatMap(\.faces))
            let free = try XCTUnwrap(Array(Set(try XCTUnwrap(p.viewerMesh).faceIDs)).sorted().first { !used.contains($0) },
                                     "premise: a face no group holds")
            let g = p.selection.addGroup(); p.selection.addFaces([free], to: g); p.selection.clearActive()
            p.force.sync(groups: p.selection.groups)
            p.force.setProtected(g, true)
            protectedFace = free
        }
        let o = SendToLatticeTests.remoteOutcome()
        let given = try given0 ?? shape?(p)   // a result made from this part (before the screen opens)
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
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: size, test: self)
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
        try assertTheStageOnTheSentShape(h, p, "a type chosen")
        XCTAssertNil(h.frames.all["latticeModeModal"], "★ no splash: the type was chosen before")
        XCTAssertNil(h.frames.all["resultsExport"], "★ Results stepped aside")
        XCTAssertEqual(p.lattice.stageMode, .structural, "★ the same lattice")
        XCTAssertNotEqual(p.id, old, "★ a new version")
        XCTAssertGreaterThan(app.library.version(p.id)?.number ?? 0, before, "★ the next number")
        XCTAssertTrue(app.library.store.holdsProject(id: old), "★ the old version is kept")
        try h.picture("10_sent_shape_in_lattice_stage_setup.png")
        // ✂ (Edit faces) is greyed, as on every stage; on a sent shape — no faces — it opens nothing
        try h.tap("capsuleScissors", "Edit faces", settle: 1.5)
        XCTAssertTrue(h.frames.all.keys.filter { $0.hasPrefix("cutTool") }.isEmpty, "★ no Edit faces on a shape with no faces")
        XCTAssertNotNil(h.frames.all["capsuleSetup"], "★ still the stage's tab row")
    }

    /// ★ his 12-11: the Lattice STAGE on the sent shape — its own tab row "Lattice | Setup | Results | Edit faces" (Results
    /// hidden until it has a result), never the old page; the shape kept on the version.
    private func assertTheStageOnTheSentShape(_ h: AppBuildHost, _ p: ProjectModel, _ what: String) throws {
        XCTAssertNotNil(waitFor(h, "capsuleLattice"), "★ \(what): the Lattice stage's tab row")
        XCTAssertNotNil(h.frames.all["capsuleSetup"], "★ \(what): its Setup")
        XCTAssertNotNil(h.frames.all["capsuleScissors"], "★ \(what): its ✂ (Edit faces, greyed)")
        XCTAssertNil(h.frames.all["latticeWorkingOn"], "★ \(what): never the old page")
        let sent = try XCTUnwrap(p.sentShape, "★ \(what): the shape is kept on the version")
        XCTAssertEqual(sent.variantIndex, 1, "\(what): result b, the picked one")
        XCTAssertNotNil(app.library.store.loadSentShape(id: p.id), "★ \(what): its shape, job and design kept beside the version")
    }

    /// ★ His 12-11: no lattice type chosen yet → the Lattice splash asks (today's first-visit rule) with the shape held; the
    /// pick opens that lattice's page on the sent shape.
    func testWithNoTypeTheSplashAsksAndThePickOpensThePageOnTheSentShape() throws {
        let (h, p) = try results(mac: true, typeChosen: false)
        XCTAssertNil(p.lattice.stageMode, "premise: no type yet")
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotEqual(AppPopups.shared.current?.title, SendToLatticeCopy.title, "★ nothing blocks it")
        XCTAssertNotNil(waitFor(h, "latticeModeModal"), "★ the splash asks which lattice")
        XCTAssertNil(p.sentShape, "★ nothing sent before the pick")
        try h.picture("2_splash_on_send.png")
        try h.tap("latticeModeUse-structural", "Use Structural", settle: 2)
        XCTAssertNil(h.frames.all["latticeModeModal"], "★ the splash is gone")
        try assertTheStageOnTheSentShape(h, p, "the splash's pick")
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
        XCTAssertNil(p.sentShape, "★ nothing sent")
        XCTAssertFalse(p.lattice.enabled, "★ today's exit: the lattice is off")
    }

    /// ★ His 12-11 ("lattices ... run on the iPad alone as well"): with no Mac chosen nothing blocks Send to Lattice.
    func testWithNoMacSendToLatticeOpensTheShape() throws {
        let (h, p) = try results(mac: false)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotEqual(AppPopups.shared.current?.title, SendToLatticeCopy.title, "★ no Mac is no longer a block")
        try assertTheStageOnTheSentShape(h, p, "no Mac")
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
        XCTAssertNil(p.sentShape, "★ nothing sent")
    }

    /// ★ His 12-11 — THE ROUTING, from the Lattice STAGE's own button on the sent shape. No Mac chosen: THIS device's run with
    /// the lattice_variant job (the Lattice stage's). A Mac chosen: no on-device run starts (the worker path, as before — it
    /// looks for the Mac first).
    func testTheStagesLatticeButtonOnTheSentShapeRunsOnThisIPadWithNoMacAndOnTheMacWithOne() throws {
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
            XCTAssertNotNil(waitFor(h, "capsuleLattice"), "the stage on the sent shape (mac: \(mac))")
            try leaveTheCellsPageIfUp(h)
            try h.tap("latticeButton", "the stage's Lattice", settle: 2)
            h.pump(1)
            if mac {
                XCTAssertFalse(seen.requests.contains { $0.jobMode == "lattice_variant" }, "★ a Mac chosen: no run here")
            } else {
                let r = try XCTUnwrap(seen.requests.last, "★ no Mac: this device's run started (toast: \(app.toast ?? "none"))")
                XCTAssertEqual(r.jobMode, "lattice_variant", "★ the lattice_variant job")
                XCTAssertTrue(r.onSentShape, "★ the Lattice stage's run on the sent shape")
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
        XCTAssertNotNil(waitFor(h, "capsuleLattice"), "★ the stage is up on the shape")
        let v2 = p.id
        XCTAssertNotEqual(v2, v1)
        XCTAssertEqual(app.library.version(v2)?.number.description, "2", "★ ONE new version, not two")
        let numbers = try XCTUnwrap(app.library.index.part(containing: v2)).versions.map(\.number.description).sorted()
        XCTAssertEqual(numbers, ["1", "2"], "★ only v2 was made")
    }

    /// ★ #362 (12-11): a send that reached the stage is no longer in flight — back on Topology, the next send goes to the stage
    /// again, as today (and, as today, as its own new version).
    func testASendAfterGoingBackToTopologyStillWorks() throws {
        let (h, p) = try results(mac: true)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotNil(waitFor(h, "capsuleLattice"), "the first send's stage")
        try reachResultsAgain(h, p, via: {
            try leaveTheCellsPageIfUp(h)
            try h.pickFromMenu("capsuleMenu", "Topology", what: "back to Topology")
        })
        try h.tap("resultsSendToLattice", "Send to Lattice again", settle: 2)
        try assertTheStageOnTheSentShape(h, p, "a later send")
        XCTAssertEqual(app.library.version(p.id)?.number.description, "3", "★ as today: the later send is its own version")
    }

    /// ★ his 12-11: the sent shape stays with the version — after a trip to Topology and back, and after the workspace is
    /// opened again (a new screen on the saved version: the shape read from what the version keeps beside it). Shown by the
    /// stage's Lattice button: it lattices the sent shape (the lattice_variant job, the stage's run), not the part as imported.
    func testTheSentShapeStaysAfterATripToTopologyAndAReopen() throws {
        final class Seen { var requests: [RunRequest] = [] }
        let seen = Seen()
        RunModel.hostedTestRunner = { req, _, _ in
            seen.requests.append(req)
            return OptimizeOutcome(variants: [], stoppedOnMargin: false, cancelled: false, acceptedCount: 0)
        }
        defer { RunModel.hostedTestRunner = nil }
        let (h, p) = try results(mac: false)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        try assertTheStageOnTheSentShape(h, p, "sent")
        try leaveTheCellsPageIfUp(h)
        try h.pickFromMenu("capsuleMenu", "Topology", what: "to Topology")
        h.pump(1)
        XCTAssertNil(h.frames.all["capsuleLattice"], "on Topology")
        try h.pickFromMenu("capsuleMenu", "Structural", what: "back to the Lattice stage")
        h.pump(1)
        try leaveTheCellsPageIfUp(h)
        try h.tap("latticeButton", "the stage's Lattice", settle: 2)
        h.pump(1)
        let afterTrip = try XCTUnwrap(seen.requests.last, "★ after the trip: the stage's run (toast: \(app.toast ?? "none"))")
        XCTAssertEqual(afterTrip.jobMode, "lattice_variant", "★ on the sent shape after a trip to Topology")
        XCTAssertTrue(afterTrip.onSentShape)
        // opened again: the saved version holds the shape, and a new screen draws and lattices it
        XCTAssertEqual(app.library.store.snapshot(id: p.id)?.sentShape, p.sentShape, "★ the version's file keeps the sent shape")
        seen.requests = []
        p.run.reset()
        let h2 = AppBuildHost(WorkspacePlaceholder(model: app, project: p), size: AppBuildHost.landscape13, test: self)
        h2.pump(3)
        if h2.frames.all["capsuleLattice"] == nil { try h2.pickFromMenu("capsuleMenu", "Structural", what: "the Lattice stage"); h2.pump(1) }
        try leaveTheCellsPageIfUp(h2)
        try h2.tap("latticeButton", "the stage's Lattice, reopened", settle: 2)
        h2.pump(1)
        let reopened = try XCTUnwrap(seen.requests.last, "★ reopened: the stage's run (toast: \(app.toast ?? "none"))")
        XCTAssertEqual(reopened.jobMode, "lattice_variant", "★ reopened: still on the sent shape")
        XCTAssertTrue(reopened.onSentShape)
    }

    /// ★ his rule ("only the loads and anchors should be passed over to the Lattice stage. You if you want it protected, you
    /// have to set it yourself again"): Topology's Protect is in the job the send keeps, yet the lattice_variant document the
    /// stage's Lattice button sends for the shape — after a reopen — carries none of it, and its loads and anchors are the kept
    /// job's.
    func testASentShapesLatticeJobCarriesNoProtectAfterAReopen() throws {
        RunModel.hostedTestRunner = { _, _, _ in OptimizeOutcome(variants: [], stoppedOnMargin: false, cancelled: false, acceptedCount: 0) }
        defer { RunModel.hostedTestRunner = nil; LatticeLayoutPreview.sentShapeJob = nil }
        let (h, p) = try results(mac: false, protect: true)
        XCTAssertTrue(p.usesLatticeList, "premise: a lattice-list project")
        let face = Int(p.runFaceID(try XCTUnwrap(protectedFace)))
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        try assertTheStageOnTheSentShape(h, p, "sent")
        let kept = try Self.object(try XCTUnwrap(app.library.store.loadSentShape(id: p.id)?.jobJSON, "premise: the kept job"))
        XCTAssertNotNil(Self.protections(kept).faces[face], "premise: the kept job carries Topology's Protect on the face")
        // opened again: a new screen on the saved version
        p.run.reset()
        LatticeLayoutPreview.sentShapeJob = nil
        let h2 = AppBuildHost(WorkspacePlaceholder(model: app, project: p), size: AppBuildHost.landscape13, test: self)
        h2.pump(3)
        if h2.frames.all["capsuleLattice"] == nil { try h2.pickFromMenu("capsuleMenu", "Structural", what: "the Lattice stage"); h2.pump(1) }
        try leaveTheCellsPageIfUp(h2)
        try h2.tap("latticeButton", "the stage's Lattice, reopened", settle: 2)
        h2.pump(1)
        let job = try Self.object(try XCTUnwrap(LatticeLayoutPreview.sentShapeJob,
                                                "★ the button sent the shape's job (toast: \(app.toast ?? "none"))"))
        XCTAssertNil(Self.protections(job).faces[face], "★ no protection on the Protect face")
        XCTAssertEqual(Self.protections(job).regions, 0, "★ no region protection")
        // Protect's own keep regions (the face at his Protect depth), as Topology's run makes them
        let free = try XCTUnwrap(protectedFace), d = p.force.faceProtectDepthMM
        let protectKeeps = Set(try p.protectKeepRegions((faceIDs: [face], depthMM: d, depthsMM: [d], regionIDs: [], regionDepthsMM: [],
                                                         viewerFaceIDs: [free]),
                                                        resolution: try XCTUnwrap(RelatticeJobBuilder.resolution(of: try JSONSerialization.data(withJSONObject: kept))))
            .map { try JSONSerialization.data(withJSONObject: $0.json, options: [.sortedKeys]) })
        XCTAssertFalse(protectKeeps.isEmpty, "premise: Protect makes keep regions")
        XCTAssertTrue(protectKeeps.isSubset(of: try Self.keeps(kept)), "premise: the kept job carries them")
        XCTAssertTrue(try Self.keeps(job).isDisjoint(with: protectKeeps), "★ none of Protect's keep regions")
        XCTAssertEqual(try Self.loadCase(job), try Self.loadCase(kept), "★ the loads and anchors: the kept job's")
        XCTAssertTrue(p.selection.groups.contains { p.force.isProtected($0.id) }, "★ Topology's Protect is still set")
    }

    static func object(_ doc: Data) throws -> [String: Any] {
        try XCTUnwrap(try JSONSerialization.jsonObject(with: doc) as? [String: Any])
    }
    /// The load case without its protections (sorted, for an exact compare).
    static func loadCase(_ obj: [String: Any]) throws -> Data {
        var loads = obj["loads"] as? [String: Any] ?? [:]
        for k in RelatticeJobBuilder.protectionLoadKeys { loads[k] = nil }
        return try JSONSerialization.data(withJSONObject: loads, options: [.sortedKeys])
    }
    /// face id → protection depth (per-face entries, else the one global depth); region protections counted apart.
    static func protections(_ obj: [String: Any]) -> (faces: [Int: Double], regions: Int) {
        let loads = obj["loads"] as? [String: Any] ?? [:]
        let global = loads["face_protection_depth_mm"] as? Double ?? 0
        if let ids = loads["face_protections"] as? [Int] { return (Dictionary(ids.map { ($0, global) }, uniquingKeysWith: { a, _ in a }), 0) }
        var out: [Int: Double] = [:], regions = 0
        for e in loads["face_protections"] as? [[String: Any]] ?? [] {
            if let f = e["face_id"] as? Int { out[f] = e["depth_mm"] as? Double ?? global }
            if e["region_id"] != nil { regions += 1 }
        }
        return (out, regions)
    }
    static func keeps(_ obj: [String: Any]) throws -> Set<Data> {
        Set(try (obj["keep_regions"] as? [Any] ?? []).map { try JSONSerialization.data(withJSONObject: $0, options: [.sortedKeys]) })
    }

    /// ★ his 12-12 ("Just leave it going to the splash screen"): on a Flexible project a send shows the splash, keeps nothing
    /// and makes no version; leaving the splash leaves Flexible as it was. A Flexible version never holds a sent shape.
    func testAFlexibleProjectsSendShowsTheSplashAndKeepsNoShape() throws {
        let (h, p) = try results(mac: true, flexible: true)
        XCTAssertNotNil(p.lattice.flexible, "premise: a Flexible project")
        let old = p.id
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeModeModal"), "★ the splash asks which lattice")
        XCTAssertNil(p.sentShape, "★ nothing kept on a Flexible version")
        XCTAssertEqual(p.id, old, "★ no new version")
        XCTAssertNil(app.library.store.loadSentShape(id: p.id), "★ no shape files")
        try h.tap("latticeModeExit", "Exit without selection", settle: 2)
        XCTAssertNotNil(p.lattice.flexible, "★ Flexible stays as it was")
        XCTAssertNil(p.sentShape, "★ still no sent shape")
    }

    /// ★ The review's round 2 (R2-B1): on a Flexible project whose setup is NOT a new one, a send's splash answered with
    /// Flexible keeps the owner's setup on the same version — no new version, no "describe" ask, no sent shape.
    func testAFlexibleProjectsSendThenFlexibleOnTheSplashKeepsItsChangedSetupAndVersion() throws {
        var changed = FlexibleStageSettings.newSetup()
        changed.nozzleTempC = 231   // any stored setting that differs from a new setup
        let (h, p) = try results(mac: true, flexible: true, flexibleSetup: changed)
        XCTAssertNotEqual(p.lattice.flexible, .newSetup(), "premise: the setup is changed from a new one")
        let old = p.id, filed = app.library.store.snapshot(id: old)?.lattice?.flexible
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeModeModal"), "★ the splash asks which lattice")
        try h.tap("latticeModeUse-flexible", "Use Flexible", settle: 2)
        XCTAssertNil(h.frames.all["latticeModeModal"], "★ the splash is gone")
        XCTAssertEqual(p.id, old, "★ no new version")
        XCTAssertEqual(p.lattice.flexible, changed, "★ the owner's setup stays")
        XCTAssertEqual(app.library.store.snapshot(id: old)?.lattice?.flexible, filed, "★ the version's file is as it was")
        XCTAssertNil(p.sentShape, "★ no sent shape")
        XCTAssertNil(app.library.store.snapshot(id: old)?.sentShape, "★ none on the version's file")
        XCTAssertNil(app.library.store.loadSentShape(id: old), "★ no shape files")
        XCTAssertFalse(AppPopups.shared.current?.title.hasSuffix(" made") ?? false,
                       "★ no \"describe this version\" ask: \(AppPopups.shared.current?.title ?? "")")
    }

    /// (Check only, R2-B1's note) a send on a Flexible project answered with Structural: the version it came from still
    /// holds its Flexible setup when read back from the store.
    func testAFlexibleProjectsSendThenStructuralLeavesTheSourceVersionsFlexible() throws {
        let (h, p) = try results(mac: true, flexible: true)
        let old = p.id
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        XCTAssertNotNil(waitFor(h, "latticeModeModal"), "the splash")
        try h.tap("latticeModeUse-structural", "Use Structural", settle: 2)
        XCTAssertNotNil(app.library.store.snapshot(id: old)?.lattice?.flexible, "★ the source version keeps Flexible")
    }

    /// The sent shape is latticed by the older lattice maker (octet only): another type is refused on the button in the
    /// picker's own words, as the old variant page did, and no run starts.
    func testATypeTheOlderMakerCannotLayIsRefusedOnASentShape() throws {
        final class Seen { var n = 0 }
        let seen = Seen()
        RunModel.hostedTestRunner = { _, _, _ in seen.n += 1; return OptimizeOutcome(variants: [], stoppedOnMargin: false, cancelled: false, acceptedCount: 0) }
        defer { RunModel.hostedTestRunner = nil }
        let (h, p) = try results(mac: false)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        try assertTheStageOnTheSentShape(h, p, "sent")
        try leaveTheCellsPageIfUp(h)
        p.lattice.topologyID = "kelvin"
        h.pump(1)
        XCTAssertTrue(LatticeTypeCatalog.stageRefusal("kelvin", structural: true, newEngine: false)?.contains(LatticeTypeCatalog.oldRunPending) == true,
                      "premise: the older maker's words for kelvin")
        app.toast = nil
        try h.tap("latticeButton", "the stage's Lattice", settle: 2)
        h.pump(1)
        XCTAssertEqual(seen.n, 0, "★ no run on a type the older maker cannot lay")
        XCTAssertFalse((app.toast ?? "").hasPrefix("Can’t build the re-lattice job"), "★ never the wrong reason (the review's B4)")
    }

    /// ★ his 12-11: the sent shape's lattice is the LATTICE stage's result — it opens under the Lattice stage's Results, and
    /// Topology's result stays as it was (the splash's type pick is a setting change on a version with a result, so his 11-23
    /// rule makes the next version: Topology's result stays on the version it came from).
    func testTheSentShapesResultIsTheLatticeStagesAndTopologysStays() throws {
        RunModel.hostedTestRunner = { _, _, _ in
            var v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 9, supportVolumeVoxels: 0,
                                    meshTriangleCount: 1, worstCaseMargin: 1.8, accepted: true, v3Passes: true,
                                    meshVertices: AppBuildFixtures.outcome().variants[0].meshVertices,
                                    meshIndices: AppBuildFixtures.outcome().variants[0].meshIndices)
            v.marginEffective = 1.8
            return OptimizeOutcome(variants: [v], stoppedOnMargin: false, cancelled: false, acceptedCount: 1,
                                   voxelVolumeMM3: 1, gridNx: 2, gridNy: 2, gridNz: 2, gridOrigin: .zero, spacing: 1)
                .withLatticeReport(LatticeReport(topologyID: "octet", cellMM: 7, generateRelativeDensity: 0.3,
                                                 minRelativeDensity: 0.05, maxRelativeDensity: 0.9, regionScoped: true))
        }
        defer { RunModel.hostedTestRunner = nil }
        let (h, p) = try results(mac: false, typeChosen: false)
        let topology = try XCTUnwrap(p.run.outcome(lattice: false), "premise: Topology's result")
        let from = p.id
        try h.tap("resultsSplitMore", "Topology Results' ⌃", settle: 1)
        XCTAssertNotNil(h.frames.all["results-split-orientation"], "control: Print orientation on Topology's result")
        try h.tap("resultsSplitMore", "Topology Results' ⌃ closed", settle: 1)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        try h.tap("latticeModeUse-structural", "Use Structural", settle: 2)
        try assertTheStageOnTheSentShape(h, p, "the splash's pick")
        try leaveTheCellsPageIfUp(h)
        try h.tap("latticeButton", "the stage's Lattice", settle: 2)
        var waited = 0.0
        while p.run.phase == .running, waited < 10 { h.pump(0.25); waited += 0.25 }
        h.pump(1)
        let lattice = try XCTUnwrap(p.run.outcome(lattice: true), "★ the result is the Lattice stage's")
        XCTAssertNotNil(waitFor(h, "resultsExport", seconds: 3), "★ the Lattice run that landed opened its Results by itself")
        XCTAssertNotNil(h.frames.all["capsuleLattice"], "★ on the Lattice stage")
        XCTAssertEqual(lattice.latticeReport?.onSentShape, true)
        XCTAssertEqual(lattice.variants.first?.massGrams, 9)
        let kept = try OutcomeCodec.decode(try XCTUnwrap(app.library.store.loadResultsData(id: from), "premise: the version it came from"))
        XCTAssertEqual(kept.variants.count, topology.variants.count, "★ Topology's result stays as it was")
        XCTAssertTrue(LatticeSavedResult.opensInLattice(lattice), "★ it opens on the Lattice stage")
        XCTAssertFalse(LatticeSavedResult.opensInLattice(kept), "★ a Topology result still opens on Topology")
        if h.frames.all["resultsExport"] == nil { try h.tap("capsuleResults", "the Lattice stage's Results", settle: 2) }
        XCTAssertNotNil(waitFor(h, "resultsExport"), "★ the Lattice stage's Results is up")
        // ★ no Print orientation on a sent shape's result (it would check and keep the part's print file over it)
        try h.tap("resultsSplitMore", "Results' ⌃", settle: 1)
        XCTAssertNotNil(h.frames.all["results-split-library"], "premise: the ⌃ drawer is open")
        XCTAssertNil(h.frames.all["results-split-orientation"], "★ no Print orientation on the sent shape's result")
        try h.tap("resultsSplitMore", "Results' ⌃ closed", settle: 1)
        XCTAssertNotNil(h.frames.all["capsuleLattice"], "★ under the Lattice stage's tab row")
        try h.picture("11_sent_shape_lattice_results.png")
    }

    /// ★ his 12-11, THE R30 STOPGAP: on a sent shape the Lattice stage's lattice preview (the old engine's bake) is laid IN THE
    /// SHAPE — its mesh, graded from its own field — and laid again when a setting changes. The shape here is a lookalike (the
    /// fixture part's own mesh drawn in to 80 % about its centre, a field rising across it): never his files.
    /// ★★ R30, a real carve's preview (`LatticeTriangleTree`, his 12-13 "Yes. Absolutely fix this for R30"): the reviewer's
    /// before/after on a NORMAL shape. The stopgap's lookalike (the fixture part drawn in to 80 %) is sent to the Lattice stage
    /// twice and laid by the old engine's bake — the code the tree changed: once by the scatter (today's code; this shape's
    /// default, its work is small), once with the tree forced. The same lattice, the same picture, pixel for pixel (11",
    /// dark; APP_BUILD_SHOT_DIR).
    func testASentShapesLatticeIsTheSameThroughTheTree() throws {
        guard let dir = ProcessInfo.processInfo.environment["APP_BUILD_SHOT_DIR"] else { throw XCTSkip("pictures only") }
        defer { LatticeTriangleTree.forced = nil }
        var laid: [Int] = []
        let names = ["before_sent_shape_lattice_scatter_3d.png", "after_sent_shape_lattice_tree_3d.png"]
        for (tree, name) in zip([false, true], names) {
            LatticeTriangleTree.forced = tree
            let (h, p) = try results(mac: true, shape: { p in
                let part = try XCTUnwrap(p.viewerMesh, "premise: the part's mesh")
                let lo = part.bounds.min, hi = part.bounds.max, c = (lo + hi) / 2
                var verts = part.positions
                for i in stride(from: 0, to: verts.count, by: 3) {
                    for k in 0..<3 { verts[i + k] = c[k] + 0.8 * (verts[i + k] - c[k]) }
                }
                let idx = part.indices.map { Int32($0) }
                let n = 8, step = Double((hi - lo).max()) / Double(n - 1)
                let field: [Float] = (0..<(n * n * n)).map { Float(1 + 40 * Double($0 % n) / Double(n - 1)) }
                let o = SendToLatticeTests.remoteOutcome()
                return OptimizeOutcome(variants: o.variants.map { v in
                    OptimizeVariant(requestedVolumeFraction: v.requestedVolumeFraction, achievedVolumeFraction: v.achievedVolumeFraction,
                                    massGrams: v.massGrams, supportVolumeVoxels: 0, meshTriangleCount: idx.count / 3, worstCaseMargin: 2,
                                    accepted: true, v3Passes: true, meshVertices: verts, meshIndices: idx, vonMisesField: field)
                }, stoppedOnMargin: false, cancelled: false, acceptedCount: 3, voxelVolumeMM3: 1, gridNx: n, gridNy: n, gridNz: n,
                   gridOrigin: SIMD3<Double>(Double(lo.x), Double(lo.y), Double(lo.z)), spacing: step, computedRemotely: true,
                   solvedBy: "Test Mac")
            }, size: AppBuildHost.landscape11)
            p.name = "Normal part"
            LatticeLayoutPreview.oldEngineBakeLatticed = -1   // before the send: a quick lay (Release) lands before any tap
            try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
            try assertTheStageOnTheSentShape(h, p, "sent")
            try leaveTheCellsPageIfUp(h)
            if h.frames.all["view-Lattice preview-on"] == nil { try h.tap("view-Lattice preview", "the lattice preview", settle: 1.5) }
            if h.frames.all["latticeSettingsPanel"] != nil { try h.tap("capsuleLattice", "the page's Save", settle: 1.5) }
            let end = Date().addingTimeInterval(120)
            while LatticeLayoutPreview.oldEngineBakeLatticed < 0, Date() < end { h.pump(0.5) }
            h.pump(3)
            XCTAssertGreaterThan(LatticeLayoutPreview.oldEngineBakeLatticed, 0, "★ \(name): a lattice laid in the shape")
            laid.append(LatticeLayoutPreview.oldEngineBakeLatticed)
            try CarvePickHostedTests.shot3D(h, name)
        }
        XCTAssertEqual(laid.first, laid.last, "★ the same lattice")
        func pixels(_ name: String) throws -> Data {
            let url = URL(fileURLWithPath: dir).appendingPathComponent(name)
            let src = try XCTUnwrap(CGImageSourceCreateWithURL(url as CFURL, nil), "\(name) reads")
            return try XCTUnwrap(CGImageSourceCreateImageAtIndex(src, 0, nil)?.dataProvider?.data as Data?)
        }
        let a = try pixels(names[0]), b = try pixels(names[1])
        let differ = a.count == b.count ? zip(a, b).filter { $0 != $1 }.count : -1
        print("SENT SHAPE BEFORE/AFTER: laid \(laid), \(differ) of \(a.count) bytes differ")
        XCTAssertEqual(differ, 0, "★ the same picture, pixel for pixel")
    }

    func testTheStopgapLaysTheLatticeInTheSentShapeAndRedrawsOnASettingChange() throws {
        var shape: UInt64 = 0, partHash: UInt64 = 0
        let (h, p) = try results(mac: true, shape: { p in
            let part = try XCTUnwrap(p.viewerMesh, "premise: the part's mesh")
            partHash = part.signature.contentHash
            let lo = part.bounds.min, hi = part.bounds.max, c = (lo + hi) / 2
            var verts = part.positions
            for i in stride(from: 0, to: verts.count, by: 3) {
                for k in 0..<3 { verts[i + k] = c[k] + 0.8 * (verts[i + k] - c[k]) }
            }
            let idx = part.indices.map { Int32($0) }
            shape = ViewerMesh(vertices: verts, indices: idx, faceIDs: [], faceGeometry: [], pseudoFaces: false,
                               smoothShaded: true).signature.contentHash
            let n = 8, step = Double((hi - lo).max()) / Double(n - 1)
            let field: [Float] = (0..<(n * n * n)).map { Float(1 + 40 * Double($0 % n) / Double(n - 1)) }   // rising along x
            let o = SendToLatticeTests.remoteOutcome()
            return OptimizeOutcome(variants: o.variants.map { v in
                OptimizeVariant(requestedVolumeFraction: v.requestedVolumeFraction, achievedVolumeFraction: v.achievedVolumeFraction,
                                massGrams: v.massGrams, supportVolumeVoxels: 0, meshTriangleCount: idx.count / 3, worstCaseMargin: 2,
                                accepted: true, v3Passes: true, meshVertices: verts, meshIndices: idx, vonMisesField: field)
            }, stoppedOnMargin: false, cancelled: false, acceptedCount: 3, voxelVolumeMM3: 1, gridNx: n, gridNy: n, gridNz: n,
               gridOrigin: SIMD3<Double>(Double(lo.x), Double(lo.y), Double(lo.z)), spacing: step, computedRemotely: true,
               solvedBy: "Test Mac")
        })
        XCTAssertNotEqual(shape, partHash, "premise: the shape is not the part")
        // reset BEFORE the send (R30, 12-13): a Release build lays this small shape within the send's own taps, so a reset
        // after them wiped the finished lay and the wait below saw -1 (it passed in Debug only because Debug lays slower)
        LatticeLayoutPreview.oldEngineBakeLatticed = -1
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        try assertTheStageOnTheSentShape(h, p, "sent")
        try leaveTheCellsPageIfUp(h)
        if h.frames.all["view-Lattice preview-on"] == nil { try h.tap("view-Lattice preview", "the lattice preview", settle: 1.5) }
        if h.frames.all["latticeSettingsPanel"] != nil { try h.tap("capsuleLattice", "the page's Save", settle: 1.5) }
        var end = Date().addingTimeInterval(120)
        while LatticeLayoutPreview.oldEngineBakeLatticed < 0, Date() < end { h.pump(0.5) }
        h.pump(2)
        print("STOPGAP inside \(LatticeLayoutPreview.oldEngineBakeInside) latticed voxels \(LatticeLayoutPreview.oldEngineBakeLatticed) bakes \(LatticeLayoutPreview.oldEngineBakes)")
        XCTAssertEqual(LatticeLayoutPreview.oldEngineBakeMesh, shape, "★ laid in the SENT SHAPE, not the part as imported")
        XCTAssertGreaterThan(LatticeLayoutPreview.oldEngineBakeLatticed, 0, "★ a lattice inside the shape (not empty)")
        // ★ #362 (12-12), the reviewer's condition 2: one picture with the 3D drawn (APP_BUILD_SHOT_DIR), the sent shape on
        // the Lattice STAGE with its lattice laid in, before any run
        try CarvePickHostedTests.shot3D(h, "9_sent_shape_on_the_lattice_stage_3d.png")
        XCTAssertGreaterThan(LatticeLayoutPreview.oldEngineBakeInside, 0,
                             "★ an inside to fill: the banner's 'No lattice to show' line is not shown (LatticePreviewBanner)")
        // a setting changes: laid again, still in the shape
        let before = LatticeLayoutPreview.oldEngineBakes
        LatticeLayoutPreview.oldEngineBakeMesh = 0
        LatticeLayoutPreview.oldEngineBakeLatticed = -1
        p.lattice.cellSizeMode = .fixed
        p.lattice.cellMM = p.lattice.cellMM + 2
        end = Date().addingTimeInterval(90)
        while LatticeLayoutPreview.oldEngineBakeLatticed < 0, Date() < end { h.pump(0.5) }
        h.pump(1)
        print("STOPGAP after cell change: latticed voxels \(LatticeLayoutPreview.oldEngineBakeLatticed) bakes \(LatticeLayoutPreview.oldEngineBakes - before)")
        XCTAssertGreaterThan(LatticeLayoutPreview.oldEngineBakes, before, "★ a setting change lays it again")
        XCTAssertEqual(LatticeLayoutPreview.oldEngineBakeMesh, shape, "★ again in the sent shape")
        XCTAssertGreaterThan(LatticeLayoutPreview.oldEngineBakeLatticed, 0, "★ and drawn (not held)")
    }

    /// ★ his 12-11 YES: on a sent shape the Lattice ⌃ has "Lattice the original part" — the stage goes back to the part as
    /// imported (its Lattice button runs the ordinary job again, not lattice_variant); nothing is deleted; and a later Send to
    /// Lattice works as today. Off a sent shape the ⌃'s row is today's (the run).
    func testLatticeTheOriginalPartPutsTheStageBackOnThePart() throws {
        final class Seen { var requests: [RunRequest] = [] }
        let seen = Seen()
        RunModel.hostedTestRunner = { req, _, _ in
            seen.requests.append(req)
            return OptimizeOutcome(variants: [], stoppedOnMargin: false, cancelled: false, acceptedCount: 0)
        }
        defer { RunModel.hostedTestRunner = nil }
        let (h, p) = try results(mac: false)
        try h.tap("resultsSendToLattice", "Send to Lattice", settle: 2)
        try assertTheStageOnTheSentShape(h, p, "sent")
        try leaveTheCellsPageIfUp(h)
        try h.tap("latticeSplitMore", "the Lattice ⌃", settle: 1)
        XCTAssertNil(h.frames.all["lattice-split-core"], "★ on a sent shape the ⌃ does not offer the part's run")
        try h.tap("lattice-split-original", "Lattice the original part", settle: 2)
        XCTAssertNil(p.sentShape, "★ the stage is back on the part")
        XCTAssertNotNil(h.frames.all["capsuleLattice"], "★ still the Lattice stage")
        XCTAssertNotNil(app.library.store.loadSentShape(id: p.id), "★ nothing deleted: the shape's kept files are still there")
        XCTAssertNil(app.library.store.snapshot(id: p.id)?.sentShape, "★ the version's file says so too")
        try h.tap("latticeSplitMore", "the Lattice ⌃ again", settle: 1)
        XCTAssertNil(h.frames.all["lattice-split-original"], "★ the row is shown only on a sent shape")
        XCTAssertNotNil(h.frames.all["lattice-split-core"], "★ today's row is back")
        try h.tap("latticeSplitMore", "close the ⌃", settle: 1)
        seen.requests = []
        try h.tap("latticeButton", "the stage's Lattice", settle: 2)
        h.pump(1)
        XCTAssertFalse(seen.requests.contains { $0.jobMode == "lattice_variant" || $0.onSentShape }, "★ the ordinary run, not the shape's")
        // a later send works as today
        try reachResultsAgain(h, p, via: { try h.pickFromMenu("capsuleMenu", "Topology", what: "back to Topology") })
        try h.tap("resultsSendToLattice", "Send to Lattice again", settle: 2)
        try assertTheStageOnTheSentShape(h, p, "a later send")
    }

    private func leaveTheCellsPageIfUp(_ h: AppBuildHost) throws {
        if h.frames.all["capsuleLattice"] != nil { try h.tap("capsuleLattice", "the page's Save: the capsule's Lattice", settle: 1.5) }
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

    /// ★ his 12-11 (PROOF 1): with no shape sent, the Lattice stage's two job documents — `lattice_part` (its old engine) and
    /// `lattice_file` (the print file's) — are byte for byte what e46f224d built (their SHA-256, captured at e46f224d on this
    /// same lookalike pad: his Top as one lattice group on Structural, a fixed stress).
    func testWithNoShapeSentTheStagesJobsAreTheBytesTheyWere() throws {
        let (h, p, app) = try ParityTopologyShots.pad(AppBuildHost.landscape13, test: self)
        p.lattice.clearLatticeType()
        p.lattice.chooseLatticeType(.structural)
        try h.pickFromMenu("capsuleMenu", "Structural", what: "the stage menu")
        h.pump(1)
        let f = try XCTUnwrap(p.selection.groups.first?.faces.first)
        _ = p.latticeStageTap(face: f, loop: [f])
        let g = try XCTUnwrap(p.latticeList.activeGroupID)
        p.lattice.groupRoles[g] = .include
        p.lattice.enabled = true
        p.latticeList.clearActive()
        h.pump(1)
        XCTAssertNil(p.sentShape, "premise: no shape sent")
        let part = try RemoteRun.buildJobJSON(try XCTUnwrap(app.makeLatticeRunRequest()))
        let field = LatticeDemandField(vonMises: [Float](repeating: 10, count: 8), nx: 2, ny: 2, nz: 2, origin: .zero, spacingMM: 1,
                                       provenance: .solidSim(date: Date(timeIntervalSince1970: 0), resolution: 2))
        guard case .success(let file) = LatticeFileJob.forPart(p, stress: LatticeLayoutPreview.Stress(key: 1, field: field, referenceMPa: 10),
                                                                strengthJob: nil) else { return XCTFail("the print file's job") }
        func sha(_ d: Data) -> String { SHA256.hash(data: d).map { String(format: "%02x", $0) }.joined() }
        // Keys sorted: the job writer's key order changes from one launch to the next (the same commit gave a new raw
        // hash on every launch), so the hash is taken of the same document with its keys sorted.
        func canon(_ d: Data) throws -> Data {
            try JSONSerialization.data(withJSONObject: try JSONSerialization.jsonObject(with: d), options: [.sortedKeys])
        }
        print("BYTES lattice_part \(sha(try canon(part))) \(part.count)")
        print("BYTES lattice_file \(sha(try canon(file.json))) \(file.json.count)")
        XCTAssertEqual(sha(try canon(part)), Self.partBytes, "★ lattice_part: e46f224d's bytes")
        XCTAssertEqual(sha(try canon(file.json)), Self.fileBytes, "★ lattice_file: e46f224d's bytes")
    }
    /// Captured 12-12 at e46f224d itself (this test's body, keys sorted), the same on three launches.
    static let partBytes = "81e3f668f459b6ba4536e13d0ae561c7de250945ddec04b56504caec6797d2f7"
    static let fileBytes = "10c6a77d36d94c626736a51f3ae81c8914f7de4052eda7c45193fdfd35fbd313"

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
        // ★ merge with step 21: a picked carve shape goes by the carve's own send; any other Topology result as before. The
        // button stays Topology's only (nil on any other stage).
        let start = try XCTUnwrap(ws.range(of: "onLattice: stage == .topology ? { (idx: Int) in"), "Topology's only")
        let end = try XCTUnwrap(ws.range(of: "} : nil,", range: start.upperBound..<ws.endIndex), "nil elsewhere")
        let wiring = ws[start.upperBound..<end.lowerBound]
        XCTAssertTrue(wiring.contains("sendTopologyResultToLattice(idx)"), String(wiring))
        XCTAssertTrue(wiring.contains("if let (cr, r) = carvePickShownOnResults { cr.sendToLattice(r) }"), String(wiring))
    }
}
#endif
