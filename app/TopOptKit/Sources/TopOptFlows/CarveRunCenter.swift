// CarveRunCenter.swift — ★ Stage 7 step 18 ("App: running, on the Mac and the iPad", stage-7-app-plan.md section B
// row 18): the carve runs the app is following, one per version, and what the running screen reads.
//
//   * Progress counts rounds: the latest frame's round, its step of the ladder's.
//   * Every frame that lands in the version (CarveFrameStore) is meshed by the engine and swapped in on the running screen
//     (no animation, his rule), and the run's timeline bar (CarveTimelineBar, step 19) grows with it. Before any final
//     exists the bar takes the project's saved Exact shape.
//   * Cancel keeps every frame made so far.
//   * Versioning (his 12-08 correction): a run belongs to its version (its project folder), so when a fingerprinted edit
//     moves the workspace to a new version the old one keeps running on its own setup, into its own runs folder.
//   * The iPad: a run in the app is remembered (`CarveResumeRecords`) until it ends; when iOS stopped the app mid-run,
//     the next open (or iOS's background time, `CarveBackgroundWork`) picks it up from its last step end and says so.
import Foundation
import SwiftUI
import TopOptKit
#if os(iOS)
import UIKit
import BackgroundTasks
#endif

// MARK: - the words (every one goes to him before merge)

public enum CarveRunWords {
    public static func title(_ process: DesignProcess, version: String) -> String {
        version.isEmpty ? process.title : "\(process.title) \u{00B7} \(version)"
    }
    public static let starting = "Starting the run"
    /// Progress counts rounds.
    public static func progress(step: Int, steps: Int, round: Int) -> String {
        "Step \(step + 1) of \(steps) \u{00B7} Round \(round)"
    }
    public static let done = "Carve finished"
    public static let cancelled = "Every frame so far is kept"
    public static let stopped = "Picks up at the next open"
    public static let runInBackground = "Run in background"
    public static let cancel = "Cancel"
    public static let close = "Close"
    /// The minimised chip: "v3 · Round 42".
    public static func chip(version: String, round: Int) -> String {
        version.isEmpty ? "Round \(round)" : "\(version) \u{00B7} Round \(round)"
    }
    // ── the centred pop-ups ──
    public static let pickedStepOnlyTitle = "On demand"   // ★ his 12-12 rename (was "Picked step only")
    public static let pickedStepOnlyText = "Not enough memory to run Live, so the shape you pick gets its final carve "
        + "afterwards."
    public static let pickUpTitle = "Picking up where it stopped"
    public static let pickUpText = "iOS paused the run. It carries on from its last finished step."
    public static let memoryTitle = "Needs more memory"
    public static func memoryText(needGB: Double, freeGB: Double) -> String {
        String(format: "This run uses about %.1f GB and the iPad has %.1f GB free. Fast fits in less, or your Mac runs it.",
               needGB, freeGB)
    }
    public static func newVersionTitle(_ new: String) -> String { "Now on \(new)" }
    public static func newVersionText(old: String, new: String) -> String {
        "Your change made \(new), with a clear timeline. \(old) keeps its frames and its run."
    }
}

// MARK: - one run

@MainActor
public final class CarveRun: ObservableObject, Identifiable {
    public enum Phase: Equatable {
        case running, done, cancelled, stopped
        case failed(String)
    }

