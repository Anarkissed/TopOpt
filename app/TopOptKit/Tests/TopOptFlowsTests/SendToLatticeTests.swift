// SendToLatticeTests — release 30, stage 7 step 22 (his 12-10 ruling "Definitely A"): what Send to Lattice reads from a
// pick's own files. The new engine's pick is ONE block of design.bin (stage 7 step 14's finish); today's Topology result is
// the run's ladder container, a block per rung. Both open the Lattice stage through the existing "Lattice this variant" path
// (`LatticeVariantContext` + `startRelatticeRun`'s `lattice_variant` job), so the lattice code is unchanged.
//
// The containers here are written by `design(...)` below in core's format v1 (`design_store.cpp` `write_design_file`) —
// lookalikes, never his files.
import XCTest
import simd
@testable import TopOptFlows
@testable import TopOptKit

final class SendToLatticeTests: XCTestCase {

    /// A design.bin (format v1) on a 2×2×2 grid: one block per fraction, its achieved fraction 0.01 lower, margin 2.5,
    /// accepted, fingerprint 1000 + its index, eight densities of 1.
    static func design(fractions: [Double], origin: SIMD3<Double> = SIMD3(1, 2, 3), spacing: Double = 0.75) -> Data {
        var d = Data()
        func put<T>(_ v: T) { withUnsafeBytes(of: v) { d.append(contentsOf: $0) } }
        put(UInt8(1)); d.append(contentsOf: [0, 0, 0])
        put(Int32(2)); put(Int32(2)); put(Int32(2))
        put(origin.x); put(origin.y); put(origin.z); put(spacing)
        put(Int32(fractions.count)); d.append(contentsOf: [0, 0, 0, 0])
        for (i, vf) in fractions.enumerated() {
            put(vf); put(vf - 0.01); put(2.5); put(2.4); put(30.0)
            put(Int32(1)); put(Int32(40))
            put(0.0); put(0.0); put(1.0)
            put(Int32(0)); put(Int32(0))
            put(UInt64(1000 + i)); put(Int64(8))
            for _ in 0..<8 { put(1.0) }
        }
        return d
    }

