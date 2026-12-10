// CarveFrameStoreTests.swift — stage 7 step 20: a version's runs folder (CarveFrameStore) and the engine's frames
// reader behind it, on a hand-made frames.bin laid out as the engine writes it (stored, so no zlib is needed). The real
// runs of both parts are held byte for byte to the engine's own meshes by the step's mark (core
// test_to_carve_frames_read --compare).
import XCTest
import TopOptKit
@testable import TopOptFlows

final class CarveFrameStoreTests: XCTestCase {
    private var root: URL!
    private var store: ProjectStore!
    private let id = UUID()

    override func setUpWithError() throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("CarveFrameStoreTests-\(UUID().uuidString)")
        store = ProjectStore(rootDir: root)
        // A version that exists: its folder holds project.json.
        let dir = root.appendingPathComponent(id.uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        try Data("{}".utf8).write(to: dir.appendingPathComponent("project.json"))
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: root)
    }

    // A 4x4x4 frames file with one frame (step 0, round 5, the step's end, 12.5 g checked, strength about 3.2): a solid
    // 2x2x2 block in the middle. Stored (encoding 0), no trim zone.
    private func framesFile() -> Data {
        var b = Data()
        func u32(_ v: UInt32) { withUnsafeBytes(of: v.littleEndian) { b.append(contentsOf: $0) } }
        func i32(_ v: Int32) { withUnsafeBytes(of: v.littleEndian) { b.append(contentsOf: $0) } }
        func f64(_ v: Double) { withUnsafeBytes(of: v.bitPattern.littleEndian) { b.append(contentsOf: $0) } }
        b.append(contentsOf: Array("TOFRAME1".utf8))
        u32(72); u32(0); i32(4); i32(4); i32(4)
        f64(-2); f64(-2); f64(0); f64(1.0)
        u32(0); u32(0); u32(0)
        var design = [UInt8](repeating: 0, count: 64)
        for k in 1...2 { for j in 1...2 { for i in 1...2 { design[i + 4 * (j + 4 * k)] = 255 } } }
        b.append(contentsOf: Array("FRM1".utf8))
        u32(72); u32(0); u32(5)
        u32(CarveFrameFlags([.stepEnd, .gramsChecked, .marginAbout]).rawValue)
        i32(1); f64(0.8); f64(12.5); f64(3.2)
        u32(64); u32(64); f64(7.5); u32(0); u32(0)
        b.append(contentsOf: design)
        return b
    }

    // A worker's run folder: drawn_parts.stl and start0/{frames.bin, carve.json}.
    private func workerRun() throws -> URL {
        let src = root.appendingPathComponent("worker-out/run-a", isDirectory: true)
        let start = src.appendingPathComponent("start0", isDirectory: true)
        try FileManager.default.createDirectory(at: start, withIntermediateDirectories: true)
        try framesFile().write(to: start.appendingPathComponent("frames.bin"))
        try Data("{\"frames\": []}".utf8).write(to: start.appendingPathComponent("carve.json"))
        try Data(count: 84).write(to: src.appendingPathComponent("drawn_parts.stl"))
        return src
    }

    func testRunNames() {
        XCTAssertTrue(CarveFrameStore.isValidRunID("run-0a1b2c3d4e5f"))
        XCTAssertTrue(CarveFrameStore.isValidRunID("A_z-9"))
        XCTAssertFalse(CarveFrameStore.isValidRunID(""))
        XCTAssertFalse(CarveFrameStore.isValidRunID("a/b"))
        XCTAssertFalse(CarveFrameStore.isValidRunID("..") )
        XCTAssertFalse(CarveFrameStore.isValidRunID(String(repeating: "a", count: 65)))
        let s = CarveFrameStore(projectID: id, store: store)
        let n = s.newRunID()
        XCTAssertTrue(CarveFrameStore.isValidRunID(n))
        XCTAssertTrue(n.hasPrefix("run-"))
        XCTAssertNotEqual(n, s.newRunID())
    }

    func testAVersionWithoutRunsListsNone() {
        let s = CarveFrameStore(projectID: id, store: store)
        XCTAssertEqual(s.runs(), [])
        XCTAssertEqual(s.starts(run: "run-a"), [])
        XCTAssertFalse(FileManager.default.fileExists(atPath: s.runsDir.path), "listing must not make the folder")
    }

    func testSaveListAndReplace() throws {
        let s = CarveFrameStore(projectID: id, store: store)
        let src = try workerRun()
        try s.save(run: "run-a", from: src, store: store)
        XCTAssertEqual(s.runs(), ["run-a"])
        XCTAssertEqual(s.starts(run: "run-a"), [CarveRunStart(run: "run-a", seed: 0)])
        XCTAssertTrue(FileManager.default.fileExists(atPath: s.drawnPartsURL(run: "run-a").path))
        XCTAssertEqual(s.runsDir, root.appendingPathComponent(id.uuidString).appendingPathComponent("runs", isDirectory: true))
        // Saving the same run again replaces it whole, and leaves no staging folder.
        try FileManager.default.removeItem(at: src.appendingPathComponent("drawn_parts.stl"))
        try s.save(run: "run-a", from: src, store: store)
        XCTAssertFalse(FileManager.default.fileExists(atPath: s.drawnPartsURL(run: "run-a").path))
        let names = try FileManager.default.contentsOfDirectory(atPath: s.runsDir.path)
        XCTAssertEqual(names, ["run-a"])
        s.remove(run: "run-a")
        XCTAssertEqual(s.runs(), [])
    }

    func testSaveIsRefusedForAGoneVersion() throws {
        let gone = UUID()
        let s = CarveFrameStore(projectID: gone, store: store)
        XCTAssertThrowsError(try s.save(run: "run-a", from: try workerRun(), store: store))
        XCTAssertFalse(FileManager.default.fileExists(atPath: root.appendingPathComponent(gone.uuidString).path),
                       "a save must never recreate a deleted version's folder")
        XCTAssertThrowsError(try CarveFrameStore(projectID: id, store: store).save(run: "a/b", from: try workerRun(),
                                                                                    store: store))
    }

    func testFramesAndMeshFromTheEngine() throws {
        let s = CarveFrameStore(projectID: id, store: store)
        try s.save(run: "run-a", from: try workerRun(), store: store)
        let start = CarveRunStart(run: "run-a", seed: 0)
        let list = try s.frames(start)
        XCTAssertEqual(list.nx, 4)
        XCTAssertEqual(list.spacing, 1.0)
        XCTAssertEqual(list.frames.count, 1)
        let f = try XCTUnwrap(list.frames.first)
        XCTAssertEqual(f.index, 0)
        XCTAssertEqual(f.step, 0)
        XCTAssertEqual(f.round, 5)
        XCTAssertEqual(f.flags, [.stepEnd, .gramsChecked, .marginAbout])
        XCTAssertEqual(f.share, 0.8)
        XCTAssertEqual(f.grams, 12.5)
        XCTAssertEqual(f.margin, 3.2)
        XCTAssertEqual(f.seconds, 7.5)
        let m = try s.mesh(start, frame: 0)
        XCTAssertGreaterThan(m.triangleCount, 0)
        XCTAssertEqual(m.vertices.count, 3 * m.vertexCount)
        // The block sits in cubes 1..2 (mm 1..3 from the origin -2): every vertex inside the grid.
        for v in stride(from: 0, to: m.vertices.count, by: 3) {
            XCTAssertGreaterThanOrEqual(m.vertices[v], -2)
            XCTAssertLessThanOrEqual(m.vertices[v], 2)
        }
        XCTAssertThrowsError(try s.mesh(start, frame: 1), "a frame past the end is refused")
    }
}
