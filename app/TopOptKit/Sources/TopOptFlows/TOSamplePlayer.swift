// TOSamplePlayer.swift — ★ release 30, the live TO Setup sample: the clock that moves it (Builder B).
//
// It reads each version's frames as the engine writes them (step 20's frames.bin), moves each version along its carve
// (TOSampleMotion: the pour, the live carve one shape behind the engine, the stop buttons' glides) and asks the mesher for
// the shape at each place, one at a time per version, so the newest place is always the next one drawn and nothing queues.
import Foundation
import SwiftUI
import TopOptKit

@MainActor
final class TOSamplePlayer: ObservableObject {
    /// The page's one sample (it lives outside every view, as Builder A's run model does).
    static let shared = TOSamplePlayer()

    /// His ruling 3: Full screen — the Settings panel, the top-left block and the tab row go.
    @Published var fullScreen = false
    /// Marks (off by default): the load arrow, the held screw holes, the Keep clear tunnels, the design box.
    @Published var marks = false
    /// Where the page leaves the sample room (the page says it; the 3D layer reads it).
    @Published var place = TOSamplePlace()

    /// Each version's shape now (his drawn parts with the carve's surface), by version.
    @Published private(set) var meshes: [Int: ViewerMesh] = [:]
    /// Each version's frames so far.
    @Published private(set) var tracks: [TOSampleTrack] = []
    /// Each version's place along its carve (TOSampleMotion.position).
    @Published private(set) var positions: [Double] = []
    /// The stop button selected (one across both rows); nil before the first Refresh.
    @Published private(set) var selected: TOSampleStop?
    /// The run's state, as the adapter hands it over.
    @Published private(set) var screen = TOSampleScreen()

    private var motions: [TOSampleMotion] = []
    private let mesher = TOSampleMesher()
    private var clock: Task<Void, Never>?
    private var lastTick: Double?
    private var lastList: Double = -.infinity
    private var meshing: Set<Int> = []
    private var meshedAt: [Int: Double] = [:]
    private var meshedFinished: [Int: URL] = [:]

    /// Test hook: no clock of its own (the tests tick it).
    var manualClock = false
    /// Read the frames again every quarter second while a run carves.
    static let listEvery = 0.25

    // MARK: what the run says

    /// The run's state. New versions (a Refresh) start from the bare bracket; the others carry on where they are.
    func update(_ s: TOSampleScreen) {
        let old = screen
        screen = s
        let same = s.reels.count == old.reels.count && zip(s.reels, old.reels).allSatisfy { $0.sameCarve($1) }
        if !same {
            let m = mesher
            for r in old.reels where !s.reels.contains(where: { $0.sameCarve(r) }) {
                let url = r.framesURL
                Task { await m.forget(url) }
            }
            // a new carve: the pour, then to his own stop (live while it carves; in about 2.5 s once its shape has come)
            motions = s.reels.map { _ in var m = TOSampleMotion(); m.press(); return m }
            tracks = s.reels.map { TOSampleTrack(frames: [], startGrams: $0.startGrams, startHolds: $0.startHolds) }
            positions = s.reels.map { _ in -1 }
            meshes = [:]; meshedAt = [:]; meshedFinished = [:]
            selected = .margin(s.userMargin)   // plan 1: after Refresh his own margin is the one selected
            lastList = -.infinity
        } else if s.userMargin != old.userMargin, selected == .margin(old.userMargin) {
            selected = .margin(s.userMargin)
        }
        listFrames()
        run()
    }

    /// A stop button pressed: every version plays to its own shape for that stop (about 2.5 s), or goes there as soon as it
    /// arrives.
    func press(_ b: TOSampleStop) {
        selected = b
        for i in motions.indices { motions[i].press() }
        run()
    }

    /// The selected stop whose carve the run is still making: the thin blue ring.
    func carvingTo(_ b: TOSampleStop) -> Bool { screen.carving && selected == b && !screen.ready(b) }

    // MARK: the clock

    /// Runs the clock while anything moves or a run carves; it stops by itself when all is still.
    func run() {
        guard !manualClock, clock == nil else { return }
        clock = Task { @MainActor [weak self] in
            while let self, !Task.isCancelled {
                let busy = self.tick(now: Date().timeIntervalSinceReferenceDate)
                if !busy { break }
                try? await Task.sleep(nanoseconds: 16_000_000)
            }
            self?.clock = nil
            self?.lastTick = nil
        }
    }

    func stop() {
        clock?.cancel(); clock = nil; lastTick = nil
    }

    /// One tick; true while there is more to do.
    @discardableResult
    func tick(now: Double) -> Bool {
        let dt = lastTick.map { min(now - $0, 0.1) } ?? 0
        lastTick = now
        if screen.carving, now - lastList >= Self.listEvery { lastList = now; listFrames() }
        let instant = AppSettings.skipAllAnimations
        var busy = screen.carving
        for i in motions.indices where tracks.indices.contains(i) {
            let goal = selected.flatMap { screen.goal($0, version: i).frame }.flatMap { tracks[i].position(ofFrame: $0) }
            motions[i].tick(now: now, dt: dt, track: tracks[i], goal: goal, running: screen.carving, instant: instant)
            if positions.indices.contains(i), positions[i] != motions[i].position { positions[i] = motions[i].position }
            if motions[i].moving { busy = true }
            remesh(i)
            if meshing.contains(i) { busy = true }
        }
        return busy
    }

