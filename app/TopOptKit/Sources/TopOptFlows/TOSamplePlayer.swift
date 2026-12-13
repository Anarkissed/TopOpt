// TOSamplePlayer.swift — ★ release 30, the live TO Setup sample: the clock that moves it (Builder B).
//
// It reads each version's frames as the engine writes them (step 20's frames.bin), OFF the main actor and only when builder
// A's run says there are more (SEAM.md: the engine's listing shares one lock with meshing, and the bridge keeps 4 readers,
// fewer than Generative Design's 5 starts, so a version is read again only when it has grown). It moves each version along its
// carve (TOSampleMotion: the pour, the live carve one shape behind the engine, the stop buttons' glides) and asks for the
// shape at each place, one at a time per version, so the newest place is always the next one drawn and nothing queues.
//
// What the page observes is split three ways (the independent review's finding 2: one object made the whole Settings page
// redraw about 60 times a second while the sample moved): the page's own state (Full screen, Marks, the sample's room:
// TOSampleViewState), the shapes the 3D layer draws (TOSampleShapes), and the player itself, which only the sample's words
// and stop rows observe.
import Foundation
import SwiftUI
import TopOptKit

/// The page's own state around the sample: Full screen, Marks, and where the page leaves the sample room. The page, the
/// workspace's top-left block and tab row read only these, so they never redraw while the sample moves.
@MainActor
final class TOSampleViewState: ObservableObject {
    static let shared = TOSampleViewState()
    /// His ruling 3: Full screen — the Settings panel, the top-left block and the tab row go.
    @Published var fullScreen = false
    /// Marks (off by default): the load arrow, the held screw holes, the Keep clear tunnels, the design box.
    @Published var marks = false
    /// Where the page leaves the sample room (the page says it; the 3D layer reads it).
    @Published var place = TOSamplePlace()
}

/// The shapes the 3D layer draws, one per version (the bare bracket: one). A shape stays until the next one for its view is
/// made, so the stage never goes blank (review 5).
@MainActor
final class TOSampleShapes: ObservableObject {
    @Published fileprivate(set) var meshes: [Int: ViewerMesh] = [:]
    /// The views drawn: one per version, at least one.
    @Published fileprivate(set) var count = 1
    /// ★ His 12-13 ruling (30): the versions whose shape shown now fails his margin, drawn greyed (TOSamplePlayer.failsMargin).
    @Published fileprivate(set) var failing: Set<Int> = []
}

/// What the player reads: each version's frames so far, and the shape at a place along them. The app's is the engine's files
/// (TOSampleMesher); the tests' are made-up tracks, so the player is tested without an engine run.
protocol TOSampleSource: AnyObject, Sendable {
    /// Version `reel`'s frames written so far (nil: none can be read yet). Called off the main actor.
    func frames(_ reel: TOSampleReel) async -> [CarveFrameSummary]?
    /// The shape at `position` (TOSampleMotion.position) along the version's first `frameCount` frames; with `finished`,
    /// the finish's whole rounded part instead.
    func mesh(_ reel: TOSampleReel, position: Double, frameCount: Int, finished: URL?) async throws -> ViewerMesh?
    /// The bracket alone (the bundled drawing), before any carve.
    func bare() async -> ViewerMesh?
    /// A carve that is shown no more.
    func forget(_ url: URL) async
}

@MainActor
final class TOSamplePlayer: ObservableObject {
    /// The page's one sample (it lives outside every view, as Builder A's run model does).
    static let shared = TOSamplePlayer()

    /// The shapes the 3D layer draws.
    let shapes = TOSampleShapes()
    /// Each version's frames so far.
    @Published private(set) var tracks: [TOSampleTrack] = [] { didSet { noteFailing() } }
    /// Each version's place along its carve (TOSampleMotion.position).
    @Published private(set) var positions: [Double] = [] { didSet { noteFailing() } }
    /// The stop button selected (one across both rows); nil before the first carve.
    @Published private(set) var selected: TOSampleStop? { didSet { noteFailing() } }
    /// The run's state, as the adapter hands it over.
    @Published private(set) var screen = TOSampleScreen() { didSet { noteFailing() } }

