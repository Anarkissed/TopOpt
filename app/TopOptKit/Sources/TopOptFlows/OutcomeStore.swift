// OutcomeStore.swift — persist optimize results across app launches (persist-c).
//
// A run's `OptimizeOutcome` (variant meshes, stress fields, AND the optimization-
// history keyframes for playback) is far too heavy for the JSON snapshot, so it is
// serialized separately: the big `[Float]`/`[Int32]` arrays are packed as raw
// little-endian `Data` blobs (near the minimal on-disk size, memcpy-fast) inside
// Codable DTOs, encoded as a BINARY property list (which stores `Data` natively —
// no base64 bloat). The DTOs are `Sendable` so the encode + file write run off the
// main thread. Decode failures degrade gracefully to "no results" (the card still
// reads Optimized; opening just shows the original until a re-run).

import Foundation
import simd
import TopOptKit

enum OutcomeCodec {
    // MARK: DTOs (Sendable so they can cross to a background queue)

    struct MeshDTO: Codable, Sendable { let v: Data; let i: Data }

    struct VariantDTO: Codable, Sendable {
        let requestedVolumeFraction, achievedVolumeFraction, massGrams: Double
        // Handoff 104: the printed/count basis by name. Optional so blobs written
        // before this field existed still decode (→ nil → OptimizeVariant defaults it
        // to achievedVolumeFraction, i.e. the same count basis → identical savings).
        let printedFraction: Double?
        let supportVolumeVoxels, meshTriangleCount: Int
        let worstCaseMargin: Double
        // Release 26 (his 11-29, "one number"): core's margin_effective. Optional with a default, so blobs written
        // before it decode (→ nil → ShownMargin knocks the raw margin down at the version's infill, as Results did).
        var marginEffective: Double? = nil
        let accepted, v3Passes: Bool
        let minFeatureViolations: Int
        let minFeatureWarning: String
        let orientation: [Double]      // 3 components
        let maxStressMPa, maxInterlayerTensionMPa, inPlaneMargin, interlayerMargin: Double
        let meshVertices: Data
        let meshIndices: Data
        let vonMisesField: Data
        // M7.viz.3: the per-node FEA displacement field, persisted alongside the von
        // Mises field so a reopened project flexes without re-optimizing. Optional so
        // blobs written before this field existed still decode (→ empty → no flex
        // until a re-run), rather than failing the whole outcome.
        let displacementField: Data?
        // M7.viz.5 / handoff 122: the per-voxel Cauchy stress TENSOR, persisted so a
        // reopened run keeps the load→anchor flow overlay (previously DROPPED on the
        // round-trip — the exact 108/134 class of honesty bug, fixed here preemptively).
        // Optional so blobs written before this field existed still decode (→ empty →
        // the anchor-flow sub-mode stays gated until a re-run), never failing the outcome.
        let stressTensorField: Data?
        let keyframes: [MeshDTO]
        // WHERE THIS VARIANT'S PLASTIC IS (task 2026-08-03-growth-ladder). It MUST
        // survive the round-trip for the same reason `computedRemotely` must: a
        // reopened GROWTH result that lost it would show a growth variant with no
        // idea how much was added or where — and the tab headline would fall back
        // to the savings scale, rendering "+48% added" as "−−48% saved". Optional
        // so pre-growth blobs still decode (→ nil → a reduction variant, which is
        // exactly what they are).
        let addedMaterial: AddedMaterialDTO?
        // THE LATTICED OBJECT THIS RUNG ALSO PRODUCED (task 2026-08-07-lattice-
        // variants-on-screen). It MUST survive the round trip for the same reason
        // `addedMaterial` must: a reopened lattice run that lost it would show the
        // solid alone, which is precisely the silent substitution this task ends —
        // and the mass it would then show is the SOLID's, 114 g heavier than the
        // object on the worker. Optional so pre-lattice blobs still decode (→ nil
        // → a rung with no latticed alternative, which is what they are).
        let latticeAlternative: LatticeAlternativeDTO?
    }

