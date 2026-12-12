// ResultsModel.swift — the M7.8 results-screen logic, factored out of the SwiftUI
// view so it is verified headlessly (the M7 /app/ standard: tested logic here,
// device-QA pixels in ResultsScreen). It turns a finished `OptimizeOutcome` into
// the design's results presentation: the savings tabs, the recommended-orientation
// copy, the "Layer shear" readout, and the stress-overlay color ramp + shared
// scale. Matches the RESULTS section of docs/design/TopOpt.dc.html.
//
// Per DECISIONS.md 2026-07-11 (M7.8), print time is OMITTED in v1 — the design's
// orientation sheet shows Print time + Layer shear, but v1 keeps only Layer shear.
// The Metal rendering of the variant mesh / stress vertex-coloring / threshold
// morph is a separate follow-up; this file drives the chrome + the scrub state.

import Foundation
import simd
import TopOptKit
import TopOptDesign

/// Layer-shear risk for a variant's chosen orientation, classified from the
/// interlayer stress margin (safety factor: knocked-down yield ÷ max layer-plane
/// tension; larger is safer). The thresholds are a presentation heuristic (not a
/// physics gate — the physics gate is the accepted/rejected margin at 1.5×), so
/// they are named + tested here and may be tuned without touching the core.
public enum LayerShear: Equatable, Sendable {
    case low, moderate, high
    /// NOT CLASSIFIED, because the object in question has no interlayer margin to
    /// classify (task 2026-08-07-lattice-variants-on-screen). A latticed variant's
    /// composite certification reports ONE worst case rather than the in-plane /
    /// interlayer split this classification reads, so inheriting the solid rung's
    /// classification would put a claim about the solid on the latticed object.
    /// Renders as "n/a", never as "Low".
    case unknown

    /// Design label ("Low ✓" renders the ✓ + green tint in the view when `isLow`).
    public var label: String {
        switch self {
        case .low: return "Low"
        case .moderate: return "Moderate"
        case .high: return "High"
        case .unknown: return "n/a"
        }
    }
    /// Whether interlayer failure is a low concern (the green, checkmarked state).
    public var isLow: Bool { self == .low }

    /// ★ #362 (12-11): an interlayer margin as a core report states it. Core writes the key always and null only for a margin
    /// that is not finite — infinite, when no tension crosses the layers (core/src/settings/report.cpp:31 and :635; the print
    /// file's top-level `margin_interlayer`, core/src/cli/run_job.cpp:12959 and :13835) — so a PRESENT null reads infinite
    /// (stated: layers won't split) and a MISSING key reads 0 (unstated).
    public static func statedMargin(_ d: [String: Any]?, key: String) -> Double {
        guard let v = d?[key] else { return 0 }
        if v is NSNull { return .infinity }
        return (v as? NSNumber)?.doubleValue ?? 0
    }

    /// Classify from the interlayer margin. A non-finite margin means the layer
    /// planes carry ~no tension (unbounded safety) → Low.
    public static func classify(interlayerMargin m: Double) -> LayerShear {
        if !m.isFinite || m >= 2.0 { return .low }
        if m >= 1.25 { return .moderate }
        return .high
    }
}

/// A grid-indexed scalar field (the variant's per-voxel von Mises stress, MPa)
/// with the grid geometry needed to sample it at a mesh vertex. The index layout
/// matches the core `VoxelGrid::index` = (k*ny + j)*nx + i.
public struct StressField: Sendable {
    public let nx: Int
    public let ny: Int
    public let nz: Int
    public let origin: SIMD3<Float>   // grid minimum corner (world mm)
    public let spacing: Float         // voxel edge length (mm)
    public let values: [Float]        // size nx*ny*nz, MPa (may be empty)

    public init(nx: Int, ny: Int, nz: Int, origin: SIMD3<Float>, spacing: Float, values: [Float]) {
        self.nx = nx; self.ny = ny; self.nz = nz
        self.origin = origin; self.spacing = spacing; self.values = values
    }

    public var isEmpty: Bool { values.isEmpty || spacing <= 0 || nx <= 0 || ny <= 0 || nz <= 0 }

    /// Nearest-voxel value at world position `p` (0 when empty; indices clamp into
    /// range so a vertex exactly on the max face still reads the boundary voxel).
    public func value(at p: SIMD3<Float>) -> Float {
        guard !isEmpty else { return 0 }
        let i = clamp(Int(((p.x - origin.x) / spacing).rounded(.down)), nx)
        let j = clamp(Int(((p.y - origin.y) / spacing).rounded(.down)), ny)
        let k = clamp(Int(((p.z - origin.z) / spacing).rounded(.down)), nz)
        let idx = (k * ny + j) * nx + i
        return idx >= 0 && idx < values.count ? values[idx] : 0
    }

    private func clamp(_ v: Int, _ n: Int) -> Int { min(max(v, 0), n - 1) }

    /// The single highest-stress voxel (M7.viz.2 hot-spot callout): its value (MPa),
    /// the flat field index (argmax), and the world position of that voxel's center —
    /// the anchor the marker frames. Nil when the field is empty or carries no stress
    /// (all zero → nothing to call out). Ties resolve to the lowest index (stable).
    public func peak() -> (valueMPa: Float, index: Int, position: SIMD3<Float>)? {
        guard !isEmpty else { return nil }
        var bestIdx = -1
        var best: Float = 0
        for idx in values.indices where values[idx] > best {
            best = values[idx]; bestIdx = idx
        }
        guard bestIdx >= 0 else { return nil }   // every value <= 0 → no hot spot
        // Invert index = (k*ny + j)*nx + i. plane = nx*ny, so k = idx/plane,
        // rem = idx%plane, j = rem/nx, i = rem%nx.
        let plane = nx * ny
        let k = bestIdx / plane
        let rem = bestIdx % plane
        let j = rem / nx
        let i = rem % nx
        let center = origin + SIMD3<Float>(Float(i) + 0.5, Float(j) + 0.5, Float(k) + 0.5) * spacing
        return (best, bestIdx, center)
    }
}

/// A grid-indexed per-voxel Cauchy stress TENSOR field (MPa), the companion of
/// `StressField` (the von Mises SCALAR) that M7.viz.5's load→anchor flow integrates
/// as a flux field `F(x) = σ(x)·d̂`. Values are flattened six-per-voxel in the core's
/// Voigt order `[σxx, σyy, σzz, τxy, τyz, τzx]` with TRUE shear (τ, not doubled) — the
/// exact convention `OptimizeVariant.stressTensorField` carries — so voxel `idx`
/// occupies `values[6*idx .. 6*idx+5]`. The index layout matches the core
/// `VoxelGrid::index` = (k*ny + j)*nx + i, identical to `StressField`.
public struct StressTensorField: Sendable {
    public let nx: Int
    public let ny: Int
    public let nz: Int
    public let origin: SIMD3<Float>   // grid minimum corner (world mm)
    public let spacing: Float         // voxel edge length (mm)
    public let values: [Float]        // size 6*nx*ny*nz, MPa Voigt [xx,yy,zz,xy,yz,zx]

    public init(nx: Int, ny: Int, nz: Int, origin: SIMD3<Float>, spacing: Float, values: [Float]) {
        self.nx = nx; self.ny = ny; self.nz = nz
        self.origin = origin; self.spacing = spacing; self.values = values
    }

    public var isEmpty: Bool {
        values.isEmpty || spacing <= 0 || nx <= 0 || ny <= 0 || nz <= 0
            || values.count < 6 * nx * ny * nz
    }

    /// The six Voigt components `(xx, yy, zz, xy, yz, zx)` at the nearest voxel to world
    /// position `p` (all zero when empty; indices clamp into range, matching
    /// `StressField.value(at:)`). This is the raw storage read, before assembling the
    /// symmetric 3×3 — exposed so von Mises can be reconstructed component-wise.
    public func components(at p: SIMD3<Float>) -> (xx: Float, yy: Float, zz: Float,
                                                   xy: Float, yz: Float, zx: Float) {
        guard !isEmpty else { return (0, 0, 0, 0, 0, 0) }
        let i = clamp(Int(((p.x - origin.x) / spacing).rounded(.down)), nx)
        let j = clamp(Int(((p.y - origin.y) / spacing).rounded(.down)), ny)
        let k = clamp(Int(((p.z - origin.z) / spacing).rounded(.down)), nz)
        let base = 6 * ((k * ny + j) * nx + i)
        guard base >= 0, base + 5 < values.count else { return (0, 0, 0, 0, 0, 0) }
        return (values[base], values[base + 1], values[base + 2],
                values[base + 3], values[base + 4], values[base + 5])
    }

    /// The full symmetric Cauchy stress tensor at the nearest voxel to `p`, as a
    /// `simd_float3x3` (`.zero` when empty). Off-diagonals are the TRUE shear stresses
    /// (not doubled): row/col (0,1)=τxy, (1,2)=τyz, (2,0)=τzx. The flux field the flow
    /// integrates is `tensor(at: p) * d̂`.
    public func tensor(at p: SIMD3<Float>) -> simd_float3x3 {
        let s = components(at: p)
        // Column-major, but symmetric so column == row. Diagonal = normal stresses,
        // off-diagonal = true shear.
        return simd_float3x3(columns: (
            SIMD3<Float>(s.xx, s.xy, s.zx),
            SIMD3<Float>(s.xy, s.yy, s.yz),
            SIMD3<Float>(s.zx, s.yz, s.zz)))
    }

    /// Von Mises stress reconstructed from the tensor at `p` — the SAME formula the core
    /// applies to `Hex8Stress::sigma` (`sqrt(0.5·Σ(σii-σjj)² + 3·Σ τ²)`), so a
    /// correctly-mapped tensor reproduces the trusted `StressField` value voxel-for-voxel.
    /// A mislabeled Voigt order or doubled shear would not match — the STEP 1 test's guard.
    public func vonMises(at p: SIMD3<Float>) -> Float {
        let s = components(at: p)
        let dev = 0.5 * (pow(s.xx - s.yy, 2) + pow(s.yy - s.zz, 2) + pow(s.zz - s.xx, 2))
        let shear = 3 * (s.xy * s.xy + s.yz * s.yz + s.zx * s.zx)
        return (dev + shear).squareRoot()
    }

    private func clamp(_ v: Int, _ n: Int) -> Int { min(max(v, 0), n - 1) }
}

/// A per-NODE displacement field (mm) from the FEA solve, exposed through the bridge
/// by M7.disp — the companion of `StressField` that the M7.viz.3 flex animation
/// displaces mesh vertices by. Unlike `StressField` (per-VOXEL), this is sampled at
/// grid NODES: `nx/ny/nz` are the VOXEL dims, so there are `(nx+1)*(ny+1)*(nz+1)`
/// nodes, node `(a,b,c)` at flat index `(c*(ny+1)+b)*(nx+1)+a` sits at world
/// `origin + (a,b,c)*spacing`, and its three components `[3n, 3n+1, 3n+2]` are
/// `(ux, uy, uz)`. This is NOT a physics simulation — the displacement is already
/// solved; this only samples it so the mesh can be drawn deflected.
public struct DisplacementField: Sendable {
    public let nx: Int      // VOXEL grid dims (nodes are nx+1 / ny+1 / nz+1 per axis)
    public let ny: Int
    public let nz: Int
    public let origin: SIMD3<Float>   // grid minimum corner (world mm)
    public let spacing: Float         // voxel edge length (mm)
    public let values: [Float]        // size 3*(nx+1)*(ny+1)*(nz+1), mm (may be empty)

    public init(nx: Int, ny: Int, nz: Int, origin: SIMD3<Float>, spacing: Float, values: [Float]) {
        self.nx = nx; self.ny = ny; self.nz = nz
        self.origin = origin; self.spacing = spacing; self.values = values
    }

    /// Number of grid nodes ((nx+1)·(ny+1)·(nz+1)); the field holds 3 per node.
    public var nodeCount: Int { (nx + 1) * (ny + 1) * (nz + 1) }

    public var isEmpty: Bool {
        values.isEmpty || spacing <= 0 || nx <= 0 || ny <= 0 || nz <= 0
            || values.count < 3 * nodeCount
    }

    /// Displacement at grid node `(a, b, c)` (voxel corner), `.zero` if the node is
    /// out of range or the field is empty/ragged. Unlike `displacement(at:)` (which
    /// rounds a world point to the nearest node), this indexes an exact node — the
    /// load-path strain gradient (M7.viz.4) needs a voxel's eight named corners.
    public func node(_ a: Int, _ b: Int, _ c: Int) -> SIMD3<Float> {
        guard !isEmpty, a >= 0, a <= nx, b >= 0, b <= ny, c >= 0, c <= nz else { return .zero }
        let n = (c * (ny + 1) + b) * (nx + 1) + a
        let base = 3 * n
        guard base >= 0, base + 2 < values.count else { return .zero }
        return SIMD3<Float>(values[base], values[base + 1], values[base + 2])
    }

    /// Nearest-node displacement at world position `p` (zero when empty / degenerate).
    /// Mesh vertices sit on printed-voxel corners, i.e. grid nodes (M7.disp handoff),
    /// so rounding to the nearest node lands on the exact node in practice.
    public func displacement(at p: SIMD3<Float>) -> SIMD3<Float> {
        guard !isEmpty else { return .zero }
        let a = clamp(Int(((p.x - origin.x) / spacing).rounded()), nx + 1)
        let b = clamp(Int(((p.y - origin.y) / spacing).rounded()), ny + 1)
        let c = clamp(Int(((p.z - origin.z) / spacing).rounded()), nz + 1)
        let n = (c * (ny + 1) + b) * (nx + 1) + a
        let base = 3 * n
        guard base >= 0, base + 2 < values.count else { return .zero }
        return SIMD3<Float>(values[base], values[base + 1], values[base + 2])
    }

    private func clamp(_ v: Int, _ n: Int) -> Int { min(max(v, 0), n - 1) }
}

/// Pure math for the M7.viz.3 flex animation: the user-adjustable exaggeration and
/// the rest→full→rest loop amplitude. Kept out of the renderer so it is verified
/// headlessly (the M7 /app/ standard); the Metal vertex displacement that consumes
/// it is device QA. The animation is a DRAWING of the already-solved FEA
/// displacement, not a new simulation.
public enum FlexAnimation {
    /// Exaggeration band the design calls for (50–100×). The default sits at the low
    /// end so the deflection reads on a phone screen without tearing the mesh apart.
    /// ★ His iPad 2026-10-28: an Exaggeration slider "to make it bend more visually" — a wide band.
    public static let minExaggeration: Float = 10
    public static let maxExaggeration: Float = 300
    public static let defaultExaggeration: Float = 60

    /// Clamp a user-chosen exaggeration into the [min, max] band.
    public static func clampExaggeration(_ v: Float) -> Float {
        min(maxExaggeration, max(minExaggeration, v))
    }

    /// Loop amplitude in [0, 1] for a phase in [0, 1): a raised cosine that is 0 at
    /// rest (phase 0), 1 at full deflection (phase 0.5), and back to 0 (phase 1) —
    /// rest → full → back, with zero slope at both turnarounds so the loop has no
    /// visible seam.
    public static func amplitude(phase: Double) -> Double {
        0.5 - 0.5 * cos(2 * Double.pi * phase)
    }

    /// The displaced position of a rest vertex: `base + exaggeration·amplitude·d`.
    /// This is exactly the math the Metal vertex shader applies (`flexScale =
    /// exaggeration·amplitude`); amplitude 0 → rest, amplitude 1 → full deflection.
    public static func displacedPosition(base: SIMD3<Float>, displacement d: SIMD3<Float>,
                                         exaggeration: Float, amplitude: Double) -> SIMD3<Float> {
        base + (exaggeration * Float(amplitude)) * d
    }
}

/// Pure math for the M7.viz.6 failure-load prediction ("push it till it breaks").
/// Kept out of the model + renderer so it is verified headlessly (the M7 /app/
/// standard). NO new physics: linear FEA means the von Mises field scales linearly
/// with the applied load, so the load that first reaches yield is a direct
/// derivation from ALREADY-COMPUTED data (peak von Mises + material yield + the
/// load the user applied). Nothing here solves, meshes, or calls the optimizer.
/// ★ RELEASE 26 (his 11-29: "Yes, put the one-number fix in release 26"): THE strength number every screen shows for a
/// solid version (Results, the Library and Compare, the print-orientation "before"): core's `margin_effective` (after the
/// infill knockdown, the number its gate compared) when the run carried it, else the raw worst case knocked down at the
/// version's OWN infill (results saved before release 26). Never the raw worst case on its own.
public enum ShownMargin {
    public static func of(_ v: OptimizeVariant, infillPercent: Int) -> Double {
        v.marginEffective ?? v.worstCaseMargin * FailureLoad.infillKnockdown(percent: Double(infillPercent))
    }
}

public enum FailureLoad {
    /// Gibson-Ashby knockdown exponent — MUST match the core's
    /// `analyze.cpp infill_margin_knockdown()` (`kKnockdownExponent`), so the
    /// infill-adjusted failure load here AGREES with the core gate's SHIPPED scalar
    /// knockdown (M7.infill-margin). Do NOT invent a different curve.
    ///
    /// SINGLE SOURCE, and its boundary (handoff 2026-07-26-width-aware-knockdown, bar
    /// K7). This mirror reproduces exactly ONE core law — `infill_margin_knockdown`,
    /// the pure-`f^1.5` scalar that is the shipped accept-gate knockdown and stays a
    /// pure function of infill percent. The core ALSO has a WIDTH-AWARE composite
    /// (`width_aware_knockdown`) that credits the slicer's wall loops per member on a
    /// distance-transform thickness of the density field. That is deliberately NOT
    /// mirrored here: it depends on a per-element member width the app does not have
    /// (only core measures it, at the gate), so the app must CONSUME core's computed
    /// `margin_effective` / failure fields, never recompute the composite. Two copies
    /// of a width-aware law is exactly the drift K7 forbids — so there is only one,
    /// in core. If/when the maintainer arms the width-aware gate in production, this
    /// f^1.5 failure-load display becomes a (conservative) lower-bound estimate for a
    /// walled part; the accept verdict the user sees still comes from core.
    public static let knockdownExponent: Double = 1.5
    /// The core's `kKnockdownFloor`: a degenerate (≤ 0%) infill never yields a
    /// non-positive factor, so the knockdown stays in (0, 1].
    public static let knockdownFloor: Double = 1e-3

    /// The multiplicative infill knockdown on strength (and therefore on the failure
    /// LOAD, which scales with strength): `f^1.5` with `f = infill% / 100`, pinned to
    /// EXACTLY 1.0 at ≥ 100% (solid) so a solid/unset project shows no adjustment.
    /// Byte-for-byte the core `infill_margin_knockdown` (the shipped scalar gate);
    /// strength ∝ margin·load⁻¹, so the same factor applies to the failure load. See
    /// `analyze.cpp` (M7.infill-margin) and the width-aware boundary noted above.
    public static func infillKnockdown(percent: Double) -> Double {
        let f = percent / 100.0
        if f >= 1.0 { return 1.0 }
        if f <= 0.0 { return knockdownFloor }
        return Swift.max(pow(f, knockdownExponent), knockdownFloor)
    }

    /// The failure multiplier = material yield ÷ current peak von Mises: how many
    /// times the current load the part can carry before the worst point reaches
    /// yield. Nil (undefined) when the peak stress or the yield is not positive —
    /// there is no finite ratio to report (a load-free / no-material variant).
    public static func multiplier(peakMPa: Double, yieldMPa: Double) -> Double? {
        guard peakMPa > 0, yieldMPa > 0 else { return nil }
        return yieldMPa / peakMPa
    }

    /// The on-screen deflection exaggeration for a "push" scrub position, PROPORTIONAL
    /// to load (linear FEA): a push to `pushFactor`× the current load deflects
    /// `pushFactor`× as much, so mapping `pushFactor ∈ [1, multiplier]` linearly onto
    /// `[maxExaggeration/multiplier, maxExaggeration]` shows the real proportion while
    /// staying bounded — at failure (`pushFactor == multiplier`) the deflection reaches
    /// the legible `maxExaggeration`, and a lightly-loaded part (large multiplier)
    /// honestly barely moves at 1× (that's the "feels dead" case this feature answers).
    public static func pushExaggeration(pushFactor: Double, multiplier: Double) -> Float {
        guard multiplier > 0 else { return 0 }
        let frac = Swift.min(1, Swift.max(0, pushFactor / multiplier))
        return FlexAnimation.maxExaggeration * Float(frac)
    }
}

/// One accepted variant's presentation (a savings tab + its orientation/shear
/// readouts). Everything is precomputed from the outcome so it is `Equatable` and
/// directly assertable in tests.
public struct ResultVariantVM: Equatable, Sendable {
    /// WHICH OBJECT A TAB STANDS FOR (task 2026-08-07-lattice-variants-on-screen).
    /// A lattice optimize run produces two per accepted rung, and until this
    /// existed the list could only name one of them.
    public enum Kind: Equatable, Sendable {
        /// The optimized solid the ladder produced for this rung.
        case solid
        /// The latticed object the SAME rung produced — a different mesh, a
        /// different mass, and its own certification verdict.
        case latticed
    }

