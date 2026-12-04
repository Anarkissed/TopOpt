import XCTest
import simd
import TopOptKit
@testable import TopOptFlows

/// ★ Track "Loads and lists" step 1 (his go 2026-11-30, docs/design/topology-loads/plan.md §1): a Push on a screw hole and
/// its chamfer works. Before, the faces' normals cancelled round the axis, the agreement check (run before the aim was read)
/// refused the group and the job carried no load for it. Red control: on the old code every bore case below is `.refused`.
@MainActor
final class BoreLoadTests: XCTestCase {

    /// A 20 × 20 × 20 block's top (face 0, +z) and bottom (face 1, −z) for its bounds, and a Ø5 hole from the top down to
    /// z = 10: two half-cylinder walls (faces 2 and 3, normals toward the axis, as a hole's walls face) and, when asked,
    /// a 45° chamfer at the mouth (face 4, normals up and in). Faces 5 and 6: two plain opposite flat faces (x = 0 / x = 20).
    private func project(chamfer: Bool) -> ProjectModel {
        var v: [Float] = []
        var idx: [Int32] = []
        var ids: [Int32] = []
        func quad(_ a: SIMD3<Float>, _ b: SIMD3<Float>, _ c: SIMD3<Float>, _ d: SIMD3<Float>, _ face: Int32) {
            let base = Int32(v.count / 3)
            for p in [a, b, c, d] { v += [p.x, p.y, p.z] }
            idx += [base, base + 1, base + 2, base, base + 2, base + 3]
            ids += [face, face]
        }
        quad(SIMD3(0, 0, 20), SIMD3(20, 0, 20), SIMD3(20, 20, 20), SIMD3(0, 20, 20), 0)     // top, CCW from +z
        quad(SIMD3(0, 0, 0), SIMD3(0, 20, 0), SIMD3(20, 20, 0), SIMD3(20, 0, 0), 1)         // bottom, CCW from −z
        let c = SIMD3<Float>(10, 10, 0), r: Float = 2.5, seg = 24
        func ring(_ i: Int, _ rad: Float, _ z: Float) -> SIMD3<Float> {
            let a = Float(i) / Float(seg) * 2 * .pi
            return c + SIMD3(rad * cos(a), rad * sin(a), z)
        }
        let top: Float = chamfer ? 19.5 : 20
        for i in 0..<seg {
            // the wall faces the axis: wind so the normal points inward
            quad(ring(i, r, 10), ring(i, r, top), ring(i + 1, r, top), ring(i + 1, r, 10), i < seg / 2 ? 2 : 3)
            if chamfer { quad(ring(i, r, top), ring(i, r + 0.5, 20), ring(i + 1, r + 0.5, 20), ring(i + 1, r, top), 4) }
        }
        quad(SIMD3(0, 0, 0), SIMD3(0, 0, 20), SIMD3(0, 20, 20), SIMD3(0, 20, 0), 5)        // x = 0, normal −x
        quad(SIMD3(20, 0, 0), SIMD3(20, 20, 0), SIMD3(20, 20, 20), SIMD3(20, 0, 20), 6)    // x = 20, normal +x
        let mesh = ViewerMesh(vertices: v, indices: idx, faceIDs: ids)
        let p = ProjectModel(id: UUID(), name: "Block", material: "PLA", process: .fdm, importedFile: nil, importedMesh: nil)
        p.viewerMesh = mesh
        return p
    }

    private func load(_ p: ProjectModel, faces: [FaceID], _ dir: LoadDirection = .push) -> UUID {
        let g = p.selection.addGroup()
        p.selection.pickFaces(faces)
        p.force.makeLoad(g)
        p.force.setDirection(g, dir)
        return g
    }

    private func force(_ p: ProjectModel, _ g: UUID) throws -> SIMD3<Float> {
        guard case .vector(let f) = try XCTUnwrap(p.loadDirection(for: g)) else {
            XCTFail("★ refused: \(String(describing: p.loadDirection(for: g)))"); return .zero
        }
        return f
    }

