// Headless macOS unit tests for the TopOptKit Swift/C++ bridge (ROADMAP M7.1).
// These are the M7 verification standard for /app/ core-bridge code: `xcodebuild
// test` on this package, run on the maintainer's Mac (raw output in the handoff)
// — /app/ is not covered by Linux CI. They exercise the wrapper end to end
// against the committed core fixtures, so they would fail if the bridge returned
// stubbed data or the wiring to the core were broken.
import XCTest
import simd
@testable import TopOptKit

final class TopOptKitTests: XCTestCase {

    // Repo paths resolved from this source file: .../app/TopOptKit/Tests/
    // TopOptKitTests/TopOptKitTests.swift -> up 5 -> repo root.
    private static let repoRoot: URL = {
        var u = URL(fileURLWithPath: #filePath)
        for _ in 0..<5 { u.deleteLastPathComponent() }
        return u
    }()
    private static func core(_ rel: String) -> String {
        repoRoot.appendingPathComponent("core/\(rel)").path
    }
    private static var materialsPath: String { core("src/materials/materials.json") }
    private static var rulesPath: String { core("src/settings/rules.json") }
    private static var cubeSTL: String { core("tests/fixtures/stl/cube_10mm.stl") }
    private static var brokenSTL: String { core("tests/fixtures/stl/broken_open_cube.stl") }
    private static var lbracketSTEP: String { core("tests/fixtures/demo/l-bracket.step") }
    // The mesh-repair evidence fixtures (handoff 2026-07-24-mesh-repair): each
    // one is a deliberately-defective bracket that exercises one branch of the
    // importer's repair-or-refuse decision through the REAL bridge.
    private static func repairFixture(_ name: String) -> String {
        repoRoot.appendingPathComponent(
            "docs/handoffs/evidence/2026-07-24-mesh-repair/\(name)").path
    }

    // MARK: liveness

    func testCoreVersionNonEmpty() {
        XCTAssertFalse(TopOptKit.coreVersion.isEmpty)
    }

    // MARK: materials

    func testLoadMaterials() throws {
        let mats = try TopOptKit.loadMaterials(path: Self.materialsPath)
        XCTAssertEqual(mats.count, 13)   // PA6 joined the library (76ded9eb, release 26)
        let pla = try XCTUnwrap(mats.first { $0.name == "PLA" })
        XCTAssertEqual(pla.youngsModulusMPa, 3500)
        XCTAssertEqual(pla.family, "fdm")
        XCTAssertTrue(mats.contains { $0.name == "Resin_Standard" && $0.family == "resin" })
        // Deterministic (name-sorted) order from the core.
        XCTAssertEqual(mats.map(\.name), mats.map(\.name).sorted())
    }

    func testLoadMaterialsMissingFileThrows() {
        XCTAssertThrowsError(try TopOptKit.loadMaterials(path: "/no/such/materials.json"))
    }

    // MARK: import

    func testImportCubeSTL() throws {
        let mesh = try TopOptKit.importMesh(path: Self.cubeSTL)
        XCTAssertEqual(mesh.triangleCount, 12)   // a box is 12 triangles
        XCTAssertEqual(mesh.vertexCount, 8)      // welded to 8 corners
        XCTAssertEqual(mesh.indices.count, mesh.triangleCount * 3)
        XCTAssertEqual(mesh.vertices.count, mesh.vertexCount * 3)
        XCTAssertTrue(mesh.watertight)

        // Handoff 134 CHANGED THIS ASSERTION. An STL used to arrive with no
        // faces at all (`faceIDs.isEmpty`), which made it inert: every tap
        // missed and nothing downstream could be selected. It now arrives with
        // MANUFACTURED pseudo-faces from the core's dihedral segmenter — one
        // per side of the cube — carrying the same contract a STEP B-rep face
        // does.
        XCTAssertEqual(mesh.faceCount, 6)
        XCTAssertEqual(mesh.faceIDs.count, mesh.triangleCount)
        XCTAssertTrue(mesh.pseudoFaces)
        XCTAssertEqual(Set(mesh.faceIDs).count, 6)
        // Every side is planar, and the per-face geometry the clearance/protect
        // features read is populated for a mesh import too.
        XCTAssertEqual(mesh.faceGeometry.count, 6)
        XCTAssertTrue(mesh.faceGeometry.allSatisfy { $0.kind == .plane })
    }

    func testImportBrokenSTLIsRefusedWithADiagnosis() throws {
        // Handoff 134 CHANGED THIS CONTRACT. `importMesh` used to return an open
        // mesh with `watertight == false` and leave the caller to notice. It now
        // REFUSES it, because Phase 1 imports clean closed meshes and a
        // half-imported open shell has no inside to optimize.
        XCTAssertThrowsError(try TopOptKit.importMesh(path: Self.brokenSTL)) { err in
            XCTAssertTrue("\(err)".contains("open"))
        }
        // ...and the structured verdict behind the refusal sheet is available
        // without throwing, so the app can explain rather than just fail.
        let d = try TopOptKit.inspectPart(path: Self.brokenSTL)
        XCTAssertTrue(d.checked)
        XCTAssertFalse(d.acceptable)
        XCTAssertEqual(d.defects, [.openBoundary])
        XCTAssertGreaterThan(d.boundaryEdges, 0)
    }

    // MARK: mesh repair through the real bridge (the app's actual import path)

    // A mesh whose only defect is stacked coincident facets (the #1 cause of a
    // "N edges shared by 3+" refusal on a CAD-exported STL) must REPAIR and
    // import, not refuse. This is the exact bridge call `AppModel.pickedFile`
    // makes, run against the committed fixture and the fresh vendored core.
    func testDuplicateFacetMeshRepairsAndImports() throws {
        let path = Self.repairFixture("bracket_duplicate_facets.stl")
        let d = try TopOptKit.inspectPart(path: path)
        XCTAssertTrue(d.checked)
        XCTAssertTrue(d.acceptable, "duplicate facets are unambiguously removable")
        XCTAssertTrue(d.defects.isEmpty)
        XCTAssertGreaterThan(d.removedDuplicateTriangles, 0,
                             "the redundant facets must be reported, not hidden")
        XCTAssertTrue(d.didRepair)
        // ...and it actually imports (importMesh throws on refusal).
        let mesh = try TopOptKit.importMesh(path: path)
        XCTAssertTrue(mesh.watertight)
        XCTAssertGreaterThan(mesh.faceCount, 0)
    }

    // A mesh with a genuinely small hole must be capped and imported, and the
    // fill must be reported (the user's geometry was changed).
    func testSmallHoleMeshRepairsAndImports() throws {
        let path = Self.repairFixture("bracket_small_hole.stl")
        let d = try TopOptKit.inspectPart(path: path)
        XCTAssertTrue(d.acceptable, "a small hole is within the conservative fill bound")
        XCTAssertGreaterThan(d.filledHoles, 0, "the cap must be reported to the app")
        XCTAssertTrue(d.didRepair)
        let mesh = try TopOptKit.importMesh(path: path)
        XCTAssertTrue(mesh.watertight)
    }

    // The RR2Bracket case: an edge where three or more surfaces genuinely meet,
    // surviving duplicate removal. This one is CORRECTLY refused, and the reason
    // must name the real defect — non-manifold edges — not a stale generic note.
    func testAmbiguousJunctionIsRefusedWithTheRealReason() throws {
        let path = Self.repairFixture("bracket_ambiguous_junction.stl")
        let d = try TopOptKit.inspectPart(path: path)
        XCTAssertFalse(d.acceptable)
        XCTAssertTrue(d.defects.contains(.nonManifoldEdges),
                      "the refusal must name the ambiguous junction, not a generic hole")
        XCTAssertGreaterThan(d.nonManifoldEdges, 0)
        XCTAssertThrowsError(try TopOptKit.importMesh(path: path)) { err in
            XCTAssertTrue("\(err)".contains("non-manifold"))
        }
    }

    // A wall-sized opening is beyond the safe fill bound: the importer caps what
    // it safely can and still refuses, naming the open boundary honestly.
    func testWallSizedHoleIsRefusedAfterSafeCapping() throws {
        let path = Self.repairFixture("bracket_wall_hole.stl")
        let d = try TopOptKit.inspectPart(path: path)
        XCTAssertFalse(d.acceptable)
        XCTAssertTrue(d.defects.contains(.openBoundary))
        XCTAssertGreaterThan(d.boundaryEdges, 0)
    }

    func testInspectCleanSTLIsAcceptable() throws {
        let d = try TopOptKit.inspectPart(path: Self.cubeSTL)
        XCTAssertTrue(d.checked)
        XCTAssertTrue(d.acceptable)
        XCTAssertTrue(d.defects.isEmpty)
        XCTAssertGreaterThan(d.volume, 0)
        XCTAssertGreaterThan(d.largestDimension, 0)
    }

    func testPseudoFaceIDsAreDeterministicAcrossReimports() throws {
        // The ids are persisted in a project, so re-importing the same bytes
        // must reproduce them exactly.
        let a = try TopOptKit.importMesh(path: Self.cubeSTL)
        let b = try TopOptKit.importMesh(path: Self.cubeSTL)
        XCTAssertEqual(a.faceIDs, b.faceIDs)
        XCTAssertEqual(a.faceCount, b.faceCount)
    }

    func testRescalePartAppliesAUnitChoice() throws {
        let dst = NSTemporaryDirectory() + "/kit_units_cube_mm.stl"
        defer { try? FileManager.default.removeItem(atPath: dst) }
        try TopOptKit.rescalePart(from: Self.cubeSTL, to: dst, scale: 25.4)
        let original = try TopOptKit.inspectPart(path: Self.cubeSTL)
        let scaled = try TopOptKit.inspectPart(path: dst)
        XCTAssertEqual(scaled.largestDimension,
                       original.largestDimension * 25.4, accuracy: 1e-3)
        // Rescaling is pure geometry: the part still segments the same way.
        XCTAssertEqual(try TopOptKit.importMesh(path: dst).faceCount, 6)
    }

    func testImportMissingFileThrows() {
        XCTAssertThrowsError(try TopOptKit.importMesh(path: "/no/such/part.stl")) { err in
            XCTAssertFalse("\(err)".isEmpty)  // carries a core diagnostic
        }
    }

    func testImportStepFaces() throws {
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        XCTAssertGreaterThan(mesh.triangleCount, 0)
        XCTAssertGreaterThan(mesh.faceCount, 0)
        // One face id per triangle for STEP.
        XCTAssertEqual(mesh.faceIDs.count, mesh.triangleCount)
        XCTAssertTrue(mesh.faceIDs.allSatisfy { $0 >= 0 && Int($0) < mesh.faceCount })
    }

    // OCCT-on-simulator proof (handoff 075). This is the exact `import_step`
    // call that THREW "STEP import requires OpenCASCADE, which is not available on
    // this platform" when the iOS-simulator core slice was built OCCT-free. It now
    // returns a real tessellated B-rep on an iphonesimulator destination. The
    // triangle count is logged so the raw test output carries the proof number.
    func testStepImportProducesMeshOnThisPlatform() throws {
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        print("STEP-IMPORT-PROOF l-bracket.step triangleCount=\(mesh.triangleCount) "
            + "vertexCount=\(mesh.vertexCount) faceCount=\(mesh.faceCount) "
            + "watertight=\(mesh.watertight)")
        XCTAssertGreaterThan(mesh.triangleCount, 0)
        XCTAssertEqual(mesh.indices.count, mesh.triangleCount * 3)
        XCTAssertEqual(mesh.vertices.count, mesh.vertexCount * 3)
    }

    // MARK: voxelize

    func testVoxelizeCube() throws {
        let s = try TopOptKit.voxelize(meshPath: Self.cubeSTL, resolution: 8)
        XCTAssertEqual(max(s.nx, max(s.ny, s.nz)), 8)  // longest axis == resolution
        XCTAssertGreaterThan(s.solidVoxels, 0)
        XCTAssertGreaterThan(s.spacing, 0)
    }

    func testVoxelizeBadResolutionThrows() {
        XCTAssertThrowsError(try TopOptKit.voxelize(meshPath: Self.cubeSTL, resolution: 0))
    }

    // MARK: face tagging

    func testTagStepFace() throws {
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        // Sum tagged voxels over all faces: at a usable resolution the boundary
        // slabs are non-empty, so at least one face tags voxels (exercises the
        // tag_step_face plumbing M7.5 drives).
        var total = 0
        for f in 0..<mesh.faceCount {
            total += try TopOptKit.tagStepFace(stepPath: Self.lbracketSTEP,
                                               faceID: f, asFixture: true, resolution: 24)
        }
        XCTAssertGreaterThan(total, 0)
    }

    func testTagStepFaceOutOfRangeThrows() {
        XCTAssertThrowsError(try TopOptKit.tagStepFace(stepPath: Self.lbracketSTEP,
                                                       faceID: 100000, asFixture: true,
                                                       resolution: 12))
    }

    func testMaskStepFace() throws {
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        // At a usable resolution some face's boundary slab is non-empty, so a
        // depth-1 FrozenSolid mask over the faces marks voxels (exercises the
        // mask_step_face bridge M7.6-app freezes load/anchor shells through).
        var depth1 = 0
        for f in 0..<mesh.faceCount {
            depth1 += try TopOptKit.maskStepFace(stepPath: Self.lbracketSTEP,
                                                 faceID: f, mask: .frozenSolid,
                                                 depthVoxels: 1, resolution: 24)
        }
        XCTAssertGreaterThan(depth1, 0)

        // A single face masked to depth 2 covers at least as many voxels as
        // depth 1 (the deeper slab is a superset), and is > 0 for some face.
        var deeperFound = false
        for f in 0..<mesh.faceCount {
            let d1 = try TopOptKit.maskStepFace(stepPath: Self.lbracketSTEP,
                                                faceID: f, mask: .frozenVoid,
                                                depthVoxels: 1, resolution: 24)
            let d2 = try TopOptKit.maskStepFace(stepPath: Self.lbracketSTEP,
                                                faceID: f, mask: .frozenVoid,
                                                depthVoxels: 2, resolution: 24)
            XCTAssertGreaterThanOrEqual(d2, d1)
            if d2 > 0 { deeperFound = true }
        }
        XCTAssertTrue(deeperFound)
    }

    func testMaskStepFaceOutOfRangeThrows() {
        XCTAssertThrowsError(try TopOptKit.maskStepFace(stepPath: Self.lbracketSTEP,
                                                        faceID: 100000, mask: .frozenSolid,
                                                        depthVoxels: 1, resolution: 12))
    }

    // The voxel path refuses a depth under one voxel. Since stage 1's switch-on (0eda6797, release 26) the default masks
    // by the drawn face in mm, floored, so the refusal belongs to TOPOPT_FACE_LOADS=voxel, the old path, set here.
    func testMaskStepFaceBadDepthThrows() {
        setenv("TOPOPT_FACE_LOADS", "voxel", 1)
        defer { unsetenv("TOPOPT_FACE_LOADS") }
        XCTAssertThrowsError(try TopOptKit.maskStepFace(stepPath: Self.lbracketSTEP,
                                                        faceID: 0, mask: .frozenSolid,
                                                        depthVoxels: 0, resolution: 12))
    }

    // MARK: export

    func testExportSTLRoundTrip() throws {
        let mesh = try TopOptKit.importMesh(path: Self.cubeSTL)
        let out = FileManager.default.temporaryDirectory
            .appendingPathComponent("topoptkit_cube_\(UUID().uuidString).stl").path
        defer { try? FileManager.default.removeItem(atPath: out) }
        try TopOptKit.exportSTL(mesh: mesh, to: out)
        let reimported = try TopOptKit.importMesh(path: out)
        XCTAssertEqual(reimported.triangleCount, 12)
        XCTAssertTrue(reimported.watertight)
    }

    // MARK: minimize_plastic (M5.3) + progress/cancel (M7.0a)

    func testMinimizePlasticWithProgress() throws {
        var invocations = 0
        var lastIterByRung: [Int: Int] = [:]
        var monotone = true
        let outcome = try TopOptKit.minimizePlastic(
            stlPath: Self.cubeSTL, material: "PLA",
            materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
            resolution: 6
        ) { rung, rungCount, iteration in
            invocations += 1
            XCTAssertEqual(rungCount, 4)                 // recommendation ladder (4 rungs)
            if let prev = lastIterByRung[rung], iteration != prev + 1 { monotone = false }
            lastIterByRung[rung] = iteration
            return true                                   // never cancel
        }
        XCTAssertGreaterThan(invocations, 0)
        XCTAssertTrue(monotone, "iteration numbers must be 1..N within a rung")
        XCTAssertFalse(outcome.cancelled)
        XCTAssertFalse(outcome.variants.isEmpty)
        for v in outcome.variants {
            XCTAssertGreaterThan(v.massGrams, 0)
            XCTAssertGreaterThanOrEqual(v.supportVolumeVoxels, 0)
            XCTAssertGreaterThan(v.meshTriangleCount, 0)
        }
        // accepted_count matches the accepted-prefix flags.
        XCTAssertEqual(outcome.acceptedCount, outcome.variants.filter(\.accepted).count)
    }

    // M7.8: the results-screen fields flow from the real bridge (VariantReport +
    // grid), not stubbed. Would fail if the bridge left them default-constructed.
    func testMinimizePlasticResultsFields() throws {
        let outcome = try TopOptKit.minimizePlastic(
            stlPath: Self.cubeSTL, material: "PLA",
            materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
            resolution: 6)
        XCTAssertGreaterThan(outcome.voxelVolumeMM3, 0, "grid.voxel_volume() must flow")
        // Grid metadata + variant geometry/field flow (for the M7.8 viewer overlay).
        XCTAssertGreaterThan(outcome.gridNx, 0)
        XCTAssertGreaterThan(outcome.gridNy, 0)
        XCTAssertGreaterThan(outcome.gridNz, 0)
        XCTAssertGreaterThan(outcome.spacing, 0)
        let voxelCount = outcome.gridNx * outcome.gridNy * outcome.gridNz
        XCTAssertFalse(outcome.variants.isEmpty)
        // M7.viz.3 / M7.viz.6b: the per-NODE displacement field is the motion engine the
        // flex animation and the push-to-failure scrub render. Guard the per-variant
        // checks below can't pass vacuously (they only run for `accepted` variants).
        let nodeCount = (outcome.gridNx + 1) * (outcome.gridNy + 1) * (outcome.gridNz + 1)
        var checkedAccepted = 0
        for v in outcome.variants where v.accepted {
            checkedAccepted += 1
            XCTAssertFalse(v.meshVertices.isEmpty, "variant isosurface must flow")
            XCTAssertEqual(v.meshVertices.count % 3, 0)
            XCTAssertEqual(v.meshIndices.count % 3, 0)
            XCTAssertEqual(v.meshIndices.count, v.meshTriangleCount * 3)
            XCTAssertEqual(v.vonMisesField.count, voxelCount, "von Mises field is grid-indexed")
            // M7.viz.5 load→anchor flow: the per-voxel Cauchy stress TENSOR must FLOW
            // from the (freshly built) xcframework — 6 components per voxel, Voigt
            // [xx,yy,zz,xy,yz,zx] with true shear. Proving it is populated (not empty)
            // AND that von Mises reconstructed from it (via the core's own formula)
            // matches the trusted vonMisesField voxel-for-voxel is the end-to-end guard
            // that the app reads the SAME convention the core wrote — a mislabeled order /
            // doubled shear / stale (fieldless) xcframework fails here. (Computed inline
            // from the raw bridge array so this bridge-layer test needs no TopOptFlows.)
            XCTAssertEqual(v.stressTensorField.count, 6 * voxelCount,
                           "stress tensor is 6-per-voxel, grid-indexed (drives the anchor flow)")
            XCTAssertTrue(v.stressTensorField.contains { $0 != 0 && $0.isFinite },
                          "a loaded, accepted variant must carry non-zero stress")
            for idx in stride(from: 0, to: voxelCount, by: max(1, voxelCount / 40)) {
                let b = 6 * idx
                let xx = v.stressTensorField[b], yy = v.stressTensorField[b + 1], zz = v.stressTensorField[b + 2]
                let xy = v.stressTensorField[b + 3], yz = v.stressTensorField[b + 4], zx = v.stressTensorField[b + 5]
                let dev = 0.5 * (pow(xx - yy, 2) + pow(yy - zz, 2) + pow(zz - xx, 2))
                let recon = (dev + 3 * (xy * xy + yz * yz + zx * zx)).squareRoot()
                XCTAssertEqual(recon, v.vonMisesField[idx],
                               accuracy: 1e-3 * (1 + abs(v.vonMisesField[idx])),
                               "von Mises from the tensor must match the scalar at voxel \(idx)")
            }
            // The displacement field must FLOW for an accepted variant: size is
            // 3·(nx+1)(ny+1)(nz+1) (DOF-ordered, per NODE — NOT per voxel), and a loaded
            // part actually deflects, so at least one component is non-zero + finite.
            // If this ever regresses to empty/all-zero, the push-to-failure experience
            // silently loses its motion (the exact failure mode M7.viz.6b guards against)
            // — fail loud here rather than shipping a dead animation.
            XCTAssertEqual(v.displacementField.count, 3 * nodeCount,
                           "displacement is per-node, DOF-ordered (drives the flex/push motion)")
            XCTAssertTrue(v.displacementField.contains { $0 != 0 && $0.isFinite },
                          "a loaded, accepted variant must deflect — non-zero displacement drives the scrub")
            // Optimization-history keyframes flow (playback): several frames, the
            // last (converged shape) non-empty.
            XCTAssertGreaterThanOrEqual(v.keyframeMeshes.count, 2, "captured history keyframes")
            XCTAssertFalse(v.keyframeMeshes.last?.vertices.isEmpty ?? true,
                           "the final keyframe is the converged shape")
        }
        XCTAssertGreaterThan(checkedAccepted, 0, "the per-variant field checks must not be vacuous")
        for v in outcome.variants {
            // Orientation is the M4.4 winning unit build direction — nonzero + finite.
            let len = simd_length(v.orientation)
            XCTAssertGreaterThan(len, 0.5, "orientation must be a real (unit) direction")
            XCTAssertTrue(v.orientation.x.isFinite && v.orientation.y.isFinite && v.orientation.z.isFinite)
            // Peak stresses are nonnegative + finite (self-weighted cube → loaded).
            XCTAssertGreaterThanOrEqual(v.maxStressMPa, 0)
            XCTAssertTrue(v.maxStressMPa.isFinite && v.maxInterlayerTensionMPa.isFinite)
            // Margins are positive + finite, and worst_case == min(in_plane, interlayer)
            // (the locked definition) — proves all three carry the same real numbers.
            XCTAssertGreaterThan(v.inPlaneMargin, 0)
            XCTAssertGreaterThan(v.interlayerMargin, 0)
            XCTAssertEqual(v.worstCaseMargin, min(v.inPlaneMargin, v.interlayerMargin), accuracy: 1e-6)
        }
    }

    // The user's declared load case drives the solve (ARCHITECTURE §1 mode (a)),
    // not self-weight: anchor one face, hang a force on another, and the run
    // returns a valid outcome computed under that force. STEP-only (l-bracket).
    //
    // It runs with `minimizePlastic: false`, which since task
    // 2026-08-03-growth-ladder means the GROWTH ladder — so this is now also the
    // end-to-end proof that the app's OFF path produces a growth ladder through the
    // bridge: rungs above 1.0, a design box derived because none was drawn, and the
    // per-variant added-material accounting crossing into Swift. It used to assert
    // `variants.count == 1` because OFF meant one un-searched {0.9} variant; that
    // number was never the subject, it was the vehicle for a fast test.
    func testMinimizePlasticLoadCaseUsesDeclaredForces() throws {
        // Coarser than the pre-growth 20: a growth run solves on the DERIVED box's
        // expanded grid across up to three rungs, and this test is about the forces
        // reaching the solver, not about resolution.
        let res = 12
        // Find two distinct faces that actually tag voxels (robust to the STEP's
        // face numbering) — one anchor, one load.
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        var taggable: [Int] = []
        for f in 0..<mesh.faceCount {
            let n = (try? TopOptKit.tagStepFace(stepPath: Self.lbracketSTEP, faceID: f,
                                                asFixture: true, resolution: res)) ?? 0
            if n > 0 { taggable.append(f) }
            if taggable.count == 2 { break }
        }
        try XCTSkipIf(taggable.count < 2, "need two taggable faces on the fixture")

        let outcome = try TopOptKit.minimizePlasticLoadCase(
            stepPath: Self.lbracketSTEP, material: "PLA",
            materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
            resolution: res, anchorFaceIDs: [taggable[0]],
            loadGroups: [.init(faceIDs: [taggable[1]], force: SIMD3(0, 0, -5))],
            minimizePlastic: false)   // => the GROWTH ladder

        XCTAssertGreaterThan(outcome.gridNx, 0)
        XCTAssertGreaterThan(outcome.spacing, 0)
        // `minimize_plastic` OFF => the GROWTH ladder, and the outcome NAMES it
        // rather than leaving the caller to infer it from a fraction.
        XCTAssertTrue(outcome.growthLadder,
                      "minimizePlastic: false runs the growth ladder")
        XCTAssertFalse(outcome.variants.isEmpty)
        XCTAssertLessThanOrEqual(outcome.variants.count, 3,
                                 "the growth ladder has three rungs")
        for v in outcome.variants {
            XCTAssertTrue(v.maxStressMPa.isFinite && v.worstCaseMargin.isFinite)
            XCTAssertGreaterThan(v.maxStressMPa, 0, "the declared force produces real stress")
            XCTAssertFalse(v.meshVertices.isEmpty)
            XCTAssertEqual(v.vonMisesField.count, outcome.gridNx * outcome.gridNy * outcome.gridNz)
            // Every rung asks for MORE than the part, and says how much it added
            // and where — the accounting crossed the bridge, not just the geometry.
            XCTAssertGreaterThan(v.requestedVolumeFraction, 1.0)
            let a = try XCTUnwrap(v.addedMaterial,
                                  "a growth rung carries added-material accounting")
            XCTAssertEqual(a.insidePart + a.outsidePart, a.printedVoxels)
            XCTAssertGreaterThan(a.outsidePart, 0,
                                 "material is printed OUTSIDE the imported part")
            XCTAssertGreaterThan(a.partSolidVoxels, 0)
        }
    }

    // ★ TO rebuild stage 3, release 27 (stage-3-surfaces.md, "For #362" item 2): with the stage 3 switch on, the
    // mesh the iPad shows is the print file's surface (function_surface_mesh, the call the CLI's export makes), not
    // the voxel surface. Every version shown is counted. RED CONTROL: the voxel surface, as before release 27, leaves
    // the count where it was, so the count is what proves it.
    func testSwitchOnTheShownMeshIsThePrintFilesSurface() throws {
        let res = 12
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        var taggable: [Int] = []
        for f in 0..<mesh.faceCount {
            let n = (try? TopOptKit.tagStepFace(stepPath: Self.lbracketSTEP, faceID: f,
                                                asFixture: true, resolution: res)) ?? 0
            if n > 0 { taggable.append(f) }
            if taggable.count == 2 { break }
        }
        try XCTSkipIf(taggable.count < 2, "need two taggable faces on the fixture")
        setenv("TOPOPT_SURFACE", "on", 1)
        defer { unsetenv("TOPOPT_SURFACE"); TopOptKit.setControlDisplayVoxelSurface(false) }
        // A reduction ladder: no design box, so the function surface applies (a design-box run keeps the voxels).
        func run() throws -> Int {
            let outcome = try TopOptKit.minimizePlasticLoadCase(
                stepPath: Self.lbracketSTEP, material: "PLA",
                materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                resolution: res, anchorFaceIDs: [taggable[0]],
                loadGroups: [.init(faceIDs: [taggable[1]], force: SIMD3(0, 0, -5))],
                minimizePlastic: true)
            return outcome.variants.filter { !$0.meshVertices.isEmpty }.count
        }
        let before = TopOptKit.displayFromFunctionCount
        let shown = try run()
        XCTAssertGreaterThan(shown, 0, "the run shows at least one version")
        XCTAssertGreaterThanOrEqual(TopOptKit.displayFromFunctionCount - before, shown,
                                    "every version shown is the print file's surface")

        TopOptKit.setControlDisplayVoxelSurface(true)   // RED CONTROL: before release 27
        let beforeControl = TopOptKit.displayFromFunctionCount
        XCTAssertGreaterThan(try run(), 0)
        XCTAssertEqual(TopOptKit.displayFromFunctionCount, beforeControl,
                       "the control shows the voxel surface: the count stays")
    }

    // ★ Release 27 phase B (TOReview 11-30 12:46Z): the display calls function_surface_mesh_regions with the run's design
    // box and keep-outs, so a design-box run is shown from the function too, inside its box (the box holds the part here).
    // RED CONTROL: the voxel surface leaves the count where it was.
    func testSwitchOnADesignBoxRunIsShownFromTheFunctionInsideItsBox() throws {
        let res = 10
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        var taggable: [Int] = []
        for f in 0..<mesh.faceCount {
            let n = (try? TopOptKit.tagStepFace(stepPath: Self.lbracketSTEP, faceID: f,
                                                asFixture: true, resolution: res)) ?? 0
            if n > 0 { taggable.append(f) }
            if taggable.count == 2 { break }
        }
        try XCTSkipIf(taggable.count < 2, "need two taggable faces on the fixture")
        var mn = SIMD3<Double>(repeating: .greatestFiniteMagnitude)
        var mx = SIMD3<Double>(repeating: -.greatestFiniteMagnitude)
        var i = 0
        while i + 2 < mesh.vertices.count {
            let p = SIMD3<Double>(Double(mesh.vertices[i]), Double(mesh.vertices[i + 1]), Double(mesh.vertices[i + 2]))
            mn = simd_min(mn, p); mx = simd_max(mx, p)
            i += 3
        }
        let pad = simd_length(mx - mn) * 0.1
        let box = TopOptKit.DesignBoxSpec(min: mn - SIMD3(repeating: pad), max: mx + SIMD3(repeating: pad))
        setenv("TOPOPT_SURFACE", "on", 1)
        defer { unsetenv("TOPOPT_SURFACE"); TopOptKit.setControlDisplayVoxelSurface(false) }
        func run() throws -> OptimizeOutcome {
            try TopOptKit.minimizePlasticLoadCase(
                stepPath: Self.lbracketSTEP, material: "PLA",
                materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                resolution: res, anchorFaceIDs: [taggable[0]],
                loadGroups: [.init(faceIDs: [taggable[1]], force: SIMD3(0, 0, -5))],
                minimizePlastic: true, designBox: box)
        }
        let before = TopOptKit.displayFromFunctionCount
        let outcome = try run()
        let shown = outcome.variants.filter { !$0.meshVertices.isEmpty }
        XCTAssertGreaterThan(shown.count, 0, "the box run shows at least one version")
        XCTAssertGreaterThanOrEqual(TopOptKit.displayFromFunctionCount - before, shown.count,
                                    "every version of the box run is shown from the function")
        let voxel = simd_reduce_max(box.max - box.min) / Double(res)
        let lo = box.min - SIMD3(repeating: voxel), hi = box.max + SIMD3(repeating: voxel)
        for v in shown {
            var outside = 0
            var j = 0
            while j + 2 < v.meshVertices.count {
                let p = SIMD3<Double>(Double(v.meshVertices[j]), Double(v.meshVertices[j + 1]),
                                      Double(v.meshVertices[j + 2]))
                if !(all(p .>= lo) && all(p .<= hi)) { outside += 1 }
                j += 3
            }
            XCTAssertEqual(outside, 0, "every shown vertex lies inside the design box (one voxel's slack)")
        }

        TopOptKit.setControlDisplayVoxelSurface(true)   // RED CONTROL: the voxel surface
        let beforeControl = TopOptKit.displayFromFunctionCount
        XCTAssertGreaterThan(try run().variants.count, 0)
        XCTAssertEqual(TopOptKit.displayFromFunctionCount, beforeControl, "the control keeps the voxel surface")
    }

    // ★ Release 27 phase B: the Calm surface reaches core's PlsmOptions on BOTH on-device paths (self-weight and the
    // declared load case), as the job's plsm.calm reaches the CLI: weight = strength % / 100, the bump size in mm.
    // CONTROL: Off hands 0 / 0, the options as before release 27.
    func testTheCalmSurfaceReachesBothOnDeviceRuns() throws {
        _ = try TopOptKit.minimizePlastic(stlPath: Self.cubeSTL, material: "PLA",
                                          materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                                          resolution: 6, calmWeight: 1.5, calmLengthMM: 3)
        XCTAssertEqual(TopOptKit.lastPlsmCalm.weight, 1.5)
        XCTAssertEqual(TopOptKit.lastPlsmCalm.lengthMM, 3)
        _ = try TopOptKit.minimizePlastic(stlPath: Self.cubeSTL, material: "PLA",
                                          materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                                          resolution: 6)
        XCTAssertEqual(TopOptKit.lastPlsmCalm.weight, 0, "Off: no calm term")
        XCTAssertEqual(TopOptKit.lastPlsmCalm.lengthMM, 0)

        let res = 10
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        var taggable: [Int] = []
        for f in 0..<mesh.faceCount {
            let n = (try? TopOptKit.tagStepFace(stepPath: Self.lbracketSTEP, faceID: f,
                                                asFixture: true, resolution: res)) ?? 0
            if n > 0 { taggable.append(f) }
            if taggable.count == 2 { break }
        }
        try XCTSkipIf(taggable.count < 2, "need two taggable faces on the fixture")
        func run(_ w: Double, _ l: Double) throws {
            _ = try TopOptKit.minimizePlasticLoadCase(
                stepPath: Self.lbracketSTEP, material: "PLA",
                materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                resolution: res, anchorFaceIDs: [taggable[0]],
                loadGroups: [.init(faceIDs: [taggable[1]], force: SIMD3(0, 0, -5))],
                minimizePlastic: true, calmWeight: w, calmLengthMM: l)
        }
        try run(1.0, 0)   // Manual at 100 %, the bump size following the grid
        XCTAssertEqual(TopOptKit.lastPlsmCalm.weight, 1.0)
        XCTAssertEqual(TopOptKit.lastPlsmCalm.lengthMM, 0)
        try run(0, 0)     // CONTROL: Off
        XCTAssertEqual(TopOptKit.lastPlsmCalm.weight, 0)
    }

    // M7.dom-app: a design box LARGER than the part must reach the core through the
    // bridge and expand the optimize grid (dom-core expand_design_domain), while the
    // no-box run stays on the imported grid (byte-identical default). This is the
    // end-to-end proof that the box → BridgeLoadCase → MinimizePlasticOptions path
    // is wired; the DesignBoxTests cover the model-space conversion in isolation.
    func testMinimizePlasticLoadCaseDesignBoxExpandsTheGrid() throws {
        let res = 10
        let mesh = try TopOptKit.importMesh(path: Self.lbracketSTEP)
        var taggable: [Int] = []
        for f in 0..<mesh.faceCount {
            let n = (try? TopOptKit.tagStepFace(stepPath: Self.lbracketSTEP, faceID: f,
                                                asFixture: true, resolution: res)) ?? 0
            if n > 0 { taggable.append(f) }
            if taggable.count == 2 { break }
        }
        try XCTSkipIf(taggable.count < 2, "need two taggable faces on the fixture")

        func run(_ box: TopOptKit.DesignBoxSpec?) throws -> OptimizeOutcome {
            try TopOptKit.minimizePlasticLoadCase(
                stepPath: Self.lbracketSTEP, material: "PLA",
                materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
                resolution: res, anchorFaceIDs: [taggable[0]],
                loadGroups: [.init(faceIDs: [taggable[1]], force: SIMD3(0, 0, -5))],
                // REDUCTION, deliberately. Since task 2026-08-03-growth-ladder,
                // `minimizePlastic: false` DERIVES a design box when none is drawn
                // (growth needs somewhere to go) — so it can no longer provide the
                // no-box baseline this test's whole comparison rests on. The
                // subject here is "a USER-DECLARED box reaches the core and expands
                // the grid", which is mode-independent; the ladder is not part of it.
                minimizePlastic: true, designBox: box)
        }

        // No box: the run stays on the imported part grid.
        let base = try run(nil)
        XCTAssertGreaterThan(base.gridNx, 0)
        let baseVoxels = base.gridNx * base.gridNy * base.gridNz

        // A design box padded well beyond the part bounds (model space, mm) must
        // enlarge the grid — the empty grow room becomes Active voxels. Bounds are
        // computed from the imported mesh's flattened xyz vertices.
        var mn = SIMD3<Double>(repeating: .greatestFiniteMagnitude)
        var mx = SIMD3<Double>(repeating: -.greatestFiniteMagnitude)
        var i = 0
        while i + 2 < mesh.vertices.count {
            let p = SIMD3<Double>(Double(mesh.vertices[i]), Double(mesh.vertices[i + 1]),
                                  Double(mesh.vertices[i + 2]))
            mn = simd_min(mn, p); mx = simd_max(mx, p)
            i += 3
        }
        let pad = simd_length(mx - mn) * 0.25   // a generous outward pad (grow room)
        let grown = try run(TopOptKit.DesignBoxSpec(
            min: mn - SIMD3<Double>(repeating: pad),
            max: mx + SIMD3<Double>(repeating: pad)))
        let grownVoxels = grown.gridNx * grown.gridNy * grown.gridNz

        XCTAssertGreaterThan(grownVoxels, baseVoxels,
                             "the design box expands the optimize grid beyond the import")
        // The grown run still produces a usable variant with a matching field size.
        let v = try XCTUnwrap(grown.variants.first)
        XCTAssertEqual(v.vonMisesField.count, grownVoxels)
        XCTAssertFalse(v.meshVertices.isEmpty)
    }

    func testMinimizePlasticCancel() throws {
        var invocations = 0
        let outcome = try TopOptKit.minimizePlastic(
            stlPath: Self.cubeSTL, material: "PLA",
            materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
            resolution: 6
        ) { _, _, iteration in
            invocations += 1
            return iteration < 2   // request cancel once we reach iteration 2
        }
        XCTAssertTrue(outcome.cancelled)
        // Cancelled during rung 0: no full 3-rung ladder ran.
        XCTAssertLessThan(invocations, 60)
    }

    func testMinimizePlasticUnknownMaterialThrows() {
        XCTAssertThrowsError(try TopOptKit.minimizePlastic(
            stlPath: Self.cubeSTL, material: "NOPE",
            materialsPath: Self.materialsPath, rulesPath: Self.rulesPath,
            resolution: 6))
    }

    // MARK: smoke (the M7.1 deliverable summary)

    func testBridgeSmoke() throws {
        let smoke = try TopOptKit.smoke(materialsPath: Self.materialsPath, meshPath: Self.cubeSTL)
        XCTAssertEqual(smoke.materialCount, 13)   // PA6 joined the library (76ded9eb, release 26)
        XCTAssertEqual(smoke.triangleCount, 12)
        XCTAssertTrue(smoke.watertight)
        // Smoke summary agrees with the individual wrapper calls.
        let mats = try TopOptKit.loadMaterials(path: Self.materialsPath)
        let mesh = try TopOptKit.importMesh(path: Self.cubeSTL)
        XCTAssertEqual(smoke.materialCount, mats.count)
        XCTAssertEqual(smoke.triangleCount, mesh.triangleCount)
    }
}
