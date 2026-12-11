// CarveFinishedPanel.swift — ★ Stage 7 step 21: the pick's panel. The picked frame and its finished shape side by side,
// each with its numbers ("Holds 9.4x, 101 g"); while it works, what it is doing (making the exact shape, finishing).
// Export writes the finished shape as a 3MF (the app's own writer, as Results does), with "Export as STL" in its menu.
// Send to Lattice stays grey until a finished shape passes (his rule, 12-10); it hands the result to the parent, which
// calls Lattice's sendToLattice (step 22). Mirror (step 13) makes two more results on the suggested plane, one per half
// kept, each with its own numbers, or "Loses a part" when the file check finds a kept part missing or loose.
// Pictures swap in, never animate (his rule). Dark, one large solid panel.
import SwiftUI
import TopOptDesign
import TopOptKit

// MARK: - reading a finished file (the engine's STL, welded) and the version's Finish section

public enum CarveFinishedMesh {
    /// The engine's STL as one welded mesh (binary, or ASCII), for the picture and the 3MF; nil when it does not read.
    public static func read(_ url: URL) -> (vertices: [Float], indices: [Int32])? {
        guard let data = try? Data(contentsOf: url), data.count >= 84 else { return nil }
        var tris: [Float] = []
        let n = Int(data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 80, as: UInt32.self) })
        if 84 + n * 50 == data.count {
            tris.reserveCapacity(n * 9)
            data.withUnsafeBytes { b in
                for t in 0 ..< n {
                    for v in 0 ..< 9 { tris.append(b.loadUnaligned(fromByteOffset: 84 + t * 50 + 12 + v * 4, as: Float.self)) }
                }
            }
        } else if let text = String(data: data, encoding: .utf8), text.hasPrefix("solid") {
            for line in text.split(whereSeparator: \.isNewline) {
                let w = line.split(separator: " ", omittingEmptySubsequences: true)
                if w.count == 4, w[0] == "vertex" { tris += w[1...3].compactMap { Float($0) } }
            }
            guard tris.count % 9 == 0 else { return nil }
        } else {
            return nil
        }
        // weld on exact coordinates (the engine writes each shared corner with the same bits)
        var index: [SIMD3<Float>: Int32] = [:]
        var vertices: [Float] = []
        var indices: [Int32] = []
        indices.reserveCapacity(tris.count / 3)
        for c in stride(from: 0, to: tris.count, by: 3) {
            let p = SIMD3(tris[c], tris[c + 1], tris[c + 2])
            if let i = index[p] { indices.append(i); continue }
            let i = Int32(vertices.count / 3)
            index[p] = i
            vertices += [p.x, p.y, p.z]
            indices.append(i)
        }
        return indices.isEmpty ? nil : (vertices, indices)
    }
}

extension CarveFinishChoice {
    /// The version's Finish section (Round tube members, Rounded edges).
    public init(_ s: CarveSettings) {
        self.init(tubes: s.roundTubes, roundBox: s.roundedEdges.rawValue)
    }

    /// The Finish section of the version a store belongs to (his defaults when it has none).
    public static func forVersion(_ store: CarveFrameStore) -> CarveFinishChoice {
        CarveFinishChoice(store.projectStore.snapshot(id: store.projectID)?.carve ?? CarveSettings())
    }
}