    public nonisolated let id = UUID()
    public let job: CarveRunJob
    public let versionLabel: String
    /// The project's saved Exact shape: the bar's mode until a final exists (step 19).
    public let projectExact: ExactShape
    public let store: CarveFrameStore
    @Published public private(set) var phase: Phase = .running
    /// Progress counts rounds.
    @Published public private(set) var round = 0
    @Published public private(set) var step = 0
    @Published public private(set) var frameCount = 0
    /// The latest frame, meshed by the engine (swapped in, never morphed).
    @Published public private(set) var image: CGImage?
    @Published public private(set) var bar: CarveTimelineBarModel?
    @Published public var selected: Int?
    @Published public var showFinal = false
    @Published public var minimized = false
    @Published public private(set) var resumed = false
    /// Which start the bar shows (by seed).
    @Published public var shownSeed: Int
    /// ★ Step 21: a start of another run of this version (Try another start's runs), when the bar shows one.
    @Published public var shownStart: CarveRunStart?
    /// ★ Step 21: Generative Design: every start of this version's paths with this run's setup, by seed (Try another
    /// start adds a run of one start). Empty for Topology Optimization (one start, no chooser).
    @Published public private(set) var starts: [CarveRunStart] = []
    /// ★ Step 21: the runner the run went to; a pick's redo and finish go to the same one.
    public internal(set) var runner: CarveRunning?
    /// ★ Step 21: "Optimize, then Lattice": when the run ends, the lightest passing shape is finished and sent to Lattice
    /// (CarveRunCenter's `onSendToLattice`; nothing failing is ever sent on). Kept with the run (its app record), so a
    /// run iOS stopped and the app picked up still carries on to Lattice.
    public var thenLattice = false { didSet { if thenLattice != oldValue { saveAppRecord() } } }
    /// ★ Step 21: the automatic flow's shape is not sent yet (kept with the run: a return Home, a closed workspace or
    /// iOS's stop leaves it waiting, and the version's next open sends it).
    public internal(set) var handOffPending = false { didSet { if handOffPending != oldValue { saveAppRecord() } } }
    /// ★ Step 21: the automatic flow stopped for a technical reason in this app open: it is tried again once per open,
    /// then the shape waits until he picks one himself.
    var handOffStopped = false
    /// ★ Step 21: the shape being sent to Lattice this turn (a second send of it in the same turn is ignored).
    var sendingToLattice: CarveRunStart?
    /// ★ Step 21: the pick in progress or done (its panel shows over the run's); kept by the run, so the automatic
    /// flow goes on with the screen closed or the run in the background.
    @Published public internal(set) var pick: CarvePickFlow?
    /// ★ Step 21: the pick's work, so a new pick starts only after a closed one has wound down.
    var pickTask: Task<Void, Never>?
    /// ★ Step 21: the automatic flow, before its panel opens (Close, a new Run or iOS's stop cancel it too).
    var autoFlow: CarvePickFlow?
    /// ★ Step 21: the version's other runs around this one (redone steps, starts), read when runs change, not per frame.
    private var runsRead = false
    private var redoneFor: CarveRunStart?
    private var redone: [Int: CarveTimelineTrack] = [:]
    /// Seconds from Run to the first frame on screen.
    public private(set) var firstFrameSeconds: Double?
    public private(set) var finalRun: String?
    public private(set) var threadsUsed: Int?
    let started = Date()
    let cancelFlag = CarveCancel()
    /// A carry-on cuts frames.bin back to its last step end: the list is read again once it starts.
    private var reloadedAfterCarryOn = false
    /// The frame the bar last followed (the latest), so a frame he chose himself stays chosen.
    private var followed: Int?
    /// ★ His 12-12 (a): the picture shows the path's start (its first step failed), not its latest frame.
    private var pictureAtStart = false

    init(job: CarveRunJob, versionLabel: String, projectExact: ExactShape, store: CarveFrameStore) {
        self.job = job
        self.versionLabel = versionLabel
        self.projectExact = projectExact
        self.store = store
        self.shownSeed = job.seeds.first ?? 0
        let rec = store.appRecord(run: job.run)   // ★ step 21: a picked-up or reopened run keeps it (no didSet in init)
        self.thenLattice = rec.thenLattice
        self.handOffPending = rec.handOffPending
        self.pickedStepOnly = rec.pickedStepOnly
    }

    /// ★ #362's round 4 (B6): "Final carve alongside" did not fit (the worker's note): a pick redoes the step, as his
    /// pop-up says. Kept with the run (app.json).
    public private(set) var pickedStepOnly = false

    func notePickedStepOnly() {
        guard !pickedStepOnly else { return }
        pickedStepOnly = true
        saveAppRecord()
        reload()
        // ★ his 12-12: the info card, like "Now on vN"
        AppPopups.shared.help(CarveRunWords.pickedStepOnlyTitle, CarveRunWords.pickedStepOnlyText)
    }

    /// The Exact shape this run's picks follow: the project's, except "Picked step only" when the final carve did not fit,
    /// or when the run is done and no final ever started (#362's round 4, B6: never a bar waiting for a final that is not).
    public var runExact: ExactShape {
        if pickedStepOnly { return .pickedStepOnly }
        if projectExact == .wholePathAlongside, finalRun == nil, runEnded { return .pickedStepOnly }
        return projectExact
    }

    /// ★ #362's round 5: the run has ended for good: done, cancelled or failed ("stopped" carries on).
    public var runEnded: Bool {
        switch phase {
        case .done, .cancelled, .failed: return true
        case .running, .stopped: return false
        }
    }

    /// ★ #362's round 5: "Optimize, then Lattice" is kept with the run from its start (app.json), so an app closed before
    /// the run's end still hands its shape on when the version opens again; a run that ends without a shape clears it.
    func startsThenLattice(_ on: Bool) {
        thenLattice = on
        if on { handOffPending = true }
    }

    private func saveAppRecord() {
        do {
            try store.saveAppRecord(run: job.run, CarveRunAppRecord(thenLattice: thenLattice, handOffPending: handOffPending,
                                                                    pickedStepOnly: pickedStepOnly))
        } catch { NSLog("TopOpt carve: %@", "\(error)") }
    }

    public var isRunning: Bool { phase == .running }
    public var steps: Int { bar?.path.steps ?? CarveRunRecord.defaultSteps }

    /// What the line under the frame says.
    public var statusLine: String {
        switch phase {
        case .running: return frameCount == 0 ? CarveRunWords.starting
            : CarveRunWords.progress(step: step, steps: steps, round: round)
        case .done: return CarveRunWords.done
        case .cancelled: return CarveRunWords.cancelled
        case .stopped: return CarveRunWords.stopped
        case .failed(let why): return why
        }
    }

