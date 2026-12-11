// RunModel.swift — the M7.7 "run screen" state machine.
//
// Tapping Optimize hands the declared job to the core's minimize_plastic
// (ROADMAP M5.3) on a BACKGROUND queue, drives the progress bar from the M7.0a
// per-iteration callback, supports Cancel and "Run in Background" (a completion
// notification), and classifies the two failure modes the design renders as
// sheets — CG non-convergence (the core throws) and all-rungs-rejected — instead
// of alerts.
//
// The M7 /app/ verification standard is `xcodebuild test` on this package: all of
// the run LOGIC lives here (pure `RunProgress` math + `RunFailure` classification
// + the phase transitions) and is exercised headlessly through injected seams (a
// synchronous scheduler, a stub runner, a notifier spy). The SwiftUI RunScreen
// over this model, plus the real BGProcessingTask registration in the app target,
// are maintainer device QA — they carry no logic this file doesn't already test.

import Foundation
import TopOptKit
#if canImport(os)
import os
#endif

/// A fully-specified minimize_plastic run — the inputs `TopOptKit.minimizePlastic`
/// needs, gathered from the workspace (imported file, chosen material, resolution).
public struct RunRequest: Equatable, Sendable {
    /// The STL/STEP path the core reads.
    public let modelPath: String
    /// The TRUE source format the user imported ("3mf"), when `modelPath` is a
    /// working copy in a different format. The app normalises a 3MF import to an
    /// STL working copy so the optimize path never re-parses 3MF (handoff
    /// 2026-07-26-3mf-optimize-path); this preserves the provenance the worker's
    /// run_info records. Empty when `modelPath` IS the source (STL/STEP).
    public let sourceFormat: String
    public let material: String
    public let materialsPath: String
    public let rulesPath: String
    public let resolution: Int
    /// The project title, used in the completion-notification copy.
    public let projectName: String
    /// The user's declared load case (empty for a self-weight run): anchor faces +
    /// load groups (faces + model-frame force). Consumed on the load-case path
    /// (`minimizePlasticLoadCase` / the worker `loads` block) for BOTH a STEP part
    /// (B-rep face ids) and an STL/3MF part (segmentation pseudo-face ids — the
    /// face-id contract is shared, handoff 134 + the mesh-optimize work).
    public let anchorFaceIDs: [Int]
    public let loadGroups: [TopOptKit.LoadGroupSpec]
    /// ★ LOAD SCENARIOS (job `loads.scenarios`): sent only with 2+; `anchorFaceIDs`/`loadGroups` then mirror Scenario 1.
    public var scenarios: [LoadScenarioWire] = []
    /// ★ THE SAFETY MARGIN (SafetyMargin.swift): sent under TO-core's key once it is named, and only when not 150 %.
    public var safetyMargin: Double = SafetyMargin.defaultValue
    /// ★ EXACT PROTECT (job `keep_regions`, ProtectKeepRegions): the protected holes' and flat faces' regions. Empty ⇒ omitted.
    public var keepRegions: [KeepRegionSpec] = []
    /// ★ notes30 (his word 11-26: the print settings he set travel with the part): the solid top and bottom shell layers from
    /// the print settings (job `loads.top_solid_layers` / `bottom_solid_layers`, and their thickness `top_solid_mm` /
    /// `bottom_solid_mm` = layers × `layerHeightMM`), for the TO rebuild's printed grams. AppModel.makeRunRequest sets them.
    public var topSolidLayers: Int = PrintParams.fdmDefault.topLayers
    public var bottomSolidLayers: Int = PrintParams.fdmDefault.bottomLayers
    /// "Minimize plastic": on → the material-reduction ladder; off → one
    /// conservative variant that just handles the forces.
    public let minimizePlastic: Bool
    /// Print/build direction (model frame) for the interlayer-margin orientation.
    /// LEGACY: the core derives the SERVICE gravity as its unit negation, so this
    /// carries the service side. See `plateDirection` for the plate normal.
    public let buildDirection: SIMD3<Double>
    /// THE BUILD-PLATE NORMAL, separated (handoff 2026-08-01-build-direction-
    /// separation) — "which way is up on the printer", the question the app never
    /// asked. ZERO means the user declared none and the core applies its
    /// documented gravity fallback, i.e. the request is byte-identical to before
    /// this field existed. Part of the request identity: changing how the part
    /// sits on the plate changes the interlayer margin, so it must re-enable
    /// Optimize.
    public let plateDirection: SIMD3<Double>
    /// Ask the core for the ORIENTATION RANKING on this run (a post-pass costing
    /// 0.1-0.4% of the certification solve). A RECOMMENDATION only — it never
    /// moves a gate verdict. Off => no ranking and no new output at all.
    public let wantsOrientationRanking: Bool
    /// The M7.params user infill-density override (0–100 %), or < 0 for "no override".
    /// Threaded to the core through the bridge (`BridgeLoadCase.infill_percent`) for
    /// the M7.infill-margin ladder knockdown. Part of the request identity, so
    /// changing infill re-enables Optimize (it feeds the optimizer, unlike the other
    /// print parameters, which are slicer-settings overrides only).
    public let infillPercent: Int
    /// The user's perimeter wall-loop count from the Print Parameters sheet (handoff
    /// 2026-07-27-wall-loops-plumbing). Threaded to core through BOTH front-ends — the
    /// bridge (`BridgeLoadCase.wall_loops`) and the LAN job.json (`loads.wall_loops`) —
    /// for the width-aware knockdown's solid wall-ring term. Part of the request
    /// identity (it feeds the accept gate once armed, like `infillPercent`). A pre-
    /// PrintParams project decodes its params to `.fdmDefault` (3 walls) upstream, so
    /// this is never the buggy 0 that made run_info read `wall_loops: 0`.
    /// ★ THE PRINTER'S LAYER HEIGHT (mm), now carried to core. Captured on the
    /// print-params sheet since M7.params and persisted, but never SENT — so the
    /// grading law could not compare the lattice it produced against the profile it
    /// would be printed with (the overhang limit is c*W/h, and h was invisible).
    /// Defaulted so every existing call site is unchanged.
    public let layerHeightMM: Double

    public let wallLoops: Int
    /// The user's OUTER / INNER wall extrusion LINE WIDTHS (mm) from the Print Parameters
    /// sheet (handoff line-width-plumbing). Bead widths — a slicer setting, NOT the
    /// nozzle diameter. Threaded to core through BOTH front-ends — the bridge
    /// (`BridgeLoadCase.wall_line_width_{outer_,}mm`) and the LAN job.json
    /// (`loads.wall_line_width_{outer_,}mm`) — so the width-aware knockdown sizes the
    /// wall ring `outer + (wallLoops-1)·inner` from the user's real settings rather than
    /// the fixed 0.45 mm modelling assumption. Part of the request identity (they feed
    /// the accept gate once armed, like `wallLoops`), so editing them re-enables Optimize.
    public let wallLineWidthOuterMM: Double
    public let wallLineWidthInnerMM: Double
    /// The M7.dom-app design box (model space, mm) the optimizer may GROW material
    /// into beyond the import, or nil for the default no-box run (byte-identical to
    /// before). Consumed on the load-case path for STEP and mesh parts alike. Part of
    /// the request identity, so editing the box re-enables Optimize.
    public let designBox: TopOptKit.DesignBoxSpec?
    /// The M7.dom-app keep-out boxes (regions the optimizer must leave empty). Only
    /// meaningful alongside a `designBox`.
    public let keepOutBoxes: [TopOptKit.DesignBoxSpec]
    /// The "Keep clear" clearances (handoff 100): swept-cylinder bolt keep-outs for
    /// anchored bores + bounded-slab face clearances. Consumed on the load-case path
    /// for STEP and mesh parts alike. Part of the request identity, so editing a
    /// clearance re-enables Optimize (it forbids growth, changing the design).
    public let clearances: [TopOptKit.ClearanceSpec]
    /// The Face protections (handoff 124): faces whose OWN material the optimizer may
    /// not touch — the core freezes each face's part-solid skin FrozenSolid to
    /// `faceProtectionDepthMM`. Consumed on the load-case path for STEP and mesh parts
    /// alike. Part of the request identity, so protecting/un-protecting a face (or
    /// editing the global depth) re-enables Optimize (it changes what is preserved).
    public let faceProtections: [Int]
    /// The global preserve-depth (mm) — the fallback for a protect-only face;
    /// <= 0 means "use the core default". Part of the request identity.
    public let faceProtectionDepthMM: Double
    /// ★ PER-FACE preserve-depths (task 2026-08-12 §0a), parallel to
    /// `faceProtections`. For a face that is BOTH protected and latticed this is
    /// the depth the user dragged its lattice primitive to — the same number the
    /// region carries, so the barrier is exactly as deep as the lattice it feeds.
    /// Empty ⇒ every protection uses the global depth (the pre-task request,
    /// byte-identical). Part of the request identity.
    public let faceProtectionDepthsMM: [Double]
    /// ★ THE REGION LAYER (task 2026-08-14-face-regions §1) — the unions and the
    /// split cells the user authored, declared ONCE and referred to by id from
    /// the groups / anchors / protections below. Empty ⇒ no region edits ⇒ the
    /// emitted job is byte-identical to the one this project emitted before the
    /// region layer existed (bar R1). Part of the request identity: a union or a
    /// split changes what is selected, so it must re-enable Optimize.
    public let faceRegions: [FaceRegion]
    /// Regions tagged FIXTURE, alongside `anchorFaceIDs`.
    public let anchorRegionIDs: [RegionID]
    /// Regions whose own material the optimizer may not touch, and their
    /// per-region depths (mm; <= 0 ⇒ the global depth). Fifty sectors of a grid
    /// split each carrying their own depth is exactly this pair of lists.
    public let faceProtectionRegionIDs: [RegionID]
    public let faceProtectionRegionDepthsMM: [Double]
    /// The lattice block (handoff 2026-07-29-lattice-mode-ui), or nil for a non-lattice
    /// run (byte-identical to today, BAR U1). Present only when lattice mode is on AND the
    /// settings are runnable-as-certified (a core-certifiable topology within the core band
    /// and any real cells-per-member ceiling). Consumed on the LAN/worker path only — the
    /// worker's topopt-cli generates the streamed lattice artifact; the on-device bridge
    /// solver does not generate lattices, so the local path ignores it. Part of the request
    /// identity, so editing lattice settings re-enables Optimize.
    public let lattice: LatticeSpec?
    /// The owning project's id (handoff 119). Carried so a REMOTE run persists which
    /// project it belongs to (`PersistedRemoteJob.projectID`), letting a cold-launch
    /// re-attach reopen that project and land the streamed result in the normal
    /// workspace→results flow. NOT part of the request identity (it doesn't change the
    /// optimization) and unused by the local bridge path; nil for an ad-hoc run.
    public let projectID: UUID?

    /// ★ CAD-FACE PROJECTION ON EXPORT (task 2026-08-06-arm-projection-and-void-check).
    ///
    /// Mirrors core's `output.project_cad_faces`, which now defaults to TRUE. The
    /// app SENDS IT EXPLICITLY on every job rather than leaning on that default,
    /// so `run_info` records what was ASKED FOR and not merely what was assumed
    /// — the two are indistinguishable in a receipt otherwise, and this project
    /// has already spent a week on two front-ends quietly disagreeing about a
    /// setting (the dropped outer wall line width).
    ///
    /// Part of the request identity (synthesized `==`), like `wallLoops`, so
    /// flipping it re-enables Optimize instead of leaving a stale result on
    /// screen that was produced the other way.
    public let projectCADFaces: Bool

    /// ★ WHICH QUESTION THIS RUN ASKS CORE (maintainer, 2026-08-17: "a 'Lattice
    /// This' button ... which only lattices the selection and does not
    /// optimize").
    ///
    /// `"minimize_plastic"` is the optimize run and the DEFAULT, so every
    /// existing call site and every stored request means exactly what it did.
    /// `"lattice_part"` lattices the imported part with no optimization at all —
    /// core's own mode, added in this task, sharing the whole downstream
    /// pipeline (load case, certification solves, grading law, mesh emission).
    /// ★ A `var` DELIBERATELY, and the only one on this type. `withJobMode`
    /// copies the struct and changes this one field — a hand-written copy
    /// initializer over ~30 fields is exactly where a dropped key hides, and
    /// this codebase has already paid for one of those (the mesh-job-params
    /// skeleton). Still part of the synthesized `==`, so switching modes
    /// invalidates a stale result rather than reusing it.
    public var jobMode: String
    public var redesign: String = ""   // Flexible (PR #362) H56a: redesign to strengthen (overnight plan 2026-10-25) — loads.redesign; "" = no key (StrengthenRoute, RunRequest.forWorker)
    /// Release 26: stage 6's Generative search for a "Redesign to strengthen" run (`loads.generative`). Off by default;
    /// sent only beside `redesign` "strengthen". Part of the request identity, so turning it on re-runs.
    public var generative: Bool = false
    /// Release 27 item 2: Calm surface, Manual only (`plsm.calm`); nil = Off, no key. Part of the request identity.
    public var calmSurface: CalmSurface? = nil

