// TouchTarget.swift — his ruling 12-11 ("Agreed", app-wide): every tappable control takes a touch area of at least
// 44 × 44 pt. It is invisible: the drawing and the layout never change by a pixel; only where a finger lands grows.
//
// `DSTouchTarget(name) { pad in … }` wraps a shared control (PillButton, SegmentedGlass, the DS parts' rows, chips and
// buttons, the corner's menu rows, the (i), the switches): the control's label takes `.dsTouchPadding(pad)`, which makes
// the Button (or Menu) itself that much bigger, and the wrapper takes the same amount back outside it, so its neighbours,
// its layout and its pixels are exactly as before. (The Button's OWN frame is what takes a tap: a content shape or an
// overlay past it never does, the hosted tests' real clicks found.) It publishes the frame the control draws.
// `.dsTouchSpace()`, at the app's root (and each sheet's), reads every target's drawn frame and hands each its growth:
//   • a target narrower or shorter than 44 pt grows to 44, half on each side;
//   • where two targets sit closer than that, they SPLIT the gap: each grows at most half of it toward the other (all of it
//     when the other never grows that way), so no two touch areas overlap; what one side cannot take, the other side takes
//     if it is free;
//   • a target drawn inside another (a row's eye inside its row) is not its neighbour: the inner one is on top, as before.
// Only what shows counts: a target reports the part of it its scroll body shows (`.dsTouchClip()`), nothing when it is
// scrolled out, and the space leaves out a target under a pop-up or a drawer (`.dsTouchCover(z)`). A target with no space
// above it takes no growth at all, so a missed space can never overlap: every presented sheet and popover takes its own
// `.dsTouchSpace()` at its root (TouchTargetSheetsTests checks every one in the sources).

import SwiftUI

/// How far a target's touch area reaches past what it draws, on each side (pt, in screen terms: left is left).
public struct DSTouchGrowth: Equatable, Sendable {
    public var top: CGFloat
    public var left: CGFloat
    public var bottom: CGFloat
    public var right: CGFloat
    public init(top: CGFloat = 0, left: CGFloat = 0, bottom: CGFloat = 0, right: CGFloat = 0) {
        self.top = top; self.left = left; self.bottom = bottom; self.right = right
    }
    public static let zero = DSTouchGrowth()
    /// `drawn` with this growth round it.
    public func apply(to drawn: CGRect) -> CGRect {
        CGRect(x: drawn.minX - left, y: drawn.minY - top, width: drawn.width + left + right, height: drawn.height + top + bottom)
    }
}

/// What one target reports while `DSTouch.recording` (the hosted tests'): its name, the part of it that shows, where it takes
/// a tap (as far as its scroll body shows), whether its scroll body cuts it, and whether a pop-up or drawer covers it.
public struct DSTouchArea: Equatable, Sendable {
    public let name: String
    public let drawn: CGRect
    public let touch: CGRect
    public let cut: Bool
    public let covered: Bool
}

public enum DSTouch {
    /// His 44 pt.
    public static let minimum: CGFloat = 44

    /// Test only: every target publishes its final touch area (`DSTouchAreaKey`). Off in the app, which never pays for it.
    nonisolated(unsafe) public static var recording = false
    /// Test only: every target draws its touch area over the page (the debug picture).
    nonisolated(unsafe) public static var showsAreas = false
    /// Test only (the before picture): every target takes no growth and reports nothing, as before the ruling.
    nonisolated(unsafe) public static var controlOff = false