    // The latticed alternative's facts, mirrored for persistence. The MESH is not
    // persisted and never was: it is a multi-gigabyte file on the worker, fetched
    // on demand and only when this device can hold it (`LatticeMeshBudget`). What
    // is persisted is what the screen needs to name it honestly without it.
    struct LatticeAlternativeDTO: Codable, Sendable {
        let requestedVolumeFraction: Double
        let meshName: String
        let massGrams: Double
        let accepted: Bool
        let margin: Double
        let triangleCount: Int
        let meshBytes: Int
        /// The per-variant certification receipt, raw. Optional because a rung
        /// whose receipt did not transfer still has a name, a size and a mesh to
        /// export — it simply shows its mass as n/a.
        let receiptJSON: Data?
    }

    // The core's per-variant added-material accounting, mirrored for persistence.
    struct AddedMaterialDTO: Codable, Sendable {
        let printedVoxels, insidePart, outsidePart, partSolidVoxels: Int
        let outsideFraction, outsideVolumeMM3, netAddedVolumeMM3: Double
        let outsideMassGrams, netAddedMassGrams: Double
        let targetSaturated: Bool
    }

    // Handoff 100's per-face "Keep clear" outcome, mirrored for persistence so a
    // reopened run keeps its honest clearance notes (ResultsModel.clearanceNotes).
    // `kind` is the raw value of `TopOptKit.ClearanceKind` (an Int enum).
    struct AppliedClearanceDTO: Codable, Sendable {
        let faceID: Int
        let kind: Int
        let voxelsFrozen: Int
        let inGrid: Bool
        /// ★ E4 (j): the cut piece's region; absent for a face (and in every older blob).
        var regionID: Int? = nil
    }

    // Handoff 124's per-face Face-protection outcome, mirrored for persistence so a
    // reopened run keeps its honest protection notes (ResultsModel.faceProtectionNotes)
    // — the same honesty-round-trip discipline as AppliedClearanceDTO, so a restored
    // outcome never silently drops what was preserved.
    struct AppliedFaceProtectionDTO: Codable, Sendable {
        let faceID: Int
        let voxelsFrozen: Int
        let depthVoxels: Int
        let thinnerThanDepth: Bool
    }

