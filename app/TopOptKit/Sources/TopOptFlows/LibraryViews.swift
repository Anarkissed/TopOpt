// LibraryViews.swift — the Library screens (approved Library mockup 2026-10-25, screens 1-3, 9, 10):
// Library home → Project folder → Part folder with version cards; the first-launch sheet; Storage.
//
// ★ HIS RULE FOR EVERY SCREEN (10-25): "Limit the wording and technical data as much as possible; but
// keep it accessible for engineers who want it." Cards show weight, strength and stars; the rest sits
// behind Details (Quick look, Compare).
//
// ★ TODAY'S HOME STAYS where the Library can't take over: before he taps Group, and when library.json
// can't be read. #362's hooks on it (H46, H51) therefore keep working there, and their behaviour carries
// over here (reviewer ruling 2026-10-25 22:36 (2)):
//   H46 → a part card's line is `FlexibleHomeCard.meta(recent)` first, today's text otherwise;
//   H51 → a version's ⋯ "New draft from vN" is `model.duplicateProject(id:)` (H52), unchanged.

import SwiftUI
import TopOptDesign
import TopOptKit

// MARK: - routing

/// ★ His iPad notes 11-22: `details` is a version's full Details page.
enum LibraryRoute: Equatable { case home, project(UUID), unfiled, part(UUID), storage, details(UUID) }

/// What Compare opens on. ★ His iPad notes 11-22: `new` is Compare new (the former pick against the results never compared).
struct LibraryCompareRequest: Equatable, Identifiable {
    enum Scope: Equatable { case all, version(UUID), new }
    let part: UUID
    var scope: Scope
    var id: String { "\(part)-\(scope)" }
}

public struct LibraryRootView: View {
    @ObservedObject var model: AppModel
    @ObservedObject var library: LibraryModel
    /// ★ B1 (note 8): the route lives on the Library model (it outlives the workspace); this is its door.
    private var route: LibraryRoute {
        get { library.route }
        nonmutating set { library.route = newValue }
    }
    @State private var grouping = false
    @State private var quickLook: UUID?
    @State private var quickLookResult: Int?   // B5: the result a tile opened it on (nil = the version's shown one)
    @State private var compare: LibraryCompareRequest?
    @ObservedObject private var appSettings = AppSettings.shared   // ★ B5 (Q12): the accent the app wears

    public init(model: AppModel) {
        self.model = model
        self.library = model.library
    }

    public var body: some View {
        ZStack {
            switch library.mode {
            case .library:
                screen
            case .flat:
                HomeView(model: model)
                    .overlay(alignment: .bottom) {
                        LibraryBanner(icon: "square.stack", text: "Sort your copies into parts and versions",
                                      button: "Review") { grouping = true }
                    }
            case let .unreadable(why):
                HomeView(model: model)
                    .overlay(alignment: .bottom) {
                        LibraryBanner(icon: "exclamationmark.triangle.fill", text: "The Library can’t be read (\(why)). Your projects are listed as before.",
                                      button: nil) {}
                    }
            }
            if grouping {
                FirstLaunchGroupingView(library: library, close: { grouping = false })
                    .transition(.opacity).zIndex(2)
            }
            if let folder = quickLook, library.mode == .library {
                LibraryQuickLookView(model: model, library: library, folder: folder,
                                     close: { quickLook = nil; quickLookResult = nil },
                                     compare: { req in quickLook = nil; quickLookResult = nil; compare = req },
                                     shown: quickLookResult)
                    .transition(.opacity).zIndex(3)
            }
            if let req = compare, library.mode == .library {
                // ★ L3: a Compare that ends goes back to the part page, saying what it decided
                LibraryCompareView(library: library, request: req, close: { compare = nil },
                                   finished: { compare = nil; model.toast = $0 })
                    .transition(.opacity).zIndex(4)
            }
        }
        // ★ B5 (Q12, Accent (a)): Settings closed on a new accent — the Library redraws whole in it (its route lives on the
        // Library model, so nothing he had open is lost)
        .id(appSettings.appliedAccent)
        // ★ his iPad notes 11-05 (L2): a flag a tap took off — "Rejected removed · Undo", over Quick look too, for 6 s
        .overlay(alignment: .bottom) {
            if let u = library.flagUndo {
                HStack(spacing: DS.Space.s) {
                    Text(u.text).dsStyle(DS.TypeScale.bodyStrong).foregroundStyle(DS.Color.textPrimary.color).lineLimit(1)
                    Button { library.undoFlagRemoval() } label: {
                        Text("Undo").font(DS.TypeScale.bodyStrong.font).foregroundStyle(DS.Color.accent.color)
                            .padding(.horizontal, DS.Space.ml).frame(minWidth: DSParts.target, minHeight: DSParts.target)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .background(DSParts.publish("libraryFlagUndo"))
                    .accessibilityIdentifier("libraryFlagUndo")
                }
                .padding(.leading, DS.Space.l).padding(.trailing, DS.Space.xs)
                .liquidGlassCapsule()
                .padding(.bottom, DS.Space.xl3)
                .transition(.move(edge: .bottom).combined(with: .opacity))
                .task(id: u) {
                    try? await Task.sleep(nanoseconds: 6_000_000_000)
                    if library.flagUndo == u { library.flagUndo = nil }
                }
            }
        }
        .background(DS.Color.background.color.ignoresSafeArea())
        .foregroundStyle(DS.Color.textPrimary.color)
        .onAppear {
            library.refresh()
            library.loadSummaries()
            library.drawMissingOriginals()   // ★ B1 (note 10): the original model's picture for a part never optimized
        }
    }

    @ViewBuilder private var screen: some View {
        switch route {
        case .home:
            LibraryHomeView(model: model, library: library, go: { route = $0 }, quickLook: { quickLook = $0 },
                            ungroup: { route = .home; library.ungroup() })
        case let .project(id):
            if let p = library.project(id) {
                ProjectFolderView(model: model, library: library, project: p, parts: library.parts(in: p),
                                  back: { route = .home }, open: { route = .part($0) })
            } else { LibraryHomeView(model: model, library: library, go: { route = $0 }, quickLook: { quickLook = $0 },
                                     ungroup: { library.ungroup() }) }
        case .unfiled:
            ProjectFolderView(model: model, library: library, project: nil, parts: library.index.unfiledParts,
                              back: { route = .home }, open: { route = .part($0) })
        case let .part(id):
            if let part = library.part(id) {
                PartFolderView(model: model, library: library, part: part,
                               back: { route = library.projectOf(part: id).map { .project($0.id) } ?? .unfiled },
                               quickLook: { quickLook = $0; quickLookResult = $1 }, compare: { compare = $0 })
            } else { LibraryHomeView(model: model, library: library, go: { route = $0 }, quickLook: { quickLook = $0 },
                                     ungroup: { library.ungroup() }) }
        case .storage:
            LibraryStorageView(library: library, back: { route = .home })
        case let .details(folder):
            // ★ his iPad notes 11-22: a version's full Details page; back is its part's page
            LibraryVersionDetailsView(model: model, library: library, folder: folder,
                                      back: { route = library.index.part(containing: folder).map { .part($0.id) } ?? .home })
        }
    }
}

// MARK: - small shared pieces

/// The slim note over today's Home (before Group, or when the index can't be read).
struct LibraryBanner: View {
    let icon: String
    let text: String
    let button: String?
    let action: () -> Void
    var body: some View {
        HStack(spacing: DS.Space.ml) {
            Image(systemName: icon).foregroundStyle(DS.Color.accentCyan.color)
            Text(text).dsStyle(DS.TypeScale.bodyStrong).lineLimit(2)
            if let button {
                Button(button, action: action)
                    .buttonStyle(.plain).font(DS.TypeScale.bodyStrong.font).foregroundStyle(.white)
                    .padding(.horizontal, DS.Space.l).frame(height: 36)
                    .background(Capsule().fill(DS.Color.accent.color))
                    .accessibilityIdentifier("library-banner-\(button.lowercased())")
            }
        }
        .padding(.horizontal, DS.Space.xl).padding(.vertical, DS.Space.sm)
        .liquidGlassCapsule()
        .padding(.bottom, DS.Space.xl4)
    }
}

/// The back pill ("‹ Squish Mechanism").
struct LibraryBackPill: View {
    let title: String
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            HStack(spacing: DS.Space.xs) {
                Image(systemName: "chevron.left").font(.system(size: 15, weight: .semibold))
                Text(title).dsStyle(DS.TypeScale.bodyStrong).lineLimit(1)
            }
            .padding(.leading, DS.Space.m).padding(.trailing, DS.Space.l).frame(height: 44)
            .liquidGlassCapsule()
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("library-back")
    }
}

/// Five stars; tap the left half of a star for a half. The same value again clears it.
struct LibraryStars: View {
    let value: Double
    var size: CGFloat = 18
    let set: ((Double) -> Void)?
    var body: some View {
        let row = HStack(spacing: 0) {
            ForEach(0..<5, id: \.self) { _ in Image(systemName: "star").font(.system(size: size * 0.82, weight: .semibold)).frame(width: size, height: size) }
        }
        ZStack(alignment: .leading) {
            row.foregroundStyle(DS.Color.textPrimary.opacity(0.32).color)
            HStack(spacing: 0) {
                ForEach(0..<5, id: \.self) { _ in Image(systemName: "star.fill").font(.system(size: size * 0.82, weight: .semibold)).frame(width: size, height: size) }
            }
            .foregroundStyle(LibraryStyle.star)
            .mask(alignment: .leading) { Rectangle().frame(width: size * 5 * value / 5) }
        }
        .frame(width: size * 5, height: size)
        .contentShape(Rectangle())
        .gesture(DragGesture(minimumDistance: 0).onEnded { g in
            guard let set else { return }
            set(max(0.5, min(5, (g.location.x / size * 2).rounded(.up) / 2)))
        })
        .allowsHitTesting(set != nil)
        .accessibilityElement()
        .accessibilityLabel("\(value.formatted()) of 5 stars")
        .accessibilityAdjustableAction { dir in
            guard let set else { return }
            set(dir == .increment ? min(5, value + 0.5) : max(0.5, value - 0.5))
        }
    }
}

enum LibraryStyle {
    static let star = Color(.sRGB, red: 1, green: 0.84, blue: 0.04, opacity: 1)
    static let cardFill = DS.Color.textPrimary.opacity(0.045).color
    static let cardStroke = DS.Color.textPrimary.opacity(0.09).color

    /// "120 g" / "89.0 g".
    static func grams(_ g: Double) -> String { g < 100 ? String(format: "%.1f g", g) : String(format: "%.0f g", g) }
    /// The Results screen's basis: the printed fraction of the part as drawn.
    static func percent(_ f: Double) -> String { "\(Int((f * 100).rounded())) %" }
    /// "6.5×".
    static func margin(_ m: Double) -> String { String(format: "%.1f×", m) }
    /// ★ notes30 (362's review): a result's margin as its card says it — the words when its check refused to judge the load
    /// (a load on bare vines: no valid margin), else "6.5×".
    static func margin(_ s: ResultSummary) -> String { s.marginWords ?? margin(s.worstCaseMargin) }
    /// Its verdict's mark: the words' warning (no valid margin), else a tick or a cross.
    static func verdictSymbol(_ s: ResultSummary) -> (name: String, color: RGBA, label: String) {
        if let w = s.marginWords { return ("exclamationmark.triangle.fill", DS.Color.warning, w) }
        return s.accepted ? ("checkmark.circle.fill", DS.Color.okGreen, "Strong enough") : ("xmark.circle.fill", DS.Color.danger, "Not strong enough")
    }
    /// ★ His Q1: a result tile's name, "v2b · +10 %" (the name alone when its results don't say).
    static func resultTitle(number: String, result: Int, word: String?) -> String {
        "v\(number)\(ResultMark.letter(result))" + (word.map { " · " + $0 } ?? "")
    }