    /// The tab's own position in `tabs`, and the argument `select(_:)` takes.
    ///
    /// This USED to be the accepted-variant index, because with one tab per rung
    /// the two coincided. They no longer do: a rung with a lattice contributes two
    /// tabs. On a run with no lattices every tab is `.solid` and `index ==
    /// variantIndex` exactly as before, so nothing about a non-lattice run moved.
    public let index: Int
    /// Which accepted variant this tab reads its rung facts from. Both of a rung's
    /// tabs carry the same value — they ARE the same rung.
    public let variantIndex: Int
    public let kind: Kind
    /// The latticed object's facts, on a `.latticed` tab. nil on a `.solid` one.
    public let latticeAlternative: LatticeVariantAlternative?
    public var isLatticed: Bool { kind == .latticed }
    /// Achieved physical volume fraction (0–1); savings is the complement.
    public let achievedVolumeFraction: Double
    /// Rounded percent of material saved, e.g. 30 for a 0.70 volume fraction.
    public let savingsPercent: Int
    /// Tab headline, e.g. "−30%" (U+2212 minus, matching the design).
    public let savingsLabel: String
    /// Printed mass in grams (spacing-aware, from the core).
    public let massGrams: Double
    /// Formatted mass, e.g. "199 g" / "1.24 kg" (★ TO rebuild stage 2: "85 g printed" when they are printed grams).
    public var massLabel: String
    /// Support-material estimate for the chosen orientation (cm³).
    public let supportCm3: Double
    /// Formatted support, e.g. "3.8 cm³" or "minimal".
    public let supportLabel: String
    /// The chosen build orientation (M4.4 winning unit direction).
    public let orientation: SIMD3<Double>
    /// Tilt of the build direction away from vertical, folded into [0°, 90°]
    /// (a direction and its negation give the same layer planes).
    public let tiltDegrees: Int
    /// The recommended-orientation sentence (no print time — DECISIONS 2026-07-11).
    public let orientationSummary: String
    /// Layer-shear classification for this orientation.
    public let layerShear: LayerShear
    /// Max von Mises stress (MPa), for the shared stress-legend scale.
    public let maxStressMPa: Double
    /// Worst-case safety-factor margin (min of in-plane / interlayer).
    public let worstCaseMargin: Double
    /// M5.2b advisory min-feature data (report-only; never gates).
    public let minFeatureViolations: Int
    public let minFeatureWarning: String
    /// The app's recommendation. On a REDUCTION run that is the LIGHTEST variant
    /// that still clears the safety margin (max plastic saved while safe); on a
    /// GROWTH run it is the SMALLEST ADDITION that clears it (min plastic added to
    /// become safe). One rule either way — the last accepted rung. Default-selected.
    public let isRecommended: Bool

    /// ── GROWTH (task 2026-08-03-growth-ladder) ─────────────────────────────
    /// This variant PRINTS MORE than the imported part: it came off the growth
    /// ladder ("minimize plastic" unticked). The headline then reads "+N%" ADDED
    /// rather than "−N%" saved — the same number would otherwise render as a
    /// negative saving, i.e. "−−48%", which is both broken and backwards.
    public let isGrowth: Bool
    /// Where this variant's plastic is, when the run measured it (growth only).
    public let addedMaterial: AddedMaterial?
    /// The HEADLINE the tab shows: "−30%" saved on a reduction run, "+48%" added on
    /// a growth run. `headlineNoun` names which it is in one word, so no caller has
    /// to re-derive the sign's meaning.
    ///
    /// *** A LATTICED TAB'S HEADLINE IS ITS MASS, AND THAT IS DELIBERATE. *** The
    /// savings percentage is a PRINTED-VOXEL-COUNT fraction of the imported part
    /// (`1 − printedFraction`), and the run measures it for the solid rung only —
    /// nothing anywhere reports a latticed printed fraction. Showing the rung's
    /// solid savings above a latticed object would attach a number to the wrong
    /// thing, which is the exact failure this task exists to end. So the latticed
    /// tab leads with the one figure that IS measured for it: `lattice_mass_grams`.
    public var headlineLabel: String {
        if isLatticed { return massLabel }
        return isGrowth ? growthLabel : savingsLabel
    }
    public var headlineNoun: String {
        if isLatticed { return "latticed" }
        return isGrowth ? "added" : "saved"
    }
    /// "+48%" — the material ADDED against the imported part, on the same printed
    /// count basis the savings label uses.
    public let growthLabel: String
    /// Rounded percent of material ADDED (0 on a reduction run).
    public let growthPercent: Int
    /// The rung headline this tab belongs to ("−47%" / "+48%"), so a latticed tab
    /// can name its rung without pretending the number describes IT.
    public let rungLabel: String
    /// The LATTICED object's own certification verdict, on a `.latticed` tab; nil
    /// on a solid one. Kept separate from the rung's `accepted` because they are
    /// separate verdicts: a rung whose solid passes can produce a lattice that does
    /// not, and one badge must never stand for the other.
    public let latticeAccepted: Bool?
    /// ★ notes30 (362's review): the words in its margin's place when the check refused to judge the load (a load on bare
    /// vines: "Load on bare vines"); nil: its margin shows.
    public var marginWords: String? = nil

    /// The tab's sub-line, e.g. "199 g · selected" / "199 g · plastic" (design).
    /// A latticed tab says what it is and which rung it came off instead, since its
    /// headline already carries the mass.
    public func subLabel(active: Bool) -> String {
        if isLatticed {
            return "latticed · \(active ? "selected" : "from \(rungLabel)")"
        }
        return "\(massLabel) · \(active ? "selected" : "plastic")"
    }

    /// The ONE line a growth variant's result reads as, when there is one: how much
    /// plastic was added and how much of the printed object was never in the model.
    /// nil on a reduction variant (the question was never asked).
    public var addedMaterialLine: String? {
        guard isGrowth, let a = addedMaterial else { return nil }
        let mass = String(format: "%.1f g", a.netAddedMassGrams)
        let outside = Int((a.outsideFraction * 100).rounded())
        var line = "+\(mass) of plastic added · \(outside)% of what prints is "
            + "new material, outside your model"
        if a.targetSaturated {
            line += " · Allow growth here could not hold this step's full ask"
        }
        return line
    }
}

/// The stress-overlay legend (M7.viz.1). States the material and the yield value
/// the heatmap is scaled to, so a viewer knows a color is keyed to the material
/// limit — not an arbitrary per-run data range. `scaledToYield` is false in the
/// no-material fallback, where the scale is the data range and the copy says so.
public struct StressLegend: Equatable, Sendable {
    /// The material the scale is keyed to (empty in the fallback).
    public let materialName: String
    /// The yield strength (MPa) the top of the scale (red) corresponds to (0 in the
    /// fallback).
    public let yieldStrengthMPa: Double
    /// Whether the scale is keyed to the material yield (vs. the data-range fallback).
    public let scaledToYield: Bool
    /// One-line caption naming the material + yield, e.g. "PLA · scaled to 55 MPa yield".
    public let caption: String
    /// Low end of the bar (safe): "0".
    public let minLabel: String
    /// High end of the bar (at/above yield → red): "55 MPa (yield)".
    public let maxLabel: String
}

/// The displayed variant's single worst-stress point (M7.viz.2 hot-spot callout) —
/// where the red zone actually peaks, so the user is not left hunting for it. Its
/// `margin` is the peak value ÷ the material yield (the fraction of the limit used
/// at the worst point: 1.0 = exactly at yield, > 1 = over). `position` is the world
/// center of the worst voxel, which the marker projects onto the stage.
public struct HotSpot: Equatable, Sendable {
    /// Peak von Mises stress on the displayed variant (MPa).
    public let valueMPa: Double
    /// The material yield (MPa) the margin is taken against (0 when unknown).
    public let yieldStrengthMPa: Double
    /// value ÷ yield — the fraction of the material limit reached at the worst point
    /// (0 when no yield is available: there is no limit to compare against).
    public let margin: Double
    /// World position of the worst voxel's center — the marker anchor.
    public let position: SIMD3<Float>
    /// The worst voxel's flat field index (== the von Mises field's argmax).
    public let fieldIndex: Int
    /// The peak value phrased for the callout, e.g. "24 MPa".
    public let valueLabel: String
    /// The margin phrased for the callout, e.g. "44% of yield" / "at/above yield"; in
    /// the no-material fallback it reads "peak stress" (no % — there is no limit).
    public let marginLabel: String
}

/// The M7.viz.6 failure-load prediction for the displayed variant: how much load it
/// carries before the worst point yields, and WHERE it fails first. A pure derivation
/// from already-computed data (peak von Mises + material yield + the applied load) —
/// linear FEA, no new solve. The `position`/`fieldIndex` are the SAME worst point the
/// M7.viz.2 hot spot finds (the marker reuses its styling).
///
/// HONESTY (M7.viz.6 + M7.params infill-aware): infill is FIXED per project
/// (lock-at-creation), so there is ONE honest failure load — the value for THIS
/// project's infill — not a swinging "solid vs infill" pair. The FEA still models
/// solid material (ARCHITECTURE §2); the Gibson-Ashby knockdown (`effectiveYield =
/// yield × f^1.5`, the SAME curve the M7.infill-margin ladder uses) is applied at the
/// display layer, so `multiplier = effectiveYield ÷ peak` and `failureLoadKg` reflect
/// the printed part. A solid (100 %) project has knockdown 1, so the number is
/// unchanged and the label drops the infill suffix.
public struct FailurePrediction: Equatable, Sendable {
    /// effectiveYield ÷ peak von Mises — how many times the current load the printed
    /// part carries before the worst point reaches its (infill-adjusted) yield.
    public let multiplier: Double
    /// The load the user applied (kgf; the sum of the load groups' weights) — the
    /// scalar the failure load scales from.
    public let appliedLoadKg: Double
    /// The failure load (kgf) for THIS project's infill: `multiplier × appliedLoadKg`.
    /// The single honest value shown everywhere.
    public let failureLoadKg: Double
    /// The display unit the labels are formatted in (the workspace kg/lbs toggle).
    public let unit: WeightUnit
    /// World position of the worst voxel's center — the failure marker anchor (== the
    /// M7.viz.2 hot spot).
    public let position: SIMD3<Float>
    /// The worst voxel's flat field index (== the von Mises field's argmax).
    public let fieldIndex: Int
    /// Peak von Mises the estimate is derived from (MPa).
    public let peakMPa: Double
    /// The material's solid yield (MPa), before the infill knockdown — kept for
    /// reference; `effectiveYieldMPa` is what the multiplier is actually measured on.
    public let yieldMPa: Double
    /// The printed part's effective yield (MPa): `yieldMPa × infillKnockdown`.
    public let effectiveYieldMPa: Double
    /// The project's fixed infill % (100 = solid).
    public let infillPercent: Int
    /// The Gibson-Ashby knockdown applied (1.0 when solid).
    public let infillKnockdown: Double
    /// The failure load phrased alone, e.g. "157 lb".
    public let valueLabel: String
    /// The headline, e.g. "Holds ~157 lb at 20% gyroid" (or "Holds ~340 lb" solid).
    public let headline: String
    /// The honesty caption, e.g. "At 20% gyroid infill · yields at the marker" (or
    /// "Solid-print estimate · yields at the marker" when solid).
    public let subtitle: String
}

/// The honest mass readout shown AT EXPORT (Open #6 — the mass gap). The displayed
/// VOXEL-count mass runs a percent or two heavy on lacy parts versus the mesh that
/// actually exports, so the export states BOTH the exported mesh's mass (density ×
/// enclosed volume, divergence theorem) and the voxel-count estimate — labeled,
/// never silently swapped. When the mesh isn't watertight its enclosed volume is
/// only approximate, so its mass is labeled an estimate.
public struct MassComparison: Equatable, Sendable {
    /// The exported mesh's mass (g): material density × the mesh's enclosed volume.
    public let meshGrams: Double
    /// The displayed voxel-count mass (g), or nil when unavailable (a remote run does
    /// not serialise the Mac-computed mass — 097 — so there is no estimate to show).
    public let voxelGrams: Double?
    /// True when the mesh is not watertight: the enclosed volume (and thus the mass)
    /// is approximate, so the mesh number is labeled an estimate.
    public let meshIsEstimate: Bool

    public init(meshGrams: Double, voxelGrams: Double?, meshIsEstimate: Bool) {
        self.meshGrams = meshGrams
        self.voxelGrams = voxelGrams
        self.meshIsEstimate = meshIsEstimate
    }

    /// Whether the mesh mass and the voxel estimate diverge by more than 1% — the
    /// threshold beyond which BOTH numbers are shown so the gap is stated, not hidden.
    public var divergesBeyond1Percent: Bool {
        guard let voxel = voxelGrams, voxel > 0 else { return false }
        return abs(meshGrams - voxel) / voxel > 0.01
    }

    /// The mesh mass phrased alone, e.g. "41.3 g" (or "41.3 g (est.)" when the mesh
    /// isn't watertight — the enclosed volume, and thus the mass, is approximate).
    public var meshLabel: String {
        let g = MassComparison.grams(meshGrams)
        return meshIsEstimate ? "\(g) (est.)" : g
    }

    /// The one-line readout. Both numbers, each labeled, when they diverge beyond 1%
    /// ("Mesh: 41.3 g · voxel estimate: 43.1 g"); otherwise just the honest mesh mass
    /// ("Mesh: 41.3 g"). The voxel figure is never silently substituted for the mesh.
    public var summary: String {
        guard divergesBeyond1Percent, let voxel = voxelGrams else {
            return "Mesh: \(meshLabel)"
        }
        return "Mesh: \(meshLabel) · voxel estimate: \(MassComparison.grams(voxel))"
    }

    /// Grams formatted with the precision the comparison needs: the gap is often
    /// sub-gram, so keep one decimal below 100 g (unlike the tab's whole-gram label).
    static func grams(_ g: Double) -> String {
        if g >= 1000 { return String(format: "%.2f kg", g / 1000) }
        if g >= 100 { return String(format: "%.0f g", g) }
        return String(format: "%.1f g", g)
    }
}

/// A process-wide cache of material densities (g/cm³) parsed from the bundled
/// materials.json, so the results screen can resolve a density from a material NAME
/// without the caller threading it in. A dependency-free Foundation read (no bridge)
/// loaded once; absent in a headless unit bundle (→ empty → 0, and tests inject the
/// density explicitly instead).
final class MaterialDensityTable: @unchecked Sendable {
    private let lock = NSLock()
    private var table: [String: Double]?

    func value(for name: String) -> Double {
        lock.lock(); defer { lock.unlock() }
        if table == nil { table = MaterialDensityTable.load() }
        return table?[name] ?? 0
    }

    private static func load() -> [String: Double] {
        guard let url = Bundle.main.url(forResource: "materials", withExtension: "json"),
              let data = try? Data(contentsOf: url),
              let root = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
        else { return [:] }
        var out: [String: Double] = [:]
        for (name, value) in root {
            if let obj = value as? [String: Any], let d = obj["density_g_cm3"] as? Double {
                out[name] = d
            }
        }
        return out
    }
}

/// The results screen's state + derived presentation. Constructed from a finished,
/// accepted `OptimizeOutcome` (the run screen only routes here when
/// `acceptedCount >= 1`, so `tabs` is never empty).
@MainActor
public final class ResultsModel: ObservableObject {
    /// ★ his iPad notes 11-22 (img 45): the ⌃'s drawer above the corner — here, never a byte on ResultsScreen
    /// (WorkspaceBodySizeTests' ceiling).
    public private(set) lazy var cornerDrawers: CornerDrawers = {
        let d = CornerDrawers()
        d.relay = d.objectWillChange.sink { [weak self] _ in self?.objectWillChange.send() }
        return d
    }()
    /// Project name for the top chrome.
    public let projectName: String
    /// The run's material name (from materials.json), shown in the stress legend.
    public let materialName: String
    /// The material's yield strength (MPa) — the limit the stress heatmap is scaled
    /// to (M7.viz.1 "honest heatmap"). 0 when unknown (no material / legacy
    /// construction), in which case the scale falls back to the per-run data range.
    public let yieldStrengthMPa: Double
    /// The total load the user applied (kgf; the sum of the load-group weights) — the
    /// scalar the M7.viz.6 failure load scales from. 0 when no load case is declared
    /// (an STL / self-weight run), which suppresses the failure prediction (there is
    /// no user load to scale). It is app-declared data (ForceModel), threaded in from
    /// the workspace — not a core field.
    public let appliedLoadKg: Double
    /// The workspace's kg/lbs display unit, so the failure load reads in the user's
    /// current units (M7.viz.6 surfaces the prediction in the same toggle).
    public let loadUnit: WeightUnit
    /// The material density (g/cm³) used to derive the EXPORTED MESH's mass at export
    /// (Open #6 — the mass gap). Resolved from `materialName` via the bundled
    /// materials.json when the caller doesn't pass it explicitly (the results screen
    /// is constructed with the material name, not its density), and 0 when unknown
    /// (no material, or a lookup miss) — in which case the export shows only the
    /// voxel-count estimate, honestly, rather than a fabricated mesh mass.
    public let materialDensityGCm3: Double
    /// The project's infill % (M7.params). Fixed per project (lock-at-creation), so
    /// EVERY displayed physics figure is knocked down to this infill consistently
    /// (`infillKnockdown` / `effectiveYieldStrengthMPa`). 100 means solid (knockdown 1).
    public let infillPercent: Int
    /// ★ 362 (11-26): the printer's wall ring (mm) — the cover a Solid finish lays — so a load on bare vines names only the
    /// fixes the wizard offers (LatticeReview's depth rule); nil: not known (a test's model).
    public let solidWallMM: Double?
    /// The project's infill pattern (M7.params), for the infill-aware labels
    /// (e.g. "Holds ~157 lb at 20% gyroid"). Purely descriptive — the knockdown math
    /// depends only on the infill %.
    public let infillPattern: String
    /// World-mm start points for the redesigned load-path FLOW (handoff 070): the
    /// tagged load-group centroids, threaded in from the workspace (app-side data, like
    /// `appliedLoadKg`). Empty for an STL / self-weight run — the flow then falls back
    /// to the most-deflected node (`flowLoadSeeds`), an honest proxy for where load
    /// enters. These are the origins of the `.stressPoint` curves the comet arrows ride.
    public let loadLocations: [SIMD3<Float>]
    /// M7.viz.5 (load→anchor flow): per-load UNIT force directions d̂ in the model/grid
    /// frame, INDEX-ALIGNED with `loadLocations` (seed `i` has direction
    /// `loadDirections[i]`). The `.anchor` mode integrates `F = σ·d̂` from each seed, so
    /// it needs the direction the load pushes into the part. Empty for an STL /
    /// self-weight run (no tagged loads) — the `.anchor` mode then builds nothing.
    /// Threaded in from the workspace (`ForceModel.loadForceVectorModel`), app-side data.
    public let loadDirections: [SIMD3<Float>]
    /// M7.viz.5: the model-frame centroids of the declared `.anchor` faces — the target
    /// the load→anchor flux streamlines must reach. Voxelised once per run into an
    /// `AnchorVoxelSet`. Empty when no anchors are tagged (the `.anchor` mode then builds
    /// no curves). Threaded in from the workspace alongside `loadLocations`.
    public let anchorPoints: [SIMD3<Float>]
    /// The Gibson-Ashby strength knockdown for this project's fixed infill (f^1.5;
    /// 1.0 when solid). The SAME factor the core applies at its acceptance gate
    /// (`minimize_plastic.cpp`), so the displayed physics agrees with the ladder. The
    /// FEA/stress field itself stays solid (ARCHITECTURE §2); this scales the DISPLAYED
    /// strength — the effective yield the part reaches at this infill — everywhere.
    public let infillKnockdown: Double

    /// The effective yield strength (MPa) of the PRINTED part at this project's infill:
    /// the material yield knocked down by `infillKnockdown`. This is the limit every
    /// displayed strength/margin figure is measured against — the stress scale, the
    /// hot-spot "% of yield", and the failure multiplier — so they all agree and are
    /// honest for the part that actually prints (M7.params infill-aware physics).
    public var effectiveYieldStrengthMPa: Double { yieldStrengthMPa * infillKnockdown }

    /// Whether this project prints at a sparse infill below solid (drives the
    /// infill-aware labels; a solid part shows no infill suffix).
    public var isSparseInfill: Bool { infillPercent < 100 }
    /// One tab per accepted variant, in ladder order (largest volume first, so
    /// savings ascend left→right as in the design). GROWS as variants stream in.
    @Published public private(set) var tabs: [ResultVariantVM] = []
    /// Shared stress scale (MPa) the overlay maps onto the color ramp. Keyed to the
    /// material YIELD (M7.viz.1) so a color means the same physical safety across
    /// variants and runs, not a per-run data range; falls back to the max von Mises
    /// over all tabs only when no material yield is available.
    public private(set) var stressScaleMaxMPa: Double = 0