    /// Cancel: the run stops; every frame made so far stays in the version.
    public func cancel() { cancelFlag.cancel() }

    func roundDone(_ r: Int) {
        if r > round { round = r }
        if resumed, !reloadedAfterCarryOn { reloadedAfterCarryOn = true; reload() }
    }

    /// A frame is in the version: the bar and the picture follow it.
    func frameArrived(_ e: CarveFrameEvent) {
        roundDone(e.round)
        step = e.step
        if e.run == job.run { shownSeed = e.startSeed }
        reload()
    }

    func noteFinal(_ run: String) { finalRun = run; reload() }

    /// The shown start's frames, from the version (the engine lists them), its bar and its latest picture.
    func reload(runsChanged: Bool = false) {
        let start = shownStart ?? CarveRunStart(run: job.run, seed: shownSeed)
        // ★ step 21: the version's other runs, read again only when they change (a run's end, a redo's end)
        if job.process == .generativeDesign, runsChanged || !runsRead {
            starts = CarvePickFlow.versionStarts(store: store, run: job.run, seeds: job.seeds)
        }
        runsRead = true
        if job.process == .topologyOptimization, runsChanged || redoneFor != start {
            redone = CarvePickFlow.redoneSteps(store: store, of: start)
            redoneFor = start
        }
        guard let track = CarveTimelineTrack.load(start, from: store) else { return }
        var careful: CarveTimelineTrack?
        if let f = finalRun { careful = CarveTimelineTrack.load(CarveRunStart(run: f, seed: start.seed), from: store) }
        bar = Self.barModel(process: job.process, projectExact: runExact, path: track, careful: careful,
                            redone: redone)
        let count = track.frames.count
        if count < frameCount { frameCount = 0; image = nil; selected = nil; followed = nil }   // cut back (a carry-on)
        guard count > frameCount || image == nil || track.opensAtStart != pictureAtStart, let last = track.frames.last else {
            frameCount = max(frameCount, count); return
        }
        frameCount = count
        // follows the run until he looks back; ★ his 12-12 (a): a path whose first step failed opens on its start, in the
        // bar and in the picture
        let shown = track.opensAtStart ? track.frames[0].index : last.index
        pictureAtStart = track.opensAtStart
        if selected == nil || selected == followed { selected = shown }
        followed = last.index
        if let mesh = try? store.mesh(start, frame: shown) {
            let vm = ViewerMesh(vertices: mesh.vertices, indices: mesh.indices, faceIDs: [], smoothShaded: true)
            if let img = MeshThumbnail.cgImage(for: vm, size: 720, transparent: true) {
                image = img
                if firstFrameSeconds == nil { firstFrameSeconds = Date().timeIntervalSince(started) }
            }
        }
    }

    /// The bar's model (step 19): before any final exists it takes the project's saved Exact shape.
    static func barModel(process: DesignProcess, projectExact: ExactShape, path: CarveTimelineTrack,
                         careful: CarveTimelineTrack?, redone: [Int: CarveTimelineTrack] = [:]) -> CarveTimelineBarModel {
        let p: CarveTimelineBarModel.Process = process == .generativeDesign ? .generativeDesign : .topologyOptimization
        let exact: CarveExactMode = careful != nil ? .wholePathAlongside
            : CarveExactMode(rawValue: projectExact.rawValue) ?? .pickedStepOnly
        return CarveTimelineBarModel(process: p, exact: exact, path: path, carefulPath: careful, redoneSteps: redone)
    }

    func finish(_ end: CarveRunEnd) {
        threadsUsed = end.threadsUsed
        resumed = resumed || end.resumed
        if let f = end.finalRun { finalRun = f }
        switch end.state {
        case .done: phase = .done
        case .cancelled: phase = .cancelled
        case .stopped: phase = .stopped
        case .failed, .none:
            // ★ #362 12-12: release 29's centred failure pop-up (its approved words), never the engine's raw text: the
            // worker's failure block, else the engine's text named as the iPad's run names it (behind the (i))
            if let n = Self.plainCarveStop(end.message) ?? end.failure.flatMap({ $0.hasWords ? $0 : nil })
                ?? end.message.map({ FailureNotice.fromEngineMessage($0, iPad: false) }) {
                failed(n)
            } else {
                phase = .failed("The run stopped early.")
            }
        }
        switch end.state {   // ★ #362's round 5: a run that ends without its shapes hands nothing on
        case .cancelled, .failed, .none: handOffPending = false
        case .done, .stopped: break
        }
        reload(runsChanged: true)
        if end.state == .done, let weak = CarveTooWeak.atTheFirstStep(store: store, run: job.run, seeds: job.seeds) {
            handOffPending = false   // nothing to hand on: the pop-up says why
            // ★ his 12-12 (a): behind it, the start shape the pop-up names, with its own checked numbers
            if let path = bar?.path, path.opensAtStart { selected = path.frames[0].index; showFinal = false }
            weak.popUp(allowGrowth: CarveRunCenter.shared.allowGrowth(for: job.projectID))   // ★ #362's B9: decided first
        } else if end.state == .done, thenLattice { startAutoPick() }   // ★ step 21: Optimize, then Lattice
    }

