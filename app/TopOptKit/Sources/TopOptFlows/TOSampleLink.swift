// TOSampleLink.swift — ★ release 30, the live TO Setup sample: builder A's run model on builder B's page.
//
// A's TOSampleRun runs the sample and says where each stop lands (SEAM.md); the page draws TOSampleScreen. The link reads
// the run whenever it changes (once per run-loop turn) and hands the page plain values: each version's frames on the run's
// own store, his drawn parts, the stops and where each lands on each version (a finished shape's file and numbers once its
// finish is done; whether it is being finished), "Carving your sample", and whether Refresh is blue. No versions: the bare
// state (TOSampleScreen.bare), never a stand-in version with no frames (the independent review's finding 1: a stand-in made
// the clock run for the whole session).
import Foundation
import Combine

@MainActor
final class TOSampleLink {
    /// The page's one link (A's TOSampleRun.shared on TOSamplePlayer.shared).
    static let shared = TOSampleLink(run: .shared, player: .shared)

    let run: TOSampleRun
    let player: TOSamplePlayer
    private var watch: AnyCancellable?
    private var settings: TOSampleSettings?
    private var queued = false

    init(run: TOSampleRun, player: TOSamplePlayer) {
        self.run = run
        self.player = player
        watch = run.objectWillChange.sink { [weak self] _ in self?.later() }
        push()
    }

    // MARK: what the page calls

    /// The page shows (`showing`), or his settings change: the stops follow his Safety margin and Refresh says whether the
    /// carve shown was made with these settings.
    func settingsNow(_ s: TOSampleSettings, showing: Bool = false) {
        settings = s
        if showing || run.userMargin != s.margin { run.setUserMargin(s.margin) }   // (A: call it when the page shows, too)
        push()
    }

    /// Refresh: carve again with his settings now (A cancels the carve under way).
    func refresh(_ s: TOSampleSettings, runner: CarveRunning, materialsPath: String, rulesPath: String) {
        settings = s
        run.refresh(Self.ask(s), runner: runner, materialsPath: materialsPath, rulesPath: rulesPath)
        push()
    }

    /// Leaving the page: the sample's carve stops (the last done carve shows again when he comes back).
    func leave() {
        run.cancel()
    }

    // MARK: the run, as the page draws it

    /// The run changes many times a second while it carves: read it once per run-loop turn, after the change.
    private func later() {
        guard !queued else { return }
        queued = true
        DispatchQueue.main.async { [weak self] in
            self?.queued = false
            self?.push()
        }
    }

    func push() {
        guard !Self.heldForTests else { return }
        player.update(Self.screen(run, settings: settings))
    }
    /// Test hook: the page's sample is fed by the test (a saved real run), not by the run model.
    nonisolated(unsafe) static var heldForTests = false

    static func ask(_ s: TOSampleSettings) -> TOSampleAsk {
        TOSampleAsk(settings: s.carve, calm: s.calm, margin: s.margin)
    }

    static func screen(_ run: TOSampleRun, settings: TOSampleSettings?) -> TOSampleScreen {
        var s = TOSampleScreen()
        let drawn = run.run.map { run.store.drawnPartsURL(run: $0) }
        s.reels = run.versions.map { v in
            TOSampleReel(framesURL: run.store.framesURL(v.start), drawnPartsURL: drawn, ended: v.ended,
                         frameCount: v.frameCount, startGrams: v.startShape?.grams, startHolds: v.startShape?.holds)
        }
        s.carving = run.phase == .running
        s.outOfDate = settings.map { !run.isCurrent(ask($0)) } ?? false
        s.userMargin = run.userMargin
        s.marginStops = run.marginStops
        s.weightStops = run.sortedWeightStops.map { TOSampleWeightButton(grams: $0, share: run.percentOfStart($0).map { $0 / 100 }) }
        s.plannedSteps = run.plannedSteps
        for b in s.buttons {
            let landed = run.versions.indices.map { i -> (TOSampleLanding, TOSampleFinish?) in
                let l = run.landing(b, version: i)
                if case .shape(let shape) = l { return (l, run.finish(of: shape, version: i)) }
                return (l, nil)
            }
            s.goals[b] = landed.map { goal($0.0, finish: $0.1) }
            s.finishing[b] = landed.map { finishing($0.1) }
        }
        return s
    }

    /// A finish waiting its turn or under way ("Rounding the edges" while its stop is the one selected).
    nonisolated static func finishing(_ f: TOSampleFinish?) -> Bool {
        switch f {
        case .waiting?, .rounding?: return true
        default: return false
        }
    }

    /// A's landing as the page plays it: the frame, its checked numbers, and its finished file once the finish is done (with
    /// the finished part's own numbers, shown whether they pass or not).
    nonisolated static func goal(_ l: TOSampleLanding, finish: TOSampleFinish?) -> TOSampleGoal {
        switch l {
        case .shape(let sh):
            if case .done(let r) = finish {
                return .shape(frame: sh.frameIndex, grams: r.grams ?? sh.grams, holds: r.margin ?? sh.holds, finished: r.fileURL)
            }
            return .shape(frame: sh.frameIndex, grams: sh.grams, holds: sh.holds)
        case .onItsWay:
            return .onItsWay
        case .tooHigh(let start, let m):
            return .tooHigh(frame: start.frameIndex, grams: start.grams, holds: start.holds ?? 0, margin: m)
        }
    }
}
