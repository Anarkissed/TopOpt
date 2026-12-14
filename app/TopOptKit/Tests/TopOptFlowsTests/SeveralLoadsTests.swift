// SeveralLoadsTests — track "Loads and lists" step 5 (his go 2026-11-30, plan §7): several loads on one selection. "yes, both
// loads act at the same moment together, that way the two loads can combine or cancel out". The job carries one load entry
// per group, its force the vector sum of the group's loads; with one load, a project and its job are byte-identical to today.
// Red control: on the old code a group carried one load only (no `addExtraLoad`), so the sum below cannot be reached.
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import simd
import TopOptKit
@testable import TopOptFlows

@MainActor
final class SeveralLoadsTests: XCTestCase {

    /// A 10 mm slab: face 0 its top (+z), face 1 its bottom (−z), face 2 a side (+x). Gravity points −z.
    private func project() -> ProjectModel {
        var v: [Float] = []
        func V(_ x: Float, _ y: Float, _ z: Float) { v += [x, y, z] }
        V(0, 0, 10); V(10, 0, 10); V(10, 10, 10); V(0, 10, 10)
        V(0, 0, 0); V(0, 10, 0); V(10, 10, 0); V(10, 0, 0)
        V(10, 0, 0); V(10, 10, 0); V(10, 10, 10); V(10, 0, 10)
        let mesh = ViewerMesh(vertices: v, indices: [0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 8, 9, 10, 8, 10, 11], faceIDs: [0, 0, 1, 1, 2, 2])
        let p = ProjectModel(id: UUID(), name: "Slab", material: "PLA", process: .fdm, importedFile: nil, importedMesh: nil)
        p.viewerMesh = mesh
        p.force.setGravity(direction: SIMD3(0, 0, -1))
        return p
    }

    private func load(_ p: ProjectModel, _ faces: [FaceID], _ d: LoadDirection, kg: Double) -> UUID {
        let g = p.selection.addGroup()
        p.selection.pickFaces(faces)
        p.force.makeLoad(g)
        p.force.setDirection(g, d)
        p.force.setWeight(g, kg: kg)
        return g
    }

    private let N = Float(ForceModel.gravityAccel)

    /// ★ Two loads on one group: the job's one entry carries their sum (a push into the side plus the part's own weight).
    func testTwoLoadsOnOneGroupSendTheirSum() throws {
        let p = project()
        let g = load(p, [2], .push, kg: 3)
        let e = try XCTUnwrap(p.force.addExtraLoad(g))
        p.force.setExtraWeight(g, e, kg: 2)                 // Gravity, his own weight typed in
        let loads = p.loadCase().loadGroups
        XCTAssertEqual(loads.count, 1, "★ one entry per group")
        let f = try XCTUnwrap(loads.first).force
        XCTAssertEqual(f.x, Double(-3 * N), accuracy: 1e-3, "the push, into the side")
        XCTAssertEqual(f.z, Double(-2 * N), accuracy: 1e-3, "★ plus the weight, along gravity")
        XCTAssertEqual(f.y, 0, accuracy: 1e-6)
        XCTAssertEqual(p.force.loadCount(of: g), 2)
        // a Push on the extra, aimed along Y, flipped: it turns with its own aim
        p.force.setExtraDirection(g, e, .push)
        p.force.setExtraAim(g, e, .axis(1))
        p.force.setExtraFlipped(g, e, true)
        let f2 = try XCTUnwrap(p.loadCase().loadGroups.first).force
        XCTAssertEqual(f2.y, Double(2 * N), accuracy: 1e-3, "its own aim (−Y on a side face) and Flipped (+Y)")
        XCTAssertEqual(f2.x, Double(-3 * N), accuracy: 1e-3, "the first load is untouched")
    }

    /// ★ They act at the same moment, so they cancel: a Push and a Pull of one weight sum to nothing — the existing
    /// `.zeroForce` diagnosis says so.
    func testLoadsThatCancelAreTheZeroForceCase() throws {
        let p = project()
        let g = load(p, [2], .push, kg: 4)
        let e = try XCTUnwrap(p.force.addExtraLoad(g))
        p.force.setExtraDirection(g, e, .pull)
        p.force.setExtraWeight(g, e, kg: 4)
        guard case .vector(let f)? = p.loadDirection(for: g) else { return XCTFail("a vector") }
        XCTAssertEqual(simd_length(f), 0, accuracy: 1e-3)
        XCTAssertEqual(p.loadGroupDiagnoses().first?.health, .zeroForce)
        // an extra Push on faces that disagree refuses the group, as the first load would
        let q = project()
        let h = load(q, [0, 1], .gravity, kg: 1)
        let x = try XCTUnwrap(q.force.addExtraLoad(h))
        q.force.setExtraDirection(h, x, .push)
        guard case .refused? = q.loadDirection(for: h) else { return XCTFail("★ one verdict for the whole group") }
    }

