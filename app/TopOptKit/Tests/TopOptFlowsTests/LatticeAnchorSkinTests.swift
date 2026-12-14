// LatticeAnchorSkinTests — release 27 item 3: THE FIXED-FACE SKIN BY DEFAULT (LatticeAnchorSkin.swift; LatticeReview's spec,
// final answers 11-30 13:12Z). On core's STEP cube on Lattice Setup (an Anchor, a Load, a lattice group):
//   · the lattice job (old engine) carries one No-lattice face region per fixed face at D and a face protection at the same
//     depth, and core's own parser (in process, no CLI run) accepts it — the depth tie holds;
//   · D: the fixed cell, the swept / Auto window's top, the largest per-face cell, half an include naming the face;
//   · an include naming the fixed face deeper: the protection is the include's depth, the skin inside it;
//   · off: nothing added; a typed depth: used; Protect on the face: the skin at D like any face (release 29 item 1);
//   · a plain Topology run: the job as before, byte for byte;
//   · an older project (no new keys) gets the skin and re-saves the same bytes;
//   · the new engine's print-file settings carry the skin (Structural at D, Organic at the slab default).
// Every check has its red control: `LatticeAnchorSkin.controlNoSkin` (the rule before).
import XCTest
import TopOptKit
@testable import TopOptFlows

@MainActor
final class LatticeAnchorSkinTests: XCTestCase {

    private static var materialsPath: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/src/materials/materials.json").path }
    private static var rulesPath: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/src/settings/rules.json").path }
    private static var stepCube: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/tests/fixtures/step/cube.step").path }

    private var tempDir: URL!
    override func setUpWithError() throws {
        LatticeAnchorSkin.controlNoSkin = false
        tempDir = FileManager.default.temporaryDirectory.appendingPathComponent("topopt-anchor-skin-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: tempDir, withIntermediateDirectories: true)
    }
    override func tearDownWithError() throws {
        LatticeAnchorSkin.controlNoSkin = false
        if let tempDir { try? FileManager.default.removeItem(at: tempDir) }
    }

    private struct Cube {
        let app: AppModel
        let p: ProjectModel
        let faces: [FaceID]
        let anchor: UUID
        let latticeGroup: UUID
        var anchorFace: FaceID { faces[0] }
    }

    /// The STEP cube on Lattice Setup (Structural): face 0 an Anchor, face 1 a Load, a lattice group latticing face 2 at 4 mm.
    private func cube() throws -> Cube {
        let m = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath, store: ProjectStore(rootDir: tempDir))
        m.loadMaterials()
        m.newTopOpt()
        m.selectMaterial("PLA")
        XCTAssertTrue(m.importFile(atPath: Self.stepCube, displayName: "cube.step"))
        m.continueToWorkspace()
        let p = try XCTUnwrap(m.project)
        let faces = Array(Set(try XCTUnwrap(p.viewerMesh).faceIDs)).sorted()
        XCTAssertEqual(faces.count, 6, "premise: the STEP cube has six B-rep faces")
        p.force.setGravity(direction: SIMD3<Float>(0, -1, 0))
        let a = p.selection.addGroup(); p.selection.addFaces([faces[0]], to: a)
        let l = p.selection.addGroup(); p.selection.addFaces([faces[1]], to: l)
        p.selection.clearActive()
        p.force.sync(groups: p.selection.groups)
        p.force.makeAnchor(a)
        p.force.makeLoad(l); p.force.setWeight(l, kg: 2)
        p.lattice.chooseLatticeType(.structural)
        p.lattice.enabled = true
        let lg = latticeGroup(p, [faces[2]], role: .include, depth: 4)
        XCTAssertTrue(p.usesLatticeList, "premise: a lattice-list project")
        return Cube(app: m, p: p, faces: faces, anchor: a, latticeGroup: lg)
    }

    /// A Protect group on `face` that LEAVES it in its anchor group too, made by the app's own taps (SeveralRolesOnOneFaceTests'
    /// way: a new selection from the free face `free`, `face` joins it, `free` leaves it). Returns the group.
    @discardableResult
    private func protectKeepingTheAnchor(_ p: ProjectModel, _ face: FaceID, via free: FaceID) throws -> UUID {
        func tap(_ f: FaceID) {
            _ = WorkspaceTap.route(faceID: f, loop: [f], selection: &p.selection, force: p.force, hidden: p.groupView.hidden)
            p.force.sync(groups: p.selection.groups)
        }
        tap(free)
        let g = try XCTUnwrap(p.selection.activeGroupID)
        tap(face)
        tap(free)
        p.force.setProtected(g, true)
        p.selection.clearActive()
        XCTAssertEqual(p.selection.groups.first { $0.id == g }?.faces, [face], "premise: the Protect group holds the face")
        XCTAssertEqual(p.selection.groups.filter { $0.faces.contains(face) }.count, 2, "premise: the face is in both groups")
        return g
    }

