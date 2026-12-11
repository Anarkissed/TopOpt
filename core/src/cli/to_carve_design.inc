// THE PICK AS A design.bin VARIANT (stage 7 step 14; the Lattice hand-over, part 1). Included in run_job.cpp after
// to_carve.inc and before to_carve_finish.inc, whose finish calls it once the finished shape's coarse fill is made.
//
// WHAT IT WRITES. One design.bin (design_store.hpp, format v1, today's writer, unchanged) beside the finish's
// carve.json, holding ONE variant: the FINISHED FILE as shipped (finished.stl: his drawn parts welded in, his Keep
// clears cut) on the grid the carve SOLVED on (the design box's expanded grid when there is one), each cube's SHARE
// inside the file (4 x 4 x 4 sample points a cube, each inside or out by voxelize_onto_grid's +Z winding rule), so
// the lattice's skin follows the file's surface and not the cubes' steps. One exception: a cube tagged as an
// anchor or a load whose CENTRE the file holds is held full (1), as the run holds its kept cubes and as the
// finish's file check counts a kept cube "held"; without it a load cube half-cut by a drawn face reads under 0.5
// and the load path reads broken on a pick that passes. Not finished.fill.f64: that is the smoothed shape BEFORE
// his drawn parts are welded back, and it lost load and anchor cubes the file holds (the motor mount at 0.5: load
// cubes 2,269 of 2,276 in the fill against 2,276 in the file), so its check read "not accepted". `lattice_variant_job` reads it with
// no change to the lattice code, so a Topology Optimization or Generative Design pick can be latticed like an old
// run's rung.
//
// WHY THE FIELD GETS ITS OWN CHECK HERE. `lattice_variant_job` refuses a stored design whose RECORDED solid margin it
// cannot reproduce (margin_reproduces, run_job.cpp). The finish's own check reads the FILE (analyze_job on
// finished.stl, re-voxelised), which is a different object from the coarse fill: its margin would never reproduce.
// So the fill is certified here exactly as `lattice_variant_job`'s `certify_stored` certifies a stored design: the
// same analyze_fixed_design call, argument for argument (cert grid, SimpParams with penalty 3, the remapped loads of
// design_domain_loads, load_path_connected at 0.5, knockdown_spec_for, the part grid's solid count, the resolved
// build direction, the orientation report, "inferred", no auto-apply), and the same scenario rule (certify_scenarios
// over sized_scenarios, its governing case). Its numbers are what design.bin records. If the lattice side's call
// ever changes and this one does not, the lattice job REFUSES the stored design (it never certifies a different
// object), so a drift shows up as a refusal, never as a wrong lattice.
//
// THE NUMBERS. requested_volume_fraction = the picked step's own target (carve.json "target"), achieved = the
// check's printed fraction (printed cubes over the part's solid cubes, minimize_plastic's definition), iterations =
// the picked step's rounds, accepted = the check's own gate. The build direction is the one resolved from the job
// (the carve never picks an orientation itself), not auto-applied, and the file is not baked (the finish writes the
// model frame).
//
// After writing, the file is read back and compared field by field and byte by byte (the density), so a container
// that would not read back is never left behind as if it were good.
//
// AUTO DENSITY ON A PICK (his pick "a", the reviewer's 12-10 ruling): beside design.bin go fields.bin (and
// scenario_fields.bin when the job has load scenarios), today's writers, holding THIS check's own fields: the von
// Mises field the Lattice page's Auto density grades from, of the exact design design.bin holds, on the grid its
// header names. The dev door `topopt-cli carve-design-check <job> --design <design.bin> --out DIR`
// (carve_design_check_job, carve_design.hpp) makes a FRESH check of a stored design.bin (read back, then the same
// check) and writes its fields.bin, so the two can be compared.

