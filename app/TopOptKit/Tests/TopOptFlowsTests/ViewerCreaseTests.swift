// ★ Release 30: the shading streaks round screw holes. The viewer's smooth normals had no crease angle, so where a hole's wall
// meets the face it is cut into (90°) the two averaged into one leaning normal and the face darkened toward the hole in long
// streaks. Now faces that meet at more than `MeshGeometry.creaseDegrees` (60°) keep their own normals; flat and curved areas
// stay smooth. (At 40°, the first try, the small triangles round a hole's rim, turned about 45° from both sides, kept their own
// flat normals — white spikes — and lumpy organic patches showed their facets: testARimBevelBlendsWithBothSides.)

import XCTest
import simd
@testable import TopOptFlows
#if canImport(Metal)
import Metal
#endif

final class ViewerCreaseTests: XCTestCase {

    // A unit cube [0,1]³ with outward-wound triangles: 8 shared corners.
    private static let cubeCorners: [SIMD3<Float>] = [
        SIMD3(0, 0, 0), SIMD3(1, 0, 0), SIMD3(1, 1, 0), SIMD3(0, 1, 0),
        SIMD3(0, 0, 1), SIMD3(1, 0, 1), SIMD3(1, 1, 1), SIMD3(0, 1, 1),
    ]
    private static let cubeTris: [Int32] = [
        1, 2, 6, 1, 6, 5,   0, 4, 7, 0, 7, 3,   3, 7, 6, 3, 6, 2,
        0, 1, 5, 0, 5, 4,   4, 5, 6, 4, 6, 7,   0, 3, 2, 0, 2, 1,
    ]
    private static var cubeVerts: [Float] { cubeCorners.flatMap { [$0.x, $0.y, $0.z] } }

    /// A UV sphere of radius 1, outward-wound, poles shared.
    static func sphere(rings: Int = 24, segments: Int = 48) -> (vertices: [Float], indices: [Int32]) {
        var v: [Float] = [0, 0, 1]
        for r in 1..<rings {
            let th = Float.pi * Float(r) / Float(rings)
            for s in 0..<segments {
                let ph = 2 * Float.pi * Float(s) / Float(segments)
                v += [sin(th) * cos(ph), sin(th) * sin(ph), cos(th)]
            }
        }
        v += [0, 0, -1]
        let south = Int32(v.count / 3 - 1)
        func at(_ r: Int, _ s: Int) -> Int32 { Int32(1 + (r - 1) * segments + (s % segments)) }
        var i: [Int32] = []
        for s in 0..<segments { i += [0, at(1, s), at(1, s + 1)] }
        for r in 1..<(rings - 1) {
            for s in 0..<segments {
                i += [at(r, s), at(r + 1, s), at(r + 1, s + 1), at(r, s), at(r + 1, s + 1), at(r, s + 1)]
            }
        }
        for s in 0..<segments { i += [at(rings - 1, s), south, at(rings - 1, s + 1)] }
        return (v, i)
    }

    /// A closed cylinder (radius 1, z 0…1, `segments` round), outward-wound: a screw hole's wall and the faces round it.
    static func cylinder(segments: Int = 32) -> (vertices: [Float], indices: [Int32]) {
        var v: [Float] = []
        for z: Float in [0, 1] {
            for s in 0..<segments {
                let ph = 2 * Float.pi * Float(s) / Float(segments)
                v += [cos(ph), sin(ph), z]
            }
        }
        v += [0, 0, 0, 0, 0, 1]
        let n = Int32(segments), bottom = 2 * n, top = 2 * n + 1
        var i: [Int32] = []
        for s in 0..<n {
            let a = s, b = (s + 1) % n
            i += [a, b, b + n, a, b + n, a + n]   // the wall
            i += [bottom, b, a]                   // the bottom, facing -z
            i += [top, a + n, b + n]              // the top, facing +z
        }
        return (v, i)
    }

    private func corner(_ n: [Float], _ c: Int) -> SIMD3<Float> { SIMD3(n[3 * c], n[3 * c + 1], n[3 * c + 2]) }

    // MARK: the cube: every face keeps its own normal

