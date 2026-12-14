// CarveTimelineModel.swift — stage 7 step 19, the Results timeline as one box bar (stage-7-app-plan.md section B row 19;
// his 12-07 words: Preview and Exact "on the same line. One should colour in the other. The "Exact" should be the
// electric blue that is consistent in the app. The "preview" should be a secondary colour, but dotted. For that to
// work, it shouldn't just be a line, but a box.").
//
// Pure: no UI and no files. It reads tracks (one start of one run: its frames and its record) and answers what the bar
// draws (CarveTimelineBar.swift) and what may be picked:
//   • where each frame sits along the bar: the bar is the path's steps (the job's ladder), each step one equal slot, and
//     a step's frames spread across its slot with the step's end at the slot's right edge;
//   • the fills: the preview's reach (dotted), the careful frames' reach (blue): "Whole path alongside" grows blue from
//     the left as the careful run arrives; "Picked step only" turns a picked step's slot blue once its redone step is
//     in; Generative Design is solid blue as it goes, its run being final;
//   • the marks: a tick at every step end, the first split, the path's end;
//   • the pick rule (his 12-07 ruling, item 5): every frame at or above the pass mark can be picked, step ends or not,
//     frames after the first split included; a frame under the mark, or in a step whose end broke (a kept part loose),
//     is greyed and cannot be picked;
//   • the Preview / Final pairing at the same frame;
//   • the frame's numbers and the start chooser's words.
// Every word here goes to him before it ships (the reviewer's rule): `Words` holds them all in one place.
import Foundation
import TopOptKit

/// How the Final comes in ("Exact shape", his 12-07 setting; the job's `exact`).
public enum CarveExactMode: String, Codable, Sendable {
    /// Default: only the picked step is redone the careful way.
    case pickedStepOnly = "pick"
    /// The careful path runs alongside the preview, step by step.
    case wholePathAlongside = "alongside"
}

/// One frame as the timeline reads it.
public struct CarveTimelineFrame: Equatable, Sendable {
    /// Its index in the run's frames.bin (what `CarveFrameStore.mesh` takes).
    public let index: Int
    public let step: Int
    public let round: Int
    public let isStepEnd: Bool
    /// Weight, a share of the start's.
    public let share: Double
    public let grams: Double?
    public let gramsChecked: Bool
    public let margin: Double?
    public let marginChecked: Bool
    public let flags: CarveFrameFlags

    public init(index: Int, step: Int, round: Int, isStepEnd: Bool, share: Double, grams: Double?, gramsChecked: Bool,
                margin: Double?, marginChecked: Bool, flags: CarveFrameFlags = []) {
        self.index = index
        self.step = step
        self.round = round
        self.isStepEnd = isStepEnd
        self.share = share
        self.grams = grams
        self.gramsChecked = gramsChecked
        self.margin = margin
        self.marginChecked = marginChecked
        self.flags = flags
    }

    /// From the engine's frame summary.
    public init(_ f: CarveFrameSummary) {
        self.init(index: f.index, step: f.step, round: f.round, isStepEnd: f.flags.contains(.stepEnd), share: f.share,
                  grams: f.grams, gramsChecked: f.flags.contains(.gramsChecked), margin: f.margin,
                  marginChecked: f.flags.contains(.marginChecked), flags: f.flags)
    }
}

/// One start of one run, as the timeline reads it.
public struct CarveTimelineTrack: Equatable, Sendable {
    public let start: CarveRunStart
    /// In the order the engine wrote them.
    public let frames: [CarveTimelineFrame]
    /// The path's planned steps (the job's ladder), at least the steps made.
    public let steps: Int
    /// The Safety margin: the pass mark, x the load.
    public let passMark: Double
    /// The path has ended (it failed, broke or reached the ladder's last step).
    public let ended: Bool
    /// ★ His 12-12 (a): the path ended at its first step, failing (the part is too weak for the margin): the page opens on
    /// its start (frame 0), whose Holds and grams are the engine's own check of the start.
    public let opensAtStart: Bool

    /// Each frame's place along the bar, in file order (never falling), worked out once.
    public let positions: [Double]
    private let slot: [Int: Int]          // frame index -> its place in `frames`
    private let brokenSteps: Set<Int>     // steps whose end broke (a kept part loose): never offered

