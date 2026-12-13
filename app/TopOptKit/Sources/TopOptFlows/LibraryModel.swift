// LibraryModel.swift — what the Library screens read and change (approved Library mockup 2026-10-25,
// batch 2). The index is LibraryIndex (batch 1); this is its one owner on screen.
//
// ★ THE LIBRARY ASKS BEFORE GROUPING. With projects on disk and no library.json, the Library stays
// today's flat Home until he taps Group on the first-launch sheet (screen 9); Not now keeps it so. An
// index that cannot be read (corrupt, or a newer TopOpt's) also shows today's Home and is never
// written. So today's Home — and #362's hooks H46 / H51 on it — keep working exactly where they did.
//
// - Marks are per result: stars in half steps (the same star again clears it), Print this, Rejected
//   (his decision 1: no Favourite). A rejected result is not for print, and the other way round.
// - A card's numbers and pictures come from each version's OWN results file, read once in the
//   background: the numbers are kept in the index (`summary`), the pictures in LibraryCache/.
// - The suggested result is the Results screen's rule: the last result that passes.
// - A new part joins the project chosen on the import sheet (`importTargetProject`), used once.
// - Storage: all of a version's results are kept while one is rated ★4+ or marked Print this, and for
//   the newest 2 versions with results. Trim (always his tap) keeps only the result he picked; his
//   marks on it follow it, and the run's design file goes (its results no longer match it) while the
//   run's job stays, so Smooth still works.

import Foundation
import CoreGraphics
import ImageIO
import TopOptKit

public enum LibraryMode: Equatable, Sendable {
    /// Today's flat Home (no index yet, or he chose Not now). The first-launch sheet offers grouping.
    case flat
    /// Project → Part → Version.
    case library
    /// library.json is there but can't be read: today's Home, a note why, and the file left alone.
    case unreadable(String)
}

/// One result of a version, read from its results file.
public struct LibraryResult: Identifiable {
    public let index: Int
    public let mesh: ViewerMesh
    public let massGrams: Double
    public let margin: Double
    /// The printed fraction of the part as drawn (1.03 = 103 %), the Results screen's basis.
    public let fraction: Double
    public let accepted: Bool
    /// ★ His Q1: its word as Results says it ("Just safe", "+10 %"); nil when its run's results don't say.
    public var word: String? = nil
    /// ★ notes27 (his print orientation, SPEC 2a): the way up it prints (its file's print frame, else its version's face or
    /// gravity), so a compared result stands on the bed as it prints; nil: drawn in the file's own frame.
    public var printUp: SIMD3<Float>? = nil
    /// ★ notes30 (362's review): the words in its margin's place (a load on bare vines); nil: its margin shows.
    public var marginWords: String? = nil
    public var id: Int { index }
}

/// ★ A result's flag that a tap takes off (his iPad notes 11-05, ledger L2; In consideration from L3).
public enum LibraryFlag: Sendable {
    case printThis, rejected, considering

    /// The flag's word on its chip.
    public var title: String {
        switch self {
        case .printThis: return "Print"
        case .rejected: return "Rejected"
        case .considering: return "In consideration"
        }
    }
    /// The toast after a tap: "Rejected removed" (· Undo).
    public var removedText: String { "\(title) removed" }

    func isOn(_ m: ResultMark) -> Bool {
        switch self {
        case .printThis: return m.printThis
        case .rejected: return m.rejected
        case .considering: return m.inConsideration
        }
    }
    func clear(_ m: inout ResultMark) {
        switch self {
        case .printThis: m.printThis = false
        case .rejected: m.rejected = false
        case .considering: m.inConsideration = false
        }
    }
}

/// The last flag a tap took off, for the toast's Undo.
public struct LibraryFlagUndo: Equatable {
    public let folder: UUID
    public let before: ResultMark
    public let text: String
    let id = UUID()
}

@MainActor
public final class LibraryModel: ObservableObject {
    public let store: ProjectStore
    @Published public private(set) var index = LibraryIndex()
    @Published public private(set) var mode: LibraryMode = .flat
    /// Every readable project folder, by id.
    @Published public private(set) var snapshots: [UUID: ProjectSnapshot] = [:]
    /// One picture per result, rendered from its mesh.
    @Published public private(set) var thumbnails: [CompareItem: CGImage] = [:]
    /// The project the next new part joins (the import sheet's Project row). Used once.
    @Published public var importTargetProject: UUID?
    /// ★ B1 (note 8, approved design 2026-11-02): where the Library is, kept HERE so it outlives the workspace. It was the
    /// Library view's own @State, rebuilt on every return, so Back from a part always landed on the Library's home.
    @Published var route: LibraryRoute = .home
    /// ★ B5 (note 11): Export chosen versions is writing its files.
    @Published public private(set) var exporting = false
    /// ★ B5 (note 11): the files it wrote, for the share sheet; emptied when that sheet closes.
    @Published public var exportedFiles: [URL] = []
    /// ★ His iPad notes 11-05 (L2): the flag a tap just took off; the toast offers Undo until it goes.
    @Published public var flagUndo: LibraryFlagUndo?
    private var drawingOriginals = false   // ★ B1 (note 10)
    /// The proposal shown on the first-launch sheet, so Group saves exactly what he saw.
    private var lastProposal: LibraryIndex?
    /// The last few versions' decoded results (each can be tens of MB).
    private var resultsCache: [UUID: [LibraryResult]] = [:]
    private var resultsOrder: [UUID] = []
    private var loadingSummaries = false
    /// The version each new folder was made FROM (a draft, "New draft from vN"), until it is filed — so it
    /// is numbered from that version (his decision 11: v4 → v4.1).
    private var pendingParents: [UUID: UUID] = [:]
    /// ★ His iPad notes 11-22 (decision 2): the versions running now (AppModel's `runningIDs`). A running version's results
    /// never clear a Compare pick until its run is done.
    var runningFolders: Set<UUID> = [] {
        didSet { if oldValue != runningFolders, mode == .library { settleComparePicks() } }
    }