    // Handoff 2026-07-29-lattice-mode-ui — the lattice a run carried, mirrored for
    // persistence so a reopened lattice run keeps its honest lattice notes
    // (ResultsModel.latticeNotes), the same honesty-round-trip discipline as the
    // clearance/protection DTOs. `generated*` fields are present only when the worker
    // reported a lattice_export; all optional so pre-lattice blobs decode (→ nil).
    struct LatticeReportDTO: Codable, Sendable {
        let topologyID: String
        let cellMM: Double
        let generateRelativeDensity: Double
        let minRelativeDensity: Double
        let maxRelativeDensity: Double
        let regionScoped: Bool
        /// Optional so a blob written before bar B6 still decodes; absent reads as
        /// 0, which is the pre-B6 behaviour (the note falls back to the
        /// preview-scoped sentence) rather than an invented region count.
        let emittedRegions: Int?
        let genEmitSTL: Bool?
        let genEmit3MF: Bool?
        let genLatticedCells: Int?
        let genRegionVoxels: Int?
        let genTriangles: Int?
        let genStrutRadiusMinMM: Double?
        let genStrutRadiusMaxMM: Double?
        // Strut-strength REPORT (task 2026-07-31-lattice-strut-strength-report) —
        // mirrored so a reopened lattice run keeps BOTH margins and the
        // out-of-regime caveat (the OutcomeStore honesty rule: the DTO mirrors
        // every displayed fact, or a reopened result silently lies). All optional
        // so pre-report blobs decode (→ nil → no strut lines). Infinite margins
        // (an unloaded failure mode) are stored as nil and restored as +inf.
        let strutMarginInPlane: Double?
        let strutMarginInterlayer: Double?
        let strutZKnockdown: Double?
        let strutMinCellsPerMember: Double?
        let strutOutOfRegime: Bool?
        // SUB-FLOOR RETENTION (handoff 2026-08-04-subfloor-lattice-unloaded-regions).
        // The DTO must mirror OptimizeOutcome or a restored run silently loses WHY it
        // was out of regime — the exact class of drop this store has shipped before.
        // Optional so a blob written before this task still decodes.
        let strutSubfloorRetainedVoxels: Int?
        let strutSubfloorRegionStressFraction: Double?
        // THE PER-REGION RECEIPT (task 2026-08-05-lattice-retention-app-control).
        // Same honesty rule: a reopened run that forgot which of its regions got
        // nothing would silently lose the single number this whole task exists to
        // put on screen. Stored as the raw bytes core wrote. Optional so every blob
        // written before this task decodes → nil → no breakdown, which is honest.
        let regionCellsJSON: Data?
        // ★ ruling V1 (2026-09-29): marked faces with no shape to lattice, which a variant's
        // re-lattice left out. Optional and
        // written only when non-zero, so every other outcome is stored byte-for-byte as before.
        var variantFacesWithoutShape: Int? = nil
        // ★ ruling (g) (2026-09-30): the face regions (by name) it left out; written only when
        // non-empty, for the same reason.
        var variantRegionsWithoutShape: [String]? = nil
        // V1's own key (2026-09-29): a result whose job carried placed shapes only. Read so the
        // result keeps its line; written back only for such a result, so no other outcome moves.
        var variantFaceWallsLeftOut: Int? = nil
        // ★★ K4 (2026-10-11): the plan as laid — run_info's `grading.plan_by_region`, verbatim, written only when
        // the job carried a plan; its presence IS "this job carried a plan", so a reopened plan run keeps reading
        // the plan's figures instead of the law's. Optional, so every other blob is stored byte-for-byte as before.
        var planByRegionJSON: Data? = nil
        // ★ B7 slice 2 (ruling 3): the receipt's finish facts in words; written only when there are any.
        var finishLines: [String]? = nil
        // ★ #362 (12-11): a Lattice-stage run on a sent shape; written only when true, so every other outcome is stored
        // byte-for-byte as before.
        var onSentShape: Bool? = nil
    }

    struct OutcomeDTO: Codable, Sendable {
        var variants: [VariantDTO]
        // WHICH LADDER RAN (task 2026-08-03-growth-ladder). Same discipline as
        // `computedRemotely`: a reopened run that forgot its mode would present a
        // growth run's tabs under the reduction ladder's meaning ("lightest that
        // passes" instead of "smallest addition that passes") — the two are
        // opposite claims about the same numbers. Optional so pre-growth blobs
        // still decode (→ nil → false → reduction, which is what they are).
        let growthLadder: Bool?
        let stoppedOnMargin, cancelled: Bool
        let acceptedCount: Int
        let voxelVolumeMM3: Double
        let gridNx, gridNy, gridNz: Int
        let gridOrigin: [Double]       // 3 components
        let spacing: Double
        // LAN offload (097): the remote-compute flag MUST survive the persist/restore
        // round-trip, or a reopened remote result forgets it was computed on the Mac
        // and lies — the withheld mass renders as a plausible "0.0 g", the "computed on
        // Mac" note vanishes, and the stress/playback controls come back dead (the exact
        // 097 honesty gap this DTO once silently dropped). Optional so blobs written
        // before this field existed still decode (→ nil → false, correct: they predate
        // remote runs, and there is no honest value to recover for one anyway).
        let computedRemotely: Bool?
        // Optional so blobs written before this field existed still decode (→ nil →
        // no clearance notes), rather than failing the whole outcome. Empty when no
        // "Keep clear" clearance was declared.
        let appliedClearances: [AppliedClearanceDTO]?
        // Handoff 124 — same optional discipline: nil on pre-124 blobs (→ no
        // protection notes), empty when no Face protection was declared.
        let appliedFaceProtections: [AppliedFaceProtectionDTO]?
        // Handoff 134 — the run's DURATION (queue wait + solve seconds). It must
        // survive the round-trip for the same reason `computedRemotely` must: a
        // reopened result that lost it would have to re-derive a duration at display
        // time, and the only clock available then is `now()` — which is exactly the
        // observer-dependent "11 hours" this handoff removed. Optional so pre-134
        // blobs still decode (→ nil → no duration shown, honest for a result that
        // never recorded one).
        let queuedSeconds: Double?
        let solveSeconds: Double?
        // Handoff 2026-07-29-lattice-mode-ui — nil on pre-lattice blobs (→ no lattice
        // notes), present when the run carried a lattice.
        let latticeReport: LatticeReportDTO?
        // Task 2026-08-03-variant-entry-gating-and-retention (AJ5) — WHICH MACHINE
        // solved the run. Persisted for the same reason `computedRemotely` is: a
        // reopened result that forgot where it ran would put the app right back in
        // the position this task exists to fix — telling a user to "re-run it on a
        // Mac worker" when they may have done exactly that. nil on pre-AJ5 blobs and
        // on local runs; combined with `computedRemotely` by `SolvingMachine`, which
        // is the ONLY thing allowed to interpret the pair.
        let solvedBy: String?
        // ★ B5 (his Q1 answer "a: save the words", 11-04): the worker's report.json as it came. Without it a reopened
        // strengthen run lost "a · Just safe, b · +10 %, c · +20 %" (Results and the Library's tiles read them from it).
        // Optional, so a run without one (on the device) is stored byte for byte as before; an older blob decodes to nil.
        var reportJSON: Data? = nil
    }