    /// The test's own mesh really is a hole: its wall normals point at the axis (so the old mean cancels).
    func testTheFixtureWallsFaceTheAxis() throws {
        let p = project(chamfer: false)
        let n = try XCTUnwrap(p.viewerMesh?.faceNormal(2))
        XCTAssertLessThan(n.y, -0.9, "a hole's wall faces into the hole (this half sits at +y, so it faces −y)")
        XCTAssertEqual(n.z, 0, accuracy: 1e-5)
    }

    /// ★ Plan test 1: a bore + chamfer group, aimed, gives a force vector (the aim is read before any agreement check).
    func testAnAimedBoreAndChamferGiveAForceVector() throws {
        let p = project(chamfer: true)
        let g = load(p, faces: [2, 3, 4])
        p.force.setAim(g, .vector(SIMD3(1, 0, 0)))
        let f = try force(p, g)
        XCTAssertEqual(simd_normalize(f).x, 1, accuracy: 1e-5)
        XCTAssertEqual(simd_length(f), Float(ForceModel.defaultWeightKg * ForceModel.gravityAccel), accuracy: 1e-3)
        XCTAssertEqual(p.loadCase().loadGroups.count, 1, "★ the job carries it")
        p.force.setAim(g, .axis(2))
        XCTAssertEqual(simd_normalize(try force(p, g)).z, -1, accuracy: 1e-5, "★ an axis on cancelled faces pushes −axis")
    }

    /// ★ Plan test 2: an un-aimed bore pushes along its axis, into the part (toward the block's centre: −z here).
    func testAnUnaimedBorePushesAlongItsAxisIntoThePart() throws {
        let p = project(chamfer: false)
        let g = load(p, faces: [2, 3])
        let d = simd_normalize(try force(p, g))
        XCTAssertEqual(d.z, -1, accuracy: 1e-4, "★ along the axis, into the part: \(d)")
        let pull = project(chamfer: false)
        let h = load(pull, faces: [2, 3], .pull)
        XCTAssertEqual(simd_normalize(try force(pull, h)).z, 1, accuracy: 1e-4, "a Pull draws it out")
        // the chamfer decides the sense: a push goes in through the hole's mouth
        let q = project(chamfer: true)
        let k = load(q, faces: [2, 3, 4])
        XCTAssertEqual(simd_normalize(try force(q, k)).z, -1, accuracy: 1e-4)
        XCTAssertEqual(LoadCasePreflight.evaluate(q.loadGroupDiagnoses(), qualityTitle: "Balanced", spacingMM: 1), .allow,
                       "★ one verdict: the pre-flight lets it run")
    }

    /// ★ "store the result as its aim so it never flips": pinning stores the bore's Push direction; the job is unchanged by it.
    func testThePinnedAimIsTheBoreDirection() throws {
        let p = project(chamfer: false)
        let g = load(p, faces: [2, 3])
        let before = try force(p, g)
        XCTAssertTrue(p.pinBoreAim(g))
        guard case .vector(let v)? = p.force.aim(for: g) else { return XCTFail("★ a custom aim is stored") }
        XCTAssertEqual(v.z, -1, accuracy: 1e-4)
        XCTAssertEqual(simd_distance(try force(p, g), before), 0, accuracy: 1e-3, "the job reads the same force")
        XCTAssertFalse(p.pinBoreAim(g), "pinned once")
        // control: a group whose faces agree is never pinned
        let q = project(chamfer: false)
        XCTAssertFalse(q.pinBoreAim(load(q, faces: [0])))
    }

