// AimPopup — the load placement wizard (release 30; his notes of 12-09, his answers of 12-10; plan load-placement-plan.md §4).
// It was the aim pop-up of "Loads and lists" §6 (his go 2026-11-30); rebuilt to his notes:
//
//   "the wizard should have exact rotation angles in degrees as well as changes in xyz positioning in mm - both done by dragging
//    and done by inputting a number into a field. It should also have the notches showing when you decide to rotate/move in any
//    direction." · "There should be a dotted line and it should show the amount of space in between." · "The image should zoom
//    proportional to the amount of space we are putting in between it and the load." · "There should also be a *top* view".
//
// The app's centred pop-up, most of the screen: one flat view at a time, switched by name (Left / Right / Top, his answer 4);
// the part's ghost outline, the load's faces and its arrow, standing where the load acts. The arrow's end turns it (15°
// notches), the ring at its point moves it (1 mm or 0.05 in notches, his answer 5), and the ticks show while dragging. The
// fields — Angle (in this view) and X / Y / Z (the move from the middle of the faces) — follow the drag and set it typed. A
// dotted line runs from the load's point to the nearest point of the part, labelled with the gap; the view zooms to keep the
// part and the arrow in sight as the gap grows. mm / in starts in the part's import unit and is kept in the project (his
// answer 1). Done returns to the main view, which never moved; the wizard button by the arrow opens it again.
import SwiftUI
import simd
import TopOptDesign

/// The placement state, shared (no @State on the workspace view, whose size the iPad's main stack pays for).
@MainActor public final class AimPopups: ObservableObject {
    public static let shared = AimPopups()
    /// The load in the wizard (nil: closed).
    @Published public private(set) var open: GroupLoad?
    /// The wizard's view.
    @Published public var view: LoadWizardView = .left
    /// ★ Release 30: the picked load (`GroupLoad.id`) — solid, with the gizmo and the wizard button on an Aim load. Its group is
    /// the selected one; nil, or a load of another group, means that group's first load.
    @Published public var picked: String?
    /// Tap-and-hold on a pile: its loads (cascade order), the highlight, and where the finger went down.
    @Published public var hold: LoadHold?
    public struct LoadHold: Equatable {
        public var ids: [String]
        public var index: Int
        public var start: Int
        public var at: CGPoint
    }
    /// The load under the hold list's highlight: lifted and solid.
    public var presented: String? { hold.flatMap { $0.ids.indices.contains($0.index) ? $0.ids[$0.index] : nil } }

    /// ★ Round 2: the placing view's gizmo field that is open (a move one way, or the angle), nil when none.
    @Published public var gizmoField: LoadGizmoField? = nil

    /// The gizmo drag's start move and its last notch (for the click on each one).
    var gizmoStartOffset: SIMD3<Float> = .zero
    var gizmoLastNotch: SIMD3<Float>? = nil

    /// When the last hold let go (a tap that ends a hold is the hold's, not a second pick).
    private var holdEnded: Date? = nil
    public var holdJustEnded: Bool { holdEnded.map { Date().timeIntervalSince($0) < 0.5 } ?? false }
    public func endHold() { hold = nil; holdEnded = Date() }

    public func show(_ l: GroupLoad) { open = l; picked = l.id; gizmoField = nil }
    /// Done: back to the main view, which never moved.
    public func done() { open = nil; gizmoField = nil }
    public func close() { open = nil; gizmoField = nil }
}

public enum AimPopupCopy {
    public static func title(_ name: String) -> String { "Place \(name)" }
    public static let caption = "Drag the arrow, or type"
    public static let done = "Done"
    public static let moveCaption = "Move from the faces"
    public static let info = "Drag the arrow\u{2019}s round end, or the ring round its point, to turn it: it clicks every 15\u{00B0}. "
        + "Drag the dot in the middle to move it, or one of the four arrows to move it along that line: it clicks every 1 mm "
        + "(0.05 in). Tap an arrow to type how far the load sits that way, or the angle by the arc to type it. The dashed "
        + "triangle runs from the arrow\u{2019}s round end to the middle of its faces, each leg with its length, and the dashed "
        + "arc shows the angle. The view zooms to keep them in sight. On the right: the angle in this view, and X, Y and Z, the "
        + "move of the arrow\u{2019}s point from the middle of the faces. Left, Right and Top show one flat view at a time. Done "
        + "takes you back to your view, where the gizmo moves and turns it too."
}

struct AimPopupLayer: View {
    @ObservedObject var project: ProjectModel
    @ObservedObject private var popups = AimPopups.shared
    /// The view drawn, its outline and the load's faces on it — made once per view.
    @State private var drawn: Drawn? = nil
    /// The part's nearest point to the load's point (the gap line), found off the main thread.
    @State private var near: (point: SIMD3<Float>, to: SIMD3<Float>)? = nil
    /// A drag under way: what it moves, and the zoom it started with (held while the finger is down, so it keeps control).
    @State private var drag: WizardDrag? = nil
    @State private var lastNotch: String? = nil
    /// When the last drag let go (a gizmo arrow's tap that ends a drag is the drag's, not a field to open).
    @State private var lastDragEnd = Date.distantPast
    /// ★ (The independent review of round 3, finding 6) On while a handle's drag is on: SwiftUI resets it on a cancel as on the
    /// end, so a cancelled drag (its end never fires) is let go too.
    @GestureState private var gesturing = false
    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    /// Reduce Motion, or Settings › Skip all animations (the workspace's rule): the zoom snaps after a drag.
    private var reduceMotion: Bool { systemReduceMotion || AppSettings.skipAllAnimations }

    enum WizardDrag: Equatable {
        case turn(fit: Fit)
        case move(fit: Fit, startOffset: SIMD3<Float>, grab: SIMD2<Float>, startPoint: SIMD2<Float>)
        /// ★ Round 2: one of the gizmo's four arrowheads (along its line); ★ round 3: its ring (round the point).
        case axis(fit: Fit, axis: LoadGizmoAxis, startOffset: SIMD3<Float>, grab: SIMD2<Float>, startPoint: SIMD2<Float>)
        case ring(fit: Fit, startAngle: Float, grab: SIMD2<Float>, centre: SIMD2<Float>)
        var fit: Fit {
            switch self {
            case .turn(let f): return f
            case .move(let f, _, _, _): return f
            case .axis(let f, _, _, _, _): return f
            case .ring(let f, _, _, _): return f
            }
        }
    }

    struct Drawn: Equatable, @unchecked Sendable {
        let key: String
        let side: AimSide
        let outline: [SIMD4<Float>]   // (ax, ay, bx, by)
        let faces: [[SIMD2<Float>]]
        /// ★ Round 2: the load's faces as their outline (the edges one face triangle has alone), never a fill.
        let faceEdges: [SIMD4<Float>]
        let box: (lo: SIMD2<Float>, hi: SIMD2<Float>)
        static func == (a: Drawn, b: Drawn) -> Bool { a.key == b.key }
    }

    /// How much of the screen the card takes (his "fills most of the screen").
    static let share: CGFloat = 0.9
    static let fieldsWidth: CGFloat = 230

    var body: some View {
        if let l = popups.open, let g = project.selection.groups.first(where: { $0.id == l.group }),
           let load = project.currentLoad(l), load.kind != .gravity {
            GeometryReader { geo in
                ZStack {
                    Rectangle().fill(Color.black.opacity(0.35))   // the dim: the whole screen
                        .contentShape(Rectangle())
                        .onTapGesture { }                          // nothing under it takes the touch
                    card(g, load, LoadGizmoMetrics(screen: geo.size))   // ★ his 9c: the gizmo scales evenly with the page
                        .frame(width: geo.size.width * Self.share, height: geo.size.height * Self.share)
                        .position(x: geo.size.width / 2, y: geo.size.height / 2)
                }
            }
            .ignoresSafeArea()
            .transition(.opacity)
            .zIndex(90)
        }
    }

    private var unit: PartUnit { project.force.placeUnitShown }

    private func title(_ g: SelectionGroup, _ l: GroupLoad) -> String {
        guard let id = l.load, let i = project.force.extraLoads(g.id).firstIndex(where: { $0.id == id }) else {
            return AimPopupCopy.title(g.name)
        }
        return AimPopupCopy.title(g.name) + " \u{00B7} " + ExtraLoadCopy.title(i + 1)
    }

    @ViewBuilder private func card(_ g: SelectionGroup, _ l: GroupLoad, _ m: LoadGizmoMetrics) -> some View {
        VStack(spacing: DS.Space.m) {
            HStack(spacing: DS.Space.s) {
                Text(title(g, l)).dsStyle(DS.TypeScale.title).foregroundStyle(DS.Color.textPrimary.color).lineLimit(1)
                AppInfoButton(title: title(g, l), text: AimPopupCopy.info, label: "About placing a load")
                Spacer(minLength: DS.Space.s)
                switcher(PartUnit.allCases, title: { $0.short }, selected: unit, key: { "loadWizardUnit-\($0.short)" }) {
                    project.force.setPlaceUnit($0)
                }
                PillButton(AimPopupCopy.done) { popups.done() }
                    .background(CornerPairStyle.publish("aimDone"))
                    .accessibilityIdentifier("aim-done")
            }
            HStack(spacing: DS.Space.m) {
                switcher(LoadWizardView.allCases, title: { $0.title }, selected: popups.view, key: { "loadWizardView-\($0.rawValue)" }) {
                    popups.view = $0
                }
                Text(AimPopupCopy.caption).font(.system(size: 13)).foregroundStyle(DS.Color.textSecondary.color)
                Spacer(minLength: 0)
            }
            HStack(alignment: .top, spacing: DS.Space.m) {
                GeometryReader { c in canvas(g, l, size: c.size, m: m) }
                    .background(RoundedRectangle(cornerRadius: 14).fill(Color.black.opacity(0.25)))
                    .clipShape(RoundedRectangle(cornerRadius: 14))
                    .background(CornerPairStyle.publish("aimCanvas"))
                fields(g, l).frame(width: Self.fieldsWidth)
            }
        }
        .padding(DS.Space.xl)
        .background(RoundedRectangle(cornerRadius: DS.Radius.panel).fill(Self.solid)   // ★ round 2: solid, nothing shows through
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panel).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .dsShadow(DS.Shadow.panel)
        .background(CornerPairStyle.publish("aimPopup"))
        .accessibilityIdentifier("aim-popup")
    }

    /// A row of capsules, one on (Left / Right / Top; mm / in): 44 pt targets, each its own published frame.
    private func switcher<T: Hashable>(_ all: [T], title: @escaping (T) -> String, selected: T, key: @escaping (T) -> String,
                                       pick: @escaping (T) -> Void) -> some View {
        HStack(spacing: 2) {
            ForEach(all, id: \.self) { v in
                Button { pick(v) } label: {
                    Text(title(v)).font(.system(size: 14, weight: .semibold))
                        .foregroundStyle((v == selected ? DS.Color.textPrimary : DS.Color.textSecondary).color)
                        .padding(.horizontal, DS.Space.l).frame(minWidth: 56, minHeight: 36)
                        .background(Capsule().fill(v == selected ? DS.Color.fillSelected.color : Color.clear))
                        .frame(minHeight: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .background(CornerPairStyle.publish(key(v)))
                .accessibilityAddTraits(v == selected ? [.isButton, .isSelected] : .isButton)
                .accessibilityIdentifier(key(v))
            }
        }
        .padding(2)
        .background(Capsule().fill(DS.Color.fillSubtle.color))
    }

    // MARK: the fields (his "exact rotation angles in degrees as well as changes in xyz positioning")

    @ViewBuilder private func fields(_ g: SelectionGroup, _ l: GroupLoad) -> some View {
        let geo = geometry(g, l)
        VStack(alignment: .leading, spacing: DS.Space.s) {
            if let geo {
                fieldRow("Angle", key: "angle", value: Double(geo.angle.rounded()), unit: "\u{00B0}", step: 15, range: -180 ... 180,
                         decimals: 0) { v in
                    guard let now = project.currentLoad(l), let side = drawn?.side,
                          let cur = project.loadArrowDirection(g, now) else { return }
                    project.setLoadAim(now, force: LoadWizardMath.direction(angle: Float(v), current: cur.dir,
                                                                            straightIn: geo.rest, side: side))
                }
                Text(AimPopupCopy.moveCaption).dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textSecondary.color)
                    .padding(.top, DS.Space.s)
                let span = Double(max(10, (project.viewerMesh?.bounds.radius ?? 100) * 4)) / unit.scaleToMM
                ForEach(0..<3, id: \.self) { i in
                    fieldRow(["X", "Y", "Z"][i], key: ["x", "y", "z"][i], value: unit.shown(geo.offset[i]), unit: unit.short,
                             step: Double(unit.notchMM) / unit.scaleToMM, range: -span ... span, decimals: unit.decimals) { v in
                        guard let now = project.currentLoad(l) else { return }
                        var o = now.activeOffset
                        o[i] = unit.mm(v)
                        place(g, now, offset: o)
                    }
                }
                HStack(spacing: DS.Space.xs) {
                    Image(systemName: "ruler").font(.system(size: 12, weight: .semibold)).foregroundStyle(DS.Color.textTertiary.color)
                    Text("Gap \(unit.text(geo.gap))").dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textPrimary.color)
                        .monospacedDigit()
                }
                .padding(.top, DS.Space.s)
                .background(CornerPairStyle.publish("loadWizardGap"))
            }
            Spacer(minLength: 0)
        }
        .background(CornerPairStyle.publish("loadWizardFields"))
    }

