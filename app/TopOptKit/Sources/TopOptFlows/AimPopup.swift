// AimPopup — track "Loads and lists" §6 (his go 2026-11-30): the aim pop-up.
//
// His words: "for the 2D view, make it a pop-up that fills most of the screen, with a ghost outline of the actual 3d model";
// "I think having the *option* to switch to a second side view is a good call"; "There should be detents at every 45°"; and
// Done "automatically brings them back to the original view they were on before entering the 2D view - but now with a 3D arrow
// that they can interact with to modify the angle - this time with the positioning gizmo."
//
// A centred card over a dim that covers the whole screen (pop-up rules), most of the screen in size: the part's ghost outline
// from one side, flat; the load's faces in its group's colour; the load's arrow from the middle of its faces, its round handle
// (the primitives' handle) at the free end. Dragging the handle aims it, clicking into place every 45°. "Other side" turns the
// view a quarter round the load. Done closes it: the main view never moved, so he is back where he was, and the load's arrow
// wears the rotate-only gizmo (`AimPopups.gizmo`).
import SwiftUI
import simd
import TopOptDesign

/// The pop-up's state, shared (no @State on the workspace view, whose size the iPad's main stack pays for).
@MainActor public final class AimPopups: ObservableObject {
    public static let shared = AimPopups()
    /// The load being aimed in the pop-up (nil: closed).
    @Published public private(set) var open: GroupLoad?
    /// After Done: the load whose 3D arrow wears the rotate-only gizmo in the main view (nil: none).
    @Published public var gizmo: GroupLoad?
    /// "Other side" on.
    @Published public var otherSide = false

    public func show(_ l: GroupLoad) { otherSide = false; gizmo = nil; open = l }
    /// Done: closed, and the arrow takes the gizmo.
    public func done() { gizmo = open; open = nil }
    public func close() { open = nil }
}

public enum AimPopupCopy {
    public static func title(_ name: String) -> String { "Aim \(name)" }
    public static let caption = "Drag the handle to aim"
    public static let otherSide = "Other side"
    public static let done = "Done"
    public static let info = "The arrow starts at the middle of the load\u{2019}s faces, pointing straight in. Drag its round handle "
        + "to aim it; it clicks into place every 45\u{00B0} and moves freely between. Other side turns the view a quarter round "
        + "the load, so the two views set the direction in 3D. Done takes you back to your view, where the arrow\u{2019}s gizmo "
        + "fine-tunes it."
}

struct AimPopupLayer: View {
    @ObservedObject var project: ProjectModel
    @ObservedObject private var popups = AimPopups.shared
    /// The side drawn, its outline and the load's faces on it — made once per side.
    @State private var drawn: Drawn? = nil
    @State private var lastDetent: Float? = nil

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

    var body: some View {
        if let l = popups.open, let g = project.selection.groups.first(where: { $0.id == l.group }),
           let load = project.currentLoad(l), load.kind != .gravity {
            GeometryReader { geo in
                ZStack {
                    Rectangle().fill(Color.black.opacity(0.35))   // the dim: the whole screen
                        .contentShape(Rectangle())
                        .onTapGesture { }                          // nothing under it takes the touch
                    card(g, load, room: geo.size)
                        .frame(width: geo.size.width * Self.share, height: geo.size.height * Self.share)
                        .position(x: geo.size.width / 2, y: geo.size.height / 2)
                }
            }
            .ignoresSafeArea()
            .transition(.opacity)
            .zIndex(90)
        }
    }

