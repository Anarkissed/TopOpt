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
    /// ★ Step 21 (his 12-11): picking is on the Results page; Pick here opens it at this frame.
    let onOpenResults: (() -> Void)?

    public init(run: CarveRun, onClose: @escaping () -> Void, onOpenResults: (() -> Void)? = nil) {
        self.run = run
        self.onClose = onClose
        self.onOpenResults = onOpenResults
    }

    public var body: some View {
        if run.minimized {
            chip.frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top).padding(.top, 72)
        } else {
            ZStack {
                Color.black.opacity(0.45).ignoresSafeArea()
                panel
            }
            .transaction { $0.animation = nil }   // ★ his "live preview: just swap"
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
                                 // ★ #362 (his 12-12): never a placeholder. Step 21 wires both: Pick opens the Results
                                 // page (his 12-11) once the run ends; with no Results page there is no Pick button.
                                 pickEnabled: !run.isRunning,
                                 onTryAnotherStart: { run.tryAnotherStart() },
                                 onPick: onOpenResults.map { open in { _, _ in open() } })
                    .background(DSParts.publish("carveRunBar"))
                    .accessibilityIdentifier("carve-run-bar")
            }
            HStack(spacing: DS.Space.m) {
                Spacer(minLength: 0)
                if run.isRunning {   // ★ his 12-13: Cancel on the left, "Run in background" on the right
                    // step 15: a finish is never cancelled part way, so its Cancel stays greyed (no new words)
                    PillButton(CarveRunWords.cancel, style: .danger) { run.cancel() }
                        .disabled(run.job.isFinish)
                        .opacity(run.job.isFinish ? 0.4 : 1)
                        .background(DSParts.publish("carveRunCancel"))
                        .accessibilityIdentifier("carve-run-cancel")
                    PillButton(CarveRunWords.runInBackground, style: .secondary) { run.minimized = true }
                        .background(DSParts.publish("carveRunBackground"))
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
}
