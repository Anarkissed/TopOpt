// TouchTargetTests — the 44 pt rule's split (his ruling 12-11, TouchTarget.swift), headless: every target reaches 44 × 44
// where the room allows, two neighbours split the gap between them and never overlap (one that never grows leaves the
// whole gap to the other), the free side takes what the crowded side cannot, a target drawn inside another is not its
// neighbour, and a panel's "N more" cue never reaches into the row its fold cuts (only the row's shown part counts).

import XCTest
import SwiftUI
@testable import TopOptDesign

final class TouchTargetTests: XCTestCase {

    private func touch(_ drawn: [String: CGRect]) -> [String: CGRect] {
        let g = DSTouch.resolve(drawn)
        return drawn.reduce(into: [:]) { $0[$1.key] = g[$1.key]!.apply(to: $1.value) }
    }

    private func assertFinger(_ r: CGRect, _ what: String, file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertGreaterThanOrEqual(r.width, 44 - 0.01, "\(what): \(r.width) wide", file: file, line: line)
        XCTAssertGreaterThanOrEqual(r.height, 44 - 0.01, "\(what): \(r.height) tall", file: file, line: line)
    }

    private func assertApart(_ a: CGRect, _ b: CGRect, _ what: String, file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertFalse(a.insetBy(dx: 0.01, dy: 0.01).intersects(b.insetBy(dx: 0.01, dy: 0.01)), "\(what): \(a) over \(b)",
                       file: file, line: line)
    }

    func testAloneGrowsEvenlyToFortyFour() {
        XCTAssertEqual(DSTouch.resolve(["one": CGRect(x: 0, y: 0, width: 28, height: 20)])["one"],
                       DSTouchGrowth(top: 12, left: 8, bottom: 12, right: 8))
        XCTAssertEqual(DSTouch.resolve(["one": CGRect(x: 0, y: 0, width: 64, height: 48)])["one"], .zero,
                       "a control already 44 or more never grows")
        let r = touch(["one": CGRect(x: 100, y: 100, width: 51, height: 31)])["one"]!
        XCTAssertEqual(r, CGRect(x: 100, y: 93.5, width: 51, height: 44), "a 51 × 31 switch: 6.5 pt above and below")
    }

    func testTwoNeighboursSplitTheGapAndTheFreeSidesTakeTheRest() {
        // two small segments, 34 × 28, 2 pt apart (SegmentedGlass small)
        let a = CGRect(x: 100, y: 100, width: 34, height: 28), b = CGRect(x: 136, y: 100, width: 34, height: 28)
        let t = touch(["a": a, "b": b])
        assertFinger(t["a"]!, "a"); assertFinger(t["b"]!, "b")
        assertApart(t["a"]!, t["b"]!, "the two segments")
        XCTAssertEqual(t["a"]!.maxX, 135, accuracy: 0.02, "a takes its half of the 2 pt gap")
        XCTAssertEqual(t["b"]!.minX, 135, accuracy: 0.02, "b takes the other half")
        XCTAssertEqual(t["a"]!.minX, 100 - 9, accuracy: 0.02, "a's free left side takes the rest (10 − 1)")
    }

    func testAMiddleTargetBoxedInOnBothSidesIsReportedNotOverlapped() {
        let a = CGRect(x: 100, y: 100, width: 30, height: 28), b = CGRect(x: 132, y: 100, width: 30, height: 28)
        let c = CGRect(x: 164, y: 100, width: 30, height: 28)
        let t = touch(["a": a, "b": b, "c": c])
        assertApart(t["a"]!, t["b"]!, "a and b"); assertApart(t["b"]!, t["c"]!, "b and c")
        // ★ release 30 (the smarter split): a and c reach 44 from their free far sides, so b takes both gaps whole
        XCTAssertEqual(t["b"]!.width, 34, accuracy: 0.02, "boxed in: both gaps, never past them (the rule never overlaps)")
        XCTAssertEqual(t["b"]!.height, 44, accuracy: 0.02, "its free axis still grows")
        assertFinger(t["a"]!, "a, from its free side"); assertFinger(t["c"]!, "c, from its free side")
    }

    /// ★ Release 30 (his 12-13 ruling 32 b, the smarter split): "What these words mean" on the 11-inch — 3 pt under the
    /// panel's header, 7.5 pt over Process's (i), each needing growth too. Half of each gap left it 40 pt; the header (free
    /// above) and the (i) (free below) reach 44 without their halves, so they yield them: every one of the three reaches 44.
    func testATargetShortOfFortyFourTakesTheGapItsNeighbourCanSpare() {
        let header = CGRect(x: 0, y: 0, width: 350, height: 38), link = CGRect(x: 10, y: 41, width: 113, height: 35)
        let info = CGRect(x: 10, y: 83.5, width: 35, height: 35)
        let t = touch(["header": header, "link": link, "info": info])
        assertFinger(t["link"]!, "★ the link")
        assertFinger(t["header"]!, "the header, from its free top")
        assertFinger(t["info"]!, "the (i), from its free bottom")
        assertApart(t["header"]!, t["link"]!, "header and link"); assertApart(t["link"]!, t["info"]!, "link and (i)")
        // RED CONTROL: with no room on their far sides (two more targets right against them), nobody can spare: half each
        let above = CGRect(x: 0, y: -45, width: 350, height: 44.5), below = CGRect(x: 10, y: 119, width: 35, height: 44)
        let u = touch(["header": header, "link": link, "info": info, "above": above, "below": below])
        XCTAssertLessThan(u["link"]!.height, 44, "boxed in for real: the link stays short (reported, never overlapped)")
        for (a, b) in [("above", "header"), ("header", "link"), ("link", "info"), ("info", "below")] { assertApart(u[a]!, u[b]!, "\(a) and \(b)") }
    }

