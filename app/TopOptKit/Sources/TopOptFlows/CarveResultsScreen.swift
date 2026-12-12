// CarveResultsScreen.swift — ★ Stage 7 step 21 (his 12-11 ruling: "it should be on the RESULTS PAGE … LARGE so you can
// actually SEE THE MODEL, and with the ability to switch between different versions if it's the Generative Design"):
// Topology's Results page for a carve run, in the Results page's own style. The model IS the screen (the app's viewer and
// the app's camera, his angle and zoom kept as the frames swap, Ortho / Perspective followed); one dock over the bottom
// holds the frame's name and numbers, ◀ Play ▶ with the timeline bar (step 19), "Frame N of M" and "Pick this shape";
// Generative Design's starts switch in the dock. After a pick the same viewer shows the finished shape (Picked | Finished,
// and Mirror's two), with Export, Send to Lattice and Mirror in the dock. Frames swap, never morph (his "just swap").
import SwiftUI
import TopOptDesign
import TopOptKit

public struct CarveResultsScreen: View {
    @ObservedObject var run: CarveRun
    @ObservedObject var camera: OrbitCameraModel
    let projectName: String
    /// The workspace's top-left block (Library, the name) and its tab row, where every page has them; scaled with this page.
    let topLeftBlock: AnyView?

    @State private var engineMesh: ViewerMesh?
    /// ★ his 12-11 words: "Run in the Background" (Organic's): the card hides and the path is back; the finish goes on.
    @State private var finishingInBackground = false
    @State private var morphTo: ViewerMesh?
    @State private var morphFrom: ViewerMesh?
    @State private var morphStart: Date?
    @State private var dockHeight: CGFloat = 0
    @State private var frameMesh: ViewerMesh?
    @State private var finishedMesh: ViewerMesh?
    @State private var playing = false
    @State private var versionsOpen = true
    /// Each Generative Design start's line in the list: its best pickable frame's grams and strength.
    @State private var startLines: [CarveRunStart: (value: String, margin: Double?)] = [:]

    private var generative: Bool { run.bar?.process == .generativeDesign }
    /// ★ his 12-11 note: the list on the left (the versions: Generative Design's starts) — the Results page's own panel.
    private static let listWidth: CGFloat = 340
    /// The list starts just below the tab row (the tab row's own place and height, plus the app's gap).
    private static let listTop: CGFloat = StageCapsuleLayout.capsuleTop + StageCapsuleLayout.capsuleHeight + PageChrome.gap

    /// ★ his 12-11 note: a picked shape, once finished and holding, goes to the regular Results page (the workspace puts
    /// it there). Called once per pick.
    let onFinished: ((CarvePickFlow, CarveFinishedResult, ViewerMesh) -> Void)?

    public init(run: CarveRun, camera: OrbitCameraModel, projectName: String, topLeftBlock: AnyView? = nil,
                onFinished: ((CarvePickFlow, CarveFinishedResult, ViewerMesh) -> Void)? = nil) {
        self.run = run; self.camera = camera; self.projectName = projectName; self.topLeftBlock = topLeftBlock
        self.onFinished = onFinished
    }

    /// What the viewer draws: the bar's frame, or (after a pick, while it finishes) the newest shape: the picked frame, then
    /// the engine's updates, then the finished shape — each dissolving in over the last (his 12-11 words: "so it looks like
    /// it mutated to the new version").
    private var displayed: ViewerMesh? {
        guard run.pick != nil, !finishingInBackground else { return frameMesh }
        return morphTo ?? frameMesh
    }

    /// The finishing shapes, newest last (the target of the next morph).
    private var finishingTarget: ViewerMesh? { finishedMesh ?? engineMesh ?? frameMesh }

