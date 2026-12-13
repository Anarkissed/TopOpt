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
    /// "Picked step only", the step already redone (shown as Final): finish the frame that redo matched, once its record
    /// says it passes (a redo whose matched frame fails is never finished).
    case finishRedo(run: String, start: Int)
    /// "Whole path alongside": the careful frame at this place is not in yet.
    case waitForFinal

    /// The plan for the selected frame of `bar` (an index into the path's frames). `showFinal`: the player shows the
    /// careful frame (a redone step's, or the final's).
    /// `finalEnded`: the final carve brings no more frames (#362's round 4): a frame it never reached is redone, as
    /// "Picked step only" does, never "Not ready yet" for a part of the bar that will never turn blue.
    public static func of(_ bar: CarveTimelineBarModel, selected: Int, showFinal: Bool,
                          finalEnded: Bool = false) -> CarvePickPlan? {
        guard let f = bar.path.frames.first(where: { $0.index == selected }) else { return nil }
        switch bar.process {
        case .generativeDesign:
            return .finish(CarveFrameRef(bar.path.start, f))
        case .topologyOptimization:
            switch bar.exact {
            case .wholePathAlongside:
                guard let c = bar.finalFrame(for: f) else {
                    return finalEnded ? .redoThenFinish(pick: CarveFrameRef(bar.path.start, f)) : .waitForFinal
                }
                return .finish(CarveFrameRef(c.track.start, c.frame))
            case .pickedStepOnly:
                if showFinal, let t = bar.redoneSteps[f.step] { return .finishRedo(run: t.start.run, start: t.start.seed) }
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
    /// Kept parts the file check found missing or loose ("Loses a part"), of `partCount`.
    public let lostParts: Int
    public let partCount: Int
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
                                   margin: margin, grams: grams, lostParts: lost, partCount: parts.count, mirror: mirror,
                                   mirrorMatch: match, fileURL: store.finishedURL(s))
    }

    /// ★ His 12-12 (TOSolver's field): how the finish's strength check ended when it did not read normally — "free_space",
    /// "out_of_memory", "check_shape_unusable" or "engine_fault"; nil when it read the shape (or an older record).
    public static func checkCode(_ store: CarveFrameStore, _ s: CarveRunStart) -> String? {
        store.record(s)?["check_code"] as? String
    }

    /// The engine's verdict and every kept part in the file. (The engine's `passes` already fails a kept part that is
    /// missing or loose: its file check writes it into `reason`. The parts are read again here so a record that says
    /// otherwise is never offered.)
    public var holds: Bool { passes && lostParts == 0 }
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
    public static let waitTitle = "Not ready yet"
    public static let waitText = "Its final shape is still on its way. Pick it when its part of the bar turns blue."
    public static let failedTitle = "This shape does not pass"
    /// ★ His 12-12 decision (TOSolver's entry 5, A): the pop-up shows the reason only in one of his four approved forms;
    /// anything else from the engine (a raw number, a code) goes to the log only (#362's review N4).
    public static func failedText(_ reason: String) -> String {
        shownReason(reason).map { "\($0). Try the step before it." } ?? "Try the step before it."
    }

    /// His approved reasons: "Holds 1.7x; it needs 2.0x", "Loses a part", "Print file has open edges" (★ his 12-12: "Its
    /// strength check stopped early" is gone: the check's own code says what happened, `stop(forCheckCode:)`). ★ #362 12-12: the engine joins two or more as sentences ("Holds 1.7x; it needs 2.0x. Loses a
    /// part"): each approved one is shown, in its order; anything else is left out. Nil when none is approved.
    static func shownReason(_ reason: String) -> String? {
        let known = reason.components(separatedBy: ". ")
            .map { $0.trimmingCharacters(in: CharacterSet(charactersIn: ".").union(.whitespacesAndNewlines)) }
            .filter(approved)
        return known.isEmpty ? nil : known.joined(separator: ". ")
    }

    /// ★ #362 12-12: a finish that lost a part adds "Loses a part" to the engine's reason when it is not there yet (a
    /// strength reason still shows beside it).
    static func reason(_ reason: String, lostParts: Int) -> String {
        guard lostParts > 0 else { return reason }
        let r = reason.trimmingCharacters(in: CharacterSet(charactersIn: ".").union(.whitespacesAndNewlines))
        if r.components(separatedBy: ". ").contains(losesAPart) { return reason }
        return r.isEmpty ? losesAPart : r + ". " + losesAPart
    }

    private static func approved(_ reason: String) -> Bool {
        if [losesAPart, "Print file has open edges"].contains(reason) { return true }
        let holds = #"^Holds [0-9]+(\.[0-9]+)?x; it needs [0-9]+(\.[0-9]+)?x$"#
        return reason.range(of: holds, options: .regularExpression) != nil
    }
    /// ★ His 12-12 (his yes, word for word): said when the shape he picked could not be strength-checked and the next
    /// heavier one on the timeline was finished in its place.
    public static let heavierInstead = "The shape you picked couldn\u{2019}t be strength-checked, so the next heavier shape on "
        + "the timeline was finished instead."

    /// ★ His 12-12: the finish's strength check stopped (TOSolver's check_code): no space → the approved "Free space, then run
    /// again"; out of memory (already tried twice) → release 29's out-of-memory pop-up; an engine fault → release 29's
    /// "unknown" pop-up, never a retry. Nil for a check that read the shape, or one it could not read (handled apart).
    @MainActor static func stop(forCheckCode code: String?, detail: String = "", onIPad: Bool) -> FailureNotice? {
        switch code {
        case "free_space": return CarveRun.plainCarveStop("Free space, then run again")
        case "out_of_memory":
            guard var n = FailureNotice.of(code: "out_of_memory", detail: detail) else { return nil }
            n.cause = FailureNoticeWords.onThisDevice(n.cause, iPad: onIPad)
            return n
        case "engine_fault": return FailureNotice.of(code: "unknown", detail: "engine_fault" + (detail.isEmpty ? "" : ": " + detail))
        default: return nil
        }
    }
    public static let nonePassTitle = "No shape passes"
    public static let nonePassText = "None of the shapes so far passes the Safety margin, so nothing was sent to Lattice."
    public static let losesAPart = "Loses a part"
    public static let mirror = "Mirror"
    public static let stillRunningTitle = "Still running"
    public static let stillRunningText = "Try another start once this run ends."
    /// A pick that stopped for a technical reason (never a verdict on the shape); the technical text goes in its log.
    public static let stoppedTitle = "Finishing paused"
    public static let stoppedText = "Pick the shape again to try once more."
    /// Try another start could not build its job (the technical text goes in the log).
    public static let anotherStartTitle = "Run it from Setup"
    public static let anotherStartText = "This run's setup did not read back here. Run it again from Setup for a new start."
    /// Send to Lattice could not read the finish's files (the technical text goes in the log).
    public static let latticeReadTitle = "Finish it once more"
    public static let latticeReadText = "Its files did not read back here. Pick the shape again, then Send to Lattice."
}

