#pragma once

#include <array>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "topopt/failure_notice.hpp"  // FailurePlace (TO stage 5, section 7)
#include "topopt/voxel.hpp"

namespace topopt {

// Linear-elastic FEA element library (ARCHITECTURE §4: 8-node hexahedral,
// one element per cubic voxel, small deformation).
//
// M2.1 provides the isotropic element stiffness matrix. The transversely
// isotropic variant (z_knockdown on the layer-normal axis) is M4.
//
// Element geometry — a cubic voxel of edge `element_size`, corner nodes ordered
// bottom face CCW then top face CCW:
//   n0(0,0,0) n1(1,0,0) n2(1,1,0) n3(0,1,0)      (z = 0)
//   n4(0,0,1) n5(1,0,1) n6(1,1,1) n7(0,1,1)      (z = element_size)
// (unit coordinates above are scaled by element_size).
//
// DOF order — node-major interleaved:
//   (u0x,u0y,u0z, u1x,u1y,u1z, ..., u7x,u7y,u7z)  -> 24 DOFs.
//
// Strain/stress use Voigt order [xx, yy, zz, gxy, gyz, gzx] with ENGINEERING
// shear strains (gamma = 2*eps). The matrix is integrated with full 2x2x2
// Gauss quadrature, which is exact for the trilinear hexahedron.

struct Hex8Stiffness {
  static constexpr int kNodes = 8;
  static constexpr int kDof = 24;  // 3 translational DOFs per node

  // Row-major 24x24 element stiffness matrix.
  std::array<double, static_cast<std::size_t>(kDof) * kDof> k{};

  double operator()(int row, int col) const {
    return k[static_cast<std::size_t>(row) * kDof + col];
  }
};

// ── ★ THE 2-NODE SPATIAL FRAME ELEMENT (organic-lattice beam FEA) ───────────
// A lattice is a NETWORK OF STRUTS, and the honest cheap way to analyse one is to
// give every strut a beam element rather than resolving it in solid voxels. On the
// M2 stand that is 421 k DOF against 184 M for 3 voxels across a 1 mm strut — a
// factor of ~440 — with no meshing step at all, because the generator already emits
// the centrelines and radii this consumes.
//
// TIMOSHENKO, NOT EULER-BERNOULLI, AND THAT IS NOT A PREFERENCE. Euler-Bernoulli
// drops shear deformation and so OVERSTATES the stiffness of stubby members.
// Polymers 18(16):2003 (doi 10.3390/polym18162003) gives the transferable test as
// the shear-to-bending compliance ratio, shear-corrected elements being required
// once it reaches ~0.5. For a solid circular strut at nu = 0.35, kappa = 0.9 that is
//
//     chi = 2.25 * (r/L)^2      ->  shear correction needed when L/r < 2.12
//
// and it must be judged on the WORST-LOADED strut, not the median. MEASURED on the
// M2 lattice: the peak-stress strut was 0.83 mm long (L/r 1.7, chi 0.77) while the
// median strut was chi 0.086, and the 5th-percentile strut is ~0.85 mm at EVERY cell
// size because that is one integration step of the tracer. Euler-Bernoulli overstated
// the peak stress by 2.5x on both the 3 mm and 6 mm lattices. Pass shear_k <= 0 to
// get the Euler-Bernoulli element, which exists ONLY so a test can measure that gap.
//
// LOCAL AXES. x is the element axis (node 0 -> node 1); y and z are the principal
// bending axes. DOF order per node is [ux, uy, uz, rx, ry, rz], node 0 then node 1,
// so the matrix is 12x12. The caller rotates to global with its own frame; this
// returns the LOCAL matrix, exactly as hex8_stiffness returns an axis-aligned one.
//
// Throws std::invalid_argument on a non-physical length, area, inertia or modulus.
struct FrameStiffness {
  static constexpr int kNodes = 2;
  static constexpr int kDof = 12;  // 3 translational + 3 rotational per node

  // Row-major 12x12 LOCAL element stiffness matrix.
  std::array<double, static_cast<std::size_t>(kDof) * kDof> k{};