    public var body: some View {
        GeometryReader { geo in
        ZStack(alignment: .bottom) {
            DS.Color.background.color.ignoresSafeArea()
            MetalMeshView(mesh: displayed, camera: camera).ignoresSafeArea()
            if run.pick != nil, !finishingInBackground, let from = morphFrom, let start = morphStart {
                // the last shape fades out over the new one: a dissolve, the shape seems to change into the next
                TimelineView(.animation) { tl in
                    MetalMeshView(mesh: from, camera: camera)
                        .opacity(max(0, 1 - tl.date.timeIntervalSince(start) / Self.morphSeconds))
                }
                .ignoresSafeArea().allowsHitTesting(false)
            }
            // ★ his 12-11 rule: IDENTICAL on every screen ("a smaller screen is the larger screen, scaled down evenly"). The whole
            // page (the top-left block, the view cube, the list, the dock) is laid out at the reference size and scaled as one
            // piece with the screen; the model's place is set in the same shares (fitAboveDock).
            let k = Self.scale(geo.size)
            ZStack(alignment: .bottom) {
            if let topLeftBlock { topLeftBlock.frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading) }
            VStack(alignment: .trailing, spacing: DS.Space.s) {
                HStack(alignment: .top, spacing: DS.Space.s) {
                    ViewProjectionPair()   // Ortho | Perspective, as on every page
                        .padding(.top, (OrientationGizmoView.standardSize - ViewProjectionPair.height) / 2)
                    OrientationGizmoView(camera: camera)
                }
                HStack(spacing: DS.Space.s) {
                    viewButton(CarveResultsWords.front, "Front")
                    viewButton(CarveResultsWords.back, "Back")
                }
                Spacer()
            }
            .frame(maxWidth: .infinity, alignment: .trailing)
            .padding(.top, PageChrome.gizmoInset).padding(.trailing, PageChrome.gizmoInset)
            if generative, run.pick == nil || finishingInBackground { versionsList }
            if let flow = run.pick {
                // ★ his 12-11 words: straight to Results; "Finishing carve" with its carving icon, the picked shape behind it
                CarveFinishingWatch(flow: flow, store: run.store, engineMesh: $engineMesh, finishedMesh: $finishedMesh,
                                    holdSeconds: Self.morphSeconds + 0.3,
                                    onEnd: { run.closePick() },
                                    background: $finishingInBackground,
                                    onHolds: { r, m in onFinished?(flow, r, m) })
            }
            if run.pick == nil || finishingInBackground {
            VStack(alignment: .leading, spacing: 8) {
                Text(CarveResultsWords.hint).font(.system(size: 13)).foregroundStyle(DS.Color.textSecondary.color)
                    .padding(.leading, 6)
                pathDock
                .padding(18)
                .frame(maxWidth: 1120, alignment: .leading)
                .background(RoundedRectangle(cornerRadius: DS.Radius.panel, style: .continuous)
                    .fill(DS.Surface.menu.color))
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.panel, style: .continuous)
                    .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
                .dsShadow(DS.Shadow.panel)
            }
            .background(GeometryReader { d in Color.clear.preference(key: CarveDockHeightKey.self, value: d.size.height) })
            .padding(.horizontal, PageChrome.edge).padding(.bottom, DS.Space.l)
            }
            }
            .frame(width: geo.size.width / k, height: geo.size.height / k, alignment: .bottom)
            .scaleEffect(k, anchor: .topLeading)
            .frame(width: geo.size.width, height: geo.size.height, alignment: .topLeading)
        }
        .onPreferenceChange(CarveDockHeightKey.self) { dockHeight = $0 }
        // ★ the model as large as it can be: drawn in the view above the dock (the dock covers the bottom only)
        .onChange(of: geo.size.height + geo.size.width + dockHeight) { _ in fitAboveDock(geo.size) }
        .onChange(of: generative) { _ in fitAboveDock(geo.size) }
        .onAppear { fitAboveDock(geo.size) }
        .task(id: run.starts) { await loadStartLines() }
        }
        .onDisappear { camera.setFrameRegion(nil) }
        .transaction { $0.animation = nil }   // ★ his "live preview: just swap"
        .task(id: frameKey) { await loadFrame() }
        .onChange(of: run.pick == nil) { none in
            finishedMesh = nil; engineMesh = nil; morphTo = nil; morphFrom = nil; finishingInBackground = false
            if !none { morphTo = frameMesh }   // the picked frame first
        }
        .onChange(of: finishingTarget?.signature.contentHash) { _ in morph() }
        .onDisappear { playing = false }
        .background(DSParts.publish("carveResultsScreen"))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("carve-results-screen")
    }

    /// The size the page is drawn at (pictures 1–4 of his 12-11 mockup, the 13" with More Space); every other screen
    /// draws the same page scaled by the limiting side, so nothing changes its share of the screen.
    static let reference = CGSize(width: 1590, height: 1192)
    static func scale(_ size: CGSize) -> CGFloat {
        guard size.width > 0, size.height > 0 else { return 1 }
        return min(size.width / reference.width, size.height / reference.height)
    }

    /// The model drawn in the view above the dock (and right of the list), in shares of the page: the same on every screen.
    private func fitAboveDock(_ size: CGSize) {
        let k = Self.scale(size)
        let w = size.width / k, h = size.height / k   // the page in reference points
        guard h > 0, w > 0, dockHeight > 0 else { return }
        let bottom = Float(max(0.4, min(1, (h - dockHeight - DS.Space.l - 8) / h)))
        let left = generative ? Float(min(0.4, (PageChrome.edge + Self.listWidth + DS.Space.s) / w)) : 0
        camera.setFrameRegion(SIMD4<Float>(left, Float(130 / h), 1, bottom))   // below the top-left block
    }

    /// The versions on the left: one line per start, the shown one selected; a tap shows that start's path.
    private var versionsList: some View {
        let rows = run.starts.enumerated().map { i, s -> ResultsVersionRow in
            let l = startLines[s]
            return ResultsVersionRow(id: "start\(i + 1)", title: CarveResultsWords.start(i + 1), subtitle: l?.value ?? "",
                                     recommended: false, tabIndex: i, margin: l?.margin, massLabel: "", headline: "",
                                     value: l?.value ?? "")
        }
        let selected = run.bar.flatMap { b in run.starts.firstIndex(of: b.path.start) } ?? 0
        return ResultsVersionsPanel(rows: rows, selectedTab: selected, open: $versionsOpen,
                                    pick: { i in if run.starts.indices.contains(i) { choose(run.starts[i]) } })
            .frame(width: Self.listWidth)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
            .padding(.leading, PageChrome.edge).padding(.top, Self.listTop)
    }

    private func loadStartLines() async {
        let store = run.store, starts = run.starts
        let lines = await Task.detached { () -> [CarveRunStart: (value: String, margin: Double?)] in
            var out: [CarveRunStart: (value: String, margin: Double?)] = [:]
            for s in starts {
                guard let t = CarveTimelineTrack.load(s, from: store),
                      let f = t.frames.last(where: { t.canPick($0) }) ?? t.frames.last else { continue }
                let grams = f.grams.map { String(format: "%.0f g", $0) }
                let x = f.margin.map { String(format: $0 >= 10 ? "%.0f×" : "%.1f×", $0) }
                out[s] = ([grams, x].compactMap { $0 }.joined(separator: " · "), f.margin)
            }
            return out
        }.value
        startLines = lines
    }

    /// Before the shown shape changes: his angle, zoom and pan are put back once the new shape is framed.
    /// The dissolve to the newest finishing shape (his 12-11 words).
    static let morphSeconds: Double = 0.9
    private func morph() {
        guard run.pick != nil, let next = finishingTarget, next.signature.contentHash != morphTo?.signature.contentHash else { return }
        keepView()
        let start = Date()
        morphFrom = morphTo; morphStart = start; morphTo = next
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.morphSeconds) {
            if morphStart == start { morphFrom = nil; morphStart = nil }
        }
    }

    private func keepView() {
        if displayed != nil { camera.restore(VersionCameraPose(camera.camera)) }
    }

    // MARK: the path's dock

    private var shownFrame: (track: CarveTimelineTrack, frame: CarveTimelineFrame)? {
        run.bar?.shown(selected: run.selected, final: run.showFinal)
    }

    private var pathDock: some View {
        let s = shownFrame
        return VStack(alignment: .leading, spacing: 14) {
            HStack(alignment: .top, spacing: DS.Space.m) {
                VStack(alignment: .leading, spacing: 4) {
                    Text(s.map { CarveResultsWords.title($0.frame, of: $0.track) } ?? " ")
                        .font(.system(size: 19, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color)
                        .said(s.map { CarveResultsWords.title($0.frame, of: $0.track) } ?? "")
                    Text(s.flatMap { CarveResultsWords.grams($0.frame) } ?? " ")
                        .font(.system(size: 15)).foregroundStyle(DS.Color.textSecondary.color)
                }
                Spacer(minLength: DS.Space.m)
                Text(s.flatMap { CarveResultsWords.holds($0.frame) } ?? " ")
                    .font(.system(size: 21, weight: .bold)).foregroundStyle(DS.Color.textPrimary.color)
                    .accessibilityIdentifier("carve-results-holds")
            }
            if let bar = run.bar {
                CarveTimelineBar(model: bar, selected: $run.selected, showFinal: $run.showFinal,
                                 startPosition: 1, startCount: 0, onSelectStart: { _ in },
                                 showsPickRow: false, onTryAnotherStart: {}, onPick: { _, _ in })
                    .background(DSParts.publish("carveResultsBar"))
            }
            // ★ his 12-11: ◀ Play ▶ in the bottom-left corner, large enough for easy touch
            HStack(spacing: DS.Space.m) {
                HStack(spacing: 10) {
                    bigButton("backward.frame.fill", id: "back") { playing = false; _ = step(-1) }
                    bigButton(playing ? "pause.fill" : "play.fill", id: "play", primary: true) { togglePlay() }
                    bigButton("forward.frame.fill", id: "next") { playing = false; _ = step(1) }
                }
                Text(s.map { CarveResultsWords.frameCount($0.frame, of: $0.track) } ?? " ")
                    .font(.system(size: 15)).foregroundStyle(DS.Color.textSecondary.color)
                Spacer()
                if generative {
                    PillButton(CarveTimelineWords.tryAnotherStart, style: .secondary, isEnabled: !run.isRunning) {
                        run.tryAnotherStart()
                    }
                }
                PillButton(CarveResultsWords.pick, style: .primary,
                           isEnabled: s.map { $0.track.canPick($0.frame) } == true && !run.isRunning && run.pick == nil) {
                    playing = false
                    if let s { run.startPick(s.track, s.frame) }
                }
                .background(DSParts.publish("carveResultsPick"))
                .accessibilityIdentifier("carve-results-pick")
            }
        }
    }

    private func choose(_ s: CarveRunStart) {
        playing = false
        run.shownStart = s.run == run.job.run ? nil : s
        if s.run == run.job.run { run.shownSeed = s.seed }
        run.selected = nil
        run.reload()
        if run.selected == nil { run.selected = run.bar?.path.frames.last?.index }   // the new start's latest frame, shown
    }

    private func viewButton(_ title: String, _ id: String) -> some View {
        PillButton(title, style: .secondary) { camera.snap(toID: id) }
            .background(DS.Surface.panel.color.clipShape(Capsule()))
            .accessibilityIdentifier("carve-results-view-\(id)")
    }

    /// ◀, Play and ▶: 76 × 64 pt each, the play one in the accent.
    private func bigButton(_ image: String, id: String, primary: Bool = false, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: image).font(.system(size: 24, weight: .semibold))
                .foregroundStyle(primary ? Color.white : DS.Color.textPrimary.color)
                .frame(width: 76, height: 64)
                .background(RoundedRectangle(cornerRadius: 16, style: .continuous)
                    .fill(primary ? DS.Color.accent.color : DS.Color.fillSubtle.color))
                .contentShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
        }
        .buttonStyle(.plain)
        .accessibilityLabel(id == "play" ? (playing ? CarveResultsWords.pause : CarveResultsWords.play)
                            : id == "back" ? CarveResultsWords.previousFrame : CarveResultsWords.nextFrame)
        .accessibilityIdentifier("carve-results-\(id)")
        .background(DSParts.publish("carveResults-\(id)"))
    }

    // MARK: playing and stepping (the path's own frames; the bar follows)

    @discardableResult
    private func step(_ d: Int) -> Bool {
        guard let frames = run.bar?.path.frames, !frames.isEmpty else { return false }
        let i = frames.firstIndex { $0.index == run.selected } ?? frames.count - 1
        let n = i + d
        guard frames.indices.contains(n) else { return false }
        run.selected = frames[n].index
        return true
    }

    private func togglePlay() {
        playing.toggle()
        guard playing else { return }
        if let frames = run.bar?.path.frames, frames.last?.index == run.selected { run.selected = frames.first?.index }
        Task { @MainActor in
            while playing {
                try? await Task.sleep(nanoseconds: 120_000_000)
                guard playing else { break }
                if !step(1) { playing = false }
            }
        }
    }

    // MARK: the frame's shape, read off the main thread and swapped in

    private struct FrameKey: Hashable { let start: CarveRunStart; let index: Int }

    private var frameKey: FrameKey? { shownFrame.map { FrameKey(start: $0.track.start, index: $0.frame.index) } }

    private func loadFrame() async {
        guard let k = frameKey else { return }
        let store = run.store
        let mesh = await Task.detached { () -> ViewerMesh? in
            guard let m = try? store.mesh(k.start, frame: k.index) else { return nil }
            return ViewerMesh(vertices: m.vertices, indices: m.indices, faceIDs: [], smoothShaded: true)
        }.value
        if let mesh {   // the last shape stays up until the next is in (never a blank)
            keepView()
            frameMesh = mesh
        }
    }
}