    private let source: TOSampleSource
    private var motions: [TOSampleMotion] = []
    private var clock: Task<Void, Never>?
    private var lastTick: Double?
    /// Raised by every new carve (a Refresh, a kept one coming back): reads and shapes of an earlier one are dropped.
    private var generation = 0
    private var began = false
    private var meshing: Set<Int> = []
    private var meshedAt: [Int: Double] = [:]
    private var meshedFinished: [Int: URL] = [:]
    /// What each version's last FULL read had: A's frame count then, and whether its path had ended. ★ Recorded only once a
    /// read comes back with every frame A listed (the re-review's item 2): recorded when the read was asked, a failed read
    /// was never asked again, so after the run ended the track stayed short and its stops dead until Refresh.
    private var listedFor: [Int: (count: Int, ended: Bool)] = [:]
    private var listing = false, listAgain = false
    /// A read that failed or came back short is asked again a moment later, a few times (A's file may be mid-write).
    private var listRetry: Task<Void, Never>?
    private var listMisses: [Int: Int] = [:]
    static let listRetries = 8
    nonisolated(unsafe) static var listRetryDelay: Double = 0.5
    private var bareLoading = false

    init(source: TOSampleSource = TOSampleMesher()) {
        self.source = source
    }

    /// Test hook: no clock of its own (the tests tick it).
    var manualClock = false

    // MARK: what the run says