    /// Topology / Lattice / Flexible, from the version's own settings.
    static func stage(_ s: ProjectSnapshot?) -> (String, RGBA) {
        if s?.lattice?.flexible != nil { return ("Flexible", DS.Color.okGreen) }
        if s?.lattice?.enabled == true { return ("Lattice", RGBA(hex: 0x7C6FD6)) }
        return ("Topology", DS.Color.accent)
    }
}

/// A card's surface: the app's recent-card look (HomeView), shared by every Library card.
struct LibraryCardSurface: ViewModifier {
    var dashed = false
    func body(content: Content) -> some View {
        content
            .background {
                RoundedRectangle(cornerRadius: DS.Radius.card, style: .continuous)
                    .fill(dashed ? DS.Color.accentCyan.opacity(0.04).color : LibraryStyle.cardFill)
            }
            .overlay {
                RoundedRectangle(cornerRadius: DS.Radius.card, style: .continuous)
                    .strokeBorder(dashed ? DS.Color.accentCyan.opacity(0.45).color : LibraryStyle.cardStroke,
                                  style: StrokeStyle(lineWidth: dashed ? 1.5 : 1, dash: dashed ? [7, 6] : []))
            }
            .clipShape(RoundedRectangle(cornerRadius: DS.Radius.card, style: .continuous))
    }
}

/// A result's picture: its rendered mesh, or a quiet placeholder until it is ready.
struct LibraryPicture: View {
    let image: CGImage?
    var dim = false
    var drawnKey: String? = nil   // B1: publishes its frame while a picture is drawn (hosted tests)
    var body: some View {
        ZStack {
            Rectangle().fill(RadialGradient(colors: [Color(.sRGB, red: 0.39, green: 0.51, blue: 0.75, opacity: 0.16), .clear],
                                            center: .center, startRadius: 4, endRadius: 220))
            Rectangle().fill(Color(.sRGB, red: 0.043, green: 0.051, blue: 0.071, opacity: 1)).opacity(0.6)
            if let image {
                Image(decorative: image, scale: 1).resizable().aspectRatio(contentMode: .fit)
                    .padding(DS.Space.s).opacity(dim ? 0.32 : 1)
                    .background { if let drawnKey { CornerPairStyle.publish(drawnKey) } }
            } else {
                Image(systemName: "cube").font(.system(size: 34, weight: .light))
                    .foregroundStyle(DS.Color.textPrimary.opacity(0.22).color)
            }
        }
        .clipped()
    }
}

struct LibraryStageChip: View {
    let snapshot: ProjectSnapshot?
    var body: some View {
        let (word, tint) = LibraryStyle.stage(snapshot)
        HStack(spacing: DS.Space.xs) {
            Circle().fill(tint.color).frame(width: 8, height: 8)
            Text(word).dsStyle(DS.TypeScale.footnote).fontWeight(.semibold)
        }
        .foregroundStyle(DS.Color.textSecondary.color)
        .padding(.horizontal, DS.Space.sm).frame(height: 26)
        .background(Capsule().fill(Color.black.opacity(0.55)))
        .overlay(Capsule().strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1))
    }
}

/// "120 g  103 %  |  6.5× ✓" — the two numbers a card shows.
struct LibraryNumbers: View {
    let summary: ResultSummary?
    let rejected: Bool
    var big = false
    var body: some View {
        HStack(spacing: DS.Space.s) {
            if let s = summary {
                Text(LibraryStyle.grams(s.massGrams)).font(.system(size: big ? 26 : 17, weight: .bold)).monospacedDigit()
                Text(LibraryStyle.percent(s.achievedVolumeFraction)).dsStyle(DS.TypeScale.caption)
                    .foregroundStyle(DS.Color.textTertiary.color)
                Rectangle().fill(DS.Color.strokeStrong.color).frame(width: 1, height: big ? 26 : 18).padding(.horizontal, DS.Space.xxs)
                // ★ notes30: a load on bare vines — its words in the margin's place, a warning
                Text(LibraryStyle.margin(s)).font(.system(size: s.marginWords == nil ? (big ? 26 : 17) : (big ? 18 : 14), weight: .bold))
                    .monospacedDigit().lineLimit(1).minimumScaleFactor(0.7)
                let mark = LibraryStyle.verdictSymbol(s)
                Image(systemName: mark.name)
                    .foregroundStyle(mark.color.color)
                    .font(.system(size: big ? 20 : 15))
                    .accessibilityLabel(mark.label)
            } else {
                Text("Reading the result…").dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
            }
            if rejected {
                Text("Rejected").dsStyle(DS.TypeScale.footnote).fontWeight(.semibold)
                    .foregroundStyle(DS.Color.danger.color)
                    .padding(.horizontal, DS.Space.s).padding(.vertical, 3)
                    .background(Capsule().fill(DS.Color.danger.opacity(0.14).color))
            }
        }
        .lineLimit(1)
    }
}

/// a b c — which result a card or a quick look shows. A dot marks the suggested one.
struct LibraryResultSwitcher: View {
    let count: Int
    let shown: Int
    let suggested: Int?
    let rejected: Set<Int>
    let pick: (Int) -> Void
    var body: some View {
        HStack(spacing: DS.Space.xxs) {
            ForEach(0..<count, id: \.self) { r in
                Button { pick(r) } label: {
                    Text(ResultMark.letter(r)).font(.system(size: 13, weight: .bold))
                        .strikethrough(rejected.contains(r))
                        // ★ his iPad notes 11-05 (L2): a rejected result's mark is red
                        .foregroundStyle(rejected.contains(r) ? DS.Color.danger.color
                                         : r == shown ? DS.Color.textPrimary.color : DS.Color.textSecondary.color)
                        .frame(width: 32, height: 28)
                        .background(RoundedRectangle(cornerRadius: 8).fill(r == shown ? DS.Color.fillSelected.color : .clear))
                        .overlay(alignment: .topTrailing) {
                            if r == suggested { Circle().fill(DS.Color.accentCyan.color).frame(width: 5, height: 5).padding(3) }
                        }
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Result \(ResultMark.letter(r))\(r == suggested ? ", suggested" : "")")
            }
        }
        .padding(3)
        .background(RoundedRectangle(cornerRadius: 11).fill(Color.black.opacity(0.62)))
        .overlay(RoundedRectangle(cornerRadius: 11).strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1))
    }
}

// MARK: - 1 · Library home

struct LibraryHomeView: View {
    @ObservedObject var model: AppModel
    @ObservedObject var library: LibraryModel
    let go: (LibraryRoute) -> Void
    let quickLook: (UUID) -> Void
    let ungroup: () -> Void
    @State private var confirmUngroup = false
    @State private var newProjectName: String?
    @State private var settingsOpen = false   // ★ B5 (Q12): Library ⋯ › Settings
    @StateObject private var compute = ComputeLocationModel()

    private let columns = [GridItem(.adaptive(minimum: 290), spacing: DS.Space.xl3)]

    /// ★ his iPad notes 11-23 (img 1: "It should recommend my most recent version that I was working on"): the version or
    /// draft he last opened or changed, anywhere — what Continue opens (LibraryContinue). It was the newest DRAFT only.
    private var continueDraft: (part: LibraryPart, v: LibraryVersion)? {
        LibraryContinue.pick(library.index.parts) { library.lastChanged($0) }
    }