    private static let queue = DispatchQueue(label: "topopt.library.results", qos: .utility)

    public init(store: ProjectStore) { self.store = store }

    public var cacheDir: URL { store.rootDir.appendingPathComponent("LibraryCache", isDirectory: true) }

    // MARK: - reading the disk

    /// Re-read the folders and the index; file what is new; keep the index honest.
    public func refresh() {
        snapshots = Dictionary(store.loadAll().readable.map { ($0.id, $0) }, uniquingKeysWith: { a, _ in a })
        switch store.libraryState() {
        case .missing:
            index = LibraryIndex()
            // a root that is not there yet is an empty Library; one that is there but can't be listed is not
            let rootMissing = !FileManager.default.fileExists(atPath: store.rootDir.path)
            if snapshots.isEmpty, rootMissing || store.folderIDsOnDisk() != nil {
                // nothing to review: a new install goes straight to the Library
                try? store.saveLibrary(index)
                mode = .library
            } else {
                mode = .flat
            }
        case let .readable(existing):
            let before = Set(existing.parts.map(\.id))
            var r = LibraryGrouping.reconcile(existing, store: store, parents: pendingParents)
            pendingParents = pendingParents.filter { r.part(containing: $0.key) == nil }
            // ★ B1 (note 9, approved design 2026-11-02): the chosen project is KEPT until the new part exists and is filed
            // in it. It was cleared on the first refresh, which can run before the part's folder is written (the Library
            // redrawing behind the import sheet), so the part landed in Unfiled.
            if let t = importTargetProject, let p = r.projects.firstIndex(where: { $0.id == t }) {
                let filed = Set(r.projects.flatMap(\.partIDs))
                var filedOne = false
                for part in r.parts where !before.contains(part.id) && !filed.contains(part.id) {
                    r.projects[p].partIDs.append(part.id)
                    filedOne = true
                }
                if filedOne { importTargetProject = nil }
            } else {
                importTargetProject = nil   // no such project any more
            }
            if r != existing { try? store.saveLibrary(r) }
            index = r
            mode = .library
            settleComparePicks()   // ★ his iPad notes 11-22: a new version's results clear a Compare pick
            loadThumbnailsFromCache()
        case let .unreadable(why):
            mode = .unreadable(why)
        }
    }

    /// What Group would make, for the first-launch sheet.
    public func proposal() -> LibraryIndex {
        let p = LibraryGrouping.group(store.loadAll().readable, hash: { [store] in store.modelHash(of: $0) })
        lastProposal = p
        return p
    }

    /// Group: write the index (the proposal he saw), with the parts he ticked in a new project.
    public func group(projectName: String?, partIDs: [UUID]?) throws {
        var idx: LibraryIndex
        switch store.libraryState() {
        case let .unreadable(why): throw LibraryGroupingError.unreadableIndex(why)
        case let .readable(existing): idx = LibraryGrouping.reconcile(existing, store: store)
        case .missing: idx = LibraryGrouping.reconcile(lastProposal ?? proposal(), store: store)
        }
        if let name = projectName?.trimmingCharacters(in: .whitespacesAndNewlines), !name.isEmpty {
            let known = Set(idx.parts.map(\.id))
            let ids = (partIDs ?? idx.parts.map(\.id)).filter { known.contains($0) }
            idx.projects.append(LibraryProject(name: name, partIDs: ids))
        }
        try store.saveLibrary(idx)
        lastProposal = nil
        index = idx
        mode = .library
        loadThumbnailsFromCache()
    }

    /// A new folder was made from `version` (a draft, or "New draft from vN"): number it from that one.
    public func noteParent(_ version: UUID, of folder: UUID) { pendingParents[folder] = version }

    /// ★ Upload new version (his ask 2026-11-11, decision 12): `part` holds this model from now on, so its folder files
    /// there as the next version.
    public func addModel(hash: String, to part: UUID) {
        guard let p = index.parts.firstIndex(where: { $0.id == part }) else { return }
        index.parts[p].addModel(hash: hash)
        try? store.saveLibrary(index)
    }

    /// Not now: the sheet closes; today's Home stays, and Library ⋯ offers grouping again.
    public func notNow() { lastProposal = nil }

    /// Ungroup: back to today's Home. Only the Library's own files go (library.json, its pictures).
    public func ungroup() {
        store.ungroupLibrary()
        try? FileManager.default.removeItem(at: cacheDir)
        index = LibraryIndex()
        thumbnails = [:]
        resultsCache = [:]; resultsOrder = []
        mode = .flat
    }

    // MARK: - looking things up

    public func version(_ folder: UUID) -> LibraryVersion? {
        for p in index.parts { if let v = p.version(folderID: folder) { return v } }
        return nil
    }

    public func part(_ id: UUID) -> LibraryPart? { index.parts.first { $0.id == id } }
    public func project(_ id: UUID) -> LibraryProject? { index.projects.first { $0.id == id } }
    public func parts(in project: LibraryProject) -> [LibraryPart] { project.partIDs.compactMap(part) }
    public func projectOf(part: UUID) -> LibraryProject? { index.projects.first { $0.partIDs.contains(part) } }

    /// No results yet (read from the folder, never stored twice).
    public func isDraft(_ v: LibraryVersion) -> Bool {
        snapshots[v.folderID].map(LibraryGrouping.isDraft) ?? true
    }

    /// The Results screen's suggestion: the last result that passes.
    public func suggestedResult(_ v: LibraryVersion) -> Int? { v.summary?.lastIndex { $0.accepted } }