    func testACubeGetsTwentyFourFaceNormals() {
        let verts = Self.cubeVerts, tris = Self.cubeTris
        let split = MeshGeometry.creased(vertices: verts, indices: tris)
        XCTAssertEqual(split.positions.count / 3, 24, "8 corners × 3 faces each")
        XCTAssertEqual(split.normals.count, split.positions.count)
        XCTAssertEqual(split.indices.count, tris.count)
        // every vertex carries one of the six face normals, and the faces round it all agree with it
        let faces = MeshGeometry.faceNormals(vertices: verts, indices: tris)
        for t in 0..<12 {
            for k in 0..<3 {
                let j = Int(split.indices[3 * t + k])
                let n = SIMD3<Float>(split.normals[3 * j], split.normals[3 * j + 1], split.normals[3 * j + 2])
                XCTAssertEqual(simd_length(n - faces[t]), 0, accuracy: 1e-5, "triangle \(t) corner \(k)")
                // positions copied, never moved
                let o = Int(tris[3 * t + k])
                XCTAssertEqual(split.positions[3 * j], verts[3 * o]); XCTAssertEqual(split.positions[3 * j + 1], verts[3 * o + 1])
                XCTAssertEqual(split.positions[3 * j + 2], verts[3 * o + 2])
            }
        }
        var distinct = Set<[Int]>()
        for j in 0..<24 {
            let n: [Float] = [split.normals[3 * j], split.normals[3 * j + 1], split.normals[3 * j + 2]]
            distinct.insert(n.map { Int(($0 * 1000).rounded()) })
        }
        XCTAssertEqual(distinct.count, 6)
        // the viewer's smooth buffer on the cube: crisp face normals, the same as flat shading
        let smooth = MeshGeometry.flatShadedSmooth(vertices: verts, indices: tris)
        let flat = MeshGeometry.flatShaded(vertices: verts, indices: tris)
        XCTAssertEqual(smooth.positions, flat.positions)
        for c in 0..<smooth.vertexCount {
            XCTAssertEqual(simd_length(corner(smooth.normals, c) - corner(flat.normals, c)), 0, accuracy: 1e-5, "corner \(c)")
        }
    }

    // MARK: the sphere: no crease anywhere, smooth as before

    func testASphereStaysSmooth() {
        let (verts, tris) = Self.sphere()
        let split = MeshGeometry.creased(vertices: verts, indices: tris)
        XCTAssertEqual(split.positions.count, verts.count, "no vertex split on a smooth sphere")
        let old = MeshGeometry.vertexNormals(vertices: verts, indices: tris)
        let smooth = MeshGeometry.flatShadedSmooth(vertices: verts, indices: tris)
        for c in 0..<smooth.vertexCount {
            let v = Int(tris[c])
            let n = corner(smooth.normals, c), was = SIMD3<Float>(old[3 * v], old[3 * v + 1], old[3 * v + 2])
            XCTAssertEqual(simd_length(n), 1, accuracy: 1e-5)
            XCTAssertEqual(simd_length(n - was), 0, accuracy: 1e-5, "corner \(c): the same smooth normal as before")
            let p = SIMD3<Float>(verts[3 * v], verts[3 * v + 1], verts[3 * v + 2])
            XCTAssertGreaterThan(simd_dot(n, simd_normalize(p)), 0.995, "corner \(c) points out")
        }
    }

    // MARK: a screw hole: the wall stays round, the face round it stays flat

    func testAHoleWallStaysRoundAndTheFaceRoundItStaysFlat() {
        let (verts, tris) = Self.cylinder()
        let smooth = MeshGeometry.flatShadedSmooth(vertices: verts, indices: tris)
        for s in 0..<32 {
            let base = s * 4   // per segment: 2 wall triangles, then bottom, then top
            for t in [base, base + 1] {
                for k in 0..<3 {
                    let n = corner(smooth.normals, 3 * t + k)
                    XCTAssertEqual(n.z, 0, accuracy: 1e-5, "wall \(t): horizontal, no lean toward the face")
                    let v = Int(tris[3 * t + k])
                    let radial = simd_normalize(SIMD2<Float>(verts[3 * v], verts[3 * v + 1]))
                    XCTAssertGreaterThan(simd_dot(SIMD2(n.x, n.y), radial), 0.999, "wall \(t): round, the normal of its own spot")
                }
            }
            for k in 0..<3 {
                XCTAssertEqual(simd_length(corner(smooth.normals, 3 * (base + 2) + k) - SIMD3(0, 0, -1)), 0, accuracy: 1e-5)
                XCTAssertEqual(simd_length(corner(smooth.normals, 3 * (base + 3) + k) - SIMD3(0, 0, 1)), 0, accuracy: 1e-5)
            }
        }
        // before: the face round the hole leaned toward the wall — the streaks
        let before = MeshGeometry.flatShadedSmooth(vertices: verts, indices: tris, creaseDegrees: 180)
        XCTAssertLessThan(corner(before.normals, 3 * 3 + 1).z, 0.9)
    }