/// ★ his 12-11 words: while a picked shape is finished, "Finishing carve" with a carving icon. It loads the engine's newest
/// shape and the finished one (the page dissolves to each), sends a finished shape that holds to the Results page once its
/// dissolve has played, and goes back to the path when the finish stops or does not pass (its centred pop-up says why).
struct CarveFinishingWatch: View {
    @ObservedObject var flow: CarvePickFlow
    let store: CarveFrameStore
    @Binding var engineMesh: ViewerMesh?
    @Binding var finishedMesh: ViewerMesh?
    let holdSeconds: Double
    let onEnd: () -> Void
    /// ★ his 12-11 words: "Run in the Background" minimises it to the top of the screen, as the optimize run's; a tap on
    /// the chip brings the card back. It keeps watching either way (the Results page opens when the shape is in).
    @Binding var background: Bool
    let onHolds: (CarveFinishedResult, ViewerMesh) -> Void
    @State private var started = Date()
    private var card: some View {
        // ★ his 12-11 words: a pop-up "large enough to actually have your eyes focus on the animation", where the dock was;
        // the Organic card's look (glass, the animation over its title, the time gone), its own carving scene
        // ★ his 12-11 words: the same height as before; the scene and title smaller to fit Organic's two buttons; the sides in
        GlassPanel {
            VStack(spacing: 0) {
                CarvingProgressScene().frame(width: 520, height: 187)
                    .background(DSParts.publish("carveFinishingScene"))
                Text(CarveResultsWords.finishingCarve).dsStyle(DS.TypeScale.headline).foregroundStyle(DS.Color.textPrimary.color)
                    .padding(.top, 10)
                TimelineView(.periodic(from: .now, by: 1)) { ctx in
                    Text(LatticeMacMakeCopy.clock(ctx.date.timeIntervalSince(started))).dsStyle(DS.TypeScale.body).monospacedDigit()
                        .foregroundStyle(DS.Color.textSecondary.color)
                }
                .padding(.top, 4)
                HStack(spacing: DS.Space.m) {
                    PillButton(LatticeMacMakeCopy.background, style: .secondary) { background = true }
                        .fixedSize()
                        .background(DSParts.publish("carveFinishingBackground"))
                        .accessibilityIdentifier("carve-finishing-background")
                    PillButton(LatticeMacMakeCopy.cancel, style: .secondary) { onEnd() }   // stops the finish: the path again
                        .fixedSize()
                        .background(DSParts.publish("carveFinishingCancel"))
                        .accessibilityIdentifier("carve-finishing-cancel")
                }
                .padding(.top, DS.Space.m)
            }
            .padding(.horizontal, DS.Space.xl2).padding(.vertical, DS.Space.xl)
            .frame(width: Self.width, height: Self.height)
        }
        .background(DSParts.publish("carveFinishingLine"))
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("carve-finishing-line")
    }