    /// The result a card shows: the part's chosen one if it is this version's, else the one it showed before, else one marked
    /// Print this, else the suggested one.
    public func shownResult(_ v: LibraryVersion) -> Int {
        if let c = chosenResult(folder: v.folderID) { return c }
        if let p = v.pickedResult { return p }
        if let printed = v.marks.first(where: \.printThis)?.result { return printed }
        return suggestedResult(v) ?? 0
    }

    /// The card's title: his name, else the naming rule ("Carriage Arms · v6 · Keep Clear on 2 faces · res 128").
    public func title(of v: LibraryVersion, in part: LibraryPart) -> String {
        if let name = v.name { return "\(part.name) · v\(v.number) · \(name)" }
        let res = (snapshots[v.folderID]?.quality ?? .fast).resolution
        return VersionChanges.autoName(part: part.name, number: v.number, changes: changes(of: v, in: part), resolution: res)
    }

    // MARK: ★ notes28 — what changed, worked out now; his own description

    /// ★ notes28 (his iPad notes on release 18, img 83: "very little difference between them... a guessing game"; "Is there
    /// any way to go back and update all the descriptions"): what changed from the version it came from, worked out NOW
    /// from both folders' saved settings — so every version and draft on disk says it the moment the update installs, and a
    /// draft says what he changed since it was made. Nothing is rewritten. The list stored when it was filed stands in only
    /// when either folder can't be read (or it came from nothing).
    public func changes(of v: LibraryVersion, in part: LibraryPart) -> [VersionChange] {
        guard let s = snapshots[v.folderID], let p = v.parentNumber.flatMap(part.version(number:)),
              let from = snapshots[p.folderID] else { return v.changes }
        return VersionChanges.between(from, s)
    }

    /// The card's line of differences: the biggest three, then "+n more" ("Cell size Auto → 6 mm · Finish None → Skin ·
    /// +2 more"); "same settings" only when nothing differs; a first version is its first run. A main-line draft says
    /// where it came from first ("from v7 · …").
    public func differencesLine(of v: LibraryVersion, in part: LibraryPart) -> String {
        let c = changes(of: v, in: part)
        var bits: [String]
        if c.isEmpty {
            bits = v.parentNumber == nil ? ["first run", "res \((snapshots[v.folderID]?.quality ?? .fast).resolution)"]
                : ["same settings"]
        } else {
            bits = c.prefix(Self.differencesShown).map(\.text)
            if c.count > Self.differencesShown { bits.append("+\(c.count - Self.differencesShown) more") }
        }
        if isDraft(v), v.number.isMainLine, let p = v.parentNumber { bits.insert("from v\(p)", at: 0) }
        return bits.joined(separator: " · ")
    }
    /// His "the biggest 2-3 differences".
    public static let differencesShown = 3

    /// His own words for a version (nil: none typed).
    public func description(of folder: UUID) -> String? {
        version(folder)?.versionDescription.flatMap { $0.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? nil : $0 }
    }

    /// Keep his words for a version; empty clears them. Only library.json is written.
    public func setDescription(_ text: String?, folder: UUID) {
        let t = text?.trimmingCharacters(in: .whitespacesAndNewlines)
        edit(folder) { $0.versionDescription = (t?.isEmpty ?? true) ? nil : t }
    }

    /// What the description editor starts with: his words, else the differences (his "prefilled with the automatic
    /// differences"), without "same settings" / "first run".
    public func descriptionDraft(of folder: UUID) -> String {
        if let d = description(of: folder) { return d }
        guard let part = index.part(containing: folder), let v = part.version(folderID: folder) else { return "" }
        return changes(of: v, in: part).map(\.text).joined(separator: ", ")
    }

    /// The short title a card in its own part shows: "v6 · Keep Clear on 2 faces · res 128".
    public func shortTitle(of v: LibraryVersion, in part: LibraryPart) -> String {
        let full = title(of: v, in: part)
        let prefix = "\(part.name) · "
        return full.hasPrefix(prefix) ? String(full.dropFirst(prefix.count)) : full
    }

    // MARK: - his marks

    private func edit(_ folder: UUID, _ change: (inout LibraryVersion) -> Void) {
        for p in index.parts.indices {
            guard let i = index.parts[p].versions.firstIndex(where: { $0.folderID == folder }) else { continue }
            change(&index.parts[p].versions[i])
            try? store.saveLibrary(index)
            return
        }
    }

    /// Set a result's stars; the same value again clears them.
    public func setStars(_ value: Double, folder: UUID, result: Int) {
        edit(folder) { v in
            var m = v.mark(for: result)
            m.setStars(m.stars == ResultMark.clampStars(value) ? 0 : value)
            v.setMark(m)
        }
    }

    public func togglePrint(folder: UUID, result: Int) {
        edit(folder) { v in
            var m = v.mark(for: result)
            m.printThis.toggle()
            if m.printThis { m.rejected = false }
            v.setMark(m)
        }
    }

    public func toggleReject(folder: UUID, result: Int) {
        edit(folder) { v in
            var m = v.mark(for: result)
            m.rejected.toggle()
            if m.rejected { m.printThis = false }
            v.setMark(m)
        }
    }

    // MARK: ★ a flag comes off with a tap, and Undo puts it back (his iPad notes 11-05, ledger L2, his answer)

    /// Take a flag off a result; the toast's Undo (`undoFlagRemoval`) puts the mark back as it was.
    public func removeFlag(_ flag: LibraryFlag, folder: UUID, result: Int) {
        guard let before = version(folder)?.mark(for: result), flag.isOn(before) else { return }
        edit(folder) { v in
            var m = v.mark(for: result)
            flag.clear(&m)
            v.setMark(m)
        }
        flagUndo = LibraryFlagUndo(folder: folder, before: before, text: flag.removedText)
    }

