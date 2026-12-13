// CarveTimelineModelTests.swift — stage 7 step 19: the timeline bar's model (CarveTimelineModel.swift). The pick rule,
// where frames sit, the fills in both exact modes and for Generative Design, the Preview / Final pairing, the marks,
// the words, and reading a run's record (carve.json) and its exact mode.
import XCTest
import TopOptKit
@testable import TopOptFlows

final class CarveTimelineModelTests: XCTestCase {
    private let start = CarveRunStart(run: "run-p", seed: 0)

    private func frame(_ index: Int, step: Int, round: Int, end: Bool = false, share: Double, margin: Double?,
                       checked: Bool = false, grams: Double? = 100, flags: CarveFrameFlags = []) -> CarveTimelineFrame {
        CarveTimelineFrame(index: index, step: step, round: round, isStepEnd: end, share: share, grams: grams,
                           gramsChecked: checked, margin: margin, marginChecked: checked,
                           flags: end ? flags.union(.stepEnd) : flags)
    }

    // A 4-step ladder, 2 steps made: step 0 (3 frames, ended), step 1 (2 frames so far, still going).
    private func preview() -> CarveTimelineTrack {
        CarveTimelineTrack(start: start, frames: [
            frame(0, step: 0, round: 5, share: 0.97, margin: 6.0),
            frame(1, step: 0, round: 10, share: 0.95, margin: 5.9),
            frame(2, step: 0, round: 14, end: true, share: 0.94, margin: 5.8, checked: true),
            frame(3, step: 1, round: 5, share: 0.85, margin: 4.1),
            frame(4, step: 1, round: 10, share: 0.80, margin: 3.9),
        ], steps: 4, passMark: 1.5, ended: false)
    }

    // MARK: where a frame sits

    func testFramesSpreadAcrossTheirStepsSlot() {
        let t = preview()
        XCTAssertEqual(t.position(of: 0), 1.0 / 3.0 / 4.0, accuracy: 1e-12)
        XCTAssertEqual(t.position(of: 1), 2.0 / 3.0 / 4.0, accuracy: 1e-12)
        XCTAssertEqual(t.position(of: 2), 0.25, accuracy: 1e-12, "a step's end sits at its slot's right edge")
        // Step 1 is still going: its 2 frames leave room for more.
        XCTAssertEqual(t.position(of: 3), 0.25 + 1.0 / 3.0 / 4.0, accuracy: 1e-12)
        XCTAssertEqual(t.position(of: 4), 0.25 + 2.0 / 3.0 / 4.0, accuracy: 1e-12)
        XCTAssertEqual(t.reach, t.position(of: 4))
        XCTAssertEqual(t.stepTicks, [0.25, 0.5, 0.75, 1.0])
        XCTAssertEqual(t.frame(nearest: 0.24)?.index, 2)
    }

    func testStepsNeverFewerThanMade() {
        let t = CarveTimelineTrack(start: start, frames: [frame(0, step: 5, round: 1, share: 0.5, margin: 3)],
                                   steps: 2, passMark: 1.5, ended: false)
        XCTAssertEqual(t.steps, 6)
    }

    // MARK: the pick rule

    func testEveryFrameAtOrAboveThePassMarkCanBePicked() {
        let t = CarveTimelineTrack(start: start, frames: [
            frame(0, step: 0, round: 5, share: 0.9, margin: 1.6),
            frame(1, step: 0, round: 9, end: true, share: 0.88, margin: 1.5, checked: true),
            frame(2, step: 1, round: 5, share: 0.8, margin: 1.49),
            frame(3, step: 1, round: 9, end: true, share: 0.78, margin: nil),
        ], steps: 2, passMark: 1.5, ended: true)
        XCTAssertTrue(t.canPick(t.frames[0]), "a frame between step ends can be picked")
        XCTAssertTrue(t.canPick(t.frames[1]), "exactly at the mark can be picked")
        XCTAssertFalse(t.canPick(t.frames[2]), "under the mark is greyed")
        XCTAssertFalse(t.canPick(t.frames[3]), "no reading yet is not offered")
        XCTAssertEqual(t.greyedSpans.count, 1)
        XCTAssertEqual(t.greyedSpans[0].lowerBound, t.position(of: 1), accuracy: 1e-12)
        XCTAssertEqual(t.greyedSpans[0].upperBound, t.position(of: 3), accuracy: 1e-12)
    }

    func testFramesAfterTheSplitStayPickableAndABrokenStepIsNever() {
        let t = CarveTimelineTrack(start: start, frames: [
            frame(0, step: 0, round: 9, end: true, share: 0.9, margin: 4, checked: true, flags: .firstSplit),
            frame(1, step: 1, round: 5, share: 0.8, margin: 3.5),
            frame(2, step: 1, round: 9, end: true, share: 0.78, margin: 3.4, checked: true, flags: .breaks),
        ], steps: 3, passMark: 1.5, ended: true)
        XCTAssertTrue(t.canPick(t.frames[0]), "the split is a pick point")
        XCTAssertFalse(t.canPick(t.frames[1]), "a frame in a step whose end broke is never offered")
        XCTAssertFalse(t.canPick(t.frames[2]))
        XCTAssertEqual(t.splitMark ?? -1, t.position(of: 0), accuracy: 1e-12)
        XCTAssertEqual(t.endMark ?? -1, t.position(of: 2), accuracy: 1e-12)
    }

