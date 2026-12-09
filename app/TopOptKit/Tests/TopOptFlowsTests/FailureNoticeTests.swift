// FailureNoticeTests — TO stage 5, section 7, the app's half (his yes 2026-11-29: "Yes, opens by itself"), and release 29's
// F1/F2 codes, headless:
//   1. the app's copy of the catalogue is core's, word for word (read from core/include/topopt/failure_notice.hpp), and the
//      four F1/F2 codes carry the words the brief gives; every title is 5 words or fewer, every button word too;
//   2. core's block is read as written (place, show_me), a code-only block takes the catalogue's words;
//   3. a refused version's reason maps to core's code (the not-held reasons alone and after a scenario's name);
//   4. the iPad's engine text is named (out of memory, the 45-minute net, a scenario too light) or "unknown";
//   5. RunModel: a run that ends on an error with a notice is ONE pop-up (never the button line); one without keeps the line;
//      every version refused: the LAST refused version's words in place of "Not strong enough to print", today's sheets when
//      it has none; a Strengthen run whose drawing was refused as not held says "Anchor this part", never a mass of 0;
//   6. the worker's error event's block reaches the error the Mac's run throws;
//   7. analyze's not-held refusal (no analysis.json) is read from analysis_report.json.
import XCTest
import simd
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class FailureNoticeTests: XCTestCase {

    private static let repoRoot: URL = {
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<5 { u.deleteLastPathComponent() }
        return u
    }()

    // MARK: 1. the catalogue

    /// core's kFailureCatalogue rows: code → (title, cause, fix, show_me).
    private func coresCatalogue() throws -> [String: (String, String, String, Bool)] {
        let url = Self.repoRoot.appendingPathComponent("core/include/topopt/failure_notice.hpp")
        let text = try String(contentsOf: url, encoding: .utf8).split(whereSeparator: \.isWhitespace).joined(separator: " ")
        let s = #""((?:[^"\\]|\\.)*)""#
        let re = try NSRegularExpression(pattern: #"\{"([a-z_]+)", "# + s + ", " + s + ", " + s + #", (true|false)\}"#)
        var out: [String: (String, String, String, Bool)] = [:]
        for m in re.matches(in: text, range: NSRange(text.startIndex..., in: text)) {
            func g(_ i: Int) -> String { String(text[Range(m.range(at: i), in: text)!]).replacingOccurrences(of: #"\""#, with: "\"") }
            out[g(1)] = (g(2), g(3), g(4), g(5) == "true")
        }
        return out
    }

    func testTheCatalogueIsCoresWordForWord() throws {
        let core = try coresCatalogue()
        XCTAssertGreaterThanOrEqual(core.count, 15, "core's 15 codes read from the header")
        for (code, w) in core {
            let mine = try XCTUnwrap(FailureNotice.catalogue[code], "★ the app has no words for core's \(code)")
            XCTAssertEqual(mine.title, w.0, code)
            XCTAssertEqual(mine.cause, w.1, code)
            // core fills "{mm}" with a measured size, or drops "{mm} mm or " when it has none: the app's copy is the latter
            XCTAssertEqual(mine.fix, w.2.replacingOccurrences(of: "{mm} mm or ", with: ""), code)
            XCTAssertEqual(mine.showMe, w.3, code)
        }
    }

    func testTheFourNotHeldCodesCarryTheBriefsWords() {
        let want: [String: (String, String, String)] = [
            "not_held": ("Anchor this part", "This part doesn't touch any anchor face, so nothing holds it.",
                         "Add an anchor on it, or join it to an anchored piece."),
            "moves_too_far": ("Check the anchors", "Under its load this part moves more than ten times its own size.",
                              "Hold it with a larger anchor, or lower the load."),
            "anchor_line": ("Widen the anchor", "This part touches its anchors only along one line.",
                            "Anchor a face, or add a second anchor."),
            "kept_part_loose": ("Join your protected face", "One protected face ended up on a piece that doesn't touch any anchor face, so nothing holds it.",
                                "Pick a heavier version, or add an anchor on that piece."),
        ]
        for (code, w) in want {
            let n = FailureNotice.of(code: code)
            XCTAssertEqual(n?.title, w.0, code); XCTAssertEqual(n?.cause, w.1, code); XCTAssertEqual(n?.fix, w.2, code)
            XCTAssertEqual(n?.offersShowMe, false, "\(code): no place yet, so no Show me")
        }
    }

    func testHisRulesOnEveryWord() {
        func words(_ s: String) -> Int { s.split(separator: " ").count }
        for (code, w) in FailureNotice.catalogue {
            XCTAssertLessThanOrEqual(words(w.title), 5, "★ \(code)'s title is at most 5 words")
            for s in [w.title, w.cause, w.fix] {
                XCTAssertNil(s.range(of: #"\b(don't|can't|cannot|not|never)\b"#, options: [.regularExpression, .caseInsensitive]),
                             "★ positive words: \(code): \(s)")
                XCTAssertNil(s.range(of: #"[Ff]ace \d"#, options: .regularExpression), "★ never a face number: \(s)")
            }
        }
        for b in [FailureNoticeWords.showMe, FailureNoticeWords.close, FailureNoticeWords.runAgain, FailureNoticeWords.details,
                  DroppedPiecesWords.title, DroppedPiecesWords.joinedDetail] {
            XCTAssertLessThanOrEqual(words(b), 5, b)
        }
        // His one exception (12-09: "6 words is ok, this time. It's an exception"): this title only, pinned word for word.
        XCTAssertEqual(DroppedPiecesWords.joinedTitle, "Your protected faces hold it together")
    }

    // MARK: 2. core's block

    func testCoresBlockIsReadAsWritten() throws {
        let block: [String: Any] = ["code": "face_too_small", "title": "Pick a larger load face",
                                    "cause": "This load face is finer than the detail level sees.",
                                    "fix": "Pick a larger face, or raise the detail level.", "show_me": true,
                                    "place": ["faces": [17, -1], "load_and_anchors": true,
                                              "box_mm": [[8, 3, 9], [1, 9, 14]]],
                                    "detail": "topopt-cli: no external load"]
        let n = try XCTUnwrap(FailureNotice.parse(block))
        XCTAssertEqual(n.code, "face_too_small")
        XCTAssertEqual(n.title, "Pick a larger load face")
        XCTAssertEqual(n.place.faces, [17], "a drawn zone's -1 is no face")
        XCTAssertTrue(n.place.loadAndAnchors)
        XCTAssertEqual(n.place.box, .init(lo: SIMD3(1, 3, 9), hi: SIMD3(8, 9, 14)))
        XCTAssertTrue(n.offersShowMe)
        XCTAssertFalse(n.offersRunAgain)
        XCTAssertEqual(n.detail, "topopt-cli: no external load")
        // show_me false (or no place): no Show me, whatever the code can do
        var off = block; off["show_me"] = false
        XCTAssertEqual(FailureNotice.parse(off)?.offersShowMe, false)
        var nowhere = block; nowhere["place"] = nil
        XCTAssertEqual(FailureNotice.parse(nowhere)?.offersShowMe, false)
        // the worker's own block (no place): Run it again
        let oom = try XCTUnwrap(FailureNotice.parse(["code": "out_of_memory", "title": "Lower the detail level",
                                                     "cause": "c", "fix": "f", "show_me": false, "detail": "SIGKILL"]))
        XCTAssertTrue(oom.offersRunAgain)
        XCTAssertFalse(oom.offersShowMe)
        XCTAssertNil(FailureNotice.parse(["title": "no code"]))
        XCTAssertNil(FailureNotice.parse("not a block"))
    }

    func testACodeOnlyBlockTakesTheCatalogueWordsAndCoresOwnSheetsStayWordless() {
        let n = FailureNotice.parse(["code": "not_held"])
        XCTAssertEqual(n?.title, "Anchor this part")
        XCTAssertEqual(n?.hasWords, true)
        for code in ["not_strong_enough", "anchor_let_go", "refused_other"] {
            XCTAssertEqual(FailureNotice.parse(["code": code])?.hasWords, false, "\(code): the app's own sheets say it")
        }
    }

    // MARK: 3. a refused version's reason

    func testReasonsMapToCoresCodes() {
        let cases: [(String, String)] = [
            ("rung infeasible (load path lost)", "version_path_lost"), ("load path not connected", "version_path_lost"),
            ("rung diverging (objective exploded)", "version_ran_away"), ("iteration time budget exceeded", "version_too_slow"),
            ("the load has no path to a mount", "load_unheld"), ("rung non-convergent (cg cap)", "solve_stalled"),
            ("margin below required", "not_strong_enough"), ("anchored piece detached", "anchor_let_go"),
            ("not held: the part reaches no anchor", "not_held"),
            ("Scenario \u{201C}Wind\u{201D}: not held: the part reaches no anchor", "not_held"),
            ("not held: a loaded piece reaches no anchor", "load_unheld"),
            ("not held: the part touches its anchors only along a line, so it can turn", "anchor_line"),
            ("not held: one of your kept parts is not joined to the part", "kept_part_loose"),
            ("not held: the part moves more than ten times its own size under the load", "moves_too_far"),
            ("the final check refused the file", "refused_other"), ("", ""),
        ]
        for (reason, code) in cases { XCTAssertEqual(FailureNotice.code(forRejection: reason), code, reason) }
    }

    // MARK: 4. the iPad's engine text

    func testTheIPadsEngineTextIsNamedOrUnknown() {
        XCTAssertEqual(FailureNotice.fromEngineMessage("std::bad_alloc").code, "out_of_memory")
        XCTAssertEqual(FailureNotice.fromEngineMessage("stopped: the solver did not converge (fine solve, 45 min)").code,
                       "solve_stalled")
        XCTAssertEqual(FailureNotice.fromEngineMessage("Scenario \u{201C}Wind\u{201D} is too light to shape the design").code,
                       "scenario_too_light")
        let u = FailureNotice.fromEngineMessage("  topopt-cli: job.json: face region 107 declares nothing  ")
        XCTAssertEqual(u.code, "unknown")
        XCTAssertEqual(u.title, "Send us the report")
        XCTAssertEqual(u.detail, "topopt-cli: job.json: face region 107 declares nothing", "the engine's words behind the (i)")
        let e = RunModel.onEngineFailure(TopOptError(message: "CG did not converge in 5000 iters"))
        XCTAssertEqual(e.failureNotice?.code, "unknown")
        XCTAssertEqual(e.message, "CG did not converge in 5000 iters")
        XCTAssertEqual(RunModel.onEngineFailure(TopOptError(message: " ")).failureNotice?.detail, RunFailure.unknownSolverError,
                       "never an empty (i)")
    }

    /// ★ Release 29 (the reviewer's 12-09 A, his "agreed"): the iPad's own run out of memory says "this iPad"; core's catalogue,
    /// the Mac's own run and a run the iPad sent to the Mac (core's block) keep "this Mac".
    func testTheIPadsOwnRunOutOfMemorySaysThisIPad() throws {
        let mac = "At this detail level the part needs more memory than this Mac has free."
        let pad = "At this detail level the part needs more memory than this iPad has free."
        XCTAssertEqual(FailureNotice.catalogue["out_of_memory"]?.cause, mac, "the catalogue stays core's, word for word")
        let onIPad = FailureNotice.fromEngineMessage("std::bad_alloc", iPad: true)
        let onMac = FailureNotice.fromEngineMessage("std::bad_alloc", iPad: false)
        XCTAssertEqual(onIPad.cause, pad, "★ the iPad's own run")
        XCTAssertEqual(onMac.cause, mac, "the Mac's own run")
        XCTAssertEqual(onIPad.code, "out_of_memory")
        XCTAssertEqual(onIPad.title, onMac.title)
        XCTAssertEqual(onIPad.fix, onMac.fix)
        XCTAssertTrue(onIPad.offersRunAgain)
        XCTAssertFalse(FailureNoticeWords.onIPad, "this test host is the Mac")
        XCTAssertEqual(FailureNotice.fromEngineMessage("std::bad_alloc").cause, mac, "the platform's word by default")
        // a run the iPad sent to the Mac ran out of the Mac's memory: core's block, core's words
        XCTAssertEqual(FailureNotice.parse(block("out_of_memory"))?.cause, mac)
        // only the device word: every other cause as it is
        for (code, w) in FailureNotice.catalogue where code != "out_of_memory" {
            XCTAssertEqual(FailureNoticeWords.onThisDevice(w.cause, iPad: true), w.cause, code)
        }
        XCTAssertEqual(FailureNotice.fromEngineMessage("CG did not converge", iPad: true).cause,
                       FailureNotice.catalogue["unknown"]?.cause)
        // what the pop-up and the sheet say is the notice's cause
        XCTAssertEqual(RunFailure.notice(onIPad).message, pad + "\n\nTry this: " + onIPad.fix)
        XCTAssertEqual(RunFailure.notice(onMac).message, mac + "\n\nTry this: " + onMac.fix)
    }

    // MARK: 5. RunModel

    private func request() -> RunRequest {
        RunRequest(modelPath: "/tmp/x.step", material: "PLA", materialsPath: "", rulesPath: "", resolution: 32, projectName: "P")
    }

    private func refused(_ vf: Double, margin: Double = 0) -> OptimizeVariant {
        OptimizeVariant(requestedVolumeFraction: vf, achievedVolumeFraction: vf, massGrams: 10, supportVolumeVoxels: 0,
                        meshTriangleCount: 1, worstCaseMargin: margin, accepted: false, v3Passes: true,
                        meshVertices: [0, 0, 0, 1, 0, 0, 0, 1, 0], meshIndices: [0, 1, 2])
    }

    private func allRefused(_ report: [String: Any]) -> RunModel {
        let m = RunModel(scheduler: SynchronousRunScheduler())
        let data = try? JSONSerialization.data(withJSONObject: report)
        m.runner = { _, _, _ in
            OptimizeOutcome(variants: [self.refused(0.5), self.refused(0.3)], stoppedOnMargin: true, cancelled: false,
                            acceptedCount: 0, reportJSON: data)
        }
        m.start(request())
        return m
    }

    private func block(_ code: String) -> [String: Any] {
        let w = FailureNotice.catalogue[code]
        return ["code": code, "title": w?.title ?? "", "cause": w?.cause ?? "", "fix": w?.fix ?? "", "show_me": false]
    }

    func testAnEngineFailureWithANoticeIsOnePopUpNeverTheButtonLine() throws {
        let m = RunModel(scheduler: SynchronousRunScheduler())
        let n = try XCTUnwrap(FailureNotice.parse(["code": "face_too_small", "title": "Pick a larger load face", "cause": "c",
                                                   "fix": "f", "show_me": true, "place": ["faces": [3]], "detail": "d"]))
        m.runner = { _, _, _ in throw RemoteRunError("c", failure: n) }
        m.start(request())
        XCTAssertEqual(m.phase, .failed)
        XCTAssertEqual(m.failure, .notice(n))
        XCTAssertFalse(m.failureShowsOnButton, "★ his yes: the pop-up opens by itself")
        XCTAssertEqual(m.failure?.title, "Pick a larger load face")
        XCTAssertEqual(m.failure?.message, "c\n\nTry this: f")
        XCTAssertEqual(m.lastEngineFailureText, "d")
        // Close, then the marker's tap raises the same pop-up again
        m.dismissFailure()
        XCTAssertEqual(m.phase, .idle)
        m.showAgain(n)
        XCTAssertEqual(m.phase, .failed)
        XCTAssertEqual(m.failure, .notice(n))
        m.dismissFailure()
        XCTAssertNil(m.failure)
    }

    func testTheIPadsEngineFailureIsThePopUpToo() {
        let m = RunModel(scheduler: SynchronousRunScheduler())
        m.runner = { _, _, _ in throw RunModel.onEngineFailure(TopOptError(message: "std::bad_alloc")) }
        m.start(request())
        guard case .notice(let n) = m.failure else { return XCTFail("★ the iPad's failure is the same pop-up: \(String(describing: m.failure))") }
        XCTAssertEqual(n.code, "out_of_memory")
        XCTAssertTrue(n.offersRunAgain)
        XCTAssertFalse(m.failureShowsOnButton)
    }

    func testAnErrorWithNoNoticeKeepsTheButtonLine() {
        let m = RunModel(scheduler: SynchronousRunScheduler())
        m.runner = { _, _, _ in throw RemoteRunError(RemoteRun.workerUnreachableMessage) }
        m.start(request())
        XCTAssertEqual(m.failure, .solver(RemoteRun.workerUnreachableMessage))
        XCTAssertTrue(m.failureShowsOnButton, "the Mac unreachable is not an engine failure: today's line")
    }

    func testEveryVersionRefusedSaysTheLastOnesWordsNotZeroMargin() {
        let m = allRefused(["rejected_variants": [
            ["volume_fraction": 0.5, "accepted": false, "rejection_reason": "margin below required", "failure": ["code": "not_strong_enough"]],
            ["volume_fraction": 0.3, "accepted": false, "rejection_reason": "rung diverging (objective exploded)",
             "failure": block("version_ran_away")],
        ]])
        XCTAssertEqual(m.phase, .failed)
        guard case .notice(let n) = m.failure else { return XCTFail("★ never 'Not strong enough to print' at 0.00×: \(String(describing: m.failure))") }
        XCTAssertEqual(n.title, "Choose a smaller weight saving")
        XCTAssertEqual(n.cause, "At this weight saving the design's maths ran away.")
        XCTAssertNotEqual(m.failure?.title, "Not strong enough to print")
    }

    func testALastRefusalWithoutWordsKeepsTodaysSheets() {
        let m = allRefused(["rejected_variants": [
            ["volume_fraction": 0.3, "accepted": false, "rejection_reason": "margin below required",
             "failure": ["code": "not_strong_enough"]],
        ]])
        XCTAssertEqual(m.failure?.title, "Not strong enough to print", "★ a real strength refusal keeps its own sheet")
        let old = allRefused(["rejected_variants": [["volume_fraction": 0.3, "accepted": false,
                                                     "rejection_reason": "rung diverging (objective exploded)"]]])
        XCTAssertEqual(old.failure?.title, "Not strong enough to print",
                       "a report from before the block keeps today's sheet (only the block, or a not-held reason, is read)")
    }

    func testAStrengthenRunWhoseDrawingIsNotHeldSaysAnchorThisPartNeverMassZero() throws {
        let report: [String: Any] = [
            "strengthen": ["as_drawn_margin": 0, "margin_required": 1.5, "ceiling_margin": 0, "original_mass_grams": 0,
                           "coarse_resolution": 32, "versions": [
                            ["version": 1, "status": "repaired", "volume_fraction": 0.3, "verified_margin": 1.6, "mass_grams": 8.2,
                             "mass_fraction_of_original": 0, "note": ""]]],
            "rejected_variants": [["volume_fraction": 0.3, "accepted": false, "rejection_reason": "margin below required",
                                   "failure": ["code": "not_strong_enough"]]],
        ]
        let m = allRefused(report)
        guard case .notice(let n) = m.failure else { return XCTFail("\(String(describing: m.failure))") }
        XCTAssertEqual(n.code, "not_held")
        XCTAssertEqual(n.title, "Anchor this part")
        // and the cards never say a share of a drawing that has no grams
        let b = try XCTUnwrap(RunReportBlocks.decode(reportJSON: try JSONSerialization.data(withJSONObject: report)))
        XCTAssertTrue(try XCTUnwrap(b.strengthen).asDrawnRefused)
        let lines = StrengthenText.cards(b).flatMap(\.lines)
        XCTAssertTrue(lines.contains("8.2 g"), "\(lines)")
        XCTAssertFalse(lines.contains { $0.contains("of the original") }, "★ never '0 % of the original': \(lines)")
    }

    // MARK: 6. the Mac's run: the error event

    func testTheWorkersBlockReachesTheErrorTheRunThrows() throws {
        let run = RemoteRun(config: RemoteRunnerConfig(host: "127.0.0.1", port: 8757, expectedFingerprint: "fp"),
                            request: request(), progress: { _, _, _ in true }, onVariant: { _ in })
        let task = URLSession.shared.dataTask(with: URL(string: "http://127.0.0.1/x")!)
        let ev = #"{"type": "error", "returncode": -9, "message": "rung 3", "code": "out_of_memory", "failure": {"code": "out_of_memory", "title": "Lower the detail level", "cause": "At this detail level the part needs more memory than this Mac has free.", "fix": "Lower the detail level, or close other apps and run it again.", "show_me": false, "detail": "topopt-cli was stopped by SIGKILL"}}"#
        run.testFeedSSE(Data(("data: " + ev + "\n\n").utf8), task: task)
        let e = try XCTUnwrap(run.testTerminalError)
        XCTAssertEqual(e.message, "rung 3")
        XCTAssertEqual(e.failureNotice?.code, "out_of_memory")
        XCTAssertEqual(e.failureNotice?.title, "Lower the detail level")
        XCTAssertEqual(e.failureNotice?.offersRunAgain, true)
        // an older worker's event (no block): no notice, today's line
        let old = RemoteRun(config: RemoteRunnerConfig(host: "127.0.0.1", port: 8757, expectedFingerprint: "fp"),
                            request: request(), progress: { _, _, _ in true }, onVariant: { _ in })
        old.testFeedSSE(Data("data: {\"type\": \"error\", \"message\": \"topopt-cli: boom\"}\n\n".utf8), task: task)
        XCTAssertNil(try XCTUnwrap(old.testTerminalError).failureNotice)
    }

    // MARK: 7. analyze's not-held refusal (release 29, F1)

    func testAnalyzesNotHeldRefusalIsReadFromItsReport() throws {
        // as core 2f07dbf5's analyze_job writes it: exit 0, verdict REJECTED, no analysis.json
        let withBlock: [String: Any] = ["material": "PLA", "variants": [], "rejected_variants": [
            ["volume_fraction": 1, "accepted": false, "margin_required": 1.5,
             "rejection_reason": "not held: the part reaches no anchor",
             "failure": ["code": "not_held", "title": "Anchor this part", "cause": "This part doesn't touch any anchor face, so nothing holds it.",
                         "fix": "Add an anchor on it, or join it to an anchored piece.", "show_me": false]]]]
        let n = try XCTUnwrap(PrintCheckJobs.reportNotice(analysisReport: JSONSerialization.data(withJSONObject: withBlock)))
        XCTAssertEqual(n.title, "Anchor this part")
        // only the reason (no block): mapped to the same words
        let reasonOnly: [String: Any] = ["rejected_variants": [["accepted": false,
            "rejection_reason": "Scenario \u{201C}Side\u{201D}: not held: the part touches its anchors only along a line, so it can turn"]]]
        XCTAssertEqual(PrintCheckJobs.reportNotice(analysisReport: try JSONSerialization.data(withJSONObject: reasonOnly))?.title,
                       "Widen the anchor")
        // a failed analyze: its top-level block
        let failed: [String: Any] = ["status": "failed", "failure": ["code": "model_unreadable"]]
        XCTAssertEqual(PrintCheckJobs.reportNotice(analysisReport: try JSONSerialization.data(withJSONObject: failed))?.title,
                       "Re-export as a solid")
        // a passing one: nothing to say
        let passed: [String: Any] = ["variants": [["accepted": true]], "rejected_variants": []]
        XCTAssertNil(PrintCheckJobs.reportNotice(analysisReport: try JSONSerialization.data(withJSONObject: passed)))
    }
}