    /// ★ The extras follow the group: its scenario (the sum is sent in its scenario only), its deletion, the project file.
    func testExtrasFollowTheGroupAndAreSaved() throws {
        let p = project()
        let a = load(p, [2], .push, kg: 3)
        p.selection.clearActive()
        let s2 = p.force.addScenario()
        let b = load(p, [0], .push, kg: 1)
        _ = p.force.addExtraLoad(b)
        let wires = p.scenarioWires()
        XCTAssertEqual(wires.count, 2)
        XCTAssertEqual(wires[0].loadGroups.count, 1, "Scenario 1: its own load only")
        XCTAssertEqual(wires[0].loadGroups[0].force.x, Double(-3 * N), accuracy: 1e-3)
        let two = try XCTUnwrap(wires[1].loadGroups.first).force
        XCTAssertEqual(two.z, Double(-1 * N - Float(ForceModel.defaultWeightKg) * N), accuracy: 1e-3,
                       "★ Scenario 2: b's push down plus its extra Gravity load")
        XCTAssertEqual(p.force.scenarioID(of: b), s2)
        let back = try JSONDecoder().decode(ForceModel.self, from: try JSONEncoder().encode(p.force))
        XCTAssertEqual(back.extraLoads(b), p.force.extraLoads(b), "★ saved with the project")
        _ = a
        p.selection.remove(b)
        p.force.sync(groups: p.selection.groups)
        XCTAssertTrue(p.force.extraLoads(b).isEmpty, "a deleted group's loads go with it")
        XCTAssertNil(p.force.extraLoadMap, "and the map is gone: the file is as before")
    }

    /// ★ One load: the project and its job are byte-identical to today. The project file has no new key, the job's force is
    /// the first load's own vector bit for bit, and a load added then deleted leaves both exactly as they were.
    func testOneLoadIsByteIdentical() throws {
        let p = project()
        let g = load(p, [2], .push, kg: 3)
        let enc = JSONEncoder(); enc.outputFormatting = .sortedKeys   // (JSONEncoder orders keys freely without it)
        let file = try enc.encode(p.force)
        XCTAssertFalse(String(decoding: file, as: UTF8.self).contains("extraLoads"), "★ no new key")
        let one = try XCTUnwrap(p.loadCase().loadGroups.first).force
        let own = try XCTUnwrap(p.force.loadForceVectorModel(g, groupNormal: SIMD3(1, 0, 0)))
        XCTAssertEqual(one, SIMD3<Double>(own), "★ the first load's own vector, bit for bit")
        let e = try XCTUnwrap(p.force.addExtraLoad(g))
        XCTAssertNotEqual(try enc.encode(p.force), file, "control: an extra load is in the file")
        p.force.removeExtraLoad(g, e)
        XCTAssertEqual(try enc.encode(p.force), file, "★ deleted: the same bytes")
        XCTAssertEqual(try XCTUnwrap(p.loadCase().loadGroups.first).force, one)
    }

    /// ★ The whole job, on his A1 pad: one load sends the same bytes before and after an extra load comes and goes.
    func testTheJobBytesWithOneLoad() throws {
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        if !p.selection.groups.contains(where: { p.force.kind(for: $0.id).isLoad }), let first = p.selection.groups.first {
            p.force.makeLoad(first.id)   // a load to carry the extra (his pad's own load when it has one)
        }
        let loadGroup = try XCTUnwrap(p.selection.groups.first { p.force.kind(for: $0.id).isLoad }, "a load")
        let before = try RemoteRun.buildJobJSON(try XCTUnwrap(r.app.makeRunRequest(lattice: false)))
        let e = try XCTUnwrap(p.force.addExtraLoad(loadGroup.id))
        p.force.setExtraWeight(loadGroup.id, e, kg: 5)
        let with = try RemoteRun.buildJobJSON(try XCTUnwrap(r.app.makeRunRequest(lattice: false)))
        XCTAssertNotEqual(try AppSettingsUnitsAccentHostedTests.differing(before, with), [], "control: the extra reaches the job")
        p.force.removeExtraLoad(loadGroup.id, e)
        let after = try RemoteRun.buildJobJSON(try XCTUnwrap(r.app.makeRunRequest(lattice: false)))
        // the job's JSON writer orders a dictionary's keys as it likes (AppSettingsUnitsAccentHostedTests.differing), so the bytes
        // are compared value for value
        XCTAssertEqual(try AppSettingsUnitsAccentHostedTests.differing(before, after), [], "★ one load: the job's bytes are today's")
        XCTAssertEqual(before.count, after.count)
    }
}
#endif
