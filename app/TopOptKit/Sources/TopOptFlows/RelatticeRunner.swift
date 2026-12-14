// RelatticeRunner.swift — submit and drive the `lattice_variant` job (task
// 2026-08-02-lattice-a-variant).
//
// WHAT MAKES THIS A DIFFERENT RUNNER FROM `RemoteRun`. The optimize runner exists
// to follow a LADDER: it streams PROGRESS and VARIANT checkpoints over SSE for
// hours, dedupes replays, survives reconnects and holds each accepted rung's
// geometry. A re-lattice has no ladder. It runs a small fixed number of
// certification solves — minutes, not hours — and produces exactly ONE object.
// Driving it through the streaming machinery would mean pretending it has rungs
// it does not have; this submits, polls, and fetches the one result.
//
// THE JOB DOCUMENT IS NOT AUTHORED HERE. It is the run's OWN retained job.json
// with `mode` swapped to "lattice_variant" and the `variant` + lattice/grading
// blocks added (`RelatticeJobBuilder`, below — pure and unit-tested). Every fact
// that determines the load case — the anchors, the force groups, the clearances,
// the protections, the resolution, the material — travels verbatim from the
// document that produced the variant. That is the whole of bar Z2 on the app
// side: the load case is not reconstructed, it is re-used.
// ★ release 29 item 1, fork 1 (the reviewer 12-09, (a)): save the protections — a variant's job carries the Lattice stage's own
// (the anchors' skins, `RelatticeJobBuilder.Protections`), never Topology's Protect from the retained run.

import Foundation
import simd
import TopOptKit

// MARK: - the job document

/// Builds the `lattice_variant` job from the RETAINED job document. Pure
/// JSON-in / JSON-out over `Any` dictionaries so the transformation is
/// headlessly testable without a worker.
public enum RelatticeJobBuilder {

    public struct BuildError: Error, CustomStringConvertible {
        public let description: String
        init(_ d: String) { description = d }
    }

    /// ★ release 29 item 1, fork 1 (the reviewer's ruling 12-09, (a)): THE PROTECTIONS A VARIANT'S JOB CARRIES IN PLACE OF THE
    /// RETAINED RUN'S — the Lattice stage's own (`ProjectModel.variantJobProtections`): the anchors' skins, as the main Lattice
    /// job sends them, and their keep regions. His rule, word for word: only the loads and anchors pass to the Lattice stage,
    /// so Topology's Protect (the retained run's `loads.face_protections` and `keep_regions`) stays with Topology's run.
    /// nil keeps the retained document's (Flexible, not in this item).
    public struct Protections {
        public var faceIDs: [Int]
        public var depthMM: Double
        public var depthsMM: [Double]
        public var regionIDs: [RegionID]
        public var regionDepthsMM: [Double]
        public var keepRegions: [KeepRegionSpec]
        public init(faceIDs: [Int], depthMM: Double, depthsMM: [Double], regionIDs: [RegionID], regionDepthsMM: [Double],
                    keepRegions: [KeepRegionSpec]) {
            self.faceIDs = faceIDs; self.depthMM = depthMM; self.depthsMM = depthsMM
            self.regionIDs = regionIDs; self.regionDepthsMM = regionDepthsMM; self.keepRegions = keepRegions
        }
    }

    /// The keys of `loads` the protections own (`RemoteRun.writeFaceProtections` writes these and no other). A variant's job
    /// rewrites them (`Protections`), so the load case is compared without them (`loadCaseDifferences`).
    public static let protectionLoadKeys = ["face_protections", "face_protection_depth_mm"]

    /// The retained document's `resolution` (the grid the variant was solved on), or nil.
    public static func resolution(of original: Data) -> Int? {
        ((try? JSONSerialization.jsonObject(with: original)) as? [String: Any])?["resolution"] as? Int
    }

