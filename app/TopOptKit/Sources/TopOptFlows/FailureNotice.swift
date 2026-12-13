// FailureNotice — TO stage 5, section 7, the app's half (docs/design/to-rebuild/stages/stage-5-failure-notice.md, "Spec for
// #362"). His yes 2026-11-29: "Yes, opens by itself". His words for errors (11-20): "All errors should be nice looking Pop-ups
// at the centre of the screen in clear basic english. It should never be in small text and in technical language."
//
// Core writes ONE reason per failure, the `failure` block — {code, title, cause, fix, show_me, place, detail} — in report.json
// on a failed run (exit 1 or 4), in analysis_report.json, and on every refused version (`rejected_variants[i].failure`). The
// worker forwards it on the error event, and names a CLI that died with no report itself (out_of_memory /
// stopped_unexpectedly). The app shows it as ONE centred pop-up that opens by itself: the title, the cause, "Try this:" and
// the fix; "Show me" (only when core points at a place) lights the place on the part; "Run it again" only where a retry can
// help; the (i) "Show the details" opens `detail` (the engine's own words, never on the card itself). Never a face number.
//
// The words are core's (failure_notice.hpp, his approved catalogue). The app keeps a copy (`catalogue`) for the three ways a
// code arrives without its words: the iPad's in-process run (the bridge hands back the engine's text only), a report whose
// refused version names its reason but carries no block, and a block from a core that knew the code but not its words.
import Foundation
import simd
import SwiftUI
import TopOptDesign
import TopOptKit

public struct FailureNotice: Equatable, Sendable {
    /// Where "Show me" points (core's `place`): faces (never shown as numbers), the job's loads and anchors, or a box in model mm.
    public struct Place: Equatable, Sendable {
        public var faces: [Int] = []
        public var loadAndAnchors = false
        public var box: Box? = nil
        public struct Box: Equatable, Sendable {
            public var lo: SIMD3<Double>
            public var hi: SIMD3<Double>
            public init(lo: SIMD3<Double>, hi: SIMD3<Double>) { self.lo = simd_min(lo, hi); self.hi = simd_max(lo, hi) }
            public var centre: SIMD3<Double> { (lo + hi) / 2 }
        }
        public init(faces: [Int] = [], loadAndAnchors: Bool = false, box: Box? = nil) {
            self.faces = faces; self.loadAndAnchors = loadAndAnchors; self.box = box
        }
        public var isEmpty: Bool { faces.isEmpty && !loadAndAnchors && box == nil }
    }

    public var code: String
    public var title: String
    public var cause: String
    public var fix: String
    /// Core's `show_me`: the code can point at a place AND a place is present.
    public var showMe: Bool
    public var place: Place
    /// The engine's own words (behind "Show the details"); empty when there are none.
    public var detail: String

    public init(code: String, title: String = "", cause: String = "", fix: String = "", showMe: Bool = false,
                place: Place = Place(), detail: String = "") {
        self.code = code; self.title = title; self.cause = cause; self.fix = fix; self.showMe = showMe
        self.place = place; self.detail = detail
    }

    /// The code has words (core words `not_strong_enough`, `anchor_let_go`, `refused_other` with the code only: the app's own
    /// sheets say those).
    public var hasWords: Bool { !title.isEmpty }
    /// "Show me" is offered.
    public var offersShowMe: Bool { showMe && !place.isEmpty }
    /// "Run it again" is offered: only where a retry can help (his table).
    public var offersRunAgain: Bool { Self.runAgainCodes.contains(code) }
    public static let runAgainCodes: Set<String> = ["out_of_memory", "stopped_unexpectedly"]

    // MARK: - the catalogue (core/include/topopt/failure_notice.hpp, word for word; release 29's four from F1/F2)

    public struct Words: Equatable, Sendable {
        public let title: String
        public let cause: String
        public let fix: String
        /// The code can carry a place.
        public let showMe: Bool
    }