    public init(start: CarveRunStart, frames: [CarveTimelineFrame], steps: Int, passMark: Double, ended: Bool,
                opensAtStart: Bool = false) {
        self.start = start
        self.frames = frames
        self.steps = max(steps, (frames.map(\.step).max() ?? -1) + 1, 1)
        self.passMark = passMark
        self.ended = ended
        self.opensAtStart = opensAtStart && !frames.isEmpty
        // One pass for each step's frame count and whether it has ended, one for the places. A step's frames share its
        // slot evenly, its end at the slot's right edge; a step still going leaves room after its latest frame.
        var count: [Int: Int] = [:], closed: Set<Int> = [], broken: Set<Int> = []
        for f in frames {
            count[f.step, default: 0] += 1
            if f.isStepEnd { closed.insert(f.step) }
            if f.isStepEnd && f.flags.contains(.breaks) { broken.insert(f.step) }
        }
        var seen: [Int: Int] = [:], pos: [Double] = [], map: [Int: Int] = [:]
        pos.reserveCapacity(frames.count)
        for (k, f) in frames.enumerated() {
            let i = seen[f.step, default: 0]
            seen[f.step] = i + 1
            let n = Double(count[f.step, default: 1] + (closed.contains(f.step) ? 0 : 1))
            let within = f.isStepEnd ? 1.0 : Double(i + 1) / n
            pos.append((Double(f.step) + within) / Double(self.steps))
            map[f.index] = k
        }
        self.positions = pos
        self.slot = map
        self.brokenSteps = broken
    }

    // MARK: where a frame sits

    /// The frame's place along the bar, 0 (the start) to 1 (the ladder's last step end).
    public func position(of frameIndex: Int) -> Double {
        slot[frameIndex].map { positions[$0] } ?? 0
    }

    /// How far the track has reached along the bar (its latest frame), 0 with none.
    public var reach: Double {
        positions.last ?? 0
    }

    /// The step-end ticks, each at its slot's right edge.
    public var stepTicks: [Double] {
        (1..<steps + 1).map { Double($0) / Double(steps) }
    }

    /// The first split (a pick point), if the path has one.
    public var splitMark: Double? {
        frames.first(where: { $0.flags.contains(.firstSplit) }).map { position(of: $0.index) }
    }

    /// The path's end, once it has one.
    public var endMark: Double? {
        guard ended, let f = frames.last(where: { $0.flags.contains(.pathEnd) }) ?? frames.last else { return nil }
        return position(of: f.index)
    }

    // MARK: the pick rule

    /// Whether a frame can be picked: its strength at or above the pass mark, and its step did not break.
    public func canPick(_ f: CarveTimelineFrame) -> Bool {
        guard let m = f.margin, m >= passMark else { return false }
        return !brokenSteps.contains(f.step)
    }

    /// The greyed spans (frames that cannot be picked), as ranges along the bar.
    public var greyedSpans: [ClosedRange<Double>] {
        var spans: [ClosedRange<Double>] = []
        var prev = 0.0
        for (k, f) in frames.enumerated() {
            let x = positions[k]
            if !canPick(f) {
                if let last = spans.last, abs(last.upperBound - prev) < 1e-12 { spans[spans.count - 1] = last.lowerBound...x }
                else { spans.append(prev...x) }
            }
            prev = x
        }
        return spans
    }

    /// The frame nearest a place along the bar (the scrubber's), or nil with no frames. A binary search: the places
    /// never fall in file order.
    public func frame(nearest x: Double) -> CarveTimelineFrame? {
        guard !positions.isEmpty else { return nil }
        var lo = 0, hi = positions.count - 1
        while lo < hi {
            let mid = (lo + hi) / 2
            if positions[mid] < x { lo = mid + 1 } else { hi = mid }
        }
        // lo: the first place at or past x; the one before may be nearer.
        if lo > 0 && abs(positions[lo - 1] - x) <= abs(positions[lo] - x) { return frames[lo - 1] }
        return frames[lo]
    }
}

/// The bar for one start of a version: the preview's track, and the careful frames as they arrive.
public struct CarveTimelineBarModel: Equatable, Sendable {
    public enum Process: Equatable, Sendable { case topologyOptimization, generativeDesign }

    public let process: Process
    public let exact: CarveExactMode
    /// Topology Optimization: the preview path. Generative Design: its one path (final as it goes).
    public let path: CarveTimelineTrack
    /// "Whole path alongside": the careful path, step by step. Nil until it starts, and for the other modes.
    public let carefulPath: CarveTimelineTrack?
    /// "Picked step only": the redone steps that have arrived (by the step they redo), each the redo's own track.
    public let redoneSteps: [Int: CarveTimelineTrack]