/// The frame the "Picked" card shows (the automatic flow moves it to each frame it tries).
public struct CarvePickedFrame: Equatable, Sendable {
    public let start: CarveRunStart
    public let index: Int
    public let numbers: String?
    public init(start: CarveRunStart, index: Int, numbers: String?) {
        self.start = start; self.index = index; self.numbers = numbers
    }
}

@MainActor
public final class CarvePickFlow: ObservableObject, Identifiable {
    public enum Phase: Equatable {
        case idle, redoing, finishing, done
        case waiting               // "Whole path alongside": the careful frame is not in yet
        case failed(String)        // a VERDICT: the redo or the finish ran and its check does not pass (the reason)
        case cancelled             // Close: stopped by him, nothing said
        case error(String)         // stopped for a technical reason (no worker, a file that did not come back): never a verdict
        /// ★ His 12-12: the finish's strength check stopped for a reason with its own approved pop-up (no space, no memory
        /// twice, an engine fault): never a verdict on the shape.
        case stopped(FailureNotice)
        /// ★ His 12-12: the strength check could not read this shape (check_shape_unusable): the next heavier step on the
        /// same path is finished instead (`CarveRun.startPick`); the automatic flow tries its next candidate.
        case unchecked

        /// A stop that is not a verdict (no worker, no space, no memory, an engine fault): the automatic flow's hand-off waits.
        var isTechnicalStop: Bool {
            switch self {
            case .error, .stopped: return true
            default: return false
            }
        }
    }

