cmake_minimum_required(VERSION 3.22)

project(topopt_core VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ★ THE CORE BUILD FINGERPRINT IS TAKEN AT BUILD TIME (item 44). An always-run
# target restamps <build>/generated/fingerprint/topopt_build_fingerprint.h on
# every build (rewritten only when it changes): a TREE hash of everything that
# changes the built core — HEAD's core/ tree and app/scripts/build_core.sh —
# plus "-dirty-<diff8>" when tracked files under either differ from HEAD. A
# docs-only or app-only commit leaves it unchanged. It used to be an
# execute_process here at CONFIGURE time, so a rebuild after a new commit kept
# the old SHA until cmake was re-run, and a binary built from uncommitted
# changes claimed a clean commit; then it was the HEAD commit, which every
# docs commit moved. topopt-cli (--version, run_info.json) and
# app/scripts/build_core.sh (the app's CoreFingerprint) both read this target.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/TopoptFingerprintTarget.cmake")
topopt_add_fingerprint_target(topopt_fingerprint "${CMAKE_CURRENT_SOURCE_DIR}"
                              "${CMAKE_CURRENT_BINARY_DIR}/generated/fingerprint"
                              "../app/scripts/build_core.sh")

# CI configures with -DTOPOPT_REQUIRE_DEPS=ON so the pipeline proves the
# locked dependencies (ARCHITECTURE.md §4) are installed and findable.
option(TOPOPT_REQUIRE_DEPS "Fail configure unless OCCT, Eigen and lib3mf are found" OFF)
if(TOPOPT_REQUIRE_DEPS)
  find_package(OpenCASCADE CONFIG REQUIRED)
  find_package(Eigen3 CONFIG REQUIRED)
  find_package(lib3mf CONFIG REQUIRED)
  find_package(manifold CONFIG REQUIRED)
else()
  # Optional locally: if OCCT is installed the STEP importer (M1.4) builds and
  # its test runs; if not, the OCCT-free targets (materials, STL) still build so
  # a dependency-light local checkout is usable. CI always has OCCT (DEPS=ON),
  # so step_import always runs in the pipeline that is the source of truth.
  find_package(OpenCASCADE CONFIG QUIET)
  # Same for Eigen: the global FEA assembly/solve (M2.2) needs it, so build that
  # translation unit and its test only when Eigen is present. CI has Eigen
  # (DEPS=ON), so fea_assembly always runs in the pipeline.
  find_package(Eigen3 CONFIG QUIET)
  # Same for lib3mf: the 3MF export/import (M6.1) needs it, so build that
  # translation unit and its round-trip test only when lib3mf is present. CI has
  # lib3mf (DEPS=ON), so the 3MF round-trip always runs in the pipeline; the STL
  # export/round-trip is pure C++/std and builds regardless.
  find_package(lib3mf CONFIG QUIET)
  # Manifold (mesh booleans for KEEP regions' exact export; CORE LIST item KEEP).
  # From vcpkg through core/vcpkg-ports/manifold (serial, no TBB); locally pass
  # -Dmanifold_DIR=<.vcpkg/installed-keep/<triplet>/share/manifold>.
  find_package(manifold CONFIG QUIET)
endif()

# ★ A SMALLER SUITE THAN CI'S MUST SAY SO, LOUDLY (task
# 2026-08-06-arm-projection-and-void-check, the PR 309 CI failure).
#
# CI configures with TOPOPT_REQUIRE_DEPS=ON and runs 114 tests. A developer Mac
# without one of these dependencies silently registers FEWER, and `ctest` then
# reports "100% tests passed" over a denominator nobody stated. That is a green
# check over an unreachable code path, and it is exactly how PR 309 shipped: the
# evidence said "ctest 112/112" — true, and meaningless for the two 3MF tests
# that never built, one of which was the one that broke.
#
# So the omission is announced at configure time, by name, with the fix. It is a
# WARNING rather than a status line because the failure mode is someone reading
# a pass and believing it covers what CI covers.
set(_topopt_missing_deps "")
if(NOT TOPOPT_REQUIRE_DEPS)
  if(NOT OpenCASCADE_FOUND)
    list(APPEND _topopt_missing_deps
      "OpenCASCADE  -> STEP import + most validation tests will NOT register")
  endif()
  if(NOT Eigen3_FOUND)
    list(APPEND _topopt_missing_deps
      "Eigen3       -> the FEA assembly/solve tests will NOT register")
  endif()
  if(NOT lib3mf_FOUND)
    list(APPEND _topopt_missing_deps
      "lib3mf       -> tests `export_3mf` and `threemf_import` will NOT register"
      "                fix: ./app/scripts/build_lib3mf_macos.sh   (pins CI's exact 2.5.0#1)")
  endif()
endif()
if(_topopt_missing_deps)
  string(REPLACE ";" "\n    " _topopt_missing_pretty "${_topopt_missing_deps}")
  message(WARNING
    "REDUCED TEST SUITE — this configuration registers FEWER TESTS THAN CI.\n"
    "    ${_topopt_missing_pretty}\n"
    "  A `ctest` pass here does NOT mean a CI pass. Report N/<CI's total>, not\n"
    "  N/N, and say which tests did not run.")
endif()

add_library(topopt
  src/version.cpp
  src/materials/materials.cpp
  src/io/stl.cpp
  src/io/threemf_stream.cpp
  # His print orientation (P3): the part's overhangs painted as support enforcers (support_paint.hpp).
  src/io/support_paint.cpp
  # Stage 7 step 20: a run's frames.bin read back and meshed for the app (carve_frames_read.hpp).
  src/io/carve_frames_read.cpp
  src/io/segment.cpp
  src/io/part.cpp
  src/io/face_tag.cpp
  # THE REGION LAYER (task 2026-08-14-face-regions §1): the second layer of
  # identity, over the face partition and never writing it. OCCT-free for the
  # same reason face_tag.cpp is — a region must resolve wherever a mesh is,
  # including the dependency-free iOS slices.
  src/io/face_region.cpp
  src/io/face_overrides.cpp
  src/io/fields.cpp
  src/io/design_store.cpp
  src/mesh/mesh.cpp
  src/mesh/level_surface.cpp
  # Exact signed distance to a closed mesh (task 2026-08-08-strut-clip-matches-
  # shell) — the term that lets the strut clip be evaluated against the SURFACE
  # the shell is extracted from rather than the voxel-cube union it chamfers.
  # Plain geometry over TriangleMesh, so it builds in every configuration.
  src/mesh/mesh_distance.cpp
  src/mesh/fine_finish.cpp
  src/mesh/fine_finish_passes.cpp
  src/mesh/fine_finish_tubes.cpp
  src/mesh/smooth.cpp
  # Projection of an exported surface onto the KNOWN analytic CAD surface (task
  # 2026-08-06-cad-face-projection). OCCT-free — it reads StepModel's plain data
  # exactly as src/io/face_tag.cpp does — so it builds in every configuration,
  # including the dependency-free iOS slices.
  src/mesh/cad_project.cpp
  src/mesh/surface_operator.cpp
  src/mesh/finish.cpp
  src/mesh/lattice_gen.cpp
  src/mesh/feature_edges.cpp
  src/mesh/lattice_sample.cpp
  src/mesh/lattice_coupon.cpp
  src/mesh/tpms_gen.cpp
  src/mesh/organic_lattice.cpp
  src/mesh/lattice_lslt.cpp
  src/mesh/lattice_union_volume.cpp
  src/mesh/lattice_volume_check.cpp
  src/mesh/mesh_simplify.cpp
  src/mesh/mesh_thin.cpp
  src/mesh/lattice_dc.cpp
  src/mesh/lattice_boundary.cpp
  src/mesh/stepped_plan.cpp
  src/voxel/voxel_sdf.cpp
  src/mesh/lattice_void.cpp
  src/voxel/voxelize.cpp
  src/voxel/clearance.cpp
  src/simp/warm_start.cpp
  # SEMDOT's smooth-edged volume-fraction map (task 2026-08-08-semdot-does-it-
  # come-out-smoother). Pure grid arithmetic over topopt/voxel.hpp — no Eigen, no
  # solver — so it belongs in the always-built base library beside warm_start.cpp
  # and is available to the dependency-free slices that read a design field.
  src/simp/semdot.cpp
  # THE LATTICE DENSITY FIELD over a frozen region (task 2026-08-13-lattice-as-a-
  # material). Grid arithmetic over topopt/voxel.hpp, the measured lattice library
  # and the header-only RBF basis — no Eigen and no solver — so it belongs in the
  # always-built base library beside semdot.cpp, and the dependency-free slices
  # that read a design field can read the region's density with it.
  src/simp/lattice_density_field.cpp
  src/simp/mma_joint.cpp
  src/simp/grading.cpp
  src/simp/cell_plan.cpp
  src/simp/lattice_algorithm.cpp
  src/simp/observability.cpp
  src/fea/hex_element.cpp
  src/fea/beam_network.cpp
  # Brief E2, item 1: the sparse symmetric solve as one call (Accelerate LDLT, Eigen SimplicialLDLT elsewhere).
  src/fea/sparse_ldlt.cpp
  src/fea/lattice.cpp
  src/fea/strut_cell.cpp
  src/fea/lattice_types.cpp
  src/fea/lattice_material.cpp
  src/fea/strut_strength.cpp
  # The lattice rebuild's layout engine (docs/design/lattice-rebuild): one layout
  # object from the part's own surface, read by straight lines. No Eigen, no OCCT.
  src/lattice_layout/measure.cpp
  src/lattice_layout/domain.cpp
  src/lattice_layout/face_prism.cpp
  src/lattice_layout/cells.cpp
  src/lattice_layout/struts.cpp
  src/lattice_layout/bars.cpp
  src/lattice_layout/thin_cuts.cpp
  src/lattice_layout/stress.cpp
  src/lattice_layout/session.cpp
  src/lattice_layout/organic.cpp
  src/lattice_layout/organic_finish.cpp
  src/lattice_layout/organic_sweep.cpp
  src/lattice_layout/organic_grow.cpp
  src/lattice_layout/solid_mesh.cpp
  src/lattice_layout/print_check.cpp
  src/lattice_layout/weave_sags.cpp
  # Brief L2: the Organic preview (runs, the draft lay, the Auto Sweep limits).
  src/lattice_layout/organic_preview.cpp
  # Organic cut 2 (brief E1): the weave as closed shells beside the solid, never joined (OF2, OF3).
  src/lattice_layout/weave_tubes.cpp
  src/lattice_layout/organic_synthetic.cpp
  # The lattice file job (docs/design/lattice-rebuild/04-layout-file-job.md): job.json ->
  # layout -> mesh -> STL. `topopt-cli lattice-file` is its only caller in core.
  src/lattice_layout/file_job.cpp
  # His 11-25: print resolutions when exporting (Full / Medium / Coarse) and each one's size estimate, from the layout.
  src/lattice_layout/print_resolution.cpp
  # His print orientation (P2): "rotate at the door", every input of a job turned once so up is +Z (print_frame.hpp).
  src/lattice_layout/print_frame.cpp
  # His print orientation (P4): the six candidates, their guessed strength, support, height and bed (print_orientation.hpp).
  src/lattice_layout/print_orientation.cpp
  # Install 3: the lattice the strength check sees (rule V4); the check itself is run_job.cpp's.
  src/lattice_layout/strength.cpp
  # 2026-11-24: what differs by strut type (lattice_layout.hpp, PER TYPE; cell_struts).
  src/lattice_layout/types.cpp
  # notes28 sheets (gyroid, Schwarz-D on this engine): the field, the seams, the membrane, sheet_cells.bin
  # (lattice_layout.hpp, SHEETS), and the blend band (builder E's: lattice_layout_mesh.hpp, mesh_sheet_seam_band).
  src/lattice_layout/sheets.cpp
  src/lattice_layout/sheet_blend.cpp
  # 2026-11-24: a print coupon per strut type, made by this engine (lattice_layout_file.hpp, make_type_coupon).
  src/lattice_layout/coupon.cpp
  # Brief E2, Part A: the Organic strength check, a frame of beams (lattice_layout_frame.hpp).
  src/lattice_layout/frame_check.cpp
  src/lattice_layout/break_check.cpp
  # Brief E2, Part B: the width floors, their file and strengthened.json (the job key "strengthened").
  src/lattice_layout/organic_floors.cpp
  # Brief E3a: strengthening by adding (the additions, their file and replay, the old-bar invariant).
  src/lattice_layout/organic_additions.cpp
  # Brief E9, rule OG5: no Organic bar outside the part or through protected solid.
  src/lattice_layout/organic_guard.cpp
  # Install 3, rule D23: the faces a region runs into that no rule decides (places).
  src/lattice_layout/places.cpp
  src/orient/orient.cpp
  src/orient/build_orientation.cpp
  src/orient/build_frame.cpp
  src/settings/settings.cpp
  src/settings/report.cpp
  # The gate-diagnosis REPORT half (handoff 2026-08-02-gate-diagnosis-
  # recommendations): stable term/lever names + the JSON emitter. It renders a
  # struct and computes nothing, so it is Eigen-free and belongs here beside
  # report.cpp, which calls it. The EVALUATOR (diagnose_gate) calls
  # gate_margin_effective and is gated on Eigen with analyze.cpp below.
  src/settings/gate_diagnosis_report.cpp
  src/cli/job.cpp)
target_include_directories(topopt PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

# Assertions must survive the build type (handoff 2026-07-26-ndebug-assertions).
# The Release, RelWithDebInfo and MinSizeRel configs all append -DNDEBUG to the
# compile line, which compiles out EVERY assert() in the library — including the
# draft-quality tolerance-parity guards in src/simp/simp.cpp and
# src/simp/minimize_plastic.cpp that keep a loosened "draft" solve from ever
# certifying a design's compliance or stress margin. A correct-looking
# `-DCMAKE_BUILD_TYPE=Release` build would silently disarm those guards while
# still compiling, testing and shipping green. We refuse to gate that protection
# on the caller's build type, so we undefine NDEBUG on the topopt target itself.
#
# This is deliberately a target compile OPTION, not a compile DEFINITION: CMake
# emits -D definitions BEFORE the per-config flags but appends target options
# AFTER them, so a trailing -UNDEBUG reliably wins over the config's -DNDEBUG.
# PRIVATE: it scopes to the library's own translation units (where every one of
# the six asserts lives) and does not leak onto consumers of the topopt target.
#
# Cost: all six asserts are per-optimize-call (the two finalize/certification
# solves in simp.cpp) or per-ladder-rung (the four in minimize_plastic.cpp);
# none sits in the per-iteration CG or per-element inner loops, so keeping them
# live is not measurable against solver time.
if(MSVC)
  target_compile_options(topopt PRIVATE /UNDEBUG)
else()
  target_compile_options(topopt PRIVATE -UNDEBUG)
endif()

# The matrix-free FEA apply (src/fea/matfree.cpp) threads its element loop over a
# persistent std::thread worker pool, so the library depends on the platform
# threading runtime. PUBLIC so executables linking the static topopt inherit the
# link requirement (-pthread on Linux; a no-op on Apple platforms where pthread is
# in libSystem). Prefer -pthread over -lpthread on GNU/Clang toolchains.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
target_link_libraries(topopt PUBLIC Threads::Threads)

# ★ ZLIB (brief E1, OF5): the streaming 3MF writer deflates its model part through the system zlib, which the macOS
# and iOS SDKs both carry. Not found: the part is stored (uncompressed), and the file job's result says so.
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
  target_link_libraries(topopt PRIVATE ZLIB::ZLIB)
  target_compile_definitions(topopt PRIVATE TOPOPT_HAVE_ZLIB)
endif()

# ★ ACCELERATE: the direct sparse Cholesky in src/fea/beam_network.cpp. The coupled
# beam/shell/solid system is SPD once the corner-hinged solid islands are dropped,
# and a supernodal direct factorisation is both exact and far faster than iterating
# on a matrix whose hex, beam-bending and shell terms differ by orders of magnitude.
# Apple-only, so the conjugate-gradient path stays as the portable fallback and CI
# on other platforms keeps building; nothing in the public API changes either way.
if(APPLE)
  target_link_libraries(topopt PRIVATE "-framework Accelerate")
  target_compile_definitions(topopt PRIVATE TOPOPT_HAVE_ACCELERATE)
endif()

# STEP import (M1.4) requires OCCT. Compile it into the library and link the
# needed OCCT toolkits only when OCCT is present. OCCT is LGPL 2.1 and its
# imported targets are SHARED (dynamic linking only, ARCHITECTURE.md §4/§10).
if(OpenCASCADE_FOUND)
  target_sources(topopt PRIVATE src/io/step.cpp)
  # Lets the always-built part-import adapter (src/io/part.cpp, handoff 134)
  # call the STEP importer; without OCCT it reports .step/.stp as unavailable
  # and the STL/3MF paths still work. Mirrors TOPOPT_HAVE_3MF below.
  target_compile_definitions(topopt PRIVATE TOPOPT_HAVE_OCCT)
  # SYSTEM: OCCT's own headers emit deprecation warnings we can't fix; keep them
  # out of our build log without suppressing warnings on our sources.
  target_include_directories(topopt SYSTEM PRIVATE ${OpenCASCADE_INCLUDE_DIR})
  target_link_libraries(topopt PRIVATE
    TKDESTEP TKXSBase TKDE       # STEP read
    TKMesh                       # BRepMesh tessellation
    TKTopAlgo TKGeomAlgo TKPrim  # BRepGProp volume, topology exploration
    TKBRep TKGeomBase TKG3d TKG2d TKMath TKernel)
endif()

# Global FEA assembly + Dirichlet BCs + loads + direct solve (M2.2). Uses Eigen
# (ARCHITECTURE §4) for the sparse system; the public API stays Eigen-free, so
# Eigen links PRIVATE. Compiled only when Eigen is found (always in CI).
if(Eigen3_FOUND)
  target_sources(topopt PRIVATE src/fea/assembly.cpp)
  # Geometric-multigrid-preconditioned CG solver (handoff 072): an opt-in
  # accelerator for the fea_solve_cg system, sharing assembly.cpp's reduced
  # system via the internal src/fea/fea_reduced.hpp. Gated on Eigen like
  # assembly.cpp. CI has Eigen (DEPS=ON), so it always builds in CI.
  target_sources(topopt PRIVATE src/fea/multigrid.cpp)
  # Matrix-free global stiffness operator + matrix-free Jacobi-CG (handoff:
  # matrix-free operator): computes the SAME BC-reduced, void-gated system as
  # fea_solve_cg element-by-element, never assembling the global K (the memory
  # foundation for large design-box grids). matfree.cpp is itself Eigen-FREE, but
  # it is grouped here with the FEA solvers and its test compares against the
  # assembled operator (fea_assembled_apply in assembly.cpp), so it is gated on
  # Eigen the same way. CI has Eigen (DEPS=ON), so it always builds in CI.
  target_sources(topopt PRIVATE src/fea/matfree.cpp)
  # REAL BOLTS: the bearing-anchor contact set (calls the matrix-free cache resets).
  target_sources(topopt PRIVATE src/fea/contact.cpp)
  # Krylov subspace recycling / deflation (handoff 133): the opt-in SPD additive
  # coarse-space correction that wraps BOTH matrix-free CG loops (matfree.cpp's
  # Jacobi-CG and multigrid.cpp's MG-CG) from outside their preconditioners. Like
  # matfree.cpp it is itself Eigen-FREE, but it is compiled into the same solver
  # group and both its call sites are Eigen-gated, so it is gated the same way.
  target_sources(topopt PRIVATE src/fea/recycle.cpp)
  # GenEO two-level deflation provider (handoff 2026-07-29-geneo-arming): the
  # capture-LOBPCG coarse basis + V^T A V coarse operator that mf_cg_solve (the
  # Jacobi-CG stagnation fallback) applies when fea_set_geneo_twolevel is on
  # (LIBRARY default OFF; production arms it). Uses Eigen for the small dense
  # eigensolves/factorizations — the fine system is never assembled — so it is
  # gated on Eigen like multigrid.cpp. CI has Eigen (DEPS=ON).
  target_sources(topopt PRIVATE src/fea/geneo.cpp)
  # ALGEBRAIC LEVEL-1 COARSENING (task: algebraic-level1-coarsening): the
  # aggregation that builds multigrid's level-1 coarse space from the FINE
  # operator instead of by halving the fine grid, for the dilute regime where
  # PR 283 measured the geometric space capturing 1.5954 % of the solution's
  # energy. Streams its strength graph off the production element table — A0 is
  # never assembled — and hands multigrid.cpp prolongator ROWS, which that file's
  # existing element-local Galerkin product consumes. Itself Eigen-FREE (the
  # level-1 operator crosses the boundary as raw CSC pointers), but it is
  # compiled into the same solver group and its only call site is multigrid.cpp,
  # so it is gated on Eigen the same way. LIBRARY default OFF.
  target_sources(topopt PRIVATE src/fea/algebraic_coarsen.cpp)
  # SIMP density interpolation + penalized compliance/sensitivities (M3.2). It
  # drives the graded fea_solve_cg overload in assembly.cpp, so it is gated on
  # Eigen the same way. CI has Eigen (DEPS=ON), so it always builds in CI.
  target_sources(topopt PRIVATE src/simp/simp.cpp)
  # The shared solve pieces moved out of simp.cpp (TO rebuild stage 5): Eigen-gated
  # with it.
  target_sources(topopt PRIVATE src/simp/to_solve.cpp)
  # TO rebuild stage 6a.1: the strength check the optimiser will hold, and its
  # sensitivity (one adjoint solve on the graded fea_solve_cg). Standalone: called
  # from nothing in the run path. Eigen-gated with simp.cpp.
  target_sources(topopt PRIVATE src/simp/stress_constraint.cpp)
  # TO rebuild stage 6: shape recipes and overlap ("shapes first"), and saving a
  # finished design ("continue from a finished design"). Standalone, Eigen-free,
  # listed here beside the stage's other file.
  target_sources(topopt PRIVATE src/simp/shape_recipe.cpp src/simp/design_state.cpp)
  # minimize_plastic end-to-end driver (M5.3): self-weight + volume-fraction
  # ladder stopping at margin < 1.5. Drives simp_optimize / simp_compliance, so
  # it is gated on Eigen like simp.cpp. CI has Eigen (DEPS=ON), so it always
  # builds in CI.
  target_sources(topopt PRIVATE src/simp/minimize_plastic.cpp)
  # THE PARAMETRIC LEVEL-SET OPTIMISER (task 2026-08-10-plsm-production): the
  # alternative to simp_optimize that minimize_plastic dispatches to when a job
  # arms PlsmMode::Parametric. DEFAULT OFF — with the mode Off not one line of it
  # executes and the SIMP path is byte-identical (R1). It drives simp_compliance
  # for its state solve, so it is Eigen-gated exactly like simp.cpp.
  target_sources(topopt PRIVATE src/simp/plsm.cpp)
  # analyze_fixed_design (handoff 2026-07-26-constrained-smooth): ONE certification
  # solve on a fixed design, no optimization. minimize_plastic's recovery block
  # calls it (single source of truth), and the CLI `analyze` verb / bridge re-run it
  # on an edited mesh's voxelization. Drives simp_compliance, so Eigen-gated like
  # minimize_plastic.cpp. CI has Eigen (DEPS=ON), so it always builds in CI.
  target_sources(topopt PRIVATE src/simp/analyze.cpp)
  # diagnose_gate (handoff 2026-08-02-gate-diagnosis-recommendations): EXPLAIN a
  # gate verdict and price every recommendation through gate_margin_effective —
  # analyze.cpp's symbol — so it is Eigen-gated with it. It never solves and never
  # moves a verdict; see topopt/gate_diagnosis.hpp.
  target_sources(topopt PRIVATE src/simp/gate_diagnosis.cpp)
  # Shared production-run configuration (handoff 093 / LAN-offload STEP 0): the
  # single source of truth for the solver + projection + min-feature + Galerkin
  # cache settings both the app (TopOptBridge) and topopt-cli apply. It only uses
  # the solver stack's declarations but links its symbols (heaviside schedule,
  # the Galerkin-cache setter), so it is gated on Eigen like the rest of the
  # driver. CI has Eigen (DEPS=ON), so it always builds in CI.
  target_sources(topopt PRIVATE src/simp/production.cpp)
  target_link_libraries(topopt PRIVATE Eigen3::Eigen)
  # Brief E2, item 1: sparse_ldlt.cpp's Eigen SimplicialLDLT (the solve where Accelerate is absent, or asked).
  target_compile_definitions(topopt PRIVATE TOPOPT_HAVE_EIGEN)
endif()

# 3MF export/import (M6.1) requires lib3mf. Compile it into the library and link
# lib3mf only when it is present. lib3mf is BSD (ARCHITECTURE §10) and its
# imported target is SHARED (dynamic). CI has lib3mf (DEPS=ON), so the 3MF
# translation unit and its round-trip test always build in the pipeline. STL
# export is pure C++/std and already lives in the always-built src/io/stl.cpp.
if(lib3mf_FOUND)
  target_sources(topopt PRIVATE src/io/threemf.cpp)
  target_link_libraries(topopt PRIVATE lib3mf::lib3mf)
  # Lets the M6.2 job runner (src/cli/run_job.cpp) call the 3MF writer; without
  # lib3mf it rejects mesh_format "3mf" with a diagnostic instead.
  target_compile_definitions(topopt PRIVATE TOPOPT_HAVE_3MF)
endif()
# KEEP regions exported exactly (run_job keep_regions_exact); without Manifold the
# kept material is still frozen and the export says it is not exact.
if(manifold_FOUND)
  target_link_libraries(topopt PRIVATE manifold::manifold)
  target_compile_definitions(topopt PRIVATE TOPOPT_HAVE_MANIFOLD)
endif()

enable_testing()

# ★ Item 44: the fingerprint is BUILD-time and a TREE hash. A throwaway git repo
# + a toy project wired through the SAME cmake/TopoptFingerprintTarget.cmake:
# configure once, build, commit to core/ or build_core.sh, build again (no
# configure) -> a new fingerprint; a docs-only commit -> the same one; edit a
# tracked file -> "-dirty-<diff8>"; restore -> clean again; configure ran once.
add_test(NAME build_fingerprint_rebuild
  COMMAND "${CMAKE_COMMAND}"
          "-DCORE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
          "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/fp_rebuild_test"
          "-DGENERATOR=${CMAKE_GENERATOR}"
          "-DCXX=${CMAKE_CXX_COMPILER}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_build_fingerprint.cmake")

add_executable(test_materials tests/unit/test_materials.cpp)
target_link_libraries(test_materials PRIVATE topopt)
# Inject the absolute path to the committed seed materials.json so the on-disk
# load test (M1.2b) does not depend on the working directory.
target_compile_definitions(test_materials PRIVATE
  MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")
add_test(NAME materials_loader COMMAND test_materials)

add_executable(test_stl tests/unit/test_stl.cpp)
target_link_libraries(test_stl PRIVATE topopt)
# Inject the absolute path to the committed STL fixtures so the import tests do
# not depend on the working directory ctest runs from.
target_compile_definitions(test_stl PRIVATE
  STL_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/stl")
add_test(NAME stl_import COMMAND test_stl)

# Strut-lattice generator + streaming STL/3MF writers (handoff
# 2026-07-28-lattice-generation-production). Pure mesh/std (no OCCT, no Eigen, no
# lib3mf): builds its regions in code and streams throwaway files to a writable
# dir. Reproduces PR 201's golden octet counts and proves streaming == buffered.
add_executable(test_lattice_gen tests/unit/test_lattice_gen.cpp)
target_link_libraries(test_lattice_gen PRIVATE topopt)
target_compile_definitions(test_lattice_gen PRIVATE
  LATTICE_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME lattice_gen COMMAND test_lattice_gen)

add_executable(test_stepped_plan tests/unit/test_stepped_plan.cpp)
target_link_libraries(test_stepped_plan PRIVATE topopt)
add_test(NAME stepped_plan COMMAND test_stepped_plan)

# The lattice boundary finish (handoff 2026-07-29-lattice-boundary-finish): the
# shared boundary predicate, solid-safe clipping (B3 is adversarial against a
# centreline-clipped variant), overlap activation, the anchored skin/collar, and
# generator/certification-mask agreement (B7).
add_executable(test_lattice_boundary tests/unit/test_lattice_boundary.cpp)
target_link_libraries(test_lattice_boundary PRIVATE topopt)
target_compile_definitions(test_lattice_boundary PRIVATE
  LATTICE_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME lattice_boundary COMMAND test_lattice_boundary)

# The strut clip and the exported shell are ONE surface (task
# 2026-08-08-strut-clip-matches-shell). Adversarial by construction: every case
# that requires zero protrusion also runs the OLD voxel-cube predicate on the
# identical fixture and requires it to protrude, so the bar cannot pass vacuously.
add_executable(test_lattice_clip_shell tests/unit/test_lattice_clip_shell.cpp)
target_link_libraries(test_lattice_clip_shell PRIVATE topopt)
add_test(NAME lattice_clip_shell COMMAND test_lattice_clip_shell)

# Finding 7 (ruling 2026-11-02): the cover rule and the lattice volume check.
add_executable(test_lattice_volume_check tests/unit/test_lattice_volume_check.cpp)
target_link_libraries(test_lattice_volume_check PRIVATE topopt)
add_test(NAME lattice_volume_check COMMAND test_lattice_volume_check)

# Finding 8 (ruling 2026-11-02): bounded simplification of a contoured field.
add_executable(test_mesh_simplify tests/unit/test_mesh_simplify.cpp)
target_link_libraries(test_mesh_simplify PRIVATE topopt)
add_test(NAME mesh_simplify COMMAND test_mesh_simplify)

# The finish's thin mesh (12-11, plan-weld.md step 1): bounded quadric edge collapse in fixed tiles.
add_executable(test_finish_thin tests/unit/test_finish_thin.cpp)
target_link_libraries(test_finish_thin PRIVATE topopt)
add_test(NAME finish_thin COMMAND test_finish_thin)

# The sample coupon (ruling 2026-11-02, the addition).
add_executable(test_lattice_coupon tests/unit/test_lattice_coupon.cpp)
target_link_libraries(test_lattice_coupon PRIVATE topopt)
add_test(NAME lattice_coupon COMMAND test_lattice_coupon)

# Every mesh core SYNTHESIZES is wound outward (task 2026-08-09-fix-inward-wound-
# normals). Covers marching_cubes, the resample, the written STL and the lattice
# generator's own primitives, with the already-outward importers as the negative
# control that a blanket flip would break.
add_executable(test_mesh_winding tests/unit/test_mesh_winding.cpp)
target_link_libraries(test_mesh_winding PRIVATE topopt)
target_compile_definitions(test_mesh_winding PRIVATE
  MESH_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME mesh_winding COMMAND test_mesh_winding)

# THE ENCLOSED-VOID RULE FOR LATTICE (task 2026-08-05-lattice-void-reaches-
# exterior): the void space inside any lattice must connect to the exterior.
# ADVERSARIAL BY CONSTRUCTION twice over — section A asserts the pre-task
# pipeline happily emits a sealed lattice-filled cavity BEFORE asserting the
# check refuses it, and section C asserts a 26-connected fill (the adjacency the
# SOLID load path uses) calls a corner-touch staircase open while this check does
# not.
add_executable(test_lattice_void tests/unit/test_lattice_void.cpp)
target_link_libraries(test_lattice_void PRIVATE topopt)
add_test(NAME lattice_void COMMAND test_lattice_void)

# The FREEFORM lattice skin (task 2026-07-30-lattice-skin-freeform): the diagrid
# generalised to the arbitrary voxel-derived outer surface. Pins freeform-off ==
# boundary-finish behaviour, and gates overshoot (0.05 mm), keep-out exactness,
# skin connectivity, closed primitives, and determinism on a curved voxel part.
add_executable(test_organic_printability tests/unit/test_organic_printability.cpp)
target_link_libraries(test_organic_printability PRIVATE topopt)
add_test(NAME organic_printability COMMAND test_organic_printability)

add_executable(test_lattice_skin_freeform tests/unit/test_lattice_skin_freeform.cpp)
target_link_libraries(test_lattice_skin_freeform PRIVATE topopt)
target_compile_definitions(test_lattice_skin_freeform PRIVATE
  LATTICE_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME lattice_skin_freeform COMMAND test_lattice_skin_freeform)

# The lattice grading law (handoff 2026-07-29-lattice-grading-law): stress -> a
# certifiable (density, cell size) posture. Tests the bars L2/L4/L5 and read-from-core.
add_executable(test_grading tests/unit/test_grading.cpp)
target_link_libraries(test_grading PRIVATE topopt)
add_test(NAME grading COMMAND test_grading)

add_executable(test_lattice_refusal tests/unit/test_lattice_refusal.cpp)
target_link_libraries(test_lattice_refusal PRIVATE topopt)
add_test(NAME lattice_refusal COMMAND test_lattice_refusal)

# ★ One definition of density -> strut diameter, per type, plus R1's refusal
# (task 2026-09-28-lattice-types-core). Octet must come through bit-for-bit (R9);
# every type without a measured table must refuse rather than borrow octet's.
add_executable(test_strut_diameter_per_type tests/unit/test_strut_diameter_per_type.cpp)
target_link_libraries(test_strut_diameter_per_type PRIVATE topopt)
add_test(NAME strut_diameter_per_type COMMAND test_strut_diameter_per_type)

# ★ The production strut cell IS the measured cell (lattice types round 1, go-live
# item 1). Compiles core/tests/harness/tensor_library_nine_probe.cpp's own source (its
# main renamed) and compares its table with lattice_strut_cell() element for element.
# The probe uses Eigen, so it is gated like the other Eigen tests.
# ★ The go-live bars every live strut type holds in core (lattice types round 1):
# ownership on a holed region, determinism, one connected solid, the facts the app
# reads, the print-tests loader against the COMMITTED maintainer file, the sample block.
add_executable(test_lattice_types tests/unit/test_lattice_types.cpp)
target_link_libraries(test_lattice_types PRIVATE topopt)
target_compile_definitions(test_lattice_types PRIVATE
  LATTICE_PRINT_TESTS_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/lattice_print_tests.json")
add_test(NAME lattice_types COMMAND test_lattice_types)

# ★ The sheet lattices (K2): the TPMS field, and generate_tpms's mesh closed, manifold,
# deterministic, inside the part and at the solid fraction's volume.
add_executable(test_tpms tests/unit/test_tpms.cpp)
target_link_libraries(test_tpms PRIVATE topopt)
add_test(NAME tpms COMMAND test_tpms)

if(Eigen3_FOUND)
  add_executable(test_strut_cell tests/unit/test_strut_cell.cpp)
  target_link_libraries(test_strut_cell PRIVATE topopt Eigen3::Eigen)
  add_test(NAME strut_cell COMMAND test_strut_cell)
endif()

# Each lattice type's open look and the width at which it closes up (lattice_width_bounds):
# every strut type's recomputed from its canonical cell, the sheets' pinned to their field.
add_executable(test_lattice_width_bounds tests/unit/test_lattice_width_bounds.cpp)
target_link_libraries(test_lattice_width_bounds PRIVATE topopt)
add_test(NAME lattice_width_bounds COMMAND test_lattice_width_bounds)

# The lattice rebuild's layout engine: where lattice goes, cells, struts, bars, joins,
# skin, rim, cover, pieces and the session (docs/design/lattice-rebuild/02-tests.md).
add_executable(test_lattice_layout tests/unit/test_lattice_layout.cpp)
target_link_libraries(test_lattice_layout PRIVATE topopt)
add_test(NAME lattice_layout COMMAND test_lattice_layout)
# notes29 (his iPad notes on release 20, 2026-11-25): with Allow quilt off no strut type is laid past its own limits
# (no cell under the open floor, no strut past the open look), in every mode; no holes in a region (no cell laid with
# nothing in it); an even outline (no cut cell opened at the part's edge with no strut in it).
add_executable(test_lattice_quilt_holes tests/unit/test_lattice_quilt_holes.cpp)
target_link_libraries(test_lattice_quilt_holes PRIVATE topopt)
add_test(NAME lattice_quilt_holes COMMAND test_lattice_quilt_holes)
# ★ notes30 SA1 (Structural Auto, REMOVE.md): the strut law turned round (the lightest density that holds the target)
# against the law itself for the 9 types with a law, and its field form.
add_executable(test_strut_sizing tests/unit/test_strut_sizing.cpp)
target_link_libraries(test_strut_sizing PRIVATE topopt)
add_test(NAME strut_sizing COMMAND test_strut_sizing)
# Stage F: the printable mesh made from the layout (one closed piece as a slicer reads it,
# sealed lattice kept, bridges, what the layer check asks left out, posts, cancel). Without
# the Manifold library the writer says it cannot, and the test checks that it says so.
add_executable(test_lattice_layout_mesh tests/unit/test_lattice_layout_mesh.cpp)
target_link_libraries(test_lattice_layout_mesh PRIVATE topopt)
add_test(NAME lattice_layout_mesh COMMAND test_lattice_layout_mesh)
# Organic stage 1b (O3, O4): the owner's Traced placement through the new engine, on made-up parts and fields.
add_executable(test_organic_traced tests/unit/test_organic_traced.cpp)
target_link_libraries(test_organic_traced PRIVATE topopt)
add_test(NAME organic_traced COMMAND test_organic_traced)
# Organic, Grown (G1 to G12): the owner's Grown placement written new in the new engine, on made-up parts and fields.
add_executable(test_organic_grown tests/unit/test_organic_grown.cpp)
target_link_libraries(test_organic_grown PRIVATE topopt)
target_compile_definitions(test_organic_grown PRIVATE
  ORGANIC_GROWN_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME organic_grown COMMAND test_organic_grown)
# Organic rules D to T (brief L1): one pin per rule, and the stated-reference and link-width checks, on made-up parts.
add_executable(test_organic_rules tests/unit/test_organic_rules.cpp)
target_link_libraries(test_organic_rules PRIVATE topopt)
target_compile_definitions(test_organic_rules PRIVATE
  ORGANIC_RULES_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME organic_rules COMMAND test_organic_rules)
# The lattice file job: its JSON becomes the settings the bridge would make, a part goes in
# and a whole binary STL comes out, and every refusal is one plain line, its word, its exit
# code and no file. Without the Manifold library the job says it cannot, and that is checked.
add_executable(test_lattice_layout_file tests/unit/test_lattice_layout_file.cpp)
target_link_libraries(test_lattice_layout_file PRIVATE topopt)
target_compile_definitions(test_lattice_layout_file PRIVATE
  LATTICE_FILE_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
if(ZLIB_FOUND)   # OF5: the test inflates the 3MF it reads back
  target_link_libraries(test_lattice_layout_file PRIVATE ZLIB::ZLIB)
  target_compile_definitions(test_lattice_layout_file PRIVATE TOPOPT_HAVE_ZLIB)
endif()
add_test(NAME lattice_layout_file COMMAND test_lattice_layout_file)
# SPEED 11-22: the print check's overhang read on a grid gives exactly the every-bar answers.
add_executable(test_weave_findings_grid tests/unit/test_weave_findings_grid.cpp)
target_link_libraries(test_weave_findings_grid PRIVATE topopt)
add_test(NAME weave_findings_grid COMMAND test_weave_findings_grid)
# His print orientation (P3): the part's overhangs painted as support enforcers, and the 3MF that tells the slicer.
add_executable(test_support_paint tests/unit/test_support_paint.cpp)
target_link_libraries(test_support_paint PRIVATE topopt)
target_compile_definitions(test_support_paint PRIVATE SUPPORT_PAINT_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
if(ZLIB_FOUND)
  target_link_libraries(test_support_paint PRIVATE ZLIB::ZLIB)
  target_compile_definitions(test_support_paint PRIVATE TOPOPT_HAVE_ZLIB)
endif()
add_test(NAME support_paint COMMAND test_support_paint)
# His print orientation (P4): the six candidates and the one rule (recommend_print_orientation).
add_executable(test_print_orientation tests/unit/test_print_orientation.cpp)
target_link_libraries(test_print_orientation PRIVATE topopt)
add_test(NAME print_orientation COMMAND test_print_orientation)
# ★ notes29 (P8, his print orientation on the iPad): a lay in the print frame turned back to the model frame (exact,
# inverted); the iPad's turned Organic lay is the print file's, bar for bar; its growth climbs the kept up.
add_executable(test_print_frame_turn tests/unit/test_print_frame_turn.cpp)
target_link_libraries(test_print_frame_turn PRIVATE topopt)
target_compile_definitions(test_print_frame_turn PRIVATE TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME print_frame_turn COMMAND test_print_frame_turn)
# Organic cut 2 (brief E1, rules OF1..): the file as the solid plus unmerged closed tubes. The test makes its reference
# unions with Manifold, so it is registered only where the writer has it.
if(manifold_FOUND)
  add_executable(test_weave_tubes tests/unit/test_weave_tubes.cpp)
  target_link_libraries(test_weave_tubes PRIVATE topopt manifold::manifold)
  target_compile_definitions(test_weave_tubes PRIVATE
    WEAVE_TUBES_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME weave_tubes COMMAND test_weave_tubes)
endif()

# Harness-side lattice material model C(rho) (multiscale-lattice-feasibility
# probe, 2026-07-31). The model itself lives in tests/harness/
# lattice_material_model.hpp (nothing in production consumes it); this test
# pins its transcription to the production tensor library and its
# admissibility/continuity/sensitivity contracts.
add_executable(test_lattice_material_model
               tests/unit/test_lattice_material_model.cpp)
target_link_libraries(test_lattice_material_model PRIVATE topopt)
add_test(NAME lattice_material_model COMMAND test_lattice_material_model)

# The OPTIMISER and MANUFACTURING readings of the harness void topology
# (task 2026-08-13-in-region-drainability). plsm_topology.hpp's `in_region` is a
# template parameter; levelset_probe passes the ACTIVE set, which excludes the
# frozen region, so a pocket walled in by a bolt boss scores as drainable. That
# is right for the design region and wrong for the printer. This test pins BOTH
# readings on one fixture so neither can drift into the other.
add_executable(test_plsm_topology_drainability
               tests/unit/test_plsm_topology_drainability.cpp)
target_link_libraries(test_plsm_topology_drainability PRIVATE topopt)
add_test(NAME plsm_topology_drainability COMMAND test_plsm_topology_drainability)

# The PRODUCTION multiscale lattice material model (task multiscale-lattice-to):
# the C(rho) curve the SIMP loop's material law becomes, its analytic
# sensitivities against central differences, the exact three-block element
# decomposition the multiscale compliance leans on, and the feasible-set
# projection with its volume charge. Sibling of lattice_material_model above,
# which pins the harness prototype this was promoted from.
add_executable(test_multiscale_material tests/unit/test_multiscale_material.cpp)
target_link_libraries(test_multiscale_material PRIVATE topopt)
add_test(NAME multiscale_material COMMAND test_multiscale_material)

# THE LATTICE DENSITY FIELD over a frozen region (task 2026-08-13-lattice-as-a-
# material). The C0 bar R1 rests on, decided at the resolver where it needs no
# solve; the two floors (homogenisation and printability) that bind in OPPOSITE
# directions and are never merged into one verdict; the beta field's analytic
# Jacobian against a central difference; and every refusal.
# ★ BAR R1 as a GUARD, not a measurement: Lattice(f = 1.0) must be BYTE-IDENTICAL
# to Solid, checked over a WHOLE minimize_plastic run — pins, material law,
# volume budget, ladder, certification, receipt — on a synthetic wall that runs in
# seconds. "Byte-identical" is scale-independent, so his 468k-voxel part learns
# the same bit for hours of solve; this learns it on every CI build forever.
# Carries its own POSITIVE CONTROL (the same arming at f = 0.30 must move the
# design and the mass), so it cannot pass by the feature doing nothing.
add_executable(test_frozen_lattice_c0 tests/validation/test_frozen_lattice_c0.cpp)
target_link_libraries(test_frozen_lattice_c0 PRIVATE topopt)
target_compile_definitions(test_frozen_lattice_c0 PRIVATE
  MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
  SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
add_test(NAME frozen_lattice_c0 COMMAND test_frozen_lattice_c0)

add_executable(test_lattice_density_field tests/unit/test_lattice_density_field.cpp)
target_link_libraries(test_lattice_density_field PRIVATE topopt)
target_include_directories(test_lattice_density_field PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(test_lattice_density_field PRIVATE
  MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")
add_test(NAME lattice_density_field COMMAND test_lattice_density_field)

# De-homogenization probe instrument (lattice-dehomogenization probe,
# 2026-07-31). The probe itself (tests/harness/lattice_dehomog_probe.cpp,
# Eigen, offline) measures macro->strut stress amplification; this test pins
# the instrument to production without Eigen: KUBC affine patch (K==1 on a
# solid block), superposition exactness, the production octet rho mapping the
# radii are calibrated through, hex8_stress affine consistency, and the cubic
# eigenspace split the probe's dev/vol bound rests on.
add_executable(test_lattice_dehomog tests/unit/test_lattice_dehomog.cpp)
target_link_libraries(test_lattice_dehomog PRIVATE topopt)
add_test(NAME lattice_dehomog COMMAND test_lattice_dehomog)
# Harness-side surface stiffness numerics (surface-stiffness probe,
# 2026-07-31). The model lives in tests/harness/surface_stiffness_model.hpp
# (nothing in production consumes it); this test pins its integrator to the
# production element bit-for-bit, the rod-Voigt smear and cubic projection to
# their analytic values, the embedded-bar coupling to the pin-jointed bar, and
# the harness assembled solver to the production fea_solve energy. Uses Eigen
# directly (the harness solver), so it is gated like assembly.cpp.
if(Eigen3_FOUND)
  add_executable(test_surface_stiffness_model
                 tests/unit/test_surface_stiffness_model.cpp)
  target_link_libraries(test_surface_stiffness_model PRIVATE topopt Eigen3::Eigen)
  add_test(NAME surface_stiffness_model COMMAND test_surface_stiffness_model)
endif()

# Pseudo-face segmentation + the STL/3MF import adapter (handoff 134). The
# synthetic meshes are built in code; the determinism and refusal tests write
# throwaway STLs, so they need a writable directory that is not the source tree.
add_executable(test_segment tests/unit/test_segment.cpp)
target_link_libraries(test_segment PRIVATE topopt)
target_compile_definitions(test_segment PRIVATE
  SEGMENT_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
  MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh")
add_test(NAME mesh_segmentation COMMAND test_segment)

# Face overrides: the paint-mode sidecar + painted pseudo-face primitive
# (handoff 2026-07-24). Always built (mesh-only: STL import, voxelize, face_tag).
add_executable(test_face_overrides tests/unit/test_face_overrides.cpp)
target_link_libraries(test_face_overrides PRIVATE topopt)
target_compile_definitions(test_face_overrides PRIVATE
  OVERRIDES_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME face_overrides COMMAND test_face_overrides)

add_executable(test_voxel tests/unit/test_voxel.cpp)
target_link_libraries(test_voxel PRIVATE topopt)
# The voxelizer test drives the STL cube/sphere fixtures (no OCCT needed), so it
# reuses the same injected fixture directory as the STL test.
target_compile_definitions(test_voxel PRIVATE
  STL_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/stl")
add_test(NAME voxelize COMMAND test_voxel)

# Hex element stiffness test (M2.1). Pure C++/std (no OCCT, no Eigen), so it
# builds and runs in every configuration. Asserts against the human-authored
# reference fixture, whose directory is injected here.
add_executable(test_fea tests/unit/test_fea.cpp)
target_link_libraries(test_fea PRIVATE topopt)
target_compile_definitions(test_fea PRIVATE
  FEA_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/fea")
add_test(NAME hex_element COMMAND test_fea)

# The 2-node spatial frame element (organic-lattice beam FEA). Pure C++/std, no
# Eigen and no fixtures: it asserts against CLOSED FORMS (cantilever bending +
# shear, axial, torsion) and against the shear/bending criterion of Polymers
# 18(16):2003. Builds and runs in every configuration like the hex-element test.
add_executable(test_frame_element tests/unit/test_frame_element.cpp)
target_link_libraries(test_frame_element PRIVATE topopt)
add_test(NAME frame_element COMMAND test_frame_element)

# The beam network: contact welding and the restraint analysis. Pure C++/std.
add_executable(test_beam_network tests/unit/test_beam_network.cpp)
target_link_libraries(test_beam_network PRIVATE topopt)
add_test(NAME beam_network COMMAND test_beam_network)

# Brief E2, item 1: the sparse symmetric solve as one call; Accelerate and Eigen agree on a 20,000-beam frame.
add_executable(test_sparse_ldlt tests/unit/test_sparse_ldlt.cpp)
target_link_libraries(test_sparse_ldlt PRIVATE topopt)
add_test(NAME sparse_ldlt COMMAND test_sparse_ldlt)

# Brief E2, item 8: the Organic strength check's frame of beams on made frames (pulled, cantilever, buckling, T-join,
# link, load on open lattice).
add_executable(test_organic_frame tests/unit/test_organic_frame.cpp)
target_link_libraries(test_organic_frame PRIVATE topopt)
add_test(NAME organic_frame COMMAND test_organic_frame)

# The DKT plate-bending triangle. Pure C++/std: rigid-body modes, the
# constant-curvature patch test, and the paper's own plate benchmarks.
add_executable(test_dkt_plate tests/unit/test_dkt_plate.cpp)
target_link_libraries(test_dkt_plate PRIVATE topopt)
add_test(NAME dkt_plate COMMAND test_dkt_plate)

# Orientation candidate generation + support-volume proxy metric (M4.3). Pure
# C++/std (no OCCT, no Eigen): builds its meshes and voxel grids in code, so it
# runs in every configuration like the hex-element test.
add_executable(test_orient tests/unit/test_orient.cpp)
target_link_libraries(test_orient PRIVATE topopt)
add_test(NAME orientation COMMAND test_orient)

# The ORIENTATION-SWEEP invariants (task 2026-08-01-orientation-scoring-probe,
# bar S2). Scoring N build directions against ONE solved field is only sound
# while a short list of structural facts holds: the strut IN-PLANE margin is
# bit-identical in n, the six cube axes give an identical strut INTERLAYER
# margin, no direction can improve it (the PR 263 cross term only ADDS), and the
# octet strut population is the six <110> axes in equal measure (24n^3 + 12n^2
# fragments — PR 201's 36 per cell), measured from the REAL generator. Pins them
# so a future law/traversal change breaks here rather than silently turning an
# orientation sweep into noise. Pure C++/std like test_orient; gates nothing.
add_executable(test_orient_invariants tests/unit/test_orient_invariants.cpp)
target_link_libraries(test_orient_invariants PRIVATE topopt)
add_test(NAME orientation_invariants COMMAND test_orient_invariants)

# Settings rule engine (M5.1). Pure C++/std (no OCCT, no Eigen): the engine
# consumes settings/rules.json and maps material + stress margin + part size to
# walls/top-bottom layers/infill + pattern (FDM) or a solid-print directive
# (resin). Runs in every configuration; the committed human-seeded rule table's
# absolute path is injected so the real-table boundary tests do not depend on
# the working directory.
add_executable(test_settings tests/unit/test_settings.cpp)
target_link_libraries(test_settings PRIVATE topopt)
target_compile_definitions(test_settings PRIVATE
  SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
add_test(NAME settings COMMAND test_settings)

# App/core capability mirror (task 2026-08-03-retention-designbox-device-failure).
# The app restates a few core REFUSALS so a button can be disabled with the reason;
# PR 285 removed one and the app's copy stayed, shipping a greyed-out control that
# cited a rule the solver no longer had. PR 284's tripwire for exactly this lived in
# the Swift package, which CI has never built — so it is restated here, in the suite
# that gates merges. Pure text over two repo files: no OCCT, no Eigen, no Swift, so
# it runs in every configuration. The repo root is injected because the app sources
# live outside core/.
add_executable(test_app_core_capability_mirror
  tests/unit/test_app_core_capability_mirror.cpp)
target_compile_definitions(test_app_core_capability_mirror PRIVATE
  REPO_ROOT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")
add_test(NAME app_core_capability_mirror COMMAND test_app_core_capability_mirror)

# Job report (M5.2). Pure C++/std (no OCCT, no Eigen): the report data model is
# serialized to a single JSON document and schema-validated. Runs in every
# configuration like the other pure-C++/std tests; no fixture injection (the
# test builds its reports and JSON documents in code).
add_executable(test_report tests/unit/test_report.cpp)
target_link_libraries(test_report PRIVATE topopt)
add_test(NAME report COMMAND test_report)

# STL export round-trip (M6.1). Pure C++/std (no OCCT, no Eigen, no lib3mf): the
# STL writer lives in the always-built src/io/stl.cpp, and the test builds its
# meshes via marching cubes and round-trips them through write_stl_file /
# read_stl_file. Runs in every configuration. EXPORT_TMP_DIR (the build dir) is
# injected so the test writes its temporary files independent of the working
# directory ctest runs from.
add_executable(test_export tests/unit/test_export.cpp)
target_link_libraries(test_export PRIVATE topopt)
target_compile_definitions(test_export PRIVATE
  EXPORT_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME export_stl COMMAND test_export)

# Per-voxel result FIELDS container round-trip (handoff 122). Pure C++/std (no
# OCCT, no Eigen, no lib3mf): write_fields_file lives in the always-built
# src/io/fields.cpp and the test builds a synthetic MinimizePlasticResult in code,
# so it runs in every configuration. FIELDS_TMP_DIR (the build dir) is injected so
# the test writes its temporary containers independent of ctest's working dir.
add_executable(test_fields tests/unit/test_fields.cpp)
target_link_libraries(test_fields PRIVATE topopt)
target_compile_definitions(test_fields PRIVATE
  FIELDS_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME fields COMMAND test_fields)

# Job-file schema (M6.2). Pure C++/std (no OCCT, no Eigen, no lib3mf): the
# parser lives in the always-built src/cli/job.cpp, so the schema test runs in
# every configuration. The committed demo fixture's directory is injected — the
# fixture DEFINES the schema (DECISIONS.md 2026-07-09) and the test asserts the
# on-disk job parses to exactly its committed values.
add_executable(test_job tests/unit/test_job.cpp)
target_link_libraries(test_job PRIVATE topopt)
target_compile_definitions(test_job PRIVATE
  DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo")
add_test(NAME job_schema COMMAND test_job)
# The carve's job keys (stage 7 step 9; stage-7-app-plan.md section B2): carve_path, carve_redo, carve_finish and
# their blocks, the refusals, the keys not in this build, old jobs unchanged, the setup fingerprint. Pure C++/std.
add_executable(test_job_carve tests/unit/test_job_carve.cpp)
target_link_libraries(test_job_carve PRIVATE topopt)
target_compile_definitions(test_job_carve PRIVATE
  DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo")
add_test(NAME job_schema_carve COMMAND test_job_carve)
# The carve's words on screen (release 30, his 12-12 answer; carve_words.hpp): the pick's reasons word for word, the
# margin rounded down so a failing shape never reads as passing, a failed run's one sentence. Header only.
add_executable(test_carve_words tests/unit/test_carve_words.cpp)
target_link_libraries(test_carve_words PRIVATE topopt)
add_test(NAME carve_words COMMAND test_carve_words)

# Surface-resample smoothing (handoff 086). Pure C++/std (no OCCT, no Eigen, no
# lib3mf): resample_field / marching_cubes_resampled live in the always-built
# src/mesh/mesh.cpp, and the test builds a synthetic grayscale blob in code, so
# it runs in every configuration like the other geometry tests.
add_executable(test_resample tests/unit/test_resample.cpp)
target_link_libraries(test_resample PRIVATE topopt)
add_test(NAME resample COMMAND test_resample)

# Warm-start restrict / prolong utilities (handoff 110, Part B). Pure geometry
# (src/simp/warm_start.cpp is Eigen-free and in the always-built base library), so
# the upsample/restrict/coarsen operators unit-test in every configuration like
# the other geometry tests.
add_executable(test_warm_start tests/unit/test_warm_start.cpp)
target_link_libraries(test_warm_start PRIVATE topopt)
add_test(NAME warm_start COMMAND test_warm_start)

# Shape-aware clearance rasterizer (handoff 100). Pure C++/std (no OCCT, no
# Eigen): mask_clearance_region lives in the always-built src/voxel/clearance.cpp
# and the test builds a synthetic cylinder+plane StepModel in code, so it runs in
# every configuration like the other geometry tests.
add_executable(test_clearance tests/unit/test_clearance.cpp)
target_link_libraries(test_clearance PRIVATE topopt)
add_test(NAME clearance COMMAND test_clearance)

# Constrained Taubin smoothing (handoff 2026-07-26-constrained-smooth-ui). Pure
# C++/std (no OCCT, no Eigen): src/mesh/smooth.cpp + src/voxel/{voxelize,clearance}
# are always built and the test constructs synthetic meshes + a cylinder predicate
# in code, so it runs in every configuration. Covers bars S1 (frozen=bit-identical),
# S2 (min-feature constraint stops a thinning), S4 (volume drift vs bound), S5
# (determinism), S6 (strength 0 = identity).
# The S2 CONSTRAINT BARS for the two candidate surface operators (task
# 2026-08-06-smoothing-operator-bakeoff, bar R2). Each of C1 / C2 / C3 is a PAIR
# of arms: the unconstrained arm asserts the damage actually happens, the
# constrained arm asserts it does not. Pure C++/std like test_smooth (meshes are
# built in code from synthetic fields via marching_cubes), so it runs in every
# configuration.
add_executable(test_surface_operator tests/unit/test_surface_operator.cpp)
target_link_libraries(test_surface_operator PRIVATE topopt)
add_test(NAME surface_operator COMMAND test_surface_operator)

add_executable(test_smooth tests/unit/test_smooth.cpp)
target_link_libraries(test_smooth PRIVATE topopt)
add_test(NAME smooth COMMAND test_smooth)

# CAD-face projection (task 2026-08-06-cad-face-projection), bar R2. A fixture
# with a KNOWN plane and a KNOWN cylinder goes through the shipped export path
# and the test asserts BOTH halves: the exported surface is measurably OFF
# nominal before, and EXACTLY on nominal after. Pure C++/std — the StepModel is
# built in code, so no OCCT, no Eigen — and it therefore gates every CI config.
add_executable(test_cad_project tests/unit/test_cad_project.cpp)
target_link_libraries(test_cad_project PRIVATE topopt)
add_test(NAME cad_project COMMAND test_cad_project)

# THE REGION LAYER (task 2026-08-14-face-regions §1). Hand-built StepModel, so
# no OCCT and no Eigen — it gates every CI config, which is what a layer this
# load-bearing needs. Its headline assertion is that a one-member zero-cut
# region tags EXACTLY the voxels tag_step_face tags: regions are the same
# selection rule under a second name, which is why day one is byte-identical.
add_executable(test_face_region tests/unit/test_face_region.cpp)
target_link_libraries(test_face_region PRIVATE topopt)
add_test(NAME face_region COMMAND test_face_region)

# A REGION AS A LATTICE REGION (task 2026-08-15-lattice-regions). The seam
# between a pointwise PREDICATE and a VOXEL SET: the mask branch of the one
# membership predicate, the mask's own grid, the exact cell-box tests that
# replace the Lipschitz bound, and bar R5 — protection and lattice select the
# same voxels at the same declared depth. Hand-built StepModel, no OCCT.
add_executable(test_lattice_region_mask tests/unit/test_lattice_region_mask.cpp)
target_link_libraries(test_lattice_region_mask PRIVATE topopt)
add_test(NAME lattice_region_mask COMMAND test_lattice_region_mask)

# BOTH DEFAULTS ARE ARMED (task 2026-08-06-arm-projection-and-void-check).
# `output.project_cad_faces` and `lattice.require_lattice_void_reaches_exterior`
# now default to TRUE. The default lives in the CORE so the CLI and the
# on-device bridge cannot disagree about it — the shape the dropped outer wall
# line width already took once. Asserts the struct default, the absent-key
# parse, and BOTH explicit directions (the OFF control is what lets the same
# job be run both ways). Pure C++/std, so it gates every CI configuration.
add_executable(test_default_arming tests/unit/test_default_arming.cpp)
target_link_libraries(test_default_arming PRIVATE topopt)
add_test(NAME default_arming COMMAND test_default_arming)

# The BRUSH — per-region smoothing strength (handoff 2026-08-02-smoothing-page).
# Bar AE1 at PR 200's own standard and on PR 200's own specimen: the committed
# REAL ladder variant (variant_030.stl, 4344 verts) from the constrained-smooth
# evidence, frozen against the same resolved bolt-bore predicate, compared with
# std::memcmp on the raw doubles at every brush strength. Also pins BR4 — an empty
# weight vector is the pre-brush smoother byte for byte, so every shipped uniform
# caller is untouched. Pure C++/std like test_smooth, so it runs in every config.
add_executable(test_smooth_brush tests/validation/test_smooth_brush.cpp)
target_link_libraries(test_smooth_brush PRIVATE topopt)
target_compile_definitions(test_smooth_brush PRIVATE
  SMOOTH_VARIANT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../docs/handoffs/evidence/2026-07-26-constrained-smooth-ui/run")
add_test(NAME smooth_brush COMMAND test_smooth_brush)

# Observability primitives (handoff 114): the float16 codec, the per-iteration
# CSV schema (GOLDEN), density-snapshot write/read round-trip, SnapshotCapture
# cadence + cap eviction, and the run version record. All live in the always-built
# Eigen-free src/simp/observability.cpp, so this runs in every configuration like
# the other pure-C++/std tests. EXPORT_TMP_DIR (the build dir) is injected for the
# temporary files it writes.
add_executable(test_observability tests/unit/test_observability.cpp)
target_link_libraries(test_observability PRIVATE topopt)
target_compile_definitions(test_observability PRIVATE
  EXPORT_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME observability COMMAND test_observability)

# Global FEA assembly/solve test (M2.2). Builds its 2x1x1 grid in code (no
# fixture) and needs the fea_solve implementation, so it is gated on Eigen like
# assembly.cpp. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
if(Eigen3_FOUND)
  add_executable(test_assembly tests/unit/test_assembly.cpp)
  target_link_libraries(test_assembly PRIVATE topopt)
  add_test(NAME fea_assembly COMMAND test_assembly)

  # Uniform-traction surface load test (M7.6-core / MOD-F1 D7). Builds its grids
  # in code (no fixture) and drives traction_loads, which lives in assembly.cpp,
  # so it is gated on Eigen the same way. CI configures with
  # -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_traction tests/unit/test_traction.cpp)
  target_link_libraries(test_traction PRIVATE topopt)
  add_test(NAME traction_loads COMMAND test_traction)

  # Jacobi-preconditioned CG solver test (M2.3). Builds its grids in code (incl.
  # a 64^3 convergence gate) and needs fea_solve_cg, so it is gated on Eigen like
  # assembly.cpp. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_cg tests/unit/test_cg.cpp)
  target_link_libraries(test_cg PRIVATE topopt)
  add_test(NAME fea_cg COMMAND test_cg)

  # Geometric-multigrid-preconditioned CG solver test (handoff 072). Proves
  # MG-CG solves the IDENTICAL system as the Jacobi-CG fea_solve_cg (same field
  # on the exact patch, the direct solve, and a SIMP soft-void graded grid), that
  # the void-gate / validation / fallback behaviour matches, and the speedup gate
  # (MG-CG converges in <= 60 iterations at 32^3 and 64^3, vs Jacobi's hundreds).
  # Needs fea_solve_mgcg (multigrid.cpp), so it is gated on Eigen like assembly.cpp.
  # CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_mgcg tests/unit/test_mgcg.cpp)
  target_link_libraries(test_mgcg PRIVATE topopt)
  add_test(NAME fea_mgcg COMMAND test_mgcg)

  # Matrix-free operator + matrix-free CG test (handoff: matrix-free operator).
  # Proves the matrix-free apply equals the ASSEMBLED K*u DOF-for-DOF (operator
  # equality), that matrix-free CG converges to the SAME field as fea_solve_cg
  # (incl. the ill-conditioned SIMP soft-void grid), that the void-gate /
  # validation behaviour matches, and that the operator's storage is a
  # grid-independent constant (memory evidence — no assembled K). Needs
  # fea_matfree_* / fea_assembled_apply / fea_solve_cg, so it is gated on Eigen
  # like assembly.cpp. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always
  # runs.
  add_executable(test_matfree tests/unit/test_matfree.cpp)
  target_link_libraries(test_matfree PRIVATE topopt)
  add_test(NAME fea_matfree COMMAND test_matfree)

  # Matrix-free geometric-multigrid CG test (handoff 078). Proves the matrix-free
  # MG-CG solves the IDENTICAL system as the assembled fea_solve_mgcg /
  # fea_solve_cg (same field DOF-for-DOF on a solid 32^3 grid AND an
  # ill-conditioned SIMP soft-void graded 32^3 grid), that its V-cycle is SPD (CG
  # converges), that the void-gate / validation / fallback behaviour matches the
  # assembled path, and the MEMORY evidence — no assembled FINE operator (the fine
  # footprint is a grid-independent 576 doubles; the matrix-free hierarchy's
  # assembled coarse-only nnz is a small, shrinking fraction of the assembled
  # hierarchy's). Needs fea_solve_mgcg_matfree (multigrid.cpp), so it is gated on
  # Eigen like assembly.cpp. CI configures with -DTOPOPT_REQUIRE_DEPS=ON.
  add_executable(test_mgcg_matfree tests/unit/test_mgcg_matfree.cpp)
  target_link_libraries(test_mgcg_matfree PRIVATE topopt)
  add_test(NAME fea_mgcg_matfree COMMAND test_mgcg_matfree)

  # Multigrid COMPONENT TUNING tripwire (task: multigrid-component-sweep). That
  # task parameterised the V-cycle recipe so it could be swept; this asserts
  # every effective default still equals its shipped LITERAL, that the override
  # surface bites, and that mg_reset_tuning leaves the solve bit-identical. Uses
  # the internal fea_matfree.hpp (src/ on the include path) because the tuning
  # surface is deliberately NOT public API.
  add_executable(test_mg_tuning tests/unit/test_mg_tuning.cpp)
  target_link_libraries(test_mg_tuning PRIVATE topopt)
  target_include_directories(test_mg_tuning PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME fea_mg_tuning COMMAND test_mg_tuning)

  # SAFE-SMOOTHER RETRY tripwire (thin-wall solver cure S3 + S5 gate + arm G):
  # lambda_max(D_l1^-1 A) <= 1 and a positive-definite l1 V-cycle (red control:
  # the shipped omega is indefinite at nu = 0.38), bit-identity of solves the
  # shipped path converges, and the floating-speck drop (red control: without
  # it the gated l1 solve stalls). Uses the internal fea_matfree.hpp probes.
  add_executable(test_mg_safe_retry tests/unit/test_mg_safe_retry.cpp)
  target_link_libraries(test_mg_safe_retry PRIVATE topopt)
  target_include_directories(test_mg_safe_retry PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(test_mg_safe_retry PRIVATE
    MG_SAFE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mg_safe")
  add_test(NAME fea_mg_safe_retry COMMAND test_mg_safe_retry)
  # THE CONNECTION RULE (ruling 2026-10-25): every solve takes its LOOSE pieces
  # (26-connected, touching no support or load, any size, hinged or frozen) out
  # of the system; ~290 of them cost the solver nothing.
  add_executable(test_loose_pieces tests/unit/test_loose_pieces.cpp)
  target_link_libraries(test_loose_pieces PRIVATE topopt)
  target_include_directories(test_loose_pieces PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME fea_loose_pieces COMMAND test_loose_pieces)
  # The independent review of the rule (2026-10-26): R1 GenEO setup never counts
  # against the net, R2 a pause is not work, R3 the cap is a rejection not a stop,
  # R4 certification reads a staircase neck at true stiffness, R5 the opt-out scope.
  add_executable(test_loose_review tests/unit/test_loose_review.cpp)
  target_link_libraries(test_loose_review PRIVATE topopt)
  target_include_directories(test_loose_review PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME fea_loose_review COMMAND test_loose_review)

  # Multigrid COARSE-SPACE SEAM tripwire (task: hybrid-amg-coarsening-probe).
  # That task let a measurement harness supply the prolongators for levels 2..
  # (algebraic aggregation from A1 instead of halving the grid). This asserts the
  # seam is UNINSTALLED by default, that an installed-then-cleared hook leaves the
  # solve BIT-IDENTICAL, that the solver rejects every malformed prolongator
  # rather than trusting it, and that a valid non-geometric coarse space changes
  # the hierarchy while reaching the same field. Uses the internal fea_matfree.hpp
  # (src/ on the include path) because the seam is deliberately NOT public API.
  add_executable(test_mg_coarse_hook tests/unit/test_mg_coarse_hook.cpp)
  target_link_libraries(test_mg_coarse_hook PRIVATE topopt)
  target_include_directories(test_mg_coarse_hook PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME fea_mg_coarse_hook COMMAND test_mg_coarse_hook)

  # ALGEBRAIC LEVEL-1 COARSENING tripwire (task: algebraic-level1-coarsening).
  # Asserts the path is DISARMED by library default, that arm-then-disarm leaves
  # a solve BIT-IDENTICAL (THE ONE RULE), that armed it genuinely builds a
  # non-geometric level 1 and still reaches the same field, that a refusal falls
  # back to the geometric builder bit-identically and says why, and that the
  # aggregation is deterministic. Uses only the PUBLIC topopt/fea.hpp surface —
  # unlike the coarse-space seam, the arming dial is public API.
  add_executable(test_mg_algebraic_level1 tests/unit/test_mg_algebraic_level1.cpp)
  target_link_libraries(test_mg_algebraic_level1 PRIVATE topopt)
  target_include_directories(test_mg_algebraic_level1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME fea_mg_algebraic_level1 COMMAND test_mg_algebraic_level1)

  # Matrix-free THREADING determinism guard (matrix-free speed task). The element
  # apply is threaded over a deterministic 8-colour (2x2x2) partition; this proves
  # the result is BIT-IDENTICAL across thread counts (1/2/4/8) and run-to-run, that
  # the threaded matrix-free MG-CG still matches the assembled multigrid DOF-for-DOF
  # within 1e-6 and at the SAME iteration count (078 parity holds with threading
  # on), and that a naive scheduling-dependent scatter would be caught. Drives
  # fea_solve_mgcg_matfree / fea_solve_cg_matfree / fea_matfree_apply with
  # fea_set_matfree_threads, so it is gated on Eigen like the other matrix-free
  # tests. CI configures with -DTOPOPT_REQUIRE_DEPS=ON.
  add_executable(test_matfree_threads tests/unit/test_matfree_threads.cpp)
  target_link_libraries(test_matfree_threads PRIVATE topopt)
  add_test(NAME fea_matfree_threads COMMAND test_matfree_threads)

  # Krylov subspace recycling / deflation (handoff 133): exactness against the
  # recycling-off field on BOTH matrix-free regimes, a real net-of-overhead
  # iteration cut on a void-heavy sequence, determinism, opt-in parity, the
  # lifetime/reset plumbing, and long-sequence robustness. Drives
  # fea_solve_cg_matfree / fea_solve_mgcg_matfree, so it is gated on Eigen like
  # the other matrix-free tests. CI configures with -DTOPOPT_REQUIRE_DEPS=ON.
  add_executable(test_recycle tests/unit/test_recycle.cpp)
  target_link_libraries(test_recycle PRIVATE topopt)
  # src/ for fea/recycle.hpp: the SHIPPED-DEFAULTS TRIPWIRE (task 2026-08-03-
  # krylov-recycle-reassessment) asserts the four dials that reassessment was
  # measured against, plus that the phase-timing instrument added by that task is
  # OFF by default — an internal knob, so it is only reachable from src/.
  target_include_directories(test_recycle PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME krylov_recycling COMMAND test_recycle)

  # GenEO two-level deflation guards (handoff 2026-07-29-geneo-arming): library
  # default OFF / inertness, the stagnation trigger, exactness (same field to
  # 1e-6), the reuse/refresh lifecycle and determinism, on the phase-2
  # checkerboard high-contrast composite. Eigen-gated like the solver group.
  add_executable(test_geneo tests/unit/test_geneo.cpp)
  target_link_libraries(test_geneo PRIVATE topopt)
  # src/ on the include path for fea/geneo.hpp's harness-only probe override
  # surface: the engagement-gate test (handoff 2026-08-02-geneo-disarm) opens the
  # threshold from outside to pin the ENGAGE branch as well as the DECLINE one.
  target_include_directories(test_geneo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME geneo_twolevel COMMAND test_geneo)

  # Matrix-free cubic lattice path guards (handoff 2026-08-01-multiscale-
  # production-wiring): library default OFF, apply/solve exactness vs the
  # assembled lattice operator (<= 1e-12 / iterations within 1), all-scalar
  # bit-identity, the armed route, the GenEO moduli-fingerprint invalidation on
  # a tensor-only design change, and recycling exactness across a tensor
  # change. Eigen-gated like the solver group.
  add_executable(test_matfree_cubic tests/unit/test_matfree_cubic.cpp)
  target_link_libraries(test_matfree_cubic PRIVATE topopt)
  # src/ for fea/geneo.hpp's harness-only probe surface: bar 6 opens the
  # ENGAGEMENT GATE (handoff 2026-08-02-geneo-disarm) so the moduli
  # fingerprint's refresh is OBSERVABLE, and asserts the closed-gate branch too.
  target_include_directories(test_matfree_cubic PRIVATE
                             ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME matfree_cubic_lattice COMMAND test_matfree_cubic)

  # V1 validation gate (M2.4): cantilever + simply-supported beams vs
  # Euler-Bernoulli with convergence across 3 resolutions, plus the von Mises
  # stress field output. Builds its beam grids in code (no fixture) and drives
  # fea_solve_cg / fea_von_mises_field, so it is gated on Eigen. CI configures
  # with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_beam tests/validation/test_beam.cpp)
  target_link_libraries(test_beam PRIVATE topopt)
  add_test(NAME beam_validation COMMAND test_beam)

  # V4 validation gate (M4.2): self-weight loading (self_weight_loads) and the
  # column-under-gravity axial-stress check. Builds its grids in code (no
  # fixture) and drives self_weight_loads / fea_solve / hex8_stress, so it is
  # gated on Eigen. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always
  # runs.
  add_executable(test_v4 tests/validation/test_v4.cpp)
  target_link_libraries(test_v4 PRIVATE topopt)
  add_test(NAME gate_v4 COMMAND test_v4)

  # V5 validation gate (M4.4): orientation scoring (score_orientations /
  # max_interlayer_tension) on the hook fixture — the support proxy combined with
  # the z_knockdown-penalized max tension across layer planes must rank the
  # correct build direction first. Imports hook.stl, voxelizes, tags the load
  # case, drives fea_solve + hex8_stress to build the stress field, then scores.
  # Needs the FEA solve, so it is gated on Eigen; the fixture directory is
  # injected so the test does not depend on the working directory. CI configures
  # with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_v5 tests/validation/test_v5.cpp)
  target_link_libraries(test_v5 PRIVATE topopt)
  target_compile_definitions(test_v5 PRIVATE
    ORIENT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/orient")
  add_test(NAME gate_v5 COMMAND test_v5)

  # BUILD DIRECTION SEPARATION (task 2026-08-01-build-direction-separation).
  # Pins that the build-plate normal is its own input (resolve_build_direction is
  # the ONE derivation, and no production site re-derives it), that PR 266's
  # measured V5-hook numbers reproduce through the PRODUCTION post-pass, that the
  # gate verdict is computed from the orientation ACTUALLY USED and never from
  # the recommendation, and that PR 266's S2 invariants still fire in production.
  # Needs the FEA solve (Eigen) and reads the same read-only hook fixture as
  # test_v5; TOPOPT_SRC_DIR is injected for the structural grep-assert.
  add_executable(test_build_direction tests/validation/test_build_direction.cpp)
  target_link_libraries(test_build_direction PRIVATE topopt)
  target_compile_definitions(test_build_direction PRIVATE
    ORIENT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/orient"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    TOPOPT_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME build_direction COMMAND test_build_direction)

  # GATE REJECTIONS EXPLAIN THEMSELVES (task
  # 2026-08-02-gate-diagnosis-recommendations). Pins that the diagnosis never
  # moves a verdict (numerically AND structurally), that the motivating WallMount
  # run reproduces (knockdown-bound, 2.7814 raw / 0.5759 effective, infill 67%),
  # that no recommendation survives without being priced through
  # gate_margin_effective, that resolution advice is routed to the min-feature
  # term only, and that orientation advice is PR 271's own ranking row. Needs the
  # FEA solve (Eigen) and reads the same read-only hook fixture as test_v5;
  # TOPOPT_SRC_DIR is injected for the structural grep-assert.
  add_executable(test_gate_diagnosis tests/validation/test_gate_diagnosis.cpp)
  target_link_libraries(test_gate_diagnosis PRIVATE topopt)
  target_compile_definitions(test_gate_diagnosis PRIVATE
    ORIENT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/orient"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TOPOPT_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    TOPOPT_EVIDENCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../evidence/2026-08-02-gate-diagnosis-recommendations")
  add_test(NAME gate_diagnosis COMMAND test_gate_diagnosis)

  # BAKE THE BUILD ORIENTATION INTO THE EXPORTED GEOMETRY (task
  # 2026-08-01-bake-build-orientation). Pins that the exported FILE is the object
  # the certificate describes: the rotation is exact on the cube axes, winding
  # and manifoldness survive, a DECLARED direction is byte-identical to the
  # pre-bake pipeline, the latticed export moves by the same rigid motion with
  # PR 250/253's bars intact, an auto-applied orientation is announced and can
  # never sink a part, and the whole thing is deterministic. Drives run_job end
  # to end (needs Eigen + the mesh fixtures) and reuses test_v5's hook fixture
  # for PR 266's rescue case.
  add_executable(test_bake_build_orientation
    tests/validation/test_bake_build_orientation.cpp)
  target_link_libraries(test_bake_build_orientation PRIVATE topopt)
  target_compile_definitions(test_bake_build_orientation PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    ORIENT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/orient"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME bake_build_orientation COMMAND test_bake_build_orientation)

  # SIMP compliance + sensitivity test (M3.2). Builds its tiny grids in code (no
  # fixture) and drives simp_compliance (density field, penalized stiffness,
  # compliance, finite-difference sensitivity check), so it is gated on Eigen
  # like assembly.cpp / simp.cpp. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so
  # it always runs.
  add_executable(test_simp tests/unit/test_simp.cpp)
  target_link_libraries(test_simp PRIVATE topopt)
  add_test(NAME simp COMMAND test_simp)

  # SEMDOT's smooth-edged volume-fraction map (task 2026-08-08-semdot-does-it-
  # come-out-smoother): volume exactness, the uniform passthrough the tie rule
  # buys, the sub-voxel content that is the whole point of the mode, pin
  # preservation, bit-identical re-derivation, and every REFUSAL of a mechanism
  # SEMDOT subsumes. semdot.cpp itself is Eigen-free, but the refusal half drives
  # simp_optimize, so the test is gated on Eigen like test_simp. CI configures
  # with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_semdot tests/unit/test_semdot.cpp)
  target_link_libraries(test_semdot PRIVATE topopt)
  add_test(NAME semdot COMMAND test_semdot)

  # THE PARAMETRIC LEVEL SET on the production path (task
  # 2026-08-10-plsm-production): the frozen set held above the iso by the smooth
  # boolean (the load-path guarantee PR 324's every-fit-rejected finding paid
  # for), Empty NOT being a keep-out, the per-axis knot rule refusing the slab
  # trap, the conditional Heaviside projection staying DISARMED on a parametric
  # rung, and every refusal. Drives plsm_optimize and minimize_plastic's arming
  # predicate, so it is Eigen-gated like test_simp. CI configures with
  # -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_plsm tests/unit/test_plsm.cpp)
  target_link_libraries(test_plsm PRIVATE topopt)
  add_test(NAME plsm COMMAND test_plsm)

  # Physical filter radius (M7.rmin): the mm->voxel density-filter radius scaling
  # (physical_filter_radius) that makes the minimum member thickness resolution
  # independent. Pure arithmetic, but the symbol lives in simp.cpp (topopt), so
  # gate it on Eigen like test_simp. CI configures with -DTOPOPT_REQUIRE_DEPS=ON,
  # so it always runs.
  add_executable(test_rmin tests/unit/test_rmin.cpp)
  target_link_libraries(test_rmin PRIVATE topopt)
  add_test(NAME rmin COMMAND test_rmin)

  # MBB validation gate (M3.3): a 2D-equivalent MBB slice driven through the
  # density filter + Optimality-Criteria update reproduces the classic 99-line
  # MBB result pattern. Builds its grid in code (no fixture) and drives
  # make_density_filter / oc_update / simp_compliance, so it is gated on Eigen
  # like simp.cpp. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_mbb tests/validation/test_mbb.cpp)
  target_link_libraries(test_mbb PRIVATE topopt)
  add_test(NAME mbb_validation COMMAND test_mbb)

  # Gate V2 validation (M3.4): the full 3D volume-fraction-targeted SIMP loop
  # (simp_optimize) on the 3D cantilever + clamped-beam benchmarks vs the
  # human-authored reference values in tests/fixtures/benchmarks.json. Drives
  # make_density_filter / simp_compliance / oc_update / simp_optimize, so it is
  # gated on Eigen like simp.cpp. The fixture directory is injected so the test
  # does not depend on the working directory ctest runs from. CI configures with
  # -DTOPOPT_REQUIRE_DEPS=ON, so it always runs in the pipeline.
  add_executable(test_gate_v2 tests/validation/test_gate_v2.cpp)
  target_link_libraries(test_gate_v2 PRIVATE topopt)
  target_compile_definitions(test_gate_v2 PRIVATE
    BENCH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
  add_test(NAME gate_v2 COMMAND test_gate_v2)

  # Gate V3 property suite (M3.5): marching cubes on the final density
  # (threshold 0.5) + mesh cleanup, and the §7 V3 property checks (watertight,
  # single connected component, Load/Fixture retention, min feature size) run on
  # a real SIMP optimizer output. The marching-cubes / cleanup / property
  # functions live in the always-built mesh + voxel TUs, but the end-to-end run
  # drives simp_optimize, so the test is gated on Eigen like the other optimizer
  # tests. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_v3 tests/property/test_v3.cpp)
  target_link_libraries(test_v3 PRIVATE topopt)
  add_test(NAME property_v3 COMMAND test_v3)

  # Multi-variant runner (M3.6): one job -> several volume fractions -> one
  # design + printable mesh per fraction + the per-variant compliance report
  # (simp_optimize_variants). Drives simp_optimize per fraction and the
  # marching-cubes / cleanup / check_v3 path, so it is gated on Eigen like the
  # other optimizer tests. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it
  # always runs.
  add_executable(test_variants tests/unit/test_variants.cpp)
  target_link_libraries(test_variants PRIVATE topopt)
  add_test(NAME variants COMMAND test_variants)

  # Passive regions (M3.7): the per-voxel design mask (Active / FrozenSolid /
  # FrozenVoid) applied through the mask-aware make_density_filter + simp_optimize
  # overloads — keep-out channels come out void and worsen compliance, keep-in
  # regions stay full material, Load/Fixture voxels are structurally retained, and
  # the filter does not bleed across mask boundaries. Drives simp_optimize, so it
  # is gated on Eigen like the other optimizer tests. CI configures with
  # -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_mask tests/property/test_mask.cpp)
  target_link_libraries(test_mask PRIVATE topopt)
  add_test(NAME passive_regions COMMAND test_mask)

  # minimize_plastic end-to-end driver (M5.3): self-weight + descending
  # volume-fraction ladder stopping at the first rung whose worst-case stress
  # margin < 1.5, assembling the M5.2 job report per accepted variant. Builds a
  # cantilever-bracket grid in code (DECISIONS.md reserves tests/fixtures/ to the
  # maintainer) and drives minimize_plastic (simp_optimize), so it is gated on
  # Eigen like the other optimizer tests. The settings rule table's absolute path
  # is injected (like test_settings) so the real table is used. CI configures
  # with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_minimize_plastic tests/validation/test_minimize_plastic.cpp)
  target_link_libraries(test_minimize_plastic PRIVATE topopt)
  target_compile_definitions(test_minimize_plastic PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME minimize_plastic COMMAND test_minimize_plastic)

  # Observability capture (handoff 114) — THE ONE RULE on the REAL driver: a
  # minimize_plastic run with the per-iteration CSV + density snapshots captured
  # yields a BYTE-IDENTICAL design to capture-off, and the capture path is correct
  # end-to-end (CSV rows == total iterations, schema parses, every rung boundary
  # snapshot round-trips within float16). Drives minimize_plastic, so it is
  # Eigen-gated; the real settings rule table and the build-dir temp path are
  # injected. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_observability_capture
    tests/validation/test_observability_capture.cpp)
  target_link_libraries(test_observability_capture PRIVATE topopt)
  target_compile_definitions(test_observability_capture PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    EXPORT_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME observability_capture COMMAND test_observability_capture)

  # M7.anchor-integrity — the diagnosis-064 policy/display fixes on the core
  # mechanisms: the design-mask structural PAD (FIX 1), the reduction-ladder
  # FLOOR (FIX 2, incl. the disabled==legacy byte-identity), and check_v3 /
  # keep_largest_and_marked_components never deleting a frozen anchor island
  # (FIX 3). Drives minimize_plastic (simp_optimize), so it is Eigen-gated like
  # the other optimizer tests; the real settings rule table is injected as in
  # test_minimize_plastic. Builds its parts in code (no fixtures).
  add_executable(test_anchor_integrity tests/validation/test_anchor_integrity.cpp)
  target_link_libraries(test_anchor_integrity PRIVATE topopt)
  target_compile_definitions(test_anchor_integrity PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME anchor_integrity COMMAND test_anchor_integrity)

  # Diagnosis 095 (3D-block fragmentation): an externally loaded tab is retained
  # and its printed field is a single connected body (load + anchor in one
  # component), and the load-case driver REFUSES to silently fall through to a
  # self-weight optimize when its external load is empty (require_external_loads).
  add_executable(test_load_retention_connectivity
    tests/validation/test_load_retention_connectivity.cpp)
  target_link_libraries(test_load_retention_connectivity PRIVATE topopt)
  target_compile_definitions(test_load_retention_connectivity PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME load_retention_connectivity COMMAND test_load_retention_connectivity)

  # Design-domain expansion (M7.dom-core) — the "add material" feature: a
  # user-defined design-volume box expands the run onto a larger grid whose mask
  # freezes the imported part (FrozenSolid), voids the keep-out boxes (FrozenVoid)
  # and opens the rest of the design volume to the optimizer (Active), so it can
  # GROW a gusset into empty space along the load path. The acceptance test builds
  # a thin L-bracket in code and drives minimize_plastic / simp_compliance, so it
  # is Eigen-gated like the other optimizer tests; the real settings rule table is
  # injected as in test_minimize_plastic. CI configures with
  # -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_design_domain tests/validation/test_design_domain.cpp)
  target_link_libraries(test_design_domain PRIVATE topopt)
  target_compile_definitions(test_design_domain PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME design_domain COMMAND test_design_domain)

  # Galerkin block cache guards (handoff 090). The cache reuses the purely
  # GEOMETRIC coarse-operator block W^T Ke W across same-colour elements instead of
  # recomputing it per element, which is where ~92% of the design-box build went
  # (the near-void elements the optimizer may grow into). It is opt-in and default
  # OFF. These guards prove it is a compute saving and NOT an approximation:
  # bit-identical field/iterations vs the uncached build on solid AND soft-void
  # graded grids, 078's assembled-vs-matrix-free iteration parity still holds with
  # it on, and — the decisive guard — the M7.dom gusset case still GROWS the same
  # material into initially-near-void space (a scheme that skipped or froze the
  # void would fail that one). Drives minimize_plastic, so it is Eigen-gated and
  # takes the injected settings rule table like the other optimizer tests.
  add_executable(test_galerkin_cache tests/unit/test_galerkin_cache.cpp)
  target_link_libraries(test_galerkin_cache PRIVATE topopt)
  target_compile_definitions(test_galerkin_cache PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME galerkin_cache COMMAND test_galerkin_cache)

  # THE correctness bar for the standalone analysis entry point (handoff
  # 2026-07-26-constrained-smooth): analyze_fixed_design, handed a variant's OWN
  # converged density, reproduces that variant's certification numbers BIT-FOR-BIT.
  # Drives minimize_plastic + analyze_fixed_design (Eigen), and injects the real
  # settings rule table. CI configures -DTOPOPT_REQUIRE_DEPS=ON.
  # The exported shell is cut at the RUN's printed iso, not at a constant (task
  # 2026-08-09-shell-at-runs-printed-iso). Pins the fact a follow-up task was
  # filed for getting wrong: analyze.cpp:143's `const double kIso = printed_iso`
  # SHADOWS the file-scope 0.5, so check_v3 receives the caller's iso. Drives
  # analyze_fixed_design end to end, so it lives with the other Eigen tests.
  add_executable(test_shell_iso_provenance tests/unit/test_shell_iso_provenance.cpp)
  target_link_libraries(test_shell_iso_provenance PRIVATE topopt)
  add_test(NAME shell_iso_provenance COMMAND test_shell_iso_provenance)

  add_executable(test_analyze_fixed_design tests/unit/test_analyze_fixed_design.cpp)
  target_link_libraries(test_analyze_fixed_design PRIVATE topopt)
  target_compile_definitions(test_analyze_fixed_design PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME analyze_fixed_design COMMAND test_analyze_fixed_design)

  # Release 29, F1 ("not held": a piece is held only when it reaches a support):
  # the rule analyze_job applies before each certification solve (made grids, no
  # solve), the ten-times bound on a made field, and rule (i) through analyze_job on
  # the demo job with a made cube away from its anchors.
  add_executable(test_not_held tests/unit/test_not_held.cpp)
  target_link_libraries(test_not_held PRIVATE topopt)
  target_compile_definitions(test_not_held PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME not_held COMMAND test_not_held)

  # Release 29, F2: with no Load voxel the export carries the bodies that reach an
  # anchor (carrying_body_shells), not the single largest shell. Hand-made grids, no
  # solve.
  add_executable(test_carrying_bodies_no_load tests/unit/test_carrying_bodies_no_load.cpp)
  target_link_libraries(test_carrying_bodies_no_load PRIVATE topopt)
  add_test(NAME carrying_bodies_no_load COMMAND test_carrying_bodies_no_load)

  # THE CERTIFICATION SOLVE IS NOT PURE, AND THIS IS THE BAND THAT FACT JUSTIFIES
  # (task 2026-08-08-lattice-variant-margin-tolerance). Reproduces, in process, the
  # Krylov-recycler divergence that made `lattice_variant` refuse all four rungs of
  # the maintainer's own run, and pins that the band admits it while still refusing
  # a load case off by one part in 10^4. Drives analyze_fixed_design (Eigen).
  add_executable(test_margin_reproduction tests/unit/test_margin_reproduction.cpp)
  target_link_libraries(test_margin_reproduction PRIVATE topopt)
  add_test(NAME margin_reproduction COMMAND test_margin_reproduction)

  # THE RECEIPT IS REAL (handoff 2026-07-28-constrained-smooth-ui, bar S3): a
  # synthetic bar in axial tension, driven through build_production_loadcase and
  # re-certified through analyze_fixed_design, whose worst-case margin DROPS as
  # constrained smoothing rounds its load-bearing section and flips ACCEPTED ->
  # REJECTED at a large enough strength. Also locks S4 (drift under bound), S5
  # (determinism) and S7 (non-convergence -> no false receipt). Drives analyze.cpp
  # (Eigen), so gate on Eigen like test_analyze_fixed_design.
  add_executable(test_smooth_recert_loadcase
    tests/validation/test_smooth_recert_loadcase.cpp)
  target_link_libraries(test_smooth_recert_loadcase PRIVATE topopt)
  add_test(NAME smooth_recert_loadcase COMMAND test_smooth_recert_loadcase)

  # Lattice certification Phase 1 (handoff 2026-07-27-lattice-certification): the
  # cubic element (hex8_stiffness_cubic) and lattice solver (fea_solve_cg_lattice)
  # reduce to the isotropic path bit-for-bit, the octet library returns the measured
  # tensors, and analyze_fixed_design certifies a composite object — carrying the
  # homogenized tensor in the lattice region, keeping the gate constant (C4) and the
  # lattice-OFF path byte-identical (C1). Drives analyze.cpp (Eigen), so gate on Eigen.
  add_executable(test_lattice_certification tests/validation/test_lattice_certification.cpp)
  target_link_libraries(test_lattice_certification PRIVATE topopt)
  add_test(NAME lattice_certification COMMAND test_lattice_certification)

  # Strut-strength REPORT (task 2026-07-31-lattice-strut-strength-report): the
  # embedded PR 259 kfit *_cert law reproduces its anchors exactly, out-of-span
  # rho is clamped-and-counted (L5), a hydrostatic state produces a nonzero bound
  # (the scalar-vm impossibility), the build direction is an explicit resolved
  # parameter (L8: axis builds coincide by cubic symmetry, off-axis moves ONLY
  # the interlayer margin), and — through analyze_fixed_design — a strut margin
  # below 0.5 leaves today's verdict untouched (L1) while the cells-per-member
  # regime guard flags thin domains (L4). Drives analyze.cpp (Eigen), so gated.
  add_executable(test_strut_strength tests/unit/test_strut_strength.cpp)
  target_link_libraries(test_strut_strength PRIVATE topopt)
  add_test(NAME strut_strength COMMAND test_strut_strength)

  # Bar L2 of the same task: the PRODUCTION strut report reproduces PR 259's J6
  # table on PR 255's three certified designs, rebuilt from the repo's evidence
  # fields (SKIPs loudly when the evidence tree is absent). Same Eigen gate.
  add_executable(test_strut_report_j6 tests/validation/test_strut_report_j6.cpp)
  target_link_libraries(test_strut_report_j6 PRIVATE topopt)
  target_compile_definitions(test_strut_report_j6 PRIVATE
    PR255_FIELD_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../evidence/2026-07-31-multiscale-lattice-feasibility")
  add_test(NAME strut_report_j6 COMMAND test_strut_report_j6)

  # Width-aware accept-gate knockdown (handoff 2026-07-26-width-aware-knockdown):
  # the SHELL+CORE composite width_aware_knockdown() reproduces 191/192's member-scale
  # numbers (K3), the degenerate cases (K5), the sign (K4), and the local-member-width
  # distance transform. width_aware_knockdown / wall_area_fraction live in analyze.cpp,
  # so gate on Eigen like test_analyze_fixed_design. Pure math + voxel ops, no fixture.
  add_executable(test_width_aware_knockdown tests/unit/test_width_aware_knockdown.cpp)
  target_link_libraries(test_width_aware_knockdown PRIVATE topopt)
  add_test(NAME width_aware_knockdown COMMAND test_width_aware_knockdown)

  # Handoff 080 regression gate: the design-box "whole-domain optimize" path
  # (freeze_imported_part == false, the default) must REDUCE plastic against the
  # imported part — removes material, baseline == part mass, and the ladder walks
  # the same rung count as the no-box path (no collapse to one near-solid rung).
  # Drives minimize_plastic, so Eigen-gated like the other optimizer gates; the real
  # settings rule table is injected. CI configures -DTOPOPT_REQUIRE_DEPS=ON.
  add_executable(test_designbox_reduction tests/validation/test_designbox_reduction.cpp)
  target_link_libraries(test_designbox_reduction PRIVATE topopt)
  target_compile_definitions(test_designbox_reduction PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME designbox_reduction COMMAND test_designbox_reduction)

  # "MINIMIZE PLASTIC" OFF IS A GROWTH LADDER (task 2026-08-03-growth-ladder).
  # Pins that the recommendation is the SMALLEST ADDITION that passes (and the TOP
  # rung when only it passes, and NOTHING when none does), that every growth rung
  # prints more mass than the imported part with material genuinely outside its
  # envelope, that growth with nowhere to go is refused legibly, that the derived
  # box is minimal/deterministic/sufficient, that a growth document validates on
  # the growth scale while a reduction document is unchanged, and that a repeat run
  # is bit-identical. Drives minimize_plastic, so Eigen-gated like the other
  # optimizer gates; the real settings rule table is injected.
  add_executable(test_growth_ladder tests/validation/test_growth_ladder.cpp)
  target_link_libraries(test_growth_ladder PRIVATE topopt)
  target_compile_definitions(test_growth_ladder PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME growth_ladder COMMAND test_growth_ladder)

  # Savings % reporting-basis regression (handoff 094): the displayed
  # `savings = 1 - achieved` must be part-relative (printed_voxels/part_solid) on
  # BOTH the no-box and box paths, so the % and the voxel-count mass share one basis
  # on the grayscale MMA field. FAILS against pre-094 core on the no-box path (which
  # reported the optimizer's continuous Σρ/n_active target). Drives minimize_plastic,
  # so Eigen-gated like the other optimizer gates; the real settings rule table is
  # injected. CI configures -DTOPOPT_REQUIRE_DEPS=ON.
  add_executable(test_savings_part_relative tests/validation/test_savings_part_relative.cpp)
  target_link_libraries(test_savings_part_relative PRIVATE topopt)
  target_compile_definitions(test_savings_part_relative PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME savings_part_relative COMMAND test_savings_part_relative)

  # Savings-ladder rung-collapse regression (diagnosis 084-ladder-collapse-diagnosis): a
  # comfortably-strong part must produce MULTIPLE savings rungs on BOTH the no-box
  # and box paths (the ladder walks to the lightest safe rung, which the app
  # recommends). Guards against re-introducing a ladder-truncating "floor" that
  # halts the walk at the strongest rung. Drives minimize_plastic, so Eigen-gated
  # like the other optimizer gates; the real settings rule table is injected.
  add_executable(test_ladder_rung_count tests/validation/test_ladder_rung_count.cpp)
  target_link_libraries(test_ladder_rung_count PRIVATE topopt)
  target_compile_definitions(test_ladder_rung_count PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME ladder_rung_count COMMAND test_ladder_rung_count)

  # Warm-start integration + parity (handoff 110): both features OFF is byte-for-
  # byte identical (parity/determinism); coarse-only warm-starts ONLY rung 0
  # (structural skip); inheritance and warmAB cut total iterations while the accept
  # gate still passes on every rung. Drives minimize_plastic, so Eigen-gated; the
  # real settings rule table is injected. CI configures -DTOPOPT_REQUIRE_DEPS=ON.
  add_executable(test_warm_start_integration tests/validation/test_warm_start_integration.cpp)
  target_link_libraries(test_warm_start_integration PRIVATE topopt)
  target_compile_definitions(test_warm_start_integration PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME warm_start_integration COMMAND test_warm_start_integration)

  # Anchor integrity on the design-box path (handoff 082): with the imported part
  # Active/removable (whole-domain optimize), a caller anchor pad (FrozenSolid
  # design_mask on the PART grid) is MERGED into the expanded domain and keeps the
  # N-voxel anchor neighbourhood solid after optimization. Proves the pad protects at
  # a nonzero offset, that the box path still removes material with the pad merged,
  # and that the add-material contract (design_box + design_mask throws when the part
  # is frozen) survives. Drives minimize_plastic, so Eigen-gated; the real settings
  # rule table is injected. CI configures -DTOPOPT_REQUIRE_DEPS=ON.
  add_executable(test_designbox_anchor_pad tests/validation/test_designbox_anchor_pad.cpp)
  target_link_libraries(test_designbox_anchor_pad PRIVATE topopt)
  target_compile_definitions(test_designbox_anchor_pad PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME designbox_anchor_pad COMMAND test_designbox_anchor_pad)

  # Face protection (handoff 124 — preserve-skin): a FrozenSolid design_mask over a
  # selected face's own skin is RETAINED solid under an aggressive ladder while the
  # unprotected twin skin erodes (survival vs erosion, would-fail-against-a-stub);
  # FrozenSolid WINS over an overlapping FrozenVoid clearance (precedence, the real
  # minimize_plastic merge); and a FIRED conditional-projection gate (handoff 123)
  # does not thin the frozen skin. Drives minimize_plastic, so Eigen-gated; the real
  # settings rule table is injected.
  add_executable(test_face_protection tests/validation/test_face_protection.cpp)
  target_link_libraries(test_face_protection PRIVATE topopt)
  target_compile_definitions(test_face_protection PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME face_protection COMMAND test_face_protection)

  # Design-box coarsening alignment (design-box on-device fix): expand_design_domain
  # rounds the expanded element dims UP to a multiple of 8 with Empty high-side
  # padding so the geometric-multigrid hierarchy can coarsen (an odd axis otherwise
  # bails to an effectively-hung Jacobi-CG on the ~1e-9-contrast design-box system).
  # Proves the padding is physically inert (unpadded==padded compliance), that the
  # padded grid engages the matrix-free multigrid (used_multigrid, mg_levels>=3),
  # and that the BC/load remap stays correct at a nonzero offset. Drives
  # simp_compliance / fea_solve_mgcg_matfree, so it is Eigen-gated. CI configures
  # with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_designbox_padding tests/validation/test_designbox_padding.cpp)
  target_link_libraries(test_designbox_padding PRIVATE topopt)
  add_test(NAME designbox_padding COMMAND test_designbox_padding)

  # Coarsenability rule + adaptive design-box padding: the seam pads to the SAME
  # rule the solver enforces (topopt/coarsen.hpp), so a res-128 box no longer
  # silently falls back to Jacobi-CG. Proves the rule, byte-identity of the extra
  # pad (079 precedent), and that multigrid engages on an adaptively-padded large
  # grid. Drives simp_optimize / fea_solve_mgcg_matfree, so it is Eigen-gated.
  add_executable(test_coarsen_rule tests/validation/test_coarsen_rule.cpp)
  target_link_libraries(test_coarsen_rule PRIVATE topopt)
  target_include_directories(test_coarsen_rule PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME coarsen_rule COMMAND test_coarsen_rule)

  # Design-box grid-report guard: the grid minimize_plastic REPORTS (solved_grid /
  # minimize_plastic_solved_grid) must equal the grid it SOLVED on, voxel-for-voxel,
  # so the app samples the von-Mises / displacement / playback fields at the right
  # voxels. Proves the old 3-arg expand_design_domain default derivation (unpadded)
  # MISREPORTS that grid, and that the per-variant field lengths match the reported
  # grid. Drives minimize_plastic / the design-box multigrid, so it is Eigen-gated;
  # the settings rule table is injected. CI configures -DTOPOPT_REQUIRE_DEPS=ON.
  add_executable(test_designbox_grid_report tests/validation/test_designbox_grid_report.cpp)
  target_link_libraries(test_designbox_grid_report PRIVATE topopt)
  target_compile_definitions(test_designbox_grid_report PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME designbox_grid_report COMMAND test_designbox_grid_report)

  # MMA updater (M7.mma.1): the Method of Moving Asymptotes design updater,
  # exposed behind SimpOptions.updater = MMA, reproduces the OC minimum-
  # compliance benchmarks (the Gate V2 cantilever + clamped-beam geometries)
  # within 2% at the same volume fraction, and is correctly scoped (projection /
  # passive-region masks rejected). Builds its grids in code (no fixture) and
  # drives simp_optimize, so it is gated on Eigen like the other optimizer
  # tests. CI configures with -DTOPOPT_REQUIRE_DEPS=ON, so it always runs.
  add_executable(test_mma tests/validation/test_mma.cpp)
  target_link_libraries(test_mma PRIVATE topopt)
  add_test(NAME mma COMMAND test_mma)

  # Adaptive move limit (handoff 2026-07-26-adaptive-move): the opt-in adaptive
  # MMA move limit. Pins OFF byte-identity (plain + masked), the feasibility
  # guarantee under a grown move, the MMA-only rejection, and that the feature is
  # wired to the loop. Drives simp_optimize, so Eigen-gated like the other
  # optimizer tests.
  add_executable(test_adaptive_move tests/validation/test_adaptive_move.cpp)
  target_link_libraries(test_adaptive_move PRIVATE topopt)
  add_test(NAME adaptive_move COMMAND test_adaptive_move)

  # SIMP penalization continuation (task 2026-08-02-simp-penalization-
  # continuation): the opt-in p-ramp. Pins OFF byte-identity (plain + masked)
  # AND the stronger constant-p-schedule identity, the pure schedule->penalty
  # map, the two published schedules verbatim (including that the literal Peetz
  # dwell never leaves p = 1 inside a production-length rung), that a real
  # schedule moves the design and is reported per iteration, that the CERTIFIED
  # compliance is always computed at params.penalty, and the refusals. Drives
  # simp_optimize, so Eigen-gated like the other optimizer tests.
  add_executable(test_penalty_continuation
                 tests/validation/test_penalty_continuation.cpp)
  target_link_libraries(test_penalty_continuation PRIVATE topopt)
  add_test(NAME penalty_continuation COMMAND test_penalty_continuation)

  # MMA projection-gate (Option B): after the M7.mma.4 switchover the run path
  # must NOT enable a Heaviside projection schedule under MMA (simp_optimize
  # rejects it). Pins the pure gate predicate (projection_supported) and both
  # loop configs it selects — MMA runs cleanly with projection skipped; OC keeps
  # projection byte-identically. Drives simp_optimize, so Eigen-gated like the
  # other optimizer tests.
  add_executable(test_mma_projection_gate
    tests/validation/test_mma_projection_gate.cpp)
  target_link_libraries(test_mma_projection_gate PRIVATE topopt)
  add_test(NAME mma_projection_gate COMMAND test_mma_projection_gate)

  # MMA Heaviside projection + beta continuation (handoff 114). The opt-in
  # mma_projection path: OFF is byte-identical to plain MMA (THE ONE RULE), ON
  # collapses the discreteness Mnd and the continuous-vs-printed volume
  # divergence, meets the volume target on the projected density, advances beta
  # by continuation and terminates on a plateau at the capped beta (composing
  # with 086). Also pins the scoping/rejection rules and the masked overload.
  # Drives simp_optimize (both overloads) + simp_optimize_stress, so Eigen-gated
  # like the other optimizer tests; separate from the projection GATE test, which
  # still pins that MMA rejects the OC `projection` schedule.
  add_executable(test_mma_projection
    tests/validation/test_mma_projection.cpp)
  target_link_libraries(test_mma_projection PRIVATE topopt)
  add_test(NAME mma_projection COMMAND test_mma_projection)

  # Conditional MMA Heaviside projection — "polish only when gray" (handoff 123),
  # the driver-level per-rung gate that supersedes always-on production projection
  # (PR 146). Proves: disabled == byte-identical (THE ONE RULE); a CRISP heavy rung
  # never fires and adds zero cost (the 4× tax is dead); a GRAY light rung fires and
  # Mnd collapses to <= 0.05 at a reported cost; per-rung gating on a mixed ladder;
  # determinism; scoping (inert under OC / always-on projection; bad threshold
  # throws); and the gate metric design_discreteness_mnd. Drives minimize_plastic,
  # so Eigen-gated; the real settings rule table is injected.
  add_executable(test_conditional_projection
    tests/validation/test_conditional_projection.cpp)
  target_link_libraries(test_conditional_projection PRIVATE topopt)
  target_compile_definitions(test_conditional_projection PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME conditional_projection COMMAND test_conditional_projection)

  # Rung-infeasibility fast-fail (handoff 131): ending a rung whose load path the
  # optimizer severed, instead of optimizing a corpse for hours and then shipping
  # it. Replays the COMMITTED per-iteration CSV of the real 96³ design-box run that
  # motivated it (tests/fixtures/infeasible/) to prove detection at production
  # thresholds on the broken rung and silence on the healthy ones; proves no false
  # positive on a LIVE violent forming transient; proves the driver's response
  # (ended, never accepted, never analysed, reported with its reason, ladder
  # continues) and the inheritance rule (the next rung is seeded by the last
  # FEASIBLE rung, never the corpse); and proves byte-identity armed vs disarmed on
  # a run where the signature never occurs. Drives minimize_plastic, so Eigen-gated;
  # the real settings rule table and the fixture directory are injected.
  add_executable(test_rung_infeasible tests/validation/test_rung_infeasible.cpp)
  target_link_libraries(test_rung_infeasible PRIVATE topopt)
  target_compile_definitions(test_rung_infeasible PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    INFEASIBLE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/infeasible")
  add_test(NAME rung_infeasible COMMAND test_rung_infeasible)

  # Task 2026-08-03-preflight-feasibility-and-divergence — THE THREE GUARDS:
  # pre-flight load-path connectivity, the immediate divergence trip and the
  # iteration time budget, each proven against the REAL recorded trajectory it
  # exists for AND against the live forming transient it must not kill. Drives
  # minimize_plastic, so Eigen-gated; the real settings table and both recorded
  # CSV fixtures are injected by absolute path.
  add_executable(test_preflight_divergence
    tests/validation/test_preflight_divergence.cpp)
  target_link_libraries(test_preflight_divergence PRIVATE topopt)
  target_compile_definitions(test_preflight_divergence PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    INFEASIBLE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/infeasible"
    DIVERGENCE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/divergence")
  add_test(NAME preflight_divergence COMMAND test_preflight_divergence)

  # CALIBRATION harness for the two divergence guards (task 2026-08-03-preflight-
  # feasibility-and-divergence): prints the per-iteration LEVEL ratio, STEP ratio,
  # CG count and wall ratio of the recorded corpses AND of the live forming
  # transient, which is how the immediate-trip / time-guard constants were chosen
  # rather than guessed. A harness, not a ctest.
  #   cmake --build build --target divergence_guard_probe
  #   ./build/divergence_guard_probe [extra-iterations.csv ...]
  add_executable(divergence_guard_probe EXCLUDE_FROM_ALL
    tests/harness/divergence_guard_probe.cpp)
  target_link_libraries(divergence_guard_probe PRIVATE topopt)
  target_compile_definitions(divergence_guard_probe PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    INFEASIBLE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/infeasible")

  # Handoff 2026-07-27-nonconvergence-rejection — a non-converging linear solve
  # rejects the RUNG, not the run. Drives minimize_plastic / analyze_fixed_design
  # (Eigen-gated); the real settings rule table is injected, and NONCONV_OUT_DIR is
  # the build dir the exportability check writes its round-trip STL into.
  add_executable(test_nonconvergence_rejection
    tests/validation/test_nonconvergence_rejection.cpp)
  target_link_libraries(test_nonconvergence_rejection PRIVATE topopt)
  target_compile_definitions(test_nonconvergence_rejection PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    NONCONV_OUT_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME nonconvergence_rejection COMMAND test_nonconvergence_rejection)

  # ACTIVE DOMAIN phase 1 — the restricted-analysis mask (SimpOptions::
  # active_domain_band). Proves the four seams of handoff 134 §6.6: band == 0 is
  # off and an all-covering band is BIT-IDENTICAL to it (the mask is exact when
  # it eliminates nothing); the mask is a pure function with a fixed traversal
  # (bit-identical re-derivation, monotone in the band, exactly the Chebyshev
  # ball, BC pins honoured); the GROWTH INVARIANT holds on a full-domain
  # trajectory at the production band k = 4 (zero escapes); and the latch fires,
  # is recorded, and a restricted solve that FAILS falls back to the full domain
  # instead of propagating. Also pins the auto sizing rule's exact values and the
  # refusal to arm on a non-matrix-free solver. The escape-latch amendment
  # (2026-07-25) adds seam (e): the pure escape detector's count, the escape latch
  # firing on the FIRST live escape (recording iteration + count), post-latch
  # bit-identity to the full-domain path (B4), and a correctly-sized band staying
  # escape-free. Drives simp_optimize + simp_compliance, so Eigen-gated like the
  # other optimizer tests.
  add_executable(test_active_domain tests/validation/test_active_domain.cpp)
  target_link_libraries(test_active_domain PRIVATE topopt)
  add_test(NAME active_domain COMMAND test_active_domain)

  # Stress-constrained optimization (M7.mma.2): the aggregated von Mises
  # constraint on the MMA path — a finite-difference check of the adjoint
  # sensitivity of simp_stress_aggregate, and the behavioral invariants (a)/(b)/
  # (c) of a stress-constrained run. Drives simp_stress_aggregate /
  # simp_optimize_stress (simp.cpp), so it is Eigen-gated like the other
  # optimizer tests. When OCCT is present it ALSO consumes the committed
  # L-bracket stress fixture (mma2_stress_fixture.json + l-bracket.step) to
  # assert the fixture's invariant (a); the fixture directory is injected and the
  # STEP path guarded by TOPOPT_HAVE_STEP. CI configures with
  # -DTOPOPT_REQUIRE_DEPS=ON (Eigen + OCCT), so both paths always run in CI.
  add_executable(test_stress tests/validation/test_stress.cpp)
  target_link_libraries(test_stress PRIVATE topopt)
  if(OpenCASCADE_FOUND)
    target_compile_definitions(test_stress PRIVATE
      TOPOPT_HAVE_STEP
      DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo")
  endif()
  add_test(NAME stress COMMAND test_stress)
endif()

# STEP import test (M1.4). Requires OCCT; built only when it is available (always
# the case in CI, which configures with -DTOPOPT_REQUIRE_DEPS=ON).
if(OpenCASCADE_FOUND)
  add_executable(test_step tests/unit/test_step.cpp)
  target_link_libraries(test_step PRIVATE topopt)
  target_compile_definitions(test_step PRIVATE
    STEP_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/step"
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo")
  add_test(NAME step_import COMMAND test_step)

  # Pseudo-faces vs B-rep ground truth (handoff 134): export the demo L-bracket
  # STEP to STL, re-import through the MESH path, and require the manufactured
  # partition to match the B-rep it came from. Needs OCCT for the ground truth.
  add_executable(test_segment_vs_step tests/unit/test_segment_vs_step.cpp)
  target_link_libraries(test_segment_vs_step PRIVATE topopt)
  target_compile_definitions(test_segment_vs_step PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    SEGMENT_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME segment_vs_step COMMAND test_segment_vs_step)

  # Evidence generator for handoff 134 (NOT a ctest — it writes images). Builds
  # the three reference meshes, prints the dihedral-threshold sweep the shipped
  # 35 deg value was chosen from, and renders each mesh coloured by pseudo-face
  # with the region boundaries drawn:
  #   cmake --build core/build --target segment_evidence
  #   ./core/build/segment_evidence <outdir> core/tests/fixtures
  add_executable(segment_evidence EXCLUDE_FROM_ALL tests/tools/segment_evidence.cpp)
  target_link_libraries(segment_evidence PRIVATE topopt)

  # CORE LIST item 50 preview: "Redesign to strengthen", version 1 only.
  #   ./core/build/strengthen_sample <job.json> <out_dir> <materials> <rules> [res]
  add_executable(strengthen_sample EXCLUDE_FROM_ALL tests/tools/strengthen_sample.cpp)
  target_link_libraries(strengthen_sample PRIVATE topopt)

  # Phase 2 mesh-repair evidence: before/after reports on real broken brackets.
  add_executable(repair_evidence EXCLUDE_FROM_ALL tests/tools/repair_evidence.cpp)
  target_link_libraries(repair_evidence PRIVATE topopt)

  # R2 probe (task lattice-cell-size-adaptation): which wall thicknesses the grading
  # law can lattice at a stated nozzle, and the (cell, rho) arithmetic behind it.
  #   cmake --build core/build --target probe_cell_adaptation
  add_executable(probe_cell_adaptation EXCLUDE_FROM_ALL
                 tests/tools/probe_cell_adaptation.cpp)
  target_link_libraries(probe_cell_adaptation PRIVATE topopt)

  # R2 flip table (task lattice-cell-fit-mode): the cell law's own before/after on
  # the same inputs, including the three shipped fixtures whose Fixed target this
  # task PINNED — so what the unpinned value now does is reported, not concealed.
  #   cmake --build core/build --target probe_fit_flips
  add_executable(probe_fit_flips EXCLUDE_FROM_ALL tests/tools/probe_fit_flips.cpp)
  target_link_libraries(probe_fit_flips PRIVATE topopt)

  # Bar AE4 (handoff 2026-08-02-smoothing-page): does aggressive smoothing move a
  # verdict on the maintainer's WallMount bracket, and what does brushing LOCALLY
  # cost against brushing everything? A harness, not a ctest — it prints a table
  # and writes evidence. Needs OCCT (part import) and Eigen (the cert solves), so
  # it lives in the same guarded block as the rest of the full-pipeline targets:
  #   cmake --build build --target smooth_brush_probe
  #   ./build/smooth_brush_probe [mesh] [res] [force_N] [infill%] [evidence_dir]
  add_executable(smooth_brush_probe EXCLUDE_FROM_ALL
    tests/harness/smooth_brush_probe.cpp)
  target_link_libraries(smooth_brush_probe PRIVATE topopt)
  target_compile_definitions(smooth_brush_probe PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")

  # THE GROWTH LADDER, MEASURED (task 2026-08-03-growth-ladder). Runs the growth
  # ladder on the motivating run's CONDITION (PLA, 35% infill, margin_required
  # 1.5) and prints the full gate table per rung, with the anchor pad on and off,
  # plus the bit-identity negative control. A harness, not a ctest — it writes
  # evidence for G2 / G4 / G5 / G6. Needs Eigen (the cert solves) and the real
  # settings rule table.
  #   cmake --build build --target growth_ladder_gate
  #   ./build/growth_ladder_gate [evidence_dir]
  add_executable(growth_ladder_gate EXCLUDE_FROM_ALL
    tests/harness/growth_ladder_gate.cpp)
  target_link_libraries(growth_ladder_gate PRIVATE topopt)
  target_compile_definitions(growth_ladder_gate PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")

  # Item 8 (task 2026-08-04-protect-freeze-vs-solidity): SHOULD THE CELLS-PER-
  # MEMBER FLOOR BE STRESS-CONDITIONAL? Lattices a genuinely unloaded region
  # BELOW the floor and measures the certified-margin movement (8a) and the peak
  # stress AND ITS ARGMAX (8b) against the same design with that region solid.
  # Prints a table; asserts nothing — a measured NO is a valid outcome.
  #   cmake --build build --target subfloor_lattice_probe
  #   ./build/subfloor_lattice_probe
  add_executable(subfloor_lattice_probe EXCLUDE_FROM_ALL
    tests/harness/subfloor_lattice_probe.cpp)
  target_link_libraries(subfloor_lattice_probe PRIVATE topopt)
  target_compile_definitions(subfloor_lattice_probe PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")

  # Bar S2 (task 2026-08-04-subfloor-lattice-unloaded-regions): WHICH OF THE
  # MAINTAINER'S REGIONS IS ACTUALLY UNLOADED? Reads a finished run's design.bin
  # and fields.bin and calls the grading law once per include region, with
  # sub-floor retention ARMED, reporting the MEASURED region stress fraction and
  # what would be retained. NO SOLVE RUNS — the demand is the rung's own stored
  # von Mises field. Prints a table; asserts nothing.
  #   cmake --build build --target subfloor_region_probe
  #   ./build/subfloor_region_probe <job.json> <run-dir> <rung-vf>
  add_executable(subfloor_region_probe EXCLUDE_FROM_ALL
    tests/harness/subfloor_region_probe.cpp)
  target_link_libraries(subfloor_region_probe PRIVATE topopt)

  # Item 9 (same task): FREEZE + DESIGN BOX — DOES THE OPTIMIZER BUTTRESS?
  # Freezes a thin wall, enables a design box beside it, and reports whether
  # material is placed against the wall and whether the wall's own peak stress
  # falls. Prints a table; asserts nothing.
  #   cmake --build build --target frozen_buttress_probe
  #   ./build/frozen_buttress_probe
  add_executable(frozen_buttress_probe EXCLUDE_FROM_ALL
    tests/harness/frozen_buttress_probe.cpp)
  target_link_libraries(frozen_buttress_probe PRIVATE topopt)
  target_compile_definitions(frozen_buttress_probe PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")

  # S1 (handoff 2026-08-03-smoothing-page-round2): NAME the two meshes the
  # smoothing page confused and measure the 6x. Prints a table, writes evidence.
  #   cmake --build build --target smooth_mesh_identity_probe
  #   ./build/smooth_mesh_identity_probe [mesh] [res] [evidence_dir]
  add_executable(smooth_mesh_identity_probe EXCLUDE_FROM_ALL
    tests/harness/smooth_mesh_identity_probe.cpp)
  target_link_libraries(smooth_mesh_identity_probe PRIVATE topopt)
  target_compile_definitions(smooth_mesh_identity_probe PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh")

  # S1/S2 (task 2026-08-05-smoothing-must-actually-smooth): CAN the smoothing
  # operator remove stair-stepping at all, and where does its wall time go?
  # Measures surface deviation from the PRE-VOXELIZATION CAD. Prints tables,
  # writes evidence. A harness, not a ctest.
  #   cmake --build build --target stairstep_probe
  #   ./build/stairstep_probe [mesh] [res] [smooth_factor] [evidence_dir]
  add_executable(stairstep_probe EXCLUDE_FROM_ALL
    tests/harness/stairstep_probe.cpp)
  target_link_libraries(stairstep_probe PRIVATE topopt)
  target_compile_definitions(stairstep_probe PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh")

  # S1/S2 (task 2026-08-06-cad-face-projection): how much of an exported variant's
  # surface came from the user's CAD — where the true surface is KNOWN and can be
  # restored exactly — and how much the optimizer cut, where no ground truth
  # exists. Uses PR 299's deviation metric unchanged and cross-checks the shipped
  # attributor against its own reading. A harness, not a ctest.
  #   cmake --build build --target cad_face_probe
  #   ./build/cad_face_probe <part.step> <res> <evidence_dir> <variant.stl>...
  add_executable(cad_face_probe EXCLUDE_FROM_ALL
    tests/harness/cad_face_probe.cpp)
  target_link_libraries(cad_face_probe PRIVATE topopt)

  # S3/S4 (task 2026-08-06-cad-face-projection): what the exact projection was
  # off by — bore roundness, face flatness, vertex motion against half a voxel —
  # and what the seam costs.
  #   cmake --build build --target cad_project_probe
  #   ./build/cad_project_probe <part.step> <res> <evidence_dir> <variant.stl>...
  add_executable(cad_project_probe EXCLUDE_FROM_ALL
    tests/harness/cad_project_probe.cpp)
  target_link_libraries(cad_project_probe PRIVATE topopt)

  # THE REGION LAYER, ON A REAL PART (task 2026-08-14-face-regions, R2/R3).
  # Reports what the blend heuristic matched, the tap count before and after,
  # and — the bar that matters — whether resolving a union and a 10x5 grid split
  # moved `triangle_face`, the analytic surface table, the CAD attribution or the
  # measured CAD error. Needs OCCT to import a STEP part.
  #   cmake --build build --target face_region_probe
  #   ./build/face_region_probe <part.step> <resolution>
  add_executable(face_region_probe EXCLUDE_FROM_ALL
    tests/harness/face_region_probe.cpp)
  target_link_libraries(face_region_probe PRIVATE topopt)

  # WHAT THE MASK-BACKED PREDICATE COSTS (task 2026-08-15-lattice-regions, R6).
  add_executable(region_mask_cost_probe EXCLUDE_FROM_ALL
    tests/harness/region_mask_cost_probe.cpp)
  target_link_libraries(region_mask_cost_probe PRIVATE topopt)

  # ★ WHY "LATTICE" ON A FACE OFTEN DRAWS NOTHING (task
  # 2026-08-15-lattice-and-face-ui §2a). Prices the app's `isPlane` guard —
  # the one that silently skips a curved face — against a real part's surface
  # kinds and against the maintainer's own declared face list.
  #   cmake --build build --target lattice_primitive_probe
  #   ./build/lattice_primitive_probe <part.step> <resolution> [face ids...]
  add_executable(lattice_primitive_probe EXCLUDE_FROM_ALL
    tests/harness/lattice_primitive_probe.cpp)
  target_link_libraries(lattice_primitive_probe PRIVATE topopt)

  # THE §4 DEMONSTRATION JOB (task 2026-08-15-lattice-regions, bar R4): a curved
  # feature on his part, grid-split into sectors at different lattice depths,
  # with the cut planes taken from core's own grid_split_cells.
  add_executable(region_extent_probe EXCLUDE_FROM_ALL
    tests/harness/region_extent_probe.cpp)
  target_link_libraries(region_extent_probe PRIVATE topopt)

  add_executable(sector_density_cost_probe EXCLUDE_FROM_ALL
    tests/harness/sector_density_cost_probe.cpp)
  target_link_libraries(sector_density_cost_probe PRIVATE topopt)

  # ★ Sizing the beam-network certificate for any-step Stepped (reviewer,
  # 2026-10-01). MEASURE ONLY -- nothing here is wired into the run.
  add_executable(stepped_beam_cost_probe EXCLUDE_FROM_ALL
                 tests/harness/stepped_beam_cost_probe.cpp)
  target_link_libraries(stepped_beam_cost_probe PRIVATE topopt)

  add_executable(cad_probe EXCLUDE_FROM_ALL tests/harness/cad_probe.cpp)
  target_link_libraries(cad_probe PRIVATE topopt)

  add_executable(sector_lattice_job_gen EXCLUDE_FROM_ALL
    tests/harness/sector_lattice_job_gen.cpp)
  target_link_libraries(sector_lattice_job_gen PRIVATE topopt)

  # S2 (task 2026-08-08-smoothing-that-works-and-is-usable): the bake-off PR 306
  # stopped short of — Taubin against mean-curvature flow on the OPTIMIZER-CUT
  # population of his own four rungs, with PR 307's classifier deciding which
  # vertices those are and C4 freezing every CAD one. OCCT-gated because it
  # imports his STEP to get the classifier's answer.
  #   cmake --build build --target cut_population_probe
  #   ./build/cut_population_probe <design.bin> <part.step> [evidence_dir]
  add_executable(cut_population_probe EXCLUDE_FROM_ALL
    tests/harness/cut_population_probe.cpp)
  target_link_libraries(cut_population_probe PRIVATE topopt)
  # S2 (task 2026-08-08-semdot-does-it-come-out-smoother): the SIMP design and the
  # SEMDOT design of the SAME job, measured side by side on PR 314/315's own
  # instruments (stairstep_metric.hpp + surface_instruments.hpp, included not
  # retyped) with PR 307's classifier deciding which vertices the optimizer cut.
  # OCCT-gated for the same reason cut_population_probe is: it imports his STEP to
  # get the classifier's and PR 299's oblique-mask answers.
  #   cmake --build build --target semdot_surface_probe
  #   ./build/semdot_surface_probe <simp/design.bin> <semdot/design.bin> \
  #        <part.step> [evidence_dir]
  add_executable(semdot_surface_probe EXCLUDE_FROM_ALL
    tests/harness/semdot_surface_probe.cpp)
  target_link_libraries(semdot_surface_probe PRIVATE topopt)

  # S1 (task 2026-08-08-how-wrong-is-the-boundary-cell): re-solve one stored
  # variant at N x the run's resolution and report what the GATE reads, split
  # boundary/interior. The reference the whole task hangs on, so it goes through
  # production_loadcase_from_job + build_production_loadcase + analyze_fixed_design
  # and re-derives no physics of its own. OCCT-gated: it imports his STEP.
  #   cmake --build build --target boundary_cell_probe
  #   ./build/boundary_cell_probe <job_dir> <design.bin> <rung> <refine> <csv>
  add_executable(boundary_cell_probe EXCLUDE_FROM_ALL
    tests/harness/boundary_cell_probe.cpp)
  target_link_libraries(boundary_cell_probe PRIVATE topopt)
  target_compile_definitions(boundary_cell_probe PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")
  # Task 2026-08-19-peak-stress-convergence. PR 320's convergence question, asked
  # again on the SMOOTH boundary: it re-evaluates ONE analytic phi
  # (`<variant>_alpha.f64` + `.meta`) on each certification grid under the
  # production exact-volume-fraction ersatz, rather than replicating a stored
  # density field, and carries a `--arm stair_base` negative control that freezes
  # the same phi's staircase at the base grid — PR 320's own construction.
  # OCCT-gated: it imports his STEP.
  #   cmake --build build --target smooth_convergence_probe
  #   ./build/smooth_convergence_probe <job_dir> <alpha_stem> <resolution> <csv>
  add_executable(smooth_convergence_probe EXCLUDE_FROM_ALL
    tests/harness/smooth_convergence_probe.cpp)
  target_link_libraries(smooth_convergence_probe PRIVATE topopt)
  target_compile_definitions(smooth_convergence_probe PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")
  # ★ THE POSITIVE CONTROL for the same task: a spherical cavity in a bar under
  # uniform uniaxial tension, whose stress concentration is classical and FINITE
  # (Southwell & Gough, (27-15nu)/(2(7-5nu))). Same two arms, same ersatz, same
  # analyze_fixed_design — so a fitted exponent of zero there and here mean the
  # same thing. It builds no CAD, but it sits in this block because it links the
  # same `topopt` target the OCCT gate configures.
  #   cmake --build build --target cavity_convergence_probe
  #   ./build/cavity_convergence_probe <resolution> <csv> [--arm ...]
  add_executable(cavity_convergence_probe EXCLUDE_FROM_ALL
    tests/harness/cavity_convergence_probe.cpp)
  target_link_libraries(cavity_convergence_probe PRIVATE topopt)
  target_compile_definitions(cavity_convergence_probe PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")
  # S1 (task 2026-08-08-closing-flow-and-the-field): the CLOSING FLOW of Sellán,
  # Kesten, Ang Yan Sheng & Jacobson (SIGGRAPH Asia 2020) on the cut population of
  # his own four rungs. Not a fourth filter — it ADDS material, under a
  # curvature-based obstacle that makes the motion outward by construction. Scored
  # with PR 314's metric so its rows land in PR 314's table.
  #   cmake --build build --target closing_flow_probe
  #   ./build/closing_flow_probe <design.bin> <part.step> [evidence_dir]
  add_executable(closing_flow_probe EXCLUDE_FROM_ALL
    tests/harness/closing_flow_probe.cpp)
  target_link_libraries(closing_flow_probe PRIVATE topopt)

  # S2 (task 2026-08-08-closing-flow-and-the-field): how much sub-voxel
  # information the PRE-BINARIZATION density field still carries, and what a
  # vertex-position optimisation against it recovers. The Wedekind et al. (2021)
  # analogue: fit the vertices to the field the design was solved on, rather than
  # filtering the mesh the grid produced.
  #   cmake --build build --target field_information_probe
  #   ./build/field_information_probe <design.bin> <part.step> [evidence_dir]
  add_executable(field_information_probe EXCLUDE_FROM_ALL
    tests/harness/field_information_probe.cpp)
  target_link_libraries(field_information_probe PRIVATE topopt)

  # S1 (task 2026-08-09-reference-implementation-bakeoff): HIS problem, out of
  # core in a portable form, so a third-party topology optimiser gets core's own
  # voxel tags / clamped DOFs / nodal loads rather than a re-derivation of them.
  # Calls build_production_loadcase — the production builder both front-ends
  # call — and writes what it returns.
  #   cmake --build build --target portable_problem_export
  #   ./build/portable_problem_export <part.step> <materials.json> <out_dir>
  add_executable(portable_problem_export EXCLUDE_FROM_ALL
    tests/harness/portable_problem_export.cpp)
  target_link_libraries(portable_problem_export PRIVATE topopt)

  # S2 (task 2026-08-09-reference-implementation-bakeoff): a third-party design
  # field, measured on PR 299/306/307's instruments so its rows land in PR
  # 314/315/319's table beside SIMP's and SEMDOT's. Reads an external scalar
  # field on his design lattice; includes the instruments, retypes nothing.
  #   cmake --build build --target external_field_surface_probe
  add_executable(external_field_surface_probe EXCLUDE_FROM_ALL
    tests/harness/external_field_surface_probe.cpp)
  target_link_libraries(external_field_surface_probe PRIVATE topopt)

  # S2 (task 2026-08-09-reference-implementation-bakeoff): his own converged rung
  # densities out of a design.bin as plain float64, so the SEQUENTIAL arm can
  # hand a level-set optimiser HIS topology to refine instead of making it find
  # one. A format change and nothing else.
  #   cmake --build build --target design_rung_dump
  #   ./build/design_rung_dump <design.bin> <out_dir>
  add_executable(design_rung_dump EXCLUDE_FROM_ALL
    tests/harness/design_rung_dump.cpp)
  target_link_libraries(design_rung_dump PRIVATE topopt)

  # S1/S2/S3 (task 2026-08-09-levelset-on-our-solver): a working LEVEL-SET
  # topology optimizer driven by OUR OWN matrix-free solver, so PR 321's
  # 277.7 s/iteration for GridapTopOpt can be read against what the same design
  # variable costs here. Writes NO FEA: `simp_compliance` runs every state solve
  # and `analyze_fixed_design` the certification, exactly as the shipped ladder
  # calls them, and `build_production_loadcase` supplies his problem. What is new
  # is only the design variable in front of them. Also the arming point for the
  # opt-in FP32 V-cycle (`--fp32`), which no production path calls.
  #   cmake --build build --target levelset_probe
  #   ./build/levelset_probe <part.step> <materials.json> <ref/design.bin> <out>
  add_executable(levelset_probe EXCLUDE_FROM_ALL
    tests/harness/levelset_probe.cpp)
  target_link_libraries(levelset_probe PRIVATE topopt)

  # M0-M5 (task 2026-08-13-lattice-as-a-material): the instrument for a FROZEN
  # REGION AS A MATERIAL. Decomposes his frozen set into regions, measures the
  # strain energy of each from a solve being run anyway, and runs the MODE 1
  # assignment table through `analyze_fixed_design` — the shipped certification,
  # in the shipped isolated posture — over the committed reference bakeoff's
  # converged rungs. Writes no FEA of its own.
  # ★ NOT `lattice_material_probe` — that name is TAKEN, by the multiscale-
  # lattice-feasibility probe that measures the C(rho) fit's own bars. This one
  # is about a FROZEN REGION, which is a different subject on the same library.
  #   cmake --build build --target frozen_lattice_probe
  #   ./build/frozen_lattice_probe <part.step> <materials.json> <ref/design.bin> \
  #       <out> --stage law|regions|r1|assign|loop|cost
  add_executable(frozen_lattice_probe EXCLUDE_FROM_ALL
    tests/harness/frozen_lattice_probe.cpp)
  target_link_libraries(frozen_lattice_probe PRIVATE topopt)

  # Task solver-speed-arm-and-diagnose: the two built accelerators (GenEO's
  # two-level deflation and the geometric V-cycle) are armed and not running, and
  # every prior measurement of either was taken on a PROXY whose own text named
  # the gap — geneo-standing-probe priced the refresh at an operating point the
  # shipped job has since left, and mg-stagnation-phase0 §7 said outright that the
  # developed-rung verdict "requires the maintainer's actual part". run_job.cpp is
  # compiled into libtopopt, so this harness drives HIS captured job through the
  # PRODUCTION driver while varying only switches production already has and does
  # not write (fea_set_mg_algebraic_level1, the measurement-only latch re-arm, the
  # GenEO probe surface whose defaults ARE the shipped tripwire constants). No
  # production default moves; the `base` arm applies nothing and is the control.
  # EXCLUDE_FROM_ALL like every other harness here, so CI never builds it.
  #   cmake --build build --target solver_arm_sweep
  #   ./build/solver_arm_sweep <job.json> <out_dir> --arm base --threads 6
  add_executable(solver_arm_sweep EXCLUDE_FROM_ALL
    tests/harness/solver_arm_sweep.cpp)
  target_link_libraries(solver_arm_sweep PRIVATE topopt)

  # ★ R2 (task 2026-08-13-plsm-production-settings): THE PRODUCTION
  # VOLUME-FRACTION SENSITIVITY AGAINST A CENTRAL DIFFERENCE, on both
  # functionals. It calls core/include/topopt/plsm_frac.hpp — the SHIPPED header
  # — in the same order plsm_optimize calls it, so it verifies the gradient that
  # runs and not a copy of it. `--heaviside` differences PR 324/325/326's
  # gradient against its own density on the same design, as the control.
  #   cmake --build build --target plsm_frac_fd_probe
  #   ./build/plsm_frac_fd_probe <part.step> <materials.json> <out> --compliance
  add_executable(plsm_frac_fd_probe EXCLUDE_FROM_ALL
    tests/harness/plsm_frac_fd_probe.cpp)
  target_link_libraries(plsm_frac_fd_probe PRIVATE topopt)

  # R6 and item 4's counters, on ANY design field, through the SHIPPED
  # `topopt::plsm_void_topology`. A SIMP rung and a PLSM rung come out of ONE
  # implementation, so "sealed" means the same thing in both.
  #   cmake --build build --target plsm_topology_probe
  #   ./build/plsm_topology_probe <part.step> <field_prefix> [more...]
  add_executable(plsm_topology_probe EXCLUDE_FROM_ALL
    tests/harness/plsm_topology_probe.cpp)
  target_link_libraries(plsm_topology_probe PRIVATE topopt)

  # ARM 1 (task 2026-08-10-parametric-level-set): THE GATE. Fits an ANALYTIC
  # phi(x) = sum_i alpha_i psi_i(x) to a design we already have, and extracts the
  # surface FROM THE FUNCTION on a refined lattice rather than from a resample of
  # it onto the voxel grid. Answers "is the roughness in the REPRESENTATION or in
  # the DESIGN?" without writing a parametric optimiser first. Contains no FEA and
  # no sensitivity: `external_field_surface_probe` and `levelset_probe
  # --certify-field` measure and certify what it writes.
  #   cmake --build build --target plsm_probe
  #   ./build/plsm_probe <src_prefix> <out_dir> --fit L:wendland:4,4,4:2 ...
  add_executable(plsm_probe EXCLUDE_FROM_ALL
    tests/harness/plsm_probe.cpp)
  target_link_libraries(plsm_probe PRIVATE topopt)

  # S1/S3 (task 2026-08-06-smoothing-operator-bakeoff): the bake-off between
  # mean-curvature flow and ramp reconstruction on the ANALYTIC SPHERE, plus the
  # S3 instrumentation (minimum cross-section, outward excursion, volume, wall
  # time per stroke). Prints tables, writes evidence. A harness, not a ctest.
  #   cmake --build build --target operator_bakeoff_probe
  #   ./build/operator_bakeoff_probe [evidence_dir] [bracket.stl]
  # E1 flip table (not a test): ./build/finish_flip_probe <out_root> <job_dir>...
  add_executable(finish_flip_probe EXCLUDE_FROM_ALL tests/harness/finish_flip_probe.cpp)
  target_link_libraries(finish_flip_probe PRIVATE topopt)
  target_compile_definitions(finish_flip_probe PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")

  add_executable(operator_bakeoff_probe EXCLUDE_FROM_ALL
    tests/harness/operator_bakeoff_probe.cpp)
  target_link_libraries(operator_bakeoff_probe PRIVATE topopt)
  target_compile_definitions(operator_bakeoff_probe PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh")


  # S1 (task 2026-08-05-smoothing-sdf-geometry-extraction): does the SDF geometry
  # extraction of arXiv:2512.06976 beat Taubin's 10.6% ceiling on the
  # maintainer's part? Measured with PR 299's metric, which both probes now share
  # (tests/harness/stairstep_metric.hpp) rather than each defining. Prints
  # tables, writes evidence. A harness, not a ctest.
  #   cmake --build build --target sdf_geometry_probe
  #   ./build/sdf_geometry_probe <mode> [args]
  add_executable(sdf_geometry_probe EXCLUDE_FROM_ALL
    tests/harness/sdf_geometry_probe.cpp
    tests/harness/sdf_geometry.cpp)
  target_link_libraries(sdf_geometry_probe PRIVATE topopt)
  target_include_directories(sdf_geometry_probe PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/harness)
  target_compile_definitions(sdf_geometry_probe PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh")

  # V1/V2 (task 2026-08-04-smoothing-viewer-and-ui): does the app's mesh-upload
  # signature (counts + bounds) separate a brushed-smoothed mesh from its input,
  # and is mesh mass computed from the smoothed mesh? Prints a table, writes
  # evidence. A harness, not a ctest.
  #   cmake --build build --target smooth_viewer_identity_probe
  #   ./build/smooth_viewer_identity_probe [mesh] [res] [evidence_dir]
  add_executable(smooth_viewer_identity_probe EXCLUDE_FROM_ALL
    tests/harness/smooth_viewer_identity_probe.cpp)
  target_link_libraries(smooth_viewer_identity_probe PRIVATE topopt)
  target_compile_definitions(smooth_viewer_identity_probe PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")

  # STEP face -> voxel tagging test (M1.6). Drives the STEP cube fixture, so it
  # needs OCCT to import the solid and read its per-face triangulation.
  add_executable(test_tag tests/unit/test_tag.cpp)
  target_link_libraries(test_tag PRIVATE topopt)
  target_compile_definitions(test_tag PRIVATE
    STEP_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/step")
  add_test(NAME face_tag COMMAND test_tag)

  # mask_step_face test (M3.7): the M1.6 slab selection generalized with a voxel
  # depth, writing a design mask instead of grid tags. Drives the STEP cube
  # fixture (mask_step_face lives in the OCCT-gated step.cpp), so it needs OCCT.
  add_executable(test_mask_face tests/unit/test_mask_face.cpp)
  target_link_libraries(test_mask_face PRIVATE topopt)
  target_compile_definitions(test_mask_face PRIVATE
    STEP_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/step")
  add_test(NAME mask_face COMMAND test_mask_face)
endif()

# 3MF export/import round-trip (M6.1). Requires lib3mf (the writer/reader live in
# the lib3mf-gated src/io/threemf.cpp). Builds its meshes via marching cubes and
# round-trips them through write_3mf_file / read_3mf_file, asserting the same
# mesh-level V3 properties + volume-within-0.5% as the STL test. EXPORT_TMP_DIR
# (the build dir) is injected for the temporary files. CI configures with
# -DTOPOPT_REQUIRE_DEPS=ON (lib3mf present), so it always runs in the pipeline.
if(lib3mf_FOUND)
  add_executable(test_3mf tests/unit/test_3mf.cpp)
  target_link_libraries(test_3mf PRIVATE topopt)
  target_compile_definitions(test_3mf PRIVATE
    EXPORT_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME export_3mf COMMAND test_3mf)
endif()

# topopt-cli (M6.2): the canonical headless entry point driving the full §5
# pipeline (STEP import -> watertight -> voxelize -> geometric fixture-face
# selection -> minimize_plastic -> report + mesh export). The job runner
# (src/cli/run_job.cpp) drives import_step_file AND minimize_plastic, so both
# OCCT and Eigen are required; the 3MF output path additionally uses lib3mf via
# TOPOPT_HAVE_3MF (above) and is rejected with a diagnostic when absent. CI
# configures with -DTOPOPT_REQUIRE_DEPS=ON (all three present), so the CLI and
# its integration test always build and run in the pipeline.
# Shared production load-case builder (handoff 093 / LAN-offload STEP 0): the
# single grid/BC/options construction the iPad app (TopOptBridge) and the CLI
# both use for a declared load case.
#
# Handoff 134 DROPPED its OCCT gate. It never used an OCCT symbol; it needed
# tag_step_face / mask_step_face, which happened to live in the OCCT-gated
# step.cpp. Those moved to the always-built src/io/face_tag.cpp, so this now
# needs only Eigen (traction_loads / minimize_plastic_solved_grid). That is what
# lets an STL/3MF part run the full load-case pipeline on a slice without OCCT.
if(Eigen3_FOUND)
  target_sources(topopt PRIVATE src/cli/loadcase.cpp
    src/fea/face_loads.cpp      # TO rebuild stage 1: loads from the drawn face
    src/simp/stress_measure.cpp   # TO rebuild stage 2: stress read over a fixed size
    src/simp/printed_mass.cpp)    # TO rebuild stage 2: printed grams at walls and infill
endif()

if(OpenCASCADE_FOUND AND Eigen3_FOUND)
  target_sources(topopt PRIVATE src/cli/run_job.cpp)

  # THE job.json -> ProductionLoadCase COPY, tested at its own seam (task
  # 2026-08-06-strut-line-width-field, S0). production_loadcase_from_job lost
  # `wall_line_width_outer_mm` to a merge-conflict resolution and no test noticed:
  # the parser test stops one step short of it and the knockdown test starts one
  # step past it, setting MinimizePlasticOptions directly. This drives a
  # JobDescription through the real helper and asserts every carried field
  # arrives, that an OMITTED outer width still reaches the mirror-inner sentinel,
  # and the wall-ring arithmetic the width feeds. Synthetic in-code StepModel, no
  # solve — it lives here only because run_job.cpp is compiled in this block.
  add_executable(test_job_loadcase_copy tests/unit/test_job_loadcase_copy.cpp)
  target_link_libraries(test_job_loadcase_copy PRIVATE topopt)
  add_test(NAME job_loadcase_copy COMMAND test_job_loadcase_copy)

  add_executable(topopt_cli src/cli/main.cpp)
  set_target_properties(topopt_cli PROPERTIES OUTPUT_NAME topopt-cli)
  target_link_libraries(topopt_cli PRIVATE topopt)
  # Build fingerprint for `topopt-cli --version` (handoff 093, worker /health +
  # the app's version-skew refusal): the core's tree hash at BUILD time, with a
  # dirty marker (see topopt_fingerprint at the top of this file), else "dev".
  # Two cores that differ silently produce different parts, so the app refuses
  # a worker whose fingerprint != its own.
  topopt_use_fingerprint(topopt_cli topopt_fingerprint)
  # Dev/CI defaults for --materials / --rules: the committed files. The flags
  # override them; the integration test passes both explicitly.
  target_compile_definitions(topopt_cli PRIVATE
    TOPOPT_CLI_DEFAULT_MATERIALS="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    TOPOPT_CLI_DEFAULT_RULES="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")

  # `topopt-cli lattice-file` through the real binary, as the worker runs it (--materials is
  # passed and not read), on the repo's 10 mm cube STEP: made (exit 0), and a region whose
  # face the cube does not have is refused with its plain line.
  if(manifold_FOUND)
    add_test(NAME cli_lattice_file COMMAND topopt_cli lattice-file
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/lattice_file/job.json"
      --out "${CMAKE_CURRENT_BINARY_DIR}/cli_lattice_file"
      --materials "${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json")
    add_test(NAME cli_lattice_file_refused COMMAND topopt_cli lattice-file
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/lattice_file/job_missing_faces.json"
      --out "${CMAKE_CURRENT_BINARY_DIR}/cli_lattice_file_refused")
    set_tests_properties(cli_lattice_file_refused PROPERTIES PASS_REGULAR_EXPRESSION
      "lattice-file: REFUSED \\(region_faces_missing\\): Region 2 points at faces this part does not have")
    # Install 3 (rule V4): the strength check of the new engine's lattice file, the old check fed from the layout:
    # checked and accepted, not accepted (thinnest struts, heavy load), no check = no block and the same file, cut
    # cells and a left-out bar get no credit, a type with no strut law, and the strength job's refusals.
    add_executable(test_lattice_strength tests/validation/test_lattice_strength.cpp)
    target_link_libraries(test_lattice_strength PRIVATE topopt)
    target_compile_definitions(test_lattice_strength PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      DOCS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../docs/strength-check"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME lattice_strength COMMAND test_lattice_strength)
    # The type matrix (2026-11-24): every strut type through the layout and the file job on core's fixtures (the cube,
    # the filleted bore plate, the L-bracket stood on end), Structural (with the strength check) and Aesthetic, Auto
    # and a typed cell, a face region and the whole part; each check with its RED control; the octet's bytes pinned.
    add_executable(test_lattice_types_matrix tests/validation/test_lattice_types_matrix.cpp)
    target_link_libraries(test_lattice_types_matrix PRIVATE topopt)
    target_compile_definitions(test_lattice_types_matrix PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME lattice_types_matrix COMMAND test_lattice_types_matrix)
    # notes28 sheets (SPEC section 6): gyroid and Schwarz-D on the new engine, laid, made and checked on the same
    # fixtures, each check with its RED control; the octet's bytes pinned.
    add_executable(test_lattice_sheets_matrix tests/validation/test_lattice_sheets_matrix.cpp)
    target_link_libraries(test_lattice_sheets_matrix PRIVATE topopt)
    target_compile_definitions(test_lattice_sheets_matrix PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME lattice_sheets_matrix COMMAND test_lattice_sheets_matrix)
    # notes28 sheets, builder B: the strength check and the data out for gyroid and Schwarz-D (credit by place, the
    # floor, the band, the blend band, the margins per voxel, sheet_cells.bin, the CLI's check, the file job's key).
    add_executable(test_lattice_sheets_strength tests/validation/test_lattice_sheets_strength.cpp)
    target_link_libraries(test_lattice_sheets_strength PRIVATE topopt)
    target_compile_definitions(test_lattice_sheets_strength PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME lattice_sheets_strength COMMAND test_lattice_sheets_strength)
    # His 11-25: print resolutions when exporting (Full / Medium / Coarse). Full is today's file byte for byte (every strut
    # type and both sheets, pinned); Medium and Coarse print-clean, no strut or wall thinner; the layout's size estimate
    # within its stated error; each with its RED control.
    add_executable(test_print_resolution tests/validation/test_print_resolution.cpp)
    target_link_libraries(test_print_resolution PRIVATE topopt)
    target_compile_definitions(test_print_resolution PRIVATE
      FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME print_resolution COMMAND test_print_resolution)
    # His print orientation (P2): "rotate at the door". The same job with up = +X makes the same file and report as a
    # copy of everything turned by hand; each input left unturned is caught (print_frame.hpp).
    add_executable(test_print_frame tests/validation/test_print_frame.cpp)
    target_link_libraries(test_print_frame PRIVATE topopt)
    target_compile_definitions(test_print_frame PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME print_frame COMMAND test_print_frame)
    # OS19's companion (2026-11-26): how deep a Solid finish under the loaded face clears the interim guard, swept on the
    # check's own grid with the stage switch off and `face`; the result's solid_depth_needed_mm is held to the sweep.
    add_executable(test_organic_bare_lattice_depth tests/validation/test_organic_bare_lattice_depth.cpp)
    target_link_libraries(test_organic_bare_lattice_depth PRIVATE topopt)
    target_compile_definitions(test_organic_bare_lattice_depth PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME organic_bare_lattice_depth COMMAND test_organic_bare_lattice_depth)
    # The Organic strength check repeats bit for bit: the same made job twice in one process, the same strength bytes.
    add_executable(test_organic_frame_repeat tests/validation/test_organic_frame_repeat.cpp)
    target_link_libraries(test_organic_frame_repeat PRIVATE topopt)
    target_compile_definitions(test_organic_frame_repeat PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME organic_frame_repeat COMMAND test_organic_frame_repeat)
    # Organic strength CUT 1 (C1): the break check's gate and limit law on made shapes; with "marks DIR" its marks 1 and 2.
    add_executable(test_organic_break_check tests/validation/test_organic_break_check.cpp)
    target_link_libraries(test_organic_break_check PRIVATE topopt)
    target_compile_definitions(test_organic_break_check PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME organic_break_check COMMAND test_organic_break_check)
  endif()

  # M6.2 integration test: the maintainer-authored demo job in
  # tests/fixtures/demo/ end-to-end, asserting the geometry facts and run
  # invariants of tests/fixtures/demo/expected_values.json, plus cross-process
  # determinism through the real topopt-cli binary. With lib3mf (always in CI)
  # it runs the pristine 3MF fixture job; without it (some local builds) it
  # runs a byte-patched STL copy written to the build dir — the fixture is
  # never modified.
  add_executable(test_cli tests/validation/test_cli.cpp)
  target_link_libraries(test_cli PRIVATE topopt)
  target_compile_definitions(test_cli PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  if(lib3mf_FOUND)
    target_compile_definitions(test_cli PRIVATE TOPOPT_HAVE_3MF)
  endif()
  add_test(NAME cli_demo COMMAND test_cli)

  # ★ THE SIZE PROBE AND THE RUN MUST AGREE ABOUT WHICH WALLS ARE DEAD
  # (#354's audit, 2026-09-29). The domain the synthesis runs over is chosen in
  # run_job.cpp, inside one of its anonymous namespaces (:67-7774), so no unit test
  # can name the decision -- run_job.cpp itself IS linked and reachable, via
  # production_loadcase_from_job, but nothing inside those namespaces is. The only way
  # to see WHICH domain the probe passes is therefore to run the binary: one `lattice-variant` on a tiny L-prism
  # fixture (~4 s at resolution 48) writes both organic_probe.json and run_info.json,
  # and the test compares the dead verdicts AND the numbers behind them.
  add_executable(test_organic_dead_parity tests/validation/test_organic_dead_parity.cpp)
  target_link_libraries(test_organic_dead_parity PRIVATE topopt)
  target_compile_definitions(test_organic_dead_parity PRIVATE
    ORGANIC_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/organic"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  add_test(NAME cli_organic_dead_parity COMMAND test_organic_dead_parity)

  # ★ D10/E3: an empty post-beam mask is a REFUSAL, not a finished part. The decision
  # sits in run_job.cpp's anonymous namespace and what is under test is what a RUN
  # concludes, so this runs the binary: one job whose lattice the outline beam clears
  # entirely (must refuse) and its control, whose lattice survives (must still accept
  # with a NON-EMPTY lattice, so the pair cannot both pass by refusing everything).
  add_executable(test_empty_post_beam_mask tests/validation/test_empty_post_beam_mask.cpp)
  target_link_libraries(test_empty_post_beam_mask PRIVATE topopt)
  target_compile_definitions(test_empty_post_beam_mask PRIVATE
    ORGANIC_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/organic"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  add_test(NAME cli_empty_post_beam_mask COMMAND test_empty_post_beam_mask)

  # ★ R1: the in-plane slot origin as SENT. Three fixtures: the plan validates only
  # because the grid was stated; the identical plan without the key is refused (the
  # control, without which a loosened alignment check would look the same); and a slot
  # origin off the face plane is refused by name.
  add_executable(test_slot_origin tests/validation/test_slot_origin.cpp)
  target_link_libraries(test_slot_origin PRIVATE topopt)
  target_compile_definitions(test_slot_origin PRIVATE
    ORGANIC_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/organic"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  add_test(NAME cli_slot_origin COMMAND test_slot_origin)

  # ★ Ruling 4: ownership of shared space. Reversing the declaration order must emit a
  # byte-identical lattice (it did not before: the first-declared region swallowed the
  # shared volume), and a cross-region overlap is a straddled seam only where each cell's
  # centre is owned by its own region.
  add_executable(test_region_ownership tests/validation/test_region_ownership.cpp)
  target_link_libraries(test_region_ownership PRIVATE topopt)
  target_compile_definitions(test_region_ownership PRIVATE
    ORGANIC_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/organic"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  add_test(NAME cli_region_ownership COMMAND test_region_ownership)

  # ★ K3: on a plan job the PLAN is the design (reviewer, 2026-10-10). The companion is
  # printed minus the plan's cells, the certificate's posture is the plan's mask and the
  # plan's own per-cell density, and the receipt states the solid remainder per region.
  # Proven as DIFFERENCES between a partial-depth plan and a full-depth control, because
  # the pre-K3 binary reported the same companion volume for both.
  add_executable(test_plan_is_the_design tests/validation/test_plan_is_the_design.cpp)
  target_link_libraries(test_plan_is_the_design PRIVATE topopt)
  target_compile_definitions(test_plan_is_the_design PRIVATE
    ORGANIC_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/organic"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  add_test(NAME cli_plan_is_the_design COMMAND test_plan_is_the_design)

  # ★ THE OUTLINE INDEX (2026-10-24): its ring walk was unbounded in the FAR field, which
  # cost eleven hours on 102117B9 before it was caught. A visit CAP rather than a
  # stopwatch, plus bit-exactness against the unindexed scan on near AND far samples --
  # the far field being what the original 4.264 us/query measurement missed.
  add_executable(test_outline_index tests/unit/test_outline_index.cpp)
  target_link_libraries(test_outline_index PRIVATE topopt)
  add_test(NAME outline_index COMMAND test_outline_index)

  # ★ K6 PART 2 (2026-10-10): the ownership clip and stepped_region_owner must agree at
  # every point of a shared volume. The reviewer's "10,000 random points per shared
  # volume" bar, as a unit test: the agreement is a property of two pure functions, and
  # measuring it through a run would sample it only where struts happen to lie.
  add_executable(test_owner_clip tests/unit/test_owner_clip.cpp)
  target_link_libraries(test_owner_clip PRIVATE topopt)
  add_test(NAME owner_clip COMMAND test_owner_clip)

  # ★ RULING 2 (2026-10-10): the outline is a CLIP, in every job that sends one.
  # clip_segment consulted the include region not at all, so a cell the outline cuts had
  # its struts drawn across the cut in voxels the mask certified SOLID. Measured as a
  # ratio against a no-outline control arm, because pre-clip the outlined job wrote 100.2%
  # of the control's lattice for a quarter of the area.
  add_executable(test_outline_clip tests/validation/test_outline_clip.cpp)
  target_link_libraries(test_outline_clip PRIVATE topopt)
  target_compile_definitions(test_outline_clip PRIVATE
    ORGANIC_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/organic"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  add_test(NAME cli_outline_clip COMMAND test_outline_clip)

  # ★ Every subcommand that writes a receipt stamps the binary that wrote it
  # (reviewer, 2026-10-01). `analyze` and `lattice-variant` return before main.cpp
  # populates the fingerprint, so their run_info.json carried "unknown". Runs the real
  # binary and compares the receipt against the binary's own --version line.
  add_executable(test_run_info_fingerprint tests/validation/test_run_info_fingerprint.cpp)
  target_link_libraries(test_run_info_fingerprint PRIVATE topopt)
  target_compile_definitions(test_run_info_fingerprint PRIVATE
    ORGANIC_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/organic"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  add_test(NAME cli_run_info_fingerprint COMMAND test_run_info_fingerprint)

  # Task 2026-08-03-variant-postprocessing-fix (defect 1): design.bin is
  # published AFTER EVERY VARIANT, not once at the end of the ladder. Runs the
  # real topopt-cli as a subprocess and reads the container back at the moment
  # each VARIANT line arrives — the way the LAN worker's /files route sees it —
  # then proves the finished run's artifacts are byte-identical to a control run.
  add_executable(test_design_stream tests/validation/test_design_stream.cpp)
  target_link_libraries(test_design_stream PRIVATE topopt)
  target_compile_definitions(test_design_stream PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    TOPOPT_CLI_EXE="$<TARGET_FILE:topopt_cli>")
  add_dependencies(test_design_stream topopt_cli)
  add_test(NAME design_stream COMMAND test_design_stream)

  # STEP-0 parity gate (handoff 093): proves configure_production_options +
  # build_production_loadcase — the ONE seam the CLI and the iPad app both route
  # through — apply the production solver config and produce a deterministic,
  # bit-identical design, so a desktop worker running the CLI returns the same
  # part the app would. Drives OCCT (STEP) + Eigen (minimize_plastic).
  add_executable(test_production_parity tests/validation/test_production_parity.cpp)
  target_link_libraries(test_production_parity PRIVATE topopt)
  target_compile_definitions(test_production_parity PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME production_parity COMMAND test_production_parity)

  # Clearance parity + effect gate (handoff 100): on the SAME shared seam, an
  # empty clearance list is byte-identical to the pre-100 path (THE ONE RULE), and
  # a declared bolt clearance rasterizes a FrozenVoid swept cylinder that forbids
  # growth so the bore stays open — a real, reported design change. Drives OCCT
  # (STEP) + Eigen (minimize_plastic).
  add_executable(test_clearance_parity tests/validation/test_clearance_parity.cpp)
  target_link_libraries(test_clearance_parity PRIVATE topopt)
  target_compile_definitions(test_clearance_parity PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME clearance_parity COMMAND test_clearance_parity)

  # Face-protection parity + builder contract (handoff 124): on the SAME shared
  # seam, an empty protection list is byte-identical to the pre-124 path (THE ONE
  # RULE), a declared protection freezes the face's own skin FrozenSolid and
  # reports it honestly (which face, voxels frozen, depth in voxels), and a depth
  # exceeding the face's solid thickness freezes what exists and SAYS so
  # (thinner_than_depth, bounded by the part). Drives OCCT (STEP) + Eigen.
  add_executable(test_face_protection_parity tests/validation/test_face_protection_parity.cpp)
  target_link_libraries(test_face_protection_parity PRIVATE topopt)
  target_compile_definitions(test_face_protection_parity PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME face_protection_parity COMMAND test_face_protection_parity)

  # CORE LIST item 40 (his Carriage Arms run 13185527): a reduction rung that asks
  # for less than the part's frozen material alone prints clamps to the density
  # floor. Pins the flag, the frozen share and what froze it (through the same
  # build_production_loadcase seam, on the demo l-bracket with protected faces), and
  # that the rungs below the floor rung (same target, same design) are reported
  # skipped, not run. Drives OCCT (STEP) + Eigen.
  add_executable(test_starved_rung tests/validation/test_starved_rung.cpp)
  target_link_libraries(test_starved_rung PRIVATE topopt)
  target_compile_definitions(test_starved_rung PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME starved_rung COMMAND test_starved_rung)

  # CORE LIST items 41 + 47: the export keeps every body that holds an anchor or a
  # load (it kept only the largest, so his split arms saved one arm), and a rung
  # whose design detaches an anchored piece the part as drawn joined to a load is
  # rejected naming the faces (his cut holes). Through run_job on two meshes.
  add_executable(test_export_bodies tests/validation/test_export_bodies.cpp)
  target_link_libraries(test_export_bodies PRIVATE topopt)
  target_compile_definitions(test_export_bodies PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME export_bodies COMMAND test_export_bodies)

  # CORE LIST item 50: "Redesign to strengthen" — three versions rebuilt in the box,
  # each verified on its exported geometry; unreachable targets reported; a failing
  # part referenced to the requirement; without the key, today's growth ladder.
  add_executable(test_strengthen tests/validation/test_strengthen.cpp)
  target_link_libraries(test_strengthen PRIVATE topopt)
  target_compile_definitions(test_strengthen PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME strengthen COMMAND test_strengthen)
  # Load scenarios with "Redesign to strengthen" (reviewer 2026-10-26 12:46): every
  # step on the worst scenario, every version verified on its export in every
  # scenario; two blocks a push can only join through the gap come out as one body.
  add_executable(test_scenarios_strengthen tests/validation/test_scenarios_strengthen.cpp)
  target_link_libraries(test_scenarios_strengthen PRIVATE topopt)
  target_compile_definitions(test_scenarios_strengthen PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME scenarios_strengthen COMMAND test_scenarios_strengthen)
  # LOAD SCENARIOS (his ask 2026-10-27): every scenario's own fields beside fields.bin.
  add_executable(test_scenario_fields tests/validation/test_scenario_fields.cpp)
  target_link_libraries(test_scenario_fields PRIVATE topopt)
  target_compile_definitions(test_scenario_fields PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME scenario_fields COMMAND test_scenario_fields)
  # E2.1 (plan.md §B6): a lattice graded on the worst scenario, certified under each.
  add_executable(test_lattice_scenarios tests/validation/test_lattice_scenarios.cpp)
  target_link_libraries(test_lattice_scenarios PRIVATE topopt)
  target_compile_definitions(test_lattice_scenarios PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_scenarios COMMAND test_lattice_scenarios)
  # Ruling 11-06 2(a) + 2(c): a lattice is never "margin inf, ACCEPTED"; run_info.json
  # never writes a bare inf.
  add_executable(test_lattice_no_solid tests/validation/test_lattice_no_solid.cpp)
  target_link_libraries(test_lattice_no_solid PRIVATE topopt)
  target_compile_definitions(test_lattice_no_solid PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_no_solid COMMAND test_lattice_no_solid)
  # Ruling 11-08 (B): each type's own strut-strength law certifies its fully latticed bar.
  add_executable(test_lattice_type_strut_law tests/validation/test_lattice_type_strut_law.cpp)
  target_link_libraries(test_lattice_type_strut_law PRIVATE topopt)
  target_compile_definitions(test_lattice_type_strut_law PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    LAW_EVIDENCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../evidence/2026-11-09-lattice-type-strut-laws"
    LOW_LAW_EVIDENCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../evidence/2026-11-25-strut-laws-low-density")
  add_test(NAME lattice_type_strut_law COMMAND test_lattice_type_strut_law)
  # E2.4 (ruling 11-06 (1)): outer_finish "none", the open lattice, its cut cells uncredited.
  add_executable(test_lattice_open_finish tests/validation/test_lattice_open_finish.cpp)
  target_link_libraries(test_lattice_open_finish PRIVATE topopt)
  target_compile_definitions(test_lattice_open_finish PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_open_finish COMMAND test_lattice_open_finish)
  # Skin per zone (reviewer's ruling 11-08 (1) + (2b)): lattice.regions[].skin.
  add_executable(test_lattice_zone_skin tests/validation/test_lattice_zone_skin.cpp)
  target_link_libraries(test_lattice_zone_skin PRIVATE topopt)
  target_compile_definitions(test_lattice_zone_skin PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_zone_skin COMMAND test_lattice_zone_skin)
  # The rim on a real part (reviewer's ruling 11-08 (A)): the shipped surface's sharp edges.
  add_executable(test_lattice_mesh_rim tests/validation/test_lattice_mesh_rim.cpp)
  target_link_libraries(test_lattice_mesh_rim PRIVATE topopt)
  target_compile_definitions(test_lattice_mesh_rim PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_mesh_rim COMMAND test_lattice_mesh_rim)
  # Ruling 11-09: the SOLID beside a latticed part -- no sliver, faces on the part's surface.
  add_executable(test_lattice_solid_companion tests/validation/test_lattice_solid_companion.cpp)
  target_link_libraries(test_lattice_solid_companion PRIVATE topopt)
  target_compile_definitions(test_lattice_solid_companion PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_solid_companion COMMAND test_lattice_solid_companion)
  # E3 (plan.md §B7): an include region's own cell window on the swept plan.
  add_executable(test_lattice_region_cell_window tests/validation/test_lattice_region_cell_window.cpp)
  target_link_libraries(test_lattice_region_cell_window PRIVATE topopt)
  target_compile_definitions(test_lattice_region_cell_window PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_region_cell_window COMMAND test_lattice_region_cell_window)
  # Ruling 2 (2026-11-06): the shape grade is a graded band, the preview's law, built by the run.
  add_executable(test_lattice_shape_band tests/validation/test_lattice_shape_band.cpp)
  target_link_libraries(test_lattice_shape_band PRIVATE topopt)
  target_compile_definitions(test_lattice_shape_band PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_shape_band COMMAND test_lattice_shape_band)
  # E2.2 + E2.3 (plan.md §B6): the "- Lattice faces" mode; No lattice on a face region.
  add_executable(test_lattice_whole_part tests/validation/test_lattice_whole_part.cpp)
  target_link_libraries(test_lattice_whole_part PRIVATE topopt)
  target_compile_definitions(test_lattice_whole_part PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_whole_part COMMAND test_lattice_whole_part)
  # E3 (plan.md §B7): an include region's own grading.
  add_executable(test_lattice_region_grading tests/validation/test_lattice_region_grading.cpp)
  target_link_libraries(test_lattice_region_grading PRIVATE topopt)
  target_compile_definitions(test_lattice_region_grading PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_region_grading COMMAND test_lattice_region_grading)
  # The swept cell plan never leaves a balance-split block mixed (TO-core's finding).
  add_executable(test_cell_plan_mixed_block tests/unit/test_cell_plan_mixed_block.cpp)
  target_link_libraries(test_cell_plan_mixed_block PRIVATE topopt)
  add_test(NAME cell_plan_mixed_block COMMAND test_cell_plan_mixed_block)
  # Item 50 acceptance (ruling 2026-10-26): specks are a note, not a refusal; a
  # refused version's note names the real reason.
  add_executable(test_strengthen_accept tests/unit/test_strengthen_accept.cpp)
  target_link_libraries(test_strengthen_accept PRIVATE topopt)
  add_test(NAME strengthen_accept COMMAND test_strengthen_accept)

  # CORE LIST item 42, option B: a part that was one piece as drawn stays one piece
  # (split carrying bodies are bridged before certification, and said so); item 47's
  # rejection is the fallback; a part drawn as two bodies is left as two.
  add_executable(test_bridge tests/validation/test_bridge.cpp)
  target_link_libraries(test_bridge PRIVATE topopt)
  target_compile_definitions(test_bridge PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
  add_test(NAME bridge COMMAND test_bridge)

  # REAL BOLTS (reviewer 2026-10-25 20:10): bearing anchors, compression-only normal
  # springs released in tension until the contact set settles; three solvers agree;
  # the plate's margin converges across resolutions.
  add_executable(test_bearing tests/validation/test_bearing.cpp)
  target_link_libraries(test_bearing PRIVATE topopt)
  target_compile_definitions(test_bearing PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME bearing COMMAND test_bearing)

  # LOAD SCENARIOS, engine (reviewer 2026-10-26 03:45): every scenario solved each
  # iteration (smooth max), certified each; an OFF anchor is a weak spring; two blocks
  # a push can only join through the gap come out as one body.
  add_executable(test_scenarios tests/validation/test_scenarios.cpp)
  target_link_libraries(test_scenarios PRIVATE topopt)
  target_compile_definitions(test_scenarios PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME scenarios COMMAND test_scenarios)
  # LOAD SCENARIOS: a scenario's own region anchors (a cut piece as its anchor).
  add_executable(test_scenario_anchor_regions tests/validation/test_scenario_anchor_regions.cpp)
  target_link_libraries(test_scenario_anchor_regions PRIVATE topopt)
  target_compile_definitions(test_scenario_anchor_regions PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME scenario_anchor_regions COMMAND test_scenario_anchor_regions)
  # LOAD SCENARIOS count in proportion to their load (his ask 2026-10-28).
  add_executable(test_scenario_weights tests/validation/test_scenario_weights.cpp)
  target_link_libraries(test_scenario_weights PRIVATE topopt)
  target_compile_definitions(test_scenario_weights PRIVATE
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME scenario_weights COMMAND test_scenario_weights)

  # CORE LIST item KEEP: kept regions exported exactly (the part's own CAD geometry)
  # and merged into one closed shell. Needs Manifold (core/vcpkg-ports/manifold).
  if(manifold_FOUND)
    add_executable(test_keep tests/validation/test_keep.cpp)
    target_link_libraries(test_keep PRIVATE topopt)
    target_compile_definitions(test_keep PRIVATE
      MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME keep COMMAND test_keep)

    # ORIENTED keep regions (ruling 2026-10-26 23:48): a tilted bore and a slanted face
    # exported exactly. The test builds its part with Manifold.
    add_executable(test_keep_oriented tests/validation/test_keep_oriented.cpp)
    target_link_libraries(test_keep_oriented PRIVATE topopt manifold::manifold)
    target_compile_definitions(test_keep_oriented PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME keep_oriented COMMAND test_keep_oriented)

    # KEEP CLEAR, EXACTLY (ruling 2026-11-03 19:55): every file is cut out of its Keep
    # clears by Manifold (bolt and tilted face slab; the part wins; circumscribed).
    add_executable(test_keep_clear_exact tests/validation/test_keep_clear_exact.cpp)
    target_link_libraries(test_keep_clear_exact PRIVATE topopt manifold::manifold)
    add_test(NAME keep_clear_exact COMMAND test_keep_clear_exact)

    # GRADING + A DESIGN BOX (ruling 2026-11-03 23:05, option (b)): a graded design-box
    # job runs, and no level lays a cell the certificate calls solid.
    add_executable(test_designbox_graded_lattice
      tests/validation/test_designbox_graded_lattice.cpp)
    target_link_libraries(test_designbox_graded_lattice PRIVATE topopt manifold::manifold)
    target_compile_definitions(test_designbox_graded_lattice PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME designbox_graded_lattice COMMAND test_designbox_graded_lattice)

    # PROTECT on a growth run (ruling 2026-10-27 03:57): nothing grows inside a
    # protected hole or in front of a protected face; the bore and face stay exact.
    add_executable(test_keep_strengthen tests/validation/test_keep_strengthen.cpp)
    target_link_libraries(test_keep_strengthen PRIVATE topopt manifold::manifold)
    target_compile_definitions(test_keep_strengthen PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME keep_strengthen COMMAND test_keep_strengthen)

    # ENGINE BATCH E1: the finished shape (thin-spot cleanup + surface finish).
    add_executable(test_finish tests/unit/test_finish.cpp)
    target_link_libraries(test_finish PRIVATE topopt manifold::manifold)
    target_include_directories(test_finish PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/harness)
    target_compile_definitions(test_finish PRIVATE TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME finish COMMAND test_finish)
    add_executable(test_finish_run tests/validation/test_finish_run.cpp)
    target_link_libraries(test_finish_run PRIVATE topopt manifold::manifold)
    target_compile_definitions(test_finish_run PRIVATE
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    if(lib3mf_FOUND)
      target_compile_definitions(test_finish_run PRIVATE TOPOPT_HAVE_3MF)
    endif()
    add_test(NAME finish_run COMMAND test_finish_run)
    # The finish's local weld (12-11, plan-weld.md step 3): near the keep regions, the whole-file weld's shape.
    add_executable(test_finish_local_weld tests/unit/test_finish_local_weld.cpp)
    target_link_libraries(test_finish_local_weld PRIVATE topopt manifold::manifold)
    add_test(NAME finish_local_weld COMMAND test_finish_local_weld)
  endif()

  # ★ THE DEPTH TIE + THE PAD, COUNTED APART (task 2026-08-12-lattice-page-
  # redesign). §0a/R2: a face that is both protected and a lattice region carries
  # ONE depth, and a job stating two is refused with both figures; per-face depths
  # freeze different slabs and an empty list is the pre-task global behaviour.
  # §1f: `face_protection_reports` is EXACTLY what the user declared, and the
  # anchor/load structural pad is reported separately — with a positive control
  # proving the pad is still applied, so the check cannot pass by its removal.
  add_executable(test_lattice_depth_tie tests/validation/test_lattice_depth_tie.cpp)
  target_link_libraries(test_lattice_depth_tie PRIVATE topopt)
  target_compile_definitions(test_lattice_depth_tie PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo")
  add_test(NAME lattice_depth_tie COMMAND test_lattice_depth_tie)

  # E4 (j), ruling 2026-11-07 19:55: Keep clear on a CUT PIECE ("region_id") clears that
  # piece only -- the optimizer's overlay, the lattice's keep-out and the predicate, on a
  # flat piece and a round one, each against the whole face as its control.
  add_executable(test_keep_clear_region tests/validation/test_keep_clear_region.cpp)
  target_link_libraries(test_keep_clear_region PRIVATE topopt)
  target_compile_definitions(test_keep_clear_region PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo")
  add_test(NAME keep_clear_region COMMAND test_keep_clear_region)

  # Small-face load loss (handoff 099): a load face smaller than a voxel footprint
  # at a coarse resolution tags ZERO voxels, so build_production_loadcase skips the
  # group and external_loads arrives empty. This locks the new per-group
  # instrumentation (the "zero-tagged"/"zero-force" skip reasons) AND the
  # empty-external-set outcome, on a synthetic in-code StepModel (no OCCT/fixture);
  # it lives here because build_production_loadcase is compiled in this block.
  add_executable(test_loadcase_small_face
    tests/validation/test_loadcase_small_face.cpp)
  target_link_libraries(test_loadcase_small_face PRIVATE topopt)
  add_test(NAME loadcase_small_face COMMAND test_loadcase_small_face)

  # Load-case face-id resolution legibility (task analyze-loadcase-resolution):
  # an out-of-range anchor/load face id must fail naming the id, the count
  # available and the valid range (N5); the empty-load-case refusal must name
  # WHICH group resolved to nothing and WHY through the structured per-group
  # reports + the shared no_external_load_message composer (N4); a face-id-less
  # model (exported variant / lost sidecar) is called out as such. Synthetic
  # in-code StepModel, no OCCT.
  add_executable(test_loadcase_resolution
    tests/validation/test_loadcase_resolution.cpp)
  target_link_libraries(test_loadcase_resolution PRIVATE topopt)
  add_test(NAME loadcase_resolution COMMAND test_loadcase_resolution)

  # Mesh-optimize path (handoff 2026-07-24-mesh-optimize-path): a MESH part
  # (STL/3MF) runs the SAME §5 pipeline run_job drives for a STEP part. Three
  # claims, all needing OCCT for the B-rep ground truth:
  #   A. import_part_file(<step>) is byte-identical to import_step_file(<step>)
  #      — dispatching by format did not perturb the STEP front door.
  #   B. STEP-vs-mesh equivalence THROUGH voxelization + tagging: the demo
  #      L-bracket exported to STL and re-imported via the mesh path yields the
  #      identical voxel grid + solid set + fixture-tag set as its own B-rep,
  #      across resolutions (extends segment_vs_step past face structure).
  #   C. run_job() end-to-end on the committed small STL fixture
  #      (tests/fixtures/mesh/plate_bore.stl) → finalized report + accepted
  #      variants + fields, deterministic twice-run.
  # Drives run_job (OCCT+Eigen) + the STL fixture; the demo/materials/rules and
  # the build dir (for run outputs + the temporary STL export) are injected.
  # Loadcase-analyze (handoff 2026-07-28-loadcase-analyze): the analyze path now
  # certifies a FIXED design under a DECLARED external load, not only self-weight —
  # the fact bar S3 needs (under self-weight a lighter part is always safer, so no
  # geometry change can move a verdict DOWN). Proves, at the analyze_fixed_design +
  # build_production_loadcase seam (synthetic model, full control) and end to end
  # through analyze_job on the demo l-bracket (OCCT front door): L1 self-weight
  # reproduction bit-identical, L2 loadcase rung reproduction bit-identical, L3 the
  # gate REJECTS under a declared load, L4 deterministic re-run, and L5 a nonexistent
  # / empty-external load FAILS LOUDLY (never a silent self-weight fallback). Drives
  # minimize_plastic + analyze_fixed_design (Eigen) and analyze_job (OCCT); the demo
  # fixture, materials, rules and the temp dir are injected.
  add_executable(test_loadcase_analyze tests/validation/test_loadcase_analyze.cpp)
  target_link_libraries(test_loadcase_analyze PRIVATE topopt)
  target_compile_definitions(test_loadcase_analyze PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME loadcase_analyze COMMAND test_loadcase_analyze)

  # Task lattice-page-core-hookup: primitive ROLES in the job schema (stage 1),
  # grading on the optimize path (stage 4) and the analyze mode (stage 3), end
  # to end through run_job / analyze_job on the committed plate_bore fixture and
  # a synthetic thick cylinder. Voxel-exact role precedence is unit-tested in
  # lattice_boundary; this proves the schema -> run -> receipt plumbing.
  add_executable(test_lattice_hookup tests/validation/test_lattice_hookup.cpp)
  target_link_libraries(test_lattice_hookup PRIVATE topopt)
  target_compile_definitions(test_lattice_hookup PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_hookup COMMAND test_lattice_hookup)

  # Task 2026-08-04-protect-freeze-vs-solidity: PROTECT IS A FREEZE, NOT A
  # SOLIDITY DECLARATION. Drives run_job on the demo l-bracket with a declared
  # load case + a face protection + lattice ROLE regions over the protected face,
  # and asserts both directions (include => latticed, exclude => solid), the
  # frozen-scoped certified-equals-exported audit, that the warning fires on a
  # clearance void and NOT on frozen material, and the pre-flight region forecast.
  add_executable(test_protect_freeze_vs_solidity
    tests/validation/test_protect_freeze_vs_solidity.cpp)
  target_link_libraries(test_protect_freeze_vs_solidity PRIVATE topopt)
  target_compile_definitions(test_protect_freeze_vs_solidity PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME protect_freeze_vs_solidity
    COMMAND test_protect_freeze_vs_solidity)

  # Task 2026-08-02-lattice-a-variant: LATTICE A FINISHED VARIANT — the job that
  # did not exist. Drives run_job (which now stores each variant's design) and
  # then lattice_variant_job on the stored design, asserting the no-ladder,
  # same-load-case, same-object, graded-with-no-sim, strut-report and
  # determinism bars end to end on the committed plate_bore fixture and a
  # synthetic thick cylinder.
  add_executable(test_lattice_variant tests/validation/test_lattice_variant.cpp)
  target_link_libraries(test_lattice_variant PRIVATE topopt)
  target_compile_definitions(test_lattice_variant PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_variant COMMAND test_lattice_variant)

  # Task 2026-08-03-design-box-recertification: a design-box run must be
  # latticeable and re-certifiable. Drives run_job (design box + lattice, which
  # used to REFUSE) and lattice_variant_job on the stored design, and carries the
  # negative control the load-case bar rests on — a reconstruction that skips the
  # BC/load remap must NOT reproduce the recorded margin.
  add_executable(test_designbox_lattice_recert
    tests/validation/test_designbox_lattice_recert.cpp)
  target_link_libraries(test_designbox_lattice_recert PRIVATE topopt)
  target_compile_definitions(test_designbox_lattice_recert PRIVATE
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME designbox_lattice_recert COMMAND test_designbox_lattice_recert)

  # THE ENCLOSED-VOID RULE, END TO END (task 2026-08-05-lattice-void-reaches-
  # exterior). test_lattice_void proves the WALK on constructed grids; this one
  # proves the WIRING — schema key -> run_job -> refusal -> receipt -> run_info —
  # on a real optimize run with a deliberately sealed lattice-filled cavity, and
  # carries the OPEN control (the same slab, one dimension widened so it reaches
  # the surface) that stops every bar from being met by a check that refuses
  # everything.
  add_executable(test_lattice_void_exterior
    tests/validation/test_lattice_void_exterior.cpp)
  target_link_libraries(test_lattice_void_exterior PRIVATE topopt)
  target_compile_definitions(test_lattice_void_exterior PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME lattice_void_exterior COMMAND test_lattice_void_exterior)

  # Task 2026-08-03-selfweight-clearance-void-crash: self-weight must never be
  # applied to a voxel a keep-clear has voided. Drives minimize_plastic on a
  # design box whose clearance reaches into the growth region with NO declared
  # load (which used to throw "under-constrained system"), and reads the
  # production sources to assert the fix stayed in the ONE definition.
  add_executable(test_selfweight_clearance_void
    tests/validation/test_selfweight_clearance_void.cpp)
  target_link_libraries(test_selfweight_clearance_void PRIVATE topopt)
  target_compile_definitions(test_selfweight_clearance_void PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TOPOPT_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME selfweight_clearance_void COMMAND test_selfweight_clearance_void)

  add_executable(test_mesh_job tests/validation/test_mesh_job.cpp)
  target_link_libraries(test_mesh_job PRIVATE topopt)
  target_compile_definitions(test_mesh_job PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    SEGMENT_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME mesh_job COMMAND test_mesh_job)

  # 3MF IMPORT enabled and proven end to end (handoff 2026-07-24-3mf-enable).
  # The 3MF writer/reader round-trip (export_3mf) and 3MF *output* from a STEP
  # part (cli_demo) were exercised; the IMPORT half — a real .3mf part read,
  # segmented, and optimized — never was, and nothing proved an STL and a 3MF of
  # the same part agree. This test does both on the committed 3MF encoding of the
  # plate_bore part (tests/fixtures/mesh/plate_bore.3mf): STL-vs-3MF import
  # equivalence (identical segmentation + identical solid/tag voxel sets at every
  # solve resolution; coordinates within the 3MF text precision) and a 3MF run_job
  # that is byte-identical to the STL run (identical grid -> identical everything
  # downstream). It reads a real 3MF package, so it is additionally lib3mf-gated
  # inside this OCCT+Eigen block; CI has all three (DEPS=ON), so it always runs.
  if(lib3mf_FOUND)
    add_executable(test_3mf_import tests/validation/test_3mf_import.cpp)
    target_link_libraries(test_3mf_import PRIVATE topopt)
    target_compile_definitions(test_3mf_import PRIVATE
      MESH_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/mesh"
      MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
      SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
      CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME threemf_import COMMAND test_3mf_import)
  endif()
endif()

add_executable(lslt_probe EXCLUDE_FROM_ALL tests/tools/lslt_probe.cpp)
target_link_libraries(lslt_probe PRIVATE topopt)

# ══ THE FLEXIBLE STAGE — SQUISH MATHS (task 2026-09-28-flexible-squish-maths, C1) ══
# docs/design/flexibles/02-squish-model.md. Pure data + geometry over the base
# library's own types (StepModel, VoxelGrid, face regions, clearances): no Eigen, no
# OCCT, no lib3mf. It is in the ALWAYS-BUILT library on purpose — the app (A1) calls
# these functions through the bridge on every slice, including the OCCT-free iOS
# ones, and DECISIONS 2026-09-27 item 4 says the app never re-implements them.
target_sources(topopt PRIVATE
  src/flexible/json.cpp
  src/flexible/data.cpp
  src/flexible/squish.cpp
  src/flexible/curve.cpp
  src/flexible/faces.cpp
  src/flexible/field.cpp
  src/flexible/recommend.cpp
  src/flexible/job_block.cpp
  src/flexible/run.cpp)

set(TOPOPT_FLEXIBLE_MATERIALS_JSON
  "${CMAKE_CURRENT_SOURCE_DIR}/src/materials/flexible_materials.json")
foreach(_flex_test data squish curve faces field recommend job run press)
  add_executable(test_flexible_${_flex_test} tests/unit/test_flexible_${_flex_test}.cpp)
  target_link_libraries(test_flexible_${_flex_test} PRIVATE topopt)
  target_compile_definitions(test_flexible_${_flex_test} PRIVATE
    FLEXIBLE_MATERIALS_JSON_PATH="${TOPOPT_FLEXIBLE_MATERIALS_JSON}"
    FLEXIBLE_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME flexible_${_flex_test} COMMAND test_flexible_${_flex_test})
endforeach()
if(TARGET topopt_cli)
  # run_job / analyze_job / lattice_variant_job / preflight_job exist in this
  # configuration: test that each refuses a job carrying a flexible block.
  target_compile_definitions(test_flexible_run PRIVATE TOPOPT_FLEXIBLE_TEST_RUNNERS)
  # `topopt-cli flexible` reads the live catalogue by default; --flexible-materials
  # overrides it.
  target_compile_definitions(topopt_cli PRIVATE
    TOPOPT_CLI_DEFAULT_FLEXIBLE_MATERIALS="${TOPOPT_FLEXIBLE_MATERIALS_JSON}")
endif()
# Evidence: core's lookup against Iacob 2024 Table 2, as a Markdown table.
add_executable(flexible_spot_table EXCLUDE_FROM_ALL tests/tools/flexible_spot_table.cpp)
target_link_libraries(flexible_spot_table PRIVATE topopt)
# `ctest -R cli` runs 13 tests (the cli_* tests, and lattice_clip_shell, krylov_recycling and owner_clip, whose names
# hold "cli"); a build of only topopt_cli leaves 10 of them "Not Run". `cmake --build <dir> --target cli_suite` builds
# every program they run (each only when this configuration has it).
set(_cli_suite_programs)
foreach(_t topopt_cli test_lattice_clip_shell test_recycle test_cli test_organic_dead_parity test_empty_post_beam_mask
           test_slot_origin test_region_ownership test_plan_is_the_design test_owner_clip test_outline_clip
           test_run_info_fingerprint)
  if(TARGET ${_t})
    list(APPEND _cli_suite_programs ${_t})
  endif()
endforeach()
add_custom_target(cli_suite DEPENDS ${_cli_suite_programs})

# TO rebuild repo tests (docs/design/to-rebuild/04-tests.md).
include(tests/to_rebuild_tests.cmake)