    /// Selected tab. Defaults to (and, until the user picks, follows) the recommended
    /// lightest-safe variant.
    @Published public private(set) var selectedIndex: Int = 0
    /// Stress overlay toggle (colors the variant mesh by von Mises — Metal follow-up).
    @Published public var stressOn: Bool = false
    /// ★ notes27 (his print orientation, SPEC 2b): how the shown result prints (the screen sets it); Details says it.
    public var printing: ResultsPrinting?
    /// ★ notes27: what the result's report says about printing (read with the report).
    public private(set) var printFacts = PrintReportFacts.none
    /// Flex animation toggle (M7.viz.3): displace the mesh by the FEA displacement
    /// field, looping rest→full→rest (or a static full-deflection frame under
    /// reduced-motion). Only meaningful when the selected variant `hasFlex`.
    @Published public var flexOn: Bool = false
    /// Flex loop position in [0, 1) — advanced by the view's timer while flexing;
    /// wraps. Reduced-motion ignores it (the frame is pinned to full deflection).
    @Published public private(set) var flexPhase: Double = 0
    /// User-adjustable exaggeration (50–100×; default tuned for phone legibility),
    /// clamped through `setFlexExaggeration`. Multiplies the solved displacement so
    /// the (sub-millimetre) deflection is visible.
    public private(set) var flexExaggeration: Float = FlexAnimation.defaultExaggeration
    /// Load-path overlay toggle (M7.viz.4): draw the dominant principal-stress
    /// direction as short segments over the variant, tracing how force travels from
    /// the loaded region to the anchors. An advanced-tier overlay (viz.5 gates
    /// tiers). Only meaningful when the selected variant `hasLoadPath`. The overlay
    /// is static, so it needs no reduced-motion special-case.
    @Published public var loadPathOn: Bool = false
    /// Load-path flow position in [0, 1) — advanced by the view's timer while the
    /// overlay is on, driving the traveling-dash animation (M7.viz.4: force visibly
    /// flowing from the loads toward the anchors). Wraps. Reduced-motion holds it at 0
    /// (a static overlay), so the animation is opt-out-safe.
    @Published public private(set) var loadPathPhase: Double = 0
    // Redesigned load-path FLOW controls (handoff 070 → Metal). These drive the
    // "alive" comet arrows and their moving stress epicenters; they are meaningful
    // only while `loadPathOn`. All are compact-drawer controls matching the prototype.
    /// Which family of curves the flow renders (M7.viz.5). `.stressPoint` = LOAD →
    /// hot-spot (the stress field); `.anchor` = LOAD → anchor (the route to ground).
    /// Only the curve SOURCE differs — the comet animation, epicenters, isolation, body
    /// modes, and speed/wiggle are identical across modes. Set via `setFlowMode` so the
    /// curve cache + isolation reset cleanly. Read-only externally (mutate through the
    /// method) so the cache invariant holds.
    @Published public private(set) var flowMode: FlowPathMode = .stressPoint
    /// The "alive" motion preset (Sine / Serpentine / Pulse).
    @Published public var flowStyle: FlowMotionStyle = .sine
    /// How the body is drawn behind the flow (X-ray / Stress / Solid).
    @Published public var flowBodyMode: FlowBodyMode = .xray
    /// Travel-speed multiplier (prototype 0.2–2.5×).
    @Published public private(set) var flowSpeed: Float = 1
    /// Undulation-amount multiplier (prototype 0–2×). ★ 0 — the arrows travel the path straight, never wiggling (his
    /// iPad 2026-10-27: "keep the animation but remove the wiggling").
    @Published public private(set) var flowWiggle: Float = 0
    /// User "reduced motion (static)" toggle — freezes the arrows mid-path with clean
    /// heads. OR-ed with the system reduce-motion setting by the view.
    @Published public var flowReducedStatic: Bool = false
    /// Which single path to isolate (index into `selectedFlowCurves`), or nil for all.
    @Published public var flowIsolate: Int? = nil
    /// Monotonic animation clock (seconds) advanced by the view's ticker while the
    /// overlay is on. Drives the comet travel + undulation (unlike a wrapped phase, the
    /// comet math needs a continuous time for its per-path desync oscillators).
    @Published public private(set) var flowClock: Double = 0

    /// Failure-load surface toggle (M7.viz.6): reveals the predicted failure load, the
    /// failure marker (reusing the viz.2 hot-spot styling), and — when the variant has
    /// a displacement field — the "push" scrub. Only meaningful when the selected
    /// variant `hasFailurePrediction`.
    @Published public var failureOn: Bool = false
    /// The "push" scrub position (M7.viz.6): the load multiple the user is driving the
    /// part to, in [1, failure multiplier]. 1 = the current load; the multiplier =
    /// yield. Drives the flex animation at proportional exaggeration (`pushFlexScale`).
    @Published public private(set) var pushFactor: Double = 1
    /// Morph/threshold scrub position in [0, 1] (1 = fully formed variant).
    @Published public private(set) var playT: Double = 1
    /// Whether the morph is auto-playing (a UI timer advances `playT` in the view).
    @Published public private(set) var playing: Bool = false

    /// True when this outcome was computed on a LAN worker (handoff 097). The CLI
    /// serialises meshes + the scalar report but NOT the per-voxel stress /
    /// displacement fields, the playback keyframes, or the mass, so those readouts
    /// render as explicitly unavailable ("computed on Mac") instead of a plausible
    /// 0 g / blank — a number describing a different object than the file is a
    /// reject-class bug here. Default false → a local outcome is unchanged.
    public private(set) var computedRemotely = false

    /// Handoff 134 — how long the run took, as recorded WHERE IT RAN (the worker's
    /// own created/started/finished record for a LAN run; the app's own start→finish
    /// for a local one). Never recomputed here: this screen is often opened long
    /// after the run finished — the next morning, after a force-quit and a re-attach
    /// — and any duration derived from `now()` at that point describes the observer,
    /// not the run (a 40m53s solve read as "11 hours"). nil when the run recorded no
    /// timing, in which case the summary shows NO duration rather than a guess.
    public private(set) var runTiming: RunTiming?

    /// The summary line for `runTiming`: "solved 40m 53s", or "waited 4m 12s ·
    /// solved 40m 53s" when the job sat in the worker's queue first (queue wait and
    /// solve time are reported separately — neither absorbs the other). nil when
    /// there is no recorded timing.
    public var runDurationLabel: String? { runTiming?.summary }

    /// WHICH MACHINE SOLVED THIS RUN (task 2026-08-03-variant-entry-gating-and-
    /// retention, bar AJ5). Resolved from the outcome's own two recorded facts by
    /// `SolvingMachine` — never from the compute picker's CURRENT selection, which
    /// says where the NEXT run would go, not where this one went.
    public private(set) var solvingMachine: SolvingMachine = .thisDevice

    /// The per-variant provenance line: every variant on this screen came out of the
    /// same run, so it carries the same machine — stated on the variant rather than
    /// only on the run, because that is where the user is looking when a refusal
    /// tells them to "re-run it on a Mac worker".
    public var variantProvenanceLabel: String { solvingMachine.label }

    /// WHICH LADDER PRODUCED THESE VARIANTS (task 2026-08-03-growth-ladder).
    /// From the run's own recorded flag — never the project's CURRENT "minimize
    /// plastic" setting, which says what the NEXT run would do (the same rule
    /// `solvingMachine` follows, for the same reason).
    public private(set) var ladderMode: LadderMode = .reduction

    /// The one line naming the mode, always shown above the variant tabs. The two
    /// ladders optimize for OPPOSITE things and their tabs look alike, so a screen
    /// that does not say which one ran leaves the user to infer it from a sign.
    public var ladderModeLine: String { ladderMode.resultsLine }
    /// ★ LOAD SCENARIOS: each scenario's result (report.json `scenarios`); empty for a one-scenario run.
    public private(set) var scenarioResults: [ScenarioResult] = []
    /// ★ notes25 C3: a print file's ONE strength answer (core's governing margin and where it gives first), nil on any other run.
    /// Its presence is what makes this a LATTICED result: never knocked down for infill, no mesh-vs-grid, no voxel-peak marker.
    public private(set) var latticeAnswer: LatticeStrengthAnswer?
    /// ★ notes25 C3: the solid's own margin per voxel (fields.bin block 2), carried in a print file's saved report.
    public private(set) var solidMargins: SolidMarginVoxels?
    /// ★ notes27 F1: a print file's every bar (bars.bin) with its margin, and how many of its first triangles are the solid.
    public private(set) var printFileParts: PrintFileParts?
    /// ★ notes25 (C1, C2): Bend and Break run the load; their per-selection data and clock live here, never on ResultsScreen.
    public private(set) lazy var loadMotion: ResultsLoadMotion = {
        let m = ResultsLoadMotion()
        m.relay = m.objectWillChange.sink { [weak self] _ in self?.objectWillChange.send() }
        return m
    }()
    /// ★ TO rebuild stages 1-2: the report's true-loads keys (TrueLoadsReport); empty while core's switches are off.
    public private(set) var trueLoads = TrueLoadsReport()
    /// ★ TO rebuild: a pad's face or cut piece by its plain name (the workspace's `ProjectModel.padPlaceName`); nil → "A face".
    public var placeName: (@MainActor (TrueLoadsReport.Pad) -> String?)?
    /// ★ Release 29 (the reviewer's 12-09 B): true the first time a result's note (`DroppedPiecesWords.seenKey`) shows on this
    /// version, kept in its project file (`AppModel.firstSight(ofNote:in:)`); nil (previews, tests): while the app is open.
    public var firstSight: (@MainActor (String) -> Bool)?
    public private(set) var reportBlocks: RunReportBlocks?   // Flexible (PR #362) H56f: redesign to strengthen (overnight plan 2026-10-25) — the strengthen cards + bodies (RedesignToStrengthen.swift)

    /// THE HEADLINE OF A GROWTH RUN: how much plastic the SELECTED variant adds and
    /// how much of the object about to be printed was never in the model. nil on a
    /// reduction run — the question was never asked, and inventing a zero would
    /// answer it wrongly.
    public var addedMaterialLine: String? { selected?.addedMaterialLine }

    /// Handoff 100 — honest "Keep clear" notes: one line per applied clearance
    /// region (which face + kind, how much it reserved, or "outside the solved area"
    /// when the region missed the grid). Clearance affects the DESIGN (it forbids
    /// growth), so the results state it rather than leaving it silent. Empty when no
    /// clearance was declared. The numbers shown are the numbers the run used.
    public private(set) var clearanceNotes: [String] = []

    /// Handoff 124 — honest Face-protection notes: one line per applied protection
    /// (which face, how many voxels of its own skin were preserved, and — the honest
    /// edge — a flag when the face's solid was thinner than the requested depth, so
    /// it froze WHAT EXISTS, not a full depth). Protection changes the DESIGN (it
    /// preserves material the optimizer would otherwise carve), so the results state
    /// it. Empty when no protection was declared; the numbers shown are the run's.
    public private(set) var faceProtectionNotes: [String] = []

    /// Handoff 2026-07-29-lattice-mode-ui — honest lattice notes: what the run's lattice
    /// WAS (topology, cell, the density it filled at + the range) and, when the worker
    /// reported it, what it GENERATED (cells, triangles, strut radii). Empty for a
    /// non-lattice run. The settings shown are the run's, not the project's current
    /// (possibly since-edited) settings, so a stale results screen never misreports.
    public private(set) var latticeNotes: [String] = []

    /// Format a run's lattice report into honest lines.
    /// Core's plan histogram ("6.000=32 3.000=8") as "32 × 6 mm, 8 × 3 mm".
    static func planSizes(_ h: String) -> String {
        h.split(separator: " ").compactMap { t -> String? in
            let kv = t.split(separator: "=")
            guard kv.count == 2, let mm = Double(kv[0]) else { return nil }
            return "\(kv[1]) × \(String(format: "%g", (mm * 100).rounded() / 100)) mm"
        }.joined(separator: ", ")
    }

    public static func latticeNotes(_ report: LatticeReport?) -> [String] {
        guard let r = report else { return [] }
        // ★ ruling V1 (2026-09-29): a variant's re-lattice left a face wall out — say so
        let scopeLine = [LatticeVariantFaceWalls.legacyLine(leftOut: r.variantLegacyFaceWallsLeftOut),
                         LatticeVariantFaceWalls.line(withoutShape: r.variantFacesWithoutShape,
                                                      regions: r.variantRegionsWithoutShape)].compactMap { $0 }
        func pct(_ x: Double) -> String { "\(Int((x * 100).rounded()))%" }
        var lines: [String] = []
        // ★ WHICH REGION GOT WHAT (task 2026-08-05-lattice-retention-app-control,
        // S4). Present only when the job asked for the breakdown; a region that
        // received ZERO lattice is named FIRST, because that is the single number
        // that would have told the maintainer in one glance what was wrong with his
        // overnight run instead of costing him a night and a forensic pass.
        //
        // Computed UP HERE and appended at BOTH exits on purpose: the early return
        // below is the "no lattice was produced" path, which is exactly the case
        // where knowing which region caught nothing matters most. Appending only at
        // the bottom would have hidden it on the one run that needed it.
        // ★★ K4 (the reviewer's ruling, 2026-10-11 03:28, item 3): ON A RUN WHOSE JOB CARRIED A PLAN the request's
        // cell, the export's strut radii and the receipt's per-region cell figures are core's grading LAW, not the
        // plan the file was built from. Those lines read the plan as laid (run_info `grading.plan_by_region`).
        let plan = r.planLaid
        let regionLines: [String] = {
            if let plan {
                guard !plan.regions.isEmpty else {
                    return ["Per region — the run did not report the plan as laid, so no per-region figures are shown."]
                }
                return ["Per region — your plan, as laid:"] + plan.regions.map { g in
                    "Region \(g.region): \(g.cells) cell\(g.cells == 1 ? "" : "s") on a "
                        + "\(String(format: "%g", (g.baseCellMM * 1000).rounded() / 1000)) mm base (\(Self.planSizes(g.sizes))), "
                        + "\(g.strutsLaid) struts laid"
                        + (g.cellsWithNoStrut > 0 ? ", \(g.cellsWithNoStrut) cell\(g.cellsWithNoStrut == 1 ? "" : "s") with no strut." : ".")
                }
            }
            guard let raw = r.regionCellsJSON,
                  let receipt = LatticeRegionCellReceipt.parse(raw) else { return [] }
            // Core's PERCOLATION floor, read at the run's own extrusion width, so a
            // row can separate "cannot be certified" from "cannot be built" (review
            // P2). The width is not on the report, so this uses core's own default
            // relationship: the floor is a cells-per-member count and does not
            // depend on the width at all — only the CELL it is compared against
            // does, and that comes out of the receipt.
            let pf = TopOptKit.latticeCellBounds(
                topology: r.topologyID,
                minExtrudableWidthMM: 0.4).percolationCellsPerMemberFloor
            return ["Per region — \(receipt.headline())"]
                 + receipt.lines(percolationFloor: pf > 0 ? pf : nil)
                 + [LatticeRegionCellReceipt.scopeNote]
        }()
        // ★ the run's own id, named — never "Octet truss" for a type the table lacks (item a)
        let name = LatticeType.displayName(forID: r.topologyID)
        // BAR B6 — THE PREVIEW AND THE BUILD, RECONCILED (task
        // 2026-08-04-variant-volume-fraction-mismatch). This clause used to read,
        // unconditionally whenever anything scoped the preview:
        //
        //   "Region-scoped in the preview; this build lattices the whole solid
        //    interior."
        //
        // — which announced a disagreement that is only sometimes real, and made
        // every user's regions look ineffective. The two cases are genuinely
        // different and the report can now tell them apart:
        //
        //   * `lattice.regions` DO travel with the job, and core restricts the
        //     latticed set to the include union when any include region is
        //     declared. A build with those is region-scoped, exactly as previewed.
        //   * the LEGACY preview-only include primitive (`LatticeSettings.region`)
        //     never reaches the job at all. That, and only that, is the case the
        //     old sentence described.
        //
        // `emittedRegions` is what the job carried; `regionScoped` is what scoped
        // the preview. Conflating them was the whole defect.
        let scope: String
        if r.emittedRegions > 0 {
            scope = " Region-scoped, as previewed"
                  + " (\(r.emittedRegions) region\(r.emittedRegions == 1 ? "" : "s")"
                  + " travelled with the job)."
        } else if r.regionScoped {
            scope = " The preview was scoped to a region, but no region travelled "
                  + "with the job — this build latticed the whole solid interior."
        } else {
            scope = ""
        }
        // BAR B3/B4 — A LATTICE WITH NOTHING IN IT IS NOT A LATTICE. A run that
        // latticed zero cells used to be summarised as "filled at 0% density …
        // strut radius 0.00–0.65 mm" with a strut-strength margin beside it, all
        // in the voice of a successful build. Core refuses such a run now; this is
        // the second layer, for records already on disk.
        let degenerate = (r.generated?.latticedCells ?? 0) == 0
                      || (r.generated.map { $0.strutRadiusMaxMM <= 0 } ?? false)
        // what the run built: the plan's cells on a plan run, the law's cell otherwise
        let cellPhrase = plan.map { p in
            p.regions.isEmpty ? "your plan's cells"
                : "your plan of \(p.cells) cell\(p.cells == 1 ? "" : "s") over \(p.regions.count) region\(p.regions.count == 1 ? "" : "s")"
        } ?? "\(String(format: "%g", r.cellMM)) mm cell"
        if degenerate, r.generated != nil {
            lines.append("Lattice: \(name), \(cellPhrase) — "
                + "NO LATTICE WAS PRODUCED. Every voxel in the region stayed solid "
                + "(the material is too thin to hold "
                + (plan == nil ? "\(String(format: "%g", r.cellMM)) mm cells" : "the plan's cells")
                + "), so this file is the solid part. The density and strut "
                + "figures below describe nothing and are withheld.")
            return lines + scopeLine + regionLines + r.finishLines   // ★ B7 slice 2 (ruling 3): the receipt's finish facts
        }
        lines.append("Lattice: \(name), \(cellPhrase), "
            + "filled at \(pct(r.generateRelativeDensity)) density "
            + "(previewed \(pct(r.minRelativeDensity))–\(pct(r.maxRelativeDensity))).\(scope)")
        if let g = r.generated {
            let fmts = [g.emitSTL ? "STL" : nil, g.emit3MF ? "3MF" : nil].compactMap { $0 }
            let tail: String
            if let plan {
                // ★ K4: the plan's own counts, never the run's cross-variant strut radii
                tail = plan.regions.isEmpty ? "."
                    : "; the plan laid \(plan.strutsLaid) struts and \(plan.nodesLaid) nodes"
                      + (plan.cellsWithNoStrut > 0 ? ", and \(plan.cellsWithNoStrut) of its \(plan.cells) cells got no strut." : ".")
            } else {
                tail = g.strutRadiusMaxMM > 0
                    ? ", strut radius \(String(format: "%.2f", g.strutRadiusMinMM))–\(String(format: "%.2f", g.strutRadiusMaxMM)) mm."
                    : "."
            }
            lines.append("Generated: \(g.latticedCells) cells, \(g.triangles) triangles"
                + (fmts.isEmpty ? "" : " (\(fmts.joined(separator: " + ")))") + tail)
        } else {
            lines.append("Generated on the worker; the export record wasn't available to summarise here.")
        }
        // Strut-strength REPORT (task 2026-07-31-lattice-strut-strength-report):
        // in-plane and interlayer SEPARATELY — the way solid parts show
        // margin.in_plane and margin.interlayer — never collapsed to one number:
        // WHICH one binds is what the maintainer needs to see. Report-only; the
        // accept verdict never used these.
        if let s = r.strut {
            func f(_ x: Double) -> String {
                x.isFinite ? String(format: "%.2f", x) : "unbounded"
            }
            lines.append("Strut strength (measured law, report only): "
                + "in-plane margin \(f(s.marginInPlane)), "
                + "interlayer margin \(f(s.marginInterlayer)) "
                + "(÷ layer-bond knockdown \(String(format: "%.2f", s.zKnockdown)), an unsourced constant).")
            if s.outOfRegime {
                lines.append("Out of regime: the thinnest latticed member spans "
                    + "\(String(format: "%.1f", s.minCellsPerMember)) cells — below the "
                    + "floor the homogenized model needs, so treat the strut numbers "
                    + "as indicative, not certified.")
                // ★ THE BLIND SPOT, SAID TO THE USER (task 2026-08-04-subfloor-
                // lattice-unloaded-regions). Shown on EVERY out-of-regime result,
                // however it got there, because the tempting wrong inference is
                // "the margin barely moved, so it must be fine". It CANNOT move:
                // the homogenized tensor is a function of density alone, and
                // sweeping the cell across the floor at fixed density moved the
                // certified margin by nothing to ten decimal places.
                lines.append("The certificate cannot see this. Cell size never "
                    + "enters the certification maths — only relative density does "
                    + "— so the margin above would read the same whether this "
                    + "lattice is fine or badly wrong. A margin that did not move "
                    + "is NOT evidence that this material is safe. Treat it as an "
                    + "accepted unknown, not a clean bill of health.")
                // WHY, when the run CHOSE it (task 2026-08-04-subfloor-lattice-
                // unloaded-regions). Out-of-regime by accident and out-of-regime on
                // purpose are different facts, and only the second one has a number
                // the user picked. Saying "out of regime" alone would hide which of
                // the two this was.
                if s.subfloorRetainedVoxels > 0 {
                    let pct = String(format: "%.1f",
                                     s.subfloorRegionStressFraction * 100)
                    lines.append("That was ASKED FOR, not an accident: "
                        + "\(s.subfloorRetainedVoxels) voxels were kept as lattice "
                        + "below the floor because this region measured \(pct)% of "
                        + "the part's peak stress. The trade you accepted is real — "
                        + "the certification cannot see cells-per-member at all, so "
                        + "an unmoved margin is not evidence this material is "
                        + "accurately certified. It is an accepted unknown.")
                }
            }
        }
        return lines + scopeLine + regionLines + r.finishLines
    }

