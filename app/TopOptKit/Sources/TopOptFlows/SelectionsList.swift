// SelectionsList — the quiet Selections list (B1 "on the face"): a header, one line per group, the picked group open.
//
// Lifted from #362 (claude/flexible-screens) at b472880b, app/TopOptKit/Sources/TopOptFlows/FlexibleSelectionsList.swift, as a
// neutral shared component (reviewer ruling 2026-10-24 07:30). #362 swaps its Flexible* copy for this one on its next sync of
// #354.
//
// Copied, not redesigned. What changed from the source, and only that:
//   * FlexibleSelectionsSummary → SelectionsSummary, FlexibleSelectionsList → SelectionsList, FlexibleStateGlyph → StateGlyph,
//     FlexibleRoleGlyphs → RoleGlyphs, FlexibleInfoButton → InfoButton, FlexibleDeleteConfirm → DeleteConfirm,
//     FlexibleSummaryLabel → SummaryLabel, FlexibleKeepOutKey → ChromeKeepOutKey, FlexibleCancelInPlace → CancelInPlace;
//   * what the list asked of FlexibleMainStage is parameters: the picked group, the trash's ask, pick / ask / confirm /
//     cancel, a group's lock, whether it reads "Lattice", a Load's weight line, and the frame note (the source:
//     main.facePick, main.faceUI.deleteAsk, main.pickGroup, main.askDelete, main.confirmDelete, FlexibleFaceCommits.isLocked
//     / .readsLattice, FlexibleFaceChip.loadWeight, main.chromeGeometry.noteSelections);
//   * the picked group's rows are the caller's (`rows`) — the source drew them with FlexNumberBox, FlexibleFacePick,
//     FlexibleFaceCommits.setDepth / setExpand, FlexibleLinkRow, FlexibleHandleCaption and the (i), all Flexible's; so
//     `depthSpec` / `expandSpec` / `spec` / `box` (FlexNumberSpec) are not lifted; the rows' column numbers are;
//   * InfoButton takes the face's name and the chip state (the source read them through FlexibleMainStage);
//   * the words are SelectionsCopy's (copied from FlexibleSelectionsCopy); the number format is SelectionsSummary.format
//     (copied from FlexibleWeightUnit.number, which FlexNumberSpec.format called); the lattice tint is StateGlyph.latticeTint
//     (FlexibleStageStyle.facePrismToken's RGBA — #354's own ramp mid violet, WorkspacePlaceholder.latticeRegionTint(.include));
//   * the accessibility ids take `idPrefix` (the source's "flexible" gives its ids back).
//
// ★ HIS WORDS (img6, 2026-10-14): "We need to figure out a fix of the selections modal. Remove regions … Remove "Keep Clear"
// at the top … Figure out a better designed way to set each face to be latticed/solid/off and have its depth/expand value."
//   * the header: chevron + "Selections" + the count, and nothing else; a tap minimises it to the pill "› Selections 3";
//   * one quiet line per group (44 pt): swatch, name, role glyph (a Load adds its weight, read-only), the summary
//     ("▦ 2 · 25 mm", "▦ 2 · 20–25 mm", "▦ 1 ■ 1", "■ 1 · 10 mm", "—"), a lock only when locked, and the TRASH (it confirms:
//     [Cancel] on the trash, the question with [Delete] in the header's place); a tap = the whole group picked;
//   * ONLY the picked group opens (its rows: the caller's);
//   * empty: "Tap a face on the model to start."
//
// B3 (Topology, 2026-10-24) — ADDITIONS ONLY, defaulted so the list draws as lifted: `summary` (the line's text — Topology's
// role / weight / mm instead of the lattice ▦ / ■ summary), the EYE (`isHidden` + `toggleEye`; view-only, GroupViewState) and
// the trash's question (`ask`; Topology deletes "from every stage").

import SwiftUI
import Combine
import TopOptDesign
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// The list's and the chip's words (copied from FlexibleSelectionsCopy at b472880b, unchanged).
public enum SelectionsCopy {
    public static func joinLabel(_ group: String) -> String { "Add to \(group) as lattice" }
    /// ONE line of ≤ 44 characters whatever name he typed — the name stays on the group's line right above the question.
    public static func deleteAsk(_ name: String) -> String {
        let s = "Delete \(name) here and in Topology?"
        return s.count <= 44 ? s : "Delete this group here and in Topology?"
    }
    public static let delete = "Delete"
    public static let cancel = "Cancel"
    public static let mixed = "mixed"
    public static let empty = "Tap a face on the model to start."
    public static func kindWord(_ k: NewFaceKind) -> String {
        switch k {
        case .lattice: return "Lattice"
        case .anchor: return "Anchor"
        case .load: return "Load"
        case .protect: return "Protect"
        case .keepClear: return "Keep clear"
        }
    }
}

public enum SelectionsSummary {
    /// The group line's summary: what its faces are (Lattice ▦ / Solid ■) and how deep.
    @MainActor
    public static func summary(project p: ProjectModel, group g: SelectionGroup) -> String {
        var lat: [Double] = [], sol: [Double] = []
        for r in p.latticeSelectableRefs(g) {
            switch p.latticeSelectableRole(r, in: g.id) {
            case .include: lat.append(p.latticeSlabDepthMM(r, in: g.id))
            case .exclude: sol.append(p.latticeSlabDepthMM(r, in: g.id))
            case nil: break
            }
        }
        func range(_ v: [Double]) -> String {
            let lo = v.min() ?? 0, hi = v.max() ?? 0
            let a = format((lo * 10).rounded() / 10, decimals: 1), b = format((hi * 10).rounded() / 10, decimals: 1)
            return a == b ? "\(a) mm" : "\(a)–\(b) mm"
        }
        if !lat.isEmpty, !sol.isEmpty { return "▦ \(lat.count) ■ \(sol.count)" }
        if !lat.isEmpty { return "▦ \(lat.count) · \(range(lat))" }
        if !sol.isEmpty { return "■ \(sol.count) · \(range(sol))" }
        return "—"
    }

    /// One value when every face agrees (to 0.1 mm), else nil ("mixed").
    public static func common(_ v: [Double]) -> Double? {
        guard let f = v.first else { return nil }
        return v.allSatisfy { abs($0 - f) < 0.05 } ? f : nil
    }

    /// A number with at most `decimals` places, its trailing zeros dropped ("25", "20.5"). (Copied from FlexibleWeightUnit.number.)
    public static func format(_ v: Double, decimals: Int) -> String {
        guard v.isFinite else { return "—" }
        let p = pow(10, Double(max(0, decimals)))
        let r = (v * p).rounded() / p
        if decimals <= 0 || abs(r - r.rounded()) < 0.5 / p { return String(Int(r.rounded())) }
        var s = String(format: "%.\(decimals)f", r)
        while s.hasSuffix("0") { s.removeLast() }
        if s.hasSuffix(".") { s.removeLast() }
        return s
    }
}

/// ★ load scenarios (reviewer 2026-10-26 13:22): a folder of lines — its header row, the groups listed under it, and a tail
/// (lines under its groups). The list draws folders in place of the plain list when it is handed them.
public struct SelectionsFolder: Identifiable {
    public let id: UUID
    public let header: AnyView
    public let groups: [SelectionGroup]
    public let tail: AnyView?
    /// A control at the end of a group's line IN THIS FOLDER (an anchor's switch for this scenario).
    public let accessory: (SelectionGroup) -> AnyView?
    /// ★ B3 (R5): the scenario the part shows. Only its folder's line of a group reads as selected or open (a shared anchor is
    /// listed in every folder), and its header takes the selected look while no group is picked (`headerSelected`).
    public var shown = false
    public var headerSelected = false
    /// ★ B3 (R5): a line of this folder was tapped (its name or its open button), before the list's own pick / open.
    public var select: ((UUID) -> Void)? = nil
    /// ★ B3 (O3): a line that is off in this folder's scenario (an anchor switched off here) dims.
    public var dim: (UUID) -> Bool = { _ in false }
    public init(id: UUID, header: AnyView, groups: [SelectionGroup], tail: AnyView? = nil,
                accessory: @escaping (SelectionGroup) -> AnyView? = { _ in nil }) {
        self.id = id; self.header = header; self.groups = groups; self.tail = tail; self.accessory = accessory
    }
}

