// TopOptKit — the idiomatic Swift wrapper over the C++ TopOptBridge facade
// (ROADMAP M7.1). It converts the bridge's std::string/std::vector/POD results
// into Swift value types and closures, and turns BridgeError into thrown Swift
// errors. This is the surface the iPad app (M7.3+) and the headless macOS tests
// call; the app itself stays a thin SwiftUI shell over this.
import Foundation
import TopOptBridge

/// An error surfaced from the core through the bridge. `message` is the core
/// diagnostic (MaterialError / StlError / StepError / std::exception what()),
/// suitable for a user-facing toast (ROADMAP M7.3).
public struct TopOptError: Error, CustomStringConvertible {
    public let message: String
    public var description: String { message }
    public init(message: String) { self.message = message }
}

/// A material record from materials.json (ARCHITECTURE §6).
public struct Material: Equatable, Sendable {
    public let name: String
    public let youngsModulusMPa: Double
    public let yieldStrengthMPa: Double
    public let densityGCm3: Double
    public let zKnockdown: Double
    public let poisson: Double
    public let family: String
}

/// The EXACT B-rep surface geometry of one STEP face (keep-clear v2), the same
/// `topopt::StepFaceInfo` numbers the core clearance rasterizer freezes. The app
/// renders clearance volumes and derives "Auto · N mm" labels from THIS — never
/// an app-side tessellation fit, which would draw a different object than the run
/// actually keeps clear. All lengths mm, in the model/voxel frame.
public struct StepFaceGeometry: Equatable, Sendable, Codable {
    /// The face's surface class (mirrors `topopt::StepSurfaceKind`).
    public enum Kind: Int, Equatable, Sendable, Codable {
        case plane = 0
        case cylinder = 1
        case other = 2
    }
    public let kind: Kind
    /// Cylinder radius (mm); meaningful iff `kind == .cylinder`.
    public let cylinderRadiusMM: Double
    /// A point on the cylinder axis, and the UNIT axis direction (both zero unless
    /// `kind == .cylinder`). A swept-cylinder bolt clearance runs along this axis.
    public let axisPoint: SIMD3<Double>
    public let axisDir: SIMD3<Double>
    /// The OUTWARD unit plane normal and a point on the plane (both zero unless
    /// `kind == .plane`). A bounded-slab face clearance extrudes along the normal.
    public let planeNormal: SIMD3<Double>
    public let planeOrigin: SIMD3<Double>
    public init(kind: Kind, cylinderRadiusMM: Double = 0,
                axisPoint: SIMD3<Double> = .zero, axisDir: SIMD3<Double> = .zero,
                planeNormal: SIMD3<Double> = .zero, planeOrigin: SIMD3<Double> = .zero) {
        self.kind = kind
        self.cylinderRadiusMM = cylinderRadiusMM
        self.axisPoint = axisPoint
        self.axisDir = axisDir
        self.planeNormal = planeNormal
        self.planeOrigin = planeOrigin
    }
    /// A bore face the app can build a swept-cylinder clearance from.
    public var isCylinder: Bool { kind == .cylinder && cylinderRadiusMM > 0 }
    /// A planar face the app can build a bounded slab from.
    public var isPlane: Bool { kind == .plane }
}

/// An imported triangle mesh, laid out for a Metal vertex/index buffer
/// (ROADMAP M7.4). `vertices` is flattened xyz; `indices` is flattened triangle
/// corners; `faceIDs` is the per-triangle B-rep face id for STEP (empty for STL).
public struct ImportedMesh {
    public let vertices: [Float]
    public let indices: [Int32]
    public let faceIDs: [Int32]
    public let vertexCount: Int
    public let triangleCount: Int
    public let faceCount: Int
    public let watertight: Bool
    /// Per-B-rep-face exact surface geometry, indexed by face id (size
    /// `faceCount`; empty for STL). Keep-clear v2: lets the app draw clearance
    /// volumes from the same axis/radius/normal the core uses.
    public let faceGeometry: [StepFaceGeometry]
    /// Handoff 134: true when the faces were MANUFACTURED by the core's dihedral
    /// segmenter from a mesh (STL/3MF) rather than read from a B-rep. Display
    /// only — no behaviour branches on it, because a pseudo-face and a B-rep
    /// face are the same contract everywhere downstream.
    public let pseudoFaces: Bool
    public init(vertices: [Float], indices: [Int32], faceIDs: [Int32],
                vertexCount: Int, triangleCount: Int, faceCount: Int,
                watertight: Bool, faceGeometry: [StepFaceGeometry] = [],
                pseudoFaces: Bool = false) {
        self.vertices = vertices
        self.indices = indices
        self.faceIDs = faceIDs
        self.vertexCount = vertexCount
        self.triangleCount = triangleCount
        self.faceCount = faceCount
        self.watertight = watertight
        self.faceGeometry = faceGeometry
        self.pseudoFaces = pseudoFaces
    }
}

/// Why a mesh import was refused, and what the importer repaired on the way
/// (handoff 134). The app renders this as a plain-language sheet — a refusal is
/// never a crash and never a silent half-import.
public struct PartDiagnostics: Equatable, Sendable {

    /// A structural problem that makes a mesh unusable that the importer could
    /// not safely repair. Small holes ARE capped and duplicate facets ARE
    /// removed (Phase 2); what remains here is a defect with no single safe fix —
    /// self-intersection resolution and shell thickening are still not attempted.
    public enum Defect: Int, Equatable, Sendable, CaseIterable {
        case emptyMesh = 0
        case nonManifoldEdges = 1
        case openBoundary = 2
        case nonOrientable = 3
        case zeroThickness = 4
    }

    /// False for a STEP part: the B-rep path is not mesh-inspected.
    public let checked: Bool
    public let acceptable: Bool
    public let defects: [Defect]
    /// The core's own one-line description per defect, parallel to `defects`.
    public let defectText: [String]

    public let boundaryEdges: Int
    public let nonManifoldEdges: Int
    public let degenerateTriangles: Int
    /// Repairs applied automatically (reported, not hidden). The Phase-2 repairs
    /// (duplicate-facet removal and small-hole capping) change the user's
    /// geometry just as much as a weld, so they are carried through here too —
    /// a mesh accepted only because a hole was filled must still say so.
    public let weldedVertices: Int
    public let flippedTriangles: Int
    public let removedDuplicateTriangles: Int
    public let filledHoles: Int
    public let filledHoleTriangles: Int

    /// Measured in FILE units — an STL carries no unit, so the size hint on the
    /// unit prompt is built from this.
    public let volume: Double
    public let bboxMin: SIMD3<Double>
    public let bboxMax: SIMD3<Double>

    public init(checked: Bool, acceptable: Bool, defects: [Defect],
                defectText: [String], boundaryEdges: Int, nonManifoldEdges: Int,
                degenerateTriangles: Int, weldedVertices: Int,
                flippedTriangles: Int, removedDuplicateTriangles: Int = 0,
                filledHoles: Int = 0, filledHoleTriangles: Int = 0,
                volume: Double,
                bboxMin: SIMD3<Double>, bboxMax: SIMD3<Double>) {
        self.checked = checked
        self.acceptable = acceptable
        self.defects = defects
        self.defectText = defectText
        self.boundaryEdges = boundaryEdges
        self.nonManifoldEdges = nonManifoldEdges
        self.degenerateTriangles = degenerateTriangles
        self.weldedVertices = weldedVertices
        self.flippedTriangles = flippedTriangles
        self.removedDuplicateTriangles = removedDuplicateTriangles
        self.filledHoles = filledHoles
        self.filledHoleTriangles = filledHoleTriangles
        self.volume = volume
        self.bboxMin = bboxMin
        self.bboxMax = bboxMax
    }

    /// Longest bounding-box edge in file units — the number the unit prompt's
    /// sanity hint is phrased around.
    public var largestDimension: Double {
        max(bboxMax.x - bboxMin.x, max(bboxMax.y - bboxMin.y, bboxMax.z - bboxMin.z))
    }

    /// True iff the importer changed the geometry to make it usable. Includes
    /// the Phase-2 repairs: a mesh imported only because a duplicate facet was
    /// dropped or a small hole was capped was still changed, and saying so is
    /// the whole point of the repair note.
    public var didRepair: Bool {
        weldedVertices > 0 || flippedTriangles > 0 || degenerateTriangles > 0
            || removedDuplicateTriangles > 0 || filledHoles > 0
    }
}

/// A voxel-grid summary (ROADMAP M1.5).
public struct VoxelSummary {
    public let nx: Int
    public let ny: Int
    public let nz: Int
    public let spacing: Double
    public let solidVoxels: Int
}

/// One isosurface frame of a variant's optimization history (playback): flattened
/// xyz vertices + triangle-corner indices (local to the frame).
public struct KeyframeMesh: Equatable, Sendable {
    public let vertices: [Float]
    public let indices: [Int32]
    public init(vertices: [Float], indices: [Int32]) {
        self.vertices = vertices
        self.indices = indices
    }
}


/// The core's STRUCTURED explanation of one variant's gate verdict — report.json's
/// `"diagnosis"` object (handoff 2026-08-02-gate-diagnosis-recommendations).
///
/// *** IT EXPLAINS A VERDICT; IT NEVER CARRIES ONE. *** `OptimizeVariant.accepted`
/// and `worstCaseMargin` are the gate's, and this was written from them.
///
/// WHY IT EXISTS. A real run (fingerprint 9f6738726016, WallMount bracket) told the
/// user "the strongest variant's worst-case stress margin was 0.00× — try a stronger
/// material, a coarser resolution, or a lighter load." The 0.00 was a max over an
/// EMPTY array; the part's own worst case was 2.78× — nearly 2× the 1.5 requirement —
/// and what rejected it was the f^1.5 infill knockdown at 35% infill (2.78 × 0.35^1.5
/// = 0.58). The material was fine and the resolution was irrelevant.
public struct GateDiagnosis: Equatable, Sendable {
    /// Which term BINDS. Exactly one, decided by the core from the gate's own
    /// arithmetic. `.knockdown` is the motivating case: the part clears the
    /// requirement and the sparse-infill knockdown takes it under.
    public enum Term: String, Sendable {
        case none, loadPath = "load_path", inPlane = "in_plane"
        case interlayer, knockdown, minFeature = "min_feature"
    }

    /// One change the core PRICED THROUGH THE REAL GATE and confirmed passes.
    /// A candidate that did not pass was dropped, never emitted — so anything
    /// here is a measurement, not a suggestion.
    public struct Recommendation: Equatable, Sendable {
        public let lever: String          // "infill", "material", "build_orientation", ...
        public let parameter: String      // "infill_percent"
        public let currentValue: Double
        public let proposedValue: Double
        public let proposedLabel: String  // "67%", "PA12", "(0.000, 0.000, 1.000)"
        /// The gate's OWN number under this proposal, against the SAME requirement
        /// the verdict used. `marginAtProposal >= marginRequired` on every emitted row.
        public let marginAtProposal: Double
        public let marginRequired: Double
        /// True on every gate-priced row. The one lever that sets it false is
        /// `resolution`, whose quantity is the §7 V3 min-feature count rather than
        /// the stress margin; it states its own criterion in `note`.
        public let verifiedThroughGate: Bool
        /// This number divides by the material's z_knockdown, which is a seeded,
        /// human-tuned constant with no measured source. When true, `provenance`
        /// must be shown WITH the number.
        public let inheritsUnsourcedZKnockdown: Bool
        public let provenance: String
        public let note: String

        public init(lever: String, parameter: String, currentValue: Double,
                    proposedValue: Double, proposedLabel: String,
                    marginAtProposal: Double, marginRequired: Double,
                    verifiedThroughGate: Bool,
                    inheritsUnsourcedZKnockdown: Bool, provenance: String,
                    note: String) {
            self.lever = lever
            self.parameter = parameter
            self.currentValue = currentValue
            self.proposedValue = proposedValue
            self.proposedLabel = proposedLabel
            self.marginAtProposal = marginAtProposal
            self.marginRequired = marginRequired
            self.verifiedThroughGate = verifiedThroughGate
            self.inheritsUnsourcedZKnockdown = inheritsUnsourcedZKnockdown
            self.provenance = provenance
            self.note = note
        }
    }

    public let binding: Term
    public let bindingValue: Double
    public let requiredValue: Double
    public let ratio: Double
    /// The part's OWN worst-case margin, before the sparse-infill knockdown.
    public let marginWorstCaseRaw: Double
    public let marginInPlaneRaw: Double
    public let marginInterlayerRaw: Double
    /// What the gate actually compared. Differs from `marginWorstCaseRaw` by the
    /// knockdown — 4.8× on the motivating run — and only one of them explains a
    /// refusal, which is why both are always carried.
    public let marginEffective: Double
    public let knockdownFactor: Double
    public let infillPercent: Double
    public let minFeatureViolations: Int
    public let inheritsUnsourcedZKnockdown: Bool
    public let provenance: String
    /// No admissible print setting clears the gate. `noFixReason` then names the
    /// BINDING PHYSICAL QUANTITY instead of listing things to try.
    public let noSettingFixesThis: Bool
    public let noFixReason: String
    /// On an ACCEPTED part: the lowest infill that still passes ("passes at 35%;
    /// would still pass at 22%"). nil when it was not computed.
    public let headroomMinInfillPercent: Double?
    public let recommendations: [Recommendation]

    public init(binding: Term, bindingValue: Double, requiredValue: Double,
                ratio: Double, marginWorstCaseRaw: Double, marginInPlaneRaw: Double,
                marginInterlayerRaw: Double, marginEffective: Double,
                knockdownFactor: Double, infillPercent: Double,
                minFeatureViolations: Int, inheritsUnsourcedZKnockdown: Bool,
                provenance: String, noSettingFixesThis: Bool, noFixReason: String,
                headroomMinInfillPercent: Double?,
                recommendations: [Recommendation]) {
        self.binding = binding
        self.bindingValue = bindingValue
        self.requiredValue = requiredValue
        self.ratio = ratio
        self.marginWorstCaseRaw = marginWorstCaseRaw
        self.marginInPlaneRaw = marginInPlaneRaw
        self.marginInterlayerRaw = marginInterlayerRaw
        self.marginEffective = marginEffective
        self.knockdownFactor = knockdownFactor
        self.infillPercent = infillPercent
        self.minFeatureViolations = minFeatureViolations
        self.inheritsUnsourcedZKnockdown = inheritsUnsourcedZKnockdown
        self.provenance = provenance
        self.noSettingFixesThis = noSettingFixesThis
        self.noFixReason = noFixReason
        self.headroomMinInfillPercent = headroomMinInfillPercent
        self.recommendations = recommendations
    }

    /// THE ONE decoder, for both sources: a LAN run's report.json variant object and
    /// the on-device bridge's per-variant `diagnosis_json`. Both are the core's own
    /// emitter output, so one shape and one reader.
    public static func decode(_ o: [String: Any]) -> GateDiagnosis? {
        guard let term = o["binding_term"] as? String,
              let binding = Term(rawValue: term) else { return nil }
        func num(_ k: String) -> Double { (o[k] as? Double) ?? 0 }
        let recs: [Recommendation] = (o["recommendations"] as? [[String: Any]] ?? [])
            .map { r in
                Recommendation(
                    lever: r["lever"] as? String ?? "",
                    parameter: r["parameter"] as? String ?? "",
                    currentValue: r["current_value"] as? Double ?? 0,
                    proposedValue: r["proposed_value"] as? Double ?? 0,
                    proposedLabel: r["proposed_label"] as? String ?? "",
                    marginAtProposal: r["margin_effective_at_proposal"] as? Double ?? 0,
                    marginRequired: r["margin_required"] as? Double ?? 0,
                    verifiedThroughGate: r["verified_through_gate"] as? Bool ?? false,
                    inheritsUnsourcedZKnockdown:
                        r["inherits_unsourced_z_knockdown"] as? Bool ?? false,
                    provenance: r["provenance"] as? String ?? "",
                    note: r["note"] as? String ?? "")
            }
        return GateDiagnosis(
            binding: binding,
            bindingValue: num("binding_value"),
            requiredValue: num("required_value"),
            ratio: num("ratio"),
            marginWorstCaseRaw: num("margin_worst_case_raw"),
            marginInPlaneRaw: num("margin_in_plane_raw"),
            marginInterlayerRaw: num("margin_interlayer_raw"),
            marginEffective: num("margin_effective"),
            knockdownFactor: num("knockdown_factor"),
            infillPercent: num("infill_percent"),
            minFeatureViolations: o["min_feature_violations"] as? Int ?? 0,
            inheritsUnsourcedZKnockdown:
                o["inherits_unsourced_z_knockdown"] as? Bool ?? false,
            provenance: o["provenance"] as? String ?? "",
            noSettingFixesThis: o["no_setting_fixes_this"] as? Bool ?? false,
            noFixReason: o["no_fix_reason"] as? String ?? "",
            headroomMinInfillPercent: o["headroom_min_infill_percent"] as? Double,
            recommendations: recs)
    }

    /// Decode from the bridge's raw JSON string (empty / malformed -> nil).
    public static func decode(json: String) -> GateDiagnosis? {
        guard !json.isEmpty, let data = json.data(using: .utf8),
              let obj = try? JSONSerialization.jsonObject(with: data),
              let dict = obj as? [String: Any] else { return nil }
        return decode(dict)
    }
}

/// WHERE ONE VARIANT'S PLASTIC IS, relative to the ORIGINAL imported part
/// (task 2026-08-03-growth-ladder) — the core's `AddedMaterialReport`, verbatim.
///
/// On a GROWTH run ("minimize plastic" unticked) this is the HEADLINE, not a
/// footnote: the user unticked the box to say "you may add plastic to reach the
/// strength I asked for", and the answer to that is how much was added and where.
/// `nil` on every REDUCTION run — nothing measured it, and a zeroed struct would
/// read as "nothing was added" rather than "this was never asked".
public struct AddedMaterial: Equatable, Sendable {
    /// Printed voxels of this variant, and the split by whether each lies inside
    /// the original part envelope or outside it. `insidePart + outsidePart ==
    /// printedVoxels`, always.
    public let printedVoxels: Int
    public let insidePart: Int
    public let outsidePart: Int
    /// The original part's own solid voxel count — the denominator every fraction
    /// here is taken against, carried so nothing has to reconstruct it.
    public let partSolidVoxels: Int
    /// `outsidePart / printedVoxels` — "what share of the object I am about to
    /// print is material that was not in my model".
    public let outsideFraction: Double
    /// Volumes on the voxel basis (mm³) and the NET change against the part
    /// (printed − part, so NEGATIVE if this variant prints LESS than the part —
    /// which is what a growth rung that could not reach its target looks like, and
    /// it must be visible rather than hidden).
    public let outsideVolumeMM3: Double
    public let netAddedVolumeMM3: Double
    /// The same two on the mass basis (grams), sharing the printed voxel count the
    /// reported mass uses, so "added" and "printed" can never disagree.
    public let outsideMassGrams: Double
    public let netAddedMassGrams: Double
    /// The rung asked for more material than the design box could hold, so it ran
    /// at "fill the box" rather than at the fraction its line requests. Not a
    /// strength verdict — but the achieved fraction must not be read as though the
    /// request had been honoured.
    public let targetSaturated: Bool

    public init(printedVoxels: Int, insidePart: Int, outsidePart: Int,
                partSolidVoxels: Int, outsideFraction: Double,
                outsideVolumeMM3: Double, netAddedVolumeMM3: Double,
                outsideMassGrams: Double, netAddedMassGrams: Double,
                targetSaturated: Bool = false) {
        self.printedVoxels = printedVoxels
        self.insidePart = insidePart
        self.outsidePart = outsidePart
        self.partSolidVoxels = partSolidVoxels
        self.outsideFraction = outsideFraction
        self.outsideVolumeMM3 = outsideVolumeMM3
        self.netAddedVolumeMM3 = netAddedVolumeMM3
        self.outsideMassGrams = outsideMassGrams
        self.netAddedMassGrams = netAddedMassGrams
        self.targetSaturated = targetSaturated
    }
}

/// One evaluated volume-fraction rung of a minimize_plastic run.
/// One load scenario's own fields on a variant's design (same grid and layouts as the variant's plain fields).
public struct ScenarioFieldSet: Equatable, Sendable {
    public let name: String
    public let vonMises: [Float]
    public let displacement: [Float]
    public init(name: String, vonMises: [Float], displacement: [Float]) {
        self.name = name; self.vonMises = vonMises; self.displacement = displacement
    }
}

public struct OptimizeVariant {
    public let requestedVolumeFraction: Double
    /// The PRINTED/count-basis volume fraction (#{ρ>0.5}/part_solid); savings is its
    /// complement (1 - achievedVolumeFraction) and shares the reported mass's voxel
    /// count, so the two can never disagree (handoff 094/104). Kept as the app's
    /// savings basis under this name for continuity; `printedFraction` names it too.
    public let achievedVolumeFraction: Double
    /// Handoff 104 (additive): the printed/count basis by its canonical name — equal
    /// to `achievedVolumeFraction`. Distinct from the core report's optimizer-achieved
    /// (continuous) `volume_fraction`; surfaced so any UI showing both can label them
    /// "optimizer achieved" vs "printed" rather than two unlabeled percentages.
    public let printedFraction: Double
    public let massGrams: Double
    public let supportVolumeVoxels: Int
    public let meshTriangleCount: Int
    public let worstCaseMargin: Double
    /// Release 26 (his 11-29, "one number"): core's `margin_effective` for this version, the margin after the infill
    /// knockdown, the number the gate compared. nil when the run did not carry it (results saved before release 26,
    /// device runs); `ShownMargin` then knocks the raw `worstCaseMargin` down at the version's own infill.
    public var marginEffective: Double? = nil
    public let accepted: Bool
    public let v3Passes: Bool
    /// M5.2b min-feature violation count (solid regions thinner than 2 voxels).
    /// REPORT-ONLY (DECISIONS 2026-07-06): advisory, never gates `accepted`.
    public let minFeatureViolations: Int
    /// The human-readable min-feature warning, or "" when there are none.
    public let minFeatureWarning: String
    /// M7.8 — the chosen build orientation (M4.4 winning unit build direction),
    /// for the results orientation sheet.
    public let orientation: SIMD3<Double>
    /// M7.8 — peak stresses for the chosen orientation (MPa). `maxStressMPa` (max
    /// von Mises) drives the stress legend's shared scale; `maxInterlayerTensionMPa`
    /// is the raw layer-plane tension behind the "Layer shear" readout.
    public let maxStressMPa: Double
    public let maxInterlayerTensionMPa: Double
    /// M7.8 — the two margin components (safety factors; larger is safer). The
    /// worst case is `worstCaseMargin`; `interlayerMargin` classifies layer shear.
    public let inPlaneMargin: Double
    public let interlayerMargin: Double
    /// M7.8 — the extracted+cleaned variant isosurface for display: flattened xyz
    /// vertices and flattened triangle-corner indices (empty for a cancelled rung).
    public let meshVertices: [Float]
    public let meshIndices: [Int32]
    /// M7.8 — per-voxel von Mises stress (MPa), grid-indexed against the outcome's
    /// grid metadata, for the stress overlay. Empty for a cancelled rung.
    public let vonMisesField: [Float]
    /// M7.disp — the per-node displacement field (mm), DOF-ordered: entries
    /// [3n, 3n+1, 3n+2] are (ux, uy, uz) of grid node n (corner (a,b,c) at index
    /// (c*(gridNy+1)+b)*(gridNx+1)+a; count 3*(gridNx+1)*(gridNy+1)*(gridNz+1)).
    /// The companion of `vonMisesField` that M7.viz.3's flex animation displaces
    /// mesh vertices by; zero on nodes attached only to non-printed voxels, empty
    /// for a cancelled rung.
    public let displacementField: [Float]
    /// M7.viz.5 (load→anchor flow) — the per-voxel Cauchy stress tensor, grid-indexed
    /// and flattened: voxel `idx` occupies entries `[6*idx .. 6*idx+5]` in Voigt order
    /// `[xx, yy, zz, xy, yz, zx]` with TRUE shear (τ, not doubled), MPa; size
    /// `6·voxelCount`. The tensor `vonMisesField` is derived from, exposed per voxel so
    /// the app can integrate load→anchor flux streamlines (`F = σ·d̂`). Zero on
    /// non-printed voxels (companion to `vonMisesField`); empty for a cancelled rung.
    public let stressTensorField: [Float]
    /// ★ LOAD SCENARIOS (core scenario_fields.bin v1, his ask 2026-10-27 "the scenario selector changes the views"): each
    /// scenario's OWN von Mises + displacement on this design, in report order. Empty on a one-scenario run or an older
    /// core; the plain fields above stay the GOVERNING scenario's.
    public var scenarioFields: [ScenarioFieldSet] = []
    /// Optimization-history keyframes (playback): the isosurface from ~solid (first)
    /// to optimized (last). Empty when playback capture is off.
    public let keyframeMeshes: [KeyframeMesh]
    /// WHY this rung's verdict is what it is (handoff 2026-08-02-gate-diagnosis-
    /// recommendations). nil when the run did not arm the diagnosis. It EXPLAINS
    /// `accepted` / `worstCaseMargin` above and never contradicts them.
    public let diagnosis: GateDiagnosis?
    /// WHERE THIS VARIANT'S PLASTIC IS (task 2026-08-03-growth-ladder). nil on a
    /// REDUCTION run — the question was never asked — and the headline of a GROWTH
    /// one. See `AddedMaterial`.
    public let addedMaterial: AddedMaterial?
    /// THE LATTICED OBJECT THIS RUNG ALSO PRODUCED (task 2026-08-07-lattice-
    /// variants-on-screen). A lattice optimize run makes TWO objects per accepted
    /// rung — this solid one and a latticed alternative — and until this field
    /// existed the second was unreachable from the app: it lived on the worker as
    /// a mesh and a receipt that nothing fetched. Carries the latticed object's own
    /// MASS, margin, verdict and size, and the name of its mesh; deliberately NOT
    /// its geometry (see `LatticeVariantAlternative`). nil on every non-lattice
    /// run, and on any rung whose lattice was refused or ungradeable.
    public let latticeAlternative: LatticeVariantAlternative?

