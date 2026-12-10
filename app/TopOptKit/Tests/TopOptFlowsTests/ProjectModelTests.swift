// Headless macOS tests for M7.x-persist-a: the workspace's working state
// (mesh + selection groups + force/gravity + run) now lives in a ProjectModel
// OWNED by AppModel, so it survives navigating away from the workspace and back.
// These drive that persistence through the real AppModel + committed fixtures.

import XCTest
import TopOptKit
@testable import TopOptFlows

@MainActor
final class ProjectModelTests: XCTestCase {

    private static let repoRoot: URL = {
        var u = URL(fileURLWithPath: #filePath)
        for _ in 0..<5 { u.deleteLastPathComponent() }
        return u
    }()
    private static func core(_ rel: String) -> String { repoRoot.appendingPathComponent("core/\(rel)").path }
    private static var materialsPath: String { core("src/materials/materials.json") }
    private static var rulesPath: String { core("src/settings/rules.json") }
    private static var cubeSTL: String { core("tests/fixtures/stl/cube_10mm.stl") }

    /// Isolated per-test store so persist-b writes never touch Application Support.
    private var tempDir: URL!
    override func setUpWithError() throws {
        tempDir = FileManager.default.temporaryDirectory
            .appendingPathComponent("topopt-projectmodel-tests-\(UUID().uuidString)", isDirectory: true)
    }
    override func tearDownWithError() throws {
        if let tempDir { try? FileManager.default.removeItem(at: tempDir) }
    }

    /// Import a model + open a workspace project, returning (model, project, recent).
    private func openedProject() throws -> (AppModel, ProjectModel, RecentProject) {
        let m = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                         store: ProjectStore(rootDir: tempDir))
        m.loadMaterials()
        m.newTopOpt()
        m.selectMaterial("PLA")
        XCTAssertTrue(m.importFile(atPath: Self.cubeSTL, displayName: "Bracket.stl"))
        m.continueToWorkspace()
        let project = try XCTUnwrap(m.project)
        let recent = try XCTUnwrap(m.recentProjects.first)
        return (m, project, recent)
    }

    // MARK: - the bug: state must survive navigation

    func testWorkspaceStateSurvivesHomeAndBack() throws {
        let (m, project, recent) = try openedProject()

        // Simulate a workspace setup: gravity + an anchor group + a load group.
        project.force.setGravity(faceNormal: SIMD3<Float>(0, -1, 0), face: 1)
        let anchor = project.selection.addGroup()
        project.selection.pickFace(10)
        project.force.makeAnchor(anchor)
        let load = project.selection.addGroup()
        project.selection.pickFace(20)
        project.force.makeLoad(load)
        project.force.setWeight(load, kg: 4.2)

        // Leave the workspace for Home, then reopen the project from the recents grid.
        m.backHome()
        XCTAssertEqual(m.screen, .home)
        m.open(recent)
        XCTAssertEqual(m.screen, .workspace)

        let restored = try XCTUnwrap(m.project)
        XCTAssertTrue(restored === project, "the exact same ProjectModel is restored")
        XCTAssertTrue(restored.force.gravityIsSet, "gravity survived")
        XCTAssertEqual(restored.selection.groups.count, 2, "both groups survived")
        XCTAssertTrue(restored.force.kind(for: anchor).isAnchor)
        XCTAssertTrue(restored.force.kind(for: load).isLoad)
        XCTAssertEqual(restored.selection.groups.map(\.id).sorted(by: { $0.uuidString < $1.uuidString }),
                       [anchor, load].sorted(by: { $0.uuidString < $1.uuidString }))
    }

    func testNewImportStartsAFreshEmptyProject() throws {
        let (m, first, _) = try openedProject()
        first.force.setGravity(faceNormal: SIMD3<Float>(0, -1, 0), face: 1)
        _ = first.selection.addGroup()

        // A brand-new import → a distinct project with empty state.
        m.newTopOpt()
        m.selectMaterial("PLA")
        XCTAssertTrue(m.importFile(atPath: Self.cubeSTL, displayName: "Other.stl"))
        m.continueToWorkspace()
        let second = try XCTUnwrap(m.project)

        XCTAssertFalse(second === first, "a new import is a new project")
        XCTAssertFalse(second.force.gravityIsSet, "fresh project has no gravity")
        XCTAssertTrue(second.selection.groups.isEmpty, "fresh project has no groups")
        // The first project is still intact in the recents grid.
        XCTAssertTrue(first.force.gravityIsSet)
    }

    // MARK: - project construction

    func testProjectBuildsViewerMeshFromImport() throws {
        let (_, project, _) = try openedProject()
        XCTAssertNotNil(project.viewerMesh, "the render mesh is built from the import at project creation")
        XCTAssertEqual(project.material, "PLA")
        XCTAssertEqual(project.importedFile?.name, "Bracket.stl")
    }

    func testMakeRunRequestReadsFromProject() throws {
        let (m, project, _) = try openedProject()
        XCTAssertEqual(try XCTUnwrap(m.makeRunRequest()).resolution, 64)  // default Fast
        project.quality = .fine
        let req = try XCTUnwrap(m.makeRunRequest())
        XCTAssertEqual(req.material, "PLA")
        XCTAssertEqual(req.resolution, 128)                              // Fine → 128³
        XCTAssertEqual(req.projectName, "Bracket")   // extension dropped
        XCTAssertTrue(req.modelPath.hasSuffix("cube_10mm.stl"))
    }

