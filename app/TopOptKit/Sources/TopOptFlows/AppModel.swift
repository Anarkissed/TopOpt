// AppModel.swift — the M7.3 home + import flow state machine.
//
// This is the testable core of the flow: navigation (home ⇄ import sheet ⇄
// workspace), the material dropdown sourced from materials.json via the bridge,
// file import through TopOptKit with the core diagnostic surfaced on failure, and
// the recent-projects list. The SwiftUI screens (HomeView / ImportSheet /
// RootView) are thin renderers over this; the logic lives here so it can be
// exercised headlessly by FlowFlowTests (the M7 /app/ verification standard).
//
// The bridge calls are injected (defaulting to the real TopOptKit) so the flow
// can be driven in tests against the committed core fixtures and its error paths
// forced deterministically.

import Foundation
import CoreGraphics
import Combine
import TopOptKit

@MainActor
public final class AppModel: ObservableObject {

    // MARK: Navigation

    /// The current top-level screen.
    @Published public private(set) var screen: Screen = .home
    /// Whether the import sheet is presented over Home.
    @Published public private(set) var importSheetPresented = false
    /// Whether the M7.params print-parameters sheet is presented over the workspace.
    @Published public private(set) var printParamsSheetPresented = false
    /// The name shown in the workspace chrome once a project is opened.
    @Published public private(set) var projectName = ""

    /// The workspace's current project state (mesh + selection groups + force/
    /// gravity + run), OWNED here so it survives navigation (M7.x-persist-a). Nil on
    /// Home before any project is opened.
    @Published public private(set) var project: ProjectModel?
    /// ★ Release 30, load placement: the unit his last picked mesh was imported in (a STEP file: millimetres). A new part's
    /// load wizard starts in it (`ForceModel.placeUnit`).
    public private(set) var importUnit: PartUnit = .millimetres
    /// Live projects keyed by their `RecentProject.id`, so opening a recent within
    /// this launch restores the exact in-progress state rather than an empty one.
    var projectsById: [UUID: ProjectModel] = [:]   // ★ notes 11-23: internal (AppModel+Results)

    // MARK: Import draft (valid only while the sheet is open)

    /// The chosen print process; selects the material family offered.
    @Published public var process: ProcessKind = .fdm
    /// Import-draft "minimize plastic" toggle, carried into the new project. On →
    /// pursue material reduction; off → just handle the forces. Default on.
    @Published public var minimizePlastic = true
    /// Import-draft optimize resolution/quality, carried into the new project.
    @Published public var quality: RunQuality = .fast
    /// Selected material name per family (kept independently so switching the
    /// segment restores the family's own choice).
    @Published public private(set) var selectedFDMMaterial: String?
    @Published public private(set) var selectedResinMaterial: String?
    /// The successfully-imported (watertight) file, or nil until one is picked.
    @Published public private(set) var importedFile: ImportedFile?
    /// The imported part's geometry (flattened buffers + face ids), retained so
    /// the M7.4 workspace viewer has a mesh to render. Set together with
    /// `importedFile` on a watertight accept; cleared on reject / new import.
    @Published public private(set) var importedMesh: ImportedMesh?
    /// Handoff 134 — the pending unit question for a just-picked MESH file
    /// (STL/3MF carry no reliable unit). Non-nil presents the unit sheet; the
    /// file is not imported until it is answered.
    @Published public internal(set) var pendingUnitPrompt: ImportUnitPrompt?
    /// Handoff 134 — a refused import, presented as a plain-language sheet
    /// instead of a toast. Non-nil presents the refusal sheet.
    @Published public internal(set) var importRefusal: ImportRefusal?
    /// What the importer repaired on the accepted file (weld / re-orient /
    /// dropped empties), shown as a note on the import row. Nil when nothing
    /// was changed or the part came from STEP.
    @Published public private(set) var importRepairNote: String?
    /// The file waiting on `pendingUnitPrompt`'s answer. Not published — it is
    /// bookkeeping, not view state.
    private var pendingUnitPath: String?
    /// That file's inspection, carried forward so `importFile` neither re-parses
    /// the mesh nor — after a unit rescale — reports the repairs of the CLEAN
    /// rewritten copy instead of the user's original.
    private var pendingDiagnostics: PartDiagnostics?

    // MARK: Materials (loaded once from the bundle via the bridge)

    @Published public private(set) var fdmMaterials: [MaterialOption] = []
    @Published public private(set) var resinMaterials: [MaterialOption] = []
    /// Full material records by name, kept so a result screen can look up the chosen
    /// material's yield strength for the M7.viz.1 stress legend/scale.
    var materialsByName: [String: Material] = [:]   // ★ notes 11-23: internal (AppModel+Results)

    // MARK: Recents + toast

    @Published public internal(set) var recentProjects: [RecentProject] = []   // ★ notes 11-23: internal(set) (AppModel+Results)
    /// ★ ROUND 3 RULING (c) (2026-10-01): projects on disk the store cannot read — shown on Home as
    /// "Can’t open" with the reason, never dropped, never opened, never deleted (see `deleteProject`).
    @Published public private(set) var unreadableProjects: [UnreadableProject] = []
    /// Rendered Library thumbnails, keyed by project id. Generated from the imported
    /// mesh this launch (in-memory; on-disk-only recents show the frosted fallback).
    @Published public private(set) var thumbnails: [UUID: CGImage] = [:]
    /// Projects with a run in flight (incl. background runs) — drives the Library
    /// card's "Running" status so you can see at a glance which are optimizing.
    @Published public private(set) var runningIDs: Set<UUID> = [] {
        didSet { library.runningFolders = runningIDs }   // ★ his iPad notes 11-22: a running version never clears a Compare pick
    }
    /// Phase subscriptions per live project, keeping `runningIDs`/`optimized` current.
    private var runCancellables: [UUID: AnyCancellable] = [:]
    /// Library (B3): each version's draft (an edit to a version with results goes there). ★ his iPad notes 11-23 (RESULTS_REPORT
    /// §7): kept in the store's folder, so the link survives relaunch (VersionDraftLinks).
    private var libraryDrafts: [UUID: UUID] {
        get { VersionDraftLinks.read(store) }
        set { VersionDraftLinks.write(newValue, store) }
    }
    /// Serial queue for the (potentially large) results encode/decode + file IO, so
    /// persisting/restoring variants never blocks the main thread (persist-c).
    /// Internal (not private) so the write-after-delete race test can hold the queue.
    static let resultsQueue = DispatchQueue(label: "app.topopt.results", qos: .utility)
    /// Non-nil shows a transient toast (the design pill); the view clears it.
    @Published public var toast: String?
    /// ★ Organic cut 2 (his certify wizard): the walk through an Organic result's pop-ups. HERE, not as the workspace's @State:
    /// every byte added to WorkspacePlaceholder is paid once per copy of it on the iPad's small main-thread stack (its size is
    /// only known at run time, so each copy is a run-time stack allocation) — a 170-byte @State crashed opening his older
    /// versions with load scenarios (11-20).
    @Published public var certifyWalk: OrganicCertify.Walk?
    /// ★ his 11-21: the placed box being dragged by the Design Box's handles (a zone, a Keep clear shape) — here, never on the
    /// workspace's stack.
    public let placedBoxDrag = PlacedBoxDrag()
    /// ★ his iPad notes 11-22: the Topology view's state for the session (Hide keep clears, the picked Design box row) — here,
    /// never on the workspace's stack (WorkspaceBodySizeTests); a change to it redraws what observes this model.
    public private(set) lazy var topologyView: TopologyViewState = {
        let s = TopologyViewState()
        s.relay = s.objectWillChange.sink { [weak self] _ in self?.objectWillChange.send() }
        return s
    }()
    /// ★ his iPad notes 11-22 (img 45): the workspace corner's drawers, one open at a time (Settings, the ⌃'s) — here, never
    /// on the workspace's stack (WorkspaceBodySizeTests).
    public private(set) lazy var cornerDrawers: CornerDrawers = {
        let d = CornerDrawers()
        d.relay = d.objectWillChange.sink { [weak self] _ in self?.objectWillChange.send() }
        return d
    }()

    // MARK: Cold-launch remote re-attach (handoff 119)

    /// Remote jobs that were still outstanding when the app last died (read from the
    /// MULTI-SLOT `RemoteJobStore` at launch, handoff 121). Drives the Home re-attach
    /// UI: the 119 incident was a 7-hour run whose relaunched client had NO path back
    /// to the still-solving Mac; 121 generalises it to MORE THAN ONE outstanding job
    /// (a queued sibling, or two projects' runs) — the banner becomes a list when >1.
    /// A job is removed from the list when the user re-attaches or dismisses it.
    @Published public private(set) var pendingReattachJobs: [PersistedRemoteJob] = []

    /// Back-compat convenience: the first outstanding job (drives a single banner).
    public var pendingReattach: PersistedRemoteJob? { pendingReattachJobs.first }

    // MARK: Print-parameter presets (M7.params — app-wide named presets)

    /// The user's saved print-parameter presets (app-level, shared by every project).
    /// The built-in "Default" is NOT in here — `allPresets` synthesizes it as the
    /// first entry so it always exists. Loaded from `presetStore` on launch.
    @Published public private(set) var savedPresets: [PrintParamsPreset] = []

    /// Every preset offered in the sheet's picker: the built-in "Default" first, then
    /// the user's saved presets in save order.
    public var allPresets: [PrintParamsPreset] {
        [.builtInDefault] + savedPresets
    }

