// TOSampleStage.swift — ★ release 30, the live TO Setup sample on Topology's Setup page (Builder B; plan 2, his yes 12-12).
//
// Plan 2, piece by piece (agent-scratch/organic1/r30/sample-plan/v2/plan2.md):
//   • no panel behind the sample (his ruling 1): the app's 3D view fills the page — its backdrop, the floor grid, the soft
//     shadow — and the model is framed, large, in the space right of the Settings panel;
//   • every control floats and is one the app already has (ruling 2): the stop rows are the segmented control's track, Refresh
//     is the Lattice page's Refresh tile, Marks and Full screen are view buttons under the cube, the (i) is the app's one (i)
//     and its card the app's one centred card;
//   • top left of the model's space: "Sample bracket", the (i) and "Why it's set this way"; the numbers; while it carves,
//     "Carving your sample" and the app's thin bar. Bottom left: the two stop rows. Bottom right: Refresh;
//   • Generative Design: one panel per version, drawn like Results' Compare, between the words and the stop rows; one camera
//     turns them all;
//   • Full screen (ruling 3): the Settings panel and the top-left block go; the sample, its words, the stop rows, Refresh and
//     the view corner stay;
//   • the page — the Settings panel and the sample together — is laid out once at the 13-inch size and scaled evenly as one
//     piece (his same-ratios rule, CarveResultsScreen's method; TOSettingsPage does it), every touch area still 44 pt on the
//     screen (DSTouchTarget under `dsTouchScale`). ★ His 12-13 ruling (31 b): the workspace's top-left block, tab row and
//     view cube are drawn at the page's scale too (at most 1; their buttons grow invisibly to 44 pt), and the sample's view
//     buttons, which hang under the cube, at the cube's.
import SwiftUI
import ImageIO
import simd
import TopOptDesign
import TopOptKit

/// The page's one layout, at the 13-inch size (plan 2 section 6): every other screen draws it scaled evenly.
enum TOSampleLayout {
    static let reference = CGSize(width: 1376, height: 1032)
    /// The page's scale on a screen: the 13-inch's, held the same way up (a portrait screen against the 13-inch in portrait).
    static func scale(_ size: CGSize) -> CGFloat {
        guard size.width > 0, size.height > 0 else { return 1 }
        let r = size.width >= size.height ? reference : CGSize(width: reference.height, height: reference.width)
        return min(size.width / r.width, size.height / r.height)
    }
    /// The words' block: its top, level with the panel's top.
    static var blockTop: CGFloat { PageChrome.panelTop + 4 }
    /// Full screen: the words start where the top-left block was.
    static let fullScreenTop: CGFloat = 24
    /// The stop rows' segment: drawn 96 × 39 (plan 2 section 6: 76 × 32 on the 11-inch), the words 14 pt.
    static let segmentHeight: CGFloat = 39
    static let segmentMinWidth: CGFloat = 96
    /// The bar under "Carving your sample".
    static let barWidth: CGFloat = 280
    /// The words' block at the top (title row, the numbers, "Carving your sample" and its bar): the model starts under it.
    static let wordsHeight: CGFloat = 132
    /// The view buttons: 40 pt glass circles (the workspace's viewModeButton), under the cube.
    static let viewButton: CGFloat = 40
}

// MARK: - the stage

/// The sample's words and controls, floating over its 3D view(s) (drawn under the page by TOSampleScene). The only view that
/// observes the player, so only it redraws while the sample moves (review 2).
struct TOSampleStage: View {
    @ObservedObject var player: TOSamplePlayer
    /// Where the page's own column ends (the Settings panel's right edge, in the page's 13-inch points); 0 in full screen.
    let left: CGFloat
    /// The words' top (the panel's top; the top-left block's in full screen).
    let top: CGFloat
    let refresh: () -> Void
    /// The page's scale (TOSampleLayout.scale) and its size in 13-inch points.
    let k: CGFloat
    let page: CGSize

    private var state: TOSampleScreen { player.screen }
    private var generative: Bool { state.reels.count > 1 }
    /// ★ Release 30 (his 12-13 ruling 31 b): the workspace's chrome scale — the view cube is drawn at it, so what hangs under
    /// the cube is placed and sized by it (c / k in the page's points: 1 on the 13-inch and the 11-inch)
    @Environment(\.chromeScale) private var chromeK

