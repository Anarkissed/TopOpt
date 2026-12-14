// LatticeAnchorSkin.swift — release 27 item 3: THE FIXED-FACE SKIN BY DEFAULT (the owner's decision 11-29; LatticeReview's spec,
// final answers 11-30 13:12Z).
//
// In a LATTICE job every face of a Topology Anchor group is solid one lattice cell deep, the way a protected face is: the face
// that is bolted down prints solid. Per anchor group he may switch it off (how he lattices up to a fixed face) or type its
// depth. Lattice-list projects only (Structural / Aesthetic, and Organic's print file); Flexible is untouched, and a plain
// Topology run carries none of it.
//
//   THE DEPTH D (answer 1) — the largest cell the run may lay at that face, from what the job already carries; no core change:
//     · the job's cell: a fixed cell's `cell_mm`, else the top of its swept window `cell_max_mm` (Auto on Structural is always
//       swept, LatticeAutoPosture.applied) — read off `latticeRunSpec`, the spec the request carries;
//     · a per-face cell: the largest `selectableCellMM` among the include regions that name the face, else the job's cell;
//     · capped: where an include names the face, D is at most half that include's declared depth;
//     · Organic: the slab default, `paintDepthMM` (answer 4).
//   A depth he typed is used as it is. No "reaches" test: every fixed face gets it (where no lattice reaches, it changes nothing).
//   THE OLD JOB (answer 5a): a No-lattice face region per fixed face at D (ProjectModel.latticeAnchorSkinRegions) and a
//     `face_protections` entry at the DEEPEST face region naming the face — core's depth tie (job.cpp:3015-3049) — only on a
//     request that carries the lattice (AppModel.makeRunRequest).
//   THE NEW ENGINE (answer 5b): a Protect skin (`s.protect`) at D — core's rule D5, solid to its depth whatever else covers the
//     point (domain.cpp: checked before every region); a No-lattice region would lose its face to a deeper Lattice prism on the
//     same plane (D6), so it is the skin, not `region_no_lattice`.
//   STORED (answer 2): deviations only — `LatticeSettings.anchorSkinOff` / `anchorSkinDepthMM`, by the anchor group's id.
//   ★ release 29 item 1 (LatticeReview's spec, approved 12-01): Topology's Protect plays no part. An Anchor face or piece that
//     Protect also holds gets the skin at D like any other — no Protect skip, no max(D, Protect depth) — in both engines (the
//     Lattice stage reads only Topology's loads and anchors: ProjectModel.latticeReadsProtect).
//   ★ release 29 (the reviewer's fork 2, 12-09, (a)): save Topology's own Optimize that carries the lattice ("Optimize, then
//     lattice"), which is Topology's run, started where his Protect is set: it reads release 28's plan, byte for byte
//     (`topologyProtect`: a whole face Protect holds keeps Protect, a piece it holds at max(D, his Protect depth)).

import Foundation
import TopOptKit

public enum LatticeAnchorSkin {
    /// The skin's group in the old job's emission only (its keys never reach a row): a fixed id, so the job is stable.
    static let groupID = UUID(uuidString: "50E7EC70-0000-4000-8000-000000000002")!
    /// The selectable key the emission gives the skin's prism on `face`.
    static func key(_ face: FaceID) -> String { LatticeSelectableRef.face(group: groupID, face: face).key }
    /// The selectable key the emission gives the skin's prisms over Edit faces piece `region`.
    static func key(region: RegionID) -> String { LatticeSelectableRef.region(group: groupID, region: region).key }
    /// Whether `key` names Edit faces region `region`, in any group ("r:<group>:<region>").
    static func names(_ key: String?, region: RegionID) -> Bool {
        guard let key else { return false }
        return key.hasPrefix("r:") && key.hasSuffix(":\(region)")
    }
    /// The thinnest skin (mm): the emission's own floor on a face prism's depth.
    public static let minDepthMM = 0.1
    /// A typed depth's bounds (mm): a slab depth's.
    public static let typedRange: ClosedRange<Double> = LatticeSlabDepth.minMM ... LatticeSlabDepth.maxMM
    /// TEST CONTROL: the rule before release 27 — no skin on a fixed face.
    nonisolated(unsafe) public static var controlNoSkin = false
}

/// The skin's words on Lattice Setup (captions of five words or fewer; the detail is the (i)'s).
public enum LatticeAnchorSkinCopy {
    public static let title = "Solid skin"
    public static let depth = "Skin depth"
    public static let infoLabel = "About Solid skin"
    public static let info = "A solid layer one lattice cell deep on the faces that hold the part, so the bolted face prints "
        + "solid. Type a depth to change it. Switch it off to let the lattice reach the face."
}

