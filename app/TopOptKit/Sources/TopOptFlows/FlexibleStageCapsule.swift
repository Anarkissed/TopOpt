// FlexibleStageCapsule — "● Flexible ⌄ | Lattice | Squish", the ONE way between the stages and the Flexible pages (task
// 2026-09-29-flexible-screens, round 7, batch R7-D1: his pick 1, A2's capsule).
//
// His words (2026-10-14, img5): "We also really need to clean up the menu at the top. Having Setting/Topology/Flexible/
// Surfaces all in different places, feels like it wasn't pre-planned. Please take time to reconsider how to design the
// entire screen to make it simple - with expanding areas to show more options". His pick: "I like A2 but with the corner
// pair from A1 on the main Lattice screen … Otherwise, everything from A2 is great!" — and "The Settings page is renamed
// 'Squish': [Lattice | Squish] under ● Flexible."
//
// ★ ONE CAPSULE under the project name, on BOTH Flexible pages (H27 mounts it on the main page with #354's own
// StageNavPlacement; FlexibleStagePage draws it on the Squish page at the same place):
//   * "● Flexible ⌄" — a native menu (press, slide and release picks on the iPad): ‹ Topology (its anchors and loads),
//     ● Flexible ✓ (where he is), Surface › (cuts · unions · patterns), then About Flexible… (limits · delete — the sheet
//     whose delete keeps its own two taps). Topology keeps today's screen; so does Surface.
//   * [Lattice | Squish] — the two pages, his two separate lists (never merged: r6 tasks): the main page's lattice
//     selection, and the Squish page (today's Settings). A 6 pt amber dot on Squish while the one thing to fix lives there;
//     a 6 pt white dot while the Squish page holds unsaved changes.
// ★ ON THE SQUISH PAGE every way out runs Save & Exit's own check first (FlexibleSquishLeave): a blocked readiness never
// leaves; it opens the fix.
// Every target is 44 pt tall (his rule); the segments are drawn 36 tall inside it. Never greyed.

import SwiftUI
import TopOptDesign

public struct FlexibleStageCapsule: View {
    public enum Page: Equatable, Sendable { case lattice, squish, plan }   // ★ B9: `.plan`, the Print plan (the main stage's page)
    public enum Action: Equatable, Sendable { case topology, about, none, editFaces, changeType }   // ★ P5: `.editFaces` (B5's mode; was `.surface`); ★ P4: `.changeType`
    /// One row of the ● Flexible menu.
    public struct Item: Equatable, Sendable {
        public let id: String
        public let title: String
        public let detail: String?
        public let enabled: Bool
        public let checked: Bool
        public let action: Action
    }

    /// The main stage (the main page: its cards fold on a hop; its model's fix dot) — nil on the Squish page.
    let main: FlexibleMainStage?
    /// The Squish page's model (its fix dot) when there is no main stage at hand.
    let squishModel: FlexibleStageModel?
    @ObservedObject var project: ProjectModel
    let page: Page
    let go: (WorkspaceStage) -> Void
    let lattice: () -> Void
    let squish: () -> Void
    let about: () -> Void
    /// The Squish page has unsaved changes (its white dot).
    let modified: Bool
    /// ★ P5 (the redesign, point 1): Edit faces (B5's mode) — the menu's "Edit faces…" row and the ✂ after [Lattice | Squish]
    /// run this ONE closure (nil: neither acts, and no ✂ is drawn).
    let editFaces: (() -> Void)?
    /// ★ P4 (the redesign, point 2): "Change lattice type…" — #354's card asks (FlexibleChangeType; nil: the row does nothing).
    let changeType: (() -> Void)?
    /// ★ B9: the Squish page's way to the Print plan (after its own check); the main page swaps its page itself.
    let printPlan: (() -> Void)?

    public init(main: FlexibleMainStage?, model: FlexibleStageModel? = nil, project: ProjectModel, page: Page,
                go: @escaping (WorkspaceStage) -> Void, lattice: @escaping () -> Void = {}, squish: @escaping () -> Void,
                about: @escaping () -> Void, modified: Bool = false, editFaces: (() -> Void)? = nil, changeType: (() -> Void)? = nil,
                printPlan: (() -> Void)? = nil) {
        self.main = main; self.squishModel = model; self.project = project; self.page = page; self.go = go
        self.lattice = lattice; self.squish = squish; self.about = about; self.modified = modified; self.editFaces = editFaces
        self.changeType = changeType; self.printPlan = printPlan
    }

    // MARK: the rules, as values