    /// True for a STEP/STP part (B-rep source). NOT a proxy for "has a load case":
    /// an STL/3MF part also carries selectable faces (segmentation pseudo-faces,
    /// handoff 134) and runs the load-case path when one is declared. Kept only to
    /// preserve the STEP-always-load-case routing; the mesh path keys off the actual
    /// presence of anchors/loads instead (see `bridgeRunner`, `buildJobJSON`).
    public var isStepModel: Bool {
        let p = modelPath.lowercased()
        return p.hasSuffix(".step") || p.hasSuffix(".stp")
    }

    public init(modelPath: String, material: String, materialsPath: String,
                rulesPath: String, resolution: Int, projectName: String,
                anchorFaceIDs: [Int] = [], loadGroups: [TopOptKit.LoadGroupSpec] = [],
                minimizePlastic: Bool = true, buildDirection: SIMD3<Double> = SIMD3(0, 0, 1),
                plateDirection: SIMD3<Double> = SIMD3(0, 0, 0),
                wantsOrientationRanking: Bool = false,
                infillPercent: Int = -1,
                layerHeightMM: Double = PrintParams.fdmDefault.layerHeightMM,
                wallLoops: Int = PrintParams.fdmDefault.wallLoops,
                wallLineWidthOuterMM: Double = PrintParams.fdmDefault.wallLineWidthOuterMM,
                wallLineWidthInnerMM: Double = PrintParams.fdmDefault.wallLineWidthInnerMM,
                designBox: TopOptKit.DesignBoxSpec? = nil,
                keepOutBoxes: [TopOptKit.DesignBoxSpec] = [],
                clearances: [TopOptKit.ClearanceSpec] = [],
                faceProtections: [Int] = [], faceProtectionDepthMM: Double = -1,
                faceProtectionDepthsMM: [Double] = [],
                faceRegions: [FaceRegion] = [],
                anchorRegionIDs: [RegionID] = [],
                faceProtectionRegionIDs: [RegionID] = [],
                faceProtectionRegionDepthsMM: [Double] = [],
                projectID: UUID? = nil, sourceFormat: String = "",
                lattice: LatticeSpec? = nil,
                // Defaults to core's own default. A caller that says nothing gets
                // the armed posture, which is the whole point of arming it.
                projectCADFaces: Bool = true,
                jobMode: String = "minimize_plastic") {
        self.modelPath = modelPath
        self.sourceFormat = sourceFormat
        self.material = material
        self.materialsPath = materialsPath
        self.rulesPath = rulesPath
        self.resolution = resolution
        self.projectName = projectName
        self.anchorFaceIDs = anchorFaceIDs
        self.loadGroups = loadGroups
        self.minimizePlastic = minimizePlastic
        self.buildDirection = buildDirection
        self.plateDirection = plateDirection
        self.wantsOrientationRanking = wantsOrientationRanking
        self.infillPercent = infillPercent
        self.layerHeightMM = layerHeightMM
        self.wallLoops = wallLoops
        self.wallLineWidthOuterMM = wallLineWidthOuterMM
        self.wallLineWidthInnerMM = wallLineWidthInnerMM
        self.designBox = designBox
        self.keepOutBoxes = keepOutBoxes
        self.clearances = clearances
        self.faceProtections = faceProtections
        self.faceProtectionDepthMM = faceProtectionDepthMM
        self.faceProtectionDepthsMM = faceProtectionDepthsMM
        self.faceRegions = faceRegions
        self.anchorRegionIDs = anchorRegionIDs
        self.faceProtectionRegionIDs = faceProtectionRegionIDs
        self.faceProtectionRegionDepthsMM = faceProtectionRegionDepthsMM
        self.projectID = projectID
        self.lattice = lattice
        self.projectCADFaces = projectCADFaces
        self.jobMode = jobMode
    }

    /// The same request, asking a different question of core. A COPY rather than
    /// an in-place edit, so a request already handed to a runner cannot change
    /// mode underneath it.
    /// ★ #362 (12-11): the Lattice stage's run on a shape Send to Lattice sent — its result is the Lattice stage's (`RunModel`
    /// sets Topology's aside as a print file's run does). false on every other run.
    public var onSentShape = false
    public func onSentShapeRun() -> RunRequest { var copy = self; copy.onSentShape = true; return copy }

    public func withJobMode(_ mode: String) -> RunRequest {
        var copy = self
        copy.jobMode = mode
        return copy
    }
}

/// A snapshot of a running optimization, from the M7.0a callback (rung index,
/// rung count, OC iteration). The percentage + stage label are derived here so the
/// bar math is unit-tested, not buried in the view.
public struct RunProgress: Equatable, Sendable {
    /// 0-based index of the current volume-fraction rung.
    public let rung: Int
    /// Total rungs in the ladder (clamped ≥ 1).
    public let rungCount: Int
    /// 1-based OC iteration within the current rung (0 before the first callback).
    public let iteration: Int

    public init(rung: Int, rungCount: Int, iteration: Int) {
        self.rungCount = Swift.max(1, rungCount)
        self.rung = Swift.min(Swift.max(0, rung), self.rungCount - 1)
        self.iteration = Swift.max(0, iteration)
    }

    /// Iteration count at which the within-rung ramp reaches ~63% of the rung's
    /// span. SIMP/OC converges in tens–low-hundreds of iterations and the core
    /// exposes no iteration ceiling, so the bar ramps asymptotically within a rung
    /// (honest: it never claims a rung is done until the next rung begins) and
    /// steps cleanly at each rung boundary.
    static let iterationScale = 60.0

    /// Fraction complete, in `0 ..< 1`. Completed rungs contribute their full
    /// share; the current rung contributes a bounded ramp in its own share. Never
    /// reaches 1 — only a resolved run (`succeeded`) shows 100%.
    public var fractionComplete: Double {
        let perRung = 1.0 / Double(rungCount)
        let completed = Double(rung) * perRung
        let within = perRung * (1.0 - exp(-Double(iteration) / Self.iterationScale))
        return Swift.min(0.999, completed + within)
    }

    /// Whole-percent form for the big "NN%" readout.
    public var percent: Int { Int((fractionComplete * 100).rounded()) }

    /// The design's stage line (docs/design/TopOpt.dc.html `_stage`). The only
    /// signal the core emits is the per-OC-iteration tick, so the honest label
    /// names the rung and iteration rather than inventing voxelize/assemble phases.
    public var stageLabel: String {
        rungCount > 1
            ? "Result \(rung + 1) of \(rungCount) · SIMP iteration \(iteration)"
            : "SIMP iteration \(iteration)"
    }

    /// Fraction of the ladder DONE, measured by completed rungs only (0…1). Unlike
    /// `fractionComplete` this makes no within-rung claim: it steps at each variant
    /// boundary and sits flat while a rung runs (honest — handoff 086 made rung
    /// termination ADAPTIVE, so there is no in-advance sub-rung progress to show).
    /// The progress-readout surfaces (086-mma-plateau-termination) drive the honest
    /// determinate bar from THIS, and lean on the live elapsed/iteration ticks for
    /// the "it's alive" signal, rather than the fabricated `fractionComplete` ramp.
    public var rungFractionComplete: Double {
        Double(rung) / Double(rungCount)
    }

    /// An HONEST remaining-time estimate in seconds, or nil when there isn't yet
    /// enough measured history to project one. `elapsed` is total wall time since the
    /// run began; `currentRungElapsed` is how long THIS rung has been running. It
    /// averages the time per COMPLETED rung (rungs are the only durations we can
    /// actually measure — the bridge callback carries no per-iteration timing) and
    /// counts DOWN within a rung: `currentLeft` shrinks as the current rung runs, so
    /// the estimate never inflates while you wait. nil until ≥1 rung has finished —
    /// before the first variant lands there is no rung rate to extrapolate from, so
    /// the UI says "estimating" rather than inventing a number. Callers must present
    /// the result as an estimate (the maintainer's honesty constraint): it assumes
    /// later rungs cost about what earlier ones did, which is only roughly true.
    public func remainingEstimate(elapsed: TimeInterval,
                                  currentRungElapsed: TimeInterval) -> TimeInterval? {
        let completed = rung                       // 0-based index == finished rungs
        guard completed >= 1, elapsed > 0 else { return nil }
        let completedTime = Swift.max(0, elapsed - currentRungElapsed)
        let perRung = completedTime / Double(completed)
        guard perRung > 0 else { return nil }
        let notStarted = Swift.max(0, rungCount - completed - 1)
        let currentLeft = Swift.max(0, perRung - currentRungElapsed)
        return perRung * Double(notStarted) + currentLeft
    }
}

/// One TIMESTAMPED progress observation (handoff 111 — the honest ETA). The bridge
/// callback carries (rung, rungCount, iteration); `time` is when it was OBSERVED, in
/// seconds on any steady clock (production stamps `Date().timeIntervalSinceReferenceDate`;
/// the pure tests pass synthetic seconds). The ETA is derived from the SPACING of these
/// timestamps rather than accumulated wall-clock, so it survives a reconnect (the gap
/// is one measured interval, not double-counted elapsed time).
public struct RunProgressSample: Equatable, Sendable {
    public let time: TimeInterval
    public let rung: Int
    public let rungCount: Int
    public let iteration: Int
    public init(time: TimeInterval, rung: Int, rungCount: Int, iteration: Int) {
        self.time = time
        self.rungCount = Swift.max(1, rungCount)
        self.rung = Swift.min(Swift.max(0, rung), self.rungCount - 1)
        self.iteration = Swift.max(0, iteration)
    }
}

/// An honest remaining-time estimate (handoff 111): a magnitude, the BOUND it carries
/// (an upper bound before any rung finishes, else a live approximation), the smoothed
/// per-iteration rate it was built from, and the timestamp it was computed AT — so the
/// view ticks it down between events and dims it once the stream goes stale.
public struct RunETA: Equatable, Sendable {
    public enum Bound: Equatable, Sendable {
        /// Built on the iteration CAP (no rung has finished yet) → a true UPPER bound;
        /// the view labels it "≤ …". Plateau termination usually fires well before the
        /// cap, so the real time lands under this.
        case upper
        /// Built on OBSERVED iterations-per-rung (≥1 rung done) → a live approximation;
        /// the view labels it "~ …" and it updates each rung.
        case approximate
    }
    public let secondsRemaining: TimeInterval
    public let bound: Bound
    public let secondsPerIteration: TimeInterval
    public let asOf: TimeInterval
    public init(secondsRemaining: TimeInterval, bound: Bound,
                secondsPerIteration: TimeInterval, asOf: TimeInterval) {
        self.secondsRemaining = Swift.max(0, secondsRemaining)
        self.bound = bound
        self.secondsPerIteration = secondsPerIteration
        self.asOf = asOf
    }
}

/// The pure ETA estimator (handoff 111). Folds a sequence of timestamped progress
/// samples into a smoothed per-iteration rate (EMA) and a remaining-iteration count,
/// then multiplies. Two regimes:
///   * BEFORE the first rung finishes, the per-rung length is unknown, so it uses the
///     iteration CAP: `remainingIters = (cap − doneInRung) + cap × rungsLeft` — an
///     UPPER bound, labelled ≤ (plateau usually terminates a rung early).
///   * ONCE ≥1 rung has finished, it swaps the cap for the running MEAN of observed
///     iterations-per-rung — a live approximation, labelled ~ and refined each rung.
/// The rate EMA folds WITHIN-rung deltas only (a rung boundary spans a full FEA solve,
/// not one iteration) and rejects extreme outliers (a reconnect replay's giant Δtime),
/// so a dropped connection can't corrupt it. Pure + `Equatable`, so it is unit-tested by
/// feeding synthetic sequences and asserting the magnitude/bound transitions.
public struct RunETAEstimator: Equatable, Sendable {
    /// The core's per-rung SIMP safety cap (handoff 086: iter 100–145 typical, cap 200).
    /// Using the cap makes the pre-first-rung estimate a genuine upper bound.
    public static let iterationCap = 200
    /// EMA weight on the newest per-iteration sample — smooths jitter while still
    /// following a rung that genuinely runs slower or faster.
    public static let emaWeight = 0.3
    /// Warm-up: the per-iteration samples required before an ETA is offered (~5
    /// iterations); below this the rate is too noisy to project honestly.
    public static let warmupSamples = 4
    /// Reject a per-iteration sample whose rate exceeds this multiple of the running
    /// EMA — a reconnect gap (huge Δtime over a couple of iterations) is an outlier,
    /// not a real slowdown, and must not pull the estimate.
    public static let outlierFactor = 6.0

