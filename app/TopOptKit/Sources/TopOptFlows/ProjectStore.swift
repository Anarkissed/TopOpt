// ProjectStore.swift — cross-launch project persistence (M7.x-persist-b).
//
// persist-a kept the workspace state alive across NAVIGATION (in memory, owned by
// AppModel). persist-b writes it to disk so it survives app relaunch: one folder
// per project under Application Support, holding a Codable snapshot of the working
// state (gravity + selection groups + roles + directions + weights + material) and
// a COPY of the imported model file (the security-scoped picked URL isn't durably
// accessible, so re-opening re-imports from our own copy).
//
// The store is a pure filesystem layer with an injectable root, so it's unit-tested
// against a temp directory; AppModel orchestrates when to save / load.

import Foundation
import TopOptKit

/// The on-disk form of a project (everything needed to rebuild a `ProjectModel`
/// except the mesh, which is re-imported from the copied model file). Schema-
/// versioned so a future format change can migrate rather than silently drop data.
public struct ProjectSnapshot: Codable, Equatable, Sendable {
    /// Bump when the on-disk shape changes incompatibly; `ProjectStore` skips
    /// snapshots it can't read rather than crashing.
    public static let currentSchema = 1

    public var schemaVersion: Int
    public var id: UUID
    public var name: String
    public var material: String
    public var process: ProcessKind
    /// The model file's name WITHIN the project folder (e.g. "model.stl").
    public var modelFileName: String
    /// The original picked file name, for display.
    public var originalFileName: String
    /// Last-saved time, for recents ordering.
    public var savedAt: Date

    /// The persisted workspace state.
    public var selection: SelectionModel
    public var force: ForceModel
    /// The "minimize plastic" toggle. OPTIONAL so pre-existing schema-1 snapshots
    /// (written before this field) still decode — nil is treated as `true`.
    /// ★ Stage 7 step 16 (his fork 2 pick b): the Plastic row is gone. Still READ (false: a Strengthen run); ignored, the
    /// project opens as Topology Optimization; written back only on the version that ran with it (`MadeWithBeforeStage7`), so
    /// that version keeps its label. A new project, draft, version or copy never writes it.
    public var minimizePlastic: Bool?
    /// The optimize resolution/quality. OPTIONAL for the same back-compat reason
    /// (nil → Fast).
    public var quality: RunQuality?
    /// Whether the project has optimize results. OPTIONAL for back-compat (nil → false).
    public var optimized: Bool?
    /// The M7.params print parameters (user override of the M5.1 recommended slicer
    /// settings). OPTIONAL so snapshots written before this field still decode —
    /// nil is treated as `PrintParams.fdmDefault`.
    public var printParams: PrintParams?
    /// The M7.dom-app design-domain (design box + keep-outs). OPTIONAL so snapshots
    /// written before this field still decode — nil is treated as the default-off
    /// `DesignBoxModel()` (no box → no design-domain expansion on the run).
    public var designBox: DesignBoxModel?
    /// The lattice-mode settings (handoff 2026-07-29-lattice-mode-ui). OPTIONAL so
    /// snapshots written before this field still decode — nil (also written whenever
    /// lattice mode is OFF) is treated as the default-off `LatticeSettings()`, so a
    /// non-lattice project's project.json is byte-identical to a pre-lattice one.
    public var lattice: LatticeSettings?
    /// CAD-face projection on export (task 2026-08-06-arm-projection-and-void-check,
    /// S1c) — the OFF control for `output.project_cad_faces`, which core now
    /// defaults to TRUE.
    ///
    /// OPTIONAL, and nil means ON, for the same back-compat reason as the fields
    /// above: a snapshot written before this field must decode, and when it does
    /// the project must get the NEW default rather than silently opting out of a
    /// feature the maintainer armed. nil → true is therefore the correct reading,
    /// not merely the convenient one.
    public var projectCADFaces: Bool?

