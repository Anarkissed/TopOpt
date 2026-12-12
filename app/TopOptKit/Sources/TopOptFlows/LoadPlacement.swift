// LoadPlacement — release 30, the load placement rework (his notes of 12-09 on screenshots 1–5, his answers of 12-10; plan
// agent-scratch/load-review-1209/plan/load-placement-plan.md, his yes 12-10: "The plan is approved.").
//
// The pure parts, tested headlessly (LoadPlacementTests): where an Aim load acts (its move off its faces), the arrows' screen
// layout (one size on screen at any zoom; the picked arrow solid, every other a ghost, piled ghosts cascading behind it; a
// lettered tag at each free end), what a touch on them picks, where the wizard button sits (beside its arrow, never on it, a
// gap all round), the notches (1 mm or 0.05 in when moving, 15° when turning), the gap to the part, and the wizard's three
// views and its zoom. The views that use them: WorkspacePlaceholder (the 3D view) and AimPopup (the wizard).
import SwiftUI
import simd
import TopOptDesign

// MARK: - The unit (his answer 1, 12-10: the import unit to start, an mm / in switch remembered in the project)

extension PartUnit: Codable {}

extension PartUnit {
    /// The move notch: 1 mm, or 0.05 in (his answer 5).
    public var notchMM: Float { self == .inches ? 1.27 : 1 }
    /// The switch's word.
    public var short: String { self == .inches ? "in" : "mm" }
    public var decimals: Int { self == .inches ? 2 : 1 }
    /// A length in mm, in this unit.
    public func shown(_ mm: Float) -> Double { Double(mm) / scaleToMM }
    /// A number in this unit, in mm.
    public func mm(_ v: Double) -> Float { Float(v * scaleToMM) }
    /// "12.0 mm" / "0.47 in".
    public func text(_ mm: Float) -> String { String(format: "%.\(decimals)f \(short)", shown(mm)) }
}

extension ForceModel {
    /// ★ Release 30: a group's first load moved `p` off the middle of its faces (mm, model frame); nil puts it back on them.
    public mutating func setFirstLoadPoint(_ group: UUID, _ p: SIMD3<Float>?) {
        guard kind(for: group).isLoad else { return }
        var m = loadPoints ?? [:]
        m[group] = p.flatMap { simd_length($0) > 0 ? $0 : nil }
        loadPoints = m.isEmpty ? nil : m
    }
    /// The wizard's unit (millimetres until set).
    public var placeUnitShown: PartUnit { placeUnit ?? .millimetres }
    public mutating func setPlaceUnit(_ u: PartUnit) { placeUnit = u }
}

// MARK: - Notches and the gap

public enum LoadPlacementMath {
    /// The turn notch (his answer 5): 15°.
    public static let turnNotchDeg: Float = 15

    /// A move snapped onto the unit's notches, axis by axis.
    public static func notched(_ v: SIMD3<Float>, unit: PartUnit) -> SIMD3<Float> {
        let s = unit.notchMM
        return (v / s).rounded(.toNearestOrAwayFromZero) * s
    }

    /// An angle snapped onto the 15° notches.
    public static func notched(deg: Float) -> Float { (deg / turnNotchDeg).rounded() * turnNotchDeg }

    /// The gizmo's ring, notched: the start direction turned about the ring's axis by the dragged angle, rounded to 15°.
    public static func notchedTurn(_ drag: PrimitiveGizmo.Drag, currentRay: PrimitiveGizmo.Ray) -> (dir: SIMD3<Double>, deg: Double)? {
        guard case let .rotate(k) = drag.handle else { return nil }
        let axis = PrimitiveGizmo.unit(k)
        guard let h0 = PrimitiveGizmo.rayPlaneHit(drag.grab, planePoint: drag.startCenter, planeNormal: axis),
              let h = PrimitiveGizmo.rayPlaneHit(currentRay, planePoint: drag.startCenter, planeNormal: axis),
              let t = PrimitiveGizmo.ringAngle(from: h0, to: h, about: axis, pivot: drag.startCenter) else { return nil }
        let deg = Double(notched(deg: Float(t * 180 / .pi)))
        return (PrimitiveGizmo.rotate(drag.startAxis, about: axis, radians: deg * .pi / 180), deg)
    }

    /// The gizmo's arrows, squares and hub, notched: the move it started with plus the dragged distance, in whole notches.
    public static func notchedMove(_ drag: PrimitiveGizmo.Drag, currentRay: PrimitiveGizmo.Ray, startOffset: SIMD3<Float>,
                                   unit: PartUnit) -> SIMD3<Float> {
        let c = drag.resolve(currentRay: currentRay).center
        return startOffset + notched(SIMD3<Float>(c - drag.startCenter), unit: unit)
    }

    /// The point of the part nearest `p` (model frame): the dotted gap line's far end. nil for an empty mesh.
    public static func nearestOnPart(_ mesh: ViewerMesh, to p: SIMD3<Float>) -> SIMD3<Float>? {
        let pos = mesh.positions, idx = mesh.indices
        func v(_ k: UInt32) -> SIMD3<Float> { let b = Int(k) * 3; return SIMD3(pos[b], pos[b + 1], pos[b + 2]) }
        var best: SIMD3<Float>? = nil, bestD = Float.greatestFiniteMagnitude
        var t = 0
        while t + 2 < idx.count {
            let q = closestOnTriangle(p, v(idx[t]), v(idx[t + 1]), v(idx[t + 2]))
            let d = simd_length_squared(q - p)
            if d < bestD { bestD = d; best = q }
            t += 3
        }
        return best
    }

    /// The gap from `p` to the part (mm): 0 on its faces.
    public static func gap(_ mesh: ViewerMesh, from p: SIMD3<Float>) -> Float {
        nearestOnPart(mesh, to: p).map { simd_length($0 - p) } ?? 0
    }

    /// The closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
    static func closestOnTriangle(_ p: SIMD3<Float>, _ a: SIMD3<Float>, _ b: SIMD3<Float>, _ c: SIMD3<Float>) -> SIMD3<Float> {
        let ab = b - a, ac = c - a, ap = p - a
        let d1 = simd_dot(ab, ap), d2 = simd_dot(ac, ap)
        if d1 <= 0, d2 <= 0 { return a }
        let bp = p - b
        let d3 = simd_dot(ab, bp), d4 = simd_dot(ac, bp)
        if d3 >= 0, d4 <= d3 { return b }
        let vc = d1 * d4 - d3 * d2
        if vc <= 0, d1 >= 0, d3 <= 0 { return a + ab * (d1 / (d1 - d3)) }
        let cp = p - c
        let d5 = simd_dot(ab, cp), d6 = simd_dot(ac, cp)
        if d6 >= 0, d5 <= d6 { return c }
        let vb = d5 * d2 - d1 * d6
        if vb <= 0, d2 >= 0, d6 <= 0 { return a + ac * (d2 / (d2 - d6)) }
        let va = d3 * d6 - d5 * d4
        if va <= 0, d4 - d3 >= 0, d5 - d6 >= 0 { return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6))) }
        let den = 1 / (va + vb + vc)
        return a + ab * (vb * den) + ac * (vc * den)
    }
}

