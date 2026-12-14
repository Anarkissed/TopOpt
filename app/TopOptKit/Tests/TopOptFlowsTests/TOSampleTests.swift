// TOSampleTests — ★ release 30, the live TO Setup sample, builder A's half (TOSampleRecipe, TOSampleStops, TOSampleRun):
// the recipe pinned to TOSolver's mkjob.py, the stop mapping, and the run model over a stub runner (no engine).
import XCTest
import TopOptKit   // CarveFrameFlags (the engine's frame flags) is TopOptKit's
@testable import TopOptFlows

// MARK: - fixtures

/// What a stub "engine" wrote, per run and start (the run model's reader reads it instead of frames.bin).
final class SampleDisk: @unchecked Sendable {
    private let lock = NSLock()
    private var tracks: [String: TOSampleTrackRead] = [:]
    private func key(_ s: CarveRunStart) -> String { "\(s.run)/\(s.seed)" }

    func append(_ s: CarveRunStart, _ f: CarveTimelineFrame) {
        lock.lock(); defer { lock.unlock() }
        var t = tracks[key(s)] ?? TOSampleTrackRead(frames: [])
        t.frames.append(f)
        tracks[key(s)] = t
    }
    func end(_ s: CarveRunStart, startGrams: Double, startHolds: Double) {
        lock.lock(); defer { lock.unlock() }
        var t = tracks[key(s)] ?? TOSampleTrackRead(frames: [])
        t.startGrams = startGrams; t.startHolds = startHolds; t.ended = true
        tracks[key(s)] = t
    }
    func read(_ s: CarveRunStart) -> TOSampleTrackRead? {
        lock.lock(); defer { lock.unlock() }
        return tracks[key(s)]
    }
}

/// One start's carve as the stub engine plays it: its step ends (check, grams) and its start's own numbers.
struct SampleScript {
    var steps: [(holds: Double, grams: Double)]
    var startHolds: Double
    var startGrams: Double
    /// Step ends whose kept part came loose.
    var breaks: Set<Int> = []

    /// The real 54 N Topology Optimization carve with TX (TOSolver's l_to_def_TX: stops 7/5/4, 1-based).
    static let to54 = SampleScript(steps: [(2.814, 30.43), (2.559, 28.84), (2.306, 27.74), (2.086, 26.24), (1.901, 25.0),
                                           (1.746, 23.89), (1.542, 22.85), (1.409, 22.1)],
                                   startHolds: 3.269, startGrams: 49.02)

    /// Frames: per step one "about" frame (round 1) and its checked end; the first "about" frame scales from the start.
    func frames() -> [CarveTimelineFrame] {
        var out: [CarveTimelineFrame] = []
        for (k, s) in steps.enumerated() {
            let share = s.grams / startGrams * 0.6
            out.append(CarveTimelineFrame(index: out.count, step: k, round: 1, isStepEnd: false, share: share,
                                          grams: share * startGrams, gramsChecked: false, margin: nil, marginChecked: false))
            var flags: CarveFrameFlags = [.stepEnd, .gramsChecked, .marginChecked]
            if s.holds < 1.5 { flags.formUnion([.fails, .pathEnd]) }
            if breaks.contains(k) { flags.insert(.breaks) }
            out.append(CarveTimelineFrame(index: out.count, step: k, round: 12, isStepEnd: true, share: share,
                                          grams: s.grams, gramsChecked: true, margin: s.holds, marginChecked: true,
                                          flags: flags))
        }
        return out
    }

    /// The version as the run model reads it after `count` frames (nil: all, with its record).
    func version(number: Int = 1, seed: Int = 0, run: String = "run-s", count: Int? = nil) -> TOSampleVersion {
        let all = frames()
        let n = count ?? all.count
        let read = TOSampleTrackRead(frames: Array(all.prefix(n)), startGrams: count == nil ? startGrams : nil,
                                     startHolds: count == nil ? startHolds : nil, ended: count == nil)
        return TOSampleStops.version(number: number, seed: seed, run: run, read: n == 0 ? nil : read)
    }
}

/// The sample's runner, no engine: a path plays its scripts (one per seed) into `disk`, frame by frame; a redo and a
/// finish write their records and file as the engine does (StubPickRunner's pattern).
final class StubSampleRunner: CarveRunning, @unchecked Sendable {
    let disk: SampleDisk
    var scripts: [Int: SampleScript]
    /// A path holds after this many frames until it is cancelled (Refresh, leaving the page) or `release` is set.
    var holdAfter: Int?
    var release = false
    var pause: TimeInterval = 0.002
    private let lock = NSLock()
    private var _jobs: [[String: Any]] = []
    private var _cancels: [CarveCancel] = []
    private var _sample: [Bool] = []
    var jobs: [[String: Any]] { lock.lock(); defer { lock.unlock() }; return _jobs }
    /// Each job's `sample` mark, in order (the Mac worker's multipart field `sample`).
    var sampleMarks: [Bool] { lock.lock(); defer { lock.unlock() }; return _sample }
    var cancels: [CarveCancel] { lock.lock(); defer { lock.unlock() }; return _cancels }
    var finishPasses = true

    init(disk: SampleDisk, scripts: [Int: SampleScript]) { self.disk = disk; self.scripts = scripts }