    /// The four newest versions with results, anywhere.
    private var latest: [(part: LibraryPart, v: LibraryVersion)] {
        library.index.parts.flatMap { p in p.versions.filter { !library.isDraft($0) }.map { (part: p, v: $0) } }
            .sorted { (library.snapshots[$0.v.folderID]?.savedAt ?? .distantPast) > (library.snapshots[$1.v.folderID]?.savedAt ?? .distantPast) }
            .prefix(4).map { $0 }
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                header
                if let c = continueDraft { continueRow(c.part, c.v).padding(.top, DS.Space.xl3) }
                HStack {
                    Text("Projects").dsStyle(DS.TypeScale.headline)
                    Spacer()
                    Button { newProjectName = "" } label: {
                        Label("New project", systemImage: "folder.badge.plus").font(DS.TypeScale.subhead.font).fontWeight(.semibold)
                            .padding(.horizontal, DS.Space.ml).frame(height: 36)
                            .background(Capsule().fill(DS.Color.fillSubtle.color))
                            .overlay(Capsule().strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1))
                            .frame(minHeight: 44).contentShape(Rectangle())   // ★ B10 (Touch): the same capsule, a 44 pt target
                    }
                    .buttonStyle(.plain).accessibilityIdentifier("library-new-project")
                    .background(DSParts.publish("libraryNewProject"))
                }
                .padding(.top, DS.Space.xl5).padding(.bottom, DS.Space.ml)
                LazyVGrid(columns: columns, spacing: DS.Space.xl3) {
                    LibraryNewTile(title: "New TopOpt", detail: "Import STEP or STL") {
                        library.importTargetProject = nil
                        model.newTopOpt()
                    }
                    ForEach(library.index.projects) { p in
                        LibraryFolderCard(library: library, title: p.name, parts: library.parts(in: p),
                                          running: !model.runningIDs.isDisjoint(with: library.parts(in: p).flatMap { $0.versions.map(\.folderID) }),
                                          unfiled: false) { go(.project(p.id)) }
                            .contextMenu {
                                Button { library.removeProject(p.id) } label: { Label("Remove folder (parts become Unfiled)", systemImage: "folder.badge.minus") }
                            }
                    }
                    if !library.index.unfiledParts.isEmpty {
                        LibraryFolderCard(library: library, title: "Unfiled", parts: library.index.unfiledParts,
                                          running: false, unfiled: true) { go(.unfiled) }
                    }
                    // ★ round 3 ruling (c): never dropped silently — the "Can't open" cards stay
                    ForEach(model.unreadableProjects) { UnreadableProjectCard(entry: $0) }
                }
                if !latest.isEmpty {
                    Text("Latest results").dsStyle(DS.TypeScale.headline).padding(.top, DS.Space.xl5 + 8).padding(.bottom, DS.Space.ml)
                    LazyVGrid(columns: [GridItem(.adaptive(minimum: 290), spacing: DS.Space.l)], spacing: DS.Space.l) {
                        ForEach(latest, id: \.v.folderID) { item in latestCard(item.part, item.v) }
                    }
                }
            }
            .padding(.horizontal, DS.Space.page)
            .padding(.top, 34)
            .padding(.bottom, 60)
        }
        .sheet(isPresented: $settingsOpen, onDismiss: { AppSettings.shared.applyAccent() }) {
            AppSettingsView(settings: AppSettings.shared, projection: ViewProjection.shared, compute: compute,
                            storage: { settingsOpen = false; go(.storage) }, done: { settingsOpen = false })
                .dsTouchSpace()   // his 12-11: a sheet's own touch space (TouchTarget.swift)
        }
        .confirmationDialog("Ungroup the Library?", isPresented: $confirmUngroup, titleVisibility: .visible) {
            Button("Ungroup", role: .destructive, action: ungroup)
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Your projects go back to one list, exactly as before. Folders, version names and stars are removed.")
        }
        .alert("New project", isPresented: Binding(get: { newProjectName != nil }, set: { if !$0 { newProjectName = nil } })) {
            TextField("Name", text: Binding(get: { newProjectName ?? "" }, set: { newProjectName = $0 }))
            Button("Create") { if let n = newProjectName { library.newProject(name: n) }; newProjectName = nil }
            Button("Cancel", role: .cancel) { newProjectName = nil }
        }
    }

    private var header: some View {
        HStack(alignment: .center) {
            HStack(spacing: DS.Space.ml) {
                Image(systemName: "hexagon").font(.system(size: 22, weight: .regular))
                    .frame(width: 40, height: 40)
                    .background(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous).fill(.ultraThinMaterial)
                        .overlay(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous).strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1)))
                VStack(alignment: .leading, spacing: 1) {
                    Text("TopOpt").dsStyle(DS.TypeScale.titleXL)
                    Text("Topology optimization for 3D printing").dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
                }
            }
            Spacer()
            Button { go(.storage) } label: {
                Label("Storage", systemImage: "internaldrive").font(DS.TypeScale.subhead.font).fontWeight(.semibold)
                    .padding(.horizontal, DS.Space.ml).frame(height: 36)
                    .background(Capsule().fill(DS.Color.fillSubtle.color))
                    .overlay(Capsule().strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1))
                    .frame(minHeight: 44).contentShape(Rectangle())   // ★ B10 (Touch): the same capsule, a 44 pt target
            }
            .buttonStyle(.plain).accessibilityIdentifier("library-storage")
            .background(DSParts.publish("libraryStorage"))
            Menu {
                // ★ B5 (app-map §3.1, Q12): ⋯ → Settings · Storage · Ungroup
                Button { settingsOpen = true } label: { Label("Settings", systemImage: "gearshape") }
                Button { go(.storage) } label: { Label("Storage", systemImage: "internaldrive") }
                Button(role: .destructive) { confirmUngroup = true } label: { Label("Ungroup…", systemImage: "rectangle.stack.badge.minus") }
            } label: {
                Image(systemName: "ellipsis").font(.system(size: 16, weight: .semibold))
                    .frame(width: 36, height: 36)
                    .background(Circle().fill(DS.Color.fillSubtle.color))
                    .overlay(Circle().strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1))
                    .frame(width: 44, height: 44).contentShape(Rectangle())   // ★ B10 (Touch): the same circle, a 44 pt target
                    .background(DSParts.publish("libraryMore"))
            }
            .accessibilityIdentifier("library-more")
        }
    }

    private func continueRow(_ part: LibraryPart, _ v: LibraryVersion) -> some View {
        let draft = library.isDraft(v)   // ★ 11-23: a version with results is offered too, as itself
        return Button { openFolder(v.folderID) } label: {
            HStack(spacing: DS.Space.ml) {
                LibraryPicture(image: draft ? parentPicture(part, v)
                                            : library.thumbnails[CompareItem(folder: v.folderID, result: library.shownResult(v))])
                    .frame(width: 72, height: 50)
                    .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                VStack(alignment: .leading, spacing: 2) {
                    Text(LibraryContinue.title(part: part.name, number: v.number, draft: draft)).dsStyle(DS.TypeScale.bodyStrong)
                        .background(DSParts.publish("libraryContinue-v\(v.number)\(draft ? "-draft" : "")"))   // ★ 11-23 (tests)
                    // ★ notes28: a draft's changes worked out now from both folders (they were the ones at filing)
                    let changed = draft ? library.changes(of: v, in: part).count : 0
                    Text(!draft ? library.shortTitle(of: v, in: part)
                         : changed == 0 ? "Not run yet" : "\(changed) change\(changed == 1 ? "" : "s") since v\(v.parentNumber ?? v.number)")
                        .dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
                }
                Spacer()
                Text("Open").dsStyle(DS.TypeScale.bodyStrong).foregroundStyle(.white)
                    .padding(.horizontal, DS.Space.l).frame(height: 36)
                    .background(Capsule().fill(DS.Color.accent.color))
            }
            .padding(.horizontal, DS.Space.m).frame(height: 68)
            .liquidGlass(cornerRadius: 22)
        }
        .buttonStyle(.plain).accessibilityIdentifier("library-continue")
        .background(DSParts.publish("libraryContinue"))   // ★ B10: the sweep checks it at every window
    }

    private func parentPicture(_ part: LibraryPart, _ v: LibraryVersion) -> CGImage? {
        guard let parent = v.parentNumber.flatMap(part.version(number:)) else { return library.originalPicture(part) }   // ★ B1 (note 10)
        return library.thumbnails[CompareItem(folder: parent.folderID, result: library.shownResult(parent))]
    }

    private func latestCard(_ part: LibraryPart, _ v: LibraryVersion) -> some View {
        let r = library.shownResult(v)
        return Button { quickLook(v.folderID) } label: {
            HStack(spacing: DS.Space.m) {
                LibraryPicture(image: library.thumbnails[CompareItem(folder: v.folderID, result: r)])
                    .frame(width: 132, height: 100).clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                VStack(alignment: .leading, spacing: 4) {
                    Text("\(part.name) · v\(v.number)\(ResultMark.letter(r))").dsStyle(DS.TypeScale.bodyStrong).lineLimit(1)
                    if let s = v.summary?[safe: r] {
                        HStack(spacing: DS.Space.xs) {
                            Text(LibraryStyle.grams(s.massGrams)).monospacedDigit()
                            Text(LibraryStyle.margin(s)).monospacedDigit().lineLimit(1)   // ★ notes30: the words on bare vines
                            Image(systemName: LibraryStyle.verdictSymbol(s).name)
                                .foregroundStyle(LibraryStyle.verdictSymbol(s).color.color)
                        }
                        .font(.system(size: 13.5, weight: .semibold))
                    }
                    LibraryStars(value: v.mark(for: r).stars, size: 14, set: nil)
                }
                Spacer(minLength: 0)
            }
            .padding(DS.Space.sm)
            .modifier(LibraryCardSurface())
        }
        .buttonStyle(.plain)
    }

    private func openFolder(_ folder: UUID) {
        if let recent = model.recentProjects.first(where: { $0.id == folder }) { model.open(recent) }
    }
}

/// The dashed "New TopOpt" / "Add part" tile (today's NewTopOptTile look).
struct LibraryNewTile: View {
    let title: String
    let detail: String?
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            VStack(spacing: DS.Space.ml) {
                ZStack {
                    Circle().fill(DS.Color.accent.color).frame(width: 56, height: 56)
                        .dsShadow(DS.Shadow(color: DS.Color.accent.opacity(0.35), radius: 28, y: 8))
                    Image(systemName: "plus").font(.system(size: 22, weight: .bold)).foregroundStyle(.white)
                }
                Text(title).dsStyle(DS.TypeScale.bodyStrong).fontWeight(.semibold)
                if let detail { Text(detail).dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textQuaternary.color) }
            }
            .frame(maxWidth: .infinity).frame(minHeight: 300)
            .background {
                RoundedRectangle(cornerRadius: DS.Radius.card, style: .continuous).fill(DS.Color.textPrimary.opacity(0.03).color)
                    .overlay { RoundedRectangle(cornerRadius: DS.Radius.card, style: .continuous)
                        .strokeBorder(DS.Color.textPrimary.opacity(0.18).color, style: StrokeStyle(lineWidth: 1.5, dash: [7, 6])) }
            }
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("library-new-\(title.lowercased().replacingOccurrences(of: " ", with: "-"))")
    }
}

/// A project folder on the Library home: up to three of its parts' pictures.
struct LibraryFolderCard: View {
    @ObservedObject var library: LibraryModel
    let title: String
    let parts: [LibraryPart]
    let running: Bool
    let unfiled: Bool
    let open: () -> Void
    var body: some View {
        let pics = parts.prefix(3).map { library.partPicture($0) }
        let versions = parts.reduce(0) { $0 + $1.versions.count }
        let toPrint = parts.flatMap(\.versions).filter { $0.marks.contains(where: \.printThis) }.count
        Button(action: open) {
            VStack(spacing: 0) {
                Group {
                    if pics.count >= 3 {
                        HStack(spacing: 2) {
                            LibraryPicture(image: pics[0]).frame(maxWidth: .infinity)
                            VStack(spacing: 2) { LibraryPicture(image: pics[1]); LibraryPicture(image: pics[2]) }.frame(maxWidth: .infinity)
                        }
                    } else if pics.count == 2 {
                        HStack(spacing: 2) { LibraryPicture(image: pics[0]); LibraryPicture(image: pics[1]) }
                    } else {
                        LibraryPicture(image: pics.first ?? nil)
                    }
                }
                .frame(height: 230).frame(maxWidth: .infinity)
                HStack(spacing: DS.Space.sm) {
                    VStack(alignment: .leading, spacing: 2) {
                        Label(title, systemImage: unfiled ? "square.stack" : "folder").font(DS.TypeScale.bodyStrong.font).lineLimit(1)
                        Text("\(parts.count) part\(parts.count == 1 ? "" : "s") · \(versions) version\(versions == 1 ? "" : "s")")
                            .dsStyle(DS.TypeScale.caption2).foregroundStyle(DS.Color.textTertiary.color)
                    }
                    Spacer(minLength: DS.Space.s)
                    if running {
                        HStack(spacing: DS.Space.xs) { ProgressView().controlSize(.mini); Text("Running") }
                            .font(DS.TypeScale.footnote.font).fontWeight(.semibold).foregroundStyle(DS.Color.accent.color)
                            .padding(.vertical, 5).padding(.horizontal, DS.Space.sm)
                            .background(Capsule().fill(DS.Color.accent.opacity(0.14).color))
                    } else if toPrint > 0 {
                        Label("\(toPrint)", systemImage: "printer").font(DS.TypeScale.footnote.font).fontWeight(.semibold)
                            .foregroundStyle(DS.Color.okGreen.color)
                            .padding(.vertical, 5).padding(.horizontal, DS.Space.sm)
                            .background(Capsule().fill(DS.Color.okGreen.opacity(0.14).color))
                    }
                }
                .padding(.horizontal, DS.Space.xl).padding(.vertical, DS.Space.ml)
                .overlay(alignment: .top) { Rectangle().fill(DS.Color.strokeSubtle.color).frame(height: 1) }
            }
            .modifier(LibraryCardSurface())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("library-folder-\(title)")
    }
}

extension LibraryModel {
    /// A part's picture. ★ B1 (note 10) + his "chosen" answer: the part's CHOSEN result (Pick this; Print this is its own
    /// mark); with none chosen, the original model, never a blank.
    func partPicture(_ part: LibraryPart) -> CGImage? {
        if let c = chosen(of: part), let picked = thumbnails[CompareItem(folder: c.folder, result: c.result)] { return picked }
        return originalPicture(part)
    }
}

extension Array {
    subscript(safe i: Int) -> Element? { indices.contains(i) ? self[i] : nil }
}

// MARK: - 2 · Project folder

struct ProjectFolderView: View {
    @ObservedObject var model: AppModel
    @ObservedObject var library: LibraryModel
    let project: LibraryProject?
    let parts: [LibraryPart]
    let back: () -> Void
    let open: (UUID) -> Void
    @State private var renaming: String?
    @State private var renamingPart: (id: UUID, name: String)?
    @State private var deleting: LibraryPart?
    @State private var exportOpen = false   // ★ B5 (note 11): Export chosen versions

    @State private var portrait = false

    /// The note under the grid (mockup #lib-project, word for word). ★ B5 (Q12): the ring is his accent, so it names that.
    static var note: String {
        "A part with nothing picked shows its original model. A picked result gets the \(AppSettings.shared.appliedAccent.name) ring."
    }