    @discardableResult
    private func latticeGroup(_ p: ProjectModel, _ faces: [FaceID], role: LatticeGroupRole, depth: Double) -> UUID {
        var list = p.latticeList
        let g = list.addGroup()
        list.addFaces(faces, to: g)
        list.clearActive()
        p.latticeList = list
        p.syncForceGroups()
        p.lattice.groupRoles[g] = role
        p.lattice.groupDepthMM[g] = depth
        return g
    }

    // MARK: reading a job

    private func job(_ req: RunRequest) throws -> (doc: Data, obj: [String: Any]) {
        let doc = try RemoteRun.buildJobJSON(req)
        return (doc, try XCTUnwrap(try JSONSerialization.jsonObject(with: doc) as? [String: Any]))
    }
    private func regions(_ obj: [String: Any]) -> [[String: Any]] {
        ((obj["lattice"] as? [String: Any])?["regions"] as? [[String: Any]]) ?? []
    }
    private func faceRegions(_ obj: [String: Any], face: FaceID) -> [[String: Any]] {
        regions(obj).filter { ($0["kind"] as? String) == "face" && ($0["face_id"] as? Int) == Int(face) }
    }
    /// A region's depth on the wire (its `geometry.depth_mm`).
    private func depth(_ region: [String: Any]?) -> Double {
        (region?["geometry"] as? [String: Any])?["depth_mm"] as? Double ?? 0
    }
    /// face id → protection depth, as core reads them (per-face depths, else the one global depth).
    private func protections(_ obj: [String: Any]) -> [Int: Double] {
        let loads = obj["loads"] as? [String: Any] ?? [:]
        let global = loads["face_protection_depth_mm"] as? Double ?? 0
        if let ids = loads["face_protections"] as? [Int] { return Dictionary(ids.map { ($0, global) }, uniquingKeysWith: { a, _ in a }) }
        var out: [Int: Double] = [:]
        for e in loads["face_protections"] as? [[String: Any]] ?? [] {
            if let f = e["face_id"] as? Int { out[f] = e["depth_mm"] as? Double ?? global }
        }
        return out
    }
    private func sorted(_ doc: Data) throws -> Data {
        try JSONSerialization.data(withJSONObject: try JSONSerialization.jsonObject(with: doc), options: [.sortedKeys])
    }

    // MARK: the old job

    /// ★ One skin per fixed face at D, its protection at D, and core's own parser accepts the job (the depth tie holds).
    func testTheLatticeJobCarriesTheSkinAndItsProtectionAtOneDepth() throws {
        let c = try cube()
        let req = try XCTUnwrap(c.app.makeLatticeRunRequest())
        let spec = try XCTUnwrap(req.lattice, "premise: the request carries the lattice")
        XCTAssertEqual(spec.cellSizeMode, LatticeCellSizeMode.swept.rawValue, "premise: Auto on Structural sends swept")
        let d = c.p.latticeAnchorSkinRule().depthMM(c.anchorFace)
        XCTAssertEqual(d, spec.cellMaxMM, accuracy: 1e-9, "★ D is the top of the job's window (Auto)")
        let (doc, obj) = try job(req)
        let skin = faceRegions(obj, face: c.anchorFace)
        XCTAssertEqual(skin.count, 1, "★ one region on the fixed face")
        XCTAssertEqual(skin.first?["role"] as? String, "exclude", "★ a No-lattice region")
        XCTAssertEqual(depth(skin.first), d, accuracy: 1e-9)
        XCTAssertEqual(protections(obj)[Int(c.anchorFace)] ?? 0, d, accuracy: 1e-9, "★ protected to the same depth")
        XCTAssertNil(TopOptKit.jobSchemaError(doc), "★ core's own parser accepts the job")
        // the Optimize request that carries the lattice says the same
        let opt = try job(try XCTUnwrap(c.app.makeRunRequest())).obj
        XCTAssertEqual(protections(opt)[Int(c.anchorFace)] ?? 0, d, accuracy: 1e-9)
        XCTAssertEqual(faceRegions(opt, face: c.anchorFace).count, 1)
        // RED CONTROL: the rule before — no skin, no protection
        LatticeAnchorSkin.controlNoSkin = true
        let before = try job(try XCTUnwrap(c.app.makeLatticeRunRequest())).obj
        XCTAssertTrue(faceRegions(before, face: c.anchorFace).isEmpty)
        XCTAssertNil(protections(before)[Int(c.anchorFace)])
    }

