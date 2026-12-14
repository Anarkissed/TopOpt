// Stage7RunTests — stage 7 step 18 ("App: running, on the Mac and the iPad", stage-7-app-plan.md section B row 18 and B2)
// and the step 16 follow-ups (Soft floor, the Finish section).
//
//   * the job JSON: every Setup setting to its B2 key, in B2's spellings; the Finish section and Quality's own grid stay out;
//   * the setup fingerprint: a fingerprinted edit changes it, the rest never do;
//   * cancel and resume against a stand-in bridge (step 15 is not landed): cancel keeps every frame; a run iOS stopped is
//     picked up from its last step end and says so;
//   * versioning (his 12-08 correction): a fingerprinted edit on a version with a run makes a new version with a clear
//     timeline, named in a centred note, while the old one keeps running; a Finish edit stays on the version;
//   * the Setup rows (Soft floor, the Finish section) and old projects decoding unchanged;
//   * hosted: the Setup page's new rows by real clicks, the running screen with its bar, and the pictures (dark) when
//     TOPOPT_STEP18_PICS names a folder; the live Mac run through a real worker when TOPOPT_STEP18_WORKER names one.
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
import TopOptKit
@testable import TopOptFlows

// MARK: - shared pieces

enum Step18Fixtures {
    static let repoRoot: URL = {
        var u = URL(fileURLWithPath: #filePath)
        for _ in 0..<5 { u.deleteLastPathComponent() }
        return u
    }()
    static var materialsPath: String { repoRoot.appendingPathComponent("core/src/materials/materials.json").path }
    static var rulesPath: String { repoRoot.appendingPathComponent("core/src/settings/rules.json").path }
    static var cubeSTL: URL { repoRoot.appendingPathComponent("core/tests/fixtures/stl/cube_10mm.stl") }
    static var sample: URL { repoRoot.appendingPathComponent("tools/to-settings-sample", isDirectory: true) }

    /// A frames.bin as the engine writes it (CarveFrameStoreTests' layout, stored): `count` frames on a 4x4x4 grid, a solid
    /// block in the middle; frame k is step k/2, round 5(k+1), every second frame a step's end.
    static func frames(_ count: Int, from first: Int = 0) -> Data {
        var b = Data()
        func u32(_ v: UInt32) { withUnsafeBytes(of: v.littleEndian) { b.append(contentsOf: $0) } }
        func i32(_ v: Int32) { withUnsafeBytes(of: v.littleEndian) { b.append(contentsOf: $0) } }
        func f64(_ v: Double) { withUnsafeBytes(of: v.bitPattern.littleEndian) { b.append(contentsOf: $0) } }
        b.append(contentsOf: Array("TOFRAME1".utf8))
        u32(72); u32(0); i32(4); i32(4); i32(4)
        f64(-2); f64(-2); f64(0); f64(1.0)
        u32(0); u32(0); u32(0)
        b.append(record(range: 0 ..< count))
        _ = first
        return b
    }

    /// The frame records alone (appended to a file a run already wrote).
    static func record(range: Range<Int>) -> Data {
        var b = Data()
        func u32(_ v: UInt32) { withUnsafeBytes(of: v.littleEndian) { b.append(contentsOf: $0) } }
        func i32(_ v: Int32) { withUnsafeBytes(of: v.littleEndian) { b.append(contentsOf: $0) } }
        func f64(_ v: Double) { withUnsafeBytes(of: v.bitPattern.littleEndian) { b.append(contentsOf: $0) } }
        for k in range {
            var design = [UInt8](repeating: 0, count: 64)
            for z in 1...2 { for y in 1...2 { for x in 1...(k % 2 == 0 ? 2 : 1) { design[x + 4 * (y + 4 * z)] = 255 } } }
            b.append(contentsOf: Array("FRM1".utf8))
            u32(72); u32(UInt32(k / 2)); u32(UInt32(5 * (k + 1)))
            u32(k % 2 == 1 ? CarveFrameFlags([.stepEnd, .gramsChecked, .marginChecked]).rawValue
                           : CarveFrameFlags([.marginAbout]).rawValue)
            i32(1); f64(1 - 0.1 * Double(k / 2)); f64(12.5 - Double(k)); f64(3.2)
            u32(64); u32(64); f64(Double(k)); u32(0); u32(0)
            b.append(contentsOf: design)
        }
        return b
    }

    /// The run's record as the engine starts it (B2: the job, with its ladder).
    static func runJSON(_ run: String, steps: Int = 4) -> Data {
        let rungs = (0..<steps).map { 1 - 0.1 * Double($0) }
        let carve: [String: Any] = ["run": run, "role": "preview", "rungs": rungs]
        let doc: [String: Any] = ["mode": "carve_path", "carve": carve, "loads": ["safety_margin": 1.5]]
        return try! JSONSerialization.data(withJSONObject: doc)
    }

    /// A version folder that exists (project.json), so a run may be saved into it.
    static func version(_ store: ProjectStore) throws -> UUID {
        let id = UUID()
        let dir = store.rootDir.appendingPathComponent(id.uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        try Data("{}".utf8).write(to: dir.appendingPathComponent("project.json"))
        return id
    }

    static func job(_ id: UUID, run: String = "run-standin", process: DesignProcess = .topologyOptimization) -> CarveRunJob {
        CarveRunJob(projectID: id, run: run, jobJSON: Data(#"{"carve": {"run": "\#(run)"}}"#.utf8),
                    modelPath: cubeSTL.path, projectName: "Cube",
                    process: process, exact: .pickedStepOnly, seeds: [0], resolution: 64)
    }

    static func waitUntil(_ s: Double, _ cond: () -> Bool) {
        let end = Date().addingTimeInterval(s)
        while !cond(), Date() < end { _ = RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
    }

    /// Pictures go here when TOPOPT_STEP18_PICS names a folder (dark, as he sees them).
    static var picsDir: URL? { ProcessInfo.processInfo.environment["TOPOPT_STEP18_PICS"].map { URL(fileURLWithPath: $0) } }

    @MainActor static func picture(_ h: AppBuildHost, _ name: String) throws {
        guard let dir = picsDir else { return }
        h.pump(0.6)
        let hv = h.view
        hv.layoutSubtreeIfNeeded()
        let rep = try XCTUnwrap(hv.bitmapImageRepForCachingDisplay(in: hv.bounds))
        hv.cacheDisplay(in: hv.bounds, to: rep)
        let cg = try XCTUnwrap(rep.cgImage)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let dest = try XCTUnwrap(CGImageDestinationCreateWithURL(dir.appendingPathComponent(name) as CFURL,
                                                                  "public.png" as CFString, 1, nil))
        CGImageDestinationAddImage(dest, cg, nil)
        XCTAssertTrue(CGImageDestinationFinalize(dest))
    }

    /// The page colour (#16181c) behind a hosted piece, with the centred pop-ups' layer over it.
    struct Stage<V: View>: View {
        let content: V
        var body: some View {
            ZStack {
                Color(red: 0x16 / 255, green: 0x18 / 255, blue: 0x1c / 255).ignoresSafeArea()
                content
                AppPopupLayer()
            }
        }
    }
}

/// Step 15's bridge, stood in: it writes the run's record and frames into the version's runs folder as the engine does,
/// one frame at a time, reads the cancel flag between frames, and stops (as iOS stopping the app) after `stopAfter` frames.
final class StandInCarveBridge: CarveBridge, @unchecked Sendable {
    var landed: Bool { true }
    let total: Int
    let stopAfter: Int?
    let delay: TimeInterval
    private(set) var resumedFrom: Int?
    private(set) var runs = 0
    var state: CarveRunState = .none
    init(total: Int = 6, stopAfter: Int? = nil, delay: TimeInterval = 0.02) {
        self.total = total; self.stopAfter = stopAfter; self.delay = delay
    }

    private func go(_ a: CarveBridgeArgs, from: Int, onRound: (Int) -> Void, onFrame: (CarveBridgeFrameInfo) -> Void,
                    cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        runs += 1
        let job = try JSONSerialization.jsonObject(with: Data(contentsOf: URL(fileURLWithPath: a.jobPath))) as? [String: Any]
        let run = (job?["carve"] as? [String: Any])?["run"] as? String ?? "run-standin"
        let dir = URL(fileURLWithPath: a.runsDir).appendingPathComponent(run, isDirectory: true)
        let start = dir.appendingPathComponent("start0", isDirectory: true)
        try FileManager.default.createDirectory(at: start, withIntermediateDirectories: true)
        try Step18Fixtures.runJSON(run).write(to: dir.appendingPathComponent("run.json"))
        let frames = start.appendingPathComponent("frames.bin")
        if from == 0 { try Step18Fixtures.frames(0).write(to: frames) }
        for k in from ..< total {
            if cancel.pointee {
                state = .cancelled
                return CarveBridgeResult(state: "cancelled", cancelled: true, resumed: from > 0, threadsUsed: 4)
            }
            if let s = stopAfter, k == s, from == 0 {
                state = .stopped
                return CarveBridgeResult(state: "stopped", threadsUsed: 4)
            }
            let h = try FileHandle(forWritingTo: frames)
            h.seekToEndOfFile(); h.write(Step18Fixtures.record(range: k ..< k + 1)); try h.close()
            onRound(5 * (k + 1))
            onFrame(CarveBridgeFrameInfo(startSeed: 0, step: k / 2, round: 5 * (k + 1), flags: k % 2 == 1 ? 1 : 0))
            Thread.sleep(forTimeInterval: delay)
        }
        state = .done
        return CarveBridgeResult(state: "done", resumed: from > 0, threadsUsed: 4)
    }

    func runCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                     onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        try go(a, from: 0, onRound: onRound, onFrame: onFrame, cancel: cancel)
    }
    func resumeCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                        onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        resumedFrom = stopAfter ?? 0
        return try go(a, from: stopAfter ?? 0, onRound: onRound, onFrame: onFrame, cancel: cancel)
    }
    func performanceThreads() -> Int { 4 }
    func memoryEstimateGB(jobPath: String) -> Double? { 1.0 }
    func runState(runsDir: String, run: String) -> CarveRunState { state }
}

/// A bridge whose memory figure is fixed, after a pause (the Quality list's tests); it runs no carve.
final class FixedMemoryBridge: CarveBridge, @unchecked Sendable {
    let gb: Double
    let pause: TimeInterval
    init(_ gb: Double, pause: TimeInterval = 0) { self.gb = gb; self.pause = pause }
    var landed: Bool { true }
    func runCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                     onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        throw TopOptError(message: "FixedMemoryBridge runs no carve")
    }
    func resumeCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                        onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        throw TopOptError(message: "FixedMemoryBridge runs no carve")
    }
    func performanceThreads() -> Int { 1 }
    func memoryEstimateGB(jobPath: String) -> Double? {
        Thread.sleep(forTimeInterval: pause)
        return gb
    }
    func runState(runsDir: String, run: String) -> CarveRunState { .none }
}