// MARK: - The wizard's views (his answer 4: one flat view at a time, switched by name)

public enum LoadWizardView: String, CaseIterable, Identifiable, Sendable {
    case left, right, top
    public var id: String { rawValue }
    public var title: String {
        switch self { case .left: return "Left"; case .right: return "Right"; case .top: return "Top" }
    }

    /// The flat view, fixed to the part: Left looks across it from its left, Right from its right, Top straight down (the
    /// part's up is −gravity). Screen x is the view's right, y its up (model mm).
    public func side(up u0: SIMD3<Float>) -> AimSide {
        let u = simd_length(u0) > 1e-6 ? simd_normalize(u0) : SIMD3<Float>(0, 0, 1)
        var a = SIMD3<Float>(1, 0, 0) - simd_dot(SIMD3<Float>(1, 0, 0), u) * u
        if simd_length(a) < 0.3 { a = SIMD3<Float>(0, 1, 0) - simd_dot(SIMD3<Float>(0, 1, 0), u) * u }
        a = simd_normalize(a)
        switch self {
        case .left: return AimSide(look: a, preferredUp: u)
        case .right: return AimSide(look: -a, preferredUp: u)
        case .top: return AimSide(look: -u, preferredUp: simd_cross(u, a))
        }
    }
}

public enum LoadWizardMath {
    /// The angle's 0° in a view: the load's straight-in direction as the view sees it (down the screen where it looks along it).
    public static func reference(straightIn s: SIMD3<Float>, side: AimSide) -> SIMD2<Float> {
        let p = side.project(s)
        return simd_length(p) > 0.2 ? simd_normalize(p) : SIMD2<Float>(0, -1)
    }

    /// The direction's angle in a view (degrees, counter-clockwise from the reference, −180 … 180).
    public static func angle(_ d: SIMD3<Float>, straightIn s: SIMD3<Float>, side: AimSide) -> Float {
        let r = reference(straightIn: s, side: side), p = side.project(d)
        guard simd_length(p) > 1e-6 else { return 0 }
        return atan2(r.x * p.y - r.y * p.x, simd_dot(r, p)) * 180 / .pi
    }

    /// The direction turned to `deg` in a view, keeping what lies along its look (the other views set it).
    public static func direction(angle deg: Float, current: SIMD3<Float>, straightIn s: SIMD3<Float>, side: AimSide) -> SIMD3<Float> {
        let r = reference(straightIn: s, side: side)
        let t = deg * .pi / 180
        let q = SIMD2<Float>(r.x * cos(t) - r.y * sin(t), r.x * sin(t) + r.y * cos(t))
        let c = simd_length(current) > 1e-6 ? simd_normalize(current) : s
        var w = max(-1, min(1, simd_dot(c, side.look)))
        if abs(w) > 0.999 { w = 0 }   // looking straight along it: the view sets it whole
        let inPlane = (1 - w * w).squareRoot()
        return simd_normalize(inPlane * (q.x * side.right + q.y * side.up) + w * side.look)
    }

    /// The arrow's handle dragged in a view: its angle, notched to 15°.
    public static func dragged(handle h: SIMD2<Float>, point p: SIMD2<Float>, tipAtPoint: Bool, current: SIMD3<Float>,
                               straightIn s: SIMD3<Float>, side: AimSide) -> SIMD3<Float>? {
        let v = tipAtPoint ? p - h : h - p
        guard simd_length(v) > 1e-6 else { return nil }
        let r = reference(straightIn: s, side: side)
        let deg = atan2(r.x * v.y - r.y * v.x, simd_dot(r, v)) * 180 / .pi
        return direction(angle: LoadPlacementMath.notched(deg: deg), current: current, straightIn: s, side: side)
    }

    /// The point dragged in a view by `screen` (model mm on the view's plane), notched; the move along the look is kept.
    public static func moved(start: SIMD3<Float>, by screen: SIMD2<Float>, side: AimSide, unit: PartUnit) -> SIMD3<Float> {
        start + LoadPlacementMath.notched(screen.x * side.right + screen.y * side.up, unit: unit)
    }

    /// The zoom (his "zoom proportional to the amount of space"): the part's box and every point given (the arrow, the gap's
    /// far end) with a margin — so the frame grows with the gap, and the part and the arrow stay in sight.
    public static func frame(part: (lo: SIMD2<Float>, hi: SIMD2<Float>), points: [SIMD2<Float>], margin: Float)
        -> (lo: SIMD2<Float>, hi: SIMD2<Float>) {
        var lo = part.lo, hi = part.hi
        for p in points { lo = simd_min(lo, p); hi = simd_max(hi, p) }
        let m = SIMD2<Float>(repeating: max(margin, 1e-3))
        return (lo - m, hi + m)
    }
}

// MARK: - The arrows on screen (his notes: "a lot bigger", "differentiators", "They shouldn't be covering each other")

/// One load's arrow as the 3D view draws it: its 3D arrow (length set for the screen), where it acts and its free end on
/// screen, its tag's place (drawn on the picked one only, round 3), and whether it is the picked one (solid) or a ghost.
public struct LoadArrowScreen: Equatable {
    public let load: GroupLoad
    public let letter: String
    public let groupName: String
    public var arrow: LoadArrow3D
    /// Where the load acts, on screen: the arrow's tip for a Push (its tail for a Pull) — always its true point.
    public var anchorPt: CGPoint
    /// The arrow's other end, where its tag sits.
    public var freePt: CGPoint
    public var tag: CGPoint
    /// The head's half width on screen (its screen box's).
    public var halfWidth: CGFloat
    public let picked: Bool
    /// Lifted and solid under the hold bar's thumb.
    public var presented: Bool
    public var id: String { load.id }
    public var ghost: Bool { !picked && !presented }
}

public enum LoadArrowLayout {
    /// The arrow's length on screen: about a sixth of the view's height, at any zoom.
    public static let screenShare: CGFloat = 1.0 / 6
    /// The tag's disc, and a finger's target.
    public static let tagSize: CGFloat = 26
    public static let touch: CGFloat = 44
    /// How far a presented arrow lifts along its own line.
    public static let liftPoints: CGFloat = 18
    /// The wizard button's gap all round (his "a buffer around it at all times").
    public static let gap: CGFloat = 12
    static let maxCascadeSteps = 10

