// DroppedPiecesTests — release 29 (C, D; core 2f07dbf5; his ruling 12-08: no refusal by share, no setting, no threshold):
// a version's `bodies.dropped_pieces` / `dropped_pieces_more` / `joined_by_kept_part`, read as core writes them, said in plain
// words (where, never a face number), and boxed on the result's 3D view; and FailureSpotPaint, what "Show me" lights.
import XCTest
import simd
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class DroppedPiecesTests: XCTestCase {

    /// A `bodies` block as core's report.cpp (2f07dbf5) writes it.
    private func bodies(dropped: Int = 1, more: Bool = false, joined: Bool = false) -> [String: Any] {
        var b: [String: Any] = ["exported": 1, "specks_dropped": 0, "speck_voxels": 0, "speck_volume_mm3": 0,
                                "anchored_pieces_lost": 0, "lost_anchor_voxels": 0, "lost_anchor_face_ids": [],
                                "lost_anchor_region_ids": [], "bridges": 0, "bridge_voxels": 0]
        let piece: (Double, Double, Double) -> [String: Any] = { x, g, s in
            ["center_mm": [x, 95, 10], "box_min_mm": [x - 4, 90, 6], "box_max_mm": [x + 4, 100, 14], "grams": g, "share": s,
             "touches_kept_part": false]
        }
        if dropped > 0 {
            b["dropped_pieces"] = [piece(50, 12.4, 0.031), piece(10, 3.2, 0.008), piece(90, 0.4, 0.001), piece(48, 0.2, 0.001)]
                .prefix(dropped).map { $0 }
        }
        if more { b["dropped_pieces_more"] = ["count": 7, "grams": 0.6, "share": 0.002] }
        if joined { b["joined_by_kept_part"] = [["center_mm": [50, 50, 10], "box_min_mm": [40, 40, 0], "box_max_mm": [60, 60, 20],
                                                 "grams": 20, "share": 0.05, "touches_kept_part": true]] }
        return b
    }

    func testCoresBlockIsReadAsWritten() throws {
        XCTAssertNil(DroppedPieces.decode(bodies(dropped: 0)), "absent when nothing applies")
        let p = try XCTUnwrap(DroppedPieces.decode(bodies(dropped: 2, more: true, joined: true)))
        XCTAssertEqual(p.dropped.count, 2)
        XCTAssertEqual(p.dropped[0].grams, 12.4)
        XCTAssertEqual(p.dropped[0].share, 0.031)
        XCTAssertEqual(p.dropped[0].centreMM, SIMD3(50, 95, 10))
        XCTAssertEqual(p.dropped[0].boxMinMM, SIMD3(46, 90, 6))
        XCTAssertEqual(p.more, .init(count: 7, grams: 0.6, share: 0.002))
        XCTAssertEqual(p.joined.count, 1)
        XCTAssertTrue(p.joined[0].touchesKeptPart)
        XCTAssertTrue(p.fellOff)
        // through the report's rows (VariantBodies)
        let report: [String: Any] = ["variants": [["volume_fraction": 0.4, "accepted": true, "bodies": bodies()]]]
        let b = try XCTUnwrap(RunReportBlocks.decode(reportJSON: JSONSerialization.data(withJSONObject: report)))
        XCTAssertEqual(b.rows.first?.bodies?.pieces?.dropped.count, 1)
    }

    func testTheResultReadsItsOwnVersionsPieces() throws {
        func v(_ vf: Double) -> OptimizeVariant {
            OptimizeVariant(requestedVolumeFraction: vf, achievedVolumeFraction: vf, massGrams: 10, supportVolumeVoxels: 0,
                            meshTriangleCount: 1, worstCaseMargin: 2, accepted: true, v3Passes: true,
                            meshVertices: [0, 0, 0, 1, 0, 0, 0, 1, 0], meshIndices: [0, 1, 2])
        }
        let report: [String: Any] = ["variants": [["volume_fraction": 0.5, "accepted": true, "bodies": ["exported": 1]],
                                                  ["volume_fraction": 0.3, "accepted": true, "bodies": bodies(dropped: 2)]]]
        let o = OptimizeOutcome(variants: [v(0.5), v(0.3)], stoppedOnMargin: false, cancelled: false, acceptedCount: 2,
                                reportJSON: try JSONSerialization.data(withJSONObject: report))
        let m = ResultsModel(projectName: "P", outcome: o)
        let whole = try XCTUnwrap(m.tabs.first { !$0.isLatticed && m.requestedVolumeFraction(of: $0) == 0.5 })
        let apart = try XCTUnwrap(m.tabs.first { !$0.isLatticed && m.requestedVolumeFraction(of: $0) == 0.3 })
        XCTAssertNil(m.droppedPieces(whole), "a version in one piece says nothing")
        XCTAssertEqual(m.droppedPieces(apart)?.dropped.count, 2, "★ the version that came apart, its own pieces")
    }

    func testThePlaceInPlainWords() {
        let lo = SIMD3<Double>(0, 0, 0), hi = SIMD3<Double>(100, 100, 20), up = SIMD3<Double>(0, 1, 0)
        func at(_ x: Double, _ y: Double, _ z: Double) -> String {
            DroppedPiecesWords.place(of: SIMD3(x, y, z), partMin: lo, partMax: hi, up: up)
        }
        XCTAssertEqual(at(50, 95, 10), "near the top")
        XCTAssertEqual(at(50, 5, 10), "near the bottom")
        XCTAssertEqual(at(50, 50, 10), "in the middle")
        XCTAssertEqual(at(5, 50, 10), "at one side")
        XCTAssertEqual(at(95, 95, 10), "at the top, to one side")
        XCTAssertEqual(at(50, 5, 19), "at the bottom, to one side")
        // the part's own up as it is drawn (a part printed on its side)
        XCTAssertEqual(DroppedPiecesWords.place(of: SIMD3(50, 50, 19), partMin: lo, partMax: hi, up: SIMD3(0, 0, 1)), "near the top")
    }

    func testTheNoteSaysEachPieceThenTheRestThenWhereToLook() throws {
        let p = try XCTUnwrap(DroppedPieces.decode(bodies(dropped: 4, more: true)))
        let n = DroppedPiecesWords.note(p, partMin: SIMD3(0, 0, 0), partMax: SIMD3(100, 100, 20), up: SIMD3(0, 1, 0))
        XCTAssertEqual(n.title, "Some pieces fell off")
        XCTAssertEqual(n.lines, [
            "12 g (3.1 %) fell off near the top.",
            "3.2 g (0.8 %) fell off at the top, to one side.",
            "0.4 g (0.1 %) fell off at the top, to one side.",
            "8 more pieces, 0.8 g (0.3 %), fell off too.",
            "Each is boxed on the part.",
        ])
        let one = DroppedPiecesWords.note(try XCTUnwrap(DroppedPieces.decode(bodies())), partMin: .zero,
                                          partMax: SIMD3(100, 100, 20), up: SIMD3(0, 1, 0))
        XCTAssertEqual(one.text, "12 g (3.1 %) fell off near the top.\nEach is boxed on the part.")
    }

    func testOnlyJoinedByAKeptPartSaysHisWords() throws {
        let p = try XCTUnwrap(DroppedPieces.decode(bodies(dropped: 0, joined: true)))
        XCTAssertFalse(p.fellOff)
        let n = DroppedPiecesWords.note(p, partMin: .zero, partMax: SIMD3(100, 100, 20), up: SIMD3(0, 1, 0))
        XCTAssertEqual(n.title, "Your protected faces hold it together")
        XCTAssertEqual(n.lines, ["This design came out in pieces. Adding your protected faces joins it into one piece again."])
        let c = DroppedPiecesWords.check(p, note: n)
        XCTAssertEqual(c.kind, .info)
        XCTAssertEqual(c.detail, "Held by your protected faces")
        XCTAssertTrue(c.places.isEmpty)
        XCTAssertTrue(p.boxes.isEmpty, "nothing fell off: nothing boxed")
    }

    func testTheCheckRowAndItsBoxes() throws {
        let p = try XCTUnwrap(DroppedPieces.decode(bodies(dropped: 2, more: true)))
        let n = DroppedPiecesWords.note(p, partMin: .zero, partMax: SIMD3(100, 100, 20), up: SIMD3(0, 1, 0))
        let c = DroppedPiecesWords.check(p, note: n)
        XCTAssertEqual(c.kind, .warn)
        XCTAssertEqual(c.title, "Some pieces fell off")
        XCTAssertEqual(c.detail, "16 g (4.1 %) in all")
        XCTAssertEqual(c.places, [SIMD3(50, 95, 10), SIMD3(10, 95, 10)], "its places lit when the row opens")
        XCTAssertEqual(c.info, n.text, "the whole note behind its (i)")
        let d = FailureSpotPaint.drawing(boxes: p.boxes, partDiagonal: 100)
        // each box: 6 faint faces (2 triangles) + 12 edges (4 quads of 2 triangles); 3 vertices a triangle, 7 floats a vertex
        XCTAssertEqual(d.faces.count, 2 * (6 * 2 + 12 * 4 * 2) * 3 * 7)
        XCTAssertEqual(d.centre, SIMD3<Float>(30, 95, 10))
        XCTAssertNotEqual(d.key, FailureSpotPaint.drawing(boxes: Array(p.boxes.prefix(1)), partDiagonal: 100).key)
    }

    // MARK: what "Show me" lights (FailureSpotPaint)

    /// A 10 mm cube's flat mesh: 12 triangles, face id = its side (0…5, two triangles each).
    private func cube() -> (p: [Float], n: [Float], ids: [Int32]) {
        let v: [SIMD3<Float>] = [[0, 0, 0], [10, 0, 0], [10, 10, 0], [0, 10, 0], [0, 0, 10], [10, 0, 10], [10, 10, 10], [0, 10, 10]]
        let tris: [(Int, Int, Int, Int32)] = [(0, 3, 2, 0), (0, 2, 1, 0), (4, 5, 6, 1), (4, 6, 7, 1), (0, 1, 5, 2), (0, 5, 4, 2),
                                              (2, 3, 7, 3), (2, 7, 6, 3), (1, 2, 6, 4), (1, 6, 5, 4), (0, 4, 7, 5), (0, 7, 3, 5)]
        var p: [Float] = [], n: [Float] = [], ids: [Int32] = []
        for (a, b, c, f) in tris {
            let nn = simd_normalize(simd_cross(v[b] - v[a], v[c] - v[a]))
            for q in [v[a], v[b], v[c]] { p += [q.x, q.y, q.z]; n += [nn.x, nn.y, nn.z] }
            ids.append(f)
        }
        return (p, n, ids)
    }

    func testShowMeLightsTheFacesTheRunKnewNeverByNumberOnScreen() {
        let c = cube()
        // the run's ids are the viewer's + 100 (a painted overlay's resolve, say)
        let lit = FailureSpotPaint.lit(faceIDs: c.ids, runFaces: [101], runFaceID: { Int($0) + 100 })
        XCTAssertEqual(lit.enumerated().filter(\.element).map(\.offset), [2, 3], "the top's two triangles")
        let d = FailureSpotPaint.drawing(flatPositions: c.p, flatNormals: c.n, lit: lit)
        XCTAssertEqual(d.litTriangles, 2)
        XCTAssertEqual(d.centre.z, 10, accuracy: 1e-4, "the view turns to the top")
        // the lit triangles lie just over the surface, never inside it
        XCTAssertGreaterThan(d.faces[2], 10)
        XCTAssertTrue(FailureSpotPaint.lit(faceIDs: c.ids, runFaces: [], runFaceID: { Int($0) }).allSatisfy { !$0 })
    }

    func testShowMeLightsThePartInsideABoxAndABuriedBoxReachesTheSurface() {
        let c = cube()
        let corner = FailureSpotPaint.lit(flatPositions: c.p, inside: .init(lo: [8, 8, 8], hi: [10, 10, 10]))
        XCTAssertTrue(corner.contains(true))
        XCTAssertFalse(corner.allSatisfy { $0 }, "only the part inside the box")
        let buried = FailureSpotPaint.lit(flatPositions: c.p, inside: .init(lo: [4.9, 4.9, 4.9], hi: [5.1, 5.1, 5.1]))
        XCTAssertTrue(buried.contains(true), "a box inside the solid grows to the surface nearest it")
        let d = FailureSpotPaint.drawing(flatPositions: c.p, flatNormals: c.n, lit: corner,
                                         boxes: [.init(lo: [8, 8, 8], hi: [10, 10, 10])])
        XCTAssertGreaterThan(d.faces.count, d.litTriangles * 3 * 7, "the lit area, its outline and the box")
    }

    // MARK: where "Show me" turns the view (★ release 29, the reviewer's 12-09 C: "face the place, underside included")

    private static let unturned = simd_quatf(angle: 0, axis: [0, 1, 0])

    /// The cube (drawn unturned: y up) with `faces` lit, and the view "Show me" turns to.
    private func shown(_ faces: Set<Int>, settle: simd_quatf = unturned) -> (OrbitCamera, FailureSpotPaint.Drawing) {
        let c = cube()
        let lit = FailureSpotPaint.lit(faceIDs: c.ids, runFaces: faces, runFaceID: { Int($0) })
        let d = FailureSpotPaint.drawing(flatPositions: c.p, flatNormals: c.n, lit: lit)
        let start = OrbitCamera(target: [5, 5, 5], distance: 40, azimuth: 0.6, elevation: 0.5)
        return (FailureSpotPaint.camera(start, showing: d, centre: [5, 5, 5], settle: settle, radius: 8.66), d)
    }

    func testShowMeFacesATopPlaceFromAboveAndAnUndersideFromBelow() {
        // the top (face 3, y = 10)
        let (top, t) = shown([3])
        XCTAssertEqual(t.facing.y, 1, accuracy: 1e-4, "the top faces up")
        XCTAssertGreaterThan(top.elevation, 0.3, "★ a top place: the view from above")
        XCTAssertGreaterThan(simd_dot(top.direction, [0, 1, 0]), 0.5)
        XCTAssertEqual(top.target, [5, 10, 5], "on the place")
        // the underside (face 2, y = 0)
        let (under, u) = shown([2])
        XCTAssertEqual(u.facing.y, -1, accuracy: 1e-4, "the underside faces down")
        XCTAssertLessThan(under.elevation, -0.3, "★ an underside: the view from below")
        XCTAssertLessThan(simd_dot(under.direction, [0, 1, 0]), -0.5, "the eye under the part, looking up at the place")
        XCTAssertEqual(under.target, [5, 0, 5], "on the place")
        // never straight up or down, the view's own turn round the part kept, and the part around it
        for cam in [top, under] {
            XCTAssertLessThanOrEqual(abs(cam.elevation), 0.95 + 1e-5)
            XCTAssertEqual(cam.azimuth, 0.6, accuracy: 1e-5, "a place facing straight up or down keeps the view's turn")
            XCTAssertGreaterThanOrEqual(cam.distance, 8.66 * 2.4 - 1e-3)
        }
        // a side (face 4, x = 10): from that side, a little from above
        let (side, s) = shown([4])
        XCTAssertEqual(s.facing.x, 1, accuracy: 1e-4)
        XCTAssertGreaterThan(simd_dot(side.direction, [1, 0, 0]), 0.8, "from the side it faces")
        XCTAssertGreaterThan(side.elevation, 0, "a little from above")
    }

    func testShowMeFacesTheUndersideAsThePartIsDrawn() {
        // a part drawn on its side (its print up is its own +z): its z = 0 face (face 0) is the underside on the screen
        let (under, d) = shown([0], settle: PrintDraw.settle(up: [0, 0, 1]))
        XCTAssertEqual(d.facing.z, -1, accuracy: 1e-4, "facing is the part's own (model frame)")
        XCTAssertLessThan(under.elevation, -0.3, "★ the underside as it is drawn: from below")
        // ... and its y = 10 face (face 3) is a side now
        let (side, _) = shown([3], settle: PrintDraw.settle(up: [0, 0, 1]))
        XCTAssertGreaterThan(side.elevation, 0)
        XCTAssertLessThan(side.elevation, 0.5, "from its side")
    }

    func testAnUndersideAboveThePartsMiddleIsSeenFromBelow() {
        // the underside of an arm high on the part (a shelf bracket's top arm): the place lies ABOVE the part's middle
        let d = FailureSpotPaint.Drawing(faces: [], litTriangles: 2, centre: [0, 90, 0], key: 0, facing: [0, -1, 0])
        let start = OrbitCamera(target: .zero, distance: 300, azimuth: 0.6, elevation: 0.5)
        let now = FailureSpotPaint.camera(start, showing: d, centre: .zero, settle: Self.unturned, radius: 120)
        XCTAssertLessThan(now.elevation, -0.3, "★ from below, under the arm")
        XCTAssertEqual(now.target, [0, 90, 0])
        XCTAssertEqual(now.azimuth, 0.6, accuracy: 1e-5, "its turn round the part kept")
        // a hair's tilt (a mesh's rounding) never picks the turn: still the view's own
        var tilted = d
        tilted.facing = [1e-4, -1, -2e-4]
        XCTAssertEqual(FailureSpotPaint.camera(start, showing: tilted, centre: .zero, settle: Self.unturned, radius: 120).azimuth,
                       0.6, accuracy: 1e-5)
        // RED CONTROL: from the part's middle out to the place (before 12-09 C) — from above, the arm hiding its underside
        FailureSpotPaint.controlFromTheMiddle = true
        defer { FailureSpotPaint.controlFromTheMiddle = false }
        let before = FailureSpotPaint.camera(start, showing: d, centre: .zero, settle: Self.unturned, radius: 120)
        XCTAssertGreaterThan(before.elevation, 0.3, "RED CONTROL: the old turn looks down on it")
    }

    func testAPlaceFacingBothWaysIsSeenFromThePartsMiddleOut() {
        // the loads on top and the anchors underneath: it faces no one way, so the view turns as before
        let (both, d) = shown([2, 3])
        XCTAssertLessThan(simd_length(d.facing), 0.05, "top and underside cancel")
        XCTAssertEqual(both.elevation, 0.5, accuracy: 1e-5, "the middle is the place's: the view keeps its turn")
        XCTAssertEqual(FailureSpotPaint.drawing(boxes: [.init(lo: [0, 0, 0], hi: [1, 1, 1])], partDiagonal: 10).facing, .zero,
                       "boxes alone face no way")
    }
}