    public static let catalogue: [String: Words] = [
        // Step 1: versions refused for a reason other than strength.
        "version_path_lost": Words(title: "Choose a smaller weight saving",
                                   cause: "At this weight saving the design let go of the load.",
                                   fix: "Choose a smaller weight saving, or add an anchor nearer the load.", showMe: true),
        "version_ran_away": Words(title: "Choose a smaller weight saving",
                                  cause: "At this weight saving the design's maths ran away.",
                                  fix: "Choose a smaller weight saving.", showMe: false),
        "version_too_slow": Words(title: "Lower the detail level",
                                  cause: "This version ran far slower than the first, so it was stopped.",
                                  fix: "Lower the detail level, or choose a smaller weight saving.", showMe: false),
        // Steps 2 to 4: every way a run can fail.
        "model_unreadable": Words(title: "Re-export as a solid", cause: "This file holds surfaces only, or its skin has gaps.",
                                  fix: "Export it again from Shapr3D as a solid body (STEP or 3MF).", showMe: false),
        "no_force": Words(title: "Give this load a force", cause: "This load is set to zero.",
                          fix: "Enter its force in the load settings.", showMe: true),
        "face_too_small": Words(title: "Pick a larger load face", cause: "This load face is finer than the detail level sees.",
                                fix: "Pick a larger face, or raise the detail level.", showMe: true),
        "anchor_too_small": Words(title: "Pick larger anchor faces",
                                  cause: "These anchor faces are finer than the detail level sees.",
                                  fix: "Pick larger faces, or raise the detail level.", showMe: true),
        "path_severed": Words(title: "Shrink this keep-clear zone",
                              cause: "This keep-clear zone sits across the only way from the load to an anchor.",
                              fix: "Make it smaller, or move it aside.", showMe: true),
        "load_unheld": Words(title: "Join this piece", cause: "This loaded piece doesn't touch any anchor face, so nothing holds it.",
                             fix: "Join it to the rest of the part, or add an anchor on it.", showMe: true),
        // Release 29 (F1/F2, "not held": a piece is held only when it reaches an anchor).
        "not_held": Words(title: "Anchor this part", cause: "This part doesn't touch any anchor face, so nothing holds it.",
                          fix: "Add an anchor on it, or join it to an anchored piece.", showMe: false),
        "anchor_line": Words(title: "Widen the anchor", cause: "This part touches its anchors only along one line.",
                             fix: "Anchor a face, or add a second anchor.", showMe: false),
        "kept_part_loose": Words(title: "Join your protected face", cause: "One protected face ended up on a piece that doesn't touch any anchor face, so nothing holds it.",
                                 fix: "Pick a heavier version, or add an anchor on that piece.", showMe: false),
        "moves_too_far": Words(title: "Check the anchors",
                               cause: "Under its load this part moves more than ten times its own size.",
                               fix: "Hold it with a larger anchor, or lower the load.", showMe: false),
        "solve_stalled": Words(title: "Thicken this area", cause: "This area is held so loosely that the maths keeps moving.",
                               fix: "Thicken it or join it to the rest; an anchor near it also works.", showMe: true),
        "no_material": Words(title: "Choose a smaller weight saving",
                             cause: "At this weight saving too little material is left to carry the load.",
                             fix: "Choose a smaller weight saving.", showMe: true),
        "scenario_too_light": Words(title: "Raise this scenario's load", cause: "This scenario is too light to shape the design.",
                                    fix: "Raise its load, or remove the scenario.", showMe: false),
        "out_of_memory": Words(title: "Lower the detail level",
                               cause: "At this detail level the part needs more memory than this Mac has free.",
                               fix: "Lower the detail level, or close other apps and run it again.", showMe: false),
        "stopped_unexpectedly": Words(title: "Run it once more", cause: "The run stopped before it could report why.",
                                      fix: "Run it again; if it stops again, send us the report.", showMe: false),
        "unknown": Words(title: "Send us the report", cause: "Something unexpected stopped the run.",
                         fix: "Send us the report from \"Show the details\".", showMe: false),
    ]

