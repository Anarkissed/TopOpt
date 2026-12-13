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
//   • the page is laid out once at the 13-inch size and scaled evenly as one piece (his same-ratios rule, CarveResultsScreen's
//     method), every touch area still 44 pt on the screen (DSTouchTarget under `dsTouchScale`).
import SwiftUI
import ImageIO
import simd
import TopOptDesign
import TopOptKit

/// The page's one layout, at the 13-inch size (plan 2 section 6): every other screen draws it scaled evenly.
enum TOSampleLayout {
    static let reference = CGSize(width: 1376, height: 1032)
    static func scale(_ size: CGSize) -> CGFloat {
        guard size.width > 0, size.height > 0 else { return 1 }
        return min(size.width / reference.width, size.height / reference.height)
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

/// The sample: its 3D view(s) behind, and its words and controls floating over them.
struct TOSampleStage: View {
    @ObservedObject var player: TOSamplePlayer
    /// Where the page's own column ends (the Settings panel's right edge, in the page's 13-inch points); 0 in full screen.
    let left: CGFloat
    /// The words' top (the panel's top; the top-left block's in full screen).
    let top: CGFloat
    @Binding var fullScreen: Bool
    @Binding var marks: Bool
    let refresh: () -> Void
    /// The page's scale (TOSampleLayout.scale) and its size in 13-inch points.
    let k: CGFloat
    let page: CGSize

    private var state: TOSampleScreen { player.screen }
    private var generative: Bool { state.reels.count > 1 }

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
            // under the view cube (the workspace draws the cube unscaled: its place divided by the page's scale)
            viewButtons
                .frame(width: PageChrome.gizmoSize / k)
                .frame(maxWidth: .infinity, alignment: .trailing)
                .padding(.trailing, PageChrome.gizmoInset / k)
                .padding(.top, (PageChrome.gizmoInset + PageChrome.gizmoSize) / k + PageChrome.gap)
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
            if state.carving || state.rounding {
                VStack(alignment: .leading, spacing: 8) {
                    Text(state.rounding ? TOSampleWords.rounding : TOSampleWords.carving)
                        .font(.system(size: 13)).foregroundStyle(DS.Color.textSecondary.color)
                        .said(state.rounding ? TOSampleWords.rounding : TOSampleWords.carving)
                    ProgressBar(value: player.progress()).frame(width: TOSampleLayout.barWidth)
                }
                .padding(.top, 10)
                .background(DSParts.publish("toSampleCarving"))
            }
        }
        .background(DSParts.publish("toSampleWords"))
    }

