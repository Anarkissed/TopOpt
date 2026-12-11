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

    /// The gizmo drag's start move and its last notch (for the click on each one).
    var gizmoStartOffset: SIMD3<Float> = .zero
    var gizmoLastNotch: SIMD3<Float>? = nil

    /// When the last hold let go (a tap that ends a hold is the hold's, not a second pick).
    private var holdEnded: Date? = nil
    public var holdJustEnded: Bool { holdEnded.map { Date().timeIntervalSince($0) < 0.5 } ?? false }
    public func endHold() { hold = nil; holdEnded = Date() }

    public func show(_ l: GroupLoad) { open = l; picked = l.id }
    /// Done: back to the main view, which never moved.
    public func done() { open = nil }
    public func close() { open = nil }
}

public enum AimPopupCopy {
    public static func title(_ name: String) -> String { "Place \(name)" }
    public static let caption = "Drag the arrow, or type"
    public static let done = "Done"
    public static let moveCaption = "Move from the faces"
    public static let info = "Drag the arrow\u{2019}s round end to turn it: it clicks every 15\u{00B0}. Drag the ring at its point to "
        + "move it: it clicks every 1 mm (0.05 in). Or type the numbers: the angle in this view, and X, Y and Z, the move from "
        + "the middle of the load\u{2019}s faces. The dotted line shows the gap to the part, and the view zooms to keep both in "
        + "sight. Left, Right and Top show one flat view at a time. Done takes you back to your view, where the gizmo moves and "
        + "turns it too."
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

    enum WizardDrag: Equatable {
        case turn(fit: Fit)
        case move(fit: Fit, startOffset: SIMD3<Float>, grab: SIMD2<Float>, startPoint: SIMD2<Float>)
        var fit: Fit { switch self { case .turn(let f): return f; case .move(let f, _, _, _): return f } }
    }

    struct Drawn: Equatable, @unchecked Sendable {
        let key: String
        let side: AimSide
        let outline: [SIMD4<Float>]   // (ax, ay, bx, by)
        let faces: [[SIMD2<Float>]]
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
        .background(RoundedRectangle(cornerRadius: DS.Radius.panel).fill(DS.Surface.dialog.color)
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
        let point: SIMD3<Float>, dir: SIMD3<Float>, tipAtPoint: Bool, straightIn: SIMD3<Float>
        let offset: SIMD3<Float>, angle: Float, gap: Float, near: SIMD3<Float>?
    }

    private func geometry(_ g: SelectionGroup, _ l: GroupLoad) -> Geometry? {
        guard let side = drawn?.side, let centre = project.loadAnchorModel(g), let a = project.loadArrowDirection(g, l) else { return nil }
        let point = centre + l.activeOffset
        let straight = project.loadArrowNormal(g, aim: nil).map { -$0 } ?? a.dir
        let n = near.flatMap { $0.point == point ? $0.to : nil }
        return Geometry(point: point, dir: a.dir, tipAtPoint: a.tipAtAnchor, straightIn: straight, offset: l.activeOffset,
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
        return Drawn(key: i.key, side: side, outline: segs,
                     faces: AimPopupMath.faceTriangles(i.mesh, faces: i.faces, side: side), box: (lo, hi))
    }

    /// The arrow's length in the wizard (model mm): the 3D view's old part-sized length.
    private var arrowLength: Float { LoadArrow3D.length(forRadius: project.viewerMesh?.bounds.radius ?? 50) }

    @ViewBuilder private func canvas(_ g: SelectionGroup, _ l: GroupLoad, size: CGSize) -> some View {
        if let d = drawn, d.key == sideKey(l), let geo = geometry(g, l) {
            let p2 = d.side.project(geo.point)
            let s = AimPopupMath.screenAngle(geo.dir, side: d.side)
            let u2 = SIMD2<Float>(cos(s.deg * .pi / 180), sin(s.deg * .pi / 180)) * max(s.inPlane, 0.35)
            let free2 = geo.tipAtPoint ? p2 - u2 * arrowLength : p2 + u2 * arrowLength
            let n2 = geo.near.map { d.side.project($0) }
            let fit = drag?.fit ?? Fit(box: LoadWizardMath.frame(part: d.box, points: [p2, free2] + (n2.map { [$0] } ?? []),
                                                                 margin: arrowLength * 0.3), size: size)
            ZStack(alignment: .topLeading) {
                Canvas { ctx, _ in
                    var ghost = Path()
                    for s in d.outline { ghost.move(to: fit.pt(SIMD2(s.x, s.y))); ghost.addLine(to: fit.pt(SIMD2(s.z, s.w))) }
                    ctx.stroke(ghost, with: .color(DS.Color.textSecondary.opacity(0.55).color), lineWidth: 1)
                    var faces = Path()
                    for t in d.faces where t.count == 3 { faces.addLines(t.map { fit.pt($0) }); faces.closeSubpath() }
                    ctx.fill(faces, with: .color(g.color.color.opacity(0.55)))
                    if let n2, geo.gap > 0.05 {   // ★ the dotted gap line, from the load's point to the part
                        var line = Path(); line.move(to: fit.pt(p2)); line.addLine(to: fit.pt(n2))
                        ctx.stroke(line, with: .color(DS.Color.textPrimary.color), style: StrokeStyle(lineWidth: 1.5, dash: [4, 4]))
                    }
                    Self.notches(ctx, drag: drag, at: fit.pt(p2), radius: hypot(fit.pt(free2).x - fit.pt(p2).x, fit.pt(free2).y - fit.pt(p2).y),
                                 notchPoints: CGFloat(unit.notchMM * fit.scale), side: d.side, fit: fit)
                    Self.drawArrow(ctx, from: fit.pt(geo.tipAtPoint ? free2 : p2), to: fit.pt(geo.tipAtPoint ? p2 : free2),
                                   color: g.color.color)
                }
                .allowsHitTesting(false)
                if let n2, geo.gap > 0.05 {
                    let at = Self.gapLabelAt(point: fit.pt(p2), part: fit.pt(n2), free: fit.pt(free2))
                    Text(unit.text(geo.gap)).font(.system(size: 13, weight: .semibold)).monospacedDigit()
                        .foregroundStyle(DS.Color.textPrimary.color)
                        .padding(.horizontal, 8).padding(.vertical, 3)
                        .background(Capsule().fill(DS.Surface.dialog.color.opacity(0.9)))
                        .background(CornerPairStyle.publish("loadWizardGapLabel"))
                        .position(at)
                        .allowsHitTesting(false)
                }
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
        init(box: (lo: SIMD2<Float>, hi: SIMD2<Float>), size: CGSize) {
            let w = max(box.hi.x - box.lo.x, 1e-3), h = max(box.hi.y - box.lo.y, 1e-3)
            let s = min(Float(size.width) / w, Float(size.height) / h)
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