    /// The tag's letter: the group's (“Group C” → C, else its name's first letter); a further load adds its number (B2).
    public static func letter(groupName: String, loadIndex: Int) -> String {
        let n = groupName.trimmingCharacters(in: .whitespaces)
        var l = n.hasPrefix("Group ") ? String(n.dropFirst(6)).trimmingCharacters(in: .whitespaces) : String(n.prefix(1))
        if l.isEmpty || l.count > 2 { l = String(n.prefix(1)) }
        if l.isEmpty { l = "?" }
        return l.uppercased() + (loadIndex > 0 ? "\(loadIndex + 1)" : "")
    }

    /// ★ His "different coloured shafts" (12-11): each load of a group its own shade of the group's colour — the first the colour
    /// itself, each further one a step lighter (never darker: a dark shade vanishes on the dark scene), never the same twice. Other
    /// groups keep their own colours.
    public static func shade(_ c: RGBA, index i: Int) -> RGBA {
        guard i > 0 else { return c }
        let t = 0.9 * (1 - pow(0.62, Double(i)))
        func m(_ v: Double) -> Double { (v + (1 - v) * t) * 255 }
        return RGBA(m(c.r), m(c.g), m(c.b), c.a)
    }

    /// Points per mm at a model point, whichever way the camera looks (the root-mean of three axes' steps on screen).
    public static func pointsPerMM(at p: SIMD3<Float>, project: (SIMD3<Float>) -> CGPoint?) -> CGFloat? {
        guard let o = project(p) else { return nil }
        var s: CGFloat = 0
        for a in [SIMD3<Float>(1, 0, 0), SIMD3<Float>(0, 1, 0), SIMD3<Float>(0, 0, 1)] {
            guard let q = project(p + a) else { return nil }
            s += pow(q.x - o.x, 2) + pow(q.y - o.y, 2)
        }
        let r = (s / 2).squareRoot()
        return r > 1e-6 ? r : nil
    }

    /// The layout. `project` maps a model point to the screen. The picked arrow first, at its size; each ghost is drawn longer
    /// until its tag clears every tag before it by a finger's width, so a pile cascades back along its lines while every tip
    /// stays on its own true point. The presented arrow lifts a little further along its own line.
    public static func layout(_ arrows: [(load: GroupLoad, arrow: LoadArrow3D, letter: String, name: String)], picked: String?,
                              presented: String?, viewHeight: CGFloat, bounds: CGRect? = nil,
                              project: (SIMD3<Float>) -> CGPoint?) -> [LoadArrowScreen] {
        let order = arrows.indices.sorted { a, b in
            let pa = arrows[a].load.id == picked, pb = arrows[b].load.id == picked
            return pa != pb ? pa : a < b
        }
        var placed: [Int: LoadArrowScreen] = [:]
        var tags: [CGPoint] = []
        for i in order {
            let item = arrows[i]
            var a = item.arrow
            let d = simd_length(a.direction) > 1e-6 ? simd_normalize(a.direction) : SIMD3<Float>(0, 0, -1)
            guard let anchorPt = project(a.anchor), let ppm = pointsPerMM(at: a.anchor, project: project) else { continue }
            let base = Float(viewHeight * screenShare / ppm)
            func free(_ k: CGFloat) -> CGPoint? { project(a.anchor + (a.tipAtAnchor ? -d : d) * base * Float(k)) }
            guard let f1 = free(1) else { continue }
            var u = CGVector(dx: f1.x - anchorPt.x, dy: f1.y - anchorPt.y)
            let screenLen = max(hypot(u.dx, u.dy), 1)
            u = hypot(u.dx, u.dy) > 1e-3 ? CGVector(dx: u.dx / screenLen, dy: u.dy / screenLen) : CGVector(dx: 0, dy: -1)
            // ★ the tag stays on the screen (a load is always there to tap): held inside the view at its edge
            let inside = bounds?.insetBy(dx: tagSize / 2 + 4, dy: tagSize / 2 + 4)
            func tag(_ f: CGPoint) -> CGPoint {
                let t = CGPoint(x: f.x + u.dx * tagSize / 2, y: f.y + u.dy * tagSize / 2)
                guard let r = inside, r.width > 0, r.height > 0 else { return t }
                return CGPoint(x: min(max(t.x, r.minX), r.maxX), y: min(max(t.y, r.minY), r.maxY))
            }
            var k: CGFloat = 1
            let isPicked = item.load.id == picked
            if !isPicked {
                let dk = max(0.12, touch / screenLen)
                for n in 0...maxCascadeSteps {
                    k = 1 + CGFloat(n) * dk
                    guard let f = free(k) else { break }
                    let t = tag(f)
                    if tags.allSatisfy({ hypot($0.x - t.x, $0.y - t.y) >= touch }) { break }
                }
            }
            let isPresented = item.load.id == presented
            if isPresented { k += liftPoints / screenLen }
            guard let fk = free(k) else { continue }
            a.length = base * Float(k)
            a.size = base   // ★ round 3 (his "the arrow tips should be about the same size ... their shafts should be what cascade")
            let t = tag(fk)
            tags.append(t)
            placed[i] = LoadArrowScreen(load: item.load, letter: item.letter, groupName: item.name, arrow: a, anchorPt: anchorPt,
                                        freePt: fk, tag: t, halfWidth: CGFloat(a.headRadius) * ppm,
                                        picked: isPicked, presented: isPresented)
        }
        return arrows.indices.compactMap { placed[$0] }
    }

    /// The distance from `p` to an arrow: its shaft or its tag, whichever is nearer.
    public static func distance(_ p: CGPoint, to s: LoadArrowScreen) -> CGFloat {
        min(hypot(p.x - s.tag.x, p.y - s.tag.y), max(0, segmentDistance(p, s.anchorPt, s.freePt) - s.halfWidth / 2))
    }

    /// The arrows a touch at `p` lands on (shaft or tag within half a finger), nearest first.
    public static func hits(_ p: CGPoint, in screens: [LoadArrowScreen]) -> [LoadArrowScreen] {
        let near: [(s: LoadArrowScreen, d: CGFloat, t: CGFloat)] = screens.compactMap { s in
            let d = distance(p, to: s)
            return d <= touch / 2 ? (s, d, hypot(p.x - s.tag.x, p.y - s.tag.y)) : nil
        }
        return near.sorted { a, b in a.d != b.d ? a.d < b.d : a.t < b.t }.map { $0.s }
    }