    /// The preset the open project's print parameters were last loaded from (or saved
    /// as), so the picker button can name it instead of the generic "Presets". nil until
    /// a preset is chosen this project; cleared when a project opens. The sheet compares
    /// the live `printParams` against this preset to decide whether to show an "Edited"
    /// marker — that dirtiness is DERIVED, never stored, so it self-corrects when the
    /// user edits the values back to match.
    @Published public private(set) var selectedPresetID: UUID?

    /// The label the sheet's preset button should show: the selected preset's name (with
    /// a "· Edited" marker once the live values diverge from it), or "Presets" when no
    /// preset has been chosen for this project. Justification for the dirty-marker choice
    /// (vs reverting to "Presets") is in the numeric-input handoff.
    public func presetButtonLabel() -> String {
        guard let id = selectedPresetID,
              let preset = allPresets.first(where: { $0.id == id }),
              let params = project?.printParams
        else { return "Presets" }
        return params == preset.params ? preset.name : "\(preset.name) · Edited"
    }

    // MARK: Dependencies (injected for tests; default to the real bridge)

    let materialsPath: String?   // ★ notes 11-23: internal (AppModel+Results)
    let rulesPath: String?
    private let materialsLoader: (String) throws -> [Material]
    private let importer: (String) throws -> ImportedMesh
    /// Handoff 134 — structured mesh inspection (the refusal sheet's source of
    /// truth) and the unit rescaler. Injected together with `importer` so the
    /// whole import flow is drivable headlessly.
    private let inspector: (String) throws -> PartDiagnostics
    private let rescaler: (String, String, Double) throws -> Void
    /// Cross-launch persistence layer (M7.x-persist-b) and the clock used for
    /// `savedAt` (injected for deterministic tests).
    let store: ProjectStore   // ★ notes 11-23: internal (AppModel+Results)
    /// The Library: Project → Part → Version over the same store (approved Library mockup, 2026-10-25).
    public let library: LibraryModel
    /// App-wide print-preset persistence (separate from per-project `store`).
    private let presetStore: PrintParamsPresetStore
    let now: () -> Date   // ★ notes 11-23: internal (AppModel+Results)
    /// Where the active-remote-job record lives (handoff 119). Injected so tests use a
    /// scratch suite; production reads/clears the real `UserDefaults.standard` that
    /// `RemoteRun` wrote at submit time.
    let remoteJobDefaults: UserDefaults   // ★ notes 11-23: internal (AppModel+Results)
    /// Builds the runner that re-attaches to an existing job. Injected so tests drive
    /// the flow with a stub (the real one streams the worker's `/events`); nil → the
    /// production `RunModel.remoteReattachRunner`.
    private let reattachRunnerFactory: ((RemoteRunnerConfig, String) -> RunModel.Runner)?

    // MARK: ★ his notes 11-23: a finished run's result is never lost (AppModel+Results.swift)

    /// Background time: the whole of a run on the Mac, and a finished run's result until its file has landed.
    let backgroundTime: BackgroundTime
    /// Where a strengthening keeps its print file's inputs (LatticeJobInputs).
    let latticeJobInputsRoot: URL
    /// The run time held per version while its run is on the Mac.
    var runTime: [UUID: Int] = [:]
    /// The settings each version's saved result ran with (read when it is saved or reopened): the Lattice button's Approved
    /// from the saved result compares them with today's.
    var resultRanWith: [UUID: ProjectSnapshot] = [:]
    /// The app is in front (the scene active). A Results screen never mounts while it is not.
    @Published public internal(set) var sceneActive = true
    /// The Results screen on screen now (it stays when the app leaves the front).
    public let resultsMounted = ResultsMounted()
    /// A notification's result being opened: RootView covers the screen until it is (no Library, no Topology on the way).
    @Published public internal(set) var openingResult: RunResultRoute?

    /// - Parameters:
    ///   - materialsPath: path to materials.json (defaults to the app bundle's
    ///     copy; nil leaves the dropdowns empty until `loadMaterials` is given one).
    ///   - rulesPath: path to the settings rules.json (defaults to the bundle's
    ///     copy); needed to build a run request (ROADMAP M7.7).
    ///   - materialsLoader: injectable loader (defaults to `TopOptKit.loadMaterials`).
    ///   - importer: injectable mesh import (defaults to `TopOptKit.importMesh`).
    ///   - store: on-disk project store (defaults to Application Support).
    ///   - now: clock for save timestamps (defaults to `Date()`).
    public init(
        materialsPath: String? = Bundle.main.path(forResource: "materials", ofType: "json"),
        rulesPath: String? = Bundle.main.path(forResource: "rules", ofType: "json"),
        materialsLoader: @escaping (String) throws -> [Material] = { try TopOptKit.loadMaterials(path: $0) },
        importer: @escaping (String) throws -> ImportedMesh = { try TopOptKit.importMesh(path: $0) },
        inspector: @escaping (String) throws -> PartDiagnostics = { try TopOptKit.inspectPart(path: $0) },
        rescaler: @escaping (String, String, Double) throws -> Void = {
            try TopOptKit.rescalePart(from: $0, to: $1, scale: $2)
        },
        store: ProjectStore = ProjectStore(),
        presetStore: PrintParamsPresetStore = PrintParamsPresetStore(),
        now: @escaping () -> Date = { Date() },
        remoteJobDefaults: UserDefaults = .standard,
        reattachRunnerFactory: ((RemoteRunnerConfig, String) -> RunModel.Runner)? = nil,
        backgroundTime: BackgroundTime? = nil,
        latticeJobInputsRoot: URL = LatticeJobInputs.defaultRoot
    ) {
        // ★ Before any bridge run: core's receipts name the core this app links (#358).
        CoreBuildIdentity.state()
        self.backgroundTime = backgroundTime ?? SystemBackgroundTime()
        self.latticeJobInputsRoot = latticeJobInputsRoot
        _ = AppSettings.shared   // ★ B5 (Q12): the app wears his accent from the first draw
        self.materialsPath = materialsPath
        self.rulesPath = rulesPath
        // ★ The wizard's organic sample solves the PR 353 cube with the app's own FEA
        // (2026-09-03); it needs the same materials/rules this model was handed.
        if let m = materialsPath, let r = rulesPath { OrganicSampleCube.configPaths = (m, r) }
        self.materialsLoader = materialsLoader
        self.importer = importer
        self.inspector = inspector
        self.rescaler = rescaler
        self.store = store
        self.library = LibraryModel(store: store)
        // ★ B1 (note 10): the Library draws a never-opened part's original model with the app's own importer
        self.library.originalMeshLoader = { [importer] path in
            guard let m = try? importer(path) else { return nil }
            return ViewerMesh(vertices: m.vertices, indices: m.indices, faceIDs: m.faceIDs, faceGeometry: m.faceGeometry,
                              pseudoFaces: m.pseudoFaces)
        }
        self.presetStore = presetStore
        self.now = now
        self.remoteJobDefaults = remoteJobDefaults
        self.reattachRunnerFactory = reattachRunnerFactory
        // App-wide print presets survive relaunch (loaded once; Default is synthesized).
        savedPresets = presetStore.load()
        // Seed the recents grid from disk (lazy: projects are re-imported only when
        // opened). persist-b.
        let onDisk = store.loadAll()
        recentProjects = onDisk.readable.map {
            RecentProject(id: $0.id, name: $0.name, materialName: $0.material,
                          process: $0.process, optimized: $0.optimized ?? false)
        }
        unreadableProjects = onDisk.unreadable
        // Cold-launch re-attach (handoffs 119 + 121): surface EVERY remote job still
        // outstanding when the app last died. `RemoteRun` removes a job's record on its
        // terminal resolution or user cancel, so leftover records mean the app died
        // with those runs still in flight. `loadAll` also migrates a pre-121 single-slot
        // record on first read.
        // ★ his notes 11-23: a Lattice button job is followed and saved by itself (`resumeLatticeJobs`), never offered here
        pendingReattachJobs = RemoteJobStore.loadAll(defaults: remoteJobDefaults).filter { !$0.isLatticeJob }
    }

    /// Assemble the inputs `minimize_plastic` needs for the M7.7 run, or nil if a
    /// file / material / config path is missing (Optimize is gated on these, so nil
    /// only happens if wiring is incomplete).
    /// The lattice page's RUN SIM inputs: the SOLID part + page one's declared
    /// anchors and loads, at the COARSE (fast-tier) resolution. Nil when no part /
    /// material paths exist — the page's sim button is then disabled.
    public func makeLatticeSimContext(resolution: Int = RunQuality.fast.resolution, scenario: UUID? = nil,
                                      leavingOut: Set<UUID> = [])
        -> LatticeSimModel.Context? {
        guard let project, let file = project.importedFile,
              let materialsPath, let rulesPath else { return nil }
        let lc = project.loadCase(leavingOut: leavingOut, scenario: scenario)
        return LatticeSimModel.Context(
            modelPath: file.path, material: project.material,
            materialsPath: materialsPath, rulesPath: rulesPath,
            resolution: resolution,
            anchorFaceIDs: lc.anchorFaceIDs, loadGroups: lc.loadGroups,
            buildDirection: lc.buildDirection,
            // ★ the same region layer the run request sends (2026-09-05)
            // ★ his 11-16: only the pieces this solve's anchors and loads name (a leftover piece refused his runs)
            faceRegions: FaceRegionSend.used(project.faceRegions.regions, anchors: lc.anchorRegionIDs, loads: lc.loadGroups)
                .map(\.kitSpec),
            anchorRegionIDs: lc.anchorRegionIDs)
    }

