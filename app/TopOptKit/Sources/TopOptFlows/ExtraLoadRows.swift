// ExtraLoadRows — track "Loads and lists" §7 (his go 2026-11-30): in an open Load group's card, each further load's own Kind,
// Weight and Direction rows with a delete, and the "Add a load" line. The first load keeps the card's own rows above
// (WorkspacePlaceholder.loadRows); these sit under them, one block per load, in the order he added them.
import SwiftUI
import TopOptDesign

struct ExtraLoadRows: View {
    @ObservedObject var project: ProjectModel
    let group: SelectionGroup
    let canEdit: Bool
    /// ★ §6: opens the aim pop-up for one load (nil: the first load); nil when there is none to open.
    var aim: ((UUID?, Bool) -> Void)? = nil   // (its load, and whether it becomes an Aim load at once: the menu's "Aim")

    private var force: ForceModel { project.force }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            ForEach(Array(force.extraLoads(group.id).enumerated()), id: \.element.id) { i, e in
                block(e, index: i + 1)
            }
            HStack(spacing: DS.Space.s) {
                Button { ExtraLoadRows.added(project, group.id) } label: {
                    Label(ExtraLoadCopy.add, systemImage: "plus").font(.system(size: 13, weight: .semibold))
                        .foregroundStyle(DS.Color.accent.color)
                        .frame(minHeight: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .disabled(!canEdit)
                .background(CornerPairStyle.publish("loadAdd-\(group.id.uuidString)"))
                .accessibilityIdentifier("load-add-\(group.id.uuidString)")
                AppInfoButton(title: ExtraLoadCopy.add, text: ExtraLoadCopy.info, label: "About several loads")
                Spacer(minLength: 0)
            }
            .frame(minHeight: 44)
        }
        .padding(.leading, DS.Space.l).padding(.trailing, DS.Space.m)
    }

    /// One further load: its title and delete, then Kind · Weight · Direction (the first load's rows, for this one).
    @ViewBuilder private func block(_ e: ExtraLoad, index: Int) -> some View {
        let g = group.id
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: DS.Space.s) {
                RoundedRectangle(cornerRadius: 3).fill(group.color.color).frame(width: 10, height: 10)   // one group, one colour
                Text(ExtraLoadCopy.title(index)).dsStyle(DS.TypeScale.caption).fontWeight(.bold)
                    .foregroundStyle(DS.Color.textPrimary.color)
                Spacer(minLength: DS.Space.s)
                Button { project.force.removeExtraLoad(g, e.id) } label: {
                    Image(systemName: "trash").font(.system(size: 14, weight: .medium))
                        .foregroundStyle(DS.Color.textSecondary.color).frame(width: 44, height: 44).contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .disabled(!canEdit)
                .background(CornerPairStyle.publish("loadExtraTrash-\(e.id.uuidString)"))
                .accessibilityLabel(ExtraLoadCopy.delete)
                .accessibilityIdentifier("load-extra-trash-\(e.id.uuidString)")
            }
            .frame(minHeight: 44)
            .contentShape(Rectangle())
            .onTapGesture { AimPopups.shared.picked = group.id.uuidString + "-" + e.id.uuidString }   // ★ release 30: the list picks too
            HStack(spacing: DS.Space.s) {
                Text("Kind").dsStyle(DS.TypeScale.caption).fontWeight(.bold).foregroundStyle(DS.Color.textPrimary.color)
                Spacer(minLength: DS.Space.s)
                HStack(spacing: 2) {
                    ForEach(LoadDirection.allCases, id: \.self) { d in
                        Button {
                            project.force.setExtraDirection(g, e.id, d)
                            if d != .gravity, e.direction == .gravity { aim?(e.id, false) }   // ★ §6: made Push or Pull, the aim opens
                        } label: {
                            Text(d.title).dsStyle(DS.TypeScale.caption).fontWeight(.bold)
                                .foregroundStyle((d == e.direction ? DS.Color.textPrimary : DS.Color.textSecondary).color)
                                .padding(.horizontal, DS.Space.m).frame(minHeight: 44)
                                .background(Capsule().fill(d == e.direction ? DS.Color.fillSelected.color : .clear).padding(.vertical, 6))
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .disabled(!canEdit)
                        .accessibilityIdentifier("load-extra-kind-\(d.rawValue)-\(e.id.uuidString)")
                    }
                }
            }
            .frame(minHeight: 44)
            HStack(spacing: DS.Space.s) {
                Text("Weight").dsStyle(DS.TypeScale.caption).fontWeight(.bold).foregroundStyle(DS.Color.textPrimary.color)
                Spacer(minLength: DS.Space.s)
                NumberField(key: "loadExtraWeight-\(e.id.uuidString)", title: "Weight",
                            spec: FlexNumberSpec(value: force.unit.fromKg(e.weightKg), unit: force.unit.label,
                                                 step: force.unit.boxStep, range: 0 ... 100_000, decimals: force.unit.boxDecimals),
                            padRange: NumberRange(0, nil)) { v in
                    if v > 0 { project.force.setExtraWeight(g, e.id, kg: project.force.unit.toKg(v)) }
                }
            }
            .frame(minHeight: 44)
            if e.direction == .gravity {
                HStack(spacing: DS.Space.s) {
                    Text(LoadAimCopy.title).dsStyle(DS.TypeScale.caption).fontWeight(.bold).foregroundStyle(DS.Color.textTertiary.color)
                    Text(LoadAimCopy.followsGravity).dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
                    Spacer(minLength: DS.Space.s)
                }
                .frame(minHeight: 44)
            } else {
                SettingRow(key: "loadExtraDirection-\(e.id.uuidString)", id: "load-extra-direction-\(e.id.uuidString)",
                           label: LoadAimCopy.title,
                           value: LoadAimCopy.label(e.aim, kind: e.direction, flipped: e.flipped),
                           info: LoadAimCopy.info, infoLabel: "About the direction") {
                    let choices = LoadAimCopy.choices(kind: e.direction)
                    Button(choices[0]) { project.force.setExtraAim(g, e.id, nil) }
                    ForEach(0..<3, id: \.self) { i in Button(choices[1 + i]) { project.force.setExtraAim(g, e.id, .axis(i)) } }
                    if let aim { Button(LoadAimCopy.aim) { aim(e.id, true) } }   // ★ §6: the aim pop-up
                    Divider()
                    Toggle(LoadAimCopy.flippedTitle, isOn: Binding(get: { project.force.extraLoads(g).first { $0.id == e.id }?.flipped ?? false },
                                                                    set: { project.force.setExtraFlipped(g, e.id, $0) }))
                }
                .disabled(!canEdit)
            }
        }
        .overlay(alignment: .top) { Rectangle().fill(DS.Color.strokeSubtle.color).frame(height: 1) }
        .background(CornerPairStyle.publish("loadExtra-\(e.id.uuidString)"))
        .id(Self.scrollID(e.id))
    }

    /// ★ Release 30: a further load's block, for the list to bring to its middle.
    static func scrollID(_ id: UUID) -> String { "loadExtra-\(id.uuidString)" }

    /// ★ Release 30 (his "+" note, img 1): a load added — picked, and its block brought to the middle of the Selections list.
    @MainActor static func added(_ project: ProjectModel, _ group: UUID) {
        guard let id = project.force.addExtraLoad(group) else { return }
        AimPopups.shared.picked = group.uuidString + "-" + id.uuidString
        SelectionsScroll.shared.centre(scrollID(id))
    }
}
