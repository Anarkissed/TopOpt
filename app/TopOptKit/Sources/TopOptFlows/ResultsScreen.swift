// ResultsScreen.swift — the M7.8 results overlay: the design's RESULTS chrome
// (savings tabs, stress toggle, recommended-orientation sheet, morph scrub) drawn
// over the 3D stage. Matches the RESULTS section of docs/design/TopOpt.dc.html,
// except print time is omitted (DECISIONS.md 2026-07-11 chose (b)).
//
// Thin SwiftUI over the headlessly-tested ResultsModel — all savings/orientation/
// shear/stress logic lives there. Pixels are maintainer device QA (the M7 /app/
// standard). The stress vertex-coloring + threshold-morph *rendering* in the Metal
// viewer, and swapping the stage to the variant mesh, are a separate follow-up;
// here the scrub + stress toggle drive ResultsModel state and the chrome.

import SwiftUI
import TopOptDesign
import TopOptKit
import os
import simd
#if canImport(UIKit)
import UIKit
#endif

/// Signpost log for the results-screen frame audit (handoff — results honesty +
/// perf). `body` marks each SwiftUI re-evaluation (an "invalidation") and the ticker
/// marks each playback/flex/flow advance, so Instruments' os_signpost track shows
/// whether the screen is being invalidated when nothing should be moving. Shares the
/// subsystem with the gizmo-frame log so both tracks read side by side.
let resultsSignpost = OSLog(subsystem: "com.topopt.results", category: "ResultsFrame")

public struct ResultsScreen: View {
    @StateObject private var model: ResultsModel
    /// The current (growing) outcome — new variants stream in during the run; when
    /// its variant count changes, the model merges it (progressive results).
    let liveOutcome: OptimizeOutcome
    /// Whether the optimize is still running behind the results (more variants may
    /// arrive) — drives an "optimizing more…" indicator.
    let streaming: Bool
    /// The live run, so the streaming pill can surface the honest progress readout
    /// (variant N of M, elapsed, ETA) and offer Cancel. Optional — nil in previews /
    /// tests that render a static results screen; when nil the pill stays a plain
    /// "Optimizing more results…" label. Only READ here (progress/startedAt) plus
    /// the existing `cancel()`; this task surfaces run state, it doesn't change it.
    var run: RunModel?
    /// Voxel resolution + material name for the readout's "SIMP · NN³" footer.
    let runResolution: Int
    let runMaterialName: String
    /// Back to Home (KEEPS the variants on the project so reopening shows them).
    var onClose: () -> Void
    /// RETAINED for API/source compatibility with the workspace call site. The Export
    /// button is now REAL and self-contained (`exportSTL()` writes a binary STL of the
    /// selected variant and presents the share sheet), so this closure is no longer
    /// invoked — the workspace's old "Export (.3mf) arrives in M7.9" toast is dead.
    /// (.3mf itself is still planned: lib3mf isn't in the app build yet.)
    var onExport: () -> Void
    /// "See Original Model" — reveal the editable workspace (the variants stay
    /// saved; re-optimizing there starts over).
    var onSeeOriginal: () -> Void
    /// "Lattice" on the selected variant (handoff 2026-07-30-lattice-page): opens
    /// the lattice page with THIS variant's own von Mises field as the demand field
    /// (auto density with no sim — bar B6's variants entry). Invoked with the
    /// selected variant's index. nil hides the affordance.
    /// ★ Release 30, stage 7 step 22: it is "Send to Lattice" now (the workspace's `sendToLattice`), a TEMPORARY button
    /// beside Details (`sendToLatticeButton`) until step 21's results screen takes it.
    var onLattice: ((Int) -> Void)?
    /// THE ENTRY GATE (task 2026-08-03-variant-entry-gating-and-retention, AJ2; ★ B4: Smooth's went with its page).
    /// Given a variant index, whether "Lattice" may be tapped for it and,
    /// when it may not, the SPECIFIC reason — which the disabled control shows,
    /// exactly as the lattice page's bottom bar already does. A page that would
    /// refuse must never be reachable, so an absent closure means "enabled" only for
    /// callers that have not adopted the gate (previews, the evidence captures).
    var latticeEntry: ((Int) -> VariantEntryVerdict)?
    /// Constrained smoothing + re-certification (handoff 2026-07-28-constrained-
    /// smooth-ui). nil (a self-weight run, or a caller that has not wired it) hides
    /// the Smooth chip — data-gated exactly like the other viz chips. When set, the
    /// chip opens SmoothingPanel, whose numbers are the RE-ANALYSED ones (the honesty
    /// rule lives in SmoothingModel, unit-tested).
    var smoothing: SmoothingModel?
    /// ★ Results redesign (2026-10-27): the app's undo / redo at the top left, as on every page.
    var undo: (() -> Void)?
    /// ★ B2 (U1): the workspace's one top-left block (TopLeftBlock), drawn here in its own place. nil = the old row (tests).
    var topLeftBlock: AnyView?
    var redo: (() -> Void)?
    var canUndo: () -> Bool = { false }
    var canRedo: () -> Bool = { false }
    /// ★ Full screen (his note 2026-10-27) — the workspace hides its own capsule over Results while it is on.
    var onFullScreen: ((Bool) -> Void)?
    /// ★ Each load scenario's loads (indices + total kg), so a picked scenario's views start at its own loads.
    var scenarioLoads = ResultsScenarioLoads()
    /// ★ Points on each load group's own faces (the light flow starts there), asked once when the screen opens.
    var loadSurfacePoints: () -> [[SIMD3<Float>]] = { [] }

    @Environment(\.accessibilityReduceMotion) private var systemReduceMotion
    /// ★ notes29: Reduce Motion, or Settings › Skip all animations.
    private var reduceMotion: Bool { systemReduceMotion || AppSettings.skipAllAnimations }
    // ★ Results redesign state (his mockup, 2026-10-27)
    @State private var versionsOpen = true
    @State private var checksOpen = true
    /// ★ B4 (note 14): the open check — its places light on the model
    @State private var openCheck: String? = nil
    @State private var detailsOpen = false
    @State private var detailsTab: ResultsDetailsTab = .strength
    /// ★ His iPad 2026-10-28: the view buttons are LAYERS (Stress or Solid, X-ray) under one MOTION (Load paths / Bend /
    /// Break, or none) — ResultsLayers holds the rules.
    @State private var layers = ResultsLayers()
    /// Stress colours mean something on the part right now (the legend shows whenever they do).
    private var legendShown: Bool { layers.stress && model.hasStress }
    @State private var scenarioPick: String?
    @State private var compare: ResultsCompareSession?
    /// ★ only the model, the view cube and the view buttons (his note 2026-10-27)
    @State private var fullScreen = false
    /// The screen's width — folded panels become pills when the two corners would crowd each other.
    @State private var screenWidth: CGFloat = 1376
    /// ★ tap-to-explore (his note 2026-10-27): the tapped surface point (model frame) and whether the key is minimised
    @State private var stressProbe: SIMD3<Float>?
    /// ★ his note 2026-10-27: minimised to start; it and Checks/Details take turns (one open at a time). OPEN IS EXPLORING
    /// (the Lattice key's process, his iPad 2026-10-27): a tap on the part reads it, a double tap anywhere leaves.
    @State private var stressKeyMinimized = true
    /// ★ His iPad 2026-10-27: the moving views (Load paths, Bend, Break) play on their own, pause, and scrub by hand.
    @State private var motionPlaying = true
    @State private var orientOpen = false
    /// The latest camera→screen projection the viewer publishes, so the hot-spot
    /// marker (M7.viz.2) tracks the worst point as the camera orbits/zooms.
    @State private var rawProjection: CameraProjection?
    /// ★ notes27 (his print orientation, SPEC 2a): the camera's projection with the part's turn in front of it, so every overlay
    /// pinned to a point of the part (model frame) lands on the part as it is drawn, standing the way it prints.
    private var projection: CameraProjection? {
        guard let p = rawProjection, let c = viewerMesh?.bounds.center else { return rawProjection }
        return PrintDraw.modelProjection(p, centre: c, rotation: printSettle)
    }
    /// Whether the hot-spot marker's value/margin callout is expanded (tap to toggle).
    @State private var hotSpotExpanded = false
    /// Whether the streaming pill's progress drawer is open (tap the pill to toggle):
    /// the compact, honest readout of the in-flight run + a Cancel affordance.
    @State private var progressDrawerOpen = false
    @StateObject private var videoExport = VideoExportModel()
    /// The written STL file awaiting the share sheet (nil when no export is in flight).
    /// Set when the user taps Export; drives the UIActivityViewController presentation.
    @State private var stlExportURLs: [URL] = []   // ★ R-a: one result's file, or every result's (Export all)
    /// ★ R-a: the corner's frame (the results panel lifts above it where they would meet).
    @State private var cornerFrame: CGRect = .zero
    @State private var screenHeight: CGFloat = 1032
    /// ★ the Details drawer's height (the model rises above it while it is open).
    @State private var drawerHeight: CGFloat = 0
    /// Test seam: each lift the screen applies (ResultsDrawerLiftTests).
    @MainActor static var frameLiftProbe: ((Float) -> Void)?
    /// Whether the constrained-smoothing drawer is open (only when `smoothing != nil`).
    @State private var smoothOpen = false
    /// An export failure message (rare — a temp-dir write error), surfaced as an alert
    /// rather than failing silently.
    /// ★ B10 (U6, the reviewer's ruling 11-11 08:04Z (2)(a)): what failed to export — the corner's danger line, never an alert.
    @State private var exportFailure: ResultsExportFailure?
    /// Hosted tests only: the STL write fails (the line and its Try again are shown), and each export attempt is reported.
    nonisolated(unsafe) static var exportWriteFailsForTests = false
    nonisolated(unsafe) static var exportAttemptProbe: ((String) -> Void)?
    /// Fraction of a LATTICED export transferred so far, or nil when none is in
    /// flight (task 2026-08-07-lattice-variants-on-screen). A solid export writes
    /// bytes the app already holds and is instant; a latticed one streams 740 MB to
    /// 1.95 GB from the worker, and an Export button that simply sat there for
    /// minutes would read as a broken button.
    @State private var latticeExportProgress: Double?
    /// The ONE shared orbit camera for this results stage (STEP 1). The Metal viewer AND
    /// the orientation gizmo both drive it, so dragging the model turns the cube and
    /// tapping the cube orbits the model.
    @StateObject private var cameraModel = OrbitCameraModel(followsViewProjection: true)   // ★ B2 (note 1)
    /// Drives the Play animation: a ~30 fps tick that advances the morph scrub while
    /// `model.playing`, so Play actually plays (previously it required a manual drag).
    @State private var ticker = Timer.publish(every: 1.0 / 30.0, on: .main, in: .common).autoconnect()
    private static let morphDuration: Double = 6   // design `dur = 6`s
    private static let flexDuration: Double = 2.5  // one rest→full→rest wobble (s)

    public init(projectName: String, outcome: OptimizeOutcome,
                materialName: String = "", yieldStrengthMPa: Double = 0,
                appliedLoadKg: Double = 0, loadUnit: WeightUnit = .kg,
                infillPercent: Int = 100, infillPattern: String = "gyroid",
                solidWallMM: Double? = nil,   // ★ 362 (11-26): the printer's wall ring, for the bare-vines fixes offered
                loadLocations: [SIMD3<Float>] = [],
                loadDirections: [SIMD3<Float>] = [], anchorPoints: [SIMD3<Float>] = [],
                streaming: Bool = false, run: RunModel? = nil,
                runResolution: Int = 64, runMaterialName: String = "",
                onClose: @escaping () -> Void = {}, onExport: @escaping () -> Void = {},
                onSeeOriginal: @escaping () -> Void = {},
                onLattice: ((Int) -> Void)? = nil,
                latticeEntry: ((Int) -> VariantEntryVerdict)? = nil,
                smoothing: SmoothingModel? = nil,
                undo: (() -> Void)? = nil, redo: (() -> Void)? = nil,
                canUndo: @escaping () -> Bool = { false }, canRedo: @escaping () -> Bool = { false },
                onFullScreen: ((Bool) -> Void)? = nil,
                loadSurfacePoints: @escaping () -> [[SIMD3<Float>]] = { [] },
                scenarioLoads: ResultsScenarioLoads = ResultsScenarioLoads(),
                topLeftBlock: AnyView? = nil,
                resultsModel: ResultsModel? = nil,
                takeOpenOn: (() -> Int?)? = nil,
                version: String? = nil, pickedVariant: Int? = nil, onBackToPath: (() -> Void)? = nil,
                onPick: ((Int) -> Void)? = nil,
                printOrientation: ResultsPrintOrientation? = nil,
                printUp: SIMD3<Float>? = nil, chosenFace: Bool = false,
                orientation: PrintOrientationHost? = nil,
                placeName: (@MainActor (TrueLoadsReport.Pad) -> String?)? = nil,   // ★ TO rebuild: a pad's face by its plain name
                firstSight: (@MainActor (String) -> Bool)? = nil,   // ★ release 29 (12-09 B): a note seen, kept in the version
                certify: OrganicCertifyCard? = nil,
                flexible: Bool = false) {
        // `resultsModel` is a TEST SEAM (the M7 /app/ house style — the run is tested
        // through an injected scheduler / runner / notifier the same way). The screen
        // owns its ResultsModel as a @StateObject, so a test hosting this view has no
        // other way to read what the screen actually shows. Production passes nil.
        // ★ TO rebuild: the pads' namer rides on the model (a class), so this screen's own size never grows
        _model = StateObject(wrappedValue: { () -> ResultsModel in
            let m = resultsModel ?? ResultsModel(
            projectName: projectName, outcome: outcome,
            materialName: materialName, yieldStrengthMPa: yieldStrengthMPa,
            appliedLoadKg: appliedLoadKg, loadUnit: loadUnit,
            infillPercent: infillPercent, infillPattern: infillPattern,
            loadLocations: loadLocations,
            loadDirections: loadDirections, anchorPoints: anchorPoints, solidWallMM: solidWallMM)
            if let placeName { m.placeName = placeName }
            if let firstSight { m.firstSight = firstSight }
            return m
        }())
        self.liveOutcome = outcome
        self.streaming = streaming
        self.run = run
        self.runResolution = runResolution
        self.runMaterialName = runMaterialName.isEmpty ? materialName : runMaterialName
        self.onClose = onClose
        self.onExport = onExport
        self.onSeeOriginal = onSeeOriginal
        self.onLattice = onLattice
        self.latticeEntry = latticeEntry
        self.smoothing = smoothing
        self.undo = undo; self.redo = redo; self.canUndo = canUndo; self.canRedo = canRedo
        self.topLeftBlock = topLeftBlock
        self.onFullScreen = onFullScreen
        self.scenarioLoads = scenarioLoads
        self.loadSurfacePoints = loadSurfacePoints
        self.printOrientation = printOrientation
        self.certify = certify
        // ★ notes27: one reference (WorkspaceBodySizeTests: Results' own size has 16 bytes of room)
        let printSource = printUp == nil && orientation == nil ? nil
            : ResultsPrintSource(up: printUp, chosenFace: chosenFace, host: orientation)
        self.held = ResultsScreenInputs(printSource: printSource, flexible: flexible, version: version,
                                        pickedVariant: pickedVariant, onPick: onPick, onBackToPath: onBackToPath,
                                        takeOpenOn: takeOpenOn)
    }

    /// ★ The inputs that only pass through, held by ONE reference (WorkspaceBodySizeTests: "New state goes in a reference
    /// … never as another @State here", his iPad 11-20). 12-13: three inputs the base added after the ceiling as plain
    /// stored values (notes27's print source, #362's Flexible flag, step 21's way back) put this view at 1664 bytes, over
    /// its 1632; held here with B4's version inputs beside them, the view is back under, with room.
    private let held: ResultsScreenInputs

    /// ★ notes27 (his print orientation, SPEC 2a: "I want the part first drawn the way it prints"): the way up it prints (the
    /// part's own coordinates); the part stands on the bed that way. nil (previews, tests): drawn in the file's own frame.
    var printUp: SIMD3<Float>? { printSource?.up }
    /// ★ notes27: how it prints and what "Print orientation" runs, held by reference (the screen's size must not grow).
    var printSource: ResultsPrintSource? { held.printSource }
    /// ★ notes27: he chose the face it prints on (a plate), not his placement.
    var chosenFace: Bool { printSource?.chosenFace ?? false }
    /// ★ notes27 (SPEC 2b): how the shown result prints, in his words, and what its file tells the slicer.
    var printing: ResultsPrinting {
        let f = model.printFacts
        return ResultsPrinting(way: f.onEdge ? .onEdge : chosenFace ? .chosenFace : .asPlaced,
                               slicerSupports: f.slicerSupports, linked: orientation != nil)   // ★ P6: the row's link
    }
    /// The turn the part is drawn with: its print up to the screen's up (★ P6: the way the orientation flow shows, while open).
    var printSettle: simd_quatf {
        ((orientation != nil ? orient.shownUp() : nil) ?? printUp).map(PrintDraw.settle(up:)) ?? simd_quatf(angle: 0, axis: SIMD3<Float>(0, 1, 0))
    }
    /// ★ notes27 P6 (his print orientation, SPEC 2d): "Print orientation" — the workspace's check and keep; nil: not offered.
    var orientation: PrintOrientationHost? { printSource?.host }
    /// The flow (shared; observed by the views that draw it — PrintTurnedStage, the corner switch, the layer — so this screen's
    /// own size never grows).
    private var orient: PrintOrientationFlow { PrintOrientationFlow.shared }