/// One fixed face the skin covers, at its depth.
public struct LatticeAnchorSkinFace: Equatable, Sendable {
    public let group: UUID
    public let face: FaceID
    public let depthMM: Double
}

/// One fixed Edit faces piece (a cut region, or a union of pieces) the skin covers, at its depth.
public struct LatticeAnchorSkinPiece: Equatable, Sendable {
    public let group: UUID
    public let region: RegionID
    public let depthMM: Double
}

/// The default depth's inputs, read once (answer 1).
public struct LatticeAnchorSkinRule: Equatable, Sendable {
    /// Organic: one depth for every face (the slab default); nil on Structural.
    public var organicMM: Double?
    /// The largest cell the run may lay: the job's fixed cell, else the top of its window.
    public var cellMM: Double
    /// Per face: the largest per-face cell among the include regions that name it.
    public var faceCellMM: [FaceID: Double] = [:]
    /// Per face: half the shallowest include that names it.
    public var capMM: [FaceID: Double] = [:]

    public func depthMM(_ f: FaceID) -> Double {
        if let o = organicMM { return o }
        var d = faceCellMM[f] ?? cellMM
        if let c = capMM[f] { d = Swift.min(d, c) }
        return Swift.min(FaceProtection.maxDepthMM, Swift.max(LatticeAnchorSkin.minDepthMM, d))
    }
}

/// The protections `faceProtectionSpecs` returns, as one name.
public typealias FaceProtectionSpecs = (faceIDs: [Int], depthMM: Double, depthsMM: [Double],
                                        regionIDs: [RegionID], regionDepthsMM: [Double], viewerFaceIDs: [FaceID])

extension ProjectModel {

    /// Lattice-list projects only (Flexible keeps its bytes).
    var anchorSkinApplies: Bool { usesLatticeList && !LatticeAnchorSkin.controlNoSkin }

    /// Topology's Anchor groups, in order — the groups a skin belongs to.
    public var latticeAnchorSkinGroups: [SelectionGroup] {
        selection.groups.filter { force.kind(for: $0.id).isAnchor }
    }

    /// Whether an anchor group's skin is on (on unless he switched it off).
    public func latticeAnchorSkinIsOn(_ group: UUID) -> Bool { !lattice.anchorSkinOff.contains(group) }

    /// Switch an anchor group's skin. Only OFF is stored (the default is on).
    public func setLatticeAnchorSkin(_ group: UUID, on: Bool) {
        if on { lattice.anchorSkinOff.remove(group) } else { lattice.anchorSkinOff.insert(group) }
    }

    /// The depth he typed for a group, or nil (the default).
    public func latticeAnchorSkinTypedDepthMM(_ group: UUID) -> Double? { lattice.anchorSkinDepthMM[group] }

    /// The group's skin depth as its row shows it: his, else the default (its deepest face's D).
    public func latticeAnchorSkinDepthMM(group: UUID) -> Double {
        lattice.anchorSkinDepthMM[group] ?? latticeAnchorSkinDefaultDepthMM(group: group)
    }

    /// The group's default depth: the deepest D among its faces (the job's cell when it has no whole face).
    public func latticeAnchorSkinDefaultDepthMM(group: UUID, main: LatticeRegionEmission.Result? = nil) -> Double {
        let rule = latticeAnchorSkinRule(main: main)
        let faces = selection.groups.first { $0.id == group }.map(anchorSkinWholeFaces) ?? []
        return faces.map(rule.depthMM).max() ?? (rule.organicMM ?? rule.depthMM(-1))
    }

    /// Type a group's depth (mm); nil, or the default itself, goes back to the default — only a deviation is stored.
    public func setLatticeAnchorSkinDepthMM(_ group: UUID, mm: Double?) {
        guard let v = mm, v.isFinite, v > 0 else { lattice.anchorSkinDepthMM[group] = nil; return }
        let d = Swift.min(LatticeAnchorSkin.typedRange.upperBound, Swift.max(LatticeAnchorSkin.typedRange.lowerBound, v))
        if abs(d - latticeAnchorSkinDefaultDepthMM(group: group)) < 1e-9 { lattice.anchorSkinDepthMM[group] = nil }
        else { lattice.anchorSkinDepthMM[group] = d }
    }