    /// ★ Step 21: a done run of the version, made again for its Results page (no automatic flow: that is
    /// `resumeHandOff`'s, when a hand-off waits).
    func restoreDone(finalRun f: String?) {
        if let f { finalRun = f }
        phase = .done
        reload(runsChanged: true)
    }

    func fail(_ error: Error) {
        if let n = Self.plainCarveStop((error as? TopOptError)?.message) {   // ★ his 12-12: the iPad engine's plain sentence
            failed(n)
        } else if let n = (error as? FailureNoticeCarrying)?.failureNotice, n.hasWords {
            failed(n)
        } else if let e = error as? TopOptError {
            failed(RunModel.onEngineFailure(e).notice)   // ★ #362 12-12: the iPad's engine refused: named as release 29 does
        } else {
            phase = .failed((error as? RemoteRunError)?.message ?? error.localizedDescription)   // the app's own words
        }
        reload()
    }

    /// ★ #362 12-12: the run failed with a reason: release 29's centred pop-up opens by itself (his 11-29 yes), and the line
    /// under the frame says the pop-up's title.
    /// ★ His 12-12 yes (TOSolver's entry 5, B): a failed carve's engine sends one plain sentence; the app shows it as it is in
    /// the centred failure pop-up (its title, Close), with no raw log and no details.
    static let plainCarveStops = ["The carve stopped early", "Free space, then run again", "The setup changed: run again"]
    static func plainCarveStop(_ message: String?) -> FailureNotice? {
        guard let m = message?.trimmingCharacters(in: .whitespacesAndNewlines), plainCarveStops.contains(m) else { return nil }
        return FailureNotice(code: "carve_stopped", title: m)
    }

    private func failed(_ n: FailureNotice) {
        phase = .failed(n.title)
        n.popUp()
    }

    func markResumed() { resumed = true }
}

// MARK: - the runs the app follows

@MainActor
public final class CarveRunCenter: ObservableObject {
    public static let shared = CarveRunCenter()
    /// By version (project folder): a moved workspace leaves its old version's run going.
    @Published public private(set) var runs: [UUID: CarveRun] = [:]
    /// ★ Step 21: Send to Lattice for a finished pick (the workspace's, on step 22's `sendToLattice`), set while a
    /// workspace is up; it says whether it took the shape (a run of another version is left waiting). nil with no
    /// workspace up: the panel's button is grey, and the automatic flow's shape waits for the version's next open.
    public private(set) var onSendToLattice: ((CarveRun, CarveFinishedResult) -> Bool)?
    private var sendToken: UUID?

    /// The workspace that is up sets it (onAppear) and clears it by its token when it goes (onDisappear).
    @discardableResult
    public func setSendToLattice(_ send: @escaping (CarveRun, CarveFinishedResult) -> Bool) -> UUID {
        let t = UUID()
        sendToken = t
        onSendToLattice = send
        return t
    }

    public func clearSendToLattice(_ token: UUID) {
        guard sendToken == token else { return }   // a newer workspace's stays
        onSendToLattice = nil
        onAllowGrowth = nil
        sendToken = nil
    }

    /// ★ His 12-12 (too-weak option 3): "Allow growth here" for a carve whose first step already fails — the workspace's
    /// (a growth box around the part, then Setup), set with Send to Lattice under its token; it says whether it took it.
    /// `open`: the version the workspace has open now (read when a pop-up is about to show).
    public private(set) var onAllowGrowth: (open: () -> UUID, grow: () -> Void)?

    public func setAllowGrowth(token: UUID, open: @escaping () -> UUID, _ grow: @escaping () -> Void) {
        guard sendToken == token else { return }
        onAllowGrowth = (open, grow)
    }

    /// ★ #362's review B9: "Allow growth here" is offered only for a run of the version that is open (its growth box goes on
    /// that version); a run of another version, or with no workspace up, gets Close alone.
    public func allowGrowth(for project: UUID) -> (() -> Void)? {
        guard let g = onAllowGrowth, g.open() == project else { return nil }
        return g.grow
    }

    public func run(for project: UUID) -> CarveRun? { runs[project] }
    public func isRunning(_ project: UUID) -> Bool { runs[project]?.isRunning ?? false }

