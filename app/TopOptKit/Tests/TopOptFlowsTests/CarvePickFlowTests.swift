// CarvePickFlowTests.swift — ★ Stage 7 step 21: the pick's jobs (B2 keys), its plan in every exact mode, the automatic pick
// on checked numbers, a finished result read from its record, and the whole flow (redo, finish, Mirror, the automatic
// flow) through a stand-in runner that writes what the engine writes.
import XCTest
@testable import TopOptFlows
import TopOptKit

// MARK: - a stand-in runner: each job's files, as the engine writes them

final class StubPickRunner: CarveRunning, @unchecked Sendable {
    var jobs: [[String: Any]] = []
    var redoPasses = true
    var finishPasses: [Bool] = []
    /// A technical stop (no worker, a file that did not come back) or his Close, instead of the job's files.
    var throwing: Error?
    var ending: CarveRunState?
    /// ★ His 12-12: each finish's strength-check code in turn (nil: the check read the shape); a finish with a code writes
    /// its record only (no file), and ends "failed" when `codeFails`.
    var checkCodes: [String?] = []
    var codeFails = false

    func run(_ job: CarveRunJob, store: CarveFrameStore, resume: Bool, callbacks: CarveRunCallbacks,
             cancel: CarveCancel) async throws -> CarveRunEnd {
        let j = try XCTUnwrap(try JSONSerialization.jsonObject(with: job.jobJSON) as? [String: Any])
        jobs.append(j)
        if let e = throwing { throw e }
        if let state = ending { return CarveRunEnd(state: state) }
        let seed = job.seeds.first ?? 0
        let sd = store.startDir(CarveRunStart(run: job.run, seed: seed))
        try FileManager.default.createDirectory(at: sd, withIntermediateDirectories: true)
        func write(_ obj: [String: Any], _ url: URL) throws {
            try JSONSerialization.data(withJSONObject: obj).write(to: url)
        }
        switch j["mode"] as? String {
        case "carve_redo":
            try write(["mode": "carve_redo", "state": "done", "input": j["input"] ?? [:]], store.runJSONURL(run: job.run))
            try write(["mode": "carve_redo",
                       "redo": ["matched": ["step": 0, "round": 40, "end": true], "passes": redoPasses,
                                "reason": redoPasses ? "" : "the redone step holds 1.31x, under 1.50x"]],
                      store.carveJSONURL(CarveRunStart(run: job.run, seed: seed)))
        case "carve_finish":
            if let code = checkCodes.isEmpty ? nil : checkCodes.removeFirst() {
                try write(["mode": "carve_finish", "passes": false, "check_code": code, "reason": "engine words for \(code)"],
                          store.carveJSONURL(CarveRunStart(run: job.run, seed: seed)))
                return CarveRunEnd(state: codeFails ? .failed : .done)
            }
            let fin = j["finish"] as? [String: Any] ?? [:]
            let pass = finishPasses.isEmpty ? true : finishPasses.removeFirst()
            var f: [String: Any] = ["tubes": fin["tubes"] ?? false, "round_box": fin["round_box"] ?? "floor",
                                    "mirror_match": ["x": 0.4, "y": 1.0, "z": 0.2]]
            if let m = fin["mirror"] { f["mirror"] = m }
            try write(["mode": "carve_finish", "passes": pass,
                       "reason": pass ? "" : "kept part 2 is loose in the file",
                       "check": ["margin": pass ? 2.41 : 1.62, "printed_grams": 88.4],
                       "parts": [["part": 1, "present": true, "joined": true],
                                 ["part": 2, "present": true, "joined": pass]],
                       "finish": f],
                      store.carveJSONURL(CarveRunStart(run: job.run, seed: seed)))
            try CarvePickFlowTests.tetraSTL().write(to: store.finishedURL(CarveRunStart(run: job.run, seed: seed)))
        default:
            XCTFail("unexpected job mode")
        }
        return CarveRunEnd(state: .done)
    }
}

/// The path through the stand-in engine; a pick's redo and finish through the stub (#362's round 5 wiring test).
final class PathThenStubRunner: CarveRunning, @unchecked Sendable {
    let path = BridgeCarveRunner(bridge: StandInCarveBridge(total: 6))
    let stub = StubPickRunner()
    func run(_ job: CarveRunJob, store: CarveFrameStore, resume: Bool, callbacks: CarveRunCallbacks,
             cancel: CarveCancel) async throws -> CarveRunEnd {
        let j = (try? JSONSerialization.jsonObject(with: job.jobJSON)) as? [String: Any] ?? [:]
        switch j["mode"] as? String {
        case "carve_redo", "carve_finish":
            return try await stub.run(job, store: store, resume: resume, callbacks: callbacks, cancel: cancel)
        default:
            return try await path.run(job, store: store, resume: resume, callbacks: callbacks, cancel: cancel)
        }
    }
}

@MainActor
final class CarvePickFlowTests: XCTestCase {
    private var root: URL!
    private var projects: ProjectStore!
    private let id = UUID()
    private var sendToken: UUID?

    /// Send to Lattice's hook, as a workspace sets it (cleared after the test by its token).
    private func hook(_ send: @escaping (CarveRun, CarveFinishedResult) -> Bool) {
        sendToken = CarveRunCenter.shared.setSendToLattice(send)
    }

