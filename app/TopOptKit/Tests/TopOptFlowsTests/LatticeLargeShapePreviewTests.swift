import XCTest
import simd
import TopOptKit
@testable import TopOptFlows

/// ★ RELEASE 30 (his 12-13: "Yes. Absolutely fix this for R30"): the lattice preview on a LARGE shape, with Lattice faces
/// marked — a real carve's finished shape (~1.7 M triangles; CARVE_FINISHED_STL, his file, read in place) or a made one of
/// the same size. The scene is built as the app builds it for a sent shape (octet, the band, 128 across). Timing only:
/// skipped unless LATTICE_LARGE_SHAPE is "made" or "real".
final class LatticeLargeShapePreviewTests: XCTestCase {

    /// This process's memory now and its peak so far (MB).
    static func footprintMB() -> (now: Double, peak: Double) {
        var info = task_vm_info_data_t()
        var count = mach_msg_type_number_t(MemoryLayout<task_vm_info_data_t>.size / MemoryLayout<natural_t>.size)
        let kr = withUnsafeMutablePointer(to: &info) {
            $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
                task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &count)
            }
        }
        guard kr == KERN_SUCCESS else { return (0, 0) }
        return (Double(info.phys_footprint) / 1_048_576, Double(info.ledger_phys_footprint_peak) / 1_048_576)
    }

    /// A made shape of about 1.7 M triangles: a 150 mm box, each side split 376 × 376 (12 · 376² = 1 696 512), with no face
    /// ids (a sent shape has none).
    static func madeShape() -> ViewerMesh {
        let m = LatticeWizardSample.cube(edgeMM: 150, at: .zero, subdiv: 376)
        return ViewerMesh(vertices: m.positions, indices: m.indices.map { Int32($0) }, faceIDs: [], faceGeometry: [],
                          pseudoFaces: false, smoothShaded: true)
    }

    /// One include face region on the top of `b`: 60 % of its width, 20 mm deep (Lattice faces marked).
    static func topFace(of b: MeshBounds) -> LatticeRegionSpec {
        let lo = SIMD3<Double>(b.min), hi = SIMD3<Double>(b.max), mid = (lo + hi) / 2
        let hu = 0.3 * (hi.x - lo.x), hw = 0.3 * (hi.y - lo.y)
        var r = LatticeRegionSpec(role: .include, kind: .face)
        r.origin = SIMD3(mid.x, mid.y, hi.z); r.normal = SIMD3(0, 0, -1); r.depthMM = 20
        r.halfUMM = hu; r.halfWMM = hw
        r.outlineLoops = [[SIMD2(-hu, -hw), SIMD2(hu, -hw), SIMD2(hu, hw), SIMD2(-hu, hw)]]
        return r
    }

    func testTheLatticePreviewOnALargeShape() throws {
        let which = ProcessInfo.processInfo.environment["LATTICE_LARGE_SHAPE"] ?? ""
        guard which == "made" || which == "real" else { throw XCTSkip("timing only: LATTICE_LARGE_SHAPE=made or real") }
        let mesh: ViewerMesh
        if which == "real" {
            guard let path = ProcessInfo.processInfo.environment["CARVE_FINISHED_STL"],
                  let r = CarveFinishedMesh.read(URL(fileURLWithPath: path)) else { throw XCTSkip("no CARVE_FINISHED_STL") }
            mesh = ViewerMesh(vertices: r.vertices, indices: r.indices, faceIDs: [], faceGeometry: [], pseudoFaces: false,
                              smoothShaded: true)
        } else {
            mesh = Self.madeShape()
        }
        let region = Self.topFace(of: mesh.bounds)
        XCTAssertTrue(region.isValid, "premise: Lattice faces marked")
        let before = Self.footprintMB()
        let t0 = Date()
        let s = LatticeSDFScene(mesh: mesh, field: nil, latticeID: "octet", maxDim: 128, regions: [region],
                                whenEmpty: .latticeNothing, octetBand: true, bandGradeMM: 10)
        let secs = Date().timeIntervalSince(t0)
        let after = Self.footprintMB()
        print(String(format: "LARGE SHAPE %@: %d triangles, the preview's scene %.1f s, memory %.0f MB (peak %.0f MB, %.0f MB before)",
                     which, mesh.indices.count / 3, secs, after.now, after.peak, before.peak))
        XCTAssertNotNil(s.bandFine, "★ the band was built (Lattice faces marked)")
    }
}