    func testNoEndMarkWhileThePathIsGoing() {
        XCTAssertNil(preview().endMark)
        XCTAssertNil(preview().splitMark)
    }

    // MARK: the fills

    func testPickedStepOnlyIsDottedThenBlueWhereARedoneStepArrived() {
        let p = preview()
        let redo = CarveTimelineTrack(start: CarveRunStart(run: "run-r", seed: 0), frames: [
            frame(0, step: 0, round: 30, share: 0.96, margin: 6.2, checked: false),
            frame(1, step: 0, round: 60, end: true, share: 0.94, margin: 6.1, checked: true),
        ], steps: 1, passMark: 1.5, ended: true)
        let none = CarveTimelineBarModel(process: .topologyOptimization, exact: .pickedStepOnly, path: p)
        XCTAssertEqual(none.dottedFill, 0...p.reach)
        XCTAssertEqual(none.blueFills, [])
        let one = CarveTimelineBarModel(process: .topologyOptimization, exact: .pickedStepOnly, path: p,
                                        redoneSteps: [0: redo])
        XCTAssertEqual(one.blueFills, [0...0.25], "the picked step's slot turns blue once its redo is in")
    }

    func testWholePathAlongsideGrowsBlueFromTheLeft() {
        let p = preview()
        let careful = CarveTimelineTrack(start: CarveRunStart(run: "run-f", seed: 0), frames: [
            frame(0, step: 0, round: 20, share: 0.96, margin: 6.3),
            frame(1, step: 0, round: 41, end: true, share: 0.94, margin: 6.2, checked: true),
        ], steps: 4, passMark: 1.5, ended: false)
        let m = CarveTimelineBarModel(process: .topologyOptimization, exact: .wholePathAlongside, path: p,
                                      carefulPath: careful)
        XCTAssertEqual(m.blueFills.count, 1)
        XCTAssertEqual(m.blueFills[0].upperBound, 0.25, accuracy: 1e-12)
        XCTAssertLessThan(m.blueFills[0].upperBound, m.dottedFill!.upperBound, "blue colours in the dots")
    }

    func testGenerativeDesignIsSolidBlueAsItGoes() {
        let m = CarveTimelineBarModel(process: .generativeDesign, exact: .wholePathAlongside, path: preview())
        XCTAssertNil(m.dottedFill)
        XCTAssertEqual(m.blueFills, [0...preview().reach])
        XCTAssertNil(m.finalFrame(for: preview().frames[2]), "no Preview / Final for Generative Design")
    }

    // MARK: Preview / Final at the same frame

    func testPreviewAndFinalPairAtTheSameFrame() throws {
        let p = preview()
        let careful = CarveTimelineTrack(start: CarveRunStart(run: "run-f", seed: 0), frames: [
            frame(10, step: 0, round: 20, share: 0.965, margin: 6.3),
            frame(11, step: 0, round: 30, share: 0.948, margin: 6.25),
            frame(12, step: 0, round: 41, end: true, share: 0.94, margin: 6.2, checked: true),
        ], steps: 4, passMark: 1.5, ended: false)
        let m = CarveTimelineBarModel(process: .topologyOptimization, exact: .wholePathAlongside, path: p,
                                      carefulPath: careful)
        XCTAssertEqual(try XCTUnwrap(m.finalFrame(for: p.frames[2])).frame.index, 12, "a step end pairs with the step end")
        XCTAssertEqual(try XCTUnwrap(m.finalFrame(for: p.frames[1])).frame.index, 11, "else the nearest weight in the step")
        XCTAssertNil(m.finalFrame(for: p.frames[3]), "a step the careful path has not reached has no Final yet")
        XCTAssertEqual(m.previewFrame(forCarefulStep: 0, frame: careful.frames[0])?.index, 0)
        XCTAssertEqual(m.previewFrame(forCarefulStep: 0, frame: careful.frames[2])?.index, 2)
    }

    func testARedoPairsWithThePreviewStepItRedoes() throws {
        let p = preview()
        let redo = CarveTimelineTrack(start: CarveRunStart(run: "run-r", seed: 0), frames: [
            frame(0, step: 0, round: 30, share: 0.805, margin: 4.0),
            frame(1, step: 0, round: 60, end: true, share: 0.79, margin: 3.9, checked: true),
        ], steps: 1, passMark: 1.5, ended: true)
        let m = CarveTimelineBarModel(process: .topologyOptimization, exact: .pickedStepOnly, path: p,
                                      redoneSteps: [1: redo])
        XCTAssertEqual(try XCTUnwrap(m.finalFrame(for: p.frames[4])).frame.index, 0, "step 1's redo, nearest weight")
        XCTAssertNil(m.finalFrame(for: p.frames[2]), "step 0 was not redone")
    }