    /// A pile at `p`: the arrows there, and every arrow acting at the same spot as one of them — in cascade order (the shortest
    /// first), the hold list's rows.
    public static func pile(at p: CGPoint, in screens: [LoadArrowScreen]) -> [LoadArrowScreen] {
        let hit = hits(p, in: screens)
        guard !hit.isEmpty else { return [] }
        let spots = hit.map(\.anchorPt)
        let all = screens.filter { s in hit.contains { $0.id == s.id } || spots.contains { hypot($0.x - s.anchorPt.x, $0.y - s.anchorPt.y) <= touch / 2 } }
        return all.sorted { hypot($0.tag.x - $0.anchorPt.x, $0.tag.y - $0.anchorPt.y) < hypot($1.tag.x - $1.anchorPt.x, $1.tag.y - $1.anchorPt.y) }
    }

    /// The wizard button's place (his "does not cover the actual arrow and has a buffer around it at all times"): the first free
    /// slot round the arrow's free end, beside its tag — a `touch` square whose every point is a `gap` clear of the arrow's screen
    /// box and its tag, clear of `avoid`, inside `bounds`. Re-run whenever the camera moves.
    public static func buttonSlot(for s: LoadArrowScreen, avoid: [CGRect], bounds: CGRect) -> CGPoint {
        let half = touch / 2
        let back = CGVector(dx: s.tag.x - s.anchorPt.x, dy: s.tag.y - s.anchorPt.y)
        let bl = max(hypot(back.dx, back.dy), 1e-3)
        let u = CGVector(dx: back.dx / bl, dy: back.dy / bl)
        let base = atan2(u.dy, u.dx)
        let tagRect = CGRect(x: s.tag.x - tagSize / 2, y: s.tag.y - tagSize / 2, width: tagSize, height: tagSize)
        let inner = bounds.insetBy(dx: 8, dy: 8)
        var fallback: CGPoint? = nil
        for grow: CGFloat in [1, 1.5, 2, 3] {
            let r = (tagSize / 2 + gap + half * 1.42) * grow
            for deg: CGFloat in [90, -90, 45, -45, 0, 135, -135, 180] {
                let t = base + deg * .pi / 180
                let c = CGPoint(x: s.tag.x + cos(t) * r, y: s.tag.y + sin(t) * r)
                let rect = CGRect(x: c.x - half, y: c.y - half, width: touch, height: touch)
                guard rectSegmentDistance(rect, s.anchorPt, s.freePt) >= s.halfWidth + gap,
                      !rect.intersects(tagRect.insetBy(dx: -gap, dy: -gap)) else { continue }
                if fallback == nil { fallback = c }
                guard inner.contains(rect), !avoid.contains(where: { $0.intersects(rect) }) else { continue }
                return c
            }
        }
        return fallback ?? CGPoint(x: s.tag.x + u.dx * (tagSize + gap + touch), y: s.tag.y + u.dy * (tagSize + gap + touch))
    }

    /// The picked arrow's wizard button (an Aim load's) and its "+", each in the first free slot round its free end. ★ (The
    /// independent review of round 3, finding 5) clear of every other arrow's free end by its whole touch target, a finger
    /// square, and the gap — a ghost's end is an unmarked 44 pt target, not its 26 pt disc.
    public static func buttonSlots(for s: LoadArrowScreen, in screens: [LoadArrowScreen], bounds: CGRect) -> (wizard: CGPoint?, plus: CGPoint) {
        var avoid = screens.filter { $0.id != s.id }.map {
            CGRect(x: $0.tag.x - touch / 2, y: $0.tag.y - touch / 2, width: touch, height: touch).insetBy(dx: -gap, dy: -gap)
        }
        var wizard: CGPoint? = nil
        if s.load.isAim {
            let w = buttonSlot(for: s, avoid: avoid, bounds: bounds)
            avoid.append(CGRect(x: w.x - touch / 2, y: w.y - touch / 2, width: touch, height: touch).insetBy(dx: -4, dy: -4))
            wizard = w
        }
        return (wizard, buttonSlot(for: s, avoid: avoid, bounds: bounds))
    }

    // MARK: the plane geometry

    static func segmentDistance(_ p: CGPoint, _ a: CGPoint, _ b: CGPoint) -> CGFloat {
        let ab = CGVector(dx: b.x - a.x, dy: b.y - a.y)
        let l2 = ab.dx * ab.dx + ab.dy * ab.dy
        var t = l2 > 0 ? ((p.x - a.x) * ab.dx + (p.y - a.y) * ab.dy) / l2 : 0
        t = min(1, max(0, t))
        return hypot(p.x - (a.x + ab.dx * t), p.y - (a.y + ab.dy * t))
    }

    /// The distance between a rectangle and a segment (0 when they touch).
    public static func rectSegmentDistance(_ r: CGRect, _ a: CGPoint, _ b: CGPoint) -> CGFloat {
        if r.contains(a) || r.contains(b) { return 0 }
        let corners = [CGPoint(x: r.minX, y: r.minY), CGPoint(x: r.maxX, y: r.minY), CGPoint(x: r.maxX, y: r.maxY), CGPoint(x: r.minX, y: r.maxY)]
        for i in 0..<4 where segmentsCross(a, b, corners[i], corners[(i + 1) % 4]) { return 0 }
        var d = min(pointRectDistance(a, r), pointRectDistance(b, r))
        for c in corners { d = min(d, segmentDistance(c, a, b)) }
        return d
    }

    static func pointRectDistance(_ p: CGPoint, _ r: CGRect) -> CGFloat {
        let dx = max(r.minX - p.x, 0, p.x - r.maxX), dy = max(r.minY - p.y, 0, p.y - r.maxY)
        return hypot(dx, dy)
    }

    static func segmentsCross(_ p1: CGPoint, _ p2: CGPoint, _ q1: CGPoint, _ q2: CGPoint) -> Bool {
        func o(_ a: CGPoint, _ b: CGPoint, _ c: CGPoint) -> CGFloat { (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) }
        let d1 = o(q1, q2, p1), d2 = o(q1, q2, p2), d3 = o(p1, p2, q1), d4 = o(p1, p2, q2)
        return ((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0))
    }
}

// MARK: - The gizmo takes touches only on its handles (so the ghosts behind it stay tappable)

/// The gizmo box's touch shape: the cells where `TransformGizmo.pick` finds a handle, for the camera it is drawn for.
struct GizmoHandleShape: Shape, @unchecked Sendable {
    var rotation: simd_float3x3
    var cell: CGFloat = 6

