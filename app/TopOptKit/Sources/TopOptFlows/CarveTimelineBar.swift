// CarveTimelineBar.swift — stage 7 step 19: the Results timeline drawn as one box (his 12-07 design;
// CarveTimelineModel.swift holds every rule, this file only draws them).
//
//   [ Start 1 of 3 ▾ ]                                   [ Preview | Final ]
//   ┌────────────────────────────────────────────────────────────────────┐
//   │■■■■■■■■■■■■■■■■│· · · · · · · · · · ·│· · · · ·   ▏                │   blue = careful frames (the accent),
//   └────────────────────────────────────────────────────────────────────┘   dots = the preview (secondary text colour)
//    ticks at every step end · the split mark (amber) · the path's end (red) · greyed where a frame cannot be picked
//   Holds 9.4x, 101 g                                               [ Pick ]
//
// Frames swap, they never morph (his rule): dragging along the box moves to the nearest frame, and the parent shows its
// mesh (`CarveTimelineBarModel.shown`, then `CarveFrameStore.mesh`). The colours are read as the bar draws, so the
// accent he picks in App Settings is the blue here. Steps 18 and 21 place the bar and wire the pick (#362).
import SwiftUI
import TopOptDesign
import TopOptKit

extension CarveTimelineBarModel {
    /// What the bar shows for the selected path frame: the frame itself, or (Final) its careful frame at the same place.
    /// Nil when nothing is selected or, for Final, the careful frame is not in yet.
    public func shown(selected index: Int?, final: Bool) -> (track: CarveTimelineTrack, frame: CarveTimelineFrame)? {
        guard let index, let f = path.frames.first(where: { $0.index == index }) else { return nil }
        if final, process == .topologyOptimization { return finalFrame(for: f) }
        return (path, f)
    }

    /// Whether the selected path frame has a Final to switch to.
    public func hasFinal(selected index: Int?) -> Bool {
        shown(selected: index, final: true) != nil && process == .topologyOptimization
    }
}

public struct CarveTimelineBar: View {
    public let model: CarveTimelineBarModel
    @Binding public var selected: Int?
    @Binding public var showFinal: Bool
    /// Which start this is (1-based) and how many there are.
    public let startPosition: Int
    public let startCount: Int
    public let onSelectStart: (Int) -> Void
    /// Nil: the start menu has no "Try another start" (#362, 12-12: never a placeholder; step 21 wires it).
    public let onTryAnotherStart: (() -> Void)?
    /// ★ Step 21: false while the run is going (Pick waits for it to end).
    public let pickEnabled: Bool
    /// ★ Step 21: the Results page's dock draws its own numbers and "Pick this shape": the bar then is the bar only.
    public let showsPickRow: Bool
    /// Nil: no Pick button (#362, 12-12: picking is on the Results page, his 12-11; step 21 wires it).
    public let onPick: ((CarveTimelineTrack, CarveTimelineFrame) -> Void)?

    public init(model: CarveTimelineBarModel, selected: Binding<Int?>, showFinal: Binding<Bool>, startPosition: Int,
                startCount: Int, onSelectStart: @escaping (Int) -> Void, pickEnabled: Bool = true,
                showsPickRow: Bool = true, onTryAnotherStart: (() -> Void)?,
                onPick: ((CarveTimelineTrack, CarveTimelineFrame) -> Void)?) {
        self.model = model
        self._selected = selected
        self._showFinal = showFinal
        self.startPosition = startPosition
        self.startCount = startCount
        self.onSelectStart = onSelectStart
        self.onTryAnotherStart = onTryAnotherStart
        self.pickEnabled = pickEnabled
        self.showsPickRow = showsPickRow
        self.onPick = onPick
    }

    private static let barHeight: CGFloat = 30
    private static let corner: CGFloat = 7

