// TOSampleModel.swift — ★ release 30, THE LIVE TO SETUP SAMPLE, the screen side (Builder B; plan 2, his yes 12-12, "It has
// to be in Release 30" 12-13). What the page draws and how the sample moves; no engine work happens here.
//
// His rulings it follows (agent-scratch/organic1/r30/sample-plan/BUILD_BRIEF.md and plan2.md):
//   • the sample is a real 3D model that carves LIVE with his settings after Refresh; the opening pour ADDS plastic onto the
//     bare bracket, then it carves away, gliding smoothly between the engine's REAL frames (his 12-10);
//   • stop buttons, sample only: Stop at margin 150 · 175 · 200 % (+ his own margin), Stop at weight (grams · %), lightest
//     on the LEFT; one selected at a time across both rows; a press plays the carve to its stop in about 2.5 s, forward or
//     back, the numbers following (where each lands is A's: his 8.3); a stop whose shape hasn't come yet reads "On its
//     way" and the sample goes there as soon as it arrives;
//   • a margin no shape holds: the start shape with its real numbers and the approved pop-up.
//
// THE SEAM WITH BUILDER A (TOSurface, claude/r30-sample-run; agent-scratch/tosurface/sample/SEAM.md): A runs the sample,
// writes its frames (step 20's frames.bin, one per version) and says where each stop lands; this side reads the frames from
// disk and plays them. `TOSampleScreen` is everything the page needs from A's run model, as plain values.
import Foundation
import SwiftUI
import TopOptKit

// MARK: - the words (plan 1 and plan 2's approved lists; every word here went to him first)

public enum TOSampleWords {
    public static let title = "Sample bracket"
    public static let why = "Why it's set this way"
    public static let whyTitle = "How this sample is set up"
    public static let carving = "Carving your sample"
    public static let rounding = "Rounding the edges"
    public static let stopAtMargin = "Stop at margin"
    public static let stopAtWeight = "Stop at weight"
    public static let onItsWay = "On its way"
    public static let refresh = "Refresh"
    public static let refreshSpoken = "Refresh sample"
    public static let showMarks = "Show marks"
    public static let hideMarks = "Hide marks"
    public static let fullScreen = "Full screen"
    public static let exitFullScreen = "Exit full screen"
    /// Generative Design's panels. ★ His 12-13 ruling (27): a version's panel says its letter, as Results does (a, b, c).
    public static func version(_ n: Int) -> String { ResultMark.letter(n - 1) }

    /// "Holds 2.92×" (the carve Results page's format, two decimals as plan 2 draws it). ★ Rounded DOWN (review 19): a shape
    /// that fails never reads as passing ("Holds 1.50× · needs 1.5×" for 1.497 was rounded up past the line).
    public static func holds(_ x: Double) -> String { String(format: "Holds %.2f\u{00D7}", (x * 100 + 1e-7).rounded(.down) / 100) }
    /// ★ His 12-13 ruling (30): beside "Holds 1.41× · needs 1.5×" while the sample shows a step that fails his margin (the
    /// live carve's step past his stop, before it glides back), its model greyed.
    public static let failsMargin = "Fails your margin"
    /// "needs 1.5×", "needs 1.75×", "needs 2×".
    public static func needs(_ m: Double) -> String { "needs " + times(m) }
    /// "26.7 g printed".
    public static func printed(_ g: Double) -> String { String(format: "%.1f g printed", g) }
    /// "150 %".
    public static func percent(_ m: Double) -> String { String(format: "%.0f %%", (m * 100).rounded()) }
    /// "20 g · 48 %" (the share of the start weight; "20 g" until the start's grams are in).
    public static func weight(grams: Double, share: Double?) -> String {
        guard let share else { return String(format: "%.0f g", grams.rounded()) }
        return String(format: "%.0f g \u{00B7} %.0f %%", grams.rounded(), (share * 100).rounded())
    }
    /// A margin as times the load, at most two decimals ("1.5×", "2×", "3.26×"), rounded DOWN as Holds is: the pop-up's
    /// "holds 3.26×" is the readout's "Holds 3.26×" (12-13 picture to_13_too_high: rounded to nearest, it said 3.27×
    /// under a readout of 3.26×).
    static func times(_ m: Double) -> String {
        var s = String(format: "%.2f", (m * 100 + 1e-7).rounded(.down) / 100)
        while s.hasSuffix("0") { s.removeLast() }
        if s.hasSuffix(".") { s.removeLast() }
        return s + "\u{00D7}"
    }