    private func fieldRow(_ title: String, key: String, value: Double, unit: String, step: Double, range: ClosedRange<Double>,
                          decimals: Int, commit: @escaping (Double) -> Void) -> some View {
        HStack(spacing: DS.Space.s) {
            Text(title).dsStyle(DS.TypeScale.caption).fontWeight(.bold).foregroundStyle(DS.Color.textPrimary.color)
                .frame(width: 48, alignment: .leading)
            Spacer(minLength: 0)
            NumberField(key: "loadWizard-\(key)", title: title,
                        spec: FlexNumberSpec(value: min(max(value, range.lowerBound), range.upperBound), unit: unit, step: step,
                                             range: range, decimals: decimals),
                        allowsNegative: true, onCommit: commit)
        }
        .frame(minHeight: 44)
        .background(CornerPairStyle.publish("loadWizardField-\(key)"))
    }

    // MARK: the load in this view

    /// What the view shows of the load: where it acts and its arrow, its straight-in direction, its angle and move, the gap.
    /// ★ His 9b: `rest`, the load's own resting direction (a Push straight in, a Pull straight out), is its angle's 0°.
    struct Geometry {
        let point: SIMD3<Float>, centre: SIMD3<Float>, dir: SIMD3<Float>, tipAtPoint: Bool, straightIn: SIMD3<Float>
        let rest: SIMD3<Float>
        let offset: SIMD3<Float>, angle: Float, gap: Float, near: SIMD3<Float>?
    }

    /// ★ His 9b: a load's resting direction — the way it points untouched: a Push (its tip on the point) straight in, a Pull
    /// straight out. Its round end rests straight out from the faces either way.
    static func rest(straightIn s: SIMD3<Float>, tipAtPoint: Bool) -> SIMD3<Float> { tipAtPoint ? s : -s }

    private func geometry(_ g: SelectionGroup, _ l: GroupLoad) -> Geometry? {
        guard let side = drawn?.side, let centre = project.loadAnchorModel(g), let a = project.loadArrowDirection(g, l) else { return nil }
        let point = centre + l.activeOffset
        let straight = project.loadArrowNormal(g, aim: nil).map { -$0 } ?? a.dir
        let n = near.flatMap { $0.point == point ? $0.to : nil }
        let rest = Self.rest(straightIn: straight, tipAtPoint: a.tipAtAnchor)
        return Geometry(point: point, centre: centre, dir: a.dir, tipAtPoint: a.tipAtAnchor, straightIn: straight, rest: rest,
                        offset: l.activeOffset, angle: LoadWizardMath.angle(a.dir, straightIn: rest, side: side),
                        gap: n.map { simd_length($0 - point) } ?? 0, near: n)
    }

    /// A move off the faces: the load becomes an Aim load (its direction kept as its own) and acts there.
    private func place(_ g: SelectionGroup, _ l: GroupLoad, offset: SIMD3<Float>) {
        if !l.isAim, let a = project.loadArrowDirection(g, l) { project.setLoadAim(l, force: a.dir) }
        guard let now = project.currentLoad(l) else { return }
        project.setLoadPoint(now, offset: offset)
    }

    // MARK: the view

    private func sideKey(_ l: GroupLoad) -> String { l.id + "-" + popups.view.rawValue }

    /// The gap's search, off the main thread.
    struct NearInput: @unchecked Sendable { let mesh: ViewerMesh, point: SIMD3<Float> }

    /// What a view is made from, read from the project on the main thread.
    struct DrawInput: @unchecked Sendable {
        let mesh: ViewerMesh, faces: Set<FaceID>, up: SIMD3<Float>, view: LoadWizardView, key: String
    }

    private func drawInput(_ g: SelectionGroup, _ l: GroupLoad) -> DrawInput? {
        guard let mesh = project.viewerMesh else { return nil }
        return DrawInput(mesh: mesh, faces: Set(g.faces).union(project.latticeRegionCoveredFaces(g)),
                         up: -(project.force.gravity.map { simd_normalize($0) } ?? SIMD3<Float>(0, 0, -1)),
                         view: popups.view, key: sideKey(l))
    }

    /// The view for this load (made once, off the main thread: a big part's outline takes a moment).
    nonisolated static func makeDrawn(_ i: DrawInput) -> Drawn {
        let side = i.view.side(up: i.up)
        let segs = AimPopupMath.outline(i.mesh, side: side).map { SIMD4<Float>($0.0.x, $0.0.y, $0.1.x, $0.1.y) }
        var lo = SIMD2<Float>(repeating: .greatestFiniteMagnitude), hi = -lo
        for s in segs { lo = simd_min(lo, simd_min(SIMD2(s.x, s.y), SIMD2(s.z, s.w))); hi = simd_max(hi, simd_max(SIMD2(s.x, s.y), SIMD2(s.z, s.w))) }
        if segs.isEmpty {
            let b = i.mesh.bounds
            let a = side.project(b.min), c = side.project(b.max)
            lo = simd_min(a, c); hi = simd_max(a, c)
        }
        let tris = AimPopupMath.faceTriangles(i.mesh, faces: i.faces, side: side)
        return Drawn(key: i.key, side: side, outline: segs, faces: tris,
                     faceEdges: faceOutline(i.mesh, faces: i.faces, side: side), box: (lo, hi))
    }

    /// The load's faces' outline in a view: the mesh edges only one of their triangles has (matched by position, so a face
    /// whose corners are not shared still has one outline), projected — a face seen squarely is its rim, edge-on its line.
    nonisolated static func faceOutline(_ mesh: ViewerMesh, faces: Set<FaceID>, side: AimSide) -> [SIMD4<Float>] {
        guard !faces.isEmpty else { return [] }
        struct Edge: Hashable { let a: SIMD3<Int32>, b: SIMD3<Int32> }
        let pos = mesh.positions, idx = mesh.indices
        func p(_ k: UInt32) -> SIMD3<Float> { let b = Int(k) * 3; return SIMD3(pos[b], pos[b + 1], pos[b + 2]) }
        func q(_ v: SIMD3<Float>) -> SIMD3<Int32> {
            SIMD3(Int32((v.x * 1e4).rounded()), Int32((v.y * 1e4).rounded()), Int32((v.z * 1e4).rounded()))
        }
        func less(_ a: SIMD3<Int32>, _ b: SIMD3<Int32>) -> Bool { (a.x, a.y, a.z) < (b.x, b.y, b.z) }
        var seen: [Edge: (n: Int, a: SIMD3<Float>, b: SIMD3<Float>)] = [:]
        var t = 0
        while t + 2 < idx.count {
            let tri = t / 3
            if tri < mesh.faceIDs.count, faces.contains(mesh.faceIDs[tri]) {
                let v = [p(idx[t]), p(idx[t + 1]), p(idx[t + 2])]
                for i in 0..<3 {
                    let a = v[i], b = v[(i + 1) % 3]
                    let qa = q(a), qb = q(b)
                    if qa == qb { continue }
                    let k = less(qa, qb) ? Edge(a: qa, b: qb) : Edge(a: qb, b: qa)
                    seen[k, default: (0, a, b)].n += 1
                }
            }
            t += 3
        }
        return seen.values.filter { $0.n == 1 }.map { e in
            let a = side.project(e.a), b = side.project(e.b)
            return SIMD4(a.x, a.y, b.x, b.y)
        }
    }

    /// ★ His 9a: the arrow's length in the wizard, fixed in mm (the 3D view's part-sized length): its round end, where the triangle
    /// starts, sits this far from its tip on every iPad and at every zoom, so the legs' lengths are the load's own.
    private var arrowLength: Float { LoadArrow3D.length(forRadius: project.viewerMesh?.bounds.radius ?? 50) }

    /// ★ The redesign: the direction drawn — the picture tests draw each; the one he picks stays.
    static var style: LoadGizmoStyle = .studio