    var body: some View {
        ZStack(alignment: .topLeading) {
            words
                .padding(.leading, left + DS.Space.l).padding(.top, top)
            if generative { versions }
            stopRows
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomLeading)
                .padding(.leading, left + DS.Space.l).padding(.bottom, PageChrome.edge)
            TOSampleRefreshTile(outOfDate: state.outOfDate, action: refresh)
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomTrailing)
                .padding(.trailing, PageChrome.edge).padding(.bottom, PageChrome.edge)
            // under the view cube, flush with its glass's right edge as plan 2's m2 draws them, at the cube's own size (the
            // workspace draws the cube unscaled: their size and place divided by the page's scale). ★ The re-review's item 3:
            // they lined up with the cube's FRAME, whose right edge is ~10 pt past the glass the eye sees (gizmoVisualInset);
            // the glass sits on `edge`, as every right-hand control does (PageChrome.gizmoInset)
            TOSampleViewButtons(view: .shared, k: k / chromeK)
                .frame(maxWidth: .infinity, alignment: .trailing)
                .padding(.trailing, PageChrome.edge * chromeK / k)
                .padding(.top, PageChrome.belowGizmo * chromeK / k)
        }
        .frame(width: page.width, height: page.height, alignment: .topLeading)
        .onChange(of: player.tooHigh) { if let t = $0 { Self.sayTooHigh(t) } }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("to-settings-sample")
    }

    // MARK: the words at the top

    private var words: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack(spacing: 0) {
                Text(TOSampleWords.title).font(.system(size: 16, weight: .semibold))
                    .foregroundStyle(DS.Color.textPrimary.color).fixedSize()
                    .padding(.trailing, DS.Space.s)
                TOSampleWhyLink()
            }
            if !generative { numbers(0, big: true) }
            if state.carving {
                // the thin bar: how far the carve is from his own stop (review 10)
                VStack(alignment: .leading, spacing: 8) {
                    Text(TOSampleWords.carving).font(.system(size: 13)).foregroundStyle(DS.Color.textSecondary.color)
                        .said(TOSampleWords.carving)
                    ProgressBar(value: player.progress()).frame(width: TOSampleLayout.barWidth)
                }
                .padding(.top, 10)
                .background(DSParts.publish("toSampleCarving"))
            } else if player.rounding {
                // the selected stop's shape is being finished (review 9); the carve is at his stop, so no bar
                Text(TOSampleWords.rounding).font(.system(size: 13)).foregroundStyle(DS.Color.textSecondary.color)
                    .said(TOSampleWords.rounding)
                    .padding(.top, 10)
                    .background(DSParts.publish("toSampleRounding"))
            }
        }
        .background(DSParts.publish("toSampleWords"))
    }

    /// "Holds 2.92× · needs 1.5×" / "26.7 g printed": the carve Results page's sizes; the strip's in a version's panel.
    @ViewBuilder func numbers(_ i: Int, big: Bool) -> some View {
        let n = player.numbers(i)
        VStack(alignment: .leading, spacing: 2) {
            if let h = n.holds {
                if player.failsMargin(i) {
                    // ★ his 12-13 ruling (30): on the same line, after "needs"; a Generative Design panel too narrow for the
                    // whole line puts it under (Topology's line is never narrowed: it always fits whole)
                    ViewThatFits(in: .horizontal) {
                        HStack(alignment: .firstTextBaseline, spacing: 0) { holdsLine(i, h, big: big); failsNote(i, big: big, dot: true) }
                        VStack(alignment: .leading, spacing: 2) { holdsLine(i, h, big: big); failsNote(i, big: big, dot: false) }
                    }
                } else {
                    holdsLine(i, h, big: big)
                }
            } else {
                Text(" ").font(.system(size: big ? 21 : 17, weight: .bold))
            }
            Text(n.grams.map(TOSampleWords.printed) ?? " ").font(.system(size: big ? 15 : 13))
                .foregroundStyle(DS.Color.textSecondary.color).monospacedDigit()
                .accessibilityIdentifier("to-sample-grams-\(i)")
        }
        .fixedSize(horizontal: big, vertical: true)
        .background(DSParts.publish("toSampleNumbers-\(i)"))
    }

    /// "Holds 1.54× · needs 1.5×".
    private func holdsLine(_ i: Int, _ h: Double, big: Bool) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 0) {
            Text(TOSampleWords.holds(h)).font(.system(size: big ? 21 : 17, weight: .bold))
                .foregroundStyle(DS.Color.textPrimary.color)
                .accessibilityIdentifier("to-sample-holds-\(i)")
            Text(" \u{00B7} " + TOSampleWords.needs(Self.needs(player.selected, userMargin: state.userMargin)))
                .font(.system(size: big ? 19 : 15))
                .foregroundStyle(DS.Color.textSecondary.color)
        }
        .fixedSize()
    }

    /// "Fails your margin", in the app's warning orange: the strengthening pop-ups' icon's token (his 12-13 ruling 21).
    private func failsNote(_ i: Int, big: Bool, dot: Bool) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 0) {
            if dot { Text(" \u{00B7} ").font(.system(size: big ? 19 : 15)).foregroundStyle(DS.Color.textSecondary.color) }
            Text(TOSampleWords.failsMargin).font(.system(size: big ? 19 : 15, weight: .semibold))
                .foregroundStyle(DS.Color.warning.color)
                .accessibilityIdentifier("to-sample-fails-\(i)")
                .background(DSParts.publish("toSampleFails-\(i)"))
        }
        .fixedSize()
    }

    /// The margin "needs" names (plan 2's approved mocks, review 6): a pressed margin stop's own ("Holds 1.82× · needs
    /// 1.75×", m2); otherwise his Safety margin ("needs 1.5×", m3).
    static func needs(_ selected: TOSampleStop?, userMargin: Double) -> Double {
        if case .margin(let m)? = selected { return m }
        return userMargin
    }

    // MARK: the margin no shape can hold (his 12-12, entry 15 (a) and 16)

    static func sayTooHigh(_ t: TOSampleTooHigh) {
        AppPopups.shared.choose(TOSampleWords.tooHighTitle, TOSampleWords.tooHighText(holds: t.holds, margin: t.margin),
                                first: (FailureNoticeWords.close, {}), second: nil, dismiss: nil)
    }

    // MARK: Generative Design's versions (Compare's panels)

    private var versions: some View {
        ZStack(alignment: .topLeading) {
            ForEach(Array(state.reels.indices), id: \.self) { i in
                let r = TOSampleScene.versionRect(i, of: state.reels.count, left: left, top: top, page: page, k: k, c: chromeK)
                TOSampleVersionChrome(title: TOSampleWords.version(i + 1)) { numbers(i, big: false) }
                    .frame(width: r.width, height: r.height)
                    .background(DSParts.publish("toSampleVersion-\(i)"))
                    .offset(x: r.minX, y: r.minY)
            }
        }
    }

    /// The versions' panels sit between the words at the top and the stop rows (plan 2 section 2, picture 3): under the
    /// title row and "Carving your sample" with its bar, and under the view buttons (the last panel runs under their column:
    /// at top + 92 the view buttons sat on Version 3's chip, 12-13 picture gd_13).
    static func versionsTop(_ top: CGFloat, k: CGFloat, c: CGFloat) -> CGFloat { max(top + 92, viewButtonsBottom(k, c: c) + PageChrome.gap) }
    /// ★ The re-review of 205e03a8 (item 1): never under 200 any more — upright the words sit under the panel, low on the page,
    /// and a 200 pt floor ran the versions over the stop rows; they now stop above them (the upright layout is his to rule).
    static func versionsHeight(_ page: CGSize, top: CGFloat, k: CGFloat, c: CGFloat) -> CGFloat {
        max(0, page.height - versionsTop(top, k: k, c: c) - stopRowsHeight - PageChrome.edge - DS.Space.l)
    }
    /// The view buttons' foot, in the page's 13-inch points (they hang under the cube, drawn at the chrome's scale `c` as it
    /// is: the 13-inch's place on the 13-inch and the 11-inch).
    static func viewButtonsBottom(_ k: CGFloat, c: CGFloat) -> CGFloat {
        (PageChrome.gizmoInset + PageChrome.gizmoSize + PageChrome.gap + TOSampleLayout.viewButton) * c / k
    }
    /// The two stop rows' height, their gap included.
    static let stopRowsHeight: CGFloat = 2 * (TOSampleLayout.segmentHeight + 6) + 14

    // MARK: the stop rows

    private var stopRows: some View {
        let margins = state.marginStops
        return Grid(alignment: .leading, horizontalSpacing: DS.Space.l, verticalSpacing: 14) {
            GridRow {
                Text(TOSampleWords.stopAtMargin).font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(DS.Color.textSecondary.color).fixedSize()
                TOSampleStopTrack(stops: margins.map { m in
                    stopItem(.margin(m), label: TOSampleWords.percent(m), own: abs(m - state.userMargin) < 1e-6)
                }, select: { player.press($0) })
                .background(DSParts.publish("toSampleStopsMargin"))
            }
            GridRow {
                Text(TOSampleWords.stopAtWeight).font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(DS.Color.textSecondary.color).fixedSize()
                TOSampleStopTrack(stops: state.weightStops.map { w in
                    stopItem(.weight(w.grams), label: TOSampleWords.weight(grams: w.grams, share: w.share), own: false)
                }, select: { player.press($0) })
                .background(DSParts.publish("toSampleStopsWeight"))
            }
        }
    }

    /// A stop button: ready once every version knows where it lands; "On its way" while its shape is still coming. The bare
    /// state (review 3): nothing is coming, so no button says "On its way".
    private func stopItem(_ s: TOSampleStop, label: String, own: Bool) -> TOSampleStopTrack.Item {
        let ready = state.bare || state.ready(s)
        return .init(stop: s, label: label, selected: player.selected == s, own: own, ready: ready, onItsWay: !ready,
                     ring: player.carvingTo(s))
    }
}