/// ★ HOW TALL THE OPEN LIST MAY GROW (his iPad 2026-10-26: "make the Selections modal get much bigger than its maximum").
/// The workspace sets it from the screen (WorkspacePanelPlacement); a list that is not told keeps 420 pt.
/// ★ B2 (U10): each shown group line's middle in the list's scroll view.
private struct SelectionsLineMidKey: PreferenceKey {
    static let defaultValue: [UUID: CGFloat] = [:]
    static func reduce(value: inout [UUID: CGFloat], nextValue: () -> [UUID: CGFloat]) { value.merge(nextValue()) { $1 } }
}

private struct SelectionsListMaxHeightKey: EnvironmentKey { static let defaultValue: CGFloat = SelectionsList.maxListHeight }
/// ★ his iPad 11-09 (2.5): the lowest the panel's foot may reach, in the window (global y) — nil: no floor.
private struct SelectionsPanelFloorKey: EnvironmentKey { static let defaultValue: CGFloat? = nil }
extension EnvironmentValues {
    var selectionsListMaxHeight: CGFloat {
        get { self[SelectionsListMaxHeightKey.self] }
        set { self[SelectionsListMaxHeightKey.self] = newValue }
    }
    /// ★ his iPad 11-09 (2.5): "the modal stops ABOVE the hint bubbles, with a buffer so it doesn't feel crowded". The page
    /// sets it (WorkspacePanelPlacement: its band's foot, less what its column stacks under the panel); the list then gives
    /// its rows only what is left between its own top, its header and footer (measured), and this floor.
    var selectionsPanelFloor: CGFloat? {
        get { self[SelectionsPanelFloorKey.self] }
        set { self[SelectionsPanelFloorKey.self] = newValue }
    }
}

/// ★ his iPad 11-09 (2.5): the Selections panel's frame in the window, for the column that holds it (what sits under it).
struct SelectionsPanelFrameKey: PreferenceKey {
    static let defaultValue: CGRect? = nil
    static func reduce(value: inout CGRect?, nextValue: () -> CGRect?) { if let n = nextValue() { value = n } }
}

public struct SelectionsList: View {
    @ObservedObject var project: ProjectModel
    @Binding var collapsed: Bool
    /// ★ his 11-22 (img 44): minimised beside the Topology pill — both pills one width (MinimisedPills).
    @Environment(\.minimisedPillWidth) private var pairedPillWidth
    /// The picked group (its line tinted, its rows open).
    let picked: UUID?
    /// The trash's ask in the list (nil: none).
    let deleteAsk: UUID?
    let isLocked: (UUID) -> Bool
    let readsLattice: (UUID) -> Bool
    let loadWeight: (UUID) -> String?
    let pick: (UUID) -> Void
    let askDelete: (UUID) -> Void
    let confirmDelete: () -> Void
    let cancelDelete: () -> Void
    let noteFrame: (CGRect?) -> Void
    let idPrefix: String
    /// The picked group's rows, under its line.
    let rows: (SelectionGroup) -> AnyView
    let summary: ((SelectionGroup) -> String)?
    let isHidden: (UUID) -> Bool
    let toggleEye: ((UUID) -> Void)?
    let ask: ((String) -> String)?
    /// ★ Folders (nil: the plain list), a control at the end of a group's line (nil: none), and a footer PINNED under the
    /// scroll — never scrolled away — while the list is open (reviewer 2026-10-26 13:22: "+ Add a load scenario").
    var folders: [SelectionsFolder]? = nil
    /// ★ his iPad 2026-10-27 (note 5): the groups that belong to no folder (keep clear, plain groups), listed after them.
    var looseGroups: [SelectionGroup] = []
    var lineAccessory: (SelectionGroup) -> AnyView? = { _ in nil }
    var footer: AnyView? = nil
    /// ★ his iPad 14:13: an open/close button on each group's line; an open group shows its rows without being picked.
    /// nil: no button (the picked group alone shows its rows, as before).
    var isOpen: ((UUID) -> Bool)? = nil
    var toggleOpen: ((UUID) -> Void)? = nil
    /// ★ his ask 11-13 (Topology like Lattice): false = a picked group's rows close on its chevron and it stays picked.
    var pickedStaysOpen = true
    /// ★ his ask: the list's height, set by dragging the corner grip (nil: as tall as its rows, up to the screen — the corner's
    /// double tap, his 11-23). No binding: the corner sets the width only.
    var chosenHeight: Binding<CGFloat?>? = nil
    /// ★ B6 s1b: a section heading the groups (nil: none).
    var lead: AnyView? = nil
    /// ★ B6 s3a: a section after the groups (Lattice Setup's zones), the list empty or not (nil: none).
    var tail: AnyView? = nil
    /// ★ B6 s1b (mockup #lat-setup-face-row): the selected look on the group's LINE only, and only while this says so (a
    /// picked face row under it wears its own); nil: on the line and its rows together, as Topology's.
    var lineLook: ((UUID) -> Bool)? = nil
    @Environment(\.selectionsListMaxHeight) private var maxHeight
    @Environment(\.selectionsPanelFloor) private var panelFloor
    /// ★ his iPad 11-09 (2.5): the panel's top in the window, and its height less the list's (header, sections, footer).
    @State private var panelTopY: CGFloat? = nil
    @State private var chromeHeight: CGFloat = 0
    /// ★ his iPad 11-07 (3b): the list's eye sweep (Lattice Setup's list only).
    @StateObject private var sweep = EyeSweep()
    /// ★ his 11-22: the panel's width and its columns, remembered (every stage's list reads the same).
    @ObservedObject private var layout = SelectionsLayout.shared
    /// ★ his iPad notes 11-23 (img 2): the name being renamed, kept in view above the keyboard.
    @ObservedObject private var renaming = RenameInPlace.shared
    @State private var cornerFrom: (width: CGFloat, height: CGFloat)? = nil
    @State private var columnFrom: CGFloat? = nil

    public init(project: ProjectModel, collapsed: Binding<Bool>, picked: UUID?, deleteAsk: UUID?,
                isLocked: @escaping (UUID) -> Bool = { _ in false }, readsLattice: @escaping (UUID) -> Bool = { _ in false },
                loadWeight: @escaping (UUID) -> String? = { _ in nil }, pick: @escaping (UUID) -> Void,
                askDelete: @escaping (UUID) -> Void, confirmDelete: @escaping () -> Void, cancelDelete: @escaping () -> Void,
                noteFrame: @escaping (CGRect?) -> Void = { _ in }, idPrefix: String = "stage",
                rows: @escaping (SelectionGroup) -> AnyView = { _ in AnyView(EmptyView()) },
                summary: ((SelectionGroup) -> String)? = nil, isHidden: @escaping (UUID) -> Bool = { _ in false },
                toggleEye: ((UUID) -> Void)? = nil, ask: ((String) -> String)? = nil) {
        self.project = project; self._collapsed = collapsed; self.picked = picked; self.deleteAsk = deleteAsk
        self.isLocked = isLocked; self.readsLattice = readsLattice; self.loadWeight = loadWeight
        self.pick = pick; self.askDelete = askDelete; self.confirmDelete = confirmDelete; self.cancelDelete = cancelDelete
        self.noteFrame = noteFrame; self.idPrefix = idPrefix; self.rows = rows
        self.summary = summary; self.isHidden = isHidden; self.toggleEye = toggleEye; self.ask = ask
    }

