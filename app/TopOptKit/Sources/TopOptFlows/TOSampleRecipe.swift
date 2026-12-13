// TOSampleRecipe.swift — ★ Release 30, the live sample on Topology's Setup page (his plan 2, approved 12-12; "has to be in
// Release 30", 12-13): the sample's carve_path job, made by the app from the user's own Setup settings.
//
// The recipe is TOSolver's sample study, exactly (tosolver/s7/sample scripts/mkjob.py, answers of 12-13):
//   * the bracket bundled with the app (TOSettingsSample/bracket.stl) and its job (TOSettingsSample/bracket_job.json, a
//     copy of tools/to-settings-sample/job.json: the 50 mm design box, both plates kept, the Keep clears on the two screw
//     holes); a test keeps the copy the same as the tools file;
//   * "resolution" 32 (2.2 mm cubes) always: Quality is ignored, and so is step 12b's coarse preview grid;
//   * the load 54 N, straight down on the arm's top;
//   * his quick plsm keys: mma_asymptote_boxes 4, weight_ramp_steps 10, push_smooth_mm 8 (Member size sets it), and
//     margin_probe_every 0;
//   * the sample's OWN weight steps (carve.rungs): TX for Topology Optimization (17 steps), GX for Generative Design (26),
//     shares of each start's own weight;
//   * a frame every round (carve.snap_every 1, his 12-10 pick, via 362; the engine's default is 5): on the Mac a frame
//     every 0.3-0.4 s instead of about every 2.7 s. A redo takes it from the carve (B2);
//   * everything else as CarveJob.build sends a project's run (process, role, seeds = "Starts to try", soft floor), with
//     "check_frames" "step_ends" and "exact" "pick" always (plan 1, section 1: Exact shape and Full strength check don't
//     apply to the sample, which checks every step), and Calm surface from the project (plsm.calm);
//   * no Safety margin key: the path always carves down to the 150 % stop (the engine's default pass mark, which is also
//     the lowest margin the app allows); his own margin only says where the animation stops.
// The Finish section is not in the path's job: the sample's finish runs alongside (TOSampleRun), as a pick's does.
import Foundation

public enum TOSampleRecipe {
    /// The sample's load, newtons, straight down (agreed 12-12).
    public static let loadN = 54.0
    /// The sample's grid: 2.2 mm cubes on the bracket, whatever the Quality.
    public static let grid = 32
    /// His quick plsm keys (the 12-10 live runs, mkjob.py). `push_smooth_mm` is Member size's (Bold 8, Fine 4).
    public static let quickPlsm: [String: Any] = ["enabled": true, "mma_asymptote_boxes": 4.0, "weight_ramp_steps": 10,
                                                  "push_smooth_mm": 8.0, "margin_probe_every": 0]
    /// A frame every this many rounds (carve.snap_every): 1, every round (his 12-10 pick, via 362).
    public static let snapEvery = 1
    /// TX: Topology Optimization's weight steps (TOSolver 12-12, final 12-13 on the start fix: stops 7/5/4 at 54 N).
    public static let topologyRungs: [Double] = [0.35, 0.29, 0.25, 0.21, 0.18, 0.155, 0.135, 0.12, 0.112, 0.105, 0.098,
                                                 0.092, 0.085, 0.08, 0.07, 0.06, 0.05]
    /// GX: Generative Design's weight steps (TOSolver 12-12, final 12-13).
    public static let generativeRungs: [Double] = [1.0, 0.9, 0.8, 0.72, 0.65, 0.59, 0.54, 0.5, 0.46, 0.42, 0.39, 0.375,
                                                   0.36, 0.345, 0.33, 0.315, 0.3, 0.29, 0.28, 0.27, 0.26, 0.25, 0.24,
                                                   0.23, 0.22, 0.21]

    public static func rungs(_ p: DesignProcess) -> [Double] {
        p == .generativeDesign ? generativeRungs : topologyRungs
    }

    /// The bundled sample folder (Sources/TopOptFlows/TOSettingsSample/).
    static var folder: URL? { Bundle.module.url(forResource: "TOSettingsSample", withExtension: nil) }
    /// The bracket the sample carves (its name is the job's "model").
    public static var modelURL: URL? { folder?.appendingPathComponent("bracket.stl") }
    /// The bracket's job as tools/to-settings-sample/ wrote it.
    public static var baseJobURL: URL? { folder?.appendingPathComponent("bracket_job.json") }

    /// The bundled base job, read; nil when it is missing or does not read.
    public static func baseJob() -> [String: Any]? {
        guard let url = baseJobURL, let data = try? Data(contentsOf: url) else { return nil }
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
    }

    /// The settings the sample's path runs with: the user's, with Full strength check and Exact shape fixed (plan 1, s1).
    public static func runSettings(_ s: CarveSettings) -> CarveSettings {
        var t = s
        t.fullCheck = .stepEnds
        t.exactShape = .pickedStepOnly
        return t
    }

    /// The sample's carve_path job for the user's settings, on `base` (the bundled bracket job).
    public static func job(base: [String: Any], settings: CarveSettings, calm: CalmSurface, run: String) -> [String: Any] {
        var b = base
        var plsm = b["plsm"] as? [String: Any] ?? [:]
        for (k, v) in quickPlsm { plsm[k] = v }
        if let c = calm.jobBlock { plsm["calm"] = c } else { plsm.removeValue(forKey: "calm") }
        b["plsm"] = plsm
        if var loads = b["loads"] as? [String: Any] {
            if var groups = loads["groups"] as? [[String: Any]], !groups.isEmpty {
                groups[0]["force"] = [0.0, 0.0, -loadN]
                loads["groups"] = groups
            }
            loads.removeValue(forKey: "safety_margin")
            b["loads"] = loads
        }
        let s = runSettings(settings)
        var job = CarveJob.buildSample(base: b, settings: s, run: run, grid: grid, rungs: rungs(s.process))
        var carve = job["carve"] as? [String: Any] ?? [:]
        carve["snap_every"] = snapEvery
        job["carve"] = carve
        return job
    }

    /// The same from the bundled base; nil when the app's sample files are missing.
    public static func job(settings: CarveSettings, calm: CalmSurface, run: String) -> [String: Any]? {
        baseJob().map { job(base: $0, settings: settings, calm: calm, run: run) }
    }

    /// The finish the sample runs alongside (the Finish section), or nil when it is off: Rounded edges Off and Round tube
    /// members Off. Soft floor is the carve's own key (in the path's job), not a finish.
    public static func finish(_ s: CarveSettings) -> CarveFinishChoice? {
        guard s.roundTubes || s.roundedEdges != .off else { return nil }
        return CarveFinishChoice(tubes: s.roundTubes, roundBox: s.roundedEdges.rawValue)
    }

    /// What makes two sample carves the same: the job without its run name.
    static func sameCarve(_ a: [String: Any], _ b: [String: Any]) -> Bool {
        func key(_ j: [String: Any]) -> Data? {
            var j = j
            if var c = j["carve"] as? [String: Any] { c.removeValue(forKey: "run"); j["carve"] = c }
            return try? JSONSerialization.data(withJSONObject: j, options: [.sortedKeys])
        }
        guard let ka = key(a), let kb = key(b) else { return false }
        return ka == kb
    }
}
