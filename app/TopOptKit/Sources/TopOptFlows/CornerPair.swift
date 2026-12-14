// CornerPair — A1's CORNER PAIR: a chip and a split button side by side in the bottom bar, and the ONE panel above them.
//
// Lifted from #362 (claude/flexible-screens) at b472880b, app/TopOptKit/Sources/TopOptFlows/FlexibleCornerPair.swift, as a
// neutral shared component (reviewer ruling 2026-10-24 07:30). #362 swaps its Flexible* copy for this one on its next sync of
// #354.
//
// Copied, not redesigned. What changed from the source, and only that:
//   * FlexibleCornerPair → CornerPair, FlexibleChromeGeometry → ChromeGeometry, FlexibleCornerPairStyle → CornerPairStyle,
//     FlexibleKeepOutKey → ChromeKeepOutKey (the same merge rule);
//   * the pair's three parts are parameters — `chip`, `split`, `panel` (the source built them from FlexibleMainStage: the
//     Setup chip + tray, the Lattice split button, the Lattice card and the blocker callout); the caller sizes its panel with
//     CornerPairStyle.panel(width:maxHeight:) (the source read FlexibleChromeLayout.panelWidth / panelMaxHeight and the main
//     stage's legend);
//   * ChromeGeometry.panelCard is the open panel's name (String) — the source's FlexibleChromeState.Card;
//   * the test control `controlPanelInLayout` lives on CornerPairStyle (a generic view cannot hold a static);
//   * not lifted (Flexible-only): FlexibleLatticeSplit, FlexibleLatticeCardMount, FlexibleCalloutMount, `gravityAction`
//     (FlexibleMainStage.gravitySetupStarts), `controlCapturedStatus` (the callout rule's red control), and the
//     `.said` / `.saidWhole` fit recorders (FlexibleSaid.swift) on the style's buttons;
//   * CornerPairStyle.big's filled colours are parameters (the source: FlexibleStageStyle.accent / .onAccent).
//
// The rules the source kept: the pair sits INSIDE the page's bottom bar, so the bar's own measure is the pair's; its panel is an
// OVERLAY of the pair, PageChrome.gap above it and right-aligned, never in layout — the bar's measured height never changes;
// one panel at a time is the caller's state.

import SwiftUI
import TopOptDesign

/// The frames a view publishes (global), for the keep-outs and the hosted tests. (Copied from FlexibleKeepOutKey.)
struct ChromeKeepOutKey: PreferenceKey {
    static var defaultValue: [String: CGRect] = [:]
    static func reduce(value: inout [String: CGRect], nextValue: () -> [String: CGRect]) {
        value.merge(nextValue()) { $1 }
    }
}

// MARK: - ★ release 30 (his 12-13 ruling 31 b): the chrome at the page's scale

/// The workspace's chrome — the top-left block (Library, the name, undo / redo), the tab row and the view cube — is drawn at
/// the page's scale on a smaller screen, on every page: the 11-inch shows the 13-inch's chrome scaled evenly, as the TO
/// Settings page and its sample are (his same-ratios rule), each of its controls still a 44 pt tap on the screen (the shared
/// touch targets, under `dsTouchScale`). Never above 1: the 13-inch is unchanged, pixel for pixel, and a larger window keeps
/// the 13-inch's chrome (the pages under it are not all scaled up). The workspace says it (`chromeScale`); 1 elsewhere.
private struct ChromeScaleKey: EnvironmentKey { static let defaultValue: CGFloat = 1 }
public extension EnvironmentValues {
    var chromeScale: CGFloat {
        get { self[ChromeScaleKey.self] }
        set { self[ChromeScaleKey.self] = newValue }
    }
}

public enum ChromeScale {
    /// The chrome's scale on a page this size: the page's (the 13-inch's, held the same way up), at most 1.
    public static func of(_ size: CGSize) -> CGFloat { Swift.min(1, TOSampleLayout.scale(size)) }
}

extension View {
    /// Drawn at the chrome's scale about `anchor` of this view's own frame — a layer whose corner is the page's corner, so
    /// the place scales with the size (same ratios) — its touch targets still 44 pt on the screen.
    func chromeScaled(_ anchor: UnitPoint) -> some View { modifier(ChromeScaled(anchor: anchor)) }
    /// Drawn at the chrome's scale about the page's top-left corner, for a piece the page puts at `origin` (13-inch points):
    /// the tab row, which every page places under the block at the same point.
    func chromeScaled(placedAt origin: CGPoint) -> some View { modifier(ChromeScaled(anchor: .topLeading, origin: origin)) }
}