    public init(process: Process, exact: CarveExactMode, path: CarveTimelineTrack, carefulPath: CarveTimelineTrack? = nil,
                redoneSteps: [Int: CarveTimelineTrack] = [:]) {
        self.process = process
        self.exact = exact
        self.path = path
        self.carefulPath = carefulPath
        self.redoneSteps = redoneSteps
    }

    // MARK: the fills

    /// The dotted fill (the preview's reach), 0...reach. None for Generative Design (its run is final).
    public var dottedFill: ClosedRange<Double>? {
        guard process == .topologyOptimization, path.reach > 0 else { return nil }
        return 0...path.reach
    }

    /// The blue fills ("one should colour in the other").
    public var blueFills: [ClosedRange<Double>] {
        switch process {
        case .generativeDesign:
            return path.reach > 0 ? [0...path.reach] : []
        case .topologyOptimization:
            switch exact {
            case .wholePathAlongside:
                guard let c = carefulPath, c.reach > 0 else { return [] }
                // The careful path's reach, placed on the preview's steps.
                return [0...min(1, c.reach * Double(c.steps) / Double(path.steps))]
            case .pickedStepOnly:
                return redoneSteps.keys.sorted().compactMap { s in
                    guard s >= 0, s < path.steps else { return nil }
                    return Double(s) / Double(path.steps)...Double(s + 1) / Double(path.steps)
                }
            }
        }
    }

    // MARK: Preview / Final at the same frame

    /// The careful frame shown for a preview frame (the Preview / Final button): the same step's end for a step end,
    /// else the same step's frame nearest in weight. Nil until that step's careful frames are in.
    public func finalFrame(for previewFrame: CarveTimelineFrame) -> (track: CarveTimelineTrack, frame: CarveTimelineFrame)? {
        let careful: CarveTimelineTrack?
        switch exact {
        case .wholePathAlongside: careful = carefulPath
        case .pickedStepOnly: careful = redoneSteps[previewFrame.step]
        }
        guard process == .topologyOptimization, let t = careful else { return nil }
        // A redo is its own one-step run (its frames carry step 0); the careful path keeps the preview's numbering.
        let step = exact == .pickedStepOnly ? (t.frames.first?.step ?? 0) : previewFrame.step
        let same = t.frames.filter { $0.step == step }
        guard !same.isEmpty else { return nil }
        if previewFrame.isStepEnd {
            guard let end = same.last(where: \.isStepEnd) else { return nil }
            return (t, end)
        }
        let f = same.min { abs($0.share - previewFrame.share) < abs($1.share - previewFrame.share) }!
        return (t, f)
    }

    /// The preview frame shown for a careful frame (the button's other way): the same rule, the other way round.
    public func previewFrame(forCarefulStep step: Int, frame: CarveTimelineFrame) -> CarveTimelineFrame? {
        let same = path.frames.filter { $0.step == step }
        guard !same.isEmpty else { return nil }
        if frame.isStepEnd { return same.last(where: \.isStepEnd) }
        return same.min { abs($0.share - frame.share) < abs($1.share - frame.share) }
    }
}

// MARK: the words (every one goes to him before it ships)

public enum CarveTimelineWords {
    /// "Holds 9.4x, 101 g" when both are from the full check; an estimate says "about".
    public static func numbers(_ f: CarveTimelineFrame) -> String? {
        guard let m = f.margin else { return nil }
        let strength = (f.marginChecked ? "" : "about ") + String(format: "%.1fx", m)
        guard let g = f.grams else { return "Holds \(strength)" }
        let grams = (f.gramsChecked ? "" : "about ") + String(format: "%.0f g", g)
        return "Holds \(strength), \(grams)"
    }

    /// The start chooser: "Start 1 of 3" (start 1 is the main blob).
    public static func start(_ position: Int, of count: Int) -> String {
        "Start \(position) of \(count)"
    }

    public static let tryAnotherStart = "Try another start"
    public static let pick = "Pick"
    public static let preview = "Preview"
    public static let final = "Final"
    public static let splitMark = "Splits here"
    public static let endMark = "Carve ends"   // ★ his 12-12 ruling: never "path" on screen
}

// MARK: reading a track from the version's runs (CarveFrameStore), and which exact mode a final shows

/// What a start's carve.json says that the timeline needs.
public struct CarveRunRecord: Equatable, Sendable {
    /// "carve_path", "carve_redo" or "carve_finish".
    public let mode: String
    /// carve.role: "preview" or "final" (absent on older runs).
    public let role: String?
    /// The ladder's planned steps.
    public let plannedSteps: Int
    public let passMark: Double
    public let ended: Bool
    /// A redo's input: the run and step it redoes.
    public let inputRun: String?
    public let inputStep: Int?

