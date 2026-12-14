// TopologyStage — the redesign's TOPOLOGY stage (batch B3, his picks 2026-10-24: T2, S3 amended, A1 corner pair, B1 list).
//
// A RE-LAYOUT of existing function, never new behaviour: the job a Topology run sends is pinned byte-identical to B2's
// (TopologyStageTests.testTheTopologyJobIsByteIdenticalToB2). What moved, and where it moved to:
//   * the stage buttons (Lattice ›, Surface) → the "● Topology ⌄ | Setup | Results | Smooth | ✂" capsule (StageCapsule) and its
//     ● menu (TopologyStageMenu): Topology ✓, the project's ONE lattice type (or "Lattice…"), "Edit faces…";
//   * Results NEVER opens by itself after a run: a dot on its segment and a message with "Open Results"
//     (TopologyResultsNotice); Smooth is its own page;
//   * the chip column and the bottom bar's iPad / Print Parameters / Lattice / Optimize → the corner pair (CornerPair): a Setup
//     chip whose panel holds today's chips as rows (TopologySetupRow), and an Optimize split button;
//   * the Selections card → SelectionsList, one line per group with an EYE (view-only) and a TRASH that asks in place and comes
//     back with one Undo (ProjectModel.trashGroup / undoTrash);
//   * the re-run alert → the re-run card's three choices (RerunCard, TopologyRerunChoice).
//
// Pure values here (no view), so each rule is asserted headlessly.

import Foundation
import TopOptKit

// MARK: - the pages (T2)

/// Topology's pages. ★ TO Settings page (his 11-30 ~03:10, the app-wide law `StageTabLaw`): the capsule reads
/// Optimize | Setup | Results | ✂. Optimize is today's Selections page (it was "Setup" until release 28: "Let's put
/// "Optimize" for now"); Setup is the new settings page (TOSettingsPage); Results is hidden until the project has results (B8).
/// ★ B4 (ledger note 15, Q2 "Automatic, no page"): the Smooth page is gone — core finishes every result (E1), and what
/// Results shows, exports and checks is that one finished shape.
public enum TopologyPage: String, Equatable, Sendable, CaseIterable {
    case optimize, setup, results

    /// The stage's own tab ({name} in the law).
    public static let stageTabTitle = "Optimize"

    public var title: String {
        switch self {
        case .optimize: return Self.stageTabTitle
        case .setup: return StageTabLaw.setup
        case .results: return StageTabLaw.results
        }
    }

    /// Which page is up: Results while it is open; else the settings page while it is open; else Optimize.
    public static func current(resultsOpen: Bool, hasResults: Bool, setupOpen: Bool = false) -> TopologyPage {
        resultsOpen && hasResults ? .results : setupOpen ? .setup : .optimize
    }

    /// Results needs a run's results; Optimize and Setup never grey.
    public static func enabled(_ p: TopologyPage, hasResults: Bool) -> Bool { p != .results || hasResults }

    /// ★ B8 (his answer 2026-10-24): Results is HIDDEN while the project has no results — not greyed. It appears when a run
    /// lands, or on reopening a project that has results.
    public static func shown(hasResults: Bool) -> [TopologyPage] { hasResults ? [.optimize, .setup, .results] : [.optimize, .setup] }

    /// The capsule's segments to hide (Results = tertiary, by the law). The greyed ✂ is not a page: it stays.
    public static func hiddenSegments(hasResults: Bool) -> Set<StageCapsule.Page> {
        hasResults ? [] : [.tertiary]
    }

    /// This page's place in the law ({name}, Setup, Results).
    public var slot: StageTabLaw.Slot {
        switch self {
        case .optimize: return .stage
        case .setup: return .setup
        case .results: return .results
        }
    }

    /// The capsule segment this page lights, by the law.
    public var capsulePage: StageCapsule.Page { StageTabLaw.page(slot) }

    /// The page a capsule segment opens, by the law.
    public static func of(_ segment: StageCapsule.Page) -> TopologyPage {
        switch StageTabLaw.slot(segment) {
        case .stage: return .optimize
        case .setup: return .setup
        case .results: return .results
        }
    }
}

