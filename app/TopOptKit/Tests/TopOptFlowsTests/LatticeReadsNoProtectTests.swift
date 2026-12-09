// LatticeReadsNoProtectTests — release 29 item 1: THE LATTICE STAGE READS ONLY TOPOLOGY'S LOADS AND ANCHORS (LatticeReview's
// spec, approved by the reviewer as written 12-01 08:12Z). On core's STEP cube on Lattice Setup (an Anchor, a Load, a lattice
// group latticing face 2), with Topology's Protect on the fixed face, on a face no lattice group names, on the latticed face
// and on Edit faces pieces:
//   M1 · the checked job (lattice_part) and the print file's job are the same bytes with Protect and without — Structural,
//        Organic Traced and Organic Grown, whole faces and pieces; Topology's own request does change (the control: the
//        Protect was really on);
//   M2 · the plain Topology request is release 28's (4ce123c2) byte for byte, pinned — all three engines;
//   M3 · a Protect + Anchor face or piece whose Protect is deeper than D is skinned at D — Structural, Traced and Grown;
//   M4 · a face Topology protects takes a lattice role and shows like any other face; the Lattice list's own roles read no
//        Protect (an older project keeps the lattice its run had); Flexible keeps today's reading (not in this item);
//   M5 · a made part (core's own lattice run, in process): an include at X on the fixed face, its skin at D, Protect deeper —
//        solid within D, lattice between D and X.
import XCTest
import TopOptKit
@testable import TopOptFlows

@MainActor
final class LatticeReadsNoProtectTests: XCTestCase {

    private static var materialsPath: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/src/materials/materials.json").path }
    private static var rulesPath: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/src/settings/rules.json").path }
    private static var stepCube: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/tests/fixtures/step/cube.step").path }

