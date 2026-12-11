// CarvePickFlow.swift — ★ Stage 7 step 21 (stage-7-app-plan.md section B row 21): what a Pick does.
//
//   Pick → (redo the step when "Picked step only") → finish → the finished result beside the frame, with both numbers.
//
// • Topology Optimization, "Picked step only" (the default): a preview frame is redone the careful way (carve_redo),
//   then the frame the engine matched in the redo is finished. A pick of a step already redone for that same frame
//   finishes the redo it has. A redo whose matched frame fails is never finished: the reason is shown and the step
//   before is offered (the reviewer, 12-08).
// • Topology Optimization, "Whole path alongside": the careful run's frame at the same place is finished. Until that
//   frame is in, the pick waits for it (it is said so, never finished from the preview).
// • Generative Design: final as it goes, so the picked frame itself is finished.
// • Mirror (step 13): two more finishes of the same careful frame, one per half kept, on the suggested plane.
// • "Optimize, then Lattice" (his 12-10 "Agreed"): the lightest frame that passes the Safety margin on CHECKED numbers
//   only (never an "about"), across every start; if its finish fails, the next lightest, at most three; if none
//   passes, it stops and says so in a centred pop-up, and nothing failing is ever sent on.
//
// Every job goes through the same CarveRunning runner as the path (the Mac's worker, or the iPad's bridge), and each
// keeps its job in the version (job.json), so a later pick builds from the run's own setup.
import Foundation
import TopOptKit

// MARK: - the plan for one pick

public enum CarvePickPlan: Equatable, Sendable {
    /// The frame is careful already: finish it.
    case finish(CarveFrameRef)
    /// "Picked step only": redo the preview frame's step, then finish the frame the redo matched.
    case redoThenFinish(pick: CarveFrameRef)
    /// "Whole path alongside": the careful frame at this place is not in yet.
    case waitForFinal

    /// The plan for the selected frame of `bar` (an index into the path's frames). `showFinal`: the player shows the
    /// careful frame (a redone step's, or the final's).
    public static func of(_ bar: CarveTimelineBarModel, selected: Int, showFinal: Bool) -> CarvePickPlan? {
        guard let f = bar.path.frames.first(where: { $0.index == selected }) else { return nil }
        switch bar.process {
        case .generativeDesign:
            return .finish(CarveFrameRef(bar.path.start, f))
        case .topologyOptimization:
            switch bar.exact {
            case .wholePathAlongside:
                guard let c = bar.finalFrame(for: f) else { return .waitForFinal }
                return .finish(CarveFrameRef(c.track.start, c.frame))
            case .pickedStepOnly:
                if showFinal, let c = bar.finalFrame(for: f) { return .finish(CarveFrameRef(c.track.start, c.frame)) }
                return .redoThenFinish(pick: CarveFrameRef(bar.path.start, f))
            }
        }
    }
}

// MARK: - a finished result, as its carve.json says

public struct CarveFinishedResult: Equatable, Sendable {
    public let start: CarveRunStart
    public let passes: Bool
    public let reason: String
    public let margin: Double?
    public let grams: Double?
    /// Kept parts the file check found missing or loose ("Loses a part").
    public let lostParts: Int
    public let mirror: CarveMirrorChoice?
    /// The three planes' match (finish.mirror_match), for the Mirror button's suggestion.
    public let mirrorMatch: [String: Double]
    public let fileURL: URL

    /// Reads a finish's start; nil until its carve.json and its file are both in.
    public static func read(_ store: CarveFrameStore, _ s: CarveRunStart) -> CarveFinishedResult? {
        guard let r = store.record(s), (r["mode"] as? String) == "carve_finish",
              FileManager.default.fileExists(atPath: store.finishedURL(s).path) else { return nil }
        func num(_ v: Any?) -> Double? { (v as? NSNumber)?.doubleValue }
        let check = r["check"] as? [String: Any] ?? [:]
        let margin = num(check["margin"]).flatMap { $0 > 0 ? $0 : nil }
        let grams = num(check["printed_grams"]).flatMap { $0 > 0 ? $0 : nil }
        let parts = r["parts"] as? [[String: Any]] ?? []
        let lost = parts.filter { !(($0["present"] as? Bool) ?? false) || !(($0["joined"] as? Bool) ?? false) }.count
        let fin = r["finish"] as? [String: Any] ?? [:]
        var mirror: CarveMirrorChoice?
        if let m = fin["mirror"] as? [String: Any], let p = m["plane"] as? String, let k = m["keep"] as? String {
            mirror = CarveMirrorChoice(plane: p, keep: k)
        }
        var match: [String: Double] = [:]
        for (k, v) in fin["mirror_match"] as? [String: Any] ?? [:] { if let d = num(v) { match[k] = d } }
        return CarveFinishedResult(start: s, passes: (r["passes"] as? Bool) ?? false, reason: r["reason"] as? String ?? "",
                                   margin: margin, grams: grams, lostParts: lost, mirror: mirror, mirrorMatch: match,
                                   fileURL: store.finishedURL(s))
    }

