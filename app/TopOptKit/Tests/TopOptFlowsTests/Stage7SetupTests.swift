// Stage7SetupTests — stage 7, steps 16 and 17 (stage-7-app-plan.md, his yes of 2026-12-07).
//
// Step 16, the Setup page: Process (Topology Optimization │ Generative Design), Starts to try (1-5, 3, Generative Design only),
// Member size (Bold 8 mm │ Fine 4 mm), Round tube members (Off │ On), Full strength check (Step ends │ Every frame), Exact shape
// (Picked step only │ Final carve alongside, Topology Optimization only); Quality's Balanced and Fine show their time as an
// estimate. The Plastic (Minimize │ Strengthen) and Generative rows are gone (his fork 2 pick b). Reset all and the project
// fields cover the new rows. An old project keeps decoding `generative` and its Strengthen (`minimizePlastic: false`, the job's
// `loads.redesign`): read, ignored, and it opens as Topology Optimization; a version that RAN with them keeps its label.
// Step 17, the full names: "Topology Optimization" / "Generative Design" in place of the Minimize / Strengthen wording.
//
// Hosted tests have no accessibility tree: what a view SAYS is read from FlexibleSaidKey (`.said` / `.saidWhole`), its controls'
// frames from ChromeKeepOutKey, and every change is a real click through the window.
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
@testable import TopOptFlows
@testable import TopOptKit

// MARK: - the words and the rules (no view)

final class Stage7SetupTests: XCTestCase {

    /// The plan's table ("The settings"), each row's caption word for word.
    static let planCaptions: [TopologySetupRow: String] = [
        .process: "Move plastic, or remove only",
        .starts: "Different starts, different shapes",
        .quality: "More detail takes longer",
        .safetyMargin: "How much stronger than needed",
        .plate: "Which side sits down",
        .calmSurface: "Smooths small surface bumps",
        .memberSize: "Thicker or finer members",
        .roundTubes: "Redraw bars as tubes",
        .fullCheck: "When the full check runs",
        .exactShape: "When steps get finished",
        // ★ step 16 follow-ups (his 12-08 and 12-09 rulings): Soft floor, and the Finish section's Rounded edges
        .softFloor: "Keeps plastic off box walls",
        .roundedEdges: "Curves where it meets box",
    ]