    /// Starts `job` on `runner`, followed here. `resume`: carry on a run iOS stopped.
    @discardableResult
    public func start(_ job: CarveRunJob, versionLabel: String, exact: ExactShape, runner: CarveRunning,
                      store: CarveFrameStore? = nil, resume: Bool = false) -> CarveRun {
        TOSampleRun.realRunStarts()   // ★ release 30: a real run always comes first (the TO Setup sample stops)
        let store = store ?? CarveFrameStore(projectID: job.projectID)
        let run = CarveRun(job: job, versionLabel: versionLabel, projectExact: exact, store: store)
        run.runner = runner   // ★ step 21: a pick's jobs go to the same runner
        runs[job.projectID]?.closePick()   // ★ step 21: a pick of the run this one replaces stops (never hands on unseen)
        if !resume { store.clearPendingHandOffs() }   // ★ step 21: no older run's shape waits to be sent any more
        if resume { run.markResumed() }
        runs[job.projectID] = run
        let onDevice = runner is BridgeCarveRunner
        if onDevice { CarveResumeRecords.add(.init(job: job, versionLabel: versionLabel, exact: exact)) }
        let callbacks = CarveRunCallbacks(
            onRound: { r in Task { @MainActor in run.roundDone(r) } },
            onFrame: { e in Task { @MainActor in run.frameArrived(e) } },
            onNote: { n in
                Task { @MainActor in
                    switch n {
                    case .pickedStepOnly:
                        run.notePickedStepOnly()   // ★ #362's round 4 (B6), and his 12-12 info card
                    case .finalStarted(let r): run.noteFinal(r)
                    }
                }
            })
        let cancel = run.cancelFlag
        Task.detached {
            do {
                let end = try await runner.run(job, store: store, resume: resume, callbacks: callbacks, cancel: cancel)
                await MainActor.run {
                    run.finish(end)
                    if onDevice, run.phase != .stopped { CarveResumeRecords.remove(job.projectID, run: job.run) }
                    if run.phase == .stopped { CarveBackgroundWork.schedule() }
                }
            } catch {
                await MainActor.run {
                    run.fail(error)
                    if onDevice { CarveResumeRecords.remove(job.projectID, run: job.run) }
                }
            }
        }
        #if os(iOS)
        if onDevice { CarveBackgroundWork.watchBackground() }
        #endif
        return run
    }

    /// The iPad: the runs iOS stopped (the bridge says "stopped") carry on from their last step end, each said in a
    /// centred pop-up ("Picking up where it stopped"). Records of runs that ended otherwise are dropped.
    @discardableResult
    public func pickUpStopped(bridge: CarveBridge = CarveBridges.current, announce: Bool = true,
                              projects: ProjectStore = ProjectStore()) -> [CarveRun] {
        guard bridge.landed else { return [] }
        var picked: [CarveRun] = []
        for rec in CarveResumeRecords.all() where !isRunning(rec.job.projectID) {
            let store = CarveFrameStore(projectID: rec.job.projectID, store: projects)
            switch bridge.runState(runsDir: store.runsDir.path, run: rec.job.run) {
            case .stopped:
                let r = start(rec.job, versionLabel: rec.versionLabel, exact: rec.exact,
                              runner: BridgeCarveRunner(bridge: bridge), store: store, resume: true)
                picked.append(r)
            default:
                CarveResumeRecords.remove(rec.job.projectID, run: rec.job.run)
            }
        }
        if announce, !picked.isEmpty { AppPopups.shared.show(CarveRunWords.pickUpTitle, CarveRunWords.pickUpText) }
        return picked
    }

    /// Tests only: cancel any run still going and forget every run (no test sees another's runs).
    func reset() {
        for r in runs.values where r.isRunning { r.cancel() }
        runs = [:]
    }

    /// ★ Step 21: the version's Results page after a relaunch: its latest done carve path (never a final, which names a
    /// preview), made again from its kept job, closed (its running screen does not pop up). Nil when a run is here already
    /// or the version has none (or only runs from before step 21, which kept no job).
    @discardableResult
    public func restoreLatest(store: CarveFrameStore, versionLabel: String, exact: ExactShape, runner: CarveRunning,
                              keptJob: (String) -> CarveRunJob?) -> CarveRun? {
        guard runs[store.projectID] == nil else { return nil }
        let paths = store.runs().filter { run in
            guard let r = CarvePickFlow.record(store, run: run) else { return false }
            return (r["mode"] as? String) == "carve_path" && (r["state"] as? String) == "done"
                && (r["preview_run"] as? String) == nil
        }.sorted { store.recordDate($0) > store.recordDate($1) }
        for run in paths {
            guard let job = keptJob(run) else { continue }
            let r = CarveRun(job: job, versionLabel: versionLabel, projectExact: exact, store: store)
            r.runner = runner
            runs[store.projectID] = r
            r.restoreDone(finalRun: Self.finalRun(of: run, in: store))
            return r
        }
        return nil
    }

    /// "Whole path alongside": the final run whose engine record names `run` as its preview (the latest), whatever its
    /// state (#362's round 4, B6: a final that failed or was cancelled is still this run's final; `finalEnded` reads it).
    static func finalRun(of run: String, in store: CarveFrameStore) -> String? {
        store.runs().filter { other in
            guard let r = CarvePickFlow.record(store, run: other) else { return false }
            return (r["mode"] as? String) == "carve_path" && (r["preview_run"] as? String) == run
        }.max { store.recordDate($0) < store.recordDate($1) }
    }

