# TO rebuild: the repo tests of docs/design/to-rebuild/04-tests.md, kept in this
# one file so the rebuild adds a single line to core/CMakeLists.txt.

# Test A: the exported surface of known shapes against the true shape. Measures
# only until stage 3 (today's export misses the 0.05 mm rule by design of the
# test); stage 3 adds --gate.
add_executable(test_to_surface_known_shapes tests/unit/test_to_surface_known_shapes.cpp)
target_link_libraries(test_to_surface_known_shapes PRIVATE topopt)
add_test(NAME to_surface_known_shapes COMMAND test_to_surface_known_shapes --gate)

# Stage 1, face loads: a loaded node with no material in a re-checked file
# (load_void_nodes.hpp). Pure C++/std, under a second.
add_executable(test_to_load_void_nodes tests/unit/test_to_load_void_nodes.cpp)
target_link_libraries(test_to_load_void_nodes PRIVATE topopt)
add_test(NAME to_load_void_nodes COMMAND test_to_load_void_nodes)

# Test E (first half): the strength number against a textbook stress, a plate
# with a hole pulled at an angle to the grid, at four resolutions. Drives
# analyze.cpp, so it is gated on Eigen like test_analyze_fixed_design. Measures
# only until stage 2, which adds --gate.
if(Eigen3_FOUND)
  add_executable(test_to_strength_known_stress tests/unit/test_to_strength_known_stress.cpp)
  target_link_libraries(test_to_strength_known_stress PRIVATE topopt)
  add_test(NAME to_strength_known_stress COMMAND test_to_strength_known_stress)
  # Second half: a thick ring with pressure on its curved inner face, put on by
  # stage 1's drawn-face loader. Measures only until stage 2.
  add_executable(test_to_strength_known_ring tests/unit/test_to_strength_known_ring.cpp)
  target_link_libraries(test_to_strength_known_ring PRIVATE topopt)
  add_test(NAME to_strength_known_ring COMMAND test_to_strength_known_ring)
  # One judge, evidence (a): textbook shapes through the file's fills against the certificate.
  add_executable(test_to_recheck_fill tests/unit/test_to_recheck_fill.cpp)
  target_link_libraries(test_to_recheck_fill PRIVATE topopt)
  # Long (about 20 minutes): every row at k = 1 to 16, gated at k = 8.  ctest -C Long -R to_recheck_fill
  add_test(NAME to_recheck_fill CONFIGURATIONS Long COMMAND test_to_recheck_fill --gate)
  set_tests_properties(to_recheck_fill PROPERTIES TIMEOUT 7200)
  # The thin-member rule: a beam in bending at 0.5, 1, 2 and 4 x the reading size.
  add_executable(test_to_strength_thin_member tests/unit/test_to_strength_thin_member.cpp)
  target_link_libraries(test_to_strength_thin_member PRIVATE topopt)
  add_test(NAME to_strength_thin_member COMMAND test_to_strength_thin_member)
  # One judge: the stiffness law on cut voxels, on a thin bending member (measure only).
  add_executable(test_to_strength_cut_skin tests/unit/test_to_strength_cut_skin.cpp)
  target_link_libraries(test_to_strength_cut_skin PRIVATE topopt)
  add_test(NAME to_strength_cut_skin COMMAND test_to_strength_cut_skin)
  # The across-layer reading over a size, against Kirsch's tension along the pull.
  add_executable(test_to_strength_across_layers tests/unit/test_to_strength_across_layers.cpp)
  target_link_libraries(test_to_strength_across_layers PRIVATE topopt)
  add_test(NAME to_strength_across_layers COMMAND test_to_strength_across_layers)
  # The third shape (the reviewer's ruling 2026-11-26): an elliptical hole, a / b = 2,
  # Inglis peak 5 x. Judges "E x fill^2 at one voxel" on a shape it was not found on.
  add_executable(test_to_strength_known_ellipse tests/unit/test_to_strength_known_ellipse.cpp)
  target_link_libraries(test_to_strength_known_ellipse PRIVATE topopt)
  add_test(NAME to_strength_known_ellipse COMMAND test_to_strength_known_ellipse)
  # Stage 7 step 8 fix (2): the check's solve again without its hinges (hinge_retry.hpp), through the real solve.
  add_executable(test_to_hinge_retry tests/unit/test_to_hinge_retry.cpp)
  target_link_libraries(test_to_hinge_retry PRIVATE topopt)
  add_test(NAME to_hinge_retry COMMAND test_to_hinge_retry)
