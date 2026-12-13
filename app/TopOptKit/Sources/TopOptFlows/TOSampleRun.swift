// TOSampleRun.swift — ★ Release 30, the live sample on Topology's Setup page (his plan 2, approved 12-12): running it.
//
//   * A REAL run, always: the sample's job (TOSampleRecipe) runs on the same CarveRunning as Optimize (the Mac's worker
//     now, this iPad's engine once it carries the carve), into the sample's OWN store (CarveFrameStore(sampleRoot:id:),
//     outside every project: never a project's runs, never CarveRunCenter's list). Nothing on screen pretends to be the
//     engine: every shape and number here is one the engine wrote.
//   * Refresh cancels the run under way (and its finishes) and carves again with the user's settings as they are now.
//   * It carries on behind: the carve always runs to the engine's path end (the 150 % stop) even when his own margin stops
//     the animation earlier, and it keeps going while he is elsewhere on the page (this model lives outside the views).
//     Leaving the page (`cancel`) and a real Optimize (`realRunStarts`, from CarveRunCenter.start) stop it.
//   * The last done carve is kept on disk and shown at once when the page comes back; a carve that was cancelled or
//     failed goes, and the page goes back to the last done one. Older carves and their finishes are removed.
//   * Generative Design: one version per "Starts to try" (seeds as CarveJob.seeds: 0 is the main blob), all in one job,
//     one start after another (the engine's order), each with its own stops.
//   * The finish, only when the Finish section asks for one (Rounded edges not Off, or Round tube members On): each stop's
//     shape is finished as a pick's is (CarvePickFlow: Topology Optimization redoes the step the careful way, then
//     finishes the frame the redo matched; Generative Design finishes the step itself). His own stop's shape first, in
//     every version, then the other stops' shapes in the background, one at a time; each finished shape is kept.
// No on-screen word comes from here: the page (builder B) says everything, in the approved words.
import Foundation
import TopOptKit

/// What the sample carves with.
public struct TOSampleAsk: Equatable, Sendable {
    /// The version's Setup settings (project.carve).
    public var settings: CarveSettings
    /// The version's Calm surface (project.calmSurface).
    public var calm: CalmSurface
    /// His Safety margin: where the animation stops. The carve itself always goes on to the 150 % stop.
    public var margin: Double

    public init(settings: CarveSettings = CarveSettings(), calm: CalmSurface = CalmSurface(),
                margin: Double = SafetyMargin.defaultValue) {
        self.settings = settings; self.calm = calm; self.margin = margin
    }
}

/// One stop's shape, finished alongside.
public enum TOSampleFinish: Equatable, Sendable {
    /// Waits its turn.
    case waiting
    /// Being finished ("Rounding the edges").
    case rounding
    /// Finished: its file and its own checked numbers (shown whether they pass or not).
    case done(CarveFinishedResult)
    /// It did not finish (a technical stop): the shape shows as the carve made it.
    case failed
}

/// The shape of one version a finish is for.
public struct TOSampleFinishKey: Hashable, Sendable {
    public let seed: Int
    public let step: Int
    public init(seed: Int, step: Int) { self.seed = seed; self.step = step }
}

@MainActor
public final class TOSampleRun: ObservableObject {
    public enum Phase: Equatable, Sendable {
        case idle, running, done, cancelled
        /// The String is for the log, never the screen.
        case failed(String)
    }

