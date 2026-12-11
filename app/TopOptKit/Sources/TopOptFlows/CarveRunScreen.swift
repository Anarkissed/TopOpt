// CarveRunScreen.swift — ★ Stage 7 step 18: the running screen of a carve run. One large dark panel, centred: the run's
// name, its latest frame (meshed by the engine, swapped in as it lands: no animation, his rule), the progress in rounds,
// and the run's timeline bar (CarveTimelineBar, step 19). Run in background folds it to a chip; a tap opens it again.
// Cancel keeps every frame made so far.
import SwiftUI
import TopOptDesign
import TopOptKit

public struct CarveRunScreen: View {
    @ObservedObject var run: CarveRun
    let onClose: () -> Void
    /// ★ Step 21: the pick in progress (its panel shows over the run's).
    @State private var pick: CarvePickFlow?
    @State private var pickedAt: (start: CarveRunStart, index: Int, numbers: String?)?

    public init(run: CarveRun, onClose: @escaping () -> Void) {
        self.run = run
        self.onClose = onClose
    }

    public var body: some View {
        if run.minimized {
            chip.frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top).padding(.top, 72)
        } else {
            ZStack {
                Color.black.opacity(0.45).ignoresSafeArea()
                if let flow = pick, let at = pickedAt {
                    CarveFinishedPanel(flow: flow, picked: at.start, pickedIndex: at.index, pickedNumbers: at.numbers,
                                       projectName: run.job.projectName,
                                       onSendToLattice: run.autoLattice,
                                       onClose: { pick = nil; pickedAt = nil })
                } else {
                    panel
                }
            }
            .transaction { $0.animation = nil }   // ★ his "live preview: just swap"
            .onChange(of: run.phase) { p in if p == .done, run.autoLattice != nil { autoPick() } }
        }
    }

    private var title: String { CarveRunWords.title(run.job.process, version: run.versionLabel) }

    private var panel: some View {
        VStack(alignment: .leading, spacing: DS.Space.m) {
            Text(title)
                .font(.system(size: 17, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color)
                .lineLimit(1)
                .said(title)
            ZStack {
                RoundedRectangle(cornerRadius: 14, style: .continuous).fill(DS.Surface.bar.color)
                if let img = run.image {
                    Image(decorative: img, scale: 1).resizable().interpolation(.high).aspectRatio(contentMode: .fit)
                        .padding(DS.Space.m)
                } else {
                    ProgressView().controlSize(.large)
                }
            }
            .frame(height: 360)
            .background(DSParts.publish("carveRunFrame"))
            Text(run.statusLine)
                .font(.system(size: 13.5, weight: .semibold)).foregroundStyle(DS.Color.textSecondary.color)
                .lineLimit(2)
                .said(run.statusLine)
                .background(DSParts.publish("carveRunStatus"))
                .accessibilityIdentifier("carve-run-status")
            if let bar = run.bar {
                CarveTimelineBar(model: bar, selected: $run.selected, showFinal: $run.showFinal,
                                 startPosition: (run.starts.firstIndex(of: bar.path.start) ?? 0) + 1,
                                 startCount: run.starts.count,   // ★ step 21: 0 for Topology Optimization (no chooser)
                                 onSelectStart: { i in
                                     guard run.starts.indices.contains(i - 1) else { return }
                                     let s = run.starts[i - 1]
                                     run.shownStart = s.run == run.job.run ? nil : s
                                     if s.run == run.job.run { run.shownSeed = s.seed }
                                     run.selected = nil
                                     run.reload()
                                 },
                                 onTryAnotherStart: { tryAnotherStart() },
                                 onPick: { track, frame in startPick(track, frame) })
                    .background(DSParts.publish("carveRunBar"))
                    .accessibilityIdentifier("carve-run-bar")
            }
            HStack(spacing: DS.Space.m) {
                Spacer(minLength: 0)
                if run.isRunning {
                    PillButton(CarveRunWords.runInBackground, style: .secondary) { run.minimized = true }
                        .background(DSParts.publish("carveRunBackground"))
                    PillButton(CarveRunWords.cancel, style: .danger) { run.cancel() }
                        .background(DSParts.publish("carveRunCancel"))
                        .accessibilityIdentifier("carve-run-cancel")
                } else {
                    PillButton(CarveRunWords.close) { onClose() }
                        .background(DSParts.publish("carveRunClose"))
                }
            }
        }
        .padding(DS.Space.l)
        .frame(width: 620)
        .background(RoundedRectangle(cornerRadius: DSParts.panelRadius, style: .continuous).fill(DS.Surface.panel.color))
        .overlay(RoundedRectangle(cornerRadius: DSParts.panelRadius, style: .continuous)
            .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
        .dsShadow(DS.Shadow.panel)
        .background(DSParts.publish("carveRunScreen"))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("carve-run-screen")
    }

    /// Run in background: one line at the top; a tap opens the screen again.
    private var chip: some View {
        let words = CarveRunWords.chip(version: run.versionLabel, round: run.round)
        return Button { run.minimized = false } label: {
            HStack(spacing: 8) {
                ProgressView().controlSize(.small)
                Text(words).font(.system(size: 13, weight: .semibold)).foregroundStyle(DS.Color.textPrimary.color)
            }
            .padding(.horizontal, 14).frame(minHeight: 44)
            .background(Capsule().fill(DS.Surface.panel.color))
            .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
        }
        .buttonStyle(.plain)
        .said(words)
        .background(DSParts.publish("carveRunChip"))
        .accessibilityIdentifier("carve-run-chip")
    }

    // MARK: ★ step 21: pick, Try another start, Optimize then Lattice

    private func startPick(_ track: CarveTimelineTrack, _ frame: CarveTimelineFrame) {
        guard let bar = run.bar, let sel = run.selected, let runner = run.runner,
              let plan = CarvePickPlan.of(bar, selected: sel, showFinal: run.showFinal) else { return }
        if plan == .waitForFinal {
            AppPopups.shared.show(CarvePickWords.waitTitle, CarvePickWords.waitText)
            return
        }
        let flow = CarvePickFlow(template: run.job, store: run.store, runner: runner,
                                 choice: .forVersion(run.store))
        pickedAt = (track.start, frame.index, CarveTimelineWords.numbers(frame))
        pick = flow
        Task { @MainActor in
            let ok = await flow.run(plan)
            if !ok, case .failed(let why) = flow.phase {
                AppPopups.shared.show(CarvePickWords.failedTitle, CarvePickWords.failedText(why))
            }
        }
    }

    private func tryAnotherStart() {
        guard run.job.process == .generativeDesign, let runner = run.runner,
              let path = run.store.job(run: run.job.run) else { return }
        guard !run.isRunning else {
            AppPopups.shared.show(CarvePickWords.stillRunningTitle, CarvePickWords.stillRunningText)
            return
        }
        let seed = CarveAutoPick.nextSeed(run.starts.map(\.seed) + run.job.seeds)
        let newRun = run.store.newRunID()
        guard let job = try? CarveAutoPick.anotherStart(path: path, run: newRun, seed: seed),
              let data = try? CarveJob.data(job) else { return }
        let rj = CarveRunJob(projectID: run.job.projectID, run: newRun, jobJSON: data, modelPath: run.job.modelPath,
                             projectName: run.job.projectName, process: run.job.process, exact: run.job.exact,
                             seeds: [seed], resolution: run.job.resolution, materialsPath: run.job.materialsPath,
                             rulesPath: run.job.rulesPath)
        CarveRunCenter.shared.start(rj, versionLabel: run.versionLabel, exact: run.projectExact, runner: runner,
                                    store: run.store)
    }

    /// "Optimize, then Lattice": the lightest passing shape on checked numbers, finished, handed to Lattice.
    private func autoPick() {
        guard let bar = run.bar, let runner = run.runner, let hand = run.autoLattice else { return }
        let tracks = run.starts.isEmpty ? [bar.path]
            : run.starts.compactMap { CarveTimelineTrack.load($0, from: run.store) }
        let flow = CarvePickFlow(template: run.job, store: run.store, runner: runner, choice: .forVersion(run.store))
        if let first = CarveAutoPick.passing(tracks).first {
            pickedAt = (first.track.start, first.frame.index, CarveTimelineWords.numbers(first.frame))
            pick = flow
        }
        Task { @MainActor in
            if let r = await flow.autoPick(bar, tracks: tracks) { hand(r) }
        }
    }
}
