// ProjectModel.swift — the per-project working state (M7.x-persist-a).
//
// Before this, the workspace's entire setup — the render mesh, the face-selection
// groups (SelectionModel), the force/gravity load case (ForceModel), and the run —
// lived as `@State`/`@StateObject` INSIDE `WorkspacePlaceholder`, so SwiftUI
// destroyed all of it whenever the view left the hierarchy (navigate Home, open a
// recent). That was silent data loss in a multi-screen flow.
//
// ProjectModel hoists that state into a reference type OWNED BY AppModel
// (`AppModel.project` + `projectsById`), so it survives navigation for the life of
// the launch: leaving the workspace and returning to the same project restores the
// gravity vector, groups, roles, directions, and weights exactly. The workspace
// binds to this instead of owning `@State` (its call sites are unchanged — it
// forwards `selection`/`force`/`viewerMesh`/`run` to here via computed properties).
//
// Cross-LAUNCH persistence (Codable to disk + real recents + copying the imported
// model into app storage) is the separate M7.x-persist-b follow-up; this task is
// in-memory-across-navigation only. Nothing here is `Codable` yet.

import Foundation
import Combine
import simd
import TopOptKit

@MainActor
public final class ProjectModel: ObservableObject {
    /// ★★ THE PREVIEW'S PLACED CELLS, in the job's wire form (2026-09-18: "Send the
    /// cell list to core"). Written by the workspace after every octree bake, read by
    /// both run paths into `LatticeSpec.steppedCells`. TRANSIENT — never persisted:
    /// it is derived from the bake, and a stale list on disk would send a run a plan
    /// the preview no longer shows. Empty ⇒ the legacy one-cell-per-region Stepped.
    public var latticePreviewSteppedCells: [LatticeSteppedCellWire] = []
    /// ★ Why the bake's plan could not go (2026-10-08, the slot origin), checked against the
    /// scene's regions as the bake hands them over; the job re-checks against its own.
    public var latticePreviewPlanWithheld: LatticeSteppedCellWire.PlanWithheld? = nil
    /// Stable identity, shared with the project's `RecentProject.id` so
    /// `AppModel.open(_:)` can restore this exact instance from the recents grid.
    /// ★ his iPad notes 11-23: set again only when the live version moves to the next one (`becomeVersion`, VersionMoves.swift).
    public internal(set) var id: UUID
    /// Display name — editable (tap the title to rename). Identity is `id`.
    @Published public var name: String
    /// Chosen material — editable within the project's process/category.
    @Published public var material: String
    public let process: ProcessKind
    /// The imported file (nil for a legacy recent with no in-memory model yet).
    /// ★ his iPad notes 11-23: re-pointed at the new version's copy when the live version moves (`becomeVersion`).
    public internal(set) var importedFile: ImportedFile?
    public let importedMesh: ImportedMesh?

    /// Task project-store-sidecars (Q2): set by the `restoring:` init when the
    /// re-imported model does not carry face ids the restored selection groups
    /// reference — the fingerprint of a project saved before the store copied the
    /// face-overrides sidecar. Names the affected groups and how to recover;
    /// `AppModel.open` surfaces it. Nil when every group resolves (every project
    /// saved by the fixed store).
    public private(set) var restoreWarning: String?

    /// The working state that used to live in WorkspacePlaceholder. `@Published`
    /// value types: the workspace mutates them in place (via computed forwarders),
    /// which republishes and re-renders exactly as the old `@State` did.
    @Published public var selection = SelectionModel() {
        // ★ his iPad 2026-10-27 ("I tried unselecting and reselecting and it didn't work"): a deleted auto keep-clear
        // (or one turned into a moved primitive) was remembered for the FACE forever, so taking the hole out of every
        // group and picking it again never brought its keep-clear back. Leaving every group now forgets it.
        didSet { forgetClearanceSuppressionsOutsideGroups() }
    }

    /// ★ His "Auto keep clear" switch for a group (2026-10-27). ON also forgets every "deleted" mark on the group's own
    /// faces, so each of its holes clears again — the one-tap way back.
    public func setAutoKeepClear(_ g: SelectionGroup, on: Bool) {
        force.setAutoKeepClear(g.id, on)
        if on {
            for f in keepClearFaces(g) where force.isClearanceFaceSuppressed(f, in: g.id) { force.unsuppressClearanceFace(f, in: g.id) }
            persistClearances()
        }
        objectWillChange.send()
    }

    /// ★ His iPad 2026-10-28 (holes with no keep-clear, third report): EVERY face a group holds — its plain faces, then the
    /// faces its regions cover (a hole isolated or cut on the Surface stage is held as a region, and the keep-clear rules
    /// read only `g.faces`, so such a hole never got one). The ONE list the keep-clear rules, rows, volumes and run read.
    /// ★ ONLY WHOLE FACES: a CUT piece is part of a face, and a keep-clear sent for its face would clear the whole CAD face
    /// (EditFacesStageTests). A piece goes by its region instead (`keepClearPieces`, E4 (j)). A union or isolate of whole
    /// faces (a hole among them) counts here.
    public func keepClearFaces(_ g: SelectionGroup) -> [FaceID] {
        guard !g.regionIDs.isEmpty, let mesh = viewerMesh else { return g.faces }
        var whole: Set<FaceID> = []
        for r in surfaceEffectiveRegions(of: g) {
            for leaf in faceRegions.resolvedLeaves(r) {
                guard let region = faceRegions.region(leaf), !region.isCut else { continue }
                whole.formUnion(FaceRegionGeometry.members(of: region, in: mesh))
            }
        }
        let own = Set(g.faces)
        return g.faces + whole.filter { !own.contains($0) }.sorted()
    }

    /// ★ E4 (j), ruling 2026-11-07 19:55: the CUT pieces a group holds — what `keepClearFaces` leaves out. Core takes a
    /// Keep clear on a piece by its region now (`ClearanceSpec.piece`): its member faces' own Keep clear, clipped by its
    /// cuts, so a piece clears in front of itself and nowhere else. Each piece once, with its member faces (the viewer's);
    /// a piece the run would not send (no faces left — `runRegionIDs`) is left out.
    public func keepClearPieces(_ g: SelectionGroup) -> [(region: RegionID, faces: [FaceID])] {
        guard !g.regionIDs.isEmpty, let mesh = viewerMesh else { return [] }
        var out: [(region: RegionID, faces: [FaceID])] = []
        var seen: Set<RegionID> = []
        for r in surfaceEffectiveRegions(of: g) {
            for leaf in faceRegions.resolvedLeaves(r) where !seen.contains(leaf) {
                seen.insert(leaf)
                guard let region = faceRegions.region(leaf), region.isCut, !runRegionIDs([leaf]).isEmpty else { continue }
                let faces = FaceRegionGeometry.members(of: region, in: mesh).sorted()
                if !faces.isEmpty { out.append((region: leaf, faces: faces)) }
            }
        }
        return out
    }

    /// Drop every "auto keep-clear deleted" mark whose face its group no longer holds (and save the sidecar if any went):
    /// taking a hole out of a group and picking it again brings its keep-clear back. ★ 10-28: per GROUP — a hole deleted in
    /// one group never loses its keep-clear in another.
    func forgetClearanceSuppressionsOutsideGroups() {
        migrateLegacyClearanceSuppressions()
        var held: [UUID: Set<FaceID>] = [:]
        for g in selection.groups { held[g.id] = Set(keepClearFaces(g)) }
        if force.forgetSuppressions(held: held) { persistClearances() }
    }

    /// ★ His iPad 2026-10-28: an older project's per-face "deleted" marks (and an older sidecar's) are sorted into groups
    /// once the geometry is here. A mark stays only in a group that CONVERTED that hole into a movable primitive (a manual
    /// cylinder on the hole's own axis — keeping it there avoids two volumes for one hole); every other group's keep-clear
    /// on that hole comes back.
    func migrateLegacyClearanceSuppressions() {
        // both the geometry and the groups must be here (a project opens its mesh and its selection in either order)
        guard let mesh = viewerMesh, !selection.groups.isEmpty, !force.suppressedClearanceFaceList.isEmpty else { return }
        let groups = selection.groups
        force.migrateLegacySuppressions { f in
            guard let geo = mesh.faceGeometry(f) else { return [] }
            return groups.filter { g in
                keepClearFaces(g).contains(f) && force.manualPrimitives(for: g.id).contains { mp in
                    if geo.isCylinder {
                        // on this hole's axis AND within this hole's stretch of it (lined-up holes in two plates share an axis)
                        let e = simd_normalize(geo.axisDir), d = mp.center - geo.axisPoint, t = Float(simd_dot(d, e))
                        guard mp.kind == .bolt, abs(mp.radiusMM - geo.cylinderRadiusMM) < 0.05,
                              abs(abs(simd_dot(simd_normalize(mp.axis), e)) - 1) < 1e-3, simd_length(d - e * simd_dot(d, e)) < 0.05,
                              let span = mesh.faceAxialSpan(f, axisPoint: SIMD3<Float>(geo.axisPoint), axisDir: SIMD3<Float>(e))
                        else { return false }
                        return t >= span.lo - 0.5 && t <= span.hi + 0.5
                    }
                    return mp.kind == .face && geo.isPlane && abs(simd_dot(mp.center - geo.planeOrigin, simd_normalize(geo.planeNormal))) < 0.05
                }
            }.map(\.id)
        }
        persistClearances()
    }
    /// ★ HIDE / LOCK, PER GROUP (maintainer, 2026-08-18) — an ATTRIBUTE over the
    /// one `SelectionModel`, never a second group store. The groups themselves
    /// stay in `selection`; an entry whose group is gone is inert, and
    /// `removeGroup` calls `forget` so it cannot outlive its group.
    /// See `GroupViewState` for why hiding is session-scoped and locking is not.
    @Published public var groupView = GroupViewState()
    @Published public var force = ForceModel()
    @Published public var viewerMesh: ViewerMesh? {
        didSet { migrateLegacyClearanceSuppressions() }   // ★ 10-28: older per-face marks need the geometry to sort
    }

    /// ★ THE REGION LAYER (task 2026-08-14-face-regions §1) — the unions and the
    /// split cells over this part's faces. Default EMPTY: with no region edits the
    /// project emits exactly the job it emitted before this layer existed (bar R1).
    /// Persisted on the project as the DEFINITION (filter + add/remove + cut
    /// geometry), so a re-import re-evaluates it and reports what changed.
    @Published public var faceRegions = FaceRegionModel()

    /// The regions whose filter matches a different number of faces than it did
    /// when it was authored — computed on the import that follows a restore, and
    /// surfaced rather than absorbed (§3c). Empty when nothing drifted.
    @Published public private(set) var faceRegionDrift: [FaceRegionModel.Drift] = []

    /// Paint-mode overlay (handoff 2026-07-25): the triangle→painted-face map for the imported
    /// part, the escape when tap-selection over-selects. Nil for a project with no paintable mesh.
    /// `@Published` value type: a brush stroke mutates it in place (via `paintStroke`), which
    /// republishes AND arms the undo debounce — so a settled stroke folds into ONE round-6 undo
    /// step alongside the selection change it makes (see `EditSnapshot.paint`). A painted region
    /// becomes a pseudo-face with id ≥ `baseFaceCount`; downstream (highlight, picker, tagging,
    /// clearance, the run) sees it exactly as a segmenter-produced face — "painted == tapped".
    @Published public var paint: PaintModel?

    /// The M7.dom-app design-domain state: an optional design box (empty grow-room the
    /// optimizer may ADD material into, beyond the import) plus keep-out boxes. Default
    /// OFF (`box == nil`) → the run passes no box and behaves exactly as before.
    /// Persisted on the project; threaded to the core via `AppModel.makeRunRequest`.
    @Published public var designBox = DesignBoxModel() {
        // ★ his 12-13 ruling (28 b): the soft floor needs a design box — removing the box turns it off
        didSet { if !designBox.isActive, carve.softFloor { carve.softFloor = false } }
    }

    /// Lattice mode (handoff 2026-07-29-lattice-mode-ui): the mode toggle, topology, cell
    /// size, density range and region. Default OFF ⇒ no lattice block reaches the job, so
    /// the project produces exactly today's job (BAR U1). Persisted on the project and
    /// folded into the undo slice so every lattice edit is one undo step (BAR U4). Its
    /// controls are bounded at USE by the core-read `TopOptKit.LatticeLimits`, never here.
    @Published public var lattice = LatticeSettings()

    /// ★ His iPad note 11-10 (img08: "Auto/Manual on the Lattice page falls back to Auto every visit"): the page's
    /// [Auto │ Manual], kept with the part until Reset all. A view pick (Manual shows more rows; Auto still holds what they
    /// set), so it lives outside `lattice`: never an undo step, never a rebake, never a draft (`LibrarySettings.same`).
    @Published public var latticePageManual = false

    /// ★ Release 29 (the reviewer's 12-09 B): the notes seen on this version's results, kept in its project file (`snapshot`).
    /// Only this version's own count (`VersionNotesSeen.version` == `id`): after a move to the next version (`becomeVersion`),
    /// or in a copied file, nothing is seen yet. Not published: never a redraw, never an undo step.
    public var notesSeen: VersionNotesSeen?
    /// ★ #362 (12-11): the shape Send to Lattice sent to this version's Lattice stage (`ProjectSnapshot.sentShape`); nil: the
    /// stage works on the part as imported.
    @Published public var sentShape: SendToLatticeShape?

    /// The note `key` was seen on this version.
    public func hasSeenNote(_ key: String) -> Bool { notesSeen?.contains(key, in: id) ?? false }

    /// Mark `key` seen on this version. True the first time (the note is said), false once seen.
    @discardableResult
    public func markNoteSeen(_ key: String) -> Bool {
        guard !hasSeenNote(key) else { return false }
        let mine = notesSeen.flatMap { $0.version == id ? $0.keys : nil } ?? []
        notesSeen = VersionNotesSeen(version: id, keys: mine + [key])
        return true
    }

    /// THE ARTIFACTS A RE-LATTICE NEEDS (task 2026-08-02-lattice-a-variant): the
    /// EXACT job document that produced this project's current results, and that
    /// run's `design.bin` (each variant's own density field).
    ///
    /// WHY THEY ARE RETAINED RATHER THAN REBUILT. "Lattice this variant" has to
    /// certify under the load case the variant was OPTIMIZED under. The project's
    /// live state is not that: the user may have moved an anchor, retagged a
    /// face, or changed the resolution since the run. Re-deriving the job from
    /// the current state would produce a load case that merely looks similar,
    /// and a selector resolved against changed geometry silently tags nothing
    /// (the PR-261 failure). So the submitted document is kept verbatim, beside
    /// the results it produced, and the re-lattice job is that document with its
    /// mode swapped.
    ///
    /// nil when the run kept neither — a solve on this device (the bridge writes
    /// no job document and no design container) or a result restored from a blob
    /// written before this existed. The lattice page then says so rather than
    /// offering an action that would quietly do something else.
    ///
    /// THE STORAGE LIVES ON THE RUN (task 2026-08-03-variant-entry-gating-and-
    /// retention). It used to be its own `@Published` here, and the two could then
    /// disagree: a failed run restores the previous variants (bar AJ1) while a pair
    /// cleared independently on the project left those variants claiming to have
    /// kept no design. The pair describes ONE run's results, so it moves with them
    /// or not at all. This stays as the property every reader already uses.
    public var relatticeArtifacts: RelatticeArtifacts? {
        get { run.retainedArtifacts ?? run.otherArtifacts }   // ★ notes25: a Topology run's pair, beside a print file's result too
        set { run.restoreArtifacts(newValue) }
    }

    /// THE SECOND QUESTION (handoff 2026-08-01-build-direction-separation): which
    /// way is UP ON THE PLATE, as its own project setting rather than an inference
    /// from the gravity widget's "which way is down in service". Default = nothing
    /// declared ⇒ the core's documented gravity fallback ⇒ exactly the job this
    /// project produced before this setting existed.
    @Published public var buildOrientation = BuildOrientation()

    /// Cache for `orientationRanking`, keyed on the receipt bytes it was decoded
    /// from, so the view body does not re-parse the JSON on every redraw.
    private var orientationRankingCache: (Data, OrientationRanking?)?

    /// Round-6 item 4: the workspace undo/redo history over the edit slice (selection + force +
    /// design-box). Published so the header's Undo/Redo buttons enable/disable with `canUndo`/
    /// `canRedo`. Fed by a debounced auto-commit (`installUndoAutoCommit`) so a settled edit — a
    /// tap, a scrub, a handle drag, a painted stroke — folds into ONE step; driven by
    /// `performUndo`/`performRedo`. Depth 50 (see the handoff for the covered/uncovered scope).
    @Published public private(set) var undo = UndoHistory(depth: 50)
    /// The debounce that turns bursts of `objectWillChange` into one settled `commit`.
    private var undoAutoCommit: AnyCancellable?
    /// ★ B5: the post-edit hooks (`onFaceEdit`), in registration order, and the open face edit (`beginFaceEdit`).
    private var faceEditHooks: [(key: String, run: @MainActor (FaceEditEvent) -> Void)] = []
    private var faceEditDepth = 0
    private var faceEditBefore: FaceRegionModel?
    /// How long the edit slice must be quiet before it commits as an undo step. Long enough that a
    /// drag/scrub coalesces into one entry, short enough to feel immediate on a discrete tap.
    private static let undoSettleInterval: RunLoop.SchedulerTimeType.Stride = .milliseconds(400)

    /// "Minimize plastic": pursue material reduction (the variant ladder). On with
    /// no forces → self-weight removal; on with forces → removal under the forces;
    /// off with forces → one conservative force-adequate variant. Default on.
    /// ★ Stage 7 step 16 (his fork 2 pick b): the Plastic row is gone and every project opens as Topology Optimization, so
    /// this stays true; the run's request still reads it until step 18 builds the new job. (The true-loads report's
    /// Strengthen button still sets it false until step 18 replaces that button.)
    @Published public var minimizePlastic = true
    /// Release 26: "Generative" on the strengthen side. ★ Stage 7 step 16: the row is gone; nothing sets it, so it stays false.
    @Published public var generative = false
    /// ★ Release 27 item 2: Calm surface (Off / Manual), saved with the project.
    @Published public var calmSurface = CalmSurface()
    /// ★ Stage 7 step 16: the Setup page's Process, Starts to try, Member size, Round tube members, Full strength check and
    /// Exact shape, saved with the project.
    @Published public var carve = CarveSettings()
    /// ★ Stage 7 step 16: how this version was made before stage 7 (its file's Plastic and Generative), kept only while its
    /// results are the ones it ran with, so the Library keeps its label. Never shown, never sent.
    public var madeWithBeforeStage7: MadeWithBeforeStage7?
    /// ★ Stage 7 step 18 (his 12-08 versioning): the setup fingerprint this version's carve runs were made with; nil until
    /// one starts. A fingerprinted edit on a version with runs makes the next version (`moveToNextVersionIfCarveSetupChanged`).
    public var carveSetup: String?
    /// Optimize resolution / speed–quality tradeoff (Fast 64³ / Balanced 96³ /
    /// Fine 128³). Default Fast.
    @Published public var quality: RunQuality = .fast

    /// ★ RESTORE THE SURFACES THAT CAME FROM THE CAD, on export (task
    /// 2026-08-06-arm-projection-and-void-check, S1c). DEFAULT ON, matching
    /// core's own `output.project_cad_faces` default — the app never invents a
    /// second answer to this question, it only lets the user override the one
    /// core states.
    ///
    /// ON  — every exported vertex that came from a face of the imported CAD is
    ///       put back on the plane or cylinder the B-rep states, exactly. Bolt
    ///       bores come out the radius they were drawn at.
    /// OFF — the voxelised approximation is exported instead. That is what the
    ///       app shipped before, and it is measurably ~8% oversize.
    ///
    /// This exists so the same job can be run BOTH WAYS while the maintainer
    /// evaluates the new default; it is not a preference the app has an opinion
    /// about beyond agreeing with core.
    @Published public var projectCADFaces = true

    /// The M7.params print parameters (wall loops, top/bottom shell layers, infill %,
    /// pattern, layer height) — the user's override of the M5.1 recommended slicer
    /// settings. Seeded with FDM-sensible defaults; persisted on the project. The
    /// infill % is threaded through the bridge for the M7.infill-margin ladder
    /// knockdown (see `AppModel.makeRunRequest` → `RunRequest.infillPercent`).
    @Published public var printParams: PrintParams = .fdmDefault

    /// Whether the print parameters are LOCKED (M7.params lock-at-creation). Print
    /// parameters are chosen ONCE — on the sheet that auto-presents at import — and
    /// then fixed for the life of the project; to use different ones the user creates
    /// a new project. A freshly imported project starts UNLOCKED (the creation sheet
    /// is editable) and locks when that sheet is dismissed (`AppModel.closePrintParams`);
    /// a project restored from disk or reopened is already created, so it is locked.
    /// In-memory only — a restored project is always locked regardless of what was
    /// saved, so there is nothing to persist.
    @Published public var paramsLocked: Bool

    /// The M7.7 run state machine. One per project so a run (and its background
    /// state) survives leaving and returning to the workspace.
    public let run: RunModel

    /// The ranking the last run's build-orientation receipt carried, or nil.
    ///
    /// DERIVED from the run's own outcome — never stored independently — so it can
    /// never describe a different run from the results on screen. A RECOMMENDATION
    /// the UI displays; it is never applied, and `run.outcome`'s per-variant
    /// `accepted` remains the verdict of the orientation ACTUALLY certified.
    public var orientationRanking: OrientationRanking? {
        guard let data = run.outcome?.buildOrientationJSON else { return nil }
        if let c = orientationRankingCache, c.0 == data { return c.1 }
        let decoded = OrientationRanking.decode(data)
        orientationRankingCache = (data, decoded)
        return decoded
    }

    /// Whether the project has usable optimize results (≥1 accepted variant) —
    /// drives the Library card's "Optimized" status and the persisted flag.
    public var hasResults: Bool {
        run.outcome?.variants.contains { $0.accepted } ?? false
    }

    /// Forwards the run's MEANINGFUL changes (outcome + phase, NOT the per-iteration
    /// progress ticks) up to this project's `objectWillChange`, so the workspace —
    /// which observes the project, not the nested run — reliably re-renders when
    /// results stream in, a run resolves, or persisted results are restored. Without
    /// this the results overlay only refreshed incidentally (on a camera tick).
    private var runForwarding: AnyCancellable?

    /// - Parameter paramsLocked: whether print parameters start locked. Defaults to
    ///   `true` (a restored/reopened project is already created); the import flow
    ///   passes `false` so the auto-presented creation sheet is editable once.
    public init(id: UUID, name: String, material: String, process: ProcessKind,
                importedFile: ImportedFile?, importedMesh: ImportedMesh?,
                run: RunModel? = nil, paramsLocked: Bool = true) {
        self.id = id
        self.name = name
        self.material = material
        self.process = process
        self.importedFile = importedFile
        self.importedMesh = importedMesh
        self.paramsLocked = paramsLocked
        if let m = importedMesh {
            self.viewerMesh = ViewerMesh(vertices: m.vertices, indices: m.indices,
                                         faceIDs: m.faceIDs, faceGeometry: m.faceGeometry,
                                         pseudoFaces: m.pseudoFaces)
            // Seed the paint overlay with the part's native face count so minted painted ids never
            // collide with a segmentation face. `faceCount` is the native (segmenter/STL-pseudo)
            // face count; fall back to the mesh's own max id + 1 if it is unset.
            let base = m.faceCount > 0 ? Int32(m.faceCount)
                : ((m.faceIDs.max()).map { $0 + 1 } ?? 0)
            self.paint = PaintModel(baseFaceCount: base)
        }
        self.run = run ?? ProjectModel.makeRun()
        // The two initial value-replays fire here during init, before any view
        // observes this object, so they're harmless no-ops.
        self.runForwarding = Publishers.Merge4(
            self.run.$outcome.map { _ in () },
            self.run.$phase.map { _ in () },
            // The retention pair now lives on the run too, and the entry controls
            // read it — so its changes must reach the workspace body as well.
            self.run.$retainedArtifacts.map { _ in () },
            self.run.$otherOutcome.map { _ in () }   // ★ notes25: the other stage's result (each stage its own Results)
        )
        .sink { [weak self] in self?.objectWillChange.send() }
        // Round-6 item 4: seed the undo baseline with the just-built state (so undo can never go
        // "before load") and start the debounced auto-commit. A `restoring` init re-seeds AFTER it
        // installs the persisted slice, so the restored state — not this empty one — is the floor.
        seedUndoBaseline()
        installUndoAutoCommit()
    }

    /// Rebuild a project from a persisted snapshot + its re-imported model
    /// (M7.x-persist-b). The mesh is re-imported by the caller (AppModel has the
    /// importer); the selection groups + force/gravity load case come straight off
    /// the snapshot.
    public convenience init(restoring snapshot: ProjectSnapshot,
                            importedFile: ImportedFile, importedMesh: ImportedMesh,
                            run: RunModel? = nil) {
        self.init(id: snapshot.id, name: snapshot.name, material: snapshot.material,
                  process: snapshot.process, importedFile: importedFile,
                  importedMesh: importedMesh, run: run)
        self.selection = snapshot.selection
        // Task project-store-sidecars (Q2): a project saved BEFORE the store
        // carried the face-overrides sidecar re-imports without its painted
        // pseudo-faces, while the restored groups still reference their ids. Say
        // so plainly at open — naming the groups — instead of letting RUN SIM /
        // Optimize throw a raw out-of-range later.
        self.restoreWarning = Self.unresolvableGroupsWarning(
            selection: snapshot.selection, faceCount: importedMesh.faceCount)
        self.force = snapshot.force
        // ★ Stage 7 step 16 (his fork 2 pick b, plan section C "What old saved projects open as"): an old file's Plastic
        // (Strengthen) and Generative are read and ignored — the project opens as Topology Optimization. A version that RAN
        // with them keeps them as its record (`madeWithBeforeStage7`), so the Library keeps the label it was made with.
        self.minimizePlastic = true
        self.generative = false
        self.madeWithBeforeStage7 = MadeWithBeforeStage7.read(snapshot)
        self.carve = snapshot.carve ?? CarveSettings()   // ★ stage 7 step 16
        self.carveSetup = snapshot.carveSetup   // ★ stage 7 step 18
        self.calmSurface = snapshot.calmSurface ?? CalmSurface()   // ★ release 27
        self.quality = snapshot.quality ?? .fast
        self.printParams = snapshot.printParams ?? .fdmDefault
        self.designBox = snapshot.designBox ?? DesignBoxModel()
        // ★ the re-review of b429705d (item 6): the design box's didSet doesn't run in an initializer, so a project saved with
        // Soft floor on and no design box (before his 12-13 ruling 28 b) kept it, and adding a box later showed Soft floor On
        // by itself. The rule holds on load too: no box, no soft floor.
        if !self.designBox.isActive, self.carve.softFloor { self.carve.softFloor = false }
        self.lattice = snapshot.lattice ?? LatticeSettings()
        adoptLatticeListIfNeeded()   // ★ B6: an older project's lattice groups become the Lattice stage's own list
        // nil → TRUE. A project saved before this field existed reopens with CAD-face
        // projection ARMED, which is what the new core default means; decoding it to
        // false would quietly opt every existing project out of the change.
        self.projectCADFaces = snapshot.projectCADFaces ?? true
        self.faceRegions = snapshot.faceRegions ?? FaceRegionModel()
        self.latticePageManual = snapshot.latticePageManual ?? false   // ★ 11-10 (img08)
        self.notesSeen = snapshot.notesSeen   // ★ release 29 (12-09 B): the notes seen (this version's own count only)
        self.sentShape = snapshot.sentShape   // ★ #362: the shape the Lattice stage works on
        self.newModel = snapshot.newModel   // ★ Upload new version (decision 12): a group that found no face stays until he picks
        self.buildOrientation.plateUp = snapshot.plateUp   // ★ notes27: the face he chose for the bed, kept with the project
        if let lost = snapshot.newModel?.lostGroups, !lost.isEmpty { self.selection.keepWhenEmpty(Set(lost)) }
        // ★ RE-EVALUATE THE PERSISTED REGIONS AGAINST THIS IMPORT, and report what
        // moved (§3c / bar R6). A union is stored as a filter plus a hand
        // add/remove list precisely so it CAN be re-evaluated; the one thing that
        // must never happen is absorbing a change silently.
        refreshFaceRegionDrift()
        // ★ 10-28: an older project's per-face "deleted" marks are sorted into groups NOW — the property observers that do it
        // do not fire inside an initializer, so without this a reopened project kept the old marks until his first tap.
        forgetClearanceSuppressionsOutsideGroups()
        // Re-seed AFTER restoring the slice: the persisted state is the undo floor, not the empty
        // state the designated init seeded. Runs synchronously before any debounce could fire.
        seedUndoBaseline()
    }

    /// Re-evaluate every persisted region's filter against the CURRENT import and
    /// record which ones now match a different number of faces than they did when
    /// they were authored. Called on restore and after a re-import.
    ///
    /// ★ REPORTED, NEVER ABSORBED. A CAD edit renumbers B-rep faces; a union whose
    /// filter used to catch seven blend faces and now catches five is a fact the
    /// user has to see before they run. The core reports the same number on its own
    /// side (`[loadcase] region ... drift=`), so a remote run says it too.
    public func refreshFaceRegionDrift() {
        guard let mesh = viewerMesh, !faceRegions.isEmpty else {
            faceRegionDrift = []
            return
        }
        var now: [RegionID: Int] = [:]
        for r in faceRegions.regions where r.filter.any {
            now[r.id] = FaceRegionGeometry.match(r.filter, in: mesh).count
        }
        faceRegionDrift = faceRegions.drift(matchedNow: now)
    }

    /// The Q2 message: which restored groups reference face ids the re-imported
    /// model (with `faceCount` faces) does not carry, and what to do about it.
    /// Pure + static so it is unit-tested without disk IO. Nil when all resolve.
    static func unresolvableGroupsWarning(selection: SelectionModel,
                                          faceCount: Int) -> String? {
        let broken = selection.groups.compactMap { g -> String? in
            let missing = g.faces.filter { $0 >= FaceID(faceCount) }
            guard !missing.isEmpty else { return nil }
            return "“\(g.name)” (painted face \(missing.map(String.init).joined(separator: ", ")))"
        }
        guard !broken.isEmpty else { return nil }
        return "This project was saved before painted selections were stored with it, "
             + "so the reopened model doesn't carry the hand-painted faces that "
             + broken.joined(separator: " and ")
             + " selected. Those groups can't reach the solver. To recover: delete "
             + "them, re-paint the faces, and save the project again."
    }

    // MARK: - Undo / redo (round-6 item 4)

    /// The current undoable slice — the value copy the history snapshots and restores.
    public var editSnapshot: EditSnapshot {
        EditSnapshot(selection: selection, force: force, designBox: designBox, paint: paint,
                     lattice: lattice, faceRegions: faceRegions)
    }

    /// Whether an undo is available RIGHT NOW — a committed step, OR an in-flight edit the debounce
    /// hasn't folded in yet. The header button reads this (not `undo.canUndo`) so it enables the
    /// instant the user edits, matching the two-finger gesture, which commits-then-undoes. Reactive:
    /// it reads `@Published` state on this object, so the view re-evaluates it on every edit.
    public var canUndoNow: Bool { undo.canUndo || undo.baseline != editSnapshot }
    /// Whether a redo is available — only ever after an undo with no fresh edit since (which clears
    /// the redo stack), so there is no "pending" case to fold in here.
    public var canRedoNow: Bool { undo.canRedo }

    /// Seed the undo baseline with the current state, clearing history. Called after init and
    /// after a restore so undo can never reach a state that predates the loaded project.
    public func seedUndoBaseline() {
        undo.reset(to: editSnapshot)
    }

