// TOSettingsPage — Topology's Setup page (track "TO Settings page", release 28; his go 2026-11-30).
//
// The plan is docs/design/to-settings-page/plan.md (b9's tree); its later sections win: "FINAL, his 11-30 ~03:10 rulings",
// then "The design box moves to the Selections panel". In short:
//   * Topology's capsule reads Optimize | Setup | Results | ✂ (StageTabLaw): this page is Setup, the settings tab;
//   * the rows are his list, in his order: "Quality, Plastic (minimize or strengthen), Generative, Safety margin, Plate,
//     Calm surface" (TopologySetupRow.setupPage). They left the bottom-right Settings panel; the panel's other rows and its
//     button are untouched. ★ Stage 7 step 16 (stage-7-app-plan.md, his 12-07 picks): Plastic and Generative are gone; the
//     page reads Process, Starts to try (Generative Design), Quality, Safety margin, Plate, Calm surface, Member size, Round
//     tube members, Full strength check, Exact shape (Topology Optimization);
//   * each row draws THE PANEL'S OWN CONTROL (`control`, WorkspacePlaceholder.topologySettingsValue), so a value can never
//     differ between the two; a grey line of at most 5 words under it and an (i) beside its name (TOSettingsHelp);
//   * "What these words mean" at the very top (as OrganicGlossaryLink on the Lattice page);
//   * the Lattice Cells page's chrome (LatticeSetupWizard.latticePage: the panel on the left — portrait: on top — the sample
//     filling the rest) WITHOUT the part / group folder tabs and WITHOUT the One cell / In the part view switch (his words:
//     "make sure not to bring in the "part" and "group" folder tab thing ... It's completely unnecessary here");
//   * the sample is a shelf bracket (tools/to-settings-sample/) as the ENGINE made it for each setting's value ("Definitely
//     real engine runs"), from the pool's manifest (TOSettingsSample); a change swaps the picture with no animation (his
//     "Live preview = no animation, just swap"). Until the pool has run, the manifest is the PLACEHOLDER one: the plain bracket.

import SwiftUI
import simd
import TopOptDesign

// MARK: - the words

/// Each row's grey line (at most 5 words, his 11-20 rule) and its (i), and the words' breakdown behind the top link.
public enum TOSettingsHelp {
    public struct Entry: Equatable, Sendable {
        public let grey: String
        public let info: String
    }

