// TOSampleScreenTests — ★ release 30, the live TO Setup sample, the screen side (builder B; plan 2, his yes 12-12).
//
// No engine run: the motion and the numbers on made-up frames, the opening pour and the glide's values, the words, the link
// from builder A's landings to what the page plays, the marks pinned to the bracket's job. With TOSAMPLE_FRAMES set to a
// real frames.bin (a carve_path run), the engine-meshed glide is checked against step 20's own frame meshes.
import XCTest
import simd
@testable import TopOptFlows
@testable import TopOptKit

final class TOSampleScreenTests: XCTestCase {

    // MARK: made-up frames

    /// Frame k: `share` of the start; a checked step end when `end` (grams, margin).
    private func frame(_ k: Int, step: Int, share: Double, end: (Double, Double)? = nil, seconds: Double? = nil) -> CarveFrameSummary {
        CarveFrameSummary(index: k, step: step, round: k, flags: end == nil ? [] : [.stepEnd, .gramsChecked, .marginChecked],
                          pieces: 1, share: share, grams: end?.0 ?? 49 * share, margin: end?.1, seconds: seconds ?? Double(k) * 0.5)
    }

    /// A carve: 0 1 2 [3: 30 g, 2.8x] 4 5 [6: 24 g, 2.0x] 7 [8: 20 g, 1.4x].
    private var track: TOSampleTrack {
        TOSampleTrack(frames: [
            frame(0, step: 0, share: 0.95), frame(1, step: 0, share: 0.85), frame(2, step: 0, share: 0.75),
            frame(3, step: 0, share: 0.70, end: (30, 2.8)),
            frame(4, step: 1, share: 0.62), frame(5, step: 1, share: 0.55),
            frame(6, step: 1, share: 0.50, end: (24, 2.0)),
            frame(7, step: 2, share: 0.45), frame(8, step: 2, share: 0.40, end: (20, 1.4)),
        ], startGrams: 49, startHolds: 3.27)
    }

    // MARK: the numbers along the carve

    /// Checked shapes show their own numbers; between them the grams follow the weight share; the strength is the last
    /// checked shape's. RED CONTROL: a share-only count misses the checked grams.
    func testTheNumbersFollowTheCarveAndLandOnEachCheck() {
        let t = track
        XCTAssertEqual(t.grams(at: 0), 49, "★ the first frame shows the start's own grams")
        XCTAssertEqual(t.holds(at: 0), 3.27, "★ and the start's own check")
        XCTAssertEqual(t.grams(at: 3), 30, "★ a step end: its checked grams")
        XCTAssertEqual(t.holds(at: 3), 2.8)
        XCTAssertEqual(t.holds(at: 5.9), 2.8, "★ the strength updates at each step's end, not between")
        XCTAssertEqual(t.holds(at: 6), 2.0)
        let mid = t.grams(at: 5)!   // share 0.55 between 0.70 (30 g) and 0.50 (24 g)
        XCTAssertEqual(mid, 30 + (24 - 30) * (0.55 - 0.70) / (0.50 - 0.70), accuracy: 1e-9)
        let half = t.grams(at: 4.5)!
        XCTAssertTrue(half < t.grams(at: 4)! && half > t.grams(at: 5)!, "★ between two frames the grams glide")
        // the control: the run's own "about" grams (49 × share) at a step end are not the check's
        XCTAssertNotEqual(49 * 0.70, t.grams(at: 3)!, "RED CONTROL: the share alone misses the checked grams")
        XCTAssertNil(t.holds(at: -0.5), "the pour shows no strength")
    }

    // MARK: the motion

    private func run(_ m: inout TOSampleMotion, _ t: TOSampleTrack, goal: Double?, running: Bool, from: Double, to: Double,
                     dt: Double = 1.0 / 60) -> [Double] {
        var out: [Double] = []
        var now = from
        while now < to {
            m.tick(now: now, dt: dt, track: t, goal: goal, running: running)
            out.append(m.position)
            now += dt
        }
        return out
    }

    /// The pour: about 3 s from the bare bracket (−1) to the first frame (0), growing all the way.
    func testThePourAddsPlasticForAboutThreeSeconds() {
        var m = TOSampleMotion()
        XCTAssertEqual(m.position, -1, "the bare bracket")
        let p = run(&m, track, goal: nil, running: true, from: 0, to: 2.9)
        XCTAssertTrue(p.allSatisfy { $0 < 0 }, "★ still pouring before 3 s")
        XCTAssertEqual(zip(p, p.dropFirst()).filter { $0 > $1 }.count, 0, "★ the pour only adds")
        _ = run(&m, track, goal: nil, running: true, from: 2.9, to: 3.1)
        XCTAssertGreaterThanOrEqual(m.position, 0, "★ the first frame by 3 s")
    }