    /// "Holds 9.4x, 101 g": a finished result's numbers are from its own full check.
    public var numbers: String? {
        guard let m = margin else { return nil }
        guard let g = grams else { return String(format: "Holds %.1fx", m) }
        return String(format: "Holds %.1fx, %.0f g", m, g)
    }
}

// MARK: - the automatic pick ("Optimize, then Lattice") and Try another start

public enum CarveAutoPick {
    /// Every frame that passes on CHECKED numbers (the full check's strength and grams, at or above the pass mark,
    /// pickable), across every start, lightest first (ties: the earlier start, then the earlier frame).
    public static func passing(_ tracks: [CarveTimelineTrack]) -> [(track: CarveTimelineTrack, frame: CarveTimelineFrame)] {
        var out: [(track: CarveTimelineTrack, frame: CarveTimelineFrame)] = []
        for t in tracks {
            for f in t.frames where f.marginChecked && f.gramsChecked && f.grams != nil && t.canPick(f) {
                out.append((t, f))
            }
        }
        return out.enumerated().sorted { a, b in
            let ga = a.element.frame.grams ?? .infinity, gb = b.element.frame.grams ?? .infinity
            return ga != gb ? ga < gb : a.offset < b.offset
        }.map(\.element)
    }

    /// The frames the automatic flow tries, in order (at most three).
    public static let tries = 3

    /// "Try another start": one seed above the highest so far (seed 0 is the main blob).
    public static func nextSeed(_ seeds: [Int]) -> Int { (seeds.max() ?? 0) + 1 }
}

// MARK: - the flow

public enum CarvePickWords {
    // ★ Every word here goes to him first (none is shown before his OK).
    public static let redoing = "Making the exact shape"
    public static let finishing = "Finishing"
    public static let waitTitle = "Not ready yet"
    public static let waitText = "Its exact shape is still on its way. Pick it when its part of the bar turns blue."
    public static let failedTitle = "This shape does not pass"
    public static func failedText(_ reason: String) -> String {
        reason.isEmpty ? "Try the step before it." : "\(reason). Try the step before it."
    }
    public static let nonePassTitle = "No shape passes"
    public static let nonePassText = "None of the shapes so far passes the Safety margin, so nothing was sent to Lattice."
    public static let losesAPart = "Loses a part"
    public static let export = "Export"
    public static let sendToLattice = "Send to Lattice"
    public static let mirror = "Mirror"
    public static let picked = "Picked"
    public static let stillRunningTitle = "Still running"
    public static let stillRunningText = "Try another start once this run ends."
    public static let finished = "Finished"
}

@MainActor
public final class CarvePickFlow: ObservableObject, Identifiable {
    public enum Phase: Equatable {
        case idle, redoing, finishing, done
        case waiting               // "Whole path alongside": the careful frame is not in yet
        case failed(String)        // the reason (a redo or a finish that does not pass, or a run that stopped)
    }

    public nonisolated let id = UUID()
    public let template: CarveRunJob
    public let store: CarveFrameStore
    public let runner: CarveRunning
    public let choice: CarveFinishChoice
    @Published public private(set) var phase: Phase = .idle
    @Published public private(set) var result: CarveFinishedResult?
    @Published public private(set) var mirrors: [CarveFinishedResult] = []
    @Published public private(set) var mirroring = false
    /// The careful frame that was finished (Mirror finishes the same one).
    public private(set) var finished: CarveFrameRef?
    let cancelFlag = CarveCancel()
    /// ★ Mirror (step 13): on once the engine runs finish.mirror (until then it refuses it as "not in this build", so the
    /// button is not shown).
    nonisolated(unsafe) public static var mirrorInThisBuild = false
    /// TEST ONLY: new run names, in order (the store's random names otherwise).
    var runNames: [String] = []

    public init(template: CarveRunJob, store: CarveFrameStore, runner: CarveRunning, choice: CarveFinishChoice) {
        self.template = template; self.store = store; self.runner = runner; self.choice = choice
    }

    public func cancel() { cancelFlag.cancel() }