/// Marks and Full screen, under the cube: the page's own state (TOSampleViewState), drawn at the cube's size (`k`: the page's
/// scale, which they undo).
struct TOSampleViewButtons: View {
    @ObservedObject var view: TOSampleViewState
    let k: CGFloat

    var body: some View {
        HStack(spacing: DS.Space.s / k) {
            // ★ plan 2 section 8: Marks' icon is Topology's Forces arrow (the load arrows are its main mark)
            TOSampleViewButton(icon: "arrow.down", label: view.marks ? TOSampleWords.hideMarks : TOSampleWords.showMarks,
                               on: view.marks, key: "toSampleMarks", size: TOSampleLayout.viewButton / k) { view.marks.toggle() }
            // ★ his ruling 3: Results' Full screen button, its arrows and its words
            TOSampleViewButton(icon: view.fullScreen ? "arrow.down.right.and.arrow.up.left" : "arrow.up.left.and.arrow.down.right",
                               label: view.fullScreen ? TOSampleWords.exitFullScreen : TOSampleWords.fullScreen,
                               on: view.fullScreen, key: "toSampleFullScreen", size: TOSampleLayout.viewButton / k) {
                withAnimation(DS.Motion.sheetIn) { view.fullScreen.toggle() }
            }
        }
    }
}

// MARK: - the (i): "Why it's set this way"