    /// Debounced auto-commit: after the edit slice has been quiet for `undoSettleInterval`, fold
    /// the settled state into history. `objectWillChange` fires on ANY published change, so the
    /// guard below (commit only when the slice truly differs) is what stops an unrelated republish
    /// — or the `undo` mutation this very method makes — from looping or manufacturing steps.
    private func installUndoAutoCommit() {
        undoAutoCommit = objectWillChange
            .debounce(for: Self.undoSettleInterval, scheduler: RunLoop.main)
            .sink { [weak self] in self?.commitUndoSnapshot() }
    }

    /// Fold the current settled slice into the history as one undo step, if it differs from the
    /// baseline. Idempotent and cheap on a no-op (it never touches the `@Published undo` unless a
    /// real step is recorded, so it can't re-arm its own debounce forever).
    /// ★ SEAL THE CURRENT STATE AS AN UNDO STEP, so the NEXT edit starts a new one.
    ///
    /// Surface actions are discrete — a cut, then a union, then a pattern — and each
    /// has to undo on its own. Left to the debounce they fold together: one undo
    /// after cut-then-union reversed BOTH, taking away a cut the user never asked to
    /// lose. Every surface commit seals first, so its predecessor is already a step.
    public func sealUndoStep() { commitUndoSnapshot() }

    // MARK: ★ B5 — every face edit is ONE undo step, with a hook inside it

    /// ★ THE POST-EDIT HOOK. `hook` runs after every edit made in Edit faces (a cut, an isolate, a union, a pattern, a
    /// region verb, a paint stroke) and INSIDE that edit's undo step: whatever it changes in the undo slice undoes and
    /// redoes with the edit, atomically. One hook per `key` (a second registration replaces the first).
    public func onFaceEdit(_ key: String, _ hook: @escaping @MainActor (FaceEditEvent) -> Void) {
        faceEditHooks.removeAll { $0.key == key }
        faceEditHooks.append((key, hook))
    }

    public func removeFaceEditHook(_ key: String) { faceEditHooks.removeAll { $0.key == key } }

    /// Open a face edit: the state before it becomes a step (as every surface action always sealed first). Nested
    /// edits (a cut across several faces) are one edit.
    func beginFaceEdit() {
        if faceEditDepth == 0 {
            sealUndoStep()
            faceEditBefore = faceRegions
        }
        faceEditDepth += 1
    }

    /// ★ CLOSE IT — APP LIST 1's undo-merge, for faces: the hooks run, then the step is SEALED, so an edit made right
    /// after (inside the 400 ms settle) can no longer fold into it and one Undo takes back exactly this edit. An edit
    /// that changed nothing runs no hook and seals nothing.
    func endFaceEdit(_ kind: FaceEditKind) {
        faceEditDepth = max(0, faceEditDepth - 1)
        guard faceEditDepth == 0, let before = faceEditBefore else { return }
        faceEditBefore = nil
        guard before != faceRegions else { return }
        let was = Set(before.regions.map(\.id)), now = Set(faceRegions.regions.map(\.id))
        let ev = FaceEditEvent(kind: kind, made: now.subtracting(was).sorted(), removed: was.subtracting(now).sorted(),
                               paintedFaces: [])
        for h in faceEditHooks { h.run(ev) }
        sealUndoStep()
    }

    // MARK: ★ B8 — Edit faces' DISCARD (his answer 2026-10-24)

    /// The edit slice as it was when Edit faces opened (nil outside the mode).
    private var faceEditingEntry: EditSnapshot?

    /// In Edit faces (the model's half of the mode: what Discard goes back to).
    public var isEditingFaces: Bool { faceEditingEntry != nil }

    /// Edit faces opened: seal what is on screen as a step and remember it (a fresh entry each time it opens — a mode left
    /// without Done, e.g. by closing the project, never leaves a stale one behind).
    public func openFaceEditing() {
        sealUndoStep()
        faceEditingEntry = editSnapshot
    }

    /// Done: every edit stays (each is already its own undo step).
    public func closeFaceEditing() {
        sealUndoStep()
        faceEditingEntry = nil
    }

    /// Something to discard: the slice moved since Edit faces opened.
    public var canDiscardFaceEdits: Bool {
        guard let entry = faceEditingEntry else { return false }
        return entry != editSnapshot
    }

    /// ★ DISCARD — the faces go back to how they were when Edit faces opened (regions, painted faces, every group's and
    /// region's membership — the whole edit slice), as ONE undo step, so one Undo brings the discarded edits back. Leaves
    /// the mode. False (and nothing changes) outside Edit faces.
    @discardableResult
    public func discardFaceEdits() -> Bool {
        guard let entry = faceEditingEntry else { return false }
        faceEditingEntry = nil
        sealUndoStep()                       // the edits are a step of their own: Undo comes back to them
        guard entry != editSnapshot else { return true }
        applyEditSnapshot(entry)
        sealUndoStep()                       // the discard is ONE step
        return true
    }

    // MARK: ★ B9 — the Flexible page's CANCEL (LatticeReview's DIGEST-3, C1 / C2)

    /// Can Undo alone walk back to `s` — it is the state on screen, the history's baseline, or a step in its past?
    /// False once Undo has gone past it and a new edit cleared that branch, or the 50 steps the history keeps ran out.
    public func undoReaches(_ s: EditSnapshot) -> Bool {
        editSnapshot == s || undo.baseline == s || undo.past.contains(s)
    }

    /// Put `s` back as ONE undo step (one Undo brings back what it replaced), as Edit faces' Discard does — never by
    /// undoing past it, so nothing made before `s` is touched.
    public func restoreEditSnapshotAsOneStep(_ s: EditSnapshot) {
        sealUndoStep()
        guard s != editSnapshot else { return }
        applyEditSnapshot(s)
        sealUndoStep()
    }

    private func commitUndoSnapshot() {
        let snap = editSnapshot
        guard undo.baseline != snap else { return }
        undo.commit(snap)
    }

    /// Undo one settled edit. Any in-flight (not-yet-debounced) edit is committed first, so undo
    /// always starts from the state actually on screen. No-op when nothing is undoable.
    public func performUndo() {
        commitUndoSnapshot()
        guard let restored = undo.undo() else { return }
        applyEditSnapshot(restored)
    }

    /// Redo one undone edit. No-op when the redo stack is empty (a fresh edit clears it).
    public func performRedo() {
        guard let restored = undo.redo() else { return }
        applyEditSnapshot(restored)
    }

    /// Restore a slice into the live model. The resulting republish re-arms the debounce, but the
    /// history's baseline already equals `s` (set by `undo()`/`redo()`), so the follow-up commit is
    /// a guarded no-op that leaves the redo stack intact.
    private func applyEditSnapshot(_ s: EditSnapshot) {
        selection = s.selection
        force = s.force
        designBox = s.designBox
        lattice = s.lattice
        // ★ §6 — the region layer restores with everything else, so a cut, a union
        // or a pattern undoes through the SAME history as every other edit.
        faceRegions = s.faceRegions
        // Restore the paint overlay too, so undoing/redoing a brush stroke reverts the exact
        // painted triangles (not just the group membership). Only when the project actually has a
        // paint overlay — a nil snapshot on a paintable project would wrongly erase all paint.
        if let restored = s.paint { paint = restored }
        // The persisted sidecar must track the restored paint so a subsequent run / live tagging
        // reproduces what is now on screen. Best-effort: an undo that can't write the sidecar still
        // updates the in-memory overlay (the run rewrites it before it launches anyway).
        persistPaint()
        // Likewise, the restored `force` carries the manual primitives + deletions; keep the
        // clearance sidecar in step so undoing/redoing an add/move/delete round-trips to the file.
        persistClearances()
    }

    // MARK: - paint mode (handoff 2026-07-25)

    /// Apply a brush stroke to the active group's painted pseudo-face — the paint-mode escape from
    /// tap over-selection. Routes through `WorkspacePaint.stroke` (the tested pure router), which
    /// mints one painted face per group, paints/erases the triangles, and adds/removes the painted
    /// id on the active group. Mutating `paint` + `selection` republishes and arms the round-6 undo
    /// debounce, so a settled stroke becomes ONE undo step. No-op with no paint overlay (no mesh).
    /// The caller persists the sidecar on stroke-END via `persistPaint`.
    public func paintStroke(_ mode: PaintMode, triangles: [Int]) {
        guard var overlay = paint, !triangles.isEmpty else { return }
        // The round-6 UndoHistory is the SINGLE undo authority (see `EditSnapshot.paint`); the
        // router still records onto a `PaintHistory`, so hand it a throwaway we discard — we do not
        // fork a second undo stack.
        var ignoredHistory = PaintHistory()
        let before = paint?.assignments
        WorkspacePaint.stroke(mode, triangles: triangles, paint: &overlay,
                              selection: &selection, history: &ignoredHistory)
        paint = overlay
        // ★ B5: the post-edit hook, inside the stroke's step. A stroke is a DRAG — many calls folded into one undo step
        // by the settle — so it is never sealed here; the hook's own changes ride the same settled step.
        if before != overlay.assignments {
            let touched = Set(triangles.compactMap { t -> FaceID? in
                overlay.assignments[Int32(t)] ?? before?[Int32(t)]
            }).sorted()
            let ev = FaceEditEvent(kind: .paint, made: [], removed: [], paintedFaces: touched)
            for h in faceEditHooks { h.run(ev) }
        }
    }

    /// The per-triangle EFFECTIVE face ids (native ids with painted overrides applied) the viewer
    /// highlights/picks against, so a painted region behaves like any other face — the live paint
    /// highlight. Nil when there is no mesh or nothing is painted (the viewer uses native ids).
    public func effectivePaintFaceIDs() -> [Int32]? {
        guard let mesh = viewerMesh, let overlay = paint, !overlay.assignments.isEmpty else { return nil }
        return overlay.effectiveFaceIDs(base: mesh.faceIDs)
    }

    /// Persist the paint overlay to the core face-overrides sidecar next to the imported model, so
    /// the run and live tagging re-import EXACTLY what was painted ("painted == tapped" to the voxel
    /// grid). A cleared overlay deletes the sidecar. Best-effort — a write failure is swallowed (the
    /// run rewrites it before launch); no mesh / no file → nothing to persist.
    public func persistPaint() {
        guard let overlay = paint, let path = importedFile?.path else { return }
        try? TopOptKit.writeFaceOverrides(modelPath: path, dihedralDeg: 0, coneDeg: -1,
                                          paintFaces: overlay.paintFaceSets())
    }

    /// Persist the clearance edits — deleted auto faces + user-placed primitives — to
    /// the sidecar beside the working-copy model, so they survive a re-import of the
    /// same file (handoff group-editing, BAR B3). Best-effort; an empty state deletes
    /// the sidecar. Call after any add / delete / move of a manual primitive or a
    /// deletion of an auto one (the debounced undo auto-commit persists the project
    /// separately; this is the file-travelling copy).
    public func persistClearances() {
        guard let path = importedFile?.path else { return }
        let manual = force.allManualPrimitives.map {
            ClearanceSidecar.GroupPrimitives(group: $0.group, primitives: $0.primitives)
        }
        let sidecar = ClearanceSidecar(suppressedAutoFaces: force.suppressedClearanceFaceList,
                                       manual: manual,
                                       suppressedByGroup: force.suppressedClearanceByGroupList.map {
                                           ClearanceSidecar.GroupFaces(group: $0.group, faces: $0.faces) })
        sidecar.write(forModelPath: path)
    }

    /// Auto-apply the clearance sidecar on import: re-suppress the deletions (the B3
    /// guarantee — a phantom bore stays deleted) and re-attach any manual primitives
    /// whose owning group still exists. Call once after a fresh import of a file that
    /// may carry a sidecar. No sidecar → no-op (byte-identical to a plain import).
    public func applyClearanceSidecar() {
        guard let path = importedFile?.path,
              let sidecar = ClearanceSidecar.read(forModelPath: path) else { return }
        force.loadSuppressedClearanceFaces(sidecar.suppressedAutoFaces)   // legacy per-face marks: sorted into groups below
        let live = Set(selection.groups.map { $0.id })
        force.loadSuppressedClearance((sidecar.suppressedByGroup ?? []).filter { live.contains($0.group) }.map { ($0.group, $0.faces) })
        migrateLegacyClearanceSuppressions()
        for gp in sidecar.manual where live.contains(gp.group) {
            force.loadManualPrimitives(gp.primitives, for: gp.group)
        }
    }

    /// Translate a (possibly painted) selection face id to the id a resolved re-import assigns it:
    /// painted ids (`≥ baseFaceCount`) pack densely from `baseFaceCount` in the sidecar, native ids
    /// are unchanged. The run + tagging operate on the RE-IMPORTED model, so they must target this
    /// id, not the live overlay id. Identity when there is no paint (`resolvedFaceID` handles both).
    /// The face id the RUN will use for `id` — public since the face card must
    /// preview the same face the run freezes (task 2026-08-12 §0b).
    public func runFaceID(_ id: FaceID) -> FaceID { resolvedRunFaceID(id) }

    private func resolvedRunFaceID(_ id: FaceID) -> FaceID {
        paint?.resolvedFaceID(id) ?? id
    }

    /// Assemble the run's load case from the current selection + force state, in the
    /// MODEL/grid frame the solver uses: anchor groups → their B-rep faces (clamped),
    /// load groups → their faces + model-frame force (kgf → N). The build direction
    /// (print up) is the negated gravity, or +Z if gravity is unset. Empty for an
    /// STL project (no face selection) — the run then falls back to self-weight.
    public func loadCase(leavingOut: Set<UUID> = [], scenario: UUID? = nil) -> (anchorFaceIDs: [Int], loadGroups: [TopOptKit.LoadGroupSpec],
                               buildDirection: SIMD3<Double>,
                               plateDirection: SIMD3<Double>,
                               anchorRegionIDs: [RegionID]) {
        var anchors: [Int] = []
        var anchorRegions: [RegionID] = []
        var loads: [TopOptKit.LoadGroupSpec] = []
        // ★ LOAD SCENARIOS (overnight release 2026-10-26): with 2+ scenarios the top level mirrors Scenario 1 for
        // older readers (`scenarioWires` carries each one). With none, both filters pass everything.
        let first = scenario ?? force.scenarioList[0].id   // ★ Install 2 (control 6): one scenario's own load case
        for g in selection.groups where !leavingOut.contains(g.id) {   // ★ B6: a lattice job's switched-off groups
            let kind = force.kind(for: g.id)
            if kind.isAnchor, force.anchorIsOn(g.id, in: first) {
                // Painted faces carry a live overlay id; the run sees the dense re-import id.
                anchors.append(contentsOf: g.faces.map { Int(resolvedRunFaceID($0)) })
                // ★ A region rides ALONGSIDE the faces (task 2026-08-14-face-regions
                // §3e). Region ids are NOT face ids and are never remapped through
                // `resolvedRunFaceID` — a region is resolved core-side against the
                // run's own import, which is the whole reason it survives one.
                anchorRegions.append(contentsOf: runRegionIDs(g.regionIDs))   // ★ B1 (note 38): a union goes as its pieces
            } else if kind.isLoad, force.group(g.id, isIn: first) {
                // ★★ ONE DIRECTION, OR NONE (2026-10-09, #362's find): the same verdict the
                // pre-flight blocks on. A Push or Pull whose faces face opposite ways has no
                // direction, and it used to be given +Z here — a push on two opposite faces went
                // out as (0, 0, −F) while the pre-flight, guessing +Y, said OK. Refused, it carries
                // no load at all, and Optimize is blocked with the reason (`loadGroupDiagnoses`).
                if case .vector(let f)? = loadDirection(for: g.id) {
                    loads += loadGroupSpecs(g, total: f)   // ★ B1 (note 38); ★ release 30: a load moved off its faces
                }
            }
        }
        // `buildDirection` keeps its LEGACY job: the core derives the service
        // gravity as its unit negation, so this is the service side and must not
        // move (changing it would change every existing project's self-weight).
        let up = force.gravity.map { -$0 } ?? SIMD3<Float>(0, 0, 1)
        // `plateDirection` is the SEPARATED build-plate normal (handoff
        // 2026-08-01-build-direction-separation). ZERO when the user declared
        // none — the core then applies its documented gravity fallback and the
        // job is byte-identical to what this project produced before. Non-zero
        // only when the user actually answered the second question.
        let plate = buildOrientation.plateUp.map { simd_normalize($0) } ?? SIMD3<Float>(0, 0, 0)
        return (anchors, loads, SIMD3<Double>(up), SIMD3<Double>(plate), anchorRegions)
    }

    /// ★ Release 30, load placement (his 12-09 notes; core's load at a point, release 29): the job's entries for one load group.
    /// No load moved off its faces: one entry, the group's sum (`loadDirection`), exactly as before. Otherwise the loads go by
    /// where they act — the loads that share a place add up in one entry, a moved place carrying core's `point_offset_mm` — all
    /// on the group's own faces (core shares each point's force and moment over them).
    func loadGroupSpecs(_ g: SelectionGroup, total f: SIMD3<Float>) -> [TopOptKit.LoadGroupSpec] {
        let faces = g.faces.map { Int(resolvedRunFaceID($0)) }, regions = runRegionIDs(g.regionIDs)
        guard let parts = loadForceParts(g), parts.contains(where: { $0.offset != .zero }) else {
            return [.init(faceIDs: faces, force: SIMD3<Double>(f), regionIDs: regions)]
        }
        var places: [SIMD3<Float>] = [], sums: [SIMD3<Float>] = []
        for p in parts {
            if let i = places.firstIndex(of: p.offset) { sums[i] += p.force } else { places.append(p.offset); sums.append(p.force) }
        }
        return zip(places, sums).map { o, s in
            TopOptKit.LoadGroupSpec(faceIDs: faces, force: SIMD3<Double>(s), regionIDs: regions,
                                    pointOffsetMM: o == .zero ? nil : SIMD3<Double>(o))
        }
    }

    /// ★ Release 30: each of a group's loads, its own force (N, model frame) and the move it acts at; nil when refused.
    func loadForceParts(_ g: SelectionGroup) -> [(force: SIMD3<Float>, offset: SIMD3<Float>)]? {
        let ls = loads(of: g)
        guard let first = ls.first, case let .load(direction, _) = force.kind(for: g.id) else { return nil }
        func normal(_ d: LoadDirection, _ aim: LoadAim?) -> SIMD3<Float>? {
            guard d != .gravity else { return SIMD3<Float>(0, 0, 1) }
            if case .vector(let v) = loadNormalVerdict(g, d, aim: aim) { return v }
            return nil
        }
        guard let n = normal(direction, force.aim(for: g.id)), let f0 = force.loadForceVectorModel(g.id, groupNormal: n) else { return nil }
        var out: [(force: SIMD3<Float>, offset: SIMD3<Float>)] = [(f0, first.activeOffset)]
        for (e, l) in zip(force.extraLoads(g.id), ls.dropFirst()) {
            guard let en = normal(e.direction, e.aim), let ef = force.extraForceVectorModel(e, groupNormal: en) else { return nil }
            out.append((ef, l.activeOffset))
        }
        return out
    }

    /// ★ LOAD SCENARIOS — each scenario's ON anchors and its own loads, as `loadCase()` resolves them (job
    /// `loads.scenarios`). Empty with fewer than two scenarios, so the job stays exactly today's.
    public func scenarioWires(leavingOut: Set<UUID> = []) -> [LoadScenarioWire] {
        guard force.hasScenarios else { return [] }
        return force.scenarioList.map { s in
            var anchors: [Int] = []
            var anchorRegions: [RegionID] = []
            var loads: [TopOptKit.LoadGroupSpec] = []
            for g in selection.groups where !leavingOut.contains(g.id) {   // ★ B6: a lattice job's switched-off groups
                let kind = force.kind(for: g.id)
                if kind.isAnchor, force.anchorIsOn(g.id, in: s.id) {
                    anchors.append(contentsOf: g.faces.map { Int(resolvedRunFaceID($0)) })
                    anchorRegions.append(contentsOf: runRegionIDs(g.regionIDs))   // ★ B3: its switch now reaches core
                } else if kind.isLoad, force.group(g.id, isIn: s.id), case .vector(let f)? = loadDirection(for: g.id) {
                    loads += loadGroupSpecs(g, total: f)   // ★ B1 (note 38); ★ release 30: a load moved off its faces
                }
            }
            return LoadScenarioWire(name: s.name, anchorFaceIDs: anchors, loadGroups: loads, anchorRegionIDs: anchorRegions)
        }
    }

    /// The run's "Keep clear" clearances (handoff 100), derived from the selection +
    /// roles: an AUTOMATIC bolt clearance for every anchored BORE face (an anchored
    /// hole is a fastener hole — design 095), and an EXPLICIT clearance for every
    /// group the user marked "Keep clear" (a bore → bolt, a planar face → bounded
    /// slab). Editable per-group distance overrides are threaded through; a nil
    /// override sends 0, which the core reads as "use the geometry-derived
    /// suggestion". Empty for an STL project (no B-rep faces) → no clearance.
    public func clearanceSpecs() -> [TopOptKit.ClearanceSpec] {
        guard let mesh = viewerMesh else { return [] }
        var specs: [TopOptKit.ClearanceSpec] = []
        for g in selection.groups {
            // MANUAL (user-placed) primitives are EXPLICIT keep-out the finder missed:
            // emitted unconditionally (they are their own declaration, independent of
            // the group's auto/affix state). Their inline geometry crosses the bridge
            // as a manual `ClearanceSpec` (handoff group-editing).
            // Round-2: EXCEPT when the group carries a lattice role while lattice
            // mode is on — its primitives are then lattice REGIONS (material kept,
            // latticed or solid), the opposite of a keep-out (no material). They
            // ride `lattice.regions` via `latticeJobRegions()` instead, never both.
            // Only the PRIMITIVES re-purpose; the group's keep-clear FACES (an
            // independent attribute) keep clearing below.
            if !isLatticeRegionGroup(g.id) {
                for mp in force.manualPrimitives(for: g.id) { specs.append(mp.spec()) }
            }

            // Keep-clear v2: the attribute, not a role. A group clears if its keep-clear
            // is EFFECTIVELY on — either the anchored-bore auto rule, or an explicit
            // affix. Suppressing an auto bore (affix `.suppressed`) drops it here — that
            // is the auto-suppression override, "sent as such" by omission (the wire
            // format is unchanged; a clearance the run must skip is simply not listed).
            let auto = autoClearanceApplies(g, in: mesh)
            guard force.keepClearIsOn(g.id, autoDefault: auto) else { continue }
            // An EXPLICIT affix keeps every face of the group clear (bore → bolt,
            // plane → slab); the auto default affixes ONLY the bore faces (fastener
            // holes), never a plane, exactly as handoff 100 shipped.
            let explicit = force.keepClearAffix(for: g.id) == .on
            let held = keepClearFaces(g)   // ★ 10-28: region-held holes too
            for f in held {
                let bore = FaceTopology.isFastenerBore(f, in: mesh)
                if !explicit && !bore { continue }
                // ★ note 3 (2026-10-27): a hole split in halves is ONE cylinder — sent/drawn by its lowest piece in the group
                if bore, !FaceTopology.isBoreRepresentative(f, among: held, in: mesh) { continue }
                // The "−" on an auto primitive's row DELETES it: a suppressed face's
                // keep-out is dropped from the run (handoff group-editing, BAR B3). The
                // face stays in the group (it may still anchor); only its clearance goes.
                if force.isClearanceFaceSuppressed(f, in: g.id) { continue }   // ★ deleted in THIS group (10-28)
                // Per-bore when the group is unsynced, shared when synced (round 4, item 3).
                let ov = force.clearanceOverride(forGroup: g.id, face: f)
                if bore {
                    specs.append(.init(faceID: Int(resolvedRunFaceID(f)), kind: .bolt,
                                       concentricMarginMM: ov.concentricMarginMM ?? 0,
                                       axialClearanceMM: ov.axialClearanceMM ?? 0))
                } else {
                    specs.append(.init(faceID: Int(resolvedRunFaceID(f)), kind: .face,
                                       slabDepthMM: ov.slabDepthMM ?? 0))
                }
            }
            // ★ E4 (j), ruling 2026-11-07 19:55: A CUT PIECE KEEPS CLEAR AS A FACE DOES (ledger row 38: a piece "works
            // everywhere a CAD face works … Keep clear"), by its region, and core clips it to the piece: a piece of a hole
            // goes as a bolt (the auto rule's too), a flat piece as a face (an explicit Keep clear only). A piece with
            // neither gives core nothing to clear and core refuses it, so it is not sent — as a whole face of that kind
            // clears nothing. Its distances and its "deleted" mark are its hole's / its flat face's, in this group.
            for piece in keepClearPieces(g) {
                if let f = piece.faces.first(where: { FaceTopology.isFastenerBore($0, in: mesh) }),
                   !force.isClearanceFaceSuppressed(f, in: g.id) {
                    let ov = force.clearanceOverride(forGroup: g.id, face: f)
                    specs.append(.piece(regionID: piece.region, kind: .bolt,
                                        concentricMarginMM: ov.concentricMarginMM ?? 0,
                                        axialClearanceMM: ov.axialClearanceMM ?? 0))
                }
                if explicit, let f = piece.faces.first(where: { mesh.faceGeometry($0)?.isPlane ?? false }),
                   !force.isClearanceFaceSuppressed(f, in: g.id) {
                    let ov = force.clearanceOverride(forGroup: g.id, face: f)
                    specs.append(.piece(regionID: piece.region, kind: .face, slabDepthMM: ov.slabDepthMM ?? 0))
                }
            }
        }
        return specs
    }

    /// The run's Face protections (handoff 124 — preserve-skin): every B-rep face of
    /// a group the user marked "Protect", plus the ONE global preserve-depth. The
    /// core freezes each face's OWN part-solid skin FrozenSolid to that depth. Empty
    /// for an STL project (no B-rep faces) or when nothing is protected → the run is
    /// byte-identical. Face ids are deduped (a face never appears twice).
    ///
    /// ★★ A PROTECTED, LATTICED FACE IS PROTECTED TO THE DEPTH ITS SLAB EMITS (maintainer,
    /// 2026-09-30, ruling 2; his 2026-09-23 ruling: the expand moves the far end deeper). Core's
    /// tie makes protect + lattice on one face ONE slab, so `depthsMM` reads the very number the
    /// emission wrote on that face's prism (`LatticeRegionEmission.Result.slabDepthMM`: depth +
    /// expand, floored at 0.1; a negative expand shrinks both) — never a second calculation.
    /// The app used to send the dragged depth here and depth + expand on the prism: two depths
    /// for one slab, which core refused. A face with no face prism (a bolt, no role) keeps the
    /// depth it had: its group's `LatticeSlabDepth` when latticed, else the global depth.
    /// ★★ AND SO IS A PROTECTED, LATTICED REGION (maintainer, 2026-10-01, round 3 ruling a):
    /// `regionDepthsMM` reads the depth the region's prisms emit, through the same emission
    /// (`slabDepthMM(selectableKey:)`). Core does not tie region protections yet, so this was
    /// never refused — it was silently wrong: his stand's region 101 was frozen to 20 mm while its
    /// slab reached 24.15 mm, and the optimizer emptied up to 25 voxels of that last 4.15 mm.
    public func faceProtectionSpecs()
        -> (faceIDs: [Int], depthMM: Double, depthsMM: [Double],
            regionIDs: [RegionID], regionDepthsMM: [Double], viewerFaceIDs: [FaceID]) {
        faceProtectionSpecs(emission: latticeJobRegions())
    }

    /// ★ EXACT PROTECT (ruling 2026-10-26 23:44): the protected faces' keep regions (ProtectKeepRegions), each at the
    /// SAME depth its protection freezes. The slab (and an open hole's end) reaches 1.5 voxels over the air past its face
    /// (the run's grid: the part's longest side over `resolution`), never less than 1 mm.
    public func protectKeepRegions(_ protections: (faceIDs: [Int], depthMM: Double, depthsMM: [Double],
                                                   regionIDs: [RegionID], regionDepthsMM: [Double], viewerFaceIDs: [FaceID]),
                                   resolution: Int, growth: Bool = false) -> [KeepRegionSpec] {
        guard let mesh = viewerMesh, !mesh.faceGeometry.isEmpty, !protections.viewerFaceIDs.isEmpty else { return [] }
        let faces = zip(protections.viewerFaceIDs, protections.depthsMM).map { ProtectKeepRegions.Face(id: $0.0, depthMM: $0.1) }
        let e = mesh.bounds.max - mesh.bounds.min
        let voxel = Double(Swift.max(e.x, e.y, e.z)) / Double(Swift.max(resolution, 1))
        // TO-core 2026-10-27: at least one voxel (plus a little) out past the surface, into the air — but FLUSH on a growth
        // run, where that band may hold grown material the export must keep (the face keeps ≤ ½ voxel of bump there)
        return ProtectKeepRegions.regions(faces, in: mesh, outwardMM: growth ? 0 : Swift.max(1.0, 1.5 * voxel))
    }

    /// The same, reading the given emission — the one the job's lattice regions come from (on a job with no lattice block,
    /// the lattice groups' own, `latticeJobMainRegions`: AppModel.makeRunRequest).
    /// ★ release 29 item 1: TOPOLOGY'S OWN. The Lattice stage's checked job never reads it (`latticeStageProtections`). A
    /// protected face no lattice group with a role names, and no region of the job names, keeps his Protect depth — the
    /// depth the Protect keep's region gave it before the Lattice stage stopped reading Protect (it held exactly that face
    /// at exactly this depth), so Topology's own job is the bytes it was (LatticeReview's M2). Flexible: as before.
    /// `topologyProtect` (★ release 29, the reviewer's fork 2): the emission is release 28's, Protect keep included
    /// (`topologyLatticeJobRegions`, Topology's Optimize that carries the lattice), so the depth is read as release 28 read it.
    public func faceProtectionSpecs(emission: LatticeRegionEmission.Result, topologyProtect: Bool = false)
        -> (faceIDs: [Int], depthMM: Double, depthsMM: [Double],
            regionIDs: [RegionID], regionDepthsMM: [Double], viewerFaceIDs: [FaceID]) {
        guard viewerMesh != nil else {
            return ([], force.faceProtectDepthMM, [], [], [], [])
        }
        let named: Set<FaceID>? = !topologyProtect && usesLatticeList && lattice.enabled ? latticeRoleWholeFaces() : nil
        var ids: [Int] = []
        var depths: [Double] = []
        var regionIDs: [RegionID] = []
        var regionDepths: [Double] = []
        var viewerFaces: [FaceID] = []   // aligned with `ids`: the face as the viewer mesh knows it (exact Protect)
        var seen = Set<FaceID>()
        var seenRegions = Set<RegionID>()
        for g in selection.groups where force.isProtected(g.id) {
            // A protected group that is ALSO a lattice region is one slab; a
            // protect-only group keeps the project's global depth.
            let latticed = lattice.enabled && lattice.groupRoles[g.id] != nil
            for f in g.faces where !seen.contains(f) {
                seen.insert(f)
                // ★ PER FACE (task 2026-08-14 §3d). The depth plane is draggable
                // per face now, so the protection is resolved per face through the
                // SAME `LatticeSlabDepth` call the region emission makes — which is
                // what keeps R4 true when two faces of one group hold two depths.
                let run = Int(resolvedRunFaceID(f))
                // ★ ruling 2: the depth its slab emits, when the run lattices a prism on it
                let own = named.map { !$0.contains(f) } ?? false   // ★ release 29: no lattice group names it
                let d = emission.slabDepthMM(runFaceID: run) ?? (latticed && !own
                    ? LatticeSlabDepth.depthMM(
                        ref: .face(group: g.id, face: f), group: g.id,
                        perSelectable: lattice.selectableDepthMM,
                        perGroup: lattice.groupDepthMM,
                        fallbackMM: lattice.paintDepthMM)
                    : force.faceProtectDepthMM)
                ids.append(run)
                depths.append(d)
                viewerFaces.append(f)
            }
            // ★ EACH REGION CARRIES ITS OWN DEPTH — which is what makes a grid
            // split a hand-authored grading mechanism (PR 331 §6): ten sectors
            // around a curved feature, each protected to a different depth, with
            // the optimiser deciding none of it.
            //
            // ★ AND IT IS THE SAME DEPTH THE 3D HANDLE DRAGS (task 2026-08-14
            // §3d, widened by the interrupt): resolved per REGION through the
            // same `LatticeSlabDepth` call a face goes through, so PR 331's
            // `face_protection_region_depths_mm` is FILLED from the one store
            // rather than from a parallel one.
            // ★ THE EFFECTIVE REGIONS, NOT THE TREE. A cut's parent and its
            // children both resolve to the same surface; emitting both describes it
            // twice with two roles and two depths, and the run keeps whichever was
            // written last. `surfaceEffectiveRegions` is the one definition.
            // ★★ THE DEPTH ITS SLAB EMITS (round 3 ruling a, 2026-10-01): a protected, latticed
            // region is ONE slab, like a face (ruling 2) — the protection reads the depth the
            // region's prisms emit (depth + expand). With no prism under its key it keeps the
            // depth it had. His stand's region 101: 20 -> 24.15 mm (the R2b control's bytes).
            // ★ A SPLIT OR CUT PARENT (round 3 review, 2026-10-01): the emission lattices the
            // group's OWN regions (a whole-face parent emits its whole surface under its key; a cut
            // child emits nothing of its own), while the protection walks the effective regions —
            // the children. So each child reads the slab its surface is latticed through: its own
            // key first, else the group's region it descends from.
            var slabVia: [RegionID: Double] = [:]
            for raw in g.regionIDs {
                guard let d = emission.slabDepthMM(selectableKey: LatticeSelectableRef.region(group: g.id, region: raw).key)
                else { continue }
                for e in surfaceEffectiveRegions(from: raw) where slabVia[e] == nil { slabVia[e] = d }
            }
            for r in surfaceEffectiveRegions(of: g) where !seenRegions.contains(r) {
                seenRegions.insert(r)
                let key = LatticeSelectableRef.region(group: g.id, region: r).key
                let d = emission.slabDepthMM(selectableKey: key) ?? slabVia[r] ?? (latticed
                    ? LatticeSlabDepth.depthMM(
                        ref: .region(group: g.id, region: r), group: g.id,
                        perSelectable: lattice.selectableDepthMM,
                        perGroup: lattice.groupDepthMM,
                        fallbackMM: lattice.paintDepthMM)
                    : force.faceProtectDepthMM)
                for leaf in runRegionIDs([r]) {   // ★ B1 (note 38): a union goes as its pieces, each at its depth
                    regionIDs.append(leaf)
                    regionDepths.append(d)
                }
            }
        }
        return (ids, force.faceProtectDepthMM, depths, regionIDs, regionDepths, viewerFaces)
    }