    /// mockup .grid: 3 across (2 in portrait), 18 pt apart
    private var columns: [GridItem] { Array(repeating: GridItem(.flexible(), spacing: DS.Space.xl), count: portrait ? 2 : 3) }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                HStack(spacing: DS.Space.ml) {
                    LibraryBackPill(title: "Library", action: back)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(project?.name ?? "Unfiled").dsStyle(DS.TypeScale.titleXL)
                            .background(CornerPairStyle.publish("libraryFolder-\(project?.name ?? "Unfiled")"))   // B1: hosted tests
                            .onTapGesture { if let project { renaming = project.name } }
                        Text("\(parts.count) part\(parts.count == 1 ? "" : "s")").dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
                    }
                    Spacer()
                    if let project {
                        // ★ B5 (note 11, mockup #lib-project): Export the chosen versions, then + Add part in the accent
                        DSGlassButton("Export", systemImage: "square.and.arrow.up", key: "libraryExport") { exportOpen = true }
                        DSGlassButton("Add part", systemImage: "plus", accent: true, key: "libraryAddPart") { addPart(project.id) }
                    }
                }
                LazyVGrid(columns: columns, spacing: DS.Space.xl) {
                    ForEach(parts) { part in
                        LibraryPartCard(model: model, library: library, part: part) { open(part.id) }
                            // app-map: ⋯ per card — Rename · Move to · Delete part (where he sees it; the long press stays)
                            .overlay(alignment: .bottomTrailing) {
                                Menu { partMenu(part) } label: { LibraryDots() }
                                    .menuIndicator(.hidden).menuStyle(.button).buttonStyle(.plain).fixedSize()
                                    .background(DSParts.publish("libraryPart-\(part.name)-menu"))
                                    .accessibilityLabel("\(part.name) menu")
                                    .padding(4)
                            }
                            .contextMenu { partMenu(part) }
                    }
                    if let project { DSAddTile("Add part", key: "libraryAddTile") { addPart(project.id) } }
                }
                .padding(.top, DS.Space.xl)
                Text(Self.note).dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
                    .background(DSParts.publish("libraryProjectNote"))
                    .padding(.top, 14)
            }
            .padding(.horizontal, DS.Space.page).padding(.top, 34).padding(.bottom, 60)
        }
        .background(GeometryReader { g in
            Color.clear.onAppear { portrait = g.size.height > g.size.width }
                .onChange(of: g.size) { portrait = $0.height > $0.width }
        })
        .overlay { if exportOpen, let project { exportSheet(project) } }
        .sheet(isPresented: Binding(get: { !library.exportedFiles.isEmpty }, set: { if !$0 { library.exportedFiles = [] } })) {
            ShareSheet(items: library.exportedFiles)
                .dsTouchSpace()   // his 12-11: a sheet's own touch space (TouchTarget.swift)
        }
        .alert("Rename project", isPresented: Binding(get: { renaming != nil }, set: { if !$0 { renaming = nil } })) {
            TextField("Name", text: Binding(get: { renaming ?? "" }, set: { renaming = $0 }))
            Button("Rename") { if let p = project, let n = renaming { library.rename(project: p.id, to: n) }; renaming = nil }
            Button("Cancel", role: .cancel) { renaming = nil }
        }
        .alert("Rename part", isPresented: Binding(get: { renamingPart != nil }, set: { if !$0 { renamingPart = nil } })) {
            TextField("Name", text: Binding(get: { renamingPart?.name ?? "" }, set: { renamingPart?.name = $0 }))
            Button("Rename") { if let r = renamingPart { library.rename(part: r.id, to: r.name) }; renamingPart = nil }
            Button("Cancel", role: .cancel) { renamingPart = nil }
        }
        .confirmationDialog(deleting.map { "Delete “\($0.name)” and its \($0.versions.count) versions?" } ?? "",
                            isPresented: Binding(get: { deleting != nil }, set: { if !$0 { deleting = nil } }),
                            titleVisibility: .visible) {
            Button("Delete", role: .destructive) {
                if let part = deleting { for v in part.versions { model.deleteProject(id: v.folderID) } }
                deleting = nil
                library.refresh()
            }
            Button("Cancel", role: .cancel) { deleting = nil }
        } message: {
            Text("This permanently removes every version and its results. This can’t be undone.")
        }
    }

    @ViewBuilder private func partMenu(_ part: LibraryPart) -> some View {
        Button { renamingPart = (part.id, part.name) } label: { Label("Rename…", systemImage: "pencil") }
        Menu {
            ForEach(library.index.projects) { p in Button(p.name) { library.move(part: part.id, to: p.id) } }
            Button("Unfiled") { library.move(part: part.id, to: nil) }
        } label: { Label("Move to", systemImage: "folder") }
        Button(role: .destructive) { deleting = part } label: { Label("Delete part…", systemImage: "trash") }
    }

    private func addPart(_ project: UUID) {
        library.importTargetProject = project
        model.newTopOpt()
    }

    /// ★ B5 (note 11, Q10, mockup #lib-project-export): the sheet over the scrim, as RootView presents New part. Export closes
    /// it once the files are written (the share sheet takes them); what went wrong is a toast.
    private func exportSheet(_ project: LibraryProject) -> some View {
        ZStack {
            Rectangle().fill(.ultraThinMaterial).overlay(DS.Color.scrim.color).ignoresSafeArea()
                .onTapGesture { if !library.exporting { exportOpen = false } }
            GlassSheet {
                ChosenExportSheet(library: library, title: project.name, lines: library.exportLines(parts),
                                  close: { exportOpen = false }) { lines, format in
                    library.exportChosen(lines, format: format, title: project.name) { failure in
                        if let failure { model.toast = failure } else { exportOpen = false }
                    }
                }
            }
            .background(DSParts.publish("libraryExportSheet"))
            .background(CornerPairStyle.publish("sheet"))   // ★ B2 (U17): the lane keeps its notifications off the sheet
            .transition(.scale(scale: 0.97).combined(with: .opacity))
        }
    }
}

/// A part card, §4.7's DSPartCard (mockup #lib-project): its picture (B1, note 10: the chosen result, else the original model),
/// its name, "PA12 · not optimized yet" or "PA12 · picked v7b", its version strip (the chosen version in the accent, a Print
/// this mark); a running version's chip over the same picture. ★ Note 11: a chosen result rings the card with its "v7b" tag.
struct LibraryPartCard: View {
    @ObservedObject var model: AppModel
    @ObservedObject var library: LibraryModel
    let part: LibraryPart
    let open: () -> Void

    /// The card's line: the material (a Flexible part names its filament, #362 H46), and "not optimized yet" until a run lands.
    /// ★ A chosen result names itself instead (mockup #lib-project: "PA12 · picked v7b").
    static func line(material: String, optimized: Bool, chosen: String? = nil) -> String {
        if let chosen { return material + " · picked " + chosen }
        return optimized ? material : material + " · not run yet"
    }

    /// The version strip; ★ the chosen result's version in the accent.
    static func chips(_ part: LibraryPart, library: LibraryModel) -> [DSVersionChip] {
        let chosen = library.chosen(of: part)?.folder
        return part.versions.suffix(8).map { v in
            DSVersionChip(id: v.folderID.uuidString, title: library.isDraft(v) ? "v\(v.number) draft" : "v\(v.number)",
                          on: v.folderID == chosen, draft: library.isDraft(v), printed: v.marks.contains(where: \.printThis))
        }
    }

    var body: some View {
        let newest = part.versions.max { $0.number < $1.number }
        let recent = newest.flatMap { n in model.recentProjects.first { $0.id == n.folderID } }
        let running = part.versions.first { model.runningIDs.contains($0.folderID) }
        // #362 H46's behaviour, carried over: a Flexible part names its filament
        let material = recent.flatMap { FlexibleHomeCard.meta($0) } ?? (recent?.materialName ?? "")
        let tag = library.chosenTag(part)   // ★ note 11: the chosen result rings the card, with its "v7b" tag
        DSPartCard(key: "libraryPart-\(part.name)", name: part.name,
                   line: Self.line(material: material, optimized: part.versions.contains { !library.isDraft($0) }, chosen: tag),
                   chosenTag: tag,
                   running: running.map { "v\($0.number)" },
                   versions: Self.chips(part, library: library),
                   open: open) {
            if let image = library.partPicture(part) {
                Image(decorative: image, scale: 1).resizable().aspectRatio(contentMode: .fit).padding(12)
                    .background(CornerPairStyle.publish("libraryPartPicture-\(part.name)"))   // B1: hosted tests
            } else {
                Image(systemName: "cube").font(.system(size: 34, weight: .light))
                    .foregroundStyle(DS.Color.textPrimary.opacity(0.22).color)
            }
        }
    }
}

// MARK: - 3 · Part folder

enum LibraryFilter: String, CaseIterable { case all, top, print, strong }
enum LibrarySort: String, CaseIterable {
    case newest = "Newest", oldest = "Oldest", recent = "Recently saved", rated = "Best rated", lightest = "Lightest", strongest = "Strongest"
}

struct PartFolderView: View {
    @ObservedObject var model: AppModel
    @ObservedObject var library: LibraryModel
    let part: LibraryPart
    let back: () -> Void
    /// Quick look of a version: on one result (a tile's tap), or nil for the result it shows.
    let quickLook: (UUID, Int?) -> Void
    let compare: (LibraryCompareRequest) -> Void
    @State private var filter: LibraryFilter = .all
    @State private var sort: LibrarySort = .newest
    @State private var rejected: LibraryRejectedView = .shown   // ★ his iPad notes 11-05 (L2)
    @State private var renaming: (folder: UUID, name: String)?
    @State private var deleting: LibraryVersion?
    @State private var portrait = false
    @State private var uploading = false   // ★ Upload new version (decision 12): the file picker
    @State private var uploadBelow = false   // ★ decision 12: the top row had no room, so it leads the filter row

    /// ★ His iPad notes 11-05 (L1): "3 versions per row", as the project page (2 in portrait).
    private var columnCount: Int { portrait ? 2 : 3 }

    private func best(_ v: LibraryVersion) -> ResultSummary? { v.summary?[safe: library.shownResult(v)] }

    /// The results a version's card shows: the Rejected chip may hide them, or show only them.
    private func shown(_ v: LibraryVersion) -> [Int] {
        let all = Array((v.summary ?? []).indices)
        switch rejected {
        case .shown: return all
        case .hidden: return all.filter { !v.mark(for: $0).rejected }
        case .only: return all.filter { v.mark(for: $0).rejected }
        }
    }

    /// ★ His iPad notes 11-22 (decision 1): "It should default to the newest at the top - with a whole bottom section for those
    /// that have been rejected." Newest (the default): every card by when it last changed, drafts and running versions mixed
    /// in by that date, a branch no longer pinned under its parent. The other sorts are as they were. `LibraryOrder.sections`
    /// then puts a version whose EVERY result is rejected in the Rejected section at the bottom.
    private var cards: [LibraryVersion] {
        let pending = part.versions.filter { library.isDraft($0) || model.runningIDs.contains($0.folderID) }
        var done = part.versions.filter { !library.isDraft($0) && !model.runningIDs.contains($0.folderID) }
        switch filter {
        case .all: break
        case .top: done = done.filter { $0.marks.contains { $0.stars >= 4 } }
        case .print: done = done.filter { $0.marks.contains(where: \.printThis) }
        case .strong: done = done.filter { $0.summary?.contains(where: LibraryTileWords.strongEnough) == true }   // ★ #362: the tile's rule
        }
        // ★ a version whose every result is hidden goes (one still reading its results stays)
        if rejected != .shown { done = done.filter { v in v.summary == nil ? rejected == .hidden : !shown(v).isEmpty } }
        let shownPending = filter == .all && rejected != .only ? pending : []
        switch sort {
        case .newest: return LibraryOrder.newestFirst(shownPending + done) { library.lastChanged($0) }   // ★ 11-22
        case .oldest: done.sort { $0.number < $1.number }
        case .recent: done.sort { (library.snapshots[$0.folderID]?.savedAt ?? .distantPast) > (library.snapshots[$1.folderID]?.savedAt ?? .distantPast) }
        case .rated: done.sort { ($0.marks.map(\.stars).max() ?? 0, $0.number) > ($1.marks.map(\.stars).max() ?? 0, $1.number) }
        case .lightest: done.sort { (best($0)?.massGrams ?? .infinity) < (best($1)?.massGrams ?? .infinity) }
        // ★ notes30: a result with no valid margin (a load on bare vines) sorts with the unknown
        case .strongest: done.sort { (best($0).flatMap { $0.marginWords == nil ? $0.worstCaseMargin : nil } ?? -1)
                                     > (best($1).flatMap { $0.marginWords == nil ? $0.worstCaseMargin : nil } ?? -1) }
        }
        return shownPending.sorted { VersionNumber.newestFirst($0.number, $1.number) } + done
    }