/// The (i) and its link (the app's (i) glyph, the glossary link's style), one target: the app's one centred card with the
/// approved words and the two picture pairs.
struct TOSampleWhyLink: View {
    var body: some View {
        DSTouchTarget("toSampleWhy") { pad in
            Button { TOSampleWhy.open() } label: {
                HStack(spacing: 6) {
                    AppInfoGlyph()
                    Text(TOSampleWords.why).font(.system(size: 13, weight: .semibold)).foregroundStyle(DS.Color.accent.color)
                        .fixedSize()
                }
                .frame(minHeight: 32)
                .contentShape(Rectangle())
                .dsTouchPadding(pad)
            }
            .buttonStyle(.plain)
        }
        .accessibilityLabel(TOSampleWords.why)
        .background(DSParts.publish("toSampleWhy"))
        .accessibilityIdentifier("to-sample-why")
    }
}

/// The card's words (plan 1 section 5: his yes to the draft with its three changes; the load line follows the sample's load)
/// and its two before/after picture pairs. ★ His answer 12-13 ("c"): the four pictures retaken at 54 N on the sample's 150 %
/// stop shape, grams-matched (builder A's pics_i54, 12-13 07:08): Keep clear off and on looking down the screw holes, and the
/// 30 mm and 50 mm boxes from the arm's side; the 50 mm box with Keep clears IS the sample's 150 % stop (step 6).
enum TOSampleWhy {
    /// The sample's load: the one the carve runs with (builder A's recipe; BUILD_BRIEF: 54 N, agreed 12-12).
    static var loadN: Double { TOSampleRecipe.loadN }

    static var paragraphs: [String] {
        let kg = loadN / 9.80665
        return [
            String(format: "The load: %.0f N (about %.1f kg) pressing straight down, spread over the whole top of the shelf arm, "
                   + "the way things sit on a real shelf. Spreading the load gives a truer shape than pushing on one point at "
                   + "the tip.", loadN, kg),
            "The anchors: the two screw holes are held still, as if the bracket is screwed to a wall.",
            "Kept as drawn: both plates stay exactly as drawn, so the shelf stays flat and the back sits flush against the wall.",
            "Keep clear: each screw hole has a 5 mm round tunnel that stays empty, running out past the part. Our first try had "
                + "none. Plastic grew right in front of the holes and blocked the screws. The tunnels cost some strength and "
                + "keep the holes open for the screws. If your part is fastened with screws or bolts, give each hole a Keep clear.",
            "The design box: plastic may grow in a box 50 mm wide; the part itself is 30 mm. When the box was exactly the part's "
                + "width, the plastic pressed flat against the box's sides and gave hard, flat edges. With 10 mm of room on each "
                + "side, the shape curves naturally, and it came out stronger at the same weight. Give your design box some room "
                + "past your part wherever you want smooth sides.",
            "Detail: the sample always uses 2.2 mm cubes, so it carves quickly. Your own part runs at your Quality.",
        ]
    }
    static var text: String { paragraphs.joined(separator: "\n\n") }

    struct Picture: Equatable {
        /// why/<file>.png in the bundle.
        let file: String
        let caption: String
        /// Its check at the sample's load (times the load) and its printed grams.
        let holds: Double
        let grams: Double
        /// "Holds 1.54× · 22.9 g".
        var line: String { TOSampleWords.holds(holds) + String(format: " \u{00B7} %.1f g", grams) }
    }
    /// Each shape's own check and printed grams, from its run's record (carve.json: the step's check_margin and printed_grams).
    /// The two run at 10 N are read at 54 N (× 10/54: the shape does not depend on the load's size, the strength goes with
    /// one over it).
    static let pictures: [Picture] = [
        Picture(file: "keep_clear_without", caption: "Without Keep clear", holds: 13.630737 * 10 / 54, grams: 22.807993),
        Picture(file: "keep_clear_with", caption: "With Keep clear", holds: 1.541877, grams: 22.846932),
        Picture(file: "box_30mm", caption: "30 mm design box", holds: 6.510892 * 10 / 54, grams: 22.878083),
        Picture(file: "box_50mm", caption: "50 mm design box", holds: 1.541877, grams: 22.846932),
    ]

    @MainActor static func open() {
        AppPopups.shared.help(TOSampleWords.whyTitle, text, extra: AnyView(TOSampleWhyPictures()))
    }
}

/// The two picture pairs, side by side under the words, each with its caption and its numbers.
struct TOSampleWhyPictures: View {
    var body: some View {
        HStack(alignment: .top, spacing: DS.Space.m) {
            ForEach(TOSampleWhy.pictures, id: \.file) { p in
                VStack(spacing: 4) {
                    Group {
                        if let img = Self.image(p.file) {
                            Image(decorative: img, scale: 1).resizable().interpolation(.high).aspectRatio(1, contentMode: .fit)
                        } else {
                            Color.clear.aspectRatio(1, contentMode: .fit)
                        }
                    }
                    .clipShape(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous))
                    Text(p.caption).font(.system(size: 13, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color)
                        .lineLimit(1).minimumScaleFactor(0.8)
                    Text(p.line).font(.system(size: 12)).foregroundStyle(DS.Color.textSecondary.color).monospacedDigit()
                        .lineLimit(1).minimumScaleFactor(0.8)
                }
                .frame(maxWidth: .infinity)
            }
        }
        .accessibilityIdentifier("to-sample-why-pictures")
    }

