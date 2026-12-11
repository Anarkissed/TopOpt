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
        guard run.pick != nil else { return frameMesh }
        return morphTo ?? frameMesh
    }

    /// The finishing shapes, newest last (the target of the next morph).
    private var finishingTarget: ViewerMesh? { finishedMesh ?? engineMesh ?? frameMesh }

    public var body: some View {
        GeometryReader { geo in
        ZStack(alignment: .bottom) {
            DS.Color.background.color.ignoresSafeArea()
            MetalMeshView(mesh: displayed, camera: camera).ignoresSafeArea()
            if run.pick != nil, let from = morphFrom, let start = morphStart {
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
            if generative, run.pick == nil { versionsList }
            if let flow = run.pick {
                // ★ his 12-11 words: straight to Results; "Finishing carve" with its carving icon, the picked shape behind it
                CarveFinishingWatch(flow: flow, store: run.store, engineMesh: $engineMesh, finishedMesh: $finishedMesh,
                                    holdSeconds: Self.morphSeconds + 0.3,
                                    onEnd: { run.closePick() },
                                    onHolds: { r, m in onFinished?(flow, r, m) })
                    .padding(.bottom, DS.Space.l + 24)
                    .background(GeometryReader { d in Color.clear.preference(key: CarveDockHeightKey.self, value: d.size.height + 24) })
            } else {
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
            finishedMesh = nil; engineMesh = nil; morphTo = nil; morphFrom = nil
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
                           isEnabled: s.map { $0.track.canPick($0.frame) } == true && !run.isRunning) {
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
    let onHolds: (CarveFinishedResult, ViewerMesh) -> Void

    var body: some View {
        HStack(spacing: 16) {
            CarvingProgressIcon().frame(width: 40, height: 40)
            Text(CarveResultsWords.finishingCarve).font(.system(size: 22, weight: .semibold))
                .foregroundStyle(DS.Color.textPrimary.color)
        }
        .padding(.horizontal, 28).padding(.vertical, 16)
        .background(Capsule(style: .continuous).fill(DS.Surface.menu.color))
        .overlay(Capsule(style: .continuous).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
        .dsShadow(DS.Shadow.panel)
        .background(DSParts.publish("carveFinishingLine"))
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("carve-finishing-line")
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

/// ★ his 12-11 words: "a unique progress icon that matches the theme of carving" — a gouge cutting a groove along a block,
/// chips flying off behind it, one pass every 1.6 s.
struct CarvingProgressIcon: View {
    var body: some View {
        TimelineView(.animation) { tl in
            Canvas { ctx, size in
                let w = size.width, h = size.height
                let p = tl.date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 1.6) / 1.6
                let block = CGRect(x: w * 0.08, y: h * 0.42, width: w * 0.84, height: h * 0.48)
                let x = block.minX + block.width * p
                ctx.drawLayer { l in
                    l.fill(Path(roundedRect: block, cornerRadius: 5), with: .color(DS.Color.accent.color))
                    l.blendMode = .destinationOut
                    l.fill(Path(roundedRect: CGRect(x: block.minX - 2, y: block.minY - 2, width: x - block.minX + 2,
                                                    height: h * 0.17), cornerRadius: 3), with: .color(.black))
                    l.fill(Path(ellipseIn: CGRect(x: x - h * 0.1, y: block.minY - h * 0.05, width: h * 0.2, height: h * 0.2)),
                           with: .color(.black))
                }
                var gouge = Path()
                gouge.move(to: CGPoint(x: x, y: block.minY + h * 0.05))
                gouge.addLine(to: CGPoint(x: x + w * 0.24, y: block.minY - h * 0.34))
                ctx.stroke(gouge, with: .color(DS.Color.textPrimary.color), style: StrokeStyle(lineWidth: 3.5, lineCap: .round))
                for i in 0..<3 {
                    let a = (p * 3 + Double(i) / 3).truncatingRemainder(dividingBy: 1)
                    var c = ctx
                    c.opacity = 1 - a
                    c.fill(Path(ellipseIn: CGRect(x: x - w * 0.04 - a * w * (i == 1 ? 0.18 : 0.28), y: block.minY - h * 0.08 - a * h * 0.4,
                                                  width: 4, height: 4)), with: .color(DS.Color.accent.color))
                }
            }
        }
        .accessibilityHidden(true)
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
    public static let backToPath = "Back to the path"
    /// ★ his 12-11 words, while a picked shape is finished.
    public static let finishingCarve = "Finishing carve"
    /// ★ his 12-11 words: the Results page's "^" menu item for a picked carve shape.
    public static let reselectCarvedShape = "Re-select Carved Shape"
    public static func start(_ n: Int) -> String { "Start \(n)" }
    public static func mirrorNumber(_ n: Int) -> String { "Mirror \(n)" }

    /// The frame's name: the start, a step's end, a round within a step, the path's end.
    public static func title(_ f: CarveTimelineFrame, of t: CarveTimelineTrack) -> String {
        if f.index == t.frames.first?.index, f.step == 0, !f.isStepEnd, t.frames.count > 1 {
            return "The start, before any carving"
        }
        if f.index == t.frames.last?.index, t.ended { return "The end of the path" }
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