    /// Quick look's buttons: on → off (with Undo, as a tap on the flag); off → on.
    public func tapFlag(_ flag: LibraryFlag, folder: UUID, result: Int) {
        guard let m = version(folder)?.mark(for: result) else { return }
        if flag.isOn(m) { removeFlag(flag, folder: folder, result: result); return }
        switch flag {
        case .printThis: togglePrint(folder: folder, result: result)
        case .rejected: toggleReject(folder: folder, result: result)
        case .considering: break   // only a Compare that ends on its second Tie sets it
        }
    }

    public func undoFlagRemoval() {
        guard let u = flagUndo else { return }
        edit(u.folder) { $0.setMark(u.before) }
        flagUndo = nil
    }

    // MARK: ★ Compare's marks, made as he goes (his iPad notes 11-05, ledger L3, his "Yes, as written")

    /// Better under the other side: this one is Rejected (Print this and In consideration come off, as Reject does).
    public func rejectInCompare(_ item: CompareItem) {
        edit(item.folder) { v in
            var m = v.mark(for: item.result)
            m.rejected = true; m.printThis = false; m.inConsideration = false
            v.setMark(m)
        }
    }

    /// Compare ended. The last one left becomes the part's chosen (as Pick this); a second Tie leaves the undecided ones In
    /// consideration. Returns the toast: "v1a chosen · 4 rejected", or "3 in consideration · 2 rejected".
    public func finishCompare(_ end: CompareSession.End, rejected: Int) -> String {
        // ★ his iPad notes 11-22 (decision 2): every result the part has now has been through a Compare
        switch end {
        case let .chosen(item): markCompared(partContaining: item.folder)
        case let .undecided(items): if let f = items.first?.folder { markCompared(partContaining: f) }
        }
        switch end {
        case let .chosen(item):
            pick(folder: item.folder, result: item.result, inCompare: true)
            let name = version(item.folder).map { "v\($0.number)" } ?? ""
            return "\(name)\(ResultMark.letter(item.result)) chosen · \(rejected) rejected"
        case let .undecided(items):
            for i in items {
                edit(i.folder) { v in var m = v.mark(for: i.result); m.inConsideration = true; v.setMark(m) }
            }
            return "\(items.count) in consideration · \(rejected) rejected"
        }
    }

    // MARK: ★ the part's chosen result (his answer 11-03; the reviewer's 11-04 18:56Z bullets)
    //
    // ONE chosen result per PART (version + result), set by Results' Pick this or a result tile's Pick this; the latest pick
    // replaces the last. It drives the card's ring, its "v7b" tag, "PA12 · picked v7b", the picture and the strip's accent
    // (note 11). Print this stays its own mark. Old per-version picks are not migrated: no part has one until he picks.

    /// Pick this: `result` of version `folder` becomes its part's chosen result. ★ 11-22: `inCompare` when Compare's last one
    /// left made it (only such a pick is cleared by a new version's results); a pick by hand ends any "Compare new".
    public func pick(folder: UUID, result: Int, inCompare: Bool = false) {
        guard let p = index.parts.firstIndex(where: { $0.version(folderID: folder) != nil }) else { return }
        index.parts[p].chosen = LibraryChosen(folder: folder, result: result)
        index.parts[p].chosenInCompare = inCompare ? true : nil
        index.parts[p].formerPick = nil
        try? store.saveLibrary(index)
    }

    /// ★ His iPad notes 11-22 (decision 3): "Picked ×" — the part has no chosen result any more.
    public func unpick(part: UUID) {
        guard let p = index.parts.firstIndex(where: { $0.id == part }), index.parts[p].chosen != nil
                || index.parts[p].formerPick != nil else { return }
        index.parts[p].chosen = nil
        index.parts[p].chosenInCompare = nil
        index.parts[p].formerPick = nil
        try? store.saveLibrary(index)
    }

    /// ★ 11-22: the Compare pick a new version's results cleared, while its version is listed and nothing is chosen since.
    public func formerPick(of part: LibraryPart) -> LibraryChosen? {
        guard part.chosen == nil, let f = part.formerPick, part.version(folderID: f.folder) != nil else { return nil }
        return f
    }

    /// ★ 11-22: the results Compare new offers against the former pick (never through a Compare; none of a running version).
    public func newResults(of part: LibraryPart) -> [CompareItem] {
        CompareSession.newResults(part, running: runningFolders)
    }

    // MARK: ★ his iPad notes 11-22 (decision 2): "If a version was picked through the comparison and a new version is
    // created/uploaded/modified, then it can no longer be 'picked' and needs to be compared to the versions that were not
    // compared to yet."

    /// Every result the part has now has been through a Compare; Compare new is answered.
    private func markCompared(partContaining folder: UUID) {
        guard let p = index.parts.firstIndex(where: { $0.version(folderID: folder) != nil }) else { return }
        for i in index.parts[p].versions.indices {
            let n = index.parts[p].versions[i].summary?.count ?? 0
            if n > 0 { index.parts[p].versions[i].compared = Array(0..<n) }
        }
        index.parts[p].formerPick = nil
        try? store.saveLibrary(index)
    }