    static func image(_ name: String) -> CGImage? {
        guard let url = TOSettingsSample.folder?.appendingPathComponent("why/\(name).png"),
              let src = CGImageSourceCreateWithURL(url as CFURL, nil) else { return nil }
        return CGImageSourceCreateImageAtIndex(src, 0, nil)
    }
}

// MARK: - the controls (the app's own)

/// A stop row: the segmented control's track (SegmentedGlass's), each segment a stop; plan 2's small add-on: "On its way"
/// under a number whose shape hasn't come, his own margin's white dot, the thin blue ring on the stop the carve is making.
struct TOSampleStopTrack: View {
    struct Item: Equatable {
        let stop: TOSampleStop
        let label: String
        let selected: Bool
        let own: Bool
        let ready: Bool
        let onItsWay: Bool
        let ring: Bool
    }
    let stops: [Item]
    let select: (TOSampleStop) -> Void

    var body: some View {
        HStack(spacing: 2) {
            ForEach(stops, id: \.stop) { s in
                DSTouchTarget("toSampleStop-\(s.label)") { pad in segment(s, pad) }
            }
        }
        .padding(3)
        .background { if !stops.isEmpty { SegmentedGlass<Int>.track } }   // (no stops: no empty pill beside the words)
        .fixedSize()
        .animation(.easeOut(duration: 0.15), value: stops)
    }

    private func segment(_ s: Item, _ pad: DSTouchGrowth) -> some View {
        Button { select(s.stop) } label: {
            VStack(spacing: 0) {
                Text(s.label).font(.system(size: 14, weight: s.selected ? .semibold : .medium)).monospacedDigit()
                    .foregroundStyle((s.selected ? DS.Color.textPrimary : DS.Color.textSecondary).color)
                if s.onItsWay {
                    Text(TOSampleWords.onItsWay).font(.system(size: 10.5)).foregroundStyle(DS.Color.textTertiary.color)
                        .said(TOSampleWords.onItsWay)
                }
            }
            .lineLimit(1).fixedSize()
            .padding(.horizontal, 14)
            .frame(minWidth: TOSampleLayout.segmentMinWidth, minHeight: TOSampleLayout.segmentHeight)
            .opacity(s.ready || s.selected ? 1 : 0.55)   // dimmed until its shape has come
            .background { if s.selected { SegmentedGlass<Int>.selectedFill } }
            .overlay {
                if s.ring {
                    RoundedRectangle(cornerRadius: DS.Radius.segment, style: .continuous)
                        .strokeBorder(DS.Color.accent.color, lineWidth: 1.5)
                }
            }
            .overlay(alignment: .topTrailing) {
                if s.own { Circle().fill(Color.white).frame(width: 5, height: 5).padding(6) }   // his own margin
            }
            .dsTouchPadding(pad)
        }
        .buttonStyle(.plain)
        .accessibilityLabel(s.onItsWay ? s.label + ", " + TOSampleWords.onItsWay : s.label)
        .accessibilityAddTraits(s.selected ? .isSelected : [])
        .background(DSParts.publish("toSampleStop-\(s.label)"))
    }
}

/// A view button under the cube: the workspace's viewModeButton (40 pt glass circle, icon only, the accent's deep blue when
/// on), with the shared 44 pt touch area. `size`: its circle (40 pt on the screen, the cube's column).
struct TOSampleViewButton: View {
    let icon: String
    let label: String
    let on: Bool
    let key: String
    var size: CGFloat = TOSampleLayout.viewButton
    let action: () -> Void

    var body: some View {
        DSTouchTarget(key) { pad in
            Button(action: action) {
                Image(systemName: icon).font(.system(size: 15 * size / TOSampleLayout.viewButton, weight: .semibold))
                    .foregroundStyle((on ? DS.Color.textPrimary : DS.Color.textTertiary).color)
                    .frame(width: size, height: size)
                    // ★ the re-review's item 3: a true circle (a .continuous rounded square of radius 999 on a 40 pt button
                    // drew short straight strokes on each side)
                    .background(Circle()
                        .fill(on ? DS.Color.accentDeep.opacity(0.55).color : DS.Surface.bar.color)
                        .overlay(Circle().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
                    .contentShape(Rectangle())
                    .dsTouchPadding(pad)
            }
            .buttonStyle(.plain)
        }
        .accessibilityLabel(label)
        .accessibilityAddTraits(on ? .isSelected : [])
        .background(DSParts.publish(key))
    }
}

/// Refresh: the Lattice page's Refresh tile (64 pt tall, its corners, the bar's glass); blue while the sample is out of date
/// (plan 1: "Refresh turns blue to show that the sample is out of date").
struct TOSampleRefreshTile: View {
    let outOfDate: Bool
    let action: () -> Void

    var body: some View {
        DSTouchTarget("toSampleRefresh") { pad in
            Button(action: action) {
                VStack(spacing: 2) {
                    Image(systemName: "arrow.clockwise").font(.system(size: 15, weight: .bold))
                    Text(TOSampleWords.refresh).font(.system(size: 11.5, weight: .semibold))
                }
                .foregroundStyle(DS.Color.textPrimary.color)
                .padding(.horizontal, DS.Space.l).frame(height: PageChrome.actionButton)
                .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                    .fill(outOfDate ? DS.Color.accent.color : DS.Surface.bar.color)
                    .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                        .strokeBorder(outOfDate ? DS.Color.accent.color : DS.Color.strokePanel.color, lineWidth: 1)))
                .dsTouchPadding(pad)
            }
            .buttonStyle(.plain)
        }
        .accessibilityLabel(TOSampleWords.refreshSpoken)
        .background(DSParts.publish("toSampleRefresh"))
        .accessibilityIdentifier("to-sample-refresh")
    }
}