/// ★ RESULTS NEVER OPENS BY ITSELF (T2, 2026-10-24). A run that lands puts a dot on the Results segment and a message with
/// "Open Results"; the page stays where he is. Opening Results clears both.
public struct TopologyResultsNotice: Equatable, Sendable {
    public private(set) var dot = false
    public private(set) var message: String?
    /// The accepted-variant count he has already been told about (or has seen on Results).
    private var told = 0

    public init() {}

    public static let openLabel = "Open"   // ★ B3 (design-system §4.16: "v7 is ready · Open")
    /// ★ B3: the version the landing run is ("v8"); nil off the Library (a flat project).
    public var version: String? = nil

    /// The run's accepted-variant count moved. More variants than he was told about, while Results is shut: the dot and the
    /// message. NEVER a page change — this type cannot open anything.
    /// ★ B8 (his answer 2026-10-24): the dot means "new results since you last looked" — only a run that LANDS sets it.
    /// A reopened project's results arrive after the page appears (persist-c restores them off the main thread), so the
    /// count moves with no run: `landedByRun: false` takes them as already seen (no dot, no message).
    public mutating func note(accepted: Int, streaming: Bool, resultsOpen: Bool, landedByRun: Bool = true) {
        if accepted < told { told = accepted }            // a new run retired the old variants
        guard landedByRun else { told = accepted; return }
        guard accepted > told else { return }
        told = accepted
        guard !resultsOpen else { return }
        dot = true
        message = Self.message(accepted: accepted, streaming: streaming, version: version)
    }

    /// The run finished (no longer streaming) with variants he has not opened: the message says so.
    public mutating func noteFinished(accepted: Int, resultsOpen: Bool) {
        guard accepted > 0, !resultsOpen, dot else { return }
        message = Self.message(accepted: accepted, streaming: false, version: version)
    }

    /// A project opened with results already on it: nothing new has landed, so no dot (the Results segment is simply live).
    public mutating func seed(accepted: Int) { told = accepted }

    /// Whether the outcome moved because a run is landing (streaming, or resolved with results of its own). Never a restore
    /// from disk (only while idle, `RunModel.restoreOutcome`), nor a failed or cancelled run putting the PREVIOUS run's
    /// variants back (`restorePreservedOutcome`): neither is new.
    public static func landedByRun(_ phase: RunPhase) -> Bool { phase == .running || phase == .succeeded }

    /// He opened Results.
    public mutating func opened() { dot = false; message = nil }

    /// He dismissed the message (the dot stays until Results is opened).
    public mutating func dismiss() { message = nil }

    /// ★ B3 (design-system §3 and §4.16, plain words): "v8 is ready"; while it streams, "v8: result a is in · more on the way".
    static func message(accepted: Int, streaming: Bool, version: String? = nil) -> String {
        guard streaming else { return TopologyRunCopy.landed(version) }
        let letters = (0..<max(1, accepted)).map { String(UnicodeScalar(UInt8(97 + min($0, 25)))) }
        let which = letters.count == 1 ? "result \(letters[0]) is in" : "results \(letters.first!)\u{2013}\(letters.last!) are in"
        return "\(version ?? "Your part"): \(which) \u{00B7} more on the way"
    }
}

// MARK: - the ● menu (S3 amended)

/// The ● Topology menu: the stages, never a second set of stage buttons. "Edit faces…" opens today's Surface stage (B5 builds
/// the real Edit faces screen); the greyed ✂ after Smooth opens the same thing.
public enum TopologyStageMenu {
    public enum Target: Equatable, Sendable { case none, lattice, editFaces }

    public struct Row: Equatable, Sendable {
        public let id: String
        public let title: String
        public let detail: String?
        public let enabled: Bool
        public let checked: Bool
        public let target: Target
    }

    public static let editFacesTitle = "Edit faces\u{2026}"
    public static let editFacesDetail = "cut \u{00B7} union \u{00B7} pattern"
    public static let scissorsLabel = "Edit faces"