    /// A Compare pick is cleared once the part has a result never compared (a new version's, once its results are known and
    /// its run is done): its line offers "Compare new" instead. A pick by hand is never cleared here (his words: "picked
    /// through the comparison"). With nothing new left (its version deleted), the former pick is the chosen one again.
    func settleComparePicks() {
        var changed = false
        for p in index.parts.indices {
            let part = index.parts[p]
            if part.chosenInCompare == true, let c = part.chosen, part.version(folderID: c.folder) != nil,
               !newResults(of: part).isEmpty {
                index.parts[p].formerPick = c
                index.parts[p].chosen = nil
                index.parts[p].chosenInCompare = nil
                changed = true
            } else if part.chosen == nil, let f = part.formerPick, newResults(of: part).isEmpty
                        || part.version(folderID: f.folder) == nil {
                if part.version(folderID: f.folder) != nil {
                    index.parts[p].chosen = f
                    index.parts[p].chosenInCompare = true
                }
                index.parts[p].formerPick = nil
                changed = true
            }
        }
        if changed { try? store.saveLibrary(index) }
    }

    /// The part's chosen result, while its version is listed (nil = none chosen).
    public func chosen(of part: LibraryPart) -> LibraryChosen? {
        guard let c = part.chosen, part.version(folderID: c.folder) != nil else { return nil }
        return c
    }

    /// "v7b", the chosen result's tag on the part's card.
    public func chosenTag(_ part: LibraryPart) -> String? {
        guard let c = chosen(of: part), let v = part.version(folderID: c.folder) else { return nil }
        return "v\(v.number)\(ResultMark.letter(c.result))"
    }

    /// The result of version `folder` that is its part's chosen one (Results' "Picked ✓"), else nil.
    public func chosenResult(folder: UUID) -> Int? {
        guard let part = index.part(containing: folder), let c = chosen(of: part), c.folder == folder else { return nil }
        return c.result
    }

    // MARK: - projects, parts, names

    @discardableResult
    public func newProject(name: String) -> UUID {
        let p = LibraryProject(name: name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? "New project" : name)
        index.projects.append(p)
        try? store.saveLibrary(index)
        return p.id
    }

    /// A part is in one project, or Unfiled (nil).
    public func move(part: UUID, to project: UUID?) {
        for i in index.projects.indices { index.projects[i].partIDs.removeAll { $0 == part } }
        if let project, let i = index.projects.firstIndex(where: { $0.id == project }) {
            index.projects[i].partIDs.append(part)
        }
        try? store.saveLibrary(index)
    }

    public func rename(part: UUID, to name: String) {
        let n = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !n.isEmpty, let i = index.parts.firstIndex(where: { $0.id == part }) else { return }
        index.parts[i].name = n
        try? store.saveLibrary(index)
    }

    public func rename(project: UUID, to name: String) {
        let n = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !n.isEmpty, let i = index.projects.firstIndex(where: { $0.id == project }) else { return }
        index.projects[i].name = n
        try? store.saveLibrary(index)
    }

    /// His own name for a version; blank means the automatic one again.
    public func rename(version folder: UUID, to name: String) {
        let n = name.trimmingCharacters(in: .whitespacesAndNewlines)
        edit(folder) { $0.name = n.isEmpty ? nil : n }
    }

    /// Remove a project folder from the Library (its parts become Unfiled; no part is deleted).
    public func removeProject(_ id: UUID) {
        index.projects.removeAll { $0.id == id }
        try? store.saveLibrary(index)
    }

    // MARK: - results, numbers, pictures

    /// Read each optimized version's results once in the background: its numbers go into the index,
    /// its pictures into LibraryCache/. One version at a time, oldest first. ★ B5: a version whose pictures
    /// are not yet drawn clear is read again, for its pictures only.
    public func loadSummaries(_ done: @escaping () -> Void = {}) {
        guard !loadingSummaries else { done(); return }
        let todo = index.parts.flatMap(\.versions)
            .filter { v in
                snapshots[v.folderID]?.optimized == true
                    && (v.summary == nil && v.trimmed != true
                        || LibraryTileWords.isStale(v)   // ★ #362: worked out under an older tile rule
                        || (v.summary ?? []).indices.contains { !hasClearPicture(CompareItem(folder: v.folderID, result: $0)) })
            }
            .map(\.folderID)
        guard !todo.isEmpty else { done(); return }
        loadingSummaries = true
        func step(_ rest: ArraySlice<UUID>) {
            guard let folder = rest.first else { loadingSummaries = false; done(); return }
            decode(folder) { [weak self] results in
                guard let self else { return }
                if let results {
                    let fresh = self.version(folder)?.summary == nil
                    if fresh || self.version(folder).map(LibraryTileWords.isStale) == true {
                        self.edit(folder) { v in
                            v.summary = results.map {
                                ResultSummary(massGrams: $0.massGrams, worstCaseMargin: $0.margin,
                                              accepted: $0.accepted, achievedVolumeFraction: $0.fraction, word: $0.word,
                                              marginWords: $0.marginWords)   // ★ notes30
                            }
                            v.summaryRule = LibraryTileWords.rule   // ★ #362: worked out under today's rule
                        }
                        if fresh { self.settleComparePicks() }   // ★ 11-22: its results are known now (a re-worked one: known before)
                    }
                    for r in results where !self.hasClearPicture(CompareItem(folder: folder, result: r.index)) {
                        self.storeThumbnail(for: CompareItem(folder: folder, result: r.index), mesh: r.mesh)
                    }
                }
                step(rest.dropFirst())
            }
        }
        step(todo[...])
    }

    /// ★ his notes 11-23 ("The result should NOT be greyed out on the version screen"): a run's result was just saved in
    /// `folder` — its card is a version with results now (never a draft), and its numbers and pictures are read again from
    /// that result (the next `loadSummaries`), never an older run's.
    func resultsSaved(folder: UUID, snapshot: ProjectSnapshot) {
        snapshots[folder] = snapshot
        edit(folder) { $0.summary = nil; $0.trimmed = nil }
        resultsCache[folder] = nil
        resultsOrder.removeAll { $0 == folder }
        let fm = FileManager.default
        for k in thumbnails.keys where k.folder == folder && k.result != Self.originalResult {
            thumbnails[k] = nil
            try? fm.removeItem(at: thumbnailURL(k))
            try? fm.removeItem(at: opaqueThumbnailURL(k))
        }
        for r in 0..<64 {   // pictures of results not loaded this launch
            let k = CompareItem(folder: folder, result: r)
            guard fm.fileExists(atPath: thumbnailURL(k).path) || fm.fileExists(atPath: opaqueThumbnailURL(k).path) else { break }
            try? fm.removeItem(at: thumbnailURL(k))
            try? fm.removeItem(at: opaqueThumbnailURL(k))
        }
    }

