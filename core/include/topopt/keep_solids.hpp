#pragma once
// The keep regions and Keep clears as exact solids (moved from run_job.cpp, TOReview
// 11-30 12:46Z), so the CLI export and the device bridge make the same ones.
#ifdef TOPOPT_HAVE_MANIFOLD
#include "manifold/manifold.h"
#include "topopt/clearance.hpp"
#include "topopt/voxel.hpp"

namespace topopt {

// A keep region as a solid, grown by `grow` mm. Its round side is a 128-gon; `cover`
// circumscribes it (the solid holds all of the true region), as a cutter must.
manifold::Manifold keep_region_solid(const KeepRegion& k, double grow, bool cover = false);

// A Keep clear primitive as a solid, grown by `grow` mm: the bolt's swept cylinder, the
// face's slab. A voxel-set or outlined region has no primitive: empty.
manifold::Manifold clearance_solid(const ClearanceGeometry& g, double grow);

}  // namespace topopt
#endif