    // MARK: a rim's bevel: no spike — it blends with the face on one side and the wall on the other

    /// A step extruded along y (1 deep): a flat face (z = 1, x −2 … 0), a 45° bevel down to (0.3, 0.7), and a wall (x = 0.3)
    /// down to z = −1 — the small turned triangles round a hole's rim, between the face and the hole's wall.
    static func bevelledStep() -> (vertices: [Float], indices: [Int32]) {
        let profile: [SIMD2<Float>] = [SIMD2(-2, 1), SIMD2(0, 1), SIMD2(0.3, 0.7), SIMD2(0.3, -1)]   // x, z
        var v: [Float] = []
        for p in profile { v += [p.x, 0, p.y, p.x, 1, p.y] }   // vertex 2i at y = 0, 2i + 1 at y = 1
        var i: [Int32] = []
        for s in 0..<(profile.count - 1) {
            let p0 = Int32(2 * s), p1 = p0 + 1, q0 = p0 + 2, q1 = p0 + 3
            i += [p0, q0, q1, p0, q1, p1]
        }
        return (v, i)
    }

    /// ★ The gentler crease (his "white spikes" round the holes at 40°): the bevel's triangles meet the face and the wall at 45°
    /// each — within the crease angle — so their corners take the face's side at the face's edge and the wall's at the wall's
    /// edge (a soft turn, no flat facet of their own), while the face away from the bevel stays flat and the wall below it
    /// stays square. Red control: at 40° (the first try) every bevel corner keeps the bevel's own flat normal — the white spike.
    func testARimBevelBlendsWithBothSides() {
        let (verts, tris) = Self.bevelledStep()
        let own = simd_normalize(SIMD3<Float>(1, 0, 1))
        /// What is wrong with the shading at `degrees`: each bevel corner that keeps the bevel's own flat look or leans the
        /// wrong way, each face or wall corner away from the bevel that is not flat.
        func faults(_ degrees: Float) -> [String] {
            let smooth = MeshGeometry.flatShadedSmooth(vertices: verts, indices: tris, creaseDegrees: degrees)
            var out: [String] = []
            for c in 0..<smooth.vertexCount {
                let t = c / 3, v = Int(tris[c]), x = verts[3 * v], z = verts[3 * v + 2], n = corner(smooth.normals, c)
                if abs(simd_length(n) - 1) > 1e-5 { out.append("corner \(c): not a unit normal") }
                if t == 2 || t == 3 {   // the bevel's two triangles
                    if simd_length(n - own) < 0.1 { out.append("bevel corner \(c): its own flat normal (a spike)") }
                    if x < 0.15, n.z <= 0.8 { out.append("bevel corner \(c) at the face's edge: not toward the face") }
                    if x >= 0.15, n.x <= 0.8 { out.append("bevel corner \(c) at the wall's edge: not toward the wall") }
                }
                if x < -1, simd_length(n - SIMD3(0, 0, 1)) > 1e-5 { out.append("face corner \(c) away from the bevel: not flat") }
                if z < -0.5, simd_length(n - SIMD3(1, 0, 0)) > 1e-5 { out.append("wall corner \(c) below the bevel: not square") }
            }
            return out
        }
        XCTAssertEqual(faults(MeshGeometry.creaseDegrees), [], "★ the bevel blends with both sides; the face and the wall stay true")
        XCTAssertEqual(faults(40).filter { $0.contains("spike") }.count, 6, "red control: at 40° all six bevel corners keep the spike's flat normal")
    }

    // MARK: the viewer mesh: geometry untouched, only the shading changes

    func testTheSmoothViewerMeshKeepsItsGeometry() {
        let (verts, tris) = Self.cylinder()
        let flatMesh = ViewerMesh(vertices: verts, indices: tris, faceIDs: [])
        let smoothMesh = ViewerMesh(vertices: verts, indices: tris, faceIDs: [], smoothShaded: true)
        XCTAssertEqual(smoothMesh.positions, flatMesh.positions)
        XCTAssertEqual(smoothMesh.indices, flatMesh.indices)
        XCTAssertEqual(smoothMesh.flat.positions, flatMesh.flat.positions)
        XCTAssertNotEqual(smoothMesh.flat.normals, flatMesh.flat.normals, "the round wall is smooth, not faceted")
    }
}