    /// The notice for `code` in the catalogue's words; nil when the catalogue has none for it (the app's own sheets say it).
    public static func of(code: String, place: Place = Place(), detail: String = "") -> FailureNotice? {
        guard let w = catalogue[code] else { return nil }
        return FailureNotice(code: code, title: w.title, cause: w.cause, fix: w.fix, showMe: w.showMe && !place.isEmpty,
                             place: place, detail: detail)
    }

    // MARK: - reading core's block

    /// The `failure` block (a JSON object). A block that carries a code but not its words takes the catalogue's; nil when it is
    /// not a block.
    public static func parse(_ any: Any?) -> FailureNotice? {
        guard let o = any as? [String: Any], let code = o["code"] as? String, !code.isEmpty else { return nil }
        var place = Place()
        if let p = o["place"] as? [String: Any] {
            place.faces = (p["faces"] as? [NSNumber] ?? []).map(\.intValue).filter { $0 >= 0 }
            place.loadAndAnchors = (p["load_and_anchors"] as? Bool) ?? false
            if let b = p["box_mm"] as? [[NSNumber]], b.count == 2, b[0].count == 3, b[1].count == 3 {
                place.box = Place.Box(lo: SIMD3(b[0][0].doubleValue, b[0][1].doubleValue, b[0][2].doubleValue),
                                      hi: SIMD3(b[1][0].doubleValue, b[1][1].doubleValue, b[1][2].doubleValue))
            }
        }
        let detail = o["detail"] as? String ?? ""
        let title = o["title"] as? String ?? ""
        guard !title.isEmpty else {
            return of(code: code, place: place, detail: detail) ?? FailureNotice(code: code, place: place, detail: detail)
        }
        let showMe = (o["show_me"] as? Bool) ?? (catalogue[code]?.showMe ?? false)
        return FailureNotice(code: code, title: title, cause: o["cause"] as? String ?? "", fix: o["fix"] as? String ?? "",
                             showMe: showMe && !place.isEmpty, place: place, detail: detail)
    }

    /// Core's reason → code for a refused version (failure_notice.hpp `failure_code_for_rejection`, the same text tests,
    /// release 29's not-held reasons included). "" for an empty reason.
    public static func code(forRejection reason: String) -> String {
        if reason.isEmpty { return "" }
        switch reason {
        case "rung infeasible (load path lost)", "load path not connected": return "version_path_lost"
        case "rung diverging (objective exploded)": return "version_ran_away"
        case "iteration time budget exceeded": return "version_too_slow"
        case "the load has no path to a mount": return "load_unheld"
        default: break
        }
        // release 29 (F1/F2): the reason alone, or after a scenario's name ("Scenario “X”: not held: ...")
        if reason.hasSuffix("not held: the part reaches no anchor") { return "not_held" }
        if reason.hasSuffix("not held: a loaded piece reaches no anchor") { return "load_unheld" }
        if reason.hasSuffix("not held: the part touches its anchors only along a line, so it can turn") { return "anchor_line" }
        if reason.hasSuffix("not held: one of your kept parts is not joined to the part") { return "kept_part_loose" }
        if reason.hasSuffix("not held: the part moves more than ten times its own size under the load") { return "moves_too_far" }
        if reason.hasPrefix("rung non-convergent") || reason.contains("did not converge") { return "solve_stalled" }
        if reason == "margin below required" { return "not_strong_enough" }
        if reason == "anchored piece detached" { return "anchor_let_go" }
        if reason.contains("load has no path to its anchors") { return "version_path_lost" }
        return "refused_other"
    }

    /// Release 29's not-held codes (F1/F2): a reason that maps to one of these is said even when no block came with it.
    static let notHeldCodes: Set<String> = ["not_held", "anchor_line", "kept_part_loose", "moves_too_far"]

    /// One refused version (a `rejected_variants` entry): its block, else (release 29) a not-held reason mapped to its words.
    public static func ofRefused(_ v: [String: Any]) -> FailureNotice? {
        if let n = parse(v["failure"]) { return n }
        let reason = v["rejection_reason"] as? String ?? ""
        let code = code(forRejection: reason)
        guard notHeldCodes.contains(code) else { return nil }
        return of(code: code)
    }