    /// The rows, their order, their captions word for word (at most 5 words) and an (i) each, in positive words.
    func testTheRowsAreThePlansTableWordForWord() {
        XCTAssertEqual(TopologySetupRow.setupPage.map(\.title),
                       ["Process", "Starts to try", "Quality", "Safety margin", "Plate", "Calm surface", "Member size",
                        "Full strength check", "Final shape", "Soft floor", "Round tube members", "Rounded edges"],
                       "★ the plan's table, in its order; ★ step 16 follow-ups: Soft floor ends the main list, and the Finish "
                           + "section holds Round tube members (moved into it) and Rounded edges")
        XCTAssertEqual(TopologySetupRow.finishRows, [.roundTubes, .roundedEdges], "★ the Finish section's rows")
        XCTAssertEqual(TopologySetupRow.finishHeading, "Finish", "★ his 12-08 answer: \u{201C}Yes, Finish\u{201D}")
        for r in TopologySetupRow.setupPage {
            let e = TOSettingsHelp.entry(r)
            XCTAssertEqual(e?.grey, Self.planCaptions[r], "★ \(r.title): the plan's caption, word for word")
            XCTAssertLessThanOrEqual(LatticeCaptions.words(e?.grey ?? ""), 5, "★ \(r.title): at most 5 words")
            XCTAssertFalse(e?.info.isEmpty ?? true, "★ \(r.title) has its (i)")
        }
        for r in TopologySetupRow.stage7Rows {
            let info = (TOSettingsHelp.entry(r)?.info ?? "").lowercased()
            for w in ["can’t", "can't", "don’t", "don't", " not ", "cannot", "never"] {
                XCTAssertFalse(info.contains(w), "★ positive words: \(r.title)'s (i) says “\(w)”")
            }
        }
        // the choices, word for word, and his defaults (plan section E)
        XCTAssertEqual(DesignProcess.allCases.map(\.title), ["Topology Optimization", "Generative Design"])
        XCTAssertEqual(Array(CarveSettings.startsRange), [1, 2, 3, 4, 5])
        XCTAssertEqual(MemberSize.allCases.map(\.title), ["Bold", "Fine"])
        XCTAssertEqual(MemberSize.allCases.map(\.mm), [8, 4], "Bold 8 mm, Fine 4 mm")
        XCTAssertEqual(StrengthCheckFrames.allCases.map(\.title), ["Step ends", "Every frame"])
        XCTAssertEqual(ExactShape.allCases.map(\.title), ["On demand", "Live"])
        XCTAssertEqual(ExactShape.allCases.map(\.rawValue), ["pick", "alongside"], "the plan's carve.exact values")
        let d = CarveSettings()
        XCTAssertEqual(d.process, .topologyOptimization)
        XCTAssertEqual(d.starts, 3)
        XCTAssertEqual(d.memberSize, .bold)
        XCTAssertFalse(d.roundTubes)
        XCTAssertEqual(d.fullCheck, .stepEnds)
        XCTAssertEqual(d.exactShape, .pickedStepOnly)
        // the old rows are gone, with their words
        XCTAssertFalse(TopologySetupRow.allCases.map(\.title).contains("Plastic"), "★ the Plastic row is gone")
        XCTAssertFalse(TopologySetupRow.allCases.map(\.title).contains("Generative"), "★ the Generative row is gone")
        XCTAssertFalse(TOSettingsHelp.glossary.contains("Minimize"), "★ the words' breakdown: no Minimize")
        XCTAssertFalse(TOSettingsHelp.glossary.contains("Strengthen"), "★ … no Strengthen")
        XCTAssertTrue(TOSettingsHelp.glossary.contains("Topology Optimization:"), "★ … the two processes, in full")
        XCTAssertTrue(TOSettingsHelp.glossary.contains("Generative Design:"))
        XCTAssertFalse(TOSettingsSample.offered.contains { $0.setting == "plastic" || $0.setting == "generative" },
                       "★ the sample's pool asks nothing of the gone rows")
    }

    /// Starts to try only for Generative Design; Exact shape only for Topology Optimization; every other row always. RED
    /// CONTROL: the page's whole list holds both.
    func testStartsOnlyForGenerativeDesignAndExactShapeOnlyForTopologyOptimization() {
        let all = Set(TopologySetupRow.setupPage)
        XCTAssertTrue(all.isSuperset(of: [.starts, .exactShape]), "RED CONTROL: the unfiltered list has both")
        let to = TopologySetupRow.page(process: .topologyOptimization), gd = TopologySetupRow.page(process: .generativeDesign)
        XCTAssertFalse(to.contains(.starts), "★ Topology Optimization: no Starts to try")
        XCTAssertTrue(to.contains(.exactShape), "★ Topology Optimization: Exact shape")
        XCTAssertTrue(gd.contains(.starts), "★ Generative Design: Starts to try")
        XCTAssertFalse(gd.contains(.exactShape), "★ Generative Design: no Exact shape")
        XCTAssertEqual(Set(to).symmetricDifference(Set(gd)), [.starts, .exactShape, .softFloor],
                       "★ every other row always (★ step 16 follow-up: Soft floor is Topology Optimization's only)")
        // never on a Settings panel, on either stage
        for topology in [true, false] {
            let panel = TopologySetupRow.visible(protectCount: 1, isStep: true, designBoxDrawn: true, topologyStage: topology)
            XCTAssertTrue(Set(panel).isDisjoint(with: TopologySetupRow.stage7Rows), "★ no stage 7 row on a panel")
        }
    }

    /// Quality's Balanced and Fine show their time as an estimate (his fork 6 pick b); Fast says nothing extra.
    func testBalancedAndFineShowTheirTimeAsAnEstimate() {
        XCTAssertNil(RunQuality.fast.timeEstimate)
        for q in [RunQuality.balanced, .fine] {
            let t = try? XCTUnwrap(q.timeEstimate)
            XCTAssertTrue(t?.contains("estimate") == true, "★ \(q.title): said as an estimate: \(t ?? "nil")")
            XCTAssertLessThanOrEqual(LatticeCaptions.words(t ?? ""), 5, "★ at most 5 words")
        }
        XCTAssertEqual(RunQuality.allCases.map(\.title), ["Fast", "Balanced", "Fine"], "★ all three offered")
    }