    /// A group's whole faces: its faces and the members of its uncut regions (the rule a whole-face reading takes: the skin's,
    /// and the faces a lattice group names, `latticeRoleWholeFaces`).
    func anchorSkinWholeFaces(_ g: SelectionGroup) -> [FaceID] {
        var out: [FaceID] = []
        var seen = Set<FaceID>()
        for f in g.faces where seen.insert(f).inserted { out.append(f) }
        for rid in g.regionIDs {
            guard let r = faceRegions.region(rid), r.cuts.isEmpty, r.parts.isEmpty else { continue }
            for f in latticeRegionMembers(rid) ?? [] where seen.insert(f).inserted { out.append(f) }
        }
        return out
    }

    /// The default depth's inputs (answer 1). `main`: the job's lattice regions without keeps or skins
    /// (`latticeJobMainRegions`), read here when not given.
    public func latticeAnchorSkinRule(main given: LatticeRegionEmission.Result? = nil) -> LatticeAnchorSkinRule {
        if lattice.isOrganic { return .init(organicMM: lattice.paintDepthMM, cellMM: lattice.paintDepthMM) }
        let main = given ?? latticeJobMainRegions()
        var rule = LatticeAnchorSkinRule(organicMM: nil, cellMM: latticeAnchorSkinCellMM(main: main))
        for r in main.regions where r.role == .include {
            guard let f = r.rawFaceID else { continue }
            if let k = r.selectableKey, let c = lattice.selectableCellMM[k], c.isFinite, c > 0 {
                rule.faceCellMM[f] = Swift.max(rule.faceCellMM[f] ?? 0, c)
            }
            if r.kind == .face, r.depthMM > 0 { rule.capMM[f] = Swift.min(rule.capMM[f] ?? .infinity, r.depthMM / 2) }
        }
        return rule
    }

    /// The largest cell the run may lay, as the job carries it: a fixed cell's `cell_mm`, else the swept window's top
    /// `cell_max_mm` — off the spec the request sends. With no lattice block (or Fit, whose cell core derives per region),
    /// the settings as Auto resolves them: the fixed cell, else the window's top.
    func latticeAnchorSkinCellMM(main: LatticeRegionEmission.Result) -> Double {
        if let spec = latticeRunSpec(emission: main) {
            if spec.cellSizeMode == LatticeCellSizeMode.swept.rawValue, spec.cellMaxMM > 0 { return spec.cellMaxMM }
            if spec.cellSizeMode == LatticeCellSizeMode.fixed.rawValue, spec.cellMM > 0 { return spec.cellMM }
        }
        let includes = main.regions.filter { $0.role == .include }
        let l = LatticeAutoPosture.applied(to: lattice, includeRegionCount: includes.count,
                                          regionWidthsMM: includes.map(\.depthMM),
                                          lineWidthMM: printParams.strutLineWidthMM)
        return l.cellSizeMode == .fixed ? l.cellMM : l.cellMaxMM
    }

    /// The anchor groups whose skin this run lays: on, and not left out of the lattice run — a group switched off in
    /// Lattice Setup leaves the run's holds (`latticeLeftOutGroups`), so the run does not fix those faces (#362's review 1).
    var anchorSkinActiveGroups: [SelectionGroup] {
        let left = latticeLeftOutGroups
        return latticeAnchorSkinGroups.filter { latticeAnchorSkinIsOn($0.id) && !left.contains($0.id) }
    }

    /// A group's Edit faces pieces: its regions that are cut or a union of pieces (its whole faces are `anchorSkinWholeFaces`).
    func anchorSkinCutRegions(_ g: SelectionGroup) -> [RegionID] {
        g.regionIDs.filter { rid in faceRegions.region(rid).map { !($0.cuts.isEmpty && $0.parts.isEmpty) } ?? false }
    }

    /// ★ release 29 (the reviewer's fork 2, 12-09, (a)): RELEASE 28'S READING, for Topology's own Optimize that carries the
    /// lattice only (`topologyProtect`, `ProjectModel.topologyLatticeJobRegions`) — the whole faces Protect holds keep Protect
    /// (its own keep holds the lattice out, so no second skin). A PIECE Protect holds is not among them: Protect's keep covers
    /// whole faces only, so the anchor's piece skin still lays there (LatticeReview's ruling, #362 11-30).
    func anchorSkinHeldFaces() -> Set<FaceID> {
        var faces = Set<FaceID>()
        for g in selection.groups where force.isProtected(g.id) { faces.formUnion(anchorSkinWholeFaces(g)) }
        return faces
    }