    /// ★ D: the fixed cell; the swept window's top; the largest per-face cell; at most half an include naming the face.
    func testTheDepthIsTheLargestCellTheRunMayLayThere() throws {
        let c = try cube()
        let p = c.p
        // fixed: the job's cell_mm
        p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 6
        var spec = try XCTUnwrap(p.latticeRunSpec(emission: p.latticeJobRegions()))
        XCTAssertEqual(spec.cellSizeMode, LatticeCellSizeMode.fixed.rawValue)
        XCTAssertEqual(p.latticeAnchorSkinRule().depthMM(c.anchorFace), 6, accuracy: 1e-9, "★ fixed: cellMM")
        // swept: the job's cell_max_mm
        p.lattice.cellSizeMode = .swept; p.lattice.cellMinMM = 3; p.lattice.cellMaxMM = 7
        spec = try XCTUnwrap(p.latticeRunSpec(emission: p.latticeJobRegions()))
        XCTAssertEqual(spec.cellSizeMode, LatticeCellSizeMode.swept.rawValue)
        XCTAssertEqual(spec.cellMaxMM, 7, accuracy: 1e-9, "premise")
        XCTAssertEqual(p.latticeAnchorSkinRule().depthMM(c.anchorFace), 7, accuracy: 1e-9, "★ swept: cellMaxMM")
        // a per-face cell: an include naming the fixed face, 20 mm deep (no cap below 10), with its own cell
        p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 6
        let inc = latticeGroup(p, [c.anchorFace], role: .include, depth: 20)
        let ref = LatticeSelectableRef.face(group: inc, face: c.anchorFace)
        XCTAssertEqual(p.latticeAnchorSkinRule().depthMM(c.anchorFace), 6, accuracy: 1e-9, "control: no per-face cell yet")
        p.lattice.selectableCellMM[ref.key] = 8
        XCTAssertEqual(p.latticeAnchorSkinRule().depthMM(c.anchorFace), 8, accuracy: 1e-9, "★ the include's own cell")
        // the cap: the include 4 mm deep on the face holds the skin to 2 mm
        p.lattice.groupDepthMM[inc] = 4
        XCTAssertEqual(p.latticeAnchorSkinRule().depthMM(c.anchorFace), 2, accuracy: 1e-9, "★ half the include's depth")
        XCTAssertEqual(p.latticeAnchorSkinRule().depthMM(c.faces[3]), 6, accuracy: 1e-9, "a face no include names: the job's cell")
        // several includes naming the face (a lattice group holds a face once, so the regions are stated): the LARGEST of
        // their cells, under half the SHALLOWEST of their depths
        func include(_ key: String, depth: Double, cell: Double) -> LatticeRegionSpec {
            var r = LatticeRegionSpec(role: .include, kind: .face)
            r.rawFaceID = c.anchorFace; r.faceID = Int(c.anchorFace); r.selectableKey = key; r.depthMM = depth
            p.lattice.selectableCellMM[key] = cell
            return r
        }
        let two = LatticeRegionEmission.Result(regions: [include("f:a", depth: 30, cell: 8), include("f:b", depth: 24, cell: 9)],
                                               skippedFaces: 0)
        XCTAssertEqual(p.latticeAnchorSkinRule(main: two).depthMM(c.anchorFace), 9, accuracy: 1e-9, "★ the largest cell")
        let shallow = LatticeRegionEmission.Result(regions: [include("f:a", depth: 30, cell: 8), include("f:b", depth: 6, cell: 9)],
                                                   skippedFaces: 0)
        XCTAssertEqual(p.latticeAnchorSkinRule(main: shallow).depthMM(c.anchorFace), 3, accuracy: 1e-9, "★ half the shallowest")
    }

    /// ★ An include naming the fixed face deeper: the face's protection is the include's depth (core's deepest region); the
    /// skin lies inside it at D. RED CONTROL: protected to D instead, core refuses the job (the tie is real).
    func testAnIncludeNamingTheFixedFaceDeeperIsItsProtection() throws {
        let c = try cube()
        let p = c.p
        p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 6
        latticeGroup(p, [c.anchorFace], role: .include, depth: 10)
        let (doc, obj) = try job(try XCTUnwrap(c.app.makeLatticeRunRequest()))
        let named = faceRegions(obj, face: c.anchorFace)
        XCTAssertEqual(Set(named.compactMap { $0["role"] as? String }), ["include", "exclude"])
        XCTAssertEqual(depth(named.first { ($0["role"] as? String) == "exclude" }), 5, accuracy: 1e-9,
                       "★ the skin: min(cell 6, half of 10)")
        XCTAssertEqual(protections(obj)[Int(c.anchorFace)] ?? 0, 10, accuracy: 1e-9, "★ the protection: the include's 10 mm")
        XCTAssertNil(TopOptKit.jobSchemaError(doc), "★ core accepts it")
        // Start from − : core moves every include out of `regions` before its tie, so the skin is the deepest it keeps
        if TopOptKit.latticeWholePartWired {
            p.lattice.wholePart = true
            let (wdoc, wobj) = try job(try XCTUnwrap(c.app.makeLatticeRunRequest()))
            XCTAssertEqual(protections(wobj)[Int(c.anchorFace)] ?? 0, 5, accuracy: 1e-9, "★ Start from −: the skin's 5 mm")
            XCTAssertNil(TopOptKit.jobSchemaError(wdoc), "★ core accepts it under Start from − too")
            p.lattice.wholePart = false
        }
        // RED CONTROL: the same job with the face protected at the skin's depth
        var bad = obj
        var loads = try XCTUnwrap(bad["loads"] as? [String: Any])
        var entries = try XCTUnwrap(loads["face_protections"] as? [[String: Any]], "per-face entries (10 mm is not the global depth)")
        for i in entries.indices where (entries[i]["face_id"] as? Int) == Int(c.anchorFace) { entries[i]["depth_mm"] = 5.0 }
        loads["face_protections"] = entries
        bad["loads"] = loads
        XCTAssertNotNil(TopOptKit.jobSchemaError(try JSONSerialization.data(withJSONObject: bad)),
                        "control: a protection shallower than its deepest region is refused")
    }

