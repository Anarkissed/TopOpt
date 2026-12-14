// TOSampleStops.swift — ★ Release 30, the live TO Setup sample (plan 2, approved 12-12): where each stop button lands on
// a version's carve. Pure: no files and no UI; the run model (TOSampleRun) feeds it what the engine wrote.
//
//   * The shapes a stop can land on are the version's START (the first shape the carve checks: its own checked numbers
//     come in the start's record at the version's end; its grams are known from the first frame) and every STEP END the
//     engine checked, except a step whose end broke (a kept part loose: never offered, as on the Results timeline).
//   * A MARGIN stop lands on the LIGHTEST shape whose check is at least that margin (his 8.3 ruling, plan 2 s3: "the
//     lightest shape that still holds that margin"). Two shapes of the same grams: the stronger, then the later step.
//     When no shape holds it, not even the start, the margin is too high for the sample as it is: the page shows the start
//     with its real numbers and the approved pop-up (`.tooHigh`).
//   * A WEIGHT stop lands on the shape nearest that weight (plan 2 s3); two equally near: the lighter.
//   * A stop is "On its way" until the carve has passed it (a step under the margin, or at or under the weight, has come)
//     or the version's path has ended. The path's end is final (a later step that holds more than the one before can
//     still move a landing lighter while the carve goes on).
//   * The margin buttons: 150 · 175 · 200 % plus the user's own when it is another, lightest shape on the left (ascending
//     margins). The weight buttons ascending, lightest on the left. The % is of the main blob's start weight.
import Foundation

/// One checked shape of a sample version: its start, or a step's end.
public struct TOSampleShape: Equatable, Hashable, Sendable {
    public enum Place: Equatable, Hashable, Sendable {
        case start
        /// The engine's step (0-based, as in the frames).
        case step(Int)
    }
    public let place: Place
    /// The frame to show for it: a step's end frame; for the start, the version's first frame (his 12-12 (a)).
    public let frameIndex: Int
    /// Printed grams (the full check's; the start's until then from its first frame, which the engine scales from it).
    public let grams: Double
    /// Strength, times the load (the full check's). Nil only for the start, until its check comes at the version's end.
    public let holds: Double?
    /// The check is under the pass mark (150 %).
    public let fails: Bool
    /// After the rejoin a kept part is loose: never landed on.
    public let breaks: Bool

    public init(place: Place, frameIndex: Int, grams: Double, holds: Double?, fails: Bool = false, breaks: Bool = false) {
        self.place = place; self.frameIndex = frameIndex; self.grams = grams; self.holds = holds
        self.fails = fails; self.breaks = breaks
    }

    public var step: Int? {
        if case .step(let s) = place { return s }
        return nil
    }
}

/// One version of the sample: Topology Optimization's one carve, or one start of Generative Design ("Version n").
public struct TOSampleVersion: Equatable, Sendable {
    /// 1-based ("Version 1" is seed 0, the main blob).
    public let number: Int
    public let seed: Int
    /// Its frames on disk: `store.frames(start)`, `store.mesh(start, frame:)`.
    public let start: CarveRunStart
    /// Frames written so far.
    public var frameCount = 0
    /// Its start (nil until its first frame is in).
    public var startShape: TOSampleShape?
    /// Its step ends so far, in order.
    public var steps: [TOSampleShape] = []
    public var latestStep: Int?
    public var latestRound: Int?
    /// Its path has ended (its record is in).
    public var ended = false

    public var started: Bool { frameCount > 0 }

    public init(number: Int, seed: Int, start: CarveRunStart, frameCount: Int = 0, startShape: TOSampleShape? = nil,
                steps: [TOSampleShape] = [], latestStep: Int? = nil, latestRound: Int? = nil, ended: Bool = false) {
        self.number = number; self.seed = seed; self.start = start; self.frameCount = frameCount
        self.startShape = startShape; self.steps = steps; self.latestStep = latestStep; self.latestRound = latestRound
        self.ended = ended
    }
}

/// A stop button.
public enum TOSampleStop: Equatable, Hashable, Sendable {
    /// "Stop at margin": the margin, times the load (1.5 = 150 %).
    case margin(Double)
    /// "Stop at weight": printed grams.
    case weight(Double)
}

/// Where a stop lands on one version.
public enum TOSampleLanding: Equatable, Sendable {
    /// Play to this shape.
    case shape(TOSampleShape)
    /// Its shape has not come yet ("On its way").
    case onItsWay
    /// A margin no shape holds, not even the start: show the start with its numbers and the approved pop-up ("The sample
    /// holds {x} its load. Your {m} safety margin is too high for it as it is. Lower the margin."): x = start.holds,
    /// m = margin.
    case tooHigh(start: TOSampleShape, margin: Double)
}

/// What the engine wrote for one start, as the sample reads it (TOSampleRun's reader).
public struct TOSampleTrackRead: Equatable, Sendable {
    public var frames: [CarveTimelineFrame]
    /// The start's own checked numbers (its record's start_printed_grams and start_margin), at the version's end.
    public var startGrams: Double?
    public var startHolds: Double?
    /// The record says the path ended.
    public var ended: Bool

    public init(frames: [CarveTimelineFrame], startGrams: Double? = nil, startHolds: Double? = nil, ended: Bool = false) {
        self.frames = frames; self.startGrams = startGrams; self.startHolds = startHolds; self.ended = ended
    }
}