    /// Reads every version's frames written so far (the engine keeps its reader: only the new frames are read).
    func listFrames() {
        for (i, r) in screen.reels.enumerated() where tracks.indices.contains(i) {
            let list = (try? TopOptKit.carveFrames(at: r.framesURL.path))?.frames ?? tracks[i].frames
            let t = TOSampleTrack(frames: list, startGrams: r.startGrams, startHolds: r.startHolds)
            if tracks[i] != t { tracks[i] = t }
        }
    }

    /// Asks for version i's shape at its place now, unless one is being made (it asks again when that one lands).
    private func remesh(_ i: Int) {
        guard screen.reels.indices.contains(i), !meshing.contains(i) else { return }
        let p = motions[i].position, done = settledFinished(i)
        if let last = meshedAt[i], abs(last - p) < 1e-4, meshedFinished[i] == done, meshes[i] != nil { return }
        let r = screen.reels[i], n = tracks[i].frames.count
        meshing.insert(i)
        Task { @MainActor [weak self] in
            guard let self else { return }
            let m = try? await self.mesher.mesh(r, position: p, frameCount: n, finished: done)
            self.meshing.remove(i)
            guard self.screen.reels.indices.contains(i), self.screen.reels[i].sameCarve(r) else { return }   // a Refresh since
            self.meshedAt[i] = p
            self.meshedFinished[i] = done
            if let m { self.meshes[i] = m }   // his view is kept through the swap (OrbitCameraModel.keepsViewOnSwap)
            if self.positions.indices.contains(i), abs(self.positions[i] - p) > 1e-4 { self.run() }
        }
    }

    /// Stopped on the selected stop whose shape the finish has rounded: that shape's file (shown in place of the carve's).
    private func settledFinished(_ i: Int) -> URL? {
        guard let b = selected, motions.indices.contains(i), !motions[i].moving, tracks.indices.contains(i),
              case .shape(let f, _, _, let url?) = screen.goal(b, version: i),
              let at = tracks[i].position(ofFrame: f), abs(at - motions[i].position) < 1e-6 else { return nil }
        return url
    }

    /// Test hook: waits until every version's shape is made for its place now.
    func settled() async {
        while !meshing.isEmpty { try? await Task.sleep(nanoseconds: 5_000_000) }
    }

    /// Test hook: every version stands still at its place, with the shape for that place made (what the page shows is final).
    /// A version whose stop's shape is still on its way waits on the live carve's newest frame (its press stays pending, so
    /// it goes to the stop the moment the shape comes).
    var still: Bool {
        meshing.isEmpty && motions.indices.allSatisfy { i in
            guard tracks.indices.contains(i), meshedAt[i].map({ abs($0 - motions[i].position) < 1e-4 }) == true else { return false }
            guard selected.flatMap({ screen.goal($0, version: i).frame }) == nil else { return !motions[i].moving }
            return abs(motions[i].position - Double(tracks[i].frames.count - 1)) < 1e-4 || tracks[i].frames.isEmpty
        }
    }

    // MARK: the numbers

    /// Version i's numbers at its place now: grams printed and the strength of the latest checked shape reached. Settled on
    /// the selected stop, the stop's own checked numbers (A's), exactly.
    func numbers(_ i: Int) -> (holds: Double?, grams: Double?) {
        guard tracks.indices.contains(i), positions.indices.contains(i), positions[i] >= 0 else { return (nil, nil) }
        let at = positions[i]
        if let b = selected, motions.indices.contains(i), !motions[i].moving {
            let here: (Int) -> Bool = { f in self.tracks[i].position(ofFrame: f).map { abs($0 - at) < 1e-6 } ?? false }
            switch screen.goal(b, version: i) {
            case .shape(let f, let g, let h, _) where here(f): return (h ?? tracks[i].holds(at: at), g)
            case .tooHigh(let f, let g, let h, _) where here(f): return (h, g)
            default: break
            }
        }
        return (tracks[i].holds(at: at), tracks[i].grams(at: at))
    }

    /// How far the carve has come toward his own stop, 0…1 (the thin bar under "Carving your sample"): the newest frame's
    /// step over the steps the carve plans, held under 1 until his own stop is known.
    func progress(_ i: Int = 0) -> Double {
        guard tracks.indices.contains(i), let last = tracks[i].frames.last else { return 0 }
        if screen.goal(.margin(screen.userMargin), version: i) != .onItsWay { return 1 }
        return min(0.95, Double(last.step + 1) / Double(max(1, screen.plannedSteps)))
    }

    /// His own margin, when no version holds it: the start's check and his margin, for the pop-up (GD: the strongest start).
    var tooHigh: TOSampleTooHigh? {
        let own = TOSampleStop.margin(screen.userMargin)
        guard !screen.reels.isEmpty else { return nil }
        var best: Double?
        for i in screen.reels.indices {
            guard case .tooHigh(_, _, let h, _) = screen.goal(own, version: i) else { return nil }
            best = max(best ?? h, h)
        }
        return best.map { TOSampleTooHigh(holds: $0, margin: screen.userMargin) }
    }
}

/// His own margin, too high for every shape: the start's own check and his margin.
struct TOSampleTooHigh: Equatable {
    let holds: Double
    let margin: Double
}