    /// His approved words (12-12, entry 16): a margin no shape of the sample can hold. Both numbers as times the load, as the
    /// approved wording writes them ("Your 10× safety margin", entries 15/16, and TrueLoadsWords.asDrawnText).
    public static let tooHighTitle = TrueLoadsWords.asDrawnTitle   // "Your part needs strengthening"
    public static func tooHighText(holds: Double, margin: Double) -> String {
        "The sample holds \(times(holds)) its load. Your \(times(margin)) safety margin is too high for it as it is. Lower the margin."
    }
}

// MARK: - the state the page draws (from Builder A's run model, through one adapter)
//
// Builder A owns the run and WHERE EACH STOP LANDS (TOSampleRun, TOSampleStops: SEAM.md). The page draws plain values,
// TOSampleScreen, which the link (TOSampleLink) fills from A's run model: the buttons are A's TOSampleStop, and A's
// TOSampleLanding becomes the frame the sample plays to (TOSampleGoal).

/// Where a button lands on one version: A's `TOSampleLanding`, as the page plays it.
public enum TOSampleGoal: Equatable, Sendable {
    /// Play to this frame (its index in frames.bin); its checked numbers. `finished`: its rounded shape's file once the
    /// finish has made it (only when he set Rounded edges or round tubes), shown when the sample stops there.
    case shape(frame: Int, grams: Double, holds: Double?, finished: URL? = nil)
    /// Its shape hasn't come yet ("On its way"): the sample goes there as soon as it arrives.
    case onItsWay
    /// A margin no shape holds, not even the start: the start's frame with its real numbers, and the approved pop-up.
    case tooHigh(frame: Int, grams: Double, holds: Double, margin: Double)

    /// The frame to play to, when known.
    public var frame: Int? {
        switch self {
        case .shape(let f, _, _, _), .tooHigh(let f, _, _, _): return f
        case .onItsWay: return nil
        }
    }
}

/// One version as the page plays it: Topology Optimization has one, Generative Design one per start ("Starts to try").
public struct TOSampleReel: Equatable, Sendable {
    /// The version's frames.bin (A's `store.framesURL(version.start)`).
    public let framesURL: URL
    /// The run's drawn_parts.stl (his drawn parts, shown with every frame "as shown"); nil until it is written.
    public let drawnPartsURL: URL?
    /// The version's path has ended (its record is in).
    public var ended: Bool
    /// The frames A has read so far (A's `frameCount`): the page reads the frames again only when there are more.
    public var frameCount: Int
    /// The start's own numbers (A's `startShape`): the first shape the carve checks; holds nil until its check comes.
    public var startGrams: Double?
    public var startHolds: Double?

    public init(framesURL: URL, drawnPartsURL: URL?, ended: Bool = false, frameCount: Int = 0, startGrams: Double? = nil,
                startHolds: Double? = nil) {
        self.framesURL = framesURL; self.drawnPartsURL = drawnPartsURL; self.ended = ended; self.frameCount = frameCount
        self.startGrams = startGrams; self.startHolds = startHolds
    }

    /// The same carve (a Refresh makes another).
    public func sameCarve(_ o: TOSampleReel) -> Bool { framesURL == o.framesURL }
}

/// A weight button: its grams and its share of the start weight (A's `percentOfStart`; nil until the start's grams are in).
public struct TOSampleWeightButton: Equatable, Sendable {
    public let grams: Double
    public let share: Double?
    public init(grams: Double, share: Double?) { self.grams = grams; self.share = share }
}

