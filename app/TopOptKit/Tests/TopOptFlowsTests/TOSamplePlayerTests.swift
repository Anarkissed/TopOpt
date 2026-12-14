// TOSamplePlayerTests — ★ release 30, the live TO Setup sample's player on SYNTHETIC tracks (builder B; the independent
// review of 12-13, finding 11: the player was only tested on a saved real run, so a plain `swift test` never ran it).
//
// The player reads its frames and shapes through a seam (TOSampleSource); here a made-up source hands it made-up frames and
// one-triangle shapes that say which place they were made for. No engine, no files.
//   • the clock ends in the bare state, after a failed run, and when a pressed stop's shape is never coming (the blocker);
//   • a kept carve shows at its stop at once; a new carve pours first (RED CONTROL);
//   • the shape shown stays until the next one is made (the stage never blanks);
//   • the numbers, the too-high pop-up's numbers, the bar over every version, "Rounding the edges" for the selected stop;
//   • a margin change while settled follows his new stop; a version is read again only when it has grown, and a failed
//     read is asked again (even after the run ended);
//   • builder A's finished shape, as the page plays it; "needs" names the pressed margin;
//   • the mesher: the bundled bracket stands in for drawn parts not yet written, and it keeps at most 12 parts.
import XCTest
import simd
@testable import TopOptFlows
@testable import TopOptKit

/// Made-up frames by path, and shapes that carry the place they were made for (their x).
actor FakeSampleSource: TOSampleSource {
    private var tracks: [URL: [CarveFrameSummary]] = [:]
    private(set) var reads = 0
    private var readsBy: [URL: Int] = [:]
    /// The next `n` reads fail (nil), as a read of a file mid-write can (any file, or one file).
    private var failing = 0
    private var failingFor: [URL: Int] = [:]
    func set(_ url: URL, _ frames: [CarveFrameSummary]) { tracks[url] = frames }
    func failReads(_ n: Int) { failing = n }
    func failReads(_ n: Int, of url: URL) { failingFor[url] = n }
    func reads(of url: URL) -> Int { readsBy[url, default: 0] }

    nonisolated func frames(_ reel: TOSampleReel) async -> [CarveFrameSummary]? { await read(reel.framesURL) }
    private func read(_ url: URL) -> [CarveFrameSummary]? {
        reads += 1
        readsBy[url, default: 0] += 1
        if failing > 0 { failing -= 1; return nil }
        if let n = failingFor[url], n > 0 { failingFor[url] = n - 1; return nil }
        return tracks[url]   // (a file never set: never readable)
    }
    func mesh(_ reel: TOSampleReel, position: Double, frameCount: Int, finished: URL?) throws -> ViewerMesh? {
        Self.tag(finished != nil ? 1000 : position)
    }
    func bare() -> ViewerMesh? { Self.tag(-99) }
    func forget(_ url: URL) {}

    /// A one-triangle shape standing at x = `x`.
    static func tag(_ x: Double) -> ViewerMesh {
        let f = Float(x)
        return ViewerMesh(vertices: [f, 0, 0, f, 1, 0, f, 0, 1], indices: [0, 1, 2], faceIDs: [], smoothShaded: true)
    }
}

@MainActor
final class TOSamplePlayerTests: XCTestCase {
    override func tearDown() {
        AppSettings.skipAllAnimations = false
        super.tearDown()
    }

    // MARK: made-up carves

    private func frame(_ k: Int, step: Int, share: Double, end: (Double, Double)? = nil) -> CarveFrameSummary {
        CarveFrameSummary(index: k, step: step, round: k, flags: end == nil ? [] : [.stepEnd, .gramsChecked, .marginChecked],
                          pieces: 1, share: share, grams: end?.0 ?? 49 * share, margin: end?.1, seconds: Double(k) * 0.5)
    }

    /// 0 1 2 [3: 30 g, 2.8x] 4 5 [6: 24 g, 2.0x] 7 [8: 20 g, 1.4x].
    private var frames: [CarveFrameSummary] {
        [frame(0, step: 0, share: 0.95), frame(1, step: 0, share: 0.85), frame(2, step: 0, share: 0.75),
         frame(3, step: 0, share: 0.70, end: (30, 2.8)), frame(4, step: 1, share: 0.62), frame(5, step: 1, share: 0.55),
         frame(6, step: 1, share: 0.50, end: (24, 2.0)), frame(7, step: 2, share: 0.45), frame(8, step: 2, share: 0.40, end: (20, 1.4))]
    }

