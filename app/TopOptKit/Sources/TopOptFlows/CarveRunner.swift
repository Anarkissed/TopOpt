// CarveRunner.swift — ★ Stage 7 step 18 ("App: running, on the Mac and the iPad", stage-7-app-plan.md section B row 18):
// where a carve_path job runs, behind one protocol (`CarveRunning`):
//
//   * THE MAC (`WorkerCarveRunner`): the worker's carve modes (step 9). The job goes to the worker with the project's runs
//     folder named (`runs` = the version's id); every `frame` event is live, and the run's files (run.json, each start's
//     frames.bin and carve.json, drawn_parts.stl) are brought into the version as they grow (CarveFrameStore.save). With
//     "Final carve alongside" the worker starts the final beside the preview (its `alongside` event) and its frames come in
//     the same way; when only one run fits, the worker runs "Picked step only" and the app says so.
//   * THE IPAD (`BridgeCarveRunner`): the carve in the app, through TOSurface's bridge (step 15, `TopOptCarveBridge`). The
//     bridge calls sit behind `CarveBridge`, so tests drive the app side with their own stand-ins (a bridge that has not
//     landed is a test's red control only: the app never shows a "comes later" line, #362 12-12).
//
// Cancel keeps every frame made so far: the Mac brings the run's files in after the worker's `cancelled`; the iPad's engine
// writes them straight into the version.
import Foundation
import TopOptKit
#if os(iOS)
import os
#endif

// MARK: - what a run reports

/// One frame, as a run reports it (the worker's `frame` event, the bridge's CarveFrameInfo). Reported once the frame is on
/// disk in the version.
public struct CarveFrameEvent: Equatable, Sendable {
    public var run: String
    public var startSeed: Int
    public var step: Int
    public var round: Int
    public var stepEnd: Bool
    public var share: Double
    public var grams: Double?
    public var margin: Double?
    public var pieces: Int
    public var seconds: Double

    public init(run: String, startSeed: Int, step: Int, round: Int, stepEnd: Bool = false, share: Double = 1,
                grams: Double? = nil, margin: Double? = nil, pieces: Int = 1, seconds: Double = 0) {
        self.run = run; self.startSeed = startSeed; self.step = step; self.round = round; self.stepEnd = stepEnd
        self.share = share; self.grams = grams; self.margin = margin; self.pieces = pieces; self.seconds = seconds
    }
}

/// How a run ended (the bridge's carve_run_state words).
public enum CarveRunState: String, Codable, Sendable {
    case done, cancelled, stopped, failed, none
}

public struct CarveRunEnd: Equatable, Sendable {
    public var state: CarveRunState
    public var message: String?
    /// The run carried on from its last step end (the iPad, after iOS stopped it).
    public var resumed: Bool
    public var threadsUsed: Int?
    /// "Final carve alongside": the final's own run, when it started.
    public var finalRun: String?
    /// ★ #362 12-12: a failed run's reason, release 29's failure block (the worker's `error` event carries it: core's, or
    /// the worker's own out_of_memory / stopped_unexpectedly for a CLI that wrote no report). Said in release 29's centred
    /// pop-up, in the approved catalogue's words; the engine's own text stays behind its (i), never on the screen.
    public var failure: FailureNotice?

    public init(state: CarveRunState, message: String? = nil, resumed: Bool = false, threadsUsed: Int? = nil,
                finalRun: String? = nil, failure: FailureNotice? = nil) {
        self.state = state; self.message = message; self.resumed = resumed; self.threadsUsed = threadsUsed
        self.finalRun = finalRun; self.failure = failure
    }

    /// The worker's `error` event: its failure block with its message (the message is the engine's stderr when the CLI
    /// wrote no report).
    static func workerError(_ ev: [String: Any]) -> CarveRunEnd {
        CarveRunEnd(state: .failed, message: ev["message"] as? String, failure: FailureNotice.parse(ev["failure"]))
    }
}