    /// ★ THE REGION LAYER (task 2026-08-14-face-regions §3c) — the unions and the
    /// split cells the user authored.
    ///
    /// What is stored is the DEFINITION, never the result: each region carries its
    /// filter, an explicit add/remove list, and its split half-spaces as
    /// model-space geometry. A re-import re-evaluates the filter and REPORTS the
    /// difference (`FaceRegionModel.drift`) rather than absorbing it, which is
    /// what makes a union survive a CAD edit that renumbers B-rep faces instead of
    /// silently pointing at whatever inherited the number.
    ///
    /// OPTIONAL, for the same back-compat reason as every field above: a snapshot
    /// written before this existed must decode, and nil is the empty model — no
    /// regions, so the project emits exactly the job it always did (bar R1).
    public var faceRegions: FaceRegionModel?
    /// ★ His iPad note 11-10 (img08): the Lattice page's [Auto │ Manual] keeps his pick on every visit until Reset all.
    /// A view choice (Manual only shows more rows; what they set holds in Auto too): true when he picked Manual, nil for
    /// Auto, so a project that never picked it writes the bytes it always did. Never a setting: `LibrarySettings.same`
    /// leaves it out, so it never opens a draft of a version that ran.
    public var latticePageManual: Bool?
    /// ★ Upload new version (his ask 2026-11-11, DATA-MODEL.md decision 12): the model this version brought and the groups
    /// it could not carry yet (`NewModelNote`). nil — never written — on every version that came another way.
    public var newModel: NewModelNote?
    /// ★ notes27 (his print orientation, SPEC 2a): the face he chose for the bed (`BuildOrientation.plateUp`, the part's own
    /// coordinates). nil — never written — when he never chose one (as placed), so older files decode and save as before. A
    /// setting: a new face on a version with a result makes the next version (his 11-23 rule).
    public var plateUp: SIMD3<Float>?
    /// Release 26: "Generative" on the strengthen side. ★ Stage 7 step 16: the row is gone. Still READ, so an old file decodes;
    /// ignored; written back only on the version that ran with it (`MadeWithBeforeStage7`), never anywhere new.
    public var generative: Bool?
    /// Release 27: Calm surface. Written only when Manual, so older files decode and save as before.
    public var calmSurface: CalmSurface?
    /// ★ Release 29 (the reviewer's 12-09 B): the notes he has seen on this version's results (each opens by itself once), so a
    /// note he closed stays closed after a restart. A view state, never a setting (`LibrarySettings.same` leaves it out). nil —
    /// never written — until a note is seen, so older files decode and save as before.
    public var notesSeen: VersionNotesSeen?
    /// ★ Stage 7 step 16: Process, Starts to try, Member size, Round tube members, Full strength check and Exact shape
    /// (`CarveSettings`). Written only when one differs from his defaults, so older files decode and save as before; every
    /// key inside decodes when missing.
    public var carve: CarveSettings?
    /// ★ Stage 7 step 18 (his 12-08 versioning): the setup fingerprint (`CarveSetupFingerprint`) this version's carve runs
    /// were made with — the version's runs share one setup. nil (never written) until a run starts, so older files decode
    /// and save as before; a new version, a draft and a copy never carry it (their timeline starts clear).
    public var carveSetup: String?
    /// ★ #362 (12-11): the shape Send to Lattice sent to this version's Lattice stage (a result of its own Topology run); the
    /// stage works on it. nil — never written — on every version that was never sent one, so older files decode and save as
    /// before. Not a setting (`VersionSettings.same` leaves it out): sending makes its own version by its own rule.
    public var sentShape: SendToLatticeShape?

    public init(schemaVersion: Int = ProjectSnapshot.currentSchema, id: UUID, name: String,
                material: String, process: ProcessKind, modelFileName: String,
                originalFileName: String, savedAt: Date,
                selection: SelectionModel, force: ForceModel,
                minimizePlastic: Bool? = nil, quality: RunQuality? = nil,
                optimized: Bool? = nil, printParams: PrintParams? = nil,
                designBox: DesignBoxModel? = nil, lattice: LatticeSettings? = nil,
                projectCADFaces: Bool? = nil, faceRegions: FaceRegionModel? = nil,
                latticePageManual: Bool? = nil, newModel: NewModelNote? = nil, plateUp: SIMD3<Float>? = nil,
                generative: Bool? = nil, calmSurface: CalmSurface? = nil, notesSeen: VersionNotesSeen? = nil,
                carve: CarveSettings? = nil, carveSetup: String? = nil,
                sentShape: SendToLatticeShape? = nil) {
        self.schemaVersion = schemaVersion
        self.id = id
        self.name = name
        self.material = material
        self.process = process
        self.modelFileName = modelFileName
        self.originalFileName = originalFileName
        self.savedAt = savedAt
        self.selection = selection
        self.force = force
        self.minimizePlastic = minimizePlastic
        self.quality = quality
        self.optimized = optimized
        self.printParams = printParams
        self.designBox = designBox
        self.lattice = lattice
        self.projectCADFaces = projectCADFaces
        self.faceRegions = faceRegions
        self.latticePageManual = latticePageManual
        self.newModel = newModel
        self.plateUp = plateUp
        self.generative = generative
        self.calmSurface = calmSurface
        self.notesSeen = notesSeen
        self.carve = carve
        self.carveSetup = carveSetup
        self.sentShape = sentShape
    }
}