    /// ★ B4's SEAM: the lattice row names the project's ONE lattice type, or "Lattice…" before one is chosen. B4 owns what
    /// choosing / changing the type does; this only names it.
    public static func latticeTitle(typeInUse: LatticeStageMode?) -> String {
        typeInUse?.title ?? "Lattice\u{2026}"
    }

    /// The rows, in order: Topology ✓ (here), the lattice row (gated as the old Lattice button was: gravity, an anchor, a
    /// load), Edit faces….
    public static func rows(typeInUse: LatticeStageMode?, latticeGate: LatticeEntryButtonGate) -> [Row] {
        [
            Row(id: "topology-menu-topology", title: "Topology", detail: "You are here", enabled: false, checked: true,
                target: .none),
            Row(id: "topology-menu-lattice", title: latticeTitle(typeInUse: typeInUse),
                detail: latticeGate.enabled ? nil : latticeGate.subtitle, enabled: latticeGate.enabled, checked: false,
                target: .lattice),
            Row(id: "topology-menu-edit-faces", title: editFacesTitle, detail: editFacesDetail, enabled: true, checked: false,
                target: .editFaces),
        ]
    }

    /// Where a target goes, as a stage. B5: Edit faces is a mode, not a stage (nil — the row opens the mode).
    public static func stage(for t: Target) -> WorkspaceStage? {
        switch t {
        case .none: return nil
        case .lattice: return .lattice
        case .editFaces: return nil
        }
    }
}

extension WorkspaceStage {
    /// Whether the stage draws its forward column of stage BUTTONS. Topology does not: its capsule's ● menu and ✂ carry
    /// `forward` instead (S3 amended — "no Surface button"). B4: nor does the lattice stage (its capsule's ● menu and ✂
    /// reach Topology and Edit faces). B5: the Surface stage that kept them is gone — no stage draws them.
    public var drawsForwardButtons: Bool { false }
}

// MARK: - the Setup chip's rows (A1)

/// The Setup chip's panel: today's chip column and bar controls, one row each, in his order (Quality, Plate, Gravity,
/// iPad | Mac, Units, Minimize plastic, Protect skin, Design box, Print parameters). CAD surfaces (an EXPORT setting, STEP only)
/// is a row too — it decides the run's output, so it is not a view icon.
/// ★ Stage 7 step 16 (his fork 2 pick b): the Plastic row (Minimize │ Strengthen) and the Generative row are gone; the Setup
/// page gains Process, Starts to try, Member size, Round tube members, Full strength check and Exact shape.
public enum TopologySetupRow: String, Equatable, Sendable, CaseIterable {
    case quality, plate, gravity, compute, units, process, starts, safetyMargin, calmSurface, memberSize, roundTubes, fullCheck,
         exactShape, softFloor, roundedEdges, protectSkin, cadFaces, designBox, printParameters, material

    public var title: String {
        switch self {
        case .quality: return "Quality"
        case .plate: return "Plate"
        case .gravity: return "Gravity"
        case .compute: return "Runs on"
        case .units: return "Units"
        case .process: return "Process"   // ★ stage 7 (his 12-07): Topology Optimization │ Generative Design
        case .starts: return "Starts to try"   // ★ stage 7: Generative Design only
        case .memberSize: return "Member size"   // ★ stage 7 (his fork 4 b)
        case .roundTubes: return "Round tube members"   // ★ stage 7 (his fork 10 a: Off)
        case .fullCheck: return "Full strength check"   // ★ stage 7 (was fork 8)
        case .exactShape: return "Final shape"   // ★ his 12-12 rename (was "Exact shape"); Topology Optimization only
        case .softFloor: return "Soft floor"   // ★ stage 7 (his 12-09 yes): Topology Optimization only
        case .roundedEdges: return "Rounded edges"   // ★ stage 7 (his 12-08): the Finish section
        case .safetyMargin: return "Safety margin"   // ★ TO Settings page (his 11-30): it left the Selections footer
        case .calmSurface: return "Calm surface"   // ★ release 27 item 2 (calm-surface.md): Off / Manual
        case .protectSkin: return "Protect skin"
        case .cadFaces: return "CAD surfaces"
        case .designBox: return "Design box"   // ★ his 12-13 ruling (was "Allow growth here"). B6: the list of up to 6 (★ B2, U4: never "primitives")
        case .printParameters: return "Print parameters"
        case .material: return "Material"   // ★ B3 (app-map §3.9): the Settings panel's last row
        }
    }