    /// The card's size: his 12-11 outline's height (as first built), its sides brought in.
    static let width: CGFloat = 700
    static let height: CGFloat = 332

    var body: some View {
        Group {
            if background {
                BackgroundWorkChip(title: CarveResultsWords.finishingCarve,
                                   time: { LatticeMacMakeCopy.clock($0.timeIntervalSince(started)) },
                                   key: "carveFinishingChip",
                                   icon: CarvingProgressScene().frame(width: 44, height: 20)) { background = false }
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
                    .padding(.top, DS.Space.xl3)
            } else {
                card
                    .padding(.bottom, DS.Space.l)
                    .background(GeometryReader { d in Color.clear.preference(key: CarveDockHeightKey.self, value: d.size.height) })
                    .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottom)
            }
        }
        .task(id: flow.engineFrames) {
            guard let s = flow.engineShape else { return }
            let mesh = await Task.detached { () -> ViewerMesh? in
                guard let t = CarveTimelineTrack.load(s, from: store), let last = t.frames.last,
                      let m = try? store.mesh(s, frame: last.index) else { return nil }
                return ViewerMesh(vertices: m.vertices, indices: m.indices, faceIDs: [], smoothShaded: true)
            }.value
            if let mesh { engineMesh = mesh }
        }
        .task(id: flow.result?.start) {
            guard let r = flow.result else { return }
            let url = r.fileURL
            let mesh = await Task.detached { CarveFinishedMesh.viewer(url) }.value
            guard let mesh else { return }
            finishedMesh = mesh
            guard r.holds else { return }
            try? await Task.sleep(nanoseconds: UInt64(holdSeconds * 1_000_000_000))   // the dissolve plays first
            if !Task.isCancelled { onHolds(r, mesh) }
        }
        .onChange(of: flow.phase) { p in
            switch p {
            case .failed, .error, .cancelled: onEnd()
            default: break
            }
        }
    }
}