    // MARK: the words

    func testNumbersSayAboutUnlessChecked() {
        XCTAssertEqual(CarveTimelineWords.numbers(frame(0, step: 0, round: 1, share: 1, margin: 9.43, checked: true,
                                                        grams: 101.2)), "Holds 9.4x, 101 g")
        XCTAssertEqual(CarveTimelineWords.numbers(frame(0, step: 0, round: 1, share: 1, margin: 9.43, grams: 101.2)),
                       "Holds about 9.4x, about 101 g")
        XCTAssertNil(CarveTimelineWords.numbers(frame(0, step: 0, round: 1, share: 1, margin: nil)))
        XCTAssertEqual(CarveTimelineWords.start(1, of: 3), "Start 1 of 3")
    }

    // MARK: the run's record

    func testRecordAndExactMode() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("CarveTimelineModelTests-\(UUID())")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        func record(_ json: String) throws -> CarveRunRecord {
            let u = dir.appendingPathComponent("carve.json")
            try Data(json.utf8).write(to: u)
            return try XCTUnwrap(CarveRunRecord.read(u))
        }
        let path = try record(#"{"mode": "carve_path", "role": "preview", "pass_mark": 2.0, "recipe": {"ladder": [1, 0.9, 0.8]}, "path_end": null}"#)
        XCTAssertEqual(path.plannedSteps, 3)
        XCTAssertEqual(path.passMark, 2.0)
        XCTAssertFalse(path.ended)
        XCTAssertNil(path.exactMode, "a preview takes the project's setting")
        let final = try record(#"{"mode": "carve_path", "role": "final", "recipe": {"ladder": [1]}, "path_end": {"why": "ladder"}}"#)
        XCTAssertEqual(final.exactMode, .wholePathAlongside)
        XCTAssertTrue(final.ended)
        let redo = try record(#"{"mode": "carve_redo", "input": {"run": "run-p", "start": 0, "step": 2, "round": "end"}}"#)
        XCTAssertEqual(redo.exactMode, .pickedStepOnly)
        XCTAssertEqual(redo.inputRun, "run-p")
        XCTAssertEqual(redo.inputStep, 2)
        XCTAssertNil(CarveRunRecord.read(dir.appendingPathComponent("missing.json")))
        // A start still going: the run's run.json (the job) stands in until carve.json comes.
        let u = dir.appendingPathComponent("run.json")
        try Data(#"{"mode": "carve_path", "carve": {"role": "final", "rungs": [1, 0.8]}, "loads": {"safety_margin": 2.5}}"#.utf8).write(to: u)
        let running = try XCTUnwrap(CarveRunRecord.readRunning(job: u))
        XCTAssertEqual(running.plannedSteps, 2)
        XCTAssertEqual(running.passMark, 2.5)
        XCTAssertFalse(running.ended)
        XCTAssertEqual(running.exactMode, .wholePathAlongside)
        // A carve.json that carries the job reads the role and the pass mark from it.
        let withJob = try record(#"{"mode": "carve_path", "job": {"carve": {"role": "final", "rungs": [1, 0.9, 0.8, 0.7]}, "loads": {"safety_margin": 2.0}}, "path_end": null}"#)
        XCTAssertEqual(withJob.exactMode, .wholePathAlongside)
        XCTAssertEqual(withJob.plannedSteps, 4)
        XCTAssertEqual(withJob.passMark, 2.0)
    }

    // MARK: speed on long paths (#362's review: no work per frame per frame)

    func testALongPathStaysFast() {
        var fr: [CarveTimelineFrame] = []
        for s in 0..<20 {
            for r in 0..<250 {
                fr.append(frame(fr.count, step: s, round: r + 1, end: r == 249, share: 1 - Double(s) * 0.04,
                                margin: r % 7 == 0 ? 1.2 : 4.0))
            }
        }
        let t0 = Date()
        let t = CarveTimelineTrack(start: start, frames: fr, steps: 20, passMark: 1.5, ended: true)
        let spans = t.greyedSpans
        var hits = 0
        for i in 0..<5000 { if t.frame(nearest: Double(i) / 5000) != nil { hits += 1 } }
        let seconds = Date().timeIntervalSince(t0)
        XCTAssertEqual(t.frames.count, 5000)
        XCTAssertFalse(spans.isEmpty)
        XCTAssertEqual(hits, 5000)
        XCTAssertLessThan(seconds, 0.5, "5000 frames: the places once, then a binary search per drag")
        // The binary search finds the same frame as looking at every one.
        for x in stride(from: 0.0, through: 1.0, by: 0.0173) {
            let brute = t.frames.indices.min { abs(t.positions[$0] - x) < abs(t.positions[$1] - x) }!
            XCTAssertEqual(abs(t.position(of: t.frame(nearest: x)!.index) - x), abs(t.positions[brute] - x), accuracy: 1e-12)
        }
    }
}
