// LatticeProtectForksTests — release 29 item 1 (Topology Protect), the reviewer's two rulings of 12-09 on LatticeReview's
// review (B1, point (2)), on core's STEP cube (an Anchor on face 0, a Load on face 1, a lattice group latticing face 2):
//   FORK 1 (a) · "Lattice this variant" drops Topology's Protect and carries the anchors' skins only, the same as the main
//               Lattice job (his rule: only the loads and anchors pass to the Lattice stage). A Protect + Anchor whole face at
//               defaults (his Protect 5 mm, the skin's D not 5): the variant's job carries the skin at D and no Protect entry, so
//               core's tie no longer refuses it. CONTROL: the retained run's protections (as before) are refused by that tie.
//               Organic Traced and Grown too (LatticeReview 12-09): their variant's job carries no protections at all.
//   FORK 2 (a) · "Optimize, then lattice" (Topology's own run that carries the lattice) sends release 28's request, byte for
//               byte: a Protect + Anchor whole face at his Protect depth P, a Protect-only face kept at P — pinned, the pin
//               recorded by this very test body run on a checkout of 4ce123c2 (release 28). Red at 9de525e5 (before this fix).
import XCTest
import TopOptKit
@testable import TopOptFlows

@MainActor
final class LatticeProtectForksTests: XCTestCase {

    private static var materialsPath: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/src/materials/materials.json").path }
    private static var rulesPath: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/src/settings/rules.json").path }
    private static var stepCube: String { FlexibleHisProject.repoRoot.appendingPathComponent("core/tests/fixtures/step/cube.step").path }

    private var tempDir: URL!
    override func setUpWithError() throws {
        LatticeAnchorSkin.controlNoSkin = false
        tempDir = FileManager.default.temporaryDirectory.appendingPathComponent("topopt-protect-forks-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: tempDir, withIntermediateDirectories: true)
    }
    override func tearDownWithError() throws {
        LatticeAnchorSkin.controlNoSkin = false
        if let tempDir { try? FileManager.default.removeItem(at: tempDir) }
    }

    // MARK: the cube (LatticeReadsNoProtectTests' fixture)

    private struct Cube {
        let app: AppModel
        let p: ProjectModel
        let faces: [FaceID]
        var anchorFace: FaceID { faces[0] }
    }

    /// The STEP cube on Lattice Setup (Structural): face 0 an Anchor, face 1 a Load, a lattice group latticing face 2 at 4 mm.
    /// The lattice's cell and his Protect depth are left at their defaults.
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
        var list = p.latticeList
        let lg = list.addGroup()
        list.addFaces([faces[2]], to: lg)
        list.clearActive()
        p.latticeList = list
        p.syncForceGroups()
        p.lattice.groupRoles[lg] = .include
        p.lattice.groupDepthMM[lg] = 4
        XCTAssertTrue(p.usesLatticeList, "premise: a lattice-list project")
        return Cube(app: m, p: p, faces: faces)
    }

    /// Topology's Protect on the fixed face, LEAVING it in its anchor group (a Protect + Anchor whole face, made by the app's own
    /// taps as SeveralRolesOnOneFaceTests does), and on face 3 alone (a Protect-only face no lattice group names).
    private func protectTheFixedFaceAndFace3(_ c: Cube) throws {
        let p = c.p
        func tap(_ f: FaceID) {
            _ = WorkspaceTap.route(faceID: f, loop: [f], selection: &p.selection, force: p.force, hidden: p.groupView.hidden)
            p.force.sync(groups: p.selection.groups)
        }
        tap(c.faces[5])
        let held = try XCTUnwrap(p.selection.activeGroupID)
        tap(c.anchorFace)
        tap(c.faces[5])
        p.force.setProtected(held, true)
        p.selection.clearActive()
        XCTAssertEqual(p.selection.groups.first { $0.id == held }?.faces, [c.anchorFace], "premise: the Protect group holds the fixed face")
        XCTAssertEqual(p.selection.groups.filter { $0.faces.contains(c.anchorFace) }.count, 2, "premise: and its Anchor still does")
        let only = p.selection.addGroup(); p.selection.addFaces([c.faces[3]], to: only); p.selection.clearActive()
        p.force.sync(groups: p.selection.groups)
        p.force.setProtected(only, true)
    }

    // MARK: reading a job