/// A carve_path job, ready to run.
public struct CarveRunJob: Equatable, Sendable {
    public let projectID: UUID
    public let run: String
    public let jobJSON: Data
    public let modelPath: String
    public let projectName: String
    public let process: DesignProcess
    public let exact: ExactShape
    public let seeds: [Int]
    public let resolution: Int
    public var materialsPath: String
    public var rulesPath: String
    /// ★ Release 30: one of the live TO Setup sample's own jobs (TOSampleRun), never a project's. On the Mac worker it
    /// goes as the multipart field `sample` = "1" (never a job.json key): the worker posts no notice for it and keeps
    /// only the sample's latest carve.
    public var sample: Bool

    public init(projectID: UUID, run: String, jobJSON: Data, modelPath: String, projectName: String,
                process: DesignProcess, exact: ExactShape, seeds: [Int], resolution: Int,
                materialsPath: String = "", rulesPath: String = "", sample: Bool = false) {
        self.projectID = projectID; self.run = run; self.jobJSON = jobJSON; self.modelPath = modelPath
        self.projectName = projectName; self.process = process; self.exact = exact; self.seeds = seeds
        self.resolution = resolution; self.materialsPath = materialsPath; self.rulesPath = rulesPath
        self.sample = sample
    }

    /// A carve_finish (the pick's finish): the engine never cancels one part way (1-4 minutes at Fast).
    public var isFinish: Bool {
        ((try? JSONSerialization.jsonObject(with: jobJSON)) as? [String: Any])?["mode"] as? String == "carve_finish"
    }
}

/// What a run tells the app on the way (said in a centred pop-up).
public enum CarveRunNote: Equatable, Sendable {
    /// "Final carve alongside" did not fit: this run is "Picked step only" (the worker's words, for the log).
    case pickedStepOnly(String)
    /// "Final carve alongside": the final started beside the preview.
    case finalStarted(run: String)
}

/// The cancel flag the engine reads (the bridge's `const bool* cancel`) and the worker's follower polls.
public final class CarveCancel: @unchecked Sendable {
    public let pointer: UnsafeMutablePointer<Bool>
    public init() {
        pointer = .allocate(capacity: 1)
        pointer.initialize(to: false)
    }
    deinit { pointer.deallocate() }
    public var isCancelled: Bool { pointer.pointee }
    public func cancel() { pointer.pointee = true }
}

public struct CarveRunCallbacks: Sendable {
    /// Rounds done so far (progress counts rounds).
    public var onRound: @Sendable (Int) -> Void
    /// A frame is on disk in the version.
    public var onFrame: @Sendable (CarveFrameEvent) -> Void
    public var onNote: @Sendable (CarveRunNote) -> Void

    public init(onRound: @escaping @Sendable (Int) -> Void = { _ in },
                onFrame: @escaping @Sendable (CarveFrameEvent) -> Void = { _ in },
                onNote: @escaping @Sendable (CarveRunNote) -> Void = { _ in }) {
        self.onRound = onRound; self.onFrame = onFrame; self.onNote = onNote
    }
}

/// Where a carve job runs. `resume`: carry on a run iOS stopped (the iPad only).
public protocol CarveRunning: AnyObject, Sendable {
    func run(_ job: CarveRunJob, store: CarveFrameStore, resume: Bool, callbacks: CarveRunCallbacks,
             cancel: CarveCancel) async throws -> CarveRunEnd
}

// MARK: - the Mac: the worker's carve modes (step 9)

public final class WorkerCarveRunner: CarveRunning, @unchecked Sendable {
    let config: RemoteRunnerConfig
    private let session: URLSession
    private let streamSession: URLSession
    /// The app's core build (the worker's must be the same core: a different core makes a different part).
    let expectedFingerprint: String
    /// RED CONTROL (tests): frames are brought in only at the run's end.
    nonisolated(unsafe) static var controlSyncAtEndOnly = false