    /// ★ Step 21: the version is open again (its workspace appears, or its Results): an "Optimize, then Lattice" shape
    /// that still waits is sent (`resumeHandOff`). After the app was closed, the run is made again from its kept job
    /// (`keptJob`, the workspace's) when its engine record says it is done, and its end starts the automatic flow again.
    public func resumeHandOffs(store: CarveFrameStore, versionLabel: String, exact: ExactShape, runner: CarveRunning,
                               keptJob: (String) -> CarveRunJob?) {
        if let r = runs[store.projectID] {
            if !r.isRunning { r.resumeHandOff() }
            return
        }
        for run in store.pendingHandOffRuns() {
            guard (CarvePickFlow.record(store, run: run)?["state"] as? String) == "done", let job = keptJob(run) else {
                continue
            }
            let r = CarveRun(job: job, versionLabel: versionLabel, projectExact: exact, store: store)
            r.runner = runner
            runs[store.projectID] = r
            // its end again (the automatic flow: thenLattice, kept with the run), with its careful path when "Whole path
            // alongside" ran one (the final whose record names this run as its preview)
            r.finish(CarveRunEnd(state: .done, finalRun: Self.finalRun(of: run, in: store)))
            return
        }
    }
}

// MARK: - the iPad's remembered runs (for "Picking up where it stopped")

public struct CarveResumeRecord: Codable, Equatable, Sendable {
    public var projectID: UUID, run: String, jobJSON: Data, modelPath: String, projectName: String
    public var process: DesignProcess, exact: ExactShape, seeds: [Int], resolution: Int
    public var materialsPath: String, rulesPath: String, versionLabel: String

    init(job: CarveRunJob, versionLabel: String, exact: ExactShape) {
        projectID = job.projectID; run = job.run; jobJSON = job.jobJSON; modelPath = job.modelPath
        projectName = job.projectName; process = job.process; self.exact = exact; seeds = job.seeds
        resolution = job.resolution; materialsPath = job.materialsPath; rulesPath = job.rulesPath
        self.versionLabel = versionLabel
    }

    var job: CarveRunJob {
        CarveRunJob(projectID: projectID, run: run, jobJSON: jobJSON, modelPath: modelPath, projectName: projectName,
                    process: process, exact: exact, seeds: seeds, resolution: resolution, materialsPath: materialsPath,
                    rulesPath: rulesPath)
    }
}

public enum CarveResumeRecords {
    static let key = "topopt.carveRunsOnDevice.v1"
    nonisolated(unsafe) static var defaults: UserDefaults = .standard

    public static func all() -> [CarveResumeRecord] {
        guard let d = defaults.data(forKey: key) else { return [] }
        return (try? JSONDecoder().decode([CarveResumeRecord].self, from: d)) ?? []
    }
    static func add(_ r: CarveResumeRecord) {
        var list = all().filter { !($0.projectID == r.projectID && $0.run == r.run) }
        list.append(r)
        write(list)
    }
    static func remove(_ project: UUID, run: String) {
        write(all().filter { !($0.projectID == project && $0.run == run) })
    }
    private static func write(_ list: [CarveResumeRecord]) {
        if list.isEmpty { defaults.removeObject(forKey: key); return }
        if let d = try? JSONEncoder().encode(list) { defaults.set(d, forKey: key) }
    }
}

// MARK: - iOS's background time for a long run (BGProcessingTask)

/// ★ Step 15/18: the app's 30-second `beginBackgroundTask` cannot hold a run of hours; a BGProcessingTask lets iOS give a
/// stopped run time when the iPad is idle and charging, and it picks up from its last step end.
public enum CarveBackgroundWork {
    public static let identifier = "com.nadim.topopt.carve"

    /// Called once as the app starts (before it finishes launching).
    public static func register() {
        #if os(iOS)
        _ = BGTaskScheduler.shared.register(forTaskWithIdentifier: identifier, using: nil) { task in
            guard let task = task as? BGProcessingTask else { return }
            Task { @MainActor in handle(task) }
        }
        #endif
    }

    /// Asks iOS for time to carry on a stopped run (idle and charging).
    public static func schedule() {
        #if os(iOS)
        let r = BGProcessingTaskRequest(identifier: identifier)
        r.requiresExternalPower = true
        r.requiresNetworkConnectivity = false
        try? BGTaskScheduler.shared.submit(r)
        #endif
    }

    #if os(iOS)
    @MainActor private static var watching: NSObjectProtocol?
    /// While a run is in the app: going to the background asks iOS for time, in case it stops the app.
    @MainActor static func watchBackground() {
        guard watching == nil else { return }
        watching = NotificationCenter.default.addObserver(forName: UIApplication.didEnterBackgroundNotification,
                                                          object: nil, queue: .main) { _ in
            Task { @MainActor in
                if CarveRunCenter.shared.runs.values.contains(where: { $0.isRunning }) { schedule() }
            }
        }
    }