/// ★ his 12-11 words: work sent to the background "should minimize to the top of the screen and show the progress and time
/// spent ... And if you tap it, it comes back" — the optimize run's chip (RunScreen's minimised chip: top centre, its run
/// and time, then "Tap to view"), for the carve finish and Organic's making.
struct BackgroundWorkChip<Icon: View>: View {
    let title: String
    let time: (Date) -> String
    let key: String
    let icon: Icon
    let tap: () -> Void

    var body: some View {
        Button(action: tap) {
            VStack(spacing: 1) {
                HStack(spacing: DS.Space.s) {
                    icon
                    Text(title).dsStyle(DS.TypeScale.footnote).fontWeight(.semibold).foregroundStyle(DS.Color.textPrimary.color)
                    Text("·").foregroundStyle(DS.Color.textTertiary.color)
                    TimelineView(.periodic(from: .now, by: 1)) { ctx in
                        Text(time(ctx.date)).dsStyle(DS.TypeScale.footnote).fontWeight(.semibold).monospacedDigit()
                            .foregroundStyle(DS.Color.textSecondary.color)
                    }
                }
                .lineLimit(1)
                Text("Tap to view").dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
            }
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
            .frame(minHeight: 44)
            .background(RoundedRectangle(cornerRadius: DS.Radius.panel, style: .continuous).fill(DS.Surface.sheet.color))
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panel, style: .continuous)
                .strokeBorder(DS.Color.strokeSheet.color, lineWidth: 1))
            .dsShadow(.panel)
        }
        .buttonStyle(.plain)
        .background(DSParts.publish(key))
        .accessibilityIdentifier(key)
    }
}

