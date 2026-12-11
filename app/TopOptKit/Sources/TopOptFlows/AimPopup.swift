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
    public static let info = "Drag the arrow\u{2019}s round end, or the arc by its point, to turn it: it clicks every 15\u{00B0}. "
        + "Drag the ring at its point, or one of the four arrows round it, to move it: it clicks every 1 mm (0.05 in). Tap an "
        + "arrow to type a move that way, or the arc to type the angle. The numbers by the arrows follow every move. The dashed "
        + "lines run from the load to the middle of its faces, and the view zooms to keep both in sight. On the right: the "
        + "angle in this view, and X, Y and Z, the move from the middle of the faces. Left, Right and Top show one flat view at "
        + "a time. Done takes you back to your view, where the gizmo moves and turns it too."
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

    enum WizardDrag: Equatable {
        case turn(fit: Fit)
        case move(fit: Fit, startOffset: SIMD3<Float>, grab: SIMD2<Float>, startPoint: SIMD2<Float>)
        /// ★ Round 2: one of the gizmo's four arrows (along its line), and its protractor (round the point).
        case axis(fit: Fit, axis: LoadGizmoAxis, startOffset: SIMD3<Float>, grab: SIMD2<Float>, startPoint: SIMD2<Float>)
        case protractor(fit: Fit, startAngle: Float, grab: SIMD2<Float>, centre: SIMD2<Float>)
        var fit: Fit {
            switch self {
            case .turn(let f): return f
            case .move(let f, _, _, _): return f
            case .axis(let f, _, _, _, _): return f
            case .protractor(let f, _, _, _): return f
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
                    card(g, load)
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

    @ViewBuilder private func card(_ g: SelectionGroup, _ l: GroupLoad) -> some View {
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
                GeometryReader { c in canvas(g, l, size: c.size) }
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
                                                                            straightIn: geo.straightIn, side: side))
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
    struct Geometry {
        let point: SIMD3<Float>, centre: SIMD3<Float>, dir: SIMD3<Float>, tipAtPoint: Bool, straightIn: SIMD3<Float>
        let offset: SIMD3<Float>, angle: Float, gap: Float, near: SIMD3<Float>?
    }

    private func geometry(_ g: SelectionGroup, _ l: GroupLoad) -> Geometry? {
        guard let side = drawn?.side, let centre = project.loadAnchorModel(g), let a = project.loadArrowDirection(g, l) else { return nil }
        let point = centre + l.activeOffset
        let straight = project.loadArrowNormal(g, aim: nil).map { -$0 } ?? a.dir
        let n = near.flatMap { $0.point == point ? $0.to : nil }
        return Geometry(point: point, centre: centre, dir: a.dir, tipAtPoint: a.tipAtAnchor, straightIn: straight, offset: l.activeOffset,
                        angle: LoadWizardMath.angle(a.dir, straightIn: straight, side: side),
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

    /// The arrow's length in the wizard (model mm): the 3D view's old part-sized length.
    private var arrowLength: Float { LoadArrow3D.length(forRadius: project.viewerMesh?.bounds.radius ?? 50) }

    @ViewBuilder private func canvas(_ g: SelectionGroup, _ l: GroupLoad, size: CGSize) -> some View {
        if let d = drawn, d.key == sideKey(l), let geo = geometry(g, l) {
            let p2 = d.side.project(geo.point)
            let s = AimPopupMath.screenAngle(geo.dir, side: d.side)
            let u2 = SIMD2<Float>(cos(s.deg * .pi / 180), sin(s.deg * .pi / 180)) * max(s.inPlane, 0.35)
            let n2 = geo.near.map { d.side.project($0) }
            let a2 = d.side.project(geo.centre)
            // ★ round 2: framed on the load, its faces and the part's nearest point — the zoom follows the move; the arrow keeps
            // one screen length round them (its room kept round the frame)
            let arrowPoints = min(200, min(size.width, size.height) * 0.3)
            let arrow2 = geo.tipAtPoint ? -u2 : u2
            let focus = LoadWizardMath.frame(part: (lo: p2, hi: p2), points: [a2] + (n2.map { [$0] } ?? []),
                                             margin: arrowLength * 0.15)
            let fit = drag?.fit ?? Self.viewFit(focus, point: p2, arrow: arrow2, points: arrowPoints, size: size)
            let free2 = p2 + arrow2 * (Float(arrowPoints) / fit.scale)
            let at = fit.pt(p2), freeAt = fit.pt(free2), facesAt = fit.pt(a2)
            let blue = LoadBlueprint(point: p2, faces: a2)
            let quadrant = LoadGizmoMath.protractorQuadrant(body: CGVector(dx: freeAt.x - at.x, dy: freeAt.y - at.y),
                                                            faces: CGVector(dx: facesAt.x - at.x, dy: facesAt.y - at.y))
            ZStack(alignment: .topLeading) {
                Canvas { ctx, _ in
                    var ghost = Path()   // ★ round 2: the part in its neutral colour, the load's faces as their outline — no fill
                    for s in d.outline { ghost.move(to: fit.pt(SIMD2(s.x, s.y))); ghost.addLine(to: fit.pt(SIMD2(s.z, s.w))) }
                    ctx.stroke(ghost, with: .color(Self.clay), lineWidth: 1.5)
                    var faces = Path()
                    for e in d.faceEdges { faces.move(to: fit.pt(SIMD2(e.x, e.y))); faces.addLine(to: fit.pt(SIMD2(e.z, e.w))) }
                    ctx.stroke(faces, with: .color(g.color.color), style: StrokeStyle(lineWidth: 3, lineCap: .round, lineJoin: .round))
                    var middle = Path()   // the middle of the faces, where the lines end: a ring and a cross, never a fill
                    middle.addEllipse(in: CGRect(x: facesAt.x - 7, y: facesAt.y - 7, width: 14, height: 14))
                    middle.move(to: CGPoint(x: facesAt.x - 12, y: facesAt.y)); middle.addLine(to: CGPoint(x: facesAt.x + 12, y: facesAt.y))
                    middle.move(to: CGPoint(x: facesAt.x, y: facesAt.y - 12)); middle.addLine(to: CGPoint(x: facesAt.x, y: facesAt.y + 12))
                    ctx.stroke(middle, with: .color(g.color.color), lineWidth: 2)
                    Self.notches(ctx, drag: drag, at: at, radius: hypot(freeAt.x - at.x, freeAt.y - at.y),
                                 notchPoints: CGFloat(unit.notchMM * fit.scale), side: d.side, fit: fit)
                    Self.protractor(ctx, at: at, quadrant: quadrant, lit: { if case .protractor = drag { return true }; return false }())
                    Self.drawArrow(ctx, from: geo.tipAtPoint ? freeAt : at, to: geo.tipAtPoint ? at : freeAt, color: g.color.color)
                }
                .allowsHitTesting(false)
                // ★ his blueprint lines: from the load's point (they move with it) to the middle of its faces
                LoadBlueprintLines(point: at, corner: fit.pt(blue.corner), faces: facesAt, colour: Self.blueprint)
                    .allowsHitTesting(false)
                if blue.hypotenuse > 0.05 {
                    let labelAt = Self.gapLabelAt(point: at, part: facesAt, free: freeAt)
                    Text(unit.text(blue.hypotenuse)).font(.system(size: 13, weight: .semibold)).monospacedDigit()
                        .foregroundStyle(DS.Color.textPrimary.color)
                        .padding(.horizontal, 8).padding(.vertical, 3)
                        .background(Capsule().fill(Self.solid).overlay(Capsule().strokeBorder(Self.blueprint.opacity(0.6), lineWidth: 1)))
                        .background(CornerPairStyle.publish("loadWizardGapLabel"))
                        .position(labelAt)
                        .allowsHitTesting(false)
                }
                gizmo(g, l, geo: geo, side: d.side, fit: fit, point: p2, at: at, free: freeAt, quadrant: quadrant)
                turnHandle(at: fit.pt(free2)) { finger, first in
                    if first { drag = .turn(fit: fit); ClearanceHaptics.grab() }
                    let f = first ? fit : (drag?.fit ?? fit)
                    guard let now = project.currentLoad(l), let cur = project.loadArrowDirection(g, now),
                          let dir = LoadWizardMath.dragged(handle: f.model(finger), point: p2, tipAtPoint: cur.tipAtAnchor,
                                                           current: cur.dir, straightIn: geo.straightIn, side: d.side) else { return }
                    let key = "\(LoadWizardMath.angle(dir, straightIn: geo.straightIn, side: d.side).rounded())"
                    if key != lastNotch { lastNotch = key; ClearanceHaptics.detent() }
                    project.setLoadAim(now, force: dir)
                }
                moveHandle(at: fit.pt(p2)) { finger, start, first in
                    let began = WizardDrag.move(fit: fit, startOffset: geo.offset, grab: fit.model(start), startPoint: p2)
                    if first { drag = began; ClearanceHaptics.grab() }
                    guard case let .move(f, startOffset, grab, _) = first ? began : (drag ?? began),
                          let now = project.currentLoad(l) else { return }
                    let o = LoadWizardMath.moved(start: startOffset, by: f.model(finger) - grab, side: d.side, unit: unit)
                    let key = "\(o)"
                    if key != lastNotch { lastNotch = key; ClearanceHaptics.detent() }
                    place(g, now, offset: o)
                }
                if let f = popups.gizmoField {
                    gizmoFieldCard(g, l, f, geo: geo, side: d.side, at: at, free: freeAt, quadrant: quadrant, size: size)
                }
            }
            .coordinateSpace(name: Self.space)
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

    /// The view's fit: the load, its faces and the part's nearest point framed, with the arrow (`points` long on the screen,
    /// along `arrow`) inside too — a few rounds, as the arrow's length in the model follows the zoom.
    static func viewFit(_ focus: (lo: SIMD2<Float>, hi: SIMD2<Float>), point p2: SIMD2<Float>, arrow: SIMD2<Float>, points: CGFloat,
                        size: CGSize) -> Fit {
        var fit = Fit(box: focus, size: size, pad: LoadGizmoMath.reach)
        for _ in 0..<6 {
            let end = p2 + arrow * (Float(points) / fit.scale)
            fit = Fit(box: LoadWizardMath.frame(part: focus, points: [end], margin: 0), size: size, pad: LoadGizmoMath.reach)
        }
        return fit
    }

    /// The arrow's round end: drag it to turn the load (no rotate glyph: his "The rotation icon should not exist").
    private func turnHandle(at p: CGPoint, drag move: @escaping (CGPoint, Bool) -> Void) -> some View {
        Circle().fill(DS.Color.accent.color).overlay(Circle().strokeBorder(Color.white.opacity(0.85), lineWidth: 2))
            .frame(width: 26, height: 26)
            .dsShadow(DS.Shadow.panel)
            .frame(width: DragHandle.size, height: DragHandle.size)
            .contentShape(Circle())
            .gesture(DragGesture(minimumDistance: 1, coordinateSpace: .named(Self.space))
                .onChanged { v in move(v.location, drag == nil) }
                .onEnded { _ in endDrag() })
            .background(CornerPairStyle.publish("aimHandle"))
            .accessibilityLabel("Turn handle")
            .accessibilityIdentifier("aim-popup-handle")
            .position(p)
    }

    /// The ring at the load's point: drag it to move the load.
    private func moveHandle(at p: CGPoint, drag move: @escaping (CGPoint, CGPoint, Bool) -> Void) -> some View {
        Circle().strokeBorder(DS.Color.accent.color, lineWidth: 3)
            .background(Circle().fill(Color.white.opacity(0.08)))
            .frame(width: 30, height: 30)
            .frame(width: DragHandle.size, height: DragHandle.size)
            .contentShape(Circle())
            .gesture(DragGesture(minimumDistance: 1, coordinateSpace: .named(Self.space))
                .onChanged { v in move(v.location, v.startLocation, drag == nil) }
                .onEnded { _ in endDrag() })
            .background(CornerPairStyle.publish("aimMoveHandle"))
            .accessibilityLabel("Move handle")
            .accessibilityIdentifier("aim-popup-move")
            .position(p)
    }

    private func endDrag() {
        withAnimation(DS.Motion.emphasized) { drag = nil }   // the zoom catches up with the gap
        lastNotch = nil
        lastDragEnd = Date()
        ClearanceHaptics.release()
    }

    /// ★ "the notches showing when you decide to rotate/move": while turning, a tick every 15° round the point; while moving,
    /// a tick every notch along the view's two axes through where the move began.
    /// The gap label: beside its dotted line's middle, on the side away from the arrow — never on the tip's ring (a line seen
    /// end-on puts it beside the tip, across the arrow).
    static func gapLabelAt(point a: CGPoint, part b: CGPoint, free f: CGPoint) -> CGPoint {
        var v = CGVector(dx: b.x - a.x, dy: b.y - a.y)
        let along = hypot(v.dx, v.dy) >= 1
        if !along { v = CGVector(dx: f.x - a.x, dy: f.y - a.y) }
        let l = max(hypot(v.dx, v.dy), 1e-3)
        var n = CGVector(dx: -v.dy / l, dy: v.dx / l)
        let away = (f.x - a.x) * n.dx + (f.y - a.y) * n.dy
        if along ? away > 0 : n.dy < 0 { n = CGVector(dx: -n.dx, dy: -n.dy) }
        let mid = CGPoint(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2)
        return CGPoint(x: mid.x + n.dx * 36, y: mid.y + n.dy * 36)
    }

    static func notches(_ ctx: GraphicsContext, drag: WizardDrag?, at c: CGPoint, radius: CGFloat, notchPoints: CGFloat,
                        side: AimSide, fit: Fit) {
        guard let drag else { return }
        var ticks = Path()
        switch drag {
        case .turn:
            for k in 0..<24 {
                let t = CGFloat(k) * .pi / 12
                let r0 = radius - (k % 6 == 0 ? 10 : 5), r1 = radius + (k % 6 == 0 ? 10 : 5)
                ticks.move(to: CGPoint(x: c.x + cos(t) * r0, y: c.y - sin(t) * r0))
                ticks.addLine(to: CGPoint(x: c.x + cos(t) * r1, y: c.y - sin(t) * r1))
            }
        case .protractor:
            let r = LoadGizmoMath.radius
            for k in 0..<24 {
                let t = CGFloat(k) * .pi / 12
                let r0 = r - (k % 6 == 0 ? 12 : 7), r1 = r + (k % 6 == 0 ? 12 : 7)
                ticks.move(to: CGPoint(x: c.x + cos(t) * r0, y: c.y - sin(t) * r0))
                ticks.addLine(to: CGPoint(x: c.x + cos(t) * r1, y: c.y - sin(t) * r1))
            }
        case .axis(_, let axis, _, _, let start):
            let o = fit.pt(start)
            var every: CGFloat = 1
            for m: CGFloat in [1, 5, 10, 50, 100] { every = m; if notchPoints * m >= 8 { break } }
            let step = notchPoints * every
            guard step > 0 else { return }
            let n = Int(200 / step)
            for k in -n...n {
                let len: CGFloat = k % 5 == 0 ? 8 : 4
                if axis.isAcross {
                    let x = o.x + CGFloat(k) * step
                    ticks.move(to: CGPoint(x: x, y: o.y - len)); ticks.addLine(to: CGPoint(x: x, y: o.y + len))
                } else {
                    let y = o.y + CGFloat(k) * step
                    ticks.move(to: CGPoint(x: o.x - len, y: y)); ticks.addLine(to: CGPoint(x: o.x + len, y: y))
                }
            }
        case .move(_, _, _, let start):
            let o = fit.pt(start)
            var every: CGFloat = 1   // a tick every notch, or every 5th, 10th … where they would crowd
            for m: CGFloat in [1, 5, 10, 50, 100] { every = m; if notchPoints * m >= 8 { break } }
            let step = notchPoints * every
            guard step > 0 else { return }
            let n = Int(160 / step)
            for k in -n...n {
                let x = o.x + CGFloat(k) * step, y = o.y + CGFloat(k) * step, len: CGFloat = k % 5 == 0 ? 8 : 4
                ticks.move(to: CGPoint(x: x, y: o.y - len)); ticks.addLine(to: CGPoint(x: x, y: o.y + len))
                ticks.move(to: CGPoint(x: o.x - len, y: y)); ticks.addLine(to: CGPoint(x: o.x + len, y: y))
            }
        }
        ctx.stroke(ticks, with: .color(DS.Color.textSecondary.color), lineWidth: 1)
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
        func pt(_ m: SIMD2<Float>) -> CGPoint {
            CGPoint(x: origin.x + CGFloat((m.x - lo.x) * scale), y: height - origin.y - CGFloat((m.y - lo.y) * scale))
        }
        func model(_ p: CGPoint) -> SIMD2<Float> {
            SIMD2(lo.x + Float(p.x - origin.x) / scale, lo.y + Float(height - origin.y - p.y) / scale)
        }
    }

    /// ★ Round 2: the card's solid fill (the dialog's colour, opaque), the part's neutral clay, the blueprint lines' blue.
    static let solid = RGBA(32, 32, 38, 1).color
    static let clay = Color(red: 0.78, green: 0.77, blue: 0.75)   // MetalMeshView's clay
    static let blueprint = Color(red: 0.56, green: 0.78, blue: 1.0)

    /// The protractor: a quarter arc between two of the gizmo's arrows, a tick every 15°.
    static func protractor(_ ctx: GraphicsContext, at c: CGPoint, quadrant q: CGVector, lit: Bool) {
        let r = LoadGizmoMath.radius
        let mid = atan2(q.dy, q.dx)
        var arc = Path()
        arc.addArc(center: c, radius: r, startAngle: .radians(Double(mid) - .pi / 4), endAngle: .radians(Double(mid) + .pi / 4),
                   clockwise: false)
        ctx.stroke(arc, with: .color(DS.Color.textPrimary.color.opacity(lit ? 0.9 : 0.5)), style: StrokeStyle(lineWidth: 6, lineCap: .round))
        var ticks = Path()
        for k in 0...6 {
            let t = mid - .pi / 4 + CGFloat(k) * .pi / 12
            let r0 = r - (k % 3 == 0 ? 10 : 6), r1 = r + (k % 3 == 0 ? 10 : 6)
            ticks.move(to: CGPoint(x: c.x + cos(t) * r0, y: c.y + sin(t) * r0))
            ticks.addLine(to: CGPoint(x: c.x + cos(t) * r1, y: c.y + sin(t) * r1))
        }
        ctx.stroke(ticks, with: .color(DS.Color.textPrimary.color.opacity(0.85)), lineWidth: 1)
    }

    /// A number on the gizmo, in the unit shown (never "−0").
    private func number(_ v: Double) -> String {
        let k = pow(10, Double(unit.decimals))
        let r = (v * k).rounded() / k
        return String(format: "%.\(unit.decimals)f %@", r == 0 ? 0 : r, unit.short)
    }

    /// ★ His "the numbers attached to the 2D Gizmo ... if you drag the load the numbers change live": four arrows round the
    /// load's point (drag one to move along its line, tap it to type a move that way), the protractor between two of them
    /// (drag round it to turn, tap it to type the angle), and the numbers on them.
    @ViewBuilder private func gizmo(_ g: SelectionGroup, _ l: GroupLoad, geo: Geometry, side: AimSide, fit: Fit,
                                    point p2: SIMD2<Float>, at c: CGPoint, free: CGPoint, quadrant q: CGVector) -> some View {
        let r = LoadGizmoMath.radius
        let read = LoadGizmoMath.readout(offset: geo.offset, side: side, unit: unit)
        let prot = CGPoint(x: c.x + q.dx * r, y: c.y + q.dy * r)
        let upAt = LoadGizmoMath.clearest([CGPoint(x: c.x - 72, y: c.y - r), CGPoint(x: c.x + 72, y: c.y - r),
                                           CGPoint(x: c.x, y: c.y - r - 38)], body: (c, free), points: [prot], clear: 60)
        let acrossAt = LoadGizmoMath.clearest([CGPoint(x: c.x + r, y: c.y + 40), CGPoint(x: c.x + r, y: c.y - 40),
                                               CGPoint(x: c.x + r + 74, y: c.y)], body: (c, free), points: [prot, upAt], clear: 60)
        ForEach(LoadGizmoAxis.allCases, id: \.self) { a in
            gizmoArrow(g, l, a, geo: geo, side: side, fit: fit, point: p2)
                .position(x: c.x + a.screen.dx * r, y: c.y + a.screen.dy * r)
        }
        // the move up the view by the up arrow, across it by the right arrow — each where the arrow and the protractor are not
        gizmoNumber(number(read.up), key: "up").position(upAt)
        gizmoNumber(number(read.across), key: "across").position(acrossAt)
        protractorButton(g, l, geo: geo, side: side, fit: fit, point: p2)
            .position(x: c.x + q.dx * r, y: c.y + q.dy * r)
    }

    private func gizmoNumber(_ text: String, key: String) -> some View {
        Text(text).font(.system(size: 12, weight: .semibold)).monospacedDigit()
            .foregroundStyle(DS.Color.textPrimary.color)
            .padding(.horizontal, 7).padding(.vertical, 3)
            .background(Capsule().fill(Self.solid.opacity(0.92)))
            .fixedSize()
            .background(CornerPairStyle.publish("loadGizmoNumber-\(key)"))
            .allowsHitTesting(false)
    }

    private func openField(_ f: LoadGizmoField) {
        guard drag == nil, Date().timeIntervalSince(lastDragEnd) > 0.3 else { return }
        popups.gizmoField = popups.gizmoField == f ? nil : f
    }

    private func gizmoArrow(_ g: SelectionGroup, _ l: GroupLoad, _ a: LoadGizmoAxis, geo: Geometry, side: AimSide, fit: Fit,
                            point p2: SIMD2<Float>) -> some View {
        Button { openField(.move(a)) } label: {
            Image(systemName: "arrowtriangle.\(a.rawValue).fill").font(.system(size: 12, weight: .bold))
                .foregroundStyle(Self.solid)
                .frame(width: 28, height: 28)
                .background(Circle().fill(DS.Color.textPrimary.color))
                .overlay(Circle().strokeBorder(DS.Color.accent.color, lineWidth: popups.gizmoField == .move(a) ? 3 : 0))
                .dsShadow(DS.Shadow.panel)
                .frame(width: 44, height: 44).contentShape(Circle())
        }
        .buttonStyle(.plain)
        .simultaneousGesture(DragGesture(minimumDistance: 6, coordinateSpace: .named(Self.space))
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

    private func protractorButton(_ g: SelectionGroup, _ l: GroupLoad, geo: Geometry, side: AimSide, fit: Fit,
                                  point p2: SIMD2<Float>) -> some View {
        Button { openField(.angle) } label: {
            Text("\(Int(geo.angle.rounded()))\u{00B0}").font(.system(size: 13, weight: .bold)).monospacedDigit()
                .foregroundStyle(DS.Color.textPrimary.color)
                .padding(.horizontal, 8).frame(minWidth: 40, minHeight: 28)
                .background(Capsule().fill(Self.solid))
                .overlay(Capsule().strokeBorder(popups.gizmoField == .angle ? DS.Color.accent.color : DS.Color.textPrimary.color.opacity(0.7),
                                                lineWidth: popups.gizmoField == .angle ? 2.5 : 1.5))
                .frame(minWidth: 44, minHeight: 44).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .simultaneousGesture(DragGesture(minimumDistance: 6, coordinateSpace: .named(Self.space))
            .onChanged { v in
                let began = WizardDrag.protractor(fit: fit, startAngle: geo.angle, grab: fit.model(v.startLocation), centre: p2)
                let first = drag == nil
                if first { drag = began; popups.gizmoField = nil; ClearanceHaptics.grab() }
                guard case let .protractor(f, startAngle, grab, centre) = first ? began : (drag ?? began),
                      let now = project.currentLoad(l), let cur = project.loadArrowDirection(g, now) else { return }
                let deg = LoadGizmoMath.turned(startAngle: startAngle, centre: centre, from: grab, to: f.model(v.location))
                let key = "\(deg)"
                if key != lastNotch { lastNotch = key; ClearanceHaptics.detent() }
                project.setLoadAim(now, force: LoadWizardMath.direction(angle: deg, current: cur.dir, straightIn: geo.straightIn,
                                                                        side: side))
            }
            .onEnded { _ in endDrag() })
        .background(CornerPairStyle.publish("loadGizmoProtractor"))
        .accessibilityLabel("Angle")
        .accessibilityIdentifier("load-gizmo-angle")
    }

    /// The small field a tap opens beside its control: a move that far that way, or the angle in this view.
    private func gizmoFieldCard(_ g: SelectionGroup, _ l: GroupLoad, _ f: LoadGizmoField, geo: Geometry, side: AimSide,
                                             at c: CGPoint, free: CGPoint, quadrant q: CGVector, size: CGSize) -> some View {
        let span = Double(max(10, (project.viewerMesh?.bounds.radius ?? 100) * 4)) / unit.scaleToMM
        let w: CGFloat = 168, h: CGFloat = 92
        let (title, spec, way): (String, FlexNumberSpec, CGVector) = {
            switch f {
            case .move(let a):
                return (a.title, FlexNumberSpec(value: 0, unit: unit.short, step: Double(unit.notchMM) / unit.scaleToMM,
                                                range: 0 ... span, decimals: unit.decimals), a.screen)
            case .angle:
                return ("Angle", FlexNumberSpec(value: Double(geo.angle.rounded()), unit: "\u{00B0}", step: 15, range: -180 ... 180,
                                                decimals: 0), q)
            }
        }()
        func inside(_ v: CGVector, _ d: CGFloat) -> CGPoint {
            CGPoint(x: min(max(c.x + v.dx * d, w / 2 + 8), size.width - w / 2 - 8),
                    y: min(max(c.y + v.dy * d, h / 2 + 8), size.height - h / 2 - 8))
        }
        let d = LoadGizmoMath.radius + 22 + 12 + max(abs(way.dx) * w, abs(way.dy) * h) / 2
        let spots = [inside(way, d), inside(CGVector(dx: -way.dy, dy: way.dx), d + 40), inside(CGVector(dx: way.dy, dy: -way.dx), d + 40),
                     inside(CGVector(dx: -way.dx, dy: -way.dy), d + 40)]
        let prot = CGPoint(x: c.x + q.dx * LoadGizmoMath.radius, y: c.y + q.dy * LoadGizmoMath.radius)
        let spot = LoadGizmoMath.clearest(spots, body: (c, free), points: f == .angle ? [] : [prot], clear: 100)
        return VStack(alignment: .leading, spacing: DS.Space.xs) {
            Text(title).dsStyle(DS.TypeScale.caption).fontWeight(.bold).foregroundStyle(DS.Color.textPrimary.color)
            NumberField(key: "loadGizmo-\(f.key)", title: title, spec: spec, allowsNegative: f == .angle,
                        open: Binding(get: { popups.gizmoField == f },
                                      set: { if !$0, popups.gizmoField == f { popups.gizmoField = nil } }),
                        onCommit: { v in commitField(g, l, f, v, side: side) })
        }
        .padding(DS.Space.m)
        .frame(width: w, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 14).fill(Self.solid)
            .overlay(RoundedRectangle(cornerRadius: 14).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .dsShadow(DS.Shadow.panel)
        .background(CornerPairStyle.publish("loadGizmoField"))
        .position(spot)
    }

    private func commitField(_ g: SelectionGroup, _ l: GroupLoad, _ f: LoadGizmoField, _ v: Double, side: AimSide) {
        defer { if popups.gizmoField == f { popups.gizmoField = nil } }
        guard let now = project.currentLoad(l) else { return }
        switch f {
        case .move(let a):
            guard v != 0 else { return }
            place(g, now, offset: LoadGizmoMath.typed(a, value: v, start: now.activeOffset, side: side, unit: unit))
        case .angle:
            guard let cur = project.loadArrowDirection(g, now) else { return }
            let straight = project.loadArrowNormal(g, aim: nil).map { -$0 } ?? cur.dir
            project.setLoadAim(now, force: LoadWizardMath.direction(angle: Float(v), current: cur.dir, straightIn: straight, side: side))
        }
    }

    /// A tapered arrow from `a` (tail) to `b` (tip), the workspace's arrow look.
    static func drawArrow(_ ctx: GraphicsContext, from a: CGPoint, to b: CGPoint, color: Color) {
        let dx = b.x - a.x, dy = b.y - a.y
        let len = max(1, hypot(dx, dy))
        let ux = dx / len, uy = dy / len, px = -uy, py = ux
        let head = min(26, len * 0.35), w0: CGFloat = 6, w1: CGFloat = 4
        let hb = CGPoint(x: b.x - ux * head, y: b.y - uy * head)
        var path = Path()
        path.move(to: CGPoint(x: a.x + px * w0, y: a.y + py * w0))
        path.addLine(to: CGPoint(x: hb.x + px * w1, y: hb.y + py * w1))
        path.addLine(to: CGPoint(x: hb.x + px * head * 0.6, y: hb.y + py * head * 0.6))
        path.addLine(to: b)
        path.addLine(to: CGPoint(x: hb.x - px * head * 0.6, y: hb.y - py * head * 0.6))
        path.addLine(to: CGPoint(x: hb.x - px * w1, y: hb.y - py * w1))
        path.addLine(to: CGPoint(x: a.x - px * w0, y: a.y - py * w0))
        path.closeSubpath()
        ctx.fill(path, with: .color(color))
    }
}

/// ★ His blueprint lines: the up / down leg, the left / right leg, the right-angle square at their inside corner and the
/// hypotenuse, dashed and dotted, drifting gently (a slow sway of each line and a slow march of its dashes); still with Reduce
/// Motion.
struct LoadBlueprintLines: View {
    let point: CGPoint, corner: CGPoint, faces: CGPoint
    let colour: Color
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
        func line(_ a: CGPoint, _ b: CGPoint, phase: Double, dash: [CGFloat], march: CGFloat) {
            let len = hypot(b.x - a.x, b.y - a.y)
            guard len > 1 else { return }
            let n = CGVector(dx: -(b.y - a.y) / len, dy: (b.x - a.x) / len)
            let sway = LoadBlueprint.sway(t: t, phase: phase, length: len, still: still)
            let control = CGPoint(x: (a.x + b.x) / 2 + n.dx * sway * 2, y: (a.y + b.y) / 2 + n.dy * sway * 2)
            var p = Path()
            p.move(to: a)
            p.addQuadCurve(to: b, control: control)
            let phaseNow = still ? 0 : CGFloat(t.truncatingRemainder(dividingBy: 60)) * march
            ctx.stroke(p, with: .color(colour), style: StrokeStyle(lineWidth: 1.5, lineCap: .round, dash: dash, dashPhase: phaseNow))
        }
        line(point, corner, phase: 0, dash: [7, 5], march: -6)
        line(corner, faces, phase: 2.1, dash: [7, 5], march: -6)
        line(point, faces, phase: 4.2, dash: [1.5, 5], march: 5)
        let l1 = hypot(point.x - corner.x, point.y - corner.y), l2 = hypot(faces.x - corner.x, faces.y - corner.y)
        if l1 > 16, l2 > 16 {   // the right-angle square at the inside corner
            let k: CGFloat = 10
            let u1 = CGVector(dx: (point.x - corner.x) / l1 * k, dy: (point.y - corner.y) / l1 * k)
            let u2 = CGVector(dx: (faces.x - corner.x) / l2 * k, dy: (faces.y - corner.y) / l2 * k)
            var sq = Path()
            sq.move(to: CGPoint(x: corner.x + u1.dx, y: corner.y + u1.dy))
            sq.addLine(to: CGPoint(x: corner.x + u1.dx + u2.dx, y: corner.y + u1.dy + u2.dy))
            sq.addLine(to: CGPoint(x: corner.x + u2.dx, y: corner.y + u2.dy))
            ctx.stroke(sq, with: .color(colour), lineWidth: 1.2)
        }
    }
}