/// ★ Release 29 (the reviewer's 12-09 B: "Remember 'seen' per version IN THE PROJECT"): the notes seen on one version's results —
/// each result's own note (`DroppedPiecesWords.seenKey`), kept in that version's project file. `version` is the folder they
/// were seen in: a copy of the file in another folder (a draft, the next version, a duplicate) has seen none of its own notes.
public struct VersionNotesSeen: Codable, Equatable, Sendable {
    public var version: UUID
    /// Sorted, so the same notes always write the same bytes.
    public var keys: [String]
    public init(version: UUID, keys: [String] = []) { self.version = version; self.keys = keys.sorted() }
    public func contains(_ key: String, in folder: UUID) -> Bool { version == folder && keys.contains(key) }
}

/// ★★ A PROJECT THE STORE CANNOT READ (maintainer, 2026-10-01, round 3 ruling c): "The project store
/// never drops a project silently. An unreadable project shows on Home as 'Can't open' with the
/// reason. Never modify or delete the file." It used to vanish: his 102117B9 was on disk, intact,
/// and the app showed nothing. Reading it never writes: the store only ever reads these folders.
public struct UnreadableProject: Identifiable, Equatable, Sendable, Error {
    public let id: UUID
    /// The name the file states, when it is JSON at all; nil otherwise.
    public let name: String?
    /// Why it cannot be opened, in one line (`ProjectReadFailure.reason`).
    public let reason: String
    /// When its folder last changed — the order Home lists them in.
    public let modifiedAt: Date?
}

/// A decoding error, as one line a person can read: what is missing or wrong, and where.
public enum ProjectReadFailure {
    static func path(_ p: [CodingKey]) -> String {
        p.map { $0.intValue.map { "[\($0)]" } ?? $0.stringValue }.joined(separator: " › ")
    }
    public static func reason(_ error: Error) -> String {
        switch error as? DecodingError {
        case let .keyNotFound(k, c)?:
            let at = path(c.codingPath)
            return at.isEmpty ? "“\(k.stringValue)” is missing" : "“\(k.stringValue)” is missing in \(at)"
        case let .typeMismatch(_, c)?:
            return "“\(path(c.codingPath))” has the wrong type"
        case let .valueNotFound(_, c)?:
            return "“\(path(c.codingPath))” is empty"
        case let .dataCorrupted(c)?:
            return c.codingPath.isEmpty ? "project.json is not valid JSON" : "“\(path(c.codingPath))”: \(c.debugDescription)"
        default:
            return error.localizedDescription
        }
    }
    static let missingFile = "project.json is missing"
    static let newerSchema = "it was saved by a newer version of TopOpt"
}

/// Reads/writes projects under a root directory (default: Application Support).
public struct ProjectStore {
    public let rootDir: URL
    private let fm = FileManager.default

    /// - Parameter rootDir: base directory. Defaults to
    ///   `<AppSupport>/TopOpt/Projects`; tests pass a temp directory.
    public init(rootDir: URL? = nil) {
        if let rootDir {
            self.rootDir = rootDir
        } else {
            let base = (try? FileManager.default.url(for: .applicationSupportDirectory,
                                                     in: .userDomainMask,
                                                     appropriateFor: nil, create: true))
                ?? FileManager.default.temporaryDirectory
            self.rootDir = base.appendingPathComponent("TopOpt/Projects", isDirectory: true)
        }
    }

    private func projectDir(_ id: UUID) -> URL {
        rootDir.appendingPathComponent(id.uuidString, isDirectory: true)
    }
    private func snapshotURL(_ id: UUID) -> URL {
        projectDir(id).appendingPathComponent("project.json")
    }

    /// ★ round 3 (review, 2026-10-01): whether the folder still holds its project. The background
    /// writes (results, re-lattice artifacts) write only into a project that still exists — a write
    /// queued before a delete must never recreate the folder without its project.json, which Home
    /// would then list as a "Can’t open" card nobody can remove.
    public func holdsProject(id: UUID) -> Bool {
        fm.fileExists(atPath: snapshotURL(id).path)
    }

