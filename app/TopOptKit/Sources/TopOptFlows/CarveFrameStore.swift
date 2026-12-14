// CarveFrameStore.swift — stage 7 step 20 ("frames on disk and on screen", stage-7-app-plan.md section B row 20).
//
// A version's runs live in its project folder, in the engine's own layout, so the same folder is the `--runs` folder
// the Mac worker and the iPad bridge are given (the B2 keys: a redo or a finish names its input by run, start, step
// and round, never by a path):
//
//   <project>/runs/<run>/run.json                 the run's record (the job), from its start
//   <project>/runs/<run>/drawn_parts.stl          his drawn parts, once per run (shown with every frame "as shown")
//   <project>/runs/<run>/start<seed>/frames.bin   every frame, written by the engine as it is made
//   <project>/runs/<run>/start<seed>/carve.json   the run's record (its steps, its frames' checked numbers)
//
// Nothing here goes into project.json, so every older project opens exactly as before. A new version starts with no
// runs folder (ProjectDuplication copies none), so its timeline starts clear (his 12-08 versioning rule).
//
// Steps 18 (running), 19 (the timeline bar) and 21 (pick, finish, export) code against this API.
import Foundation
import TopOptKit

/// One start of one run: the engine's `<runs>/<run>/start<seed>/`.
public struct CarveRunStart: Hashable, Codable, Sendable {
    /// The job's `carve.run`.
    public let run: String
    /// The start's seed (0 = the main blob).
    public let seed: Int

    public init(run: String, seed: Int) {
        self.run = run
        self.seed = seed
    }
}

public struct CarveFrameStore {
    public let projectID: UUID
    /// The version's runs folder: pass it as `--runs` to the worker, and to the iPad bridge.
    public let runsDir: URL
    private let fm = FileManager.default

    public init(projectID: UUID, store: ProjectStore = ProjectStore()) {
        self.projectID = projectID
        self.runsDir = store.carveRunsDir(id: projectID)
    }

    /// ★ Release 30, the TO Setup sample (TOSampleRun): a store of its own, `<root>/<id>/runs`, outside every project
    /// folder (never a project's runs, never on the project list). It has no project.json, so its writes go in while its
    /// own folder is wanted (`holds`).
    public init(sampleRoot root: URL, id: UUID) {
        self.projectID = id
        self.runsDir = ProjectStore(rootDir: root).carveRunsDir(id: id)
        self.ownRoot = true
    }

    /// The sample's own store (`init(sampleRoot:id:)`).
    public private(set) var ownRoot = false

    /// Whether a write may go in: the version's project is still there, or this is the sample's own store.
    private func holds(_ store: ProjectStore) -> Bool { ownRoot || store.holdsProject(id: projectID) }

    // MARK: naming

    /// A run id the engine accepts (`carve.run`): 1-64 characters of A-Z a-z 0-9 _ -.
    public static func isValidRunID(_ id: String) -> Bool {
        guard (1...64).contains(id.count) else { return false }
        return id.unicodeScalars.allSatisfy {
            ($0.value >= 65 && $0.value <= 90) || ($0.value >= 97 && $0.value <= 122) ||
                ($0.value >= 48 && $0.value <= 57) || $0 == "_" || $0 == "-"
        }
    }

    /// A new run id, unique in this version's runs folder: "run-" + 12 hex characters.
    public func newRunID() -> String {
        while true {
            let id = "run-" + UUID().uuidString.replacingOccurrences(of: "-", with: "").prefix(12).lowercased()
            if !fm.fileExists(atPath: runDir(id).path) { return id }
        }
    }