    /// The path's job (kept with the run; the run's own bytes otherwise).
    func pathJob() throws -> [String: Any] {
        if let j = store.job(run: template.run) { return j }
        guard let j = try JSONSerialization.jsonObject(with: template.jobJSON) as? [String: Any] else {
            throw TopOptError(message: "the run's job did not read back")
        }
        return j
    }

    func newRun() -> String { runNames.isEmpty ? store.newRunID() : runNames.removeFirst() }

    /// One job, through the path's runner, its job kept in the version first.
    func runJob(_ job: [String: Any], run: String, seed: Int) async throws {
        let data = try CarveJob.data(job)
        try store.saveJob(run: run, data: data)
        let rj = CarveRunJob(projectID: template.projectID, run: run, jobJSON: data, modelPath: template.modelPath,
                             projectName: template.projectName, process: template.process, exact: template.exact,
                             seeds: [seed], resolution: CarveFinishJobs.chosenResolution(job) ?? template.resolution,
                             materialsPath: template.materialsPath, rulesPath: template.rulesPath)
        let end = try await runner.run(rj, store: store, resume: false, callbacks: CarveRunCallbacks(), cancel: cancelFlag)
        guard end.state == .done else {
            throw TopOptError(message: end.message ?? (end.state == .cancelled ? "Cancelled" : "The run stopped early."))
        }
    }

    /// A redo of this same frame already in the version (its run.json names it), when it is whole.
    func existingRedo(of pick: CarveFrameRef) -> String? {
        for run in store.runs() {
            guard let data = try? Data(contentsOf: store.runJSONURL(run: run)),
                  let r = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
                  (r["mode"] as? String) == "carve_redo", (r["state"] as? String) == "done",
                  let input = r["input"] as? [String: Any] else { continue }
            let round: Int? = (input["round"] as? NSNumber)?.intValue
            let same = (input["run"] as? String) == pick.run && (input["start"] as? NSNumber)?.intValue == pick.start
                && (input["step"] as? NSNumber)?.intValue == pick.step && round == pick.round
            if same, store.record(CarveRunStart(run: run, seed: pick.start)) != nil { return run }
        }
        return nil
    }

    /// Runs a pick's plan to its finished result. Returns whether the result passes.
    @discardableResult
    public func run(_ plan: CarvePickPlan) async -> Bool {
        result = nil
        mirrors = []
        do {
            let job = try pathJob()
            let frame: CarveFrameRef
            switch plan {
            case .waitForFinal:
                phase = .waiting
                return false
            case .finish(let f):
                frame = f
            case .redoThenFinish(let pick):
                phase = .redoing
                let redoRun: String
                if let r = existingRedo(of: pick) {
                    redoRun = r
                } else {
                    redoRun = newRun()
                    try await runJob(try CarveFinishJobs.redo(path: job, pick: pick, run: redoRun), run: redoRun,
                                     seed: pick.start)
                }
                guard let rec = store.record(CarveRunStart(run: redoRun, seed: pick.start)),
                      let m = CarveFinishJobs.matched(redoRecord: rec, redoRun: redoRun, start: pick.start) else {
                    throw TopOptError(message: "The exact shape did not come back.")
                }
                guard m.passes else {
                    phase = .failed(m.reason)
                    return false
                }
                frame = m.frame
            }
            phase = .finishing
            let finRun = newRun()
            try await runJob(try CarveFinishJobs.finish(path: job, frame: frame, run: finRun, choice: choice),
                             run: finRun, seed: frame.start)
            guard let r = CarveFinishedResult.read(store, CarveRunStart(run: finRun, seed: frame.start)) else {
                throw TopOptError(message: "The finished shape did not come back.")
            }
            finished = frame
            result = r
            if r.passes {
                phase = .done
            } else {
                phase = .failed(r.lostParts > 0 ? CarvePickWords.losesAPart : r.reason)
            }
            return r.passes
        } catch {
            phase = .failed((error as? TopOptError)?.message ?? error.localizedDescription)
            return false
        }
    }

    /// Mirror: the finished frame again, once per half kept, on `plane` (the suggested one by default).
    public func mirror(plane: String? = nil) async {
        guard let frame = finished, let r = result,
              let p = plane ?? CarveMirrorChoice.suggested(r.mirrorMatch) else { return }
        mirroring = true
        defer { mirroring = false }
        mirrors = []
        do {
            let job = try pathJob()
            for m in CarveMirrorChoice.pair(p) {
                let run = newRun()
                try await runJob(try CarveFinishJobs.finish(path: job, frame: frame, run: run, choice: choice, mirror: m),
                                 run: run, seed: frame.start)
                if let res = CarveFinishedResult.read(store, CarveRunStart(run: run, seed: frame.start)) {
                    mirrors.append(res)
                }
            }
        } catch {
            AppPopups.shared.show(CarvePickWords.failedTitle, (error as? TopOptError)?.message ?? error.localizedDescription)
        }
    }