struct ChromeScaled: ViewModifier {
    @Environment(\.chromeScale) private var k
    let anchor: UnitPoint
    var origin: CGPoint = .zero

    func body(content: Content) -> some View {
        content
            .environment(\.dsTouchScale, k)
            .scaleEffect(k, anchor: anchor)
            .offset(x: -(1 - k) * origin.x, y: -(1 - k) * origin.y)
    }
}

/// The page's viewport, as its views row measures it (the pair sits inside the bar and cannot measure it).
@MainActor
public final class ChromeGeometry: ObservableObject {
    /// ★ Release 30 (his 12-13 ruling 31 b): the chrome's scale on this page (ChromeScale.of its size; 1 until measured).
    @Published public internal(set) var chromeScale: CGFloat = 1
    @MainActor func notePage(_ size: CGSize) {
        let k = ChromeScale.of(size)
        guard size.width > 0, size.height > 0, abs(k - chromeScale) > 1e-4 else { return }
        DispatchQueue.main.async { [weak self] in if let self, abs(k - self.chromeScale) > 1e-4 { self.chromeScale = k } }
    }
    @Published public internal(set) var viewport: CGSize = .zero
    /// ★ notes28 (4a): where the workspace's safe area starts (global y). Results is drawn edge to edge, so its top row is put
    /// down by this much to sit where every stage's does.
    @Published public internal(set) var safeTop: CGFloat = 0
    /// RED CONTROL (VersionNotes28HostedTests): Results' top row at the screen's top, as release 18 drew it.
    @MainActor static var controlNoSafeTop = false
    @MainActor func noteSafeTop(_ y: CGFloat) {
        let t = Self.controlNoSafeTop ? 0 : Swift.max(0, y)
        guard abs(t - safeTop) > 0.5 else { return }
        DispatchQueue.main.async { [weak self] in if let self, abs(t - self.safeTop) > 0.5 { self.safeTop = t } }
    }
    /// The open panel's drawn height and which panel it is (a player keeps clear of the panel's REAL frame).
    @Published public internal(set) var panelHeight: CGFloat = 0
    @Published public internal(set) var panelCard: String?
    public init() {}
    func note(_ v: CGSize) { if v != viewport, v.width > 0, v.height > 0 { viewport = v } }
    func notePanel(_ h: CGFloat, for card: String? = nil) {
        if abs(h - panelHeight) > 0.5 { panelHeight = h }
        if card != panelCard { panelCard = card }
    }
    /// The Selections list's frame (global) — a face chip keeps clear of it.
    @Published public internal(set) var selectionsFrame: CGRect?
    func noteSelections(_ r: CGRect?) {
        guard r != selectionsFrame else { return }
        DispatchQueue.main.async { [weak self] in if self?.selectionsFrame != r { self?.selectionsFrame = r } }
    }

    /// ★ B10 (B10SweepHostedTests): the role picker's DRAWN size — its keep-out is the chip it draws. It was told 300 × 44
    /// for a 434 × 100 chip, so it ran off 11″ portrait.
    @Published public internal(set) var pendingChipSize: CGSize?
    /// ★ B10: the open corner panel's frame (global) — the role picker keeps clear of it, as of the Selections panel.
    @Published public internal(set) var cornerPanelFrame: CGRect?
    /// ★ B10: the foot of the view toggles under the gizmo (global y) and the corner panel's foot: the panel is never taller
    /// than the room between them (at 11″ landscape its top sat on the gizmo, Orthographic │ Perspective and the toggles).
    @Published public internal(set) var viewsBottom: CGFloat?
    @Published public internal(set) var panelFoot: CGFloat?
    /// The room the corner's panel has, from its foot up to the view toggles less the gap (nil: not measured yet).
    public var cornerPanelRoom: CGFloat? {
        guard let foot = panelFoot, let top = viewsBottom else { return nil }
        return foot - top - PageChrome.gap
    }
    func notePendingChip(_ s: CGSize) {
        guard s.width > 0, s.height > 0, pendingChipSize.map({ abs($0.width - s.width) > 0.5 || abs($0.height - s.height) > 0.5 }) ?? true
        else { return }
        DispatchQueue.main.async { [weak self] in self?.pendingChipSize = s }
    }
    func noteCornerPanel(_ r: CGRect?) {
        guard let r, r.width > 0, r.height > 0, r != cornerPanelFrame else { return }   // (a shut corner measures 0 × 0)
        DispatchQueue.main.async { [weak self] in if self?.cornerPanelFrame != r { self?.cornerPanelFrame = r } }
    }
    func noteViews(_ y: CGFloat) {
        guard y > 0, viewsBottom.map({ abs($0 - y) > 0.5 }) ?? true else { return }
        DispatchQueue.main.async { [weak self] in self?.viewsBottom = y }
    }
    func noteFoot(_ y: CGFloat) {
        guard y > 0, panelFoot.map({ abs($0 - y) > 0.5 }) ?? true else { return }
        DispatchQueue.main.async { [weak self] in self?.panelFoot = y }
    }
}