    /// The same list with folders, a line accessory and a pinned footer (load scenarios on Topology).
    func scenarioHooks(folders: [SelectionsFolder]?, loose: [SelectionGroup] = [], lineAccessory: @escaping (SelectionGroup) -> AnyView?,
                       footer: AnyView?) -> SelectionsList {
        var copy = self
        copy.folders = folders; copy.looseGroups = loose; copy.lineAccessory = lineAccessory; copy.footer = footer
        return copy
    }

    /// ★ B6 (notes 22, 23): the same list over the Lattice stage's own groups.
    func latticeList() -> SelectionsList {
        var copy = self
        copy.usesLatticeList = true
        return copy
    }

    /// ★ B6 s1b (design-system §4.3 "Body: sections, each with a 12 pt overline"): a section heading the groups (Lattice
    /// Setup's "FACES N · + New group"), drawn under the header, empty list or not; and a disclosure on each group's line.
    /// ★ TO Settings page (his 11-30 ~03:20): Topology attaches its DESIGN BOXES here as the `tail`, with no lead and its own
    /// line look (nil: on the line and its rows together, as Topology's).
    func latticeSections(lead: AnyView? = nil, tail: AnyView? = nil, footer: AnyView? = nil, isOpen: @escaping (UUID) -> Bool,
                         toggleOpen: @escaping (UUID) -> Void, lineLook: ((UUID) -> Bool)? = nil) -> SelectionsList {
        var copy = self
        copy.lead = lead; copy.tail = tail; copy.isOpen = isOpen; copy.toggleOpen = toggleOpen; copy.lineLook = lineLook
        if let footer { copy.footer = footer }   // ★ B6 s3b: Start from, pinned
        return copy
    }

    /// The same list with an open/close button per group and a resize grip (Topology, his iPad 2026-10-26).
    func openAndResize(isOpen: @escaping (UUID) -> Bool, toggleOpen: @escaping (UUID) -> Void,
                       height: Binding<CGFloat?>, pickedStaysOpen: Bool = true) -> SelectionsList {
        var copy = self
        copy.isOpen = isOpen; copy.toggleOpen = toggleOpen; copy.chosenHeight = height; copy.pickedStaysOpen = pickedStaysOpen
        return copy
    }

    /// ★ his 11-22: Lattice Setup's list resizes too (its height, remembered); the binding nil = as tall as its rows.
    func resizable(height: Binding<CGFloat?>) -> SelectionsList {
        var copy = self
        copy.chosenHeight = height
        copy.heightRemembered = true
        return copy
    }
    /// ★ his iPad notes 11-23 ("dragging it around does nothing UNTIL I tap the corner icon"): Lattice Setup's height is read
    /// where it is kept (SelectionsLayout), never through the binding: a binding made by the page holds the value it had when
    /// the page last drew, so a drag that only redrew this list drew the old height until something redrew the page.
    private var heightRemembered = false
    /// His height for the list (nil: fitted to its rows).
    private var chosenValue: CGFloat? { heightRemembered ? layout.latticeHeight : chosenHeight?.wrappedValue }

    /// How far a scenario folder's groups sit in from the folder row.
    static let folderIndent: CGFloat = 20
    static let lineHeight: CGFloat = 44
    /// ★ B2 (U3, design-system §1 / §4.4): a group row is 48 pt (folder, header and setting rows stay 44).
    static let groupLineHeight: CGFloat = 48
    static let captionsHeight: CGFloat = 20
    static let maxListHeight: CGFloat = 420
    /// The most the open list draws (its header, the divider, 420 pt of lines) — a face chip's second tier keeps out of the
    /// list's whole reach (FaceChipLayout.listReach).
    /// (The Flexible list keeps 420 pt; Topology's taller list is kept out by its MEASURED frame, which the chip reads too.)
    static let maxDrawnHeight: CGFloat = lineHeight + 1 + maxListHeight + 4
    /// The open rows' columns, measured to fit the 348 pt panel — 24 in, the glyph, the name (never cut), two 80 pt boxes,
    /// the 44 pt (i), 12 out.
    static let boxWidth: CGFloat = 80
    static let rowSpacing: CGFloat = 6
    static let rowLeading: CGFloat = 24
    static let rowTrailing: CGFloat = 12
    @State private var contentHeight: CGFloat = 0
    /// ★ B2 (U10): each shown group line's middle in the list's scroll view (0 = the list's visible top).
    @State private var lineMids: [UUID: CGFloat] = [:]

    /// ★ B6 s3a: the Lattice stage's zones are their own section (`tail`), never group lines.
    private var groups: [SelectionGroup] { usesLatticeList ? project.latticeFaceGroups : project.selection.groups }
    /// ★ B6: the Lattice stage's list (`latticeList()`), else Topology's.
    private var usesLatticeList = false