    /// "Optimize, then Lattice": the lightest frame that passes on checked numbers, finished; if its finish fails, the
    /// next lightest (at most three). Returns the passing result, or nil after saying "No shape passes" in a centred
    /// pop-up (nothing failing is ever sent on).
    public func autoPick(_ bar: CarveTimelineBarModel, tracks: [CarveTimelineTrack]) async -> CarveFinishedResult? {
        for c in CarveAutoPick.passing(tracks).prefix(CarveAutoPick.tries) {
            let plan: CarvePickPlan
            switch (bar.process, bar.exact) {
            case (.generativeDesign, _):
                plan = .finish(CarveFrameRef(c.track.start, c.frame))
            case (.topologyOptimization, .pickedStepOnly):
                plan = .redoThenFinish(pick: CarveFrameRef(c.track.start, c.frame))
            case (.topologyOptimization, .wholePathAlongside):
                // never finished from the preview: only a frame whose careful frame is in
                guard let f = bar.finalFrame(for: c.frame) else { continue }
                plan = .finish(CarveFrameRef(f.track.start, f.frame))
            }
            if await run(plan), let r = result { return r }
            if cancelFlag.isCancelled { return nil }
        }
        AppPopups.shared.show(CarvePickWords.nonePassTitle, CarvePickWords.nonePassText)
        return nil
    }
}

// MARK: - what the version holds around a run (the bar's redone steps, the starts of Try another start)

extension CarvePickFlow {
    /// A run's record (run.json), read; nil when it is not in.
    nonisolated static func record(_ store: CarveFrameStore, run: String) -> [String: Any]? {
        guard let data = try? Data(contentsOf: store.runJSONURL(run: run)) else { return nil }
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
    }

    /// The redo runs of a preview start, by the preview step each redoes (the bar turns a picked step's segment blue when
    /// its redone step arrives). The last run of a step, by name order, when there are two.
    public nonisolated static func redoneSteps(store: CarveFrameStore, of start: CarveRunStart) -> [Int: CarveTimelineTrack] {
        var out: [Int: CarveTimelineTrack] = [:]
        for run in store.runs() where run != start.run {
            guard let r = record(store, run: run), (r["mode"] as? String) == "carve_redo",
                  let input = r["input"] as? [String: Any], (input["run"] as? String) == start.run,
                  (input["start"] as? NSNumber)?.intValue == start.seed,
                  let step = (input["step"] as? NSNumber)?.intValue,
                  let track = CarveTimelineTrack.load(CarveRunStart(run: run, seed: start.seed), from: store) else { continue }
            out[step] = track
        }
        return out
    }

    /// Generative Design: every start of the version's paths made with this run's setup (its setup_hash), by seed, so the
    /// chooser lists the starts of Try another start's runs too. This run's own seeds are always there.
    public nonisolated static func versionStarts(store: CarveFrameStore, run: String, seeds: [Int]) -> [CarveRunStart] {
        var out = seeds.map { CarveRunStart(run: run, seed: $0) }
        let hash = record(store, run: run)?["setup_hash"] as? String
        for other in store.runs() where other != run {
            guard let hash, let r = record(store, run: other), (r["mode"] as? String) == "carve_path",
                  (r["process"] as? String) == "generative_design", (r["setup_hash"] as? String) == hash else { continue }
            out += store.starts(run: other).filter { s in !out.contains { $0.seed == s.seed } }
        }
        return out.sorted { $0.seed < $1.seed }
    }
}

extension CarveAutoPick {
    /// "Try another start" (Generative Design): the path's own job, as a new run of one start, one seed above the highest.
    public static func anotherStart(path job: [String: Any], run: String, seed: Int) throws -> [String: Any] {
        guard (job["mode"] as? String) == "carve_path", CarveFinishJobs.process(job) == "generative_design" else {
            throw TopOptError(message: "only a Generative Design path tries another start")
        }
        guard CarveFrameStore.isValidRunID(run) else { throw TopOptError(message: "not a run name: \(run)") }
        var j = job
        var carve = job["carve"] as? [String: Any] ?? [:]
        carve["run"] = run
        carve["starts"] = 1
        carve["start_seeds"] = [seed]
        j["carve"] = carve
        return j
    }
}