    /// When every version is refused: the LAST refused version's notice (its block, or a not-held reason), nil when it has none.
    public static func lastRefused(reportJSON: Data?) -> FailureNotice? {
        guard let d = reportJSON, let r = (try? JSONSerialization.jsonObject(with: d)) as? [String: Any] else { return nil }
        return lastRefused(report: r)
    }

    public static func lastRefused(report r: [String: Any]) -> FailureNotice? {
        guard let last = (r["rejected_variants"] as? [[String: Any]])?.last else { return nil }
        return ofRefused(last)
    }

    /// The iPad's in-process run: the bridge hands back the engine's text only (bridge.cpp's guard; core's block is written by
    /// the CLI). Named from that text where core's own text says it — out of memory, the 45-minute net, a scenario too light —
    /// else `unknown` ("Send us the report"), the engine's words in `detail` either way.
    /// ★ Release 29 (the reviewer's 12-09 A, his "agreed"): this is the device's OWN run, so its words name this device —
    /// "…than this iPad has free." on the iPad (`iPad`: the platform; a test passes either). A run the iPad sent to the Mac keeps
    /// core's "this Mac": the Mac's memory ran out (core's block, read by `parse`).
    public static func fromEngineMessage(_ message: String, iPad: Bool = FailureNoticeWords.onIPad) -> FailureNotice {
        let m = message.trimmingCharacters(in: .whitespacesAndNewlines)
        let code: String
        if m.contains("bad_alloc") { code = "out_of_memory" }
        else if m.contains("stopped: the solver did not converge") { code = "solve_stalled" }   // fea.hpp kSolverStoppedMessage
        else if m.contains("Scenario"), m.contains("too light") { code = "scenario_too_light" }   // failure_code_for_message
        else { code = "unknown" }
        var n = of(code: code, detail: m) ?? FailureNotice(code: code, detail: m)
        n.cause = FailureNoticeWords.onThisDevice(n.cause, iPad: iPad)
        return n
    }
}

extension FailureNotice {
    /// The notice in the app's shared centred pop-up (a failure outside a run's own card: the print orientation's check): its
    /// title, its cause and "Try this:", Close, and the (i) "Show the details" beside the title when there are details.
    @MainActor public func popUp() {
        AppPopups.shared.choose(title, cause + (fix.isEmpty ? "" : "\n\n" + FailureNoticeWords.tryThis + " " + fix),
                                log: detail.isEmpty ? nil : detail,
                                first: (FailureNoticeWords.close, {}), second: nil, dismiss: nil,
                                why: detail.isEmpty ? nil : (FailureNoticeWords.details, detail))
    }
}

/// An error that carries the notice its pop-up says (a worker's error event, the iPad's bridge run).
public protocol FailureNoticeCarrying: Error {
    var failureNotice: FailureNotice? { get }
}

/// The iPad's run failed in the engine: its notice, and the engine's own words.
public struct FailureNoticeError: FailureNoticeCarrying, CustomStringConvertible {
    public let notice: FailureNotice
    public let message: String
    public init(_ notice: FailureNotice, message: String) { self.notice = notice; self.message = message }
    public var failureNotice: FailureNotice? { notice }
    public var description: String { message }
}

// MARK: - the words on the pop-up's buttons (five words or fewer each)

public enum FailureNoticeWords {
    public static let tryThis = "Try this:"
    public static let showMe = "Show me"
    public static let close = "Close"
    public static let runAgain = "Run it again"
    /// The (i) link (3 words): it opens `detail`.
    public static let details = "Show the details"