/// A Generative Design version's panel chrome, drawn like Results' Compare: a rounded hairline edge, its letter ("a", as Results) in a chip at
/// the top, its numbers in a strip at the foot. Its 3D view is drawn under it by the page (an unscaled Metal view).
struct TOSampleVersionChrome<Numbers: View>: View {
    let title: String
    @ViewBuilder let numbers: () -> Numbers

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title).font(.system(size: 15, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color).lineLimit(1)
                .padding(.horizontal, DS.Space.l).frame(height: 40)
                .background(Capsule().fill(ResultsChrome.fill.color).overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
                .padding(DS.Space.m)
            Spacer(minLength: 0)
            numbers()
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, DS.Space.l).padding(.vertical, DS.Space.m)
                .background(RoundedRectangle(cornerRadius: 16).fill(ResultsChrome.fill.color)
                    .overlay(RoundedRectangle(cornerRadius: 16).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
                .padding(DS.Space.m)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .overlay(RoundedRectangle(cornerRadius: 22).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
    }
}

// MARK: - the whole sample: its 3D view(s), its marks, its one camera, scaled evenly

/// The sample's one camera (the app's Orthographic | Perspective choice; the workspace's view cube turns it while Topology's
/// Setup page is up). It lives as long as the app, so his view of the sample is kept when he comes back to the page.
@MainActor enum TOSampleCamera {
    static let shared: OrbitCameraModel = {
        let c = OrbitCameraModel(followsViewProjection: true)
        c.keepsViewOnSwap = true   // the page frames the sample itself; a new shape never moves his view
        return c
    }()
}

/// The sample's marks (plan 1, section 4; plan 2, section 8): the load arrow, the held screw holes, the Keep clear tunnels
/// and the design box — the bracket's own (tools/to-settings-sample/make_bracket.py; a test pins them to its job.json), turned
/// as the viewer shows it.
enum TOSampleMarks {
    /// The design box: x −25…25, y 0…70, z 0…70 (Z-up), turned.
    static let designMin = SIMD3<Float>(-25, 0, 0), designMax = SIMD3<Float>(25, 70, 70)
    /// The two screw holes: on the upright, x 0, at z 20 and 45; their bores run along y through the 5 mm plate.
    static let holeZ: [Float] = [20, 45]
    static let holeRadius: Float = 2.5, plate: Float = 5
    /// Keep clear: the app's default bolt margin (2.5 mm, a 5 mm tunnel) and 70 mm out past each end of the bore.
    static let clearMargin: Float = 2.5, clearReach: Float = 70
    /// The load: straight down, over the arm's whole top (z 70, y 0…70): its arrow at the top's middle.
    static let loadAnchor = SIMD3<Float>(0, 35, 70), loadDirection = SIMD3<Float>(0, 0, -1)

    static func turn(_ p: SIMD3<Float>) -> SIMD3<Float> {
        let t = TOSampleTurn.apply([p.x, p.y, p.z]); return SIMD3(t[0], t[1], t[2])
    }
    /// The turn of a direction (a proper turn: the same map).
    static func turnDirection(_ d: SIMD3<Float>) -> SIMD3<Float> { turn(d) }

    /// The design box (every shape of the carve stays inside it), turned: what Generative Design's tall panels are framed on.
    static var frameBounds: MeshBounds {
        let a = turn(designMin), b = turn(designMax)
        return MeshBounds(min: simd_min(a, b), max: simd_max(a, b), isEmpty: false)
    }

    /// The bracket as drawn (the bundled bracket.stl, the file the sample carves), turned: what Topology Optimization's
    /// sample is framed on, as large as plan 2's m2 draws it (review 18). The carve keeps both plates as drawn and grows only
    /// under the arm, inside the bracket's height and depth; the design box's extra width lies across the view.
    static let partBounds: MeshBounds = {
        guard let url = TOSampleRecipe.modelURL, let m = CarveFinishedMesh.read(url), m.vertices.count >= 3 else { return frameBounds }
        let v = TOSampleTurn.apply(m.vertices)
        var lo = SIMD3<Float>(repeating: .greatestFiniteMagnitude), hi = -lo
        for i in stride(from: 0, to: v.count - 2, by: 3) {
            let p = SIMD3<Float>(v[i], v[i + 1], v[i + 2])
            lo = simd_min(lo, p); hi = simd_max(hi, p)
        }
        return MeshBounds(min: lo, max: hi, isEmpty: false)
    }()

    static var designBox: DesignBoxBounds {
        let a = turn(designMin), b = turn(designMax)
        return DesignBoxBounds(min: simd_min(a, b), max: simd_max(a, b))
    }

    /// The held screw holes (the anchors' green, filling each bore) and their Keep clear tunnels (Keep clear's red).
    static var volumes: [ClearanceRenderItem] {
        let dir = turnDirection(SIMD3(0, 1, 0))
        let anchor = DS.Color.Role.anchor
        let green = SIMD3<Float>(Float(anchor.r), Float(anchor.g), Float(anchor.b))
        var out: [ClearanceRenderItem] = []
        for (i, z) in holeZ.enumerated() {
            let p = turn(SIMD3(0, 0, z))
            let tunnel = ClearanceVolume(faceID: 8 + i, kind: .bolt,
                                         shape: .cylinder(axisPoint: p, axisDir: dir, radiusMM: holeRadius + clearMargin,
                                                          tLo: -clearReach, tHi: plate + clearReach))
            let bore = ClearanceVolume(faceID: 8 + i, kind: .bolt,
                                       shape: .cylinder(axisPoint: p, axisDir: dir, radiusMM: holeRadius, tLo: 0, tHi: plate))
            out.append(ClearanceRenderItem(volume: tunnel, selected: false))
            out.append(ClearanceRenderItem(volume: bore, selected: false, tint: green))
        }
        return out
    }

    /// The load's arrow, lit and culled for the camera (`eye`, model frame), in the load's blue.
    static func arrowFaces(eye: SIMD3<Float>) -> [Float] {
        let anchor = turn(loadAnchor)
        let arrow = LoadArrow3D(anchor: anchor, direction: turnDirection(loadDirection), tipAtAnchor: true,
                                length: LoadArrow3D.length(forRadius: frameBounds.radius), colour: DS.Color.Role.load)
        let to = eye - anchor
        return LoadArrow3D.faces([arrow], toCamera: simd_length(to) > 1e-6 ? simd_normalize(to) : SIMD3(0, 0, 1))
    }
}

/// Where the page leaves the sample room (real points): the Settings panel's right edge (0 in full screen and in portrait)
/// and the words' top. The page says it; the 3D layer under the workspace's chrome reads it.
struct TOSamplePlace: Equatable {
    var left: CGFloat = PageChrome.edge + PageChrome.widePanelWidth
    var top: CGFloat = PageChrome.panelTop
    /// ★ The re-review of 205e03a8 (item 1): upright, where the model is framed (real points) — the page picks it, as only
    /// the page knows its panel's height; nil: under the words, right of the panel (TOSampleScene.modelArea).
    var model: CGRect? = nil
}

/// The sample's 3D layer: the app's 3D view filling the page (one per version for Generative Design), drawn in the
/// workspace's cover slot, UNDER its top-left block and tab row (plan 2 ruling 1: no panel, the stage itself). It observes
/// the shapes and the page's state only (review 2), never the numbers.
struct TOSampleScene: View {
    @ObservedObject var shapes: TOSampleShapes
    @ObservedObject var view: TOSampleViewState
    @ObservedObject private var camera = TOSampleCamera.shared
    @Environment(\.chromeScale) private var chromeK   // (the view cube's scale: the versions stay under its buttons)

    private var generative: Bool { shapes.count > 1 }

    var body: some View {
        GeometryReader { geo in
            let k = TOSampleLayout.scale(geo.size)
            let page = CGSize(width: geo.size.width / k, height: geo.size.height / k)
            let place = view.place
            ZStack(alignment: .topLeading) {
                if generative {
                    ForEach(0 ..< shapes.count, id: \.self) { i in
                        let r = Self.versionRect(i, of: shapes.count, left: place.left / k, top: place.top / k, page: page, k: k,
                                                 c: chromeK)
                        version(i)
                            .frame(width: r.width * k, height: r.height * k)
                            .clipShape(RoundedRectangle(cornerRadius: 22 * k))
                            .offset(x: r.minX * k, y: r.minY * k)
                    }
                } else {
                    version(0).ignoresSafeArea()
                }
            }
            .frame(width: geo.size.width, height: geo.size.height, alignment: .topLeading)
            .onAppear { frame(geo.size, place, full: view.fullScreen) }
            .onChange(of: geo.size) { frame($0, view.place, full: view.fullScreen) }
            .onChange(of: place) { frame(geo.size, $0, full: view.fullScreen) }
            .onChange(of: view.fullScreen) { frame(geo.size, view.place, full: $0) }
            .onChange(of: generative) { _ in frame(geo.size, view.place, full: view.fullScreen) }
        }
        .accessibilityIdentifier("to-sample-scene")
    }

    /// One version's 3D view: its shape (greyed while it fails his margin), and the marks when they are on.
    private func version(_ i: Int) -> some View {
        MetalMeshView(mesh: shapes.meshes[i], camera: camera,
                      stressTints: shapes.failing.contains(i) ? Self.greyed(shapes.meshes[i]) : nil,
                      designBox: view.marks ? TOSampleMarks.designBox : nil,
                      clearanceVolumes: view.marks ? TOSampleMarks.volumes : [])
            .loadArrows(view.marks ? Self.arrows(camera.camera.eye) : (nil, 0))
            .accessibilityIdentifier("to-sample-view-\(i)")
    }

    /// ★ His 12-13 ruling (30): a step that fails his margin is drawn greyed — the whole shape one flat grey (the colour
    /// channel's albedo, lit and shaded as the clay is), about half the clay's brightness, so it reads as set aside.
    static let failingGrey = SIMD4<Float>(0.40, 0.40, 0.42, 1)
    static func greyed(_ mesh: ViewerMesh?) -> [SIMD4<Float>]? {
        guard let n = mesh?.flat.vertexCount, n > 0 else { return nil }
        return [SIMD4<Float>](repeating: failingGrey, count: n)
    }

    static func arrows(_ eye: SIMD3<Float>) -> (faces: [Float]?, key: Int) {
        let f = TOSampleMarks.arrowFaces(eye: eye)
        return f.isEmpty ? (nil, 0) : (f, f.hashValue == 0 ? 1 : f.hashValue)
    }

    /// The model framed, large, in the space the page leaves it: right of the panel, under the words, above the stop rows and
    /// Refresh (Topology Optimization; in Full screen the whole width, from the top: the words sit at the far left, clear of
    /// it); each version's panel whole (Generative Design). The same shares on every screen.
    private func frame(_ size: CGSize, _ place: TOSamplePlace, full: Bool) {
        guard size.width > 0, size.height > 0 else { return }
        let k = TOSampleLayout.scale(size)
        if generative {
            camera.setFrameRegion(nil)
            let r = Self.versionRect(0, of: shapes.count, left: place.left / k, top: place.top / k,
                                     page: CGSize(width: size.width / k, height: size.height / k), k: k, c: chromeK)
            Self.fitBox(camera, TOSampleMarks.frameBounds, aspect: r.height > 0 ? r.width / r.height : 1)
            return
        }
        let r = Self.modelArea(size, place, full: full)
        camera.setFrameRegion(SIMD4<Float>(Float(r.minX / size.width), Float(r.minY / size.height),
                                           Float(r.maxX / size.width), Float(r.maxY / size.height)))
        Self.fitBox(camera, TOSampleMarks.partBounds, aspect: r.width / max(1, r.height))
    }

    /// Where the model is framed (real points): the page's own pick upright (TOSamplePlace.model); else right of the panel and
    /// under the words, above the stop rows and Refresh (in Full screen the whole width, from the top). ★ The re-review of
    /// 205e03a8 (item 1): this area was capped at 60 % across and 50 % down, so upright — the panel on top, up to 62 % of
    /// the height, the words under it — the cap pulled the area up over the panel's lower part and the words, and the
    /// bracket's arm was cut at the panel's edge. No caps: the area is always clear of both.
    static func modelArea(_ size: CGSize, _ place: TOSamplePlace, full: Bool) -> CGRect {
        if !full, let m = place.model { return m }
        let k = TOSampleLayout.scale(size)
        let x0 = place.left + DS.Space.l * k, y0 = place.top + (full ? 0 : TOSampleLayout.wordsHeight) * k
        let x1 = size.width - PageChrome.edge * k
        let y1 = size.height - (TOSampleStage.stopRowsHeight + PageChrome.edge + DS.Space.l) * k
        return CGRect(x: x0, y: y0, width: max(1, x1 - x0), height: max(1, y1 - y0))
    }

    /// Frames `bounds` in a view `aspect` wide per unit tall, as large as the box allows: the distance at which its eight
    /// corners, seen from the camera's side now, fill the view to `margin` (review 18: the viewer's own framing fits the
    /// bounding SPHERE to the height, which drew the bracket at about 77 % of plan 2's m2 and cut a tall panel's sides).
    static func fitBox(_ camera: OrbitCameraModel, _ bounds: MeshBounds, aspect: CGFloat, margin: Float = 1.02) {
        camera.reframe(bounds)
        var c = camera.camera
        let toEye = c.direction
        let right = simd_normalize(simd_cross(c.up, toEye)), up = simd_cross(toEye, right)
        let ty = tan(c.fovY * 0.5), tx = ty * Float(max(aspect, 0.05))
        var need: Float = 0
        for i in 0 ..< 8 {
            let p = SIMD3<Float>(i & 1 == 0 ? bounds.min.x : bounds.max.x, i & 2 == 0 ? bounds.min.y : bounds.max.y,
                                 i & 4 == 0 ? bounds.min.z : bounds.max.z)
            let v = p - c.target, z = simd_dot(v, toEye)
            need = max(need, z + margin * abs(simd_dot(v, right)) / tx, z + margin * abs(simd_dot(v, up)) / ty)
        }
        c.distance = min(max(need, c.minDistance), c.maxDistance)
        camera.adopt(c)
    }

    /// Version i's panel (13-inch points): the versions side by side between the words and the stop rows.
    static func versionRect(_ i: Int, of n: Int, left: CGFloat, top: CGFloat, page: CGSize, k: CGFloat, c: CGFloat) -> CGRect {
        let x0 = left + DS.Space.l, x1 = page.width - PageChrome.edge
        let y0 = TOSampleStage.versionsTop(top, k: k, c: c), h = TOSampleStage.versionsHeight(page, top: top, k: k, c: c)
        let gap = DS.Space.m, w = max(0, (x1 - x0 - gap * CGFloat(n - 1)) / CGFloat(max(1, n)))
        return CGRect(x: x0 + CGFloat(i) * (w + gap), y: y0, width: w, height: h)
    }
}

/// The workspace's top-left block and tab row, hidden while the sample is full screen (his ruling 3; Results' Full screen).
/// It observes the page's state only (review 2), never the moving sample.
struct TOSampleHidesInFullScreen<Content: View>: View {
    @ObservedObject var view = TOSampleViewState.shared
    let content: Content
    init(@ViewBuilder _ content: () -> Content) { self.content = content() }
    var body: some View { if !view.fullScreen { content } }
}