    /// ★ A project never vanishes: every stage 7 key decodes when missing or unknown (synthesized Codable would throw). RED
    /// CONTROL: a synthesized twin of the struct throws on the same file.
    func testTheStage7FieldsDecodeWhenMissingOrUnknown() throws {
        struct SynthesizedTwin: Codable { var process: DesignProcess = .topologyOptimization; var starts: Int = 3 }
        let empty = Data("{}".utf8)
        XCTAssertThrowsError(try JSONDecoder().decode(SynthesizedTwin.self, from: empty), "RED CONTROL: synthesized throws")
        XCTAssertEqual(try JSONDecoder().decode(CarveSettings.self, from: empty), CarveSettings(), "★ {} is his defaults")
        let odd = Data(#"{"process":"generative_design","starts":9,"memberSize":"huge","roundTubes":"yes","exactShape":"alongside"}"#.utf8)
        let c = try JSONDecoder().decode(CarveSettings.self, from: odd)
        XCTAssertEqual(c.process, .generativeDesign, "a known value is kept")
        XCTAssertEqual(c.starts, 5, "★ a count past 5 is held to 5")
        XCTAssertEqual(c.memberSize, .bold, "★ an unknown value falls back to its default, alone")
        XCTAssertFalse(c.roundTubes)
        XCTAssertEqual(c.fullCheck, .stepEnds, "a missing key: its default")
        XCTAssertEqual(c.exactShape, .wholePathAlongside)
        // round trip
        let all = CarveSettings(process: .generativeDesign, starts: 1, memberSize: .fine, roundTubes: true,
                                fullCheck: .everyFrame, exactShape: .wholePathAlongside)
        XCTAssertEqual(try JSONDecoder().decode(CarveSettings.self, from: JSONEncoder().encode(all)), all)
    }

    /// Step 17: the Library's words for a version — the Process in full; an old version keeps the label it was made with.
    func testTheLibrarySaysTheProcessAndOldVersionsKeepTheirLabel() {
        func snap(min: Bool?, carve: CarveSettings? = nil) -> ProjectSnapshot {
            ProjectSnapshot(id: UUID(), name: "Bracket", material: "PLA", process: .fdm, modelFileName: "model.stl",
                            originalFileName: "Bracket.stl", savedAt: Date(timeIntervalSince1970: 0), selection: SelectionModel(),
                            force: ForceModel(), minimizePlastic: min, quality: .fast, optimized: true, carve: carve)
        }
        XCTAssertEqual(VersionProcessWords.words(snap(min: nil)), "Topology Optimization", "★ a new version: in full")
        XCTAssertEqual(VersionProcessWords.words(snap(min: nil, carve: CarveSettings(process: .generativeDesign))),
                       "Generative Design")
        XCTAssertEqual(VersionProcessWords.words(snap(min: true)), "Minimize plastic", "★ an old version keeps its label")
        XCTAssertEqual(VersionProcessWords.words(snap(min: false)), "Strengthen", "★ … Strengthen too")
        XCTAssertEqual(LibraryVersionFacts.settings(snap(min: nil, carve: CarveSettings(process: .generativeDesign)))
            .first { $0.0 == "Goal" }?.1, "Generative Design", "★ Details' Goal row")
        // what changed: the Process by name; an old Minimize run and Topology Optimization are the same (nothing he changed)
        let gd = snap(min: nil, carve: CarveSettings(process: .generativeDesign))
        XCTAssertEqual(VersionChanges.between(snap(min: nil), gd).map(\.text), ["Goal: Generative Design"])
        XCTAssertEqual(VersionChanges.between(snap(min: true), snap(min: nil)).map(\.text), [], "★ Minimize → TO: no change")
        XCTAssertEqual(VersionChanges.between(snap(min: false), snap(min: nil)).map(\.text), ["Goal: Topology Optimization"])
        let fine = snap(min: nil, carve: CarveSettings(starts: 5, memberSize: .fine, roundTubes: true, fullCheck: .everyFrame,
                                                       exactShape: .wholePathAlongside))
        XCTAssertEqual(VersionChanges.between(snap(min: nil), fine).map(\.text),
                       ["Starts to try 3 → 5", "Member size: Fine", "Round tube members on", "Full strength check: Every frame",
                        "Final shape: Live"], "★ each stage 7 row by its name")
    }

    /// Step 17's grep (plan: "A grep finds no 'Minimize plastic' or 'Redesign to strengthen' left in a new flow"): the words
    /// live on only where an old version's label or an old result is read (LadderMode, VersionProcessWords) and in the
    /// true-loads report (step 18's).
    func testNoNewFlowSaysMinimizePlasticOrRedesignToStrengthen() throws {
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<3 { u.deleteLastPathComponent() }
        let dir = u.appendingPathComponent("Sources/TopOptFlows")
        let files = try FileManager.default.contentsOfDirectory(atPath: dir.path).filter { $0.hasSuffix(".swift") }
        let oldLabels: Set<String> = ["LadderMode.swift", "CarveSettings.swift"]
        var hits: [String] = []
        for f in files where !oldLabels.contains(f) {
            let lines = try String(contentsOf: dir.appendingPathComponent(f), encoding: .utf8).components(separatedBy: "\n")
            for (n, l) in lines.enumerated() {
                let code = BannedWordsTests.code(l)
                guard !code.trimmingCharacters(in: .whitespaces).hasPrefix("//") else { continue }
                if code.contains("\"Minimize plastic") || code.contains("Redesign to strengthen") || code.contains("\"Minimize\"") {
                    hits.append("\(f):\(n + 1)")
                }
            }
        }
        XCTAssertEqual(hits, [], "★ no new flow says Minimize plastic / Redesign to strengthen")
        XCTAssertGreaterThan(files.count, 100, "premise: the sources were read")
    }
}

// MARK: - old projects (the store and the app, no view)

@MainActor
final class Stage7OldProjectTests: XCTestCase {
    private static let repoRoot: URL = {
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<5 { u.deleteLastPathComponent() }
        return u
    }()
    private static var materialsPath: String { repoRoot.appendingPathComponent("core/src/materials/materials.json").path }
    private static var rulesPath: String { repoRoot.appendingPathComponent("core/src/settings/rules.json").path }
    private static var cubeSTL: URL { repoRoot.appendingPathComponent("core/tests/fixtures/stl/cube_10mm.stl") }