    func testLegacyRecentWithoutLiveProjectOpensEmpty() throws {
        // A recent not created this launch (no live project) opens an empty
        // workspace for its material — the seam M7.x-persist-b will fill from disk.
        let m = AppModel(materialsPath: Self.materialsPath, store: ProjectStore(rootDir: tempDir))
        m.loadMaterials()
        let recent = RecentProject(name: "From Last Launch", materialName: "PETG", process: .fdm)
        m.open(recent)
        let project = try XCTUnwrap(m.project)
        XCTAssertEqual(project.material, "PETG")
        XCTAssertNil(project.importedMesh)
        XCTAssertNil(project.viewerMesh)
    }

    // MARK: - load case (the real forces fed to the solver)

    func testLoadCaseAssemblesAnchorsAndLoads() throws {
        let (_, project, _) = try openedProject()
        project.force.setGravity(faceNormal: SIMD3<Float>(0, 0, -1), face: 1)  // model down = −Z
        let anchor = project.selection.addGroup()
        project.selection.pickFace(10)
        project.force.makeAnchor(anchor)
        let load = project.selection.addGroup()
        project.selection.pickFace(20)
        project.force.makeLoad(load)             // default: gravity direction
        project.force.setWeight(load, kg: 3.0)

        let lc = project.loadCase()
        XCTAssertEqual(lc.anchorFaceIDs, [10])
        XCTAssertEqual(lc.loadGroups.count, 1)
        XCTAssertEqual(lc.loadGroups[0].faceIDs, [20])
        // A gravity load points along the MODEL gravity (−Z), magnitude kgf → N.
        let mag = 3.0 * ForceModel.gravityAccel
        XCTAssertEqual(lc.loadGroups[0].force.z, -mag, accuracy: 1e-2)
        XCTAssertEqual(lc.loadGroups[0].force.x, 0, accuracy: 1e-3)
        // Build direction = −gravity = +Z.
        XCTAssertEqual(lc.buildDirection.z, 1, accuracy: 1e-5)
    }

    /// ★ RE-PINNED (stage 7 step 16, his fork 2 pick b; plan section C "What old saved projects open as"): the Plastic row is
    /// gone and a project opens as Topology Optimization, so an un-run project's old Strengthen does NOT survive a relaunch;
    /// the Setup page's stage 7 rows do. Was: "the toggle survives relaunch" (minimizePlastic false came back false).
    func testMinimizePlasticPersistsAcrossReload() throws {
        let (m, project, recent) = try openedProject()
        project.force.setGravity(faceNormal: SIMD3<Float>(0, -1, 0), face: 1)
        project.minimizePlastic = false
        project.quality = .fine
        project.carve = CarveSettings(process: .generativeDesign, starts: 4, memberSize: .fine, roundTubes: true,
                                      fullCheck: .everyFrame, exactShape: .wholePathAlongside)
        m.backHome()   // autosave to disk

        // A brand-new AppModel over the same store reloads the snapshot.
        let m2 = AppModel(materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                          store: ProjectStore(rootDir: tempDir))
        let recent2 = try XCTUnwrap(m2.recentProjects.first(where: { $0.id == recent.id }))
        m2.open(recent2)
        let restored = try XCTUnwrap(m2.project)
        XCTAssertTrue(restored.minimizePlastic, "★ the old Plastic is ignored: it opens as Topology Optimization's run")
        XCTAssertEqual(restored.carve, CarveSettings(process: .generativeDesign, starts: 4, memberSize: .fine, roundTubes: true,
                                                     fullCheck: .everyFrame, exactShape: .wholePathAlongside),
                       "★ the stage 7 rows survive relaunch")
        XCTAssertEqual(restored.quality, .fine, "the resolution/quality survives relaunch")
    }

    func testRenameAndMaterialChangeUpdateProjectAndRecents() throws {
        let (m, project, recent) = try openedProject()
        m.renameCurrentProject(to: "  Wall Bracket v4  ")
        XCTAssertEqual(project.name, "Wall Bracket v4")   // trimmed
        XCTAssertEqual(m.recentProjects.first(where: { $0.id == recent.id })?.name, "Wall Bracket v4")
        m.renameCurrentProject(to: "   ")                 // blank ignored
        XCTAssertEqual(project.name, "Wall Bracket v4")

        // Material change within the category (openedProject imports as PLA / FDM).
        let other = m.materials(for: project.process).first { $0.name != project.material }?.name
        let picked = try XCTUnwrap(other, "need a second FDM material to switch to")
        m.setCurrentProjectMaterial(picked)
        XCTAssertEqual(project.material, picked)
        XCTAssertEqual(m.recentProjects.first(where: { $0.id == recent.id })?.materialName, picked)
    }

    func testMakeRunRequestCarriesLoadCaseAndFlag() throws {
        let (m, project, _) = try openedProject()
        project.force.setGravity(faceNormal: SIMD3<Float>(0, 0, -1), face: 1)
        let anchor = project.selection.addGroup()
        project.selection.pickFace(10)
        project.force.makeAnchor(anchor)
        let load = project.selection.addGroup()
        project.selection.pickFace(20)
        project.force.makeLoad(load)
        project.minimizePlastic = false

        let req = try XCTUnwrap(m.makeRunRequest())
        XCTAssertEqual(req.anchorFaceIDs, [10])
        XCTAssertEqual(req.loadGroups.count, 1)
        XCTAssertEqual(req.loadGroups.first?.faceIDs, [20])
        XCTAssertFalse(req.minimizePlastic)
    }
}
