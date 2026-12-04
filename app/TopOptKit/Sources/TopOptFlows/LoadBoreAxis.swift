// LoadBoreAxis — track "Loads and lists" step 1 (his go 2026-11-30; docs/design/topology-loads/plan.md §1).
//
// A Push or Pull on a screw hole: the hole's walls face every way, so the mean of their normals is a direction no face has
// and the load was refused. A bore still has ONE direction a push can take: its axis, the direction its wall normals do
// not vary along. That is the least-variance direction of the area-weighted normals, the smallest eigenvector of
// Σ a·n·nᵀ over the group's triangles. Works on any imported mesh (STEP faces or STL pseudo-faces): it reads triangles only.
//
// Sense (plan §1): the faces' own axial normals decide when they can (a chamfer, a counterbore floor or a blind hole's
// bottom all face out of the hole's mouth, so a push goes in through the mouth); else the push heads toward the part's
// bounding-box centre; a tie pushes −Z (then −Y, then −X when the axis lies flat to Z).
//
// Two plain opposite flat faces are NOT a bore: their normals vary along one direction only, so the least-variance axis
// is not defined (two equal smallest eigenvalues). They keep today's refusal.

import Foundation
import simd
import TopOptKit

public enum LoadBoreAxis {
    /// The middle eigenvalue (of Σ a·n·nᵀ / Σ a, trace 1) a bore needs: its normals spread around the axis. A cylinder
    /// reads 0.5; two opposite flat faces read 0.
    public static let spreadFloor: Float = 0.15
    /// The smallest eigenvalue must sit at most this fraction of the middle one, so the axis is clearly the least-varying
    /// direction (a cylinder reads 0; a sphere-like patch reads ~1).
    public static let axisRatioCeiling: Float = 0.5
    /// The share of the faces' area-weighted normal sum along the axis that decides the sense (a chamfer or counterbore).
    public static let senseFloor: Float = 0.01

    /// The result: the bore's OUTWARD axis (the direction its mouth faces, the "face normal" a Push presses against),
    /// unit, in the model frame; and the faces' area-weighted centroid.
    public struct Bore: Equatable, Sendable {
        public let outward: SIMD3<Float>
        public let centroid: SIMD3<Float>
    }

    /// The bore of `faces` in `mesh`, or nil when their normals do not define one axis (or there are no triangles).
    public static func bore(faces: Set<FaceID>, in mesh: ViewerMesh) -> Bore? {
        guard !faces.isEmpty, !mesh.faceIDs.isEmpty else { return nil }
        var m = simd_float3x3(0)
        var sumN = SIMD3<Float>.zero
        var sumC = SIMD3<Float>.zero
        var total: Float = 0
        let idx = mesh.indices, pos = mesh.positions, vc = mesh.vertexCount
        func p(_ k: UInt32) -> SIMD3<Float> { let b = Int(k) * 3; return SIMD3(pos[b], pos[b + 1], pos[b + 2]) }
        var t = 0
        while t + 2 < idx.count {
            let tri = t / 3
            defer { t += 3 }
            guard tri < mesh.faceIDs.count, faces.contains(mesh.faceIDs[tri]),
                  Int(idx[t]) < vc, Int(idx[t + 1]) < vc, Int(idx[t + 2]) < vc else { continue }
            let p0 = p(idx[t]), p1 = p(idx[t + 1]), p2 = p(idx[t + 2])
            let c = simd_cross(p1 - p0, p2 - p0)
            let l = simd_length(c)
            guard l > 1e-12 else { continue }
            let a = l * 0.5, n = c / l
            m += a * simd_float3x3(columns: (n * n.x, n * n.y, n * n.z))
            sumN += a * n
            sumC += a * (p0 + p1 + p2) / 3
            total += a
        }
        guard total > 0 else { return nil }
        let (values, vectors) = symmetricEigen(m * (1 / total))
        // ascending: values[0] the least-variance direction
        guard values[1] >= spreadFloor, values[0] <= axisRatioCeiling * values[1] else { return nil }
        var axis = simd_normalize(vectors[0])
        let centroid = sumC / total
        let s = simd_dot(sumN / total, axis)
        let outward: SIMD3<Float>
        if abs(s) > senseFloor {
            outward = s > 0 ? axis : -axis                       // the mouth faces where the axial normals point
        } else {
            let toCentre = simd_dot(mesh.bounds.center - centroid, axis)
            if abs(toCentre) > 1e-3 * max(mesh.bounds.radius, 1e-6) {
                outward = toCentre > 0 ? -axis : axis            // the push heads toward the centre: outward is away
            } else {
                // a tie: the push goes −Z, then −Y, then −X (the first component the axis has)
                for i in [2, 1, 0] where abs(axis[i]) > 1e-3 { if axis[i] < 0 { axis = -axis }; break }
                outward = axis                                   // push = −outward has a negative component there
            }
        }
        return Bore(outward: outward, centroid: centroid)
    }

    /// Eigen-decomposition of a symmetric 3×3 (cyclic Jacobi), sorted ascending by value.
    static func symmetricEigen(_ m0: simd_float3x3) -> ([Float], [SIMD3<Float>]) {
        var a = [[Double]](repeating: [0, 0, 0], count: 3)
        for i in 0..<3 { for j in 0..<3 { a[i][j] = Double(m0[j][i]) } }
        var v: [[Double]] = [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
        for _ in 0..<50 {
            let off = a[0][1] * a[0][1] + a[0][2] * a[0][2] + a[1][2] * a[1][2]
            if off < 1e-24 { break }
            for (p, q) in [(0, 1), (0, 2), (1, 2)] where abs(a[p][q]) > 1e-18 {
                let theta = (a[q][q] - a[p][p]) / (2 * a[p][q])
                let tt = (theta >= 0 ? 1.0 : -1.0) / (abs(theta) + (theta * theta + 1).squareRoot())
                let c = 1 / (tt * tt + 1).squareRoot(), s = tt * c
                for k in 0..<3 {
                    let akp = a[k][p], akq = a[k][q]
                    a[k][p] = c * akp - s * akq; a[k][q] = s * akp + c * akq
                }
                for k in 0..<3 {
                    let apk = a[p][k], aqk = a[q][k]
                    a[p][k] = c * apk - s * aqk; a[q][k] = s * apk + c * aqk
                }
                for k in 0..<3 {
                    let vkp = v[k][p], vkq = v[k][q]
                    v[k][p] = c * vkp - s * vkq; v[k][q] = s * vkp + c * vkq
                }
            }
        }
        let order = [0, 1, 2].sorted { a[$0][$0] < a[$1][$1] }
        return (order.map { Float(a[$0][$0]) },
                order.map { SIMD3<Float>(Float(v[0][$0]), Float(v[1][$0]), Float(v[2][$0])) })
    }
}