    private func url(_ name: String) -> URL { URL(fileURLWithPath: "/synthetic/\(name)/frames.bin") }

    /// One version on `name`'s frames: his 150 % stop lands on `stop` (nil: still on its way).
    private func screen(_ name: String, stop: Int?, carving: Bool, ended: Bool, frameCount: Int = 9) -> TOSampleScreen {
        var s = TOSampleScreen()
        s.reels = [TOSampleReel(framesURL: url(name), drawnPartsURL: nil, ended: ended, frameCount: frameCount, startGrams: 49,
                                startHolds: ended ? 3.27 : nil)]
        s.carving = carving
        s.userMargin = 1.5
        s.goals[.margin(1.5)] = [stop.map { .shape(frame: $0, grams: $0 == 6 ? 24 : 20, holds: $0 == 6 ? 2.0 : 1.4) } ?? .onItsWay]
        s.goals[.margin(2.0)] = [.shape(frame: 6, grams: 24, holds: 2.0)]
        return s
    }

    private func player() async -> (TOSamplePlayer, FakeSampleSource) {
        let src = FakeSampleSource()
        await src.set(url("a"), frames)
        await src.set(url("b"), frames)
        await src.set(url("c"), Array(frames.prefix(7)))   // to the 2.0x check: his 150 % stop not passed yet
        await src.set(url("d"), Array(frames.prefix(7)))
        return (TOSamplePlayer(source: src), src)
    }

    /// Waits (suspending, so the player's main-actor tasks run) until `ok`, at most `seconds`.
    private func waitUntil(_ what: String, seconds: Double = 3, _ ok: () -> Bool) async {
        let end = Date().addingTimeInterval(seconds)
        while !ok() && Date() < end { try? await Task.sleep(nanoseconds: 10_000_000) }
        XCTAssertTrue(ok(), what)
    }

    private func place(_ m: ViewerMesh?) -> Double? { m.map { Double($0.bounds.min.x) } }

    // MARK: 1. the clock ends (the blocker)

    func testTheClockEndsInTheBareStateAndAfterAFailedRun() async {
        let (p, _) = await player()
        p.update(TOSampleScreen())
        XCTAssertTrue(p.screen.bare, "premise: no carve to show")
        await waitUntil("★ the bare bracket shows and the clock ends") { p.still && !p.clockRunning }
        XCTAssertEqual(place(p.shapes.meshes[0]), -99, "★ the bundled bracket alone")
        XCTAssertNil(p.selected, "nothing pressed before the first carve")
        // a carve starts (its pour runs the clock: RED CONTROL), then fails with nothing kept: the bare state again
        p.update(screen("a", stop: nil, carving: true, ended: false))
        await waitUntil("the pour starts") { (p.positions.first ?? -1) > -1 }
        XCTAssertTrue(p.clockRunning, "RED CONTROL: a carve pouring runs the clock")
        AppSettings.skipAllAnimations = true
        await waitUntil("the carve plays its frames") { p.positions.first == 8 }
        p.update(TOSampleScreen())
        await waitUntil("★ after a failed run the clock ends") { p.still && !p.clockRunning }
        XCTAssertEqual(place(p.shapes.meshes[0]), -99, "★ and the bracket alone shows again")
    }

    /// A stop pressed whose shape never comes (the run ended without it, or a version never started): nothing more to do.
    func testAStopWhoseShapeIsNotComingLetsTheClockEnd() async {
        AppSettings.skipAllAnimations = true
        let (p, _) = await player()
        p.update(screen("a", stop: nil, carving: false, ended: false))
        await waitUntil("★ the clock ends with his stop still on its way") { p.still && !p.clockRunning }
        XCTAssertEqual(p.positions.first, 8, "the carve shown to its newest frame")
        XCTAssertEqual(p.screen.goal(.margin(1.5), version: 0), .onItsWay, "premise: his stop never landed")
    }

    // MARK: 2. a kept carve shows at once; the stage never blanks