    @ViewBuilder private func canvas(_ g: SelectionGroup, _ l: GroupLoad, size: CGSize, m: LoadGizmoMetrics) -> some View {
        if let d = drawn, d.key == sideKey(l), let geo = geometry(g, l) {
            let p2 = d.side.project(geo.point)
            let placed = Self.placed(side: d.side, point: geo.point, centre: geo.centre, dir: geo.dir, tipAtPoint: geo.tipAtPoint,
                                     straightIn: geo.straightIn, near: geo.near, angle: geo.angle, arrowLength: arrowLength,
                                     size: size, metrics: m, held: drag?.fit)
            let fit = placed.fit, tri = placed.tri, arc = placed.arc, marks = placed.marks
            let at = placed.at, freeAt = placed.freeAt, facesAt = placed.facesAt, cornerAt = placed.cornerAt
            let tints = (across: LoadGizmoLook.tint(d.side.right), up: LoadGizmoLook.tint(d.side.up), ring: LoadGizmoLook.tint(d.side.look))
            let moveAxis: LoadGizmoAxis? = { if case .move(let a)? = popups.gizmoField { return a }; return nil }()
            let style = Self.style
            let loadShade = shade(g, l)
            ZStack(alignment: .topLeading) {
                Canvas { ctx, _ in
                    var ghost = Path()   // ★ round 2: the part in its neutral colour, the load's faces as their outline — no fill
                    for s in d.outline { ghost.move(to: fit.pt(SIMD2(s.x, s.y))); ghost.addLine(to: fit.pt(SIMD2(s.z, s.w))) }
                    ctx.stroke(ghost, with: .color(Self.clay.opacity(0.85)), lineWidth: 1.25)
                    var faces = Path()
                    for e in d.faceEdges { faces.move(to: fit.pt(SIMD2(e.x, e.y))); faces.addLine(to: fit.pt(SIMD2(e.z, e.w))) }
                    ctx.stroke(faces, with: .color(g.color.color), style: StrokeStyle(lineWidth: 2.5 * m.k, lineCap: .round, lineJoin: .round))
                    Self.facesMark(ctx, at: facesAt, colour: g.color.color, k: m.k)
                    Self.notches(ctx, drag: drag, at: at, radius: hypot(freeAt.x - at.x, freeAt.y - at.y),
                                 notchPoints: CGFloat(unit.notchMM * fit.scale), side: d.side, fit: fit, m: m)
                    Self.protractorArc(ctx, base: freeAt, arc: arc, lit: popups.gizmoField == .angle, style: style, shade: loadShade, m: m)
                }
                .allowsHitTesting(false)
                // ★ his triangle: from the arrow's round end to the middle of its faces (it moves with the load)
                LoadBlueprintLines(point: freeAt, corner: cornerAt, faces: facesAt, look: Self.annotation(style, shade: loadShade, k: m.k))
                    .allowsHitTesting(false)
                Canvas { ctx, _ in   // ★ the gizmo under the load's arrow; its handles (views) over both
                    Self.drawGizmo(ctx, at: at, across: tints.across, up: tints.up, ring: tints.ring,
                                   ringLit: { if case .ring? = drag { return true }; return false }(), style: style, m: m)
                    Self.drawArrow(ctx, from: geo.tipAtPoint ? freeAt : at, to: geo.tipAtPoint ? at : freeAt, color: loadShade,
                                   tipInset: geo.tipAtPoint ? (style == .dial ? 19 : 15) * m.k : Self.knob(m) / 2 + 2 * m.k, style: style, m: m)
                }
                .allowsHitTesting(false)
                if hypot(cornerAt.x - freeAt.x, cornerAt.y - freeAt.y) > 24, tri.upLeg > 0.05 {
                    legLabel(tri.upLeg, key: "up", m: m).position(marks.up)
                }
                if hypot(facesAt.x - cornerAt.x, facesAt.y - cornerAt.y) > 24, tri.acrossLeg > 0.05 {
                    legLabel(tri.acrossLeg, key: "across", m: m).position(marks.across)
                }
                ringHandle(g, l, geo: geo, side: d.side, fit: fit, point: p2, m: m).position(at)
                ForEach(LoadGizmoAxis.allCases, id: \.self) { a in
                    gizmoArrow(g, l, a, tint: a.isAcross ? tints.across : tints.up, geo: geo, side: d.side, fit: fit, point: p2, m: m)
                        .position(x: at.x + a.screen.dx * m.radius, y: at.y + a.screen.dy * m.radius)
                }
                moveHandle(at: at, m: m) { finger, start, first in
                    let began = WizardDrag.move(fit: fit, startOffset: geo.offset, grab: fit.model(start), startPoint: p2)
                    if first { drag = began; popups.gizmoField = nil; ClearanceHaptics.grab() }
                    guard case let .move(f, startOffset, grab, _) = first ? began : (drag ?? began),
                          let now = project.currentLoad(l) else { return }
                    let o = LoadWizardMath.moved(start: startOffset, by: f.model(finger) - grab, side: d.side, unit: unit)
                    let key = "\(o)"
                    if key != lastNotch { lastNotch = key; ClearanceHaptics.detent() }
                    place(g, now, offset: o)
                }
                turnHandle(at: freeAt, shade: loadShade, m: m) { finger, first in
                    if first { drag = .turn(fit: fit); popups.gizmoField = nil; ClearanceHaptics.grab() }
                    let f = first ? fit : (drag?.fit ?? fit)
                    guard let now = project.currentLoad(l), let cur = project.loadArrowDirection(g, now),
                          let dir = LoadWizardMath.dragged(handle: f.model(finger), point: p2, tipAtPoint: cur.tipAtAnchor,
                                                           current: cur.dir, straightIn: geo.rest, side: d.side) else { return }
                    let key = "\(LoadWizardMath.angle(dir, straightIn: geo.rest, side: d.side).rounded())"
                    if key != lastNotch { lastNotch = key; ClearanceHaptics.detent() }
                    project.setLoadAim(now, force: dir)
                }
                angleMark(g, l, geo: geo, side: d.side, m: m).position(marks.angle)
                if let a = moveAxis {
                    let spec = moveSpec(a, geo: geo, side: d.side)
                    moveField(g, l, a, spec: spec, side: d.side)
                        .position(Self.fieldSpot(a, point: at, base: freeAt, angle: marks.angle, angleBox: placed.angleBox,
                                                 box: Self.fieldBox(spec.text, unit: spec.unit), size: size, metrics: m))
                }
                if moving {   // the live numbers while a move is under way, beside the up and the right arrowheads
                    let read = LoadGizmoMath.readout(offset: geo.offset, side: d.side, unit: unit)
                    gizmoNumber(number(read.up), key: "up", m: m).position(Self.numberSpot(.up, point: at, base: freeAt, size: size, metrics: m))
                    gizmoNumber(number(read.across), key: "across", m: m)
                        .position(Self.numberSpot(.right, point: at, base: freeAt, size: size, metrics: m))
                }
            }
            .coordinateSpace(name: Self.space)
            // ★ (the independent review of round 3, finding 6) a drag never left behind: one whose gesture was cancelled, or whose
            // view went (Done, another view, another load) — the next opening starts at rest, its own framing, its arrows tappable
            .onChange(of: gesturing) { on in if !on { endDrag() } }
            .onAppear { resetDrag() }
            .onDisappear { resetDrag() }
            .task(id: geo.point) {   // the gap: the part's nearest point, found off the main thread
                guard let mesh = project.viewerMesh else { return }
                let input = NearInput(mesh: mesh, point: geo.point)
                let to = await Task.detached(priority: .userInitiated) { LoadPlacementMath.nearestOnPart(input.mesh, to: input.point) }.value
                if let to { near = (input.point, to) }
            }
        } else {
            ProgressView().frame(maxWidth: .infinity, maxHeight: .infinity)
                .task(id: sideKey(l)) {
                    guard let input = drawInput(g, l) else { return }
                    let d = await Task.detached(priority: .userInitiated) { AimPopupLayer.makeDrawn(input) }.value
                    if d.key == sideKey(l) { drawn = d }
                }
        }
    }

    /// ★ Where the placing view puts everything (pt, in the canvas): its fit, the load's point and the arrow's round end, the
    /// triangle, the protractor, and the places of the angle and the legs' lengths. The canvas's maths and its tests' alike (the
    /// independent review of round 3: the angle and the number boxes against the gizmo's touch targets, every angle, every iPad).
    struct Placed {
        let fit: Fit
        let tri: LoadBlueprint
        let at: CGPoint, freeAt: CGPoint, facesAt: CGPoint, cornerAt: CGPoint
        let arc: (radius: CGFloat, start: CGFloat, sweep: CGFloat)
        /// The angle by the arc as a box (its open number's: it opens in place).
        let angleBox: CGSize
        let marks: Marks
    }

    /// `held`: the fit a drag started with (it keeps control while the finger is down). `metrics`: the gizmo's sizes on this
    /// screen (his 9c).
    static func placed(side: AimSide, point: SIMD3<Float>, centre: SIMD3<Float>, dir: SIMD3<Float>, tipAtPoint: Bool,
                       straightIn: SIMD3<Float>, near: SIMD3<Float>?, angle: Float, arrowLength: Float, size: CGSize,
                       metrics m: LoadGizmoMetrics = .full, held: Fit? = nil) -> Placed {
        let p2 = side.project(point)
        let s = AimPopupMath.screenAngle(dir, side: side)
        let u2 = SIMD2<Float>(cos(s.deg * .pi / 180), sin(s.deg * .pi / 180)) * max(s.inPlane, 0.35)
        let n2 = near.map { side.project($0) }
        let a2 = side.project(centre)
        // ★ his 9a: the arrow `arrowLength` mm long — its round end a fixed way from its tip in the model, whatever the zoom or
        // the iPad; the view frames the load, its faces and the part's nearest point round it (round 2: the zoom follows the move)
        let back = (tipAtPoint ? -u2 : u2) * arrowLength
        let focus = LoadWizardMath.frame(part: (lo: p2, hi: p2), points: [a2] + (n2.map { [$0] } ?? []), margin: arrowLength * 0.15)
        let fit = held ?? Self.viewFit(focus, point: p2, arrow: back, size: size, metrics: m)
        let free2 = p2 + back
        let at = fit.pt(p2), freeAt = fit.pt(free2), facesAt = fit.pt(a2)
        // ★ round 3 (his drawings): the triangle and the protractor at the arrow's round end
        let ref = LoadWizardMath.reference(straightIn: straightIn, side: side)
        let tri = LoadBlueprint(base: free2, faces: a2, reference: ref)
        let cornerAt = fit.pt(tri.corner)
        let arc = LoadGizmoMath.protractor(base: freeAt, point: at, reference: ref, tipAtPoint: tipAtPoint)
        let angleBox = Self.angleBox(angle)
        let marks = Self.marks(point: at, base: freeAt, corner: cornerAt, faces: facesAt, arc: arc, angleBox: angleBox, size: size,
                               metrics: m)
        return Placed(fit: fit, tri: tri, at: at, freeAt: freeAt, facesAt: facesAt, cornerAt: cornerAt, arc: arc, angleBox: angleBox,
                      marks: marks)
    }

    /// ★ (The independent review of round 3, finding 4) A number box as it opens in place, from its number and unit (pt): a
    /// little over its drawn size, never under — NumberField's face (the number at 14 pt, the unit at 12 pt, the ↕, 9 pt each
    /// side, 74 pt at least) in its 44 pt target, on its 3 pt backing.
    static func fieldBox(_ number: String, unit: String) -> CGSize {
        let face = 18 + 9 * CGFloat(number.count) + (unit.isEmpty ? 0 : 4 + 11 * CGFloat(unit.count)) + 4 + 8
        return CGSize(width: max(NumberField.Size.setting.minWidth, face) + 6, height: NumberField.target + 6)
    }

    /// The angle by the arc as a box: its open number's, which is wider than the angle it opens from, in its place.
    static func angleBox(_ deg: Float) -> CGSize { fieldBox(FlexNumberSpec.format(Double(deg.rounded()), decimals: 0), unit: "\u{00B0}") }

    /// The placing view's touch targets a label or a number box keeps clear of: the gizmo's, and the arrow's round end.
    static func targets(point p: CGPoint, base b: CGPoint, metrics m: LoadGizmoMetrics = .full) -> LoadGizmoMath.Targets {
        LoadGizmoMath.Targets(discs: LoadGizmoMath.targets(gizmoAt: p, metrics: m) + [(b, DragHandle.size / 2)])
    }

    /// A move under way (the dot or an arrowhead): its numbers show.
    private var moving: Bool {
        switch drag {
        case .move?, .axis?: return true
        default: return false
        }
    }

    /// The view's fit: the load, its faces and the part's nearest point framed, with the arrow (`arrow`, model mm, from the point
    /// to its round end) and the gizmo's room round the point inside too — a few rounds, as the gizmo's room in the model follows
    /// the zoom. ★ His 9a: the arrow is a fixed length in mm, so the zoom keeps it between its least and most length on the
    /// screen: zoomed out round the same middle where it would read longer; zoomed in on the gizmo and the arrow where it would
    /// read shorter (the faces' middle then kept in sight as far as it can be).
    static let fitPad: CGFloat = 48
    static func viewFit(_ focus: (lo: SIMD2<Float>, hi: SIMD2<Float>), point p2: SIMD2<Float>, arrow back: SIMD2<Float>, size: CGSize,
                        metrics m: LoadGizmoMetrics = .full) -> Fit {
        let end = p2 + back
        func room(_ s: Float) -> [SIMD2<Float>] {
            let g = Float(m.reach) / s
            return [end, p2 + SIMD2(g, 0), p2 - SIMD2(g, 0), p2 + SIMD2(0, g), p2 - SIMD2(0, g)]
        }
        let pad = fitPad * m.k
        var fit = Fit(box: LoadWizardMath.frame(part: focus, points: [end], margin: 0), size: size, pad: m.reach)
        for _ in 0..<8 { fit = Fit(box: LoadWizardMath.frame(part: focus, points: room(fit.scale), margin: 0), size: size, pad: pad) }
        let len = simd_length(back)
        guard len > 1e-6 else { return fit }
        let shown = CGFloat(len * fit.scale)
        if shown > m.arrowMost {
            return Fit(centre: fit.model(CGPoint(x: size.width / 2, y: size.height / 2)), scale: Float(m.arrowMost) / len, size: size)
        }
        if shown < m.arrowLeast {
            let s = Float(m.arrowLeast) / len
            let box = LoadWizardMath.frame(part: (lo: p2, hi: p2), points: room(s), margin: 0)
            let all = LoadWizardMath.frame(part: focus, points: room(s), margin: 0)
            let want = (all.lo + all.hi) / 2
            let half = SIMD2<Float>(Float(max(size.width / 2 - pad, 1)), Float(max(size.height / 2 - pad, 1))) / s
            var c = want
            for i in 0..<2 {
                let lo = box.hi[i] - half[i], hi = box.lo[i] + half[i]
                c[i] = lo <= hi ? min(max(want[i], lo), hi) : (box.lo[i] + box.hi[i]) / 2
            }
            return Fit(centre: c, scale: s, size: size)
        }
        return fit
    }