/// RED CONTROL only: a build with no carve in the app (the app itself has none since step 15 landed, and never shows a
/// "comes later" line: #362, 12-12). Its runs fail with a test-only message.
final class CarveBridgeNotLanded: CarveBridge, @unchecked Sendable {
    var landed: Bool { false }
    func runCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                     onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        throw TopOptError(message: "test stand-in: no carve in this build")
    }
    func resumeCarveJob(_ a: CarveBridgeArgs, onRound: @escaping (Int) -> Void,
                        onFrame: @escaping (CarveBridgeFrameInfo) -> Void, cancel: UnsafePointer<Bool>) throws -> CarveBridgeResult {
        throw TopOptError(message: "test stand-in: no carve in this build")
    }
    func performanceThreads() -> Int { CarveDevice.performanceCores }
    func memoryEstimateGB(jobPath: String) -> Double? { nil }
    func runState(runsDir: String, run: String) -> CarveRunState { .none }
}

// MARK: - the words of #362's 12-12 rulings (no view)

@MainActor
final class Stage7RunWordsTests: XCTestCase {
    /// No "path" on screen: it is the carve. The Exact shape option, the finished line, the Picked step only pop-up and
    /// Exact shape's (i), in his words.
    func testTheCarveIsNeverAPathOnScreen() throws {
        XCTAssertEqual(CarveRunWords.done, "Carve finished")
        XCTAssertEqual(ExactShape.allCases.map(\.title), ["On demand", "Live"], "★ his 12-12 rename")
        XCTAssertEqual(CarveRunWords.pickedStepOnlyTitle, "On demand", "★ his 12-12 rename")
        XCTAssertEqual(CarveRunWords.pickedStepOnlyText, "Not enough memory to run Live, so the shape you pick gets its final "
                       + "carve afterwards.")
        let info = try XCTUnwrap(TOSettingsHelp.entry(.exactShape)?.info)
        XCTAssertEqual(info, "For Topology Optimization. On demand: you watch a quick preview, and only the shape you pick is "
                       + "made Final, usually in about 6 minutes, up to about an hour. Live: every step is made Final while it "
                       + "runs, so any shape is ready the moment you pick it. Uses about twice the memory (about 4 GB), and "
                       + "only on a Mac.", "★ his 12-12 words, word for word")
        XCTAssertEqual(TOSettingsHelp.entry(.exactShape)?.grey, "When steps get finished")
        XCTAssertEqual(TopologySetupRow.exactShape.title, "Final shape")
        let said = [CarveRunWords.done, CarveRunWords.pickedStepOnlyTitle, CarveRunWords.pickedStepOnlyText, info,
                    CarveRunWords.newVersionTitle("v2"), CarveRunWords.newVersionText(old: "v1", new: "v2")]
            + ExactShape.allCases.map(\.title)
        for w in said { XCTAssertFalse(w.lowercased().contains("path"), "★ no \"path\" on screen: \(w)") }
    }

    /// The two placeholders are gone from the app, words and call sites: nothing says a feature comes later.
    func testNoPlaceholderIsLeftInTheApp() throws {
        let dir = FlexibleHisProject.repoRoot.appendingPathComponent("app/TopOptKit/Sources/TopOptFlows")
        let files = try FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil)
            .filter { $0.pathExtension == "swift" }
        XCTAssertGreaterThan(files.count, 50, "the app's sources are read")
        for f in files {
            let s = try String(contentsOf: f, encoding: .utf8)
            for gone in ["Coming next", "arrive with the next app update", "comes with the next engine",
                         "nextStepTitle", "nextStepText", "comingNext", "CarveBridgeNotLanded"] {
                XCTAssertFalse(s.contains(gone), "★ \(f.lastPathComponent) still has \"\(gone)\"")
            }
        }
        let screen = try String(contentsOf: dir.appendingPathComponent("CarveRunScreen.swift"), encoding: .utf8)
        // ★ step 21 wires both (never a placeholder): Try another start runs the real start, and Pick opens the Results page,
        // with no Pick button at all where there is no Results page to open
        XCTAssertTrue(screen.contains("onTryAnotherStart: { run.tryAnotherStart() }"), "★ step 21: the real Try another start")
        XCTAssertTrue(screen.contains("onPick: onOpenResults.map { open in { _, _ in open() } }"),
                      "★ step 21: Pick opens Results, and is absent without one")
    }
}

// MARK: - the job JSON (no view)

@MainActor
final class Stage7RunJobTests: XCTestCase {
    override func tearDown() {
        CarveSettings.softFloorInThisBuild = true   // this build's engine runs it (stage 7 step 10c from the job)
        CarveJob.coarsePreviewInThisBuild = false
        super.tearDown()
    }

    /// A design box around the 10 mm cube (the soft floor reads its faces).
    private static let box = TopOptKit.DesignBoxSpec(min: SIMD3(-2, -2, 0), max: SIMD3(12, 12, 12))

    /// `box`: the project has a design box (a fresh project has none until the design box tool is opened).
    private func request(_ q: RunQuality = .fast, margin: Double = SafetyMargin.defaultValue, box: Bool = false) -> RunRequest {
        var r = RunRequest(modelPath: Step18Fixtures.cubeSTL.path, material: "PLA", materialsPath: Step18Fixtures.materialsPath,
                           rulesPath: Step18Fixtures.rulesPath, resolution: q.resolution, projectName: "Cube",
                           anchorFaceIDs: [1], loadGroups: [TopOptKit.LoadGroupSpec(faceIDs: [2], force: SIMD3(0, 0, -10))],
                           designBox: box ? Self.box : nil)
        r.safetyMargin = margin
        r.redesign = StrengthenRoute.redesignValue   // an old record's Strengthen: never reaches a carve job
        r.generative = true
        return r
    }

    private func job(_ s: CarveSettings, _ q: RunQuality = .fast, margin: Double = SafetyMargin.defaultValue,
                     box: Bool = false) throws -> [String: Any] {
        try CarveJob.job(request(q, margin: margin, box: box), settings: s, run: "run-a")
    }

    /// Every Setup setting to its B2 key, in B2's spellings (Topology Optimization's defaults).
    func testTopologyOptimizationDefaultsAreAPickPreview() throws {
        let j = try job(CarveSettings())
        XCTAssertEqual(j["mode"] as? String, "carve_path")
        XCTAssertEqual(j["resolution"] as? Int, 64, "★ the chosen Quality's grid (step 12b's coarse preview waits for its engine)")
        let c = try XCTUnwrap(j["carve"] as? [String: Any])
        XCTAssertEqual(c["run"] as? String, "run-a")
        XCTAssertEqual(c["role"] as? String, "preview", "★ a Topology Optimization path is the preview")
        XCTAssertEqual(c["process"] as? String, "topology_optimization")
        XCTAssertEqual(c["exact"] as? String, "pick")
        XCTAssertEqual(c["check_frames"] as? String, "step_ends")
        XCTAssertNil(c["starts"], "★ starts: Generative Design only")
        XCTAssertNil(c["start_seeds"])
        XCTAssertNil(c["soft_floor"], "★ Off: no key")
        XCTAssertNil(c["resolution_fallback"])
        let plsm = try XCTUnwrap(j["plsm"] as? [String: Any])
        XCTAssertEqual(plsm["push_smooth_mm"] as? Double, 8, "★ Member size Bold: 8 mm")
        XCTAssertEqual(plsm["enabled"] as? Bool, true)
        let loads = try XCTUnwrap(j["loads"] as? [String: Any])
        XCTAssertNil(loads["redesign"], "★ the old Strengthen never reaches a carve job")
        XCTAssertNil(loads["generative"], "★ nor the old Generative")
        XCTAssertNil(j["finish"], "★ the Finish section waits for the pick's carve_finish")
        XCTAssertNil(j["lattice"])
    }