    /// `original` is the exact bytes submitted for the optimize run.
    ///
    /// Everything except `mode`, `variant` and the lattice/grading blocks is
    /// carried over UNTOUCHED — including keys this build has never heard of. A
    /// selective copy would silently drop a load-case key added later, which is
    /// precisely the mesh-job-params defect (a job.json that shipped a skeleton
    /// and got a worst-case fallback run). So the transformation is additive on
    /// a decoded copy, never a rebuild.
    /// `forecastOnly` arms core's PRE-FLIGHT FORECAST (task
    /// 2026-08-03-variant-postprocessing-fix, bar F3): the same job, but core
    /// runs the grading law and the role accounting on the stored design, writes
    /// `lattice_forecast.json`, and returns WITHOUT a single certification solve.
    /// It is the same law on the same inputs, so what it reports is what this job
    /// would do — for ~1% of the cost.
    /// *** WHAT NAMES THE VARIANT (task
    /// 2026-08-04-variant-volume-fraction-mismatch). *** `designFingerprint` is
    /// the design's IDENTITY — core's FNV-1a over that rung's density field, read
    /// from the retained container's own index — and it is what core selects by.
    /// `achievedVolumeFraction` is the variant's OWN achieved fraction, carried so
    /// core can CHECK that the number this app showed the user is the number the
    /// stored design achieved, and refuse if not.
    ///
    /// This used to send `volume_fraction: <the ladder rung>`, and core validates
    /// that key as a FRACTION in (0, 1]. On a GROWTH ladder the rungs are
    /// part-relative — production_growth_ladder() is {1.55, 1.25, 1.10} — so the
    /// correct join key for the last rung is 1.1, and every re-lattice of a growth
    /// variant died at schema validation in ~48 ms. The bound was doing its job;
    /// the ladder POSITION had no business being in a field shaped like a
    /// fraction. Nothing about the bound changed.
    ///
    /// `designFingerprint` nil ⇒ the container carried no fingerprint for this
    /// rung, and there is nothing to name the variant with. That is thrown rather
    /// than silently falling back to the rung, because the fallback is the bug.
    public static func build(original: Data,
                             designFingerprint: UInt64?,
                             achievedVolumeFraction: Double,
                             designFileName: String,
                             lattice: LatticeSpec?,
                             forecastOnly: Bool = false,
                             /// ★ release 29 item 1, fork 1: the Lattice stage's own protections, in place of the retained
                             /// run's (`Protections`); nil keeps the retained document's.
                             protections: Protections? = nil,
                             /// Whether this core's schema takes `lattice.stepped_cells`
                             /// — the launch-time probe by default; a test may force it.
                             steppedCellsWired: Bool = TopOptKit.steppedCellsWired,
                             /// The Default Grade plan switch (ruling 4) — off in production.
                             steppedPlans: Bool = LatticeSteppedCellWire.defaultGradePlansEnabled) throws -> Data {
        guard var job = (try? JSONSerialization.jsonObject(with: original))
                as? [String: Any] else {
            throw BuildError("the retained job document is not readable JSON")
        }
        guard let fp = designFingerprint else {
            throw BuildError("this run's design file carries no fingerprint for "
                             + "this variant, so the job has no way to name which "
                             + "design to lattice")
        }
        job["mode"] = "lattice_variant"
        // A u64 does not survive JSONSerialization's number bridging, so the
        // fingerprint travels as the DECIMAL STRING core parses exactly.
        var variant: [String: Any] = ["design": designFileName,
                                      "fingerprint": String(fp)]
        if achievedVolumeFraction > 0 {
            variant["achieved_volume_fraction"] = achievedVolumeFraction
        }
        job["variant"] = variant
        // ★ release 29 item 1, fork 1 (the reviewer 12-09, (a)): the variant's protections are the Lattice stage's own — the
        // anchors' skins, through the ONE writer the optimize job uses — never Topology's Protect from the retained run (so
        // core's tie no longer sets his Protect depth against a skin's). Everything else in `loads` travels verbatim (bar Z2).
        if let p = protections, var loads = job["loads"] as? [String: Any] {
            for k in protectionLoadKeys { loads[k] = nil }
            RemoteRun.writeFaceProtections(into: &loads, faceIDs: p.faceIDs, depthMM: p.depthMM, depthsMM: p.depthsMM,
                                           regionIDs: p.regionIDs, regionDepthsMM: p.regionDepthsMM)
            job["loads"] = loads
            job["keep_regions"] = p.keepRegions.isEmpty ? nil : p.keepRegions.map(\.json)
        }
        // The optimize run may or may not have carried a lattice block. Either
        // way the re-lattice job carries the settings the user has NOW — that is
        // the point of the page. The load case is what must not change; the
        // lattice is what the user came here to choose.
        job["lattice"] = nil
        job["grading"] = nil
        guard let lat = lattice else {
            throw BuildError("a lattice_variant job needs lattice settings — "
                             + "there is nothing to lattice without them")
        }
        var block: [String: Any] = [
            "topology": lat.topologyID,
            "emit_stl": lat.emitSTL,
            "emit_3mf": lat.emit3MF,
            "skin": lat.skin,
            // ★ THE ENCLOSED-VOID RULE (task
            // 2026-08-06-arm-projection-and-void-check, S2). Written here as
            // well as in `RemoteRun.buildJobJSON`, from the SAME `LatticeSpec`
            // field, because `job["lattice"]` is wiped above and rebuilt from
            // the CURRENT settings — an inherited key would not survive.
            //
            // This matters more on THIS path than on the optimize one: a
            // re-lattice exists to produce ONE object, so a sealed cavity here
            // THROWS rather than skipping a rung. The user needs the record to
            // say the rule was armed.
            "require_lattice_void_reaches_exterior":
                lat.requireVoidReachesExterior,
        ]
        // THE SAME BUILDER THE OPTIMIZE PATH USES (task
        // 2026-08-05-lattice-retention-app-control). This block used to be written
        // out a second time here, key for key — two chances to drift, and a
        // re-lattice that silently dropped the sub-floor posture would be the same
        // class of bug as the ladder-position-in-a-fraction-shaped-key failure that
        // killed every re-lattice in 48 ms. One builder; a one-sided edit is no
        // longer expressible.
        if let grading = lat.gradingDictionary() {
            job["grading"] = grading
        } else {
            block["cell_mm"] = lat.cellMM
            block["strut_radius_mm"] = lat.strutRadiusMM
        }
        if let w = lat.minExtrudableWidthMM {
            block["min_extrudable_width_mm"] = w
        }
        if !lat.regions.isEmpty {
            // ONE encoder, shared with RemoteRunner (task 2026-08-16-per-sector-
            // density-override). This copy had already drifted — it dropped
            // `face_id` — which is the one-sided edit this file's own grading
            // comment above warns about, in the very next block.
            // ★ BAR Z11 (maintainer, 2026-09-30, ruling a): the regions go out as the stage sends
            // them, `face_id` INCLUDED. Core's variant path imports the ORIGINAL part, where the
            // id is real, and it changes no geometry; keeping it keeps core's depth tie against
            // the retained `loads.face_protections` (job.cpp's parse), its messages and its
            // receipt echoes. The app does not re-implement the tie.
            // (The outline's order is the emission's own — `LatticeFaceOutline`, ruling 1.)
            block["regions"] = lat.regions.map { $0.wireDictionary }
        }
        // Absent unless asked for, so a real re-lattice job is byte-identical to
        // the one this builder has always produced.
        if forecastOnly { block["forecast_only"] = true }
        // ★ THE OUTER FINISH (B7 slice 2b): None "none", Skin "skin" (with skin "diagrid"), Covered "shell"; absent
        // (core's "shell") only for Rim — `LatticeBoundaryTreatment.jobOuterFinish` says why.
        if let of = lat.outerFinish { block["outer_finish"] = of }
        // ★ B6 → E2 (release (2)): Start from − and the scenario switches. The load case is the run's own, so the names go
        // only where that run carried them; every one on (or none of them there) writes nothing — core's own "every scenario".
        if lat.wholePart { block["whole_part"] = true }
        if !lat.scenariosLeftOut.isEmpty {
            let ran = ((job["loads"] as? [String: Any])?["scenarios"] as? [[String: Any]] ?? []).compactMap { $0["name"] as? String }
            let kept = ran.filter { !lat.scenariosLeftOut.contains($0) }
            if ran.count >= 2, kept.count < ran.count { block["scenarios"] = kept }
        }
        // ★ ASK FOR THE EMITTED SPANS when the lattice is organic (2026-09-02): the
        // preview draws the organic field from them. Gated on the linked core knowing
        // the key — `reject_unknown_keys` kills the whole job over one it does not.
        if lat.algorithm == "organic", TopOptKit.latticeSchemaAccepts(key: "emit_organic_spans") {
            block["emit_organic_spans"] = true
        }
        // ★ THE PLAN (2026-09-18): the preview's placed cells, verbatim, with each planned
        // region's grid (`slot_origin_mm`, 2026-10-08) and ladder base (`plan_base_cell_mm`, K1)
        // — the ONE writer, shared with RemoteRunner.
        LatticeSteppedCellWire.writePlan(into: &block, for: lat, wired: steppedCellsWired,
                                         enabled: steppedPlans)
        job["lattice"] = block
        return try JSONSerialization.data(withJSONObject: job,
                                          options: [.sortedKeys])
    }