    func testAKeptCarveShowsAtOnceAndANewOnePoursFirst() async {
        let (p, _) = await player()
        p.manualClock = true
        p.update(screen("a", stop: 6, carving: false, ended: true))
        await p.settled()
        p.tick(now: 0)
        XCTAssertEqual(p.positions.first, 6, "★ a kept carve stands at his stop at once: no pour, no glide")
        await p.settled()
        XCTAssertEqual(place(p.shapes.meshes[0]), 6, "★ its shape is the stop's")
        XCTAssertEqual(p.numbers(0).holds, 2.0)
        XCTAssertEqual(p.numbers(0).grams, 24)
        // RED CONTROL: a new carve (Refresh) pours first
        p.update(screen("b", stop: nil, carving: true, ended: false))
        XCTAssertEqual(place(p.shapes.meshes[0]), 6, "★ the shape shown stays until the new carve's first one is made")
        await p.settled()
        p.tick(now: 10)
        XCTAssertEqual(p.positions.first, -1, "RED CONTROL: a new carve starts at the bare bracket and pours")
        await p.settled()
        XCTAssertEqual(place(p.shapes.meshes[0]), -1, "the new carve's bare bracket replaces it")
        p.tick(now: 11.5)
        XCTAssertEqual(p.positions.first ?? 0, -0.5, accuracy: 1e-6, "half poured after 1.5 s")
    }

    // MARK: 3. the numbers, the pop-up, the bar, the finish

    func testTheNumbersThePopUpAndTheBarOverEveryVersion() async {
        let (p, _) = await player()
        p.manualClock = true
        // carving, his stop still on its way: the bar is the strength come down toward his margin
        var s = screen("c", stop: nil, carving: true, ended: false, frameCount: 7)
        s.reels[0].startHolds = 3.27
        s.plannedSteps = 17
        p.update(s)
        await p.settled()
        XCTAssertEqual(p.progress(), (3.27 - 2.0) / (3.27 - 1.5), accuracy: 1e-9,
                       "★ the latest check (2.0x) against his margin, from the start's 3.27x (RED CONTROL: steps alone, 2/17)")
        // the first step's check stands in for the start's until it comes
        s.reels[0].startHolds = nil
        p.update(s)
        XCTAssertEqual(p.progress(), (2.8 - 2.0) / (2.8 - 1.5), accuracy: 1e-9)
        // his stop lands: full
        s.goals[.margin(1.5)] = [.shape(frame: 6, grams: 24, holds: 2.0)]
        p.update(s)
        XCTAssertEqual(p.progress(), 1, "★ his stop has landed")
        // Generative Design: every version counts (one there, one a third of the way by its steps)
        var g = s
        g.reels.append(TOSampleReel(framesURL: url("d"), drawnPartsURL: nil, frameCount: 7))
        g.goals[.margin(1.5)] = [.shape(frame: 6, grams: 24, holds: 2.0), .onItsWay]
        g.plannedSteps = 9
        p.update(g)
        await p.settled()
        let second = max(Double(1 + 1) / 9, (2.8 - 2.0) / (2.8 - 1.5))
        XCTAssertEqual(p.progress(), (1 + second) / 2, accuracy: 1e-9, "★ the mean over every version")
        // too high: the start's own numbers and his margin
        var t = screen("a", stop: nil, carving: false, ended: true)
        t.userMargin = 4
        t.goals[.margin(4)] = [.tooHigh(frame: 0, grams: 49, holds: 3.27, margin: 4)]
        p.update(t)
        XCTAssertEqual(p.tooHigh, TOSampleTooHigh(holds: 3.27, margin: 4))
        XCTAssertEqual(TOSampleWords.tooHighText(holds: 3.27, margin: 4),
                       "The sample holds 3.27\u{00D7} its load. Your 4\u{00D7} safety margin is too high for it as it is. Lower the margin.",
                       "★ his approved words, both numbers as times the load")
    }

    func testRoundingTheEdgesIsTheSelectedStopsFinishOnly() async {
        let (p, _) = await player()
        p.manualClock = true
        var s = screen("a", stop: 6, carving: false, ended: true)
        s.weightStops = [TOSampleWeightButton(grams: 30, share: 0.61)]
        s.goals[.weight(30)] = [.shape(frame: 3, grams: 30, holds: 2.8)]
        s.finishing[.margin(1.5)] = [false]
        s.finishing[.weight(30)] = [true]   // another stop's shape, finished in the background
        p.update(s)
        XCTAssertEqual(p.selected, .margin(1.5))
        XCTAssertFalse(p.rounding, "★ a background finish says nothing")
        p.press(.weight(30))
        XCTAssertTrue(p.rounding, "★ the selected stop's shape is being finished: Rounding the edges")
        s.carving = true
        p.update(s)
        XCTAssertFalse(p.rounding, "while it carves, Carving your sample")
    }

    // MARK: 4. his margin changes while settled; the listing