    func testEachTopologyOptimizationSettingReachesItsKey() throws {
        let s = CarveSettings(process: .topologyOptimization, starts: 5, memberSize: .fine, roundTubes: true,
                              fullCheck: .everyFrame, exactShape: .wholePathAlongside, softFloor: true, roundedEdges: .off)
        let j = try job(s, .balanced, margin: 2.0, box: true)
        let c = try XCTUnwrap(j["carve"] as? [String: Any])
        XCTAssertNotNil(j["design_box"], "the project's design box is in the job")
        XCTAssertEqual(c["exact"] as? String, "alongside", "★ Live (the saved key stays)")
        XCTAssertEqual(c["check_frames"] as? String, "every_frame", "★ Every frame")
        XCTAssertEqual((j["plsm"] as? [String: Any])?["push_smooth_mm"] as? Double, 4, "★ Member size Fine: 4 mm")
        XCTAssertEqual(j["resolution"] as? Int, 96, "★ Balanced's grid")
        XCTAssertEqual((j["loads"] as? [String: Any])?["safety_margin"] as? Double, 2.0, "★ the Safety margin: loads.safety_margin")
        XCTAssertNil(c["starts"], "★ Starts to try is Generative Design's only")
        XCTAssertEqual(c["soft_floor"] as? Bool, true, "★ Soft floor On: carve.soft_floor (this build's engine runs it)")
        XCTAssertNil(j["finish"], "★ Round tube members and Rounded edges are the finish's, never the run's")
        let noBox = try job(s, .balanced, margin: 2.0)
        XCTAssertNil(noBox["design_box"], "a fresh project: no design box in the job")
        XCTAssertNil((noBox["carve"] as? [String: Any])?["soft_floor"],
                     "★ Soft floor On with no design box: never sent (it reads the box's faces; the engine refuses it without one)")
        CarveSettings.softFloorInThisBuild = false
        XCTAssertNil(((try job(s, box: true))["carve"] as? [String: Any])?["soft_floor"],
                     "★ … never sent by a build whose engine refuses it")
    }

    func testGenerativeDesignIsAFinalWithItsStartsAndSeeds() throws {
        CarveSettings.softFloorInThisBuild = true
        let s = CarveSettings(process: .generativeDesign, starts: 4, exactShape: .wholePathAlongside, softFloor: true)
        let j = try job(s, .fine)
        let c = try XCTUnwrap(j["carve"] as? [String: Any])
        XCTAssertEqual(c["process"] as? String, "generative_design")
        XCTAssertEqual(c["role"] as? String, "final", "★ Generative Design is final as it goes")
        XCTAssertEqual(c["starts"] as? Int, 4)
        XCTAssertEqual(c["start_seeds"] as? [Int], [0, 1, 2, 3], "★ seed 0 is the main blob")
        XCTAssertNil(c["exact"], "★ Exact shape is Topology Optimization's only")
        XCTAssertNil(c["soft_floor"], "★ Soft floor is Topology Optimization's only")
        XCTAssertEqual(j["resolution"] as? Int, 128)
        // "Try another start": one more start, one seed above the highest
        let more = try CarveJob.job(request(), settings: s, run: "run-b", seeds: [4])
        XCTAssertEqual((more["carve"] as? [String: Any])?["start_seeds"] as? [Int], [4])
        XCTAssertEqual((more["carve"] as? [String: Any])?["starts"] as? Int, 1)
    }

    /// Step 12b's coarse preview, once its engine runs it: the chosen Quality's ÷ 1.42 with the fallback to its own.
    func testTheCoarsePreviewWaitsForItsEngine() throws {
        XCTAssertEqual([64, 96, 128].map(CarveJob.coarsePreview), [45, 68, 90], "B2's preview grids")
        CarveJob.coarsePreviewInThisBuild = true
        let j = try job(CarveSettings(), .balanced)
        XCTAssertEqual(j["resolution"] as? Int, 68)
        XCTAssertEqual((j["carve"] as? [String: Any])?["resolution_fallback"] as? Int, 96)
        let gd = try job(CarveSettings(process: .generativeDesign), .balanced)
        XCTAssertEqual(gd["resolution"] as? Int, 96, "a final runs on the chosen grid")
    }

    /// The same settings send the same bytes.
    func testTheSameSettingsSendTheSameBytes() throws {
        let a = try CarveJob.jobJSON(request(), settings: CarveSettings(), run: "run-a")
        let b = try CarveJob.jobJSON(request(), settings: CarveSettings(), run: "run-a")
        XCTAssertEqual(a, b)
    }

    // MARK: the setup fingerprint

    /// B2's scope: loads (the Safety margin too), plsm (Member size), the process and the soft floor change it; starts,
    /// seeds, Full strength check, Exact shape, Quality and the Finish section never do.
    func testTheFingerprintCoversTheSetupOnly() throws {
        CarveSettings.softFloorInThisBuild = true
        let base = CarveSettings()
        let f0 = try XCTUnwrap(CarveSetupFingerprint.of(request(), settings: base))
        func fp(_ s: CarveSettings, _ q: RunQuality = .fast, margin: Double = SafetyMargin.defaultValue) -> String? {
            CarveSetupFingerprint.of(request(q, margin: margin), settings: s)
        }
        var s = base
        s.exactShape = .wholePathAlongside; XCTAssertEqual(fp(s), f0, "★ Exact shape: outside")
        s.fullCheck = .everyFrame; XCTAssertEqual(fp(s), f0, "★ Full strength check: outside")
        s.roundTubes = true; XCTAssertEqual(fp(s), f0, "★ Round tube members (Finish): outside")
        s.roundedEdges = .everyWall; XCTAssertEqual(fp(s), f0, "★ Rounded edges (Finish): outside")
        XCTAssertEqual(fp(s, .fine), f0, "★ Quality (the resolution): outside")
        var g = CarveSettings(process: .generativeDesign, starts: 2)
        let g0 = fp(g)
        g.starts = 5; XCTAssertEqual(fp(g), g0, "★ Starts to try (and the seeds): outside")
        XCTAssertNotEqual(g0, f0, "★ the process: inside")
        var m = base; m.memberSize = .fine
        XCTAssertNotEqual(fp(m), f0, "★ Member size (plsm.push_smooth_mm): inside")
        var sf = base; sf.softFloor = true
        XCTAssertEqual(fp(sf), f0, "★ Soft floor with no design box: never sent, so outside")
        XCTAssertNotEqual(CarveSetupFingerprint.of(request(box: true), settings: sf),
                          CarveSetupFingerprint.of(request(box: true), settings: base), "★ Soft floor (with a design box): inside")
        XCTAssertNotEqual(fp(base, margin: 2.0), f0, "★ the Safety margin (loads): inside")
        var r = request(); r = RunRequest(modelPath: r.modelPath, material: r.material, materialsPath: r.materialsPath,
                                          rulesPath: r.rulesPath, resolution: r.resolution, projectName: r.projectName,
                                          anchorFaceIDs: [1], loadGroups: [TopOptKit.LoadGroupSpec(faceIDs: [2], force: SIMD3(0, 0, -20))])
        XCTAssertNotEqual(CarveSetupFingerprint.of(r, settings: base), f0, "★ a load: inside")
    }
}

// MARK: - cancel and resume, against the stand-in bridge

@MainActor
final class Stage7RunCancelResumeTests: XCTestCase {
    private var root: URL!
    private var store: ProjectStore!