    public nonisolated let id = UUID()
    /// ★ #362's review B2: when the pick began (the Finishing carve clock), kept with the pick, never with its card.
    public let startedAt = Date()
    public let template: CarveRunJob
    public let store: CarveFrameStore
    public let runner: CarveRunning
    public let choice: CarveFinishChoice
    @Published public private(set) var phase: Phase = .idle
    @Published public private(set) var result: CarveFinishedResult?
    @Published public private(set) var mirrors: [CarveFinishedResult] = []
    @Published public private(set) var mirroring = false
    /// ★ His 12-12: each shape of this pick the strength check could not read, and why (the log of the "unknown" pop-up).
    private(set) var uncheckedLog: [String] = []
    /// The frame the "Picked" card shows.
    @Published public var picked: CarvePickedFrame?
    /// Called when a redo run has ended in the version (the bar's redone steps change).
    public var onRunsChanged: (() -> Void)?
    /// Called when the automatic flow starts finishing a frame (its panel opens then, never empty).
    public var onTrying: (() -> Void)?
    /// The automatic flow is still working (a return to the version waits for it rather than starting another).
    @Published public private(set) var working = false
    /// ★ step 21: the start whose newest frame is the engine's latest shape while it finishes, and how many have come.
    @Published public private(set) var engineShape: CarveRunStart?
    @Published public private(set) var engineFrames = 0
    func noteEngineFrame(_ s: CarveRunStart) { engineShape = s; engineFrames += 1 }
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
        // ★ his 12-11 words: every updated shape from the engine shows while it finishes (the Results page morphs to it)
        let end = try await runner.run(rj, store: store, resume: false, callbacks: CarveRunCallbacks(onFrame: { [weak self] ev in
            Task { @MainActor in self?.noteEngineFrame(CarveRunStart(run: ev.run, seed: ev.startSeed)) }
        }), cancel: cancelFlag)
        if end.state == .cancelled || cancelFlag.isCancelled { throw PickStop.cancelled }
        guard end.state == .done else { throw TopOptError(message: end.message ?? "The run stopped early.") }
    }

    enum PickStop: Error { case cancelled }

    /// The frame a done redo matched, when its record says it passes; else the phase says why (a verdict) and nil.
    private func matchedFrame(ofRedo redoRun: String, start: Int) throws -> CarveFrameRef? {
        guard let rec = store.record(CarveRunStart(run: redoRun, seed: start)),
              let m = CarveFinishJobs.matched(redoRecord: rec, redoRun: redoRun, start: start) else {
            throw TopOptError(message: "The final shape did not come back (no matched frame in \(redoRun)'s record).")
        }
        guard m.passes else {
            phase = .failed(m.reason)
            return nil
        }
        return m.frame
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
            // ★ #362's round 2: only a redo with a matched frame is reused (one without it is redone, never stuck)
            if same, let rec = store.record(CarveRunStart(run: run, seed: pick.start)),
               CarveFinishJobs.matched(redoRecord: rec, redoRun: run, start: pick.start) != nil { return run }
        }
        return nil
    }

    /// Runs a pick's plan to its finished result. Returns whether the result passes.
    @discardableResult
    public func run(_ plan: CarvePickPlan) async -> Bool {
        result = nil
        mirrors = []
        // ★ #362's review N10: a pick that does not end in a passing shape leaves none of its own unfinished runs in the
        // version: its finish, and a redo it began that never completed. A completed redo stays, whatever its verdict
        // (the bar shows the redone step, and picking that step finishes it). Its jobs have stopped by now: each runJob
        // waits for its runner.
        var made: [String] = []
        defer {
            if phase != .done, phase != .waiting, !made.isEmpty {
                for r in made { store.remove(run: r) }
                onRunsChanged?()
            }
        }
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
                    made.append(redoRun)
                    try await runJob(try CarveFinishJobs.redo(path: job, pick: pick, run: redoRun), run: redoRun,
                                     seed: pick.start)
                    made.removeAll { $0 == redoRun }   // completed: it stays
                    onRunsChanged?()
                }
                guard let m = try matchedFrame(ofRedo: redoRun, start: pick.start) else { return false }
                frame = m
            case .finishRedo(let redoRun, let start):
                guard let m = try matchedFrame(ofRedo: redoRun, start: start) else { return false }
                frame = m
            }
            phase = .finishing
            var finRun = newRun()
            var memoryRetried = false
            while true {
                made.append(finRun)
                do {
                    try await runJob(try CarveFinishJobs.finish(path: job, frame: frame, run: finRun, choice: choice),
                                     run: finRun, seed: frame.start)
                } catch let e where !(e is PickStop) {
                    // a finish whose strength check stopped says why in its record, however the run itself ended
                    guard CarveFinishedResult.checkCode(store, CarveRunStart(run: finRun, seed: frame.start)) != nil else { throw e }
                }
                // ★ his 12-12: out of memory is tried ONCE more by itself, then said in release 29's pop-up
                guard CarveFinishedResult.checkCode(store, CarveRunStart(run: finRun, seed: frame.start)) == "out_of_memory",
                      !memoryRetried else { break }
                memoryRetried = true
                store.remove(run: finRun)
                made.removeAll { $0 == finRun }
                finRun = newRun()
            }
            let code = CarveFinishedResult.checkCode(store, CarveRunStart(run: finRun, seed: frame.start))
            let why = store.record(CarveRunStart(run: finRun, seed: frame.start))?["reason"] as? String ?? ""
            if let n = CarvePickWords.stop(forCheckCode: code, detail: why, onIPad: !(runner is WorkerCarveRunner)) {
                phase = .stopped(n)
                return false
            }
            if code == "check_shape_unusable" {
                uncheckedLog.append("check_shape_unusable (\(finRun)): " + (why.isEmpty ? "the strength check could not read the shape" : why))
                phase = .unchecked
                return false
            }
            guard let r = CarveFinishedResult.read(store, CarveRunStart(run: finRun, seed: frame.start)) else {
                throw TopOptError(message: "The finished shape did not come back (no record or file in \(finRun)).")
            }
            finished = frame
            result = r
            if r.holds {
                phase = .done
            } else {
                phase = .failed(CarvePickWords.reason(r.reason, lostParts: r.lostParts))
            }
            return r.holds
        } catch {
            phase = Self.stop(error, cancelled: cancelFlag.isCancelled)
            return false
        }
    }

    /// A thrown stop: his Close, or a technical error (never a verdict on the shape).
    static func stop(_ error: Error, cancelled: Bool) -> Phase {
        if cancelled || error is PickStop || error is CancellationError { return .cancelled }
        return .error((error as? TopOptError)?.message ?? error.localizedDescription)
    }

    /// ★ His 12-12 (#362's call on existing words): the check could not read the shape and there is no heavier step to
    /// finish instead: release 29's "unknown" pop-up, its log naming both reasons. (Finishing it again "as it is" comes when
    /// step 12b's keep_as_is finish is in this release's engine.)
    func noHeavierStep(from selected: Int?) {
        let log = (uncheckedLog + ["no heavier step to finish instead (frame \(selected.map(String.init) ?? "?") is on the path's "
                                   + "first step)"]).joined(separator: "\n")
        phase = .stopped(FailureNotice.of(code: "unknown", detail: log) ?? FailureNotice(code: "unknown", detail: log))
    }

    /// Says how the pick ended, in a centred pop-up: a verdict, a wait, or a technical stop (its text in the log).
    /// Nothing for Close, and nothing while it runs or when it is done (the panel shows it).
    public func say() {
        switch phase {
        case .failed(let why): AppPopups.shared.show(CarvePickWords.failedTitle, CarvePickWords.failedText(why), log: why)
        case .waiting: AppPopups.shared.show(CarvePickWords.waitTitle, CarvePickWords.waitText)
        case .error(let log): AppPopups.shared.show(CarvePickWords.stoppedTitle, CarvePickWords.stoppedText, log: log)
        case .stopped(let n): n.popUp()
        case .idle, .redoing, .finishing, .done, .cancelled, .unchecked: break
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
            if case .error(let log) = Self.stop(error, cancelled: cancelFlag.isCancelled) {
                AppPopups.shared.show(CarvePickWords.stoppedTitle, CarvePickWords.stoppedText, log: log)
            }
        }
    }

    /// "Optimize, then Lattice": the lightest frame that passes on checked numbers, finished; if its finish fails, the
    /// next lightest (at most three). Returns the passing result, or nil after saying "No shape passes" in a centred
    /// pop-up (nothing failing is ever sent on). A Close or a technical stop ends it there: no verdict is said for
    /// shapes it never checked (a technical stop says so in its own pop-up).
    /// `finalEnded`: the final carve has ended (#362, 12-12), so a frame it never reached will never be ready: it is redone
    /// as a manual pick does (round 5), never waited for.
    public func autoPick(_ bar: CarveTimelineBarModel, tracks: [CarveTimelineTrack],
                         finalEnded: Bool = false) async -> CarveFinishedResult? {
        working = true
        defer { working = false }
        var notReady = 0   // "Whole path alongside": candidates whose careful frame is not in yet
        for c in CarveAutoPick.passing(tracks).prefix(CarveAutoPick.tries) {
            let plan: CarvePickPlan
            switch (bar.process, bar.exact) {
            case (.generativeDesign, _):
                plan = .finish(CarveFrameRef(c.track.start, c.frame))
            case (.topologyOptimization, .pickedStepOnly):
                plan = .redoThenFinish(pick: CarveFrameRef(c.track.start, c.frame))
            case (.topologyOptimization, .wholePathAlongside):
                // never finished from the preview: only a frame whose careful frame is in
                if let f = bar.finalFrame(for: c.frame) {
                    plan = .finish(CarveFrameRef(f.track.start, f.frame))
                } else if finalEnded {
                    // ★ #362's round 5 (B7): the ended final never reached it: redone, as a manual pick does (his rule: the
                    // LIGHTEST passing shape, never skipped for a heavier one)
                    plan = .redoThenFinish(pick: CarveFrameRef(c.track.start, c.frame))
                } else {
                    notReady += 1   // the final is still going: it may reach it
                    continue
                }
            }
            picked = CarvePickedFrame(start: c.track.start, index: c.frame.index, numbers: CarveTimelineWords.numbers(c.frame))
            onTrying?()
            if await run(plan), let r = result { return r }
            switch phase {
            case .cancelled: return nil
            case .error, .stopped: say(); return nil
            default: continue   // a verdict, or a shape the check could not read (★ his 12-12): the next lightest
            }
        }
        if notReady > 0 {   // not "No shape passes": the careful frames it needs are not in yet
            phase = .waiting
            say()
            return nil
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
    /// its redone step arrives). The latest of a step, by its run record's time, when there are two.
    public nonisolated static func redoneSteps(store: CarveFrameStore, of start: CarveRunStart) -> [Int: CarveTimelineTrack] {
        var out: [Int: CarveTimelineTrack] = [:]
        var when: [Int: (Date, String)] = [:]
        for run in store.runs() where run != start.run {
            guard let r = record(store, run: run), (r["mode"] as? String) == "carve_redo",
                  let input = r["input"] as? [String: Any], (input["run"] as? String) == start.run,
                  (input["start"] as? NSNumber)?.intValue == start.seed,
                  let step = (input["step"] as? NSNumber)?.intValue,
                  let track = CarveTimelineTrack.load(CarveRunStart(run: run, seed: start.seed), from: store) else { continue }
            let t = (try? store.runJSONURL(run: run).resourceValues(forKeys: [.contentModificationDateKey]))?
                .contentModificationDate ?? .distantPast
            if let w = when[step], (w.0, w.1) > (t, run) { continue }
            when[step] = (t, run)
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
            throw TopOptError(message: "only a Generative Design carve tries another start")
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

// MARK: - the run's picks (the screen's Pick, Try another start, and Optimize then Lattice when the run ends)

extension CarveRun {
    /// Pick on the bar: the plan for the selected frame, run to its finished result. Blocked while the run is going
    /// (the bar greys Pick until it ends): a pick is a heavy job of its own.
    public func startPick(_ track: CarveTimelineTrack, _ frame: CarveTimelineFrame) {
        guard !isRunning, let bar, let sel = selected, let runner,
              let plan = CarvePickPlan.of(bar, selected: sel, showFinal: showFinal,
                                          finalEnded: Self.finalEnded(bar, finalRun: finalRun, store: store,
                                                                      runEnded: runEnded)) else { return }
        if plan == .waitForFinal {
            AppPopups.shared.show(CarvePickWords.waitTitle, CarvePickWords.waitText)
            return
        }
        let flow = newPickFlow(runner)
        flow.picked = CarvePickedFrame(start: track.start, index: frame.index, numbers: CarveTimelineWords.numbers(frame))
        pick = flow
        let before = pickTask
        pickTask = Task { @MainActor in
            await before?.value   // a pick closed just now winds down first
            guard !flow.cancelFlag.isCancelled else { return }
            await flow.run(plan)
            // ★ his 12-12: a shape the strength check could not read: the next heavier step on the same path is finished in
            // its place, and said so; with no heavier step, release 29's "unknown" pop-up.
            // ★ #362's round 12 (B10): walked on the PICKED path, from the frame just tried: never from the bar as it is now
            // (after "Run in the Background" he may scrub, play or change the start). The bar follows only while it still
            // shows the shape just tried; his own scrubbing is never moved.
            var heavier = false
            var from = sel
            while case .unchecked = flow.phase, !flow.cancelFlag.isCancelled {
                guard let next = Self.heavierStep(bar, from: from,
                                                  finalEnded: Self.finalEnded(bar, finalRun: self.finalRun, store: self.store,
                                                                              runEnded: self.runEnded)) else {
                    flow.noHeavierStep(from: from)
                    break
                }
                if self.bar?.path.start == bar.path.start, self.selected == from {
                    self.selected = next.frame.index
                    self.showFinal = false
                }
                from = next.frame.index
                flow.picked = CarvePickedFrame(start: bar.path.start, index: next.frame.index,
                                               numbers: CarveTimelineWords.numbers(next.frame))
                heavier = true
                await flow.run(next.plan)
            }
            if heavier, case .done = flow.phase {
                // ★ #362's round 12, his 12-12 rule "a note, not a warning": the info card (like "Now on vN"), his words.
                // ★ His 12-13 ("such massive text"): the sentence is the card's text, at the text's size, with no title
                // (as a title it was drawn in the large title size)
                AppPopups.shared.help("", CarvePickWords.heavierInstead)
            } else {
                flow.say()
            }
        }
    }

    /// ★ His 12-12: the next heavier step on the same path as the frame `selected`: the end of the step before its own,
    /// with its pick plan. Nil for a frame of the path's first step (or a heavier step the final carve has not reached).
    static func heavierStep(_ bar: CarveTimelineBarModel, from selected: Int,
                            finalEnded: Bool) -> (frame: CarveTimelineFrame, plan: CarvePickPlan)? {
        guard let f = bar.path.frames.first(where: { $0.index == selected }), f.step > 0,
              let end = bar.path.frames.last(where: { $0.isStepEnd && $0.step == f.step - 1 }),
              let plan = CarvePickPlan.of(bar, selected: end.index, showFinal: false, finalEnded: finalEnded),
              plan != .waitForFinal else { return nil }
        return (end, plan)
    }

    /// Send to Lattice for a finished shape that holds: the panel's button and the automatic flow both come here. A second
    /// send of the same shape in the same turn is ignored (the automatic hand-off and a tap landing together send once;
    /// step 22's `sendToLattice` also ignores a repeat while its page opens).
    /// With no workspace up for this version (Home, another version), nothing is sent: the shape stays in the pick panel,
    /// and an automatic flow's hand-off waits (`handOffPending`) for the version's next open (`resumeHandOff`).
    public func sendToLattice(_ r: CarveFinishedResult) {
        guard r.holds, sendingToLattice != r.start, let send = CarveRunCenter.shared.onSendToLattice else { return }
        sendingToLattice = r.start
        DispatchQueue.main.async { [weak self] in self?.sendingToLattice = nil }
        if send(self, r) { handOffPending = false }
    }

    /// The version is open again (its workspace, or its Results): an automatic flow's shape that waits is sent now; a
    /// flow that stopped before its shape (iOS's stop, a technical stop) runs again. A flow still working sends itself.
    public func resumeHandOff() {
        guard handOffPending, thenLattice, phase == .done else { return }
        if let r = pick?.result, r.holds { sendToLattice(r); return }
        if autoFlow?.working == true || handOffStopped { return }   // a technical stop waits for his own pick
        startAutoPick()
    }

    /// Whether Send to Lattice is wired (else the panel's button stays grey).
    public var canSendToLattice: Bool { CarveRunCenter.shared.onSendToLattice != nil }

    /// Close on the pick's panel: its run stops (nothing is said), and the run's panel shows again. Also when this run
    /// is replaced by a new Run, or iOS stops the app's background work.
    /// `keepHandOff`: iOS's stop keeps an automatic flow's hand-off waiting for the next open; his Close and a new Run
    /// end it.
    public func closePick(keepHandOff: Bool = false) {
        pick?.cancel()
        pick = nil
        autoFlow?.cancel()
        autoFlow = nil
        if !keepHandOff { handOffPending = false }
    }

    /// "Optimize, then Lattice", from finish(_:) when the run is done: the lightest passing shape on checked numbers,
    /// finished and handed to Lattice; "No shape passes" when there is none.
    /// Runs with no workspace up too (a Mac run he left for Home): its shape then waits in the pick panel, sent on the
    /// version's next open (`handOffPending`, kept with the run).
    func startAutoPick() {
        guard let runner else { return }
        handOffPending = true
        guard let bar else {
            handOffPending = false   // nothing to send
            AppPopups.shared.show(CarvePickWords.nonePassTitle, CarvePickWords.nonePassText)
            return
        }
        let tracks = starts.isEmpty ? [bar.path] : starts.compactMap { CarveTimelineTrack.load($0, from: store) }
        let finalEnded = Self.finalEnded(bar, finalRun: finalRun, store: store, runEnded: runEnded)
        let flow = newPickFlow(runner)
        autoFlow?.cancel()
        autoFlow = flow
        flow.onTrying = { [weak self, weak flow] in   // the panel opens with the first frame tried, never empty
            if let self, let flow, self.pick == nil { self.pick = flow }
        }
        let before = pickTask
        pickTask = Task { @MainActor in
            await before?.value
            guard !flow.cancelFlag.isCancelled else { return }
            if let r = await flow.autoPick(bar, tracks: tracks, finalEnded: finalEnded) {
                self.sendToLattice(r)
            } else if flow.phase.isTechnicalStop {
                self.handOffStopped = true   // the hand-off waits: tried again once in the next app open, not on every tap
            } else if case .waiting = flow.phase {
                // "Whole path alongside" without its careful frames yet: the hand-off waits
            } else if !flow.cancelFlag.isCancelled {
                self.handOffPending = false   // no shape passes: nothing to send, said in its pop-up
            }
        }
    }

    /// #362 (12-12): the final carve ("Final carve alongside") will bring no more frames: this run has ended (round 5, B8:
    /// a run ends only after the worker followed its final to its end; and a run with no final, round 4), its path ended,
    /// or its own run is done, failed or cancelled ("stopped" carries on, so it has not ended).
    static func finalEnded(_ bar: CarveTimelineBarModel?, finalRun: String?, store: CarveFrameStore,
                           runEnded: Bool = false) -> Bool {
        if runEnded { return true }
        if bar?.carefulPath?.ended == true { return true }
        guard let f = finalRun else { return false }
        guard let state = CarvePickFlow.record(store, run: f)?["state"] as? String else { return false }
        return ["done", "failed", "cancelled"].contains(state)
    }

    /// Generative Design's "Try another start": the path's own job (kept with the run; the run's bytes for a run from
    /// before step 21) as a new run of one start, one seed above the highest.
    public func tryAnotherStart() {
        guard job.process == .generativeDesign, let runner else { return }
        guard !isRunning, pick == nil else {   // ★ #362's review B3: a pick finishing is part of this run
            AppPopups.shared.show(CarvePickWords.stillRunningTitle, CarvePickWords.stillRunningText)
            return
        }
        do {
            let kept = store.job(run: job.run)
            guard let path = try kept ?? (JSONSerialization.jsonObject(with: job.jobJSON) as? [String: Any]) else {
                throw TopOptError(message: "the run's job did not read back")
            }
            let seed = CarveAutoPick.nextSeed(starts.map(\.seed) + job.seeds)
            let newRun = store.newRunID()
            let data = try CarveJob.data(try CarveAutoPick.anotherStart(path: path, run: newRun, seed: seed))
            let rj = CarveRunJob(projectID: job.projectID, run: newRun, jobJSON: data, modelPath: job.modelPath,
                                 projectName: job.projectName, process: job.process, exact: job.exact, seeds: [seed],
                                 resolution: job.resolution, materialsPath: job.materialsPath, rulesPath: job.rulesPath)
            CarveRunCenter.shared.start(rj, versionLabel: versionLabel, exact: projectExact, runner: runner, store: store)
        } catch {
            AppPopups.shared.show(CarvePickWords.anotherStartTitle, CarvePickWords.anotherStartText,
                                  log: (error as? TopOptError)?.message ?? error.localizedDescription)
        }
    }

    private func newPickFlow(_ runner: CarveRunning) -> CarvePickFlow {
        let flow = CarvePickFlow(template: job, store: store, runner: runner, choice: .forVersion(store))
        flow.onRunsChanged = { [weak self] in self?.reload(runsChanged: true) }
        return flow
    }
}

extension CarveRunJob {
    /// ★ Step 21: a path run made again from the job kept with it (job.json), for a hand-off that waits after the app was
    /// closed. The files it needs on this machine (the model, the materials, the rules) are today's request's.
    public static func kept(run: String, store: CarveFrameStore, request: RunRequest, exact: ExactShape) -> CarveRunJob? {
        kept(run: run, store: store, modelPath: request.modelPath, projectName: request.projectName,
             resolution: request.resolution, materialsPath: request.materialsPath, rulesPath: request.rulesPath, exact: exact)
    }

    static func kept(run: String, store: CarveFrameStore, modelPath: String, projectName: String, resolution: Int,
                     materialsPath: String, rulesPath: String, exact: ExactShape) -> CarveRunJob? {
        guard let data = try? Data(contentsOf: store.jobURL(run: run)),
              let j = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              (j["mode"] as? String) == "carve_path" else { return nil }
        let carve = j["carve"] as? [String: Any] ?? [:]
        let process: DesignProcess = (carve["process"] as? String) == "generative_design" ? .generativeDesign
            : .topologyOptimization
        let seeds = (carve["start_seeds"] as? [NSNumber])?.map(\.intValue) ?? [0]
        return CarveRunJob(projectID: store.projectID, run: run, jobJSON: data, modelPath: modelPath,
                           projectName: projectName, process: process, exact: exact, seeds: seeds,
                           resolution: (j["resolution"] as? NSNumber)?.intValue ?? resolution,
                           materialsPath: materialsPath, rulesPath: rulesPath)
    }
}