    /// Every fixed face the skin covers, once (a face in two anchor groups takes the deeper), in Topology's order. A group
    /// switched off, or left out of the run, gives none; Protect changes nothing (release 29 item 1).
    public func latticeAnchorSkinFaces(main: LatticeRegionEmission.Result? = nil) -> [LatticeAnchorSkinFace] {
        latticeAnchorSkinPlan(main: main).faces
    }

    /// The skin's faces and pieces (#362's review 2: a piece is skinned in BOTH engines), from one depth rule.
    /// `topologyProtect` (★ release 29, the reviewer's fork 2): release 28's plan, for Topology's own Optimize that carries the
    /// lattice — a whole face Protect holds is left to Protect, and a piece Protect holds is skinned at the deeper of D and his
    /// Protect depth. Every Lattice-stage reading leaves it false (Protect changes nothing).
    public func latticeAnchorSkinPlan(main: LatticeRegionEmission.Result? = nil, topologyProtect: Bool = false)
        -> (faces: [LatticeAnchorSkinFace], pieces: [LatticeAnchorSkinPiece]) {
        guard anchorSkinApplies else { return ([], []) }
        let groups = anchorSkinActiveGroups
        guard !groups.isEmpty else { return ([], []) }
        let heldFaces = topologyProtect ? anchorSkinHeldFaces() : []
        var rule: LatticeAnchorSkinRule?
        func ruled() -> LatticeAnchorSkinRule {
            if let rule { return rule }
            let r = latticeAnchorSkinRule(main: main)
            rule = r
            return r
        }
        var order: [FaceID] = []
        var at: [FaceID: LatticeAnchorSkinFace] = [:]
        var pieceOrder: [RegionID] = []
        var piece: [RegionID: LatticeAnchorSkinPiece] = [:]
        for g in groups {
            let typed = lattice.anchorSkinDepthMM[g.id]
            for f in anchorSkinWholeFaces(g) where !heldFaces.contains(f) {
                let d = typed ?? ruled().depthMM(f)
                if let e = at[f] {
                    if d > e.depthMM { at[f] = .init(group: g.id, face: f, depthMM: d) }
                } else {
                    order.append(f)
                    at[f] = .init(group: g.id, face: f, depthMM: d)
                }
            }
            // ★ release 29 item 1: a piece Protect also holds is skinned at D like any other (no max with his Protect depth) —
            // save on Topology's own Optimize that carries the lattice (`topologyProtect`), which reads release 28's rule: the
            // DEEPER of the skin's and his Protect depth (LatticeReview, 11-30 14:41Z)
            for rid in anchorSkinCutRegions(g) {
                let faces = surfaceResolvedFaces(rid).filter { $0 >= 0 }
                guard !faces.isEmpty else { continue }
                var d = typed ?? (faces.map { ruled().depthMM($0) }.max() ?? LatticeAnchorSkin.minDepthMM)
                if topologyProtect, selection.groups.contains(where: { force.isProtected($0.id) && $0.regionIDs.contains(rid) }) {
                    d = Swift.max(d, force.faceProtectDepthMM)
                }
                if let e = piece[rid] {
                    if d > e.depthMM { piece[rid] = .init(group: g.id, region: rid, depthMM: d) }
                } else {
                    pieceOrder.append(rid)
                    piece[rid] = .init(group: g.id, region: rid, depthMM: d)
                }
            }
        }
        return (order.compactMap { at[$0] }, pieceOrder.compactMap { piece[$0] })
    }

