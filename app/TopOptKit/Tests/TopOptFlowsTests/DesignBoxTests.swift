// DesignBoxTests.swift — headless macOS tests for the M7.dom-app design-domain UI
// model (docs/handoffs 069-M7.dom-app). The 3D gizmo feel + the visible material
// growth are device QA; these lock down the pure logic the handoff calls out to
// verify: (1) the box → bridge model-space conversion, (2) the persistence
// round-trip, and (3) the no-box DEFAULT (nothing passed → byte-identical run).

import XCTest
import simd
import TopOptKit
@testable import TopOptFlows

@MainActor
final class DesignBoxTests: XCTestCase {

    private static let repoRoot: URL = {
        var u = URL(fileURLWithPath: #filePath)
        for _ in 0..<5 { u.deleteLastPathComponent() }
        return u
    }()
    private static func core(_ rel: String) -> String { repoRoot.appendingPathComponent("core/\(rel)").path }
    private static var materialsPath: String { core("src/materials/materials.json") }
    private static var rulesPath: String { core("src/settings/rules.json") }
    private static var cubeSTL: String { core("tests/fixtures/stl/cube_10mm.stl") }

    /// A part bbox: 20×10×30 mm, not centred on the origin (so offsets are exercised).
    private var part: MeshBounds {
        MeshBounds(min: SIMD3<Float>(-5, 0, 10), max: SIMD3<Float>(15, 10, 40), isEmpty: false)
    }

    // MARK: - (3) DEFAULT OFF: a fresh model passes NO box

    func testFreshModelIsInactiveAndPassesNoBox() {
        let m = DesignBoxModel()
        XCTAssertFalse(m.isActive, "a project that never opened the tool has no box")
        XCTAssertNil(m.box)
        XCTAssertNil(m.bridgeBox, "no box → the run passes nil → default no-box path")
        XCTAssertTrue(m.bridgeKeepOuts.isEmpty)
    }

    func testDisableRevertsToNoBoxAndDropsKeepOuts() {
        var m = DesignBoxModel()
        m.enable(around: part)
        m.addKeepOut(around: part)
        XCTAssertTrue(m.isActive)
        XCTAssertNotNil(m.bridgeBox)
        m.disable()
        XCTAssertFalse(m.isActive)
        XCTAssertNil(m.bridgeBox, "turning the tool off reverts to the default no-box run")
        XCTAssertTrue(m.keepOuts.isEmpty, "keep-outs are dropped with the box")
        XCTAssertTrue(m.bridgeKeepOuts.isEmpty)
    }

    func testKeepOutsAreIgnoredWithoutABox() {
        var m = DesignBoxModel()
        // Force keep-outs on with no box (bypassing addKeepOut's guard) — the bridge
        // conversion must still pass nothing, because keep-outs need a design box.
        m.keepOuts = [DesignBoxBounds(min: .zero, max: SIMD3<Float>(repeating: 1))]
        XCTAssertNil(m.bridgeBox)
        XCTAssertTrue(m.bridgeKeepOuts.isEmpty, "keep-outs never pass alone (no box)")
    }

    func testAppModelMakeRunRequestOmitsBoxByDefault() throws {
        let m = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath)
        m.loadMaterials(); m.newTopOpt(); m.selectMaterial("PLA")
        XCTAssertTrue(m.importFile(atPath: Self.cubeSTL, displayName: "Bracket.stl"))
        m.continueToWorkspace()
        let req = try XCTUnwrap(m.makeRunRequest())
        XCTAssertNil(req.designBox, "default project → no design box on the run request")
        XCTAssertTrue(req.keepOutBoxes.isEmpty)
    }

    // MARK: - (1) box → bridge model-space conversion

    func testDefaultBoxEnclosesAndExceedsThePart() {
        let box = DesignBoxModel.defaultBox(around: part)
        // The default box must strictly contain the part on every axis (grow room).
        XCTAssertLessThan(box.min.x, part.min.x)
        XCTAssertLessThan(box.min.y, part.min.y)
        XCTAssertLessThan(box.min.z, part.min.z)
        XCTAssertGreaterThan(box.max.x, part.max.x)
        XCTAssertGreaterThan(box.max.y, part.max.y)
        XCTAssertGreaterThan(box.max.z, part.max.z)
    }

    func testBridgeBoxIsModelSpaceIdentity() {
        var m = DesignBoxModel()
        m.box = DesignBoxBounds(min: SIMD3<Float>(-7, -2, 5), max: SIMD3<Float>(21, 14, 46))
        let spec = try! XCTUnwrap(m.bridgeBox)
        // Model space maps straight through to the core DesignBox (mm → mm), no scale.
        XCTAssertEqual(spec.min, SIMD3<Double>(-7, -2, 5))
        XCTAssertEqual(spec.max, SIMD3<Double>(21, 14, 46))
    }