    /// The cards in rows of `columnCount`, for the grid (cards in a row share the tallest one's height).
    private func rows(_ cards: [LibraryVersion]) -> [[LibraryVersion]] {
        stride(from: 0, to: cards.count, by: columnCount).map { Array(cards[$0 ..< min($0 + columnCount, cards.count)]) }
    }

    /// ★ His iPad notes 11-05 (L1): a card per version, a third of the width (half in portrait). "As tall as required": each row
    /// takes its tallest card's height.
    private func grid(_ cards: [LibraryVersion]) -> some View {
        Grid(alignment: .topLeading, horizontalSpacing: DS.Space.xl, verticalSpacing: DS.Space.xl) {
            ForEach(rows(cards), id: \.first!.folderID) { row in
                GridRow {
                    ForEach(row, id: \.folderID) { v in
                        LibraryVersionCard(model: model, library: library, part: part, version: v, results: shown(v),
                                           quickLook: { quickLook(v.folderID, $0) },
                                           compareResults: { compare(LibraryCompareRequest(part: part.id, scope: .version(v.folderID))) },
                                           open: { openFolder(v.folderID) },
                                           rename: { renaming = (v.folderID, v.name ?? "") },
                                           delete: { deleting = v },
                                           // ★ his iPad notes 11-22: a picture's or a result name's tap opens it on its results;
                                           // Details (⋯ or a long press); Compare new on the former pick's line
                                           openOn: { LibraryCardOpen.open(model: model, library: library, folder: v.folderID, result: $0) },
                                           details: { library.route = .details(v.folderID) },
                                           compareNew: { compare(LibraryCompareRequest(part: part.id, scope: .new)) })
                            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
                    }
                    ForEach(row.count ..< columnCount, id: \.self) { _ in Color.clear.frame(maxWidth: .infinity, maxHeight: 1) }
                }
            }
        }
    }