endif()

# Stage 2: printed grams at the user's walls and infill (ledger M-07).
if(Eigen3_FOUND)
  add_executable(test_to_printed_mass tests/unit/test_to_printed_mass.cpp)
  target_link_libraries(test_to_printed_mass PRIVATE topopt)
  add_test(NAME to_printed_mass COMMAND test_to_printed_mass)
endif()

# Stage 2, "one judge": how full of a file each voxel is (file_fill.hpp; not wired yet).
add_executable(test_to_file_fill tests/unit/test_to_file_fill.cpp)
target_link_libraries(test_to_file_fill PRIVATE topopt)
add_test(NAME to_file_fill COMMAND test_to_file_fill)

# Too small for the nozzle, and the automatic resolution (part_scale.hpp).
add_executable(test_to_part_scale tests/unit/test_to_part_scale.cpp)
target_link_libraries(test_to_part_scale PRIVATE topopt)
add_test(NAME to_part_scale COMMAND test_to_part_scale)

# Tests C and D: the area a load really lands on, and protection depth in mm.
# traction_loads lives in assembly.cpp (Eigen). Measures only until stage 1, which
# adds --gate.
if(Eigen3_FOUND)
  add_executable(test_to_true_loads tests/unit/test_to_true_loads.cpp)
  target_link_libraries(test_to_true_loads PRIVATE topopt)
  add_test(NAME to_true_loads COMMAND test_to_true_loads)
endif()

# Stage 5 (faster solves): the solver driven the way the Flexible bridge drives it
# (one thread, latch reset, multigrid then Jacobi-only, warm next step) on a soft
# graded field like the M2 stand's. Green before and after every solver change.
add_executable(test_to_solver_bridge_way tests/unit/test_to_solver_bridge_way.cpp)
target_link_libraries(test_to_solver_bridge_way PRIVATE topopt)
add_test(NAME to_solver_bridge_way COMMAND test_to_solver_bridge_way)

# Stage 5, B-05: the stable smoothers (per-level Jacobi and 4th-kind Chebyshev,
# three settings each; Chebyshev degree 2 the default since the close-out):
# converge on multigrid without the l1 retry, match a tight reference, identical
# bytes on a repeat, the default is cheb:2 byte for byte.
add_executable(test_to_solver_smoother tests/unit/test_to_solver_smoother.cpp)
target_link_libraries(test_to_solver_smoother PRIVATE topopt)
target_include_directories(test_to_solver_smoother PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME to_solver_smoother COMMAND test_to_solver_smoother)
add_executable(test_to_solver_switch tests/unit/test_to_solver_switch.cpp)
target_link_libraries(test_to_solver_switch PRIVATE topopt)
target_include_directories(test_to_solver_switch PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME to_solver_switch COMMAND test_to_solver_switch)
# Test K: the same job twice in one process, an unrelated solve between, same
# bytes. Runs the demo fixture through run_job, so it needs what test_cli needs.
# First result on record 2026-11-25 (same shape both times; only 3MF ids and
# wall-clock times differed, which the test blanks), so it runs as a gate.
# It takes over an hour while the demo part's solves fall back to the slow
# solver (handed to stage 5), so a plain ctest skips it. Run it with:
#   ctest -C Long -R to_same_job_twice
if(TARGET test_cli)
  add_executable(test_to_same_job_twice tests/validation/test_to_same_job_twice.cpp)
  target_link_libraries(test_to_same_job_twice PRIVATE topopt)
  target_compile_definitions(test_to_same_job_twice PRIVATE
    DEMO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/demo"
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    CLI_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME to_same_job_twice CONFIGURATIONS Long
           COMMAND test_to_same_job_twice --gate)
  set_tests_properties(to_same_job_twice PROPERTIES TIMEOUT 14400)
endif()