public struct CornerPair<Chip: View, Split: View, Panel: View>: View {
    @ObservedObject private var geometry: ChromeGeometry
    /// The open panel's name (nil: none) — the measure is re-made for each panel.
    let open: String?
    let chip: Chip
    let split: Split
    let panel: Panel
    /// ★ B2 (U12, design-system §4.18 / §4.19; his round 2 note N4): the corner's fix line ("No lattice settings yet · Open
    /// Lattice"), drawn just above the pair; what opens from the corner sits 8 pt above it, never behind it. nil: none.
    let fixLine: AnyView?
    @State private var fixLineHeight: CGFloat = 0

    public init(geometry: ChromeGeometry, open: String?, @ViewBuilder chip: () -> Chip, @ViewBuilder split: () -> Split,
                @ViewBuilder panel: () -> Panel) {
        self.init(geometry: geometry, open: open, fixLine: nil, chip: chip, split: split, panel: panel)
    }

    public init(geometry: ChromeGeometry, open: String?, fixLine: AnyView?, @ViewBuilder chip: () -> Chip,
                @ViewBuilder split: () -> Split, @ViewBuilder panel: () -> Panel) {
        self._geometry = ObservedObject(wrappedValue: geometry)
        self.open = open; self.chip = chip(); self.split = split(); self.panel = panel(); self.fixLine = fixLine
    }

    /// How far above the pair's top the panel's foot sits: the gap, plus the fix line and 8 pt when there is one.
    static func panelLift(fixLineHeight: CGFloat?) -> CGFloat {
        CornerPairStyle.panelGap + (fixLineHeight.map { $0 + CornerPairStyle.fixLineGap } ?? 0)
    }

    public var body: some View {
        let pair = HStack(alignment: .bottom, spacing: CornerPairStyle.pairGap) {
            chip    // (the caller publishes its frame — the source's "setupChip")
            split   // (… and the source's "latticeSplit")
        }
        if CornerPairStyle.controlPanelInLayout {
            VStack(alignment: .trailing, spacing: CornerPairStyle.panelGap) { measuredPanel; pair }
        } else {
            let lift = Self.panelLift(fixLineHeight: fixLine == nil || CornerPairStyle.controlPanelBehindFixLine ? nil : fixLineHeight)
            pair.overlay(alignment: .bottomTrailing) {
                if let fixLine {
                    fixLine
                        .background(GeometryReader { g in
                            Color.clear.onAppear { fixLineHeight = g.size.height }
                                .onChange(of: g.size.height) { fixLineHeight = $0 }
                        })
                        .background(CornerPairStyle.publish("cornerFixLine"))
                        .offset(y: -(PageChrome.actionButton + CornerPairStyle.panelGap))
                }
            }
            .overlay(alignment: .bottomTrailing) {
                measuredPanel.offset(y: -(PageChrome.actionButton + lift))
            }
            // ★ B10: where the panel's foot sits (global y), measured with the panel shut too — its room is known before it opens
            .background(GeometryReader { g in
                let foot = g.frame(in: .global).maxY - PageChrome.actionButton - lift
                Color.clear.onAppear { geometry.noteFoot(foot) }.onChange(of: foot) { geometry.noteFoot($0) }
            }.allowsHitTesting(false))
        }
    }

