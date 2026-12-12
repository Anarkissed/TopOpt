// NumberPadHost.swift — B2 (U15, design-system §4.33; his Phase 3 note P1: "All numerical input places should open a
// numerical input keyboard when tapped, unless a keyboard is connected to the ipad").
//
// What `.numberPad(...)` attaches to a number (`NumberPadField`):
//   • the app's pad (NumberPad: the setting's name and range, §4.33's keys) in a popover beside the number — below it, above
//     when there is no room (the system's own placement; on the iPad a tap anywhere else closes it);
//   • Done, or a tap anywhere else, keeps the number; outside its range the nearest allowed value is kept and the page says
//     so ("Kept 40 (1 to 40 mm)", through `numberPadNote`);
//   • with a hardware keyboard connected (iPadOS reports it: `GCKeyboard.coalesced`, watched through
//     `GCKeyboardDidConnect` / `GCKeyboardDidDisconnect`) no pad opens: the number takes typing in place, Return keeps it,
//     Esc cancels.
// (An in-page pad was tried first: on the Mac a SwiftUI layer over the 3D view only wins clicks where SwiftUI last handled
// an event, so a pad opened from a menu could not be clicked. The popover is its own presentation everywhere.)

import SwiftUI
import TopOptDesign
#if canImport(GameController)
import GameController
#endif

/// Whether a hardware keyboard is connected. Tests set `override` (the Mac they run on always has one).
@MainActor
public final class HardwareKeyboard: ObservableObject {
    public static let shared = HardwareKeyboard()
    @Published public private(set) var connected = false
    /// Tests only: forces the answer (nil = what the system reports).
    public static var override: Bool? { didSet { shared.refresh() } }
    private var observers: [NSObjectProtocol] = []

    private init() {
        #if canImport(GameController) && os(iOS)
        for name in [Notification.Name.GCKeyboardDidConnect, .GCKeyboardDidDisconnect] {
            observers.append(NotificationCenter.default.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                Task { @MainActor in self?.refresh() }
            })
        }
        #endif
        refresh()
    }

    func refresh() {
        let now: Bool
        if let o = Self.override {
            now = o
        } else {
            #if canImport(GameController) && os(iOS)
            now = GCKeyboard.coalesced != nil
            #else
            now = false   // the Mac test host: the pad, unless a test says otherwise
            #endif
        }
        if now != connected { connected = now }
    }
}

/// Where the open pad's keys are, in its own window (the hosted tests click them; the popover is not in the page's window).
@MainActor
enum NumberPadProbe {
    static var frames: [String: CGRect] = [:]
    /// RED CONTROL (NumberPadHostedTests): the old pad — no range, no keyboard path, the old keys.
    static var controlOldPad = false
    /// ★ 11-09 (3.3): the edge the last pad opened from, its number in its window, and that window's width. (An offscreen
    /// test window can't show where a popover lands — it is kept on the screen — so the tests read what the page asked for.)
    static var lastOpen: (edge: Edge?, anchor: CGRect, windowWidth: CGFloat)?
}

private struct NumberPadNoteKey: EnvironmentKey {
    static let defaultValue: ((String) -> Void)? = nil
}
extension EnvironmentValues {
    /// Where a page says what a number pad kept ("Kept 40 (1 to 40 mm)"): its toast.
    var numberPadNote: ((String) -> Void)? {
        get { self[NumberPadNoteKey.self] }
        set { self[NumberPadNoteKey.self] = newValue }
    }
}

extension View {
    /// Where the numbers inside say what a pad kept.
    func numberPadNote(_ note: @escaping (String) -> Void) -> some View {
        environment(\.numberPadNote, note)
    }
}

/// ★ his iPad 11-09 (3.3): "a number keypad near the bottom is cut off and unusable … it moves to the side and ALWAYS shows
/// whole, never cut at the bottom or top — everywhere it opens, the Selections modal included". The pad opened BELOW its
/// number (`arrowEdge: .top`, which iPadOS keeps to), so a number near the window's foot (Settings › Protect skin) had its
/// pad cut off. It opens to the number's SIDE now — the side with more room — and a side popover slides up or down to stay
/// whole in the window.
enum NumberPadPlacement {
    /// Which side of its number the pad opens on: the one with more room in the window.
    static func opensRight(anchor: CGRect, windowWidth: CGFloat) -> Bool {
        windowWidth - anchor.maxX >= anchor.minX
    }