    private var root: URL!
    private var store: ProjectStore!
    private let fm = FileManager.default

    override func setUpWithError() throws {
        root = fm.temporaryDirectory.appendingPathComponent("topopt-stage7-old-\(UUID().uuidString)", isDirectory: true)
        store = ProjectStore(rootDir: root)
    }
    override func tearDownWithError() throws { if let root { try? fm.removeItem(at: root) } }

    /// An old project file as release 28 wrote it (no `carve` key), with its Plastic and Generative, plus the job's own
    /// `"redesign": "strengthen"` key written in by hand (an unknown key must never hide a project).
    private func oldProject(strengthen: Bool, generative: Bool, ran: Bool) throws -> UUID {
        let src = root.appendingPathComponent("import-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: src, withIntermediateDirectories: true)
        let model = src.appendingPathComponent("cube.stl")
        try fm.copyItem(at: Self.cubeSTL, to: model)
        let snap = ProjectSnapshot(id: UUID(), name: "Old cube", material: "PLA", process: .fdm, modelFileName: "model.stl",
                                   originalFileName: "cube.stl", savedAt: Date(timeIntervalSince1970: 100),
                                   selection: SelectionModel(), force: ForceModel(), minimizePlastic: !strengthen,
                                   quality: .fast, optimized: ran ? true : nil, generative: generative ? true : nil)
        try store.save(snap, modelSource: model)
        try fm.removeItem(at: src)
        // the file by hand: the job's redesign key too, and no carve key at all (release 28's bytes)
        let url = root.appendingPathComponent(snap.id.uuidString).appendingPathComponent("project.json")
        var raw = try XCTUnwrap(try JSONSerialization.jsonObject(with: Data(contentsOf: url)) as? [String: Any])
        XCTAssertNil(raw["carve"], "premise: release 28's file has no carve key")
        if strengthen { raw["redesign"] = "strengthen" }
        try JSONSerialization.data(withJSONObject: raw, options: [.sortedKeys]).write(to: url)
        if ran {
            let o = OptimizeOutcome(variants: (0..<2).map { i in
                OptimizeVariant(requestedVolumeFraction: 0.5, achievedVolumeFraction: 0.5, massGrams: 10 + Double(i),
                                supportVolumeVoxels: 0, meshTriangleCount: 1, worstCaseMargin: 2, accepted: true, v3Passes: true,
                                meshVertices: [0, 0, 0, 1, 0, 0, 0, 1, 0], meshIndices: [0, 1, 2])
            }, stoppedOnMargin: false, cancelled: false, acceptedCount: 2, voxelVolumeMM3: 1,
               gridNx: 2, gridNy: 2, gridNz: 2, gridOrigin: .zero, spacing: 1)
            try store.saveResults(try OutcomeCodec.encode(OutcomeCodec.dto(from: o)), id: snap.id)
        }
        return snap.id
    }

    private func app() -> AppModel {
        let a = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath, store: store)
        a.loadMaterials()
        a.library.refresh()
        return a
    }