/// ★ his 12-11 words: "a unique progress icon that matches the theme of carving" (the Organic card's size and feel, its own
/// scene): a block of material on the floor; a spinning cutter sweeps across it in passes, chips flying off behind it, and a
/// bracket comes out of the block (an arch, two holes, rounded shoulders), each fresh cut edge lit blue. Carved, the shape
/// glows once, fades, and a new block is carved — every 7 s, for as long as the finish runs.
struct CarvingProgressScene: View {
    static let cycle = 7.0
    var body: some View {
        TimelineView(.animation) { ctx in
            Canvas { g, size in Self.draw(g, size, t: AppSettings.animationClock(ctx.date)) }   // still with Skip all animations
        }
        .accessibilityHidden(true)
    }

    /// What the carving takes away from the block `b`.
    static func cuts(_ b: CGRect) -> Path {
        var p = Path()
        p.addEllipse(in: CGRect(x: b.midX - b.width * 0.23, y: b.maxY - b.height * 0.6, width: b.width * 0.46, height: b.height * 1.1))
        let r = b.height * 0.14
        for cx in [b.minX + b.width * 0.2, b.maxX - b.width * 0.2] {
            p.addEllipse(in: CGRect(x: cx - r, y: b.minY + b.height * 0.32 - r, width: 2 * r, height: 2 * r))
        }
        p.addEllipse(in: CGRect(x: b.minX - b.width * 0.13, y: b.minY - b.height * 0.38, width: b.width * 0.32, height: b.height * 0.62))
        p.addEllipse(in: CGRect(x: b.maxX - b.width * 0.19, y: b.minY - b.height * 0.38, width: b.width * 0.32, height: b.height * 0.62))
        return p
    }

