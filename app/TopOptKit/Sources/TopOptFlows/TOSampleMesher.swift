// TOSampleMesher.swift — ★ release 30, the live TO Setup sample: the shapes the sample shows (Builder B).
//
// Every shape is the ENGINE's: a real frame is meshed by its own marching cubes exactly as step 20's carve_frame_mesh draws
// it; between two real frames the sample shows the two frames' values blended (the glide, his 12-10 "animate between the
// engine's real steps, smooth"), meshed by the same marching cubes; the opening pour grows the first real frame out from
// his plates (his 12-10: "the starting animation will be *adding* the mass onto the part"). His drawn parts are shown with
// every frame (a frame "as shown" is trimmed under them), and the whole stands Z-up in the Y-up viewer as the bracket did.
import Foundation
import simd
import TopOptKit

/// The bracket is Z-up (as core runs it, the wall at y = 0, the arm along +y); the viewer is Y-up. Up stays up and the arm's
/// side faces the camera's first view, so the space under the arm, where the engine grows, is in view: (x, y, z) → (−x, z, y),
/// a proper turn (TOSettingsSample.facingTheCamera, the sample's turn since release 28).
enum TOSampleTurn {
    static func apply(_ p: [Float]) -> [Float] { TOSettingsSample.facingTheCamera(p) }
}

extension ViewerMesh {
    /// Two meshes as one, each part's buffers kept as they were made (no normals or shading worked out again): his drawn
    /// parts, made once, with each frame's surface.
    init(joining a: ViewerMesh, _ b: ViewerMesh) {
        let offset = UInt32(a.vertexCount)
        positions = a.positions + b.positions
        normals = a.normals + b.normals
        indices = a.indices + b.indices.map { $0 + offset }
        faceIDs = []
        faceGeometry = []
        pseudoFaces = false
        flat = FlatMesh(positions: a.flat.positions + b.flat.positions, normals: a.flat.normals + b.flat.normals)
        if a.bounds.isEmpty { bounds = b.bounds } else if b.bounds.isEmpty { bounds = a.bounds } else {
            bounds = MeshBounds(min: simd_min(a.bounds.min, b.bounds.min), max: simd_max(a.bounds.max, b.bounds.max), isEmpty: false)
        }
        signature = ViewerMeshSignature(joining: a.signature, b.signature)
    }
}

extension ViewerMeshSignature {
    /// Two meshes' signatures as one, without reading their arrays again. ★ The glide's cost (TOSampleScreenTests,
    /// testWhatAGlideShapeCosts): hashing his drawn parts' 37k triangles again for every shape took 385 ms in a debug build
    /// (the join) of the ~480 ms a shape cost; folding the two parts' own hashes is constant time. The same two parts always
    /// give the same signature, another part (another frame's surface) another one.
    init(joining a: ViewerMeshSignature, _ b: ViewerMeshSignature) {
        func fold(_ words: [UInt64]) -> UInt64 {
            var h: UInt64 = 1469598103934665603
            for w in words { var x = w; for _ in 0 ..< 8 { h ^= x & 0xFF; h = h &* 1099511628211; x >>= 8 } }
            return h
        }
        let counts = [UInt64(a.vertexCount), UInt64(a.triangleCount), UInt64(b.vertexCount), UInt64(b.triangleCount)]
        vertexCount = a.vertexCount + b.vertexCount
        triangleCount = a.triangleCount + b.triangleCount
        contentHash = fold(counts + [a.contentHash, b.contentHash])
        topologyHash = fold(counts + [a.topologyHash, b.topologyHash])
    }
}