    private var ema: Double?
    private var sampleCount = 0
    private var last: RunProgressSample?
    private var completedRungIters: [Int] = []
    private var currentRungMaxIter = 0

    public init() {}

    /// Fold one sample into the running estimate.
    public mutating func ingest(_ s: RunProgressSample) {
        defer { last = s }
        guard let prev = last else {          // first sample: nothing to measure yet
            currentRungMaxIter = s.iteration
            return
        }
        guard s.time >= prev.time else { return }   // drop a stale / replayed event
        if s.rung != prev.rung {
            // Rung boundary: bank the rung that just finished (its final iteration
            // count) and start the new one. No per-iteration sample here — the interval
            // spans a full solve, not one iteration.
            if s.rung > prev.rung { completedRungIters.append(currentRungMaxIter) }
            currentRungMaxIter = s.iteration
        } else {
            currentRungMaxIter = Swift.max(currentRungMaxIter, s.iteration)
            let dIter = s.iteration - prev.iteration
            let dTime = s.time - prev.time
            if dIter > 0, dTime > 0 {
                let perIter = dTime / Double(dIter)
                if let e = ema, perIter > Self.outlierFactor * e {
                    // reconnect-sized outlier → ignore for the rate (but the sample's
                    // rung/iteration bookkeeping above still stands)
                } else {
                    ema = ema.map { Self.emaWeight * perIter + (1 - Self.emaWeight) * $0 } ?? perIter
                    sampleCount += 1
                }
            }
        }
    }

    /// The current estimate, or nil before warm-up (or with no rate yet).
    public var eta: RunETA? {
        guard let ema, let cur = last, sampleCount >= Self.warmupSamples else { return nil }
        let perRung: Double
        let bound: RunETA.Bound
        if completedRungIters.isEmpty {
            perRung = Double(Self.iterationCap)
            bound = .upper
        } else {
            perRung = Double(completedRungIters.reduce(0, +)) / Double(completedRungIters.count)
            bound = .approximate
        }
        let rungsLeft = Swift.max(0, cur.rungCount - cur.rung - 1)
        let remainingInCurrent = Swift.max(0, perRung - Double(cur.iteration))
        let remainingIters = remainingInCurrent + perRung * Double(rungsLeft)
        return RunETA(secondsRemaining: ema * remainingIters, bound: bound,
                      secondsPerIteration: ema, asOf: cur.time)
    }

    /// Fold an entire sequence — the pure entry point the tests drive.
    public static func estimate(from samples: [RunProgressSample]) -> RunETA? {
        var e = RunETAEstimator()
        for s in samples { e.ingest(s) }
        return e.eta
    }
}

/// A run failure the design renders as a sheet (ROADMAP M7.7: "not alerts").
public enum RunFailure: Equatable, Sendable {
    /// The core threw — e.g. CG non-convergence / singular system (the M3.1 guard).
    /// The associated string is the core diagnostic.
    case solver(String)
    /// No variant met the strength-margin gate (`acceptedCount == 0`). Acceptance
    /// is strength-margin ONLY (core policy: `variant.accepted = worst_case >=
    /// margin_stop`; min-feature is report-only, DECISIONS 2026-07-06), so a
    /// genuine all-rejected is always a strength failure.
    ///
    /// *** TWO NUMBERS, NOT ONE (handoff 2026-08-02-gate-diagnosis-
    /// recommendations). *** `worstMargin` is the design's OWN worst case;
    /// `effectiveMargin` is what the gate actually compared, after the sparse-infill
    /// knockdown. On the motivating run they were 2.7814 and 0.5759 - a factor of
    /// 4.8 apart - and only the second explains the refusal, so a sheet that shows
    /// one of them is showing the wrong one half the time. (`effectiveMargin`
    /// equals `worstMargin` on a solid print, where the knockdown is exactly 1.0.)
    ///
    /// `diagnosis` is the CORE's structured explanation: which term bound the
    /// verdict, and which settings were PRICED THROUGH THE REAL GATE and pass. nil
    /// on a run that did not arm it, and the copy then degrades to naming both
    /// numbers without claiming a cause.
    case allRejectedOnMargin(worstMargin: Double, effectiveMargin: Double,
                             minFeatureViolations: Int,
                             diagnosis: GateDiagnosis?)
    /// ★ R-07 (reviewer ruling 11-22): no version is left because the final check on each strong-enough version's PRINT FILE
    /// refused it (`FinalCheckWords`). `lines` name each one and why ("Version a: it prints in 2 pieces"); `lastTried` is the
    /// last design's own margin sentence when IT failed on strength (nil when it too was a refused file). Never the generic
    /// "not strong enough": the margins of a refused file passed.
    case allRefusedAtFinalCheck(lines: [String], lastTried: String?)
    /// ★ TO rebuild stages 1-2 (TrueLoadsReport): the run's report says why no version was kept, in plain words — the part
    /// as drawn is too weak (the pop-up offers Strengthen), it is too small for the nozzle, or the last version tried cut
    /// the load's path to every anchor. Only when its key is in the report (each is absent unless core's switch is on).
    case trueLoads(TrueLoadsFailure)
    /// ★ TO stage 5, section 7 (his yes 2026-11-29, "Yes, opens by itself"): core's one reason, in its words (FailureNotice):
    /// a run that ended on an error (the worker's error event, the iPad's bridge), or every version refused for a reason the
    /// catalogue words (the LAST refused version's block). RunScreen draws its own pop-up (FailureNoticeCard).
    case notice(FailureNotice)

    /// The strength-margin minimum every accepted variant must clear (core
    /// `MinimizePlasticOptions.margin_stop` default / ROADMAP M5.3).
    public static let marginStop = 1.5

    /// Shown when a run stalls in core setup/solve without ever emitting progress
    /// (the M7.diag setup-stall watchdog). Root-cause-agnostic and actionable so it
    /// is honest whatever the underlying stall is, and it frees Optimize to retry. It
    /// NAMES the grace it actually waited (an honest guard admits its own timeout) and
    /// points at "Keep waiting" for a run that may simply need longer.
    public static func stalledDuringSetup(graceSeconds: Double) -> String {
        "The optimizer stalled before it could take its first step, so the run was "
      + "stopped after \(gracePhrase(graceSeconds)) with no progress. This can happen "
      + "on a dense load scenario or a fine resolution — try the Fast resolution or a "
      + "simpler load scenario, then run again. If you think it just needs longer, tap "
      + "Keep waiting."
    }

    /// The design-box variant of `stalledDuringSetup`. The design box (growth
    /// space) is the confirmed trigger of the on-device stall — it makes the solver
    /// work on a much larger expanded grid — so when the stalled run used one, point
    /// the user straight at it (turning it off is the reliable workaround today).
    public static func stalledWithDesignBox(graceSeconds: Double) -> String {
        "The optimizer stalled before it could take its first step, so the run was "
      + "stopped after \(gracePhrase(graceSeconds)) with no progress. The growth space "
      + "(Allow growth here) makes this much more likely — try turning it off or making it "
      + "smaller, or use the Fast resolution, then run again. If you think it just "
      + "needs longer, tap Keep waiting."
    }

    /// Render a grace duration as human copy for the stall sheet: "45 seconds",
    /// "2 minutes", "2 minutes 30 seconds".
    public static func gracePhrase(_ seconds: Double) -> String {
        let total = Swift.max(0, Int(seconds.rounded()))
        if total < 60 { return "\(total) second\(total == 1 ? "" : "s")" }
        let m = total / 60, r = total % 60
        let mins = "\(m) minute\(m == 1 ? "" : "s")"
        return r == 0 ? mins : "\(mins) \(r) second\(r == 1 ? "" : "s")"
    }

    /// Substituted for an EMPTY core diagnostic so a genuine failure never renders
    /// a blank sheet (some core throws carry no `what()` text on device).
    public static let unknownSolverError =
        "The optimizer stopped with an unspecified error. Please try again, or try "
      + "a coarser resolution."

    /// Sheet headline.
    public var title: String {
        switch self {
        case .solver: return "Optimization couldn’t finish"
        case .allRejectedOnMargin: return "Not strong enough to print"
        case .allRefusedAtFinalCheck: return "No print file passed the final check"
        case .trueLoads(let f): return f.title
        case .notice(let n): return n.title
        }
    }

    /// Sheet body copy — names the failing check and the numbers.
    public var message: String {
        switch self {
        case .solver(let diagnostic):
            return diagnostic
        case .allRejectedOnMargin(let worstMargin, let effectiveMargin,
                                  let violations, let diagnosis):
            return Self.rejectionBody(worstMargin: worstMargin,
                                      effectiveMargin: effectiveMargin,
                                      violations: violations,
                                      diagnosis: diagnosis)
        case .allRefusedAtFinalCheck(let lines, let lastTried):
            var body = "The final check on the print file refused every version strong enough:"
            for l in lines { body += "\n• " + l }
            if let t = lastTried, !t.isEmpty {
                body += "\n\nThe last design the run tried: " + t.prefix(1).lowercased() + t.dropFirst()
            }
            return body
        case .trueLoads(let f):
            return f.message
        case .notice(let n):
            return n.cause + (n.fix.isEmpty ? "" : "\n\n" + FailureNoticeWords.tryThis + " " + n.fix)
        }
    }

    /// The sheet body for an all-rejected run.
    ///
    /// EVERY NUMBER HERE IS THE CORE'S. Nothing is re-derived app-side, and no
    /// setting is suggested that the core did not price through the real gate
    /// (`gate_margin_effective`) and confirm passes — which is exactly what the
    /// string this replaces did not do. It named a margin it had never seen (0.00×,
    /// a max over an empty array) and offered three fixes, two of which were wrong
    /// for the run it was shown on.
    static func rejectionBody(worstMargin: Double, effectiveMargin: Double,
                              violations: Int,
                              diagnosis: GateDiagnosis?) -> String {
        func x(_ v: Double) -> String { String(format: "%.2f", v) + "×" }
        let need = String(format: "%.1f", Self.marginStop) + "×"

        // A severed load path is not a strength verdict at all, and its numbers are
        // measurements of a structure that carries nothing. Say that first, and say
        // it INSTEAD of a margin sentence.
        if diagnosis?.binding == .loadPath {
            var severed = "This design has no connected path of printed material "
                        + "from the anchor to the load, so it carries nothing. The "
                        + "stresses and margins reported for it are measurements of "
                        + "a severed structure, not a strength result."
            if let reason = diagnosis?.noFixReason, !reason.isEmpty {
                severed += "\n\n" + reason.prefix(1).uppercased() + reason.dropFirst()
            }
            return severed
        }

        // BOTH numbers, always — they differ by the infill knockdown and only one
        // of them explains the refusal.
        var body: String
        if effectiveMargin < worstMargin - 1e-9 {
            body = "This design's own worst-case stress margin is \(x(worstMargin)). "
                 + "What the gate compared is \(x(effectiveMargin)) — the same margin "
                 + "after the sparse-infill knockdown"
            if let d = diagnosis, d.infillPercent < 100 {
                body += " at \(Int(d.infillPercent.rounded()))% infill"
            }
            body += " — and that is below the \(need) minimum."
        } else {
            body = "This design's worst-case stress margin is \(x(worstMargin)) — "
                 + "below the \(need) minimum, so it isn't strong enough to print."
        }

        if let d = diagnosis {
            // WHAT BOUND IT.
            switch d.binding {
            case .knockdown:
                body += " The part itself is strong enough; the infill is what "
                      + "rejected it."
            case .interlayer:
                body += " The binding failure mode is tension across the printed "
                      + "layers, not in-plane stress."
            case .inPlane:
                body += " The binding failure mode is in-plane (von Mises) stress."
            case .loadPath, .minFeature, .none:
                break
            }

            // WHAT WOULD FIX IT — only settings the core PRICED and confirmed.
            if d.noSettingFixesThis {
                body += "\n\n" + d.noFixReason.prefix(1).uppercased()
                      + d.noFixReason.dropFirst()
            } else if !d.recommendations.isEmpty {
                body += "\n\nWhat would fix it (each checked against the same gate "
                      + "that rejected this run):"
                for r in d.recommendations {
                    body += "\n• " + Self.recommendationLine(r)
                }
            }

            // PROVENANCE TRAVELS WITH THE ADVICE.
            let unsourced = d.inheritsUnsourcedZKnockdown
                || d.recommendations.contains { $0.inheritsUnsourcedZKnockdown }
            if unsourced {
                body += "\n\nNote: these figures divide by the material's "
                      + "layer-bond factor (z_knockdown), a conservative hand-tuned "
                      + "constant with no measured source for any material. Treat "
                      + "them as an ordering, not a calibration."
            }
        }

        if violations > 0 && diagnosis?.binding != GateDiagnosis.Term.minFeature {
            body += "\n\n(The \(violations) thin-feature warning"
                  + "\(violations == 1 ? " is" : "s are") advisory and did not "
                  + "cause this.)"
        }
        return body
    }