    func path(in rect: CGRect) -> Path {
        var p = Path()
        guard rect.width > 0, rect.height > 0 else { return p }
        let nx = Int(rect.width / cell), ny = Int(rect.height / cell)
        for j in 0..<ny {
            var run: Int? = nil
            for i in 0...nx {
                let c = CGPoint(x: (CGFloat(i) + 0.5) * cell, y: (CGFloat(j) + 0.5) * cell)
                let on = i < nx && TransformGizmo.pick(point: c, in: rect.size, rotation: rotation) != nil
                if on, run == nil { run = i }
                if !on, let r = run {
                    p.addRect(CGRect(x: rect.minX + CGFloat(r) * cell, y: rect.minY + CGFloat(j) * cell,
                                     width: CGFloat(i - r) * cell, height: cell))
                    run = nil
                }
            }
        }
        return p
    }
}

/// An arrow's touch shape on the stage: its shaft (a finger wide) and its tag.
struct LoadArrowTouchShape: Shape {
    var a: CGPoint, b: CGPoint, tag: CGPoint

    func path(in rect: CGRect) -> Path {
        var p = Path()
        let w = LoadArrowLayout.touch / 2
        let dx = b.x - a.x, dy = b.y - a.y, l = max(hypot(dx, dy), 1e-3)
        let nx = -dy / l * w, ny = dx / l * w
        p.addLines([CGPoint(x: a.x + nx, y: a.y + ny), CGPoint(x: b.x + nx, y: b.y + ny),
                    CGPoint(x: b.x - nx, y: b.y - ny), CGPoint(x: a.x - nx, y: a.y - ny)])
        p.closeSubpath()
        p.addEllipse(in: CGRect(x: tag.x - w, y: tag.y - w, width: 2 * w, height: 2 * w))
        return p
    }
}

/// The lettered tag at an arrow's free end: a disc in its group's colour, solid on the picked arrow, see-through on a ghost.
struct LoadArrowTag: View {
    let letter: String
    let colour: RGBA
    let solid: Bool

    var body: some View {
        Text(letter)
            .font(.system(size: letter.count > 1 ? 10.5 : 13, weight: .heavy)).monospacedDigit()
            .foregroundStyle(Color.white.opacity(solid ? 1 : 0.85))
            .frame(width: LoadArrowLayout.tagSize, height: LoadArrowLayout.tagSize)
            .background(Circle().fill(colour.color.opacity(solid ? 1 : 0.45)))
            .overlay(Circle().strokeBorder(Color.white.opacity(solid ? 0.9 : 0.45), lineWidth: solid ? 2 : 1))
            .shadow(color: colour.color.opacity(solid ? 0.35 : 0.7), radius: solid ? 3 : 7)   // a ghost glows softly
    }
}

/// ★ Round 3 (his 12-11 words on the hold: "get rid of the modal next to the arrow with the names and the Icons with initials
/// ... What gets added should literally just be a scroll bar that allows you to scroll up through the different coloured shafts
/// as they change sizes"): tap-and-hold on a pile shows only a slim bar beside it, one stop a load in its own shade, the
/// shortest shaft at the bottom. The finger slides the thumb up and down; the shaft under it is presented; letting go picks.
/// No words.
struct LoadHoldBar: View {
    let colours: [RGBA]
    let index: Int
    /// One load's stop on the bar, and the finger's slide from one to the next (pt).
    static let step: CGFloat = 30
    static let width: CGFloat = 16
    /// How far beside the finger it sits (pt).
    static let beside: CGFloat = 44

    /// The load a slide of `dy` (pt, down positive) reaches from `start`: up the bar is up the cascade (a longer shaft).
    static func index(start: Int, translation dy: CGFloat, count: Int) -> Int {
        guard count > 0 else { return 0 }
        return Swift.max(0, Swift.min(count - 1, start - Int((dy / step).rounded())))
    }

    /// The bar's centre: beside the finger (`at`), its `start` stop level with it, inside `bounds`.
    static func centre(at: CGPoint, count: Int, start: Int, bounds: CGRect) -> CGPoint {
        let h = CGFloat(count) * step
        var x = at.x + beside
        if x + width / 2 + 8 > bounds.maxX { x = at.x - beside }
        let y = at.y + (CGFloat(start) + 0.5) * step - h / 2
        let lo = bounds.minY + h / 2 + 8, hi = bounds.maxY - h / 2 - 8
        return CGPoint(x: x, y: lo <= hi ? Swift.min(Swift.max(y, lo), hi) : bounds.midY)
    }

    var body: some View {
        let n = colours.count
        ZStack(alignment: .bottom) {
            Capsule().fill(AimPopupLayer.solid.opacity(0.92))
                .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
                .frame(width: Self.width, height: CGFloat(n) * Self.step + 8)
            VStack(spacing: 0) {
                ForEach((0..<n).reversed(), id: \.self) { i in   // the top stop is the longest shaft
                    RoundedRectangle(cornerRadius: 3).fill(colours[i].color.opacity(i == index ? 1 : 0.6))
                        .frame(width: 6, height: Self.step - 6)
                        .frame(height: Self.step)
                }
            }
            .padding(.bottom, 4)
            Capsule().strokeBorder(Color.white, lineWidth: 2.5)   // the thumb, on the presented load's stop
                .frame(width: Self.width + 4, height: Self.step + 2)
                .shadow(color: .black.opacity(0.5), radius: 3)
                .offset(y: -(4 + CGFloat(index) * Self.step - 1))
        }
        .frame(width: Self.width + 4, height: CGFloat(n) * Self.step + 8)
        .dsShadow(DS.Shadow.panel)
        .background(CornerPairStyle.publish("loadHoldBar"))
        .accessibilityElement(children: .ignore)
        .accessibilityIdentifier("load-hold-bar")
    }
}

/// ★ (The independent review of round 3, finding 6) A hold whose gesture is cancelled — the system takes the touch, or its
/// arrow's view goes — never reaches its end, so its bar, its lifted shaft and the "+" waiting for it would stay. The hold's own
/// press state (`holding`, a `@GestureState`: SwiftUI resets it on a cancel as on the end) lets it go once the end has had its
/// turn (a release picks first); so does the view of a load in the pile going away.
struct LoadHoldGuard<G: Gesture>: ViewModifier {
    let id: String
    let gesture: (GestureState<Bool>) -> G
    @GestureState private var holding = false

    init(id: String, gesture: @escaping (GestureState<Bool>) -> G) { self.id = id; self.gesture = gesture }