    public func runDir(_ run: String) -> URL {
        runsDir.appendingPathComponent(run, isDirectory: true)
    }
    public func startDir(_ s: CarveRunStart) -> URL {
        runDir(s.run).appendingPathComponent("start\(s.seed)", isDirectory: true)
    }
    public func framesURL(_ s: CarveRunStart) -> URL {
        startDir(s).appendingPathComponent("frames.bin")
    }
    public func carveJSONURL(_ s: CarveRunStart) -> URL {
        startDir(s).appendingPathComponent("carve.json")
    }
    /// The run's own record (the job, as the engine read it; step 9). A start's carve.json comes only at its end.
    public func runJSONURL(run: String) -> URL {
        runDir(run).appendingPathComponent("run.json")
    }
    /// His drawn parts for the run, shown with every frame "as shown".
    public func drawnPartsURL(run: String) -> URL {
        runDir(run).appendingPathComponent("drawn_parts.stl")
    }
    /// ★ Step 21: the job the app sent for the run, kept beside the engine's record. A pick's redo and finish are built
    /// from it, so their setup is the run's (run.json is the engine's record, not the job).
    public func jobURL(run: String) -> URL {
        runDir(run).appendingPathComponent("job.json")
    }
    /// ★ Step 21: a finished result (a carve_finish run): its file, beside its carve.json.
    public func finishedURL(_ s: CarveRunStart) -> URL {
        startDir(s).appendingPathComponent("finished.stl")
    }
    /// ★ Step 21: the finished design and its fields (TOSurface's step 14), for Send to Lattice.
    public func designURL(_ s: CarveRunStart) -> URL {
        startDir(s).appendingPathComponent("design.bin")
    }
    public func fieldsURL(_ s: CarveRunStart) -> URL {
        startDir(s).appendingPathComponent("fields.bin")
    }

    /// ★ Step 21: keep the run's job (the iPad writes into the version directly; the Mac's follower brings it in with
    /// the run's files). Refused when the version's project is gone.
    public func saveJob(run: String, data: Data) throws {
        guard Self.isValidRunID(run) else { throw TopOptError(message: "not a run name: \(run)") }
        guard holds(projectStore) else {
            throw TopOptError(message: "this version is gone; the run's job is not kept")
        }
        try fm.createDirectory(at: runDir(run), withIntermediateDirectories: true)
        try data.write(to: jobURL(run: run), options: .atomic)
    }

    /// ★ Step 21: the app's own record of a run, beside the engine's (never a core key): what the app must remember
    /// across iOS's stop and a return Home — whether the run is "Optimize, then Lattice", and whether its finished shape
    /// still waits to be sent to Lattice (the automatic flow carries on when the version is open again).
    public func appRecordURL(run: String) -> URL { runDir(run).appendingPathComponent("app.json") }

    /// Keeps the run's app record (none at all when both are off, the default).
    public func saveAppRecord(run: String, _ r: CarveRunAppRecord) throws {
        guard Self.isValidRunID(run) else { throw TopOptError(message: "not a run name: \(run)") }
        let url = appRecordURL(run: run)
        guard r != CarveRunAppRecord() else { try? fm.removeItem(at: url); return }
        guard holds(projectStore) else {
            throw TopOptError(message: "this version is gone; the run's record is not kept")
        }
        try fm.createDirectory(at: runDir(run), withIntermediateDirectories: true)
        try JSONSerialization.data(withJSONObject: ["then_lattice": r.thenLattice, "hand_off_pending": r.handOffPending,
                                                    "picked_step_only": r.pickedStepOnly])
            .write(to: url, options: .atomic)
    }