/// The sample's shapes, made off the main thread (the player's source of frames and shapes, TOSampleSource). One per page;
/// it keeps the frames' values it has read (a glide reads the same two frames many times) and the parts it has drawn.
actor TOSampleMesher: TOSampleSource {
    private struct Key: Hashable { let url: URL; let index: Int; let shown: Bool }
    private var values: [Key: [Double]] = [:]
    private var order: [Key] = []
    private var grids: [URL: CarveFrameGrid] = [:]
    /// The parts drawn (each run's drawn parts, the finishes' files, the bundled bracket), the most recent last.
    private var drawn: [URL: ViewerMesh] = [:]
    private var drawnOrder: [URL] = []
    private var pourDistance: [URL: (d: [Double], reach: Double)] = [:]
    /// About 30 MB at the sample's grid (23 × 32 × 32 cubes, 8 bytes each).
    static let keepValues = 160
    /// The parts kept (review 16: an LRU, so a long session of Refreshes and finishes never grows it): his drawn parts and
    /// a finish's file for each of up to 5 versions, with room to spare.
    static let keepParts = 12

    /// A version's frames written so far: the engine's listing (incremental: its reader reads only the records written
    /// since). Off the main actor and off this actor, so a read never waits behind a shape being made.
    nonisolated func frames(_ reel: TOSampleReel) async -> [CarveFrameSummary]? {
        (try? TopOptKit.carveFrames(at: reel.framesURL.path))?.frames
    }

    /// The bracket alone: the bundled drawing (TOSampleRecipe.modelURL, the file the sample carves).
    func bare() -> ViewerMesh? {
        TOSampleRecipe.modelURL.flatMap { drawnPart($0) }
    }

    /// The surface the sample shows at `position` along a version's frames (TOSampleMotion.position): the bare bracket
    /// (≤ −1), the pour (−1…0), a real frame (k), or the glide between two (k.t). ★ Review 5: his drawn parts are the run's
    /// drawn_parts.stl, written only when the worker first brings the run in; until then the bundled bracket stands in, so
    /// "the bare bracket appears" (plan 1 section 2) the moment Refresh is pressed.
    func mesh(_ v: TOSampleReel, position: Double, frameCount: Int, finished: URL? = nil) throws -> ViewerMesh? {
        if let finished, let whole = drawnPart(finished) { return whole }   // the finish's file: the whole part, rounded
        let part = v.drawnPartsURL.flatMap { drawnPart($0) } ?? bare()
        guard frameCount > 0, position > -1 else { return part }
        let url = v.framesURL
        let field: [Double]
        let grid: CarveFrameGrid
        if position < 0 {
            (field, grid) = try pour(url, progress: TOSampleMotion.ease(position + 1))
        } else {
            let p = min(position, Double(frameCount - 1))
            let k = Int(p.rounded(.down)), t = p - Double(k)
            let a = try read(url, k)
            grid = a.grid
            if t < 1e-6 || k + 1 >= frameCount {
                field = a.values
            } else {
                let b = try read(url, k + 1)
                field = Self.blend(a.values, b.values, t)
            }
        }
        let surface = try TopOptKit.carveFieldMesh(grid, values: field)
        let shape = ViewerMesh(vertices: TOSampleTurn.apply(surface.vertices), indices: surface.indices, faceIDs: [],
                               smoothShaded: true)
        guard let part else { return shape }
        return ViewerMesh(joining: part, shape)
    }

    /// A new run under the same paths (a Refresh): forget what was read of the old one.
    func forget(_ url: URL) {
        values = values.filter { $0.key.url != url }
        order.removeAll { $0.url == url }
        grids[url] = nil
        pourDistance[url] = nil
    }

    // MARK: the frames' values

    private func read(_ url: URL, _ k: Int, shown: Bool = true) throws -> (grid: CarveFrameGrid, values: [Double]) {
        let key = Key(url: url, index: k, shown: shown)
        if let v = values[key], let g = grids[url] {
            order.removeAll { $0 == key }; order.append(key)
            return (g, v)
        }
        let f = try TopOptKit.carveFrameField(at: url.path, index: k, shown: shown)
        grids[url] = f.grid
        values[key] = f.values
        order.append(key)
        while order.count > Self.keepValues { values[order.removeFirst()] = nil }
        return (f.grid, f.values)
    }

    /// (1 − t)·a + t·b, cube by cube.
    static func blend(_ a: [Double], _ b: [Double], _ t: Double) -> [Double] {
        guard a.count == b.count else { return t < 0.5 ? a : b }
        var out = [Double](repeating: 0, count: a.count)
        let s = 1 - t
        for i in 0 ..< a.count { out[i] = s * a[i] + t * b[i] }
        return out
    }

    // MARK: the opening pour

    /// The first real frame grown out from his plates: `progress` 0 is the bare bracket (no plastic added), 1 the first
    /// frame exactly. The plastic spreads through the first frame's own shape, nearest his plates first.
    private func pour(_ url: URL, progress: Double) throws -> ([Double], CarveFrameGrid) {
        let first = try read(url, 0)
        let (d, reach) = try pourOrder(url, first)
        return (Self.poured(first.values, distance: d, reach: reach, progress: progress), first.grid)
    }

    /// The front's soft edge, in cubes: the surface at 0.5 sits half of it behind the front.
    static let pourEdge = 2.5

    /// The first frame's values with only the plastic the front has reached so far.
    static func poured(_ v: [Double], distance d: [Double], reach: Double, progress: Double) -> [Double] {
        let front = min(max(progress, 0), 1) * (reach + pourEdge)
        var out = [Double](repeating: 0, count: v.count)
        for i in 0 ..< v.count { out[i] = v[i] * min(max((front - d[i]) / pourEdge, 0), 1) }
        return out
    }

    private func pourOrder(_ url: URL, _ first: (grid: CarveFrameGrid, values: [Double])) throws -> ([Double], Double) {
        if let p = pourDistance[url] { return (p.d, p.reach) }
        // his plates: where the frame as shown is trimmed under his drawn faces (the shown values differ from the design's)
        let design = try read(url, 0, shown: false).values
        var seeds = (0 ..< first.values.count).filter { abs(first.values[$0] - design[$0]) > 1e-9 }
        if seeds.isEmpty { seeds = (0 ..< first.values.count).filter { first.values[$0] >= 0.99 } }
        let r = Self.distances(first.grid, values: first.values, seeds: seeds)
        pourDistance[url] = r
        return (r.d, r.reach)
    }

    /// Steps (face to face, in cubes) from the seeds through the cubes holding any plastic; cubes it never reaches come last.
    static func distances(_ g: CarveFrameGrid, values v: [Double], seeds: [Int]) -> (d: [Double], reach: Double) {
        let n = g.count
        var d = [Double](repeating: .infinity, count: n)
        var queue = [Int](); queue.reserveCapacity(n)
        for s in seeds where s >= 0 && s < n { d[s] = 0; queue.append(s) }
        var head = 0
        let sx = 1, sy = g.nx, sz = g.nx * g.ny
        while head < queue.count {
            let c = queue[head]; head += 1
            let i = c % g.nx, j = (c / g.nx) % g.ny, k = c / sz
            let next = d[c] + 1
            func visit(_ m: Int) { if v[m] > 0.01, d[m] > next { d[m] = next; queue.append(m) } }
            if i > 0 { visit(c - sx) }
            if i + 1 < g.nx { visit(c + sx) }
            if j > 0 { visit(c - sy) }
            if j + 1 < g.ny { visit(c + sy) }
            if k > 0 { visit(c - sz) }
            if k + 1 < g.nz { visit(c + sz) }
        }
        let reach = d.lazy.filter { $0.isFinite }.max() ?? 0
        for i in 0 ..< n where !d[i].isFinite { d[i] = reach + 1 }
        return (d, reach + 1)
    }

    // MARK: his drawn parts, and a finish's whole part

    /// An STL as the sample shows it (his drawn parts; a finish's file; the bundled bracket), turned, made once and kept
    /// (the least recently shown goes first).
    private func drawnPart(_ url: URL) -> ViewerMesh? {
        if let m = drawn[url] {
            if drawnOrder.last != url { drawnOrder.removeAll { $0 == url }; drawnOrder.append(url) }
            return m
        }
        guard let m = CarveFinishedMesh.read(url) else { return nil }
        let mesh = ViewerMesh(vertices: TOSampleTurn.apply(m.vertices), indices: m.indices, faceIDs: [], smoothShaded: true)
        drawn[url] = mesh
        drawnOrder.append(url)
        while drawnOrder.count > Self.keepParts { drawn[drawnOrder.removeFirst()] = nil }
        return mesh
    }

    /// Test hook: the parts kept now.
    var partsKept: Int { drawn.count }
}