    /// ★ Off for the group: nothing added (the job of the rule before); a typed depth: used; Protect on the face: the skin at D.
    /// ★ RE-PINNED by release 29 item 1 (LatticeReview's spec, approved 12-01: the Lattice stage reads only Topology's loads
    /// and anchors): Protect on the fixed face no longer takes the skin off it — it is skinned at D, protected at D, and the
    /// checked job carries no Protect keep and no Protect depth.
    func testOffTypedAndProtect() throws {
        let c = try cube()
        let p = c.p
        p.setLatticeAnchorSkin(c.anchor, on: false)
        XCTAssertTrue(p.latticeAnchorSkinFaces().isEmpty)
        let off = try sorted(try RemoteRun.buildJobJSON(try XCTUnwrap(c.app.makeLatticeRunRequest())))
        LatticeAnchorSkin.controlNoSkin = true
        let before = try sorted(try RemoteRun.buildJobJSON(try XCTUnwrap(c.app.makeLatticeRunRequest())))
        LatticeAnchorSkin.controlNoSkin = false
        XCTAssertEqual(off, before, "★ off: the job is the one with no skin at all")
        p.setLatticeAnchorSkin(c.anchor, on: true)
        // typed
        p.setLatticeAnchorSkinDepthMM(c.anchor, mm: 7.5)
        XCTAssertEqual(p.lattice.anchorSkinDepthMM[c.anchor], 7.5)
        var obj = try job(try XCTUnwrap(c.app.makeLatticeRunRequest())).obj
        XCTAssertEqual(depth(faceRegions(obj, face: c.anchorFace).first), 7.5, accuracy: 1e-9, "★ typed")
        XCTAssertEqual(protections(obj)[Int(c.anchorFace)] ?? 0, 7.5, accuracy: 1e-9)
        XCTAssertEqual(p.latticeAnchorSkinDepthMM(group: c.anchor), 7.5, accuracy: 1e-9, "the row shows it")
        p.setLatticeAnchorSkinDepthMM(c.anchor, mm: nil)
        XCTAssertTrue(p.lattice.anchorSkinDepthMM.isEmpty, "cleared: back to the default")
        // Protect on the fixed face: the skin at D, as on any fixed face (release 29 item 1)
        let d = p.latticeAnchorSkinRule().depthMM(c.anchorFace)
        try protectKeepingTheAnchor(p, c.anchorFace, via: c.faces[5])
        XCTAssertTrue(p.force.kind(for: c.anchor).isAnchor, "premise: the anchor keeps its face")
        p.force.faceProtectDepthMM = 3
        XCTAssertEqual(p.latticeAnchorSkinFaces().map(\.face), [c.anchorFace], "★ the face Protect holds is skinned")
        let (doc, o) = try job(try XCTUnwrap(c.app.makeLatticeRunRequest()))
        obj = o
        XCTAssertEqual(protections(obj)[Int(c.anchorFace)] ?? 0, d, accuracy: 1e-9, "★ protected at D, not Protect's 3 mm")
        XCTAssertEqual(faceRegions(obj, face: c.anchorFace).count, 1, "★ one region: the skin, no Protect keep")
        XCTAssertEqual(depth(faceRegions(obj, face: c.anchorFace).first), d, accuracy: 1e-9, "★ the skin at D")
        XCTAssertTrue(c.p.latticeJobRegions().regions.contains { $0.selectableKey == LatticeAnchorSkin.key(c.anchorFace) })
        XCTAssertNil(TopOptKit.jobSchemaError(doc))
    }

    /// ★ #362's review 1: an Anchor group switched off in Lattice Setup (left out of the run's holds) gets no skin, in
    /// either engine. CONTROL: switched back on, it has one.
    func testAnAnchorLeftOutOfTheRunGetsNoSkin() throws {
        let c = try cube()
        let p = c.p
        p.lattice.topologyExcluded.insert(c.anchor)
        XCTAssertEqual(p.latticeLeftOutGroups, [c.anchor], "premise: left out of the run")
        XCTAssertTrue(p.latticeAnchorSkinFaces().isEmpty, "★ no skin")
        XCTAssertFalse(p.latticeJobRegions().regions.contains { $0.selectableKey == LatticeAnchorSkin.key(c.anchorFace) })
        XCTAssertFalse(LatticeLayoutPreview.settings(p).protect.contains { $0.faces.contains(Int32(c.anchorFace)) },
                       "★ none in the print file either")
        p.lattice.topologyExcluded.remove(c.anchor)
        XCTAssertEqual(p.latticeAnchorSkinFaces().map(\.face), [c.anchorFace], "control: back in the run, back the skin")
    }