    public init(requestedVolumeFraction: Double, achievedVolumeFraction: Double,
                printedFraction: Double? = nil,
                massGrams: Double, supportVolumeVoxels: Int, meshTriangleCount: Int,
                worstCaseMargin: Double, accepted: Bool, v3Passes: Bool,
                minFeatureViolations: Int = 0, minFeatureWarning: String = "",
                orientation: SIMD3<Double> = .zero, maxStressMPa: Double = 0,
                maxInterlayerTensionMPa: Double = 0, inPlaneMargin: Double = 0,
                interlayerMargin: Double = 0, meshVertices: [Float] = [],
                meshIndices: [Int32] = [], vonMisesField: [Float] = [],
                displacementField: [Float] = [], stressTensorField: [Float] = [],
                keyframeMeshes: [KeyframeMesh] = [],
                diagnosis: GateDiagnosis? = nil,
                addedMaterial: AddedMaterial? = nil,
                latticeAlternative: LatticeVariantAlternative? = nil) {
        self.requestedVolumeFraction = requestedVolumeFraction
        self.achievedVolumeFraction = achievedVolumeFraction
        // printedFraction defaults to achievedVolumeFraction: on the app the two are
        // the same count basis (handoff 104), and this keeps every existing caller
        // (and persisted blobs decoded before this field existed) byte-identical.
        self.printedFraction = printedFraction ?? achievedVolumeFraction
        self.massGrams = massGrams
        self.supportVolumeVoxels = supportVolumeVoxels
        self.meshTriangleCount = meshTriangleCount
        self.worstCaseMargin = worstCaseMargin
        self.accepted = accepted
        self.v3Passes = v3Passes
        self.minFeatureViolations = minFeatureViolations
        self.minFeatureWarning = minFeatureWarning
        self.orientation = orientation
        self.maxStressMPa = maxStressMPa
        self.maxInterlayerTensionMPa = maxInterlayerTensionMPa
        self.inPlaneMargin = inPlaneMargin
        self.interlayerMargin = interlayerMargin
        self.meshVertices = meshVertices
        self.meshIndices = meshIndices
        self.vonMisesField = vonMisesField
        self.displacementField = displacementField
        self.stressTensorField = stressTensorField
        self.keyframeMeshes = keyframeMeshes
        self.diagnosis = diagnosis
        self.addedMaterial = addedMaterial
        self.latticeAlternative = latticeAlternative
    }

    /// The same variant with DIFFERENT GEOMETRY — the smooth-then-lattice handoff
    /// (handoff 2026-08-02-smoothing-page, bar AE8). A kept smoothing replaces the
    /// mesh and NOTHING else: the rung, the field, the margins and the run's own
    /// record travel unchanged, because smoothing changed the surface and not which
    /// variant this is. The margins deliberately stay the RUN's — the smoothing
    /// page's own receipt carries the smoothed geometry's certification, and
    /// copying it in here would silently restate one solver's answer as another's.
    public func withGeometry(vertices: [Float], indices: [Int32]) -> OptimizeVariant {
        OptimizeVariant(
            requestedVolumeFraction: requestedVolumeFraction,
            achievedVolumeFraction: achievedVolumeFraction,
            printedFraction: printedFraction, massGrams: massGrams,
            supportVolumeVoxels: supportVolumeVoxels,
            meshTriangleCount: indices.count / 3,
            worstCaseMargin: worstCaseMargin, accepted: accepted,
            v3Passes: v3Passes, minFeatureViolations: minFeatureViolations,
            minFeatureWarning: minFeatureWarning, orientation: orientation,
            maxStressMPa: maxStressMPa,
            maxInterlayerTensionMPa: maxInterlayerTensionMPa,
            inPlaneMargin: inPlaneMargin, interlayerMargin: interlayerMargin,
            meshVertices: vertices, meshIndices: indices,
            vonMisesField: vonMisesField, displacementField: displacementField,
            stressTensorField: stressTensorField, keyframeMeshes: keyframeMeshes,
            diagnosis: diagnosis, addedMaterial: addedMaterial,
            // The latticed alternative travels with the rung, not with the solid
            // SURFACE this call replaces. Smoothing the solid does not un-produce
            // the lattice the run wrote, and dropping it here would make a rung's
            // latticed object vanish from the screen the moment its solid was
            // smoothed — the same disappearance this task exists to end.
            latticeAlternative: latticeAlternative)
    }
}

/// How long a run actually took, in the run's OWN frame of reference — never the
/// viewer's (handoff 134, results-integrity item 1).
///
/// The incident: a 40m53s remote solve looked at the next morning reported "11
/// hours", because the only duration the app had was wall time measured against
/// `now()` (or against the moment the client re-attached). Both are properties of
/// WHEN SOMEONE LOOKED, not of the run. A duration that drifts with the observer is
/// a number describing a different object than the file — the same reject class as
/// a fabricated mass.
///
/// So the duration is CARRIED, not computed at display time:
///   * a remote run reads the worker's own record (`created_at` / `started_at` /
///     `finished_at` on `GET /jobs/{id}`), the same timestamps the Mac's menu shows;
///   * a local run stamps its own start/finish while it is genuinely running.
/// Nothing downstream may reconstruct it from `Date()`. `nil` (no timing at all)
/// is the honest fallback — the results screen then shows NO duration rather than
/// an observer-dependent one.
///
/// `queuedSeconds` is the wait BEFORE the solve began (a worker queue is real time
/// the user waited but not time the part was being solved). It is reported
/// separately — "waited 4m · solved 40m 53s" — so neither number absorbs the other.
public struct RunTiming: Equatable, Sendable {
    /// Seconds spent QUEUED before the solve started. 0 for a local run (nothing
    /// queues) and for a remote job promoted immediately.
    public let queuedSeconds: TimeInterval
    /// Seconds spent SOLVING: finish − start, measured where the solve happened.
    public let solveSeconds: TimeInterval

    public init(queuedSeconds: TimeInterval = 0, solveSeconds: TimeInterval) {
        // Clamp rather than trust: a worker clock adjustment (or a garbled field)
        // must not produce a negative "duration" the UI would render as nonsense.
        self.queuedSeconds = Swift.max(0, queuedSeconds)
        self.solveSeconds = Swift.max(0, solveSeconds)
    }

    /// Build from the worker's epoch timestamps. Returns nil unless BOTH ends of the
    /// solve are known — a job with no `finished_at` has no truthful duration yet,
    /// and inventing one from `now()` is the bug this type exists to prevent.
    public static func fromWorker(createdAt: Double?, startedAt: Double?,
                                  finishedAt: Double?) -> RunTiming? {
        guard let finished = finishedAt else { return nil }
        // A job that never recorded a promotion start (a pre-121 worker) still has an
        // honest total: created → finished, all of it attributed to the solve, with
        // no queue claim we can't support.
        guard let started = startedAt else {
            guard let created = createdAt else { return nil }
            return RunTiming(queuedSeconds: 0, solveSeconds: finished - created)
        }
        return RunTiming(queuedSeconds: createdAt.map { started - $0 } ?? 0,
                         solveSeconds: finished - started)
    }

    /// "40m 53s" / "1h 04m" / "38s" — the exact solve time, locale-independent so it
    /// is unit-testable and matches the worker's own reading of the same interval.
    public static func clock(_ seconds: TimeInterval) -> String {
        let t = Int(Swift.max(0, seconds).rounded())
        let (h, m, s) = (t / 3600, (t % 3600) / 60, t % 60)
        if h > 0 { return String(format: "%dh %02dm", h, m) }
        if m > 0 { return "\(m)m \(s)s" }
        return "\(s)s"
    }

    /// The results/summary line. "solved 40m 53s", or "waited 4m 12s · solved 40m 53s"
    /// when the run sat in the worker's queue first. The queue wait is shown ONLY when
    /// it is real (≥ 1s) — a zero wait is not worth a clause.
    public var summary: String {
        let solved = "solved \(RunTiming.clock(solveSeconds))"
        guard queuedSeconds >= 1 else { return solved }
        return "waited \(RunTiming.clock(queuedSeconds)) · \(solved)"
    }
}

/// The outcome of a minimize_plastic run (ROADMAP M5.3 / M7.7).
public struct OptimizeOutcome {
    public var variants: [OptimizeVariant]   // var (release 26): a reopened outcome sets each marginEffective
    public let stoppedOnMargin: Bool
    public let cancelled: Bool
    public let acceptedCount: Int
    /// M7.8 — the run's voxel volume (mm³ == spacing³), for turning a variant's
    /// `supportVolumeVoxels` count into a cm³ support estimate.
    public let voxelVolumeMM3: Double
    /// M7.8 — the run's voxel grid (dims, min-corner origin, spacing), for sampling
    /// a variant's `vonMisesField` at a mesh vertex (index (k*ny+j)*nx+i).
    public let gridNx: Int
    public let gridNy: Int
    public let gridNz: Int
    public let gridOrigin: SIMD3<Double>
    public let spacing: Double
    /// LAN offload (handoff 097): true when this outcome was computed on a remote
    /// worker via `topopt-cli`, which serialises meshes + the scalar report but NOT
    /// the per-voxel von Mises / displacement / stress-tensor fields, the playback
    /// keyframes, or the mass. The results screen uses this to render those fields
    /// as explicitly UNAVAILABLE ("computed on Mac — n/a in this build") rather than
    /// as a plausible-but-wrong 0 g / blank overlay. Default false → local runs are
    /// byte-identical (a local outcome never sets this).
    public let computedRemotely: Bool

    /// Handoff 100 — what each declared "Keep clear" clearance actually did on the
    /// solved grid, so the results screen states it HONESTLY: which face, which
    /// kind, how many voxels it forbade, and whether the region reached the grid at
    /// all (`inGrid == false` → a silent no-op the UI SURFACES rather than hides).
    /// Empty when no clearance was declared.
    public let appliedClearances: [AppliedClearance]

    /// Handoff 124 — what each declared Face protection actually preserved on the
    /// solved grid, so the results screen states it HONESTLY: which face, how many
    /// voxels its skin was frozen to, the depth used, and whether the face's own
    /// solid was thinner than that depth (froze what exists, no silent over-claim).
    /// Empty when no protection was declared.
    public let appliedFaceProtections: [AppliedFaceProtection]

    /// Handoff 134 — how long the run took, measured WHERE IT RAN (see `RunTiming`).
    /// A remote outcome carries the worker's own created/started/finished record; a
    /// local one carries the app's own start→finish stamp. nil when no truthful
    /// timing is available (a legacy blob, a worker that didn't report one) — the
    /// results screen then shows no duration rather than one derived from `now()`.
    public let timing: RunTiming?

    /// Handoff 2026-07-29-lattice-mode-ui — the lattice the RUN carried (what was
    /// generated), so the results screen names it HONESTLY rather than showing the
    /// project's current (possibly since-edited) settings. nil for a non-lattice run.
    /// Carries the settings echo always, and the worker's generated facts when the
    /// run_info `lattice_export` record was available (remote runs). On-device runs
    /// don't generate lattices, so a local outcome leaves this nil.
    public let latticeReport: LatticeReport?

    /// The BUILD-ORIENTATION RECEIPT this run produced (handoff
    /// 2026-08-01-build-direction-separation) — the raw JSON of the core's ONE
    /// emitter, identical whether the run was on-device (bridge) or on a LAN
    /// worker (build_orientation.json). Decode with `OrientationRanking.decode`.
    ///
    /// A RECOMMENDATION. Every `variants[i].accepted` above is that rung's verdict
    /// for the orientation ACTUALLY USED, and nothing in this string may change it.
    /// nil unless the run armed the ranking.
    public let buildOrientationJSON: Data?

    /// WHICH MACHINE SOLVED THIS RUN (task 2026-08-03-variant-entry-gating-and-
    /// retention, bar AJ5) — the LAN worker's own name as the app selected it
    /// ("Mac mini"), or nil.
    ///
    /// nil is DELIBERATELY AMBIGUOUS-FREE only in combination with
    /// `computedRemotely`: nil + local ⇒ this device; nil + remote ⇒ a worker whose
    /// name was not recorded (a re-attached or legacy run). The app never guesses a
    /// name — the whole point of this field is that "re-run it on a Mac worker" must
    /// not be told to someone who did exactly that.
    public let solvedBy: String?

    /// WHICH LADDER THIS RUN WALKED (task 2026-08-03-growth-ladder).
    ///
    ///   false — REDUCTION: every rung ≤ 1.0 × the part. "Remove as much plastic
    ///           as possible while holding the required margin"; the
    ///           recommendation is the LIGHTEST variant that passes.
    ///   true  — GROWTH: every rung > 1.0 × the part. "Add as little plastic as
    ///           possible to reach the required margin"; the recommendation is the
    ///           SMALLEST ADDITION that passes.
    ///
    /// The two ladders optimize for OPPOSITE things and their variant tables look
    /// alike, so the results screen must NAME the mode. It comes from the core's
    /// own flag rather than being inferred from a fraction, so a run can never be
    /// presented as the mode it was not. Default false keeps every existing
    /// caller, and every persisted pre-growth outcome, reading as reduction — which
    /// is what they are.
    public let growthLadder: Bool
    public let reportJSON: Data?   // Flexible (PR #362) H56e: redesign to strengthen (overnight plan 2026-10-25) — the worker's report.json, for the blocks the app reads by key (strengthen, bodies); nil on device

    public init(variants: [OptimizeVariant], stoppedOnMargin: Bool,
                cancelled: Bool, acceptedCount: Int, voxelVolumeMM3: Double = 0,
                gridNx: Int = 0, gridNy: Int = 0, gridNz: Int = 0,
                gridOrigin: SIMD3<Double> = .zero, spacing: Double = 0,
                computedRemotely: Bool = false,
                appliedClearances: [AppliedClearance] = [],
                appliedFaceProtections: [AppliedFaceProtection] = [],
                timing: RunTiming? = nil,
                latticeReport: LatticeReport? = nil,
                buildOrientationJSON: Data? = nil,
                solvedBy: String? = nil,
                growthLadder: Bool = false, reportJSON: Data? = nil) {   // Flexible (PR #362) H56e: redesign to strengthen (overnight plan 2026-10-25)
        self.variants = variants
        self.stoppedOnMargin = stoppedOnMargin
        self.cancelled = cancelled
        self.acceptedCount = acceptedCount
        self.voxelVolumeMM3 = voxelVolumeMM3
        self.gridNx = gridNx
        self.gridNy = gridNy
        self.gridNz = gridNz
        self.gridOrigin = gridOrigin
        self.spacing = spacing
        self.computedRemotely = computedRemotely
        self.appliedClearances = appliedClearances
        self.appliedFaceProtections = appliedFaceProtections
        self.timing = timing
        self.latticeReport = latticeReport
        self.buildOrientationJSON = buildOrientationJSON
        self.solvedBy = solvedBy
        self.growthLadder = growthLadder
        self.reportJSON = reportJSON   // Flexible (PR #362) H56e: redesign to strengthen (overnight plan 2026-10-25)
    }

    /// A copy carrying `solvedBy` — how the run flow stamps the machine it
    /// DISPATCHED to onto an outcome the bridge/worker built without one (neither
    /// knows where it ran). Never overwrites a name already present.
    public func withSolvedBy(_ name: String?) -> OptimizeOutcome {
        OptimizeOutcome(variants: variants, stoppedOnMargin: stoppedOnMargin,
                        cancelled: cancelled, acceptedCount: acceptedCount,
                        voxelVolumeMM3: voxelVolumeMM3,
                        gridNx: gridNx, gridNy: gridNy, gridNz: gridNz,
                        gridOrigin: gridOrigin, spacing: spacing,
                        computedRemotely: computedRemotely,
                        appliedClearances: appliedClearances,
                        appliedFaceProtections: appliedFaceProtections,
                        timing: timing, latticeReport: latticeReport,
                        buildOrientationJSON: buildOrientationJSON,
                        solvedBy: solvedBy ?? name,
                        growthLadder: growthLadder, reportJSON: reportJSON)   // Flexible (PR #362) H56e: redesign to strengthen (overnight plan 2026-10-25) — withSolvedBy keeps it
    }

    /// A copy carrying `timing` — how the run flow stamps a LOCAL run's measured
    /// duration onto an outcome the solver built without one. Never used to overwrite
    /// a timing the outcome already carries (a remote outcome's worker record wins;
    /// see `RunTiming`).
    public func withTiming(_ timing: RunTiming?) -> OptimizeOutcome {
        OptimizeOutcome(variants: variants, stoppedOnMargin: stoppedOnMargin,
                        cancelled: cancelled, acceptedCount: acceptedCount,
                        voxelVolumeMM3: voxelVolumeMM3,
                        gridNx: gridNx, gridNy: gridNy, gridNz: gridNz,
                        gridOrigin: gridOrigin, spacing: spacing,
                        computedRemotely: computedRemotely,
                        appliedClearances: appliedClearances,
                        appliedFaceProtections: appliedFaceProtections,
                        timing: timing ?? self.timing,
                        latticeReport: latticeReport,
                        buildOrientationJSON: buildOrientationJSON,
                        solvedBy: solvedBy,
                        growthLadder: growthLadder, reportJSON: reportJSON)   // Flexible (PR #362) H56e: redesign to strengthen (overnight plan 2026-10-25) — withTiming keeps it
    }

    /// A copy carrying `latticeReport` — how the run flow stamps the run's lattice onto
    /// an outcome the solver/assembler built without one (the request is known at the
    /// run flow, not inside the bridge). Never overwrites a report already present.
    public func withLatticeReport(_ report: LatticeReport?) -> OptimizeOutcome {
        OptimizeOutcome(variants: variants, stoppedOnMargin: stoppedOnMargin,
                        cancelled: cancelled, acceptedCount: acceptedCount,
                        voxelVolumeMM3: voxelVolumeMM3,
                        gridNx: gridNx, gridNy: gridNy, gridNz: gridNz,
                        gridOrigin: gridOrigin, spacing: spacing,
                        computedRemotely: computedRemotely,
                        appliedClearances: appliedClearances,
                        appliedFaceProtections: appliedFaceProtections,
                        timing: timing,
                        latticeReport: self.latticeReport ?? report,
                        buildOrientationJSON: buildOrientationJSON,
                        solvedBy: solvedBy,
                        growthLadder: growthLadder, reportJSON: reportJSON)   // Flexible (PR #362) H56e: redesign to strengthen (overnight plan 2026-10-25) — withLatticeReport keeps it
    }

    /// ★ #362 (12-11): a copy whose lattice report is marked as the Lattice stage's run on a sent shape
    /// (`LatticeReport.onSentShape`). `withLatticeReport` never overwrites a report already present, so the mark is set
    /// here. Unchanged when the outcome carries no lattice report.
    public func latticeReportMarkedOnSentShape() -> OptimizeOutcome {
        guard let r = latticeReport else { return self }
        return OptimizeOutcome(variants: variants, stoppedOnMargin: stoppedOnMargin,
                               cancelled: cancelled, acceptedCount: acceptedCount,
                               voxelVolumeMM3: voxelVolumeMM3,
                               gridNx: gridNx, gridNy: gridNy, gridNz: gridNz,
                               gridOrigin: gridOrigin, spacing: spacing,
                               computedRemotely: computedRemotely,
                               appliedClearances: appliedClearances,
                               appliedFaceProtections: appliedFaceProtections,
                               timing: timing,
                               latticeReport: r.markedOnSentShape(),
                               buildOrientationJSON: buildOrientationJSON,
                               solvedBy: solvedBy,
                               growthLadder: growthLadder, reportJSON: reportJSON)
    }
}

/// The lattice a RUN carried (handoff 2026-07-29-lattice-mode-ui): the settings echo
/// the app sent, plus the facts the worker's run_info `lattice_export` reported when a
/// lattice was actually generated. A plain data record for the results screen — no
/// core dependency, populated by the run flow from the request + run_info.
public struct LatticeReport: Equatable, Sendable {
    public let topologyID: String
    public let cellMM: Double
    /// The single density the uniform build filled at (the range's dense end).
    public let generateRelativeDensity: Double
    public let minRelativeDensity: Double
    public let maxRelativeDensity: Double
    /// True iff a sub-region primitive scoped the preview (vs the whole part).
    public let regionScoped: Bool
    /// How many include/exclude regions the JOB actually carried
    /// (`lattice.regions`). Distinct from `regionScoped`, which is also true for a
    /// legacy PREVIEW-only include primitive that never reaches the job — the two
    /// being conflated is what made the results screen say the build ignored the
    /// user's regions even when it had honoured them (task
    /// 2026-08-04-variant-volume-fraction-mismatch, bar B6).
    public let emittedRegions: Int
    /// Worker-generated facts from run_info `lattice_export`; nil when unavailable
    /// (a local run, or the run_info couldn't be read) — then only the settings echo
    /// shows, honestly labelled "requested".
    public let generated: Generated?
    /// Strut-strength REPORT (task 2026-07-31-lattice-strut-strength-report),
    /// parsed from run_info's certification `lattice` object when the worker
    /// evaluated PR 259's measured de-homogenization law. REPORT ONLY — these
    /// numbers never fed the accept verdict. In-plane and interlayer are kept
    /// SEPARATE deliberately (which one binds is the point, exactly like a solid
    /// part's margin.in_plane / margin.interlayer); the interlayer margin divides
    /// by the UNSOURCED z_knockdown echoed here. nil when the worker reported no
    /// strut numbers (older worker, non-octet lattice, or run_info unreadable).
    public let strut: StrutStrength?

    /// THE PER-REGION RECEIPT, RAW (task 2026-08-05-lattice-retention-app-control).
    /// The graded lattice receipt (`variant_XXX_lattice.report.json`) core wrote for
    /// the run's last accepted variant, kept as bytes because the reader —
    /// `LatticeRegionCellReceipt` — lives above this module. Present only when the
    /// job asked for it (`grading.report_region_cells`), so a run that did not ask
    /// carries nothing and costs no extra fetch.
    ///
    /// This is the file that answers "which of my seven regions got what", which no
    /// artifact could answer after the maintainer's overnight run.
    public let regionCellsJSON: Data?
    /// ★ ruling V1 (2026-09-29; the face-prism route, same day): how many marked faces a
    /// VARIANT's re-lattice job left out because they have no shape to lattice — the ones the
    /// stage's job leaves out too — so the result says so; 0 everywhere else. (A new key: the
    /// count V1 stored meant "every face wall", which the job now carries.)
    public let variantFacesWithoutShape: Int
    /// ★ ruling (g) (2026-09-30): face regions (by name) a variant's re-lattice left out — a
    /// region the run cannot consume, a cut sector; [] everywhere else.
    public let variantRegionsWithoutShape: [String]
    /// A result made by the V1 build (2026-09-29, placed shapes only): how many face walls ITS
    /// job left out. Read from V1's stored key only; never written by a new run.
    public let variantLegacyFaceWallsLeftOut: Int

    /// ★★ THE PLAN AS LAID (K4, #358 39db7c33; the reviewer's ruling, 2026-10-11 03:28, item 3) — present exactly
    /// when the JOB carried a plan (`lattice.stepped_cells`). On such a run the request's `cellMM`, the export's
    /// strut radii and the per-region receipt's cell figures describe core's grading LAW, not the plan the file was
    /// built from (K4: "on a plan run the law's fields describe the law and not the file"), so the results read
    /// these instead. `regions` is empty when the run_info carried no `grading.stepped.plan_by_region` — a core
    /// before K4, or (measured 2026-10-11, core 8bed216c) a Default Grade plan run, whose run_info has no
    /// `grading.stepped` block at all although core laid the plan.
    public let planLaid: PlanLaid?

    public struct PlanLaid: Equatable, Sendable {
        public struct Region: Equatable, Sendable {
            public let region: Int
            public let baseCellMM: Double
            public let cells: Int
            /// Core's own histogram string, e.g. "6.000=32".
            public let sizes: String
            public let strutsLaid: Int
            public let nodesLaid: Int
            public let cellsWithNoStrut: Int
        }
        public let regions: [Region]
        /// `grading.plan_by_region` verbatim ("[]" when absent), so a stored outcome restores the same figures.
        public let rawJSON: Data
        public var cells: Int { regions.reduce(0) { $0 + $1.cells } }
        public var strutsLaid: Int { regions.reduce(0) { $0 + $1.strutsLaid } }
        public var nodesLaid: Int { regions.reduce(0) { $0 + $1.nodesLaid } }
        public var cellsWithNoStrut: Int { regions.reduce(0) { $0 + $1.cellsWithNoStrut } }

        public init(planByRegionJSON raw: Data) {
            rawJSON = raw
            let arr = ((try? JSONSerialization.jsonObject(with: raw)) as? [[String: Any]]) ?? []
            func i(_ o: [String: Any], _ k: String) -> Int { (o[k] as? Int) ?? Int((o[k] as? Double) ?? 0) }
            regions = arr.map { o in
                let groups = (o["groups"] as? [[String: Any]]) ?? []
                return Region(region: i(o, "region"), baseCellMM: (o["base_cell_mm"] as? Double) ?? 0,
                              cells: i(o, "cells"), sizes: (o["sizes"] as? String) ?? "",
                              strutsLaid: groups.reduce(0) { $0 + i($1, "struts_laid") },
                              nodesLaid: groups.reduce(0) { $0 + i($1, "nodes_laid") },
                              cellsWithNoStrut: groups.reduce(0) { $0 + i($1, "cells_with_no_strut") })
            }
        }
        /// From a run_info document: its `grading.stepped.plan_by_region` (observability.cpp writes it inside the
        /// `stepped` object), an empty plan when it has none.
        public init(runInfo: [String: Any]?) {
            let stepped = (runInfo?["grading"] as? [String: Any])?["stepped"] as? [String: Any]
            let arr = stepped?["plan_by_region"] as? [Any] ?? []
            self.init(planByRegionJSON: (try? JSONSerialization.data(withJSONObject: arr, options: [.sortedKeys]))
                      ?? Data("[]".utf8))
        }
        /// Did this job document carry a plan — a non-empty `lattice.stepped_cells`?
        public static func jobCarriesPlan(_ jobJSON: Data) -> Bool {
            guard let o = (try? JSONSerialization.jsonObject(with: jobJSON)) as? [String: Any],
                  let lat = o["lattice"] as? [String: Any], let cells = lat["stepped_cells"] as? [Any] else { return false }
            return !cells.isEmpty
        }
    }

    public struct StrutStrength: Equatable, Sendable {
        public let marginInPlane: Double
        public let marginInterlayer: Double
        /// The interlayer divisor, echoed because its provenance is UNSOURCED —
        /// the bound survives re-sourcing, this margin does not.
        public let zKnockdown: Double
        /// Thinnest latticed member's span in cells vs the homogenization floor;
        /// below the floor the numbers are indicative, not certified.
        public let minCellsPerMember: Double
        public let outOfRegime: Bool
        /// SUB-FLOOR RETENTION (handoff 2026-08-04-subfloor-lattice-unloaded-regions).
        /// How many voxels were DELIBERATELY kept as lattice below the floor because
        /// the region measured as carrying almost no load, and what that region's peak
        /// stress measured as a fraction of the part's peak. 0 / 0 means the run did
        /// not opt in — and then an `outOfRegime` flag means something else entirely
        /// (a member that came out thinner than the cell could hold), which is why the
        /// two are reported apart rather than collapsed into one reason.
        public let subfloorRetainedVoxels: Int
        public let subfloorRegionStressFraction: Double
        public init(marginInPlane: Double, marginInterlayer: Double,
                    zKnockdown: Double, minCellsPerMember: Double,
                    outOfRegime: Bool,
                    subfloorRetainedVoxels: Int = 0,
                    subfloorRegionStressFraction: Double = 0) {
            self.marginInPlane = marginInPlane
            self.marginInterlayer = marginInterlayer
            self.zKnockdown = zKnockdown
            self.minCellsPerMember = minCellsPerMember
            self.outOfRegime = outOfRegime
            self.subfloorRetainedVoxels = subfloorRetainedVoxels
            self.subfloorRegionStressFraction = subfloorRegionStressFraction
        }
    }