    /// ★ Stage 7 step 16: the grey lines are the plan's table's captions, word for word (stage-7-app-plan.md "The settings");
    /// the Plastic and Generative rows' words went with the rows (his fork 2 pick b).
    public static let entries: [TopologySetupRow: Entry] = [
        .process: .init(
            grey: "Move plastic, or remove only",
            info: "Topology Optimization moves plastic to where your loads need it as it slims the part down, and settles on "
                + "one result. Generative Design only removes plastic, starting from several shapes, and gives you a result "
                + "from each start to choose from."),
        .starts: .init(
            grey: "Different starts, different shapes",
            info: "For Generative Design: how many starting shapes it tries, one after another (1 to 5; 3 to begin with). "
                + "Start 1 is always the main blob, a rounded shape that joins all your parts; the others are random blobs. "
                + "Each start gives its own shapes, and each one adds time."),
        .quality: .init(
            grey: "More detail takes longer",
            info: "Fast, Balanced or Fine: how finely the part is divided while it is designed. Fine catches thinner members "
                + "and takes several times longer. Balanced and Fine take about 4 to 10 times as long as Fast; that time is "
                + "an estimate until it is measured."),
        .memberSize: .init(
            grey: "Thicker or finer members",
            info: "How far each change to the shape is smoothed. Bold (8 mm) gives thicker, sturdier members. Fine (4 mm) "
                + "gives thinner, more tree-like members."),
        .roundTubes: .init(
            grey: "Redraw bars as tubes",
            info: "On: once you pick a shape, its bar-like members are redrawn as smooth round tubes as it is finished. "
                + "The tubes cost a little strength, about 1 %."),
        .fullCheck: .init(
            grey: "When the full check runs",
            info: "The full strength check is the app's complete strength analysis of a shape's file, the same check a "
                + "finished part gets, beyond the run's own estimate. Step ends: the last shape of each weight step gets "
                + "it, and the shapes in between show the run's estimate, marked \u{201C}about\u{201D}. Every frame: every "
                + "shape on the timeline gets it, which adds time (about 40 to 80 minutes on a large part). The shape you "
                + "pick always gets it."),
        .exactShape: .init(
            grey: "When steps get finished",   // ★ his 12-12 rename (was "How the exact shape comes")
            info: "For Topology Optimization. On demand: you watch a quick preview, and only the shape you pick is made "
                + "Final, usually in about 6 minutes, up to about an hour. Live: every step is made Final while it runs, so "
                + "any shape is ready the moment you pick it. Uses about twice the memory (about 4 GB), and only on a Mac."),
        // ★ stage 7 step 16 follow-ups: Soft floor (his 12-09 yes) and Rounded edges (his 12-08 ruling), the plan's captions
        .softFloor: .init(
            grey: "Keeps plastic off box walls",
            info: "For Topology Optimization. On: during the run, plastic close to the design box's faces costs more, so "
                + "the shape grows away from the walls instead of spreading along them. Your kept parts still reach the "
                + "walls they sit on."),
        .roundedEdges: .init(
            grey: "Curves where it meets box",
            info: "Once you pick a shape, it is rounded with a curve wherever it lies flat against the design box. Floor "
                + "only: the box face on the plate side. Every wall: all its faces. Off: as it comes. Your kept parts, load "
                + "areas and keep-outs stay exactly as they are, and the grams stay the same."),
        .safetyMargin: .init(
            grey: "How much stronger than needed",
            info: "200 % means the part holds twice your loads before it breaks. Higher gives thicker members. 150 % is the "
                + "least. Printing's weaker layers and infill are already counted."),
        .plate: .init(
            grey: "Which side sits down",
            info: "Which way is up on the printer bed. It decides the layer direction, which decides the printed strength."),
        .calmSurface: .init(
            grey: "Smooths small surface bumps",
            info: CalmSurface.info),
    ]

    /// RED CONTROL (tests): the plan's first drafts' long lines (the (i)'s first sentence under the row).
    nonisolated(unsafe) static var controlLongGreyLines = false
    /// RED CONTROL (tests): a row drawn with no (i).
    nonisolated(unsafe) static var controlNoInfo: TopologySetupRow? = nil

    /// ★ Step 18: while this build's engine refuses the soft floor, its (i) says when it comes (the row is Off, disabled).
    public static let softFloorComing = " Soft floor arrives with the next engine update."

    public static func entry(_ row: TopologySetupRow) -> Entry? {
        guard let e = entries[row] else { return nil }
        var info = controlNoInfo == row ? "" : e.info
        if row == .softFloor, !info.isEmpty, !CarveSettings.softFloorInThisBuild { info += softFloorComing }
        guard controlLongGreyLines else { return Entry(grey: e.grey, info: info) }
        return Entry(grey: e.info.components(separatedBy: ". ").first ?? e.info, info: info)
    }