    /// ★ #362's review 2: an Anchor on an Edit faces piece is skinned in BOTH engines — the old job's clipped prisms under
    /// the piece's key and a {"region_id"} protection at their depth (core's own parser accepts the job), the print file's
    /// Protect skin over that piece, at the same depth.
    func testAnAnchoredPieceIsSkinnedInBothEngines() throws {
        let c = try cube()
        let p = c.p
        p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 3
        let mesh = try XCTUnwrap(p.viewerMesh)
        let n = try XCTUnwrap(mesh.faceGeometry(Int32(c.anchorFace))).planeNormal
        let mid = SIMD3<Double>((mesh.bounds.min + mesh.bounds.max) / 2)
        var m = p.faceRegions
        let whole = m.union(faces: [c.anchorFace], named: "Fixed face")
        let pieces = m.splitManual(whole, point: mid, normal: abs(n.x) > 0.5 ? SIMD3(0, 1, 0) : SIMD3(1, 0, 0))
        XCTAssertEqual(pieces.count, 2, "premise: the fixed face cut in two")
        p.faceRegions = m
        p.selection.setRegions([pieces[0]], for: c.anchor)
        p.selection.removeFaces([c.anchorFace], from: c.anchor)
        XCTAssertEqual(p.selection.groups.first { $0.id == c.anchor }?.regionIDs, [pieces[0]], "premise: the anchor holds the piece")
        let plan = p.latticeAnchorSkinPlan()
        XCTAssertTrue(plan.faces.isEmpty, "premise: the anchor holds a piece, not the face")
        XCTAssertEqual(plan.pieces.map(\.region), [pieces[0]])
        XCTAssertEqual(plan.pieces.first?.depthMM ?? 0, 3, accuracy: 1e-9, "the piece's D: the job's cell")
        // the old job: clipped prisms under the piece's key, a region protection at their depth, core accepts
        let prisms = p.latticeJobRegions().regions.filter { $0.selectableKey == LatticeAnchorSkin.key(region: pieces[0]) }
        XCTAssertFalse(prisms.isEmpty, "★ the old job lays the piece's skin")
        XCTAssertTrue(prisms.allSatisfy { $0.role == .exclude && $0.sectorPiece && abs($0.depthMM - 3) < 1e-9 })
        let (doc, obj) = try job(try XCTUnwrap(c.app.makeLatticeRunRequest()))
        let entries = (obj["loads"] as? [String: Any])?["face_protections"] as? [[String: Any]] ?? []
        let held = entries.first { ($0["region_id"] as? Int) == Int(pieces[0]) }
        XCTAssertEqual(held?["depth_mm"] as? Double ?? 0, 3, accuracy: 1e-9, "★ protected by its region id at the skin's depth")
        XCTAssertNil(TopOptKit.jobSchemaError(doc), "★ core's own parser accepts the job")
        // the new engine: the same piece, the same depth
        let skin = LatticeLayoutPreview.settings(p).protect.filter { !$0.pieces.isEmpty }
        XCTAssertEqual(skin.count, 1, "★ the print file skins the piece")
        XCTAssertEqual(skin.first?.depthMM ?? 0, 3, accuracy: 1e-9, "★ at the old job's depth")
        // CONTROL: off, neither engine skins it
        p.setLatticeAnchorSkin(c.anchor, on: false)
        XCTAssertTrue(p.latticeAnchorSkinPlan().pieces.isEmpty)
        XCTAssertFalse(LatticeLayoutPreview.settings(p).protect.contains { !$0.pieces.isEmpty })
    }