    /// ★ INSTALL 2, MANUAL CONTROL 6 ("Which loads drive the grade", 00-proposal.md; LatticeReview's design: "Several loads:
    /// the worst at each place, unweighted, over the loads switched on for the lattice"): the lattice's quick solves, one per
    /// load scenario switched on in Lattice Setup, each without the Loads and Holds switched off there. One scenario with
    /// nothing switched off: exactly `makeLatticeSimContext()`'s, so its field and fingerprint are as before.
    public func makeLatticeSimContexts(resolution: Int = RunQuality.fast.resolution) -> [LatticeSimModel.Context] {
        guard let project else { return [] }
        let leftOut = project.latticeLeftOutGroups
        guard project.force.hasScenarios else {
            return makeLatticeSimContext(resolution: resolution, leavingOut: leftOut).map { [$0] } ?? []
        }
        let excluded = project.lattice.enabled ? project.lattice.topologyExcluded : []
        // ★ 11-21 (his 2040 stand: Scenario 2 held no load, its solve failed and sank the check): a scenario with no load adds
        // no stress, so it is left out — the worst of the others is the same field. Each keeps its name, said if it fails.
        return project.force.scenarioList.filter { !excluded.contains($0.id) }.compactMap { s in
            guard var c = makeLatticeSimContext(resolution: resolution, scenario: s.id, leavingOut: leftOut),
                  !c.loadGroups.isEmpty else { return nil }
            c.scenarioName = s.name
            return c
        }
    }

    /// The materials / rules files the certification engine needs (handoff
    /// 2026-08-02-smoothing-page). Deliberately JUST the config paths: the
    /// smoothing page's load case comes from the variant's RETAINED JOB DOCUMENT,
    /// not from the project, so there is nothing else for this to hand over.
    public func certificationConfigPaths() -> (materials: String, rules: String)? {
        guard let materialsPath, let rulesPath else { return nil }
        return (materialsPath, rulesPath)
    }

    /// ★ THE "LATTICE" BUTTON'S REQUEST (maintainer, 2026-08-17) — the SAME
    /// request the Optimize button builds, with one key changed. Deliberately
    /// not a second builder: the load case, the resolution, the material, the
    /// protections and the lattice block must be the ones the user configured,
    /// and re-authoring them is how two front-ends drift.
    /// ★ release 29 item 1 (LatticeReview's spec, approved 12-01): the Lattice stage's checked job reads only Topology's loads
    /// and anchors — its protections are the fixed-face skins alone (`ProjectModel.latticeStageProtections`), never Topology's
    /// Protect. Flexible keeps today's request (not in this item).
    public func makeLatticeRunRequest() -> RunRequest? {
        guard let base = makeRunRequest(lattice: true, latticeStage: true) else { return nil }
        return base.withJobMode("lattice_part")
    }

    /// ★ B3 (#362's note from his iPad, 11-03 15:03; app-map §3.3): `lattice: false` is Topology's Optimize — topology only, no
    /// lattice block, whatever the Lattice stage left switched on. The lattice rides only the runs that say so (⌃ "Optimize,
    /// then lattice", the Lattice stage's and page's own Optimize), so the default keeps every other caller as it was.
    public func makeRunRequest(lattice withLattice: Bool = true) -> RunRequest? {
        makeRunRequest(lattice: withLattice, latticeStage: false)
    }

    /// `latticeStage`: the Lattice stage's own checked job (`makeLatticeRunRequest`), which reads no Topology Protect.
    private func makeRunRequest(lattice withLattice: Bool, latticeStage: Bool) -> RunRequest? {
        guard let project, let file = project.importedFile,
              let materialsPath, let rulesPath else { return nil }
        // ★ ONE emission for the protections AND the lattice regions (ruling 2): a protected,
        // latticed face is protected to the depth its prism emits, so both read the same regions
        let main = project.latticeJobMainRegions()
        // ★ release 29 (the reviewer's fork 2, 12-09, (a)): Topology's own Optimize that carries the lattice ("Optimize, then
        // lattice", the Lattice page's Optimize) is Topology's run, started where his Protect is set — it sends release 28's
        // request byte for byte (`topologyLatticeJobRegions`: Protect keep and skin as release 28 laid them), so a Protect +
        // Anchor whole face is protected at his Protect depth there, never the skin's D (LatticeReview's B1)
        let topologyRun = withLattice && !latticeStage
        let emission = topologyRun ? project.topologyLatticeJobRegions(main: main) : project.latticeJobRegions(main: main)
        // The lattice block, gated by the core-read certifiable limits (handoff
        // 2026-07-29-lattice-mode-ui). runSpec returns nil unless lattice mode is on and
        // the settings are runnable-as-certified, so a non-lattice project yields the
        // exact request it does today (lattice: nil → job omits the block, BAR U1). The
        // STRUT'S OWN width is the printability reference core reads as
        // `min_extrudable_width_mm` (task 2026-08-06-strut-line-width-field). It was
        // `wallLineWidthOuterMM` — a wall-loop bead standing in for a lone unsupported
        // extrusion, and the NARROWER of the two beads at that. Still the user's own
        // setting, never a hardcoded number; see PrintParams.strutLineWidthMM.
        // `ProjectModel.latticeRunSpec` is now THE SITE THAT REACHES THE JOB AND THE BRIDGE
        // (for the stage and a variant's re-lattice alike); the others are display, and all
        // must agree or the page describes a different run.
        // ★ AUTO, RESOLVED (task 2026-08-12 §4) — in ONE place, `ProjectModel.latticeRunSpec`,
        // which a variant's re-lattice job builds from too (ruling b, 2026-09-30). Resolved
        // from the EMITTED regions, not the role map, so a role whose face has no usable
        // B-rep geometry cannot select a mode with nothing to fit into.
        let latticeSpec = withLattice ? project.latticeRunSpec(emission: emission) : nil
        // ★ release 27 item 3: the fixed-face skins' protections ride a job that carries the lattice, and only one — each at
        // the deepest face region naming its face that core keeps in `regions` (its depth tie); Topology's own Optimize sends
        // exactly what it did.
        // ★ release 29 item 1: Topology's Protect is Topology's — its Optimize, and the Optimize that carries the lattice (with
        // no lattice block it reads the lattice groups' own slabs, never a skin); the Lattice stage's checked job reads none
        // of it (`latticeStageProtections`). Flexible keeps today's request.
        let jobProtections: FaceProtectionSpecs
        if latticeStage, project.usesLatticeList {
            jobProtections = latticeSpec.map { project.latticeStageProtections(emission: emission, wholePart: $0.wholePart) }
                ?? ([], FaceProtection.defaultDepthMM, [], [], [], [])
        } else if topologyRun {
            // ★ fork 2: release 28's reading of release 28's emission, as 4ce123c2 sent it
            let protections = project.faceProtectionSpecs(emission: emission, topologyProtect: true)
            jobProtections = latticeSpec.map {
                project.withAnchorSkin(protections, emission: emission, wholePart: $0.wholePart, topologyProtect: true)
            } ?? protections
        } else {
            let protections = project.faceProtectionSpecs(emission: latticeSpec == nil ? main : emission)
            jobProtections = latticeSpec.map {
                project.withAnchorSkin(protections, emission: emission, wholePart: $0.wholePart)
            } ?? protections
        }
        // ★ B6 (note 23b): a job carrying the lattice leaves out the Topology groups switched off in Lattice Setup
        let leftOut = latticeSpec == nil ? [] : project.latticeLeftOutGroups
        let lc = project.loadCase(leavingOut: leftOut)
        // ★ release 28 item f: the design boxes at the run's own voxels (the part's grid at this resolution)
        let designDomain = project.designBox.runDomain(
            lattice: project.viewerMesh.flatMap { DesignBoxLattice(part: $0.bounds, resolution: project.quality.resolution) })
        var request = RunRequest(modelPath: file.path, material: project.material,
                          materialsPath: materialsPath, rulesPath: rulesPath,
                          resolution: project.quality.resolution,
                          projectName: project.name.isEmpty ? file.name : project.name,
                          anchorFaceIDs: lc.anchorFaceIDs, loadGroups: lc.loadGroups,
                          minimizePlastic: project.minimizePlastic,
                          buildDirection: lc.buildDirection,
                          // The SECOND question, separated (handoff 2026-08-01-
                          // build-direction-separation): zero unless the user
                          // declared a plate orientation, so an untouched project
                          // ships the identical request it always did.
                          plateDirection: lc.plateDirection,
                          wantsOrientationRanking: project.buildOrientation.wantsRanking,
                          infillPercent: project.printParams.infillPercent,
                          // ★ notes30: the layer height he set (it was left at the 0.2 mm default here, so the job's
                          // `loads.layer_height_mm` never followed his sheet)
                          layerHeightMM: project.printParams.layerHeightMM,
                          wallLoops: project.printParams.wallLoops,
                          wallLineWidthOuterMM: project.printParams.wallLineWidthOuterMM,
                          wallLineWidthInnerMM: project.printParams.wallLineWidthInnerMM,
                          // ★ release 28 item f: every design box counts (DesignBoxDomain) — the ONE place both the
                          // on-device run and the Mac's job.json read the box and its keep-outs from
                          designBox: designDomain.box,
                          keepOutBoxes: designDomain.keepOuts,
                          clearances: project.clearanceSpecs(),
                          faceProtections: jobProtections.faceIDs,
                          faceProtectionDepthMM: jobProtections.depthMM,
                          faceProtectionDepthsMM: jobProtections.depthsMM,
                          // ★ THE REGION LAYER (task 2026-08-14-face-regions §1).
                          // Emitted only when the user authored one, so an
                          // untouched project ships the identical request — and
                          // hence the identical job.json — it always did (R1).
                          faceRegions: FaceRegionSend.kept(project.faceRegions.regions),   // ★ B1 (note 38): never an empty region
                          anchorRegionIDs: lc.anchorRegionIDs,
                          faceProtectionRegionIDs: jobProtections.regionIDs,
                          faceProtectionRegionDepthsMM: jobProtections.regionDepthsMM,
                          projectID: project.id,
                          sourceFormat: file.sourceFormat,
                          lattice: latticeSpec,
                          // The user's own OFF control for CAD-face projection
                          // (task 2026-08-06-arm-projection-and-void-check).
                          // Defaults true on the project, so an untouched project
                          // asks for the armed posture explicitly.
                          projectCADFaces: true)   // ★ always (ruling 2026-10-26 23:44): the chip is hidden, a stored OFF can't strand a project
        request.scenarios = project.scenarioWires(leavingOut: leftOut)   // ★ load scenarios (overnight release 2026-10-26): 2+ only
        request.safetyMargin = project.force.safetyMarginValue   // ★ the safety margin (ruling 2026-10-26 13:12)
        request.topSolidLayers = project.printParams.topLayers   // ★ notes30: the solid skins he set, for TO's printed grams
        request.bottomSolidLayers = project.printParams.bottomLayers
        // ★ release 26 (his 11-29: "hidden until Strengthen is selected, and then you can select Generative"): only on the
        // strengthen side; RemoteRunner sends it only beside loads.redesign "strengthen"
        request.generative = !project.minimizePlastic && project.generative
        // ★ release 27 item 2: Calm surface, Manual only (Off sends no plsm.calm: the job is today's)
        request.calmSurface = project.calmSurface.manual ? project.calmSurface : nil
        // ★ exact Protect: always reaching past the face — core 139a5411 (ruling 06:13, fix 2) cuts only the part's own skin
        // in that band and keeps grown material, so growth runs no longer need flush regions
        request.keepRegions = project.protectKeepRegions(jobProtections, resolution: request.resolution)
        return request
    }