    func body(content: Content) -> some View {
        content
            .simultaneousGesture(gesture($holding))
            .onChange(of: holding) { on in
                guard !on else { return }
                DispatchQueue.main.async { if AimPopups.shared.hold != nil { AimPopups.shared.endHold() } }
            }
            .onDisappear {
                let id = id
                DispatchQueue.main.async { if AimPopups.shared.hold?.ids.contains(id) == true { AimPopups.shared.endHold() } }
            }
    }
}

// MARK: - The placing view's 2D gizmo and its blueprint lines (round 2, his notes of 12-11; round 3, his drawings of 12-11)

/// ★ His "the numbers attached to the 2D Gizmo ... If you tap the up button you can input a value to go up. Same with
/// down/left/right": the gizmo's four arrowheads round the load's point.
public enum LoadGizmoAxis: String, CaseIterable, Sendable {
    case up, down, left, right
    public var title: String {
        switch self { case .up: return "Up"; case .down: return "Down"; case .left: return "Left"; case .right: return "Right" }
    }
    /// The way it moves in the view (x right, y up).
    public var way: SIMD2<Float> {
        switch self {
        case .up: return SIMD2(0, 1)
        case .down: return SIMD2(0, -1)
        case .left: return SIMD2(-1, 0)
        case .right: return SIMD2(1, 0)
        }
    }
    /// The same on the screen (y down).
    public var screen: CGVector { CGVector(dx: CGFloat(way.x), dy: CGFloat(-way.y)) }
    public var isAcross: Bool { way.x != 0 }
}

/// The gizmo's number open in place: how far the load sits one way, or the angle (the protractor's).
public enum LoadGizmoField: Equatable, Sendable {
    case move(LoadGizmoAxis)
    case angle
    public var key: String {
        if case .move(let a) = self { return a.rawValue }
        return "angle"
    }
}

/// A handle of the gizmo under a finger.
public enum LoadGizmoHandle: Equatable, Sendable {
    /// The dot in the middle: a free move.
    case dot
    /// The ring: a turn about the point.
    case ring
    /// An arrowhead: a move along its line.
    case arrow(LoadGizmoAxis)
}

/// ★ The redesign (his 12-12: "re-make this but professionally ... Use it as a *guide*"): the gizmo's look. The two lines through
/// the middle and their arrowheads keep the colours of the model's axes they lie along (X red, Y green, Z blue, as the 3D gizmo's),
/// the ring the colour of the axis the view looks along. The colours are tuned for the dark page (each as light as the others, none
/// the load's own blue), and each axis also carries the 3D gizmo's glass: its dark body, its haze and its rim light
/// (TransformGizmoMetal's shader, the same numbers).
public enum LoadGizmoLook {
    public struct Tint: Equatable, Sendable {
        /// The axis's colour: its lines, arrowheads and ring.
        public let core: RGBA
        /// The 3D gizmo's glass in this axis's colour: its body, its haze and its rim light.
        public let body: RGBA, haze: RGBA, rim: RGBA
    }
    public static let x = Tint(core: RGBA(255, 99, 89), body: RGBA(38, 12, 13), haze: RGBA(219, 112, 107), rim: RGBA(255, 179, 173))
    public static let y = Tint(core: RGBA(58, 214, 106), body: RGBA(13, 34, 16), haze: RGBA(117, 219, 128), rim: RGBA(179, 255, 189))
    public static let z = Tint(core: RGBA(96, 168, 255), body: RGBA(10, 17, 34), haze: RGBA(87, 133, 219), rim: RGBA(153, 199, 255))

    /// The tint of a direction in the model: its main axis's.
    public static func tint(_ v: SIMD3<Float>) -> Tint {
        let a = simd_abs(v)
        if a.x >= a.y && a.x >= a.z { return x }
        return a.y >= a.z ? y : z
    }
}

/// ★ The redesign: three directions for him to pick from (the picture tests draw each); the one he picks stays, the others go.
public enum LoadGizmoStyle: String, CaseIterable, Sendable {
    /// Flat and precise: even hairline strokes, solid arrowheads, a white knob in the middle, the numbers on the app's value pills.
    case studio
    /// The main view's 3D gizmo, flattened: its liquid glass (dark tinted bodies, rim light, a top reflection), a glass hub.
    case glass
    /// An instrument: the ring a dial with a tick every 15° (its notches) and the load's mark on it, the arrowheads round buttons,
    /// a reticle on the point.
    case dial
}

/// ★ The redesign, his 9c (12-11: "a page looks IDENTICAL on every screen size; same ratios"): the gizmo's sizes on a screen — the
/// 13-inch iPad's, scaled evenly with the page (never bigger) — and its touch targets, a finger each (44 pt at least, never
/// scaled under it). The 13-inch layout is roomy enough that on the iPad mini every drawn handle still lies inside its own target
/// and no two targets overlap.
public struct LoadGizmoMetrics: Equatable, Sendable {
    /// The page's scale: this screen's short side over the 13-inch iPad's, never above 1.
    public let k: CGFloat
    public init(k: CGFloat) { self.k = Swift.min(1, Swift.max(0.5, k)) }
    public init(screen: CGSize) { self.init(k: Swift.min(screen.width, screen.height) / Self.referenceSide) }
    /// The 13-inch iPad's short side (pt): the layout's reference.
    public static let referenceSide: CGFloat = 1032
    public static let full = LoadGizmoMetrics(k: 1)

    // drawn, scaled with the page (pt)
    /// The arrowheads' middles, out from the point; an arrowhead's length and half width.
    public var headCentre: CGFloat { 112 * k }
    public var head: CGFloat { 28 * k }
    public var headHalf: CGFloat { 12 * k }
    public var tip: CGFloat { headCentre + head / 2 }
    /// The ring's band, and the dot in the middle.
    public var ringOuter: CGFloat { 54 * k }
    public var ringInner: CGFloat { 40 * k }
    public var dot: CGFloat { 13 * k }
    /// A line's stroke.
    public var line: CGFloat { 2.5 * k }

    // touch, a finger at least (pt)
    /// The dot's target (radius) and each arrowhead's.
    public var dotHit: CGFloat { 22 }
    public var headHit: CGFloat { 22 }
    /// The arrowheads' targets' centres: their drawn middles, never so close in that the ring's band is under a finger deep.
    public var radius: CGFloat { Swift.max(headCentre, dotHit + 44 + headHit) }
    /// The ring's band: from the dot's edge out to the arrowheads' targets.
    public var ringHit: ClosedRange<CGFloat> { dotHit ... (radius - headHit) }
    /// How far the gizmo's drawing and its targets reach round the point.
    public var outer: CGFloat { Swift.max(tip, radius + headHit) }
    /// What the gizmo and its numbers need round the point, kept inside the view.
    public var reach: CGFloat { outer + 8 * k }

