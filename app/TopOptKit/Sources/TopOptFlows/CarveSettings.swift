// CarveSettings — ★ Stage 7, step 16 (his 12-07 picks; stage-7-app-plan.md "The settings" and section E): the Setup page's
// new rows, saved with the project.
//
//   * Process: Topology Optimization (moves plastic; one result) │ Generative Design (remove only; several starts). His
//     names, in full, everywhere in the app ("TO" and "GD" are for our documents only).
//   * Starts to try (Generative Design only): 1 to 5, 3 by default, run one after another; start 1 is always the main blob.
//   * Member size: Bold (8 mm, what every test so far ran) │ Fine (4 mm).
//   * Round tube members: Off │ On.
//   * Full strength check: Step ends │ Every frame.
//   * Exact shape (Topology Optimization only): Picked step only │ Final carve alongside.
//   * ★ Step 16 follow-ups (his 12-08 and 12-09 rulings): Soft floor (Topology Optimization only; Off │ On) in the main
//     list, and the Finish section: Round tube members (moved into it) and Rounded edges (Floor only │ Every wall │ Off).
//
// Step 18 sends them (CarveJob.swift): carve.process, carve.starts and carve.start_seeds, plsm.push_smooth_mm,
// carve.check_frames, carve.exact and carve.soft_floor go in the carve_path job; finish.tubes and finish.round_box wait for
// the pick's carve_finish (step 21).
//
// ★ A PROJECT NEVER VANISHES: every field decodes when it is missing or holds a value this build does not know (synthesized
// Codable would throw on a missing key, and a project that fails to decode drops off the list).

import Foundation

/// The two processes (his 12-07 names).
public enum DesignProcess: String, Codable, CaseIterable, Equatable, Hashable, Sendable {
    case topologyOptimization = "topology_optimization"
    case generativeDesign = "generative_design"

    /// His full names, the only words the app uses for them.
    public var title: String {
        switch self {
        case .topologyOptimization: return "Topology Optimization"
        case .generativeDesign: return "Generative Design"
        }
    }
}

/// Member size (his fork 4 pick b): the length each push of the shape is smoothed over.
public enum MemberSize: String, Codable, CaseIterable, Equatable, Hashable, Sendable {
    case bold, fine

    public var title: String {
        switch self {
        case .bold: return "Bold"
        case .fine: return "Fine"
        }
    }

    /// `plsm.push_smooth_mm` (step 9 sends it).
    public var mm: Double {
        switch self {
        case .bold: return 8
        case .fine: return 4
        }
    }
}

/// Full strength check (was fork 8): when the app's complete strength analysis runs on a frame.
public enum StrengthCheckFrames: String, Codable, CaseIterable, Equatable, Hashable, Sendable {
    case stepEnds = "step_ends"
    case everyFrame = "every_frame"

    public var title: String {
        switch self {
        case .stepEnds: return "Step ends"
        case .everyFrame: return "Every frame"
        }
    }
}

/// Exact shape (was fork 11; Topology Optimization only): how the careful shape comes.
public enum ExactShape: String, Codable, CaseIterable, Equatable, Hashable, Sendable {
    /// `carve.exact: "pick"`.
    case pickedStepOnly = "pick"
    /// `carve.exact: "alongside"`.
    case wholePathAlongside = "alongside"

    /// ★ His 12-12 (12i): Runs on this iPad offers Picked step only (the iPad never runs a final carve alongside); a Mac
    /// offers both.
    public static func offered(onThisIPad: Bool) -> [ExactShape] { onThisIPad ? [.pickedStepOnly] : allCases }
    /// What a run does with the saved choice: on this iPad a saved "alongside" runs as Picked step only (its job says "pick").
    public func runs(onThisIPad: Bool) -> ExactShape { onThisIPad ? .pickedStepOnly : self }

    public var title: String {
        switch self {
        case .pickedStepOnly: return "Picked step only"
        case .wholePathAlongside: return "Final carve alongside"
        }
    }
}