    /// The arrow's round end: drag it to turn the load (no rotate glyph: his "The rotation icon should not exist").
    private func turnHandle(at p: CGPoint, shade: RGBA, m: LoadGizmoMetrics, drag move: @escaping (CGPoint, Bool) -> Void) -> some View {
        Self.roundEnd(shade: shade, lit: { if case .turn? = drag { return true }; return false }(), style: Self.style, m: m)
            .frame(width: DragHandle.size, height: DragHandle.size)
            .contentShape(Circle())
            .gesture(DragGesture(minimumDistance: 1, coordinateSpace: .named(Self.space))
                .updating($gesturing) { _, on, _ in on = true }
                .onChanged { v in move(v.location, drag == nil) }
                .onEnded { _ in endDrag() })
            .background(CornerPairStyle.publish("aimHandle"))
            .accessibilityLabel("Turn handle")
            .accessibilityIdentifier("aim-popup-handle")
            .position(p)
    }

    /// ★ Round 3 (his drawing): the gizmo's middle: drag it to move the load anywhere in the view.
    private func moveHandle(at p: CGPoint, m: LoadGizmoMetrics, drag move: @escaping (CGPoint, CGPoint, Bool) -> Void) -> some View {
        let lit: Bool = { if case .move? = drag { return true }; return false }()
        return Self.middle(lit: lit, style: Self.style, m: m)
            .frame(width: 2 * m.dotHit, height: 2 * m.dotHit)
            .contentShape(Circle())
            .gesture(DragGesture(minimumDistance: 1, coordinateSpace: .named(Self.space))
                .updating($gesturing) { _, on, _ in on = true }
                .onChanged { v in move(v.location, v.startLocation, drag == nil) }
                .onEnded { _ in endDrag() })
            .background(CornerPairStyle.publish("aimMoveHandle"))
            .accessibilityLabel("Move handle")
            .accessibilityIdentifier("aim-popup-move")
            .position(p)
    }

    /// ★ Round 3: the gizmo's ring: drag round it to turn the load about its point (15° notches). Its band is a finger deep, from
    /// the dot's edge out to the arrowheads'.
    private func ringHandle(_ g: SelectionGroup, _ l: GroupLoad, geo: Geometry, side: AimSide, fit: Fit, point p2: SIMD2<Float>,
                            m: LoadGizmoMetrics) -> some View {
        let o = m.ringHit.upperBound
        return Color.clear
            .frame(width: 2 * o, height: 2 * o)
            .contentShape(LoadGizmoRingShape(metrics: m), eoFill: true)
            .gesture(DragGesture(minimumDistance: 2, coordinateSpace: .named(Self.space))
                .updating($gesturing) { _, on, _ in on = true }
                .onChanged { v in
                    let began = WizardDrag.ring(fit: fit, startAngle: geo.angle, grab: fit.model(v.startLocation), centre: p2)
                    let first = drag == nil
                    if first { drag = began; popups.gizmoField = nil; ClearanceHaptics.grab() }
                    guard case let .ring(f, startAngle, grab, centre) = first ? began : (drag ?? began),
                          let now = project.currentLoad(l), let cur = project.loadArrowDirection(g, now) else { return }
                    let deg = LoadGizmoMath.turned(startAngle: startAngle, centre: centre, from: grab, to: f.model(v.location))
                    let key = "\(deg)"
                    if key != lastNotch { lastNotch = key; ClearanceHaptics.detent() }
                    project.setLoadAim(now, force: LoadWizardMath.direction(angle: deg, current: cur.dir, straightIn: geo.rest,
                                                                            side: side))
                }
                .onEnded { _ in endDrag() })
            .background(CornerPairStyle.publish("loadGizmoRing"))
            .accessibilityLabel("Turn handle")
            .accessibilityIdentifier("load-gizmo-ring")
    }

    private func endDrag() {
        guard drag != nil else { return }   // its end and its reset (the gesture state's) both come here: once
        withAnimation(reduceMotion ? nil : DS.Motion.emphasized) { drag = nil }   // the zoom catches up with the gap (snapped with Reduce Motion)
        lastNotch = nil
        lastDragEnd = Date()
        ClearanceHaptics.release()
    }

    /// No drag under way: the view at rest, its own framing.
    private func resetDrag() {
        if drag != nil { drag = nil }
        lastNotch = nil
    }

    /// ★ (The independent review of round 3, nit N3) The load's arrow in its own shade, as the 3D view draws it.
    private func shade(_ g: SelectionGroup, _ l: GroupLoad) -> RGBA {
        let i = project.loads(of: g).firstIndex { $0.id == l.id } ?? 0
        return LoadArrowLayout.shade(project.force.tint(for: g), index: i)
    }

    /// ★ "the notches showing when you decide to rotate/move": while turning, a tick every 15° round the point (round the ring
    /// for the ring's turn); while moving, a tick every notch along the view's two axes through where the move began.
    static func notches(_ ctx: GraphicsContext, drag: WizardDrag?, at c: CGPoint, radius: CGFloat, notchPoints: CGFloat,
                        side: AimSide, fit: Fit, m: LoadGizmoMetrics = .full) {
        guard let drag else { return }
        let k = m.k
        var ticks = Path()
        switch drag {
        case .turn:
            for i in 0..<24 {
                let t = CGFloat(i) * .pi / 12
                let r0 = radius - (i % 6 == 0 ? 9 : 4) * k, r1 = radius + (i % 6 == 0 ? 9 : 4) * k
                ticks.move(to: CGPoint(x: c.x + cos(t) * r0, y: c.y - sin(t) * r0))
                ticks.addLine(to: CGPoint(x: c.x + cos(t) * r1, y: c.y - sin(t) * r1))
            }
        case .ring:
            let r = m.ringOuter + 6 * k
            for i in 0..<24 {
                let t = CGFloat(i) * .pi / 12
                let r1 = r + (i % 6 == 0 ? 10 : 5) * k
                ticks.move(to: CGPoint(x: c.x + cos(t) * r, y: c.y - sin(t) * r))
                ticks.addLine(to: CGPoint(x: c.x + cos(t) * r1, y: c.y - sin(t) * r1))
            }
        case .axis(_, let axis, _, _, let start):
            let o = fit.pt(start)
            var every: CGFloat = 1
            for n: CGFloat in [1, 5, 10, 50, 100] { every = n; if notchPoints * n >= 8 { break } }
            let step = notchPoints * every
            guard step > 0 else { return }
            let n = Int(200 * k / step)
            for i in -n...n {
                let len: CGFloat = (i % 5 == 0 ? 7 : 3.5) * k
                if axis.isAcross {
                    let x = o.x + CGFloat(i) * step
                    ticks.move(to: CGPoint(x: x, y: o.y - len)); ticks.addLine(to: CGPoint(x: x, y: o.y + len))
                } else {
                    let y = o.y + CGFloat(i) * step
                    ticks.move(to: CGPoint(x: o.x - len, y: y)); ticks.addLine(to: CGPoint(x: o.x + len, y: y))
                }
            }
        case .move(_, _, _, let start):
            let o = fit.pt(start)
            var every: CGFloat = 1   // a tick every notch, or every 5th, 10th … where they would crowd
            for n: CGFloat in [1, 5, 10, 50, 100] { every = n; if notchPoints * n >= 8 { break } }
            let step = notchPoints * every
            guard step > 0 else { return }
            let n = Int(160 * k / step)
            for i in -n...n {
                let x = o.x + CGFloat(i) * step, y = o.y + CGFloat(i) * step, len: CGFloat = (i % 5 == 0 ? 7 : 3.5) * k
                ticks.move(to: CGPoint(x: x, y: o.y - len)); ticks.addLine(to: CGPoint(x: x, y: o.y + len))
                ticks.move(to: CGPoint(x: o.x - len, y: y)); ticks.addLine(to: CGPoint(x: o.x + len, y: y))
            }
        }
        ctx.stroke(ticks, with: .color(DS.Color.textPrimary.opacity(0.5).color), style: StrokeStyle(lineWidth: 1.25 * k, lineCap: .round))
    }

    static let space = "aimPopupCanvas"

    /// The view's model box fitted into the canvas (y up in the model, down on the screen).
    struct Fit: Equatable {
        let scale: Float, lo: SIMD2<Float>, origin: CGPoint, height: CGFloat
        /// `pad`: room kept round the box (pt) — the gizmo and its numbers round the load's point stay in the view.
        init(box: (lo: SIMD2<Float>, hi: SIMD2<Float>), size: CGSize, pad: CGFloat = 0) {
            let w = max(box.hi.x - box.lo.x, 1e-3), h = max(box.hi.y - box.lo.y, 1e-3)
            let inner = CGSize(width: max(size.width - 2 * pad, 40), height: max(size.height - 2 * pad, 40))
            let s = min(Float(inner.width) / w, Float(inner.height) / h)
            scale = s; lo = box.lo; height = size.height
            origin = CGPoint(x: (size.width - CGFloat(w * s)) / 2, y: (size.height - CGFloat(h * s)) / 2)
        }
        /// A given zoom (pt per mm), `centre` (model) in the canvas's middle.
        init(centre c: SIMD2<Float>, scale s: Float, size: CGSize) {
            scale = s; height = size.height; origin = .zero
            lo = c - SIMD2<Float>(Float(size.width / 2), Float(size.height / 2)) / s
        }
        func pt(_ m: SIMD2<Float>) -> CGPoint {
            CGPoint(x: origin.x + CGFloat((m.x - lo.x) * scale), y: height - origin.y - CGFloat((m.y - lo.y) * scale))
        }
        func model(_ p: CGPoint) -> SIMD2<Float> {
            SIMD2(lo.x + Float(p.x - origin.x) / scale, lo.y + Float(height - origin.y - p.y) / scale)
        }
    }

    /// ★ Round 2: the card's solid fill (the dialog's colour, opaque), the part's neutral clay.
    static let solid = RGBA(32, 32, 38, 1).color
    static let clay = Color(red: 0.78, green: 0.77, blue: 0.75)   // MetalMeshView's clay
    /// The canvas behind the gizmo (the card's fill under its 25 % black), for fills that must not show what is under them.
    static let canvasFill = RGBA(24, 24, 29)

    // MARK: ★ The redesign's drawing (his 12-12: "re-make this but professionally ... DO IT WAAAYYYY BETTER"): three directions