  double operator()(int row, int col) const {
    return k[static_cast<std::size_t>(row) * kDof + col];
  }
};

FrameStiffness frame2_stiffness(double youngs_modulus, double shear_modulus,
                                double area, double inertia_y, double inertia_z,
                                double torsion_j, double length,
                                double shear_k);

// The shear-to-bending compliance ratio of a SOLID CIRCULAR strut, the criterion
// above. Returns chi; compare against ~0.5. Throws on a non-physical input.
double frame_shear_bending_ratio(double youngs_modulus, double poisson,
                                 double radius, double length, double shear_k);

// ── ★ TYING A BEAM NODE INTO A SOLID ELEMENT ────────────────────────────────
// A lattice strut embedded in solid material has to transfer load into it, and the
// two element families do not share a DOF set: a hex node carries 3 translations,
// a frame node carries 3 translations AND 3 rotations. There is no rotational DOF
// on the solid side for a moment to land on.
//
// THIS IS THE PINNED TIE, the conservative choice: the beam node's TRANSLATIONS are
// slaved to the trilinear interpolation of the host element's 8 corners, and its
// ROTATIONS are left free. It therefore transfers FORCE but not MOMENT. A real strut
// embedded in plastic does carry some moment, so this under-restrains the lattice —
// more lattice deflection and more lattice stress, i.e. it errs toward a SMALLER
// margin. A moment-transferring tie (a force couple distributed over the 8 corners)
// is the higher-fidelity option and is deliberately NOT what this is.
//
// `weight` are the eight trilinear coefficients in the same corner order as
// hex8_stiffness: (x,y,z) varying fastest in x, then y, then z. They sum to 1 for
// any point, inside or out; `inside` reports whether the point actually lies within
// the element, which the caller needs because extrapolating a tie outside its host
// silently invents stiffness. Throws std::invalid_argument on a non-physical size.
struct FrameSolidTie {
  static constexpr int kNodes = 8;
  std::array<double, 8> weight{};
  bool inside = false;
};

FrameSolidTie frame_solid_tie(const Vec3& point, const Vec3& element_origin,
                              double element_size);

// Peak axial + bending stress on the surface of a solid circular frame member,
// evaluated at BOTH ends and reported as the larger. `u_local` is the element's
// 12 displacements in LOCAL axes (the caller rotates); `k` is the matrix
// frame2_stiffness returned for this member.
//
// ★ FROM END FORCES, f = k u — NEVER from end rotations. Recovering the bending
// moment from the rotational DOFs alone drops the transverse-displacement terms.
// That version reproduced a cantilever's tip deflection EXACTLY while reporting
// 95,467 MPa where the closed form gives 636.62 — a factor of 150, invisible to any
// check that only looked at displacement. test_frame_element asserts the root moment
// against P L for exactly this reason.
//
// sigma = |N|/A + sqrt(My^2 + Mz^2) * r / I, the standard combined stress on the
// extreme fibre. Shear and torsion are NOT included: this is a design-margin proxy
// for slender-ish members, not a full stress state. Throws on a non-physical radius.
double frame_member_peak_stress(const FrameStiffness& k,
                                const std::array<double, 12>& u_local,
                                double radius);

// ── ★ THE DKT PLATE-BENDING TRIANGLE (organic-lattice shell walls) ──────────
// Batoz, Bathe & Ho, "A study of three-node triangular plate bending elements",
// Int. J. Numer. Methods Eng. 15, 1771-1812 (1980), equations (27)-(31) and
// Appendix A. Three nodes, NINE dof -- (w, theta_x, theta_y) per corner -- built by
// the discrete-Kirchhoff technique: Kirchhoff's normality is imposed at the corners
// and edge mid-points rather than everywhere, which is what lets a 9-dof triangle
// behave.
//
// WHY A PLATE ELEMENT AT ALL. A lattice region is a WALL, and filling a wall with
// solid voxels is the wrong element for a thin plate. Solid scales with VOLUME
// (N^3), a plate with AREA (N^2): on the M2 stand that is 0.11 M hex at the job's
// resolution against ~11 k plate triangles, and at 256 it is the difference between
// 14.6 GB (past a 16 GB machine) and well under one. The walls are ALWAYS there --
// Structural organic requires grade-to-solid, so a solid skin is guaranteed.
//
// AND THE DOF MATTER MORE THAN THE SPEED. A hex node has 3 translations and no
// rotations, so a beam tied into solid can only be PINNED: it transmits force, not
// moment, and a strut held that way spins freely (test_frame_element measures
// nullity 9 for one tie, 7 for two collinear). A plate node HAS rotations, so a
// beam-to-plate joint is properly built in.
//
// VALIDITY. This is a THIN-plate (Kirchhoff) element: transverse shear is neglected.
// MEASURED on the real part's declared regions: thickness/span 1/16.2 and 1/14.9 --
// inside the usual 1/10 limit but NOT in the deeply safe (<1/20) regime. If a wall
// is thicker than that, a Mindlin-type element (DKMQ) is the correct fallback and
// this one must NOT be stretched to cover it. That is the same assumption class that
// made Euler-Bernoulli wrong for stubby struts, so it is stated, not assumed.
//
// LOCAL AXES. The three corners are given in the element's OWN plane as (x, y)
// pairs; the caller rotates. DOF order is (w1, tx1, ty1, w2, tx2, ty2, w3, tx3, ty3).
// Integration is EXACT with three points at the edge mid-nodes -- the integrand is
// quadratic (the paper's note under eq. 31), so this is not a quadrature choice.
//
// Throws std::invalid_argument on a degenerate triangle or non-physical material.
struct DktStiffness {
  static constexpr int kNodes = 3;
  static constexpr int kDof = 9;
  std::array<double, static_cast<std::size_t>(kDof) * kDof> k{};
  double operator()(int row, int col) const {
    return k[static_cast<std::size_t>(row) * kDof + col];
  }
};

DktStiffness dkt_stiffness(const double x[3], const double y[3],
                           double youngs_modulus, double poisson,
                           double thickness);

// ── ★ THE FLAT FACET SHELL TRIANGLE ─────────────────────────────────────────
// MEMBRANE (constant-strain triangle: in-plane u, v) + BENDING (the DKT above)
// assembled in the element's own plane. Three nodes, EIGHTEEN dof --
// (u, v, w, theta_x, theta_y, theta_z) per node -- returned in LOCAL axes; the
// caller rotates to global with the element's own frame.
//
// FLAT IS ENOUGH, AND THAT IS WHY THIS IS SMALL. Curved shells need a MITC-type
// formulation to survive membrane locking. A lattice region is a DECLARED PLANAR
// FACE -- origin, normal, an orthonormal basis and 2D loops -- so its mid-surface is
// flat by construction and a facet element is exact for the geometry, not an
// approximation of it.
//
// THE DRILLING DOF. theta_z (rotation about the element normal) carries no stiffness
// in either the membrane or the bending part: a flat facet simply has no strain
// associated with it. Left at zero the assembled matrix is SINGULAR wherever
// coplanar elements meet. `drilling_factor` adds a small fictitious rotational
// stiffness, scaled off the element's own diagonal, purely to remove that
// singularity -- the standard remedy. It is NOT physics: too large and it stiffens
// the shell, too small and the conditioning stays bad. The default is the usual
// 1e-3 of the mean bending diagonal; a test asserts the element's real behaviour is
// insensitive to it across three orders of magnitude.
//
// Throws std::invalid_argument on a degenerate triangle or non-physical material.
struct ShellStiffness {
  static constexpr int kNodes = 3;
  static constexpr int kDof = 18;  // 3 translations + 3 rotations per node
  std::array<double, static_cast<std::size_t>(kDof) * kDof> k{};
  double operator()(int row, int col) const {
    return k[static_cast<std::size_t>(row) * kDof + col];
  }
};

ShellStiffness shell3_stiffness(const double x[3], const double y[3],
                                double youngs_modulus, double poisson,
                                double thickness, double drilling_factor = 1e-3);

// Isotropic 8-node hexahedral element stiffness for Young's modulus
// `youngs_modulus` (> 0), Poisson ratio `poisson` (in (-1, 0.5)) and cubic
// voxel edge `element_size` (> 0). For fixed Poisson ratio the matrix scales
// as K(E, h) = E * h * K(1, 1). Throws std::invalid_argument on non-physical
// inputs.
Hex8Stiffness hex8_stiffness(double youngs_modulus, double poisson,
                             double element_size);

// Transversely isotropic 8-node hexahedral element stiffness (ROADMAP M4.1).
// The plane of isotropy is the FDM print-layer plane (x, y); the layer-normal
// (build) axis is z. The in-plane engineering constants are the full isotropic
// (E, nu) values; the z axis is knocked down by `z_knockdown` = k, in (0, 1]
// (materials.json `z_knockdown` per ARCHITECTURE §4/§6; resins use 1.0):
//   E_x = E_y = E,   E_z = k * E,   nu_xy = nu,
//   G_xy = E / (2 (1 + nu)),        G_yz = G_zx = k * G_xy.
// It is built by softening the compliance (z axial + the two transverse shears)
// and inverting; the in-plane compliance block is untouched, so E_x, nu_xy and
// G_xy are exactly the isotropic values and E_z is exactly k*E. k = 1 collapses
// to the isotropic hex8_stiffness(E, nu, element_size) (to floating-point
// roundoff), so isotropic mode is preserved. Same DOF order, Voigt convention
// and 2x2x2 quadrature as hex8_stiffness. Throws std::invalid_argument on
// non-physical material inputs (same checks as hex8_stiffness) and if
// z_knockdown is not in (0, 1].
Hex8Stiffness hex8_stiffness_transverse(double youngs_modulus, double poisson,
                                        double element_size, double z_knockdown);

// Cubic (anisotropic) 8-node hexahedral element stiffness (lattice certification,
// handoff 2026-07-27-lattice-certification). The constitutive law is a CUBIC
// material — three independent constants C11, C12, C44 in Voigt order
// [xx,yy,zz,gxy,gyz,gzx] with ENGINEERING shear — the effective (homogenized)
// stiffness tensor of a cubic-symmetric periodic lattice cell (PR 198's library):
//   D[0..2][0..2] = C11 on the diagonal, C12 off-diagonal (the normal block);
//   D[3][3] = D[4][4] = D[5][5] = C44 (the engineering-shear block).
// The cell axes are the grid axes (the lattice is generated aligned to the voxel
// grid), so no rotation of the tensor is needed. This is the SAME 2x2x2-Gauss
// integrator, DOF order and Voigt convention as hex8_stiffness; it differs ONLY in
// D. A cubic material with C44 == (C11 - C12)/2 IS isotropic, and passing the
// isotropic triplet (C11 = c(1-nu), C12 = c*nu, C44 = E/(2(1+nu))) reproduces
// hex8_stiffness(E, nu, element_size) bit-for-bit (identical D → identical Ke), so
// isotropic is the exact special case. Throws std::invalid_argument on a
// non-physical element size or a non-positive-definite cubic tensor (the physical
// admissibility conditions C11 > |C12|, C11 + 2*C12 > 0, C44 > 0).
Hex8Stiffness hex8_stiffness_cubic(double C11, double C12, double C44,
                                   double element_size);

// THE THREE-BLOCK DECOMPOSITION of the cubic element (PR 252, handoff
// 2026-07-30-matfree-cubic-probe). The element stiffness is exactly LINEAR in the
// constitutive matrix, so a cubic element decomposes EXACTLY as
//
//     Ke(C11, C12, C44) = C11*K_A + C12*K_B + C44*K_C
//
// with K_A/K_B/K_C the three FIXED reference blocks — the same 2x2x2-Gauss
// integrals hex8_stiffness_cubic performs, taken on the 0/1 D-matrices
// (D_A = diag(1,1,1,0,0,0), D_B = the off-diagonal normal ones, D_C =
// diag(0,0,0,1,1,1)). PR 252 measured the recomposition at a worst relative error
// of 8.5e-16 over 8,696 cases: this is an identity, not an approximation.
//
// Made public (task multiscale-lattice-to) so the SIMP loop can form the
// MULTISCALE compliance and its sensitivity without assembling anything:
//     q_A = u^T K_A u,  q_B = u^T K_B u,  q_C = u^T K_C u   (one solve, three scalars)
//     c_e      = C11*q_A + C12*q_B + C44*q_C
//     dc/drho  = -( dC11*q_A + dC12*q_B + dC44*q_C )
// which is the exact analogue of the isotropic loop's q_e = u^T K_unit u, and is
// exact for the SAME reason (linearity in the constitutive matrix). Unlike routing
// the derivative triplet through hex8_stiffness_cubic, this needs no admissibility
// of dC/drho, so it stays correct at the band edges where a derivative component
// may vanish. The matrix-free kernel consumes the same blocks internally.
//
// `element_size` must be finite and > 0 (throws std::invalid_argument otherwise).
// The blocks are material-independent and depend only on the element size.
void hex8_cubic_blocks(double element_size, Hex8Stiffness& KA, Hex8Stiffness& KB,
                       Hex8Stiffness& KC);

// Cauchy stress recovered at one point of a Hex8 element from its nodal
// displacements. `sigma` is Voigt order [xx, yy, zz, xy, yz, zx] with TRUE shear
// stresses (tau, not doubled). `von_mises` is the scalar von Mises equivalent
//   sqrt( 1/2[(sxx-syy)^2 + (syy-szz)^2 + (szz-sxx)^2] + 3(txy^2+tyz^2+tzx^2) ).
struct Hex8Stress {
  std::array<double, 6> sigma{};
  double von_mises = 0.0;
};

// Recover the stress at natural coordinates (xi, eta, zeta) in [-1, 1]^3 of a
// cubic Hex8 element of edge `element_size` for an isotropic material (E, nu),
// from the element's 24 nodal displacements `u_elem` (DOF order matching
// hex8_stiffness: node-major interleaved, node order bottom-CCW then top-CCW).
// Defaults to the element centroid (0, 0, 0). Throws std::invalid_argument on
// non-physical material inputs (same checks as hex8_stiffness).
Hex8Stress hex8_stress(double youngs_modulus, double poisson,
                       double element_size,
                       const std::array<double, 24>& u_elem, double xi = 0.0,
                       double eta = 0.0, double zeta = 0.0);

// Cubic-material counterpart of hex8_stress (lattice certification). Recovers the
// EFFECTIVE (homogenized, macro) Cauchy stress sigma = C : strain of a latticed
// element from its nodal displacements, using the same cubic (C11, C12, C44)
// constitutive matrix as hex8_stiffness_cubic. This is the SMEARED continuum stress
// of the effective medium — NOT the peak strut stress inside the cell, which is
// higher by a stress-concentration factor and is the subject of the de-homogenization
// step named in handoff 2026-07-26-lattice-homog-phase0 (Phase 2). Same DOF order,
// Voigt convention and centroid default as hex8_stress. Throws std::invalid_argument
// on the same admissibility conditions as hex8_stiffness_cubic.
Hex8Stress hex8_stress_cubic(double C11, double C12, double C44,
                             double element_size,
                             const std::array<double, 24>& u_elem, double xi = 0.0,
                             double eta = 0.0, double zeta = 0.0);

// ---------------------------------------------------------------------------
// Global linear-elastic system over a voxel grid (ROADMAP M2.2).
//
// Nodes sit at voxel corners: a grid of nx*ny*nz voxels has
// (nx+1)*(ny+1)*(nz+1) nodes. The global id of node (a,b,c) (0<=a<=nx,
// 0<=b<=ny, 0<=c<=nz) is (c*(ny+1)+b)*(nx+1)+a. Each node owns 3 translational
// DOFs; the global DOF of component comp (0=x, 1=y, 2=z) at node n is
// 3*n + comp.
//
// Each solid voxel (tag != Empty) contributes one isotropic Hex8 element. The
// element's eight corner nodes are listed in the Hex8 convention documented
// above (bottom face CCW then top face CCW), so global assembly is consistent
// with the element matrix.

// Number of nodes in the corner-node grid of `grid`.
int fea_node_count(const VoxelGrid& grid);

// Global node id of corner (a,b,c). No bounds checking.
int fea_node_index(const VoxelGrid& grid, int a, int b, int c);

// The eight global corner-node ids of voxel (i,j,k), in Hex8 node order.
std::array<int, 8> fea_element_nodes(const VoxelGrid& grid, int i, int j, int k);

// The distinct corner nodes of every voxel carrying `tag`, sorted ascending.
// This bridges M1.6 face tags (Load / Fixture) to the DOFs a caller loads or
// constrains — "loads on tagged voxels".
std::vector<int> fea_tagged_nodes(const VoxelGrid& grid, VoxelTag tag);

// Fix a single DOF (node, component) to a prescribed displacement `value`
// (usually 0). component is 0=x, 1=y, 2=z.
struct DirichletBC {
  int node = 0;
  int component = 0;
  double value = 0.0;
  // REAL BOLTS (bearing anchors, job key loads.anchor_model "bearing"; the reviewer's
  // brief of 2026-10-25 20:10). An entry with spring > 0 is NOT a constraint: it is a
  // penalty spring at `node`: `spring` N/mm along the unit `normal` (out of the part,
  // into the bolt or support; a per-area stiffness times the node's area, so it does
  // not stiffen toward a clamp as the grid refines), and across it a weak tangential
  // spring `spring_tangent` N/mm (near-frictionless: the reviewer's ruling of
  // 2026-10-25 21:45). `released`: the part pulls away there (the normal spring is in
  // tension), so the node is held by NOTHING, neither normal nor tangential.
  // `component` and `value` are unused. Every {node, component, value} entry is
  // unchanged.
  double spring = 0.0;
  double spring_tangent = 0.0;
  Vec3 normal{0.0, 0.0, 0.0};
  bool released = false;
  // false: a plain support spring, never part of a contact set (never released). LOAD
  // SCENARIOS use one for an anchor that is OFF in a scenario: isotropic (spring ==
  // spring_tangent), ~1e-6 of an anchor's stiffness, so the solve is never singular.
  bool contact = true;
};

// True when `bcs` carries any spring (DirichletBC::spring > 0).
bool has_springs(const std::vector<DirichletBC>& bcs);
// REAL BOLTS — the contact set. True when `bcs` carries a bearing (contact) spring.
bool has_contact_springs(const std::vector<DirichletBC>& bcs);

// One contact update from a solved displacement field `u` (DOF-ordered, size 3 x
// node count): a spring whose node clearly moves away from its support (u . normal <
// -tol) is released, a released one that clearly presses (u . normal > +tol) is
// engaged again, and one inside that band keeps its state (tol = 1e-3 of the largest
// |u . normal|: without the band the edge of the contact chatters). A change that would leave
// NO spring engaged is not applied (`kept_last`): a support that holds nothing is a
// singular system, never solved. When the set changes, the caches built on the old
// operator are dropped (the Krylov recycling space, the GenEO basis, the safe retry's
// consecutive-failure count; the stagnation latch keeps its shipped rule).
struct ContactUpdate {
  int changed = 0;
  int engaged = 0;
  int released = 0;
  bool kept_last = false;
};
ContactUpdate contact_update(std::vector<DirichletBC>& bcs, const std::vector<double>& u);

// A nodal force `value` applied to (node, component). A point load is one
// entry; a distributed load is the same force split across several nodes.
struct NodalLoad {
  int node = 0;
  int component = 0;
  double value = 0.0;
};

// Self-weight body load (ROADMAP M4.2 / ARCHITECTURE §5: "load = gravity x
// density x voxel volume, applied per solid voxel, direction = chosen print
// orientation's build-plate normal"). Every solid voxel (tag != Empty) carries
// a body force of magnitude `gravity * density * grid.voxel_volume()` acting in
// the unit `direction`, lumped equally to the voxel's eight corner nodes (1/8
// each) and accumulated over shared nodes. For a cubic trilinear hex under a
// uniform body force the consistent (energy) load vector puts an equal share on
// each of the eight nodes, so this equal 1/8 lumping IS the consistent load.
// The result is one NodalLoad per (node, non-zero component), ready to pass to
// fea_solve / fea_solve_cg.
//
// `direction` is the direction the weight pulls (opposite the build-plate
// normal); the default is -z, i.e. gravity down the grid z axis. It need not be
// unit length — it is normalised internally. `density` and `gravity` are in
// caller-chosen consistent units (force = mass-density x acceleration x volume);
// the loader's density_g_cm3 and a chosen g fix the unit system. The layer
// normal for the transversely isotropic element (M4.1) is a separate concern;
// this function only builds the load vector.
//
// Throws std::invalid_argument if density < 0, gravity < 0, or `direction` has
// (near) zero length.
std::vector<NodalLoad> self_weight_loads(const VoxelGrid& grid, double density,
                                         double gravity,
                                         Vec3 direction = Vec3{0.0, 0.0, -1.0});

// Uniform-traction surface load over the exposed faces of the voxels carrying
// `tag` (ROADMAP M7.6-core / MOD-F1 D7: "a load group hands the solver a
// uniform traction over the combined area of its selected faces ... consistent
// nodal loads, never a centroid point force"). The loaded surface is every
// cell-face of a `tag` voxel whose axis-neighbour is not solid (Empty or off-
// grid) — i.e. the exposed boundary of the tagged region. The tag is typically
// VoxelTag::Load (the selection's tagged slab from tag_step_face), but any tag
// is accepted.
//
// `total_force` is the resultant spread as a uniform traction over that
// surface. Because the voxels are cubic every free face has the same area, so
// each free face carries total_force / face_count, distributed to its four
// corner nodes 1/4 each — the consistent (energy) load vector of a bilinear
// quad under a uniform traction. Contributions accumulate over shared nodes, so
// the emitted nodal loads sum EXACTLY to `total_force` and the load is genuinely
// distributed, never lumped at a centroid. `total_force`'s direction is applied
// uniformly to every free face regardless of that face's own normal (a fixed-
// direction traction: the UI's Gravity / Push / Pull, ROADMAP M7.6-app).
//
// Returns one NodalLoad per (node, non-zero component), ready to pass to
// fea_solve / fea_solve_cg. A zero `total_force` yields no loads. Throws
// std::invalid_argument if the tagged region has no exposed face — nothing to
// load (the tag is carried by no voxel, or only by fully-interior voxels).
std::vector<NodalLoad> traction_loads(const VoxelGrid& grid, VoxelTag tag,
                                      Vec3 total_force);

// Nodal displacement solution, DOF-ordered (size 3*fea_node_count).
struct FeaSolution {
  std::vector<double> u;
  double at(int node, int component) const {
    return u[static_cast<std::size_t>(3 * node + component)];
  }
};

// Assemble the global stiffness of all solid voxels (isotropic Hex8 with the
// given material and the grid's `spacing` as element edge), apply the loads and
// Dirichlet BCs, and solve K u = f with a sparse direct factorisation
// (ARCHITECTURE §4: SimplicialLDLT is acceptable for small problems; the CG
// solver for large voxel systems is M2.3). Prescribed non-zero displacements
// are supported.
//
// Throws std::invalid_argument if a BC/load references a node or component out
// of range, or if the constrained system is singular (the model is not
// sufficiently supported to remove rigid-body motion). Material errors (E<=0,
// nu not in (-1,0.5), spacing<=0) propagate from hex8_stiffness.
FeaSolution fea_solve(const VoxelGrid& grid, double youngs_modulus,
                      double poisson, const std::vector<DirichletBC>& bcs,
                      const std::vector<NodalLoad>& loads);

// Convergence diagnostics for the iterative solver fea_solve_cg. `iterations`
// is the number of CG iterations performed; `residual` is the final relative
// residual ||f_f - K_ff u_f|| / ||f_f|| reported by the solver; `converged` is
// true iff `residual` reached the requested tolerance within the iteration cap.
struct CgInfo {
  bool converged = false;
  int iterations = 0;
  double residual = 0.0;
  // Set by fea_solve_mgcg: true if the geometric-multigrid-preconditioned CG
  // path ran, false if it fell back to (or the caller used) plain Jacobi-CG.
  // `mg_levels` is the number of grid levels in the multigrid hierarchy (0 when
  // multigrid did not run). The Jacobi-CG entry points leave both at their
  // defaults.
  bool used_multigrid = false;
  int mg_levels = 0;
  // Fallback-mode diagnostics (handoff 128). `used_multigrid == false` has two
  // byte-identical causes the surviving artifacts could not tell apart (125 §0):
  // the hierarchy never BUILT (grid not coarsenable — build-rejection, 122), or it
  // built and the V-cycle STAGNATED past the budget (stagnation, 125). These make
  // the distinction a direct read:
  //   hier_built            true iff build_mf_hierarchy succeeded this solve (so
  //                         used_multigrid==false && hier_built==true == STAGNATION;
  //                         false == build-rejection, OR the 127 latch skipped the
  //                         build after 3 prior stagnations).
  //   mg_cycles_attempted   MG-CG V-cycles actually run this solve: the converged
  //                         count when MG carried, the budget when it stagnated, 0
  //                         when no hierarchy was built/attempted.
  // Only the geometric-multigrid entry points set these; the Jacobi-CG paths leave
  // them at their defaults (false / 0).
  bool hier_built = false;
  int mg_cycles_attempted = 0;
  // Krylov recycling diagnostics (handoff 133). `recycle_dim` is the number of
  // recycle columns that ACTUALLY preconditioned this solve (0 = recycling off,
  // or the first solve of a run, where the space does not exist yet and is only
  // harvested). `recycle_setup_matvecs` is the operator applies CHARGED to
  // recycling this solve (one per column, to form E = U^T A U) — they are real
  // work and are reported separately so a net-of-overhead accounting is possible
  // without re-deriving it. Both stay 0 on every path when recycling is off.
  int recycle_dim = 0;
  int recycle_setup_matvecs = 0;
  // GenEO two-level deflation diagnostics (handoff 2026-07-29-geneo-arming;
  // the ENGAGEMENT GATE from 2026-08-02-geneo-disarm). All 0 on every path when
  // the feature is off (the library default) or when the solve never engaged it
  // AND no basis was held (multigrid carried, or a first fallback that converged
  // under the stagnation trigger).
  //   geneo_dim           N_t, the coarse-space dimension that preconditioned
  //                       this solve. 0 = no basis existed. On action 5 it is
  //                       NON-zero and names the basis the gate chose NOT to
  //                       engage — so `geneo_action`, not `geneo_dim`, is what
  //                       says whether the deflation actually applied.
  //   geneo_action        0 = never engaged and no basis held; 1 = held basis
  //                       REUSED as-is; 2 = coarse operator REFRESHED for this
  //                       system; 3 = basis (RE)BUILT — first build via the
  //                       stagnation trigger, or a scheduled degradation /
  //                       DOF-set rebuild; 4 = build REFUSED by the memory cap
  //                       or by N_t over the dense coarse cap
  //                       (solve stayed plain Jacobi-CG — exact, just slower);
  //                       5 = DECLINED by the ENGAGEMENT GATE (handoff
  //                       2026-08-02-geneo-disarm): a basis WAS held and this
  //                       solve converged inside geneo_threshold plain
  //                       iterations, so deflating it would have cost more than
  //                       finishing plain. Exact, and cheaper.
  //   geneo_trigger_burn  plain Jacobi-CG iterations burned before the deflation
  //                       engaged. On action 5 it is the solve's whole iteration
  //                       count — the number the gate's decision is graded on.
  //   geneo_threshold     the engagement gate's burn requirement for this solve,
  //                       in plain-iteration equivalents
  //                       (kGeneoRefreshCostPerColumn * N_t +
  //                        engaged_burn + kGeneoDeflatedIterCost *
  //                        engaged_tail — the MEASURED all-in price of the armed
  //                       alternative). 0 when no basis was held, i.e. when
  //                       fea_geneo_trigger_iters() governed instead.
  int geneo_dim = 0;
  int geneo_action = 0;
  int geneo_trigger_burn = 0;
  int geneo_threshold = 0;
  // ── PER-SOLVE WALL TIMING (task 2026-08-02-iteration-phase-timing) ─────────
  // Milliseconds of wall time this ONE solve spent in each of its internal
  // phases, measured with a steady clock. They exist because `iterations` is NOT
  // a cost: an accelerator that runs BEFORE or BESIDE the CG recurrence (the
  // GenEO coarse-operator refresh, the multigrid hierarchy build, the Krylov
  // recycle setup) does real work that the iteration counter cannot see, and the
  // maintainer's 128³ run hit exactly that — 215 CG iterations taking 449 s.
  // Every field is a pure OBSERVATION: nothing here is read back by any solver
  // decision, so a build that records them converges to the identical field.
  //
  //   t_build_ms        building the reduced, void-gated matrix-free system
  //   t_mg_build_ms     building the multigrid hierarchy (0 when not attempted,
  //                     including when the 127 latch skipped the build)
  //   t_mg_ms           the MG-CG V-cycle loop (0 when MG never ran)
  //   t_cg_ms           the Jacobi-CG recurrence: matvecs + vector ops, EXCLUDING
  //                     the GenEO/recycle corrections timed separately below
  //   t_geneo_setup_ms  GenEO basis (re)build + coarse-operator refresh, i.e.
  //                     geneo_solve_begin plus any in-solve trigger build. This
  //                     is the phase that costs N_t operator applies and never
  //                     appears in `iterations`.
  //   t_geneo_apply_ms  the GenEO coarse correction summed over CG iterations
  //   t_recycle_ms      Krylov recycle setup + per-iteration augmentation
  //   t_total_ms        the whole solve entry point, wall
  // Zero on any path that does not run the phase, so a reader never has to
  // branch on the solver kind to sum them.
  double t_build_ms = 0.0;
  double t_mg_build_ms = 0.0;
  double t_mg_ms = 0.0;
  double t_cg_ms = 0.0;
  double t_geneo_setup_ms = 0.0;
  double t_geneo_apply_ms = 0.0;
  double t_recycle_ms = 0.0;
  double t_total_ms = 0.0;
  // Operator applies (matvecs) CHARGED to this solve — the honest work unit when
  // the iteration count is not. A healthy MG-CG solve runs ~1 fine apply per
  // V-cycle plus the smoother's; a GenEO refresh runs N_t of them with the CG
  // counter standing still. 0 on the assembled (non-matrix-free) paths, which do
  // not route through the counted apply.
  long long matvecs = 0;
  // TO stage 5, section 4 (the per-solve coarse-grid switch). Switched: the
  // cycles on the halved hierarchy before the switch; tried but the algebraic
  // hierarchy was refused: MINUS the cycle of the attempt (the solve then carried
  // on unchanged); never tried: the cycles run. And whether this solve switched
  // to the algebraic hierarchy.
  int coarse_switch_cycles = 0;
  bool coarse_switched = false;
  // STAGE 7 STEP 10b (MgMapKeeper below): true when this solve ran on a halved coarse map kept from an earlier
  // solve (not built; its coarse stiffness made again for this solve). Always false with no keeper installed.
  bool mg_map_kept = false;
};

// ── Process-global operator-apply counter (task 2026-08-02-iteration-phase-
// timing). Incremented once per matrix-free reduced-operator apply
// (MatfreeReduced::apply_kgg_raw and its FP32 twin), from EVERY caller: the CG
// recurrence, the V-cycle smoother, the Krylov recycle setup and the GenEO
// coarse-operator refresh. It is the one number that makes "the arithmetic this
// iteration actually paid for" visible when `cg_iterations` does not.
//
// Pure observation: nothing reads it back, so a run that samples it is
// byte-identical to one that does not. Not thread-safe across concurrent solves
// (a production run drives its solves from one thread, like the Krylov recycle
// space and the GenEO basis); the matrix-free apply's own internal threading is
// unaffected because the counter is bumped once per apply, outside the kernel.
long long fea_matvec_count();
void fea_matvec_count_reset();

// Thrown by the CG solvers (fea_solve_cg, fea_solve_mgcg, fea_solve_cg_matfree,
// fea_solve_mgcg_matfree) on the ONE failure that is a property of the LINEAR
// SOLVE rather than of a malformed problem: the iteration reached its cap without
// meeting the requested relative-residual `tolerance`. A malformed system (a
// bad BC/load index, a void-only DOF set, a preconditioner factorization that
// fails to set up) still throws std::invalid_argument / plain std::runtime_error
// — those are bugs in the request, not "the design is hard to solve at this
// carve". This distinct type lets the ladder driver (minimize_plastic) catch a
// non-convergence PRECISELY and reject just that RUNG — the run survives, already
// accepted rungs stay exportable, the ladder continues — without swallowing a
// genuine setup/index error, which must still abort loudly.
//
// It IS-A std::runtime_error, so every existing `catch (const std::runtime_error&)`
// and `catch (const std::exception&)` (e.g. the active-domain restricted-solve
// fallback) keeps behaving byte-for-byte as before; `what()` is the identical
// message string the old plain-runtime_error throw carried, so any test or log
// that reads the message is unaffected. `iterations` and `residual` are the
// solver's last CgInfo readings at the moment it gave up — the two numbers a
// rejection needs to say HOW BADLY and HOW FAR the solve missed.
struct SolverNonConvergence : public std::runtime_error {
  int iterations;
  double residual;
  SolverNonConvergence(const std::string& what_arg, int iterations_,
                       double residual_)
      : std::runtime_error(what_arg),
        iterations(iterations_),
        residual(residual_) {}
  // TO stage 5, section 7 (the failure notice): where "Show me" points -- the
  // area the remaining error sits in, or the loaded loose piece. Empty when unknown.
  FailurePlace place;
};

// TO stage 5, section 7: the place of the LAST failed matrix-free solve, TAKEN
// (returned and cleared) by the caller that refuses the version it ended. Every
// matrix-free solve clears it as it starts, so a solve that passes leaves nothing
// a later reader could take for its own; reading it twice gives the second reader
// nothing.
FailurePlace fea_take_failure_place();

// ---------------------------------------------------------------------------
// THE SOLVE DEADLINE (task 2026-08-03-preflight-feasibility-and-divergence,
// guard 3).
//
// WHY IT EXISTS. The motivating run's THIRD design iteration took 6.3 hours, of
// which 5.75 hours was plain CG (cg_ms 20,703,353 of a 22,679,464 ms iteration).
// A guard that only checks AFTER an iteration finishes learns that at hour 6.3.
// The iteration has to be stoppable WHILE it runs, and the place it is spending
// the time is the CG recurrence — so the recurrence polls a deadline.
//
// `fea_set_solve_deadline_ms(t)` arms an ABSOLUTE deadline on the same steady
// clock the phase timing uses (topopt::steady_clock_ms), for the calling thread;
// t <= 0 disarms it. It is THREAD-LOCAL and STICKY, so the driver arms it before
// a trajectory solve and disarms it after, exactly as it resets the recycle
// space at a rung boundary. Returns the previous value.
//
// DISARMED BY DEFAULT, and the poll is skipped entirely when disarmed — so every
// library caller, every existing test and every un-armed run is byte-identical
// and pays nothing. When armed, the poll runs once every kSolveDeadlinePollIters
// CG iterations (a clock read per ~256 matrix applies is unmeasurable next to
// the applies).
//
// DETERMINISM, stated honestly: a deadline IS wall-clock, so a solve that trips
// it is not reproducible the way the rest of this file is. What that costs is
// bounded by what the throw can do — it can only END a run early, never change a
// converged field, and a run it ends is REJECTED, never certified. A run that
// does not trip it is bit-identical to one with it disarmed.
double fea_set_solve_deadline_ms(double absolute_steady_ms);
double fea_solve_deadline_ms();

// Thrown when an armed solve deadline passes mid-CG. It IS-A SolverNonConvergence
// — which is the truth (the solve was abandoned short of its tolerance) and means
// every existing catch site, including the active-domain restricted-solve
// fallback and the driver's per-rung rejection, keeps behaving exactly as it did.
// The distinct type only lets the driver LABEL the rejection honestly: "this
// iteration blew its time budget", not "this operator is hard to solve".
// `iterations` / `residual` are the CG state at the moment it gave up.
struct SolverDeadlineExceeded : public SolverNonConvergence {
  SolverDeadlineExceeded(const std::string& what_arg, int iterations_,
                         double residual_)
      : SolverNonConvergence(what_arg, iterations_, residual_) {}
};

// ---------------------------------------------------------------------------
// THE SAFETY NET (ruling 2026-10-25, item 5: "it shouldn't hang at all";
// limits set by the independent review of 2026-10-26).
//
// A BACKSTOP, not a tight limit. Every matrix-free Jacobi-CG solve — the MG
// solve's fallback and the plain matrix-free CG — carries:
//   * a WALL CLOCK of kSolverSafetyNetMs = 45 minutes of SOLVING per solve,
//     polled every kSafetyNetPollIters = 16 CG iterations, always armed.
//     GenEO's setup never counts (the deadline moves forward by each setup
//     span; a build that gives up at the deadline, or is refused, leaves plain
//     CG going), and neither does a PAUSE (a gap between two polls longer than
//     30 s — the worker's SIGSTOP — moves the deadline forward by the gap).
//     Past it the solve throws SolverStopped and THE JOB STOPS: the CLI writes
//     the report it was asked for with status "stopped" and
//     kSolverStoppedMessage, naming the job, says the same on stderr, exits 4,
//     and ships no result. It is deliberately NOT a SolverNonConvergence, so no
//     rung-rejection / certification catch absorbs it.
//   * an ITERATION CAP, when the caller set none: min(max(1000, 2 ng), 250,000)
//     on the MG solve's fallback, min(2 ng, 250,000) on the plain CG
//     (fea_detail::kFallbackIterCap). Reaching it is a SolverNonConvergence, as
//     it always was: that rung is rejected and the search goes on.
// The root fix makes it a net and not a timer: every solve takes its loose
// pieces out first (fea_matfree_last_dropped_islands). A run that never trips
// it is bit-identical (the poll reads a clock and changes no arithmetic).
inline constexpr const char* kSolverStoppedMessage =
    "stopped: the solver did not converge";
inline constexpr double kSolverSafetyNetMs = 45.0 * 60.0 * 1000.0;  // 45 min of solving
struct SolverStopped : public std::runtime_error {
  SolverStopped(const std::string& detail_, int iterations_, double residual_,
                double elapsed_ms_)
      : std::runtime_error(std::string(kSolverStoppedMessage) + " (" + detail_ + ")"),
        detail(detail_),
        iterations(iterations_),
        residual(residual_),
        elapsed_ms(elapsed_ms_) {}
  std::string detail;  // which solve, which limit
  int iterations;      // CG iterations when it stopped
  double residual;     // relative residual when it stopped
  double elapsed_ms;   // wall time of the solve when it stopped
  FailurePlace place;  // TO stage 5, section 7: the area the remaining error sits in
};

// Solve the same global linear-elastic system as fea_solve, but with a Jacobi
// (diagonal) preconditioned Conjugate Gradient iterative solver — ARCHITECTURE
// §4's designated solver for voxel FEA. Intended for large grids (e.g. 64^3)
// where the sparse direct factorisation of fea_solve is too expensive in time
// and memory.
//
// `tolerance` is the CG stopping criterion on the relative residual. If
// `max_iterations > 0` it caps the iteration count; otherwise Eigen's default
// cap (twice the free-DOF count) is used. If `info` is non-null it receives the
// iteration count and final residual (also on the throwing path below).
//
// Throws std::runtime_error if CG does not reach `tolerance` within the
// iteration cap — a guard against silently returning an unconverged field
// (CG on a consistent system converges to *a* answer regardless). BC/load range
// validation and material errors match fea_solve. Prescribed non-zero
// displacements are supported.
FeaSolution fea_solve_cg(const VoxelGrid& grid, double youngs_modulus,
                         double poisson, const std::vector<DirichletBC>& bcs,
                         const std::vector<NodalLoad>& loads,
                         double tolerance = 1e-8, int max_iterations = 0,
                         CgInfo* info = nullptr);

// Heterogeneous-material variant of fea_solve_cg: each solid voxel (i,j,k) uses
// its own Young's modulus youngs_per_voxel[grid.index(i,j,k)] (Poisson ratio and
// cubic voxel edge = grid.spacing shared). Because the isotropic element
// stiffness is exactly linear in E, this assembles E_voxel * K_unit per element
// (K_unit = hex8_stiffness(1, poisson, spacing)). It is the assembly primitive
// SIMP needs to realise density-penalized stiffness E(rho)=rho^p*E0 (ROADMAP
// M3.2) and goes through the same M3.1 void-DOF safety gate and Jacobi-CG solve
// as the uniform overload above.
//
// `youngs_per_voxel` must have size grid.voxel_count(); entries for Empty voxels
// are ignored (those voxels contribute no element). Throws std::invalid_argument
// if the vector size mismatches, a solid voxel's modulus is not > 0, or a BC/load
// index is out of range; throws std::runtime_error on CG non-convergence or a
// void-gate structural rejection (as the uniform overload).
//
// WARM START (performance, ROADMAP solver-perf): if `initial_guess` is non-null
// it seeds the CG iteration with that DOF-ordered field (size 3*fea_node_count,
// e.g. the previous SIMP iteration's solution) instead of the zero vector. The
// grid/BC topology fixes the free-DOF layout across a SIMP run, so the previous
// displacement field is a close guess and CG reaches the SAME relative-residual
// tolerance in far fewer iterations. It changes only the starting iterate, never
// the convergence criterion (||K u - f|| <= tolerance * ||f||), so the returned
// field is the same solution within the solver tolerance. `initial_guess ==
// nullptr` is the exact prior cold-start path (bit-for-bit), so every existing
// caller is unaffected.
FeaSolution fea_solve_cg(const VoxelGrid& grid,
                         const std::vector<double>& youngs_per_voxel,
                         double poisson, const std::vector<DirichletBC>& bcs,
                         const std::vector<NodalLoad>& loads,
                         double tolerance = 1e-8, int max_iterations = 0,
                         CgInfo* info = nullptr,
                         const FeaSolution* initial_guess = nullptr);

// Heterogeneous ISOTROPIC-OR-CUBIC solve (lattice certification, handoff
// 2026-07-27-lattice-certification). Solves the SAME BC-reduced, void-gated
// Jacobi-CG system as the graded fea_solve_cg — same free-DOF numbering, same M3.1
// void-DOF gate, same relative-residual stopping criterion — but a solid voxel MAY
// carry a full CUBIC element stiffness instead of the scalar-scaled isotropic one.
// Per solid voxel e (grid.index):
//   * lattice_mask[e] == 0  -> the element is youngs_per_voxel[e] * hex8_stiffness(1,
//     poisson, spacing), i.e. BIT-IDENTICAL to the graded fea_solve_cg for that voxel
//     (the SOLID region's path is unchanged); lattice_c11/c12/c44[e] are ignored.
//   * lattice_mask[e] != 0  -> the element is hex8_stiffness_cubic(lattice_c11[e],
//     lattice_c12[e], lattice_c44[e], spacing): the homogenized effective cubic tensor
//     of the lattice cell at that voxel. youngs_per_voxel[e] is ignored.
//
// This adds ZERO degrees of freedom over a solid solve of the same grid — the lattice
// is represented by a softer, anisotropic MATERIAL on the same macro element, not by
// resolving the struts (which is what the homogenization buys, handoff
// 2026-07-26-lattice-homog-phase0). With an all-zero lattice_mask the result is the
// graded fea_solve_cg BIT-FOR-BIT (the cubic arrays are never read), so a job with no
// latticed region is byte-identical to today.
//
// All of youngs_per_voxel, lattice_mask, lattice_c11, lattice_c12, lattice_c44 have
// size grid.voxel_count(). Throws std::invalid_argument on a size mismatch, a
// non-positive isotropic modulus on a non-lattice solid voxel, or a non-physical
// cubic tensor on a lattice voxel (hex8_stiffness_cubic's admissibility). Throws
// SolverNonConvergence / std::runtime_error on the same solver conditions as
// fea_solve_cg.
//
// ROUTE (multiscale production wiring, 2026-08-01). With the matrix-free cubic
// route OFF — the LIBRARY DEFAULT, and every reference run — this is the
// ASSEMBLED Jacobi-CG path, byte-for-byte the pre-wiring solver. When a caller
// arms fea_set_matfree_cubic_lattice (production does), the SAME system routes
// to fea_solve_cg_lattice_matfree below: the full matrix-free accelerator stack
// (multigrid, GenEO deflation, Krylov recycling). Same solution within
// `tolerance`; a different iteration route, never a different answer.
FeaSolution fea_solve_cg_lattice(
    const VoxelGrid& grid, const std::vector<double>& youngs_per_voxel,
    const std::vector<char>& lattice_mask, const std::vector<double>& lattice_c11,
    const std::vector<double>& lattice_c12, const std::vector<double>& lattice_c44,
    double poisson, const std::vector<DirichletBC>& bcs,
    const std::vector<NodalLoad>& loads, double tolerance = 1e-8,
    int max_iterations = 0, CgInfo* info = nullptr);

// MATRIX-FREE CUBIC LATTICE solve (multiscale production wiring, handoff
// 2026-08-01-multiscale-production-wiring). Solves the IDENTICAL composite
// isotropic-or-cubic system as fea_solve_cg_lattice — same per-voxel element
// rule, same M3.1 void gate, same relative-residual stopping test — WITHOUT
// ever assembling it, on the production accelerator stack:
//   * the element apply is the EXACT three-block decomposition
//     Ke = C11*K_A + C12*K_B + C44*K_C (PR 252, worst rel err 8.5e-16), run in
//     the COMBINED-BLOCK kernel shape (one fused element block per cubic
//     element; measured 2.4-2.7x the scalar apply, under the 3x flop ratio);
//   * multigrid-first: the Galerkin coarse operator decomposes over the same
//     three blocks (W^T Ke W = C11*W^T K_A W + ...), so the V-cycle carries the
//     composite contrast exactly;
//   * the Jacobi-CG fallback keeps GenEO two-level deflation (its subdomain
//     operators assembled from the true composite blocks, its moduli
//     fingerprint keyed on ALL THREE cubic fields plus the mask) and Krylov
//     recycling, both SPD-additive: iteration counts change, the converged
//     field and the stopping test never do.
// With an all-zero lattice_mask the cubic table is empty and this is
// fea_solve_mgcg_matfree on the graded moduli, bit-for-bit. `active_mask`
// composes as in fea_solve_mgcg_matfree (a masked voxel contributes no element
// from EITHER list). Throws exactly as fea_solve_cg_lattice.
FeaSolution fea_solve_cg_lattice_matfree(
    const VoxelGrid& grid, const std::vector<double>& youngs_per_voxel,
    const std::vector<char>& lattice_mask, const std::vector<double>& lattice_c11,
    const std::vector<double>& lattice_c12, const std::vector<double>& lattice_c44,
    double poisson, const std::vector<DirichletBC>& bcs,
    const std::vector<NodalLoad>& loads, double tolerance = 1e-8,
    int max_iterations = 0, CgInfo* info = nullptr,
    const std::vector<char>* active_mask = nullptr);

// Geometric-multigrid-preconditioned CG variants of fea_solve_cg (handoff 072).
// These solve the IDENTICAL BC-reduced, void-gated system Ku=f as fea_solve_cg,
// to the same relative-residual `tolerance`, but precondition CG with a standard
// V-cycle geometric multigrid (vertex coarsening 2x/level, trilinear transfer,
// Galerkin coarse operators, damped-Jacobi smoother) instead of the weak Jacobi
// (diagonal) preconditioner. On the voxel grids the profile targets this cuts
// the CG iteration count by ~10-30x (handoff 072 reports the measured numbers).
//
// The multigrid preconditioner is a drop-in ACCELERATOR, not a different model:
// the converged displacement field — and hence compliance, sensitivities and the
// optimized design — are unchanged within tolerance. The solver is fully OPT-IN
// (nothing calls it unless a caller chooses it); the existing fea_solve_cg path
// is byte-for-byte untouched, so Gate-V2 and the reference path are unaffected.
//
// ROBUST FALLBACK: if a multigrid hierarchy is not applicable (the grid is not
// 2x-divisible enough to build >= 2 levels, or the coarsest level is too large
// for a direct solve) or MG-CG fails to converge / produces a non-finite field,
// the solver transparently FALLS BACK to the exact Jacobi-CG path — it never
// returns a wrong or unconverged result. `info->used_multigrid` reports which
// path actually ran. Throwing behaviour (bad BC/load index, void-gate rejection,
// CG non-convergence of the fallback) matches fea_solve_cg.
FeaSolution fea_solve_mgcg(const VoxelGrid& grid, double youngs_modulus,
                           double poisson, const std::vector<DirichletBC>& bcs,
                           const std::vector<NodalLoad>& loads,
                           double tolerance = 1e-8, int max_iterations = 0,
                           CgInfo* info = nullptr);

// Heterogeneous-material variant of fea_solve_mgcg: each solid voxel (i,j,k) uses
// its own Young's modulus youngs_per_voxel[grid.index(i,j,k)] (the SIMP graded
// path, E(rho)=rho^p*E0). Same contract, hierarchy and fallback as the uniform
// overload above; solves the identical system as the graded fea_solve_cg.
FeaSolution fea_solve_mgcg(const VoxelGrid& grid,
                           const std::vector<double>& youngs_per_voxel,
                           double poisson, const std::vector<DirichletBC>& bcs,
                           const std::vector<NodalLoad>& loads,
                           double tolerance = 1e-8, int max_iterations = 0,
                           CgInfo* info = nullptr);

// Matrix-free variants of fea_solve_mgcg (handoff 078). Same geometric-multigrid
// preconditioned CG, solving the IDENTICAL BC-reduced, void-gated system Ku=f to
// the same relative-residual `tolerance` and converging to the same field — but
// the FINEST level is MATRIX-FREE. Its matvecs, residuals and damped-Jacobi
// smoother are computed element-by-element (reusing fea_matfree_apply's operator
// and matrix-free Jacobi diagonal), so the assembled fine stiffness K (the sparse
// matrix that OOMs on large design-box grids) is NEVER built. The coarse-grid
// operators are formed by an element-local GALERKIN triple product (A_c = P^T A P
// without materialising the fine A), preserving Galerkin's robustness under the
// SIMP soft-void modulus contrast; only these (>=8x smaller) coarse operators are
// assembled. Peak memory during the solve is therefore dominated by the coarse
// operators, not the now-absent fine matrix.
//
// Fully OPT-IN and default-OFF: nothing calls these unless a caller chooses them;
// the assembled fea_solve_mgcg / fea_solve_cg paths are byte-for-byte untouched,
// so Gate-V2 and the reference path are unaffected. Same ROBUST FALLBACK as the
// assembled path — if a multigrid hierarchy is not applicable or MG-CG does not
// converge, the solver falls back to the EXACT matrix-free Jacobi-CG (still no
// assembled fine K) and reports it via `info->used_multigrid`. Throwing behaviour
// (bad BC/load index, void-gate rejection, non-convergence) matches fea_solve_cg.
FeaSolution fea_solve_mgcg_matfree(const VoxelGrid& grid, double youngs_modulus,
                                   double poisson,
                                   const std::vector<DirichletBC>& bcs,
                                   const std::vector<NodalLoad>& loads,
                                   double tolerance = 1e-8,
                                   int max_iterations = 0, CgInfo* info = nullptr);
//
// ACTIVE DOMAIN (active-domain phase 1) — the graded overload takes an OPTIONAL
// `active_mask`: a grid-indexed per-voxel flag (size grid.voxel_count()) where a
// 0 on a solid voxel REMOVES that element from the system entirely. nullptr (the
// default) is the pre-feature path, byte-for-byte. The mask is not a boundary
// condition and needs none: the existing M3.1 void-DOF gate drops every DOF no
// surviving element touches, so the band boundary is a traction-free free
// surface and the solve is EXACT on the system that survives. It is, however, a
// DIFFERENT system from the full domain — the eliminated elements carry a real
// (if tiny) rho_min^p stiffness — so this is an APPROXIMATION of the full-domain
// answer with a measured design-motion budget, not a byte-identical accelerator.
// See docs/handoffs/2026-07-23-active-domain-phase-1.md; the mask itself is
// derived by the SIMP layer (active_domain_mask, simp.hpp), which owns the
// density field it is a pure function of.
//
// ── WARM START (task 2026-08-10-plsm-production, S3) ────────────────────────
//
// ★ `initial_guess` IS THE ONE THING THIS SOLVER DID NOT TAKE, AND IT COST 76%
// OF THE SOLVER STEPS. `simp_compliance` has accepted an `initial_guess` since it
// was written, and core also has a `PenalizedSolver` whose header says it
// warm-starts automatically — but `simp.cpp` dispatches MultigridCG_Matfree FIRST
// and that branch took neither, so on the path this project actually runs every
// solve started from zero. PR 324 measured the cost on a design that moves by a
// bounded fraction of a voxel per iteration: 21,513 solver steps and 369 s cold
// against 5,238 and 151 s warm at a loosened tolerance, on the same design to
// seven significant figures. The two mechanisms are MULTIPLICATIVE — a tight
// solve is dominated by a tail a good starting point does not help, and loosening
// removes the tail so the head start becomes most of what is left.
//
// nullptr (the DEFAULT) is the pre-feature path, byte-for-byte. When supplied,
// the guess seeds the kept-DOF vector of BOTH regimes — the MG-CG loop and the
// exact Jacobi-CG fallback — by reading `initial_guess->u` at the global DOF each
// kept index maps to. A guess of the wrong length is IGNORED rather than
// diagnosed, because the caller that supplies one holds a solution from a solve
// on a grid it may since have changed; a silently-cold solve is correct, and a
// throw here would turn a performance feature into a failure mode.
//
// ★ IT IS AN ACCELERATOR AND NOTHING ELSE. The stopping test is unchanged —
// ||r|| <= tol * ||b||, relative to the RIGHT-HAND SIDE and not to the initial
// residual — so a warm-started solve satisfies the IDENTICAL criterion a cold one
// does and lands inside the same tolerance ball. It changes the iteration count
// and the point inside that ball, never the criterion. The task's bar for "the
// same design" is PR 313's margin-reproduction tolerance of 1.0e-06 relative,
// against a measured warm-vs-cold noise floor of 3e-10 to 3e-9; see the S3 table
// in the task handoff for what it actually moved.
FeaSolution fea_solve_mgcg_matfree(const VoxelGrid& grid,
                                   const std::vector<double>& youngs_per_voxel,
                                   double poisson,
                                   const std::vector<DirichletBC>& bcs,
                                   const std::vector<NodalLoad>& loads,
                                   double tolerance = 1e-8,
                                   int max_iterations = 0, CgInfo* info = nullptr,
                                   const std::vector<char>* active_mask = nullptr,
                                   const FeaSolution* initial_guess = nullptr);
// E-01: the same solve with its settings passed in (see SolverSettings).
struct SolverSettings;
class SolverRunState;
FeaSolution fea_solve_mgcg_matfree(const VoxelGrid& grid,
                                   const std::vector<double>& youngs_per_voxel,
                                   double poisson,
                                   const std::vector<DirichletBC>& bcs,
                                   const std::vector<NodalLoad>& loads,
                                   double tolerance, int max_iterations, CgInfo* info,
                                   const std::vector<char>* active_mask,
                                   const FeaSolution* initial_guess,
                                   const SolverSettings& settings,
                                   SolverRunState* run = nullptr);

// Memory evidence (diagnostic): total nonzeros stored across the ASSEMBLED
// operators of the multigrid hierarchy each solver builds for (grid, E, nu, bcs,
// loads). The assembled fea_solve_mgcg count INCLUDES the fine operator A0 (the
// large sparse K); the matrix-free fea_solve_mgcg_matfree count is COARSE-ONLY
// (the fine level is matrix-free, storing just the 576-double reference Ke, per
// fea_matfree_operator_storage_doubles). The gap — which widens with grid size as
// the fine level comes to dominate — demonstrates the fine matrix is absent on
// the matrix-free path. Return 0 when no assembled hierarchy is built (no free
// DOFs, or the grid falls back to a plain CG with no multigrid operators).
std::size_t fea_mgcg_assembled_operator_nonzeros(
    const VoxelGrid& grid, double youngs_modulus, double poisson,
    const std::vector<DirichletBC>& bcs, const std::vector<NodalLoad>& loads);
std::size_t fea_matfree_mgcg_assembled_operator_nonzeros(
    const VoxelGrid& grid, double youngs_modulus, double poisson,
    const std::vector<DirichletBC>& bcs, const std::vector<NodalLoad>& loads);

// ---------------------------------------------------------------------------
// Matrix-free global stiffness operator + matrix-free CG (handoff: matrix-free
// operator). The assembled sparse global K is what OOMs on large (design-box)
// grids; these entry points compute the IDENTICAL linear system WITHOUT ever
// storing K, exploiting the regular grid — every solid voxel is the same unit
// cube, so there is ONE reference 24x24 element stiffness Ke and each element's
// contribution is a scaled apply of it. No new physics: same isotropic Hex8,
// same DOF numbering, same M3.1 void-DOF gate, same convergence criterion as
// fea_solve_cg. The assembled path (fea_solve / fea_solve_cg / fea_solve_mgcg)
// is untouched; these are NEW, opt-in, default-OFF entry points.

// Matrix-free global stiffness apply: y = K u over the FULL global stiffness of
// all solid voxels (no BCs, no reduction), computed element-by-element WITHOUT
// assembling K. For each solid voxel the 24 local DOFs of `u` are gathered, the
// element contribution factor * Ke * u_local is formed from the single reference
// element stiffness (uniform: Ke = hex8_stiffness(youngs_modulus, ...), factor
// = 1; graded: Ke = hex8_stiffness(1, ...), factor = the voxel's modulus, since
// the isotropic Hex8 is exactly linear in E), and scattered back into `y`. This
// is the atomic operator the matrix-free CG below is built on; it equals the
// assembled global K*u DOF-for-DOF (to floating-point roundoff).
//
// `u` must have size 3*fea_node_count(grid); the result has the same size.
// Empty voxels contribute nothing. The graded overload requires
// youngs_per_voxel.size() == grid.voxel_count() and each solid entry > 0.
// Material errors (E<=0, nu not in (-1,0.5), spacing<=0) propagate from
// hex8_stiffness. Throws std::invalid_argument on a size mismatch or a
// non-positive solid modulus.
std::vector<double> fea_matfree_apply(const VoxelGrid& grid,
                                      double youngs_modulus, double poisson,
                                      const std::vector<double>& u);
std::vector<double> fea_matfree_apply(const VoxelGrid& grid,
                                      const std::vector<double>& youngs_per_voxel,
                                      double poisson,
                                      const std::vector<double>& u);

// Composite ISOTROPIC-OR-CUBIC matrix-free apply (multiscale production
// wiring): y = K u for the SAME operator fea_solve_cg_lattice assembles — a
// mask==0 solid voxel applies youngs_per_voxel[e] * K_unit_iso, a mask!=0 one
// the exact three-block cubic element C11*K_A + C12*K_B + C44*K_C
// (combined-block kernel). With an all-zero mask this is the graded
// fea_matfree_apply bit-for-bit (the cubic table is empty). Array contract and
// throwing behaviour follow fea_solve_cg_lattice.
std::vector<double> fea_matfree_apply_lattice(
    const VoxelGrid& grid, const std::vector<double>& youngs_per_voxel,
    const std::vector<char>& lattice_mask, const std::vector<double>& lattice_c11,
    const std::vector<double>& lattice_c12, const std::vector<double>& lattice_c44,
    double poisson, const std::vector<double>& u);

// Assembled reference for the operator above: y = K u over the same full global
// stiffness, but computed by materialising the sparse K and multiplying. This is
// the byte-for-byte assembled operator (it goes through the same assembly the
// solvers use), exposed so callers/tests can verify the matrix-free apply equals
// the assembled apply DOF-for-DOF. Same argument contract as fea_matfree_apply.
// (Because it builds the sparse K, it is NOT the memory-lean path — use
// fea_matfree_apply / fea_solve_cg_matfree for large grids.)
std::vector<double> fea_assembled_apply(const VoxelGrid& grid,
                                        double youngs_modulus, double poisson,
                                        const std::vector<double>& u);
std::vector<double> fea_assembled_apply(
    const VoxelGrid& grid, const std::vector<double>& youngs_per_voxel,
    double poisson, const std::vector<double>& u);

// Matrix-free Jacobi-preconditioned CG. Solves the IDENTICAL BC-reduced,
// void-gated system Ku=f as fea_solve_cg — same free-DOF numbering, same M3.1
// void-DOF gate (survivors = free DOFs touched by a solid element), same
// relative-residual stopping criterion (||K u - f|| <= tolerance * ||f||) — but
// the CG matvec is the matrix-free apply above, so NO assembled global K (no
// Eigen SpMat) is ever constructed on this path. This is the memory foundation
// for large design-box grids where the assembled K would OOM.
//
// Contract mirrors fea_solve_cg's two overloads exactly, including `info`
// (iterations / residual / converged) and the throwing behaviour: bad BC/load
// index or non-positive solid modulus -> std::invalid_argument; genuinely
// under-constrained system (all free DOFs void, or a load on a void DOF) ->
// std::runtime_error before any iteration; CG non-convergence within the
// iteration cap -> std::runtime_error. Prescribed non-zero Dirichlet
// displacements are supported (moved to the RHS with the same matrix-free apply).
// `max_iterations <= 0` uses the default cap 2*(surviving free DOF count), the
// same default fea_solve_cg (Eigen) uses. The graded overload accepts an
// optional warm-start `initial_guess` with the same semantics as fea_solve_cg.
FeaSolution fea_solve_cg_matfree(const VoxelGrid& grid, double youngs_modulus,
                                 double poisson,
                                 const std::vector<DirichletBC>& bcs,
                                 const std::vector<NodalLoad>& loads,
                                 double tolerance = 1e-8, int max_iterations = 0,
                                 CgInfo* info = nullptr);
// The graded overload also takes the optional active-domain `active_mask` (same
// contract as fea_solve_mgcg_matfree above; nullptr = the pre-feature path).
FeaSolution fea_solve_cg_matfree(const VoxelGrid& grid,
                                 const std::vector<double>& youngs_per_voxel,
                                 double poisson,
                                 const std::vector<DirichletBC>& bcs,
                                 const std::vector<NodalLoad>& loads,
                                 double tolerance = 1e-8, int max_iterations = 0,
                                 CgInfo* info = nullptr,
                                 const FeaSolution* initial_guess = nullptr,
                                 const std::vector<char>* active_mask = nullptr);
// E-01: the same solve with its settings passed in (see SolverSettings).
FeaSolution fea_solve_cg_matfree(const VoxelGrid& grid,
                                 const std::vector<double>& youngs_per_voxel,
                                 double poisson,
                                 const std::vector<DirichletBC>& bcs,
                                 const std::vector<NodalLoad>& loads,
                                 double tolerance, int max_iterations, CgInfo* info,
                                 const FeaSolution* initial_guess,
                                 const std::vector<char>* active_mask,
                                 const SolverSettings& settings,
                                 SolverRunState* run = nullptr);

// Number of scalar (double) values the matrix-free operator stores to represent
// the global stiffness K: exactly the single 24x24 reference element stiffness
// (Hex8Stiffness::kDof^2 = 576), INDEPENDENT of grid size. Memory evidence that
// fea_matfree_apply / fea_solve_cg_matfree never materialise an assembled global
// K (whose nonzero count grows as ~O(grid voxels)); the operator footprint is a
// grid-independent constant.
std::size_t fea_matfree_operator_storage_doubles();

// Set the number of worker threads the matrix-free element apply (fea_*_matfree
// and the matrix-free multigrid) uses. n <= 0 selects an automatic count (hardware
// concurrency). Returns the previous setting. The apply threads a deterministic
// 8-colour (2x2x2) partition of the voxel grid, so no two threads ever touch the
// same node and the accumulation order is fixed regardless of the count — the
// result is BIT-IDENTICAL for any thread count (1 vs N) and across runs. This is
// therefore a pure performance control, safe to change between solves; it never
// affects the computed field. Thread-global (not per-call).
int fea_set_matfree_threads(int n);

// ---------------------------------------------------------------------------
// E-01 (TO rebuild stage 5): ONE SOLVER SETTINGS VALUE, passed in.
//
// Every process- or thread-wide solver switch below (fea_set_matfree_threads,
// the Galerkin block cache, the cubic lattice path, GenEO, the
// Krylov recycling dials, the multigrid safe retry, re-arm period, parity pad and
// algebraic level 1) is also a field here. The entry points that take a
// SolverSettings run that ONE solve with exactly these values and leave every
// global untouched, so two jobs in one process (the app running Flexible and a
// topology run, say) cannot flip each other's solver mid-solve, and a solve's
// result does not depend on what another caller set before it (test K).
// The entry points without it read the globals, byte for byte as before; callers
// move over one by one and the setters go when the last one has moved.
// Defaults = the library defaults the setters start from.
struct SolverSettings {
  int matfree_threads = 0;                     // 0 = all hardware threads
  bool galerkin_block_cache = false;
  bool cubic_lattice = false;
  bool geneo_twolevel = false;
  bool krylov_recycling = false;
  int krylov_recycle_dim = 16;                 // == kRecycleDefaultDim
  int krylov_recycle_cycle = 1;
  bool krylov_recycle_wrap_multigrid = false;
  bool mg_safe_retry = true;
  int mg_rearm_period = 0;
  int mg_parity_pad_mode = 1;                  // 0 off, 1 auto, 2 force
  bool mg_algebraic_level1 = false;
  bool mg_coarse_switch = true;                // TO stage 5, section 4
};
// The values the setters have made this thread's defaults (what an entry point
// without a SolverSettings would use now): the starting point for a caller that
// moves over and wants today's posture.
SolverSettings fea_current_solver_settings();

// E-01: a RUN's solver state, owned by the caller and handed to each solve of
// that run: the multigrid stagnation latch and safe-retry latch, the Krylov
// recycle basis and the GenEO basis, i.e. everything that makes one solve depend
// on the ones before it. Two runs with their own SolverRunState share nothing; a
// solve handed a FRESH one (a certification or a re-check, say) cannot depend on
// which solves ran before it (test K). A solve handed none uses this thread's
// default state, as the entry points without it always have (and the run-start
// resets fea_matfree_reset_mg_stagnation_latch, fea_reset_krylov_recycle_space
// and fea_reset_geneo_basis clear that default only).
class SolverRunState {
 public:
  SolverRunState();
  ~SolverRunState();
  SolverRunState(const SolverRunState&) = delete;
  SolverRunState& operator=(const SolverRunState&) = delete;
  struct Impl;
  Impl* impl() const { return impl_.get(); }

