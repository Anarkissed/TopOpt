// NotesSeenTests — release 29, the reviewer's 12-09 follow-up B ("Remember 'seen' per version IN THE PROJECT"): a result's note
// seen on a version is kept in that version's project file at once — a save then a load (a restart) keeps it, and another
// result or another version's folder says its own; a project saved before the field opens unchanged, its bytes untouched until a
// note is seen; and it is never a setting (never a draft, never "what changed").
import XCTest
import TopOptKit
@testable import TopOptFlows

@MainActor
final class NotesSeenTests: XCTestCase {

    private static let repoRoot: URL = {
        var u = URL(fileURLWithPath: #filePath)
        for _ in 0..<5 { u.deleteLastPathComponent() }
        return u
    }()
    private static func core(_ rel: String) -> String { repoRoot.appendingPathComponent("core/\(rel)").path }

    private var tempDir: URL!

    override func setUpWithError() throws {
        tempDir = FileManager.default.temporaryDirectory
            .appendingPathComponent("topopt-notes-seen-\(UUID().uuidString)", isDirectory: true)
    }
    override func tearDownWithError() throws {
        if let tempDir { try? FileManager.default.removeItem(at: tempDir) }
    }

    private func appModel() -> AppModel {
        AppModel(materialsPath: Self.core("src/materials/materials.json"), rulesPath: Self.core("src/settings/rules.json"),
                 store: ProjectStore(rootDir: tempDir))
    }

    /// Launch 1: a cube imported and saved (its project file on disk).
    private func savedProject() throws -> (AppModel, ProjectModel) {
        let m = appModel()
        m.loadMaterials(); m.newTopOpt(); m.selectMaterial("PLA")
        XCTAssertTrue(m.importFile(atPath: Self.core("tests/fixtures/stl/cube_10mm.stl"), displayName: "Cube.stl"))
        m.continueToWorkspace()
        let p = try XCTUnwrap(m.project)
        m.persistCurrentProject()
        XCTAssertTrue(m.store.holdsProject(id: p.id))
        return (m, p)
    }

    /// A new launch over the same folder, `id` opened.
    private func reopen(_ id: UUID) throws -> (AppModel, ProjectModel) {
        let m = appModel()
        m.loadMaterials()
        m.open(try XCTUnwrap(m.recentProjects.first { $0.id == id }, "the version is in the recents"))
        let p = try XCTUnwrap(m.project)
        XCTAssertNotNil(p.viewerMesh, "re-imported from the store's copy")
        return (m, p)
    }

    private func projectJSON(_ id: UUID) throws -> Data {
        try Data(contentsOf: tempDir.appendingPathComponent(id.uuidString).appendingPathComponent("project.json"))
    }

    private let pieces = DroppedPieces(dropped: [DroppedPiece(centreMM: [5, 9, 5], boxMinMM: [4, 8, 4], boxMaxMM: [6, 10, 6],
                                                              grams: 1.25, share: 0.02)])

    func testASeenNoteStaysSeenAfterASaveAndALoad() throws {
        let (m1, p1) = try savedProject()
        let key = DroppedPiecesWords.seenKey(variant: 1, pieces)
        XCTAssertEqual(key, "pieces·1·1·0·1.250", "the result's version and its pieces")
        XCTAssertNil(m1.store.snapshot(id: p1.id)?.notesSeen, "nothing seen yet: nothing written")
        XCTAssertTrue(m1.firstSight(ofNote: key, in: p1), "the first time: the note opens")
        XCTAssertFalse(m1.firstSight(ofNote: key, in: p1), "once")
        // ★ kept in the version's project file at once (no Home, no background: a restart right now keeps it)
        XCTAssertEqual(m1.store.snapshot(id: p1.id)?.notesSeen, VersionNotesSeen(version: p1.id, keys: [key]))
        // another result of the same version says its own note
        let other = DroppedPiecesWords.seenKey(variant: 2, pieces)
        XCTAssertTrue(m1.firstSight(ofNote: other, in: p1))
        m1.backHome()   // the whole save keeps both
        XCTAssertEqual(m1.store.snapshot(id: p1.id)?.notesSeen?.keys, [key, other].sorted())

        // Launch 2 (a restart)
        let (m2, p2) = try reopen(p1.id)
        XCTAssertFalse(p2 === p1, "rebuilt from disk")
        XCTAssertTrue(p2.hasSeenNote(key))
        XCTAssertFalse(m2.firstSight(ofNote: key, in: p2), "★ the note he closed stays closed after a restart")
        XCTAssertFalse(m2.firstSight(ofNote: other, in: p2))
        XCTAssertTrue(m2.firstSight(ofNote: DroppedPiecesWords.seenKey(variant: 3, pieces), in: p2),
                      "★ a result not seen yet still says its own")
        // a re-run result on the same accepted version (other pieces) says its own too
        var rerun = pieces
        rerun.dropped[0].grams = 2.5
        XCTAssertTrue(m2.firstSight(ofNote: DroppedPiecesWords.seenKey(variant: 1, rerun), in: p2))
    }

    func testAnotherVersionsFolderSaysItsOwnNotes() throws {
        let (m, p) = try savedProject()
        let key = DroppedPiecesWords.seenKey(variant: 0, pieces)
        XCTAssertTrue(m.firstSight(ofNote: key, in: p))
        m.backHome()
        // the file copied into another version's folder (a draft, the next version, a duplicate all copy it)
        var copy = try XCTUnwrap(m.store.snapshot(id: p.id))
        let ran = copy
        copy.id = UUID()
        try m.store.save(copy, modelSource: URL(fileURLWithPath: m.store.modelPath(id: p.id, fileName: copy.modelFileName)))
        let (m2, p2) = try reopen(copy.id)
        XCTAssertFalse(p2.hasSeenNote(key), "★ a different version has seen none of its notes")
        XCTAssertTrue(m2.firstSight(ofNote: key, in: p2), "★ ... and shows its own")
        XCTAssertEqual(m2.store.snapshot(id: copy.id)?.notesSeen, VersionNotesSeen(version: copy.id, keys: [key]))
        XCTAssertEqual(m2.store.snapshot(id: p.id)?.notesSeen, ran.notesSeen, "the first version's own, as it was")

        // the live project moving on to the next version (an edit on a version with a result): its notes start again
        let (_, live) = try reopen(p.id)
        XCTAssertTrue(live.hasSeenNote(key))
        live.becomeVersion(UUID(), modelPath: try XCTUnwrap(live.importedFile?.path))
        XCTAssertFalse(live.hasSeenNote(key))
        let next = try XCTUnwrap(live.snapshot(savedAt: Date()))
        XCTAssertNil(next.notesSeen, "★ never carried into the next version's file")
    }

    func testAProjectSavedBeforeTheFieldOpensUnchangedAndItsBytesAreUntouched() throws {
        let (m, p) = try savedProject()
        m.backHome()
        let before = try projectJSON(p.id)
        XCTAssertFalse(String(decoding: before, as: UTF8.self).contains("notesSeen"), "nothing seen: no key (an older file's bytes)")
        // an older file decodes, with nothing seen, and re-encodes as the store writes it to the same bytes
        let old = try JSONDecoder().decode(ProjectSnapshot.self, from: before)
        XCTAssertNil(old.notesSeen)
        let e = JSONEncoder()
        e.outputFormatting = [.sortedKeys]
        XCTAssertEqual(try e.encode(old), before, "★ its bytes untouched")

        // opened in a new launch and left without a note seen: still no key
        let (m2, p2) = try reopen(p.id)
        XCTAssertNil(p2.notesSeen)
        XCTAssertTrue(m2.firstSight(ofNote: "pieces·0·1·0·1.250", in: p2))
        let seen = try XCTUnwrap(m2.store.snapshot(id: p.id))
        XCTAssertEqual(seen.notesSeen?.keys, ["pieces·0·1·0·1.250"], "only now the key")
        var others = seen
        others.notesSeen = nil
        XCTAssertEqual(others, old, "★ that field only: every other byte of the file as it was")

        // never a setting: the same settings, nothing changed (no draft, no next version)
        XCTAssertTrue(LibrarySettings.same(old, seen))
        XCTAssertTrue(VersionSettings.same(old, seen))
        XCTAssertTrue(VersionChanges.between(old, seen).isEmpty)
    }

    func testAnOlderFileWithoutTheKeyLoads() throws {
        // a project.json as release 28 wrote it (no `notesSeen`), the store reads it as before
        let (m, p) = try savedProject()
        m.backHome()
        var json = try XCTUnwrap(JSONSerialization.jsonObject(with: try projectJSON(p.id)) as? [String: Any])
        XCTAssertNil(json["notesSeen"])
        json["name"] = "Older"
        let older = try JSONSerialization.data(withJSONObject: json, options: [.sortedKeys])
        try older.write(to: tempDir.appendingPathComponent(p.id.uuidString).appendingPathComponent("project.json"))
        let s = try XCTUnwrap(ProjectStore(rootDir: tempDir).snapshot(id: p.id), "★ an old project loads")
        XCTAssertEqual(s.name, "Older")
        XCTAssertNil(s.notesSeen)
        let (_, p2) = try reopen(p.id)
        XCTAssertFalse(p2.hasSeenNote("pieces·0·1·0·1.250"), "nothing seen: every note opens once")
    }
}