// MARK: ★ The proof pictures: a real part, before and after, the same camera, dark (opt-in: CREASES_PICTURES=<dir>)

#if canImport(Metal)
extension ViewerCreaseTests {

    /// A binary STL, welded by exact position (as the core's meshes share their corners).
    static func readSTL(_ path: String) throws -> (vertices: [Float], indices: [Int32]) {
        let d = try Data(contentsOf: URL(fileURLWithPath: path))
        let n = d.withUnsafeBytes { Int($0.loadUnaligned(fromByteOffset: 80, as: UInt32.self).littleEndian) }
        guard d.count >= 84 + 50 * n else { throw XCTSkip("not a binary STL: \(path)") }
        var map: [SIMD3<UInt32>: Int32] = [:], verts: [Float] = [], idx: [Int32] = []
        d.withUnsafeBytes { raw in
            for t in 0..<n {
                for k in 0..<3 {
                    let o = 84 + 50 * t + 12 + 12 * k
                    let x = raw.loadUnaligned(fromByteOffset: o, as: UInt32.self), y = raw.loadUnaligned(fromByteOffset: o + 4, as: UInt32.self)
                    let z = raw.loadUnaligned(fromByteOffset: o + 8, as: UInt32.self), key = SIMD3(x, y, z)
                    if let j = map[key] { idx.append(j); continue }
                    let j = Int32(verts.count / 3)
                    map[key] = j
                    verts += [Float(bitPattern: x), Float(bitPattern: y), Float(bitPattern: z)]
                    idx.append(j)
                }
            }
        }
        return (verts, idx)
    }

    @MainActor
    func testCreasePictures() throws {
        guard let dir = ProcessInfo.processInfo.environment["CREASES_PICTURES"] else { throw XCTSkip("opt-in: CREASES_PICTURES") }
        let device = try XCTUnwrap(MTLCreateSystemDefaultDevice())
        let parts = (ProcessInfo.processInfo.environment["CREASES_STL"] ?? "").split(separator: ",").map(String.init)
        let views: [(String, Float, Float, Float, Float)] = (ProcessInfo.processInfo.environment["CREASES_VIEWS"] ?? "front:0.6:0.35:0.8:0.5")
            .split(separator: ",").compactMap { v in
                let f = v.split(separator: ":").map(String.init)
                guard f.count == 5, let az = Float(f[1]), let el = Float(f[2]), let z = Float(f[3]), let h = Float(f[4]) else { return nil }
                return (f[0], az, el, z, h)
            }
        let dark = MTLClearColor(red: 0.094, green: 0.094, blue: 0.114, alpha: 1)
        for path in parts {
            let (v, i) = try Self.readSTL(path)
            let name = URL(fileURLWithPath: path).deletingPathExtension().lastPathComponent
            // before (no crease), the first try (40°) and the crease as shipped; CREASES_VARIANTS="<name>:<degrees>,…" for others
            let variants: [(String, Float)] = ProcessInfo.processInfo.environment["CREASES_VARIANTS"].map { list in
                list.split(separator: ",").compactMap { v in
                    let f = v.split(separator: ":").map(String.init)
                    guard f.count == 2, let d = Float(f[1]) else { return nil }
                    return (f[0], d)
                }
            } ?? [("before", 180), ("40deg", 40), ("chosen", MeshGeometry.creaseDegrees)]
            for (when, deg) in variants {
                let mesh = ViewerMesh(vertices: v, indices: i, faceIDs: [], smoothShaded: true, creaseDegrees: deg)
                let mr = try XCTUnwrap(MeshRenderer(device: device))
                mr.setMesh(mesh)
                for (view, az, el, zoom, height) in views {
                    LatticeQuiltFrameProbe.aim(mr, mesh.bounds, azimuth: az, elevation: el, zoom: zoom, height: height)
                    let w = 1600, h = 1200
                    var px = try XCTUnwrap(mr.renderOffscreen(width: w, height: h, clear: dark, stage: false))
                    for j in stride(from: 0, to: px.count, by: 4) { px.swapAt(j, j + 2); px[j + 3] = 255 }
                    let url = URL(fileURLWithPath: dir).appendingPathComponent("\(name)-\(view)-\(when).png")
                    try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
                    try FlexibleBatchM2Tests.writePNG((px, w, h), to: url)
                    print("CREASES \(name) \(view) \(when): \(i.count / 3) triangles → \(url.path)")
                }
            }
        }
    }
}
#endif
