// SendToLatticeCarriesOnlyLoadsAndAnchorsTests — release 30, stage 7 step 22, his rule for a sent shape: "only the loads and
// anchors should be passed over to the Lattice stage. You if you want it protected, you have to set it yourself again".
//
// On core's STEP cube (a repo fixture; never his files): face 0 an Anchor that is ALSO Protected, face 1 a Load, face 2 a
// lattice group, face 3 Protected alone. Topology's run document is the one a send keeps for its shape. The send itself is
// a view's (`WorkspacePlaceholder.sendToLattice`); these are the same calls it and the stage's Lattice button make on the
// shape, without a screen:
//   the shape's context — `LatticeVariantContext.fromPick` (the send), from Topology's job and a picked design;
//   the shape's job — `RelatticeJobBuilder.build(original:variant:lattice:protections:)` with the stage's spec and
//   `variantJobProtections` (the stage's `relatticeJobJSON`, which its Lattice button runs as lattice_variant).
// In every engine (his standing rule: Structural, Organic Traced and Organic Grown).
import XCTest
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class SendToLatticeCarriesOnlyLoadsAndAnchorsTests: XCTestCase {

    private static var materialsPath: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/src/materials/materials.json").path }
    private static var rulesPath: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/src/settings/rules.json").path }
    private static var stepCube: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/tests/fixtures/step/cube.step").path }

    private var tempDir: URL!
    override func setUpWithError() throws {
        LatticeAnchorSkin.controlNoSkin = false
        tempDir = FileManager.default.temporaryDirectory.appendingPathComponent("topopt-sent-loads-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: tempDir, withIntermediateDirectories: true)
    }
    override func tearDownWithError() throws {
        if let tempDir { try? FileManager.default.removeItem(at: tempDir) }
    }

    private enum Engine: String, CaseIterable { case structural = "Structural", traced = "Organic Traced", grown = "Organic Grown" }

    /// The STEP cube: face 0 Anchor + Protect, face 1 Load (2 kg), face 2 a lattice group at 4 mm, face 3 Protect alone.
    private func cube(_ engine: Engine) throws -> (AppModel, ProjectModel, [FaceID], protects: [UUID]) {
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
        var list = p.latticeList
        let lg = list.addGroup()
        list.addFaces([faces[2]], to: lg)
        list.clearActive()
        p.latticeList = list
        p.syncForceGroups()
        p.lattice.groupRoles[lg] = .include
        p.lattice.groupDepthMM[lg] = 4
        if engine != .structural {
            p.lattice.algorithm = "organic"
            p.lattice.organicGrowth = engine == .grown
        }
        // Topology's Protect: the anchored face (left in its Anchor group, by the app's own taps) and face 3 alone
        func tap(_ f: FaceID) {
            _ = WorkspaceTap.route(faceID: f, loop: [f], selection: &p.selection, force: p.force, hidden: p.groupView.hidden)
            p.force.sync(groups: p.selection.groups)
        }
        tap(faces[5])
        let held = try XCTUnwrap(p.selection.activeGroupID)
        tap(faces[0])
        tap(faces[5])
        p.force.setProtected(held, true)
        p.selection.clearActive()
        let only = p.selection.addGroup(); p.selection.addFaces([faces[3]], to: only); p.selection.clearActive()
        p.force.sync(groups: p.selection.groups)
        p.force.setProtected(only, true)
        XCTAssertTrue(p.usesLatticeList, "premise: a lattice-list project")
        return (m, p, faces, [held, only])
    }

    private func object(_ doc: Data) throws -> [String: Any] {
        try XCTUnwrap(try JSONSerialization.jsonObject(with: doc) as? [String: Any])
    }
    /// The load case without its protections, as core reads it (sorted, for an exact compare).
    private func loadCase(_ obj: [String: Any]) throws -> Data {
        var loads = obj["loads"] as? [String: Any] ?? [:]
        for k in RelatticeJobBuilder.protectionLoadKeys { loads[k] = nil }
        return try JSONSerialization.data(withJSONObject: loads, options: [.sortedKeys])
    }
    /// face id → protection depth (per-face entries, else the one global depth); region protections counted apart.
    private func protections(_ obj: [String: Any]) -> (faces: [Int: Double], regions: Int) {
        let loads = obj["loads"] as? [String: Any] ?? [:]
        let global = loads["face_protection_depth_mm"] as? Double ?? 0
        if let ids = loads["face_protections"] as? [Int] { return (Dictionary(ids.map { ($0, global) }, uniquingKeysWith: { a, _ in a }), 0) }
        var out: [Int: Double] = [:], regions = 0
        for e in loads["face_protections"] as? [[String: Any]] ?? [] {
            if let f = e["face_id"] as? Int { out[f] = e["depth_mm"] as? Double ?? global }
            if e["region_id"] != nil { regions += 1 }
        }
        return (out, regions)
    }
    private func keeps(_ obj: [String: Any]) throws -> Set<Data> {
        Set(try (obj["keep_regions"] as? [Any] ?? []).map { try JSONSerialization.data(withJSONObject: $0, options: [.sortedKeys]) })
    }

    /// ★ his rule: a sent shape's Lattice job carries Topology's loads and anchors exactly, and none of Topology's Protect;
    /// Topology keeps its Protect.
    func testOnlyTheLoadsAndAnchorsComeOverToASentShapeAndProtectStaysInTopology() throws {
        for engine in Engine.allCases {
            let key = engine.rawValue
            let (app, p, faces, protects) = try cube(engine)
            let fixed = Int(p.runFaceID(faces[0])), only = Int(p.runFaceID(faces[3]))
            // Topology's run document — what the send keeps for the shape (its sent_shape_job.json)
            let topology = try RemoteRun.buildJobJSON(try XCTUnwrap(app.makeRunRequest(lattice: false)))
            let topologyObj = try object(topology)
            XCTAssertEqual(protections(topologyObj).faces, [fixed: 5, only: 5], "premise (\(key)): Topology's run carries his Protect")
            XCTAssertFalse(try keeps(topologyObj).isEmpty, "premise (\(key)): and its keep regions")
            // the send: the shape's context, from that document and a picked design
            let ctx = try XCTUnwrap(LatticeVariantContext.fromPick(
                design: SendToLatticeTests.design(fractions: [0.5]), job: topology,
                meshVertices: [0, 0, 0, 1, 0, 0, 0, 1, 0], meshIndices: [0, 1, 2], runName: "cube", variantIndex: 0),
                "premise (\(key)): the sent shape's context")
            let kept = try XCTUnwrap(ctx.artifacts, "premise (\(key)): the shape keeps Topology's job")
            // the stage's Lattice button on the shape: its emission, spec and protections, as relatticeJobJSON builds them
            let e = p.variantLatticeJobRegions()
            let spec = try XCTUnwrap(p.latticeRunSpec(emission: e), "premise (\(key)): the stage's lattice spec")
            let resolution = try XCTUnwrap(RelatticeJobBuilder.resolution(of: kept.jobJSON), "\(key)")
            let stageProtections = p.variantJobProtections(emission: e, wholePart: spec.wholePart, resolution: resolution)
            let job = try RelatticeJobBuilder.build(original: kept.jobJSON, variant: ctx, lattice: spec, protections: stageProtections)
            let obj = try object(job)

            // (a) the loads and the anchors are there, equal to Topology's
            XCTAssertEqual(try loadCase(obj), try loadCase(topologyObj), "★ \(key): the loads and anchors, exactly Topology's")
            XCTAssertEqual(RelatticeJobBuilder.loadCaseDifferences(topology, job), [], "★ \(key): the same load case")
            XCTAssertGreaterThan(try loadCase(obj).count, 2, "premise (\(key)): a load case, not an empty one")

            // (b) nothing protected comes over: no Protect face, no region protection, none of Protect's keep regions
            let sent = protections(obj)
            XCTAssertNil(sent.faces[only], "★ \(key): the Protect-only face is not protected on the sent shape")
            XCTAssertEqual(sent.regions, 0, "★ \(key): no region protection")
            XCTAssertTrue(try keeps(obj).isDisjoint(with: try keeps(topologyObj)), "★ \(key): none of Topology's Protect keep regions")
            if engine == .structural {
                // the anchored face carries only the anchor's own skin (the Lattice stage's), never his Protect at 5 mm
                let d = p.latticeAnchorSkinRule().depthMM(faces[0])
                XCTAssertGreaterThan(abs(d - 5), 1e-6, "premise: the skin's depth is not his Protect's")
                XCTAssertEqual(sent.faces.keys.sorted(), [fixed], "★ \(key): the anchor's skin alone")
                XCTAssertEqual(sent.faces[fixed] ?? 0, d, accuracy: 1e-9, "★ \(key): at the skin's depth, not his Protect's")
            } else {
                XCTAssertTrue(sent.faces.isEmpty, "★ \(key): no protections at all")
            }
            // and the stage's own state for the shape names no Protect face
            let stage = p.latticeStageProtections(emission: e, wholePart: spec.wholePart)
            XCTAssertFalse(stage.faceIDs.contains(only) || stage.viewerFaceIDs.contains(faces[3]),
                       "★ \(key): the stage's protections leave the Protect-only face out")
            XCTAssertTrue(stage.regionIDs.isEmpty, "★ \(key): and every Protect region")

            // (c) Topology's own Protect is untouched: still set, and still in Topology's next run
            for g in protects {
                XCTAssertTrue(p.force.isProtected(g), "★ \(key): Topology's Protect is still set")
            }
            let again = try object(try RemoteRun.buildJobJSON(try XCTUnwrap(app.makeRunRequest(lattice: false))))
            XCTAssertEqual(protections(again).faces, [fixed: 5, only: 5], "★ \(key): and still in Topology's run")
        }
    }
}