    public init(config: RemoteRunnerConfig) {
        self.config = config
        self.expectedFingerprint = config.expectedFingerprint
        let c = URLSessionConfiguration.ephemeral
        c.timeoutIntervalForRequest = config.controlTimeout
        session = URLSession(configuration: c)
        let s = URLSessionConfiguration.ephemeral
        s.timeoutIntervalForRequest = config.requestTimeout
        s.timeoutIntervalForResource = 60 * 60 * 24 * 7
        streamSession = URLSession(configuration: s)
    }

    public func run(_ job: CarveRunJob, store: CarveFrameStore, resume: Bool, callbacks: CarveRunCallbacks,
                    cancel: CarveCancel) async throws -> CarveRunEnd {
        // 1) the same core (STEP 3d's guard)
        let health = try await getJSON(url("health"))
        let fp = health["fingerprint"] as? String ?? "unknown"
        guard fp == expectedFingerprint else {
            throw RemoteRunError("worker core mismatch: worker \(fp), app \(expectedFingerprint). Rebuild the worker's "
                                 + "topopt-cli from the same commit.")
        }
        // 2) the job, with the version's runs folder named
        let jobID = try await post(job)
        // 3) its events, and the final's when it runs alongside
        // ★ step 21: the job is kept with the run (a pick builds from it); a finish's own files come in too
        let isFinish = ((try? JSONSerialization.jsonObject(with: job.jobJSON)) as? [String: Any])?["mode"] as? String
            == "carve_finish"
        let preview = Follower(runner: self, jobID: jobID, run: job.run, seeds: job.seeds, store: store,
                               callbacks: callbacks, cancel: cancel, jobJSON: job.jobJSON, finish: isFinish)
        var end = try await preview.follow()
        if let final = preview.alongside {
            let f = Follower(runner: self, jobID: final.jobID, run: final.run, seeds: job.seeds, store: store,
                             callbacks: callbacks, cancel: cancel)
            let fe = try await f.follow()
            if end.state == .done, fe.state != .done { end.state = fe.state; end.message = fe.message; end.failure = fe.failure }
            end.finalRun = final.run
        }
        return end
    }

    // MARK: the worker's routes

    func url(_ path: String) -> URL { config.baseURL.appendingPathComponent(path) }