    /// ★ his iPad notes 11-23 (img 2: "Open v5 draft" beside the newer v8, v7, v6): the version or draft of this part he last
    /// opened or changed (LibraryContinue). It was the highest-numbered draft.
    private var openTarget: LibraryVersion? {
        LibraryContinue.pick(in: part) { library.lastChanged($0) }
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                // ★ Upload new version (his ask 2026-11-11, decision 12): beside Compare when the row has room for it with nothing
                // wrapped; else this row is exactly as it was, and the button leads the filter row below as a 44 pt icon
                ViewThatFits(in: .horizontal) {
                    headerRow(upload: offersUpload).preference(key: LibraryUploadBelowKey.self, value: false)
                    headerRow(upload: false).preference(key: LibraryUploadBelowKey.self, value: offersUpload)
                }
                .onPreferenceChange(LibraryUploadBelowKey.self) { uploadBelow = $0 }
                HStack(spacing: DS.Space.sm) {
                    if uploadBelow { uploadIcon }   // ★ decision 12: the top row had no room
                    Spacer()
                    SegmentedGlass([.init(LibraryFilter.all, "All"), .init(.top, "★ 4+"), .init(.print, "Print"), .init(.strong, "Strong enough")],
                                   selection: $filter, small: true)
                    // ★ his iPad notes 11-05 (L2, his answer): "Rejected: Shown ⌄" — Shown │ Hidden │ Only rejected
                    Menu {
                        ForEach(LibraryRejectedView.allCases, id: \.self) { s in
                            Button { rejected = s } label: { if s == rejected { Label(s.rawValue, systemImage: "checkmark") } else { Text(s.rawValue) } }
                        }
                    } label: {
                        HStack(spacing: 6) {
                            Text("Rejected: \(rejected.short)")
                            Image(systemName: "chevron.down").font(.system(size: 9, weight: .bold))
                        }
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(DS.Color.textSecondary.color)
                        .padding(.horizontal, 10).frame(height: 28)
                        .background(Capsule().fill(DS.Color.fillSubtle.color))
                        .overlay(Capsule().strokeBorder(DS.Color.strokeSubtle.color, lineWidth: 1))
                        .frame(minHeight: DSParts.target).contentShape(Rectangle())
                    }
                    .menuIndicator(.hidden).menuStyle(.button).buttonStyle(.plain).fixedSize()
                    .background(DSParts.publish("library-rejected-filter"))
                    .accessibilityIdentifier("library-rejected-filter")
                    Menu {
                        ForEach(LibrarySort.allCases, id: \.self) { s in
                            Button { sort = s } label: { if s == sort { Label(s.rawValue, systemImage: "checkmark") } else { Text(s.rawValue) } }
                        }
                    } label: {
                        Label(sort.rawValue, systemImage: "arrow.up.arrow.down").font(.system(size: 12, weight: .semibold))
                            .foregroundStyle(DS.Color.textSecondary.color)
                            .padding(.horizontal, 10).frame(height: 28)
                            .background(Capsule().fill(DS.Color.fillSubtle.color))
                            .overlay(Capsule().strokeBorder(DS.Color.strokeSubtle.color, lineWidth: 1))
                            .frame(minHeight: DSParts.target).contentShape(Rectangle())
                    }
                    .menuIndicator(.hidden).menuStyle(.button).buttonStyle(.plain).fixedSize()
                    .background(DSParts.publish("library-sort"))
                    .accessibilityIdentifier("library-sort")
                }
                .padding(.top, DS.Space.s).padding(.bottom, DS.Space.xs)
                // ★ His iPad notes 11-22 (decision 1): newest at the top; the versions he rejected whole in a bottom section
                let split = LibraryOrder.sections(cards)
                grid(split.top)
                    .padding(.top, DS.Space.ml)
                if !split.rejected.isEmpty {
                    Text("Rejected").dsStyle(DS.TypeScale.headline)
                        .background(DSParts.publish("library-rejected-section"))
                        .padding(.top, DS.Space.xl3).padding(.bottom, DS.Space.ml)
                    grid(split.rejected)
                }
                if cards.isEmpty {
                    Text("Nothing here yet.").dsStyle(DS.TypeScale.body).foregroundStyle(DS.Color.textTertiary.color).padding(.top, DS.Space.xl)
                }
            }
            .padding(.horizontal, DS.Space.page).padding(.top, 34).padding(.bottom, 60)
        }
        .background(GeometryReader { g in
            Color.clear.onAppear { portrait = g.size.height > g.size.width }
                .onChange(of: g.size) { portrait = $0.height > $0.width }
        })
        .alert("Name this version", isPresented: Binding(get: { renaming != nil }, set: { if !$0 { renaming = nil } })) {
            TextField("Automatic", text: Binding(get: { renaming?.name ?? "" }, set: { renaming?.name = $0 }))
            Button("Save") { if let r = renaming { library.rename(version: r.folder, to: r.name) }; renaming = nil }
            Button("Cancel", role: .cancel) { renaming = nil }
        } message: { Text("Leave it empty for the automatic name.") }
        .confirmationDialog(deleting.map { "Delete v\($0.number)?" } ?? "",
                            isPresented: Binding(get: { deleting != nil }, set: { if !$0 { deleting = nil } }),
                            titleVisibility: .visible) {
            Button("Delete", role: .destructive) {
                if let v = deleting { model.deleteProject(id: v.folderID) }
                deleting = nil
                library.refresh()
            }
            Button("Cancel", role: .cancel) { deleting = nil }
        } message: { Text("This permanently removes this version and its results. This can’t be undone.") }
        // ★ Upload new version (his ask 2026-11-11, decision 12): New part's own file types
        .fileImporter(isPresented: $uploading, allowedContentTypes: NewModelVersion.allowedTypes,
                      allowsMultipleSelection: false) { pickedUpload($0) }
    }

    /// The part page's top row: back, the part's name and count, and its buttons. `upload`: Upload new version beside
    /// Compare (decision 12).
    @ViewBuilder private func headerRow(upload: Bool) -> some View {
        HStack(spacing: DS.Space.ml) {
            LibraryBackPill(title: library.projectOf(part: part.id)?.name ?? "Unfiled", action: back)
                .layoutPriority(1)   // B5: at 11P the back target stays whole; the count line gives way first
            VStack(alignment: .leading, spacing: 2) {
                Text(part.name).dsStyle(DS.TypeScale.titleXL)
                let done = part.versions.filter { !library.isDraft($0) }.count, drafts = part.versions.count - done
                Text("\(library.snapshots[part.versions.first?.folderID ?? UUID()]?.material ?? "") · \(done) version\(done == 1 ? "" : "s")\(drafts > 0 ? " + \(drafts) draft\(drafts == 1 ? "" : "s")" : "")")
                    .dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
            }
            Spacer()
            // ★ Upload new version (his ask 2026-11-11, decision 12): the part's next version from a new model file,
            // beside Compare in the same glass; Topology parts first (his 4th answer)
            if upload {
                DSGlassButton("Upload new version", systemImage: "tray.and.arrow.down", key: "library-upload") { uploading = true }
            }
            // ★ B5 (mockup #lib-part): [Compare] [Open v8 draft] [⌄], §4's glass and accent buttons
            DSGlassButton("Compare", systemImage: "rectangle.split.2x1", key: "library-compare") {
                compare(LibraryCompareRequest(part: part.id, scope: .all))
            }
            if let t = openTarget {
                DSGlassButton(LibraryContinue.openTitle(number: t.number, draft: library.isDraft(t)), accent: true,
                              key: "library-open") { openFolder(t.folderID) }
                    .background(DSParts.publish("library-open-v\(t.number)"))   // ★ 11-23: which one it opens (tests)
                // his decision 6: the ⌄ lists the drafts (newest first), then every version
                Menu {
                    let drafts = library.drafts(of: part)
                    if !drafts.isEmpty {
                        Section("Drafts") {
                            ForEach(drafts, id: \.folderID) { d in Button(library.shortTitle(of: d, in: part)) { openFolder(d.folderID) } }
                        }
                    }
                    Section("Versions") {
                        ForEach(part.versions.filter { !library.isDraft($0) }.sorted { $0.number > $1.number }, id: \.folderID) { d in
                            Button(library.shortTitle(of: d, in: part)) { openFolder(d.folderID) }
                        }
                    }
                } label: {
                    Image(systemName: "chevron.down").font(.system(size: 15, weight: .bold)).foregroundStyle(DS.Color.textPrimary.color)
                        .frame(width: DSParts.glassHeight, height: DSParts.glassHeight)
                        .background(Circle().fill(DS.Surface.bar.color))
                        .overlay(Circle().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
                        .contentShape(Circle())
                }
                .menuIndicator(.hidden).menuStyle(.button).buttonStyle(.plain).fixedSize()
                .background(DSParts.publish("library-open-menu"))
                .accessibilityLabel("Open another version")
                .accessibilityIdentifier("library-open-menu")
            }
        }
    }

    /// ★ Upload new version (decision 12): offered on this part (Topology parts first, his 4th answer).
    private var offersUpload: Bool { NewModelVersion.offered(newest.flatMap { library.snapshots[$0.folderID] }) }

    /// ★ Upload new version (decision 12) where the top row has no room: a 44 pt icon in the ⌄'s glass, leading the filter row.
    private var uploadIcon: some View {
        Button { uploading = true } label: {
            Image(systemName: "tray.and.arrow.down").font(.system(size: 15, weight: .bold)).foregroundStyle(DS.Color.textPrimary.color)
                .frame(width: DSParts.glassHeight, height: DSParts.glassHeight)
                .background(Circle().fill(DS.Surface.bar.color))
                .overlay(Circle().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
                .frame(minWidth: DSParts.target, minHeight: DSParts.target)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain).fixedSize()
        .background(DSParts.publish("library-upload"))
        .accessibilityLabel("Upload new version")
        .accessibilityIdentifier("library-upload")
    }

    private func openFolder(_ folder: UUID) {
        if let recent = model.recentProjects.first(where: { $0.id == folder }) { model.open(recent) }
    }

    /// ★ Upload new version (decision 12): the version a new model starts from — the newest on the main line.
    private var newest: LibraryVersion? { part.newestMainLine ?? part.versions.max { $0.number < $1.number } }

    /// ★ Upload new version (decision 12): the picked file, copied where the core can read it again, goes in as New part's do.
    private func pickedUpload(_ result: Result<[URL], Error>) {
        switch result {
        case .failure(let error):
            model.toast = "Couldn\u{2019}t open file: \(error.localizedDescription)"
        case .success(let urls):
            guard let url = urls.first else { return }
            do {
                let copy = try NewModelVersion.copyPicked(url)
                model.uploadNewVersion(part: part.id, path: copy.path, displayName: url.lastPathComponent)
            } catch {
                model.toast = "Couldn\u{2019}t read \(url.lastPathComponent): \(error.localizedDescription)"
            }
        }
    }
}

/// ★ Upload new version (decision 12): true when the part page's top row had no room for it (it leads the filter row).
struct LibraryUploadBelowKey: PreferenceKey {
    static var defaultValue = false
    static func reduce(value: inout Bool, nextValue: () -> Bool) { value = value || nextValue() }
}

/// ★ His iPad notes 11-05 (ledger L1/L2): which rejected results the part page shows (his answer: a chip beside Newest).
enum LibraryRejectedView: String, CaseIterable {
    case shown = "Shown", hidden = "Hidden", only = "Only rejected"
    /// The chip's word: "Rejected: Shown".
    var short: String { self == .only ? "Only" : rawValue }
}

extension LibraryFlag {
    /// ★ His note: Rejected is RED; Print this keeps its green; In consideration is amber (L3; U5: amber = look at this).
    var colour: RGBA {
        switch self {
        case .printThis: return DS.Color.okGreen
        case .rejected: return DS.Color.danger
        case .considering: return DS.Color.warning
        }
    }
    var glyph: String? { self == .printThis ? "printer" : nil }
}

/// A result's flag on its line: "Rejected ✕", "Print ✕". ★ His answer (L2): a tap takes it off, Undo in the toast; 44 pt.
/// ★ His iPad notes 11-22 (decision 3): "Picked" wears the same × (`picked`); its tap un-picks.
struct LibraryFlagChip: View {
    let title: String
    let colour: RGBA
    let glyph: String?
    let key: String
    let remove: () -> Void

    init(title: String, colour: RGBA, glyph: String? = nil, key: String, remove: @escaping () -> Void) {
        self.title = title; self.colour = colour; self.glyph = glyph; self.key = key; self.remove = remove
    }

    init(flag: LibraryFlag, key: String, remove: @escaping () -> Void) {
        self.init(title: flag.title, colour: flag.colour, glyph: flag.glyph, key: key, remove: remove)
    }

    /// ★ 11-22: "Picked ×", in the accent the Picked tag always wore; its tap un-picks.
    static func picked(key: String, unpick: @escaping () -> Void) -> LibraryFlagChip {
        LibraryFlagChip(title: pickedTitle, colour: DS.Color.accent, key: key, remove: unpick)
    }
    static let pickedTitle = "Picked"

    var body: some View {
        Button(action: remove) {
            HStack(spacing: 4) {
                if let g = glyph { Image(systemName: g).font(.system(size: 10, weight: .semibold)) }
                Text(title).font(.system(size: 11.5, weight: .semibold)).lineLimit(1).fixedSize()
                Image(systemName: "xmark").font(.system(size: 8.5, weight: .bold))
            }
            .foregroundStyle(colour.color)
            .padding(.horizontal, 8).frame(height: 24)
            .background(Capsule().fill(colour.opacity(0.14).color))
            .overlay(Capsule().strokeBorder(colour.opacity(0.5).color, lineWidth: 1))
            .frame(minWidth: DSParts.target, minHeight: DSParts.target).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel("Remove \(title)")
        .background(DSParts.publish(key))
        .accessibilityIdentifier(key)
    }
}

/// One version as a card a third of the page wide (★ his iPad notes 11-05, ledger L1): its results small, side by side, just
/// to show how many; then "v7", Draft / "from v4", the date, ⋯, and its name; then one line per result (his answer "On the
/// card"): "v2b · +10 %  117 g · 8.7×  ★★★  ⋯", with Picked and its flags under it. As tall as it needs (his add): nothing is
/// squeezed. Frames: "library-version-v<n>" (and "-draft", "-from", "-running", "-menu", "-open", "-picture"); each result's
/// small picture "library-mini-v<n><letter>"; its line "library-result-v<n><letter>" (and "-name", "-picked", "-stars", "-menu",
/// "-rejected", "-print", "-compare-new"). ★ His iPad notes 11-22: a picture's or a name's tap opens the version on its results.
struct LibraryVersionCard: View {
    @ObservedObject var model: AppModel
    @ObservedObject var library: LibraryModel
    let part: LibraryPart
    let version: LibraryVersion
    /// The results the page shows (the Rejected chip may hide some).
    let results: [Int]
    /// Quick look (the ⋯'s), on one result or nil for the result the version shows. (★ 11-22: a picture's tap opens it now.)
    let quickLook: (Int?) -> Void
    let compareResults: () -> Void
    let open: () -> Void
    let rename: () -> Void
    let delete: () -> Void
    /// ★ His iPad notes 11-22 (decision 4): open this version in the workspace on its results — on one result (a small
    /// picture's or a result name's tap), or nil for the one it shows. A draft or a running version simply opens.
    var openOn: (Int?) -> Void = { _ in }
    /// ★ 11-22: its full Details page (the ⋯'s Details, or a long press's).
    var details: () -> Void = {}
    /// ★ 11-22: Compare new — the former pick against the results never compared (its chip on the former pick's line).
    var compareNew: () -> Void = {}

    /// The small pictures' height: three fit across a card at 13″ (about 125 × 160); one alone reads like a part card's.
    static let pictureHeight: CGFloat = 160

    private var key: String { "library-version-v\(version.number)" }

    var body: some View {
        let v = version
        let running = model.runningIDs.contains(v.folderID)
        let pending = library.isDraft(v) || running
        let shape = RoundedRectangle(cornerRadius: DSCards.versionRadius, style: .continuous)
        VStack(alignment: .leading, spacing: 10) {
            picture(pending: pending)
            HStack(spacing: 8) {
                Text("v\(v.number)").font(.system(size: 15, weight: .bold)).foregroundStyle(DS.Color.textPrimary.color)
                if library.isDraft(v), !running { DSChip(.tag("Draft"), key: key + "-draft") }
                if !v.number.isMainLine, let p = v.parentNumber { DSChip(.tag("from v\(p)"), key: key + "-from") }
                Spacer(minLength: 0)
                if running {
                    // §4.7 running: a spinning chip on the version
                    HStack(spacing: 6) { ProgressView().controlSize(.mini); Text("Running") }
                        .font(.system(size: 12, weight: .semibold)).foregroundStyle(DS.Color.accent.color)
                        .padding(.horizontal, 8).frame(height: 26)
                        .background(Capsule().fill(DS.Color.accent.opacity(0.14).color))
                        .background(DSParts.publish(key + "-running"))
                }
                Text(date).font(.system(size: 11.5)).foregroundStyle(DS.Color.textTertiary.color).lineLimit(1).fixedSize()
                Menu { versionMenu(pending: pending) } label: { LibraryDots() }
                    .menuIndicator(.hidden).menuStyle(.button).buttonStyle(.plain).fixedSize()
                    .background(DSParts.publish(key + "-menu"))
                    .padding(.vertical, -4)
                    .accessibilityLabel("v\(v.number) menu")
                    .accessibilityIdentifier(key + "-menu")
            }
            // ★ notes28: his own words when he typed some, the automatic differences on one line under them
            if let own = ownWords {
                Text(own).font(.system(size: 13, weight: .medium)).foregroundStyle(DS.Color.textPrimary.color).lineLimit(3)
                    .fixedSize(horizontal: false, vertical: true)
                    .said(own)
                    .background(DSParts.publish(key + "-description"))
                Text(line).font(.system(size: 12)).foregroundStyle(DS.Color.textTertiary.color).lineLimit(1)
                    .said(line)
                    .background(DSParts.publish(key + "-differences"))
            } else {
                Text(line).font(.system(size: 12.5)).foregroundStyle(DS.Color.textSecondary.color).lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
                    .said(line)
                    .background(DSParts.publish(key + "-differences"))
            }
            if pending {
                if !running {
                    // a draft's card opens it (the ⋯'s Open, as a button he can see)
                    Button(action: open) {
                        Text("Open v\(v.number) draft").font(.system(size: 13, weight: .semibold)).foregroundStyle(DS.Color.accent.color)
                            .frame(minHeight: DSParts.target).contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .background(DSParts.publish(key + "-open"))
                    .accessibilityIdentifier(key + "-open")
                }
            } else if (v.summary?.count ?? 0) > 0 {
                VStack(alignment: .leading, spacing: 0) { ForEach(results, id: \.self) { resultLine($0) } }
            } else {
                Text("Reading the results…").font(.system(size: 12)).foregroundStyle(DS.Color.textTertiary.color)
            }
        }
        .padding(14)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(shape.fill(DSCards.fill.color))
        .overlay(shape.strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
        .background(DSParts.publish(key))
        .contentShape(shape)
        // ★ his iPad notes 11-23 (img 2: "I had to tap the one I wanted twice ... Most people will tap the image or close to it.
        // When I did that it didn't open."): only the pictures, the result names and "Open v5 draft" were targets; a tap
        // anywhere else on the card (beside or under the picture, its name row, its line) did nothing, so his first tap there
        // was lost. Now a tap anywhere on the card opens it as its picture does; the card's own controls (stars, the ⋯ menus,
        // the flags, the links) are inner targets and keep their own jobs.
        .onTapGesture { openOn(nil) }
        #if os(iOS)
        .contentShape(.contextMenuPreview, shape)   // the long press lifts the card with its own corners
        #endif
        // ★ his iPad notes 11-22 (decision 4): a long press on the card is the ⋯'s menu, Details first
        .contextMenu { versionMenu(pending: pending) }
    }

    /// Its results small, side by side (just how many), the picked one ringed, a rejected one dim. ★ His iPad notes 11-22
    /// (decision 4): "If I tap on an image it should automatically open up" — a tap opens the version on THAT result (it was
    /// Quick look). A draft shows what it came from (★ 11-23: never dim); its tap opens the draft.
    @ViewBuilder private func picture(pending: Bool) -> some View {
        let v = version
        if pending || results.isEmpty {
            Button { openOn(nil) } label: {
                LibraryPicture(image: parentPicture, dim: false)   // ★ his notes 11-23: "should NOT be greyed out": never dim
                    .frame(maxWidth: .infinity).frame(height: Self.pictureHeight)
                    .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                    .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
            }
            .buttonStyle(.plain)
            .accessibilityLabel("Open v\(v.number)")
            .background(DSParts.publish(key + "-picture"))
        } else {
            HStack(spacing: 6) {
                ForEach(results, id: \.self) { r in
                    let picked = library.chosenResult(folder: v.folderID) == r
                    let shape = RoundedRectangle(cornerRadius: 12, style: .continuous)
                    Button { openOn(r) } label: {
                        LibraryPicture(image: library.thumbnails[CompareItem(folder: v.folderID, result: r)], dim: v.mark(for: r).rejected)
                            .frame(maxWidth: .infinity).frame(height: Self.pictureHeight)
                            .clipShape(shape)
                            .overlay(shape.strokeBorder((picked ? DS.Color.accent : DS.Color.strokeSubtle).color, lineWidth: picked ? 2 : 1))
                            .overlay(alignment: .bottomLeading) {
                                Text(ResultMark.letter(r)).font(.system(size: 11, weight: .bold)).foregroundStyle(DS.Color.textPrimary.color)
                                    .padding(.horizontal, 7).frame(height: 20)
                                    .background(Capsule().fill(Color.black.opacity(0.55))).padding(6)
                            }
                            .contentShape(shape)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel("Open v\(v.number)\(ResultMark.letter(r))")
                    .background(DSParts.publish("library-mini-v\(v.number)\(ResultMark.letter(r))"))
                }
            }
        }
    }

    /// A draft's picture: the result of the version it came from, else the original model.
    private var parentPicture: CGImage? {
        guard let parent = version.parentNumber.flatMap(part.version(number:)) else { return library.originalPicture(part) }
        return library.thumbnails[CompareItem(folder: parent.folderID, result: library.shownResult(parent))] ?? library.originalPicture(part)
    }

    /// One result's line: "v2b · +10 %", weight · strength, its stars, its ⋯; under it Picked and its flags (when it has any).
    /// ★ His iPad notes 11-22: a tap on its name opens the version on it (frame "-name"); "Picked ×" un-picks; the former
    /// Compare pick's line offers "Compare new" (frame "-compare-new").
    private func resultLine(_ r: Int) -> some View {
        let v = version
        let k = "library-result-v\(v.number)\(ResultMark.letter(r))"
        let mark = v.mark(for: r)
        let picked = library.chosenResult(folder: v.folderID) == r   // ★ the part's ONE chosen result
        let comparesNew = library.formerPick(of: part) == LibraryChosen(folder: v.folderID, result: r)
            && !library.newResults(of: part).isEmpty
        let s = v.summary?[safe: r]
        return VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 8) {
                Button { openOn(r) } label: {
                    Text(LibraryStyle.resultTitle(number: "\(v.number)", result: r, word: s?.word))   // ★ Q1: "v2b · +10 %"
                        .font(.system(size: 12.5, weight: .bold)).foregroundStyle(DS.Color.textPrimary.color)
                        .lineLimit(1).minimumScaleFactor(0.8)
                        .frame(minWidth: DSParts.target, minHeight: DSParts.target, alignment: .leading)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Open v\(v.number)\(ResultMark.letter(r))")
                .background(DSParts.publish(k + "-name"))
                Text(s.map { "\(LibraryStyle.grams($0.massGrams)) · \(LibraryStyle.margin($0))" } ?? "")   // ★ notes30
                    .font(.system(size: 12)).monospacedDigit().foregroundStyle(DS.Color.textTertiary.color).lineLimit(1).fixedSize()
                Spacer(minLength: 4)
                LibraryStars(value: mark.stars, size: 14) { library.setStars($0, folder: v.folderID, result: r) }
                    .background(DSParts.publish(k + "-stars"))
                Menu { resultMenu(r, mark: mark, picked: picked) } label: { LibraryDots() }
                    .menuIndicator(.hidden).menuStyle(.button).buttonStyle(.plain).fixedSize()
                    .background(DSParts.publish(k + "-menu"))
                    .accessibilityLabel("v\(v.number)\(ResultMark.letter(r)) menu")
                    .accessibilityIdentifier(k + "-menu")
            }
            .frame(minHeight: DSParts.target)
            if picked || mark.rejected || mark.printThis || mark.inConsideration || comparesNew {
                HStack(spacing: 2) {
                    // ★ 11-22 (decision 3): "Picked" has its × like "Rejected ×": a tap un-picks (the part has none chosen)
                    if picked { LibraryFlagChip.picked(key: k + "-picked") { library.unpick(part: part.id) } }
                    // ★ 11-22 (decision 2): a new version's results cleared this Compare pick: compare only them against it
                    if comparesNew { DSChip(.fix(LibraryVersionCard.compareNewTitle), key: k + "-compare-new", action: compareNew) }
                    if mark.printThis {
                        LibraryFlagChip(flag: .printThis, key: k + "-print") { library.removeFlag(.printThis, folder: v.folderID, result: r) }
                    }
                    if mark.rejected {
                        LibraryFlagChip(flag: .rejected, key: k + "-rejected") { library.removeFlag(.rejected, folder: v.folderID, result: r) }
                    }
                    if mark.inConsideration {   // ★ L3: what a Compare ended on its second Tie left undecided
                        LibraryFlagChip(flag: .considering, key: k + "-considering") { library.removeFlag(.considering, folder: v.folderID, result: r) }
                    }
                }
                .frame(minHeight: DSParts.target)
            }
        }
        .background(DSParts.publish(k))
        .accessibilityIdentifier(k)
    }

    /// ★ notes28 (his iPad notes on release 18, img 83: "a guessing game"): what the row says after "v7" — the biggest three
    /// differences from the version it came from, then "+n more", worked out from both folders now
    /// (`LibraryModel.differencesLine`). A draft says where it came from first ("from v7 · …"); a branch's "from v4" is its tag.
    private var line: String { library.differencesLine(of: version, in: part) }

    /// ★ notes28: his own words — the description he typed, else the name he gave it (Rename…); nil: neither.
    private var ownWords: String? { library.description(of: version.folderID) ?? version.name }

    private var date: String {
        library.snapshots[version.folderID].map { $0.savedAt.formatted(.dateTime.month(.abbreviated).day()) } ?? ""
    }

    @ViewBuilder private func resultMenu(_ r: Int, mark: ResultMark, picked: Bool) -> some View {
        let v = version
        if !picked { Button { library.pick(folder: v.folderID, result: r) } label: { Label("Pick this", systemImage: "checkmark.circle") } }
        // ★ his iPad notes 11-05 (L2): a flag taken off here offers Undo too
        Button { library.tapFlag(.printThis, folder: v.folderID, result: r) } label: {
            Label(mark.printThis ? "Not for print" : "Print this", systemImage: "printer")
        }
        Button { library.tapFlag(.rejected, folder: v.folderID, result: r) } label: {
            Label(mark.rejected ? "Not rejected" : "Reject", systemImage: "xmark.circle")
        }
        Button { LibraryExport.start(model: model, library: library, folder: v.folderID, result: r) } label: {
            Label("Export…", systemImage: "square.and.arrow.up")
        }
    }

    /// ★ 11-22: the former Compare pick's chip (≤ 3 words).
    static let compareNewTitle = "Compare new"

    /// app-map's version ⋯: Quick look · Compare its results · Export… · Open v4 · New draft from v4 · Rename · Delete.
    /// ★ His iPad notes 11-22 (decision 4): Details first (its full page); a long press on the card shows this same menu.
    @ViewBuilder private func versionMenu(pending: Bool) -> some View {
        let v = version
        // ★ notes29 (his 11-25: one (i) look app-wide): a menu item that opens Details, not an (i) — its own icon
        Button(action: details) { Label("Details", systemImage: "list.bullet.rectangle") }
        if !pending {
            Button { quickLook(nil) } label: { Label("Quick look", systemImage: "eye") }
            if (v.summary?.count ?? 0) > 1 { Button(action: compareResults) { Label("Compare its results", systemImage: "rectangle.split.2x1") } }
            Button { LibraryExport.start(model: model, library: library, folder: v.folderID, result: library.shownResult(v)) } label: {
                Label("Export…", systemImage: "square.and.arrow.up")
            }
        }
        Button(action: open) { Label("Open v\(v.number)", systemImage: "arrow.up.forward.app") }
        // #362 H51's behaviour, carried over: Duplicate is now "New draft from vN" (H52 unchanged)
        Button {
            let copy = model.duplicateProject(id: v.folderID)
            if let copy { library.noteParent(v.folderID, of: copy.id) }
            library.refresh()
            // ★ notes28 (d): a new draft from a version — his words for either one?
            if let copy { VersionDescriptionEdit.askAfterNewVersion(library: library, made: copy.id, from: v.folderID) }
        } label: { Label("New draft from v\(v.number)", systemImage: "plus.square.on.square") }
        Button(action: rename) { Label("Rename…", systemImage: "pencil") }
        // ★ notes28 (his notes on release 18): his own words for the version, in the centred editor
        Button { VersionDescriptionEdit.open(library: library, folder: v.folderID) } label: {
            Label(VersionDescriptionCopy.edit, systemImage: "text.bubble")
        }
        Button(role: .destructive, action: delete) { Label("Delete v\(v.number)…", systemImage: "trash") }
    }
}

/// The ⋯ (mockup .ib): 36 pt drawn, a 44 pt hit. On a picture it sits on a dark disc.
struct LibraryDots: View {
    var onPicture = false
    var body: some View {
        Image(systemName: "ellipsis").font(.system(size: 15, weight: .semibold))
            .foregroundStyle((onPicture ? DS.Color.textPrimary : DS.Color.textSecondary).color)
            .frame(width: onPicture ? 28 : 36, height: onPicture ? 28 : 36)
            .background { if onPicture { Circle().fill(Color.black.opacity(0.6)) } }
            .frame(width: DSParts.target, height: DSParts.target)
            .contentShape(Rectangle())
    }
}

// MARK: - 9 · First launch

struct FirstLaunchGroupingView: View {
    @ObservedObject var library: LibraryModel
    let close: () -> Void
    @State private var proposal = LibraryIndex()
    @State private var open: UUID?
    @State private var ticked: Set<UUID> = []
    @State private var projectName = ""
    @State private var error: String?

    var body: some View {
        ZStack {
            Color.black.opacity(0.5).ignoresSafeArea()
            VStack(alignment: .leading, spacing: DS.Space.l) {
                VStack(alignment: .leading, spacing: DS.Space.xs) {
                    Text("Your projects, sorted into parts").dsStyle(DS.TypeScale.titleXL)
                    Text("Copies with the same model file become versions of one part. Nothing is moved or deleted.")
                        .dsStyle(DS.TypeScale.callout).foregroundStyle(DS.Color.textSecondary.color)
                }
                HStack(alignment: .top, spacing: DS.Space.xl2) {
                    ScrollView {
                        VStack(spacing: DS.Space.sm) { ForEach(proposal.parts) { partRow($0) } }
                    }
                    VStack(alignment: .leading, spacing: DS.Space.sm) {
                        Text("Put them in a project").dsStyle(DS.TypeScale.bodyStrong)
                        ForEach(proposal.parts) { p in
                            Button { if ticked.contains(p.id) { ticked.remove(p.id) } else { ticked.insert(p.id) } } label: {
                                HStack(spacing: DS.Space.sm) {
                                    Image(systemName: ticked.contains(p.id) ? "checkmark.square.fill" : "square")
                                        .foregroundStyle(ticked.contains(p.id) ? DS.Color.accent.color : DS.Color.textTertiary.color)
                                    Text(p.name).dsStyle(DS.TypeScale.callout)
                                }
                            }
                            .buttonStyle(.plain)
                        }
                        TextField("Project name", text: $projectName)
                            .textFieldStyle(.plain).padding(.horizontal, DS.Space.ml).frame(height: 44)
                            .background(RoundedRectangle(cornerRadius: 14).fill(Color.black.opacity(0.3)))
                            .overlay(RoundedRectangle(cornerRadius: 14).strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1))
                        Spacer()
                        Text("Library ⋯ → Ungroup undoes this.").dsStyle(DS.TypeScale.caption2).foregroundStyle(DS.Color.textTertiary.color)
                    }
                    .padding(DS.Space.ml).frame(width: 320)
                    .background(RoundedRectangle(cornerRadius: 16).fill(Color.black.opacity(0.3)))
                }
                if let error { Text(error).dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.danger.color) }
                HStack {
                    Spacer()
                    Button("Not now") { library.notNow(); close() }
                        .buttonStyle(.plain).font(DS.TypeScale.bodyStrong.font)
                        .padding(.horizontal, DS.Space.l).frame(height: 44)
                        .background(RoundedRectangle(cornerRadius: 14).fill(DS.Color.fillSubtle.color))
                    Button("Group") {
                        do {
                            try library.group(projectName: ticked.isEmpty ? nil : projectName, partIDs: Array(ticked))
                            close()
                        } catch { self.error = "Not grouped: \(error.localizedDescription)" }
                    }
                    .buttonStyle(.plain).font(DS.TypeScale.bodyStrong.font).foregroundStyle(.white)
                    .padding(.horizontal, DS.Space.xl).frame(height: 44)
                    .background(RoundedRectangle(cornerRadius: 14).fill(DS.Color.accent.color))
                    .accessibilityIdentifier("library-group")
                }
            }
            .padding(DS.Space.xl5)
            .frame(maxWidth: 1100, maxHeight: 860)
            .background(RoundedRectangle(cornerRadius: DS.Radius.sheet, style: .continuous).fill(DS.Surface.sheet.color))
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.sheet, style: .continuous).strokeBorder(DS.Color.strokeSheet.color, lineWidth: 1))
            .padding(DS.Space.xl4)
        }
        .onAppear {
            proposal = library.proposal()
            ticked = Set(proposal.parts.filter { $0.versions.count > 1 }.map(\.id))
            open = proposal.parts.first?.id
        }
    }

    private func partRow(_ p: LibraryPart) -> some View {
        VStack(alignment: .leading, spacing: DS.Space.xs) {
            Button { open = open == p.id ? nil : p.id } label: {
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(p.name).dsStyle(DS.TypeScale.bodyStrong)
                        Text("\(p.versions.count) project\(p.versions.count == 1 ? "" : "s") → v1–v\(p.versions.count)")
                            .dsStyle(DS.TypeScale.caption2).foregroundStyle(DS.Color.textTertiary.color)
                    }
                    Spacer()
                    Image(systemName: open == p.id ? "chevron.up" : "chevron.down")
                }
            }
            .buttonStyle(.plain)
            if open == p.id {
                ForEach(p.versions, id: \.folderID) { v in
                    HStack {
                        Text(library.snapshots[v.folderID]?.name ?? "").dsStyle(DS.TypeScale.callout).lineLimit(1)
                        Image(systemName: "arrow.right").foregroundStyle(DS.Color.textTertiary.color)
                        Text("v\(v.number)\(library.snapshots[v.folderID].map(LibraryGrouping.isDraft) == true ? " draft" : "")")
                            .dsStyle(DS.TypeScale.callout).fontWeight(.bold)
                        if let n = v.name { Text("“\(n)”").dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textSecondary.color) }
                        Spacer()
                        Text(library.snapshots[v.folderID]?.savedAt.formatted(.dateTime.month(.abbreviated).day()) ?? "")
                            .dsStyle(DS.TypeScale.caption2).foregroundStyle(DS.Color.textTertiary.color)
                    }
                    .padding(.vertical, 2)
                }
            }
        }
        .padding(DS.Space.ml)
        .modifier(LibraryCardSurface())
    }
}