    /// The Settings panel's rows. The chip column's own rules carry over: Protect skin only once a face is protected (handoff
    /// 124), CAD surfaces only on a STEP part. ★ TO Settings page (his 11-30 ~03:10: "Topology Setup settings: Quality,
    /// Plastic (minimize or strengthen), Generative, Safety margin, Plate, Calm surface"): those rows moved OFF the panel to
    /// Topology's Setup page (`setupPage`), and Allow growth here moved to the Selections panel's DESIGN BOXES (his 11-30
    /// ~03:20). The panel keeps Gravity, Runs on, Units, Protect skin, Print parameters and Material; its button is untouched.
    /// Under the red control the panel is release 27's: Generative only with Strengthen, the Design box where it is drawn.
    /// ★ Release 28 (362, 11-30): the panel is SHARED — the Lattice stage's corner opens it too, and he named Topology only.
    /// `topologyStage` false (the Lattice stage's panel): release 27's rows, Quality, Plate and the rest kept.
    /// ★ Stage 7 step 16 (his fork 2 pick b): the Plastic and Generative rows are gone from every panel and page; the new
    /// stage 7 rows are the Setup page's only (`stage7Rows`), never a panel's.
    public static func visible(protectCount: Int, isStep: Bool, designBoxDrawn: Bool,
                               topologyStage: Bool = true) -> [TopologySetupRow] {
        allCases.filter {
            if topologyStage || controlPanelDropsEverywhere, leftThePanel.contains($0) { return false }
            if stage7Rows.contains($0) { return false }
            switch $0 {
            case .safetyMargin: return false   // never a panel row (release 27 kept it in the Selections footer)
            case .protectSkin: return protectCount > 0
            // ★ HIDDEN (his ruling 2026-10-26 23:44): Protect exports holes and flat faces exact now; the run always
            // sends project_cad_faces = true (AppModel), so there is nothing left to switch.
            case .cadFaces: return false
            case .designBox: return designBoxDrawn
            default: return true
            }
        }
    }

    /// ★ TO Settings page: Topology's Setup page's rows, in his order (11-30 ~03:10). "We are likely going to add more
    /// settings as we test": a row joins by its place here.
    /// ★ Stage 7 step 16: the plan's table, in its order (stage-7-app-plan.md "The settings"): Process, Starts to try,
    /// Quality, Safety margin, Plate, Calm surface, Member size, Round tube members, Full strength check, Exact shape.
    /// ★ Stage 7 step 16 follow-ups (his 12-08 and 12-09 rulings): Soft floor ends the main list; the Finish section, its own
    /// heading below the rows, holds Round tube members (moved into it) and Rounded edges (`finishRows`).
    public static let setupPage: [TopologySetupRow] = [.process, .starts, .quality, .safetyMargin, .plate, .calmSurface,
                                                       .memberSize, .fullCheck, .exactShape, .softFloor,
                                                       .roundTubes, .roundedEdges]

    /// ★ Stage 7 step 16: the rows stage 7 added (the Setup page's only).
    public static let stage7Rows: Set<TopologySetupRow> = [.process, .starts, .memberSize, .roundTubes, .fullCheck, .exactShape,
                                                           .softFloor, .roundedEdges]

    /// ★ The Finish section (his 12-08 ruling): how a picked result is finished, never the run — outside the setup
    /// fingerprint, so changing one never makes a new version.
    public static let finishRows: [TopologySetupRow] = [.roundTubes, .roundedEdges]

    /// The Finish section's heading (his 12-08 answer: "Yes, Finish").
    public static let finishHeading = "Finish"