    // MARK: OptimizeOutcome → DTO (cheap: array→Data is a memcpy)

    static func dto(from o: OptimizeOutcome) -> OutcomeDTO {
        var d = OutcomeDTO(
            variants: o.variants.map { v in
                VariantDTO(
                    requestedVolumeFraction: v.requestedVolumeFraction,
                    achievedVolumeFraction: v.achievedVolumeFraction,
                    massGrams: v.massGrams,
                    printedFraction: v.printedFraction,
                    supportVolumeVoxels: v.supportVolumeVoxels,
                    meshTriangleCount: v.meshTriangleCount,
                    worstCaseMargin: v.worstCaseMargin,
                    accepted: v.accepted, v3Passes: v.v3Passes,
                    minFeatureViolations: v.minFeatureViolations,
                    minFeatureWarning: v.minFeatureWarning,
                    orientation: [v.orientation.x, v.orientation.y, v.orientation.z],
                    maxStressMPa: v.maxStressMPa,
                    maxInterlayerTensionMPa: v.maxInterlayerTensionMPa,
                    inPlaneMargin: v.inPlaneMargin, interlayerMargin: v.interlayerMargin,
                    meshVertices: pack(v.meshVertices),
                    meshIndices: pack(v.meshIndices),
                    vonMisesField: pack(v.vonMisesField),
                    displacementField: pack(v.displacementField),
                    stressTensorField: pack(v.stressTensorField),
                    keyframes: v.keyframeMeshes.map { MeshDTO(v: pack($0.vertices), i: pack($0.indices)) },
                    addedMaterial: v.addedMaterial.map {
                        AddedMaterialDTO(printedVoxels: $0.printedVoxels,
                                         insidePart: $0.insidePart,
                                         outsidePart: $0.outsidePart,
                                         partSolidVoxels: $0.partSolidVoxels,
                                         outsideFraction: $0.outsideFraction,
                                         outsideVolumeMM3: $0.outsideVolumeMM3,
                                         netAddedVolumeMM3: $0.netAddedVolumeMM3,
                                         outsideMassGrams: $0.outsideMassGrams,
                                         netAddedMassGrams: $0.netAddedMassGrams,
                                         targetSaturated: $0.targetSaturated) },
                    latticeAlternative: v.latticeAlternative.map {
                        LatticeAlternativeDTO(
                            requestedVolumeFraction: $0.requestedVolumeFraction,
                            meshName: $0.meshName, massGrams: $0.massGrams,
                            accepted: $0.accepted, margin: $0.margin,
                            triangleCount: $0.triangleCount,
                            meshBytes: $0.meshBytes, receiptJSON: $0.receiptJSON) })
            },
            growthLadder: o.growthLadder,
            stoppedOnMargin: o.stoppedOnMargin, cancelled: o.cancelled,
            acceptedCount: o.acceptedCount, voxelVolumeMM3: o.voxelVolumeMM3,
            gridNx: o.gridNx, gridNy: o.gridNy, gridNz: o.gridNz,
            gridOrigin: [o.gridOrigin.x, o.gridOrigin.y, o.gridOrigin.z],
            spacing: o.spacing,
            computedRemotely: o.computedRemotely,
            appliedClearances: o.appliedClearances.map {
                AppliedClearanceDTO(faceID: $0.faceID, kind: $0.kind.rawValue,
                                    voxelsFrozen: $0.voxelsFrozen, inGrid: $0.inGrid,
                                    regionID: $0.regionID >= 0 ? $0.regionID : nil) },
            appliedFaceProtections: o.appliedFaceProtections.map {
                AppliedFaceProtectionDTO(faceID: $0.faceID, voxelsFrozen: $0.voxelsFrozen,
                                         depthVoxels: $0.depthVoxels,
                                         thinnerThanDepth: $0.thinnerThanDepth) },
            queuedSeconds: o.timing?.queuedSeconds,
            solveSeconds: o.timing?.solveSeconds,
            latticeReport: o.latticeReport.map { r in
                LatticeReportDTO(
                    topologyID: r.topologyID, cellMM: r.cellMM,
                    generateRelativeDensity: r.generateRelativeDensity,
                    minRelativeDensity: r.minRelativeDensity,
                    maxRelativeDensity: r.maxRelativeDensity,
                    regionScoped: r.regionScoped,
                    emittedRegions: r.emittedRegions,
                    genEmitSTL: r.generated?.emitSTL, genEmit3MF: r.generated?.emit3MF,
                    genLatticedCells: r.generated?.latticedCells,
                    genRegionVoxels: r.generated?.regionVoxels,
                    genTriangles: r.generated?.triangles,
                    genStrutRadiusMinMM: r.generated?.strutRadiusMinMM,
                    genStrutRadiusMaxMM: r.generated?.strutRadiusMaxMM,
                    strutMarginInPlane: r.strut.flatMap {
                        $0.marginInPlane.isFinite ? $0.marginInPlane : nil },
                    strutMarginInterlayer: r.strut.flatMap {
                        $0.marginInterlayer.isFinite ? $0.marginInterlayer : nil },
                    strutZKnockdown: r.strut?.zKnockdown,
                    strutMinCellsPerMember: r.strut.flatMap {
                        $0.minCellsPerMember.isFinite ? $0.minCellsPerMember : nil },
                    strutOutOfRegime: r.strut?.outOfRegime,
                    strutSubfloorRetainedVoxels: r.strut?.subfloorRetainedVoxels,
                    strutSubfloorRegionStressFraction:
                        r.strut?.subfloorRegionStressFraction,
                    regionCellsJSON: r.regionCellsJSON,
                    variantFacesWithoutShape: r.variantFacesWithoutShape > 0 ? r.variantFacesWithoutShape : nil,
                    variantRegionsWithoutShape: r.variantRegionsWithoutShape.isEmpty ? nil : r.variantRegionsWithoutShape,
                    variantFaceWallsLeftOut: r.variantLegacyFaceWallsLeftOut > 0 ? r.variantLegacyFaceWallsLeftOut : nil,
                    planByRegionJSON: r.planLaid?.rawJSON,
                    finishLines: r.finishLines.isEmpty ? nil : r.finishLines,
                    onSentShape: r.onSentShape ? true : nil) },
            solvedBy: o.solvedBy,
            reportJSON: o.reportJSON)
        for i in d.variants.indices where i < o.variants.count { d.variants[i].marginEffective = o.variants[i].marginEffective }
        return d
    }