    /// ★ B1 (ledger note 38, the app half; O1's cause): the region ids a role NAMES on the wire. A union of pieces owns no
    /// faces of its own, so core refuses it as a region ("face region N declares neither a filter nor any "add" faces"): it
    /// goes as its pieces, which are real regions and cover the same surface. A piece left with no faces goes as nothing
    /// (the workspace refuses a run whose role holds only such a piece). A project with no union and no empty piece sends
    /// exactly what it sent before.
    public func runRegionIDs(_ ids: [RegionID]) -> [RegionID] {
        let empty = FaceRegionSend.empty(faceRegions.regions)
        var out: [RegionID] = []
        var seen: Set<RegionID> = []
        for id in ids {
            for leaf in faceRegions.resolvedLeaves(id) where !empty.contains(leaf) && !seen.contains(leaf) {
                seen.insert(leaf)
                out.append(leaf)
            }
        }
        return out
    }

    /// The lattice region depth for `group`, in mm — the ONE number, read through
    /// `LatticeSlabDepth` so no call site can invent a second one.
    public func latticeSlabDepthMM(_ group: UUID) -> Double {
        LatticeSlabDepth.depthMM(group: group, perGroup: lattice.groupDepthMM,
                                 fallbackMM: lattice.paintDepthMM)
    }

    /// The depth for ONE selectable (task 2026-08-14 §3d) — its own dragged
    /// number, else its group's, else the project default. This is what the 3D
    /// depth plane drags and what the protection freezes: one call, both
    /// meanings, and for a REGION it is what fills PR 331's
    /// `face_protection_region_depths_mm`.
    public func latticeSlabDepthMM(_ ref: LatticeSelectableRef, in group: UUID) -> Double {
        LatticeSlabDepth.depthMM(ref: ref, group: group,
                                 perSelectable: lattice.selectableDepthMM,
                                 perGroup: lattice.groupDepthMM,
                                 fallbackMM: lattice.paintDepthMM)
    }

    /// ★ THE DENSITY IN FORCE FOR ONE SELECTABLE (maintainer, 2026-08-17: "There
    /// is no *actual* way to modify the density value when the lattice density
    /// setting is set to per-region").
    ///
    /// The same precedence shape the role and the depth use: the selectable's own
    /// stated number, else its group's, else the MODE's answer (Uniform states
    /// one; Auto and Per-region-with-nothing-stated state none and core derives).
    /// nil ⇒ AUTO ⇒ no `relative_density` key on the wire.
    /// ★ ONE VOXEL OF THE SOLVE GRID (brief §0, 2026-09-06): the run's resolution
    /// spans the part's longest extent, so a voxel is that extent over the quality's
    /// resolution. 0 when the part is not loaded yet.
    public var solveVoxelMM: Double {
        guard let m = viewerMesh, !m.bounds.isEmpty else { return 0 }
        let e = m.bounds.max - m.bounds.min
        let longest = Double(Swift.max(e.x, Swift.max(e.y, e.z)))
        let res = Double(quality.resolution)
        return longest > 0 && res > 0 ? longest / res : 0
    }

    /// ★ THE ORGANIC FLOOR for this part: the probe's when it has run, else
    /// max(1.535 × bead, one voxel) computed here.
    public var organicFloor: OrganicSizeCheck.Floor {
        if let rec = lattice.currentOrganicForecast?.recommendation, rec.ran {
            return OrganicSizeCheck.floor(from: rec)
        }
        return OrganicSizeCheck.floor(beadMM: printParams.strutLineWidthMM, voxelMM: solveVoxelMM)
    }

    /// ★ THE SYNTHETIC FOCI ONE WALL STATES (2026-09-05, Aesthetic only): its own
    /// count, or nil ⇒ the lattice's default (`organicSyntheticFoci`).
    public func latticeSelectableSyntheticFoci(_ ref: LatticeSelectableRef) -> Int? {
        lattice.selectableSyntheticFoci[ref.key]
    }

    /// Write one wall's synthetic-foci count. nil, 0, or a value outside 1…5
    /// CLEARS it back to the default — "no number stated" must be spellable. A wall
    /// core found to CARRY LOAD refuses the write (his rule, 2026-09-05: "it should
    /// never be able to add foci to loaded walls"; core's verdict since 2026-09-29).
    public func writeLatticeSyntheticFoci(_ ref: LatticeSelectableRef, foci: Int?) {
        guard let n = foci, OrganicSyntheticStress.fociRange.contains(n) else {
            lattice.selectableSyntheticFoci.removeValue(forKey: ref.key)
            return
        }
        guard latticeWallLoaded(ref) != true else { return }
        lattice.selectableSyntheticFoci[ref.key] = n
    }

    /// ★★ CORE'S VERDICT ON THIS WALL (maintainer, 2026-09-29, ruling 1): true = core
    /// left it alone — it carries load, no foci; false = core synthesised it — barely
    /// loaded, foci offered; nil = not measured yet. The Selections row's word and the
    /// foci offer both read this one value, so they cannot disagree.
    public func latticeWallLoaded(_ ref: LatticeSelectableRef) -> Bool? {
        lattice.selectableWallCoreDead[ref.key].map { !$0 }
    }

    /// ★★ THE JOB'S SYNTHETIC-STRESS FLAGS (maintainer, 2026-09-29, ruling 2): only under
    /// an organic Aesthetic lattice with the switch on (core refuses the keys otherwise),
    /// and then EVERY include wall — core decides on the run's own tensor which are dead
    /// and leaves a flagged wall that carries load untouched. Each wall carries its stated
    /// count, else the lattice default (4, which is also core's own default for a flagged
    /// wall with no count: `synthetic_foci = 4`, placed by core). No measurement is read,
    /// so an unmeasured wall is asked about too. nil ⇒ nothing flagged.
    /// ★ AND ONLY WITH THE SIMULATION ON (ruling 2, 2026-09-29): a saved "on" with the
    /// simulation off flags nothing (`organicSyntheticStressesActive`).
    /// ★ The new engine's Organic (his 11-18): a group's walls get made-up stresses when its Organic settings say so —
    /// Organic, Aesthetic, the page in Manual, and the group's switch on.
    public func organicSyntheticOn(group: UUID) -> Bool {
        importedFile != nil && lattice.isOrganic && (lattice.stageMode ?? .structural) == .aesthetic && latticePageManual
            && lattice.organicLook(group: group).syntheticStresses == true
    }

    public func latticeSyntheticFlags() -> OrganicSyntheticStress.SyntheticFlags? {
        guard lattice.organicSyntheticStressesActive else { return nil }
        return .init(defaultFoci: lattice.organicSyntheticFoci, stated: lattice.selectableSyntheticFoci)
    }

    /// Core's per-wall verdicts from the bake (true = core synthesised the wall),
    /// stored so the row and the offer survive a relaunch. Replaces the whole map — a
    /// wall this bake did not report reads unmeasured, never a stale verdict. Only
    /// writes when something changed.
    public func recordLatticeWallVerdicts(_ coreDead: [String: Bool]) {
        guard coreDead != lattice.selectableWallCoreDead else { return }
        lattice.selectableWallCoreDead = coreDead
    }

    public func latticeSelectableDensity(_ ref: LatticeSelectableRef,
                                         in group: UUID) -> Double? {
        if let d = lattice.selectableDensity[ref.key], d.isFinite, d > 0 { return d }
        return latticeDeclaredDensity(group)
    }

    /// Write one selectable's density. `nil` (or a non-positive value) CLEARS it
    /// back to the group's/mode's answer — "no number stated" must be spellable,
    /// because core's own sentinel for "derive it" is exactly the absence of a key.
    /// - Parameter cellMM: the face's own cell, for the AESTHETIC floor. 0 ⇒ the
    ///   certifiable band's own floor stands in.
    public func writeLatticeDensity(_ ref: LatticeSelectableRef, fraction: Double?,
                                    cellMM: Double = 0) {
        guard let f = fraction, f.isFinite, f > 0 else {
            lattice.selectableDensity.removeValue(forKey: ref.key)
            return
        }
        let limits = TopOptKit.latticeLimits(topology: lattice.topologyID)
        // ★★ TWO BANDS, BY STAGE MODE (his spec, 2026-08-24 evening: a per-face
        // density control in Aesthetic, "the low end should be the printable
        // limit… the upper limit is making it a solid").
        //
        //   STRUCTURAL: core's certifiable band, unchanged — there is no
        //     certificate outside it, and a value core would refuse must not be
        //     storable from a keypad.
        //   AESTHETIC: no certificate is claimed, so the honest bounds are the
        //     physical ones — the density at which this face's cell prints one
        //     bead, up to 1.0 (solid).
        if (lattice.stageMode ?? .structural) == .aesthetic {
            let band = latticeAestheticDensityBand(cellMM: cellMM)
            lattice.selectableDensity[ref.key] =
                Swift.min(Swift.max(f, band.lo), band.hi)
        } else {
            lattice.selectableDensity[ref.key] =
                Swift.min(Swift.max(f, limits.rhoMin), limits.rhoMax)
        }
    }

    /// ★ THE PER-FACE CELL IN FORCE (2026-08-25, the grading options): the
    /// user's own number, or nil ⇒ derived. No group fallback — a cell is a
    /// property of the face's own wall.
    public func latticeSelectableCellMM(_ ref: LatticeSelectableRef) -> Double? {
        if let v = lattice.selectableCellMM[ref.key], v.isFinite, v > 0 { return v }
        return nil
    }

    /// Write one selectable's cell (mm). nil / non-positive CLEARS back to
    /// derived — absence is core's own "derive it" sentinel, same as the
    /// density beside it. Clamped into what can exist: never past the declared
    /// depth (the bake further caps per voxel at the local wall —
    /// never-overshoot), never below two beads (no strut prints down there).
    public func writeLatticeCellMM(_ ref: LatticeSelectableRef, mm: Double?,
                                   declaredDepthMM: Double = 0) {
        guard let v = mm, v.isFinite, v > 0 else {
            lattice.selectableCellMM.removeValue(forKey: ref.key)
            return
        }
        let lo = Swift.max(0.5, 2 * printParams.strutLineWidthMM)
        let hi = declaredDepthMM > 0 ? Swift.max(lo, declaredDepthMM) : 1e3
        lattice.selectableCellMM[ref.key] = Swift.min(Swift.max(v, lo), hi)
    }

    /// ★★★ THE DIAL IS LINEAR IN STRUT WIDTH, NOT IN DENSITY (his ruling,
    /// 2026-08-25: "Make 1% be the printability floor. Make 100% be the quilt" —
    /// after "density is set to nearly double … and there's no difference").
    ///
    /// ★ MEASURED, ON HIS OWN 13 mm CELL. Mapping the dial through RHO puts most of
    /// it where nothing happens: core's strut law saturates, so
    ///
    ///     33% → Ø 3.37 mm    62% → Ø 4.99 mm    75/90/100% → Ø 4.99 mm
    ///
    /// The top 38 % of the control is mechanically dead — no setting in it can
    /// change a pixel — which is exactly the "no difference" he photographed. And
    /// the band it mapped through came back rho [0.000, 1.000] at that cell, so the
    /// printable floor and the quilt he ruled were not in force at all.
    ///
    /// So the dial's ends are the two WIDTHS he named — one extruded bead, and the
    /// width at which neighbouring struts fuse — and the percentage runs linearly
    /// between them. Every step moves the picture by the same amount, and 100 % is
    /// the fattest strut the law can actually produce rather than a number the
    /// geometry ignores.
    /// nil when the topology id has no strut law (item a, 2026-10-02): there is no width
    /// dial to show — never octet's widths under another type's name.
    public func latticeDensityBandDiametersMM(cellMM: Double) -> (lo: Double, hi: Double)? {
        Self.latticeDensityBandDiametersMM(topology: lattice.topologyID, lineWidthMM: printParams.strutLineWidthMM, cellMM: cellMM)
    }
    /// ★ notes26: the same band for a named type and print line (the Lattice page's sample reads the PAGE's type, which may
    /// not be saved yet).
    nonisolated public static func latticeDensityBandDiametersMM(topology: String, lineWidthMM: Double,
                                                                 cellMM: Double) -> (lo: Double, hi: Double)? {
        guard let lat = LatticeType.named(topology) else { return nil }
        let bead = Swift.max(0.05, lineWidthMM)
        // The law's own ceiling: what a fully dense cell of this size produces.
        let solid = 2 * lat.strutRadiusMM(relativeDensity: 1, cellMM: cellMM)
        // ★ notes29 (his notes on release 20): the quilt is the TYPE'S OWN, where its neighbouring struts fuse (core's
        // lattice_quilt_limits touch x the cell: octet 0.354, bcc 0.707, sc 1, ...), for every type the engine lays —
        // never "half the cell", an octet-style rule every type was read by (BCC + Z's footer said "density 107 %").
        // A type the engine does not lay keeps the old reading: half the cell, or the law's solid, whichever first.
        let quilt = LatticeDensityDial.limits(topology: topology).map { $0.quilt * cellMM } ?? Swift.min(cellMM / 2, solid)
        // ★ AND THE BOTTOM IS WHAT THE LAW CAN ACTUALLY DRAW. A bead is the
        // PRINTABLE floor, but on a coarse cell core's curve cannot produce a
        // strut that thin at any density — at 13 mm its thinnest is 1.18 mm — so
        // anchoring the dial at 0.45 mm spent its first tenth on a width nothing
        // can render. The floor is the thinner of the two, measured, not assumed.
        let floorRho = lat.printabilityDensityFloor(lineWidthMM: bead, cellMM: cellMM)
        let thinnest = 2 * lat.strutRadiusMM(relativeDensity: floorRho, cellMM: cellMM)
        let lo = Swift.max(bead, thinnest)
        return (Swift.min(lo, quilt * 0.5), Swift.max(quilt, lo * 2))
    }

    /// A stored density → the percent to SHOW, 1…100 across the width band.
    /// nil when the type has no strut law (item a): the drawer shows no percent.
    public func latticeDensityPercent(rho: Double, cellMM: Double) -> Double? {
        Self.latticeDensityPercent(rho: rho, cellMM: cellMM, topology: lattice.topologyID, lineWidthMM: printParams.strutLineWidthMM)
    }
    /// ★ notes26: the same percent for a named type and print line (the Lattice page's sample).
    nonisolated public static func latticeDensityPercent(rho: Double, cellMM: Double, topology: String,
                                                         lineWidthMM: Double) -> Double? {
        guard let lat = LatticeType.named(topology),
              let b = latticeDensityBandDiametersMM(topology: topology, lineWidthMM: lineWidthMM, cellMM: cellMM) else { return nil }
        guard cellMM > 0 else { return 1 }
        guard b.hi > b.lo else { return 1 }
        let d = 2 * lat.strutRadiusMM(relativeDensity: rho, cellMM: cellMM)
        let t = (d - b.lo) / (b.hi - b.lo)
        return 1 + 99 * Swift.max(0, Swift.min(1, t))
    }

    /// A typed percent → the density to STORE. The inverse of the above, through
    /// core's own curve (`relativeDensity(strutRadiusMM:)` bisects it), so the
    /// number he types is the strut he gets.
    /// nil when the type has no strut law (item a): nothing to store from a percent.
    public func latticeDensityForPercent(_ pct: Double, cellMM: Double) -> Double? {
        Self.latticeDensityForPercent(pct, cellMM: cellMM, topology: lattice.topologyID,
                                      lineWidthMM: printParams.strutLineWidthMM)
    }
    /// ★ notes28: the same inverse for a named type and print line (a type change carries each density through it).
    nonisolated public static func latticeDensityForPercent(_ pct: Double, cellMM: Double, topology: String,
                                                            lineWidthMM: Double) -> Double? {
        guard let lat = LatticeType.named(topology),
              let b = latticeDensityBandDiametersMM(topology: topology, lineWidthMM: lineWidthMM, cellMM: cellMM)
        else { return nil }
        guard cellMM > 0 else { return 0 }
        let t = Swift.max(0, Swift.min(1, (pct - 1) / 99))
        let d = b.lo + t * (b.hi - b.lo)
        let rho = lat.relativeDensity(strutRadiusMM: d / 2, cellMM: cellMM)
        return Swift.min(1, Swift.max(0, rho))
    }

    /// ★ WHERE "AUTO" SITS — his ruling: "Place Auto in the middle - whatever looks
    /// nicest (not necessarily 50%)." 45 % of the width band draws a truss with
    /// real material in it and windows still clearly open; the floor drew a wall you
    /// could see straight through, which is what made a fresh face look empty.
    public static let latticeAutoDensityPercent: Double = 45

    /// ★★★ THE AESTHETIC DENSITY BAND FOR A FACE (his ruling, 2026-08-24 night):
    /// the low end is the printable limit at that face's cell, "the max is the
    /// QUILT" — the density where the struts fuse and the windows close — never
    /// 1.0 solid. The per-face control clamps into this band, and its PERCENT is
    /// displayed relative to it: 0% = the thinnest printable lattice, 100% = the
    /// quilt. Both ends from core's own strut law, nothing invented here.
    public func latticeAestheticDensityBand(cellMM: Double)
        -> (lo: Double, hi: Double) {
        let limits = TopOptKit.latticeLimits(topology: lattice.topologyID)
        var lo = limits.rhoMin
        var hi = 1.0
        // ★ no strut law for the id (item a): core's band alone — no Swift printability floor,
        // no quilt, no octet cap
        guard let lat = LatticeType.named(lattice.topologyID) else {
            if limits.rhoMax > lo { hi = limits.rhoMax }
            return (lo, Swift.max(hi, Swift.min(1.0, lo + 1e-3)))
        }
        if cellMM > 0 {
            if printParams.strutLineWidthMM > 0 {
                let f0 = lat.printabilityDensityFloor(
                    lineWidthMM: printParams.strutLineWidthMM, cellMM: cellMM)
                if f0 > 0 { lo = f0 }
            }
            hi = lat.quiltDensityCeiling(cellMM: cellMM)
            // ★ the aesthetic ceiling (octet), unless Allow quilt — his 2026-09-12 ruling
            if !lattice.allowQuilt { hi = Swift.min(hi, lat.aestheticDensityCeiling(cellMM: cellMM)) }
        }
        if hi <= lo { hi = Swift.min(1.0, lo + 1e-3) }
        return (lo, hi)
    }

    /// ★ THE IN-PLANE EXPAND IN FORCE FOR ONE SELECTABLE (maintainer,
    /// 2026-08-17). 0 ⇒ the slab is exactly the face it came from.
    public func latticeExpandMM(_ ref: LatticeSelectableRef) -> Double {
        LatticeSlabExpand.clamp(lattice.selectableExpandMM[ref.key] ?? 0)
    }

    /// Write one selectable's in-plane expand, clamped. ZERO CLEARS it —
    /// "exactly the face" must be spellable, and it is the default every older
    /// project has.
    ///
    /// ★ AND IT MAY BE NEGATIVE (maintainer, 2026-08-17: "Can we make the
    /// expansion *also* take a negative value? I'd like to see us also be able
    /// to make it smaller in the x/y axis as well"). So the clear test is `== 0`
    /// and not `<= 0` — the old spelling would have silently discarded every
    /// shrink and left the drawer reading 0.0 mm after a leftward drag.
    ///
    /// ★ AND IT SNAPS TO ZERO (maintainer, 2026-08-17: "Please make a magnetic
    /// detent at 0 for the expansion so it is easier to 'feel' when it hits the
    /// floor"). The magnet lives HERE, on the one setter, rather than in each
    /// gesture — so the 3D knob, the drawer scrub and the keypad cannot develop
    /// three different feels, which is the defect the depth control already had
    /// once.
    public func writeLatticeExpandMM(_ ref: LatticeSelectableRef, mm: Double) {
        let v = LatticeSlabExpand.snapped(mm)
        if v == 0 { lattice.selectableExpandMM.removeValue(forKey: ref.key) }
        else { lattice.selectableExpandMM[ref.key] = v }
    }

    /// ★ ONE BAND CHIP'S CHOICE (his 2026-09-27 lattice-only chips). `key` is a
    /// `LatticeBandDecision.key`; nil CLEARS it, so the band's own rule decides again.
    /// Which value to write for a tapped segment is `LatticeBandChipLayout.treatment`
    /// — a choice equal to the rule's default is stored as no choice at all.
    public func writeLatticeBandTreatment(_ key: String, solid: Bool?) {
        if let solid { lattice.bandTreatments[key] = solid }
        else { lattice.bandTreatments.removeValue(forKey: key) }
    }

    /// ★ WHAT THE FACE CARDS MUST BE DERIVED FROM (task
    /// 2026-08-17-lattice-stage-repair §2). One entry per thing the lattice panel
    /// shows a drawer for: the group itself, and every selectable inside it that
    /// carries a lattice role — each paired with the B-rep face its slab is built
    /// on and ★ THE DEPTH IN FORCE FOR IT, resolved through the same
    /// `latticeSlabDepthMM` the 3D handle and the protection spec go through.
    ///
    /// ★ THE DEFECT THIS FUNCTION EXISTS TO REMOVE. `refreshLatticeFaceCards`
    /// previously previewed ONE face per group at the GROUP's depth, and the
    /// drawer beneath a face or region row was then handed that group card while
    /// being labelled with the selectable's own number. So the card's cell,
    /// cells-across, strut and mass were all arithmetic at a depth the row was
    /// not showing — and dragging one face's handle moved the label and nothing
    /// else. Deriving from THIS list makes the two the same number by
    /// construction.
    ///
    /// A selectable with no B-rep face behind it (a hand-placed primitive, or a
    /// region whose members have gone) contributes nothing rather than a card
    /// about a face it does not own.
    public func latticeCardInputs()
        -> [(key: String, faceID: Int, depthMM: Double, declaredDensity: Double?)] {
        var out: [(key: String, faceID: Int, depthMM: Double,
                   declaredDensity: Double?)] = []
        for g in latticeGroups where lattice.groupRoles[g.id] != nil {   // ★ B6
            // ★ NO GROUP CARD (maintainer, 2026-08-17). There used to be one more
            // entry here, keyed by the group's UUID and built from
            // `g.faces.first` at the GROUP's depth — one arbitrary face standing
            // for the whole group. It fed a drawer of cell/density/strut/
            // cells-across numbers for a slab NO PRIMITIVE OWNS and no handle can
            // drag, which is why he could never bring it into regime. It is not
            // computed at all now: the group's badge and its grams total are
            // aggregated from the SELECTABLE cards below, so there is no
            // fabricated card left for anything to read.
            for ref in latticeSelectableRefs(g) {
                guard let f = latticeCardFace(ref, in: g) else { continue }
                // ★ EACH SELECTABLE'S OWN DENSITY, not the group's — the card
                // must be derived at the number that selectable's drawer shows
                // and its region emits (maintainer, 2026-08-17).
                out.append((ref.key, Int(runFaceID(f)),
                            latticeSlabDepthMM(ref, in: g.id),
                            latticeSelectableDensity(ref, in: g.id)))
            }
        }
        return out
    }

    /// ★ THE DENSITY THIS GROUP'S CARD MUST BE DERIVED AT, or nil for AUTO
    /// (task 2026-08-17-lattice-stage-repair §1d).
    ///
    /// ★ THE DEFECT THIS REMOVES. `refreshLatticeFaceCards` never passed
    /// `declaredDensity` at all — the parameter existed on
    /// `LatticeFaceCardDerivation.card` and no shipping call site used it. So a
    /// user who set Uniform and typed a number, or dialled ONE sector on the
    /// lattice page, still read the same figure Auto showed. That is what made
    /// "the density is stuck at 5%" true in EVERY mode and narrowed the break to
    /// the app: PR 336 had already proved the per-region override reaches core's
    /// grading law (0.25 and 0.60 on two sectors at one depth, measured).
    ///
    /// The precedence is the SAME one the emitted job uses: a per-group stated
    /// density wins (`LatticeRegionEmission.density(for:role:densities:)` puts it
    /// on the wire as `relative_density`); otherwise UNIFORM mode states the
    /// single density the run generates at, which is the range's dense end
    /// (`LatticeBounds.generateRelativeDensity`, the shipped generator's own
    /// rule); otherwise AUTO, where nil means "core derives it".
    public func latticeDeclaredDensity(_ group: UUID) -> Double? {
        // A stated per-group density wins in EVERY mode — it is the number the
        // job carries as `relative_density`.
        if let stated = lattice.groupDensities[group] { return stated }
        switch lattice.densityMode {
        case .uniform:
            // The single density the run generates at — the range's dense end,
            // the shipped generator's own rule.
            return LatticeBounds.compute(
                settings: lattice,
                limits: TopOptKit.latticeLimits(topology: lattice.topologyID),
                lineWidthMM: printParams.strutLineWidthMM).generateRelativeDensity
        case .sim:
            return nil                       // core derives
        case .perRegion:
            // ★ PER REGION WITH NOTHING STATED FOR THIS ONE IS STILL AUTO, and
            // that is the honest reading: the mode says "I will state it myself",
            // not "assume a number for me". A region the user has not dialled
            // shows what core WILL derive, exactly as the sector-density rows on
            // the lattice page do, and the emitted job carries no key for it.
            return nil
        }
    }

    /// The B-rep face one selectable's slab preview is built on, or nil.
    ///
    /// A REGION is a set of faces (PR 331), and the preview walks ONE face — the
    /// region's first member, which is the face its frame is built from. That
    /// over-states a sector's held material exactly as the group card did before
    /// this task, so the mass rows are no worse; the four numbers this task is
    /// about (depth, cell, density, cells across) do not read the voxel count at
    /// all, so they are exact.
    func latticeCardFace(_ ref: LatticeSelectableRef, in g: SelectionGroup) -> FaceID? {
        switch ref {
        case let .face(_, f): return f
        case .primitive: return nil            // no B-rep face to preview
        case let .region(_, rid):
            guard let mesh = viewerMesh, let region = faceRegions.region(rid) else {
                return nil
            }
            return FaceRegionGeometry.members(of: region, in: mesh).first
        }
    }

    /// The role in force for ONE selectable (§3c) — its own override, else its
    /// group's declaration. nil ⇒ not latticed at all.
    public func latticeSelectableRole(_ ref: LatticeSelectableRef,
                                     in group: UUID) -> LatticeGroupRole? {
        LatticeSelectableRoles.role(for: ref, groupRole: latticeEligibleRoles()[group],
                                   overrides: lattice.selectableRoles)
    }

    /// ★ EVERYTHING INSIDE A GROUP THAT CAN BE LATTICED ON ITS OWN: its REGIONS
    /// (PR 331), its B-rep faces, then its manual primitives — in the selection's
    /// own order.
    ///
    /// ONE listing rule, so the row the user taps and the thing the run resolves
    /// are the same set. A per-selectable control over a list the emission does
    /// not walk would be the "decorative primitive" defect again, one level down.
    ///
    /// ★ REGIONS COME FIRST, because a region is the SUMMARY of faces the user
    /// combined: PR 331's whole point is that a 24-face union is ONE row.
    ///
    /// ★ AND A GRID SPLIT'S CHILDREN ARE FOLDED BY PR 331'S OWN FLAG (bar R12).
    /// `FaceRegionModel.roots` hides a parent's children until it is expanded, so
    /// a 10×5 split is one row here as it is one row in the Regions sheet — there
    /// is no second collapse mechanism in this panel.
    /// ★ §1(a) — A FACE COVERED BY ONE OF THIS GROUP'S REGIONS IS **NOT** A ROW.
    ///
    /// ★ THE DEFECT THIS FIXES, MEASURED ON HIS OWN PART. This function used to
    /// return the regions AND every one of the group's raw faces, unconditionally.
    /// His load group carries **22 face ids**
    /// (`evidence/2026-08-07-lattice-variants-on-screen/run_his/job.json`), so
    /// combining them into ONE region gave him **1 region row + 22 face rows =
    /// 23 rows**, each with its own Lattice/Solid/Off chips, its own depth and its
    /// own out-of-regime readout. His words: *"That's completely untennable… This
    /// was all supposed to make things EASIER for the user!"*
    ///
    /// PR 331 measured the selection cost going 22 taps → 2. The LIST never
    /// followed. It does now: a face that a region of this group already covers
    /// is that region's CHILD (`latticeRegionMemberFaces`), shown only when the
    /// region is expanded and carrying no chips of its own (§1b) — the role, the
    /// lattice choice, the depth and the verdict are the REGION's.
    public func latticeSelectableRefs(_ g: SelectionGroup) -> [LatticeSelectableRef] {
        let covered = latticeRegionCoveredFaces(g)
        return latticeRegionRefs(g)
            + g.faces.filter { !covered.contains($0) }
                     .map { LatticeSelectableRef.face(group: g.id, face: $0) }
            + force.manualPrimitives(for: g.id).map { .primitive($0.id) }
    }