    override func setUpWithError() throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("stage7-run-\(UUID().uuidString)")
        store = ProjectStore(rootDir: root)
        CarveResumeRecords.defaults = UserDefaults(suiteName: "stage7-run-\(UUID().uuidString)")!
        CarveRunCenter.shared.reset()
        AppPopups.shared.close()
        FlexibleSaid.recording = true
        AppPopups.recorded = []
    }
    override func tearDownWithError() throws {
        FlexibleSaid.recording = false
        CarveRunCenter.shared.reset()   // ★ test-only: cancels a run still going and forgets them all
        AppPopups.shared.close()        // ★ the flake: "Picking up where it stopped" stayed up over the next screen
        CarveResumeRecords.defaults = .standard
        try? FileManager.default.removeItem(at: root)
    }

    /// ★ #362 12-12: a failed carve opens release 29's centred failure pop-up (the approved catalogue's words), and the line
    /// under the frame says its title; the engine's own text is only behind the pop-up's (i). The Mac (the worker's error
    /// event and its block), the iPad (the engine's text, named as release 29 names it), and the app's own words as before.
    func testAFailedCarveSaysReleaseTwentyNinesPopUpNeverTheRawLog() throws {
        let id = try Step18Fixtures.version(store)
        let fs = CarveFrameStore(projectID: id, store: store)
        let raw = "[carve] the start's check refused: x\ntopopt-cli: carve_path: carve job: run run-a made no result: x"
        // ── the Mac: the worker's error event (a CLI that wrote no report: the worker's stopped_unexpectedly block)
        let ev: [String: Any] = ["type": "error", "returncode": 1, "message": raw, "code": "stopped_unexpectedly",
                                 "failure": ["code": "stopped_unexpectedly", "title": "Run it once more",
                                             "cause": "The run stopped before it could report why.",
                                             "fix": "Run it again; if it stops again, send us the report.",
                                             "show_me": false, "detail": "topopt-cli exited with code 1\n\n" + raw]]
        let end = CarveRunEnd.workerError(ev)
        XCTAssertEqual(end.message, raw, "RED CONTROL: the event's message is the raw log (today's line under the frame)")
        let mac = CarveRun(job: Step18Fixtures.job(id), versionLabel: "v3", projectExact: .pickedStepOnly, store: fs)
        mac.finish(end)
        XCTAssertEqual(mac.statusLine, "Run it once more", "★ the pop-up's title, never the raw log")
        XCTAssertEqual(AppPopups.recorded.last?.title, "Run it once more", "★ release 29's centred pop-up opened by itself")
        XCTAssertEqual(AppPopups.recorded.last?.text, "The run stopped before it could report why.\n\nTry this: Run it again; "
                       + "if it stops again, send us the report.")
        XCTAssertTrue(AppPopups.shared.why?.text.contains(raw) == true, "★ the engine's words only behind its (i)")
        AppPopups.shared.close()
        // ── the iPad: the bridge refuses (the engine's text only): named as release 29's iPad run names it
        let ipad = CarveRunCenter.shared.start(Step18Fixtures.job(id, run: "run-f"), versionLabel: "v3",
                                               exact: .pickedStepOnly, runner: BridgeCarveRunner(bridge: CarveBridgeNotLanded()),
                                               store: fs)
        Step18Fixtures.waitUntil(10) { ipad.phase != .running }
        XCTAssertEqual(ipad.statusLine, "Send us the report", "★ the catalogue's words for an engine text it does not name")
        XCTAssertEqual(AppPopups.recorded.last?.title, "Send us the report")
        XCTAssertFalse(ipad.statusLine.contains("test stand-in"), "★ no engine text on the screen")
        AppPopups.shared.close()
        // ── the app's own words (the Mac not answering: no block) stay as they were
        let off = CarveRun(job: Step18Fixtures.job(id), versionLabel: "v3", projectExact: .pickedStepOnly, store: fs)
        off.fail(RemoteRunError(RemoteRun.workerUnreachableMessage))
        XCTAssertEqual(off.statusLine, RemoteRun.workerUnreachableMessage)
    }

    /// Progress counts rounds; every frame lands in the version and on the bar; the run ends done; the record goes.
    func testARunInTheAppCountsRoundsAndFillsTheBar() throws {
        let id = try Step18Fixtures.version(store)
        let fs = CarveFrameStore(projectID: id, store: store)
        let bridge = StandInCarveBridge(total: 6)
        let run = CarveRunCenter.shared.start(Step18Fixtures.job(id), versionLabel: "v3", exact: .pickedStepOnly,
                                              runner: BridgeCarveRunner(bridge: bridge), store: fs)
        XCTAssertTrue(CarveRunCenter.shared.isRunning(id))
        XCTAssertEqual(CarveResumeRecords.all().map(\.run), ["run-standin"], "★ remembered while it runs in the app")
        Step18Fixtures.waitUntil(10) { run.phase != .running }
        XCTAssertEqual(run.phase, .done)
        XCTAssertEqual(run.round, 30, "★ progress counts rounds: the last frame's round")
        XCTAssertEqual(run.frameCount, 6, "every frame on the bar")
        XCTAssertNotNil(run.image, "★ the latest frame on screen, meshed by the engine")
        XCTAssertNotNil(run.firstFrameSeconds)
        XCTAssertEqual(run.bar?.path.frames.count, 6)
        XCTAssertEqual(run.bar?.exact, .pickedStepOnly, "★ before any final: the project's saved Exact shape")
        XCTAssertEqual(run.threadsUsed, 4)
        XCTAssertEqual(try fs.frames(CarveRunStart(run: "run-standin", seed: 0)).frames.count, 6, "kept in the version")
        XCTAssertTrue(CarveResumeRecords.all().isEmpty, "★ a run that ended is forgotten")
        XCTAssertEqual(run.statusLine, CarveRunWords.done)
    }

    /// Cancel keeps every frame made so far. RED CONTROL: the run left alone makes all of them.
    func testCancelKeepsEveryFrameMadeSoFar() throws {
        let id = try Step18Fixtures.version(store)
        let fs = CarveFrameStore(projectID: id, store: store)
        let bridge = StandInCarveBridge(total: 40, delay: 0.08)
        let run = CarveRunCenter.shared.start(Step18Fixtures.job(id), versionLabel: "v3", exact: .wholePathAlongside,
                                              runner: BridgeCarveRunner(bridge: bridge), store: fs)
        Step18Fixtures.waitUntil(10) { run.frameCount >= 3 }
        XCTAssertEqual(run.bar?.exact, .wholePathAlongside, "★ before any final, while it runs: the project's saved Exact shape")
        run.cancel()
        Step18Fixtures.waitUntil(10) { run.phase != .running }
        XCTAssertEqual(run.phase, .cancelled, "★ cancelled")
        let kept = try fs.frames(CarveRunStart(run: "run-standin", seed: 0)).frames.count
        XCTAssertGreaterThanOrEqual(kept, 3, "★ every frame made so far is kept")
        XCTAssertLessThan(kept, 40, "RED CONTROL: it stopped early")
        XCTAssertEqual(run.frameCount, kept, "the bar holds them all")
        XCTAssertEqual(run.statusLine, CarveRunWords.cancelled)
        XCTAssertTrue(CarveResumeRecords.all().isEmpty, "a cancelled run is never picked up")
        XCTAssertEqual(run.bar?.exact, .pickedStepOnly,
                       "★ #362's round 5: it ended with no final, so a pick redoes the step (never a bar waiting for none)")
    }

    /// iOS stopped the app mid-run: the next open picks it up from its last step end, says so in a centred pop-up, and the
    /// frames run on from where they were. A run that ended is never picked up.
    func testAStoppedRunIsPickedUpWhereItStopped() throws {
        let id = try Step18Fixtures.version(store)
        let fs = CarveFrameStore(projectID: id, store: store)
        let bridge = StandInCarveBridge(total: 6, stopAfter: 3)
        let first = CarveRunCenter.shared.start(Step18Fixtures.job(id), versionLabel: "v3", exact: .pickedStepOnly,
                                                runner: BridgeCarveRunner(bridge: bridge), store: fs)
        Step18Fixtures.waitUntil(10) { first.phase != .running }
        XCTAssertEqual(first.phase, .stopped, "iOS stopped it")
        XCTAssertEqual(CarveResumeRecords.all().count, 1, "★ remembered for the next open")
        // RED CONTROL: a bridge that says the run ended picks nothing up
        let ended = StandInCarveBridge(); ended.state = .done
        CarveRunCenter.shared.reset()
        XCTAssertTrue(CarveRunCenter.shared.pickUpStopped(bridge: ended, announce: true, projects: store).isEmpty, "RED CONTROL: nothing")
        XCTAssertTrue(CarveResumeRecords.all().isEmpty, "… and the record of an ended run goes")
        // the stopped one, again
        CarveResumeRecords.add(.init(job: Step18Fixtures.job(id), versionLabel: "v3", exact: .pickedStepOnly))
        let picked = CarveRunCenter.shared.pickUpStopped(bridge: bridge, announce: true, projects: store)
        XCTAssertEqual(picked.count, 1, "★ picked up")
        XCTAssertEqual(AppPopups.recorded.last?.title, CarveRunWords.pickUpTitle, "★ said in a centred pop-up")
        XCTAssertEqual(AppPopups.recorded.last?.title, "Picking up where it stopped")
        let r = try XCTUnwrap(picked.first)
        Step18Fixtures.waitUntil(10) { r.phase != .running }
        XCTAssertEqual(r.phase, .done)
        XCTAssertTrue(r.resumed, "★ resumed, not started again")
        XCTAssertEqual(bridge.resumedFrom, 3, "★ from its last step end")
        XCTAssertEqual(try fs.frames(CarveRunStart(run: "run-standin", seed: 0)).frames.count, 6,
                       "★ the frames carry on from where they were (none made twice)")
        XCTAssertTrue(CarveResumeRecords.all().isEmpty)
    }

    /// The iPad's room: Balanced and Fine offered only when they fit; the bridge's estimate wins over the app's rule.
    func testTheIPadOffersOnlyWhatFitsItsMemory() throws {
        XCTAssertEqual(CarveRunFlow.offeredQualities(onDevice: false, availableGB: 1), RunQuality.allCases, "a Mac: all")
        XCTAssertEqual(CarveRunFlow.offeredQualities(onDevice: true, availableGB: 3), [.fast], "★ 3 GB: Fast only")
        XCTAssertEqual(CarveRunFlow.offeredQualities(onDevice: true, availableGB: 8), [.fast, .balanced])
        XCTAssertEqual(CarveRunFlow.offeredQualities(onDevice: true, availableGB: nil), RunQuality.allCases)
        XCTAssertEqual(CarveDevice.estimateGB(resolution: 64), 2.5, accuracy: 1e-9,
                       "★ a cube-shaped grid at Fast: 0.25 GB + 9 KB a cube (the engine's rule, 12-12)")
        XCTAssertFalse(CarveDevice.fits(needGB: 2.1, availableGB: 1.5))
        let id = try Step18Fixtures.version(store)
        let fs = CarveFrameStore(projectID: id, store: store)
        XCTAssertEqual(CarveRunFlow.memoryNeedGB(Step18Fixtures.job(id), bridge: StandInCarveBridge()), 1.0,
                       "★ the bridge's own estimate of the job")
        XCTAssertFalse(FileManager.default.fileExists(atPath: BridgeCarveRunner.jobDir(fs, run: Step18Fixtures.job(id).run).path),
                       "★ the check before Run writes nothing beside the version (a refused Run leaves nothing behind)")
        XCTAssertEqual(CarveRunFlow.memoryNeedGB(Step18Fixtures.job(id), bridge: CarveBridgeNotLanded()), 2.5,
                       accuracy: 1e-9, "no bridge: the cube-shaped figure at the job's 64")
        XCTAssertGreaterThan(CarveDevice.performanceCores, 0)
        XCTAssertFalse(CarveBridgeNotLanded().landed, "RED CONTROL: no carve in the app")
        XCTAssertTrue(CarveBridges.current is TopOptCarveBridge, "★ step 15 landed: the app's bridge is the real one")
        XCTAssertTrue(CarveBridges.current.landed, "★ … so this device runs the carve itself")
        XCTAssertEqual(CarveBridges.current.performanceThreads(), TopOptKit.carvePerformanceThreads())
        XCTAssertGreaterThan(CarveBridges.current.performanceThreads(), 0, "★ the performance cores")
    }

    /// ★ #362 12-12: the Quality list on this iPad uses the part's own grid once the bridge has worked it out (off the main
    /// thread, kept per part, design box and settings); the cube-shaped figure until then.
    private func cubeRequest() -> RunRequest {
        RunRequest(modelPath: Step18Fixtures.cubeSTL.path, material: "PLA", materialsPath: Step18Fixtures.materialsPath,
                   rulesPath: Step18Fixtures.rulesPath, resolution: 64, projectName: "Cube", anchorFaceIDs: [1],
                   loadGroups: [TopOptKit.LoadGroupSpec(faceIDs: [2], force: SIMD3(0, 0, -10))])
    }

    /// ★ The review of 2eff3d8f (n3): the job reaches the engine whole (its resolution, the part linked beside it) — the
    /// real bridge on the 10 mm cube at Fast: a 64x64x64 grid, 0.25 GB + 9 KB a cube = 2.5 GB.
    func testTheRealBridgeWorksTheCubeOut() throws {
        let gb = try XCTUnwrap(CarveQualityMemory.estimate(cubeRequest(), quality: .fast, settings: CarveSettings(),
                                                           bridge: TopOptCarveBridge()), "the real bridge gives a figure")
        XCTAssertEqual(gb, 2.5, accuracy: 1e-9, "★ the cube at Fast: 64x64x64 cubes")
    }

    /// ★ The review of 2eff3d8f (n3): a part or design-box change while the figures are worked out — only the new
    /// figures are kept, the old work's late figures are dropped.
    func testAKeyChangeMidwayKeepsOnlyTheNewFigures() async throws {
        let m = CarveQualityMemory()
        m.refresh(key: "A", request: cubeRequest(), settings: CarveSettings(), bridge: FixedMemoryBridge(1.0, pause: 0.4))
        let got = expectation(description: "B's figures")
        m.refresh(key: "B", request: cubeRequest(), settings: CarveSettings(), bridge: FixedMemoryBridge(3.0)) { _ in
            got.fulfill()
        }
        await fulfillment(of: [got], timeout: 60)
        try await Task.sleep(nanoseconds: 1_600_000_000)   // A's work has ended by now
        XCTAssertEqual(m.key, "B")
        XCTAssertEqual(m.needGB(.fine), 3.0, accuracy: 1e-9, "★ A's late figures are dropped")
        XCTAssertNil(m.figure(key: "A", quality: .fine))
        XCTAssertEqual(m.figure(key: "B", quality: .fine), 3.0)
    }

    func testTheQualityListUsesThePartsOwnGrid() async throws {
        let m = CarveQualityMemory()
        let r = cubeRequest()
        XCTAssertEqual(m.needGB(.balanced), CarveDevice.estimateGB(resolution: 96), accuracy: 1e-9, "★ until ready: cube-shaped")
        XCTAssertEqual(CarveRunFlow.offeredQualities(onDevice: true, availableGB: 6, needGB: m.needGB), [.fast],
                       "6 GB, cube-shaped figures (7.8 at Balanced): Fast only")
        let got = expectation(description: "the part's own figures")
        m.refresh(key: "cube|box|settings", request: r, settings: CarveSettings(), bridge: StandInCarveBridge()) { _ in
            got.fulfill()
        }
        await fulfillment(of: [got], timeout: 60)
        XCTAssertEqual(m.figures.count, RunQuality.allCases.count, "★ one figure per Quality, from the bridge")
        XCTAssertEqual(m.needGB(.fine), 1.0, accuracy: 1e-9, "★ the bridge's figure for this part")
        XCTAssertEqual(CarveRunFlow.offeredQualities(onDevice: true, availableGB: 6, needGB: m.needGB), RunQuality.allCases,
                       "★ the same 6 GB: every Quality fits this part")
        m.refresh(key: "cube|box|settings", request: r, settings: CarveSettings(), bridge: StandInCarveBridge())
        XCTAssertEqual(m.figures.count, RunQuality.allCases.count, "★ the same key: kept, not worked out again")
        m.refresh(key: "cube|other box|settings", request: r, settings: CarveSettings(), bridge: StandInCarveBridge())
        XCTAssertTrue(m.figures.isEmpty, "★ a new design box: worked out again (cube-shaped meanwhile)")
    }
}

