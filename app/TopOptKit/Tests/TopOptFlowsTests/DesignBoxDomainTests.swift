// DesignBoxDomainTests — release 28 item f (his yes 11-30 ~20:30 EST; plan §8): all design boxes count. Grow-here pieces
// combine; keep-empty pieces cut out of them, sent as the engine's one design box and its keep-outs. The engine is emulated
// exactly as core's expand_design_domain classifies a non-part voxel: its CENTRE in the design box and in no keep-out
// (inclusive) → Active. Red control in each test: today's send (`bridgeBox` + `bridgeKeepOuts`: the first Positive Box and the
// Negative boxes only).
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import simd
import TopOptKit
@testable import TopOptFlows

@MainActor
final class DesignBoxDomainTests: XCTestCase {

    private let lattice = DesignBoxLattice(origin: .zero, pitch: 0.5)

    private func box(_ id: Int, _ lo: SIMD3<Float>, _ hi: SIMD3<Float>, _ sign: DesignPrimitiveSign = .positive) -> DesignPrimitive {
        DesignPrimitive(id: id, name: "Box \(id)", sign: sign, bounds: DesignBoxBounds(min: lo, max: hi))
    }
    private func cylinder(_ id: Int, centre c: SIMD2<Float>, diameter d: Float, height: ClosedRange<Float>,
                          _ sign: DesignPrimitiveSign = .positive) -> DesignPrimitive {
        DesignPrimitive(id: id, name: "Cylinder \(id)", shape: .cylinder, sign: sign,
                        bounds: DesignBoxBounds(min: SIMD3(c.x - d / 2, c.y - d / 2, height.lowerBound),
                                                max: SIMD3(c.x + d / 2, c.y + d / 2, height.upperBound)), axis: 2)
    }

    /// The engine's verdict for a voxel centre.
    private func active(_ p: SIMD3<Double>, box: TopOptKit.DesignBoxSpec?, keepOuts: [TopOptKit.DesignBoxSpec]) -> Bool {
        func inside(_ b: TopOptKit.DesignBoxSpec) -> Bool {
            p.x >= b.min.x && p.x <= b.max.x && p.y >= b.min.y && p.y <= b.max.y && p.z >= b.min.z && p.z <= b.max.z
        }
        guard let box, inside(box) else { return false }
        return !keepOuts.contains(where: inside)
    }
    private func active(_ p: SIMD3<Double>, _ d: DesignBoxRunDomain) -> Bool { active(p, box: d.box, keepOuts: d.keepOuts) }
    private func today(_ p: SIMD3<Double>, _ m: DesignBoxModel) -> Bool { active(p, box: m.bridgeBox, keepOuts: m.bridgeKeepOuts) }

    /// Every voxel centre of the outer box (at the lattice's pitch).
    private func centres(_ d: DesignBoxRunDomain) -> [SIMD3<Double>] {
        guard let b = d.box else { return [] }
        var out: [SIMD3<Double>] = []
        let h = lattice.pitch
        var z = (b.min.z / h - 0.5).rounded(.up) * h + h / 2
        while z <= b.max.z { var y = (b.min.y / h - 0.5).rounded(.up) * h + h / 2
            while y <= b.max.y { var x = (b.min.x / h - 0.5).rounded(.up) * h + h / 2
                while x <= b.max.x { out.append(SIMD3(x, y, z)); x += h }
                y += h }
            z += h }
        return out
    }

    func testAnLOfTwoBoxesGrowsInBothLegsAndNotInTheCorner() {
        let m = DesignBoxModel(primitives: [box(1, SIMD3(0, 0, 0), SIMD3(10, 4, 4)), box(2, SIMD3(0, 0, 0), SIMD3(4, 10, 4))])
        let d = m.runDomain(lattice: lattice)
        let legX = SIMD3<Double>(8.25, 2.25, 2.25), legY = SIMD3<Double>(2.25, 8.25, 2.25), corner = SIMD3<Double>(8.25, 8.25, 2.25)
        XCTAssertFalse(today(legY, m), "the control: today the second box's leg never grows")
        XCTAssertTrue(active(legX, d) && active(legY, d), "★ both legs grow")
        XCTAssertFalse(active(corner, d), "★ the corner outside both is kept out")
        XCTAssertEqual(d.box, TopOptKit.DesignBoxSpec(min: SIMD3(0, 0, 0), max: SIMD3(10, 10, 4)), "the outer box: both legs' bounds")
        for c in centres(d) {
            let inside = m.primitives.contains { $0.contains(c) }
            XCTAssertEqual(active(c, d), inside, "★ every voxel: Active exactly inside the union, \(c)")
        }
    }

    func testAPositiveCylinderGrowsInsideItsRoundAndNotPastIt() {
        let m = DesignBoxModel(primitives: [cylinder(1, centre: SIMD2(5, 5), diameter: 10, height: 0 ... 4)])
        XCTAssertNil(m.bridgeBox, "the control: today a cylinder sends no design box")
        let d = m.runDomain(lattice: lattice)
        var inR: Double = 0, outR: Double = .infinity
        for c in centres(d) {
            let r = ((c.x - 5) * (c.x - 5) + (c.y - 5) * (c.y - 5)).squareRoot()
            XCTAssertEqual(active(c, d), r <= 5, "★ at the pitch: Active inside the round, kept out past it (r \(r))")
            if r <= 5 { inR = max(inR, r) } else { outR = min(outR, r) }
        }
        XCTAssertGreaterThan(inR, 4.5, "premise: voxels just inside the edge were read"); XCTAssertLessThan(outR, 5.5, "and just outside")
    }