    static func draw(_ g: GraphicsContext, _ size: CGSize, t: Double) {
        let phase = t.truncatingRemainder(dividingBy: cycle) / cycle
        let carve = min(1, phase / 0.72)                                   // the cutter's pass, 72 % of the cycle
        let glow = phase < 0.72 ? 0 : min(1, (phase - 0.72) / 0.08)         // then the carved shape glows
        let fade = phase < 0.9 ? 1 : max(0, 1 - (phase - 0.9) / 0.1)       // and fades for the next block
        let b = CGRect(x: size.width * 0.2, y: size.height * 0.12, width: size.width * 0.6, height: size.height * 0.76)
        let front = b.minX - 8 + (b.width + 16) * carve
        let cuts = cuts(b)
        g.fill(Path(CGRect(x: size.width * 0.1, y: b.maxY, width: size.width * 0.8, height: 2)),
               with: .color(DS.Color.textPrimary.opacity(0.16).color))
        g.drawLayer { l in
            l.opacity = fade
            let block = Path(roundedRect: b, cornerRadius: 6)
            l.fill(block, with: .linearGradient(Gradient(colors: [Color(white: 0.9), Color(white: 0.66)]),
                                                startPoint: CGPoint(x: b.minX, y: b.minY), endPoint: CGPoint(x: b.maxX, y: b.maxY)))
            var cut = l
            cut.clip(to: Path(CGRect(x: 0, y: 0, width: front, height: size.height)))
            cut.blendMode = .destinationOut
            cut.fill(cuts, with: .color(.black))
            var edge = l
            edge.clip(to: block)
            if carve < 1 {   // the fresh cut, lit just behind the cutter
                edge.clip(to: Path(CGRect(x: front - size.width * 0.16, y: 0, width: size.width * 0.16, height: size.height)))
                edge.stroke(cuts, with: .color(DS.Color.accent.color), lineWidth: 3)
            } else {
                edge.stroke(cuts, with: .color(DS.Color.accent.color.opacity(0.35 + 0.65 * glow * (1 - (phase - 0.72) / 0.28))),
                            lineWidth: 3)
            }
        }
        guard carve < 1 else { return }
        // the cutter: a shaft down to a spinning bit, zig-zagging up and down the block in passes as it goes across
        let y = b.minY + b.height * (0.12 + 0.76 * (0.5 + 0.5 * sin(carve * .pi * 2 * 5)))
        var shaft = Path()
        shaft.move(to: CGPoint(x: front, y: y - size.height * 0.34))
        shaft.addLine(to: CGPoint(x: front, y: y))
        g.stroke(shaft, with: .color(DS.Color.textPrimary.opacity(0.85).color), style: StrokeStyle(lineWidth: 7, lineCap: .round))
        let r = size.height * 0.055
        g.fill(Path(ellipseIn: CGRect(x: front - r, y: y - r, width: 2 * r, height: 2 * r)), with: .color(DS.Color.accent.color))
        let spin = t * 14
        var flute = Path()
        flute.move(to: CGPoint(x: front - cos(spin) * r * 0.8, y: y - sin(spin) * r * 0.8))
        flute.addLine(to: CGPoint(x: front + cos(spin) * r * 0.8, y: y + sin(spin) * r * 0.8))
        g.stroke(flute, with: .color(.white.opacity(0.9)), style: StrokeStyle(lineWidth: 2, lineCap: .round))
        // the chips: thrown up and back from the bit, falling away
        for i in 0..<8 {
            let a = (t * 1.7 + Double(i) / 8).truncatingRemainder(dividingBy: 1)
            let spread = 0.55 + 0.45 * sin(Double(i) * 2.3)
            let cx = front - a * size.width * 0.13 * spread
            let cy = y - a * size.height * 0.42 * spread + a * a * size.height * 0.55
            let s = 3 + Double(i % 3)
            var c = g
            c.opacity = 1 - a
            c.fill(Path(roundedRect: CGRect(x: cx, y: cy, width: s, height: s * 0.7), cornerRadius: 1),
                   with: .color(Color(white: 0.85)))
        }
    }
}

private struct CarveDockHeightKey: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = max(value, nextValue()) }
}


// MARK: - the finished file's export (3MF for Bambu Studio; STL in the menu)

enum CarveFinishedExport {
    /// The export's file name: the project's name as the Files app keeps it (no slash or colon), never empty.
    static func stem(_ projectName: String) -> String {
        let safe = ChosenExport.fileSafe(projectName).trimmingCharacters(in: CharacterSet(charactersIn: "."))
        return (safe.isEmpty ? "TopOpt" : safe) + "-finished"
    }

