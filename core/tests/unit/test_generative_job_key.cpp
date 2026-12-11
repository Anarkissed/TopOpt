// test_generative_job_key.cpp -- release 26 (the reviewer's ruling 2026-11-29 23:44Z):
// `loads.generative` asks one job for stage 6's Generative search. Parse only:
//   (a) with redesign "strengthen" and true: the job carries it;
//   (b) absent: false (today's job, byte for byte);
//   (c) true without redesign "strengthen": refused in plain words;
//   (d) not a boolean: refused.
#include <cstdio>
#include <string>

#include "topopt/job.hpp"

using topopt::JobDescription;
using topopt::JobError;
using topopt::parse_job;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) ++failures;
}

std::string job(const std::string& loads_extra, bool minimize_plastic = false) {
  return std::string("{\"model\": \"part.stl\", \"material\": \"PLA\", \"mode\": \"minimize_plastic\", "
                     "\"resolution\": 24, \"design_box\": {\"min\": [0, 0, 0], \"max\": [30, 10, 10]}, "
                     "\"loads\": {\"minimize_plastic\": ") +
         (minimize_plastic ? "true" : "false") + ", " + loads_extra +
         "\"build_dir\": [0, 0, 1], \"anchor_face_ids\": [0], "
         "\"groups\": [{\"face_ids\": [1], \"force\": [0, 0, -40]}]}, "
         "\"output\": {\"report\": \"report.json\", \"mesh_format\": \"stl\", \"mesh_prefix\": \"variant\"}}";
}

std::string refusal(const std::string& text) {
  try {
    (void)parse_job(text);
  } catch (const JobError& e) {
    return e.what();
  }
  return "";
}
}  // namespace

int main() {
  const JobDescription on = parse_job(job("\"redesign\": \"strengthen\", \"generative\": true, "));
  check(on.loads.generative && on.loads.redesign == "strengthen", "(a) strengthen + generative: true is carried");
  const JobDescription off = parse_job(job("\"redesign\": \"strengthen\", "));
  check(!off.loads.generative, "(b) absent: false");
  const std::string c = refusal(job("\"generative\": true, "));
  check(c.find("loads.generative") != std::string::npos && c.find("strengthen") != std::string::npos,
        "(c) generative without redesign strengthen is refused, naming both");
  const std::string d = refusal(job("\"redesign\": \"strengthen\", \"generative\": \"on\", "));
  check(d.find("must be a boolean") != std::string::npos, "(d) a non-boolean is refused");
  std::printf("generative_job_key: %d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