    /// THE SHIPPING ENTRY POINT (task 2026-08-04-variant-volume-fraction-mismatch,
    /// bar L2). The page hands the VARIANT, not three loose numbers, so there is
    /// no call site that can pair one variant's identity with another variant's
    /// fraction — which is the shape the original defect had.
    public static func build(original: Data,
                             variant: LatticeVariantContext,
                             lattice: LatticeSpec?,
                             designFileName: String = "design.bin",
                             forecastOnly: Bool = false,
                             protections: Protections? = nil) throws -> Data {
        try build(original: original,
                  designFingerprint: variant.designFingerprint,
                  achievedVolumeFraction: variant.achievedVolumeFraction,
                  designFileName: designFileName, lattice: lattice,
                  forecastOnly: forecastOnly, protections: protections)
    }

    /// The keys that determine the LOAD CASE. Bar Z2's app-side check: the
    /// re-lattice document must carry these byte-for-byte from the original, so a
    /// test can assert the transformation touched only the lattice question.
    public static let loadCaseKeys = [
        "model", "source_format", "material", "resolution", "loads",
        "fixture_faces", "gravity", "ladder", "margin_stop", "design_box",
        "keep_outs", "build_direction", "build_orientation_report",
        "bake_build_orientation", "simp", "draft",
    ]

    /// Every load-case key that differs between two job documents (empty ⇒ the
    /// same load case). Used by the test AND by the runner as a pre-flight, so a
    /// document that would certify under a different load case never leaves the
    /// device.
    /// ★ release 29 item 1, fork 1: `loads` is compared without its protections (`protectionLoadKeys`) — a variant's job
    /// carries the Lattice stage's own (`Protections`), never Topology's Protect, so they are the lattice question now.
    public static func loadCaseDifferences(_ a: Data, _ b: Data) -> [String] {
        func doc(_ d: Data) -> [String: Any] {
            var o = (try? JSONSerialization.jsonObject(with: d)) as? [String: Any] ?? [:]
            if var loads = o["loads"] as? [String: Any] {
                for k in protectionLoadKeys { loads[k] = nil }
                o["loads"] = loads
            }
            return o
        }
        let da = doc(a), db = doc(b)
        return loadCaseKeys.filter { key in
            let va = da[key], vb = db[key]
            if va == nil && vb == nil { return false }
            guard let va, let vb else { return true }
            // Compare canonically-serialised forms — the honest equality for
            // heterogeneous JSON values without hand-writing a deep compare.
            let sa = try? JSONSerialization.data(withJSONObject: [key: va],
                                                 options: [.sortedKeys])
            let sb = try? JSONSerialization.data(withJSONObject: [key: vb],
                                                 options: [.sortedKeys])
            return sa != sb
        }
    }
}

// MARK: - the outcome

/// What a re-lattice produced. Deliberately shaped as an `OptimizeOutcome` with
/// ONE variant so the existing results screen renders it with no special case:
/// it IS one certified object with a mesh, a margin and a field.
public struct RelatticeResult {
    public let outcome: OptimizeOutcome
    /// The per-variant lattice certification receipt (raw JSON), so the results
    /// screen can show the composite margins and the strut-strength report the
    /// same way a lattice optimize run's does.
    public let receiptJSON: Data?
    /// ★ THE RUN'S EMITTED SPANS, verbatim — `<mesh>_SPANS.txt` when the job asked for
    /// it (organic). nil when it did not, or the file is absent.
    public let spanText: String?
    /// The job's own provenance record — the no-ladder facts and the
    /// reproduction proof.
    public let provenanceJSON: Data?
    /// `lattice_forecast.json`, on a FORECAST-ONLY drive (task
    /// 2026-08-03-variant-postprocessing-fix). nil on a real re-lattice, whose
    /// outcome is the latticed object itself.
    public var forecastJSON: Data?
    /// ★ `<out>/organic_probe.json` (final contract 2026-09-05), read mid-run.
    public var probeJSON: Data?
    /// ★★ K4 (the reviewer, 2026-10-11 03:28, item 3): the plan as laid — non-nil exactly when the submitted job
    /// carried a plan (`lattice.stepped_cells`), read from the run's `run_info.json` `grading.plan_by_region`.
    public var planLaid: LatticeReport.PlanLaid?