    /// Reads a start's carve.json (written at the start's end); nil when it is missing or unreadable.
    public static func read(_ url: URL) -> CarveRunRecord? {
        guard let doc = json(url) else { return nil }
        let job = doc["job"] as? [String: Any]
        let carve = job?["carve"] as? [String: Any]
        let recipe = doc["recipe"] as? [String: Any]
        let ladder = (recipe?["ladder"] as? [Any])?.count ?? (carve?["rungs"] as? [Any])?.count
            ?? (doc["rungs"] as? [Any])?.count ?? defaultSteps
        let input = doc["input"] as? [String: Any]
        return CarveRunRecord(mode: doc["mode"] as? String ?? job?["mode"] as? String ?? "carve_path",
                              role: doc["role"] as? String ?? carve?["role"] as? String,
                              plannedSteps: max(ladder, 1),
                              passMark: number(doc["pass_mark"]) ?? safetyMargin(job) ?? 1.5,
                              ended: !(doc["path_end"] is NSNull) && doc["path_end"] != nil,
                              inputRun: input?["run"] as? String, inputStep: number(input?["step"]).map { Int($0) })
    }

    /// A start still going has no carve.json yet (#362, 12-10: it is written at the start's end): the run's own
    /// record, `<runs>/<run>/run.json` (the job), says what the bar needs until then.
    public static func readRunning(job url: URL) -> CarveRunRecord? {
        guard let job = json(url) else { return nil }
        let carve = job["carve"] as? [String: Any]
        let input = job["input"] as? [String: Any]
        return CarveRunRecord(mode: job["mode"] as? String ?? "carve_path", role: carve?["role"] as? String,
                              plannedSteps: max((carve?["rungs"] as? [Any])?.count ?? defaultSteps, 1),
                              passMark: safetyMargin(job) ?? 1.5, ended: false,
                              inputRun: input?["run"] as? String, inputStep: number(input?["step"]).map { Int($0) })
    }

    /// The default ladder's steps (B2 `carve.rungs`: 1, 0.9 ... 0.01).
    public static let defaultSteps = 19

    private static func json(_ url: URL) -> [String: Any]? {
        guard let data = try? Data(contentsOf: url) else { return nil }
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
    }
    private static func number(_ v: Any?) -> Double? { (v as? NSNumber)?.doubleValue }
    private static func safetyMargin(_ job: [String: Any]?) -> Double? {
        number((job?["loads"] as? [String: Any])?["safety_margin"])
    }

    /// The exact mode a final shows (#362, 12-10): a carve_redo final is "Picked step only"; a carve_path with
    /// role "final" is "Whole path alongside". Nil for a preview (the bar then takes the project's setting).
    public var exactMode: CarveExactMode? {
        if mode == "carve_redo" { return .pickedStepOnly }
        if mode == "carve_path" && role == "final" { return .wholePathAlongside }
        return nil
    }
}

extension CarveTimelineTrack {
    /// A start's track from the version's runs: its frames written so far (the engine) and its record (carve.json, or
    /// the run's run.json while the start is still going). Nil when the start has neither, or no frames file.
    public static func load(_ start: CarveRunStart, from store: CarveFrameStore) -> CarveTimelineTrack? {
        guard let rec = CarveRunRecord.read(store.carveJSONURL(start))
                ?? CarveRunRecord.readRunning(job: store.runJSONURL(run: start.run)),
              let list = try? store.frames(start) else { return nil }
        var frames = list.frames.map(CarveTimelineFrame.init)
        // ★ His 12-12 (a): a path that failed at its first step shows its start with the engine's own check of it (the
        // pop-up's numbers), never frame 0's estimate.
        var opensAtStart = false
        if rec.ended, let s = CarveTooWeak.startOf(start, store: store), let f = frames.first, f.step == 0, !f.isStepEnd {
            var flags = f.flags.subtracting(.marginAbout).union(.marginChecked)
            if s.grams != nil { flags.insert(.gramsChecked) }
            frames[0] = CarveTimelineFrame(index: f.index, step: f.step, round: f.round, isStepEnd: false, share: f.share,
                                           grams: s.grams ?? f.grams, gramsChecked: s.grams != nil || f.gramsChecked,
                                           margin: s.holds, marginChecked: true, flags: flags)
            opensAtStart = true
        }
        return CarveTimelineTrack(start: start, frames: frames, steps: rec.plannedSteps, passMark: rec.passMark,
                                  ended: rec.ended, opensAtStart: opensAtStart)
    }
}