    /// One recommendation line. It always states the setting AND the margin the
    /// core measured under it, because "raise infill to 67%" is a suggestion and
    /// "raise infill to 67% → 1.53× at the gate" is a result.
    static func recommendationLine(_ r: GateDiagnosis.Recommendation) -> String {
        let at = String(format: "%.2f", r.marginAtProposal) + "×"
        switch r.lever {
        case "infill":
            return "Raise infill to \(r.proposedLabel) → \(at) at the gate."
        case "wall_loops":
            return "Use \(r.proposedLabel) → \(at) at the gate."
        case "build_orientation":
            return "Print it in a different orientation, build direction "
                 + "\(r.proposedLabel) → \(at) at the gate."
        case "volume_fraction":
            return "Keep more material (volume fraction \(r.proposedLabel)) → "
                 + "\(at) at the gate — that result was solved in this run."
        case "material":
            return "Print it in \(r.proposedLabel) → \(at) at the gate."
        case "resolution":
            return "Re-run at a voxel size of \(r.proposedLabel)."
        case "load":
            return "Declare a lighter load (\(r.proposedLabel)) → \(at) at the "
                 + "gate. This changes the requirement, not the part."
        default:
            return "\(r.parameter): \(r.proposedLabel) → \(at) at the gate."
        }
    }
}

/// Where the run phase transitions between: idle → running → one of succeeded /
/// cancelled / failed.
public enum RunPhase: Equatable, Sendable {
    case idle
    case running
    case succeeded
    case cancelled
    case failed

    /// The optimization is in flight (the progress card is shown).
    public var isRunning: Bool { self == .running }
}

/// Thread-safe cancellation flag. The optimize runs on a background queue and its
/// progress callback (also on that queue) reads this directly to decide whether to
/// keep going, so cancellation needs no cross-thread hop and no data race.
final class CancelToken: @unchecked Sendable {
    private let lock = NSLock()
    private var cancelled = false
    var isCancelled: Bool { lock.lock(); defer { lock.unlock() }; return cancelled }
    func cancel() { lock.lock(); cancelled = true; lock.unlock() }
}

/// Runs the optimize off the main thread and hops UI updates back. Injected so the
/// tests drive everything synchronously; production uses a background queue + main.
public protocol RunScheduler {
    func runInBackground(_ work: @escaping () -> Void)
    func runOnMain(_ work: @escaping () -> Void)
}

/// Production scheduler: a user-initiated background queue + the main queue.
public struct GCDRunScheduler: RunScheduler {
    private let queue: DispatchQueue
    public init(queue: DispatchQueue = DispatchQueue(label: "app.topopt.optimize", qos: .userInitiated)) {
        self.queue = queue
    }
    public func runInBackground(_ work: @escaping () -> Void) { queue.async(execute: work) }
    public func runOnMain(_ work: @escaping () -> Void) { DispatchQueue.main.async(execute: work) }
}

/// Test scheduler: run everything inline on the caller (the test's main thread).
public struct SynchronousRunScheduler: RunScheduler {
    public init() {}
    public func runInBackground(_ work: @escaping () -> Void) { work() }
    public func runOnMain(_ work: @escaping () -> Void) { work() }
}

/// The setup-stall watchdog (M7.diag — on-device optimize silent failure). A run
/// that never emits its first progress tick is stuck in the core setup/solve
/// (diagnosed: the production MultigridCG path, on a high-contrast 64³ system,
/// stagnates then runs an effectively-unbounded Jacobi-CG fallback — a core bug,
/// tracked for a core follow-up). That stall throws no exception, so without this
/// the run hangs at 0% forever and leaves Optimize greyed (`phase == .running`).
/// The watchdog is armed at `start`, DISARMED by the first sign of progress (so a
/// genuinely-progressing-but-slow run is never touched), and if it fires it turns
/// the stalled run into an honest failure sheet and re-enables Optimize.
///
/// Injected so tests drive it deterministically; production uses a real timer.
public protocol RunWatchdog {
    /// Arm a one-shot stall timer; invoke `onStall` on the main thread unless the
    /// returned handle is called first to cancel it. Called on the main actor.
    func arm(_ onStall: @escaping () -> Void) -> RunWatchdogCancel
    /// The grace this watchdog waits before firing — surfaced so the stall sheet can
    /// name the timeout it actually enforced ("an honest guard admits its own timeout").
    var graceSeconds: Double { get }
}

/// Cancels an armed watchdog (idempotent).
public typealias RunWatchdogCancel = () -> Void

/// Production watchdog: fire `onStall` after `graceSeconds` of no first progress.
/// The grace must clear the slowest LEGITIMATE first FEA solve (one solve runs
/// before the first OC-iteration tick) so it only ever trips a genuine LOCAL stall.
/// The default is the honest ~150s that window needs. It used to be band-aided up to
/// 1800s because REMOTE runs shared this same guard, and a queued (or long-first-
/// solve) remote run would otherwise trip it; remote no longer arms this watchdog
/// (see `RunModel.start(_:remote:)`), so the local grace is back to 150s.
public struct TimerRunWatchdog: RunWatchdog {
    public let graceSeconds: Double
    public init(graceSeconds: Double = 150) { self.graceSeconds = graceSeconds }
    public func arm(_ onStall: @escaping () -> Void) -> RunWatchdogCancel {
        let work = DispatchWorkItem(block: onStall)
        DispatchQueue.main.asyncAfter(deadline: .now() + graceSeconds, execute: work)
        return { work.cancel() }
    }
}

/// A watchdog that never fires (for tests / previews that don't exercise it).
public struct DisabledRunWatchdog: RunWatchdog {
    public init() {}
    public var graceSeconds: Double { .infinity }
    public func arm(_ onStall: @escaping () -> Void) -> RunWatchdogCancel { {} }
}

/// Side effects for the "Run in Background" affordance (ROADMAP M7.7). Injected so
/// the model is tested with a spy; the real implementation posts a local
/// notification (and the app target registers the BGProcessingTask).
public protocol RunNotifier {
    /// The user chose to keep the run going in the background.
    func willRunInBackground()
    /// The (backgrounded) run finished — post the completion notification.
    func runDidComplete(summary: String)
    /// ★ his notes 11-23 ("Tapping the notification should bring you RIGHT to the result screen"): the same, carrying where
    /// its result is (the version, and whether it opens in the Lattice stage). A notifier that only knows the summary posts it.
    func runDidComplete(summary: String, route: RunResultRoute?)
}

public extension RunNotifier {
    func runDidComplete(summary: String, route: RunResultRoute?) { runDidComplete(summary: summary) }
}

/// A notifier that does nothing (the default, and what headless tests use through
/// the spy). The workspace substitutes `LocalRunNotifier` on device.
public struct SilentRunNotifier: RunNotifier {
    public init() {}
    public func willRunInBackground() {}
    public func runDidComplete(summary: String) {}
}

#if canImport(UserNotifications)
import UserNotifications
#endif
#if canImport(UIKit)
import UIKit
#endif

/// The on-device "Run in Background" seam (ROADMAP M7.7): holds a background-
/// execution assertion so the in-flight run keeps going after the user leaves the
/// app, and posts a local notification when it finishes. All system objects are
/// touched lazily (only once the user backgrounds a run, always on the main
/// thread since RunModel is `@MainActor`), so constructing this off-device — or in
/// a SwiftUI preview — is harmless.
///
/// Our run is an in-memory computation, so an execution assertion
/// (`beginBackgroundTask`) is the fitting primitive to let it finish; a
/// `BGTaskScheduler`/BGProcessingTask cold-launch registration (for deferrable,
/// restartable work) is a maintainer device-QA decision, not wired here.
public final class LocalRunNotifier: RunNotifier {
    #if canImport(UIKit)
    private var backgroundTask: UIBackgroundTaskIdentifier = .invalid
    #endif

    public init() {}

    /// Notifications need an app bundle: a process without one (xctest hosting the real RootView) is refused by the system
    /// with an exception, so it asks nothing (B1's hosted tests). On the iPad the app always has one.
    static var hasAppBundle: Bool { Bundle.main.bundleURL.pathExtension == "app" }

    /// Ask for notification permission up front (handoff 121). A remote run can
    /// finish while the user is in the foreground OR via the cold-launch re-attach,
    /// and either fires a completion notification — so we request permission at app
    /// launch rather than only when a run is backgrounded. Idempotent; a denial just
    /// means no banners.
    public static func requestAuthorization() {
        #if canImport(UserNotifications)
        if Self.hasAppBundle { UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in } }
        #endif
    }

    public func willRunInBackground() {
        #if canImport(UserNotifications)
        if Self.hasAppBundle { UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in } }
        #endif
        #if canImport(UIKit)
        endAssertion()
        backgroundTask = UIApplication.shared.beginBackgroundTask(withName: "app.topopt.optimize") { [weak self] in
            self?.endAssertion()   // iOS reclaiming time — release cleanly
        }
        #endif
    }

    public func runDidComplete(summary: String) { runDidComplete(summary: summary, route: nil) }

    public func runDidComplete(summary: String, route: RunResultRoute?) {
        #if canImport(UserNotifications)
        if Self.hasAppBundle {
        let content = UNMutableNotificationContent()
        content.title = "TopOpt"
        content.body = summary
        content.sound = .default
        // ★ his notes 11-23: where the result is, so a tap opens it (RunNotificationRouter)
        if let route { content.userInfo = route.userInfo }
        UNUserNotificationCenter.current().add(
            UNNotificationRequest(identifier: UUID().uuidString, content: content, trigger: nil))
        }
        #endif
        #if canImport(UIKit)
        endAssertion()
        #endif
    }

    #if canImport(UIKit)
    private func endAssertion() {
        guard backgroundTask != .invalid else { return }
        UIApplication.shared.endBackgroundTask(backgroundTask)
        backgroundTask = .invalid
    }
    #endif
}

/// The run-screen state machine (ROADMAP M7.7).
@MainActor
public final class RunModel: ObservableObject {

    /// The current run phase; drives whether the progress card / a failure sheet
    /// is shown.
    @Published public private(set) var phase: RunPhase = .idle
    /// The latest progress snapshot while running (nil before the first callback).
    @Published public private(set) var progress: RunProgress?
    /// The failure to render as a sheet when `phase == .failed`.
    @Published public private(set) var failure: RunFailure?
    /// True only for a STALL failure (the setup-stall watchdog fired): the background
    /// solve was NOT cancelled, so the sheet offers "Keep waiting" to re-arm the guard
    /// and give it more time. Cleared when the run resolves, is dismissed, or resumes.
    @Published public private(set) var canKeepWaiting = false
    /// ★ notes29 (TOReview 11-25: the solver's switches are process-wide — one in-process solve at a time): a LOCAL run waits
    /// for a Flexible solve on this device (a squish sim, or core's Flexible runner) to leave core before it starts; its card
    /// says so in plain words (RunCardWords.waitingForFlexible). A run on a Mac never waits for it.
    @Published public private(set) var waitingForFlexible = false
    /// Whether the user asked to keep the run going in the background.
    @Published public private(set) var runningInBackground = false
    /// While running, whether the progress card is dismissed ("Run in Background"):
    /// the run keeps executing on the background queue and the workspace shows a
    /// small re-open chip instead of the full-screen card. Cleared when the run
    /// resolves so a failure sheet / success can surface.
    @Published public private(set) var isMinimized = false

    /// The outcome the results screen consumes. Updated INCREMENTALLY as variants
    /// stream in (progressive results), then replaced by the authoritative final
    /// outcome when the run resolves. `@Published` so the results screen grows live.
    @Published public private(set) var outcome: OptimizeOutcome? {
        didSet { outcomeIsPrintFile = LatticeSavedResult.opensInLattice(outcome) }   // ★ #362: the Lattice stage's (a sent shape's too)   // ★ notes25: read once, not on every look
    }