// MARK: - versioning (his 12-08 correction)

@MainActor
final class Stage7RunVersioningTests: XCTestCase {
    private var root: URL!
    private var store: ProjectStore!
    private let fm = FileManager.default

    override func setUpWithError() throws {
        root = fm.temporaryDirectory.appendingPathComponent("stage7-versions-\(UUID().uuidString)", isDirectory: true)
        store = ProjectStore(rootDir: root)
        AppModel.controlEditsInPlace = false
        CarveRunCenter.shared.reset()
        CarveResumeRecords.defaults = UserDefaults(suiteName: "stage7-versions-\(UUID().uuidString)")!
        FlexibleSaid.recording = true
        AppPopups.recorded = []
    }
    override func tearDownWithError() throws {
        FlexibleSaid.recording = false
        CarveRunCenter.shared.reset()
        AppPopups.shared.close()   // "Now on v2" stays up otherwise
        CarveResumeRecords.defaults = .standard
        if let root { try? fm.removeItem(at: root) }
    }

    /// v1 of a cube with a carve run in its version (no old result), opened.
    private func carvedCube() throws -> (AppModel, ProjectModel, UUID) {
        let src = root.appendingPathComponent("import", isDirectory: true)
        try fm.createDirectory(at: src, withIntermediateDirectories: true)
        let model = src.appendingPathComponent("cube.stl")
        try fm.copyItem(at: Step18Fixtures.cubeSTL, to: model)
        var force = ForceModel()
        force.setGravity(direction: SIMD3(0, 0, -1))
        let snap = ProjectSnapshot(id: UUID(), name: "Cube", material: "PLA", process: .fdm, modelFileName: "model.stl",
                                   originalFileName: "cube.stl", savedAt: Date(timeIntervalSince1970: 100),
                                   selection: SelectionModel(), force: force, quality: .fast)
        try store.save(snap, modelSource: model)
        try fm.removeItem(at: src)
        let app = AppModel(materialsPath: Step18Fixtures.materialsPath, rulesPath: Step18Fixtures.rulesPath, store: store)
        app.loadMaterials()
        app.library.refresh()
        try app.library.group(projectName: nil, partIDs: nil)
        app.open(try XCTUnwrap(app.recentProjects.first { $0.id == snap.id }))
        let p = try XCTUnwrap(app.project)
        // its run: the setup it ran with, and its frames in the version
        p.carveSetup = try XCTUnwrap(CarveSetupFingerprint.of(try XCTUnwrap(app.makeRunRequest(lattice: false)),
                                                               settings: p.carve))
        let dir = root.appendingPathComponent("worker/run-a", isDirectory: true)
        try fm.createDirectory(at: dir.appendingPathComponent("start0"), withIntermediateDirectories: true)
        try Step18Fixtures.frames(2).write(to: dir.appendingPathComponent("start0/frames.bin"))
        try Step18Fixtures.runJSON("run-a").write(to: dir.appendingPathComponent("run.json"))
        try CarveFrameStore(projectID: p.id, store: store).save(run: "run-a", from: dir, store: store)
        app.persistCurrentProject()
        return (app, p, snap.id)
    }

    /// A Finish edit (and Exact shape, Full strength check, Quality) stays on the version; a fingerprinted edit (Member size)
    /// makes v2 with a clear timeline, named in a centred note; v1 keeps its frames. RED CONTROL: edits in place.
    func testAFingerprintedEditMakesANewVersionAndAFinishEditNever() throws {
        let (app, p, v1) = try carvedCube()
        p.carve.roundedEdges = .everyWall
        p.carve.roundTubes = true
        p.carve.exactShape = .wholePathAlongside
        p.carve.fullCheck = .everyFrame
        p.quality = .balanced
        XCTAssertNil(app.moveToNextVersionIfCarveSetupChanged(p), "★ the Finish section and the rest: the same version")
        XCTAssertEqual(p.id, v1)
        p.carve.memberSize = .fine
        AppModel.controlEditsInPlace = true
        XCTAssertNil(app.moveToNextVersionIfCarveSetupChanged(p), "RED CONTROL: edits in place")
        AppModel.controlEditsInPlace = false
        let made = try XCTUnwrap(app.moveToNextVersionIfCarveSetupChanged(p), "★ Member size is in the fingerprint: a new version")
        XCTAssertEqual(p.id, made.id, "★ the workspace is on it")
        XCTAssertNotEqual(p.id, v1)
        XCTAssertEqual(app.library.version(p.id).map { "v\($0.number)" }, "v2", "★ v2, the next number")
        XCTAssertEqual(AppPopups.recorded.last?.title, "Now on v2", "★ named in a centred note")
        XCTAssertEqual(AppPopups.recorded.last?.text, CarveRunWords.newVersionText(old: "v1", new: "v2"))
        XCTAssertEqual(AppPopups.recorded.last?.info, true, "★ #362 12-12: the app's info card (its (i) icon), not the warning")
        XCTAssertTrue(CarveFrameStore(projectID: p.id, store: store).runs().isEmpty, "★ the new version: a clear timeline")
        XCTAssertEqual(CarveFrameStore(projectID: v1, store: store).runs(), ["run-a"], "★ the old one keeps its frames")
        XCTAssertNil(p.carveSetup, "the new version has not run")
        XCTAssertNil(store.snapshot(id: p.id)?.carveSetup, "… nor does its file say so")
        XCTAssertNotNil(store.snapshot(id: v1)?.carveSetup, "v1 keeps the setup its run was made with")
        XCTAssertEqual(store.snapshot(id: p.id)?.carve?.memberSize, .fine, "★ the edit is v2's")
        XCTAssertNil(app.moveToNextVersionIfCarveSetupChanged(p), "a version with no run takes its edits")
    }