    func getJSON(_ u: URL) async throws -> [String: Any] {
        let (data, _) = try await session.data(from: u)
        guard let obj = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            throw RemoteRunError("the Mac's answer did not read")
        }
        return obj
    }

    /// A file of the job's run folder, or nil when it is not there yet.
    func file(_ jobID: String, _ path: String) async -> Data? {
        guard let (data, resp) = try? await session.data(from: url("jobs/\(jobID)/files/\(path)")),
              (resp as? HTTPURLResponse)?.statusCode == 200 else { return nil }
        return data
    }

    func delete(_ jobID: String) async {
        var req = URLRequest(url: url("jobs/\(jobID)"))
        req.httpMethod = "DELETE"
        _ = try? await session.data(for: req)
    }

    /// The multipart upload: the model, job.json, the project's name, its faces, and `runs` (the version's id); a
    /// sample job adds `sample` = "1" (release 30).
    static func uploadParts(_ job: CarveRunJob, model: Data) -> [RemoteRun.UploadPart] {
        var parts = RemoteRun.uploadParts(modelPath: job.modelPath, model: model, jobJSON: job.jobJSON,
                                          projectName: job.projectName)
        parts.append(RemoteRun.UploadPart(name: "runs", filename: nil, contentType: nil,
                                          data: Data(job.projectID.uuidString.utf8)))
        if job.sample {
            parts.append(RemoteRun.UploadPart(name: "sample", filename: nil, contentType: nil, data: Data("1".utf8)))
        }
        return parts
    }

    private func post(_ job: CarveRunJob) async throws -> String {
        let model = try Data(contentsOf: URL(fileURLWithPath: job.modelPath))
        let boundary = "topopt-\(UUID().uuidString)"
        var body = Data()
        for p in Self.uploadParts(job, model: model) {
            var headers = "Content-Disposition: form-data; name=\"\(p.name)\""
            if let f = p.filename { headers += "; filename=\"\(f)\"" }
            if let t = p.contentType { headers += "\r\nContent-Type: \(t)" }
            body.append(Data("--\(boundary)\r\n\(headers)\r\n\r\n".utf8))
            body.append(p.data)
            body.append(Data("\r\n".utf8))
        }
        body.append(Data("--\(boundary)--\r\n".utf8))
        var req = URLRequest(url: url("jobs"))
        req.httpMethod = "POST"
        req.setValue("multipart/form-data; boundary=\(boundary)", forHTTPHeaderField: "Content-Type")
        let (data, _) = try await session.upload(for: req, from: body)
        guard let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let id = obj["job_id"] as? String else {
            let why = (try? JSONSerialization.jsonObject(with: data) as? [String: Any])?["error"] as? String
            throw RemoteRunError("submit failed: \(why ?? "no job_id")")
        }
        return id
    }

    /// One worker job's stream: its events in order (a dropped stream reconnects; the worker replays from the start and
    /// the events already read are skipped), its run's files brought into the version as frames come.
    final class Follower: @unchecked Sendable {
        let runner: WorkerCarveRunner
        let jobID: String, run: String, seeds: [Int]
        let store: CarveFrameStore
        let callbacks: CarveRunCallbacks
        let cancel: CarveCancel
        private(set) var alongside: (jobID: String, run: String)?
        private var seen = 0
        private var latest: CarveFrameEvent?
        private let sync = SyncGate()

        /// ★ Step 21: the job the app sent (kept as job.json with the run), and whether it is a finish (its
        /// finished.stl and step 14's design.bin and fields.bin come in with its carve.json).
        let jobJSON: Data?
        let finish: Bool

        init(runner: WorkerCarveRunner, jobID: String, run: String, seeds: [Int], store: CarveFrameStore,
             callbacks: CarveRunCallbacks, cancel: CarveCancel, jobJSON: Data? = nil, finish: Bool = false) {
            self.runner = runner; self.jobID = jobID; self.run = run; self.seeds = seeds; self.store = store
            self.callbacks = callbacks; self.cancel = cancel; self.jobJSON = jobJSON; self.finish = finish
        }

        func follow() async throws -> CarveRunEnd {
            // cancel: the worker's DELETE (it cancels a final running alongside too), then its `cancelled` ends the stream
            let watcher = Task { [cancel, runner, jobID] in
                while !Task.isCancelled {
                    if cancel.isCancelled { await runner.delete(jobID); return }
                    try? await Task.sleep(nanoseconds: 200_000_000)
                }
            }
            defer { watcher.cancel() }
            var failures = 0
            while true {
                do {
                    if let end = try await readStream() {
                        await bringIn()   // every frame made so far, a cancelled run's too
                        return end
                    }
                } catch {
                    if cancel.isCancelled { await bringIn(); return CarveRunEnd(state: .cancelled) }
                }
                // the stream dropped without its end: the worker is asked, then the stream reopened
                if (try? await runner.getJSON(runner.url("jobs/\(jobID)"))) == nil {
                    failures += 1
                    if failures >= 3 { throw RemoteRunError(RemoteRun.workerUnreachableMessage) }
                } else {
                    failures = 0
                }
                try? await Task.sleep(nanoseconds: UInt64(min(30, 1 << min(failures, 5))) * 1_000_000_000)
            }
        }

        /// Reads the stream to its end event (nil: it dropped first).
        private func readStream() async throws -> CarveRunEnd? {
            let (bytes, _) = try await runner.streamSession.bytes(from: runner.url("jobs/\(jobID)/events"))
            var index = 0
            for try await line in bytes.lines {
                guard line.hasPrefix("data: ") else { continue }
                index += 1
                if index <= seen { continue }   // the replay of what was read before the drop
                seen = index
                guard let data = line.dropFirst(6).data(using: .utf8),
                      let ev = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
                      let type = ev["type"] as? String else { continue }
                if let end = handle(type, ev) { return end }
            }
            return nil
        }

        private func handle(_ type: String, _ ev: [String: Any]) -> CarveRunEnd? {
            func num(_ k: String) -> Double? { (ev[k] as? NSNumber)?.doubleValue }
            switch type {
            case "frame":
                let f = CarveFrameEvent(run: ev["run"] as? String ?? run, startSeed: Int(num("start") ?? 0),
                                        step: Int(num("step") ?? 0), round: Int(num("round") ?? 0),
                                        stepEnd: ev["end"] as? Bool ?? false, share: num("share") ?? 1,
                                        grams: num("grams").flatMap { $0 < 0 ? nil : $0 },
                                        margin: num("margin").flatMap { $0 < 0 ? nil : $0 },
                                        pieces: Int(num("pieces") ?? 1), seconds: num("t") ?? 0)
                latest = f
                callbacks.onRound(f.round)
                if !WorkerCarveRunner.controlSyncAtEndOnly {
                    Task { await self.sync.run { await self.bringIn() } }
                }
            case "alongside":
                if ev["started"] as? Bool == true, let id = ev["job_id"] as? String, let r = ev["run"] as? String {
                    alongside = (id, r)
                    callbacks.onNote(.finalStarted(run: r))
                } else if ev["started"] as? Bool == false {
                    callbacks.onNote(.pickedStepOnly(ev["message"] as? String ?? ""))
                }
            case "done":
                return CarveRunEnd(state: .done)
            case "cancelled":
                return CarveRunEnd(state: .cancelled)
            case "error":
                return CarveRunEnd.workerError(ev)   // ★ #362 12-12: its failure block, never the raw stderr on screen
            default:
                break
            }
            return nil
        }

        /// The run's files, from the worker into the version (written beside, then moved in whole).
        func bringIn() async {
            let tmp = FileManager.default.temporaryDirectory
                .appendingPathComponent("carve-in-\(UUID().uuidString)", isDirectory: true)
            let dir = tmp.appendingPathComponent(run, isDirectory: true)
            defer { try? FileManager.default.removeItem(at: tmp) }
            do {
                try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
                guard let record = await runner.file(jobID, "run.json") else { return }
                try record.write(to: dir.appendingPathComponent("run.json"))
                if let drawn = await runner.file(jobID, "drawn_parts.stl") {
                    try drawn.write(to: dir.appendingPathComponent("drawn_parts.stl"))
                }
                if let j = jobJSON { try j.write(to: dir.appendingPathComponent("job.json")) }
                if let a = try? Data(contentsOf: store.appRecordURL(run: run)) {   // ★ step 21: the app's own record stays
                    try a.write(to: dir.appendingPathComponent("app.json"))
                }
                for seed in seeds {
                    let sub = "start\(seed)"
                    let sd = dir.appendingPathComponent(sub, isDirectory: true)
                    // a path's and a redo's frames; a finish has none, only its result (step 21)
                    let names = finish ? ["carve.json", "finished.stl", "design.bin", "fields.bin"]
                                       : ["frames.bin", "carve.json"]
                    for name in names {
                        if !finish, name == "carve.json",
                           !FileManager.default.fileExists(atPath: sd.appendingPathComponent("frames.bin").path) { break }
                        guard let data = await runner.file(jobID, "\(sub)/\(name)") else { continue }
                        try FileManager.default.createDirectory(at: sd, withIntermediateDirectories: true)
                        try data.write(to: sd.appendingPathComponent(name))
                    }
                }
                try store.save(run: run, from: dir, store: store.projectStore)
                if let f = latest { callbacks.onFrame(f) }
            } catch {
                // a file that did not come in now comes with the next frame, or at the end
            }
        }
    }

    /// One bring-in at a time; frames that arrive meanwhile are brought in by one more pass after it.
    actor SyncGate {
        private var running = false, again = false
        func run(_ body: @escaping @Sendable () async -> Void) async {
            if running { again = true; return }
            running = true
            repeat { again = false; await body() } while again
            running = false
        }
    }
}