    /// ★ His 12-13 ruling (30), option (a): the live carve plays on past his stop with no pause; while it shows the step that
    /// fails his margin the model is greyed and the line says "Fails your margin"; back on his stop, neither.
    func testAStepPastHisStopIsGreyedUntilItGlidesBack() async {
        let (p, _) = await player()
        p.manualClock = true
        p.update(screen("a", stop: nil, carving: true, ended: false))   // his stop's shape not called yet
        await p.settled()
        var now = 0.0, greyBefore = false
        for _ in 0 ..< 3000 where (p.positions.first ?? -1) < 8 - 1e-9 {
            p.tick(now: now); now += 1.0 / 60
            if (p.positions.first ?? -1) < 8 - 1e-9, !p.shapes.failing.isEmpty { greyBefore = true }
        }
        await p.settled()
        XCTAssertEqual(p.positions.first ?? 0, 8, accuracy: 1e-9, "premise: the live carve played on to the newest step")
        XCTAssertFalse(greyBefore, "★ a step that holds his margin (2.8x, 2.0x) is never greyed on the way")
        XCTAssertEqual(p.numbers(0).holds, 1.4)
        XCTAssertTrue(p.failsMargin(0), "★ 1.4x against his 1.5x: the step past his stop fails")
        XCTAssertEqual(p.shapes.failing, [0], "★ its model is greyed")
        // RED CONTROL: the same step against a margin it holds is neither
        var held = screen("a", stop: nil, carving: true, ended: false)
        held.userMargin = 1.4
        held.goals[.margin(1.4)] = [.onItsWay]
        p.update(held)
        XCTAssertFalse(p.failsMargin(0), "RED CONTROL: Holds 1.40x · needs 1.4x holds")
        XCTAssertEqual(p.shapes.failing, [], "RED CONTROL: not greyed")
        // his stop lands: the sample glides back to it, and the grey and the note go
        p.update(screen("a", stop: 8, carving: true, ended: false))
        XCTAssertTrue(p.failsMargin(0), "premise: back at his 150 %, still on the failing step")
        p.update(screen("a", stop: 6, carving: true, ended: false))
        for _ in 0 ..< 400 { p.tick(now: now); now += 1.0 / 60 }
        await p.settled()
        XCTAssertEqual(p.positions.first ?? 0, 6, accuracy: 1e-9, "premise: glided back to his stop")
        XCTAssertFalse(p.failsMargin(0), "★ his stop holds 2.0x: no note")
        XCTAssertEqual(p.shapes.failing, [], "★ and no grey")
        XCTAssertEqual(TOSampleWords.failsMargin, "Fails your margin", "★ his words")
    }

    func testAMarginChangeWhileSettledFollowsHisNewStop() async {
        let (p, _) = await player()
        p.manualClock = true
        p.update(screen("a", stop: 8, carving: false, ended: true))
        await p.settled()
        p.tick(now: 0)
        XCTAssertEqual(p.positions.first, 8, "premise: settled on his 150 % stop")
        var s = screen("a", stop: 8, carving: false, ended: true)
        s.userMargin = 2.0
        p.update(s)
        XCTAssertEqual(p.selected, .margin(2.0), "★ his own stop follows his new margin")
        var now = 1.0
        for _ in 0 ..< 200 { p.tick(now: now); now += 1.0 / 60 }
        XCTAssertEqual(p.positions.first ?? 0, 6, accuracy: 1e-9, "★ glided back to the 200 % shape")
        XCTAssertEqual(p.numbers(0).holds, 2.0)
    }

    func testAVersionIsReadAgainOnlyWhenItHasGrown() async {
        let (p, src) = await player()
        p.manualClock = true
        p.update(screen("a", stop: nil, carving: true, ended: false, frameCount: 4))
        await p.settled()
        let first = await src.reads
        XCTAssertEqual(first, 1)
        p.update(screen("a", stop: nil, carving: true, ended: false, frameCount: 4))
        await p.settled()
        let same = await src.reads
        XCTAssertEqual(same, 1, "★ nothing new: no read (the bridge keeps 4 readers; Generative Design has up to 5 starts)")
        p.update(screen("a", stop: nil, carving: true, ended: false, frameCount: 7))
        await p.settled()
        let grew = await src.reads
        XCTAssertEqual(grew, 2, "★ more frames: read again")
        p.update(screen("a", stop: nil, carving: false, ended: true, frameCount: 7))
        await p.settled()
        let ended = await src.reads
        XCTAssertEqual(ended, 3, "★ its path ended: read once more")
    }

