// CarveJob.swift — ★ Stage 7 step 18 ("App: running, on the Mac and the iPad", stage-7-app-plan.md section B row 18 and
// B2, the job keys): the carve_path job built from the project's Setup settings, and the setup fingerprint that decides
// when an edit makes a new version (his 12-08 correction).
//
// The job is today's Optimize job (RemoteRun.buildJobJSON: the model, material, loads with the Safety margin, design box,
// keep-outs, keep regions, plate, plsm, output) with B2's carve keys, spelled as the app saves them (CarveSettings):
//   mode "carve_path"; carve.run; carve.role ("preview" for Topology Optimization, "final" for Generative Design: its run is
//   final as it goes); carve.process "topology_optimization" / "generative_design"; carve.check_frames "step_ends" /
//   "every_frame"; carve.exact "pick" / "alongside" (Topology Optimization only); carve.starts and carve.start_seeds
//   (Generative Design only; seed 0 is the main blob); carve.soft_floor (Topology Optimization only, sent only when on
//   and the job carries a design_box: the soft floor is measured from the box's faces);
//   plsm.push_smooth_mm 8 (Bold) or 4 (Fine).
// Not in the run job: the Finish section (finish.tubes, finish.round_box: the pick's carve_finish, step 21) and Quality's
// own resolution beyond the grid it runs on.
//
// THE PREVIEW'S GRID: B2 runs a Topology Optimization preview on the chosen Quality's grid ÷ 1.42 with
// carve.resolution_fallback. This build's engine refuses that fallback, and a redo or a finish from a coarser preview, as
// "not in this build" (stage 7 step 12b): until it lands the preview runs on the chosen Quality's own grid
// (`coarsePreviewInThisBuild`), so a picked step can be redone and finished today.
import Foundation
import TopOptKit

public enum CarveJob {
    /// ★ Step 12b's coarse preview grid, on when the engine runs it (see the file's note).
    nonisolated(unsafe) public static var coarsePreviewInThisBuild = false

    /// B2's preview grid: the chosen Quality's ÷ 1.42, rounded (45 for Fast's 64, 68 for Balanced's 96, 90 for Fine's 128).
    public static func coarsePreview(_ chosen: Int) -> Int { Int((Double(chosen) / 1.42).rounded()) }

    /// carve.role: a Topology Optimization path is the preview; a Generative Design path is final as it goes.
    public static func role(_ s: CarveSettings) -> String { s.process == .generativeDesign ? "final" : "preview" }

    /// The grid the path runs on.
    public static func resolution(_ s: CarveSettings, chosen: Int) -> Int {
        role(s) == "preview" && coarsePreviewInThisBuild ? coarsePreview(chosen) : chosen
    }

    /// The starts' seeds, in run order: Generative Design 0 ..< starts (seed 0 is the main blob); Topology Optimization the
    /// main blob once.
    public static func seeds(_ s: CarveSettings) -> [Int] {
        s.process == .generativeDesign ? Array(0 ..< s.starts) : [0]
    }

    /// The carve_path job from today's job document (`base`, RemoteRun.buildJobJSON) and the project's settings.
    /// `chosen`: the chosen Quality's resolution. `seeds`: override ("Try another start": one seed above the highest).
    public static func build(base: [String: Any], settings s: CarveSettings, run: String, chosen: Int,
                             seeds override: [Int]? = nil) -> [String: Any] {
        var job = base
        job["mode"] = "carve_path"
        job["resolution"] = resolution(s, chosen: chosen)
        // root keys a carve job refuses (job.cpp carve_refuse_root_keys): the old Strengthen and Generative, a lattice
        job.removeValue(forKey: "lattice")
        job.removeValue(forKey: "grading")
        if var loads = job["loads"] as? [String: Any] {
            loads.removeValue(forKey: "redesign")
            loads.removeValue(forKey: "generative")
            job["loads"] = loads
        }
        var plsm = job["plsm"] as? [String: Any] ?? ["enabled": true]
        plsm["push_smooth_mm"] = s.memberSize.mm   // Member size (B2): Bold 8, Fine 4
        job["plsm"] = plsm
        let r = role(s)
        var carve: [String: Any] = ["run": run, "role": r, "process": s.process.rawValue,
                                    "check_frames": s.fullCheck.rawValue]
        switch s.process {
        case .topologyOptimization:
            carve["exact"] = s.exactShape.rawValue
            // The soft floor is measured from the design box's faces. A project with no box (a fresh one's, until the
            // design box tool is opened: no design_box in the job) gives it nothing to read, and the engine refuses
            // soft_floor without a design_box (job.cpp), so it is sent only beside one.
            if s.softFloorRuns, job["design_box"] != nil { carve["soft_floor"] = true }
        case .generativeDesign:
            let seeds = override ?? seeds(s)
            carve["starts"] = seeds.count
            carve["start_seeds"] = seeds
        }
        if r == "preview", coarsePreviewInThisBuild { carve["resolution_fallback"] = chosen }
        job["carve"] = carve
        return job
    }