    /// "Holds 2.92× · needs 1.5×" / "26.7 g printed": the carve Results page's sizes; the strip's in a version's panel.
    @ViewBuilder func numbers(_ i: Int, big: Bool) -> some View {
        let n = player.numbers(i)
        VStack(alignment: .leading, spacing: 2) {
            HStack(alignment: .firstTextBaseline, spacing: 0) {
                if let h = n.holds {
                    Text(TOSampleWords.holds(h)).font(.system(size: big ? 21 : 17, weight: .bold))
                        .foregroundStyle(DS.Color.textPrimary.color)
                        .accessibilityIdentifier("to-sample-holds-\(i)")
                    Text(" \u{00B7} " + TOSampleWords.needs(state.userMargin)).font(.system(size: big ? 19 : 15))
                        .foregroundStyle(DS.Color.textSecondary.color)
                } else {
                    Text(" ").font(.system(size: big ? 21 : 17, weight: .bold))
                }
            }
            Text(n.grams.map(TOSampleWords.printed) ?? " ").font(.system(size: big ? 15 : 13))
                .foregroundStyle(DS.Color.textSecondary.color).monospacedDigit()
                .accessibilityIdentifier("to-sample-grams-\(i)")
        }
        .fixedSize()
        .background(DSParts.publish("toSampleNumbers-\(i)"))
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
                let r = TOSampleScene.versionRect(i, of: state.reels.count, left: left, top: top, page: page, k: k)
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
    static func versionsTop(_ top: CGFloat, k: CGFloat) -> CGFloat { max(top + 92, viewButtonsBottom(k) + PageChrome.gap) }
    static func versionsHeight(_ page: CGSize, top: CGFloat, k: CGFloat) -> CGFloat {
        max(200, page.height - versionsTop(top, k: k) - stopRowsHeight - PageChrome.edge - DS.Space.l)
    }
    /// The view buttons' foot, in the page's 13-inch points (they hang under the cube, which the workspace draws unscaled).
    static func viewButtonsBottom(_ k: CGFloat) -> CGFloat {
        (PageChrome.gizmoInset + PageChrome.gizmoSize) / k + PageChrome.gap + TOSampleLayout.viewButton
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

    private func stopItem(_ s: TOSampleStop, label: String, own: Bool) -> TOSampleStopTrack.Item {
        let ready = state.ready(s)
        return .init(stop: s, label: label, selected: player.selected == s, own: own, ready: ready || state.reels.isEmpty,
                     onItsWay: !ready && !state.reels.isEmpty, ring: player.carvingTo(s))
    }

    // MARK: Marks and Full screen, under the cube

    private var viewButtons: some View {
        HStack(spacing: DS.Space.s) {
            // ★ plan 2 section 8: Marks' icon is Topology's Forces arrow (the load arrows are its main mark)
            TOSampleViewButton(icon: "arrow.down", label: marks ? TOSampleWords.hideMarks : TOSampleWords.showMarks,
                               on: marks, key: "toSampleMarks") { marks.toggle() }
            // ★ his ruling 3: Results' Full screen button, its arrows and its words
            TOSampleViewButton(icon: fullScreen ? "arrow.down.right.and.arrow.up.left" : "arrow.up.left.and.arrow.down.right",
                               label: fullScreen ? TOSampleWords.exitFullScreen : TOSampleWords.fullScreen,
                               on: fullScreen, key: "toSampleFullScreen") {
                withAnimation(DS.Motion.sheetIn) { fullScreen.toggle() }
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
    /// The sample's load (BUILD_BRIEF: 54 N, agreed 12-12).
    static let loadN = 54.0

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
            ForEach(stops, id: \.label) { s in
                DSTouchTarget("toSampleStop-\(s.label)") { pad in segment(s, pad) }
            }
        }
        .padding(3)
        .background { SegmentedGlass<Int>.track }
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
/// on), with the shared 44 pt touch area.
struct TOSampleViewButton: View {
    let icon: String
    let label: String
    let on: Bool
    let key: String
    let action: () -> Void

    var body: some View {
        DSTouchTarget(key) { pad in
            Button(action: action) {
                Image(systemName: icon).font(.system(size: 15, weight: .semibold))
                    .foregroundStyle((on ? DS.Color.textPrimary : DS.Color.textTertiary).color)
                    .frame(width: TOSampleLayout.viewButton, height: TOSampleLayout.viewButton)
                    .background(RoundedRectangle(cornerRadius: DS.Radius.pill, style: .continuous)
                        .fill(on ? DS.Color.accentDeep.opacity(0.55).color : DS.Surface.bar.color)
                        .overlay(RoundedRectangle(cornerRadius: DS.Radius.pill, style: .continuous)
                            .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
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

/// A Generative Design version's panel chrome, drawn like Results' Compare: a rounded hairline edge, "Version 1" in a chip at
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

    /// The box the sample is framed on: the design box (every shape of the carve stays inside it), turned.
    static var frameBounds: MeshBounds {
        let a = turn(designMin), b = turn(designMax)
        return MeshBounds(min: simd_min(a, b), max: simd_max(a, b), isEmpty: false)
    }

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
}

/// The sample's 3D layer: the app's 3D view filling the page (one per version for Generative Design), drawn in the
/// workspace's cover slot, UNDER its top-left block and tab row (plan 2 ruling 1: no panel, the stage itself).
struct TOSampleScene: View {
    @ObservedObject var player: TOSamplePlayer
    @ObservedObject private var camera = TOSampleCamera.shared

    private var generative: Bool { player.screen.reels.count > 1 }

    var body: some View {
        GeometryReader { geo in
            let k = TOSampleLayout.scale(geo.size)
            let page = CGSize(width: geo.size.width / k, height: geo.size.height / k)
            let place = player.place
            ZStack(alignment: .topLeading) {
                if generative {
                    ForEach(Array(player.screen.reels.indices), id: \.self) { i in
                        let r = Self.versionRect(i, of: player.screen.reels.count, left: place.left / k, top: place.top / k,
                                                 page: page, k: k)
                        view(i)
                            .frame(width: r.width * k, height: r.height * k)
                            .clipShape(RoundedRectangle(cornerRadius: 22 * k))
                            .offset(x: r.minX * k, y: r.minY * k)
                    }
                } else {
                    view(0).ignoresSafeArea()
                }
            }
            .frame(width: geo.size.width, height: geo.size.height, alignment: .topLeading)
            .onAppear { frame(geo.size, place) }
            .onChange(of: geo.size) { frame($0, player.place) }
            .onChange(of: place) { frame(geo.size, $0) }
            .onChange(of: generative) { _ in frame(geo.size, player.place) }
        }
        .onAppear { player.run() }
        .accessibilityIdentifier("to-sample-scene")
    }

    /// One version's 3D view: its shape, and the marks when they are on.
    private func view(_ i: Int) -> some View {
        MetalMeshView(mesh: player.meshes[i], camera: camera,
                      designBox: player.marks ? TOSampleMarks.designBox : nil,
                      clearanceVolumes: player.marks ? TOSampleMarks.volumes : [])
            .loadArrows(player.marks ? Self.arrows(camera.camera.eye) : (nil, 0))
            .accessibilityIdentifier("to-sample-view-\(i)")
    }

    static func arrows(_ eye: SIMD3<Float>) -> (faces: [Float]?, key: Int) {
        let f = TOSampleMarks.arrowFaces(eye: eye)
        return f.isEmpty ? (nil, 0) : (f, f.hashValue == 0 ? 1 : f.hashValue)
    }

    /// The model framed, large, in the space the page leaves it: right of the panel, under the words, above the stop rows and
    /// Refresh (Topology Optimization); each version's panel whole (Generative Design). The same shares on every screen.
    private func frame(_ size: CGSize, _ place: TOSamplePlace) {
        guard size.width > 0, size.height > 0 else { return }
        let k = TOSampleLayout.scale(size)
        let aspect: CGFloat   // the drawn shape's width over its height
        if generative {
            camera.setFrameRegion(nil)
            let r = Self.versionRect(0, of: player.screen.reels.count, left: place.left / k, top: place.top / k,
                                     page: CGSize(width: size.width / k, height: size.height / k), k: k)
            aspect = r.height > 0 ? r.width / r.height : 1
        } else {
            let x0 = min(0.6, (place.left + DS.Space.l * k) / size.width)
            let y0 = min(0.5, (place.top + TOSampleLayout.wordsHeight * k) / size.height)
            let x1 = 1 - (PageChrome.edge * k) / size.width
            let y1 = max(0.5, 1 - ((TOSampleStage.stopRowsHeight + PageChrome.edge + DS.Space.l) * k) / size.height)
            camera.setFrameRegion(SIMD4<Float>(Float(x0), Float(y0), Float(x1), Float(y1)))
            aspect = (x1 - x0) * size.width / max(1, (y1 - y0) * size.height)
        }
        Self.fitWhole(camera, TOSampleMarks.frameBounds, aspect: aspect)
    }

    /// Frames `bounds` whole in a view `aspect` wide per unit tall. The viewer's framing fits the height alone (its views are
    /// wide); a tall view — each Generative Design version's panel — needs the width's fit too, or the sides are cut (12-13
    /// pictures gd_13 / gd_11: the bracket cut at the panels' sides).
    static func fitWhole(_ camera: OrbitCameraModel, _ bounds: MeshBounds, aspect: CGFloat) {
        camera.reframe(bounds)
        guard aspect > 0, aspect < 1 else { return }
        var c = camera.camera
        let half = atan(tan(c.fovY * 0.5) * Float(aspect))
        let fit = max(bounds.radius, 1e-4) / sin(half) * 1.15   // OrbitCamera.frame's margin
        guard fit > c.distance else { return }
        c.distance = min(fit, c.maxDistance)
        camera.adopt(c)
    }

    /// Version i's panel (13-inch points): the versions side by side between the words and the stop rows.
    static func versionRect(_ i: Int, of n: Int, left: CGFloat, top: CGFloat, page: CGSize, k: CGFloat) -> CGRect {
        let x0 = left + DS.Space.l, x1 = page.width - PageChrome.edge
        let y0 = TOSampleStage.versionsTop(top, k: k), h = TOSampleStage.versionsHeight(page, top: top, k: k)
        let gap = DS.Space.m, w = max(0, (x1 - x0 - gap * CGFloat(n - 1)) / CGFloat(max(1, n)))
        return CGRect(x: x0 + CGFloat(i) * (w + gap), y: y0, width: w, height: h)
    }
}

/// The sample's words and controls, over its 3D layer: laid out at the 13-inch size and scaled evenly with the screen, every
/// touch area still 44 pt on the screen.
struct TOSampleView: View {
    @ObservedObject var player: TOSamplePlayer
    let refresh: () -> Void

    var body: some View {
        GeometryReader { geo in
            let k = TOSampleLayout.scale(geo.size)
            let page = CGSize(width: geo.size.width / k, height: geo.size.height / k)
            TOSampleStage(player: player, left: player.place.left / k, top: player.place.top / k,
                          fullScreen: Binding(get: { player.fullScreen }, set: { player.fullScreen = $0 }),
                          marks: Binding(get: { player.marks }, set: { player.marks = $0 }),
                          refresh: refresh, k: k, page: page)
                .environment(\.dsTouchScale, k)
                .scaleEffect(k, anchor: .topLeading)
                .frame(width: geo.size.width, height: geo.size.height, alignment: .topLeading)
        }
    }
}

/// The workspace's top-left block and tab row, hidden while the sample is full screen (his ruling 3; Results' Full screen).
struct TOSampleHidesInFullScreen<Content: View>: View {
    @ObservedObject var player = TOSamplePlayer.shared
    let content: Content
    init(@ViewBuilder _ content: () -> Content) { self.content = content() }
    var body: some View { if !player.fullScreen { content } }
}