    /// ★ The re-review's item 2: a read that fails is asked again, even once the run has ended and A has nothing new to say.
    /// Before, a version counted as read when its read was ASKED, so one failed read left a short track and dead stops until
    /// Refresh. A read that never works is asked a few times, then left.
    func testAFailedReadIsAskedAgainAfterTheRunEnded() async {
        TOSamplePlayer.listRetryDelay = 0.05
        defer { TOSamplePlayer.listRetryDelay = 0.5 }
        let (p, src) = await player()
        p.manualClock = true
        await src.failReads(1)
        p.update(screen("a", stop: 8, carving: false, ended: true))   // the run has ended: A's last word
        await waitUntil("★ the failed read is asked again and the track is whole") { p.tracks.first?.frames.count == 9 }
        let reads = await src.reads
        XCTAssertEqual(reads, 2, "one read failed, the next one worked")
        try? await Task.sleep(nanoseconds: 300_000_000)
        let after = await src.reads
        XCTAssertEqual(after, 2, "★ read in full: not asked again")
        // a read that never works: asked its few times, then left (never an endless asking)
        let (q, bad) = await player()
        q.manualClock = true
        await bad.failReads(1000)
        q.update(screen("b", stop: 8, carving: false, ended: true))
        try? await Task.sleep(nanoseconds: UInt64(Double(TOSamplePlayer.listRetries + 4) * 0.05 * 1e9) + 300_000_000)
        let tries = await bad.reads
        XCTAssertEqual(tries, 1 + TOSamplePlayer.listRetries, "★ asked again \(TOSamplePlayer.listRetries) times, then left")
        XCTAssertEqual(q.tracks.first?.frames.count, 0, "premise: nothing was ever read")
    }

    /// ★ The re-review of 205e03a8 (item 2): each version asks again on its own count. Before, one count served every
    /// version, so a Generative Design version whose file could not be read failed every pass, used the asking-again up, and
    /// another version's last read, failing once, was never asked again. A version A has no frame of yet is not read at all.
    func testEachVersionAsksAgainOnItsOwnCount() async {
        TOSamplePlayer.listRetryDelay = 0.02
        defer { TOSamplePlayer.listRetryDelay = 0.5 }
        let (p, src) = await player()
        p.manualClock = true
        func three(_ aCount: Int, aEnded: Bool) -> TOSampleScreen {
            var s = screen("a", stop: nil, carving: !aEnded, ended: aEnded, frameCount: aCount)
            s.reels.append(TOSampleReel(framesURL: url("gone"), drawnPartsURL: nil, frameCount: 3))   // listed, never readable
            s.reels.append(TOSampleReel(framesURL: url("later"), drawnPartsURL: nil, frameCount: 0))  // no frame yet
            return s
        }
        p.update(three(4, aEnded: false))
        let used = 1 + TOSamplePlayer.listRetries
        let end = Date().addingTimeInterval(5)
        while await src.reads(of: url("gone")) < used, Date() < end { try? await Task.sleep(nanoseconds: 10_000_000) }
        try? await Task.sleep(nanoseconds: 200_000_000)
        let gone = await src.reads(of: url("gone"))
        XCTAssertEqual(gone, used, "premise: the version that never reads asked its few times, then stopped")
        let later = await src.reads(of: url("later"))
        XCTAssertEqual(later, 0, "★ a version with no frame yet is not read")
        XCTAssertEqual(p.tracks.first?.frames.count, 9, "premise: version 1 read in full so far")
        // version 1's path ends: its last read fails once, and is asked again on its own count
        await src.failReads(1, of: url("a"))
        let before = await src.reads(of: url("a"))
        var s = three(9, aEnded: true)
        s.reels[0] = TOSampleReel(framesURL: url("a"), drawnPartsURL: nil, ended: true, frameCount: 9, startGrams: 49, startHolds: 3.27)
        p.update(s)
        let fin = Date().addingTimeInterval(3)
        while await src.reads(of: url("a")) < before + 2, Date() < fin { try? await Task.sleep(nanoseconds: 10_000_000) }
        let after = await src.reads(of: url("a"))
        XCTAssertEqual(after, before + 2, "★ version 1's failed last read was asked again (RED before: the shared count was used up)")
    }

    // MARK: 5. builder A's finished shape, "needs", the words