    /// The path (as a String, for the bridge importer) of a project's copied model.
    public func modelPath(id: UUID, fileName: String) -> String {
        projectDir(id).appendingPathComponent(fileName).path
    }

    /// The persisted optimize results file (persist-c) within a project's folder.
    public func resultsURL(id: UUID) -> URL {
        projectDir(id).appendingPathComponent("results.plist")
    }

    /// Write serialized results (from `OutcomeCodec`) into the project folder.
    /// The folder already exists once the snapshot has been saved.
    public func saveResults(_ data: Data, id: UUID) throws {
        try fm.createDirectory(at: projectDir(id), withIntermediateDirectories: true)
        try data.write(to: resultsURL(id: id), options: .atomic)
    }

    /// Read the raw results blob, or nil if none was persisted / it's unreadable.
    public func loadResultsData(id: UUID) -> Data? {
        try? Data(contentsOf: resultsURL(id: id))
    }

    /// ★ notes25 (his iPad notes 11-23: Topology's results and the Lattice stage's "in the same version"): the version's
    /// result of the OTHER stage, beside results.plist (which stays the last run's, as the Library reads it) — written and
    /// removed with it (`RunModel.otherOutcome`).
    public func otherResultsURL(id: UUID) -> URL {
        projectDir(id).appendingPathComponent("results_other_stage.plist")
    }

    /// ★ notes28 (his "Check strength" on Results): the Organic inputs that made the version's print file, beside its results
    /// (`OrganicResultInputs`; they name the result they made).
    public func organicInputsDir(id: UUID) -> URL {
        projectDir(id).appendingPathComponent(OrganicResultInputs.folderName, isDirectory: true)
    }

    /// ★ Stage 7 step 20: the version's carve runs, in the engine's layout (`CarveFrameStore`; nothing in project.json).
    public func carveRunsDir(id: UUID) -> URL {
        projectDir(id).appendingPathComponent("runs", isDirectory: true)
    }

    /// Whether a results blob EXISTS for this project — asked without reading it
    /// (the blob carries every variant's mesh and fields, so a presence question
    /// must not cost a decode). `AppModel.persist` uses it so the snapshot's
    /// `optimized` flag can never be downgraded below what is actually on disk:
    /// the flag is the only thing that decides whether the blob is ever read back,
    /// and a false written over a live results file orphans it forever (task
    /// 2026-08-03-variant-entry-gating-and-retention, bar AJ1).
    public func hasPersistedResults(id: UUID) -> Bool {
        fm.fileExists(atPath: resultsURL(id: id).path)
    }

    // MARK: the re-lattice artifacts (task 2026-08-02-lattice-a-variant)

    /// The EXACT job document that produced the persisted results.
    public func runJobURL(id: UUID) -> URL {
        projectDir(id).appendingPathComponent("run_job.json")
    }
    /// That run's `design.bin` — each variant's own density field.
    public func runDesignURL(id: UUID) -> URL {
        projectDir(id).appendingPathComponent("run_design.bin")
    }

    /// Persist the two artifacts a re-lattice needs, BESIDE the results they
    /// describe. Kept as their own files rather than folded into the results
    /// blob: `design.bin` is a core-format container the CLI reads back verbatim,
    /// and re-encoding it through a DTO would be a second representation of the
    /// same bytes — one more place for the design that gets certified and the
    /// design that was stored to drift apart.
    public func saveRelatticeArtifacts(jobJSON: Data, designBin: Data,
                                       id: UUID) throws {
        // only beside a project that still exists (see `holdsProject`)
        guard holdsProject(id: id) else { return }
        try jobJSON.write(to: runJobURL(id: id), options: .atomic)
        // A DESIGN-LESS PAIR IS A REAL STATE (task
        // 2026-08-03-variant-postprocessing-fix): a run killed mid-ladder, or one
        // whose worker served no container, still kept the LOAD CASE, and smoothing
        // needs only that. The stale design of a DIFFERENT run must not survive
        // beside it, so an empty half REMOVES the file rather than writing zero
        // bytes — the reader would then have to distinguish "empty" from "old".
        if designBin.isEmpty {
            try? fm.removeItem(at: runDesignURL(id: id))
        } else {
            try designBin.write(to: runDesignURL(id: id), options: .atomic)
        }
    }