    // MARK: - Materials

    /// Load and split materials.json by family. Called on first appearance. On a
    /// load error the dropdowns stay empty and the diagnostic is toasted.
    public func loadMaterials() {
        guard let materialsPath else { return }
        do {
            let mats = try materialsLoader(materialsPath)
            materialsByName = Dictionary(mats.map { ($0.name, $0) }, uniquingKeysWith: { a, _ in a })
            fdmMaterials = mats.filter { $0.family == ProcessKind.fdm.family }
                .map { MaterialOption($0.name) }
            resinMaterials = mats.filter { $0.family == ProcessKind.resin.family }
                .map { MaterialOption($0.name) }
            // Seed each family's default selection with its first material.
            if selectedFDMMaterial == nil { selectedFDMMaterial = fdmMaterials.first?.name }
            if selectedResinMaterial == nil { selectedResinMaterial = resinMaterials.first?.name }
        } catch {
            toast = "Couldn’t load materials: \(error)"
        }
    }

    /// The material options for the currently-selected process.
    public var currentMaterials: [MaterialOption] {
        process == .fdm ? fdmMaterials : resinMaterials
    }

    /// The selected material name for the current process, if any.
    public var selectedMaterial: String? {
        process == .fdm ? selectedFDMMaterial : selectedResinMaterial
    }

    /// Choose a material for the current process.
    public func selectMaterial(_ name: String) {
        switch process {
        case .fdm: selectedFDMMaterial = name
        case .resin: selectedResinMaterial = name
        }
    }

    /// Materials available for a given process (its category), for the in-workspace
    /// material picker (only same-category materials are offered).
    public func materials(for process: ProcessKind) -> [MaterialOption] {
        process == .fdm ? fdmMaterials : resinMaterials
    }

    /// The yield strength (MPa) of a material by name, for the M7.viz.1 stress legend
    /// / scale. 0 when the material isn't loaded (materials.json missing or a stale
    /// name), which the results screen treats as "no limit" → relative-scale fallback.
    public func yieldStrengthMPa(for materialName: String) -> Double {
        materialsByName[materialName]?.yieldStrengthMPa ?? 0
    }

    /// ★ Install 2: the PRINTED yield (MPa): the material's yield across its layers (its z knockdown), the weakest way a
    /// print holds — what the Safety margin's (i) says is already counted. 0 when the material is not loaded.
    public func printedYieldMPa(for materialName: String) -> Double {
        guard let m = materialsByName[materialName] else { return 0 }
        return m.yieldStrengthMPa * (m.zKnockdown > 0 ? Swift.min(1, m.zKnockdown) : 1)
    }

    /// The density (g/cm³) of a material by name, for the results-screen STL export's
    /// honest mesh mass (handoff 105 / Open #6). 0 when the material isn't loaded — the
    /// export then falls back to resolving density from the bundled materials.json, and
    /// finally to a voxel-only mass. Provided so a future `ResultsScreen` call site can
    /// thread density in directly (`materialDensityGCm3:`), matching `yieldStrengthMPa`.
    public func densityGCm3(for materialName: String) -> Double {
        materialsByName[materialName]?.densityGCm3 ?? 0
    }

    /// Rename the open project (tap the title). Updates the recents grid + persists.
    public func renameCurrentProject(to newName: String) {
        guard let project else { return }
        renameRecent(id: project.id, to: newName)
    }

    /// Rename any recent (from the open workspace title or the Library card menu).
    /// Updates the live project if loaded, the recents grid, and the on-disk snapshot.
    public func renameRecent(id: UUID, to newName: String) {
        let trimmed = newName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        updateRecent(id: id) {
            RecentProject(id: $0.id, name: trimmed, materialName: $0.materialName,
                          process: $0.process, optimized: $0.optimized)
        }
        if let pm = projectsById[id] {
            pm.name = trimmed
            if project?.id == id { projectName = trimmed }
            persist(pm)
        } else if var snap = store.snapshot(id: id) {
            snap.name = trimmed
            try? store.save(snap)   // model already copied — snapshot-only rewrite
        }
    }

    /// Change the open project's material (within its category). Updates recents + persists.
    public func setCurrentProjectMaterial(_ material: String) {
        guard let project else { return }
        project.material = material
        updateRecent(id: project.id) {
            RecentProject(id: $0.id, name: $0.name, materialName: material,
                          process: $0.process, optimized: $0.optimized)
        }
        persistCurrentProject()
    }

    // MARK: - Print parameters sheet (M7.params)

    /// Present the print-parameters sheet over the workspace. No-op without an open
    /// project (there's nothing to edit). After project creation the sheet is
    /// READ-ONLY (`project.paramsLocked`): print parameters are set once, at import,
    /// and fixed for the life of the project — reopening it just shows the committed
    /// values so the user can review what this project was built at.
    public func openPrintParams() {
        guard project != nil else { return }
        printParamsSheetPresented = true
    }

    /// Dismiss the print-parameters sheet. During creation (the auto-presented sheet,
    /// `paramsLocked == false`) this COMMITS the chosen parameters: clamp to sane FDM
    /// bounds (the numeric fields let a user type anything), persist, and LOCK them for
    /// the life of the project — to use different parameters the user creates a new
    /// project. Reopening a locked project's sheet is read-only, so a Done there is a
    /// harmless no-op re-persist. Called on Done and on scrim-dismiss alike.
    public func closePrintParams() {
        if let project {
            project.printParams = project.printParams.clamped()
            project.paramsLocked = true
        }
        printParamsSheetPresented = false
        persistCurrentProject()
    }

    // MARK: - Print-parameter presets (M7.params — app-wide named presets)

    /// Save the given parameters as a new named preset, persisted app-wide so it is
    /// offered to every project. A blank name is ignored. The values are clamped to
    /// sane FDM bounds first (a preset is only ever as valid as a committed project).
    /// - Returns: the saved preset, or nil if the name was blank.
    @discardableResult
    public func savePreset(named name: String, params: PrintParams) -> PrintParamsPreset? {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        let preset = PrintParamsPreset(name: trimmed, params: params.clamped())
        savedPresets.append(preset)
        // Freshly saved values ARE this preset, so name the button after it.
        selectedPresetID = preset.id
        do {
            try presetStore.save(savedPresets)
        } catch {
            toast = "Couldn’t save preset “\(trimmed)”: \(error.localizedDescription)"
        }
        return preset
    }

    /// Load a preset's values into the open project's (still-editable) print
    /// parameters. No-op once the project's parameters are locked (post-creation) —
    /// presets are a setup-time convenience, not a way around the lock.
    public func applyPreset(_ preset: PrintParamsPreset) {
        guard let project, !project.paramsLocked else { return }
        project.printParams = preset.params
        selectedPresetID = preset.id
    }

    /// Flag a project as optimized (called when its run produces accepted variants):
    /// flips the Library status chip and persists the flag.
    public func markOptimized(_ id: UUID) {
        guard let idx = recentProjects.firstIndex(where: { $0.id == id }),
              !recentProjects[idx].optimized else { return }
        recentProjects[idx].optimized = true
        if let pm = projectsById[id] { persist(pm) }
    }