    /// ★ LatticeReview's ruling (#362 11-30): an Anchor's piece that a Protect group ALSO holds gets the plain piece skin at
    /// D in both engines (no Protect keep holds lattice out of a piece; it was skipped before), and core's own parser accepts
    /// the job. Protect's region protection never names a piece another Topology group holds (`surfaceEffectiveRegions`'
    /// one claim, ProjectModel), so the piece is protected once — by the skin, at D — never twice.
    /// ★ RE-PINNED by release 29 item 1 (LatticeReview's spec, approved 12-01): his Protect depth deeper than D no longer
    /// deepens the piece's skin (LatticeReview 11-30 14:41Z's max(D, Protect depth) went with Protect) — it stays at D.
    /// CONTROL: the anchor's skin off — no piece skin in either engine.
    func testAnAnchoredPieceProtectAlsoHoldsIsSkinnedAndKeepsItsProtection() throws {
        let c = try cube()
        let p = c.p
        p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 3
        let mesh = try XCTUnwrap(p.viewerMesh)
        let n = try XCTUnwrap(mesh.faceGeometry(Int32(c.anchorFace))).planeNormal
        let mid = SIMD3<Double>((mesh.bounds.min + mesh.bounds.max) / 2)
        var m = p.faceRegions
        let whole = m.union(faces: [c.anchorFace], named: "Fixed face")
        let pieces = m.splitManual(whole, point: mid, normal: abs(n.x) > 0.5 ? SIMD3(0, 1, 0) : SIMD3(1, 0, 0))
        XCTAssertEqual(pieces.count, 2, "premise: the fixed face cut in two")
        p.faceRegions = m
        p.selection.setRegions([pieces[0]], for: c.anchor)
        p.selection.removeFaces([c.anchorFace], from: c.anchor)
        // a Protect group on the SAME piece (setRegions never takes it from the anchor)
        let pg = p.selection.addGroup(); p.selection.addFaces([c.faces[5]], to: pg)
        p.selection.setRegions([pieces[0]], for: pg)
        p.selection.removeFaces([c.faces[5]], from: pg)
        p.selection.clearActive()
        p.force.sync(groups: p.selection.groups)
        p.force.setProtected(pg, true)
        p.force.faceProtectDepthMM = 2.5
        XCTAssertEqual(Set(p.selection.groups.filter { $0.regionIDs.contains(pieces[0]) }.map(\.id)), [c.anchor, pg],
                       "premise: the piece is in both groups")
        func protections(_ obj: [String: Any]) -> [Int: [Double]] {
            var out: [Int: [Double]] = [:]
            for e in (obj["loads"] as? [String: Any])?["face_protections"] as? [[String: Any]] ?? [] {
                if let r = e["region_id"] as? Int { out[r, default: []].append(e["depth_mm"] as? Double ?? 0) }
            }
            return out
        }
        XCTAssertFalse(p.faceProtectionSpecs().regionIDs.contains(pieces[0]),
                       "premise: Protect's region protection steps aside for a piece the anchor also holds")
        XCTAssertEqual(p.latticeAnchorSkinPlan().pieces.map(\.region), [pieces[0]], "★ the plan skins the piece")
        let prisms = p.latticeJobRegions().regions.filter { $0.selectableKey == LatticeAnchorSkin.key(region: pieces[0]) }
        XCTAssertFalse(prisms.isEmpty, "★ the old job lays the piece's skin")
        XCTAssertTrue(prisms.allSatisfy { $0.role == .exclude && $0.sectorPiece && abs($0.depthMM - 3) < 1e-9 }, "★ at D")
        let (doc, obj) = try job(try XCTUnwrap(c.app.makeLatticeRunRequest()))
        XCTAssertEqual(protections(obj)[Int(pieces[0])], [3], "★ one protection for the piece, at D, never two")
        XCTAssertNil(TopOptKit.jobSchemaError(doc), "★ core's own parser accepts the job")
        let skin = LatticeLayoutPreview.settings(p).protect.filter { !$0.pieces.isEmpty }
        XCTAssertEqual(skin.count, 1, "★ the print file skins the piece")
        XCTAssertEqual(skin.first?.depthMM ?? 0, 3, accuracy: 1e-9, "★ at the old job's D")
        // ★ release 29 item 1: his Protect depth DEEPER than D moves nothing — the piece's skin stays at D in both engines
        p.force.faceProtectDepthMM = 4.5
        let deep = p.latticeJobRegions().regions.filter { $0.selectableKey == LatticeAnchorSkin.key(region: pieces[0]) }
        XCTAssertTrue(!deep.isEmpty && deep.allSatisfy { abs($0.depthMM - 3) < 1e-9 }, "★ the old job's piece skin still at D")
        let (deepDoc, deepObj) = try job(try XCTUnwrap(c.app.makeLatticeRunRequest()))
        XCTAssertEqual(protections(deepObj)[Int(pieces[0])], [3], "★ its protection at D")
        XCTAssertNil(TopOptKit.jobSchemaError(deepDoc), "★ core's own parser accepts it")
        XCTAssertEqual(LatticeLayoutPreview.settings(p).protect.first { !$0.pieces.isEmpty }?.depthMM ?? 0, 3,
                       accuracy: 1e-9, "★ the print file's piece skin at D")
        p.force.faceProtectDepthMM = 2.5
        // CONTROL: the anchor's skin off — no piece skin in either engine
        p.setLatticeAnchorSkin(c.anchor, on: false)
        XCTAssertFalse(p.latticeJobRegions().regions.contains { $0.selectableKey == LatticeAnchorSkin.key(region: pieces[0]) })
        XCTAssertFalse(LatticeLayoutPreview.settings(p).protect.contains { !$0.pieces.isEmpty })
    }