    /// ★ Release 29 (the reviewer's 12-09 A): core's catalogue names the Mac (its CLI's run: "…than this Mac has free."); the
    /// iPad's own run names the iPad. The catalogue stays core's, word for word: the word is swapped where the iPad's run is said.
    static let thisMac = "this Mac"
    public static let thisIPad = "this iPad"
    /// The app runs on an iPad.
    public static let onIPad: Bool = {
        #if os(iOS)
        return true
        #else
        return false
        #endif
    }()
    /// `s` said of a run on this device: "this Mac" becomes "this iPad" on the iPad; anything else as it is.
    public static func onThisDevice(_ s: String, iPad: Bool = onIPad) -> String {
        iPad ? s.replacingOccurrences(of: thisMac, with: thisIPad) : s
    }
}

// MARK: - the pop-up

/// The ONE centred pop-up for a failure: the title, the cause, "Try this:" and the fix, the (i) "Show the details", and its
/// buttons — "Show me" (a place to show), "Run it again" (out of memory, stopped unexpectedly), "Close". Drawn by RunScreen
/// over its scrim (the run's failure) — centred, never at the bottom. Every button is 44 pt tall.
struct FailureNoticeCard: View {
    let notice: FailureNotice
    var showMe: (() -> Void)? = nil
    var runAgain: (() -> Void)? = nil
    let close: () -> Void

    var body: some View {
        GlassSheet {
            VStack(spacing: DS.Space.m) {
                Image(systemName: "exclamationmark.triangle.fill")
                    .font(.system(size: 30, weight: .semibold))
                    .foregroundStyle(DS.Color.warning.color)
                    .padding(.bottom, DS.Space.xs)
                Text(notice.title)
                    .dsStyle(DS.TypeScale.title)
                    .foregroundStyle(DS.Color.textPrimary.color)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .accessibilityIdentifier("failure-notice-title")
                Text(notice.cause)
                    .dsStyle(DS.TypeScale.body)
                    .foregroundStyle(DS.Color.textSecondary.color)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .accessibilityIdentifier("failure-notice-cause")
                if !notice.fix.isEmpty {
                    (Text(FailureNoticeWords.tryThis + " ").bold() + Text(notice.fix))
                        .dsStyle(DS.TypeScale.body)
                        .foregroundStyle(DS.Color.textPrimary.color)
                        .multilineTextAlignment(.center)
                        .fixedSize(horizontal: false, vertical: true)
                        .accessibilityIdentifier("failure-notice-fix")
                }
                if !notice.detail.isEmpty {
                    Button { AppPopups.shared.help(notice.title, notice.detail) } label: {
                        HStack(spacing: DS.Space.xs) {
                            AppInfoGlyph()   // the app's one (i)
                            Text(FailureNoticeWords.details)
                                .font(.system(size: 14, weight: .semibold))
                                .foregroundStyle(DS.Color.accent.color)
                        }
                        .frame(minHeight: 44).contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityIdentifier("failure-notice-details")
                    .background(CornerPairStyle.publish("failureNoticeDetails"))
                }
                PopupButtons(spacing: DS.Space.m) {   // ★ his 12-13: two side by side (Close left), three stacked (Close last)
                    if let showMe {
                        PillButton(FailureNoticeWords.showMe, action: showMe)
                            .background(CornerPairStyle.publish("failureNoticeShowMe"))
                            .accessibilityIdentifier("failure-notice-show-me")
                    }
                    if let runAgain {
                        PillButton(FailureNoticeWords.runAgain, style: showMe == nil ? .primary : .secondary, action: runAgain)
                            .background(CornerPairStyle.publish("failureNoticeRunAgain"))
                            .accessibilityIdentifier("failure-notice-run-again")
                    }
                    PillButton(FailureNoticeWords.close, style: .secondary, action: close)
                        .background(CornerPairStyle.publish("failureNoticeClose"))
                        .accessibilityIdentifier("failure-notice-close")
                }
                .padding(.top, DS.Space.s)
            }
            .padding(DS.Space.xl2)
            .frame(width: 440)
        }
        .background(CornerPairStyle.publish("failureNoticeCard"))
        .onAppear { if FlexibleSaid.recording { Self.said.append(notice) } }
    }

    /// What each pop-up said, while a test records (FlexibleSaid.recording): hosted tests have no accessibility tree.
    @MainActor static var said: [FailureNotice] = []
}