 private:
  std::unique_ptr<Impl> impl_;
};

// STAGE 7 STEP 10b: THE COARSE MAP KEPT BETWEEN SOLVES (stage-7-app-plan.md, speed idea 10; his 12-09 "yes").
// The matrix-free multigrid builds its halved coarse map on every solve (the level-1 coarse stiffness alone is
// ~1 s of a ~5 s state solve on the motor mount at 6 threads, measured 12-09), though within a carve step the
// map's shape (which fine cubes feed which coarse ones) never changes and only a few % of the cubes change
// stiffness between rounds. A run may keep it: while an MgMapKeepScope has an MgMapKeeper installed on this
// thread, a solve whose grid, kept-DOF set and element list are the ones the kept map was built on runs on that
// map with its coarse stiffness MADE AGAIN FOR THIS SOLVE, EXACTLY AS A BUILD MAKES IT: only the level-1
// columns a changed cube touches are summed again (from zero, over their cubes in element order: the build's
// own order for every entry), the levels below are made again from level 1 (P^T A P, the bottom factored
// again), and its fine level is re-pointed to this solve's operator (its diagonal and smoother bounds). So the
// map is a fresh build's byte for byte, and every solve, every round and every step are the ones a run without
// the keeper makes: the same bytes, only sooner. (Kept AS BUILT, stiffness and all, a map fails: a skin cube's
// stiffness changes by orders of magnitude between rounds even when the skin barely moves; measured 12-09, 3 of
// the first 4 kept solves stalled. Moved by (new - old) x block it carries every solve, but to rounding only,
// and a step's rounds then drift from the run without it: 92 against 82 on the motor mount's first step.) The per-solve switch still runs as today on every solve: the part-following map it may
// build is never kept, the halved map is held aside and kept. A kept map that does not carry its solve is
// dropped and the solve is made again on a fresh map, as without the keeper. A solve that ends off the shipped
// multigrid (the safe retry or the Jacobi-CG fallback) leaves no map. Not with the opt-in algebraic level 1, a
// coarse-space hook (tests) or cubic lattice terms: those solves keep nothing.
// THE STATED EXCEPTION TO TEST K ("every decision uses this solve only: no run state", multigrid.cpp, the
// switch): a kept map is run state, used only by the solves of the scope that installed it (the carve route's
// state solves, plsm.cpp, PlsmOptions::map_reuse), never by a certification, a probe or a check. With no keeper
// installed (every other solve, every old route) nothing is kept and every solve is today's, byte for byte.
class MgMapKeeper {
 public:
  MgMapKeeper();
  ~MgMapKeeper();
  MgMapKeeper(const MgMapKeeper&) = delete;
  MgMapKeeper& operator=(const MgMapKeeper&) = delete;
  bool has_map() const;  // a map is kept
  void clear();          // drop it: the next solve builds one
  // Over the keeper's life: solves that built a map that was kept; solves that ran on the kept one, and of those
  // the ones whose coarse stiffness was made again (some element factor changed) with the changed elements;
  // kept maps that did not carry their solve (it was made again on a fresh map); kept maps a solve could not use
  // (another grid, kept-DOF set or element list, or the update failed: the solve built afresh).
  struct Counts {
    int built = 0;
    int kept = 0;
    int updated = 0;
    long long elements_updated = 0;
    long long columns_updated = 0;  // level-1 columns summed again, over the made-again solves
    int columns = 0;                // level 1's columns (the last kept map's)
    double ms_kept = 0.0;           // wall in the solves that took the kept map (making it again), ms
    double ms_built = 0.0;          // wall in the solves that built one (the build, and what keeping it needs), ms
    int redone = 0;
    int unusable = 0;
    int set_aside = 0;  // kept maps dropped as a solve outside the keeper's scope began (MgMapAsideScope)
  };
  Counts counts() const;
  struct Impl;
  Impl* impl() const { return impl_.get(); }