    func run(_ job: CarveRunJob, store: CarveFrameStore, resume: Bool, callbacks: CarveRunCallbacks,
             cancel: CarveCancel) async throws -> CarveRunEnd {
        let j = try XCTUnwrap(try JSONSerialization.jsonObject(with: job.jobJSON) as? [String: Any])
        lock.lock(); _jobs.append(j); _cancels.append(cancel); _sample.append(job.sample); lock.unlock()
        func write(_ obj: [String: Any], _ url: URL) throws {
            try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try JSONSerialization.data(withJSONObject: obj).write(to: url)
        }
        let seed = job.seeds.first ?? 0
        switch j["mode"] as? String {
        case "carve_path":
            try write(["mode": "carve_path", "state": "running"], store.runJSONURL(run: job.run))
            var played = 0
            for s in job.seeds {
                let start = CarveRunStart(run: job.run, seed: s)
                let script = scripts[s] ?? SampleScript.to54
                for f in script.frames() {
                    while let h = holdAfter, played >= h, !release, !cancel.isCancelled {
                        try await Task.sleep(nanoseconds: 2_000_000)
                    }
                    if cancel.isCancelled { return CarveRunEnd(state: .cancelled) }
                    disk.append(start, f)
                    played += 1
                    callbacks.onRound(f.round)
                    callbacks.onFrame(CarveFrameEvent(run: job.run, startSeed: s, step: f.step, round: f.round,
                                                      stepEnd: f.isStepEnd, share: f.share, grams: f.grams,
                                                      margin: f.margin))
                    try await Task.sleep(nanoseconds: UInt64(pause * 1e9))
                }
                disk.end(start, startGrams: script.startGrams, startHolds: script.startHolds)
            }
            try write(["mode": "carve_path", "state": "done"], store.runJSONURL(run: job.run))
        case "carve_redo":
            let input = j["input"] as? [String: Any] ?? [:]
            try write(["mode": "carve_redo", "state": "done", "input": input], store.runJSONURL(run: job.run))
            try write(["mode": "carve_redo", "redo": ["matched": ["step": 0, "end": true], "passes": true, "reason": ""]],
                      store.carveJSONURL(CarveRunStart(run: job.run, seed: seed)))
        case "carve_finish":
            let fin = j["finish"] as? [String: Any] ?? [:]
            try write(["mode": "carve_finish", "passes": finishPasses, "reason": "",
                       "check": ["margin": finishPasses ? 2.2 : 1.2, "printed_grams": 27.5],
                       "parts": [["part": 1, "present": true, "joined": true]], "finish": fin],
                      store.carveJSONURL(CarveRunStart(run: job.run, seed: seed)))
            try Data("solid finished\nendsolid finished\n".utf8)
                .write(to: store.finishedURL(CarveRunStart(run: job.run, seed: seed)))
        default:
            XCTFail("unexpected job mode \(j["mode"] ?? "none")")
        }
        return CarveRunEnd(state: .done)
    }
}

// MARK: - the recipe

final class TOSampleRecipeTests: XCTestCase {
    private static let repoRoot: URL = {
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<5 { u.deleteLastPathComponent() }
        return u
    }()
    private static var toolsDir: URL { repoRoot.appendingPathComponent("tools/to-settings-sample") }

