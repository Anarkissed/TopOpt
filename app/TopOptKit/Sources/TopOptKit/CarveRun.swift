// CarveRun.swift — stage 7 step 15/18: the carve on the iPad, through TOSurface's bridge (run_carve_job,
// resume_carve_job, carve_performance_threads, carve_memory_estimate_gb, carve_run_state). The same job.json the
// worker runs, through core's own parser and carve_mode_job; its files go under the version's runs folder exactly as
// the worker's. This is only the call into the engine; TopOptFlows' BridgeCarveRunner follows it on screen.
import Foundation
import TopOptBridge

/// One frame as the engine reported it (copied inside the call: the bridge's pointer lives only for the call).
public struct CarveJobFrame: Equatable, Sendable {
    public let startSeed: Int
    public let step: Int
    public let round: Int
    public let flags: CarveFrameFlags
    public let pieces: Int
    /// Its weight, a share of the start's.
    public let share: Double
    /// Printed grams; nil when the frame has none (the bridge's -1).
    public let grams: Double?
    /// Strength, times the load; nil when the frame has none (the bridge's -1).
    public let margin: Double?
    /// Seconds since the carve began.
    public let seconds: Double
    /// Its record in start<startSeed>/frames.bin.
    public let offset: UInt64
    public let bytes: Int
}

/// The end of a carve run in the app.
public struct CarveJobResult: Equatable, Sendable {
    public let runJSON: String
    public let summaries: [String]
    /// "done", "cancelled" or "failed" (as run.json says).
    public let state: String
    public let passes: Bool
    public let failedStarts: Int
    public let cancelled: Bool
    /// resume_carve_job carried a stopped run on.
    public let resumed: Bool
    public let threadsUsed: Int
    public let wallSeconds: Double
}

/// The Swift closures behind the bridge's C callbacks (reached through `ctx`).
private final class CarveCallbackBox {
    let onRound: (Int, Int, Int) -> Void
    let onFrame: (CarveJobFrame) -> Void
    init(onRound: @escaping (Int, Int, Int) -> Void, onFrame: @escaping (CarveJobFrame) -> Void) {
        self.onRound = onRound
        self.onFrame = onFrame
    }
}

extension TopOptKit {
    // Non-capturing C trampolines: they run on the carving thread; the frame is copied before the call returns.
    private static let carveRoundTrampoline: topoptbridge.CarveRoundFn = { ctx, seed, step, round in
        guard let ctx else { return }
        Unmanaged<CarveCallbackBox>.fromOpaque(ctx).takeUnretainedValue().onRound(Int(seed), Int(step), Int(round))
    }
    private static let carveFrameTrampoline: topoptbridge.CarveFrameFn = { ctx, frame in
        guard let ctx, let frame else { return }
        let f = frame.pointee
        let copy = CarveJobFrame(startSeed: Int(f.start_seed), step: Int(f.step), round: Int(f.round),
                                 flags: CarveFrameFlags(rawValue: f.flags), pieces: Int(f.pieces), share: f.share,
                                 grams: f.grams < 0 ? nil : f.grams, margin: f.margin < 0 ? nil : f.margin,
                                 seconds: f.seconds, offset: f.offset, bytes: Int(f.bytes))
        Unmanaged<CarveCallbackBox>.fromOpaque(ctx).takeUnretainedValue().onFrame(copy)
    }

    /// Runs (or, `resume`, carries on a STOPPED) carve job in this process, blocking until it ends. `onRound`
    /// (start seed, step, round) and `onFrame` run on the carving thread. `cancel` is read once a round; a cancel ends
    /// with state "cancelled" and no error. A finish is not cancelled part way.
    public static func runCarveJob(jobPath: String, jobDir: String, runsDir: String, materialsPath: String,
                                   rulesPath: String, resume: Bool,
                                   onRound: @escaping (Int, Int, Int) -> Void,
                                   onFrame: @escaping (CarveJobFrame) -> Void,
                                   cancel: UnsafePointer<Bool>?) throws -> CarveJobResult {
        let box = CarveCallbackBox(onRound: onRound, onFrame: onFrame)
        let ctx = Unmanaged.passUnretained(box).toOpaque()
        var err = topoptbridge.BridgeError()
        let r = withExtendedLifetime(box) {
            resume
                ? topoptbridge.resume_carve_job(std.string(jobPath), std.string(jobDir), std.string(runsDir),
                                                std.string(materialsPath), std.string(rulesPath),
                                                carveRoundTrampoline, carveFrameTrampoline, ctx, cancel, &err)
                : topoptbridge.run_carve_job(std.string(jobPath), std.string(jobDir), std.string(runsDir),
                                             std.string(materialsPath), std.string(rulesPath),
                                             carveRoundTrampoline, carveFrameTrampoline, ctx, cancel, &err)
        }
        if !err.ok { throw TopOptError(message: String(err.message)) }
        return CarveJobResult(runJSON: String(r.run_json), summaries: r.summaries.map { String($0) },
                              state: String(r.state), passes: r.passes, failedStarts: Int(r.failed_starts),
                              cancelled: r.cancelled, resumed: r.resumed, threadsUsed: Int(r.threads_used),
                              wallSeconds: r.wall_seconds)
    }

    /// The performance cores: the carve's threads.
    public static func carvePerformanceThreads() -> Int { Int(topoptbridge.carve_performance_threads()) }

    /// About how much memory a carve run of this job takes, in GB: the engine's measured rule on the job's own grid
    /// (the part beside the job; no solve).
    public static func carveMemoryEstimateGB(jobPath: String) throws -> Double {
        var err = topoptbridge.BridgeError()
        let gb = topoptbridge.carve_memory_estimate_gb(std.string(jobPath), &err)
        if !err.ok { throw TopOptError(message: String(err.message)) }
        return gb
    }

    /// The same rule when only the resolution is known: a cube-shaped grid. Prefer the job's own figure.
    public static func carveMemoryEstimateGB(resolution: Int) -> Double {
        topoptbridge.carve_memory_estimate_gb_for_resolution(Int32(resolution))
    }

    /// A run's state from its files alone: "none", "done", "cancelled", "failed" or "stopped" (only "stopped" carries
    /// on). Never ask about a run this app is running now.
    public static func carveRunState(runsDir: String, run: String) throws -> String {
        var err = topoptbridge.BridgeError()
        let s = topoptbridge.carve_run_state(std.string(runsDir), std.string(run), &err)
        if !err.ok { throw TopOptError(message: String(err.message)) }
        return String(s)
    }
}
