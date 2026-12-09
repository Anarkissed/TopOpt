// FailureSpotPaint — ★ TO stage 5, section 7: what "Show me" lights on the part (his 10-24: "Please don't provide face numbers.
// I don't see face numbers. Show me"), and (release 29, his 12-08 ruling) where pieces of a result fell off.
//
// The place is core's: faces, the job's loads and anchors, or a box in model mm ("light up the part inside it"). The part's
// own triangles there are laid over in the spot colour with the Organic certify wizard's outline round them
// (OrganicSpotPaint.outline: a thin tube on the surface, depth-tested, so a covered outline is hidden); a box is drawn too, its
// faces faint and its edges solid. One drawing (position + premultiplied rgba, stride 7) for the viewer's spot pass
// (`MetalMeshView(spotFaces:)`), so the part keeps its own colours (anchor green, load red) everywhere else.
import Foundation
import simd

public enum FailureSpotPaint {
    /// The lit area's colour (the certify wizard's), a little see-through so the part's shading reads under it.
    static let fill = OrganicSpotPaint.fill
    static let fillAlpha: Float = 0.8
    /// The outline round it, and a box's edges.
    static let line = OrganicSpotPaint.line
    static let boxEdge = SIMD3<Float>(0.98, 0.55, 0.22)
    /// A box's faces: faint, so the part shows through.
    static let boxAlpha: Float = 0.14

    public struct Box: Equatable, Sendable {
        public var lo: SIMD3<Float>
        public var hi: SIMD3<Float>
        public init(lo: SIMD3<Float>, hi: SIMD3<Float>) { self.lo = simd_min(lo, hi); self.hi = simd_max(lo, hi) }
        public var centre: SIMD3<Float> { (lo + hi) / 2 }
    }

    /// The drawing, and what it lit.
    public struct Drawing: Equatable, Sendable {
        public var faces: [Float]
        public var litTriangles: Int
        /// The place's middle (model mm): where the view turns and the marker sits.
        public var centre: SIMD3<Float>
        /// Changes whenever the drawing does (the viewer re-uploads on it).
        public var key: Int
    }

    /// Triangles whose face id (the viewer's own, painted pieces included: `faceIDs`, one per triangle) the run knew as one of
    /// `runFaces` (`runFaceID`: the viewer's id → the id the run used).
    public static func lit(faceIDs: [Int32], runFaces: Set<Int>, runFaceID: (Int32) -> Int) -> [Bool] {
        guard !runFaces.isEmpty else { return [Bool](repeating: false, count: faceIDs.count) }
        var memo: [Int32: Bool] = [:]
        return faceIDs.map { f in
            if let m = memo[f] { return m }
            let on = runFaces.contains(runFaceID(f))
            memo[f] = on
            return on
        }
    }

    /// Triangles whose middle lies in `box`, grown a little (a voxel box sits a hair inside the part's skin, or across it); a
    /// box buried in the solid reaches out to the surface nearest it (the triangles as near as the nearest one, and a little).
    public static func lit(flatPositions p: [Float], inside box: Box) -> [Bool] {
        let triangles = p.count / 9
        guard triangles > 0 else { return [] }
        var lo = SIMD3<Float>(repeating: .greatestFiniteMagnitude), hi = -lo
        for v in 0..<(triangles * 3) { let q = SIMD3(p[v * 3], p[v * 3 + 1], p[v * 3 + 2]); lo = simd_min(lo, q); hi = simd_max(hi, q) }
        let step = max(simd_length(hi - lo) * 0.02, 0.5)
        // each triangle's middle: how far outside the box it lies (the largest of the three axes; 0 inside)
        var dist = [Float](repeating: 0, count: triangles)
        var nearest = Float.greatestFiniteMagnitude
        for t in 0..<triangles {
            let c = (SIMD3(p[9 * t], p[9 * t + 1], p[9 * t + 2]) + SIMD3(p[9 * t + 3], p[9 * t + 4], p[9 * t + 5])
                     + SIMD3(p[9 * t + 6], p[9 * t + 7], p[9 * t + 8])) / 3
            let out = simd_max(simd_max(box.lo - c, c - box.hi), SIMD3<Float>(repeating: 0))
            dist[t] = max(out.x, max(out.y, out.z))
            nearest = min(nearest, dist[t])
        }
        let reach = nearest <= step ? step : nearest + step
        return dist.map { $0 <= reach }
    }