    public init(outcome: OptimizeOutcome, receiptJSON: Data?,
                provenanceJSON: Data?, forecastJSON: Data? = nil, spanText: String? = nil,
                probeJSON: Data? = nil) {
        self.probeJSON = probeJSON
        self.outcome = outcome
        self.receiptJSON = receiptJSON
        self.spanText = spanText
        self.provenanceJSON = provenanceJSON
        self.forecastJSON = forecastJSON
    }
}

// MARK: - the run

public struct RelatticeError: Error, CustomStringConvertible {
    public let description: String
    public init(_ d: String) { description = d }
    public var localizedDescription: String { description }
}

/// Submit a `lattice_variant` job to a LAN worker and wait for its one result.
///
/// SYNCHRONOUS BY DESIGN: the caller runs it off the main thread (the same
/// discipline as `RemoteRun.run`), and the job is minutes-scale, so a poll loop
/// is the honest shape — there is no ladder to stream.
public enum RelatticeRun {

    /// Poll interval and ceiling. The ceiling is generous but finite: a
    /// certification-only job that has not finished in this long has failed in a
    /// way the worker did not report, and hanging forever would be worse than
    /// saying so.
    public static let pollSeconds: TimeInterval = 2
    public static let ceilingSeconds: TimeInterval = 3600

    public struct Inputs {
        public let config: RemoteRunnerConfig
        public let modelPath: String
        public let jobJSON: Data
        public let designBin: Data
        public let projectName: String
        /// The rung being latticed — carried onto the outcome so the results
        /// screen names the same variant the page did.
        public let requestedVolumeFraction: Double
        public init(config: RemoteRunnerConfig, modelPath: String, jobJSON: Data,
                    designBin: Data, projectName: String,
                    requestedVolumeFraction: Double) {
            self.config = config
            self.modelPath = modelPath
            self.jobJSON = jobJSON
            self.designBin = designBin
            self.projectName = projectName
            self.requestedVolumeFraction = requestedVolumeFraction
        }
    }

    /// THE PRE-FLIGHT FORECAST (task 2026-08-03-variant-postprocessing-fix, bar
    /// F3). The same submit + poll, with `lattice.forecast_only` armed: core runs
    /// the grading law on the stored design and returns WITHOUT solving, so this
    /// costs seconds instead of the minutes-to-hours the real job does. What comes
    /// back is what the real job would produce, from the same law on the same
    /// inputs — see LatticeForecast.
    public static func forecast(_ inputs: Inputs,
                                isCancelled: @escaping () -> Bool = { false })
        throws -> LatticeForecast {
        let result = try drive(inputs, forecastOnly: true, isCancelled: isCancelled)
        guard let data = result.forecastJSON,
              let f = LatticeForecast.parse(data) else {
            throw RelatticeError(
                "the worker ran the forecast but its result could not be read — "
                + "not showing a prediction we cannot stand behind.")
        }
        return f
    }

    public static func run(_ inputs: Inputs,
                           isCancelled: @escaping () -> Bool = { false })
        throws -> RelatticeResult {
        try drive(inputs, forecastOnly: false, isCancelled: isCancelled)
    }

    /// ★ THE ORGANIC CELL-SIZE PROBE (final contract 2026-09-05). NOT a forecast:
    /// it runs INSIDE a lattice-variant run right after the base solve. The job
    /// carries the candidate list; core writes `<out>/organic_probe.json` before
    /// emission (≈ 1–2 min solve + ≈ 30 s per candidate). This reads the file as
    /// soon as the worker serves it, then CANCELS the run — a "Check sizes" is a
    /// question, not a run nobody asked for. A worker that serves files only when
    /// done still answers: the file is read at "done" instead.
    /// ★ `organic_recommend` (brief 2026-09-06): core generates its own candidates
    /// across the band and returns FIT and AUTO picks; the look target is the
    /// Aesthetic lever, the margin the Structural one.
    public struct Recommend: Equatable, Sendable {
        public let mode: String            // "auto" = grading.intent
        public let lookCellsAcross: Int
        public let margin: Double
        public let steps: Int
        public init(mode: String = "auto", lookCellsAcross: Int = 8, margin: Double = 1.5, steps: Int = 5) {
            self.mode = mode; self.lookCellsAcross = lookCellsAcross; self.margin = margin; self.steps = steps
        }
    }

    public static func probe(_ inputs: Inputs, cellsMM: [Double], gradesMM: [[Double]],
                             recommend: Recommend? = nil,
                             isCancelled: @escaping () -> Bool = { false })
        throws -> OrganicForecast {
        let patched = try probeJob(inputs.jobJSON, cellsMM: cellsMM, gradesMM: gradesMM, recommend: recommend)
        let probeInputs = Inputs(config: inputs.config, modelPath: inputs.modelPath,
                                 jobJSON: patched, designBin: inputs.designBin,
                                 projectName: inputs.projectName,
                                 requestedVolumeFraction: inputs.requestedVolumeFraction)
        let result = try drive(probeInputs, forecastOnly: false, probing: true,
                               isCancelled: isCancelled)
        guard let data = result.probeJSON, let probe = OrganicForecast.parse(data) else {
            throw RelatticeError(
                "The worker did not return a size check this app understands. "
                + "Its core may be older than the size check.")
        }
        return probe
    }