    /// Every target's growth among the others (frames in one coordinate space). The split rule is above.
    public static func resolve<ID: Hashable>(_ drawn: [ID: CGRect], minimum: CGFloat = minimum) -> [ID: DSTouchGrowth] {
        let items = Array(drawn)
        let needW = items.map { max(0, minimum - $0.value.width) }
        let needH = items.map { max(0, minimum - $0.value.height) }
        let inf = CGFloat.infinity
        var top = [CGFloat](repeating: inf, count: items.count), bottom = top, left = top, right = top
        let tol: CGFloat = 0.5
        for i in items.indices {
            for j in items.indices where j > i {
                guard needW[i] + needH[i] + needW[j] + needH[j] > 0 else { continue }   // neither grows
                let a = items[i].value, b = items[j].value
                let gx = max(b.minX - a.maxX, a.minX - b.maxX)   // > 0: apart side by side
                let gy = max(b.minY - a.maxY, a.minY - b.maxY)   // > 0: apart one above the other
                var capX: (CGFloat, CGFloat)? = nil, capY: (CGFloat, CGFloat)? = nil
                switch (gx > -tol, gy > -tol) {
                case (true, true):    // corner to corner: they meet only if they reach across both gaps; part the wider
                    guard needW[i] + needW[j] > gx, needH[i] + needH[j] > gy else { continue }
                    if gx >= gy { capX = part(gx, needW[i], needW[j]) } else { capY = part(gy, needH[i], needH[j]) }
                case (true, false):   // side by side
                    guard needW[i] + needW[j] > gx else { continue }
                    capX = part(gx, needW[i], needW[j])
                case (false, true):   // one above the other
                    guard needH[i] + needH[j] > gy else { continue }
                    capY = part(gy, needH[i], needH[j])
                case (false, false):  // drawn over each other
                    let inner = a.insetBy(dx: -tol, dy: -tol).contains(b) || b.insetBy(dx: -tol, dy: -tol).contains(a)
                    if inner { continue }   // one inside the other: the inner one is on top, as before
                    // partly over each other: neither grows toward the other
                    if gx >= gy { capX = (0, 0) } else { capY = (0, 0) }
                }
                if case let (ci, cj)? = capX {
                    if a.midX <= b.midX { right[i] = min(right[i], ci); left[j] = min(left[j], cj) }
                    else { left[i] = min(left[i], ci); right[j] = min(right[j], cj) }
                }
                if case let (ci, cj)? = capY {
                    if a.midY <= b.midY { bottom[i] = min(bottom[i], ci); top[j] = min(top[j], cj) }
                    else { top[i] = min(top[i], ci); bottom[j] = min(bottom[j], cj) }
                }
            }
        }
        var out: [ID: DSTouchGrowth] = [:]
        for (k, item) in items.enumerated() {
            let (l, r) = split(needW[k], left[k], right[k])
            let (t, b) = split(needH[k], top[k], bottom[k])
            out[item.key] = DSTouchGrowth(top: t, left: l, bottom: b, right: r)
        }
        return out
    }

    /// A gap between two targets parted: (what the first may take toward the second, what the second may take toward the
    /// first) — half each, or all of it when the other never grows on that axis.
    static func part(_ g: CGFloat, _ needI: CGFloat, _ needJ: CGFloat) -> (CGFloat, CGFloat) {
        let gap = max(0, g)
        return (needJ > 0 ? gap / 2 : gap, needI > 0 ? gap / 2 : gap)
    }

    /// `need` across two sides capped at `capA` and `capB`: half each, and what one side cannot take goes to the other.
    static func split(_ need: CGFloat, _ capA: CGFloat, _ capB: CGFloat) -> (CGFloat, CGFloat) {
        guard need > 0 else { return (0, 0) }
        let a = min(capA, max(need / 2, need - capB)), b = min(capB, max(need / 2, need - capA))
        return (steady(a), steady(b))
    }

    /// To 1/64 pt, so a scroll's rounding never reads as a new growth (and never wakes every target).
    static func steady(_ v: CGFloat) -> CGFloat { (v * 64).rounded() / 64 }
}

// MARK: - the wrapper

public extension View {
    /// The 44 pt rule's resolver: once at the app's root, and at the root of every presented sheet and popover. Every
    /// `DSTouchTarget` inside splits its gaps with the others here; one with no space takes no growth.
    func dsTouchSpace() -> some View { modifier(DSTouchSpaceModifier()) }