    /// The 3MF, read, welded and written off the main thread.
    static func threeMF(_ r: CarveFinishedResult, projectName: String) async -> Result<URL, Error> {
        let stem = stem(projectName), title = projectName.isEmpty ? stem : projectName, src = r.fileURL
        return await Task.detached { () -> Result<URL, Error> in
            Result {
                guard let m = CarveFinishedMesh.read(src) else {
                    throw TopOptError(message: "the finished file did not read: \(src.lastPathComponent)")
                }
                let data = PartsThreeMF.write([PartsThreeMF.Object(name: stem, vertices: m.vertices, indices: m.indices)],
                                              title: title)
                let url = FileManager.default.temporaryDirectory.appendingPathComponent(stem + ".3mf")
                try data.write(to: url, options: .atomic)
                return url
            }
        }.value
    }

    static func stl(_ r: CarveFinishedResult?, projectName: String) -> Result<URL, Error>? {
        guard let r else { return nil }
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(stem(projectName) + ".stl")
        return Result {
            try? FileManager.default.removeItem(at: url)
            try FileManager.default.copyItem(at: r.fileURL, to: url)
            return url
        }
    }
}

extension CarveFinishedMesh {
    /// The finished file as the viewer draws it; nil when it does not read.
    nonisolated static func viewer(_ url: URL) -> ViewerMesh? {
        guard let m = read(url) else { return nil }
        return ViewerMesh(vertices: m.vertices, indices: m.indices, faceIDs: [], smoothShaded: true)
    }
}

// MARK: - the words (his own carve-path viewer's, 12-05, where they fit; every new one goes to him first)

public enum CarveResultsWords {
    public static let hint = "Drag to turn · pinch or scroll to zoom"
    public static let front = "Front"
    public static let back = "Back"
    public static let play = "Play"
    public static let pause = "Pause"
    public static let previousFrame = "Previous frame"
    public static let nextFrame = "Next frame"
    public static let pick = "Pick this shape"
    public static let backToCarve = "Back to the carve"   // ★ his 12-12 ruling: never "path" on screen
    /// ★ his 12-11 words, while a picked shape is finished.
    public static let finishingCarve = "Finishing carve"
    /// ★ his 12-11 words: the Results page's "^" menu item for a picked carve shape.
    public static let reselectCarvedShape = "Re-select Carved Shape"
    public static func start(_ n: Int) -> String { "Start \(n)" }
    public static func mirrorNumber(_ n: Int) -> String { "Mirror \(n)" }

    /// The frame's name: the start, a step's end, a round within a step, the carve's end.
    public static func title(_ f: CarveTimelineFrame, of t: CarveTimelineTrack) -> String {
        if f.index == t.frames.first?.index, f.step == 0, !f.isStepEnd, t.frames.count > 1 {
            return "The start, before any carving"
        }
        if f.index == t.frames.last?.index, t.ended { return "The end of the carve" }   // ★ his 12-12 ruling
        if f.isStepEnd { return "The end of step \(f.step + 1)" }
        return "Step \(f.step + 1), round \(f.round)"
    }

    /// "263 g printed · 1.26 of the blob" ("about" when the grams are an estimate).
    public static func grams(_ f: CarveTimelineFrame) -> String? {
        let share = String(format: "%.2f of the blob", f.share)
        guard let g = f.grams else { return share }
        return (f.gramsChecked ? "" : "about ") + String(format: "%.0f g printed", g) + " · " + share
    }

    /// "Holds 5.6× the load (checked)", or "Holds about 5.6× the load" for an estimate.
    public static func holds(_ f: CarveTimelineFrame) -> String? {
        guard let m = f.margin else { return nil }
        return f.marginChecked ? String(format: "Holds %.1f× the load (checked)", m)
            : String(format: "Holds about %.1f× the load", m)
    }

    /// "Frame 0 of 78 (the start)".
    public static func frameCount(_ f: CarveTimelineFrame, of t: CarveTimelineTrack) -> String {
        let i = t.frames.firstIndex { $0.index == f.index } ?? 0
        return "Frame \(i) of \(max(t.frames.count - 1, 0))" + (i == 0 ? " (the start)" : "")
    }
}