/// Rounded edges (the Finish section, his 12-08 ruling): where the finished shape is rounded against the design box.
public enum RoundedEdges: String, Codable, CaseIterable, Equatable, Hashable, Sendable {
    /// `finish.round_box: "floor"` (the default): the box face on the plate side.
    case floorOnly = "floor"
    /// `finish.round_box: "walls"`: every face of the box.
    case everyWall = "walls"
    /// `finish.round_box: "off"`.
    case off = "off"

    public var title: String {
        switch self {
        case .floorOnly: return "Floor only"
        case .everyWall: return "Every wall"
        case .off: return "Off"
        }
    }
}

/// The Setup page's stage 7 rows, as the project keeps them. Every default is his pick (plan section E).
public struct CarveSettings: Codable, Equatable, Hashable, Sendable {
    /// "Starts to try": 1 to 5 (his fork 1 pick b).
    public static let startsRange: ClosedRange<Int> = 1 ... 5
    public static let defaultStarts = 3

    public var process: DesignProcess = .topologyOptimization
    /// Starts to try (Generative Design only). Always inside `startsRange`.
    public var starts: Int = CarveSettings.defaultStarts {
        didSet { if !Self.startsRange.contains(starts) { starts = Self.clampStarts(starts) } }
    }
    public var memberSize: MemberSize = .bold
    /// Round tube members: Off by default (his fork 10 pick a).
    public var roundTubes = false
    public var fullCheck: StrengthCheckFrames = .stepEnds
    /// Exact shape (Topology Optimization only).
    public var exactShape: ExactShape = .pickedStepOnly
    /// ★ Soft floor (his 12-09 yes; Topology Optimization only): Off by default. `carve.soft_floor`; inside the setup
    /// fingerprint (it changes the run).
    public var softFloor = false
    /// ★ Rounded edges (the Finish section): Floor only by default. `finish.round_box`; outside the fingerprint.
    public var roundedEdges: RoundedEdges = .floorOnly

    /// ★ Step 18: whether this build's engine runs the soft floor. The engine (stage 7 step 9's parser) still refuses
    /// `carve.soft_floor: true` as "not in this build" until step 10c lands: the row is shown, Off and disabled, and the
    /// job never says true. One switch, so the row comes alive with the engine step.
    nonisolated(unsafe) public static var softFloorInThisBuild = false

    public init(process: DesignProcess = .topologyOptimization, starts: Int = CarveSettings.defaultStarts,
                memberSize: MemberSize = .bold, roundTubes: Bool = false, fullCheck: StrengthCheckFrames = .stepEnds,
                exactShape: ExactShape = .pickedStepOnly, softFloor: Bool = false,
                roundedEdges: RoundedEdges = .floorOnly) {
        self.process = process
        self.starts = Self.clampStarts(starts)
        self.memberSize = memberSize
        self.roundTubes = roundTubes
        self.fullCheck = fullCheck
        self.exactShape = exactShape
        self.softFloor = softFloor
        self.roundedEdges = roundedEdges
    }

    static func clampStarts(_ n: Int) -> Int { Swift.min(startsRange.upperBound, Swift.max(startsRange.lowerBound, n)) }

    /// The soft floor the run uses: Topology Optimization only, and only when this build's engine runs it.
    public var softFloorRuns: Bool { softFloor && process == .topologyOptimization && Self.softFloorInThisBuild }

    /// The Quality row's time line (his 12-09: the time estimate doubles with Soft floor on). nil: Fast, as measured.
    public func timeEstimate(_ q: RunQuality) -> String? {
        guard softFloorRuns else { return q.timeEstimate }
        switch q {
        case .fast: return "About 2\u{00D7} longer (estimate)"
        case .balanced, .fine: return "About 8\u{2013}20\u{00D7} longer (estimate)"
        }
    }

    enum CodingKeys: String, CodingKey {
        case process, starts, memberSize, roundTubes, fullCheck, exactShape, softFloor, roundedEdges
    }