    /// A scroll body (or any clip): the targets inside count only the part of them it shows, and nothing once scrolled out.
    func dsTouchClip() -> some View { modifier(DSTouchClipModifier()) }

    /// A layer drawn over the page (a pop-up, a drawer, a sheet over its scrim): a target under it, at a lower `z`, does not
    /// count while it is up. Targets inside it are at `z`.
    func dsTouchCover(_ z: Int) -> some View { modifier(DSTouchCoverModifier(z: z)) }

    /// A `DSTouchTarget`'s label: grown by `pad` (the wrapper takes it back outside the control), every point of it a tap.
    func dsTouchPadding(_ pad: DSTouchGrowth) -> some View {
        padding(EdgeInsets(top: pad.top, leading: pad.left, bottom: pad.bottom, trailing: pad.right)).contentShape(Rectangle())
    }
}

/// His 12-11 ruling: the control `control` builds takes a touch area of at least 44 × 44 pt, invisibly. Its label must take
/// `.dsTouchPadding(pad)` (inside the Button or Menu); this wrapper takes the same `pad` back outside, so nothing moves.
/// `name` is the hosted tests' (never on screen).
public struct DSTouchTarget<Control: View>: View {
    let name: String
    let control: (DSTouchGrowth) -> Control
    @State private var id = UUID()
    /// Its own answer from its space: a change elsewhere never wakes it.
    @StateObject private var slot = DSTouchSlot()
    @Environment(\.dsTouchStore) private var store
    @Environment(\.dsTouchClip) private var clip
    @Environment(\.dsTouchLayer) private var layer
    @Environment(\.dsTouchScale) private var scale

    public init(_ name: String = "", @ViewBuilder control: @escaping (DSTouchGrowth) -> Control) {
        self.name = name; self.control = control
    }

    public var body: some View {
        if DSTouch.controlOff {
            control(.zero)
        } else {
            let _ = store?.register(id, slot)
            let grown = store == nil ? .zero : slot.growth   // no space above it: no growth (a missed space never overlaps)
            // ★ release 30: under a page scaled by k, the screen's growth is 1/k as much in the page's own points
            let pad = scale > 0 && scale != 1
                ? DSTouchGrowth(top: grown.top / scale, left: grown.left / scale, bottom: grown.bottom / scale, right: grown.right / scale)
                : grown
            control(pad)
                .environment(\.dsTouchPad, pad)
                .padding(EdgeInsets(top: -pad.top, leading: -pad.left, bottom: -pad.bottom, trailing: -pad.right))
                .background(GeometryReader { g in
                    let f = g.frame(in: .global)
                    let shown = clip.map { f.intersection($0) } ?? f   // only what its scroll body shows
                    let seen = !shown.isNull && shown.width > 0.5 && shown.height > 0.5
                    // ★ what is APPLIED (the independent review, 12-13): the padding the control took, in its own points, times
                    // the drawing's real scale on the screen (its global size over its own) — never the growth the space asked
                    // for, which made a scaled page's record pass by construction
                    let local = g.size
                    let sx = local.width > 0.5 ? f.width / local.width : 1, sy = local.height > 0.5 ? f.height / local.height : 1
                    let applied = CGRect(x: f.minX - pad.left * sx, y: f.minY - pad.top * sy,
                                         width: f.width + (pad.left + pad.right) * sx, height: f.height + (pad.top + pad.bottom) * sy)
                    Color.clear
                        .preference(key: DSTouchDrawnKey.self, value: seen ? [id: DSTouchDrawn(frame: shown, layer: layer)] : [:])
                        .preference(key: DSTouchAreaKey.self, value: DSTouch.recording && seen
                                    ? [id: DSTouchArea(name: name, drawn: shown,
                                                       touch: clip.map { applied.intersection($0) } ?? applied,
                                                       cut: shown != f, covered: slot.covered)] : [:])
                }
                .allowsHitTesting(false))
                .overlay {
                    if DSTouch.showsAreas {   // test only: the touch area drawn over the page
                        GeometryReader { g in
                            let a = pad.apply(to: CGRect(origin: .zero, size: g.size))
                            Rectangle().fill(Color(.sRGB, red: 0.19, green: 0.82, blue: 0.35, opacity: 0.22))
                                .overlay(Rectangle().strokeBorder(Color(.sRGB, red: 0.19, green: 0.82, blue: 0.35, opacity: 0.9),
                                                                  lineWidth: 1))
                                .frame(width: a.width, height: a.height)
                                .position(x: a.midX, y: a.midY)
                        }
                        .allowsHitTesting(false)
                    }
                }
        }
    }
}

