// ListReorder — track "Loads and lists" §4 (his go 2026-11-30: "Make sure these changes are app wide"). In every list: tap a
// name to rename it; HOLD a row, then drag it, to move it. The order is the project's own (`SelectionModel.moveGroup`), so
// every place the list appears shows it.
//
// The hold is half a second (the old rename hold's), then the row lifts and follows the finger; on release it lands among
// its siblings (the rows of its own folder, or of the list) where the finger is. A hold with no drag moves nothing.
import SwiftUI

public enum ListReorder {
    /// The hold before a row lifts (the old rename hold's half second).
    nonisolated static let holdSeconds: Double = 0.5
    /// A list's rows' middles, by list (for a list drawn inside a view that keeps no state of its own for them).
    static var noted: [String: [UUID: CGFloat]] = [:]
    /// The same for a list whose rows are numbered (the DESIGN BOXES rows, release 28 item f).
    static var notedRows: [String: [Int: CGFloat]] = [:]

    /// Where a dragged row lands: the sibling it goes just before, from the siblings' middles (the dragged row's own left
    /// out) and the finger's height, in one space. Past the last sibling it goes just before whatever follows that sibling
    /// in `order` (the list's whole order), or to the end. `.unchanged` when it lands where it was.
    public typealias Landing = ReorderLanding<UUID>

    public static func landing<ID: Hashable>(dragged: ID, mids: [ID: CGFloat], fingerY: CGFloat, order: [ID]) -> ReorderLanding<ID> {
        let siblings = mids.filter { $0.key != dragged }.sorted { $0.value < $1.value }.map(\.key)
        let at = siblings.filter { (mids[$0] ?? 0) < fingerY }.count
        let target: ID?
        if at < siblings.count {
            target = siblings[at]
        } else if let last = siblings.last, let i = order.firstIndex(of: last) {
            target = order[(i + 1)...].first { $0 != dragged }
        } else {
            target = nil
        }
        // landing just before the row that already follows it moves nothing
        let now = order.firstIndex(of: dragged).flatMap { i in order[(i + 1)...].first }
        return target == now ? .unchanged : .before(target)
    }
}

/// Where a dragged row lands (`ListReorder.landing`), for rows of any identity.
public enum ReorderLanding<ID: Hashable>: Equatable { case before(ID?), unchanged }

extension View {
    /// ★ §4: hold this row, then drag, to move it among `siblings` (their middles in `space`). `land` gets where it lands.
    func holdToReorder<ID: Hashable>(_ id: ID, key: String, space: String, mids: @escaping () -> [ID: CGFloat],
                                     order: @escaping () -> [ID], land: @escaping (ID?) -> Void) -> some View {
        modifier(HoldToReorder(id: id, key: key, space: space, mids: mids, order: order, land: land))
    }
}

struct HoldToReorder<ID: Hashable>: ViewModifier {
    let id: ID
    let key: String
    let space: String
    let mids: () -> [ID: CGFloat]
    let order: () -> [ID]
    let land: (ID?) -> Void
    @State private var lift: CGFloat? = nil
    /// The rows' middles as the row lifted (the lifted row's own moves with it while it is dragged).
    @State private var liftedMids: [ID: CGFloat]? = nil

    func body(content: Content) -> some View {
        content
            .offset(y: lift ?? 0)
            .shadow(color: .black.opacity(lift == nil ? 0 : 0.35), radius: lift == nil ? 0 : 10, y: 4)
            .zIndex(lift == nil ? 0 : 10)
            .simultaneousGesture(
                LongPressGesture(minimumDuration: ListReorder.holdSeconds)
                    .sequenced(before: DragGesture(minimumDistance: 0, coordinateSpace: .named(space)))
                    .onChanged { v in
                        guard case .second(true, let d) = v else { return }
                        if liftedMids == nil { liftedMids = mids() }
                        lift = d?.translation.height ?? 0
                    }
                    .onEnded { v in
                        let all = liftedMids ?? mids()
                        lift = nil; liftedMids = nil
                        guard case .second(true, let d?) = v, abs(d.translation.height) > 4, let mine = all[id] else { return }
                        if case .before(let b) = ListReorder.landing(dragged: id, mids: all, fingerY: mine + d.translation.height,
                                                                     order: order()) { land(b) }
                    })
            .background(DSParts.publish(key + "-reorders"))   // the hosted tests' mark: this row moves (a hold is not synthesised)
    }
}

/// The middles of a numbered list's rows (the DESIGN BOXES rows), in the list's own space.
struct ReorderRowMidsKey: PreferenceKey {
    static let defaultValue: [Int: CGFloat] = [:]
    static func reduce(value: inout [Int: CGFloat], nextValue: () -> [Int: CGFloat]) { value.merge(nextValue()) { $1 } }
}

/// The middles of a list's rows, by group (in the list's own space).
struct ReorderMidsKey: PreferenceKey {
    static let defaultValue: [UUID: CGFloat] = [:]
    static func reduce(value: inout [UUID: CGFloat], nextValue: () -> [UUID: CGFloat]) { value.merge(nextValue()) { $1 } }
}
