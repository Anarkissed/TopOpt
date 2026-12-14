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
import TopOptDesign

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

    /// ★ #362 (12-11): what core STATED about the latticed object, one reading for both re-lattice paths — a stated pass, a
    /// stated fail, and none stated (unknown: margin 0, shown, never a fail). The provenance's verdict first, the receipt fills.
    func testCoresStatementIsReadForPassFailAndNotStated() {
        func prov(_ margin: Double, _ ok: Bool) -> Data {
            Data(#"{"lattice": {"lattice_margin_worst_case": \#(margin), "lattice_accepted": \#(ok)}}"#.utf8)
        }
        let pass = RelatticeStated.facts(receipt: nil, provenance: prov(1.8, true))
        XCTAssertEqual(RelatticeStated.verdict(pass).margin, 1.8)
        XCTAssertTrue(RelatticeStated.verdict(pass).accepted)
        let fail = RelatticeStated.facts(receipt: nil, provenance: prov(0.9, false))
        XCTAssertEqual(RelatticeStated.verdict(fail).margin, 0.9)
        XCTAssertFalse(RelatticeStated.verdict(fail).accepted, "★ a stated fail stays a fail")
        let none = RelatticeStated.facts(receipt: nil, provenance: nil)
        XCTAssertNil(none.margin)
        XCTAssertNil(none.accepted)
        XCTAssertEqual(RelatticeStated.verdict(none).margin, 0, "★ unknown: no number")
        XCTAssertTrue(RelatticeStated.verdict(none).accepted, "★ unknown is never turned into a fail")
        // the receipt alone (an older provenance): its margin, verdict and mass
        let receipt = Data(#"{"lattice_margin_worst_case": 2.2, "lattice_accepted": true, "lattice_mass_grams": 7.5}"#.utf8)
        let r = RelatticeStated.facts(receipt: receipt, provenance: Data("{}".utf8))
        XCTAssertEqual(r.margin, 2.2)
        XCTAssertEqual(r.accepted, true)
        XCTAssertEqual(r.massGrams, 7.5)
        // a null margin in the receipt is not a number
        XCTAssertNil(RelatticeStated.facts(receipt: Data(#"{"lattice_margin_worst_case": null}"#.utf8), provenance: nil).margin)
    }

    /// Both paths read it: this iPad's result through `RelatticeOnDevice.outcome(stated:)`, the Mac's through `drive` — no
    /// hand-typed margin or verdict left in the re-lattice runner.
    @MainActor func testBothPathsCarryCoresStatementAndNoMadeUpMass() throws {
        let mesh: (vertices: [Float], indices: [Int32]) = ([0, 0, 0, 1, 0, 0, 0, 1, 0], [0, 1, 2])
        let ok = RelatticeOnDevice.outcome(stated: .init(margin: 1.8, accepted: true, massGrams: 0),
                                           achievedVolumeFraction: 0.47, requestedVolumeFraction: 0.5, mesh: mesh)
        XCTAssertEqual(ok.variants[0].worstCaseMargin, 1.8)
        XCTAssertEqual(ok.variants[0].marginEffective, 1.8, "★ core's number is the shown one")
        XCTAssertTrue(ok.variants[0].accepted)
        XCTAssertEqual(ok.acceptedCount, 1)
        XCTAssertEqual(ok.variants[0].achievedVolumeFraction, 0.47, "★ core's fraction")
        XCTAssertEqual(ResultsModel.massLabel(ok.variants[0].massGrams), ResultsModel.massNA, "★ no mass made up: n/a")
        let bad = RelatticeOnDevice.outcome(stated: .init(margin: 0.9, accepted: false, massGrams: 4),
                                            achievedVolumeFraction: 0.47, requestedVolumeFraction: 0.5, mesh: mesh)
        XCTAssertFalse(bad.variants[0].accepted)
        XCTAssertEqual(bad.acceptedCount, 0)
        XCTAssertEqual(bad.variants[0].massGrams, 4, "★ the receipt's mass")
        let unknown = RelatticeOnDevice.outcome(stated: .init(margin: nil, accepted: nil, massGrams: 0),
                                                achievedVolumeFraction: 0.47, requestedVolumeFraction: 0.5, mesh: mesh)
        XCTAssertEqual(unknown.variants[0].worstCaseMargin, 0)
        XCTAssertNil(unknown.variants[0].marginEffective, "★ unknown: no shown number")
        XCTAssertTrue(unknown.variants[0].accepted)
        // the Mac's path: the same reading, nothing typed in by hand
        let src = try FlexibleSource.code("RelatticeRunner.swift")
        XCTAssertTrue(src.contains("let stated = RelatticeStated.facts(receipt: receipt, provenance: provenance)"))
        XCTAssertTrue(src.contains("worstCaseMargin: verdict.margin, accepted: verdict.accepted, v3Passes: verdict.accepted,"))
        XCTAssertTrue(src.contains("variant.marginEffective = RelatticeStated.shownMargin(stated)"), "★ never knocked down as infill")
        XCTAssertFalse(src.contains("worstCaseMargin: 0, accepted: true, v3Passes: true"), "★ no hand-typed verdict")
        XCTAssertFalse(src.contains("outcome(core:"), "★ never the bridge's solid reproduction margin")
    }

    /// The shown number is core's: `lattice_margin_effective` when stated, else the worst case; nothing when no verdict is stated.
    /// On a sparse-infill version it is never knocked down again (the struts are not infill).
    @MainActor func testTheShownMarginIsCoresAndNeverKnockedDownAsInfill() {
        let p = Data(#"{"lattice": {"lattice_margin_worst_case": 1.8, "lattice_margin_effective": 1.6, "lattice_accepted": true}}"#.utf8)
        XCTAssertEqual(RelatticeStated.shownMargin(RelatticeStated.facts(receipt: nil, provenance: p)), 1.6)
        XCTAssertEqual(RelatticeStated.shownMargin(.init(margin: 1.8, accepted: true, massGrams: 0)), 1.8)
        XCTAssertNil(RelatticeStated.shownMargin(.init(margin: nil, accepted: nil, massGrams: 0)))
        var v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 7.5, supportVolumeVoxels: 0,
                                meshTriangleCount: 1, worstCaseMargin: 1.8, accepted: true, v3Passes: true,
                                meshVertices: tri, meshIndices: [0, 1, 2])
        v.marginEffective = 1.8
        let tab = ResultsModel.buildTabs([v], voxelVolumeMM3: 1, knockdown: 0.2 * 0.2)[0]
        XCTAssertEqual(tab.worstCaseMargin, 1.8, accuracy: 1e-9, "★ not 1.8 × the infill knockdown")
    }

    /// ★ #362 (12-11): an interlayer margin of 0 is unstated — unknown ("n/a", no layer check), never "Layers may split". A
    /// stated number, a low one included, classifies exactly as before.
    @MainActor func testAnUnstatedInterlayerMarginIsUnknownAndAStatedOneIsUnchanged() {
        func tab(_ interlayer: Double, knockdown: Double = 1) -> ResultVariantVM {
            let v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 11, supportVolumeVoxels: 0,
                                    meshTriangleCount: 1, worstCaseMargin: 1.8, accepted: true, v3Passes: true,
                                    interlayerMargin: interlayer, meshVertices: tri, meshIndices: [0, 1, 2])
            return ResultsModel.buildTabs([v], voxelVolumeMM3: 1, knockdown: knockdown)[0]
        }
        func titles(_ t: ResultVariantVM) -> [String] {
            ResultsChecks.checks(tab: t, margin: nil, required: 1.5, safetyMargin: nil, scenarios: [], thinJoints: 0,
                                 bridged: false).map(\.title)
        }
        XCTAssertEqual(tab(3.0).layerShear, .low)
        XCTAssertEqual(tab(1.5).layerShear, .moderate)
        XCTAssertEqual(tab(0.4).layerShear, .high, "★ a stated low number: unchanged")
        XCTAssertEqual(tab(.infinity).layerShear, .low)
        XCTAssertTrue(titles(tab(0.4)).contains("Layers may split"))
        let none = tab(0)
        XCTAssertEqual(none.layerShear, .unknown)
        XCTAssertEqual(none.layerShear.label, "n/a")
        XCTAssertFalse(titles(none).contains("Layers may split"), "★ no made-up layer warning")
        XCTAssertFalse(titles(none).contains("Layers won’t split"), "★ and no made-up pass")
        XCTAssertEqual(tab(0, knockdown: 0.2).layerShear, .unknown)
    }

    /// ★ #362 (12-11): a Library tile whose result states no margin reads unknown ("n/a", the words' existing mark), never
    /// "Strong enough"; a stated pass and a stated fail read as today; a Flexible version's tile is left exactly as it is.
    /// ★ #362 (12-11): the Checks header says "All good" only with the strength stated and nothing to look at; with none stated
    /// it reads the existing unknown "n/a"; a row to look at reads as today.
    @MainActor func testTheChecksHeaderSaysAllGoodOnlyWithAStatedStrength() {
        let v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 11, supportVolumeVoxels: 0,
                                meshTriangleCount: 1, worstCaseMargin: 0, accepted: true, v3Passes: true,
                                interlayerMargin: 0, meshVertices: tri, meshIndices: [0, 1, 2])
        let tab = ResultsModel.buildTabs([v], voxelVolumeMM3: 1, knockdown: 1)[0]
        // the picture-7 result: no margin, no answer, no struts
        let none = ResultsChecks.checks(tab: tab, margin: 0, required: 1.5, safetyMargin: nil, scenarios: [], thinJoints: 0, bridged: false)
        XCTAssertFalse(ResultsChecks.strengthStated(margin: 0, answer: nil, struts: nil))
        XCTAssertFalse(ResultsChecks.strengthStated(margin: nil, answer: nil, struts: nil))
        XCTAssertEqual(ResultsChecks.header(none, strengthStated: false, layerStated: true).text, "n/a", "★ unknown strength: never All good")
        XCTAssertEqual(ResultsChecks.header(none, strengthStated: false, layerStated: true).tint, DS.Color.textSecondary)
        // a stated pass
        let pass = ResultsChecks.checks(tab: tab, margin: 2, required: 1.5, safetyMargin: nil, scenarios: [], thinJoints: 0, bridged: false)
        XCTAssertTrue(ResultsChecks.strengthStated(margin: 2, answer: nil, struts: nil))
        XCTAssertEqual(ResultsChecks.header(pass, strengthStated: true, layerStated: true).text, "All good", "★ a stated pass: as today")
        XCTAssertEqual(ResultsChecks.header(pass, strengthStated: true, layerStated: true).tint, DS.Color.okGreen)
        // a stated fail, and a warning with nothing stated: how many to look at, as today
        let fail = ResultsChecks.checks(tab: tab, margin: 1.2, required: 1.5, safetyMargin: nil, scenarios: [], thinJoints: 0, bridged: false)
        XCTAssertTrue(ResultsChecks.strengthStated(margin: 1.2, answer: nil, struts: nil))
        XCTAssertEqual(ResultsChecks.header(fail, strengthStated: true, layerStated: true).text, "1 to look at")
        XCTAssertEqual(ResultsChecks.header(fail, strengthStated: true, layerStated: true).tint, DS.Color.warning)
        let thin = ResultsChecks.checks(tab: tab, margin: 0, required: 1.5, safetyMargin: nil, scenarios: [], thinJoints: 2, bridged: false)
        XCTAssertEqual(ResultsChecks.header(thin, strengthStated: false, layerStated: true).text, "1 to look at")
    }

    /// ★ #362 (12-11): "All good" means every row is stated and passes — an unknown layer check also reads "n/a"; a Flexible
    /// version keeps today's header (the tile's own Flexible test).
    @MainActor func testAnUnknownLayerCheckAlsoBlocksAllGoodAndFlexibleKeepsItsHeader() {
        func tab(_ interlayer: Double) -> ResultVariantVM {
            let v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 11, supportVolumeVoxels: 0,
                                    meshTriangleCount: 1, worstCaseMargin: 2, accepted: true, v3Passes: true,
                                    interlayerMargin: interlayer, meshVertices: tri, meshIndices: [0, 1, 2])
            return ResultsModel.buildTabs([v], voxelVolumeMM3: 1, knockdown: 1)[0]
        }
        func checks(_ t: ResultVariantVM) -> [ResultsCheck] {
            ResultsChecks.checks(tab: t, margin: 2, required: 1.5, safetyMargin: nil, scenarios: [], thinJoints: 0, bridged: false)
        }
        let both = tab(3), noLayer = tab(0)
        XCTAssertEqual(ResultsChecks.header(checks(both), strengthStated: true, layerStated: both.layerShear != .unknown).text,
                       "All good", "★ strength and layers stated, both pass")
        XCTAssertEqual(ResultsChecks.header(checks(noLayer), strengthStated: true, layerStated: noLayer.layerShear != .unknown).text,
                       "n/a", "★ strength stated, the layer check unknown: never All good")
        XCTAssertEqual(ResultsChecks.header(checks(noLayer), strengthStated: false, layerStated: false).text, "n/a")
        // Flexible: as today, whatever is unstated — by the tile's own test
        var flex = LatticeSettings()
        flex.flexible = .newSetup()
        XCTAssertTrue(LibraryTileWords.isFlexible(flex))
        XCTAssertFalse(LibraryTileWords.isFlexible(LatticeSettings()))
        XCTAssertFalse(LibraryTileWords.isFlexible(nil))
        XCTAssertEqual(ResultsChecks.header(checks(noLayer), strengthStated: false, layerStated: false,
                                            flexible: LibraryTileWords.isFlexible(flex)).text, "All good", "★ Flexible: unchanged")
        XCTAssertEqual(LibraryTileWords.words(bareVines: nil, shownMargin: 0, accepted: true, flexible: LibraryTileWords.isFlexible(flex)),
                       nil, "the tile's Flexible words, by the same test")
        // a warning reads as today, Flexible or not
        let thin = ResultsChecks.checks(tab: noLayer, margin: 2, required: 1.5, safetyMargin: nil, scenarios: [], thinJoints: 1, bridged: false)
        XCTAssertEqual(ResultsChecks.header(thin, strengthStated: true, layerStated: false, flexible: true).text, "1 to look at")
    }

    /// ★ #362 (12-11): the Mac's report.json — core writes the interlayer key always, null only for its infinite margin (no
    /// tension across the layers): a null reads infinite (stated, layers won't split); a missing key reads 0 (unstated).
    @MainActor func testTheMacReportsNullInterlayerIsInfiniteAndAMissingOneUnstated() throws {
        let present = try XCTUnwrap(try JSONSerialization.jsonObject(with: Data(#"{"in_plane": 4, "interlayer": null, "worst_case": 4}"#.utf8)) as? [String: Any])
        let missing = try XCTUnwrap(try JSONSerialization.jsonObject(with: Data(#"{"in_plane": 4, "worst_case": 4}"#.utf8)) as? [String: Any])
        let number = try XCTUnwrap(try JSONSerialization.jsonObject(with: Data(#"{"interlayer": 2.5}"#.utf8)) as? [String: Any])
        XCTAssertEqual(RemoteRun.interlayerMargin(present), .infinity, "★ present null: core's infinity")
        XCTAssertEqual(RemoteRun.interlayerMargin(missing), 0, "★ missing: unstated")
        XCTAssertEqual(RemoteRun.interlayerMargin(nil), 0, "no margin block: unstated")
        XCTAssertEqual(RemoteRun.interlayerMargin(number), 2.5)
        func layer(_ m: Double) -> LayerShear {
            let v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 11, supportVolumeVoxels: 0,
                                    meshTriangleCount: 1, worstCaseMargin: 4, accepted: true, v3Passes: true,
                                    interlayerMargin: m, meshVertices: tri, meshIndices: [0, 1, 2])
            return ResultsModel.buildTabs([v], voxelVolumeMM3: 1, knockdown: 1)[0].layerShear
        }
        XCTAssertEqual(layer(RemoteRun.interlayerMargin(present)), .low, "★ stated: Layers won't split")
        XCTAssertEqual(layer(RemoteRun.interlayerMargin(missing)), .unknown)
    }

    /// ★ #362 (12-11): the print file's strength block — a PRESENT null `margin_interlayer` is core's infinity (stated, layers
    /// won't split); a MISSING key is unstated; the strut block's own field is not read here.
    @MainActor func testThePrintFilesNullInterlayerIsInfiniteAndAMissingOneUnstated() {
        let present = LatticeFileStrength(block: ["accepted": true, "margin_worst_case": 2.0, "margin_interlayer": NSNull(),
                                                  "strut": ["margin_interlayer": NSNull()]])
        let missing = LatticeFileStrength(block: ["accepted": true, "margin_worst_case": 2.0])
        let number = LatticeFileStrength(block: ["accepted": true, "margin_worst_case": 2.0, "margin_interlayer": 1.5])
        XCTAssertEqual(present.marginInterlayer, .infinity, "★ present null: core's infinity")
        XCTAssertEqual(missing.marginInterlayer, 0, "★ missing: unstated")
        XCTAssertEqual(number.marginInterlayer, 1.5)
        XCTAssertEqual(LayerShear.classify(interlayerMargin: present.marginInterlayer), .low, "★ Layers won't split")
        XCTAssertEqual(LayerShear.statedMargin(["interlayer": NSNull()], key: "interlayer"), RemoteRun.interlayerMargin(["interlayer": NSNull()]),
                       "the Mac's reader and the print file's are one rule")
    }

    /// ★ #362 (12-11): the "Strong enough" chip uses the tile's rule — an "n/a" result is not in it; stated passes, Flexible
    /// results and a load on bare vines filter as before; a stated fail stays out.
    func testTheStrongEnoughChipKeepsOnlyWhatTheTileCallsStated() {
        let na = ResultSummary(massGrams: 11, worstCaseMargin: 0, accepted: true, achievedVolumeFraction: 0.5, marginWords: "n/a")
        let pass = ResultSummary(massGrams: 11, worstCaseMargin: 2, accepted: true, achievedVolumeFraction: 0.5)
        let fail = ResultSummary(massGrams: 11, worstCaseMargin: 1.1, accepted: false, achievedVolumeFraction: 0.5)
        let flexible = ResultSummary(massGrams: 11, worstCaseMargin: 0, accepted: true, achievedVolumeFraction: 0.5)
        let vines = ResultSummary(massGrams: 11, worstCaseMargin: 0, accepted: true, achievedVolumeFraction: 0.5,
                                  marginWords: OrganicBareVines.title)
        XCTAssertFalse(LibraryTileWords.strongEnough(na), "★ n/a is not in the chip")
        XCTAssertTrue(LibraryTileWords.strongEnough(pass), "★ a stated pass stays")
        XCTAssertFalse(LibraryTileWords.strongEnough(fail))
        XCTAssertTrue(LibraryTileWords.strongEnough(flexible), "Flexible: as today")
        XCTAssertTrue(LibraryTileWords.strongEnough(vines), "bare vines: as today (accepted)")
        // the words the chip reads are the tile's own
        XCTAssertEqual(LibraryTileWords.words(bareVines: nil, shownMargin: 0, accepted: true, flexible: false), na.marginWords)
    }

    /// ★ #362 (12-11): a summary kept from before the tile rule (no rule number, the old "Strong enough" words) is worked out again
    /// on the next read; his stars stay.
    @MainActor func testAnOldCachedSummaryIsWorkedOutAgainUnderTheNewRule() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("s2l-rule-\(UUID().uuidString)", isDirectory: true)
        addTeardownBlock { try? FileManager.default.removeItem(at: root) }
        let store = ProjectStore(rootDir: root.appendingPathComponent("store", isDirectory: true))
        let src = root.appendingPathComponent("import", isDirectory: true)
        try FileManager.default.createDirectory(at: src, withIntermediateDirectories: true)
        let model = src.appendingPathComponent("Bracket.stl")
        try ParityLibraryShots.boxSTL(SIMD3(60, 30, 20)).write(to: model, atomically: true, encoding: .utf8)
        let snap = ProjectSnapshot(id: UUID(), name: "Bracket", material: "PA12", process: .fdm, modelFileName: "model.stl",
                                   originalFileName: "Bracket.stl", savedAt: Date(timeIntervalSince1970: 100),
                                   selection: SelectionModel(), force: ForceModel(), quality: .fast, optimized: true)
        try store.save(snap, modelSource: model)
        let v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 11, supportVolumeVoxels: 0,
                                meshTriangleCount: 1, worstCaseMargin: 0, accepted: true, v3Passes: true,
                                meshVertices: [0, 0, 0, 1, 0, 0, 0, 1, 0], meshIndices: [0, 1, 2])
        let o = OptimizeOutcome(variants: [v], stoppedOnMargin: false, cancelled: false, acceptedCount: 1, computedRemotely: true)
        try store.saveResults(try OutcomeCodec.encode(OutcomeCodec.dto(from: o)), id: snap.id)
        let library = LibraryModel(store: store)
        library.refresh()
        _ = library.proposal()
        try library.group(projectName: "Test project", partIDs: nil)
        library.setStars(4, folder: snap.id, result: 0)
        // the index as an older app left it: the old words (none: "Strong enough"), no rule number
        var index = try XCTUnwrap(store.loadLibrary())
        let p = try XCTUnwrap(index.parts.firstIndex { $0.versions.contains { $0.folderID == snap.id } })
        let i = try XCTUnwrap(index.parts[p].versions.firstIndex { $0.folderID == snap.id })
        index.parts[p].versions[i].summary = [ResultSummary(massGrams: 11, worstCaseMargin: 0, accepted: true, achievedVolumeFraction: 0.5)]
        index.parts[p].versions[i].summaryRule = nil
        try store.saveLibrary(index)
        XCTAssertFalse(String(decoding: try Data(contentsOf: store.libraryURL), as: UTF8.self).contains("summaryRule"),
                       "premise: an older file has no rule number (nil is left out)")
        let again = LibraryModel(store: store)
        again.refresh()
        XCTAssertEqual(again.version(snap.id)?.summary?.first.map(LibraryStyle.verdictSymbol)?.label, "Strong enough",
                       "premise: the old words")
        XCTAssertTrue(LibraryTileWords.isStale(try XCTUnwrap(again.version(snap.id))))
        let done = expectation(description: "summaries")
        again.loadSummaries { done.fulfill() }
        wait(for: [done], timeout: 20)
        let s = try XCTUnwrap(again.version(snap.id)?.summary?.first)
        XCTAssertEqual(s.marginWords, "n/a", "★ worked out again under today's rule")
        XCTAssertEqual(LibraryStyle.verdictSymbol(s).label, "n/a")
        XCTAssertEqual(again.version(snap.id)?.summaryRule, LibraryTileWords.rule)
        XCTAssertEqual(again.version(snap.id)?.mark(for: 0).stars, 4, "★ his stars stay")
        XCTAssertFalse(LibraryTileWords.isStale(try XCTUnwrap(again.version(snap.id))), "read once, not every time")
    }

    @MainActor func testTheLibraryTileReadsUnknownOnlyWhenNothingIsStated() {
        XCTAssertEqual(LibraryTileWords.words(bareVines: nil, shownMargin: 0, accepted: true, flexible: false), "n/a", "★ unknown")
        XCTAssertNil(LibraryTileWords.words(bareVines: nil, shownMargin: 1.8, accepted: true, flexible: false), "a stated pass: today's")
        XCTAssertNil(LibraryTileWords.words(bareVines: nil, shownMargin: 0.9, accepted: false, flexible: false), "a stated fail: today's")
        XCTAssertNil(LibraryTileWords.words(bareVines: nil, shownMargin: 0, accepted: false, flexible: false), "★ a fail stays a fail")
        XCTAssertNil(LibraryTileWords.words(bareVines: nil, shownMargin: 0, accepted: true, flexible: true), "★ Flexible: unchanged")
        XCTAssertEqual(LibraryTileWords.words(bareVines: "On bare vines", shownMargin: 0, accepted: true, flexible: false),
                       "On bare vines", "bare vines keep their own words")
        func tile(_ words: String?, _ margin: Double, _ ok: Bool) -> (String, String) {
            let s = ResultSummary(massGrams: 7, worstCaseMargin: margin, accepted: ok, achievedVolumeFraction: 0.5, marginWords: words)
            return (LibraryStyle.margin(s), LibraryStyle.verdictSymbol(s).label)
        }
        let unknown = tile(LibraryTileWords.words(bareVines: nil, shownMargin: 0, accepted: true, flexible: false), 0, true)
        XCTAssertEqual(unknown.0, "n/a")
        XCTAssertEqual(unknown.1, "n/a", "★ never \"Strong enough\"")
        XCTAssertEqual(tile(nil, 1.8, true).1, "Strong enough")
        XCTAssertEqual(tile(nil, 0.9, false).1, "Not strong enough")
        let flex = tile(LibraryTileWords.words(bareVines: nil, shownMargin: 0, accepted: true, flexible: true), 0, true)
        XCTAssertEqual(flex.0, "0.0×", "★ Flexible: today's words")
        XCTAssertEqual(flex.1, "Strong enough", "★ Flexible: today's mark")
    }

    /// The results row: a stated margin with its tick; none stated reads "n/a" with no tick (never "0.0× ✓").
    @MainActor func testTheRowSaysNAWithNoTickWhenNoMarginIsStated() {
        func row(_ margin: Double) -> ResultsVersionRow {
            let v = OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 11, supportVolumeVoxels: 0,
                                    meshTriangleCount: 1, worstCaseMargin: margin, accepted: true, v3Passes: true,
                                    meshVertices: tri, meshIndices: [0, 1, 2])
            let tab = ResultsModel.buildTabs([v], voxelVolumeMM3: 1, knockdown: 1)[0]
            return ResultsVersions.row(tab, title: "a", margin: tab.worstCaseMargin)
        }
        XCTAssertTrue(row(1.8).subtitle.hasSuffix("1.8× ✓"), row(1.8).subtitle)
        XCTAssertEqual(row(1.8).margin, 1.8)
        let none = row(0)
        XCTAssertFalse(none.subtitle.contains("✓"), none.subtitle)
        XCTAssertFalse(none.subtitle.contains("0.0×"), none.subtitle)
        XCTAssertTrue(none.subtitle.hasSuffix(ResultsModel.massNA), none.subtitle)
        XCTAssertFalse(none.value.contains("0.0×"), none.value)
        XCTAssertNil(none.margin)
    }

    /// ★ #362 (12-11): a send for the shape still opening is ignored; another shape, or nothing opening, goes as today.
    func testARepeatSendForTheShapeStillOpeningIsIgnored() {
        let a = SendToLatticeShape(variantIndex: 1, fingerprint: 1001)
        XCTAssertTrue(SendToLatticeRule.ignoresRepeat(opening: a, sending: a))
        XCTAssertFalse(SendToLatticeRule.ignoresRepeat(opening: nil, sending: a))
        XCTAssertFalse(SendToLatticeRule.ignoresRepeat(opening: a, sending: SendToLatticeShape(variantIndex: 2, fingerprint: 1002)))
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
        let body = String(ws[start.lowerBound...].prefix(6000))   // sendToLattice, its openSentShape and showOnStage
        XCTAssertTrue(body.contains("let gate = VariantEntry.lattice(facts)"), "★ the existing entry gate")
        XCTAssertTrue(body.contains("AppPopups.shared.show(SendToLatticeCopy.title"), "★ a centred pop-up when it can't go")
        XCTAssertTrue(body.contains("goToStage(.lattice)"), "★ the Lattice stage")
        XCTAssertTrue(body.contains("sendToLatticeHeld = held"), "★ the shape is held while the splash asks")
        XCTAssertTrue(body.contains("model.saveAndStartNewVersion()"), "★ the version chip's own new version")
        XCTAssertTrue(body.contains("faceIDs: [], faceGeometry: []"), "★ the shape has no faces to tap")
        XCTAssertTrue(body.contains("latticeVariantContext = held.context"), "★ the existing variant page's context")
        XCTAssertFalse(body.contains("showLatticePage = true"), "★ his 12-11: the stage itself, never the old page")
        XCTAssertTrue(body.contains("project.sentShape = SendToLatticeShape("), "★ the shape kept on the version")
        XCTAssertTrue(ws.contains("            if latticeStageModeNeeded {\n"), "★ the splash's own first-visit rule, unchanged")
        XCTAssertTrue(ws.contains("if let held = sendToLatticeHeld { sendToLatticeHeld = nil; openSentShape(held) }"),
                      "★ a Structural / Aesthetic pick opens the stage on the sent shape")
        XCTAssertEqual(ws.components(separatedBy: "func sendToLattice(").count - 1, 1, "★ ONE function")
    }

    /// ★ his 12-11 (the R30 stopgap): an imported part's preview is untouched — the new engine's trigger is today's with only
    /// "not on a sent shape" added, and the old bake lays in the part's own mesh unless a shape is sent.
    func testTheImportedPartsPreviewIsUntouchedByTheStopgap() throws {
        let ws = try FlexibleSource.code("WorkspacePlaceholder.swift")
        XCTAssertTrue(ws.contains("""
            appSettings.newEngineTest && stage == .lattice && !showLatticePage && !sentShapeUp && !flexibleMain.owns(project, stage)
                        && project.importedFile != nil && LatticeLayoutPreview.draws(project.lattice)
            """), "★ the new engine's trigger: e46f224d's, with `!sentShapeUp` only")
        XCTAssertTrue(ws.contains("guard let mesh = sentShapeUp ? latticeVariantMesh : viewerMesh else { return }"),
                      "★ the old bake: the part's own mesh unless a shape is sent")
        XCTAssertTrue(ws.contains("stage == .lattice && !showLatticePage && project.sentShape != nil && latticeVariantContext != nil"),
                      "★ a sent shape only: the stage, a shape kept on the version, and it drawn")
    }

    /// ★ his 12-11: the sent shape is an optional field of the version, left out of its file when there is none, and not a
    /// setting (a version with one and without one have the same settings: the splash's pick makes no new version).
    func testTheSentShapeIsLeftOutWhenEmptyAndIsNoSetting() throws {
        func snap(_ s: SendToLatticeShape?) -> ProjectSnapshot {
            ProjectSnapshot(id: UUID(uuidString: "00000000-0000-0000-0000-000000000001")!, name: "P", material: "PLA", process: .fdm,
                            modelFileName: "model.stl", originalFileName: "p.stl", savedAt: Date(timeIntervalSince1970: 100),
                            selection: SelectionModel(), force: ForceModel(), quality: .fast, optimized: false, sentShape: s)
        }
        let none = try JSONEncoder().encode(snap(nil))
        XCTAssertFalse(String(decoding: none, as: UTF8.self).contains("sentShape"), "★ left out when empty")
        let sent = SendToLatticeShape(variantIndex: 1, fingerprint: 0xABC)
        let with = try JSONEncoder().encode(snap(sent))
        XCTAssertEqual(try JSONDecoder().decode(ProjectSnapshot.self, from: with).sentShape, sent, "★ kept and read back")
        XCTAssertNil(try JSONDecoder().decode(ProjectSnapshot.self, from: none).sentShape)
        XCTAssertTrue(VersionSettings.same(snap(nil), snap(sent)), "★ not a setting")
    }

    /// ★ his 12-11: a lattice made on a sent shape is the Lattice stage's (it keeps that through the results file); every
    /// other result opens where it did.
    func testALatticeOnASentShapeOpensInLatticeAndKeepsItThroughTheFile() throws {
        let report = LatticeReport(topologyID: "octet", cellMM: 7, generateRelativeDensity: 0.3, minRelativeDensity: 0.05,
                                   maxRelativeDensity: 0.9, regionScoped: true)
        let plain = Self.remoteOutcome().withLatticeReport(report)
        XCTAssertFalse(LatticeSavedResult.opensInLattice(plain), "★ the old page's re-lattice: as before (Topology's)")
        XCTAssertFalse(LatticeSavedResult.opensInLattice(Self.remoteOutcome()), "★ a Topology result: Topology")
        let marked = Self.remoteOutcome().withLatticeReport(report.markedOnSentShape())
        XCTAssertTrue(LatticeSavedResult.opensInLattice(marked), "★ on a sent shape: the Lattice stage")
        let back = try OutcomeCodec.decode(try OutcomeCodec.encode(OutcomeCodec.dto(from: marked)))
        XCTAssertEqual(back.latticeReport?.onSentShape, true, "★ through the results file")
        let plainBack = try OutcomeCodec.decode(try OutcomeCodec.encode(OutcomeCodec.dto(from: plain)))
        XCTAssertEqual(plainBack.latticeReport?.onSentShape, false)
        XCTAssertFalse(String(decoding: try OutcomeCodec.encode(OutcomeCodec.dto(from: plain)), as: UTF8.self).contains("onSentShape"),
                       "★ left out of every other result's file")
        XCTAssertTrue(RunRequest(modelPath: "m.step", material: "PLA", materialsPath: "", rulesPath: "", resolution: 32, projectName: "P").onSentShapeRun().onSentShape)
    }
}