    /// The popover's arrow edge for that side. On the iPad the edge is the PAD's arrow (`.top` put it below its number, his
    /// shot): `.leading` opens it on the number's right. A Mac popover is attached at the NUMBER's edge: `.trailing` is its
    /// right.
    static func arrowEdge(anchor: CGRect, windowWidth: CGFloat) -> Edge {
        let right = opensRight(anchor: anchor, windowWidth: windowWidth)
        #if os(macOS)
        return right ? .trailing : .leading
        #else
        return right ? .leading : .trailing
        #endif
    }
}

/// What `.numberPad(...)` attaches to a number.
struct NumberPadField: ViewModifier {
    @Binding var presented: Bool
    let config: NumberPad.Config
    let seed: Double?
    let onValue: (Double?) -> Void
    /// ★ his iPad notes 11-22 (DSNumberPad): the typed text, for a field whose own commit reads text (nil: none).
    var onText: ((String) -> Void)? = nil

    @Environment(\.numberPadNote) private var note
    @ObservedObject private var keyboard = HardwareKeyboard.shared
    /// What has been typed since it opened (nil = nothing yet).
    @State private var typed: Double?? = nil
    /// ★ 11-09 (3.3): the number in its window, and that window's width (which side has room).
    @State private var anchor: CGRect = .zero
    @State private var windowWidth: CGFloat = 0

    /// The side with room — or, before the number is measured (a pad opened as its number appears: Custom…), nil: the system
    /// places it, whole.
    private var padEdge: Edge? {
        if NumberPadProbe.controlOldPad { return .top }
        guard windowWidth > 0, anchor.width > 0 else { return nil }
        return NumberPadPlacement.arrowEdge(anchor: anchor, windowWidth: windowWidth)
    }

    func body(content: Content) -> some View {
        if keyboard.connected, !NumberPadProbe.controlOldPad {
            content.overlay {
                if presented {
                    HardwareNumberEntry(config: config, seed: seed,
                                        keep: { v, text in
                                            typed = .some(v); onText?(text); if let v { onValue(v) }; presented = false
                                        },
                                        cancel: { typed = nil; presented = false })
                }
            }
            .onChange(of: presented) { open in if !open { closed() } }
        } else {
            content
                .background(GeometryReader { g in
                    Color.clear.onAppear { anchor = g.frame(in: .global) }
                        .onChange(of: g.frame(in: .global)) { anchor = $0 }
                }.allowsHitTesting(false))
                .background(NumberPadWindowWidth { w in if abs(w - windowWidth) > 0.5 { windowWidth = w } })
                .popover(isPresented: $presented, attachmentAnchor: .rect(.bounds), arrowEdge: padEdge) {
                    NumberPad(config: NumberPadProbe.controlOldPad ? NumberPad.Config(title: config.title, unit: config.unit,
                                                                                       allowsDecimal: config.allowsDecimal)
                                                                   : config,
                              seed: seed,
                              onValue: { v in typed = .some(v); onValue(v) },
                              onDone: { presented = false },
                              onText: onText)
                        .presentationCompactAdaptationPopover()
                        .dsTouchSpace()   // his 12-11: a popover's own touch space (TouchTarget.swift)
                }
                .onChange(of: presented) { open in
                    if open { typed = nil; NumberPadProbe.lastOpen = (padEdge, anchor, windowWidth) } else { closed() }
                }
        }
    }

    /// Done, a tap elsewhere or Return: outside the range, the nearest allowed value, and the page says so.
    private func closed() {
        defer { typed = nil }
        guard config.clampsOnClose, !NumberPadProbe.controlOldPad, case .some(.some(let v)) = typed,
              let r = config.range, !r.contains(v) else { return }
        onValue(r.clamp(v))
        note?(r.keptNote(r.clamp(v), unit: config.unit))
    }
}