    /// The sample's store id (its folder name, and the worker's `runs` folder).
    public static let sampleID = UUID(uuidString: "5A3B1E00-7050-4D50-8000-0000000000A1")!
    /// Where the sample keeps its carves: beside the projects, never inside them.
    public nonisolated static var defaultRoot: URL {
        let base = (try? FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask,
                                                 appropriateFor: nil, create: true))
            ?? FileManager.default.temporaryDirectory
        return base.appendingPathComponent("TopOpt/TOSetupSample", isDirectory: true)
    }
    /// The worker's label for the sample's jobs (the sample's approved title).
    static let workerLabel = "Sample bracket"

    /// The page's sample.
    public static let shared = TOSampleRun()

    /// Reads one start of a run from the store (tests read their own).
    public typealias Reader = @Sendable (CarveFrameStore, CarveRunStart) -> TOSampleTrackRead?

    public let store: CarveFrameStore
    private let reader: Reader

    @Published public private(set) var phase: Phase = .idle
    /// The carve shown: its run id (a version's frames are `store.frames(version.start)`).
    @Published public private(set) var run: String?
    @Published public private(set) var process: DesignProcess = .topologyOptimization
    @Published public private(set) var versions: [TOSampleVersion] = []
    /// The latest frame's round (within its step).
    @Published public private(set) var round = 0
    /// The version carving now (by seed); nil when none is.
    @Published public private(set) var carvingSeed: Int?
    /// His Safety margin (where the animation stops).
    @Published public private(set) var userMargin: Double = SafetyMargin.defaultValue
    /// The weight buttons, grams (PROVISIONAL until the 54 N recipe's real runs).
    @Published public var weightStops: [Double] = TOSampleStops.provisionalWeightGrams
    /// The finished shapes, by version and step.
    @Published public private(set) var finishes: [TOSampleFinishKey: TOSampleFinish] = [:]
    /// The Finish section asks for a finish.
    @Published public private(set) var finishOn = false

    /// The ladder's planned steps (17 or 26); the path ends sooner, at its first step under 150 %.
    public var plannedSteps: Int { TOSampleRecipe.rungs(process).count }
    /// The margin buttons: 150 · 175 · 200 % and his own, ascending (lightest shape on the left).
    public var marginStops: [Double] { TOSampleStops.margins(user: userMargin) }
    /// The weight buttons, ascending (lightest on the left).
    public var sortedWeightStops: [Double] { weightStops.sorted() }

    // the carve shown and the one under way
    private var generation = 0
    private var shownJob: [String: Any]?
    private var shownFinish: CarveFinishChoice?
    /// What a finish's jobs need from the page (Refresh brings them; a carve restored after a relaunch has none until then).
    private var materialsPath = "", rulesPath = ""
    private var runner: CarveRunning?
    private var pathCancel: CarveCancel?
    /// The last done carve: kept until a newer one is done (a cancelled or failed one goes back to it).
    private var kept: String?
    private var keptFinish: CarveFinishChoice?
    // the finishes: the shapes queued (in the order found) and the one running
    private var finishQueue: [TOSampleFinishKey: CarveFrameRef] = [:]
    private var finishOrder: [TOSampleFinishKey] = []
    private var finishRunning: TOSampleFinishKey?
    private var finishCancel: CarveCancel?
    /// A live read of the carving versions is under way off the main actor / frames came meanwhile (one more read).
    private var reading = false, readAgain = false

    /// Every sample model alive (a real Optimize stops them all).
    private static var live: [WeakSample] = []
    private struct WeakSample { weak var run: TOSampleRun? }

    public init(root: URL = TOSampleRun.defaultRoot, reader: @escaping Reader = TOSampleRun.readTrack) {
        store = CarveFrameStore(sampleRoot: root, id: Self.sampleID)
        self.reader = reader
        Self.live = Self.live.filter { $0.run != nil } + [WeakSample(run: self)]
        restore()
    }

    // MARK: what the page calls

    /// Refresh: the run under way (and its finishes) is cancelled, and the sample carves again with `ask`.
    public func refresh(_ ask: TOSampleAsk, runner: CarveRunning, materialsPath: String, rulesPath: String) {
        stopUnderWay()
        userMargin = ask.margin
        let runID = store.newRunID()
        guard let job = TOSampleRecipe.job(settings: ask.settings, calm: ask.calm, run: runID),
              let data = try? CarveJob.data(job), let model = TOSampleRecipe.modelURL,
              FileManager.default.fileExists(atPath: model.path) else {
            phase = .failed("the sample's bracket or its job is missing from the app")
            return
        }
        generation += 1
        let gen = generation
        let s = TOSampleRecipe.runSettings(ask.settings)
        let seeds = CarveJob.seeds(s)
        let rj = CarveRunJob(projectID: Self.sampleID, run: runID, jobJSON: data, modelPath: model.path,
                             projectName: Self.workerLabel, process: s.process, exact: .pickedStepOnly, seeds: seeds,
                             resolution: TOSampleRecipe.grid, materialsPath: materialsPath, rulesPath: rulesPath,
                             sample: true)
        do {
            try store.saveJob(run: runID, data: data)   // kept with the run: what it was made with, after a relaunch too
        } catch {
            phase = .failed("the sample's folder could not be written: \(error)")
            return
        }
        prune(keeping: [kept, runID])
        shownJob = job
        shownFinish = TOSampleRecipe.finish(ask.settings)
        finishOn = shownFinish != nil
        self.materialsPath = materialsPath
        self.rulesPath = rulesPath
        self.runner = runner
        process = s.process
        run = runID
        round = 0
        carvingSeed = seeds.first
        versions = seeds.enumerated().map {
            TOSampleVersion(number: $0.offset + 1, seed: $0.element, start: CarveRunStart(run: runID, seed: $0.element))
        }
        clearFinishes()
        saveSampleRecord()
        phase = .running
        let cancel = CarveCancel()
        pathCancel = cancel
        let callbacks = CarveRunCallbacks(
            onRound: { [weak self] r in Task { @MainActor in self?.roundDone(r, gen) } },
            onFrame: { [weak self] e in Task { @MainActor in self?.frameArrived(e, gen) } })
        let store = self.store
        Task.detached { [weak self] in
            let end: Result<CarveRunEnd, Error>
            do {
                end = .success(try await runner.run(rj, store: store, resume: false, callbacks: callbacks, cancel: cancel))
            } catch {
                end = .failure(error)
            }
            await self?.pathEnded(end, run: runID, gen: gen)
        }
    }

    /// Stops the sample's carve and its finishes (leaving the page). The page goes back to the last done carve.
    public func cancel() {
        pathCancel?.cancel()
        cancelFinishes()
    }

    /// ★ A real run always comes first: CarveRunCenter.start (Optimize, a pick's start) stops every sample.
    public static func realRunStarts() {
        for w in live { w.run?.cancel() }
    }

    /// His Safety margin changed: the stops follow, nothing runs again (his stop's shape is finished first).
    public func setUserMargin(_ m: Double) {
        userMargin = m
        scheduleFinishes()
    }

    /// Whether the carve shown was made with `ask` (Refresh shows when it is not).
    public func isCurrent(_ ask: TOSampleAsk) -> Bool {
        guard let shown = shownJob, let now = TOSampleRecipe.job(settings: ask.settings, calm: ask.calm, run: "now")
        else { return false }
        return TOSampleRecipe.sameCarve(shown, now) && shownFinish == TOSampleRecipe.finish(ask.settings)
    }

    /// Where `stop` lands on version `index` (an index into `versions`).
    public func landing(_ stop: TOSampleStop, version index: Int) -> TOSampleLanding {
        guard versions.indices.contains(index) else { return .onItsWay }
        return TOSampleStops.landing(stop, versions[index])
    }

    /// The weight the %s are of: the main blob's start (seed 0), the first shape the carve checks, in both processes.
    public var referenceStartGrams: Double? {
        versions.first { $0.seed == 0 }?.startShape?.grams
    }

    /// `grams` as a % of the start weight.
    public func percentOfStart(_ grams: Double) -> Double? {
        referenceStartGrams.flatMap { $0 > 0 ? grams / $0 * 100 : nil }
    }

    /// The finish of `shape` on version `index`, when one was asked for (nil: none, or the start, which is not finished).
    public func finish(of shape: TOSampleShape, version index: Int) -> TOSampleFinish? {
        guard versions.indices.contains(index), let step = shape.step else { return nil }
        return finishes[TOSampleFinishKey(seed: versions[index].seed, step: step)]
    }

    // MARK: the path's events

    func roundDone(_ r: Int, _ gen: Int) {
        guard gen == generation, phase == .running else { return }
        round = r
    }

    func frameArrived(_ e: CarveFrameEvent, _ gen: Int) {
        guard gen == generation, phase == .running, e.run == run else { return }
        round = e.round
        carvingSeed = e.startSeed
        readLive()
    }

    /// The versions still carving, read again OFF the main actor: a frame every round (snap_every 1) comes every
    /// 0.3-0.4 s, and the engine's frame listing shares one lock with frame meshing (bridge.cpp's frames cache), so a
    /// read on the main actor could wait for a mesh. The listing itself is incremental (the engine keeps a reader per
    /// frames.bin and reads only the records written since; no frame is decoded). One read at a time; frames that come
    /// meanwhile get one more read after it. The carve's end reads everything once more (pathEnded).
    private func readLive() {
        if reading { readAgain = true; return }
        guard phase == .running, let r = run else { return }
        let todo = versions.filter { !$0.ended }.map { (number: $0.number, seed: $0.seed, start: $0.start) }
        guard !todo.isEmpty else { return }
        reading = true
        let gen = generation, store = self.store, reader = self.reader
        Task.detached { [weak self] in
            let read = todo.map { TOSampleStops.version(number: $0.number, seed: $0.seed, run: r, read: reader(store, $0.start)) }
            await self?.liveRead(read, gen: gen)
        }
    }

    private func liveRead(_ read: [TOSampleVersion], gen: Int) {
        reading = false
        if gen == generation, phase == .running {
            for n in read {
                if let i = versions.firstIndex(where: { $0.seed == n.seed }), !versions[i].ended { versions[i] = n }
            }
            scheduleFinishes()
        }
        if readAgain {
            readAgain = false
            readLive()
        }
    }

    func pathEnded(_ end: Result<CarveRunEnd, Error>, run ended: String, gen: Int) {
        guard gen == generation else {
            // a carve Refresh replaced: its files go (they were brought in before its runner returned)
            remove(run: ended)
            return
        }
        pathCancel = nil
        carvingSeed = nil
        switch end {
        case .success(let e) where e.state == .done:
            phase = .done
            reload(done: true)
            kept = ended
            keptFinish = shownFinish
            prune(keeping: [ended])
            saveSampleRecord()
            scheduleFinishes()
        case .success(let e):
            let why = e.state == .cancelled ? nil
                : (e.message ?? e.failure?.title ?? "the sample's carve stopped (\(e.state.rawValue))")
            dropUnderWay(ended, why: why)
        case .failure(let error):
            dropUnderWay(ended, why: (error as? RemoteRunError)?.message ?? "\(error)")
        }
    }

    /// A carve that was cancelled or failed goes; the last done one is shown again (its finishes as they were). Its
    /// reason goes to the log; `.failed` only when there is no done carve to show.
    private func dropUnderWay(_ ended: String, why: String?) {
        cancelFinishes()
        remove(run: ended)
        if let why { NSLog("TopOpt sample: %@", why) }
        if let k = kept, let job = store.job(run: k) {
            shownFinish = keptFinish
            adopt(run: k, job: job)
            phase = .done
        } else {
            run = nil
            versions = []
            shownJob = nil
            shownFinish = nil
            finishOn = false
            clearFinishes()
            phase = why.map { .failed($0) } ?? .cancelled
        }
        saveSampleRecord()
    }

    /// Every started version, read again from the store.
    private func reload(done: Bool) {
        guard let r = run else { return }
        versions = versions.map { v in
            if v.ended && !done { return v }   // an ended start does not change
            var n = TOSampleStops.version(number: v.number, seed: v.seed, run: r, read: reader(store, v.start))
            if done && n.started { n.ended = true }
            return n
        }
    }

    private func stopUnderWay() {
        pathCancel?.cancel()
        pathCancel = nil
        cancelFinishes()
    }

    // MARK: the finishes

    private func clearFinishes() {
        cancelFinishes()
        finishes = [:]
    }

    /// The chain under way is cancelled and nothing more is queued; finished shapes stay.
    private func cancelFinishes() {
        finishCancel?.cancel()
        finishQueue = [:]
        finishOrder = []
        finishes = finishes.filter { if case .done = $0.value { return true }; return $0.value == .failed }
    }

    /// The stops in the order their shapes are finished: his own first, then the other margins, then the weights.
    private var finishStops: [TOSampleStop] {
        [.margin(userMargin)] + marginStops.filter { abs($0 - userMargin) > 1e-6 }.map { .margin($0) }
            + sortedWeightStops.map { .weight($0) }
    }

    /// Every stop's shape that has come and has no finish yet is queued; then the next one starts.
    private func scheduleFinishes() {
        guard shownFinish != nil, runner != nil, let r = run,
              phase == .running || phase == .done else { return }
        for stop in finishStops {
            for v in versions {
                guard case .shape(let s) = TOSampleStops.landing(stop, v), let step = s.step else { continue }
                let key = TOSampleFinishKey(seed: v.seed, step: step)
                guard finishes[key] == nil, finishQueue[key] == nil else { continue }
                finishQueue[key] = CarveFrameRef(run: r, start: v.seed, step: step, round: nil)
                finishOrder.append(key)
                finishes[key] = .waiting
            }
        }
        startNextFinish()
    }

    /// His own stop's shape in every version as far as each has come, and whether it has settled in every version.
    private var userKeys: (keys: Set<TOSampleFinishKey>, settled: Bool) {
        var keys: Set<TOSampleFinishKey> = [], settled = true
        for v in versions {
            switch TOSampleStops.landing(.margin(userMargin), v) {
            case .shape(let s): if let st = s.step { keys.insert(TOSampleFinishKey(seed: v.seed, step: st)) }
            case .tooHigh: break
            case .onItsWay: settled = false
            }
        }
        return (keys, settled)
    }

    /// The next finish: his own stop's shapes first; the others only once his stop has settled in every version (so his
    /// own is never queued behind them on the Mac's worker, which runs one job at a time).
    private func nextFinish() -> TOSampleFinishKey? {
        let u = userKeys
        if let k = finishOrder.first(where: { u.keys.contains($0) }) { return k }
        return u.settled ? finishOrder.first : nil
    }

    private func startNextFinish() {
        guard finishRunning == nil, let choice = shownFinish, let template = finishTemplate, let runner,
              let key = nextFinish(), let ref = finishQueue[key] else { return }
        finishQueue[key] = nil
        finishOrder.removeAll { $0 == key }
        finishRunning = key
        finishes[key] = .rounding
        let gen = generation
        let cancel = CarveCancel()
        finishCancel = cancel
        let process = self.process
        Task { @MainActor [weak self] in
            guard let self else { return }
            let result = await self.finishChain(ref, process: process, choice: choice, template: template, runner: runner,
                                                cancel: cancel)
            self.finishRunning = nil
            if self.finishCancel === cancel { self.finishCancel = nil }
            if gen == self.generation {
                if cancel.isCancelled {
                    // stopped: asked again meanwhile, it waits its turn; else it is no longer wanted
                    self.finishes[key] = self.finishQueue[key] != nil ? .waiting : nil
                } else {
                    self.finishes[key] = result
                }
            }
            self.startNextFinish()
        }
    }

    /// One stop's shape finished, as a pick's is (CarveFinishJobs): Topology Optimization redoes the preview step the
    /// careful way and finishes the frame the redo matched; Generative Design (final as it goes) finishes the step itself.
    /// Each job goes through the path's runner and keeps its job with its run. Unlike a pick, the shape is finished and
    /// kept whatever its check says (a weight stop can land under the margin: "lighter means weaker"). A chain that stops
    /// leaves none of its runs behind.
    private func finishChain(_ ref: CarveFrameRef, process: DesignProcess, choice: CarveFinishChoice,
                             template: CarveRunJob, runner: CarveRunning, cancel: CarveCancel) async -> TOSampleFinish {
        var made: [String] = []
        do {
            guard let path = store.job(run: ref.run) else { throw TopOptError(message: "the carve's job is not kept") }
            var frame = ref
            if process == .topologyOptimization {
                let redoRun = store.newRunID()
                made.append(redoRun)
                try await runOne(try CarveFinishJobs.redo(path: path, pick: ref, run: redoRun), run: redoRun,
                                 seed: ref.start, template: template, runner: runner, cancel: cancel)
                guard let rec = store.record(CarveRunStart(run: redoRun, seed: ref.start)),
                      let m = CarveFinishJobs.matched(redoRecord: rec, redoRun: redoRun, start: ref.start) else {
                    throw TopOptError(message: "the redo matched no frame")
                }
                frame = m.frame
            }
            let finRun = store.newRunID()
            made.append(finRun)
            try await runOne(try CarveFinishJobs.finish(path: path, frame: frame, run: finRun, choice: choice),
                             run: finRun, seed: frame.start, template: template, runner: runner, cancel: cancel)
            guard let r = CarveFinishedResult.read(store, CarveRunStart(run: finRun, seed: frame.start)) else {
                throw TopOptError(message: "the finished shape did not come back")
            }
            return .done(r)
        } catch {
            for r in made { remove(run: r) }
            if !cancel.isCancelled { NSLog("TopOpt sample finish: %@", "\(error)") }
            return .failed
        }
    }

    /// What a finish chain's jobs are made from: the sample's bracket and the page's materials and rules.
    private var finishTemplate: CarveRunJob? {
        guard let model = TOSampleRecipe.modelURL, let r = run else { return nil }
        return CarveRunJob(projectID: Self.sampleID, run: r, jobJSON: Data(), modelPath: model.path,
                           projectName: Self.workerLabel, process: process, exact: .pickedStepOnly, seeds: [],
                           resolution: TOSampleRecipe.grid, materialsPath: materialsPath, rulesPath: rulesPath,
                           sample: true)
    }

    /// One job of a finish chain through the path's runner, its job kept with its run first.
    private func runOne(_ job: [String: Any], run r: String, seed: Int, template: CarveRunJob, runner: CarveRunning,
                        cancel: CarveCancel) async throws {
        let data = try CarveJob.data(job)
        try store.saveJob(run: r, data: data)
        let rj = CarveRunJob(projectID: template.projectID, run: r, jobJSON: data, modelPath: template.modelPath,
                             projectName: template.projectName, process: template.process, exact: template.exact,
                             seeds: [seed], resolution: CarveFinishJobs.chosenResolution(job) ?? template.resolution,
                             materialsPath: template.materialsPath, rulesPath: template.rulesPath,
                             sample: template.sample)
        let end = try await runner.run(rj, store: store, resume: false, callbacks: CarveRunCallbacks(), cancel: cancel)
        guard end.state == .done, !cancel.isCancelled else {
            throw TopOptError(message: end.message ?? "the finish's run ended \(end.state.rawValue)")
        }
    }

    /// The finished shapes in the store for the carve shown (after a relaunch): a Generative Design finish names the
    /// path's step; a Topology Optimization finish names its redo, which names the path's step.
    private func scanFinishes() {
        guard let path = run else { return }
        var found: [TOSampleFinishKey: TOSampleFinish] = [:]
        for r in store.runs() {
            guard let job = store.job(run: r), (job["mode"] as? String) == "carve_finish",
                  let input = job["input"] as? [String: Any], let from = input["run"] as? String,
                  let seed = (input["start"] as? NSNumber)?.intValue else { continue }
            var step: Int?
            if from == path {
                step = (input["step"] as? NSNumber)?.intValue
            } else if let redo = store.job(run: from), (redo["mode"] as? String) == "carve_redo",
                      let ri = redo["input"] as? [String: Any], (ri["run"] as? String) == path {
                step = (ri["step"] as? NSNumber)?.intValue
            }
            guard let st = step, let res = CarveFinishedResult.read(store, CarveRunStart(run: r, seed: seed)) else { continue }
            found[TOSampleFinishKey(seed: seed, step: st)] = .done(res)
        }
        finishes = found
    }

    // MARK: the store

    /// The sample's own record beside its runs: the carve shown and the finish it was asked for.
    private var sampleRecordURL: URL { store.runsDir.deletingLastPathComponent().appendingPathComponent("sample.json") }

    private func saveSampleRecord() {
        var r: [String: Any] = ["margin": userMargin]
        if let k = kept { r["run"] = k }
        if let f = keptFinish, kept != nil { r["finish"] = ["tubes": f.tubes, "round_box": f.roundBox] }
        try? FileManager.default.createDirectory(at: store.runsDir.deletingLastPathComponent(),
                                                 withIntermediateDirectories: true)
        try? JSONSerialization.data(withJSONObject: r).write(to: sampleRecordURL, options: .atomic)
    }

    /// The last done carve, shown again (the page opens with it at once).
    private func restore() {
        guard let data = try? Data(contentsOf: sampleRecordURL),
              let r = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return }
        if let m = (r["margin"] as? NSNumber)?.doubleValue { userMargin = m }
        guard let k = r["run"] as? String, let job = store.job(run: k),
              (CarvePickFlow.record(store, run: k)?["state"] as? String) == "done" else { return }
        kept = k
        if let f = r["finish"] as? [String: Any] {
            shownFinish = CarveFinishChoice(tubes: (f["tubes"] as? Bool) ?? false, roundBox: f["round_box"] as? String ?? "off")
        }
        keptFinish = shownFinish
        adopt(run: k, job: job)
        phase = .done
    }

    /// Shows a done carve of the store: its versions and its finished shapes.
    private func adopt(run k: String, job: [String: Any]) {
        let carve = job["carve"] as? [String: Any] ?? [:]
        process = DesignProcess(rawValue: carve["process"] as? String ?? "") ?? .topologyOptimization
        let seeds = (carve["start_seeds"] as? [NSNumber])?.map(\.intValue) ?? [0]
        run = k
        shownJob = job
        finishOn = shownFinish != nil
        carvingSeed = nil
        versions = seeds.enumerated().map {
            TOSampleVersion(number: $0.offset + 1, seed: $0.element, start: CarveRunStart(run: k, seed: $0.element))
        }
        reload(done: true)
        cancelFinishes()
        scanFinishes()
    }

    /// Removes every run but `keep`'s carves and their redos and finishes.
    private func prune(keeping keep: [String?]) {
        var keepSet = Set(keep.compactMap { $0 })
        let all = store.runs()
        var inputs: [String: String] = [:]
        for r in all {
            if let from = (store.job(run: r)?["input"] as? [String: Any])?["run"] as? String { inputs[r] = from }
        }
        var grew = true
        while grew {
            grew = false
            for (r, from) in inputs where !keepSet.contains(r) && keepSet.contains(from) {
                keepSet.insert(r)
                grew = true
            }
        }
        for r in all where !keepSet.contains(r) { remove(run: r) }
    }

    /// A run and the iPad's job folder for it.
    private func remove(run r: String) {
        store.remove(run: r)
        try? FileManager.default.removeItem(at: BridgeCarveRunner.jobDir(store, run: r))
    }

    // MARK: reading the engine's files

    /// One start of a run: its frames (the engine lists frames.bin) and its record (carve.json, at the start's end).
    public nonisolated static func readTrack(_ store: CarveFrameStore, _ s: CarveRunStart) -> TOSampleTrackRead? {
        guard FileManager.default.fileExists(atPath: store.framesURL(s).path), let list = try? store.frames(s),
              !list.frames.isEmpty else { return nil }
        let rec = store.record(s)
        func num(_ k: String) -> Double? { (rec?[k] as? NSNumber)?.doubleValue }
        let end = rec?["path_end"]
        return TOSampleTrackRead(frames: list.frames.map(CarveTimelineFrame.init),
                                 startGrams: num("start_printed_grams").flatMap { $0 > 0 ? $0 : nil },
                                 startHolds: num("start_margin").flatMap { $0 >= 0 ? $0 : nil },
                                 ended: end != nil && !(end is NSNull))
    }
}