# Stage 1 against the LATTICE strength check (reviewer's ruling; LatticeReview's
# three made jobs): the stage switch off and on. Holds one rule, that the switch
# does not move the laid lattice; prints the rest for the stage report. Slow, so
# a plain ctest skips it:  ctest -C Long -R to_stage1_lattice_check
if(TARGET test_lattice_strength)
  add_executable(test_to_stage1_lattice_check tests/validation/test_to_stage1_lattice_check.cpp)
  target_link_libraries(test_to_stage1_lattice_check PRIVATE topopt)
  target_compile_definitions(test_to_stage1_lattice_check PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME to_stage1_lattice_check CONFIGURATIONS Long COMMAND test_to_stage1_lattice_check)
  set_tests_properties(to_stage1_lattice_check PROPERTIES TIMEOUT 7200)
endif()

# Stage 5, E-01: one SolverSettings value and a SolverRunState passed into a solve; the
# old entry points byte-identical; runs isolated (test K).
add_executable(test_to_solver_settings tests/unit/test_to_solver_settings.cpp)
target_link_libraries(test_to_solver_settings PRIVATE topopt)
add_test(NAME to_solver_settings COMMAND test_to_solver_settings)
add_executable(test_to_solver_run_state tests/unit/test_to_solver_run_state.cpp)
target_link_libraries(test_to_solver_run_state PRIVATE topopt)
add_test(NAME to_solver_run_state COMMAND test_to_solver_run_state)
# Stage 7 step 10b: the coarse map kept between solves (MgMapKeeper), test K's stated exception: only the
# keeper's own scope sees it; a fresh map is today's solve byte for byte; a kept one within the tolerance.
add_executable(test_to_solver_map_keep tests/unit/test_to_solver_map_keep.cpp)
target_link_libraries(test_to_solver_map_keep PRIVATE topopt)
target_include_directories(test_to_solver_map_keep PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME to_solver_map_keep COMMAND test_to_solver_map_keep)
# Stage 5, S-05: the sensitivity loop on all cores; identical bytes at 1/3/6 threads.
add_executable(test_to_solve_threads tests/unit/test_to_solve_threads.cpp)
target_link_libraries(test_to_solve_threads PRIVATE topopt)
add_test(NAME to_solve_threads COMMAND test_to_solve_threads)
# Stage 5, B-06: the element product in the reduced system; identical bytes to the
# full-length product at 1/3/6 threads.
add_executable(test_to_solver_reduced_apply tests/unit/test_to_solver_reduced_apply.cpp)
target_link_libraries(test_to_solver_reduced_apply PRIVATE topopt)
target_include_directories(test_to_solver_reduced_apply PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME to_solver_reduced_apply COMMAND test_to_solver_reduced_apply)
# Stage 5, THE CONNECTION RULE, support-only form (the reviewer's ruling 2026-11-26): a piece is held
# only through a support; a loose piece's registered weight leaves with it; an applied load on a
# loose piece refuses the solve at once (FeaLoadUnheld); outside the scope, today's bytes.
add_executable(test_to_solver_connection_rule tests/unit/test_to_solver_connection_rule.cpp)
target_link_libraries(test_to_solver_connection_rule PRIVATE topopt)
target_include_directories(test_to_solver_connection_rule PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME to_solver_connection_rule COMMAND test_to_solver_connection_rule)
# Stage 5: the stage-5 smoother on made-up shapes beyond his parts (block, hole, thin bracket, dilute
# design, a loaded piece cut loose): multigrid, no l1 retry, within a cycle budget; the cut-off load refused.
add_executable(test_to_solver_shapes tests/unit/test_to_solver_shapes.cpp)
target_link_libraries(test_to_solver_shapes PRIVATE topopt)
target_include_directories(test_to_solver_shapes PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME to_solver_shapes COMMAND test_to_solver_shapes)

# TO stage 5, section 7: the failure notice (catalogue, reasons, block, note, report, solver places).
add_executable(test_to_failure_notice tests/unit/test_to_failure_notice.cpp)
target_link_libraries(test_to_failure_notice PRIVATE topopt)
target_include_directories(test_to_failure_notice PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME to_failure_notice COMMAND test_to_failure_notice)

# Release 28: a load at a point, shared by geometry (force by area, moment by area x distance):
# sums exact, the point at the centroid = today's loads bit for bit, a collinear patch refused.
add_executable(test_to_load_point tests/unit/test_to_load_point.cpp)
target_link_libraries(test_to_load_point PRIVATE topopt)
add_test(NAME to_load_point COMMAND test_to_load_point)

