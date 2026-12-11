// ListReorder — track "Loads and lists" §4 (his go 2026-11-30: "Make sure these changes are app wide"). In every list: tap a
// name to rename it; HOLD a row, then drag it, to move it. The order is the project's own (`SelectionModel.moveGroup`), so
// every place the list appears shows it.
//
// The hold is half a second (the old rename hold's), then the row lifts and follows the finger; on release it lands among
// its siblings (the rows of its own folder, or of the list) where the finger is. A hold with no drag moves nothing.
import SwiftUI
#if os(iOS)
import UIKit
#endif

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
            .modifier(HoldGesture(moved: moved, ended: ended, swiftUI: swiftUIHold))
            .background(DSParts.publish(key + "-reorders"))   // the hosted tests' mark: this row moves (a hold is not synthesised)
    }

    /// The row lifted and dragged `dy` (nil: not lifted yet).
    private func moved(_ dy: CGFloat) {
        if liftedMids == nil { liftedMids = mids() }
        lift = dy
    }

    /// Released after a drag of `dy` (nil: the hold never lifted it).
    private func ended(_ dy: CGFloat?) {
        let all = liftedMids ?? mids()
        lift = nil; liftedMids = nil
        guard let dy, abs(dy) > 4, let mine = all[id] else { return }
        if case .before(let b) = ListReorder.landing(dragged: id, mids: all, fingerY: mine + dy, order: order()) { land(b) }
    }

    /// The SwiftUI hold (the Mac, and an iPad before iPadOS 18).
    private var swiftUIHold: AnyGesture<Void> {
        AnyGesture(
                LongPressGesture(minimumDuration: ListReorder.holdSeconds)
                    .sequenced(before: DragGesture(minimumDistance: 0, coordinateSpace: .named(space)))
                    .onChanged { v in
                        guard case .second(true, let d) = v else { return }
                        moved(d?.translation.height ?? 0)
                    }
                    .onEnded { v in
                        if case .second(true, let d?) = v { ended(d.translation.height) } else { ended(nil) }
                    }
                    .map { _ in () })
    }
}

/// ★ Release 30 (his 12-09 note on img 1: "there's no way to scroll back up. You should be able to freely scroll up and
/// down"): the hold that moves a row must leave the list's scroll alone. On the iPad (iPadOS 18 and later) the hold is UIKit's
/// own long press, which the scroll view's pan waits on natively: a finger that moves before the half second scrolls the list,
/// either way; one that stays lifts the row. (SwiftUI's long press sequenced before a drag, on every row, took the list's pan:
/// the list moved only through its "n more" cue, which scrolls down.)
struct HoldGesture: ViewModifier {
    let moved: (CGFloat) -> Void
    let ended: (CGFloat?) -> Void
    let swiftUI: AnyGesture<Void>

    func body(content: Content) -> some View {
        #if os(iOS)
        if #available(iOS 18.0, *) {
            content.gesture(HoldRecognizer(seconds: ListReorder.holdSeconds, moved: moved, ended: ended))
        } else {
            content.simultaneousGesture(swiftUI)
        }
        #else
        content.simultaneousGesture(swiftUI)
        #endif
    }
}

#if os(iOS)
@available(iOS 18.0, *)
struct HoldRecognizer: UIGestureRecognizerRepresentable {
    let seconds: Double
    let moved: (CGFloat) -> Void
    let ended: (CGFloat?) -> Void

    final class Start { var y: CGFloat? = nil }

    func makeCoordinator(converter: CoordinateSpaceConverter) -> Start { Start() }

    func makeUIGestureRecognizer(context: Context) -> UILongPressGestureRecognizer {
        let g = UILongPressGestureRecognizer()
        g.minimumPressDuration = seconds
        g.cancelsTouchesInView = false
        return g
    }

    func handleUIGestureRecognizerAction(_ g: UILongPressGestureRecognizer, context: Context) {
        let y = g.location(in: g.view?.window).y
        switch g.state {
        case .began: context.coordinator.y = y; moved(0)
        case .changed: moved(y - (context.coordinator.y ?? y))
        case .ended: ended(context.coordinator.y.map { y - $0 }); context.coordinator.y = nil
        default: ended(nil); context.coordinator.y = nil
        }
    }
}
#endif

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
