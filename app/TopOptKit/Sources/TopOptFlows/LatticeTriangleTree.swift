import Foundation
import simd

/// ★★ RELEASE 30 — A REAL CARVE'S LATTICE PREVIEW (his 12-13: "Yes. Absolutely fix this for R30").
///
/// The preview's distance fields (`LatticeBandFields.material`, `LatticePreviewOccupancy.signedDistance`) SCATTER every
/// triangle over a box of voxels padded by the band, keeping each voxel's least distance. That is ~500–700 point-triangle
/// tests per triangle wherever the triangles are smaller than a voxel — and a carve's finished shape is ~1.7 M triangles,
/// far finer than the preview's grid (128 across): 28 s on the Mac (Release) before any lattice is drawn, longer on an iPad.
///
/// This tree gives each voxel THE SAME ANSWER the scatter gives — the caller's own point-triangle routine and rounding,
/// the least value, ties to the lowest triangle index — while visiting only the triangles that can be within the band.
/// Why it is the same: every triangle within the band of a voxel lies in the scatter's padded box (the pad is at least the
/// band), so within the band both take the least over the same triangles; beyond the band both callers clamp to the far
/// value. A subtree is passed over only when its box is farther than the best so far plus a slack far above the routine's
/// rounding, so no triangle that could win (or tie) is skipped.
///
/// Which path runs is set by the scatter's own work (`useTree`), not by the shape: a carve's finished shape always takes the
/// tree, and so does any part whose work is over the budget — e.g. the Flexible preview's band of 6 voxels at 128 takes it
/// from ~35–40 k triangles. Either path gives the same answer, bit for bit (LatticeTriangleTreeTests).
struct LatticeTriangleTree {

    /// Tests only: force the tree (true) or the scatter (false) whatever the work; nil = by the work.
    nonisolated(unsafe) static var forced: Bool? = nil
    /// The scatter's point-triangle tests above which the tree is used (~0.5 s of scatter on the Mac, Release).
    static let scatterBudget = 100_000_000.0
    static func useTree(scatterWork: Double) -> Bool { forced ?? (scatterWork > scatterBudget) }

    private struct Node {
        var lo: SIMD3<Double>, hi: SIMD3<Double>
        var first: Int32      // inner: the left child (the right is first + 1); leaf: the first entry in `order`
        var count: Int32      // inner: 0; leaf: the number of triangles
    }
    private var nodes: [Node] = []
    private var order: [Int32] = []
    /// Rounding slack, mm: 1e-4 of the largest triangle and the largest coordinate — far above the error of a Float
    /// point-triangle distance (~1e-6 of them), so a box is passed over only when no triangle in it can win or tie.
    private var slackMM: Double = 0
    var isEmpty: Bool { order.isEmpty }

    /// `lo`/`hi`: each triangle's box; `keep`: the triangles the caller's scatter visits (in the same index space).
    init(lo triLo: [SIMD3<Double>], hi triHi: [SIMD3<Double>], keep: (Int) -> Bool, leafSize: Int = 4) {
        var ord: [Int32] = []
        ord.reserveCapacity(triLo.count)
        var largest = 0.0, far = 0.0
        for t in 0..<triLo.count where keep(t) {
            ord.append(Int32(t))
            largest = Swift.max(largest, simd_length(triHi[t] - triLo[t]))
            far = Swift.max(far, simd_reduce_max(simd_max(simd_abs(triLo[t]), simd_abs(triHi[t]))))
        }
        guard !ord.isEmpty else { return }
        slackMM = 1e-4 * (largest + far) + 1e-9
        let cen = triLo.indices.map { (triLo[$0] + triHi[$0]) * 0.5 }
        var nds: [Node] = []
        nds.reserveCapacity(ord.count + 2)   // midpoint leaves often hold fewer than leafSize: ~N nodes, so no doubling
        nds.append(Node(lo: .zero, hi: .zero, first: 0, count: 0))
        var work: [(node: Int, start: Int, end: Int)] = [(0, 0, ord.count)]
        while let (ni, s, e) = work.popLast() {
            var lo = SIMD3<Double>(repeating: .infinity), hi = SIMD3<Double>(repeating: -.infinity)
            var clo = lo, chi = hi
            for x in s..<e {
                let t = Int(ord[x])
                lo = simd_min(lo, triLo[t]); hi = simd_max(hi, triHi[t])
                clo = simd_min(clo, cen[t]); chi = simd_max(chi, cen[t])
            }
            nds[ni].lo = lo; nds[ni].hi = hi
            if e - s <= leafSize {
                nds[ni].first = Int32(s); nds[ni].count = Int32(e - s)
                continue
            }
            // the longest axis of the centres, split at its middle; an even split when they all sit on one side
            let ext = chi - clo
            let axis = ext.x >= ext.y && ext.x >= ext.z ? 0 : (ext.y >= ext.z ? 1 : 2)
            let cut = 0.5 * (clo[axis] + chi[axis])
            var m = s
            for x in s..<e where cen[Int(ord[x])][axis] < cut { ord.swapAt(x, m); m += 1 }
            if m == s || m == e { m = (s + e) / 2 }
            let left = nds.count
            nds.append(Node(lo: .zero, hi: .zero, first: 0, count: 0))
            nds.append(Node(lo: .zero, hi: .zero, first: 0, count: 0))
            nds[ni].first = Int32(left); nds[ni].count = 0
            work.append((left, s, m)); work.append((left + 1, m, e))
        }
        nodes = nds; order = ord
    }

    @inline(__always) private static func boxDist2(_ p: SIMD3<Double>, _ lo: SIMD3<Double>, _ hi: SIMD3<Double>) -> Double {
        let d = simd_max(simd_max(lo - p, p - hi), .zero)
        return simd_length_squared(d)
    }

    /// The least `d2(t)` over the kept triangles that may lie within `limitMM` of p, ties to the lowest index; nil when no
    /// triangle does. `d2` is the caller's own routine (the scatter's, with its rounding). `stack` is the caller's scratch.
    @inline(__always)
    func nearest(_ p: SIMD3<Double>, limitMM: Double, stack: inout [Int32], _ d2: (Int32) -> Float) -> (d2: Float, t: Int32)? {
        guard !nodes.isEmpty else { return nil }
        let slack = slackMM + 1e-4 * limitMM
        var cut = (limitMM + slack) * (limitMM + slack)
        var best = Float.greatestFiniteMagnitude, bestT: Int32 = -1
        stack.removeAll(keepingCapacity: true)
        stack.append(0)
        while let ni = stack.popLast() {
            let n = nodes[Int(ni)]
            if Self.boxDist2(p, n.lo, n.hi) > cut { continue }
            if n.count > 0 {
                for x in Int(n.first)..<Int(n.first + n.count) {
                    let t = order[x]
                    let d = d2(t)
                    if d < best || (d == best && t < bestT) {
                        best = d; bestT = t
                        let r = Double(best).squareRoot() + slack
                        cut = Swift.min(cut, r * r)
                    }
                }
            } else {
                let a = nodes[Int(n.first)], b = nodes[Int(n.first) + 1]
                let da = Self.boxDist2(p, a.lo, a.hi), db = Self.boxDist2(p, b.lo, b.hi)
                // the nearer child is visited first (pushed last)
                if da <= db { stack.append(n.first + 1); stack.append(n.first) }
                else { stack.append(n.first); stack.append(n.first + 1) }
            }
        }
        return bestT >= 0 ? (best, bestT) : nil
    }
}