    /// Every result of a version, with its mesh (decoded off the main thread; the last few are kept).
    public func results(for folder: UUID, _ done: @escaping ([LibraryResult]?) -> Void) {
        if let hit = resultsCache[folder] { done(hit); return }
        decode(folder) { [weak self] results in
            if let self, let results {
                self.resultsCache[folder] = results
                self.resultsOrder.removeAll { $0 == folder }
                self.resultsOrder.append(folder)
                while self.resultsOrder.count > 4 { self.resultsCache[self.resultsOrder.removeFirst()] = nil }
            }
            done(results)
        }
    }

    private func decode(_ folder: UUID, _ done: @escaping ([LibraryResult]?) -> Void) {
        let store = self.store
        Self.queue.async {
            let results: [LibraryResult]? = {
                guard let data = store.loadResultsData(id: folder),
                      let o = try? OutcomeCodec.decode(data) else { return nil }
                let words = ResultsVersions.words(o)   // ★ Q1: each result's word, as Results says it
                // ★ notes27: the way it prints — its print file's frame, else its version's own face or gravity
                let snap = store.snapshot(id: folder)
                let up = PrintDraw.up(frame: PrintFrameTurn.of(report: o.reportJSON),
                                      orientation: BuildOrientation(plateUp: snap?.plateUp), gravity: snap?.force.gravity)
                let marginWords = OrganicBareVines.marginWords(reportJSON: o.reportJSON)   // ★ notes30: a load on bare vines
                let flexible = LibraryTileWords.isFlexible(snap?.lattice)
                let infill = (snap?.printParams ?? .fdmDefault).infillPercent
                return o.variants.enumerated().map { i, v in
                    let shown = ShownMargin.of(v, infillPercent: infill)
                    return LibraryResult(index: i,
                                  mesh: ViewerMesh(vertices: v.meshVertices, indices: v.meshIndices, faceIDs: [],
                                                   smoothShaded: true),
                                  // ★ release 26 (his 11-29, "one number"): the shown margin, as Results shows it
                                  massGrams: v.massGrams,
                                  margin: shown,
                                  fraction: v.achievedVolumeFraction, accepted: v.accepted, word: words[i], printUp: up,
                                  marginWords: LibraryTileWords.words(bareVines: marginWords, shownMargin: shown,
                                                                      accepted: v.accepted, flexible: flexible))
                }
            }()
            DispatchQueue.main.async { done(results) }
        }
    }

    // ★ B5 (mockup #lib-project): a picture sits on its card's own gradient, so it is drawn on a clear background.
    // Pictures cached before that were drawn on the dark stage (a black square on the card): they keep their old name,
    // still show until each is redrawn clear, and the old file goes then. A STEP part's original waits until it is opened.

    private func thumbnailURL(_ item: CompareItem) -> URL {
        cacheDir.appendingPathComponent("\(item.folder.uuidString)-\(item.result)-clear.png")
    }

    /// The name a picture had before B5 (drawn on the dark stage).
    private func opaqueThumbnailURL(_ item: CompareItem) -> URL {
        cacheDir.appendingPathComponent("\(item.folder.uuidString)-\(item.result).png")
    }

    func hasClearPicture(_ item: CompareItem) -> Bool { FileManager.default.fileExists(atPath: thumbnailURL(item).path) }

    private func storeThumbnail(for item: CompareItem, mesh: ViewerMesh) {
        guard let image = MeshThumbnail.cgImage(for: mesh, transparent: true) else { return }
        storeImage(image, for: item)
    }

    // MARK: ★ B1 (note 10, approved design 2026-11-02): the ORIGINAL model's picture
    //
    // His words: "If a part has not been optimized yet, the preview doesn't show anything … unless an optimized version has
    // been absolutely chosen, the original model should be the preview." A card showed a RESULT's picture only (the picked
    // one, else the newest version's shown one), so a part with no results showed nothing. The original model's picture is
    // now kept per version folder (result -1), cached like a result's: saved whenever the part's model is imported or
    // opened, and drawn in the background for a part never opened (STL, OBJ and 3MF models; a STEP part's picture is
    // saved the first time it is opened, since its import needs the CAD kernel).

    /// The `CompareItem.result` that names a folder's original model.
    static let originalResult = -1

    /// Imports a model file for its picture (set by AppModel: its own importer). nil = no background drawing.
    var originalMeshLoader: ((String) -> ViewerMesh?)?

    /// The original model's picture of any of `part`'s versions (they share the model).
    func originalPicture(_ part: LibraryPart) -> CGImage? {
        for v in part.versions.sorted(by: { $0.number > $1.number }) {
            if let img = thumbnails[CompareItem(folder: v.folderID, result: Self.originalResult)] { return img }
        }
        return nil
    }

    /// The original model's picture of `folder`'s part, or of the folder itself before it is filed.
    func originalPicture(folder: UUID) -> CGImage? {
        if let part = index.part(containing: folder) { return originalPicture(part) }
        return thumbnails[CompareItem(folder: folder, result: Self.originalResult)]
    }

    /// A model was imported or opened: keep its picture as the folder's original.
    public func noteOriginal(folder: UUID, image: CGImage) {
        storeImage(image, for: CompareItem(folder: folder, result: Self.originalResult))
    }