    static func circle(_ c: CGPoint, _ r: CGFloat) -> Path { Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)) }
    static func seg(_ a: CGPoint, _ b: CGPoint) -> Path { var p = Path(); p.move(to: a); p.addLine(to: b); return p }
    /// `a` toward `b` by `t` (alpha too).
    static func mix(_ a: RGBA, _ b: RGBA, _ t: Double) -> RGBA {
        RGBA((a.r + (b.r - a.r) * t) * 255, (a.g + (b.g - a.g) * t) * 255, (a.b + (b.b - a.b) * t) * 255, a.a + (b.a - a.a) * t)
    }
    static let white = RGBA(255, 255, 255)
    /// The thin dark edge under a stroke that floats over the part's lines (a map's road casing): it keeps every line crisp on
    /// whatever lies under it, without a glow.
    static let casing = Color.black.opacity(0.42)

    /// The round end's knob (pt across): the app's handle, scaled with the page.
    static func knob(_ m: LoadGizmoMetrics) -> CGFloat { 22 * m.k }

    /// The middle of the faces, where the triangle ends: a small crosshair in the group's colour, never a fill.
    static func facesMark(_ ctx: GraphicsContext, at f: CGPoint, colour: Color, k: CGFloat) {
        var p = circle(f, 5.5 * k)
        for (dx, dy) in [(1.0, 0.0), (-1.0, 0.0), (0.0, 1.0), (0.0, -1.0)] {
            p.move(to: CGPoint(x: f.x + dx * 8.5 * k, y: f.y + dy * 8.5 * k))
            p.addLine(to: CGPoint(x: f.x + dx * 13 * k, y: f.y + dy * 13 * k))
        }
        ctx.stroke(p, with: .color(colour), style: StrokeStyle(lineWidth: 1.75 * k, lineCap: .round))
    }

    /// The gizmo under its handles: the two lines through the middle out to the arrowheads, the ring. The arrowheads, the middle
    /// and the round end are their own views (their touch targets), drawn over this and the load's arrow.
    static func drawGizmo(_ ctx: GraphicsContext, at c: CGPoint, across: LoadGizmoLook.Tint, up: LoadGizmoLook.Tint,
                          ring: LoadGizmoLook.Tint, ringLit: Bool, style: LoadGizmoStyle = .studio, m: LoadGizmoMetrics = .full) {
        let k = m.k
        func pt(_ v: CGVector, _ r: CGFloat) -> CGPoint { CGPoint(x: c.x + v.dx * r, y: c.y + v.dy * r) }
        func tint(_ a: LoadGizmoAxis) -> LoadGizmoLook.Tint { a.isAcross ? across : up }
        let mid = (m.ringOuter + m.ringInner) / 2, band = m.ringOuter - m.ringInner
        let armTo = m.headCentre - m.head / 2 + 1.5 * k
        switch style {
        case .studio:
            // a quiet lens inside the ring, hairlines through it to the point, one crisp ring, two crisp arms
            ctx.fill(circle(c, m.ringOuter), with: .color(canvasFill.opacity(0.72).color))
            ctx.fill(circle(c, m.ringOuter), with: .color(.black.opacity(0.22)))
            for a in LoadGizmoAxis.allCases {
                ctx.stroke(seg(pt(a.screen, m.dot + 4 * k), pt(a.screen, m.ringOuter)),
                           with: .color(tint(a).core.opacity(0.5).color), style: StrokeStyle(lineWidth: 1.25 * k, lineCap: .round))
            }
            if ringLit { ctx.stroke(circle(c, mid), with: .color(ring.core.opacity(0.22).color), lineWidth: band) }
            ctx.stroke(circle(c, mid), with: .color(casing), lineWidth: (ringLit ? 4 : 3) * k + 2.5 * k)
            ctx.stroke(circle(c, mid), with: .color(ring.core.color), lineWidth: (ringLit ? 4 : 3) * k)
            for a in LoadGizmoAxis.allCases {
                let s = seg(pt(a.screen, m.ringOuter + 3 * k), pt(a.screen, armTo))
                ctx.stroke(s, with: .color(casing), style: StrokeStyle(lineWidth: m.line + 2.5 * k, lineCap: .round))
                ctx.stroke(s, with: .color(tint(a).core.color), style: StrokeStyle(lineWidth: m.line, lineCap: .round))
            }
        case .glass:
            // the 3D gizmo's glass: dark tinted bodies, a bright rim light, a top reflection; a dark glass lens inside the ring
            ctx.fill(circle(c, m.ringInner), with: .color(RGBA(6, 8, 14, 0.62).color))
            ctx.stroke(circle(c, m.ringInner - 0.5 * k), with: .color(.white.opacity(0.10)), lineWidth: 1 * k)
            for a in LoadGizmoAxis.allCases {
                let t = tint(a), w = 7 * k
                let from = pt(a.screen, m.ringOuter - 2 * k), to = pt(a.screen, armTo)
                let rect = CGRect(x: min(from.x, to.x) - (a.isAcross ? 0 : w / 2), y: min(from.y, to.y) - (a.isAcross ? w / 2 : 0),
                                  width: a.isAcross ? abs(to.x - from.x) : w, height: a.isAcross ? w : abs(to.y - from.y))
                let capsule = Path(roundedRect: rect, cornerRadius: w / 2)
                let lightSide = a.isAcross ? CGPoint(x: rect.midX, y: rect.minY) : CGPoint(x: rect.minX, y: rect.midY)
                let darkSide = a.isAcross ? CGPoint(x: rect.midX, y: rect.maxY) : CGPoint(x: rect.maxX, y: rect.midY)
                ctx.fill(capsule, with: .linearGradient(Gradient(colors: [mix(t.core, white, 0.25).color, mix(t.body, t.core, 0.5).color]),
                                                        startPoint: lightSide, endPoint: darkSide))
                ctx.stroke(capsule, with: .color(t.rim.opacity(0.85).color), lineWidth: 1 * k)
                let n = a.isAcross ? CGVector(dx: 0, dy: -w * 0.18) : CGVector(dx: -w * 0.18, dy: 0)   // the light from the top left
                ctx.stroke(seg(CGPoint(x: from.x + n.dx, y: from.y + n.dy), CGPoint(x: to.x + n.dx - a.screen.dx * 3 * k,
                                                                                    y: to.y + n.dy - a.screen.dy * 3 * k)),
                           with: .color(.white.opacity(0.32)), style: StrokeStyle(lineWidth: 1 * k, lineCap: .round))
            }
            if ringLit { ctx.stroke(circle(c, mid), with: .color(ring.rim.opacity(0.35).color), lineWidth: band + 8 * k) }
            ctx.stroke(circle(c, mid), with: .linearGradient(Gradient(colors: [mix(ring.core, white, ringLit ? 0.35 : 0.18).color,
                                                                               mix(ring.body, ring.core, ringLit ? 0.7 : 0.5).color]),
                                                             startPoint: CGPoint(x: c.x, y: c.y - m.ringOuter),
                                                             endPoint: CGPoint(x: c.x, y: c.y + m.ringOuter)), lineWidth: band)
            ctx.stroke(circle(c, m.ringOuter - 0.6 * k), with: .color(ring.rim.opacity(0.95).color), lineWidth: 1.25 * k)
            ctx.stroke(circle(c, m.ringInner + 0.6 * k), with: .color(ring.rim.opacity(0.5).color), lineWidth: 1 * k)
            var refl = Path()
            refl.addArc(center: c, radius: mid + band * 0.12, startAngle: .degrees(200), endAngle: .degrees(320), clockwise: false)
            ctx.stroke(refl, with: .color(.white.opacity(0.34)), style: StrokeStyle(lineWidth: band * 0.26, lineCap: .round))
        case .dial:
            // an instrument: a neutral dial with a tick every 15° (the turn's notches) and its rim in the colour of the axis it
            // turns about; thin arms out to round buttons
            ctx.fill(circle(c, m.ringInner), with: .color(.black.opacity(0.34)))
            ctx.stroke(circle(c, mid), with: .color(DS.Color.textPrimary.opacity(ringLit ? 0.16 : 0.08).color), lineWidth: band)
            ctx.stroke(circle(c, m.ringInner), with: .color(DS.Color.textPrimary.opacity(0.16).color), lineWidth: 1 * k)
            var minor = Path(), major = Path()
            for i in 0..<24 where i % 6 != 0 {   // not under the arms
                let t = CGFloat(i) * .pi / 12, long = i % 3 == 0
                let r0 = m.ringOuter - (long ? 9 : 5.5) * k, r1 = m.ringOuter - 2 * k
                var p = Path()
                p.move(to: CGPoint(x: c.x + cos(t) * r0, y: c.y + sin(t) * r0)); p.addLine(to: CGPoint(x: c.x + cos(t) * r1, y: c.y + sin(t) * r1))
                if long { major.addPath(p) } else { minor.addPath(p) }
            }
            ctx.stroke(minor, with: .color(DS.Color.textPrimary.opacity(0.42).color), style: StrokeStyle(lineWidth: 1.25 * k, lineCap: .round))
            ctx.stroke(major, with: .color(DS.Color.textPrimary.opacity(0.75).color), style: StrokeStyle(lineWidth: 1.5 * k, lineCap: .round))
            ctx.stroke(circle(c, m.ringOuter), with: .color(casing), lineWidth: (ringLit ? 3.5 : 2.5) * k + 2 * k)
            ctx.stroke(circle(c, m.ringOuter), with: .color(ring.core.color), lineWidth: (ringLit ? 3.5 : 2.5) * k)
            for a in LoadGizmoAxis.allCases {
                let s = seg(pt(a.screen, m.ringOuter + 3 * k), pt(a.screen, m.headCentre - Self.button(m) - 2 * k))
                ctx.stroke(s, with: .color(tint(a).core.opacity(0.8).color), style: StrokeStyle(lineWidth: 1.5 * k, lineCap: .round))
                ctx.stroke(seg(pt(a.screen, m.dot + 4 * k), pt(a.screen, m.ringInner - 3 * k)),
                           with: .color(tint(a).core.opacity(0.45).color), style: StrokeStyle(lineWidth: 1 * k, lineCap: .round))
            }
        }
    }

    /// The Dial's arrowhead buttons (radius, pt).
    static func button(_ m: LoadGizmoMetrics) -> CGFloat { 15 * m.k }

    /// An arrowhead, drawn in its 44 pt target (centred on the target; the drawn head sits `headCentre` from the point).
    struct Head: View {
        let axis: LoadGizmoAxis, tint: LoadGizmoLook.Tint, on: Bool, style: LoadGizmoStyle, m: LoadGizmoMetrics

        var body: some View {
            Canvas { ctx, size in
                let c = CGPoint(x: size.width / 2, y: size.height / 2), w = axis.screen, k = m.k
                let o = m.headCentre - m.radius   // the drawn head's middle, along its line from the target's
                let hc = CGPoint(x: c.x + w.dx * o, y: c.y + w.dy * o)
                switch style {
                case .studio, .glass:
                    let shape = LoadGizmoHeadShape(way: w, metrics: m).path(in: CGRect(origin: .zero, size: size))
                    let tipP = CGPoint(x: hc.x + w.dx * m.head / 2, y: hc.y + w.dy * m.head / 2)
                    let baseP = CGPoint(x: hc.x - w.dx * m.head / 2, y: hc.y - w.dy * m.head / 2)
                    if style == .studio {
                        let fill = on ? AimPopupLayer.mix(tint.core, AimPopupLayer.white, 0.22) : tint.core
                        ctx.stroke(shape, with: .color(AimPopupLayer.casing), style: StrokeStyle(lineWidth: 4 * k, lineJoin: .round))
                        ctx.fill(shape, with: .color(fill.color))
                        ctx.stroke(shape, with: .color(fill.color), style: StrokeStyle(lineWidth: 1.5 * k, lineJoin: .round))
                        if on { ctx.stroke(shape, with: .color(.white), style: StrokeStyle(lineWidth: 2 * k, lineJoin: .round)) }
                    } else {
                        if on { ctx.stroke(shape, with: .color(tint.rim.opacity(0.4).color), style: StrokeStyle(lineWidth: 8 * k, lineJoin: .round)) }
                        let deep = AimPopupLayer.mix(tint.body, tint.core, on ? 0.75 : 0.55)
                        ctx.fill(shape, with: .linearGradient(Gradient(colors: [AimPopupLayer.mix(tint.core, AimPopupLayer.white, 0.3).color, deep.color]),
                                                              startPoint: tipP, endPoint: baseP))
                        ctx.stroke(shape, with: .color((on ? AimPopupLayer.white : tint.rim).opacity(0.95).color),
                                   style: StrokeStyle(lineWidth: 1.25 * k, lineJoin: .round))
                    }
                case .dial:
                    let r = AimPopupLayer.button(m)
                    let disc = AimPopupLayer.circle(hc, r)
                    ctx.fill(disc, with: .color(AimPopupLayer.mix(AimPopupLayer.canvasFill, tint.core, on ? 0.42 : 0.16).color))
                    ctx.stroke(disc, with: .color(on ? .white : tint.core.color), lineWidth: (on ? 2 : 1.5) * k)
                    let n = CGVector(dx: -w.dy, dy: w.dx), a = 5.5 * k, b = 3 * k
                    var chev = Path()
                    chev.move(to: CGPoint(x: hc.x - w.dx * b + n.dx * a, y: hc.y - w.dy * b + n.dy * a))
                    chev.addLine(to: CGPoint(x: hc.x + w.dx * b, y: hc.y + w.dy * b))
                    chev.addLine(to: CGPoint(x: hc.x - w.dx * b - n.dx * a, y: hc.y - w.dy * b - n.dy * a))
                    ctx.stroke(chev, with: .color(on ? .white : tint.core.color), style: StrokeStyle(lineWidth: 2.25 * k, lineCap: .round, lineJoin: .round))
                }
            }
        }
    }

    /// The gizmo's middle — drag it to move the load anywhere: a white knob (Studio), the 3D gizmo's glass hub (Glass), a reticle
    /// on the point (Dial).
    static func middle(lit: Bool, style: LoadGizmoStyle, m: LoadGizmoMetrics) -> some View {
        Canvas { ctx, size in
            let c = CGPoint(x: size.width / 2, y: size.height / 2), k = m.k, r = m.dot * (lit ? 1.12 : 1)
            switch style {
            case .studio:
                var shadow = ctx
                shadow.addFilter(.shadow(color: .black.opacity(0.5), radius: 2.5 * k, x: 0, y: 1 * k))
                shadow.fill(circle(c, r), with: .color(DS.Color.textPrimary.color))
                ctx.stroke(circle(c, r - 0.5), with: .color(.black.opacity(0.22)), lineWidth: 1)
                if lit { ctx.stroke(circle(c, r + 3.5 * k), with: .color(DS.Color.accent.color), lineWidth: 2.5 * k) }
            case .glass:
                let z = LoadGizmoLook.z
                if lit { ctx.fill(circle(c, r + 5 * k), with: .color(z.rim.opacity(0.35).color)) }
                ctx.fill(circle(c, r), with: .radialGradient(Gradient(colors: [mix(z.rim, white, 0.35).color, z.haze.color, mix(z.body, z.haze, 0.35).color]),
                                                            center: CGPoint(x: c.x - r * 0.35, y: c.y - r * 0.4), startRadius: 0, endRadius: r * 1.45))
                ctx.stroke(circle(c, r - 0.6 * k), with: .color(z.rim.opacity(0.95).color), lineWidth: 1.25 * k)
                ctx.fill(Path(ellipseIn: CGRect(x: c.x - r * 0.62, y: c.y - r * 0.68, width: r * 0.62, height: r * 0.4)),
                         with: .color(.white.opacity(0.7)))
            case .dial:
                let ink = lit ? DS.Color.accent.color : DS.Color.textPrimary.color
                ctx.fill(circle(c, 10.5 * k), with: .color(.black.opacity(0.35)))
                ctx.stroke(circle(c, 9 * k), with: .color(casing), lineWidth: 4.5 * k)
                ctx.stroke(circle(c, 9 * k), with: .color(ink), lineWidth: 2 * k)
                var ticks = Path()
                for (dx, dy) in [(1.0, 0.0), (-1.0, 0.0), (0.0, 1.0), (0.0, -1.0)] {
                    ticks.move(to: CGPoint(x: c.x + dx * 12.5 * k, y: c.y + dy * 12.5 * k))
                    ticks.addLine(to: CGPoint(x: c.x + dx * 17 * k, y: c.y + dy * 17 * k))
                }
                ctx.stroke(ticks, with: .color(ink), style: StrokeStyle(lineWidth: 2 * k, lineCap: .round))
                ctx.fill(circle(c, 2.5 * k), with: .color(ink))
            }
        }
    }

    /// The arrow's round end — drag it to turn the load: the app's handle (a disc in the load's shade, a white rim), the 3D
    /// gizmo's glass in the load's shade (Glass), a ring with a dot (Dial).
    static func roundEnd(shade: RGBA, lit: Bool, style: LoadGizmoStyle, m: LoadGizmoMetrics) -> some View {
        Canvas { ctx, size in
            let c = CGPoint(x: size.width / 2, y: size.height / 2), k = m.k, r = knob(m) / 2 * (lit ? 1.12 : 1)
            switch style {
            case .studio:
                var shadow = ctx
                shadow.addFilter(.shadow(color: .black.opacity(0.5), radius: 3 * k, x: 0, y: 1 * k))
                shadow.fill(circle(c, r), with: .color(shade.color))
                ctx.stroke(circle(c, r - 1.25 * k), with: .color(.white.opacity(0.92)), lineWidth: 2.5 * k)
            case .glass:
                if lit { ctx.fill(circle(c, r + 5 * k), with: .color(mix(shade, white, 0.5).opacity(0.35).color)) }
                ctx.fill(circle(c, r), with: .radialGradient(Gradient(colors: [mix(shade, white, 0.55).color, shade.color,
                                                                              mix(shade, RGBA(0, 0, 0), 0.45).color]),
                                                            center: CGPoint(x: c.x - r * 0.35, y: c.y - r * 0.4), startRadius: 0, endRadius: r * 1.45))
                ctx.stroke(circle(c, r - 0.6 * k), with: .color(mix(shade, white, 0.6).color), lineWidth: 1.25 * k)
                ctx.fill(Path(ellipseIn: CGRect(x: c.x - r * 0.62, y: c.y - r * 0.68, width: r * 0.62, height: r * 0.4)),
                         with: .color(.white.opacity(0.7)))
            case .dial:
                ctx.fill(circle(c, r), with: .color(mix(canvasFill, shade, lit ? 0.45 : 0.22).color))
                ctx.stroke(circle(c, r - 1.25 * k), with: .color(lit ? .white : shade.color), lineWidth: 2.5 * k)
                ctx.fill(circle(c, 3.5 * k), with: .color(shade.color))
            }
        }
    }

    /// The protractor's arc as drawn: at the round end, inside the angle's label (his 9f puts the angle beside the round end).
    static func arcRadius(_ arc: (radius: CGFloat, start: CGFloat, sweep: CGFloat), m: LoadGizmoMetrics) -> CGFloat {
        min(arc.radius * 0.5, 58 * m.k)
    }

    /// ★ His protractor (his-triangle-dashed-arc.png): a dashed arc centred on the arrow's round end, from the straight-in leg round
    /// to the arrow (dashed in every direction: the (i) text says so). ★ The redesign: drawn close round the round end, where its
    /// angle sits (his 9f), as a drawing's angle is.
    static func protractorArc(_ ctx: GraphicsContext, base b: CGPoint, arc: (radius: CGFloat, start: CGFloat, sweep: CGFloat), lit: Bool,
                              style: LoadGizmoStyle = .studio, shade: RGBA = DS.Color.Role.load, m: LoadGizmoMetrics = .full) {
        guard arc.radius > 1, abs(arc.sweep) > 0.005 else { return }
        let k = m.k, r = arcRadius(arc, m: m)
        var p = Path()
        p.addArc(center: b, radius: r, startAngle: .radians(Double(arc.start)), endAngle: .radians(Double(arc.start + arc.sweep)),
                 clockwise: arc.sweep < 0)
        let look = annotation(style, shade: shade, k: k)
        switch style {
        case .studio:
            ctx.stroke(p, with: .color(DS.Color.textPrimary.opacity(lit ? 1 : 0.85).color),
                       style: StrokeStyle(lineWidth: (lit ? 2.25 : 1.75) * k, lineCap: .round, dash: [5 * k, 3.5 * k]))
        case .glass:
            ctx.stroke(p, with: .color(look.colour.opacity(lit ? 1 : 0.9)),
                       style: StrokeStyle(lineWidth: (lit ? 2.25 : 1.75) * k, lineCap: .round, dash: [6 * k, 4 * k]))
        case .dial:
            ctx.stroke(p, with: .color(DS.Color.textPrimary.opacity(lit ? 1 : 0.8).color),
                       style: StrokeStyle(lineWidth: (lit ? 2 : 1.5) * k, lineCap: .round, dash: [5 * k, 3.5 * k]))
            var ticks = Path()   // a tick every 15°, as the turn clicks
            let n = Int((abs(arc.sweep) * 180 / .pi / 15).rounded(.down))
            if n > 0 {
                for i in 0...n {
                    let t = arc.start + (arc.sweep < 0 ? -1 : 1) * CGFloat(i) * .pi / 12
                    ticks.move(to: CGPoint(x: b.x + cos(t) * (r - 3 * k), y: b.y + sin(t) * (r - 3 * k)))
                    ticks.addLine(to: CGPoint(x: b.x + cos(t) * (r + 3 * k), y: b.y + sin(t) * (r + 3 * k)))
                }
            }
            ctx.stroke(ticks, with: .color(look.colour), style: StrokeStyle(lineWidth: 1.25 * k, lineCap: .round))
        }
    }

    /// ★ The redesign: how the triangle and the arc are drawn — quiet lines under the gizmo, never in the gizmo's colours.
    struct Annotation {
        let colour: Color, slant: Color, width: CGFloat, dash: [CGFloat], dots: [CGFloat], ends: Bool
    }
    static func annotation(_ style: LoadGizmoStyle, shade: RGBA, k: CGFloat) -> Annotation {
        switch style {
        case .studio:
            return Annotation(colour: DS.Color.textPrimary.opacity(0.6).color, slant: DS.Color.textPrimary.opacity(0.38).color,
                              width: 1.25 * k, dash: [5 * k, 4 * k], dots: [0.01, 4.5 * k], ends: false)
        case .glass:
            let light = mix(shade, white, 0.5)
            return Annotation(colour: light.opacity(0.85).color, slant: light.opacity(0.55).color,
                              width: 1.5 * k, dash: [7 * k, 5 * k], dots: [0.01, 5 * k], ends: false)
        case .dial:
            return Annotation(colour: DS.Color.textPrimary.opacity(0.6).color, slant: DS.Color.textPrimary.opacity(0.38).color,
                              width: 1.25 * k, dash: [5 * k, 4 * k], dots: [0.01, 4.5 * k], ends: true)
        }
    }

    /// Where the angle and the legs' lengths sit. ★ His 9f (and B1 of the review of 5817fcfb): the angle beside the arrow's round
    /// end, about 75 pt from it on every screen (the leg's side first, then the other side, then straight on past the end), clear
    /// of the arc as drawn; only where those are crowded, further out, beside the arrow, round the gizmo. As a box of `angleBox`
    /// (it opens in place), never on a touch target — the gizmo's or the round end's. Each length beside its leg — clear of the
    /// gizmo, the round end and the arrow, inside the view.
    struct Marks { let angle: CGPoint, up: CGPoint, across: CGPoint }
    static func marks(point p: CGPoint, base b: CGPoint, corner c: CGPoint, faces f: CGPoint,
                      arc: (radius: CGFloat, start: CGFloat, sweep: CGFloat), angleBox: CGSize, size: CGSize,
                      metrics m: LoadGizmoMetrics = .full) -> Marks {
        let g = LoadGizmoMath.keepOut(gizmoAt: p, metrics: m), handle = (b, CGFloat(44))
        // the arrow, the triangle's slant and legs: a label never sits on a line
        let lines = g.lines + [(b, p, CGFloat(26)), (b, f, 20), (b, c, 20), (c, f, 16)]
        let inner = CGRect(origin: .zero, size: size).insetBy(dx: 40, dy: 24)
        func held(_ q: CGPoint) -> CGPoint { CGPoint(x: min(max(q.x, inner.minX), inner.maxX), y: min(max(q.y, inner.minY), inner.maxY)) }
        // the angle's box wholly inside the view
        let boxIn = CGRect(origin: .zero, size: size).insetBy(dx: angleBox.width / 2 + 4, dy: angleBox.height / 2 + 4)
        func inside(_ q: CGPoint) -> CGPoint {
            guard !boxIn.isNull, !boxIn.isEmpty else { return q }
            return CGPoint(x: min(max(q.x, boxIn.minX), boxIn.maxX), y: min(max(q.y, boxIn.minY), boxIn.maxY))
        }
        let sg: CGFloat = arc.sweep < 0 ? -1 : 1
        let toPoint = atan2(p.y - b.y, p.x - b.x), endR = DragHandle.size / 2 + LoadGizmoMath.targetGap + 2
        let ways = [toPoint - sg * .pi / 2, toPoint + sg * .pi / 2]
        /// `d` from the round end, `t` its way — never so close that its box reaches the round end's target
        func beside(_ t: CGFloat, _ d: CGFloat) -> CGPoint {
            let r = max(d, endR + LoadGizmoMath.half(angleBox, along: t))
            return CGPoint(x: b.x + cos(t) * r, y: b.y + sin(t) * r)
        }
        let d0 = LoadGizmoMetrics.angleFromEnd
        // first just past the leg, outside the angle, beside where the arc leaves it; then square to the arrow either side
        var byEnd = [CGFloat(0.7), 0.95].map { beside(arc.start - sg * $0, d0) }
        byEnd += ways.map { beside($0, d0) } + [beside(toPoint + .pi, d0)]
        for dt: CGFloat in [0.45, -0.45] { byEnd += ways.map { beside($0 + dt, d0) } }
        // those wholly in the view first (a spot held in at the view's edge comes nearer the round end), then the rest held in
        var spots = byEnd.filter { boxIn.isNull || boxIn.isEmpty || boxIn.contains($0) } + byEnd.map(inside)
        spots += ways.map { inside(beside($0, d0 + 30)) } + [inside(beside(toPoint + .pi, d0 + 30))]
        for k: CGFloat in [0.25, 0.45] {   // crowded: beside the arrow near the round end
            for t in ways {
                let q = CGPoint(x: b.x + (p.x - b.x) * k, y: b.y + (p.y - b.y) * k), d = LoadGizmoMath.half(angleBox, along: t) + 16
                spots.append(inside(CGPoint(x: q.x + cos(t) * d, y: q.y + sin(t) * d)))
            }
        }
        spots += LoadGizmoMath.roundTheGizmo(p, size: angleBox, metrics: m).map(inside)
        // the arc as drawn, a soft keep-out: the angle sits by it, not on it
        var keep = g.points + [handle]
        if abs(arc.sweep) > 0.01 {
            let r = Self.arcRadius(arc, m: m)
            for i in 0...8 {
                let t = arc.start + arc.sweep * CGFloat(i) / 8
                keep.append((CGPoint(x: b.x + cos(t) * r, y: b.y + sin(t) * r), angleBox.height / 2 + 2))
            }
        }
        let angle = LoadGizmoMath.spot(spots, size: angleBox, clear: Self.targets(point: p, base: b, metrics: m), keepOut: keep, lines: lines)
        func beside(_ a: CGPoint, _ z: CGPoint, away: CGPoint, gap: CGFloat) -> [CGPoint] {
            let l = max(hypot(z.x - a.x, z.y - a.y), 1e-3)
            var n = CGVector(dx: -(z.y - a.y) / l, dy: (z.x - a.x) / l)
            if (away.x - a.x) * n.dx + (away.y - a.y) * n.dy > 0 { n = CGVector(dx: -n.dx, dy: -n.dy) }   // the side away from `away`
            let along = [CGFloat(0.5), 0.3, 0.7, 0.2, 0.8].flatMap { t -> [CGPoint] in
                let q = CGPoint(x: a.x + (z.x - a.x) * t, y: a.y + (z.y - a.y) * t)
                return [held(CGPoint(x: q.x + n.dx * gap, y: q.y + n.dy * gap)), held(CGPoint(x: q.x - n.dx * gap, y: q.y - n.dy * gap))]
            }
            // a short leg by the gizmo: past its ends, on its line; then in the gizmo's corners between its arms, just out of
            // its ring's reach — the corner nearest the leg first
            let u = CGVector(dx: (z.x - a.x) / l, dy: (z.y - a.y) / l), e: CGFloat = 52
            let past = [held(CGPoint(x: a.x - u.dx * e, y: a.y - u.dy * e)), held(CGPoint(x: z.x + u.dx * e, y: z.y + u.dy * e))]
            let mid = CGPoint(x: (a.x + z.x) / 2, y: (a.y + z.y) / 2), rq = m.ringHit.upperBound + 9
            let corners = [CGFloat(1), 3, 5, 7].map { CGPoint(x: p.x + cos($0 * .pi / 4) * rq, y: p.y + sin($0 * .pi / 4) * rq) }
                .sorted { hypot($0.x - mid.x, $0.y - mid.y) < hypot($1.x - mid.x, $1.y - mid.y) }.map(held)
            return along + past + corners
        }
        let legKeep = g.points + [handle, (angle, CGFloat(56))]
        let up = LoadGizmoMath.spot(beside(b, c, away: f, gap: 40), keepOut: legKeep, lines: lines.filter { !($0.0 == b && $0.1 == c) })
        let across = LoadGizmoMath.spot(beside(c, f, away: CGPoint(x: 2 * c.x - b.x, y: 2 * c.y - b.y), gap: 18),
                                        keepOut: legKeep + [(up, CGFloat(56))], lines: lines.filter { !($0.0 == c && $0.1 == f) })
        return Marks(angle: angle, up: up, across: across)
    }

    /// An arrowhead's number box (`box`: its size as it opens): beside its arrowhead, clear of the arrow where it can be; inside
    /// the view. ★ (The independent review of round 3, finding 4) Never on a touch target — the gizmo's (its ring's band too),
    /// the round end's, the angle's: beside an arrowhead it moves out along the line until it clears the ring's band, and for
    /// Left and Right it goes past the arrowhead first.
    static func fieldSpot(_ a: LoadGizmoAxis, point p: CGPoint, base b: CGPoint, angle: CGPoint, angleBox: CGSize, box: CGSize,
                          size: CGSize, metrics mm: LoadGizmoMetrics = .full) -> CGPoint {
        let w = box.width, h = box.height, m = LoadGizmoMath.self
        let hd = CGPoint(x: p.x + a.screen.dx * mm.radius, y: p.y + a.screen.dy * mm.radius)
        let n = CGVector(dx: -a.screen.dy, dy: a.screen.dx)
        let inner = CGRect(origin: .zero, size: size).insetBy(dx: w / 2 + 6, dy: h / 2 + 6)
        func held(_ q: CGPoint) -> CGPoint {
            guard !inner.isNull, !inner.isEmpty else { return q }
            return CGPoint(x: min(max(q.x, inner.minX), inner.maxX), y: min(max(q.y, inner.minY), inner.maxY))
        }
        /// `out` along its line past the arrowhead's centre, `side` across it.
        func from(_ out: CGFloat, _ side: CGFloat) -> CGPoint {
            CGPoint(x: hd.x + a.screen.dx * out + n.dx * side, y: hd.y + a.screen.dy * out + n.dy * side)
        }
        let along = a.isAcross ? w / 2 : h / 2, across = a.isAcross ? h / 2 : w / 2
        let gap = m.targetGap + 4, edge: CGFloat = 30   // the box's near edge off the line
        let band = mm.ringHit.upperBound + gap
        let out = max(0, (band * band - edge * edge).squareRoot() - (mm.radius - along))
        let beside = [from(out, across + edge), from(out, -(across + edge))]
        let ahead = [from(mm.headHit + gap + along, 0)]
        let spots = (a.isAcross ? ahead + beside : beside + ahead).map(held) + m.roundTheGizmo(p, size: box, metrics: mm).map(held)
        var targets = Self.targets(point: p, base: b, metrics: mm)
        targets.boxes.append(CGRect(x: angle.x - angleBox.width / 2, y: angle.y - angleBox.height / 2,
                                    width: angleBox.width, height: angleBox.height))
        return m.spot(spots, size: box, clear: targets, keepOut: [], lines: [(b, p, h / 2 + 8)])
    }

    /// A live number's place: beside its arrowhead, clear of the arrow and its round end.
    static func numberSpot(_ a: LoadGizmoAxis, point p: CGPoint, base b: CGPoint, size: CGSize, metrics m: LoadGizmoMetrics = .full) -> CGPoint {
        let hd = CGPoint(x: p.x + a.screen.dx * m.radius, y: p.y + a.screen.dy * m.radius)
        let n = CGVector(dx: -a.screen.dy, dy: a.screen.dx), d: CGFloat = (a.isAcross ? 34 : 68) * max(m.k, 0.8)
        let inner = CGRect(origin: .zero, size: size).insetBy(dx: 50, dy: 16)
        func held(_ q: CGPoint) -> CGPoint { CGPoint(x: min(max(q.x, inner.minX), inner.maxX), y: min(max(q.y, inner.minY), inner.maxY)) }
        return LoadGizmoMath.spot([CGPoint(x: hd.x + n.dx * d, y: hd.y + n.dy * d), CGPoint(x: hd.x - n.dx * d, y: hd.y - n.dy * d)].map(held),
                                  keepOut: [(b, 70)], lines: [(b, p, 30)])
    }

    /// A number in the unit shown (never "−0").
    private func number(_ v: Double) -> String {
        let k = pow(10, Double(unit.decimals))
        let r = (v * k).rounded() / k
        return String(format: "%.\(unit.decimals)f %@", r == 0 ? 0 : r, unit.short)
    }

    /// ★ The redesign: a number on the canvas — the app's value pill (as DragHandle's number), scaled with the page; the one that
    /// opens to be typed (the angle) wears the accent on its edge.
    static func chip(_ text: String, tappable: Bool, style: LoadGizmoStyle, m: LoadGizmoMetrics) -> some View {
        let k = m.k
        let font: Font = style == .dial ? .system(size: 12.5 * k, weight: .semibold, design: .monospaced)
                                        : .system(size: 13 * k, weight: .semibold)
        let edge: AnyShapeStyle = tappable ? AnyShapeStyle(DS.Color.accent.opacity(0.95).color)
            : style == .glass ? AnyShapeStyle(LinearGradient(colors: [.white.opacity(0.34), .white.opacity(0.07)], startPoint: .top, endPoint: .bottom))
            : AnyShapeStyle(DS.Color.strokeStrong.color)
        let shape = RoundedRectangle(cornerRadius: 9 * k, style: .continuous)
        return Text(text).font(font).monospacedDigit()
            .foregroundStyle(DS.Color.textPrimary.color)
            .padding(.horizontal, 9 * k).padding(.vertical, 4.5 * k)
            .frame(minWidth: 42 * k)
            .background(shape.fill((style == .glass ? RGBA(30, 31, 38, 0.96) : RGBA(20, 20, 26, 0.96)).color))
            .overlay(shape.strokeBorder(edge, lineWidth: (tappable ? 1.25 : 1) * k))
            .fixedSize()
    }

    /// A leg's length, beside it.
    private func legLabel(_ mm: Float, key: String, m: LoadGizmoMetrics) -> some View {
        Self.chip(unit.text(mm), tappable: false, style: Self.style, m: m)
            .background(CornerPairStyle.publish("loadWizardLeg-\(key)"))
            .allowsHitTesting(false)
    }

    private func gizmoNumber(_ text: String, key: String, m: LoadGizmoMetrics) -> some View {
        Self.chip(text, tappable: false, style: Self.style, m: m)
            .background(CornerPairStyle.publish("loadGizmoNumber-\(key)"))
            .allowsHitTesting(false)
    }

    private func openField(_ f: LoadGizmoField) {
        guard drag == nil, Date().timeIntervalSince(lastDragEnd) > 0.3 else { return }
        popups.gizmoField = popups.gizmoField == f ? nil : f
    }

    /// ★ Round 3 (his drawing): an arrowhead of the gizmo — tap it for its number beside it, drag it to move along its line.
    private func gizmoArrow(_ g: SelectionGroup, _ l: GroupLoad, _ a: LoadGizmoAxis, tint: LoadGizmoLook.Tint, geo: Geometry,
                            side: AimSide, fit: Fit, point p2: SIMD2<Float>, m: LoadGizmoMetrics) -> some View {
        let on: Bool = popups.gizmoField == .move(a) || { if case .axis(_, let x, _, _, _)? = drag { return x == a }; return false }()
        return Button { openField(.move(a)) } label: {
            Head(axis: a, tint: tint, on: on, style: Self.style, m: m)
                .frame(width: 2 * m.headHit, height: 2 * m.headHit).contentShape(Circle())
        }
        .buttonStyle(.plain)
        .simultaneousGesture(DragGesture(minimumDistance: 6, coordinateSpace: .named(Self.space))
            .updating($gesturing) { _, on, _ in on = true }
            .onChanged { v in
                let began = WizardDrag.axis(fit: fit, axis: a, startOffset: geo.offset, grab: fit.model(v.startLocation), startPoint: p2)
                let first = drag == nil
                if first { drag = began; popups.gizmoField = nil; ClearanceHaptics.grab() }
                guard case let .axis(f, axis, start, grab, _) = first ? began : (drag ?? began),
                      let now = project.currentLoad(l) else { return }
                let o = LoadGizmoMath.dragged(axis, start: start, by: f.model(v.location) - grab, side: side, unit: unit)
                let key = "\(o)"
                if key != lastNotch { lastNotch = key; ClearanceHaptics.detent() }
                place(g, now, offset: o)
            }
            .onEnded { _ in endDrag() })
        .background(CornerPairStyle.publish("loadGizmo-\(a.rawValue)"))
        .accessibilityLabel(a.title)
        .accessibilityIdentifier("load-gizmo-\(a.rawValue)")
    }

    /// ★ His "please add the 30* next to it": the angle by the protractor; a tap turns it into its number, in place.
    @ViewBuilder private func angleMark(_ g: SelectionGroup, _ l: GroupLoad, geo: Geometry, side: AimSide, m: LoadGizmoMetrics) -> some View {
        if popups.gizmoField == .angle {
            inlineField(g, l, .angle, title: "Angle",
                        spec: FlexNumberSpec(value: Double(geo.angle.rounded()), unit: "\u{00B0}", step: 15, range: -180 ... 180, decimals: 0),
                        side: side)
        } else {
            Button { openField(.angle) } label: {
                Self.chip("\(Int(geo.angle.rounded()))\u{00B0}", tappable: true, style: Self.style, m: m)
                    .frame(minWidth: 44, minHeight: 44).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .background(CornerPairStyle.publish("loadGizmoProtractor"))
            .accessibilityLabel("Angle")
            .accessibilityIdentifier("load-gizmo-angle")
        }
    }

    /// ★ Round 3 (his "you don't need a new modal for the "up" number. Just add a number next to the arrow when it is tapped"): an
    /// arrowhead's number, in place beside it — how far the load sits that way from the middle of its faces.
    private func moveField(_ g: SelectionGroup, _ l: GroupLoad, _ a: LoadGizmoAxis, spec: FlexNumberSpec, side: AimSide) -> some View {
        inlineField(g, l, .move(a), title: a.title, spec: spec, side: side)
    }

    /// The arrowhead's number: how far the load sits that way, in the unit shown, within ± four times the part's radius.
    private func moveSpec(_ a: LoadGizmoAxis, geo: Geometry, side: AimSide) -> FlexNumberSpec {
        let span = Double(max(10, (project.viewerMesh?.bounds.radius ?? 100) * 4)) / unit.scaleToMM
        let v = LoadGizmoMath.along(a, offset: geo.offset, side: side, unit: unit)
        return FlexNumberSpec(value: min(max(v, -span), span), unit: unit.short,
                              step: Double(unit.notchMM) / unit.scaleToMM, range: -span ... span, decimals: unit.decimals)
    }

    /// The app's number box, open at once, on a solid backing (no card, no title over it).
    private func inlineField(_ g: SelectionGroup, _ l: GroupLoad, _ f: LoadGizmoField, title: String, spec: FlexNumberSpec,
                             side: AimSide) -> some View {
        NumberField(key: "loadGizmo-\(f.key)", title: title, spec: spec, allowsNegative: true,
                    open: Binding(get: { popups.gizmoField == f },
                                  set: { if !$0, popups.gizmoField == f { popups.gizmoField = nil } }),
                    onCommit: { v in commitField(g, l, f, v, side: side) })
            .padding(3)
            .background(RoundedRectangle(cornerRadius: 12).fill(Self.solid))
            .dsShadow(DS.Shadow.panel)
            .background(CornerPairStyle.publish("loadGizmoInline-\(f.key)"))
    }

    private func commitField(_ g: SelectionGroup, _ l: GroupLoad, _ f: LoadGizmoField, _ v: Double, side: AimSide) {
        defer { if popups.gizmoField == f { popups.gizmoField = nil } }
        guard let now = project.currentLoad(l) else { return }
        switch f {
        case .move(let a):
            let o = LoadGizmoMath.typed(a, value: v, start: now.activeOffset, side: side, unit: unit)
            guard o != now.activeOffset else { return }
            place(g, now, offset: o)
        case .angle:   // ★ his 9b: from the load's own resting direction, as shown
            guard let cur = project.loadArrowDirection(g, now) else { return }
            let straight = project.loadArrowNormal(g, aim: nil).map { -$0 } ?? cur.dir
            project.setLoadAim(now, force: LoadWizardMath.direction(angle: Float(v), current: cur.dir,
                                                                    straightIn: Self.rest(straightIn: straight, tipAtPoint: cur.tipAtAnchor),
                                                                    side: side))
        }
    }

    /// The load's arrow from `a` (tail) to `b` (its point): an even shaft and a crisp head, its tip `tipInset` short of `b` (so it
    /// points at the knob there, never under it). The Glass direction adds its rim light.
    static func drawArrow(_ ctx: GraphicsContext, from a: CGPoint, to b0: CGPoint, color: RGBA, tipInset: CGFloat = 0,
                          style: LoadGizmoStyle = .studio, m: LoadGizmoMetrics = .full) {
        let k = m.k
        let dx = b0.x - a.x, dy = b0.y - a.y
        let len0 = max(1, hypot(dx, dy))
        let ux = dx / len0, uy = dy / len0, px = -uy, py = ux
        let b = CGPoint(x: b0.x - ux * tipInset, y: b0.y - uy * tipInset)
        let len = max(1, len0 - tipInset)
        let head = min(22 * k, len * 0.4), half = 9.5 * k, w = 2.75 * k
        let hb = CGPoint(x: b.x - ux * head, y: b.y - uy * head)
        var path = Path()
        path.move(to: CGPoint(x: a.x + px * w, y: a.y + py * w))
        path.addLine(to: CGPoint(x: hb.x + px * w, y: hb.y + py * w))
        path.addLine(to: CGPoint(x: hb.x + px * half, y: hb.y + py * half))
        path.addLine(to: b)
        path.addLine(to: CGPoint(x: hb.x - px * half, y: hb.y - py * half))
        path.addLine(to: CGPoint(x: hb.x - px * w, y: hb.y - py * w))
        path.addLine(to: CGPoint(x: a.x - px * w, y: a.y - py * w))
        path.closeSubpath()
        ctx.stroke(path, with: .color(casing), style: StrokeStyle(lineWidth: 2.5 * k, lineJoin: .round))
        ctx.fill(path, with: .color(color.color))
        ctx.stroke(path, with: .color(color.color), style: StrokeStyle(lineWidth: 1 * k, lineJoin: .round))
        if style == .glass {
            ctx.stroke(path, with: .color(mix(color, white, 0.55).opacity(0.8).color), style: StrokeStyle(lineWidth: 1 * k, lineJoin: .round))
            ctx.stroke(seg(CGPoint(x: a.x + px * w * 0.35, y: a.y + py * w * 0.35), CGPoint(x: hb.x + px * w * 0.35, y: hb.y + py * w * 0.35)),
                       with: .color(.white.opacity(0.35)), style: StrokeStyle(lineWidth: 1 * k, lineCap: .round))
        }
    }
}