    /// ★ his 11-29: "include a little breakdown of what the words mean like how we do in the Lattice settings at the very
    /// top, too" — behind one short link (his 11-20: never open by default).
    public static let glossaryLink = OrganicSettingsHelp.glossaryLink
    public static let glossaryTitle = OrganicSettingsHelp.glossaryTitle
    public static let glossary = [
        "Version: one result of a run. A run gives you one or more versions to compare.",
        // ★ stage 7 step 16 (his 12-07 names): the two processes, in full; Minimize, Strengthen and Generative went with
        // their rows
        "Topology Optimization: moves plastic to where your loads need it as it slims the part down, and settles on one result.",
        "Generative Design: only removes plastic, starting from several shapes, and gives a result from each start.",
        "Start: the shape a Generative Design run begins from. Start 1 is always the main blob, a rounded shape that joins all "
            + "your parts.",
        "Member: one bar or branch of the designed part.",
        "Full strength check: the complete strength analysis a finished part gets.",
        "Safety margin: how many times your load the part is built to hold. 200 % holds twice your load.",
        "Protect: faces that come out exactly as you drew them. Protect skin: how deep under those faces stays as drawn.",
        "Grow here: a box or cylinder the part may grow into. Keep empty: a space the part stays out of.",
        "Plate: the side of the part that sits on the printer bed.",
        "Infill: the pattern inside a printed part. Less infill prints lighter and weaker; the strength numbers count it.",
        "Quality: how finely the part is divided while it is designed. Finer catches thinner members and takes longer.",
        "Calm surface: smooths small bumps on the designed surface.",
    ].joined(separator: "\n\n")
}

/// "What these words mean" (the Lattice page's link, OrganicGlossaryLink, with this page's words).
struct TOSettingsGlossaryLink: View {
    var body: some View {
        Button { AppPopups.shared.help(TOSettingsHelp.glossaryTitle, TOSettingsHelp.glossary) } label: {
            Text(TOSettingsHelp.glossaryLink).font(.system(size: 12, weight: .semibold))
                .foregroundStyle(DS.Color.accent.color)
                .frame(minHeight: 44).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .background(DSParts.publish("toSettingsGlossary"))
        .accessibilityIdentifier("to-settings-glossary")
    }
}

// MARK: - the pool (the engine's pictures)

/// The pool's manifest (written by tools/to-settings-sample/make_pool.py) and the picture a row's value shows.
///
/// The pool runs the bracket once per value, ONE setting changed at a time from the defaults; a value the pool has not run
/// (a typed margin of 270 %, say) shows the nearest pooled run and the caption names the value shown.
public struct TOSettingsSample: Equatable, Sendable {
    public struct Picture: Codable, Equatable, Sendable {
        public let setting: String
        public let value: String
        public var number: Double? = nil
        /// The mesh file beside the manifest (TOSM: see `TOSettingsSample.readMesh`).
        public let mesh: String
        /// The printer bed drawn under this side ("z-", "x-" …), for Plate's pictures; nil: no bed.
        public var bed: String? = nil
    }
    public struct Manifest: Codable, Equatable, Sendable {
        public var format: Int
        /// ★ THE PLACEHOLDER: true until the pool has run (the plain bracket, no engine run). Never said on screen.
        public var placeholder: Bool
        /// The engine the pool ran on (`topopt-cli --version`'s fingerprint); nil on the placeholder.
        public var engine: String? = nil
        public var defaults: [String: String]
        public var pictures: [Picture]
    }

    /// What the page asks for: a row's setting and its value now.
    public struct Ask: Equatable, Sendable {
        public let setting: String
        public let value: String
        public var number: Double? = nil
        public init(setting: String, value: String, number: Double? = nil) {
            self.setting = setting; self.value = value; self.number = number
        }
        public static let defaults = Ask(setting: "default", value: "")
    }

    public let manifest: Manifest

    public init(manifest: Manifest) { self.manifest = manifest }

    /// The picture for an ask: the setting's pooled value (the nearest number when it has one), else the default run.
    public func picture(for ask: Ask) -> Picture? {
        let base = manifest.pictures.first { $0.setting == "default" }
        let same = manifest.pictures.filter { $0.setting == ask.setting && $0.value == ask.value }
        if let n = ask.number {
            var near = same.filter { $0.number != nil }
            // the default run stands for the setting's default number (Safety margin's 150 %)
            if let base, let d = manifest.defaults[ask.setting].flatMap(Double.init) {
                near.append(Picture(setting: ask.setting, value: ask.value, number: d, mesh: base.mesh, bed: base.bed))
            }
            if let best = near.min(by: { abs(($0.number ?? 0) - n) < abs(($1.number ?? 0) - n) }) { return best }
        }
        return same.first ?? base
    }