    /// "Print orientation" (the ⌃ drawer, the Checks row's link): the engine's ranking of this result, else Manual.
    private func startOrientation() {
        guard let h = orientation else { return }
        model.cornerDrawers.close()
        let m = viewerMesh
        var tris = (m?.indices ?? []).map { Int32(bitPattern: $0) }
        if let b = model.printFacts.baseTriangles, b > 0, b * 3 < tris.count { tris = Array(tris.prefix(b * 3)) }   // the solid
        orient.start(kind: h.kind, ranking: model.printFacts.ranking, mesh: m.map { ($0.positions, tris) })
    }

    /// ★ B4 (note 12, Q9): the orientation line's source; nil draws no line.
    let printOrientation: ResultsPrintOrientation?

    /// ★ Organic cut 2 (his certify wizard, 11-19): the open pop-up (the workspace keeps the walk); nil: none.
    let certify: OrganicCertifyCard?
    /// ★ #362 (12-11): a Flexible version — its Checks header as today (`LibraryTileWords.isFlexible`).
    var flexible: Bool { held.flexible }
    @StateObject private var spotMemo = OrganicSpotPaintMemo()

    /// ★ notes27 (his 11-24: "You can colour the struts without the stress map on when the "Strengthened" row is selected and
    /// opened in the "Checks" modal"): that row open — the struts the strengthening changed, in one clear highlight.
    private var strengthenedPaint: [SIMD4<Float>]? {
        guard certifyPaint == nil, let id = openCheck, id.hasPrefix("Strengthened"), let mesh = viewerMesh else { return nil }
        return model.strengthenedTints(for: mesh)
    }

    /// The open pop-up's weak areas painted on the shown part (one paint per issue and mesh); nil: none to paint.
    private var certifyPaint: OrganicSpotPaint.Result? {
        guard let c = certify, let g = c.grid, !c.issue.spotIDs.isEmpty, let mesh = viewerMesh else { return nil }
        let r = spotMemo.paint(issue: c.issue.id, ids: c.issue.spotIDs, grid: g, mesh: mesh)
        return r.painted > 0 ? r : nil
    }

    /// ★ his design: the card, and its line straight to the area, staying on it however he turns the part.
    /// ★ his notes 11-23 (notes25 B1): at the left in the middle, clear of every control, draggable, its line attached
    /// (CertifyCardPlace; the controls it keeps clear of are this screen's published frames, `.onPreferenceChange` below).
    @ViewBuilder private func certifyLayer(_ c: OrganicCertifyCard) -> some View {
        // ★ notes25 (merged with builder C): the struts card's line goes where the print file's ONE answer says it gives way
        // (the weakest strut when the struts govern) — the place Results lights and Break marks
        let struts = c.issue.id == "struts_short" ? model.latticeAnswer.flatMap { $0.governs == .strut ? $0.place : $0.weakest.first?.at } : nil
        let target = (struts ?? c.issue.at).flatMap { projection?.project(SIMD3<Float>($0)) }
        CertifyCardLayer(card: c, target: target, place: CertifyCardPlace.shared)
            .zIndex(3)
    }
    @State private var orientPhase: PrintOrientationPhase = .ours
    /// The page's controls the line keeps clear of, and its own size (it changes with its state).
    @StateObject private var orientControls = LaneControls()
    @State private var orientSize: CGSize = .zero

    /// ★ B4: takes (once) the accepted result to open on — the Library card's Export; nil: the screen's own pick.
    var takeOpenOn: (() -> Int?)? { held.takeOpenOn }

    /// ★ B4 (app-map §3.5): the version's name ("v7"), the accepted variant he picked, and Pick this (accepted-variant index).
    var version: String? { held.version }
    var pickedVariant: Int? { held.pickedVariant }
    /// ★ step 21 (his 12-11 words, "Place it in the '^' menu"): a picked carve shape's way back to its path.
    var onBackToPath: (() -> Void)? { held.onBackToPath }
    var onPick: ((Int) -> Void)? { held.onPick }

    /// The merge trigger, and the ONLY safe way to hand the fresh outcome to the
    /// `.onChange` action. SwiftUI runs the action closure CAPTURED BY THE PREVIOUS
    /// body evaluation, so an action that reads `self.liveOutcome` re-applies the
    /// outcome this screen ALREADY had, and the newly streamed variant never reaches
    /// the model (handoff 089 — the screen sat one variant behind until a rebuild).
    /// The new VALUE SwiftUI passes to the action is fresh, so the outcome rides
    /// along inside it. Equality is the variant COUNT only — the outcome carries
    /// meshes and per-voxel fields, and comparing those every body pass would cost
    /// far more than the merge it guards.
    struct MergeTrigger: Equatable {
        let outcome: OptimizeOutcome
        static func == (a: MergeTrigger, b: MergeTrigger) -> Bool {
            // ★ notes27 P6 ("Keep orientation"): a kept check's result replaces the one shown with as many variants — its report
            // (its size, cheap) tells them apart
            a.outcome.variants.count == b.outcome.variants.count && a.outcome.reportJSON?.count == b.outcome.reportJSON?.count
        }
    }
    private var mergeTrigger: MergeTrigger { MergeTrigger(outcome: liveOutcome) }