extension CarveFrameStore {
    /// The project store this version lives in (its runs folder is `<root>/<id>/runs`), for `save(run:from:store:)`.
    var projectStore: ProjectStore {
        ProjectStore(rootDir: runsDir.deletingLastPathComponent().deletingLastPathComponent())
    }
}

// MARK: - the iPad: the carve in the app, through the bridge (step 15)

/// One frame as the bridge reports it (step 15's DRAFT CarveFrameInfo; grams and margin below 0 = none).
public struct CarveBridgeFrameInfo: Equatable, Sendable {
    public var startSeed: Int, step: Int, round: Int
    public var flags: UInt32
    public var pieces: Int
    public var share: Double, grams: Double, margin: Double, seconds: Double
    public var offset: Int, bytes: Int

    public init(startSeed: Int, step: Int, round: Int, flags: UInt32 = 0, pieces: Int = 1, share: Double = 1,
                grams: Double = -1, margin: Double = -1, seconds: Double = 0, offset: Int = 0, bytes: Int = 0) {
        self.startSeed = startSeed; self.step = step; self.round = round; self.flags = flags; self.pieces = pieces
        self.share = share; self.grams = grams; self.margin = margin; self.seconds = seconds; self.offset = offset
        self.bytes = bytes
    }
}

/// What run_carve_job / resume_carve_job return (step 15's DRAFT CarveRunResult).
public struct CarveBridgeResult: Equatable, Sendable {
    public var runJSON: String
    public var summaries: [String]
    public var state: String
    public var passes: Bool
    public var failedStarts: Int
    public var cancelled: Bool
    public var resumed: Bool
    public var threadsUsed: Int
    public var wallSeconds: Double