    public var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            // ★ B2 (note 6): the trash's ask is a card under its group's line (DeleteConfirm); the header keeps its line. (The red
            // control: the old ask — one square-tinted line in the header's place.)
            if !collapsed, DeleteConfirm.controlOldHeaderLine, let id = deleteAsk, let g = groups.first(where: { $0.id == id }) {
                DeleteConfirm(name: g.name, delete: confirmDelete, oneLine: true, idPrefix: idPrefix, ask: ask)
                    .frame(height: Self.lineHeight)
            } else {
                // ★ his 11-22: "handles to expand or shrink the different columns" — in the header's line (never a strip
                // that cuts into the panel), over the line between the names and their values
                header.overlay(alignment: .leading) { if !collapsed, !groups.isEmpty { columnHandle } }
            }
            if !collapsed {
                Divider().overlay(DS.Color.strokeSubtle.color)
                if let lead { lead }
                if groups.isEmpty, folders == nil {
                    Text(SelectionsCopy.empty)
                        .font(.system(size: 13)).foregroundStyle(DS.Color.textTertiary.color)
                        .padding(DS.Space.l)
                        .accessibilityIdentifier("\(idPrefix)-sel-empty")
                } else {
                    // as tall as its rows, scrolling past 420 (a 420 pt scroll view with three short lines was a tall empty panel)
                    ScrollViewReader { reader in
                        ScrollView {
                            VStack(spacing: 0) {
                                if let folders {
                                    ForEach(folders) { f in
                                        f.header.modifier(SelectedRowLook(on: f.headerSelected, outlineKey: "selOutline-folder-\(f.id.uuidString)"))
                                        // ★ his iPad 14:13: the folder's contents sit tabbed in, a guide line down their edge
                                        VStack(spacing: 0) {
                                            ForEach(f.groups) { g in section(g, accessory: f.accessory, folder: f) }
                                            if let t = f.tail { t }
                                        }
                                        .padding(.leading, Self.folderIndent)
                                        .overlay(alignment: .leading) {
                                            Rectangle().fill(DS.Color.strokeSubtle.color).frame(width: 1)
                                                .padding(.leading, Self.folderIndent / 2 + 6).padding(.vertical, 4)
                                        }
                                    }
                                    ForEach(looseGroups) { g in section(g) }
                                } else {
                                    ForEach(groups) { g in section(g) }
                                }
                            }
                                .padding(.vertical, DS.Space.xs)
                                .background(GeometryReader { g in
                                    Color.clear.onAppear { contentHeight = g.size.height }
                                        .onChange(of: g.size.height) { h in contentFollowed(h) }
                                })
                                .environment(\.eyeSweepInScroll, true)   // ★ 3b: these eyes are the scroll's targets
                        }
                        .coordinateSpace(name: Self.scrollSpace)
                        .onPreferenceChange(SelectionsLineMidKey.self) { lineMids = $0 }
                        .frame(height: listHeight)
                        // ★ his iPad 11-07 (3b): the sweep's scroll view — its frame, and a row brought in at its edge
                        .background(GeometryReader { g in
                            Color.clear.onAppear { sweep.visible = g.frame(in: .global) }
                                .onChange(of: g.frame(in: .global)) { sweep.visible = $0 }
                        }.allowsHitTesting(false))
                        .onAppear {
                            sweep.scrollTo = { key, dir in
                                withAnimation(.linear(duration: EyeSweep.tickSeconds)) {
                                    reader.scrollTo(EyeSweep.scrollID(key), anchor: dir > 0 ? .bottom : .top)
                                }
                            }
                        }
                        // ★ B2 (U10): nothing hidden below the fold — "n more ⌄" on the list's foot; a tap scrolls them in
                        // (★ 11-23: never over a name being renamed)
                        .overlay(alignment: .bottom) { if !renamesHere { moreCue(reader) } }
                        .background(publish("selectionsRows"))   // the rows' window (the hosted tests')
                        // ★ his iPad notes 11-23 (img 2: "When I attempted to rename a group, it didn't even show. The asset being
                        // named should be front and centre"): the keyboard shortens the list to its floor, so the row being
                        // renamed is brought to the list's middle as the rename starts, and again as the list shortens under it
                        .onReceive(renaming.$key) { key in keepRenameInView(key, reader) }
                        // ★ release 30 (his 12-09, img 1: "When tapping on the "+" it should always centre the new load in the
                        // Selections modal"): a row asked for (a new load's) and a new group's line come to the list's middle
                        .onReceive(SelectionsScroll.shared.ask) { id in centre(id, reader) }
                        .onChange(of: groups.map(\.id)) { ids in
                            if let new = ids.last(where: { lineMids[$0] == nil }) { centre(Self.lineScrollID(new), reader) }
                        }
                        .onChange(of: listHeight) { _ in keepRenameInView(renaming.key, reader) }
                    // a card under the panel's lowest lines never opens out of sight
                    .onChange(of: deleteAsk) { id in
                        guard let id else { return }
                        DispatchQueue.main.async { withAnimation(.easeOut(duration: 0.2)) { reader.scrollTo(Self.askScrollID(id)) } }
                    }
                    }
                }
                if let tail { tail }   // ★ B6 s3a
                // ★ his iPad notes 11-23 (img 1, 2): no grip under the list ("dragging it around does nothing UNTIL I tap the
                // corner icon ... Remove it"): the corner grip sizes the panel, its double tap fits it to what it holds
                if let footer {
                    Divider().overlay(DS.Color.strokeSubtle.color)
                    footer
                }
            }
        }
        .environment(\.dsRowValueWidth, layout.valueWidth)   // ★ his 11-22: every row's value in the handle's column
        .overlay(alignment: .bottomTrailing) { if !collapsed { cornerGrip } }   // ★ his 11-22: the whole panel's size
        .frame(width: collapsed ? pairedPillWidth : listWidth, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: DS.Radius.panel).fill(DS.Surface.panel.color)
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panel).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .dsShadow(DS.Shadow.panel)
        .background(GeometryReader { g in
            Color.clear
                .preference(key: ChromeKeepOutKey.self, value: ["selectionsList": g.frame(in: .global)])
                .preference(key: SelectionsPanelFrameKey.self, value: g.frame(in: .global))   // ★ 11-09 (2.5)
                .onAppear { noteFrame(g.frame(in: .global)); measured(g.frame(in: .global)) }
                .onChange(of: g.frame(in: .global)) { noteFrame($0); measured($0) }
        }.allowsHitTesting(false))
        .onDisappear { noteFrame(nil) }
        // ★ his iPad 11-07 (3b): press an eye and drag — the list sweeps its eye column (EyeSweep)
        // ★ Loads and lists §4 (his "No, turn it on for Flexible too"): every list, Topology's too
        .environment(\.eyeSweep, sweep)
        .onAppear { if usesLatticeList, EyeSweep.recordLive { EyeSweep.live = sweep } }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("\(idPrefix)-selections-list")
    }

    // MARK: the header — the chevron, "Selections", the count; nothing else

    private var header: some View {
        Button { collapsed.toggle() } label: {
            HStack(spacing: DS.Space.s) {
                Image(systemName: collapsed ? "chevron.right" : "chevron.down")
                    .font(.system(size: 12, weight: .bold)).foregroundStyle(DS.Color.textPrimary.opacity(0.7).color)
                Text("Selections").dsStyle(DS.TypeScale.bodyStrong).fontWeight(.bold).foregroundStyle(DS.Color.textPrimary.color)
                if collapsed || !groups.isEmpty {
                    if !collapsed || pairedPillWidth != nil { Spacer(minLength: DS.Space.s) }   // ★ 11-22: the count at the pill's end
                    Text("\(groups.count)").font(.system(size: 13, weight: .semibold)).monospacedDigit()
                        .foregroundStyle(DS.Color.textTertiary.color)
                        .accessibilityIdentifier("\(idPrefix)-sel-count")
                } else if !collapsed { Spacer(minLength: 0) }
            }
            .padding(.horizontal, DS.Space.l)
            .frame(height: Self.lineHeight)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .background(publish("selHeader"))
        .accessibilityLabel(collapsed ? "Selections, \(groups.count). Open" : "Minimise Selections")
        .accessibilityIdentifier(collapsed ? "\(idPrefix)-sel-pill" : "\(idPrefix)-sel-header")
    }

    // MARK: one group

    @ViewBuilder private func section(_ g: SelectionGroup, accessory: ((SelectionGroup) -> AnyView?)? = nil,
                                      folder: SelectionsFolder? = nil) -> some View {
        // ★ B3 (R5): in a folder, only the shown scenario's line is the picked / open one
        let here = folder?.shown ?? true
        let isPicked = picked == g.id && here
        VStack(alignment: .leading, spacing: 0) {
            groupLine(g, picked: isPicked, accessory: accessory, folder: folder)
                .background(GeometryReader { geo in
                    Color.clear.preference(key: SelectionsLineMidKey.self, value: [g.id: geo.frame(in: .named(Self.scrollSpace)).midY])
                })
                .background { if let folder { publish("selLine-\(folder.id.uuidString)-\(g.id.uuidString)") } }
                // ★ B6 s1b: the line alone wears the look (Lattice Setup)
                .modifier(SelectedRowLook(on: lineLook != nil && isPicked && lineLook?(g.id) == true,
                                          outlineKey: "selOutline-\(g.id.uuidString)", oldBar: g.color))
            if deleteAsk == g.id, here, !DeleteConfirm.controlOldHeaderLine { deleteConfirm(g) }
            if (pickedStaysOpen && isPicked) || (isOpen?(g.id) == true && here) {
                rows(g).background(publish("selRows-\(g.id.uuidString)"))   // the hosted tests: this group's rows are open
            }
        }
        // ★ B2 (round 1, R2.3 / R4, design-system §4.4): a selected row reads as selected at a glance — the fill, the 3 pt
        // accent bar and a 1.5 pt accent outline inset 4 pt; every row is its own line, a hairline under it
        .modifier(SelectedRowLook(on: lineLook == nil && isPicked, outlineKey: "selOutline-\(g.id.uuidString)", oldBar: g.color))
        .overlay(alignment: .bottom) {
            Rectangle().fill(DS.Color.strokeSubtle.color).frame(height: 1).allowsHitTesting(false)
        }
        // ★ Loads and lists §4: hold the row, then drag it — it moves among its own folder's (or the list's) rows, saved
        .holdToReorder(g.id, key: "selGroup-\(g.id.uuidString)", space: Self.scrollSpace,
                       mids: { let s = Set(siblings(of: folder).map(\.id)); return lineMids.filter { s.contains($0.key) } },
                       order: { listOrder }, land: { moveGroup(g.id, before: $0) })
        .id(Self.lineScrollID(g.id))
    }

    /// ★ §4: the rows a row moves among — its folder's, the loose ones after the folders, or the whole list's.
    private func siblings(of folder: SelectionsFolder?) -> [SelectionGroup] {
        if let folder { return folder.groups }
        return folders != nil ? looseGroups : groups
    }

    /// ★ §4: the saved order of this list's groups (the Lattice stage's own, or Topology's).
    private var listOrder: [UUID] { (usesLatticeList ? project.latticeList.groups : project.selection.groups).map(\.id) }

    private func moveGroup(_ id: UUID, before: UUID?) {
        if usesLatticeList { var l = project.latticeList; l.moveGroup(id, before: before); project.latticeList = l }
        else { project.selection.moveGroup(id, before: before) }
    }

    /// RED CONTROL (SelectedRowHostedTests): today's look — a faint fill and the group-colour bar, no outline.
    @MainActor static var controlOldSelectedLook = false
    /// ★ B3 (O3): how faint a line that is off in its folder's scenario reads.
    static let offHereOpacity: Double = 0.5
    /// The selected row's outline (§4.4, round 1).
    static let outlineInset: CGFloat = 4
    static let outlineWidth: CGFloat = 1.5
    static let outlineRadius: CGFloat = 10

    // MARK: ★ B2 (U10, design-system §4.3): the overflow cue

    static let scrollSpace = "selectionsScroll"
    static func lineScrollID(_ id: UUID) -> String { "selLine-\(id.uuidString)" }
    /// The cue's look: a 28 pt bar on the list's foot (its target the finger's 44 pt, reaching up over the list).
    static let cueHeight: CGFloat = 28

    /// ★ his iPad notes 11-23: a rename under way (the name being renamed is the one thing to see): the "more" cue keeps off it.
    private var renamesHere: Bool { !Self.controlRenameHidden && renaming.key != nil }
    /// RED CONTROL (SelectionsNotes1123Tests): the row being renamed is left where it is (under the fold, behind the keyboard).
    @MainActor static var controlRenameHidden = false

    /// The field of `key` (a row of this list, if it is one) brought to the middle of the rows' window, after it is drawn.
    private func keepRenameInView(_ key: String?, _ reader: ScrollViewProxy) {
        guard let key, !Self.controlRenameHidden else { return }
        DispatchQueue.main.async {
            guard RenameInPlace.shared.key == key else { return }
            withAnimation(.easeOut(duration: 0.2)) { reader.scrollTo(RenameInPlace.scrollID(key), anchor: .center) }
        }
    }

    /// ★ Release 30: `id` brought to the middle of the rows' window, once it is drawn.
    private func centre(_ id: String, _ reader: ScrollViewProxy) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.12) {
            withAnimation(.easeOut(duration: 0.25)) { reader.scrollTo(id, anchor: .center) }
        }
    }

    /// The shown group lines whose middle lies below the list's visible foot, nearest first.
    private var linesBelow: [UUID] {
        lineMids.filter { $0.value > listHeight }.sorted { $0.value < $1.value }.map(\.key)
    }

    @ViewBuilder private func moreCue(_ reader: ScrollViewProxy) -> some View {
        let below = linesBelow
        if let next = below.first {
            Button {
                withAnimation(.easeOut(duration: 0.25)) { reader.scrollTo(Self.lineScrollID(next), anchor: .center) }
            } label: {
                VStack(spacing: 0) {
                    Spacer(minLength: 0)
                    HStack(spacing: 4) {
                        Text("\(below.count) more").font(.system(size: 12, weight: .semibold))
                        Image(systemName: "chevron.down").font(.system(size: 10, weight: .bold))
                    }
                    .foregroundStyle(DS.Color.accent.color)
                    .frame(maxWidth: .infinity).frame(height: Self.cueHeight)
                    // ★ release 30 round 2: all but opaque — the row under it never shows through ("1 more" over a Weight)
                    .background(DS.Surface.menu.color.overlay(DS.Color.accent.opacity(0.06).color))
                    .overlay(alignment: .top) { Rectangle().fill(DS.Color.strokeSubtle.color).frame(height: 1) }
                }
                .frame(height: ConfirmLayout.target)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .background(publish("selectionsMore-\(below.count)"))
            .accessibilityLabel("\(below.count) more below. Show them")
            .accessibilityIdentifier("\(idPrefix)-sel-more")
        }
    }

    private func groupLine(_ g: SelectionGroup, picked isPicked: Bool,
                           accessory folderAccessory: ((SelectionGroup) -> AnyView?)? = nil,
                           folder: SelectionsFolder? = nil) -> some View {
        let locked = isLocked(g.id)
        let accessory = folderAccessory.map { $0(g) } ?? lineAccessory(g)
        let here = folder?.shown ?? true
        let select = folder?.select
        return HStack(spacing: DS.Space.s) {
            if let toggleOpen, let isOpen {
                let open = (isOpen(g.id) && here) || (pickedStaysOpen && isPicked)
                Button { select?(g.id); toggleOpen(g.id) } label: {
                    Image(systemName: open ? "chevron.down" : "chevron.right")
                        .font(.system(size: 11, weight: .bold)).foregroundStyle(DS.Color.textTertiary.color)
                        .frame(width: 22, height: Self.lineHeight).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .background(publish("selOpen-\(g.id.uuidString)"))
                .accessibilityLabel(open ? "Close \(g.name)" : "Open \(g.name)")
                .accessibilityIdentifier("\(idPrefix)-sel-open-\(g.id.uuidString)")
            }
            let renameKey = "\(idPrefix)-sel-group-\(g.id.uuidString)"
            Button { select?(g.id); pick(g.id) } label: {
                RoundedRectangle(cornerRadius: 3).fill(g.color.color).frame(width: 12, height: 12)
                    .frame(minHeight: Self.groupLineHeight).contentShape(Rectangle())
                    .opacity(folder?.dim(g.id) == true ? Self.offHereOpacity : 1)
            }
            .buttonStyle(.plain)
            // ★ his iPad 2026-10-27 (note 2): a name is never cut off — ★ B2 (U2, his answer to Q5 2026-11-03: "We'll try
            // 1 for now"): the panel stays 348 pt and a long name WRAPS inside its row (it widened the panel, to 640)
            // ★ Loads and lists §4 (his go 2026-11-30, "Make sure these changes are app wide"): a tap on the name renames it
            RenameNameTap(name: g.name, key: renameKey) {
                Text(g.name).font(.system(size: 14, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color)
                    .lineLimit(nil).fixedSize(horizontal: false, vertical: true)
                    .padding(.vertical, Self.nameWrapPadding)
                    .frame(minHeight: Self.groupLineHeight)
                    .opacity(folder?.dim(g.id) == true ? Self.offHereOpacity : 1)
            }
            .layoutPriority(2)
            .background(publish("selName-\(g.id.uuidString)"))
            Button { select?(g.id); pick(g.id) } label: {
                HStack(spacing: DS.Space.s) {
                    RoleGlyphs(project: project, group: g.id, readsLattice: readsLattice(g.id), size: 13)
                    if let w = loadWeight(g.id) {
                        Text(w).font(.system(size: 12.5)).monospacedDigit().foregroundStyle(DS.Color.textSecondary.color).lineLimit(1)
                    }
                    Spacer(minLength: DS.Space.xs)
                    // ★ his iPad 14:13: a line with its own control (an anchor's scenario switch) gives the name the room
                    if accessory == nil {
                        SummaryLabel(summary: summary?(g) ?? SelectionsSummary.summary(project: project, group: g))
                            .frame(width: layout.valueWidth, alignment: .trailing)   // ★ his 11-22: the handle's column
                            .accessibilityIdentifier("\(idPrefix)-sel-summary-\(g.id.uuidString)")
                    }
                    if locked {
                        Image(systemName: "lock.fill").font(.system(size: 11, weight: .semibold)).foregroundStyle(DS.Color.textTertiary.color)
                    }
                }
                .padding(.vertical, Self.nameWrapPadding)
                .frame(minHeight: Self.groupLineHeight)   // ★ B2 (U2, U3): 48 pt; taller only while a long name wraps
                .contentShape(Rectangle())
                .opacity(folder?.dim(g.id) == true ? Self.offHereOpacity : 1)   // ★ B3 (O3): off in this scenario
            }
            .buttonStyle(.plain)
            .background(publish("selPick-\(g.id.uuidString)"))   // the line's pick, beside its name
            .accessibilityIdentifier("\(idPrefix)-sel-group-\(g.id.uuidString)")
            // ★ his 11-22: the group renames (the full keyboard) — ★ §4: by a tap on its name (above)
            .modifier(RenameOnHold(name: g.name, key: renameKey, rename: { renameGroup(g.id, $0) },
                                   field: false))   // ★ his 11-22 (img 42): the field covers the whole line (below)
            if let accessory { accessory }
            if let toggleEye {
                let hidden = isHidden(g.id)
                Button { toggleEye(g.id) } label: {
                    Image(systemName: GroupViewState.eyeSymbol(hidden: hidden)).font(.system(size: 14, weight: .medium))
                        .foregroundStyle((hidden ? DS.Color.textQuaternary : DS.Color.textSecondary).color)
                        .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(hidden ? "Show \(g.name)" : "Hide \(g.name) (it still counts in the run)")
                .accessibilityIdentifier("\(idPrefix)-sel-eye-\(g.id.uuidString)")
                .eyeSweep("\(idPrefix)-sel-eye-\(g.id.uuidString)", hidden: hidden, toggle: { toggleEye(g.id) })   // ★ 3b
            }
            if !locked {
                // ★ B2 (note 6): the trash stays a trash while it asks — a second tap only cancels ([Delete] is in the card, a
                // line down)
                Button { deleteAsk == g.id ? cancelDelete() : askDelete(g.id) } label: {
                    Image(systemName: "trash").font(.system(size: 14, weight: .medium))
                        .foregroundStyle(DS.Color.textSecondary.color)
                        .frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                // (the red control's old ask: [Cancel] on the trash, the question and [Delete] in the header's line)
                .modifier(CancelInPlace(asking: deleteAsk == g.id && DeleteConfirm.controlOldHeaderLine, keepKey: "deleteCancel",
                                        idPrefix: idPrefix, cancel: cancelDelete))
                .background(publish("selTrash-\(g.id.uuidString)"))
                .accessibilityLabel(ask?(g.name) ?? "Delete \(g.name), here and in Topology")
                .accessibilityIdentifier("\(idPrefix)-sel-trash-\(g.id.uuidString)")
            }
        }
        .padding(.leading, toggleOpen == nil ? DS.Space.l : DS.Space.xs).padding(.trailing, DS.Space.xs)
        // ★ his 11-22 (img 42-43): one box over the whole line while renaming — the name, its icons, the eye and the trash hidden
        .modifier(RenameField(name: g.name, key: "\(idPrefix)-sel-group-\(g.id.uuidString)", rename: { renameGroup(g.id, $0) }))
        .background(publish("selGroup-\(g.id.uuidString)"))
    }

    /// ★ B2 (note 6): the trash's ask — a card 4 pt under the group's line, its inset in from the row's sides and under it.
    private func deleteConfirm(_ g: SelectionGroup) -> some View {
        DeleteConfirm(name: g.name, delete: confirmDelete, cancel: cancelDelete, idPrefix: idPrefix, ask: ask)
            .padding(.horizontal, DeleteConfirm.cardInset).padding(.top, 4).padding(.bottom, DeleteConfirm.cardInset)
            .id(Self.askScrollID(g.id))
    }

    static func askScrollID(_ id: UUID) -> String { "deleteAsk-\(id.uuidString)" }

    /// The grip's height for a drag: the panel grows about its centre, so twice the finger; never under two lines, never past
    /// the screen's room.
    static func resized(from: CGFloat, drag: CGFloat, max cap: CGFloat) -> CGFloat {
        Swift.min(cap, Swift.max(lineHeight * 2, from + 2 * drag))
    }

    /// The most the open list may be on a canvas this tall: ★ B2 (U1, U10) PageLeftModal keeps `panelTop` above the panel and
    /// `panelBottom` below it; then the header and the pinned footer. Never under two lines. (It was never under 420 pt,
    /// which on an 11" landscape window pushed the pinned footer under the window.)
    static func screenMax(canvasHeight: CGFloat, footerReserve: CGFloat) -> CGFloat {
        Swift.max(lineHeight * 2, canvasHeight - PageChrome.panelTop - PageChrome.panelBottom - lineHeight - 2 - footerReserve)
    }

    /// Room kept under the list for its pinned footer (the add row, its (i), the safety margin) and the grip.
    static let footerReserve: CGFloat = 190

    /// As tall as its rows, up to the screen — or exactly the height he dragged it to (★ his iPad 2026-10-27, note 2: the
    /// grip "does not work": a drag past the rows did nothing, the list never grew taller than what it held).
    /// ★ his iPad 11-09 (2.5): and never past the page's floor — the panel's foot stays above the hint line.
    private var listHeight: CGFloat {
        let cap = min(maxHeight, floorCap)
        if let chosen = chosenValue { return max(Self.lineHeight * 2, min(chosen, cap)) }
        return min(cap, max(contentHeight, Self.lineHeight))
    }

    /// ★ his iPad 11-09 (2.5): the most the rows may take so the whole panel ends on the floor: the floor less the panel's
    /// top and its header, sections and footer (measured, `chromeHeight`). Lattice Setup's column is taller than Topology's
    /// guess (`footerReserve`): the Topology header over it, FACES, LATTICE ZONES with their rows, Start from — on his
    /// stand its foot ran under the hint and off the window. Never under two lines.
    var floorCap: CGFloat {
        guard let panelFloor, let top = panelTopY else { return .infinity }
        return Swift.max(Self.lineHeight * 2, panelFloor - top - chromeHeight)
    }

    /// Whether the rows' scroll view is drawn (the list open, with groups or folders).
    private var drawsRows: Bool { !collapsed && !(groups.isEmpty && folders == nil) }

    /// ★ his iPad 11-09 (2.5): the panel measured — its top, and its height less the rows' (which `listHeight` sets).
    private func measured(_ f: CGRect) {
        if panelTopY.map({ abs($0 - f.minY) > 0.5 }) ?? true { panelTopY = f.minY }
        let chrome = Swift.max(0, f.height - (drawsRows ? listHeight : 0))
        if abs(chrome - chromeHeight) > 0.5 { chromeHeight = chrome }
    }

    /// ★ B2 (U2, approved design 2026-11-02 §4.3; his answer to Q5 2026-11-03: "We'll try 1 for now, then change it up if
    /// required"): every left panel is ONE width, PageChrome.panelWidth (348 pt). His 10-27 note 2 ("the Group names are
    /// being cut off") holds by wrapping: a long name takes a second line inside its row. (The panel widened for the longest
    /// line, up to 640 pt — to go back, this is the one place.)
    var listWidth: CGFloat { PageChrome.panelWidth + layout.extraWidth }   // ★ his 11-22: wider by his corner grip

    /// The room a wrapped name keeps above and below its lines inside the row.
    static let nameWrapPadding: CGFloat = 4

    /// ★ his iPad notes 11-23: "double tapping the corner icon should set it to automatically expand/contract to fill whatever
    /// is in the Selections modal (as it expands or contracts when Groups/zones are opened)" — no chosen height: the list is as
    /// tall as its rows (up to the screen), following them as a group or zone opens or closes. A drag of the corner sets a height
    /// again (fit is left).
    func fitToContents() {
        guard let chosenHeight, chosenValue != nil else { return }
        withAnimation(DS.Motion.emphasized) { chosenHeight.wrappedValue = nil }
    }

    /// Whether the list follows its rows (no height of his: fit to contents).
    var followsContents: Bool { chosenValue == nil }

    /// The rows' height measured: fitted to them, the list grows and shrinks with them, animated (never a jump).
    private func contentFollowed(_ h: CGFloat) {
        guard abs(h - contentHeight) > 0.5 else { return }
        if followsContents { withAnimation(DS.Motion.emphasized) { contentHeight = h } } else { contentHeight = h }
    }

    private func publish(_ key: String) -> some View {
        GeometryReader { g in Color.clear.preference(key: ChromeKeepOutKey.self, value: [key: g.frame(in: .global)]) }
            .allowsHitTesting(false)
    }

    /// ★ his 11-22: a group renamed in the list it is in (Lattice Setup's own groups, or Topology's).
    private func renameGroup(_ id: UUID, _ name: String) {
        if usesLatticeList { var l = project.latticeList; l.rename(id, to: name); project.latticeList = l }
        else { project.selection.rename(id, to: name) }
    }

    /// The value column's default width before his first drag (a role word: "Protect skin").
    static let valueDefault: CGFloat = 96
    /// The rows' trailing controls (an eye and a trash, 44 pt each) and the row's own trailing inset.
    static let actionsWidth: CGFloat = 88 + 10

    /// ★ his 11-22 ("handles to expand or shrink the different columns"): one handle at the line between the names and their
    /// values; drag it left for wider values, right for wider names. It sits in its own thin strip under the header.
    private var columnHandle: some View {
        let value = layout.valueWidth ?? Self.valueDefault
        let x = listWidth - Self.actionsWidth - value - 4
        return Capsule().fill(DS.Color.textTertiary.color).frame(width: 4, height: 16)
                .frame(width: 44, height: Self.lineHeight).contentShape(Rectangle())
                .highPriorityGesture(DragGesture(minimumDistance: 2, coordinateSpace: .global)
                    .onChanged { v in
                        let from = columnFrom ?? value
                        if columnFrom == nil { columnFrom = from }
                        layout.valueWidth = SelectionsLayout.clampValue(from - v.translation.width)
                    }
                    .onEnded { _ in columnFrom = nil })
                .background(publish("selectionsColumnHandle"))
                .accessibilityLabel("Resize columns")
                .accessibilityIdentifier("\(idPrefix)-sel-columns")
                .padding(.leading, Swift.max(0, x - 22))   // laid out where it is drawn (its frame and its touch agree)
    }

    /// ★ his 11-22 ("a way to expand/shrink the width/height of the entire Selections modal"): a grip in the panel's bottom
    /// right corner — across for its width, down for its height (where the list has a height grip).
    private var cornerGrip: some View {
        Image(systemName: "arrow.up.left.and.arrow.down.right").font(.system(size: 11, weight: .semibold))
            .foregroundStyle(DS.Color.textTertiary.color)
            .frame(width: 44, height: 44).contentShape(Rectangle())
            .highPriorityGesture(DragGesture(minimumDistance: 2, coordinateSpace: .global)
                .onChanged { v in
                    let from: (width: CGFloat, height: CGFloat) = cornerFrom ?? (width: layout.extraWidth, height: listHeight)
                    if cornerFrom == nil { cornerFrom = from }
                    layout.extraWidth = SelectionsLayout.clampExtra(from.width + v.translation.width)
                    if chosenHeight != nil {
                        chosenHeight?.wrappedValue = Self.resized(from: from.height, drag: v.translation.height, max: min(maxHeight, floorCap))
                    }
                }
                .onEnded { _ in cornerFrom = nil })
            // ★ his iPad notes 11-23: a double tap fits the panel to what it holds (and keeps following it)
            .simultaneousGesture(TapGesture(count: 2).onEnded { fitToContents() })
            .background(publish("selectionsCornerGrip"))
            .accessibilityLabel("Resize Selections")
            .accessibilityIdentifier("\(idPrefix)-sel-corner")
    }
}

// MARK: - small shared pieces (the list and the chip)

/// A face's state glyph: ▦ Lattice (violet), ■ Solid (white), ⬚ Off.
struct StateGlyph: View {
    /// The lattice stage's face-prism violet (#354's density ramp mid violet).
    static let latticeTint = RGBA(124, 111, 214)
    let role: LatticeGroupRole?
    var body: some View {
        switch role {
        case .include:
            Image(systemName: "square.grid.3x3.fill").font(.system(size: 13, weight: .semibold))
                .foregroundStyle(Self.latticeTint.color)
        case .exclude:
            Image(systemName: "square.fill").font(.system(size: 12, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color)
        case nil:
            Image(systemName: "square.dashed").font(.system(size: 13)).foregroundStyle(DS.Color.textTertiary.color)
        }
    }
}

/// The group's role glyphs: Anchor (pin, green), Load (arrow, blue), Protect (shield, teal), Keep clear (no-sign, red).
struct RoleGlyphs: View {
    @ObservedObject var project: ProjectModel
    let group: UUID
    /// The group reads "Lattice" (protected, a Lattice face): the lattice glyph first, its shield beside it.
    let readsLattice: Bool
    let size: CGFloat

    /// The group line's role glyphs, in order (symbol, tint).
    @MainActor
    static func glyphs(_ project: ProjectModel, _ group: UUID, readsLattice: Bool) -> [(symbol: String, tint: RGBA)] {
        let k = project.force.kind(for: group)
        var out: [(symbol: String, tint: RGBA)] = []
        if readsLattice { out.append(("square.grid.3x3.fill", StateGlyph.latticeTint)) }
        if k.isAnchor { out.append(("pin.fill", DS.Color.okGreen)) }   // ★ notes25 icons: Anchor is the pin
        if k.isLoad { out.append(("arrow.down", DS.Color.accent)) }
        if project.force.isProtected(group) { out.append(("shield.lefthalf.filled", FaceChip.protectTint)) }
        if project.force.keepClearAffix(for: group) == .on { out.append(("nosign", DS.Color.clearance)) }
        return out
    }

    var body: some View {
        HStack(spacing: 4) {
            ForEach(Array(Self.glyphs(project, group, readsLattice: readsLattice).enumerated()), id: \.offset) { _, g in
                Image(systemName: g.symbol).foregroundStyle(g.tint.color)
            }
        }
        .font(.system(size: size, weight: .semibold))
    }
}

/// The (i): it opens the face's numbers beside itself (drawn by the caller's on-model layer, over everything).
struct InfoButton: View {
    @ObservedObject private var ui: FaceChipState
    let key: String
    let group: UUID
    let ref: LatticeSelectableRef
    /// The face's name, for VoiceOver.
    let name: String
    var idPrefix: String = "stage"
    init(ui: FaceChipState, key: String, group: UUID, ref: LatticeSelectableRef, name: String, idPrefix: String = "stage") {
        self._ui = ObservedObject(wrappedValue: ui); self.key = key; self.group = group; self.ref = ref; self.name = name
        self.idPrefix = idPrefix
    }
    @State private var frame: CGRect = .zero
    var body: some View {
        let on = ui.info?.key == key
        // ★ notes29 (his 11-25): the one (i)'s glyph (AppInfoButton); its tap opens the face's numbers card beside it
        AppInfoButton(title: "Its lattice numbers", text: "", lit: on) {
            ui.roleOpen = nil
            ui.info = on ? nil : FaceChipState.Info(key: key, group: group, ref: ref, anchor: frame)
        }
        .background(GeometryReader { g in
            Color.clear
                .preference(key: ChromeKeepOutKey.self, value: ["info-\(key)": g.frame(in: .global)])
                .onAppear { frame = g.frame(in: .global) }
                .onChange(of: g.frame(in: .global)) { frame = $0 }
        }.allowsHitTesting(false))
        .accessibilityLabel("\(name): its lattice numbers")
        .accessibilityIdentifier("\(idPrefix)-face-info-\(ref.key)")
    }
}

/// ★ B2 (note 6, approved design 2026-11-02, design-system §4.13, mockup #topo-delete): the trash's ask — a card under its
/// group's line: the question, then [Cancel] [Delete] at its right. Its corners follow the panel's (its radius the panel's minus
/// its inset, 22 − 8) and it is never wider than its row. It was one square-tinted line in the header's place, whose corners
/// passed the panel's ("hard corners that pass the modal's round corners"); that line is kept only as the red control.
struct DeleteConfirm: View {
    let name: String
    let delete: () -> Void
    var cancel: (() -> Void)? = nil
    /// The red control's old ask: [Delete] then the question on ONE line in the header's place.
    var oneLine = false
    var idPrefix: String = "stage"
    /// The question (B3: Topology's "from every stage"); nil: SelectionsCopy.deleteAsk.
    var ask: ((String) -> String)? = nil

    /// The card's inset from its row's sides and from what follows it.
    static let cardInset: CGFloat = 8
    /// The panel's radius minus the inset, so the card's corners never pass the panel's.
    static var cardCornerRadius: CGFloat { DS.Radius.panel - cardInset }
    /// ★ RED CONTROL (hosted): the old ask — a square tint across the header's line.
    @MainActor static var controlOldHeaderLine = false

    var body: some View {
        if oneLine { line } else { card }
    }

    private var question: String { ask?(name) ?? SelectionsCopy.deleteAsk(name) }

    private func cardButton(_ title: String, red: Bool, key: String, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title).font(.system(size: 13, weight: .semibold))
                .foregroundStyle(red ? Color.white : DS.Color.textPrimary.color).lineLimit(1).fixedSize()
                .padding(.horizontal, 14).frame(height: 34)
                .background(Capsule().fill(red ? DS.Color.danger.color : DS.Color.chipSolid.color))
                .frame(minWidth: ConfirmLayout.target, minHeight: ConfirmLayout.target).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .background(ConfirmInPlace.publish(key))
        .accessibilityIdentifier(id)
    }

    private var card: some View {
        VStack(alignment: .leading, spacing: 3) {
            // never fixed-size (a 50-character question widened the 348 pt list and cut every trash)
            Text(question).font(.system(size: 13, weight: .medium))
                .foregroundStyle(DS.Color.textPrimary.color).lineLimit(2)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.top, 10)
                .accessibilityIdentifier("\(idPrefix)-delete-question")
            HStack(spacing: DS.Space.s) {
                Spacer(minLength: 0)
                cardButton(ConfirmCopy.cancel, red: false, key: "deleteCancel", id: "\(idPrefix)-delete-cancel") { cancel?() }
                cardButton(SelectionsCopy.delete, red: true, key: "deleteConfirm", id: "\(idPrefix)-delete-confirm", action: delete)
            }
        }
        // 12 pt in; the buttons' 44 pt targets keep 5 pt of their own under the 34 pt pills
        .padding(.horizontal, 12).padding(.bottom, 5)
        .background(RoundedRectangle(cornerRadius: Self.cardCornerRadius, style: .continuous)
            .fill(DS.Color.danger.opacity(0.10).color)
            .overlay(RoundedRectangle(cornerRadius: Self.cardCornerRadius, style: .continuous)
                .strokeBorder(DS.Color.danger.opacity(0.35).color, lineWidth: 1))
            .background(ConfirmInPlace.publish("deleteAskShape")))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("\(idPrefix)-delete-ask")
    }

    private var line: some View {
        HStack(spacing: DS.Space.s) {
            Button(action: delete) {
                Text(SelectionsCopy.delete).font(.system(size: 13, weight: .bold)).foregroundStyle(.white)
                    .padding(.horizontal, DS.Space.m).frame(height: 36)
                    .background(Capsule().fill(DS.Color.danger.color))
                    .frame(height: 44).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .background(ConfirmInPlace.publish("deleteConfirm"))
            .accessibilityIdentifier("\(idPrefix)-delete-confirm")
            Text(question).font(.system(size: 13, weight: .medium))
                .foregroundStyle(DS.Color.textPrimary.color).lineLimit(1).minimumScaleFactor(0.75)
                .frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityIdentifier("\(idPrefix)-delete-question")
        }
        .padding(.horizontal, DS.Space.m)
        .background(DS.Color.danger.opacity(0.12).color)
        .background(ConfirmInPlace.publish("deleteAskShape"))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("\(idPrefix)-delete-ask")
    }
}

/// The group line's summary drawn with the state glyphs (▦ Lattice, ■ Solid) in place of the characters.
struct SummaryLabel: View {
    let summary: String
    var body: some View {
        HStack(spacing: 3) {
            ForEach(Array(summary.split(separator: " ", omittingEmptySubsequences: true).enumerated()), id: \.offset) { _, w in
                if w == "▦" { StateGlyph(role: .include) }
                else if w == "■" { StateGlyph(role: .exclude) }
                else { Text(String(w)) }
            }
        }
        .font(.system(size: 12.5, weight: .medium)).monospacedDigit()
        .foregroundStyle(DS.Color.textSecondary.color).lineLimit(1).fixedSize()
    }
}

/// ★ B2 (round 1, R2.3 / R4, design-system §4.4) — the selected row's look: the fill, the 3 pt accent bar and a 1.5 pt accent
/// outline inset 4 pt; a hairline under every row is the row's own. ★ B3 (R5): a scenario folder's header wears it too, while
/// its scenario is the one shown and no group is picked.
struct SelectedRowLook: ViewModifier {
    let on: Bool
    let outlineKey: String
    var oldBar: RGBA = DS.Color.accent
    func body(content: Content) -> some View {
        let old = SelectionsList.controlOldSelectedLook
        content
            .background(on ? (old ? DS.Color.fillSubtle : DS.Color.fillSelected).color : Color.clear)
            .overlay {
                if on, !old {
                    RoundedRectangle(cornerRadius: SelectionsList.outlineRadius, style: .continuous)
                        .strokeBorder(DS.Color.accent.color, lineWidth: SelectionsList.outlineWidth)
                        .padding(SelectionsList.outlineInset)
                        .background(GeometryReader { geo in
                            Color.clear.preference(key: ChromeKeepOutKey.self, value: [outlineKey: geo.frame(in: .global)])
                        }.padding(SelectionsList.outlineInset).allowsHitTesting(false))
                        .allowsHitTesting(false)
                }
            }
            .overlay(alignment: .leading) {
                if on { Rectangle().fill((old ? oldBar : DS.Color.accent).color).frame(width: 3).padding(.vertical, 2) }
            }
    }
}


/// ★ Release 30 (his 12-09 note on img 1): a row to bring to the middle of the Selections list (Topology's and Lattice's: one
/// component), once it is drawn — "+" asks for its new load's.
@MainActor final class SelectionsScroll {
    static let shared = SelectionsScroll()
    let ask = PassthroughSubject<String, Never>()
    /// The last row asked for (the hosted tests').
    private(set) var last: String? = nil
    func centre(_ id: String) { last = id; ask.send(id) }
}