    /// Every face any region of `g` resolves to — the set `latticeSelectableRefs`
    /// subtracts. Reads EVERY region of the group, not just the unfolded rows: a
    /// collapsed grid split still owns its parent's faces, and a face must not
    /// pop back up as a top-level row merely because the row holding it is shut.
    public func latticeRegionCoveredFaces(_ g: SelectionGroup) -> Set<FaceID> {
        guard viewerMesh != nil, !g.regionIDs.isEmpty else { return [] }
        // ★ THROUGH THE ONE RESOLVER — a parent whose children superseded it must
        // not also claim its faces.
        var out: Set<FaceID> = []
        for r in surfaceEffectiveRegions(of: g) {
            out.formUnion(surfaceResolvedFaces(r))
        }
        return out
    }

    /// ★ §1(a)/§1(b) — THE FACES UNDERNEATH ONE REGION ROW, as collapsed children.
    /// Display only: they inherit the region's role, depth and verdict and are
    /// given no controls, which is what "role, lattice choice, depth and verdict
    /// are per REGION" means as a property rather than as a convention.
    public func latticeRegionMemberFaces(_ rid: RegionID) -> [FaceID] {
        guard let mesh = viewerMesh, let region = faceRegions.region(rid)
        else { return [] }
        return FaceRegionGeometry.members(of: region, in: mesh)
    }

    // MARK: - ★ §6(i)/(j) — COMMITTING A SURFACE CUT

    /// The region a cut through `face` should divide: the DEEPEST live region
    /// whose members contain it, so cutting a piece that was already cut divides
    /// the piece you pointed at and not its whole parent again.
    ///
    /// Nil when the face belongs to no region yet — the caller makes one.
    public func surfaceCutTarget(face: FaceID) -> RegionID? {
        guard let mesh = viewerMesh else { return nil }
        /// How many parents a region has above it — its depth in the split tree.
        func depth(_ r: FaceRegion) -> Int {
            var d = 0, cur = r
            while let p = faceRegions.region(cur.parentID) { d += 1; cur = p }
            return d
        }
        return faceRegions.regions
            .filter { FaceRegionGeometry.members(of: $0, in: mesh).contains(face) }
            .max { depth($0) < depth($1) }?
            .id
    }