    private var tempDir: URL!
    override func setUpWithError() throws {
        LatticeAnchorSkin.controlNoSkin = false
        tempDir = FileManager.default.temporaryDirectory.appendingPathComponent("topopt-no-protect-\(UUID().uuidString)", isDirectory: true)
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
        let load: UUID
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
        return Cube(app: m, p: p, faces: faces, anchor: a, load: l, latticeGroup: lg)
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

    /// A Protect group on `face` that LEAVES it in its anchor group too, made by the app's own taps (SeveralRolesOnOneFaceTests'
    /// way: a new selection from the free face `free`, `face` joins it, `free` leaves it).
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

    /// A Protect group holding Edit faces piece `piece` alone (seeded from the free face `free`, which leaves it again).
    @discardableResult
    private func protectPiece(_ p: ProjectModel, _ piece: RegionID, via free: FaceID) -> UUID {
        let g = p.selection.addGroup(); p.selection.addFaces([free], to: g)
        p.selection.setRegions([piece], for: g)
        p.selection.removeFaces([free], from: g)
        p.selection.clearActive()
        p.force.sync(groups: p.selection.groups)
        p.force.setProtected(g, true)
        return g
    }

    /// `face` cut in two through the cube's centre: its two pieces.
    private func split(_ p: ProjectModel, _ face: FaceID, named: String) throws -> [RegionID] {
        let mesh = try XCTUnwrap(p.viewerMesh)
        let n = try XCTUnwrap(mesh.faceGeometry(Int32(face))).planeNormal
        let mid = SIMD3<Double>((mesh.bounds.min + mesh.bounds.max) / 2)
        var m = p.faceRegions
        let whole = m.union(faces: [face], named: named)
        let pieces = m.splitManual(whole, point: mid, normal: abs(n.x) > 0.5 ? SIMD3(0, 1, 0) : SIMD3(1, 0, 0))
        XCTAssertEqual(pieces.count, 2, "premise: \(named) cut in two")
        p.faceRegions = m
        return pieces
    }

    /// Topology's Protect on WHOLE faces: the fixed face (kept in its Anchor), a face no lattice group names (3) and the
    /// lattice group's own face (2). Returns the Protect groups.
    private func protectWholeFaces(_ c: Cube) throws -> [UUID] {
        let p = c.p
        let held = try protectKeepingTheAnchor(p, c.anchorFace, via: c.faces[5])
        let free = p.selection.addGroup(); p.selection.addFaces([c.faces[3], c.faces[2]], to: free); p.selection.clearActive()
        p.force.sync(groups: p.selection.groups)
        p.force.setProtected(free, true)
        return [held, free]
    }

    /// Topology's Protect on PIECES: the Anchor holds one piece of the fixed face and a Protect group the same piece; another
    /// Protect group holds a piece of face 3 (no anchor). Returns the Protect groups and the anchor's piece.
    private func protectPieces(_ c: Cube) throws -> (groups: [UUID], piece: RegionID) {
        let p = c.p
        let fixed = try split(p, c.anchorFace, named: "Fixed face")
        p.selection.setRegions([fixed[0]], for: c.anchor)
        p.selection.removeFaces([c.anchorFace], from: c.anchor)
        XCTAssertEqual(p.selection.groups.first { $0.id == c.anchor }?.regionIDs, [fixed[0]], "premise: the anchor holds the piece")
        let side = try split(p, c.faces[3], named: "Side")
        let a = protectPiece(p, fixed[0], via: c.faces[5])
        let b = protectPiece(p, side[0], via: c.faces[5])
        XCTAssertEqual(Set(p.selection.groups.filter { $0.regionIDs.contains(fixed[0]) }.map(\.id)), [c.anchor, a],
                       "premise: the fixed piece is in the Anchor and in a Protect group")
        return ([a, b], fixed[0])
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
    /// region id → its protection depths.
    private func regionProtections(_ obj: [String: Any]) -> [Int: [Double]] {
        var out: [Int: [Double]] = [:]
        for e in (obj["loads"] as? [String: Any])?["face_protections"] as? [[String: Any]] ?? [] {
            if let r = e["region_id"] as? Int { out[r, default: []].append(e["depth_mm"] as? Double ?? 0) }
        }
        return out
    }
    private func sorted(_ doc: Data) throws -> Data {
        try JSONSerialization.data(withJSONObject: try JSONSerialization.jsonObject(with: doc), options: [.sortedKeys])
    }
    /// The Lattice stage's two jobs: the checked job (its request and its document) and the print file's job.
    private func latticeJobs(_ c: Cube) throws -> (request: RunRequest, checked: Data, raw: Data, file: Data) {
        let req = try XCTUnwrap(c.app.makeLatticeRunRequest())
        let raw = try RemoteRun.buildJobJSON(req)
        let file = try LatticeFileJob.build(LatticeLayoutPreview.settings(c.p), modelName: "cube.step",
                                            strengthJob: LatticeFileJob.strengthJobName)
        return (req, try sorted(raw), raw, file)
    }
    /// Topology's own plain request (no lattice block), as core reads it.
    private func plainTopology(_ c: Cube) throws -> Data {
        let req = try XCTUnwrap(c.app.makeRunRequest(lattice: false))
        XCTAssertNil(req.lattice, "premise: no lattice block")
        return try sorted(try RemoteRun.buildJobJSON(req))
    }
    /// FNV-1a 64 over the bytes: the pin's own hash (no dependency, the same on every machine).
    private func fnv(_ d: Data) -> UInt64 {
        var h: UInt64 = 0xcbf2_9ce4_8422_2325
        for b in d { h ^= UInt64(b); h = h &* 0x0000_0100_0000_01b3 }
        return h
    }

    /// The engines every test covers (his standing rule: Organic BOTH Grown and Traced).
    private enum Engine: String, CaseIterable { case structural = "Structural", traced = "Organic Traced", grown = "Organic Grown" }
    private func set(_ e: Engine, on p: ProjectModel) {
        guard e != .structural else { return }
        p.lattice.algorithm = "organic"
        p.lattice.organicGrowth = e == .grown
        XCTAssertTrue(p.lattice.isOrganic, "premise: \(e.rawValue)")
    }
    /// Whether a job grows: `organic_growth` in its grading block (`gradingDictionary`, written only with a layer height).
    private func grows(_ doc: Data) -> Bool {
        let obj = (try? JSONSerialization.jsonObject(with: doc)) as? [String: Any]
        return ["grading", "lattice"].contains { ((obj?[$0] as? [String: Any])?["organic_growth"] as? Bool) == true }
    }
    /// The job's organic grading keys, for a premise's message.
    private func organicKeys(_ doc: Data) -> String {
        let obj = (try? JSONSerialization.jsonObject(with: doc)) as? [String: Any]
        let g = obj?["grading"] as? [String: Any] ?? [:]
        return g.keys.filter { $0.hasPrefix("organic") || $0 == "algorithm" }.sorted().map { "\($0)=\(g[$0] ?? "")" }.joined(separator: " ")
    }

    // MARK: M1 — the checked job and the print file read no Protect

    /// ★ M1: the checked job's request (and its document) and the print file's job are the same bytes with Topology's Protect
    /// and with it removed — Structural, Organic Traced and Organic Grown, whole faces and pieces. Core's own parser accepts
    /// the checked job. CONTROL: Topology's own plain request does change (the Protect was really on, and Topology still reads
    /// it).
    func testTheCheckedJobAndThePrintFileAreTheSameWithProtectAndWithout() throws {
        for engine in Engine.allCases {
            let organic = engine != .structural
            for pieces in [false, true] {
                let what = "\(engine.rawValue), \(pieces ? "pieces" : "whole faces")"
                let c = try cube()
                let p = c.p
                p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 3
                set(engine, on: p)
                let groups: [UUID]
                if pieces {
                    let made = try protectPieces(c)
                    groups = made.groups
                    XCTAssertEqual(p.latticeAnchorSkinPlan().pieces.map(\.region), [made.piece],
                                   "premise (\(what)): the fixed piece Protect holds is skinned")
                } else {
                    groups = try protectWholeFaces(c)
                    XCTAssertEqual(p.latticeAnchorSkinFaces().map(\.face), [c.anchorFace],
                                   "premise (\(what)): the fixed face Protect holds is skinned")
                }
                p.force.faceProtectDepthMM = 9
                XCTAssertEqual(groups.filter { p.force.isProtected($0) }.count, groups.count, "premise: Protect is on")
                let with = try latticeJobs(c)
                XCTAssertEqual(grows(with.raw), engine == .grown,
                               "premise (\(what)): the checked job runs this engine — grading: \(organicKeys(with.raw))")
                let topoWith = try plainTopology(c)
                if !organic { XCTAssertNil(TopOptKit.jobSchemaError(with.raw), "★ \(what): core's own parser accepts the checked job") }
                for g in groups { p.force.setProtected(g, false) }
                let without = try latticeJobs(c)
                XCTAssertEqual(with.request, without.request, "★ \(what): the checked job's request reads no Protect")
                XCTAssertEqual(with.checked, without.checked, "★ \(what): the checked job, byte for byte")
                XCTAssertEqual(with.file, without.file, "★ \(what): the print file's job, byte for byte")
                XCTAssertNotEqual(topoWith, try plainTopology(c), "control (\(what)): Topology's own request reads its Protect")
            }
        }
    }

    // MARK: M2 — Topology's own job is release 28's

    /// The plain Topology request's sorted job, by engine, as 4ce123c2 (release 28) sends it — recorded there, before this
    /// change, from this very test (12-08 09:22, Structural and Organic Traced), and proven again for all three engines by
    /// this test's body run on a detached checkout of 4ce123c2 (12-08 21:16: "fnv 4565677723366958344, 1297 bytes" for each).
    /// The same job in every engine: a plain Topology request carries no lattice.
    private static let release28Pins: [Engine: UInt64] = [
        .structural: 4_565_677_723_366_958_344,
        .traced: 4_565_677_723_366_958_344,
        .grown: 4_565_677_723_366_958_344,
    ]

    /// ★ M2: Topology's own plain request (no lattice block) is release 28's byte for byte, with Protect on the fixed face, a
    /// face no lattice group names, the latticed face and a piece, his Protect depth 3 mm — in both engines. Each protection
    /// is stated too: the fixed and free faces at his 3 mm, the latticed face at its slab's 4 mm, the piece at 3 mm.
    func testThePlainTopologyRequestIsRelease28s() throws {
        for engine in Engine.allCases {
            let key = engine.rawValue
            let c = try cube()
            let p = c.p
            p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 6
            set(engine, on: p)
            _ = try protectWholeFaces(c)
            let piece = try split(p, c.faces[4], named: "Bottom")
            protectPiece(p, piece[0], via: c.faces[5])
            p.force.faceProtectDepthMM = 3
            let doc = try plainTopology(c)
            let obj = try XCTUnwrap(try JSONSerialization.jsonObject(with: doc) as? [String: Any])
            let prot = protections(obj)
            XCTAssertEqual(prot[Int(c.anchorFace)] ?? 0, 3, accuracy: 1e-9, "\(key): the fixed face at his Protect depth")
            XCTAssertEqual(prot[Int(c.faces[3])] ?? 0, 3, accuracy: 1e-9, "\(key): a face no lattice group names at his depth")
            XCTAssertEqual(prot[Int(c.faces[2])] ?? 0, 4, accuracy: 1e-9, "\(key): the latticed face at its slab (ruling 2)")
            XCTAssertEqual(regionProtections(obj)[Int(piece[0])], [3], "\(key): the piece at his depth")
            let h = fnv(doc)
            print("M2-PIN \(key) \(h) \(String(decoding: doc, as: UTF8.self))")
            XCTAssertEqual(h, Self.release28Pins[engine], "★ \(key): Topology's own job is release 28's, byte for byte")
        }
    }

    // MARK: M3 — Protect deeper than D: the skin at D

    /// ★ M3: a fixed face Topology protects deeper (9 mm) than its skin's D (the 3 mm cell) is skinned at D — the checked job's
    /// No-lattice region and its protection at 3 mm (core accepts), the print file's skin at 3 mm — and on Organic at its D,
    /// the slab default (4 mm). CONTROL: D follows the cell, never his Protect depth.
    func testAProtectedFixedFaceDeeperThanDIsSkinnedAtD() throws {
        let c = try cube()
        let p = c.p
        p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 3
        try protectKeepingTheAnchor(p, c.anchorFace, via: c.faces[5])
        p.force.faceProtectDepthMM = 9
        let d = p.latticeAnchorSkinRule().depthMM(c.anchorFace)
        XCTAssertEqual(d, 3, accuracy: 1e-9, "premise: D is the cell")
        XCTAssertGreaterThan(p.force.faceProtectDepthMM, d, "premise: his Protect is deeper than D")
        XCTAssertEqual(p.latticeAnchorSkinFaces().map(\.face), [c.anchorFace], "★ the fixed face Protect holds is skinned")
        XCTAssertEqual(p.latticeAnchorSkinFaces().first?.depthMM ?? 0, 3, accuracy: 1e-9, "★ at D")
        let (doc, obj) = try job(try XCTUnwrap(c.app.makeLatticeRunRequest()))
        let skin = faceRegions(obj, face: c.anchorFace)
        XCTAssertEqual(skin.count, 1, "★ one region on the fixed face: its skin")
        XCTAssertEqual(skin.first?["role"] as? String, "exclude")
        XCTAssertEqual(depth(skin.first), 3, accuracy: 1e-9, "★ the checked job's skin at D, not his 9 mm")
        XCTAssertEqual(protections(obj)[Int(c.anchorFace)] ?? 0, 3, accuracy: 1e-9, "★ protected at D")
        XCTAssertNil(TopOptKit.jobSchemaError(doc), "★ core's own parser accepts it (the depth tie holds)")
        let file = LatticeLayoutPreview.settings(p).protect.filter { $0.faces.contains(Int32(c.anchorFace)) }
        XCTAssertEqual(file.count, 1, "★ the print file skins the fixed face")
        XCTAssertEqual(file.first?.depthMM ?? 0, 3, accuracy: 1e-9, "★ at the checked job's D")
        // CONTROL: his Protect depth moves nothing; the cell moves D
        p.force.faceProtectDepthMM = 12
        XCTAssertEqual(p.latticeAnchorSkinFaces().first?.depthMM ?? 0, 3, accuracy: 1e-9, "control: Protect 12 mm, D still 3")
        p.lattice.cellMM = 4
        XCTAssertEqual(p.latticeAnchorSkinFaces().first?.depthMM ?? 0, 4, accuracy: 1e-9, "control: the cell moves D")
        // Organic, Traced and Grown: the slab default, in the print file only
        for engine in [Engine.traced, .grown] {
            set(engine, on: p)
            let organic = LatticeLayoutPreview.settings(p).protect.filter { $0.faces.contains(Int32(c.anchorFace)) }
            XCTAssertEqual(organic.count, 1, "★ \(engine.rawValue): the print file skins the fixed face")
            XCTAssertEqual(organic.first?.depthMM ?? 0, p.lattice.paintDepthMM, accuracy: 1e-9,
                           "★ \(engine.rawValue): at its D, the slab default")
            XCTAssertLessThan(p.lattice.paintDepthMM, p.force.faceProtectDepthMM, "premise: his Protect is deeper there too")
        }
    }

    /// ★ M3: a fixed PIECE Topology protects deeper (9 mm) than D (the 3 mm cell) is skinned at D in both engines — the checked
    /// job's clipped prisms and the piece's protection at 3 mm (core accepts), the print file's piece skin at 3 mm, and on
    /// Organic at its D (4 mm). No max(D, his Protect depth).
    func testAProtectedFixedPieceDeeperThanDIsSkinnedAtD() throws {
        let c = try cube()
        let p = c.p
        p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 3
        let piece = try protectPieces(c).piece
        p.force.faceProtectDepthMM = 9
        XCTAssertEqual(p.latticeAnchorSkinPlan().pieces.map(\.region), [piece], "★ the plan skins the piece")
        XCTAssertEqual(p.latticeAnchorSkinPlan().pieces.first?.depthMM ?? 0, 3, accuracy: 1e-9, "★ at D, not his 9 mm")
        let prisms = p.latticeJobRegions().regions.filter { $0.selectableKey == LatticeAnchorSkin.key(region: piece) }
        XCTAssertFalse(prisms.isEmpty, "★ the checked job lays the piece's skin")
        XCTAssertTrue(prisms.allSatisfy { $0.role == .exclude && $0.sectorPiece && abs($0.depthMM - 3) < 1e-9 }, "★ at D")
        let (doc, obj) = try job(try XCTUnwrap(c.app.makeLatticeRunRequest()))
        XCTAssertEqual(regionProtections(obj)[Int(piece)], [3], "★ one protection for the piece, at D")
        XCTAssertNil(TopOptKit.jobSchemaError(doc), "★ core's own parser accepts it")
        let file = LatticeLayoutPreview.settings(p).protect.filter { !$0.pieces.isEmpty }
        XCTAssertEqual(file.count, 1, "★ the print file skins the piece")
        XCTAssertEqual(file.first?.depthMM ?? 0, 3, accuracy: 1e-9, "★ at the checked job's D")
        for engine in [Engine.traced, .grown] {
            set(engine, on: p)
            let organic = LatticeLayoutPreview.settings(p).protect.filter { !$0.pieces.isEmpty }
            XCTAssertEqual(organic.count, 1, "★ \(engine.rawValue): the print file skins the piece")
            XCTAssertEqual(organic.first?.depthMM ?? 0, p.lattice.paintDepthMM, accuracy: 1e-9, "★ \(engine.rawValue): at its D")
        }
    }

    // MARK: M4 — a protected face takes a lattice role like any face

    /// ★ M4: a face Topology protects takes a lattice role on Lattice Setup and is laid like any other face — its role counts,
    /// its prism at its depth, the row's words and the drawer read no Protect (`latticeReadsProtect`), and with Protect removed
    /// every one is the same. The Lattice list's own roles read no Protect; an older project keeps the lattice its run had
    /// through the list's MIGRATION (kept by LatticeReview's ruling: at every load of a snapshot with no list, and the getter
    /// re-reads live Protect until a list exists) — a group latticed on a Protect stays, and then its role, not the Protect,
    /// counts.
    /// CONTROL: Flexible keeps today's reading (Protect still counts in its gate).
    func testAFaceTopologyProtectsTakesALatticeRoleLikeAnyFace() throws {
        let c = try cube()
        let p = c.p
        let pg = p.selection.addGroup(); p.selection.addFaces([c.faces[3]], to: pg); p.selection.clearActive()
        p.force.sync(groups: p.selection.groups)
        p.force.setProtected(pg, true)
        let lg = latticeGroup(p, [c.faces[3]], role: .include, depth: 4)
        XCTAssertEqual(p.latticeEligibleRoles()[lg], .include, "★ the protected face's lattice role counts")
        XCTAssertFalse(p.latticeReadsProtect(pg), "★ the lattice list reads no Protect")
        let run = Int(p.runFaceID(c.faces[3]))
        func wire() throws -> Data {
            try JSONSerialization.data(withJSONObject: p.latticeJobRegions().regions.map(\.wireDictionary), options: [.sortedKeys])
        }
        let on = p.latticeJobRegions().regions.filter { $0.faceID == run && $0.kind == .face }
        XCTAssertEqual(on.map(\.role), [.include], "★ one region on it: its Lattice prism, no Protect keep")
        XCTAssertEqual(on.first?.depthMM ?? 0, 4, accuracy: 1e-9, "★ at its own depth")
        let ref = LatticeSelectableRef.face(group: lg, face: c.faces[3])
        let shown = (role: p.latticeSelectableRole(ref, in: lg), depth: p.latticeSlabDepthMM(ref, in: lg),
                     words: LatticeSectorOutline.notLatticedWords(protected: p.latticeReadsProtect(lg)))
        let drawer = LatticeRegionDrawer.make(card: nil, depthMM: shown.depth, held: p.latticeReadsProtect(lg))
        XCTAssertFalse(drawer.held, "★ the drawer names no barrier")
        let jobOn = try wire(), rolesOn = p.latticeEligibleRoles()
        p.force.setProtected(pg, false)
        XCTAssertEqual(try wire(), jobOn, "★ the lattice job's regions are the same without the Protect")
        XCTAssertEqual(p.latticeEligibleRoles(), rolesOn, "★ and its roles")
        XCTAssertEqual(p.latticeSelectableRole(ref, in: lg), shown.role, "★ the row's role")
        XCTAssertEqual(p.latticeSlabDepthMM(ref, in: lg), shown.depth, accuracy: 1e-12, "★ the row's depth")
        XCTAssertEqual(LatticeSectorOutline.notLatticedWords(protected: p.latticeReadsProtect(lg)), shown.words, "★ the row's words")
        p.force.setProtected(pg, true)
        // the rows read Protect only through the one rule (a source pin on the Lattice stage's rows, drawer and page)
        var root = URL(fileURLWithPath: #filePath); for _ in 0..<3 { root.deleteLastPathComponent() }
        let wp = try String(contentsOf: root.appendingPathComponent("Sources/TopOptFlows/WorkspacePlaceholder.swift"), encoding: .utf8)
        XCTAssertFalse(wp.contains("notLatticedWords(protected: force.isProtected"), "★ the row chip reads no Protect")
        XCTAssertFalse(wp.contains("held: force.isProtected"), "★ the drawer reads no Protect")
        XCTAssertTrue(wp.contains("held: project.latticeReadsProtect(g.id)"))
        let page = try String(contentsOf: root.appendingPathComponent("Sources/TopOptFlows/LatticePage.swift"), encoding: .utf8)
        XCTAssertTrue(page.contains("force.protectedGroups(in: groups).filter { project.latticeReadsProtect($0.id) }"),
                      "★ the Lattice page lists no protected group on the lattice list")
        // the Lattice list's own roles read no Protect (Keep clear only): the role above counted with Protect on and off. An
        // OLDER project's list comes from the MIGRATION (the one reading left, LatticeList's `topologyGatedLatticeRoles`):
        // until a list exists the getter re-reads live Protect, and the list is made from the roles its run used, keeping a
        // group that run latticed on a Protect — the older project keeps its lattice, then its group's role, not the Protect
        p.lattice.latticeList = nil
        p.lattice.groupRoles = [pg: .include, c.anchor: .include]
        XCTAssertEqual(Set(p.latticeList.groups.map(\.id)), [c.anchor, pg], "★ an older project keeps the lattice its run had")
        p.force.setProtected(pg, false)
        XCTAssertEqual(Set(p.latticeList.groups.map(\.id)), [c.anchor], "★ until a list exists, the getter re-reads live Protect")
        p.force.setProtected(pg, true)
        p.adoptLatticeListIfNeeded()
        XCTAssertEqual(Set(try XCTUnwrap(p.lattice.latticeList).groups.map(\.id)), [c.anchor, pg], "★ made, kept")
        p.force.setProtected(pg, false)
        XCTAssertEqual(p.latticeEligibleRoles()[pg], .include, "★ made: its own role counts, the Protect no longer does")
        // CONTROL: Flexible (not in this item) keeps today's reading — Protect counts in its gate
        p.force.setProtected(pg, true)
        p.lattice.flexible = FlexibleStageSettings(materialID: "varioshore_tpu", nozzleTempC: 220)
        XCTAssertFalse(p.usesLatticeList, "premise: Flexible")
        XCTAssertTrue(p.latticeReadsProtect(pg), "control: Flexible still reads Protect")
        XCTAssertEqual(p.latticeEligibleRoles()[pg], .include, "control: Flexible's gate counts a role on Protect alone")
    }

    // MARK: M5 — a made part

    /// ★ M5: a MADE part — core's own lattice run, in process, on the cube: an include X = 8 mm deep on the fixed face, its
    /// skin at D = 3 mm (min of the 3 mm cell and half of X), and Topology's Protect deeper (9 mm) on that face. Core makes
    /// it: the skin's frozen layers within D are none of them latticed, and the lattice runs in the frozen slab between D and X.
    /// The checked job is the same bytes with Protect and without, so the part is too.
    func testAMadePartWithAnIncludeAtXOnTheFixedFaceAndItsSkinAtDPasses() throws {
        let c = try cube()
        let p = c.p
        p.quality = .fast
        p.lattice.cellSizeMode = .fixed; p.lattice.cellMM = 3
        latticeGroup(p, [c.anchorFace], role: .include, depth: 8)
        let held = try protectKeepingTheAnchor(p, c.anchorFace, via: c.faces[5])
        p.force.faceProtectDepthMM = 9
        XCTAssertEqual(p.latticeAnchorSkinRule().depthMM(c.anchorFace), 3, accuracy: 1e-9, "premise: D = 3")
        let req = try XCTUnwrap(c.app.makeLatticeRunRequest())
        let (doc, obj) = try job(req)
        let named = faceRegions(obj, face: c.anchorFace)
        XCTAssertEqual(Set(named.compactMap { $0["role"] as? String }), ["include", "exclude"], "premise: X and its skin")
        XCTAssertEqual(depth(named.first { ($0["role"] as? String) == "exclude" }), 3, accuracy: 1e-9, "★ the skin at D")
        XCTAssertEqual(protections(obj)[Int(c.anchorFace)] ?? 0, 8, accuracy: 1e-9, "★ protected to X (core's deepest region)")
        XCTAssertNil(TopOptKit.jobSchemaError(doc), "★ core's own parser accepts it")
        p.force.setProtected(held, false)
        XCTAssertEqual(try sorted(try RemoteRun.buildJobJSON(try XCTUnwrap(c.app.makeLatticeRunRequest()))), try sorted(doc),
                       "★ the same job without the Protect, so the same made part")
        p.force.setProtected(held, true)
        // make it: the job beside a copy of the part (core reads `model` against its folder), all in this test's own folder
        let jobDir = tempDir.appendingPathComponent("made-job", isDirectory: true)
        let out = tempDir.appendingPathComponent("made", isDirectory: true)
        for d in [jobDir, out] { try FileManager.default.createDirectory(at: d, withIntermediateDirectories: true) }
        try FileManager.default.copyItem(at: URL(fileURLWithPath: req.modelPath),
                                         to: jobDir.appendingPathComponent(URL(fileURLWithPath: req.modelPath).lastPathComponent))
        let jobURL = jobDir.appendingPathComponent("lattice_job.json")
        try doc.write(to: jobURL)
        let t0 = Date()
        let r = try TopOptKit.runLatticeJob(jobPath: jobURL.path, jobDir: jobDir.path, outDir: out.path,
                                            materialsPath: req.materialsPath, rulesPath: req.rulesPath)
        let written = (try? FileManager.default.contentsOfDirectory(atPath: out.path))?.filter { $0.hasSuffix(".json") }
            .map { out.appendingPathComponent($0).path } ?? []
        let frozen = try XCTUnwrap(Self.frozenBlock([r.reportPath, r.latticeReceiptPath] + written),
                                   "the run states its frozen material")
        func n(_ k: String) -> Int { (frozen[k] as? NSNumber)?.intValue ?? -1 }
        print("M5 made part in \(Int(Date().timeIntervalSince(t0))) s: latticed \(r.latticedVoxels) · frozen \(n("frozen_printed_voxels")) · latticed \(n("frozen_latticed")) · in the skin \(n("frozen_in_exclude_region")) (latticed \(n("frozen_in_exclude_region_latticed")))")
        XCTAssertGreaterThan(r.latticedVoxels, 0, "★ core made a lattice")
        XCTAssertGreaterThan(n("frozen_in_exclude_region"), 0, "★ the skin's layers within D are held")
        XCTAssertEqual(n("frozen_in_exclude_region_latticed"), 0, "★ none of them latticed: solid within D")
        XCTAssertGreaterThan(n("frozen_latticed"), 0, "★ the lattice runs in the slab between D and X")
    }

    /// The run's `frozen_material` block, from the first of `paths` that carries it.
    private static func frozenBlock(_ paths: [String]) -> [String: Any]? {
        func find(_ v: Any) -> [String: Any]? {
            if let d = v as? [String: Any] {
                if let f = d["frozen_material"] as? [String: Any] { return f }
                for x in d.values { if let f = find(x) { return f } }
            } else if let a = v as? [Any] {
                for x in a { if let f = find(x) { return f } }
            }
            return nil
        }
        for path in paths where !path.isEmpty {
            guard let data = FileManager.default.contents(atPath: path),
                  let obj = try? JSONSerialization.jsonObject(with: data) else { continue }
            if let f = find(obj) { return f }
        }
        return nil
    }
}