    private func raw(_ id: UUID) throws -> [String: Any] {
        let url = root.appendingPathComponent(id.uuidString).appendingPathComponent("project.json")
        return try XCTUnwrap(try JSONSerialization.jsonObject(with: Data(contentsOf: url)) as? [String: Any])
    }

    /// An old project with `generative: true` (and its Strengthen, as release 26 needed): listed, opens as Topology
    /// Optimization, sends no Strengthen and no Generative, and its next save writes neither.
    func testAnOldProjectWithGenerativeOnOpensAsTopologyOptimization() throws {
        let id = try oldProject(strengthen: true, generative: true, ran: false)
        XCTAssertTrue(store.loadAll().readable.contains { $0.id == id }, "★ listed: it never vanishes")
        XCTAssertTrue(store.loadAll().unreadable.isEmpty, "★ … and never “Can’t open”")
        XCTAssertEqual(store.snapshot(id: id)?.generative, true, "★ read: the file's own words")
        let a = app()
        a.open(try XCTUnwrap(a.recentProjects.first { $0.id == id }))
        let p = try XCTUnwrap(a.project)
        XCTAssertEqual(p.carve.process, .topologyOptimization, "★ it opens as Topology Optimization")
        XCTAssertEqual(p.carve, CarveSettings(), "★ with his defaults")
        XCTAssertTrue(p.minimizePlastic, "★ its Strengthen is ignored")
        XCTAssertFalse(p.generative, "★ its Generative is ignored")
        let req = try XCTUnwrap(a.makeRunRequest(lattice: false), "a request can be made")
        XCTAssertTrue(req.minimizePlastic, "★ no Strengthen reaches a run")
        XCTAssertFalse(req.generative, "★ no Generative reaches a run")
        a.backHome()
        let saved = try raw(id)
        XCTAssertNil(saved["generative"], "★ never written again (it never ran with it)")
        XCTAssertNil(saved["minimizePlastic"], "★ nor its Plastic")
        XCTAssertNil(saved["carve"], "★ his defaults write no carve key: the same bytes as before")
        XCTAssertEqual(store.snapshot(id: id).map(VersionProcessWords.words), "Topology Optimization")
    }