    /// ★ B6 (his answer 2026-10-24, "Run with just the first design box for now"): keep-outs are Negative rows of the
    /// design-primitive list and are NOT sent until core takes the list. They stay in the model, in order.
    /// ★ Negative BOX rows are today's keep-outs and still go out, in order, as before B6 (core takes them today): a drawn
    /// "no mass here" is never silently dropped. Cylinders are not sent until core takes the list.
    func testKeepOutsStayInOrderAndAreStillSent() {
        var m = DesignBoxModel()
        m.enable(around: part)
        m.keepOuts = [
            DesignBoxBounds(min: SIMD3<Float>(0, 0, 0), max: SIMD3<Float>(1, 2, 3)),
            DesignBoxBounds(min: SIMD3<Float>(4, 5, 6), max: SIMD3<Float>(7, 8, 9)),
        ]
        XCTAssertEqual(m.bridgeKeepOuts.map(\.max), [SIMD3<Double>(1, 2, 3), SIMD3<Double>(7, 8, 9)], "★ sent, in order")
        XCTAssertEqual(m.bridgeKeepOuts.map(\.min), [SIMD3<Double>(0, 0, 0), SIMD3<Double>(4, 5, 6)])
        m.primitives[1].shape = .cylinder
        XCTAssertEqual(m.bridgeKeepOuts.count, 1, "a Negative cylinder is not sent until core takes the list")
        m.primitives[1].shape = .box
        XCTAssertEqual(m.primitives.map(\.sign), [.positive, .negative, .negative])
        XCTAssertEqual(m.keepOuts.map(\.max), [SIMD3<Float>(1, 2, 3), SIMD3<Float>(7, 8, 9)])
    }

    func testBoundsNormalizeMinMax() {
        // min/max supplied out of order are sorted so min <= max componentwise.
        let b = DesignBoxBounds(min: SIMD3<Float>(10, 2, 9), max: SIMD3<Float>(1, 8, 3))
        XCTAssertEqual(b.min, SIMD3<Float>(1, 2, 3))
        XCTAssertEqual(b.max, SIMD3<Float>(10, 8, 9))
    }

    // MARK: - resizing / moving (the gizmo's editing logic)

    func testResizeFaceGrowsBeyondThePart() {
        var m = DesignBoxModel()
        m.box = DesignBoxBounds(min: .zero, max: SIMD3<Float>(repeating: 10))
        // Push the +x face out to 25 (well beyond the part's 15 max) — grow room.
        m.resizeFace(axis: 0, isMax: true, to: 25, part: part)
        XCTAssertEqual(m.box?.max.x, 25)
        XCTAssertEqual(m.box?.min.x, 0, "the opposite face stays put")
    }

    func testResizeFaceCannotInvertTheBox() {
        var m = DesignBoxModel()
        m.box = DesignBoxBounds(min: .zero, max: SIMD3<Float>(repeating: 10))
        // Drag the +y face down past the −y face: it's clamped to keep the box valid.
        m.resizeFace(axis: 1, isMax: true, to: -100, part: part)
        let box = m.box!
        XCTAssertGreaterThan(box.max.y, box.min.y, "the box never inverts")
        XCTAssertGreaterThanOrEqual(box.size.y, DesignBoxModel.minSize(for: part))
    }

    func testMoveTranslatesWholeBox() {
        var m = DesignBoxModel()
        m.box = DesignBoxBounds(min: .zero, max: SIMD3<Float>(repeating: 10))
        m.move(by: SIMD3<Float>(5, -3, 2))
        XCTAssertEqual(m.box?.min, SIMD3<Float>(5, -3, 2))
        XCTAssertEqual(m.box?.max, SIMD3<Float>(15, 7, 12))
    }

    func testAddAndRemoveKeepOut() {
        var m = DesignBoxModel()
        XCTAssertNil(m.addKeepOut(around: part), "no keep-out without a box")
        m.enable(around: part)
        let i0 = m.addKeepOut(around: part)
        XCTAssertEqual(i0, 0)
        _ = m.addKeepOut(around: part)
        XCTAssertEqual(m.keepOuts.count, 2)
        m.removeKeepOut(at: 0)
        XCTAssertEqual(m.keepOuts.count, 1)
        m.removeKeepOut(at: 5)   // out of range → no-op
        XCTAssertEqual(m.keepOuts.count, 1)
    }