    /// The menu's rows: ‹ Topology (its anchors and loads), ● Flexible ✓, Edit faces… (★ P5, after a divider), About Flexible….
    public static func menuItems(anchors: Int, loads: Int) -> [Item] {
        func count(_ n: Int, _ w: String) -> String { n == 0 ? "no \(w)" : "\(n) \(w)\(n == 1 ? "" : "s")" }
        return [
            Item(id: "flexible-menu-topology", title: "\u{2039} Topology", detail: "\(count(anchors, "anchor")) \u{00B7} \(count(loads, "load"))",
                 enabled: true, checked: false, action: .topology),
            Item(id: "flexible-menu-flexible", title: FlexibleStageStyle.title, detail: "You are here", enabled: false, checked: true, action: .none),
            // ★ P4 (the redesign, point 2): one lattice type per project — the way to another type asks first (#354's card)
            Item(id: "flexible-menu-change-type", title: FlexibleChangeType.title, detail: FlexibleChangeType.detail, enabled: true,
                 checked: false, action: .changeType),
            // ★ P5 (the redesign, point 1): "Edit faces…" — B5's mode, where Surface › was (B5 3f293974 removed that stage)
            Item(id: "flexible-menu-edit-faces", title: TopologyStageMenu.editFacesTitle, detail: "cuts \u{00B7} unions \u{00B7} patterns",
                 enabled: true, checked: false, action: .editFaces),
            Item(id: "flexible-menu-about", title: "About Flexible\u{2026}", detail: "limits \u{00B7} delete", enabled: true, checked: false, action: .about),
        ]
    }

    /// ★ P5: a divider goes before "Edit faces…" and before About Flexible….
    public static func dividerBefore(_ id: String) -> Bool { id == "flexible-menu-edit-faces" || id == "flexible-menu-about" }

    /// ★ P5 / R9: the ✂ is grey in look but always enabled. RED CONTROL: a disabled ✂.
    @MainActor static var controlScissorsDisabled = false
    @MainActor static var scissorsEnabled: Bool { !controlScissorsDisabled }

    /// ★ P5: the ✂ — the menu row's own rule (every card folds on the main page, then Edit faces opens).
    @MainActor static func tapScissors(chrome: FlexibleChromeState?, editFaces: () -> Void) {
        chrome?.foldAll()
        editFaces()
    }

    /// The amber dot on Squish: the one thing to fix lives on the Squish page (a fix tone WITH its issue).
    public static func squishDot(_ s: FlexibleMainStatus) -> Bool { s.tone == .fix && s.fix != nil }
    /// The white dot on Squish: the Squish page holds unsaved changes.
    public static func unsavedDot(page: Page, modified: Bool) -> Bool { page == .squish && modified }

    /// A menu row: a stage change or the sheet folds every card on the main page first.
    @MainActor static func perform(_ a: Action, chrome: FlexibleChromeState?, go: (WorkspaceStage) -> Void, about: () -> Void,
                                   editFaces: (() -> Void)? = nil, changeType: (() -> Void)? = nil) {
        guard a != .none else { return }
        chrome?.foldAll()
        switch a {
        case .topology: go(.topology)
        case .about: about()
        case .editFaces: editFaces?()
        case .changeType: changeType?()
        case .none: break
        }
    }

    /// A segment: the lit one does nothing; the other changes page (the Squish page opening folds every card).
    @MainActor static func tapSegment(_ target: Page, on page: Page, chrome: FlexibleChromeState?, lattice: () -> Void, squish: () -> Void) {
        guard target != page else { return }
        chrome?.foldAll()
        if target == .squish { squish() } else { lattice() }
    }

    // MARK: the view

    private var chrome: FlexibleChromeState? { page == .lattice ? main?.chrome : nil }