    /// A load edit (the Safety margin) while the run is in progress: the new version, and the old run keeps going on its own
    /// setup, into its own folder.
    func testALoadEditDuringARunLeavesTheOldRunGoing() throws {
        let (app, p, v1) = try carvedCube()
        let bridge = StandInCarveBridge(total: 400, delay: 0.05)
        let old = CarveRunCenter.shared.start(Step18Fixtures.job(v1, run: "run-b"), versionLabel: "v1", exact: .pickedStepOnly,
                                              runner: BridgeCarveRunner(bridge: bridge),
                                              store: CarveFrameStore(projectID: v1, store: store))
        Step18Fixtures.waitUntil(10) { old.frameCount >= 1 }
        _ = p.force.setSafetyMargin(2.0)
        let made = try XCTUnwrap(app.moveToNextVersionIfCarveSetupChanged(p), "★ a load edit: a new version")
        XCTAssertEqual(p.id, made.id)
        XCTAssertTrue(CarveRunCenter.shared.isRunning(v1), "★ the old version keeps running")
        XCTAssertFalse(CarveRunCenter.shared.isRunning(p.id), "the new one starts with none")
        XCTAssertEqual(old.store.runsDir, CarveFrameStore(projectID: v1, store: store).runsDir, "★ into its own folder")
        let before = old.frameCount
        Step18Fixtures.waitUntil(5) { old.frameCount > before }
        XCTAssertGreaterThan(old.frameCount, before, "★ … still making frames on its own setup")
        old.cancel()
        Step18Fixtures.waitUntil(10) { old.phase != .running }
    }
}

// MARK: - the Setup rows (step 16 follow-ups) and old projects

final class Stage7SetupFollowUpTests: XCTestCase {
    override func tearDown() { CarveSettings.softFloorInThisBuild = true; super.tearDown() }  // this build's engine runs it

    func testSoftFloorAndTheFinishSection() {
        XCTAssertEqual(TopologySetupRow.softFloor.title, "Soft floor")
        XCTAssertEqual(TopologySetupRow.roundedEdges.title, "Rounded edges")
        XCTAssertEqual(TOSettingsHelp.entry(.softFloor)?.grey, "Keeps plastic off box walls")
        XCTAssertEqual(TOSettingsHelp.entry(.roundedEdges)?.grey, "Curves where it meets box")
        XCTAssertFalse(TOSettingsHelp.entry(.softFloor)?.info.contains("twice as long") ?? true,
                       "★ his 12-12 \"agreed\": its (i) no longer gives a time")
        XCTAssertTrue(TOSettingsHelp.entry(.softFloor)?.info.contains("Your kept parts still reach the walls they sit on.") == true)
        XCTAssertFalse(TOSettingsHelp.entry(.softFloor)?.info.contains(TOSettingsHelp.softFloorComing) ?? true,
                       "★ this build's engine runs it: its (i) says nothing about when it comes")
        CarveSettings.softFloorInThisBuild = false
        XCTAssertTrue(TOSettingsHelp.entry(.softFloor)?.info.hasSuffix(TOSettingsHelp.softFloorComing) == true,
                      "★ a build whose engine refuses it: its (i) says when it comes")
        CarveSettings.softFloorInThisBuild = true
        XCTAssertEqual(RoundedEdges.allCases.map(\.title), ["Floor only", "Every wall", "Off"])
        XCTAssertEqual(RoundedEdges.allCases.map(\.rawValue), ["floor", "walls", "off"], "B2's finish.round_box")
        let d = CarveSettings()
        XCTAssertFalse(d.softFloor, "★ Soft floor: Off")
        XCTAssertEqual(d.roundedEdges, .floorOnly, "★ Rounded edges: Floor only")
        XCTAssertTrue(TopologySetupRow.page(process: .topologyOptimization).contains(.softFloor))
        XCTAssertFalse(TopologySetupRow.page(process: .generativeDesign).contains(.softFloor), "★ Topology Optimization only")
        for p in DesignProcess.allCases {
            let page = TopologySetupRow.page(process: p)
            XCTAssertEqual(Array(page.suffix(2)), [.roundTubes, .roundedEdges], "★ the Finish section is last, for \(p.title)")
        }
        XCTAssertFalse(TopologySetupRow.allCases.map(\.title).contains { $0.lowercased().contains("thickness") },
                       "★ no minimum-thickness row (his ruling)")
        for w in ["can’t", "can't", "don’t", "don't", " not ", "cannot", "never"] {
            for r in [TopologySetupRow.softFloor, .roundedEdges] {
                XCTAssertFalse((TOSettingsHelp.entry(r)?.info ?? "").lowercased().contains(w), "★ positive words: \(r.title)")
            }
        }
    }

    /// ★ His 12-12 "agreed": the time estimate is the same with Soft floor on or off, in either process.
    func testTheTimeEstimateIsTheSameWithSoftFloorOn() {
        for inBuild in [false, true] {
            CarveSettings.softFloorInThisBuild = inBuild
            for process in [DesignProcess.topologyOptimization, .generativeDesign] {
                for on in [false, true] {
                    var s = CarveSettings(softFloor: on)
                    s.process = process
                    for q in RunQuality.allCases {
                        XCTAssertEqual(s.timeEstimate(q), q.timeEstimate, "\(q) \(process) soft floor \(on) build \(inBuild)")
                    }
                }
            }
        }
        XCTAssertNil(CarveSettings(softFloor: true).timeEstimate(.fast), "Fast, as measured")
    }