# Stage 1, M6 (LatticeReview for TOReview): on the strength grid, the protected skin against the lattice cubes, the
# switch off and `face` (jobs A and B as test_to_stage1_lattice_check makes them). Prints the counts, pins nothing.
#   ctest -C Long -R to_stage1_lattice_masks
if(TARGET test_lattice_strength)
  add_executable(test_to_stage1_lattice_masks tests/validation/test_to_stage1_lattice_masks.cpp)
  target_link_libraries(test_to_stage1_lattice_masks PRIVATE topopt)
  target_compile_definitions(test_to_stage1_lattice_masks PRIVATE
    MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
    SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json"
    TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME to_stage1_lattice_masks CONFIGURATIONS Long COMMAND test_to_stage1_lattice_masks)
  set_tests_properties(to_stage1_lattice_masks PROPERTIES TIMEOUT 7200)
endif()

# Tests B, F and J (stage 3): drawn faces exact after export, ripple at 1 to 10 mm,
# and one clean solid, on the export meshed from the optimiser's function. The
# drawn parts are built with Manifold and the export cuts with it.
if(manifold_FOUND)
  add_executable(test_to_surface_export tests/unit/test_to_surface_export.cpp)
  target_link_libraries(test_to_surface_export PRIVATE topopt manifold::manifold)
  add_test(NAME to_surface_export COMMAND test_to_surface_export --gate)
endif()

# A tool, not a test: writes the made sample part (an L-bracket with a filled
# corner) and its job, for the measurements his own parts cannot give.
add_executable(to_sample_part tests/tools/to_sample_part.cpp)
target_link_libraries(to_sample_part PRIVATE topopt)

# Graded voxels, side piece: the two-way global-local loop AROUND the unchanged solver (a fine box
# re-solved inside a coarse model, Aitken-accelerated) against a whole fine solve. Measure only.
#   ctest -C Long -R to_zoom_two_way
add_executable(test_to_zoom_two_way tests/unit/test_to_zoom_two_way.cpp)
target_link_libraries(test_to_zoom_two_way PRIVATE topopt)
add_test(NAME to_zoom_two_way CONFIGURATIONS Long COMMAND test_to_zoom_two_way)
set_tests_properties(to_zoom_two_way PROPERTIES TIMEOUT 1800)

# Stage 4a, a look tool: find_members on a real part's STL, written as JSON for pictures.
# Manual only (needs a part file):
#   to_member_find_part <part.stl> <voxel_mm> <max_long_side_voxels> <out.json> [max_thickness_voxels]
add_executable(to_member_find_part tests/unit/tool_member_find_part.cpp)
target_link_libraries(to_member_find_part PRIVATE topopt)

# Stage 4a: the level-set optimiser's MMA step with m constraints at once
# (plsm_mma_update_m): m = 1 the same bytes as today, textbook optima, an
# infeasible start. Header-only, seconds.
add_executable(test_to_stage4_mma tests/unit/test_to_stage4_mma.cpp)
target_link_libraries(test_to_stage4_mma PRIVATE topopt)
add_test(NAME to_stage4_mma COMMAND test_to_stage4_mma)

# Stage 4, test I (detection): sealed pockets on a made 24^3 cube, by both readers
# of the rule (plsm_void_topology and sealed_pocket_summary). Seconds.
add_executable(test_to_stage4_pocket tests/unit/test_to_stage4_pocket.cpp)
target_link_libraries(test_to_stage4_pocket PRIVATE topopt)
add_test(NAME to_stage4_pocket COMMAND test_to_stage4_pocket)

# Stage 4, load paths kept connected: load_path_check (topopt/load_path.hpp) on made
# 24 x 12 x 6 bars, plus a 128 x 128 x 64 timing print. Seconds.
add_executable(test_to_stage4_load_path tests/unit/test_to_stage4_load_path.cpp)
target_link_libraries(test_to_stage4_load_path PRIVATE topopt)
add_test(NAME to_stage4_load_path COMMAND test_to_stage4_load_path)