public enum TOSampleStops {
    /// The margin buttons he set (plan 2, ruling 4): 150 · 175 · 200 %.
    public static let marginPresets: [Double] = [1.5, 1.75, 2.0]
    /// The weight buttons, grams, for the 54 N recipe. Plan 2 (s3, s8): the buttons "follow whatever is picked", in its
    /// three roles on the real carve: the START (100 %), a shape between, and the LIGHTEST step, under the margin, so
    /// "lighter means weaker" is plain; each lands on its own shape, none on a margin stop's (150 / 175 / 200 %: steps
    /// 7 / 5 / 4). On the real 54 N Topology Optimization carve (TX, the start fix; TOSurface 12-13) they read
    /// "22 g · 45 %", "30 g · 61 %", "49 g · 100 %" (a button's grams over the start's 49.02 g) and land on step 8
    /// (22.10 g, 1.41x), step 1 (30.43 g, 2.81x) and the start (49.02 g, 3.27x). Plan 2's 20 / 33 / 42 g were the
    /// 40 N run's (its start 42.3 g); at 54 N, 42 g read "42 g · 86 %" (362's independent review of B, 12-13).
    public static let weightGrams: [Double] = [22, 30, 49]
    /// The old name (B's branch may read it): the same grams.
    public static var provisionalWeightGrams: [Double] { weightGrams }

    private static let eps = 1e-9

    /// The margin buttons: the presets plus his own when it is another, ascending (the lightest shape on the left).
    public static func margins(user: Double) -> [Double] {
        var m = marginPresets
        if !m.contains(where: { abs($0 - user) < 1e-6 }) { m.append(user) }
        return m.sorted()
    }

    /// Where `stop` lands on `v`.
    public static func landing(_ stop: TOSampleStop, _ v: TOSampleVersion) -> TOSampleLanding {
        switch stop {
        case .margin(let m): return landing(margin: m, v)
        case .weight(let w): return landing(weight: w, v)
        }
    }

    /// The lightest shape whose check is at least `m`.
    static func landing(margin m: Double, _ v: TOSampleVersion) -> TOSampleLanding {
        let passed = v.ended || (v.steps.last.flatMap(\.holds).map { $0 < m - eps } ?? false)
        guard passed else { return .onItsWay }
        var holding = v.steps.filter { !$0.breaks && ($0.holds ?? -1) >= m - eps }
        if let s = v.startShape, let h = s.holds, h >= m - eps { holding.append(s) }
        if let best = holding.min(by: lighterThenStronger) { return .shape(best) }
        // none holds it: the start says how much the sample holds (its check comes at the version's end)
        guard let s = v.startShape, s.holds != nil else { return .onItsWay }
        return .tooHigh(start: s, margin: m)
    }

    /// The shape nearest `w` grams.
    static func landing(weight w: Double, _ v: TOSampleVersion) -> TOSampleLanding {
        let passed = v.ended || v.steps.contains { $0.grams <= w + eps }
        guard passed else { return .onItsWay }
        var shapes = v.steps.filter { !$0.breaks }
        if let s = v.startShape { shapes.append(s) }
        let best = shapes.min { a, b in
            let da = abs(a.grams - w), db = abs(b.grams - w)
            return abs(da - db) > eps ? da < db : a.grams < b.grams
        }
        return best.map { .shape($0) } ?? .onItsWay
    }

    /// Lighter first; the same grams: the stronger, then the later step.
    private static func lighterThenStronger(_ a: TOSampleShape, _ b: TOSampleShape) -> Bool {
        if abs(a.grams - b.grams) > eps { return a.grams < b.grams }
        let ha = a.holds ?? -1, hb = b.holds ?? -1
        if abs(ha - hb) > eps { return ha > hb }
        return order(a) > order(b)
    }

    private static func order(_ s: TOSampleShape) -> Int { s.step ?? -1 }

    // MARK: a version from what the engine wrote

    /// A version from one start's frames and record (`read` nil: nothing on disk yet).
    public static func version(number: Int, seed: Int, run: String, read: TOSampleTrackRead?) -> TOSampleVersion {
        var v = TOSampleVersion(number: number, seed: seed, start: CarveRunStart(run: run, seed: seed))
        guard let r = read, let first = r.frames.first else { return v }
        v.frameCount = r.frames.count
        v.latestStep = r.frames.last?.step
        v.latestRound = r.frames.last?.round
        v.ended = r.ended
        // step ends the full check numbered (a step cut back and made again keeps its last end)
        var byStep: [Int: TOSampleShape] = [:], order: [Int] = []
        for f in r.frames where f.isStepEnd && f.marginChecked && f.gramsChecked {
            guard let g = f.grams, let m = f.margin else { continue }
            if byStep[f.step] == nil { order.append(f.step) }
            byStep[f.step] = TOSampleShape(place: .step(f.step), frameIndex: f.index, grams: g, holds: m,
                                           fails: f.flags.contains(.fails), breaks: f.flags.contains(.breaks))
        }
        v.steps = order.compactMap { byStep[$0] }
        // the start: its record's numbers; until then its grams from the first "about" frame (the engine scales those
        // grams from the start's printed grams by the frame's share)
        let liveGrams = r.frames.first { !$0.gramsChecked && $0.share > 0 && $0.grams != nil }
            .map { $0.grams! / $0.share }
        if let g = r.startGrams ?? liveGrams {
            v.startShape = TOSampleShape(place: .start, frameIndex: first.index, grams: g, holds: r.startHolds,
                                         fails: (r.startHolds ?? .infinity) < SafetyMargin.minimum - eps)
        }
        return v
    }
}
