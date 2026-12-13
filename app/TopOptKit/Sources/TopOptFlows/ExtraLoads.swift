// ExtraLoads — track "Loads and lists" §7 (his go 2026-11-30): several loads on one selection.
//
// His words: "yes, both loads act at the same moment together, that way the two loads can combine or cancel out - all done
// via the app. And I meant the part's own weight - but that would be what the *user* would input."
//
// A load group's FIRST load stays where it always was (`ForceModel.kinds[id] = .load(direction, kg)`, its aim and Flipped).
// Every further load on the same faces is an `ExtraLoad` in its own optional map (nil when there are none, so every existing
// project and job is byte-identical). Each has its own Kind (Gravity · Push · Pull), weight, aim and Flipped. The job carries
// ONE load entry per group whose force is the vector sum of all its loads (`ProjectModel.loadDirection`): they act at the same
// moment, so they add up or cancel out (a zero sum is the existing `.zeroForce` diagnosis). The extras follow the group:
// its scenario, its faces, its deletion.

import Foundation
import simd

public struct ExtraLoad: Equatable, Sendable, Codable, Identifiable {
    public var id: UUID
    public var direction: LoadDirection
    public var weightKg: Double
    /// Its own aim (nil: into / away from the face), stored in the Push sense like the first load's (`LoadAim`).
    public var aim: LoadAim?
    public var flipped: Bool
    /// ★ Release 30, load placement: its move from the middle of the faces (mm, model frame), set on an Aim load; nil = on the
    /// faces (no key in the file).
    public var point: SIMD3<Float>?

    public init(id: UUID = UUID(), direction: LoadDirection = .gravity, weightKg: Double = ForceModel.defaultWeightKg,
                aim: LoadAim? = nil, flipped: Bool = false, point: SIMD3<Float>? = nil) {
        self.id = id; self.direction = direction; self.weightKg = weightKg; self.aim = aim; self.flipped = flipped; self.point = point
    }
}

/// The words of the extra loads (≤ 5 words on screen, (i) for the rest).
public enum ExtraLoadCopy {
    public static let add = "Add a load"
    public static func title(_ index: Int) -> String { "Load \(index + 1)" }
    public static let delete = "Delete this load"
    public static let info = "Every load on these faces acts at the same moment, so they add up or cancel out. "
        + "Add the part\u{2019}s own weight as a Gravity load."
}

extension ForceModel {
    /// The group's further loads, in the order he added them (empty: one load, as before).
    public func extraLoads(_ group: UUID) -> [ExtraLoad] { extraLoadMap?[group] ?? [] }

    /// How many loads act on the group's faces (0 when it is not a load).
    public func loadCount(of group: UUID) -> Int { kind(for: group).isLoad ? 1 + extraLoads(group).count : 0 }

    /// Add a load to a load group's faces: Gravity at the default weight (he picks its Kind, weight and angle). nil when the
    /// group is not a load.
    @discardableResult
    public mutating func addExtraLoad(_ group: UUID) -> UUID? {
        guard kind(for: group).isLoad else { return nil }
        let e = ExtraLoad()
        var m = extraLoadMap ?? [:]
        m[group, default: []].append(e)
        extraLoadMap = m
        return e.id
    }

    public mutating func removeExtraLoad(_ group: UUID, _ id: UUID) {
        guard var m = extraLoadMap, var list = m[group] else { return }
        list.removeAll { $0.id == id }
        m[group] = list.isEmpty ? nil : list
        extraLoadMap = m.isEmpty ? nil : m
    }

    private mutating func updateExtraLoad(_ group: UUID, _ id: UUID, _ body: (inout ExtraLoad) -> Void) {
        guard var m = extraLoadMap, var list = m[group], let i = list.firstIndex(where: { $0.id == id }) else { return }
        body(&list[i])
        m[group] = list
        extraLoadMap = m
    }

    public mutating func setExtraDirection(_ group: UUID, _ id: UUID, _ d: LoadDirection) {
        updateExtraLoad(group, id) { $0.direction = d }
    }
    public mutating func setExtraWeight(_ group: UUID, _ id: UUID, kg: Double) {
        updateExtraLoad(group, id) { $0.weightKg = Swift.min(Self.maxWeightKg, Swift.max(Self.minWeightKg, kg)) }
    }
    /// ★ Release 30: a further load's move off its faces (nil or zero: on them).
    public mutating func setExtraPoint(_ group: UUID, _ id: UUID, _ p: SIMD3<Float>?) {
        updateExtraLoad(group, id) { $0.point = p.flatMap { simd_length($0) > 0 ? $0 : nil } }
    }
    public mutating func setExtraAim(_ group: UUID, _ id: UUID, _ aim: LoadAim?) {
        updateExtraLoad(group, id) { $0.aim = aim == .face ? nil : aim }
    }
    public mutating func setExtraFlipped(_ group: UUID, _ id: UUID, _ on: Bool) {
        updateExtraLoad(group, id) { $0.flipped = on }
    }

    /// One extra load's force in the MODEL frame (N), as `loadForceVectorModel` reads the first: Gravity along the stored
    /// gravity, Push / Pull where it is aimed (its face normal `n`). nil for a zero direction.
    public func extraForceVectorModel(_ e: ExtraLoad, groupNormal n: SIMD3<Float>) -> SIMD3<Float>? {
        let raw: SIMD3<Float>
        switch e.direction {
        case .gravity: raw = gravity ?? SIMD3<Float>(0, 0, -1)
        case .push, .pull: raw = LoadAimMath.direction(e.direction, faceNormal: n, aim: e.aim, flipped: e.flipped) ?? -n
        }
        let len = simd_length(raw)
        guard len > 1e-6 else { return nil }
        return (raw / len) * Float(forceNewtons(kg: e.weightKg))
    }

    /// From `sync(groups:)`: a deleted group's loads go with it; a group that is no longer a load keeps none.
    mutating func syncExtraLoads(live: Set<UUID>) {
        guard let m = extraLoadMap else { return }
        let p = m.filter { live.contains($0.key) && kind(for: $0.key).isLoad }
        extraLoadMap = p.isEmpty ? nil : p
    }
}
