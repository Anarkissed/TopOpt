// SegmentedGlass.swift — the design's inset segmented control (ROADMAP M7.2).
//
// The Filament/Resin and kg/lbs toggles in docs/design/TopOpt.dc.html: an inset
// dark track (`rgba(0,0,0,0.3)`, `rgba(255,255,255,0.07)` hairline, `3px` pad,
// `12px` radius) with a selected segment lit `rgba(255,255,255,0.16)`/white and
// unselected segments transparent with `rgba(242,242,245,0.5)` text. Generic over
// any `Hashable` value so callers bind an enum or a String.

import SwiftUI

public struct SegmentedGlass<Value: Hashable>: View {
    /// One selectable segment: its `value` and display `label`.
    public struct Segment: Identifiable {
        public let value: Value
        public let label: String
        public var id: Value { value }
        public init(_ value: Value, _ label: String) {
            self.value = value
            self.label = label
        }
    }

    private let segments: [Segment]
    @Binding private var selection: Value
    /// A setting row's small segments (the approved mockup's `.seg.sm`, 2026-11-02): 28 pt, 12 pt type, as wide as their
    /// words; each still takes a 44 pt tall tap.
    private let small: Bool
    /// ★ His 12-12 (touch areas, 10a): small segments drawn at least `fingerWidth` wide, so with the split 2 pt gaps between
    /// them every segment, the middle one too, takes a full 44 pt wide tap (Settings › Units: kg │ lb │ N).
    private let fingerWide: Bool
    /// 44 pt less the 2 pt gap between two small segments (each takes half of it).
    public static var fingerWidth: CGFloat { DSTouch.minimum - 2 }
    /// ★ Release 30 (his 12-13 ruling 32 b): small segments drawn at least this wide (nil: as wide as their words) — for a
    /// row on a page drawn scaled down, where `fingerWidth` is not enough on the screen.
    private let minSegmentWidth: CGFloat?
    /// ★ Release 30 (his 12-13 ruling 32 b): the room between small segments (nil: 2, as designed) — each segment's touch
    /// area takes its share of it (TouchTarget.swift), so short segments reach 44 pt on the screen without being drawn wider.
    private let segmentSpacing: CGFloat?

    public init(_ segments: [Segment], selection: Binding<Value>, small: Bool = false, fingerWide: Bool = false,
                minSegmentWidth: CGFloat? = nil, segmentSpacing: CGFloat? = nil) {
        self.segments = segments
        self._selection = selection
        self.small = small
        self.fingerWide = fingerWide
        self.minSegmentWidth = minSegmentWidth
        self.segmentSpacing = segmentSpacing
    }

    public var body: some View {
        if small { smallBody } else { fullBody }
    }

    /// The inset dark track every segmented control sits in (3 pt inside it), shared with the controls built on this look
    /// (★ release 30: the TO sample's stop rows).
    public static var track: some View {
        RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous)
            .fill(.black.opacity(0.30))
            .overlay {
                RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous)
                    .strokeBorder(DS.Color.strokeSubtle.color, lineWidth: 1)
            }
    }

    /// The selected segment's light fill.
    public static var selectedFill: some View {
        RoundedRectangle(cornerRadius: DS.Radius.segment, style: .continuous)
            .fill(DS.Color.fillSelected.color)
    }

    private var smallBody: some View {
        HStack(spacing: segmentSpacing ?? 2) {
            ForEach(segments) { seg in
                // his 12-11: each segment a 44 pt touch area, the gaps between them split (TouchTarget.swift)
                DSTouchTarget("segment-\(seg.label)") { pad in smallSegment(seg, pad) }
            }
        }
        .padding(3)
        .background { Self.track }
        .fixedSize()
        .animation(.easeOut(duration: 0.15), value: selection)
    }

    private var fullBody: some View {
        HStack(spacing: 0) {
            ForEach(segments) { seg in
                // his 12-11: each segment a 44 pt touch area, the gaps between them split (TouchTarget.swift)
                DSTouchTarget("segment-\(seg.label)") { pad in fullSegment(seg, pad) }
            }
        }
        .padding(3)
        .background { Self.track }
        .animation(.easeOut(duration: 0.15), value: selection)
    }

    private func smallSegment(_ seg: Segment, _ pad: DSTouchGrowth) -> some View {
        let isOn = seg.value == selection
        return Button { selection = seg.value } label: {
            Text(seg.label)
                .font(.system(size: 12, weight: isOn ? .semibold : .medium))
                .lineLimit(1)
                .fixedSize()
                .foregroundStyle(isOn ? DS.Color.textPrimary.color : DS.Color.textSecondary.color)
                .padding(.horizontal, 10)
                .frame(minWidth: minSegmentWidth ?? (fingerWide ? Self.fingerWidth : nil))
                .frame(height: 28)
                .background { if isOn { Self.selectedFill } }
                .dsTouchPadding(pad)   // (was a 44 pt tall tap drawn past its frame, which never took one)
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(isOn ? .isSelected : [])
    }

    private func fullSegment(_ seg: Segment, _ pad: DSTouchGrowth) -> some View {
        let isOn = seg.value == selection
        return Button { selection = seg.value } label: {
            Text(seg.label)
                .dsStyle(DS.TypeScale.body)
                .lineLimit(1)                       // never wrap a segment label
                .minimumScaleFactor(0.8)            // shrink to fit before truncating
                .foregroundStyle(isOn ? DS.Color.textPrimary.color
                                      : DS.Color.textPrimary.opacity(0.5).color)
                .frame(maxWidth: .infinity)
                .padding(.vertical, DS.Space.sm)
                .background { if isOn { Self.selectedFill } }
                .dsTouchPadding(pad)
        }
        .buttonStyle(.plain)
    }
}

private enum PreviewProcess: Hashable { case fdm, sla }

#Preview("SegmentedGlass") {
    struct Demo: View {
        @State private var process: PreviewProcess = .fdm
        @State private var unit = "kg"
        var body: some View {
            ZStack {
                DS.Color.background.color.ignoresSafeArea()
                VStack(spacing: DS.Space.xl2) {
                    SegmentedGlass([.init(.fdm, "Filament (FDM)"), .init(.sla, "Resin (SLA)")],
                                   selection: $process)
                        .frame(width: 420)
                    SegmentedGlass([.init("kg", "kg"), .init("lbs", "lbs")], selection: $unit)
                        .frame(width: 140)
                }
                .padding(DS.Space.page)
            }
        }
    }
    return Demo()
}