// MARK: - 10 · Storage

struct LibraryStorageView: View {
    @ObservedObject var library: LibraryModel
    let back: () -> Void
    @State private var confirming = false
    @State private var error: String?

    private func mb(_ b: Int64) -> String { String(format: "%.1f MB", Double(b) / 1_000_000) }

    var body: some View {
        let rows = library.index.parts.flatMap { p in p.versions.filter { !library.isDraft($0) }.map { (part: p, v: $0) } }
        let sizes = Dictionary(rows.map { ($0.v.folderID, library.resultsBytes($0.v.folderID)) }, uniquingKeysWith: { a, _ in a })
        let total = sizes.values.reduce(0, +)
        let trimmable = library.trimmable
        let frees = trimmable.reduce(Int64(0)) { acc, v in
            let n = Int64(max(1, v.summary?.count ?? 1))
            return acc + (sizes[v.folderID] ?? 0) * (n - 1) / n
        }
        ScrollView {
            VStack(alignment: .leading, spacing: DS.Space.l) {
                HStack(spacing: DS.Space.ml) {
                    LibraryBackPill(title: "Library", action: back)
                    VStack(alignment: .leading, spacing: 2) {
                        Text("Storage").dsStyle(DS.TypeScale.titleXL)
                        Text("Results take \(mb(total)) on this iPad").dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
                    }
                    Spacer()
                }
                HStack(alignment: .top, spacing: DS.Space.xl3) {
                    VStack(spacing: 0) {
                        ForEach(library.index.parts) { p in
                            let vs = p.versions.filter { !library.isDraft($0) }
                            if !vs.isEmpty {
                                HStack { Text(p.name).dsStyle(DS.TypeScale.bodyStrong); Spacer() }
                                    .padding(.vertical, DS.Space.s)
                                ForEach(vs, id: \.folderID) { v in
                                    HStack(spacing: DS.Space.ml) {
                                        Text(library.shortTitle(of: v, in: p)).dsStyle(DS.TypeScale.callout).lineLimit(1)
                                        Spacer()
                                        Text(v.trimmed == true ? "picked only" : "a–\(ResultMark.letter(max(0, (v.summary?.count ?? 1) - 1)))")
                                            .dsStyle(DS.TypeScale.caption)
                                            .foregroundStyle(trimmable.contains { $0.folderID == v.folderID } ? DS.Color.warning.color : DS.Color.textSecondary.color)
                                        Text(mb(sizes[v.folderID] ?? 0)).dsStyle(DS.TypeScale.caption).monospacedDigit().frame(width: 80, alignment: .trailing)
                                        if v.trimmed == true || (v.summary?.count ?? 0) <= 1 {
                                            Color.clear.frame(width: 51, height: 31)
                                        } else {
                                            Toggle("Keep all results of v\(v.number)", isOn: Binding(
                                                get: { library.keepsAllResults(v.folderID) },
                                                set: { library.setKeepAll($0, folder: v.folderID) }))
                                                .labelsHidden().tint(DS.Color.okGreen.color)
                                        }
                                    }
                                    .padding(.vertical, 6).padding(.leading, DS.Space.l)
                                    .overlay(alignment: .top) { Rectangle().fill(DS.Color.strokeSubtle.color).frame(height: 1) }
                                }
                            }
                        }
                    }
                    .padding(DS.Space.ml)
                    .background(RoundedRectangle(cornerRadius: 16).fill(Color.black.opacity(0.3)))
                    VStack(alignment: .leading, spacing: DS.Space.ml) {
                        Text("Every version keeps its settings, numbers, stars and picture. Rated ★4+, Print this and the newest 2 keep all their results; older ones can keep just the one you picked.")
                            .dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textSecondary.color)
                        if confirming {
                            Text("Keep only the picked result on \(trimmable.count) version\(trimmable.count == 1 ? "" : "s")?").dsStyle(DS.TypeScale.bodyStrong)
                            Text("Re-run brings the others back.").dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textTertiary.color)
                            HStack {
                                Button("Cancel") { confirming = false }.buttonStyle(.plain)
                                    .padding(.horizontal, DS.Space.ml).frame(height: 36)
                                    .background(RoundedRectangle(cornerRadius: 12).fill(DS.Color.fillSubtle.color))
                                Button("Trim") {
                                    for v in trimmable { do { try library.trim(folder: v.folderID) } catch { self.error = "v\(v.number): \(error.localizedDescription)" } }
                                    confirming = false
                                }
                                .buttonStyle(.plain).foregroundStyle(.white)
                                .padding(.horizontal, DS.Space.ml).frame(height: 36)
                                .background(RoundedRectangle(cornerRadius: 12).fill(DS.Color.danger.color))
                                .accessibilityIdentifier("library-trim-confirm")
                            }
                        } else {
                            Button { confirming = true } label: {
                                Text(trimmable.isEmpty ? "Nothing to trim" : "Trim · free \(mb(frees))").dsStyle(DS.TypeScale.bodyStrong).foregroundStyle(.white)
                                    .frame(maxWidth: .infinity).frame(height: 44)
                                    .background(RoundedRectangle(cornerRadius: 14).fill(DS.Color.accent.color))
                            }
                            .buttonStyle(.plain).disabled(trimmable.isEmpty).opacity(trimmable.isEmpty ? 0.45 : 1)
                            .accessibilityIdentifier("library-trim")
                        }
                        if let error { Text(error).dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.danger.color) }
                    }
                    .padding(DS.Space.ml).frame(width: 360)
                    .background(RoundedRectangle(cornerRadius: 16).fill(Color.black.opacity(0.3)))
                }
            }
            .padding(.horizontal, DS.Space.page).padding(.top, 34).padding(.bottom, 60)
        }
    }
}