    /// Draw the original of every part that has none drawn clear yet, one at a time in the background (STL, OBJ, 3MF only).
    func drawMissingOriginals() {
        guard let load = originalMeshLoader, !drawingOriginals else { return }
        let todo: [(UUID, String)] = index.parts.compactMap { part in
            guard !part.versions.contains(where: { hasClearPicture(CompareItem(folder: $0.folderID, result: Self.originalResult)) }),
                  let v = part.versions.max(by: { $0.number < $1.number }),
                  let snap = store.snapshot(id: v.folderID) else { return nil }
            let path = store.modelPath(id: v.folderID, fileName: snap.modelFileName)
            let ext = (path as NSString).pathExtension.lowercased()
            return ["stl", "obj", "3mf"].contains(ext) ? (v.folderID, path) : nil
        }
        guard !todo.isEmpty else { return }
        drawingOriginals = true
        func step(_ rest: ArraySlice<(UUID, String)>) {
            guard let (folder, path) = rest.first else { drawingOriginals = false; return }
            Self.queue.async {
                let mesh = load(path)
                DispatchQueue.main.async { [weak self] in
                    guard let self else { return }
                    if let mesh { self.storeThumbnail(for: CompareItem(folder: folder, result: Self.originalResult), mesh: mesh) }
                    step(rest.dropFirst())
                }
            }
        }
        step(todo[...])
    }

    // MARK: ★ B5 (note 11, Q10): Export chosen versions

    /// Write `lines`' files off the main thread (the chosen results' solids, the originals through the app's own importer) into
    /// a fresh folder, then hand them to the share sheet (`exportedFiles`). `done` gets nil, or what went wrong in one line.
    func exportChosen(_ lines: [ChosenExportLine], format: ChosenExportFormat, title: String,
                      done: @escaping (String?) -> Void) {
        guard !exporting, !lines.isEmpty else { return }
        exporting = true
        let store = self.store, original = originalMeshLoader
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("export-" + UUID().uuidString.prefix(8),
                                                                               isDirectory: true)
        Self.queue.async {
            let written = Result {
                try ChosenExport.write(lines, format: format, title: title, into: dir,
                                       params: { store.snapshot(id: $0.folder)?.printParams }) {   // ★ notes30
                    ChosenExport.mesh($0, store: store, original: original)
                }
            }
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.exporting = false
                switch written {
                case .success(let urls): self.exportedFiles = urls; done(nil)
                case .failure(let error): done(ChosenExport.failure(error))
                }
            }
        }
    }

    private func storeImage(_ image: CGImage, for item: CompareItem) {
        thumbnails[item] = image
        try? FileManager.default.createDirectory(at: cacheDir, withIntermediateDirectories: true)
        guard let dest = CGImageDestinationCreateWithURL(thumbnailURL(item) as CFURL, "public.png" as CFString, 1, nil)
        else { return }
        CGImageDestinationAddImage(dest, image, nil)
        if CGImageDestinationFinalize(dest) { try? FileManager.default.removeItem(at: opaqueThumbnailURL(item)) }
    }

    /// The pictures already rendered, read back in the background.
    private func loadThumbnailsFromCache() {
        let items = index.parts.flatMap(\.versions).flatMap { v in
            (v.summary ?? []).indices.map { CompareItem(folder: v.folderID, result: $0) }
                + [CompareItem(folder: v.folderID, result: Self.originalResult)]   // ★ B1 (note 10): its original model
        }.filter { thumbnails[$0] == nil }
        guard !items.isEmpty else { return }
        let urls = items.map { [thumbnailURL($0), opaqueThumbnailURL($0)] }   // ★ B5: the clear one, else the old one
        Self.queue.async {
            var found: [(CompareItem, CGImage)] = []
            for (item, names) in zip(items, urls) {
                guard let url = names.first(where: { FileManager.default.fileExists(atPath: $0.path) }),
                      let src = CGImageSourceCreateWithURL(url as CFURL, nil),
                      let img = CGImageSourceCreateImageAtIndex(src, 0, nil) else { continue }
                found.append((item, img))
            }
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                for (item, img) in found where self.thumbnails[item] == nil { self.thumbnails[item] = img }   // never over a newer one
            }
        }
    }

    // MARK: - Storage

    /// Bytes of a version's results (the results file and the run's two files).
    public func resultsBytes(_ folder: UUID) -> Int64 {
        let fm = FileManager.default
        return [store.resultsURL(id: folder), store.runJobURL(id: folder), store.runDesignURL(id: folder)]
            .compactMap { (try? fm.attributesOfItem(atPath: $0.path))?[.size] as? NSNumber }
            .reduce(0) { $0 + $1.int64Value }
    }

    /// Whether a version keeps all its results: one is rated ★4+ or marked Print this, or it is one of
    /// its part's newest 2 versions with results.
    public func keepsAllResults(_ folder: UUID) -> Bool {
        guard let v = version(folder) else { return true }
        if let his = v.keepAll { return his }
        if v.marks.contains(where: { $0.stars >= 4 || $0.printThis }) { return true }
        guard let part = index.part(containing: folder) else { return true }
        let newest = part.versions.filter { !isDraft($0) }.sorted { $0.number > $1.number }.prefix(2)
        return newest.contains { $0.folderID == folder }
    }

    /// His Storage switch for one version (nil = the rule again).
    public func setKeepAll(_ on: Bool?, folder: UUID) { edit(folder) { $0.keepAll = on } }

    /// The versions Trim would take: optimized, more than one result, not kept by the rule or by him.
    public var trimmable: [LibraryVersion] {
        index.parts.flatMap(\.versions).filter { v in
            v.trimmed != true && !isDraft(v) && (v.summary?.count ?? 0) > 1 && !keepsAllResults(v.folderID)
        }
    }

    /// Keep only the result he picked (his tap on Storage, never by itself).
    public func trim(folder: UUID) throws {
        guard let v = version(folder), let data = store.loadResultsData(id: folder),
              var root = try PropertyListSerialization.propertyList(from: data, options: 0, format: nil) as? [String: Any],
              let variants = root["variants"] as? [Any] else { throw CocoaError(.fileReadCorruptFile) }
        let picked = shownResult(v)
        guard variants.indices.contains(picked), variants.count > 1 else { return }
        let decodedPick = try OutcomeCodec.decode(data).variants[picked]
        root["variants"] = [variants[picked]]
        root["acceptedCount"] = decodedPick.accepted ? 1 : 0
        let trimmed = try PropertyListSerialization.data(fromPropertyList: root, format: .binary, options: 0)
        guard try OutcomeCodec.decode(trimmed).variants.count == 1 else { throw CocoaError(.fileWriteUnknown) }
        try trimmed.write(to: store.resultsURL(id: folder), options: .atomic)
        // the design holds every result's field; one result no longer matches it. The job stays.
        if let art = store.loadRelatticeArtifacts(id: folder) {
            try store.saveRelatticeArtifacts(jobJSON: art.jobJSON, designBin: Data(), id: folder)
        }
        let keptMark = v.mark(for: picked)
        let pickInfill = (store.snapshot(id: folder)?.printParams ?? .fdmDefault).infillPercent   // ★ release 26: one number
        let keptSummary = [ResultSummary(massGrams: decodedPick.massGrams,
                                         worstCaseMargin: ShownMargin.of(decodedPick, infillPercent: pickInfill),
                                         accepted: decodedPick.accepted, achievedVolumeFraction: decodedPick.achievedVolumeFraction,
                                         word: v.summary.flatMap { $0[safe: picked] }?.word,   // ★ Q1: it keeps its word
                                         marginWords: v.summary.flatMap { $0[safe: picked] }?.marginWords)]   // ★ notes30
        edit(folder) { v in
            v.marks = []
            v.setMark(ResultMark(result: 0, stars: keptMark.stars, printThis: keptMark.printThis, rejected: keptMark.rejected))
            v.pickedResult = 0
            v.summary = keptSummary
            v.trimmed = true
            v.compared = (v.compared ?? []).contains(picked) ? [0] : nil   // ★ 11-22: the kept one is result 0 now
        }
        // ★ 11-22: a former Compare pick on the kept result follows it; on a result that went, it goes too
        if let p = index.parts.firstIndex(where: { $0.formerPick?.folder == folder }) {
            index.parts[p].formerPick = index.parts[p].formerPick?.result == picked ? LibraryChosen(folder: folder, result: 0) : nil
            try? store.saveLibrary(index)
        }
        // ★ the part's chosen result was the one kept (shownResult reads it first): it is result 0 now
        if let p = index.parts.firstIndex(where: { $0.chosen?.folder == folder }) {
            index.parts[p].chosen = LibraryChosen(folder: folder, result: 0)
            try? store.saveLibrary(index)
        }
        let old = thumbnails[CompareItem(folder: folder, result: picked)]
        for k in thumbnails.keys where k.folder == folder { thumbnails[k] = nil }
        if let old { thumbnails[CompareItem(folder: folder, result: 0)] = old }
        let fm = FileManager.default
        for url in [thumbnailURL, opaqueThumbnailURL] {   // ★ B5: a picture not yet redrawn clear moves too
            let from = url(CompareItem(folder: folder, result: picked)), to = url(CompareItem(folder: folder, result: 0))
            if picked != 0 { try? fm.removeItem(at: to); try? fm.moveItem(at: from, to: to) }
            for r in variants.indices where r != 0 { try? fm.removeItem(at: url(CompareItem(folder: folder, result: r))) }
        }
        resultsCache[folder] = nil
    }
}