    /// mkjob.py's sample job, restated (TOSolver 12-13): tools/to-settings-sample/job.json + resolution 32 + force
    /// [0, 0, -54] + mode carve_path + the 5 plsm keys + the carve block (TO: role preview, exact pick; GD: role final,
    /// starts and seeds) + the rungs; and carve.snap_every 1 (his 12-10 pick, via 362: a frame every round).
    private func mkjob(_ process: DesignProcess, seeds: [Int] = [0, 1, 2], run: String = "r",
                       pushSmooth: Double = 8, calm: [String: Any]? = nil) throws -> NSDictionary {
        let data = try Data(contentsOf: Self.toolsDir.appendingPathComponent("job.json"))
        var j = try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: Any])
        j["resolution"] = 32
        var plsm: [String: Any] = ["enabled": true, "mma_asymptote_boxes": 4.0, "weight_ramp_steps": 10,
                                   "push_smooth_mm": pushSmooth, "margin_probe_every": 0]
        if let calm { plsm["calm"] = calm }
        j["plsm"] = plsm
        var loads = try XCTUnwrap(j["loads"] as? [String: Any])
        var groups = try XCTUnwrap(loads["groups"] as? [[String: Any]])
        groups[0]["force"] = [0.0, 0.0, -54.0]
        loads["groups"] = groups
        j["loads"] = loads
        j["mode"] = "carve_path"
        var carve: [String: Any] = ["run": run, "process": process.rawValue,
                                    "role": process == .topologyOptimization ? "preview" : "final",
                                    "check_frames": "step_ends", "snap_every": 1]
        if process == .topologyOptimization {
            carve["exact"] = "pick"
            carve["rungs"] = [0.35, 0.29, 0.25, 0.21, 0.18, 0.155, 0.135, 0.12, 0.112, 0.105, 0.098, 0.092, 0.085, 0.08,
                              0.07, 0.06, 0.05]
        } else {
            carve["starts"] = seeds.count
            carve["start_seeds"] = seeds
            carve["rungs"] = [1.0, 0.9, 0.8, 0.72, 0.65, 0.59, 0.54, 0.5, 0.46, 0.42, 0.39, 0.375, 0.36, 0.345, 0.33,
                              0.315, 0.3, 0.29, 0.28, 0.27, 0.26, 0.25, 0.24, 0.23, 0.22, 0.21]
        }
        j["carve"] = carve
        return j as NSDictionary
    }

    private func built(_ s: CarveSettings, calm: CalmSurface = CalmSurface(), run: String = "r") throws -> NSDictionary {
        try XCTUnwrap(TOSampleRecipe.job(settings: s, calm: calm, run: run)) as NSDictionary
    }

    func testTheBundledBracketAndJobAreTheToolsFiles() throws {
        let job = try XCTUnwrap(TOSampleRecipe.baseJobURL), model = try XCTUnwrap(TOSampleRecipe.modelURL)
        XCTAssertEqual(try Data(contentsOf: job), try Data(contentsOf: Self.toolsDir.appendingPathComponent("job.json")),
                       "★ the bundled job is tools/to-settings-sample/job.json, byte for byte")
        XCTAssertEqual(try Data(contentsOf: model), try Data(contentsOf: Self.toolsDir.appendingPathComponent("bracket.stl")),
                       "★ the bundled bracket is tools/to-settings-sample/bracket.stl, byte for byte")
        XCTAssertEqual(TOSampleRecipe.baseJob()?["model"] as? String, model.lastPathComponent, "the job names the bracket")
    }

    func testTopologyOptimizationIsMkjobExactly() throws {
        XCTAssertEqual(try built(CarveSettings()), try mkjob(.topologyOptimization),
                       "★ the default settings' job is TOSolver's l_to_def_TX recipe")
    }

    func testGenerativeDesignIsMkjobExactly() throws {
        XCTAssertEqual(try built(CarveSettings(process: .generativeDesign, starts: 5)),
                       try mkjob(.generativeDesign, seeds: [0, 1, 2, 3, 4]), "★ TOSolver's l_to_def_GX recipe (5 starts)")
        XCTAssertEqual(try built(CarveSettings(process: .generativeDesign)), try mkjob(.generativeDesign),
                       "Starts to try 3 (the default): seeds 0, 1, 2")
    }

    /// Member size, Calm surface and soft floor follow his settings; Quality, Exact shape, Full strength check and the
    /// coarse preview grid never reach the sample.
    func testItFollowsHisSettingsAndNothingElse() throws {
        XCTAssertEqual(try built(CarveSettings(memberSize: .fine)), try mkjob(.topologyOptimization, pushSmooth: 4),
                       "Fine: push_smooth_mm 4 (l_to_fine_TX)")
        XCTAssertEqual(try built(CarveSettings(), calm: CalmSurface(manual: true)),
                       try mkjob(.topologyOptimization, calm: ["mode": "manual", "strength_pct": 100]),
                       "Calm surface Manual 100 % (l_to_calm_TX)")
        XCTAssertEqual(try built(CarveSettings(fullCheck: .everyFrame, exactShape: .wholePathAlongside)),
                       try mkjob(.topologyOptimization), "★ Exact shape and Full strength check don't apply (plan 1 s1)")
        let coarse = CarveJob.coarsePreviewInThisBuild
        CarveJob.coarsePreviewInThisBuild = true
        defer { CarveJob.coarsePreviewInThisBuild = coarse }
        XCTAssertEqual(try built(CarveSettings()), try mkjob(.topologyOptimization),
                       "★ grid 32 always: never the coarse preview's grid or its fallback")
        let soft = CarveSettings.softFloorInThisBuild
        CarveSettings.softFloorInThisBuild = true
        defer { CarveSettings.softFloorInThisBuild = soft }
        let withFloor = try built(CarveSettings(softFloor: true))
        XCTAssertEqual((withFloor["carve"] as? [String: Any])?["soft_floor"] as? Bool, true,
                       "Soft floor goes in the carve, as a project's run sends it, once the engine runs it")
        XCTAssertNil((try built(CarveSettings(process: .generativeDesign, softFloor: true))["carve"] as? [String: Any])?["soft_floor"],
                     "Soft floor is Topology Optimization's only")
    }

    /// ★ His 12-10 pick (via 362): a frame every round, in both processes (the engine's default is 5).
    func testAFrameEveryRound() throws {
        XCTAssertEqual(TOSampleRecipe.snapEvery, 1)
        for p in DesignProcess.allCases {
            XCTAssertEqual((try built(CarveSettings(process: p))["carve"] as? [String: Any])?["snap_every"] as? Int, 1,
                           "carve.snap_every 1 (\(p.rawValue))")
        }
    }

    func testNoSafetyMarginKeyTheCarveGoesTo150() throws {
        let j = try built(CarveSettings())
        XCTAssertNil((j["loads"] as? [String: Any])?["safety_margin"], "★ the path always ends at the 150 % stop")
    }

    func testTheFinishOnlyWhenHeAskedForOne() {
        XCTAssertEqual(TOSampleRecipe.finish(CarveSettings()), CarveFinishChoice(tubes: false, roundBox: "floor"),
                       "Rounded edges starts at Floor only, so the default sample is finished")
        XCTAssertNil(TOSampleRecipe.finish(CarveSettings(roundedEdges: .off)), "Rounded edges Off, tubes Off: no finish")
        XCTAssertEqual(TOSampleRecipe.finish(CarveSettings(roundTubes: true, roundedEdges: .off)),
                       CarveFinishChoice(tubes: true, roundBox: "off"))
        XCTAssertNil(TOSampleRecipe.finish(CarveSettings(softFloor: true, roundedEdges: .off)),
                     "Soft floor is the carve's own key, never a finish job")
    }

    /// Against TOSolver's own job files when they are named (TOSAMPLE_REFERENCE_JOBS = .../tosolver/s7/sample/jobs).
    func testAgainstTOSolversJobFilesWhenNamed() throws {
        guard let dir = ProcessInfo.processInfo.environment["TOSAMPLE_REFERENCE_JOBS"] else {
            throw XCTSkip("TOSAMPLE_REFERENCE_JOBS not set")
        }
        func ref(_ name: String) throws -> NSDictionary {
            let d = try Data(contentsOf: URL(fileURLWithPath: dir).appendingPathComponent("\(name)/job.json"))
            var j = try XCTUnwrap(try JSONSerialization.jsonObject(with: d) as? [String: Any])
            var carve = try XCTUnwrap(j["carve"] as? [String: Any])
            carve["snap_every"] = 1   // the one key added to his runs' jobs since: his 12-10 pick (a frame every round)
            j["carve"] = carve
            return j as NSDictionary
        }
        XCTAssertEqual(try built(CarveSettings()), try ref("l_to_def_TX"))
        XCTAssertEqual(try built(CarveSettings(process: .generativeDesign, starts: 5)), try ref("l_gd_def_GX"))
        XCTAssertEqual(try built(CarveSettings(memberSize: .fine)), try ref("l_to_fine_TX"))
        XCTAssertEqual(try built(CarveSettings(), calm: CalmSurface(manual: true)), try ref("l_to_calm_TX"))
    }
}