    func testTheLinkPlaysAFinishedShapeWithItsOwnNumbers() {
        let sh = TOSampleShape(place: .step(3), frameIndex: 41, grams: 26.7, holds: 2.92)
        let file = URL(fileURLWithPath: "/synthetic/finish/finished.stl")
        let r = CarveFinishedResult(start: CarveRunStart(run: "f", seed: 0), passes: true, reason: "", margin: 2.71, grams: 27.4,
                                    lostParts: 0, partCount: 2, mirror: nil, mirrorMatch: [:], fileURL: file)
        XCTAssertEqual(TOSampleLink.goal(.shape(sh), finish: .done(r)), .shape(frame: 41, grams: 27.4, holds: 2.71, finished: file),
                       "★ the finished part's own numbers and file")
        XCTAssertEqual(TOSampleLink.goal(.shape(sh), finish: .failed), .shape(frame: 41, grams: 26.7, holds: 2.92),
                       "a finish that failed: the carve's shape")
        XCTAssertTrue(TOSampleLink.finishing(.waiting))
        XCTAssertTrue(TOSampleLink.finishing(.rounding))
        XCTAssertFalse(TOSampleLink.finishing(.done(r)))
        XCTAssertFalse(TOSampleLink.finishing(nil))
    }

    func testNeedsNamesThePressedMarginAndHoldsNeverRoundsUpToPass() {
        XCTAssertEqual(TOSampleStage.needs(.margin(1.75), userMargin: 1.5), 1.75, "★ m2: Holds 1.82x · needs 1.75x")
        XCTAssertEqual(TOSampleStage.needs(.weight(30), userMargin: 1.5), 1.5, "★ m3: his margin")
        XCTAssertEqual(TOSampleStage.needs(nil, userMargin: 1.5), 1.5)
        XCTAssertEqual(TOSampleWords.holds(1.497), "Holds 1.49\u{00D7}", "★ a failing shape never reads as passing")
        XCTAssertEqual(TOSampleWords.holds(1.5), "Holds 1.50\u{00D7}")
        XCTAssertEqual(TOSampleWords.holds(2.92), "Holds 2.92\u{00D7}")
        XCTAssertEqual(TOSampleWords.holds(1.541877), "Holds 1.54\u{00D7}")
        XCTAssertEqual(TOSampleWhy.loadN, TOSampleRecipe.loadN, "one load: the carve's")
        XCTAssertEqual(TOSampleWords.times(3.2699), "3.26\u{00D7}", "★ the pop-up's number is the readout's")
        XCTAssertEqual(TOSampleWords.holds(3.2699), "Holds 3.26\u{00D7}")
        XCTAssertEqual([1.5, 1.75, 2.0, 4.0].map(TOSampleWords.times), ["1.5\u{00D7}", "1.75\u{00D7}", "2\u{00D7}", "4\u{00D7}"])
    }

    // MARK: 6. the mesher

    /// A binary STL of one triangle at x = `x`.
    private func stl(_ x: Float, in dir: URL) throws -> URL {
        var d = Data(count: 80)
        var n: UInt32 = 1
        d.append(Data(bytes: &n, count: 4))
        for v in [Float](arrayLiteral: 0, 0, 1, x, 0, 0, x, 1, 0, x, 0, 1) { var f = v; d.append(Data(bytes: &f, count: 4)) }
        d.append(Data(count: 2))
        let u = dir.appendingPathComponent("part\(Int(x)).stl")
        try d.write(to: u)
        return u
    }

    func testTheMesherStandsInTheBracketAndKeepsAtMostTwelveParts() async throws {
        let m = TOSampleMesher()
        let bracket = try XCTUnwrap(TOSampleRecipe.modelURL.flatMap { CarveFinishedMesh.read($0) })
        let missing = TOSampleReel(framesURL: url("none"), drawnPartsURL: URL(fileURLWithPath: "/synthetic/none/drawn_parts.stl"))
        let stand = try await m.mesh(missing, position: -1, frameCount: 0)
        XCTAssertEqual(stand?.triangleCount, bracket.indices.count / 3,
                       "★ drawn parts not written yet: the bundled bracket appears (plan 1: \"The bare bracket appears\")")
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("tosample-parts-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        for i in 0 ..< 20 {
            let r = TOSampleReel(framesURL: url("p\(i)"), drawnPartsURL: try stl(Float(i + 1), in: dir))
            _ = try await m.mesh(r, position: -1, frameCount: 0)
        }
        let kept = await m.partsKept
        XCTAssertEqual(kept, TOSampleMesher.keepParts, "★ the parts kept are capped (the least recently shown go)")
    }
}