    @MainActor private static func handle(_ task: BGProcessingTask) {
        let runs = CarveRunCenter.shared.pickUpStopped(announce: false)
        guard !runs.isEmpty else { task.setTaskCompleted(success: true); return }
        var ended = false
        // iOS's time is up: the run is NEVER cancelled (a cancel reads "cancelled" and never carries on). It is left as
        // it is; if iOS ends the app, carve_run_state reads "stopped" and the next open or background time carries it on.
        task.expirationHandler = {
            Task { @MainActor in
                guard !ended else { return }
                ended = true
                for r in runs { r.closePick(keepHandOff: true) }   // ★ step 21: a pick stops too; its hand-off waits
                schedule()
                task.setTaskCompleted(success: false)
            }
        }
        Task { @MainActor in
            while runs.contains(where: { $0.isRunning }) { try? await Task.sleep(nanoseconds: 1_000_000_000) }
            guard !ended else { return }
            ended = true
            task.setTaskCompleted(success: runs.allSatisfy { $0.phase == .done })
        }
    }
    #endif
}

// MARK: - when Optimize runs the carve, and where

public enum CarveRunFlow {
    /// RED CONTROL / tests: force the route.
    nonisolated(unsafe) public static var testWired: Bool?

    /// Topology's Optimize runs the carve_path job: on a Mac (the worker's carve modes), and on this device once the
    /// bridge carries the carve (step 15). Until then this device keeps today's on-device run. A hosted test that stands
    /// in for today's runner (`RunModel.hostedTestRunner`) keeps today's run.
    public static func runsTheCarve(remote: Bool) -> Bool {
        if let t = testWired { return t }
        if RunModel.hostedTestRunner != nil { return false }
        return remote || CarveBridges.current.landed
    }

    public static func runner(remote: RemoteRunnerConfig?) -> CarveRunning {
        remote.map { WorkerCarveRunner(config: $0) } ?? BridgeCarveRunner()
    }

    /// About how much memory the run needs on this device: the bridge's own estimate of the job (its own grid), else the
    /// engine's rule on a cube-shaped grid at the job's resolution. The job is written to a scratch folder, never to the
    /// version's carve-jobs (a refused Run leaves nothing behind). The bridge imports the part: call it off the main
    /// thread (`memoryNeedGBOffMain`).
    public static func memoryNeedGB(_ job: CarveRunJob, bridge: CarveBridge = CarveBridges.current) -> Double {
        if bridge.landed, let gb = CarveQualityMemory.scratchEstimate(jobData: job.jobJSON, modelPath: job.modelPath,
                                                                      bridge: bridge) { return gb }
        return CarveDevice.estimateGB(resolution: job.resolution)
    }

    /// `memoryNeedGB` off the main thread (#362 12-12: seconds on a big STEP part).
    public static func memoryNeedGBOffMain(_ job: CarveRunJob, bridge: CarveBridge = CarveBridges.current) async -> Double {
        await Task.detached(priority: .userInitiated) { memoryNeedGB(job, bridge: bridge) }.value
    }

    /// The Quality choices offered: on this iPad, only what fits its memory (Fast always). `needGB`: each Quality's figure,
    /// the part's own grid once `CarveQualityMemory` has it (the cube-shaped figure until then).
    public static func offeredQualities(onDevice: Bool, availableGB: Double? = CarveDevice.availableGB,
                                        needGB: (RunQuality) -> Double = { CarveDevice.estimateGB(resolution: $0.resolution) })
        -> [RunQuality] {
        guard onDevice, let a = availableGB else { return RunQuality.allCases }
        return RunQuality.allCases.filter { $0 == .fast || CarveDevice.fits(needGB: needGB($0), availableGB: a) }
    }
}

/// ★ THE QUALITY LIST'S MEMORY FIGURES ON THIS IPAD (#362 12-12): each Quality's carve job on the part's own grid (the
/// engine's measured rule, through the bridge), worked out off the main thread once per part, design box or settings
/// change, and kept. Until they are ready the list uses the cube-shaped figure. A Mac and a remote run offer every
/// Quality, so nothing is worked out there.
@MainActor public final class CarveQualityMemory: ObservableObject {
    public static let shared = CarveQualityMemory()
    @Published public private(set) var figures: [RunQuality: Double] = [:]
    public private(set) var key: String?
    private var work: Task<Void, Never>?

    public init() {}

    /// The figure the list uses for `q`: the part's own once known, else the cube-shaped one.
    public func needGB(_ q: RunQuality) -> Double { figures[q] ?? CarveDevice.estimateGB(resolution: q.resolution) }

    /// The part's own figure for `q` when the figures are for `key`; nil when they are not worked out yet.
    public func figure(key: String, quality q: RunQuality) -> Double? { key == self.key ? figures[q] : nil }