// MARK: - the sample's own store

final class TOSampleStoreTests: XCTestCase {
    /// ★ On the Mac worker a sample job carries the field `sample` = "1" (the worker sends no notice for it and keeps
    /// only the sample's latest carve); a project's carve job carries none, and job.json is the same either way.
    func testTheMacUploadMarksOnlyTheSamplesJobs() {
        let job = CarveRunJob(projectID: TOSampleRun.sampleID, run: "r1", jobJSON: Data("{\"mode\":\"carve_path\"}".utf8),
                              modelPath: "/nowhere/bracket.stl", projectName: "Sample bracket", process: .topologyOptimization,
                              exact: .pickedStepOnly, seeds: [0], resolution: 32)
        var marked = job
        marked.sample = true
        let plain = WorkerCarveRunner.uploadParts(job, model: Data("solid".utf8))
        let sample = WorkerCarveRunner.uploadParts(marked, model: Data("solid".utf8))
        XCTAssertFalse(job.sample, "a carve job is a project's unless it says so")
        XCTAssertFalse(plain.contains { $0.name == "sample" })
        XCTAssertEqual(sample.filter { $0.name == "sample" }.map { String(decoding: $0.data, as: UTF8.self) }, ["1"])
        XCTAssertEqual(sample.filter { $0.name != "sample" }, plain, "every other part as before")
        XCTAssertEqual(sample.first { $0.name == "runs" }?.data, Data(TOSampleRun.sampleID.uuidString.utf8))
    }

    /// ★ The sample's store writes without a project.json (it is no project); a project's store still refuses.
    func testTheSampleStoreWritesWithoutAProjectAndAProjectStoreStillRefuses() throws {
        let tmp = FileManager.default.temporaryDirectory.appendingPathComponent("TOSampleStoreTests-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: tmp) }
        let s = CarveFrameStore(sampleRoot: tmp, id: TOSampleRun.sampleID)
        XCTAssertTrue(s.ownRoot)
        XCTAssertEqual(s.runsDir.standardizedFileURL.path,
                       tmp.appendingPathComponent("\(TOSampleRun.sampleID.uuidString)/runs").standardizedFileURL.path)
        try s.saveJob(run: "run-a", data: Data("{\"mode\": \"carve_path\"}".utf8))
        XCTAssertEqual(s.job(run: "run-a")?["mode"] as? String, "carve_path")
        let src = tmp.appendingPathComponent("incoming/run-b")
        try FileManager.default.createDirectory(at: src, withIntermediateDirectories: true)
        try Data("{}".utf8).write(to: src.appendingPathComponent("run.json"))
        try s.save(run: "run-b", from: src, store: s.projectStore)   // the Mac worker's bring-in
        XCTAssertEqual(s.runs(), ["run-a", "run-b"])
        let gone = CarveFrameStore(projectID: UUID(), store: ProjectStore(rootDir: tmp.appendingPathComponent("projects")))
        XCTAssertFalse(gone.ownRoot)
        XCTAssertThrowsError(try gone.saveJob(run: "run-a", data: Data("{}".utf8)), "a gone version is never recreated")
        XCTAssertThrowsError(try gone.save(run: "run-b", from: src, store: gone.projectStore))
        XCTAssertFalse(FileManager.default.fileExists(atPath: gone.runsDir.path))
    }
}

// MARK: - the stops

final class TOSampleStopsTests: XCTestCase {
    private func shape(_ l: TOSampleLanding) -> TOSampleShape? {
        if case .shape(let s) = l { return s }
        return nil
    }

    func testTheMarginButtons() {
        XCTAssertEqual(TOSampleStops.margins(user: 1.5), [1.5, 1.75, 2.0])
        XCTAssertEqual(TOSampleStops.margins(user: 2.0), [1.5, 1.75, 2.0])
        XCTAssertEqual(TOSampleStops.margins(user: 2.5), [1.5, 1.75, 2.0, 2.5], "his own gets its own button, in order")
        XCTAssertEqual(TOSampleStops.margins(user: 3.0), [1.5, 1.75, 2.0, 3.0])
    }