    // the load's arrow (its length is fixed in mm, his 9a: the view zooms so that it reads this long)
    public var arrowLeast: CGFloat { 196 * k }
    public var arrowMost: CGFloat { 280 * k }
    /// ★ His 9f: the angle beside the arrow's round end, about this far from it on every screen.
    public static let angleFromEnd: CGFloat = 75
}

public enum LoadGizmoMath {
    /// ★ The 13-inch iPad's sizes (`LoadGizmoMetrics.full`); a smaller screen's are `LoadGizmoMetrics(screen:)`.
    public static var tip: CGFloat { LoadGizmoMetrics.full.tip }
    public static var head: CGFloat { LoadGizmoMetrics.full.head }
    public static var headHalf: CGFloat { LoadGizmoMetrics.full.headHalf }
    public static var ringOuter: CGFloat { LoadGizmoMetrics.full.ringOuter }
    public static var ringInner: CGFloat { LoadGizmoMetrics.full.ringInner }
    public static var dot: CGFloat { LoadGizmoMetrics.full.dot }
    public static var dotHit: CGFloat { LoadGizmoMetrics.full.dotHit }
    public static var ringHit: ClosedRange<CGFloat> { LoadGizmoMetrics.full.ringHit }
    public static var radius: CGFloat { LoadGizmoMetrics.full.radius }
    public static var headHit: CGFloat { LoadGizmoMetrics.full.headHit }
    public static var reach: CGFloat { LoadGizmoMetrics.full.reach }

    /// The handle under `p` (screen) for a gizmo at `c`, nil off its handles.
    public static func handle(at p: CGPoint, centre c: CGPoint, metrics m: LoadGizmoMetrics = .full) -> LoadGizmoHandle? {
        let d = hypot(p.x - c.x, p.y - c.y)
        if d <= m.dotHit { return .dot }
        for a in LoadGizmoAxis.allCases {
            let h = CGPoint(x: c.x + a.screen.dx * m.radius, y: c.y + a.screen.dy * m.radius)
            if hypot(p.x - h.x, p.y - h.y) <= m.headHit { return .arrow(a) }
        }
        return m.ringHit.contains(d) ? .ring : nil
    }

    /// The live numbers: the move across the view and up it, in the unit shown.
    public static func readout(offset: SIMD3<Float>, side: AimSide, unit: PartUnit) -> (across: Double, up: Double) {
        (unit.shown(simd_dot(offset, side.right)), unit.shown(simd_dot(offset, side.up)))
    }

    /// How far the load sits one way from the middle of its faces (in the unit shown): the number beside that arrowhead.
    public static func along(_ axis: LoadGizmoAxis, offset: SIMD3<Float>, side: AimSide, unit: PartUnit) -> Double {
        unit.shown(simd_dot(offset, side.right * axis.way.x + side.up * axis.way.y))
    }

    /// ★ Round 3: a number typed beside an arrowhead: the load then sits `value` (in the unit shown) that way from the middle of
    /// its faces — Up 15 is 15 up — the rest of its move kept.
    public static func typed(_ axis: LoadGizmoAxis, value: Double, start: SIMD3<Float>, side: AimSide, unit: PartUnit) -> SIMD3<Float> {
        let w = side.right * axis.way.x + side.up * axis.way.y
        return start + w * (unit.mm(value) - simd_dot(start, w))
    }

    /// A drag on one arrowhead: along its line only (either way), notched.
    public static func dragged(_ axis: LoadGizmoAxis, start: SIMD3<Float>, by: SIMD2<Float>, side: AimSide, unit: PartUnit) -> SIMD3<Float> {
        LoadWizardMath.moved(start: start, by: axis.isAcross ? SIMD2(by.x, 0) : SIMD2(0, by.y), side: side, unit: unit)
    }

    /// A drag round the ring: the turn the finger made about the point (model view, y up), on the angle it started at, notched
    /// 15°, within −180 … 180.
    public static func turned(startAngle: Float, centre c: SIMD2<Float>, from a: SIMD2<Float>, to b: SIMD2<Float>) -> Float {
        let a0 = atan2(a.y - c.y, a.x - c.x), a1 = atan2(b.y - c.y, b.x - c.x)
        let d: Float = (a1 - a0) * 180 / .pi
        return LoadPlacementMath.notched(deg: wrapped(startAngle + d))
    }

    static func wrapped(_ d: Float) -> Float {
        var v = d.truncatingRemainder(dividingBy: 360)
        if v > 180 { v -= 360 }
        if v < -180 { v += 360 }
        return v
    }

    /// ★ Round 3 (his his-triangle-dashed-arc.png: "a dashed line to indicate a protractor like arc. And please add the 30*
    /// next to it"): the protractor, centred on the arrow's round end (`base`, screen), out to its other end (`point`), from the
    /// straight-in way (`reference`, the view's, y up: straight down onto a top face) round to the arrow. Screen radians (y down):
    /// its start, and its sweep — the angle shown, turned the screen's way (−angle).
    /// ★ His 9b: each load's angle is measured from its own resting direction, and a Pull's round end (its tip) rests straight out
    /// from the faces as a Push's (its tail) does — so the arc starts on the leg for both, and an untouched Pull's is empty (0°).
    public static func protractor(base b: CGPoint, point p: CGPoint, reference r: SIMD2<Float>, tipAtPoint: Bool)
        -> (radius: CGFloat, start: CGFloat, sweep: CGFloat) {
        let start = atan2(-CGFloat(r.y), CGFloat(r.x))
        let end = atan2(p.y - b.y, p.x - b.x)
        var s = (end - start).truncatingRemainder(dividingBy: 2 * .pi)
        if s > .pi { s -= 2 * .pi }
        if s < -.pi { s += 2 * .pi }
        return (hypot(p.x - b.x, p.y - b.y), start, s)
    }