    /// The caption over the picture: the row's name and the value shown (at most 5 words); "Shown at …" when the pool's
    /// nearest differs from the row's value. The placeholder says "Sample bracket".
    public func caption(for ask: Ask, title: String, words: String) -> String {
        guard !manifest.placeholder else { return TOSettingsSample.placeholderCaption }
        guard let n = ask.number, let p = picture(for: ask), let pn = p.number, abs(pn - n) > 1e-9 else {
            return ask.setting == "default" ? TOSettingsSample.defaultCaption : "\(title) \u{00B7} \(words)"
        }
        return "Shown at \(TOSettingsSample.numberWords(ask.setting, pn))"
    }

    /// ★ His pool rulings (release 28): what the page offers that has its own picture — every value of each row but its
    /// default (the default run's picture). Safety margin: the menu's three presets only (SafetyMargin.presets, 150 % being the
    /// default run); no other number. Calm surface: none ("No need"): its row shows the default bracket.
    /// ★ Stage 7 step 16: Plastic and Generative went with their rows (his fork 2 pick b). The stage 7 rows have no pictures
    /// yet (their runs need the carve job, steps 9 and 18): they show the default bracket, as Calm surface does.
    public static var offered: [Ask] {
        [Ask(setting: "quality", value: "balanced"), Ask(setting: "quality", value: "fine"),
         Ask(setting: "plate", value: "as_placed"), Ask(setting: "plate", value: "chosen_face")]
            + SafetyMargin.presets.map(\.value).filter { abs($0 - SafetyMargin.defaultValue) > 1e-9 }
                .map { Ask(setting: "safety_margin", value: "", number: $0) }
    }

    public static let placeholderCaption = "Sample bracket"
    public static let defaultCaption = "Sample bracket"

    static func numberWords(_ setting: String, _ n: Double) -> String {
        setting == "safety_margin" ? String(format: "%.0f %%", n * 100) : String(format: "%.0f %%", n)
    }

    // MARK: the shipped pool

    /// The pool shipped in the app (Sources/TopOptFlows/TOSettingsSample/).
    static var folder: URL? { Bundle.module.url(forResource: "TOSettingsSample", withExtension: nil) }

    /// The shipped manifest, read once; nil when unreadable.
    static let shipped: TOSettingsSample? = {
        guard let url = folder?.appendingPathComponent("manifest.json"), let data = try? Data(contentsOf: url),
              let m = try? JSONDecoder().decode(Manifest.self, from: data) else { return nil }
        return TOSettingsSample(manifest: m)
    }()

    // MARK: TOSM, the pool's mesh file