    /// Render + cache a Library thumbnail for a project from its imported mesh.
    /// No-op when there's no mesh or Metal is unavailable (frosted fallback shows).
    private func generateThumbnail(for id: UUID, mesh: ViewerMesh?) {
        guard let mesh, thumbnails[id] == nil,
              let image = MeshThumbnail.cgImage(for: mesh, transparent: true) else { return }   // ★ B5: clear
        thumbnails[id] = image
        library.noteOriginal(folder: id, image: image)   // ★ B1 (note 10): the Library's original-model picture
    }

    /// Track a live project's run phase so the Library reflects background runs:
    /// `runningIDs` gains/loses the id, and finishing with results marks it optimized.
    func observeRun(_ pm: ProjectModel) {   // ★ notes 11-23: internal (AppModel+Results)
        guard runCancellables[pm.id] == nil else { return }
        // ★ his notes 11-23: a run's start and its end, seen as they happen (whatever screen is open): the end saves its
        // result into the run's own version folder (`runFinished`, AppModel+Results)
        var wasRunning = false
        runCancellables[pm.id] = pm.run.$phase
            .receive(on: DispatchQueue.main)
            .sink { [weak self, weak pm] phase in
                guard let self, let pm else { return }
                if phase == .running {
                    self.runningIDs.insert(pm.id)
                    if !wasRunning { wasRunning = true; self.runStarted(pm) }
                } else {
                    self.runningIDs.remove(pm.id)
                    if wasRunning { wasRunning = false; self.runFinished(pm) }
                    else if pm.hasResults { self.markOptimized(pm.id) }
                }
            }
    }

    private func updateRecent(id: UUID, _ transform: (RecentProject) -> RecentProject) {
        if let idx = recentProjects.firstIndex(where: { $0.id == id }) {
            recentProjects[idx] = transform(recentProjects[idx])
        }
    }

    // MARK: - Import sheet lifecycle

    /// Open the import sheet for a new project. Clears any prior draft file but
    /// keeps the loaded materials and their default selections.
    public func newTopOpt() {
        importedFile = nil
        importedMesh = nil
        importRepairNote = nil
        pendingUnitPrompt = nil
        pendingUnitPath = nil
        pendingDiagnostics = nil
        importRefusal = nil
        minimizePlastic = true   // reset the draft toggle to the default
        quality = .fast
        importSheetPresented = true
    }

    /// Dismiss the import sheet without starting a project.
    public func cancelImport() {
        library.importTargetProject = nil   // ★ B1 (note 9): a cancelled Add part files nothing later
        importSheetPresented = false
        pendingUnitPrompt = nil
        pendingUnitPath = nil
        pendingDiagnostics = nil
        importRefusal = nil
    }

    /// Handle a picked file (handoff 134). This is the entry point the picker
    /// calls; it decides whether to import straight away, ask the unit
    /// question first, or refuse.
    ///
    /// A STEP file carries its own unit and its own faces, so it imports
    /// directly — that path is unchanged. A MESH file (STL/3MF) is inspected
    /// first: a structural problem raises the refusal sheet, and a clean mesh
    /// raises the unit question, because neither format carries a unit the core
    /// can trust.
    public func pickedFile(atPath path: String, displayName: String? = nil) {
        importUnit = .millimetres   // ★ release 30: until a mesh's unit question says otherwise
        let name = displayName ?? (path as NSString).lastPathComponent
        let lower = path.lowercased()
        let isSTEP = lower.hasSuffix(".step") || lower.hasSuffix(".stp")
        if isSTEP {
            importFile(atPath: path, displayName: name)
            return
        }
        do {
            let d = try inspector(path)
            guard d.acceptable else {
                importedFile = nil
                importedMesh = nil
                importRefusal = ImportRefusal(fileName: name, diagnostics: d,
                                              rawMessage: "")
                return
            }
            // Clean mesh: ask what its numbers mean before importing.
            pendingUnitPrompt = ImportUnitPrompt(fileName: name, diagnostics: d)
            pendingUnitPath = path
            pendingDiagnostics = d
        } catch {
            // Could not be read or parsed at all — no structured verdict exists.
            importedFile = nil
            importedMesh = nil
            importRefusal = ImportRefusal(fileName: name, diagnostics: nil,
                                          rawMessage: "\(error)")
        }
    }

    /// Answer the unit question and import (handoff 134).
    ///
    /// Millimetres imports the file as-is. Any other unit writes a RESCALED
    /// working copy and imports that, so every later stateless core call —
    /// tagging, masking, clearance, the optimizer, a remote run — re-reads a
    /// file that is already in millimetres. That is why no unit has to be
    /// threaded through the bridge, the job schema or persistence.
    @discardableResult
    public func resolveUnits(_ unit: PartUnit) -> Bool {
        guard let path = pendingUnitPath, let prompt = pendingUnitPrompt else { return false }
        importUnit = unit   // ★ release 30: the load wizard starts in it
        pendingUnitPrompt = nil
        pendingUnitPath = nil
        // The ORIGINAL file's verdict: a rescale rewrites a clean, already-welded
        // STL, so inspecting the copy would report no repairs and understate what
        // was actually fixed in the user's file.
        let original = pendingDiagnostics
        pendingDiagnostics = nil

        // Write a millimetre binary-STL working copy when the unit isn't mm OR the
        // source is a 3MF. Normalising 3MF → STL here (handoff 2026-07-26-3mf-optimize-
        // path) means the optimize path — the on-device bridge AND the LAN worker's
        // topopt-cli — never re-parses 3MF, so lib3mf is needed in exactly ONE place:
        // this import, where a build lacking it already refuses at file-pick (not late,
        // after the user set up a run). rescale_part_file writes binary STL from any
        // mesh source, and an STL twin of a 3MF voxelises identically (proven byte-
        // identical), so a scale of 1.0 is a pure format normalisation that changes no
        // result. The display name keeps its .3mf extension, so the true source format
        // survives for the run_info the worker records (see `makeRunRequest`).
        let sourceIs3MF = (prompt.fileName as NSString).pathExtension.lowercased() == "3mf"
        var importPath = path
        if unit != .millimetres || sourceIs3MF {
            let base = (prompt.fileName as NSString).deletingPathExtension
            let dst = FileManager.default.temporaryDirectory
                .appendingPathComponent("\(base)_mm.stl").path
            do {
                try rescaler(path, dst, unit.scaleToMM)
                importPath = dst
            } catch {
                importRefusal = ImportRefusal(fileName: prompt.fileName, diagnostics: nil,
                                              rawMessage: "\(error)")
                return false
            }
        }
        return importFile(atPath: importPath, displayName: prompt.fileName,
                          diagnostics: original)
    }

    /// Abandon the unit question without importing.
    public func cancelUnitPrompt() {
        pendingUnitPrompt = nil
        pendingUnitPath = nil
        pendingDiagnostics = nil
        uploadingTo = nil   // ★ Upload new version (decision 12): cancelled with its question
    }

    /// Dismiss the refusal sheet. The import sheet stays open so the user can
    /// pick a different file.
    public func dismissRefusal() {
        importRefusal = nil
        uploadingTo = nil   // ★ Upload new version (decision 12): a refused file makes no version
    }

    /// Import a picked model file at `path`. On success (a watertight mesh) it
    /// becomes `importedFile`; a non-watertight or unreadable file is rejected and
    /// the core diagnostic is surfaced in a toast (ROADMAP M7.3).
    ///
    /// Handoff 134: still the direct path for STEP, and the tail of the mesh
    /// flow once units are settled. A mesh reaching here has already been
    /// inspected, so the watertight guard below is now a backstop rather than
    /// the primary gate.
    /// - Parameter diagnostics: the inspection already performed on this file by
    ///   `pickedFile`, so the mesh is not parsed a second time. Nil re-inspects
    ///   (the direct/STEP path).
    /// - Returns: true if the file was accepted.
    @discardableResult
    public func importFile(atPath path: String, displayName: String? = nil,
                           diagnostics: PartDiagnostics? = nil) -> Bool {
        defer { if importedFile == nil { uploadingTo = nil } }   // ★ Upload new version (decision 12): a failed read makes no version
        let name = displayName ?? (path as NSString).lastPathComponent
        let mesh: ImportedMesh
        do {
            mesh = try importer(path)
        } catch {
            // Hard failure from the core (unreadable / unparseable / STEP without
            // OCCT): surface its diagnostic verbatim.
            importedFile = nil
            importedMesh = nil
            importRepairNote = nil
            toast = "\(name): \(error)"
            return false
        }
        guard mesh.watertight else {
            // Parses but is open / non-manifold — the core cannot optimize it.
            importedFile = nil
            importedMesh = nil
            importRepairNote = nil
            toast = "“\(name)” isn’t watertight (open or non-manifold surface). "
                  + "TopOpt needs a closed solid — repair the mesh and re-import."
            return false
        }
        importedFile = ImportedFile(name: name, path: path,
                                    triangleCount: mesh.triangleCount,
                                    faceCount: mesh.faceCount,
                                    watertight: mesh.watertight,
                                    pseudoFaces: mesh.pseudoFaces)
        importedMesh = mesh
        // Say what was repaired, if anything. Best-effort: a failure here must
        // not fail an otherwise-good import.
        importRepairNote = (diagnostics ?? (try? inspector(path)))
            .flatMap { ImportRepairNote.text(for: $0) }
        if uploadingTo != nil { finishUpload() }   // ★ Upload new version (decision 12): the file is in — make the version
        return true
    }

    // MARK: - Library: Upload new version (his ask 2026-11-11, DATA-MODEL.md decision 12)

    /// The part a picked file is being read for (a mesh asks what its numbers mean first); nil when none.
    @Published public internal(set) var uploadingTo: UUID?