    override func setUpWithError() throws {
        AppPopups.shared.current = nil
        root = FileManager.default.temporaryDirectory.appendingPathComponent("CarvePickFlowTests-\(UUID().uuidString)")
        projects = ProjectStore(rootDir: root)
        let dir = root.appendingPathComponent(id.uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        try Data("{}".utf8).write(to: dir.appendingPathComponent("project.json"))
    }

    override func tearDownWithError() throws {
        AppPopups.shared.current = nil   // a pop-up left up would cover the next test's screen (and catch its clicks)
        if let t = sendToken { CarveRunCenter.shared.clearSendToLattice(t) }
        try? FileManager.default.removeItem(at: root)
    }

    // MARK: fixtures

    /// A binary STL: a closed tetrahedron (4 corners, 4 triangles), each corner written with the same bits every time.
    nonisolated static func tetraSTL() -> Data {
        let p: [[Float]] = [[0, 0, 0], [10, 0, 0], [0, 10, 0], [0, 0, 10]]
        let t = [[0, 2, 1], [0, 1, 3], [0, 3, 2], [1, 2, 3]]
        var d = Data(count: 80)
        var n = UInt32(t.count)
        d.append(Data(bytes: &n, count: 4))
        for tri in t {
            var floats: [Float] = [0, 0, 0] + tri.flatMap { p[$0] }
            d.append(Data(bytes: &floats, count: 48))
            d.append(Data(count: 2))
        }
        return d
    }

    private func toPath(_ fallback: Int? = nil) -> [String: Any] {
        var carve: [String: Any] = ["run": "run-path", "role": "preview", "process": "topology_optimization",
                                    "exact": "pick", "check_frames": "step_ends", "soft_floor": true,
                                    "settle": ["cubes": 0.02, "rounds": 10, "cap": 300]]
        if let f = fallback { carve["resolution_fallback"] = f }
        return ["mode": "carve_path", "resolution": fallback.map { Int(Double($0) / 1.42) } ?? 64, "material": "PLA",
                "loads": ["safety_margin": 1.5], "carve": carve]
    }

    private func gdPath() -> [String: Any] {
        ["mode": "carve_path", "resolution": 64, "material": "PLA", "loads": ["safety_margin": 1.5],
         "carve": ["run": "run-gd", "role": "final", "process": "generative_design", "check_frames": "step_ends",
                   "starts": 3, "start_seeds": [0, 1, 2]]]
    }

    private func template(_ job: [String: Any], process: DesignProcess = .topologyOptimization) throws -> CarveRunJob {
        CarveRunJob(projectID: id, run: job["carve"].flatMap { ($0 as? [String: Any])?["run"] as? String } ?? "run-path",
                    jobJSON: try CarveJob.data(job), modelPath: "/tmp/model.stl", projectName: "Bracket",
                    process: process, exact: .pickedStepOnly, seeds: [0], resolution: 64)
    }

    private func frame(_ i: Int, step: Int, round: Int, end: Bool = false, grams: Double? = 100, checked: Bool = true,
                       margin: Double? = 3.0, flags: CarveFrameFlags = []) -> CarveTimelineFrame {
        CarveTimelineFrame(index: i, step: step, round: round, isStepEnd: end, share: 1 - 0.1 * Double(step), grams: grams,
                           gramsChecked: checked, margin: margin, marginChecked: checked,
                           flags: end ? flags.union(.stepEnd) : flags)
    }

    private func track(_ run: String, seed: Int = 0, _ frames: [CarveTimelineFrame]) -> CarveTimelineTrack {
        CarveTimelineTrack(start: CarveRunStart(run: run, seed: seed), frames: frames, steps: 10, passMark: 1.5, ended: false)
    }

    // MARK: the jobs (B2)

    func testARedoIsThePathsJobWithItsInputOnTheChosenGrid() throws {
        let pick = CarveFrameRef(run: "run-path", start: 0, step: 3, round: nil)
        let j = try CarveFinishJobs.redo(path: toPath(96), pick: pick, run: "run-redo1")
        XCTAssertEqual(j["mode"] as? String, "carve_redo")
        XCTAssertEqual(j["resolution"] as? Int, 96, "the chosen Quality's grid (the preview's fallback)")
        XCTAssertEqual(j["material"] as? String, "PLA")
        let carve = try XCTUnwrap(j["carve"] as? [String: Any])
        XCTAssertEqual(Set(carve.keys), ["run", "soft_floor", "settle"], "only the keys a redo takes")
        XCTAssertEqual(carve["run"] as? String, "run-redo1")
        let input = try XCTUnwrap(j["input"] as? [String: Any])
        XCTAssertEqual(input["run"] as? String, "run-path")
        XCTAssertEqual(input["step"] as? Int, 3)
        XCTAssertEqual(input["round"] as? String, "end")
        XCTAssertNil(j["finish"])
        let mid = try CarveFinishJobs.redo(path: toPath(), pick: CarveFrameRef(run: "run-path", start: 0, step: 3, round: 25),
                                           run: "run-redo2")
        XCTAssertEqual((mid["input"] as? [String: Any])?["round"] as? Int, 25)
        XCTAssertEqual(mid["resolution"] as? Int, 64, "no fallback: the path's own grid")
        XCTAssertThrowsError(try CarveFinishJobs.redo(path: gdPath(), pick: pick, run: "run-x"), "Generative Design is never redone")
        XCTAssertThrowsError(try CarveFinishJobs.redo(path: toPath(), pick: pick, run: "bad name"))
        var notPath = toPath()
        notPath["mode"] = "carve_redo"
        XCTAssertThrowsError(try CarveFinishJobs.redo(path: notPath, pick: pick, run: "run-x"))
    }

    func testAFinishNamesItsFrameAndTheFinishSection() throws {
        let f = CarveFrameRef(run: "run-redo1", start: 0, step: 0, round: nil)
        let j = try CarveFinishJobs.finish(path: toPath(), frame: f, run: "run-fin1",
                                           choice: CarveFinishChoice(tubes: true, roundBox: "walls"))
        XCTAssertEqual(j["mode"] as? String, "carve_finish")
        XCTAssertEqual(j["carve"] as? [String: String], ["run": "run-fin1"])
        XCTAssertEqual((j["input"] as? [String: Any])?["run"] as? String, "run-redo1")
        let fin = try XCTUnwrap(j["finish"] as? [String: Any])
        XCTAssertEqual(fin["tubes"] as? Bool, true)
        XCTAssertEqual(fin["round_box"] as? String, "walls")
        XCTAssertNil(fin["mirror"])
        let m = try CarveFinishJobs.finish(path: toPath(), frame: f, run: "run-fin2", choice: CarveFinishChoice(),
                                           mirror: CarveMirrorChoice(plane: "y", keep: "high"))
        XCTAssertEqual((m["finish"] as? [String: Any])?["mirror"] as? [String: String], ["plane": "y", "keep": "high"])
        // the same settings always send the same bytes
        XCTAssertEqual(try CarveJob.data(j), try CarveJob.data(try CarveFinishJobs.finish(
            path: toPath(), frame: f, run: "run-fin1", choice: CarveFinishChoice(tubes: true, roundBox: "walls"))))
    }

    func testTheRedosMatchAndItsPass() throws {
        let rec: [String: Any] = ["redo": ["matched": ["step": 0, "round": 40, "end": false], "passes": false,
                                           "reason": "under the margin"]]
        let m = try XCTUnwrap(CarveFinishJobs.matched(redoRecord: rec, redoRun: "run-r", start: 2))
        XCTAssertEqual(m.frame, CarveFrameRef(run: "run-r", start: 2, step: 0, round: 40))
        XCTAssertFalse(m.passes)
        XCTAssertEqual(m.reason, "under the margin")
        let end = try XCTUnwrap(CarveFinishJobs.matched(redoRecord: ["redo": ["matched": ["step": 0, "round": 80, "end": true],
                                                                              "passes": true]], redoRun: "run-r", start: 0))
        XCTAssertNil(end.frame.round, "the step's end is named \"end\"")
        XCTAssertNil(CarveFinishJobs.matched(redoRecord: [:], redoRun: "run-r", start: 0))
    }

    func testTheSuggestedMirrorPlane() {
        XCTAssertEqual(CarveMirrorChoice.suggested(["x": 0.4, "y": 1.0, "z": 0.2]), "y")
        XCTAssertEqual(CarveMirrorChoice.suggested(["x": 1.0, "y": 1.0, "z": 1.0]), "x", "a tie: X first")
        XCTAssertNil(CarveMirrorChoice.suggested([:]))
        XCTAssertEqual(CarveMirrorChoice.pair("z").map(\.keep), ["low", "high"])
    }

    // MARK: the plan in each mode

    func testThePlanInEveryMode() {
        let preview = track("run-path", [frame(0, step: 0, round: 10), frame(1, step: 0, round: 20, end: true),
                                         frame(2, step: 1, round: 30, end: true)])
        let careful = track("run-final", [frame(0, step: 0, round: 15, end: true)])
        let gd = CarveTimelineBarModel(process: .generativeDesign, exact: .wholePathAlongside, path: preview)
        XCTAssertEqual(CarvePickPlan.of(gd, selected: 0, showFinal: false),
                       .finish(CarveFrameRef(run: "run-path", start: 0, step: 0, round: 10)))
        let along = CarveTimelineBarModel(process: .topologyOptimization, exact: .wholePathAlongside, path: preview,
                                          carefulPath: careful)
        XCTAssertEqual(CarvePickPlan.of(along, selected: 1, showFinal: false),
                       .finish(CarveFrameRef(run: "run-final", start: 0, step: 0, round: nil)))
        XCTAssertEqual(CarvePickPlan.of(along, selected: 2, showFinal: false), .waitForFinal,
                       "never finished from the preview")
        let redone = track("run-redo", [frame(0, step: 0, round: 40, end: true)])
        let pick = CarveTimelineBarModel(process: .topologyOptimization, exact: .pickedStepOnly, path: preview,
                                         redoneSteps: [1: redone])
        XCTAssertEqual(CarvePickPlan.of(pick, selected: 1, showFinal: false),
                       .redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 0, round: nil)))
        XCTAssertEqual(CarvePickPlan.of(pick, selected: 2, showFinal: true),
                       .finishRedo(run: "run-redo", start: 0),
                       "a step already redone, shown as Final: its redo's matched frame, once its record passes")
        XCTAssertNil(CarvePickPlan.of(pick, selected: 99, showFinal: false))
    }

    // MARK: the automatic pick

    func testTheAutomaticPickReadsCheckedNumbersOnly() {
        let a = track("run-gd", seed: 0, [frame(0, step: 0, round: 10, end: true, grams: 120),
                                          frame(1, step: 1, round: 20, grams: 70, checked: false),   // "about": never
                                          frame(2, step: 2, round: 30, end: true, grams: 90, margin: 1.2)])  // under the mark
        let b = track("run-gd2", seed: 3, [frame(0, step: 0, round: 10, end: true, grams: 95),
                                           frame(1, step: 1, round: 20, end: true, grams: 80,
                                                 flags: [.breaks])])   // a broken step is never offered
        let order = CarveAutoPick.passing([a, b]).map { "\($0.track.start.run)/\($0.frame.index)" }
        XCTAssertEqual(order, ["run-gd2/0", "run-gd/0"], "lightest first, across every start")
        XCTAssertTrue(CarveAutoPick.passing([track("x", [frame(0, step: 0, round: 1, checked: false)])]).isEmpty)
        XCTAssertEqual(CarveAutoPick.nextSeed([0, 1, 2]), 3)
        XCTAssertEqual(CarveAutoPick.nextSeed([]), 1)
    }

    func testTryAnotherStartIsThePathWithOneNewSeed() throws {
        let j = try CarveAutoPick.anotherStart(path: gdPath(), run: "run-gd4", seed: 3)
        let carve = try XCTUnwrap(j["carve"] as? [String: Any])
        XCTAssertEqual(carve["run"] as? String, "run-gd4")
        XCTAssertEqual(carve["starts"] as? Int, 1)
        XCTAssertEqual(carve["start_seeds"] as? [Int], [3])
        XCTAssertEqual(carve["process"] as? String, "generative_design")
        XCTAssertThrowsError(try CarveAutoPick.anotherStart(path: toPath(), run: "run-x", seed: 1))
    }

    // MARK: a finished result, and the finished file

    func testTheFinishedFileReadsWelded() throws {
        let url = root.appendingPathComponent("t.stl")
        try Self.tetraSTL().write(to: url)
        let m = try XCTUnwrap(CarveFinishedMesh.read(url))
        XCTAssertEqual(m.vertices.count, 12, "4 corners, welded")
        XCTAssertEqual(m.indices.count, 12)
        try Data("solid x\n facet normal 0 0 1\n outer loop\n vertex 0 0 0\n vertex 1 0 0\n vertex 0 1 0\n endloop\n endfacet\nendsolid\n"
            .utf8).write(to: url)
        XCTAssertEqual(CarveFinishedMesh.read(url)?.indices.count, 3)
    }

    func testAResultHoldsOnlyWithEveryKeptPartIn() throws {
        let s = CarveRunStart(run: "run-fin", seed: 0)
        let store = CarveFrameStore(projectID: id, store: projects)
        try FileManager.default.createDirectory(at: store.startDir(s), withIntermediateDirectories: true)
        try Self.tetraSTL().write(to: store.finishedURL(s))
        try JSONSerialization.data(withJSONObject: [
            "mode": "carve_finish", "passes": true, "check": ["margin": 2.0, "printed_grams": 50.0],
            "parts": [["present": true, "joined": true], ["present": true, "joined": false]]] as [String: Any])
            .write(to: store.carveJSONURL(s))
        let r = try XCTUnwrap(CarveFinishedResult.read(store, s))
        XCTAssertEqual(r.lostParts, 1)
        XCTAssertEqual(r.partCount, 2)
        XCTAssertFalse(r.holds, "a loose kept part is never offered, whatever the record's passes says")
    }

    func testTheFinishSectionComesFromTheVersion() {
        var s = CarveSettings()
        s.roundTubes = true
        s.roundedEdges = .off
        XCTAssertEqual(CarveFinishChoice(s), CarveFinishChoice(tubes: true, roundBox: "off"))
        XCTAssertEqual(CarveFinishChoice(CarveSettings()), CarveFinishChoice(tubes: false, roundBox: "floor"))
    }

    // MARK: the flow

    func testPickedStepOnlyRedoesThenFinishesTheMatchedFrame() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        let flow = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        flow.runNames = ["run-redo1", "run-fin1"]
        let ok = await flow.run(.redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 3, round: nil)))
        XCTAssertTrue(ok)
        XCTAssertEqual(flow.phase, .done)
        XCTAssertEqual(runner.jobs.map { $0["mode"] as? String }, ["carve_redo", "carve_finish"])
        let input = try XCTUnwrap(runner.jobs[1]["input"] as? [String: Any])
        XCTAssertEqual(input["run"] as? String, "run-redo1", "the finish takes the redo's matched frame")
        XCTAssertEqual(input["round"] as? String, "end")
        let r = try XCTUnwrap(flow.result)
        XCTAssertTrue(r.passes)
        XCTAssertEqual(r.margin, 2.41)
        XCTAssertEqual(r.grams, 88.4)
        XCTAssertEqual(r.mirrorMatch["y"], 1.0)
        XCTAssertNotNil(store.job(run: "run-redo1"), "each run keeps its job")
        XCTAssertEqual(store.job(run: "run-fin1")?["mode"] as? String, "carve_finish")
        XCTAssertEqual(flow.finished, CarveFrameRef(run: "run-redo1", start: 0, step: 0, round: nil))
    }

    func testARedoThatFailsIsNeverFinished() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        runner.redoPasses = false
        let flow = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        flow.runNames = ["run-redo1"]
        let ok = await flow.run(.redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 3, round: nil)))
        XCTAssertFalse(ok)
        XCTAssertEqual(flow.phase, .failed("the redone step holds 1.31x, under 1.50x"))
        XCTAssertEqual(runner.jobs.count, 1, "no finish")
        XCTAssertNil(flow.result)
        // ★ #362's review N4 + his 12-12 decision (A): only his four reasons are shown; raw engine text goes to the log
        XCTAssertEqual(CarvePickWords.failedText("the redone step holds 1.31x, under 1.50x"), "Try the step before it.")
        XCTAssertEqual(CarvePickWords.failedText("it holds 1.734512x, under the pass mark 2.000000x"), "Try the step before it.")
        XCTAssertEqual(CarvePickWords.failedText(""), "Try the step before it.")
        XCTAssertEqual(CarvePickWords.failedText("Holds 1.7x; it needs 2.0x"), "Holds 1.7x; it needs 2.0x. Try the step before it.")
        XCTAssertEqual(CarvePickWords.failedText(CarvePickWords.losesAPart), "Loses a part. Try the step before it.")
        // ★ #362 12-12: the engine joins two or more reasons as sentences; each approved one shows, anything else is left out
        XCTAssertEqual(CarvePickWords.failedText("Holds 1.7x; it needs 2.0x. Loses a part"),
                       "Holds 1.7x; it needs 2.0x. Loses a part. Try the step before it.")
        XCTAssertEqual(CarvePickWords.failedText("Holds 1.7x; it needs 2.0x. Loses a part. Print file has open edges."),
                       "Holds 1.7x; it needs 2.0x. Loses a part. Print file has open edges. Try the step before it.")
        XCTAssertEqual(CarvePickWords.failedText("Loses a part. the check read no material (the file was refused)"),
                       "Loses a part. Try the step before it.", "an unapproved sentence is left out")
        XCTAssertEqual(CarvePickWords.failedText("the solver stopped. carve: cannot write /x/y"), "Try the step before it.")
        // ★ #362 12-12: a lost part adds "Loses a part" only when it is missing, so a strength reason still shows
        XCTAssertEqual(CarvePickWords.reason("Holds 1.7x; it needs 2.0x", lostParts: 1), "Holds 1.7x; it needs 2.0x. Loses a part")
        XCTAssertEqual(CarvePickWords.reason("Holds 1.7x; it needs 2.0x. Loses a part", lostParts: 2),
                       "Holds 1.7x; it needs 2.0x. Loses a part", "already there: not twice")
        XCTAssertEqual(CarvePickWords.reason("Loses a part", lostParts: 1), "Loses a part")
        XCTAssertEqual(CarvePickWords.reason("", lostParts: 1), "Loses a part")
        XCTAssertEqual(CarvePickWords.reason("Holds 1.7x; it needs 2.0x", lostParts: 0), "Holds 1.7x; it needs 2.0x")
        XCTAssertEqual(CarvePickWords.failedText(CarvePickWords.reason("Holds 1.7x; it needs 2.0x", lostParts: 1)),
                       "Holds 1.7x; it needs 2.0x. Loses a part. Try the step before it.")
        XCTAssertEqual(CarvePickWords.failedText("Its strength check stopped early"), "Try the step before it.",
                       "★ his 12-12: gone from the approved reasons (the check's own code says what happened)")
        XCTAssertEqual(CarvePickWords.failedText("Print file has open edges"), "Print file has open edges. Try the step before it.")
        XCTAssertEqual(CarvePickWords.failedText("Holds 1.7x; it needs 2.0x /tmp/x"), "Try the step before it.", "never more")
        XCTAssertNotNil(store.job(run: "run-redo1"), "★ N10: a completed redo stays, even when its step does not pass")
    }

    // MARK: ★ his 12-12: the finish's strength check stopped (check_code)

    private func finishOnce(_ codes: [String?], fails: Bool = false) async throws -> (CarvePickFlow, StubPickRunner, CarveFrameStore, Bool) {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        runner.checkCodes = codes
        runner.codeFails = fails
        let flow = CarvePickFlow(template: try template(gdPath(), process: .generativeDesign), store: store, runner: runner,
                                 choice: CarveFinishChoice())
        flow.runNames = ["run-fin1", "run-fin2", "run-fin3"]
        let ok = await flow.run(.finish(CarveFrameRef(run: "run-gd", start: 1, step: 4, round: nil)))
        return (flow, runner, store, ok)
    }

    func testNoSpaceSaysFreeSpaceAndAnEngineFaultSaysUnknownNeverRetried() async throws {
        for (code, title, log) in [("free_space", "Free space, then run again", false),
                                   ("engine_fault", FailureNotice.of(code: "unknown")?.title ?? "?", true)] {
            for fails in [false, true] {   // read the same however the run itself ended
                let (flow, runner, store, ok) = try await finishOnce([code], fails: fails)
                XCTAssertFalse(ok)
                guard case let .stopped(n) = flow.phase else { XCTFail("\(code): a stop, never a verdict: \(flow.phase)"); continue }
                XCTAssertEqual(n.title, title, code)
                XCTAssertEqual(n.detail.contains("engine words for engine_fault"), log, "\(code): the engine's words in the log only")
                XCTAssertEqual(runner.jobs.count, 1, "\(code): never tried again")
                XCTAssertNil(store.job(run: "run-fin1"), "\(code): the stopped finish leaves no run (N10)")
                XCTAssertNil(flow.result)
            }
        }
        XCTAssertFalse(FailureNotice.of(code: "unknown")?.title.isEmpty ?? true, "premise: release 29's unknown pop-up")
    }

    func testOutOfMemoryIsTriedOnceMoreByItselfThenSaysSo() async throws {
        let (flow, runner, store, ok) = try await finishOnce(["out_of_memory", nil])
        XCTAssertTrue(ok, "★ the second try passed: the shape is finished, nothing said")
        XCTAssertEqual(flow.phase, .done)
        XCTAssertEqual(runner.jobs.map { $0["mode"] as? String }, ["carve_finish", "carve_finish"])
        XCTAssertNil(store.job(run: "run-fin1"), "the out-of-memory try leaves no run")
        XCTAssertNotNil(store.job(run: "run-fin2"))
        let (again, r2, _, ok2) = try await finishOnce(["out_of_memory", "out_of_memory", nil])
        XCTAssertFalse(ok2)
        XCTAssertEqual(r2.jobs.count, 2, "★ once more only, never a third")
        guard case let .stopped(n) = again.phase else { return XCTFail("a stop: \(again.phase)") }
        XCTAssertEqual(n.title, FailureNotice.of(code: "out_of_memory")?.title, "★ release 29's out-of-memory pop-up")
    }

    func testAShapeTheCheckCannotReadIsNotAVerdictAndFirstStepSaysUnknownWithBothReasons() async throws {
        let (flow, _, _, ok) = try await finishOnce(["check_shape_unusable"])
        XCTAssertFalse(ok)
        XCTAssertEqual(flow.phase, .unchecked, "never \"does not pass\": the next heavier step is finished instead")
        flow.noHeavierStep(from: 0)
        guard case let .stopped(n) = flow.phase else { return XCTFail("a stop: \(flow.phase)") }
        XCTAssertEqual(n.title, FailureNotice.of(code: "unknown")?.title, "★ #362 12-12: release 29's unknown pop-up")
        XCTAssertTrue(n.detail.contains("engine words for check_shape_unusable"), n.detail)
        XCTAssertTrue(n.detail.contains("no heavier step"), n.detail)
        XCTAssertEqual(CarvePickWords.heavierInstead, "The shape you picked couldn\u{2019}t be strength-checked, so the next "
                       + "heavier shape on the timeline was finished instead.", "★ his words, word for word")
    }

    /// ★ #362's round 12 (B10): the startPick loop. A picked shape the check cannot read, while he has scrubbed the bar to the
    /// path's start (after "Run in the Background"): the step before the PICKED one is finished, never one from where the bar
    /// is now; his scrubbing is never moved; his sentence is a note on the info card.
    func testAnUnreadableCheckFinishesTheStepBeforeThePickedOneWhereverTheBarHasMoved() throws {
        let vid = try Step18Fixtures.version(projects)
        let store = CarveFrameStore(projectID: vid, store: projects)
        CarveRunCenter.shared.reset()
        defer { CarveRunCenter.shared.reset() }
        var path = gdPath()
        path["carve"] = (path["carve"] as? [String: Any] ?? [:])
            .merging(["run": "run-standin", "starts": 1, "start_seeds": [0]] as [String: Any]) { $1 }
        let job = CarveRunJob(projectID: vid, run: "run-standin", jobJSON: try CarveJob.data(path),
                              modelPath: Step18Fixtures.cubeSTL.path, projectName: "Cube", process: .generativeDesign,
                              exact: .wholePathAlongside, seeds: [0], resolution: 64)
        let runner = PathThenStubRunner()
        runner.stub.checkCodes = ["check_shape_unusable", nil]
        let run = CarveRunCenter.shared.start(job, versionLabel: "v1", exact: .wholePathAlongside, runner: runner, store: store)
        Step18Fixtures.waitUntil(10) { run.phase != .running }
        XCTAssertEqual(run.phase, .done, "premise: the run is done")
        let bar = try XCTUnwrap(run.bar, "premise: the bar")
        let picked = try XCTUnwrap(bar.path.frames.last { $0.isStepEnd && $0.step >= 2 }, "premise: a step end past step 1")
        let scrubbed = try XCTUnwrap(bar.path.frames.first, "premise: the path's start")
        run.selected = picked.index
        AppPopups.shared.current = nil
        run.startPick(bar.path, picked)
        run.selected = scrubbed.index   // he scrubs to the start while it finishes (before the check comes back)
        Step18Fixtures.waitUntil(10) { run.pick?.phase == .done }
        XCTAssertEqual(run.pick?.phase, .done, "★ the heavier shape is finished")
        let inputs = runner.stub.jobs.filter { $0["mode"] as? String == "carve_finish" }.compactMap { $0["input"] as? [String: Any] }
        XCTAssertEqual(inputs.map { ($0["step"] as? NSNumber)?.intValue ?? -1 }, [picked.step, picked.step - 1],
                       "★ the step before the PICKED one, never one before where the bar is now")
        XCTAssertEqual(inputs.last?["run"] as? String, "run-standin", "on the picked path")
        XCTAssertEqual(inputs.last?["round"] as? String, "end", "the end of the step before")
        XCTAssertEqual(run.selected, scrubbed.index, "★ his scrubbing is never moved")
        XCTAssertEqual(AppPopups.shared.current?.text, CarvePickWords.heavierInstead, "★ his words, word for word")
        XCTAssertEqual(AppPopups.shared.current?.title, "", "★ his 12-13: the card's text at its own size, no title")
        XCTAssertEqual(AppPopups.shared.current?.info, true, "★ his 12-12 rule: a note, on the info card")
        AppPopups.shared.current = nil
    }

    func testTheNextHeavierStepIsTheEndOfTheStepBefore() {
        let preview = track("run-path", [frame(0, step: 0, round: 10), frame(1, step: 0, round: 20, end: true),
                                         frame(2, step: 1, round: 30), frame(3, step: 1, round: 40, end: true),
                                         frame(4, step: 2, round: 50, end: true)])
        let gd = CarveTimelineBarModel(process: .generativeDesign, exact: .wholePathAlongside, path: preview)
        XCTAssertEqual(CarveRun.heavierStep(gd, from: 4, finalEnded: false)?.frame.index, 3)
        XCTAssertEqual(CarveRun.heavierStep(gd, from: 2, finalEnded: false)?.frame.index, 1, "a frame inside a step: the step before's end")
        XCTAssertEqual(CarveRun.heavierStep(gd, from: 3, finalEnded: false)?.plan,
                       .finish(CarveFrameRef(run: "run-path", start: 0, step: 0, round: nil)))
        XCTAssertNil(CarveRun.heavierStep(gd, from: 1, finalEnded: false), "the first step: none heavier")
        XCTAssertNil(CarveRun.heavierStep(gd, from: 0, finalEnded: false))
        let pick = CarveTimelineBarModel(process: .topologyOptimization, exact: .pickedStepOnly, path: preview)
        XCTAssertEqual(CarveRun.heavierStep(pick, from: 4, finalEnded: false)?.plan,
                       .redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 1, round: nil)),
                       "On demand: the heavier step is made Final first")
    }

    func testAStepRedoneForTheSameFrameIsNotRedoneAgain() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        let pick = CarveFrameRef(run: "run-path", start: 0, step: 3, round: nil)
        let first = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        first.runNames = ["run-redo1", "run-fin1"]
        _ = await first.run(.redoThenFinish(pick: pick))
        let again = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        again.runNames = ["run-fin2"]
        let ok = await again.run(.redoThenFinish(pick: pick))
        XCTAssertTrue(ok)
        XCTAssertEqual(runner.jobs.map { $0["mode"] as? String }, ["carve_redo", "carve_finish", "carve_finish"])
        XCTAssertEqual(CarvePickFlow.redoneSteps(store: store, of: CarveRunStart(run: "run-path", seed: 0)).keys.sorted(), [],
                       "the bar's redone steps need the redo's frames (the engine), none in this stand-in")
    }

    func testAFinishThatLosesAPartSaysSo() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        runner.finishPasses = [false]
        let flow = CarvePickFlow(template: try template(gdPath(), process: .generativeDesign), store: store, runner: runner,
                                 choice: CarveFinishChoice())
        flow.runNames = ["run-fin1"]
        let ok = await flow.run(.finish(CarveFrameRef(run: "run-gd", start: 1, step: 4, round: nil)))
        XCTAssertFalse(ok)
        // ★ #362 12-12: the engine's reason is kept and "Loses a part" added; the pop-up shows only the approved reason
        guard case let .failed(why) = flow.phase else { return XCTFail("a verdict: \(flow.phase)") }
        XCTAssertTrue(why.hasSuffix(". " + CarvePickWords.losesAPart), why)
        XCTAssertEqual(CarvePickWords.failedText(why), "Loses a part. Try the step before it.")
        XCTAssertEqual(flow.result?.lostParts, 1)
        XCTAssertEqual(runner.jobs.map { $0["mode"] as? String }, ["carve_finish"], "Generative Design: finished, never redone")
        XCTAssertNil(store.job(run: "run-fin1"), "★ #362's review N10: a finish that does not pass leaves no run folder")
    }

    func testAStepShownAsFinalIsFinishedOnlyWhenItsRedoPasses() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        runner.redoPasses = false
        let first = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        first.runNames = ["run-redo1"]
        _ = await first.run(.redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 3, round: nil)))
        let shown = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        shown.runNames = ["run-fin1"]
        let ok = await shown.run(.finishRedo(run: "run-redo1", start: 0))
        XCTAssertFalse(ok)
        XCTAssertEqual(shown.phase, .failed("the redone step holds 1.31x, under 1.50x"))
        XCTAssertEqual(runner.jobs.count, 1, "the failing redo is never finished")
        // a redo that passes: its matched frame is the one finished
        let good = StubPickRunner()
        let store2 = CarveFrameStore(projectID: id, store: projects)
        let redo = CarvePickFlow(template: try template(toPath()), store: store2, runner: good, choice: CarveFinishChoice())
        redo.runNames = ["run-redo2", "run-fin2"]
        _ = await redo.run(.redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 5, round: nil)))
        let again = CarvePickFlow(template: try template(toPath()), store: store2, runner: good, choice: CarveFinishChoice())
        again.runNames = ["run-fin3"]
        let ok2 = await again.run(.finishRedo(run: "run-redo2", start: 0))
        XCTAssertTrue(ok2)
        XCTAssertEqual((good.jobs.last?["input"] as? [String: Any])?["run"] as? String, "run-redo2")
    }

    func testCloseIsNotAVerdict() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        runner.ending = .cancelled
        let flow = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        flow.runNames = ["run-redo1"]
        let ok = await flow.run(.redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 3, round: nil)))
        XCTAssertFalse(ok)
        XCTAssertEqual(flow.phase, .cancelled)
        XCTAssertNil(store.job(run: "run-redo1"), "★ #362's round 2: a cancelled redo leaves no run folder")
        flow.say()
        XCTAssertNil(AppPopups.shared.current, "Close says nothing")
    }

    func testATechnicalStopIsNotAVerdict() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        runner.throwing = TopOptError(message: "the worker did not answer")
        let flow = CarvePickFlow(template: try template(gdPath(), process: .generativeDesign), store: store, runner: runner,
                                 choice: CarveFinishChoice())
        flow.runNames = ["run-fin1"]
        _ = await flow.run(.finish(CarveFrameRef(run: "run-gd", start: 0, step: 1, round: nil)))
        XCTAssertEqual(flow.phase, .error("the worker did not answer"))
        flow.say()
        XCTAssertEqual(AppPopups.shared.current?.title, CarvePickWords.stoppedTitle, "its own pop-up, never \"does not pass\"")
        // the automatic flow stops there: no next candidate, and no "No shape passes" for shapes it never checked
        AppPopups.shared.current = nil
        let gd = track("run-gd", [frame(0, step: 0, round: 10, end: true, grams: 120),
                                  frame(1, step: 1, round: 20, end: true, grams: 90)])
        let bar = CarveTimelineBarModel(process: .generativeDesign, exact: .wholePathAlongside, path: gd)
        let auto = CarvePickFlow(template: try template(gdPath(), process: .generativeDesign), store: store, runner: runner,
                                 choice: CarveFinishChoice())
        auto.runNames = ["run-fin2", "run-fin3"]
        let r = await auto.autoPick(bar, tracks: [gd])
        XCTAssertNil(r)
        XCTAssertEqual(runner.jobs.count, 2, "one try, then it stops")
        XCTAssertEqual(AppPopups.shared.current?.title, CarvePickWords.stoppedTitle)
    }

    func testNoShapePassesIsSaidInACentredPopUp() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let gd = track("run-gd", [frame(0, step: 0, round: 1, checked: false)])
        let bar = CarveTimelineBarModel(process: .generativeDesign, exact: .wholePathAlongside, path: gd)
        let flow = CarvePickFlow(template: try template(gdPath(), process: .generativeDesign), store: store,
                                 runner: StubPickRunner(), choice: CarveFinishChoice())
        var tried = 0
        flow.onTrying = { tried += 1 }
        let r = await flow.autoPick(bar, tracks: [gd])
        XCTAssertNil(r)
        XCTAssertEqual(tried, 0, "no frame tried: the panel never opens behind the pop-up")
        XCTAssertEqual(AppPopups.shared.current?.title, CarvePickWords.nonePassTitle)
        XCTAssertEqual(AppPopups.shared.current?.text, CarvePickWords.nonePassText)
    }

    func testTheRunsEndStartsOptimizeThenLattice() throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let run = CarveRun(job: try template(gdPath(), process: .generativeDesign), versionLabel: "v1",
                           projectExact: .pickedStepOnly, store: store)
        run.runner = StubPickRunner()
        var handed = 0
        hook { _, _ in handed += 1; return true }
        run.thenLattice = true
        run.finish(CarveRunEnd(state: .done))
        XCTAssertEqual(AppPopups.shared.current?.title, CarvePickWords.nonePassTitle,
                       "started by the run's end itself (no screen): a run with no frame has no shape to send")
        XCTAssertEqual(handed, 0)
        XCTAssertFalse(run.handOffPending, "no shape passes: nothing waits")
    }

    func testClosingAPickStopsItsWorkAndTheAutomaticFlow() throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let run = CarveRun(job: try template(toPath()), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        let shown = CarvePickFlow(template: run.job, store: store, runner: StubPickRunner(), choice: CarveFinishChoice())
        let auto = CarvePickFlow(template: run.job, store: store, runner: StubPickRunner(), choice: CarveFinishChoice())
        run.pick = shown
        run.autoFlow = auto
        run.closePick()   // also what a new Run (CarveRunCenter.start) and iOS's stop do to the run they replace
        XCTAssertNil(run.pick)
        XCTAssertNil(run.autoFlow)
        XCTAssertTrue(shown.cancelFlag.isCancelled)
        XCTAssertTrue(auto.cancelFlag.isCancelled, "never hands an old shape on, unseen")
    }

    /// A finish's files in the version, as the engine writes them (design.bin and job.json too).
    private func finished(_ store: CarveFrameStore, run: String, holds: Bool = true) throws -> CarveFinishedResult {
        let s = CarveRunStart(run: run, seed: 0)
        try FileManager.default.createDirectory(at: store.startDir(s), withIntermediateDirectories: true)
        try Self.tetraSTL().write(to: store.finishedURL(s))
        try Data([1, 2, 3, 4]).write(to: store.designURL(s))
        var job = toPath()
        job["mode"] = "carve_finish"
        job["carve"] = ["run": run]
        job["input"] = ["run": "run-redo1", "start": 0, "step": 0, "round": "end"]
        job["finish"] = ["round_box": "floor"]
        try store.saveJob(run: run, data: try CarveJob.data(job))
        try JSONSerialization.data(withJSONObject: [
            "mode": "carve_finish", "passes": holds, "check": ["margin": 2.2, "printed_grams": 61.5],
            "parts": [["present": true, "joined": true]]] as [String: Any]).write(to: store.carveJSONURL(s))
        return try XCTUnwrap(CarveFinishedResult.read(store, s))
    }

    func testTheHandOffToLatticeIsTheFinishsOwnFiles() throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let r = try finished(store, run: "run-fin1")
        let h = try CarveLatticeHandOff.read(r, store: store, runName: "Bracket")
        XCTAssertEqual(h.design, Data([1, 2, 3, 4]), "step 14's design.bin, unchanged")
        let job = try XCTUnwrap(try JSONSerialization.jsonObject(with: h.job) as? [String: Any])
        XCTAssertNil(job["carve"]); XCTAssertNil(job["input"]); XCTAssertNil(job["finish"])
        XCTAssertEqual(job["material"] as? String, "PLA", "the load case travels as it is")
        XCTAssertNotNil(job["loads"])
        XCTAssertEqual(h.vertices.count, 12)
        XCTAssertEqual(h.grams, 61.5)
        XCTAssertNil(h.field, "no fields.bin: no field of its own")
        try FileManager.default.removeItem(at: store.designURL(r.start))
        XCTAssertThrowsError(try CarveLatticeHandOff.read(r, store: store, runName: "Bracket"))
    }

    func testTheAutomaticHandOffAndATapInTheSameTurnSendOnce() throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let r = try finished(store, run: "run-fin1")
        let run = CarveRun(job: try template(toPath()), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        XCTAssertFalse(run.canSendToLattice, "no hook: the panel's button is grey")
        var sent = 0
        hook { _, _ in sent += 1; return true }
        XCTAssertTrue(run.canSendToLattice)
        run.sendToLattice(r)   // the automatic flow's hand-off
        run.sendToLattice(r)   // his tap on Send to Lattice, in the same turn
        XCTAssertEqual(sent, 1, "one send, one new version")
        let next = expectation(description: "the next turn")
        DispatchQueue.main.async {
            run.sendToLattice(r)
            XCTAssertEqual(sent, 2, "a later send works as before")
            next.fulfill()
        }
        wait(for: [next], timeout: 2)
        let failing = try finished(store, run: "run-fin2", holds: false)
        run.sendToLattice(failing)
        XCTAssertEqual(sent, 2, "a shape that does not hold is never sent")
    }

    /// #362 (12-11): "Optimize, then Lattice" survives iOS's stop: kept in the app's own record beside the run, restored when
    /// the run is picked up, so the picked-up run's end still starts the automatic flow.
    func testOptimizeThenLatticeSurvivesIOSsStop() throws {
        CarveRunCenter.shared.reset()
        let vid = try Step18Fixtures.version(projects)
        let fs = CarveFrameStore(projectID: vid, store: projects)
        defer { CarveResumeRecords.remove(vid, run: Step18Fixtures.job(vid).run); CarveRunCenter.shared.reset() }
        hook { _, _ in true }
        try fs.saveAppRecord(run: "run-old", CarveRunAppRecord(thenLattice: true, handOffPending: true))
        let bridge = StandInCarveBridge(total: 6, stopAfter: 3)
        let first = CarveRunCenter.shared.start(Step18Fixtures.job(vid), versionLabel: "v3", exact: .pickedStepOnly,
                                                runner: BridgeCarveRunner(bridge: bridge), store: fs)
        first.thenLattice = true
        XCTAssertFalse(fs.appRecord(run: "run-old").handOffPending, "a new Run: an older run's shape no longer waits")
        try fs.saveAppRecord(run: "run-old2", CarveRunAppRecord(thenLattice: true, handOffPending: true))
        Step18Fixtures.waitUntil(10) { first.phase != .running }
        XCTAssertEqual(first.phase, .stopped, "iOS stopped it")
        XCTAssertTrue(fs.appRecord(run: first.job.run).thenLattice, "kept in the app's own record beside the run (never a core key)")
        XCTAssertNil(first.autoFlow, "a stopped run starts no automatic flow")
        CarveRunCenter.shared.reset()
        let picked = CarveRunCenter.shared.pickUpStopped(bridge: bridge, announce: false, projects: projects)
        let r = try XCTUnwrap(picked.first)
        XCTAssertTrue(r.thenLattice, "the picked-up run is still Optimize, then Lattice")
        XCTAssertTrue(fs.appRecord(run: "run-old2").handOffPending, "a pick-up is no new Run: it clears nothing")
        Step18Fixtures.waitUntil(10) { r.phase != .running }
        XCTAssertEqual(r.phase, .done)
        XCTAssertTrue(r.autoFlow != nil || AppPopups.shared.current?.title == CarvePickWords.nonePassTitle,
                      "its end started the automatic flow")
        r.closePick()
        // a run that is not Optimize, then Lattice writes no record
        let plain = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v3", projectExact: .pickedStepOnly,
                             store: CarveFrameStore(projectID: id, store: projects))
        XCTAssertFalse(plain.thenLattice)
    }

    /// A done run, its automatic flow's shape finished and held in its pick panel (as when it ended with no workspace up).
    private func heldRun(_ store: CarveFrameStore) async throws -> (CarveRun, CarveFinishedResult) {
        let run = CarveRun(job: try template(gdPath(), process: .generativeDesign), versionLabel: "v1",
                           projectExact: .pickedStepOnly, store: store)
        run.finish(CarveRunEnd(state: .done))
        let flow = CarvePickFlow(template: run.job, store: store, runner: StubPickRunner(), choice: CarveFinishChoice())
        flow.runNames = ["run-fin1"]
        _ = await flow.run(.finish(CarveFrameRef(run: "run-gd", start: 0, step: 1, round: nil)))
        let r = try XCTUnwrap(flow.result)
        run.thenLattice = true
        run.handOffPending = true
        run.pick = flow
        return (run, r)
    }

    /// #362 (12-11): with no workspace up (he went Home), the automatic flow's shape is never sent through a workspace
    /// that is gone: it waits in the pick panel, kept with the run, and is sent when the version is open again.
    func testAHandOffWaitsWithNoWorkspaceAndIsSentOnReturn() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let (run, r) = try await heldRun(store)
        run.sendToLattice(r)   // the automatic hand-off, no workspace up
        XCTAssertTrue(run.handOffPending, "it waits")
        XCTAssertTrue(store.appRecord(run: run.job.run).handOffPending, "kept with the run (app.json)")
        XCTAssertNotNil(run.pick?.result, "the shape stays in the pick panel")
        var other = 0
        hook { _, _ in other += 1; return false }   // another version's workspace: it does not take it
        run.resumeHandOff()
        XCTAssertEqual(other, 1)
        XCTAssertTrue(run.handOffPending, "still waiting for its own version")
        let next = expectation(description: "the next turn")
        DispatchQueue.main.async { next.fulfill() }
        await fulfillment(of: [next], timeout: 2)
        var sent = 0
        hook { _, _ in sent += 1; return true }   // its own version is open again
        run.resumeHandOff()
        XCTAssertEqual(sent, 1, "sent on return")
        XCTAssertFalse(run.handOffPending)
        XCTAssertEqual(store.appRecord(run: run.job.run), CarveRunAppRecord(thenLattice: true, handOffPending: false))
        run.resumeHandOff()
        XCTAssertEqual(sent, 1, "once")
    }

    func testIOSsStopKeepsTheHandOffAndHisCloseEndsIt() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let (run, _) = try await heldRun(store)
        run.closePick(keepHandOff: true)   // iOS's stop
        XCTAssertTrue(run.handOffPending)
        XCTAssertNil(run.pick)
        run.closePick()   // his Close
        XCTAssertFalse(run.handOffPending)
    }

    /// After the app was closed: the version's open makes the done run again from its kept job, and its end starts the
    /// automatic flow again (here no frame passes: "No shape passes", and nothing waits any more).
    func testAHandOffThatWaitedIsTakenUpAfterTheAppClosed() throws {
        CarveRunCenter.shared.reset()
        defer { CarveRunCenter.shared.reset() }
        let store = CarveFrameStore(projectID: id, store: projects)
        try store.saveJob(run: "run-path", data: try CarveJob.data(toPath()))
        try JSONSerialization.data(withJSONObject: ["mode": "carve_path", "state": "done"])
            .write(to: store.runJSONURL(run: "run-path"))
        try store.saveAppRecord(run: "run-path", CarveRunAppRecord(thenLattice: true, handOffPending: true))
        XCTAssertEqual(store.pendingHandOffRuns(), ["run-path"])
        // "Whole path alongside": its final names it as its preview (a redo names it too, and is not a final)
        for (run, mode) in [("run-final", "carve_path"), ("run-redo9", "carve_redo")] {
            try FileManager.default.createDirectory(at: store.runDir(run), withIntermediateDirectories: true)
            try JSONSerialization.data(withJSONObject: ["mode": mode, "state": "done", "preview_run": "run-path"])
                .write(to: store.runJSONURL(run: run))
        }
        let job = try XCTUnwrap(CarveRunJob.kept(run: "run-path", store: store, modelPath: "/tmp/m.step", projectName: "Bracket",
                                                 resolution: 48, materialsPath: "", rulesPath: "", exact: .pickedStepOnly))
        XCTAssertEqual(job.resolution, 64, "the kept job's own grid")
        XCTAssertEqual(job.process, .topologyOptimization)
        hook { _, _ in true }
        CarveRunCenter.shared.resumeHandOffs(store: store, versionLabel: "v1", exact: .pickedStepOnly,
                                             runner: StubPickRunner()) { _ in job }
        let run = try XCTUnwrap(CarveRunCenter.shared.run(for: id), "made again from its kept job")
        XCTAssertEqual(run.phase, .done)
        XCTAssertEqual(run.finalRun, "run-final", "with its careful path back (#362: else alongside could never pick)")
        XCTAssertTrue(run.thenLattice)
        XCTAssertEqual(AppPopups.shared.current?.title, CarvePickWords.nonePassTitle, "its end ran the automatic flow")
        XCTAssertFalse(store.appRecord(run: "run-path").handOffPending)
    }

    /// #362 (12-11): "Whole path alongside" with no careful frame in yet is not "No shape passes": it is not ready, and
    /// the hand-off keeps waiting.
    func testAlongsideWithoutItsCarefulFramesIsNotReadyNotAVerdict() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let preview = track("run-path", [frame(0, step: 0, round: 10, end: true, grams: 90)])
        let bar = CarveTimelineBarModel(process: .topologyOptimization, exact: .wholePathAlongside, path: preview)
        let runner = StubPickRunner()
        let flow = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        let r = await flow.autoPick(bar, tracks: [preview])
        XCTAssertNil(r)
        XCTAssertEqual(flow.phase, .waiting)
        XCTAssertEqual(AppPopups.shared.current?.title, CarvePickWords.waitTitle, "said as not ready")
        XCTAssertNotEqual(AppPopups.shared.current?.title, CarvePickWords.nonePassTitle)
        XCTAssertTrue(runner.jobs.isEmpty, "never finished from the preview")
    }

    /// #362 (12-12, round 5): once the final carve has ended, a frame it never reached will never be ready: the automatic
    /// flow never waits for it (no "Not ready yet"); it redoes it, as a manual pick does, and finishes it.
    func testAlongsideWhoseFinalCarveEndedShortRedoesInsteadOfWaiting() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let preview = track("run-path", [frame(0, step: 0, round: 10, end: true, grams: 90)])
        let bar = CarveTimelineBarModel(process: .topologyOptimization, exact: .wholePathAlongside, path: preview)
        let runner = StubPickRunner()
        let flow = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        flow.runNames = ["run-redo1", "run-fin1"]
        AppPopups.shared.current = nil
        let r = await flow.autoPick(bar, tracks: [preview], finalEnded: true)
        XCTAssertNotNil(r, "★ redone and finished")
        XCTAssertNotEqual(flow.phase, .waiting, "★ no wait for frames that will never come")
        XCTAssertNotEqual(AppPopups.shared.current?.title, CarvePickWords.waitTitle)
        XCTAssertEqual(runner.jobs.map { $0["mode"] as? String }, ["carve_redo", "carve_finish"], "never finished from the preview")
    }

    /// #362 (12-12): when the final carve has ended: its path ended, or its run is done, failed or cancelled (a stopped
    /// run carries on, so it has not).
    func testTheFinalCarveHasEndedWhenItsRunIsDoneFailedOrCancelled() throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let url = store.runJSONURL(run: "run-final")
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        XCTAssertFalse(CarveRun.finalEnded(nil, finalRun: nil, store: store), "no final carve: not ended")
        for (state, ended) in [("running", false), ("stopped", false), ("done", true), ("failed", true), ("cancelled", true)] {
            try JSONSerialization.data(withJSONObject: ["state": state]).write(to: url)
            XCTAssertEqual(CarveRun.finalEnded(nil, finalRun: "run-final", store: store), ended, "state \(state)")
        }
        // round 4: its path ended (whatever its record), and a done run with no final at all (B6)
        let preview = track("run-path", [frame(0, step: 0, round: 10, end: true)])
        let ended = CarveTimelineTrack(start: CarveRunStart(run: "run-final", seed: 0),
                                       frames: [frame(0, step: 0, round: 10, end: true)], steps: 10, passMark: 1.5, ended: true)
        let bar = CarveTimelineBarModel(process: .topologyOptimization, exact: .wholePathAlongside, path: preview,
                                        carefulPath: ended)
        try JSONSerialization.data(withJSONObject: ["state": "running"]).write(to: url)
        XCTAssertTrue(CarveRun.finalEnded(bar, finalRun: "run-final", store: store), "★ its path ended")
        XCTAssertTrue(CarveRun.finalEnded(nil, finalRun: nil, store: store, runEnded: true), "★ B6: ended, and no final ever")
        XCTAssertFalse(CarveRun.finalEnded(nil, finalRun: nil, store: store, runEnded: false), "still running: one may come")
        XCTAssertTrue(CarveRun.finalEnded(nil, finalRun: "run-final", store: store, runEnded: true),
                      "★ round 5 (B8): the run ended, so its final did (a final last seen running, before a relaunch)")
    }

    /// #362's rounds 4-5 (B5, B7): with the final ended at step 1, the LIGHTEST passing frame (step 4, never reached) is
    /// redone and finished, as a manual pick of it would be (his rule: the lightest; never "No shape passes" falsely,
    /// never a heavier shape instead).
    func testAnEndedFinalsUnreachableLightestFrameIsRedoneAsAManualPick() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let preview = track("run-path", [frame(0, step: 1, round: 10, end: true, grams: 90),
                                         frame(1, step: 2, round: 20, end: true, grams: 80),
                                         frame(2, step: 3, round: 30, end: true, grams: 70),
                                         frame(3, step: 4, round: 40, end: true, grams: 60)])
        let final = CarveTimelineTrack(start: CarveRunStart(run: "run-final", seed: 0),
                                       frames: [frame(0, step: 0, round: 5, end: true), frame(1, step: 1, round: 15, end: true)],
                                       steps: 10, passMark: 1.5, ended: true)
        let bar = CarveTimelineBarModel(process: .topologyOptimization, exact: .wholePathAlongside, path: preview,
                                        carefulPath: final)
        let runner = StubPickRunner()
        let flow = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        flow.runNames = ["run-redo1", "run-fin1"]
        AppPopups.shared.current = nil
        let r = await flow.autoPick(bar, tracks: [preview], finalEnded: true)
        XCTAssertNotNil(r, "★ the lightest shape, redone and finished, passes")
        XCTAssertEqual(runner.jobs.map { $0["mode"] as? String }, ["carve_redo", "carve_finish"], "★ redone, never from the preview")
        let redo = try XCTUnwrap(runner.jobs.first?["input"] as? [String: Any])
        XCTAssertEqual(redo["run"] as? String, "run-path")
        XCTAssertEqual((redo["step"] as? NSNumber)?.intValue, 4, "★ the lightest passing frame (step 4)")
        XCTAssertEqual(CarvePickPlan.of(bar, selected: 3, showFinal: false, finalEnded: true),
                       .redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 4, round: nil)),
                       "★ the same as a manual pick of it")
        XCTAssertNotEqual(AppPopups.shared.current?.title, CarvePickWords.nonePassTitle)
    }

    /// #362's round 4 (B6): "Final carve alongside" did not fit (the worker's note): the run is "Picked step only", as his
    /// pop-up says, kept with the run, so a relaunch keeps it; and a done run with no final at all picks the same way.
    func testARunWithNoFinalCarvePicksAsPickedStepOnly() throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let run = CarveRun(job: try template(toPath()), versionLabel: "v1", projectExact: .wholePathAlongside, store: store)
        XCTAssertEqual(run.runExact, .wholePathAlongside, "running, a final may still start")
        run.notePickedStepOnly()
        XCTAssertEqual(run.runExact, .pickedStepOnly, "★ the note: On demand")
        XCTAssertTrue(store.appRecord(run: "run-path").pickedStepOnly, "★ kept with the run (app.json)")
        let reopened = CarveRun(job: run.job, versionLabel: "v1", projectExact: .wholePathAlongside, store: store)
        XCTAssertEqual(reopened.runExact, .pickedStepOnly, "★ a relaunch keeps it")
        // no note, the run done and no final ever: the bar is Picked step only, and a pick redoes the step
        let other = CarveRun(job: try template(toPath()), versionLabel: "v1", projectExact: .wholePathAlongside,
                             store: CarveFrameStore(projectID: UUID(), store: projects))
        XCTAssertEqual(other.runExact, .wholePathAlongside, "running: a final may still start")
        other.finish(CarveRunEnd(state: .done))
        XCTAssertEqual(other.runExact, .pickedStepOnly, "★ done with no final")
        let cancelled = CarveRun(job: try template(toPath()), versionLabel: "v1", projectExact: .wholePathAlongside,
                                 store: CarveFrameStore(projectID: UUID(), store: projects))
        cancelled.finish(CarveRunEnd(state: .cancelled))
        XCTAssertEqual(cancelled.runExact, .pickedStepOnly, "★ round 5: cancelled with no final too")
        let preview = track("run-path", [frame(0, step: 0, round: 10), frame(1, step: 0, round: 20, end: true)])
        let bar = CarveRun.barModel(process: .topologyOptimization, projectExact: other.runExact, path: preview, careful: nil)
        XCTAssertEqual(CarvePickPlan.of(bar, selected: 1, showFinal: false),
                       .redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 0, round: nil)),
                       "★ the pick redoes the step (never Not ready yet)")
        // a final that ended short: a frame it never reached is redone too, never "Not ready yet" forever
        let short = CarveTimelineTrack(start: CarveRunStart(run: "run-final", seed: 0), frames: [frame(0, step: 0, round: 5)],
                                       steps: 10, passMark: 1.5, ended: true)
        let along = CarveTimelineBarModel(process: .topologyOptimization, exact: .wholePathAlongside, path: preview,
                                          carefulPath: short)
        XCTAssertEqual(CarvePickPlan.of(along, selected: 1, showFinal: false), .waitForFinal, "a final still going: it waits")
        XCTAssertEqual(CarvePickPlan.of(along, selected: 1, showFinal: false, finalEnded: true),
                       .redoThenFinish(pick: CarveFrameRef(run: "run-path", start: 0, step: 0, round: nil)),
                       "★ the final ended short of it: redone")
    }

    /// #362's rounds 4-5: startAutoPick's wiring, end to end. A run set to "Final carve alongside" whose final failed with
    /// no frame in: its end redoes the lightest passing shapes (as manual picks), and when none passes the hand-off ends
    /// with "No shape passes", said once and kept (app.json), never a wait. The hand-off is kept from the run's start.
    func testTheHandOffEndsOnceTheFinalCarveEndedShort() throws {
        let vid = try Step18Fixtures.version(projects)
        let store = CarveFrameStore(projectID: vid, store: projects)
        CarveRunCenter.shared.reset()
        defer { CarveRunCenter.shared.reset() }
        var path = toPath()
        path["carve"] = (path["carve"] as? [String: Any] ?? [:]).merging(["run": "run-standin", "exact": "alongside"]) { $1 }
        let job = CarveRunJob(projectID: vid, run: "run-standin", jobJSON: try CarveJob.data(path),
                              modelPath: Step18Fixtures.cubeSTL.path, projectName: "Cube", process: .topologyOptimization,
                              exact: .wholePathAlongside, seeds: [0], resolution: 64)
        let runner = PathThenStubRunner()
        runner.stub.finishPasses = [false, false, false]
        let run = CarveRunCenter.shared.start(job, versionLabel: "v1", exact: .wholePathAlongside, runner: runner, store: store)
        run.startsThenLattice(true)
        XCTAssertTrue(store.appRecord(run: "run-standin").handOffPending, "★ round 5: kept from the run's start (app.json)")
        run.noteFinal("run-final")   // the final started beside it, then failed with no frame in
        let rec = store.runJSONURL(run: "run-final")
        try FileManager.default.createDirectory(at: rec.deletingLastPathComponent(), withIntermediateDirectories: true)
        try JSONSerialization.data(withJSONObject: ["state": "failed"]).write(to: rec)
        AppPopups.shared.current = nil
        Step18Fixtures.waitUntil(10) { run.phase != .running }
        XCTAssertEqual(run.phase, .done, "premise: the run is done")
        Step18Fixtures.waitUntil(5) { !run.handOffPending }
        XCTAssertFalse(run.handOffPending, "★ the hand-off ends")
        XCTAssertFalse(store.appRecord(run: run.job.run).handOffPending, "★ and stays ended: never tried again on every open")
        XCTAssertEqual(AppPopups.shared.current?.title, CarvePickWords.nonePassTitle, "★ said as No shape passes")
        XCTAssertEqual(runner.stub.jobs.first?["mode"] as? String, "carve_redo", "★ B7: redone, as a manual pick")
        XCTAssertEqual(runner.stub.jobs.filter { $0["mode"] as? String == "carve_finish" }.count, 3, "the three tries")
    }

    /// ★ His 12-12 (too-weak option 3): a carve whose FIRST step already fails says why, with the carve's own words and
    /// "Allow growth here" (the workspace's), never "No shape passes"; a path that ended later is not too weak.
    func testACarveWhoseFirstStepFailsSaysThePartNeedsStrengthening() throws {
        let vid = try Step18Fixtures.version(projects)
        let store = CarveFrameStore(projectID: vid, store: projects)
        let s0 = CarveRunStart(run: "run-standin", seed: 0)
        try FileManager.default.createDirectory(at: store.startDir(s0), withIntermediateDirectories: true)
        func record(rung: Int, why: String) throws {
            try JSONSerialization.data(withJSONObject: ["start_margin": 1.2, "pass_mark": 1.5,
                                                        "path_end": ["rung": rung, "why": why]] as [String: Any])
                .write(to: store.carveJSONURL(s0))
        }
        try record(rung: 1, why: "fails")
        XCTAssertNil(CarveTooWeak.atTheFirstStep(store: store, run: "run-standin", seeds: [0]), "a later step: not too weak")
        try record(rung: 0, why: "ladder")
        XCTAssertNil(CarveTooWeak.atTheFirstStep(store: store, run: "run-standin", seeds: [0]), "not a fail")
        try record(rung: 0, why: "fails and breaks")
        XCTAssertEqual(CarveTooWeak.atTheFirstStep(store: store, run: "run-standin", seeds: [0]),
                       CarveTooWeak(holds: 1.2, needs: 1.5))
        CarveRunCenter.shared.reset()
        defer { CarveRunCenter.shared.reset() }
        let token = CarveRunCenter.shared.setSendToLattice { _, _ in false }
        defer { CarveRunCenter.shared.clearSendToLattice(token) }
        var grown = 0
        var open = vid
        CarveRunCenter.shared.setAllowGrowth(token: token, open: { open }) { grown += 1 }
        let run = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        run.startsThenLattice(true)
        AppPopups.shared.current = nil
        run.finish(CarveRunEnd(state: .done))
        XCTAssertEqual(AppPopups.shared.current?.title, "Your part needs strengthening")
        XCTAssertEqual(AppPopups.shared.current?.text, TrueLoadsWords.carveStartText(margin: 1.2, required: 1.5))
        XCTAssertFalse(run.handOffPending, "★ nothing to hand on: never \"No shape passes\" over it")
        XCTAssertNil(run.autoFlow)
        XCTAssertEqual(AppPopups.shared.action?.title, "Design box")   // ★ his 12-13 ruling
        AppPopups.shared.action?.run()
        XCTAssertEqual(grown, 1, "★ the workspace's growth box, then Setup")
        // ★ #362's B9: a run of another version (another one open) never offers a button that does nothing: Close alone
        open = UUID()
        let other = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        AppPopups.shared.current = nil
        other.finish(CarveRunEnd(state: .done))
        XCTAssertEqual(AppPopups.shared.current?.title, "Your part needs strengthening")
        XCTAssertEqual(AppPopups.shared.action?.title, FailureNoticeWords.close, "★ Close alone")
        XCTAssertNil(AppPopups.shared.second)
        XCTAssertFalse(AppPopups.shared.dismissShown, "no second Close under it")
        AppPopups.shared.action?.run()
        XCTAssertEqual(grown, 1, "nothing grew")
        AppPopups.shared.current = nil
    }

    /// ★ His 12-12 decided (a), "show the start shape with its real numbers": a path whose first step failed opens on its
    /// start (frame 0), in the bar and the picture, and that frame's Holds and grams are carve.json's `start_margin` and
    /// `start_printed_grams` (checked), the pop-up's numbers; every other path is as before.
    func testAFirstStepFailOpensOnTheStartWithItsCheckedNumbers() throws {
        let vid = try Step18Fixtures.version(projects)
        let store = CarveFrameStore(projectID: vid, store: projects)
        let s0 = CarveRunStart(run: "run-standin", seed: 0)
        try FileManager.default.createDirectory(at: store.startDir(s0), withIntermediateDirectories: true)
        try Step18Fixtures.frames(4).write(to: store.framesURL(s0))   // frame 0 the start (about 3.2x), 1 step 1's end
        func record(rung: Int, why: String, grams: Double? = 30) throws {
            var doc: [String: Any] = ["start_margin": 1.2, "pass_mark": 1.5, "path_end": ["rung": rung, "why": why]]
            if let grams { doc["start_printed_grams"] = grams }
            try JSONSerialization.data(withJSONObject: doc).write(to: store.carveJSONURL(s0))
        }
        // a path that failed later: frame 0 as the engine wrote it, the page on the latest frame
        try record(rung: 1, why: "fails")
        var t = try XCTUnwrap(CarveTimelineTrack.load(s0, from: store))
        XCTAssertFalse(t.opensAtStart)
        XCTAssertEqual(t.frames[0].margin, 3.2)
        XCTAssertFalse(t.frames[0].marginChecked, "frame 0's own estimate")
        CarveRunCenter.shared.reset()
        defer { CarveRunCenter.shared.reset(); AppPopups.shared.current = nil }
        let run = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        run.reload()
        XCTAssertEqual(run.selected, t.frames.last?.index, "follows the run to its latest frame")
        // the first step failed: the start, with the engine's own check of it
        try record(rung: 0, why: "fails")
        t = try XCTUnwrap(CarveTimelineTrack.load(s0, from: store))
        XCTAssertTrue(t.opensAtStart)
        let f0 = t.frames[0]
        XCTAssertEqual(f0.margin, 1.2)
        XCTAssertTrue(f0.marginChecked)
        XCTAssertEqual(f0.grams, 30)
        XCTAssertTrue(f0.gramsChecked)
        XCTAssertTrue(f0.flags.contains(.marginChecked))
        XCTAssertFalse(f0.flags.contains(.marginAbout))
        XCTAssertEqual(Array(t.frames.dropFirst()), Array(try XCTUnwrap(CarveTimelineTrack.load(s0, from: store)).frames.dropFirst()))
        XCTAssertEqual(t.frames[1].margin, 3.2, "★ only the start changes")
        XCTAssertEqual(CarveResultsWords.holds(f0), "Holds 1.2\u{00D7} the load (checked)", "★ his words, the pop-up's number")
        XCTAssertTrue(CarveResultsWords.grams(f0)?.hasPrefix("30 g printed") == true, "checked: no \"about\"")
        XCTAssertEqual(CarveResultsWords.title(f0, of: t), "The start, before any carving")
        run.finish(CarveRunEnd(state: .done))
        XCTAssertEqual(AppPopups.shared.current?.title, "Your part needs strengthening", "premise: the pop-up")
        XCTAssertEqual(run.selected, f0.index, "★ behind the pop-up: the start, not the failed step's end")
        XCTAssertEqual(run.bar?.shown(selected: run.selected, final: run.showFinal)?.frame, f0)
        // he looks elsewhere: his choice stays; a page opened again (a fresh run object) opens on the start
        run.selected = t.frames[2].index
        run.reload()
        XCTAssertEqual(run.selected, t.frames[2].index, "his own choice stays")
        let again = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        again.restoreDone(finalRun: nil)
        XCTAssertEqual(again.selected, f0.index, "★ opened again: the start")
        // no grams written: frame 0's own (an estimate), the strength still the check's
        try record(rung: 0, why: "fails", grams: nil)
        t = try XCTUnwrap(CarveTimelineTrack.load(s0, from: store))
        XCTAssertEqual(t.frames[0].grams, 12.5)
        XCTAssertFalse(t.frames[0].gramsChecked)
        XCTAssertEqual(t.frames[0].margin, 1.2)
        // a start that passes, or a later rung, or a break alone: unchanged
        for (rung, why) in [(0, "breaks"), (0, "ladder"), (2, "fails")] {
            try record(rung: rung, why: why)
            let u = try XCTUnwrap(CarveTimelineTrack.load(s0, from: store))
            XCTAssertFalse(u.opensAtStart, "\(rung) \(why)")
            XCTAssertEqual(u.frames[0].margin, 3.2, "\(rung) \(why)")
        }
    }

    /// ★ His 12-12 yes (TOSolver's entry 5, B): a failed carve shows the engine's one plain sentence as it is, in the
    /// centred pop-up, with no raw log; anything else is named as release 29 does (never the raw text as the title).
    func testAFailedCarveShowsTheEnginesPlainSentence() throws {
        let vid = try Step18Fixtures.version(projects)
        let store = CarveFrameStore(projectID: vid, store: projects)
        for plain in ["The carve stopped early", "Free space, then run again", "The setup changed: run again"] {
            let run = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
            AppPopups.shared.current = nil
            run.finish(CarveRunEnd(state: .failed, message: plain))
            XCTAssertEqual(AppPopups.shared.current?.title, plain, "★ the Mac's sentence, as it is")
            XCTAssertNil(AppPopups.shared.why, "★ no raw log behind it")
            let pad = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
            AppPopups.shared.current = nil
            pad.fail(TopOptError(message: plain))
            XCTAssertEqual(AppPopups.shared.current?.title, plain, "★ the iPad's sentence, as it is")
        }
        let run = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        AppPopups.shared.current = nil
        run.finish(CarveRunEnd(state: .failed, message: "[carve job] carve_path run r12: setup 3f; record /x/run.json"))
        XCTAssertNotEqual(AppPopups.shared.current?.title, "[carve job] carve_path run r12: setup 3f; record /x/run.json")
        AppPopups.shared.current = nil
    }

    /// ★ His 12-12 (12i): Runs on this iPad offers Picked step only, and a saved "alongside" runs as it (its job says
    /// "pick"); a Mac offers both and runs what was chosen. No new words.
    func testThisIPadOffersPickedStepOnly() {
        XCTAssertEqual(ExactShape.offered(onThisIPad: true), [.pickedStepOnly])
        XCTAssertEqual(ExactShape.offered(onThisIPad: false), [.pickedStepOnly, .wholePathAlongside])
        XCTAssertEqual(ExactShape.wholePathAlongside.runs(onThisIPad: true), .pickedStepOnly)
        XCTAssertEqual(ExactShape.wholePathAlongside.runs(onThisIPad: false), .wholePathAlongside)
        var s = CarveSettings()
        s.exactShape = ExactShape.wholePathAlongside.runs(onThisIPad: true)
        let job = CarveJob.build(base: [:], settings: s, run: "r1", chosen: 64)
        XCTAssertEqual((job["carve"] as? [String: Any])?["exact"] as? String, "pick", "★ the iPad's job says pick")
    }

    /// ★ His 12-12: "Picked step only" is said in the info card (like "Now on vN"), once.
    func testPickedStepOnlyIsSaidInTheInfoCard() throws {
        let run = CarveRun(job: try template(toPath()), versionLabel: "v1", projectExact: .wholePathAlongside,
                           store: CarveFrameStore(projectID: id, store: projects))
        AppPopups.shared.current = nil
        run.notePickedStepOnly()
        XCTAssertEqual(AppPopups.shared.current?.title, CarveRunWords.pickedStepOnlyTitle)
        XCTAssertEqual(AppPopups.shared.current?.info, true, "★ the info card")
        AppPopups.shared.current = nil
        run.notePickedStepOnly()
        XCTAssertNil(AppPopups.shared.current, "said once")
    }

    /// #362's round 5: a run that ends without its shapes (cancelled, failed) hands nothing on.
    func testARunThatEndsWithoutItsShapesClearsItsHandOff() throws {
        let vid = try Step18Fixtures.version(projects)
        let store = CarveFrameStore(projectID: vid, store: projects)
        let run = CarveRun(job: Step18Fixtures.job(vid), versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        run.startsThenLattice(true)
        XCTAssertTrue(store.appRecord(run: "run-standin").handOffPending)
        run.finish(CarveRunEnd(state: .cancelled))
        XCTAssertFalse(run.handOffPending)
        XCTAssertFalse(store.appRecord(run: "run-standin").handOffPending, "★ never handed on after a relaunch")
    }

    /// #362 (12-11): a technical stop is tried again once per app open, then the shape waits for his own pick.
    func testATechnicalStopIsTriedOncePerOpen() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let (run, _) = try await heldRun(store)
        run.pick = nil
        run.handOffStopped = true   // this open's automatic flow stopped for a technical reason
        hook { _, _ in true }
        run.resumeHandOff()
        XCTAssertNil(run.autoFlow, "not again in this open (no \"Finishing paused\" on every tap)")
        XCTAssertTrue(run.handOffPending, "still waiting")
        let reopened = CarveRun(job: run.job, versionLabel: "v1", projectExact: .pickedStepOnly, store: store)
        XCTAssertFalse(reopened.handOffStopped, "the next app open tries once more")
        XCTAssertTrue(reopened.handOffPending)
    }

    func testTheWaitingRunsAreTheLatestFirst() throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        for (run, age) in [("run-b", 300.0), ("run-a", 10.0), ("run-c", 100.0)] {
            try store.saveAppRecord(run: run, CarveRunAppRecord(thenLattice: true, handOffPending: true))
            try Data("{}".utf8).write(to: store.runJSONURL(run: run))
            try FileManager.default.setAttributes([.modificationDate: Date().addingTimeInterval(-age)],
                                                  ofItemAtPath: store.runJSONURL(run: run).path)
        }
        XCTAssertEqual(store.pendingHandOffRuns(), ["run-a", "run-c", "run-b"], "by the engine record's time, not the name")
        store.clearPendingHandOffs()
        XCTAssertTrue(store.pendingHandOffRuns().isEmpty)
    }

    func testAnOldWorkspaceNeverClearsANewOnesHook() {
        let old = CarveRunCenter.shared.setSendToLattice { _, _ in true }
        hook { _, _ in true }
        CarveRunCenter.shared.clearSendToLattice(old)   // the old workspace's onDisappear, after the new one's onAppear
        XCTAssertNotNil(CarveRunCenter.shared.onSendToLattice)
        CarveRunCenter.shared.clearSendToLattice(sendToken!)
        XCTAssertNil(CarveRunCenter.shared.onSendToLattice)
    }

    func testMirrorFinishesTheSameFrameTwiceOnTheSuggestedPlane() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        let flow = CarvePickFlow(template: try template(toPath()), store: store, runner: runner, choice: CarveFinishChoice())
        flow.runNames = ["run-fin1", "run-m1", "run-m2"]
        _ = await flow.run(.finish(CarveFrameRef(run: "run-final", start: 0, step: 2, round: nil)))
        await flow.mirror()
        XCTAssertEqual(runner.jobs.count, 3)
        let mirrors = runner.jobs.dropFirst().map { ($0["finish"] as? [String: Any])?["mirror"] as? [String: String] }
        XCTAssertEqual(mirrors, [["plane": "y", "keep": "low"], ["plane": "y", "keep": "high"]])
        XCTAssertEqual(runner.jobs.dropFirst().map { ($0["input"] as? [String: Any])?["run"] as? String },
                       ["run-final", "run-final"])
        XCTAssertEqual(flow.mirrors.map { $0.mirror?.keep }, ["low", "high"])
    }

    func testTheAutomaticFlowTakesTheNextLightestWhenAFinishFails() async throws {
        let store = CarveFrameStore(projectID: id, store: projects)
        let runner = StubPickRunner()
        runner.finishPasses = [false, true]
        let gd = track("run-gd", [frame(0, step: 0, round: 10, end: true, grams: 120),
                                  frame(1, step: 1, round: 20, end: true, grams: 90)])
        let bar = CarveTimelineBarModel(process: .generativeDesign, exact: .wholePathAlongside, path: gd)
        let flow = CarvePickFlow(template: try template(gdPath(), process: .generativeDesign), store: store, runner: runner,
                                 choice: CarveFinishChoice())
        flow.runNames = ["run-fin1", "run-fin2"]
        let r = await flow.autoPick(bar, tracks: [gd])
        XCTAssertNotNil(r)
        XCTAssertEqual(runner.jobs.compactMap { ($0["input"] as? [String: Any])?["step"] as? Int }, [1, 0],
                       "the lightest (90 g) first, then the next")
        XCTAssertEqual(flow.picked?.index, 0, "the Picked card shows the frame that was finished, not the first one tried")
        let none = CarvePickFlow(template: try template(gdPath(), process: .generativeDesign), store: store,
                                 runner: runner, choice: CarveFinishChoice())
        let nothing = await none.autoPick(bar, tracks: [track("run-gd", [frame(0, step: 0, round: 1, checked: false)])])
        XCTAssertNil(nothing, "no shape passes: nothing is handed on")
        XCTAssertEqual(AppPopups.shared.current?.title, CarvePickWords.nonePassTitle)
    }
}