# Stage 4a, member finding: find_members (skeleton, thin members, their cut planes)
# and section_force_stress (topopt/member_find.hpp) on a bar, an L-bracket, a block,
# the two-member indeterminate case (found planes against hand-placed), a quarter
# ring (print only), plus a 128 x 128 x 64 timing print. Seconds.
add_executable(test_to_stage4_members tests/unit/test_to_stage4_members.cpp)
target_link_libraries(test_to_stage4_members PRIVATE topopt)
add_test(NAME to_stage4_members COMMAND test_to_stage4_members)

# Stage 4b, overhang: overhang_measure and Langelaar's layer filter
# (topopt/overhang_rule.hpp) on made 24^3 shapes against today's
# support_overhang_voxels, plus a 128 x 128 x 64 timing print. Seconds.
add_executable(test_to_stage4_overhang tests/unit/test_to_stage4_overhang.cpp)
target_link_libraries(test_to_stage4_overhang PRIVATE topopt)
add_test(NAME to_stage4_overhang COMMAND test_to_stage4_overhang)

# Stage 6a.1, test U1: the strength check's adjoint and the movement's derivative
# against central finite differences on a 12 x 6 x 4 beam, two scenarios
# (topopt/stress_constraint.hpp). Needs the graded solver, so Eigen-gated. Seconds.
if(Eigen3_FOUND)
  add_executable(test_to_stage6_stress tests/unit/test_to_stage6_stress.cpp)
  target_link_libraries(test_to_stage6_stress PRIVATE topopt)
  add_test(NAME to_stage6_stress COMMAND test_to_stage6_stress)
  # Stage 6, shapes first: recipes repeat bit for bit, holes touch only Active
  # voxels, the overlap and its gradient, "the same as shape k" at 0.9. Milliseconds.
  add_executable(test_to_stage6_shapes tests/unit/test_to_stage6_shapes.cpp)
  target_link_libraries(test_to_stage6_shapes PRIVATE topopt)
  add_test(NAME to_stage6_shapes COMMAND test_to_stage6_shapes)
  # Stage 6, continue from a finished design: the saved state round-trips bit for
  # bit and a damaged file is refused. Milliseconds.
  add_executable(test_to_stage6_state tests/unit/test_to_stage6_state.cpp)
  target_link_libraries(test_to_stage6_state PRIVATE topopt)
  add_test(NAME to_stage6_state COMMAND test_to_stage6_state)
endif()

# Stage 7 step 12, the finish on the pick: the fine grid's geometry on known shapes (a ball's mesh and distance,
# the topology of a ball, a hollow ball and a ring, hygiene, the same bytes on any thread count, the Rounded edges
# radius, a box's exact inside distance, the grid around a far kept cube). Seconds.
add_executable(test_to_fine_finish tests/unit/test_to_fine_finish.cpp)
target_link_libraries(test_to_fine_finish PRIVATE topopt)
add_test(NAME to_fine_finish COMMAND test_to_fine_finish)

# Stage 7 step 12b, the preview's grid: the grid keys' refusals, the setup refusals a finer grid can clear, the
# fallback's steps, and the move across grids (the target grid's own kept zone; a ball's volume; its own grid as it
# was). Milliseconds.
add_executable(test_to_carve_grid tests/unit/test_to_carve_grid.cpp)
target_link_libraries(test_to_carve_grid PRIVATE topopt)
add_test(NAME to_carve_grid COMMAND test_to_carve_grid)

# Stage 7 step 20: the app's frames.bin reader on hand-made files (stored and deflated). Pure C++, under a second.
add_executable(test_to_carve_frames_read tests/unit/test_to_carve_frames_read.cpp)
target_link_libraries(test_to_carve_frames_read PRIVATE topopt)
if(ZLIB_FOUND)
  target_link_libraries(test_to_carve_frames_read PRIVATE ZLIB::ZLIB)
  target_compile_definitions(test_to_carve_frames_read PRIVATE TOPOPT_HAVE_ZLIB)
endif()
add_test(NAME to_carve_frames_read COMMAND test_to_carve_frames_read)

# Carve memory, fix 1 (brief_carve_memory B1): the level set's table worked out when needed (plsm_basis.hpp
# PlsmPsiTable) gives every row, product and fit of the stored tables, byte for byte. Pure C++/std, seconds.
add_executable(test_plsm_psi_table tests/unit/test_plsm_psi_table.cpp)
target_link_libraries(test_plsm_psi_table PRIVATE topopt)
add_test(NAME plsm_psi_table COMMAND test_plsm_psi_table)