    func testANegativeCylinderCutsOutOfAPositiveBox() {
        let m = DesignBoxModel(primitives: [box(1, SIMD3(0, 0, 0), SIMD3(10, 10, 4)),
                                            cylinder(2, centre: SIMD2(5, 5), diameter: 4, height: 0 ... 4, .negative)])
        let hole = SIMD3<Double>(5.25, 5.25, 2.25)
        XCTAssertTrue(today(hole, m), "the control: today the Negative cylinder is not sent, so its middle grows")
        let d = m.runDomain(lattice: lattice)
        for c in centres(d) {
            let r = ((c.x - 5) * (c.x - 5) + (c.y - 5) * (c.y - 5)).squareRoot()
            XCTAssertEqual(active(c, d), r > 2, "★ the round hole is kept empty, the rest grows (r \(r))")
        }
    }

    /// ★ One Positive Box and Negative boxes (today's case): exactly today's box and keep-outs — on his A1 pad, the request
    /// both the on-device run and the Mac's job.json are made from.
    func testOneBoxWithNegativesSendsTodaysJob() throws {
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        let part = try XCTUnwrap(p.viewerMesh).bounds
        p.designBox = DesignBoxModel(box: DesignBoxBounds(min: part.min - 5, max: part.max + 7),
                                     keepOuts: [DesignBoxBounds(min: part.min, max: part.min + 3),
                                                DesignBoxBounds(min: part.max - 4, max: part.max + 2)])
        let req = try XCTUnwrap(r.app.makeRunRequest(lattice: false))
        XCTAssertNotNil(req.designBox)
        XCTAssertEqual(req.designBox, p.designBox.bridgeBox, "★ today's design box")
        XCTAssertEqual(req.keepOutBoxes, p.designBox.bridgeKeepOuts, "★ today's keep-outs, in today's order")
        let job = try RemoteRun.buildJobJSON(req)
        let json = try XCTUnwrap(JSONSerialization.jsonObject(with: job) as? [String: Any])
        XCTAssertEqual((json["keep_outs"] as? [Any])?.count, 2)
        // control: a second Positive box changes the job (it counts now)
        p.designBox.primitives.append(DesignPrimitive(id: 9, name: "Box 9", bounds: DesignBoxBounds(min: part.max + 10, max: part.max + 12)))
        XCTAssertNotEqual(try XCTUnwrap(r.app.makeRunRequest(lattice: false)).designBox, p.designBox.bridgeBox,
                          "the control: with a second Positive box the outer box grows")
    }

    /// ★ Reordering rows never changes what a run sends.
    func testReorderingTheRowsSendsTheSameJob() throws {
        var m = DesignBoxModel(primitives: [box(1, SIMD3(0, 0, 0), SIMD3(10, 4, 4)),
                                            cylinder(2, centre: SIMD2(15, 5), diameter: 6, height: 0 ... 4),
                                            box(3, SIMD3(1, 1, 1), SIMD3(2, 2, 2), .negative),
                                            box(4, SIMD3(6, 1, 1), SIMD3(7, 2, 2), .negative),
                                            cylinder(5, centre: SIMD2(15, 5), diameter: 2, height: 0 ... 4, .negative)])
        let before = m.runDomain(lattice: lattice)
        m.move(5, before: 1); m.move(3, before: nil); m.move(2, before: 4)
        XCTAssertNotEqual(m.primitives.map(\.id), [1, 2, 3, 4, 5], "premise: the rows moved")
        XCTAssertEqual(m.runDomain(lattice: lattice), before, "★ the same box and keep-outs, in the same order")
        // control: today's send follows the list's order (its keep-outs, its first Positive box)
        var t = DesignBoxModel(primitives: [box(1, SIMD3(0, 0, 0), SIMD3(4, 4, 4)), box(2, SIMD3(0, 0, 0), SIMD3(9, 9, 9))])
        let first = t.bridgeBox
        t.move(2, before: 1)
        XCTAssertNotEqual(t.bridgeBox, first, "the control: today the first Positive box was the one sent")
        XCTAssertEqual(t.runDomain(lattice: lattice).box, DesignBoxSpec(min: SIMD3(0, 0, 0), max: SIMD3(9, 9, 9)))
    }

    /// For 362's report: how many keep-outs two Positive cylinders make at a run's pitch.
    func testTwoCylindersBoxCount() throws {
        let part = MeshBounds(min: SIMD3(0, 0, 0), max: SIMD3(60, 20, 20), isEmpty: false)
        let l = try XCTUnwrap(DesignBoxLattice(part: part, resolution: 64))
        let m = DesignBoxModel(primitives: [cylinder(1, centre: SIMD2(15, 10), diameter: 20, height: 0 ... 20),
                                            cylinder(2, centre: SIMD2(45, 10), diameter: 20, height: 0 ... 20)])
        let d = m.runDomain(lattice: l)
        print("ITEM-F two cylinders (⌀20 × 20 mm, 30 mm apart; part 60 × 20 × 20 mm, resolution 64, pitch \(l.pitch) mm): "
              + "\(d.keepOuts.count) keep-outs")
        XCTAssertGreaterThan(d.keepOuts.count, 0)
    }
}

private typealias DesignBoxSpec = TopOptKit.DesignBoxSpec
#endif