    public init(runJSON: String = "", summaries: [String] = [], state: String = "done", passes: Bool = true,
                failedStarts: Int = 0, cancelled: Bool = false, resumed: Bool = false, threadsUsed: Int = 0,
                wallSeconds: Double = 0) {
        self.runJSON = runJSON; self.summaries = summaries; self.state = state; self.passes = passes
        self.failedStarts = failedStarts; self.cancelled = cancelled; self.resumed = resumed
        self.threadsUsed = threadsUsed; self.wallSeconds = wallSeconds
    }
}

/// The files a bridge run reads and the folder it writes into (step 15's DRAFT arguments).
public struct CarveBridgeArgs: Equatable, Sendable {
    public var jobPath: String, jobDir: String, runsDir: String, materialsPath: String, rulesPath: String
}

/// TOSurface's bridge, step 15: one small protocol, so a stand-in tests the app side (`TopOptCarveBridge` is the real one).
public protocol CarveBridge: AnyObject, Sendable {
    /// run_carve_job(job_path, job_dir, runs_dir, materials_path, rules_path, round_fn, frame_fn, ctx, cancel, err).
    func runCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                     onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult
    /// resume_carve_job (the same arguments): carries on from the last step end.
    func resumeCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                        onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult
    /// carve_performance_threads(): the performance cores the carve uses.
    func performanceThreads() -> Int
    /// carve_memory_estimate_gb(job_path): nil when the job does not read.
    func memoryEstimateGB(jobPath: String) -> Double?
    /// carve_run_state(runs_dir, run): "done", "cancelled", "stopped", "failed" or "none". Only "stopped" carries on.
    /// Never asked about a run this app is running now.
    func runState(runsDir: String, run: String) -> CarveRunState
    /// Whether this build carries the bridge's carve.
    var landed: Bool { get }
}

