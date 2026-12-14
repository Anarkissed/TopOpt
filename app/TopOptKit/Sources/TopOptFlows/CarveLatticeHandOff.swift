// CarveLatticeHandOff.swift — ★ Stage 7 step 21: what a finished pick hands to Send to Lattice (step 22's
// `WorkspacePlaceholder.sendToLattice`), read from the finish's own files in the version:
//   • design.bin — the finish's one-variant design (stage 7 step 14), which the lattice job reads unchanged;
//   • the job — the finish's job.json, its load case, with the carve's own sections taken off (`carve`, `input`,
//     `finish`: core refuses them on any other mode; the lattice job sets its own mode);
//   • the shape — finished.stl, welded;
//   • the field — step 14's fields.bin von Mises field on the design's grid (Auto density); nil when it holds none;
//   • the grams — the finish's own full check.
import Foundation
import TopOptKit

public struct CarveLatticeHandOff {
    public let design: Data
    public let job: Data
    public let vertices: [Float]
    public let indices: [Int32]
    public let grams: Double
    public let field: LatticeDemandField?

    /// The carve's own job sections, which no other mode takes.
    static let carveOnlyKeys = ["carve", "input", "finish"]

    /// Reads a finished pick's hand-off; throws, naming the file, when one is missing or unreadable.
    public static func read(_ r: CarveFinishedResult, store: CarveFrameStore, runName: String) throws -> CarveLatticeHandOff {
        guard let design = try? Data(contentsOf: store.designURL(r.start)), !design.isEmpty else {
            throw TopOptError(message: "the finish wrote no design.bin (\(r.start.run), start \(r.start.seed))")
        }
        guard var job = store.job(run: r.start.run) else {
            throw TopOptError(message: "the finish's job.json did not read (\(r.start.run))")
        }
        for k in carveOnlyKeys { job[k] = nil }
        guard let mesh = CarveFinishedMesh.read(r.fileURL) else {
            throw TopOptError(message: "the finished file did not read: \(r.fileURL.lastPathComponent)")
        }
        let field = (try? Data(contentsOf: store.fieldsURL(r.start))).flatMap { field(fromFields: $0, runName: runName) }
        return CarveLatticeHandOff(design: design, job: try CarveJob.data(job), vertices: mesh.vertices,
                                   indices: mesh.indices, grams: r.grams ?? 0, field: field)
    }

    /// The von Mises field of a fields.bin holding one variant (the finish's), on its grid; nil otherwise.
    static func field(fromFields data: Data, runName: String) -> LatticeDemandField? {
        guard let c = RemoteFieldsContainer.parse(data), c.variants.count == 1, let v = c.variants.first,
              !v.vonMises.isEmpty else { return nil }
        return LatticeDemandField(vonMises: v.vonMises, stressTensor: v.stressTensor.map(Double.init),
                                  nx: c.gridNx, ny: c.gridNy, nz: c.gridNz, origin: c.gridOrigin, spacingMM: c.spacing,
                                  provenance: .variant(runName: runName, variantIndex: 0, date: nil))
    }
}
