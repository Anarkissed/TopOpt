// DroppedPieces — release 29 (LatticeReview's C and D, core 2f07dbf5; his ruling 12-08: NO refusal by share, no setting, no
// threshold: "He decides by picking the version or not"). A version whose printed body comes apart says so on its result:
//   bodies.dropped_pieces       [{center_mm, box_min_mm, box_max_mm, grams, share, touches_kept_part}], largest first, ≤ 64:
//                               the bodies the export dropped (in mm, in the frame the version's file is meshed in);
//   bodies.dropped_pieces_more  {count, grams, share}: the rest, summed;
//   bodies.joined_by_kept_part  [same six]: pieces held to the rest only through a kept part (the original part added back).
// Each is absent when nothing applies. The result says it in one centred note, in plain words (his rules: errors and notes
// are centred pop-ups, never a note at the bottom; never a face number), and its 3D view boxes what fell off.
import Foundation
import simd

public struct DroppedPiece: Equatable, Sendable {
    public var centreMM: SIMD3<Double>
    public var boxMinMM: SIMD3<Double>
    public var boxMaxMM: SIMD3<Double>
    /// Printed grams (the version's own basis).
    public var grams: Double
    /// Its printed voxels over all printed voxels of the version before any drop (0…1).
    public var share: Double
    public var touchesKeptPart: Bool

    public init(centreMM: SIMD3<Double>, boxMinMM: SIMD3<Double>, boxMaxMM: SIMD3<Double>, grams: Double, share: Double,
                touchesKeptPart: Bool = false) {
        self.centreMM = centreMM; self.boxMinMM = boxMinMM; self.boxMaxMM = boxMaxMM
        self.grams = grams; self.share = share; self.touchesKeptPart = touchesKeptPart
    }

    static func decode(_ o: [String: Any]) -> DroppedPiece? {
        func v3(_ k: String) -> SIMD3<Double>? {
            guard let a = o[k] as? [NSNumber], a.count == 3 else { return nil }
            return SIMD3(a[0].doubleValue, a[1].doubleValue, a[2].doubleValue)
        }
        guard let lo = v3("box_min_mm"), let hi = v3("box_max_mm") else { return nil }
        return DroppedPiece(centreMM: v3("center_mm") ?? (lo + hi) / 2, boxMinMM: simd_min(lo, hi), boxMaxMM: simd_max(lo, hi),
                            grams: (o["grams"] as? NSNumber)?.doubleValue ?? 0, share: (o["share"] as? NSNumber)?.doubleValue ?? 0,
                            touchesKeptPart: o["touches_kept_part"] as? Bool ?? false)
    }
}

/// A version's dropped and joined pieces (its `bodies` block); nil from `decode` when it has none of the three keys.
public struct DroppedPieces: Equatable, Sendable {
    public struct More: Equatable, Sendable {
        public var count: Int
        public var grams: Double
        public var share: Double
        public init(count: Int, grams: Double, share: Double) { self.count = count; self.grams = grams; self.share = share }
    }
    public var dropped: [DroppedPiece] = []
    public var more: More? = nil
    public var joined: [DroppedPiece] = []

    public init(dropped: [DroppedPiece] = [], more: More? = nil, joined: [DroppedPiece] = []) {
        self.dropped = dropped; self.more = more; self.joined = joined
    }

    public static func decode(_ b: [String: Any]?) -> DroppedPieces? {
        guard let b else { return nil }
        var p = DroppedPieces()
        p.dropped = (b["dropped_pieces"] as? [[String: Any]] ?? []).compactMap(DroppedPiece.decode)
        if let m = b["dropped_pieces_more"] as? [String: Any], let n = (m["count"] as? NSNumber)?.intValue, n > 0 {
            p.more = More(count: n, grams: (m["grams"] as? NSNumber)?.doubleValue ?? 0,
                          share: (m["share"] as? NSNumber)?.doubleValue ?? 0)
        }
        p.joined = (b["joined_by_kept_part"] as? [[String: Any]] ?? []).compactMap(DroppedPiece.decode)
        return p.isEmpty ? nil : p
    }

    public var isEmpty: Bool { dropped.isEmpty && more == nil && joined.isEmpty }
    /// Pieces fell off (not only joined by a kept part).
    public var fellOff: Bool { !dropped.isEmpty || more != nil }
}