    /// The rows the Settings panel no longer draws: the Setup page's, and Allow growth here (the Selections panel's DESIGN
    /// BOXES now). RED CONTROL (tests): `controlPanelKeepsPageRows`, the panel as release 27 drew it.
    static var leftThePanel: Set<TopologySetupRow> { controlPanelKeepsPageRows ? [] : Set(setupPage).union([.designBox]) }
    nonisolated(unsafe) static var controlPanelKeepsPageRows = false
    /// RED CONTROL (SharedSettingsPanelTests): the merged track's panel, the page rows dropped on every stage's panel.
    nonisolated(unsafe) static var controlPanelDropsEverywhere = false

    /// The Setup page's rows shown. ★ Stage 7 step 16 (the plan's "Shown for"): Starts to try only for Generative Design,
    /// Exact shape only for Topology Optimization; every other row always.
    /// ★ His 12-12 (14b, "agreed"): `onThisIPad` (Runs on says this iPad) hides the whole Final shape row (this iPad makes
    /// only the shape you pick, so it has no choice to offer).
    public static func page(process: DesignProcess, onThisIPad: Bool = false) -> [TopologySetupRow] {
        setupPage.filter {
            switch $0 {
            case .starts: return process == .generativeDesign
            case .exactShape: return process == .topologyOptimization && !onThisIPad
            case .softFloor: return process == .topologyOptimization
            default: return true
            }
        }
    }
}

/// ★ Release 27 item 2 (calm-surface.md on tosurface/calm-surface; his 11-29 rulings; TOSurface's answers 11-30 12:37Z):
/// the Calm surface row. Off writes no `plsm.calm` block, so the job is today's. Manual writes
/// `{"mode": "manual", "strength_pct": x}`, plus `"bump_mm"` only when he set one; empty, the engine uses the knot
/// spacing, two voxels, so it follows the grid. Auto comes the release after.
public struct CalmSurface: Codable, Equatable, Sendable {
    /// What Manual starts at. TOSurface 11-30: he judged 10 % far too little ("Skip to 100%"); if he picks 150 or 200 from
    /// the v4 stand pictures, this one number moves.
    public static let defaultStrengthPct = 100.0
    /// TOSurface 11-30: 0 to 200 (the job key widens to 200 with its item 2). At 200 % the lighter version on the v4 stand
    /// sits at margin 1.54 against the 1.5 floor.
    public static let strengthRange: ClosedRange<Double> = 0 ... 200
    /// The job key's own range: above 0, up to 50 mm.
    public static let bumpRange: ClosedRange<Double> = 0.1 ... 50
    /// Where a set bump size starts (about the knot spacing on the v4 stand: 3.41 mm at 96, 3.97 at 64).
    public static let bumpStartMM = 3.0

    public var manual = false
    public var strengthPct = CalmSurface.defaultStrengthPct
    /// nil: follows the grid (the knot spacing).
    public var bumpMM: Double? = nil

    public init(manual: Bool = false, strengthPct: Double = CalmSurface.defaultStrengthPct, bumpMM: Double? = nil) {
        self.manual = manual; self.strengthPct = strengthPct; self.bumpMM = bumpMM
    }

    /// The job's `plsm.calm` block; nil when Off (no key: the same job as before release 27).
    public var jobBlock: [String: Any]? {
        guard manual else { return nil }
        var b: [String: Any] = ["mode": "manual", "strength_pct": strengthPct]
        if let bumpMM { b["bump_mm"] = bumpMM }
        return b
    }

    /// The same for an on-device run, as core's job reader stores the block (job.cpp): the weight is strength_pct / 100,
    /// the bump size in mm (0 = the knot spacing); Off is 0 / 0.
    public var bridgeCalm: (weight: Double, lengthMM: Double) {
        guard manual else { return (0, 0) }
        return (strengthPct / 100, bumpMM ?? 0)
    }

    /// The (i): in words until a measured pool of parts gives the table (his 11-29 ruling).
    public static let info = "Smooths small bumps on the designed surface, at a little stiffness. Strength: how strongly "
        + "it prefers a calm surface (100 % to start; up to 200 %). High strengths can leave the lightest versions short "
        + "of your safety margin, so fewer versions pass. Bump size: the smallest bump it smooths. Empty, it follows the "
        + "grid: two cells of the run's grid, so it grows with the part and shrinks with a finer Quality."
}

// MARK: - the group line's eye and trash (B1)