/// ★ #362 (12-11): a Library tile whose result STATES no margin (shown margin 0, a result kept) reads unknown — the existing
/// "n/a" in the words' place, with the words' existing mark — never "Strong enough" beside a made-up 0.0×. A stated pass or a
/// stated fail reads as today; a Flexible version's tile is left exactly as it is (its results carry no strength certificate,
/// and its tiles keep their own look); a load on bare vines keeps its own words.
enum LibraryTileWords {
    /// The rule's number, kept with each version's summary (`LibraryVersion.summaryRule`): bump it whenever what the words say
    /// changes, so a summary worked out under an older rule is worked out again (`LibraryModel.loadSummaries`).
    static let rule = 1
    /// ★ #362 (12-11): the ONE Flexible test the tile and Results' Checks header share — a Flexible version keeps its words as
    /// they were (Flexible carries no strength certificate yet).
    static func isFlexible(_ lattice: LatticeSettings?) -> Bool { lattice?.flexible != nil }
    /// A kept summary from before this rule.
    static func isStale(_ v: LibraryVersion) -> Bool { v.summary != nil && (v.summaryRule ?? 0) < rule }
    /// ★ #362 (12-11): the "Strong enough" chip keeps a result its check kept whose tile does not read unknown — the same rule
    /// as the tile, read from the words it wrote. Flexible and stated results filter as before.
    static func strongEnough(_ s: ResultSummary) -> Bool { s.accepted && s.marginWords != LayerShear.unknown.label }

    static func words(bareVines: String?, shownMargin: Double, accepted: Bool, flexible: Bool) -> String? {
        if let w = bareVines { return w }
        guard !flexible, accepted, shownMargin == 0 else { return nil }
        return LayerShear.unknown.label   // "n/a"
    }
}