    /// Work the figures out for `request` with `settings`, unless they are already being worked out for `key` (its part,
    /// design box and settings). `done` (tests) is called on the main thread with the figures kept.
    public func refresh(key: String, request: RunRequest, settings: CarveSettings,
                        bridge: CarveBridge = CarveBridges.current, done: (([RunQuality: Double]) -> Void)? = nil) {
        guard key != self.key else { return }
        self.key = key
        figures = [:]
        work?.cancel()
        work = Task.detached(priority: .utility) {
            var got: [RunQuality: Double] = [:]
            for q in RunQuality.allCases where !Task.isCancelled {
                if let gb = CarveQualityMemory.estimate(request, quality: q, settings: settings, bridge: bridge) { got[q] = gb }
            }
            let kept = got
            await MainActor.run {
                guard self.key == key, !Task.isCancelled else { return }
                self.figures = kept
                done?(kept)
            }
        }
    }

    /// One Quality's carve job (as Optimize would build it) and the bridge's figure for it; nil when the job does not
    /// build or the bridge does not say.
    nonisolated static func estimate(_ request: RunRequest, quality: RunQuality, settings: CarveSettings,
                                     bridge: CarveBridge) -> Double? {
        guard let base = try? RemoteRun.buildJobJSON(request),
              let dict = try? JSONSerialization.jsonObject(with: base) as? [String: Any],
              let data = try? CarveJob.data(CarveJob.build(base: dict, settings: settings, run: "memory",
                                                           chosen: quality.resolution)) else { return nil }
        return scratchEstimate(jobData: data, modelPath: request.modelPath, bridge: bridge)
    }

    /// The bridge's figure for a carve job, written to a scratch folder beside links to its part (and the part's faces),
    /// removed after; nil when the folder cannot be made or the bridge does not say.
    nonisolated static func scratchEstimate(jobData: Data, modelPath: String, bridge: CarveBridge) -> Double? {
        let fm = FileManager.default
        let dir = fm.temporaryDirectory.appendingPathComponent("carve-memory-\(UUID().uuidString)")
        defer { try? fm.removeItem(at: dir) }
        do {
            try fm.createDirectory(at: dir, withIntermediateDirectories: true)
            let jobURL = dir.appendingPathComponent("job.json")
            try jobData.write(to: jobURL)
            let name = (modelPath as NSString).lastPathComponent
            for (src, dst) in [(modelPath, name), (modelPath + ".faces", name + ".faces")] where fm.fileExists(atPath: src) {
                try fm.createSymbolicLink(atPath: dir.appendingPathComponent(dst).path, withDestinationPath: src)
            }
            return bridge.memoryEstimateGB(jobPath: jobURL.path)
        } catch {
            return nil
        }
    }
}

/// ★ His 12-12 (the too-weak pop-up, option 3): a carve whose FIRST step already fails — every start's path ended there,
/// failing — so even its fullest start falls short of his margin. The engine writes the start's own strength
/// (`start_margin`) and the pass mark in each start's carve.json.
struct CarveTooWeak: Equatable {
    /// The strongest start's own strength.
    let holds: Double
    /// The pass mark (his Safety margin).
    let needs: Double

    static func atTheFirstStep(store: CarveFrameStore, run: String, seeds: [Int]) -> CarveTooWeak? {
        var holds = -Double.infinity, needs = 0.0
        for seed in seeds.isEmpty ? [0] : seeds {
            guard let s = startOf(CarveRunStart(run: run, seed: seed), store: store) else { return nil }
            holds = max(holds, s.holds)
            needs = max(needs, s.needs)
        }
        return CarveTooWeak(holds: holds, needs: needs)
    }

    /// One start whose path ended at its FIRST step, failing, below the pass mark: its start's own checked numbers
    /// (carve.json's `start_margin`, and `start_printed_grams` when the engine wrote it). Nil for every other start.
    static func startOf(_ start: CarveRunStart, store: CarveFrameStore) -> (holds: Double, needs: Double, grams: Double?)? {
        guard let data = try? Data(contentsOf: store.carveJSONURL(start)),
              let doc = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              let end = doc["path_end"] as? [String: Any],
              (end["rung"] as? NSNumber)?.intValue == 0,
              (end["why"] as? String)?.contains("fails") == true,
              let holds = (doc["start_margin"] as? NSNumber)?.doubleValue, holds >= 0,
              let mark = (doc["pass_mark"] as? NSNumber)?.doubleValue, holds < mark else { return nil }
        let grams = (doc["start_printed_grams"] as? NSNumber)?.doubleValue
        return (holds, mark, grams.flatMap { $0 > 0 ? $0 : nil })
    }

    /// The centred pop-up: "Your part needs strengthening", its carve words, "Allow growth here" (when a workspace takes it)
    /// and Close.
    @MainActor func popUp(allowGrowth: (() -> Void)?) {
        let text = TrueLoadsWords.carveStartText(margin: holds, required: needs)
        if let grow = allowGrowth {
            AppPopups.shared.choose(TrueLoadsWords.asDrawnTitle, text, first: (TrueLoadsWords.allowGrowthButton, grow),
                                    second: nil, dismiss: FailureNoticeWords.close)
        } else {
            AppPopups.shared.choose(TrueLoadsWords.asDrawnTitle, text, first: (FailureNoticeWords.close, {}), second: nil,
                                    dismiss: nil)
        }
    }
}