    /// A stop pressed plays to its shape in about 2.5 s, forward or back; pressed before its shape has come, it goes there
    /// as soon as it arrives.
    func testAStopGlidesThereInAboutTwoAndAHalfSeconds() {
        var m = TOSampleMotion()
        _ = run(&m, track, goal: 0, running: false, from: 0, to: 3.2)   // pour, settle at the start
        XCTAssertEqual(m.position, 0, accuracy: 1e-9)
        m.press()
        let fwd = run(&m, track, goal: 6, running: false, from: 10, to: 12.4)
        XCTAssertLessThan(fwd.last!, 6, "★ still gliding before 2.5 s")
        XCTAssertEqual(zip(fwd, fwd.dropFirst()).filter { $0 > $1 + 1e-12 }.count, 0, "forward only")
        _ = run(&m, track, goal: 6, running: false, from: 12.4, to: 12.7)
        XCTAssertEqual(m.position, 6, accuracy: 1e-9, "★ there by about 2.5 s")
        m.press()
        let back = run(&m, track, goal: 3, running: false, from: 20, to: 22.6)
        XCTAssertEqual(zip(back, back.dropFirst()).filter { $0 < $1 - 1e-12 }.count, 0, "★ back: the plastic grows back")
        XCTAssertEqual(m.position, 3, accuracy: 1e-9)
        // pressed before its shape has come: the carve goes on (never back), then it goes there as soon as it arrives
        m.press()
        let wait = run(&m, track, goal: nil, running: true, from: 30, to: 30.5)
        XCTAssertEqual(zip(wait, wait.dropFirst()).filter { $0 > $1 + 1e-12 }.count, 0, "★ the live carve goes on")
        XCTAssertTrue(m.moving, "and keeps the clock running")
        _ = run(&m, track, goal: 8, running: false, from: 30.5, to: 33.2)
        XCTAssertEqual(m.position, 8, accuracy: 1e-9, "★ goes there as soon as it arrives")
    }

    /// Skip all animations: straight there.
    func testSkipAllAnimationsGoesStraightThere() {
        var m = TOSampleMotion()
        m.tick(now: 0, dt: 0, track: track, goal: 6, running: false, instant: true)
        XCTAssertEqual(m.position, 6, accuracy: 1e-9)
    }

    /// The live carve plays one shape behind the engine, never past the newest frame, and never stalls.
    func testTheLiveCarveFollowsTheEngine() {
        var m = TOSampleMotion()
        let p = run(&m, track, goal: nil, running: true, from: 0, to: 20)
        XCTAssertLessThanOrEqual(p.max()!, 8 + 1e-9, "★ never past the newest frame")
        XCTAssertEqual(m.position, 8, accuracy: 1e-6, "★ caught up")
    }

    // MARK: the shapes' values

    /// The glide's values are the two real frames' blend; the pour's start is the bare bracket and its end the first frame.
    func testTheGlideBlendsAndThePourGrowsFromThePlates() {
        let a: [Double] = [0, 1, 0.5, 1], b: [Double] = [1, 0, 0.5, 0]
        XCTAssertEqual(TOSampleMesher.blend(a, b, 0), a)
        XCTAssertEqual(TOSampleMesher.blend(a, b, 1), b)
        XCTAssertEqual(TOSampleMesher.blend(a, b, 0.25), [0.25, 0.75, 0.5, 0.75])
        // a 4 × 1 × 1 bar of plastic, the plate at cube 0
        let g = CarveFrameGrid(nx: 4, ny: 1, nz: 1, spacing: 2.2, origin: .zero)
        let v: [Double] = [1, 1, 1, 1]
        let d = TOSampleMesher.distances(g, values: v, seeds: [0])
        XCTAssertEqual(d.d, [0, 1, 2, 3], "★ steps out from the plate")
        XCTAssertEqual(TOSampleMesher.poured(v, distance: d.d, reach: d.reach, progress: 0), [0, 0, 0, 0], "★ the bare bracket")
        XCTAssertEqual(TOSampleMesher.poured(v, distance: d.d, reach: d.reach, progress: 1), v, "★ the first frame exactly")
        let mid = TOSampleMesher.poured(v, distance: d.d, reach: d.reach, progress: 0.5)
        XCTAssertTrue(mid[0] >= mid[1] && mid[1] >= mid[2] && mid[2] >= mid[3], "★ nearest the plate first")
    }