// MARK: - the words (every string the note puts on the screen)

public enum DroppedPiecesWords {
    /// The note's title when pieces fell off (4 words).
    public static let title = "Some pieces fell off"
    /// The note's title when the version came out in pieces that the protected faces, added back, join (his words 12-09).
    public static let joinedTitle = "Your protected faces hold it together"
    /// His words (12-09), for a version joined again by the protected faces added back.
    public static let joinedLine = "This design came out in pieces. Adding your protected faces joins it into one piece again."
    /// Under the pieces' lines: where to look.
    public static let boxedLine = "Each is boxed on the part."
    /// How many pieces get a line of their own; the rest are summed.
    public static let listed = 3

    /// "12 g", "0.4 g".
    static func grams(_ g: Double) -> String { g >= 9.95 ? String(format: "%.0f g", g) : String(format: "%.1f g", g) }
    /// "3 %", "0.4 %", "less than 0.1 %" (share 0…1).
    static func percent(_ share: Double) -> String {
        let p = share * 100
        if p >= 9.95 { return String(format: "%.0f %%", p) }
        if p >= 0.05 { return String(format: "%.1f %%", p) }
        return "less than 0.1 %"
    }

    /// One piece: "12 g (3 %) fell off near the top".
    public static func line(_ p: DroppedPiece, place: String) -> String {
        grams(p.grams) + " (" + percent(p.share) + ") fell off " + place
    }

    /// The rest, summed: "4 more pieces, 2.1 g (0.5 %), fell off too".
    public static func moreLine(count: Int, grams g: Double, share: Double) -> String {
        "\(count) more piece\(count == 1 ? "" : "s"), " + grams(g) + " (" + percent(share) + "), fell off too"
    }

    /// WHERE, IN PLAIN WORDS (the builder's choice, listed in the report for him): the piece's middle against the whole part's
    /// box (the version's mesh and every piece), along the part's up as the result is drawn and across it. Up the part: the
    /// top third is "the top", the bottom third "the bottom"; across it: outside the middle third either way is "one side"
    /// (never left, right, front or back: those depend on where the view stands). Both: "at the top, to one side"; neither:
    /// "in the middle".
    public static func place(of c: SIMD3<Double>, partMin lo: SIMD3<Double>, partMax hi: SIMD3<Double>, up: SIMD3<Double>) -> String {
        let u = simd_length(up) > 1e-9 ? simd_normalize(up) : SIMD3<Double>(0, 1, 0)
        // two directions across the up
        let seed: SIMD3<Double> = abs(u.x) < 0.9 ? SIMD3(1, 0, 0) : SIMD3(0, 1, 0)
        let a = simd_normalize(simd_cross(u, seed)), b = simd_cross(u, a)
        let corners = (0..<8).map { i in SIMD3<Double>(i & 1 == 0 ? lo.x : hi.x, i & 2 == 0 ? lo.y : hi.y, i & 4 == 0 ? lo.z : hi.z) }
        func t(_ d: SIMD3<Double>) -> Double {
            let s = corners.map { simd_dot($0, d) }
            let mn = s.min() ?? 0, mx = s.max() ?? 0
            return mx - mn > 1e-9 ? (simd_dot(c, d) - mn) / (mx - mn) : 0.5
        }
        let tu = t(u)
        let side = [t(a), t(b)].contains { $0 < 1.0 / 3 || $0 > 2.0 / 3 }
        let top = tu > 2.0 / 3, bottom = tu < 1.0 / 3
        switch (top, bottom, side) {
        case (true, _, false): return "near the top"
        case (_, true, false): return "near the bottom"
        case (true, _, true): return "at the top, to one side"
        case (_, true, true): return "at the bottom, to one side"
        case (_, _, true): return "at one side"
        default: return "in the middle"
        }
    }

    /// The note: a title, and its lines (each a sentence).
    public struct Note: Equatable, Sendable {
        public var title: String
        public var lines: [String]
        public var text: String { lines.joined(separator: "\n") }
    }