    /// "Upload new version" on a part: read the picked file the way New part does (a STEP straight away; a mesh is checked
    /// and asks its units), then make the part's next version from its newest (`finishUpload`).
    public func uploadNewVersion(part: UUID, path: String, displayName: String) {
        uploadingTo = part
        pickedFile(atPath: path, displayName: displayName)
        if importRefusal != nil { uploadingTo = nil }   // refused: the refusal sheet says why
    }

    /// The file is in: the part's next version is a draft from its newest, on the new model, every face matched again
    /// (`FaceMatch`, `NewModelVersion.draft`), filed in the same part; it opens, and one line says how the faces went.
    func finishUpload() {
        guard let partID = uploadingTo else { return }
        uploadingTo = nil
        defer { importedFile = nil; importedMesh = nil; importRepairNote = nil }   // New part's sheet starts empty again
        guard let file = importedFile, let mesh = importedMesh, let part = library.part(partID),
              let from = part.newestMainLine ?? part.versions.max(by: { $0.number < $1.number }),
              let parent = store.snapshot(id: from.folderID)
        else { toast = "Couldn\u{2019}t make the new version."; return }
        guard let old = try? importer(store.modelPath(id: parent.id, fileName: parent.modelFileName)) else {
            toast = "Couldn\u{2019}t read v\(from.number)\u{2019}s model."; return
        }
        guard let hash = LibraryGrouping.sha256(fileAt: URL(fileURLWithPath: file.path)) else {
            toast = "Couldn\u{2019}t read \(file.name)."; return
        }
        // the stored model's extension follows the working file's content, as `ProjectModel.snapshot` names it
        let ext = (file.path as NSString).pathExtension.lowercased()
        let d = NewModelVersion.draft(from: parent, id: UUID(), savedAt: now(),
                                      modelFileName: ext.isEmpty ? "model" : "model.\(ext)", originalFileName: file.name,
                                      modelHash: hash, match: FaceMatch.between(old: old, new: mesh))
        do { try store.save(d, modelSource: URL(fileURLWithPath: file.path)) } catch {
            toast = "Couldn\u{2019}t save the new version: \(error.localizedDescription)"; return
        }
        library.addModel(hash: hash, to: part.id)
        library.noteParent(parent.id, of: d.id)   // numbered from the newest (v7 → v8)
        let recent = ProjectDuplication.recent(for: d)
        recentProjects.insert(recent, at: 0)
        library.refresh()
        let number = library.version(d.id).map { "v\($0.number)" } ?? "The new version"
        open(recent)
        toast = NewModelVersion.doneLine(version: number, lost: d.newModel?.lostGroups.count ?? 0,
                                         flexibleLost: d.lattice?.flexible?.newModel?.lostCount ?? 0)   // ★ #362: Flexible's own
    }

    /// Whether Continue is enabled: a watertight file is imported and a material
    /// for the current process is selected.
    public var canContinue: Bool {
        importedFile != nil && selectedMaterial != nil
    }

    /// Confirm the import sheet: record a recent project and enter the workspace.
    /// No-op (with a nudge toast) if `canContinue` is false.
    public func continueToWorkspace() {
        guard let file = importedFile, let material = selectedMaterial else {
            toast = "Import a model and choose a material to continue."
            return
        }
        let name = projectDisplayName(from: file.name)
        let recent = RecentProject(name: name, materialName: material, process: process)
        // Build the project's live working state and key it by the recent's id so
        // returning to it from Home restores the full setup (M7.x-persist-a).
        // Unlocked so the auto-presented creation sheet is editable once; it locks on
        // dismiss (closePrintParams), fixing the parameters for the project's life.
        let pm = ProjectModel(id: recent.id, name: name, material: material,
                              process: process, importedFile: file, importedMesh: importedMesh,
                              paramsLocked: false)
        pm.minimizePlastic = minimizePlastic
        pm.quality = quality
        AppSettings.shared.apply(to: &pm.force)   // ★ B5 (Q12): the new part starts from the app's default margin
        if importUnit != .millimetres { pm.force.setPlaceUnit(importUnit) }   // ★ release 30: the wizard starts in its unit
        projectsById[recent.id] = pm
        project = pm
        recentProjects.insert(recent, at: 0)
        generateThumbnail(for: recent.id, mesh: pm.viewerMesh)
        observeRun(pm)
        projectName = name
        importSheetPresented = false
        screen = .workspace
        persist(pm)   // copy the model into the store + write the initial snapshot (persist-b)
        if library.importTargetProject != nil { library.refresh() }   // ★ B1 (note 9): filed in its project the moment it exists
        // M7.params (b): a freshly imported model prompts for its print parameters as
        // it enters the workspace. The sheet auto-presents over the new workspace
        // (project is set, so `openPrintParams` presents); Done/scrim persist it.
        openPrintParams()
    }

    /// Flexible (PR #362) H52: copy a project's setup (no results) into a new Library entry, beside the original (ProjectDuplication).
    @discardableResult public func duplicateProject(id: UUID) -> RecentProject? {   // Flexible (PR #362) H52
        if screen == .workspace, project?.id == id { persistCurrentProject() }   // Flexible (PR #362) H52: Save as new carries the live edits; from Home the original is not re-saved
        guard let src = recentProjects.first(where: { $0.id == id }),   // Flexible (PR #362) H52
              let copy = try? store.duplicate(id: id, name: ProjectDuplication.copyName(of: src.name, existing: recentProjects.map(\.name)), now: now())   // Flexible (PR #362) H52
        else { toast = "Couldn’t duplicate this project."; return nil }   // Flexible (PR #362) H52
        let recent = ProjectDuplication.recent(for: copy)   // Flexible (PR #362) H52
        recentProjects.insert(recent, at: (recentProjects.firstIndex { $0.id == id } ?? -1) + 1)   // Flexible (PR #362) H52
        thumbnails[recent.id] = thumbnails[id]   // Flexible (PR #362) H52
        return recent   // Flexible (PR #362) H52
    }   // Flexible (PR #362) H52

    // MARK: - Deletion

    /// Delete a project from Home (Library card menu). Cancels any in-flight run,
    /// drops all in-memory state (the live model, its thumbnail, run observation and
    /// running flag), removes it from the recents grid, and erases its on-disk folder
    /// — the JSON snapshot, the copied model file, AND the persisted optimize results
    /// (`ProjectStore.delete` removes the whole project directory). If the project
    /// being deleted is the one currently open, returns to Home first. Safe for an id
    /// that was never loaded this launch (only the on-disk folder + recents entry).
    public func deleteProject(id: UUID) {
        // ★ round 3 ruling (c): an unreadable project's file is never modified or deleted — Home
        // offers no delete on it; this refuses one anyway.
        guard !unreadableProjects.contains(where: { $0.id == id }) else { return }
        if let pm = projectsById[id] { pm.run.cancel() }
        runCancellables[id]?.cancel()
        runCancellables[id] = nil
        runningIDs.remove(id)
        if project?.id == id {
            project = nil
            projectName = ""
            printParamsSheetPresented = false
            screen = .home
        }
        projectsById[id] = nil
        thumbnails[id] = nil
        recentProjects.removeAll { $0.id == id }
        store.delete(id: id)
        // ★ AND AGAIN BEHIND ANY WRITE STILL QUEUED (round 3 review, 2026-10-01): the background
        // writes check `holdsProject` first, and this serial-queue delete removes anything one of
        // them managed between that check and its write — a deleted project never comes back.
        let s = store
        Self.resultsQueue.async { s.delete(id: id) }
        library.refresh()   // Library: the version's entry goes with its folder
    }

    // MARK: - Recents / navigation

    /// Open a recent project into the workspace. Its live state this launch is
    /// restored intact; otherwise it is rebuilt from disk (re-importing the copied
    /// model); a recent with neither opens an empty workspace for its material.
    public func open(_ recent: RecentProject) {
        VersionViewOpen.shared.opened(recent.id)   // ★ notes28 (3): its page opens as he left it, once (VersionViewState.swift)
        projectName = recent.name
        process = recent.process
        // A preset selection belongs to the sheet session of the project it was chosen
        // in; a different project starts at the generic "Presets" label.
        selectedPresetID = nil
        selectMaterial(recent.materialName)
        if let pm = projectsById[recent.id] {
            project = pm
        } else if let restored = restoreFromDisk(recent) {
            projectsById[recent.id] = restored
            project = restored
            // Q2 (project-store-sidecars): a pre-sidecar save reopens with groups
            // whose painted faces the re-import doesn't carry. Say so now, naming
            // them, instead of a raw out-of-range at RUN SIM.
            if let warning = restored.restoreWarning { toast = warning }
        } else {
            project = ProjectModel(id: recent.id, name: recent.name,
                                   material: recent.materialName, process: recent.process,
                                   importedFile: nil, importedMesh: nil)
            projectsById[recent.id] = project
        }
        generateThumbnail(for: recent.id, mesh: project?.viewerMesh)
        if let pm = projectsById[recent.id] { observeRun(pm) }
        screen = .workspace
    }

    /// Return to Home from the workspace, saving the project's current state first.
    /// Also dismisses the print-parameters sheet if it was up (the workspace back
    /// affordance is behind the sheet's scrim in normal use, but keep the invariant
    /// that the sheet never outlives the workspace).
    public func backHome() {
        if printParamsSheetPresented { closePrintParams() }
        persistCurrentProject()
        // Library (B3): a version whose edits went to its draft reopens as it ran
        if let p = project, libraryDrafts[p.id] != nil { forgetLiveVersion(p.id) }
        screen = .home
        LatticeSampleKeep.shared.forget()   // ★ notes25 (his 11-23): the part closed — its groups' kept samples go
        library.refresh()   // Library: file what changed (a new version, a new part)
        if let p = project { library.comeBack(from: p.id) }   // ★ B1 (note 8): back to the part's project folder
    }