    /// The run's state. A new carve (a Refresh) starts from the bare bracket and pours; a kept one (every version ended and
    /// nothing carving: a relaunch, or a Refresh that failed or was cancelled) shows at its stop at once; the others carry on
    /// where they are.
    func update(_ s: TOSampleScreen) {
        let old = screen
        if s != old { screen = s }   // review 2: an unchanged state redraws nothing
        let same = s.reels.count == old.reels.count && zip(s.reels, old.reels).allSatisfy { $0.sameCarve($1) }
        if !same || !began {
            began = true
            generation += 1
            let src = source
            for r in old.reels where !s.reels.contains(where: { $0.sameCarve(r) }) {
                let url = r.framesURL
                Task { await src.forget(url) }
            }
            let kept = !s.carving && !s.bare && s.reels.allSatisfy(\.ended)
            motions = s.reels.map { _ in
                var m = TOSampleMotion()
                if kept { m.showAtOnce() } else { m.press() }   // a new carve: the pour, then to his own stop
                return m
            }
            tracks = s.reels.map { TOSampleTrack(frames: [], startGrams: $0.startGrams, startHolds: $0.startHolds) }
            positions = s.reels.map { _ in -1 }
            meshedAt = [:]; meshedFinished = [:]; listedFor = [:]; bareLoading = false
            listRetry?.cancel(); listRetry = nil; listMisses = [:]
            // the shapes shown stay until each view's next one is made (the new carve's bare bracket, then its pour)
            let views = max(1, s.reels.count)
            if shapes.count != views { shapes.count = views }
            if shapes.meshes.keys.contains(where: { $0 >= views }) { shapes.meshes = shapes.meshes.filter { $0.key < views } }
            if !s.bare { selected = .margin(s.userMargin) }   // plan 1: after Refresh his own margin is the one selected
            if s.bare { showBare() }
        } else {
            if s.userMargin != old.userMargin, selected == .margin(old.userMargin) {
                press(.margin(s.userMargin))   // his own stop follows his new margin, played to as a press is
            }
            for (i, r) in s.reels.enumerated() where tracks.indices.contains(i) {
                if tracks[i].startGrams != r.startGrams || tracks[i].startHolds != r.startHolds {   // the start's check came
                    tracks[i] = TOSampleTrack(frames: tracks[i].frames, startGrams: r.startGrams, startHolds: r.startHolds)
                }
            }
        }
        list()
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

    /// "Rounding the edges": the SELECTED stop's shape is waiting for or under its finish, on any version (review 9).
    var rounding: Bool { !screen.carving && screen.rounding(selected) }

    // MARK: the clock

    /// Runs the clock while anything moves or a shape is being made; it stops by itself when all is still. Frames, landings
    /// and shapes that come later start it again (update, and a shape that lands behind the place now).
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

    /// Test hook: the clock is running.
    var clockRunning: Bool { clock != nil }

    /// One tick; true while there is more to do. ★ Review 1 (the blocker): a press waiting for a shape that is not coming
    /// (the bare bracket, a failed run, a version that never started) is not more to do, so the clock ends.
    @discardableResult
    func tick(now: Double) -> Bool {
        let dt = lastTick.map { min(now - $0, 0.1) } ?? 0
        lastTick = now
        let instant = AppSettings.skipAllAnimations
        var busy = false
        for i in motions.indices where tracks.indices.contains(i) {
            let goal = selected.flatMap { screen.goal($0, version: i).frame }.flatMap { tracks[i].position(ofFrame: $0) }
            if motions[i].tick(now: now, dt: dt, track: tracks[i], goal: goal, instant: instant) { busy = true }
            if positions.indices.contains(i), positions[i] != motions[i].position { positions[i] = motions[i].position }
            remesh(i)
            if meshing.contains(i) { busy = true }
        }
        noteFailing()   // (a glide's end leaves the place where it was and stops the motion: the stop's own numbers)
        return busy
    }

    /// Reads, off the main actor, the frames of every version A says has more than were read (or whose path has ended since),
    /// one read at a time; frames that come meanwhile get one more read after it.
    /// Whether version `i`'s frames are still to be read in full: A says it has more than were read, or its path has ended
    /// since. (`list` reads these; `still` waits for them.)
    private func unread(_ i: Int, _ r: TOSampleReel) -> Bool {
        guard tracks.indices.contains(i) else { return false }
        if let l = listedFor[i], l.count >= r.frameCount, l.ended == r.ended { return false }
        // ★ the re-review of 205e03a8 (item 2): a version A has no frame of yet is not read (no file yet: it could only fail)
        if r.frameCount == 0, !r.ended { return false }
        return true
    }

    private func list() {
        if listing { listAgain = true; return }
        let todo: [(Int, TOSampleReel)] = screen.reels.enumerated().filter { unread($0.offset, $0.element) }
            .map { ($0.offset, $0.element) }
        guard !todo.isEmpty else { return }
        listing = true
        let gen = generation, src = source
        Task { @MainActor [weak self] in
            var read: [(Int, TOSampleReel, [CarveFrameSummary])] = []
            for (i, r) in todo { if let f = await src.frames(r) { read.append((i, r, f)) } }
            guard let self else { return }
            self.listing = false
            if gen == self.generation {
                var full: Set<Int> = []
                for (i, asked, f) in read where self.tracks.indices.contains(i) && f.count >= self.tracks[i].frames.count {
                    // read in full: every frame A listed when it was asked (a shorter read is shown, and asked again)
                    if f.count >= asked.frameCount { self.listedFor[i] = (asked.frameCount, asked.ended); full.insert(i) }
                    let r = self.screen.reels[i]
                    let t = TOSampleTrack(frames: f, startGrams: r.startGrams, startHolds: r.startHolds)
                    if self.tracks[i] != t { self.tracks[i] = t }
                }
                // each version's misses are its own (the re-review's item 2: one shared count let a version that kept
                // failing use up the asking-again of another version's last read)
                var again = false
                for (i, _) in todo {
                    if full.contains(i) { self.listMisses[i] = nil; continue }
                    let n = self.listMisses[i, default: 0] + 1
                    self.listMisses[i] = n
                    if n <= Self.listRetries { again = true }
                }
                if again { self.listLater() }
            }
            if self.listAgain { self.listAgain = false; self.list() }
            self.run()
        }
    }

    /// A version's read failed or came back short: ask again a moment later (each version at most `listRetries` times in a
    /// row), even if A has nothing new to say — after the run ended nothing else would ever ask.
    private func listLater() {
        guard listRetry == nil else { return }
        let gen = generation, wait = UInt64(Self.listRetryDelay * 1e9)
        listRetry = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: wait)
            guard let self, !Task.isCancelled else { return }
            self.listRetry = nil
            if gen == self.generation { self.list() }
        }
    }

    /// The bracket alone (the bare state).
    private func showBare() {
        let gen = generation, src = source
        bareLoading = true
        Task { @MainActor [weak self] in
            let m = await src.bare()
            guard let self, gen == self.generation else { return }
            self.bareLoading = false
            if let m { self.shapes.meshes[0] = m }
        }
    }

    /// Asks for version i's shape at its place now, unless one is being made (it asks again when that one lands).
    private func remesh(_ i: Int) {
        guard screen.reels.indices.contains(i), !meshing.contains(i) else { return }
        let p = motions[i].position, done = settledFinished(i)
        if let last = meshedAt[i], abs(last - p) < 1e-4, meshedFinished[i] == done { return }
        let r = screen.reels[i], n = tracks[i].frames.count, gen = generation, src = source
        meshing.insert(i)
        Task { @MainActor [weak self] in
            let m = try? await src.mesh(r, position: p, frameCount: n, finished: done)
            guard let self else { return }
            self.meshing.remove(i)
            guard gen == self.generation else { self.run(); return }   // a new carve since: its own shape is asked next
            self.meshedAt[i] = p
            self.meshedFinished[i] = done
            if let m { self.shapes.meshes[i] = m }   // his view is kept through the swap (OrbitCameraModel.keepsViewOnSwap)
            if self.motions.indices.contains(i), abs(self.motions[i].position - p) > 1e-4 || self.settledFinished(i) != done {
                self.run()
            }
        }
    }

    /// Stopped on the selected stop whose shape the finish has rounded: that shape's file (shown in place of the carve's).
    private func settledFinished(_ i: Int) -> URL? {
        guard let b = selected, motions.indices.contains(i), !motions[i].moving, tracks.indices.contains(i),
              case .shape(let f, _, _, let url?) = screen.goal(b, version: i),
              let at = tracks[i].position(ofFrame: f), abs(at - motions[i].position) < 1e-6 else { return nil }
        return url
    }

    /// Test hook: waits until the frames asked for are read and every version's shape is made for its place now.
    func settled() async {
        while !meshing.isEmpty || listing || bareLoading { try? await Task.sleep(nanoseconds: 5_000_000) }
    }

    /// Test hook: every version stands still at its place, with the shape for that place made (what the page shows is final).
    /// A version whose stop's shape is still on its way rests on the live carve's newest frame (its press stays pending, so
    /// it goes to the stop the moment the shape comes).
    /// ★ The re-review of b429705d (item 2): a version whose frames are not read in full yet — a read that missed and is to be
    /// asked again (`listRetry`), or not asked yet — is not still: it stood at the bare start (the drawn part alone), and
    /// counting that as settled let a picture be taken between a missed read and its retry (gd_11_upright: panels b and c
    /// drew the drawn part, 37156 triangles, where their carves have 45928 and 45048). The same test as `list`'s (`unread`):
    /// a version A has no frame of yet is never read, so it is still as it is.
    var still: Bool {
        guard meshing.isEmpty, !listing, !bareLoading else { return false }
        if screen.bare { return shapes.meshes[0] != nil }
        guard listRetry == nil, !screen.reels.enumerated().contains(where: { unread($0.offset, $0.element) }) else { return false }
        return motions.indices.allSatisfy { i in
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

    /// ★ His 12-13 ruling (30), option (a): the carve plays on past his stop with no pause and glides back to it; while a
    /// version shows a step that holds less than the margin its own line needs ("Holds 1.41× · needs 1.5×"), its model is
    /// greyed and the line says "Fails your margin". Back on his stop, neither. The same numbers as the line, so the two
    /// never disagree (Holds is rounded down: 1.497 reads "Holds 1.49×" and fails).
    func failsMargin(_ i: Int) -> Bool {
        guard let h = numbers(i).holds else { return false }
        return h < TOSampleStage.needs(selected, userMargin: screen.userMargin) - 1e-9
    }

    /// The greyed versions, refreshed whenever what is shown changes (a place, a read, a press, the run's state).
    private func noteFailing() {
        let f = Set(screen.reels.indices.filter { failsMargin($0) })
        if shapes.failing != f { shapes.failing = f }
    }

    /// ★ Review 10: how far the carve is from his own stop, 0…1 (the thin bar under "Carving your sample"), over EVERY
    /// version (Generative Design's mean). A version whose stop has landed is there (1). Otherwise the strength it has come
    /// down from the start (its own check, or the first step's until the start's comes at the end) toward his margin, or
    /// the steps it has seen of the steps the carve plans, whichever is further; held under 1 until his stop lands.
    func progress() -> Double {
        guard !screen.bare else { return 0 }
        let stop = TOSampleStop.margin(screen.userMargin), m = screen.userMargin
        let each: [Double] = screen.reels.indices.map { i in
            if screen.goal(stop, version: i) != .onItsWay { return 1 }
            guard tracks.indices.contains(i), let last = tracks[i].frames.last else { return 0 }
            let steps = Double(last.step + 1) / Double(max(1, screen.plannedSteps))
            let checks = tracks[i].checkedEnds.compactMap(\.margin)
            var strength = 0.0
            if let latest = checks.last, let from = tracks[i].startHolds ?? checks.first, from - m > 1e-9 {
                strength = (from - latest) / (from - m)
            }
            return min(0.95, max(0, max(steps, strength)))
        }
        return each.isEmpty ? 0 : each.reduce(0, +) / Double(each.count)
    }

    /// His own margin, when no version holds it: the start's check and his margin, for the pop-up (GD: the strongest start).
    var tooHigh: TOSampleTooHigh? {
        let own = TOSampleStop.margin(screen.userMargin)
        guard !screen.bare else { return nil }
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