    /// The job with the probe keys — pure, so it can be pinned. Refuses a job whose
    /// grading is not organic (core refuses the keys there) and empty candidates.
    public static func probeJob(_ jobJSON: Data, cellsMM: [Double], gradesMM: [[Double]],
                                recommend: Recommend? = nil) throws -> Data {
        guard var obj = (try? JSONSerialization.jsonObject(with: jobJSON)) as? [String: Any],
              var lat = obj["lattice"] as? [String: Any] else {
            throw RelatticeError("There is no lattice to check.")
        }
        guard let grading = obj["grading"] as? [String: Any],
              (grading["algorithm"] as? String) == "organic" else {
            throw RelatticeError("Size checking needs an organic lattice.")
        }
        let cells = cellsMM.filter { $0 > 0 }
        let grades = gradesMM.filter { $0.count == 2 && $0[0] > 0 && $0[0] < $0[1] }
        guard !cells.isEmpty || !grades.isEmpty || recommend != nil else {
            throw RelatticeError("There are no sizes to check.")
        }
        if !cells.isEmpty { lat["organic_probe_cells_mm"] = cells }
        if !grades.isEmpty { lat["organic_probe_grades_mm"] = grades }
        if let r = recommend {
            lat["organic_recommend"] = r.mode
            lat["organic_look_cells_across"] = Swift.max(2, r.lookCellsAcross)
            lat["organic_recommend_margin"] = Swift.max(1, r.margin)
            lat["organic_recommend_steps"] = Swift.min(8, Swift.max(2, r.steps))
        }
        obj["lattice"] = lat
        return try JSONSerialization.data(withJSONObject: obj, options: [.sortedKeys])
    }