    /// ★ notes25 (his iPad notes 11-23, Img 4/5: "The results tab should ONLY be in the Lattice stage so that I can ALSO run TO
    /// results and have *them* be in the Topology stage - keeping both in the same version if I wanted to"): the version's
    /// result of the OTHER stage — a print file's (the Lattice stage's) while `outcome` is a Topology run's, or a Topology
    /// run's while `outcome` is a print file's. A run of one stage never retires the other's: as it starts, the result of its
    /// own stage comes forward into `outcome` (AJ1 holds it as before) and the other stage's waits here, with its retention
    /// pair; a run that produced nothing puts them back exactly as they were. `outcome` stays the LAST run's (results.plist);
    /// this one is saved beside it (ProjectStore.otherResultsURL).
    @Published public private(set) var otherOutcome: OptimizeOutcome? {
        didSet { otherIsPrintFile = LatticeSavedResult.opensInLattice(otherOutcome) }   // ★ #362
    }
    /// `outcome` is a print file's (the Lattice stage's), read once as it is set.
    public private(set) var outcomeIsPrintFile = false
    private var otherIsPrintFile = false
    /// The other stage's result's retention pair (a Topology run's; a print file reports none).
    @Published public private(set) var otherArtifacts: RelatticeArtifacts?
    /// The run in flight moved the two at its start (undone when it produced nothing of its own).
    private var movedAsideAtStart = false

    /// ★ notes25: the result a stage shows — the Lattice stage a print file's (`LatticeSavedResult.isPrintFile`), Topology
    /// every other (a Topology run's), whichever of the two places holds it.
    public func outcome(lattice: Bool) -> OptimizeOutcome? {
        if let o = outcome, outcomeIsPrintFile == lattice { return o }
        if let o = otherOutcome, otherIsPrintFile == lattice { return o }
        return nil
    }

    /// ★ notes27 (his print orientation, "Keep orientation"): a stage's result replaced by the check's (its own place —
    /// `outcome` or `otherOutcome`), outside any run; the other stage's result is left as it is.
    public func replaceOutcome(_ o: OptimizeOutcome, lattice: Bool) {
        guard phase != .running else { return }
        if outcome != nil, outcomeIsPrintFile == lattice { outcome = o; return }
        if otherOutcome != nil, otherIsPrintFile == lattice { otherOutcome = o; return }
        if outcome == nil { outcome = o } else { otherOutcome = o }
    }

    /// ★ notes25: the other stage's result read back from its version's folder beside `outcome` (persist-c), with its pair.
    public func restoreOtherOutcome(_ restored: OptimizeOutcome) {
        guard phase == .idle, otherOutcome == nil else { return }
        otherOutcome = restored
    }

    /// True while more variants may still arrive (the optimize is running behind an
    /// already-visible results screen). Drives an "optimizing more…" indicator.
    @Published public private(set) var isStreaming = false

    /// THE COMPLETED RUN'S RESULTS, HELD ACROSS A NEW RUN (task
    /// 2026-08-03-variant-entry-gating-and-retention, bar AJ1).
    ///
    /// `start` must clear `outcome`: streamed variants are APPENDED to it
    /// (`appendStreamed`), so leaving the previous run's variants in place would
    /// splice two runs' ladders into one list. But clearing it outright meant that
    /// a run which produced NOTHING — refused at the core's pre-flight, killed by a
    /// solver throw, cancelled before the first variant — destroyed hours of
    /// finished work that it never replaced. That is the reported data loss: the
    /// lattice page's "Optimize from scratch" starts a full ladder, the core
    /// refuses it up front when a design box is present, and the finished variants
    /// are gone before a single element was solved.
    ///
    /// So the completed outcome is MOVED here rather than dropped, and put back by
    /// `restorePreservedOutcome()` on every path that ends with no outcome of its
    /// own. A run that genuinely produced accepted variants releases it — that
    /// replacement is the user's own explicit Optimize, and it is the only thing
    /// that may retire a finished run.
    private var preservedOutcome: OptimizeOutcome?

    /// Whether the results currently on screen are the ones a NEW run failed to
    /// replace — so the UI can say "your previous results are still here" instead of
    /// letting them reappear unexplained. Cleared as soon as anything else happens.
    @Published public private(set) var restoredPreviousResults = false

    /// The machine this run was dispatched to, captured at `start` and stamped onto
    /// the outcome in `finish` (bar AJ5). nil ⇒ this device.
    private var dispatchedWorkerName: String?

    /// Whether the results on `outcome` came from a run this app RE-ATTACHED to
    /// rather than submitted. Such a run has no retention pair and can never gain
    /// one: the app no longer holds the document it sent, and the worker keeps
    /// `job.json` beside the run rather than in the served `out/`. The entry gate
    /// reads this so it can say THAT, instead of the "predates retention" sentence,
    /// which would be false.
    @Published public private(set) var wasReattached = false

    /// THE RETENTION PAIR FOR THE RESULTS CURRENTLY ON `outcome` — the exact job
    /// document that produced them and that run's `design.bin` (PR 274).
    ///
    /// It lives HERE, beside the outcome, for one reason: it must move exactly when
    /// the outcome moves. Held on the project instead, it drifted — a failed run
    /// would restore the previous variants (AJ1) while their retention pair had
    /// already been cleared, leaving reachable variants that claimed to have kept no
    /// design. The pair and the results it describes are one fact.
    @Published public private(set) var retainedArtifacts: RelatticeArtifacts?
    /// The pair the IN-FLIGHT run has reported so far (see `noteRetainedArtifacts`).
    private var pendingArtifacts: RelatticeArtifacts?
    /// The displaced run's pair, held for the same window `preservedOutcome` is.
    private var preservedArtifacts: RelatticeArtifacts?

    /// The in-flight run reported its retention pair. Called from the runner (off
    /// the main thread — the caller hops); it becomes `retainedArtifacts` only if
    /// this run goes on to produce accepted variants.
    ///
    /// REPORTED MORE THAN ONCE PER RUN (task 2026-08-03-variant-postprocessing-fix):
    /// the job document at submit, then the full pair after every streamed variant.
    /// A later report supersedes an earlier one — except that a JOB-ONLY report must
    /// never displace a pair that already has a design. Nothing reports in that
    /// order today; the guard is here so nothing can start to, silently.
    public func noteRetainedArtifacts(_ artifacts: RelatticeArtifacts) {
        guard phase == .running else { return }
        if !artifacts.hasDesign, pendingArtifacts?.hasDesign == true { return }
        pendingArtifacts = artifacts
    }

    /// HOW THE RESULTS SCREEN REACHES THIS RUN'S LATTICED MESHES (task
    /// 2026-08-07-lattice-variants-on-screen). A lattice optimize run leaves a
    /// multi-gigabyte latticed STL per rung on the worker; the app carries their
    /// masses and verdicts in the outcome and fetches a MESH only when one is
    /// selected, so it needs a live handle to the job long after the run resolved
    /// (by which point the re-attach record has been cleared).
    ///
    /// Unlike the retention pair this is NOT gated on the run producing accepted
    /// variants: it is just a job address, it holds nothing, and a run that
    /// produces nothing simply never has a latticed variant to ask about.
    @Published public private(set) var latticeMeshSource: LatticeMeshTransferring?

    public func noteLatticeMeshSource(_ source: LatticeMeshTransferring) {
        latticeMeshSource = source
    }

    /// Reinstate a pair loaded from disk beside restored results (persist-c).
    public func restoreArtifacts(_ artifacts: RelatticeArtifacts?) {
        guard phase == .idle else { return }
        // ★ notes25: the pair is a Topology run's — beside the other stage's result when that one is the Topology run's
        if outcome != nil, outcomeIsPrintFile, otherOutcome != nil { otherArtifacts = artifacts; return }
        retainedArtifacts = artifacts
    }

    /// Wall-clock instant the in-flight run started (set in `start`, cleared in
    /// `reset`). PRESENTATION-ONLY — it drives the progress readout's elapsed clock
    /// and the rung-rate ETA (run-progress-visibility task). It is deliberately NOT
    /// part of how runs persist or stream (that is the concurrent data-loss task's
    /// territory): nothing here reads or writes it except the readout. Because the
    /// RunModel is owned by the ProjectModel it survives a Home round-trip, so an
    /// 80-minute run backgrounded and reopened still shows a truthful elapsed time.
    @Published public private(set) var startedAt: Date?

    /// Wall-clock instant of the most recent live signal from the runner — a
    /// progress tick OR a streamed variant (set in `publish`/`appendStreamed`,
    /// cleared in `start`/`reset`). PRESENTATION-ONLY, like `startedAt`: it feeds
    /// the REMOTE run's "last update Xs ago" freshness cue (handoff 101,
    /// requirement 6) so a stalled worker reads as stale instead of an eternally-
    /// spinning pill. A local run updates it too (harmless — the readout only
    /// surfaces the cue for a remote run, via `remoteFreshnessNote`).
    @Published public private(set) var lastProgressAt: Date?

    /// The live remaining-time estimate (handoff 111), recomputed on every progress
    /// tick from the per-iteration event stream (`RunETAEstimator`). nil until warm-up.
    /// PRESENTATION-ONLY, like `startedAt` — the readout ticks it down between events
    /// and dims it when the stream goes stale. Both local and remote runs feed it,
    /// since both drive `publish`.
    @Published public private(set) var eta: RunETA?

    /// The per-iteration ETA estimator, folded in `publish` and reset per run.
    private var etaEstimator = RunETAEstimator()

    /// Instant this LOCAL run's solve began, for the outcome's carried `RunTiming`
    /// (handoff 134, item 1). Distinct from the presentation-only `startedAt` on
    /// purpose: this one becomes a DURABLE number on the result (persisted, shown on
    /// the summary), so its rules are stricter — it is consumed ONLY for a local run,
    /// where this process is the thing doing the solving and start→finish here IS the
    /// run. A REMOTE run never uses it: its client may have slept, been force-quit, or
    /// re-attached hours later, so the honest duration is the worker's own record
    /// (`RemoteRun.fetchTiming`), and this stamp is ignored rather than allowed to
    /// report when someone looked.
    private var localSolveStartedAt: Date?
    /// Clock for the local solve stamp. Injected so the duration is unit-testable
    /// without sleeping; production is `Date()`.
    private let clock: () -> Date

    /// The freshness cue for a REMOTE run's progress readout (handoff 101). Returns
    /// "last update Xs ago" once the gap since the last live signal exceeds ~2× the
    /// worker heartbeat (so a healthy sub-heartbeat cadence shows nothing), else
    /// nil. Pure + static so the threshold/format is unit-tested without a view or a
    /// clock; the RunScreen calls it with `lastProgressAt` only when the run is
    /// remote. The inactivity WATCHDOG (client liveness, in RemoteRunner) is a
    /// separate mechanism keyed off SSE pings; this is the USER-facing "is it still
    /// alive?" honesty cue keyed off visible progress.
    public static func remoteFreshnessNote(lastUpdate: Date?, now: Date = Date(),
                                           heartbeat: TimeInterval = 20) -> String? {
        guard let last = lastUpdate else { return nil }
        let dt = now.timeIntervalSince(last)
        guard dt >= 2 * heartbeat else { return nil }
        return "last update \(Int(dt.rounded()))s ago"
    }

    /// The optimize call. Injected for tests; defaults to the real bridge. Streams
    /// each accepted variant through `onVariant` (a one-variant partial outcome) as
    /// it completes, then returns the full final outcome.
    public typealias Runner = (RunRequest,
                               _ progress: @escaping (_ rung: Int, _ rungCount: Int, _ iteration: Int) -> Bool,
                               _ onVariant: @escaping (OptimizeOutcome) -> Void)
                               throws -> OptimizeOutcome
    var runner: Runner
    /// Hosted tests only (the whole-app build, B1): when set, every run starts with this instead of the runner the workspace
    /// picked (the bridge or the Mac), so a test lands a run through the REAL Optimize click. The app never sets it.
    nonisolated(unsafe) static var hostedTestRunner: Runner?

    /// ★ B1 (ledger O1, approved design 2026-11-02: "an engine failure is one plain line on the button that failed, never
    /// the raw engine text in a card"): this failure is the ENGINE's own text (the runner threw). RunScreen draws no card
    /// for it; the workspace dismisses it and the button that started the run says so in one line. The text is kept for
    /// B2's (i). A stall ("Keep waiting") and "Not strong enough to print" are app words and stay sheets (question to the
    /// reviewer, 2026-11-03).
    @Published public private(set) var failureShowsOnButton = false
    /// The engine's own words for the last such failure (for B2's (i); never drawn in a card).
    @Published public private(set) var lastEngineFailureText: String?
    /// ★ notes25: the error itself (a print file's refusal carries the engine's own reason and where: the pop-up's Show me).
    public private(set) var lastEngineError: Error?