    /// The real 54 N carve: 150 · 175 · 200 % land on steps 7, 5, 4 (TOSolver's 1-based), the engine's 6, 4, 3.
    func testAMarginLandsOnTheLightestShapeThatHoldsIt() {
        let v = SampleScript.to54.version()
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(1.5), v))?.step, 6)
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(1.75), v))?.step, 4)
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(2.0), v))?.step, 3)
        let s = shape(TOSampleStops.landing(.margin(1.5), v))
        XCTAssertEqual(s?.holds, 1.542)
        XCTAssertEqual(s?.grams, 22.85)
        XCTAssertEqual(s?.frameIndex, 13, "the step's end frame")
    }

    /// TOSolver 12-13: GD seed 3's 175 and 200 % land on the same step.
    func testTwoStopsOnOneStep() {
        let v = SampleScript(steps: [(2.6, 30), (2.2, 28), (1.6, 26), (1.45, 25)], startHolds: 3, startGrams: 45).version()
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(2.0), v))?.step, 1)
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(1.75), v))?.step, 1, "★ two stops, one step")
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(1.5), v))?.step, 2)
    }

    func testSameGramsTheStrongerThenTheLater() {
        let v = SampleScript(steps: [(2.4, 30), (2.6, 28), (2.5, 28), (1.4, 25)], startHolds: 3, startGrams: 45).version()
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(2.0), v))?.step, 1, "28 g twice: the one that holds more")
        let w = SampleScript(steps: [(2.4, 30), (2.5, 28), (2.5, 28), (1.4, 25)], startHolds: 3, startGrams: 45).version()
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(2.0), w))?.step, 2, "the same grams and check: the later step")
    }

    /// A margin no step holds: the start, when it holds it; else too high, with the start's own numbers for the pop-up.
    func testAMarginNoStepHolds() throws {
        let v = SampleScript.to54.version()
        let onStart = try XCTUnwrap(shape(TOSampleStops.landing(.margin(3.0), v)))
        XCTAssertEqual(onStart.place, .start, "★ 300 %: no step holds it (2.81x at most), the start does (3.27x)")
        XCTAssertEqual(onStart.frameIndex, 0, "the start shows the version's first frame (his 12-12 (a))")
        XCTAssertEqual(onStart.holds, 3.269)
        XCTAssertEqual(onStart.grams, 49.02)
        guard case .tooHigh(let start, let m) = TOSampleStops.landing(.margin(3.5), v) else {
            return XCTFail("★ 350 %: too high for the sample as it is")
        }
        XCTAssertEqual(start.place, .start)
        XCTAssertEqual(start.holds, 3.269, "x: what the sample holds")
        XCTAssertEqual(m, 3.5, "m: his margin")
        // the carve has passed 350 % but the start's own check comes only at the version's end
        let early = SampleScript.to54.version(count: 4)
        XCTAssertEqual(TOSampleStops.landing(.margin(3.5), early), .onItsWay, "the start's check is not in yet")
    }

    /// A weight stop: the nearest shape (the start included), the lighter on a tie, even under the margin.
    func testAWeightLandsOnTheNearestShape() {
        let v = SampleScript.to54.version()
        XCTAssertEqual(shape(TOSampleStops.landing(.weight(42), v))?.place, .start, "42 g: the start (49.0 g) is nearest")
        XCTAssertEqual(shape(TOSampleStops.landing(.weight(33), v))?.step, 0, "33 g: step 1 (30.4 g)")
        XCTAssertEqual(shape(TOSampleStops.landing(.weight(27), v))?.step, 2, "★ between steps: 27.74 g (0.74 off) not 26.24")
        XCTAssertEqual(shape(TOSampleStops.landing(.weight(29.635), v))?.step, 1, "★ a tie: the lighter (28.84 g)")
        let light = shape(TOSampleStops.landing(.weight(20), v))
        XCTAssertEqual(light?.step, 7, "20 g: the lightest step, 22.1 g")
        XCTAssertEqual(light?.fails, true, "its strength shows as it is, under the margin")
    }

    /// ★ The sample's own weight buttons on the real 54 N carve (plan 2's roles; 362's review of B, 12-13): 49 g the
    /// start at 100 %, 30 g a shape between, 22 g the lightest step under the margin; each on its own shape, none on a
    /// margin stop's.
    func testTheWeightButtonsFollowThe54NCarve() {
        let v = SampleScript.to54.version()
        XCTAssertEqual(TOSampleStops.weightGrams, [22, 30, 49], "lightest on the left")
        let start = shape(TOSampleStops.landing(.weight(49), v))
        XCTAssertEqual(start?.place, .start, "49 g: the start (49.02 g)")
        XCTAssertEqual((49 / SampleScript.to54.startGrams * 100).rounded(), 100, "49 g · 100 %, as plan 2's 42 g · 100 %")
        XCTAssertEqual(shape(TOSampleStops.landing(.weight(30), v))?.step, 0, "30 g: step 1 (30.43 g)")
        XCTAssertEqual((30 / SampleScript.to54.startGrams * 100).rounded(), 61)
        let light = shape(TOSampleStops.landing(.weight(22), v))
        XCTAssertEqual(light?.step, 7, "22 g: the lightest step (22.10 g)")
        XCTAssertEqual(light?.fails, true, "under the margin: lighter means weaker")
        XCTAssertEqual((22 / SampleScript.to54.startGrams * 100).rounded(), 45)
        let margins = [1.5, 1.75, 2.0].compactMap { shape(TOSampleStops.landing(.margin($0), v))?.step }
        XCTAssertEqual(margins, [6, 4, 3])
        let weights = [22.0, 30.0].compactMap { shape(TOSampleStops.landing(.weight($0), v))?.step }
        XCTAssertTrue(Set(weights).isDisjoint(with: margins) && Set(weights).count == 2, "each on its own shape")
    }

    func testOnItsWayUntilTheCarvePassesIt() {
        let v = SampleScript.to54.version(count: 6)   // steps 0-2 ended (2.81, 2.56, 2.31), still carving
        XCTAssertEqual(TOSampleStops.landing(.margin(2.0), v), .onItsWay, "every step so far holds 200 %")
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(2.5), v))?.step, 1, "passed: 2.31 < 2.5")
        XCTAssertEqual(TOSampleStops.landing(.weight(25), v), .onItsWay, "no step at or under 25 g yet")
        XCTAssertEqual(shape(TOSampleStops.landing(.weight(28), v))?.step, 2)
        XCTAssertEqual(TOSampleStops.landing(.margin(1.5), TOSampleVersion(number: 1, seed: 0,
                                                                           start: CarveRunStart(run: "r", seed: 0))),
                       .onItsWay, "a version that has not started")
    }

    func testABrokenStepIsNeverLandedOn() {
        var script = SampleScript.to54
        script.breaks = [6]
        let v = script.version()
        XCTAssertEqual(shape(TOSampleStops.landing(.margin(1.5), v))?.step, 5, "step 6 broke: 150 % lands on 5")
        XCTAssertEqual(shape(TOSampleStops.landing(.weight(22.85), v))?.step, 7)
    }

    func testAVersionFromTheEnginesFrames() throws {
        let live = SampleScript.to54.version(count: 3)
        let start = try XCTUnwrap(live.startShape)
        XCTAssertEqual(start.grams, 49.02, accuracy: 1e-9, "★ live: an about frame's grams / share")
        XCTAssertNil(start.holds, "the start's check comes at the version's end")
        XCTAssertEqual(live.steps.map(\.step), [0], "one step end so far")
        XCTAssertEqual(live.frameCount, 3)
        XCTAssertEqual(live.latestStep, 1)
        XCTAssertFalse(live.ended)
        let whole = SampleScript.to54.version()
        XCTAssertEqual(whole.startShape?.holds, 3.269, "the record's own numbers")
        XCTAssertEqual(whole.steps.count, 8)
        XCTAssertTrue(whole.ended)
        XCTAssertEqual(whole.steps.last?.fails, true)
    }
}

