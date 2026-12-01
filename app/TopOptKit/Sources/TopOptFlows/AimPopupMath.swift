// AimPopupMath — track "Loads and lists" §6 (his go 2026-11-30): the aim pop-up's geometry, pure.
//
// His words: "for the 2D view, make it a pop-up that fills most of the screen, with a ghost outline of the actual 3d model",
// "Let the start-point be an estimate of where the app thinks the load will be", "There should be detents at every 45°",
// "I think having the *option* to switch to a second side view is a good call."
//
// A side view is flat (orthographic): the camera looks along `look`, with `right` and `up` on the screen. The first side is,
// of the six model views, the one looking most across the load's direction that sees its faces best; "Other side" turns it
// 90° about the load's direction. In a side, the handle sets the direction's part in the screen's plane (45° detents, snapping
// when near and free between); the part along the look is kept, so the two sides set the full 3D direction between them.

import Foundation
import simd
import TopOptKit

public struct AimSide: Equatable, Sendable {
    /// The direction the camera looks (unit, model frame).
    public let look: SIMD3<Float>
    public let right: SIMD3<Float>
    public let up: SIMD3<Float>

    /// A side looking along `look`, its `up` the part's up (`preferredUp`) made square to it, else the most square model axis.
    public init(look l: SIMD3<Float>, preferredUp: SIMD3<Float>) {
        let look = simd_normalize(l)
        var u = preferredUp - simd_dot(preferredUp, look) * look
        if simd_length(u) < 1e-3 {
            let axes: [SIMD3<Float>] = [SIMD3(0, 0, 1), SIMD3(0, 1, 0), SIMD3(1, 0, 0)]
            let a = axes.min { abs(simd_dot($0, look)) < abs(simd_dot($1, look)) }!
            u = a - simd_dot(a, look) * look
        }
        up = simd_normalize(u)
        self.look = look
        right = simd_cross(up, -look)
    }

    /// A model point on this side's screen plane (x right, y up; model mm).
    public func project(_ p: SIMD3<Float>) -> SIMD2<Float> { SIMD2(simd_dot(p, right), simd_dot(p, up)) }
}

public enum AimPopupMath {
    /// The handle snaps onto a multiple of 45° when it is this near (free between).
    public static let detentStepDeg: Float = LoadAimMath.detentStepDeg   // ★ release 28: one set of detents, the main view's too
    public static let detentSnapDeg: Float = LoadAimMath.detentSnapDeg

    /// The six model views, by the way each looks: along −Y, +X, +Y, −X (the four round the part), −Z (from above), +Z.
    public static let sixLooks: [SIMD3<Float>] = [SIMD3(0, -1, 0), SIMD3(1, 0, 0), SIMD3(0, 1, 0), SIMD3(-1, 0, 0),
                                                  SIMD3(0, 0, -1), SIMD3(0, 0, 1)]

    /// The first side: the six views ranked by how far across the load's direction `d` they look (|look·d| smallest), ties
    /// (within 1e-3) broken by how much of the load's faces each sees (`seen`, larger first), then in `sixLooks` order.
    public static func firstSide(load d: SIMD3<Float>, up: SIMD3<Float>, seen: (SIMD3<Float>) -> Float) -> AimSide {
        let dd = simd_length(d) > 1e-6 ? simd_normalize(d) : SIMD3<Float>(0, 0, -1)
        let across = sixLooks.map { abs(simd_dot($0, dd)) }
        let best = across.min() ?? 0
        let tied = sixLooks.indices.filter { across[$0] <= best + 1e-3 }
        let pick = tied.count == 1 ? tied[0] : tied.max { a, b in
            let sa = seen(sixLooks[a]), sb = seen(sixLooks[b])
            return sa != sb ? sa < sb : a > b   // more seen wins; then the earlier view
        }!
        return AimSide(look: sixLooks[pick], preferredUp: up)
    }

    /// "Other side": `side` turned 90° about the load's direction `d`.
    public static func otherSide(_ side: AimSide, around d: SIMD3<Float>, up: SIMD3<Float>) -> AimSide {
        let a = simd_length(d) > 1e-6 ? simd_normalize(d) : side.up
        let q = simd_quatf(angle: .pi / 2, axis: a)
        return AimSide(look: q.act(side.look), preferredUp: up)
    }