    // MARK: the words (approved lists only)

    func testTheWordsAreTheApprovedOnes() {
        XCTAssertEqual(TOSampleWords.percent(1.5), "150 %")
        XCTAssertEqual(TOSampleWords.percent(1.75), "175 %")
        XCTAssertEqual(TOSampleWords.weight(grams: 20.2, share: 0.48), "20 g \u{00B7} 48 %")
        XCTAssertEqual(TOSampleWords.holds(2.92), "Holds 2.92\u{00D7}")
        XCTAssertEqual(TOSampleWords.needs(1.5), "needs 1.5\u{00D7}")
        XCTAssertEqual(TOSampleWords.needs(2.0), "needs 2\u{00D7}")
        XCTAssertEqual(TOSampleWords.printed(26.71), "26.7 g printed")
        XCTAssertEqual(TOSampleWords.tooHighTitle, "Your part needs strengthening")
        XCTAssertEqual(TOSampleWords.tooHighText(holds: 1.62, margin: 2.0),
                       "The sample holds 1.62\u{00D7} its load. Your 200 % safety margin is too high for it as it is. Lower the margin.")
        XCTAssertEqual([TOSampleWords.title, TOSampleWords.why, TOSampleWords.whyTitle, TOSampleWords.carving,
                        TOSampleWords.rounding, TOSampleWords.stopAtMargin, TOSampleWords.stopAtWeight,
                        TOSampleWords.onItsWay, TOSampleWords.refresh, TOSampleWords.refreshSpoken,
                        TOSampleWords.showMarks, TOSampleWords.hideMarks, TOSampleWords.fullScreen,
                        TOSampleWords.exitFullScreen, TOSampleWords.version(2)],
                       ["Sample bracket", "Why it's set this way", "How this sample is set up", "Carving your sample",
                        "Rounding the edges", "Stop at margin", "Stop at weight", "On its way", "Refresh", "Refresh sample",
                        "Show marks", "Hide marks", "Full screen", "Exit full screen", "Version 2"])
        XCTAssertTrue(TOSampleWhy.paragraphs[0].hasPrefix("The load: 54 N (about 5.5 kg) pressing straight down"),
                      "★ the card's load line follows the sample's load")
        XCTAssertEqual(TOSampleWhy.pictures.map(\.caption),
                       ["Without Keep clear", "With Keep clear", "30 mm design box", "50 mm design box"])
        // ★ builder A's 54 N pictures (pics_i54): each shape's own check and grams; the 50 mm box with Keep clears is the
        // sample's own 150 % stop, so the card says what the page says there
        XCTAssertEqual(TOSampleWhy.pictures.map(\.line), ["Holds 2.52\u{00D7} \u{00B7} 22.8 g", "Holds 1.54\u{00D7} \u{00B7} 22.8 g",
                                                        "Holds 1.21\u{00D7} \u{00B7} 22.9 g", "Holds 1.54\u{00D7} \u{00B7} 22.8 g"])
        XCTAssertEqual(TOSampleWhy.pictures[3].line, TOSampleWords.holds(1.541877) + " \u{00B7} " + "22.8 g",
                       "the 150 % stop's numbers, as its readout")
        for p in TOSampleWhy.pictures { XCTAssertNotNil(TOSampleWhyPictures.image(p.file), "\(p.file) ships") }
    }

    // MARK: builder A's landings, as the page plays them

    func testTheLinkPlaysALandingAndAFinishedShape() {
        let sh = TOSampleShape(place: .step(3), frameIndex: 41, grams: 26.7, holds: 2.92)
        XCTAssertEqual(TOSampleLink.goal(.shape(sh), finish: nil), .shape(frame: 41, grams: 26.7, holds: 2.92))
        XCTAssertEqual(TOSampleLink.goal(.shape(sh), finish: .rounding), .shape(frame: 41, grams: 26.7, holds: 2.92),
                       "★ while rounding: the carve's shape")
        XCTAssertEqual(TOSampleLink.goal(.onItsWay, finish: nil), .onItsWay)
        let start = TOSampleShape(place: .start, frameIndex: 0, grams: 49, holds: 1.62)
        XCTAssertEqual(TOSampleLink.goal(.tooHigh(start: start, margin: 2), finish: nil),
                       .tooHigh(frame: 0, grams: 49, holds: 1.62, margin: 2), "★ the start with its real numbers")
    }