    /// The note for a version's pieces. `partMin`/`partMax`: the version's mesh box (the pieces' boxes are added to it); `up`:
    /// the part's up as the result is drawn (model frame).
    public static func note(_ p: DroppedPieces, partMin: SIMD3<Double>, partMax: SIMD3<Double>, up: SIMD3<Double>) -> Note {
        var lo = partMin, hi = partMax
        for d in p.dropped + p.joined { lo = simd_min(lo, d.boxMinMM); hi = simd_max(hi, d.boxMaxMM) }
        var lines: [String] = []
        for d in p.dropped.prefix(listed) {
            lines.append(line(d, place: place(of: d.centreMM, partMin: lo, partMax: hi, up: up)) + ".")
        }
        let rest = p.dropped.dropFirst(listed)
        let restCount = rest.count + (p.more?.count ?? 0)
        if restCount > 0 {
            lines.append(moreLine(count: restCount, grams: rest.map(\.grams).reduce(0, +) + (p.more?.grams ?? 0),
                                  share: rest.map(\.share).reduce(0, +) + (p.more?.share ?? 0)) + ".")
        }
        if !p.dropped.isEmpty { lines.append(boxedLine) }
        if !p.joined.isEmpty { lines.append(joinedLine) }
        return Note(title: p.fellOff ? title : joinedTitle, lines: lines)
    }
}

extension DroppedPiecesWords {
    /// The check row's line: what fell off in all ("12 g (3 %) in all").
    public static func totalLine(grams g: Double, share: Double) -> String { grams(g) + " (" + percent(share) + ") in all" }
    /// The check row's line when the protected faces join it (5 words, his 12-09).
    public static let joinedDetail = "Held by your protected faces"

    /// The result's check row: a warning when pieces fell off (their places lit when it opens), a note when a kept part joins
    /// it; the whole note behind its (i).
    public static func check(_ p: DroppedPieces, note n: Note) -> ResultsCheck {
        let g = p.dropped.map(\.grams).reduce(0, +) + (p.more?.grams ?? 0)
        let sh = p.dropped.map(\.share).reduce(0, +) + (p.more?.share ?? 0)
        return ResultsCheck(kind: p.fellOff ? .warn : .info, title: n.title,
                            detail: p.fellOff ? totalLine(grams: g, share: sh) : joinedDetail,
                            places: p.dropped.map(\.centreMM), more: p.dropped.isEmpty ? nil : boxedLine, info: n.text)
    }

    /// The notes already said while the app is open — only where no project keeps them (previews, tests); the app keeps them in
    /// the version's project file (`AppModel.firstSight(ofNote:in:)`, the reviewer's 12-09 B).
    @MainActor static var said: Set<String> = []
    @MainActor static func firstTime(_ key: String) -> Bool { said.insert(key).inserted }

    /// ★ Release 29 (the reviewer's 12-09 B): one result's note, as the version's project file keeps it seen — the accepted
    /// version it is on (its place in the run's accepted list, the same after a restart) and its pieces (counts and the first
    /// piece's grams: a re-run result says its own note).
    public static func seenKey(variant: Int, _ p: DroppedPieces) -> String {
        "pieces·\(variant)·\(p.dropped.count)·\(p.joined.count)·"
            + String(format: "%.3f", p.dropped.first?.grams ?? p.joined.first?.grams ?? 0)
    }
}

extension AppModel {
    /// ★ Release 29 (the reviewer's 12-09 B: "Remember 'seen' per version IN THE PROJECT"): true the first time the note `key`
    /// shows on `project`'s version, and it is kept in that version's project file at once (that one field: its settings and
    /// any edit not saved yet are left as they are), so a note he closed stays closed after a restart; false once seen. A
    /// version not saved yet keeps it with its next save.
    @discardableResult
    public func firstSight(ofNote key: String, in project: ProjectModel) -> Bool {
        guard project.markNoteSeen(key) else { return false }
        if let seen = project.notesSeen, store.holdsProject(id: project.id), var snap = store.snapshot(id: project.id) {
            snap.notesSeen = seen
            try? store.save(snap)
        }
        return true
    }
}

extension DroppedPieces {
    /// What the result's 3D view boxes: each listed dropped piece (the summed rest has no place).
    public var boxes: [FailureSpotPaint.Box] {
        dropped.map { FailureSpotPaint.Box(lo: SIMD3<Float>($0.boxMinMM), hi: SIMD3<Float>($0.boxMaxMM)) }
    }
}