    public var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                if startCount > 0 { startChooser }   // ★ step 21: Topology Optimization has one start, no chooser
                Spacer(minLength: 12)
                if model.process == .topologyOptimization { previewFinal }
            }
            box
            if showsPickRow {
            HStack {
                Text(numbers ?? " ")
                    .font(DS.TypeScale.bodyStrong.font)
                    .foregroundStyle(DS.Color.textPrimary.color)
                    .accessibilityIdentifier("carve.timeline.numbers")
                Spacer(minLength: 12)
                if let onPick {
                    Button {
                        if let s = shown { onPick(s.track, s.frame) }
                    } label: {
                        Text(CarveTimelineWords.pick).font(DS.TypeScale.bodyStrong.font)
                            .foregroundStyle(Color.white)
                            .padding(.horizontal, 22)
                            .frame(minWidth: 88, minHeight: 44)   // the app's 44 pt touch rule (U3)
                            .background(Capsule().fill(DS.Color.accent.color))
                            .contentShape(Capsule())
                    }
                    .buttonStyle(.plain)
                    .disabled(!canPickShown || !pickEnabled)
                    .opacity(canPickShown && pickEnabled ? 1 : 0.4)
                    .accessibilityIdentifier("carve.timeline.pick")
                    .background(DSParts.publish("carveTimelinePick"))
                }
            }
            }   // showsPickRow
        }
        .padding(14)
        .background(RoundedRectangle(cornerRadius: 14).fill(DS.Surface.bar.color))
        .overlay(RoundedRectangle(cornerRadius: 14).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
    }

    // MARK: the pieces

    private var shown: (track: CarveTimelineTrack, frame: CarveTimelineFrame)? {
        model.shown(selected: selected, final: showFinal)
    }

    private var numbers: String? {
        shown.flatMap { CarveTimelineWords.numbers($0.frame) }
    }

    private var canPickShown: Bool {
        guard let s = shown else { return false }
        return s.track.canPick(s.frame)
    }

    private var startChooser: some View {
        Menu {
            ForEach(1...max(startCount, 1), id: \.self) { i in
                Button(CarveTimelineWords.start(i, of: startCount)) { onSelectStart(i) }
            }
            if let onTryAnotherStart {
                Divider()
                Button(CarveTimelineWords.tryAnotherStart, action: onTryAnotherStart)
            }
        } label: {
            Text(CarveTimelineWords.start(startPosition, of: startCount))
                .font(DS.TypeScale.callout.font)
                .foregroundStyle(DS.Color.textPrimary.color)
                .frame(minHeight: 44)   // U3
                .contentShape(Rectangle())
        }
        .accessibilityIdentifier("carve.timeline.start")
    }

    private var previewFinal: some View {
        let enabled = model.hasFinal(selected: selected) || showFinal
        return HStack(spacing: 3) {
            segment(CarveTimelineWords.preview, on: !showFinal) { showFinal = false }
            segment(CarveTimelineWords.final, on: showFinal) { showFinal = true }
        }
        .padding(3)
        .background(Capsule().fill(DS.Color.fillSelected.color.opacity(0.35)))
        .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.45)
        .accessibilityIdentifier("carve.timeline.previewFinal")
    }

    /// One half of the Preview / Final switch: 44 pt tall (U3).
    private func segment(_ title: String, on: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(DS.TypeScale.callout.font.weight(on ? .semibold : .regular))
                .foregroundStyle(on ? DS.Color.textPrimary.color : DS.Color.textSecondary.color)
                .frame(minWidth: 72, minHeight: 44)
                .background(Capsule().fill(on ? DS.Color.fillSelected.color : Color.clear))
                .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? .isSelected : [])
    }

    private var box: some View {
        GeometryReader { geo in
            let w = geo.size.width
            let h = Self.barHeight
            ZStack(alignment: .topLeading) {
                // The dots: the preview's reach.
                if let d = model.dottedFill {
                    Canvas { ctx, size in
                        let dot = DS.Color.textSecondary.color
                        var x = 4.0
                        while x < Double(size.width) - 2 {
                            for y in stride(from: 6.0, to: Double(size.height) - 3, by: 6.0) {
                                ctx.fill(Path(ellipseIn: CGRect(x: x - 1.2, y: y - 1.2, width: 2.4, height: 2.4)),
                                         with: .color(dot))
                            }
                            x += 6
                        }
                    }
                    .frame(width: max(0, w * (d.upperBound - d.lowerBound)), height: h)
                    .offset(x: w * d.lowerBound)
                }
                // The blue: careful frames, colouring in the dots.
                ForEach(Array(model.blueFills.enumerated()), id: \.offset) { _, r in
                    Rectangle().fill(DS.Color.accent.color)
                        .frame(width: max(0, w * (r.upperBound - r.lowerBound)), height: h)
                        .offset(x: w * r.lowerBound)
                }
                // Greyed: frames that cannot be picked, a flat grey over everything under it.
                ForEach(Array(model.path.greyedSpans.enumerated()), id: \.offset) { _, r in
                    Rectangle().fill(DS.Color.textDisabled.color).background(DS.Color.background.color)
                        .frame(width: max(0, w * (r.upperBound - r.lowerBound)), height: h)
                        .offset(x: w * r.lowerBound)
                }
                // Step ticks.
                ForEach(Array(model.path.stepTicks.dropLast().enumerated()), id: \.offset) { _, x in
                    Rectangle().fill(DS.Color.textTertiary.color)
                        .frame(width: 1, height: h)
                        .offset(x: w * x - 0.5)
                }
                // The split mark and the path's end.
                if let s = model.path.splitMark {
                    mark(at: w * s, height: h, color: DS.Color.warning.color, label: CarveTimelineWords.splitMark)
                }
                if let e = model.path.endMark {
                    mark(at: w * e, height: h, color: DS.Color.danger.color, label: CarveTimelineWords.endMark)
                }
                // The scrubber.
                if let i = selected {
                    Capsule().fill(DS.Color.textPrimary.color)
                        .frame(width: 4, height: h + 8)
                        .offset(x: w * model.path.position(of: i) - 2, y: -4)
                        .shadow(color: .black.opacity(0.5), radius: 2)
                }
            }
            .frame(width: w, height: h, alignment: .topLeading)
            .clipShape(RoundedRectangle(cornerRadius: Self.corner))
            .overlay(RoundedRectangle(cornerRadius: Self.corner).strokeBorder(DS.Color.textSecondary.color, lineWidth: 1))
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0).onChanged { v in
                let x = min(max(Double(v.location.x / max(w, 1)), 0), 1)
                if let f = model.path.frame(nearest: x), f.index != selected { selected = f.index }
            })
            .accessibilityElement()
            .accessibilityIdentifier("carve.timeline.box")
            .accessibilityLabel(numbers ?? "")
        }
        .frame(height: Self.barHeight + 18)
    }

    private func mark(at x: CGFloat, height h: CGFloat, color: Color, label: String) -> some View {
        Rectangle().fill(color)
            .frame(width: 3, height: h)
            .offset(x: x - 1)
            .accessibilityLabel(label)
    }
}
