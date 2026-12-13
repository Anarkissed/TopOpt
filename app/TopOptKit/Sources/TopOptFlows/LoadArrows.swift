// LoadArrows — track "Loads and lists" §5–§7 (his go 2026-11-30): each load of a group, its 3D arrow, and its aim written back.
//
// One arrow per load (the group's first load and each further one), all from the middle of the group's faces — "Let the
// start-point be an estimate of where the app thinks the load will be" — in the group's colour. Its direction is the one the
// job sends for that load (the same normal and aim, `ProjectModel.loadFaceNormal`); a Push's tip sits on the faces, a Pull's
// tail (Flipped turns it round).

import Foundation
import simd
import TopOptDesign
import TopOptKit

/// One load of a group: the first (`load` nil) or a further one.
public struct GroupLoad: Equatable, Sendable, Identifiable {
    public let group: UUID
    public let load: UUID?
    public let kind: LoadDirection
    public let aim: LoadAim?
    public let flipped: Bool
    /// ★ Release 30, load placement: its move from the middle of the faces (mm, model frame); nil = on the faces.
    public var point: SIMD3<Float>? = nil
    public var id: String { group.uuidString + (load.map { "-" + $0.uuidString } ?? "") }
    /// ★ Release 30 (his 12-09 notes): a load set to Aim — a Push or Pull with its own direction. Only these carry the gizmo,
    /// the wizard button and a move off the faces; a load into (or away from) its face, or along an axis, is as before.
    public var isAim: Bool {
        guard kind != .gravity, case .vector? = aim else { return false }
        return true
    }
    /// The move that acts: an Aim load's own, else none (a load switched back to its face acts on it again).
    public var activeOffset: SIMD3<Float> { isAim ? (point ?? .zero) : .zero }
}

extension ProjectModel {
    /// A group's loads, the first one first (empty when it is not a load).
    public func loads(of g: SelectionGroup) -> [GroupLoad] {
        guard let k = force.kind(for: g.id).loadDirection else { return [] }
        return [GroupLoad(group: g.id, load: nil, kind: k, aim: force.aim(for: g.id), flipped: force.aimIsFlipped(g.id),
                          point: force.loadPoints?[g.id])]
            + force.extraLoads(g.id).map { GroupLoad(group: g.id, load: $0.id, kind: $0.direction, aim: $0.aim, flipped: $0.flipped,
                                                     point: $0.point) }
    }

    /// The middle of a group's faces (model frame): the mean of its faces' centres (a region's pieces included).
    public func loadAnchorModel(_ g: SelectionGroup) -> SIMD3<Float>? {
        guard let mesh = viewerMesh else { return nil }
        var sum = SIMD3<Float>.zero, n = 0
        for f in Set(g.faces).union(latticeRegionCoveredFaces(g)) {
            if let c = mesh.faceCentroid(f) { sum += c; n += 1 }
        }
        return n > 0 ? sum / Float(n) : nil
    }

    /// The normal a load's arrow reads: the job's own (a bore's outward axis included); for an aimed load on faces that
    /// disagree, its aim's Push direction reversed (so a Push still presses in).
    public func loadArrowNormal(_ g: SelectionGroup, aim: LoadAim?) -> SIMD3<Float>? {
        if let n = loadFaceNormalModel(for: g.id, aim: aim) { return n }
        if let b = groupBore(g) { return b.outward }
        if let d = LoadAimMath.direction(.push, faceNormal: .zero, aim: aim, flipped: false), simd_length(d) > 0.5 { return -d }
        return nil
    }

    /// A load's unit force direction (model frame) and whether its tip sits on the faces; nil when it has none.
    public func loadArrowDirection(_ g: SelectionGroup, _ l: GroupLoad) -> (dir: SIMD3<Float>, tipAtAnchor: Bool)? {
        switch l.kind {
        case .gravity:
            let d = simd_normalize(force.gravity ?? SIMD3<Float>(0, 0, -1))
            let n = loadArrowNormal(g, aim: nil)
            return (d, n.map { ForceModel.arrowTipAtApplicationPoint(direction: d, faceNormal: $0) } ?? true)
        case .push, .pull:
            guard let n = loadArrowNormal(g, aim: l.aim),
                  let d = LoadAimMath.direction(l.kind, faceNormal: n, aim: l.aim, flipped: l.flipped), simd_length(d) > 1e-6
            else { return nil }
            return (simd_normalize(d), (l.kind == .push) != l.flipped)
        }
    }

    /// Every load's 3D arrow for `groups` (model frame), sized to the part, in its group's colour.
    public func loadArrows3D(_ groups: [SelectionGroup]) -> [(load: GroupLoad, arrow: LoadArrow3D)] {
        guard let mesh = viewerMesh else { return [] }
        let length = LoadArrow3D.length(forRadius: mesh.bounds.radius)
        var out: [(GroupLoad, LoadArrow3D)] = []
        for g in groups {
            guard let anchor = loadAnchorModel(g) else { continue }
            for (i, l) in loads(of: g).enumerated() {
                guard let a = loadArrowDirection(g, l) else { continue }
                // ★ release 30: an Aim load's arrow stands where it acts (the middle of the faces plus his move); ★ round 3 (his
                // "different coloured shafts"): each load its own shade of the group's colour
                out.append((l, LoadArrow3D(anchor: anchor + l.activeOffset, direction: a.dir, tipAtAnchor: a.tipAtAnchor,
                                           length: length, colour: LoadArrowLayout.shade(force.tint(for: g), index: i))))
            }
        }
        return out
    }

    /// ★ §6: aim a Push or Pull load so its force points along `dir` (model frame) — stored back in its Push sense (a Pull and
    /// Flipped each turn it round), as a custom aim.
    public func setLoadAim(_ l: GroupLoad, force dir: SIMD3<Float>) {
        guard l.kind != .gravity, simd_length(dir) > 1e-6 else { return }
        var push = simd_normalize(dir)
        if l.kind == .pull { push = -push }
        if l.flipped { push = -push }
        if let id = l.load { force.setExtraAim(l.group, id, .vector(push)) } else { force.setAim(l.group, .vector(push)) }
    }

    /// ★ Release 30: move a load off its faces — `offset` from their middle (mm, model frame); nil or zero puts it back on them.
    public func setLoadPoint(_ l: GroupLoad, offset: SIMD3<Float>?) {
        let p = offset.flatMap { simd_length($0) > 0 ? $0 : nil }
        if let id = l.load { force.setExtraPoint(l.group, id, p) } else { force.setFirstLoadPoint(l.group, p) }
    }

    /// The load as it stands now (its aim may have changed since `l` was read).
    public func currentLoad(_ l: GroupLoad) -> GroupLoad? {
        guard let g = selection.groups.first(where: { $0.id == l.group }) else { return nil }
        return loads(of: g).first { $0.load == l.load }
    }
}