    // MARK: DTO → OptimizeOutcome

    static func outcome(from d: OutcomeDTO) -> OptimizeOutcome {
        var out = OptimizeOutcome(
            variants: d.variants.map { v in
                OptimizeVariant(
                    requestedVolumeFraction: v.requestedVolumeFraction,
                    achievedVolumeFraction: v.achievedVolumeFraction,
                    printedFraction: v.printedFraction,
                    massGrams: v.massGrams,
                    supportVolumeVoxels: v.supportVolumeVoxels,
                    meshTriangleCount: v.meshTriangleCount,
                    worstCaseMargin: v.worstCaseMargin,
                    accepted: v.accepted, v3Passes: v.v3Passes,
                    minFeatureViolations: v.minFeatureViolations,
                    minFeatureWarning: v.minFeatureWarning,
                    orientation: vec(v.orientation),
                    maxStressMPa: v.maxStressMPa,
                    maxInterlayerTensionMPa: v.maxInterlayerTensionMPa,
                    inPlaneMargin: v.inPlaneMargin, interlayerMargin: v.interlayerMargin,
                    meshVertices: unpackFloats(v.meshVertices),
                    meshIndices: unpackInts(v.meshIndices),
                    vonMisesField: unpackFloats(v.vonMisesField),
                    displacementField: unpackFloats(v.displacementField ?? Data()),
                    stressTensorField: unpackFloats(v.stressTensorField ?? Data()),
                    keyframeMeshes: v.keyframes.map {
                        KeyframeMesh(vertices: unpackFloats($0.v), indices: unpackInts($0.i)) },
                    addedMaterial: v.addedMaterial.map {
                        AddedMaterial(printedVoxels: $0.printedVoxels,
                                                insidePart: $0.insidePart,
                                                outsidePart: $0.outsidePart,
                                                partSolidVoxels: $0.partSolidVoxels,
                                                outsideFraction: $0.outsideFraction,
                                                outsideVolumeMM3: $0.outsideVolumeMM3,
                                                netAddedVolumeMM3: $0.netAddedVolumeMM3,
                                                outsideMassGrams: $0.outsideMassGrams,
                                                netAddedMassGrams: $0.netAddedMassGrams,
                                                targetSaturated: $0.targetSaturated) },
                    latticeAlternative: v.latticeAlternative.map {
                        LatticeVariantAlternative(
                            requestedVolumeFraction: $0.requestedVolumeFraction,
                            meshName: $0.meshName, massGrams: $0.massGrams,
                            accepted: $0.accepted, margin: $0.margin,
                            triangleCount: $0.triangleCount,
                            meshBytes: $0.meshBytes, receiptJSON: $0.receiptJSON) })
            },
            stoppedOnMargin: d.stoppedOnMargin, cancelled: d.cancelled,
            acceptedCount: d.acceptedCount, voxelVolumeMM3: d.voxelVolumeMM3,
            gridNx: d.gridNx, gridNy: d.gridNy, gridNz: d.gridNz,
            gridOrigin: vec(d.gridOrigin), spacing: d.spacing,
            computedRemotely: d.computedRemotely ?? false,
            appliedClearances: (d.appliedClearances ?? []).map {
                AppliedClearance(faceID: $0.faceID,
                                 kind: TopOptKit.ClearanceKind(rawValue: $0.kind) ?? .face,
                                 voxelsFrozen: $0.voxelsFrozen, inGrid: $0.inGrid,
                                 regionID: $0.regionID ?? -1) },
            appliedFaceProtections: (d.appliedFaceProtections ?? []).map {
                AppliedFaceProtection(faceID: $0.faceID, voxelsFrozen: $0.voxelsFrozen,
                                      depthVoxels: $0.depthVoxels,
                                      thinnerThanDepth: $0.thinnerThanDepth) },
            // A duration exists only when the SOLVE time was recorded; a blob with
            // just a queue wait (impossible today, but decode defensively) is not a
            // duration and stays nil rather than reporting "solved 0s".
            timing: d.solveSeconds.map {
                RunTiming(queuedSeconds: d.queuedSeconds ?? 0, solveSeconds: $0) },
            latticeReport: d.latticeReport.map { r in
                LatticeReport(
                    topologyID: r.topologyID, cellMM: r.cellMM,
                    generateRelativeDensity: r.generateRelativeDensity,
                    minRelativeDensity: r.minRelativeDensity,
                    maxRelativeDensity: r.maxRelativeDensity,
                    regionScoped: r.regionScoped,
                    emittedRegions: r.emittedRegions ?? 0,
                    generated: r.genTriangles.map { tris in
                        LatticeReport.Generated(
                            emitSTL: r.genEmitSTL ?? true, emit3MF: r.genEmit3MF ?? false,
                            latticedCells: r.genLatticedCells ?? 0,
                            regionVoxels: r.genRegionVoxels ?? 0,
                            triangles: tris,
                            strutRadiusMinMM: r.genStrutRadiusMinMM ?? 0,
                            strutRadiusMaxMM: r.genStrutRadiusMaxMM ?? 0) },
                    // A strut report exists iff the z_knockdown echo was stored
                    // (it is always finite when the worker reported one); the
                    // margins themselves may be +inf and round-trip via nil.
                    strut: r.strutZKnockdown.map { zk in
                        LatticeReport.StrutStrength(
                            marginInPlane: r.strutMarginInPlane ?? .infinity,
                            marginInterlayer: r.strutMarginInterlayer ?? .infinity,
                            zKnockdown: zk,
                            minCellsPerMember: r.strutMinCellsPerMember ?? .infinity,
                            outOfRegime: r.strutOutOfRegime ?? false,
                            subfloorRetainedVoxels:
                                r.strutSubfloorRetainedVoxels ?? 0,
                            subfloorRegionStressFraction:
                                r.strutSubfloorRegionStressFraction ?? 0) },
                    regionCellsJSON: r.regionCellsJSON,
                    variantFacesWithoutShape: r.variantFacesWithoutShape ?? 0,
                    variantRegionsWithoutShape: r.variantRegionsWithoutShape ?? [],
                    variantLegacyFaceWallsLeftOut: r.variantFaceWallsLeftOut ?? 0,
                    planLaid: r.planByRegionJSON.map { LatticeReport.PlanLaid(planByRegionJSON: $0) },
                    finishLines: r.finishLines ?? [],
                    onSentShape: r.onSentShape ?? false) },
            solvedBy: d.solvedBy,
            // nil on a pre-growth blob → false → reduction, which is what it is.
            growthLadder: d.growthLadder ?? false,
            reportJSON: d.reportJSON)   // ★ B5 (Q1): the run's report, so a reopen keeps its words
        for i in out.variants.indices where i < d.variants.count { out.variants[i].marginEffective = d.variants[i].marginEffective }
        return out
    }