 private:
  std::unique_ptr<Impl> impl_;
};

// Installs `keeper` for the solves on this thread while it lives (null: no change; scopes nest). `reuse` false:
// the first solve in the scope builds a fresh map (the kept one is dropped first, so the two never coexist);
// every later solve in the scope (another load scenario of the same round, on the same operator) may run on the
// map that one built. `built()`: the fresh maps built by the solves in this scope.
class MgMapKeepScope {
 public:
  MgMapKeepScope(MgMapKeeper* keeper, bool reuse);
  ~MgMapKeepScope();
  MgMapKeepScope(const MgMapKeepScope&) = delete;
  MgMapKeepScope& operator=(const MgMapKeepScope&) = delete;
  int built() const { return built_; }

 private:
  friend struct MgMapKeepAccess;  // multigrid.cpp
  MgMapKeeper* keeper_ = nullptr;
  bool reuse_ = false;
  int built_ = 0;
  bool on_ = false;
  MgMapKeepScope* prev_ = nullptr;
};

// CARVE MEMORY (brief_carve_memory B2): THE KEPT MAP SET ASIDE WHILE ANOTHER SOLVER RUNS. The carve's memory peaks
// where a second, complete solver (the margin probe's, every few rounds; a frame's own estimate, every 5 rounds) is
// built while the kept map sits idle beside it. While an MgMapAsideScope lives, a matrix-free solve that is not one
// of the keeper's own (no MgMapKeepScope on its thread, and none of the keeper's open on any thread) first drops the
// kept map, so the two never sit side by side. The next state solve then builds a fresh map, which is the kept map
// byte for byte (MgMapKeeper above): the same bytes, at one map build's time for each time it is set aside. Null:
// nothing changes. One scope at a time (they do not nest).
class MgMapAsideScope {
 public:
  explicit MgMapAsideScope(MgMapKeeper* keeper);
  ~MgMapAsideScope();
  MgMapAsideScope(const MgMapAsideScope&) = delete;
  MgMapAsideScope& operator=(const MgMapAsideScope&) = delete;