/// The bridge the app uses (tests put a stand-in here).
public enum CarveBridges {
    nonisolated(unsafe) public static var current: CarveBridge = TopOptCarveBridge()
}

/// The iPad's runner: the job written beside the version, run in the app on the performance cores, its frames written by
/// the engine straight into the version's runs folder.
public final class BridgeCarveRunner: CarveRunning, @unchecked Sendable {
    let bridge: CarveBridge
    public init(bridge: CarveBridge = CarveBridges.current) { self.bridge = bridge }

    /// The job's own folder (its model copy and job.json), beside the version's runs: `<project>/carve-jobs/<run>/`.
    static func jobDir(_ store: CarveFrameStore, run: String) -> URL {
        store.runsDir.deletingLastPathComponent().appendingPathComponent("carve-jobs", isDirectory: true)
            .appendingPathComponent(run, isDirectory: true)
    }

    /// Writes the job and its model (and faces) where the bridge reads them; the same files serve a resume.
    static func stage(_ job: CarveRunJob, store: CarveFrameStore) throws -> CarveBridgeArgs {
        let fm = FileManager.default
        let dir = jobDir(store, run: job.run)
        try fm.createDirectory(at: dir, withIntermediateDirectories: true)
        try fm.createDirectory(at: store.runsDir, withIntermediateDirectories: true)
        let jobURL = dir.appendingPathComponent("job.json")
        if !fm.fileExists(atPath: jobURL.path) { try job.jobJSON.write(to: jobURL) }
        let name = (job.modelPath as NSString).lastPathComponent
        for (src, dst) in [(job.modelPath, name), (job.modelPath + ".faces", name + ".faces")]
        where fm.fileExists(atPath: src) && !fm.fileExists(atPath: dir.appendingPathComponent(dst).path) {
            try fm.copyItem(atPath: src, toPath: dir.appendingPathComponent(dst).path)
        }
        return CarveBridgeArgs(jobPath: jobURL.path, jobDir: dir.path, runsDir: store.runsDir.path,
                               materialsPath: job.materialsPath, rulesPath: job.rulesPath)
    }

    public func run(_ job: CarveRunJob, store: CarveFrameStore, resume: Bool, callbacks: CarveRunCallbacks,
                    cancel: CarveCancel) async throws -> CarveRunEnd {
        try? store.saveJob(run: job.run, data: job.jobJSON)   // ★ step 21: the job kept with the run
        let args = try Self.stage(job, store: store)
        let run = job.run
        let onRound: (Int) -> Void = { callbacks.onRound($0) }
        let onFrame: (CarveBridgeFrameInfo) -> Void = { f in
            callbacks.onRound(f.round)
            callbacks.onFrame(CarveFrameEvent(run: run, startSeed: f.startSeed, step: f.step, round: f.round,
                                              stepEnd: f.flags & 1 != 0, share: f.share,
                                              grams: f.grams < 0 ? nil : f.grams, margin: f.margin < 0 ? nil : f.margin,
                                              pieces: f.pieces, seconds: f.seconds))
        }
        let bridge = self.bridge
        let result: CarveBridgeResult = try await withCheckedThrowingContinuation { cont in
            Thread.detachNewThread {
                do {
                    let r = resume
                        ? try bridge.resumeCarveJob(args, onRound: onRound, onFrame: onFrame, cancel: cancel.pointer)
                        : try bridge.runCarveJob(args, onRound: onRound, onFrame: onFrame, cancel: cancel.pointer)
                    cont.resume(returning: r)
                } catch {
                    cont.resume(throwing: error)
                }
            }
        }
        let state: CarveRunState = result.cancelled ? .cancelled : CarveRunState(rawValue: result.state) ?? .done
        return CarveRunEnd(state: state, resumed: result.resumed, threadsUsed: result.threadsUsed)
    }
}

// MARK: - the iPad's room: memory before Run, the performance cores