    /// The panel measured (its drawn height, for a player's keep-out). (Which panel is read when the measure lands, and the
    /// reader is re-made for each panel, so a new panel measures at once.)
    @ViewBuilder private var measuredPanel: some View {
        let geometry = self.geometry, open = self.open
        panel.background(GeometryReader { g in
            Color.clear
                .onAppear { geometry.notePanel(g.size.height, for: open); geometry.noteCornerPanel(g.frame(in: .global)) }
                .onChange(of: g.size.height) { geometry.notePanel($0, for: open) }
                // ★ B10: the role picker keeps clear of it. Never cleared on disappear: a new panel's reader appears BEFORE
                // the old one disappears, so a clear landed last and lost the open panel (the B10 trace); the reader of the
                // page counts it only while its panel is open.
                .onChange(of: g.frame(in: .global)) { geometry.noteCornerPanel($0) }
        }.id(open).allowsHitTesting(false))
    }
}

/// The pair's shared looks (DS tokens only).
enum CornerPairStyle {
    /// Test control only: the panels placed IN layout (the bar would measure them — the defect the overlay avoids).
    @MainActor static var controlPanelInLayout = false
    /// RED CONTROL (CornerAboveFixLineTests): the panel ignores the fix line (today's place: behind it).
    @MainActor static var controlPanelBehindFixLine = false
    static let pairGap: CGFloat = PageChrome.gap
    static let panelGap: CGFloat = PageChrome.gap
    /// §4.19: the panel's foot sits 8 pt above the fix line.
    static let fixLineGap: CGFloat = 8

    /// A panel's glass: Surface.panel, radius 22, the panel hairline; its body scrolls past `maxHeight`.
    static func panel<C: View>(width: CGFloat, maxHeight: CGFloat, @ViewBuilder _ content: () -> C) -> some View {
        ScrollView(.vertical, showsIndicators: false) {
            content().frame(maxWidth: .infinity, alignment: .leading)
        }
        .frame(maxHeight: max(0, maxHeight - 2 * DS.Space.m))
        .fixedSize(horizontal: false, vertical: true)
        .padding(.horizontal, DS.Space.ml).padding(.vertical, DS.Space.m)
        .frame(width: width, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: DS.Radius.panel, style: .continuous).fill(DS.Surface.panel.color)
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panel, style: .continuous).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: DS.Radius.panel, style: .continuous))
        .dsShadow(DS.Shadow.panel)
        // ★ B2 (U12, U16): the open panel's frame reaches the page — the notification lane keeps clear of it
        .background(publish("cornerPanel"))
    }

    /// A 44 × 44 icon button (fold, back, dismiss).
    static func x44(_ icon: String, label: String, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: icon).font(.system(size: 15, weight: .semibold))
                .foregroundStyle(DS.Color.textSecondary.color)
                .frame(width: 44, height: 44)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label)
        .accessibilityIdentifier(id)
    }

    /// A small bordered button ("Change", "Show the fix"), 44 tall to the finger.
    static func small(_ title: String, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title).font(.system(size: 13, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color)
                .padding(.horizontal, DS.Space.m)
                .frame(height: 36)
                .background(RoundedRectangle(cornerRadius: 12).fill(DS.Color.fillSubtle.color)
                    .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1)))
                .frame(minWidth: 44, minHeight: 44)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(id)
    }

    /// A fix button (the first one filled).
    static func big(_ title: String, primary: Bool, id: String, accent: Color = DS.Color.accent.color, onAccent: Color = .white,
                    action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title).font(.system(size: 14, weight: .semibold))
                .foregroundStyle(primary ? onAccent : DS.Color.textPrimary.color)
                .lineLimit(1).minimumScaleFactor(0.8)
                .padding(.horizontal, DS.Space.l)
                .frame(minWidth: 44, minHeight: 44)
                .background(Capsule().fill(primary ? accent : DS.Color.chipSolid.color))
                .overlay(CornerPairStyle.secondaryEdge(primary))   // a secondary fix reads as a button
                .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(id)
    }

    /// A secondary button wears the strong hairline (small's, the mockup's outlined buttons); the first, filled one needs none.
    static let secondaryEdgeWidth: CGFloat = 1
    @ViewBuilder static func secondaryEdge(_ primary: Bool) -> some View {
        if !primary { Capsule().strokeBorder(DS.Color.strokeStrong.color, lineWidth: secondaryEdgeWidth) }
    }

    /// The frame a view publishes for the hosted tests and the keep-outs (ChromeKeepOutKey, global).
    static func publish(_ key: String) -> some View {
        GeometryReader { g in Color.clear.preference(key: ChromeKeepOutKey.self, value: [key: g.frame(in: .global)]) }
            .allowsHitTesting(false)
    }
}