    private func object(_ doc: Data) throws -> [String: Any] {
        try XCTUnwrap(try JSONSerialization.jsonObject(with: doc) as? [String: Any])
    }
    private func sorted(_ doc: Data) throws -> Data {
        try JSONSerialization.data(withJSONObject: try JSONSerialization.jsonObject(with: doc), options: [.sortedKeys])
    }
    private func faceRegions(_ obj: [String: Any], face: Int) -> [[String: Any]] {
        (((obj["lattice"] as? [String: Any])?["regions"] as? [[String: Any]]) ?? [])
            .filter { ($0["kind"] as? String) == "face" && ($0["face_id"] as? Int) == face }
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

    // MARK: FORK 2 — "Optimize, then lattice" is release 28's

    /// The combined run's sorted job, by engine, as 4ce123c2 (release 28) sends it — recorded by this test's body, verbatim, run
    /// in a temporary worktree at 4ce123c2 (12-09 03:44, pins 0), then proven there with these pins (03:45: 2236 / 2265 / 2287
    /// bytes, each "SAME"; agent-scratch/organic1/r29/protect/m2prov_fork2.log). One job per engine: the lattice block differs.
    private static let release28CombinedPins: [Engine: UInt64] = [
        .structural: 13_573_300_223_865_105_529,
        .traced: 16_168_753_349_792_590_855,
        .grown: 16_053_584_020_394_207_112,
    ]

    /// ★ FORK 2 (the reviewer 12-09, (a)): "Optimize, then lattice" — Topology's own run, started where his Protect is set —
    /// sends release 28's request byte for byte, with a Protect + Anchor whole face (face 0), a Protect-only face (face 3) and
    /// a lattice group (face 2), his Protect and the cell at their defaults, in every engine. Stated too, where the run carries
    /// the lattice: the Protect + Anchor face protected at his Protect depth P (not the skin's D) under its Protect keep at P
    /// and no skin, the Protect-only face kept and protected at P.
    func testOptimizeThenLatticeIsRelease28s() throws {
        for engine in Engine.allCases {
            let key = engine.rawValue
            let c = try cube()
            let p = c.p
            set(engine, on: p)
            try protectTheFixedFaceAndFace3(c)
            let pDepth = p.force.faceProtectDepthMM
            let req = try XCTUnwrap(c.app.makeRunRequest(lattice: true))
            let doc = try sorted(try RemoteRun.buildJobJSON(req))
            let obj = try object(doc)
            let fixed = Int(p.runFaceID(c.anchorFace)), only = Int(p.runFaceID(c.faces[3]))
            XCTAssertEqual(protections(obj)[fixed] ?? 0, pDepth, accuracy: 1e-9, "★ \(key): the Protect + Anchor face at his Protect depth")
            XCTAssertEqual(protections(obj)[only] ?? 0, pDepth, accuracy: 1e-9, "★ \(key): the Protect-only face at his Protect depth")
            if req.lattice != nil {
                for (f, what) in [(fixed, "the Protect + Anchor face"), (only, "the Protect-only face")] {
                    let on = faceRegions(obj, face: f)
                    XCTAssertFalse(on.isEmpty, "★ \(key): \(what) is kept out of the lattice")
                    XCTAssertTrue(on.allSatisfy { ($0["role"] as? String) == "exclude" && abs(depth($0) - pDepth) < 1e-9 },
                                  "★ \(key): \(what): his Protect keep at P alone, no skin at D: \(on)")
                }
            }
            if engine == .structural {
                XCTAssertNotNil(req.lattice, "premise (\(key)): the combined run carries the lattice")
                let d = p.latticeAnchorSkinRule().depthMM(c.anchorFace)
                XCTAssertGreaterThan(abs(d - pDepth), 1e-6, "premise: the skin's D (\(d)) is not his Protect depth (\(pDepth))")
            }
            let h = fnv(doc), pin = Self.release28CombinedPins[engine] ?? 0
            print("FORK2-PIN \(key): fnv \(h), \(doc.count) bytes, pin \(pin): \(h == pin ? "SAME" : "DIFFERENT")")
            print("FORK2-JOB \(key) \(String(decoding: doc, as: UTF8.self))")
            XCTAssertEqual(h, pin, "★ \(key): \"Optimize, then lattice\" is release 28's job, byte for byte")
        }
    }

    // MARK: FORK 1 — "Lattice this variant" carries the skins only

    /// ★ FORK 1 (the reviewer 12-09, (a)): a Protect + Anchor whole face at defaults (his Protect 5 mm; the skin's D is not 5),
    /// retained from Topology's own Optimize (his Protect frozen at 5 there), in every engine (LatticeReview 12-09: his standing
    /// rule, Organic Traced and Grown as well as Structural). The variant's job is built as `relatticeJobJSON` builds it.
    /// STRUCTURAL: it carries the skin at D on that face and no Protect entry anywhere — the very protections, and keep
    /// regions, of the main Lattice job — so core's tie accepts it, and bar Z2's pre-flight finds the load case unchanged.
    /// CONTROL: the retained run's protections (the job as built before this ruling) are refused by core's tie.
    /// ORGANIC (Traced, Grown): no protections at all, as the Organic main Lattice job — no `loads.face_protections`, no
    /// `loads.face_protection_depth_mm`, no Protect keep in `keep_regions`. Every engine: the rest of the retained run's job
    /// travels verbatim.
    func testAVariantJobCarriesTheSkinAtDAndNoProtect() throws {
        for engine in Engine.allCases {
            let key = engine.rawValue
            let c = try cube()
            let p = c.p
            set(engine, on: p)
            try protectTheFixedFaceAndFace3(c)
            XCTAssertEqual(p.force.faceProtectDepthMM, FaceProtection.defaultDepthMM, accuracy: 1e-12, "premise (\(key)): his Protect at its default")
            XCTAssertEqual(FaceProtection.defaultDepthMM, 5, accuracy: 1e-12)
            var d = 0.0
            if engine == .structural {
                d = p.latticeAnchorSkinRule().depthMM(c.anchorFace)
                XCTAssertGreaterThan(abs(d - 5), 1e-6, "premise (\(key)): the skin's D (\(d)) is not 5")
                XCTAssertEqual(p.latticeAnchorSkinFaces().map(\.face), [c.anchorFace], "premise (\(key)): the fixed face is skinned")
            }
            let fixed = Int(p.runFaceID(c.anchorFace)), only = Int(p.runFaceID(c.faces[3]))
            // the retained document: Topology's own Optimize, his Protect frozen at 5 on both faces
            let original = try RemoteRun.buildJobJSON(try XCTUnwrap(c.app.makeRunRequest(lattice: false)))
            let originalObj = try object(original)
            XCTAssertEqual(protections(originalObj), [fixed: 5, only: 5], "premise (\(key)): the retained run froze his Protect")
            // the variant's job, as relatticeJobJSON builds it (its emission, its spec, its resolution)
            let e = p.variantLatticeJobRegions()
            let spec = try XCTUnwrap(p.latticeRunSpec(emission: e), "premise (\(key)): the variant's lattice spec")
            func variantJob(_ protections: RelatticeJobBuilder.Protections?) throws -> Data {
                try RelatticeJobBuilder.build(original: original, designFingerprint: 1, achievedVolumeFraction: 0.5,
                                              designFileName: "design.bin", lattice: spec, protections: protections)
            }
            let resolution = try XCTUnwrap(RelatticeJobBuilder.resolution(of: original), "\(key)")
            XCTAssertEqual(resolution, p.quality.resolution, "\(key)")
            let doc = try variantJob(p.variantJobProtections(emission: e, wholePart: spec.wholePart, resolution: resolution))
            let obj = try object(doc)
            let sortedDoc = try sorted(doc)
            print("FORK1-JOB \(key) \(String(decoding: sortedDoc, as: UTF8.self))")
            if engine == .structural {
                XCTAssertEqual(protections(obj).keys.sorted(), [fixed], "★ \(key): the skin alone: no Protect entry (face 3 left out)")
                XCTAssertEqual(protections(obj)[fixed] ?? 0, d, accuracy: 1e-9, "★ \(key): the fixed face at the skin's D, not his 5 mm")
                XCTAssertTrue(((obj["loads"] as? [String: Any])?["face_protections"] as? [[String: Any]] ?? []).allSatisfy { $0["region_id"] == nil },
                              "★ \(key): no region protection")
                let skin = faceRegions(obj, face: fixed)
                XCTAssertEqual(skin.map { $0["role"] as? String }, ["exclude"], "premise (\(key)): the skin on the fixed face")
                XCTAssertEqual(depth(skin.first), d, accuracy: 1e-9, "premise (\(key)): at D")
                XCTAssertNil(TopOptKit.jobSchemaError(doc), "★ \(key): core's tie accepts the variant's job")
                XCTAssertEqual(RelatticeJobBuilder.loadCaseDifferences(original, doc), [], "★ \(key): bar Z2's pre-flight: the same load case")
                // the same protections, and keep regions, as the main Lattice job
                let main = try object(try RemoteRun.buildJobJSON(try XCTUnwrap(c.app.makeLatticeRunRequest())))
                XCTAssertEqual(protections(obj), protections(main), "★ \(key): the main Lattice job's protections")
                func keeps(_ o: [String: Any]) throws -> Data {
                    try JSONSerialization.data(withJSONObject: o["keep_regions"] ?? [Any](), options: [.sortedKeys])
                }
                XCTAssertEqual(try keeps(obj), try keeps(main), "★ \(key): and its keep regions (none of Topology's Protect)")
                XCTAssertNotEqual(try keeps(obj), try keeps(originalObj), "control (\(key)): the retained run's keep regions were his Protect's")
            } else {
                // Organic: no protections at all, as the Organic main Lattice job
                let loads = obj["loads"] as? [String: Any] ?? [:]
                XCTAssertNil(loads["face_protections"], "★ \(key): no loads.face_protections")
                XCTAssertNil(loads["face_protection_depth_mm"], "★ \(key): no loads.face_protection_depth_mm")
                // the retained run's keep regions are his Protect's alone (AppModel.makeRunRequest: `protectKeepRegions`)
                func keepEntries(_ o: [String: Any]) throws -> Set<Data> {
                    Set(try (o["keep_regions"] as? [Any] ?? []).map { try JSONSerialization.data(withJSONObject: $0, options: [.sortedKeys]) })
                }
                let protectKeeps = try keepEntries(originalObj)
                XCTAssertFalse(protectKeeps.isEmpty, "premise (\(key)): the retained run carried his Protect's keep regions")
                XCTAssertTrue(try keepEntries(obj).isDisjoint(with: protectKeeps), "★ \(key): no Protect keep in keep_regions")
            }
            // everything else the retained run sent travels verbatim
            func rest(_ o: [String: Any]) throws -> Data {
                var o = o
                for k in ["mode", "variant", "lattice", "grading", "keep_regions"] { o[k] = nil }
                var loads = o["loads"] as? [String: Any] ?? [:]
                for k in RelatticeJobBuilder.protectionLoadKeys { loads[k] = nil }
                o["loads"] = loads
                return try JSONSerialization.data(withJSONObject: o, options: [.sortedKeys])
            }
            XCTAssertEqual(try rest(originalObj), try rest(obj), "★ \(key): only the protections changed: the rest is verbatim")
            guard engine == .structural else { continue }
            // CONTROL: the retained run's protections (no `protections:`, the job as built before) — core's tie refuses his 5 mm
            // against the skin's D on the Protect + Anchor face
            let before = try variantJob(nil)
            XCTAssertEqual(protections(try object(before))[fixed] ?? 0, 5, accuracy: 1e-9, "control (\(key)): his Protect at 5")
            let why = try XCTUnwrap(TopOptKit.jobSchemaError(before), "control (\(key)): core's tie refuses the retained run's Protect")
            XCTAssertTrue(why.contains("BOTH protected and a lattice region"), "control (\(key)): the tie's words: \(why)")
            // the variant's job is built this way (`relatticeJobJSON`)
            var root = URL(fileURLWithPath: #filePath); for _ in 0..<3 { root.deleteLastPathComponent() }
            let ws = try String(contentsOf: root.appendingPathComponent("Sources/TopOptFlows/WorkspacePlaceholder.swift"), encoding: .utf8)
            XCTAssertTrue(ws.contains("protections: project.variantJobProtections("), "★ relatticeJobJSON carries the Lattice stage's protections")
            // Flexible (not in this item): nil, the retained document's protections as before
            p.lattice.flexible = FlexibleStageSettings(materialID: "varioshore_tpu", nozzleTempC: 220)
            XCTAssertFalse(p.usesLatticeList, "premise: Flexible")
            XCTAssertNil(p.variantJobProtections(emission: e, wholePart: false, resolution: resolution), "control: Flexible keeps them")
        }
    }
}