    /// ★ A project never vanishes: old carve blocks (no softFloor / roundedEdges), an unknown value, and an old file with no
    /// carveSetup decode; his defaults and no run write nothing new.
    func testOldProjectsDecodeUnchanged() throws {
        let old = try JSONDecoder().decode(CarveSettings.self, from: Data(#"{"process":"generative_design","starts":2}"#.utf8))
        XCTAssertEqual(old, CarveSettings(process: .generativeDesign, starts: 2), "★ step 16's block: the new keys default")
        let odd = try JSONDecoder().decode(CarveSettings.self, from: Data(#"{"roundedEdges":"sideways","softFloor":"yes"}"#.utf8))
        XCTAssertEqual(odd, CarveSettings(), "★ unknown values fall back alone")
        let snap = ProjectSnapshot(id: UUID(), name: "Old", material: "PLA", process: .fdm, modelFileName: "m.stl",
                                   originalFileName: "m.stl", savedAt: Date(timeIntervalSince1970: 1),
                                   selection: SelectionModel(), force: ForceModel())
        let bytes = try JSONEncoder().encode(snap)
        let raw = try XCTUnwrap(try JSONSerialization.jsonObject(with: bytes) as? [String: Any])
        XCTAssertNil(raw["carveSetup"], "★ no run: no key (the same bytes as before)")
        XCTAssertNil(raw["carve"])
        let back = try JSONDecoder().decode(ProjectSnapshot.self, from: bytes)
        XCTAssertNil(back.carveSetup)
        var ran = snap; ran.carveSetup = "0123456789abcdef"
        XCTAssertEqual(try JSONDecoder().decode(ProjectSnapshot.self, from: try JSONEncoder().encode(ran)).carveSetup,
                       "0123456789abcdef")
        var forgot = ran; forgot.forgetMadeWithBeforeStage7()
        XCTAssertNil(forgot.carveSetup, "★ a draft, a new version or a copy: a clear timeline")
        XCTAssertTrue(LibrarySettings.same(snap, ran), "★ the record is no setting: opening a version is no change")
    }
}

// MARK: - hosted: the Setup page's new rows, the running screen and its pictures, the live Mac run

@MainActor
final class Stage7RunHostedTests: XCTestCase {
    final class Said { var words: [String] = []; var flex: [String: CGRect] = [:] }

    override nonisolated func setUp() { super.setUp(); FlexibleSaid.recording = true }
    override nonisolated func tearDown() { FlexibleSaid.recording = false; super.tearDown() }

    /// Each test starts with no runs and its own memory of runs in the app.
    private func fresh() {
        CarveRunCenter.shared.reset()
        AppPopups.shared.close()   // ★ the flake: never a pop-up of an earlier test over this one's screen
        CarveResumeRecords.defaults = UserDefaults(suiteName: "stage7-hosted-\(UUID().uuidString)")!
        addTeardownBlock { @MainActor in
            CarveRunCenter.shared.reset()
            CarveResumeRecords.defaults = .standard
            AppPopups.shared.close()
        }
    }

    private func topology() throws -> (AppBuildHost, ProjectModel, Said) {
        fresh()
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        let said = Said()
        let v = WorkspacePlaceholder(model: r.app, project: p)
            .onPreferenceChange(FlexibleSaidKey.self) { said.words = $0 }
            .onPreferenceChange(FlexibleKeepOutKey.self) { said.flex = $0 }
        let h = AppBuildHost(v, size: AppBuildHost.landscape13, test: self)
        h.pump(3)
        return (h, p, said)
    }

    /// The Setup page: Soft floor in the main list (Off by default, live: this build's engine runs it), then the Finish
    /// heading with Round tube members and Rounded edges under it; Rounded edges and Soft floor by real clicks (Soft floor's
    /// click landed nowhere while the engine refused it).
    func testTheSetupPageHasSoftFloorAndTheFinishSection() throws {
        let (h, p, said) = try topology()
        try h.tap("capsuleSetup", "the capsule's Setup", settle: 1.5)
        _ = try h.onScreen("toSettingsPanel", "the Setup page's panel")
        h.pump(0.5)
        h.scrollIntoSetup("toSettingsRow-roundedEdges")   // the last rows run below the fold at 13″ landscape
        let soft = try h.onScreen("toSettingsRow-softFloor", "★ Soft floor's row")
        let finish = try h.onScreen("toSettingsFinish", "★ the Finish heading")
        let tubes = try h.onScreen("toSettingsRow-roundTubes", "★ Round tube members")
        let edges = try h.onScreen("toSettingsRow-roundedEdges", "★ Rounded edges")
        XCTAssertLessThan(soft.maxY, finish.minY + 1, "★ Soft floor is in the main list, above the Finish section")
        XCTAssertLessThan(finish.maxY, tubes.minY + 1, "★ the Finish heading is above its rows")
        XCTAssertLessThan(tubes.maxY, edges.minY + 1)
        for w in ["Soft floor", "Keeps plastic off box walls", "Finish", "Rounded edges", "Curves where it meets box",
                  "Floor only \u{2502} Every wall \u{2502} Off", "Rounded edges: Floor only", "Soft floor: Off"] {
            XCTAssertTrue(said.words.contains(w), "★ the page says “\(w)”")
        }
        let seg = try h.onScreen("toSettingsControl-roundedEdges", "Rounded edges' segments")
        h.click(CGPoint(x: seg.maxX - 14, y: seg.midY), settle: 0.8)
        XCTAssertEqual(p.carve.roundedEdges, .off, "★ Rounded edges: Off, by a real click")
        h.scrollIntoSetup("toSettingsRow-softFloor")
        let sf = try h.onScreen("toSettingsControl-softFloor", "Soft floor's segments")
        // ★ his 12-13 ruling (28 b): no design box, the row is greyed out: the click lands nowhere (the red control)
        XCTAssertFalse(p.designBox.isActive, "premise: a fresh project has no design box")
        h.click(CGPoint(x: sf.maxX - 14, y: sf.midY), settle: 0.8)
        XCTAssertFalse(p.carve.softFloor, "★ Soft floor stays Off with no design box (ruling 28 b)")
        p.designBox.enable(around: try XCTUnwrap(p.viewerMesh).bounds)
        h.pump(0.8)
        h.scrollIntoSetup("toSettingsRow-softFloor")
        let sf2 = try h.onScreen("toSettingsControl-softFloor", "Soft floor's segments, with a design box")
        h.click(CGPoint(x: sf2.maxX - 14, y: sf2.midY), settle: 0.8)
        XCTAssertTrue(p.carve.softFloor, "★ Soft floor: On, by a real click, with a design box (this build's engine runs it)")
        p.carve.softFloor = false
        p.carve.roundedEdges = .floorOnly
        try Step18Fixtures.picture(h, "setup_rows_soft_floor_and_finish.png")
    }

    /// The running screen: the run's name, its latest frame, progress in rounds and its timeline bar; Cancel keeps the frames.
    func testTheRunningScreenShowsTheFrameTheRoundsAndTheBar() throws {
        fresh()
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("stage7-screen-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: root) }
        let store = ProjectStore(rootDir: root)
        let id = try Step18Fixtures.version(store)
        let fs = CarveFrameStore(projectID: id, store: store)
        let run = CarveRunCenter.shared.start(Step18Fixtures.job(id), versionLabel: "v3", exact: .pickedStepOnly,
                                              runner: BridgeCarveRunner(bridge: StandInCarveBridge(total: 400, delay: 0.1)),
                                              store: fs)
        let said = Said()
        let v = Step18Fixtures.Stage(content: CarveRunScreen(run: run, onClose: {}))
            .onPreferenceChange(FlexibleSaidKey.self) { said.words = $0 }
        let h = AppBuildHost(v, size: AppBuildHost.landscape13, test: self)
        Step18Fixtures.waitUntil(10) { run.frameCount >= 4 && run.image != nil }
        h.pump(0.5)
        _ = try h.onScreen("carveRunScreen", "★ the running screen")
        _ = try h.onScreen("carveRunFrame", "★ its frame")
        _ = try h.onScreen("carveRunBar", "★ its timeline bar")
        let cancelButton = try h.onScreen("carveRunCancel", "★ Cancel")
        // ★ his 12-13 ("yes, agreed"): every run's progress card: Cancel on the left, "Run in background" on the right
        let bgButton = try h.onScreen("carveRunBackground", "★ Run in background")
        XCTAssertLessThan(cancelButton.midX, bgButton.midX, "★ Cancel on the left")
        XCTAssertEqual(cancelButton.midY, bgButton.midY, accuracy: 1, "★ one row")
        XCTAssertEqual(CarveRunWords.runInBackground, "Run in background", "★ his words, lower-case b")
        XCTAssertEqual(LatticeMacMakeCopy.background, "Run in background", "★ the same words on every run's card")
        try CarvePickHostedTests.shot3D(h, "carve_run_card_cancel_run_in_background.png")
        // ★ #362 12-12: no placeholder. Picking is on the Results page (his 12-11), so the running screen has no Pick
        XCTAssertNil(h.frames.all["carveTimelinePick"], "★ no Pick on the running screen")
        // RED CONTROL: the same bar given a pick draws its Pick
        let bar = try XCTUnwrap(run.bar)
        let control = AppBuildHost(Step18Fixtures.Stage(content: CarveTimelineBar(
            model: bar, selected: .constant(bar.path.frames.last?.index), showFinal: .constant(false), startPosition: 1,
            startCount: 1, onSelectStart: { _ in }, onTryAnotherStart: {}, onPick: { _, _ in }).frame(width: 580)),
            size: AppBuildHost.landscape13, test: self)
        control.pump(0.3)
        _ = try control.onScreen("carveTimelinePick", "RED CONTROL: a bar with a pick draws Pick")
        XCTAssertTrue(said.words.contains("Topology Optimization \u{00B7} v3"), "★ the run's name: \(said.words)")
        XCTAssertTrue(said.words.contains { $0.hasPrefix("Step ") && $0.contains("Round ") }, "★ progress counts rounds")
        let f = try h.onScreen("carveRunCancel", "Cancel")
        h.click(CGPoint(x: f.midX, y: f.midY), settle: 0.5)
        Step18Fixtures.waitUntil(10) { run.phase != .running }
        XCTAssertEqual(run.phase, .cancelled, "★ Cancel, by a real click")
        h.pump(0.5)
        XCTAssertTrue(said.words.contains(CarveRunWords.cancelled), "★ every frame so far is kept, and it says so")
        _ = try h.onScreen("carveRunClose", "Close")
    }

    /// The pictures (dark): the running screen with its bar, the new-version note, "Picking up where it stopped".
    func testThePictures() throws {
        guard Step18Fixtures.picsDir != nil else { throw XCTSkip("TOPOPT_STEP18_PICS names no folder") }
        fresh()
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("stage7-pics-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: root) }
        let store = ProjectStore(rootDir: root)
        let id = try Step18Fixtures.version(store)
        let bridge = StandInCarveBridge(total: 400, delay: 0.15)
        let run = CarveRunCenter.shared.start(Step18Fixtures.job(id), versionLabel: "v3", exact: .pickedStepOnly,
                                              runner: BridgeCarveRunner(bridge: bridge),
                                              store: CarveFrameStore(projectID: id, store: store))
        let h = AppBuildHost(Step18Fixtures.Stage(content: CarveRunScreen(run: run, onClose: {})),
                             size: AppBuildHost.landscape13, test: self)
        Step18Fixtures.waitUntil(10) { run.frameCount >= 5 && run.image != nil }
        try Step18Fixtures.picture(h, "running_screen_with_bar_standin.png")
        run.cancel()
        Step18Fixtures.waitUntil(10) { run.phase != .running }
        let notes = AppBuildHost(Step18Fixtures.Stage(content: Color.clear), size: AppBuildHost.landscape13, test: self)
        AppPopups.shared.help(CarveRunWords.newVersionTitle("v4"), CarveRunWords.newVersionText(old: "v3", new: "v4"))
        try Step18Fixtures.picture(notes, "new_version_note.png")   // ★ #362 12-12: the app's info card
        AppPopups.shared.help(CarveRunWords.pickedStepOnlyTitle, CarveRunWords.pickedStepOnlyText)   // ★ his 12-12: the info card
        try Step18Fixtures.picture(notes, "picked_step_only.png")
        AppPopups.shared.show(CarveRunWords.pickUpTitle, CarveRunWords.pickUpText)
        try Step18Fixtures.picture(notes, "picking_up_where_it_stopped.png")
        AppPopups.shared.close()
    }

    /// ★ THE LIVE MAC RUN: the sample bracket (tools/to-settings-sample) at grid 32 through a real worker (its URL in
    /// TOPOPT_STEP18_WORKER, its topopt-cli this build's core): the first frame on the running screen within 2 minutes of
    /// Run; then Cancel, and every frame made so far is in the version.
    func testLiveBridgeRunOnTheSampleBracket() throws {
        guard ProcessInfo.processInfo.environment["TOPOPT_STEP18_BRIDGE"] != nil else {
            throw XCTSkip("TOPOPT_STEP18_BRIDGE is not set (a live carve of minutes)")
        }
        fresh()
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("stage7-bridge-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: root) }
        let store = ProjectStore(rootDir: root)
        let id = try Step18Fixtures.version(store)
        let fs = CarveFrameStore(projectID: id, store: store)
        let bridge = TopOptCarveBridge()
        XCTAssertTrue(CarveBridges.current is TopOptCarveBridge, "★ the app's own bridge")
        let base = try XCTUnwrap(try JSONSerialization.jsonObject(
            with: Data(contentsOf: Step18Fixtures.sample.appendingPathComponent("job.json"))) as? [String: Any])
        func job(_ run: String) throws -> CarveRunJob {
            let dict = CarveJob.build(base: base, settings: CarveSettings(), run: run, chosen: 32)
            return CarveRunJob(projectID: id, run: run, jobJSON: try CarveJob.data(dict),
                               modelPath: Step18Fixtures.sample.appendingPathComponent("bracket.stl").path,
                               projectName: "Sample bracket", process: .topologyOptimization, exact: .pickedStepOnly,
                               seeds: [0], resolution: 32, materialsPath: Step18Fixtures.materialsPath,
                               rulesPath: Step18Fixtures.rulesPath)
        }
        func show(_ run: CarveRun) -> AppBuildHost {
            AppBuildHost(Step18Fixtures.Stage(content: CarveRunScreen(run: run, onClose: {})), size: AppBuildHost.landscape13,
                         test: self)
        }
        // ── 1. the memory check before Run, then Run: the first frame on screen; Cancel keeps every frame
        let a = try job(fs.newRunID())
        let need = CarveRunFlow.memoryNeedGB(a, bridge: bridge)
        print("STEP18-BRIDGE memory estimate \(need) GB (carve_memory_estimate_gb), threads \(bridge.performanceThreads())")
        XCTAssertEqual(need, 0.5, accuracy: 1e-9, "★ carve_memory_estimate_gb: the worker's table at grid 32")
        let first = CarveRunCenter.shared.start(a, versionLabel: "v1", exact: .pickedStepOnly,
                                                runner: BridgeCarveRunner(bridge: bridge), store: fs)
        let h1 = show(first)
        Step18Fixtures.waitUntil(120) { first.image != nil || first.phase != .running }
        let seconds = try XCTUnwrap(first.firstFrameSeconds, "★ a frame on screen (phase \(first.phase))")
        print("STEP18-BRIDGE first frame on screen after \(String(format: "%.1f", seconds)) s (run \(a.run))")
        XCTAssertLessThan(seconds, 120)
        Step18Fixtures.waitUntil(120) { first.frameCount >= 4 || first.phase != .running }
        h1.pump(1)
        try Step18Fixtures.picture(h1, "bridge_running_screen.png")
        first.cancel()
        Step18Fixtures.waitUntil(60) { first.phase != .running }
        XCTAssertEqual(first.phase, .cancelled, "★ a cancel ends \"cancelled\", no error")
        let kept = try fs.frames(CarveRunStart(run: a.run, seed: 0)).frames.count
        XCTAssertGreaterThanOrEqual(kept, first.frameCount, "★ Cancel keeps every frame")
        XCTAssertEqual(bridge.runState(runsDir: fs.runsDir.path, run: a.run), .cancelled, "★ carve_run_state: cancelled")
        XCTAssertEqual(first.threadsUsed, bridge.performanceThreads(), "★ the performance cores")
        print("STEP18-BRIDGE cancelled at round \(first.round): frames kept \(kept); state cancelled")
        // ── 2. iOS ends the app mid-run: the run's files as they were (a copy taken while it runs, after a step end)
        let b = try job(fs.newRunID())
        let second = CarveRunCenter.shared.start(b, versionLabel: "v1", exact: .pickedStepOnly,
                                                 runner: BridgeCarveRunner(bridge: bridge), store: fs)
        let resumeFile = fs.startDir(CarveRunStart(run: b.run, seed: 0)).appendingPathComponent("resume.json")
        Step18Fixtures.waitUntil(300) { FileManager.default.fileExists(atPath: resumeFile.path) || second.phase != .running }
        XCTAssertTrue(FileManager.default.fileExists(atPath: resumeFile.path), "premise: a step end kept work to carry on from")
        let atEnd = second.frameCount
        Step18Fixtures.waitUntil(120) { second.frameCount >= atEnd + 2 || second.phase != .running }
        let snapshot = root.appendingPathComponent("as-ios-left-it", isDirectory: true)
        try FileManager.default.copyItem(at: fs.runDir(b.run), to: snapshot)
        let before = try TopOptKit.carveFrames(at: snapshot.appendingPathComponent("start0/frames.bin").path).frames
        second.cancel()
        Step18Fixtures.waitUntil(60) { second.phase != .running }
        try FileManager.default.removeItem(at: fs.runDir(b.run))
        try FileManager.default.moveItem(at: snapshot, to: fs.runDir(b.run))
        XCTAssertEqual(bridge.runState(runsDir: fs.runsDir.path, run: b.run), .stopped,
                       "★ carve_run_state: \"stopped\" (it was running and nothing runs it now)")
        let lastEnd = try XCTUnwrap(before.last { $0.flags.contains(.stepEnd) }, "a step end before the stop")
        print("STEP18-BRIDGE stopped with \(before.count) frames (last step end: step \(lastEnd.step), frame \(lastEnd.index))")
        // ── 3. the next open: "Picking up where it stopped", resume_carve_job, and the frames carry on
        CarveResumeRecords.add(.init(job: b, versionLabel: "v1", exact: .pickedStepOnly))
        let picked = CarveRunCenter.shared.pickUpStopped(bridge: bridge, announce: true, projects: store)
        XCTAssertEqual(picked.count, 1, "★ picked up")
        let carried = try XCTUnwrap(picked.first)
        let h2 = show(carried)
        Step18Fixtures.waitUntil(120) { carried.image != nil || carried.phase != .running }
        XCTAssertTrue(carried.resumed, "★ carried on, not started again")
        XCTAssertEqual(AppPopups.shared.current?.title, "Picking up where it stopped", "★ said in a centred pop-up")
        try Step18Fixtures.picture(h2, "bridge_picking_up_where_it_stopped.png")
        AppPopups.shared.close()
        let cutBack = try fs.frames(CarveRunStart(run: b.run, seed: 0)).frames
        XCTAssertLessThanOrEqual(cutBack.count, before.count, "frames.bin cut back to its last step end")
        Step18Fixtures.waitUntil(240) {
            carried.step > lastEnd.step || carried.phase != .running
        }
        XCTAssertGreaterThan(carried.step, lastEnd.step, "★ the frames carry on past the step it stopped after")
        h2.pump(1)
        try Step18Fixtures.picture(h2, "bridge_running_screen_carried_on.png")
        let after = try fs.frames(CarveRunStart(run: b.run, seed: 0)).frames
        print("STEP18-BRIDGE carried on: \(carried.frameCount) frames now (from \(before.count) at the stop), step " +
              "\(carried.step + 1), round \(carried.round); file frames \(after.count)")
        carried.cancel()
        Step18Fixtures.waitUntil(60) { carried.phase != .running }
        XCTAssertEqual(carried.phase, .cancelled)
        let runJSON = (try? String(contentsOf: fs.runJSONURL(run: b.run), encoding: .utf8)) ?? ""
        let carveJSON = (try? String(contentsOf: fs.carveJSONURL(CarveRunStart(run: b.run, seed: 0)), encoding: .utf8)) ?? ""
        XCTAssertTrue(runJSON.contains("carried_on"), "★ run.json says it carried on")
        print("STEP18-BRIDGE run.json carried_on \(runJSON.contains("carried_on")); carve.json resumed_at_steps " +
              "\(carveJSON.contains("resumed_at_steps"))")
    }

    func testLiveMacRunOnTheSampleBracket() throws {
        guard let w = ProcessInfo.processInfo.environment["TOPOPT_STEP18_WORKER"], let url = URL(string: w),
              let host = url.host, let port = url.port else { throw XCTSkip("TOPOPT_STEP18_WORKER names no worker") }
        fresh()
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("stage7-live-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: root) }
        let store = ProjectStore(rootDir: root)
        let id = try Step18Fixtures.version(store)
        let fs = CarveFrameStore(projectID: id, store: store)
        let base = try XCTUnwrap(try JSONSerialization.jsonObject(
            with: Data(contentsOf: Step18Fixtures.sample.appendingPathComponent("job.json"))) as? [String: Any])
        let runID = fs.newRunID()
        let settings = CarveSettings()
        let dict = CarveJob.build(base: base, settings: settings, run: runID, chosen: 32)
        let job = CarveRunJob(projectID: id, run: runID, jobJSON: try CarveJob.data(dict),
                              modelPath: Step18Fixtures.sample.appendingPathComponent("bracket.stl").path,
                              projectName: "Sample bracket", process: settings.process, exact: settings.exactShape,
                              seeds: CarveJob.seeds(settings), resolution: 32)
        let config = RemoteRunnerConfig(host: host, port: port, expectedFingerprint: CoreFingerprint.value)
        let run = CarveRunCenter.shared.start(job, versionLabel: "v1", exact: settings.exactShape,
                                              runner: WorkerCarveRunner(config: config), store: fs)
        let said = Said()
        let h = AppBuildHost(Step18Fixtures.Stage(content: CarveRunScreen(run: run, onClose: {}))
                                .onPreferenceChange(FlexibleSaidKey.self) { said.words = $0 },
                             size: AppBuildHost.landscape13, test: self)
        Step18Fixtures.waitUntil(120) { run.image != nil || run.phase != .running }
        let first = try XCTUnwrap(run.firstFrameSeconds, "★ a frame on screen (phase \(run.phase))")
        print("STEP18-LIVE first frame on screen after \(String(format: "%.1f", first)) s (run \(runID))")
        XCTAssertLessThan(first, 120, "★ the first frame on screen within 2 minutes of Run")
        Step18Fixtures.waitUntil(120) { run.frameCount >= 4 || run.phase != .running }
        h.pump(1)
        try Step18Fixtures.picture(h, "running_screen_with_bar_live_mac.png")
        print("STEP18-LIVE frames \(run.frameCount), round \(run.round), step \(run.step), said \(said.words.filter { $0.hasPrefix("Step") })")
        run.cancel()
        Step18Fixtures.waitUntil(60) { run.phase != .running }
        XCTAssertEqual(run.phase, .cancelled, "★ cancelled through the worker")
        let kept = try fs.frames(CarveRunStart(run: runID, seed: 0)).frames.count
        print("STEP18-LIVE cancelled; frames kept in the version: \(kept) (seen \(run.frameCount))")
        XCTAssertGreaterThanOrEqual(kept, run.frameCount, "★ cancel keeps every frame made so far")
        XCTAssertTrue(FileManager.default.fileExists(atPath: fs.runJSONURL(run: runID).path), "the run's record is in the version")
    }
}
#endif
