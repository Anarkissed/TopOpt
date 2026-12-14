// CarvePickHostedTests.swift — ★ Stage 7 step 21 (his 12-11: picking is on the RESULTS PAGE, the model LARGE, the planned
// bar, Generative Design's starts switched there). A done carve run: the run screen's Pick opens Topology's Results page
// (the run screen leaves); the model fills it above one dock; a pick shows the finished shape in the same viewer; Send to
// Lattice leaves for the splash with nothing drawn over it. Generative Design switches its starts on the same page.
// Pictures with APP_BUILD_SHOT_DIR (TEST_RUNNER_APP_BUILD_SHOT_DIR under xcodebuild). With CARVE_PATH_FRAMES /
// CARVE_GD_FRAMES (a run's frames.bin) and CARVE_FINISHED_STL (a finish's finished.stl) the pictures show a real part's
// run; without them, the small fixtures (nothing of a real part is in the repository).
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import ImageIO
import SwiftUI
import AppKit
import MetalKit
import TopOptDesign
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class CarvePickHostedTests: XCTestCase {
    override func setUp() async throws {
        let key = SendToLatticeHostedTests.key
        let saved = UserDefaults.standard.data(forKey: key)
        UserDefaults.standard.set(try JSONEncoder().encode(ComputeChoice.local), forKey: key)   // this device, no Mac
        addTeardownBlock { @MainActor in
            if let saved { UserDefaults.standard.set(saved, forKey: key) } else { UserDefaults.standard.removeObject(forKey: key) }
            AppPopups.shared.current = nil
            CarveRunCenter.shared.reset()
        }
    }

    /// The page with its model drawn under its chrome (an offscreen test window draws nothing in a 3D view): the TOP 3D
    /// view's own renderer offscreen at the page's pixel size, then the page's bitmap over it (ParityLatticeSetupShots's
    /// method; the top view, since the workspace's own viewer sits under the Results page).
    private func shot(_ h: AppBuildHost, _ name: String) throws { try Self.shot3D(h, name) }

    /// The same picture, for other hosted tests (step 22's sent shape on the Lattice stage, #362's 12-12 ask).
    static func shot3D(_ h: AppBuildHost, _ name: String) throws {
        guard let dir = ProcessInfo.processInfo.environment["APP_BUILD_SHOT_DIR"] else { return }
        h.pump(0.6)
        h.view.layoutSubtreeIfNeeded()
        let cached = try XCTUnwrap(h.view.bitmapImageRepForCachingDisplay(in: h.view.bounds))
        h.view.cacheDisplay(in: h.view.bounds, to: cached)
        let W = cached.pixelsWide, H = cached.pixelsHigh
        func rgba(_ w: Int, _ hh: Int) throws -> NSBitmapImageRep {
            try XCTUnwrap(NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: w, pixelsHigh: hh, bitsPerSample: 8,
                                           samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                           colorSpaceName: .deviceRGB, bytesPerRow: w * 4, bitsPerPixel: 32))
        }
        let chrome = try rgba(W, H)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: chrome)
        NSColor.clear.set()
        CGRect(x: 0, y: 0, width: W, height: H).fill()
        cached.draw(in: CGRect(x: 0, y: 0, width: W, height: H))
        NSGraphicsContext.restoreGraphicsState()
        let bg = DS.Color.background
        let clear = MTLClearColor(red: bg.r, green: bg.g, blue: bg.b, alpha: 1)
        let sx = CGFloat(W) / h.view.bounds.width, sy = CGFloat(H) / h.view.bounds.height
        var found: (f: CGRect, pw: Int, ph: Int, px: [UInt8])?
        for mtk in ParityLatticeSetupShots.mtkViews(h.view).reversed() {   // the top one that draws a part
            guard let mr = mtk.delegate as? MeshRenderer else { continue }
            let f = mtk.convert(mtk.bounds, to: h.view)
            let pw = Int((f.width * sx).rounded()), ph = Int((f.height * sy).rounded())
            if let px = mr.renderOffscreen(width: pw, height: ph, clear: clear) { found = (f, pw, ph, px); break }
        }
        guard let part = found else {   // no part on this page (a splash): the page as drawn
            try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
            try XCTUnwrap(cached.representation(using: .png, properties: [:]))
                .write(to: URL(fileURLWithPath: dir).appendingPathComponent(name))
            return
        }
        let x0 = Int((part.f.minX * sx).rounded()), yTop = Int(((h.view.bounds.height - part.f.maxY) * sy).rounded())
        let out = try rgba(W, H)
        let c = try XCTUnwrap(chrome.bitmapData), o = try XCTUnwrap(out.bitmapData)
        var counts: [UInt32: Int] = [:]
        for y in stride(from: max(0, yTop), to: min(H, yTop + part.ph), by: 7) {
            for x in stride(from: max(0, x0), to: min(W, x0 + part.pw), by: 7) {
                let i = (y * W + x) * 4
                counts[UInt32(c[i]) << 16 | UInt32(c[i + 1]) << 8 | UInt32(c[i + 2]), default: 0] += 1
            }
        }
        let key = counts.max { $0.value < $1.value }?.key ?? 0
        let backdrop = (Int(key >> 16 & 255), Int(key >> 8 & 255), Int(key & 255))
        let back = (Int(bg.r * 255), Int(bg.g * 255), Int(bg.b * 255))
        for y in 0..<H { for x in 0..<W {
            let i = (y * W + x) * 4
            var a = Int(c[i + 3])
            let px = x - x0, py = y - yTop
            var under = back
            if px >= 0, py >= 0, px < part.pw, py < part.ph {
                let s = (py * part.pw + px) * 4; under = (Int(part.px[s + 2]), Int(part.px[s + 1]), Int(part.px[s]))   // BGRA
                if abs(Int(c[i]) - backdrop.0) <= 3, abs(Int(c[i + 1]) - backdrop.1) <= 3,
                   abs(Int(c[i + 2]) - backdrop.2) <= 3 { a = 0 }
            }
            let cr = a == 0 ? 0 : Int(c[i]), cg = a == 0 ? 0 : Int(c[i + 1]), cb = a == 0 ? 0 : Int(c[i + 2])
            o[i] = UInt8(min(255, cr + under.0 * (255 - a) / 255))
            o[i + 1] = UInt8(min(255, cg + under.1 * (255 - a) / 255))
            o[i + 2] = UInt8(min(255, cb + under.2 * (255 - a) / 255))
            o[i + 3] = 255
        } }
        try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
        try XCTUnwrap(out.representation(using: .png, properties: [:]))
            .write(to: URL(fileURLWithPath: dir).appendingPathComponent(name))
    }

    nonisolated static func env(_ k: String) -> URL? {
        // a file that is not here (another agent's run, cleaned up) is no file: the stand-in's frames instead
        ProcessInfo.processInfo.environment[k].flatMap { $0.isEmpty ? nil : URL(fileURLWithPath: $0) }
            .flatMap { FileManager.default.fileExists(atPath: $0.path) ? $0 : nil }
    }

    /// This version's carve run, done (the stand-in bridge); its frames a real run's when the environment names them.
    private func doneRun(_ p: ProjectModel, store: CarveFrameStore, generative: Bool) throws -> CarveRun {
        CarveRunCenter.shared.reset()
        let path = try CarveJob.data(["mode": "carve_path", "resolution": 64, "material": "PLA",
                                      "loads": ["safety_margin": 1.5] as [String: Any],
                                      "carve": ["run": "run-standin", "role": "final",
                                                "process": generative ? "generative_design" : "topology_optimization"]
                                        as [String: Any]])
        let job = CarveRunJob(projectID: p.id, run: "run-standin", jobJSON: path, modelPath: Step18Fixtures.cubeSTL.path,
                              projectName: "Cube", process: generative ? .generativeDesign : .topologyOptimization,
                              exact: .pickedStepOnly, seeds: generative ? [0, 1, 2] : [0], resolution: 64)
        let cr = CarveRunCenter.shared.start(job, versionLabel: "v1", exact: .pickedStepOnly,
                                             runner: HostedFinishRunner(), store: store)
        Step18Fixtures.waitUntil(10) { cr.phase != .running }
        XCTAssertEqual(cr.phase, .done, "premise: the run is done")
        let fm = FileManager.default
        let s0 = CarveRunStart(run: "run-standin", seed: 0)
        if let real = Self.env(generative ? "CARVE_GD_FRAMES" : "CARVE_PATH_FRAMES") {
            try? fm.removeItem(at: store.framesURL(s0))
            try fm.copyItem(at: real, to: store.framesURL(s0))
        }
        if generative {   // its other starts (the mockup's: the same part's run cut at other points)
            for (seed, key) in [(1, "CARVE_GD_FRAMES_2"), (2, "CARVE_GD_FRAMES_3")] {
                let sk = CarveRunStart(run: "run-standin", seed: seed)
                try fm.createDirectory(at: store.framesURL(sk).deletingLastPathComponent(), withIntermediateDirectories: true)
                try? fm.removeItem(at: store.framesURL(sk))
                try fm.copyItem(at: Self.env(key) ?? store.framesURL(s0), to: store.framesURL(sk))
            }
        } else {   // the Final, part of the way along (a real run's when named; else the stand-in's, as GD's starts are)
            let careful = Self.env("CARVE_CAREFUL_FRAMES") ?? store.framesURL(s0)
            let f0 = CarveRunStart(run: "run-final", seed: 0)
            try fm.createDirectory(at: store.framesURL(f0).deletingLastPathComponent(), withIntermediateDirectories: true)
            try Step18Fixtures.runJSON("run-final")
                .write(to: store.framesURL(f0).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("run.json"))
            try? fm.removeItem(at: store.framesURL(f0))
            try fm.copyItem(at: careful, to: store.framesURL(f0))
            cr.noteFinal("run-final")
        }
        cr.reload(runsChanged: true)
        return cr
    }

    private func project() throws -> (FlexibleHisProject.Restored, ProjectModel, CarveFrameStore) {
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: true)
        let p = r.project
        p.lattice.flexible = nil
        p.lattice.clearLatticeType()   // no type yet: a send's splash asks, on this same version
        if let c = p.selection.groups.first(where: { $0.name == "Group C" }) { p.force.makeAnchor(c.id) }
        return (r, p, CarveFrameStore(projectID: p.id, store: r.app.library.store))
    }

    func testPickingIsOnTheResultsPageTheModelLargeThenTheShapesResults() throws {
        let (r, p, store) = try project()
        let cr = try doneRun(p, store: store, generative: false)
        let frames = try XCTUnwrap(cr.bar?.path.frames, "premise: the path's frames")
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: AppBuildHost.moreSpace, test: self)
        h.pump(3)
        cr.selected = frames.first { cr.bar?.path.canPick($0) == true }?.index   // a frame that can be picked
        h.pump(1)
        // the run screen's Pick opens Results (picking is there)
        try h.tap("carveTimelinePick", "the run screen's Pick")
        h.pump(2)
        let page = try h.onScreen("carveResultsScreen", "★ Topology's Results page, the carve run's")
        XCTAssertNil(h.frames.all["carveRunScreen"], "★ the run's screen leaves for Results")
        XCTAssertGreaterThan(page.width * page.height, 0.9 * AppBuildHost.moreSpace.width * AppBuildHost.moreSpace.height,
                             "★ the page fills the view")
        let dock = try h.onScreen("carveResultsBar", "★ the planned bar, in the dock")
        XCTAssertGreaterThan(dock.minY, AppBuildHost.moreSpace.height * 0.6, "★ the dock is over the bottom only")
        _ = try h.probe("carveResults-play", "★ Play, large, bottom left", minHit: 64)
        _ = try h.probe("carveResults-back", "★ ◀, large", minHit: 64)
        cr.selected = frames.first?.index
        h.pump(2)
        try shot(h, "1_path_the_start.png")
        cr.selected = frames[min(frames.count - 1, 5)].index   // inside the Final's reach so far
        h.pump(3)
        try shot(h, "2_path_the_final_catching_up.png")
        // ★ his 12-11 note: once picked, the shape is finished, then goes to the regular Results page, with all its details
        // (the finish is held open until the card and its chip are looked at, however long the pictures take)
        let finisher = try XCTUnwrap(cr.runner as? HostedFinishRunner, "premise: the stand-in runner")
        finisher.hold()
        try h.tap("carveResultsPick", "★ Pick this shape")
        h.pump(1.5)
        // ★ his 12-11 words: "Finishing carve" with its carving icon, the picked shape behind it; no panel
        _ = try h.onScreen("carveFinishingLine", "★ Finishing carve")
        XCTAssertNil(h.frames.all["carveResultsBar"], "★ the path's dock leaves while it finishes")
        let bgButton = try h.probe("carveFinishingBackground", "★ Run in background", minHit: 44)
        let cancelButton = try h.probe("carveFinishingCancel", "★ Cancel", minHit: 44)
        XCTAssertLessThan(cancelButton.midX, bgButton.midX, "★ his 12-13: Cancel on the left, Run in background on the right")
        try shot(h, "3a_finishing_carve.png")
        // ★ his 12-11 words: Run in background minimises it to the top (the optimize run's chip); a tap brings it back
        try h.tap("carveFinishingBackground", "★ Run in background", settle: 1)
        let chip = try h.probe("carveFinishingChip", "★ the chip at the top", minHit: 44)
        XCTAssertLessThan(chip.midY, AppBuildHost.moreSpace.height * 0.15, "★ at the top of the screen")
        _ = try h.onScreen("carveResultsBar", "★ the path again while it finishes")
        try shot(h, "3b_finishing_in_the_background.png")
        try h.tap("carveFinishingChip", "★ the chip brings the card back", settle: 1)
        XCTAssertNil(h.frames.all["carveResultsBar"], "★ the card is back, the path's dock gone")
        _ = try h.onScreen("carveFinishingLine", "★ Finishing carve again")
        finisher.release()
        Step18Fixtures.waitUntil(40) { h.pump(1); return h.frames.all["carveResultsScreen"] == nil }
        XCTAssertNil(h.frames.all["carveResultsScreen"], "★ the finished shape leaves the path for the regular Results page")
        _ = try h.onScreen("resultsDetailsButton", "★ the regular Results page, its Details")
        _ = try h.onScreen("resultsSendToLattice", "★ Send to Lattice")
        XCTAssertNil(h.frames.all["resultsSendToLatticeGrey"], "★ his rule: the shape is picked, so Send to Lattice is live")
        // ★ the reviewer's ruling (12-11): the finish check's margin X (carve.json, 10.27 here) → Results shows X, exactly
        let shownVariant = try XCTUnwrap(p.run.outcome?.variants.first, "the picked shape's result")
        XCTAssertEqual(shownVariant.marginEffective, HostedFinishRunner.checkMargin, "★ the check's margin, unchanged")
        XCTAssertEqual(ShownMargin.of(shownVariant, infillPercent: p.printParams.infillPercent), HostedFinishRunner.checkMargin,
                       "★ Results shows EXACTLY the finish check's margin (no tolerance)")
        h.pump(4)
        try shot(h, "3_picked_shape_on_the_results_page.png")
        if h.frames.all["resultsDetailsButton"] != nil {
            try h.tap("resultsDetailsButton", "Details")
            h.pump(2)
            try shot(h, "4_picked_shape_its_details.png")
        }
        // ★ his 12-11 words ("Place it in the '^' menu"): the way back to the path
        if h.frames.all["resultsDetailsClose"] != nil { try h.tap("resultsDetailsClose", "Close Details", settle: 1) }
        try h.tap("resultsSplitMore", "★ Results' ⌃", settle: 1.2)
        _ = try h.onScreen("results-split-carve-path", "★ Re-select carved shape, in the ⌃ menu")
        try shot(h, "8_back_to_the_path_in_the_menu.png")
        try h.tap("results-split-carve-path", "Re-select carved shape", settle: 1)
        h.pump(2)
        _ = try h.onScreen("carveResultsScreen", "★ the path again")
        _ = try h.onScreen("carveResultsBar", "★ its timeline bar, ready to pick again")

        // ★ #362's review B1: a SECOND pick shows its own shape and numbers on Results (the first's result is replaced)
        let firstTriangles = shownVariant.meshTriangleCount
        // the last passing shape whose final shape is in (Live: a real run's final path may not have reached the path's
        // end yet, and picking past it rightly says "still on its way" instead of finishing)
        cr.selected = frames.last { cr.bar?.path.canPick($0) == true && cr.bar?.hasFinal(selected: $0.index) == true }?.index
        XCTAssertNotNil(cr.selected, "premise: a second shape to pick")
        h.pump(1)
        try h.tap("carveResultsPick", "★ Pick another shape", settle: 1)
        Step18Fixtures.waitUntil(40) { h.pump(1); return h.frames.all["carveResultsScreen"] == nil }
        _ = try h.onScreen("resultsDetailsButton", "★ the regular Results page again")
        let second = try XCTUnwrap(p.run.outcome?.variants.first, "the second pick's result")
        XCTAssertEqual(p.run.outcome?.variants.count, 1, "★ one result: the picked shape")
        XCTAssertEqual(second.marginEffective, HostedFinishRunner.secondMargin, "★ B1: the second pick's margin, not the first's")
        XCTAssertEqual(ShownMargin.of(second, infillPercent: p.printParams.infillPercent), HostedFinishRunner.secondMargin)
        XCTAssertNotEqual(second.meshTriangleCount, firstTriangles, "★ B1: the second pick's shape, not the first's")
    }

    /// ★ #362's review B2: a pick that ends (here: its shape does not pass) while Results is away leaves no "Finishing
    /// carve" card or chip behind: back on Results, the carve's dock is there, ready to pick again.
    func testAPickThatEndsWhileResultsIsAwayLeavesNoCard() throws {
        let (r, p, store) = try project()
        let cr = try doneRun(p, store: store, generative: false)
        let runner = try XCTUnwrap(cr.runner as? HostedFinishRunner)
        runner.failNext = true
        runner.seconds = 3
        let frames = try XCTUnwrap(cr.bar?.path.frames, "premise: the path's frames")
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: AppBuildHost.moreSpace, test: self)
        h.pump(3)
        cr.selected = frames.first { cr.bar?.path.canPick($0) == true }?.index
        h.pump(1)
        try h.tap("carveTimelinePick", "the run screen's Pick")
        h.pump(2)
        try h.tap("carveResultsPick", "Pick this shape", settle: 1)
        try h.tap("carveFinishingBackground", "Run in background", settle: 1)
        try h.tap("capsuleSetup", "Setup", settle: 1)
        XCTAssertNil(h.frames.all["carveResultsScreen"], "premise: Results is away")
        Step18Fixtures.waitUntil(20) {
            h.pump(0.5)
            if case .failed = cr.pick?.phase { return true }
            return false
        }
        guard case .failed = cr.pick?.phase else { return XCTFail("premise: the pick ended (does not pass) while away") }
        AppPopups.shared.current = nil
        try h.tap("capsuleResults", "back to Results", settle: 1.5)
        _ = try h.onScreen("carveResultsScreen", "the carve's Results page")
        h.pump(1)
        XCTAssertNil(h.frames.all["carveFinishingLine"], "★ B2: no Finishing carve card")
        XCTAssertNil(h.frames.all["carveFinishingChip"], "★ B2: no chip")
        XCTAssertNil(cr.pick, "★ B2: the pick is closed")
        _ = try h.onScreen("carveResultsBar", "★ the carve's dock, ready to pick again")
        XCTAssertFalse(store.runs().contains { store.job(run: $0)?["mode"] as? String == "carve_finish" },
                       "★ N10: the finish that did not pass left no run folder")
    }

    /// ★ his 12-11 ask ("Can you provide a gif or video of the animation?"): the "Finishing carve" pop-up's scene, one 7 s
    /// cycle at 15 frames a second, drawn by the app's own `CarvingProgressScene.draw`, written as a looping GIF beside the
    /// pictures. Skipped when no picture folder is given.
    func testWriteTheCarvingSceneAsAGIF() throws {
        guard let dir = ProcessInfo.processInfo.environment["APP_BUILD_SHOT_DIR"], !dir.isEmpty else {
            throw XCTSkip("no picture folder")
        }
        let fps = 15.0, n = Int(CarvingProgressScene.cycle * fps)
        let url = URL(fileURLWithPath: dir).appendingPathComponent("finishing_carve.gif")
        let gif = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, "com.compuserve.gif" as CFString, n, nil))
        CGImageDestinationSetProperties(gif, [kCGImagePropertyGIFDictionary: [kCGImagePropertyGIFLoopCount: 0]] as CFDictionary)
        let frameProps = [kCGImagePropertyGIFDictionary: [kCGImagePropertyGIFDelayTime: 1 / fps]] as CFDictionary
        for i in 0..<n {
            let t = Double(i) / fps
            let card = VStack(spacing: 0) {   // the pop-up's own layout (CarveFinishingWatch)
                Canvas { g, size in CarvingProgressScene.draw(g, size, t: t) }.frame(width: 520, height: 187)
                Text(CarveResultsWords.finishingCarve).dsStyle(DS.TypeScale.headline).foregroundStyle(DS.Color.textPrimary.color)
                    .padding(.top, 10)
                Text(LatticeMacMakeCopy.clock(t)).dsStyle(DS.TypeScale.body).monospacedDigit()
                    .foregroundStyle(DS.Color.textSecondary.color).padding(.top, 4)
                HStack(spacing: DS.Space.m) {
                    PillButton(LatticeMacMakeCopy.background, style: .secondary) {}.fixedSize()
                    PillButton(LatticeMacMakeCopy.cancel, style: .secondary) {}.fixedSize()
                }
                .padding(.top, DS.Space.m)
            }
            .padding(.horizontal, DS.Space.xl2).padding(.vertical, DS.Space.xl)
            .frame(width: CarveFinishingWatch.width, height: CarveFinishingWatch.height)
            .background(RoundedRectangle(cornerRadius: DS.Radius.panel, style: .continuous).fill(DS.Surface.menu.color))
            .padding(24)
            .background(DS.Color.background.color)
            .environment(\.colorScheme, .dark)
            let r = ImageRenderer(content: card)
            r.scale = 1
            let img = try XCTUnwrap(r.cgImage, "frame \(i)")
            CGImageDestinationAddImage(gif, img, frameProps)
        }
        XCTAssertTrue(CGImageDestinationFinalize(gif), "the GIF is written")
    }

    /// ★ his 12-11 words (Organic in the background "should minimize to the top of the screen ... if you tap it, it comes
    /// back"; 362's ask): while Organic's making runs in the background, its chip is at the top; a tap brings its card back.
    func testOrganicInTheBackgroundShowsTheTopChipAndATapBringsItsCardBack() throws {
        let (_, p, _) = try project()
        let mac = LatticeMacMake.shared
        mac.begin(project: p.id, path: nil, run: p.run, cancel: {})
        defer { mac.ended() }
        let h = AppBuildHost(LatticeMacMakeModal(), size: AppBuildHost.moreSpace, test: self)
        h.pump(1)
        _ = try h.onScreen("macMakeModal", "premise: the card while it makes")
        try h.tap("macMakeBackground", "Run in background", settle: 1)
        XCTAssertNil(h.frames.all["macMakeModal"], "★ the card is gone")
        let chip = try h.probe("macMakeChip", "★ the chip", minHit: 44)
        XCTAssertLessThan(chip.midY, AppBuildHost.moreSpace.height * 0.15, "★ at the top of the screen")
        XCTAssertEqual(chip.midX, AppBuildHost.moreSpace.width / 2, accuracy: 2, "★ centred, as the optimize run's")
        try h.tap("macMakeChip", "★ the chip brings the card back", settle: 1)
        _ = try h.onScreen("macMakeModal", "★ the card again")
        XCTAssertNil(h.frames.all["macMakeChip"], "★ the chip gone with the card up")
    }

    func testGenerativeDesignSwitchesItsStartsOnResults() throws {
        let (r, p, store) = try project()
        let cr = try doneRun(p, store: store, generative: true)
        XCTAssertEqual(cr.starts.count, 3, "premise: three starts")
        func openResults(_ h: AppBuildHost) throws {
            h.pump(3)
            cr.selected = cr.bar.flatMap { b in b.path.frames.first { b.path.canPick($0) } }?.index   // a pickable frame
            h.pump(1)
            try h.tap("carveTimelinePick", "the run screen's Pick")
            h.pump(2)
            _ = try h.onScreen("carveResultsScreen", "★ Topology's Results page")
        }
        // the same screen size as every other picture of this page (the 13" with More Space)
        do {
            let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: AppBuildHost.moreSpace, test: self)
            try openResults(h)
            let list = try h.onScreen("resultsVersion-start1", "★ the versions on the left: start 1")
            let tabs = try h.onScreen("capsuleResults", "★ the tab row's Results")
            XCTAssertGreaterThan(list.minY, tabs.maxY, "★ the list starts below the tab row")
            cr.selected = cr.bar?.path.frames.last?.index
            h.pump(3)
            try shot(h, "5_gd_versions_on_the_left.png")
            try h.tap("resultsVersion-start2", "start 2")
            h.pump(3)
            XCTAssertEqual(cr.bar?.path.start.seed, 1, "★ the page shows start 2's path")
            try shot(h, "6_gd_start_2.png")
            try h.tap("resultsVersion-start1", "start 1")
            h.pump(2)
            // ★ #362's review B3: while a pick finishes (in the background), Try another start never stops it unseen
            cr.selected = cr.bar.flatMap { b in b.path.frames.first { b.path.canPick($0) } }?.index
            h.pump(1)
            try h.tap("carveResultsPick", "Pick this shape", settle: 1)
            try h.tap("carveFinishingBackground", "Run in background", settle: 1)
            let pick = try XCTUnwrap(cr.pick, "premise: a pick finishing")
            _ = try h.onScreen("carveResultsTryAnotherStart", "Try another start, shown")
            try h.tap("carveResultsTryAnotherStart", "★ Try another start while it finishes (grey)", settle: 1)
            cr.tryAnotherStart()   // and its code, whatever calls it
            h.pump(0.5)
            XCTAssertTrue(CarveRunCenter.shared.run(for: p.id) === cr, "★ B3: no new start replaced the run")
            XCTAssertTrue(cr.pick === pick, "★ B3: the pick still finishes")
            _ = try h.onScreen("carveFinishingChip", "★ B3: its chip still at the top")
            AppPopups.shared.current = nil
            try h.tap("carveFinishingChip", "the card", settle: 1)
            try h.tap("carveFinishingCancel", "Cancel", settle: 1.5)
            XCTAssertNil(cr.pick, "the pick stopped by Cancel")
        }
        // ★ his rule: the same screen on an 11", the same page scaled down evenly (compare with picture 5)
        let h11 = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: AppBuildHost.landscape11, test: self)
        try openResults(h11)
        _ = try h11.probe("carveResults-play", "★ Play, scaled with the 11\" screen, still easy to touch", minHit: 44)
        cr.selected = cr.bar?.path.frames.last?.index
        h11.pump(3)
        try shot(h11, "7_same_as_5_on_an_11inch.png")
    }

    /// ★ His 12-12 decided (a), "show the start shape with its real numbers": a carve whose first step failed. Behind
    /// "Your part needs strengthening", the run panel shows the start (its picture and the bar on frame 0), with the
    /// engine's own check of the start (carve.json's start_margin and start_printed_grams), not the failed step's end.
    func testAFirstStepFailShowsTheStartBehindThePopUp() throws {
        let (r, p, store) = try project()
        let cr = try doneRun(p, store: store, generative: false)
        let s0 = CarveRunStart(run: "run-standin", seed: 0)
        let f0 = try XCTUnwrap(cr.bar?.path.frames.first, "premise: the path's frames")
        var doc = (try? Data(contentsOf: store.carveJSONURL(s0)))
            .flatMap { (try? JSONSerialization.jsonObject(with: $0)) as? [String: Any] } ?? [:]
        doc["start_margin"] = 1.2
        doc["pass_mark"] = 1.5
        doc["start_printed_grams"] = ((f0.grams ?? 40) + 4).rounded()   // a checked number, not frame 0's estimate
        doc["path_end"] = ["rung": 0, "why": "fails"] as [String: Any]
        try JSONSerialization.data(withJSONObject: doc).write(to: store.carveJSONURL(s0))
        let h = AppBuildHost(Step18Fixtures.Stage(content: WorkspacePlaceholder(model: r.app, project: p)),
                             size: AppBuildHost.moreSpace, test: self)
        h.pump(3)
        cr.selected = cr.bar?.path.frames.last?.index   // following the run, as it ends
        AppPopups.shared.current = nil
        cr.finish(CarveRunEnd(state: .done))
        h.pump(2)
        XCTAssertEqual(AppPopups.shared.current?.title, "Your part needs strengthening", "premise: the pop-up")
        let shown = try XCTUnwrap(cr.bar?.shown(selected: cr.selected, final: cr.showFinal)?.frame)
        XCTAssertEqual(shown.index, f0.index, "★ behind it: the start")
        XCTAssertEqual(shown.margin, 1.2, "★ the pop-up's number")
        XCTAssertTrue(shown.marginChecked)
        XCTAssertEqual(shown.grams, doc["start_printed_grams"] as? Double)
        _ = try h.onScreen("carveRunFrame", "the run panel's picture")
        try shot(h, "8_first_step_fails_the_start_behind_the_popup.png")
    }

    /// ★ The reviewer's R30 final-gate condition (#362, 12-13): a REAL carve's pick — his part's frames (CARVE_PATH_FRAMES,
    /// CARVE_CAREFUL_FRAMES) and its finished shape (CARVE_FINISHED_STL) — sent to the Lattice stage, with the lattice laid in
    /// that shape, pictured as the app draws it (11", dark). Skipped without a real part's files and a picture folder.
    func testARealCarvesPickSentToTheLatticeStagePictured() throws {
        guard ProcessInfo.processInfo.environment["APP_BUILD_SHOT_DIR"] != nil, Self.env("CARVE_PATH_FRAMES") != nil,
              Self.env("CARVE_FINISHED_STL") != nil else { throw XCTSkip("a real part's frames, and pictures, only") }
        let (r, p, store) = try project()
        p.name = "Motor mount"   // the real part's frames, so the picture's title says so (not the fixture's pad)
        p.lattice.chooseLatticeType(.structural)   // a lattice chosen before: the send opens it, no splash
        // Lattice faces marked (the fixture's "Top"): the band is built on the carve's shape (~1.7 M triangles) — seconds since
        // R30's LatticeTriangleTree (it was 28 s on the Mac, Release)
        XCTAssertFalse(p.lattice.wholePart, "premise: Start from Solid + Lattice faces")
        let cr = try doneRun(p, store: store, generative: false)
        let frames = try XCTUnwrap(cr.bar?.path.frames, "premise: the path's frames")
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: AppBuildHost.landscape11, test: self)
        h.pump(3)
        func waitFor(_ key: String, _ seconds: Double) -> CGRect? {
            let end = Date().addingTimeInterval(seconds)
            while h.frames.all[key] == nil, Date() < end { h.pump(0.25) }
            return h.frames.all[key]
        }
        cr.selected = frames.first { cr.bar?.path.canPick($0) == true }?.index
        h.pump(1)
        try h.tap("carveTimelinePick", "the run screen's Pick")
        h.pump(2)
        _ = try h.onScreen("carveResultsScreen", "the carve's Results page")
        // a step of the real path: the last passing step end whose final shape is in
        let ready = frames.filter { cr.bar?.path.canPick($0) == true && cr.bar?.hasFinal(selected: $0.index) == true }
        let pick = try XCTUnwrap(ready.last(where: \.isStepEnd) ?? ready.last, "premise: a passing step whose final is in")
        cr.selected = pick.index
        h.pump(3)
        try Self.shot3D(h, "10a_real_carve_the_picked_step.png")
        try h.tap("carveResultsPick", "★ Pick this shape", settle: 1)
        Step18Fixtures.waitUntil(90) { h.pump(1); return h.frames.all["carveResultsScreen"] == nil }
        XCTAssertNil(h.frames.all["carveResultsScreen"], "★ finished: the regular Results page")
        let partHash = p.viewerMesh?.signature.contentHash
        let send = try h.probe("resultsSendToLattice", "★ Send to Lattice, live on the picked shape")
        XCTAssertNil(h.frames.all["resultsSendToLatticeGrey"], "★ the shape is picked: live")
        let sent = Date()
        LatticeLayoutPreview.oldEngineBakeLatticed = -1   // before the send: a lay that lands during the taps below still counts
        h.click(CGPoint(x: send.midX, y: send.midY), settle: 2)
        XCTAssertNil(AppPopups.shared.current, "★ nothing blocks it: \(AppPopups.shared.current?.title ?? "") "
                     + "\(AppPopups.shared.current?.text ?? "")")
        XCTAssertNotNil(waitFor("capsuleLattice", 15), "★ the Lattice stage opens")
        XCTAssertNotNil(p.sentShape, "★ the carve's shape is kept on the version")
        if h.frames.all["latticeSettingsPanel"] != nil { try h.tap("capsuleLattice", "the page's Save", settle: 1.5) }
        if h.frames.all["view-Lattice preview-on"] == nil { try h.tap("view-Lattice preview", "the lattice preview", settle: 1.5) }
        if h.frames.all["latticeSettingsPanel"] != nil { try h.tap("capsuleLattice", "the page's Save", settle: 1.5) }
        let began = Date()   // the last bake starts with the preview's own Save
        // a real carve's shape is large (his mount's: ~1.7 M triangles): a long wait, so a slow lay shows as a time, not a hang
        func laid(_ what: String, since: Date) -> Double {
            let end = Date().addingTimeInterval(600)
            var said = Date()
            while LatticeLayoutPreview.oldEngineBakeLatticed < 0, Date() < end {
                h.pump(0.5)
                if Date().timeIntervalSince(said) > 60 {
                    said = Date()
                    print("REAL CARVE LAYING (\(what)): \(Int(said.timeIntervalSince(since))) s, bakes \(LatticeLayoutPreview.oldEngineBakes)")
                }
            }
            let secs = Date().timeIntervalSince(since)
            h.pump(3)
            return secs
        }
        // 1 — Lattice faces marked (the band is built on the whole carve): the fixture's "Top" is the pad's face, not the
        // mount's, so the app says there is nothing to lattice there — the time is the band's on ~1.7 M triangles
        let facesBake = laid("Lattice faces", since: began)
        print(String(format: "REAL CARVE TIMING, Lattice faces marked: Send to Lattice -> the strut preview %.1f s (the test's "
                     + "own taps and waits included), the last bake %.1f s; latticed %ld; memory peak %.0f MB",
                     Date().timeIntervalSince(sent) - 3, facesBake, LatticeLayoutPreview.oldEngineBakeLatticed,
                     LatticeLargeShapePreviewTests.footprintMB().peak))
        XCTAssertGreaterThanOrEqual(LatticeLayoutPreview.oldEngineBakeLatticed, 0, "★ the strut preview came, Lattice faces marked")
        let partHash1 = try XCTUnwrap(partHash, "premise: the part's mesh, so 'not the part' means something")
        XCTAssertNotEqual(LatticeLayoutPreview.oldEngineBakeMesh, partHash1, "★ laid in the carve's shape, not the part")
        try Self.shot3D(h, "10c_real_carve_lattice_faces_marked_3d.png")
        // 2 — Start from − (the whole shape): a carve's members are thin, so Structural (5 cells across a wall) leaves them all
        // solid and says so — that picture too, then the app's own offer, "Switch to Aesthetic" (2 cells across)
        LatticeLayoutPreview.oldEngineBakeLatticed = -1
        let whole = Date()
        p.lattice.wholePart = true
        let wholeBake = laid("whole shape", since: whole)
        print(String(format: "REAL CARVE TIMING, whole shape: %.1f s; latticed %ld", wholeBake, LatticeLayoutPreview.oldEngineBakeLatticed))
        XCTAssertGreaterThan(LatticeLayoutPreview.oldEngineBakeLatticed, 0, "★ a lattice laid inside the carve's shape")
        if let sw = h.frames.all["lattice-thin-walls-switch"] {
            try Self.shot3D(h, "10b_real_carve_structural_says_its_walls_are_thin_3d.png")
            LatticeLayoutPreview.oldEngineBakeLatticed = -1
            let again = Date()
            h.click(CGPoint(x: sw.midX, y: sw.midY), settle: 2)
            let aestheticBake = laid("Aesthetic", since: again)
            print(String(format: "REAL CARVE TIMING, Aesthetic: %.1f s; latticed %ld; memory peak %.0f MB; prompt %@", aestheticBake,
                         LatticeLayoutPreview.oldEngineBakeLatticed, LatticeLargeShapePreviewTests.footprintMB().peak,
                         h.frames.all["lattice-thin-walls-switch"] != nil ? "up" : "gone"))
            XCTAssertEqual(p.lattice.stageMode, .aesthetic, "★ the app's own offer took")
            XCTAssertGreaterThan(LatticeLayoutPreview.oldEngineBakeLatticed, 0, "★ laid again, Aesthetic")
            XCTAssertNil(h.frames.all["lattice-thin-walls-switch"], "★ nothing covers the shape")
        }
        print("REAL CARVE ON LATTICE: frame \(pick.index) step \(pick.step) inside \(LatticeLayoutPreview.oldEngineBakeInside) "
              + "latticed \(LatticeLayoutPreview.oldEngineBakeLatticed), bakes \(LatticeLayoutPreview.oldEngineBakes)")
        try Self.shot3D(h, "10_real_carve_pick_on_the_lattice_stage_3d.png")
    }

    /// ★ His 12-13 ("agreed"): every centred pop-up lays out its buttons by their count, in the shared pop-up code: two side by
    /// side (the dismiss on the left, the action on the right), three or more stacked (the first on top, the dismiss last).
    func testTwoButtonsSideBySideThreeOrMoreStacked() throws {
        XCTAssertTrue(PopupButtons.sideBySide(1))
        XCTAssertTrue(PopupButtons.sideBySide(2))
        XCTAssertFalse(PopupButtons.sideBySide(3))
        XCTAssertEqual(AppInfoCard.slotHeight(2), 44, "★ the info card's two: one row")
        XCTAssertEqual(AppInfoCard.slotHeight(3), 3 * 44 + 2 * AppInfoCard.slotSpacing, "three: a stack")
        let (r, p, _) = try project()
        let h = AppBuildHost(Step18Fixtures.Stage(content: WorkspacePlaceholder(model: r.app, project: p)),
                             size: AppBuildHost.landscape11, test: self)
        h.pump(3)
        defer { AppPopups.shared.current = nil }
        func raise(_ up: () -> Void) {
            AppPopups.shared.current = nil
            h.pump(0.3)
            up()
            h.pump(1)
        }
        // the carve's "Your part needs strengthening" (a choice pop-up with two): side by side
        raise { CarveTooWeak(holds: 1.2, needs: 1.5).popUp(allowGrowth: {}) }
        let grow = try h.probe("appPopupChoice1", "★ Allow growth here")
        let close = try h.probe("appPopupDismiss", "★ Close")
        XCTAssertEqual(grow.midY, close.midY, accuracy: 1, "★ one row")
        XCTAssertLessThan(close.midX, grow.midX, "★ Close on the left, Allow growth here on the right")
        // three: stacked, the first on top, the dismiss last
        raise {
            AppPopups.shared.choose(LatticeMacMakeCopy.noMacTitle, LatticeMacMakeCopy.noMacText,
                                    first: (LatticeMacMakeCopy.tryAgain, {}), second: (LatticeMacMakeCopy.onIPad, {}),
                                    dismiss: LatticeMacMakeCopy.cancel)
        }
        let one = try h.probe("appPopupChoice1", "★ Try again")
        let two = try h.probe("appPopupChoice2", "★ Make it on the iPad")
        let cancel = try h.probe("appPopupDismiss", "★ Cancel")
        XCTAssertLessThan(one.midY, two.midY, "★ the first on top")
        XCTAssertLessThan(two.midY, cancel.midY, "★ the dismiss last")
        XCTAssertEqual(one.midX, cancel.midX, accuracy: 1, "★ one column")
        // the info card's two ("v2 saved"): side by side
        raise {
            AppPopups.shared.choose(VersionDescriptionCopy.savedTitle("v2"), VersionDescriptionCopy.savedText,
                                    first: (VersionDescriptionCopy.edit, {}), second: (VersionDescriptionCopy.notNow, {}),
                                    dismiss: nil)
            AppPopups.shared.current?.info = true
        }
        let edit = try h.probe("appPopupAction", "★ Edit description")
        let notNow = try h.probe("appPopupAction2", "★ Not now")
        XCTAssertEqual(edit.midY, notNow.midY, accuracy: 1, "★ one row")
        XCTAssertLessThan(notNow.midX, edit.midX, "★ Not now on the left, Edit description on the right")
        // ★ his 12-13 ("such massive text"): the heavier-shape note is the card's text, at the text's size, with no title
        raise { AppPopups.shared.help("", CarvePickWords.heavierInstead) }
        _ = try h.onScreen("appPopupText", "★ the note's sentence, drawn as the card's text")
        raise {
            AppPopups.shared.choose(VersionDescriptionCopy.savedTitle("v2"), VersionDescriptionCopy.savedText,
                                    first: (VersionDescriptionCopy.edit, {}), second: (VersionDescriptionCopy.notNow, {}),
                                    dismiss: nil)
            AppPopups.shared.current?.info = true
        }
        let card = try h.onScreen("appPopup", "the info card")
        XCTAssertTrue(card.insetBy(dx: -0.5, dy: -0.5).contains(edit) && card.insetBy(dx: -0.5, dy: -0.5).contains(notNow),
                      "★ both inside the card")
    }

    /// ★ His 12-12 question (through #362): "Why are the buttons stacked? They should be side-to-side, right? ... show me the
    /// images of all the stacked pop-ups". Every centred pop-up with two or more buttons, as the app draws it today (11",
    /// dark), with its own words; nothing about the layout changes (he decides after seeing them). Pictures only
    /// (APP_BUILD_SHOT_DIR).
    func testEveryPopUpWithTwoOrMoreButtonsPictured() throws {
        guard ProcessInfo.processInfo.environment["APP_BUILD_SHOT_DIR"] != nil else { throw XCTSkip("pictures only") }
        let (r, p, _) = try project()
        let h = AppBuildHost(Step18Fixtures.Stage(content: WorkspacePlaceholder(model: r.app, project: p)),
                             size: AppBuildHost.landscape11, test: self)
        h.pump(3)
        func pic(_ name: String, _ raise: () -> Void) throws {
            AppPopups.shared.current = nil
            h.pump(0.3)
            raise()
            h.pump(1)
            XCTAssertNotNil(AppPopups.shared.current, "premise: \(name) is up")
            try Self.shot3D(h, name)
        }
        // the app's centred pop-up (AppPopups): ★ his 12-13: two buttons side by side, three or more stacked
        try pic("carve_your_part_needs_strengthening.png") { CarveTooWeak(holds: 1.2, needs: 1.5).popUp(allowGrowth: {}) }
        try pic("organic_load_on_bare_vines.png") { OrganicBareVines.offer(skin: {}, solid: {}) }
        try pic("organic_load_on_bare_vines_thin_wall.png") { OrganicBareVines.offer(skin: {}, solid: nil) }
        try pic("print_resolution_open_your_mac.png") {
            AppPopups.shared.choose(PrintResolutionCopy.noMacTitle, PrintResolutionCopy.noMacText,
                                    first: (PrintResolutionCopy.tryAgain, {}), second: (PrintResolutionCopy.onIPad, {}),
                                    dismiss: PrintResolutionCopy.cancel)
        }
        try pic("lattice_mac_not_answering.png") {
            AppPopups.shared.choose(LatticeMacMakeCopy.noMacTitle, LatticeMacMakeCopy.noMacText,
                                    first: (LatticeMacMakeCopy.tryAgain, {}), second: (LatticeMacMakeCopy.onIPad, {}),
                                    dismiss: LatticeMacMakeCopy.cancel)
        }
        try pic("lattice_print_file_failed_try_again.png") {
            AppPopups.shared.show(LatticeMacMakeCopy.failedTitle, LatticeMacMakeCopy.failedText(nil, onMac: true),
                                  action: (LatticeMacMakeCopy.tryAgain, {}))
        }
        try pic("version_saved.png") {
            AppPopups.shared.choose(VersionDescriptionCopy.savedTitle("v2"), VersionDescriptionCopy.savedText,
                                    first: (VersionDescriptionCopy.edit, {}), second: (VersionDescriptionCopy.notNow, {}),
                                    dismiss: nil)
            AppPopups.shared.current?.info = true
        }
        // ★ #362's round 13: his heavier-shape sentence, a note on the info card (title only)
        try pic("note_heavier_shape_finished_instead.png") { AppPopups.shared.help("", CarvePickWords.heavierInstead) }
        try pic("version_made.png") {
            AppPopups.shared.choose(VersionDescriptionCopy.newTitle("v3"), VersionDescriptionCopy.newText("v3", from: "v2"),
                                    first: (VersionDescriptionCopy.describe("v3"), {}),
                                    second: (VersionDescriptionCopy.describe("v2"), {}),
                                    third: (VersionDescriptionCopy.notNow, {}), dismiss: nil)
            AppPopups.shared.current?.info = true
        }
        // the Lattice page's "stays solid" pop-up, built the way LatticeLayoutPreview.raiseSolidPopUp builds it
        let l = LatticeSettings()
        if let solid = SolidReason.of(share: 1, nocell: [0, 0, 9, 0, 0], lattice: l) {
            try pic("lattice_part_stays_solid.png") {
                let title = SolidPopUp.title(solid), text = SolidPopUp.text(solid, lattice: l)
                let why = SolidPopUp.offersWhy(solid).map { (SolidPopUp.offersWhyTitle, $0) }
                if solid.offersThree {
                    let offered = solid.fixes.filter { $0 != .leaveSolid }.prefix(3).map { f in (title: f.title, run: {} as () -> Void) }
                    if let first = offered.first {
                        AppPopups.shared.choose(title, text, first: first, second: offered.count > 1 ? offered[1] : nil,
                                                third: offered.count > 2 ? offered[2] : nil,
                                                dismiss: SolidReason.Fix.leaveSolid.title, why: why)
                    } else {
                        AppPopups.shared.choose(title, text, first: (SolidReason.Fix.leaveSolid.title, {}), second: nil,
                                                dismiss: nil, why: why)
                    }
                } else {
                    let acts = solid.fixes.map { f in (title: f.title, run: {} as () -> Void) }
                    if acts.count >= 2 {
                        AppPopups.shared.choose(title, text, first: acts[0], second: acts[1],
                                                third: acts.count > 2 ? acts[2] : nil, dismiss: "OK")
                    } else {
                        AppPopups.shared.show(title, text, action: acts.first)
                    }
                }
            }
        }
        AppPopups.shared.current = nil
        // the run's own cards (RunScreen's failure sheet and release 29's notice card): their buttons side by side
        func runCard(_ name: String, report: String? = nil, notice: FailureNotice? = nil, grow: Bool = false) throws {
            let m = RunModel(scheduler: SynchronousRunScheduler())
            if let notice {
                m.showAgain(notice)
            } else if let report {
                let v = OptimizeVariant(requestedVolumeFraction: 0.68, achievedVolumeFraction: 0.68, massGrams: 60,
                                        supportVolumeVoxels: 0, meshTriangleCount: 12, worstCaseMargin: 0.4, accepted: false,
                                        v3Passes: false, meshVertices: [0, 0, 0], meshIndices: [0])
                m.runner = { _, _, _ in
                    OptimizeOutcome(variants: [v], stoppedOnMargin: true, cancelled: false, acceptedCount: 0,
                                    reportJSON: Data(report.utf8))
                }
                m.start(RunRequest(modelPath: "/x/part.step", material: "PLA", materialsPath: "", rulesPath: "", resolution: 24,
                                   projectName: "P"))
            }
            XCTAssertNotNil(m.failure, "premise: \(name)'s card is up")
            let hr = AppBuildHost(Step18Fixtures.Stage(content: RunScreen(model: m, materialName: "PLA", resolution: 64,
                                                                          onRetry: {}, onAllowGrowth: grow ? {} : nil)),
                                  size: AppBuildHost.landscape11, test: self)
            hr.pump(1.5)
            try Self.shot3D(hr, name)
        }
        try runCard("drawn_part_your_part_needs_strengthening.png",
                    report: #"{"variants": [], "rejected_variants": [], "as_drawn": {"margin": 0.4498, "required": 1.5, "passes": false}}"#,
                    grow: true)
        try runCard("run_not_strong_enough_to_print.png",
                    report: #"{"variants": [], "rejected_variants": [{"volume_fraction": 0.68, "accepted": false, "rejection_reason": "margin below required"}]}"#)
        try runCard("run_out_of_memory_notice.png", notice: try XCTUnwrap(FailureNotice.of(code: "out_of_memory")))
    }

    /// ★ #362's round 7: the carve's new pop-ups at 11", for a look (with TOPOPT_STEP18_PICS): a plain-sentence failure
    /// (title + Close, no words under it), and "Your part needs strengthening" with and without "Allow growth here".
    func testTheCarvesNewPopUpsPictured() throws {
        let h = AppBuildHost(Step18Fixtures.Stage(content: Color.clear), size: AppBuildHost.landscape11, test: self)
        defer { AppPopups.shared.current = nil }
        try XCTUnwrap(CarveRun.plainCarveStop("The carve stopped early")).popUp()
        XCTAssertEqual(AppPopups.shared.current?.text, "", "premise: no words under the title")
        try Step18Fixtures.picture(h, "plain_sentence_failure.png")
        CarveTooWeak(holds: 1.2, needs: 1.5).popUp(allowGrowth: {})
        try Step18Fixtures.picture(h, "too_weak_carve_start.png")
        CarveTooWeak(holds: 1.2, needs: 1.5).popUp(allowGrowth: nil)
        try Step18Fixtures.picture(h, "too_weak_carve_start_close_only.png")
    }
}