/// ★ 11-09 (3.3): the width of the window a number sits in (its own window: a sheet's or a test's, not the screen's).
#if os(iOS)
private struct NumberPadWindowWidth: UIViewRepresentable {
    let report: (CGFloat) -> Void
    func makeUIView(context: Context) -> Probe {
        let v = Probe()
        v.isUserInteractionEnabled = false
        v.report = report
        return v
    }
    func updateUIView(_ v: Probe, context: Context) { v.report = report; v.publish() }
    final class Probe: UIView {
        var report: ((CGFloat) -> Void)?
        override func didMoveToWindow() { super.didMoveToWindow(); publish() }
        override func layoutSubviews() { super.layoutSubviews(); publish() }
        func publish() {
            guard let w = window?.bounds.width, let r = report else { return }
            DispatchQueue.main.async { r(w) }
        }
    }
}
#elseif os(macOS)
private struct NumberPadWindowWidth: NSViewRepresentable {
    let report: (CGFloat) -> Void
    func makeNSView(context: Context) -> Probe {
        let v = Probe()
        v.report = report
        return v
    }
    func updateNSView(_ v: Probe, context: Context) { v.report = report; v.publish() }
    final class Probe: NSView {
        var report: ((CGFloat) -> Void)?
        override func hitTest(_ point: NSPoint) -> NSView? { nil }
        override func viewDidMoveToWindow() { super.viewDidMoveToWindow(); publish() }
        override func layout() { super.layout(); publish() }
        func publish() {
            guard let w = window?.contentView?.bounds.width, let r = report else { return }
            DispatchQueue.main.async { r(w) }
        }
    }
}
#endif

private extension View {
    @ViewBuilder func presentationCompactAdaptationPopover() -> some View {
        if #available(iOS 16.4, macOS 13.3, *) {
            presentationCompactAdaptation(.popover)
        } else {
            self
        }
    }
}

/// With a keyboard connected: the number takes typing in place. Return keeps it, Esc cancels.
private struct HardwareNumberEntry: View {
    let config: NumberPad.Config
    let seed: Double?
    /// The parsed number and the text as typed (★ 11-22: a DSNumberPad field commits the text through its own code).
    let keep: (Double?, String) -> Void
    let cancel: () -> Void
    @State private var text = ""
    @FocusState private var focused: Bool

    var body: some View {
        TextField("", text: $text)
            .font(.system(size: 14, weight: .semibold).monospacedDigit())
            .multilineTextAlignment(.trailing)
            .textFieldStyle(.plain)
            .padding(.horizontal, 6)
            .frame(minWidth: 60, maxWidth: .infinity, maxHeight: .infinity)
            .background(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous).fill(DS.Surface.dialog.color)
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous)
                    .strokeBorder(DS.Color.accent.color, lineWidth: 1.5)))
            .focused($focused)
            .onSubmit { keep(Self.parse(text), text) }
            .onExitCommandCompat { cancel() }
            .onAppear {
                text = config.seedText ?? NumberPadEntry.seedString(seed, allowsDecimal: config.allowsDecimal)
                focused = true
            }
            .background(NumberPad.published("numberPad-typing"))
            .accessibilityLabel(config.header)
            .accessibilityIdentifier("numberPad-typing")
    }

    static func parse(_ s: String) -> Double? {
        Double(s.trimmingCharacters(in: .whitespaces).replacingOccurrences(of: ",", with: ".").replacingOccurrences(of: "%", with: ""))
    }
}

private extension View {
    /// Esc: macOS's exit command; on the iPad a hardware Esc (iOS 17's key press).
    @ViewBuilder func onExitCommandCompat(_ action: @escaping () -> Void) -> some View {
        #if os(macOS)
        onExitCommand(perform: action)
        #else
        if #available(iOS 17.0, *) {
            onKeyPress(.escape) { action(); return .handled }
        } else {
            self
        }
        #endif
    }
}
