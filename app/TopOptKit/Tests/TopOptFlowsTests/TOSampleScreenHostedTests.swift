// TOSampleScreenHostedTests — ★ release 30, the live TO Setup sample on the whole page (builder B; plan 2, his yes 12-12).
//
// The real workspace on Topology's Setup page, its sample fed a saved real run (TOSAMPLE_FRAMES: a carve_path run's
// frames.bin; TOSAMPLE_GD_RUN: a Generative Design run's folder with start0, start1, …), where each stop lands by builder A's
// own rule (TOSampleStops). Skipped without them.
//   1. On the 11-inch screen every sample control is a finger (44 x 44 pt on the screen) though the page is drawn scaled.
//   2. Full screen hides the Settings panel, the top-left block and the tab row; the sample's words and controls stay.
//   3. A margin no shape holds: the approved pop-up.
//   4. Pictures (APP_BUILD_SHOT_DIR): 13" and 11", Topology Optimization and Generative Design, Marks, Full screen, the (i).
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
import MetalKit
import TopOptDesign
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class TOSampleScreenHostedTests: XCTestCase {
    final class Areas { var all: [UUID: DSTouchArea] = [:] }

    override func tearDownWithError() throws {
        TOSampleLink.heldForTests = false
        AppSettings.skipAllAnimations = false
        TOSamplePlayer.shared.update(TOSampleScreen())
        TOSampleViewState.shared.fullScreen = false
        TOSampleViewState.shared.marks = false
        AppPopups.shared.current = nil
        DSTouch.recording = false
    }

    // MARK: a saved run, landed by builder A's rule

    private static func env(_ k: String) -> URL? {
        ProcessInfo.processInfo.environment[k].flatMap { $0.isEmpty ? nil : URL(fileURLWithPath: $0) }
            .flatMap { FileManager.default.fileExists(atPath: $0.path) ? $0 : nil }
    }

    /// One start's frames and its record, as A's run model reads them.
    static func read(_ frames: URL) throws -> TOSampleTrackRead {
        let list = try TopOptKit.carveFrames(at: frames.path)
        let data = try? Data(contentsOf: frames.deletingLastPathComponent().appendingPathComponent("carve.json"))
        let rec = data.flatMap { try? JSONSerialization.jsonObject(with: $0) as? [String: Any] }
        func num(_ k: String) -> Double? { (rec?[k] as? NSNumber)?.doubleValue }
        return TOSampleTrackRead(frames: list.frames.map(CarveTimelineFrame.init),
                                 startGrams: num("start_printed_grams").flatMap { $0 > 0 ? $0 : nil },
                                 startHolds: num("start_margin").flatMap { $0 >= 0 ? $0 : nil }, ended: true)
    }

    /// The page's state for these starts' frames, every stop landed by A's TOSampleStops.
    static func screen(_ frames: [URL], drawn: URL, user: Double = 1.5, weights: [Double] = TOSampleStops.weightGrams,
                       carving: Bool = false) throws -> TOSampleScreen {
        let versions = try frames.enumerated().map { i, u in
            TOSampleStops.version(number: i + 1, seed: i, run: "test", read: try read(u))
        }
        var s = TOSampleScreen()
        s.reels = zip(frames, versions).map { u, v in
            TOSampleReel(framesURL: u, drawnPartsURL: drawn, ended: v.ended, startGrams: v.startShape?.grams,
                         startHolds: v.startShape?.holds)
        }
        s.carving = carving
        s.userMargin = user
        s.marginStops = TOSampleStops.margins(user: user)
        let start = versions.first?.startShape?.grams
        s.weightStops = weights.sorted().map { g in TOSampleWeightButton(grams: g, share: start.map { g / $0 }) }
        s.plannedSteps = frames.count > 1 ? 26 : 17
        for b in s.buttons { s.goals[b] = versions.map { TOSampleLink.goal(TOSampleStops.landing(b, $0), finish: nil) } }
        return s
    }

    private static var toFrames: URL? { env("TOSAMPLE_FRAMES") }
    private static func drawn(_ frames: URL) -> URL {
        frames.deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("drawn_parts.stl")
    }
    private static var gdFrames: [URL]? {
        guard let run = env("TOSAMPLE_GD_RUN") else { return nil }
        let starts = (0 ..< 5).map { run.appendingPathComponent("start\($0)/frames.bin") }
            .filter { FileManager.default.fileExists(atPath: $0.path) }
        return starts.count > 1 ? starts : nil
    }

    // MARK: the page

    /// Topology's Setup page on his A1 pad, under RootView's touch space and pop-up layer; the sample fed by the test.
    private func setupPage(_ size: CGSize, _ areas: Areas? = nil, generative: Bool = false) throws -> AppBuildHost {
        TOSampleLink.heldForTests = true
        AppSettings.skipAllAnimations = true   // each picture at its stop at once
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        if generative { p.carve.process = .generativeDesign; p.carve.starts = 3 }   // the page says what the sample shows
        let page = WorkspacePlaceholder(model: r.app, project: p).overlay { AppPopupLayer() }.dsTouchSpace()
        let h = areas.map { a in AppBuildHost(page.onPreferenceChange(DSTouchAreaKey.self) { a.all = $0 }, size: size, test: self) }
            ?? AppBuildHost(page, size: size, test: self)
        h.pump(3)
        try h.tap("capsuleSetup", "the capsule's Setup", settle: 1.5)
        _ = try h.onScreen("toSettingsPanel", "the Setup page's panel")
        return h
    }

    /// Feeds the sample and lets it settle: every version still at its stop, with that stop's shape made.
    /// ★ It waits by SUSPENDING, never by pumping the run loop: the player's clock and its shapes are main-actor tasks, and a
    /// run-loop pump inside this main-actor test never runs them (the main queue is not drained again inside one of its own
    /// jobs). Pumping alone left the clock unrun, so a picture caught the bare bracket or an earlier shape (12-13, found by
    /// TOSAMPLE FED: no shape and position −1 after 3 s of pumps; a fresh mesher made the shape at once).
    private func feed(_ h: AppBuildHost, _ s: TOSampleScreen) async {
        let p = TOSamplePlayer.shared
        p.update(s)
        let end = Date().addingTimeInterval(30)
        repeat { try? await Task.sleep(nanoseconds: 20_000_000) } while !p.still && Date() < end
        XCTAssertTrue(p.still, "premise: the sample settles at its stops (positions \(p.positions))")
        h.pump(0.5)
        try? await Task.sleep(nanoseconds: 100_000_000)
        h.pump(0.2)
    }

    // MARK: 1. a finger on the 11-inch screen

    func testEverySampleControlIsAFingerOnTheElevenInchScreen() async throws {
        guard let frames = Self.toFrames else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        DSTouch.recording = true
        let areas = Areas()
        let h = try setupPage(AppBuildHost.landscape11, areas)
        await feed(h, try Self.screen([frames], drawn: Self.drawn(frames)))
        let mine = areas.all.values.filter { $0.name.hasPrefix("toSample") && $0.drawn.width > 0.5 && !$0.covered }
        let names = Set(mine.map(\.name))
        for k in ["toSampleWhy", "toSampleRefresh", "toSampleMarks", "toSampleFullScreen", "toSampleStop-150 %"] {
            XCTAssertTrue(names.contains(k), "premise: '\(k)' reports its touch area (\(names.sorted()))")
        }
        XCTAssertGreaterThanOrEqual(mine.filter { $0.name.hasPrefix("toSampleStop-") }.count, 6, "the two stop rows")
        for a in mine {
            XCTAssertGreaterThanOrEqual(a.touch.width, DSTouch.minimum - 0.5, "★ '\(a.name)' drawn \(a.drawn.integral): touch \(a.touch.integral)")
            XCTAssertGreaterThanOrEqual(a.touch.height, DSTouch.minimum - 0.5, "★ '\(a.name)' drawn \(a.drawn.integral): touch \(a.touch.integral)")
            XCTAssertTrue(a.touch.insetBy(dx: -0.5, dy: -0.5).contains(a.drawn), "'\(a.name)': its touch area holds what it draws")
        }
        for a in mine { for b in mine where a.name < b.name {
            XCTAssertFalse(a.touch.insetBy(dx: 0.5, dy: 0.5).intersects(b.touch.insetBy(dx: 0.5, dy: 0.5)),
                           "\(a.name) and \(b.name): no two touch areas overlap")
        } }
        // the stops are drawn at the 13-inch size times the screen's scale (plan 2 section 6: 76 x 32 on the 11-inch)
        let stop = try XCTUnwrap(mine.first { $0.name == "toSampleStop-150 %" })
        let k = TOSampleLayout.scale(AppBuildHost.landscape11)
        XCTAssertEqual(stop.drawn.height, TOSampleLayout.segmentHeight * k, accuracy: 1.5, "★ the same ratios as the 13-inch, scaled evenly")
        // ★ the whole page scales as one piece (plan 2's m6b, the review's finding 8): the Settings panel with the sample
        let panel = try h.onScreen("toSettingsPanel", "the Settings panel")
        XCTAssertEqual(panel.width, PageChrome.widePanelWidth * k, accuracy: 1.5, "★ the panel is the 13-inch panel at \(k)")
        try shot(h, "to_11_150.png")
        // ★ a real click inside the grown touch area but outside what the stop draws is the stop's (review 11)
        let s175 = try XCTUnwrap(mine.first { $0.name == "toSampleStop-175 %" })
        XCTAssertNotEqual(TOSamplePlayer.shared.selected, .margin(1.75), "premise: 175 % is not selected yet")
        let above = s175.drawn.minY - s175.touch.minY, below = s175.touch.maxY - s175.drawn.maxY
        XCTAssertGreaterThan(max(above, below), 2, "premise: the stop's touch area reaches past what it draws (\(s175.drawn), \(s175.touch))")
        let y = above >= below ? s175.drawn.minY - above / 2 : s175.drawn.maxY + below / 2
        h.click(CGPoint(x: s175.drawn.midX, y: y), settle: 0.5)
        XCTAssertEqual(TOSamplePlayer.shared.selected, .margin(1.75), "★ the click in the grown margin pressed 175 %")
        // RED CONTROL: past the touch area, nothing is pressed
        let s200 = try XCTUnwrap(mine.first { $0.name == "toSampleStop-200 %" })
        h.click(CGPoint(x: s200.drawn.midX, y: above >= below ? s200.touch.minY - 6 : s200.touch.maxY + 6), settle: 0.5)
        XCTAssertEqual(TOSamplePlayer.shared.selected, .margin(1.75), "RED CONTROL: a click past the touch area presses nothing")
    }

    // MARK: 2. Full screen

    func testFullScreenHidesThePanelTheBlockAndTheTabRow() async throws {
        guard let frames = Self.toFrames else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        let h = try setupPage(AppBuildHost.landscape13)
        await feed(h, try Self.screen([frames], drawn: Self.drawn(frames)))
        try shot(h, "to_13_150.png")
        _ = try h.onScreen("capsuleSetup", "premise: the tab row")
        try h.tap("toSampleMarks", "Marks", settle: 0.8)
        XCTAssertTrue(TOSampleViewState.shared.marks, "★ Marks on")
        try shot(h, "to_13_marks.png")
        try h.tap("toSampleMarks", "Marks off", settle: 0.5)
        try h.tap("toSampleFullScreen", "Full screen", settle: 1.0)
        XCTAssertTrue(TOSampleViewState.shared.fullScreen)
        XCTAssertNil(h.frames.all["toSettingsPanel"], "★ the Settings panel goes")
        XCTAssertNil(h.frames.all["capsuleSetup"], "★ the tab row goes")
        for k in ["toSampleWords", "toSampleStopsMargin", "toSampleStopsWeight", "toSampleRefresh", "toSampleFullScreen", "orientationGizmo"] {
            _ = try h.onScreen(k, "★ \(k) stays in full screen")
        }
        try shot(h, "to_13_full.png")
        try h.tap("toSampleFullScreen", "Exit full screen", settle: 1.0)
        _ = try h.onScreen("toSettingsPanel", "★ the panel comes back")
        _ = try h.onScreen("capsuleSetup", "★ and the tab row")
        // the (i)
        try h.tap("toSampleWhy", "Why it's set this way", settle: 0.8)
        XCTAssertEqual(AppPopups.shared.current?.title, TOSampleWords.whyTitle, "★ the app's one centred card")
        try shot(h, "to_13_why.png")
    }

    // MARK: 3. a margin no shape holds

    func testAMarginNoShapeHoldsSaysTheApprovedWords() async throws {
        guard let frames = Self.toFrames else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        let h = try setupPage(AppBuildHost.landscape13)
        let s = try Self.screen([frames], drawn: Self.drawn(frames), user: 4.0)
        guard case .tooHigh(_, _, let x, _) = s.goal(.margin(4.0), version: 0) else {
            return XCTFail("premise: 400 % is more than the start holds (\(s.goal(.margin(4.0), version: 0)))")
        }
        await feed(h, s)
        XCTAssertEqual(AppPopups.shared.current?.title, "Your part needs strengthening")
        XCTAssertEqual(AppPopups.shared.current?.text, TOSampleWords.tooHighText(holds: x, margin: 4.0))
        try shot(h, "to_13_too_high.png")
    }

    // MARK: 4. carving, and Generative Design's versions

    func testPicturesCarvingAndGenerativeDesign() async throws {
        guard let frames = Self.toFrames else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        let h = try setupPage(AppBuildHost.landscape13)
        var s = try Self.screen([frames], drawn: Self.drawn(frames), carving: true)
        s.goals[.margin(1.5)] = [.onItsWay]   // his own stop's shape still coming: "On its way", the ring
        await feed(h, s)
        _ = try h.onScreen("toSampleCarving", "★ Carving your sample, and its bar")
        try shot(h, "to_13_carving.png")
        guard let gd = Self.gdFrames else { throw XCTSkip("TOSAMPLE_GD_RUN not set") }
        let g = try Self.screen(gd, drawn: Self.drawn(gd[0]))
        let h13 = try setupPage(AppBuildHost.landscape13, generative: true)
        await feed(h13, g)
        for i in gd.indices {
            let panel = try h13.onScreen("toSampleVersion-\(i)", "★ Version \(i + 1)'s panel")
            for b in ["toSampleMarks", "toSampleFullScreen"] {
                let f = try h13.onScreen(b, b)
                XCTAssertFalse(panel.intersects(f), "★ \(b) sits clear of Version \(i + 1)'s panel (\(panel.integral), \(f.integral))")
            }
        }
        try shot(h13, "gd_13.png", views: gd.count)
        let h11 = try setupPage(AppBuildHost.landscape11, generative: true)
        await feed(h11, g)
        try shot(h11, "gd_11.png", views: gd.count)
    }

    // MARK: pictures: the page with every sample 3D view drawn under it

    /// The page's bitmap over the top `views` 3D views, each rendered offscreen at its own place (CarvePickHostedTests'
    /// method, for more than one view).
    private func shot(_ h: AppBuildHost, _ name: String, views: Int = 1) throws {
        guard let dir = ProcessInfo.processInfo.environment["APP_BUILD_SHOT_DIR"] else { return }
        h.pump(0.6)
        h.view.layoutSubtreeIfNeeded()
        let cached = try XCTUnwrap(h.view.bitmapImageRepForCachingDisplay(in: h.view.bounds))
        h.view.cacheDisplay(in: h.view.bounds, to: cached)
        let W = cached.pixelsWide, H = cached.pixelsHigh
        func rgba(_ w: Int, _ hh: Int) throws -> NSBitmapImageRep {
            try XCTUnwrap(NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: w, pixelsHigh: hh, bitsPerSample: 8, samplesPerPixel: 4,
                                           hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: w * 4, bitsPerPixel: 32))
        }
        let chrome = try rgba(W, H)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: chrome)
        NSColor.clear.set(); CGRect(x: 0, y: 0, width: W, height: H).fill()
        cached.draw(in: CGRect(x: 0, y: 0, width: W, height: H))
        NSGraphicsContext.restoreGraphicsState()
        let bg = DS.Color.background
        let clear = MTLClearColor(red: bg.r, green: bg.g, blue: bg.b, alpha: 1)
        let sx = CGFloat(W) / h.view.bounds.width, sy = CGFloat(H) / h.view.bounds.height
        var parts: [(x0: Int, y0: Int, pw: Int, ph: Int, px: [UInt8], key: (Int, Int, Int))] = []
        let c = try XCTUnwrap(chrome.bitmapData)
        // the sample's own views: the renderers drawing the player's shapes (the workspace's part viewer lies under the cover)
        let mine = Set(TOSamplePlayer.shared.shapes.meshes.values.map(\.signature.contentHash))
        let all = ParityLatticeSetupShots.mtkViews(h.view).compactMap { v in (v.delegate as? MeshRenderer).map { (v, $0) } }
        print("TOSAMPLE VIEWS \(name): " + all.enumerated().map { i, p in
            "\(i): \(p.1.mesh?.triangleCount ?? 0) triangles\(p.1.mesh.map { mine.contains($0.signature.contentHash) } == true ? " (the sample)" : "")"
        }.joined(separator: ", "))
        for (mtk, mr) in all.reversed() where parts.count < views {
            guard let m = mr.mesh, mine.contains(m.signature.contentHash) else { continue }
            let f = mtk.convert(mtk.bounds, to: h.view)
            let pw = Int((f.width * sx).rounded()), ph = Int((f.height * sy).rounded())
            guard pw > 0, ph > 0, let px = mr.renderOffscreen(width: pw, height: ph, clear: clear) else { continue }
            // the bitmap's rows run from the top; the host view is flipped (SwiftUI's), so its y already does (12-13: read
            // as unflipped, each Generative Design panel's 3D was drawn mirrored up the page, above its chrome)
            let top = h.view.isFlipped ? f.minY : h.view.bounds.height - f.maxY
            let x0 = Int((f.minX * sx).rounded()), y0 = Int((top * sy).rounded())
            var counts: [UInt32: Int] = [:]
            for y in stride(from: max(0, y0), to: min(H, y0 + ph), by: 7) {
                for x in stride(from: max(0, x0), to: min(W, x0 + pw), by: 7) {
                    let i = (y * W + x) * 4
                    counts[UInt32(c[i]) << 16 | UInt32(c[i + 1]) << 8 | UInt32(c[i + 2]), default: 0] += 1
                }
            }
            let k = counts.max { $0.value < $1.value }?.key ?? 0
            parts.append((x0, y0, pw, ph, px, (Int(k >> 16 & 255), Int(k >> 8 & 255), Int(k & 255))))
        }
        XCTAssertEqual(parts.count, views, "★ \(name): every sample view draws the player's shape now")
        let out = try rgba(W, H)
        let o = try XCTUnwrap(out.bitmapData)
        let back = (Int(bg.r * 255), Int(bg.g * 255), Int(bg.b * 255))
        for y in 0 ..< H { for x in 0 ..< W {
            let i = (y * W + x) * 4
            var a = Int(c[i + 3])
            var under = back
            for p in parts {   // the top view at this pixel
                let px = x - p.x0, py = y - p.y0
                guard px >= 0, py >= 0, px < p.pw, py < p.ph else { continue }
                let s = (py * p.pw + px) * 4; under = (Int(p.px[s + 2]), Int(p.px[s + 1]), Int(p.px[s]))   // BGRA
                if abs(Int(c[i]) - p.key.0) <= 3, abs(Int(c[i + 1]) - p.key.1) <= 3, abs(Int(c[i + 2]) - p.key.2) <= 3 { a = 0 }
                break
            }
            let cr = a == 0 ? 0 : Int(c[i]), cg = a == 0 ? 0 : Int(c[i + 1]), cb = a == 0 ? 0 : Int(c[i + 2])
            o[i] = UInt8(min(255, cr + under.0 * (255 - a) / 255))
            o[i + 1] = UInt8(min(255, cg + under.1 * (255 - a) / 255))
            o[i + 2] = UInt8(min(255, cb + under.2 * (255 - a) / 255))
            o[i + 3] = 255
        } }
        try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
        try XCTUnwrap(out.representation(using: .png, properties: [:])).write(to: URL(fileURLWithPath: dir).appendingPathComponent(name))
    }
}
#endif