    /// Of `candidates`, the first clear of every keep-out (a point and its radius) and of every line (a segment and its gap); else
    /// the one with the most room.
    public static func spot(_ candidates: [CGPoint], keepOut: [(CGPoint, CGFloat)], lines: [(CGPoint, CGPoint, CGFloat)]) -> CGPoint {
        func room(_ p: CGPoint) -> CGFloat {
            var r = CGFloat.infinity
            for (a, b, gap) in lines {
                let dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy
                let t = l2 > 1e-6 ? Swift.max(0, Swift.min(1, ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2)) : 0
                r = Swift.min(r, hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy)) - gap)
            }
            for (q, k) in keepOut { r = Swift.min(r, hypot(p.x - q.x, p.y - q.y) - k) }
            return r
        }
        if let first = candidates.first(where: { room($0) >= 0 }) { return first }
        return candidates.max { room($0) < room($1) } ?? .zero
    }

    // MARK: ★ The touch targets a label or a number box keeps clear of (the independent review of round 3, findings 1 and 4)

    /// The gizmo's touch targets as discs (pt): the dot and the ring's band as one, out to the band's outer edge; each
    /// arrowhead's.
    public static func targets(gizmoAt p: CGPoint, metrics m: LoadGizmoMetrics = .full) -> [(CGPoint, CGFloat)] {
        [(p, m.ringHit.upperBound)] + LoadGizmoAxis.allCases.map { a in
            (CGPoint(x: p.x + a.screen.dx * m.radius, y: p.y + a.screen.dy * m.radius), m.headHit)
        }
    }

    /// How far a box (`size`, centred at `q`) keeps clear of a disc; below zero they overlap.
    public static func clearance(_ q: CGPoint, _ size: CGSize, disc c: CGPoint, _ r: CGFloat) -> CGFloat {
        let dx = Swift.max(abs(c.x - q.x) - size.width / 2, 0), dy = Swift.max(abs(c.y - q.y) - size.height / 2, 0)
        return hypot(dx, dy) - r
    }

    /// How far a box (`size`, centred at `q`) keeps clear of another box; below zero they overlap.
    public static func clearance(_ q: CGPoint, _ size: CGSize, box b: CGRect) -> CGFloat {
        let gx = Swift.max(b.minX - (q.x + size.width / 2), (q.x - size.width / 2) - b.maxX)
        let gy = Swift.max(b.minY - (q.y + size.height / 2), (q.y - size.height / 2) - b.maxY)
        return gx > 0 && gy > 0 ? hypot(gx, gy) : Swift.max(gx, gy)
    }

    /// Touch targets (pt): discs and boxes.
    public struct Targets {
        public var discs: [(CGPoint, CGFloat)]
        public var boxes: [CGRect]
        public init(discs: [(CGPoint, CGFloat)] = [], boxes: [CGRect] = []) { self.discs = discs; self.boxes = boxes }
        /// How far a box (`size`, centred at `q`) keeps clear of all of them; below zero it overlaps one.
        public func clearance(_ q: CGPoint, _ size: CGSize) -> CGFloat {
            var r = CGFloat.infinity
            for (c, k) in discs { r = Swift.min(r, LoadGizmoMath.clearance(q, size, disc: c, k)) }
            for b in boxes { r = Swift.min(r, LoadGizmoMath.clearance(q, size, box: b)) }
            return r
        }
    }

    /// The gap a label or a number box keeps from a touch target (pt).
    public static let targetGap: CGFloat = 4

    /// Of `candidates`, a box of `size` never on a touch target while any candidate is clear of them all (by `targetGap`); of
    /// those, the first clear of `keepOut` and `lines` too, else the one with the most room from them. No candidate clear of the
    /// targets: the one furthest from them.
    public static func spot(_ candidates: [CGPoint], size: CGSize, clear targets: Targets, keepOut: [(CGPoint, CGFloat)],
                            lines: [(CGPoint, CGPoint, CGFloat)]) -> CGPoint {
        let clear = candidates.filter { targets.clearance($0, size) >= targetGap }
        guard !clear.isEmpty else { return candidates.max { targets.clearance($0, size) < targets.clearance($1, size) } ?? .zero }
        return spot(clear, keepOut: keepOut, lines: lines)
    }

    /// A box's half extent along the screen direction `t` (radians).
    static func half(_ size: CGSize, along t: CGFloat) -> CGFloat { abs(cos(t)) * size.width / 2 + abs(sin(t)) * size.height / 2 }

    /// The last candidates for a box of `size`: round the gizmo at `p`, just out of its arrowheads' reach (16 ways).
    static func roundTheGizmo(_ p: CGPoint, size: CGSize, metrics m: LoadGizmoMetrics = .full) -> [CGPoint] {
        (0..<16).map { i in
            let t = CGFloat(i) * .pi / 8, r = m.outer + 6 + targetGap + half(size, along: t)
            return CGPoint(x: p.x + cos(t) * r, y: p.y + sin(t) * r)
        }
    }

    /// The gizmo as a label keeps out of it: its ring, and its two arms out to the arrowheads (a label is wider than it is tall).
    public static func keepOut(gizmoAt p: CGPoint, metrics m: LoadGizmoMetrics = .full) -> (points: [(CGPoint, CGFloat)], lines: [(CGPoint, CGPoint, CGFloat)]) {
        let a = m.outer + 6
        return ([(p, m.ringHit.upperBound + 8)],
                [(CGPoint(x: p.x - a, y: p.y), CGPoint(x: p.x + a, y: p.y), 30), (CGPoint(x: p.x, y: p.y - a), CGPoint(x: p.x, y: p.y + a), 42)])
    }
}

/// ★ His triangle (his-triangle-dashed-arc.png, 12-11), anchored at the arrow's round end (`base`), in the view (model mm, y up):
/// a leg from the base along the straight-in way (straight down onto a top face) to the faces' level, a leg along the faces to
/// their middle, the right-angle square at that inside corner, and the slant from the base to the faces' middle. The legs
/// measure from the BASE; X, Y and Z place the tip.
public struct LoadBlueprint: Equatable, Sendable {
    public let base: SIMD2<Float>, corner: SIMD2<Float>, faces: SIMD2<Float>
    public init(base: SIMD2<Float>, faces: SIMD2<Float>, reference r0: SIMD2<Float> = SIMD2(0, -1)) {
        let r = simd_length(r0) > 1e-6 ? simd_normalize(r0) : SIMD2<Float>(0, -1)
        self.base = base
        self.faces = faces
        corner = base + r * simd_dot(faces - base, r)
    }
    /// The leg along the straight-in way: up / down on a top face.
    public var upLeg: Float { simd_length(corner - base) }
    /// The leg along the faces, to their middle.
    public var acrossLeg: Float { simd_length(faces - corner) }
    /// The slant, base to the faces' middle.
    public var slant: Float { simd_length(faces - base) }

    /// The lines' gentle drift (pt): a slow sway of each line's middle, small, never a flicker; still with Reduce Motion.
    public static let drift: CGFloat = 1.6
    public static let period: Double = 3.2
    public static func sway(t: Double, phase: Double, length: CGFloat, still: Bool) -> CGFloat {
        guard !still else { return 0 }
        let k = Swift.min(1, length / 60)
        return drift * k * CGFloat(sin(2 * .pi * t / period + phase))
    }
}