 private:
  bool on_ = false;
};

// Enable the GALERKIN BLOCK CACHE in the matrix-free multigrid's coarse-operator
// build (handoff 090). OPT-IN, DEFAULT OFF; returns the previous setting.
//
// WHY (measured, handoff 090 STEP 1). On the design box ~94% of the elements are
// soft void (rho == rho_min) that the optimizer may later grow into. After 085's
// SIMD+threaded apply the matvec is no longer where that costs: it is the
// hierarchy build, rebuilt on EVERY solve (i.e. every MMA iteration) — 7.8 s of a
// 16.4 s solve on the real 96x80x96 case, of which the numeric pass is ~80%, and
// ~91% of that is near-void elements. That numeric pass forms each element's
// Galerkin block S = W^T Ke W, and S is a purely GEOMETRIC quantity: W comes from
// the trilinear prolongation stencil, Ke is the single reference element
// stiffness, and the element's modulus enters ONLY afterwards as the scalar
// `factor * S`. A near-void element therefore costs the build EXACTLY as much as
// a solid one — the waste is not near-zero arithmetic that could be skipped for
// being small, it is the same handful of blocks recomputed ~638,000 times.
//
// WHAT. axis_weights is parity-based and translation-invariant, so for any
// element whose 24 fine DOFs are all free and whose 8 coarse nodes are all active
// ("generic" — the overwhelming interior majority, void and solid alike), W — and
// hence S — depends ONLY on the parity of (i,j,k). That parity is exactly the
// existing 8-colour key the element table is already sorted by. The cache
// computes S ONCE per colour and reuses it for every generic element of that
// colour; non-generic elements (BC-fixed or void-gated DOFs at the boundary) fall
// back to the full per-element computation.
//
// SAME ANSWER, BIT-FOR-BIT. This changes only HOW S is obtained, never its value:
// the cached S is the same arithmetic on the same inputs, the element loop order
// and the per-(i,j) add order are unchanged, and each element still scales by its
// OWN factor. A1 is bit-identical, so the V-cycle, the iteration count and the
// solved field are identical — this is a pure compute saving, not an
// approximation. Measured on that case: build 7.8 s -> 3.7 s, solve 16.4 s ->
// 12.2 s, SAME 94 iterations, peak RSS unchanged (the cache is 36 KB).
//
// GROWTH IS UNTOUCHED. Nothing is skipped, frozen, coarsened away or thresholded:
// every element — including every near-void one — remains fully represented in
// both the exact matrix-free fine operator and in A1. The fine operator (which
// alone determines the field, and hence the sensitivities that tell the optimizer
// where to grow) is not touched at all. There is no region to "re-activate"
// because no region is ever deactivated.
bool fea_set_matfree_galerkin_block_cache(bool enable);

// Handoff 114 — READ-ONLY accessors for the matrix-free thread-global state, so a
// run's VERSION RECORD (topopt-cli run_info.json) can echo the ACTUAL solver
// configuration it ran under instead of inferring it. Pure reads: they never
// change the state, so they are safe to call at any point and do not perturb any
// solve. `fea_matfree_thread_count()` returns the RESOLVED count (the automatic
// hardware-concurrency value when the setting is <= 0, i.e. what the apply will
// actually use), matching mf_thread_count()'s resolution.
int fea_matfree_thread_count();
bool fea_matfree_galerkin_block_cache_enabled();

// ---------------------------------------------------------------------------
// EXTERNAL ADDITIVE PRECONDITIONER — DEFAULT-OFF TRIPWIRE (matrix-free GenEO
// two-level, handoff 2026-07-29 phase 2).
//
// The matrix-free Jacobi-CG (the high-contrast stagnation fallback) exposes an
// OPT-IN slot for a second SPD additive correction, installed by an EXTERNAL
// provider that links Eigen (a measurement harness). The slot is declared in
// the internal fea/fea_matfree.hpp (mf_set_precond_hook); it is NOT part of the
// public API because no production caller installs it — the PRODUCTION GenEO
// deflation is the separate library-internal provider below
// (fea_set_geneo_twolevel), not this hook, so this invariant SURVIVES the
// 2026-07-29 arming: nothing in the production build installs a hook, and the
// hook branch stays dead unless a harness installs one. Because any SPD
// additive term keeps the compound preconditioner SPD, an installed hook can
// only change the ITERATION COUNT, never the converged field or the exact
// stopping test.
constexpr bool kMatfreeExternalPrecondDefaultOff = true;
static_assert(kMatfreeExternalPrecondDefaultOff,
              "matrix-free external preconditioner hook must ship default-off: no "
              "production path may install it without updating the phase-2 "
              "byte-identical evidence");

// ---------------------------------------------------------------------------
// MATRIX-FREE CUBIC LATTICE ROUTE (multiscale production wiring, handoff
// 2026-08-01-multiscale-production-wiring). OPT-IN, LIBRARY DEFAULT OFF;
// production arms it in configure_production_options (the ONE named constant
// kProductionMatfreeCubicLattice in production.cpp).
//
// WHAT IT GATES. Only the ROUTE taken by fea_solve_cg_lattice: OFF (the
// default, and every reference run) keeps the assembled Jacobi-CG path
// byte-for-byte; ON routes the same composite system to
// fea_solve_cg_lattice_matfree — multigrid + GenEO deflation + Krylov
// recycling on the exact three-block cubic operator. The direct entry points
// (fea_solve_cg_lattice_matfree, fea_matfree_apply_lattice) are plain opt-in
// functions and ignore this toggle.
//
// EXACTNESS. The armed route is an ACCELERATOR-CLASS change (like recycling /
// GenEO, unlike the AD band): every preconditioner term is SPD and the
// relative-residual stopping test is unchanged, so it changes CG iteration
// counts and the in-basin rounding of the converged field, never the answer or
// any gate's verdict logic. It is NOT bit-identical when it engages — the
// arming evidence therefore carries a gate table against a negative-control
// basin floor, not a bit-parity claim (the 248 discipline).
constexpr bool kMatfreeCubicLatticeLibraryDefaultOff = true;
static_assert(kMatfreeCubicLatticeLibraryDefaultOff,
              "the matrix-free cubic lattice route must ship LIBRARY-default "
              "OFF: reference runs never call configure_production_options and "
              "must stay byte-identical (THE ONE RULE)");
// Returns the previous value. Thread-global, like the other matrix-free dials.
bool fea_set_matfree_cubic_lattice(bool enable);
bool fea_matfree_cubic_lattice_enabled();

// ---------------------------------------------------------------------------
// GENEO TWO-LEVEL DEFLATION (handoff 2026-07-29-geneo-arming). OPT-IN, LIBRARY
// DEFAULT OFF; production arms it in configure_production_options.
//
// WHY. On the high-contrast stagnating design-box rungs the geometric multigrid
// fails to contract and the run falls to thousands-to-tens-of-thousands of
// Jacobi-CG iterations per solve (handoffs 125/131: 4.5k-44k). Phase 2
// (2026-07-29-matrixfree-geneo-phase2) measured the GenEO coarse-space deflation
//     M^-1 = D^-1 + V (V^T A V)^-1 V^T          (arXiv 1912.13225 eq. 9)
// cutting the real stagnating rung's cold solve 5,412 -> 249 iterations (21.7x),
// with the reduction GROWING with problem size (1.9x -> 3.6x on a controlled
// sweep as Jacobi degrades and the two-level count stays flat ~255) — the
// contrast/mode-count independence that projects the maintainer's 128^3 rung
// (Jacobi ~41k) to low hundreds. V is a capture-LOBPCG GenEO basis built
// MATRIX-FREE from overlapping subdomain generalized eigenproblems (phase 1);
// the fine system is never assembled.
//
// WHERE IT LIVES. Inside mf_cg_solve ONLY — the Jacobi-CG stagnation fallback.
// A healthy multigrid rung never enters it, so the feature is conditional on
// stagnation BY PLACEMENT; and within the fallback a basis is built only after
// a solve burns fea_geneo_trigger_iters() plain iterations unconverged, so a
// brief healthy fallback never pays the eigensolve either. Once built, the
// basis is REUSED across design iterations with a cheap per-solve coarse-
// operator refresh, rebuilt on DOF-set change or measured degradation (the
// recipe constants + derivations live beside the tripwire in src/fea/geneo.hpp).
//
// EXACTNESS. The correction is SPD-additive around the same Jacobi base (the
// recycling structure): it changes the ITERATION COUNT, never the converged
// field or the exact stopping test. The certification gate is untouched.
//
// This constant is the LIBRARY-DEFAULT-OFF invariant made explicit (THE ONE
// RULE): Gate-V2, the property suite and every reference run — none of which
// call configure_production_options — execute the deflation-off loop
// byte-for-byte. Arming moved the PRODUCTION default only.
constexpr bool kGeneoTwoLevelLibraryDefaultOff = true;
static_assert(kGeneoTwoLevelLibraryDefaultOff,
              "the GenEO two-level deflation must ship library-default-off: only "
              "configure_production_options arms it, and changing that demands a "
              "new byte-identity + gate table (2026-07-29-geneo-arming)");

// Enable/disable the GenEO two-level deflation on the matrix-free Jacobi-CG
// fallback. Returns the previous setting. Process-global like the recycling
// toggles; set once around a run. fea_reset_geneo_basis() drops the held basis
// and counters — the driver calls it at run start (the recycle-space
// discipline), so one run's basis never leaks into the next.
bool fea_set_geneo_twolevel(bool enable);
bool fea_geneo_twolevel_enabled();
void fea_reset_geneo_basis();

// Read-only diagnostics for the run version record (the 114/132 discipline:
// echo the ACTUAL solver configuration, never infer it). Dim/bytes describe the
// currently-held basis; builds/refreshes/armed_solves are cumulative since the
// last reset. The trigger/rebuild-factor accessors echo the named recipe
// constants so tests assert against them rather than literals.
int fea_geneo_basis_dim();
std::size_t fea_geneo_basis_bytes();
long long fea_geneo_basis_builds();
long long fea_geneo_coarse_refreshes();
long long fea_geneo_armed_solves();
int fea_geneo_trigger_iters();
double fea_geneo_rebuild_factor();

// THE ENGAGEMENT GATE (handoff 2026-08-02-geneo-disarm). A held basis no longer
// carries the arming decision: every fallback solve starts plain and must burn
// past the measured cost of the deflated alternative before engaging.
//   fea_geneo_declined_solves  — fallback solves the gate kept plain BECAUSE a
//     held basis was not worth engaging. Distinct from "never armed at all":
//     this counts decisions, and armed + declined is the number of fallback
//     solves a held basis was offered to.
//   fea_geneo_refresh_cost_per_column / fea_geneo_deflated_iter_cost — the two
//     cost-model constants the threshold is built from, echoed for run_info the
//     way the trigger and rebuild factor are (the 114/132 discipline).
//   fea_geneo_decision_* — the arm/disarm event log: one entry per TRANSITION
//     plus every build/rebuild/refusal, so a run records WHY the accelerator
//     engaged or stood down and on what numbers. `dropped` reports what the cap
//     swallowed rather than letting the log lie by omission.
long long fea_geneo_declined_solves();
double fea_geneo_refresh_cost_per_column();
double fea_geneo_deflated_iter_cost();
struct GeneoDecisionRecord {
  long long solve = 0;
  int action = 0;      // CgInfo::geneo_action — see above
  int burn = 0;        // plain iterations burned before the decision
  int threshold = 0;   // the gate's requirement, plain-iteration equivalents
  int dim = 0;         // N_t the threshold was computed from (0 = no basis)
  int engaged_burn = 0;  // plain leg of the measured armed cost behind it
  int engaged_tail = 0;  // deflated leg of that same measured armed cost
  int iterations = 0;  // the solve's total iteration count
  int converged = 0;
};
int fea_geneo_decision_count();
GeneoDecisionRecord fea_geneo_decision_at(int i);
long long fea_geneo_decisions_dropped();

// Per-run multigrid stagnation latch (handoff 127). When the matrix-free MG-CG
// stagnates (builds a hierarchy but never contracts — the high-contrast
// design-box regime) on several consecutive solves, it stops attempting MG for
// the rest of the run and goes straight to Jacobi-CG, skipping the doomed
// hierarchy build every solve. That state is thread-local and STICKY, so the
// driver must reset it once at the start of each run (on the thread that issues
// the solves); a solve that converges clears it on its own, so a healthy run
// never latches and is bit-identical to before. `fea_matfree_mg_stagnation_latched`
// is for tests/diagnostics. Both are inert off the matrix-free multigrid path.
void fea_matfree_reset_mg_stagnation_latch();
bool fea_matfree_mg_stagnation_latched();
// REAL BOLTS: only the safe retry's consecutive-failure count, for a contact-set
// change mid-run (the operator changed; the latch keeps its shipped rule).
void fea_matfree_reset_mg_safe_failures();

// SAFE-SMOOTHER RETRY (thin-wall solver cure S3 + S5 gate + arm G). The shipped
// V-cycle smoother (damped Jacobi, omega = 0.6) is formally unsafe on a hex8 at
// nu >= ~0.3 (lambda_max(D^-1 A) ~ 5-9 > 2/omega); healthy parts converge
// despite it. When the shipped matrix-free MG-CG has ALREADY stalled (cycle
// budget exhausted or breakdown), the solve now retries MG-CG once with an
// l1-Jacobi smoother (lambda_max(D_l1^-1 A) <= 1 by construction) before the
// Jacobi-CG fallback; if it does not reach tolerance its iterate seeds that
// fallback. A solve that converges on the shipped path never reaches any of
// this, so it is bit-identical.
//
// THE CONNECTION RULE (ruling 2026-10-25) — on EVERY matrix-free solve of the
// graded isotropic operator, before the shipped attempt: the LOOSE pieces —
// FACE-connected (6-connected) components of the solid voxels (E >= 1e-3 Emax)
// that touch no node carrying a Dirichlet BC or a non-zero load — are solved at
// the FLOOR modulus (the void's), whatever their size, frozen or not. A piece
// that reaches the body only through an edge or a corner contact is a hinge,
// carries no load, and is loose. The shipped MG-CG, the safe retry and the Jacobi-CG fallback
// solve that one system; an empty loose set leaves the solve exactly as it
// was. It replaces the old in-retry island drop (arm G: <= 27 voxels, isolated,
// unfrozen, <= 5 % of elements, only under a FeaIslandDropPermit).
// In a CERTIFIED solve (under a FeaIslandDropForbid: certification, the final
// compliance, analysis) a piece is loose only if it is not even 26-connected
// (edge / corner contacts included) to an anchor or a load — the connectivity
// the acceptance check (load_path_connected) assumes — so a piece hinged to
// the anchored body is solved at its true stiffness and its stress is read
// (review 2026-10-26, R4). Trajectory / search solves keep the FACE rule. Per-run state resets with
// fea_matfree_reset_mg_stagnation_latch(); a latched run (3 shipped stalls)
// goes straight to the safe path, and 3 consecutive UNPRODUCTIVE safe attempts
// (neither converged nor cut the residual 10x) latch it off too (today's
// Jacobi-only behaviour). ON by default; the switch is for tests and A/B
// measurement.
void fea_matfree_set_mg_safe_retry(bool enable);
bool fea_matfree_mg_safe_retry_enabled();
long long fea_matfree_mg_safe_engagements();  // retries run since the reset
long long fea_matfree_mg_safe_carries();      // ... of which CONVERGED
bool fea_matfree_mg_safe_latched();
// The voxels (ascending grid indices) the LAST matrix-free solve on this thread
// solved at the floor modulus — its LOOSE pieces (the connection rule) — and
// that modulus. Empty / 0 when it had none. A caller that computes energies,
// sensitivities or stresses from the solution must treat these voxels as the
// floor material they were solved as (they carry no load).
const std::vector<int>& fea_matfree_last_dropped_islands();
double fea_matfree_last_dropped_floor_youngs();
// RAII scopes (thread-local, nestable). They gated the old arm-G drop (off
// unless a permit was held; a forbid overrode every permit). Under the
// connection rule every solve takes its loose pieces out; a FORBID now marks a
// CERTIFIED solve, in which "loose" means not even 26-connected to an anchor or
// a load (see above), and the certification reads zero stress on such a piece
// (analyze.cpp). A permit changes nothing; it is kept so callers compile and so
// mg_island_permit_stats can still observe the scopes.
void fea_matfree_island_drop_scope_enter(bool permit);
void fea_matfree_island_drop_scope_exit(bool permit);
struct FeaIslandDropPermit {
  FeaIslandDropPermit() { fea_matfree_island_drop_scope_enter(true); }
  ~FeaIslandDropPermit() { fea_matfree_island_drop_scope_exit(true); }
  FeaIslandDropPermit(const FeaIslandDropPermit&) = delete;
  FeaIslandDropPermit& operator=(const FeaIslandDropPermit&) = delete;
};
// The run's FROZEN voxels (grid-indexed, non-zero = frozen/protected). The
// connection rule solves a loose frozen piece at the floor like any other; the
// mask only lets the census COUNT them (frozen_loose). Without a registered mask
// the census's proxy is a full-modulus voxel; Load / Fixture voxels are frozen.
// RAII, thread-local, restores the previous mask; the pointee must outlive it.
const std::vector<char>* fea_matfree_set_island_keep_mask(const std::vector<char>* m);
struct FeaIslandKeepMask {
  explicit FeaIslandKeepMask(const std::vector<char>* m)
      : prev_(fea_matfree_set_island_keep_mask(m)) {}
  ~FeaIslandKeepMask() { fea_matfree_set_island_keep_mask(prev_); }
  FeaIslandKeepMask(const FeaIslandKeepMask&) = delete;
  FeaIslandKeepMask& operator=(const FeaIslandKeepMask&) = delete;
 private:
  const std::vector<char>* prev_;
};
struct FeaIslandDropForbid {
  FeaIslandDropForbid() { fea_matfree_island_drop_scope_enter(false); }
  ~FeaIslandDropForbid() { fea_matfree_island_drop_scope_exit(false); }
  FeaIslandDropForbid(const FeaIslandDropForbid&) = delete;
  FeaIslandDropForbid& operator=(const FeaIslandDropForbid&) = delete;
};

// THE CONNECTION RULE, OFF, for a caller that is not a SIMP / level-set
// density solve (the Flexible stage's squish FE: a graded field whose soft
// lattice is a real material, not void) — RAII, thread-local, nestable. Inside
// it no census runs and the solve is exactly the system its moduli describe,
// as before the rule existed (review 2026-10-26, R5).
#define TOPOPT_LOOSE_RULE_OFF_SCOPE 1
void fea_matfree_loose_rule_off_enter();
void fea_matfree_loose_rule_off_exit();
struct FeaLoosePieceRuleOff {
  FeaLoosePieceRuleOff() { fea_matfree_loose_rule_off_enter(); }
  ~FeaLoosePieceRuleOff() { fea_matfree_loose_rule_off_exit(); }
  FeaLoosePieceRuleOff(const FeaLoosePieceRuleOff&) = delete;
  FeaLoosePieceRuleOff& operator=(const FeaLoosePieceRuleOff&) = delete;
};

// THE CONNECTION RULE, support-only form (the reviewer's ruling 2026-11-26,
// maintainer-approved; TO rebuild stage 5). Inside an FeaAnchorBySupportOnly a
// piece is HELD only when it reaches a support (an engaged Dirichlet BC or
// spring) through shared faces; a load no longer holds a piece (under
// self-weight every node carries one, so the ruled rule took no floating piece
// out). A loose piece that carries only its BODY load (registered with an
// FeaBodyLoadScope) leaves the solve with that load. A loose piece that carries
// ANY applied load never leaves the solve and its load is never dropped: the
// solve throws FeaLoadUnheld at once, before any iteration ("the load has no
// path to a mount", the rule of the lattice's load_unheld_share), and the
// caller refuses the version. Without an FeaBodyLoadScope every load counts as
// applied. Outside the scope every byte is as before. RAII, thread-local,
// nestable; held by the run together with its body loads.
void fea_matfree_anchor_support_only_enter();
void fea_matfree_anchor_support_only_exit();
struct FeaAnchorBySupportOnly {
  FeaAnchorBySupportOnly() { fea_matfree_anchor_support_only_enter(); }
  ~FeaAnchorBySupportOnly() { fea_matfree_anchor_support_only_exit(); }
  FeaAnchorBySupportOnly(const FeaAnchorBySupportOnly&) = delete;
  FeaAnchorBySupportOnly& operator=(const FeaAnchorBySupportOnly&) = delete;
};

// The solve's BODY load described per voxel: voxel_force[e] (N, length
// voxel_count, 0 where nothing is weighed) is the force voxel e puts on its 8
// nodes, an eighth each, along `direction` (normalized here). It describes loads
// the caller ALSO put in the solve's `loads`: the solver only ever subtracts it
// (a loose piece's own weight, under FeaAnchorBySupportOnly), never adds it, and
// a node's load beyond its registered weight is an APPLIED load. Thread-local
// and depth-counted like FeaIslandKeepMask (the previous registration comes back
// at exit); the vector must outlive the scope.
void fea_matfree_set_body_load(const std::vector<double>* voxel_force, Vec3 direction,
                               const std::vector<double>** prev_force, Vec3* prev_direction);
struct FeaBodyLoadScope {
  FeaBodyLoadScope(const std::vector<double>& voxel_force, Vec3 direction) {
    fea_matfree_set_body_load(&voxel_force, direction, &prev_force_, &prev_dir_);
  }
  ~FeaBodyLoadScope() { fea_matfree_set_body_load(prev_force_, prev_dir_, nullptr, nullptr); }
  FeaBodyLoadScope(const FeaBodyLoadScope&) = delete;
  FeaBodyLoadScope& operator=(const FeaBodyLoadScope&) = delete;
 private:
  const std::vector<double>* prev_force_ = nullptr;
  Vec3 prev_dir_{0.0, 0.0, 0.0};
};

// Thrown by a matrix-free solve under FeaAnchorBySupportOnly when a piece that
// reaches no support carries an applied load (see above). A SolverNonConvergence
// (iterations 0, residual 0), so every optimiser's existing catch refuses THAT
// rung with a well-formed result and the ladder goes on (TOReview 11-26);
// `pieces` / `voxels` say how much of the part is cut off. Every throw also bumps
// a thread-local counter that only grows (fea_matfree_load_unheld_count), and
// fea_matfree_last_load_unheld reports the last one's size, so a caller reading
// the counter before and after a rung can name the reason in plain words.
struct FeaLoadUnheld : public SolverNonConvergence {
  FeaLoadUnheld(const std::string& what_arg, int pieces_, long long voxels_)
      : SolverNonConvergence(what_arg, 0, 0.0), pieces(pieces_), voxels(voxels_) {}
  int pieces = 0;
  long long voxels = 0;
};
long long fea_matfree_load_unheld_count();
void fea_matfree_last_load_unheld(int* pieces, long long* voxels);

// THE CONNECTION RULE, on a DESIGN (not a solve): the same classifier the
// solves use — face-connected pieces of `solid` (non-zero = material; voxels
// tagged Empty never count), LOOSE iff no element node of the piece carries a
// Dirichlet BC or a non-zero load — for a caller that must clean a design before
// handing it on (strengthen's coarse-to-fine hand-off). `loose` holds every
// loose voxel, ascending; `ms` is the flood fill's wall time.
struct LoosePieceCensus {
  int pieces = 0;               // face-connected pieces of `solid`
  int loose = 0;                // ... of which touch no support or load
  long long loose_voxels = 0;
  int largest_loose = 0;
  std::vector<int> loose_voxel; // ascending grid indices
  double ms = 0.0;
};
LoosePieceCensus fea_loose_pieces(const VoxelGrid& grid,
                                  const std::vector<char>& solid,
                                  const std::vector<DirichletBC>& bcs,
                                  const std::vector<NodalLoad>& loads);

// MEASUREMENT-ONLY latch RE-ARM (task solver-speed-arm-and-diagnose). Handoff
// 2026-07-27-mg-stagnation-phase0 refuted the rung-boundary re-arm on synthetic
// fixtures and then named, in its own §7, the one thing it could not do: run
// the MAINTAINER'S part with the latch disabled, so the developed-rung verdict
// is OBSERVED rather than inferred. This is that flag.
//
//   0 (THE DEFAULT, and what production runs) — the shipped policy: once
//     latched, the run never attempts a hierarchy again. No production caller
//     sets anything else, so every production artifact is byte-identical.
//   n > 0 — after n consecutive LATCHED solves, clear the latch and let ONE
//     solve attempt a hierarchy again. n = 1 attempts MG on every solve. A
//     retry that stagnates re-latches immediately (it does not pay the
//     kMgLatchThreshold count again), so the probe's tax is one wasted
//     hierarchy build plus one wasted cycle budget per period.
//
// The period survives fea_matfree_reset_mg_stagnation_latch() (which the driver
// calls at run start and which zeroes the latch state and both counters below),
// so a harness can set the posture before the run and have it hold.
// `_attempts` counts retries granted, `_carries` how many of those CONVERGED —
// the single number the re-arm question turns on. Both are 0 in production.
void fea_matfree_set_mg_rearm_period(int period);
int fea_matfree_mg_rearm_period();
long long fea_matfree_mg_rearm_attempts();
long long fea_matfree_mg_rearm_carries();

// PARITY PADDING of the multigrid index space (task: multigrid-odd-axis-cliff;
// scope widened by task multigrid-deep-block-pad). A grid the coarsening rule
// rejects — a single odd fine axis (e.g. the real 128x31x118 run) or an
// all-even grid that blocks deep (e.g. 232x64x216) — used to reject the
// multigrid hierarchy outright: the whole run silently rode Jacobi-CG. Both
// multigrid solvers now pad the hierarchy's INDEX SPACE (never the design
// grid, loads, mass or any accounting: the padded nodes are permanently
// inactive) to the mg_pad_target shape (topopt/coarsen.hpp) whenever the
// unpadded grid would be rejected. Mode: 1 = AUTO (the default; grids that
// already coarsen are byte-identical to before), 0 = OFF (legacy rejection —
// tests use this to keep exercising the Jacobi fallback), 2 = FORCE (tests
// only: pad even a coarsenable control grid to prove the pad leaves the solve
// bit-identical). Thread-local, like the stagnation latch.
void fea_set_mg_parity_pad_mode(int mode);
int fea_mg_parity_pad_mode();

// ---------------------------------------------------------------------------
// ALGEBRAIC LEVEL-1 COARSENING (task: algebraic-level1-coarsening). OPT-IN,
// LIBRARY DEFAULT OFF.
//
// WHAT IT CHANGES. The matrix-free multigrid hierarchy's LEVEL 1 — today the
// trilinear halving of the fine grid — becomes an AGGREGATION of the fine
// operator, whose aggregates follow the structure rather than the grid. Levels
// 2.. are then aggregations of the assembled A1. Level 0 stays matrix-free and
// untouched, and A0 IS STILL NEVER ASSEMBLED: the aggregation streams its
// strength graph off the production element table, and A1 is formed by the same
// element-local Galerkin product the geometric path uses. PR 230 priced
// fine-level assembly at 20-35 GB at 8.44M DOF; this goes nowhere near it.
//
// WHY. PR 280 swept 25 configurations of the shipped V-cycle on the maintainer's
// real dilute field with ZERO convergences. PR 283 then measured the cause: the
// GEOMETRIC level-1 space captures 1.5954 % of the exact solution's energy there
// (99.2959 % on a healthy control), and every space below level 1 is a subspace
// of it — so no depth, smoothing or cycle change below level 1 can help. An
// algebraic level 1 captures 56.3293 % at a SMALLER coarse dimension.
//
// EXACTNESS. This is an ACCELERATOR-CLASS change, like recycling and GenEO and
// unlike the active-domain band. Only the coarse SPACES change: the Galerkin
// products, R = P^T and the bottom factorisation are the solver's own, so the
// cycle stays SPD and remains a valid CG preconditioner; and the outer FP64 CG's
// relative-residual test still defines convergence. A different coarse space can
// therefore change the ITERATION COUNT and the in-basin rounding of the
// converged field — never the answer, and never any gate's verdict logic. It is
// NOT bit-identical when it engages, so the arming evidence carries a gate table
// against a negative-control basin floor rather than a bit-parity claim (the
// 248 discipline).
//
// REFUSALS ARE FREE. Any decline — a non-scalar smoother, the coarsening control
// rejecting a level, the memory cap, a chain that never reaches the direct-solve
// cap — falls straight through to the geometric builder, which is unchanged.
constexpr bool kMgAlgebraicLevel1LibraryDefaultOn = false;
static_assert(!kMgAlgebraicLevel1LibraryDefaultOn,
              "the algebraic level-1 coarse space must ship LIBRARY-default "
              "OFF: reference runs never call configure_production_options and "
              "must stay byte-identical (THE ONE RULE)");
// Returns the previous value. Thread-local, like the parity-pad mode and the
// stagnation latch.
bool fea_set_mg_algebraic_level1(bool enable);
bool fea_mg_algebraic_level1_enabled();

// THE PER-SOLVE COARSE-GRID SWITCH (TO stage 5, section 4; ON by default, the
// maintainer's word 2026-11-28). Each multigrid solve starts on the halved
// (geometric) hierarchy; when, from its second 10-cycle window on, it is
// predicted to need 100 or more cycles still, the algebraic hierarchy (the
// part's own material, as above) is built beside it and the SAME solve restarts
// from its iterate on that one. A refused build leaves the solve exactly as it
// was. Decided from this solve's own residuals only (test K). Measured on 40
// reference solves: 889 s -> 129 s, no solve more than 5 % slower. Off: every
// solve takes the halved hierarchy alone, byte for byte as before the switch.
// Returns the previous value. Thread-local, like the parity-pad mode.
bool fea_set_mg_coarse_switch(bool enable);
bool fea_mg_coarse_switch_enabled();

// Observability for the LAST algebraic hierarchy build on this thread. All zero
// when the path never ran. `refused` with a non-empty reason means the build
// declined and the geometric hierarchy was used instead — the honest record of a
// fall-back, which run_info.json echoes.
struct MgAlgebraicLevel1Info {
  int fine_dofs = 0;
  int fine_nodes = 0;
  int aggregates = 0;
  int coarse_dim = 0;   // level-1 DOFs
  int levels = 0;       // total, including the matrix-free level 0
  double fine_nnz_per_row = 0.0;
  unsigned long long bytes = 0;  // what the algebraic path ADDS
  double setup_ms = 0.0;
  bool armed = false;
  bool refused = false;
  // A VALUE, not a pointer into solver state, so a caller can hold the struct
  // past the next build. Empty when nothing was refused.
  char refuse_reason[160] = {0};
  int level_count = 0;      // valid entries of level_dim
  int level_dim[16] = {0};  // level 1 first
};
MgAlgebraicLevel1Info fea_mg_algebraic_level1_info();
void fea_mg_reset_algebraic_level1_info();

// The DOF count of every level of the LAST matrix-free hierarchy built on this
// thread, finest first (entry 0 is the matrix-free fine level). Filled by BOTH
// the geometric and the algebraic builder, so a caller can price a V-cycle in
// DOF-WEIGHTED operator applies — the load-independent work currency — for
// either shape and compare them. Writes at most `cap` entries and returns the
// number of levels the hierarchy actually had (which may exceed `cap`).
// Observation only; no solver decision reads it.
int fea_mg_last_hierarchy_dims(int* out, int cap);

// ---------------------------------------------------------------------------
// KRYLOV SUBSPACE RECYCLING / DEFLATION (handoff 133). OPT-IN, DEFAULT OFF.
//
// WHY. Every MMA iteration solves a system that is a tiny perturbation of the
// previous one, and the solver today discards everything it learned: CG restarts
// from zero and re-discovers the same few slowly-converging error directions —
// in this codebase the near-rigid-body motions of the weakly-connected solid the
// near-void design-box regions produce (handoff 125: 4.5k-44k CG iterations per
// solve on the stand-class fixture). Recycling keeps a small, deterministically
// chosen subspace of exactly those directions between solves and removes them
// from CG's workload. Published in and for topology optimization: Wang, de
// Sturler & Paulino 2007 (IJNME 69:2441); Parks et al. 2006 (SISC 28:1651);
// Jonsthovel et al. 2012 (deflated PCG on high-contrast void composites); Gaul
// et al. 2013 (SIMAX 34:495 — recycling with a fixed subspace IS deflation, the
// equivalence this implementation's determinism rests on).
//
// WHAT. The recycle basis enters as an ADDITIVE coarse-space correction OUTSIDE
// the existing preconditioner:
//     M_rec^{-1} r  =  M^{-1} r  +  U E^{-1} (U^T r),     E = U^T A U,
// where M^{-1} is whichever preconditioner the chosen solve path already runs.
// The MG-carried, latched-Jacobi and build-rejected regimes therefore all keep
// their current preconditioner; recycling wraps whichever one runs. The basis is
// extracted from CG's own Lanczos/direction process (no extra matvecs) by a
// Rayleigh-Ritz over the union of the carried basis and a decimated sample of
// this solve's search directions, keeping the k smallest Ritz values of the
// pencil (A, D). The update rule is documented in full in src/fea/recycle.hpp.
//
// EXACTNESS. M^{-1} is SPD and U E^{-1} U^T is symmetric positive semi-definite
// for ANY U with SPD E, so M_rec^{-1} is SPD unconditionally. PCG with an SPD
// preconditioner converges to the true solution, and the stopping test is the
// unchanged relative residual ||b - A x|| / ||b|| <= tolerance on the unchanged
// recursively-updated r. A stale or useless recycle space can therefore cost
// ITERATIONS but can never change the answer: this changes the route, not the
// destination. (E is formed from exact FP64 matvecs; if it is not positive
// definite the basis is dropped and the solve runs exactly as it would without
// recycling.)
//
// MEASURED OUTCOME — READ BEFORE ENABLING (handoff 133). This helps a lot in one
// regime and HURTS in the other, and the split is structural, not a tuning
// accident:
//   * Jacobi-preconditioned solves (the latched-Jacobi / build-rejected design-box
//     regime, where 4.5k-44k-iteration solves live): 48.1% fewer CG iterations on
//     the production void-heavy ladder at k=16.
//   * V-cycle-preconditioned solves (healthy, coarsenable parts): a REGRESSION of
//     1.23x-2.07x across k in {8,16,24}. The additive correction lifts a deflated
//     mode's PRECONDITIONED eigenvalue by +1, which is what you want when M is weak
//     (the mode was near 0) and widens the spectrum when M is strong (it was
//     already near 1). Multigrid also makes the k setup matvecs a large share of a
//     ~65-iteration solve. Raising or lowering k does not fix either.
// The answer is unaffected in BOTH regimes (that is the point of the SPD form
// above): handoff 133 measured mean|drho| = 0.000000 and identical gate verdicts
// even in the modes that ran twice as slow. Production is therefore NOT armed;
// see the handoff for the measured arming path.
//
// SCOPE. Wired into the MATRIX-FREE solve paths only — fea_solve_cg_matfree and
// fea_solve_mgcg_matfree (including its Jacobi-CG fallback), i.e. every regime
// the production SolverKind::MultigridCG_Matfree can land in. The assembled
// fea_solve_cg / fea_solve_mgcg paths are untouched.
//
// DETERMINISM. Fixed k, fixed sample size, fixed traversal and accumulation
// order, unpivoted fixed-order Cholesky rank guard, cyclic-Jacobi eigensolver
// with a fixed sweep bound, index-tiebroken Ritz selection. No atomics inside
// the numerics, no randomness, no wall-clock. Two runs of a job produce
// bit-identical designs AND bit-identical residual histories.
//
// MEMORY. The carried basis is k float columns over the free DOFs: 4*k*n bytes
// (fea_krylov_recycle_bytes() reports the live figure). A solve that HARVESTS
// peaks at (k + 2k) float columns, since the sample keeps both p and A p.
//
// `fea_set_krylov_recycling` returns the previous enable state;
// `fea_set_krylov_recycle_dim` returns the previous k (k <= 0 restores the
// default). Configuration is process-global; the carried basis is thread-local
// and STICKY across solves, so the driver resets it at each run/rung boundary
// with fea_reset_krylov_recycle_space() — exactly the 127 latch's discipline. It
// is also dropped automatically whenever the free-DOF count changes.
bool fea_set_krylov_recycling(bool enable);
bool fea_krylov_recycling_enabled();
// WRAP-THE-V-CYCLE. false (the DEFAULT, and the ARMED production posture) applies
// the correction ONLY to the Jacobi-preconditioned loop; the multigrid MG-CG loop
// then constructs no session at all — no correction, no setup matvecs, no state
// touched — so a multigrid solve is byte-identical to a recycling-off one. true
// restores wrapping whichever preconditioner runs.
//
// This default is a MAINTAINER DECISION on handoff 133 §10, taken on the measured
// split above: recycling pays 45.4% on the Jacobi regime it targets and costs
// 1.23x-2.07x on the multigrid regime, and the mechanism (the +1 lift landing on
// modes a strong preconditioner already handles) is structural rather than
// tunable. Restricting to Jacobi keeps 94% of the win and makes the non-targeted
// regime an exact no-op — measured at 1.000x, to the digit, with zero setup
// matvecs. Do not flip this to true without re-running the multigrid regime table
// (core/tests/harness/recycle_probe.cpp mg) and landing new numbers.
bool fea_set_krylov_recycle_wrap_multigrid(bool enable);
bool fea_krylov_recycle_wrap_multigrid();
int fea_set_krylov_recycle_dim(int k);
int fea_krylov_recycle_dim();
// Rebuild the basis every `c`-th solve (c <= 0 means 1 = every solve; the
// bootstrap solve of a run always harvests regardless). MEASURED AND LEFT AT 1:
// handoff 133 found a 4-solve-old basis worth almost nothing (the void-regime CG
// cut collapsed 48.1% -> 2.7% and the run came out SLOWER than baseline, because
// the per-iteration correction is still paid in full while the basis no longer
// describes the operator). Rebuilding is nearly free — the harvest reuses the
// `A p` the CG loop already computed, so only the k setup matvecs and a small
// dense eigenproblem are charged. The knob exists so that result stays
// reproducible, not because a larger value is recommended.
int fea_set_krylov_recycle_cycle(int c);
int fea_krylov_recycle_cycle();
void fea_reset_krylov_recycle_space();
// Diagnostics: whether a basis is currently carried, its column count, and its
// live footprint in bytes (0 when none).
bool fea_krylov_recycle_space_active();
int fea_krylov_recycle_space_dim();
std::size_t fea_krylov_recycle_bytes();

// Per-voxel von Mises stress field, one value per grid cell (indexed like the
// grid, size grid.voxel_count()). Each solid voxel's value is the von Mises
// stress at its Hex8 element centroid, recovered from the displacement solution
// `sol` (as returned by fea_solve / fea_solve_cg) with the same material.
// Empty voxels receive 0. Material errors propagate from hex8_stress.
std::vector<double> fea_von_mises_field(const VoxelGrid& grid,
                                        double youngs_modulus, double poisson,
                                        const FeaSolution& sol);

// ---------------------------------------------------------------------------
// Persistent graded penalized solver (ROADMAP solver-perf profile).
//
// A SIMP optimization loop calls the graded fea_solve_cg once per iteration on a
// FIXED analysis grid / Poisson ratio / boundary conditions / load vector — only
// the per-voxel modulus E(rho) changes. The stateless fea_solve_cg therefore
// rebuilds the whole global stiffness (millions of triplets, a sparse sort) and
// re-forms the BC-reduced operator (sparse P K P^T products) on EVERY iteration,
// which profiling shows is ~40-50% of a 64^3 iteration.
//
// This object removes that redundancy: it assembles the BC-reduced, void-gated
// stiffness PATTERN once at construction, then on every solve() only rescales
// the cached matrix values in place (O(nnz), no triplet rebuild, no projection)
// and warm-starts the Jacobi-CG from the previous solve's field. The operator it
// solves is the same K_ff(E) that the graded fea_solve_cg builds, and CG stops on
// the same relative-residual tolerance, so the returned field matches fea_solve_cg
// within that tolerance.
//
// REQUIREMENT: homogeneous Dirichlet BCs (every bc.value == 0), which the SIMP
// pipeline always uses (clamps). With any prescribed non-zero displacement the
// reduced RHS depends on E and cannot be cached, so the constructor leaves the
// object unusable() and the caller must fall back to fea_solve_cg. Construction
// validates BC/load indices and material inputs exactly as fea_solve_cg and
// throws the same exceptions; a genuinely under-constrained system (no stiffness,
// or a load on a stiffness-free DOF) throws std::runtime_error from the first
// solve, matching the stateless void-gate.
class PenalizedSolver {
 public:
  PenalizedSolver(const VoxelGrid& grid, double poisson,
                  const std::vector<DirichletBC>& bcs,
                  const std::vector<NodalLoad>& loads);
  ~PenalizedSolver();
  PenalizedSolver(PenalizedSolver&&) noexcept;
  PenalizedSolver& operator=(PenalizedSolver&&) noexcept;
  PenalizedSolver(const PenalizedSolver&) = delete;
  PenalizedSolver& operator=(const PenalizedSolver&) = delete;

  // False when the BCs are not homogeneous (a prescribed non-zero displacement):
  // the caller must then use fea_solve_cg instead.
  bool usable() const;

  // Solve K_ff(E) u = f for the per-voxel modulus `youngs_per_voxel` (same
  // contract as the graded fea_solve_cg: size grid.voxel_count(), Empty entries
  // ignored, each solid entry must be > 0). Warm-starts from the previous solve
  // automatically. Throws std::invalid_argument on a size mismatch or a
  // non-positive solid modulus, std::runtime_error on CG non-convergence or an
  // under-constrained system.
  FeaSolution solve(const std::vector<double>& youngs_per_voxel,
                    double tolerance = 1e-8, int max_iterations = 0,
                    CgInfo* info = nullptr);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace topopt