/// ★ His blueprint lines (round 3: from the arrow's round end, `point` here): the up / down leg, the leg along the faces, the
/// right-angle square at their inside corner and the slant, dashed and dotted, drifting gently (a slow sway of each line and a
/// slow march of its dashes); still with Reduce Motion. ★ The redesign: quiet, thin and neutral (`look`), under the gizmo; the
/// Dial direction marks each leg's ends as a drawing's dimension does.
struct LoadBlueprintLines: View {
    let point: CGPoint, corner: CGPoint, faces: CGPoint
    let look: AimPopupLayer.Annotation
    @Environment(\.accessibilityReduceMotion) private var still

    var body: some View {
        if still {
            Canvas { ctx, _ in draw(ctx, t: 0) }
        } else {
            TimelineView(.periodic(from: Date(timeIntervalSinceReferenceDate: 0), by: 1.0 / 30)) { tl in
                Canvas { ctx, _ in draw(ctx, t: tl.date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 3200)) }
            }
        }
    }

    private func draw(_ ctx: GraphicsContext, t: Double) {
        let w = look.width
        func line(_ a: CGPoint, _ b: CGPoint, phase: Double, colour: Color, dash: [CGFloat], march: CGFloat, ends: Bool) {
            let len = hypot(b.x - a.x, b.y - a.y)
            guard len > 1 else { return }
            let n = CGVector(dx: -(b.y - a.y) / len, dy: (b.x - a.x) / len)
            let sway = LoadBlueprint.sway(t: t, phase: phase, length: len, still: still)
            let control = CGPoint(x: (a.x + b.x) / 2 + n.dx * sway * 2, y: (a.y + b.y) / 2 + n.dy * sway * 2)
            var p = Path()
            p.move(to: a)
            p.addQuadCurve(to: b, control: control)
            let phaseNow = still ? 0 : CGFloat(t.truncatingRemainder(dividingBy: 60)) * march
            ctx.stroke(p, with: .color(colour), style: StrokeStyle(lineWidth: w, lineCap: .round, dash: dash, dashPhase: phaseNow))
            if ends {   // a dimension's end ticks
                var e = Path()
                for q in [a, b] {
                    e.move(to: CGPoint(x: q.x - n.dx * 5 * w, y: q.y - n.dy * 5 * w)); e.addLine(to: CGPoint(x: q.x + n.dx * 5 * w, y: q.y + n.dy * 5 * w))
                }
                ctx.stroke(e, with: .color(colour), style: StrokeStyle(lineWidth: w, lineCap: .round))
            }
        }
        line(point, corner, phase: 0, colour: look.colour, dash: look.dash, march: -6, ends: look.ends)
        line(corner, faces, phase: 2.1, colour: look.colour, dash: look.dash, march: -6, ends: look.ends)
        line(point, faces, phase: 4.2, colour: look.slant, dash: look.dots, march: 5, ends: false)
        let l1 = hypot(point.x - corner.x, point.y - corner.y), l2 = hypot(faces.x - corner.x, faces.y - corner.y)
        if l1 > 16, l2 > 16 {   // the right-angle square at the inside corner
            let k: CGFloat = 7 * w
            let u1 = CGVector(dx: (point.x - corner.x) / l1 * k, dy: (point.y - corner.y) / l1 * k)
            let u2 = CGVector(dx: (faces.x - corner.x) / l2 * k, dy: (faces.y - corner.y) / l2 * k)
            var sq = Path()
            sq.move(to: CGPoint(x: corner.x + u1.dx, y: corner.y + u1.dy))
            sq.addLine(to: CGPoint(x: corner.x + u1.dx + u2.dx, y: corner.y + u1.dy + u2.dy))
            sq.addLine(to: CGPoint(x: corner.x + u2.dx, y: corner.y + u2.dy))
            ctx.stroke(sq, with: .color(look.colour), style: StrokeStyle(lineWidth: w, lineJoin: .miter))
        }
    }
}