    func testEnableIsIdempotentAndResetRestoresDefault() {
        var m = DesignBoxModel()
        m.enable(around: part)
        let seeded = m.box
        m.resizeFace(axis: 0, isMax: true, to: 100, part: part)
        m.enable(around: part)   // re-opening keeps the user's edits
        XCTAssertEqual(m.box?.max.x, 100, "enable() does not clobber an existing box")
        m.reset(around: part)    // reset restores the default grow-room box
        XCTAssertEqual(m.box, seeded)
    }

    // MARK: - (2) persistence round-trip

    func testDesignBoxCodableRoundTripInSnapshot() throws {
        var db = DesignBoxModel()
        db.box = DesignBoxBounds(min: SIMD3<Float>(-7, -2, 5), max: SIMD3<Float>(21, 14, 46))
        db.keepOuts = [DesignBoxBounds(min: SIMD3<Float>(0, 1, 2), max: SIMD3<Float>(3, 4, 5))]

        let snap = ProjectSnapshot(id: UUID(), name: "Bracket", material: "PLA", process: .fdm,
                                   modelFileName: "model.stl", originalFileName: "Bracket.stl",
                                   savedAt: Date(timeIntervalSince1970: 1000),
                                   selection: SelectionModel(), force: ForceModel(),
                                   designBox: db)
        let data = try JSONEncoder().encode(snap)
        let back = try JSONDecoder().decode(ProjectSnapshot.self, from: data)
        XCTAssertEqual(back, snap)
        XCTAssertEqual(back.designBox, db, "the design box + keep-outs survive the round-trip")
    }

    func testLegacySnapshotWithoutDesignBoxDecodesAsOff() throws {
        // A pre-M7.dom-app snapshot has no designBox key: it must decode (back-compat)
        // and be treated as the default-off model (no box on the run).
        let snap = ProjectSnapshot(id: UUID(), name: "Old", material: "PLA", process: .fdm,
                                   modelFileName: "model.stl", originalFileName: "Old.stl",
                                   savedAt: Date(timeIntervalSince1970: 1),
                                   selection: SelectionModel(), force: ForceModel())
        let data = try JSONEncoder().encode(snap)
        let back = try JSONDecoder().decode(ProjectSnapshot.self, from: data)
        XCTAssertNil(back.designBox)
        // ProjectModel(restoring:) coalesces a nil snapshot box to the off model.
        XCTAssertFalse((back.designBox ?? DesignBoxModel()).isActive)
    }

