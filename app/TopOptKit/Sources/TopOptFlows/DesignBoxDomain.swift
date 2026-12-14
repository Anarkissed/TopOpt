// DesignBoxDomain — release 28 item f (his yes 11-30 ~20:30 EST, "Yes, add it to release 28"; docs/design/topology-loads/plan.md
// §8): ALL design boxes count. Grow-here pieces combine; keep-empty pieces cut out of them. No engine change.
//
// The engine takes ONE axis-aligned `design_box` (the grid it expands to) and any number of axis-aligned `keep_outs`: a voxel
// whose CENTRE lies in a keep-out is FrozenVoid; the part's own voxels always stay FrozenSolid (core expand_design_domain).
// The app sends:
//   * the design box = the axis-aligned bounds of every Positive row (boxes and cylinders);
//   * the keep-outs = every Negative BOX row as it is (by its id: an old project's keep-outs go out byte-identical), then
//     every voxel of the outer box that should not grow — outside every Positive row, or inside a Negative cylinder —
//     merged into as few boxes as a greedy x → y → z merge gives.
// The voxels are the run's own: the part's grid (origin at the part's bounds min, pitch = its longest extent / the run's
// resolution: core voxelize), extended by whole voxels as expand_design_domain extends it. Each merged keep-out is a union
// of whole voxels, so every voxel centre sits half a voxel inside or outside it: the engine's inclusive centre test can
// never land on its face. A run's voxels end up Active exactly inside (∪ Positives) − (∪ Negatives).
//
// Deterministic and ORDER-INDEPENDENT: nothing reads the rows' order. One Positive Box with Negative boxes (today's case)
// sends exactly today's job; no Positive row sends no design box, as today.

import Foundation
import simd
import TopOptKit

public struct DesignBoxRunDomain: Equatable, Sendable {
    public var box: TopOptKit.DesignBoxSpec?
    public var keepOuts: [TopOptKit.DesignBoxSpec]
}

/// The run's voxel lattice: centres at origin + (i + ½)·pitch, for any integer i.
public struct DesignBoxLattice: Equatable, Sendable {
    public let origin: SIMD3<Double>
    public let pitch: Double

    /// The part's grid at a run's resolution (core voxelize: the longest bounding extent / resolution, origin at its min).
    public init?(part: MeshBounds, resolution: Int) {
        guard !part.isEmpty, resolution > 0 else { return nil }
        let ext = SIMD3<Double>(part.max - part.min)
        let longest = max(ext.x, max(ext.y, ext.z))
        guard longest > 0 else { return nil }
        origin = SIMD3<Double>(part.min)
        pitch = longest / Double(resolution)
    }

    public init(origin: SIMD3<Double>, pitch: Double) { self.origin = origin; self.pitch = pitch }

    func center(_ i: SIMD3<Int>) -> SIMD3<Double> { origin + (SIMD3<Double>(i) + 0.5) * pitch }
}

extension DesignPrimitive {
    /// Whether a model-space point lies in this row (inclusive; a cylinder by its round section and its height).
    func contains(_ p: SIMD3<Double>) -> Bool {
        let lo = SIMD3<Double>(bounds.min), hi = SIMD3<Double>(bounds.max)
        guard p.x >= lo.x, p.x <= hi.x, p.y >= lo.y, p.y <= hi.y, p.z >= lo.z, p.z <= hi.z else { return false }
        guard shape == .cylinder else { return true }
        let (u, v) = crossAxes
        let c = (lo + hi) / 2
        let r = Double(diameter) / 2
        let du = p[u] - c[u], dv = p[v] - c[v]
        return du * du + dv * dv <= r * r
    }
}

extension DesignBoxModel {
    /// ★ Item f: what a run sends for the list, at the run's voxels (`lattice`). nil lattice (no part yet): the rows that
    /// need no voxels only — the bounds of the Positive rows and the Negative boxes.
    public func runDomain(lattice: DesignBoxLattice?) -> DesignBoxRunDomain {
        let positives = primitives.filter { $0.sign == .positive }
        guard let first = positives.first else { return DesignBoxRunDomain(box: nil, keepOuts: []) }
        let outer = positives.dropFirst().reduce(first.bounds) { $0.union($1.bounds) }
        let negativeBoxes = primitives.filter { $0.sign == .negative && $0.shape == .box }.sorted { $0.id < $1.id }
        var keepOuts = negativeBoxes.map { TopOptKit.DesignBoxSpec(min: SIMD3<Double>($0.bounds.min), max: SIMD3<Double>($0.bounds.max)) }
        let box = TopOptKit.DesignBoxSpec(min: SIMD3<Double>(outer.min), max: SIMD3<Double>(outer.max))
        // one Positive box covers the whole outer box and only Negative boxes cut it: nothing to add (today's job)
        let onlyBoxes = positives.count == 1 && first.shape == .box
            && !primitives.contains { $0.sign == .negative && $0.shape == .cylinder }
        guard !onlyBoxes, let lattice else { return DesignBoxRunDomain(box: box, keepOuts: keepOuts) }
        // the request is made each time the Optimize button draws (its "same inputs" check): the voxels are walked once per
        // list and lattice
        let key = DomainKey(rows: primitives, lattice: lattice)
        Self.cacheLock.lock()
        if let hit = Self.cache, hit.key == key { Self.cacheLock.unlock(); return hit.value }
        Self.cacheLock.unlock()
        keepOuts += Self.cutOuts(outer: box, positives: positives,
                                 negativeCylinders: primitives.filter { $0.sign == .negative && $0.shape == .cylinder },
                                 negativeBoxes: negativeBoxes, lattice: lattice)
        let value = DesignBoxRunDomain(box: box, keepOuts: keepOuts)
        Self.cacheLock.lock(); Self.cache = (key, value); Self.cacheLock.unlock()
        return value
    }

