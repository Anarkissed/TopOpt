#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "topopt/job.hpp"
#include "topopt/materials.hpp"

namespace topopt {

// THE PICK AS A design.bin VARIANT (stage 7 step 14; run_job.cpp's to_carve_design.inc). A carve finish writes,
// beside its carve.json, design.bin (one variant: the finished shape's coarse fill on the solved grid, with its own
// check's numbers, so `lattice_variant` reproduces them) and fields.bin (+ scenario_fields.bin with load
// scenarios): that same check's fields, the von Mises field Auto density grades from.
//
// carve_design_check_job: a FRESH check of a stored pick's design.bin (the dev door `topopt-cli
// carve-design-check <job.json> --design <design.bin> --out DIR`). The job's setup and solved grid are rebuilt as
// the finish builds them (the stored design must index to that grid exactly), the stored density gets the same
// check, and its fields.bin (+ scenario_fields.bin) go to out_dir. Throws JobError when it cannot.
struct CarveDesignCheckResult {
  std::vector<std::string> files;          // written into out_dir
  std::uint64_t fingerprint = 0;           // the stored design's
  double recorded_margin_worst_case = 0.0; // as design.bin recorded it
  double margin_worst_case = 0.0;          // as this check reads it
  double margin_effective = 0.0;
  bool accepted = false;
  double seconds = 0.0;
};
CarveDesignCheckResult carve_design_check_job(const JobDescription& job, const std::string& job_dir,
                                              const MaterialLibrary& materials, const std::string& design_path,
                                              const std::string& out_dir);

}  // namespace topopt