    /// "TOSM" · u32 version (1) · u32 vertex count · u32 triangle count · f32 xyz per vertex · u32 three per triangle,
    /// little-endian (make_pool.py writes it: welded and thinned, a few hundred KB a picture).
    static func readMesh(_ data: Data) -> (positions: [Float], indices: [Int32])? {
        guard data.count >= 16, data.prefix(4) == Data("TOSM".utf8) else { return nil }
        func u32(_ o: Int) -> UInt32 { data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: o, as: UInt32.self) }.littleEndian }
        guard u32(4) == 1 else { return nil }
        let nv = Int(u32(8)), nt = Int(u32(12))
        guard nv > 0, nt > 0, data.count == 16 + nv * 12 + nt * 12 else { return nil }
        var pos = [Float](repeating: 0, count: nv * 3)
        var idx = [Int32](repeating: 0, count: nt * 3)
        data.withUnsafeBytes { raw in
            for i in 0..<(nv * 3) { pos[i] = Float(bitPattern: raw.loadUnaligned(fromByteOffset: 16 + i * 4, as: UInt32.self).littleEndian) }
            let o = 16 + nv * 12
            for i in 0..<(nt * 3) { idx[i] = Int32(bitPattern: raw.loadUnaligned(fromByteOffset: o + i * 4, as: UInt32.self).littleEndian) }
        }
        guard idx.allSatisfy({ $0 >= 0 && Int($0) < nv }) else { return nil }
        return (pos, idx)
    }

    /// Turn the part so `side` ("x-", "y+", …) faces down, and lay a thin bed under it (Plate's pictures).
    static func withBed(_ positions: [Float], _ indices: [Int32], side: String) -> (positions: [Float], indices: [Int32]) {
        guard side.count == 2, let axis = ["x": 0, "y": 1, "z": 2][String(side.prefix(1))] else { return (positions, indices) }
        let sign: Float = side.last == "+" ? 1 : -1
        // a quarter turn that takes the side's outward normal to −z
        func turn(_ p: SIMD3<Float>) -> SIMD3<Float> {
            switch (axis, sign) {
            case (0, -1): return SIMD3(-p.z, p.y, p.x)
            case (0, 1): return SIMD3(p.z, p.y, -p.x)
            case (1, -1): return SIMD3(p.x, -p.z, p.y)
            case (1, 1): return SIMD3(p.x, p.z, -p.y)
            case (2, 1): return SIMD3(p.x, -p.y, -p.z)
            default: return p
            }
        }
        var out = [Float](); out.reserveCapacity(positions.count + 24)
        var lo = SIMD3<Float>(repeating: .greatestFiniteMagnitude), hi = -lo
        for i in stride(from: 0, to: positions.count - 2, by: 3) {
            let q = turn(SIMD3(positions[i], positions[i + 1], positions[i + 2]))
            out += [q.x, q.y, q.z]; lo = simd_min(lo, q); hi = simd_max(hi, q)
        }
        let span = hi - lo, pad = Swift.max(span.x, span.y) * 0.15, t = Swift.max(0.5, Swift.max(span.x, span.y) * 0.03)
        let b0 = SIMD3<Float>(lo.x - pad, lo.y - pad, lo.z - t), b1 = SIMD3<Float>(hi.x + pad, hi.y + pad, lo.z)
        let base = Int32(out.count / 3)
        for k in 0..<8 {
            let c = SIMD3<Float>(k & 1 == 0 ? b0.x : b1.x, k & 2 == 0 ? b0.y : b1.y, k & 4 == 0 ? b0.z : b1.z)
            out += [c.x, c.y, c.z]
        }
        let box: [Int32] = [0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5]
        return (out, indices + box.map { $0 + base })
    }

    /// The bracket is Z-up (as core runs it, the wall at y = 0, the arm along +y); the viewer is Y-up and its first view looks
    /// from +x, +y, +z (OrbitCamera's 45° / 30°). Up stays up and the arm's side faces the camera, so the space under the arm,
    /// where the engine grows, is in view: (x, y, z) → (−x, z, y), a proper turn.
    static func facingTheCamera(_ p: [Float]) -> [Float] {
        var out = p
        for i in stride(from: 0, to: p.count - 2, by: 3) {
            out[i] = -p[i]; out[i + 1] = p[i + 2]; out[i + 2] = p[i + 1]
        }
        return out
    }

    /// The picture's image, rendered once per mesh and bed (MeshThumbnail, the Library's renderer) and kept.
    @MainActor static func image(_ p: Picture) -> CGImage? {
        let key = p.mesh + "|" + (p.bed ?? "")
        if let hit = images[key] { return hit }
        guard let url = folder?.appendingPathComponent(p.mesh), let data = try? Data(contentsOf: url),
              var m = readMesh(data) else { return nil }
        if let bed = p.bed { m = withBed(m.positions, m.indices, side: bed) }
        let mesh = ViewerMesh(vertices: facingTheCamera(m.positions), indices: m.indices, faceIDs: [])
        let img = MeshThumbnail.cgImage(for: mesh, size: 720, transparent: true)
        images[key] = img
        return img
    }
    @MainActor private static var images: [String: CGImage] = [:]
}

// MARK: - the page