    /// ★ #362's review 3: an ANCHOR face Protect also holds is solid in the print file at the depth the old job holds it to.
    /// A non-anchor Protect face gets none here.
    /// ★ RE-PINNED by release 29 item 1 (LatticeReview's spec, approved 12-01): that depth is now the skin's D in both engines
    /// (it was his Protect depth, Protect's keep in the old job) — Topology's Protect reaches neither job.
    func testAProtectedAnchorFaceIsSolidInThePrintFileAtTheCheckedDepth() throws {
        let c = try cube()
        let p = c.p
        try protectKeepingTheAnchor(p, c.anchorFace, via: c.faces[5])
        // CONTROL: Protect on a face no anchor holds
        let other = p.selection.addGroup(); p.selection.addFaces([c.faces[3]], to: other); p.selection.clearActive()
        p.force.sync(groups: p.selection.groups)
        p.force.setProtected(other, true)
        XCTAssertEqual(p.latticeAnchorSkinGroups.first?.faces, [c.anchorFace], "premise: the anchor keeps its face")
        p.force.faceProtectDepthMM = 3
        let d = p.latticeAnchorSkinRule().depthMM(c.anchorFace)
        XCTAssertNotEqual(d, 3, accuracy: 1e-9, "premise: D is not his Protect depth")
        XCTAssertEqual(p.latticeAnchorSkinFaces().map(\.face), [c.anchorFace], "★ the face is the skin's in the old job")
        let obj = try job(try XCTUnwrap(c.app.makeLatticeRunRequest())).obj
        let oldDepth = try XCTUnwrap(protections(obj)[Int(c.anchorFace)], "the checked job holds the bolted face")
        XCTAssertEqual(oldDepth, d, accuracy: 1e-9, "★ the checked job holds it at D")
        let s = LatticeLayoutPreview.settings(p)
        let skin = s.protect.filter { $0.faces.contains(Int32(c.anchorFace)) }
        XCTAssertEqual(skin.count, 1, "★ the print file holds the bolted face solid")
        XCTAssertEqual(skin.first?.depthMM ?? 0, oldDepth, accuracy: 1e-9, "★ at the depth the checked job holds it to")
        XCTAssertFalse(s.protect.contains { $0.faces.contains(Int32(c.faces[3])) }, "★ a non-anchor Protect face: not here")
    }

    /// ★ A plain Topology run: no skin protection, the job byte for byte the one with no skin at all.
    func testAPlainTopologyRunIsUnchanged() throws {
        let c = try cube()
        let req = try XCTUnwrap(c.app.makeRunRequest(lattice: false))
        XCTAssertNil(req.lattice, "premise: no lattice block")
        XCTAssertFalse(req.faceProtections.contains(Int(c.anchorFace)), "★ no skin protection")
        let with = try sorted(try RemoteRun.buildJobJSON(req))
        LatticeAnchorSkin.controlNoSkin = true
        let without = try sorted(try RemoteRun.buildJobJSON(try XCTUnwrap(c.app.makeRunRequest(lattice: false))))
        XCTAssertEqual(with, without, "★ the Topology job is unchanged")
        // control: the lattice job DOES differ, so the comparison is not vacuous
        let latWithout = try sorted(try RemoteRun.buildJobJSON(try XCTUnwrap(c.app.makeLatticeRunRequest())))
        LatticeAnchorSkin.controlNoSkin = false
        let latWith = try sorted(try RemoteRun.buildJobJSON(try XCTUnwrap(c.app.makeLatticeRunRequest())))
        XCTAssertNotEqual(latWith, latWithout, "control: the lattice job carries the skin")
    }

    /// ★ An older project (no new keys) decodes with the default skin; with no deviation it re-saves the same bytes; a
    /// deviation is stored, and taking it back stores nothing again.
    func testAnOlderProjectGetsTheSkinAndSavesTheSameBytes() throws {
        let c = try cube()
        let p = c.p
        let enc = JSONEncoder(); enc.outputFormatting = [.sortedKeys]
        let saved = try enc.encode(p.lattice)
        let text = String(decoding: saved, as: UTF8.self)
        XCTAssertFalse(text.contains("anchorSkin"), "★ nothing stored while nothing changed")
        let reopened = try JSONDecoder().decode(LatticeSettings.self, from: saved)
        XCTAssertTrue(reopened.anchorSkinOff.isEmpty && reopened.anchorSkinDepthMM.isEmpty)
        p.lattice = reopened
        XCTAssertEqual(p.latticeAnchorSkinFaces().map(\.face), [c.anchorFace], "★ the older project gets the skin")
        XCTAssertEqual(try enc.encode(p.lattice), saved, "★ re-saved: the same bytes")
        // deviations round-trip, and taking them back saves the old bytes
        p.setLatticeAnchorSkin(c.anchor, on: false)
        p.setLatticeAnchorSkinDepthMM(c.anchor, mm: 6.5)
        let dev = try enc.encode(p.lattice)
        let back = try JSONDecoder().decode(LatticeSettings.self, from: dev)
        XCTAssertEqual(back.anchorSkinOff, [c.anchor])
        XCTAssertEqual(back.anchorSkinDepthMM, [c.anchor: 6.5])
        p.setLatticeAnchorSkin(c.anchor, on: true)
        p.setLatticeAnchorSkinDepthMM(c.anchor, mm: nil)
        XCTAssertEqual(try enc.encode(p.lattice), saved, "★ back to the default: the old bytes")
    }

