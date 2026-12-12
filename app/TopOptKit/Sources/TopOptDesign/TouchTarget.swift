// TouchTarget.swift — his ruling 12-11 ("Agreed", app-wide): every tappable control takes a touch area of at least
// 44 × 44 pt. It is invisible: the drawing and the layout never change by a pixel; only where a finger lands grows.
//
// `DSTouchTarget(name) { pad in … }` wraps a shared control (PillButton, SegmentedGlass, the DS parts' rows, chips and
// buttons, the corner's menu rows, the (i), the switches): the control's label takes `.dsTouchPadding(pad)`, which makes
// the Button (or Menu) itself that much bigger, and the wrapper takes the same amount back outside it, so its neighbours,
// its layout and its pixels are exactly as before. (The Button's OWN frame is what takes a tap: a content shape or an
// overlay past it never does, the hosted tests' real clicks found.) It publishes the frame the control draws.
// `.dsTouchSpace()`, once at the app's root, reads every target's drawn frame and hands each its growth:
//   • a target narrower or shorter than 44 pt grows to 44, half on each side;
//   • where two targets sit closer than that, they SPLIT the gap: each grows at most half of it toward the other, so no two
//     touch areas overlap; what one side cannot take, the other side takes if it is free;
//   • a target drawn inside another (a row's eye inside its row) is not its neighbour: the inner one is on top, as before.
// A target with no space above it (a system sheet, a view hosted alone) grows evenly on its own.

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

/// What one target reports while `DSTouch.recording` (the hosted tests'): its name, what it draws, where it takes a tap.
public struct DSTouchArea: Equatable, Sendable {
    public let name: String
    public let drawn: CGRect
    public let touch: CGRect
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

    /// A target with no neighbours: even growth to `minimum` on each axis.
    public static func alone(_ size: CGSize, minimum: CGFloat = minimum) -> DSTouchGrowth {
        let w = max(0, minimum - size.width) / 2, h = max(0, minimum - size.height) / 2
        return DSTouchGrowth(top: h, left: w, bottom: h, right: w)
    }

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
                var capX: CGFloat? = nil, capY: CGFloat? = nil
                switch (gx > -tol, gy > -tol) {
                case (true, true):    // corner to corner: they meet only if they reach across both gaps; part the wider
                    guard needW[i] + needW[j] > gx, needH[i] + needH[j] > gy else { continue }
                    if gx >= gy { capX = max(0, gx) / 2 } else { capY = max(0, gy) / 2 }
                case (true, false):   // side by side
                    guard needW[i] + needW[j] > gx else { continue }
                    capX = max(0, gx) / 2
                case (false, true):   // one above the other
                    guard needH[i] + needH[j] > gy else { continue }
                    capY = max(0, gy) / 2
                case (false, false):  // drawn over each other
                    let inner = a.insetBy(dx: -tol, dy: -tol).contains(b) || b.insetBy(dx: -tol, dy: -tol).contains(a)
                    if inner { continue }   // one inside the other: the inner one is on top, as before
                    // partly over each other (a row scrolled under a panel's edge): neither grows toward the other
                    if gx >= gy { capX = 0 } else { capY = 0 }
                }
                if let c = capX {
                    if a.midX <= b.midX { right[i] = min(right[i], c); left[j] = min(left[j], c) }
                    else { left[i] = min(left[i], c); right[j] = min(right[j], c) }
                }
                if let c = capY {
                    if a.midY <= b.midY { bottom[i] = min(bottom[i], c); top[j] = min(top[j], c) }
                    else { top[i] = min(top[i], c); bottom[j] = min(bottom[j], c) }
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
    /// The 44 pt rule's resolver: once, at the root of the app (and of anything drawn in its own window). Every
    /// `DSTouchTarget` inside splits its gaps with the others here.
    func dsTouchSpace() -> some View { modifier(DSTouchSpaceModifier()) }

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
    /// What the control draws, for its growth when no space has placed it (a system sheet, a view hosted alone).
    @State private var size: CGSize? = nil
    @Environment(\.dsTouchGrowth) private var placed

    public init(_ name: String = "", @ViewBuilder control: @escaping (DSTouchGrowth) -> Control) {
        self.name = name; self.control = control
    }

    public var body: some View {
        if DSTouch.controlOff {
            control(.zero)
        } else {
            let pad = placed[id] ?? size.map { DSTouch.alone($0) } ?? .zero
            control(pad)
                .padding(EdgeInsets(top: -pad.top, leading: -pad.left, bottom: -pad.bottom, trailing: -pad.right))
                .background(GeometryReader { g in
                    let f = g.frame(in: .global)
                    Color.clear
                        .preference(key: DSTouchDrawnKey.self, value: [id: f])
                        .preference(key: DSTouchSizeKey.self, value: [id: g.size])
                        .preference(key: DSTouchAreaKey.self,
                                    value: DSTouch.recording ? [id: DSTouchArea(name: name, drawn: f, touch: pad.apply(to: f))] : [:])
                }
                .allowsHitTesting(false))
                .onPreferenceChange(DSTouchSizeKey.self) { sizes in
                    if let s = sizes[id], s != size { size = s }
                }
                .transformPreference(DSTouchSizeKey.self) { $0 = [:] }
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

/// Every target's drawn frame (global), for the space.
struct DSTouchDrawnKey: PreferenceKey {
    static var defaultValue: [UUID: CGRect] { [:] }
    static func reduce(value: inout [UUID: CGRect], nextValue: () -> [UUID: CGRect]) { value.merge(nextValue()) { $1 } }
}

/// A target's own drawn size, for its growth with no space (read and cleared by the target itself).
struct DSTouchSizeKey: PreferenceKey {
    static var defaultValue: [UUID: CGSize] { [:] }
    static func reduce(value: inout [UUID: CGSize], nextValue: () -> [UUID: CGSize]) { value.merge(nextValue()) { $1 } }
}

/// Test only (`DSTouch.recording`): every target's final touch area.
public struct DSTouchAreaKey: PreferenceKey {
    public static var defaultValue: [UUID: DSTouchArea] { [:] }
    public static func reduce(value: inout [UUID: DSTouchArea], nextValue: () -> [UUID: DSTouchArea]) {
        value.merge(nextValue()) { $1 }
    }
}

private struct DSTouchGrowthEnvKey: EnvironmentKey { static let defaultValue: [UUID: DSTouchGrowth] = [:] }
extension EnvironmentValues {
    /// The space's growth for each target (a target it has not placed grows evenly on its own).
    var dsTouchGrowth: [UUID: DSTouchGrowth] {
        get { self[DSTouchGrowthEnvKey.self] }
        set { self[DSTouchGrowthEnvKey.self] = newValue }
    }
}

struct DSTouchSpaceModifier: ViewModifier {
    @State private var growth: [UUID: DSTouchGrowth] = [:]

    func body(content: Content) -> some View {
        content
            .environment(\.dsTouchGrowth, growth)
            .onPreferenceChange(DSTouchDrawnKey.self) { drawn in
                let next = DSTouch.resolve(drawn)
                if next != growth { growth = next }
            }
            .transformPreference(DSTouchDrawnKey.self) { $0 = [:] }   // (a space never reaches an enclosing one)
    }
}