// MARK: - running it

@MainActor
final class TOSampleRunTests: XCTestCase {
    private var root: URL!
    private var projects: URL!
    private let disk = SampleDisk()

    override func setUpWithError() throws {
        let tmp = FileManager.default.temporaryDirectory.appendingPathComponent("TOSampleRunTests-\(UUID().uuidString)")
        root = tmp.appendingPathComponent("sample")
        projects = tmp.appendingPathComponent("projects")
        try FileManager.default.createDirectory(at: projects, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: root.deletingLastPathComponent())
    }

    private func sample() -> TOSampleRun {
        let disk = self.disk
        return TOSampleRun(root: root, reader: { _, s in disk.read(s) })
    }

    private func wait(_ what: String, timeout: TimeInterval = 10, _ cond: () -> Bool) async throws {
        let until = Date().addingTimeInterval(timeout)
        while !cond() {
            if Date() > until { XCTFail("timed out: \(what)"); return }
            try await Task.sleep(nanoseconds: 5_000_000)
        }
    }

    private func shape(_ l: TOSampleLanding) -> TOSampleShape? {
        if case .shape(let s) = l { return s }
        return nil
    }

    private func noFinish() -> CarveSettings { CarveSettings(roundedEdges: .off) }

    /// ★ The sample runs the recipe in its OWN store: no project folder, no project run list.
    func testItRunsTheRecipeInItsOwnStoreOnly() async throws {
        let projectID = UUID()
        let pdir = projects.appendingPathComponent(projectID.uuidString)
        try FileManager.default.createDirectory(at: pdir, withIntermediateDirectories: true)
        try Data("{}".utf8).write(to: pdir.appendingPathComponent("project.json"))
        let before = try FileManager.default.contentsOfDirectory(atPath: pdir.path)
        let s = sample()
        let runner = StubSampleRunner(disk: disk, scripts: [0: .to54])
        s.refresh(TOSampleAsk(settings: noFinish()), runner: runner, materialsPath: "m.json", rulesPath: "r.json")
        XCTAssertEqual(s.phase, .running)
        try await wait("the carve ends") { s.phase == .done }
        XCTAssertEqual(try FileManager.default.contentsOfDirectory(atPath: pdir.path), before, "★ no project is touched")
        XCTAssertNil(CarveRunCenter.shared.run(for: TOSampleRun.sampleID), "★ never on CarveRunCenter's run list")
        XCTAssertTrue(s.store.ownRoot)
        XCTAssertTrue(s.store.runsDir.path.hasPrefix(root.path), "the runs live under the sample's own root")
        let run = try XCTUnwrap(s.run)
        XCTAssertEqual(s.store.runs(), [run])
        let sent = try XCTUnwrap(runner.jobs.first)
        // the recipe's job as the runner gets it: written (CarveJob.data writes 17 digits, 0.098 as 0.098000000000000004)
        // and read back (Foundation reads such a number as an NSDecimalNumber, never equal to the Double it came from)
        let built = try XCTUnwrap(TOSampleRecipe.job(settings: noFinish(), calm: CalmSurface(), run: run))
        var expected = try XCTUnwrap(try JSONSerialization.jsonObject(with: CarveJob.data(built)) as? [String: Any])
        XCTAssertEqual(sent as NSDictionary, expected as NSDictionary, "★ the recipe's job, as built")
        expected = try XCTUnwrap(s.store.job(run: run))
        XCTAssertEqual(sent as NSDictionary, expected as NSDictionary, "its job is kept with the run")
        XCTAssertEqual(s.versions.count, 1)
        XCTAssertEqual(s.versions[0].steps.count, 8)
        XCTAssertTrue(s.versions[0].ended)
        XCTAssertEqual(s.referenceStartGrams, 49.02)
        XCTAssertEqual(try XCTUnwrap(s.percentOfStart(30.43)), 62.08, accuracy: 0.01, "the % on a weight button")
        XCTAssertEqual(shape(s.landing(.margin(1.5), version: 0))?.step, 6)
        XCTAssertEqual(s.plannedSteps, 17)
    }