    /// Format the Face-protection diagnostics from a finished outcome into honest lines.
    public static func faceProtectionNotes(_ applied: [AppliedFaceProtection]) -> [String] {
        applied.map { p in
            let face = "face \(p.faceID)"
            if p.voxelsFrozen == 0 {
                return "Protection on \(face): applied, but its face tagged no solid "
                     + "to preserve here (check the selection / resolution)."
            }
            let vox = p.voxelsFrozen == 1 ? "1 voxel" : "\(p.voxelsFrozen) voxels"
            // Task 2026-08-04-protect-freeze-vs-solidity: "frozen solid" was the
            // receipt's own conflation — the tag freezes the DENSITY, it does not
            // declare the material solid. Whether the frozen material is solid or
            // latticed is the Lattice page's include/exclude decision, and the run
            // reports which it was (run_info lattice_export.frozen_latticed /
            // frozen_kept_solid). Say "frozen", not "frozen solid".
            let base = "Protection on \(face): preserved (\(vox) of the face's skin kept as it was — "
                     + "the optimizer could not reshape it)."
            if p.thinnerThanDepth {
                return base + " The face's own material was thinner than the depth, "
                     + "so it froze what exists — no more."
            }
            return base
        }
    }

    /// Format the clearance diagnostics from a finished outcome into honest lines.
    public static func clearanceNotes(_ applied: [AppliedClearance]) -> [String] {
        applied.map { c in
            let kind = c.kind == .face ? "Keep clear (face)" : "Keep clear (bolt)"   // ★ B10 §3 words
            let face = c.regionID >= 0 ? "a cut piece" : "face \(c.faceID)"   // ★ E4 (j): plain words, never its number
            if !c.inGrid {
                return "\(kind) on \(face): its region fell outside the solved area — "
                     + "no effect. (Without Allow growth here, a Keep clear in unreachable space "
                     + "does nothing; check the selection or add Allow growth here.)"
            }
            if c.voxelsFrozen == 0 {
                return "\(kind) on \(face): applied, but forbade no new material here."
            }
            let vox = c.voxelsFrozen == 1 ? "1 voxel" : "\(c.voxelsFrozen) voxels"
            return "\(kind) on \(face): kept clear (\(vox) reserved as empty)."
        }
    }

    /// The n/a placeholder for a field a remote run does not compute over the wire.
    public static let remoteNA = "n/a — computed on Mac"

    /// The n/a placeholder for a mass we do NOT have (handoff 111). Zero grams is not
    /// an honest mass for a physical part — it means "not computed / unknown" (e.g. a
    /// pre-108 legacy outcome that lost its provenance), so it renders "n/a" WITHOUT
    /// inventing a "computed on Mac" claim the data can't support. A remote run whose
    /// mass is genuinely off-device uses `remoteNA` instead (that flag is trustworthy).
    public static let massNA = "n/a"

    /// A one-line explanation shown on the results screen for a remote run, so any
    /// still-unavailable readouts read as an honest gap, not a bug. nil for a local
    /// run — and, since handoff 122, nil for a remote run whose fields all arrived.
    ///
    /// The note is now DATA-DRIVEN: it names ONLY the readouts genuinely missing for
    /// THIS outcome. When the worker served fields.bin, mass + the stress/flex/load-
    /// path overlays are present, so their clauses drop out and the note dies where
    /// real data replaced it (the 122 invariant); it survives only for what is still
    /// Mac-only — the optimization playback (keyframes aren't serialised), and, on a
    /// partial/failed fetch, whichever fields didn't arrive.
    public var remoteComputeNote: String? {
        guard computedRemotely else { return nil }
        var missing: [String] = []
        if !hasStress { missing.append("the stress overlay") }
        if !hasFlex { missing.append("flex/deflection and the load-path overlay") }
        if (selectedVariant?.massGrams ?? 0) <= 0 { missing.append("mass") }
        if !hasHistory { missing.append("the optimization playback") }
        guard !missing.isEmpty else { return nil }
        // Grammatical list: "a" / "a and b" / "a, b and c".
        let joined: String
        switch missing.count {
        case 1: joined = missing[0]
        case 2: joined = "\(missing[0]) and \(missing[1])"
        default: joined = missing.dropLast().joined(separator: ", ") + " and " + missing.last!
        }
        let head = joined.prefix(1).uppercased() + joined.dropFirst()
        let verb = missing.count == 1 ? "is" : "are"
        let neg = missing.count == 1 ? "isn’t" : "aren’t"
        return "This result was optimized on your Mac. \(head) \(verb) computed there "
             + "and \(neg) available for a LAN run in this build — the geometry, savings, "
             + "orientation and safety margins are."
    }

    /// The accepted variants' raw geometry + fields (parallel to `tabs`), kept for
    /// the viewer to build the selected variant's mesh + sample its stress field.
    private var accepted: [OptimizeVariant] = []
    private var gridDim: (Int, Int, Int) = (0, 0, 0)
    private var gridOrigin: SIMD3<Float> = .zero
    private var spacing: Float = 0
    /// True once the user has manually picked a tab; until then the selection
    /// follows the recommendation as lighter variants stream in.
    private var userSelected = false
    /// ★ R-07: what each version was called while it was on screen ("b"), by the volume fraction core asked for, kept
    /// from the FIRST outcome that showed it (a later one re-letters the versions that are left).
    private var shownLetters: [Double: String] = [:]
    /// ★ R-07 (reviewer ruling 11-22): one line per version the final check on its print file refused, named as it was
    /// on screen ("Version b removed"); empty when nothing was refused.
    public var droppedChecks: [ResultsCheck] { FinalCheckWords.checks(reportBlocks, letters: shownLetters) }

    public init(projectName: String, outcome: OptimizeOutcome,
                materialName: String = "", yieldStrengthMPa: Double = 0,
                appliedLoadKg: Double = 0, loadUnit: WeightUnit = .kg,
                infillPercent: Int = 100, infillPattern: String = "gyroid",
                loadLocations: [SIMD3<Float>] = [],
                loadDirections: [SIMD3<Float>] = [], anchorPoints: [SIMD3<Float>] = [],
                materialDensityGCm3: Double? = nil, solidWallMM: Double? = nil) {
        self.projectName = projectName
        self.solidWallMM = solidWallMM   // ★ 362 (11-26): before `apply` reads it
        self.materialName = materialName
        self.yieldStrengthMPa = max(0, yieldStrengthMPa)
        self.appliedLoadKg = max(0, appliedLoadKg)
        self.loadUnit = loadUnit
        // Explicit density wins (tests / any future call-site wiring); otherwise
        // resolve it from the material name against the bundled materials.json, so the
        // production results screen — constructed with only the material NAME — still
        // gets the real density for the mesh-mass export without the caller threading
        // it through. 0 (unknown) degrades to a voxel-only mass, never a guess.
        self.materialDensityGCm3 = max(0, materialDensityGCm3
            ?? ResultsModel.bundledMaterialDensity(named: materialName))
        self.infillPercent = infillPercent
        self.infillPattern = infillPattern
        self.loadLocations = loadLocations
        self.loadDirections = loadDirections
        self.anchorPoints = anchorPoints
        self.infillKnockdown = FailureLoad.infillKnockdown(percent: Double(infillPercent))
        apply(outcome)
        selectedIndex = tabs.firstIndex(where: { $0.isRecommended }) ?? 0
    }

    /// Merge a newer (possibly larger) outcome — a streamed variant landing or the
    /// authoritative final outcome — preserving the user's tab pick / scrub / stress
    /// toggle. Until the user manually selects, the selection follows the (updated)
    /// recommendation so a freshly-arrived lighter variant becomes the default.
    public func update(from outcome: OptimizeOutcome) {
        apply(outcome)
        if userSelected {
            selectedIndex = min(selectedIndex, max(0, tabs.count - 1))
        } else {
            selectedIndex = tabs.firstIndex(where: { $0.isRecommended }) ?? selectedIndex
        }
    }

    /// Recompute the derived presentation from an outcome (does NOT touch selection).
    private func apply(_ outcome: OptimizeOutcome) {
        let acc = outcome.variants.filter { $0.accepted }
        accepted = acc
        computedRemotely = outcome.computedRemotely
        solvingMachine = SolvingMachine.of(outcome)
        // Which ladder this run walked (task 2026-08-03-growth-ladder), from the
        // run's own flag. A STREAMED partial carries it too (the bridge derives it
        // from the rung), so a live results view never reads a growth rung's
        // numbers as reduction numbers mid-run.
        ladderMode = outcome.growthLadder ? .growth : .reduction
        if let d = outcome.reportJSON { reportBlocks = RunReportBlocks.decode(reportJSON: d) }   // Flexible (PR #362) H56f: redesign to strengthen (overnight plan 2026-10-25) — a streamed partial (no report) never erases it
        if let d = outcome.reportJSON { trueLoads = TrueLoadsReport.decode(reportJSON: d) }   // ★ TO rebuild: a partial never erases it
        // Only a timing-bearing outcome updates the duration: `apply` also runs for
        // every STREAMED partial (which has no timing yet), and a partial landing
        // after the authoritative final must not erase the run's recorded duration.
        if let t = outcome.timing { runTiming = t }
        // ★ LOAD SCENARIOS: report.json `scenarios` (a streamed partial carries no report and never erases it)
        if let d = outcome.reportJSON, let o = try? JSONSerialization.jsonObject(with: d) as? [String: Any] {
            scenarioResults = ScenarioResult.parse(o)
            latticeAnswer = LatticeStrengthAnswer.decode(report: o)   // ★ notes25 C3
            latticeAnswer?.solidWallMM = solidWallMM   // ★ 362 (11-26): the Checks line names only the fixes offered
            solidMargins = SolidMarginVoxels.decode(report: o)
            printFacts = PrintReportFacts.decode(o)   // ★ notes27: its print frame, supports word, ranking, re-check
            printFileParts = latticeAnswer == nil ? nil : PrintFileParts.decode(report: o)   // ★ notes27 F1
        }
        clearanceNotes = ResultsModel.clearanceNotes(outcome.appliedClearances)
        faceProtectionNotes = ResultsModel.faceProtectionNotes(outcome.appliedFaceProtections)
        // Only a report-bearing outcome updates the lattice notes: `apply` also runs for
        // every streamed partial (which has no report), and a partial landing after the
        // authoritative final must not erase the run's lattice record (mirrors `timing`).
        if let lr = outcome.latticeReport { latticeNotes = ResultsModel.latticeNotes(lr) }
        gridDim = (outcome.gridNx, outcome.gridNy, outcome.gridNz)
        gridOrigin = SIMD3<Float>(outcome.gridOrigin)
        spacing = Float(outcome.spacing)
        // ★ notes25 C3: a print file's result is a LATTICED result — never knocked down for infill (its struts are not infill, and
        // core's solid margin is already at his infill), and its one "how strong" number is core's governing margin
        tabs = ResultsModel.buildTabs(acc, voxelVolumeMM3: outcome.voxelVolumeMM3,
                                      knockdown: latticeAnswer == nil ? infillKnockdown : 1,
                                      remote: outcome.computedRemotely)
        if let g = latticeAnswer?.governing { tabs = tabs.map { $0.withWorstCaseMargin(g) } }
        // ★ TO rebuild stage 2: with its switch on each version's grams are printed grams, and the label says so
        if trueLoads.printedGrams {
            tabs = tabs.map { var t = $0; if !t.isLatticed, t.massGrams > 0 { t.massLabel = TrueLoadsWords.printed(t.massLabel) }; return t }
        }
        // ★ notes30 (362's review): a load on bare vines has no valid margin — its words stand in the number's place (the list
        // row, Compare), and no scenario says a margin either
        if let w = OrganicBareVines.marginWords(reportJSON: outcome.reportJSON) {
            tabs = tabs.map { var t = $0; t.marginWords = w; return t }
            scenarioResults = scenarioResults.map {
                ScenarioResult(name: $0.name, margin: nil, governs: $0.governs, unheld: $0.unheld, peakMPa: $0.peakMPa, peakMM: $0.peakMM)
            }
        }
        shownLetters.merge(FinalCheckWords.letters(tabs: tabs, blocks: reportBlocks,
                                                   vf: { self.requestedVolumeFraction(of: $0) })) { first, _ in first }
        // M7.viz.1 "honest heatmap": key the shared stress scale to the MATERIAL
        // LIMIT (yield) so a color means the same physical safety everywhere — not
        // to the per-run data range. M7.params infill-aware: the limit is the
        // EFFECTIVE yield of the printed part at this project's fixed infill (yield ×
        // knockdown), so the same color, the hot-spot "% of yield", and the failure
        // multiplier all measure against the part that actually prints. Fall back to
        // the data-range max only when no material yield is available.
        stressScaleMaxMPa = effectiveYieldStrengthMPa > 0
            ? effectiveYieldStrengthMPa
            : (acc.map(\.maxStressMPa).max() ?? 0)
        selectedMeshCache = nil // variant data changed → rebuild the viewer mesh on demand
        keyframeCache = nil   // …and the history keyframes
        flexCache = nil       // …and the per-vertex flex displacements
        loadPathCache = nil   // …and the derived load-path glyphs
        loadPathSegmentCache = nil
        flowCurveCache = nil   // …and the redesigned flow curves
        flowSeedCache = nil
        anchorVoxelCache = nil // …and the voxelised anchor target set (grid changed)
        failureCache = nil    // …and the failure-load prediction
        peakToRedCache = nil  // …and the flex peak-to-red color multiple
        loadMotion.invalidate()   // ★ notes25: …and Bend / Break's per-vertex data
    }

    /// The currently selected variant (nil only for an empty outcome).
    public var selected: ResultVariantVM? {
        tabs.indices.contains(selectedIndex) ? tabs[selectedIndex] : nil
    }

    /// The accepted variant the selected TAB reads its rung facts from. Since a
    /// rung can contribute two tabs (its solid and its latticed alternative), the
    /// selection is resolved through the tab rather than indexing `accepted`
    /// directly. With no lattices the two indices coincide and this is the old
    /// expression exactly.
    private var selectedVariant: OptimizeVariant? {
        guard let tab = selected, accepted.indices.contains(tab.variantIndex)
        else { return nil }
        return accepted[tab.variantIndex]
    }

    // MARK: ★ LOAD SCENARIOS — the views show the picked scenario (his ask 2026-10-27)

    /// The scenario the Results views show, by name; nil = the worst case (the variant's plain fields ARE its own).
    @Published public var viewScenario: String? {
        didSet { if oldValue != viewScenario { dropFieldCaches() } }
    }
    /// Each scenario's loads: indices into `loadLocations` (so the flow starts at THAT scenario's loads only) and its total
    /// weight (so Break's breaking load is that scenario's, not every scenario's loads summed). Empty: every load.
    public var scenarioLoads = ResultsScenarioLoads() {
        didSet { if oldValue != scenarioLoads { dropFieldCaches() } }
    }
    /// The load the shown field was solved under: the picked scenario's, else the worst case's, else the run's.
    var shownLoadKg: Double {   // ★ notes25: internal — Break's loads (ResultsLoadMotion.swift)
        let name = viewScenario ?? scenarios(for: selected).first(where: \.governs)?.name
        return name.flatMap { scenarioLoads.kg[$0] } ?? appliedLoadKg
    }
    /// The picked scenario's own fields on the selected design, when the run sent them (core scenario_fields.bin).
    private var viewScenarioSet: ScenarioFieldSet? {
        guard let n = viewScenario else { return nil }
        return selectedVariant?.scenarioFields.first { $0.name == n }
    }
    /// Whether the views can show `name`'s own fields on the selected version (the worst case always can).
    public func showsOwnFields(of name: String?) -> Bool {
        guard let name else { return true }
        return selectedVariant?.scenarioFields.contains { $0.name == name } ?? false
    }
    /// Everything derived from the stress / displacement fields is rebuilt for the new scenario.
    private func dropFieldCaches() {
        flexCache = nil; loadPathCache = nil; loadPathSegmentCache = nil
        flowCurveCache = nil; flowSeedCache = nil; failureCache = nil; peakToRedCache = nil
        flowIsolate = nil
        loadMotion.invalidate()   // ★ notes25: the scenario's own fields
    }

    /// The latticed alternative the user currently has selected, or nil when the
    /// selection is a solid variant. THE gate on every latticed-only behaviour
    /// below — masses, provenance, export, transfer.
    public var selectedLattice: LatticeVariantAlternative? {
        selected?.latticeAlternative
    }

    /// WHICH ACCEPTED VARIANT the selection belongs to — the index every caller
    /// that reaches past the tab into the RUN wants: the Smooth and "Lattice this"
    /// entries, and their gates.
    ///
    /// It exists because `selectedIndex` stopped being that number when a rung
    /// gained a second tab. Both of a rung's tabs answer with the same variant,
    /// which is right: smoothing and re-latticing operate on the rung's DESIGN
    /// FIELD, not on whichever of its two meshes is on screen — so those entries
    /// mean the same thing from either tab, and neither is disabled by the other.
    public var selectedVariantIndex: Int { selected?.variantIndex ?? 0 }
    // MARK: - ★ the Results redesign (his mockup, approved 2026-10-27)

    /// The solid variant behind a tab (nil for a latticed object: its geometry is never on hand for a side-by-side).
    func variant(for tab: ResultVariantVM) -> OptimizeVariant? {
        tab.latticeAlternative == nil && accepted.indices.contains(tab.variantIndex) ? accepted[tab.variantIndex] : nil
    }

    /// The core volume fraction a tab's variant was asked for — what a strengthen version's `volume_fraction` names.
    public func requestedVolumeFraction(of tab: ResultVariantVM) -> Double? { variant(for: tab)?.requestedVolumeFraction }

    private var compareMeshCache: [Int: ViewerMesh] = [:]
    /// Compare's viewer mesh for a tab (cached per tab; the same smooth-shaded surface the main viewer draws).
    public func compareMesh(_ tab: ResultVariantVM) -> ViewerMesh? {
        if tab.index == selectedIndex { return selectedMesh }
        if let m = compareMeshCache[tab.index] { return m }
        guard let v = variant(for: tab), !v.meshVertices.isEmpty else { return nil }
        let m = ViewerMesh(vertices: v.meshVertices, indices: v.meshIndices, faceIDs: [], smoothShaded: true)
        compareMeshCache[tab.index] = m
        return m
    }

    /// Compare's stress colours for a tab, on the SAME scale as the main viewer (`stressScaleMaxMPa`); nil without a field.
    public func compareStressTints(_ tab: ResultVariantVM) -> [SIMD4<Float>]? {
        guard let v = variant(for: tab), let mesh = compareMesh(tab) else { return nil }
        let own = viewScenario.flatMap { n in v.scenarioFields.first { $0.name == n } }   // ★ Compare follows the Scenario menu
        let f = StressField(nx: gridDim.0, ny: gridDim.1, nz: gridDim.2, origin: gridOrigin, spacing: spacing,
                            values: own?.vonMises ?? v.vonMisesField)
        return f.isEmpty ? nil : stressTints(for: mesh, field: f)
    }

    /// ★ Compare's key (his iPad 2026-10-28): one version's stress at a model point — from the SAME field its colours are
    /// painted from (the picked scenario's when the run sent it); nil where that version has no material.
    public func compareStress(_ tab: ResultVariantVM, at p: SIMD3<Float>) -> Double? {
        guard let v = variant(for: tab) else { return nil }
        let own = viewScenario.flatMap { n in v.scenarioFields.first { $0.name == n } }
        let f = StressField(nx: gridDim.0, ny: gridDim.1, nz: gridDim.2, origin: gridOrigin, spacing: spacing,
                            values: own?.vonMises ?? v.vonMisesField)
        guard !f.isEmpty else { return nil }
        let x = f.value(at: p)
        return x > 0 ? Double(x) : nil
    }

    /// A tab's own scenario results: its strengthen version's (each version is certified per scenario), else the run's.
    public func scenarios(for tab: ResultVariantVM?) -> [ScenarioResult] {
        if let tab, let s = reportBlocks?.strengthen, let vf = requestedVolumeFraction(of: tab),
           let v = s.versions.first(where: { $0.status != "unreachable" && abs(StrengthenText.lineVersion(of: $0, in: s).volumeFraction - vf) < 1e-6 }),
           !v.scenarios.isEmpty { return v.scenarios }
        return scenarioResults
    }

    /// ★ his ruling 2026-10-28: the "Prints in N pieces" flag for a tab core exported as 2+ bodies, or nil.
    public func piecesFlag(_ tab: ResultVariantVM) -> StrengthenText.PiecesFlag? {
        guard tab.latticeAlternative == nil, accepted.indices.contains(tab.variantIndex), let b = reportBlocks else { return nil }
        return StrengthenText.piecesFlag(printedFraction: accepted[tab.variantIndex].printedFraction, in: b)
    }
    /// ★ Release 29 (C, D): the pieces the export of the accepted variant `tab` dropped, or that a kept part joins (its row
    /// matched as the pieces flag's: by printed fraction); nil: none, or a latticed tab.
    public func droppedPieces(_ tab: ResultVariantVM) -> DroppedPieces? {
        guard tab.latticeAlternative == nil, accepted.indices.contains(tab.variantIndex), let b = reportBlocks else { return nil }
        let pf = accepted[tab.variantIndex].printedFraction
        return b.rows.first { $0.accepted && abs($0.printedFraction - pf) < 1e-4 }?.bodies?.pieces
    }
    public func isBridged(_ tab: ResultVariantVM) -> Bool { tab.latticeAlternative == nil && accepted.indices.contains(tab.variantIndex) && reportBlocks.map { StrengthenText.isBridged(printedFraction: accepted[tab.variantIndex].printedFraction, in: $0) } == true }   // Flexible (PR #362) H56f: redesign to strengthen (overnight plan 2026-10-25) — bodies.bridges > 0