    public var body: some View {
        HStack(spacing: 2) {
            menu
            Rectangle().fill(DS.Color.strokeStrong.color).frame(width: 1, height: 22)
            HStack(spacing: 0) {
                // ★ B9 (app-map §3.7: "● Flexible ⌄ │ Setup │ Squish │ Print plan │ ✂"; B2's stage rows say Setup for a stage's
                // first page): the main page is "Setup" (its id and case stay)
                segment(.lattice, "Setup", id: "flexible-capsule-lattice")
                segment(.squish, "Squish", id: "flexible-capsule-squish")
                if showsPlan { segment(.plan, FlexiblePrintPlanCopy.title, id: "flexible-capsule-plan") }   // ★ B9: last (J-1)
            }
            .padding(.horizontal, 0)
            .frame(height: FlexibleChromeLayout.segmentHeight)
            .background(Capsule().fill(DS.Color.background.opacity(0.35).color))
            if let editFaces { scissors(editFaces) }   // ★ P5: the ✂ after [Lattice | Squish]
        }
        .padding(.horizontal, FlexibleChromeLayout.segmentInset)
        .frame(height: FlexibleChromeLayout.capsuleHeight)
        .background(Capsule().fill(DS.Surface.bar.color)
            .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .fixedSize()
        .background(GeometryReader { g in
            Color.clear.preference(key: FlexibleKeepOutKey.self, value: ["capsule": g.frame(in: .global)])
        }.allowsHitTesting(false))
        .frame(maxWidth: FlexibleChromeLayout.capsuleMaxWidth, alignment: .leading)
        // ★ release 30 (his 12-13 ruling 31 b): at the page's scale, about the page's corner (every page puts it here)
        .chromeScaled(placedAt: CGPoint(x: FlexibleChromeLayout.capsuleLeft, y: FlexibleChromeLayout.capsuleTop))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("flexible-capsule")
    }

    private var menu: some View {
        let items = Self.menuItems(anchors: project.force.anchorCount(in: project.selection.groups),
                                   loads: project.force.loadCount(in: project.selection.groups))
        return DSTouchTarget("capsuleMenu") { pad in Menu {   // ★ release 30: 44 pt on the screen at the chrome's scale
            ForEach(items, id: \.id) { item in
                if Self.dividerBefore(item.id) { Divider() }
                Button {
                    Self.perform(item.action, chrome: chrome, go: go, about: about, editFaces: editFaces, changeType: changeType)
                } label: {
                    if item.checked {
                        Label(item.title, systemImage: "checkmark")
                    } else {
                        Text(item.title)
                    }
                    if let d = item.detail { Text(d) }
                }
                .disabled(!item.enabled)
                .accessibilityIdentifier(item.id)
            }
        } label: {
            HStack(spacing: 6) {
                Circle().fill(FlexibleStageStyle.accent).frame(width: 8, height: 8)
                Text(FlexibleStageStyle.title)
                    .font(.system(size: 14, weight: .semibold))
                    .foregroundStyle(FlexibleStageStyle.accent)
                Image(systemName: "chevron.down")
                    .font(.system(size: 11, weight: .bold))
                    .foregroundStyle(DS.Color.textSecondary.color)
            }
            .padding(.horizontal, DS.Space.m)
            .frame(height: FlexibleChromeLayout.capsuleHeight)
            .contentShape(Rectangle())
            .dsTouchPadding(pad)
        }
        .menuStyle(.button)
        .buttonStyle(.plain)
        .menuIndicator(.hidden)
        }
        .fixedSize()
        .background(FlexibleCornerPairStyle.publish("capsuleMenu"))
        .accessibilityLabel("Flexible: Topology, Change lattice type, Edit faces and About Flexible")   // ★ P5, P4
        .accessibilityIdentifier("flexible-capsule-menu")
    }

    @ViewBuilder private var dots: some View {
        HStack(spacing: 3) {
            if let main { FlexibleCapsuleMainDot(main: main) } else if let m = squishModel { FlexibleCapsuleFixDot(model: m) }
            if Self.unsavedDot(page: page, modified: modified) {
                Circle().fill(DS.Color.textPrimary.color).frame(width: 6, height: 6)
                    .accessibilityLabel("Unsaved changes")
                    .accessibilityIdentifier("flexible-capsule-unsaved-dot")
            }
        }
        .allowsHitTesting(false)
    }

    /// ★ B9: the page lit — on the main page, its Setup or its Print plan (the stage's `page`).
    private var shownPage: Page { page == .lattice && main?.page == .plan ? .plan : page }

    /// ★ B9 (R8.1, round 2: the Print plan comes last): the third segment shows only where a plan applies.
    private var showsPlan: Bool { FlexibleMainStage.showsPrintPlan(main?.model ?? squishModel) }

    /// ★ B9: a segment's tap. On the main page Setup and Print plan swap the stage's page (its cards fold first); on the Squish
    /// page they leave through its own check (`lattice`, `printPlan`).
    private func tap(_ target: Page) {
        if let main, page == .lattice {
            guard target != shownPage else { return }
            chrome?.foldAll()
            switch target {
            case .squish: squish()
            case .plan: main.page = .plan
            case .lattice: main.page = .setup
            }
            return
        }
        if target == .plan { if target != page { printPlan?() }; return }
        Self.tapSegment(target, on: page, chrome: chrome, lattice: lattice, squish: squish)
    }

    private func segment(_ target: Page, _ title: String, id: String) -> some View {
        let lit = shownPage == target
        let key = target == .lattice ? "capsuleLattice" : target == .squish ? "capsuleSquish" : "capsulePlan"
        return DSTouchTarget(key) { pad in Button {   // ★ release 30: 44 pt on the screen at the chrome's scale
            tap(target)
        } label: {
            Text(title)
                .font(.system(size: 14, weight: .semibold))
                .foregroundStyle((lit ? DS.Color.textPrimary : DS.Color.textSecondary).color)
                .padding(.horizontal, DS.Space.m)
                .frame(minWidth: 44)
                .frame(height: FlexibleChromeLayout.segmentHeight)
                .background(Capsule().fill(lit ? DS.Color.accentDeep.color : Color.clear)
                    .overlay(Capsule().strokeBorder(lit ? DS.Color.accentDeepEdge.color : Color.clear, lineWidth: 1)))
                .overlay(alignment: .topTrailing) {
                    if target == .squish { dots.offset(x: -5, y: 6) }
                }
                .frame(height: FlexibleChromeLayout.capsuleHeight)
                .contentShape(Rectangle())
                .dsTouchPadding(pad)
        }
        .buttonStyle(.plain)
        }
        .background(FlexibleCornerPairStyle.publish(key))
        .accessibilityAddTraits(lit ? .isSelected : [])
        .accessibilityIdentifier(id)
    }
}

extension FlexibleStageCapsule {
    /// ★ P5 (the redesign, point 1; R9: "✂ grey but enabled"): the ✂ set apart after the last page by a thin divider —
    /// Edit faces, the same closure as the menu's row. Grey in look only: it always opens.
    func scissors(_ action: @escaping () -> Void) -> some View {
        HStack(spacing: 2) {
            Rectangle().fill(DS.Color.strokeStrong.color).frame(width: 1, height: 22)
            DSTouchTarget("capsuleEditFaces") { pad in   // ★ release 30: 44 pt on the screen at the chrome's scale
                Button {
                    Self.tapScissors(chrome: chrome, editFaces: action)
                } label: {
                    Image(systemName: "scissors")
                        .font(.system(size: 14, weight: .semibold))
                        .foregroundStyle(DS.Color.textSecondary.color)
                        .opacity(0.55)
                        .frame(width: 44, height: FlexibleChromeLayout.capsuleHeight)
                        .contentShape(Rectangle())
                        .dsTouchPadding(pad)
                }
                .buttonStyle(.plain)
                .disabled(!Self.scissorsEnabled)
            }
            .background(FlexibleCornerPairStyle.publish("capsuleEditFaces"))
            .accessibilityLabel(TopologyStageMenu.scissorsLabel)
            .accessibilityIdentifier("flexible-capsule-editfaces")
        }
    }
}

/// The main page's fix dot: it waits for the stage's model, then observes it (the capsule redraws only the dot).
private struct FlexibleCapsuleMainDot: View {
    @ObservedObject var main: FlexibleMainStage
    var body: some View {
        if let m = main.model { FlexibleCapsuleFixDot(model: m) }
    }
}

private struct FlexibleCapsuleFixDot: View {
    @ObservedObject var model: FlexibleStageModel
    var body: some View {
        if FlexibleStageCapsule.squishDot(FlexibleMainStatus.of(model: model)) {
            Circle().fill(DS.Color.warning.color).frame(width: 6, height: 6)
                .accessibilityLabel("A fix waits on the Squish page")
                .accessibilityIdentifier("flexible-capsule-fix-dot")
        }
    }
}

/// The Squish page's way out, as a value (FlexibleStagePage.leave(then:) runs it): Save & Exit's own check first —
/// `.exit` saves (or leaves unchanged), calls onExit, then the follow-up (the menu's Topology / Surface); `.fix` opens the
/// fix and never leaves.
public enum FlexibleSquishLeave {
    public enum Outcome: Equatable { case left(saved: Bool), fix(FlexibleIssue) }
    /// Test control only: a hop that skips the check (leaves while blocked).
    @MainActor static var controlSkipsDecide = false

    @MainActor static func run(_ r: FlexibleReadiness, modified: Bool, empty: Bool, save: () -> Void, exitUnchanged: () -> Void,
                               onExit: () -> Void, present: (FlexibleIssue) -> Void, then: (() -> Void)?) -> Outcome {
        let decision: FlexibleExitDecision = controlSkipsDecide ? .exit : FlexibleSettingsExit.decide(r, modified: modified, empty: empty)
        switch decision {
        case .exit:
            if modified { save() } else { exitUnchanged() }
            onExit()
            then?()
            return .left(saved: modified)
        case .fix(let issue):
            present(issue)
            return .fix(issue)
        }
    }
}