    public var body: some View {
        // Mark every SwiftUI re-evaluation of the results screen. A burst of "body_eval"
        // events while the user isn't touching anything localises the frame collapse to a
        // state source that keeps invalidating the view (vs. a pure GPU cost, which shows
        // on the GizmoFrame track instead). Zero-cost when Instruments isn't recording.
        let _ = os_signpost(.event, log: resultsSignpost, name: "body_eval")
        return ZStack {
            // The variant stage: its own viewer (opaque over the workspace) showing
            // the selected variant's isosurface, optionally stress-colored, morphing
            // with the scrub. Pixels are device QA (the M7 /app/ standard).
            DS.Color.background.color.ignoresSafeArea()
            PrintTurnedStage(flow: orient, follows: orientation != nil, up: printUp) { settle, animated in   // ★ notes27: as it prints
            MetalMeshView(mesh: viewerMesh,
                          camera: cameraModel,
                          settleRotation: settle, settleAnimated: animated && !reduceMotion,   // ★ notes27: drawn the way it prints
                          showGround: printUp != nil,                                  // ... on the bed
                          onProjection: { rawProjection = $0 },
                          stressTints: stressTints,
                          stressMultiplier: Float(stressMultiplier),
                          reveal: viewerReveal,
                          flexDisplacements: flexDisplacements,
                          flexScale: flexScale,
                          loadFlowVertices: loadFlowVertices,
                          loadFlowKey: loadFlowKey,
                          loadFlowGuides: loadFlowGuides,
                          bodyAlpha: bodyAlpha,
                          // ★ release 29 (C): where pieces of this version fell off, boxed (the certify wizard's outline first)
                          spotFaces: certifyPaint?.outline ?? droppedPaint?.faces, spotKey: certifyPaint?.key ?? droppedPaint?.key ?? 0)
                .loadMotion(ramp: loadRamp, patch: motion?.patch)   // ★ notes25: Bend / Break run the load
                .loadLight(loadLight)   // ★ notes26 (C5): Load paths' light, emitted and haloed
                // ★ tap-to-explore, the Lattice key's process (his iPad 2026-10-27): while the key is open a tap on the
                // part reads the stress there (an arrow on the part, an arrow on the key); a double tap anywhere leaves
                .onSurfacePoint { p in if exploring, let p { stressProbe = p } }
                .onExploreExit(exploring ? { leaveExplore() } : nil)
                .closesCornerDrawers(model.cornerDrawers)   // ★ his 11-22 (img 45): a tap on the model closes the ⌃'s drawer
            }
                .ignoresSafeArea()

            // ★ RESULTS REDESIGN (his mockup, approved 2026-10-27): the model is the screen; the versions (bottom left),
            // the scenario + view buttons + checks + Details (right column) and Export float and fold. The old banners
            // (voxel size, LAN fields, keep clear), the strengthen cards and the captions live behind Details now.
            if fullScreen {
                // ★ FULL SCREEN: the model, the view cube and the view buttons — nothing else
                VStack(alignment: .trailing, spacing: DS.Space.m) {
                    ResultsViewModePicker(modes: viewModes, isOn: { layers.isOn($0) },
                                          tap: { layers.tap($0, hasStress: model.hasStress) }, fullScreen: $fullScreen)
                    motionBar
                    stressKey   // ★ 10-28: the legend stays whenever the colours mean something — full screen too
                    Spacer()
                }
                .frame(maxWidth: .infinity, alignment: .trailing)
                .padding(.top, PageChrome.gizmoClearance).padding(.trailing, PageChrome.edge)
            } else {
            topBar
            // M7.viz.2: worst-point callout — in the Stress view, out of the way of an explore reading. (★ his iPad
            // 2026-10-27: the scenario dots and rings "make no sense" — gone.)
            if legendShown, layers.motion == nil, stressProbe == nil { hotSpotMarker.ignoresSafeArea() }
            checkMarkers.ignoresSafeArea()   // ★ B4 (note 14): the open check's places
            if let c = certify { certifyLayer(c) }   // ★ Organic cut 2: his certify wizard's pop-up and its line
            if layers.motion == .breakIt { failureMarker.ignoresSafeArea() }   // ★ Break: where it yields, and at what load
            versionsColumn
            rightColumn
            if let po = printOrientation { printOrientationLine(po) }   // ★ B4 (note 12): bottom-centre
            // ★ notes27 P6: in the flow, Check strength + Manual orientation stand in Export's place
            PrintOrientationCornerSwitch(flow: orient, host: orientation,
                                         variant: { PrintCheckVariant(index: model.selectedVariantIndex, stl: model.exportSTLData()) }) {
            resultsCorner   // ★ LOOK PER SCREEN (R-a, §4.18): Compare · Details · Export · ⌃
            }
            if detailsOpen {
                // ★ R-a (mockup #topo-results-details): the drawer from the bottom, the page's width
                ResultsDetailsDrawer(tab: $detailsTab, versionTitle: selectedRow?.title ?? "",
                                     rows: { model.printing = printing; return model.detailRows($0, version: selectedRow) },   // ★ notes27
                                     close: { withAnimation(DS.Motion.sheetIn) { detailsOpen = false } })
                    .frame(maxHeight: .infinity, alignment: .bottom)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
                    .zIndex(4)
            }
            }
            // The optimization-history playbar exists ONLY when the variant carries real
            // keyframes (`hasHistory`). Without them the slider used to reveal-SLICE the
            // finished mesh bottom-to-top — a fake "layer sweep" that is NOT optimization
            // history — which is a reject-class honesty violation for a remote run (the
            // worker never serialises keyframes, 097). No keyframes → no playbar.
            if model.hasHistory, !fullScreen { mediaPlayer }
            if legendShown { stressProbeCallout.ignoresSafeArea() }
            orientationGizmo
            if let h = orientation {   // ★ notes27 P6: his print orientation flow, over Results (it draws only while open)
                PrintOrientationLayer(flow: orient, host: h, raw: rawProjection, up: printUp,
                                      centre: viewerMesh?.bounds.center ?? .zero, eye: cameraModel.camera.eye)
                    .zIndex(6)
            }
            PrintResolutionLayer().zIndex(7)   // ★ his 11-25: Export's print resolutions, and the level being made
            if compare != nil {
                ResultsCompareView(model: model, rows: versionRows, session: $compare, scenarioPick: $scenarioPick,
                                   close: { compare = nil },
                                   use: { tab in model.select(tab); compare = nil },
                                   settle: printSettle, onBed: printUp != nil)   // ★ notes27: as it prints
                    .transition(.opacity)
                    .zIndex(5)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .onPreferenceChange(ChromeKeepOutKey.self) { all in   // ★ B4: what the orientation line keeps clear of
            if printOrientation != nil { orientControls.update(all.filter { !PrintOrientationLayout.ignored($0.key) }) }
            if let c = all["resultsCorner"], c != cornerFrame { cornerFrame = c }   // ★ R-a
            let d = all["resultsDetailsPanel"]?.height ?? 0
            if abs(d - drawerHeight) > 0.5 { drawerHeight = d; liftModel() }
            if certify != nil { CertifyCardPlace.shared.noteResults(all) }   // ★ notes25 B1: what the fix pop-up keeps clear of
        }
        .cornerTapCloses(model.cornerDrawers)   // ★ his 11-22: a tap anywhere outside the ⌃'s drawer closes it
        .animation(DS.Motion.sheetIn, value: detailsOpen)
        .onChange(of: detailsOpen) { _ in liftModel() }
        .transition(.opacity)
        .animation(DS.Motion.sheetIn, value: orientOpen)
        .animation(DS.Motion.sheetIn, value: compare != nil)
        .onChange(of: layers.motion) { applyMotion($0) }
        .onChange(of: layers.stress) { on in model.stressOn = on; if !on { stressProbe = nil } }
        .onChange(of: model.selectedIndex) { _ in
            stressProbe = nil; applyMotion(layers.motion)   // a new version's views start from rest
            syncOrientPhase()                               // ★ B4: and its own way of printing
            orient.reset()                                  // ★ notes27 P6: another result: the flow starts over
        }
        // ★ his ask 2026-10-27: the Scenario menu changes the views — the picked scenario's own fields, from rest
        .onChange(of: scenarioPick) { p in model.viewScenario = p; stressProbe = nil; applyMotion(layers.motion) }
        .onChange(of: model.selectedIndex) { _ in stressProbe = nil; sayPieces() }   // ★ release 29 (C, D)
        // ★ one at a time: opening the key folds Checks and closes Details; opening either minimises the key
        .onChange(of: stressKeyMinimized) { m in
            if !m { withAnimation(DS.Motion.sheetIn) { checksOpen = false; detailsOpen = false } }
            else { stressProbe = nil }   // closing the key ends exploring
        }
        .onChange(of: checksOpen) { o in if o { stressKeyMinimized = true } }
        .onChange(of: detailsOpen) { o in if o { stressKeyMinimized = true } }
        // ★ his iPad 2026-10-27: Compare covers the page too, so the Topology | Setup | Results capsule hides under it
        .onChange(of: fullScreen) { onFullScreen?($0 || compare != nil) }
        .onChange(of: compare != nil) { onFullScreen?($0 || fullScreen) }
        .onDisappear { if fullScreen || compare != nil { onFullScreen?(false) }; orient.reset() }   // ★ notes27 P6
        .background(GeometryReader { g in
            Color.clear.onAppear { screenWidth = g.size.width; screenHeight = g.size.height }
                .onChange(of: g.size.width) { screenWidth = $0 }.onChange(of: g.size.height) { screenHeight = $0 }
        })
        .onReceive(ticker) { _ in
            // Signpost only the ticks that DO work (advance an animation). A quiet run
            // of "playback_tick" events here while the screen looks idle means a timer
            // is driving the whole view — the maintainer reads this against the
            // GizmoFrame track to localise the frame collapse (see the handoff).
            let animating = model.playing
                || (motionPlaying && motionKind != nil && !reduceMotion)
                || (motionPlaying && layers.motion == .loadPaths && model.lightFlow != nil && !reduceMotion)
            if animating {
                os_signpost(.event, log: resultsSignpost, name: "playback_tick")
            }
            if model.playing { model.advance((1.0 / 30.0) / Self.morphDuration) }
            // ★ His iPad 2026-10-27: the moving views MOVE again — each only while playing (Pause and the slider stop it).
            // M7.viz.3: loop the flex while it's on — UNLESS reduced-motion, which
            // holds the static full-deflection frame (no advance → phase stays put,
            // and flexScale uses amplitude 1).
            // ★ notes25: Bend and Break run the LOAD — it eases up, holds, eases back (ResultsLoadMotion.swift)
            if motionPlaying, let k = motionKind, !reduceMotion {
                model.loadMotion.advance(1.0 / 30.0, k)
            }
            // Handoff 070 flow: advance the comet clock while the overlay is on — UNLESS
            // reduced-motion, which freezes the arrows mid-path with clean heads. The arrows travel; they never wiggle
            // (flowWiggle 0, his note 2026-10-27).
            if motionPlaying, layers.motion == .loadPaths, model.lightFlow != nil, !reduceMotion {
                model.advanceLightPhase(1.0 / 30.0)   // ★ 10-28: the light sweeps through the part
            }
        }
        .onChange(of: mergeTrigger) { trigger in
            // A variant streamed in (or the final outcome landed) — merge it. Merge
            // `trigger.outcome`, NEVER `self.liveOutcome`: see `MergeTrigger`.
            model.update(from: trigger.outcome)
            sayPieces()   // ★ release 29 (C, D): the final report names what fell off
        }
        .onAppear {
            // HOW A LATTICED VARIANT REACHES ITS MESH (task 2026-08-07-lattice-
            // variants-on-screen). The run holds the address of its own job on the
            // worker; the model asks it for a mesh only when the user selects a
            // latticed variant and only after the memory budget agrees. nil on an
            // on-device run, on a restored result, or on a run whose job the app no
            // longer knows — in which case the latticed variant still shows its
            // mass and verdict and says plainly that its geometry is out of reach.
            model.latticeMeshTransfer = run?.latticeMeshSource
            model.scenarioLoads = scenarioLoads       // ★ each scenario's own loads
            model.loadSurfacePoints = loadSurfacePoints()   // ★ where the light starts: on the load faces themselves
            model.viewScenario = scenarioPick
            model.flowReducedStatic = false           // ★ the arrows MOVE (his iPad 2026-10-27) …
            model.setFlowWiggle(0)                    // … and never wiggle
            layers = ResultsLayers()   // ★ B4 (note 13): open plain, no view lit
            syncOrientPhase()
            orient.reset()   // ★ notes27 P6: the flow starts closed (it is shared: never another screen's state)
            PrintResolutionFlow.shared.close()   // ★ his 11-25: the levels' card too (a level being made goes on)
            if let v = takeOpenOn?(), let t = model.tabs.first(where: { $0.variantIndex == v && !$0.isLatticed }) { model.select(t.index) }
            model.stressOn = layers.stress
            applyMotion(nil)
            sayPieces()   // ★ release 29 (C, D)
        }
        .sheet(isPresented: Binding(
            get: { if case .ready = videoExport.state { return true } else { return false } },
            set: { if !$0 { videoExport.reset() } })) {
            if case let .ready(url) = videoExport.state { ShareSheet(items: [url]).dsTouchSpace() }   // his 12-11 (TouchTarget.swift)
        }
        // (★ B10: a video that couldn't be saved says so in the corner's danger line — `exportFailureLine`)
        // The real STL export share sheet (EXPORT task): AirDrop / Files / Mail via
        // UIActivityViewController. Present flows are device QA (the M7 /app/ standard);
        // the file bytes + filename + mass math are headlessly tested on the model.
        .sheet(isPresented: Binding(
            get: { !stlExportURLs.isEmpty },
            set: { if !$0 { stlExportURLs = [] } })) {
            if !stlExportURLs.isEmpty { ShareSheet(items: stlExportURLs).dsTouchSpace() }   // his 12-11 (TouchTarget.swift)
        }
        // (★ B10: an STL that couldn't be exported says so in the corner's danger line — `exportFailureLine`)
    }

    /// Write the selected variant's STL to a temp file and hand it to the share sheet.
    /// The bytes + filename come from the headlessly-tested model; only the file write
    /// + presentation live here. No-op when the variant has no exportable mesh (the
    /// button is disabled in that case anyway).
    private func exportSTL() {
        // ★ his 11-25: a print file offers its three resolutions first (the one made exports at once, below)
        if !model.exportIsStreamed, offerResolutions(format: "stl") { return }
        exportMadeSTL()
    }

    /// The shown result's own STL (a print file's: the level it was made at).
    private func exportMadeSTL() {
        exportFailure = nil
        Self.exportAttemptProbe?("stl")
        // A LATTICED SELECTION EXPORTS THE LATTICED FILE (task 2026-08-07-lattice-
        // variants-on-screen, S2d). It streams from the worker straight to disk and
        // is never decoded, so it exports on a device that cannot display it —
        // which, at 740 MB to 1.95 GB per rung, is every iPad. The solid path below
        // is unchanged.
        if model.exportIsStreamed {
            latticeExportProgress = 0
            model.exportLatticedMesh { received, total in
                DispatchQueue.main.async {
                    latticeExportProgress =
                        total > 0 ? Double(received) / Double(total) : 0
                }
            } completion: { result in
                latticeExportProgress = nil
                switch result {
                case .success(let url): stlExportURLs = [url]
                case .failure(let error):
                    exportFailure = .stl(error.localizedDescription)
                }
            }
            return
        }
        if Self.exportWriteFailsForTests { exportFailure = .stl(CocoaError(.fileWriteNoPermission).localizedDescription); return }
        guard let data = model.exportSTLData() else { return }
        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent(model.exportFilename)
        do {
            try data.write(to: url, options: .atomic)
            stlExportURLs = [url]
        } catch {
            exportFailure = .stl(error.localizedDescription)
        }
    }

    /// Honest under-resolution note (083, reworded post smooth-export): a small
    /// caption shown ONLY when the part is voxelized coarsely enough that the 2.5 mm
    /// min-feature filter hits its 1.5-voxel floor (spacing > ~1.67 mm). It states
    /// the real voxel size and separates the surface faceting (a tessellation effect,
    /// now smoothed on export) from the design's finest feature (the filter floor,
    /// which smoothing does not change — that needs finer voxels). Non-interactive so
    /// it never blocks the viewer gestures.
    @ViewBuilder private var resolutionNote: some View {
        if let note = model.surfaceResolutionNote {
            HStack(alignment: .top, spacing: DS.Space.s) {
                AppInfoGlyph()   // ★ notes29 (his 11-25): the one (i)'s glyph, on a note
                Text(note).dsStyle(DS.TypeScale.caption)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .foregroundStyle(DS.Color.textSecondary.color)
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
            .frame(maxWidth: 360, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).fill(DS.Surface.bar.color)
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                    .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .padding(.top, 76)
            .allowsHitTesting(false)
        }
    }

    /// The honest "computed on Mac" note for a LAN run (097): the geometry, savings,
    /// orientation and margins are real, but mass / stress overlay / flex / playback
    /// are computed on the Mac and not delivered over the wire in this build. Shown so
    /// their absence reads as a stated gap, never a plausible-but-wrong 0 g / blank.
    @ViewBuilder private var remoteComputeNote: some View {
        if let note = model.remoteComputeNote {
            HStack(alignment: .top, spacing: DS.Space.s) {
                Image(systemName: "desktopcomputer").font(.system(size: 12, weight: .semibold))
                Text(note).dsStyle(DS.TypeScale.caption)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .foregroundStyle(DS.Color.textSecondary.color)
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
            .frame(maxWidth: 360, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).fill(DS.Surface.bar.color)
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                    .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .padding(.top, 76)
            .allowsHitTesting(false)
        }
    }

    /// Handoff 100 / 124 — the preservation-honesty card. "Keep clear" forbids
    /// growth and Face "Protect" preserves existing material; both change the design,
    /// so the results STATE what each did (which faces, how much) and flag the honest
    /// edges (a clearance that fell outside the solved area; a protection thinner than
    /// its depth). Shown only when a clearance or a protection was declared.
    @ViewBuilder private var clearanceNote: some View {
        if !model.clearanceNotes.isEmpty || !model.faceProtectionNotes.isEmpty
            || !model.latticeNotes.isEmpty {
            VStack(alignment: .leading, spacing: DS.Space.xs) {
                if !model.latticeNotes.isEmpty {
                    Label("Lattice", systemImage: "square.grid.3x3.fill")
                        .font(.system(size: DS.TypeScale.footnote.size, weight: .bold))
                    ForEach(Array(model.latticeNotes.enumerated()), id: \.offset) { _, line in
                        Text(line).dsStyle(DS.TypeScale.caption)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
                if !model.clearanceNotes.isEmpty {
                    Label("Keep clear applied", systemImage: "nosign")
                        .font(.system(size: DS.TypeScale.footnote.size, weight: .bold))
                        .padding(.top, model.latticeNotes.isEmpty ? 0 : DS.Space.xs)
                    ForEach(Array(model.clearanceNotes.enumerated()), id: \.offset) { _, line in
                        Text(line).dsStyle(DS.TypeScale.caption)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
                if !model.faceProtectionNotes.isEmpty {
                    Label("Protection applied", systemImage: "shield.lefthalf.filled")
                        .font(.system(size: DS.TypeScale.footnote.size, weight: .bold))
                        .padding(.top, (model.clearanceNotes.isEmpty && model.latticeNotes.isEmpty) ? 0 : DS.Space.xs)
                    ForEach(Array(model.faceProtectionNotes.enumerated()), id: \.offset) { _, line in
                        Text(line).dsStyle(DS.TypeScale.caption)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
            }
            .foregroundStyle(DS.Color.textSecondary.color)
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
            .frame(maxWidth: 360, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).fill(DS.Surface.bar.color)
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                    .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .padding(.top, model.remoteComputeNote == nil ? 76 : 200)
            .allowsHitTesting(false)
        }
    }

    /// The in-flight-progress pill above the savings tabs (bottom-left). Previously
    /// an inert "Optimizing more results…" label with no progress, count, or time —
    /// on an ~80-minute run it was indistinguishable from a dead run. Now it is LIVE
    /// (variant N of M · elapsed) and TAPPABLE: tapping opens a compact drawer with
    /// the honest readout + a Cancel affordance. Falls back to the old static label
    /// only when no live `run` was supplied (previews / tests).
    @ViewBuilder private var streamingChip: some View {
        if streaming {
            VStack(alignment: .leading, spacing: DS.Space.s) {
                if progressDrawerOpen, let run { progressDrawer(run) }
                if let run {
                    Button { withAnimation(DS.Motion.sheetIn) { progressDrawerOpen.toggle() } } label: {
                        HStack(spacing: DS.Space.s) {
                            RunProgressReadout(model: run, resolution: runResolution,
                                               materialName: runMaterialName, compact: true)
                            Image(systemName: progressDrawerOpen ? "chevron.down" : "chevron.up")
                                .font(.system(size: 10, weight: .bold))
                                .foregroundStyle(DS.Color.textTertiary.color)
                        }
                        .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
                        .background(Capsule().fill(DS.Surface.bar.color)
                            .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
                    }
                    .buttonStyle(.plain)
                } else {
                    HStack(spacing: DS.Space.s) {
                        ProgressView().controlSize(.small).tint(DS.Color.accent.color)
                        Text("Making more results…").dsStyle(DS.TypeScale.footnote)
                            .fontWeight(.semibold).foregroundStyle(DS.Color.textSecondary.color)
                    }
                    .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
                    .background(Capsule().fill(DS.Surface.bar.color)
                        .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
                }
            }
        }
    }

    /// The tappable pill's drawer: the full honest readout (variant N of M, SIMP
    /// iteration, elapsed, est.-remaining) plus Cancel — reusing the compact glass
    /// panel treatment the right-rail drawers use. Cancel calls the run's existing
    /// CancelToken path (`RunModel.cancel()`); an 80-minute run must be stoppable.
    @ViewBuilder private func progressDrawer(_ run: RunModel) -> some View {
        VStack(alignment: .leading, spacing: DS.Space.m) {
            RunProgressReadout(model: run, resolution: runResolution, materialName: runMaterialName)
            Button { run.cancel() } label: {
                HStack(spacing: DS.Space.s) {
                    Image(systemName: "stop.circle").font(.system(size: 13, weight: .semibold))
                    Text("Cancel run").dsStyle(DS.TypeScale.bodyStrong)
                }
                .foregroundStyle(DS.Color.danger.color)
                .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
                .background(Capsule().fill(DS.Color.danger.opacity(0.12).color)
                    .overlay(Capsule().strokeBorder(DS.Color.danger.opacity(0.4).color, lineWidth: 1)))
            }
            .buttonStyle(.plain)
        }
        .padding(DS.Space.l)
        .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).fill(DS.Surface.panel.color)
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .dsShadow(.panel)
        .fixedSize()
        .transition(.opacity.combined(with: .move(edge: .bottom)))
    }

    /// Per-flat-vertex stress colors for the selected variant, or nil when the
    /// overlay is off / the variant has no field. NOTE (device-QA perf follow-up):
    /// recomputed on each body eval while the overlay is on; memoize on
    /// `selectedIndex` if a scrub-with-stress hitch shows up on device.
    private var stressTints: [SIMD4<Float>]? {
        // ★ Organic cut 2 (his certify wizard): while a pop-up is up, its weak areas are coloured on the part
        if let p = certifyPaint { return p.tints }
        if let s = strengthenedPaint { return s }   // ★ notes27: the Strengthened row open — the struts it changed, in gold
        if loadRamp != nil { return nil }   // ★ notes25: Bend / Break's (and a print file's) colours are made on the GPU
        // In load-path FLOW mode the flow's Body segment owns the body appearance: the
        // "Stress" body paints the static field with the MOVING epicenters blended in
        // (a bloom following each arrow); x-ray / solid paint plain clay (nil tints).
        if loadPathActive {
            guard model.flowBodyMode == .stress, let mesh = viewerMesh,
                  let field = model.selectedStressField, !field.isEmpty else { return nil }
            let heads = model.flowHeadPositions(reduceMotion: reduceMotion)
            return model.flowStressTints(for: mesh, field: field, heads: heads)
        }
        // ★ his iPad 2026-10-28: Load paths is light travelling through the part, painted on its own surface — and with the
        // Stress layer on, the light is the stress it passes through
        // ★ notes26 (C5): now LIGHT, emitted and haloed on the GPU (`loadLight`), not paint in these tints
        if layers.motion == .loadPaths { return nil }
        guard showStressColors, let mesh = viewerMesh,
              let field = model.selectedStressField, !field.isEmpty else { return nil }
        return model.stressTints(for: mesh, field: field, multiplier: stressMultiplier)
    }

    /// Whether the body is stress-colored right now: when the Stress chip is on, OR
    /// when a deflection is animating (flex loop / failure push) so the part visibly
    /// flushes blue→red as it moves (M7.viz coupling). Sampled against `viewerMesh`,
    /// so during the history morph it colors whichever keyframe is on screen.
    private var showStressColors: Bool { legendShown }   // ★ 10-28: the Stress layer decides — moving or not (Solid: grey)

    /// The load multiple the stress field is colored at this frame (1× at rest, the
    /// flex amplitude while wobbling, the push scrub while driving to failure). Passed
    /// to the viewer so it re-uploads the recolored tints as the multiplier moves.
    /// ★ 10-28: the TRUE load the colours show — the bend's share of the load (0…1 through the loop), the push's multiple
    /// in Break, 1 at rest — so the legend's numbers are the part's (the old flex colours were boosted to hit red).
    /// ★ notes25: the load the moving view shows this frame (the colours are each place's share at your load × it).
    private var stressMultiplier: Double { motion.map { Double($0.frame.colourLoad) } ?? 1 }

    /// ★ notes26 (C5, his 11-23: "more colour and light coming out of it"): Load paths' light this frame — the same sweep, now
    /// emitted and haloed by the viewer, coloured by how much load flows there; with the Stress layer on, over the stress colours
    /// (the part's stress stays readable, the light is that colour lifted toward white). A new key each phase step; held paused.
    private var loadLight: LoadLightFrame? {
        guard layers.motion == .loadPaths, certifyPaint == nil, strengthenedPaint == nil, let lf = model.lightFlow, let mesh = viewerMesh,
              lf.arrival.count == mesh.flat.vertexCount else { return nil }
        // ★ notes27 (his 11-24): only over the stress map; the band carries each place's stress on the map's own scale, rising to
        // its full colour as the band's centre reaches it (LoadLightFlow.loadFrame)
        guard legendShown, let shares = model.mapShares(for: mesh) else { return nil }
        let f = lf.loadFrame(phase: Float(model.lightPhase), shares: shares)
        return LoadLightFrame(key: Int((model.lightPhase * 100_000).rounded()) * 2 + 1, tints: f.tints, light: f.light)
    }

    /// ★ notes25: the moving view that runs the load (Bend / Break), when the part can move.
    private var motionKind: LoadMotionKind? {
        guard model.hasFlex else { return nil }
        switch layers.motion {
        case .bend?: return .bend
        case .breakIt?: return model.canBreak ? .breakIt : nil
        default: return nil
        }
    }
    /// ★ notes25: this frame of it (built once per selection, cached per frame in the model).
    private var motion: ResultsModel.MotionState? { motionKind.flatMap { model.motionState($0, reduceMotion: reduceMotion) } }
    /// ★ notes25: the colours made on the GPU — the moving view's at its frame's load, and a print file's still view at your load
    /// (each place's share of its limit); nil: the CPU's stress tints as before.
    private var loadRamp: LoadRamp? {
        guard certifyPaint == nil, strengthenedPaint == nil, legendShown, !loadPathActive, layers.motion != .loadPaths else { return nil }
        if let m = motion { return m.ramp }
        return showHistory ? nil : model.stillRamp()
    }

    /// The mesh the viewer shows. When the variant has an optimization history and
    /// stress is off, Play scrubs THROUGH the history keyframes (the real "watch it
    /// carve out"); otherwise it's the final mesh (stress overlay, or the
    /// reveal-scrub fallback for meshes without history).
    /// M7.viz.3 flex is live only when toggled on AND the variant has a displacement
    /// field. While flexing, the stage shows the final variant mesh (not the history
    /// morph) fully formed, wobbling by the displacement.
    private var flexActive: Bool { model.flexOn && model.hasFlex }
    /// M7.viz.4 load-path is live only when toggled on AND the variant has a
    /// displacement field to derive principal directions from. Like flex, it shows
    /// the final mesh fully formed (not the history morph).
    private var loadPathActive: Bool { model.loadPathOn && model.hasLoadPath }
    /// M7.viz.6 "push" scrub: drives the flex deflection at a load-proportional scale.
    /// Only live when the failure surface is on AND the variant has a displacement
    /// field (else the feature degrades to just the number + marker — no scrub).
    private var pushActive: Bool { model.pushActive }
    /// Either flex mechanism displaces the mesh via the same render path (per-vertex
    /// displacement × scale): the viz.3 wobble or the viz.6 push scrub.
    private var deflectionActive: Bool { motion != nil }   // ★ notes25: Bend / Break run the load (ResultsLoadMotion.swift)
    /// Whether Play morphs THROUGH the optimization history (the "watch it carve out")
    /// rather than the reveal-slice fallback. `stressOn` is deliberately NOT a factor
    /// (see `ResultsModel.showsHistoryMorph`): the Stress chip used to fall through to
    /// the slice viewer here, so Play with Stress on sliced instead of morphing. The
    /// morph and the stress overlay now coexist — the tints sample the live keyframe.
    private var showHistory: Bool {
        ResultsModel.showsHistoryMorph(hasHistory: model.hasHistory,
                                       deflectionActive: deflectionActive,
                                       loadPathActive: loadPathActive)
    }
    private var viewerMesh: ViewerMesh? { showHistory ? model.playbackMesh : model.selectedMesh }
    private var viewerReveal: Float { (showHistory || deflectionActive || loadPathActive) ? 1 : Float(model.playT) }

    // MARK: - Load-path FLOW geometry (handoff 070 → Metal)

    /// The comet-arrow tube geometry for THIS frame — the model's comet frames (one per
    /// visible path, animated at the flow clock) extruded to GPU vertices. nil when the
    /// overlay is off / the variant has no curves. Recomputed each tick (that is the
    /// animation); the coordinator re-uploads it every frame.
    private var loadFlowVertices: [Float]? {
        guard loadPathActive else { return nil }
        let frames = model.flowCometFrames(reduceMotion: reduceMotion)
        guard !frames.isEmpty else { return nil }
        var out: [Float] = []
        for f in frames { out.append(contentsOf: CometMesh.build(f)) }
        return out.isEmpty ? nil : out
    }

    /// A per-frame key so the coordinator knows the comet geometry changed (the flow
    /// clock, plus a discriminator for paused param changes).
    private var loadFlowKey: Double { model.flowClock }

    /// The faint full-path guide routes (pos+rgba line list, stride 7), so a path reads
    /// even when its arrow is elsewhere on it. The isolated path is brighter; when all
    /// paths show, every guide is equally faint. nil when the overlay is off.
    private var loadFlowGuides: [Float]? {
        guard loadPathActive else { return nil }
        let polys = model.flowGuidePolylines()
        guard !polys.isEmpty else { return nil }
        let isolate = model.flowIsolate
        let c = ResultsModel.flowColor
        var out: [Float] = []
        for (i, poly) in polys.enumerated() where poly.count >= 2 {
            let a: Float = isolate == nil ? 0.16 : (isolate == i ? 0.55 : 0.05)
            for k in 0..<(poly.count - 1) {
                appendGuideVertex(&out, poly[k], c, a)
                appendGuideVertex(&out, poly[k + 1], c, a)
            }
        }
        return out.isEmpty ? nil : out
    }

    /// Append one guide-line vertex: position + PREMULTIPLIED rgba (the comet pipeline
    /// blends additive, so the emissive contribution is `rgb·a`).
    private func appendGuideVertex(_ out: inout [Float], _ p: SIMD3<Float>,
                                   _ c: SIMD3<Float>, _ a: Float) {
        out.append(p.x); out.append(p.y); out.append(p.z)
        out.append(c.x * a); out.append(c.y * a); out.append(c.z * a); out.append(a)
    }

    /// The body opacity for the current flow body mode (x-ray/stress translucent,
    /// solid opaque); 1 when the overlay is off (the normal opaque draw).
    private var bodyAlpha: Float { layers.xray ? XrayLook.bodyAlpha : 1 }   // ★ 10-28: X-ray is a layer, with any colouring and motion

    /// Per-flat-vertex flex displacement for the selected variant (nil when flex is
    /// off / the variant has no field). Cached in the model, so this is cheap.
    private var flexDisplacements: [Float]? {
        motion?.prep.disp   // ★ notes25: sampled smoothly from the material's own nodes (no tearing), once per selection
    }
    /// The per-frame displacement scale. For the viz.3 wobble it is exaggeration·
    /// amplitude (reduced-motion pins amplitude at 1); for the viz.6 push scrub it is
    /// the load-proportional push exaggeration (a static scrub — no loop).
    private var flexScale: Float {
        motion?.frame.shapeScale ?? 0   // ★ notes25: the computed displacement × the load × the exaggeration
    }

    // MARK: - Stress legend (M7.viz.1 — scaled to material yield)

    /// The Stress chip's drawer: the heatmap legend — names the material and the
    /// yield the scale is keyed to, with the color ramp bar. Green (comfortably below
    /// yield) → red (at/above yield). Slides open beside the Stress chip on the right
    /// rail. Pixels are device QA (the M7 /app/ standard); the copy is headlessly
    /// tested on the model.
    @ViewBuilder private var stressDrawer: some View {
        let legend = model.stressLegend
        VStack(alignment: .leading, spacing: DS.Space.xs) {
            Text(legend.caption)
                .dsStyle(DS.TypeScale.footnote).fontWeight(.semibold)
                .foregroundStyle(DS.Color.textPrimary.color)
            RoundedRectangle(cornerRadius: 3)
                .fill(LinearGradient(colors: Self.rampColors, startPoint: .leading, endPoint: .trailing))
                .frame(width: Self.drawerWidth, height: 7)
            HStack {
                Text(legend.minLabel).dsStyle(DS.TypeScale.caption)
                Spacer()
                Text(legend.maxLabel).dsStyle(DS.TypeScale.caption)
            }
            .foregroundStyle(DS.Color.textSecondary.color)
            .frame(width: Self.drawerWidth)
        }
        .resultsDrawerChrome(width: Self.drawerWidth)
    }

    /// The stress ramp's five design stops as SwiftUI colors — the same
    /// blue→cyan→green→yellow→red gradient ResultsModel.stressColor interpolates.
    private static let rampColors: [Color] = [
        RGBA(28, 60, 170).color, RGBA(0, 170, 220).color, RGBA(60, 190, 110).color,
        RGBA(250, 220, 60).color, RGBA(255, 70, 50).color,
    ]

    // MARK: - Flex control (M7.viz.3 — deflection animation)

    /// The Flex chip's drawer: the exaggeration slider for the flex animation
    /// (50–100×). Under reduced-motion the copy says a static full-deflection frame is
    /// shown, not a loop. Slides open beside the Flex chip on the right rail. Pixels
    /// are device QA (the M7 /app/ standard); the exaggeration math + reduced-motion
    /// path are tested on the model.
    @ViewBuilder private var flexDrawer: some View {
        VStack(alignment: .leading, spacing: DS.Space.xs) {
            HStack(spacing: DS.Space.m) {
                Text("Deflection").dsStyle(DS.TypeScale.footnote).fontWeight(.semibold)
                    .foregroundStyle(DS.Color.textPrimary.color)
                Spacer()
                Text("\(Int(model.flexExaggeration))×").dsStyle(DS.TypeScale.footnote)
                    .fontWeight(.semibold).monospacedDigit()
                    .foregroundStyle(DS.Color.accent.color)
            }
            Slider(value: Binding(get: { model.flexExaggeration },
                                  set: { model.setFlexExaggeration($0) }),
                   in: FlexAnimation.minExaggeration...FlexAnimation.maxExaggeration)
                .frame(width: Self.drawerWidth)
                .tint(DS.Color.accent.color)
            Text(reduceMotion
                 ? "Reduced motion — full deflection"
                 : "Exaggerated \(Int(model.flexExaggeration))× — not to scale")
                .dsStyle(DS.TypeScale.caption)
                .foregroundStyle(DS.Color.textSecondary.color)
                .frame(width: Self.drawerWidth, alignment: .leading)
                .fixedSize(horizontal: false, vertical: true)
        }
        .resultsDrawerChrome(width: Self.drawerWidth)
    }

    // MARK: - Load-path legend (M7.viz.4 — principal-stress-direction key)

    /// The content width for the load-path FLOW controls' folder. Wider than the slim
    /// rail drawers so NO control text wraps — in particular the Motion segmented control
    /// must fit "Serpentine" on one line — while still reading as a compact right-rail
    /// folder, not a full panel.
    private static let flowDrawerWidth: CGFloat = 236

    /// The Load-path chip's drawer (handoff 070 redesign): the "alive" flow's compact
    /// controls — motion style, isolate-a-path, body mode, flow speed, wiggle, and a
    /// reduced-motion (static) toggle. Matches the prototype's Tune panel control set,
    /// squeezed into the existing right-rail chip drawer (not a big floating panel).
    /// Placement/pixels are device QA; the underlying state + curve math are headless.
    @ViewBuilder private var loadPathDrawer: some View {
        VStack(alignment: .leading, spacing: DS.Space.s) {
            Text("Load-path flow").dsStyle(DS.TypeScale.footnote).fontWeight(.semibold)
                .foregroundStyle(DS.Color.textPrimary.color)

            // Mode selector (M7.viz.5): swap which family of curves the SAME comet
            // animation rides — LOAD → hot-spot (the stress field) vs LOAD → anchor (the
            // route to ground). Shown only when the anchor route is available (a tensor
            // field + tagged loads + tagged anchors); otherwise the flow stays the
            // stress-point mode with no toggle.
            if model.hasAnchorFlow {
                drawerLabel("Mode")
                SegmentedGlass(FlowPathMode.allCases.map { .init($0, $0.title) },
                               selection: Binding(get: { model.flowMode },
                                                  set: { model.setFlowMode($0) }))
            }
            // The caption is honest per mode: it depicts a PATH, not a claim force moves
            // in time — the literal Stress chip stays the truthful static readout.
            Text(model.flowMode.caption)
                .dsStyle(DS.TypeScale.caption)
                .foregroundStyle(DS.Color.textSecondary.color)
                .fixedSize(horizontal: false, vertical: true)

            // MODE slot — reserved for the follow-up Stress-point / Anchor selector. Today
            // there is one mode (load → stress point), shown here as a single locked
            // segment so the label + spot are already laid out: the next task swaps this
            // one line for a two-segment `SegmentedGlass` bound to a mode enum, with NO
            // other change to the folder. (Load-path viewer-fixes handoff: slot left on
            // purpose; the anchor mode itself is out of scope here.)
            drawerLabel("Mode")
            modeSlot

            drawerLabel("Motion")
            SegmentedGlass(FlowMotionStyle.allCases.map { .init($0, $0.title) },
                           selection: $model.flowStyle)

            if model.flowCurveCount > 1 {
                drawerLabel("Isolate a path")
                isolatePicker
            }

            drawerLabel("Body")
            SegmentedGlass(FlowBodyMode.allCases.map { .init($0, $0.title) },
                           selection: $model.flowBodyMode)

            drawerLabel("Flow speed")
            HStack(spacing: DS.Space.s) {
                Slider(value: Binding(get: { model.flowSpeed }, set: { model.setFlowSpeed($0) }),
                       in: 0.2...2.5).tint(RGBA(255, 90, 72).color)
                Text(String(format: "%.1f×", model.flowSpeed)).dsStyle(DS.TypeScale.caption)
                    .monospacedDigit().foregroundStyle(DS.Color.textSecondary.color)
                    .frame(width: 30, alignment: .trailing)
            }

            // ★ no Wiggle slider: the arrows never wiggle (his note 2026-10-27)

            Toggle(isOn: $model.flowReducedStatic) {
                Text("Reduced motion (static)").dsStyle(DS.TypeScale.caption)
                    .foregroundStyle(DS.Color.textSecondary.color)
            }
            .toggleStyle(SwitchToggleStyle(tint: RGBA(255, 90, 72).color))
            .padding(.top, DS.Space.xxs)
        }
        .loadPathFolderChrome(width: Self.flowDrawerWidth)
    }

    /// The Mode slot's current control: a single locked segment reading the active mode.
    /// Styled to match `SegmentedGlass` (same inset track + lit selected segment) so when
    /// the follow-up drops a real two-segment selector in, the folder does not reflow. It
    /// is inert today (one mode), so it takes no binding.
    private var modeSlot: some View {
        HStack(spacing: 0) {
            Text("Load → Stress point")
                .dsStyle(DS.TypeScale.body)
                .foregroundStyle(DS.Color.textPrimary.color)
                .lineLimit(1).minimumScaleFactor(0.8)
                .frame(maxWidth: .infinity)
                .padding(.vertical, DS.Space.sm)
                .background {
                    RoundedRectangle(cornerRadius: DS.Radius.segment, style: .continuous)
                        .fill(DS.Color.fillSelected.color)
                }
        }
        .padding(3)
        .background {
            RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous)
                .fill(.black.opacity(0.30))
                .overlay {
                    RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous)
                        .strokeBorder(DS.Color.strokeSubtle.color, lineWidth: 1)
                }
        }
    }

    /// A small uppercase section label inside the flow drawer (prototype `label.h`).
    private func drawerLabel(_ text: String) -> some View {
        Text(text.uppercased())
            .font(.system(size: 9, weight: .bold)).tracking(0.6)
            .foregroundStyle(DS.Color.textTertiary.color)
            .padding(.top, DS.Space.xxs)
    }

    /// The isolate-a-path menu: "All paths" or a single path (index into the curves).
    private var isolatePicker: some View {
        Menu {
            Button("All paths") { model.flowIsolate = nil }
            ForEach(0..<model.flowCurveCount, id: \.self) { i in
                Button("Path \(i + 1)") { model.flowIsolate = i }
            }
        } label: {
            HStack {
                Text(model.flowIsolate.map { "Path \($0 + 1)" } ?? "All paths")
                    .dsStyle(DS.TypeScale.caption).foregroundStyle(DS.Color.textPrimary.color)
                Spacer()
                Image(systemName: "chevron.up.chevron.down").font(.system(size: 9, weight: .semibold))
                    .foregroundStyle(DS.Color.textTertiary.color)
            }
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.m)
            .background(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous)
                .fill(.black.opacity(0.30))
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.field, style: .continuous)
                    .strokeBorder(DS.Color.strokeSubtle.color, lineWidth: 1)))
        }
        .menuStyle(.borderlessButton)
    }

    // MARK: - Hot-spot callout (M7.viz.2 — the single worst-stress point)

    /// A tappable marker framing the highest-stress point on the displayed variant,
    /// with its value + margin (value ÷ yield) so the user is not left hunting the
    /// red zone. Shown only while the stress overlay is on and the point projects in
    /// front of the camera. The located point + value/margin are headlessly tested on
    /// ResultsModel; the marker's placement/look is device QA (the M7 /app/ standard).
    /// ★ B4 (note 14): the open check's places on the part — a ring each, in the check's colour (never a tap target).
    @ViewBuilder private var checkMarkers: some View {
        if let id = openCheck, let c = checks.first(where: { $0.id == id }), !c.places.isEmpty, let proj = projection {
            let tint = (c.kind == .warn ? DS.Color.warning : c.kind == .ok ? DS.Color.okGreen : DS.Color.accent).color
            ZStack {
                ForEach(Array(c.places.enumerated()), id: \.offset) { i, p in
                    if let at = proj.project(SIMD3<Float>(p)) {
                        Circle().strokeBorder(tint, lineWidth: 2.5).background(Circle().fill(tint.opacity(0.2)))
                            .frame(width: 28, height: 28)
                            .background(ResultsChrome.publish("resultsCheckMarker-\(i)"))
                            .position(at)
                    }
                }
            }
            .allowsHitTesting(false)
        }
    }

    @ViewBuilder private var hotSpotMarker: some View {
        // When the failure surface is on, its marker sits at this same point (the
        // failure location IS the hot spot), so defer to it to avoid a double marker.
        if model.stressOn, !model.failureOn, let hs = model.hotSpot, let p = projection?.project(hs.position) {
            let overYield = hs.yieldStrengthMPa > 0 && hs.margin >= 1
            let tint = overYield ? RGBA(255, 70, 50).color : DS.Color.textPrimary.color
            ZStack {
                Button { hotSpotExpanded.toggle() } label: {
                    Circle()
                        .strokeBorder(tint, lineWidth: 2)
                        .background(Circle().fill(tint.opacity(0.18)))
                        .frame(width: 26, height: 26)
                }
                .buttonStyle(.plain)

                if hotSpotExpanded {
                    hotSpotCallout(hs, tint: tint)
                        .fixedSize()
                        .offset(y: -48)   // float the readout above the marker
                }
            }
            .position(p)
        }
    }

    /// The hot spot's readout: "Hot spot" · peak value · margin (value ÷ yield).
    private func hotSpotCallout(_ hs: HotSpot, tint: Color) -> some View {
        VStack(alignment: .leading, spacing: 1) {
            Text("HOT SPOT").font(.system(size: 9, weight: .bold)).tracking(0.6)
                .foregroundStyle(DS.Color.textSecondary.color)
            Text(hs.valueLabel).dsStyle(DS.TypeScale.bodyStrong)
                .foregroundStyle(DS.Color.textPrimary.color)
            Text(hs.marginLabel).dsStyle(DS.TypeScale.footnote).fontWeight(.semibold)
                .foregroundStyle(tint)
        }
        .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.m)
        .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).fill(DS.Surface.panel.color)
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .dsShadow(.panel)
    }

    // MARK: - Failure-load prediction (M7.viz.6 — "push it till it breaks")

    private static let failureRed = RGBA(255, 70, 50).color

    /// The Failure chip's drawer: the ONE honest failure load for this project's fixed
    /// infill (M7.params infill-aware) in the user's units, the honesty caption, and —
    /// when the variant has a displacement field — the "push" scrub (1× → the failure
    /// multiple) that drives the deflection toward failure. Slides open beside the
    /// Failure chip on the right rail. All values are headlessly tested on ResultsModel;
    /// layout is device QA.
    @ViewBuilder private var failureDrawer: some View {
        if let fp = model.failurePrediction {
            VStack(alignment: .leading, spacing: DS.Space.xs) {
                Text("FAILURE LOAD").font(.system(size: 9, weight: .bold)).tracking(0.6)
                    .foregroundStyle(DS.Color.textSecondary.color)
                Text(fp.headline).dsStyle(DS.TypeScale.bodyStrong)
                    .foregroundStyle(model.atFailure ? Self.failureRed : DS.Color.textPrimary.color)
                    .frame(width: Self.drawerWidth, alignment: .leading)
                    .fixedSize(horizontal: false, vertical: true)
                Text(fp.subtitle)
                    .dsStyle(DS.TypeScale.caption)
                    .foregroundStyle(DS.Color.textSecondary.color)
                    .frame(width: Self.drawerWidth, alignment: .leading)
                    .fixedSize(horizontal: false, vertical: true)
                if model.hasFlex { pushControl(fp) }
            }
            .resultsDrawerChrome(width: Self.drawerWidth)
        }
    }

    /// The push scrub: drag 1× (current load) → the failure multiple to drive the part
    /// visibly toward failure. At/above the multiple the copy flips to "Yields here".
    private func pushControl(_ fp: FailurePrediction) -> some View {
        VStack(alignment: .leading, spacing: DS.Space.s) {
            HStack(spacing: DS.Space.m) {
                Text("Push").dsStyle(DS.TypeScale.footnote).fontWeight(.semibold)
                    .foregroundStyle(DS.Color.textPrimary.color)
                Spacer()
                Text(String(format: "%.1f×", model.pushFactor)).dsStyle(DS.TypeScale.footnote)
                    .fontWeight(.semibold).monospacedDigit()
                    .foregroundStyle(model.atFailure ? Self.failureRed : DS.Color.accent.color)
            }
            Slider(value: Binding(get: { model.pushFactor }, set: { model.setPush(factor: $0) }),
                   in: 1...max(1.0001, fp.multiplier))
                .frame(width: Self.drawerWidth)
                .tint(model.atFailure ? Self.failureRed : DS.Color.accent.color)
            // Reads naturally as the user drags: the live load in their units + the
            // current multiple, ramping "1180 lb · 1.4× load" → "1915 lb · 3.0× · YIELDS".
            Text(model.pushReadout(prediction: fp))
                .dsStyle(DS.TypeScale.caption)
                .foregroundStyle(model.atFailure ? Self.failureRed : DS.Color.textSecondary.color)
                .frame(width: Self.drawerWidth, alignment: .leading)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(.top, DS.Space.s)
    }

    /// The failure-point marker: reuses the M7.viz.2 hot-spot marker styling at the
    /// same worst point (the failure location IS the peak-stress point). Turns red with
    /// a "Yields here" callout once the push scrub reaches the failure multiple.
    /// ★ notes25 (C2, C3): placed from the same data that colours the part — a print file's governing place (the weakest strut,
    /// or the solid's weakest voxel), a solid result's first place to reach the top colour — and drawn on the BENT part.
    @ViewBuilder private var failureMarker: some View {
        if let s = motion, s.kind == .breakIt, let at = s.placeShown, let p = projection?.project(at) {
            let tint = s.frame.atTop ? Self.failureRed : DS.Color.accent.color
            ZStack {
                Circle()
                    .strokeBorder(tint, lineWidth: 2)
                    .background(Circle().fill(tint.opacity(s.frame.atTop ? 0.30 : 0.18)))
                    .frame(width: 26, height: 26)
                failureCallout(s, tint: tint)
                    .fixedSize()
                    .offset(y: -48)   // float the readout above the marker
            }
            .background(ResultsChrome.publish("resultsGivesWayMarker"))
            .position(p)
        }
    }

    /// The failure marker's readout: "YIELDS HERE" + the load at which it yields, or —
    /// before failure — the current push load against the failure load.
    private func failureCallout(_ s: ResultsModel.MotionState, tint: Color) -> some View {
        let lines = model.breakMarkerLines(s)   // ★ notes25 C3: "GIVES WAY HERE · 55 kg · 1.34× your load"
        return VStack(alignment: .leading, spacing: 1) {
            Text(lines.title)
                .font(.system(size: 9, weight: .bold)).tracking(0.6)
                .foregroundStyle(DS.Color.textSecondary.color)
            if let load = lines.load {
                Text(load).dsStyle(DS.TypeScale.bodyStrong)
                    .foregroundStyle(s.frame.atTop ? tint : DS.Color.textPrimary.color)
            }
            Text(lines.multiple)
                .dsStyle(DS.TypeScale.footnote).fontWeight(.semibold)
                .foregroundStyle(tint)
        }
        .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.m)
        .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).fill(DS.Surface.panel.color)
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .dsShadow(.panel)
    }

    // MARK: - the variant entry controls (task variant-entry-gating-and-retention)

    // MARK: - Top bar: back · project / Optimized ✓ · See Original · Export

    /// One flex row across the top: navigation + project on the left, Export on the
    /// right. Keeping every top control in a single HStack (rather than two
    /// independent left/right overlays) means a narrow device compresses the row
    /// instead of letting "See Original" and Export overlap. The secondary viz chips
    /// were pulled OUT of here onto the right rail (`vizRail`), which is what freed the
    /// space. Pixels are device QA (the M7 /app/ standard).
    @ViewBuilder private var topBar: some View {
        // ★ B2 (U1, notes 17, 18): the workspace's ONE top-left block, in the same place as on every page ("Optimized ✓"
        // and nothing else: no run time, no machine on the name row)
        if let topLeftBlock {
            topLeftBlock.frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        } else {
            legacyTopBar
        }
    }

    private var legacyTopBar: some View {
        VStack {
            HStack(spacing: DS.Space.m) {
                Button(action: onClose) {
                    Image(systemName: "chevron.left")
                        .font(.system(size: 15, weight: .semibold))
                        .foregroundStyle(DS.Color.textPrimary.color)
                        .frame(width: 42, height: 42)
                        .background(Circle().fill(DS.Surface.bar.color)
                            .overlay(Circle().strokeBorder(DS.Color.textPrimary.opacity(0.12).color, lineWidth: 1)))
                }
                .buttonStyle(.plain)

                HStack(spacing: DS.Space.sm) {
                    Text(model.projectName).dsStyle(DS.TypeScale.bodyStrong)
                        .foregroundStyle(DS.Color.textPrimary.color)
                        .lineLimit(1)
                    Rectangle().fill(DS.Color.textPrimary.opacity(0.15).color).frame(width: 1, height: 14)
                    Text("Optimized ✓").dsStyle(DS.TypeScale.callout)
                        .foregroundStyle(DS.Color.okGreen.color)
                        .fixedSize()
                    // How long the run actually took (handoff 134). Sourced from the
                    // run's own record — the worker's created/started/finished for a
                    // LAN run — so it reads the same whether the results are opened as
                    // the run lands or the next morning after a re-attach. Absent
                    // entirely when the run recorded no duration: no clock is consulted
                    // here, so there is nothing to show but the truth or nothing.
                    if let duration = model.runDurationLabel {
                        Rectangle().fill(DS.Color.textPrimary.opacity(0.15).color).frame(width: 1, height: 14)
                        Text(duration).dsStyle(DS.TypeScale.callout)
                            .foregroundStyle(DS.Color.textSecondary.color)
                            .monospacedDigit()
                            .fixedSize()
                    }
                    // WHICH MACHINE SOLVED IT (bar AJ5). Always shown — there is no
                    // "unknown" state, because `computedRemotely` was always recorded
                    // and `SolvingMachine` is the only thing that reads the pair.
                    Rectangle().fill(DS.Color.textPrimary.opacity(0.15).color).frame(width: 1, height: 14)
                    HStack(spacing: DS.Space.xs) {
                        Image(systemName: model.solvingMachine.symbol)
                            .font(.system(size: 11, weight: .semibold))
                        Text(model.solvingMachine.shortLabel).dsStyle(DS.TypeScale.callout)
                    }
                    .foregroundStyle(DS.Color.textSecondary.color)
                    .fixedSize()
                    .accessibilityElement(children: .combine)
                    .accessibilityLabel(model.solvingMachine.label)
                }
                .padding(.vertical, DS.Space.sm)
                .padding(.horizontal, DS.Space.l)
                .background(Capsule().fill(DS.Surface.bar.color)
                    .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
                // The project capsule is the one flexible element — under width
                // pressure its name truncates (lineLimit 1) while the fixed-size
                // buttons keep their full width, so nothing overlaps.

                // ★ Results redesign (2026-10-27): undo / redo here, as on every page. Original is the capsule's Setup;
                // Smooth is gone; Export sits at the bottom right.
                if let undo {
                    topIcon("arrow.uturn.backward", label: "Undo", enabled: canUndo(), action: undo)
                        .accessibilityIdentifier("results-undo")
                }
                if let redo {
                    topIcon("arrow.uturn.forward", label: "Redo", enabled: canRedo(), action: redo)
                        .accessibilityIdentifier("results-redo")
                }

                // ★ his iPad 2026-10-27: the old "Lattice" button (and its refusal text) is gone from Results — the
                // Lattice stage is reached from the capsule's stage menu.

                Spacer(minLength: DS.Space.m)
            }
            Spacer()
        }
        .padding(DS.Space.xl3)
    }

    private func topIcon(_ symbol: String, label: String, enabled: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol).font(.system(size: 14, weight: .semibold))
                .foregroundStyle((enabled ? DS.Color.textPrimary : DS.Color.textQuaternary).color)
                .frame(width: 42, height: 42)
                .background(Circle().fill(DS.Surface.bar.color).overlay(Circle().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
        .accessibilityLabel(label)
    }

    // MARK: - ★ the redesign's panels (his mockup, approved 2026-10-27)

    var versionRows: [ResultsVersionRow] {
        ResultsVersions.rows(tabs: model.tabs, blocks: model.reportBlocks, requestedVF: { model.requestedVolumeFraction(of: $0) })
    }

    private var selectedRow: ResultsVersionRow? { versionRows.first { $0.tabIndex == model.selectedIndex } }

    /// ★ B4: E1's finishing of the selected version (report "finish"), nil on a result from before E1.
    private var selectedFinish: FinishReport? {
        guard let b = model.reportBlocks, let t = model.selected, let vf = model.requestedVolumeFraction(of: t) else { return nil }
        return b.rows.first { $0.accepted && abs($0.volumeFraction - vf) < 1e-6 }?.finish
    }

    /// The checks for the selected version (one line + one sub-line each).
    var checks: [ResultsCheck] {
        let blocks = model.reportBlocks
        let thin: Int = {
            guard let b = blocks, let t = model.selected, let vf = model.requestedVolumeFraction(of: t) else { return 0 }
            return b.rows.first { $0.accepted && abs($0.volumeFraction - vf) < 1e-6 }?.fragileJoints ?? 0
        }()
        return model.droppedChecks   // ★ R-07: a version the final check on its file refused, named as it was seen
            + ResultsChecks.checks(tab: model.selected, margin: selectedRow?.margin,
                                    required: blocks?.safetyMargin ?? blocks?.strengthen?.marginRequired ?? 1,
                                    safetyMargin: blocks?.safetyMargin, scenarios: model.scenarios(for: model.selected),
                                    thinJoints: thin, bridged: model.selected.map { model.isBridged($0) } ?? false,
                                    pieces: model.selected.flatMap { model.piecesFlag($0) },
                                    finish: selectedFinish,   // ★ B4: E1's finishing
                                    weakest: model.latticeAnswer?.place ?? model.hotSpot.map { SIMD3<Double>($0.position) },
                                    struts: blocks?.latticeFile,   // ★ his ruling 11-17: a new-engine Lattice run's struts
                                    printFile: blocks?.printFile,   // ★ his 11-21: its file, strengthening and layers
                                    answer: model.latticeAnswer,   // ★ notes25 C3: a print file's one strength line
                                    printing: printing)   // ★ notes27: how it prints, in his words
                .map { model.withStrengthenedLegend($0) }   // ★ notes27: its legend when its struts are lit
            + piecesCheck   // ★ release 29 (C, D): pieces that fell off, or that a kept part joins
    }

    // MARK: ★ release 29 (C, D; his ruling 12-08: no refusal by share — he decides by picking the version or not)

    /// The selected version's dropped and joined pieces (its report's `bodies`); nil: none.
    private var selectedPieces: DroppedPieces? { model.selected.flatMap { model.droppedPieces($0) } }

    /// The centred note for them: where each fell off, in plain words, along the part's up as it is drawn.
    private var piecesNote: DroppedPiecesWords.Note? {
        guard let p = selectedPieces, let mesh = viewerMesh, !mesh.bounds.isEmpty else { return nil }
        let up = SIMD3<Double>(printSettle.inverse.act(SIMD3<Float>(0, 1, 0)))
        return DroppedPiecesWords.note(p, partMin: SIMD3<Double>(mesh.bounds.min), partMax: SIMD3<Double>(mesh.bounds.max), up: up)
    }

    /// What fell off, boxed on the version's 3D view (always, while it is shown: no setting).
    private var droppedPaint: FailureSpotPaint.Drawing? {
        guard let p = selectedPieces, !p.dropped.isEmpty, let mesh = viewerMesh, !mesh.bounds.isEmpty else { return nil }
        return FailureSpotPaint.drawing(boxes: p.boxes, partDiagonal: simd_length(mesh.bounds.max - mesh.bounds.min))
    }

    /// Its row among the checks: the title, the grams in all, the note behind its (i), the pieces lit when it opens.
    private var piecesCheck: [ResultsCheck] {
        guard let p = selectedPieces, let n = piecesNote else { return [] }
        return [DroppedPiecesWords.check(p, note: n)]
    }

    /// The note opens by itself the first time a version with pieces is shown — once each, kept in the version's project file
    /// (★ release 29, the reviewer's 12-09 B: a note he closed stays closed after a restart; another version says its own).
    private func sayPieces() {
        guard let p = selectedPieces, let n = piecesNote, let tab = model.selected else { return }
        let key = DroppedPiecesWords.seenKey(variant: tab.variantIndex, p)
        guard model.firstSight?(key) ?? DroppedPiecesWords.firstTime("\(model.projectName)·\(version ?? "")·" + key) else { return }
        AppPopups.shared.help(n.title, n.text)
    }

    /// Bottom left: the streaming pill, a latticed version's mesh state, then the Versions panel.
    private var versionsColumn: some View {
        VStack(alignment: .leading, spacing: DS.Space.s) {
            Spacer()
            streamingChip
            if model.selectedLattice != nil { latticeDetailCaption }
            let rows = versionRows
            ResultsVersionsPanel(rows: rows, selectedTab: model.selectedIndex, open: $versionsOpen, pill: crowded,
                                 pick: { model.select($0) },   // (★ R-a: Compare is the corner's)
                                 version: version,
                                 pickedTab: pickedVariant.flatMap { v in model.tabs.first { $0.variantIndex == v && !$0.isLatticed }?.index },
                                 choose: onPick.map { pick in { t in if let tab = model.tabs.first(where: { $0.index == t }) { pick(tab.variantIndex) } } })
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomLeading)
        .padding([.leading, .top], PageChrome.edge)
        .padding(.bottom, versionsLift)
    }

    /// ★ R-a: the results panel's foot — the page's edge, or 12 pt above the corner where the two would meet (U: nothing
    /// covers a control; the mockup's 11″ portrait overlaps them).
    private var versionsLift: CGFloat {
        guard cornerFrame.width > 0, cornerFrame.minX < PageChrome.edge + 340 + DSParts.cornerGap else { return PageChrome.edge }
        return screenHeight - cornerFrame.minY + DSParts.cornerGap
    }

    /// ★ LOOK PER SCREEN (R-a, mockup #topo-results, §4.18): [Compare] [Details] [Export v7b (.stl)] [⌃], 12 pt apart, 24 pt
    /// from the edges. ⌃: Export all N results · Open in Library.
    @ViewBuilder private var resultsCorner: some View {
        let rows = versionRows
        let exportable = model.tabs.filter { !$0.isLatticed && model.canExport(tab: $0) }.count
        DSCorner(key: "resultsCorner") {
            if rows.filter({ $0.tabIndex != nil }).count >= 2 {
                DSGlassButton("Compare", systemImage: "rectangle.split.2x1", key: "resultsCompare") {
                    compare = ResultsCompareSession(candidates: rows.compactMap(\.tabIndex))
                }
                .accessibilityIdentifier("results-compare")
            }
            DSGlassButton("Details", selected: detailsOpen, key: "resultsDetailsButton") {
                withAnimation(DS.Motion.sheetIn) { detailsOpen.toggle() }
            }
            .accessibilityIdentifier("results-details")
            sendToLatticeButton
        } run: {
            let line = exportLine
            // ★ notes30 (his 11-27): a print file's line is "Turn on manual supports", its (i) beside the button says where
            DSRunButton(exportTitle, subtitle: line,
                        state: model.canExport ? .ready : .disabled(model.exportDisabledReason ?? "Nothing to export"),
                        key: "resultsExport",
                        info: model.canExport && line == ResultsExportCopy.printFileLine ? ResultsExportCopy.supportsInfo : nil,
                        infoTitle: ResultsExportCopy.supportsInfoTitle) { exportFile() }   // ★ notes28 (4c): the 3MF by default (STL in the ⌃)
                .accessibilityLabel(model.canExport ? (model.exportIsStreamed ? "Export STL" : "Export 3MF")
                                    : (model.exportDisabledReason ?? "Export unavailable"))
        } split: {
            // ★ his 11-22 (img 45): the ⌃ opens its own drawer, above the buttons (never over them)
            DSSplitButton(key: "resultsSplitMore", open: model.cornerDrawers.isOpen("resultsSplitMore")) {
                model.cornerDrawers.toggle("resultsSplitMore")
            }
        } above: {
            if model.cornerDrawers.isOpen("resultsSplitMore") {
                VStack(alignment: .trailing, spacing: DSParts.cornerGap) {
                    CornerMoreDrawer(drawers: model.cornerDrawers, key: "resultsSplitMore", items: resultsMoreItems(exportable))
                    exportFailureLine
                }
            } else {
                exportFailureLine
            }
        }
    }

    /// ★ RELEASE 30, STAGE 7 STEP 22 — TEMPORARY (step 21's results screen moves it): "Send to Lattice" on the PICKED shape
    /// (Pick this; `pickedVariant`), its (i) beside it. ★ His 12-10 words: grey until a shape is picked
    /// (`SendToLatticeRule`). It sends that shape to the Lattice stage (`onLattice`, the workspace's `sendToLattice`), whose
    /// own gate says, in a centred pop-up, why one can't go yet. Absent with no `onLattice` (the Lattice stage's own Results).
    @ViewBuilder private var sendToLatticeButton: some View {
        if let send = onLattice {
            let picked = pickedVariant.flatMap { v in model.tabs.first { $0.variantIndex == v && !$0.isLatticed } }
            let on = SendToLatticeRule.enabled(shapePicked: picked != nil)
            HStack(spacing: 0) {
                DSGlassButton(SendToLatticeCopy.title, systemImage: "square.grid.3x3.fill", key: "resultsSendToLattice") {
                    if on, let p = picked { send(p.variantIndex) }
                }
                .disabled(!on)
                .opacity(on ? 1 : 0.45)
                .background { if !on { DSParts.publish("resultsSendToLatticeGrey") } }   // hosted tests: grey
                .accessibilityIdentifier("results-send-to-lattice")
                AppInfoButton(title: SendToLatticeCopy.title, text: SendToLatticeCopy.info, id: "results-send-to-lattice-info")
                    .background(DSParts.publish("resultsSendToLatticeInfo"))
            }
        }
    }

    /// ★ his 11-22 (img 45): the ⌃'s rows — the menu's two (Export all N results · Open in Library).
    private func resultsMoreItems(_ exportable: Int) -> [CornerMoreItem] {
        var items: [CornerMoreItem] = []
        // ★ notes28 (4c, his "an *option* for an stl (via the '^' menu)"): Export is the 3MF; the shape alone as an STL here
        if !model.exportIsStreamed {
            items.append(.action(ResultsExportCopy.stlItem, line: ResultsExportCopy.stlLine, enabled: model.canExport,
                                 id: "results-split-export-stl", info: ResultsExportCopy.stlInfo) { exportSTL() })
        }
        if exportable >= 2 { items.append(.action("Export all \(exportable) results", id: "results-split-export-all") { exportAll() }) }
        // ★ notes27 P6 (his print orientation, SPEC 2d): "Print orientation", the recommendation and Check strength
        if orientation != nil {
            items.append(.action(PrintOrientationWords.drawerItem, id: "results-split-orientation") { startOrientation() })
        }
        items.append(.action("Open in Library", id: "results-split-library") { onClose() })
        if let back = onBackToPath { items.append(.action(CarveResultsWords.reselectCarvedShape, id: "results-split-carve-path") { back() }) }
        return items
    }

    /// The failure the corner says: an STL export's, else the video's.
    private var currentExportFailure: ResultsExportFailure? {
        if let exportFailure { return exportFailure }
        if case let .failed(msg) = videoExport.state { return .video(msg) }
        return nil
    }

    /// ★ B10 (U6, the reviewer's ruling 11-11 08:04Z (2)(a); §4.12 Line): ONE danger line over the corner — the design's
    /// fix-line place (§4.18; the corner sits at the page's foot, so its line is the one just above it) — at most 12 words,
    /// with ONE "Try again" chip. The system's own words are its (i).
    @ViewBuilder private var exportFailureLine: some View {
        if let f = currentExportFailure {
            HStack(spacing: DS.Space.s) {
                Text(f.words).font(.system(size: 12)).foregroundStyle(DS.Color.danger.color).lineLimit(1).fixedSize()
                DSChip(.fix(ResultsExportFailure.retry), key: "resultsExportRetry") { retryExport(f) }
                if !f.detail.isEmpty { InfoTip(key: "resultsExportFailure", text: f.detail, label: "What went wrong") }
            }
            .background(ResultsChrome.publish("resultsExportFailure"))
        }
    }

    private func retryExport(_ f: ResultsExportFailure) {
        switch f {
        case .file: exportMadeFile()   // ★ notes28 (4c); ★ his 11-25: the same file again (never the levels' card)
        case .stl: exportMadeSTL()
        case .stlAll: exportAll()
        case .video:
            videoExport.reset()
            videoExport.export(keyframes: model.keyframes(), name: model.projectName)
        }
    }

    /// "Export v7b (.3mf)": the version and the result's letter. ★ notes28 (4c): a 3MF by default; a worker-streamed latticed
    /// variant is the worker's STL.
    private var exportTitle: String {
        let letter = selectedRow.map { $0.title.components(separatedBy: " · ").first ?? $0.title } ?? ""
        return "Export " + (version ?? "") + letter + (model.exportIsStreamed ? " (.stl)" : " (.3mf)")
    }

    /// What the file is: the print file itself, the latticed part, or one finished shape (smoothed when E1 finished it).
    private var exportLine: String {
        if !model.exportIsStreamed, PrintFileKeep.openFile(exists: model.printFileIdentity) { return ResultsExportCopy.printFileLine }
        return model.exportIsStreamed ? "The latticed part" : selectedFinish != nil ? "One finished shape \u{00B7} smoothed" : "One finished shape"
    }

    /// ★ notes28 (4c): Export's default — a print file's result hands out the print file itself (kept with its version: its
    /// painted supports and print settings); any other result its shape as a 3MF; a worker-streamed latticed variant the
    /// worker's STL, as before.
    private func exportFile() {
        if model.exportIsStreamed { exportSTL(); return }
        // ★ his 11-25: a print file offers its three resolutions first (the one made exports at once, below)
        if offerResolutions(format: nil) { return }
        exportMadeFile()
    }

    /// ★ his 11-25 ("Offer print resolutions when exporting. Full detail vs medium vs coarse."): Export on a print file whose
    /// report gives its levels and whose file is kept here opens ONE centred card (PrintResolutionFlow): the three levels, each
    /// with its resolution line, its size and (not made yet) how long the Mac takes. `format` nil: the made file's own.
    private func offerResolutions(format: String?) -> Bool {
        let facts = model.printResolutions
        guard PrintResolutionFlow.offers(facts, kept: PrintFileKeep.openFile(exists: model.printFileIdentity)), let f = facts else {
            return false
        }
        model.cornerDrawers.close()
        Self.exportAttemptProbe?("resolutions")
        let stl = format == "stl"
        PrintResolutionFlow.shared.open(f, format: format ?? f.madeFormat, stem: model.exportStem(for: model.selected),
                                        exportMade: stl ? { exportMadeSTL() } : { exportMadeFile() })
        return true
    }

    /// The shown result's own file: a print file itself (kept with its version), else its shape as a 3MF.
    private func exportMadeFile() {
        exportFailure = nil
        Self.exportAttemptProbe?("3mf")
        if Self.exportWriteFailsForTests { exportFailure = .file(CocoaError(.fileWriteNoPermission).localizedDescription); return }
        // ★ notes30 (his word 11-26): the print settings he set go into the 3MF (ThreeMFPrintSettings)
        let params = PrintFileKeep.openPrintParams()
        if let kept = PrintFileKeep.openFile(model.printFileIdentity, named: model.exportStem(for: model.selected)) {
            do { try ThreeMFPrintSettings.stamp(kept, params: params) } catch {
                exportFailure = .file(error.localizedDescription)
                return
            }
            stlExportURLs = [kept]
            return
        }
        guard let data = model.exportThreeMFData() else { return }
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(model.exportThreeMFFilename)
        do {
            try data.write(to: url, options: .atomic)
            try ThreeMFPrintSettings.stamp(url, params: params)
            stlExportURLs = [url]
        } catch {
            exportFailure = .file(error.localizedDescription)
        }
    }

    /// ★ The model rises above the Details drawer while it is open (mockup #topo-results-details: "the drawer never covers
    /// it"), by the drawer's share of the page; closed, it comes back down.
    private func liftModel() {
        let f: Float = detailsOpen && screenHeight > 0 ? Float(Swift.min(0.45, drawerHeight / screenHeight)) : 0
        cameraModel.setFrameLift(f)
        Self.frameLiftProbe?(f)
    }

    /// ★ R-a: every solid result's STL into one folder, handed to the share sheet together.
    private func exportAll() {
        exportFailure = nil
        Self.exportAttemptProbe?("all")
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("results-" + UUID().uuidString.prefix(8), isDirectory: true)
        do {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            stlExportURLs = try model.exportAllSTL().map { f in
                let u = dir.appendingPathComponent(f.filename)
                try f.data.write(to: u, options: .atomic)
                return u
            }
        } catch {
            exportFailure = .stlAll(error.localizedDescription)
        }
    }

    /// The right column, under the view cube: "Scenario" + its menu, the view buttons, the checks and Details, Export.
    private var rightColumn: some View {
        VStack(alignment: .trailing, spacing: DS.Space.m) {
            let sc = model.scenarios(for: model.selected)
            ResultsViewModePicker(modes: viewModes, isOn: { layers.isOn($0) },
                                  tap: { layers.tap($0, hasStress: model.hasStress) }, fullScreen: $fullScreen)
            motionBar
            // ★ his note 2026-10-27: the tap-to-explore key sits above Checks, minimised until he opens it — and (10-28) it is
            // there whenever the part wears stress colours: still, bending, breaking or carrying the light
            stressKey
            if let note = ResultsScenarioViews.note(pick: scenarioPick, scenarios: sc,
                                                    ownFields: model.showsOwnFields(of: scenarioPick)) {
                Text(note).font(.system(size: 11, weight: .semibold)).foregroundStyle(DS.Color.warning.color)
                    .multilineTextAlignment(.trailing).frame(width: ResultsChrome.columnWidth, alignment: .trailing)
                    .accessibilityIdentifier("results-scenario-views-note")
            }
            // ★ LOOK PER SCREEN (R-c, mockup #topo-results): "Scenario: Worst case ⌄" beside Checks, top-aligned
            HStack(alignment: .top, spacing: DSParts.cornerGap) {
                if sc.count >= 2 { ResultsScenarioPicker(scenarios: sc, pick: $scenarioPick).padding(.top, 6) }
                ResultsChecksAndDetails(checks: checks, checksOpen: $checksOpen, openCheck: $openCheck, detailsOpen: $detailsOpen,
                                        tab: $detailsTab, versionTitle: selectedRow?.title ?? "",
                                        rows: { model.printing = printing; return model.detailRows($0, version: selectedRow) }, pill: crowded,   // ★ notes27
                                        link: { _ in startOrientation() },   // ★ notes27 P6: the orientation row's "Print orientation"
                                        strengthStated: ResultsChecks.strengthStated(margin: selectedRow?.margin, answer: model.latticeAnswer,
                                                                                     struts: model.reportBlocks?.latticeFile),   // ★ #362
                                        layerStated: model.selected.map { $0.layerShear != .unknown } ?? true,   // ★ #362
                                        flexible: flexible)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topTrailing)
        .padding(.top, PageChrome.gizmoClearance)
        .padding(.trailing, PageChrome.edge)
        .padding(.bottom, cornerFrame.height > 0 ? screenHeight - cornerFrame.minY + DSParts.cornerGap   // ★ R-a: above the corner
                          : PageChrome.edge + DSParts.runHeight + DSParts.cornerGap)
    }

    /// Both corners' full-width bars (340 + 330) and their gutters leave under 160 pt of model between them: pills.
    private var crowded: Bool { screenWidth < 340 + ResultsChrome.columnWidth + 4 * PageChrome.edge + 160 }

    /// The stress at the tapped point — the SAME field value the colour there is painted from.
    private var stressReading: Double? {
        guard let p = stressProbe else { return nil }
        // ★ notes25 C3: a print file's reading is the share of its limit there, at the shown load (what the colour says)
        if model.latticeAnswer != nil { return model.shareOfLimit(at: p, load: stressMultiplier) }
        guard let f = model.selectedStressField else { return nil }
        return Double(f.value(at: p)) * stressMultiplier   // ★ 10-28: the value the colour there shows, at the shown load
    }
    /// ★ 10-28: where the tapped spot is ON SCREEN — on the bent part while it bends ("it should show the BENT part").
    private var stressProbeShown: SIMD3<Float>? {
        guard let p = stressProbe else { return nil }
        guard let s = motion, s.frame.shapeScale != 0 else { return p }
        return p + s.prep.displacement(at: p) * s.frame.shapeScale
    }
    /// ★ His iPad 2026-10-28: the Exaggeration slider (Bend and Break), straight onto the model's one value.
    /// ★ notes25 C1: the slider's 0…1 over 1× … the part's own top (8 % of its longest side), logarithmic.
    private func exaggerationBinding(_ s: ResultsModel.MotionState) -> Binding<Double>? {
        guard s.range.adjustable else { return nil }
        return Binding(get: { s.range.position(of: s.exaggeration) },
                       set: { model.loadMotion.pickExaggeration(s.range.value(at: $0), selection: model.motionSelection) })
    }
    /// What the colours show right now, for the key.
    private var legendNote: String? {
        switch layers.motion {
        case .bend, .breakIt:
            return motion.map { model.motionNote($0) }   // ★ notes25
        case .loadPaths:
            return "The light takes the colour of the stress it passes through"
        default:
            return nil
        }
    }
    @ViewBuilder private var stressKey: some View {
        if legendShown {
            // ★ notes25 (C2, C3): the top colour in plain words — "Yields", or a print file's "Gives way"
            ResultsGiveWayKey(scale: model.latticeAnswer != nil ? .share : .stress(topMPa: model.stressScaleMaxMPa),
                              caption: model.latticeAnswer != nil ? "How close to giving way" : model.stressLegend.caption,
                              note: legendNote, reading: stressReading, minimized: $stressKeyMinimized)
        }
    }

    /// ★ notes27: the tapped value's words — a print file's is its share of the limit there ("62% of its limit"), never MPa.
    nonisolated static func probeText(_ r: Double, share: Bool) -> String {
        share ? String(format: "%.0f%% of its limit", r * 100) : String(format: "%.2f MPa", r)
    }

    /// The tapped point on the model: an arrow and its value, re-projected every frame so it rides the part through an orbit.
    @ViewBuilder private var stressProbeCallout: some View {
        if let p = stressProbeShown, let r = stressReading, let s = projection?.project(p) {
            HStack(spacing: 5) {
                Image(systemName: "arrowtriangle.left.fill").font(.system(size: 11)).foregroundStyle(DS.Color.accent.color)
                Text(Self.probeText(r, share: model.latticeAnswer != nil)).font(.system(size: 13, weight: .semibold)).monospacedDigit()
                    .foregroundStyle(DS.Color.textPrimary.color)
            }
            .padding(.horizontal, 9).padding(.vertical, 6)
            .background(Capsule().fill(DS.Surface.panel.color.opacity(0.95)).overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
            .fixedSize()
            .offset(x: s.x + 8, y: s.y - 15)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
            .allowsHitTesting(false)
            .accessibilityIdentifier("results-stress-probe")
        }
    }

    private var viewModes: [ResultsViewMode] {
        ResultsViewMode.shown(hasStress: model.hasStress, hasDisplacement: model.hasFlex,
                              canBreak: model.canBreak)   // ★ notes25 C3: a print file's governing margin too
    }

    /// One view at a time: Stress colours; none lit is the plain part; X-ray see-through; Load paths, Bend and Break MOVE (his iPad
    /// 2026-10-27), each starting from rest and playing.
    private func applyMotion(_ m: ResultsViewMode?) {
        model.flexOn = m == .bend
        model.setFlexPhase(0)
        // ★ 10-28: the old arrows (comets from the load groups' centres, through a direction field) are retired — the light
        // flow below replaces them
        if model.loadPathOn { model.toggleLoadPath() }
        if m == .loadPaths { model.setLightPhasePosition(0); model.prepareLightFlow() }
        model.failureOn = m == .breakIt
        model.flowReducedStatic = false
        model.loadMotion.restart()   // ★ notes25: Bend / Break's load from the top of its loop
        motionPlaying = true
    }

    /// The open key is exploring (the Lattice key's process).
    private var exploring: Bool { legendShown && !stressKeyMinimized }

    /// The double tap's way out: the reading goes and the key folds back to its pill.
    private func leaveExplore() {
        stressProbe = nil
        withAnimation(DS.Motion.sheetIn) { stressKeyMinimized = true }
    }

    /// ★ His iPad 2026-10-27: under the view buttons, the moving view's Play / Pause and its slider.
    @ViewBuilder private var motionBar: some View {
        switch layers.motion {
        case .bend where model.flexOn:
            // ★ notes25: the load from none to yours, eased, held and back; the slider is one loop
            if let s = motion {
                ResultsMotionBar(title: "Bend", readout: model.bendReadout(s),
                                 alarm: false, playing: $motionPlaying, position: model.loadMotion.position(.bend),
                                 scrub: { model.loadMotion.setPosition($0, .bend) }, exaggeration: exaggerationBinding(s),
                                 exaggerationLabel: LoadMotion.label(s.exaggeration))
            }
        case .loadPaths:
            ResultsMotionBar(title: "Load flow",
                             readout: model.lightFlow != nil ? "the load travelling through the part, as light"
                                 : model.lightFlowBuilding ? "Tracing the load through the part…" : "This run has no load points to start from",
                             alarm: false, playing: $motionPlaying, position: model.lightPhasePosition,
                             scrub: { model.setLightPhasePosition($0) })
        case .breakIt:
            // ★ notes25 C3: from your load (1.00×) to the governing margin, where it gives way at the marked place
            if let s = motion {
                ResultsMotionBar(title: "Break", readout: model.breakReadout(s), alarm: s.frame.atTop,
                                 playing: $motionPlaying, position: model.loadMotion.position(.breakIt),
                                 scrub: { model.loadMotion.setPosition($0, .breakIt) }, exaggeration: exaggerationBinding(s),
                                 exaggerationLabel: LoadMotion.label(s.exaggeration))
            }
        default:
            EmptyView()
        }
    }

    // MARK: - Bottom-right rail: slide-open visualization chips

    /// The compact drawer content width (sliders, ramp, key copy) — the drawers are
    /// deliberately slim so the model viewport stays maximally unobstructed.
    private static let drawerWidth: CGFloat = 150
    /// Bottom inset that lifts the chip cluster clear of the orientation cube, which
    /// occupies the very bottom-right corner (`orientationCorner`): its `xl4` gutter +
    /// the 50pt cube + a gap. Keeps the two right-corner clusters from overlapping.
    private static let cubeClearance: CGFloat = DS.Space.xl4 + 50 + DS.Space.m

    /// A vertical cluster pinned to the BOTTOM-RIGHT, holding the secondary
    /// visualization toggles. Each chip toggles its mode and slides its own compact
    /// drawer open to the LEFT; flex/load-path/failure are mutually exclusive in the
    /// model, so opening one collapses the others (stress can accompany them, as
    /// before — a stress-coloured flex is a real combination). A leading `Spacer` sinks
    /// the chips to the bottom; the bottom inset clears the orientation cube so the two
    /// right-corner clusters never collide. Pixels are device QA.
    private var vizRail: some View {
        VStack(alignment: .trailing, spacing: DS.Space.s) {
            Spacer()
            // Stress — the ramp legend drawer. Only when the variant actually carries a
            // von Mises field to colour: a remote run withholds it (097), so the chip
            // must HIDE, not sit dead and open an empty legend over a body it can't tint.
            // Same data-presence gate the Flex / Load path / Failure chips already use.
            if model.hasStress {
                vizRow(open: model.stressOn, drawer: { stressDrawer }, chip: { stressChip })
            }
            // M7.viz.3 Flex — only when the variant carries a displacement field.
            if model.hasFlex {
                vizRow(open: flexActive, drawer: { flexDrawer }, chip: { flexChip })
            }
            // M7.viz.4 Load path — same displacement-field gate as Flex.
            if model.hasLoadPath {
                vizRow(open: loadPathActive, drawer: { loadPathDrawer }, chip: { loadPathChip })
            }
            // M7.viz.6 Failure — only when the variant has an applied load + peak + yield.
            if model.hasFailurePrediction {
                vizRow(open: model.failureOn, drawer: { failureDrawer }, chip: { failureChip })
            }
            // Constrained smoothing + re-certification — only when a caller wired a
            // SmoothingModel (a declared-loadcase run). The drawer's numbers are the
            // RE-ANALYSED ones (the honesty rule is SmoothingModel's, unit-tested).
            if let sm = smoothing {
                vizRow(open: smoothOpen,
                       drawer: {
                           SmoothingPanel(model: sm,
                                          onExport: { path in stlExportURLs = [URL(fileURLWithPath: path)] },
                                          onClose: { smoothOpen = false })
                       },
                       chip: { smoothChip })
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomTrailing)
        .padding(.horizontal, DS.Space.xl4)   // align the chips' right edge with the cube
        .padding(.bottom, Self.cubeClearance)
        .animation(DS.Motion.sheetIn, value: model.stressOn)
        .animation(DS.Motion.sheetIn, value: model.flexOn)
        .animation(DS.Motion.sheetIn, value: model.loadPathOn)
        .animation(DS.Motion.sheetIn, value: model.failureOn)
        .animation(DS.Motion.sheetIn, value: smoothOpen)
    }

    /// The Smooth rail chip (constrained smoothing + re-certification).
    private var smoothChip: some View {
        vizChip(label: "Smooth", isOn: smoothOpen, action: { smoothOpen.toggle() }) {
            Image(systemName: "wand.and.rays")
        }
    }

    /// One rail row: the chip pinned to the right edge, its drawer sliding out to the
    /// left when `open`. The leading spacer keeps the chip flush-right and lets the
    /// drawer float over the model rather than pushing the chip around.
    private func vizRow<Drawer: View, Chip: View>(
        open: Bool, @ViewBuilder drawer: () -> Drawer, @ViewBuilder chip: () -> Chip) -> some View {
        HStack(alignment: .top, spacing: DS.Space.s) {
            Spacer(minLength: 0)
            if open {
                drawer()
                    .transition(.move(edge: .trailing).combined(with: .opacity))
            }
            chip()
        }
    }

    /// A rail toggle chip — icon + label capsule, accent-tinted when its mode is on.
    /// Matches the app's existing chip language exactly (padding, capsule, accent).
    private func vizChip<Icon: View>(
        label: String, isOn: Bool, action: @escaping () -> Void,
        @ViewBuilder icon: () -> Icon) -> some View {
        // ★ B3 (2026-10-24, his pick): the views are ICON-ONLY, as on the Setup page; the word stays the
        // button's accessibility label (and is what VoiceOver reads).
        Button(action: action) {
            icon()
            .foregroundStyle(DS.Color.textPrimary.color)
            .frame(width: 44, height: 44)
            .background(Capsule().fill(isOn ? DS.Color.accent.opacity(0.28).color : DS.Surface.bar.color)
                .overlay(Capsule().strokeBorder(isOn ? DS.Color.accent.opacity(0.7).color : DS.Color.strokeStrong.color, lineWidth: 1.5)))
        }
        .buttonStyle(.plain)
        .accessibilityLabel(label)
        .accessibilityAddTraits(isOn ? .isSelected : [])
    }

    private var stressChip: some View {
        vizChip(label: "Stress", isOn: model.stressOn, action: { model.toggleStress() }) {
            Circle()
                .fill(AngularGradient(colors: [
                    RGBA(28, 60, 170).color, RGBA(0, 170, 220).color, RGBA(60, 190, 110).color,
                    RGBA(250, 220, 60).color, RGBA(255, 70, 50).color, RGBA(28, 60, 170).color,
                ], center: .center))
                .frame(width: 15, height: 15)
        }
    }

    private var flexChip: some View {
        vizChip(label: "Flex", isOn: model.flexOn, action: { model.toggleFlex() }) {
            Image(systemName: "waveform.path").font(.system(size: 13, weight: .semibold))
        }
    }

    private var loadPathChip: some View {
        vizChip(label: "Load path", isOn: model.loadPathOn, action: { model.toggleLoadPath() }) {
            Image(systemName: "point.topleft.down.to.point.bottomright.curvepath")
                .font(.system(size: 13, weight: .semibold))
        }
    }

    private var failureChip: some View {
        vizChip(label: "Failure", isOn: model.failureOn, action: { model.toggleFailure() }) {
            Image(systemName: "burst").font(.system(size: 13, weight: .semibold))
        }
    }

    /// The Export button — now REAL (EXPORT task): writes a binary STL of the selected
    /// variant and presents the share sheet. STL today; .3mf is planned (lib3mf isn't in
    /// the app build yet), so the label reads ".stl" honestly. Disabled with honest
    /// wording when the selected variant carries no mesh (a cancelled rung). The
    /// `onExport` closure is retained for API compatibility; the export flow is now
    /// self-contained here (the old "arrives in M7.9" toast is dead).
    private var exportButton: some View {
        let enabled = model.canExport
        return Button(action: exportSTL) {
            HStack(spacing: DS.Space.s) {
                Image(systemName: "square.and.arrow.up").font(.system(size: 13, weight: .semibold))
                Text("Export " + (selectedRow.map { $0.title.components(separatedBy: " · ").first ?? $0.title } ?? "") + " (.stl)")
                    .dsStyle(DS.TypeScale.bodyStrong).lineLimit(1)
            }
            .foregroundStyle(.white)
            .frame(width: ResultsChrome.columnWidth, height: 56)
            .background(Capsule().fill(enabled ? DS.Color.accent.color : DS.Color.textTertiary.color))
            .dsShadow(enabled ? .accentGlow : .panel)
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.55)
        .accessibilityLabel(enabled ? "Export STL" : (model.exportDisabledReason ?? "Export unavailable"))
        .background(ResultsChrome.publish("resultsExport"))
    }

    // MARK: - Bottom-left: savings tabs

    private var savingsTabs: some View {
        VStack(alignment: .leading, spacing: DS.Space.sm) {
            Spacer()
            streamingChip   // "optimizing more…" sits right above the variant tabs
            ladderModeCaption   // WHICH ladder these tabs came off (growth-ladder G7)
            if let blocks = model.reportBlocks { RunReportCardsView(blocks: blocks) }   // Flexible (PR #362) H56g: redesign to strengthen (overnight plan 2026-10-25) — the versions' cards + item 47's line
            recommendationCaption  // WHICH OBJECT is recommended, and what it weighs
            if let m = model.reportBlocks?.safetyMargin {   // ★ the safety margin (ruling 2026-10-26 13:12)
                Text(SafetyMargin.builtForLine(m)).dsStyle(DS.TypeScale.caption).fontWeight(.semibold)
                    .foregroundStyle(DS.Color.textSecondary.color).accessibilityIdentifier("built-for")
            }
            ScenarioResultLines(results: model.reportBlocks?.strengthen == nil ? model.scenarioResults : [])   // ★ load scenarios: the worst case named; unheld, one line
            addedMaterialCaption   // the HEADLINE of a growth run: what was added
            massDetailCaption   // honest mesh-vs-voxel mass when they diverge (Open #6)
            latticeDetailCaption   // the latticed object's own mass + where it is
            HStack(alignment: .bottom, spacing: DS.Space.s) {
                ForEach(model.tabs, id: \.index) { tab in
                    let active = tab.index == model.selectedIndex
                    Button { model.select(tab.index) } label: {
                        VStack(alignment: .leading, spacing: DS.Space.xxs) {
                            if tab.isRecommended {
                                Text("RECOMMENDED")
                                    .font(.system(size: 9, weight: .bold)).tracking(0.6)
                                    .foregroundStyle(DS.Color.okGreen.color)
                            }
                            if model.isBridged(tab) { Text(StrengthenText.bridgedBadge).font(.system(size: 9, weight: .bold)).tracking(0.6).foregroundStyle(DS.Color.warning.color) }   // Flexible (PR #362) H56g: redesign to strengthen (overnight plan 2026-10-25) — BRIDGED
                            // THE RUNG'S OTHER OBJECT (task 2026-08-07-lattice-
                            // variants-on-screen). Badged rather than merely
                            // differently-worded, because the two tabs for one rung
                            // otherwise read as a duplicate — and because the
                            // latticed object carries its OWN certification
                            // verdict, which is a separate fact from the rung's.
                            if tab.isLatticed {
                                HStack(spacing: DS.Space.xs) {
                                    Image(systemName: "square.grid.3x3.middle.filled")
                                        .font(.system(size: 9, weight: .bold))
                                    Text("LATTICED")
                                        .font(.system(size: 9, weight: .bold)).tracking(0.6)
                                    if tab.latticeAccepted == false {
                                        Text("· NOT CERTIFIED")
                                            .font(.system(size: 9, weight: .bold))
                                            .tracking(0.6)
                                            .foregroundStyle(DS.Color.warning.color)
                                    }
                                }
                                .foregroundStyle(DS.Color.accent.color)
                            }
                            // "−30%" on a reduction run, "+48%" on a GROWTH one
                            // (task 2026-08-03-growth-ladder). Read on the savings
                            // scale a growth variant renders as "−−48%", which is
                            // both broken and backwards about the thing the user
                            // asked for.
                            Text(tab.headlineLabel)
                                .font(.system(size: active ? 20 : 16, weight: .heavy))
                                .foregroundStyle(active ? DS.Color.accent.color : DS.Color.textPrimary.opacity(0.85).color)
                            Text(tab.subLabel(active: active))
                                .dsStyle(DS.TypeScale.footnote)
                                .foregroundStyle(DS.Color.textSecondary.color)
                            // WHICH MACHINE SOLVED THIS VARIANT (bar AJ5), on the
                            // variant itself and not only on the run bar: this is
                            // where the user is looking when an entry refusal says
                            // "re-run it on a Mac worker", and it is the fact that
                            // tells them whether that advice applies to them.
                            if active {
                                HStack(spacing: DS.Space.xs) {
                                    Image(systemName: model.solvingMachine.symbol)
                                        .font(.system(size: 9, weight: .semibold))
                                    Text(model.solvingMachine.shortLabel)
                                        .dsStyle(DS.TypeScale.caption2)
                                }
                                .foregroundStyle(DS.Color.textQuaternary.color)
                                .accessibilityElement(children: .combine)
                                .accessibilityLabel(model.variantProvenanceLabel)
                            }
                        }
                        .padding(.vertical, active ? DS.Space.ml : DS.Space.m)
                        .padding(.horizontal, active ? DS.Space.xl3 : DS.Space.xl)
                        .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                            .fill(active ? RGBA(24, 28, 40, 0.75).color : RGBA(24, 24, 30, 0.55).color)
                            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                                .strokeBorder(active ? DS.Color.accent.opacity(0.53).color : DS.Color.strokePanel.color, lineWidth: 1)))
                    }
                    .buttonStyle(.plain)
                }
                Spacer()
            }
        }
        // Lifted clear of the bottom-center playbar so the variant cards and the play
        // controls never overlap (they used to share the bottom band). The playbar
        // occupies ~76pt up from the bottom; this keeps the cards above it.
        .padding(.horizontal, DS.Space.xl4)
        .padding(.top, DS.Space.xl4)
        .padding(.bottom, 92)
    }

    /// WHICH LADDER THESE TABS CAME OFF (task 2026-08-03-growth-ladder, bar G7).
    /// Always shown, in both modes: the reduction and growth tabs look identical
    /// and their RECOMMENDATION means the opposite thing in each ("lightest that
    /// passes" vs "smallest addition that passes"), so a screen that leaves the
    /// user to infer the mode from the sign of a percentage is the silent mode
    /// switch this bar exists to close.
    private var ladderModeCaption: some View {
        HStack(spacing: DS.Space.s) {
            Image(systemName: model.ladderMode == .growth
                  ? "arrow.up.circle.fill" : "arrow.down.circle.fill")
                .font(.system(size: 11, weight: .semibold))
            Text(model.ladderModeLine).dsStyle(DS.TypeScale.caption)
                .fixedSize(horizontal: false, vertical: true)
        }
        .foregroundStyle(DS.Color.textSecondary.color)
        .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
        .background(Capsule().fill(DS.Surface.bar.color)
            .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
    }

    /// WHICH OBJECT THE RECOMMENDATION MEANS (task 2026-08-08-lattice-variant-
    /// margin-tolerance, S2(c)).
    ///
    /// Once a rung has two objects, a RECOMMENDED badge on a tab no longer says
    /// what is being recommended: "−47%, 360 g" and "−20%, 215 g latticed" are
    /// different recommendations and the difference is 31 g of plastic. So the
    /// object is named in words, with its mass and its rung, and — when the rung's
    /// other object exists — what that one weighs instead.
    @ViewBuilder private var recommendationCaption: some View {
        if let line = model.recommendationLine {
            HStack(alignment: .top, spacing: DS.Space.s) {
                Image(systemName: "checkmark.seal.fill")
                    .font(.system(size: 11, weight: .semibold))
                    .foregroundStyle(DS.Color.okGreen.color)
                Text(line).dsStyle(DS.TypeScale.caption)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .foregroundStyle(DS.Color.textSecondary.color)
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
            .background(Capsule().fill(DS.Surface.bar.color)
                .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        }
    }

    /// THE HEADLINE OF A GROWTH RUN (task 2026-08-03-growth-ladder, item 5): how
    /// much plastic the selected variant ADDS, and how much of the object about to
    /// be printed was never in the model. PR 285 already computed this split for a
    /// latticed design-box export and buried it in a receipt; on a growth run it is
    /// the answer to the question the user unticked the box to ask, so it goes on
    /// the screen. Hidden entirely on a reduction run — the question was never
    /// asked there, and a zero would answer it wrongly.
    @ViewBuilder private var addedMaterialCaption: some View {
        if let line = model.addedMaterialLine {
            HStack(spacing: DS.Space.s) {
                Image(systemName: "plus.circle.fill").font(.system(size: 11, weight: .semibold))
                Text(line).dsStyle(DS.TypeScale.caption)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .foregroundStyle(DS.Color.textPrimary.color)
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
            .background(Capsule().fill(DS.Surface.bar.color)
                .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        }
    }

    /// The honest mass readout (Open #6): the exported MESH's mass beside the voxel-
    /// count estimate, shown when they diverge beyond 1% (the voxel count runs heavy on
    /// lacy parts) or the mesh isn't watertight (its mass is then an estimate). Within
    /// 1% and watertight, the tab's mass already agrees, so this stays hidden. The
    /// comparison logic is headlessly tested on the model; this caption is device QA.
    @ViewBuilder private var massDetailCaption: some View {
        if let c = model.selectedMassComparison, c.divergesBeyond1Percent || c.meshIsEstimate {
            HStack(spacing: DS.Space.s) {
                Image(systemName: "scalemass").font(.system(size: 11, weight: .semibold))
                Text(c.summary).dsStyle(DS.TypeScale.caption)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .foregroundStyle(DS.Color.textSecondary.color)
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
            .background(Capsule().fill(DS.Surface.bar.color)
                .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        }
    }

    /// THE LATTICED OBJECT'S OWN STORY (task 2026-08-07-lattice-variants-on-screen).
    ///
    /// Shown only while a latticed variant is selected, and it always says three
    /// things: what this object weighs and where that number came from, where its
    /// mesh is and how big, and — the part that matters most — what state its
    /// geometry is in ON THIS DEVICE. A refusal or a failed transfer is stated in
    /// full. It must never quietly become the solid: showing the solid's geometry
    /// under a latticed tab is the substitution that cost the maintainer a night,
    /// and `ResultsModel.selectedMesh` returns nil rather than do it, which leaves
    /// this caption as the only thing on screen explaining the empty viewer.
    @ViewBuilder private var latticeDetailCaption: some View {
        if let provenance = model.latticeMassProvenanceLine {
            VStack(alignment: .leading, spacing: DS.Space.xs) {
                HStack(alignment: .top, spacing: DS.Space.s) {
                    Image(systemName: "scalemass")
                        .font(.system(size: 11, weight: .semibold))
                    Text(provenance).dsStyle(DS.TypeScale.caption)
                        .fixedSize(horizontal: false, vertical: true)
                }
                if let summary = model.latticeGeometrySummary {
                    HStack(alignment: .top, spacing: DS.Space.s) {
                        Image(systemName: "externaldrive.connected.to.line.below")
                            .font(.system(size: 11, weight: .semibold))
                        Text(summary).dsStyle(DS.TypeScale.caption)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
                latticeMeshStateRow
            }
            .foregroundStyle(DS.Color.textSecondary.color)
            .padding(.vertical, DS.Space.s).padding(.horizontal, DS.Space.l)
            .frame(maxWidth: 460, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                .fill(DS.Surface.bar.color)
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall)
                    .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        }
    }

    @ViewBuilder private var latticeMeshStateRow: some View {
        switch model.selectedLatticeMeshState {
        case .idle?:
            Button { model.bringLatticedMeshOver() } label: {
                HStack(spacing: DS.Space.s) {
                    Image(systemName: "arrow.down.circle")
                        .font(.system(size: 11, weight: .semibold))
                    Text("Bring the latticed mesh over to view it")
                        .dsStyle(DS.TypeScale.caption)
                }
                .foregroundStyle(DS.Color.accent.color)
            }
            .buttonStyle(.plain)
        case .transferring(let got, let total)?:
            HStack(spacing: DS.Space.s) {
                ProgressView().controlSize(.small)
                Text(total > 0
                     ? "Transferring \(LatticeMeshBudget.byteLabel(Int(got))) of "
                       + "\(LatticeMeshBudget.byteLabel(Int(total)))…"
                     : "Transferring \(LatticeMeshBudget.byteLabel(Int(got)))…")
                    .dsStyle(DS.TypeScale.caption)
            }
        case .ready(let triangles)?:
            HStack(spacing: DS.Space.s) {
                Image(systemName: "checkmark.circle.fill")
                    .font(.system(size: 11, weight: .semibold))
                Text("Latticed geometry on this device · \(triangles) triangles")
                    .dsStyle(DS.TypeScale.caption)
            }
            .foregroundStyle(DS.Color.okGreen.color)
        case .refused(let reason)?, .failed(let reason)?:
            HStack(alignment: .top, spacing: DS.Space.s) {
                Image(systemName: "exclamationmark.triangle.fill")
                    .font(.system(size: 11, weight: .semibold))
                Text(reason).dsStyle(DS.TypeScale.caption)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .foregroundStyle(DS.Color.warning.color)
        case nil:
            EmptyView()
        }
    }

    // MARK: - Bottom-center: morph media player

    private var mediaPlayer: some View {
        VStack {
            Spacer()
            HStack(spacing: DS.Space.sm) {
                Button {
                    if reduceMotion { model.scrub(to: 1) }   // snap to the formed shape
                    else { model.togglePlay() }
                } label: {
                    Image(systemName: model.playing ? "pause.fill" : "play.fill")
                        .font(.system(size: 12, weight: .bold))
                        .foregroundStyle(DS.Color.background.color)
                        .frame(width: 34, height: 34)
                        .background(Circle().fill(.white))
                }
                .buttonStyle(.plain)

                Slider(value: Binding(get: { model.playT }, set: { model.scrub(to: $0) }), in: 0...1)
                    .frame(width: 150)
                    .tint(DS.Color.accent.color)

                Text(String(format: "0:0%d", min(9, Int((model.playT * 6).rounded(.down)))))
                    .dsStyle(DS.TypeScale.footnote)
                    .foregroundStyle(DS.Color.textSecondary.color)
                    .monospacedDigit()
                    .frame(width: 34)

                downloadButton   // far-right: save the optimization as a video
            }
            .padding(.vertical, DS.Space.xs)
            .padding(.horizontal, DS.Space.m)
            .background(Capsule().fill(DS.Surface.bar.color)
                .overlay(Capsule().strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
            .dsShadow(.panel)
            .padding(.bottom, DS.Space.xl6)
        }
    }

    /// Far-right timeline control: export the optimization playback as a video. A
    /// spinner while encoding; enabled only when the variant has a history.
    @ViewBuilder private var downloadButton: some View {
        if videoExport.isExporting {
            ProgressView().controlSize(.small).tint(DS.Color.accent.color)
                .frame(width: 32, height: 32)
        } else {
            Button {
                videoExport.export(keyframes: model.keyframes(), name: model.projectName)
            } label: {
                Image(systemName: "square.and.arrow.down")
                    .font(.system(size: 14, weight: .semibold))
                    .foregroundStyle(DS.Color.textPrimary.color)
                    .frame(width: 32, height: 32)
            }
            .buttonStyle(.plain)
            .disabled(!model.hasHistory)
            .opacity(model.hasHistory ? 1 : 0.35)
        }
    }

    // MARK: - Bottom-centre: the orientation line (★ B4, note 12)

    /// "Shown as we'd print it" · Show as you placed it, and the confirm it grows into. Only `yours` changes how it prints.
    private func printOrientationLine(_ po: ResultsPrintOrientation) -> some View {
        let v = model.selectedVariantIndex
        return GeometryReader { g in
            let space = g.frame(in: .global)
            let local = orientControls.frames.map { $0.offsetBy(dx: -space.minX, dy: -space.minY) }
            PrintOrientationLine(phase: orientPhase, changes: po.changes(v)) { t in
                let next = orientPhase.after(t)
                if next == .confirm { po.recheck(v) }
                if (next == .yours) != (orientPhase == .yours) { po.choose(v, next == .yours) }
                orientPhase = next
            }
            .background(GeometryReader { s in
                Color.clear.onAppear { orientSize = s.size }.onChange(of: s.size) { orientSize = $0 }
            })
            .frame(width: g.size.width,
                   height: PrintOrientationLayout.bottomY(size: orientSize, viewport: g.size, controls: local), alignment: .bottom)
        }
    }

    /// A version opens on how it prints: his placement if he picked it, ours otherwise.
    private func syncOrientPhase() {
        guard let po = printOrientation else { return }
        orientPhase = po.printsYours(model.selectedVariantIndex) ? .yours : .ours
    }

    // MARK: - Top-right: orientation gizmo (ViewCube), below Export

    /// The liquid-glass orientation widget, pinned to the ABSOLUTE top-right corner —
    /// the SAME size and placement as the workspace (design-overhaul round 2, item 4: one
    /// gizmo, one size, every screen; the old results-300 / below-Export placement is
    /// dead). Export now sits next to "See Original" in the top bar, so the corner is
    /// clear. The viz chips + recommended-orientation cube live BOTTOM-right, the savings
    /// tabs bottom-left, the media player bottom-centre — none reach the top-right cube.
    private var orientationGizmo: some View {
        VStack {
            HStack(alignment: .top, spacing: DS.Space.s) {
                Spacer()
                ViewProjectionPair()   // ★ B2 (note 1): [Orthographic │ Perspective], left of the gizmo, as on every page
                    .padding(.top, (OrientationGizmoView.standardSize - ViewProjectionPair.height) / 2)   // ★ R-a2: as the workspace
                OrientationGizmoView(camera: cameraModel)
                    .closesCornerDrawersOnTouch(model.cornerDrawers)   // ★ his 11-22: a touch on the view cube closes the ⌃'s drawer
                    .background(ResultsChrome.publish("resultsGizmo"))   // ★ notes25 B1: the fix pop-up keeps clear of the cube
            }
            Spacer()
        }
        .padding(.top, PageChrome.gizmoInset)
        .padding(.trailing, PageChrome.gizmoInset)
        .chromeScaled(.topTrailing)   // ★ release 30 (his 12-13 ruling 31 b): at the page's scale, about the page's corner
    }

    // MARK: - Bottom-right: orientation cube + sheet

    private var orientationCorner: some View {
        VStack(alignment: .trailing) {
            Spacer()
            HStack {
                Spacer()
                VStack(alignment: .trailing, spacing: DS.Space.m) {
                    if orientOpen, let v = model.selected { orientationSheet(v) }
                    Button { orientOpen.toggle() } label: {
                        Image(systemName: "cube")
                            .font(.system(size: 20, weight: .regular))
                            .foregroundStyle(DS.Color.textPrimary.color)
                            .frame(width: 50, height: 50)
                            .background(RoundedRectangle(cornerRadius: DS.Radius.control)
                                .fill(orientOpen ? DS.Color.accent.opacity(0.22).color : DS.Surface.bar.color)
                                .overlay(RoundedRectangle(cornerRadius: DS.Radius.control)
                                    .strokeBorder(orientOpen ? DS.Color.accent.opacity(0.6).color : DS.Color.strokePanel.color, lineWidth: 1)))
                    }
                    .buttonStyle(.plain)
                }
            }
        }
        .padding(DS.Space.xl4)
    }

    private func orientationSheet(_ v: ResultVariantVM) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            Text("Recommended orientation").dsStyle(DS.TypeScale.headline)
                .foregroundStyle(DS.Color.textPrimary.color)
            Text(v.orientationSummary)
                .dsStyle(DS.TypeScale.caption)
                .foregroundStyle(DS.Color.textSecondary.color)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.top, DS.Space.xs)

            Divider().overlay(DS.Color.strokeSubtle.color).padding(.vertical, DS.Space.m)

            // Layer shear only — print time omitted (DECISIONS 2026-07-11 (b)).
            VStack(alignment: .leading, spacing: 1) {
                Text("Layer shear").dsStyle(DS.TypeScale.footnote)
                    .foregroundStyle(DS.Color.textQuaternary.color)
                Text(v.layerShear.isLow ? "\(v.layerShear.label) ✓" : v.layerShear.label)
                    .dsStyle(DS.TypeScale.callout)
                    .foregroundStyle(v.layerShear.isLow ? DS.Color.okGreen.color : DS.Color.textPrimary.color)
            }

            // M5.2b advisory (handoff 044): surface the min-feature warning if any.
            if v.minFeatureViolations > 0 {
                Text(v.minFeatureWarning)
                    .dsStyle(DS.TypeScale.footnote)
                    .foregroundStyle(DS.Color.textTertiary.color)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.top, DS.Space.m)
            }
        }
        .padding(DS.Space.xl)
        .frame(width: 280, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).fill(DS.Surface.panel.color)
            .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
        .dsShadow(.panel)
        .transition(.opacity.combined(with: .move(edge: .trailing)))
    }
}

/// The shared chrome for the right-rail drawers: a compact glass panel (tighter
/// padding than the old floating cards) with the standard panel surface, stroke, and
/// shadow. Keeping it in one place makes every drawer read as the same treatment.
private extension View {
    /// `width` is the drawer's CONTENT width (the sliders/ramp/key all share it). The
    /// content is pinned to exactly that width BEFORE the chrome padding, so a drawer is
    /// only ever as wide as its contents + padding — no full-width stretch. This is the
    /// fix for the "drawers stretch nearly the full screen" bug: the Deflection/Failure
    /// drawers contain `HStack { label; Spacer(); value }` rows whose greedy `Spacer`
    /// would otherwise expand the drawer to fill whatever width the rail offered.
    func resultsDrawerChrome(width: CGFloat) -> some View {
        self
            .frame(width: width, alignment: .leading)
            .padding(.vertical, DS.Space.m)
            .padding(.horizontal, DS.Space.l)
            .background(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).fill(DS.Surface.panel.color)
                .overlay(RoundedRectangle(cornerRadius: DS.Radius.panelSmall).strokeBorder(DS.Color.strokePanel.color, lineWidth: 1)))
            .dsShadow(.panel)
            .fixedSize()   // never let an ancestor stretch the finished card
    }

    /// Folder-style chrome for the Load-path drawer. The panel reads as a folder BODY
    /// with a small tab poking up at its top-TRAILING edge — sitting just to the LEFT of
    /// the "Load path" chip the folder hangs from (the maintainer's "folder below the
    /// chip, tab left of it" ask). Same panel surface/stroke/shadow as
    /// `resultsDrawerChrome`, only wider and tab-topped; exact tab placement is device QA.
    func loadPathFolderChrome(width: CGFloat) -> some View {
        let bodyShape = RoundedRectangle(cornerRadius: DS.Radius.panelSmall, style: .continuous)
        // The tab: a short rounded stub the body's top edge overlaps, so it reads as one
        // folder. Trailing-aligned (toward the chip) and inset so it clears the corner.
        // A plain RoundedRectangle (not UnevenRoundedRectangle, which forces a direct
        // SwiftUICore link that the headless SwiftPM test product can't resolve) — its
        // bottom corners sit BEHIND the body, so only the rounded top shows as the tab.
        let tab = RoundedRectangle(cornerRadius: DS.Radius.segment, style: .continuous)
        return self
            .frame(width: width, alignment: .leading)
            .padding(.vertical, DS.Space.m)
            .padding(.horizontal, DS.Space.l)
            .background(alignment: .topTrailing) {
                ZStack(alignment: .topTrailing) {
                    // Tab first (behind), lifted above the body so its top shows as a folder tab.
                    // Height 22 with only ~10pt showing above the body keeps the ~9pt
                    // bottom corner-radius tucked behind the body (no floating pill).
                    tab.fill(DS.Surface.panel.color)
                        .overlay(tab.strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
                        .frame(width: 66, height: 22)
                        .offset(x: -DS.Space.xl2, y: -10)
                    bodyShape.fill(DS.Surface.panel.color)
                        .overlay(bodyShape.strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
                }
            }
            .dsShadow(.panel)
            .fixedSize()   // never let an ancestor stretch the finished folder
    }
}

/// A share sheet for the exported video (UIActivityViewController on iOS; a simple
/// confirmation on macOS, where there is no activity view controller).
#if canImport(UIKit)
struct ShareSheet: UIViewControllerRepresentable {
    let items: [Any]
    func makeUIViewController(context: Context) -> UIActivityViewController {
        UIActivityViewController(activityItems: items, applicationActivities: nil)
    }
    func updateUIViewController(_ vc: UIActivityViewController, context: Context) {}
}
#else
struct ShareSheet: View {
    let items: [Any]
    var body: some View {
        VStack(spacing: DS.Space.m) {
            Text("Video saved").dsStyle(DS.TypeScale.title)
            if let url = items.first as? URL {
                Text(url.lastPathComponent).dsStyle(DS.TypeScale.caption)
                    .foregroundStyle(DS.Color.textSecondary.color)
            }
        }
        .padding(DS.Space.xl3)
    }
}
#endif

/// ★ B10 (U6, the reviewer's ruling 11-11 08:04Z (2)(a)): what failed to export on Results, said in ONE danger line (§4.12:
/// at most 12 words) with one "Try again" chip; the system's own words go in its (i).
public enum ResultsExportFailure: Equatable, Sendable {
    case stl(String), stlAll(String), video(String)
    /// ★ notes28 (4c): the default Export's file (the 3MF).
    case file(String)
    public static let retry = "Try again"
    public var words: String {
        switch self {
        case .stl: return "Couldn\u{2019}t export the STL"
        case .stlAll: return "Couldn\u{2019}t export the STL files"
        case .video: return "Couldn\u{2019}t save the video"
        case .file: return ResultsExportCopy.fileFailed
        }
    }
    public var detail: String {
        switch self { case let .stl(d), let .stlAll(d), let .video(d), let .file(d): return d }
    }
}

/// ResultsScreen's pass-through inputs, by reference (see `ResultsScreen.held`).
final class ResultsScreenInputs {
    let printSource: ResultsPrintSource?
    let flexible: Bool
    let version: String?
    let pickedVariant: Int?
    let onPick: ((Int) -> Void)?
    let onBackToPath: (() -> Void)?
    let takeOpenOn: (() -> Int?)?
    init(printSource: ResultsPrintSource?, flexible: Bool, version: String?, pickedVariant: Int?, onPick: ((Int) -> Void)?,
         onBackToPath: (() -> Void)?, takeOpenOn: (() -> Int?)?) {
        self.printSource = printSource; self.flexible = flexible; self.version = version; self.pickedVariant = pickedVariant
        self.onPick = onPick; self.onBackToPath = onBackToPath; self.takeOpenOn = takeOpenOn
    }
}