namespace {

// THE CHECK of a fill on the solved grid, exactly as lattice_variant_job's certify_stored makes it (see above).
struct CarveFillCheck {
  FixedDesignAnalysis a;
  std::vector<ScenarioFields> scenario_fields;  // every scenario's own fields (none without scenarios)
  Vec3 build_dir{0.0, 0.0, 1.0};
  bool load_path_ok = false;          // the fill joins every load to an anchor at 0.5 (load_path_connected)
  double margin_stop = 0.0;           // the gate's mark
  long long anchors = 0, anchors_in = 0, loads = 0, loads_in = 0;  // tagged cubes, and those the fill holds (> 0.5)
};

CarveFillCheck carve_check_fill(const JobSetup& setup, const SolvedDesignDomain& domain, const Material& material,
                                const std::vector<double>& fill) {
  CarveFillCheck c;
  const VoxelGrid& G = domain.grid;
  const MinimizePlasticOptions& options = setup.options;
  SimpParams params;
  params.youngs_modulus = material.youngs_modulus_mpa;
  params.poisson = material.poisson;
  params.penalty = 3.0;
  c.build_dir = resolve_build_direction(options);
  const std::vector<NodalLoad> loads = design_domain_loads(domain, options, material.density_g_cm3);
  c.load_path_ok = load_path_connected(G, fill, 0.5);
  c.margin_stop = options.margin_stop;
  for (std::size_t v = 0; v < fill.size(); ++v) {
    if (G.tags[v] == VoxelTag::Fixture) ++c.anchors, c.anchors_in += fill[v] > 0.5;
    if (G.tags[v] == VoxelTag::Load) ++c.loads, c.loads_in += fill[v] > 0.5;
  }
  const KnockdownSpec knockdown = knockdown_spec_for(options);
  const double part_solid = static_cast<double>(setup.grid.solid_count());
  const Vec3 build_dir = c.build_dir;
  const bool load_path_ok = c.load_path_ok;
  auto certify = [&](const std::vector<DirichletBC>& b, const std::vector<NodalLoad>& l) {
    return analyze_fixed_design(G, params, fill, b, l, material, build_dir, options.simp.cg_tolerance,
                                options.simp.cg_max_iterations, options.simp.solver, options.margin_stop, knockdown,
                                load_path_ok, part_solid, /*lattice=*/nullptr, options.build_orientation_report,
                                resolve_build_direction_is_inferred(options),
                                /*auto_apply_build_orientation=*/false);
  };
  if (domain.scenarios.empty()) {
    c.a = certify(domain.bcs, loads);
  } else {
    ScenarioCertification sc = certify_scenarios(
        G, sized_scenarios(domain.scenarios, material.youngs_modulus_mpa, G.spacing), certify, /*keep_fields=*/true);
    c.a = std::move(sc.governing);
    c.scenario_fields = std::move(sc.fields);
  }
  return c;
}

// The check's fields as one variant: fields.bin (accepted_only false, as the analyze and lattice routes write it:
// the field describes the design either way) and scenario_fields.bin when there are scenarios. Returns the files
// written; throws FieldsError as the writers do.
std::vector<std::string> carve_write_check_fields(const std::string& dir, CarveFillCheck& c, const VoxelGrid& G,
                                                  double requested) {
  std::vector<std::string> files;
  MinimizePlasticVariant fv;
  fv.requested_volume_fraction = requested;
  fv.accepted = c.a.accepted;
  fv.von_mises_field = c.a.von_mises_field;
  fv.stress_tensor_field = c.a.stress_tensor_field;
  fv.displacement_field = c.a.displacement_field;
  fv.mass_grams = c.a.mass_grams;
  fv.support_volume_voxels = c.a.support_volume_voxels;
  fv.scenario_fields = c.scenario_fields;
  const std::vector<const MinimizePlasticVariant*> one{&fv};
  write_fields_file(join_path(dir, "fields.bin"), one, G, /*accepted_only=*/false);
  files.push_back("fields.bin");
  if (!fv.scenario_fields.empty() && write_scenario_fields_file(join_path(dir, "scenario_fields.bin"), one, G) > 0)
    files.push_back("scenario_fields.bin");
  return files;
}

struct CarveDesignWrite {
  bool written = false;
  std::string refused;              // why no design.bin was written (empty: written)
  std::uint64_t fingerprint = 0;
  double margin = 0.0, margin_effective = 0.0, achieved = 0.0, requested = 0.0, peak_mpa = 0.0;
  bool accepted = false;
  bool load_path_ok = false;
  double margin_stop = 0.0;
  long long anchors = 0, anchors_in = 0, loads = 0, loads_in = 0;
  std::vector<std::string> fields_files;  // fields.bin (+ scenario_fields.bin), this check's own
  long long tagged_held_full = 0;          // anchor / load cubes the file holds by their centre, raised to full
  double seconds = 0.0;
};

CarveDesignWrite carve_write_design(const std::string& dir, const JobSetup& setup, const SolvedDesignDomain& domain,
                                    const Material& material, const TriangleMesh& file, bool file_clean,
                                    double requested, int iterations) {
  const auto t0 = std::chrono::steady_clock::now();
  const std::string path = join_path(dir, "design.bin");
  CarveDesignWrite w;
  w.requested = requested;
  const VoxelGrid& G = domain.grid;
  if (!file_clean) {
    w.refused = "the finished file is not one clean solid, so it has no inside to store";
    return w;
  }
  // the finished file on the solved grid: each cube's share inside (4^3 samples), its tagged cubes held full
  std::vector<double> fill(G.voxel_count(), 0.0);
  try {
    constexpr int kSub = 4;
    VoxelGrid fine_ref;
    fine_ref.nx = G.nx * kSub, fine_ref.ny = G.ny * kSub, fine_ref.nz = G.nz * kSub;
    fine_ref.spacing = G.spacing / kSub;
    fine_ref.origin = G.origin;
    fine_ref.tags.assign(static_cast<std::size_t>(fine_ref.nx) * fine_ref.ny * fine_ref.nz, VoxelTag::Empty);
    const VoxelGrid sub = voxelize_onto_grid(file, fine_ref);
    const double each = 1.0 / (kSub * kSub * kSub);
    for (int k = 0; k < sub.nz; ++k)
      for (int j = 0; j < sub.ny; ++j)
        for (int i = 0; i < sub.nx; ++i)
          if (sub.solid(i, j, k)) fill[G.index(i / kSub, j / kSub, k / kSub)] += each;
    const VoxelGrid centre = voxelize_onto_grid(file, G);
    for (int k = 0; k < G.nz; ++k)
      for (int j = 0; j < G.ny; ++j)
        for (int i = 0; i < G.nx; ++i) {
          const std::size_t v = G.index(i, j, k);
          if ((G.tags[v] == VoxelTag::Fixture || G.tags[v] == VoxelTag::Load) && centre.solid(i, j, k)) {
            if (fill[v] < 1.0) ++w.tagged_held_full;
            fill[v] = 1.0;
          }
        }
  } catch (const std::exception& e) {
    w.refused = std::string("the finished file could not be put on the solved grid: ") + e.what();
    return w;
  }
  CarveFillCheck c = carve_check_fill(setup, domain, material, fill);
  const FixedDesignAnalysis& a = c.a;
  w.load_path_ok = c.load_path_ok;
  w.margin_stop = c.margin_stop;
  w.anchors = c.anchors, w.anchors_in = c.anchors_in, w.loads = c.loads, w.loads_in = c.loads_in;
  if (a.non_convergent) {
    w.refused = "the check's solve of the finished fill did not converge (iteration " +
                std::to_string(a.non_convergent_iteration) + ", residual " + json_num(a.non_convergent_residual) + ")";
    w.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return w;
  }
  // ── the variant, written by today's writer ──
  MinimizePlasticVariant v;
  v.requested_volume_fraction = requested;
  v.optimization.physical_density = fill;
  v.optimization.volume_fraction = a.printed_fraction;
  v.optimization.iterations = iterations;
  v.report.margin = a.margin;
  v.report.margin_effective = a.margin_effective;
  v.report.max_stress_mpa = a.max_von_mises;
  v.accepted = a.accepted;
  v.applied_build_dir = c.build_dir;
  v.build_direction_auto_applied = false;
  v.export_baked = false;
  try {
    write_design_file(path, std::vector<const MinimizePlasticVariant*>{&v}, G);
    // ── read back: every field, the density byte for byte ──
    const DesignStore back = read_design_file(path);
    const bool same =
        back.nx == G.nx && back.ny == G.ny && back.nz == G.nz && back.spacing == G.spacing &&
        back.origin.x == G.origin.x && back.origin.y == G.origin.y && back.origin.z == G.origin.z &&
        back.variants.size() == 1 && back.variants[0].density.size() == fill.size() &&
        std::memcmp(back.variants[0].density.data(), fill.data(), fill.size() * sizeof(double)) == 0 &&
        back.variants[0].margin_worst_case == a.margin.worst_case &&
        back.variants[0].requested_volume_fraction == requested &&
        back.variants[0].achieved_volume_fraction == a.printed_fraction;
    if (!same) {
      std::error_code ec;
      std::filesystem::remove(path, ec);
      w.refused = "design.bin did not read back as written (removed)";
    } else {
      w.written = true;
      w.fingerprint = back.variants[0].fingerprint;
      // Auto density's field (his pick "a"): this check's own, beside the design it describes
      w.fields_files = carve_write_check_fields(dir, c, G, requested);
    }
  } catch (const std::exception& e) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
    w.written = false;
    w.refused = std::string("design.bin / fields.bin: ") + e.what();
  }
  w.margin = a.margin.worst_case;
  w.margin_effective = a.margin_effective;
  w.achieved = a.printed_fraction;
  w.peak_mpa = a.max_von_mises;
  w.accepted = a.accepted;
  w.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  return w;
}

}  // namespace