    private let scheduler: RunScheduler
    private let notifier: RunNotifier
    private let watchdog: RunWatchdog
    private var token = CancelToken()
    /// Cancels the armed setup-stall watchdog; nil when none is armed.
    private var watchdogCancel: RunWatchdogCancel?
    /// The in-flight request, so a watchdog stall can tailor its message (e.g. name
    /// the design box, the confirmed on-device stall trigger). Cleared when the run
    /// resolves.
    private var runningRequest: RunRequest?
    /// ★ his 11-21 ("Change the words"): the running request's mode, so the run card names what runs (`RunCardWords`).
    public var runningJobMode: String? { runningRequest?.jobMode }
    /// Whether the in-flight run is REMOTE (set per run in `start`). A remote run does
    /// NOT arm the local setup-stall watchdog: its liveness — queue-awareness and the
    /// heartbeat/probe loop — is owned by `RemoteRun` (handoff 129).
    private var isRemoteRun = false
    /// ★ his notes 11-23: the run (in flight, or the last one) is on a Mac — the app holds background time for the whole of it.
    public var isRemote: Bool { isRemoteRun }
    /// ★ his notes 11-23: the last run's mode ("lattice_file": the Lattice button's print file), kept after it resolves.
    public private(set) var lastJobMode: String?

    #if canImport(os)
    private static let log = Logger(subsystem: "app.topopt", category: "run")
    #endif

    public init(scheduler: RunScheduler = GCDRunScheduler(),
                notifier: RunNotifier = SilentRunNotifier(),
                watchdog: RunWatchdog = TimerRunWatchdog(),
                runner: @escaping Runner = RunModel.bridgeRunner,
                clock: @escaping () -> Date = { Date() }) {
        self.scheduler = scheduler
        self.notifier = notifier
        self.watchdog = watchdog
        self.runner = runner
        self.clock = clock
    }

    /// Diagnostic log hop (M7.diag). os_log on Apple → Console.app + Xcode; a
    /// no-op elsewhere. Used to record WHY a run failed, so a device failure is
    /// never silent even before the UI sheet renders.
    private func diag(_ message: String) {
        #if canImport(os)
        Self.log.error("\(message, privacy: .public)")
        #endif
    }