/// The stand-in engine for the path; a pick's finish writes the motor mount's finished file (or a frame's shape) with
/// the check the real finish gave it (10.3×, 130.7 g printed).
final class HostedFinishRunner: CarveRunning, @unchecked Sendable {
    /// The finish check's margin this stand-in writes into carve.json (X); Results must show exactly X.
    static let checkMargin = 10.27
    /// A second finish's margin and shape differ from the first's (#362's review B1).
    static let secondMargin = 7.31
    var finishes = 0
    var failNext = false
    var seconds: UInt64 = 9
    /// ★ A finish the test holds open until it has looked at the "Finishing carve" card and its chip: the test's pictures
    /// take longer than any fixed wait, so a fixed 9 s ended the finish before the chip was tapped (pictures on only).
    private let gate = NSLock()
    private var held = false
    func hold() { gate.lock(); held = true; gate.unlock() }
    func release() { gate.lock(); held = false; gate.unlock() }
    private var isHeld: Bool { gate.lock(); defer { gate.unlock() }; return held }
    let path = BridgeCarveRunner(bridge: StandInCarveBridge(total: 6))
    func run(_ job: CarveRunJob, store: CarveFrameStore, resume: Bool, callbacks: CarveRunCallbacks,
             cancel: CarveCancel) async throws -> CarveRunEnd {
        let j = try JSONSerialization.jsonObject(with: job.jobJSON) as? [String: Any] ?? [:]
        guard j["mode"] as? String == "carve_finish" else {
            return try await path.run(job, store: store, resume: resume, callbacks: callbacks, cancel: cancel)
        }
        let s = CarveRunStart(run: job.run, seed: job.seeds.first ?? 0)
        try await Task.sleep(nanoseconds: seconds * 1_000_000_000)   // finishing takes a while: the page says so meanwhile
        while isHeld { try await Task.sleep(nanoseconds: 100_000_000) }   // held by the test (a Cancel throws out of the sleep)
        finishes += 1
        let first = finishes == 1, passes = !failNext
        try FileManager.default.createDirectory(at: store.startDir(s), withIntermediateDirectories: true)
        try JSONSerialization.data(withJSONObject: [
            "mode": "carve_finish", "passes": passes, "reason": passes ? "" : "the finished shape holds 1.2x, under 1.5x",
            "check": ["margin": first ? Self.checkMargin : Self.secondMargin, "printed_grams": 130.7],
            "parts": [["part": 1, "present": true, "joined": true]], "finish": [:] as [String: Any]
        ] as [String: Any]).write(to: store.carveJSONURL(s))
        // the finish's design.bin, as the engine's finish writes it (step 14): Send to Lattice reads it (CarveLatticeHandOff)
        try SendToLatticeTests.design(fractions: [0.5]).write(to: store.designURL(s))
        if !first {   // another shape: the cube
            try? FileManager.default.removeItem(at: store.finishedURL(s))
            try FileManager.default.copyItem(at: Step18Fixtures.cubeSTL, to: store.finishedURL(s))
        } else if let u = CarvePickHostedTests.env("CARVE_FINISHED_STL") {
            try? FileManager.default.removeItem(at: store.finishedURL(s))
            try FileManager.default.copyItem(at: u, to: store.finishedURL(s))
        } else {
            try CarvePickFlowTests.tetraSTL().write(to: store.finishedURL(s))
        }
        return CarveRunEnd(state: .done)
    }
}
#endif