    /// Today's Topology result, solved on a Mac (3 versions at 0.5; AppBuildFixtures' shape).
    static func remoteOutcome() -> OptimizeOutcome {
        OptimizeOutcome(variants: (0..<3).map { i in
            OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 10 + Double(i),
                            supportVolumeVoxels: 0, meshTriangleCount: 1, worstCaseMargin: 2, accepted: true, v3Passes: true,
                            meshVertices: [0, 0, 0, 1, 0, 0, 0, 1, 0], meshIndices: [0, 1, 2])
        }, stoppedOnMargin: false, cancelled: false, acceptedCount: 3, voxelVolumeMM3: 1,
           gridNx: 2, gridNy: 2, gridNz: 2, gridOrigin: .zero, spacing: 1, computedRemotely: true, solvedBy: "Test Mac")
    }

    let job = Data("{\"resolution\": 64}".utf8)
    let tri: [Float] = [0, 0, 0, 1, 0, 0, 0, 1, 0]

    func testTheReaderReadsEveryBlockAndTheGrid() throws {
        let c = try XCTUnwrap(DesignContainerBlock.read(Self.design(fractions: [0.6, 0.4])))
        XCTAssertEqual(c.grid, DesignContainerBlock.Grid(nx: 2, ny: 2, nz: 2, origin: SIMD3(1, 2, 3), spacingMM: 0.75))
        XCTAssertEqual(c.blocks.map(\.requestedVolumeFraction), [0.6, 0.4])
        XCTAssertEqual(c.blocks.map(\.achievedVolumeFraction), [0.59, 0.39])
        XCTAssertEqual(c.blocks.map(\.fingerprint), [1000, 1001])
        XCTAssertEqual(c.blocks.map(\.worstCaseMargin), [2.5, 2.5])
        XCTAssertTrue(c.blocks.allSatisfy(\.accepted))
        // the same container, as the existing index reads it: the two agree
        let index = try XCTUnwrap(DesignContainerIndex.parse(Self.design(fractions: [0.6, 0.4])))
        XCTAssertEqual(index.requestedVolumeFractions, c.blocks.map(\.requestedVolumeFraction))
        XCTAssertEqual(index.fingerprints, c.blocks.map(\.fingerprint))
    }

    func testATruncatedOrForeignFileIsNoDesign() {
        let d = Self.design(fractions: [0.5])
        XCTAssertNil(DesignContainerBlock.read(d.prefix(d.count - 1)))
        XCTAssertNil(DesignContainerBlock.read(Data([2]) + d.dropFirst()))
        XCTAssertNil(DesignContainerBlock.read(Data()))
    }

    /// ★ The new engine's pick: one block, taken without naming it; its numbers are the design's own.
    func testTheNewEnginesPickIsTheContainersOnlyBlock() throws {
        let design = Self.design(fractions: [0.32])
        let ctx = try XCTUnwrap(LatticeVariantContext.fromPick(design: design, job: job, meshVertices: tri, meshIndices: [0, 1, 2],
                                                               runName: "Stand", massGrams: 41.2))
        XCTAssertEqual(ctx.requestedVolumeFraction, 0.32)
        XCTAssertEqual(ctx.achievedVolumeFraction, 0.31, accuracy: 1e-12)
        XCTAssertEqual(ctx.designFingerprint, 1000, "★ the lattice job names the design by its fingerprint")
        XCTAssertEqual(ctx.worstCaseMargin, 2.5)
        XCTAssertTrue(ctx.accepted)
        XCTAssertEqual(ctx.meshVertices, tri, "★ the pick's OWN shape is what the stage draws")
        XCTAssertEqual(ctx.artifacts, RelatticeArtifacts(jobJSON: job, designBin: design), "★ the lattice job's two files")
        XCTAssertTrue(ctx.canRelattice)
        XCTAssertNil(ctx.unavailable)
        XCTAssertTrue(ctx.field.vonMises.isEmpty, "★ the pick kept no stress field (design.bin holds the peak only)")
        XCTAssertEqual(ctx.field.nx, 2, "an empty field on the design's own grid")
        XCTAssertEqual(ctx.title, "Variant 1 \u{00B7} 32% \u{00B7} 41.2 g")
    }

    /// A container of several blocks is taken only by naming one (today's Topology result: its rung).
    func testALadderContainerNeedsItsRung() throws {
        let design = Self.design(fractions: [0.6, 0.4])
        XCTAssertNil(LatticeVariantContext.fromPick(design: design, job: job, meshVertices: tri, meshIndices: [0, 1, 2], runName: "R"),
                     "★ never a guess between rungs")
        let ctx = try XCTUnwrap(LatticeVariantContext.fromPick(design: design, job: job, meshVertices: tri, meshIndices: [0, 1, 2],
                                                               runName: "R", variantIndex: 1, requestedVolumeFraction: 0.4))
        XCTAssertEqual(ctx.designFingerprint, 1001)
        XCTAssertEqual(ctx.variantIndex, 1)
        XCTAssertNil(LatticeVariantContext.fromPick(design: design, job: job, meshVertices: tri, meshIndices: [0, 1, 2], runName: "R",
                                                    requestedVolumeFraction: 0.5), "no block for that rung: nothing")
        XCTAssertNil(LatticeVariantContext.fromPick(design: Self.design(fractions: [0.5]), job: Data(), meshVertices: tri,
                                                    meshIndices: [0, 1, 2], runName: "R"), "no job document: no load case")
    }

    /// The run's own field rides along when it kept one (Auto density with no sim, B6).
    func testTheRunsOwnFieldRidesAlong() throws {
        let f = LatticeDemandField(vonMises: [1, 2, 3, 4, 5, 6, 7, 8], nx: 2, ny: 2, nz: 2, origin: .zero, spacingMM: 1,
                                   provenance: .variant(runName: "R", variantIndex: 0, date: nil))
        let ctx = try XCTUnwrap(LatticeVariantContext.fromPick(design: Self.design(fractions: [0.5]), job: job, meshVertices: tri,
                                                               meshIndices: [0, 1, 2], runName: "R", field: f))
        XCTAssertEqual(ctx.field, f)
    }

    /// ★ Face tapping is off on the pick (it has no faces), and zone boxes are offered.
    func testFaceTappingIsOffOnThePick() throws {
        let ctx = try XCTUnwrap(LatticeVariantContext.fromPick(design: Self.design(fractions: [0.5]), job: job, meshVertices: tri,
                                                               meshIndices: [0, 1, 2], runName: "R"))
        let a = LatticeVariantAuthoring.compute(variant: ctx)
        XCTAssertFalse(a.faceTapEnabled)
        XCTAssertTrue(a.primitivePlacementEnabled)
    }

    /// The entry is the "Lattice this variant" gate: the pick's two files pass it with a Mac chosen, and (his 12-11) without.
    func testThePickPassesTheExistingEntryGate() {
        let design = Self.design(fractions: [0.32])
        let ok = VariantEntry.lattice(VariantEntryFacts(hasGeometry: true, machine: .worker(name: "Test Mac"), retainedJob: job,
                                                        retainedDesign: design, runGeneratedLattice: false, modelPath: "/m.step",
                                                        workerSelected: true, runInFlight: false, requestedVolumeFraction: 0.32))
        XCTAssertTrue(ok.enabled, ok.reason ?? "")
        let noMac = VariantEntry.lattice(VariantEntryFacts(hasGeometry: true, machine: .worker(name: "Test Mac"), retainedJob: job,
                                                           retainedDesign: design, runGeneratedLattice: false, modelPath: "/m.step",
                                                           workerSelected: false, runInFlight: false, requestedVolumeFraction: 0.32))
        XCTAssertTrue(noMac.enabled, "★ his 12-11: no Mac chosen → this iPad runs it (\(noMac.reason ?? ""))")
    }

    /// ★ His 12-10 words: grey until a shape is picked — the one rule, both ways.
    func testGreyUntilAShapeIsPicked() {
        XCTAssertFalse(SendToLatticeRule.enabled(shapePicked: false), "★ grey with no shape picked")
        XCTAssertTrue(SendToLatticeRule.enabled(shapePicked: true), "★ live once one is picked")
    }

    /// His words: a caption of 5 words or fewer, the detail in its (i); the pop-up's words a sentence.
    func testTheWords() {
        XCTAssertEqual(SendToLatticeCopy.title, "Send to Lattice")
        XCTAssertLessThanOrEqual(SendToLatticeCopy.title.split(separator: " ").count, 5)
        XCTAssertEqual(SendToLatticeCopy.info, "Opens the Lattice stage on this shape. Place the lattice with zone boxes.")
        XCTAssertFalse(SendToLatticeCopy.info.lowercased().contains("kept part"), "never shown to him")
        XCTAssertEqual(SendToLatticeCopy.blocked("pick one first"), "Pick one first.")
        XCTAssertEqual(SendToLatticeCopy.blocked(nil), SendToLatticeCopy.unreadable)
    }

    /// ★ his 12-11 (the iPad alone): the on-device run's job is the worker's — the run's own design bytes, and only the two keys
    /// the worker rewrites as it saves the upload (`model`, `variant.design`); the model linked, never copied or written over.
    func testTheOnDeviceJobIsTheWorkersJob() throws {
        let fm = FileManager.default
        let root = fm.temporaryDirectory.appendingPathComponent("s2l-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: root) }
        let model = root.appendingPathComponent("part.step")
        try Data("solid".utf8).write(to: model)
        let design = Self.design(fractions: [0.32])
        let sent = Data(#"{"mode":"lattice_variant","model":"elsewhere/x.step","resolution":64,"variant":{"design":"d.bin","fingerprint":"7"}}"#.utf8)
        let s = try RelatticeOnDevice.stage(jobJSON: sent, designBin: design, modelPath: model.path, root: root)
        XCTAssertEqual(try Data(contentsOf: s.jobDir.appendingPathComponent("design.bin")), design, "★ the design's own bytes")
        XCTAssertEqual(try fm.destinationOfSymbolicLink(atPath: s.jobDir.appendingPathComponent("part.step").path), model.path,
                       "★ the model linked, not copied")
        let job = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(contentsOf: s.jobPath)) as? [String: Any])
        let was = try XCTUnwrap(JSONSerialization.jsonObject(with: sent) as? [String: Any])
        XCTAssertEqual(job["model"] as? String, "part.step")
        XCTAssertEqual((job["variant"] as? [String: Any])?["design"] as? String, "design.bin")
        XCTAssertEqual((job["variant"] as? [String: Any])?["fingerprint"] as? String, "7")
        XCTAssertEqual(Set(job.keys), Set(was.keys), "no key added or dropped")
        XCTAssertEqual(job["resolution"] as? Int, 64)
        XCTAssertEqual(job["mode"] as? String, "lattice_variant")
        XCTAssertTrue(fm.fileExists(atPath: s.outDir.path))
    }

    /// The on-device result says only what core stated: its margin and that margin's verdict, its fraction; no mass made up
    /// (0 → "n/a" on Results). The worker's numbers are never borrowed.
    @MainActor func testTheOnDeviceResultCarriesCoresOwnNumbersAndNoMadeUpMass() {
        func core(_ margin: Double) -> TopOptKit.LatticeJobOutcome {
            TopOptKit.LatticeJobOutcome(meshPaths: [], reportPath: "", latticeReceiptPath: "", latticedVoxels: 10,
                                        achievedVolumeFraction: 0.47, marginWorstCase: margin, graded: true, cellMM: 7,
                                        rhoMinUsed: 0.1, rhoMaxUsed: 0.9, analysisSolves: 2, wallSeconds: 1)
        }
        let mesh: (vertices: [Float], indices: [Int32]) = ([0, 0, 0, 1, 0, 0, 0, 1, 0], [0, 1, 2])
        let ok = RelatticeOnDevice.outcome(core: core(1.8), requestedVolumeFraction: 0.5, mesh: mesh)
        XCTAssertEqual(ok.variants[0].worstCaseMargin, 1.8, "★ core's margin")
        XCTAssertTrue(ok.variants[0].accepted)
        XCTAssertEqual(ok.acceptedCount, 1)
        XCTAssertEqual(ok.variants[0].achievedVolumeFraction, 0.47, "★ core's fraction")
        XCTAssertEqual(ok.variants[0].massGrams, 0)
        XCTAssertEqual(ResultsModel.massLabel(ok.variants[0].massGrams), ResultsModel.massNA, "★ no mass made up: n/a")
        let none = RelatticeOnDevice.outcome(core: core(0), requestedVolumeFraction: 0.5, mesh: mesh)
        XCTAssertFalse(none.variants[0].accepted, "★ no margin from core: never a pass")
        XCTAssertEqual(none.acceptedCount, 0)
    }

    /// ★ his 12-11: the splash asks only while no lattice type is chosen.
    func testTheSplashAsksOnlyWithNoTypeChosen() {
        XCTAssertTrue(SendToLatticeRule.splashAsks(typeChosen: false))
        XCTAssertFalse(SendToLatticeRule.splashAsks(typeChosen: true))
    }

    /// The one function: gated as the variant entry is, the Lattice STAGE entered; no type yet → the splash asks with the shape
    /// held (a Structural / Aesthetic pick opens the variant page on it); a type chosen → the next version, the page on the
    /// shape at once (his 12-11). No faces to tap.
    func testTheOneFunctionGoesThroughTheExistingPath() throws {
        let ws = try FlexibleSource.code("WorkspacePlaceholder.swift")
        let start = try XCTUnwrap(ws.range(of: "    func sendToLattice(design: Data, job: Data, meshVertices: [Float], meshIndices: [Int32],"))
        let body = String(ws[start.lowerBound...].prefix(4000))   // sendToLattice and its openSentShape
        XCTAssertTrue(body.contains("let gate = VariantEntry.lattice(facts)"), "★ the existing entry gate")
        XCTAssertTrue(body.contains("AppPopups.shared.show(SendToLatticeCopy.title"), "★ a centred pop-up when it can't go")
        XCTAssertTrue(body.contains("goToStage(.lattice)"), "★ the Lattice stage")
        XCTAssertTrue(body.contains("sendToLatticeHeld = held"), "★ the shape is held while the splash asks")
        XCTAssertTrue(body.contains("model.saveAndStartNewVersion()"), "★ the version chip's own new version")
        XCTAssertTrue(body.contains("faceIDs: [], faceGeometry: []"), "★ the shape has no faces to tap")
        XCTAssertTrue(body.contains("latticeVariantContext = held.context"), "★ the existing variant page's context")
        XCTAssertTrue(body.contains("showLatticePage = true"))
        XCTAssertTrue(ws.contains("            if latticeStageModeNeeded {\n"), "★ the splash's own first-visit rule, unchanged")
        XCTAssertTrue(ws.contains("if let held = sendToLatticeHeld { sendToLatticeHeld = nil; openSentShape(held) }"),
                      "★ a Structural / Aesthetic pick opens the page on the sent shape")
        XCTAssertEqual(ws.components(separatedBy: "func sendToLattice(").count - 1, 1, "★ ONE function")
    }
}