struct TOSettingsPage: View {
    /// The rows shown (TopologySetupRow.page(process:)).
    let rows: [TopologySetupRow]
    /// THE PANEL'S OWN CONTROL for a row (WorkspacePlaceholder.topologySettingsValue).
    let control: (TopologySetupRow) -> AnyView
    /// What the panel draws under a row (Plate's picture, Calm surface's Manual fields, a custom Safety margin), or nil.
    let drawer: (TopologySetupRow) -> AnyView?
    let reset: () -> Void
    /// ★ Release 30: the live sample (plan 2) and its Refresh.
    var refresh: () -> Void = {}
    /// The page's own state around the sample (Full screen, where it leaves the sample room): never the moving sample, so
    /// the panel does not redraw while it moves (the independent review's finding 2).
    @ObservedObject var sampleView = TOSampleViewState.shared

    @State private var panelOpen = true
    @State private var panelHeight: CGFloat = 0
    @State private var resetAsk = false

    static let panelTitle = "Settings"   // plan.md "The page": the header reads "Settings"
    static var panelWidth: CGFloat { PageChrome.widePanelWidth }

    /// RED CONTROL (tests): the Lattice page's chrome copied whole — its part / group folder tabs and its view switch.
    nonisolated(unsafe) static var controlLatticeChrome = false
    /// RED CONTROL (tests): the page draws its own copy of each value instead of the panel's control.
    nonisolated(unsafe) static var controlOwnCopies = false

    /// Test hook: the rows the PANEL'S control function drew, while a test records (FlexibleSaid.recording).
    nonisolated(unsafe) static var drawnByPanelControl: Set<TopologySetupRow> = []
    static func noteControl(_ row: TopologySetupRow) { if FlexibleSaid.recording { drawnByPanelControl.insert(row) } }