    /// ★ Refresh cancels the run under way and starts again with his settings now; the replaced run's files go.
    func testRefreshCancelsTheRunUnderWayAndStartsAgain() async throws {
        let s = sample()
        let runner = StubSampleRunner(disk: disk, scripts: [0: .to54])
        runner.holdAfter = 3
        s.refresh(TOSampleAsk(settings: noFinish()), runner: runner, materialsPath: "", rulesPath: "")
        let first = try XCTUnwrap(s.run)
        try await wait("three frames") { s.versions.first?.frameCount == 3 }
        XCTAssertEqual(s.phase, .running)
        runner.holdAfter = nil
        s.refresh(TOSampleAsk(settings: CarveSettings(process: .generativeDesign, roundedEdges: .off)), runner: runner,
                  materialsPath: "", rulesPath: "")
        XCTAssertTrue(runner.cancels[0].isCancelled, "★ the run under way is cancelled")
        let second = try XCTUnwrap(s.run)
        XCTAssertNotEqual(first, second)
        XCTAssertEqual(s.process, .generativeDesign)
        XCTAssertEqual(s.versions.map(\.number), [1, 2, 3], "three versions, as Starts to try asks")
        XCTAssertEqual(s.versions.map(\.seed), [0, 1, 2])
        try await wait("the new carve ends") { s.phase == .done }
        XCTAssertEqual(s.run, second)
        XCTAssertEqual(s.store.runs(), [second], "★ the replaced run's files are gone")
        XCTAssertEqual(runner.jobs.count, 2)
        XCTAssertEqual((runner.jobs[1]["carve"] as? [String: Any])?["start_seeds"] as? [Int], [0, 1, 2])
    }

    /// ★ It carries on behind: his 200 % stop is ready long before the end, and the carve goes on to the 150 % stop.
    func testItCarriesOnPastHisStop() async throws {
        let s = sample()
        let runner = StubSampleRunner(disk: disk, scripts: [0: .to54])
        runner.holdAfter = 10   // through step 4's end (1.90x): the carve has passed 200 %
        s.refresh(TOSampleAsk(settings: noFinish(), margin: 2.0), runner: runner, materialsPath: "", rulesPath: "")
        try await wait("past his stop") { s.versions.first?.frameCount == 10 }
        XCTAssertEqual(shape(s.landing(.margin(2.0), version: 0))?.step, 3, "his stop is ready")
        XCTAssertEqual(s.landing(.margin(1.5), version: 0), .onItsWay, "the 150 % stop is on its way")
        XCTAssertEqual(s.phase, .running, "★ still carving: it never stops at his margin")
        XCTAssertFalse(runner.cancels[0].isCancelled)
        runner.release = true
        try await wait("the end") { s.phase == .done }
        XCTAssertEqual(shape(s.landing(.margin(1.5), version: 0))?.step, 6, "every stop is ready at the path's end")
        XCTAssertEqual(s.marginStops, [1.5, 1.75, 2.0])
    }

    /// Leaving the page cancels; the cancelled carve goes and the last done one shows again. A real run stops it too.
    func testCancelGoesBackToTheLastDoneCarveAndARealRunStopsIt() async throws {
        let s = sample()
        let runner = StubSampleRunner(disk: disk, scripts: [0: .to54])
        s.refresh(TOSampleAsk(settings: noFinish()), runner: runner, materialsPath: "", rulesPath: "")
        try await wait("the first carve") { s.phase == .done }
        let done = try XCTUnwrap(s.run)
        runner.holdAfter = 2
        s.refresh(TOSampleAsk(settings: CarveSettings(memberSize: .fine, roundedEdges: .off)), runner: runner,
                  materialsPath: "", rulesPath: "")
        try await wait("the second carve starts") { s.versions.first?.frameCount == 2 }
        XCTAssertEqual(Set(s.store.runs()).count, 2, "the last done carve is kept while the new one runs")
        TOSampleRun.realRunStarts()
        XCTAssertTrue(runner.cancels[1].isCancelled, "★ a real run always comes first")
        try await wait("back") { s.phase == .done }
        XCTAssertEqual(s.run, done, "★ the last done carve shows again")
        XCTAssertEqual(s.store.runs(), [done], "the cancelled carve's files are gone")
        XCTAssertEqual(s.versions.first?.steps.count, 8)
        XCTAssertTrue(s.isCurrent(TOSampleAsk(settings: noFinish())))
        XCTAssertFalse(s.isCurrent(TOSampleAsk(settings: CarveSettings(memberSize: .fine, roundedEdges: .off))),
                       "Refresh shows the sample is out of date")
        XCTAssertTrue(s.isCurrent(TOSampleAsk(settings: noFinish(), margin: 3.0)), "his margin never needs a new carve")
        XCTAssertFalse(s.isCurrent(TOSampleAsk(settings: CarveSettings())), "a finish asked for needs Refresh")
    }

    /// ★ The last done carve is kept and shown at once when the page comes back (after a relaunch too).
    func testTheLastDoneCarveIsRestored() async throws {
        let s = sample()
        s.refresh(TOSampleAsk(settings: CarveSettings(process: .generativeDesign, starts: 2, roundedEdges: .off),
                              margin: 2.0),
                  runner: StubSampleRunner(disk: disk, scripts: [:]), materialsPath: "", rulesPath: "")
        try await wait("done") { s.phase == .done }
        let again = sample()
        XCTAssertEqual(again.phase, .done)
        XCTAssertEqual(again.run, s.run)
        XCTAssertEqual(again.process, .generativeDesign)
        XCTAssertEqual(again.versions.map(\.seed), [0, 1])
        XCTAssertEqual(again.versions, s.versions)
        XCTAssertEqual(again.userMargin, 2.0)
    }