    // MARK: - the latticed object's geometry (task 2026-08-07-lattice-variants-on-screen)

    /// Where a latticed variant's MESH stands on this device. The numbers — mass,
    /// margin, verdict, size — never depend on this: they come off the receipt and
    /// are on screen the moment the tab is. This is only about the geometry.
    public enum LatticeMeshState: Equatable, Sendable {
        /// Nobody has asked for it yet. The default, because the transfer is
        /// multi-gigabyte and must be a choice.
        case idle
        /// This device cannot hold it, and this is the sentence saying why, with
        /// the numbers (`LatticeMeshBudget.displayVerdict`). *** THE UI IS
        /// REQUIRED TO SHOW THIS. *** Silently falling back to the solid is the
        /// defect this whole task exists to close.
        case refused(String)
        case transferring(receivedBytes: Int64, totalBytes: Int64)
        /// On this device, decoded, and being drawn.
        case ready(triangles: Int)
        /// It was attempted and did not arrive. Also never a silent fallback.
        case failed(String)
    }

    /// Per-mesh transfer state, keyed by the worker-side filename so switching
    /// between tabs does not lose a transfer already made.
    @Published public private(set) var latticeMeshStates: [String: LatticeMeshState] = [:]

    /// The selected latticed variant's mesh state (`.idle` when nothing is known,
    /// nil when the selection is not a latticed variant).
    public var selectedLatticeMeshState: LatticeMeshState? {
        guard let alt = selectedLattice else { return nil }
        return latticeMeshStates[alt.meshName] ?? .idle
    }

    /// Decoded latticed geometry, by mesh name. Holds AT MOST ONE — the measured
    /// footprint for a single 1.42 GB rung is 6.15 GB with its ViewerMesh, so
    /// caching two would be caching a crash.
    private var latticeGeometry: (name: String, vertices: [Float], indices: [Int32])?

    /// How the app reaches the worker for this run's latticed meshes. nil when the
    /// run was not remote, or when the app no longer knows which job it was — in
    /// which case the numbers still show and the transfer is honestly unavailable.
    public var latticeMeshTransfer: LatticeMeshTransferring?

    /// Injectable for tests: how much memory this device says it has left. Nil
    /// (production) reads the real figure from the OS.
    var latticeAvailableBytesOverride: Int?

    /// WHAT THE SELECTED LATTICED MASS IS, AND WHERE IT CAME FROM. The solid's
    /// mass caption offers a mesh-derived cross-check; this one states its single
    /// source instead, because there is no honest second opinion to offer.
    public var latticeMassProvenanceLine: String? {
        guard let alt = selectedLattice else { return nil }
        guard alt.massGrams > 0 else {
            return "This latticed variant's certification receipt did not reach "
                 + "this device, so its mass is not known. The mesh is on the "
                 + "worker (\(LatticeMeshBudget.byteLabel(alt.meshBytes))) and can "
                 + "still be exported."
        }
        return "\(ResultsModel.massLabel(alt.massGrams)) "
             + "\(LatticeVariantAlternative.massProvenance)."
    }

    /// The one-line summary of what this latticed object IS, for the tab detail:
    /// its size on the worker and its triangle count, so the cost of asking for it
    /// is visible before it is asked for.
    public var latticeGeometrySummary: String? {
        guard let alt = selectedLattice else { return nil }
        let size = alt.meshBytes > 0
            ? LatticeMeshBudget.byteLabel(alt.meshBytes) : "size not reported"
        // *** THE TRIANGLE COUNT IS THE GENERATOR'S, AND IT IS NOT THE FILE'S. ***
        // The `tris=` token on the checkpoint line counts what the LATTICE
        // generator emitted; the file also carries the solid companion body — the
        // printed voxels the grading law kept solid — which core writes into the
        // same soup. Measured on the maintainer's vf=0.26 rung: the line says
        // 14 660 132, the file decodes to 14 807 216, 1.0 % more. Once the mesh is
        // here, `LatticeMeshState.ready` reports the file's own count instead. The
        // word "struts" is what keeps the two from reading as the same number.
        let tris = alt.triangleCount > 0
            ? " · \(alt.triangleCount) strut triangles" : ""
        return "\(alt.meshName) on the worker · \(size)\(tris)"
    }

    /// Ask for the selected latticed variant's geometry.
    ///
    /// Checks the budget FIRST and refuses with the numbers rather than starting a
    /// transfer that would take the app down part-way through — on the maintainer's
    /// run the meshes are 740 MB to 1.95 GB and displaying the 1.42 GB one was
    /// measured at 6.15 GB resident. A refusal is a RESULT, not an error: the mass,
    /// the margin and the verdict on screen are unaffected, and Export still works,
    /// because an export streams and never decodes.
    public func bringLatticedMeshOver() {
        guard let alt = selectedLattice else { return }
        if case .transferring = latticeMeshStates[alt.meshName] ?? .idle { return }
        if case .ready = latticeMeshStates[alt.meshName] ?? .idle { return }

        let available = latticeAvailableBytesOverride ?? LatticeMeshBudget.availableBytes()
        let verdict = LatticeMeshBudget.displayVerdict(
            fileBytes: alt.meshBytes, available: available, meshName: alt.meshName)
        // THE DEVICE'S OWN NUMBER, ON THE RECORD. On iOS `available` is
        // `os_proc_available_memory()` — the jetsam headroom the system will
        // actually enforce for this process on THIS iPad, not an estimate from a
        // model name. Logged at the moment it decides something, so a device QA
        // pass can read what the hardware said rather than infer it.
        LatticeMeshBudget.logDecision(
            meshName: alt.meshName, fileBytes: alt.meshBytes,
            available: available, fits: verdict.fits)
        if let reason = verdict.refusalReason {
            latticeMeshStates[alt.meshName] = .refused(reason)
            return
        }
        guard let transfer = latticeMeshTransfer else {
            latticeMeshStates[alt.meshName] = .failed(
                "This latticed mesh is on the worker that produced it "
                + "(\(alt.meshName), \(LatticeMeshBudget.byteLabel(alt.meshBytes))), "
                + "but this app no longer has a connection to that run to fetch it "
                + "with. Its mass and verdict here are the real ones.")
            return
        }
        latticeMeshStates[alt.meshName] =
            .transferring(receivedBytes: 0, totalBytes: Int64(alt.meshBytes))
        transfer.downloadMesh(named: alt.meshName, progress: { [weak self] got, total in
            DispatchQueue.main.async {
                guard let self else { return }
                // Only advance a transfer that is still the current story for this
                // mesh — a refusal or failure must not be overwritten by a late
                // progress callback.
                if case .transferring = self.latticeMeshStates[alt.meshName] ?? .idle {
                    self.latticeMeshStates[alt.meshName] = .transferring(
                        receivedBytes: got,
                        totalBytes: total > 0 ? total : Int64(alt.meshBytes))
                }
            }
        }, completion: { [weak self] result in
            DispatchQueue.main.async {
                guard let self else { return }
                switch result {
                case .failure(let error):
                    self.latticeMeshStates[alt.meshName] = .failed(
                        "\(error.localizedDescription) The lattice itself was "
                        + "produced — its mass and verdict on this screen are read "
                        + "from its certification receipt — so this is a transfer "
                        + "failure, not a missing result.")
                case .success(let url):
                    self.adoptLatticedMesh(at: url, for: alt)
                }
            }
        })
    }

    /// Decode a landed latticed mesh and make it the displayed geometry. Reads the
    /// file MEMORY-MAPPED so the source bytes stay evictable pages rather than a
    /// second resident copy — measured at 3.21 GB peak against 6.07 GB for the
    /// in-memory route on the same 1.42 GB rung.
    private func adoptLatticedMesh(at url: URL, for alt: LatticeVariantAlternative) {
        defer { try? FileManager.default.removeItem(at: url) }
        guard let data = try? Data(contentsOf: url, options: [.mappedIfSafe]) else {
            latticeMeshStates[alt.meshName] = .failed(
                "The latticed mesh arrived but could not be read back off this "
                + "device's disk.")
            return
        }
        let mesh = MeshExport.parseBinarySTL(data)
        guard !mesh.vertices.isEmpty, !mesh.indices.isEmpty else {
            latticeMeshStates[alt.meshName] = .failed(
                "The latticed mesh arrived (\(LatticeMeshBudget.byteLabel(data.count))) "
                + "but did not decode to any geometry — not showing an empty part.")
            return
        }
        latticeGeometry = (alt.meshName, mesh.vertices, mesh.indices)
        latticeMeshStates[alt.meshName] = .ready(triangles: mesh.indices.count / 3)
        selectedMeshCache = nil          // the viewer must rebuild against it
    }

    // MARK: - STL export (EXPORT task) + honest mesh mass (Open #6)

    /// Whether the selected variant carries an exportable mesh. Both local and remote
    /// variants keep their geometry as local `meshVertices`/`meshIndices` buffers
    /// (the worker returns the mesh even when it withholds the fields — 097), so a
    /// remote variant exports identically; only a genuinely empty mesh disables it.
    public var canExport: Bool {
        // *** A LATTICED VARIANT IS ALWAYS EXPORTABLE, EVEN WHEN IT CANNOT BE
        // SHOWN (task 2026-08-07-lattice-variants-on-screen, S2d). *** Export
        // streams the worker's file straight to disk and never decodes it — the
        // measured cost is one 8 MB buffer, against the 6.15 GB that DISPLAYING
        // the same 1.42 GB rung needs. So the memory ceiling that stops the viewer
        // has no bearing here, and gating export on `meshVertices` — which a
        // latticed variant deliberately never carries — would have made the one
        // object the user wants to print the one object he cannot get out.
        if let alt = selectedLattice { return !alt.meshName.isEmpty }
        guard let v = selectedVariant else { return false }
        return !v.meshVertices.isEmpty && v.meshIndices.count >= 3
    }

    /// The honest disabled-state reason when `canExport` is false, for the button's
    /// accessible label (a variant with no mesh — e.g. a cancelled rung — can't be
    /// written). nil when export is available.
    public var exportDisabledReason: String? {
        if selectedLattice != nil {
            return canExport ? nil
                : "This latticed variant's mesh was not named by the worker, so "
                + "there is no file to ask for."
        }
        return canExport ? nil : "This result has no mesh to export."
    }

    /// Whether the Export button must go through the STREAMING path (a latticed
    /// selection) rather than writing bytes the app already holds.
    public var exportIsStreamed: Bool { selectedLattice != nil }

    /// Stream the selected LATTICED variant's mesh from the worker to a local file
    /// and hand back its URL for the share sheet. Never decodes, so it works on a
    /// device that cannot display the same object.
    ///
    /// Refuses up front when the volume cannot hold the file, with the numbers —
    /// a half-written multi-gigabyte STL handed to a share sheet is a worse outcome
    /// than a sentence saying there is no room for it.
    public func exportLatticedMesh(
        progress: @escaping (Int64, Int64) -> Void = { _, _ in },
        completion: @escaping (Result<URL, Error>) -> Void) {
        guard let alt = selectedLattice else {
            completion(.failure(LatticeMeshTransferError(
                "the selected variant is not a latticed one")))
            return
        }
        let free = LatticeMeshBudget.freeDiskBytes()
        if let reason = LatticeMeshBudget.exportVerdict(
            fileBytes: alt.meshBytes, freeDiskBytes: free).refusalReason {
            completion(.failure(LatticeMeshTransferError(reason)))
            return
        }
        guard let transfer = latticeMeshTransfer else {
            completion(.failure(LatticeMeshTransferError(
                "This latticed mesh is on the worker that produced it "
                + "(\(alt.meshName)), but this app no longer has a connection to "
                + "that run to fetch it with. It is in that job's output folder.")))
            return
        }
        let name = exportFilename
        transfer.downloadMesh(named: alt.meshName, progress: progress) { result in
            DispatchQueue.main.async {
                switch result {
                case .failure(let e): completion(.failure(e))
                case .success(let url):
                    // Rename to the export filename so what lands in Files is named
                    // for the variant the user chose, not for the worker's job.
                    let dest = url.deletingLastPathComponent()
                        .appendingPathComponent(name)
                    try? FileManager.default.removeItem(at: dest)
                    do {
                        try FileManager.default.moveItem(at: url, to: dest)
                        completion(.success(dest))
                    } catch {
                        completion(.success(url))   // the bytes matter more than the name
                    }
                }
            }
        }
    }

    /// The export filename: `{project}-{material}-{NN}pct.stl`, where NN is the
    /// PRINTED SAVINGS percent of the selected variant (the same headline the savings
    /// tab shows — the number the user is choosing by). Non-filename-safe characters
    /// in the project / material names collapse to underscores. Falls back to
    /// "variant" when nothing is selected.
    public var exportFilename: String {
        // A LATTICED EXPORT IS A DIFFERENT OBJECT AND MUST NOT SHARE A FILENAME
        // (task 2026-08-07-lattice-variants-on-screen). The rung is the same, so
        // without the tag the two files collide in Files/AirDrop and the 246 g
        // object overwrites the 360 g one under the 360 g one's name.
        if selectedLattice != nil { return exportStem(for: selected) + "-latticed.stl" }
        return exportStem(for: selected) + ".stl"
    }

    /// `{project}-{material}-{NN}pct` for a result (★ R-a: shared by Export and Export all).
    func exportStem(for tab: ResultVariantVM?) -> String {
        let proj = ResultsModel.fileToken(projectName, fallback: "part")
        let mat = ResultsModel.fileToken(materialName, fallback: "material")
        // Task 2026-08-03-growth-ladder — on a GROWTH variant the savings percent is
        // NEGATIVE, which would name the file "…--48pct.stl". The filename carries
        // the number the user is CHOOSING BY, so it carries the growth percent on a
        // growth run, tagged so the two can never be confused for each other.
        let rung: String
        if let v = tab, v.isGrowth { rung = "plus\(v.growthPercent)pct" }
        else { rung = "\(tab?.savingsPercent ?? 0)pct" }
        return "\(proj)-\(mat)-\(rung)"
    }

    /// The 80-byte STL header detail naming the variant, e.g.
    /// "MyBracket · PLA · −30% · mm". Kept short so it survives the 80-byte truncation.
    private var exportHeaderDetail: String { exportHeaderDetail(for: selected) }

    private func exportHeaderDetail(for tab: ResultVariantVM?) -> String {
        // "−30%" saved, or "+48%" added (task 2026-08-03-growth-ladder).
        let pct = tab?.headlineLabel ?? ""
        let mat = materialName.isEmpty ? "" : "\(materialName) · "
        return "\(projectName) · \(mat)\(pct) · mm"
    }

    /// ★ R-a: whether a result's SOLID can be written here (a latticed one streams from the worker: `exportLatticedMesh`).
    public func canExport(tab: ResultVariantVM) -> Bool {
        guard let v = variant(for: tab) else { return false }
        return !v.meshVertices.isEmpty && v.meshIndices.count >= 3
    }

    /// ★ R-a (mockup #topo-results, the corner's ⌃ "Export all 3 results"): every solid result's file at once — the bytes its
    /// own Export writes — without changing which one is shown. Results with the same savings get their letter in the name,
    /// so no file overwrites another. A latticed result is not among them: it streams from the worker, from its own Export.
    public func exportAllSTL() -> [(filename: String, data: Data)] {
        let solids = tabs.filter { !$0.isLatticed && canExport(tab: $0) }
        let stems = solids.map { exportStem(for: $0) }
        return solids.enumerated().compactMap { i, t in
            guard let v = variant(for: t) else { return nil }
            let stem = stems[i]
            let name = stems.filter { $0 == stem }.count > 1 ? stem + "-" + ResultMark.letter(i) : stem
            return (name + ".stl", MeshExport.binarySTL(vertices: v.meshVertices, indices: v.meshIndices,
                                                        header: MeshExport.header(detail: exportHeaderDetail(for: t))))
        }
    }

    /// The binary-STL bytes of the selected variant's mesh (units mm, as stored), or
    /// nil when there is no exportable mesh. This is the file the share sheet writes;
    /// it is derived purely from the local mesh buffers, so a remote variant exports
    /// the same way a local one does.
    public func exportSTLData() -> Data? {
        // A LATTICED SELECTION HAS NO IN-MEMORY BYTES TO WRITE, and must never fall
        // through to the solid's. `exportLatticedMesh` is its path; returning nil
        // here makes a caller that forgot to branch produce NOTHING rather than the
        // wrong object under the right name.
        guard selectedLattice == nil else { return nil }
        guard let v = selectedVariant, canExport else { return nil }
        return MeshExport.binarySTL(vertices: v.meshVertices, indices: v.meshIndices,
                                    header: MeshExport.header(detail: exportHeaderDetail))
    }

    /// The exported mesh's true enclosed volume (mm³) — the divergence-theorem sum
    /// over the selected variant's triangles. 0 when nothing exportable.
    public var selectedMeshVolumeMM3: Double {
        // 0 for a latticed selection — an interpenetrating soup has no enclosed
        // volume, and the divergence-theorem sum over one is not a smaller number,
        // it is a meaningless one. See `selectedMassComparison`.
        guard selectedLattice == nil else { return 0 }
        guard let v = selectedVariant, canExport else { return 0 }
        return MeshExport.meshVolume(vertices: v.meshVertices, indices: v.meshIndices)
    }

    /// Whether the selected variant's exported mesh is watertight (closed + manifold).
    /// Derived from the mesh topology (the variant carries no stored flag); when
    /// false the mesh mass is labeled an ESTIMATE — an open surface has no
    /// well-defined enclosed volume.
    public var selectedMeshWatertight: Bool {
        // A latticed mesh is a deliberately non-manifold soup and is never
        // watertight — but the honest answer is "not a question this asks", so it
        // does not claim otherwise from the SOLID's topology.
        guard selectedLattice == nil else { return false }
        guard let v = selectedVariant, canExport else { return false }
        return MeshExport.isWatertight(vertices: v.meshVertices, indices: v.meshIndices)
    }

    /// The honest mass comparison shown AT EXPORT (Open #6): the exported MESH's mass
    /// (density × mesh volume) beside the displayed VOXEL-count estimate. The two
    /// disagree by a percent or two on lacy parts (the voxel count runs heavy), so
    /// both are labeled and shown — never silently swapped. nil when there is no
    /// exportable mesh or no material density (nothing honest to compare).
    public var selectedMassComparison: MassComparison? {
        // *** NEVER FOR A LATTICED SELECTION (task 2026-08-07-lattice-variants-
        // on-screen). *** This comparison's whole basis is the divergence-theorem
        // volume of a closed surface. A latticed mesh is an interpenetrating SOUP —
        // struts weld through each other and through the solid companion body — so
        // that integral double-counts every overlap and returns a confidently wrong
        // number. The latticed mass comes from the certification receipt and there
        // is nothing honest to cross-check it against, which
        // `latticeMassProvenanceLine` says on screen rather than leaving unsaid.
        guard selectedLattice == nil else { return nil }
        guard reportBlocks?.printFile == nil else { return nil }   // ★ notes25 C3: a print file's lattice is a soup too (156 g vs 67 g)
        guard canExport else { return nil }
        let voxelG = selectedVariant?.massGrams ?? 0
        // With no material density we can't compute a mesh mass — nothing to compare.
        guard materialDensityGCm3 > 0 else { return nil }
        let meshG = MeshExport.meshMassGrams(vertices: selectedVariant?.meshVertices ?? [],
                                             indices: selectedVariant?.meshIndices ?? [],
                                             densityGCm3: materialDensityGCm3)
        guard meshG > 0 else { return nil }
        // Show the voxel-count mass whenever it's PRESENT (handoff 122): a remote run
        // that fetched fields.bin now carries it (voxelG > 0), so the comparison is
        // no longer gated on provenance — only on the mass actually being known. A
        // remote run without it (or any g<=0) shows the mesh mass alone, never 0 g.
        return MassComparison(meshGrams: meshG,
                              voxelGrams: voxelG > 0 ? voxelG : nil,
                              meshIsEstimate: !selectedMeshWatertight)
    }

    /// Resolve a material's density (g/cm³) from the bundled materials.json by name.
    /// A lightweight Foundation JSON read (no bridge), cached per process, so the
    /// production results screen — which is handed only the material NAME — still
    /// gets the real density for the mesh-mass export. Returns 0 for an empty name, a
    /// missing bundle resource (e.g. a headless unit test, where density is injected
    /// instead), or a lookup miss.
    static func bundledMaterialDensity(named name: String) -> Double {
        guard !name.isEmpty else { return 0 }
        return densityCache.value(for: name)
    }

    /// Process-wide cache of the parsed materials.json density table, loaded once.
    private static let densityCache = MaterialDensityTable()

    /// Collapse a display string into a filename-safe token (alphanumerics, dash,
    /// underscore; runs of anything else → one underscore; trimmed). Empty → fallback.
    static func fileToken(_ s: String, fallback: String) -> String {
        var out = ""
        var lastUnderscore = false
        for ch in s {
            if ch.isLetter || ch.isNumber || ch == "-" {
                out.append(ch); lastUnderscore = false
            } else if !lastUnderscore {
                out.append("_"); lastUnderscore = true
            }
        }
        let trimmed = out.trimmingCharacters(in: CharacterSet(charactersIn: "_"))
        return trimmed.isEmpty ? fallback : trimmed
    }