    public struct Generated: Equatable, Sendable {
        public let emitSTL: Bool
        public let emit3MF: Bool
        public let latticedCells: Int
        public let regionVoxels: Int
        public let triangles: Int
        public let strutRadiusMinMM: Double
        public let strutRadiusMaxMM: Double
        public init(emitSTL: Bool, emit3MF: Bool, latticedCells: Int, regionVoxels: Int,
                    triangles: Int, strutRadiusMinMM: Double, strutRadiusMaxMM: Double) {
            self.emitSTL = emitSTL
            self.emit3MF = emit3MF
            self.latticedCells = latticedCells
            self.regionVoxels = regionVoxels
            self.triangles = triangles
            self.strutRadiusMinMM = strutRadiusMinMM
            self.strutRadiusMaxMM = strutRadiusMaxMM
        }
    }

    public init(topologyID: String, cellMM: Double, generateRelativeDensity: Double,
                minRelativeDensity: Double, maxRelativeDensity: Double,
                regionScoped: Bool, emittedRegions: Int = 0,
                generated: Generated? = nil,
                strut: StrutStrength? = nil,
                regionCellsJSON: Data? = nil,
                variantFacesWithoutShape: Int = 0,
                variantRegionsWithoutShape: [String] = [],
                variantLegacyFaceWallsLeftOut: Int = 0,
                planLaid: PlanLaid? = nil,
                finishLines: [String] = [],
                onSentShape: Bool = false) {
        self.onSentShape = onSentShape
        self.planLaid = planLaid
        self.finishLines = finishLines
        self.regionCellsJSON = regionCellsJSON
        self.variantFacesWithoutShape = variantFacesWithoutShape
        self.variantRegionsWithoutShape = variantRegionsWithoutShape
        self.variantLegacyFaceWallsLeftOut = variantLegacyFaceWallsLeftOut
        self.topologyID = topologyID
        self.cellMM = cellMM
        self.generateRelativeDensity = generateRelativeDensity
        self.minRelativeDensity = minRelativeDensity
        self.maxRelativeDensity = maxRelativeDensity
        self.regionScoped = regionScoped
        self.emittedRegions = emittedRegions
        self.generated = generated
        self.strut = strut
    }

    /// ★ B7 slice 2 (the reviewer 11-08 21:32Z, ruling 3 (a)): the lattice receipt's FINISH facts, in plain words, for
    /// Results — until slice 3 draws them in 3D. Empty when the receipt says none of them.
    public let finishLines: [String]
    /// ★ his 12-11: the same report, marked as the Lattice stage's run on a sent shape.
    public func markedOnSentShape() -> LatticeReport {
        LatticeReport(topologyID: topologyID, cellMM: cellMM, generateRelativeDensity: generateRelativeDensity,
                      minRelativeDensity: minRelativeDensity, maxRelativeDensity: maxRelativeDensity, regionScoped: regionScoped,
                      emittedRegions: emittedRegions, generated: generated, strut: strut, regionCellsJSON: regionCellsJSON,
                      variantFacesWithoutShape: variantFacesWithoutShape, variantRegionsWithoutShape: variantRegionsWithoutShape,
                      variantLegacyFaceWallsLeftOut: variantLegacyFaceWallsLeftOut, planLaid: planLaid, finishLines: finishLines,
                      onSentShape: true)
    }
    /// ★ #362 (12-11): the Lattice stage's run on a shape sent from Topology's Results (Send to Lattice): its result belongs
    /// to the Lattice stage (`LatticeSavedResult.opensInLattice`). false on every other lattice result.
    public let onSentShape: Bool

    /// Read them out of a lattice receipt (`variant_XXX_lattice.report.json`):
    /// - `grading.shape_band.solid_where_unprintable` + `solid_box_mm` [min x, y, z, max x, y, z] (ruling 2);
    /// - `open_finish` (E2.4): each open zone beside the covered part with the wall that closes it (`regions`,
    ///   `wall_mm`), or, for a whole part open, its uncredited surface cells;
    /// - `finish_certified: false` (Skin's "skin", no shell): why the lattice isn't accepted.
    public static func finishLines(receipt: Data?) -> [String] {
        guard let receipt, let obj = (try? JSONSerialization.jsonObject(with: receipt)) as? [String: Any] else { return [] }
        func mm(_ x: Double) -> String { String(format: "%g", (x * 10).rounded() / 10) }
        var out: [String] = []
        if let band = (obj["grading"] as? [String: Any])?["shape_band"] as? [String: Any],
           let n = band["solid_where_unprintable"] as? Int, n > 0 {
            var line = "Solid where no cell prints: \(n) voxel\(n == 1 ? "" : "s")"
            if let b = band["solid_box_mm"] as? [Double], b.count == 6 {
                line += ", between x \(mm(b[0]))–\(mm(b[3])), y \(mm(b[1]))–\(mm(b[4])), z \(mm(b[2]))–\(mm(b[5])) mm"
            }
            out.append(line + ".")
        }
        if let open = obj["open_finish"] as? [String: Any] {
            let wall = open["wall_mm"] as? Double ?? 0
            let zones = open["regions"] as? [String] ?? []
            // core words each: "<zone> open: a wall closes it from the covered part" (run_job.cpp, E2.4 per region)
            for note in zones {
                let walled = wall > 0 ? note.replacingOccurrences(of: "a wall", with: "a \(mm(wall)) mm wall") : note
                out.append(walled.replacingOccurrences(of: " open: ", with: " is open: ") + ".")
            }
            if zones.isEmpty, let cut = open["cut_cell_voxels"] as? Int, cut > 0 {
                out.append("Open finish: \(cut) voxels of cells at the surface get no strength credit (the safe floor).")
            }
        }
        if obj["finish_certified"] as? Bool == false {
            out.append("Skin: with no solid shell the engine doesn't certify this lattice yet, so it isn't accepted.")
        }
        return out
    }
}

/// One clearance region's outcome (handoff 100): the face it came from, its kind,
/// how many voxels it forbade, and whether it reached the solved grid.
public struct AppliedClearance: Equatable, Sendable {
    public let faceID: Int
    public let kind: TopOptKit.ClearanceKind
    public let voxelsFrozen: Int
    public let inGrid: Bool
    /// ★ E4 (j): the cut piece's region when the Keep clear was on a piece (`faceID` is then -1); -1 otherwise.
    public let regionID: Int
    public init(faceID: Int, kind: TopOptKit.ClearanceKind, voxelsFrozen: Int, inGrid: Bool, regionID: Int = -1) {
        self.faceID = faceID
        self.kind = kind
        self.voxelsFrozen = voxelsFrozen
        self.inGrid = inGrid
        self.regionID = regionID
    }
}

/// One Face protection's outcome (handoff 124): the face whose skin was preserved,
/// how many part voxels were frozen FrozenSolid behind it, the depth (in voxels)
/// used, and whether the face's own solid was thinner than that depth (so it froze
/// what exists — the honest edge, no silent over-claim).
public struct AppliedFaceProtection: Equatable, Sendable {
    public let faceID: Int
    public let voxelsFrozen: Int
    public let depthVoxels: Int
    public let thinnerThanDepth: Bool
    public init(faceID: Int, voxelsFrozen: Int, depthVoxels: Int, thinnerThanDepth: Bool) {
        self.faceID = faceID
        self.voxelsFrozen = voxelsFrozen
        self.depthVoxels = depthVoxels
        self.thinnerThanDepth = thinnerThanDepth
    }
}

/// The M7.1 bridge smoke summary: material count + imported-mesh triangle count.
public struct SmokeResult {
    public let materialCount: Int
    public let triangleCount: Int
    public let watertight: Bool
}

/// Boxes the Swift progress closure so it can be reached from the C
/// `@convention(c)` trampoline via an opaque context pointer.
private final class ProgressBox {
    /// Returns `true` to keep running, `false` to request cancellation.
    let callback: (_ rung: Int, _ rungCount: Int, _ iteration: Int) -> Bool
    let cancelFlag: UnsafeMutablePointer<Bool>
    init(_ cb: @escaping (Int, Int, Int) -> Bool,
         _ cancelFlag: UnsafeMutablePointer<Bool>) {
        self.callback = cb
        self.cancelFlag = cancelFlag
    }
}

/// Boxes the Swift per-variant closure so the C `@convention(c)` variant
/// trampoline can reach it via an opaque context pointer (progressive results).
private final class VariantBox {
    /// Receives a one-variant partial outcome (the variant + the run's grid metadata).
    let callback: (OptimizeOutcome) -> Void
    init(_ cb: @escaping (OptimizeOutcome) -> Void) { self.callback = cb }
}

/// The TopOptKit API. Static functions form the M7.1 bridge surface: load
/// materials, import STEP/STL, voxelize, tag faces, run minimize_plastic (with
/// M7.0a progress + cancellation), and export.
public enum TopOptKit {

    /// The core library version (topopt::version()); a trivial liveness check.
    public static var coreVersion: String { String(topoptbridge.core_version()) }

    /// ★★ CORE'S REASON FOR THE LAST REFUSAL ON THIS THREAD (maintainer, 2026-10-03: "no
    /// core exception ever crosses the bridge"). Every bridge function runs through one
    /// guard: a core exception becomes that function's invalid result and its reason is
    /// kept here until the next bridge call on the thread returns normally. Read it right
    /// after a call whose result says it could not answer. nil = the last call answered.
    public static var lastCoreRefusal: String? {
        let s = String(topoptbridge.bridge_last_refusal())
        return s.isEmpty ? nil : s
    }

    /// The guard's own test hook (BridgeGuardTests): 0 answers, 1 throws a
    /// std::exception, 2 throws something that is not one.
    public static func bridgeGuardSelfTest(_ kind: Int) -> String {
        String(topoptbridge.bridge_guard_self_test(Int32(kind)))
    }

    /// ★ notes30 (his crash 11-26 12:50): the lines the bridge has written to the log this process — the counting sink the
    /// tests read. A lookup's refusal writes none; a press's refusal writes each different one once.
    public static var bridgeLogLineCount: Int { Int(topoptbridge.bridge_log_line_count()) }

    /// RED CONTROL (tests, notes30): every refusal written to the log, as before notes30.
    public static func setControlLogEveryRefusal(_ on: Bool) { topoptbridge.bridge_set_control_log_every_refusal(on) }

    /// ★ stage 3, release 27 (tests only): how many displayed meshes came from the function, the print file's surface.
    public static var displayFromFunctionCount: Int { Int(topoptbridge.bridge_display_from_function_count()) }

    /// RED CONTROL (tests, release 27): the display keeps the voxel surface, as before release 27.
    public static func setControlDisplayVoxelSurface(_ on: Bool) { topoptbridge.bridge_set_control_display_voxel_surface(on) }

    /// ★ Calm surface, release 27 (tests only): the calm weight and bump size (mm) the last on-device optimize handed
    /// core's options, on either path.
    public static var lastPlsmCalm: (weight: Double, lengthMM: Double) {
        (topoptbridge.bridge_last_plsm_calm_weight(), topoptbridge.bridge_last_plsm_calm_length_mm())
    }

    /// ★ TEST SEAM (maintainer, 2026-10-03: "the stale-type path never asks core for
    /// numbers it can't have"). Every per-type wrapper reports (function, topology) here
    /// first. nil in production; a test installs a recorder to prove a path asks core
    /// nothing for a given type.
    nonisolated(unsafe) public static var perTypeCallRecorder: ((String, String) -> Void)?
    static func notePerTypeCall(_ function: String, _ topology: String) {
        perTypeCallRecorder?(function, topology)
    }

    /// ★ STATE THE LINKED CORE'S IDENTITY TO CORE (#358, 349053df + 23e6154e). The on-device
    /// lattice run calls core's `lattice_variant_job` IN-PROCESS, and core stamps every receipt's
    /// `fingerprint` / `build_time` from what was stated here — "unknown" when nothing was. Core
    /// takes it ONCE: the same identity again is a no-op, a different one throws (two binaries'
    /// identities in one process). Call through `CoreBuildIdentity` (TopOptFlows), which holds
    /// the generated fingerprint and states it before the first bridge run.
    public static func stateCoreBuildIdentity(fingerprint: String, buildTime: String) throws {
        var err = topoptbridge.BridgeError()
        topoptbridge.state_core_build_identity(std.string(fingerprint), std.string(buildTime), &err)
        try throwIfFailed(err)
    }

    /// The identity core holds now — `("unknown", "")` until one is stated.
    public static var coreBuildIdentity: (fingerprint: String, buildTime: String) {
        let v = Array(topoptbridge.core_build_identity()).map { String($0) }
        return (v.first ?? "", v.count > 1 ? v[1] : "")
    }

    /// ★ CORE'S READINESS FOR A LATTICE TYPE (#358 `lattice_type_readiness`; brief item a).
    /// The cases mirror core's enum in its declared order; `LatticeTypeReadinessFromCoreTests`
    /// pins the mapping with core's own answers, so a reordering in core goes red.
    public enum LatticeTypeReadiness: Int, Sendable, CaseIterable {
        case live = 0, notGeneratable, notCertifiable, notEither, unknownId
    }

    /// Core's verdict for `id` against the two sets given (the app's pure form hands its own).
    public static func latticeTypeReadiness(_ id: String, generatable: [String],
                                            certifiable: [String]) -> LatticeTypeReadiness {
        let r = topoptbridge.lattice_type_readiness(std.string(id),
                                                    std.string(generatable.joined(separator: "\n")),
                                                    std.string(certifiable.joined(separator: "\n")))
        return LatticeTypeReadiness(rawValue: Int(r)) ?? .unknownId
    }

    /// Core's PLAIN line for a readiness (`lattice_type_readiness_plain`) — the picker's words.
    public static func latticeTypeReadinessPlain(_ r: LatticeTypeReadiness) -> String {
        String(topoptbridge.lattice_type_readiness_plain(Int32(r.rawValue)))
    }

    // MARK: lattice certification limits (handoff 2026-07-29-lattice-mode-ui)

    /// The certifiable bounds the lattice-mode controls clamp to, READ FROM CORE at
    /// runtime (topopt::lattice_rho_min/max via the bridge) — the app hardcodes none
    /// of these numbers, so the controls widen automatically the moment core's
    /// measurement widens. `certifiable == false` means the core does not carry a
    /// homogenized tensor for the topology (preview-only); `minCellsPerMember == 0`
    /// means core does not yet certify a cells-per-member ceiling, so the UI shows
    /// that readout as advisory rather than a hard clamp.
    public struct LatticeLimits: Equatable, Sendable {
        public let rhoMin: Double
        public let rhoMax: Double
        public let certifiable: Bool
        public let minCellsPerMember: Double
        /// ★ Core's reason when it gives no numbers (maintainer, 2026-10-03); nil when it
        /// does. `certifiable` is true only for a type core calls LIVE: a type whose tensor
        /// core holds but cannot build yet is refused with core's readiness words.
        public let reason: String?
        public init(rhoMin: Double, rhoMax: Double, certifiable: Bool, minCellsPerMember: Double,
                    reason: String? = nil) {
            self.rhoMin = rhoMin
            self.rhoMax = rhoMax
            self.certifiable = certifiable
            self.minCellsPerMember = minCellsPerMember
            self.reason = reason
        }
    }

