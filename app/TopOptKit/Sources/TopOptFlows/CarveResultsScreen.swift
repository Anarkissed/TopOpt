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

    @State private var dockHeight: CGFloat = 0
    @State private var frameMesh: ViewerMesh?
    @State private var finishedMesh: ViewerMesh?
    @State private var mirrorMeshes: [String: ViewerMesh] = [:]
    @State private var shown: CarvePickShown = .picked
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

    /// What the viewer draws: the bar's frame, or (after a pick) the finished shape or one of Mirror's.
    private var displayed: ViewerMesh? {
        guard run.pick != nil else { return frameMesh }
        switch shown {
        case .picked: return frameMesh
        case .finished: return finishedMesh ?? frameMesh
        case .mirror(let r): return mirrorMeshes[r] ?? finishedMesh
        }
    }

    public var body: some View {
        GeometryReader { geo in
        ZStack(alignment: .bottom) {
            DS.Color.background.color.ignoresSafeArea()
            MetalMeshView(mesh: displayed, camera: camera).ignoresSafeArea()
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
            VStack(alignment: .leading, spacing: 8) {
                Text(CarveResultsWords.hint).font(.system(size: 13)).foregroundStyle(DS.Color.textSecondary.color)
                    .padding(.leading, 6)
                Group {
                    if let flow = run.pick {
                        CarvePickDock(flow: flow, run: run, projectName: projectName, shown: $shown,
                                      finishedMesh: $finishedMesh, mirrorMeshes: $mirrorMeshes, onFinished: onFinished)
                    } else {
                        pathDock
                    }
                }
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
        .onChange(of: shown) { _ in keepView() }
        .onChange(of: run.pick == nil) { none in if none { shown = .picked; finishedMesh = nil; mirrorMeshes = [:] } }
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
            if run.pick == nil || shown == .picked { keepView() }
            frameMesh = mesh
        }
    }
}

private struct CarveDockHeightKey: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value = max(value, nextValue()) }
}

/// What the viewer shows after a pick.
public enum CarvePickShown: Hashable {
    case picked, finished
    case mirror(String)   // a Mirror result, by its run
}

// MARK: - the pick's dock (on the same page, over the same viewer)

struct CarvePickDock: View {
    @ObservedObject var flow: CarvePickFlow
    @ObservedObject var run: CarveRun
    let projectName: String
    @Binding var shown: CarvePickShown
    @Binding var finishedMesh: ViewerMesh?
    @Binding var mirrorMeshes: [String: ViewerMesh]
    var onFinished: ((CarvePickFlow, CarveFinishedResult, ViewerMesh) -> Void)? = nil
    @State private var shareURLs: [URL] = []