public enum TopologySelectionsCopy {
    /// ★ THE EYE IS VIEW-ONLY (GroupViewState): hiding a group changes nothing about the run.
    public static let hiddenToast = "Hidden from view \u{2014} it still counts in the run."
    /// A group deleted on Topology goes from every stage (decided 2026-10-24: "Delete everywhere").
    public static func deleteAsk(_ name: String) -> String {
        let s = "Delete \(name) from every stage?"
        return s.count <= 44 ? s : "Delete this group from every stage?"
    }
    public static func deletedToast(_ name: String) -> String { "Deleted \(name)." }
    public static let undo = "Undo"
    /// The face chip's filled button: the tapped face joins the group with its role.
    public static func joinLabel(_ group: String, role: String) -> String { "Add to \(group) as \(role)" }
    public static let joinNote = "or pick a role below for a new group"
}

/// What a design-primitive trash took away, for its one-step Undo (B6).
public struct TrashedPrimitive: Equatable, Sendable {
    public let id: Int
    public let name: String
    let after: EditSnapshot
}

/// What a trash took away, for its one-step Undo: the edit slice after the delete (the Undo is live only while nothing else
/// has changed since) and the group's view state (hide / lock are not in the undo slice).
public struct TrashedGroup: Equatable, Sendable {
    public let id: UUID
    public let name: String
    public let wasHidden: Bool
    public let wasLocked: Bool
    let after: EditSnapshot
}

extension ProjectModel {
    /// ★ THE TRASH, AS ONE UNDO STEP (APP LIST 1). The history folds a burst of edits into one step on a 400 ms settle, so a
    /// delete made right after another edit merged with it, and the delete's Undo took the earlier edit back too (or a later
    /// one rode along). Sealed BEFORE the delete and AFTER it, the delete is its own step: one Undo restores exactly the group.
    /// The removal itself is today's `removeGroup` (selection, its kind, the force sync, its view state).
    @discardableResult
    public func trashGroup(_ id: UUID) -> TrashedGroup? {
        // ★ B6: from every stage — Topology's list and the Lattice stage's (a migrated lattice group shares its twin's id)
        let inLattice = usesLatticeList && lattice.latticeList?.groups.contains(where: { $0.id == id }) == true
        guard let g = selection.groups.first(where: { $0.id == id })
                ?? (inLattice ? lattice.latticeList?.groups.first(where: { $0.id == id }) : nil),
              groupView.canEdit(id) else { return nil }
        let hidden = groupView.isHidden(id), locked = groupView.isLocked(id)
        sealUndoStep()
        selection.remove(id)
        if inLattice { lattice.latticeList?.remove(id) }
        force.clearKind(id)
        syncForceGroups()
        groupView.forget(id)
        sealUndoStep()
        return TrashedGroup(id: id, name: g.name, wasHidden: hidden, wasLocked: locked, after: editSnapshot)
    }

    /// Whether the trash's Undo still means "put that group back": nothing has changed since the delete.
    public func canUndoTrash(_ t: TrashedGroup) -> Bool { editSnapshot == t.after }

    /// The trash's one-step Undo: the history's own undo, and the group's eye / lock as they were.
    public func undoTrash(_ t: TrashedGroup) {
        guard canUndoTrash(t) else { return }
        performUndo()
        guard selection.groups.contains(where: { $0.id == t.id }) else { return }
        if t.wasHidden != groupView.isHidden(t.id) { groupView.toggleHidden(t.id) }
        if t.wasLocked != groupView.isLocked(t.id) { groupView.toggleLocked(t.id) }
    }

    // MARK: ★ B6 — a design primitive's trash, as ONE undo step

    /// The trash on a design-primitive row: sealed before and after (APP LIST 1), so one Undo restores exactly that row,
    /// where it was.
    @discardableResult
    public func trashPrimitive(_ id: Int) -> TrashedPrimitive? {
        guard let row = designBox.primitives.first(where: { $0.id == id }) else { return nil }
        sealUndoStep()
        designBox.remove(id)
        sealUndoStep()
        return TrashedPrimitive(id: id, name: row.name, after: editSnapshot)
    }