    func testDesignBoxSurvivesAppRelaunch() throws {
        let tempDir = FileManager.default.temporaryDirectory
            .appendingPathComponent("topopt-designbox-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tempDir) }

        // Launch 1: import, define a design box + keep-out, leave to Home (autosave).
        let m1 = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                          store: ProjectStore(rootDir: tempDir))
        m1.loadMaterials(); m1.newTopOpt(); m1.selectMaterial("PLA")
        XCTAssertTrue(m1.importFile(atPath: Self.cubeSTL, displayName: "Bracket.stl"))
        m1.continueToWorkspace()
        let project1 = try XCTUnwrap(m1.project)
        let recentID = try XCTUnwrap(m1.recentProjects.first).id
        let mesh = try XCTUnwrap(project1.viewerMesh)
        project1.designBox.enable(around: mesh.bounds)
        project1.designBox.resizeFace(axis: 0, isMax: true, to: 100, part: mesh.bounds)
        project1.designBox.addKeepOut(around: mesh.bounds)
        let saved = project1.designBox
        m1.backHome()   // autosave

        // Launch 2: a fresh AppModel over the same store reloads the box from disk.
        let m2 = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                          store: ProjectStore(rootDir: tempDir))
        let recent2 = try XCTUnwrap(m2.recentProjects.first(where: { $0.id == recentID }))
        m2.open(recent2)
        let restored = try XCTUnwrap(m2.project)
        XCTAssertEqual(restored.designBox, saved, "the design box + keep-out survive relaunch")
        XCTAssertTrue(restored.designBox.isActive)
    }

    /// ★ The re-review of b429705d (item 6; his 12-13 ruling 28 b: the soft floor needs a design box). The box's didSet that
    /// turns Soft floor off doesn't run in the initializer that loads a project, so one saved with Soft floor on and no box
    /// (before the rule) kept it, and adding a box later showed Soft floor On by itself. Loaded, it is off, and stays off
    /// when a box is added; RED CONTROL: saved with a box, it loads on.
    func testSoftFloorWithoutADesignBoxLoadsOff() throws {
        let tempDir = FileManager.default.temporaryDirectory
            .appendingPathComponent("topopt-softfloor-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: tempDir) }
        func save(box: Bool) throws -> UUID {
            let m = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath, store: ProjectStore(rootDir: tempDir))
            m.loadMaterials(); m.newTopOpt(); m.selectMaterial("PLA")
            XCTAssertTrue(m.importFile(atPath: Self.cubeSTL, displayName: box ? "Boxed.stl" : "Bare.stl"))
            m.continueToWorkspace()
            let p = try XCTUnwrap(m.project)
            if box { p.designBox.enable(around: try XCTUnwrap(p.viewerMesh).bounds) }
            p.carve.softFloor = true   // (no box: as a project saved before the rule had it)
            XCTAssertEqual(p.designBox.isActive, box, "premise")
            XCTAssertTrue(p.carve.softFloor, "premise: saved with Soft floor on")
            let id = try XCTUnwrap(m.recentProjects.first { $0.id == p.id }, "premise: its recent entry").id
            m.backHome()   // autosave
            return id
        }
        func load(_ id: UUID) throws -> ProjectModel {
            let m = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath, store: ProjectStore(rootDir: tempDir))
            m.open(try XCTUnwrap(m.recentProjects.first { $0.id == id }))
            return try XCTUnwrap(m.project)
        }
        let bare = try load(try save(box: false))
        XCTAssertFalse(bare.designBox.isActive, "premise: no design box")
        XCTAssertFalse(bare.carve.softFloor, "★ saved with Soft floor on and no design box: it loads off")
        bare.designBox.enable(around: try XCTUnwrap(bare.viewerMesh).bounds)
        XCTAssertTrue(bare.designBox.isActive, "premise: a box added")
        XCTAssertFalse(bare.carve.softFloor, "★ adding a box later never turns Soft floor on by itself")
        let boxed = try load(try save(box: true))
        XCTAssertTrue(boxed.designBox.isActive, "premise: saved with a design box")
        XCTAssertTrue(boxed.carve.softFloor, "RED CONTROL: with a design box, Soft floor loads on")
    }

    // MARK: - drag math (screen → model-space, camera-independent)

    func testAxisDeltaMapsScreenDragToModelUnits() {
        // A camera looking down −Z at the origin: +X projects horizontally on screen.
        var cam = OrbitCamera()
        cam.frame(MeshBounds(min: SIMD3<Float>(repeating: -5), max: SIMD3<Float>(repeating: 5), isEmpty: false))
        cam.azimuth = 0; cam.distance = 20
        let proj = CameraProjection(camera: cam, viewportSize: CGSize(width: 400, height: 400))
        // Dragging right should move the +X handle in +X by a positive amount; the
        // exact scale depends on the projection, but the SIGN + finiteness are the
        // contract the gizmo relies on.
        let d = DesignBoxDrag.axisDelta(handleWorld: SIMD3<Float>(0, 0, 0),
                                        worldAxis: SIMD3<Float>(1, 0, 0),
                                        drag: CGVector(dx: 40, dy: 0),
                                        projection: proj, probe: 1)
        XCTAssertTrue(d.isFinite)
        XCTAssertGreaterThan(abs(d), 0, "a drag along the projected axis moves the handle")
    }

    func testAxisDeltaIsZeroForEdgeOnAxis() {
        // A handle-axis pointing straight along the view direction (at the camera)
        // projects to ~zero screen length → the helper returns 0 rather than flinging
        // the handle to infinity.
        var cam = OrbitCamera()
        cam.frame(MeshBounds(min: SIMD3<Float>(repeating: -5), max: SIMD3<Float>(repeating: 5), isEmpty: false))
        cam.distance = 20
        let proj = CameraProjection(camera: cam, viewportSize: CGSize(width: 400, height: 400))
        // The camera's view direction is exactly edge-on from the orbit target.
        let d = DesignBoxDrag.axisDelta(handleWorld: cam.target, worldAxis: simd_normalize(cam.direction),
                                        drag: CGVector(dx: 30, dy: 30), projection: proj, probe: 0.4)
        XCTAssertEqual(d, 0, accuracy: 1e-3)
    }

    // MARK: - Single-owner drag session (design-overhaul 109 — the "ghost duplicate boxes" fix)

    private func face(_ axis: Int, _ isMax: Bool, target: DesignBoxDragSession.HandleID.Target = .designBox)
        -> DesignBoxDragSession.HandleID {
        DesignBoxDragSession.HandleID(target: target, kind: .face(axis: axis, isMax: isMax))
    }
    private func move(target: DesignBoxDragSession.HandleID.Target = .designBox) -> DesignBoxDragSession.HandleID {
        DesignBoxDragSession.HandleID(target: target, kind: .move)
    }
    private let unitBox = DesignBoxBounds(min: SIMD3<Float>(0, 0, 0), max: SIMD3<Float>(2, 2, 2))

    /// The core regression: a SECOND handle firing during another handle's live drag is rejected,
    /// so two gestures can never both write the box from the shared base (the ghost-duplicate
    /// cause). The owner keeps its own untouched base throughout.
    func testConcurrentSecondHandleIsRejected() {
        var s = DesignBoxDragSession()
        let faceH = face(0, true), moveH = move()
        // Face handle claims the drag.
        XCTAssertEqual(s.begin(faceH, current: unitBox), unitBox)
        XCTAssertEqual(s.activeOwner, faceH)
        // An overlapping move handle fires in the SAME interaction with a DIFFERENT box → rejected.
        XCTAssertNil(s.begin(moveH, current: unitBox.translated(by: SIMD3<Float>(9, 0, 0))),
                     "a second handle must not seize a live drag")
        XCTAssertNil(s.base(for: moveH))
        // The owner's base is intact — the intruder could not corrupt it.
        XCTAssertEqual(s.base(for: faceH), unitBox)
    }

    /// The base is the drag-START snapshot: passing the live (already-moved) box on later frames
    /// must NOT re-capture it, or the delta would compound and the box would run away.
    func testBaseCapturedOncePerDrag() {
        var s = DesignBoxDragSession()
        let h = move()
        XCTAssertEqual(s.begin(h, current: unitBox), unitBox)
        let moved = unitBox.translated(by: SIMD3<Float>(10, 0, 0))
        XCTAssertEqual(s.begin(h, current: moved), unitBox,
                       "base stays the drag-start snapshot across frames, never re-captured")
    }

    /// A stale `end` from a non-owner (e.g. a dropped gesture) must NOT tear down the live drag —
    /// the old code cleared the single shared base on ANY end, stranding the real drag.
    func testStaleEndFromNonOwnerIsIgnored() {
        var s = DesignBoxDragSession()
        let faceH = face(1, false), moveH = move()
        s.begin(faceH, current: unitBox)
        s.end(moveH)                                   // a different handle's end
        XCTAssertTrue(s.isActive, "a non-owner's end can't release the drag")
        XCTAssertEqual(s.activeOwner, faceH)
        s.end(faceH)                                   // the owner ends → released
        XCTAssertFalse(s.isActive)
    }

    /// After the owner ends, a fresh handle can claim its own drag with its own base — including
    /// a keep-out, which shares the one session but never collides with the design box.
    func testDragReleasesAndNextHandleClaimsFreshBase() {
        var s = DesignBoxDragSession()
        let a = face(2, true)
        XCTAssertEqual(s.begin(a, current: unitBox), unitBox)
        s.end(a)
        let koBox = DesignBoxBounds(min: SIMD3<Float>(-1, -1, -1), max: SIMD3<Float>(1, 1, 1))
        let ko = move(target: .keepOut(0))
        XCTAssertEqual(s.begin(ko, current: koBox), koBox, "a freed session accepts the next handle")
        XCTAssertEqual(s.activeOwner, ko)
        XCTAssertNil(s.base(for: a), "the previous owner no longer has a base")
    }

    /// End-to-end proof that the fix prevents the ghost: two handles interleave onChanged frames,
    /// but only the OWNER's writes land, so the box equals an owner-only drag (no contamination).
    func testInterleavedWritesMatchOwnerOnlyDrag() {
        let minSize: Float = 0.1
        // Owner-only reference: three frames of a +X max-face resize, absolute from the base.
        func faceResize(_ base: DesignBoxBounds, to value: Float) -> DesignBoxBounds {
            base.movingFace(axis: 0, isMax: true, to: value, minSize: minSize)
        }
        var s = DesignBoxDragSession()
        let owner = face(0, true), intruder = move()
        var box = unitBox
        // Frame 1: owner claims.
        if let base = s.begin(owner, current: box) { box = faceResize(base, to: 3.0) }
        // Frame 2: an intruder tries to translate — rejected, no write.
        if let base = s.begin(intruder, current: box) { box = base.translated(by: SIMD3<Float>(5, 5, 5)) }
        // Frame 3: owner continues from its ORIGINAL base.
        if let base = s.begin(owner, current: box) { box = faceResize(base, to: 4.0) }

        let expected = faceResize(unitBox, to: 4.0)   // pure owner-only result
        XCTAssertEqual(box, expected, "the intruder's frame left no trace — no ghost box")
    }

    // MARK: - Single-gesture hit-test chooser (handoff 111 — the teleport/ghost fix)

    private func target(_ h: DesignBoxDragSession.HandleID, _ x: CGFloat, _ y: CGFloat)
        -> DesignBoxHitTest.Target {
        DesignBoxHitTest.Target(handle: h, screen: CGPoint(x: x, y: y))
    }

    /// The chooser picks the NEAREST handle to the touch, so an overlapping cluster
    /// resolves to exactly one — the whole point of collapsing to one gesture.
    func testHitTestPicksNearestHandle() {
        let a = target(move(), 100, 100)
        let b = target(face(0, true), 140, 100)
        let picked = DesignBoxHitTest.choose(at: CGPoint(x: 132, y: 100), among: [a, b], radius: 30)
        XCTAssertEqual(picked, face(0, true), "the closer handle (b) wins")
    }

    /// A touch outside every handle's grab radius selects nothing (nil), so the touch
    /// falls through to the camera instead of grabbing a distant handle.
    func testHitTestRejectsTouchOutsideRadius() {
        let a = target(move(), 100, 100)
        XCTAssertNil(DesignBoxHitTest.choose(at: CGPoint(x: 200, y: 200), among: [a], radius: 30))
    }

    /// An EXACT distance tie is broken by `tieBreakRank`, deterministically and
    /// independent of the order candidates are supplied in (the move handle, rank 0,
    /// beats the +x face, rank 2). Both orders must agree.
    func testHitTestTieBreakIsDeterministicAndOrderIndependent() {
        let p = CGPoint(x: 100, y: 100)
        let mv = target(move(), 110, 100)              // both exactly 10 pt away
        let fx = target(face(0, true), 90, 100)
        XCTAssertEqual(DesignBoxHitTest.choose(at: p, among: [mv, fx], radius: 30), move())
        XCTAssertEqual(DesignBoxHitTest.choose(at: p, among: [fx, mv], radius: 30), move(),
                       "the tie resolves the same regardless of candidate order")
    }

    /// A keep-out handle and a design-box handle never collide: distinct targets get
    /// distinct ranks, and the nearest still wins.
    func testHitTestSeparatesKeepOutFromDesignBox() {
        let boxMove = target(move(), 100, 100)
        let koMove = target(move(target: .keepOut(0)), 300, 300)
        XCTAssertEqual(DesignBoxHitTest.choose(at: CGPoint(x: 296, y: 300), among: [boxMove, koMove], radius: 30),
                       move(target: .keepOut(0)))
    }

    /// The canonical candidate builder projects the box's move + 6 faces (and each
    /// keep-out's) in `tieBreakRank` order via the supplied closures — pure, so the
    /// overlay's hit-set is exercised headlessly. An identity projection lets us assert
    /// the count and the leading handle.
    func testCandidateBuilderProducesCanonicalHandleSet() {
        let box = DesignBoxBounds(min: .zero, max: SIMD3<Float>(repeating: 10))
        let ko = DesignBoxBounds(min: SIMD3<Float>(1, 1, 1), max: SIMD3<Float>(3, 3, 3))
        let cands = DesignBoxHandles.candidates(
            box: box, keepOuts: [ko],
            settledWorld: { $0 },                                   // no settle
            project: { CGPoint(x: CGFloat($0.x), y: CGFloat($0.y)) }) // identity xy
        // 7 handles for the box + 7 for the one keep-out.
        XCTAssertEqual(cands.count, 14)
        XCTAssertEqual(cands.first?.handle, move(), "the design-box move handle leads")
        // Every handle is unique (no two share an identity → no accidental overlap).
        XCTAssertEqual(Set(cands.map(\.handle.tieBreakRank)).count, 14)
    }

    // MARK: - Magnetic face detent (device round 3, item 10)

    /// Candidate targets along an axis = part planar faces PERPENDICULAR to that axis (their plane
    /// coordinate) plus the part AABB extents; faces parallel to the axis are ignored, and
    /// coincident targets are de-duplicated.
    func testDetentCandidatesFromFaceGeometryAndAABB() {
        let faces = [
            StepFaceGeometry(kind: .plane, planeNormal: SIMD3(1, 0, 0), planeOrigin: SIMD3(4, 0, 0)),   // ⟂ X at x=4
            StepFaceGeometry(kind: .plane, planeNormal: SIMD3(-1, 0, 0), planeOrigin: SIMD3(-2, 0, 0)), // ⟂ X at x=-2
            StepFaceGeometry(kind: .plane, planeNormal: SIMD3(0, 1, 0), planeOrigin: SIMD3(9, 5, 0)),   // ⟂ Y → ignored for X
            StepFaceGeometry(kind: .cylinder, cylinderRadiusMM: 2, axisPoint: SIMD3(0, 0, 0), axisDir: SIMD3(1, 0, 0)),
        ]
        let cands = DesignBoxDetent.candidates(axis: 0, faces: faces,
                                               aabbMin: SIMD3(-2, -3, -3), aabbMax: SIMD3(6, 3, 3))
        // AABB min (−2, coincident with the −X face → deduped), AABB max (6), and the +X face (4).
        XCTAssertEqual(cands, [-2, 4, 6])
    }

    /// Snap ENTERS within the 1.5 mm threshold; a face farther than that stays free.
    func testDetentSnapEntersWithinThreshold() {
        let cands: [Float] = [0, 10]
        // 1.0 mm away → snaps to 0.
        let a = DesignBoxDetent.resolve(rawCoord: 1.0, candidates: cands, current: nil)
        XCTAssertEqual(a.coord, 0, accuracy: 1e-5); XCTAssertEqual(a.snapped, 0); XCTAssertTrue(a.didSnap)
        // 2.0 mm away (> 1.5) → free, no snap.
        let b = DesignBoxDetent.resolve(rawCoord: 2.0, candidates: cands, current: nil)
        XCTAssertEqual(b.coord, 2.0, accuracy: 1e-5); XCTAssertNil(b.snapped); XCTAssertFalse(b.didSnap)
    }

    /// Hysteresis: once detented, the face HOLDS on the candidate until the raw drag exceeds the
    /// 2× (3.0 mm) release band — then it lets go.
    func testDetentReleaseHysteresis() {
        let cands: [Float] = [0, 10]
        // Held at 0 while within the escape band (2.5 mm ≤ 3.0).
        let held = DesignBoxDetent.resolve(rawCoord: 2.5, candidates: cands, current: 0)
        XCTAssertEqual(held.coord, 0, accuracy: 1e-5); XCTAssertEqual(held.snapped, 0)
        XCTAssertFalse(held.didSnap, "holding is not a fresh snap")
        // Past 3.0 mm → releases (no other candidate near 3.5 → free).
        let freed = DesignBoxDetent.resolve(rawCoord: 3.5, candidates: cands, current: 0)
        XCTAssertEqual(freed.coord, 3.5, accuracy: 1e-5); XCTAssertNil(freed.snapped)
    }

    /// Entering a NEW detent (not the one currently held) reports a fresh snap so the flash/haptic
    /// re-fires on the new target.
    func testDetentSwitchingReportsFreshSnap() {
        let cands: [Float] = [0, 10]
        // Dragged far from 0 (escaped) and within threshold of 10 → snaps to 10, fresh.
        let r = DesignBoxDetent.resolve(rawCoord: 9.4, candidates: cands, current: 0)
        XCTAssertEqual(r.coord, 10, accuracy: 1e-5); XCTAssertEqual(r.snapped, 10); XCTAssertTrue(r.didSnap)
    }

    // MARK: matched-face resolution (device round 3, item 2 — the pulse trigger)

    private static let detentFaces = [
        StepFaceGeometry(kind: .plane, planeNormal: SIMD3(1, 0, 0), planeOrigin: SIMD3(4, 0, 0)),    // id 0: ⟂ X at x=4
        StepFaceGeometry(kind: .plane, planeNormal: SIMD3(-1, 0, 0), planeOrigin: SIMD3(-2, 0, 0)),  // id 1: ⟂ X at x=-2
        StepFaceGeometry(kind: .plane, planeNormal: SIMD3(0, 1, 0), planeOrigin: SIMD3(9, 5, 0)),    // id 2: ⟂ Y (parallel to X drag)
        StepFaceGeometry(kind: .cylinder, cylinderRadiusMM: 2, axisPoint: .zero, axisDir: SIMD3(1, 0, 0)), // id 3: not a plane
    ]

    /// A snap along X to a plane coordinate returns THAT plane's face id (so the viewer pulses it).
    func testMatchedFaceReturnsPerpendicularPlaneFace() {
        XCTAssertEqual(DesignBoxDetent.matchedFace(axis: 0, coord: 4, faces: Self.detentFaces), 0)
        XCTAssertEqual(DesignBoxDetent.matchedFace(axis: 0, coord: -2, faces: Self.detentFaces), 1)
    }

    /// A snap that landed on an AABB extent (no ⟂ plane there) — or to a coord matched only by a
    /// PARALLEL / non-planar face — returns nil, so only the haptic fires (nothing to flash).
    func testMatchedFaceNilWhenNoPerpendicularPlane() {
        // x=9 is where the ⟂-Y plane sits, but it is PARALLEL to the X drag → ignored → nil.
        XCTAssertNil(DesignBoxDetent.matchedFace(axis: 0, coord: 9, faces: Self.detentFaces))
        // A coord far from every ⟂ plane (an AABB-extent snap) → nil.
        XCTAssertNil(DesignBoxDetent.matchedFace(axis: 0, coord: 0, faces: Self.detentFaces))
        // No planar faces at all (an STL part) → nil.
        XCTAssertNil(DesignBoxDetent.matchedFace(axis: 0, coord: 4, faces: []))
    }

    // MARK: face-drag detent PIPELINE (round-4 item 5 — the integration path the gesture runs)

    // An AABB wider than the planes so its extents (±10) are distinct snap targets from the faces.
    private static let detentAABBMin = SIMD3<Float>(-10, -5, -5)
    private static let detentAABBMax = SIMD3<Float>(10, 5, 5)

    private func faceDrag(_ base: DesignBoxBounds, rawTarget: Float, current: Float?)
        -> DesignBoxDetent.FaceDragResult {
        DesignBoxDetent.applyFaceDrag(axis: 0, isMax: true, base: base, rawTarget: rawTarget,
                                      faces: Self.detentFaces, aabbMin: Self.detentAABBMin,
                                      aabbMax: Self.detentAABBMax, current: current, minSize: 0.1)
    }

    /// Drive a full +X face drag through the WHOLE pipeline (candidates → resolve → movingFace →
    /// matchedFace), the exact call `applyBoxDrag` makes — a dead wire would fail here, not just the
    /// isolated math. Frame 1 enters the detent at the part face; frame 2 holds it (hysteresis);
    /// frame 3 escapes it. The box face lands on the snapped coordinate each frame.
    func testFaceDragPipelineSnapsHoldsAndReleases() {
        let base = DesignBoxBounds(min: SIMD3<Float>(-8, -4, -4), max: SIMD3<Float>(0, 4, 4))

        // Frame 1: raw target 3.0 is 1.0 mm from the ⟂-X part face at x=4 → fresh snap.
        let f1 = faceDrag(base, rawTarget: 3.0, current: nil)
        XCTAssertTrue(f1.didSnap, "the drag engages the detent")
        XCTAssertEqual(f1.detent, 4)
        XCTAssertEqual(f1.bounds.max.x, 4, accuracy: 1e-5, "the box face snaps onto the part plane")
        XCTAssertEqual(f1.matchedFace, 0, "the ⟂-X face id is returned so the viewer pulses it")

        // Frame 2: raw target 5.5 (1.5 mm past the detent, inside the 3.0 release band) → held, not fresh.
        let f2 = faceDrag(base, rawTarget: 5.5, current: f1.detent)
        XCTAssertFalse(f2.didSnap, "holding inside the escape band is not a fresh snap (no re-pulse)")
        XCTAssertEqual(f2.detent, 4)
        XCTAssertEqual(f2.bounds.max.x, 4, accuracy: 1e-5, "the face stays magnetised to the plane")
        XCTAssertNil(f2.matchedFace)

        // Frame 3: raw target 8.0 (4.0 mm past the detent, beyond release, no nearby candidate) → free.
        let f3 = faceDrag(base, rawTarget: 8.0, current: f2.detent)
        XCTAssertFalse(f3.didSnap)
        XCTAssertNil(f3.detent, "the detent releases")
        XCTAssertEqual(f3.bounds.max.x, 8.0, accuracy: 1e-5, "the face follows the raw drag once free")
    }

    /// A snap onto a bare AABB extent (no part face there) still fires — `didSnap` true — but
    /// returns no face, so only the haptic ticks (nothing to flash).
    func testFaceDragSnapToAABBExtentHasNoFace() {
        let base = DesignBoxBounds(min: SIMD3<Float>(0, -4, -4), max: SIMD3<Float>(6, 4, 4))
        let f = faceDrag(base, rawTarget: 9.0, current: nil)   // 1.0 mm from the AABB max extent (x=10)
        XCTAssertTrue(f.didSnap, "the AABB extent is a valid detent")
        XCTAssertEqual(f.detent, 10)
        XCTAssertEqual(f.bounds.max.x, 10, accuracy: 1e-5)
        XCTAssertNil(f.matchedFace, "no ⟂ part face at the AABB extent → haptic only, no pulse")
    }
}
