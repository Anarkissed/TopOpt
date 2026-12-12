// CarveFinishJobs.swift — ★ Stage 7 step 21 (stage-7-app-plan.md section B row 21, and B2, the job keys): the jobs a
// pick sends.
//   • carve_redo ("Exact shape: Picked step only", Topology Optimization only): the picked preview step done again the
//     careful way, on the chosen Quality's grid. The engine matches the picked frame in it (the step's end, else the
//     nearest printed grams) and records it as `redo.matched`, with `passes` and the reason.
//   • carve_finish: the finish on the pick, of the redo's matched frame, or of the picked frame itself when its run is
//     already careful (the Whole path alongside final, and Generative Design, which is final as it goes). The version's
//     Finish section gives finish.tubes and finish.round_box.
//   • Mirror (step 13): two carve_finish jobs from the same frame, one per half kept (finish.mirror {plane, keep}).
// Each is the run's own job document (job.json, kept with the run since step 21, so its setup and its setup_hash are the
// run's), with only mode, resolution, the carve block, input and finish changed. The input is named by run, start, step
// and round, never by a file path, so one job runs on the Mac's worker and on the iPad.
import Foundation
import TopOptKit

/// A frame of a run, as B2's `input` names it.
public struct CarveFrameRef: Equatable, Hashable, Sendable {
    public var run: String
    public var start: Int     // the start's seed (0 = the main blob)
    public var step: Int
    public var round: Int?    // nil = the step's end ("end")

    public init(run: String, start: Int, step: Int, round: Int?) {
        self.run = run; self.start = start; self.step = step; self.round = round
    }

    /// A timeline frame of a start: its step's end is named "end", a frame between ends by its round.
    public init(_ start: CarveRunStart, _ f: CarveTimelineFrame) {
        self.init(run: start.run, start: start.seed, step: f.step, round: f.isStepEnd ? nil : f.round)
    }
}

/// The version's Finish section (B2 finish.tubes, finish.round_box).
public struct CarveFinishChoice: Equatable, Sendable {
    public var tubes: Bool
    public var roundBox: String   // "floor" | "walls" | "off"

    public init(tubes: Bool = false, roundBox: String = "floor") {
        self.tubes = tubes; self.roundBox = roundBox
    }
}

/// Mirror's plane and the half kept (B2 finish.mirror).
public struct CarveMirrorChoice: Equatable, Sendable {
    public var plane: String   // "x" | "y" | "z"
    public var keep: String    // "low" | "high"

    public init(plane: String, keep: String) {
        self.plane = plane; self.keep = keep
    }

    /// The Mirror button's two results, for one plane.
    public static func pair(_ plane: String) -> [CarveMirrorChoice] {
        [CarveMirrorChoice(plane: plane, keep: "low"), CarveMirrorChoice(plane: plane, keep: "high")]
    }

    /// The plane the app suggests: the one whose kept parts best match their mirror image (the finish's
    /// `finish.mirror_match`), X before Y before Z on a tie; nil when the record has none.
    public static func suggested(_ match: [String: Double]) -> String? {
        ["x", "y", "z"].compactMap { p in match[p].map { (p, $0) } }.max { $0.1 < $1.1 }.map(\.0)
    }
}

public enum CarveFinishJobs {
    /// The carve keys a carve_redo takes from its run (B2: carve.soft_floor, carve.settle, carve.snap_every). Every other
    /// carve key belongs to a path and is refused on a redo.
    static let redoCarveKeys = ["soft_floor", "settle", "snap_every"]

    /// The chosen Quality's grid for a path's job: the preview's carve.resolution_fallback when it ran on a coarser grid,
    /// else the path's own (B2: a final, a redo and a finish run on the chosen Quality's grid).
    public static func chosenResolution(_ job: [String: Any]) -> Int? {
        if let c = job["carve"] as? [String: Any], let f = (c["resolution_fallback"] as? NSNumber)?.intValue, f > 0 {
            return f
        }
        return (job["resolution"] as? NSNumber)?.intValue
    }

    /// The path's process ("topology_optimization" unless it says otherwise, B2's default).
    public static func process(_ job: [String: Any]) -> String {
        (job["carve"] as? [String: Any])?["process"] as? String ?? "topology_optimization"
    }

    static func input(_ f: CarveFrameRef) -> [String: Any] {
        ["run": f.run, "start": f.start, "step": f.step, "round": f.round.map { $0 as Any } ?? "end"]
    }

    static func base(_ job: [String: Any], mode: String, run: String) throws -> [String: Any] {
        guard (job["mode"] as? String) == "carve_path" else {
            throw TopOptError(message: "a pick's jobs are built from its carve's job")
        }
        guard CarveFrameStore.isValidRunID(run) else { throw TopOptError(message: "not a run name: \(run)") }
        guard let r = chosenResolution(job) else { throw TopOptError(message: "the carve's job names no grid") }
        var j = job
        j["mode"] = mode
        j["resolution"] = r
        j.removeValue(forKey: "input")
        j.removeValue(forKey: "finish")
        return j
    }

    /// The carve_redo of a picked preview frame (Topology Optimization's "Picked step only").
    public static func redo(path job: [String: Any], pick: CarveFrameRef, run: String) throws -> [String: Any] {
        guard process(job) == "topology_optimization" else {
            throw TopOptError(message: "Generative Design is final as it goes: its picks are finished, never redone")
        }
        var j = try base(job, mode: "carve_redo", run: run)
        let path = job["carve"] as? [String: Any] ?? [:]
        var carve: [String: Any] = ["run": run]
        for k in redoCarveKeys { if let v = path[k] { carve[k] = v } }
        j["carve"] = carve
        j["input"] = input(pick)
        return j
    }

    /// The carve_finish of a careful frame (a redo's matched frame, a final's frame, a Generative Design frame).
    public static func finish(path job: [String: Any], frame: CarveFrameRef, run: String, choice: CarveFinishChoice,
                              mirror: CarveMirrorChoice? = nil) throws -> [String: Any] {
        var j = try base(job, mode: "carve_finish", run: run)
        j["carve"] = ["run": run]
        j["input"] = input(frame)
        var fin: [String: Any] = ["tubes": choice.tubes, "round_box": choice.roundBox]
        if let m = mirror { fin["mirror"] = ["plane": m.plane, "keep": m.keep] }
        j["finish"] = fin
        return j
    }

    /// The frame a redo matched (its carve.json's `redo.matched`), on the redo's own run, and whether it passes (with
    /// the reason when it does not). Nil when the record has no match.
    public static func matched(redoRecord r: [String: Any], redoRun: String, start: Int)
        -> (frame: CarveFrameRef, passes: Bool, reason: String)? {
        guard let redo = r["redo"] as? [String: Any], let m = redo["matched"] as? [String: Any],
              let step = (m["step"] as? NSNumber)?.intValue else { return nil }
        let end = (m["end"] as? Bool) ?? false
        let round = (m["round"] as? NSNumber)?.intValue
        guard end || round != nil else { return nil }
        let passes = (redo["passes"] as? Bool) ?? false
        return (CarveFrameRef(run: redoRun, start: start, step: step, round: end ? nil : round), passes,
                redo["reason"] as? String ?? "")
    }
}