    private static func drive(_ inputs: Inputs, forecastOnly: Bool,
                              probing: Bool = false,
                              isCancelled: @escaping () -> Bool)
        throws -> RelatticeResult {
        let session = URLSession(configuration: {
            let c = URLSessionConfiguration.ephemeral
            c.timeoutIntervalForRequest = inputs.config.controlTimeout
            return c
        }())

        func get(_ url: URL) throws -> (Data, Int) {
            var out: (Data, URLResponse)?
            var err: Error?
            let sem = DispatchSemaphore(value: 0)
            session.dataTask(with: url) { d, r, e in
                if let d, let r { out = (d, r) } else { err = e }
                sem.signal()
            }.resume()
            sem.wait()
            guard let out else {
                throw RelatticeError("request failed: \(url.path): "
                    + (err?.localizedDescription ?? "no response"))
            }
            return (out.0, (out.1 as? HTTPURLResponse)?.statusCode ?? 0)
        }

        let base = inputs.config.baseURL

        // VERSION-SKEW GUARD, same as the optimize path: a worker on a different
        // core produces a different object, and this job's whole promise is that
        // the object it certifies is the one on record.
        let (healthData, healthCode) = try get(base.appendingPathComponent("health"))
        guard healthCode == 200,
              let health = try? JSONSerialization.jsonObject(with: healthData)
                as? [String: Any] else {
            throw RelatticeError("the worker did not answer /health")
        }
        let fp = (health["fingerprint"] as? String) ?? "unknown"
        // ★ notes25 (D9): the Runs on ⚠ follows what this live check says (WorkerHealth.swift)
        if let live = health["fingerprint"] as? String {
            WorkerHealth.heard(host: inputs.config.host, port: inputs.config.port, fingerprint: live)
        }
        guard fp == inputs.config.expectedFingerprint else {
            throw RelatticeError(
                "worker core mismatch: worker \(fp), app "
                + "\(inputs.config.expectedFingerprint). Refusing to re-lattice — "
                + "a different core certifies a different object.")
        }

        // FORECAST-ONLY (bar F3): the same document with `lattice.forecast_only`
        // armed. Patched HERE rather than at the caller so a forecast and the run
        // it forecasts are provably the SAME job but for this one key — which is
        // the whole basis for believing the prediction.
        var jobToSubmit = inputs.jobJSON
        if forecastOnly {
            guard var obj = (try? JSONSerialization.jsonObject(with: inputs.jobJSON))
                    as? [String: Any],
                  var lat = obj["lattice"] as? [String: Any] else {
                throw RelatticeError("the re-lattice job has no lattice block to "
                                     + "forecast")
            }
            lat["forecast_only"] = true
            obj["lattice"] = lat
            jobToSubmit = try JSONSerialization.data(withJSONObject: obj,
                                                     options: [.sortedKeys])
        }
        // SUBMIT: model + job + the run's own design.bin.
        let modelData = try Data(contentsOf: URL(fileURLWithPath: inputs.modelPath))
        let modelName = (inputs.modelPath as NSString).lastPathComponent
        let boundary = "topopt-\(UUID().uuidString)"
        var body = Data()
        func part(_ headers: String, _ payload: Data) {
            body.append("--\(boundary)\r\n".data(using: .utf8)!)
            body.append(headers.data(using: .utf8)!)
            body.append("\r\n\r\n".data(using: .utf8)!)
            body.append(payload)
            body.append("\r\n".data(using: .utf8)!)
        }
        part("Content-Disposition: form-data; name=\"step\"; filename=\"\(modelName)\"\r\n"
             + "Content-Type: application/octet-stream", modelData)
        part("Content-Disposition: form-data; name=\"job\"; filename=\"job.json\"\r\n"
             + "Content-Type: application/json", jobToSubmit)
        part("Content-Disposition: form-data; name=\"design\"; filename=\"design.bin\"\r\n"
             + "Content-Type: application/octet-stream", inputs.designBin)
        part("Content-Disposition: form-data; name=\"project\"",
             Data(inputs.projectName.utf8))
        body.append("--\(boundary)--\r\n".data(using: .utf8)!)

        var req = URLRequest(url: base.appendingPathComponent("jobs"))
        req.httpMethod = "POST"
        req.setValue("multipart/form-data; boundary=\(boundary)",
                     forHTTPHeaderField: "Content-Type")
        req.httpBody = body
        var postOut: (Data, URLResponse)?
        var postErr: Error?
        let sem = DispatchSemaphore(value: 0)
        session.dataTask(with: req) { d, r, e in
            if let d, let r { postOut = (d, r) } else { postErr = e }
            sem.signal()
        }.resume()
        sem.wait()
        guard let (postData, postResp) = postOut,
              (postResp as? HTTPURLResponse)?.statusCode == 202,
              let posted = try? JSONSerialization.jsonObject(with: postData)
                as? [String: Any],
              let jobID = posted["job_id"] as? String else {
            throw RelatticeError("the worker refused the re-lattice job: "
                + (postErr?.localizedDescription
                   ?? String(data: postOut?.0 ?? Data(), encoding: .utf8)
                   ?? "no response"))
        }

        // POLL to completion.
        let jobURL = base.appendingPathComponent("jobs").appendingPathComponent(jobID)
        let deadline = Date().addingTimeInterval(ceilingSeconds)
        var state = "queued"
        func cancelOnWorker() {
            var del = URLRequest(url: jobURL)
            del.httpMethod = "DELETE"
            session.dataTask(with: del).resume()
        }
        while Date() < deadline {
            if isCancelled() {
                cancelOnWorker()
                throw RelatticeError("cancelled")
            }
            // ★ PROBING: the answer is a file written before emission. Read it the
            // moment the worker serves it, stop the run, return.
            if probing {
                let probeURL = jobURL.appendingPathComponent("files")
                    .appendingPathComponent("organic_probe.json")
                if let (pd, pc) = try? get(probeURL), pc == 200, !pd.isEmpty,
                   OrganicForecast.parse(pd) != nil {
                    cancelOnWorker()
                    return RelatticeResult(
                        outcome: OptimizeOutcome(variants: [], stoppedOnMargin: false,
                                                 cancelled: true, acceptedCount: 0,
                                                 computedRemotely: true),
                        receiptJSON: nil, provenanceJSON: nil, probeJSON: pd)
                }
            }
            let (d, code) = try get(jobURL)
            guard code == 200,
                  let obj = try? JSONSerialization.jsonObject(with: d) as? [String: Any]
            else { throw RelatticeError("lost the re-lattice job on the worker") }
            state = (obj["state"] as? String) ?? "unknown"
            if state == "done" { break }
            if state == "failed" || state == "error" {
                throw RelatticeError("the re-lattice job failed on the worker: "
                    + ((obj["message"] as? String) ?? "no message"))
            }
            Thread.sleep(forTimeInterval: pollSeconds)
        }
        guard state == "done" else {
            throw RelatticeError("the re-lattice job did not finish within "
                + "\(Int(ceilingSeconds / 60)) minutes")
        }

        // FETCH the one result. The latticed mesh is the object that was
        // certified; a missing mesh is a hard failure (never an empty part).
        func file(_ name: String) -> Data? {
            let url = jobURL.appendingPathComponent("files").appendingPathComponent(name)
            guard let (d, code) = try? get(url), code == 200, !d.isEmpty else {
                return nil
            }
            return d
        }
        if probing {
            // The worker served files only at "done": the probe is still there.
            return RelatticeResult(
                outcome: OptimizeOutcome(variants: [], stoppedOnMargin: false,
                                         cancelled: false, acceptedCount: 0,
                                         computedRemotely: true),
                receiptJSON: nil, provenanceJSON: nil, probeJSON: file("organic_probe.json"))
        }
        if forecastOnly {
            // No mesh, no receipt, no solve — one document.
            guard let doc = file("lattice_forecast.json") else {
                throw RelatticeError(
                    "the forecast finished but its result was not served — this "
                    + "worker's core may predate the pre-flight forecast.")
            }
            return RelatticeResult(
                outcome: OptimizeOutcome(variants: [], stoppedOnMargin: false,
                                         cancelled: false, acceptedCount: 0,
                                         computedRemotely: true),
                receiptJSON: nil, provenanceJSON: nil, forecastJSON: doc)
        }

        let vfTag = String(format: "%03d",
                           Int((inputs.requestedVolumeFraction * 100).rounded()))
        guard let meshData = file("variant_\(vfTag)_lattice.stl") else {
            throw RelatticeError(
                "the re-lattice finished but its latticed mesh could not be "
                + "transferred — not showing an empty part.")
        }
        let mesh = MeshExport.parseBinarySTL(meshData)
        guard !mesh.vertices.isEmpty, !mesh.indices.isEmpty else {
            throw RelatticeError("the latticed mesh arrived unreadable "
                + "(\(meshData.count) bytes) — not showing an empty part.")
        }
        let receipt = file("variant_\(vfTag)_lattice.report.json")
        // Core writes the spans beside the mesh as `<base>_SPANS.txt`.
        let spanText = file("variant_\(vfTag)_lattice_SPANS.txt")
            .flatMap { String(data: $0, encoding: .utf8) }
        let provenance = file("lattice_variant.json")
        let fields = file("fields.bin").flatMap { RemoteFieldsContainer.parse($0) }
        let block = fields?.variants.first

        // A4 (task 2026-08-04-variant-volume-fraction-mismatch): the achieved
        // fraction is READ from the job's own provenance, not aliased to the
        // requested rung. `achievedVolumeFraction: inputs.requestedVolumeFraction`
        // was the same conflation as the job key this task fixed, one layer on:
        // on the maintainer's growth run it would have labelled a design that
        // achieved 1.0866 as 1.1. Absent provenance ⇒ 0, which the UI already
        // reads as "not stated", rather than a number from somewhere else.
        let provRoot = provenance.flatMap {
            (try? JSONSerialization.jsonObject(with: $0)) as? [String: Any]
        }
        let provSource = provRoot?["source"] as? [String: Any]
        let achieved = (provSource?["achieved_volume_fraction"] as? Double) ?? 0
        // ★ core's margin and verdict for the LATTICED object, as it stated them (`RelatticeStated`, shared with this iPad's
        // run); none stated → unknown (no tick, no made-up number, never a fail)
        let stated = RelatticeStated.facts(receipt: receipt, provenance: provenance)
        let verdict = RelatticeStated.verdict(stated)
        var variant = OptimizeVariant(
            requestedVolumeFraction: inputs.requestedVolumeFraction,
            achievedVolumeFraction: achieved,
            massGrams: stated.massGrams > 0 ? stated.massGrams : block?.massGrams ?? 0,
            supportVolumeVoxels: block?.supportVolumeVoxels ?? 0,
            meshTriangleCount: mesh.indices.count / 3,
            worstCaseMargin: verdict.margin, accepted: verdict.accepted, v3Passes: verdict.accepted,
            meshVertices: mesh.vertices, meshIndices: mesh.indices,
            vonMisesField: block?.vonMises ?? [],
            displacementField: block?.displacement ?? [])
        variant.marginEffective = RelatticeStated.shownMargin(stated)
        let outcome = OptimizeOutcome(
            variants: [variant], stoppedOnMargin: false, cancelled: false,
            acceptedCount: variant.accepted ? 1 : 0,
            voxelVolumeMM3: fields.map { $0.voxelVolumeMM3 } ?? 0,
            gridNx: fields?.gridNx ?? 0, gridNy: fields?.gridNy ?? 0,
            gridNz: fields?.gridNz ?? 0,
            gridOrigin: fields?.gridOrigin ?? .zero, spacing: fields?.spacing ?? 0,
            computedRemotely: true)
        var result = RelatticeResult(outcome: outcome, receiptJSON: receipt,
                                     provenanceJSON: provenance, spanText: spanText)
        if LatticeReport.PlanLaid.jobCarriesPlan(jobToSubmit) {
            result.planLaid = LatticeReport.PlanLaid(runInfo: file("run_info.json").flatMap {
                (try? JSONSerialization.jsonObject(with: $0)) as? [String: Any] })
        }
        return result
    }
}