    /// The drawing: the `lit` triangles laid just over the surface in the spot colour, their outline, and each box (faint
    /// faces, solid edges). `flatPositions`/`flatNormals`: the viewer's flat mesh (three vertices a triangle).
    public static func drawing(flatPositions p: [Float], flatNormals n: [Float], lit: [Bool], boxes: [Box] = []) -> Drawing {
        let triangles = min(p.count, n.count, lit.count * 9) / 9
        var lo = SIMD3<Float>(repeating: .greatestFiniteMagnitude), hi = -lo
        for v in 0..<(triangles * 3) { let q = SIMD3(p[v * 3], p[v * 3 + 1], p[v * 3 + 2]); lo = simd_min(lo, q); hi = simd_max(hi, q) }
        for b in boxes { lo = simd_min(lo, b.lo); hi = simd_max(hi, b.hi) }
        let diag = lo.x <= hi.x ? simd_length(hi - lo) : 1
        let lift = max(diag * 0.0015, 1e-3)   // over the surface, never inside it
        var out: [Float] = []
        let a = fillAlpha
        let c = SIMD4<Float>(fill.x * a, fill.y * a, fill.z * a, a)   // premultiplied
        func push(_ q: SIMD3<Float>, _ col: SIMD4<Float>) { out += [q.x, q.y, q.z, col.x, col.y, col.z, col.w] }
        var count = 0
        var sum = SIMD3<Float>(repeating: 0)
        for t in 0..<triangles where lit[t] {
            let nn = SIMD3(n[9 * t], n[9 * t + 1], n[9 * t + 2])
            let off = nn.x.isFinite && simd_length(nn) > 0.5 ? simd_normalize(nn) * lift : .zero
            for k in 0..<3 {
                let q = SIMD3(p[9 * t + 3 * k], p[9 * t + 3 * k + 1], p[9 * t + 3 * k + 2])
                sum += q
                push(q + off, c)
            }
            count += 1
        }
        if count > 0 {
            out += OrganicSpotPaint.outline(flatPositions: Array(p.prefix(triangles * 9)), flatNormals: Array(n.prefix(triangles * 9)),
                                            painted: Array(lit.prefix(triangles)), colour: line)
        }
        let r = max(diag * OrganicSpotPaint.tubeShare * 1.2, 1e-3)
        for b in boxes { out += boxFaces(b, radius: r) }
        let centre: SIMD3<Float> = count > 0 ? sum / Float(count * 3)
            : boxes.isEmpty ? (lo.x <= hi.x ? (lo + hi) / 2 : .zero) : boxes.map(\.centre).reduce(.zero, +) / Float(boxes.count)
        var h = Hasher()
        h.combine(count); h.combine(out.count); h.combine(triangles); h.combine(boxes.count)
        for b in boxes { h.combine(b.lo.x); h.combine(b.lo.y); h.combine(b.lo.z); h.combine(b.hi.x); h.combine(b.hi.y); h.combine(b.hi.z) }
        return Drawing(faces: out, litTriangles: count, centre: centre, key: h.finalize())
    }

    /// Boxes alone (release 29: where pieces of a result fell off — they are not in its mesh), their edges sized for a part
    /// `partDiagonal` mm across. No pass over the mesh: cheap enough for every body pass of the results screen.
    public static func drawing(boxes: [Box], partDiagonal diag: Float) -> Drawing {
        let r = max(diag * OrganicSpotPaint.tubeShare * 1.2, 1e-3)
        var out: [Float] = []
        for b in boxes { out += boxFaces(b, radius: r) }
        var h = Hasher()
        h.combine(out.count)
        for b in boxes { h.combine(b.lo.x); h.combine(b.lo.y); h.combine(b.lo.z); h.combine(b.hi.x); h.combine(b.hi.y); h.combine(b.hi.z) }
        let centre = boxes.isEmpty ? SIMD3<Float>(repeating: 0) : boxes.map(\.centre).reduce(.zero, +) / Float(boxes.count)
        return Drawing(faces: out, litTriangles: 0, centre: centre, key: h.finalize())
    }

    /// A box: its six faces faint, its twelve edges as square tubes of radius `r`.
    static func boxFaces(_ b: Box, radius r: Float) -> [Float] {
        var out: [Float] = []
        let fa = boxAlpha
        let fc = SIMD4<Float>(fill.x * fa, fill.y * fa, fill.z * fa, fa)
        let ec = SIMD4<Float>(boxEdge.x, boxEdge.y, boxEdge.z, 1)
        func push(_ q: SIMD3<Float>, _ col: SIMD4<Float>) { out += [q.x, q.y, q.z, col.x, col.y, col.z, col.w] }
        func quad(_ p0: SIMD3<Float>, _ p1: SIMD3<Float>, _ p2: SIMD3<Float>, _ p3: SIMD3<Float>, _ col: SIMD4<Float>) {
            push(p0, col); push(p1, col); push(p2, col); push(p0, col); push(p2, col); push(p3, col)
        }
        let l = b.lo, h = b.hi
        let corner = (0..<8).map { i in SIMD3<Float>(i & 1 == 0 ? l.x : h.x, i & 2 == 0 ? l.y : h.y, i & 4 == 0 ? l.z : h.z) }
        // faces: -x +x -y +y -z +z
        for f in [[0, 2, 6, 4], [1, 3, 7, 5], [0, 1, 5, 4], [2, 3, 7, 6], [0, 1, 3, 2], [4, 5, 7, 6]] {
            quad(corner[f[0]], corner[f[1]], corner[f[2]], corner[f[3]], fc)
        }
        // edges: each pair of corners one bit apart
        for i in 0..<8 {
            for bit in [1, 2, 4] where i & bit == 0 {
                let a = corner[i], z = corner[i | bit]
                let axis = bit == 1 ? 0 : bit == 2 ? 1 : 2
                var u = SIMD3<Float>(repeating: 0), w = SIMD3<Float>(repeating: 0)
                u[(axis + 1) % 3] = r; w[(axis + 2) % 3] = r
                let ring = [u + w, u - w, -u - w, -u + w]
                for k in 0..<4 { quad(a + ring[k], a + ring[(k + 1) % 4], z + ring[(k + 1) % 4], z + ring[k], ec) }
            }
        }
        return out
    }
}