    /// An old version that RAN with Strengthen (`redesign = strengthen`): it opens as Topology Optimization, keeps the label it
    /// was made with, opening it makes no draft, and its next version is its Process.
    func testAnOldStrengthenVersionOpensAsTopologyOptimizationAndKeepsItsLabel() throws {
        let id = try oldProject(strengthen: true, generative: false, ran: true)
        let a = app()
        try a.library.group(projectName: nil, partIDs: nil)
        XCTAssertEqual(store.snapshot(id: id).map(VersionProcessWords.words), "Strengthen", "premise: an old Strengthen version")
        a.open(try XCTUnwrap(a.recentProjects.first { $0.id == id }))
        let p = try XCTUnwrap(a.project)
        XCTAssertEqual(p.carve.process, .topologyOptimization, "★ it opens as Topology Optimization")
        XCTAssertTrue(p.minimizePlastic, "★ its Strengthen is ignored")
        XCTAssertTrue(try XCTUnwrap(a.makeRunRequest(lattice: false)).minimizePlastic, "★ no Strengthen reaches a run")
        a.backHome()
        XCTAssertEqual(a.library.index.part(containing: id)?.versions.count, 1, "★ opening it is no change: no draft")
        XCTAssertEqual(try raw(id)["minimizePlastic"] as? Bool, false, "★ the version keeps its record")
        XCTAssertEqual(store.snapshot(id: id).map(VersionProcessWords.words), "Strengthen", "★ … and the label it was made with")
        // a change makes the next version: its own Process, never the old label
        a.open(try XCTUnwrap(a.recentProjects.first { $0.id == id }))
        a.project?.carve.process = .generativeDesign
        a.backHome()
        let part = try XCTUnwrap(a.library.index.part(containing: id))
        XCTAssertEqual(part.versions.count, 2, "the change is the next version's")
        let next = try XCTUnwrap(part.versions.first { $0.folderID != id }?.folderID)
        XCTAssertNil(try raw(next)["minimizePlastic"], "★ the next version carries no old Plastic")
        XCTAssertEqual(store.snapshot(id: next).map(VersionProcessWords.words), "Generative Design")
        XCTAssertEqual(store.snapshot(id: id).map(VersionProcessWords.words), "Strengthen", "★ the old one is as it ran")
    }
}

// MARK: - the Setup page on screen (hosted)

@MainActor
final class Stage7SetupHostedTests: XCTestCase {
    final class Said { var words: [String] = []; var flex: [String: CGRect] = [:] }

    override nonisolated func setUp() { super.setUp(); FlexibleSaid.recording = true }
    override nonisolated func tearDown() { FlexibleSaid.recording = false; super.tearDown() }

    /// His A1 pad on Topology: a part, gravity set, no result; the page's words and its shared parts' frames collected.
    private func topology() throws -> (AppBuildHost, ProjectModel, Said) {
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: false)
        let p = r.project
        p.lattice.flexible = nil
        let said = Said()
        let v = WorkspacePlaceholder(model: r.app, project: p)
            .onPreferenceChange(FlexibleSaidKey.self) { said.words = $0 }
            .onPreferenceChange(FlexibleKeepOutKey.self) { said.flex = $0 }
        let h = AppBuildHost(v, size: AppBuildHost.landscape13, test: self)
        h.pump(3)
        return (h, p, said)
    }

    private func openSetup(_ h: AppBuildHost) throws {
        try h.tap("capsuleSetup", "the capsule's Setup", settle: 1.5)
        _ = try h.onScreen("toSettingsPanel", "★ the Setup page's panel")
    }

    /// A real click on a row's segments, at their right end: the last choice.
    private func tapLast(_ h: AppBuildHost, _ row: TopologySetupRow) throws {
        h.scrollIntoSetup("toSettingsRow-\(row.rawValue)")
        let f = try h.onScreen("toSettingsControl-\(row.rawValue)", "\(row.title)'s segments")
        h.click(CGPoint(x: f.maxX - 14, y: f.midY), settle: 0.8)
    }