/// One target's answer from its space. Its own object, so the space wakes only the targets whose answer changed.
final class DSTouchSlot: ObservableObject {
    @Published var growth: DSTouchGrowth = .zero
    /// Under a pop-up or a drawer: it does not count (no growth).
    @Published var covered = false
}

/// One space's targets and covers, and each target's slot.
final class DSTouchStore {
    private struct Weak { weak var slot: DSTouchSlot? }
    private var slots: [UUID: Weak] = [:]
    private var drawn: [UUID: DSTouchDrawn] = [:]
    private var covers: [UUID: DSTouchCoverFrame] = [:]

    /// A target's slot, as its view holds it (it lives as long as the view; the store never keeps it).
    func register(_ id: UUID, _ slot: DSTouchSlot) {
        if slots[id]?.slot !== slot { slots[id] = Weak(slot: slot) }
    }

    func update(drawn: [UUID: DSTouchDrawn]) { self.drawn = drawn; resolve() }
    func update(covers: [UUID: DSTouchCoverFrame]) { self.covers = covers; resolve() }

    /// Leaves out what a higher layer covers, splits the rest, and tells each slot whose answer changed.
    private func resolve() {
        var shown: [UUID: CGRect] = [:]
        var covered: Set<UUID> = []
        for (id, d) in drawn {
            if covers.values.contains(where: { $0.z > d.layer && $0.frame.intersects(d.frame) }) { covered.insert(id) }
            else { shown[id] = d.frame }
        }
        let growth = DSTouch.resolve(shown)
        for (id, w) in slots {
            guard let s = w.slot else { slots[id] = nil; continue }   // its target is gone
            let g = growth[id] ?? .zero, c = covered.contains(id)
            if s.growth != g { s.growth = g }
            if s.covered != c { s.covered = c }
        }
    }
}

/// A target's shown frame (global) and its layer.
struct DSTouchDrawn: Equatable {
    let frame: CGRect
    let layer: Int
}

/// A cover's frame (global) and its layer.
struct DSTouchCoverFrame: Equatable {
    let frame: CGRect
    let z: Int
}

/// Every shown target, for the space.
struct DSTouchDrawnKey: PreferenceKey {
    static var defaultValue: [UUID: DSTouchDrawn] { [:] }
    static func reduce(value: inout [UUID: DSTouchDrawn], nextValue: () -> [UUID: DSTouchDrawn]) { value.merge(nextValue()) { $1 } }
}

/// Every cover that is up, for the space.
struct DSTouchCoverKey: PreferenceKey {
    static var defaultValue: [UUID: DSTouchCoverFrame] { [:] }
    static func reduce(value: inout [UUID: DSTouchCoverFrame], nextValue: () -> [UUID: DSTouchCoverFrame]) {
        value.merge(nextValue()) { $1 }
    }
}

/// A clip's own frame (global), read by the clip itself.
struct DSTouchClipFrameKey: PreferenceKey {
    static var defaultValue: [UUID: CGRect] { [:] }
    static func reduce(value: inout [UUID: CGRect], nextValue: () -> [UUID: CGRect]) { value.merge(nextValue()) { $1 } }
}

/// Test only (`DSTouch.recording`): every shown target's final touch area.
public struct DSTouchAreaKey: PreferenceKey {
    public static var defaultValue: [UUID: DSTouchArea] { [:] }
    public static func reduce(value: inout [UUID: DSTouchArea], nextValue: () -> [UUID: DSTouchArea]) {
        value.merge(nextValue()) { $1 }
    }
}