/// ★ Round 3: the gizmo ring's touch shape — its band, a finger deep, from the dot's edge out to the arrowheads'.
struct LoadGizmoRingShape: Shape {
    var metrics: LoadGizmoMetrics = .full
    func path(in rect: CGRect) -> Path {
        var p = Path()
        let c = CGPoint(x: rect.midX, y: rect.midY)
        for r in [metrics.ringHit.upperBound, metrics.ringHit.lowerBound] {
            p.addEllipse(in: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r))
        }
        return p
    }
}

/// ★ Round 3: an arrowhead of the gizmo, in its 44 pt target (centred on the target, `radius` from the load's point): its middle
/// `headCentre` from the point.
struct LoadGizmoHeadShape: Shape {
    var way: CGVector
    var metrics: LoadGizmoMetrics = .full
    func path(in rect: CGRect) -> Path {
        let m = metrics
        let c = CGPoint(x: rect.midX, y: rect.midY)
        let o = m.headCentre - m.radius
        let t = o + m.head / 2, b = o - m.head / 2, h = m.headHalf
        let px = -way.dy, py = way.dx
        var p = Path()
        p.move(to: CGPoint(x: c.x + way.dx * t, y: c.y + way.dy * t))
        p.addLine(to: CGPoint(x: c.x + way.dx * b + px * h, y: c.y + way.dy * b + py * h))
        p.addLine(to: CGPoint(x: c.x + way.dx * b - px * h, y: c.y + way.dy * b - py * h))
        p.closeSubpath()
        return p
    }
}