    /// The page says each row's name, its caption and its choices; the rows follow the Process; every new row's choice is
    /// a real click that lands on the project. RED CONTROL: before the click, Generative Design's own row is absent.
    /// ★ His 12-12 (12i): Runs on is a Mac here, so Exact shape offers both.
    func testTheSetupPageSaysItsRowsAndFollowsTheProcess() throws {
        try runsOn(.worker(name: "Test Mac"))
        let (h, p, said) = try topology()
        try openSetup(h)
        h.pump(0.5)
        XCTAssertEqual(p.carve, CarveSettings(), "premise: his defaults")
        for r in TopologySetupRow.page(process: .topologyOptimization) {
            h.scrollIntoSetup("toSettingsRow-\(r.rawValue)")   // ★ step 16 follow-ups: the last rows run below the fold
            _ = try h.onScreen("toSettingsRow-\(r.rawValue)", "★ \(r.title)'s row")
            XCTAssertTrue(said.words.contains(r.title), "★ the page says \(r.title): \(said.words)")
            XCTAssertTrue(said.words.contains(Stage7SetupTests.planCaptions[r] ?? "?"), "★ … and its caption")
            XCTAssertGreaterThanOrEqual(try h.onScreen("toSettingsRow-\(r.rawValue)", r.title).height, 44, "★ 44 pt tall")
        }
        XCTAssertNil(h.frames.all["toSettingsRow-starts"], "RED CONTROL: Starts to try waits for Generative Design")
        XCTAssertFalse(said.words.contains("Plastic"), "★ no Plastic row")
        XCTAssertFalse(said.words.contains("Generative"), "★ no Generative row")
        for words in ["Topology Optimization \u{2502} Generative Design", "Bold \u{2502} Fine", "Off \u{2502} On",
                      "Step ends \u{2502} Every frame", "On demand \u{2502} Live"] {
            XCTAssertTrue(said.words.contains(words), "★ the choices, word for word: \(words)")
        }
        XCTAssertTrue(said.words.contains("Process: Topology Optimization"), "★ Topology Optimization is chosen")
        // the last choice of each Topology Optimization row, by a real click
        for r in [TopologySetupRow.memberSize, .roundTubes, .fullCheck, .exactShape] { try tapLast(h, r) }
        XCTAssertEqual(p.carve.memberSize, .fine, "★ Member size: Fine")
        XCTAssertTrue(p.carve.roundTubes, "★ Round tube members: On")
        XCTAssertEqual(p.carve.fullCheck, .everyFrame, "★ Full strength check: Every frame")
        XCTAssertEqual(p.carve.exactShape, .wholePathAlongside, "★ Final shape: Live")
        // Generative Design: Starts to try comes, Exact shape goes
        try tapLast(h, .process)
        h.pump(0.5)
        XCTAssertEqual(p.carve.process, .generativeDesign, "★ Process: Generative Design, by a click")
        XCTAssertTrue(said.words.contains("Process: Generative Design"), "★ the page says it")
        _ = try h.onScreen("toSettingsRow-starts", "★ Starts to try, for Generative Design")
        XCTAssertTrue(said.words.contains("1 \u{2502} 2 \u{2502} 3 \u{2502} 4 \u{2502} 5"), "★ its five choices")
        XCTAssertTrue(said.words.contains("Starts to try: 3"), "★ 3 to begin with")
        XCTAssertNil(h.frames.all["toSettingsRow-exactShape"], "★ Exact shape is Topology Optimization's only")
        try tapLast(h, .starts)
        XCTAssertEqual(p.carve.starts, 5, "★ Starts to try: 5, by a click")
        // back to Topology Optimization: Exact shape keeps his pick
        p.carve.process = .topologyOptimization
        h.pump(0.8)
        XCTAssertNil(h.frames.all["toSettingsRow-starts"], "★ Starts to try goes with Generative Design")
        _ = try h.onScreen("toSettingsRow-exactShape", "★ Exact shape is back")
        XCTAssertEqual(p.carve.exactShape, .wholePathAlongside, "★ his pick kept")
    }