// THE DEV DOOR (carve_design.hpp): a FRESH check of a stored pick's design.bin. The job's own setup and solved grid
// are rebuilt as the finish builds them; the stored design must index to that grid exactly; the check is
// carve_check_fill's; its fields go to out_dir as the finish writes them.
CarveDesignCheckResult carve_design_check_job(const JobDescription& job, const std::string& job_dir,
                                              const MaterialLibrary& materials, const std::string& design_path,
                                              const std::string& out_dir) {
  const auto t0 = std::chrono::steady_clock::now();
  if (materials.find(job.material) == materials.end())
    throw JobError("material \"" + job.material + "\" is not in the material library");
  DesignStore store;
  try {
    store = read_design_file(design_path);
  } catch (const std::exception& e) {
    throw JobError(std::string("carve design check: cannot read \"") + design_path + "\": " + e.what());
  }
  if (store.variants.size() != 1)
    throw JobError("carve design check: \"" + design_path + "\" holds " + std::to_string(store.variants.size()) +
                   " designs; a pick's holds one");
  const bool model_is_mesh = part_format_for_path(job.model) != PartFormat::Step;
  StepModel model;
  try {
    model = import_part_file_resolved(join_path(job_dir, job.model));
  } catch (const PartError& e) {
    throw JobError(std::string("cannot import model \"") + job.model + "\": " + e.what());
  }
  JobSetup setup = build_job_setup(job, model, model_is_mesh, materials);
  const SolvedDesignDomain domain = resolve_design_domain(setup.grid, setup.bcs, setup.options);
  const VoxelGrid& G = domain.grid;
  if (store.nx != G.nx || store.ny != G.ny || store.nz != G.nz || store.spacing != G.spacing ||
      store.origin.x != G.origin.x || store.origin.y != G.origin.y || store.origin.z != G.origin.z)
    throw JobError("carve design check: the stored design's grid is not this job's solved grid");
  const StoredDesign& sd = store.variants[0];
  CarveFillCheck c = carve_check_fill(setup, domain, materials.at(job.material), sd.density);
  if (c.a.non_convergent) throw JobError("carve design check: the check's solve did not converge");
  std::error_code ec;
  std::filesystem::create_directories(out_dir, ec);
  CarveDesignCheckResult r;
  r.files = carve_write_check_fields(out_dir, c, G, sd.requested_volume_fraction);
  r.fingerprint = sd.fingerprint;
  r.recorded_margin_worst_case = sd.margin_worst_case;
  r.margin_worst_case = c.a.margin.worst_case;
  r.margin_effective = c.a.margin_effective;
  r.accepted = c.a.accepted;
  r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("DESIGN-CHECK design %s fingerprint %llu recorded %.9g checked %.9g (gated %.6g, %s) files %zu seconds %.1f\n",
              design_path.c_str(), static_cast<unsigned long long>(r.fingerprint), r.recorded_margin_worst_case,
              r.margin_worst_case, r.margin_effective, r.accepted ? "accepted" : "not accepted", r.files.size(),
              r.seconds);
  return r;
}