    /// Whether the trash's Undo still means "put that row back": nothing has changed since.
    public func canUndoTrashPrimitive(_ t: TrashedPrimitive) -> Bool { editSnapshot == t.after }

    /// The trash's one-step Undo: the history's own undo.
    public func undoTrashPrimitive(_ t: TrashedPrimitive) {
        guard canUndoTrashPrimitive(t) else { return }
        performUndo()
    }

    /// ★ THE FACE CHIP'S "Add to <group>": the face(s) he just tapped (a fresh, still-pending group) join an existing group
    /// instead of starting a new one. Today's SelectionModel.addFaces (a face belongs to one group) and today's removal of the
    /// emptied pending group; nothing new reaches the job.
    /// ★ // Flexible (PR #362) H55d: several roles on one face (owner 2026-10-25): the faces JOIN the group and stay in any other; Load + Anchor on one face is refused (the line).
    @discardableResult   // Flexible (PR #362) H55d: several roles on one face (owner 2026-10-25) — the Load + Anchor line, or nil
    public func joinPending(_ pending: UUID, into target: UUID) -> String? {   // Flexible (PR #362) H55d: several roles on one face (owner 2026-10-25)
        guard pending != target, force.kind(for: pending).isPending, groupView.canEdit(target),
              let faces = selection.groups.first(where: { $0.id == pending })?.faces,
              selection.groups.contains(where: { $0.id == target }) else { return nil }   // Flexible (PR #362) H55d: several roles on one face (owner 2026-10-25)
        if let r = SeveralRoles.role(of: force.kind(for: target)), SeveralRoles.clashes(faces: faces, as: r, in: target, selection: selection, force: force) { return SeveralRoles.anchorAndLoadLine }   // Flexible (PR #362) H55d: several roles on one face (owner 2026-10-25) — Load + Anchor on one face, refused
        sealUndoStep()
        selection.joinFaces(faces, to: target)   // Flexible (PR #362) H55d: several roles on one face (owner 2026-10-25) — the faces keep the other groups they are in (was addFaces, which took them out)
        selection.remove(pending)
        force.clearKind(pending)
        syncForceGroups()   // ★ B6: a lattice group's state stays
        groupView.forget(pending)
        selection.setActive(target)
        return nil   // Flexible (PR #362) H55d: several roles on one face (owner 2026-10-25)
    }

    /// The group the face chip offers to join: the most recent group that already has a role (never the pending one).
    public func joinTarget(excluding pending: UUID) -> SelectionGroup? {
        selection.groups.last { $0.id != pending && !force.kind(for: $0.id).isPending && groupView.canEdit($0.id) }
    }
}

// MARK: - the re-run card's three choices

/// The re-run card (RerunCard's words): [Re-run here] [Save as new project] [Cancel]. Save as new project only on an Optimize
/// re-run (the Lattice run's card has no copy to run in — #362's H50d rule).
public enum TopologyRerunChoice: String, Equatable, Sendable, CaseIterable {
    case rerunHere, saveAsNew, cancel

    public var label: String {
        switch self {
        case .rerunHere: return RerunCard.rerunHereLabel
        case .saveAsNew: return RerunCard.saveAsNewLabel
        case .cancel: return RerunCard.cancelLabel
        }
    }

    public static func choices(offersCopy: Bool) -> [TopologyRerunChoice] {
        offersCopy ? [.rerunHere, .saveAsNew, .cancel] : [.rerunHere, .cancel]
    }
}

/// ★ B3 (app-map §3.3, #362's note 1 from his iPad 11-03): Topology's Optimize is topology only; ⌃ holds the run that also
/// lattices the part.
public enum TopologyRunCopy {
    /// ★ B3 (design-system §4.6): the run button's same-settings state, grey.
    public static func sameSettings(_ version: String?) -> String { "Same settings as \(version ?? "last time")" }
    /// ★ B3 (§4.16): the landed banner.
    public static func landed(_ version: String?) -> String { version.map { "\($0) is ready" } ?? "Your results are ready" }
    public static let optimizeThenLattice = "Optimize, then lattice"
    /// ≤ 5 words (U6): no lattice is set on this part yet.
    public static let noLatticeYet = "No lattice set yet"
    /// ★ B3 (the reviewer, 23:05Z): ⌃ "Optimize, then lattice" while core refuses grading with a design box (TO-core next).
    public static let growthClash = "A graded lattice can\u{2019}t use a design box yet"
}