    /// The core's certifiable limits for a lattice topology named as the job schema
    /// names it (`"octet"`). Forwards `topoptbridge::lattice_limits`; never throws.
    /// ★★ CORE'S MEASURED STRUT DIAMETER (mm) at a relative density and cell size.
    /// 0 when core carries no law for the topology (only octet today), the cell is
    /// non-positive, or rho is not finite and >= 0 — the caller then says it has no
    /// core number rather than substituting its own.
    ///
    /// ★ WHY THIS EXISTS. The app carried `r = cell * sqrt(rho / K)`, K = 48. Core
    /// interpolates a table measured at vpc48. They disagree by 1.4-1.7x, widening
    /// with density, so the preview drew every strut far thinner than the run builds
    /// and printed those numbers in millimetres beside it.
    public static func latticeStrutDiameterMM(topology: String, relativeDensity rho: Double,
                                              cellMM: Double) -> Double {
        notePerTypeCall(#function, topology)
        return topoptbridge.lattice_strut_diameter_mm(std.string(topology), rho, cellMM)
    }

    /// ★★ CORE'S PRINTABLE FLOOR AT THE JOB'S CAP (reviewer, 2026-10-05, Q3(i): "use core's
    /// floor. With Allow quilt on, that's 1.173 mm at a 0.45 bead … Read it from core; don't copy
    /// the number."). The smallest cell whose strut prints one bead at the densest density the
    /// job allows: `maxRelativeDensity` is the cap the job writes (`grading.max_relative_density`;
    /// 0 when it writes none). Composed in the bridge from core's own band top and diameter law,
    /// as grade_lattice does — core has no public function that takes the cap (#358 D1).
    /// nil for a type core does not call live (`lastCoreRefusal` says why) or a bead of 0.
    public static func latticeMinPrintableCellMM(topology: String, minExtrudableWidthMM w: Double,
                                                 maxRelativeDensity cap: Double) -> Double? {
        notePerTypeCall(#function, topology)
        let v = topoptbridge.lattice_min_printable_cell_mm(std.string(topology), w, cap)
        return v > 0 && v.isFinite ? v : nil
    }

    /// ★★ CORE'S LIGHTEST PRINTABLE DENSITY AT `cellMM`, UNDER THE JOB'S CAP (the reviewer,
    /// 2026-10-09 20:51: the ceiling from core, and "a sent rho never exceeds the cap the job
    /// carries"). Core bisects its diameter table against min(rho_max, cap), so the answer never
    /// exceeds the cap; `maxRelativeDensity` is the cap the job writes (0 = none).
    /// `.prints(rho)`; `.noneUnderTheCap` when no density the job allows prints a bead at this cell;
    /// nil when core refuses (`lastCoreRefusal` says why).
    public enum MinDensityForStrut: Equatable, Sendable { case prints(Double), noneUnderTheCap }
    public static func latticeMinDensityForStrut(topology: String, cellMM: Double, minExtrudableWidthMM w: Double,
                                                 maxRelativeDensity cap: Double) -> MinDensityForStrut? {
        notePerTypeCall(#function, topology)
        let v = topoptbridge.lattice_min_density_for_strut(std.string(topology), cellMM, w, cap)
        guard v.isFinite, v != 0 else { return nil }
        return v > 0 ? .prints(v) : .noneUnderTheCap
    }

    /// ★★ CORE'S ONE PRINTS-OPEN RULE (#358 588672f5, `lattice_prints_open`): a bead-wide strut leaves a
    /// cell this size at or under 0.20 relative density. The rule core's halving ladder and any-step
    /// menu ask; the app's ladder, Stepped's menu and the quilt step ask it here. nil ⇒ core refused
    /// (a type it does not call live) — `lastCoreRefusal` keeps its words.
    ///
    /// ★ ASKED ONCE PER BEAD. Core's forward law voxelises a unit cell at 48³ on every call — 7 ms an ask,
    /// against microseconds for the Swift law this replaces, and a bake asks hundreds of times. The law
    /// reads radius/cell only and is monotone in it, so for one (topology, bead) core's answer is a
    /// THRESHOLD in the cell: the first ask bisects core's own predicate down to two adjacent doubles,
    /// and every ask after is that comparison — core's answer for every double (pinned against direct
    /// asks in `LatticeDefaultGradeBaseRuleTests`).
    public static func latticePrintsOpen(topology: String, cellMM: Double, beadMM: Double) -> Bool? {
        notePerTypeCall(#function, topology)
        guard cellMM.isFinite, cellMM > 0, beadMM.isFinite, beadMM > 0,
              let crossing = printsOpenCrossingMM(topology: topology, beadMM: beadMM)
        else { return askCorePrintsOpen(topology: topology, cellMM: cellMM, beadMM: beadMM) }   // core's own words
        return cellMM >= crossing
    }

    /// One direct ask of core's `lattice_prints_open` (no cache) — the reference the threshold is pinned to.
    public static func askCorePrintsOpen(topology: String, cellMM: Double, beadMM: Double) -> Bool? {
        let v = topoptbridge.lattice_prints_open(std.string(topology), cellMM, beadMM)
        guard v.isFinite, v != 0 else { return nil }
        return v > 0
    }

    private static let printsOpenLock = NSLock()
    nonisolated(unsafe) private static var printsOpenCrossings: [String: Double?] = [:]

    /// The smallest cell core's predicate calls open at this bead (nil: core refuses the type, or calls
    /// nothing open even at 1000 beads — then every ask goes to core directly).
    public static func printsOpenCrossingMM(topology: String, beadMM: Double) -> Double? {
        let key = "\(topology)|\(beadMM.bitPattern)"
        printsOpenLock.lock()
        if let hit = printsOpenCrossings[key] { printsOpenLock.unlock(); return hit }
        printsOpenLock.unlock()
        var found: Double?
        if askCorePrintsOpen(topology: topology, cellMM: 1000 * beadMM, beadMM: beadMM) == true {
            var lo = beadMM, hi = 1000 * beadMM   // core: a cell no wider than the bead never prints open
            for _ in 0..<200 {
                let m = 0.5 * (lo + hi)
                guard m > lo, m < hi else { break }   // adjacent doubles
                if askCorePrintsOpen(topology: topology, cellMM: m, beadMM: beadMM) == true { hi = m } else { lo = m }
            }
            found = hi
        }
        printsOpenLock.lock(); printsOpenCrossings[key] = found; printsOpenLock.unlock()
        return found
    }

    /// ★★ CORE'S AESTHETIC DENSITY CEILING (maintainer, 2026-10-02, ruling 5: R12, one
    /// definition) — octet's 0.218871… on the linked core; nil where core has none for the type.
    /// Since the #358 sync the bridge asks core's per-type `lattice_aesthetic_density_ceiling`
    /// (octet's is the same double, so no byte moved); an unmeasured type is nil, never octet's.
    /// Cell-independent: core's diameter table is linear in the cell. The app's own 24-step
    /// bisection of that table is kept only as a test oracle (`aestheticDensityCeilingOracle`).
    public static func latticeAestheticDensityCeiling(topology: String) -> Double? {
        notePerTypeCall(#function, topology)
        let c = topoptbridge.lattice_aesthetic_density_ceiling(std.string(topology))
        return c > 0 ? c : nil
    }

    /// ★ THE FORWARD LAW (core reply 5, 2026-09-20): the relative density a strut
    /// radius produces at a cell, sampled the way core samples it. 0 ⇒ no core law
    /// for this topology; 1 ⇒ the radius fills the cell.
    public static func latticeRelativeDensity(topology: String, strutRadiusMM: Double,
                                              cellMM: Double) -> Double {
        notePerTypeCall(#function, topology)
        return topoptbridge.lattice_relative_density(std.string(topology), strutRadiusMM, cellMM)
    }

    /// ★★ CORE'S LOCAL MEMBER THICKNESS (mm per voxel), for the preview.
    ///
    /// Core leaves a member too thin to hold `minCellsPerMember` cells SOLID rather
    /// than latticing it (grading.hpp bar L4). The preview had no notion of member
    /// width, so it drew lattice on ribs the run leaves solid. This forwards core's
    /// granulometric opening rather than re-implementing it — the app already grew a
    /// second strut law that way once.
    ///
    /// `solid` is one flag per voxel in x-fastest order. `+infinity` means "thicker
    /// than the cap measured" and clears any ceiling. Returns EMPTY when core has no
    /// answer — including when the grid is NOT cubic, which core requires: the caller
    /// must then say so rather than pretend.
    /// ★★★ THE ORGANIC LATTICE'S TRACED CENTRELINES — core's own tracer, for the
    /// preview. See `bridge.cpp` for the flat layout.
    ///
    /// ★ THE TENSOR IS THE GATE. `trace_organic_lattice` needs the full per-voxel
    /// Cauchy stress in core's Voigt order `[xx,yy,zz,xy,yz,zx]`, TRUE shear, MPa —
    /// not the von Mises scalar the preview normally holds. `StressTensorField` already
    /// carries exactly that convention, which is why organic is reachable at all.
    ///
    /// `spacingMM` is the SEPARATION field, and for organic it is the INPUT the whole
    /// method turns on: cell size is derived FROM it, never the other way round.
    /// Returns `nil` when core refused (bad sizes, no candidate, no stated bead).
    /// ★ ONE WALL'S SYNTHETIC-STRESS CONFIG for the preview bridge — the same fields
    /// core's `SyntheticStressRegion` carries (region id 1-based, the B-rep face for
    /// the receipt, 1…5 foci, softening 0 = a quarter of the largest extent).
    public struct OrganicSyntheticRegionSpec: Sendable, Equatable {
        public let regionID: Int
        public let faceID: Int
        public let foci: Int
        public let softMM: Double
        public init(regionID: Int, faceID: Int, foci: Int, softMM: Double = 0) {
            self.regionID = regionID; self.faceID = faceID; self.foci = foci; self.softMM = softMM
        }
    }

    /// ★ CORE'S REPORT of what it synthesised (`SyntheticStressReport`): per region,
    /// the voxels it looked at, how many went fully synthetic (real weight < 0.05)
    /// and how many blended — the run's receipt says the same in the same words.
    public struct OrganicSyntheticReport: Sendable, Equatable {
        public struct Region: Sendable, Equatable {
            public let regionID: Int
            public let faceID: Int
            public let foci: Int
            public let softMM: Double
            public let voxels: Int
            public let fullySynthetic: Int
            public let blended: Int
            /// ★ core's own p99 of the wall's real von Mises and its verdict on it
            /// (`p99 ≤ threshold` ⇒ the whole wall takes the focal field). Only the
            /// report-only call carries them; the trace's rows leave the defaults.
            public var p99VonMises: Double = 0
            public var wholeRegion: Bool = false
            public init(regionID: Int, faceID: Int, foci: Int, softMM: Double,
                        voxels: Int, fullySynthetic: Int, blended: Int,
                        p99VonMises: Double = 0, wholeRegion: Bool = false) {
                self.regionID = regionID; self.faceID = faceID; self.foci = foci; self.softMM = softMM
                self.voxels = voxels; self.fullySynthetic = fullySynthetic; self.blended = blended
                self.p99VonMises = p99VonMises; self.wholeRegion = wholeRegion
            }
        }
        public let regions: [Region]
        public let voxelsInRegions: Int
        public let fullySynthetic: Int
        public let blended: Int
        public let deadThreshold: Double
        public let peakVonMises: Double
        /// true when core's absolute floor, not the fraction of the peak, set the threshold
        public var deadFloorBound: Bool = false
        public init(regions: [Region], voxelsInRegions: Int, fullySynthetic: Int, blended: Int,
                    deadThreshold: Double, peakVonMises: Double, deadFloorBound: Bool = false) {
            self.regions = regions; self.voxelsInRegions = voxelsInRegions
            self.fullySynthetic = fullySynthetic; self.blended = blended
            self.deadThreshold = deadThreshold; self.peakVonMises = peakVonMises
            self.deadFloorBound = deadFloorBound
        }
        /// ★★ THE DEAD WALLS ARE CORE'S (maintainer, 2026-09-29, ruling C): the regions
        /// core gave the focal field (`fully_synthetic > 0`) — the same count the run's
        /// receipt carries per region. The app keeps no rule of its own for this.
        public var deadRegionIDs: Set<Int> {
            Set(regions.filter { $0.fullySynthetic > 0 }.map(\.regionID))
        }
    }

    /// Core's own absolute floor under the dead test (`kOrganicSyntheticDeadFloorMPa`).
    public static var organicSyntheticDeadFloorMPa: Double { topoptbridge.organic_synthetic_dead_floor_mpa() }

    /// ★ CORE'S DEAD-WALL VERDICT WITHOUT A TRACE (ruling C, 2026-09-29) — the run's own
    /// call (`synthesize_focal_stress(…, 0.02, …, kOrganicSyntheticDeadFloorMPa)`) on
    /// the given candidates, per-voxel region ids and tensor. The preview needs it
    /// BEFORE it traces, because a dead wall is graded at the window's middle.
    /// nil when core refused or the inputs do not fit the grid.
    public static func organicSyntheticReport(nx: Int, ny: Int, nz: Int, spacingMM: Double,
                                              origin: SIMD3<Double>,
                                              candidate: [Bool], stressTensor: [Double],
                                              regionIDs: [Int32],
                                              syntheticRegions: [OrganicSyntheticRegionSpec])
        -> OrganicSyntheticReport? {
        let n = nx * ny * nz
        guard n > 0, spacingMM > 0, candidate.count == n, stressTensor.count == 6 * n,
              regionIDs.count == n, !syntheticRegions.isEmpty else { return nil }
        let flags = candidate.map { $0 ? UInt8(1) : UInt8(0) }
        let rows = syntheticRegions.flatMap { [Double($0.regionID), Double($0.faceID), Double($0.foci), $0.softMM] }
        let raw: [Double] = flags.withUnsafeBufferPointer { cb in
            stressTensor.withUnsafeBufferPointer { tb in
                regionIDs.withUnsafeBufferPointer { rb in
                    rows.withUnsafeBufferPointer { yb in
                        topoptbridge.organic_synthetic_report(
                            Int32(nx), Int32(ny), Int32(nz), spacingMM, origin.x, origin.y, origin.z,
                            cb.baseAddress, cb.count, tb.baseAddress, tb.count,
                            rb.baseAddress, rb.count, yb.baseAddress, yb.count).map { Double($0) }
                    }
                }
            }
        }
        guard raw.count >= 9, raw[0] > 0.5 else { return nil }
        let r = Int(raw[8])
        guard raw.count >= 9 + 9 * r else { return nil }
        let regions = (0..<r).map { k -> OrganicSyntheticReport.Region in
            let o = 9 + 9 * k
            return .init(regionID: Int(raw[o]), faceID: Int(raw[o + 1]), foci: Int(raw[o + 2]),
                         softMM: raw[o + 3], voxels: Int(raw[o + 4]),
                         fullySynthetic: Int(raw[o + 5]), blended: Int(raw[o + 6]),
                         p99VonMises: raw[o + 7], wholeRegion: raw[o + 8] > 0.5)
        }
        return OrganicSyntheticReport(regions: regions, voxelsInRegions: Int(raw[2]),
                                      fullySynthetic: Int(raw[3]), blended: Int(raw[4]),
                                      deadThreshold: raw[5], peakVonMises: raw[6],
                                      deadFloorBound: raw[7] > 0.5)
    }

    public struct OrganicTrace: Sendable {
        /// ★ THE TRACED CAPSULES AS A DISTANCE FIELD (mm, negative inside a strut),
        /// on the grid the caller asked for — the REGION's bbox, so its voxel can be a
        /// fraction of the design grid's and a 1-3 mm strut is several voxels across.
        /// Clamped at `bandMM`, which is an UNDER-estimate and therefore safe to sphere
        /// trace against.
        /// ★ The CENTRELINE distance (mm, ≥ 0), clamped at `bandMM` = reach.
        public let field: [Float]
        /// The SURFACE distance per field voxel (min over spans of centreline − radius,
        /// clamped at the band) — what the march reads at the baked thickness; under a
        /// live radius it reads `field` − radius instead.
        public let surfaceField: [Float]
        public let fieldDims: (Int, Int, Int)
        public let fieldOrigin: SIMD3<Float>
        public let fieldSpacingMM: Float
        public let bandMM: Float
        /// EMITTED spans — post node-merge, free-end tie, support prune and stranded
        /// drop. These are what the exported body is built from.
        public let spanCount: Int
        /// What the tracer produced BEFORE those passes. The gap is the trap.
        public let tracedSegmentCount: Int
        public let curveCount: Int
        public let connectorCount: Int
        /// The separation the tracer ACHIEVED — organic's derived "cell size".
        public let spacingUsedMinMM: Double
        public let spacingUsedMaxMM: Double
        /// Where the top two |eigenvalues| were too close to rank the frame. Non-zero
        /// is a real finding about the field, not a failure — core counts it so the
        /// swirl can be named rather than explained away.
        public let degenerateFraction: Double
        /// Grid-indexed measured relative density, clamped into the band when one was
        /// supplied — what the preview grades its colour ramp by.
        public let relativeDensity: [Double]
        /// The EMITTED capsules — a, b (model mm) and radius. Post-clip, the same list
        /// the field was stamped from.
        public let spans: [(a: SIMD3<Double>, b: SIMD3<Double>, r: Double)]
        /// ★ THE GROWER'S OWN COUNTERS (`OrganicGenStats.growth_*`), nil on the traced
        /// path. `blocked` = a step the support rule refused; `joins`/`joinRefusedSpan`
        /// = the join budget's side; `branches`/`branchRefused` the branching.
        public struct GrowthCounters: Sendable, Equatable {
            public let seeds: Int, curves: Int, steps: Int, blocked: Int, clamped: Int
            public let branches: Int, branchRefused: Int, joins: Int, joinRefusedSpan: Int
            public let tipBudgetHit: Bool
            public var summary: String {
                "grown \(curves) curves from \(seeds) seeds in \(steps) steps · blocked by support \(blocked) · "
                + "clamped to the cone \(clamped) · joins \(joins) (refused \(joinRefusedSpan)) · "
                + "branches \(branches) (refused \(branchRefused))\(tipBudgetHit ? " · TIP BUDGET HIT" : "")"
            }
        }
        /// The TRACED report's stop counters (`OrganicReport.stop_*`) — on the grown
        /// path these describe the field pass the grower ran first.
        public struct StopCounters: Sendable, Equatable {
            public let leftRegion: Int, hitDTest: Int, noDirection: Int, stepBudget: Int
            public let turnedTooFar: Int, selfRevisit: Int
            public let seedsOffered: Int, seedsTraced: Int, seedsTooClose: Int
            public let curvesTooShort: Int, stepBudgetHits: Int
            public var summary: String {
                "stops: left region \(leftRegion), d_test \(hitDTest), no direction \(noDirection), "
                + "step budget \(stepBudget), turned \(turnedTooFar), self-revisit \(selfRevisit) · "
                + "seeds \(seedsTraced)/\(seedsOffered) (too close \(seedsTooClose)) · too short \(curvesTooShort)"
            }
        }
        public let growth: GrowthCounters?
        public let stops: StopCounters
        /// ★ THE LENGTH CENSUS of the emission the preview bakes — the same stages the
        /// run's receipt names (`length_census_mm`). A stage at −1 did not run.
        public struct LengthCensus: Sendable, Equatable {
            public static let stageNames = ["emitted", "node_merge", "base_cut", "support_prune", "stranded_drop",
                                            "ground_tie", "branch_support", "dangling", "stranded_drop_2",
                                            "fill_mat", "finish", "written"]
            public let inputLengthMM: Double
            public let stages: [(name: String, lengthMM: Double)]
            public let writtenComponents: Int
            public let emissionRan: Bool
            // (the overhang fillet's arched-span count is gone: core #358 removed the
            // stage, so the bridge's slot 47 is NaN and never read)
            public static func == (a: LengthCensus, b: LengthCensus) -> Bool {
                a.inputLengthMM == b.inputLengthMM && a.writtenComponents == b.writtenComponents
                    && a.emissionRan == b.emissionRan
                    && a.stages.map { $0.lengthMM } == b.stages.map { $0.lengthMM }
            }
            public var writtenMM: Double { stages.last?.lengthMM ?? -1 }
            public var summary: String {
                guard emissionRan else { return "census: emission did not run" }
                let ran = stages.filter { $0.lengthMM >= 0 }.map { String(format: "%@ %.0f", $0.name, $0.lengthMM) }
                let survival = inputLengthMM > 0 && writtenMM >= 0 ? String(format: " (%.0f%% of %.0f mm)", 100 * writtenMM / inputLengthMM, inputLengthMM) : ""
                return "census mm: " + ran.joined(separator: " → ") + survival + " · \(writtenComponents) written component\(writtenComponents == 1 ? "" : "s")"
            }
        }
        public let census: LengthCensus
        /// ★ Core's synthetic-stress report for this preview (2026-09-06), nil when
        /// no wall asked for it. The same function and config the run uses.
        public var synthetic: OrganicSyntheticReport? = nil
        /// ★ THE PHASE CLOCK (2026-09-06): wall-clock seconds the bridge spent in the
        /// trace (or growth), in core's emission passes, and in the capsule stamp.
        /// His part sat 12 min 26 s at "Rebuilding the lattice" and only a `sample`
        /// of the process could say the emission's support raster was all of it.
        /// ★ The von Mises the tracer actually saw, on the design grid — core's own
        /// synthesis included. Empty when no wall asked for synthetic stress. The
        /// stress map paints THIS, so the picture and the trace agree (2026-09-07).
        public var syntheticVonMises: [Double] = []
        public var traceSeconds: Double = 0
        public var emitSeconds: Double = 0
        public var bakeSeconds: Double = 0
        public var phaseSummary: String {
            String(format: "trace %.1f s · repairs %.1f s · bake %.1f s", traceSeconds, emitSeconds, bakeSeconds)
        }
    }

    /// ★ ORGANIC'S OWN STRUT LAW — `t = 2·d·√(rho/3π)`. NOT the octet's measured
    /// table: reporting one for the other describes geometry that is not on screen.
    public static func organicStrutDiameterMM(spacingMM: Double, relativeDensity: Double)
        -> Double {
        topoptbridge.organic_strut_diameter_mm(spacingMM, relativeDensity)
    }
    /// The smallest separation whose strut still reaches one extrusion at `rho`.
    /// Printability is a FLOOR on the separation: `t` grows with `d`.
    public static func organicMinPrintableSpacingMM(relativeDensity: Double,
                                                    minExtrudableWidthMM: Double) -> Double {
        topoptbridge.organic_min_printable_spacing_mm(relativeDensity, minExtrudableWidthMM)
    }
    /// Core's own default traced-strut bead — already `max(t, the stated width)`.
    public static func organicDefaultStrutDiameterMM(
        gridSpacingMM: Double, resolutionFloorVoxels: Double, rhoMax: Double,
        minExtrudableWidthMM: Double) -> Double {
        topoptbridge.organic_default_strut_diameter_mm(
            gridSpacingMM, resolutionFloorVoxels, rhoMax, minExtrudableWidthMM)
    }

    /// ★ Bake a span list alone into the two channels (centreline distance, surface
    /// distance) — a cached variant or a run's emitted spans; no trace, no emission.
    /// ★ CORE'S OWN CELL-SIZE BAND FOR ORGANIC (2026-09-06) — `organic_recommend_band`
    /// with the run's own arguments. The preview's Auto window is read from here, not
    /// from the octet window. `regions`: one row per include region.
    public struct OrganicRecommendBandResult: Sendable, Equatable {
        public struct Candidate: Sendable, Equatable {
            public let loMM: Double, hiMM: Double
            /// "grid" | "pair" | "look" | "look_pair" | "look_step" | "other"
            public let source: String
            public init(loMM: Double, hiMM: Double, source: String) {
                self.loMM = loMM; self.hiMM = hiMM; self.source = source
            }
        }
        public let loMM: Double, hiMM: Double
        public let printabilityFloorMM: Double, resolutionFloorMM: Double
        public let memberCeilingMM: Double, extentCeilingMM: Double
        public let collapsed: Bool
        public let lookCellMM: Double, gradeRatio: Double
        public let candidates: [Candidate]
        public init(loMM: Double, hiMM: Double, printabilityFloorMM: Double, resolutionFloorMM: Double,
                    memberCeilingMM: Double, extentCeilingMM: Double, collapsed: Bool,
                    lookCellMM: Double, gradeRatio: Double, candidates: [Candidate]) {
            self.loMM = loMM; self.hiMM = hiMM
            self.printabilityFloorMM = printabilityFloorMM; self.resolutionFloorMM = resolutionFloorMM
            self.memberCeilingMM = memberCeilingMM; self.extentCeilingMM = extentCeilingMM
            self.collapsed = collapsed; self.lookCellMM = lookCellMM; self.gradeRatio = gradeRatio
            self.candidates = candidates
        }
        public var summary: String {
            collapsed
                ? String(format: "core's band collapsed (floor %.2f mm ≥ ceiling %.2f mm): solid", loMM, hiMM)
                : String(format: "core's band %.2f–%.2f mm · look %.2f mm ×%.2f", loMM, hiMM, lookCellMM, gradeRatio)
        }
    }
    public struct OrganicRecommendRegionRow: Sendable, Equatable {
        public let faceID: Int, depthMM: Double, extentShortMM: Double
        public let stressP50: Double, stressP99: Double
        public init(faceID: Int, depthMM: Double, extentShortMM: Double, stressP50: Double, stressP99: Double) {
            self.faceID = faceID; self.depthMM = depthMM; self.extentShortMM = extentShortMM
            self.stressP50 = stressP50; self.stressP99 = stressP99
        }
    }
    public static func organicRecommendBand(regions: [OrganicRecommendRegionRow],
                                            minExtrudableWidthMM: Double, voxelMM: Double,
                                            lookCellsAcross: Double, steps: Int) -> OrganicRecommendBandResult? {
        guard !regions.isEmpty, minExtrudableWidthMM > 0, voxelMM > 0 else { return nil }
        var flat = [Double](); flat.reserveCapacity(regions.count * 5)
        for r in regions { flat += [Double(r.faceID), r.depthMM, r.extentShortMM, r.stressP50, r.stressP99] }
        let raw: [Double] = flat.withUnsafeBufferPointer { fp in
            topoptbridge.organic_recommend_band(fp.baseAddress, regions.count, minExtrudableWidthMM,
                                                voxelMM, lookCellsAcross, Int32(steps)).map { Double($0) }
        }
        guard raw.count >= 10, raw[1] > 0 || raw[6] > 0.5 else { return nil }
        let names = ["grid", "pair", "look", "look_pair", "look_step", "other"]
        var cands: [OrganicRecommendBandResult.Candidate] = []
        let n = Int(raw[9])
        for i in 0..<n where raw.count >= 10 + 3 * (i + 1) {
            let o = 10 + 3 * i
            cands.append(.init(loMM: raw[o], hiMM: raw[o + 1],
                               source: names[Swift.min(Swift.max(Int(raw[o + 2]), 0), 5)]))
        }
        return OrganicRecommendBandResult(
            loMM: raw[0], hiMM: raw[1], printabilityFloorMM: raw[2], resolutionFloorMM: raw[3],
            memberCeilingMM: raw[4], extentCeilingMM: raw[5], collapsed: raw[6] > 0.5,
            lookCellMM: raw[7], gradeRatio: raw[8], candidates: cands)
    }

    public static func organicSpansField(spans: [(a: SIMD3<Double>, b: SIMD3<Double>, r: Double)],
                                         fieldDims: (Int, Int, Int), fieldOrigin: SIMD3<Double>,
                                         fieldSpacingMM: Double, bandMM: Double)
        -> (field: [Float], surfaceField: [Float], reachMM: Double, bandMM: Double, spanCount: Int)? {
        let (fnx, fny, fnz) = fieldDims
        let fn = fnx * fny * fnz
        guard fn > 0, bandMM > 0 else { return nil }
        var flat = [Double](); flat.reserveCapacity(spans.count * 7)
        for s in spans { flat += [s.a.x, s.a.y, s.a.z, s.b.x, s.b.y, s.b.z, s.r] }
        let raw: [Double] = flat.withUnsafeBufferPointer { fp in
            topoptbridge.organic_spans_field(fp.baseAddress, spans.count,
                                             Int32(fnx), Int32(fny), Int32(fnz), fieldSpacingMM,
                                             fieldOrigin.x, fieldOrigin.y, fieldOrigin.z, bandMM)
                .map { Double($0) }
        }
        guard raw.count >= 16 + 2 * fn, raw[0] > 0.5, Int(raw[4]) == fn else { return nil }
        let field = (0..<fn).map { Float(raw[16 + $0]) }
        let surface = (0..<fn).map { Float(raw[16 + fn + $0]) }
        return (field, surface, raw[8], raw[9], Int(raw[1]))
    }

    public static func organicTrace(nx: Int, ny: Int, nz: Int, spacingMM: Double,
                                    origin: SIMD3<Double>,
                                    candidate: [Bool],
                                    stressTensor: [Double],
                                    separationMM: [Double],
                                    minExtrudableWidthMM: Double,
                                    buildDirection: SIMD3<Double>,
                                    fieldDims: (Int, Int, Int),
                                    fieldOrigin: SIMD3<Double>,
                                    fieldSpacingMM: Double,
                                    bandMM: Double,
                                    overhangAngleDeg: Double = 0,
                                    rhoMin: Double = 0, rhoMax: Double = 0,
                                    // ★ 2026-09-03: the user's other organic picks —
                                    // an explicit strut diameter (0 ⇒ core derives it)
                                    // and GROWN with its layer height (false ⇒ traced).
                                    strutDiameterMM: Double = 0,
                                    grow: Bool = false, layerHeightMM: Double = 0,
                                    anchorAtBoundary: Bool = true,
                                    /// ★ The ties the RUN applies (`organic_transfer_ties`). Core's own default is
                                    /// FALSE and the preview never set it — grown previews had no cross-members.
                                    transferTies: Bool = true, tieSwirl: Double = 1.0,
                                    /// ★ One strut diameter per voxel — the run's
                                    /// `strut_diameter_field`. Empty ⇒ the scalar.
                                    beadMM: [Double] = [],
                                    // ★ false ⇒ bake the traced curves, not the
                                    // file's repaired spans (2026-09-05)
                                    showRepairs: Bool = true,
                                    // ★ core's synthetic stress on unloaded walls (2026-09-06):
                                    // per-voxel region id (0 = none) and per-region config
                                    regionIDs: [Int32] = [],
                                    // the dead test is the RUN's call, in the bridge —
                                    // no threshold is taken from the caller (ruling C)
                                    syntheticRegions: [OrganicSyntheticRegionSpec] = [],
                                    /// ★ the seeding boost's ratios (0 ⇒ core's defaults)
                                    seedRatio: Double = 0, testRatio: Double = 0,
                                    minLengthRatio: Double = 0)
        -> OrganicTrace? {
        let n = nx * ny * nz
        let (fnx, fny, fnz) = fieldDims
        let fn = fnx * fny * fnz
        guard nx > 0, ny > 0, nz > 0, spacingMM > 0, minExtrudableWidthMM > 0,
              candidate.count == n, stressTensor.count == 6 * n,
              separationMM.count == n,
              fnx > 0, fny > 0, fnz > 0, fieldSpacingMM > 0, bandMM > 0 else { return nil }
        var flags = [UInt8](repeating: 0, count: n)
        for i in 0..<n where candidate[i] { flags[i] = 1 }
        let rids: [Int32] = regionIDs.count == n ? regionIDs : []
        let beads: [Double] = beadMM.count == n ? beadMM : []
        let synthRows: [Double] = rids.isEmpty ? [] : syntheticRegions.flatMap {
            [Double($0.regionID), Double($0.faceID), Double($0.foci), $0.softMM]
        }
        let raw: [Double] = flags.withUnsafeBufferPointer { cb in
            stressTensor.withUnsafeBufferPointer { tb in
                separationMM.withUnsafeBufferPointer { sb in
                  rids.withUnsafeBufferPointer { rb in
                   synthRows.withUnsafeBufferPointer { yb in
                    beads.withUnsafeBufferPointer { bb in
                    topoptbridge.organic_preview_field(
                        Int32(nx), Int32(ny), Int32(nz), spacingMM,
                        origin.x, origin.y, origin.z,
                        cb.baseAddress, cb.count,
                        tb.baseAddress, tb.count,
                        sb.baseAddress, sb.count,
                        minExtrudableWidthMM,
                        buildDirection.x, buildDirection.y, buildDirection.z,
                        overhangAngleDeg, rhoMin, rhoMax,
                        strutDiameterMM, grow ? Int32(1) : Int32(0), layerHeightMM,
                        anchorAtBoundary ? Int32(1) : Int32(0),
                        transferTies ? Int32(1) : Int32(0), tieSwirl,
                        bb.baseAddress, bb.count,
                        showRepairs ? Int32(1) : Int32(0),
                        rb.baseAddress, rb.count,
                        yb.baseAddress, yb.count,
                        seedRatio, testRatio, minLengthRatio,
                        Int32(fnx), Int32(fny), Int32(fnz), fieldSpacingMM,
                        fieldOrigin.x, fieldOrigin.y, fieldOrigin.z,
                        bandMM).map { Double($0) }
                    }
                   }
                  }
                }
            }
        }
        guard raw.count >= 64, raw[0] > 0.5 else { return nil }
        // ★ 64-double header (2026-09-06), then out[55] rows of 7: core's
        // synthetic-stress report per region, BEFORE the field.
        let synthRowCount = Int(raw[55])
        let head = 64 + 7 * synthRowCount
        guard raw.count >= head else { return nil }
        var synthetic: OrganicSyntheticReport? = nil
        if raw[48] > 0.5 {
            var rows: [OrganicSyntheticReport.Region] = []
            for r in 0..<synthRowCount {
                let o = 64 + 7 * r
                rows.append(OrganicSyntheticReport.Region(
                    regionID: Int(raw[o]), faceID: Int(raw[o + 1]), foci: Int(raw[o + 2]),
                    softMM: raw[o + 3], voxels: Int(raw[o + 4]),
                    fullySynthetic: Int(raw[o + 5]), blended: Int(raw[o + 6])))
            }
            synthetic = OrganicSyntheticReport(
                regions: rows, voxelsInRegions: Int(raw[50]), fullySynthetic: Int(raw[51]),
                blended: Int(raw[52]), deadThreshold: raw[53], peakVonMises: raw[54])
        }
        let count = Int(raw[4])
        guard count == fn, raw.count >= head + fn else { return nil }
        let field = (0..<fn).map { Float(raw[head + $0]) }
        let dOff = head + fn
        let density = raw.count >= dOff + n ? Array(raw[dOff..<(dOff + n)]) : []
        let rOff = dOff + n
        let surfaceField = raw.count >= rOff + fn ? (0..<fn).map { Float(raw[rOff + $0]) } : []
        // ★ the synthesised von Mises, when core ran the synthesis (header [59])
        var synthVM: [Double] = []
        var vmOff = rOff + fn
        if raw.count >= vmOff + n, raw[59] > 0.5 {
            synthVM = Array(raw[vmOff..<(vmOff + n)])
            vmOff += n
        }
        var spans: [(a: SIMD3<Double>, b: SIMD3<Double>, r: Double)] = []
        let sOff = vmOff
        if raw.count > sOff {
            let avail = (raw.count - sOff) / 7
            spans.reserveCapacity(avail)
            for i in 0..<avail {
                let o = sOff + 7 * i
                spans.append((a: SIMD3(raw[o], raw[o + 1], raw[o + 2]),
                              b: SIMD3(raw[o + 3], raw[o + 4], raw[o + 5]),
                              r: raw[o + 6]))
            }
        }
        return OrganicTrace(field: field, surfaceField: surfaceField, fieldDims: fieldDims,
                            fieldOrigin: SIMD3<Float>(fieldOrigin),
                            fieldSpacingMM: Float(fieldSpacingMM),
                            bandMM: Float(raw[8]),
                            spanCount: Int(raw[1]),
                            tracedSegmentCount: Int(raw[10]),
                            curveCount: Int(raw[2]), connectorCount: Int(raw[3]),
                            spacingUsedMinMM: raw[5], spacingUsedMaxMM: raw[6],
                            degenerateFraction: raw[7], relativeDensity: density,
                            spans: spans,
                            growth: grow ? OrganicTrace.GrowthCounters(
                                seeds: Int(raw[11]), curves: Int(raw[12]), steps: Int(raw[13]),
                                blocked: Int(raw[14]), clamped: Int(raw[15]),
                                branches: Int(raw[16]), branchRefused: Int(raw[17]),
                                joins: Int(raw[18]), joinRefusedSpan: Int(raw[19]),
                                tipBudgetHit: raw[20] > 0.5) : nil,
                            stops: OrganicTrace.StopCounters(
                                leftRegion: Int(raw[21]), hitDTest: Int(raw[22]), noDirection: Int(raw[23]),
                                stepBudget: Int(raw[24]), turnedTooFar: Int(raw[25]), selfRevisit: Int(raw[26]),
                                seedsOffered: Int(raw[27]), seedsTraced: Int(raw[28]), seedsTooClose: Int(raw[29]),
                                curvesTooShort: Int(raw[30]), stepBudgetHits: Int(raw[31])),
                            census: OrganicTrace.LengthCensus(
                                inputLengthMM: raw[32],
                                stages: zip(OrganicTrace.LengthCensus.stageNames, (0..<12).map { raw[33 + $0] })
                                    .map { (name: $0, lengthMM: $1) },
                                writtenComponents: Int(raw[45]), emissionRan: raw[46] > 0.5),
                            synthetic: synthetic, syntheticVonMises: synthVM,
                            traceSeconds: raw[56], emitSeconds: raw[57], bakeSeconds: raw[58])
    }

    public static func latticeMemberThicknessMM(nx: Int, ny: Int, nz: Int,
                                                spacing: SIMD3<Float>,
                                                solid: [Bool],
                                                capRadiusVoxels: Int = 32) -> [Double] {
        guard nx > 0, ny > 0, nz > 0, solid.count == nx * ny * nz else { return [] }
        let sx = Double(spacing.x), sy = Double(spacing.y), sz = Double(spacing.z)
        guard sx > 0, sy > 0, sz > 0 else { return [] }
        // ★ CORE TAKES ONE CUBIC SPACING. The preview's occupancy is built with dims
        // proportional to the extents, so its axes agree to rounding — but "agree to
        // rounding" is a claim worth checking, not assuming. 2% is far tighter than
        // any real distortion and far looser than float rounding.
        let mean = (sx + sy + sz) / 3
        let worst = max(abs(sx - mean), max(abs(sy - mean), abs(sz - mean))) / mean
        guard worst <= 0.02 else { return [] }
        var flags = [UInt8](repeating: 0, count: solid.count)
        for i in 0..<solid.count where solid[i] { flags[i] = 1 }
        let out = flags.withUnsafeBufferPointer { buf in
            topoptbridge.lattice_member_thickness_mm(
                Int32(nx), Int32(ny), Int32(nz), mean,
                buf.baseAddress, buf.count, Int32(capRadiusVoxels))
        }
        return out.map { Double($0) }
    }

    /// ★ WHY CORE LEAVES EACH VOXEL SOLID — core's `lattice_solid_fallback_reasons` (LatticeTypes'
    /// SOLID 7def1f22) over the caller's occupancy at ONE cell for the part. Codes: 0 latticed,
    /// 1 too thin for this cell, 2 too thin for any cell, 3 strut unprintable at every cell, 4 other,
    /// 5 sliver latticed, 6 corner joined, 255 not part. The Structural thin-wall glow lights 1–3
    /// (the reviewer's 11-09 20:10Z item 2: core's own mask). Empty when core has no answer (a
    /// non-cubic grid, a refused parameter, a type core does not call live): draw no glow then.
    public static let solidFallbackGlowCodes: ClosedRange<UInt8> = 1...3
    public static func latticeSolidFallbackReasons(nx: Int, ny: Int, nz: Int,
                                                   spacing: SIMD3<Float>,
                                                   solid: [Bool],
                                                   topology: String,
                                                   cellMM: Double, lineWidthMM: Double,
                                                   organic: Bool = false) -> [UInt8] {
        notePerTypeCall(#function, topology)
        guard nx > 0, ny > 0, nz > 0, solid.count == nx * ny * nz else { return [] }
        let sx = Double(spacing.x), sy = Double(spacing.y), sz = Double(spacing.z)
        guard sx > 0, sy > 0, sz > 0, cellMM > 0, lineWidthMM > 0 else { return [] }
        // ★ CORE TAKES ONE CUBIC SPACING — the same 2 % check as latticeMemberThicknessMM.
        let mean = (sx + sy + sz) / 3
        let worst = max(abs(sx - mean), max(abs(sy - mean), abs(sz - mean))) / mean
        guard worst <= 0.02 else { return [] }
        var flags = [UInt8](repeating: 0, count: solid.count)
        for i in 0..<solid.count where solid[i] { flags[i] = 1 }
        let out = flags.withUnsafeBufferPointer { buf in
            topoptbridge.lattice_solid_fallback_reasons(
                Int32(nx), Int32(ny), Int32(nz), mean, buf.baseAddress, buf.count,
                std.string(topology), cellMM, lineWidthMM, organic)
        }
        return out.map { UInt8($0) }
    }

    /// ★★ CORE'S DYADIC CELL-SIZE PLAN — the levels, on core's own base grid.
    ///
    /// The preview drew one cell size for the whole part; a swept run gives every
    /// region the coarsest dyadic cell its own member can hold. This is that plan,
    /// read from `plan_cell_sizes` — the app chooses nothing here.
    ///
    /// `candidate` marks the lattice set, `rho` is the density the preview will
    /// actually render at, `width` is the local member width from
    /// `latticeMemberThicknessMM` (the SAME field the cells-per-member floor reads,
    /// measured once and shared, exactly as core shares it between its two laws).
    ///
    /// Returns nil when core has no plan — a non-cubic grid, a refused parameter,
    /// or nothing latticed. The caller must then draw the uniform cell and say so.
    public static func latticeCellSizePlan(nx: Int, ny: Int, nz: Int,
                                           spacing: SIMD3<Float>,
                                           origin: SIMD3<Float>,
                                           candidate: [Bool],
                                           relativeDensity: [Double],
                                           memberWidthMM: [Double],
                                           minCellMM: Double, maxCellMM: Double,
                                           minExtrudableWidthMM: Double,
                                           capRadiusVoxels: Int = 32,
                                           topology: String = "octet",
                                           /// ★ FIT: the S_want of the region owning
                                           /// each candidate voxel. Empty ⇒ the swept
                                           /// planner. See `plan_cell_sizes_fit` —
                                           /// the cell is chosen so exactly N* fit
                                           /// across the member, which satisfies the
                                           /// cells-per-member floor by construction.
                                           desiredCellMM: [Double] = [],
                                           /// ★★★ THE FLOOR CORE CULLS BY. 0 keeps its
                                           /// ACCURACY floor of 5. This is what decides
                                           /// whether a cell SURVIVES in a member, so
                                           /// leaving it unstated culled an 11 mm wall
                                           /// that the mode had already relaxed to 2.
                                           cellsPerMemberFloor: Double = 0)
        -> LatticeCellSizePlan? {
        notePerTypeCall(#function, topology)
        let n = nx * ny * nz
        guard nx > 0, ny > 0, nz > 0, candidate.count == n,
              relativeDensity.count == n, memberWidthMM.count == n else { return nil }
        let sx = Double(spacing.x), sy = Double(spacing.y), sz = Double(spacing.z)
        guard sx > 0, sy > 0, sz > 0 else { return nil }
        // Core takes ONE cubic spacing — the same 2% check the width law makes, and
        // for the same reason: the preview's grid agrees to rounding, and "agrees to
        // rounding" is a claim to check rather than assume.
        let mean = (sx + sy + sz) / 3
        let worst = max(abs(sx - mean), max(abs(sy - mean), abs(sz - mean))) / mean
        guard worst <= 0.02 else { return nil }

        var flags = [UInt8](repeating: 0, count: n)
        for i in 0..<n where candidate[i] { flags[i] = 1 }
        let desired = (desiredCellMM.count == n) ? desiredCellMM : []
        let flat: [Double] = flags.withUnsafeBufferPointer { cb in
            relativeDensity.withUnsafeBufferPointer { rb in
                memberWidthMM.withUnsafeBufferPointer { wb in
                    desired.withUnsafeBufferPointer { db in
                        topoptbridge.lattice_cell_size_plan(
                            Int32(nx), Int32(ny), Int32(nz), mean,
                            Double(origin.x), Double(origin.y), Double(origin.z),
                            cb.baseAddress, cb.count,
                            rb.baseAddress, rb.count,
                            wb.baseAddress, wb.count,
                            minCellMM, maxCellMM, minExtrudableWidthMM,
                            Int32(capRadiusVoxels), std.string(topology),
                            desired.isEmpty ? nil : db.baseAddress, desired.count,
                            cellsPerMemberFloor)
                    }
                }
            }
        }.map { Double($0) }

        // Header: ok, nx, ny, nz, ox, oy, oz, base_cell_mm, max_level.
        guard flat.count > 9, flat[0] == 1 else { return nil }
        let cx = Int(flat[1]), cy = Int(flat[2]), cz = Int(flat[3])
        let cells = cx * cy * cz
        guard cx > 0, cy > 0, cz > 0, flat.count == 9 + 2 * cells else { return nil }
        let base = flat[7]
        guard base > 0 else { return nil }
        var levels = [Int8](repeating: -1, count: cells)
        var reasons = [Int8](repeating: 0, count: cells)
        for i in 0..<cells {
            let v = flat[9 + i]
            levels[i] = (v >= 0 && v < 127) ? Int8(v) : -1
            let r = flat[9 + cells + i]
            reasons[i] = (r >= 0 && r < 127) ? Int8(r) : 0
        }
        return LatticeCellSizePlan(
            nx: cx, ny: cy, nz: cz,
            origin: SIMD3<Double>(flat[4], flat[5], flat[6]),
            baseCellMM: base, maxLevel: Int(flat[8]), level: levels,
            rejectReason: reasons)
    }

    /// The same law SAMPLED across a density band — one call, so a caller that needs
    /// the curve many times (a legend, a shader upload) pays for it once.
    /// Returns `count` diameters at evenly spaced densities from `lo` to `hi`
    /// inclusive; empty when core has no law for the topology.
    public static func latticeStrutDiameterCurve(topology: String, lo: Double, hi: Double,
                                                 cellMM: Double, count: Int) -> [Double] {
        guard count > 1, hi >= lo, cellMM > 0 else { return [] }
        var out: [Double] = []
        out.reserveCapacity(count)
        for i in 0..<count {
            let rho = lo + (hi - lo) * Double(i) / Double(count - 1)
            let d = latticeStrutDiameterMM(topology: topology, relativeDensity: rho,
                                           cellMM: cellMM)
            if d <= 0 { return [] }     // no core law — say so, do not half-fill
            out.append(d)
        }
        return out
    }

    /// ★★ THE AESTHETIC CELLS-PER-MEMBER FLOOR, READ FROM CORE.
    ///
    /// The fixed floor of 5 is an ACCURACY threshold — where the homogenised model's
    /// transverse-stiffness error crosses a 2.4 % band — and NOT a buildability one.
    /// For a lattice graded for looks, that accuracy is worth exactly as much as the
    /// load the material carries, so core computes the floor from its measured error
    /// curve and the voxel's own utilisation:
    ///
    ///     1 cell +48.5 %   2 cells +8.5 %   3 cells +4.1 %   4 +2.59 %   5 +1.78 %
    ///
    /// - Parameter utilisation: the voxel's demand as a fraction of the allowable. A
    ///   non-finite or non-positive value returns the ACCURACY floor — absence of
    ///   measurement is not permission to relax.
    /// - Parameter errorBudget: 0 takes core's own policy (1 %).
    /// - Returns: 0 when core has no answer for the topology, which the caller must
    ///   report rather than substitute a guess for.
    public static func latticeAestheticCellsPerMemberFloor(
        topology: String, utilisation: Double, errorBudget: Double = 0) -> Double {
        notePerTypeCall(#function, topology)
        return topoptbridge.lattice_aesthetic_cells_per_member_floor(
            std.string(topology), utilisation, errorBudget)
    }

    /// The lowest the adaptive rule may ever go — 2, because that is the lowest cell
    /// count MEASURED under the same bending case the accuracy floor uses (+8.5 %).
    /// Deliberately NOT the percolation floor of 1.0, which core's own declaration
    /// warns was measured axially at rho ≈ 0.199 and "must not be quoted
    /// unconditionally".
    /// ★ `boundaryFinishWritten` — core lets the floor reach ONE cell only where a
    /// finish re-ties the struts a one-cell member severs; without one it stays 2.
    public static func latticeAestheticCellsPerMemberHardFloor(
        topology: String, boundaryFinishWritten: Bool = false) -> Double {
        notePerTypeCall(#function, topology)
        return topoptbridge.lattice_aesthetic_cells_per_member_hard_floor(
            std.string(topology), boundaryFinishWritten)
    }

    /// Core's default error budget for the adaptive floor, so the app can SHOW it
    /// without authoring it.
    public static var latticeAestheticErrorBudgetDefault: Double {
        topoptbridge.lattice_aesthetic_error_budget_default()
    }

    /// ★ What an aesthetic density MEANS, in core's own words. Shown verbatim wherever
    /// the app offers the mode, so the chooser's promise and the receipt's promise are
    /// literally the same sentence.
    public static var latticeAestheticDensityMeaning: String {
        String(topoptbridge.lattice_aesthetic_density_meaning())
    }

    /// ★★ THE THREE LATTICE ALGORITHMS, in core's own enum order: `["doubled",
    /// "stepped", "organic"]`. The picker reads THIS — a Swift enum listing them would
    /// drift the moment core gains a fourth.
    public static var latticeAlgorithmNames: [String] {
        topoptbridge.lattice_algorithm_names().map { String($0) }
    }

    /// True iff core would accept `name`. `""` is FALSE here: the job schema reads an
    /// empty string as "not stated" (and resolves it to doubled), but a picker must
    /// never offer it as a choice.
    public static func latticeAlgorithmIsKnown(_ name: String) -> Bool {
        topoptbridge.lattice_algorithm_is_known(std.string(name))
    }

    /// ★★★ Whether this algorithm may run under a STRUCTURAL claim. Core refuses
    /// organic + structural — a traced lattice is anisotropic by construction and the
    /// certification library carries one CUBIC tensor per topology, so there is nothing
    /// for the claim to be checked against. Asked of core so a future algorithm with
    /// the same property needs no app change.
    public static func latticeAlgorithmAllowsStructural(_ name: String) -> Bool {
        topoptbridge.lattice_algorithm_allows_structural(std.string(name))
    }

    public static func latticeLimits(topology: String) -> LatticeLimits {
        notePerTypeCall(#function, topology)
        let lim = topoptbridge.lattice_limits(std.string(topology))
        let why = String(lim.reason)
        return LatticeLimits(rhoMin: lim.rho_min, rhoMax: lim.rho_max,
                             certifiable: lim.certifiable,
                             minCellsPerMember: lim.min_cells_per_member,
                             reason: why.isEmpty ? nil : why)
    }

    /// The CELL-SIZE bounds the Auto / Fixed / Swept control must respect, BOTH read
    /// from core (handoff 2026-08-01-lattice-cell-size-sweep, bar R6). The app
    /// hardcodes neither number, so a re-measurement in core moves the control with
    /// no app change.
    /// - `printabilityFloorMM` — the smallest cell at which this topology's thinnest
    ///   certifiable strut still prints at the stated extrusion width. It is the
    ///   control's LOWER bound and the cell core picks in AUTO mode.
    /// - `cellsPerMemberFloor` — N*, the scale-separation floor; on a member of width
    ///   W the ceiling is W / N*.
    /// - `valid == false` — core carries no tensor for the topology, or the width was
    ///   non-positive; the UI then says it has no core number rather than guessing.
    public struct LatticeCellBounds: Equatable, Sendable {
        public let printabilityFloorMM: Double
        public let cellsPerMemberFloor: Double
        public let valid: Bool
        /// - `printabilityFloorDensestMM` — the SAME core law at the band's TOP
        ///   density: the smallest cell that prints at all, at any density. Core's
        ///   own pre-flight refusals quote this end ("admits cells from 1.09 mm"),
        ///   so a control bounded by `printabilityFloorMM` names values its user
        ///   cannot enter. 0 ⇒ core carries no strut-diameter law for the topology.
        public let printabilityFloorDensestMM: Double
        /// - `percolationCellsPerMemberFloor` — the floor that decides whether a
        ///   member can be BUILT at all, as opposed to `cellsPerMemberFloor`, which
        ///   decides whether it can be CERTIFIED. Between them a member prints and
        ///   its certificate is out of regime; below this one the strut network is
        ///   not connected and the generator emits debris. 0 ⇒ core states none.
        public let percolationCellsPerMemberFloor: Double
        /// ★ Core's reason when `valid` is false (maintainer, 2026-10-03); nil when valid.
        public let reason: String?
        public init(printabilityFloorMM: Double, cellsPerMemberFloor: Double,
                    valid: Bool, printabilityFloorDensestMM: Double = 0,
                    percolationCellsPerMemberFloor: Double = 0, reason: String? = nil) {
            self.reason = reason
            self.percolationCellsPerMemberFloor = percolationCellsPerMemberFloor
            self.printabilityFloorMM = printabilityFloorMM
            self.cellsPerMemberFloor = cellsPerMemberFloor
            self.valid = valid
            self.printabilityFloorDensestMM = printabilityFloorDensestMM
        }
    }

    /// Core's cell-size bounds for a topology named as the job schema names it
    /// (`"octet"`) at the user's own minimum extrudable width (mm). Forwards
    /// `topoptbridge::lattice_cell_bounds`; never throws.
    public static func latticeCellBounds(topology: String,
                                         minExtrudableWidthMM: Double) -> LatticeCellBounds {
        notePerTypeCall(#function, topology)
        let b = topoptbridge.lattice_cell_bounds(std.string(topology), minExtrudableWidthMM)
        let why = String(b.reason)
        return LatticeCellBounds(printabilityFloorMM: b.printability_floor_mm,
                                 cellsPerMemberFloor: b.cells_per_member_floor,
                                 valid: b.valid,
                                 printabilityFloorDensestMM:
                                    b.printability_floor_densest_mm,
                                 percolationCellsPerMemberFloor:
                                    b.percolation_cells_per_member_floor,
                                 reason: why.isEmpty ? nil : why)
    }

    /// ★ ONE REGION'S DERIVATION, AS CORE COMPUTES IT (task
    /// 2026-08-16-per-sector-density-override). The valid range a per-region
    /// density field may offer is exactly `[derivedRelativeDensity, rhoMax]` —
    /// the densities that print at this region's own cell — and `strutMM` /
    /// `cellsPerMember` are the live readout beside the field.
    ///
    /// Every number comes from the core functions run_job calls, so the field and
    /// the run's refusal cannot disagree. Nothing here is derived in Swift.
    public struct LatticeRegionDerivation: Equatable, Sendable {
        public let valid: Bool
        public let feasible: Bool
        public let cellMM: Double
        public let derivedRelativeDensity: Double
        public let rhoMax: Double
        public let relativeDensity: Double
        public let strutMM: Double
        public let cellsPerMember: Double
        public let outOfRegime: Bool
        /// False is exactly what core refuses the job on, so the field can say so
        /// before the run instead of an hour into it.
        public let prints: Bool
        /// ★ Core's reason when `valid` is false (maintainer, 2026-10-03); nil when valid.
        public let reason: String?
        public init(valid: Bool, feasible: Bool, cellMM: Double,
                    derivedRelativeDensity: Double, rhoMax: Double,
                    relativeDensity: Double, strutMM: Double,
                    cellsPerMember: Double, outOfRegime: Bool, prints: Bool,
                    reason: String? = nil) {
            self.reason = reason
            self.valid = valid; self.feasible = feasible; self.cellMM = cellMM
            self.derivedRelativeDensity = derivedRelativeDensity
            self.rhoMax = rhoMax; self.relativeDensity = relativeDensity
            self.strutMM = strutMM; self.cellsPerMember = cellsPerMember
            self.outOfRegime = outOfRegime; self.prints = prints
        }
    }

    /// Core's derivation for a region whose thinnest dimension is
    /// `memberWidthMM`. `statedRelativeDensity <= 0` means AUTO. Never throws.
    public static func latticeRegionDerivation(
        topology: String, memberWidthMM: Double, minExtrudableWidthMM: Double,
        statedRelativeDensity: Double = 0,
        // ★ THE FLOOR THE CELL IS DERIVED AGAINST. 0 = core's accuracy floor (5), the
        // default every pre-existing caller had. The cell is `width / floor`, so this
        // is the difference between a 2.20 mm and a 5.50 mm cell on an 11 mm wall.
        cellsPerMemberFloor: Double = 0,
        // ★ ONE NUMBER, ONE SOURCE (item 5, 2026-10-05): the cell the preview lays, when the
        // caller has it — core then gives the density, strut and cells-across at THAT cell.
        // 0 = core derives the cell, as before.
        cellMM: Double = 0,
        // ★ THE JOB'S DENSITY CAP (#358 E1/D1, 26a37f64): core derives every floor at
        // min(rho_max, cap). 0 = not sent, core's uncapped band — the old answer exactly.
        maxRelativeDensity: Double = 0) -> LatticeRegionDerivation {
        notePerTypeCall(#function, topology)
        let d = topoptbridge.lattice_region_derivation(
            std.string(topology), memberWidthMM, minExtrudableWidthMM,
            statedRelativeDensity, cellsPerMemberFloor, cellMM, maxRelativeDensity)
        let why = String(d.reason)
        return LatticeRegionDerivation(
            valid: d.valid, feasible: d.feasible, cellMM: d.cell_mm,
            derivedRelativeDensity: d.derived_relative_density,
            rhoMax: d.rho_max, relativeDensity: d.relative_density,
            strutMM: d.strut_mm, cellsPerMember: d.cells_per_member,
            outOfRegime: d.out_of_regime, prints: d.prints,
            reason: why.isEmpty ? nil : why)
    }

    /// The topology names the core can RUN and certify today (the seven cubic
    /// topologies). The UI reads this to mark which picker entries are certifiable
    /// rather than assuming.
    public static var latticeCertifiableTopologies: [String] {
        topoptbridge.lattice_certifiable_topologies().map { String($0) }
    }

    /// The topology names the core GEOMETRY GENERATOR can emit (`["octet"]` today).
    /// Certifiability and generatability are INDEPENDENT: core certifies seven
    /// topologies but can generate geometry for only this set. The picker reads
    /// BOTH sets and never infers one from the other (handoff
    /// 2026-07-30-lattice-page, bar B0).
    public static var latticeGeneratableTopologies: [String] {
        topoptbridge.lattice_generatable_topologies().map { String($0) }
    }

    // MARK: - grading schema capability (task 2026-08-05-lattice-retention-app-control)

    /// Does the CORE THIS BUILD LINKS accept `grading.<key>` in a job document?
    ///
    /// Asked of core's own parser (`topopt::parse_job`), not mirrored in Swift. The
    /// app must never emit a grading key core does not know: `reject_unknown_keys`
    /// fails the WHOLE job, so one unrecognised key is not a degraded run, it is a
    /// dead one. Answering false when the probe cannot be trusted is the safe
    /// direction, and `gradingSchemaProbeIsReliable` says when that is happening.
    public static func gradingSchemaAccepts(key: String) -> Bool {
        topoptbridge.grading_schema_accepts(std.string(key))
    }

    /// Validate a whole job document against CORE'S OWN SCHEMA. nil ⇒ core accepts
    /// it; otherwise core's diagnostic verbatim. Lets a test assert that what the
    /// serializer produced is what this core will RUN, not merely that it contains
    /// the keys the test expected.
    public static func jobSchemaError(_ jobJSON: Data) -> String? {
        let text = String(data: jobJSON, encoding: .utf8) ?? ""
        let e = String(topoptbridge.job_schema_error(std.string(text)))
        return e.isEmpty ? nil : e
    }

    /// ★★ THE ALGORITHMS CORE CERTIFIES BY THE BEAM NETWORK (maintainer, 2026-10-02, ruling 1).
    /// ONE named constant until the linked core publishes the fact: core's
    /// `lattice_beam_network_certified_algorithms()` (#358), which returns {"organic"} — true
    /// today, the run calls `certify_organic_structural` only under organic && structural
    /// (run_job.cpp:7488). SWAP TO CORE'S FUNCTION AT THE NEXT CORE SYNC; from then on this flips
    /// by itself when core wires Stepped. Core ACCEPTING `structural_certification: beam_network`
    /// on a Stepped job (`steppedStructuralCertificationWired`, a schema probe) is not core
    /// RUNNING it, so the probe is no longer the source of the Structural floor or of that key.
    /// ★ At the #358 sync (23e6154e) core does not yet publish the function, so the constant
    /// stays; swap the moment a sync brings it in.
    /// ★★ At 36f5fdde core publishes it, and it returns {"stepped", "organic"}
    /// (lattice_algorithm.cpp:32-42, "in ANY configuration") — but the run still routes the
    /// beam network only for organic + structural (run_job.cpp:7581), and a Stepped plan under
    /// Structural is refused without it (5161-5183). Swapping now would lift the Structural
    /// Stepped block (`LatticeStructuralSteppedGate`) on a claim the run does not keep, so the
    /// constant stays until core's run routes Stepped (core ask K8).
    public static let latticeBeamNetworkCertifiedAlgorithms: Set<String> = ["organic"]

    /// ★ CORE'S FACE-PLANE BASIS (maintainer, 2026-10-01, item b), through core's own
    /// `resolve_clearance_manual` — the route the run takes. `frame` nil = derive (core's `u`,
    /// `w` for this RAW normal); a stated frame returns core's verdict on it: `conflict` true is
    /// the frame a stage job would be refused for, after the solve. nil if the bridge failed.
    public struct CoreFacePlaneBasis: Equatable, Sendable {
        public let valid: Bool
        public let conflict: Bool
        public let u: SIMD3<Double>
        public let w: SIMD3<Double>
    }
    public static func coreFacePlaneBasis(normal n: SIMD3<Double>,
                                          frame: (u: SIMD3<Double>, w: SIMD3<Double>)? = nil) -> CoreFacePlaneBasis? {
        let u = frame?.u ?? .zero, w = frame?.w ?? .zero
        let v = Array(topoptbridge.core_face_plane_basis(n.x, n.y, n.z, u.x, u.y, u.z, w.x, w.y, w.z))
            .map { Double($0) }
        guard v.count == 8 else { return nil }
        return CoreFacePlaneBasis(valid: v[0] != 0, conflict: v[1] != 0,
                                  u: SIMD3(v[2], v[3], v[4]), w: SIMD3(v[5], v[6], v[7]))
    }

    /// ★★ CORE'S OWNER OF EACH POINT — `stepped_region_owners` (bridge.cpp): core's own
    /// `stepped_region_owner` over the run's include list, built from `regions` (the job's
    /// `lattice.regions`, wire dictionaries) as the run builds it. `includes` is how many include
    /// regions core resolved — when it differs from the job's include count core skipped one, and
    /// every later id is shifted. nil with `lastCoreRefusal` when core cannot answer.
    public struct CoreRegionOwners: Equatable, Sendable {
        public let includes: Int
        /// one per point: a 1-based include id, 0 = no owner
        public let owners: [Int]
        public init(includes: Int, owners: [Int]) { self.includes = includes; self.owners = owners }
    }
    public static func steppedRegionOwners(regions: [[String: Any]], points: [SIMD3<Double>]) -> CoreRegionOwners? {
        guard let data = try? JSONSerialization.data(withJSONObject: regions, options: [.sortedKeys]),
              let regionsText = String(data: data, encoding: .utf8) else { return nil }
        var text = latticeProbeBaseJob
        text.removeLast()
        text += #", "lattice": {"topology": "octet", "cell_mm": 3.0, "strut_radius_mm": 0.4, "regions": "#
            + regionsText + "}}"
        var flat = [Double](); flat.reserveCapacity(3 * points.count)
        for p in points { flat += [p.x, p.y, p.z] }
        let raw: [Int] = flat.withUnsafeBufferPointer { fp in
            Array(topoptbridge.stepped_region_owners(std.string(text), fp.baseAddress, points.count)).map { Int($0) }
        }
        guard raw.count == points.count + 1 else { return nil }
        return CoreRegionOwners(includes: raw[0], owners: Array(raw.dropFirst()))
    }

    /// ★★ ONE OUTLINE AS SIMPLE LOOPS (reviewer, 2026-10-10, ruling P4): a face region's offset rings
    /// unioned into simple, non-overlapping loops (Clipper2, vendored in the bridge), because core reads
    /// `outline_uv` even-odd and two overlapping rings would read their overlap as a hole. `isHole[k]`
    /// marks ring k a hole (subtracted). Coordinates rounded to 1/`scale` mm. An empty result means
    /// every ring shrank away. nil when the bridge refuses (`lastCoreRefusal` says why).
    public static func outlineUnion(_ rings: [[SIMD2<Double>]], isHole: [Bool], scale: Double = 1e6) -> [[SIMD2<Double>]]? {
        var flat: [Double] = [], sizes: [Int32] = [], holes: [Int32] = []
        for (i, r) in rings.enumerated() {
            sizes.append(Int32(r.count)); holes.append(i < isHole.count && isHole[i] ? 1 : 0)
            for q in r { flat += [q.x, q.y] }
        }
        let raw: [Double] = flat.withUnsafeBufferPointer { fp in
            sizes.withUnsafeBufferPointer { sp in
                holes.withUnsafeBufferPointer { hp in
                    Array(topoptbridge.outline_union(fp.baseAddress, flat.count / 2, sp.baseAddress, hp.baseAddress,
                                                     sizes.count, scale)).map { Double($0) }
                }
            }
        }
        guard let n = raw.first, n >= 0 else { return nil }
        var out: [[SIMD2<Double>]] = [], k = 1
        for _ in 0..<Int(n) {
            guard k < raw.count else { return nil }
            let m = Int(raw[k]); k += 1
            guard m >= 0, k + 2 * m <= raw.count else { return nil }
            out.append((0..<m).map { SIMD2(raw[k + 2 * $0], raw[k + 2 * $0 + 1]) })
            k += 2 * m
        }
        return out
    }

    /// ★★ THE ONE OUTLINE (reviewer, 2026-10-10, P1/P6): a face region's generated polygon — the raw loops
    /// even-odd, the seam strips joined, and the round capsule of radius |`expandMM`| about every true edge
    /// added (grow) or taken away (shrink). Arcs are chords within `arcToleranceMM`, vertices on the arc.
    /// Simple, non-overlapping loops; empty when nothing is left. nil when the bridge refuses.
    public static func outlinePolygon(raw: [[SIMD2<Double>]], trueSegments: [(SIMD2<Double>, SIMD2<Double>)],
                                      strips: [[SIMD2<Double>]], expandMM: Double,
                                      arcToleranceMM: Double = 0.005, scale: Double = 1e6) -> [[SIMD2<Double>]]? {
        var flat: [Double] = [], sizes: [Int32] = [], segs: [Double] = [], quads: [Double] = []
        for r in raw { sizes.append(Int32(r.count)); for q in r { flat += [q.x, q.y] } }
        for (a, b) in trueSegments { segs += [a.x, a.y, b.x, b.y] }
        for s in strips where s.count == 4 { for q in s { quads += [q.x, q.y] } }
        let rawOut: [Double] = flat.withUnsafeBufferPointer { fp in
            sizes.withUnsafeBufferPointer { sp in
                segs.withUnsafeBufferPointer { gp in
                    quads.withUnsafeBufferPointer { qp in
                        Array(topoptbridge.outline_polygon(fp.baseAddress, flat.count / 2, sp.baseAddress, sizes.count,
                                                           gp.baseAddress, segs.count / 4, qp.baseAddress, quads.count / 8,
                                                           expandMM, arcToleranceMM, scale)).map { Double($0) }
                    }
                }
            }
        }
        guard let n = rawOut.first, n >= 0 else { return nil }
        var out: [[SIMD2<Double>]] = [], k = 1
        for _ in 0..<Int(n) {
            guard k < rawOut.count else { return nil }
            let m = Int(rawOut[k]); k += 1
            guard m >= 0, k + 2 * m <= rawOut.count else { return nil }
            out.append((0..<m).map { SIMD2(rawOut[k + 2 * $0], rawOut[k + 2 * $0 + 1]) })
            k += 2 * m
        }
        return out
    }

    /// Whether the schema probe proved itself on this build — a key core has always
    /// accepted probes true AND a nonsense key probes false. False ⇒ every
    /// `gradingSchemaAccepts` answer is a conservative false.
    /// ★★★ DOES THE LINKED CORE ACCEPT A `lattice`-BLOCK KEY? (2026-09-02)
    ///
    /// Runs use `reject_unknown_keys`, so a lattice key the linked core does not know
    /// kills the whole job after the solve. `gradingSchemaAccepts` answers this for the
    /// grading block through a dedicated bridge call; the lattice block has none, and
    /// none is needed: `jobSchemaError` parses a WHOLE job through core's own schema, so
    /// a minimal job carrying the key, asked of it, is the same question asked of the
    /// same code. Accepted ⇔ the schema raises no error naming the key.
    ///
    /// The skeleton is the one core's own `test_job.cpp` treats as valid. It is parsed,
    /// not run — no file has to exist.
    /// ★ THE SKELETON IS core's OWN VALID BASE JOB (lifted from test_job.cpp's `mutate`
    /// base), because a hand-written one was refused for `fixture_faces` before any
    /// lattice key was looked at — and then EVERY key probed false, the span export
    /// silently never being asked for. The lattice block is appended to it.
    static let latticeProbeBaseJob = #"{"model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48, "fixture_faces": [{"kind": "cylindrical", "radius_mm": 2.5}], "gravity": {"direction": [0.0, 0.0, -1.0], "magnitude_mm_s2": 9810.0}, "ladder": [0.7, 0.5, 0.3], "margin_stop": 1.5, "simp": {"max_iterations": 30}, "output": {"report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant"}}"#

    /// ★★ LATTICE TYPES U1 (2026-10-01): does the linked core's JOB PARSER accept this topology
    /// id in BOTH blocks a run sends it in (`lattice.topology` and `grading.topology`)? A type is
    /// offered only when core can build it, certify it, AND run its job — today core's parser
    /// refuses every id but "octet" (job.cpp:1229-1231, 1735-1737), so a type core lights up
    /// without the parser is never offered with a job that dies. Two whole-job parses through
    /// core's own schema; octet is the control — if octet itself is refused the probe has broken,
    /// and it says so by refusing every id (never offering what it cannot confirm). Memoised.
    public static func jobSchemaAcceptsTopology(_ id: String) -> Bool {
        topologySchemaLock.lock(); defer { topologySchemaLock.unlock() }
        if let v = topologySchemaMemo[id] { return v }
        func accepts(_ t: String) -> Bool {
            var lattice = latticeProbeBaseJob
            lattice.removeLast()
            lattice += #", "lattice": {"topology": ""# + t + #"", "cell_mm": 3.0, "strut_radius_mm": 0.4}}"#
            let grading = latticeProbeBaseJob.replacingOccurrences(
                of: #""output":"#,
                with: #""grading": {"topology": ""# + t + #"", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0}, "output":"#)
            return jobSchemaError(Data(lattice.utf8)) == nil && jobSchemaError(Data(grading.utf8)) == nil
        }
        let v = accepts("octet") && accepts(id)
        topologySchemaMemo[id] = v
        return v
    }
    private static let topologySchemaLock = NSLock()
    nonisolated(unsafe) private static var topologySchemaMemo: [String: Bool] = [:]

    private static func latticeProbeJob(key: String) -> Data {
        var text = latticeProbeBaseJob
        text.removeLast()   // the closing brace
        text += #", "lattice": {"topology": "octet", "cell_mm": 3.0, "strut_radius_mm": 0.4, ""#
            + key + #"": true}}"#
        return Data(text.utf8)
    }

    /// ★ D1 (maintainer, 2026-09-03; names confirmed the same day): organic runs
    /// under BOTH intents, but core refuses an organic job under a Structural intent
    /// at runtime until its structural certification for organic lands. THE SIGNAL is
    /// core's own schema: the grading key `organic_structural_certification` with the
    /// value `"beam_network"` is accepted only once the instrument exists. The bridge's
    /// key probe sends `true`, so this is a WHOLE-JOB probe through `jobSchemaError`
    /// (the same route `latticeSchemaAccepts` uses) carrying the confirmed string. No
    /// new mechanism. FALSE ⇒ the app must not EMIT the job — the controls stay
    /// enabled, the run button carries the gate's message. Probed once per launch.
    public static let organicStructuralCertificationWired: Bool = {
        let text = latticeProbeBaseJob.replacingOccurrences(
            of: #""output":"#,
            with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0, "algorithm": "organic", "intent": "structural", "organic_structural_certification": "beam_network"}, "output":"#)
        return jobSchemaError(Data(text.utf8)) == nil
    }()
    /// ★ DOES THIS CORE'S SCHEMA TAKE `lattice.stepped_cells`? (core reply, 2026-09-18). It is
    /// accepted only alongside a stepped/doubled grading block, so the probe is a whole job.
    /// ★★ FIXED (maintainer, 2026-10-02, ruling 4): its document used to put lattice `cell_mm` +
    /// `strut_radius_mm` beside the grading block — a pair core refuses ("lattice "cell_mm" is not
    /// allowed with a "grading" block") — so it was false on EVERY core and the app had never sent
    /// a plan. It now probes the document a Default Grade job actually is. Whether a plan is SENT
    /// is a separate switch, `LatticeSteppedCellWire.defaultGradePlansEnabled` (off until core
    /// accepts every project's plan). Probed once per launch.
    public static let steppedCellsWired: Bool = {
        var text = latticeProbeBaseJob.replacingOccurrences(
            of: #""output":"#,
            with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0, "algorithm": "doubled"}, "output":"#)
        text.removeLast()
        text += #", "lattice": {"topology": "octet", "stepped_cells": [{"region_id": 1, "origin_mm": [0, 0, 0], "size_mm": 3.0}]}}"#
        return jobSchemaError(Data(text.utf8)) == nil
    }()
    /// ★ The beam-network certificate under Stepped: the GENERIC key
    /// `structural_certification` (core reply, 2026-09-18; the organic key stays an
    /// alias). Probed as a whole job the way the organic gate is.
    /// ★ THE FACE FRAME ON THE WIRE (core note 4, his yes of 2026-09-22): a face region
    /// may carry `frame_u` / `frame_w` — the in-plane axes its `outline_uv` (and the depth
    /// raster to come) are expressed in, as unit world vectors — so core uses them instead
    /// of its fitted convention and refuses on disagreement. Accepted only by a core that
    /// knows the keys; probed as a whole job. FALSE ⇒ the keys are not sent.
    public static let regionFrameAxesWired: Bool = {
        var text = latticeProbeBaseJob
        text.removeLast()
        text += #", "lattice": {"topology": "octet", "cell_mm": 3.0, "strut_radius_mm": 0.4, "regions": [{"role": "include", "kind": "face", "geometry": {"origin": [0, 0, 0], "normal": [0, 0, 1], "half_u_mm": 5, "half_w_mm": 5, "depth_mm": 4, "outline_uv": [[[-5, -5], [5, -5], [5, 5], [-5, 5]]], "frame_u": [0, -1, 0], "frame_w": [1, 0, 0]}}]}}"#
        return jobSchemaError(Data(text.utf8)) == nil
    }()
    /// ★ THE PLAN'S GRID ON THE WIRE (reviewer, 2026-10-08: "Send slot_origin_mm from the anchor
    /// search"). A face region may carry `slot_origin_mm`, the grid its stepped cells were packed
    /// on (core R1, job.cpp:1592-1611); core refuses one standing off the face plane. A WHOLE-JOB
    /// probe with its CONTROL: the same job without the key must pass, or the verdict is false.
    public static let regionSlotOriginWired: Bool = {
        guard jobSchemaError(regionSlotOriginProbeJob("")) == nil else { return false }   // the control
        return jobSchemaError(regionSlotOriginProbeJob(#", "slot_origin_mm": [1.5, -0.25, 0]"#)) == nil
    }()
    /// ★ K2 (#358 25c6a551): the slot origin is a grid PHASE — core accepts one standing off the
    /// face plane and measures depth from the region's own plane. Probed with an off-plane point;
    /// the CONTROL is the in-plane one, which must pass first. FALSE ⇒ the in-plane test stands.
    public static let regionSlotOriginIsPhase: Bool = {
        guard regionSlotOriginWired else { return false }
        return jobSchemaError(regionSlotOriginProbeJob(#", "slot_origin_mm": [1.5, -0.25, 2.0]"#)) == nil
    }()
    /// ★ K1 (#358 664f222c): a face region may carry `plan_base_cell_mm`, the slot size its plan's
    /// ladder was built on — REQUIRED on every planned region by a core that has it. Whole-job
    /// probe with its control (the same job without the key).
    public static let regionPlanBaseWired: Bool = {
        guard jobSchemaError(regionSlotOriginProbeJob("")) == nil else { return false }   // the control
        return jobSchemaError(regionSlotOriginProbeJob(#", "plan_base_cell_mm": 6.0"#)) == nil
    }()
    /// ★ E3 (LatticeTypes 4ace41f5): an include region may carry its own `grading` and `shape_grade_band_mm`, each falling
    /// back to the job's `grading.*`. Whole-job probe on a graded job with its control (the same job without the keys).
    public static let regionGradingWired: Bool = {
        func job(_ extra: String) -> Data {
            Data(latticeProbeBaseJob.replacingOccurrences(
                of: #""output":"#,
                with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0}, "lattice": {"topology": "octet", "regions": [{"role": "include", "kind": "face", "geometry": {"origin": [0, 0, 0], "normal": [0, 0, 1], "half_u_mm": 10, "half_w_mm": 10, "depth_mm": 5}"#
                    + extra + #"}]}, "output":"#).utf8)
        }
        guard jobSchemaError(job("")) == nil else { return false }   // the control
        return jobSchemaError(job(#", "grading": "stress_shape", "shape_grade_band_mm": 12"#)) == nil
    }()
    /// ★ B7 slice 2 (release (3), E2.4 per region): does the linked core take a region's own `outer_finish`? The same
    /// one-region probe job, with and without the key (565cc17c refuses it as an unknown key).
    public static let regionOuterFinishWired: Bool = {
        func job(_ extra: String) -> Data {
            Data(latticeProbeBaseJob.replacingOccurrences(
                of: #""output":"#,
                with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0}, "lattice": {"topology": "octet", "regions": [{"role": "include", "kind": "face", "geometry": {"origin": [0, 0, 0], "normal": [0, 0, 1], "half_u_mm": 10, "half_w_mm": 10, "depth_mm": 5}"#
                    + extra + #"}]}, "output":"#).utf8)
        }
        guard jobSchemaError(job("")) == nil else { return false }   // the control
        return jobSchemaError(job(#", "outer_finish": "none""#)) == nil
    }()
    /// ★ RELEASE (4) (LatticeTypes b8a2d3fb + 4d928a75, ruling 11-08 (1), (A)): does the linked core take a ZONE's own skin,
    /// `regions[].skin` "diagrid" (Skin) / "rim" (Rim) / "none"? Older cores refuse the whole job on the unknown key. The same
    /// one-region probe job, the key on the region, with "rim" (the newest of the three) as the question.
    public static let regionSkinWired: Bool = {
        func job(_ extra: String) -> Data {
            Data(latticeProbeBaseJob.replacingOccurrences(
                of: #""output":"#,
                with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0}, "lattice": {"topology": "octet", "regions": [{"role": "include", "kind": "face", "geometry": {"origin": [0, 0, 0], "normal": [0, 0, 1], "half_u_mm": 10, "half_w_mm": 10, "depth_mm": 5}"#
                    + extra + #"}]}, "output":"#).utf8)
        }
        guard jobSchemaError(job("")) == nil else { return false }   // the control
        return jobSchemaError(job(#", "skin": "rim""#)) == nil && jobSchemaError(job(#", "skin": "diagrid""#)) == nil
    }()
    /// ★ RELEASE (4) (LatticeTypes 4d928a75 + a38af0c6, ruling 11-08 (A)): does the linked core build a rim on a real part?
    /// The schema took "rim" long before the engine laid one, so the question is the region-level key 4d928a75 added with it
    /// (`regionSkinWired`): a core that takes a zone's "rim" lays the part's.
    public static var latticeRimOnPartWired: Bool { regionSkinWired }
    /// ★ B7 slice 2b (ruling 11-06 (1), core E2.4 5fe8e992): does the linked core take the PART's open finish,
    /// `lattice.outer_finish: "none"`? Before E2.4 core knew only shell / skin / shell+skin and refused it. The same
    /// one-region probe job, with the key on the lattice block.
    public static let latticeOpenFinishWired: Bool = {
        func job(_ extra: String) -> Data {
            Data(latticeProbeBaseJob.replacingOccurrences(
                of: #""output":"#,
                with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0}, "lattice": {"topology": "octet", "regions": [{"role": "include", "kind": "face", "geometry": {"origin": [0, 0, 0], "normal": [0, 0, 1], "half_u_mm": 10, "half_w_mm": 10, "depth_mm": 5}}]"#
                    + extra + #"}, "output":"#).utf8)
        }
        guard jobSchemaError(job("")) == nil else { return false }   // the control
        return jobSchemaError(job(#", "outer_finish": "none""#)) == nil
    }()
    /// The probe's document: one include face on z = 0, normal +z, with `extra` in its geometry.
    public static func regionSlotOriginProbeJob(_ extra: String) -> Data {
        var text = latticeProbeBaseJob
        text.removeLast()
        text += #", "lattice": {"topology": "octet", "cell_mm": 3.0, "strut_radius_mm": 0.4, "regions": [{"role": "include", "kind": "face", "geometry": {"origin": [0, 0, 0], "normal": [0, 0, 1], "half_u_mm": 5, "half_w_mm": 5, "depth_mm": 4"#
            + extra + #"}}]}}"#
        return Data(text.utf8)
    }
    /// ★ Whether the linked core is PR 358 or later — the branch that fixed the sample
    /// cube's collapse under repairs (6d6177c4). Probed by a key that branch added.
    public static let coreCarriesTheSampleRepairFix: Bool = gradingSchemaAccepts(key: "stepped_min_tile_mm")
    public static let steppedStructuralCertificationWired: Bool = {
        let text = latticeProbeBaseJob.replacingOccurrences(
            of: #""output":"#,
            with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0, "algorithm": "stepped", "intent": "structural", "structural_certification": "beam_network"}, "output":"#)
        return jobSchemaError(Data(text.utf8)) == nil
    }()
    /// The gate's own words, surfaced wherever an organic + Structural run would start.
    public static let organicStructuralGateMessage =
        "organic structural certification is not yet wired — core refuses an organic "
        + "lattice under a Structural intent today. Run it under Aesthetic, or wait for "
        + "the core task."

    /// ★ SYNTHETIC STRESS ON A LATTICE REGION (core contract 2026-09-05: per region
    /// `synthetic_stress` bool + `synthetic_foci` 1…5, organic + Aesthetic only). A
    /// WHOLE-JOB probe with its own CONTROL: the same job without the two keys must
    /// pass, or the verdict is "unreliable", never "wired". Probed once per launch.
    public static let organicSyntheticStressWired: Bool = {
        func job(_ extra: String) -> Data {
            let text = latticeProbeBaseJob.replacingOccurrences(
                of: #""output":"#,
                with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0, "algorithm": "organic", "intent": "aesthetic"}, "lattice": {"topology": "octet", "regions": [{"role": "include", "kind": "face", "geometry": {"origin": [0, 0, 0], "normal": [0, 0, 1], "half_u_mm": 10, "half_w_mm": 10, "depth_mm": 5}"#
                    + extra + #"}]}, "output":"#)
            return Data(text.utf8)
        }
        guard jobSchemaError(job("")) == nil else { return false }   // the control
        return jobSchemaError(job(#", "synthetic_stress": true, "synthetic_foci": 2"#)) == nil
    }()

    /// ★ THE ORGANIC CELL-SIZE PROBE (final contract 2026-09-05): does the linked
    /// core's schema accept `lattice.organic_probe_cells_mm` / `organic_probe_grades_mm`
    /// on an organic Aesthetic lattice-variant job? Whole-job probe with a control (the
    /// same job without the two keys must pass). FALSE ⇒ "Check sizes" is disabled with
    /// its reason and no organic approvals are shown.
    public static let organicProbeWired: Bool = {
        func job(_ extra: String) -> Data {
            let text = latticeProbeBaseJob.replacingOccurrences(
                of: #""output":"#,
                with: #""grading": {"topology": "octet", "min_extrudable_width_mm": 0.4, "cell_mm": 3.0, "algorithm": "organic", "intent": "aesthetic"}, "lattice": {"topology": "octet""#
                    + extra + #"}, "output":"#)
            return Data(text.utf8)
        }
        guard jobSchemaError(job("")) == nil else { return false }   // the control
        return jobSchemaError(job(#", "organic_probe_cells_mm": [3.5, 4.5], "organic_probe_grades_mm": [[3, 5]]"#)) == nil
    }()

    /// ★★ K3 (#358 f0d8bf27; the reviewer's ruling, 2026-10-11 00:35, item 2): on a PLAN job core prints the
    /// prism space the plan's cells leave SOLID — the companion is printed minus the plan's cells. K3 added no
    /// schema key; K4 (39db7c33, on top of it on #358's branch) added `lattice.emit_plan_laid`, so a core whose
    /// lattice schema takes that key carries K3. Whole-job probe with its control (`emit_stl`, a key every core
    /// here takes). FALSE ⇒ the preview draws uncovered prism space as it always has (air).
    public static let corePrintsWhatThePlanLeavesSolid: Bool = {
        guard latticeSchemaAccepts(key: "emit_stl") else { return false }   // the control
        return latticeSchemaAccepts(key: "emit_plan_laid")
    }()

    /// ★★ B6 → E2.2 (release (2), the reviewer's ruling 11-06 09:41Z): does the linked core take `lattice.whole_part`, Start
    /// from's "All lattice · − Lattice faces"? Whole-job probe with its control. FALSE ⇒ the job stays as today and Lattice
    /// Setup keeps its plain line.
    public static let latticeWholePartWired: Bool = {
        guard latticeSchemaAccepts(key: "emit_stl") else { return false }   // the control
        return latticeSchemaAccepts(key: "whole_part")
    }()

    /// ★★ B6 → E2.1: does the linked core take `lattice.scenarios`, the Topology panel's scenario switches? Core refuses the
    /// key on a job without load scenarios, so the probe is a LOADCASE job with two (which core refuses alongside the base
    /// job's self-weight keys — fixture_faces, gravity, ladder, margin_stop — so it has none); its control is the same job
    /// without the key.
    public static let latticeScenariosWired: Bool = { latticeScenariosProbe().wired }()

    /// The probe's two verdicts, for its own test: the control (the loadcase job without the key) must pass on every core.
    static func latticeScenariosProbe() -> (control: String?, wired: Bool) {
        func job(_ extra: String) -> Data {
            func scenario(_ name: String) -> String {
                #"{"name": ""# + name + #"", "groups": [{"force": [0, 0, -10], "face_ids": [1]}], "anchor_face_ids": [2]}"#
            }
            let text = #"{"model": "part.step", "material": "PLA", "mode": "minimize_plastic", "resolution": 48, "#
                + #""loads": {"anchor_face_ids": [2], "groups": [{"force": [0, 0, -10], "face_ids": [1]}], "scenarios": ["#
                + scenario("a") + ", " + scenario("b") + #"]}, "simp": {"max_iterations": 30}, "#
                + #""output": {"report": "report.json", "mesh_format": "3mf", "mesh_prefix": "variant"}, "#
                + #""lattice": {"topology": "octet", "cell_mm": 3.0, "strut_radius_mm": 0.4"# + extra + "}}"
            return Data(text.utf8)
        }
        let control = jobSchemaError(job(""))
        guard control == nil else { return (control, false) }
        return (nil, jobSchemaError(job(#", "scenarios": ["a"]"#)) == nil)
    }

    public static func latticeSchemaAccepts(key: String) -> Bool {
        // ★ STRICT: accepted ⇔ core's schema raises NO error on the base job carrying
        // the key. A test that merely asked "does the error name the key" passed a
        // nonsense key when the skeleton itself was refused for another reason.
        jobSchemaError(latticeProbeJob(key: key)) == nil
    }

    /// The raw schema verdict for a lattice key — for the probe's own controls.
    public static func latticeSchemaError(key: String) -> String? {
        jobSchemaError(latticeProbeJob(key: key))
    }

    public static var gradingSchemaProbeIsReliable: Bool {
        topoptbridge.grading_schema_probe_is_reliable()
    }

    /// Does the LINKED core's grading schema accept this `cell_mode` VALUE?
    /// `gradingSchemaAccepts(key:)` cannot answer it — "cell_mode" is an accepted
    /// key on every core since the cell-size sweep, while the value set has grown
    /// ("fit" arrived with PR 302) and an unknown value kills the whole job at
    /// validation exactly as an unknown key does.
    public static func gradingSchemaAcceptsCellMode(_ mode: String) -> Bool {
        topoptbridge.grading_schema_accepts_cell_mode(std.string(mode))
    }

    /// Core's OWN default stress-fraction ceiling for sub-floor retention — the
    /// number `grading.subfloor_stress_fraction` overrides. Read from core so the
    /// app can show it without authoring it, and so "the user moved it" is
    /// distinguishable from "the user left core's number alone" (the second omits
    /// the key entirely).
    public static var latticeSubfloorStressFractionDefault: Double {
        topoptbridge.lattice_subfloor_stress_fraction_default()
    }

    /// Load and validate a materials.json file (ARCHITECTURE §6). Materials are
    /// returned in the core's deterministic name-sorted order.
    public static func loadMaterials(path: String) throws -> [Material] {
        var err = topoptbridge.BridgeError()
        let raw = topoptbridge.load_materials(std.string(path), &err)
        try throwIfFailed(err)
        return raw.map {
            Material(name: String($0.name),
                     youngsModulusMPa: $0.youngs_modulus_mpa,
                     yieldStrengthMPa: $0.yield_strength_mpa,
                     densityGCm3: $0.density_g_cm3,
                     zKnockdown: $0.z_knockdown,
                     poisson: $0.poisson,
                     family: String($0.family))
        }
    }

    /// Import a STEP, STL or 3MF file into a face-carrying mesh.
    ///
    /// Handoff 134: one call for every format. The core dispatches by extension
    /// — a STEP gets its real B-rep faces, a mesh gets pseudo-faces from the
    /// dihedral segmenter — and both arrive with `faceIDs`, `faceCount` and
    /// `faceGeometry` populated, which is what makes tap selection, keep-clear,
    /// protect and optimize work identically on an STL.
    ///
    /// Throws on an unreadable/unparseable file OR on a mesh-quality refusal;
    /// call `inspectPart` for the structured reason behind a refusal.
    public static func importMesh(path: String,
                                  linearDeflectionMM: Double = 0) throws -> ImportedMesh {
        var err = topoptbridge.BridgeError()
        let raw = topoptbridge.import_part(std.string(path), linearDeflectionMM, &err)
        try throwIfFailed(err)
        let mesh = convert(raw)
        // Flexible (PR #362) H47 — gate: only a .step/.stp import that is NOT watertight (StepMeshRepair.swift).
        guard StepMeshRepair.needsRepair(path: path, mesh: mesh) else { return mesh }
        return StepMeshRepair.repaired(mesh, path: path, linearDeflectionMM: linearDeflectionMM)
    }

    /// ★ B7 (his iPad notes 11-08): the Lattice page's Sample — core's coupon for `topology` (`lattice_sample`), as triangles
    /// with core's receipt. `cellMM` / `beadMM` <= 0 take core's defaults (8 mm, 0.42 mm). Throws core's reason.
    public struct LatticeSampleBlock: @unchecked Sendable {
        public let mesh: ImportedMesh
        public let receiptJSON: String
        /// ★ his iPad notes 11-10 (img 6): the asked Grade ends were moved into the type's printable band.
        public var densityHeld = false
    }
    /// `rhoLo`/`rhoHi` (> 0): the coupon graded between the page's Grade ends, held inside the type's band.
    /// `cube`: core's chunk of cells instead (whole cells, ~40 mm, one density `rhoHi`).
    /// ★ E8 (his 11-18, the Organic samples): the bare sample body, no lattice — the 40 mm cube on its plate, or the coupon.
    public static func latticeSampleBody(cube: Bool) throws -> ImportedMesh {
        var err = topoptbridge.BridgeError()
        let m = topoptbridge.lattice_sample_body(cube, &err)
        try throwIfFailed(err)
        return convert(m)
    }

    public static func latticeSampleBlock(topology: String, cellMM: Double = 0, beadMM: Double = 0,
                                          rhoLo: Double = 0, rhoHi: Double = 0, cube: Bool = false) throws -> LatticeSampleBlock {
        var err = topoptbridge.BridgeError()
        let r = topoptbridge.lattice_sample(std.string(topology), cellMM, beadMM, rhoLo, rhoHi, cube, &err)
        try throwIfFailed(err)
        return LatticeSampleBlock(mesh: convert(r.mesh), receiptJSON: String(r.receipt_json), densityHeld: r.rho_held)
    }

    /// Inspect a part file without throwing on a mesh-quality refusal: the
    /// structured verdict behind the refusal sheet (handoff 134). Still throws
    /// if the file cannot be read or parsed at all — there is nothing to
    /// inspect in that case.
    public static func inspectPart(path: String) throws -> PartDiagnostics {
        var err = topoptbridge.BridgeError()
        let raw = topoptbridge.inspect_part(std.string(path), &err)
        try throwIfFailed(err)
        return PartDiagnostics(
            checked: raw.checked,
            acceptable: raw.acceptable,
            defects: raw.defects.compactMap { PartDiagnostics.Defect(rawValue: Int($0)) },
            defectText: raw.defect_text.map { String($0) },
            boundaryEdges: Int(raw.boundary_edges),
            nonManifoldEdges: Int(raw.non_manifold_edges),
            degenerateTriangles: Int(raw.degenerate_triangles),
            weldedVertices: Int(raw.welded_vertices),
            flippedTriangles: Int(raw.flipped_triangles),
            removedDuplicateTriangles: Int(raw.removed_duplicate_triangles),
            filledHoles: Int(raw.filled_holes),
            filledHoleTriangles: Int(raw.filled_hole_triangles),
            volume: raw.volume,
            bboxMin: SIMD3<Double>(raw.bbox_min.0, raw.bbox_min.1, raw.bbox_min.2),
            bboxMax: SIMD3<Double>(raw.bbox_max.0, raw.bbox_max.1, raw.bbox_max.2))
    }

    /// Apply a unit choice by writing a rescaled binary-STL working copy
    /// (handoff 134). STL carries no unit, so the app asks once and bakes the
    /// answer into the app-owned copy; every later stateless core call then
    /// re-reads a file that is already in millimetres, so no unit has to be
    /// threaded through the bridge, the job schema or persistence.
    public static func rescalePart(from inPath: String, to outPath: String,
                                   scale: Double) throws {
        var err = topoptbridge.BridgeError()
        topoptbridge.rescale_part(std.string(inPath), std.string(outPath), scale, &err)
        try throwIfFailed(err)
    }

    /// Export a mesh to an STL file (ROADMAP M6.1 secondary format; 3MF is M7.9).
    public static func exportSTL(mesh: ImportedMesh, to path: String) throws {
        var raw = topoptbridge.ImportedMesh()
        for v in mesh.vertices { raw.vertices.push_back(v) }
        for i in mesh.indices { raw.indices.push_back(i) }
        raw.vertex_count = Int32(mesh.vertexCount)
        raw.triangle_count = Int32(mesh.triangleCount)
        var err = topoptbridge.BridgeError()
        topoptbridge.export_stl(std.string(path), raw, &err)
        try throwIfFailed(err)
    }

    /// Voxelize the mesh at `path` (STL or STEP) at the given resolution.
    public static func voxelize(meshPath: String, resolution: Int) throws -> VoxelSummary {
        var err = topoptbridge.BridgeError()
        let s = topoptbridge.voxelize_mesh(std.string(meshPath), Int32(resolution), &err)
        try throwIfFailed(err)
        return VoxelSummary(nx: Int(s.nx), ny: Int(s.ny), nz: Int(s.nz),
                            spacing: s.spacing, solidVoxels: Int(s.solid_voxels))
    }

    /// Tag the voxels against B-rep face `faceID` of a STEP part as Fixture (or
    /// Load), returning the number tagged (ROADMAP M1.6 / M7.5).
    public static func tagStepFace(stepPath: String, faceID: Int,
                                   asFixture: Bool, resolution: Int) throws -> Int {
        var err = topoptbridge.BridgeError()
        let n = topoptbridge.tag_step_face(std.string(stepPath), Int32(faceID),
                                           asFixture, Int32(resolution), &err)
        try throwIfFailed(err)
        return Int(n)
    }

    /// Passive-region design mask value (ROADMAP M3.7), matching
    /// topopt::MaskValue: keep a region always full (`frozenSolid`) or always
    /// empty (`frozenVoid`), or leave it a free design variable (`active`).
    public enum MaskValue: Int32 {
        case active = 0
        case frozenSolid = 1
        case frozenVoid = 2
    }

    /// Mask the voxels within `depthVoxels` layers of B-rep face `faceID` of a
    /// STEP part as a passive region, returning the number masked (ROADMAP M3.7
    /// / M7.6-core D7). This freezes a load/anchor face as an N-voxel passive
    /// shell so the optimizer cannot remove the surface the boundary conditions
    /// sit on.
    public static func maskStepFace(stepPath: String, faceID: Int,
                                    mask: MaskValue, depthVoxels: Int,
                                    resolution: Int) throws -> Int {
        var err = topoptbridge.BridgeError()
        let n = topoptbridge.mask_step_face(std.string(stepPath), Int32(faceID),
                                            mask.rawValue, Int32(depthVoxels),
                                            Int32(resolution), &err)
        try throwIfFailed(err)
        return Int(n)
    }

    /// ★ LATTICE A JOB DOCUMENT, ON DEVICE (maintainer, 2026-08-17: "Can you
    /// please make it run on the iPad as well").
    ///
    /// Runs core's `lattice_variant_job` on the SAME job.json the LAN path
    /// builds — one document, two executors — and returns where it put the
    /// latticed mesh. Accepts `lattice_part` (lattice the imported part, no
    /// optimization) and `lattice_variant` (lattice a finished design).
    ///
    /// A lattice run has NO LADDER: a small fixed number of certification
    /// solves, which is why this is viable on device at all where an optimize
    /// ladder is not.
    public struct LatticeJobOutcome: Equatable, Sendable {
        public let meshPaths: [String]
        public let reportPath: String
        public let latticeReceiptPath: String
        public let latticedVoxels: Int
        public let achievedVolumeFraction: Double
        public let marginWorstCase: Double
        public let graded: Bool
        public let cellMM: Double
        public let rhoMinUsed: Double
        public let rhoMaxUsed: Double
        public let analysisSolves: Int
        public let wallSeconds: Double
    }

    public static func runLatticeJob(jobPath: String, jobDir: String,
                                     outDir: String, materialsPath: String,
                                     rulesPath: String) throws -> LatticeJobOutcome {
        var err = topoptbridge.BridgeError()
        let r = topoptbridge.run_lattice_job(std.string(jobPath), std.string(jobDir),
                                             std.string(outDir),
                                             std.string(materialsPath),
                                             std.string(rulesPath), &err)
        try throwIfFailed(err)
        return LatticeJobOutcome(
            meshPaths: Array(r.mesh_paths).map { String($0) },
            reportPath: String(r.report_path),
            latticeReceiptPath: String(r.lattice_receipt_path),
            latticedVoxels: Int(r.latticed_voxels),
            achievedVolumeFraction: r.achieved_volume_fraction,
            marginWorstCase: r.reproduced_margin_worst_case,
            graded: r.graded, cellMM: r.cell_size_mm,
            rhoMinUsed: r.rho_min_used, rhoMaxUsed: r.rho_max_used,
            analysisSolves: Int(r.analysis_solves),
            wallSeconds: r.wall_seconds)
    }

    /// ★ THE LATTICE RUN'S RESULT, AS THE ONE OUTCOME SHAPE THE APP ALREADY
    /// RENDERS (maintainer, 2026-08-17). A lattice job produces exactly ONE
    /// object, so this is a single-variant outcome — no ladder, no rungs.
    ///
    /// ★ EVERY NUMBER IS CORE'S OR THE MESH'S. The volume fraction, the margin
    /// and the cell are what `lattice_variant_job` returned; the triangles and
    /// the geometry are read back from the file it wrote. Nothing is estimated —
    /// a fabricated margin on a certification result would be the worst possible
    /// invention on this screen.
    public static func latticeOutcome(meshPath: String,
                                      result: LatticeJobOutcome)
        throws -> OptimizeOutcome {
        let mesh = try importMesh(path: meshPath)
        return latticeOutcome(result: result,
                              meshVertices: mesh.vertices, meshIndices: mesh.indices)
    }

    /// The outcome from vertices the CALLER already holds — split out so the
    /// on-device lattice runner can fall back to a raw soup parse when core's
    /// manifold importer refuses the lattice STL (see `latticeBridgeRunner`):
    /// that file is a deliberately union-less strut soup, and with two
    /// overlapping declared regions it carries duplicated sheets and T-junction
    /// edges no solid repair can disambiguate. The certification behind
    /// `result` already ran in core; the vertices here are only the picture.
    public static func latticeOutcome(result: LatticeJobOutcome,
                                      meshVertices: [Float],
                                      meshIndices: [Int32]) -> OptimizeOutcome {
        let v = OptimizeVariant(
            requestedVolumeFraction: result.achievedVolumeFraction,
            achievedVolumeFraction: result.achievedVolumeFraction,
            massGrams: 0,
            supportVolumeVoxels: 0,
            meshTriangleCount: meshIndices.count / 3,
            worstCaseMargin: result.marginWorstCase,
            // ★ ACCEPTED IS THE MARGIN'S OWN VERDICT, not a default. A lattice
            // job that ran to completion still has a certification behind it.
            accepted: result.marginWorstCase > 0,
            v3Passes: result.marginWorstCase > 0,
            meshVertices: meshVertices,
            meshIndices: meshIndices)
        return OptimizeOutcome(variants: [v], stoppedOnMargin: false,
                               cancelled: false,
                               acceptedCount: v.accepted ? 1 : 0,
                               computedRemotely: false)
    }

    /// ★ HOW MUCH MATERIAL EACH FACE HANDS THE LATTICE, before any run (task
    /// 2026-08-12 §0b). One voxelization for every face, at the caller's
    /// resolution; `depthsMM` is each face's OWN dragged depth. Returns the
    /// part-solid voxel count per face plus the grid spacing, so the caller turns
    /// counts into mm³ and grams without assuming a spacing.
    public static func faceSlabPreview(stepPath: String, faceIDs: [Int],
                                       depthsMM: [Double],
                                       resolution: Int)
        throws -> (voxels: [Int], spacingMM: Double) {
        var err = topoptbridge.BridgeError()
        var io = topoptbridge.FaceSlabPreview()
        for f in faceIDs { io.face_ids.push_back(Int32(f)) }
        for d in depthsMM { io.depths_mm.push_back(d) }
        _ = topoptbridge.face_slab_preview(std.string(stepPath), &io,
                                           Int32(resolution), &err)
        try throwIfFailed(err)
        return (Array(io.voxels).map { Int($0) }, io.spacing_mm)
    }

    /// Persist the face-overrides sidecar next to `modelPath` (handoff
    /// 2026-07-24). `dihedralDeg <= 0` and `coneDeg < 0` mean "leave the core
    /// default"; `paintFaces` is one triangle-index set per painted pseudo-face.
    /// An all-default/empty call DELETES the sidecar (a cleared paint state must
    /// not leave a stale file a re-import would resurrect). After this, every
    /// import of `modelPath` — the viewer, live tagging, the run — reproduces the
    /// tuned threshold and the painted faces.
    public static func writeFaceOverrides(modelPath: String,
                                          dihedralDeg: Double = 0,
                                          coneDeg: Double = -1,
                                          paintFaces: [[Int32]] = []) throws {
        var input = topoptbridge.FaceOverridesInput()
        input.dihedral_deg = dihedralDeg
        input.cone_deg = coneDeg
        for face in paintFaces {
            input.paint_sizes.push_back(Int32(face.count))
            for t in face { input.paint_indices.push_back(t) }
        }
        var err = topoptbridge.BridgeError()
        topoptbridge.write_face_overrides(std.string(modelPath), input, &err)
        try throwIfFailed(err)
    }

    // Non-capturing C trampolines reaching the boxed Swift closures via ctx.
    private static let progressTrampoline: topoptbridge.ProgressFn = { ctxPtr, rung, count, iter in
        guard let ctxPtr else { return }
        let b = Unmanaged<ProgressBox>.fromOpaque(ctxPtr).takeUnretainedValue()
        if !b.callback(Int(rung), Int(count), Int(iter)) { b.cancelFlag.pointee = true }
    }
    private static let variantTrampoline: topoptbridge.VariantFn = { ctxPtr, partialPtr in
        guard let ctxPtr, let partialPtr else { return }
        let b = Unmanaged<VariantBox>.fromOpaque(ctxPtr).takeUnretainedValue()
        b.callback(TopOptKit.convertOutcome(partialPtr.pointee))
    }

    /// Run a bridge optimize with optional progress + per-variant streaming,
    /// keeping the closure boxes alive across the (synchronous) call. `body`
    /// receives the C fn-ptrs + ctx to forward to the bridge.
    private static func withRunCallbacks<T>(
        progress: ((Int, Int, Int) -> Bool)?, onVariant: ((OptimizeOutcome) -> Void)?,
        cancelFlag: UnsafeMutablePointer<Bool>,
        _ body: (topoptbridge.ProgressFn?, UnsafeMutableRawPointer?,
                 topoptbridge.VariantFn?, UnsafeMutableRawPointer?) -> T
    ) -> T {
        let pBox = progress.map { ProgressBox($0, cancelFlag) }
        let vBox = onVariant.map { VariantBox($0) }
        let r = body(pBox == nil ? nil : progressTrampoline,
                     pBox.map { Unmanaged.passUnretained($0).toOpaque() },
                     vBox == nil ? nil : variantTrampoline,
                     vBox.map { Unmanaged.passUnretained($0).toOpaque() })
        withExtendedLifetime(pBox) {}
        withExtendedLifetime(vBox) {}
        return r
    }

    /// Run minimize_plastic (ROADMAP M5.3) with M7.0a progress + cancellation, and
    /// optional progressive-results streaming: `onVariant` fires once per accepted
    /// variant as it completes, with a one-variant partial outcome (variant + grid).
    /// `progress` returns `true` to continue or `false` to request cancellation.
    /// `calmWeight` / `calmLengthMM`: the Calm surface (release 27) — Manual's strength % / 100 and its bump size in mm
    /// (0 = the knot spacing); 0 / 0 is Off.
    public static func minimizePlastic(
        stlPath: String, material: String, materialsPath: String, rulesPath: String,
        resolution: Int, calmWeight: Double = 0, calmLengthMM: Double = 0,
        progress: ((_ rung: Int, _ rungCount: Int, _ iteration: Int) -> Bool)? = nil,
        onVariant: ((OptimizeOutcome) -> Void)? = nil
    ) throws -> OptimizeOutcome {
        let cancelFlag = UnsafeMutablePointer<Bool>.allocate(capacity: 1)
        cancelFlag.initialize(to: false)
        defer { cancelFlag.deinitialize(count: 1); cancelFlag.deallocate() }

        var err = topoptbridge.BridgeError()
        let raw = withRunCallbacks(progress: progress, onVariant: onVariant,
                                   cancelFlag: cancelFlag) { pFn, pCtx, vFn, vCtx in
            topoptbridge.run_minimize_plastic(
                std.string(stlPath), std.string(material), std.string(materialsPath),
                std.string(rulesPath), Int32(resolution), pFn, pCtx, cancelFlag,
                vFn, vCtx, calmWeight, calmLengthMM, &err)
        }
        try throwIfFailed(err)
        return convertOutcome(raw)
    }

    /// A user load group for `minimizePlasticLoadCase`: the B-rep faces it covers
    /// and the total force (newtons) applied over them (the M7.6 UI's direction ×
    /// weight). The force is spread as a distributed traction over the faces.
    /// ★ ONE REGION, as the bridge wants it (task 2026-08-14-face-regions §1).
    /// TopOptKit sits BELOW TopOptFlows, so this is a plain transport record the
    /// flows layer fills from its own `FaceRegion` — not a second model. The
    /// filter fields use the same "<= 0 / -1 means unset" convention the bridge
    /// POD does, so there is one convention end to end.
    public struct FaceRegionSpec: Equatable, Sendable {
        public let id: Int
        public let parentID: Int
        public let addFaces: [Int]
        public let removeFaces: [Int]
        /// (point, normal, strict) per half-space.
        public let cuts: [(point: SIMD3<Double>, normal: SIMD3<Double>, strict: Bool)]
        public let maxAreaMM2: Double
        public let minAreaMM2: Double
        public let minLargerNeighbours: Int
        public let largerRatio: Double
        /// -1 unset, 0 plane, 1 cylinder, 2 other.
        public let kindCode: Int
        public let cylinderRadiusMM: Double
        public let cylinderRadiusTolMM: Double
        public let filterMatchedAtAuthor: Int

        public init(id: Int, parentID: Int = -1, addFaces: [Int] = [],
                    removeFaces: [Int] = [],
                    cuts: [(point: SIMD3<Double>, normal: SIMD3<Double>, strict: Bool)] = [],
                    maxAreaMM2: Double = 0, minAreaMM2: Double = 0,
                    minLargerNeighbours: Int = 0, largerRatio: Double = 2,
                    kindCode: Int = -1, cylinderRadiusMM: Double = 0,
                    cylinderRadiusTolMM: Double = 0.05,
                    filterMatchedAtAuthor: Int = -1) {
            self.id = id
            self.parentID = parentID
            self.addFaces = addFaces
            self.removeFaces = removeFaces
            self.cuts = cuts
            self.maxAreaMM2 = maxAreaMM2
            self.minAreaMM2 = minAreaMM2
            self.minLargerNeighbours = minLargerNeighbours
            self.largerRatio = largerRatio
            self.kindCode = kindCode
            self.cylinderRadiusMM = cylinderRadiusMM
            self.cylinderRadiusTolMM = cylinderRadiusTolMM
            self.filterMatchedAtAuthor = filterMatchedAtAuthor
        }

        public static func == (a: FaceRegionSpec, b: FaceRegionSpec) -> Bool {
            a.id == b.id && a.parentID == b.parentID && a.addFaces == b.addFaces
                && a.removeFaces == b.removeFaces
                && a.cuts.count == b.cuts.count
                && zip(a.cuts, b.cuts).allSatisfy {
                    $0.point == $1.point && $0.normal == $1.normal && $0.strict == $1.strict
                }
                && a.maxAreaMM2 == b.maxAreaMM2 && a.minAreaMM2 == b.minAreaMM2
                && a.minLargerNeighbours == b.minLargerNeighbours
                && a.largerRatio == b.largerRatio && a.kindCode == b.kindCode
                && a.cylinderRadiusMM == b.cylinderRadiusMM
                && a.cylinderRadiusTolMM == b.cylinderRadiusTolMM
                && a.filterMatchedAtAuthor == b.filterMatchedAtAuthor
        }
    }

    public struct LoadGroupSpec: Equatable, Sendable {
        public let faceIDs: [Int]
        /// ★ REGION ids the group ALSO covers (task 2026-08-14-face-regions §3e).
        /// A union of 23 blend faces is ONE entry here instead of 23 in
        /// `faceIDs` — which is the whole point. Empty ⇒ the group emits exactly
        /// what it emitted before the region layer existed.
        public let regionIDs: [Int]
        public let force: SIMD3<Double>
        /// ★ Release 30, a load at a point (core's `loads.groups[i].point_offset_mm`, release 29): the force acts this far
        /// (mm, model frame) from the middle of the group's faces. nil = on the faces: the job carries no key, byte-identical.
        public let pointOffsetMM: SIMD3<Double>?
        public init(faceIDs: [Int], force: SIMD3<Double>, regionIDs: [Int] = [], pointOffsetMM: SIMD3<Double>? = nil) {
            self.faceIDs = faceIDs
            self.regionIDs = regionIDs
            self.force = force
            self.pointOffsetMM = pointOffsetMM
        }
    }

    /// Run minimize_plastic under the user's DECLARED load case (ARCHITECTURE §1
    /// mode (a)) — the app's tagged anchors/loads — instead of self-weight, so the
    /// reported margins/stresses reflect the forces the user set. `minimizePlastic`
    /// on → the material-reduction ladder; off → one conservative variant.
    /// STEP-only (needs OCCT face selection). Same M7.0a progress/cancel contract.
    /// - Parameter infillPercent: the M7.params user infill-density override (0–100),
    ///   or < 0 for "no override". Threaded to the core through
    ///   `BridgeLoadCase.infill_percent` for the M7.infill-margin ladder knockdown.
    /// Which keep-out volume a "Keep clear" clearance builds (handoff 100).
    public enum ClearanceKind: Int, Equatable, Sendable, Codable {
        case bolt = 0  // swept cylinder about a bore's axis
        case face = 1  // bounded slab in front of a planar face
    }

    /// A "Keep clear" clearance region for `minimizePlasticLoadCase`: a B-rep face
    /// id + kind + the editable clearance distances (mm). The app ships ONLY these;
    /// the bridge/core re-read the exact bore axis/radius or plane normal from the
    /// STEP. A distance left at 0 means "use the core's geometry-derived suggestion"
    /// (for a bolt that is the bore radius / diameter). Empty list → byte-identical.
    public struct ClearanceSpec: Equatable, Sendable {
        public let faceID: Int
        public let kind: ClearanceKind
        public let concentricMarginMM: Double
        public let axialClearanceMM: Double
        public let slabDepthMM: Double
        /// MANUAL (user-placed) primitive geometry (handoff group-editing). `nil`
        /// for an auto face (geometry re-read from the STEP via `faceID`);
        /// populated for a hand-placed primitive that has no B-rep face, so its
        /// axis/radius/normal/extent must travel to the core. When set, `faceID`
        /// is a sentinel (`-1`) and the same distance fields above still apply.
        public let manual: ManualGeometry?
        /// ★ E4 (j), ruling 2026-11-07 19:55: a Keep clear on a CUT PIECE names its face region (declared in the run's
        /// region layer) instead of a face; core clears in front of the piece only (its member faces' own Keep clear,
        /// clipped by its cuts). `faceID` is then `-1`. -1 = not a piece.
        public let regionID: Int
        public init(faceID: Int, kind: ClearanceKind, concentricMarginMM: Double = 0,
                    axialClearanceMM: Double = 0, slabDepthMM: Double = 0,
                    manual: ManualGeometry? = nil, regionID: Int = -1) {
            self.faceID = faceID
            self.kind = kind
            self.concentricMarginMM = concentricMarginMM
            self.axialClearanceMM = axialClearanceMM
            self.slabDepthMM = slabDepthMM
            self.manual = manual
            self.regionID = regionID
        }

        /// ★ E4 (j): a cut piece's Keep clear, by its region.
        public static func piece(regionID: Int, kind: ClearanceKind, concentricMarginMM: Double = 0,
                                 axialClearanceMM: Double = 0, slabDepthMM: Double = 0) -> ClearanceSpec {
            ClearanceSpec(faceID: -1, kind: kind, concentricMarginMM: concentricMarginMM,
                          axialClearanceMM: axialClearanceMM, slabDepthMM: slabDepthMM, regionID: regionID)
        }

        /// A hand-placed swept-cylinder (bolt) keep-out, geometry supplied inline.
        public static func manualBolt(
            axisPoint: SIMD3<Double>, axisDir: SIMD3<Double>, radiusMM: Double,
            halfLengthMM: Double, concentricMarginMM: Double = 0,
            axialClearanceMM: Double = 0
        ) -> ClearanceSpec {
            ClearanceSpec(faceID: -1, kind: .bolt,
                          concentricMarginMM: concentricMarginMM,
                          axialClearanceMM: axialClearanceMM,
                          manual: ManualGeometry(axisPoint: axisPoint, axisDir: axisDir,
                                                 radiusMM: radiusMM, halfLengthMM: halfLengthMM))
        }

        /// A hand-placed bounded-slab (face) keep-out, geometry supplied inline.
        public static func manualFace(
            origin: SIMD3<Double>, normal: SIMD3<Double>, halfUMM: Double,
            halfWMM: Double, slabDepthMM: Double = 0
        ) -> ClearanceSpec {
            ClearanceSpec(faceID: -1, kind: .face, slabDepthMM: slabDepthMM,
                          manual: ManualGeometry(origin: origin, normal: normal,
                                                 halfUMM: halfUMM, halfWMM: halfWMM))
        }
    }

    /// Manual (user-placed) primitive geometry — the values the user supplies
    /// because a hand-placed keep-out has no B-rep face to derive them from
    /// (handoff group-editing). The kind-appropriate half is read: bolt reads
    /// axisPoint/axisDir/radiusMM/halfLengthMM; face reads origin/normal/halfU/halfW.
    /// Same model/voxel frame + mm units as the geometry the core re-reads from the
    /// STEP, so a manual and an auto primitive of identical geometry produce an
    /// identical mask (BAR B2).
    public struct ManualGeometry: Equatable, Sendable {
        public var axisPoint: SIMD3<Double> = .zero
        public var axisDir: SIMD3<Double> = .zero
        public var radiusMM: Double = 0
        public var halfLengthMM: Double = 0
        public var origin: SIMD3<Double> = .zero
        public var normal: SIMD3<Double> = .zero
        public var halfUMM: Double = 0
        public var halfWMM: Double = 0
        public init(axisPoint: SIMD3<Double> = .zero, axisDir: SIMD3<Double> = .zero,
                    radiusMM: Double = 0, halfLengthMM: Double = 0,
                    origin: SIMD3<Double> = .zero, normal: SIMD3<Double> = .zero,
                    halfUMM: Double = 0, halfWMM: Double = 0) {
            self.axisPoint = axisPoint
            self.axisDir = axisDir
            self.radiusMM = radiusMM
            self.halfLengthMM = halfLengthMM
            self.origin = origin
            self.normal = normal
            self.halfUMM = halfUMM
            self.halfWMM = halfWMM
        }
    }

    /// A design box / keep-out box for `minimizePlasticLoadCase`: an axis-aligned
    /// volume in MODEL space (mm) — the same frame as the mesh and the load faces.
    /// `min` must be <= `max` componentwise (the caller enforces this).
    public struct DesignBoxSpec: Equatable, Sendable {
        public let min: SIMD3<Double>
        public let max: SIMD3<Double>
        public init(min: SIMD3<Double>, max: SIMD3<Double>) {
            self.min = min
            self.max = max
        }
    }

    /// The wall-loop count the on-device bridge load case carries to core for the
    /// width-aware knockdown, given the project's Print-Parameters wall-loop override.
    /// Isolated as ONE mapping (the identity `Int32(wallLoops)`) so the CLI/bridge
    /// parity test can assert the on-device serializer and the LAN `buildJobJSON` emit
    /// the SAME value for one project without importing the C++ POD. `minimizePlasticLoadCase`
    /// sets `BridgeLoadCase.wall_loops` from THIS, so the asserted value and the value
    /// the bridge actually sends can never drift — this is the bridge/CLI-divergence
    /// class knockdown_spec_for already fixed once (handoff 2026-07-27-post-merge-build-fix).
    public static func bridgeWallLoops(forOverride wallLoops: Int) -> Int32 {
        Int32(wallLoops)
    }

    /// The INNER / OUTER wall LINE WIDTHS (mm) the on-device bridge load case carries to
    /// core for the width-aware knockdown's wall-ring term t = outer + (loops-1)·inner
    /// (handoff line-width-plumbing). These are BEAD widths, not the nozzle diameter. A
    /// value <= 0 is the "unset" sentinel the bridge/CLI both leave at the core default
    /// (inner → 0.45 mm, outer → mirror inner). Isolated as ONE mapping each (a Double
    /// identity) so the CLI/bridge parity test can assert `buildJobJSON`'s `loads.*` and
    /// this serializer's `BridgeLoadCase.*` are the SAME value for one project —
    /// `minimizePlasticLoadCase` sets the POD from THESE, so the asserted value and the
    /// value the bridge sends can never drift (the divergence class the wall-loops parity
    /// test guards).
    public static func bridgeWallLineWidthMM(forOverride widthMM: Double) -> Double {
        widthMM
    }
    public static func bridgeWallLineWidthOuterMM(forOverride widthMM: Double) -> Double {
        widthMM
    }

    /// ★ THE REGION LAYER, ONE WRITER (2026-09-05). The optimize wrapper filled the
    /// load case's region arrays and the stage's SIM wrapper did not — so a load
    /// painted as a REGION reached the run but never the stage's solve, core threw
    /// "every declared load group contributed nothing", the sim failed silently, and
    /// the organic preview had no tensor (measured on the M2 stand: Group B, 4 regions,
    /// 0 faces). Both wrappers call this now; empty inputs leave the POD byte-identical.
    static func applyRegionLayer(_ lc: inout topoptbridge.BridgeLoadCase,
                                 faceRegions: [FaceRegionSpec], anchorRegionIDs: [Int]) {
        for r in faceRegions {
            lc.region_ids.push_back(Int32(r.id))
            lc.region_parent_ids.push_back(Int32(r.parentID))
            lc.region_add_sizes.push_back(Int32(r.addFaces.count))
            for f in r.addFaces { lc.region_add_faces.push_back(Int32(f)) }
            lc.region_remove_sizes.push_back(Int32(r.removeFaces.count))
            for f in r.removeFaces { lc.region_remove_faces.push_back(Int32(f)) }
            lc.region_cut_sizes.push_back(Int32(r.cuts.count))
            for c in r.cuts {
                for v in [c.point.x, c.point.y, c.point.z] { lc.region_cut_point_xyz.push_back(v) }
                for v in [c.normal.x, c.normal.y, c.normal.z] { lc.region_cut_normal_xyz.push_back(v) }
                lc.region_cut_strict.push_back(c.strict ? 1 : 0)
            }
            lc.region_filter_max_area_mm2.push_back(r.maxAreaMM2)
            lc.region_filter_min_area_mm2.push_back(r.minAreaMM2)
            lc.region_filter_min_larger_neighbours.push_back(Int32(r.minLargerNeighbours))
            lc.region_filter_larger_ratio.push_back(r.largerRatio)
            lc.region_filter_kind.push_back(Int32(r.kindCode))
            lc.region_filter_cyl_radius_mm.push_back(r.cylinderRadiusMM)
            lc.region_filter_cyl_tol_mm.push_back(r.cylinderRadiusTolMM)
            lc.region_filter_matched_at_author.push_back(Int32(r.filterMatchedAtAuthor))
        }
        for r in anchorRegionIDs { lc.anchor_region_ids.push_back(Int32(r)) }
    }

    public static func minimizePlasticLoadCase(
        stepPath: String, material: String, materialsPath: String, rulesPath: String,
        resolution: Int, anchorFaceIDs: [Int], loadGroups: [LoadGroupSpec],
        minimizePlastic: Bool, buildDirection: SIMD3<Double> = SIMD3(0, 0, 1),
        plateDirection: SIMD3<Double> = SIMD3(0, 0, 0),
        wantsOrientationRanking: Bool = false,
        infillPercent: Int = -1, wallLoops: Int = 0,
        wallLineWidthInnerMM: Double = -1, wallLineWidthOuterMM: Double = -1,
        designBox: DesignBoxSpec? = nil, keepOutBoxes: [DesignBoxSpec] = [],
        clearances: [ClearanceSpec] = [],
        faceProtections: [Int] = [], faceProtectionDepthMM: Double = -1,
        faceProtectionDepthsMM: [Double] = [],
        faceRegions: [FaceRegionSpec] = [],
        anchorRegionIDs: [Int] = [],
        faceProtectionRegionIDs: [Int] = [],
        faceProtectionRegionDepthsMM: [Double] = [],
        calmWeight: Double = 0, calmLengthMM: Double = 0,
        progress: ((_ rung: Int, _ rungCount: Int, _ iteration: Int) -> Bool)? = nil,
        onVariant: ((OptimizeOutcome) -> Void)? = nil
    ) throws -> OptimizeOutcome {
        var lc = topoptbridge.BridgeLoadCase()
        // ★ release 27: the Calm surface (0 / 0 = Off, the POD as before)
        lc.plsm_calm_weight = calmWeight
        lc.plsm_calm_length_mm = calmLengthMM
        for f in anchorFaceIDs { lc.anchor_face_ids.push_back(Int32(f)) }
        // ★ THE REGION LAYER reaches the ON-DEVICE run too (task
        // 2026-08-14-face-regions). Without this a user who unions and splits and
        // then taps Optimize locally would get a run that ignored every one of
        // them — the "green run that measures nothing" shape. Empty => the POD is
        // byte-identical to before.
        Self.applyRegionLayer(&lc, faceRegions: faceRegions, anchorRegionIDs: anchorRegionIDs)
        for r in faceProtectionRegionIDs { lc.face_protection_region_ids.push_back(Int32(r)) }
        for d in faceProtectionRegionDepthsMM { lc.face_protection_region_depths_mm.push_back(d) }
        // `load_group_region_sizes` is emitted ONLY when some group names a
        // region, so a pre-region load case ships the exact arrays it always did.
        let anyGroupRegions = loadGroups.contains { !$0.regionIDs.isEmpty }
        for g in loadGroups {
            for f in g.faceIDs { lc.load_face_ids.push_back(Int32(f)) }
            lc.load_group_sizes.push_back(Int32(g.faceIDs.count))
            if anyGroupRegions {
                for r in g.regionIDs { lc.load_region_ids.push_back(Int32(r)) }
                lc.load_group_region_sizes.push_back(Int32(g.regionIDs.count))
            }
            lc.load_forces.push_back(g.force.x)
            lc.load_forces.push_back(g.force.y)
            lc.load_forces.push_back(g.force.z)
        }
        // Handoff 100 — flatten the "Keep clear" clearances into the POD load case.
        // Handoff group-editing — a MANUAL primitive additionally ships its inline
        // geometry (stride-3 point arrays); an auto primitive leaves the manual
        // flag 0 and the geometry slots default (ignored core-side). All-auto =>
        // byte-identical POD to before (BAR B4).
        for c in clearances {
            lc.clearance_face_ids.push_back(Int32(c.faceID))
            lc.clearance_kinds.push_back(Int32(c.kind.rawValue))
            lc.clearance_margin_mm.push_back(c.concentricMarginMM)
            lc.clearance_axial_mm.push_back(c.axialClearanceMM)
            lc.clearance_slab_mm.push_back(c.slabDepthMM)
            let m = c.manual
            lc.clearance_manual.push_back(m == nil ? 0 : 1)
            let g = m ?? ManualGeometry()
            for v in [g.axisPoint.x, g.axisPoint.y, g.axisPoint.z] { lc.clearance_axis_point_xyz.push_back(v) }
            for v in [g.axisDir.x, g.axisDir.y, g.axisDir.z] { lc.clearance_axis_dir_xyz.push_back(v) }
            lc.clearance_radius_mm.push_back(g.radiusMM)
            lc.clearance_half_len_mm.push_back(g.halfLengthMM)
            for v in [g.origin.x, g.origin.y, g.origin.z] { lc.clearance_origin_xyz.push_back(v) }
            for v in [g.normal.x, g.normal.y, g.normal.z] { lc.clearance_normal_xyz.push_back(v) }
            lc.clearance_half_u_mm.push_back(g.halfUMM)
            lc.clearance_half_w_mm.push_back(g.halfWMM)
        }
        // ★ E4 (j): a Keep clear on a cut piece names its region. Emitted only when one does, so a load case with no
        // piece Keep clear ships the POD it always did.
        if clearances.contains(where: { $0.regionID >= 0 }) {
            for c in clearances { lc.clearance_region_ids.push_back(Int32(c.regionID)) }
        }
        // Handoff 124 — flatten the Face protections (preserve-skin) into the POD
        // load case: the raw face ids + the ONE global depth (mm). A depth <= 0
        // means "use the core default". Empty list → byte-identical.
        for f in faceProtections { lc.face_protection_face_ids.push_back(Int32(f)) }
        lc.face_protection_depth_mm = faceProtectionDepthMM
        // ★ PER-FACE depths (task 2026-08-12 §0a): the depth the user dragged for
        // a face that is both protected and latticed. Empty => the global depth
        // governs every protection, exactly as before.
        for d in faceProtectionDepthsMM { lc.face_protection_depths_mm.push_back(d) }
        lc.minimize_plastic = minimizePlastic
        lc.build_dir_x = buildDirection.x
        lc.build_dir_y = buildDirection.y
        lc.build_dir_z = buildDirection.z
        // The build-plate normal as its OWN input (handoff 2026-08-01-build-
        // direction-separation). ZERO => nothing declared => the core's documented
        // gravity fallback => byte-identical to before this field existed.
        lc.plate_dir_x = plateDirection.x
        lc.plate_dir_y = plateDirection.y
        lc.plate_dir_z = plateDirection.z
        lc.build_orientation_report = wantsOrientationRanking
        lc.infill_percent = Int32(infillPercent)
        // Width-aware knockdown wall metadata (handoff 2026-07-27-wall-loops-plumbing +
        // line-width-plumbing). The user's wall-loop count and inner/outer line widths,
        // via the SAME mappings the CLI/bridge parity test asserts against. Consumed only
        // when the width-aware gate is armed, so this is byte-identical to the pre-plumbing
        // run today. A negative width is the "unset" sentinel the bridge leaves at the core
        // default (inner 0.45 mm, outer mirrors inner).
        lc.wall_loops = bridgeWallLoops(forOverride: wallLoops)
        lc.wall_line_width_mm = bridgeWallLineWidthMM(forOverride: wallLineWidthInnerMM)
        lc.wall_line_width_outer_mm =
            bridgeWallLineWidthOuterMM(forOverride: wallLineWidthOuterMM)

        // M7.dom-app: the optional design-domain expansion. Unset → has_design_box
        // stays false and the run is byte-identical to a no-box run (default off).
        if let box = designBox {
            lc.has_design_box = true
            lc.design_box_min_x = box.min.x
            lc.design_box_min_y = box.min.y
            lc.design_box_min_z = box.min.z
            lc.design_box_max_x = box.max.x
            lc.design_box_max_y = box.max.y
            lc.design_box_max_z = box.max.z
            for ko in keepOutBoxes {
                lc.keep_out_min.push_back(ko.min.x)
                lc.keep_out_min.push_back(ko.min.y)
                lc.keep_out_min.push_back(ko.min.z)
                lc.keep_out_max.push_back(ko.max.x)
                lc.keep_out_max.push_back(ko.max.y)
                lc.keep_out_max.push_back(ko.max.z)
            }
        }

        let cancelFlag = UnsafeMutablePointer<Bool>.allocate(capacity: 1)
        cancelFlag.initialize(to: false)
        defer { cancelFlag.deinitialize(count: 1); cancelFlag.deallocate() }

        var err = topoptbridge.BridgeError()
        let raw = withRunCallbacks(progress: progress, onVariant: onVariant,
                                   cancelFlag: cancelFlag) { pFn, pCtx, vFn, vCtx in
            topoptbridge.run_minimize_plastic_loadcase(
                std.string(stepPath), std.string(material), std.string(materialsPath),
                std.string(rulesPath), Int32(resolution), lc, pFn, pCtx, cancelFlag,
                vFn, vCtx, &err)
        }
        try throwIfFailed(err)
        return convertOutcome(raw)
    }

    /// Rebuild the per-variant playback keyframe meshes from the bridge's flattened
    /// scalar vectors (one KeyframeMesh per captured frame, in order).
    private static func reconstructKeyframes(_ v: topoptbridge.OptimizeVariant) -> [KeyframeMesh] {
        let kv = Array(v.keyframe_vertices)
        let kvc = Array(v.keyframe_vertex_counts)
        let ki = Array(v.keyframe_indices)
        let kic = Array(v.keyframe_index_counts)
        var out: [KeyframeMesh] = []
        out.reserveCapacity(kvc.count)
        var vOff = 0, iOff = 0
        for f in 0..<kvc.count {
            let vc = Int(kvc[f])
            let ic = f < kic.count ? Int(kic[f]) : 0
            let vLo = vOff * 3, vHi = (vOff + vc) * 3
            let verts = (vLo <= vHi && vHi <= kv.count) ? Array(kv[vLo..<vHi]) : []
            let inds = (iOff <= iOff + ic && iOff + ic <= ki.count) ? Array(ki[iOff..<(iOff + ic)]) : []
            out.append(KeyframeMesh(vertices: verts, indices: inds))
            vOff += vc; iOff += ic
        }
        return out
    }

    /// ★ LOAD SCENARIOS: the bridge's flattened per-scenario fields back into one set per scenario (an on-device run, the
    /// counterpart of RemoteScenarioFields for a worker run). Empty when the slices do not add up.
    private static func scenarioFields(_ v: topoptbridge.OptimizeVariant) -> [ScenarioFieldSet] {
        let names = v.scenario_names.map { String($0) }
        let vm = Array(v.scenario_von_mises), disp = Array(v.scenario_displacement)
        let nv = v.von_mises_field.size(), nd = v.displacement_field.size()
        guard !names.isEmpty, nv > 0, nd > 0, vm.count == names.count * nv, disp.count == names.count * nd else { return [] }
        return names.indices.map { k in
            ScenarioFieldSet(name: names[k], vonMises: Array(vm[(k * nv)..<((k + 1) * nv)]),
                             displacement: Array(disp[(k * nd)..<((k + 1) * nd)]))
        }
    }

    /// Map the bridge's OptimizeResult to the Swift outcome (shared by both run
    /// entry points — mirrors the C++ `to_optimize_result` helper).
    private static func convertOutcome(_ raw: topoptbridge.OptimizeResult) -> OptimizeOutcome {
        var variants: [OptimizeVariant] = []
        for v in raw.variants {
            defer { variants[variants.count - 1].scenarioFields = scenarioFields(v) }   // ★ each load scenario's own views
            variants.append(OptimizeVariant(
                requestedVolumeFraction: v.requested_volume_fraction,
                achievedVolumeFraction: v.achieved_volume_fraction,
                printedFraction: v.printed_fraction,
                massGrams: v.mass_grams,
                supportVolumeVoxels: Int(v.support_volume_voxels),
                meshTriangleCount: Int(v.mesh_triangle_count),
                worstCaseMargin: v.worst_case_margin,
                accepted: v.accepted,
                v3Passes: v.v3_passes,
                minFeatureViolations: Int(v.min_feature_violations),
                minFeatureWarning: String(v.min_feature_warning),
                orientation: SIMD3<Double>(v.orientation_x, v.orientation_y, v.orientation_z),
                maxStressMPa: v.max_stress_mpa,
                maxInterlayerTensionMPa: v.max_interlayer_tension_mpa,
                inPlaneMargin: v.in_plane_margin,
                interlayerMargin: v.interlayer_margin,
                meshVertices: Array(v.mesh_vertices),
                meshIndices: Array(v.mesh_indices),
                vonMisesField: Array(v.von_mises_field),
                displacementField: Array(v.displacement_field),
                stressTensorField: Array(v.stress_tensor_field),
                keyframeMeshes: reconstructKeyframes(v),
                // WHY this rung gated as it did — the core's own diagnosis object
                // (handoff 2026-08-02-gate-diagnosis-recommendations). nil when the
                // run did not arm it, which is every pre-diagnosis run.
                diagnosis: GateDiagnosis.decode(json: String(v.diagnosis_json)),
                // WHERE THIS RUNG'S PLASTIC IS (task 2026-08-03-growth-ladder).
                // nil on a reduction run — the core never measured it, and a
                // zeroed struct would read as "nothing was added" rather than
                // "this was never asked".
                addedMaterial: v.added_material_evaluated
                    ? AddedMaterial(
                        printedVoxels: Int(v.added_printed_voxels),
                        insidePart: Int(v.added_inside_part),
                        outsidePart: Int(v.added_outside_part),
                        partSolidVoxels: Int(v.added_part_solid_voxels),
                        outsideFraction: v.added_outside_fraction,
                        outsideVolumeMM3: v.added_outside_volume_mm3,
                        netAddedVolumeMM3: v.added_net_volume_mm3,
                        outsideMassGrams: v.added_outside_mass_grams,
                        netAddedMassGrams: v.added_net_mass_grams,
                        targetSaturated: v.growth_target_saturated)
                    : nil))
        }
        // Handoff 100 — the clearance diagnostics (parallel arrays), for honest results.
        let cFaces = Array(raw.clearance_face_ids)
        let cKinds = Array(raw.clearance_kinds)
        let cFrozen = Array(raw.clearance_voxels_frozen)
        let cInGrid = Array(raw.clearance_in_grid)
        let cRegions = Array(raw.clearance_region_ids)   // ★ E4 (j): a cut piece's row names its region
        var applied: [AppliedClearance] = []
        for i in 0..<cFaces.count {
            applied.append(AppliedClearance(
                faceID: Int(cFaces[i]),
                kind: (i < cKinds.count && cKinds[i] == 1) ? .face : .bolt,
                voxelsFrozen: i < cFrozen.count ? Int(cFrozen[i]) : 0,
                inGrid: i < cInGrid.count ? cInGrid[i] != 0 : false,
                regionID: i < cRegions.count ? Int(cRegions[i]) : -1))
        }
        // Handoff 124 — the Face-protection diagnostics (parallel arrays), for honest results.
        let pFaces = Array(raw.protection_face_ids)
        let pFrozen = Array(raw.protection_voxels_frozen)
        let pDepth = Array(raw.protection_depth_voxels)
        let pThin = Array(raw.protection_thinner)
        var protections: [AppliedFaceProtection] = []
        for i in 0..<pFaces.count {
            protections.append(AppliedFaceProtection(
                faceID: Int(pFaces[i]),
                voxelsFrozen: i < pFrozen.count ? Int(pFrozen[i]) : 0,
                depthVoxels: i < pDepth.count ? Int(pDepth[i]) : 0,
                thinnerThanDepth: i < pThin.count ? pThin[i] != 0 : false))
        }
        return OptimizeOutcome(variants: variants,
                               stoppedOnMargin: raw.stopped_on_margin,
                               cancelled: raw.cancelled,
                               acceptedCount: Int(raw.accepted_count),
                               voxelVolumeMM3: raw.voxel_volume_mm3,
                               gridNx: Int(raw.grid_nx), gridNy: Int(raw.grid_ny),
                               gridNz: Int(raw.grid_nz),
                               gridOrigin: SIMD3<Double>(raw.grid_origin_x, raw.grid_origin_y, raw.grid_origin_z),
                               spacing: raw.spacing,
                               appliedClearances: applied,
                               appliedFaceProtections: protections,
                               // The build-orientation receipt the core emitted for
                               // the recommended rung (handoff 2026-08-01-build-
                               // direction-separation). Empty string => the ranking
                               // was not armed => nil, and nothing changes.
                               buildOrientationJSON: {
                                   let s = String(raw.build_orientation_json)
                                   return s.isEmpty ? nil : Data(s.utf8)
                               }(),
                               // WHICH LADDER RAN (task 2026-08-03-growth-ladder) —
                               // the core's own flag, so the results screen names
                               // the mode instead of inferring it.
                               growthLadder: raw.growth_ladder)
    }

    /// The M7.1 smoke summary shared by the app's smoke screen and the tests.
    public static func smoke(materialsPath: String, meshPath: String) throws -> SmokeResult {
        let r = topoptbridge.bridge_smoke(std.string(materialsPath), std.string(meshPath))
        if !r.ok { throw TopOptError(message: String(r.message)) }
        return SmokeResult(materialCount: Int(r.material_count),
                           triangleCount: Int(r.triangle_count),
                           watertight: r.watertight)
    }

    // MARK: - internals

    private static func convert(_ raw: topoptbridge.ImportedMesh) -> ImportedMesh {
        ImportedMesh(vertices: Array(raw.vertices),
                     indices: Array(raw.indices),
                     faceIDs: Array(raw.face_ids),
                     vertexCount: Int(raw.vertex_count),
                     triangleCount: Int(raw.triangle_count),
                     faceCount: Int(raw.face_count),
                     watertight: raw.watertight,
                     faceGeometry: convertFaceGeometry(raw),
                     pseudoFaces: raw.pseudo_faces)
    }

    /// Rebuild the per-face geometry (keep-clear v2) from the bridge's flat arrays
    /// (kinds size faceCount, vec3 fields 3×faceCount). Empty for STL. Defensive on
    /// length so a short/absent array degrades to `.other` rather than crashing.
    private static func convertFaceGeometry(_ raw: topoptbridge.ImportedMesh) -> [StepFaceGeometry] {
        let count = Int(raw.face_count)
        guard count > 0, raw.face_kinds.count == count else { return [] }
        let kinds = Array(raw.face_kinds)
        let radius = Array(raw.face_cyl_radius)
        let axisPt = Array(raw.face_axis_point)
        let axisDr = Array(raw.face_axis_dir)
        let planeN = Array(raw.face_plane_normal)
        let planeO = Array(raw.face_plane_origin)
        func vec3(_ a: [Double], _ f: Int) -> SIMD3<Double> {
            let b = f * 3
            guard b + 2 < a.count else { return .zero }
            return SIMD3<Double>(a[b], a[b + 1], a[b + 2])
        }
        var out: [StepFaceGeometry] = []
        out.reserveCapacity(count)
        for f in 0..<count {
            let kind = StepFaceGeometry.Kind(rawValue: Int(kinds[f])) ?? .other
            out.append(StepFaceGeometry(
                kind: kind,
                cylinderRadiusMM: f < radius.count ? radius[f] : 0,
                axisPoint: vec3(axisPt, f), axisDir: vec3(axisDr, f),
                planeNormal: vec3(planeN, f), planeOrigin: vec3(planeO, f)))
        }
        return out
    }

    private static func throwIfFailed(_ err: topoptbridge.BridgeError) throws {
        if !err.ok { throw TopOptError(message: String(err.message)) }
    }
}

/// ★ CORE'S DYADIC CELL PLAN, as the preview needs it: a level per BASE CELL on
/// core's own base grid. `cell(L) = baseCellMM * 2^L`, and every level-L cell sits
/// on an ALIGNED 2^L block of this grid — which is the whole reason coarse and fine
/// cells meet at shared nodes instead of leaving floating strut ends. A caller that
/// re-derives the grid instead of taking `origin`/`baseCellMM` from here breaks that
/// alignment and the ladder stops meaning anything.
public struct LatticeCellSizePlan: Equatable, Sendable {
    public let nx: Int, ny: Int, nz: Int
    public let origin: SIMD3<Double>
    public let baseCellMM: Double
    public let maxLevel: Int
    /// Base-cell indexed, x fastest. -1 ⇒ not latticed (the per-cell L4 fallback:
    /// nothing on the ladder is both printable and homogenizable there, so the run
    /// leaves it SOLID).
    public let level: [Int8]
    /// Why a base cell got no level, base-cell indexed: 0 latticed or not a
    /// candidate · 1 MEMBER TOO THIN · 2 STRUT UNPRINTABLE. The two have opposite
    /// remedies, and only the first is one sub-floor retention may overrule —
    /// printability is a fact about the printer, not about load.
    public let rejectReason: [Int8]

    public var count: Int { nx * ny * nz }
    public func index(_ i: Int, _ j: Int, _ k: Int) -> Int { (k * ny + j) * nx + i }
    /// The cell size (mm) at a level; 0 for "not latticed".
    public func cellMM(atLevel L: Int8) -> Double {
        L < 0 ? 0 : baseCellMM * pow(2, Double(L))
    }
}


extension TopOptKit {
    /// ★ CORE'S SUB-FLOOR RETENTION CEILING. A region may keep lattice below the
    /// cells-per-member floor only if its MEASURED peak stress is at or under this
    /// fraction of the part's peak. Read from core; the app never states it.
    public static func latticeSubfloorRetentionStressFraction() -> Double {
        topoptbridge.lattice_subfloor_retention_fraction()
    }
}