    // MARK: - Library (B3): drafts

    /// The draft made this session for a version, if any.
    func libraryDraft(of version: UUID) -> UUID? { libraryDrafts[version] }

    /// Write `live` (a version's edited settings) into that version's draft — the one made this session,
    /// else a new folder (the model and its sidecars copied from the version's folder, no results).
    /// ★ his iPad notes 11-23: `fresh` — always a new folder (a new version), never the draft linked to this one, and no link.
    @discardableResult
    func writeLibraryDraft(of project: ProjectModel, live: ProjectSnapshot, fresh: Bool = false) -> RecentProject? {
        var d = live
        d.id = fresh ? UUID() : (VersionDraftLinks.usable(libraryDrafts[project.id], store) ?? UUID())
        d.optimized = nil
        d.savedAt = now()
        let model = project.modelSourceURL ?? URL(fileURLWithPath: store.modelPath(id: project.id, fileName: live.modelFileName))
        do { try store.save(d, modelSource: model) } catch {
            toast = "Couldn’t save the draft: \(error.localizedDescription)"
            return nil
        }
        if !fresh { libraryDrafts[project.id] = d.id }
        library.noteParent(project.id, of: d.id)   // numbered from this version (his decision 11: v4 → v4.1)
        let recent = ProjectDuplication.recent(for: d)
        if let i = recentProjects.firstIndex(where: { $0.id == d.id }) { recentProjects[i] = recent }
        else { recentProjects.insert(recent, at: (recentProjects.firstIndex { $0.id == project.id } ?? -1) + 1) }
        if thumbnails[d.id] == nil { thumbnails[d.id] = thumbnails[project.id] }
        return recent
    }

    /// ★ his iPad notes 11-23: the live `project` becomes the version in `folder` (just written, VersionMoves.swift): its model
    /// read from that folder, its live copy and run watch filed under it. The version it was reopens from its own folder.
    func moveLive(_ project: ProjectModel, to folder: UUID, modelFileName: String) {
        let old = project.id
        guard old != folder else { return }
        project.becomeVersion(folder, modelPath: store.modelPath(id: folder, fileName: modelFileName))
        projectsById[old] = nil
        projectsById[folder] = project
        if let c = runCancellables.removeValue(forKey: old) { runCancellables[folder] = c }
        if thumbnails[folder] == nil, let t = thumbnails[old] { thumbnails[folder] = t }
        if libraryDrafts[old] != nil { libraryDrafts[old] = nil }
    }

    /// Drop a version's live copy, so it next opens from its folder (as it ran).
    func forgetLiveVersion(_ id: UUID) {
        guard !runningIDs.contains(id) else { return }
        projectsById[id] = nil
        runCancellables[id]?.cancel()
        runCancellables[id] = nil
    }


    // MARK: - Cold-launch remote re-attach (handoff 119)

    /// The banner copy for a pending re-attach: names the age and the worker (and the
    /// project, when known). Pure + static so it is unit-tested without a view or the
    /// wall clock. Example: "A run for Bracket, started about 7 hours ago, may still
    /// be running on 10.0.0.4. Re-attach to follow it and get the result."
    public static func reattachBannerText(for job: PersistedRemoteJob, now: Date = Date()) -> String {
        let subject = job.projectName.map { "A run for “\($0)”" } ?? "A remote run"
        let age = job.submittedAt.map { ", started \(relativeAge(now.timeIntervalSince($0)))," } ?? ""
        return "\(subject)\(age) may still be running on \(job.host). "
             + "Re-attach to follow it and get the result."
    }

    /// A coarse, locale-independent age phrase (so the banner copy is deterministic in
    /// tests). "just now" / "N min ago" / "about N hour(s) ago" / "about N day(s) ago".
    static func relativeAge(_ seconds: TimeInterval) -> String {
        let s = Swift.max(0, seconds)
        if s < 60 { return "just now" }
        let minutes = Int(s / 60)
        if minutes < 60 { return "\(minutes) min ago" }
        let hours = Int(s / 3600)
        if hours < 24 { return "about \(hours) hour\(hours == 1 ? "" : "s") ago" }
        let days = Int(s / 86_400)
        return "about \(days) day\(days == 1 ? "" : "s") ago"
    }

    /// Re-attach to the pending remote job: reopen the project it belonged to and
    /// stream the worker's existing job (`remoteReattachRunner`) into that project's
    /// run. A still-running job resumes live; a job that COMPLETED while the app was
    /// gone has its full outcome replayed and lands on results; a dead/unknown job
    /// fails with the honest 101 worker-unreachable message. The persisted record is
    /// NOT cleared here — only a worker-terminal resolution (inside `RemoteRun`) or an
    /// explicit Dismiss clears it, so a failed re-attach can be retried next launch.
    public func reattach() {
        guard let job = pendingReattach else { return }
        reattach(job)
    }

    /// Re-attach to ONE specific outstanding job (handoff 121: the list may hold
    /// several). Spends just that job's banner entry, leaving any others.
    public func reattach(_ job: PersistedRemoteJob) {
        pendingReattachJobs.removeAll { $0.jobID == job.jobID }
        // Reopen the owning project so the stream lands in the normal workspace →
        // results flow. If it can't be resolved (no id, or it was deleted) there is
        // nowhere to host the result: say so honestly and leave the record for a
        // Dismiss (never silently drop it).
        guard let recent = job.projectID.flatMap({ id in recentProjects.first { $0.id == id } }) else {
            toast = "Couldn’t reopen the project for the run on \(job.host) — it may have been deleted."
            return
        }
        open(recent)
        guard let project else {
            toast = "Couldn’t reopen the project for the run on \(job.host)."
            return
        }
        let config = RemoteRunnerConfig(host: job.host, port: job.port,
                                        expectedFingerprint: job.fingerprint)
        project.run.runner = reattachRunnerFactory?(config, job.jobID)
            ?? RunModel.remoteReattachRunner(config, jobID: job.jobID, defaults: remoteJobDefaults)
        // A re-attach is a REMOTE run — RemoteRun owns its liveness, so it must not arm
        // the local setup-stall watchdog (handoff 129).
        // The persisted record names the host this job is on, so a re-attached run
        // still says WHICH machine solved it (bar AJ5) rather than "a Mac worker".
        project.run.start(reattachRequest(for: job, project: project), remote: true,
                          workerName: job.host, reattached: true)
        // Anchor the elapsed clock to when the run BEGAN, not to this moment (handoff
        // 134): a re-attached run is not a new run, and a readout that restarts at
        // 0:00 understates a solve that has been going since last night exactly as
        // badly as a `now()`-derived summary overstates one.
        if let began = job.submittedAt { project.run.anchorElapsed(to: began) }
    }

    /// Dismiss the re-attach offer (back-compat single-banner path). Clears the
    /// persisted record(s) even after `reattach()` already spent the visible banner —
    /// the pre-121 contract was "Dismiss is the only user clear" and it always cleared.
    public func dismissReattach() {
        dismissAllReattach()
    }

    /// Dismiss ONE re-attach offer: the user's action removes just that job's
    /// persisted record (handoff 119 / the 101 rule that a client-side path never
    /// destroys the Mac's job — only the user does). Other outstanding jobs survive.
    public func dismissReattach(_ job: PersistedRemoteJob) {
        RemoteJobStore.remove(jobID: job.jobID, defaults: remoteJobDefaults)
        pendingReattachJobs.removeAll { $0.jobID == job.jobID }
    }

    /// Dismiss every outstanding re-attach offer at once (the list's "Dismiss all").
    public func dismissAllReattach() {
        // ★ his notes 11-23: only the banner's own (Optimize) records; a Lattice job's record stays until its result is saved
        let lattice = RemoteJobStore.loadAll(defaults: remoteJobDefaults).filter(\.isLatticeJob)
        RemoteJobStore.clear(defaults: remoteJobDefaults)
        for j in lattice { RemoteJobStore.save(j, defaults: remoteJobDefaults) }
        pendingReattachJobs = []
    }

    /// Ask the worker to move a still-QUEUED job to the front of its queue (handoff
    /// 121, requirement 6): a quick Balanced check shouldn't wait behind an 8-hour
    /// Fine run. Best-effort and fire-and-forget — the worker no-ops if the job is
    /// already running (a running job is never preempted). A network failure is
    /// silent (the record stays; the user can retry).
    public func moveReattachJobToFront(_ job: PersistedRemoteJob) {
        guard let url = URL(string: "http://\(job.host):\(job.port)/jobs/\(job.jobID)/front")
        else { return }
        var req = URLRequest(url: url)
        req.httpMethod = "POST"
        req.timeoutInterval = 8
        URLSession.shared.dataTask(with: req) { [weak self] _, _, _ in
            Task { @MainActor in self?.toast = "Asked the Mac to run “\(job.projectName ?? "this job")” next." }
        }.resume()
    }