/// Everything the page needs from the run, as plain values.
public struct TOSampleScreen: Equatable, Sendable {
    /// One per version; empty when there is no carve to show (`bare`).
    public var reels: [TOSampleReel] = []
    /// A run is carving now ("Carving your sample").
    public var carving = false
    /// Per button and version: its shape is waiting for or under its finish (only when he set Rounded edges or tubes).
    /// "Rounding the edges" shows for the SELECTED stop's shape only, never for the background finishes (review 9).
    public var finishing: [TOSampleStop: [Bool]] = [:]
    /// His settings changed since the last Refresh: Refresh turns blue.
    public var outOfDate = false
    /// His own Safety margin (the pass mark): "needs 1.5×", and his own button's white dot.
    public var userMargin: Double = 1.5
    /// Stop at margin, lightest on the left: 150 · 175 · 200 % (+ his own, in order) — A's `marginStops`.
    public var marginStops: [Double] = [1.5, 1.75, 2.0]
    /// Stop at weight, lightest on the left — A's `sortedWeightStops`, each with its share.
    public var weightStops: [TOSampleWeightButton] = []
    /// The steps the carve plans (A's `plannedSteps`): the thin bar's length until his stop is known.
    public var plannedSteps = 17
    /// Where every button lands, one per version (A's `landing(_:version:)`).
    public var goals: [TOSampleStop: [TOSampleGoal]] = [:]
    public init() {}

    public var buttons: [TOSampleStop] { marginStops.map { .margin($0) } + weightStops.map { .weight($0.grams) } }

    /// ★ The bare state (review 1 and 3): no carve to show — before the first Refresh, or after one that failed with no
    /// earlier carve kept. The bracket alone, nothing moves, and no button is "On its way" (nothing is coming).
    public var bare: Bool { reels.isEmpty }

    /// Whether stop `b`'s shape is being finished on any version ("Rounding the edges").
    public func rounding(_ b: TOSampleStop?) -> Bool {
        guard let b else { return false }
        return finishing[b]?.contains(true) ?? false
    }

    public func goal(_ b: TOSampleStop, version i: Int) -> TOSampleGoal {
        goals[b].flatMap { $0.indices.contains(i) ? $0[i] : nil } ?? .onItsWay
    }

    /// A button is ready when every version knows where it lands.
    public func ready(_ b: TOSampleStop) -> Bool {
        !reels.isEmpty && reels.indices.allSatisfy { goal(b, version: $0) != .onItsWay }
    }
}

/// His settings the sample carves with (Builder A's `TOSampleAsk`: the carve settings, Calm surface, his Safety margin).
public struct TOSampleSettings: Equatable, Sendable {
    public var carve: CarveSettings
    public var calm: CalmSurface
    public var margin: Double
    public init(carve: CarveSettings, calm: CalmSurface, margin: Double) {
        self.carve = carve; self.calm = calm; self.margin = margin
    }
}

// MARK: - one version's frames, as the sample reads them

/// A version's frames (the engine's listing) and the numbers the sample reads off them along the carve. Pure, so the tests
/// hold it without an engine.
public struct TOSampleTrack: Equatable, Sendable {
    public let frames: [CarveFrameSummary]
    /// The start's own numbers (the first shape the carve checks), shown at the first frame.
    public let startGrams: Double?
    public let startHolds: Double?

    public init(frames: [CarveFrameSummary], startGrams: Double? = nil, startHolds: Double? = nil) {
        self.frames = frames; self.startGrams = startGrams; self.startHolds = startHolds
    }

    /// The step ends whose check is in (grams and margin both from the full check, as A's stops read them), in carve order.
    public var checkedEnds: [CarveFrameSummary] {
        frames.filter { Self.checked($0) }
    }
    static func checked(_ f: CarveFrameSummary) -> Bool {
        f.flags.contains(.stepEnd) && f.flags.contains(.gramsChecked) && f.flags.contains(.marginChecked)
            && f.margin != nil && f.grams != nil
    }

    // MARK: the numbers along the carve

    /// The grams at a place along the carve (`position`: a frame's place in `frames`, fractional between two). Step ends
    /// carry the check's grams and the first frame the start's; between them the grams follow the weight share, so they
    /// count down smoothly and land on each checked shape's own number. Nil before anything is checked.
    public func grams(at position: Double) -> Double? {
        guard !frames.isEmpty else { return nil }
        let p = min(max(position, 0), Double(frames.count - 1))
        let i = Int(p.rounded(.down)), t = p - Double(i)
        guard let a = grams(frame: i) else { return nil }
        guard t > 1e-9, i + 1 < frames.count, let b = grams(frame: i + 1) else { return a }
        return a + (b - a) * t
    }