private struct DSTouchStoreKey: EnvironmentKey { static let defaultValue: DSTouchStore? = nil }
private struct DSTouchClipKey: EnvironmentKey { static let defaultValue: CGRect? = nil }
private struct DSTouchLayerKey: EnvironmentKey { static let defaultValue = 0 }
private struct DSTouchPadKey: EnvironmentKey { static let defaultValue = DSTouchGrowth.zero }
private struct DSTouchScaleKey: EnvironmentKey { static let defaultValue: CGFloat = 1 }
extension EnvironmentValues {
    /// The space the targets inside report to (nil: none, no growth).
    var dsTouchStore: DSTouchStore? {
        get { self[DSTouchStoreKey.self] }
        set { self[DSTouchStoreKey.self] = newValue }
    }
    /// What the enclosing scroll bodies show (global), or nil: all of it.
    var dsTouchClip: CGRect? {
        get { self[DSTouchClipKey.self] }
        set { self[DSTouchClipKey.self] = newValue }
    }
    /// The layer the targets inside sit in (a cover's `z`; 0 on the page).
    var dsTouchLayer: Int {
        get { self[DSTouchLayerKey.self] }
        set { self[DSTouchLayerKey.self] = newValue }
    }
    /// Inside a target's control: how far its label is grown (a button style draws its pressed fill inside it).
    public var dsTouchPad: DSTouchGrowth {
        get { self[DSTouchPadKey.self] }
        set { self[DSTouchPadKey.self] = newValue }
    }
    /// ★ release 30 (his same-ratios rule, the TO sample): the targets inside are drawn scaled by this much (a page laid out
    /// at the 13-inch size and scaled evenly with the screen). The growth is worked out in screen points, so a target applies
    /// it divided by this: its touch area is still 44 pt on the screen.
    public var dsTouchScale: CGFloat {
        get { self[DSTouchScaleKey.self] }
        set { self[DSTouchScaleKey.self] = newValue }
    }
}

struct DSTouchSpaceModifier: ViewModifier {
    @State private var store = DSTouchStore()

    func body(content: Content) -> some View {
        content
            .environment(\.dsTouchStore, store)
            .environment(\.dsTouchClip, nil)   // (a sheet starts unclipped, on the page's layer, whatever presented it)
            .environment(\.dsTouchLayer, 0)
            .onPreferenceChange(DSTouchDrawnKey.self) { store.update(drawn: $0) }
            .onPreferenceChange(DSTouchCoverKey.self) { store.update(covers: $0) }
            .transformPreference(DSTouchDrawnKey.self) { $0 = [:] }   // (a space never reaches an enclosing one)
            .transformPreference(DSTouchCoverKey.self) { $0 = [:] }
    }
}

struct DSTouchClipModifier: ViewModifier {
    @State private var id = UUID()
    @State private var own: CGRect? = nil
    @Environment(\.dsTouchClip) private var outer

    func body(content: Content) -> some View {
        let clip: CGRect? = own.map { o in outer.map { $0.intersection(o) } ?? o } ?? outer
        content
            .environment(\.dsTouchClip, clip)
            .background(GeometryReader { g in
                Color.clear.preference(key: DSTouchClipFrameKey.self, value: [id: g.frame(in: .global)])
            })
            .onPreferenceChange(DSTouchClipFrameKey.self) { f in
                if let r = f[id], r != own { own = r }
            }
            .transformPreference(DSTouchClipFrameKey.self) { $0 = [:] }
    }
}

struct DSTouchCoverModifier: ViewModifier {
    let z: Int
    @State private var id = UUID()

    func body(content: Content) -> some View {
        content
            .environment(\.dsTouchLayer, z)
            .background(GeometryReader { g in
                Color.clear.preference(key: DSTouchCoverKey.self, value: [id: DSTouchCoverFrame(frame: g.frame(in: .global), z: z)])
            })
    }
}