    /// ★ Generative Design: one version per start, each with its own stops; the % is of the main blob's start.
    func testGenerativeDesignVersionsEachLandOnTheirOwnShape() async throws {
        let s = sample()
        // each start heavier than every step it carves (a step is a share of its own start's weight, under 1)
        let seed1 = SampleScript(steps: [(3.1, 33), (2.6, 31), (2.2, 29), (1.8, 27), (1.6, 26), (1.3, 25)],
                                 startHolds: 1.9, startGrams: 40)
        let seed2 = SampleScript(steps: [(2.6, 32), (2.2, 30), (1.6, 28), (1.45, 27)], startHolds: 2.0, startGrams: 38)
        let runner = StubSampleRunner(disk: disk, scripts: [0: .to54, 1: seed1, 2: seed2])
        s.refresh(TOSampleAsk(settings: CarveSettings(process: .generativeDesign, roundedEdges: .off)), runner: runner,
                  materialsPath: "", rulesPath: "")
        try await wait("all three") { s.phase == .done }
        XCTAssertEqual(s.versions.count, 3)
        XCTAssertEqual(s.versions.map { shape(TOSampleStops.landing(.margin(1.5), $0))?.step }, [6, 4, 2])
        XCTAssertEqual(s.versions.map { shape(TOSampleStops.landing(.margin(2.0), $0))?.step }, [3, 2, 1])
        XCTAssertEqual(shape(s.landing(.margin(1.75), version: 2))?.step, 1, "★ two stops on one step (version 3)")
        XCTAssertEqual(s.referenceStartGrams, 49.02, "★ the main blob's start, for every version")
        XCTAssertEqual(try XCTUnwrap(s.percentOfStart(31)), 63.24, accuracy: 0.01)
        XCTAssertEqual(s.plannedSteps, 26)
    }

    /// ★ The finish runs alongside only when he asked for one: his own stop's shape first, then the others, each kept;
    /// Topology Optimization redoes the step, then finishes the frame the redo matched.
    func testTheFinishWhenOnHisStopFirst() async throws {
        let s = sample()
        let runner = StubSampleRunner(disk: disk, scripts: [0: .to54])
        s.weightStops = []
        s.refresh(TOSampleAsk(settings: CarveSettings(), margin: 2.0), runner: runner, materialsPath: "", rulesPath: "")
        XCTAssertTrue(s.finishOn)
        try await wait("three finished shapes") {
            s.finishes.values.filter { if case .done = $0 { return true }; return false }.count == 3
        }
        let modes = runner.jobs.map { $0["mode"] as? String ?? "" }
        XCTAssertEqual(modes.first, "carve_path")
        XCTAssertEqual(Array(modes.dropFirst()), ["carve_redo", "carve_finish", "carve_redo", "carve_finish",
                                                 "carve_redo", "carve_finish"])
        XCTAssertEqual(runner.sampleMarks, Array(repeating: true, count: 7), "every job is marked the sample's own")
        let redoSteps = runner.jobs.filter { $0["mode"] as? String == "carve_redo" }
            .map { ($0["input"] as? [String: Any])?["step"] as? Int }
        XCTAssertEqual(redoSteps.first, 3, "★ his own stop (200 %: step 3) is finished first")
        XCTAssertEqual(Set(redoSteps.compactMap { $0 }), [3, 4, 6], "then 175 % and 150 %")
        let fin = try XCTUnwrap(runner.jobs.first { $0["mode"] as? String == "carve_finish" })
        XCTAssertEqual(fin["finish"] as? NSDictionary, ["tubes": false, "round_box": "floor"] as NSDictionary)
        let his = try XCTUnwrap(shape(s.landing(.margin(2.0), version: 0)))
        guard case .done(let r) = s.finish(of: his, version: 0) else { return XCTFail("his stop's shape is finished") }
        XCTAssertTrue(FileManager.default.fileExists(atPath: r.fileURL.path), "its finished file is kept")
        XCTAssertEqual(r.margin, 2.2)
        XCTAssertEqual(s.store.runs().count, 7, "the path and three redo + finish pairs, kept")
        // the start is never finished
        let start = try XCTUnwrap(s.versions[0].startShape)
        XCTAssertNil(s.finish(of: start, version: 0))
    }

    func testNoFinishWhenOff() async throws {
        let s = sample()
        let runner = StubSampleRunner(disk: disk, scripts: [0: .to54])
        s.refresh(TOSampleAsk(settings: noFinish()), runner: runner, materialsPath: "", rulesPath: "")
        XCTAssertFalse(s.finishOn)
        try await wait("done") { s.phase == .done }
        try await Task.sleep(nanoseconds: 50_000_000)
        XCTAssertEqual(runner.jobs.count, 1, "★ the path alone: no finish asked for")
        XCTAssertTrue(s.finishes.isEmpty)
    }

    /// Generative Design is final as it goes: its stop's shape is finished directly, no redo.
    func testGenerativeDesignFinishesTheStepItself() async throws {
        let s = sample()
        s.weightStops = []
        let runner = StubSampleRunner(disk: disk, scripts: [:])
        s.refresh(TOSampleAsk(settings: CarveSettings(process: .generativeDesign, starts: 1)), runner: runner,
                  materialsPath: "", rulesPath: "")
        try await wait("finished") {
            s.finishes.values.filter { if case .done = $0 { return true }; return false }.count == 3
        }
        let modes = runner.jobs.dropFirst().map { $0["mode"] as? String ?? "" }
        XCTAssertEqual(Set(modes), ["carve_finish"], "★ no redo")
        let input = try XCTUnwrap(runner.jobs[1]["input"] as? [String: Any])
        XCTAssertEqual(input["run"] as? String, s.run)
        XCTAssertEqual(input["step"] as? Int, 6, "his 150 % stop's step, first")
        XCTAssertEqual(input["round"] as? String, "end")
    }
}
