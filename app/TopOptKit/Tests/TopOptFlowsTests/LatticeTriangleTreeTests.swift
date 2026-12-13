import XCTest
import simd
import TopOptKit
@testable import TopOptFlows

/// ★★ RELEASE 30 — a real carve's lattice preview (his 12-13: "Yes. Absolutely fix this for R30"). The tree
/// (`LatticeTriangleTree`) must give the preview's distance fields EXACTLY what the scatter gives — every value, bit for bit —
/// on ordinary parts and on shapes the tree was made for (triangles far smaller than a voxel, slivers, huge triangles).
final class LatticeTriangleTreeTests: XCTestCase {

    override func tearDown() { LatticeTriangleTree.forced = nil; super.tearDown() }

    /// A lumpy sphere: `seg` × `seg / 2` facets (slivers at the poles), radius 20 mm about (20, 20, 20), its top at ~40.
    static func lumpySphere(seg: Int) -> ViewerMesh {
        let rings = seg / 2
        var v: [Float] = [], idx: [Int32] = []
        for r in 0...rings {
            let th = Double.pi * Double(r) / Double(rings)
            for s in 0..<seg {
                let ph = 2 * Double.pi * Double(s) / Double(seg)
                let rad = 20 * (1 + 0.06 * sin(5 * ph) * sin(3 * th) + 0.03 * cos(9 * th))
                v += [Float(20 + rad * sin(th) * cos(ph)), Float(20 + rad * sin(th) * sin(ph)), Float(20 + rad * cos(th))]
            }
        }
        for r in 0..<rings {
            for s in 0..<seg {
                let a = Int32(r * seg + s), b = Int32(r * seg + (s + 1) % seg)
                let c = Int32((r + 1) * seg + s), d = Int32((r + 1) * seg + (s + 1) % seg)
                idx += [a, c, b, b, c, d]
            }
        }
        return ViewerMesh(vertices: v, indices: idx, faceIDs: [], faceGeometry: [], pseudoFaces: false, smoothShaded: true)
    }

    /// The fixtures: the band tests' 40 mm box (ordinary), the same box tiled fine, a cube of 12 huge triangles, and the
    /// lumpy sphere (fine triangles and pole slivers).
    static func fixtures() -> [(String, ViewerMesh)] {
        [("box", LatticeBandLegacyGoldenTests.boxMesh()),
         ("fine box", LatticeWizardSample.cube(edgeMM: 40, at: .zero, subdiv: 30)),
         ("huge triangles", LatticeWizardSample.cube(edgeMM: 40, at: .zero, subdiv: 1)),
         ("lumpy sphere", lumpySphere(seg: 96))]
    }

    /// Both bands its callers use: 3 voxels (the band preview's default) and 6 (the Flexible preview, FlexibleLatticeField,
    /// and LatticeSDFMetal's unselected faces) — the wider band is the one that sends imported parts of ~35–40 k triangles
    /// to the tree. Plus a shape whose triangles are smaller than a voxel (a 40 mm cube tiled 100 × 100 a side, at 48).
    func testThePartsSignedDistanceIsTheSameBitForBit() {
        let subVoxel = ("triangles smaller than a voxel", LatticeWizardSample.cube(edgeMM: 40, at: .zero, subdiv: 100), [48])
        for (name, mesh, dims) in Self.fixtures().map({ ($0.0, $0.1, [48, 96]) }) + [subVoxel] {
            for maxDim in dims {
                let occ = LatticePreviewOccupancy.occupancy(positions: mesh.positions, indices: mesh.indices, bounds: mesh.bounds,
                                                            maxDim: maxDim)
                for band in [3, 6] {
                    LatticeTriangleTree.forced = false
                    let scatter = LatticePreviewOccupancy.signedDistance(positions: mesh.positions, indices: mesh.indices, like: occ,
                                                                         bandVoxels: band)
                    LatticeTriangleTree.forced = true
                    let tree = LatticePreviewOccupancy.signedDistance(positions: mesh.positions, indices: mesh.indices, like: occ,
                                                                      bandVoxels: band)
                    let differ = zip(scatter.values, tree.values).filter { $0.0.bitPattern != $0.1.bitPattern }.count
                    XCTAssertEqual(differ, 0, "★ \(name) at \(maxDim), band \(band): \(differ) of \(occ.count) voxels differ")
                }
            }
        }
    }

    /// The path a real carve takes with Lattice faces marked. Plus the shape whose triangles are smaller than a voxel (a
    /// 40 mm cube tiled 100 × 100 a side, at 48), as in the signed-distance test.
    func testTheBandsFieldsAreTheSameBitForBit() {
        let subVoxel = ("triangles smaller than a voxel", LatticeWizardSample.cube(edgeMM: 40, at: .zero, subdiv: 100), 48)
        for (name, mesh, maxDim) in Self.fixtures().map({ ($0.0, $0.1, 64) }) + [subVoxel] {
            let solid = LatticePreviewOccupancy.occupancy(positions: mesh.positions, indices: mesh.indices, bounds: mesh.bounds,
                                                          maxDim: maxDim)
            let params = LatticeBandFields.Params(skinMM: 0.9, rimMM: 0.9, sideRimMM: 0.9, gradeBandMM: 10, finishSkinMM: 0,
                                                  options: LatticeBandOptions())
            let region = LatticeBandLegacyGoldenTests.topRegion()
            func build(_ tree: Bool) -> LatticeBandFields.Result {
                LatticeTriangleTree.forced = tree
                return LatticeBandFields.build(mesh: mesh, regions: [region], selectedRaw: [], solid: solid, params: params)
            }
            let s = build(false), t = build(true)
            func same(_ a: LatticeVoxelGrid, _ b: LatticeVoxelGrid, _ what: String) {
                let differ = zip(a.values, b.values).filter { $0.0.bitPattern != $0.1.bitPattern }.count
                XCTAssertTrue(a.values.count == b.values.count && differ == 0, "★ \(name) \(what): \(differ) values differ")
            }
            same(s.materialC, t.materialC, "material")
            same(s.latticedC, t.latticedC, "latticed")
            same(s.carvedC, t.carvedC, "carved")
            same(s.gradeC, t.gradeC, "grade")
            same(s.skinC, t.skinC, "skin")
            same(s.rimC, t.rimC, "rim")
            same(s.qC, t.qC, "pocket")
            XCTAssertEqual(s.fine.dims, t.fine.dims, "★ \(name): the fine rim grid")
            XCTAssertEqual(s.fine.texels.map(\.bitPattern), t.fine.texels.map(\.bitPattern), "★ \(name): the fine rim texels")
            XCTAssertEqual(s.counts, t.counts, "★ \(name): the band's counts")
            XCTAssertEqual(s.classByFace, t.classByFace, "★ \(name): the faces' classes")
            XCTAssertEqual(s.decisions.map(\.key), t.decisions.map(\.key), "★ \(name): the chips")
        }
    }

    /// The path is set by the scatter's work, not the shape: small work stays on the scatter, a carve's takes the tree.
    func testAnOrdinaryPartKeepsTheScatter() {
        XCTAssertFalse(LatticeTriangleTree.useTree(scatterWork: 5_000_000), "an ordinary part's work stays on the scatter")
        XCTAssertTrue(LatticeTriangleTree.useTree(scatterWork: 1_200_000_000), "a real carve's work takes the tree")
    }
}