    private var holding: CarveFinishedResult? { flow.result.flatMap { $0.holds ? $0 : nil } }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(alignment: .center, spacing: DS.Space.m) {
                segments
                Spacer(minLength: DS.Space.m)
                status
            }
            HStack(spacing: DS.Space.m) {
                PillButton(CarveResultsWords.backToPath, style: .secondary) { run.closePick() }
                    .accessibilityIdentifier("carve-results-back")
                Spacer()
                Menu {
                    Button(ResultsExportCopy.stlItem) { share(CarveFinishedExport.stl(holding, projectName: projectName)) }
                } label: {
                    Text(CarvePickWords.export).font(DS.TypeScale.bodyStrong.font).frame(minWidth: 96, minHeight: 44)
                } primaryAction: {
                    guard let r = holding else { return }
                    Task { share(await CarveFinishedExport.threeMF(r, projectName: projectName)) }
                }
                .disabled(holding == nil)
                .accessibilityIdentifier("carve-results-export")
                PillButton(CarvePickWords.sendToLattice, style: .primary,
                           isEnabled: holding != nil && run.canSendToLattice) {
                    if let r = holding { run.sendToLattice(r) }
                }
                .accessibilityIdentifier("carve-results-lattice")
                if CarvePickFlow.mirrorInThisBuild {
                    PillButton(CarvePickWords.mirror, style: .secondary, isEnabled: holding != nil && !flow.mirroring) {
                        Task { await flow.mirror() }
                    }
                    .accessibilityIdentifier("carve-results-mirror")
                }
            }
        }
        .task(id: flow.result?.start) {
            finishedMesh = nil
            guard let url = flow.result?.fileURL else { return }
            finishedMesh = await Task.detached { CarveFinishedMesh.viewer(url) }.value
            if finishedMesh != nil { shown = .finished }   // the finished shape, as soon as it is in
            if let m = finishedMesh, let r = holding { onFinished?(flow, r, m) }   // ★ then its own Results page
        }
        .task(id: flow.mirrors.map(\.start.run)) {
            for m in flow.mirrors where mirrorMeshes[m.start.run] == nil {
                let url = m.fileURL
                mirrorMeshes[m.start.run] = await Task.detached { CarveFinishedMesh.viewer(url) }.value
            }
        }
        .sheet(isPresented: Binding(get: { !shareURLs.isEmpty }, set: { if !$0 { shareURLs = [] } })) {
            if !shareURLs.isEmpty { ShareSheet(items: shareURLs) }
        }
        .background(DSParts.publish("carvePickDock"))
        .background(DSParts.publish(finishedMesh == nil ? "carvePickFinishedWaiting" : "carvePickFinishedIn"))
    }

    /// Picked | Finished (| Mirror 1 | Mirror 2): what the viewer shows, the app's segmented control.
    private var segments: some View {
        var items: [(String, CarvePickShown)] = [(CarvePickWords.picked, .picked), (CarvePickWords.finished, .finished)]
        for (i, m) in flow.mirrors.enumerated() { items.append((CarveResultsWords.mirrorNumber(i + 1), .mirror(m.start.run))) }
        return HStack(spacing: 2) {
            ForEach(items, id: \.1) { title, s in
                let on = s == shown
                Button { shown = s } label: {
                    Text(title).font(.system(size: 14, weight: .semibold))
                        .foregroundStyle(on ? DS.Color.textPrimary.color : DS.Color.textSecondary.color)
                        .padding(.horizontal, 14).frame(minWidth: 84, minHeight: 36)
                        .background(RoundedRectangle(cornerRadius: 9, style: .continuous)
                            .fill(on ? DS.Color.fillSelected.color : Color.clear))
                        .frame(minHeight: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(title + (on ? ", selected" : ""))
            }
        }
        .padding(2)
        .background(RoundedRectangle(cornerRadius: 11, style: .continuous).fill(DS.Color.fillSubtle.color))
    }

    /// The finish's numbers (its own full check), or what it is doing.
    @ViewBuilder private var status: some View {
        switch flow.phase {
        case .redoing, .finishing:
            HStack(spacing: 10) {
                ProgressView()
                Text(flow.phase == .redoing ? CarvePickWords.redoing : CarvePickWords.finishing)
                    .font(.system(size: 16, weight: .semibold)).foregroundStyle(DS.Color.textSecondary.color)
            }
        default:
            let line: String? = {
                switch shown {
                case .picked: return flow.picked?.numbers
                case .finished: return flow.result.flatMap { $0.lostParts > 0 ? CarvePickWords.losesAPart : $0.numbers }
                case .mirror(let r): return flow.mirrors.first { $0.start.run == r }?.numbers
                }
            }()
            Text(line ?? " ").font(.system(size: 21, weight: .bold)).foregroundStyle(DS.Color.textPrimary.color)
                .accessibilityIdentifier("carve-results-finished-numbers")
        }
    }

    private func share(_ out: Result<URL, Error>?) {
        switch out {
        case .success(let url): shareURLs = [url]
        case .failure(let e):
            AppPopups.shared.show(CarvePickWords.exportAgainTitle, CarvePickWords.exportAgainText,
                                  log: (e as? TopOptError)?.message ?? e.localizedDescription)
        case nil: break
        }
    }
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