// MARK: - the import sheet's Project row (one new line in ImportSheet.swift)

struct LibraryImportProjectRow: View {
    @ObservedObject var model: AppModel
    var body: some View {
        LibraryImportProjectMenu(library: model.library)
    }
}

private struct LibraryImportProjectMenu: View {
    @ObservedObject var library: LibraryModel
    var body: some View {
        if library.mode == .library {
            let current = library.importTargetProject.flatMap(library.project)
            Menu {
                ForEach(library.index.projects) { p in Button(p.name) { library.importTargetProject = p.id } }
                Button("No project (Unfiled)") { library.importTargetProject = nil }
            } label: {
                HStack {
                    Text("Project").dsStyle(DS.TypeScale.subhead).foregroundStyle(DS.Color.textSecondary.color)
                    Spacer()
                    Label(current?.name ?? "Unfiled", systemImage: "folder").font(DS.TypeScale.bodyStrong.font)
                    Image(systemName: "chevron.down").font(.system(size: 12, weight: .semibold))
                }
                .padding(.horizontal, DS.Space.ml).frame(height: 44)
                .background(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous).fill(DS.Color.fillSubtle.color))
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous).strokeBorder(DS.Color.strokeStrong.color, lineWidth: 1))
            }
            .accessibilityIdentifier("import-project-row")
            .padding(.top, DS.Space.l)   // only when shown: a hidden row adds no height (the sheet's clicks stay put)
        }
    }
}

/// Export from a card (screen 8): open that version on today's Export step. A Topology version opens on
/// Smooth with the chosen result; a lattice version opens as it is (its Export is the Lattice button's ⌃).
@MainActor
enum LibraryExport {
    static func start(model: AppModel, library: LibraryModel, folder: UUID, result: Int) {
        guard let recent = model.recentProjects.first(where: { $0.id == folder }) else { return }
        let s = library.snapshots[folder]
        let lattice = s?.lattice?.flexible != nil || s?.lattice?.enabled == true
        if !lattice { LibraryOpen.exportOnOpen(folder, result: result) }
        model.open(recent)
        if lattice { model.toast = "Lattice ⌃ → Export" }
    }
}