    /// The run's app record (both off when it has none).
    public func appRecord(run: String) -> CarveRunAppRecord {
        guard let data = try? Data(contentsOf: appRecordURL(run: run)),
              let r = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return CarveRunAppRecord() }
        return CarveRunAppRecord(thenLattice: (r["then_lattice"] as? Bool) ?? false,
                                 handOffPending: (r["hand_off_pending"] as? Bool) ?? false,
                                 pickedStepOnly: (r["picked_step_only"] as? Bool) ?? false)
    }

    /// The version's runs whose finished shape still waits to be sent to Lattice, the latest first (by its engine record's
    /// time, run.json).
    public func pendingHandOffRuns() -> [String] {
        runs().filter { appRecord(run: $0).handOffPending }.sorted { recordDate($0) > recordDate($1) }
    }

    /// A new Run: no older run's shape waits any more (it would send an old shape later).
    public func clearPendingHandOffs() {
        for run in pendingHandOffRuns() {
            var r = appRecord(run: run)
            r.handOffPending = false
            try? saveAppRecord(run: run, r)
        }
    }

    /// The time of a run's engine record (run.json); the distant past without one.
    public func recordDate(_ run: String) -> Date {
        (try? runJSONURL(run: run).resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate
            ?? .distantPast
    }

    /// ★ Step 21: the run's job, as sent; nil when the run has none (a run from before step 21).
    public func job(run: String) -> [String: Any]? {
        guard let data = try? Data(contentsOf: jobURL(run: run)) else { return nil }
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
    }

    /// ★ Step 21: a start's carve.json, read; nil when it has not come yet.
    public func record(_ s: CarveRunStart) -> [String: Any]? {
        guard let data = try? Data(contentsOf: carveJSONURL(s)) else { return nil }
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
    }

    // MARK: listing

    /// The runs this version holds, by name.
    public func runs() -> [String] {
        let names = (try? fm.contentsOfDirectory(atPath: runsDir.path)) ?? []
        return names.filter { Self.isValidRunID($0) && isDirectory(runDir($0)) }.sorted()
    }

    /// The starts of a run that hold frames, by seed.
    public func starts(run: String) -> [CarveRunStart] {
        let names = (try? fm.contentsOfDirectory(atPath: runDir(run).path)) ?? []
        return names.compactMap { name -> CarveRunStart? in
            guard name.hasPrefix("start"), let seed = Int(name.dropFirst(5)), seed >= 0 else { return nil }
            let s = CarveRunStart(run: run, seed: seed)
            return fm.fileExists(atPath: framesURL(s).path) ? s : nil
        }.sorted { $0.seed < $1.seed }
    }

    // MARK: saving

    /// Bring a run made elsewhere (the Mac worker's `<runs>/<run>/` folder) into this version, replacing any run of
    /// the same name. Written beside, then moved in, so a reader never sees half a run. Refused when the version's
    /// project is gone (a write must never recreate a deleted project's folder).
    public func save(run: String, from source: URL, store: ProjectStore = ProjectStore()) throws {
        guard Self.isValidRunID(run) else { throw TopOptError(message: "\"\(run)\" is not a run name") }
        guard holds(store) else { throw TopOptError(message: "the version is gone") }
        try fm.createDirectory(at: runsDir, withIntermediateDirectories: true)
        let staging = runsDir.appendingPathComponent(".incoming-\(run)", isDirectory: true)
        try? fm.removeItem(at: staging)
        try fm.copyItem(at: source, to: staging)
        let dest = runDir(run)
        if fm.fileExists(atPath: dest.path) {
            _ = try fm.replaceItemAt(dest, withItemAt: staging)
        } else {
            try fm.moveItem(at: staging, to: dest)
        }
    }

    /// Remove a run and its frames.
    public func remove(run: String) {
        guard Self.isValidRunID(run) else { return }
        try? fm.removeItem(at: runDir(run))
    }

    // MARK: reading (the engine: TopOptKit.carveFrames / carveFrameMesh)

    /// Every frame of a start written whole so far. A run still going: call again for the frames written since.
    public func frames(_ s: CarveRunStart) throws -> CarveFrameList {
        try TopOptKit.carveFrames(at: framesURL(s).path)
    }

    /// Frame `index` of a start, meshed by the engine: the frame as shown (`shown`, the default; show
    /// `drawnPartsURL(run:)` with it) or the design. The engine keeps the last few meshes.
    public func mesh(_ s: CarveRunStart, frame index: Int, shown: Bool = true) throws -> ImportedMesh {
        try TopOptKit.carveFrameMesh(at: framesURL(s).path, index: index, shown: shown)
    }

    private func isDirectory(_ url: URL) -> Bool {
        var dir: ObjCBool = false
        return fm.fileExists(atPath: url.path, isDirectory: &dir) && dir.boolValue
    }
}

/// ★ Step 21: what the app keeps about a run beside the engine's record (app.json).
public struct CarveRunAppRecord: Equatable, Sendable {
    /// "Optimize, then Lattice": the run's end finishes the lightest passing shape and sends it to Lattice.
    public var thenLattice = false
    /// The automatic flow has not sent its shape yet (set when the run ends; cleared on a send, when no shape passes, or
    /// on his Close).
    public var handOffPending = false
    /// ★ #362's round 4 (B6): "Final carve alongside" did not fit (the worker's note): this run is "Picked step only", as
    /// his pop-up says, and stays so after a relaunch.
    public var pickedStepOnly = false
    public init(thenLattice: Bool = false, handOffPending: Bool = false, pickedStepOnly: Bool = false) {
        self.thenLattice = thenLattice; self.handOffPending = handOffPending; self.pickedStepOnly = pickedStepOnly
    }
}