    /// The request the re-attach run starts with. `remoteReattachRunner` skips submit,
    /// so the request's optimization inputs are unused for streaming — but it still
    /// carries the project id/name so a re-save keeps the record's routing metadata.
    /// Prefer the project's real request; fall back to a minimal carrier.
    private func reattachRequest(for job: PersistedRemoteJob, project: ProjectModel) -> RunRequest {
        if let real = makeRunRequest() { return real }
        return RunRequest(modelPath: project.importedFile?.path ?? "",
                          material: project.material,
                          materialsPath: materialsPath ?? "", rulesPath: rulesPath ?? "",
                          resolution: project.quality.resolution,
                          projectName: job.projectName ?? project.name,
                          projectID: job.projectID ?? project.id)
    }

    // MARK: - Persistence (M7.x-persist-b)

    /// Write the current project's latest state to disk. Called on leaving the
    /// workspace and from the app's scene-phase → background hook, so edits survive
    /// relaunch even without navigating Home. No-op if there is no persistable
    /// project (e.g. an empty/legacy one with no model).
    public func persistCurrentProject() {
        guard let project else { return }
        // ★ his iPad notes 11-23: an edit on a version with a result is the next version's (VersionMoves.swift)
        moveToNextVersionIfEdited(project, baseline: VersionEditWatch.shared.baseline(for: project))
        persist(project)
    }

    /// Save one project (copy its model into the store on first save, write the
    /// snapshot) and refresh its recents entry. Failures are surfaced as a toast but
    /// never crash the flow.
    private func persist(_ project: ProjectModel) {
        guard var snapshot = project.snapshot(savedAt: now()) else { return }
        // ★ Library (B3): a version's settings never change after it ran. Once he has grouped, an edit
        // to a version with results is written to its DRAFT; the version's own folder is left as it ran.
        if library.makesNextVersion(of: project.id), !runningIDs.contains(project.id),
           let ran = store.snapshot(id: project.id), !LibrarySettings.same(ran, snapshot) {
            if writeLibraryDraft(of: project, live: snapshot) != nil { library.refresh() }
            return
        }
        // THE `optimized` FLAG DESCRIBES THE DURABLE RECORD, NOT THE LIVE SESSION
        // (task 2026-08-03-variant-entry-gating-and-retention, bar AJ1, second half).
        //
        // `ProjectModel.snapshot` derives it from `hasResults`, which is false for
        // every moment the live run has no outcome — while a run is in flight, and
        // after a run that failed. Any save in that window (Home, or the app going
        // to the background) used to write `optimized: false` OVER a project whose
        // results.plist was still sitting on disk, and `restoreFromDisk` only reads
        // that file when the flag is true. The results survived; the flag orphaned
        // them, permanently and silently. So: the flag is never downgraded while a
        // results blob exists. Only an explicit replacement (a run that produced new
        // results, which rewrites the blob) or deleting the project changes it.
        if snapshot.optimized != true, store.hasPersistedResults(id: project.id) {
            snapshot.optimized = true
        }
        do {
            try store.save(snapshot, modelSource: project.modelSourceURL)
        } catch {
            toast = "Couldn’t save “\(project.name)”: \(error.localizedDescription)"
        }
        // Once a project has results, reflect it in its Library card ("Optimized")
        // and persist the full outcome (variants + playback keyframes) so it
        // survives an app relaunch (persist-c). Encode + write off the main thread.
        if project.hasResults, let outcome = project.run.outcome {
            if let idx = recentProjects.firstIndex(where: { $0.id == project.id }),
               !recentProjects[idx].optimized {
                recentProjects[idx].optimized = true
            }
            writeResults(outcome, other: project.run.otherOutcome, id: project.id)   // ★ notes 11-23: the same write, inside background time (AppModel+Results) · ★ notes25: the other stage's beside it
            // The RE-LATTICE artifacts, beside the results they describe (task
            // 2026-08-02-lattice-a-variant): the exact job document submitted and
            // that run's design.bin. Written together, cleared together — a
            // design belonging to a different run than these results must never
            // be latticeable against them.
            if let art = project.relatticeArtifacts {
                let id = project.id
                let s = store
                Self.resultsQueue.async {
                    try? s.saveRelatticeArtifacts(jobJSON: art.jobJSON,
                                                  designBin: art.designBin, id: id)
                }
            } else {
                store.clearRelatticeArtifacts(id: project.id)
            }
        }
    }

    /// ★ his notes 11-23: a result's file, encoded and written off the main thread inside background time that ends when it
    /// has landed (`landed` then); `persist` and a finished run's save (AppModel+Results) both write through it.
    /// ★ notes25: `other` — the version's result of the other stage (RunModel.otherOutcome), written beside it in the same
    /// background time, or its file removed when there is none.
    func writeResults(_ outcome: OptimizeOutcome, other: OptimizeOutcome? = nil, id resultsID: UUID,
                      landed: @escaping () -> Void = {}) {
        let token = backgroundTime.begin("app.topopt.save-result")
        let dto = OutcomeCodec.dto(from: outcome)
        let otherDTO = other.map(OutcomeCodec.dto(from:))
        let url = store.resultsURL(id: resultsID), otherURL = store.otherResultsURL(id: resultsID)
        let resultsStore = store
        let reports = [outcome.reportJSON, other?.reportJSON], inputsDir = store.organicInputsDir(id: resultsID)   // ★ notes28 (a)
        Self.resultsQueue.async { [weak self] in
            defer { DispatchQueue.main.async { landed(); self?.backgroundTime.end(token) } }
            // ★ only into a project that still exists: a write queued before a delete must
            // never recreate its folder without project.json (round 3 review, 2026-10-01)
            guard resultsStore.holdsProject(id: resultsID),
                  let data = try? OutcomeCodec.encode(dto) else { return }
            try? data.write(to: url, options: .atomic)
            // ★ notes28 (4c): the print file this result was made as, kept beside it (Results' Export hands it out)
            PrintFileKeep.keep(projectID: resultsID, outcomes: [outcome, other], store: resultsStore)
            if let otherDTO {
                if let more = try? OutcomeCodec.encode(otherDTO) { try? more.write(to: otherURL, options: .atomic) }
            } else {
                try? FileManager.default.removeItem(at: otherURL)
            }
            // ★ notes28 (a): the Organic inputs that made its print file, beside it (Check strength stands that same lattice)
            OrganicResultInputs.keep(reports: reports, dir: inputsDir)
        }
    }

    /// Rebuild a project from its on-disk snapshot, re-importing the copied model.
    /// Returns nil if there is no snapshot or the re-import fails (the caller falls
    /// back to an empty workspace).
    func restoreFromDisk(_ recent: RecentProject) -> ProjectModel? {   // ★ notes 11-23: internal (AppModel+Results)
        guard let snap = store.snapshot(id: recent.id) else { return nil }
        let path = store.modelPath(id: snap.id, fileName: snap.modelFileName)
        guard let mesh = try? importer(path) else { return nil }
        // `pseudoFaces` is re-derived from the re-import rather than persisted:
        // it is a property of the FILE, so the reopened project must say the same
        // thing the original import said (handoff 134 — without this a reopened
        // STL project would claim its faces came from a B-rep).
        let file = ImportedFile(name: snap.originalFileName, path: path,
                                triangleCount: mesh.triangleCount, faceCount: mesh.faceCount,
                                watertight: mesh.watertight, pseudoFaces: mesh.pseudoFaces)
        let pm = ProjectModel(restoring: snap, importedFile: file, importedMesh: mesh)
        // persist-c: if this project had results, load them (variants + playback)
        // off-main and drop them into the idle run so results reopen instantly.
        if snap.optimized == true {
            resultRanWith[snap.id] = snap   // ★ notes 11-23: what its saved result ran with (the Lattice button's Approved)
            let url = store.resultsURL(id: snap.id), otherURL = store.otherResultsURL(id: snap.id)   // ★ notes25
            let artifacts = store.loadRelatticeArtifacts(id: snap.id)
            Self.resultsQueue.async {
                guard let data = try? Data(contentsOf: url),
                      let outcome = try? OutcomeCodec.decode(data) else { return }
                let other = (try? Data(contentsOf: otherURL)).flatMap { try? OutcomeCodec.decode($0) }   // ★ notes25: the other stage's
                DispatchQueue.main.async {
                    if let other { pm.run.restoreOtherOutcome(other) }   // ★ notes25 (first: one settled look as it lands)
                    pm.run.restoreOutcome(outcome)
                    // Restored together with the results, so a reopened project
                    // can lattice its variants exactly as the live one could —
                    // and, when they did not survive, honestly cannot.
                    pm.run.restoreArtifacts(artifacts)
                }
            }
        }
        return pm
    }

    // MARK: - internals

    /// Turn a file name into a project title: drop the extension and swap common
    /// separators for spaces (e.g. `Wall_Bracket_v4.step` → "Wall Bracket v4").
    private func projectDisplayName(from fileName: String) -> String {
        let base = (fileName as NSString).deletingPathExtension
        let spaced = base.replacingOccurrences(of: "_", with: " ")
                         .replacingOccurrences(of: "-", with: " ")
        let trimmed = spaced.trimmingCharacters(in: .whitespaces)
        return trimmed.isEmpty ? base : trimmed
    }

    // MARK: - test support (handoff 119)

    /// Preload a live project + its recents entry so a re-attach test can resolve the
    /// project WITHOUT disk IO and drive its run synchronously (the project's injected
    /// RunModel uses a synchronous scheduler). Internal; never used by production.
    func testSeedLiveProject(_ pm: ProjectModel, recent: RecentProject) {
        projectsById[pm.id] = pm
        if !recentProjects.contains(where: { $0.id == recent.id }) {
            recentProjects.insert(recent, at: 0)
        }
        observeRun(pm)
    }
}