    /// Read them back. Returns nil unless the JOB survives — a design without the
    /// job that produced it cannot be certified under the right load case, and half
    /// an answer there would become a run certified under a re-authored load case,
    /// which is the whole failure this pair exists to prevent.
    ///
    /// A missing DESIGN is not half an answer, it is a different (and common) state:
    /// the load case is here, the density fields are not. The pair carries an empty
    /// `designBin` and the two entry gates diverge — smoothing enabled, latticing
    /// disabled with its own reason.
    public func loadRelatticeArtifacts(id: UUID) -> RelatticeArtifacts? {
        guard let job = try? Data(contentsOf: runJobURL(id: id)), !job.isEmpty
        else { return nil }
        let design = (try? Data(contentsOf: runDesignURL(id: id))) ?? Data()
        return RelatticeArtifacts(jobJSON: job, designBin: design)
    }

    /// Drop them — called when a project's results are replaced by a run that
    /// produced no design container, so a stale design can never be latticed
    /// against a newer run's results.
    public func clearRelatticeArtifacts(id: UUID) {
        try? fm.removeItem(at: runJobURL(id: id))
        try? fm.removeItem(at: runDesignURL(id: id))
    }

    // MARK: ★ his 12-11 — the shape Send to Lattice sent (the version's Lattice stage works on it)

    /// The sent shape's own result (one variant: its mesh and stress field), and the job and design.bin of the run that made it
    /// — copied beside the version the send made, which holds no Topology result of its own, so its Lattice stage can draw
    /// and lattice the shape after a reopen. The design bytes are the run's, unchanged.
    public func sentShapeURL(id: UUID) -> URL { projectDir(id).appendingPathComponent("sent_shape.bin") }
    public func sentShapeJobURL(id: UUID) -> URL { projectDir(id).appendingPathComponent("sent_shape_job.json") }
    public func sentShapeDesignURL(id: UUID) -> URL { projectDir(id).appendingPathComponent("sent_shape_design.bin") }

    public func saveSentShape(_ shape: OptimizeOutcome, jobJSON: Data, designBin: Data, id: UUID) throws {
        guard holdsProject(id: id) else { return }
        try OutcomeCodec.encode(OutcomeCodec.dto(from: shape)).write(to: sentShapeURL(id: id), options: .atomic)
        try jobJSON.write(to: sentShapeJobURL(id: id), options: .atomic)
        try designBin.write(to: sentShapeDesignURL(id: id), options: .atomic)
    }

    /// The next version keeps the sent shape its settings carry (`ProjectSnapshot.sentShape`).
    public func copySentShape(from: UUID, to: UUID) {
        guard holdsProject(id: to) else { return }
        for (a, b) in [(sentShapeURL(id: from), sentShapeURL(id: to)), (sentShapeJobURL(id: from), sentShapeJobURL(id: to)),
                       (sentShapeDesignURL(id: from), sentShapeDesignURL(id: to))] where fm.fileExists(atPath: a.path) {
            try? fm.removeItem(at: b)
            try? fm.copyItem(at: a, to: b)
        }
    }

    /// Read them back; nil unless all three are there.
    public func loadSentShape(id: UUID) -> (shape: OptimizeOutcome, jobJSON: Data, designBin: Data)? {
        guard let s = try? Data(contentsOf: sentShapeURL(id: id)), let o = try? OutcomeCodec.decode(s),
              let job = try? Data(contentsOf: sentShapeJobURL(id: id)), !job.isEmpty,
              let design = try? Data(contentsOf: sentShapeDesignURL(id: id)), !design.isEmpty else { return nil }
        return (o, job, design)
    }

    /// The sidecar files that travel WITH a model file (as `<path><suffix>`), and
    /// that the store must therefore carry alongside its model copy: the core
    /// face-overrides sidecar (`.faces` — the painted pseudo-faces the selection
    /// groups reference; without it a reopened re-import has no painted id space
    /// and RUN SIM/Optimize throw "face_id out of range") and the app clearance
    /// sidecar (`.clearances.json` — deletions + manual primitives).
    static let sidecarSuffixes = [".faces", ".clearances.json"]