    @ViewBuilder private func card(_ g: SelectionGroup, _ l: GroupLoad, room: CGSize) -> some View {
        VStack(spacing: DS.Space.m) {
            HStack(spacing: DS.Space.s) {
                Text(AimPopupCopy.title(g.name)).dsStyle(DS.TypeScale.title).foregroundStyle(DS.Color.textPrimary.color)
                    .lineLimit(1)
                AppInfoButton(title: AimPopupCopy.title(g.name), text: AimPopupCopy.info, label: "About aiming")
                Spacer(minLength: DS.Space.s)
                Button { popups.otherSide.toggle() } label: {
                    Label(AimPopupCopy.otherSide, systemImage: "rotate.3d").font(.system(size: 14, weight: .semibold))
                        .foregroundStyle((popups.otherSide ? DS.Color.textPrimary : DS.Color.accent).color)
                        .padding(.horizontal, DS.Space.l).frame(minHeight: 44)
                        .background(Capsule().fill(popups.otherSide ? DS.Color.fillSelected.color : DS.Color.fillSubtle.color))
                        .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .background(CornerPairStyle.publish("aimOtherSide"))
                .accessibilityValue(popups.otherSide ? "On" : "Off")
                .accessibilityIdentifier("aim-other-side")
                PillButton(AimPopupCopy.done) { popups.done() }
                    .background(CornerPairStyle.publish("aimDone"))
                    .accessibilityIdentifier("aim-done")
            }
            Text(AimPopupCopy.caption).font(.system(size: 13)).foregroundStyle(DS.Color.textSecondary.color)
                .frame(maxWidth: .infinity, alignment: .leading)
            GeometryReader { c in canvas(g, l, size: c.size) }
                .background(RoundedRectangle(cornerRadius: 14).fill(Color.black.opacity(0.25)))
                .clipShape(RoundedRectangle(cornerRadius: 14))
                .background(CornerPairStyle.publish("aimCanvas"))
        }
        .padding(DS.Space.xl)
        .background(RoundedRectangle(cornerRadius: DS.Radius.panel).fill(DS.Surface.dialog.color)
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panel).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .dsShadow(DS.Shadow.panel)
        .background(CornerPairStyle.publish("aimPopup"))
        .accessibilityIdentifier("aim-popup")
    }

    // MARK: the side

    private func sideKey(_ l: GroupLoad) -> String { l.id + (popups.otherSide ? "-other" : "") }

    /// What a side is made from, read from the project on the main thread.
    struct DrawInput: @unchecked Sendable {
        let mesh: ViewerMesh, faces: Set<FaceID>, up: SIMD3<Float>, straight: SIMD3<Float>, other: Bool, key: String
    }

    private func drawInput(_ g: SelectionGroup, _ l: GroupLoad) -> DrawInput? {
        guard let mesh = project.viewerMesh, let a = project.loadArrowDirection(g, l) else { return nil }
        // "pointing straight in": the side is chosen across the load's straight-in direction (its face normal), not its aim
        return DrawInput(mesh: mesh, faces: Set(g.faces).union(project.latticeRegionCoveredFaces(g)),
                         up: -(project.force.gravity.map { simd_normalize($0) } ?? SIMD3<Float>(0, 0, -1)),
                         straight: project.loadArrowNormal(g, aim: nil).map { -$0 } ?? a.dir,
                         other: popups.otherSide, key: sideKey(l))
    }

    /// The side for this load (made once, off the main thread: a big part's outline takes a moment): the first side, or it
    /// turned a quarter round the load.
    nonisolated static func makeDrawn(_ i: DrawInput) -> Drawn {
        var side = AimPopupMath.firstSide(load: i.straight, up: i.up) { AimPopupMath.seen(i.mesh, faces: i.faces, look: $0) }
        if i.other { side = AimPopupMath.otherSide(side, around: i.straight, up: i.up) }
        let segs = AimPopupMath.outline(i.mesh, side: side).map { SIMD4<Float>($0.0.x, $0.0.y, $0.1.x, $0.1.y) }
        var lo = SIMD2<Float>(repeating: .greatestFiniteMagnitude), hi = -lo
        for s in segs { lo = simd_min(lo, simd_min(SIMD2(s.x, s.y), SIMD2(s.z, s.w))); hi = simd_max(hi, simd_max(SIMD2(s.x, s.y), SIMD2(s.z, s.w))) }
        if segs.isEmpty { let b = i.mesh.bounds; lo = side.project(b.min); hi = side.project(b.max) }
        // room for the arrow beyond the part
        let r = max(i.mesh.bounds.radius, 1) * 0.5
        lo -= SIMD2(repeating: r); hi += SIMD2(repeating: r)
        return Drawn(key: i.key, side: side, outline: segs,
                     faces: AimPopupMath.faceTriangles(i.mesh, faces: i.faces, side: side), box: (lo, hi))
    }

    @ViewBuilder private func canvas(_ g: SelectionGroup, _ l: GroupLoad, size: CGSize) -> some View {
        if let d = drawn, d.key == sideKey(l), let anchor3 = project.loadAnchorModel(g), let a = project.loadArrowDirection(g, l) {
            let fit = Fit(box: d.box, size: size)
            let anchor = d.side.project(anchor3)
            let ang = AimPopupMath.screenAngle(a.dir, side: d.side)
            let len = Float(min(size.width, size.height)) * 0.32 / fit.scale
            let dir2 = SIMD2<Float>(cos(ang.deg * .pi / 180), sin(ang.deg * .pi / 180)) * max(ang.inPlane, 0.25)
            let tip = a.tipAtAnchor ? anchor : anchor + dir2 * len
            let tail = a.tipAtAnchor ? anchor - dir2 * len : anchor
            let free = a.tipAtAnchor ? tail : tip
            ZStack(alignment: .topLeading) {
                Canvas { ctx, _ in
                    var ghost = Path()
                    for s in d.outline { ghost.move(to: fit.pt(SIMD2(s.x, s.y))); ghost.addLine(to: fit.pt(SIMD2(s.z, s.w))) }
                    ctx.stroke(ghost, with: .color(DS.Color.textSecondary.opacity(0.55).color), lineWidth: 1)
                    var faces = Path()
                    for t in d.faces where t.count == 3 { faces.addLines(t.map { fit.pt($0) }); faces.closeSubpath() }
                    ctx.fill(faces, with: .color(g.color.color.opacity(0.55)))
                    Self.drawArrow(ctx, from: fit.pt(tail), to: fit.pt(tip), color: g.color.color)
                }
                .allowsHitTesting(false)
                handle(at: fit.pt(free)) { finger in
                    guard let now = project.currentLoad(l), let cur = project.loadArrowDirection(g, now),
                          let dir = AimPopupMath.aimed(current: cur.dir, side: d.side, handle: fit.model(finger), anchor: anchor,
                                                       tipAtAnchor: cur.tipAtAnchor) else { return }
                    let snapped = AimPopupMath.screenAngle(dir, side: d.side).deg
                    let onDetent = abs(snapped - (snapped / 45).rounded() * 45) < 0.01
                    if onDetent, lastDetent != snapped { ClearanceHaptics.detent() }
                    lastDetent = onDetent ? snapped : nil
                    project.setLoadAim(now, force: dir)
                }
            }
            .coordinateSpace(name: Self.space)
        } else {
            ProgressView().frame(maxWidth: .infinity, maxHeight: .infinity)
                .task(id: sideKey(l)) {
                    guard let input = drawInput(g, l) else { return }
                    let d = await Task.detached(priority: .userInitiated) { AimPopupLayer.makeDrawn(input) }.value
                    if d.key == sideKey(l) { drawn = d }
                }
        }
    }

    /// The primitives' round handle (DragHandle's look: the accent disc, its white rim, ⟲), free to drag anywhere in the view.
    private func handle(at p: CGPoint, drag: @escaping (CGPoint) -> Void) -> some View {
        Image(systemName: "arrow.triangle.2.circlepath")
            .font(.system(size: 16, weight: .bold)).foregroundStyle(DS.Color.textPrimary.color)
            .frame(width: DragHandle.size, height: DragHandle.size)
            .background(Circle().fill(DS.Color.accent.color).overlay(Circle().strokeBorder(Color.white.opacity(0.8), lineWidth: 2)))
            .dsShadow(DS.Shadow.panel)
            .contentShape(Circle())
            .gesture(DragGesture(minimumDistance: 1, coordinateSpace: .named(Self.space)).onChanged { drag($0.location) })
            .background(CornerPairStyle.publish("aimHandle"))
            .accessibilityLabel("Aim handle")
            .accessibilityIdentifier("aim-popup-handle")
            .position(p)
    }

    static let space = "aimPopupCanvas"

    /// The side's model box fitted into the canvas (y up in the model, down on the screen).
    struct Fit {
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