    /// The default runner: drive `minimize_plastic` with the M7.0a progress
    /// callback (which doubles as the cancellation signal — returning `false`
    /// stops the run).
    /// ★ LATTICE ON DEVICE (maintainer, 2026-08-17: "Can you please make it run
    /// on the iPad as well. I imagine that the lattice work is much less
    /// intensive than optimization").
    ///
    /// ★ HE IS RIGHT ABOUT THE COST, AND THAT IS WHY THIS IS VIABLE. A lattice
    /// run has NO LADDER — a small fixed number of certification solves, minutes
    /// rather than hours, which is exactly why `RelatticeRunner` polls instead of
    /// streaming. There was never a performance reason for it to be LAN-only;
    /// there was a PLUMBING one: `jobMode` reached core through the job document,
    /// and only the LAN path wrote a job document. Now both do.
    ///
    /// ★ THE SAME DOCUMENT, NOT A SECOND MAPPING. This writes
    /// `RemoteRun.buildJobJSON(request)` — the very bytes the worker would have
    /// been sent — into a temp directory and hands it to core's own parser. An
    /// on-device lattice and a worker lattice are therefore the same run by
    /// construction. Every other on-device entry point re-authors the load case
    /// from a flat parameter list, which is how the two front-ends drifted before.
    static func latticeBridgeRunner(_ request: RunRequest,
                                    _ progress: @escaping (Int, Int, Int) -> Bool,
                                    _ onVariant: @escaping (OptimizeOutcome) -> Void)
        throws -> OptimizeOutcome {
        let fm = FileManager.default
        let modelURL = URL(fileURLWithPath: request.modelPath)
        // `job.model` is resolved against `job_dir`, and the emitted document
        // names the model by its LAST COMPONENT — so the job must live beside the
        // part. The imported part is inside the app's own container, which is
        // writable; the OUTPUT goes to a temp directory so a run never writes
        // into the project.
        let jobDir = modelURL.deletingLastPathComponent()
        let jobURL = jobDir.appendingPathComponent("lattice_job.json")
        let outDir = fm.temporaryDirectory
            .appendingPathComponent("lattice-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: outDir, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: jobURL) }

        try RemoteRun.buildJobJSON(request).write(to: jobURL)
        // One coarse tick: this path has no per-iteration callback to relay — a
        // lattice job runs certification solves, not optimizer iterations — and
        // reporting fake progress would be worse than reporting none.
        _ = progress(0, 1, 0)

        let r = try TopOptKit.runLatticeJob(
            jobPath: jobURL.path, jobDir: jobDir.path, outDir: outDir.path,
            materialsPath: request.materialsPath, rulesPath: request.rulesPath)
        guard let mesh = r.meshPaths.first else {
            throw RemoteRunError(
                "the lattice run produced no mesh — see the run's report for why")
        }
        do {
            return try TopOptKit.latticeOutcome(meshPath: mesh, result: r)
        } catch {
            // ★★★ THE LATTICE STL IS A SOUP, AND THE SOLID IMPORTER MAY REFUSE IT
            // (found 2026-08-24: two overlapping declared regions → the shared
            // sheets are written once per region, and the repair correctly reports
            // "an edge shared by more than two triangles remains" — measured 17,172
            // duplicated triangles and 194 residual T-junction edges on his own
            // part). That refusal is about making a SOLID; nothing here needs one.
            // The certification already ran inside core, and the mesh is only the
            // picture — so fall back to the same raw parse the RELATTICE path has
            // always displayed the soup with (`RelatticeRunner` →
            // `MeshExport.parseBinarySTL`). The LAN and on-device lattice runs now
            // agree about what this file is.
            let raw = MeshExport.parseBinarySTL(
                try Data(contentsOf: URL(fileURLWithPath: mesh)))
            guard !raw.indices.isEmpty else { throw error }
            NSLog("DIAG latticeOutcome solid import refused (\(error)); "
                  + "displaying the soup raw: \(raw.indices.count / 3) triangles")
            return TopOptKit.latticeOutcome(result: r,
                                            meshVertices: raw.vertices,
                                            meshIndices: raw.indices)
        }
    }

    public static func bridgeRunner(_ request: RunRequest,
                                    _ progress: @escaping (Int, Int, Int) -> Bool,
                                    _ onVariant: @escaping (OptimizeOutcome) -> Void) throws -> OptimizeOutcome {
        // ★ Core's receipts name the core this app links (#358): stated once, before a run.
        CoreBuildIdentity.state()
        // ★ TO stage 5, section 7: the iPad's run says its failure in the same pop-up as the Mac's (`onEngineFailure` below)
        do {
        // ★ THE MODE DECIDES WHICH RUN THIS IS (maintainer, 2026-08-17). Routed
        // HERE, at the one on-device entry point every caller already goes
        // through, so a lattice request cannot reach the optimizer by taking a
        // different path in. Before this the field existed and nothing local read
        // it — an on-device "Lattice" would have silently optimized.
        if request.jobMode == "lattice_part" || request.jobMode == "lattice_variant" {
            return try latticeBridgeRunner(request, progress, onVariant)
        }
        // Optimize under the user's declared load case (anchors/loads → clamps +
        // tractions) whenever the request carries one. This is a STEP part OR an
        // STL/3MF part with a selected load case: handoff 134 made the bridge's
        // load-case pipeline OCCT-free and mesh-capable (`import_part_file_resolved`
        // + tag/mask on pseudo-faces), so a mesh's pseudo-face anchors/loads drive
        // the SAME builder a STEP part's B-rep faces do. Gating this on `isStepModel`
        // alone silently dropped a mesh's load case to self-weight (the local twin of
        // the mesh-job-params job.json bug). A part with NO declared load case (no
        // anchors, no load groups) still takes the self-weight ladder (§5) — the only
        // option for a bare STL with no face selection.
        let hasLoadCase = !request.anchorFaceIDs.isEmpty || !request.loadGroups.isEmpty
            || !request.faceRegions.isEmpty
        let calm = request.calmSurface?.bridgeCalm ?? (weight: 0, lengthMM: 0)
        if request.isStepModel || hasLoadCase {
            return try TopOptKit.minimizePlasticLoadCase(
                stepPath: request.modelPath, material: request.material,
                materialsPath: request.materialsPath, rulesPath: request.rulesPath,
                resolution: request.resolution, anchorFaceIDs: request.anchorFaceIDs,
                loadGroups: request.loadGroups, minimizePlastic: request.minimizePlastic,
                buildDirection: request.buildDirection,
                plateDirection: request.plateDirection,
                wantsOrientationRanking: request.wantsOrientationRanking,
                infillPercent: request.infillPercent,
                wallLoops: request.wallLoops,
                wallLineWidthInnerMM: request.wallLineWidthInnerMM,
                wallLineWidthOuterMM: request.wallLineWidthOuterMM,
                designBox: request.designBox, keepOutBoxes: request.keepOutBoxes,
                clearances: request.clearances,
                faceProtections: request.faceProtections,
                faceProtectionDepthMM: request.faceProtectionDepthMM,
                faceProtectionDepthsMM: request.faceProtectionDepthsMM,
                // ★ THE REGION LAYER reaches the ON-DEVICE run (task
                // 2026-08-14-face-regions). The LAN job.json and this call now
                // carry the same regions; JobJSONEquivalenceTests asserts they
                // agree, the way it already does for the wall widths.
                faceRegions: FaceRegionSend.onWire(request).map(TopOptKit.FaceRegionSpec.init(region:)),   // ★ his 11-16: only the pieces it uses
                anchorRegionIDs: request.anchorRegionIDs,
                faceProtectionRegionIDs: request.faceProtectionRegionIDs,
                faceProtectionRegionDepthsMM: request.faceProtectionRegionDepthsMM,
                // ★ release 27: the Calm surface on the device too (RemoteRunner sends it as plsm.calm)
                calmWeight: calm.weight, calmLengthMM: calm.lengthMM,
                progress: progress, onVariant: onVariant)
        }
        return try TopOptKit.minimizePlastic(
            stlPath: request.modelPath, material: request.material,
            materialsPath: request.materialsPath, rulesPath: request.rulesPath,
            resolution: request.resolution, calmWeight: calm.weight, calmLengthMM: calm.lengthMM,
            progress: progress, onVariant: onVariant)
        } catch let e as TopOptError {
            throw onEngineFailure(e)
        }
    }

    /// ★ TO stage 5, section 7: the engine refused the iPad's run. The bridge hands back core's text only (its guard; the
    /// `failure` block is the CLI's), so the notice is named from that text (FailureNotice.fromEngineMessage) — the same
    /// centred pop-up the Mac's run opens, the engine's words behind its (i).
    static func onEngineFailure(_ e: TopOptError) -> FailureNoticeError {
        let words = e.message.trimmingCharacters(in: .whitespacesAndNewlines)
        let said = words.isEmpty ? RunFailure.unknownSolverError : words
        return FailureNoticeError(FailureNotice.fromEngineMessage(said), message: said)
    }

    // MARK: - Lifecycle

    /// Start an optimize on a background queue. No-op if one is already running.
    /// Restore persisted results (persist-c) into an idle run so the workspace shows
    /// them immediately on reopen — no side effects (phase stays `.idle`, no
    /// notifier). A later Optimize resets and re-runs as normal. No-op if a run is
    /// active or results already loaded (e.g. reopened within the same launch).
    public func restoreOutcome(_ restored: OptimizeOutcome) {
        guard phase == .idle, outcome == nil else { return }
        outcome = restored
    }

    /// Start an optimize. `remote` marks a run offloaded to a LAN worker: such a run
    /// does NOT arm the local setup-stall watchdog (handoff 129) — `RemoteRun` owns its
    /// liveness (a QUEUED job is held open indefinitely by the worker's heartbeat, and
    /// the run fails loudly only when the worker is unreachable, i.e. heartbeats AND
    /// probes both absent). A LOCAL run begins solving immediately, so it arms the
    /// guard here with the honest ~150s grace.
    ///
    /// `workerName` names the LAN worker this run was dispatched to (bar AJ5); nil
    /// means this device. It is stamped onto the outcome in `finish` so a finished
    /// run can always say which machine solved it.
    public func start(_ request: RunRequest, remote: Bool = false,
                      workerName: String? = nil, reattached: Bool = false) {
        guard phase != .running else { return }
        phase = .running
        progress = nil
        failure = nil
        failureShowsOnButton = false   // ★ B1 (O1)
        canKeepWaiting = false
        waitingForFlexible = false   // ★ notes29
        // ★ notes25: the other stage's result steps aside (never retired by this run); this run's own stage's comes forward
        moveAsideTheOtherStage(lattice: request.jobMode == LatticeFileButton.jobMode || request.onSentShape)   // ★ #362
        // AJ1: HOLD the finished run's variants rather than dropping them. `outcome`
        // still has to be cleared (streamed variants append to it), but a run that
        // ends up producing nothing puts these back — see `preservedOutcome`.
        if let finished = outcome, finished.variants.contains(where: { $0.accepted }) {
            preservedOutcome = finished
            preservedArtifacts = retainedArtifacts
        }
        restoredPreviousResults = false
        outcome = nil
        retainedArtifacts = nil
        pendingArtifacts = nil
        dispatchedWorkerName = remote ? workerName : nil
        wasReattached = reattached
        isStreaming = true
        startedAt = Date()      // anchor the elapsed clock / ETA (presentation-only)
        lastProgressAt = Date() // seed the freshness cue (presentation-only)
        localSolveStartedAt = clock()   // the DURABLE local-solve stamp (134) — see the property
        etaEstimator = RunETAEstimator()   // fresh per-iteration ETA history
        eta = nil
        runningInBackground = false
        isMinimized = false

        let token = CancelToken()
        self.token = token
        runningRequest = request
        lastJobMode = request.jobMode
        let runner = Self.hostedTestRunner ?? self.runner
        let scheduler = self.scheduler

        // Arm the setup-stall watchdog — LOCAL runs only (handoff 129). A local run is
        // already solving, so a 0%-forever hang is the core MultigridCG→Jacobi stall
        // (no exception to surface). A REMOTE run's liveness is `RemoteRun`'s job: it
        // consumes the worker's queued/solving state (POST /jobs response + GET /jobs
        // probes) so a queued job holds fire indefinitely, and it defers to the SSE
        // heartbeat — failing only when heartbeats are ALSO absent (a live worker with
        // no progress is a long first solve, which the freshness UI communicates).
        // Arming this local guard for remote too was the latent bug the 1800s band-aid
        // hid: a queued/long remote run tripping it would cancel the token → RemoteRun
        // reads a user-cancel → DELETEs the Mac's job. So remote does not arm it.
        watchdogCancel?()
        isRemoteRun = remote
        if !remote {
            watchdogCancel = watchdog.arm { [weak self] in self?.watchdogFired(token) }
        }

        scheduler.runInBackground { [weak self] in
            // ★ notes29: while it waits for a Flexible solve, its card says so (and stops saying so once it holds core)
            let flexCore = remote ? nil : FlexibleCoreGate.claimForRun(waiting: {
                scheduler.runOnMain { guard let s = self, s.token === token else { return }; s.waitingForFlexible = true }
            }); defer { flexCore?.leave() }   // Flexible (PR #362, batch G): a LOCAL run claims core's matrix-free pool (waits while a squish sim holds it; FlexibleCoreGate)
            if flexCore?.waited == true {
                scheduler.runOnMain { guard let s = self, s.token === token else { return }; s.waitingForFlexible = false }
            }
            if (flexCore?.waitedS ?? 0) > 0.05 { scheduler.runOnMain { guard let s = self, s.token === token, s.watchdogCancel != nil else { return }; s.watchdogCancel?(); s.watchdogCancel = s.watchdog.arm { [weak s] in s?.watchdogFired(token) } } }   // Flexible (batch G): the wait never eats the stall watchdog's grace — re-armed after it
            let result: Result<OptimizeOutcome, Error>
            do {
                let o = try runner(request, { rung, count, iter in
                    // Publish the snapshot on main (fire-and-forget); the keep-going
                    // decision reads the token directly — thread-safe, no hop.
                    scheduler.runOnMain { self?.publish(RunProgress(rung: rung, rungCount: count, iteration: iter)) }
                    return !token.isCancelled
                }, { partial in
                    // Progressive results: a variant finished — append it on main so
                    // the results screen can show the first one while the rest run.
                    scheduler.runOnMain { self?.appendStreamed(partial) }
                })
                result = .success(o)
            } catch {
                result = .failure(error)
            }
            scheduler.runOnMain { self?.finish(request, token, result) }
        }
    }

    /// Re-anchor the in-flight ELAPSED clock to when the run actually began, for a
    /// re-attach (handoff 134). `start` anchors it to "now", which for a re-attached
    /// run means the moment the CLIENT arrived — so a run 10 hours into its solve read
    /// "0:03" while the Mac had been at it all night. The persisted submit time is the
    /// client's best honest knowledge of when the run began; the readout then says how
    /// long THE RUN has been going, not how long you have been watching it. Ignored for
    /// a future date (a clock skew must not produce a negative clock) and only while
    /// running. PRESENTATION-ONLY, like `startedAt` itself — the DURABLE duration on
    /// the result comes from the worker's own record (`RunTiming`), never from here.
    public func anchorElapsed(to began: Date) {
        guard phase == .running, began <= Date() else { return }
        startedAt = began
    }

    /// The setup-stall watchdog fired: the run produced no progress and no streamed
    /// variant within the grace period, so it is stuck in core setup/solve (no
    /// exception thrown). Convert it to an honest failure sheet — but only if this
    /// is STILL the run that armed it (`token`) and it truly never came alive.
    private func watchdogFired(_ token: CancelToken) {
        guard token === self.token, phase == .running, progress == nil,
              (outcome?.variants.isEmpty ?? true) else { return }
        // Do NOT cancel the token here (handoff 129): the run may simply be slow, and
        // the sheet offers "Keep waiting" (`keepWaiting`) which re-arms this guard to
        // give the still-running background solve more time. The token is cancelled
        // only when the user ABANDONS the run (dismissFailure / Try Again).
        let hadDesignBox = runningRequest?.designBox != nil
        let grace = watchdog.graceSeconds
        diag("run stalled during setup — no progress within \(Int(grace))s (designBox=\(hadDesignBox)); surfacing a failure sheet with Keep-waiting")
        // The preserved previous results are deliberately NOT put back here: this
        // sheet offers "Keep waiting", and the still-running solve would then append
        // its streamed variants onto them. They come back in `dismissFailure`, which
        // is where the stalled run is actually abandoned.
        outcome = nil
        failure = .solver(hadDesignBox ? RunFailure.stalledWithDesignBox(graceSeconds: grace)
                                       : RunFailure.stalledDuringSetup(graceSeconds: grace))
        canKeepWaiting = true
        phase = .failed
        isStreaming = false
        isMinimized = false
        watchdogCancel = nil
    }

    /// "Keep waiting" from the stall sheet (an honest guard admits its own timeout).
    /// The grace expired but the background solve was never cancelled, so give it
    /// another grace period rather than abandoning it: re-arm the watchdog against the
    /// SAME run token and return to the running card.
    public func keepWaiting() {
        guard phase == .failed, canKeepWaiting else { return }
        canKeepWaiting = false
        failure = nil
        phase = .running
        isStreaming = true
        lastProgressAt = Date()   // reset the freshness cue for the extended wait
        let token = self.token
        watchdogCancel?()
        watchdogCancel = watchdog.arm { [weak self] in self?.watchdogFired(token) }
    }

    /// Cancel any armed watchdog (idempotent).
    private func disarmWatchdog() {
        watchdogCancel?()
        watchdogCancel = nil
    }

    /// Append a streamed variant (a one-variant partial outcome carrying the run's
    /// grid metadata) to the growing `outcome`, so the results screen shows the
    /// first optimized variant as soon as it lands (progressive results).
    private func appendStreamed(_ partial: OptimizeOutcome) {
        guard phase == .running else { return }   // ignore ticks after resolve/reset
        disarmWatchdog()                          // a streamed variant is progress
        lastProgressAt = Date()                   // a live signal → freshness cue
        var variants = outcome?.variants ?? []
        variants.append(contentsOf: partial.variants)
        outcome = OptimizeOutcome(
            variants: variants, stoppedOnMargin: false, cancelled: false,
            acceptedCount: variants.count, voxelVolumeMM3: partial.voxelVolumeMM3,
            gridNx: partial.gridNx, gridNy: partial.gridNy, gridNz: partial.gridNz,
            gridOrigin: partial.gridOrigin, spacing: partial.spacing,
            // Carry the remote flag so the live/progressive results screen renders
            // the worker-unavailable fields (mass/stress/flex/playback) as n/a from
            // the first streamed variant, not just after the run resolves (097).
            computedRemotely: partial.computedRemotely)
        // `progress` is deliberately KEPT (handoff 089). Clearing it here bought
        // nothing — the running card yields on `outcome` having variants, not on
        // progress (RunScreen) — and it cost the readout its rung: it forced the
        // readout to latch the last non-nil snapshot in view-local @State, and that
        // latch silently misses the rung whenever this append lands in the SAME
        // runloop turn as the tick before it (SwiftUI then only ever observes
        // nil → nil, `remainingEstimate` never sees a completed rung, and the ETA
        // reads "estimating…" for the rest of an 80-minute run). Holding the last
        // snapshot lets the readout read the model instead of latching a copy.
    }

    /// Request cancellation of the in-flight run (the callback returns `false` on
    /// its next tick; the core returns a cancelled outcome cleanly, M7.0a).
    public func cancel() {
        guard phase == .running else { return }
        disarmWatchdog()
        token.cancel()
    }

    /// Keep the run going in the background: dismiss the progress card (the run
    /// continues on the background queue), take a background-execution assertion,
    /// and arm the completion notification. The workspace shows a re-open chip.
    public func runInBackground() {
        guard phase == .running else { return }
        isMinimized = true
        // ★ his iPad (2026-10-26): reopening the card and hiding it again must work every time; arm the notifier once
        guard !runningInBackground else { return }
        runningInBackground = true
        notifier.willRunInBackground()
    }

    /// The card's "In Background" button is enabled whenever a run is going, including after he reopens the card.
    public var canSendToBackground: Bool { phase == .running }

    /// Re-open the full progress card for a minimized in-flight run.
    public func restore() {
        guard phase == .running else { return }
        isMinimized = false
    }

    /// Dismiss a failure sheet back to idle (the workspace stays put so the user
    /// can adjust the load case and retry).
    public func dismissFailure() {
        guard phase == .failed else { return }
        // A stall left the background solve RUNNING (watchdogFired doesn't cancel).
        // Dismissing it — Close, or Try Again which starts a fresh run — abandons that
        // stuck run, so cancel its token now (best-effort; the orphan may never poll).
        if canKeepWaiting { token.cancel() }
        canKeepWaiting = false
        phase = .idle
        failure = nil
        // The stalled run is now abandoned, so the previous completed run's variants
        // come back (AJ1). Safe here and not in `watchdogFired`: nothing can append
        // to `outcome` any more.
        restorePreservedOutcome()
    }

    /// ★ TO stage 5, section 7: the failure pop-up raised again (the "Show me" marker's tap): the same notice, as it was. Only
    /// while no run is going; Close puts everything back exactly as the first Close did.
    public func showAgain(_ n: FailureNotice) {
        guard phase != .running else { return }
        canKeepWaiting = false
        failureShowsOnButton = false
        failure = .notice(n)
        phase = .failed
    }

    /// ★ TO stage 5, section 7: when every version is refused, the notice the pop-up says, in order —
    ///   1. release 29 (F1): a Strengthen run whose part as drawn was refused before its solve (it is not held: the reference
    ///      has no grams), "Anchor this part", never a mass of 0;
    ///   2. the LAST refused version's own reason, when the catalogue words it.
    /// nil: today's sheets ("Not strong enough to print", the final check, the nozzle, "Your part needs strengthening").
    static func refusedNotice(_ reportJSON: Data?) -> FailureNotice? {
        guard let d = reportJSON, let r = (try? JSONSerialization.jsonObject(with: d)) as? [String: Any] else { return nil }
        if let s = StrengthenReport.decode(r["strengthen"] as? [String: Any]), s.asDrawnRefused,
           let n = FailureNotice.of(code: "not_held") {
            return n
        }
        guard let n = FailureNotice.lastRefused(report: r), n.hasWords else { return nil }
        return n
    }

    /// Put the last completed run's results back when a run ended without producing
    /// any of its own (bar AJ1). A run that produced nothing — refused at pre-flight,
    /// thrown, cancelled before the first variant — must never destroy the run that
    /// did. No-op when this run produced its own outcome: THAT replacement is the
    /// user's own Optimize, and it is the only thing allowed to retire a finished run.
    private func restorePreservedOutcome() {
        defer { putBackTheOtherStageIfNothingOwn() }   // ★ notes25
        let kept = preservedOutcome, keptArtifacts = preservedArtifacts
        preservedOutcome = nil
        preservedArtifacts = nil
        guard outcome == nil, let kept else { return }
        outcome = kept
        retainedArtifacts = keptArtifacts
        restoredPreviousResults = true
        diag("a run produced no variants — the previous run's \(kept.variants.count) variant(s) are kept")
    }

    /// ★ notes25: as a run starts, the result of ITS stage is the one in `outcome` (held by AJ1 as before) and the other
    /// stage's waits in `otherOutcome`: a Lattice button's print file run (`lattice`) leaves a Topology result standing, and an
    /// Optimize leaves a print file's.
    private func moveAsideTheOtherStage(lattice: Bool) {
        let here = outcome.map { _ in outcomeIsPrintFile }, there = otherOutcome.map { _ in otherIsPrintFile }
        movedAsideAtStart = here == !lattice || there == lattice
        guard movedAsideAtStart else { return }
        swap(&outcome, &otherOutcome)
        swap(&retainedArtifacts, &otherArtifacts)
    }

    /// ★ notes25: a run that produced nothing of its own leaves both results exactly as they were before it started.
    private func putBackTheOtherStageIfNothingOwn() {
        guard movedAsideAtStart else { return }
        movedAsideAtStart = false
        guard outcome == nil || restoredPreviousResults else { return }
        swap(&outcome, &otherOutcome)
        swap(&retainedArtifacts, &otherArtifacts)
    }

    /// A run has just resolved WITH results of its own: its retention pair (if the
    /// runner reported one) is now the pair that describes them. An on-device run
    /// reports none, which is correct — the bridge writes no design container, and
    /// the entry controls say exactly that rather than reusing an older run's pair.
    /// Called only from `finish`, and only before `restorePreservedOutcome`.
    private func adoptPendingArtifacts() {
        defer { pendingArtifacts = nil }
        guard outcome != nil else { return }
        retainedArtifacts = pendingArtifacts
    }

    /// Reset after consuming a success (e.g. once M7.8 has taken the outcome).
    public func reset() {
        disarmWatchdog()
        runningRequest = nil
        phase = .idle
        progress = nil
        failure = nil
        canKeepWaiting = false
        outcome = nil
        otherOutcome = nil   // ★ notes25
        otherArtifacts = nil
        movedAsideAtStart = false
        preservedOutcome = nil
        preservedArtifacts = nil
        pendingArtifacts = nil
        retainedArtifacts = nil
        restoredPreviousResults = false
        wasReattached = false
        isStreaming = false
        startedAt = nil
        localSolveStartedAt = nil
        lastProgressAt = nil
        etaEstimator = RunETAEstimator()
        eta = nil
        runningInBackground = false
    }

    // MARK: - Main-thread transitions

    private func publish(_ snapshot: RunProgress) {
        guard phase == .running else { return }   // ignore ticks after cancel/reset
        disarmWatchdog()                          // the run is alive — stand the watchdog down
        let now = Date()
        lastProgressAt = now                      // a live signal → freshness cue
        progress = snapshot
        // Feed the per-iteration ETA estimator with this timestamped event and republish
        // the refined estimate (handoff 111). Both local and remote runs reach here.
        etaEstimator.ingest(RunProgressSample(time: now.timeIntervalSinceReferenceDate,
                                              rung: snapshot.rung, rungCount: snapshot.rungCount,
                                              iteration: snapshot.iteration))
        eta = etaEstimator.eta
    }

    private func finish(_ request: RunRequest, _ token: CancelToken,
                        _ result: Result<OptimizeOutcome, Error>) {
        // Drop a result from a run that is no longer the current one: a reset raced
        // ahead, OR the setup-stall watchdog already failed this run and a fresh run
        // started (its late core return must never clobber the new run).
        guard token === self.token, phase == .running else { return }
        disarmWatchdog()
        runningRequest = nil
        waitingForFlexible = false   // ★ notes29
        // Resolve the run's DURATION once, here, from the only two honest sources
        // (handoff 134, item 1): a remote outcome already carries the worker's own
        // record; a local run is measured by this process, which is the thing that was
        // solving. A remote run with no worker record gets NO duration — the client's
        // own clock is not a fallback, it is the bug (the "11 hours" a 40-minute solve
        // reported the next morning). `withTiming` never overwrites a carried value.
        let remote = isRemoteRun
        let localTiming = localSolveStartedAt.map {
            RunTiming(solveSeconds: clock().timeIntervalSince($0))
        }
        // AJ5: and WHICH MACHINE solved it, from what this model dispatched — the one
        // fact the outcome could never carry on its own (the bridge and the worker
        // both build outcomes that do not know where they ran).
        let machine = SolvingMachine.dispatched(remote: remote, workerName: dispatchedWorkerName)
        func stamp(_ o: OptimizeOutcome) -> OptimizeOutcome {
            let s = o.withTiming(o.timing ?? (remote ? nil : localTiming))
             .withSolvedBy(machine.recordedName)
            // ★ his 12-11: the Lattice stage's run on a sent shape — its result is the Lattice stage's
            return request.onSentShape ? s.withLatticeReport(s.latticeReport?.markedOnSentShape()) : s
        }
        switch result {
        case .success(let o):
            if o.cancelled {
                // The user cancelled. If accepted variants already STREAMED and were
                // shown (progressive results), those are usable output the user was
                // looking at — KEEP them (identical to the mid-run solver-throw case
                // below), so leaving an in-flight run never destroys the variants on
                // screen. Only when nothing was shown does a cancel discard to a clean
                // workspace (a cancel must never open an EMPTY results view).
                if outcome?.variants.contains(where: { $0.accepted }) == true {
                    progress = nil
                    phase = .succeeded
                    // The streamed variants ARE the result the user keeps, so they
                    // keep the run's duration too (the cancel is when it stopped).
                    outcome = outcome.map(stamp)
                } else {
                    outcome = nil
                    phase = .cancelled
                }
            } else if o.acceptedCount == 0 {
                // Nothing strong enough: the terminal rung failed the margin gate.
                //
                // `o.variants` carries EVERY evaluated rung, accepted or not — the
                // bridge pushes all of mp.evaluated, and the remote assembler now
                // reads `rejected_variants` too. That second half is the fix for the
                // "0.00×" the motivating run showed: the reader used to look only at
                // report.json's accepted array, so an all-rejected run left this
                // `last` nil and the sheet reported a max over nothing.
                let shown = outcome.map(FinalCheckWords.letters(of:)) ?? [:]   // ★ R-07: the versions' names while on screen
                outcome = stamp(o)
                let terminal = o.variants.last
                // BOTH margins. `marginEffective` is what the gate compared; the
                // diagnosis is the only source that has it, and on a solid print (or
                // a run with no diagnosis) it is the worst case itself.
                let worst = terminal?.worstCaseMargin ?? 0
                // ★ R-07: when the final check on the print files refused the versions that were strong enough, say THAT,
                // naming each as it was on screen (`shown`, from the streamed outcome this final one replaced).
                if let n = Self.refusedNotice(o.reportJSON) {
                    // ★ TO stage 5, section 7: the last refused version's own reason, in its words, in place of "Not strong
                    // enough to print" (which read 0.00× for a version refused for any other reason). A code the catalogue
                    // does not word (not strong enough, the final check, ...) keeps today's sheets below.
                    failure = .notice(n)
                } else if let b = o.reportJSON.flatMap(RunReportBlocks.decode(reportJSON:)), !FinalCheckWords.refused(b).isEmpty {
                    let refused = FinalCheckWords.refused(b)
                    let lastRefused = terminal.map { t in refused.contains { abs($0.volumeFraction - t.requestedVolumeFraction) < 1e-6 } } ?? true
                    failure = .allRefusedAtFinalCheck(
                        lines: FinalCheckWords.lines(b, letters: shown),
                        lastTried: lastRefused ? nil : RunFailure.rejectionBody(
                            worstMargin: worst, effectiveMargin: terminal?.diagnosis?.marginEffective ?? worst,
                            violations: terminal?.minFeatureViolations ?? 0, diagnosis: terminal?.diagnosis))
                } else if let why = TrueLoadsFailure.of(TrueLoadsReport.decode(reportJSON: o.reportJSON),
                                                        terminalVF: terminal?.requestedVolumeFraction) {
                    failure = .trueLoads(why)   // ★ TO rebuild stages 1-2: the report's own reason, in one centred pop-up
                } else {
                failure = .allRejectedOnMargin(
                    worstMargin: worst,
                    effectiveMargin: terminal?.diagnosis?.marginEffective ?? worst,
                    minFeatureViolations: terminal?.minFeatureViolations ?? 0,
                    diagnosis: terminal?.diagnosis)
                }
                phase = .failed
            } else {
                outcome = stamp(o)                         // authoritative final
                progress = nil
                phase = .succeeded
                // ★ TO rebuild (his 2026-11-26: "Definitely a pop-up for when a part is too small for the nozzle"): the
                // one centred pop-up recommending the nozzle that fits, or resin. A run that kept nothing says it in its
                // failure pop-up instead (TrueLoadsFailure), so there is only ever one.
                if let small = TrueLoadsReport.decode(reportJSON: o.reportJSON).tooSmall {
                    let f = TrueLoadsFailure.tooSmall(small)
                    AppPopups.shared.show(f.title, f.message)
                }
            }
        case .failure(let error):
            // A solver error mid-run: keep variants that already streamed + were
            // accepted; otherwise discard and show the failure sheet.
            if outcome?.variants.contains(where: { $0.accepted }) == true {
                progress = nil
                phase = .succeeded
                outcome = outcome.map(stamp)
            } else if let n = (error as? FailureNoticeCarrying)?.failureNotice, n.hasWords {
                // ★ TO stage 5, section 7 (his yes 2026-11-29: "Yes, opens by itself"; it replaces B1/O1's button line for a
                // failure the engine names): the ONE centred pop-up, in plain words — the engine's own text only behind its
                // (i). An error with no notice (the Mac unreachable, a file that would not fetch) keeps the button line below.
                diag("run failed: \(n.code): \(n.detail.isEmpty ? n.cause : n.detail)")
                outcome = nil
                failure = .notice(n)
                lastEngineFailureText = n.detail.isEmpty ? n.cause : n.detail
                lastEngineError = error
                phase = .failed
            } else {
                // Surface the core diagnostic — os_log it first so the reason is in
                // the device log even before the sheet renders, and never leave the
                // sheet blank when the core throw carries no message.
                let raw = (error as? TopOptError)?.message ?? String(describing: error)
                let message = raw.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                    ? RunFailure.unknownSolverError : raw
                diag("run failed: \(message)")
                outcome = nil
                failure = .solver(message)
                failureShowsOnButton = true      // ★ B1 (O1): engine text, never a card
                lastEngineFailureText = message
                lastEngineError = error   // ★ notes25
                phase = .failed
            }
        }
        // Read from THIS run's own outcome, before the AJ1 restore below can put a
        // previous run's back in its place — the notification describes the run that
        // just finished, never the one still on screen.
        let observedRemoteFinish = (outcome?.computedRemotely ?? false) && phase != .cancelled
        // AJ1. This run is over. If it produced nothing of its own, the completed run
        // it displaced comes back — the failure sheet still explains what went wrong,
        // and dismissing it returns the user to the variants they already had. A run
        // that DID produce accepted variants released the hold above, so the
        // replacement the user asked for stands.
        adoptPendingArtifacts()
        restorePreservedOutcome()
        isStreaming = false
        isMinimized = false   // resolved: let a failure sheet / success surface
        // Fire the completion notification when the app OBSERVED a run finish while
        // the user may not be watching: a backgrounded on-device run (as before), OR
        // a REMOTE run the app was streaming (handoff 121, requirement 5) — whether in
        // the foreground or landed via the cold-launch re-attach. A remote outcome is
        // flagged `computedRemotely`. We skip a user-cancelled remote run (the user
        // just cancelled it themselves — a "cancelled" banner would be noise); a
        // backgrounded local run keeps its prior behaviour unchanged.
        if runningInBackground || observedRemoteFinish {
            // ★ his notes 11-23: the notification names where its result is (nil when the run has no version)
            notifier.runDidComplete(summary: completionSummary(request), route: RunResultRoute(request))
        }
    }

    private func completionSummary(_ request: RunRequest) -> String {
        switch phase {
        case .succeeded:
            let n = outcome?.acceptedCount ?? 0
            return "\(request.projectName): \(n) result\(n == 1 ? "" : "s") ready"
        case .cancelled:
            return "\(request.projectName): optimization cancelled"
        case .failed:
            return "\(request.projectName): optimization couldn’t finish"
        default:
            return request.projectName
        }
    }
}