// MARK: - ★ his 12-11: a variant lattice on this iPad alone

/// ★ HIS 12-11 ("I definitely want lattices to be able to run on the iPad alone as well"): with no Mac chosen, "Lattice this
/// variant" runs HERE through the bridge's `run_lattice_job` (bridge.cpp) → core's own `lattice_variant_job`, the function
/// the Mac's CLI runs. The job is the SAME document the worker is sent; the only keys touched are the two the worker itself
/// rewrites as it saves the upload (topopt_worker.py: `model` → the saved model's name, `variant.design` → "design.bin"), so
/// core resolves both beside the job exactly as on the Mac. The design is the run's own design.bin bytes, unchanged.
///
/// What differs from the worker, said here: no `/health` core check (this IS the app's core); no `fields.bin` (the worker's
/// own analysis pass) — so the result carries no mass, stress field or grid until step 14's reader fills them (the seam);
/// no cancel mid-run (the bridge takes no cancel flag, as for every on-device lattice run); the model's `.faces` sidecar is
/// not beside the job (the worker path does not send it either).
public enum RelatticeOnDevice {
    /// The staged job: a folder of its own (never the project's), with the job, the design and a link to the model.
    public struct Staged: Equatable {
        public let jobDir: URL
        public let jobPath: URL
        public let outDir: URL
    }

    public static let designName = "design.bin"

    /// The job as the worker saves it: `model` → the model's own file name, `variant.design` → "design.bin"; nothing else.
    public static func jobAsTheWorkerSavesIt(_ jobJSON: Data, modelName: String) throws -> Data {
        guard var doc = (try? JSONSerialization.jsonObject(with: jobJSON)) as? [String: Any] else {
            throw RelatticeError("the re-lattice job is not readable JSON")
        }
        doc["model"] = modelName
        if var v = doc["variant"] as? [String: Any] { v["design"] = designName; doc["variant"] = v }
        return try JSONSerialization.data(withJSONObject: doc, options: [.sortedKeys])
    }

    /// Writes the job, the design and a link to the model into a new folder under `root`.
    public static func stage(jobJSON: Data, designBin: Data, modelPath: String,
                             root: URL = FileManager.default.temporaryDirectory) throws -> Staged {
        let fm = FileManager.default
        let dir = root.appendingPathComponent("relattice-\(UUID().uuidString)", isDirectory: true)
        let out = dir.appendingPathComponent("out", isDirectory: true)
        try fm.createDirectory(at: out, withIntermediateDirectories: true)
        let modelName = (modelPath as NSString).lastPathComponent
        try fm.createSymbolicLink(at: dir.appendingPathComponent(modelName),
                                  withDestinationURL: URL(fileURLWithPath: modelPath))
        try designBin.write(to: dir.appendingPathComponent(designName))
        let job = dir.appendingPathComponent("job.json")
        try jobAsTheWorkerSavesIt(jobJSON, modelName: modelName).write(to: job)
        return Staged(jobDir: dir, jobPath: job, outDir: out)
    }

    /// ★ The result as CORE stated it, never a number made up here: the margin and verdict of the LATTICED object
    /// (`RelatticeStated`, the same reading as the Mac's re-lattice — not the bridge's `marginWorstCase`, which is the SOLID
    /// design's reproduction margin), core's achieved fraction, the receipt's mass (0 → "n/a" on Results).
    static func outcome(stated: RelatticeStated.Facts, achievedVolumeFraction: Double, requestedVolumeFraction: Double,
                        mesh: (vertices: [Float], indices: [Int32])) -> OptimizeOutcome {
        let verdict = RelatticeStated.verdict(stated)
        var v = OptimizeVariant(
            requestedVolumeFraction: requestedVolumeFraction,
            achievedVolumeFraction: achievedVolumeFraction,
            massGrams: stated.massGrams, supportVolumeVoxels: 0,   // ★ seam: step 14's reader for the rest
            meshTriangleCount: mesh.indices.count / 3,
            worstCaseMargin: verdict.margin, accepted: verdict.accepted, v3Passes: verdict.accepted,
            meshVertices: mesh.vertices, meshIndices: mesh.indices)
        v.marginEffective = RelatticeStated.shownMargin(stated)
        return OptimizeOutcome(variants: [v], stoppedOnMargin: false, cancelled: false, acceptedCount: v.accepted ? 1 : 0)
    }