    /// The checked anchors: the start at the first frame (when its grams are in), then every checked step end.
    private var anchors: [(index: Int, share: Double, grams: Double)] {
        var a: [(index: Int, share: Double, grams: Double)] = []
        if let g = startGrams, let f = frames.first, !Self.checked(f) {
            a.append((f.index, f.share, g))
        }
        a += checkedEnds.map { ($0.index, $0.share, $0.grams!) }
        return a
    }

    /// One frame's grams: its own check at a step end, the start's at the first frame; otherwise in proportion to the weight
    /// share between the checked shapes around it (from the nearest one when it has only one).
    func grams(frame k: Int) -> Double? {
        let f = frames[k]
        let a = anchors
        if let own = a.first(where: { $0.index == f.index }) { return own.grams }
        let before = a.last { $0.index <= f.index }, after = a.first { $0.index >= f.index }
        switch (before, after) {
        case let (b?, n?) where n.share != b.share:
            let t = (f.share - b.share) / (n.share - b.share)
            return b.grams + (n.grams - b.grams) * min(max(t, 0), 1)
        case let (b?, _):
            return b.share > 0 ? b.grams * f.share / b.share : b.grams
        case let (nil, n?):
            return n.share > 0 ? n.grams * f.share / n.share : n.grams
        default:
            return nil
        }
    }

    /// The strength shown at a place along the carve: the check of the latest step end reached ("Strength updates at each
    /// step's end"); before the first, the start's own check once it is in. Nil before anything is checked.
    public func holds(at position: Double) -> Double? {
        guard !frames.isEmpty, position >= 0 else { return nil }
        let i = min(Int((position + 1e-6).rounded(.down)), frames.count - 1)
        return frames[...i].last { Self.checked($0) }?.margin ?? startHolds
    }

    /// Where a frame (its index in frames.bin) sits in `frames`.
    public func position(ofFrame index: Int) -> Double? {
        frames.firstIndex { $0.index == index }.map(Double.init)
    }

    /// The real time between frame k and the next (s), held to 0.12…4 s, so the live carve plays at the engine's own pace
    /// (a frame every half second at one frame a round, every few seconds at the default five) and never stalls.
    func interval(after k: Int) -> Double {
        guard k >= 0, k + 1 < frames.count else { return 0.5 }
        return min(max(frames[k + 1].seconds - frames[k].seconds, 0.12), 4.0)
    }
}

// MARK: - the motion (pure: the tests drive it with their own clock)

/// One version's place along its carve, and how it moves: the opening pour, the live carve one shape behind the engine,
/// and the stop buttons' glides (about 2.5 s, forward or back).
public struct TOSampleMotion: Equatable, Sendable {
    /// The place along the frames: -1 the bare bracket, -1…0 the pour (plastic added onto it), 0 the first frame, k.t between
    /// frame k and k + 1.
    public private(set) var position: Double = -1
    /// The pour started (nil: not yet, or done).
    private var pourStart: Double?
    /// A glide under way: from, to, start, length.
    private var glide: Glide?
    /// A stop pressed whose shape hasn't come yet: the sample goes there as soon as it arrives.
    private var pending = false
    /// The goal a glide or the live carve stopped at last.
    private var settledGoal: Double?
    /// A kept carve: shown at its stop at once, no pour and no glide (plan 1 section 2).
    private var atOnce = false

    struct Glide: Equatable, Sendable {
        let from: Double, to: Double, start: Double, length: Double
    }

    /// His 12-10: "about 2-3 s per press"; plan 2: "about 2.5 s, however far it is".
    public static let glideSeconds = 2.5
    /// Plan 1: "plastic pours onto it from the plates outward for about 3 s".
    public static let pourSeconds = 3.0

    public init() {}

    /// Back to the bare bracket (a Refresh): the pour starts when the first frame is in.
    public mutating func restart() {
        position = -1; pourStart = nil; glide = nil; pending = false; settledGoal = nil; atOnce = false
    }

