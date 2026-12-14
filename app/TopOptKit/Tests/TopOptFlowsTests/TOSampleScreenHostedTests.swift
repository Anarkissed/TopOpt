// TOSampleScreenHostedTests — ★ release 30, the live TO Setup sample on the whole page (builder B; plan 2, his yes 12-12).
//
// The real workspace on Topology's Setup page, its sample fed a saved real run (TOSAMPLE_FRAMES: a carve_path run's
// frames.bin; TOSAMPLE_GD_RUN: a Generative Design run's folder with start0, start1, …), where each stop lands by builder A's
// own rule (TOSampleStops). Skipped without them.
//   1. On the 11-inch screen every sample control is a finger (44 x 44 pt on the screen) though the page is drawn scaled;
//      and every control in the Settings panel, on both screens (no saved run needed); Marks and Full screen on the cube's edge.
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
    /// The last page's app and project (setupPage).
    private var fixture: (app: AppModel, project: ProjectModel)?
    /// The page on screen now (setupPage). ★ 12-13: a test that made a second page kept the first one alive (the host's
    /// window is let go only at the test's end), and both pages' samples answered the app's ONE sample state: the first
    /// page re-framed the shared camera for the second page's place at its own window size (the framing test: 1180x820's
    /// camera framed at 1376x1032, 0.044 off; upright 0.49 off), and could do the same to a picture. In the app the
    /// workspace shows one page; here the last page is taken down before the next is made.
    private var shownPage: AppBuildHost?

    override func tearDownWithError() throws {
        TOSampleLink.heldForTests = false
        shownPage = nil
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
    private func setupPage(_ size: CGSize, _ areas: Areas? = nil, generative: Bool = false, margin: Double? = nil,
                           calmManual: Bool = false) throws -> AppBuildHost {
        if let old = shownPage { old.window.orderOut(nil); old.window.contentView = nil; shownPage = nil }   // one page at a time
        TOSampleLink.heldForTests = true
        AppSettings.skipAllAnimations = true   // each picture at its stop at once
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        fixture = (r.app, r.project)
        p.lattice.flexible = nil
        if generative { p.carve.process = .generativeDesign; p.carve.starts = 3 }   // the page says what the sample shows
        // the panel's Safety margin says what the sample is fed (the re-review's item 5: the too-high picture showed 150 % in
        // the panel beside a sample carved for 400 %)
        if let margin { XCTAssertNil(p.force.setSafetyMargin(margin), "premise: \(margin) is a margin he can set") }
        if calmManual { p.calmSurface.manual = true }   // Calm surface's Manual numbers under its row
        let page = WorkspacePlaceholder(model: r.app, project: p).overlay { AppPopupLayer() }.dsTouchSpace()
        let h = areas.map { a in AppBuildHost(page.onPreferenceChange(DSTouchAreaKey.self) { a.all = $0 }, size: size, test: self) }
            ?? AppBuildHost(page, size: size, test: self)
        shownPage = h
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

    /// ★ The re-review of b429705d (item 3): his own iPad, the 12.9-inch (iPad13,8), on the page it really gets (1366 x 980
    /// inside the status bar and the home strip; 1024 x 1322 upright): every sample control at least 44 x 44 pt on the
    /// screen, holding what it draws, no two overlapping.
    func testEverySampleControlIsAFingerOnHisTwelveNineInchPage() async throws {
        guard let frames = Self.toFrames else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        DSTouch.recording = true
        for (pageName, size) in AppBuildHost.realPages where pageName.hasPrefix("12.9") {
            let areas = Areas()
            let h = try setupPage(size, areas)
            await feed(h, try Self.screen([frames], drawn: Self.drawn(frames)))
            let mine = areas.all.values.filter { $0.name.hasPrefix("toSample") && $0.drawn.width > 0.5 && !$0.covered }
            let names = Set(mine.map(\.name))
            for n in ["toSampleWhy", "toSampleRefresh", "toSampleMarks", "toSampleFullScreen", "toSampleStop-150 %"] {
                XCTAssertTrue(names.contains(n), "\(pageName): premise: '\(n)' reports its touch area (\(names.sorted()))")
            }
            print("TOUCH44 sample \(pageName) \(size): \(mine.map { "\($0.name) \($0.drawn.size) -> \($0.touch.size)" }.sorted())")
            for a in mine {
                XCTAssertGreaterThanOrEqual(min(a.touch.width, a.touch.height), DSTouch.minimum - 0.5,
                                            "★ \(pageName): '\(a.name)' drawn \(a.drawn.integral): touch \(a.touch.integral)")
                XCTAssertTrue(a.touch.insetBy(dx: -0.5, dy: -0.5).contains(a.drawn), "\(pageName): '\(a.name)': its touch area holds what it draws")
            }
            for a in mine { for b in mine where a.name < b.name {
                XCTAssertFalse(a.touch.insetBy(dx: 0.5, dy: 0.5).intersects(b.touch.insetBy(dx: 0.5, dy: 0.5)),
                               "\(pageName): \(a.name) and \(b.name): no two touch areas overlap")
            } }
        }
    }

    // MARK: 1b. every control in the Settings panel, and the view buttons on the cube's edge

    /// The targets inside the Settings panel boxed in under 44 pt on the screen (each between two neighbours it meets on its
    /// short axis), with its short side on the screen. ★ His 12-13 ruling (32 b): NONE, on either screen, Topology or
    /// Generative Design — Plate's sides 12 pt apart (were 8), Calm surface's two lines 4 pt apart (were touching), Starts to
    /// try's segments 54 pt wide (were as narrow as their digit), and the smarter split (DSTouch.resolve) for "What these words
    /// mean". Before, on the 11-inch, held for him: the glossary 41.3 tall, Follows the grid 42.9 tall, Plate's −X +Y −Y +Z
    /// 41.3 wide. A target boxed in now fails, with its size (the re-review of 205e03a8, item 3: sizes, not only names).
    static func heldBoxedIn(_ k: CGFloat, generative: Bool = false) -> [String: CGFloat] { [:] }

    /// A row at the panel's scroll fold (upright, the panel scrolls: its last shown row sits on the body's bottom edge): its
    /// touch area is cut there — a touch area past the body's edge never takes a tap — like a row half scrolled out, and
    /// scrolled up it takes its whole 44 pt. Not judged here, as the cut ones are not. (His 12.9-inch upright: Soft floor's
    /// segments, 37.3 pt tall on the fold.)
    static func atTheFold(_ a: DSTouchArea, _ panel: CGRect) -> Bool {
        a.touch.maxY >= panel.maxY - 1.5 && a.touch.height < DSTouch.minimum - 0.5
    }

    /// `found` (name: short side on the screen) is the held list, each within 0.5 pt.
    private func assertHeld(_ found: [String: CGFloat], _ held: [String: CGFloat], _ what: String,
                            file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertEqual(Set(found.keys), Set(held.keys), "★ \(what): the targets boxed in under 44 pt (held for him) changed: \(found)",
                       file: file, line: line)
        for (n, side) in found { if let want = held[n] {
            XCTAssertEqual(side, want, accuracy: 0.5, "★ \(what): held '\(n)' is \(side) pt on the screen, pinned at \(want)",
                           file: file, line: line)
        } }
    }

    /// Every target in `list` is at least 44 x 44 pt on the screen or boxed in (returned, with its short side on the screen);
    /// its touch area holds what it draws; no two overlap.
    private func fingers(_ list: [DSTouchArea], _ k: CGFloat, file: StaticString = #filePath, line: UInt = #line) -> [String: CGFloat] {
        var boxedIn: [String: CGFloat] = [:]
        for a in list {
            let near = list.filter { $0 != a && $0.drawn.insetBy(dx: -DSTouch.minimum, dy: -DSTouch.minimum).intersects(a.drawn) }
            let what = "\(k): '\(a.name)' drawn \(a.drawn.integral), touch \(a.touch.integral)"
            XCTAssertTrue(a.touch.insetBy(dx: -0.5, dy: -0.5).contains(a.drawn), "★ \(what): its touch area drops some of it",
                          file: file, line: line)
            func meets(_ edge: (DSTouchArea) -> Bool) -> Bool { near.contains(where: edge) }
            if a.touch.width < DSTouch.minimum - 0.5 {
                let boxed = meets { abs($0.touch.maxX - a.touch.minX) < 0.6 && $0.touch.maxY > a.touch.minY && $0.touch.minY < a.touch.maxY }
                    && meets { abs($0.touch.minX - a.touch.maxX) < 0.6 && $0.touch.maxY > a.touch.minY && $0.touch.minY < a.touch.maxY }
                XCTAssertTrue(boxed, "★ \(what): \(a.touch.width) wide on the screen, with room to grow", file: file, line: line)
                if boxed { boxedIn[a.name] = min(a.touch.width, a.touch.height) }
            }
            if a.touch.height < DSTouch.minimum - 0.5 {
                let boxed = meets { abs($0.touch.maxY - a.touch.minY) < 0.6 && $0.touch.maxX > a.touch.minX && $0.touch.minX < a.touch.maxX }
                    && meets { abs($0.touch.minY - a.touch.maxY) < 0.6 && $0.touch.maxX > a.touch.minX && $0.touch.minX < a.touch.maxX }
                XCTAssertTrue(boxed, "★ \(what): \(a.touch.height) tall on the screen, with room to grow", file: file, line: line)
                if boxed { boxedIn[a.name] = min(a.touch.width, a.touch.height) }
            }
        }
        for (i, a) in list.enumerated() { for b in list[(i + 1)...] {
            let inside = a.drawn.insetBy(dx: -0.5, dy: -0.5).contains(b.drawn) || b.drawn.insetBy(dx: -0.5, dy: -0.5).contains(a.drawn)
            guard !inside, !a.drawn.insetBy(dx: 0.5, dy: 0.5).intersects(b.drawn.insetBy(dx: 0.5, dy: 0.5)) else { continue }
            XCTAssertFalse(a.touch.insetBy(dx: 0.5, dy: 0.5).intersects(b.touch.insetBy(dx: 0.5, dy: 0.5)),
                           "★ \(k): '\(a.name)' \(a.touch.integral) and '\(b.name)' \(b.touch.integral) overlap", file: file, line: line)
        } }
        return boxedIn
    }

    /// ★ The re-review's must fix 1 (12-13): scaled down on the 11-inch, the panel's own controls drew under 44 pt on the
    /// screen ("What these words mean" and Reset all 35 pt, the value boxes 35, the number fields 35): only the shared touch
    /// targets honoured the page's scale. EVERY touch area inside the panel, on the 13-inch and the 11-inch, with the
    /// drawers open (Calm surface's numbers, Plate's sides) and Reset all asking: at least 44 x 44 pt on the screen (or boxed
    /// in, held for him); its touch area holds what it draws; no two overlap. A real click in Reset all's grown margin is Reset
    /// all's. The Safety margin's menu opens from its box, the Custom number's pad beside it. And (the re-review's item 3) Marks
    /// and Full screen stand flush with the cube's glass, under it. Needs no saved run: the panel and the bare bracket.
    ///
    /// ★ The re-review of b429705d (item 3): also on the pages the app really gets (`AppBuildHost.realPages`: his 12.9-inch
    /// and the 13-inch, each way up, less the safe area), not only on test windows without insets.
    func testEveryControlInTheSettingsPanelIsAFingerOnBothScreens() async throws {
        DSTouch.recording = true
        for (pageName, size) in [("13-inch window", AppBuildHost.landscape13), ("11-inch window", AppBuildHost.landscape11)]
            + AppBuildHost.realPages {
            let k = TOSampleLayout.scale(size)
            let pic: String? = pageName == "13-inch window" ? "13" : pageName == "11-inch window" ? "11" : nil
            print("TOUCH44 page \(pageName) \(size): page scale \(k), chrome \(ChromeScale.of(size))")
            let areas = Areas()
            let h = try setupPage(size, areas, calmManual: true)
            await feed(h, try bareScreen())   // the re-review's item 4: the bare state as the app shows it
            let panel = try h.onScreen("toSettingsPanel", "\(k): the Settings panel")
            func inPanel() -> [DSTouchArea] {
                areas.all.values.filter { $0.drawn.width > 0.5 && $0.drawn.height > 0.5 && !$0.covered && !$0.cut
                    && panel.insetBy(dx: -0.5, dy: -0.5).contains($0.drawn) && !Self.atTheFold($0, panel) }
                    .sorted { ($0.drawn.minY, $0.drawn.minX, $0.name) < ($1.drawn.minY, $1.drawn.minX, $1.name) }
            }
            var all = inPanel()
            let names = Set(all.map(\.name))
            for n in ["toSettingsHeader", "toSettingsGlossary", "toSettingsResetAll", "toSettingsControl-quality", "safetyMargin",
                      "toSettingsControl-plate", "numberField-settings-calmStrength", "settings-calmBumpSet"] {
                XCTAssertTrue(names.contains(n), "\(k): premise: '\(n)' reports its touch area (\(names.sorted()))")
            }
            XCTAssertTrue(names.contains { $0.hasPrefix("segment-") } && names.contains { $0.hasPrefix("to-settings-info-") },
                          "\(k): premise: the rows' segments and (i)s report theirs")
            let cutOrOut = areas.all.values.filter { a in !all.contains(a) && panel.intersects(a.drawn) }.map(\.name).sorted()
            print("TOUCH44 panel \(k): \(all.count) targets; cut or past the panel: \(cutOrOut)")
            // Reset all, asking: its Delete and Keep are targets too
            let reset = try XCTUnwrap(all.first { $0.name == "toSettingsResetAll" })
            let glossary = try XCTUnwrap(all.first { $0.name == "toSettingsGlossary" })
            for a in [reset, glossary] where Self.heldBoxedIn(k)[a.name] == nil {   // the re-review's frame check: 44 pt ON THE SCREEN
                XCTAssertGreaterThanOrEqual(min(a.touch.width, a.touch.height), DSTouch.minimum - 0.5,
                                            "★ \(k): '\(a.name)' drawn \(a.drawn.integral) takes \(a.touch.integral) on the screen")
            }
            // a real click in its grown margin, outside what it draws, is Reset all's (where it grows more than 2 pt: on the
            // 12.9-inch's page, at 0.95, it grows 1)
            if k < 0.9 {
                let above = reset.drawn.minY - reset.touch.minY, below = reset.touch.maxY - reset.drawn.maxY
                XCTAssertGreaterThan(max(above, below), 2, "premise: Reset all's touch area reaches past what it draws")
                let y = above >= below ? reset.drawn.minY - above / 2 : reset.drawn.maxY + below / 2
                h.click(CGPoint(x: reset.drawn.midX, y: y), settle: 0.8)
            } else {
                h.click(CGPoint(x: reset.drawn.midX, y: reset.drawn.midY), settle: 0.8)
            }
            h.pump(0.3)
            let asking = inPanel()
            // (its Delete and Keep publish on Flexible's key, not the page's: their touch areas say they are up)
            XCTAssertTrue(asking.contains { $0.name == "toSettingsResetConfirm" },
                          "★ \(k): the click in Reset all's grown margin asks in place (\(asking.map(\.name)))")
            let keep = try XCTUnwrap(asking.first { $0.name == "toSettingsResetCancel" }, "\(k): premise: Keep reports its touch area")
            all += asking.filter { a in a.name.hasPrefix("toSettingsReset") && a.name != "toSettingsResetAll" }
            var boxedIn = fingers(all, k)
            print("TOUCH44 panel \(k): \(all.map { "\($0.name) \($0.drawn.size) -> \($0.touch.size)" }); boxed in: \(boxedIn.sorted { $0.key < $1.key })")
            h.click(CGPoint(x: keep.drawn.midX, y: keep.drawn.midY), settle: 0.6)
            XCTAssertFalse(areas.all.values.contains { $0.name == "toSettingsResetConfirm" && $0.drawn.width > 0.5 }, "\(k): Keep keeps")

            // Plate's sides (its drawer), opened with a real click: its buttons are fingers too, and the rows stay in the panel
            let plate = try XCTUnwrap(all.first { $0.name == "toSettingsControl-plate" }, "\(k): premise: Plate's box")
            h.click(CGPoint(x: plate.drawn.midX, y: plate.drawn.midY), settle: 1.0)
            let sides = areas.all.values.filter { $0.name.hasPrefix("plate") && $0.drawn.width > 0.5 && !$0.covered }
            print("TOUCH44 plate \(k): panel \(panel.integral); \(sides.map { "\($0.name) \($0.drawn.integral) -> \($0.touch.integral) cut \($0.cut)" })")
            print("TOUCH44 plate \(k): the rest \(areas.all.values.filter { !$0.name.hasPrefix("plate") && !$0.name.hasPrefix("toSample") && $0.drawn.width > 0.5 }.map { "\($0.name) \($0.drawn.integral) cut \($0.cut)" }.sorted())")
            if let pic { try shot(h, "to_\(pic)_plate_open.png") }
            XCTAssertGreaterThanOrEqual(sides.count, 7, "\(k): premise: the six sides and Assume from gravity report theirs")
            for a in sides {
                XCTAssertTrue(panel.insetBy(dx: -0.5, dy: -0.5).contains(a.drawn), "★ \(k): '\(a.name)' \(a.drawn.integral) inside the panel \(panel.integral)")
            }
            boxedIn.merge(fingers(sides.sorted { $0.drawn.minX < $1.drawn.minX }, k)) { $1 }
            print("TOUCH44 held \(k): \(boxedIn.sorted { $0.key < $1.key })")
            assertHeld(boxedIn, Self.heldBoxedIn(k), "\(k)")
            for n in ["toSettingsResetAll", "toSettingsControl-quality", "safetyMargin", "toSettingsControl-plate"] {
                let a = try XCTUnwrap(areas.all.values.first { $0.name == n }, "\(k): \(n)")
                XCTAssertTrue(panel.insetBy(dx: -0.5, dy: -0.5).contains(a.drawn), "★ \(k): with Plate's sides open '\(n)' \(a.drawn.integral) stays in the panel \(panel.integral)")
            }
            let plateNow = try XCTUnwrap(areas.all.values.first { $0.name == "toSettingsControl-plate" })
            h.click(CGPoint(x: plateNow.drawn.midX, y: plateNow.drawn.midY), settle: 1.0)   // shut again

            // the Safety margin's menu opens from its box on the scaled page (its window read while it tracks)
            let box = try h.onScreen("safetyMargin", "\(k): the Safety margin's box")
            var menu: CGRect? = nil
            let obs = NotificationCenter.default.addObserver(forName: NSMenu.didBeginTrackingNotification, object: nil, queue: nil) { n in
                guard let m = n.object as? NSMenu else { return }
                RunLoop.main.perform(inModes: [.eventTracking, .default, .modalPanel]) {
                    menu = MainActor.assumeIsolated { Self.menuWindowFrame(h) }
                    m.cancelTracking()
                }
            }
            h.click(CGPoint(x: box.midX, y: box.midY), settle: 1.0)
            NotificationCenter.default.removeObserver(obs)
            // (where it opens cannot be read here: AppKit keeps a menu on the visible screen and this host's window is off it,
            // so the menu lands at the screen's corner on every size; its place on the scaled page is on the iPad check)
            let mf = try XCTUnwrap(menu, "\(k): ★ the menu opens on a click on its box on the scaled page")
            print("TOUCH44 menu \(k): box \(box.integral), menu \(mf.integral)")
            // Custom…: its pad opens beside its number
            _ = try h.pickFromMenu("safetyMargin", "Custom", what: "Safety margin")
            h.pump(0.8)
            let field = try h.onScreen("numberField-safety-custom", "\(k): the Custom number")
            let pad = try XCTUnwrap(h.padFrame("numberPad"), "\(k): ★ the pad opens")
            XCTAssertTrue(pad.minX >= field.maxX - 0.5 || pad.maxX <= field.minX + 0.5,
                          "★ \(k): the pad opens beside its number on the scaled page: \(pad.integral) vs \(field.integral)")
            XCTAssertLessThan(abs(pad.midY - field.midY), pad.height / 2 + field.height,
                              "★ \(k): level with it: \(pad.integral) vs \(field.integral)")
            try h.padTap("numberPad-done", "Done")

            // ★ the re-review's item 3: Marks and Full screen under the cube, flush with its glass's right edge (★ his 12-13
            // ruling 31 b: the cube at the chrome's scale, its glass's inset with it)
            let cube = try h.onScreen("orientationGizmo", "\(k): the view cube")
            let glassRight = cube.maxX - PageChrome.gizmoVisualInset * ChromeScale.of(size)
            for key in ["toSampleMarks", "toSampleFullScreen"] {
                let b = try h.onScreen(key, "\(k): \(key)")
                XCTAssertGreaterThanOrEqual(b.minY, cube.maxY - 0.5, "\(k): \(key) under the cube")
                XCTAssertLessThanOrEqual(b.maxX, glassRight + 1, "★ \(k): \(key) \(b.integral) never past the cube's glass (\(glassRight))")
            }
            let full = try h.onScreen("toSampleFullScreen", "")
            XCTAssertEqual(full.maxX, glassRight, accuracy: 1, "★ \(k): flush with the cube's glass")

            // ★ his 12-13 ruling (31 b): the chrome — the top-left block, the tab row, the view cube — at the page's scale (at
            // most 1: the 13-inch unchanged), about the page's corners; every one of its controls still a finger on the screen
            let c = ChromeScale.of(size)
            XCTAssertEqual(c, Swift.min(1, k), accuracy: 1e-6, "premise: the chrome's scale is the page's")
            XCTAssertEqual(cube.width, PageChrome.gizmoSize * c, accuracy: 1, "★ \(k): the view cube at the page's scale")
            XCTAssertEqual(cube.maxX, size.width - PageChrome.gizmoInset * c, accuracy: 1, "★ \(k): in the page's top-right corner, scaled")
            XCTAssertEqual(cube.minY, PageChrome.gizmoInset * c, accuracy: 1, "★ \(k): its top, scaled")
            let tabRow = try h.onScreen("capsule", "\(k): the tab row")
            XCTAssertEqual(tabRow.height, StageCapsuleLayout.capsuleHeight * c, accuracy: 1, "★ \(k): the tab row at the page's scale")
            XCTAssertEqual(tabRow.minX, StageCapsuleLayout.capsuleLeft * c, accuracy: 1, "★ \(k): its place, scaled from the corner")
            XCTAssertEqual(tabRow.minY, StageCapsuleLayout.capsuleTop * c, accuracy: 1, "★ \(k): its place, scaled from the corner")
            let name = try h.onScreen("topLeftName", "\(k): the block's name pill")
            XCTAssertEqual(name.height, TopLeftBlock.height * c, accuracy: 1, "★ \(k): the top-left block at the page's scale")
            XCTAssertEqual(name.minY, (TopLeftBlock.top + (TopLeftBlock.target - TopLeftBlock.height) / 2) * c, accuracy: 1,
                           "★ \(k): its place, scaled from the corner")
            XCTAssertLessThan(tabRow.maxY, panel.minY, "★ \(k): the panel under the tab row")
            // (★ the re-review of b429705d, item 5: the cube's two arrows and its Home too)
            let chromeNames: Set<String> = ["backButton", "topLeftPart", "topLeftRename", "topLeftVersion", "topLeftMaterial",
                                            "topLeftUndo", "topLeftRedo", "viewPairOrthographic", "viewPairPerspective",
                                            "gizmoRotateLeft", "gizmoRotateRight", "gizmoHome"]
            let chrome = areas.all.values.filter { a in (chromeNames.contains(a.name) || a.name.hasPrefix("capsule"))
                && a.drawn.width > 0.5 && a.drawn.height > 0.5 && !a.covered }
                .sorted { ($0.drawn.minY, $0.drawn.minX, $0.name) < ($1.drawn.minY, $1.drawn.minX, $1.name) }
            for n in ["backButton", "topLeftRename", "topLeftMaterial", "topLeftUndo", "topLeftRedo", "capsuleMenu",
                      "capsuleScissors", "viewPairOrthographic", "viewPairPerspective", "gizmoRotateLeft", "gizmoRotateRight",
                      "gizmoHome"] {
                XCTAssertTrue(chrome.contains { $0.name == n }, "\(k): premise: the chrome's '\(n)' reports its touch area (\(chrome.map(\.name)))")
            }
            print("TOUCH44 chrome \(k): \(chrome.map { "\($0.name) \($0.drawn.integral) -> \($0.touch.integral)" })")
            assertHeld(fingers(chrome, k), [:], "\(k) chrome")
            if let pic { try shot(h, "to_\(pic)_chrome.png") }

            // ★ the re-review of 205e03a8 (item 3): the Generative Design page's panel too — its Starts to try row's small
            // segments measured and pinned
            let toRight = try XCTUnwrap(all.first { $0.name == "toSettingsResetAll" }?.drawn.maxX, "\(k): premise: Reset all")
            let gdAreas = Areas()
            let g = try setupPage(size, gdAreas, generative: true, calmManual: true)
            await feed(g, try bareScreen())
            let gdPanel = try g.onScreen("toSettingsPanel", "\(k): the Generative Design page's panel")
            let gdAll = gdAreas.all.values.filter { $0.drawn.width > 0.5 && $0.drawn.height > 0.5 && !$0.covered && !$0.cut
                && gdPanel.insetBy(dx: -0.5, dy: -0.5).contains($0.drawn) && !Self.atTheFold($0, gdPanel) }
                .sorted { ($0.drawn.minY, $0.drawn.minX, $0.name) < ($1.drawn.minY, $1.drawn.minX, $1.name) }
            // ★ 12-13: every row's control stays where Topology's page puts it — Starts to try drawn 54 wide ran its row 21 pt
            // past the 11-inch panel and pushed every control, and Reset all, off the panel's right edge (gd_11_panel)
            let gdRight = gdAreas.all.values.filter { $0.drawn.width > 0.5 && gdPanel.intersects($0.drawn) && !$0.cut }
                .filter { $0.name == "toSettingsResetAll" || $0.name.hasPrefix("toSettingsControl-") || $0.name.hasPrefix("segment-") }
            XCTAssertTrue(gdRight.contains { $0.name == "toSettingsResetAll" }, "\(k): premise: the GD page's Reset all")
            for a in gdRight {
                XCTAssertLessThanOrEqual(a.drawn.maxX, toRight + 0.5,
                                         "★ \(k): the Generative Design panel's '\(a.name)' \(a.drawn.integral) ends where Topology's do (\(toRight))")
            }
            let starts = gdAll.filter { a in CarveSettings.startsRange.contains { a.name == "segment-\($0)" } }
            XCTAssertEqual(starts.count, CarveSettings.startsRange.count, "\(k): premise: Starts to try's segments report theirs (\(gdAll.map(\.name)))")
            print("TOUCH44 starts \(k): \(starts.map { "\($0.name) drawn \($0.drawn.size) -> touch \($0.touch.size)" })")
            let gdBoxed = fingers(gdAll, k)
            print("TOUCH44 held GD \(k): \(gdBoxed.sorted { $0.key < $1.key })")
            if let pic { try shot(g, "gd_\(pic)_panel.png") }   // Starts to try's wider segments, both screens
            assertHeld(gdBoxed, Self.heldBoxedIn(k, generative: true), "\(k) GD")
            for a in starts {   // ★ each of the five a finger on the screen (as narrow as their digit, the middle three took 25)
                XCTAssertGreaterThanOrEqual(min(a.touch.width, a.touch.height), DSTouch.minimum - 0.5,
                                            "★ \(k): Starts to try's '\(a.name)' drawn \(a.drawn.integral) takes \(a.touch.integral)")
            }
        }
    }

    /// The bare state as the app shows it (the re-review's item 4): the link's own screen of a run with no carve yet — its
    /// three weight stops in (TOSampleRun's), not a bare TOSampleScreen(), which the app never shows.
    private func bareScreen() throws -> TOSampleScreen {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("tosample-bare-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: root) }
        let s = TOSampleLink.screen(TOSampleRun(root: root), settings: nil)
        XCTAssertTrue(s.bare, "premise: no carve yet")
        XCTAssertEqual(s.weightStops.map(\.grams), TOSampleStops.weightGrams, "premise: the link's bare screen has the weight stops")
        return s
    }

    // MARK: 1d. Soft floor waits for a design box

    /// ★ His 12-13 ruling (28 b): with no design box the Soft floor row is greyed out and can't be turned on; with a box it
    /// turns on and the run's job says so; removing the box turns it off — greyed again, and off in the job. A real click on
    /// its On each time. RED before: the row followed only the engine's switch, and the job took it with no box.
    func testSoftFloorWaitsForADesignBox() async throws {
        let was = CarveSettings.softFloorInThisBuild
        CarveSettings.softFloorInThisBuild = true   // (this build's engine switch; the box rule is what is tested)
        defer { CarveSettings.softFloorInThisBuild = was }
        let h = try setupPage(AppBuildHost.landscape13)
        let (app, p) = try XCTUnwrap(fixture)
        func clickOn() throws {
            let row = try h.onScreen("toSettingsControl-softFloor", "Soft floor's Off │ On")
            h.click(CGPoint(x: row.minX + row.width * 0.75, y: row.midY), settle: 0.6)   // its On
        }
        func jobSays() throws -> Bool? {
            let req = try XCTUnwrap(app.makeRunRequest(lattice: false), "the run's request")
            let job = try CarveJob.job(req, settings: p.carve, run: "test")
            return (job["carve"] as? [String: Any])?["soft_floor"] as? Bool
        }
        XCTAssertFalse(p.designBox.isActive, "premise: no design box")
        try clickOn()
        XCTAssertFalse(p.carve.softFloor, "★ no design box: Soft floor can't be turned on")
        p.designBox.box = DesignBoxBounds(min: SIMD3<Float>(-200, -200, -200), max: SIMD3<Float>(200, 200, 200))
        h.pump(0.5)
        try clickOn()
        XCTAssertTrue(p.carve.softFloor, "★ a design box: Soft floor turns on")
        XCTAssertEqual(try jobSays(), true, "★ and the run's job says so")
        p.designBox.box = nil
        h.pump(0.5)
        XCTAssertFalse(p.carve.softFloor, "★ the box removed: Soft floor goes off")
        XCTAssertNil(try jobSays(), "★ off in the job")
        try clickOn()
        XCTAssertFalse(p.carve.softFloor, "★ greyed out again: can't be turned on")
        // a project saved with it on and no box (one from before this rule): the job still never says it
        p.carve.softFloor = true
        XCTAssertNil(try jobSays(), "★ never in the job without a design box")
    }

    // MARK: 1c. where the model is framed

    /// ★ The re-review of 205e03a8 (item 1): the area the model is framed in clears the Settings panel, the words and the stop
    /// rows on the 13-inch and the 11-inch, wide and upright. Upright it was the wide one, capped at 60 % across and 50 % down:
    /// it ran over the panel’s lower part and the words, and the bracket’s arm was cut at the panel’s edge. The
    /// camera frames that area. Needs no saved run (the bare bracket).
    func testTheModelIsFramedClearOfThePanelAndTheWordsOnEveryScreen() async throws {
        for size in [AppBuildHost.landscape13, AppBuildHost.landscape11, AppBuildHost.portrait13, AppBuildHost.portrait11] {
            let h = try setupPage(size)
            await feed(h, try bareScreen())
            let what = "\(Int(size.width))x\(Int(size.height))"
            let panel = try h.onScreen("toSettingsPanel", "\(what): the Settings panel")
            let words = try h.onScreen("toSampleWords", "\(what): the words")
            let stops = try h.onScreen("toSampleStopsMargin", "\(what): the stop rows")
            XCTAssertEqual(panel.minY, PageChrome.panelTop * ChromeScale.of(size), accuracy: 1,
                           "premise: the page's points are the window's (the panel under the tab row, at the chrome's scale)")
            let area = TOSampleScene.modelArea(size, TOSampleViewState.shared.place, full: false)
            print("FRAME \(what): model \(area.integral); panel \(panel.integral), words \(words.integral), stops \(stops.integral)")
            for (n, f) in [("the panel", panel), ("the words", words), ("the stop rows", stops)] {
                XCTAssertFalse(area.insetBy(dx: 0.5, dy: 0.5).intersects(f), "★ \(what): the model's area \(area.integral) runs over \(n) \(f.integral)")
            }
            XCTAssertGreaterThan(area.width, size.width * 0.3, "★ \(what): large (\(area.integral))")
            XCTAssertGreaterThan(area.height, size.height * 0.3, "★ \(what): large (\(area.integral))")
            // the camera frames that area
            let r = try XCTUnwrap(TOSampleCamera.shared.camera.frameRegion, "\(what): the sample's camera has a frame region")
            let want = SIMD4<Float>(Float(area.minX / size.width), Float(area.minY / size.height),
                                    Float(area.maxX / size.width), Float(area.maxY / size.height))
            XCTAssertLessThan((0 ..< 4).map { abs(r[$0] - want[$0]) }.max() ?? 1, 0.002, "★ \(what): the camera frames \(r), the area is \(want)")
        }
    }

    /// The open menu's window, in the page's space (top-left origin).
    static func menuWindowFrame(_ h: AppBuildHost) -> CGRect? {
        let screen: CGRect
        if let w = NSApp.windows.first(where: { $0 !== h.window && $0.isVisible && $0.className.contains("Menu") }) {
            screen = w.frame
        } else {
            guard let info = CGWindowListCopyWindowInfo([.optionAll], kCGNullWindowID) as? [[String: Any]],
                  let w = info.first(where: { ($0[kCGWindowOwnerPID as String] as? Int32) == getpid()
                    && ($0[kCGWindowLayer as String] as? Int) == Int(CGWindowLevelForKey(.popUpMenuWindow)) }),
                  let d = w[kCGWindowBounds as String] as? NSDictionary,
                  let r = CGRect(dictionaryRepresentation: d as CFDictionary) else { return nil }
            let top = NSScreen.screens.first?.frame.maxY ?? 0   // Quartz is top-left on the main display; AppKit bottom-left
            screen = CGRect(x: r.minX, y: top - r.maxY, width: r.width, height: r.height)
        }
        let base = h.window.convertFromScreen(screen)
        return CGRect(x: base.minX, y: h.size.height - base.maxY, width: base.width, height: base.height)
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
        let h = try setupPage(AppBuildHost.landscape13, margin: 4.0)
        let s = try Self.screen([frames], drawn: Self.drawn(frames), user: 4.0)
        guard case .tooHigh(_, _, let x, _) = s.goal(.margin(4.0), version: 0) else {
            return XCTFail("premise: 400 % is more than the start holds (\(s.goal(.margin(4.0), version: 0)))")
        }
        await feed(h, s)
        XCTAssertEqual(AppPopups.shared.current?.title, "Your part needs strengthening")
        XCTAssertEqual(AppPopups.shared.current?.text, TOSampleWords.tooHighText(holds: x, margin: 4.0))
        try shot(h, "to_13_too_high.png")
    }

    // MARK: 3b. the step past his stop (his 12-13 ruling 30)

    /// ★ His 12-13 ruling (30), option (a): while the live carve shows the step past his stop that fails his margin, the
    /// model is greyed and "Fails your margin" stands on the sample's own numbers line, after "needs"; nothing on the panel,
    /// no bottom note. When it glides back to his stop, both go. Pictures on the 13-inch and the 11-inch.
    func testAStepPastHisStopIsGreyedAndSaysItFails() async throws {
        guard let frames = Self.toFrames else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        for (size, name) in [(AppBuildHost.landscape13, "13"), (AppBuildHost.landscape11, "11")] {
            let h = try setupPage(size)
            var s = try Self.screen([frames], drawn: Self.drawn(frames), carving: true)
            s.goals[.margin(1.5)] = [.onItsWay]   // the carve has gone past where his stop lands; that shape not called yet
            await feed(h, s)
            let p = TOSamplePlayer.shared
            let x = try XCTUnwrap(p.numbers(0).holds)
            XCTAssertLessThan(x, 1.5, "premise: the newest step fails his 150 % (\(x))")
            XCTAssertEqual(p.shapes.failing, [0], "★ \(name)\": its model is greyed")
            let note = try h.onScreen("toSampleFails-0", "★ \(name)\": Fails your margin")
            let line = try h.onScreen("toSampleNumbers-0", "the numbers line")
            let panel = try h.onScreen("toSettingsPanel", "the panel")
            XCTAssertLessThan(note.minY - line.minY, 0.4 * line.height, "★ \(name)\": on the Holds line (\(note.integral) in \(line.integral))")
            XCTAssertGreaterThan(note.minX, line.minX + 0.4 * line.width, "★ \(name)\": after needs (\(note.integral) in \(line.integral))")
            XCTAssertFalse(note.intersects(panel), "★ nothing on the panel")
            try shot(h, "to_\(name)_fails.png")
            // his stop's shape is called: the sample glides back to it, and the grey and the note go
            await feed(h, try Self.screen([frames], drawn: Self.drawn(frames)))
            let y = try XCTUnwrap(p.numbers(0).holds)
            XCTAssertGreaterThanOrEqual(y, 1.5, "premise: his stop holds his margin (\(y))")
            XCTAssertEqual(p.shapes.failing, [], "★ \(name)\": back on his stop, no grey")
            XCTAssertNil(h.frames.all["toSampleFails-0"], "★ \(name)\": and no note")
        }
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

    // MARK: 5. upright

    /// ★ The re-review of 205e03a8 (item 1): upright pictures — Topology on the 13-inch and the 11-inch (the model beside the
    /// panel, clear of it and of the words), Generative Design on the 11-inch (the versions above the stop rows; the upright
    /// layout is his to rule).
    func testPicturesUpright() async throws {
        guard let frames = Self.toFrames else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        for (size, name) in [(AppBuildHost.portrait13, "to_13_upright.png"), (AppBuildHost.portrait11, "to_11_upright.png")] {
            let h = try setupPage(size)
            await feed(h, try Self.screen([frames], drawn: Self.drawn(frames)))
            let area = TOSampleScene.modelArea(size, TOSampleViewState.shared.place, full: false)
            for k in ["toSettingsPanel", "toSampleWords"] {
                let f = try h.onScreen(k, k)
                XCTAssertFalse(area.insetBy(dx: 0.5, dy: 0.5).intersects(f), "★ \(name): the model's area \(area.integral) clears \(k) \(f.integral)")
            }
            print("FRAME \(name): model \(area.integral)")
            try shot(h, name)
        }
        guard let gd = Self.gdFrames else { throw XCTSkip("TOSAMPLE_GD_RUN not set") }
        let h = try setupPage(AppBuildHost.portrait11, generative: true)
        await feed(h, try Self.screen(gd, drawn: Self.drawn(gd[0])))
        let stops = try h.onScreen("toSampleStopsMargin", "the stop rows")
        for i in gd.indices {
            let v = try h.onScreen("toSampleVersion-\(i)", "Version \(i + 1)'s panel")
            print("FRAME gd_11_upright: version \(i + 1) \(v.integral), stop rows \(stops.integral)")
            XCTAssertLessThanOrEqual(v.maxY, stops.minY + 0.5, "★ Version \(i + 1) \(v.integral) stays above the stop rows \(stops.integral)")
        }
        try shot(h, "gd_11_upright.png", views: gd.count)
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
        // ★ the re-review of b429705d (item 2): each panel draws ITS version's shape, and a carve's — never the drawn part
        // standing in while that version's frames are unread (gd_11_upright went to him with b and c bare)
        let p = TOSamplePlayer.shared
        let shown = all.filter { $0.1.mesh.map { mine.contains($0.signature.contentHash) } == true }
            .map { ($0.0.convert($0.0.bounds, to: h.view), $0.1) }
            .sorted { ($0.0.minY, $0.0.minX) < ($1.0.minY, $1.0.minX) }
        XCTAssertEqual(shown.count, views, "★ \(name): one view per version")
        if views > 1 {
            for (i, v) in shown.enumerated() {
                XCTAssertEqual(v.1.mesh?.signature.contentHash, p.shapes.meshes[i]?.signature.contentHash,
                               "★ \(name): panel \(ResultMark.letter(i)) draws version \(ResultMark.letter(i))'s own shape")
            }
        }
        if !p.screen.bare {
            for i in p.screen.reels.indices where p.screen.reels[i].frameCount > 0 {   // (one with no frame yet: the drawn part)
                XCTAssertGreaterThanOrEqual(p.positions.indices.contains(i) ? p.positions[i] : -1, 0,
                                            "★ \(name): version \(ResultMark.letter(i)) shows its carve, not the drawn part alone (its frames read)")
            }
        }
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