    /// Every key may be missing, or hold a value this build does not know: each falls back to its default, alone.
    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        func read<T: Decodable>(_ t: T.Type, _ k: CodingKeys) -> T? { (try? c.decodeIfPresent(t, forKey: k)) ?? nil }
        self.init(process: read(DesignProcess.self, .process) ?? .topologyOptimization,
                  starts: read(Int.self, .starts) ?? Self.defaultStarts,
                  memberSize: read(MemberSize.self, .memberSize) ?? .bold,
                  roundTubes: read(Bool.self, .roundTubes) ?? false,
                  fullCheck: read(StrengthCheckFrames.self, .fullCheck) ?? .stepEnds,
                  exactShape: read(ExactShape.self, .exactShape) ?? .pickedStepOnly,
                  softFloor: read(Bool.self, .softFloor) ?? false,
                  roundedEdges: read(RoundedEdges.self, .roundedEdges) ?? .floorOnly)
    }
}

/// ★ Stage 7 step 16 (his fork 2 pick b, plan section C): how an OLD version was made — release 28's Plastic row
/// (`minimizePlastic`: Minimize or Strengthen) and its Generative switch — as its file holds them. Never shown on the Setup
/// page and never sent: the project opens as Topology Optimization. Kept only on the version that RAN with them, so that
/// version keeps the label it was made with in the Library; a new run, a draft, a new version or a copy never has it.
public struct MadeWithBeforeStage7: Equatable, Sendable {
    /// The file's `minimizePlastic` (false: a Strengthen run).
    public var minimizePlastic: Bool?
    /// The file's `generative` (true only).
    public var generative: Bool?

    /// What a restored file says, or nil when it says nothing (or never ran).
    static func read(_ s: ProjectSnapshot) -> MadeWithBeforeStage7? {
        guard s.optimized == true, s.minimizePlastic != nil || s.generative != nil else { return nil }
        return MadeWithBeforeStage7(minimizePlastic: s.minimizePlastic, generative: s.generative == true ? true : nil)
    }
}

extension ProjectSnapshot {
    /// ★ Stage 7 step 16: a folder that has not run (a draft, a new version, a copy) carries no old Plastic or Generative: it
    /// runs, and is labelled, as its Process.
    mutating func forgetMadeWithBeforeStage7() {
        minimizePlastic = nil
        generative = nil
        carveSetup = nil   // ★ stage 7 step 18: nor its carve setup — its timeline starts clear
    }
}

/// The words a version's process shows in the Library (Details, Compare, What changed). ★ Old versions keep the label they
/// were made with (plan step 17): a file that holds release 28's Plastic choice says "Minimize plastic" or "Strengthen";
/// every other file says its process in full.
public enum VersionProcessWords {
    public static let minimizePlastic = "Minimize plastic"
    public static let strengthen = "Strengthen"

    public static func words(_ s: ProjectSnapshot) -> String {
        if let m = s.minimizePlastic { return m ? minimizePlastic : strengthen }
        return (s.carve ?? CarveSettings()).process.title
    }

    /// What a run reads, for "what changed": an old Minimize version and a new Topology Optimization one compare the same
    /// (nothing he changed); Strengthen and Generative Design each differ.
    static func key(_ s: ProjectSnapshot) -> String {
        s.minimizePlastic == false ? "strengthen" : (s.carve ?? CarveSettings()).process.rawValue
    }
}

/// ★ Stage 7 step 16 (his fork 6 pick b): Balanced and Fine show their time as an estimate until step 0 measures it (plan
/// section D: about 4 to 10 times the Fast times).
public extension RunQuality {
    /// The menu's and the row's estimate; nil for Fast (the measured one).
    var timeEstimate: String? {
        switch self {
        case .fast: return nil
        case .balanced, .fine: return "About 4\u{2013}10\u{00D7} longer (estimate)"
        }
    }
}