    /// The smarter split never changes a gap that already serves both: the same growth as half and half.
    func testTheSmarterSplitLeavesAGapThatServesBothAlone() {
        let a = CGRect(x: 100, y: 100, width: 34, height: 28), b = CGRect(x: 140, y: 100, width: 34, height: 28)
        let t = touch(["a": a, "b": b])
        XCTAssertEqual(t["a"]!.maxX, 137, accuracy: 0.02, "a takes its half of the 6 pt gap")
        XCTAssertEqual(t["b"]!.minX, 137, accuracy: 0.02, "b the other half")
    }

    func testRowsAndControlsAlreadyFortyFourNeverMove() {
        let rows = (0..<4).map { CGRect(x: 0, y: CGFloat($0) * 48, width: 348, height: 48) }
        let t = touch(Dictionary(uniqueKeysWithValues: rows.enumerated().map { ("r\($0.offset)", $0.element) }))
        for (k, r) in t { XCTAssertEqual(r, rows[Int(k.dropFirst())!], "\(k) keeps its drawn frame") }
    }

    func testATargetInsideAnotherIsNotItsNeighbour() {
        let row = CGRect(x: 0, y: 0, width: 348, height: 48), name = CGRect(x: 40, y: 15, width: 80, height: 18)
        let t = touch(["row": row, "name": name])
        XCTAssertEqual(t["row"], row)
        XCTAssertEqual(t["name"], CGRect(x: 40, y: 2, width: 80, height: 44), "the inner one grows evenly, on top as before")
    }

    func testCornerToCornerNeighboursPartAlongTheWiderGap() {
        let a = CGRect(x: 0, y: 0, width: 30, height: 30), b = CGRect(x: 36, y: 32, width: 30, height: 30)
        let t = touch(["a": a, "b": b])
        assertFinger(t["a"]!, "a"); assertFinger(t["b"]!, "b")
        assertApart(t["a"]!, t["b"]!, "corner to corner")
    }

    func testANeighbourThatNeverGrowsLeavesTheWholeGap() {
        // a 30 pt chip 6 pt left of a 44 pt button: the chip may take all 6 (the button never grows toward it)
        let chip = CGRect(x: 100, y: 100, width: 30, height: 44), button = CGRect(x: 136, y: 100, width: 44, height: 44)
        let t = touch(["chip": chip, "button": button])
        XCTAssertEqual(t["chip"]!.maxX, 136, accuracy: 0.02, "the whole gap, up to the button's edge")
        XCTAssertEqual(t["button"], button, "the button keeps its own frame")
        assertFinger(t["chip"]!, "the chip"); assertApart(t["chip"]!, t["button"]!, "chip and button")
    }

    func testAPanelsMoreCueNeverReachesIntoTheRowItsFoldCuts() {
        // B2 (the review's numbers): a 348 pt panel, 48 pt rows, the fold cutting a row so v pt of it shows; the cue (28 pt)
        // sits on the fold. Only what the body shows counts: the row above, the cut row's shown part, the cue.
        let fold: CGFloat = 300
        for v: CGFloat in [12, 20, 30, 40] {
            let above = CGRect(x: 0, y: fold - v - 48, width: 348, height: 48)
            let cut = CGRect(x: 0, y: fold - v, width: 348, height: v)
            let cue = CGRect(x: 0, y: fold, width: 348, height: 28)
            let t = touch(["above": above, "cut": cut, "cue": cue])
            XCTAssertEqual(t["cue"]!.minY, fold, accuracy: 0.02, "v \(v): the cue never reaches up into the cut row")
            XCTAssertEqual(t["cue"]!.maxY, fold + 44, accuracy: 0.02, "v \(v): it takes its 16 pt below")
            assertApart(t["cut"]!, t["cue"]!, "v \(v): the cut row and the cue")
            assertApart(t["above"]!, t["cut"]!, "v \(v): the row above and the cut row")
        }
    }

    func testPartlyOverlappingDrawingsNeverGrowTowardEachOther() {
        // a panel's 28 pt cue over the last row scrolled under it
        let cue = CGRect(x: 0, y: 200, width: 348, height: 28), row = CGRect(x: 0, y: 170, width: 348, height: 48)
        let t = touch(["cue": cue, "row": row])
        XCTAssertEqual(t["cue"]!.minY, 200, accuracy: 0.02, "the cue never grows up into the row")
        XCTAssertEqual(t["cue"]!.maxY, 244, accuracy: 0.02, "it takes its 16 pt below")
    }

    func testAScrollNeverReadsAsANewGrowth() {
        let a = CGRect(x: 100, y: 100.1, width: 34, height: 28), b = CGRect(x: 136, y: 100.1, width: 34, height: 28)
        let g0 = DSTouch.resolve(["a": a, "b": b])
        let g1 = DSTouch.resolve(["a": a.offsetBy(dx: 1234.567, dy: 987.654), "b": b.offsetBy(dx: 1234.567, dy: 987.654)])
        XCTAssertEqual(g0, g1, "the same targets, scrolled: the same growth (no update per frame)")
    }
}