    /// ★ Release 30, the TO Setup sample (TOSampleRecipe): `build` with the sample's own weight steps (`carve.rungs`, which
    /// a project's run never sends) and its own grid, always as given: never the coarse preview's grid or its fallback.
    public static func buildSample(base: [String: Any], settings s: CarveSettings, run: String, grid: Int,
                                   rungs: [Double]) -> [String: Any] {
        var job = build(base: base, settings: s, run: run, chosen: grid)
        job["resolution"] = grid
        var carve = job["carve"] as? [String: Any] ?? [:]
        carve.removeValue(forKey: "resolution_fallback")
        carve["rungs"] = rungs
        job["carve"] = carve
        return job
    }

    /// The job's bytes (keys sorted, so the same settings always send the same bytes).
    public static func data(_ job: [String: Any]) throws -> Data {
        try JSONSerialization.data(withJSONObject: job, options: [.sortedKeys])
    }

    /// The carve_path job for `request` (the project's Optimize request) and its settings.
    public static func jobJSON(_ request: RunRequest, settings: CarveSettings, run: String,
                               seeds: [Int]? = nil) throws -> Data {
        try data(job(request, settings: settings, run: run, seeds: seeds))
    }

    public static func job(_ request: RunRequest, settings: CarveSettings, run: String,
                           seeds: [Int]? = nil) throws -> [String: Any] {
        let base = try RemoteRun.buildJobJSON(request)
        guard let dict = try JSONSerialization.jsonObject(with: base) as? [String: Any] else {
            throw TopOptError(message: "the job document did not read back")
        }
        return build(base: dict, settings: settings, run: run, chosen: request.resolution, seeds: seeds)
    }
}

// MARK: - the setup fingerprint (B2's setup_hash scope)

/// What a version's carve runs share (his 12-08 versioning): the scope of the engine's `setup_hash` (job.cpp, step 9 and
/// the reviewer's ruling) — the root setup without mode, resolution, the carve, input and finish blocks and the model's
/// name (the output's report, mesh_prefix and mesh_format are left out of it too), the model's bytes and its faces, plus
/// carve.soft_floor, carve.process and the EFFECTIVE carve.rungs. Starts, seeds, check_frames, exact, the Finish section
/// and the resolution are outside it, so changing one never makes a new version.
public enum CarveSetupFingerprint {
    /// B2's default ladder (`carve.rungs`), as the engine fills an absent key.
    public static let defaultRungs: [Double] = [1, 0.9, 0.8, 0.7, 0.6, 0.5, 0.45, 0.4, 0.35, 0.3, 0.25, 0.2, 0.15, 0.1, 0.05,
                                                0.04, 0.03, 0.02, 0.01]

    /// The fingerprint of a carve job (`CarveJob.build`'s dictionary) and its model file.
    public static func of(job: [String: Any], modelPath: String?) -> String {
        var setup = job
        for k in ["mode", "resolution", "carve", "input", "finish", "model"] { setup.removeValue(forKey: k) }
        if var out = setup["output"] as? [String: Any] {
            for k in ["report", "mesh_prefix", "mesh_format"] { out.removeValue(forKey: k) }
            setup["output"] = out
        }
        let carve = job["carve"] as? [String: Any] ?? [:]
        let carvePart: [String: Any] = [
            "process": carve["process"] as? String ?? DesignProcess.topologyOptimization.rawValue,
            "rungs": carve["rungs"] as? [Double] ?? defaultRungs,
            "soft_floor": carve["soft_floor"] as? Bool ?? false]
        setup["~carve"] = carvePart
        var h = FNV()
        if let text = try? JSONSerialization.data(withJSONObject: setup, options: [.sortedKeys]) { h.feed(text) }
        if let modelPath {
            h.feed(Data("\n".utf8)); h.feed(fileDigest(modelPath))
            h.feed(Data("\n".utf8)); h.feed(fileDigest(modelPath + ".faces"))
        }
        return String(format: "%016llx", h.value)
    }

    /// The fingerprint of the setup `request` would carve with `settings`.
    public static func of(_ request: RunRequest, settings: CarveSettings) -> String? {
        guard let job = try? CarveJob.job(request, settings: settings, run: "fingerprint") else { return nil }
        return of(job: job, modelPath: request.modelPath)
    }

    /// FNV-1a, 64 bits (the engine's own fingerprint hash).
    struct FNV {
        var value: UInt64 = 0xcbf29ce484222325
        mutating func feed(_ d: Data) {
            var v = value
            d.withUnsafeBytes { raw in for b in raw { v ^= UInt64(b); v = v &* 0x100000001b3 } }
            value = v
        }
    }

    /// A file's bytes, digested once per (path, size, date): the setup is checked after every settled edit.
    private static func fileDigest(_ path: String) -> Data {
        let attrs = try? FileManager.default.attributesOfItem(atPath: path)
        let size = (attrs?[.size] as? NSNumber)?.int64Value ?? -1
        let date = (attrs?[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0
        let key = "\(path)|\(size)|\(date)"
        lock.lock(); defer { lock.unlock() }
        if let hit = digests[key] { return hit }
        var h = FNV()
        if size >= 0, let bytes = FileManager.default.contents(atPath: path) { h.feed(bytes) }
        var v = h.value
        let d = Data(bytes: &v, count: 8)
        digests[key] = d
        return d
    }
    nonisolated(unsafe) private static var digests: [String: Data] = [:]
    private static let lock = NSLock()
}