    /// ★ §6(i)/(j) — CUT A FACE IN TWO, along a plane the user aimed on the model.
    ///
    /// The cut divides the face's REGION, because a region is what carries a role,
    /// a depth and a lattice choice — a bare face id carries none of those, and
    /// LAYER 1 is never re-partitioned (a cut face is still the same CAD face, so
    /// projection and the analytic-surface lookups are untouched).
    ///
    /// If the face has no region, an IDENTITY region is made for it first and
    /// joins whichever group already owns the face, so the two halves appear as
    /// rows in that group's Selections list rather than in no list at all.
    ///
    /// Returns the two children, or [] when nothing could be cut.
    @discardableResult
    public func commitSurfaceCut(_ cut: SurfaceCut) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.cut) }   // each surface action is its own undo step (B5: sealed after too)
        guard let mesh = viewerMesh else { return [] }
        let target: RegionID
        if let existing = surfaceCutTarget(face: cut.faceID) {
            target = existing
        } else {
            let rid = faceRegions.union(faces: [cut.faceID],
                                        named: "Face \(cut.faceID)")
            // Join the group that already owns the face, if one does.
            if let g = selection.groups.first(where: { $0.faces.contains(cut.faceID) }) {
                selection.addRegions([rid], to: g.id)
            }
            target = rid
        }
        let kids = faceRegions.splitManual(target, point: cut.point, normal: cut.normal)
        // ★ AND A HALF THAT FELL INTO SEPARATE PATCHES BECOMES SEPARATE PIECES
        // (maintainer, 2026-08-16: "If a cut leaves a small piece alone, it should
        // be its own part … even if it's a tiny piece"). Cutting an L, a C or an
        // arc off-centre leaves one side of the plane holding the body of the face
        // AND a scrap round the far end, with nothing joining them; sharing a region
        // they would share a role, a depth and one row in Selections, and the scrap
        // could never be given its own.
        //
        // Returns the DEEPEST live pieces, so the caller selects and the lattice
        // receives what the user can actually see as separate.
        var leaves: [RegionID] = []
        for k in kids {
            let detached = faceRegions.splitDetached(k, in: mesh)
            leaves += detached.isEmpty ? [k] : detached
        }
        if !kids.isEmpty { objectWillChange.send() }
        return leaves
    }

    // MARK: - ★ §6/§7 — THE REST OF THE SURFACE TOOLSET
    //
    // ★ EVERY MECHANISM BELOW ALREADY EXISTED AND HAD NO CONTROL SURFACE. PR 331
    // built union, the filter, the grid split and the sliver guard, and reached
    // them only from the Regions sheet — so on the page the maintainer actually
    // works on, they did not exist ("Where are all the other tools? Union?
    // Pattern?"). These are the entry points the Surface panel calls; the work is
    // the wiring, not the geometry.

    /// ★ §6(c)/(d) — THE FACES LIKE THIS ONE. A filter DERIVED from a tapped face,
    /// never a stored id list: PR 331 measured that storing the matches turns a
    /// union into "a stale id list wearing a filter's clothes", and a simulated CAD
    /// edit grew a 24-face union to 32.
    ///
    /// Two rules, in order:
    ///   * a SMALL face flanked by larger ones is a blend — the signature §2(a)
    ///     measured, and the one that finds fillets and chamfers together.
    ///   * otherwise, the same analytic KIND (plane with plane, bore with bore).
    public func surfaceSimilarFilter(to face: FaceID) -> RegionFilter? {
        guard let mesh = viewerMesh else { return nil }
        let areas = FaceRegionGeometry.faceAreas(in: mesh)
        guard let a = areas[face], a > 0 else { return nil }
        let sorted = areas.values.filter { $0 > 0 }.sorted()
        guard !sorted.isEmpty else { return nil }
        let median = sorted[sorted.count / 2]

        // ── 1. A BORE: the same kind AND the same radius ────────────────────
        //
        // ★ "ALL THE M3 HOLES" IS THE QUESTION, not "every cylinder". Kind alone
        // caught all 12 cylinders on his part regardless of size, which lumps a
        // 1.5 mm bore in with a 40 mm fillet.
        //
        // ★ AND THIS COMES FIRST, BEFORE THE BLEND RULE. A small bore is still a
        // BORE: measured, a 9 mm² cylinder fell through the blend branch and
        // matched 19 faces — every small feature on the part — when what was
        // wanted was the other holes of its size.
        if let g = mesh.faceGeometry(face), g.kind == .cylinder,
           g.cylinderRadiusMM > 0 {
            var f = RegionFilter()
            f.kind = "cylinder"
            f.cylinderRadiusMM = g.cylinderRadiusMM
            // Loose enough for tessellation noise, tight enough to separate the
            // drill sizes a part actually uses.
            f.cylinderRadiusTolMM = max(0.05, g.cylinderRadiusMM * 0.05)
            return f
        }

        // ── 2. A BLEND: small, and flanked by larger faces ──────────────────
        //
        // The signature §2(a) measured. "Small FOR THIS PART" — the threshold is
        // read off the part rather than guessed in millimetres.
        if a < median * 0.5 {
            return RegionFilter.blend(maxAreaMM2: a * 1.5)
        }

        // ── 3. ANYTHING ELSE: the same kind AND a comparable size ───────────
        //
        // ★ KIND ALONE IS NOT SIMILARITY. Measured on his part: tapping the
        // largest plane matched 36 of 78 faces — 46% of the model — and the
        // largest `other` matched 30. "Every plane" is not what a person means by
        // "the ones like this"; a face of comparable SIZE is. The band is
        // generous (half to double) because a person means "about this big", not
        // a tolerance.
        var f = RegionFilter()
        switch mesh.faceGeometry(face)?.kind {
        case .plane:    f.kind = "plane"
        case .cylinder: f.kind = "cylinder"
        default:        f.kind = "other"
        }
        f.minAreaMM2 = a * 0.5
        f.maxAreaMM2 = a * 2.0
        return f
    }

    /// ★ §6(c) — ISOLATE THE MATCHES: make them their own face, disconnected from
    /// every other region that held them. See `FaceRegionModel.isolate`.
    @discardableResult
    public func commitSurfaceIsolate(_ filter: RegionFilter,
                                     named name: String) -> RegionID? {
        commitSurfaceIsolate(faces: viewerMesh.map { FaceRegionGeometry.match(filter, in: $0) } ?? [],
                             named: name).first
    }

    /// ★ ISOLATE A SET OF FACES — ONE PIECE PER *CONNECTED* GROUP OF THEM.
    ///
    /// Maintainer, 2026-08-16: "When cutting similar pieces, if they are *not*
    /// directly attached to one another, they should separate into isolated pieces.
    /// E.g. … 3 isolated faces that are considered similar; they should be cut into
    /// 3 separate faces, each individually selectable. However, if multi-select
    /// connects the pieces, then they are all made into a single face group."
    ///
    /// That rule is exactly connectivity, and it is the same rule a CUT already
    /// follows (`SurfaceComponents`): things that do not touch are not one thing.
    /// Faces that DO touch — including two different "kinds" brought together by a
    /// multi-select — stay one piece, because they are one piece.
    ///
    /// Returns the new regions, outermost first by size. Empty when nothing matched.
    @discardableResult
    public func commitSurfaceIsolate(faces: [FaceID],
                                     named name: String) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.isolate) }
        guard let mesh = viewerMesh, !faces.isEmpty else { return [] }

        // ★ CONNECTED GROUPS OF THE SELECTED FACES. Adjacency is face-level and
        // already derived for the loop walk; here it is restricted to the selection,
        // so "connected" means connected THROUGH THE SELECTION and not through the
        // rest of the part.
        let wanted = Set(faces)
        let adjacency = SurfaceComponents.faceAdjacency(in: mesh)
        var seen: Set<FaceID> = []
        var clusters: [[FaceID]] = []
        for f in faces.sorted() where !seen.contains(f) {
            var stack = [f], group: [FaceID] = []
            seen.insert(f)
            while let cur = stack.popLast() {
                group.append(cur)
                for n in adjacency[cur] ?? []
                where wanted.contains(n) && !seen.contains(n) {
                    seen.insert(n)
                    stack.append(n)
                }
            }
            clusters.append(group.sorted())
        }
        guard !clusters.isEmpty else { return [] }

        var out: [RegionID] = []
        for (k, cluster) in clusters.sorted(by: { $0.count > $1.count }).enumerated() {
            let label = clusters.count == 1 ? name : "\(name) \(k + 1)"
            if let rid = faceRegions.isolate(faces: cluster, named: label, in: mesh) {
                out.append(rid)
            }
        }
        // ★ AN ISOLATED PIECE JOINS NOTHING (maintainer, 2026-08-16: "The isolated
        // face was not selectable on its own and when I accidentally selected the
        // face next to it, it was part of the group of faces that were highlighted.
        // These must be selectable and cannot be part of a group").
        //
        // ★ AND THE OLD BEHAVIOUR WAS SELF-CONTRADICTORY. Isolating means
        // "disconnect this from everything it is currently connected with" — and
        // then it ADDED the new region to the very group those faces came from. So
        // the piece was disconnected at the REGION layer and still owned at the
        // GROUP layer: tapping its neighbour lit it, because they were groupmates.
        //
        // Disconnecting means both. The faces leave every group, the regions join
        // none, and each piece stands alone — selectable on the Topology page, ready
        // to be given to whichever group the user chooses.
        if !out.isEmpty {
            for g in selection.groups { selection.removeFaces(faces, from: g.id) }
        }
        syncForceGroups()   // ★ B6: both lists
        objectWillChange.send()
        return out
    }

    /// ★ APPLY A CUT TO EVERY FACE IN A SELECTION (maintainer, 2026-08-16: "The
    /// select-similar should only be to add a tool's action to all the similar
    /// faces or to cut them out as a group/individual faces").
    ///
    /// Each face is cut through ITS OWN centre along ITS OWN frame, rotated by the
    /// same angle — so "cut all of these in half the same way" means the same thing
    /// on each of them rather than one plane swept across the part.
    @discardableResult
    public func commitSurfaceCut(faces: [FaceID], rotationDegrees: Double = 0,
                                 offsetMM: Double = 0) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.cut) }   // B5: the whole batch is one edit, one Undo
        guard let mesh = viewerMesh, !faces.isEmpty else { return [] }
        var out: [RegionID] = []
        for f in faces.sorted() {
            guard let base = SurfaceCut.centred(onFace: f, in: mesh) else { continue }
            out += commitSurfaceCut(base.rotated(by: SurfaceCut.settle(rotationDegrees))
                                        .moved(byMM: offsetMM))
        }
        return out
    }

    /// ★ AND A PATTERN TO EVERY FACE IN A SELECTION. Same grid on each face, in
    /// each face's own frame — a face the grid does not fit is skipped rather than
    /// failing the whole batch, and the count says how many took it.
    @discardableResult
    public func commitSurfacePattern(faces: [FaceID], columns: Int, rows: Int,
                                     rotationDegrees: Double = 0) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.pattern) }   // B5: the whole batch is one edit, one Undo
        guard viewerMesh != nil, !faces.isEmpty else { return [] }
        var out: [RegionID] = []
        for f in faces.sorted() {
            out += commitSurfacePattern(face: f, columns: columns, rows: rows,
                                        rotationDegrees: rotationDegrees)
        }
        return out
    }

    /// ★ TAKE ONE PIECE OUT OF A GROUP THAT HOLDS ITS WHOLE.
    ///
    /// Maintainer, 2026-08-16: "I attempted to cut out one of the faces of the 3
    /// isolated/grouped faces above and it didn't disconnect it. Instead, it made it
    /// not be able to be de-selectable/re-selectable."
    ///
    /// ★ WHY IT FROZE. A group holds REGIONS, and a region that has been cut is
    /// represented by its CHILDREN (`surfaceEffectiveRegions`). So a group holding
    /// the PARENT contains every child implicitly. Removing one child from the group
    /// therefore changed nothing at all — the parent still spoke for it — and the
    /// piece stayed lit whatever was tapped. Adding it back did nothing either. From
    /// the outside: frozen.
    ///
    /// The fix is to make the implicit explicit exactly when it stops being true:
    /// replace the ancestor with the pieces it stands for, and then the one piece
    /// can leave on its own.
    public func surfaceDetachPiece(_ piece: RegionID, from group: UUID) {
        guard let g = selection.groups.first(where: { $0.id == group }) else { return }

        // Every ancestor of `piece` that the group holds, nearest first.
        var ancestors: [RegionID] = []
        var cur = faceRegions.region(piece)?.parentID ?? -1
        var guard_ = 0
        while let r = faceRegions.region(cur), guard_ < faceRegions.regions.count {
            guard_ += 1
            if g.regionIDs.contains(r.id) { ancestors.append(r.id) }
            cur = r.parentID
        }
        for ancestor in ancestors {
            // What the ancestor actually stands for, minus the piece leaving.
            let stands = surfaceEffectiveRegions(from: ancestor).filter { $0 != piece }
            selection.removeRegions([ancestor])
            if !stands.isEmpty { selection.addRegions(stands, to: group) }
        }
        selection.removeRegions([piece])
        syncForceGroups()   // ★ B6: both lists
        objectWillChange.send()
    }

    /// How many faces a filter matches right now — shown BEFORE the union is made,
    /// so "select similar" is never a leap.
    public func surfaceMatchCount(_ filter: RegionFilter) -> Int {
        guard let mesh = viewerMesh else { return 0 }
        return FaceRegionGeometry.match(filter, in: mesh).count
    }

    /// ★ §6(c) — UNION THE FACES THE USER PICKED into ONE region.
    ///
    /// A HAND-PICKED union stores its members explicitly and carries no filter:
    /// PR 331's rule is that the filter IS the membership when one exists, and
    /// `add` holds only what was tapped in on top of it. With no filter, `add` is
    /// the whole membership, which is exactly what a multi-select means.
    /// The region a face belongs to, creating an identity one if it has none —
    /// so a tool that works on PIECES always has a piece to work with.
    @discardableResult
    public func surfaceEnsureRegion(for face: FaceID) -> RegionID? {
        guard viewerMesh != nil else { return nil }
        if let existing = surfaceCutTarget(face: face) { return existing }
        let rid = faceRegions.union(faces: [face], named: "Face \(face)")
        if let g = selection.groups.first(where: { $0.faces.contains(face) }) {
            selection.addRegions([rid], to: g.id)
        }
        objectWillChange.send()
        return rid
    }

    /// ★ UNION PIECES. The members are the union of the sources' member faces.
    ///
    /// ★ A LIMIT WORTH STATING: a region is `faces ∩ (intersection of half-spaces)`,
    /// so the union of two DISJOINT halves of one face is not expressible in this
    /// model — an intersection cannot describe "either side". Unioning two halves
    /// of the same face therefore yields that whole face back, which is coherent
    /// and explainable; unioning pieces of DIFFERENT faces does what it says.
    /// ★ NOT IMPLEMENTED, DELIBERATELY. See `SurfaceUnion`: the only union today's
    /// `FaceRegion` can express absorbs WHOLE FACES — pieces the user never picked —
    /// and that must never happen. The region shape needs a `parts` list first, plus
    /// expansion at the two emission sites. Returning nil keeps the confirm disabled
    /// rather than shipping the wrong behaviour quietly.
    /// ★ his iPad 11-22 (img 7-10): he unioned Group 2's faces on the Lattice stage and the union turned Protect's green, could
    /// not be added, and stayed green when its row went — it had joined TOPOLOGY's group that held a piece (Group C, Protect),
    /// never his lattice Group 2. "It should have automatically added the unioned faces to the group if the rest of the faces
    /// were part of the group. They shouldn't be a completely different colour, randomly." Now the union joins the group OF
    /// THE STAGE BEING EDITED (`latticeStage`: the Lattice stage's list) that held most of its pieces (his yes 11-22: mixed
    /// pieces go to the group most were in), its pieces leave that group (the union speaks for them), and the other stage's
    /// list is left exactly as it was.
    @discardableResult
    public func commitSurfaceUnion(_ u: SurfaceUnion, latticeStage: Bool = false) -> RegionID? {
        beginFaceEdit(); defer { endFaceEdit(.union) }   // each surface action is its own undo step (B5: sealed after too)
        guard viewerMesh != nil, u.hasEnoughToCombine else { return nil }
        let onLattice = latticeStage && usesLatticeList
        var list = onLattice ? latticeList : selection
        let home = unionHome(u.pieces, among: list.groups)   // read before the union speaks for its pieces
        guard let rid = faceRegions.unionOfParts(u.pieces,
                                                 named: "Union of \(u.count)")
        else { return nil }
        // The union joins that group, so it appears in the Selections list where a role and a depth can be given to it.
        if let h = home, let g = list.groups.first(where: { $0.id == h }) {
            let pieces = Set(u.pieces)
            list.setRegions(g.regionIDs.filter { !pieces.contains($0) } + [rid], for: h)
            if onLattice { latticeList = list } else { selection = list }
        }
        objectWillChange.send()
        return rid
    }

    /// The group of `groups` that holds most of these pieces — by a region (the piece, or the face it was cut from) or by
    /// every face of the piece; nil when none holds any. A tie goes to the first in the list.
    func unionHome(_ pieces: [RegionID], among groups: [SelectionGroup]) -> UUID? {
        var best: (id: UUID, n: Int)?
        for g in groups {
            let held = Set(surfaceEffectiveRegions(of: g, among: groups)), faces = Set(g.faces)
            let n = pieces.filter { p in
                if held.contains(p) { return true }
                let f = surfaceResolvedFaces(p)
                return !f.isEmpty && f.allSatisfy { faces.contains($0) }
            }.count
            if n > 0, n > (best?.n ?? 0) { best = (g.id, n) }
        }
        return best?.id
    }

    /// The list a group belongs to: the Lattice stage's (when it is there and the group is not Topology's identical twin), or
    /// Topology's. A piece is claimed only by the groups of its own list (his 11-22: the two lists are independent).
    func listHolding(_ g: SelectionGroup) -> [SelectionGroup] {
        guard usesLatticeList, let l = lattice.latticeList?.groups, l.contains(g), !selection.groups.contains(g)
        else { return selection.groups }
        return l
    }

    /// Every face a region resolves to, following a union down to its parts.
    public func surfaceResolvedFaces(_ id: RegionID) -> [FaceID] {
        guard let mesh = viewerMesh else { return [] }
        var out: Set<FaceID> = []
        for leaf in faceRegions.resolvedLeaves(id) {
            guard let r = faceRegions.region(leaf) else { continue }
            out.formUnion(FaceRegionGeometry.members(of: r, in: mesh))
        }
        return out.sorted()
    }

    @discardableResult
    public func commitSurfaceUnion(faces: [FaceID]) -> RegionID? {
        guard viewerMesh != nil, !faces.isEmpty else { return nil }
        let rid = faceRegions.union(faces: faces,
                                    named: faces.count > 1
                                        ? "Union of \(faces.count)" : "Face \(faces[0])")
        if let g = selection.groups.first(where: { g in
            faces.contains { g.faces.contains($0) }
        }) {
            selection.addRegions([rid], to: g.id)
        }
        objectWillChange.send()
        return rid
    }

    /// ★ §6(c) — UNION the faces a filter matches into ONE region. The FILTER is
    /// stored, not its matches, and `filterMatchedAtAuthor` records the count so a
    /// later CAD edit is REPORTED as drift rather than absorbed silently.
    @discardableResult
    public func commitSurfaceUnion(_ filter: RegionFilter, named name: String) -> RegionID? {
        guard let mesh = viewerMesh else { return nil }
        let matched = FaceRegionGeometry.match(filter, in: mesh)
        guard !matched.isEmpty else { return nil }
        let rid = faceRegions.union(faces: [], named: name, filter: filter,
                                    matchedAtAuthor: matched.count)
        if let g = selection.groups.first(where: { g in
            matched.contains { g.faces.contains($0) }
        }) {
            selection.addRegions([rid], to: g.id)
        }
        objectWillChange.send()
        return rid
    }

    /// ★ §7 — THE PATTERN TOOL: split a face into an n x m grid in its OWN frame,
    /// refusing before it manufactures anything smaller than the smallest face the
    /// CAD itself produced (`kRegionSliverFloorVoxels` = 16 — the size of his own
    /// faces 41-47 at resolution 128).
    ///
    /// Returns the verdict WITHOUT splitting, so the panel can show the smallest
    /// piece and the refusal reason while the user is still choosing n and m.
    /// `piece` is the region the pattern divides — the one that was TAPPED. It is
    /// passed in rather than looked up: `surfaceCutTarget` returns the DEEPEST
    /// region holding the face, which after a cut is one particular half and not
    /// necessarily the half under the finger. Reading it here put the grid on the
    /// wrong piece — "the pattern doesn't go to the selected face".
    public func surfacePatternPreview(face: FaceID, columns: Int, rows: Int,
                                      rotationDegrees: Double = 0,
                                      piece: RegionID? = nil)
        -> (cells: [FaceRegionGeometry.GridCell], verdict: SliverVerdict)? {
        guard let mesh = viewerMesh else { return nil }
        // ★ B8 (row 37, P5): the bar counts cut lines from 0 — one column by one row cuts nothing
        if columns <= 1 && rows <= 1 {
            return ([], SliverVerdict(ok: false, minCellVoxels: 0, emptyCells: 0, memberVoxels: 0, maxCellsBudget: 0,
                                      floorVoxels: kRegionSliverFloorVoxels, reason: PatternHole.nothingToCut))
        }
        // ★ §7 — THE GRID RUNS ALONG THE SHAPE. The frame's own axes come from the
        // member vertices' principal direction, which is pulled off by wherever the
        // tessellation is dense; the face's longest STRAIGHT EDGE is what a person
        // means by "in line with it". The user's own rotation is added on top, so
        // the automatic answer is a starting point and never a verdict.
        let frame = FaceRegionGeometry.frame(members: [face], in: mesh)
            .rotatedInPlane(byDegrees:
                SurfacePatternAxis.alignmentDegrees(face: face, in: mesh)
                    + rotationDegrees,
                members: [face], in: mesh)
        // ★ EQUAL AREA, not equal parameter — see `SurfacePatternAxis.areaCells`.
        // Even steps across the frame's extent leave the last column a sliver on
        // any face that is not a rectangle.
        // ★ CONFINED TO THE SELECTED PIECE. A pattern on one half of a cut face
        // divides THAT HALF; measuring over the whole face made the count disagree
        // with the drawing.
        let target = (piece ?? surfaceCutTarget(face: face))
            .flatMap { faceRegions.region($0) }
        // ★★ A UNION IS DIVIDED WHOLE (2026-10-08): the grid is laid on the tapped face, inside the
        // union's leaf under the finger, and its cells reach every part (`surfacePatternUnionPricing`)
        let unionLeaf: FaceRegion? = target.flatMap { t in
            guard t.isUnionOfParts else { return nil }
            return faceRegions.resolvedLeaves(t.id).compactMap { faceRegions.region($0) }
                .first { FaceRegionGeometry.members(of: $0, in: mesh).contains(face) }
        }
        // ★ AND SAY WHY WHEN IT REFUSES, IN ITS OWN WORDS. The grid used to answer
        // `[]` for every failure and the panel guessed one message — "Too many
        // pieces for this face" — which was wrong for the case that actually bites
        // on a curve ("170° per piece is too wide to cut with a plane"). The
        // geometry knows why; it now says so.
        let cells: [FaceRegionGeometry.GridCell]
        let within = unionLeaf?.cuts ?? target?.cuts ?? []
        // ★ B8 (row 37, the reviewer's 11-09 ruling (b)): a FLAT face's grid is straight — square to its longest edge,
        // turned by Rotate (`PatternFlat`); the walk below never read the frame, and on a plate it ran corner to corner
        switch surfacePatternIsFlat(face: face)
            ? PatternFlat.cells(face: face, frame: frame, columns: columns, rows: rows, in: mesh, within: within)
            : SurfacePatternAxis.grid(face: face, frame: frame,
                                       columns: columns, rows: rows, in: mesh,
                                       within: within) {
        case .success(let c):
            cells = c
        case .failure(let refusal):
            return ([], SliverVerdict(ok: false, minCellVoxels: 0, emptyCells: 0,
                                      memberVoxels: 0,
                                      maxCellsBudget: columns * rows,
                                      floorVoxels: kRegionSliverFloorVoxels,
                                      reason: refusal.reason))
        }
        guard !cells.isEmpty else {
            return ([], SliverVerdict(ok: false, minCellVoxels: 0, emptyCells: 0,
                                      memberVoxels: 0,
                                      maxCellsBudget: columns * rows,
                                      floorVoxels: kRegionSliverFloorVoxels,
                                      reason: "Too many pieces for this face."))
        }
        // ★ PRICED AT THE RUN'S OWN SPACING, so the panel refuses with the number
        // the run would — the same path the Regions sheet prices against.
        let spacing = surfaceVoxelSpacingMM(mesh)
        // ★★ a union: every cell priced over EVERY part it reaches, not the tapped face alone (the
        // defect: one face priced, ✓ enabled, cells holding nothing — SurfaceUnionDefectControlTests)
        if let t = target, t.isUnionOfParts {
            let u = surfacePatternUnionPricing(union: t.id, cells: cells, spacingMM: spacing, mesh: mesh)
            return (cells, FaceRegionModel.checkSliver(cellVoxels: u.perCell, memberVoxels: u.member))
        }
        let per = FaceRegionGeometry.cellVoxelCounts(members: [face], in: mesh,
                                                     cells: cells, spacingMM: spacing)
        let member = FaceRegionGeometry.memberVoxelEstimate(members: [face], in: mesh,
                                                            spacingMM: spacing)
        let verdict = FaceRegionModel.checkSliver(cellVoxels: per, memberVoxels: member)
        return (cells, verdict)
    }

    /// ★★ A UNION'S PATTERN, PRICED (2026-10-08). Each leaf the union resolves to is cut by every
    /// cell (the leaf's own cuts AND the cell's): `perLeaf[leaf][k]` is the surface of leaf ∩ cell k
    /// in mm², `perCell` the cell's voxels summed over the leaves, `member` the leaves' own voxels.
    func surfacePatternUnionPricing(union id: RegionID, cells: [FaceRegionGeometry.GridCell],
                                    spacingMM: Double, mesh: ViewerMesh)
        -> (perCell: [Int], member: Int, perLeaf: [RegionID: [Double]]) {
        var areas = [Double](repeating: 0, count: cells.count)
        var memberArea = 0.0
        var perLeaf: [RegionID: [Double]] = [:]
        for leaf in faceRegions.resolvedLeaves(id) {
            guard let l = faceRegions.region(leaf) else { continue }
            let members = FaceRegionGeometry.members(of: l, in: mesh)
            let clipped = cells.map { FaceRegionGeometry.GridCell(i: $0.i, j: $0.j, cuts: l.cuts + $0.cuts, drawn: $0.drawn) }
            let a = FaceRegionGeometry.cellAreas(members: members, in: mesh, cells: clipped, spacingMM: spacingMM)
            perLeaf[leaf] = a.perCell
            for k in areas.indices { areas[k] += a.perCell[k] }
            let own = FaceRegionGeometry.cellAreas(members: members, in: mesh,
                                                   cells: [FaceRegionGeometry.GridCell(i: 0, j: 0, cuts: l.cuts)],
                                                   spacingMM: spacingMM)
            memberArea += own.perCell.first ?? 0
        }
        let voxelArea = Swift.max(spacingMM * spacingMM, 1e-12)
        return (areas.map { Int(($0 / voxelArea).rounded()) }, Int((memberArea / voxelArea).rounded()), perLeaf)
    }

    /// Commit the pattern. Refuses on a failing verdict — the guard is not advisory.
    @discardableResult
    public func commitSurfacePattern(face: FaceID, columns: Int, rows: Int,
                                     rotationDegrees: Double = 0,
                                     piece: RegionID? = nil) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.pattern) }   // each surface action is its own undo step (B5: sealed after too)
        guard let p = surfacePatternPreview(face: face, columns: columns, rows: rows,
                                            rotationDegrees: rotationDegrees,
                                            piece: piece),
              p.verdict.ok else { return [] }
        return surfacePatternSplit(face: face, piece: piece, cells: p.cells)
    }

    /// ★ B8 (row 37): whether the Pattern lays a straight grid on this face (a flat one: `CutAim.isFlat`, the Cut tool's
    /// own test), which Rotate turns. A curve keeps the arc grid, which follows its bend.
    public func surfacePatternIsFlat(face: FaceID) -> Bool {
        guard let mesh = viewerMesh else { return false }
        return CutAim.isFlat(face, in: mesh)
    }

    // MARK: ★ B8 (row 37) — THE PATTERN ON A HOLE (`PatternHole`): lines round the bore's own axis, rings down it

    /// ★ The bore a Pattern tap aims at: the tapped face (or piece) when it is a hole — CutAim's test — else nil, and the face
    /// keeps the grid above. A union of parts keeps that grid too.
    public func surfacePatternBore(face: FaceID, piece: RegionID? = nil) -> PatternHole.Bore? {
        guard let mesh = viewerMesh else { return nil }
        let target = piece ?? surfaceCutTarget(face: face)
        if let t = target.flatMap({ faceRegions.region($0) }), t.isUnionOfParts { return nil }
        guard let aim = CutAim.make(face: face, piece: target, regions: faceRegions, mesh: mesh) else { return nil }
        return PatternHole.bore(aim, points: CutAim.points(face: face, piece: target, regions: faceRegions, mesh: mesh))
    }

    /// ★ n around × m down on a hole, priced as the grid above is (the run's own spacing, inside the tapped piece). Nil when
    /// the face is not a hole. Both counts cutting nothing is refused with the bar's own words (`PatternHole.nothingToCut`).
    public func surfacePatternPreview(face: FaceID, around: Int, down: Int, piece: RegionID? = nil)
        -> (cells: [FaceRegionGeometry.GridCell], verdict: SliverVerdict)? {
        guard let mesh = viewerMesh, let bore = surfacePatternBore(face: face, piece: piece) else { return nil }
        let within = (piece ?? surfaceCutTarget(face: face)).flatMap { faceRegions.region($0)?.cuts } ?? []
        switch PatternHole.cells(bore, around: around, down: down) {
        case .failure(let r):
            return ([], SliverVerdict(ok: false, minCellVoxels: 0, emptyCells: 0, memberVoxels: 0, maxCellsBudget: 0,
                                      floorVoxels: kRegionSliverFloorVoxels, reason: r.reason))
        case .success(let cells):
            let spacing = surfaceVoxelSpacingMM(mesh)
            let priced = cells.map { FaceRegionGeometry.GridCell(i: $0.i, j: $0.j, cuts: within + $0.cuts, drawn: $0.drawn) }
            let per = FaceRegionGeometry.cellVoxelCounts(members: [face], in: mesh, cells: priced, spacingMM: spacing)
            let member = within.isEmpty
                ? FaceRegionGeometry.memberVoxelEstimate(members: [face], in: mesh, spacingMM: spacing)
                : FaceRegionGeometry.cellVoxelCounts(members: [face], in: mesh,
                                                     cells: [FaceRegionGeometry.GridCell(i: 0, j: 0, cuts: within)],
                                                     spacingMM: spacing).first ?? 0
            return (cells, FaceRegionModel.checkSliver(cellVoxels: per, memberVoxels: member))
        }
    }

    /// Commit the hole's pattern. Refuses on a failing verdict, as the grid above does.
    @discardableResult
    public func commitSurfacePattern(face: FaceID, around: Int, down: Int, piece: RegionID? = nil) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.pattern) }   // one edit, one Undo
        guard let p = surfacePatternPreview(face: face, around: around, down: down, piece: piece),
              p.verdict.ok else { return [] }
        return surfacePatternSplit(face: face, piece: piece, cells: p.cells)
    }

    /// And to every bore carried from Select similar (each on its own axis); a face that is not a hole, or that the counts do
    /// not fit, is skipped.
    @discardableResult
    public func commitSurfacePattern(faces: [FaceID], around: Int, down: Int) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.pattern) }   // the whole batch is one edit, one Undo
        guard viewerMesh != nil, !faces.isEmpty else { return [] }
        var out: [RegionID] = []
        for f in faces.sorted() { out += commitSurfacePattern(face: f, around: around, down: down) }
        return out
    }

    /// The split both patterns end in: the tapped piece (or the face's own region, made and grouped as its face is) cut by
    /// the cells; a union of parts split whole.
    private func surfacePatternSplit(face: FaceID, piece: RegionID?, cells: [FaceRegionGeometry.GridCell]) -> [RegionID] {
        let splitTarget = piece ?? surfaceCutTarget(face: face) ?? {
            let rid = faceRegions.union(faces: [face], named: "Face \(face)")
            if let g = selection.groups.first(where: { $0.faces.contains(face) }) {
                selection.addRegions([rid], to: g.id)
            }
            return rid
        }()
        // ★★ a union is split WHOLE (2026-10-08): every part cut by the same cells, one union per cell
        if let u = faceRegions.region(splitTarget), u.isUnionOfParts, let mesh = viewerMesh {
            let pricing = surfacePatternUnionPricing(union: u.id, cells: cells,
                                                     spacingMM: surfaceVoxelSpacingMM(mesh), mesh: mesh)
            let kids = faceRegions.splitUnion(u.id, cells: cells) { leaf, k in
                (pricing.perLeaf[leaf]?[k] ?? 0) > 1e-9
            }
            if !kids.isEmpty { objectWillChange.send() }
            return kids
        }
        let kids = faceRegions.splitGrid(splitTarget, cells: cells)
        if !kids.isEmpty { objectWillChange.send() }
        return kids
    }

    /// One voxel, in mm, at the run's own resolution — the same derivation
    /// `FaceRegionSheetModel` uses, so the two surfaces price a split identically.
    private func surfaceVoxelSpacingMM(_ mesh: ViewerMesh) -> Double {
        let b = mesh.bounds
        let span = Double(max(b.max.x - b.min.x,
                              max(b.max.y - b.min.y, b.max.z - b.min.z)))
        let n = quality.resolution
        return n > 0 ? span / Double(n) : 0
    }

    /// ★ A FACE LOOP STOPS AT A PIECE THAT HAS BEEN MADE ITS OWN.
    ///
    /// Maintainer, 2026-08-16: "I select-similar'd the curved face … I couldn't
    /// select the face. I selected the face next to it, and it was automatically
    /// selected with it … it should be its own isolated face."
    ///
    /// ★ WHY IT CAME ALONG. `FaceTopology.loop` walks the run of connected CURVED
    /// faces — the "tap inside a bore and get the whole tube" rule — and it is pure
    /// geometry: it has never heard of regions. His isolated band is curved and
    /// touches other curved faces, so tapping ANY of them swept it up, whatever the
    /// region layer said. Isolating had worked perfectly and was then overruled one
    /// layer down.
    ///
    /// ★ AND THE FIX BELONGS HERE, NOT IN THE WALK. `FaceTopology` is geometry and
    /// should stay geometry; what a face BELONGS to is layer 2, and this is layer
    /// 2's veto over what the walk proposes.
    ///
    /// The rule is exact: a loop member is kept only if it is covered by the SAME
    /// regions as the face that was tapped. So an isolated set of several faces
    /// still selects together (they share their region), a face in no region still
    /// loops with other faces in no region, and a piece that has been made its own
    /// is never dragged in by a neighbour.
    public func surfaceLoopRespectingRegions(_ loop: [FaceID],
                                             from face: FaceID) -> [FaceID] {
        guard let mesh = viewerMesh, loop.count > 1, !faceRegions.isEmpty
        else { return loop }
        func owners(_ f: FaceID) -> Set<RegionID> {
            var out: Set<RegionID> = []
            for r in faceRegions.regions
            where FaceRegionGeometry.members(of: r, in: mesh).contains(f) {
                out.insert(r.id)
            }
            return out
        }
        let mine = owners(face)
        return loop.filter { $0 == face || owners($0) == mine }
    }

    /// ★ THE FACE SETS A UNION HAS WELDED INTO ONE — what the wireframe must stop
    /// drawing an edge between. See `SurfaceWireframe.edges(of:welded:)`.
    ///
    /// A region with two or more member faces and NO cuts is a union of whole
    /// faces, however it was made — tapped in by hand, combined from a similar
    /// filter, or built from parts. A region WITH cuts is a piece, and its edge to
    /// a neighbour is still a real boundary for the rest of the face it came from,
    /// so pieces contribute nothing here.
    public func surfaceWeldedFaces() -> [Set<FaceID>] {
        guard let mesh = viewerMesh else { return [] }
        var out: [Set<FaceID>] = []
        for r in faceRegions.regions {
            var faces: Set<FaceID> = []
            for leaf in faceRegions.resolvedLeaves(r.id) {
                guard let part = faceRegions.region(leaf), !part.isCut else { continue }
                faces.formUnion(FaceRegionGeometry.members(of: part, in: mesh))
            }
            if faces.count >= 2 { out.append(faces) }
        }
        return out
    }

    // MARK: - ★ THE SURFACE STAGE'S SCRATCHPAD (leave without saving = revert)

    /// Snapshot what a Surface session can throw away. See `SurfaceScratch`.
    public func surfaceCaptureScratch() -> SurfaceScratch {
        SurfaceScratch.capture(regions: faceRegions, selection: selection, force: force)
    }

    /// Whether anything has been committed since that snapshot.
    public func surfaceHasEdits(since s: SurfaceScratch) -> Bool {
        s.differs(regions: faceRegions, groups: selection.groups)
    }

    /// ★ PUT IT ALL BACK. Regions AND the group layer together — see `SurfaceScratch` for why
    /// restoring one without the other is worse than restoring neither.
    ///
    /// ★★ THE WHOLE GROUP LAYER (2026-10-08): every group as captured — faces and regions — the
    /// active group, and, for a group the session SWEPT, its role, load and protection back from the
    /// captured force model. A group made during the session is gone with its entries. A live group's
    /// force entries are never touched (no surface tool writes them).
    public func surfaceRestore(_ s: SurfaceScratch) {
        faceRegions = s.regions
        let live = Set(selection.groups.map(\.id))
        let swept = Set(s.groups.map(\.id)).subtracting(live)
        selection.restore(groups: s.groups, active: s.activeGroupID)
        force.restoreEntries(for: swept, from: s.force)
        syncForceGroups()   // ★ B6: both lists
        objectWillChange.send()
    }

    /// ★★ THE REGION TOOL'S TAP (2026-10-08): add the face to the aimed region, or drop it — the
    /// explicit add/remove lists the Topology page's tap writes (task 2026-08-14 §2c), as one undo
    /// step. Returns the refusal, in words, when the aim is not a whole face region.
    @discardableResult
    public func surfaceRegionToggleFace(_ id: RegionID, face: FaceID) -> String? {
        beginFaceEdit(); defer { endFaceEdit(.regionFace) }
        guard let mesh = viewerMesh else { return "No model open." }
        switch SurfaceRegionTool.tapEdit(aim: id, face: face, regions: faceRegions, mesh: mesh) {
        case .refused(let why):
            return why
        case .add(let f):
            sealUndoStep()
            faceRegions.addFace(f, to: id)
        case .drop(let f):
            sealUndoStep()
            faceRegions.removeFace(f, from: id)
        }
        refreshFaceRegionDrift()
        objectWillChange.send()
        return nil
    }

    /// ★★ UNDO SPLIT ON THE SURFACE STAGE (2026-10-08): the aim's split pieces go — a union keeps
    /// its parts — and every id that went leaves every group, so nothing dangles.
    @discardableResult
    public func surfaceUndoSplit(_ id: RegionID) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.undoSplit) }
        guard SurfaceRegionTool.canUndoSplit(id, regions: faceRegions) else { return [] }
        let before = Set(faceRegions.regions.map(\.id))
        faceRegions.revertSplit(id, includingLent: true)   // ★ his 11-16: both halves, even one a union took
        let dropped = before.subtracting(faceRegions.regions.map(\.id)).sorted()
        selection.removeRegions(dropped)
        syncForceGroups()   // ★ B6: both lists
        objectWillChange.send()
        return dropped
    }

    /// ★ his 11-16 (the "T"): cut pieces whose split is gone (`FaceRegionModel.orphanedCutPieces`) — Edit faces offers to make
    /// their faces whole again.
    public var surfaceOrphanedCutPieces: [RegionID] { faceRegions.orphanedCutPieces }

    /// Make those faces whole again, as one undo step: the pieces go, their unions let them go, no group keeps their ids.
    @discardableResult
    public func surfaceRepairOrphanedCutPieces() -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.undoSplit) }
        let dropped = faceRegions.repairOrphanedCutPieces()
        guard !dropped.isEmpty else { return [] }
        selection.removeRegions(dropped)
        syncForceGroups()
        objectWillChange.send()
        return dropped
    }

    /// ★ his 11-16 (Install 3): a used cut piece too small for core (`TinyCutPiece`), made whole as one undo step — the split
    /// that made it is taken back (Undo split's rule: every piece of it goes, even one a union took) and the group that used
    /// the piece holds the whole face in its place, so its role stays on that face; a group is never left holding nothing by
    /// it. Returns the pieces that went ([] when nothing could be undone).
    @discardableResult
    public func surfaceMakeWhole(_ piece: RegionID) -> [RegionID] {
        beginFaceEdit(); defer { endFaceEdit(.undoSplit) }
        guard let whole = TinyCutPiece.whole(of: piece, in: faceRegions),
              SurfaceRegionTool.canUndoSplit(whole, regions: faceRegions) else { return [] }
        let user = selection.group(forRegion: piece)?.id
        let before = Set(faceRegions.regions.map(\.id))
        faceRegions.revertSplit(whole, includingLent: true)
        let dropped = before.subtracting(faceRegions.regions.map(\.id)).sorted()
        if let g = user {
            // the whole face, held by one group: its bare faces leave the others, as a piece's move does
            if let mesh = viewerMesh, let w = faceRegions.region(whole) {
                let faces = FaceRegionGeometry.members(of: w, in: mesh)
                for other in selection.groups where other.id != g { selection.removeFaces(faces, from: other.id) }
            }
            selection.addRegions([whole], to: g)
        }
        selection.removeRegions(dropped)
        syncForceGroups()   // ★ B6: both lists
        objectWillChange.send()
        return dropped
    }

    /// ★★ DISSOLVE ON THE SURFACE STAGE (2026-10-08) — `SurfaceDissolve`, as one undo step: the
    /// faces back to the group they came from, a union's parts back, nothing dangling. nil when the
    /// region cannot be dissolved (`SurfaceDissolve.refusal` says why).
    @discardableResult
    public func surfaceDissolve(_ id: RegionID) -> SurfaceDissolve.Result? {
        beginFaceEdit(); defer { endFaceEdit(.dissolve) }
        guard let mesh = viewerMesh, SurfaceDissolve.refusal(id, regions: faceRegions) == nil else { return nil }
        let r = SurfaceDissolve.apply(id, regions: &faceRegions, selection: &selection, mesh: mesh)
        syncForceGroups()   // ★ B6: both lists
        objectWillChange.send()
        return r
    }

    // MARK: - ★ WHAT A GROUP ACTUALLY CONTAINS (the one resolver)

    /// ★ THE OUTERMOST REGION COVERING EACH FACE, AND NOTHING ELSE.
    ///
    /// ★ THE OVERLAP THIS EXISTS TO KILL. A region layer is a TREE: cut a face and
    /// its two halves live alongside their parent; union three pieces and the union
    /// lives alongside its parts. Ask "what does this group contain" by unioning
    /// `members(of:)` over every region in it and the same surface is described
    /// TWICE — once by the parent and once by each child. Downstream that is not a
    /// cosmetic problem: each description carries its own role and depth, and the
    /// run takes whichever the emission happened to write last.
    ///
    /// The maintainer put it plainly: "It can't have the original face and the other
    /// two cut faces from it. It needs to only bring in the cut faces. And same with
    /// a union; it can't pass along the 3 cut faces over, it needs to only pass
    /// along the singular union'ed face."
    ///
    /// So there is ONE definition, here, and every consumer goes through it: walk to
    /// the OUTERMOST region covering a face — up through unions, down past any
    /// parent whose children have superseded it — and emit that.
    public func surfaceEffectiveRegions(of g: SelectionGroup, among list: [SelectionGroup]? = nil) -> [RegionID] {
        // ★ A PIECE EXPLICITLY GIVEN TO ANOTHER GROUP IS NOT THIS GROUP'S.
        //
        // A parent expands to its children — that is how a cut hands its pieces on.
        // But once a piece has been moved to a different group on the Topology page,
        // its parent must stop speaking for it, or the piece is claimed by both: the
        // group that holds the parent AND the group it was moved to. One surface,
        // two roles, and the run keeps whichever was written last.
        // ★ his 11-22: only the other groups of the group's OWN list claim (Topology's list and the Lattice stage's are
        // independent: a Topology group holding a union took it from his lattice Group 2 — "I couldn't add it"), and a union
        // speaks for its pieces only in the list that holds it (in the other list a piece stands for itself: his Topology
        // Protect group kept its one hole, not the whole union, so nothing there widened)
        let mine = list ?? listHolding(g)
        let held = Set(mine.flatMap(\.regionIDs))
        var claimedElsewhere: Set<RegionID> = []
        for other in mine where other.id != g.id {
            claimedElsewhere.formUnion(other.regionIDs)
        }
        var out: [RegionID] = []
        var seen: Set<RegionID> = []
        for r in g.regionIDs {
            for id in surfaceEffectiveRegions(from: r, unionsHeld: held)
            where !seen.contains(id) && !claimedElsewhere.contains(id) {
                seen.insert(id)
                out.append(id)
            }
        }
        return out
    }

    /// The effective descendants of one region: itself if nothing has superseded
    /// it, otherwise the pieces that have.
    public func surfaceEffectiveRegions(from id: RegionID, unionsHeld held: Set<RegionID>? = nil) -> [RegionID] {
        // A region absorbed into a union is represented BY that union — ★ his 11-22: where a list is named (`held`: the
        // regions its groups hold), only by a union that list holds; else the piece stands for itself.
        let outer = faceRegions.outermostUnion(containing: id)
        let top = held.map { outer == id || $0.contains(outer) ? outer : id } ?? outer
        guard let r = faceRegions.region(top) else { return [] }

        // A union speaks for its parts — until a pattern divides it (2026-10-08): then its CELLS
        // speak for it, as a split face's children do. Its parts hang off it too; they are what it
        // is, not a split of it.
        if r.isUnionOfParts {
            let cells = faceRegions.children(of: top).filter { !r.parts.contains($0.id) }
            return cells.isEmpty ? [top] : cells.flatMap { surfaceEffectiveRegions(from: $0.id, unionsHeld: held) }
        }

        // A cut or grid split is superseded by its children — they cover the same
        // surface between them, and they are what the user then works with.
        let kids = faceRegions.children(of: top).filter { !$0.isUnionOfParts }
        guard !kids.isEmpty else { return [top] }
        return kids.flatMap { surfaceEffectiveRegions(from: $0.id, unionsHeld: held) }
    }

    /// The group's region rows, folded exactly as the Regions sheet folds them: a
    /// collapsed parent contributes itself and hides its children (R12).
    public func latticeRegionRefs(_ g: SelectionGroup) -> [LatticeSelectableRef] {
        var out: [LatticeSelectableRef] = []
        for r in g.regionIDs {
            guard let region = faceRegions.region(r) else { continue }
            // A child whose parent is also in this group is folded under it
            // unless that parent is expanded — PR 331's `collapsed`, read, never
            // duplicated.
            if let parent = faceRegions.region(region.parentID),
               g.regionIDs.contains(parent.id), parent.collapsed {
                continue
            }
            out.append(.region(group: g.id, region: r))
        }
        return out
    }

    /// ALL / SOME / NONE of a group's selectables are latticed — the summary the
    /// group row shows now that it does not own the decision (§3c).
    public func latticeCoverage(_ g: SelectionGroup) -> LatticeGroupCoverage {
        LatticeSelectableRoles.coverage(refs: latticeSelectableRefs(g),
                                       groupRole: latticeEligibleRoles()[g.id],
                                       overrides: lattice.selectableRoles)
    }

    /// Whether the anchored-bore AUTO clearance rule applies to a group (keep-clear
    /// v2): an anchor group with at least one fastener-bore face — a bolt through-hole
    /// (design 095). This is the default the keep-clear attribute deviates from.
    /// Gated on `isFastenerBore` (not the old 5° `isCurved`) so a group whose only
    /// curved faces are pocket corners / fillets / a boss no longer auto-clears
    /// (handoff 2026-07-29).
    public func autoClearanceApplies(_ g: SelectionGroup, in mesh: ViewerMesh) -> Bool {
        guard force.autoKeepClearIsOn(g.id) else { return false }   // ★ his per-group switch; default: on for an Anchor
        return keepClearFaces(g).contains { FaceTopology.isFastenerBore($0, in: mesh) }   // ★ 10-28: region-held holes count
            || keepClearPieces(g).contains { $0.faces.contains { FaceTopology.isFastenerBore($0, in: mesh) } }   // ★ E4 (j): a hole's cut piece
    }

    /// Whether "Keep clear" is effectively on for a group given the current mesh —
    /// the single source the row control + the rendered volume both read.
    public func keepClearIsOn(_ g: SelectionGroup) -> Bool {
        guard let mesh = viewerMesh else { return false }
        return force.keepClearIsOn(g.id, autoDefault: autoClearanceApplies(g, in: mesh))
    }

    /// Whether the anchored-bore auto rule applies to a group (the default the affix
    /// toggle deviates from) — the mesh-aware convenience the UI passes to
    /// `ForceModel.setKeepClear(_:on:autoDefault:)`.
    public func keepClearAutoDefault(_ g: SelectionGroup) -> Bool {
        guard let mesh = viewerMesh else { return false }
        return autoClearanceApplies(g, in: mesh)
    }

    /// The TRUE 3D clearance volumes to render (keep-clear v2 Part 3), one per cleared
    /// face, tagged with the owning group so the viewport can brighten the selected
    /// one. Built from the EXACT bridge geometry + the SAME resolved distances the run
    /// freezes: an un-overridden distance resolves to the Auto suggestion (the real mm
    /// the core would derive), never 0, so the drawn cylinder/slab is the run's region.
    /// A bore whose B-rep face is not actually a cylinder yields a `.degenerate`
    /// volume (rendered hollow/dashed) — the same safe no-op the core produces.
    public func clearanceVolumes() -> [(groupID: UUID, volume: ClearanceVolume)] {
        resolvedClearances().map { (groupID: $0.groupID, volume: $0.volume) }
            + resolvedPieceClearances().map { (groupID: $0.groupID, volume: $0.volume) }
    }

    /// The same volumes with the piece each one is (its face id, or a manual primitive's sentinel key), so one piece can
    /// be hidden on its own (his ask 2026-10-26). A cut piece's is keyed by its representative hole / flat face.
    public func clearancePieceVolumes() -> [(groupID: UUID, piece: Int, volume: ClearanceVolume)] {
        resolvedClearances().map { (groupID: $0.groupID, piece: $0.faceID, volume: $0.volume) }
            + resolvedPieceClearances().map { (groupID: $0.groupID, piece: $0.key, volume: $0.volume) }
    }

    /// ★ E4 (j), the reviewer's ruling 2026-11-08 21:32 item 2 ("the wire and the drawing ship in one slice, so a release
    /// never clears something the screen doesn't show"): A CUT PIECE'S KEEP CLEAR, DRAWN — exactly what `clearanceSpecs`
    /// sends for the piece, built the way core builds it (`resolve_clearance_from_region`): each member face of the kind
    /// gives its own volume — a round member its swept cylinder at its own radius plus the piece's margin, a flat member
    /// its slab — clipped by the piece's cuts. The distances are the spec's: the hole's / flat face's override in this
    /// group, else core's Auto, read as core reads it from the piece's widest round face. Keyed by that representative
    /// face (the override's key). No drag handles: a piece has no row of its own yet.
    private func resolvedPieceClearances() -> [(groupID: UUID, key: Int, volume: ClearanceVolume)] {
        guard let mesh = viewerMesh else { return [] }
        var out: [(groupID: UUID, key: Int, volume: ClearanceVolume)] = []
        for g in selection.groups {
            guard force.keepClearIsOn(g.id, autoDefault: autoClearanceApplies(g, in: mesh)) else { continue }
            let explicit = force.keepClearAffix(for: g.id) == .on
            for piece in keepClearPieces(g) {
                guard let region = faceRegions.region(piece.region) else { continue }
                if let f = piece.faces.first(where: { FaceTopology.isFastenerBore($0, in: mesh) }),
                   !force.isClearanceFaceSuppressed(f, in: g.id) {
                    let ov = force.clearanceOverride(forGroup: g.id, face: f)
                    let r = piece.faces.compactMap { mesh.faceGeometry($0) }.filter { $0.isCylinder }
                        .map { $0.cylinderRadiusMM }.max() ?? 0
                    let margin = ov.concentricMarginMM ?? ClearanceSuggestion.boltMarginMM(boreRadiusMM: r)
                    let axial = ov.axialClearanceMM ?? ClearanceSuggestion.boltAxialMM(boreRadiusMM: r)
                    for m in piece.faces {
                        guard let geo = mesh.faceGeometry(m), geo.isCylinder else { continue }
                        let span = mesh.faceAxialSpan(m, axisPoint: SIMD3<Float>(geo.axisPoint),
                                                      axisDir: SIMD3<Float>(geo.axisDir))
                        let v = ClearanceVolume.bolt(faceID: Int(m), geometry: geo, axialSpan: span,
                                                     marginMM: margin, axialMM: axial)
                        if !v.isDegenerate { out.append((g.id, Int(f), v.clipped(by: region.cuts))) }
                    }
                }
                if explicit, let f = piece.faces.first(where: { mesh.faceGeometry($0)?.isPlane ?? false }),
                   !force.isClearanceFaceSuppressed(f, in: g.id) {
                    let depth = force.clearanceOverride(forGroup: g.id, face: f).slabDepthMM ?? ClearanceSuggestion.faceSlabDepthMM
                    for m in piece.faces {
                        guard let geo = mesh.faceGeometry(m), geo.isPlane else { continue }
                        let outline = mesh.facePlaneOutline(m, planeNormal: SIMD3<Float>(geo.planeNormal),
                                                            planeOrigin: SIMD3<Float>(geo.planeOrigin))
                        let v = ClearanceVolume.slab(faceID: Int(m), geometry: geo, outline: outline, depthMM: depth)
                        if !v.isDegenerate { out.append((g.id, Int(f), v.clipped(by: region.cuts))) }
                    }
                }
            }
        }
        return out
    }

    /// ★ E4 (j), ruling 2026-11-08 21:32 item 2 ("No silent no-ops"): the one plain line a group shows while its Keep clear
    /// is switched on and it holds a cut piece that is neither a hole nor flat. Such a piece gives core nothing to keep
    /// clear, so nothing is sent or drawn for it; this says so. nil otherwise.
    public func keepClearIdlePiecesLine(_ g: SelectionGroup) -> String? {
        guard let mesh = viewerMesh, force.keepClearAffix(for: g.id) == .on else { return nil }
        let idle = keepClearPieces(g).filter { piece in
            !piece.faces.contains { FaceTopology.isFastenerBore($0, in: mesh) || (mesh.faceGeometry($0)?.isPlane ?? false) }
        }
        switch idle.count {
        case 0: return nil
        case 1: return "Keep clear does nothing on one piece here: it is neither a hole nor flat."
        default: return "Keep clear does nothing on \(idle.count) pieces here: they are neither holes nor flat."
        }
    }

    /// A resolved clearance for ONE cleared face: the rendered volume plus the FIXED
    /// bore facts (radius, tessellation span) the Phase B drag handles need. Shared by
    /// `clearanceVolumes()` (the render) and `clearanceHandles()` (the drag anchors) so
    /// the picture and the handles can never derive from different numbers.
    private struct ResolvedClearance {
        let groupID: UUID
        let faceID: Int
        let volume: ClearanceVolume
        /// The bore's exact radius (mm); 0 for a slab.
        let boreRadiusMM: Float
        /// The bore's through-part tessellation span along its axis; nil for a slab.
        let axialSpan: (lo: Float, hi: Float)?
    }

    private func resolvedClearances() -> [ResolvedClearance] {
        guard let mesh = viewerMesh else { return [] }
        var out: [ResolvedClearance] = []
        for g in selection.groups {
            // MANUAL primitives render through the SAME volume path via a synthetic
            // StepFaceGeometry, so the picture is built from the identical numbers the
            // run freezes. They carry a NEGATIVE sentinel faceID so they never collide
            // with a real face (handoff group-editing).
            // Round-2: a lattice-role group's primitives render as REGIONS — the
            // primitive IS the region (PR 256 resolves them with zero margins), so
            // no clearance margin/axial inflation; the job emits the same numbers.
            let asRegion = isLatticeRegionGroup(g.id)
            for mp in force.manualPrimitives(for: g.id) {
                let key = Self.manualFaceKey(mp.id)
                let geo = mp.syntheticGeometry
                if mp.kind == .bolt {
                    let span: (lo: Float, hi: Float) = (Float(-mp.halfLengthMM), Float(mp.halfLengthMM))
                    // Render/run distances come from the SAME `clearanceMetric` the chips
                    // read (DEFECT 1) — so the picture, the run and both chips are one value.
                    let margin = asRegion ? 0
                        : clearanceMetric(groupID: g.id, faceID: key, role: .margin)?.resolved ?? mp.resolvedMarginMM
                    let axial = asRegion ? 0
                        : clearanceMetric(groupID: g.id, faceID: key, role: .axial)?.resolved ?? mp.resolvedAxialMM
                    out.append(ResolvedClearance(
                        groupID: g.id, faceID: key,
                        volume: .bolt(faceID: key, geometry: geo, axialSpan: span,
                                      marginMM: margin, axialMM: axial),
                        boreRadiusMM: Float(mp.radiusMM), axialSpan: span))
                } else {
                    let n = SIMD3<Float>(mp.axis)
                    // ★★ reviewer 11-09 19:55Z item 4 (his zone's quarter turn, measured here too): a hand-placed Keep clear's
                    // half_u / half_w go to core with no frame (RemoteRunner: origin, normal, half_u_mm, half_w_mm — the
                    // clearance schema takes no frame keys), and core reads them on its own `plane_basis`. Drawn on
                    // `planeBasis`, a W ≠ D box was turned a quarter turn from the solid core keeps clear — for every
                    // axis-aligned normal. Drawn, sized and handled on core's basis now: the box he sees is the one cut.
                    let (u, v) = corePlaneBasis(normal: n)
                    let outline = PlaneOutline(center: SIMD3<Float>(mp.center), uAxis: u, vAxis: v,
                                               halfU: Float(mp.halfUMM), halfV: Float(mp.halfWMM))
                    let depth = clearanceMetric(groupID: g.id, faceID: key, role: .slabDepth)?.resolved ?? mp.resolvedDepthMM
                    out.append(ResolvedClearance(
                        groupID: g.id, faceID: key,
                        volume: .slab(faceID: key, geometry: geo, outline: outline, depthMM: depth),
                        boreRadiusMM: 0, axialSpan: nil))
                }
            }

            let auto = autoClearanceApplies(g, in: mesh)
            guard force.keepClearIsOn(g.id, autoDefault: auto) else { continue }
            let explicit = force.keepClearAffix(for: g.id) == .on
            let held = keepClearFaces(g)   // ★ 10-28: region-held holes too
            for f in held {
                let bore = FaceTopology.isFastenerBore(f, in: mesh)
                if !explicit && !bore { continue }
                // ★ note 3 (2026-10-27): a hole split in halves is ONE cylinder — sent/drawn by its lowest piece in the group
                if bore, !FaceTopology.isBoreRepresentative(f, among: held, in: mesh) { continue }
                if force.isClearanceFaceSuppressed(f, in: g.id) { continue }  // deleted in THIS group (BAR B3, ★ 10-28)
                guard let geo = mesh.faceGeometry(f) else { continue }  // STL / no B-rep
                // Per-bore when the group is unsynced, shared when synced (round 4, item 3).
                if bore {
                    let r = geo.cylinderRadiusMM
                    // Same single source as the chips (DEFECT 1): `clearanceMetric` reads the
                    // group's effective (synced/per-bore) override + the B-rep radius.
                    let margin = clearanceMetric(groupID: g.id, faceID: Int(f), role: .margin)?.resolved
                        ?? ClearanceSuggestion.boltMarginMM(boreRadiusMM: r)
                    let axial = clearanceMetric(groupID: g.id, faceID: Int(f), role: .axial)?.resolved
                        ?? ClearanceSuggestion.boltAxialMM(boreRadiusMM: r)
                    let span = mesh.faceAxialSpan(f, axisPoint: SIMD3<Float>(geo.axisPoint),
                                                  axisDir: SIMD3<Float>(geo.axisDir))
                    out.append(ResolvedClearance(
                        groupID: g.id, faceID: Int(f),
                        volume: .bolt(faceID: Int(f), geometry: geo, axialSpan: span,
                                      marginMM: margin, axialMM: axial),
                        boreRadiusMM: Float(r), axialSpan: span))
                } else {
                    let depth = clearanceMetric(groupID: g.id, faceID: Int(f), role: .slabDepth)?.resolved
                        ?? ClearanceSuggestion.faceSlabDepthMM
                    let outline = mesh.facePlaneOutline(f, planeNormal: SIMD3<Float>(geo.planeNormal),
                                                        planeOrigin: SIMD3<Float>(geo.planeOrigin))
                    out.append(ResolvedClearance(
                        groupID: g.id, faceID: Int(f),
                        volume: .slab(faceID: Int(f), geometry: geo, outline: outline, depthMM: depth),
                        boreRadiusMM: 0, axialSpan: nil))
                }
            }
        }
        return out
    }

    // MARK: - ★ THE LATTICE DEPTH PLANES (task 2026-08-14-lattice-separation §3d)

    /// ★ A DRAGGABLE DEPTH PLANE PER FACE OR PRIMITIVE, expanding outward from the
    /// face, dragged to set how far in the lattice may go.
    ///
    /// PR 328 built the slab's geometry and its number and put the DRAG on the
    /// card's numeric field, and said so. This is the 3D handle it did not get to.
    /// It is not new drag math: the plane is a `ClearanceVolume.slab` and the grab
    /// is a `ClearanceHandle(role: .slabDepth)` — the same tested pair the
    /// keep-clear face slabs have used since keep-clear Phase B. What is new is
    /// where the dragged number LANDS: `LatticeSettings.selectableDepthMM`, which is
    /// also the protection depth (bar R4).
    ///
    /// ★ THE NORMAL IS FLIPPED, and that is the whole difference from a keep-out.
    /// A clearance slab reaches OUT of the part (it is space that must stay empty);
    /// a lattice slab reaches IN (it is material that must be held and lightened).
    /// `LatticeRegionEmission.spec(for:role:depthMM:faceID:)` flips it for the same
    /// reason, so the plane on screen is the region in the job.
    public struct LatticeDepthPlane: Identifiable {
        public let ref: LatticeSelectableRef
        public let groupID: UUID
        /// The render/handle key: the run face id, or the manual sentinel.
        public let faceKey: Int
        public let role: LatticeGroupRole
        public let depthMM: Double
        public let volume: ClearanceVolume
        public let handle: ClearanceHandle
        public var id: String { ref.key }
    }

    /// Every lattice depth plane to draw and grab, in the selection's order.
    /// Empty when lattice mode is off or nothing is declared — the TO page hides
    /// these, and a page that has none draws none.
    public func latticeDepthPlanes() -> [LatticeDepthPlane] {
        // ★ B6 (his iPad, 11-06, via #362: "+ Add zone … could neither see the zone nor drag, move or resize it"): on the
        // Lattice stage's own list the prisms and a Box zone draw BEFORE a lattice is saved — N2: "there should always be a
        // way to drag out the face-prisms". The run still needs a saved lattice (`latticeJobRegions`); Flexible keeps its gate.
        guard lattice.enabled || usesLatticeList, let mesh = viewerMesh else { return [] }
        let roles = latticeEligibleRoles()
        var out: [LatticeDepthPlane] = []
        for g in latticeGroups {   // ★ B6
            guard let groupRole = roles[g.id] else { continue }
            // ★ A REGION GETS A DEPTH PLANE TOO (the interrupt's §2c). A region is
            // a voxel SET, not a surface, so the plane is built from the region's
            // OWN frame — PR 331's `FaceRegionGeometry.frame`, the same PCA/shared-
            // axis frame its split cuts use — and it is REFUSED rather than
            // invented when the members do not face one way. See
            // `latticeRegionDepthPlane`.
            for r in latticeRegionRefs(g) {
                guard let role = LatticeSelectableRoles.role(
                        for: r, groupRole: groupRole,
                        overrides: lattice.selectableRoles),
                      let rid = r.regionID,
                      let plane = latticeRegionDepthPlane(rid, ref: r, group: g.id,
                                                          role: role, in: mesh)
                else { continue }
                out.append(plane)
            }
            // ★ §2(a) — A PRIMITIVE IS ALWAYS CREATED, FOR EVERY FACE KIND.
            //
            // This loop used to require `geo.isPlane` and a plane outline, and
            // `continue`d silently otherwise. On his own part that skipped 19 of
            // the 22 faces he declares (86.4%) and 42 of the part's 78 (53.8%) —
            // measured by `lattice_primitive_probe`. The shape is now the
            // distance-field offset of the face's OWN surface (§2b,
            // `FaceOffsetShell`), which is one rule for planes, cylinders and
            // everything else, so there is nothing left to skip on.
            for f in g.faces {
                let ref = LatticeSelectableRef.face(group: g.id, face: f)
                guard let role = LatticeSelectableRoles.role(
                        for: ref, groupRole: groupRole,
                        overrides: lattice.selectableRoles)
                else { continue }
                let depth = latticeSlabDepthMM(ref, in: g.id)
                let key = Int(resolvedRunFaceID(f))
                guard let plane = latticeFacePrimitive(faces: [f], ref: ref,
                                                       group: g.id, key: key,
                                                       role: role, depthMM: depth,
                                                       in: mesh)
                else { continue }
                out.append(plane)
            }
            // A hand-placed FACE primitive is already a slab in its own frame, so
            // its axis is the region direction and needs no flip. A BOLT primitive
            // is a cylinder region — there is no depth to drag, so it gets no plane.
            for mp in force.manualPrimitives(for: g.id) where mp.kind == .face {
                let ref = LatticeSelectableRef.primitive(mp.id)
                guard let role = LatticeSelectableRoles.role(
                    for: ref, groupRole: groupRole,
                    overrides: lattice.selectableRoles) else { continue }
                let n = SIMD3<Float>(mp.axis)
                // ★ his iPad notes 11-09: on core's basis — the box he sees is the box the run lattices
                let (u, v) = corePlaneBasis(normal: n)
                let outline = PlaneOutline(center: SIMD3<Float>(mp.center),
                                           uAxis: u, vAxis: v,
                                           halfU: Float(mp.halfUMM),
                                           halfV: Float(mp.halfWMM))
                let key = Self.manualFaceKey(mp.id)
                let depth = lattice.selectableDepthMM[ref.key] ?? mp.resolvedDepthMM
                let volume = ClearanceVolume.slab(faceID: key,
                                                  geometry: mp.syntheticGeometry,
                                                  outline: outline, depthMM: depth)
                guard let h = ClearanceHandles.handles(for: volume, boreRadiusMM: 0,
                                                       axialSpan: nil).first
                else { continue }
                out.append(LatticeDepthPlane(ref: ref, groupID: g.id, faceKey: key,
                                             role: role, depthMM: depth,
                                             volume: volume, handle: h))
            }
        }
        return out
    }

    /// Write a dragged depth for one selectable — THE one number (§3d/R4).
    /// Clamped through `LatticeSlabDepth` so a viewport drag cannot reach a depth
    /// the card could not.
    public func writeLatticeDepthMM(_ ref: LatticeSelectableRef, mm: Double) {
        lattice.selectableDepthMM[ref.key] = LatticeSlabDepth.clamp(mm)
    }

    /// ★ WRITE THE GROUP'S DEPTH — AND MAKE IT STICK (maintainer, 2026-08-14):
    /// *"I need to be able to drag the primitive OR put a number in the 'Depth'
    /// field and see the primitive pulled to that depth. They need to be locked
    /// together."*
    ///
    /// ★ THE DEFECT THIS REMOVES. The group drawer's field used to assign
    /// `lattice.groupDepthMM[group]` directly. But `LatticeSlabDepth.depthMM`
    /// resolves a PER-SELECTABLE override FIRST — so the moment the user dragged a
    /// primitive's knob (which writes `selectableDepthMM`), the group's field went
    /// inert for that face: the number in the drawer changed and the primitive did
    /// not move. Dragging the handle is the OTHER HALF of the feature he is
    /// asking for, so reaching this state is not an unusual sequence; it is the
    /// normal one.
    ///
    /// Setting the group's depth is a statement about the whole group, so it
    /// CLEARS the per-selectable overrides inside it. A later drag on one face
    /// re-establishes that face's own number, which is what a per-face drag means.
    public func writeGroupDepthMM(_ group: UUID, mm: Double) {
        lattice.groupDepthMM[group] = LatticeSlabDepth.clamp(mm)
        guard let g = latticeGroups.first(where: { $0.id == group }) else { return }   // ★ B6
        for ref in latticeSelectableRefs(g) {
            lattice.selectableDepthMM.removeValue(forKey: ref.key)
        }
    }

    /// ★ ONE REGION'S DEPTH PLANE — or nil, honestly.
    ///
    /// A face has a plane; a region does not. What a region has is PR 331's
    /// `FaceRegionGeometry.frame` — the PCA (or shared-cylinder) frame its split
    /// cuts are already expressed in — plus its members' own outward normals.
    ///
    /// ★ THE PLANE IS REFUSED WHEN THE MEMBERS DO NOT FACE ONE WAY, and that
    /// refusal is the honest half. A union wrapping a bore, or a union of a top
    /// face and a side face, has no single direction "into the part": any plane
    /// drawn for it would be a number the user could drag that means nothing.
    /// `agreement` is the length of the area-weighted mean of the members'
    /// outward unit normals — 1 when they are parallel, ~0 when they oppose — and
    /// the threshold is 0.75, which a flat union clears and a wrap does not.
    /// A region with no plane still carries its DEPTH (the drawer's number, and
    /// PR 331's per-sector protection depth); what it does not get is a 3D grab.
    public static let regionPlaneNormalAgreement = 0.75

    /// ★ §2(a)/§2(b) — THE ONE PRIMITIVE BUILDER, for a face row AND a region row.
    ///
    /// A region's primitive is the offset of its MEMBERS' combined surface, which
    /// is §2(b)'s "the primitive's shape matches the unioned face's shape" taken
    /// literally: a union of 24 blend faces offsets those 24 faces, not a box
    /// around them.
    ///
    /// The handle rides the shell's own extremes, so dragging it and typing the
    /// number are the same value (§2d) whatever the surface is.
    func latticeFacePrimitive(faces: [FaceID], ref: LatticeSelectableRef,
                              group: UUID, key: Int, role: LatticeGroupRole,
                              depthMM: Double,
                              in mesh: ViewerMesh) -> LatticeDepthPlane? {
        // ★ THE PRIMITIVE IS DRAWN AT THE EXPANDED SIZE (maintainer, 2026-08-17:
        // "Please make the primitive expand and contract along with the handle").
        // The SAME number `LatticeRegionEmission` grows the emitted slab by, read
        // through the SAME accessor — so the shape on screen and the region in
        // the job cannot drift apart.
        guard let shell = FaceOffsetShell.build(faces: faces, in: mesh,
                                                depthMM: depthMM,
                                                expandMM: latticeExpandMM(ref))
        else { return nil }
        let volume = ClearanceVolume.shell(faceID: key, shell: shell)
        guard let h = ClearanceHandles.handles(for: volume, boreRadiusMM: 0,
                                               axialSpan: nil).first
        else { return nil }
        return LatticeDepthPlane(ref: ref, groupID: group, faceKey: key, role: role,
                                 depthMM: depthMM, volume: volume, handle: h)
    }

    /// ★ ONE REGION'S PRIMITIVE — and it no longer refuses.
    ///
    /// This function used to return nil FOUR ways: no members, no member that is
    /// a PLANE (`g.isPlane`), normals that disagree by more than 0.75, and an
    /// invalid PCA frame. Three of those four are properties of the region being
    /// CURVED, which is exactly the case §2 asks to support — his own question
    /// was about a curved face, and he guessed "a doughnut shape".
    ///
    /// The distance-field rule answers it without a special case: the primitive is
    /// the region's own surface pushed inward, so a union wrapping a bore gets the
    /// tube it should get instead of nothing at all. The only remaining nil is
    /// "this region resolves to no triangles", which is not a shape question.
    func latticeRegionDepthPlane(_ rid: RegionID, ref: LatticeSelectableRef,
                                 group: UUID, role: LatticeGroupRole,
                                 in mesh: ViewerMesh) -> LatticeDepthPlane? {
        guard let region = faceRegions.region(rid) else { return nil }
        // ★ his iPad notes 11-10 (img 1/2): a UNION of pieces lists its faces only through its parts — read them as the
        // run does (`latticeSectorMembers`); its own face list is empty, so Lattice and No lattice drew no prism
        let members = region.isUnionOfParts ? (latticeSectorMembers(rid) ?? []) : FaceRegionGeometry.members(of: region, in: mesh)
        guard !members.isEmpty else { return nil }
        // The render/handle key is the REGION id, kept distinct from a face key by
        // construction: face keys are non-negative run face ids and manual
        // primitives use a negative sentinel, so region ids (≥ 100) collide with
        // neither.
        return latticeFacePrimitive(faces: members, ref: ref, group: group,
                                    key: rid, role: role,
                                    depthMM: latticeSlabDepthMM(ref, in: group),
                                    in: latticeSectorMesh(rid) ?? mesh)   // ★ batch E: a split piece's own surface
    }

    /// A stable NEGATIVE sentinel face key for a manual primitive, so it never
    /// collides with a real (non-negative) B-rep/pseudo face id in the render +
    /// handle maps. Session-stable (rebuilt per frame from the geometry anyway).
    static func manualFaceKey(_ id: UUID) -> Int { -(abs(id.hashValue) % 1_000_000_000) - 1 }

    // MARK: - lattice region (handoff 2026-07-29-lattice-mode-ui)

    /// Place the lattice region as a hand-placed primitive, REUSING the manual-primitive
    /// value type + gizmo (no second placement mechanism, task requirement 2). Centred on
    /// the model, sized off the model radius so it is visible; the user then drags its
    /// gizmo (`moveLatticeRegion` / `rotateLatticeRegion`). Republishing arms the undo
    /// debounce (BAR U4) and the setting persists (BAR U3). No-op without a mesh.
    public func placeLatticeRegion(_ kind: ManualPrimitive.Kind) {
        guard let mesh = viewerMesh else { return }
        let c = SIMD3<Double>(mesh.bounds.center)
        let r = max(1.0, Double(mesh.bounds.radius))
        lattice.region = kind == .bolt
            ? .defaultBolt(at: c, radiusMM: r * 0.4, halfLengthMM: r * 0.8)
            : .defaultFace(at: c, halfMM: r * 0.5)
    }

    /// Move the lattice region to `freeCenter` with the SAME magnetic detents the manual
    /// primitives use (snap to world/part axes), returning the snap labels. Reuses
    /// `ManualPrimitiveDetent`; writes back onto `lattice.region` (undo via republish).
    @discardableResult
    public func moveLatticeRegion(to freeCenter: SIMD3<Double>, snap: Bool = true) -> [String] {
        guard var p = lattice.region else { return [] }
        let targets = snap ? ManualPrimitiveDetent.worldAxisTargets() : []
        let result = ManualPrimitiveDetent.apply(freeCenter: freeCenter, axis: p.axis, targets: targets)
        p.center = result.center
        p.axis = result.axis
        lattice.region = p
        return result.labels
    }

    /// Rotate the lattice region's orientation to `newAxis` with axis detents (its
    /// centre is unchanged), returning the snap labels. Mirrors `rotateManualPrimitive`.
    @discardableResult
    public func rotateLatticeRegion(to newAxis: SIMD3<Double>,
                                    from startAxis: SIMD3<Double>? = nil,
                                    snap: Bool = true) -> [String] {
        guard var p = lattice.region else { return [] }
        let targets = snap ? ManualPrimitiveDetent.worldAxisTargets() : []
        let result = ManualPrimitiveDetent.apply(freeCenter: p.center, axis: newAxis,
                                                 targets: targets, leavingAxis: startAxis)
        p.center = result.center
        p.axis = result.axis
        lattice.region = p
        return result.labels
    }

    /// The faces of `g` whose keep-clear primitives EXIST right now — the ONE
    /// listing rule (round-2 T5): bore-or-explicit, NOT suppressed, with usable
    /// B-rep geometry. The Selections panel's primitive rows, the renderer and
    /// the run all apply this same filter; before the fix the panel skipped the
    /// suppression check, so converting an auto clearance to a manual primitive
    /// (which suppresses the auto face) listed BOTH — a second primitive where
    /// only one exists.
    public func listedClearanceFaces(_ g: SelectionGroup) -> [FaceID] {
        guard let mesh = viewerMesh, keepClearIsOn(g) else { return [] }
        let explicit = force.keepClearAffix(for: g.id) == .on
        let held = keepClearFaces(g)   // ★ 10-28: region-held holes too
        return held.filter { f in
            let bore = FaceTopology.isFastenerBore(f, in: mesh)
            return (bore || explicit)
                && !(bore && !FaceTopology.isBoreRepresentative(f, among: held, in: mesh))   // one row per split hole
                && !force.isClearanceFaceSuppressed(f, in: g.id)
                && mesh.faceGeometry(f) != nil
        }
    }

    // MARK: - lattice regions on the job (round-2, M3)

    /// Whether `group` acts as a LATTICE REGION right now: it carries a lattice
    /// role AND lattice mode is on. Gated on `lattice.enabled` so a TO-only job is
    /// byte-identical whatever roles a project stores (bar U1/B8): with lattice
    /// off, role groups' primitives stay ordinary keep-outs.
    public func isLatticeRegionGroup(_ id: UUID) -> Bool {
        lattice.enabled && lattice.groupRoles[id] != nil
    }

    /// The `lattice.regions` entries for the current project state (round-2, the
    /// emission the stale page copy said was impossible — PR 256's schema). Role
    /// groups' manual primitives + faces, plus the legacy include primitives.
    /// Slab depths resolve through the SAME metric chain the chips/volumes read.
    /// The `lattice.regions` entries for a job that lattices a FINISHED VARIANT (task
    /// 2026-08-02-lattice-a-variant, bar Z11; the face-prism route, 2026-09-29; ruling a,
    /// 2026-09-30).
    ///
    /// ★★ THE STAGE'S WALLS, AS THE STAGE SENDS THEM. Every face wall is a prism — origin and
    /// inward normal on the ORIGINAL face plane, extents, outline, frame, depth — which core
    /// resolves analytically (clearance.cpp's slab test). A variant job imports the original
    /// part too (core requires the design on its exact grid), so the variant's regions are the
    /// stage's, wall for wall — per-selectable roles, depths, densities and synthetic flags
    /// included — each with its `face_id` as provenance (maintainer, 2026-09-30: real on the
    /// original part, it changes no geometry, and it keeps core's depth tie against the run's
    /// `loads.face_protections`, its messages and receipt echoes). Tapping faces ON the
    /// variant stays refused: its mesh has none.
    public func variantLatticeJobRegions() -> LatticeRegionEmission.Result {
        latticeJobRegions()
    }

    /// ★ release 29 item 1, fork 1 (the reviewer's ruling 12-09, (a)): "LATTICE THIS VARIANT" DROPS TOPOLOGY'S PROTECT and
    /// carries the anchors' skins only — the same protections as the main Lattice job (`latticeStageProtections`, and their
    /// keep regions as that job's request makes them, `protectKeepRegions`), from the variant's own emission. His rule, word
    /// for word: only the loads and anchors pass to the Lattice stage. So the retained Topology run's `loads.face_protections`
    /// and `keep_regions` never reach the variant's job (`RelatticeJobBuilder.Protections`), and core's tie no longer sets his
    /// Protect depth against a skin's D on a Protect + Anchor whole face. `resolution`: the grid the variant was solved on (the
    /// retained document's). Flexible (not in this item): nil, the retained document's protections as before.
    public func variantJobProtections(emission: LatticeRegionEmission.Result, wholePart: Bool,
                                      resolution: Int) -> RelatticeJobBuilder.Protections? {
        guard usesLatticeList else { return nil }
        let p = latticeStageProtections(emission: emission, wholePart: wholePart)
        return .init(faceIDs: p.faceIDs, depthMM: p.depthMM, depthsMM: p.depthsMM, regionIDs: p.regionIDs,
                     regionDepthsMM: p.regionDepthsMM, keepRegions: protectKeepRegions(p, resolution: resolution))
    }

    /// ★★ THE ONE LATTICE SPEC (maintainer, 2026-09-30, ruling b): what the stage's Optimize /
    /// Lattice request carries (`AppModel.makeRunRequest`) and what a variant's re-lattice
    /// carries (`relatticeJobJSON` — its run, forecast and Check sizes — and the run's receipt
    /// echo). Moved VERBATIM from `AppModel.makeRunRequest` (aecef72c), so the stage's spec —
    /// and its job bytes — are unchanged; the variant now gets Auto resolved as the stage does.
    ///
    /// ★ AUTO, RESOLVED (task 2026-08-12 §4). "Auto" is not a job field: it becomes core's
    /// per-region `fit` when regions are declared and `swept` otherwise, and it never emits a
    /// combination core refuses. Auto's swept window is DERIVED, so the posture needs the two
    /// things it is derived from: what each declared region has to fit into (its DECLARED
    /// depth — never the preview's measured width, or the stage's bytes would move), and the
    /// bead. `emission` is the caller's own, so a count the caller states describes these
    /// regions. No policy here: a variant's zero-include refusal (ruling c) is its caller's.
    public func latticeRunSpec(emission: LatticeRegionEmission.Result) -> LatticeSpec? {
        // ★★ THE STALE-TYPE GATE, BEFORE THE POSTURE (maintainer, 2026-10-03). A type core
        // does not call live gets no run spec — and so its stale path asks core for no
        // per-type number at all (the posture and the bounds both would). Core's own
        // readiness, the same two facts `runSpec(topology:)` reads, so octet is untouched.
        // ★ RELEASE (2), E2: core runs nine types; a type whose app batch has not shipped (B7.n) is stale here too
        // (`LatticeTypeCatalog.appBatches`), asked first, so its path still asks core nothing.
        guard lattice.enabled,
              LatticeTypeCatalog.oldRunShipped(lattice.topologyID),   // ★ notes28 (his 11-25): the old run keeps the octet only
              TopOptKit.latticeTypeReadiness(lattice.topologyID,
                                             generatable: TopOptKit.latticeGeneratableTopologies,
                                             certifiable: TopOptKit.latticeCertifiableTopologies) == .live
        else { return nil }
        let includes = emission.regions.filter { $0.role == .include }
        let resolvedLattice = LatticeAutoPosture.applied(
            to: lattice,
            includeRegionCount: includes.count,
            regionWidthsMM: includes.map { $0.depthMM },
            lineWidthMM: printParams.strutLineWidthMM)
        var spec = resolvedLattice.runSpec(
            topology: lattice.topologyID,
            memberMM: lattice.regionMemberMM ?? 0,
            lineWidthMM: printParams.strutLineWidthMM,
            // Round-2 (M3): the include/exclude regions — role groups' primitives + faces and
            // the legacy include primitives — ride `lattice.regions`.
            regions: emission.regions,
            // ★ THE OBJECTIVE SHAPES "AUTO" (maintainer, 2026-08-19); see
            // `LatticeSettings.resolvedCellPlan`.
            minimizePlastic: minimizePlastic,
            // ★ growth's precondition (§2A): organic_growth is written only with a layer height
            layerHeightMM: printParams.layerHeightMM)
        // ★ The preview's placed cells ride with a Stepped run (2026-09-18).
        spec?.steppedCells = latticePreviewSteppedCells
        // ★★ THE RIM'S FLOOR, ONE NUMBER (item 2, measured 2026-10-06): the job's automatic rim
        // is the printability floor max(1.535 × bead, one design voxel) — his 2026-09-08 rule,
        // the number the preview draws (`organicRunSolidRimMM(floorMM: organicFloor.mm)`). The
        // spec carried a field for it that nothing filled, so the job fell back to the bead
        // term alone: 0.691 mm on 102117B9 against the preview's 1.705.
        if spec?.algorithm == "organic" { spec?.organicRimFloorMM = organicFloor.mm }
        // ★ B6 → E2 (release (2), the reviewer's ruling 11-06 09:41Z): Start from − and the scenario switches reach core
        // once it takes their keys; until then the job is today's and Lattice Setup's plain lines say so
        spec?.wholePart = latticeWholePartLive && lattice.wholePart
        spec?.scenariosLeftOut = latticeScenariosLeftOut
        return spec
    }

    /// Start from − reaches the job (core's `lattice.whole_part`); false ⇒ Lattice Setup's plain line stays.
    public var latticeWholePartLive: Bool { TopOptKit.latticeWholePartWired }

    /// ★★ START FROM − AS THE RUN WILL BUILD IT (his iPad notes 11-08): the whole part latticed, the No-lattice faces and
    /// zones cut out of it — the same condition the job's `whole_part` key is written under (`latticeRunSpec`). The stage's
    /// preview, its Lattice / Optimize gates and the variant's job all read this one value.
    public var latticeStartsWhole: Bool { usesLatticeList && latticeWholePartLive && lattice.wholePart }

    /// The regions the PREVIEW masks by: the job's, or under Start from − only what is cut out (core moves the includes to
    /// `whole_part_includes`, where they carry grading and limit nothing).
    public func latticePreviewRegions(_ regions: [LatticeRegionSpec]) -> [LatticeRegionSpec] {
        latticeStartsWhole ? regions.filter { $0.role != .include } : regions
    }

    /// The scenario switches reach the job (core's `lattice.scenarios`); false ⇒ the Topology panel's plain line stays.
    public var latticeScenariosLive: Bool { TopOptKit.latticeScenariosWired }

    /// ★ B6 → E2.1: the scenarios switched off in Lattice Setup's Topology panel, by the names the job gives them — none
    /// with fewer than two (the job sends no scenarios) or before core takes the key. Every one off sends [] and core
    /// refuses it in its own words.
    public var latticeScenariosLeftOut: [String] {
        guard latticeScenariosLive, force.hasScenarios else { return [] }
        return force.scenarioList.filter { lattice.topologyExcluded.contains($0.id) }.map(\.name)
    }

    /// ★ B6 (note 23b; the reviewer's ruling 11-06 09:41Z, as agreed 11-04 19:30Z): the Topology groups switched off in
    /// Lattice Setup, which a job carrying the lattice leaves out of its loads and holds — app-side, no core key. A run that
    /// leaves the part unheld meets core's own guard. ("Lattice an optimized result" keeps every group: its load case is the
    /// run's own, re-checked as it was optimized.)
    public var latticeLeftOutGroups: Set<UUID> {
        guard lattice.enabled else { return [] }
        return Set(selection.groups.lazy.filter { g in
            self.latticeGroupSwitches(g.id) && self.lattice.topologyExcluded.contains(g.id)
        }.map(\.id))
    }

    /// ★ The reviewer's ruling 11-06 10:45Z: a Load or a Hold has an include switch on Lattice Setup ((a)); Protect and Keep
    /// clear always apply and show none ((b): "rules about the part … not loads").
    public func latticeGroupSwitches(_ groupID: UUID) -> Bool {
        let k = force.kind(for: groupID)
        return k.isLoad || k.isAnchor
    }

    /// A switched-off Load or Hold that also carries Protect or Keep clear: its load or hold leaves the lattice job, its
    /// Protect and Keep clear stay ((b)), and one plain line says so. ★ release 29 item 1: on the lattice list its Keep clear
    /// only — Topology's Protect never reaches the lattice job (`latticeReadsProtect`).
    public var latticeSwitchedOffStillProtects: Bool {
        let off = latticeLeftOutGroups
        return selection.groups.contains { off.contains($0.id) && (latticeReadsProtect($0.id) || keepClearIsOn($0)) }
    }

    /// ★★ THE ORGANIC WINDOW THE JOB CARRIES, as core reads it (item 2, measured 2026-10-06):
    /// `have_window = cell_min_mm > 0 && cell_max_mm >= cell_min_mm` (run_job.cpp:4522). With
    /// one, core floors its shape fit at `cell_min_mm` (4799-4801) — for one size, lo == hi, the
    /// fit shrinks nothing; without one, at half the spacing. The preview's shape fit reads the
    /// same window so it shrinks exactly what the run does. nil = the job states none (Auto).
    public var organicJobWindowMM: (lo: Double, hi: Double)? {
        guard lattice.algorithm == "organic",
              let g = latticeRunSpec(emission: latticeJobRegions())?.gradingDictionary(),
              let lo = g["cell_min_mm"] as? Double, let hi = g["cell_max_mm"] as? Double,
              lo > 0, hi >= lo else { return nil }
        return (lo, hi)
    }

    /// ★ RULING (c) (maintainer, 2026-09-30): why a variant's job may not be written, in the
    /// stage's words — nil when it may. Read from the SAME emission the job carries; with no
    /// include wall core would lattice the WHOLE variant.
    public func variantLatticeJobRefusal() -> String? {
        LatticeJobIncludeGate.refusal(latticeEnabled: lattice.enabled,
                                      regions: variantLatticeJobRegions().regions, wholePart: latticeStartsWhole)
            // ★★ Structural Stepped waits on core's strength check (2026-10-08) — blocked, never
            // run as core's own layout
            ?? LatticeStructuralSteppedGate.refusal(lattice)
    }

    /// A role group's manual primitives with their slab depths resolved through
    /// the SAME metric chain the chips and the rendered volumes read — so run,
    /// picture and chips agree.
    private var resolvedLatticePrimitives: (UUID) -> [(prim: ManualPrimitive, depthMM: Double)] {
        { gid in
            self.force.manualPrimitives(for: gid).map { mp in
                let key = Self.manualFaceKey(mp.id)
                let d = self.clearanceMetric(groupID: gid, faceID: key, role: .slabDepth)?.resolved
                    ?? mp.resolvedDepthMM
                return (mp, d)
            }
        }
    }

    /// ★ THE ROLE GATE, APPLIED WHERE THE RUN IS BUILT (task 2026-08-12 §1a/§1d).
    /// A stored role whose group has since lost its eligibility — the user cleared
    /// its Protect, or affixed Keep clear — must not reach the job. Filtering here
    /// rather than pruning at each of the six places a role can change means no
    /// call site can forget: this is the ONE function the emission goes through.
    public func latticeEligibleRoles() -> [UUID: LatticeGroupRole] {
        // ★ B6 (notes 24, 27): a lattice-list group's own role is its declaration; Flexible keeps today's gate (LatticeList)
        usesLatticeList ? latticeListRoles() : topologyGatedLatticeRoles()
    }

    public func latticeJobRegions() -> LatticeRegionEmission.Result { latticeJobRegions(main: latticeJobMainRegions()) }

    /// The same, from the lattice groups' own regions already read (`latticeJobMainRegions`).
    func latticeJobRegions(main: LatticeRegionEmission.Result) -> LatticeRegionEmission.Result {
        guard lattice.enabled else { return main }
        // ★ release 27 item 3: every fixed face solid one cell deep (LatticeAnchorSkin.swift), after the regions it is sized by.
        // ★ release 29 item 1: Topology's Protect adds nothing here (the Lattice stage reads only its loads and anchors).
        let skin = latticeAnchorSkinRegions(main: main)
        guard !skin.isEmpty else { return main }
        return .init(regions: main.regions + skin, skippedFaces: main.skippedFaces,
                     skippedRegionNames: main.skippedRegionNames)
    }

    /// ★ release 29 (the reviewer's fork 2, 12-09, (a)): TOPOLOGY'S OWN OPTIMIZE THAT CARRIES THE LATTICE ("Optimize, then
    /// lattice", and the Lattice page's own Optimize: `AppModel.makeRunRequest(lattice: true)`) is Topology's run, started where
    /// his Protect is set — so its request is release 28's (4ce123c2), byte for byte: this emission is release 28's
    /// `latticeJobRegions` — the lattice groups' own regions, his iPad notes 11-09 (2.3)'s Protect keep
    /// (`topologyProtectKeeps`), and the fixed-face skin as release 28 laid it (`latticeAnchorSkinPlan(topologyProtect:)`). So
    /// a Protect + Anchor whole face is protected at his Protect depth P there, never the skin's D (LatticeReview's B1). The
    /// Lattice stage's own jobs, the print file and every preview read `latticeJobRegions` (no Protect).
    func topologyLatticeJobRegions(main: LatticeRegionEmission.Result) -> LatticeRegionEmission.Result {
        guard lattice.enabled else { return main }
        let keep = topologyProtectKeeps()
        let skin = latticeAnchorSkinRegions(main: main, topologyProtect: true)
        guard !keep.isEmpty || !skin.isEmpty else { return main }
        return .init(regions: main.regions + keep + skin, skippedFaces: main.skippedFaces,
                     skippedRegionNames: main.skippedRegionNames)
    }

    /// The Protect keep's group, in the emission only (its keys never reach a row): a fixed id, so the job is stable.
    static let protectKeepGroupID = UUID(uuidString: "50E7EC70-0000-4000-8000-000000000001")!

    /// ★★ his iPad notes 11-09 (2.3), RELEASE 28'S PROTECT KEEP — read now by Topology's own Optimize that carries the lattice
    /// alone (`topologyLatticeJobRegions`, the reviewer's fork 2; restored from 4ce123c2 as it was): each protected face that no
    /// lattice group with a role names is a No-lattice region at the Protect skin depth (core: exclude beats include), so that
    /// run's lattice stops that far under it. A face a lattice group names keeps that group's say. The protection's depth
    /// reads this emission (`faceProtectionSpecs`), so core's depth tie holds. Lattice Setup's list only: Flexible's jobs keep
    /// their bytes.
    private func topologyProtectKeeps() -> [LatticeRegionSpec] {
        guard usesLatticeList, let mesh = viewerMesh else { return [] }
        func whole(_ g: SelectionGroup) -> [FaceID] {
            g.faces + g.regionIDs.flatMap { rid -> [FaceID] in
                guard let r = faceRegions.region(rid), r.cuts.isEmpty, r.parts.isEmpty else { return [] }
                return latticeRegionMembers(rid) ?? []
            }
        }
        var named = Set<FaceID>()
        for lg in latticeGroups where lattice.groupRoles[lg.id] != nil { named.formUnion(whole(lg)) }
        var faces: [FaceID] = []
        var seen = named
        for g in selection.groups where force.isProtected(g.id) {
            for f in whole(g) where !seen.contains(f) { seen.insert(f); faces.append(f) }
        }
        guard !faces.isEmpty else { return [] }
        let id = Self.protectKeepGroupID, depth = force.faceProtectDepthMM
        // ★ built once per input (the run's request is asked for on view passes too)
        var h = Hasher()
        h.combine(faces); h.combine(depth); h.combine(mesh.triangleCount); h.combine(mesh.faceIDs.count)
        let key = h.finalize()
        if let m = protectKeepMemo, m.key == key { return m.regions }
        let built = LatticeRegionEmission.regions(
            groups: [SelectionGroup(id: id, name: "Protect", colorIndex: 0, faces: faces)],
            roles: [id: .exclude],
            primitives: { _ in [] },
            includePrimitives: [],
            faceDepthMM: depth,
            groupDepthMM: { _ in depth },
            runFaceID: { [weak self] f in Int(self?.resolvedRunFaceID(f) ?? f) },
            facets: { f in LatticeFaceFacets.facets(face: f, in: mesh) },
            resolve: resolvedLatticeFace).regions
        protectKeepMemo = (key, built)
        return built
    }
    /// The last Protect keeps built, by their inputs' hash (`topologyProtectKeeps`).
    private var protectKeepMemo: (key: Int, regions: [LatticeRegionSpec])?

    /// The job's lattice regions from the lattice groups alone — no fixed-face skin. The skin's default depth is read from
    /// these (the cell the run may lay, the includes that name a fixed face).
    func latticeJobMainRegions() -> LatticeRegionEmission.Result {
        guard lattice.enabled else { return .init(regions: [], skippedFaces: 0) }
        let resolvedPrims: (UUID) -> [(prim: ManualPrimitive, depthMM: Double)] = { gid in
            self.force.manualPrimitives(for: gid).map { mp in
                let key = Self.manualFaceKey(mp.id)
                let d = self.clearanceMetric(groupID: gid, faceID: key, role: .slabDepth)?.resolved
                    ?? mp.resolvedDepthMM
                return (mp, d)
            }
        }
        let main = LatticeRegionEmission.regions(
            groups: latticeGroups,   // ★ B6: where the lattice goes (Flexible: Topology's groups, as today)
            roles: latticeEligibleRoles(),
            primitives: resolvedPrims,
            includePrimitives: lattice.includePrimitives.map { ($0, $0.resolvedDepthMM) },
            faceDepthMM: lattice.paintDepthMM,
            groupDepthMM: { [weak self] gid in
                self?.latticeSlabDepthMM(gid) ?? .nan
            },
            runFaceID: { [weak self] f in Int(self?.resolvedRunFaceID(f) ?? f) },
            // ★ §3c/§3d — the per-primitive role and depth overrides. Empty on
            // every project that has not used them ⇒ the emission is unchanged.
            selectableRoles: lattice.selectableRoles,
            selectableDepthMM: lattice.selectableDepthMM,
            groupDensities: lattice.groupDensities,
            groupGrading: lattice.resolvedAreaGrading,   // ★ B7 (E3): each area's own grading, from its Lattice page tab
            // ★ THE PER-REGION DENSITY AND THE IN-PLANE EXPAND REACH THE JOB
            // (maintainer, 2026-08-17). A control whose value no run consumes is
            // the decorative-primitive defect — these two lines are what stop it,
            // and `LatticeSlabExpandTests` caught this one missing.
            selectableDensity: lattice.selectableDensity,
            selectableExpandMM: lattice.selectableExpandMM,
            synthetic: latticeSyntheticFlags(),
            regionMembers: { [weak self] gid, rid in self?.latticeEmittedRegionMembers(gid, rid) },
            regionCuts: { [weak self] rid, f in self?.latticeRegionCutSets(rid, face: f) ?? [[]] },   // ★ batch E
            // ★ ruling (g): a region the run cannot consume is counted and NAMED
            droppedRegionName: { [weak self] gid, rid, role, groupRole in
                self?.latticeDroppedRegionName(group: gid, rid, role: role, groupRole: groupRole) },
            facets: { [weak self] f in
                guard let mesh = self?.viewerMesh else { return [] }
                return LatticeFaceFacets.facets(face: f, in: mesh)
            },
            solidAt: latticeSeamSolidAt(),
            resolve: resolvedLatticeFace)
        return main
    }

    // ★★ release 29 item 1 (LatticeReview's spec, approved by the reviewer as written 12-01 08:12Z): THE LATTICE STAGE READS
    // ONLY TOPOLOGY'S LOADS AND ANCHORS. Topology's Protect is Topology's own — its Optimize, and the Optimize that carries
    // the lattice, freeze the faces it holds (`faceProtectionSpecs`) — and nothing in the Lattice stage reads it: no Protect
    // region in the job's lattice (`latticeJobRegions`: his iPad notes 11-09 (2.3)'s Protect keep is gone), no Protect in the
    // checked job's protections (`latticeStageProtections`), none in the fixed-face skin (an Anchor face or piece Protect
    // also holds is skinned at D like any other, LatticeAnchorSkin), so none in the print file or the previews; and the
    // Lattice list, the role gate, the depths and the rows read it only through `latticeReadsProtect`, which is false on the
    // list. Loads, anchors and the auto Keep clear pass through as before. Flexible is not in this item: it keeps today's
    // reading. Older projects: no new migration and no notice (a face protected only in Topology is now latticed like any
    // face); the one reading left is the lattice list's MIGRATION (LatticeList's `topologyGatedLatticeRoles`, kept by
    // LatticeReview's ruling): it runs at every load of a snapshot with no list, and the list's getter re-reads live Protect
    // through it until a list exists, so a group an older run latticed on a Protect keeps its lattice — the group's own role,
    // never the Protect, reaches the job.
    // ★ The reviewer's rulings 12-09: fork 1 (a) — "Lattice this variant" carries the Lattice stage's protections, not the
    // retained run's (`variantJobProtections`); fork 2 (a) — Topology's own Optimize that carries the lattice is Topology's
    // run and sends release 28's request byte for byte, Protect keep included (`topologyLatticeJobRegions`).

    /// Whether the Lattice stage counts Topology's Protect on `group`: never on the lattice list (Structural / Aesthetic /
    /// Organic); Flexible, which still lattices Topology's own groups, as before.
    public func latticeReadsProtect(_ group: UUID) -> Bool { !usesLatticeList && force.isProtected(group) }

    /// The Lattice stage's checked job's protections (`AppModel.makeLatticeRunRequest`): the fixed-face skins alone
    /// (`withAnchorSkin`), each at its own depth — no Topology Protect, and no Protect depth of his (the one global depth is the
    /// default, `FaceProtection.defaultDepthMM`).
    public func latticeStageProtections(emission: LatticeRegionEmission.Result, wholePart: Bool) -> FaceProtectionSpecs {
        withAnchorSkin(([], FaceProtection.defaultDepthMM, [], [], [], []), emission: emission, wholePart: wholePart)
    }

    /// The whole faces (`anchorSkinWholeFaces`) the lattice groups with a role name — where the lattice has its own say.
    func latticeRoleWholeFaces() -> Set<FaceID> {
        var named = Set<FaceID>()
        for lg in latticeGroups where lattice.groupRoles[lg.id] != nil { named.formUnion(anchorSkinWholeFaces(lg)) }
        return named
    }

    /// ★ release 27 item 3 (LatticeReview's spec 11-30, answer 5a): THE FIXED-FACE SKIN ON THE OLD JOB — each fixed face's
    /// skin (`latticeAnchorSkinFaces`) is a No-lattice region at its depth, built from the face's own outline through the
    /// emission exactly as a Protect keep is (core: exclude beats include, so an include naming the face is cut to the skin).
    /// Its protection (`withAnchorSkin`) reads the deepest face region naming the face from the job's emission, so core's
    /// depth tie holds. Structural / Aesthetic only: Organic's skin is the new engine's (`latticeAnchorSkinProtects`); Flexible
    /// keeps its bytes. One synthetic group: each face's depth is its own selectable depth, so its key names the face.
    /// ★ #362's review 2: an anchor's Edit faces piece rides the same group as a region, so the emission's own piece path
    /// clips it to the piece exactly as a lattice group's piece is (`regionMembers` / `regionCuts`), at the piece's depth.
    /// `topologyProtect` (★ release 29, the reviewer's fork 2): release 28's plan, for Topology's own Optimize that carries the
    /// lattice (`topologyLatticeJobRegions`); it keeps its own memo, so the stage's and that run's never evict each other.
    private func latticeAnchorSkinRegions(main: LatticeRegionEmission.Result, topologyProtect: Bool = false) -> [LatticeRegionSpec] {
        guard usesLatticeList, !lattice.isOrganic, let mesh = viewerMesh else { return [] }
        let plan = latticeAnchorSkinPlan(main: main, topologyProtect: topologyProtect)
        let skin = plan.faces, pieces = plan.pieces
        guard !skin.isEmpty || !pieces.isEmpty else { return [] }
        let id = LatticeAnchorSkin.groupID
        var depths: [String: Double] = [:]
        for s in skin { depths[LatticeAnchorSkin.key(s.face)] = s.depthMM }
        for s in pieces { depths[LatticeAnchorSkin.key(region: s.region)] = s.depthMM }
        var h = Hasher()
        for s in skin { h.combine(s.face); h.combine(s.depthMM) }
        for s in pieces {
            h.combine(s.region); h.combine(s.depthMM)
            for leaf in faceRegions.resolvedLeaves(s.region) { h.combine(String(describing: faceRegions.region(leaf))) }
        }
        h.combine(mesh.triangleCount); h.combine(mesh.faceIDs.count)
        let key = h.finalize()
        if let m = topologyProtect ? topologySkinMemo : anchorSkinMemo, m.key == key { return m.regions }
        let built = LatticeRegionEmission.regions(
            groups: [SelectionGroup(id: id, name: "Solid skin", colorIndex: 0, faces: skin.map(\.face),
                                    regionIDs: pieces.map(\.region))],
            roles: [id: .exclude],
            primitives: { _ in [] },
            includePrimitives: [],
            faceDepthMM: lattice.paintDepthMM,
            groupDepthMM: { _ in .nan },
            runFaceID: { [weak self] f in Int(self?.resolvedRunFaceID(f) ?? f) },
            selectableDepthMM: depths,
            regionMembers: { [weak self] _, rid in self?.latticeRegionMembers(rid) },
            regionCuts: { [weak self] rid, f in self?.latticeRegionCutSets(rid, face: f) ?? [[]] },
            facets: { f in LatticeFaceFacets.facets(face: f, in: mesh) },
            resolve: resolvedLatticeFace).regions
        if topologyProtect { topologySkinMemo = (key, built) } else { anchorSkinMemo = (key, built) }
        return built
    }
    /// The last fixed-face skins built, by their inputs' hash (`latticeAnchorSkinRegions`).
    private var anchorSkinMemo: (key: Int, regions: [LatticeRegionSpec])?
    /// The same for Topology's own Optimize that carries the lattice (release 28's plan, `topologyProtect`).
    private var topologySkinMemo: (key: Int, regions: [LatticeRegionSpec])?

    /// ★ A face region the lattice CAN consume: a union of WHOLE faces (no cuts, no
    /// parts) — its member faces, each emitted as its own prism under the region's key.
    /// ★ BATCH E (his item 4): a cut sector or a union of pieces is its CLIPPED outlines (LatticeSectorOutline).
    public func latticeRegionMembers(_ rid: RegionID) -> [FaceID]? {
        if let r = faceRegions.region(rid), !r.cuts.isEmpty || !r.parts.isEmpty { return latticeSectorMembers(rid) }
        guard let mesh = viewerMesh, let r = faceRegions.region(rid),
              r.cuts.isEmpty, r.parts.isEmpty else { return nil }
        let members = FaceRegionGeometry.members(of: r, in: mesh)
        return members.isEmpty ? nil : members
    }

    /// The name a face region goes by — on the Selections row AND in the left-out notice.
    public func latticeRegionName(_ rid: RegionID) -> String {
        faceRegions.region(rid)?.name ?? "Region \(rid)"
    }

    /// A selectable's short name on the Flexible stage's rows, chips and cards. Two words at most (R7). A face keeps its
    /// number there until a ruling moves Flexible to the plain names (its own copy names faces "Face n" in many more places,
    /// so this alone would give one face two names on one screen). Lattice Setup reads `latticeRowName`.
    public func latticeSelectableName(_ ref: LatticeSelectableRef) -> String {
        switch ref {
        case let .face(_, f): return "Face \(runFaceID(f))"
        case .primitive: return "Primitive"
        case let .region(_, rid): return latticeRegionName(rid)
        }
    }

    /// A selectable's name on Lattice Setup's Selections rows, in its toasts, and in ruling 3's sentence: a face by its plain
    /// name (`faceName`), anything else as `latticeSelectableName`.
    /// ★ his 11-22 ("hold onto a name ... to rename the group/face/zone"): a Selections row renamed — a face keeps its own
    /// name (both stages read it), a piece or union its region's name. A zone is a group (its list renames it).
    public func renameSelectable(_ ref: LatticeSelectableRef, to name: String) {
        switch ref {
        case let .face(_, f): faceRegions.setFaceName(Int32(f), name)
        case let .region(_, rid): faceRegions.rename(rid, to: name)
        case .primitive: return
        }
        objectWillChange.send()
    }

    public func latticeRowName(_ ref: LatticeSelectableRef) -> String {
        switch ref {
        case let .face(_, f): return faceName(f)
        default: return latticeSelectableName(ref)
        }
    }

    /// A face's plain name: "Top face", "Hole 2, ⌀ 8 mm", "Rounded edge, R 3 mm" (FaceNames, the reviewer's ruling 11-06
    /// 09:41Z). Read from the part's own axes (up against its gravity, else +Z), never the camera, and the same words on
    /// Lattice Setup's rows and Topology's. Its number only while there is no mesh to read, or the face isn't on it.
    public func faceName(_ f: FaceID) -> String {
        if let own = faceRegions.faceNames[Int32(f)] { return own }   // ★ his 11-22: the name he gave it
        if let m = viewerMesh, let n = FaceNames.name(f, in: m, frame: .init(gravity: force.gravity)) { return n }
        return "Face \(runFaceID(f))"
    }

    /// ★ RULING 3 (maintainer, 2026-09-30): core's refusal of a variant document, in his words.
    /// Core's depth tie → "This result was optimized with a X mm protected skin under [wall], but
    /// the wall is Y mm deep. …", the wall named as its Selections row names it (the prism core
    /// stopped at, in wire order); any other refusal → core's own words. Nothing is re-derived:
    /// X and Y are core's.
    public func variantJobCoreRefusal(coreError: String, regions: [LatticeRegionSpec]) -> String {
        guard let m = LatticeVariantProtectionTie.parse(coreError: coreError) else {
            return LatticeVariantProtectionTie.coreWords(coreError)
        }
        // ★ the prism core REJECTED: on this face, at core's wall depth (core prints %f) — a face can
        // carry two prisms (a direct face of one group, a region member in another), and core
        // stops at the first that differs, not the first that exists (round 3 review)
        let prism = regions.first { $0.kind == .face && $0.faceID == m.faceID && abs($0.depthMM - m.wallMM) < 1e-5 }
            ?? regions.first { $0.kind == .face && $0.faceID == m.faceID }
        var ref: LatticeSelectableRef? = nil
        if let key = prism?.selectableKey {
            for g in latticeGroups {   // ★ B6
                if let f = g.faces.first(where: { LatticeSelectableRef.face(group: g.id, face: $0).key == key }) {
                    ref = .face(group: g.id, face: f); break
                }
                if let r = g.regionIDs.first(where: { LatticeSelectableRef.region(group: g.id, region: $0).key == key }) {
                    ref = .region(group: g.id, region: r); break
                }
            }
        }
        let name = ref.map(latticeRowName) ?? "Face \(m.faceID)"
        let expand = prism?.selectableKey.map { LatticeSlabExpand.clamp(lattice.selectableExpandMM[$0] ?? 0) } ?? 0
        // ★ ROUND 3 (maintainer, 2026-10-01): a depth is suggested only when the wall can be set to
        // it — at or below zero, or below the wall's minimum depth (`LatticeSlabDepth.minMM`, where
        // every depth write clamps), no depth clears the tie, so only Optimize again is offered.
        let setTo = m.protectionMM - expand
        let settable = setTo >= LatticeSlabDepth.minMM - 1e-9 && setTo <= LatticeSlabDepth.maxMM + 1e-9
        return LatticeVariantProtectionTie.sentence(m, wallName: name, setToMM: settable ? setTo : nil)
    }

    /// ★ RULING (g) (maintainer, 2026-09-30): the name a face region the run cannot consume is
    /// reported under, or nil when it is not a wall to report:
    /// - it is gone from the model (a stale id the user cannot find), or
    /// - its surface is emitted, WITH THE CHILD'S OWN ROLE, through an ANCESTOR that sits in the
    ///   same group (a whole-face parent folded over its cut children — `latticeRegionRefs`).
    ///   An Off ancestor emits nothing, and one with another role drops the child's own choice,
    ///   so either way the child is named.
    public func latticeDroppedRegionName(group gid: UUID, _ rid: RegionID,
                                         role: LatticeGroupRole, groupRole: LatticeGroupRole) -> String? {
        guard let r = faceRegions.region(rid) else { return nil }
        if let g = latticeGroups.first(where: { $0.id == gid }) {   // ★ B6
            var seen: Set<RegionID> = [rid]
            var up = r.parentID
            while let a = faceRegions.region(up), !seen.contains(a.id) {
                seen.insert(a.id)
                if g.regionIDs.contains(a.id), latticeRegionMembers(a.id) != nil,
                   LatticeSelectableRoles.role(for: .region(group: gid, region: a.id), groupRole: groupRole,
                                               overrides: lattice.selectableRoles) == role {
                    return nil   // the ancestor emits this surface with the child's own role
                }
                up = a.parentID
            }
        }
        return r.name
    }
    /// Whether this selectable's lattice choice reaches the run: faces and primitives
    /// always; a region when it is a union of whole faces (see `latticeRegionMembers`).
    /// ★ THE PART'S MATERIAL FOR THE SEAM TEST (2026-09-23): a 128-across occupancy of the
    /// viewer mesh, built once per mesh and kept, so `LatticeRegionEmission` can ask
    /// "is there material just beyond this outline edge" without a mesh of its own.
    private var latticeSeamOccupancy: (key: (Int, UInt64, UInt64), grid: LatticeVoxelGrid)? = nil
    func latticeSeamSolidAt() -> ((SIMD3<Double>) -> Bool)? {
        guard let mesh = viewerMesh, !mesh.indices.isEmpty else { return nil }
        let key = (mesh.indices.count, mesh.signature.contentHash, mesh.signature.topologyHash)
        let grid: LatticeVoxelGrid
        if let c = latticeSeamOccupancy, c.key == key { grid = c.grid } else {
            let t0 = Date()
            grid = LatticePreviewOccupancy.occupancy(positions: mesh.positions, indices: mesh.indices,
                                                    bounds: mesh.bounds, maxDim: 128)
            latticeSeamOccupancy = (key, grid)
            NSLog("DIAG seam occupancy: %dx%dx%d in %.2f s (once per mesh)", grid.nx, grid.ny, grid.nz, Date().timeIntervalSince(t0))
        }
        return { p in
            let g = (SIMD3<Float>(p) - grid.origin) / grid.spacing
            let i = Int(g.x.rounded()), j = Int(g.y.rounded()), k = Int(g.z.rounded())
            guard i >= 0, j >= 0, k >= 0, i < grid.nx, j < grid.ny, k < grid.nz else { return false }
            return grid.values[(k * grid.ny + j) * grid.nx + i] > 0.5
        }
    }

    public func latticeReachesTheRun(_ ref: LatticeSelectableRef) -> Bool {
        if case let .region(_, rid) = ref { return latticeRegionMembers(rid) != nil }
        return true
    }

    /// A face's exact B-rep geometry as the emission needs it; nil when the face
    /// has none (STL pseudo-face, cone, spline). Extracted so the whole-part
    /// emission and the per-group one used by the density control resolve faces
    /// through ONE closure — two copies could disagree about which faces exist.
    private var resolvedLatticeFace: (FaceID) -> LatticeRegionEmission.ResolvedFace? {
        { [weak self] f in
                guard let mesh = self?.viewerMesh, let geo = mesh.faceGeometry(f) else { return nil }
                if geo.isCylinder {
                    guard let span = mesh.faceAxialSpan(
                        f, axisPoint: SIMD3<Float>(geo.axisPoint),
                        axisDir: SIMD3<Float>(geo.axisDir)) else { return nil }
                    // ★ his iPad notes 11-09 (2.4): a curved face's region reaches its depth (a hole's OUT from its radius).
                    // Lattice Setup's list only: Flexible's regions keep today's bytes (its rounds are reported, not moved).
                    let dir = simd_length(geo.axisDir) > 1e-9 ? simd_normalize(geo.axisDir) : geo.axisDir
                    let concave: Bool? = (self?.usesLatticeList ?? false)
                        ? FaceTopology.boreAxisMetrics(f, in: mesh, axisPoint: SIMD3<Float>(geo.axisPoint),
                                                       axisDir: SIMD3<Float>(dir)).concave
                        : nil
                    return .cylinder(axisPoint: geo.axisPoint, axisDir: geo.axisDir,
                                     radiusMM: geo.cylinderRadiusMM,
                                     spanLoMM: Double(span.lo), spanHiMM: Double(span.hi), concave: concave)
                }
                if geo.isPlane {
                    // ★ THE ONE BUILDER — see `LatticeRegionEmission.planeFor`. It
                    // owns the frame the outline is expressed in, so production and
                    // the tests cannot construct it differently. They did: the loops
                    // were built on the OUTWARD normal while containment is tested
                    // on the INWARD one, and `basis` flips `u` with the normal, so
                    // the region landed mirrored.
                    return LatticeRegionEmission.planeFor(face: f, in: mesh)
                }
                return nil
        }
    }

    /// ★ THE PER-REGION DENSITY CONTROL'S ROWS (task
    /// 2026-08-16-per-sector-density-override, §3). One row per INCLUDE role
    /// group, each carrying core's own derivation for that group's thinnest
    /// region — the valid range, the cell, the strut, the cells-per-member.
    ///
    /// The regions are produced by `latticeJobRegions()` filtered to ONE group at
    /// a time through the same emission the run uses, so a group whose faces have
    /// no usable B-rep geometry contributes no row rather than a row about a
    /// region that will never be emitted. Run == picture, the whole page's rule.
    public func latticeSectorDensityRows() -> [LatticeSectorDensity.Row] {
        let roles = latticeEligibleRoles()
        // The emission's order is the selection's own: include primitives first,
        // then each role group's primitives and faces in group order. Rebuilding
        // per group by re-running the emission with a single-group selection is
        // the only way to attribute a region to its group WITHOUT a second
        // ordering assumption, and it is the same function either way.
        return LatticeSectorDensity.rows(
            groups: latticeGroups, roles: roles,   // ★ B6
            densities: lattice.groupDensities,
            regionsFor: { [weak self] gid in
                guard let self, let g = self.latticeGroups.first(where: { $0.id == gid })
                else { return [] }
                return LatticeRegionEmission.regions(
                    groups: [g], roles: roles,
                    primitives: self.resolvedLatticePrimitives,
                    includePrimitives: [],
                    faceDepthMM: self.lattice.paintDepthMM,
                    groupDepthMM: { [weak self] id in self?.latticeSlabDepthMM(id) ?? .nan },
                    runFaceID: { [weak self] f in Int(self?.resolvedRunFaceID(f) ?? f) },
                    groupDensities: self.lattice.groupDensities,
                    selectableDensity: self.lattice.selectableDensity,
                    selectableExpandMM: self.lattice.selectableExpandMM,
                    synthetic: self.latticeSyntheticFlags(),
                    resolve: { [weak self] f in self?.resolvedLatticeFace(f) }).regions
            },
            topology: lattice.topologyID,
            minExtrudableWidthMM: printParams.strutLineWidthMM,
            maxRelativeDensity: LatticeSettings.jobDensityCap(topologyID: lattice.topologyID,
                                                              allowQuilt: lattice.allowQuilt,
                                                              algorithm: lattice.algorithm))
    }

    // MARK: - lattice page role helpers (handoff 2026-07-30-lattice-page)
    //
    // The page's three region roles map onto three EXISTING, distinct concepts —
    // never a new parallel one (bar B3). Since round-2 the include/exclude
    // carriers are the unified library's GROUP ROLES (`lattice.groupRoles` →
    // `lattice.regions` on the job); the helpers below are the legacy stores,
    // kept working for old snapshots and their pinned tests:
    //   clearance       → a keep-clear group + manual primitive (loads.clearances)
    //   lattice-include → LatticeSettings.includePrimitives (now emitted as
    //                     role=include regions too)
    //   lattice-exclude → a protect group (loads.face_protections, FrozenSolid)

    /// Append a lattice-INCLUDE primitive, centred + sized off the model like the
    /// legacy single region. Returns its id. Undo via republish (BAR U4).
    @discardableResult
    public func addLatticeIncludePrimitive(_ kind: ManualPrimitive.Kind) -> UUID? {
        guard let mesh = viewerMesh else { return nil }
        let c = SIMD3<Double>(mesh.bounds.center)
        let r = max(1.0, Double(mesh.bounds.radius))
        let p: ManualPrimitive = kind == .bolt
            ? .defaultBolt(at: c, radiusMM: r * 0.4, halfLengthMM: r * 0.8)
            : .defaultFace(at: c, halfMM: r * 0.5)
        lattice.includePrimitives.append(p)
        return p.id
    }

    /// Update / remove an include primitive by id.
    public func updateLatticeIncludePrimitive(_ p: ManualPrimitive) {
        guard let i = lattice.includePrimitives.firstIndex(where: { $0.id == p.id }) else { return }
        lattice.includePrimitives[i] = p
    }
    public func removeLatticeIncludePrimitive(id: UUID) {
        lattice.includePrimitives.removeAll { $0.id == id }
    }

    /// Add a CLEARANCE primitive from the lattice page: a dedicated keep-clear
    /// group holding one hand-placed primitive, riding the exact machinery the
    /// workspace's manual clearances use (`ForceModel.addManualPrimitive` →
    /// `clearanceSpecs` → `loads.clearances`). Returns (group, primitive) ids.
    @discardableResult
    public func addLatticeClearancePrimitive(_ kind: ManualPrimitive.Kind) -> (group: UUID, primitive: UUID)? {
        guard viewerMesh != nil else { return nil }
        let gid = selection.addGroup()
        selection.rename(gid, to: "Clearance")
        guard let pid = addManualPrimitive(kind, to: gid) else { return nil }
        return (gid, pid)
    }

    /// The dedicated lattice-EXCLUDE (protect) group, created on first use. Its
    /// faces ship as `loads.face_protections` (FrozenSolid — material KEPT SOLID),
    /// the opposite polarity of a clearance; one protect concept, no twin.
    public func latticeExcludeGroupID(createIfNeeded: Bool) -> UUID? {
        if let g = selection.groups.first(where: { $0.name == Self.latticeExcludeGroupName }) {
            return g.id
        }
        guard createIfNeeded else { return nil }
        let gid = selection.addGroup()
        selection.rename(gid, to: Self.latticeExcludeGroupName)
        force.setProtected(gid, true)
        return gid
    }
    public static let latticeExcludeGroupName = "Lattice-exclude"

    /// Toggle a painted face for the page's paint pane. Include faces live on
    /// `LatticeSettings.paintedIncludeFaces` (preview scope — no job carrier, the
    /// reported gap); exclude faces live on the protect group above (a real job
    /// field). Returns true if the face is now painted.
    @discardableResult
    public func toggleLatticePaintFace(_ face: FaceID, role: LatticeRegionRole) -> Bool {
        switch role {
        case .include:
            let f = Int(face)
            if let i = lattice.paintedIncludeFaces.firstIndex(of: f) {
                lattice.paintedIncludeFaces.remove(at: i)
                return false
            }
            lattice.paintedIncludeFaces.append(f)
            return true
        case .exclude:
            guard let gid = latticeExcludeGroupID(createIfNeeded: true) else { return false }
            if let g = selection.groups.first(where: { $0.id == gid }), g.faces.contains(face) {
                selection.removeFaces([face], from: gid)
                return false
            }
            selection.addFaces([face], to: gid)
            force.setProtected(gid, true)
            return true
        case .clearance:
            return false   // the paint pane offers include/exclude only (the prototype's rule)
        }
    }

    // MARK: - manual primitive editing (handoff group-editing)

    /// Add a hand-placed primitive to `group` (the group the user is locked into).
    /// It is placed at the model centre and sized off the model radius so it is
    /// visible without editing; the user then moves it (with detents) and tunes the
    /// distances. Placing a keep-out implies keep-clear ON for the group, so the
    /// picture + run include it. Returns the new primitive's id. Republishing arms
    /// the undo debounce (BAR B5); the sidecar is refreshed (BAR B3).
    @discardableResult
    public func addManualPrimitive(_ kind: ManualPrimitive.Kind, to group: UUID) -> UUID? {
        guard let mesh = viewerMesh,
              forceKeptGroups.contains(where: { $0.id == group }) else { return nil }   // ★ B6: a lattice group's primitives too
        let c = SIMD3<Double>(mesh.bounds.center)
        let r = max(1.0, Double(mesh.bounds.radius))
        let p: ManualPrimitive = kind == .bolt
            ? .defaultBolt(at: c, radiusMM: r * 0.08, halfLengthMM: r * 0.25)
            : .defaultFace(at: c, halfMM: r * 0.2)
        let id = force.addManualPrimitive(p, to: group)
        // A manual primitive is its OWN explicit keep-out — `clearanceSpecs` emits it
        // unconditionally, so we do NOT flip the group's keep-clear affix (which would
        // also, wrongly, start clearing the group's other selected faces).
        persistClearances()
        return id
    }

    /// Move a manual primitive to `freeCenter` with MAGNETIC DETENTS, returning the
    /// snap labels ("world Z axis", "co-axial", …) the UI surfaces. Snaps the axis to
    /// the world principal axes and to nearby group primitives, and the centre onto
    /// bore-axis points / other primitives — so a hand-placed keep-out lands parallel
    /// to and concentric with the part's real holes instead of askew. Pure detent math
    /// in `ManualPrimitiveDetent`; this supplies the targets and writes the result.
    @discardableResult
    public func moveManualPrimitive(id: UUID, in group: UUID,
                                    to freeCenter: SIMD3<Double>, snap: Bool = true) -> [String] {
        guard var p = force.manualPrimitives(for: group).first(where: { $0.id == id }) else { return [] }
        // Detent OVERRIDE (the gizmo's "magnet" toggle): with snap off, no targets are
        // offered, so the primitive follows the finger exactly — the explicit way to place
        // a keep-out a snap would otherwise pull off-target. (Dragging past the 3 mm / 8°
        // tolerance also releases a snap, since `apply` only snaps WITHIN tolerance.)
        let targets = snap ? manualDetentTargets(excluding: id, in: group) : []
        let result = ManualPrimitiveDetent.apply(freeCenter: freeCenter, axis: p.axis, targets: targets)
        p.center = result.center
        p.axis = result.axis
        force.updateManualPrimitive(p, in: group)
        persistClearances()
        return result.labels
    }

    /// Rotate a manual primitive's ORIENTATION to `newAxis` (its bolt axis_dir / face
    /// normal) with magnetic AXIS detents (snap to the world principal axes + nearby
    /// primitive/bore axes), returning the snap labels. The CENTRE is unchanged — rotation
    /// is about the primitive's own origin. Rotation is expressed PURELY by the direction
    /// vector (see `PrimitiveGizmo`'s schema note), so it reaches the run through `spec()`'s
    /// `axisDir`/`normal` with no schema change. Arms undo + refreshes the sidecar (G3).
    /// `from` is the orientation the drag GRABBED (its start axis). Passing it lets the
    /// detent drop the world/primitive axis the primitive is already sitting on, so a small
    /// turn is not snapped straight back to where it started — the 8° dead-zone that made all
    /// three ribbons read as dead (2026-07-27 ribbon-rotation fix). The axis still snaps to a
    /// DIFFERENT principal/bore axis as the drag approaches one. `nil` keeps the old behaviour.
    @discardableResult
    public func rotateManualPrimitive(id: UUID, in group: UUID,
                                      to newAxis: SIMD3<Double>, from startAxis: SIMD3<Double>? = nil,
                                      snap: Bool = true) -> [String] {
        guard var p = force.manualPrimitives(for: group).first(where: { $0.id == id }) else { return [] }
        let targets = snap ? manualDetentTargets(excluding: id, in: group) : []
        let result = ManualPrimitiveDetent.apply(freeCenter: p.center, axis: newAxis,
                                                 targets: targets, leavingAxis: startAxis)
        p.axis = result.axis                    // keep p.center — rotation is in place
        force.updateManualPrimitive(p, in: group)
        persistClearances()
        // Only AXIS-kind snaps are meaningful here (the centre didn't move).
        return result.snapped.filter { $0.kind != .point }.map(\.label)
    }

    /// COPY a manual primitive: an INDEPENDENT duplicate (fresh id) in the same group,
    /// nudged clear of the original so it doesn't hide it. Because `ManualPrimitive` is a
    /// value type the copy shares NO storage — editing it never touches the original (G6).
    /// Arms undo + refreshes the sidecar. Returns the new id (nil if the source is gone).
    @discardableResult
    /// `nudge: false` (Copy mode, his iPad 2026-10-27): the copy stays exactly where the primitive is, and the primitive
    /// itself is the one that moves on.
    public func copyManualPrimitive(id: UUID, in group: UUID, nudge: Bool = true) -> UUID? {
        guard let src = force.manualPrimitives(for: group).first(where: { $0.id == id }) else { return nil }
        let copy = ManualPrimitive(id: UUID(), kind: src.kind, center: src.center + (nudge ? copyOffset(for: src) : .zero),
                                   axis: src.axis, radiusMM: src.radiusMM, halfLengthMM: src.halfLengthMM,
                                   halfUMM: src.halfUMM, halfWMM: src.halfWMM, override: src.override)
        let newID = force.addManualPrimitive(copy, to: group)
        persistClearances()
        return newID
    }

    /// A small model-space nudge so a copy is visibly distinct from its original — twice the
    /// primitive's own size, along the world axis most perpendicular to its axis.
    private func copyOffset(for p: ManualPrimitive) -> SIMD3<Double> {
        let size = p.kind == .bolt ? max(p.radiusMM, 1) : max(p.halfUMM, 1)
        let a = simd_abs(p.axis)
        let dir: SIMD3<Double> = (a.x <= a.y && a.x <= a.z) ? SIMD3(1, 0, 0)
                               : (a.y <= a.z) ? SIMD3(0, 1, 0) : SIMD3(0, 0, 1)
        return dir * (size * 2)
    }

    /// Convert an AUTO-found clearance on `face` into an explicit MANUAL primitive so a
    /// gizmo can move/rotate it (G2 decision). An auto primitive's geometry is DERIVED from
    /// the B-rep face and re-read core-side every run — there is nowhere to store a dragged
    /// centre/axis. So the instant the user grabs its gizmo we MATERIALISE the face's current
    /// resolved geometry as a `ManualPrimitive` (carrying the exact override over, so no value
    /// jumps) and SUPPRESS the auto face — an EXPLICIT conversion in the model, never implicit.
    /// The manual primitive resolves to the identical mask (B2). Returns the new id, or nil for
    /// a face with no usable B-rep geometry (STL / non-cyl-non-planar).
    @discardableResult
    public func convertAutoClearanceToManual(face f: FaceID, in group: UUID) -> UUID? {
        guard let mesh = viewerMesh, let geo = mesh.faceGeometry(f) else { return nil }
        let ov = force.clearanceOverride(forGroup: group, face: f)
        let mp: ManualPrimitive
        if geo.isCylinder {
            let span = mesh.faceAxialSpan(f, axisPoint: SIMD3<Float>(geo.axisPoint),
                                          axisDir: SIMD3<Float>(geo.axisDir))
            let halfLen = span.map { Double(($0.hi - $0.lo)) * 0.5 } ?? geo.cylinderRadiusMM
            let mid = span.map { Double(($0.lo + $0.hi)) * 0.5 } ?? 0
            let center = geo.axisPoint + ManualPrimitive.unit(geo.axisDir) * mid
            mp = ManualPrimitive(kind: .bolt, center: center, axis: geo.axisDir,
                                 radiusMM: geo.cylinderRadiusMM, halfLengthMM: halfLen, override: ov)
        } else if geo.isPlane {
            let outline = mesh.facePlaneOutline(f, planeNormal: SIMD3<Float>(geo.planeNormal),
                                                planeOrigin: SIMD3<Float>(geo.planeOrigin))
            let halfU = outline.map { Double($0.halfU) } ?? ClearanceSuggestion.faceSlabDepthMM
            let halfW = outline.map { Double($0.halfV) } ?? ClearanceSuggestion.faceSlabDepthMM
            let center = outline.map { SIMD3<Double>($0.center) } ?? geo.planeOrigin
            mp = ManualPrimitive(kind: .face, center: center, axis: geo.planeNormal,
                                 halfUMM: halfU, halfWMM: halfW, override: ov)
        } else {
            return nil
        }
        let id = force.addManualPrimitive(mp, to: group)
        force.suppressClearanceFace(f, in: group)   // the auto face no longer clears IN THIS GROUP (no double-count)
        persistClearances()
        return id
    }

    /// The detent targets for moving a primitive: the world principal axes, plus each
    /// OTHER group primitive's axis (for co-axial / parallel snaps) and centre, plus
    /// the group's bore faces' axis points (snap onto a real hole the finder found).
    private func manualDetentTargets(excluding id: UUID, in group: UUID) -> [PrimitiveSnapTarget] {
        var targets = ManualPrimitiveDetent.worldAxisTargets()
        var i = 0
        for other in force.manualPrimitives(for: group) where other.id != id {
            i += 1
            targets.append(.init(kind: .primitiveAxis, point: other.center, direction: other.axis,
                                 label: "\(other.kind.word) \(i)"))   // ★ B10: "box 2", never "primitive 2"
            targets.append(.init(kind: .point, point: other.center, label: "\(other.kind.word) \(i) centre"))
        }
        if let mesh = viewerMesh, let g = selection.groups.first(where: { $0.id == group }) {
            for f in keepClearFaces(g) where FaceTopology.isFastenerBore(f, in: mesh) {
                if let geo = mesh.faceGeometry(f) {   // isFastenerBore ⇒ a fitted cylinder
                    targets.append(.init(kind: .primitiveAxis, point: geo.axisPoint,
                                         direction: geo.axisDir, label: "bore axis"))
                    targets.append(.init(kind: .point, point: geo.axisPoint, label: "bore centre"))
                }
            }
        }
        return targets
    }

    /// Edit a manual primitive's distance override (margin / axial / depth). `mm ==
    /// nil` reverts that field to the Auto suggestion, matching the auto-primitive
    /// chips. Republishes (undo) + refreshes the sidecar.
    public func setManualMargin(id: UUID, in group: UUID, mm: Double?) {
        mutateManual(id: id, in: group) { $0.override.concentricMarginMM = mm }
    }
    public func setManualAxial(id: UUID, in group: UUID, mm: Double?) {
        mutateManual(id: id, in: group) { $0.override.axialClearanceMM = mm }
    }
    public func setManualSlab(id: UUID, in group: UUID, mm: Double?) {
        mutateManual(id: id, in: group) { $0.override.slabDepthMM = mm }
    }

    /// Edit a manual PLANE's in-plane extents — the Length + Width exposure. The UI
    /// works in FULL extents (what a user measures across the slab with calipers), so
    /// the ÷2 to the core rasterizer's CENTRED half-extents (`half_u_mm`/`half_w_mm`)
    /// happens HERE, at the one boundary, and nowhere else. `fullMM` is the full
    /// length/width; an emptied field (nil) is IGNORED — an extent is the primitive's
    /// own geometry, not a clearance distance, so it has no "Auto" to revert to. A
    /// non-positive entry is floored to one grid step of half-extent so the slab never
    /// collapses to zero area. Length ↔ the U axis (`halfUMM`), Width ↔ the W axis
    /// (`halfWMM`); the (u,w) basis is derived from the normal identically for auto +
    /// manual. Mutating `force` arms the EXISTING undo debounce (B5/P4) and refreshes
    /// the sidecar (B3), exactly as the Depth override does.
    public func setManualLength(id: UUID, in group: UUID, mm fullMM: Double?) {
        guard let full = fullMM else { return }
        mutateManual(id: id, in: group) { $0.halfUMM = Swift.max(ClearanceQuantize.stepMM, full * 0.5) }
    }
    public func setManualWidth(id: UUID, in group: UUID, mm fullMM: Double?) {
        guard let full = fullMM else { return }
        mutateManual(id: id, in: group) { $0.halfWMM = Swift.max(ClearanceQuantize.stepMM, full * 0.5) }
    }
    private func mutateManual(id: UUID, in group: UUID, _ body: (inout ManualPrimitive) -> Void) {
        guard var p = force.manualPrimitives(for: group).first(where: { $0.id == id }) else { return }
        body(&p)
        force.updateManualPrimitive(p, in: group)
        persistClearances()
    }

    /// A group's manual primitives (for the locked editor).
    public func manualPrimitives(in group: UUID) -> [ManualPrimitive] {
        force.manualPrimitives(for: group)
    }

    /// Delete ONE manual primitive from a group (the "−" on its row).
    public func removeManualPrimitive(id: UUID, from group: UUID) {
        force.removeManualPrimitive(id: id, from: group)
        persistClearances()
    }

    /// DELETE an auto-found clearance primitive (the "−" on an auto bore/plane row):
    /// suppress that face's keep-out. Works on auto-found primitives, which is the
    /// more frequently used half because the finder OVER-finds. Persisted to the
    /// sidecar so it stays deleted across re-detect / resolution / re-import (B3).
    public func deleteAutoClearance(face: FaceID, in group: UUID) {
        force.suppressClearanceFace(face, in: group)
        persistClearances()
    }

    /// Restore a deleted auto clearance (undo affordance).
    public func restoreAutoClearance(face: FaceID, in group: UUID) {
        force.unsuppressClearanceFace(face, in: group)
        persistClearances()
    }

    /// The Phase B drag-handle anchors for every rendered clearance volume, grouped by
    /// the owning selection group + face. Built from the SAME resolved geometry as
    /// `clearanceVolumes()`, so a handle sits on the exact wall / cap / face the run
    /// keeps clear. A degenerate volume contributes no handles (nothing to drag); such
    /// entries are dropped so the caller iterates only live handles.
    public func clearanceHandles() -> [(groupID: UUID, faceID: Int, handles: [ClearanceHandle])] {
        resolvedClearances().compactMap { rc in
            let hs = ClearanceHandles.handles(for: rc.volume,
                                              boreRadiusMM: rc.boreRadiusMM,
                                              axialSpan: rc.axialSpan)
            return hs.isEmpty ? nil : (rc.groupID, rc.faceID, hs)
        }
    }

    /// The representative bore radius (mm) of a group — the first cylindrical face's
    /// EXACT radius — for its "Auto · N mm" labels. Nil if the group has no bore
    /// geometry (STL, or a non-cylindrical selection).
    public func clearanceBoreRadius(for g: SelectionGroup) -> Double? {
        guard let mesh = viewerMesh else { return nil }
        for f in keepClearFaces(g) {
            if let geo = mesh.faceGeometry(f), geo.isCylinder { return geo.cylinderRadiusMM }
        }
        return nil
    }

    /// ONE cylindrical face's EXACT radius (mm), or nil for a planar / STL / manual face.
    private func faceBoreRadiusMM(_ f: FaceID) -> Double? {
        guard let mesh = viewerMesh, let geo = mesh.faceGeometry(f), geo.isCylinder else { return nil }
        return geo.cylinderRadiusMM
    }

    // MARK: - the single clearance-value source (DEFECT 1 fix)

    /// The resolved clearance metric (override + Auto) for ONE role of ONE clearance
    /// primitive, keyed by the SAME `(groupID, faceID)` the viewport handle carries and
    /// the Selections-panel row identifies. This is THE single value every surface reads:
    ///
    ///   • a MANUAL primitive (negative sentinel `faceID`) reads its OWN stored geometry +
    ///     override — the panel used to do this while the viewport chip fell back to a
    ///     B-rep face lookup that returned nil (→ 0 mm), the whole of DEFECT 1;
    ///   • an AUTO primitive (real `faceID`) reads the B-rep face's exact radius + the
    ///     group's effective override (per-bore when unsynced, shared when synced).
    ///
    /// Nil only when the face/primitive no longer exists. Callers render `.resolved`; the
    /// pill also gets `.override` (nil ⇒ show "Auto") and `.auto` (the suggestion).
    public func clearanceMetric(groupID: UUID, faceID: Int,
                                role: ClearanceMetric.Role) -> ClearanceMetric? {
        if faceID < 0 {
            guard let mp = force.manualPrimitives(for: groupID)
                .first(where: { Self.manualFaceKey($0.id) == faceID }) else { return nil }
            return mp.metric(role)   // the primitive's OWN single source
        }
        let f = FaceID(faceID)
        let ov = force.clearanceOverride(forGroup: groupID, face: f)
        switch role {
        case .margin:
            guard let r = faceBoreRadiusMM(f) else { return nil }
            return ClearanceMetric(override: ov.concentricMarginMM,
                                   auto: ClearanceSuggestion.boltMarginMM(boreRadiusMM: r))
        case .axial:
            guard let r = faceBoreRadiusMM(f) else { return nil }
            return ClearanceMetric(override: ov.axialClearanceMM,
                                   auto: ClearanceSuggestion.boltAxialMM(boreRadiusMM: r))
        case .slabDepth:
            return ClearanceMetric(override: ov.slabDepthMM, auto: ClearanceSuggestion.faceSlabDepthMM)
        }
    }

    /// WRITE one clearance role's value (mm; nil ⇒ revert to Auto), keyed by the SAME
    /// `(groupID, faceID)` as `clearanceMetric`. Routes a MANUAL primitive to its own
    /// override (arming undo + refreshing the sidecar) and an AUTO primitive to the
    /// group/bore override — so a viewport handle drag lands in the right place for
    /// both origins, not just the panel-only manual path it used to.
    public func writeClearanceMetric(groupID: UUID, faceID: Int,
                                     role: ClearanceMetric.Role, mm: Double?) {
        if faceID < 0 {
            guard let mp = force.manualPrimitives(for: groupID)
                .first(where: { Self.manualFaceKey($0.id) == faceID }) else { return }
            switch role {
            case .margin:    setManualMargin(id: mp.id, in: groupID, mm: mm)
            case .axial:     setManualAxial(id: mp.id, in: groupID, mm: mm)
            case .slabDepth: setManualSlab(id: mp.id, in: groupID, mm: mm)
            }
            return
        }
        let f = FaceID(faceID)
        switch role {
        case .margin:    force.setClearanceMargin(group: groupID, face: f, mm: mm)
        case .axial:     force.setClearanceAxial(group: groupID, face: f, mm: mm)
        case .slabDepth: force.setClearanceSlab(group: groupID, face: f, mm: mm)
        }
    }

    /// A group's model-space outward normal (mean of its faces' normals), or nil.
    /// ★★ A LOAD GROUP'S DIRECTION, OR WHY IT HAS NONE (the reviewer, 2026-10-09, #362's find:
    /// "refuse or resolve the case in plain words"). ONE verdict for the job (`loadCase`), the
    /// Optimize pre-flight (`loadGroupDiagnoses`) and the load-path picture.
    public enum LoadDirectionVerdict: Equatable, Sendable {
        /// The force vector in the model frame (N).
        case vector(SIMD3<Float>)
        /// Why there is none, naming the group.
        case refused(String)
    }

    /// How far a Push or Pull group's face normals must agree: the length of their mean, 1 for
    /// faces that all face one way, 0 for two that face opposite ways. Below this the mean is a
    /// direction no face has — two opposite faces cancel to nothing, and a bore's faces cancel
    /// round its axis — so the group is refused rather than pushed somewhere arbitrary. 0.5 is
    /// the line where the faces agree more than they disagree (a half-cylinder reads 0.64).
    public static let loadNormalAgreementFloor: Float = 0.5

    /// nil when the group is not a load.
    public func loadDirection(for id: UUID) -> LoadDirectionVerdict? {
        guard let g = selection.groups.first(where: { $0.id == id }),
              case let .load(direction, _) = force.kind(for: id) else { return nil }
        var n = SIMD3<Float>(0, 0, 1)        // read only by a Push or Pull
        if direction != .gravity {
            switch loadNormalVerdict(g, direction, aim: force.aim(for: id)) {
            case .refused(let why): return .refused(why)
            case .vector(let v): n = v
            }
        }
        guard var f = force.loadForceVectorModel(id, groupNormal: n) else {
            return .refused("“\(g.name)” has no direction to load.")
        }
        // ★ Loads and lists §7 (his answer: "both loads act at the same moment together"): the group's further loads add to
        // it, each by its own Kind, weight and aim. None: `f` is the first load's own vector, so the job is byte-identical.
        for e in force.extraLoads(id) {
            var en = SIMD3<Float>(0, 0, 1)
            if e.direction != .gravity {
                switch loadNormalVerdict(g, e.direction, aim: e.aim) {
                case .refused(let why): return .refused(why)
                case .vector(let v): en = v
                }
            }
            guard let ef = force.extraForceVectorModel(e, groupNormal: en) else {
                return .refused("“\(g.name)” has no direction to load.")
            }
            f += ef
        }
        return .vector(f)
    }

    /// The normal one Push or Pull presses against (`.vector`), or why there is none, in words naming the group.
    private func loadNormalVerdict(_ g: SelectionGroup, _ direction: LoadDirection, aim: LoadAim?) -> LoadDirectionVerdict {
        switch loadFaceNormal(g, aim: aim) {
        case .noFace:
            return .refused("“\(g.name)” has no face for \(direction.title) to act on.")
        case .opposite:
            return .refused("“\(g.name)”: its faces face opposite ways, so \(direction.title) has no "
                            + "single direction. Put them in separate groups, or load it by weight.")
        case .normal(let v): return .vector(v)
        }
    }

    /// ★ Track "Loads and lists" §1 (his go 2026-11-30): the normal a Push or Pull presses against. Faces that agree: their
    /// mean (as before). Faces that disagree: a bore (or bore + chamfer) presses along its axis (`LoadBoreAxis`), aimed or
    /// not; other faces aimed by an axis or a vector need no normal (an axis then pushes −axis); un-aimed, they are refused.
    enum LoadFaceNormal: Equatable { case normal(SIMD3<Float>), opposite, noFace }

    func loadFaceNormal(_ g: SelectionGroup) -> LoadFaceNormal { loadFaceNormal(g, aim: force.aim(for: g.id)) }

    /// The same, for a load with `aim` (a group's further loads each have their own).
    func loadFaceNormal(_ g: SelectionGroup, aim: LoadAim?) -> LoadFaceNormal {
        guard let (mean, agreement) = groupNormalAgreement(g) else { return .noFace }
        if agreement >= Self.loadNormalAgreementFloor { return .normal(mean) }
        // ★ Release 28 fix c: a bore's outward axis is its normal, aimed or not — Details' "From the face / Around" and the aim
        // pop-up read their angles against it, and a zero base made them NaN
        if let b = groupBore(g) { return .normal(b.outward) }
        switch aim {
        case .axis?, .vector?: return .normal(.zero)   // faces that disagree and make no bore: the aim alone (an axis: −axis)
        case .face?, nil: return .opposite
        }
    }

    /// The group's bore (its outward axis and centroid), or nil when its faces do not make one.
    public func groupBore(_ g: SelectionGroup) -> LoadBoreAxis.Bore? {
        guard let mesh = viewerMesh else { return nil }
        var faces = Set(g.faces)
        for r in g.regionIDs {
            guard let region = faceRegions.region(r) else { continue }
            faces.formUnion(FaceRegionGeometry.members(of: region, in: mesh))
        }
        return LoadBoreAxis.bore(faces: faces, in: mesh)
    }

    /// The model-frame normal a load's arrow reads (the same one the job uses), or nil when refused, not a Push or Pull,
    /// or aimed on faces that disagree (the aim alone decides then).
    public func loadFaceNormalModel(for id: UUID) -> SIMD3<Float>? { loadFaceNormalModel(for: id, aim: force.aim(for: id)) }

    /// The same for a load with `aim` (one of the group's further loads).
    public func loadFaceNormalModel(for id: UUID, aim: LoadAim?) -> SIMD3<Float>? {
        guard let g = selection.groups.first(where: { $0.id == id }),
              case .normal(let n) = loadFaceNormal(g, aim: aim), simd_length(n) > 1e-6 else { return nil }
        return n
    }

    /// ★ §1: "When the arrow is first shown for such a group, store the result as its aim so it never flips." An un-aimed
    /// Push or Pull on a bore gets its bore direction stored as a custom aim (Push sense) — the group's further loads too
    /// (§7). Returns true when it stored one.
    @discardableResult
    public func pinBoreAim(_ id: UUID) -> Bool {
        guard let g = selection.groups.first(where: { $0.id == id }), force.kind(for: id).isLoad,
              let (_, agreement) = groupNormalAgreement(g), agreement < Self.loadNormalAgreementFloor else { return false }
        var pinned = false
        var bore: LoadBoreAxis.Bore?? = nil   // found once, when a load needs it
        func found() -> LoadBoreAxis.Bore? { if bore == nil { bore = .some(groupBore(g)) }; return bore! }
        if let k = force.kind(for: id).loadDirection, k != .gravity, force.aim(for: id) == nil, let b = found() {
            force.setAim(id, .vector(-b.outward)); pinned = true
        }
        for e in force.extraLoads(id) where e.direction != .gravity && e.aim == nil {
            guard let b = found() else { break }
            force.setExtraAim(id, e.id, .vector(-b.outward)); pinned = true
        }
        return pinned
    }

    /// ★ The Optimize pre-flight's diagnoses (099 D3), from the SAME verdict the job is built
    /// from — so the two can no longer disagree. `mayNotRegister` is the view's voxel-footprint test.
    public func loadGroupDiagnoses(mayNotRegister: (SelectionGroup) -> Bool = { _ in false })
        -> [LoadGroupDiagnosis] {
        selection.groups.compactMap { g in
            guard let verdict = loadDirection(for: g.id) else { return nil }
            let health: LoadGroupHealth
            switch verdict {
            case .refused(let why):
                health = .noDirection(why)
            case .vector(let f):
                health = simd_length(f) < 1e-6 ? .zeroForce : (mayNotRegister(g) ? .mayNotRegister : .ok)
            }
            return LoadGroupDiagnosis(label: g.name, health: health)
        }
    }

    /// The group's mean face normal and how far its faces agree (|Σ n̂| / count); nil when it
    /// has no face with a normal.
    private func groupNormalAgreement(_ g: SelectionGroup) -> (SIMD3<Float>, Float)? {
        guard let mesh = viewerMesh else { return nil }
        var acc = SIMD3<Float>.zero
        var count = 0
        for f in g.faces { if let nrm = mesh.faceNormal(f) { acc += nrm; count += 1 } }
        for r in g.regionIDs {
            guard let region = faceRegions.region(r) else { continue }
            for f in FaceRegionGeometry.members(of: region, in: mesh) {
                if let nrm = mesh.faceNormal(f) { acc += nrm; count += 1 }
            }
        }
        guard count > 0 else { return nil }
        let len = simd_length(acc)
        guard len > 1e-6 else { return (SIMD3<Float>(0, 0, 0), 0) }
        return (acc / len, len / Float(count))
    }

    private func groupNormalModel(_ g: SelectionGroup) -> SIMD3<Float>? {
        guard let mesh = viewerMesh else { return nil }
        var acc = SIMD3<Float>.zero
        var found = false
        for f in g.faces { if let nrm = mesh.faceNormal(f) { acc += nrm; found = true } }
        // ★ A REGION CONTRIBUTES ITS MEMBERS' NORMALS (task 2026-08-14-face-regions).
        // Without this a group holding ONLY a region would fall back to the +Z
        // default and a "normal to the face" load would point the wrong way —
        // silently, since nothing downstream can tell a defaulted normal from a
        // measured one.
        for r in g.regionIDs {
            guard let region = faceRegions.region(r) else { continue }
            for f in FaceRegionGeometry.members(of: region, in: mesh) {
                if let nrm = mesh.faceNormal(f) { acc += nrm; found = true }
            }
        }
        guard found else { return nil }
        let len = simd_length(acc)
        return len > 1e-6 ? acc / len : nil
    }

    /// A persistable snapshot of this project, or nil if there is no model to copy
    /// (an empty/legacy project can't be persisted). The model file is stored under
    /// a stable `model.<ext>` name so re-import dispatches by extension.
    public func snapshot(savedAt: Date) -> ProjectSnapshot? {
        guard let file = importedFile else { return nil }
        // The stored model's extension MUST match the working file's CONTENT (its
        // `path`), not the display `name`: a 3MF import is normalised to an STL
        // working copy (handoff 2026-07-26-3mf-optimize-path), so `path` is ".stl"
        // while `name` stays ".3mf". Naming the stored file model.3mf would make the
        // reopen re-import dispatch a 3MF reader over STL bytes and fail. The true
        // source name is preserved separately as `originalFileName`.
        let ext = (file.path as NSString).pathExtension.lowercased()
        let modelFileName = ext.isEmpty ? "model" : "model.\(ext)"
        return ProjectSnapshot(id: id, name: name, material: material, process: process,
                               modelFileName: modelFileName, originalFileName: file.name,
                               savedAt: savedAt, selection: selection, force: force,
                               // ★ stage 7 step 16: the Plastic row is gone, so a new project writes no Plastic. Only an
                               // old version that ran with it keeps its record (its label); and until step 18 replaces the
                               // true-loads report's Strengthen button, a run it starts is recorded as Strengthen.
                               minimizePlastic: minimizePlastic ? madeWithBeforeStage7?.minimizePlastic : false,
                               quality: quality,
                               optimized: hasResults, printParams: printParams,
                               designBox: designBox,
                               // ★★★ PERSIST WHAT HE CONFIGURED, NOT ONLY WHAT HE ARMED
                               // (maintainer, 2026-08-21). This was
                               // `lattice.enabled ? lattice : nil`, so a project with
                               // the lattice page fully set up — cell mode, density
                               // mode, per-face depths, roles, retention — but
                               // `enabled` still false wrote NO lattice block at all
                               // and lost every one of those on the next load.
                               //
                               // ★ MEASURED ON HIS OWN DEVICE. `M2 verticalStand THICK`
                               // had two declared regions on screen and NO `lattice` key
                               // in its project.json, while his two older projects had
                               // full blocks. Everything he set there was being answered
                               // from defaults, which is why changing a setting could
                               // look like it did nothing.
                               //
                               // ★ AND THE INVARIANT THAT LINE EXISTED FOR IS KEPT. The
                               // point of the nil was that a project which never touched
                               // the lattice writes a file byte-identical to a
                               // pre-lattice one. "Never touched" is `== the default`,
                               // which is what is asked here — not "not armed".
                               lattice: lattice == LatticeSettings() ? nil : lattice,
                               // Written ALWAYS, including when it is at the
                               // default — this is a setting the user can turn
                               // off, and "absent" already means ON, so an
                               // omitted-when-default rule would make the OFF
                               // state the only one that survives a reopen only
                               // by accident of which value it happened to be.
                               projectCADFaces: projectCADFaces,
                               faceRegions: faceRegions.isEmpty ? nil : faceRegions,
                               // ★ 11-10 (img08): only Manual is written, so a part that never picked it saves as before
                               latticePageManual: latticePageManual ? true : nil,
                               // ★ Upload new version (decision 12): the groups still waiting for faces
                               newModel: newModel.map { var n = $0; n.lostGroups = lostFaceGroups.map(\.id); return n },
                               // ★ notes27: the face he chose for the bed (nil: as placed, never written)
                               plateUp: buildOrientation.plateUp.flatMap { $0 == .zero ? nil : $0 },
                               // ★ stage 7 step 16: the Generative row is gone; only an old version that ran with it
                               // keeps its record
                               generative: madeWithBeforeStage7?.generative,
                               // ★ release 27: Calm surface, written only when Manual
                               calmSurface: calmSurface.manual ? calmSurface : nil,
                               // ★ release 29 (12-09 B): the notes seen on this version, written once one is (its own only)
                               notesSeen: notesSeen.flatMap { $0.version == id && !$0.keys.isEmpty ? $0 : nil },
                               // ★ stage 7 step 16: written only when a row differs from his defaults
                               carve: carve == CarveSettings() ? nil : carve,
                               // ★ stage 7 step 18: the setup its carve runs were made with (nil until one starts)
                               carveSetup: carveSetup,
                               sentShape: sentShape)   // ★ #362: nil (never written) unless a shape was sent
    }

    /// ★ Upload new version (his ask 2026-11-11, DATA-MODEL.md decision 12): the model this version brought, if it came by
    /// "Upload new version"; nil otherwise.
    public var newModel: NewModelNote?

    /// The groups that found no face on the new model and still have none: each blocks Optimize ("A group lost its faces ·
    /// Pick its faces") until he taps its faces.
    public var lostFaceGroups: [SelectionGroup] {
        guard let ids = newModel?.lostGroups, !ids.isEmpty else { return [] }
        return selection.groups.filter { ids.contains($0.id) && $0.isEmptySelection }
    }

    /// The URL of the imported model file to copy into the store on first save.
    public var modelSourceURL: URL? {
        guard let path = importedFile?.path else { return nil }
        return URL(fileURLWithPath: path)
    }

    /// The run's notifier is the on-device local-notification one where available;
    /// tests inject their own `run`.
    private static func makeRun() -> RunModel {
        #if canImport(UserNotifications)
        return RunModel(notifier: LocalRunNotifier())
        #else
        return RunModel()
        #endif
    }
}