    /// An angle (degrees) snapped onto the nearest multiple of 45° when within `detentSnapDeg`, else as it is.
    public static func detent(_ deg: Float) -> Float {
        let n = (deg / detentStepDeg).rounded() * detentStepDeg
        return abs(deg - n) <= detentSnapDeg ? n : deg
    }

    /// The direction after the handle is dragged to `handle` (screen plane, model mm) with the arrow anchored at `anchor`:
    /// the in-plane part points from the handle to the anchor when the arrow's tip is at the anchor (a Push), else from the
    /// anchor to the handle; its angle takes the 45° detents; the part along the look is kept from `current`.
    public static func aimed(current: SIMD3<Float>, side: AimSide, handle: SIMD2<Float>, anchor: SIMD2<Float>,
                             tipAtAnchor: Bool) -> SIMD3<Float>? {
        let v = tipAtAnchor ? anchor - handle : handle - anchor
        guard simd_length(v) > 1e-6 else { return nil }
        let deg = detent(atan2(v.y, v.x) * 180 / .pi) * .pi / 180
        let c = simd_length(current) > 1e-6 ? simd_normalize(current) : side.right
        let w = max(-1, min(1, simd_dot(c, side.look)))
        let inPlane = (1 - w * w).squareRoot()
        return simd_normalize(inPlane * (cos(deg) * side.right + sin(deg) * side.up) + w * side.look)
    }

    /// The in-plane angle (degrees) of a direction on a side (0 = right, 90 = up), and how much of it lies in the plane.
    public static func screenAngle(_ d: SIMD3<Float>, side: AimSide) -> (deg: Float, inPlane: Float) {
        let p = side.project(d)
        return (atan2(p.y, p.x) * 180 / .pi, simd_length(p))
    }

    /// The ghost outline: the part's edges that draw its shape from this side — the edges between two faces of the part, the
    /// open edges, the creases sharper than `creaseDeg` and the silhouette — as segments on the side's plane (model mm).
    public static func outline(_ mesh: ViewerMesh, side: AimSide, creaseDeg: Float = 30) -> [(SIMD2<Float>, SIMD2<Float>)] {
        struct Key: Hashable { let a: SIMD3<Int32>, b: SIMD3<Int32> }
        let pos = mesh.positions, idx = mesh.indices
        let q: Float = 1e3   // micrometres: welds the copies a STEP tessellation makes at face borders
        func p(_ k: UInt32) -> SIMD3<Float> { let b = Int(k) * 3; return SIMD3(pos[b], pos[b + 1], pos[b + 2]) }
        func key(_ v: SIMD3<Float>) -> SIMD3<Int32> { SIMD3(Int32((v.x * q).rounded()), Int32((v.y * q).rounded()), Int32((v.z * q).rounded())) }
        var edges: [Key: (n: SIMD3<Float>, face: Int32, count: Int, crease: Bool)] = [:]
        var t = 0
        let cosCrease = cos(creaseDeg * .pi / 180)
        while t + 2 < idx.count {
            let tri = t / 3
            let a = p(idx[t]), b = p(idx[t + 1]), c = p(idx[t + 2])
            let cr = simd_cross(b - a, c - a)
            let l = simd_length(cr)
            t += 3
            guard l > 1e-12 else { continue }
            let n = cr / l
            let f: Int32 = tri < mesh.faceIDs.count ? mesh.faceIDs[tri] : -1
            for (u, v) in [(a, b), (b, c), (c, a)] {
                let ku = key(u), kv = key(v)
                let k = (ku.x, ku.y, ku.z) < (kv.x, kv.y, kv.z) ? Key(a: ku, b: kv) : Key(a: kv, b: ku)
                if var e = edges[k] {
                    let silhouette = (simd_dot(e.n, side.look) < 0) != (simd_dot(n, side.look) < 0)
                    e.crease = e.crease || e.face != f || simd_dot(e.n, n) < cosCrease || silhouette
                    e.count += 1
                    edges[k] = e
                } else {
                    edges[k] = (n, f, 1, false)
                }
            }
        }
        var out: [(SIMD2<Float>, SIMD2<Float>)] = []
        out.reserveCapacity(edges.count / 4)
        for (k, e) in edges where e.count == 1 || e.crease {
            let a = SIMD3<Float>(Float(k.a.x), Float(k.a.y), Float(k.a.z)) / q
            let b = SIMD3<Float>(Float(k.b.x), Float(k.b.y), Float(k.b.z)) / q
            out.append((side.project(a), side.project(b)))
        }
        return out
    }