    /// ★ His 12-12 (12i, then 14b "agreed"): Runs on this iPad hides the whole Final shape row; a saved "alongside" stays
    /// saved and runs On demand here. No new words.
    func testOnThisIPadTheFinalShapeRowIsHidden() throws {
        // ★ his 12-12 (14b, "agreed"): Runs on this iPad hides the whole Final shape row; a Mac shows it
        XCTAssertFalse(TopologySetupRow.page(process: .topologyOptimization, onThisIPad: true).contains(.exactShape))
        XCTAssertTrue(TopologySetupRow.page(process: .topologyOptimization, onThisIPad: false).contains(.exactShape))
        XCTAssertEqual(TopologySetupRow.page(process: .topologyOptimization, onThisIPad: true),
                       TopologySetupRow.page(process: .topologyOptimization).filter { $0 != .exactShape }, "only that row goes")
        try runsOn(.local)
        let (h, p, said) = try topology()
        p.carve.exactShape = .wholePathAlongside   // an old project's pick
        try openSetup(h)
        h.pump(0.5)
        h.scrollIntoSetup("toSettingsRow-softFloor")   // the row after it
        _ = try h.onScreen("toSettingsRow-softFloor", "the row after Final shape")
        XCTAssertNil(h.frames.all["toSettingsRow-exactShape"], "★ no Final shape row on this iPad")
        XCTAssertFalse(said.words.contains { $0.hasPrefix("Final shape") }, "★ nothing of it said: \(said.words)")
        XCTAssertEqual(p.carve.exactShape, .wholePathAlongside, "hiding it changes nothing saved: a Mac still offers his pick")
        XCTAssertEqual(p.carve.exactShape.runs(onThisIPad: true), .pickedStepOnly, "★ and it runs On demand here")
    }

    /// Runs on, saved where the workspace's Compute reads it (put back after the test).
    private func runsOn(_ choice: ComputeChoice) throws {
        let key = "topopt.computeLocation.v1"
        let saved = UserDefaults.standard.data(forKey: key)
        addTeardownBlock { @MainActor in
            if let saved { UserDefaults.standard.set(saved, forKey: key) } else { UserDefaults.standard.removeObject(forKey: key) }
        }
        UserDefaults.standard.set(try JSONEncoder().encode(choice), forKey: key)
    }

    /// Quality's Balanced and Fine say their time as an estimate, under the row; Fast says nothing more.
    func testBalancedAndFineSayTheirTimeAsAnEstimate() throws {
        let (h, p, said) = try topology()
        try openSetup(h)
        XCTAssertNil(h.frames.all["qualityEstimate"], "RED CONTROL: Fast says no estimate")
        for q in [RunQuality.balanced, .fine] {
            p.quality = q
            h.pump(0.6)
            let line = try h.onScreen("qualityEstimate", "★ \(q.title): the estimate line")
            let row = try h.onScreen("toSettingsRow-quality", "Quality's row")
            XCTAssertTrue(row.insetBy(dx: -1, dy: -1).contains(line), "★ under its own row")
            XCTAssertTrue(said.words.contains(q.timeEstimate ?? "?"), "★ the page says: \(q.timeEstimate ?? "")")
        }
    }

    /// Reset all (asked in place) puts every row back to his defaults: Fast, Topology Optimization, 3 starts, Bold, round tubes
    /// Off, Step ends, Picked step only, Calm surface Off. Real clicks: Reset all, then its red Reset.
    func testResetAllPutsHisDefaultsBack() throws {
        try runsOn(.worker(name: "Test Mac"))   // ★ his 14b: a Mac shows the Final shape row (this iPad hides it)
        let (h, p, said) = try topology()
        p.quality = .fine
        p.carve = CarveSettings(process: .generativeDesign, starts: 5, memberSize: .fine, roundTubes: true, fullCheck: .everyFrame,
                                exactShape: .wholePathAlongside)
        p.calmSurface = CalmSurface(manual: true)
        p.minimizePlastic = false   // (the true-loads report's Strengthen, until step 18)
        try openSetup(h)
        try h.tap("toSettingsResetAll", "Reset all", settle: 0.8)
        let confirm = try XCTUnwrap(said.flex["toSettingsResetConfirm"], "★ Reset all asks in place: \(said.flex.keys.sorted())")
        h.click(CGPoint(x: confirm.midX, y: confirm.midY), settle: 1)
        XCTAssertEqual(p.quality, .fast)
        XCTAssertEqual(p.carve, CarveSettings(), "★ every stage 7 row back to his defaults")
        XCTAssertFalse(p.calmSurface.manual)
        XCTAssertTrue(p.minimizePlastic, "★ and Topology Optimization's run")
        XCTAssertFalse(p.generative)
        _ = try h.onScreen("toSettingsRow-exactShape", "★ the page shows Topology Optimization's rows again")
        XCTAssertNil(h.frames.all["toSettingsRow-starts"])
    }
}
#endif