    /// A stop is ready when every version knows where it lands; two stops may land on one shape.
    func testReadyAndTwoStopsOnOneShape() {
        var s = TOSampleScreen()
        let url = URL(fileURLWithPath: "/tmp/none")
        s.reels = [TOSampleReel(framesURL: url, drawnPartsURL: nil), TOSampleReel(framesURL: url, drawnPartsURL: nil)]
        s.goals[.margin(1.75)] = [.shape(frame: 9, grams: 20, holds: 2.1), .shape(frame: 7, grams: 22, holds: 2.0)]
        s.goals[.margin(2.0)] = [.shape(frame: 9, grams: 20, holds: 2.1), .onItsWay]
        XCTAssertTrue(s.ready(.margin(1.75)))
        XCTAssertFalse(s.ready(.margin(2.0)), "★ one version still carving toward it: On its way")
        XCTAssertEqual(s.goal(.margin(1.75), version: 0), s.goal(.margin(2.0), version: 0), "★ two stops, one shape")
        XCTAssertEqual(s.goal(.weight(33), version: 1), .onItsWay, "a stop not mapped yet is on its way")
    }

    // MARK: the marks are the bracket's own

    func testTheMarksAreTheBracketsJob() throws {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("../../../..").standardizedFileURL
        let data = try Data(contentsOf: root.appendingPathComponent("tools/to-settings-sample/job.json"))
        let job = try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: Any])
        let box = try XCTUnwrap(job["design_box"] as? [String: [Double]])
        XCTAssertEqual(box["min"]?.map(Float.init), [TOSampleMarks.designMin.x, TOSampleMarks.designMin.y, TOSampleMarks.designMin.z])
        XCTAssertEqual(box["max"]?.map(Float.init), [TOSampleMarks.designMax.x, TOSampleMarks.designMax.y, TOSampleMarks.designMax.z])
        let loads = try XCTUnwrap(job["loads"] as? [String: Any])
        let clears = try XCTUnwrap(loads["clearances"] as? [[String: Any]])
        XCTAssertEqual(clears.count, TOSampleMarks.holeZ.count, "one Keep clear per screw hole")
        for c in clears {
            XCTAssertEqual((c["concentric_margin_mm"] as? Double).map(Float.init), TOSampleMarks.clearMargin)
            XCTAssertEqual((c["axial_clearance_mm"] as? Double).map(Float.init), TOSampleMarks.clearReach)
        }
        XCTAssertEqual(TOSampleMarks.volumes.count, 4, "two tunnels and two held holes")
        // the turn keeps up up: the arm's top (z 70) is the viewer's y 70
        XCTAssertEqual(TOSampleMarks.turn(SIMD3(0, 35, 70)), SIMD3(0, 70, 35))
        XCTAssertFalse(TOSampleMarks.arrowFaces(eye: SIMD3(200, 200, 200)).isEmpty, "the load's arrow is drawn")
    }

    // MARK: the engine's marching cubes for the glide (a real frames.bin)

    /// A real frame's own values, meshed by the new call, are step 20's frame mesh exactly; a blend meshes too. Skipped
    /// without TOSAMPLE_FRAMES (the path of a carve_path run's frames.bin).
    func testTheGlideIsMeshedByTheEngineExactlyAsAFrame() throws {
        guard let path = ProcessInfo.processInfo.environment["TOSAMPLE_FRAMES"], FileManager.default.fileExists(atPath: path)
        else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        let list = try TopOptKit.carveFrames(at: path)
        XCTAssertGreaterThan(list.frames.count, 2)
        for k in [0, list.frames.count / 2, list.frames.count - 1] {
            let f = try TopOptKit.carveFrameField(at: path, index: k)
            let mine = try TopOptKit.carveFieldMesh(f.grid, values: f.values)
            let theirs = try TopOptKit.carveFrameMesh(at: path, index: k)
            XCTAssertEqual(mine.vertices, theirs.vertices, "★ frame \(k): the same surface, byte for byte")
            XCTAssertEqual(mine.indices, theirs.indices)
        }
        let a = try TopOptKit.carveFrameField(at: path, index: 0), b = try TopOptKit.carveFrameField(at: path, index: 1)
        let between = try TopOptKit.carveFieldMesh(a.grid, values: TOSampleMesher.blend(a.values, b.values, 0.5))
        XCTAssertGreaterThan(between.triangleCount, 0, "the shape between two frames")
        XCTAssertThrowsError(try TopOptKit.carveFieldMesh(a.grid, values: [0, 1]), "RED CONTROL: the wrong count is refused")
    }

    /// What one shape between two frames costs, stage by stage (printed; the glide needs one every frame or two). Skipped
    /// without TOSAMPLE_FRAMES.
    func testWhatAGlideShapeCosts() throws {
        guard let path = ProcessInfo.processInfo.environment["TOSAMPLE_FRAMES"], FileManager.default.fileExists(atPath: path)
        else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        let drawnURL = URL(fileURLWithPath: path).deletingLastPathComponent().deletingLastPathComponent()
            .appendingPathComponent("drawn_parts.stl")
        let m = try XCTUnwrap(CarveFinishedMesh.read(drawnURL))
        let drawn = ViewerMesh(vertices: TOSampleTurn.apply(m.vertices), indices: m.indices, faceIDs: [], smoothShaded: true)
        func ms(_ t0: Date) -> Double { Date().timeIntervalSince(t0) * 1000 }
        var t = [String: Double]()
        let n = 10
        for k in 0 ..< n {
            var t0 = Date()
            let a = try TopOptKit.carveFrameField(at: path, index: 40 + k), b = try TopOptKit.carveFrameField(at: path, index: 41 + k)
            t["read", default: 0] += ms(t0); t0 = Date()
            let v = TOSampleMesher.blend(a.values, b.values, 0.5)
            t["blend", default: 0] += ms(t0); t0 = Date()
            let surface = try TopOptKit.carveFieldMesh(a.grid, values: v)
            t["mesh (engine)", default: 0] += ms(t0); t0 = Date()
            let turned = TOSampleTurn.apply(surface.vertices)
            t["turn", default: 0] += ms(t0); t0 = Date()
            let shape = ViewerMesh(vertices: turned, indices: surface.indices, faceIDs: [], smoothShaded: true)
            t["ViewerMesh", default: 0] += ms(t0); t0 = Date()
            let joined = ViewerMesh(joining: drawn, shape)
            t["join", default: 0] += ms(t0)
            XCTAssertGreaterThan(joined.triangleCount, drawn.triangleCount)
        }
        print("TOSAMPLE GLIDE SHAPE COST (ms each, mean of \(n), drawn part \(drawn.triangleCount) triangles): "
              + t.sorted { $0.key < $1.key }.map { "\($0.key) \(String(format: "%.1f", $0.value / Double(n)))" }.joined(separator: ", "))
    }

    /// The player on a real run: the pour, then the live carve, then a stop pressed glides to its frame; every shape made.
    @MainActor
    func testThePlayerPlaysARealRun() async throws {
        guard let path = ProcessInfo.processInfo.environment["TOSAMPLE_FRAMES"], FileManager.default.fileExists(atPath: path)
        else { throw XCTSkip("TOSAMPLE_FRAMES not set") }
        let url = URL(fileURLWithPath: path)
        let drawn = url.deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("drawn_parts.stl")
        let list = try TopOptKit.carveFrames(at: path)
        let end = try XCTUnwrap(list.frames.last { TOSampleTrack.checked($0) })
        let p = TOSamplePlayer()
        p.manualClock = true
        var s = TOSampleScreen()
        s.reels = [TOSampleReel(framesURL: url, drawnPartsURL: drawn, ended: true)]
        s.goals[.margin(1.5)] = [.shape(frame: end.index, grams: end.grams!, holds: end.margin)]
        p.update(s)
        XCTAssertEqual(p.selected, .margin(1.5), "★ after Refresh his own margin is selected")
        var now = 0.0
        for _ in 0 ..< 60 * 7 { p.tick(now: now); now += 1.0 / 60; await p.settled() }
        XCTAssertEqual(p.positions[0], try XCTUnwrap(p.tracks[0].position(ofFrame: end.index)), accuracy: 1e-6,
                       "★ poured, then played to his stop")
        XCTAssertNotNil(p.meshes[0], "a shape is drawn")
        XCTAssertEqual(p.numbers(0).grams, end.grams, "★ on arrival: the stop's own checked numbers")
    }
}