    /// The load's faces' triangles on the side's plane (the highlight).
    public static func faceTriangles(_ mesh: ViewerMesh, faces: Set<FaceID>, side: AimSide) -> [[SIMD2<Float>]] {
        guard !faces.isEmpty else { return [] }
        var out: [[SIMD2<Float>]] = []
        let pos = mesh.positions, idx = mesh.indices
        func p(_ k: UInt32) -> SIMD3<Float> { let b = Int(k) * 3; return SIMD3(pos[b], pos[b + 1], pos[b + 2]) }
        var t = 0
        while t + 2 < idx.count {
            let tri = t / 3
            if tri < mesh.faceIDs.count, faces.contains(mesh.faceIDs[tri]) {
                out.append([side.project(p(idx[t])), side.project(p(idx[t + 1])), side.project(p(idx[t + 2]))])
            }
            t += 3
        }
        return out
    }

    /// How much of the load's faces a view looking along `look` sees: their sample points (up to 8 triangle centres) that no
    /// other triangle hides toward the viewer, plus how squarely their area faces it (a tie-break for flat faces seen edge-on).
    public static func seen(_ mesh: ViewerMesh, faces: Set<FaceID>, look: SIMD3<Float>) -> Float {
        let pos = mesh.positions, idx = mesh.indices
        func p(_ k: UInt32) -> SIMD3<Float> { let b = Int(k) * 3; return SIMD3(pos[b], pos[b + 1], pos[b + 2]) }
        var samples: [SIMD3<Float>] = []
        var facing: Float = 0, area: Float = 0
        var t = 0
        while t + 2 < idx.count {
            let tri = t / 3
            if tri < mesh.faceIDs.count, faces.contains(mesh.faceIDs[tri]) {
                let a = p(idx[t]), b = p(idx[t + 1]), c = p(idx[t + 2])
                let cr = simd_cross(b - a, c - a)
                facing += max(0, simd_dot(cr, -look)) / 2
                area += simd_length(cr) / 2
                if samples.count < 64 { samples.append((a + b + c) / 3) }
            }
            t += 3
        }
        guard !samples.isEmpty else { return 0 }
        let step = max(1, samples.count / 8)
        let picks = stride(from: 0, to: samples.count, by: step).map { samples[$0] }.prefix(8)
        let eps = max(mesh.bounds.radius, 1) * 1e-4
        var clear = 0
        for s in picks {
            let o = s - look * eps   // toward the viewer
            var hidden = false
            t = 0
            while t + 2 < idx.count, !hidden {
                let tri = t / 3
                if tri >= mesh.faceIDs.count || !faces.contains(mesh.faceIDs[tri]) {
                    if rayHits(o, -look, p(idx[t]), p(idx[t + 1]), p(idx[t + 2])) { hidden = true }
                }
                t += 3
            }
            if !hidden { clear += 1 }
        }
        return Float(clear) / Float(picks.count) + (area > 0 ? facing / area : 0) * 0.5
    }

    /// Möller–Trumbore: whether the ray from `o` along `d` crosses the triangle ahead of it.
    static func rayHits(_ o: SIMD3<Float>, _ d: SIMD3<Float>, _ a: SIMD3<Float>, _ b: SIMD3<Float>, _ c: SIMD3<Float>) -> Bool {
        let e1 = b - a, e2 = c - a
        let h = simd_cross(d, e2)
        let det = simd_dot(e1, h)
        guard abs(det) > 1e-12 else { return false }
        let f = 1 / det
        let s = o - a
        let u = f * simd_dot(s, h)
        guard u >= 0, u <= 1 else { return false }
        let q = simd_cross(s, e1)
        let v = f * simd_dot(d, q)
        guard v >= 0, u + v <= 1 else { return false }
        return f * simd_dot(e2, q) > 1e-6
    }
}