    /// ★ Item f: hold a DESIGN BOXES row and drag it — it moves to just before `before` (nil: the end). The run is the same
    /// in any order (`runDomain` reads no order); the order is the list's, saved.
    public mutating func move(_ id: Int, before: Int?) {
        guard id != before, let from = primitives.firstIndex(where: { $0.id == id }) else { return }
        var rest = primitives
        let row = rest.remove(at: from)
        let to = before.flatMap { b in rest.firstIndex { $0.id == b } } ?? rest.count
        rest.insert(row, at: to)
        if rest.map(\.id) != primitives.map(\.id) { primitives = rest }
    }

    private struct DomainKey: Equatable { let rows: [DesignPrimitive]; let lattice: DesignBoxLattice }
    nonisolated(unsafe) private static var cache: (key: DomainKey, value: DesignBoxRunDomain)?
    private static let cacheLock = NSLock()

    /// The voxels of the outer box that must stay empty — outside every Positive row, or inside a Negative cylinder (a
    /// Negative box is sent itself) — merged greedily x → y → z into boxes of whole voxels.
    static func cutOuts(outer: TopOptKit.DesignBoxSpec, positives: [DesignPrimitive], negativeCylinders: [DesignPrimitive],
                        negativeBoxes: [DesignPrimitive], lattice l: DesignBoxLattice) -> [TopOptKit.DesignBoxSpec] {
        // the voxels whose centre lies in the outer box (the only ones the engine classifies by the boxes)
        func range(_ a: Int) -> (Int, Int) {
            let lo = Int(((outer.min[a] - l.origin[a]) / l.pitch - 0.5).rounded(.up))
            let hi = Int(((outer.max[a] - l.origin[a]) / l.pitch - 0.5).rounded(.down))
            return (lo, hi)
        }
        let (x0, x1) = range(0), (y0, y1) = range(1), (z0, z1) = range(2)
        guard x1 >= x0, y1 >= y0, z1 >= z0 else { return [] }
        let nx = x1 - x0 + 1, ny = y1 - y0 + 1, nz = z1 - z0 + 1
        var out = [Bool](repeating: false, count: nx * ny * nz)
        func at(_ i: Int, _ j: Int, _ k: Int) -> Int { (k * ny + j) * nx + i }
        for k in 0..<nz { for j in 0..<ny { for i in 0..<nx {
            let c = l.center(SIMD3(x0 + i, y0 + j, z0 + k))
            if negativeBoxes.contains(where: { $0.contains(c) }) { continue }   // sent as it is
            let grows = positives.contains { $0.contains(c) } && !negativeCylinders.contains { $0.contains(c) }
            out[at(i, j, k)] = !grows
        } } }
        // greedy merge: a run along x, then rows of that run along y, then layers of that rectangle along z
        var taken = [Bool](repeating: false, count: out.count)
        var boxes: [TopOptKit.DesignBoxSpec] = []
        func free(_ i: Int, _ j: Int, _ k: Int) -> Bool { out[at(i, j, k)] && !taken[at(i, j, k)] }
        for k in 0..<nz { for j in 0..<ny { for i in 0..<nx where free(i, j, k) {
            var i1 = i
            while i1 + 1 < nx, free(i1 + 1, j, k) { i1 += 1 }
            var j1 = j
            rows: while j1 + 1 < ny {
                for ii in i...i1 where !free(ii, j1 + 1, k) { break rows }
                j1 += 1
            }
            var k1 = k
            layers: while k1 + 1 < nz {
                for jj in j...j1 { for ii in i...i1 where !free(ii, jj, k1 + 1) { break layers } }
                k1 += 1
            }
            for kk in k...k1 { for jj in j...j1 { for ii in i...i1 { taken[at(ii, jj, kk)] = true } } }
            let lo = l.origin + SIMD3<Double>(Double(x0 + i), Double(y0 + j), Double(z0 + k)) * l.pitch
            let hi = l.origin + SIMD3<Double>(Double(x0 + i1 + 1), Double(y0 + j1 + 1), Double(z0 + k1 + 1)) * l.pitch
            boxes.append(TopOptKit.DesignBoxSpec(min: lo, max: hi))
        } } }
        return boxes
    }
}