    /// Save a snapshot. If `modelSource` is given and the copy isn't already in the
    /// project folder, copy it in (once — the imported model is immutable). Its
    /// SIDECARS are re-synced on EVERY save — unlike the model they are mutable
    /// (each paint stroke rewrites `.faces`), and the reopened re-import resolves
    /// selections against the store copy, so a stale/missing sidecar here silently
    /// invalidates the persisted groups' face ids. Throws on a filesystem error so
    /// the caller can surface it.
    public func save(_ snapshot: ProjectSnapshot, modelSource: URL? = nil) throws {
        let dir = projectDir(snapshot.id)
        try fm.createDirectory(at: dir, withIntermediateDirectories: true)
        if let modelSource {
            let dest = dir.appendingPathComponent(snapshot.modelFileName)
            if !fm.fileExists(atPath: dest.path) {
                try fm.copyItem(at: modelSource, to: dest)
            }
            try syncSidecars(from: modelSource, to: dest)
        }
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.sortedKeys]
        let data = try encoder.encode(snapshot)
        try data.write(to: snapshotURL(snapshot.id), options: .atomic)
    }

    /// Mirror each sidecar of `src` next to `dest`: copy it when the source has
    /// one, delete a leftover when it doesn't (a cleared paint overlay DELETES
    /// its sidecar, and the store copy must say the same thing). A reopened
    /// project's model source IS the store copy — nothing to sync then.
    private func syncSidecars(from src: URL, to dest: URL) throws {
        guard src.path != dest.path else { return }
        for suffix in Self.sidecarSuffixes {
            let s = src.path + suffix
            let d = dest.path + suffix
            if fm.fileExists(atPath: s) {
                if fm.fileExists(atPath: d) { try fm.removeItem(atPath: d) }
                try fm.copyItem(atPath: s, toPath: d)
            } else if fm.fileExists(atPath: d) {
                try fm.removeItem(atPath: d)
            }
        }
    }

    /// Load one snapshot (nil if absent, unreadable, or a newer schema).
    public func snapshot(id: UUID) -> ProjectSnapshot? {
        try? read(id: id).get()
    }

    /// ★ ROUND 3 RULING (c): one project folder → its snapshot, or WHY it cannot be opened. Reads
    /// only; never writes, moves or deletes. A newer schema is not force-decoded (as before) — it is
    /// reported.
    public func read(id: UUID) -> Result<ProjectSnapshot, UnreadableProject> {
        let url = snapshotURL(id)
        let modified = (try? fm.attributesOfItem(atPath: projectDir(id).path))?[.modificationDate] as? Date
        func unreadable(_ name: String?, _ why: String) -> Result<ProjectSnapshot, UnreadableProject> {
            .failure(UnreadableProject(id: id, name: name, reason: why, modifiedAt: modified))
        }
        guard fm.fileExists(atPath: url.path) else { return unreadable(nil, ProjectReadFailure.missingFile) }
        let data: Data
        do { data = try Data(contentsOf: url) } catch { return unreadable(nil, error.localizedDescription) }
        let name = (try? JSONSerialization.jsonObject(with: data) as? [String: Any])?["name"] as? String
        struct Peek: Decodable { let schemaVersion: Int? }
        if let v = (try? JSONDecoder().decode(Peek.self, from: data))?.schemaVersion,
           v > ProjectSnapshot.currentSchema {
            return unreadable(name, ProjectReadFailure.newerSchema)
        }
        do {
            return .success(try JSONDecoder().decode(ProjectSnapshot.self, from: data))
        } catch {
            return unreadable(name, ProjectReadFailure.reason(error))
        }
    }

    /// ★ ROUND 3 RULING (c): every project folder (a UUID-named folder), readable or not — never a
    /// silent drop. Readable ones most-recently-saved first; unreadable ones by folder date.
    public func loadAll() -> (readable: [ProjectSnapshot], unreadable: [UnreadableProject]) {
        guard let entries = try? fm.contentsOfDirectory(at: rootDir,
                                                        includingPropertiesForKeys: nil) else { return ([], []) }
        var readable: [ProjectSnapshot] = []
        var unreadable: [UnreadableProject] = []
        for id in entries.compactMap({ UUID(uuidString: $0.lastPathComponent) }) {
            switch read(id: id) {
            case let .success(s): readable.append(s)
            case let .failure(u): unreadable.append(u)
            }
        }
        return (readable.sorted { $0.savedAt > $1.savedAt },
                unreadable.sorted { ($0.modifiedAt ?? .distantPast) > ($1.modifiedAt ?? .distantPast) })
    }

    /// All readable snapshots, most-recently-saved first.
    public func loadAllSnapshots() -> [ProjectSnapshot] {
        loadAll().readable
    }

    /// Remove a project's folder entirely.
    public func delete(id: UUID) {
        try? fm.removeItem(at: projectDir(id))
    }
}