    var body: some View {
        // ★ release 30 (his same-ratios rule, plan 2's m6b): the page — the Settings panel and the sample's words and controls
        // — is laid out at the 13-inch size and scaled evenly as ONE piece, so on the 11-inch it is the 13-inch page at 0.79
        // (before, only the sample scaled: the panel stayed full size and was cut, and "Sample bracket" came out smaller than
        // "Settings"). The workspace's chrome above it is drawn unscaled, so the page keeps its 13-inch place under it (the
        // panel's corner at the same screen point); every touch area stays 44 pt on the screen (dsTouchScale).
        GeometryReader { geo in
            let k = TOSampleLayout.scale(geo.size)
            let page = CGSize(width: geo.size.width / k, height: geo.size.height / k)
            let portrait = geo.size.width < geo.size.height
            let panelTop = PageChrome.panelTop / k, panelLeft = PageChrome.edge / k
            let band = Swift.max(DSParts.headerHeight, page.height - panelTop - PageChrome.panelBottom)
            // where the page leaves the sample room, in screen points (the 3D layer under the chrome reads it)
            let place = sampleView.fullScreen
                ? TOSamplePlace(left: 0, top: TOSampleLayout.fullScreenTop * k)
                : portrait ? TOSamplePlace(left: 0, top: PageChrome.panelTop + (panelHeight + DS.Space.l) * k)
                : TOSamplePlace(left: PageChrome.edge + Self.panelWidth * k, top: PageChrome.panelTop)
            ZStack(alignment: .topLeading) {
                // ★ release 30 (plan 2): the live sample's words and controls; its 3D view is drawn under the workspace's
                // chrome (TOSampleScene, in the cover's place)
                TOSampleStage(player: .shared, left: place.left / k, top: place.top / k, refresh: refresh, k: k, page: page)
                    .background(DSParts.publish("toSettingsSample"))
                    .onAppear { if sampleView.place != place { sampleView.place = place } }
                    .onChange(of: place) { if sampleView.place != $0 { sampleView.place = $0 } }
                if Self.controlLatticeChrome {
                    Color.clear.frame(width: 44, height: 44).background(CornerPairStyle.publish("latticeViewSwitch"))
                        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top).padding(.top, panelTop)
                }
                if !sampleView.fullScreen {
                panel(hug: portrait)
                    .frame(height: portrait ? nil : band)
                    .frame(maxHeight: portrait ? Swift.min(band, page.height * 0.62) : nil, alignment: .top)
                    .padding(.leading, panelLeft).padding(.top, panelTop)
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
                    .transition(.move(edge: .leading).combined(with: .opacity))
                }
            }
            .frame(width: page.width, height: page.height, alignment: .topLeading)
            .environment(\.dsTouchScale, k)
            .scaleEffect(k, anchor: .topLeading)
            .frame(width: geo.size.width, height: geo.size.height, alignment: .topLeading)
        }
        .onDisappear { sampleView.fullScreen = false }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("to-settings-page")
    }

    private var shape: RoundedRectangle {
        RoundedRectangle(cornerRadius: panelOpen ? DSParts.panelRadius : DSParts.headerHeight / 2, style: .continuous)
    }

    /// The Lattice page's panel (latticePanel): header, then the rows, scrolling; no folder tabs beside them.
    private func panel(hug: Bool) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            header
            if panelOpen {
                Group {
                    if hug { FlexibleHugHeight { rowsScroll } } else { rowsScroll.frame(maxHeight: .infinity) }
                }
                .overlay(alignment: .top) { Rectangle().fill(DS.Color.strokeSubtle.color).frame(height: 1) }
            }
        }
        .frame(width: Self.panelWidth, alignment: .leading)
        .frame(maxHeight: panelOpen && !hug ? .infinity : nil, alignment: .top)
        .background(CornerPairStyle.publish("toSettingsPanel"))
        .background(shape.fill(DS.Surface.panel.color))
        .overlay(shape.strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
        .clipShape(shape)
        .dsShadow(DS.Shadow.panel)
        .background(GeometryReader { g in
            Color.clear.onAppear { panelHeight = g.size.height }.onChange(of: g.size.height) { panelHeight = $0 }
        })
        .frame(maxHeight: .infinity, alignment: .top)
    }

    /// Chevron + "Settings" (design-system §4.3: nothing else). A tap folds it to this line. ★ Release 30: a shared touch
    /// target, so the page scaled down on the 11-inch still gives it 44 pt on the screen.
    private var header: some View {
        DSTouchTarget("toSettingsHeader") { pad in headerButton(pad) }
    }

    private func headerButton(_ pad: DSTouchGrowth) -> some View {
        Button { withAnimation(DS.Motion.sheetIn) { panelOpen.toggle() } } label: {
            HStack(spacing: 8) {
                Image(systemName: "chevron.down").font(.system(size: 12, weight: .bold))
                    .foregroundStyle(DS.Color.textSecondary.color)
                    .rotationEffect(.degrees(panelOpen ? 0 : -90))
                    .frame(width: 18)
                Text(Self.panelTitle).font(.system(size: 14.5, weight: .semibold))
                    .foregroundStyle(DS.Color.textPrimary.color).lineLimit(1)
                Spacer(minLength: 8)
            }
            .padding(.horizontal, 14)
            .frame(height: DSParts.headerHeight)
            .contentShape(Rectangle())
            .dsTouchPadding(pad)
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("to-settings-header")
    }

    private var rowsScroll: some View {
        HStack(alignment: .top, spacing: 0) {
            if Self.controlLatticeChrome {
                DSFolderTabs([DSFolderTabs.Tab(id: "part", title: "Part")], selected: "part", key: "lattice-page-tab",
                             pick: { _ in })
            }
            ScrollView(.vertical, showsIndicators: true) {
                VStack(alignment: .leading, spacing: DS.Space.m) {
                    topRow
                    ForEach(mainRows, id: \.self) { row($0) }
                    // ★ stage 7 step 16 follow-up (his 12-08 ruling): the Finish section, its own heading below the rows
                    if !finishRows.isEmpty {
                        finishHeading
                        ForEach(finishRows, id: \.self) { row($0) }
                    }
                }
                .padding(.horizontal, 14).padding(.top, 4).padding(.bottom, 12)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
    }

    /// The rows above the Finish section, and the Finish section's own (TopologySetupRow.finishRows), each in page order.
    private var mainRows: [TopologySetupRow] { rows.filter { !TopologySetupRow.finishRows.contains($0) } }
    private var finishRows: [TopologySetupRow] { rows.filter { TopologySetupRow.finishRows.contains($0) } }

    /// "Finish": the section's heading, a line above it (the panel's own header type).
    private var finishHeading: some View {
        VStack(alignment: .leading, spacing: DS.Space.s) {
            Rectangle().fill(DS.Color.strokeSubtle.color).frame(height: 1)
            Text(TopologySetupRow.finishHeading)
                .font(.system(size: 14.5, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color)
                .saidWhole(TopologySetupRow.finishHeading)
        }
        .padding(.top, DS.Space.s)
        .background(DSParts.publish("toSettingsFinish"))
        .accessibilityIdentifier("to-settings-finish")
    }

    /// "What these words mean" at the very top (his 11-29), and Reset all at the right (the Lattice page's, asked in place).
    private var topRow: some View {
        HStack(spacing: DS.Space.s) {
            TOSettingsGlossaryLink()
                .opacity(resetAsk ? 0 : 1).allowsHitTesting(!resetAsk)
            Spacer(minLength: 0)
            Button { resetAsk = true } label: {
                Text(FlexibleSettingsExit.resetButton)
                    .font(.system(size: 12.5, weight: .semibold)).foregroundStyle(DS.Color.accent.color)
                    .padding(.horizontal, 6).frame(height: 30)
                    .frame(minWidth: FlexibleTargets.least, minHeight: FlexibleTargets.least)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .modifier(FlexibleConfirmInPlace(asking: resetAsk, question: FlexibleSettingsExit.resetAsk,
                                             destructive: FlexibleSettingsExit.resetConfirm, keep: FlexibleSettingsExit.resetCancel,
                                             confirmKey: "toSettingsResetConfirm", keepKey: "toSettingsResetCancel",
                                             questionID: "to-settings-reset-ask",
                                             confirm: { resetAsk = false; reset() },
                                             cancel: { resetAsk = false }))
            .background(DSParts.publish("toSettingsResetAll"))   // ★ stage 7 step 16: a real tap in the hosted tests
            .accessibilityIdentifier("to-settings-reset-all")
        }
    }

    /// One row: its name and (i), the panel's own control at the right (44 pt); its grey line under it; then what the panel
    /// draws under it.
    private func row(_ r: TopologySetupRow) -> some View {
        let e = TOSettingsHelp.entry(r)
        return VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: DS.Space.s) {
                HStack(spacing: 0) {
                    Text(r.title).dsStyle(DS.TypeScale.caption).fontWeight(.semibold).lineLimit(1).minimumScaleFactor(0.85)
                        .fixedSize()
                        .saidWhole(r.title)   // ★ stage 7 step 16: what the page says (tests record it; no AX tree there)
                    if let e, !e.info.isEmpty {
                        AppInfoButton(title: r.title, text: e.info, label: "About \(r.title)", id: "to-settings-info-\(r.rawValue)")
                            .background(DSParts.publish("toSettingsInfo-\(r.rawValue)"))
                    }
                }
                Spacer(minLength: DS.Space.s)
                if Self.controlOwnCopies { Text(r.title).dsStyle(DS.TypeScale.caption) } else { control(r) }
            }
            .frame(minHeight: 44)
            if let e {
                let _ = LatticeCaptions.record(e.grey)   // the grey lines drawn, while a test records
                Text(e.grey).font(.system(size: 11.5)).foregroundStyle(DS.Color.textTertiary.color)
                    .lineLimit(2).fixedSize(horizontal: false, vertical: true)
                    .said(e.grey)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(DSParts.publish("toSettingsGrey-\(r.rawValue)"))
                    .accessibilityIdentifier("to-settings-grey-\(r.rawValue)")
            }
            if let d = drawer(r) { d.padding(.top, DS.Space.s) }
        }
        .background(DSParts.publish("toSettingsRow-\(r.rawValue)"))
        .accessibilityIdentifier("to-settings-row-\(r.rawValue)")
    }
}