    /// Honest surface-resolution note (083, reworded once smooth export was wired —
    /// handoff 087-wire-smooth-export). Non-nil only when this part is voxelized
    /// coarsely enough that the app's 2.5 mm physical min-feature filter hits its
    /// 1.5-voxel checkerboard floor — spacing > 2.5/1.5 ≈ 1.667 mm, i.e. max part
    /// dimension > ~107 mm at Fast (64³). The note keeps two DIFFERENT things
    /// distinct:
    ///   • SURFACE SMOOTHNESS — the marching-cubes faceting. A tessellation effect,
    ///     now SMOOTHED on export (the exported/displayed mesh is re-extracted from
    ///     the same field resampled finer, tricubic — handoff 086), so it no longer
    ///     reaches the STL/3MF. FIXED.
    ///   • DESIGN DETAIL — the finest feature the optimizer can actually form. Capped
    ///     at the min-feature filter floor, max(1.5·spacing, 2.5 mm) in millimetres.
    ///     Smoothing does NOT change this: finer features need finer VOXELS (raise
    ///     Detail), not finer tessellation. NOT fixed here.
    /// It points at raising Detail as a choice — it never silently changes it.
    public var surfaceResolutionNote: String? {
        guard spacing > Float(2.5 / 1.5) else { return nil }
        // Effective min feature (mm) = filter radius (voxels) × spacing, with the
        // radius floored at 1.5 voxels (checkerboard suppression) — so in this
        // coarse regime the floor, not the 2.5 mm request, sets the finest feature.
        let minFeatureMM = max(1.5 * Double(spacing), 2.5)
        return String(
            format: "Solved at %.1f mm voxels. At this resolution the design's "
                  + "finest features are limited to about %.1f mm (the min-feature "
                  + "filter floor) — detail finer than that cannot form regardless "
                  + "of tessellation. The surface faceting is a separate "
                  + "tessellation effect, now smoothed on export; it is not the "
                  + "design limit. Raise Detail for finer features.",
            Double(spacing), minFeatureMM)
    }

    /// The built `ViewerMesh` for the current `selectedIndex`, so the O(triangles)
    /// build runs once per selection, not once per SwiftUI body evaluation. Keyed on
    /// `selectedIndex` exactly like `flexCache`/`keyframeCache`/`loadPathCache`, and
    /// reset alongside them in `update(from:)` when variant data changes.
    private var selectedMeshCache: (index: Int, mesh: ViewerMesh)?

    /// The selected variant's isosurface for display (nil if it has no geometry).
    public var selectedMesh: ViewerMesh? {
        // A LATTICED SELECTION DRAWS THE LATTICED GEOMETRY — or nothing at all.
        // Never the solid: showing the solid under a latticed tab would restore
        // exactly the substitution this task removed, with the tab's own label
        // asserting it is something else.
        if let alt = selectedLattice {
            guard let g = latticeGeometry, g.name == alt.meshName else { return nil }
            if let c = selectedMeshCache, c.index == selectedIndex { return c.mesh }
            let mesh = ViewerMesh(vertices: g.vertices, indices: g.indices,
                                  faceIDs: [], smoothShaded: true)
            selectedMeshCache = (selectedIndex, mesh)
            return mesh
        }
        guard let v = selectedVariant, !v.meshVertices.isEmpty else { return nil }
        // Cache the built mesh on the selection (viewer-lag fix, 2026-07-29). This is
        // read from `ResultsScreen.body` — once per orbit frame (the shared camera
        // republishes) and 30×/s while an animation runs — and the ViewerMesh build
        // (smooth normals + the 6× unshared flat-shaded soup) is O(triangles), so
        // rebuilding it per body evaluation made the viewer sluggish on real (higher-
        // resolution) variants. Every sibling derived quantity is already cached on
        // `selectedIndex`; this one was the exception. The cache returns the SAME
        // ViewerMesh, so the displayed and exported geometry are unchanged.
        if let c = selectedMeshCache, c.index == selectedIndex { return c.mesh }
        // Smooth-shade the organic optimized surface (083): flat per-face normals
        // turn every facet into a visible terrace on coarse (large-part) grids.
        // The `smoothShaded` flag only recomputes NORMALS — it changes neither the
        // geometry nor the mass. The geometry itself (v.meshVertices/meshIndices) is
        // now the smooth-export surface: the bridge resamples the field finer before
        // marching cubes (handoff 087), so display and export share one smooth mesh.
        let mesh = ViewerMesh(vertices: v.meshVertices, indices: v.meshIndices, faceIDs: [],
                              smoothShaded: true)
        selectedMeshCache = (selectedIndex, mesh)
        return mesh
    }

    /// The selected variant's stress field, tied to the run's grid geometry. Gated on
    /// the field's PRESENCE, not on provenance (handoff 122): a remote run that fetched
    /// fields.bin carries a real von Mises field + grid dims and lights the overlay up;
    /// a fetch failure (or a cancelled/legacy variant) leaves the field/grid empty, so
    /// `StressField.isEmpty` is true and the overlay stays hidden — never a blank grid.
    public var selectedStressField: StressField? {
        guard let v = selectedVariant else { return nil }
        let f = StressField(nx: gridDim.0, ny: gridDim.1, nz: gridDim.2,
                            origin: gridOrigin, spacing: spacing, values: viewScenarioSet?.vonMises ?? v.vonMisesField)
        return f.isEmpty ? nil : f   // nil when there's nothing to show (no field / no grid)
    }

    /// Whether the selected variant carries a von Mises stress field to overlay. False
    /// for a remote run (the worker withholds the per-voxel field — 097) and for a
    /// cancelled/legacy variant, so the Stress chip HIDES rather than sitting there as a
    /// dead control that opens a legend over a body it can't colour. Mirrors `hasFlex`;
    /// the results screen gates the Stress chip on this exactly as it gates Flex on
    /// `hasFlex`. Its own tests guard the remote/local split.
    public var hasStress: Bool {
        guard let f = selectedStressField else { return false }
        return !f.isEmpty
    }

    /// The selected variant's per-voxel Cauchy stress TENSOR field (M7.viz.5), tied to
    /// the run's grid geometry — the flux source `σ` the load→anchor flow integrates.
    /// Empty (`isEmpty`) for a cancelled/legacy variant that carries no tensor.
    public var selectedTensorField: StressTensorField? {
        // Presence-gated (handoff 122). The 6-component tensor is NOT serialised over
        // the wire in v1 (wire cost), so a remote variant's tensor stays empty and the
        // load→anchor flow sub-mode stays gated even when stress/flex/load-path light
        // up; a local run carries it as before.
        // ★ the tensor is the worst case's only: another scenario's view has none (its load→anchor flow stays gated)
        guard let v = selectedVariant, viewScenarioSet == nil else { return nil }
        let f = StressTensorField(nx: gridDim.0, ny: gridDim.1, nz: gridDim.2,
                                  origin: gridOrigin, spacing: spacing, values: v.stressTensorField)
        return f.isEmpty ? nil : f   // nil when absent (v1 never sends the tensor over the wire)
    }

    // MARK: - flex animation (M7.viz.3)

    /// The selected variant's per-node displacement field (M7.disp), tied to the
    /// run's grid geometry — the field the flex animation displaces vertices by.
    public var selectedDisplacementField: DisplacementField? {
        // Presence-gated (handoff 122): a remote run that fetched fields.bin carries the
        // per-node displacement field, so Flex and the load-path overlay (both derived
        // from it) light up; a fetch failure leaves it empty and they stay hidden.
        guard let v = selectedVariant else { return nil }
        let f = DisplacementField(nx: gridDim.0, ny: gridDim.1, nz: gridDim.2,
                                  origin: gridOrigin, spacing: spacing, values: viewScenarioSet?.displacement ?? v.displacementField)
        return f.isEmpty ? nil : f   // nil when there's nothing to flex (no field / no grid)
    }

    /// Whether the selected variant carries a displacement field to flex (a
    /// cancelled/legacy variant has none, so the Flex control stays hidden).
    public var hasFlex: Bool {
        guard let f = selectedDisplacementField else { return false }
        return !f.isEmpty
    }

    private var flexCache: (index: Int, disp: [Float])?

    /// Toggle the flex animation. Turning it off resets the loop to rest so it
    /// restarts cleanly next time. Flex and the load-path overlay are mutually
    /// exclusive — flex moves the vertices while the load path is drawn at rest
    /// positions, so turning one on turns the other off.
    public func toggleFlex() {
        flexOn.toggle()
        if flexOn { loadPathOn = false; failureOn = false; pushFactor = 1 }
        if !flexOn { flexPhase = 0 }
    }

    /// Set the exaggeration factor, clamped to the design's 50–100× band.
    public func setFlexExaggeration(_ v: Float) {
        flexExaggeration = FlexAnimation.clampExaggeration(v)
    }

    /// ★ His iPad 2026-10-27: the bend scrubs by hand — its phase set straight from the slider (0 rest … 0.5 full … 1).
    public func setFlexPhase(_ p: Double) {
        flexPhase = min(1, max(0, p))
    }

    /// Advance the flex loop by `dt` (phase units); wraps into [0, 1). No-op unless
    /// flexing (the view only calls this while `flexOn` and motion is allowed).
    public func advanceFlex(_ dt: Double) {
        guard flexOn else { return }
        var p = (flexPhase + dt).truncatingRemainder(dividingBy: 1)
        if p < 0 { p += 1 }
        flexPhase = p
    }

    /// Current loop amplitude in [0, 1]. Reduced-motion pins it at full deflection
    /// (a static frame, no loop, per the accessibility requirement); otherwise it
    /// follows the rest→full→rest phase. 0 when flex is off (rest / no displacement).
    public func flexAmplitude(reduceMotion: Bool) -> Double {
        guard flexOn else { return 0 }
        return reduceMotion ? 1 : FlexAnimation.amplitude(phase: flexPhase)
    }

    /// The GPU displacement scale for the current frame: `exaggeration · amplitude`.
    /// The Metal vertex shader adds `flexScale · displacement` to each rest vertex.
    public func flexScale(reduceMotion: Bool) -> Float {
        flexExaggeration * Float(flexAmplitude(reduceMotion: reduceMotion))
    }