    /// ★ Plan test 3: two plain opposite flat faces, un-aimed, are still refused (their axis is not defined); aimed, they load.
    func testTwoOppositeFlatFacesAreStillRefused() throws {
        let p = project(chamfer: false)
        let g = load(p, faces: [5, 6])
        guard case .refused(let why)? = p.loadDirection(for: g) else { return XCTFail("★ still refused") }
        XCTAssertTrue(why.contains("opposite"), why)
        XCTAssertTrue(p.loadCase().loadGroups.isEmpty)
        XCTAssertFalse(p.pinBoreAim(g))
        p.force.setAim(g, .axis(1))
        XCTAssertEqual(simd_normalize(try force(p, g)).y, -1, accuracy: 1e-5, "aimed, it loads")
    }

    /// ★ Release 28 fix c: an AIMED bore keeps its axis as its normal, so Details' "From the face / Around" (and the aim
    /// pop-up) read finite angles against it. Red control: against the zero base the aimed group used to get, the angles are
    /// not his (NaN, or clamped to nonsense).
    func testAnAimedBoresDetailsReadFiniteAngles() throws {
        let p = project(chamfer: true)
        let g = load(p, faces: [2, 3, 4])
        let aim = LoadAim.vector(simd_normalize(SIMD3<Float>(1, 0, -1)))
        p.force.setAim(g, aim)
        let n = try XCTUnwrap(p.loadFaceNormalModel(for: g), "★ the aimed bore has its normal")
        XCTAssertEqual(n.z, 1, accuracy: 1e-4, "its outward axis, out of the mouth")
        let base = -n   // Details' base: the Push straight in (WorkspacePlaceholder.loadPushBase)
        let push = try XCTUnwrap(LoadAimMath.direction(.push, faceNormal: n, aim: aim, flipped: false))
        let a = LoadAimMath.angles(of: push, base: base)
        XCTAssertTrue(a.fromFace.isFinite && a.around.isFinite, "★ finite: \(a)")
        XCTAssertEqual(a.fromFace, 45, accuracy: 0.01, "45° off straight in")
        let zero = LoadAimMath.angles(of: push, base: .zero)   // the control: the base the aimed bore used to get
        XCTAssertFalse(zero.fromFace.isFinite && abs(zero.fromFace - 45) < 1, "the control: a zero base never reads his 45°: \(zero)")
        // the job is unchanged by it: the vector aim decides
        guard case .vector(let f) = try XCTUnwrap(p.loadDirection(for: g)) else { return XCTFail("a vector") }
        XCTAssertEqual(simd_normalize(f).x, push.x, accuracy: 1e-5)
        // aimed faces that disagree and make no bore still read the aim alone
        let q = project(chamfer: false)
        let h = load(q, faces: [5, 6])
        q.force.setAim(h, .axis(1))
        XCTAssertNil(q.loadFaceNormalModel(for: h), "no bore: no normal, the aim alone")
    }

    /// The bore finder on its own: the axis of a hole tilted off every model axis (any imported part, never the reference).
    func testTheBoreAxisFollowsATiltedHole() throws {
        let p = project(chamfer: false)
        let mesh = try XCTUnwrap(p.viewerMesh)
        let axis = simd_normalize(SIMD3<Float>(1, 2, 3))
        let rot = simd_quatf(from: SIMD3(0, 0, 1), to: axis)
        var v = mesh.positions
        for i in stride(from: 0, to: v.count, by: 3) {
            let q = rot.act(SIMD3(v[i], v[i + 1], v[i + 2]))
            v[i] = q.x; v[i + 1] = q.y; v[i + 2] = q.z
        }
        let tilted = ViewerMesh(vertices: v, indices: mesh.indices.map { Int32(bitPattern: $0) }, faceIDs: mesh.faceIDs)
        let b = try XCTUnwrap(LoadBoreAxis.bore(faces: [2, 3], in: tilted))
        XCTAssertEqual(abs(simd_dot(b.outward, axis)), 1, accuracy: 1e-3)
        XCTAssertNil(LoadBoreAxis.bore(faces: [5, 6], in: tilted), "two opposite faces make no bore")
    }
}