    /// The job's protections with the fixed-face skins added (answer 5a) — for a request that carries the lattice only. Each
    /// skin face the emission lattices a prism for is protected to the DEEPEST face region naming it (core's tie: D where
    /// only the skin names it, an include's depth X where it is deeper and the skin lies inside its slab); a bore's skin (a
    /// bolt region, which core does not tie) to its own depth. A face already protected keeps its protection.
    /// `wholePart`: the job's `lattice.whole_part` — core then moves every include out of `regions` before its tie
    /// (job.cpp:2072-2089), so only the regions it keeps count.
    /// `topologyProtect` (★ release 29, the reviewer's fork 2): the skin plan as release 28 read it, for Topology's own Optimize
    /// that carries the lattice (`latticeAnchorSkinPlan(topologyProtect:)`).
    public func withAnchorSkin(_ p: FaceProtectionSpecs, emission: LatticeRegionEmission.Result,
                               wholePart: Bool = false, topologyProtect: Bool = false) -> FaceProtectionSpecs {
        guard anchorSkinApplies, !lattice.isOrganic else { return p }
        var out = p
        var seen = Set(p.faceIDs)
        var planned: [FaceID: Double]?
        for r in emission.regions where r.role == .exclude {
            guard let f = r.rawFaceID, let run = r.faceID, r.selectableKey == LatticeAnchorSkin.key(f),
                  !seen.contains(run) else { continue }
            seen.insert(run)
            let deepest = emission.regions
                .filter { $0.kind == .face && $0.faceID == run && !$0.sectorPiece && !(wholePart && $0.role == .include) }
                .map(\.depthMM).max()
            let d: Double
            if let deepest { d = deepest } else {
                if planned == nil {
                    planned = Dictionary(latticeAnchorSkinPlan(topologyProtect: topologyProtect).faces.map { ($0.face, $0.depthMM) },
                                         uniquingKeysWith: { Swift.max($0, $1) })
                }
                d = Swift.max(LatticeAnchorSkin.minDepthMM, planned?[f] ?? LatticeAnchorSkin.minDepthMM)
            }
            out.faceIDs.append(run)
            out.depthsMM.append(d)
            out.viewerFaceIDs.append(f)
        }
        // ★ #362's review 2: a skinned Edit faces piece is protected by {"region_id"} (its leaves, as every role names a
        // piece), at the deepest prism the emission lays under that piece's key — the skin's, or a lattice group's on the same
        // piece. Core ties a protected region to "region"-kind lattice regions only (job.cpp, E4 (k)); the app lays a piece as
        // clipped face prisms with no id, so the number is held to the same rule as a face's without core comparing it — core
        // does not tie face-prism pieces. A piece already protected in `p` (Topology's Protect, on Topology's Optimize that
        // carries the lattice; the Lattice stage's checked job brings none, release 29 item 1) keeps that entry and depth
        // (`seenRegions` starts from them), never a second entry for one region. (Protect's region protection steps aside for a
        // piece another Topology group holds — `surfaceEffectiveRegions`' one claim — so a piece both hold is protected once,
        // by the skin.)
        let skinned = Set(emission.regions.compactMap { $0.selectableKey })
        let piecePrefix = "r:\(LatticeAnchorSkin.groupID.uuidString):"
        guard skinned.contains(where: { $0.hasPrefix(piecePrefix) }) else { return out }
        var seenRegions = Set(p.regionIDs)
        for s in latticeAnchorSkinPlan(topologyProtect: topologyProtect).pieces
        where skinned.contains(LatticeAnchorSkin.key(region: s.region)) {
            let deepest = emission.regions
                .filter { $0.kind == .face && LatticeAnchorSkin.names($0.selectableKey, region: s.region)
                    && !(wholePart && $0.role == .include) }
                .map(\.depthMM).max() ?? s.depthMM
            for leaf in runRegionIDs([s.region]) where !seenRegions.contains(leaf) {
                seenRegions.insert(leaf)
                out.regionIDs.append(leaf)
                out.regionDepthsMM.append(Swift.max(LatticeAnchorSkin.minDepthMM, deepest))
            }
        }
        return out
    }

    /// The new engine's skins (answers 4, 5b): Protect skins (core's D5) at each fixed face's depth, one per depth, ids from
    /// `firstID` on, and each skinned Edit faces piece as its own skin over that piece (rule D22) — the same plan the old
    /// job lays. Structural and Organic alike. ★ release 29 item 1: an Anchor face Protect also holds is in the plan at D, as
    /// in the checked job (#362's review 3's skin at its Protect depth went with Protect).
    func latticeAnchorSkinProtects(firstID: Int32) -> [LatticeLayoutSession.Protect] {
        guard anchorSkinApplies else { return [] }
        let plan = latticeAnchorSkinPlan()
        var order: [Double] = []
        var byDepth: [Double: [Int32]] = [:]
        func add(_ f: FaceID, _ d: Double) {
            guard f >= 0 else { return }
            if byDepth[d] == nil { order.append(d) }
            if !(byDepth[d] ?? []).contains(Int32(f)) { byDepth[d, default: []].append(Int32(f)) }
        }
        for s in plan.faces { add(s.face, s.depthMM) }
        var out: [LatticeLayoutSession.Protect] = []
        var id = firstID
        for d in order {
            out.append(.init(id: id, faces: byDepth[d] ?? [], depthMM: d))
            id += 1
        }
        for s in plan.pieces {
            let faces = surfaceResolvedFaces(s.region).filter { $0 >= 0 }
            guard !faces.isEmpty else { continue }
            out.append(.init(id: id, faces: faces.map { Int32($0) }, depthMM: s.depthMM,
                             pieces: LatticeLayoutPreview.pieces(self, region: s.region)))
            id += 1
        }
        return out
    }
}