public enum CarveDevice {
    /// The performance cores (hw.perflevel0.logicalcpu; all cores where the system does not say).
    public static var performanceCores: Int {
        var n: Int32 = 0
        var size = MemoryLayout<Int32>.size
        if sysctlbyname("hw.perflevel0.logicalcpu", &n, &size, nil, 0) == 0, n > 0 { return Int(n) }
        return ProcessInfo.processInfo.activeProcessorCount
    }

    /// About how much one carve run takes when only the resolution is known: the engine's rule on a cube-shaped grid
    /// (12-12, measured). Before Run the job's own figure is used (`CarveRunFlow.memoryNeedGB`).
    public static func estimateGB(resolution: Int) -> Double {
        TopOptKit.carveMemoryEstimateGB(resolution: resolution)
    }

    /// The memory this app may still use, or nil where the system does not say (the Mac).
    public static var availableGB: Double? {
        #if os(iOS)
        let b = os_proc_available_memory()
        return b > 0 ? Double(b) / 1_073_741_824 : nil
        #else
        return nil
        #endif
    }

    /// Whether a run of `needGB` fits in `availableGB` (nil: the system does not say, so it runs).
    public static func fits(needGB: Double, availableGB: Double?) -> Bool {
        guard let a = availableGB else { return true }
        return needGB <= a
    }
}


// MARK: - the bridge's own calls (step 15, TOSurface's engine half)

/// Step 15's bridge behind `CarveBridge`: TopOptKit's calls over topoptbridge.run_carve_job / resume_carve_job /
/// carve_performance_threads / carve_memory_estimate_gb / carve_run_state. The app's bridge (`CarveBridges.current`).
public final class TopOptCarveBridge: CarveBridge, @unchecked Sendable {
    public init() {}
    public var landed: Bool { true }
    private func go(_ a: CarveBridgeArgs, resume: Bool, onRound: @escaping (Int) -> Void,
                    onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        let r = try TopOptKit.runCarveJob(
            jobPath: a.jobPath, jobDir: a.jobDir, runsDir: a.runsDir, materialsPath: a.materialsPath,
            rulesPath: a.rulesPath, resume: resume,
            onRound: { _, _, round in onRound(round) },
            onFrame: { f in
                onFrame(CarveBridgeFrameInfo(startSeed: f.startSeed, step: f.step, round: f.round, flags: f.flags.rawValue,
                                             pieces: f.pieces, share: f.share, grams: f.grams ?? -1, margin: f.margin ?? -1,
                                             seconds: f.seconds, offset: Int(f.offset), bytes: f.bytes))
            },
            cancel: cancel)
        return CarveBridgeResult(runJSON: r.runJSON, summaries: r.summaries, state: r.state, passes: r.passes,
                                 failedStarts: r.failedStarts, cancelled: r.cancelled, resumed: r.resumed,
                                 threadsUsed: r.threadsUsed, wallSeconds: r.wallSeconds)
    }
    public func runCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                            onFrame: @escaping (CarveBridgeFrameInfo) -> Void,
                            cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        try go(a, resume: false, onRound: onRound, onFrame: onFrame, cancel: cancel)
    }
    /// Only a "stopped" carve_path carries on; a stopped redo or finish reads "failed" and runs again.
    public func resumeCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                               onFrame: @escaping (CarveBridgeFrameInfo) -> Void,
                               cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        try go(a, resume: true, onRound: onRound, onFrame: onFrame, cancel: cancel)
    }
    public func performanceThreads() -> Int { TopOptKit.carvePerformanceThreads() }
    public func memoryEstimateGB(jobPath: String) -> Double? { try? TopOptKit.carveMemoryEstimateGB(jobPath: jobPath) }
    public func runState(runsDir: String, run: String) -> CarveRunState {
        (try? TopOptKit.carveRunState(runsDir: runsDir, run: run)).flatMap(CarveRunState.init(rawValue:)) ?? .none
    }
}