# THE RANDOM STARTS (his choice 12-13, "Go with C", then "less of an expansion"; to_carve_start.inc carve_wb): an L
# bracket made in code whose anchor and load sit on ONE kept part; Generative Design's random start still runs routes
# from the load to the anchors through the open space and pulls a taut skin over them, bitten by a seeded depth,
# joined to his part (wrapped, flat coat); seeds different, the same seed the same bytes. Through carve_job (start
# only). Seconds.
add_executable(test_carve_random_start tests/validation/test_carve_random_start.cpp)
target_link_libraries(test_carve_random_start PRIVATE topopt)
target_compile_definitions(test_carve_random_start PRIVATE
  MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
  SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
add_test(NAME carve_random_start COMMAND test_carve_random_start)

# THE SOFT FLOOR FROM THE JOB (stage 7 step 10c; the app's switch): a Topology Optimization carve_path job with
# "carve.soft_floor": true runs with it on (the record, carve.json's band, the recipe), its redo keeps the run's, off
# stays off, and a redo stating another value records, hashes and runs the run's. The L bracket made in code, grid 16,
# one step, through carve_mode_job. Seconds.
add_executable(test_carve_soft_floor_job tests/validation/test_carve_soft_floor_job.cpp)
target_link_libraries(test_carve_soft_floor_job PRIVATE topopt)
target_compile_definitions(test_carve_soft_floor_job PRIVATE
  MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
  SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
add_test(NAME carve_soft_floor_job COMMAND test_carve_soft_floor_job)

# THE FINISH'S CHECK CODE (release 30; his decision via #362 12-12): a finish whose full check gives no reading says why
# in carve.json's "check_code" (free_space, out_of_memory, check_shape_unusable, engine_fault; absent when it read),
# and still writes run.json and carve.json (the app's contract); records that cannot be written end with "Free space,
# then run again". The L bracket made in code, grid 16, a Generative Design input of one step, its finishes through
# carve_mode_job (a TEST ONLY stand-in gives each code its cause). Seconds.
add_executable(test_carve_check_code tests/validation/test_carve_check_code.cpp)
target_link_libraries(test_carve_check_code PRIVATE topopt)
target_compile_definitions(test_carve_check_code PRIVATE
  MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
  SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
add_test(NAME carve_check_code COMMAND test_carve_check_code)

# THE REDO'S CHECK CODE (release 30; the reviewer 12-13: the redo's pick gets the finish's check_code path): a redo
# whose matched frame's full check gives no reading says why in carve.json's redo "check_code" (right after its
# reason; absent when it read), decided by the finish's own function, with the finish's reason for that code, and
# still writes run.json and carve.json. The L bracket made in code, grid 16, a Topology Optimization preview of one
# step, its redos through carve_mode_job (a TEST ONLY stand-in gives each code its cause). A few minutes.
add_executable(test_carve_redo_check_code tests/validation/test_carve_redo_check_code.cpp)
target_link_libraries(test_carve_redo_check_code PRIVATE topopt)
target_compile_definitions(test_carve_redo_check_code PRIVATE
  MATERIALS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/materials/materials.json"
  SETTINGS_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/settings/rules.json")
add_test(NAME carve_redo_check_code COMMAND test_carve_redo_check_code)

# Release 30 (the engine words): a frames file that cannot be written mid-run (the file size limit set part way into a
# frame, as a disk that fills) ends with "Free space, then run again" and leaves no half-written frames.bin. The
# engine's own writer (to_carve_frames.inc). Under a second.
add_executable(test_to_carve_frames_write tests/unit/test_to_carve_frames_write.cpp)
target_link_libraries(test_to_carve_frames_write PRIVATE topopt)
if(ZLIB_FOUND)
  target_link_libraries(test_to_carve_frames_write PRIVATE ZLIB::ZLIB)
  target_compile_definitions(test_to_carve_frames_write PRIVATE TOPOPT_HAVE_ZLIB)
endif()
add_test(NAME to_carve_frames_write COMMAND test_to_carve_frames_write)