    // MARK: Encode / decode (binary plist)

    static func encode(_ dto: OutcomeDTO) throws -> Data {
        let encoder = PropertyListEncoder()
        encoder.outputFormat = .binary
        return try encoder.encode(dto)
    }

    static func decode(_ data: Data) throws -> OptimizeOutcome {
        outcome(from: try PropertyListDecoder().decode(OutcomeDTO.self, from: data))
    }

    // MARK: Array ↔ Data (raw little-endian; ARM64 + x86 are both LE)

    private static func pack<T>(_ a: [T]) -> Data { a.withUnsafeBytes { Data($0) } }

    private static func unpackFloats(_ d: Data) -> [Float] {
        guard !d.isEmpty else { return [] }
        var out = [Float](repeating: 0, count: d.count / MemoryLayout<Float>.stride)
        _ = out.withUnsafeMutableBytes { d.copyBytes(to: $0) }   // alignment-safe
        return out
    }

    private static func unpackInts(_ d: Data) -> [Int32] {
        guard !d.isEmpty else { return [] }
        var out = [Int32](repeating: 0, count: d.count / MemoryLayout<Int32>.stride)
        _ = out.withUnsafeMutableBytes { d.copyBytes(to: $0) }
        return out
    }

    private static func vec(_ a: [Double]) -> SIMD3<Double> {
        a.count == 3 ? SIMD3(a[0], a[1], a[2]) : .zero
    }
}