    /// ★ The new engine's print-file settings carry the skin: Structural at the old job's D, Organic at the slab default.
    func testTheNewEnginesSettingsCarryTheSkin() throws {
        let c = try cube()
        let p = c.p
        let d = p.latticeAnchorSkinRule().depthMM(c.anchorFace)
        var s = LatticeLayoutPreview.settings(p)
        let skin = s.protect.filter { $0.faces.contains(Int32(c.anchorFace)) }
        XCTAssertEqual(skin.count, 1, "★ Structural: a Protect skin over the fixed face")
        XCTAssertEqual(skin.first?.depthMM ?? 0, d, accuracy: 1e-9, "★ at the old job's D")
        let doc = try LatticeFileJob.build(s, modelName: "cube.step")
        let layout = try XCTUnwrap((try JSONSerialization.jsonObject(with: doc) as? [String: Any])?["layout"] as? [String: Any])
        XCTAssertTrue((layout["protect_faces"] as? [Int] ?? []).contains(Int(c.anchorFace)), "★ in the print file's job")
        // off: none
        p.setLatticeAnchorSkin(c.anchor, on: false)
        XCTAssertFalse(LatticeLayoutPreview.settings(p).protect.contains { $0.faces.contains(Int32(c.anchorFace)) })
        p.setLatticeAnchorSkin(c.anchor, on: true)
        // Organic: at the slab default, and the old job carries none
        p.lattice.algorithm = "organic"
        XCTAssertTrue(p.lattice.isOrganic, "premise")
        s = LatticeLayoutPreview.settings(p)
        let organic = s.protect.filter { $0.faces.contains(Int32(c.anchorFace)) }
        XCTAssertEqual(organic.count, 1, "★ Organic: a Protect skin over the fixed face")
        XCTAssertEqual(organic.first?.depthMM ?? 0, p.lattice.paintDepthMM, accuracy: 1e-9, "★ at paintDepthMM")
        XCTAssertEqual(p.lattice.paintDepthMM, 4, "the default")
        XCTAssertFalse(p.latticeJobRegions().regions.contains { $0.selectableKey == LatticeAnchorSkin.key(c.anchorFace) },
                       "★ Organic: the new engine only")
        // RED CONTROL: the rule before
        LatticeAnchorSkin.controlNoSkin = true
        XCTAssertFalse(LatticeLayoutPreview.settings(p).protect.contains { $0.faces.contains(Int32(c.anchorFace)) })
    }
}

#if canImport(AppKit) && canImport(MetalKit)
/// ★ The line on Lattice Setup: under each Anchor group in the Topology panel, "Solid skin" with its (i), its depth while on and
/// its switch — each a 44 pt target inside the window; the switch's real click stores OFF and the depth goes.
@MainActor
final class LatticeAnchorSkinHostedTests: XCTestCase {
    func testEachAnchorGroupHasItsSolidSkinLine() throws {
        let (h, p, _) = try ParityTopologyShots.pad(AppBuildHost.landscape13, test: self)
        p.lattice.clearLatticeType()
        p.lattice.chooseLatticeType(.structural)
        try h.pickFromMenu("capsuleMenu", "Structural", what: "the stage menu")
        h.pump(1)
        p.lattice.enabled = true
        h.pump(1)
        try h.tap("latticeTopologyPanelHeader", "Topology's header", settle: 1)
        let anchor = try XCTUnwrap(p.latticeAnchorSkinGroups.first, "premise: the pad has an Anchor")
        if p.force.hasScenarios, let s = p.force.scenarioList.first(where: { p.force.group(anchor.id, isIn: $0.id) }) {
            try h.tap("latticeTopoFolder-\(s.id.uuidString)", "its scenario's folder", settle: 1)
        }
        let key = "latticeAnchorSkin-\(anchor.id.uuidString)"
        h.scrollIntoPanel(key, panel: "latticeTopologyPanel")
        let line = try h.onScreen(key, "★ its Solid skin line")
        XCTAssertGreaterThanOrEqual(line.height, 44 - 0.5, "★ a full row")
        try h.probe(key + "-switch", "★ its switch")
        try h.probe(key + "-info", "★ its (i)")
        _ = try h.onScreen("numberField-\(key)-depth", "★ its depth, while on")
        XCTAssertLessThanOrEqual(LatticeAnchorSkinCopy.title.split(separator: " ").count, 5, "a caption of five words or fewer")
        try h.tap(key + "-switch", "★ the switch", settle: 1)
        XCTAssertEqual(p.lattice.anchorSkinOff, [anchor.id], "★ off is stored")
        XCTAssertNil(h.frames.all["numberField-\(key)-depth"], "★ off: no depth")
    }
}
#endif