    /// ★ A kept carve (review 4; plan 1 section 2: "The sample keeps its last carve, so when you come back it shows at
    /// once"): when its frames are in, it stands at its stop (or its last frame) at once, with no pour and no glide.
    public mutating func showAtOnce() {
        restart()
        atOnce = true
    }

    /// A stop button pressed: its shape is played to in about 2.5 s once it is known (now, or when it arrives).
    public mutating func press() {
        pending = true
        settledGoal = nil
    }

    /// Whether the sample is on its way somewhere (a pour, a glide, or a press waiting for its shape): it is not yet settled
    /// on a stop. The clock follows `tick`'s answer, not this: a press whose shape never comes keeps nothing running.
    public var moving: Bool { pourStart != nil || glide != nil || pending }

    public var pouring: Bool { position < 0 }

    /// One tick of the clock (`now`, seconds; `dt` since the last). `track`: the frames so far; `goal`: the frame place the
    /// selected stop lands on (nil: not known yet: the live carve goes on toward the newest frame). Returns whether there is
    /// more to do on the next tick (★ review 1: a press whose shape has not come, with nothing else moving, is NOT more to
    /// do — it waits without a clock; frames or a landing that come later start the clock again, TOSamplePlayer.update).
    @discardableResult
    public mutating func tick(now: Double, dt: Double, track: TOSampleTrack, goal: Double?, instant: Bool = false) -> Bool {
        let newest = Double(track.frames.count - 1)
        guard newest >= 0 else { position = -1; return false }   // nothing yet: the bare bracket
        if atOnce {
            // a kept carve: at its stop (or its last frame) at once
            atOnce = false; pourStart = nil; glide = nil; pending = false
            position = goal.map { min($0, newest) } ?? newest
            settledGoal = goal == nil ? nil : position
            return false
        }
        // the opening pour: plastic is added onto the bracket, filling the first real frame
        if position < 0 {
            if instant { position = 0; pourStart = nil }
            else {
                if pourStart == nil { pourStart = now }
                let p = (now - pourStart!) / Self.pourSeconds
                if p < 1 { position = -1 + p; return true }
                position = 0; pourStart = nil
            }
        }
        // a glide under way plays to its end (a new press replaces it)
        if let g = glide, !(pending && goal != nil && abs(goal! - g.to) > 1e-9) {
            let t = instant ? 1 : (now - g.start) / g.length
            if t < 1 { position = g.from + (g.to - g.from) * Self.ease(t); return true }
            position = g.to; glide = nil; settledGoal = g.to
        }
        if let goal {
            let goal = min(goal, newest)
            if instant { position = goal; glide = nil; pending = false; settledGoal = goal; return false }
            if pending || position > goal + 1e-9 {
                // a press, or the live carve went past his stop: glide there in about 2.5 s (back: the plastic grows back)
                pending = false
                if abs(goal - position) < 1e-9 { position = goal; glide = nil; settledGoal = goal; return false }
                glide = Glide(from: position, to: goal, start: now, length: Self.glideSeconds)
                return true
            }
            if position < goal - 1e-9 { advance(dt: dt, toward: goal, track: track); return true }
            settledGoal = goal
            return false
        }
        // no goal yet: the live carve, one shape behind the engine; it rests on the newest frame until another comes
        guard position < newest - 1e-9 else { return false }
        if instant { position = newest; return false }
        advance(dt: dt, toward: newest, track: track)
        return position < newest - 1e-9
    }

    /// The live pace: one frame per the engine's own time between frames, a little faster while more than two frames
    /// behind, so it plays about one shape behind the engine and never stops moving.
    private mutating func advance(dt: Double, toward goal: Double, track: TOSampleTrack) {
        let k = Int(max(0, position).rounded(.down))
        let behind = goal - position
        let catchUp = behind > 2 ? min(4, 1 + 0.5 * (behind - 2)) : 1
        position = min(goal, position + dt / track.interval(after: k) * catchUp)
    }

    /// Smooth in and out.
    static func ease(_ t: Double) -> Double {
        let x = min(max(t, 0), 1)
        return x * x * (3 - 2 * x)
    }
}
