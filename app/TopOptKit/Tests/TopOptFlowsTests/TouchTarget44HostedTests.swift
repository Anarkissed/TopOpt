// TouchTarget44HostedTests — his ruling 12-11 ("Agreed", app-wide): every tappable control takes an invisible touch area of
// at least 44 × 44 pt; the look never changes by a pixel; where two controls sit closer than 44 pt they split the gap.
//
// ONE test, on the 11″ iPad screen (1180 × 820), on a busy page: Topology Setup with its corner's Settings panel open (B10's
// Structural lookalike, B10SweepHostedTests). A hosted test builds no SwiftUI accessibility tree, so the shared wrapper
// reports each target's final touch rect (DSTouchAreaKey, only while DSTouch.recording) and the test reads those:
//   1. every shared target on the page reaches 44 × 44 and holds what it draws (or is boxed in by its neighbours: named);
//   2. no two touch areas overlap (a target drawn inside another — a row's eye in its row — is the inner one's, as before);
//   3. a real click in the grown margin is the control's own, and two neighbours split their gap (a small segmented control,
//      a switch and a setting's menu, at the same 11″ size);
//   4. the page draws the same pixels with the touch areas as without them (the before and after pictures; with
//      APP_BUILD_SHOT_DIR set, both are written, and a third with the touch areas drawn over the page).
// It sees the targets the shared parts wrap (DSTouchTarget); the page's own controls report nothing yet (the builder's TODO
// list). Two more cases from the independent review: a presented sheet splits its gaps in its own space (B1), and a panel's
// "N more" cue never takes the taps of the row its fold cuts (B2).
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
import TopOptDesign
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class TouchTarget44HostedTests: XCTestCase {
    final class Areas { var all: [UUID: DSTouchArea] = [:] }

    /// The page as the app mounts it under RootView's `.dsTouchSpace()`, its targets' areas collected.
    private func host<V: View>(_ page: V, _ areas: Areas) -> AppBuildHost {
        AppBuildHost(page.dsTouchSpace().onPreferenceChange(DSTouchAreaKey.self) { areas.all = $0 },
                     size: AppBuildHost.landscape11, test: self)
    }

    /// Topology Setup on the Structural lookalike (B10's route), its Settings panel open.
    private func busyPage(_ areas: Areas) throws -> AppBuildHost {
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        p.lattice.chooseLatticeType(.structural)
        p.run.restoreOutcome(AppBuildFixtures.outcome())
        let h = host(WorkspacePlaceholder(model: r.app, project: p), areas)
        h.pump(3)
        try h.tap("setupChip", "Settings", settle: 1.5)
        _ = try h.onScreen("settingsPanel", "the Settings panel")
        return h
    }

    private func bitmap(_ h: AppBuildHost) throws -> NSBitmapImageRep {
        h.view.layoutSubtreeIfNeeded()
        let rep = try XCTUnwrap(h.view.bitmapImageRepForCachingDisplay(in: h.view.bounds))
        h.view.cacheDisplay(in: h.view.bounds, to: rep)
        return rep
    }

    func testEveryTargetOnTheElevenInchScreenIsAFingerAndTheLookIsUnchanged() throws {
        DSTouch.recording = true
        defer { DSTouch.recording = false; DSTouch.showsAreas = false; DSTouch.controlOff = false }

        // 1 + 2: the busy page's shared targets
        let areas = Areas()
        let h = try busyPage(areas)
        h.pump(0.5)
        let all = areas.all.values.filter { $0.drawn.width > 0.5 && $0.drawn.height > 0.5 }
            .sorted { ($0.drawn.minY, $0.drawn.minX, $0.name) < ($1.drawn.minY, $1.drawn.minX, $1.name) }
        XCTAssertGreaterThanOrEqual(all.count, 12, "premise: the busy page's shared targets report (\(all.map(\.name)))")
        for k in ["setupChip", "settingsPanelHeader"] {
            XCTAssertTrue(all.contains { $0.name == k }, "premise: '\(k)' reports its touch area (\(all.map(\.name)))")
        }
        // A target under 44 pt is held to one case only: BOXED IN, its short axis between two neighbours whose touch areas it
        // meets on both sides (it took all of each gap the split allows; more would overlap). Those are a page's own fix,
        // held for him, and named here so a new one fails. ★ His 12-12 (10a): none — Settings › Units' segments (kg │ lb │ N)
        // are drawn wider, so "lb" takes a full 44 pt tap.
        let heldBoxedIn: Set<String> = []
        var boxedIn: Set<String> = []
        // (a target its scroll body cuts is partly scrolled out: a scroll brings it whole; one under a pop-up or drawer does
        // not count while it is covered)
        for a in all where !a.cut && !a.covered {
            let near = all.filter { $0 != a && $0.drawn.insetBy(dx: -DSTouch.minimum, dy: -DSTouch.minimum).intersects(a.drawn) }
            let what = "'\(a.name)' drawn \(a.drawn.integral), touch \(a.touch), beside \(near.map { "\($0.name) \($0.drawn.integral)" })"
            XCTAssertTrue(a.touch.insetBy(dx: -0.5, dy: -0.5).contains(a.drawn), "★ \(what): its touch area drops some of it")
            func meets(_ edge: (DSTouchArea) -> Bool) -> Bool { near.contains(where: edge) }
            let shortW = a.touch.width < DSTouch.minimum - 0.5, shortH = a.touch.height < DSTouch.minimum - 0.5
            if shortW {
                let boxed = meets { abs($0.touch.maxX - a.touch.minX) < 0.6 && $0.touch.maxY > a.touch.minY && $0.touch.minY < a.touch.maxY }
                    && meets { abs($0.touch.minX - a.touch.maxX) < 0.6 && $0.touch.maxY > a.touch.minY && $0.touch.minY < a.touch.maxY }
                XCTAssertTrue(boxed, "★ \(what): its touch area is \(a.touch.width) wide, with room to grow")
                if boxed { boxedIn.insert(a.name) }
            }
            if shortH {
                let boxed = meets { abs($0.touch.maxY - a.touch.minY) < 0.6 && $0.touch.maxX > a.touch.minX && $0.touch.minX < a.touch.maxX }
                    && meets { abs($0.touch.minY - a.touch.maxY) < 0.6 && $0.touch.maxX > a.touch.minX && $0.touch.minX < a.touch.maxX }
                XCTAssertTrue(boxed, "★ \(what): its touch area is \(a.touch.height) tall, with room to grow")
                if boxed { boxedIn.insert(a.name) }
            }
        }
        XCTAssertEqual(boxedIn, heldBoxedIn, "★ the targets boxed in under 44 pt (a page's own fix, held for him) changed")
        for (i, a) in all.enumerated() {
            for b in all[(i + 1)...] {
                let inside = a.drawn.insetBy(dx: -0.5, dy: -0.5).contains(b.drawn) || b.drawn.insetBy(dx: -0.5, dy: -0.5).contains(a.drawn)
                let drawnApart = !a.drawn.insetBy(dx: 0.5, dy: 0.5).intersects(b.drawn.insetBy(dx: 0.5, dy: 0.5))
                guard drawnApart, !inside else { continue }
                XCTAssertFalse(a.touch.insetBy(dx: 0.5, dy: 0.5).intersects(b.touch.insetBy(dx: 0.5, dy: 0.5)),
                               "★ '\(a.name)' \(a.touch.integral) and '\(b.name)' \(b.touch.integral) overlap: the gap is not split")
            }
        }
        let grown = all.filter { $0.touch.width > $0.drawn.width + 0.5 || $0.touch.height > $0.drawn.height + 0.5 }
        print("TOUCH44 busy page: \(all.count) targets \(all.map(\.name)); \(grown.count) grown: \(grown.map { "\($0.name) \($0.drawn.size) → \($0.touch.size)" }); boxed in: \(boxedIn.sorted())")

        // 4: the same pixels with the touch areas as without them (before: no growth anywhere, as before the ruling)
        let after = try bitmap(h)
        try h.picture("touch44-after.png")
        DSTouch.controlOff = true
        let beforeHost = try busyPage(Areas())
        beforeHost.pump(0.5)
        let before = try bitmap(beforeHost)
        try beforeHost.picture("touch44-before.png")
        DSTouch.controlOff = false
        XCTAssertEqual(before.pixelsWide, after.pixelsWide); XCTAssertEqual(before.pixelsHigh, after.pixelsHigh)
        var differ = 0
        if let b0 = before.bitmapData, let a0 = after.bitmapData, before.bytesPerPlane == after.bytesPerPlane {
            for i in 0..<after.bytesPerPlane where b0[i] != a0[i] { differ += 1 }
        } else { XCTFail("the two pictures could not be read") }
        XCTAssertEqual(differ, 0, "★ the touch areas changed \(differ) bytes of the page's picture: the look must not change")
        if ProcessInfo.processInfo.environment["APP_BUILD_SHOT_DIR"] != nil {
            DSTouch.showsAreas = true
            let overlay = try busyPage(Areas())
            overlay.pump(0.5)
            try overlay.picture("touch44-areas.png")
            DSTouch.showsAreas = false
        }

        // 3: a real click in the grown margin is the control's own; two neighbours split their gap
        final class Picked { var unit = "kg"; var on = false; var mode = "On" }
        let picked = Picked()
        struct Probe: View {
            let picked: Picked
            @State private var unit = "kg"
            @State private var on = false
            var body: some View {
                VStack(spacing: 60) {
                    SegmentedGlass([.init("kg", "kg"), .init("lb", "lb")],
                                   selection: Binding(get: { unit }, set: { unit = $0; picked.unit = $0 }), small: true)
                    GlassToggle(isOn: on) { on.toggle(); picked.on = on }
                    SettingRow(key: "probeMenu", id: "probeMenu", label: "Mode", value: picked.mode) {
                        Button("On") { picked.mode = "On" }
                        Button("Off") { picked.mode = "Off" }
                    }
                    .fixedSize()
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(DS.Color.background.color)
            }
        }
        let probeAreas = Areas()
        let ph = host(Probe(picked: picked), probeAreas)
        ph.pump(1)
        let kg = try XCTUnwrap(probeAreas.all.values.first { $0.name == "segment-kg" }, "the kg segment reports")
        let lb = try XCTUnwrap(probeAreas.all.values.first { $0.name == "segment-lb" }, "the lb segment reports")
        let sw = try XCTUnwrap(probeAreas.all.values.first { $0.name == "glassToggle" }, "the switch reports")
        XCTAssertLessThan(kg.drawn.height, 44, "premise: a small segment is drawn under 44 pt tall")
        XCTAssertGreaterThan(lb.drawn.minX, kg.drawn.maxX + 0.5, "premise: the two segments sit apart")
        // lb, 5 pt below what it draws: its own
        ph.click(CGPoint(x: lb.drawn.midX, y: lb.drawn.maxY + 5), settle: 0.4)
        XCTAssertEqual(picked.unit, "lb", "★ a tap 5 pt below the lb segment is not its own (touch \(lb.touch), drawn \(lb.drawn))")
        // the gap between them (drawn by neither): kg's half, then lb's half (a quarter point inside each drawn edge's side,
        // clear of the frames' rounding to the screen's half points)
        XCTAssertGreaterThanOrEqual(lb.drawn.minX - kg.drawn.maxX, 1.5, "premise: a gap of about 2 pt")
        ph.click(CGPoint(x: kg.drawn.maxX + 0.25, y: kg.drawn.midY), settle: 0.4)
        XCTAssertEqual(picked.unit, "kg", "★ kg's half of the gap is not kg's (kg \(kg.touch), lb \(lb.touch))")
        ph.click(CGPoint(x: lb.drawn.minX - 0.25, y: lb.drawn.midY), settle: 0.4)
        XCTAssertEqual(picked.unit, "lb", "★ lb's half of the gap is not lb's (kg \(kg.touch), lb \(lb.touch))")
        XCTAssertFalse(kg.touch.insetBy(dx: 0.1, dy: 0.1).intersects(lb.touch.insetBy(dx: 0.1, dy: 0.1)), "the two never overlap")
        // the switch's 31 pt track, 6 pt above it
        XCTAssertLessThan(sw.drawn.height, 44, "premise: the switch is drawn under 44 pt tall")
        ph.click(CGPoint(x: sw.drawn.midX, y: sw.drawn.minY - 6), settle: 0.4)
        XCTAssertTrue(picked.on, "★ a tap 6 pt above the switch is not its own (touch \(sw.touch), drawn \(sw.drawn))")
        // a setting's menu (a Menu, not a Button), 4 pt left of what it draws: its own menu opens, and its pick lands
        let menu = try XCTUnwrap(probeAreas.all.values.first { $0.name == "probeMenu" }, "the setting's menu reports")
        XCTAssertLessThan(menu.drawn.width, 44, "premise: the menu's value is drawn under 44 pt wide")
        XCTAssertGreaterThanOrEqual(menu.drawn.minX - menu.touch.minX, 4.5, "premise: its touch area reaches 4 pt left of it")
        let offered = menuOffered(ph, at: CGPoint(x: menu.drawn.minX - 4, y: menu.drawn.midY), pick: "Off")
        XCTAssertEqual(offered, ["On", "Off"], "★ a tap 4 pt left of the menu does not open it (touch \(menu.touch), drawn \(menu.drawn))")
        XCTAssertEqual(picked.mode, "Off", "the menu's pick lands")
        for a in probeAreas.all.values {
            XCTAssertGreaterThanOrEqual(min(a.touch.width, a.touch.height), DSTouch.minimum - 0.5, "★ '\(a.name)': \(a.touch.size)")
        }
    }

    /// A real click at `p` that opens a native menu: its titles, and `pick` chosen while it tracks (AppBuildHost.pickFromMenu's
    /// way). Empty when no menu opened.
    private func menuOffered(_ h: AppBuildHost, at p: CGPoint, pick: String) -> [String] {
        var offered: [String] = []
        let obs = NotificationCenter.default.addObserver(forName: NSMenu.didBeginTrackingNotification, object: nil, queue: nil) { n in
            guard let m = n.object as? NSMenu else { return }
            RunLoop.main.perform(inModes: [.eventTracking, .default, .modalPanel]) {
                offered = m.items.map(\.title)
                m.cancelTracking()
                if let i = m.items.firstIndex(where: { $0.title == pick }) { m.performActionForItem(at: i) }
            }
        }
        defer { NotificationCenter.default.removeObserver(obs) }
        h.click(p, settle: 2)
        return offered
    }

    // MARK: B1 — a presented sheet splits its gaps in its own space; with no space, no growth

    /// Library › Settings, as its sheet presents it (LibraryViews: `AppSettingsView(…).dsTouchSpace()`): Units, kg │ lb │ N,
    /// 2 pt apart. Without the root's space a target used to grow evenly on its own, so kg's area ran 4.5 pt into lb's.
    func testTheLibrarySettingsSheetSplitsItsUnitsAndNothingGrowsWithoutASpace() throws {
        DSTouch.recording = true
        defer { DSTouch.recording = false }
        let suite = "TouchTarget44HostedTests-\(UUID().uuidString)"
        defer { UserDefaults().removePersistentDomain(forName: suite) }
        let d = try XCTUnwrap(UserDefaults(suiteName: suite))
        let settings = AppSettings(defaults: d)
        func sheet() -> some View {
            ZStack {
                DS.Color.background.color.ignoresSafeArea()
                AppSettingsView(settings: settings, projection: ViewProjection(defaults: d), compute: ComputeLocationModel(defaults: d),
                                storage: {}, done: {})
                    .frame(width: 600)
            }
        }
        // no space: nothing grows, so nothing can overlap
        let bare = Areas()
        let hb = AppBuildHost(sheet().onPreferenceChange(DSTouchAreaKey.self) { bare.all = $0 }, size: AppBuildHost.landscape11, test: self)
        hb.pump(1.5)
        XCTAssertFalse(bare.all.isEmpty, "premise: the sheet's shared targets report")
        for a in bare.all.values {
            XCTAssertEqual(a.touch, a.drawn, "★ '\(a.name)' grew with no space above it")
        }
        // its own space, as presented
        let areas = Areas()
        let h = AppBuildHost(sheet().dsTouchSpace().onPreferenceChange(DSTouchAreaKey.self) { areas.all = $0 },
                             size: AppBuildHost.landscape11, test: self)
        h.pump(1.5)
        let units = WeightUnit.allCases.map(\.label)
        let segs = try units.map { u in try XCTUnwrap(areas.all.values.first { $0.name == "segment-\(u)" }, "the \(u) segment reports") }
            .sorted { $0.drawn.minX < $1.drawn.minX }
        XCTAssertEqual(segs.count, 3, "premise: kg │ lb │ N")
        for (i, a) in segs.enumerated() {
            for b in segs[(i + 1)...] {
                XCTAssertFalse(a.touch.insetBy(dx: 0.25, dy: 0.25).intersects(b.touch.insetBy(dx: 0.25, dy: 0.25)),
                               "★ '\(a.name)' \(a.touch) and '\(b.name)' \(b.touch) overlap in the sheet")
            }
        }
        // real clicks half a point inside each drawn edge pick the segment drawn there
        func pick(_ x: CGFloat, _ a: DSTouchArea, _ what: String) {
            h.click(CGPoint(x: x, y: a.drawn.midY), settle: 0.4)
            XCTAssertEqual(settings.units.label, String(a.name.dropFirst("segment-".count)), "★ \(what) picks another segment")
        }
        pick(segs[1].drawn.minX + 0.5, segs[1], "lb's left edge")
        pick(segs[0].drawn.maxX - 0.5, segs[0], "kg's right edge")
        pick(segs[1].drawn.maxX - 0.5, segs[1], "lb's right edge")
        pick(segs[2].drawn.minX + 0.5, segs[2], "N's left edge")
        pick(segs[0].drawn.minX + 0.5, segs[0], "kg's left edge")
    }

    // MARK: B2 — the "N more" cue and the row its fold cuts

    /// A DSPanel of 48 pt rows whose fold cuts a row so v pt of it show (v = 12, 20, 30): the cue never reaches up into that
    /// row, no two areas overlap, and a click on the row's shown part (1 pt above the fold, and its middle) is the row's.
    func testAPanelsMoreCueNeverTakesTheTapsOfTheRowItsFoldCuts() throws {
        DSTouch.recording = true
        defer { DSTouch.recording = false }
        final class Taps { var n: [Int: Int] = [:] }
        for v: CGFloat in [12, 20, 30] {
            let taps = Taps()
            let areas = Areas()
            // (a panel with no footer: its body is maxHeight − 48 (header) − 28 (cue); two whole rows, then v pt of the third)
            let panel = DSPanel(key: "probePanel", title: "Probe", maxHeight: 76 + 2 * DSParts.rowHeight + v, open: .constant(true)) {
                ForEach(0..<6, id: \.self) { i in
                    DSRow(.group, key: "probeRow\(i)", name: "Row \(i)", tap: { taps.n[i, default: 0] += 1 })
                }
            }
            let h = host(VStack { panel; Spacer() }.padding(40).frame(maxWidth: .infinity, alignment: .leading)
                            .background(DS.Color.background.color), areas)
            h.pump(1.2)
            let cut = try XCTUnwrap(areas.all.values.first { $0.name == "probeRow2" }, "v \(v): the cut row reports its shown part")
            let cue = try XCTUnwrap(areas.all.values.first { $0.name == "probePanelMore" }, "v \(v): the cue reports")
            XCTAssertTrue(cut.cut, "v \(v): premise: the fold cuts row 2")
            XCTAssertEqual(cut.drawn.height, v, accuracy: 0.6, "v \(v): premise: \(v) pt of it show")
            let fold = cut.drawn.maxY
            XCTAssertEqual(cue.drawn.minY, fold, accuracy: 0.6, "v \(v): premise: the cue sits on the fold")
            XCTAssertNil(areas.all.values.first { $0.name == "probeRow4" }, "v \(v): a row scrolled out reports nothing")
            XCTAssertGreaterThanOrEqual(cue.touch.minY, fold - 0.5, "★ v \(v): the cue reaches up into the cut row (\(cue.touch))")
            let all = Array(areas.all.values)
            for (i, a) in all.enumerated() {
                for b in all[(i + 1)...] {
                    XCTAssertFalse(a.touch.insetBy(dx: 0.5, dy: 0.5).intersects(b.touch.insetBy(dx: 0.5, dy: 0.5)),
                                   "★ v \(v): '\(a.name)' \(a.touch) and '\(b.name)' \(b.touch) overlap")
                }
            }
            h.click(CGPoint(x: cut.drawn.midX, y: fold - 1), settle: 0.5)
            XCTAssertEqual(taps.n[2], 1, "★ v \(v): a click 1 pt above the fold is not the cut row's (taps \(taps.n))")
            h.click(CGPoint(x: cut.drawn.midX, y: fold - v / 2), settle: 0.5)
            XCTAssertEqual(taps.n[2], 2, "★ v \(v): a click on the middle of its shown part is not the cut row's (taps \(taps.n))")
        }
    }
}
#endif