    /// Runs the staged job here and reads its files by the names the worker serves them under.
    public static func run(jobJSON: Data, designBin: Data, modelPath: String, requestedVolumeFraction: Double,
                           materialsPath: String, rulesPath: String) throws -> RelatticeResult {
        let staged = try stage(jobJSON: jobJSON, designBin: designBin, modelPath: modelPath)
        defer { try? FileManager.default.removeItem(at: staged.jobDir) }
        let r = try TopOptKit.runLatticeJob(jobPath: staged.jobPath.path, jobDir: staged.jobDir.path,
                                            outDir: staged.outDir.path, materialsPath: materialsPath, rulesPath: rulesPath)
        func file(_ name: String) -> Data? {
            guard let d = try? Data(contentsOf: staged.outDir.appendingPathComponent(name)), !d.isEmpty else { return nil }
            return d
        }
        let vfTag = String(format: "%03d", Int((requestedVolumeFraction * 100).rounded()))
        guard let meshData = file("variant_\(vfTag)_lattice.stl")
                ?? r.meshPaths.first.flatMap({ try? Data(contentsOf: URL(fileURLWithPath: $0)) }) else {
            throw RelatticeError("the re-lattice finished but wrote no latticed mesh — not showing an empty part.")
        }
        let mesh = MeshExport.parseBinarySTL(meshData)
        guard !mesh.vertices.isEmpty, !mesh.indices.isEmpty else {
            throw RelatticeError("the latticed mesh is unreadable (\(meshData.count) bytes) — not showing an empty part.")
        }
        let provenance = file("lattice_variant.json")
        let receipt = file("variant_\(vfTag)_lattice.report.json")
        let made = outcome(stated: RelatticeStated.facts(receipt: receipt, provenance: provenance),
                           achievedVolumeFraction: r.achievedVolumeFraction,
                           requestedVolumeFraction: requestedVolumeFraction, mesh: mesh)
        var result = RelatticeResult(outcome: made, receiptJSON: receipt,
                                     provenanceJSON: provenance,
                                     spanText: file("variant_\(vfTag)_lattice_SPANS.txt").flatMap { String(data: $0, encoding: .utf8) })
        if LatticeReport.PlanLaid.jobCarriesPlan(jobJSON) {
            result.planLaid = LatticeReport.PlanLaid(runInfo: file("run_info.json").flatMap {
                (try? JSONSerialization.jsonObject(with: $0)) as? [String: Any] })
        }
        return result
    }
}

// MARK: - ★ what core stated about a re-latticed object (the Mac's run and this iPad's)

/// ★ ONE READING for both re-lattice paths (#362, 12-11: "no hand-typed 0 / accepted"). Core states the LATTICED object's
/// composite certification in `lattice_variant.json` (run_job.cpp: `lattice.lattice_margin_worst_case`, `lattice_accepted` —
/// written for every kind a `lattice_variant` job lays) and in the per-variant receipt (`lattice_margin_worst_case`,
/// `lattice_accepted`, `lattice_mass_grams`, read by `LatticeVariantAlternative.receiptFacts`). The provenance's verdict comes
/// first (it carries core's own finish rule: a full skin is never "accepted"), the receipt fills what it leaves out.
public enum RelatticeStated {
    public struct Facts: Equatable, Sendable {
        /// nil: not stated.
        public let margin: Double?
        public let accepted: Bool?
        /// 0: not stated (Results shows "n/a").
        public let massGrams: Double
        /// core's `lattice_margin_effective` (its one shown number for the latticed object); nil: not stated.
        public let marginEffective: Double?
        public init(margin: Double?, accepted: Bool?, massGrams: Double, marginEffective: Double? = nil) {
            self.margin = margin; self.accepted = accepted; self.massGrams = massGrams; self.marginEffective = marginEffective
        }
    }

    public static func facts(receipt: Data?, provenance: Data?) -> Facts {
        let lat = provenance.flatMap { (try? JSONSerialization.jsonObject(with: $0)) as? [String: Any] }?["lattice"]
            as? [String: Any]
        let r = receipt.map(LatticeVariantAlternative.receiptFacts)
        return Facts(margin: (lat?["lattice_margin_worst_case"] as? Double) ?? r?.margin,
                     accepted: (lat?["lattice_accepted"] as? Bool) ?? r?.accepted,
                     massGrams: r?.massGrams ?? 0,
                     marginEffective: lat?["lattice_margin_effective"] as? Double)
    }

    /// The number Results shows (`OptimizeVariant.marginEffective`): core's own for the latticed object — never the solid's
    /// infill knockdown laid on top of a composite margin (the struts are not infill). nil when no verdict is stated (unknown).
    public static func shownMargin(_ f: Facts) -> Double? {
        guard f.accepted != nil else { return nil }
        let m = f.marginEffective ?? f.margin
        return m.map { max($0, 0) }
    }

    /// Stated → core's margin and verdict (a stated fail stays a fail). Not stated → UNKNOWN: margin 0 — which Results shows
    /// as "n/a" with no tick and no strength line — and shown as a result (never turned into a fail).
    public static func verdict(_ f: Facts) -> (margin: Double, accepted: Bool) {
        guard let a = f.accepted else { return (0, true) }   // no verdict stated: unknown
        return (max(f.margin ?? 0, 0), a)   // the verdict stands; an unstated number stays 0 ("n/a")
    }
}