/// ★ B3 (design-system §4.6 "blocked: grey + ≤ 5 words + a fix chip beside it", U6, ledger O2): why Topology's Optimize can't
/// start, in ≤ 5 words, with the one tap that fixes it — the fix line just above the corner pair (CornerPair's fixLine, U12);
/// the long reason behind its (i).
public enum TopologyBlock: Equatable, Sendable {
    case gravity, pendingGroup, noLoadCase
    case noDirection(group: UUID, why: String)
    case emptyPiece(group: UUID)
    /// ★ T5: a load scenario that can't run (LoadScenarioRule.gap), named.
    case scenarioGap(scenario: UUID, name: String, gap: LoadScenarioRule.Gap)
    /// ★ Upload new version (his ask 2026-11-11, decision 12): a group that found no face on the new model.
    case lostFaces(group: UUID, name: String)

    public var words: String {
        switch self {
        case .lostFaces: return "A group lost its faces"
        case .gravity: return "Gravity isn\u{2019}t set"
        case .pendingGroup: return "A group has no role"
        case .noLoadCase: return "Needs an anchor and load"
        case .noDirection: return "A load has no direction"
        case .emptyPiece: return "A piece has no faces"
        case let .scenarioGap(_, name, gap):
            switch gap {
            case .noAnchor: return "No anchor in \(name)"
            case .noLoad: return "No load in \(name)"
            case .tooLight: return "\(name) is too light"
            }
        }
    }
    public var fix: String {
        switch self {
        case .lostFaces: return "Pick its faces"
        case .gravity: return "Set gravity"
        case .pendingGroup: return "Choose its role"
        case .noLoadCase: return "Open Selections"
        case .noDirection, .emptyPiece: return "Show it"
        case .scenarioGap(_, _, .noAnchor(switchable: true)): return LoadScenarioRule.switchAnchorsOnLabel
        case .scenarioGap: return "Show it"
        }
    }
    public var info: String? {
        switch self {
        case let .lostFaces(_, name):
            return "\(name) found no face on the new model, so it holds nothing yet. Tap the faces it should hold; its role and settings are kept."
        case .gravity: return "Tap the face that points at the floor, so the part knows which way is down."
        case .pendingGroup: return "A group with faces but no role can\u{2019}t go to the run. Make it an Anchor, a Load, Keep clear or Protect."
        // ★ stage 7 step 17: "or Minimize plastic on" went with the Plastic row
        case .noLoadCase: return "A run needs at least one face that holds (Anchor) and one that carries weight (Load)."
        case .noDirection(_, let why): return why
        case .emptyPiece: return FaceRegionSend.refusalLine
        case let .scenarioGap(_, name, gap):
            switch gap {
            case .noAnchor: return "Each load scenario needs at least one anchor switched on. Open \(name) and switch one on, or tap a face and choose Anchor."
            case .noLoad: return "Each load scenario needs its own load. Open \(name), tap a face and choose Load."
            case .tooLight(let line): return line
            }
        }
    }
}

/// ★ LOOK PER SCREEN (11-04, mockup #corner-settings): the (i) on a Settings row (one sentence; nil: no (i)).
enum TopologySettingsInfo {
    static func line(_ row: TopologySetupRow) -> String? {
        switch row {
        case .quality: return "More detail takes longer."
        case .plate: return "Which way is up on the printer bed."
        case .compute: return "The app remembers your Mac and finds it when you press Optimize."
        case .calmSurface: return CalmSurface.info
        case .protectSkin: return ProtectKeepRegions.info   // ★ exact Protect (ruling 2026-10-26 23:44): which faces come out exact
        case .designBox: return "Boxes and cylinders where the part may grow (Grow here) or must stay empty (Keep empty). Up to 6."
        default: return nil
        }
    }
}