    /// Per-flat-vertex displacement vectors (mm) for `mesh`, sampled from `field` at
    /// each flat vertex's rest position — the static buffer the viewer uploads once
    /// per selection; the shader scales it by `flexScale` each frame. Flattened xyz,
    /// aligned with `mesh.flat.positions`. Cached on `selectedIndex` (rebuilt when the
    /// variant data changes) so the O(N) sample runs once per variant, not per frame.
    public func flexDisplacements(for mesh: ViewerMesh, field: DisplacementField) -> [Float] {
        if let c = flexCache, c.index == selectedIndex { return c.disp }
        let positions = mesh.flat.positions
        let count = mesh.flat.vertexCount
        var out = [Float]()
        out.reserveCapacity(count * 3)
        for v in 0..<count {
            let p = SIMD3<Float>(positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2])
            let d = field.displacement(at: p)
            out.append(d.x); out.append(d.y); out.append(d.z)
        }
        flexCache = (selectedIndex, out)
        return out
    }

    // MARK: - load-path overlay (M7.viz.4)

    private var loadPathCache: (index: Int, path: LoadPath)?
    private var loadPathSegmentCache: (index: Int, verts: [Float])?

    /// Whether the selected variant can show a load path. It is derived from the FEA
    /// displacement field (strain → principal-stress direction), so it needs the same
    /// displacement field the flex animation does; a cancelled/legacy variant has
    /// none, so the Load-path control stays hidden.
    public var hasLoadPath: Bool { hasFlex }

    /// Toggle the load-path overlay. Mutually exclusive with flex (see `toggleFlex`).
    /// Resets the flow animation to the start so it restarts cleanly each time.
    public func toggleLoadPath() {
        loadPathOn.toggle()
        loadPathPhase = 0
        flowClock = 0            // restart the comet flow cleanly
        flowIsolate = nil        // …showing all paths by default (the acceptance default)
        if loadPathOn { flexOn = false; flexPhase = 0; failureOn = false; pushFactor = 1 }
    }

    /// Advance the load-path flow animation by `dt` (phase units); wraps into [0, 1).
    /// No-op unless the overlay is on (the view only calls this while `loadPathOn` and
    /// motion is allowed), so reduced-motion simply never advances it → a static frame.
    public func advanceLoadPath(_ dt: Double) {
        guard loadPathOn else { return }
        var p = (loadPathPhase + dt).truncatingRemainder(dividingBy: 1)
        if p < 0 { p += 1 }
        loadPathPhase = p
    }

    /// The selected variant's derived load path (dominant principal-stress direction
    /// glyphs over the printed region), built once per selection and cached. Nil when
    /// the variant carries no displacement field.
    public var selectedLoadPath: LoadPath? {
        if let c = loadPathCache, c.index == selectedIndex { return c.path }
        guard let disp = selectedDisplacementField, !disp.isEmpty else { return nil }
        let path = LoadPathField.build(displacement: disp, stress: selectedStressField)
        loadPathCache = (selectedIndex, path)
        return path
    }

    /// The load-path overlay's line-segment vertex buffer: two vertices per glyph,
    /// each `[x, y, z, r, g, b, a]` (stride 7) — the world-space endpoints of the
    /// segment centred on the glyph, coloured by the glyph's von Mises stress on the
    /// SHARED scale (same ramp as the M7.viz.1 heatmap, so a hot path reads red).
    /// This is exactly the pos+rgba line layout the Metal ground/line pipeline draws.
    /// Cached on `selectedIndex`.
    public func loadPathSegments(for path: LoadPath) -> [Float] {
        if let c = loadPathSegmentCache, c.index == selectedIndex { return c.verts }
        var out = [Float]()
        out.reserveCapacity(path.glyphs.count * 2 * 7)
        let half = path.segmentLength * 0.5
        for g in path.glyphs {
            let frac = stressFraction(mpa: Double(g.stressMPa))
            let c = ResultsModel.stressColor(fraction: frac)
            let r = Float(c.r), gr = Float(c.g), b = Float(c.b)
            let p0 = g.position - half * g.direction
            let p1 = g.position + half * g.direction
            out.append(p0.x); out.append(p0.y); out.append(p0.z)
            out.append(r); out.append(gr); out.append(b); out.append(1)
            out.append(p1.x); out.append(p1.y); out.append(p1.z)
            out.append(r); out.append(gr); out.append(b); out.append(1)
        }
        loadPathSegmentCache = (selectedIndex, out)
        return out
    }

    // MARK: - load-path FLOW (handoff 070 → Metal): curves, comet frames, epicenters

    /// Seconds for one tail→head traverse of a comet at 1× speed. The per-path
    /// speed multipliers + the user speed slider scale from this.
    public static let flowLoopPeriod: Double = 3.6

    /// The path colour: a fixed deep, saturated red matching the approved "flowing red
    /// arrows" design. The arrows depict the load FLOW (a path); the stress colour lives
    /// in the body + the moving bloom, so the arrows stay a consistent, legible red.
    ///
    /// The green/blue channels are kept LOW on purpose. The comet is drawn with ADDITIVE
    /// premultiplied blending (halo + core + head cone stacked), so the red channel
    /// saturates to 1 fast while any green/blue accumulates on top — a warm red (the old
    /// `0.28, 0.22`) washed the overlapping core/head out to pink/white. Deep red keeps
    /// the tip reading red no matter how many additive layers overlap.
    public static let flowColor = SIMD3<Float>(1.0, 0.12, 0.07)

    private var flowCurveCache: (index: Int, mode: FlowPathMode, curves: [FlowCurve])?
    private var flowSeedCache: (index: Int, seeds: [SIMD3<Float>])?
    private var anchorVoxelCache: AnchorVoxelSet?

    /// The absolute comet tube thickness (world mm), scaled to the part size so it
    /// reads the same on a small bracket and a large beam.
    private var flowBaseRadius: Float {
        let r = selectedMesh?.bounds.radius ?? max(spacing * 8, 1)
        return Swift.max(r * 0.010, spacing * 0.3)
    }
    /// The moving stress bloom's world-mm reach around each arrow head.
    private var flowBloomRadius: Float {
        let r = selectedMesh?.bounds.radius ?? max(spacing * 8, 1)
        return Swift.max(r * 0.28, spacing * 3)
    }

    /// The world-mm start points for the flow curves: the tagged load-group centroids
    /// (`loadLocations`), or — when none were declared (STL / self-weight run) — a
    /// single honest fallback at the most-deflected node of the displacement field
    /// (where the load visibly enters the part). Cached per selection.
    public var flowLoadSeeds: [SIMD3<Float>] {
        if let c = flowSeedCache, c.index == selectedIndex { return c.seeds }
        let seeds: [SIMD3<Float>]
        if viewScenarioSet != nil, let n = viewScenario, let idx = scenarioLoads.indices[n] {
            seeds = idx.filter { loadLocations.indices.contains($0) }.map { loadLocations[$0] }   // ★ THIS scenario's loads
        } else if !loadLocations.isEmpty {
            seeds = loadLocations
        } else if let d = selectedDisplacementField, !d.isEmpty, let m = maxDisplacementPosition(d) {
            seeds = [m]
        } else {
            seeds = []
        }
        flowSeedCache = (selectedIndex, seeds)
        return seeds
    }

    /// The world position of the grid node with the largest displacement magnitude —
    /// the honest "where does load enter" proxy when no load group was tagged.
    private func maxDisplacementPosition(_ d: DisplacementField) -> SIMD3<Float>? {
        var best: Float = -1
        var bestPos: SIMD3<Float>? = nil
        for c in 0...d.nz {
            for b in 0...d.ny {
                for a in 0...d.nx {
                    let mag = simd_length(d.node(a, b, c))
                    if mag > best {
                        best = mag
                        bestPos = d.origin + SIMD3<Float>(Float(a), Float(b), Float(c)) * d.spacing
                    }
                }
            }
        }
        return best > 0 ? bestPos : nil
    }

    /// The prebuilt anchor voxel set for the current run (the `.anchor` mode's terminus).
    /// The declared anchor face centroids (`anchorPoints`) voxelised against the run's
    /// grid — the same grid for every variant, so it is built once and cached. Empty when
    /// no anchors were tagged.
    public var selectedAnchorSet: AnchorVoxelSet {
        if let c = anchorVoxelCache { return c }
        let set = AnchorVoxelSet.build(points: anchorPoints, nx: gridDim.0, ny: gridDim.1,
                                       nz: gridDim.2, origin: gridOrigin, spacing: spacing)
        anchorVoxelCache = set
        return set
    }

    /// The flow curves for the selected variant in the CURRENT mode — one comet path per
    /// load. `.stressPoint`: from each load through the principal-stress field to the
    /// peak hot-spot. `.anchor`: the stress-flux streamline `F = σ·d̂` from each load to
    /// an anchor voxel (the route to ground). Cached per (selection, mode) — the
    /// integration runs once per variant/mode, not per frame. The RESULT type is identical
    /// across modes, so every downstream consumer (comet frames, epicenters, isolation,
    /// renderer, drawer) is mode-blind. Empty when the mode has no usable seeds/target.
    public var selectedFlowCurves: [FlowCurve] {
        if let c = flowCurveCache, c.index == selectedIndex, c.mode == flowMode { return c.curves }
        let curves: [FlowCurve]
        switch flowMode {
        case .stressPoint:
            if let path = selectedLoadPath, !path.isEmpty, let hs = hotSpot, !flowLoadSeeds.isEmpty {
                curves = LoadFlowField.curves(mode: .stressPoint, loadSeeds: flowLoadSeeds,
                                              glyphs: path, hotSpot: hs.position,
                                              stepLength: max(spacing, 1e-3))
            } else {
                curves = []
            }
        case .anchor:
            // The `.anchor` mode needs the load DIRECTIONS (for `σ·d̂`), so it uses the
            // tagged `loadLocations`/`loadDirections` pair directly — NOT the
            // max-deflection fallback (which carries no direction). No loads or no
            // anchors → no route to draw.
            let anchors = selectedAnchorSet
            if let tensor = selectedTensorField, !tensor.isEmpty, !anchors.isEmpty,
               !loadLocations.isEmpty {
                // Step ≈ ½ voxel (Diagnosis 071 §C), the RK4 integration granularity.
                curves = LoadFlowField.curves(mode: .anchor, loadSeeds: loadLocations,
                                              loadDirections: loadDirections, tensor: tensor,
                                              printedGate: selectedStressField, anchors: anchors,
                                              stepLength: max(spacing * 0.5, 1e-3))
            } else {
                curves = []
            }
        }
        flowCurveCache = (selectedIndex, flowMode, curves)
        return curves
    }

    /// Whether the CURRENT mode can produce curves for the selected variant — drives the
    /// mode selector's availability. `.stressPoint` needs a load path + hot-spot;
    /// `.anchor` needs a tensor field, tagged loads, and tagged anchors.
    public var hasAnchorFlow: Bool {
        guard let t = selectedTensorField, !t.isEmpty else { return false }
        return !selectedAnchorSet.isEmpty && !loadLocations.isEmpty
    }

    /// Switch the flow curve family (M7.viz.5). Resets the animation clock + isolation so
    /// the swap reads cleanly from the same camera (the new mode's curves differ in count
    /// and shape). The comet animation, epicenters, body modes, and speed/wiggle are all
    /// preserved — only the curve SOURCE changes.
    public func setFlowMode(_ mode: FlowPathMode) {
        guard mode != flowMode else { return }
        flowMode = mode
        flowIsolate = nil        // curve count/identity changed → show all paths
        flowClock = 0            // restart the comet flow cleanly for the new curves
        // flowCurveCache is keyed on mode, so it rebuilds lazily on next read.
    }

    /// How many flow paths the selected variant has (for the isolate picker).
    public var flowCurveCount: Int { selectedFlowCurves.count }

    /// The indices of the curves currently drawn: the isolated one, or all of them.
    public var visibleFlowCurveIndices: [Int] {
        let curves = selectedFlowCurves
        if let i = flowIsolate, curves.indices.contains(i) { return [i] }
        return Array(curves.indices)
    }

    /// The effective reduced-motion state: the user's static toggle OR the system
    /// setting (the view passes the latter). Freezes the arrows mid-path (clean heads).
    public func flowReduced(reduceMotion: Bool) -> Bool { flowReducedStatic || reduceMotion }

    /// The comet-arrow frames to draw this instant — one per visible curve, animated at
    /// `flowClock`. The view extrudes each into tube geometry (device QA); the frame
    /// math itself is headlessly tested in `LoadFlowTests`.
    public func flowCometFrames(reduceMotion: Bool) -> [CometFrame] {
        let curves = selectedFlowCurves
        guard !curves.isEmpty else { return [] }
        let reduced = flowReduced(reduceMotion: reduceMotion)
        let r = flowBaseRadius
        return visibleFlowCurveIndices.map { i in
            CometArrow.frame(curve: curves[i], style: flowStyle, clock: Float(flowClock),
                             loopPeriod: Float(Self.flowLoopPeriod), speed: flowSpeed,
                             wiggle: flowWiggle, reduced: reduced, baseRadius: r,
                             color: Self.flowColor)
        }
    }

    /// The current arrow-head world positions — the moving stress epicenters the body
    /// bloom follows. One per visible curve.
    public func flowHeadPositions(reduceMotion: Bool) -> [SIMD3<Float>] {
        flowCometFrames(reduceMotion: reduceMotion).map(\.headPosition)
    }

    /// Per-flat-vertex body colours for the flow's "stress" body mode with the MOVING
    /// epicenters blended in: each vertex's true static stress fraction, heated toward
    /// hot near the nearest arrow head (a bloom travelling with the load). Reuses the
    /// exact "drive stress colour from an animation parameter" pattern the flex→stress
    /// coupling uses — the parameter is now arrow position, not a load multiple. This is
    /// a viz layer; the literal Stress chip stays the truthful static readout.
    public func flowStressTints(for mesh: ViewerMesh, field: StressField,
                                heads: [SIMD3<Float>]) -> [SIMD4<Float>] {
        let positions = mesh.flat.positions
        let count = mesh.flat.vertexCount
        let radius = flowBloomRadius
        var out = [SIMD4<Float>](); out.reserveCapacity(count)
        for v in 0..<count {
            let p = SIMD3<Float>(positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2])
            let base = stressFraction(mpa: Double(field.value(at: p)))
            let frac = LoadFlowEpicenter.heatedFraction(base: base, position: p, heads: heads,
                                                        radius: radius, strength: Self.epicenterStrength)
            let c = ResultsModel.stressColor(fraction: frac)
            out.append(SIMD4<Float>(Float(c.r), Float(c.g), Float(c.b), 1))
        }
        return out
    }

    /// How hot the bloom centre pushes a vertex (fraction units) as a head passes — a
    /// cool-blue vertex lifts clear into the warm/hot band, so the travelling bloom is
    /// unmistakable against the static field (device QA: the bloom must visibly move).
    static let epicenterStrength: Double = 0.7

    /// The faint full-path guide polylines (world mm) so a route reads even when the
    /// arrow is elsewhere on it — one flattened `[x,y,z]` list per curve. The view draws
    /// these as dim lines (the selected/isolated one brighter).
    public func flowGuidePolylines() -> [[SIMD3<Float>]] {
        selectedFlowCurves.map { $0.points }
    }

    /// Set the flow travel speed, clamped to the prototype's band.
    public func setFlowSpeed(_ v: Float) { flowSpeed = Swift.min(2.5, Swift.max(0.2, v)) }
    /// Set the flow wiggle amount, clamped to the prototype's band.
    public func setFlowWiggle(_ v: Float) { flowWiggle = Swift.min(2, Swift.max(0, v)) }

    // MARK: ★ the load path as light (his iPad 2026-10-28 — LoadLightFlow.swift)

    /// The light flow for the shown version + scenario, once built (nil while building, or with no load to start from).
    @Published public private(set) var lightFlow: LoadLightFlow?
    /// Where the sweep is (0 … `LoadLightFlow.sweepEnd`).
    @Published public private(set) var lightPhase: Double = 0
    /// ★ Points on each load group's own faces, in the run's load order (`loadLocations`'s groups).
    public var loadSurfacePoints: [[SIMD3<Float>]] = [] {
        didSet { if oldValue != loadSurfacePoints { lightFlowKey = nil } }
    }
    /// Where the light starts: on the loaded faces of the scenario whose fields are shown — the picked one, else the worst
    /// case — never a group's centre (that can be the air between two arms) and never every scenario's loads at once.
    var lightFlowSeeds: [SIMD3<Float>] {
        guard !loadSurfacePoints.isEmpty else { return flowLoadSeeds }
        let shown = viewScenarioSet != nil ? viewScenario : scenarios(for: selected).first(where: \.governs)?.name
        let groups = shown.flatMap { scenarioLoads.indices[$0] } ?? Array(loadSurfacePoints.indices)
        let pts = groups.filter { loadSurfacePoints.indices.contains($0) }.flatMap { loadSurfacePoints[$0] }
        return pts.isEmpty ? flowLoadSeeds : pts
    }
    /// True while a build is running (the motion bar says so).
    @Published public private(set) var lightFlowBuilding = false
    private var lightFlowKey: String?

    /// Build the light flow for the shown version + scenario (once per pair, off the main thread).
    public func prepareLightFlow() {
        let key = "\(selectedIndex)|\(viewScenario ?? "")"
        guard key != lightFlowKey else { return }
        lightFlowKey = key
        lightFlow = nil
        guard let mesh = selectedMesh, let field = selectedStressField else { lightFlowBuilding = false; return }
        let positions = mesh.flat.positions, seeds = lightFlowSeeds
        lightFlowBuilding = true
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let built = LoadLightFlow.build(positions: positions, field: field, seeds: seeds)
            DispatchQueue.main.async {
                guard let self, self.lightFlowKey == key else { return }
                self.lightFlow = built
                self.lightFlowBuilding = false
            }
        }
    }
    public func advanceLightPhase(_ dt: Double, sweepSeconds: Double = 3.2) {
        lightPhase = (lightPhase + dt * Double(LoadLightFlow.sweepEnd) / sweepSeconds)
            .truncatingRemainder(dividingBy: Double(LoadLightFlow.sweepEnd))
    }
    /// The slider's 0…1 is one sweep.
    public var lightPhasePosition: Double { lightPhase / Double(LoadLightFlow.sweepEnd) }
    public func setLightPhasePosition(_ p: Double) { lightPhase = min(1, max(0, p)) * Double(LoadLightFlow.sweepEnd) }

    /// Advance the flow clock by `dt` seconds (called by the view's ticker while the
    /// overlay is on and motion is allowed). Monotonic — the comet math wraps travel
    /// internally, so the clock itself never needs to reset mid-run.
    public func advanceFlowClock(_ dt: Double) {
        guard loadPathOn else { return }
        flowClock += dt
    }

    /// ★ His iPad 2026-10-27: the flow scrubs by hand. The slider's 0…1 is one loop of the clock.
    public var flowLoopPosition: Double {
        let u = (flowClock / Self.flowLoopPeriod).truncatingRemainder(dividingBy: 1)
        return u < 0 ? u + 1 : u
    }
    public func setFlowLoopPosition(_ p: Double) {
        flowClock = min(1, max(0, p)) * Self.flowLoopPeriod
    }

    // MARK: - failure-load prediction (M7.viz.6)

    private var failureCache: (index: Int, pred: FailurePrediction?)?

    /// The displayed variant's failure-load prediction (M7.viz.6). A pure derivation:
    /// `multiplier = yield / peak`, `failureLoad = multiplier × appliedLoad`, at the
    /// hot spot (reusing the viz.2 peak point). Nil when there is no user load to scale
    /// (`appliedLoadKg == 0` — an STL/self-weight run), no stress to peak, or no
    /// material yield to compare against. Cached per selection (the O(N) peak scan runs
    /// once per variant, not per push-scrub frame); the load/unit/infill are constant.
    public var failurePrediction: FailurePrediction? {
        if let c = failureCache, c.index == selectedIndex { return c.pred }
        let pred = computeFailurePrediction()
        failureCache = (selectedIndex, pred)
        return pred
    }

    private func computeFailurePrediction() -> FailurePrediction? {
        // Measure against the EFFECTIVE yield of the printed part at this project's
        // fixed infill (M7.params infill-aware): one honest failure load, not a
        // solid-vs-infill pair. Solid (knockdown 1) reduces to the plain yield/peak.
        // ★ notes25 C3: never for a print file's result — its strength is core's governing margin (`latticeAnswer`); this voxel
        // estimate knocked the struts down for infill at a one-voxel spike ("1.0x / 40 kg")
        guard latticeAnswer == nil, shownLoadKg > 0,
              let field = selectedStressField, let peak = field.peak(),
              let mult = FailureLoad.multiplier(peakMPa: Double(peak.valueMPa),
                                                yieldMPa: effectiveYieldStrengthMPa)
        else { return nil }
        let failKg = mult * shownLoadKg
        let valueLbl = ResultsModel.loadLabel(kg: failKg, unit: loadUnit)
        let descriptor = ResultsModel.infillDescriptor(percent: infillPercent, pattern: infillPattern)
        return FailurePrediction(
            multiplier: mult,
            appliedLoadKg: shownLoadKg,
            failureLoadKg: failKg,
            unit: loadUnit,
            position: peak.position,
            fieldIndex: peak.index,
            peakMPa: Double(peak.valueMPa),
            yieldMPa: yieldStrengthMPa,
            effectiveYieldMPa: effectiveYieldStrengthMPa,
            infillPercent: infillPercent,
            infillKnockdown: infillKnockdown,
            valueLabel: valueLbl,
            headline: descriptor.map { "Holds ~\(valueLbl) at \($0)" } ?? "Holds ~\(valueLbl)",
            subtitle: descriptor.map { "At \($0) infill · yields at the marker" }
                ?? "Solid-print estimate · yields at the marker")
    }

    /// The infill descriptor for a physics label, e.g. "20% gyroid", or nil when the
    /// project prints solid (100 %) — a solid part carries no infill suffix.
    static func infillDescriptor(percent: Int, pattern: String) -> String? {
        percent < 100 ? "\(percent)% \(pattern)" : nil
    }

    /// Whether the selected variant can show a failure prediction (drives the toggle).
    public var hasFailurePrediction: Bool { failurePrediction != nil }

    /// Whether the "push" scrub is available: the failure surface is on AND the variant
    /// carries a displacement field to drive the flex deflection. When there is no
    /// displacement field, the feature degrades gracefully to the number + marker only
    /// (no scrub), rather than failing.
    public var pushActive: Bool { failureOn && hasFlex && hasFailurePrediction }

    /// Toggle the failure-load surface. Mutually exclusive with flex/load-path (they
    /// drive the same viewer deflection/overlay channels); turning it off resets the
    /// push scrub to the current load (1×).
    public func toggleFailure() {
        failureOn.toggle()
        if failureOn { flexOn = false; loadPathOn = false; flexPhase = 0 }
        if !failureOn { pushFactor = 1 }
    }

    /// Set the push scrub, clamped to [1, failure multiplier] (no-op with no
    /// prediction). 1 = the current load; the multiplier = the load that yields.
    public func setPush(factor: Double) {
        guard let fp = failurePrediction else { return }
        pushFactor = min(fp.multiplier, max(1, factor))
    }

    /// The flex exaggeration for the current push position — proportional to load
    /// (linear FEA), reaching the legible max at failure. 0 with no prediction. This is
    /// a STATIC scrub (the position maps straight to a deflection), so it is
    /// reduced-motion-safe by construction — no loop.
    public func pushFlexScale() -> Float {
        guard hasFlex, let fp = failurePrediction else { return 0 }
        return FailureLoad.pushExaggeration(pushFactor: pushFactor, multiplier: fp.multiplier)
    }

    /// Whether the push scrub has reached (or passed) the failure multiplier — the
    /// part yields here, so the marker turns red / a "yields here" label shows.
    public var atFailure: Bool {
        guard let fp = failurePrediction else { return false }
        return pushFactor >= fp.multiplier - 1e-6
    }

    /// The live "push" scrub readout (M7.viz.6b): the current load in the user's units
    /// plus the current multiple, phrased so it reads naturally as the user drags —
    /// e.g. "1180 lb · 1.4× load", ramping to "1915 lb · 3.0× · YIELDS" at/above the
    /// failure multiplier. Pure (position → string), so it is headlessly assertable.
    public func pushReadout(prediction fp: FailurePrediction) -> String {
        let load = ResultsModel.loadLabel(kg: pushFactor * fp.appliedLoadKg, unit: fp.unit)
        let mult = String(format: "%.1f×", pushFactor)
        return atFailure ? "\(load) · \(mult) · YIELDS" : "\(load) · \(mult) load"
    }

    /// Format a kgf load in the given display unit (kg / lbs / N), matching the workspace
    /// weight readout (`ForceModel.formattedWeight`): < 10 → one decimal, ≥ 10 →
    /// rounded integer. Keeps the failure load in the user's current units.
    static func loadLabel(kg: Double, unit: WeightUnit) -> String {
        let v = unit.fromKg(kg)
        let num = v < 10 ? String(format: "%.1f", v) : String(Int(v.rounded()))
        return "\(num) \(unit.label)"
    }

    // MARK: - optimization-history playback (keyframes)

    /// Whether the selected variant carries an optimization history to play back.
    /// Presence-gated (handoff 122): playback keyframes are still NOT serialised over
    /// the wire, so a remote variant carries none and this stays false — but it is now
    /// the empty-keyframes fact that hides the control, not the remote flag, so a
    /// hypothetical future that DID stream keyframes would light up without a new gate.
    public var hasHistory: Bool {
        return !(selectedVariant?.keyframeMeshes.isEmpty ?? true)
    }

    private var keyframeCache: (index: Int, meshes: [ViewerMesh])?

    /// The selected variant's history keyframe meshes (~solid → optimized), built
    /// once per selection. An empty frame (material not yet formed early in a
    /// low-volume rung) becomes an empty ViewerMesh that renders nothing.
    public func keyframes() -> [ViewerMesh] {
        if let c = keyframeCache, c.index == selectedIndex { return c.meshes }
        let ms = (selectedVariant?.keyframeMeshes ?? []).map {
            // Smooth-shade organic playback meshes to match selectedMesh (083).
            ViewerMesh(vertices: $0.vertices, indices: $0.indices, faceIDs: [],
                       smoothShaded: true)
        }
        keyframeCache = (selectedIndex, ms)
        return ms
    }

    /// The keyframe mesh at the current scrub position (0 = first/~solid, 1 =
    /// optimized), or nil when there's no history (fall back to the final mesh).
    public var playbackMesh: ViewerMesh? {
        let ks = keyframes()
        guard !ks.isEmpty else { return nil }
        return ks[ResultsModel.keyframeIndex(playT: playT, count: ks.count)]
    }

    /// Which keyframe a scrub position maps to (nearest frame, clamped).
    public static func keyframeIndex(playT: Double, count: Int) -> Int {
        guard count > 1 else { return 0 }
        let t = min(1, max(0, playT))
        return min(count - 1, max(0, Int((t * Double(count - 1)).rounded())))
    }

    /// Whether Play scrubs THROUGH the optimization-history keyframes (the "watch it
    /// carve out" morph) rather than the static / reveal-slice view. Pure so the
    /// branch is verified headlessly (the M7 /app/ standard); `ResultsScreen.showHistory`
    /// is exactly this call.
    ///
    /// THE FIX ("Stress chip breaks playback"): `stressOn` is deliberately NOT a factor.
    /// It used to suppress the morph (Stress on → the branch fell back to the
    /// slice-reveal viewer), so pressing Play with Stress on sliced instead of morphing.
    /// The morph and the stress overlay now coexist (the tints are sampled per keyframe).
    /// A deflection (flex loop / failure push) or the load-path overlay still shows the
    /// final formed mesh — they animate/annotate it — so they take precedence.
    public static func showsHistoryMorph(hasHistory: Bool, deflectionActive: Bool,
                                         loadPathActive: Bool) -> Bool {
        hasHistory && !deflectionActive && !loadPathActive
    }

    /// Per-flat-vertex stress colors (alpha 1) for `mesh`, sampled from `field`
    /// against the shared scale — the buffer the viewer uploads when stress is on.
    ///
    /// `multiplier` scales the sampled von Mises value before the color lookup so the
    /// heatmap tracks the motion (M7.viz coupling): linear FEA means the stress at a
    /// point scales with the applied load, so the flex loop (0 at rest → 1 at full
    /// deflection) and the failure "push" scrub (1× → the failure multiple) drive the
    /// SAME field warmer/cooler as the geometry moves. `multiplier` 1 is the solved
    /// field as-is (a static stress overlay). See `stressColorMultiplier`.
    public func stressTints(for mesh: ViewerMesh, field: StressField,
                            multiplier: Double = 1) -> [SIMD4<Float>] {
        let positions = mesh.flat.positions
        let count = mesh.flat.vertexCount
        var out = [SIMD4<Float>]()
        out.reserveCapacity(count)
        for v in 0..<count {
            let p = SIMD3<Float>(positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2])
            let frac = stressFraction(mpa: Double(field.value(at: p)) * multiplier)
            let c = ResultsModel.stressColor(fraction: frac)
            out.append(SIMD4<Float>(Float(c.r), Float(c.g), Float(c.b), 1))
        }
        return out
    }

    private var peakToRedCache: (index: Int, value: Double)?

    /// The load multiple that drives the displayed variant's PEAK stress to the TOP of
    /// the shared color scale (fraction 1 → red). When the scale is keyed to the
    /// material yield (M7.viz.1) this is exactly `yield / peak` — i.e. the SAME multiple
    /// the failure "push" reaches at the failure load — so the flex loop can flush to
    /// the identical red at full deflection that the push does. 1 when there is no
    /// field / no peak (nothing to warm). Cached per selection (the O(N) peak scan runs
    /// once per variant, not per flex-loop frame — `stressColorMultiplier` reads it each
    /// frame while flexing).
    public var peakToRedMultiplier: Double {
        if let c = peakToRedCache, c.index == selectedIndex { return c.value }
        let value: Double = {
            guard let field = selectedStressField, let peak = field.peak(),
                  peak.valueMPa > 0, stressScaleMaxMPa > 0 else { return 1 }
            return stressScaleMaxMPa / Double(peak.valueMPa)
        }()
        peakToRedCache = (selectedIndex, value)
        return value
    }

    /// The load multiple currently applied to the base von Mises field for coloring,
    /// so the stress heatmap moves WITH the geometry (M7.viz.2/3/6 coupling). Linear
    /// FEA: the displayed field = base field × this multiplier, recolored against the
    /// SAME yield scale.
    ///   • Failure "push" active → the push scrub `pushFactor` (1× → the failure
    ///     multiple): as the user drives toward failure the body flushes to red, and
    ///     at the multiple the peak voxel reaches exactly yield (fraction 1 → red).
    ///   • Flex loop active → the deflection `flexAmplitude` (0 at rest → 1 at full
    ///     deflection) SCALED by `peakToRedMultiplier`, so the body flushes blue → red →
    ///     blue as it wobbles — the SAME coupling the failure push uses (at full
    ///     deflection the peak voxel reaches the top of the scale, exactly like a push to
    ///     failure). Without this scale the flex loop only ever reached the solved 1×
    ///     field, which for a part comfortably below yield reads as a flat, unchanging
    ///     blue — the "flex doesn't recolor" bug. Reduced-motion pins amplitude 1 (the
    ///     static full-deflection frame shows the peak at red).
    ///   • Neither → 1 (the solved field as-is, a static stress overlay).
    public func stressColorMultiplier(reduceMotion: Bool) -> Double {
        if pushActive { return pushFactor }
        if flexOn && hasFlex { return flexAmplitude(reduceMotion: reduceMotion) * peakToRedMultiplier }
        return 1
    }

    // MARK: - Intents

    /// Select a tab. Resets the morph to fully-formed (design `pick` → playT 1).
    /// Marks the selection as user-chosen, so streaming variants no longer move it.
    public func select(_ index: Int) {
        guard tabs.indices.contains(index) else { return }
        userSelected = true
        selectedIndex = index
        playT = 1
        playing = false
        flexPhase = 0   // the new variant's flex loop starts from rest
        loadPathPhase = 0   // …and the load-path flow restarts
        flowClock = 0   // …and the redesigned comet flow restarts
        flowIsolate = nil   // …back to all paths for the new variant
        pushFactor = 1  // …and the push scrub resets to the current load
    }

    public func toggleStress() { stressOn.toggle() }

    /// Scrub the morph; clamps to [0, 1] and pauses (a manual scrub stops playback).
    public func scrub(to t: Double) {
        playT = min(1, max(0, t))
        playing = false
    }

    /// Play/pause the morph. Starting from the end restarts from 0.
    public func togglePlay() {
        if !playing && playT >= 1 { playT = 0 }
        playing.toggle()
    }

    /// Advance the morph by `dt` in [0,1] units (called by the view's timer while
    /// `playing`); stops at 1.
    public func advance(_ dt: Double) {
        guard playing else { return }
        playT = min(1, playT + dt)
        if playT >= 1 { playing = false }
    }

    // MARK: - Stress overlay color ramp

    /// A von Mises value (MPa) mapped to [0, 1] against the shared scale.
    public func stressFraction(mpa: Double) -> Double {
        stressScaleMaxMPa > 0 ? min(1, max(0, mpa / stressScaleMaxMPa)) : 0
    }

    /// The legend for the stress overlay (M7.viz.1): names the material and the yield
    /// value the scale is keyed to (green ≈ comfortably below yield → red = at/above
    /// yield). In the no-material fallback it is honest that the scale is relative.
    public var stressLegend: StressLegend {
        // M7.params infill-aware: the scale is keyed to the printed part's EFFECTIVE
        // yield (yield × knockdown), so red means "at the limit of the part that
        // actually prints." A sparse infill annotates the caption (e.g. "at 20%
        // gyroid"); solid is unchanged.
        let effective = effectiveYieldStrengthMPa
        let scaled = effective > 0
        let yieldText = ResultsModel.mpaLabel(effective)
        let name = materialName.isEmpty ? "Material" : materialName
        let infill = ResultsModel.infillDescriptor(percent: infillPercent, pattern: infillPattern)
        let caption: String
        if scaled {
            let base = "\(name) · scaled to \(yieldText) yield"
            caption = infill.map { "\(base) at \($0)" } ?? base
        } else {
            caption = "Relative scale (no material limit)"
        }
        return StressLegend(
            materialName: materialName,
            yieldStrengthMPa: effective,
            scaledToYield: scaled,
            caption: caption,
            minLabel: "0",
            maxLabel: scaled ? "\(yieldText) (yield)" : "peak")
    }

    /// Format a stress value in MPa for the legend, e.g. "55 MPa" (yields are whole
    /// MPa in materials.json).
    static func mpaLabel(_ v: Double) -> String { String(format: "%.0f MPa", v) }

    /// The displayed variant's hot spot (M7.viz.2): the single highest-stress point,
    /// its value, and its margin (value ÷ yield). Nil when the selected variant has
    /// no stress field or carries no stress (nothing to call out). Uses the SAME
    /// yield the M7.viz.1 scale is keyed to.
    public var hotSpot: HotSpot? {
        // ★ notes25 C3: a print file's worst place is core's (`latticeAnswer.place`), never the voxel field's spike
        guard latticeAnswer == nil, let field = selectedStressField, let peak = field.peak() else { return nil }
        let value = Double(peak.valueMPa)
        // M7.params infill-aware: the "% of yield" is measured against the printed
        // part's EFFECTIVE yield (yield × knockdown), so it agrees with the failure
        // multiplier and the stress scale. Solid (knockdown 1) is the plain fraction.
        let y = effectiveYieldStrengthMPa
        let frac = y > 0 ? value / y : 0
        return HotSpot(
            valueMPa: value,
            yieldStrengthMPa: y,
            margin: frac,
            position: peak.position,
            fieldIndex: peak.index,
            valueLabel: ResultsModel.mpaLabel(value),
            marginLabel: ResultsModel.hotSpotMarginLabel(fractionOfYield: frac, hasYield: y > 0))
    }

    /// Phrase the hot spot's margin (value ÷ yield). Below yield → "N% of yield"; at
    /// or above the limit → the honest "at/above yield (N%)"; no material limit → a
    /// plain "peak stress" (there is no yield to compare against).
    static func hotSpotMarginLabel(fractionOfYield f: Double, hasYield: Bool) -> String {
        guard hasYield else { return "peak stress" }
        let pct = Int((f * 100).rounded())
        return f >= 1 ? "at/above yield (\(pct)%)" : "\(pct)% of yield"
    }

    /// The design's stress gradient (the conic legend on the Stress toggle):
    /// blue → cyan → green → yellow → red, evenly spaced. `fraction` is clamped.
    public static func stressColor(fraction: Double) -> RGBA {
        // #1c3caa, #00aadc, #3cbe6e, #fadc3c, #ff4632 (0–255 components).
        let stops: [(Double, Double, Double)] = [
            (28, 60, 170), (0, 170, 220), (60, 190, 110), (250, 220, 60), (255, 70, 50),
        ]
        let x = min(1, max(0, fraction)) * Double(stops.count - 1)
        let i = min(stops.count - 2, Int(x))
        let t = x - Double(i)
        let a = stops[i], b = stops[i + 1]
        return RGBA(a.0 + (b.0 - a.0) * t, a.1 + (b.1 - a.1) * t, a.2 + (b.2 - a.2) * t)
    }

    // MARK: - Builders (pure)

    /// - Parameter knockdown: the Gibson-Ashby infill knockdown (1.0 solid). The
    ///   core reports SOLID margins (it applies the knockdown only at its acceptance
    ///   gate — minimize_plastic.cpp), so the DISPLAYED strength/margin readouts
    ///   (worst-case margin, layer-shear classification) are knocked down here to the
    ///   printed part's infill, consistently with the failure load + hot spot.
    static func buildTabs(_ variants: [OptimizeVariant], voxelVolumeMM3: Double,
                          knockdown: Double = 1, remote: Bool = false) -> [ResultVariantVM] {
        // *** THE RECOMMENDATION RANKS THE OBJECT THAT WOULD ACTUALLY BE EXPORTED
        // (task 2026-08-08-lattice-variant-margin-tolerance, S2). ***
        //
        // The rule used to be `variants.count - 1` — the last accepted rung, i.e.
        // the lightest SOLID. PR 311 measured what that costs once a lattice
        // exists: on the maintainer's own run the latticed masses run OPPOSITE to
        // the solid ones (215.2 g at rung 0.68 rising to 246.4 g at rung 0.26), so
        // the lightest solid carried the HEAVIEST of his four latticed objects —
        // 31.22 g, 12.7 %, for following the recommendation. He ruled: rank by
        // mass, because the point is dropping mass and more lattice is lighter.
        //
        // So a rung is ranked on the object it would PRINT — its accepted lattice
        // where it has one, its solid otherwise — and the recommendation is the
        // lightest of those, on that object's own tab.
        let choice = recommendation(variants)
        var tabs: [ResultVariantVM] = []
        for (i, v) in variants.enumerated() {
            let solidRecommended = (i == choice?.variantIndex && choice?.isLatticed == false)
            tabs.append(solidTab(v, variantIndex: i, tabIndex: tabs.count,
                                 isRecommended: solidRecommended,
                                 voxelVolumeMM3: voxelVolumeMM3,
                                 knockdown: knockdown, remote: remote))
            // THE RUNG'S OTHER OBJECT (task 2026-08-07-lattice-variants-on-screen).
            // Right beside its solid, because that is where the comparison the
            // user is making actually happens — 360 g against 246 g — and because
            // the variant list is where he already looks. No new page.
            if let alt = v.latticeAlternative {
                let latticeRecommended =
                    (i == choice?.variantIndex && choice?.isLatticed == true)
                tabs.append(latticedTab(alt, of: tabs[tabs.count - 1],
                                        variantIndex: i, tabIndex: tabs.count,
                                        isRecommended: latticeRecommended))
            }
        }
        return tabs
    }

    /// THE OBJECT ONE RUNG WOULD ACTUALLY PRINT, and what it weighs.
    public struct PrintedObject: Equatable, Sendable {
        /// Position in the accepted ladder (heaviest solid first).
        public let variantIndex: Int
        /// True when the rung's lattice is what would be exported.
        public let isLatticed: Bool
        public let massGrams: Double
    }

    /// One entry per accepted rung, in ladder order.
    ///
    /// *** THE ACCEPTANCE CONDITION IS NOT OPTIONAL. *** A rung's lattice counts as
    /// the printable object only when its OWN composite certification accepted it.
    /// That verdict is core's `lattice_accepted` — `a.accepted && finish_certified`
    /// at `core/src/cli/run_job.cpp:2171`, where `a` is the LATTICED certification
    /// solve (`run_job.cpp:1677`) and `finish_certified` refuses a shell-less
    /// "skin" finish — and it reaches here on the per-variant receipt
    /// (`LatticeVariantAlternative.receiptFacts`, preferred) or on the rung's
    /// `LATTICE …` checkpoint line (`lattice_accepted=1`,
    /// `LatticeCheckpoint.parse`). It is NEVER the rung's own `accepted`: a rung
    /// whose solid passes can produce a lattice that does not.
    ///
    /// A lattice with no readable mass (receipt unreachable → 0 g, rendered "n/a")
    /// is not a 0 g object and does not displace its solid.
    public var printedObjectPerRung: [PrintedObject] {
        ResultsModel.printedObjects(accepted)
    }

    static func printedObjects(_ variants: [OptimizeVariant]) -> [PrintedObject] {
        variants.enumerated().map { i, v in
            if let alt = v.latticeAlternative, alt.accepted, alt.massGrams > 0 {
                return PrintedObject(variantIndex: i, isLatticed: true,
                                     massGrams: alt.massGrams)
            }
            return PrintedObject(variantIndex: i, isLatticed: false,
                                 massGrams: v.massGrams)
        }
    }

    /// The lightest printed object across the ladder, or nil when there is nothing
    /// to recommend.
    ///
    /// *** WHY THIS CAN DECLINE TO RANK BY MASS. *** A remote run whose `fields.bin`
    /// scalars never arrived carries `massGrams == 0` on every solid variant, and
    /// 0 g would win every comparison — recommending the variant we know least
    /// about. When any rung's printed object has no real mass, the rule falls back
    /// to the ladder's own ordering (the last accepted rung), which is what it has
    /// always been and is still true when no lattice exists.
    ///
    /// Ties go to the LATER rung, so a run whose masses are all equal — and every
    /// run with no lattice, where the solid masses descend down the ladder —
    /// recommends exactly what it recommended before.
    static func recommendation(_ variants: [OptimizeVariant]) -> PrintedObject? {
        guard !variants.isEmpty else { return nil }
        let printed = printedObjects(variants)
        guard printed.allSatisfy({ $0.massGrams > 0 }) else {
            return PrintedObject(variantIndex: variants.count - 1, isLatticed: false,
                                 massGrams: variants[variants.count - 1].massGrams)
        }
        return printed.reduce(printed[0]) { best, p in
            p.massGrams <= best.massGrams ? p : best
        }
    }

    /// WHICH OBJECT IS BEING RECOMMENDED, in the words the screen uses (S2(c)).
    ///
    /// "−47%, 360 g" and "−20%, 215 g latticed" are different recommendations, and
    /// a badge alone does not distinguish them. This names the object, its mass and
    /// the rung it came off — and, when the rung's other object differs, what
    /// following that one instead would weigh.
    public var recommendationLine: String? {
        guard let choice = ResultsModel.recommendation(accepted),
              let tab = tabs.first(where: { $0.isRecommended }) else { return nil }
        let noun = choice.isLatticed ? "latticed" : "solid"
        // ★ notes25 C3: a print file's result IS the latticed part ("the solid object" said the opposite)
        var line = (reportBlocks?.printFile != nil ? "Recommended: the latticed part of result \(tab.rungLabel), "
                                         : "Recommended: the \(noun) object of result \(tab.rungLabel), ")
            + "\(ResultsModel.massLabel(choice.massGrams))"
        // The rung's OTHER object, when there is one, so the number on the screen
        // is never mistaken for the one it is not.
        let alt: Double? = choice.isLatticed
            ? accepted[choice.variantIndex].massGrams
            : accepted[choice.variantIndex].latticeAlternative
                .flatMap { $0.accepted && $0.massGrams > 0 ? $0.massGrams : nil }
        if let other = alt, abs(other - choice.massGrams) > 0.05 {
            let otherNoun = choice.isLatticed ? "solid" : "latticed"
            line += " · the same result's \(otherNoun) is \(ResultsModel.massLabel(other))"
        }
        return line
    }

    /// The latticed object's tab: its OWN mass, its OWN verdict, its OWN margin.
    /// Everything a solid tab derives from the voxel field is deliberately absent
    /// rather than copied across — a latticed object's support estimate, stress
    /// peak and min-feature count are not the solid's, and the run does not measure
    /// them for it.
    private static func latticedTab(_ alt: LatticeVariantAlternative,
                                    of solid: ResultVariantVM,
                                    variantIndex: Int,
                                    tabIndex: Int,
                                    isRecommended: Bool) -> ResultVariantVM {
        ResultVariantVM(
            index: tabIndex, variantIndex: variantIndex, kind: .latticed,
            latticeAlternative: alt,
            achievedVolumeFraction: solid.achievedVolumeFraction,
            savingsPercent: solid.savingsPercent,
            savingsLabel: solid.savingsLabel,
            massGrams: alt.massGrams,
            massLabel: massLabel(alt.massGrams),
            // Support is estimated from the SOLID variant's overhang voxels. The
            // latticed object is a different shape, so that number does not
            // describe it; "n/a" here is the honest answer, not a gap to fill.
            supportCm3: 0, supportLabel: ResultsModel.massNA,
            orientation: solid.orientation, tiltDegrees: solid.tiltDegrees,
            orientationSummary: solid.orientationSummary,
            // Layer shear classifies the INTERLAYER margin, and the latticed
            // object's composite certification reports one worst case, not the
            // in-plane/interlayer split. Left unclassified rather than inheriting
            // the solid's.
            layerShear: .unknown,
            maxStressMPa: 0,
            // The composite certification's own worst case for the LATTICED
            // object. Not knocked down: the infill knockdown models a sparse
            // slicer infill inside solid walls, and this object's interior is an
            // explicit certified lattice, not slicer infill — applying it would
            // discount the same porosity twice.
            worstCaseMargin: alt.margin,
            minFeatureViolations: 0, minFeatureWarning: "",
            isRecommended: isRecommended,
            isGrowth: solid.isGrowth, addedMaterial: nil,
            growthLabel: solid.growthLabel, growthPercent: solid.growthPercent,
            rungLabel: solid.headlineLabel,
            latticeAccepted: alt.accepted)
    }

    /// "−30%": the material a solid result saves against the part (its tab's `savingsLabel`).
    nonisolated static func savingsLabel(_ v: OptimizeVariant) -> String {
        "\u{2212}\(Int(((1 - v.achievedVolumeFraction) * 100).rounded()))%"
    }

    /// "+48%": the material a growth rung adds (its tab's `growthLabel`).
    nonisolated static func growthLabel(_ v: OptimizeVariant) -> String {
        "+\(Int(((v.achievedVolumeFraction - 1) * 100).rounded()))%"
    }

    /// ★ B5 (Q1): a solid result's headline as its tab shows it (`headlineLabel`): added on a growth rung, else saved. Off the
    /// main thread too (the Library reads it while it decodes a version's results).
    nonisolated static func headline(_ v: OptimizeVariant) -> String {
        v.addedMaterial != nil ? growthLabel(v) : savingsLabel(v)
    }

    private static func solidTab(_ v: OptimizeVariant, variantIndex i: Int,
                                 tabIndex: Int, isRecommended: Bool,
                                 voxelVolumeMM3: Double, knockdown: Double,
                                 remote: Bool) -> ResultVariantVM {
            let savings = 1 - v.achievedVolumeFraction
            let pct = Int((savings * 100).rounded())
            // ── GROWTH (task 2026-08-03-growth-ladder) ──────────────────────
            // A growth rung prints MORE than the part, so `achieved` exceeds 1 and
            // `savings` goes negative. Read on the reduction scale that renders as
            // "−−48%": broken, and backwards about the one thing the user asked
            // for. So the tab flips to "+48% added". The variant is growth iff the
            // core measured added material for it — the core's own flag, not a
            // guess from the sign of a fraction.
            let isGrowth = v.addedMaterial != nil
            let growthPct = Int(((v.achievedVolumeFraction - 1) * 100).rounded())
            let cm3 = Double(v.supportVolumeVoxels) * voxelVolumeMM3 / 1000.0
            // Handoff 122: mass + support now arrive over the wire (fields.bin) for a
            // remote run too. Gate their labels on the SCALAR BLOCK actually being
            // present, not on the remote flag — a real printed part always weighs > 0,
            // and a fields-less remote variant is left at 0 (support voxels 0 is a
            // legitimate "minimal", so mass is the honest presence signal for both).
            // Present → the real figure (local OR fetched-remote); a remote run WITHOUT
            // it → n/a computed-on-Mac; otherwise the 111 invariant ("n/a", not 0.0 g).
            let hasScalars = v.massGrams > 0
            let realSupport = cm3 <= 0.05 ? "minimal" : String(format: "%.1f cm³", cm3)
            let supportLabel = hasScalars ? realSupport
                                          : (remote ? ResultsModel.remoteNA : realSupport)
            let tilt = tiltFromVertical(v.orientation)
            let growthLabel = Self.growthLabel(v)
            let savingsLabel = Self.savingsLabel(v)
            return ResultVariantVM(
                index: tabIndex, variantIndex: i, kind: .solid,
                latticeAlternative: nil,
                achievedVolumeFraction: v.achievedVolumeFraction,
                savingsPercent: pct,
                savingsLabel: savingsLabel,
                massGrams: v.massGrams,
                massLabel: hasScalars ? massLabel(v.massGrams)
                                      : (remote ? ResultsModel.remoteNA : massLabel(v.massGrams)),
                supportCm3: cm3,
                supportLabel: supportLabel,
                orientation: v.orientation,
                tiltDegrees: tilt,
                orientationSummary: orientationSummary(tiltDegrees: tilt, supportCm3: cm3,
                                                       supportLabel: supportLabel,
                                                       remote: !hasScalars),
                // ★ #362 (12-11): an interlayer margin of exactly 0 is UNSTATED — core's is (knockdown × yield) / tension, both
                // checked > 0, so it is never 0 (no tension is infinite); 0 is only a reader's default. Unknown ("n/a", no
                // check), never "Layers may split"; every stated number classifies as before.
                layerShear: v.interlayerMargin == 0 ? .unknown : LayerShear.classify(interlayerMargin: v.interlayerMargin * knockdown),
                maxStressMPa: v.maxStressMPa,
                // ★ release 26 (his 11-29, "one number"): core's margin_effective when the run carried it; else today's
                // raw x knockdown (a lattice print file passes knockdown 1 and shows core's governing margin instead)
                worstCaseMargin: v.marginEffective ?? v.worstCaseMargin * knockdown,
                minFeatureViolations: v.minFeatureViolations,
                minFeatureWarning: v.minFeatureWarning,
                isRecommended: isRecommended,
                isGrowth: isGrowth,
                addedMaterial: v.addedMaterial,
                growthLabel: growthLabel,
                growthPercent: growthPct,
                rungLabel: isGrowth ? growthLabel : savingsLabel,
                latticeAccepted: nil)
    }

    /// Angle (whole degrees) of a build direction away from vertical (+Z), folded
    /// into [0, 90] since a direction and its negation define the same layer planes.
    static func tiltFromVertical(_ d: SIMD3<Double>) -> Int {
        let len = simd_length(d)
        guard len > 1e-9 else { return 0 }
        let a = acos(min(1, max(-1, d.z / len))) * 180 / Double.pi
        return Int(min(a, 180 - a).rounded())
    }

    static func massLabel(_ g: Double) -> String {
        // Display invariant (handoff 111): a zero / non-positive mass is unknown, not
        // "0.0 g" — a physical part never weighs zero. Render n/a instead so no chip,
        // caption or export ever shows a dishonest 0.0 g.
        guard g > 0 else { return massNA }
        if g >= 1000 { return String(format: "%.2f kg", g / 1000) }
        if g >= 10 { return String(format: "%.0f g", g) }
        return String(format: "%.1f g", g)
    }

    /// The recommended-orientation sentence — tilt + support, NO print time
    /// (DECISIONS 2026-07-11 chose (b) omit).
    static func orientationSummary(tiltDegrees tilt: Int, supportCm3 cm3: Double,
                                   supportLabel: String, remote: Bool = false) -> String {
        // ★ notes27 (his print orientation, SPEC 2b): no "load paths align with the layer direction" — nothing computes it
        let base = tilt <= 6 ? "Print upright." : "Tilt \(tilt)° from vertical."
        // The orientation itself is in the report (valid for a remote run); only the
        // support estimate is unavailable, so omit that clause rather than claim a
        // support figure the worker didn't compute (097).
        if remote { return base + " Support estimate computed on Mac." }
        let support = cm3 <= 0.05 ? "Minimal supports needed." : "Est. \(supportLabel) support under overhangs."
        return base + " " + support
    }
}

/// ★ Each load scenario's loads, by scenario name (the workspace fills it; Results reads it).
public struct ResultsScenarioLoads: Equatable, Sendable {
    /// Indices into the run's load list (`loadLocations` order).
    public var indices: [String: [Int]] = [:]
    /// The scenario's total load, kg.
    public var kg: [String: Double] = [:]
    public init(indices: [String: [Int]] = [:], kg: [String: Double] = [:]) { self.indices = indices; self.kg = kg }
}
