// Matrix-free global stiffness operator + matrix-free Jacobi-CG for the voxel
// FEA (handoff 077: matrix-free operator). The assembled sparse global K is what
// OOMs on large (design-box) grids; this computes the IDENTICAL linear system
// element-by-element WITHOUT ever assembling K.
//
// KEY: this translation unit is deliberately Eigen-FREE — it includes no Eigen
// header and constructs no sparse matrix. The ONLY dense storage representing K
// is the single 24x24 reference element stiffness Ke (576 doubles), independent
// of grid size (see fea_matfree_operator_storage_doubles). Every apply is a
// gather -> local 24x24 multiply -> scatter over the solid voxels, exploiting
// the regular grid where every element is the same unit cube: K(E) = E * Ke, so
// each element's contribution scales its reference block by the voxel modulus.
//
// The matrix-free CG mirrors fea_solve_cg exactly: same free-DOF numbering, same
// M3.1 void-DOF gate (resolved topologically — a free DOF survives iff it is
// touched by a solid element, which equals the assembled diagonal-zero test for
// strictly-positive moduli, as PenalizedSolver already relies on), same Jacobi
// (diagonal) preconditioner, and the same relative-residual stopping criterion
// and iteration algorithm Eigen's ConjugateGradient<DiagonalPreconditioner> uses
// — so it converges to the same displacement field. The assembled fea_solve_cg
// path is untouched; these are new, opt-in entry points.
//
// The element table (mf_build_elems), the element-by-element apply
// (mf_apply_full), the reduced void-gated system (mf_build_reduced) and the
// matrix-free Jacobi-CG (mf_cg_solve) live in fea_detail (declared in the
// internal fea_matfree.hpp) so the matrix-free MULTIGRID solver (multigrid.cpp)
// can reuse the identical apply, diagonal and void gate as its FINE level — it
// must not reimplement them.

#include "topopt/fea.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "fea_matfree.hpp"
#include "geneo.hpp"  // interface is Eigen-free; the provider TU links Eigen
#include "recycle.hpp"

#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace topopt {

namespace fea_detail {

namespace {
constexpr int kDof = Hex8Stiffness::kDof;  // 24

// AXPY over the 24 output DOFs: acc[r] += w * col[r] for r in [0,24), with acc and
// col contiguous. This is the SIMD-friendly restructuring of the element apply:
// the reference-block matvec y_r = sum_c Ke[r][c] ul[c] is accumulated COLUMN by
// column (fixed c, all r) instead of row-dot (fixed r, all c), so each step is a
// contiguous vertical AXPY with NO horizontal reduction. Because for each output r
// the terms are still summed in ascending-c order (one column per c), the result
// is BIT-FOR-BIT identical to the original row-dot loop — same terms, same order.
// A plain multiply+add (never a fused FMA) is used in every lane so the vector and
// scalar paths agree to the last bit and the 078 iteration-count parity is
// preserved without relying on the compiler's fp-contraction setting.
inline void axpy24(double* acc, double w, const double* col) {
#if defined(__ARM_NEON)
  // NEON: 2-wide doubles (the width the task calls out for Apple Silicon).
  const float64x2_t wv = vdupq_n_f64(w);
  for (int r = 0; r < kDof; r += 2) {
    float64x2_t a = vld1q_f64(acc + r);
    a = vaddq_f64(a, vmulq_f64(wv, vld1q_f64(col + r)));  // mul+add, no FMA
    vst1q_f64(acc + r, a);
  }
#elif defined(__SSE2__)
  // x86 proxy: SSE2 packed doubles, also 2-wide (matches NEON width) so the
  // on-device NEON behaviour is faithfully represented by the local measurement.
  const __m128d wv = _mm_set1_pd(w);
  for (int r = 0; r < kDof; r += 2) {
    __m128d a = _mm_loadu_pd(acc + r);
    a = _mm_add_pd(a, _mm_mul_pd(wv, _mm_loadu_pd(col + r)));  // mul+add, no FMA
    _mm_storeu_pd(acc + r, a);
  }
#else
  for (int r = 0; r < kDof; ++r) acc[r] += w * col[r];
#endif
}

// Column-major copy of the reference block: KeCM[c*24 + r] = Ke[r][c]. Built once
// per apply so the per-element loop reads whole columns of Ke contiguously (the
// AXPY operand above). 576 doubles, negligible next to the element loop.
inline void build_ke_colmajor(const Hex8Stiffness& Ke, double* KeCM) {
  for (int r = 0; r < kDof; ++r)
    for (int c = 0; c < kDof; ++c)
      KeCM[static_cast<std::size_t>(c) * kDof + r] = Ke.k[static_cast<std::size_t>(r) * kDof + c];
}

// Apply the reference block to ONE element: y[edof] += factor * (Ke * ul). Reads
// its 24 inputs from x by edof (gather), does the column-major AXPY into res, then
// scatters factor*res back into y. Bit-identical to the original per-element loop.
inline void apply_one_element(const MfElem& el, const double* KeCM,
                              const std::vector<double>& x,
                              std::vector<double>& y) {
  alignas(16) double ul[kDof];
  alignas(16) double res[kDof];
  for (int r = 0; r < kDof; ++r) {
    ul[r] = x[static_cast<std::size_t>(el.edof[r])];
    res[r] = 0.0;
  }
  for (int c = 0; c < kDof; ++c)
    axpy24(res, ul[c], &KeCM[static_cast<std::size_t>(c) * kDof]);
  for (int r = 0; r < kDof; ++r)
    y[static_cast<std::size_t>(el.edof[r])] += el.factor * res[r];
}

// --- SINGLE-PRECISION apply kernel (mixed-precision V-cycle, handoff 092) ------
//
// The FP32 twin of axpy24/apply_one_element, used ONLY inside the mixed-precision
// multigrid V-cycle (the preconditioner). The outer CG — residual, dot products,
// x/r/p, the convergence test — stays FP64 and drives the FP64 kernel above; this
// float kernel never touches the correctness-defining residual. Halving the bytes
// moved per element (24 float loads/stores vs 24 double) is the bandwidth win the
// task targets: the apply is memory-bound on x/y, and Ke stays in L1 either way.
//
// DETERMINISM is preserved exactly as in the FP64 kernel: the 8-colour partition
// still guarantees each node is written by exactly one element per colour, so a
// node's (<=8) contributions accumulate in strict colour order independent of
// thread count; within an element the terms sum in ascending-c order. Float add is
// non-associative, but the ORDER is fixed, so the result is bit-identical for 1 vs
// N threads and run-to-run. Plain mul+add (never FMA), matching axpy24, so no lane
// depends on the compiler's fp-contraction setting.
inline void axpy24_f32(float* acc, float w, const float* col) {
#if defined(__ARM_NEON)
  const float32x4_t wv = vdupq_n_f32(w);
  for (int r = 0; r < kDof; r += 4) {
    float32x4_t a = vld1q_f32(acc + r);
    a = vaddq_f32(a, vmulq_f32(wv, vld1q_f32(col + r)));  // mul+add, no FMA
    vst1q_f32(acc + r, a);
  }
#elif defined(__SSE2__)
  const __m128 wv = _mm_set1_ps(w);
  for (int r = 0; r < kDof; r += 4) {
    __m128 a = _mm_loadu_ps(acc + r);
    a = _mm_add_ps(a, _mm_mul_ps(wv, _mm_loadu_ps(col + r)));  // mul+add, no FMA
    _mm_storeu_ps(acc + r, a);
  }
#else
  for (int r = 0; r < kDof; ++r) acc[r] += w * col[r];
#endif
}

// Column-major FLOAT copy of the reference block: KeCM[c*24+r] = float(Ke[r][c]).
// The reference Ke is a geometric constant (576 doubles); rounding it to float once
// per apply is negligible and keeps the hot loop reading contiguous float columns.
inline void build_ke_colmajor_f32(const Hex8Stiffness& Ke, float* KeCM) {
  for (int r = 0; r < kDof; ++r)
    for (int c = 0; c < kDof; ++c)
      KeCM[static_cast<std::size_t>(c) * kDof + r] =
          static_cast<float>(Ke.k[static_cast<std::size_t>(r) * kDof + c]);
}

inline void apply_one_element_f32(const MfElem& el, const float* KeCM,
                                  const std::vector<float>& x,
                                  std::vector<float>& y) {
  alignas(16) float ul[kDof];
  alignas(16) float res[kDof];
  for (int r = 0; r < kDof; ++r) {
    ul[r] = x[static_cast<std::size_t>(el.edof[r])];
    res[r] = 0.0f;
  }
  for (int c = 0; c < kDof; ++c)
    axpy24_f32(res, ul[c], &KeCM[static_cast<std::size_t>(c) * kDof]);
  const float f = static_cast<float>(el.factor);
  for (int r = 0; r < kDof; ++r)
    y[static_cast<std::size_t>(el.edof[r])] += f * res[r];
}

// Apply the COMBINED cubic block to ONE element (multiscale production wiring —
// the PR 252 combined-block kernel shape, measured 2.4-2.7x the scalar apply
// against 3.3-3.8x for three separate accumulators, which spill the NEON
// register file). `Kcomb` is caller-provided 576-double scratch: the three
// column-major reference blocks are fused into ONE element block
// a*K_A + b*K_B + c*K_C (a streaming pass over three L1-resident 4.6 KB
// blocks), then the standard single-accumulator AXPY sweep runs — the same
// gather/scatter and y-write shape as apply_one_element, so the extra cost is
// the fuse plus the shared sweep, not three sweeps. The scatter carries factor
// 1 (the coefficients are already inside Kcomb).
inline void apply_one_cubic_combined(const MfCubElem& el, const double* KAcm,
                                     const double* KBcm, const double* KCcm,
                                     double* Kcomb,
                                     const std::vector<double>& x,
                                     std::vector<double>& y) {
  for (int t = 0; t < kDof * kDof; ++t)
    Kcomb[t] = el.a * KAcm[t] + el.b * KBcm[t] + el.c * KCcm[t];
  alignas(16) double ul[kDof];
  alignas(16) double res[kDof];
  for (int r = 0; r < kDof; ++r) {
    ul[r] = x[static_cast<std::size_t>(el.edof[r])];
    res[r] = 0.0;
  }
  for (int c = 0; c < kDof; ++c)
    axpy24(res, ul[c], &Kcomb[static_cast<std::size_t>(c) * kDof]);
  for (int r = 0; r < kDof; ++r)
    y[static_cast<std::size_t>(el.edof[r])] += res[r];
}

// Requested worker-thread count (0 = auto). Global, set once per run; the apply
// reads it. Determinism does NOT depend on it (colour partition), so it is a pure
// performance knob.
std::atomic<int> g_mf_threads{0};

// Minimum elements per worker chunk: below this a colour runs serially, since a
// chunk must carry enough work to amortise the (microsecond) pool dispatch. 1024
// elements is ~1 ms of apply work — comfortably above the wakeup cost — and keeps
// small grids from over-threading while letting moderate grids engage the pool.
constexpr int kMinElemsPerThread = 1024;

// Persistent fork-join worker pool for the element apply. Workers are spawned ONCE
// (lazily, and grown on demand) and reused across every apply of the whole solve —
// the thousands of matvecs a design-box optimise runs. (An earlier version spawned
// std::threads per apply; the repeated pthread stack mmap/join made 4 threads
// ~2x SLOWER than serial in-solve. A persistent pool woken by a condition variable
// costs microseconds per dispatch.) Determinism is unaffected: which worker runs
// which contiguous chunk of a colour never changes the result (a colour's elements
// share no node). Assumes applies are not issued concurrently from multiple
// threads — true for the single optimise loop that drives the solver.
class ApplyPool {
 public:
  static ApplyPool& instance() {
    static ApplyPool p;
    return p;
  }

  // Run body(lo,hi) over [begin,end) split into `n` contiguous chunks (chunk 0 on
  // the calling thread, the rest on workers); block until all chunks finish.
  void run(int n, int begin, int end,
           const std::function<void(int, int)>& body) {
    const int total = end - begin;
    if (total <= 0) return;
    if (n <= 1) { body(begin, end); return; }
    ensure(n - 1);
    const int chunk = (total + n - 1) / n;
    {
      std::unique_lock<std::mutex> lk(mu_);
      body_ = &body;
      begin_ = begin; end_ = end; chunk_ = chunk;
      active_workers_ = n - 1;
      remaining_ = n - 1;
      ++gen_;
    }
    cv_work_.notify_all();
    body(begin, std::min(end, begin + chunk));  // calling thread does chunk 0
    std::unique_lock<std::mutex> lk(mu_);
    cv_done_.wait(lk, [this] { return remaining_ == 0; });
  }

  ~ApplyPool() {
    {
      std::unique_lock<std::mutex> lk(mu_);
      stop_ = true;
      ++gen_;
    }
    cv_work_.notify_all();
    for (std::thread& t : workers_)
      if (t.joinable()) t.join();
  }

 private:
  void ensure(int want_workers) {
    // Only the calling (main) thread grows the pool, and never during a dispatch,
    // so no lock is needed against the workers here.
    while (static_cast<int>(workers_.size()) < want_workers) {
      const int id = static_cast<int>(workers_.size());
      workers_.emplace_back([this, id] { worker_loop(id); });
    }
  }

  void worker_loop(int id) {
    long seen = 0;
    for (;;) {
      const std::function<void(int, int)>* body;
      int begin, end, chunk;
      {
        std::unique_lock<std::mutex> lk(mu_);
        cv_work_.wait(lk, [this, seen] { return stop_ || gen_ != seen; });
        if (stop_) return;
        seen = gen_;
        if (id >= active_workers_) continue;  // idle this round
        body = body_; begin = begin_; end = end_; chunk = chunk_;
      }
      const int lo = begin + (id + 1) * chunk;  // worker id handles chunk id+1
      const int hi = std::min(end, lo + chunk);
      if (lo < hi) (*body)(lo, hi);
      {
        std::unique_lock<std::mutex> lk(mu_);
        if (--remaining_ == 0) cv_done_.notify_one();
      }
    }
  }

  std::mutex mu_;
  std::condition_variable cv_work_, cv_done_;
  std::vector<std::thread> workers_;
  const std::function<void(int, int)>* body_ = nullptr;
  int begin_ = 0, end_ = 0, chunk_ = 0;
  int active_workers_ = 0;
  int remaining_ = 0;
  long gen_ = 0;
  bool stop_ = false;
};

// Run body over [begin,end) split for `nthreads`, honouring the min-work threshold.
inline void parallel_ranges(int begin, int end, int nthreads,
                            const std::function<void(int, int)>& body) {
  const int n = end - begin;
  if (n <= 0) return;
  int t = nthreads;
  if (t < 1) t = 1;
  if (t > 1) t = std::min(t, (n + kMinElemsPerThread - 1) / kMinElemsPerThread);
  if (t <= 1) { body(begin, end); return; }
  ApplyPool::instance().run(t, begin, end, body);
}
}  // namespace

int mf_set_thread_count(int n) { return g_mf_threads.exchange(n); }
// The SETTING as stored (0 = all hardware threads), for fea_current_solver_settings.
int mf_thread_count_setting() {
  if (const SolverSettings* o = mf_settings_override()) return o->matfree_threads;
  return g_mf_threads.load();
}

void mf_parallel_ranges(int begin, int end, int min_per_thread,
                        const std::function<void(int, int)>& body) {
  const int n = end - begin;
  if (n <= 0) return;
  int t = mf_thread_count();
  if (t < 1) t = 1;
  const int floor_work = min_per_thread > 0 ? min_per_thread : 1;
  if (t > 1) t = std::min(t, (n + floor_work - 1) / floor_work);
  if (t <= 1) { body(begin, end); return; }
  ApplyPool::instance().run(t, begin, end, body);
}

// Galerkin block cache toggle (handoff 090). Opt-in, DEFAULT OFF, so the
// pre-090 build path is what runs unless a caller asks for the cache.
namespace {
std::atomic<bool> g_mf_galerkin_block_cache{false};
}
bool mf_set_galerkin_block_cache(bool enable) {
  return g_mf_galerkin_block_cache.exchange(enable);
}
bool mf_galerkin_block_cache_enabled() {
  if (const SolverSettings* o = mf_settings_override()) return o->galerkin_block_cache;
  return g_mf_galerkin_block_cache.load();
}

// Mixed-precision V-cycle toggle (handoff 092). Opt-in, DEFAULT OFF: the FP64
// matrix-free multigrid path is what runs — byte-identical, 078 parity intact —
// unless a caller asks for the single-precision V-cycle.
namespace {
std::atomic<bool> g_mf_mixed_precision{false};
}
bool mf_set_mixed_precision(bool enable) {
  return g_mf_mixed_precision.exchange(enable);
}
bool mf_mixed_precision_enabled() {
  if (const SolverSettings* o = mf_settings_override()) return o->mixed_precision;
  return g_mf_mixed_precision.load();
}

// Matrix-free cubic-lattice routing toggle (multiscale production wiring).
// Opt-in, LIBRARY DEFAULT OFF: fea_solve_cg_lattice keeps its assembled
// Jacobi-CG path byte-for-byte unless a caller (production) arms the route.
namespace {
std::atomic<bool> g_mf_cubic_lattice{false};
}
bool mf_set_cubic_lattice(bool enable) {
  return g_mf_cubic_lattice.exchange(enable);
}
bool mf_cubic_lattice_enabled() {
  if (const SolverSettings* o = mf_settings_override()) return o->cubic_lattice;
  return g_mf_cubic_lattice.load();
}

// External additive preconditioner hook (matrix-free GenEO two-level, phase 2).
// DEFAULT EMPTY => byte-identical: mf_cg_solve never enters the hook branch. Guarded
// by g_mf_precond_hook_installed so the hot loop pays a single relaxed atomic load,
// not a std::function copy, per solve. The std::function itself is guarded by its
// own mutex only at set time (rare); reads happen between solves in the intended
// single-driver usage, matching the other thread-global matrix-free toggles.
namespace {
std::mutex g_mf_precond_hook_mu;
MfPrecondHook g_mf_precond_hook;
std::atomic<bool> g_mf_precond_hook_installed{false};
}  // namespace

MfPrecondHook mf_set_precond_hook(MfPrecondHook hook) {
  std::lock_guard<std::mutex> lk(g_mf_precond_hook_mu);
  MfPrecondHook prev = std::move(g_mf_precond_hook);
  g_mf_precond_hook = std::move(hook);
  g_mf_precond_hook_installed.store(static_cast<bool>(g_mf_precond_hook));
  return prev;
}
bool mf_precond_hook_installed() {
  return g_mf_precond_hook_installed.load();
}

// E-01: the per-solve SolverSettings, on the solving thread only (the worker
// pool never reads a switch: every caller reads mf_thread_count() and passes
// the count down).
namespace {
thread_local const SolverSettings* g_settings_override = nullptr;
}
const SolverSettings* mf_settings_override() { return g_settings_override; }
SolverSettingsScope::SolverSettingsScope(const SolverSettings& s)
    : prev_(g_settings_override) {
  g_settings_override = &s;
}
SolverSettingsScope::~SolverSettingsScope() { g_settings_override = prev_; }

int mf_thread_count() {
  const SolverSettings* o = mf_settings_override();
  int n = o != nullptr ? o->matfree_threads : g_mf_threads.load();
  if (n <= 0) {
    n = static_cast<int>(std::thread::hardware_concurrency());
    if (n <= 0) n = 1;
  }
  return n;
}

// Build the solid-element table (edof + factor), SORTED BY COLOUR. `elem_youngs`
// selects the graded path (factor = per-voxel modulus, validated > 0) when
// non-null; otherwise the uniform path (factor = 1, the modulus baked into Ke).
// The elements are emitted colour 0..7 (colour = parity of i,j,k), each colour in
// grid-scan order, so the apply can process one colour at a time. `color_offsets`,
// if given, receives the kNumColors+1 range delimiters.
std::vector<MfElem> mf_build_elems(const VoxelGrid& grid,
                                   const std::vector<double>* elem_youngs,
                                   const char* who,
                                   std::vector<int>* color_offsets,
                                   const std::vector<char>* active_mask) {
  if (elem_youngs != nullptr && elem_youngs->size() != grid.voxel_count())
    throw std::invalid_argument(
        std::string(who) + ": per-voxel modulus vector size != voxel_count");
  if (active_mask != nullptr && active_mask->size() != grid.voxel_count())
    throw std::invalid_argument(
        std::string(who) + ": active-domain mask size != voxel_count");

  // Bucket by colour in grid-scan order (validating graded moduli as we go), then
  // concatenate colour 0..7. Two passes would re-scan; one pass into 8 buckets
  // keeps a single grid traversal and preserves scan order within each colour.
  std::vector<MfElem> buckets[kNumColors];
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        if (!grid.solid(i, j, k)) continue;
        // ACTIVE DOMAIN: an out-of-band solid voxel contributes no element. The
        // skip happens BEFORE the modulus validation, so a masked-out voxel's
        // modulus is never read — the mask, not the field, decides what exists.
        if (active_mask != nullptr &&
            (*active_mask)[grid.index(i, j, k)] == 0)
          continue;
        MfElem el;
        if (elem_youngs != nullptr) {
          el.factor = (*elem_youngs)[grid.index(i, j, k)];
          if (!(el.factor > 0.0))
            throw std::invalid_argument(
                std::string(who) +
                ": per-voxel Young's modulus must be > 0 on a solid voxel");
        }
        const std::array<int, 8> en = fea_element_nodes(grid, i, j, k);
        for (int a = 0; a < 8; ++a)
          for (int c = 0; c < 3; ++c) el.edof[3 * a + c] = 3 * en[a] + c;
        const int color = (i & 1) | ((j & 1) << 1) | ((k & 1) << 2);
        buckets[color].push_back(el);
      }

  std::vector<MfElem> elems;
  elems.reserve(grid.solid_count());
  if (color_offsets) color_offsets->assign(kNumColors + 1, 0);
  for (int color = 0; color < kNumColors; ++color) {
    if (color_offsets) (*color_offsets)[color] = static_cast<int>(elems.size());
    elems.insert(elems.end(), buckets[color].begin(), buckets[color].end());
  }
  if (color_offsets) (*color_offsets)[kNumColors] = static_cast<int>(elems.size());
  return elems;
}

// Build the CUBIC element table (edof + the three coefficients), SORTED BY
// COLOUR with the same parity rule and grid-scan order as mf_build_elems. A
// solid voxel joins iff lattice.mask[e] != 0 (and the Active Domain mask, when
// given, admits it — the skip applies BEFORE any array read, mirroring
// mf_build_elems). Each voxel's triplet is validated by the SAME admissibility
// rule as the assembled hex8_stiffness_cubic path.
std::vector<MfCubElem> mf_build_cubic_elems(const VoxelGrid& grid,
                                            const MfLatticeArrays& lattice,
                                            const char* who,
                                            std::vector<int>* color_offsets,
                                            const std::vector<char>* active_mask) {
  const std::size_t nv = grid.voxel_count();
  if (!lattice.present() || lattice.c11 == nullptr || lattice.c12 == nullptr ||
      lattice.c44 == nullptr)
    throw std::invalid_argument(
        std::string(who) + ": lattice arrays must all be present");
  if (lattice.mask->size() != nv || lattice.c11->size() != nv ||
      lattice.c12->size() != nv || lattice.c44->size() != nv)
    throw std::invalid_argument(
        std::string(who) + ": a per-voxel lattice array size != voxel_count");
  if (active_mask != nullptr && active_mask->size() != nv)
    throw std::invalid_argument(
        std::string(who) + ": active-domain mask size != voxel_count");

  std::vector<MfCubElem> buckets[kNumColors];
  for (int k = 0; k < grid.nz; ++k)
    for (int j = 0; j < grid.ny; ++j)
      for (int i = 0; i < grid.nx; ++i) {
        if (!grid.solid(i, j, k)) continue;
        const std::size_t e = grid.index(i, j, k);
        if (active_mask != nullptr && (*active_mask)[e] == 0) continue;
        if ((*lattice.mask)[e] == 0) continue;
        MfCubElem el;
        el.a = (*lattice.c11)[e];
        el.b = (*lattice.c12)[e];
        el.c = (*lattice.c44)[e];
        hex8_cubic_validate(el.a, el.b, el.c, who);
        const std::array<int, 8> en = fea_element_nodes(grid, i, j, k);
        for (int a = 0; a < 8; ++a)
          for (int c = 0; c < 3; ++c) el.edof[3 * a + c] = 3 * en[a] + c;
        const int color = (i & 1) | ((j & 1) << 1) | ((k & 1) << 2);
        buckets[color].push_back(el);
      }

  std::vector<MfCubElem> elems;
  if (color_offsets) color_offsets->assign(kNumColors + 1, 0);
  for (int color = 0; color < kNumColors; ++color) {
    if (color_offsets) (*color_offsets)[color] = static_cast<int>(elems.size());
    elems.insert(elems.end(), buckets[color].begin(), buckets[color].end());
  }
  if (color_offsets) (*color_offsets)[kNumColors] = static_cast<int>(elems.size());
  return elems;
}

// y = K x over the full global stiffness, COLOUR by COLOUR in fixed order 0..7.
// Within a colour no two elements share a node, so the colour's elements are
// apply'd in parallel (parallel_ranges) with NO races and NO order dependence —
// each node is written by exactly one element per colour, and the (up to 8)
// contributions to a node accumulate strictly in colour order. The result is thus
// bit-identical for any thread count. `x`/`y` are full ndof vectors; `y` is zeroed
// then accumulated.
void mf_apply_full(const std::vector<MfElem>& elems,
                   const std::vector<int>& color_offsets, const Hex8Stiffness& Ke,
                   const std::vector<double>& x, std::vector<double>& y) {
  std::fill(y.begin(), y.end(), 0.0);
  alignas(16) double KeCM[static_cast<std::size_t>(kDof) * kDof];
  build_ke_colmajor(Ke, KeCM);
  const int nthreads = mf_thread_count();
  // One std::function for the whole apply (all colours use the same body; only the
  // [lo,hi) range differs), so the per-colour dispatch never re-allocates it.
  const std::function<void(int, int)> body = [&](int lo, int hi) {
    for (int i = lo; i < hi; ++i)
      apply_one_element(elems[static_cast<std::size_t>(i)], KeCM, x, y);
  };
  for (int color = 0; color < kNumColors; ++color) {
    const int b = color_offsets[static_cast<std::size_t>(color)];
    const int e = color_offsets[static_cast<std::size_t>(color) + 1];
    parallel_ranges(b, e, nthreads, body);
  }
}

// The cubic pass: y += (a*K_A + b*K_B + c*K_C) x per cubic element (NOT zeroed
// — call after mf_apply_full). Combined-block kernel, colour-by-colour on the
// shared worker pool; the per-chunk Kcomb scratch lives on the worker stack, so
// the pass is race-free and bit-identical for any thread count by the same
// colour-partition argument as the scalar apply.
void mf_apply_cubic_add(const std::vector<MfCubElem>& elems,
                        const std::vector<int>& color_offsets,
                        const Hex8Stiffness& KA, const Hex8Stiffness& KB,
                        const Hex8Stiffness& KC, const std::vector<double>& x,
                        std::vector<double>& y) {
  alignas(16) double KAcm[static_cast<std::size_t>(kDof) * kDof];
  alignas(16) double KBcm[static_cast<std::size_t>(kDof) * kDof];
  alignas(16) double KCcm[static_cast<std::size_t>(kDof) * kDof];
  build_ke_colmajor(KA, KAcm);
  build_ke_colmajor(KB, KBcm);
  build_ke_colmajor(KC, KCcm);
  const int nthreads = mf_thread_count();
  const std::function<void(int, int)> body = [&](int lo, int hi) {
    alignas(16) double Kcomb[static_cast<std::size_t>(kDof) * kDof];
    for (int i = lo; i < hi; ++i)
      apply_one_cubic_combined(elems[static_cast<std::size_t>(i)], KAcm, KBcm,
                               KCcm, Kcomb, x, y);
  };
  for (int color = 0; color < kNumColors; ++color) {
    const int b = color_offsets[static_cast<std::size_t>(color)];
    const int e = color_offsets[static_cast<std::size_t>(color) + 1];
    parallel_ranges(b, e, nthreads, body);
  }
}

// B-06: y = K x in the REDUCED system through `g2r` (global DOF -> kept id, the
// spare slot ng for a fixed or void DOF). Same element order, colours, threading
// and per-element arithmetic as mf_apply_full, so every kept y entry receives the
// same terms in the same order: bit-identical to the full-length path, for any
// thread count. x and y are ng+1 long; x[ng] must be 0; y[ng] collects the
// discarded fixed-DOF terms.
void mf_apply_reduced(const std::vector<MfElem>& elems,
                      const std::vector<int>& color_offsets, const Hex8Stiffness& Ke,
                      const std::vector<int>& g2r, const std::vector<double>& x,
                      std::vector<double>& y) {
  std::fill(y.begin(), y.end(), 0.0);
  alignas(16) double KeCM[static_cast<std::size_t>(kDof) * kDof];
  build_ke_colmajor(Ke, KeCM);
  const int nthreads = mf_thread_count();
  const std::function<void(int, int)> body = [&](int lo, int hi) {
    alignas(16) double ul[kDof];
    alignas(16) double res[kDof];
    int q[kDof];
    for (int i = lo; i < hi; ++i) {
      const MfElem& el = elems[static_cast<std::size_t>(i)];
      for (int r = 0; r < kDof; ++r) {
        q[r] = g2r[static_cast<std::size_t>(el.edof[r])];
        ul[r] = x[static_cast<std::size_t>(q[r])];
        res[r] = 0.0;
      }
      for (int c = 0; c < kDof; ++c)
        axpy24(res, ul[c], &KeCM[static_cast<std::size_t>(c) * kDof]);
      for (int r = 0; r < kDof; ++r)
        y[static_cast<std::size_t>(q[r])] += el.factor * res[r];
    }
  };
  for (int color = 0; color < kNumColors; ++color) {
    const int b = color_offsets[static_cast<std::size_t>(color)];
    const int e = color_offsets[static_cast<std::size_t>(color) + 1];
    parallel_ranges(b, e, nthreads, body);
  }
}

// Process-global operator-apply counter (task 2026-08-02-iteration-phase-
// timing). Defined here, beside the ONE apply every matrix-free caller routes
// through, so no caller can add work the counter misses. Plain long long, not
// atomic: a production run drives its solves from one thread (the same
// assumption the Krylov recycle space and the GenEO basis already make) and an
// atomic increment on the hot apply would be a cost the instrument imposes on
// what it measures. The apply's own worker pool is unaffected — the bump happens
// once per apply, outside the threaded kernel.
long long g_mf_matvecs = 0;

void MatfreeReduced::apply_kgg_raw(const double* xg, double* yg) const {
  ++g_mf_matvecs;
  if (!g2r.empty()) {  // B-06: the reduced-system apply (see MatfreeReduced::g2r)
    std::copy(xg, xg + ng, xr.begin());
    xr[static_cast<std::size_t>(ng)] = 0.0;
    mf_apply_reduced(elems, color_offsets, Ke, g2r, xr, yr);
    std::copy(yr.begin(), yr.begin() + ng, yg);
    return;
  }
  std::fill(xfull.begin(), xfull.end(), 0.0);
  for (int k = 0; k < ng; ++k)
    xfull[static_cast<std::size_t>(kept_global[static_cast<std::size_t>(k)])] =
        xg[static_cast<std::size_t>(k)];
  mf_apply_full(elems, color_offsets, Ke, xfull, yfull);
  if (has_cubic)
    mf_apply_cubic_add(cub_elems, cub_color_offsets, KA, KB, KC, xfull, yfull);
  if (!springs.empty()) mf_apply_springs(springs, xfull.data(), yfull.data());
  // yg is fully overwritten (every kept DOF is written), so no pre-zero needed.
  for (int k = 0; k < ng; ++k)
    yg[static_cast<std::size_t>(k)] =
        yfull[static_cast<std::size_t>(kept_global[static_cast<std::size_t>(k)])];
}

// Single-precision twin of mf_apply_full: y = K x over the full stiffness, FP32,
// colour by colour in the SAME fixed order 0..7 with the SAME race-free threading,
// so it is bit-identical for any thread count (see axpy24_f32). Used only by the
// mixed-precision V-cycle.
void mf_apply_full_f32(const std::vector<MfElem>& elems,
                       const std::vector<int>& color_offsets,
                       const Hex8Stiffness& Ke, const std::vector<float>& x,
                       std::vector<float>& y) {
  std::fill(y.begin(), y.end(), 0.0f);
  alignas(16) float KeCM[static_cast<std::size_t>(kDof) * kDof];
  build_ke_colmajor_f32(Ke, KeCM);
  const int nthreads = mf_thread_count();
  const std::function<void(int, int)> body = [&](int lo, int hi) {
    for (int i = lo; i < hi; ++i)
      apply_one_element_f32(elems[static_cast<std::size_t>(i)], KeCM, x, y);
  };
  for (int color = 0; color < kNumColors; ++color) {
    const int b = color_offsets[static_cast<std::size_t>(color)];
    const int e = color_offsets[static_cast<std::size_t>(color) + 1];
    parallel_ranges(b, e, nthreads, body);
  }
}

// Raw FP32 reduced matvec yg[0..ng) = K_gg xg[0..ng), driven off contiguous float
// storage with NO marshalling copies (the mixed-precision V-cycle reuses the
// caller's float buffers across iterations). Full-length float scratch is sized
// lazily on first use, so the FP64 path pays nothing for it.
void MatfreeReduced::apply_kgg_raw_f32(const float* xg, float* yg) const {
  // Tripwire: the FP32 kernel carries no cubic pass. solve_mgcg_matfree guards
  // the mixed-precision V-cycle off on cubic systems, so this is unreachable in
  // production; a future caller wiring FP32 onto a cubic operator must extend
  // the kernel, not silently drop the cubic terms.
  if (has_cubic)
    throw std::logic_error(
        "MatfreeReduced::apply_kgg_raw_f32: FP32 apply has no cubic pass");
  ++g_mf_matvecs;  // the FP32 V-cycle apply is real operator work too
  if (xfull_f.size() != static_cast<std::size_t>(ndof)) {
    xfull_f.assign(static_cast<std::size_t>(ndof), 0.0f);
    yfull_f.assign(static_cast<std::size_t>(ndof), 0.0f);
  }
  std::fill(xfull_f.begin(), xfull_f.end(), 0.0f);
  for (int k = 0; k < ng; ++k)
    xfull_f[static_cast<std::size_t>(kept_global[static_cast<std::size_t>(k)])] =
        xg[static_cast<std::size_t>(k)];
  mf_apply_full_f32(elems, color_offsets, Ke, xfull_f, yfull_f);
  if (!springs.empty()) mf_apply_springs(springs, xfull_f.data(), yfull_f.data());
  for (int k = 0; k < ng; ++k)
    yg[static_cast<std::size_t>(k)] =
        yfull_f[static_cast<std::size_t>(kept_global[static_cast<std::size_t>(k)])];
}

void MatfreeReduced::apply_kgg(const std::vector<double>& xg,
                               std::vector<double>& yg) const {
  yg.resize(static_cast<std::size_t>(ng));
  apply_kgg_raw(xg.data(), yg.data());
}

// TO stage 5, section 7 (the failure notice): the place of the last failed
// matrix-free solve. Set only where a solve gives up; cleared as every solve's
// reduced system is built (mf_build_reduced, below) and when taken.
thread_local FailurePlace g_failure_place;

// The area a failed solve's remaining error sits in: the residual of the iterate
// it gave up on, summed per node (squared); the nodes in its top 1 % joined into
// 26-connected clusters; the box (one voxel of margin, inside the grid) of the
// cluster holding the most of it. On a part held weakly in one area, that is the
// area: a near-free motion there is what the iteration cannot settle, and the
// residual it leaves sits where that motion is resisted.
FailurePlace mf_stall_place_from_residual(const VoxelGrid& grid,
                                          const MatfreeReduced& m,
                                          const double* r) {
  FailurePlace p;
  const int ng = m.ng;
  if (ng <= 0 || r == nullptr ||
      static_cast<int>(m.kept_global.size()) < ng)
    return p;
  const std::size_t nnx = static_cast<std::size_t>(grid.nx) + 1;
  const std::size_t nny = static_cast<std::size_t>(grid.ny) + 1;
  const std::size_t nnz = static_cast<std::size_t>(grid.nz) + 1;
  const std::size_t nn = nnx * nny * nnz;
  std::vector<double> rn(nn, 0.0);
  for (int k = 0; k < ng; ++k) {
    const std::size_t node =
        static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(k)]) / 3;
    const double v = r[k];
    if (node < nn && std::isfinite(v)) rn[node] += v * v;
  }
  std::vector<double> vals;
  for (const double v : rn)
    if (v > 0.0) vals.push_back(v);
  if (vals.empty()) return p;
  const std::size_t q = vals.size() - 1 - vals.size() / 100;  // the 99th percentile
  std::nth_element(vals.begin(), vals.begin() + static_cast<std::ptrdiff_t>(q),
                   vals.end());
  const double thr = vals[q];
  auto hot = [&](std::size_t n) { return rn[n] > 0.0 && rn[n] >= thr; };
  std::vector<char> seen(nn, 0);
  std::vector<std::size_t> queue;
  double best = -1.0;
  long long blo[3] = {0, 0, 0}, bhi[3] = {0, 0, 0};
  for (std::size_t s0 = 0; s0 < nn; ++s0) {
    if (seen[s0] || !hot(s0)) continue;
    seen[s0] = 1;
    queue.assign(1, s0);
    double sum = 0.0;
    long long lo[3] = {LLONG_MAX, LLONG_MAX, LLONG_MAX}, hi[3] = {-1, -1, -1};
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
      const std::size_t n = queue[qi];
      const long long c[3] = {static_cast<long long>(n % nnx),
                              static_cast<long long>((n / nnx) % nny),
                              static_cast<long long>(n / (nnx * nny))};
      sum += rn[n];
      for (int d = 0; d < 3; ++d) {
        lo[d] = std::min(lo[d], c[d]);
        hi[d] = std::max(hi[d], c[d]);
      }
      for (long long dz = -1; dz <= 1; ++dz)
        for (long long dy = -1; dy <= 1; ++dy)
          for (long long dx = -1; dx <= 1; ++dx) {
            const long long a = c[0] + dx, b = c[1] + dy, cc = c[2] + dz;
            if (a < 0 || b < 0 || cc < 0 || a >= static_cast<long long>(nnx) ||
                b >= static_cast<long long>(nny) || cc >= static_cast<long long>(nnz))
              continue;
            const std::size_t f = (static_cast<std::size_t>(cc) * nny +
                                   static_cast<std::size_t>(b)) * nnx +
                                  static_cast<std::size_t>(a);
            if (!seen[f] && hot(f)) {
              seen[f] = 1;
              queue.push_back(f);
            }
          }
    }
    if (sum > best) {
      best = sum;
      for (int d = 0; d < 3; ++d) { blo[d] = lo[d]; bhi[d] = hi[d]; }
    }
  }
  const double o[3] = {grid.origin.x, grid.origin.y, grid.origin.z};
  const long long nmax[3] = {grid.nx, grid.ny, grid.nz};
  for (int d = 0; d < 3; ++d) {
    p.lo[d] = o[d] + static_cast<double>(std::max(0LL, blo[d] - 1)) * grid.spacing;
    p.hi[d] = o[d] + static_cast<double>(std::min(nmax[d], bhi[d] + 1)) * grid.spacing;
  }
  p.has_box = true;
  return p;
}

// The same, from the iterate x (ng long): r = rg - K x, one apply. The matvec
// counter is put back, so a failed solve's records read as they did before.
FailurePlace mf_stall_place(const VoxelGrid& grid, const MatfreeReduced& m,
                            const double* x) {
  const int ng = m.ng;
  if (ng <= 0 || x == nullptr || static_cast<int>(m.rg.size()) < ng) return {};
  std::vector<double> r(static_cast<std::size_t>(ng));
  const long long mv = g_mf_matvecs;
  m.apply_kgg_raw(x, r.data());
  g_mf_matvecs = mv;
  for (int k = 0; k < ng; ++k)
    r[static_cast<std::size_t>(k)] =
        m.rg[static_cast<std::size_t>(k)] - r[static_cast<std::size_t>(k)];
  return mf_stall_place_from_residual(grid, m, r.data());
}

// Build the matrix-free reduced system. Mirrors assemble_reduced + the M3.1 gate
// (void_dof_survivors) but without ever assembling a sparse matrix. On a void-gate
// rejection it sets `*info` (converged=false, 0 iterations) and throws, matching
// solve_reduced_cg's behaviour.
MatfreeReduced mf_build_reduced(const VoxelGrid& grid, double youngs_modulus,
                                double poisson,
                                const std::vector<DirichletBC>& bcs,
                                const std::vector<NodalLoad>& loads,
                                const std::vector<double>* elem_youngs,
                                const char* who, CgInfo* info,
                                const std::vector<char>* active_mask,
                                const MfLatticeArrays* lattice) {
  g_failure_place = FailurePlace{};  // TO stage 5, section 7: a new solve
  const int num_nodes = fea_node_count(grid);
  const int ndof = 3 * num_nodes;

  MatfreeReduced m;
  m.ndof = ndof;
  m.Ke = hex8_stiffness(elem_youngs != nullptr ? 1.0 : youngs_modulus, poisson,
                        grid.spacing);
  const bool with_lattice = lattice != nullptr && lattice->present();
  if (with_lattice) {
    if (elem_youngs == nullptr)
      throw std::invalid_argument(
          std::string(who) + ": the lattice build requires per-voxel moduli");
    if (lattice->mask->size() != grid.voxel_count())
      throw std::invalid_argument(
          std::string(who) + ": lattice mask size != voxel_count");
    // The iso list must SKIP latticed voxels (their scalar modulus is never
    // read — fea_solve_cg_lattice's contract, where analyze.cpp leaves 0
    // there). Mechanically that is the same "contributes no element" skip the
    // Active Domain mask performs, so compose the two into one derived mask.
    std::vector<char> iso_admit(grid.voxel_count(), 1);
    for (std::size_t e = 0; e < iso_admit.size(); ++e) {
      const bool active = active_mask == nullptr || (*active_mask)[e] != 0;
      iso_admit[e] = (active && (*lattice->mask)[e] == 0) ? 1 : 0;
    }
    m.elems = mf_build_elems(grid, elem_youngs, who, &m.color_offsets,
                             &iso_admit);
    m.cub_elems = mf_build_cubic_elems(grid, *lattice, who,
                                       &m.cub_color_offsets, active_mask);
    m.has_cubic = !m.cub_elems.empty();
    if (m.has_cubic)
      hex8_cubic_reference_blocks(grid.spacing, m.KA, m.KB, m.KC);
  } else {
    m.elems =
        mf_build_elems(grid, elem_youngs, who, &m.color_offsets, active_mask);
  }
  // Dirichlet BCs -> fixed mask + prescribed field up (validate indices).
  std::vector<char> fixed(static_cast<std::size_t>(ndof), 0);
  m.up.assign(static_cast<std::size_t>(ndof), 0.0);
  bool nonzero_bc = false;
  for (const DirichletBC& bc : bcs) {
    if (bc.spring > 0.0) continue;  // a bearing spring, resolved below (REAL BOLTS)
    if (bc.node < 0 || bc.node >= num_nodes || bc.component < 0 ||
        bc.component > 2)
      throw std::invalid_argument(std::string(who) + ": BC index out of range");
    const int dof = 3 * bc.node + bc.component;
    fixed[static_cast<std::size_t>(dof)] = 1;
    m.up[static_cast<std::size_t>(dof)] = bc.value;
    if (bc.value != 0.0) nonzero_bc = true;
  }

  // Load vector (validate indices).
  std::vector<double> f(static_cast<std::size_t>(ndof), 0.0);
  for (const NodalLoad& l : loads) {
    if (l.node < 0 || l.node >= num_nodes || l.component < 0 || l.component > 2)
      throw std::invalid_argument(std::string(who) + ": load index out of range");
    f[static_cast<std::size_t>(3 * l.node + l.component)] += l.value;
  }

  // rhs_full = f - K*up. up is all-zero unless a prescribed non-zero BC exists,
  // in which case K*up is the matrix-free apply of the prescribed field.
  std::vector<double> rhs_full = f;
  if (nonzero_bc) {
    std::vector<double> kup(static_cast<std::size_t>(ndof), 0.0);
    mf_apply_full(m.elems, m.color_offsets, m.Ke, m.up, kup);
    if (m.has_cubic)
      mf_apply_cubic_add(m.cub_elems, m.cub_color_offsets, m.KA, m.KB, m.KC,
                         m.up, kup);
    for (int d = 0; d < ndof; ++d)
      rhs_full[static_cast<std::size_t>(d)] -= kup[static_cast<std::size_t>(d)];
  }

  // Free-DOF numbering.
  std::vector<int> free_of_dof(static_cast<std::size_t>(ndof), -1);
  int nf = 0;
  for (int d = 0; d < ndof; ++d)
    if (!fixed[static_cast<std::size_t>(d)]) free_of_dof[static_cast<std::size_t>(d)] = nf++;

  // M3.1 void-DOF gate, resolved topologically: a free DOF survives iff a solid
  // element touches it (equivalent to the assembled non-zero-diagonal test for
  // strictly-positive moduli). Also accumulate the Jacobi diagonal in the same
  // sweep (diag[d] += factor_e * Ke(local,local)).
  std::vector<char> touched(static_cast<std::size_t>(nf), 0);
  std::vector<double> diagfull(static_cast<std::size_t>(ndof), 0.0);
  for (const MfElem& el : m.elems)
    for (int r = 0; r < kDof; ++r) {
      const int fr = free_of_dof[static_cast<std::size_t>(el.edof[r])];
      if (fr >= 0) touched[static_cast<std::size_t>(fr)] = 1;
      diagfull[static_cast<std::size_t>(el.edof[r])] +=
          el.factor * m.Ke(r, r);
    }
  // Cubic elements gate and precondition identically: their diagonal is the
  // decomposed a*K_A(r,r) + b*K_B(r,r) + c*K_C(r,r) (K_B's diagonal is zero but
  // is kept in the sum for the structural point — the diagonal IS the element's
  // own, not an isotropic surrogate).
  for (const MfCubElem& el : m.cub_elems)
    for (int r = 0; r < kDof; ++r) {
      const int fr = free_of_dof[static_cast<std::size_t>(el.edof[r])];
      if (fr >= 0) touched[static_cast<std::size_t>(fr)] = 1;
      diagfull[static_cast<std::size_t>(el.edof[r])] +=
          el.a * m.KA(r, r) + el.b * m.KB(r, r) + el.c * m.KC(r, r);
    }

  // REAL BOLTS — the bearing springs, and their stiffness into the diagonal.
  for (const DirichletBC& bc : bcs) {
    if (!(bc.spring > 0.0)) continue;
    if (bc.node < 0 || bc.node >= num_nodes)
      throw std::invalid_argument(std::string(who) + ": spring node out of range");
    if (bc.released) continue;  // the node is held by nothing
    MfSpring sp;
    sp.node = bc.node;
    sp.k = bc.spring;
    sp.kt = bc.spring_tangent;
    sp.n[0] = bc.normal.x;
    sp.n[1] = bc.normal.y;
    sp.n[2] = bc.normal.z;
    m.springs.push_back(sp);
  }
  for (const MfSpring& sp : m.springs) {
    double S[9];
    mf_spring_block(sp, S);
    for (int a = 0; a < 3; ++a)
      diagfull[3 * static_cast<std::size_t>(sp.node) + a] += S[4 * a];
  }

  // Under-constrained: every free DOF void (no stiffness anywhere).
  if (nf > 0) {
    bool any = false;
    for (int fr = 0; fr < nf; ++fr)
      if (touched[static_cast<std::size_t>(fr)]) { any = true; break; }
    if (!any) {
      if (info) { info->converged = false; info->iterations = 0; info->residual = 0.0; }
      const std::string msg =
          std::string(who) +
          ": singular system (no stiffness — every free DOF is void)";
      FailurePlace place;
      place.load_and_anchors = true;
      failure_note("no_material", msg, place);  // TO stage 5, section 7
      throw std::runtime_error(msg);
    }
  }

  // Void-load check: a load on a stiffness-free (void) free DOF has no
  // equilibrium. rmax over ALL free DOFs of |rhs_full| (matches the assembled
  // gate, which forms rmax over the reduced RHS rf).
  double rmax = 0.0;
  for (int d = 0; d < ndof; ++d) {
    const int fr = free_of_dof[static_cast<std::size_t>(d)];
    if (fr >= 0) rmax = std::max(rmax, std::fabs(rhs_full[static_cast<std::size_t>(d)]));
  }
  const double load_tol = 1e-9 * rmax;
  for (int d = 0; d < ndof; ++d) {
    const int fr = free_of_dof[static_cast<std::size_t>(d)];
    if (fr < 0 || touched[static_cast<std::size_t>(fr)]) continue;
    if (std::fabs(rhs_full[static_cast<std::size_t>(d)]) > load_tol) {
      if (info) { info->converged = false; info->iterations = 0; info->residual = 0.0; }
      throw std::runtime_error(
          std::string(who) +
          ": under-constrained system (load applied to a void DOF with no "
          "stiffness — no equilibrium possible)");
    }
  }

  // Surviving free-DOF numbering + reduced RHS + Jacobi inverse diagonal.
  m.kept_global.clear();
  m.kept_global.reserve(static_cast<std::size_t>(nf));
  for (int d = 0; d < ndof; ++d) {
    const int fr = free_of_dof[static_cast<std::size_t>(d)];
    if (fr < 0 || !touched[static_cast<std::size_t>(fr)]) continue;
    m.kept_global.push_back(d);
  }
  m.ng = static_cast<int>(m.kept_global.size());
  // B-06: the reduced-system apply when the operator is plain isotropic; the
  // full-length scratch only when cubic elements or springs need it.
  if (!m.has_cubic && m.springs.empty()) {
    m.g2r.assign(static_cast<std::size_t>(ndof), m.ng);
    for (int k = 0; k < m.ng; ++k)
      m.g2r[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(k)])] = k;
    m.xr.assign(static_cast<std::size_t>(m.ng) + 1, 0.0);
    m.yr.assign(static_cast<std::size_t>(m.ng) + 1, 0.0);
  } else {
    m.xfull.assign(static_cast<std::size_t>(ndof), 0.0);
    m.yfull.assign(static_cast<std::size_t>(ndof), 0.0);
  }
  m.rg.assign(static_cast<std::size_t>(m.ng), 0.0);
  m.invdiag.assign(static_cast<std::size_t>(m.ng), 0.0);
  for (int k = 0; k < m.ng; ++k) {
    const int d = m.kept_global[static_cast<std::size_t>(k)];
    m.rg[static_cast<std::size_t>(k)] = rhs_full[static_cast<std::size_t>(d)];
    m.invdiag[static_cast<std::size_t>(k)] =
        1.0 / diagfull[static_cast<std::size_t>(d)];
  }
  return m;
}

// Jacobi-preconditioned CG on the reduced system, replicating Eigen's
// ConjugateGradient<..., DiagonalPreconditioner> algorithm and convergence
// criterion (relative residual sqrt(||r||^2/||rhs||^2) <= tolerance) so the
// matrix-free solve converges to the same field. `x` is seeded (warm start or
// zero) and holds the solution on the kept DOFs.
void mf_cg_solve(const MatfreeReduced& m, double tolerance, int max_iterations,
                 std::vector<double>& x, int& iters_out, double& error_out,
                 bool& converged_out, RecycleReport* rec, const MfSolveContext* ctx,
                 MfCgTimes* times) {
  // Phase timing (task 2026-08-02-iteration-phase-timing). `times == nullptr`
  // (every pre-existing caller) skips every clock read. `t_cg0` marks where the
  // recurrence's own clock starts; the GenEO / recycle helpers below SUBTRACT
  // their measured spans from it so the phases partition the solve rather than
  // double-counting it.
  const bool timed = times != nullptr;
  auto now_ms = [&]() { return timed ? mf_steady_ms() : 0.0; };
  const double t_solve0 = now_ms();
  double t_geneo_setup = 0.0, t_geneo_apply = 0.0, t_recycle = 0.0;

  const int n = m.ng;
  const double tol = tolerance;
  const int maxIters = (max_iterations > 0) ? max_iterations : 2 * n;
  // Snapshot the armed deadline once for the whole solve (0 = disarmed).
  const double deadline = fea_detail::mf_solve_deadline();
  // THE SAFETY NET (fea.hpp SolverStopped): a backstop on this solve's own
  // SOLVING time. Always armed; it reads a clock every kSafetyNetPollIters
  // iterations and changes no arithmetic, so a solve that never trips it is
  // bit-identical. Two kinds of wall time never count against it:
  //   * GenEO's setup (solve-begin, basis build / refresh): the deadline moves
  //     forward by each setup span, so a long build — or one that gives up at
  //     the deadline, or is refused — leaves plain CG going with the budget it
  //     had (review 2026-10-26, R1);
  //   * a pause: a gap between two polls longer than mf_pause_gap_ms (30 s;
  //     16 iterations never take that long) is the worker's SIGSTOP, not work,
  //     and moves the deadline forward by the gap (R2).
  const double net_ms = fea_detail::mf_safety_net_ms();
  const double net_t0 = mf_steady_ms();
  double net_deadline = net_ms > 0.0 ? net_t0 + net_ms : 0.0;
  double net_last_poll = net_t0;
  double net_credit_ms = 0.0;  // setup + pauses, not counted
  // ... and the deadline, visible to the setups called below (GenEO stands a
  // build down at it), restored on every exit, throws included.
  struct NetDeadlineScope {
    double prev;
    explicit NetDeadlineScope(double d) : prev(fea_detail::mf_safety_net_deadline()) {
      fea_detail::mf_safety_net_deadline() = d;
    }
    ~NetDeadlineScope() { fea_detail::mf_safety_net_deadline() = prev; }
  } net_scope(net_deadline);
  // Run one GenEO setup step with its wall time credited back to the net.
  auto net_uncounted = [&](auto&& fn) {
    const double t0 = mf_steady_ms();
    fn();
    if (net_deadline > 0.0) {
      const double now = mf_steady_ms();
      net_deadline += now - t0;
      net_credit_ms += now - t0;
      net_last_poll = now;
      fea_detail::mf_safety_net_deadline() = net_deadline;
    }
  };

  // External additive preconditioner (matrix-free GenEO two-level, phase 2). Snapshot
  // the installed hook once for the whole solve; when none is installed (the default)
  // `hook` stays empty and every call site below is skipped => byte-identical. The
  // hook needs the grid/moduli context; without one it cannot run, so both must be
  // present. A second SPD additive correction (like recycling): changes iterations,
  // never the converged field or the stopping test.
  MfPrecondHook hook;
  if (ctx != nullptr && g_mf_precond_hook_installed.load()) {
    std::lock_guard<std::mutex> lk(g_mf_precond_hook_mu);
    hook = g_mf_precond_hook;
  }

  // GenEO two-level deflation (handoff 2026-07-29-geneo-arming; the ENGAGEMENT
  // GATE from 2026-08-02-geneo-disarm). LIBRARY default OFF
  // (fea_set_geneo_twolevel; production arms it) => both branches below are dead
  // and the loop is byte-identical. When armed, EVERY solve starts plain and must
  // burn geneo_engage_threshold() iterations unconverged before the deflation may
  // engage: kGeneoTriggerIters when no basis is held (PR 248's stagnation
  // trigger, governing the first build), and the cost-model threshold
  // 2*N_t + 2*N_defl once one is (see geneo.hpp). A held basis therefore no
  // longer carries the arming decision from one solve to the next. Like
  // recycling and the hook, the correction is SPD-additive: it changes the
  // ITERATION COUNT, never the converged field or the stopping test.
  // Charge one span to a phase accumulator. Untimed (`times == nullptr`) it is
  // exactly the bare call — same order, same arithmetic, no clock read.
  auto span = [&](double& acc, auto&& fn) {
    if (!timed) {
      fn();
      return;
    }
    const double t0 = mf_steady_ms();
    fn();
    acc += mf_steady_ms() - t0;
  };
  // Write the phase split at EVERY exit (this function has three early returns).
  // `cg_ms` is the residue: the whole solve minus the spans charged elsewhere,
  // so the four fields partition the solve's wall time by construction and no
  // phase can be silently dropped by a future edit adding another return.
  auto write_times = [&]() {
    if (!timed) return;
    times->geneo_setup_ms = t_geneo_setup;
    times->geneo_apply_ms = t_geneo_apply;
    times->recycle_ms = t_recycle;
    times->cg_ms = (mf_steady_ms() - t_solve0) - t_geneo_setup - t_geneo_apply -
                   t_recycle;
  };

  bool geneo_active = false;
  bool geneo_pending = false;
  int geneo_engage_at = -1;
  if (ctx != nullptr && geneo_enabled()) {
    net_uncounted([&] { span(t_geneo_setup, [&] { geneo_solve_begin(m, *ctx); }); });
    geneo_engage_at = geneo_engage_threshold();
    // A threshold of zero (the standing-preconditioner harness posture, or a
    // held basis whose cost model prices engagement at nothing) engages before
    // the first iteration, exactly as the pre-gate lifecycle did.
    if (geneo_engage_at == 0)
      net_uncounted([&] {
        span(t_geneo_setup, [&] { geneo_active = geneo_engage_now(m, *ctx, 0); });
      });
    geneo_pending = !geneo_active && geneo_engage_at >= 0;
  }

  auto dot = [n](const std::vector<double>& a, const std::vector<double>& b) {
    double s = 0.0;
    for (int i = 0; i < n; ++i)
      s += a[static_cast<std::size_t>(i)] * b[static_cast<std::size_t>(i)];
    return s;
  };

  double rhsNorm2 = dot(m.rg, m.rg);
  if (rhsNorm2 == 0.0) {
    std::fill(x.begin(), x.end(), 0.0);
    iters_out = 0;
    error_out = 0.0;
    converged_out = true;
    write_times();
    return;
  }
  const double considerAsZero = std::numeric_limits<double>::min();
  double threshold = tol * tol * rhsNorm2;
  if (threshold < considerAsZero) threshold = considerAsZero;

  // Krylov recycling (handoff 133): the SPD additive coarse correction wrapping
  // the Jacobi preconditioner. Inert (and allocation-free) when recycling is off.
  const double t_rec0 = now_ms();
  RecycleSession recycle(n, m.invdiag.data(),
                         [&m](const double* xin, double* yout) {
                           m.apply_kgg_raw(xin, yout);
                         });
  if (rec != nullptr) {
    rec->dim = recycle.dim();
    rec->setup_matvecs += recycle.setup_matvecs();
  }
  if (timed) t_recycle += mf_steady_ms() - t_rec0;

  std::vector<double> residual(static_cast<std::size_t>(n));
  std::vector<double> tmp(static_cast<std::size_t>(n));
  m.apply_kgg(x, tmp);  // tmp = K x (x is the guess)
  for (int i = 0; i < n; ++i)
    residual[static_cast<std::size_t>(i)] =
        m.rg[static_cast<std::size_t>(i)] - tmp[static_cast<std::size_t>(i)];

  double residualNorm2 = dot(residual, residual);
  if (residualNorm2 < threshold) {
    iters_out = 0;
    error_out = std::sqrt(residualNorm2 / rhsNorm2);
    converged_out = (error_out <= tol);
    write_times();
    return;
  }

  std::vector<double> p(static_cast<std::size_t>(n));
  std::vector<double> z(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i)  // p = M^-1 residual
    p[static_cast<std::size_t>(i)] =
        m.invdiag[static_cast<std::size_t>(i)] * residual[static_cast<std::size_t>(i)];
  span(t_recycle, [&] { recycle.augment(residual.data(), p.data()); });  // + U E^-1 U^T r
  if (geneo_active)
    span(t_geneo_apply,
         [&] { geneo_apply(residual.data(), p.data()); });  // + V (V^T A V)^-1 V^T r
  if (hook) hook(m, *ctx, residual.data(), p.data());  // + two-level GenEO correction
  double absNew = dot(residual, p);

  int i = 0;
  while (i < maxIters) {
    // THE SOLVE DEADLINE (task 2026-08-03-preflight-feasibility-and-divergence,
    // guard 3). Disarmed by default: `deadline <= 0` skips the clock read
    // entirely, so an un-armed solve is byte-identical and pays nothing. Armed,
    // one steady-clock read every kSolveDeadlinePollIters applies is
    // unmeasurable next to the applies themselves — and it is what turns a
    // 6.3-hour iteration into a 44-minute one.
    if (deadline > 0.0 && (i % kSolveDeadlinePollIters) == 0 &&
        mf_steady_ms() >= deadline) {
      error_out = std::sqrt(residualNorm2 / rhsNorm2);
      iters_out = i;
      converged_out = false;
      write_times();
      throw SolverDeadlineExceeded(
          "mf_cg_solve: the solve deadline passed before CG reached the "
          "requested tolerance (the iteration blew its time budget)",
          i, error_out);
    }
    // Every kSafetyNetPollIters iterations (a clock read is nothing next to
    // one fine apply), so the net overshoots its limit by a few iterations at
    // most.
    if ((i % kSafetyNetPollIters) == 0 && i > 0 && net_deadline > 0.0) {
      const double now = mf_steady_ms();
      const double gap = now - net_last_poll;
      if (gap > fea_detail::mf_pause_gap_ms()) {  // a pause, not work
        net_deadline += gap;
        net_credit_ms += gap;
        fea_detail::mf_safety_net_deadline() = net_deadline;
      }
      net_last_poll = now;
      if (now >= net_deadline) {
        error_out = std::sqrt(residualNorm2 / rhsNorm2);
        iters_out = i;
        converged_out = false;
        write_times();
        const double solving = (now - net_t0) - net_credit_ms;
        char buf[240];
        std::snprintf(buf, sizeof buf,
                      "the matrix-free Jacobi-CG ran %d iterations in %.0f s of "
                      "solving (%.0f s of GenEO setup and pauses not counted), past "
                      "its %.0f s time limit, at rel res %.3e",
                      i, solving / 1000.0, net_credit_ms / 1000.0, net_ms / 1000.0,
                      error_out);
        SolverStopped stop(buf, i, error_out, solving);
        if (ctx != nullptr && ctx->grid != nullptr)  // TO stage 5, section 7
          stop.place = mf_stall_place_from_residual(*ctx->grid, m, residual.data());
        g_failure_place = stop.place;
        throw stop;
      }
    }
    if (fea_detail::mf_test_pause_at() > 0 && i == fea_detail::mf_test_pause_at())  // TEST ONLY
      std::this_thread::sleep_for(std::chrono::microseconds(
          static_cast<long long>(1000.0 * fea_detail::mf_test_pause_ms())));
    m.apply_kgg(p, tmp);  // tmp = K p
    // Hand CG's own direction and its ALREADY-computed operator image to the
    // recycler's decimating sample. No extra matvec; no-op off a harvest solve.
    span(t_recycle, [&] { recycle.observe(i, p.data(), tmp.data()); });
    const double alpha = absNew / dot(p, tmp);
    for (int q = 0; q < n; ++q) {
      x[static_cast<std::size_t>(q)] += alpha * p[static_cast<std::size_t>(q)];
      residual[static_cast<std::size_t>(q)] -= alpha * tmp[static_cast<std::size_t>(q)];
    }
    residualNorm2 = dot(residual, residual);
    if (residualNorm2 < threshold) break;
    // GenEO ENGAGEMENT GATE: this solve has burned its whole threshold of plain
    // iterations without converging, so the deflated alternative is now the
    // cheaper way to finish. Engage — build the basis if none is held, else
    // refresh the coarse operator — then RESTART the PCG recurrence
    // (p = M^-1 r, beta = 0) with the deflated preconditioner: CG's conjugacy
    // assumes a fixed M, and a restart from the current x is a warm start —
    // exactness untouched. The iteration counter keeps running (the burned
    // iterations are charged).
    // `geneo_engage_at` is the threshold computed at solve begin: with no basis
    // held it is the probe config's trigger, whose DEFAULT is kGeneoTriggerIters
    // (production reads the shipped constant; only the standing-preconditioner
    // harness overrides it); with a basis held it is the cost model. Either way
    // the quantity compared against it is THIS solve's PLAIN burn — never the
    // deflated count, which PR 275 measured to be flat and therefore blind.
    if (geneo_pending && i + 1 >= geneo_engage_at) {
      geneo_pending = false;
      bool built = false;
      // Its setup never counts against the safety net; a build that gives up
      // (at the deadline, or refused) returns false and plain CG continues.
      net_uncounted([&] {
        span(t_geneo_setup, [&] {
          if (fea_detail::mf_test_geneo_setup_sleep_ms() > 0.0)  // TEST ONLY
            std::this_thread::sleep_for(std::chrono::microseconds(static_cast<long long>(
                1000.0 * fea_detail::mf_test_geneo_setup_sleep_ms())));
          built = geneo_engage_now(m, *ctx, i + 1);
        });
      });
      if (built) {
        geneo_active = true;
        for (int q = 0; q < n; ++q)
          z[static_cast<std::size_t>(q)] = m.invdiag[static_cast<std::size_t>(q)] *
                                           residual[static_cast<std::size_t>(q)];
        span(t_recycle, [&] { recycle.augment(residual.data(), z.data()); });
        span(t_geneo_apply, [&] { geneo_apply(residual.data(), z.data()); });
        if (hook) hook(m, *ctx, residual.data(), z.data());
        absNew = dot(residual, z);
        for (int q = 0; q < n; ++q)
          p[static_cast<std::size_t>(q)] = z[static_cast<std::size_t>(q)];
        ++i;
        continue;
      }
    }
    for (int q = 0; q < n; ++q)
      z[static_cast<std::size_t>(q)] =
          m.invdiag[static_cast<std::size_t>(q)] * residual[static_cast<std::size_t>(q)];
    span(t_recycle, [&] { recycle.augment(residual.data(), z.data()); });  // + U E^-1 U^T r
    if (geneo_active)
      span(t_geneo_apply,
           [&] { geneo_apply(residual.data(), z.data()); });  // + V (V^T A V)^-1 V^T r
    if (hook) hook(m, *ctx, residual.data(), z.data());  // + two-level GenEO correction
    const double absOld = absNew;
    absNew = dot(residual, z);
    const double beta = absNew / absOld;
    for (int q = 0; q < n; ++q)
      p[static_cast<std::size_t>(q)] =
          z[static_cast<std::size_t>(q)] + beta * p[static_cast<std::size_t>(q)];
    ++i;
  }
  error_out = std::sqrt(residualNorm2 / rhsNorm2);
  iters_out = i;
  bool finite = true;
  for (int q = 0; q < n; ++q)
    if (!std::isfinite(x[static_cast<std::size_t>(q)])) { finite = false; break; }
  converged_out = (error_out <= tol) && finite;
  // GenEO degradation bookkeeping (inert when the deflation never engaged).
  if (ctx != nullptr && geneo_enabled())
    span(t_geneo_setup, [&] { geneo_solve_end(i, converged_out); });
  // Rebuild the carried basis ONLY from a solve that actually reached tolerance:
  // a stagnated or broken-down solve's directions are not evidence about the
  // operator's slow modes.
  if (converged_out) span(t_recycle, [&] { recycle.commit(); });
  write_times();
}

}  // namespace fea_detail

namespace {

using fea_detail::MatfreeReduced;
using fea_detail::MfElem;

std::vector<double> matfree_apply_impl(const VoxelGrid& grid,
                                       double youngs_modulus, double poisson,
                                       const std::vector<double>* elem_youngs,
                                       const std::vector<double>& u) {
  const int ndof = 3 * fea_node_count(grid);
  if (static_cast<int>(u.size()) != ndof)
    throw std::invalid_argument(
        "fea_matfree_apply: u size != 3*fea_node_count");
  // Uniform: Ke carries the modulus, factor == 1. Graded: Ke is the unit-modulus
  // element, factor == per-voxel E (hex8 stiffness is exactly linear in E). This
  // matches the assembled path's two element builds byte-for-byte.
  const Hex8Stiffness Ke = hex8_stiffness(
      elem_youngs != nullptr ? 1.0 : youngs_modulus, poisson, grid.spacing);
  std::vector<int> color_offsets;
  const std::vector<MfElem> elems = fea_detail::mf_build_elems(
      grid, elem_youngs, "fea_matfree_apply", &color_offsets);
  std::vector<double> y(static_cast<std::size_t>(ndof), 0.0);
  fea_detail::mf_apply_full(elems, color_offsets, Ke, u, y);
  return y;
}

FeaSolution solve_cg_matfree_impl(const VoxelGrid& grid, double youngs_modulus,
                                  double poisson,
                                  const std::vector<DirichletBC>& bcs,
                                  const std::vector<NodalLoad>& loads,
                                  double tolerance, int max_iterations,
                                  CgInfo* info,
                                  const std::vector<double>* elem_youngs,
                                  const FeaSolution* initial_guess,
                                  const std::vector<char>* active_mask) {
  // Per-solve phase timing (task 2026-08-02-iteration-phase-timing). The
  // reduced-system build is a real phase of the solve — on this stateless path
  // it is paid on EVERY call — so it is timed separately from the recurrence.
  const double t_entry = fea_detail::mf_steady_ms();
  const long long mv_entry = fea_matvec_count();
  MatfreeReduced m = fea_detail::mf_build_reduced(
      grid, youngs_modulus, poisson, bcs, loads, elem_youngs,
      "fea_solve_cg_matfree", info, active_mask);
  const double t_built = fea_detail::mf_steady_ms();

  CgInfo diag;
  diag.converged = true;  // no free DOFs -> trivially converged
  diag.t_build_ms = t_built - t_entry;

  std::vector<double> u = m.up;  // full field seeded with prescribed values
  if (m.ng > 0) {
    std::vector<double> x(static_cast<std::size_t>(m.ng), 0.0);
    if (initial_guess != nullptr &&
        static_cast<int>(initial_guess->u.size()) == m.ndof)
      for (int k = 0; k < m.ng; ++k)
        x[static_cast<std::size_t>(k)] = initial_guess->u[static_cast<std::size_t>(
            m.kept_global[static_cast<std::size_t>(k)])];

    fea_detail::RecycleReport rec;
    // Context for the external additive preconditioner hook (inert when none is
    // installed; see mf_set_precond_hook). Carries the grid + moduli the hook needs.
    fea_detail::MfSolveContext pc;
    pc.grid = &grid;
    pc.elem_youngs = elem_youngs;
    pc.youngs_modulus = youngs_modulus;
    pc.poisson = poisson;
    fea_detail::MfCgTimes tm;
    // The iteration cap: the caller's, else min(2 ng, kFallbackIterCap) (the
    // safety net's backstop count; reaching it is a SolverNonConvergence).
    const int cg_cap = max_iterations > 0
                           ? max_iterations
                           : std::min(2 * m.ng, fea_detail::kFallbackIterCap);
    fea_detail::mf_cg_solve(m, tolerance, cg_cap, x, diag.iterations,
                            diag.residual, diag.converged, &rec, &pc, &tm);
    diag.recycle_dim = rec.dim;
    diag.recycle_setup_matvecs = rec.setup_matvecs;
    diag.t_cg_ms = tm.cg_ms;
    diag.t_geneo_setup_ms = tm.geneo_setup_ms;
    diag.t_geneo_apply_ms = tm.geneo_apply_ms;
    diag.t_recycle_ms = tm.recycle_ms;
    fea_detail::geneo_fill_cg_info(diag, fea_detail::geneo_last_report());
    diag.t_total_ms = fea_detail::mf_steady_ms() - t_entry;
    diag.matvecs = fea_matvec_count() - mv_entry;
    if (info) *info = diag;
    if (!diag.converged) {
      SolverNonConvergence nc(
          "fea_solve_cg_matfree: CG did not reach the requested tolerance "
          "within max_iterations",
          diag.iterations, diag.residual);
      nc.place = fea_detail::mf_stall_place(grid, m, x.data());  // TO stage 5, section 7
      fea_detail::g_failure_place = nc.place;
      throw nc;
    }
    for (int k = 0; k < m.ng; ++k)
      u[static_cast<std::size_t>(m.kept_global[static_cast<std::size_t>(k)])] =
          x[static_cast<std::size_t>(k)];
  } else if (info) {
    diag.t_total_ms = fea_detail::mf_steady_ms() - t_entry;
    diag.matvecs = fea_matvec_count() - mv_entry;
    *info = diag;
  }

  FeaSolution sol;
  sol.u = std::move(u);
  return sol;
}

}  // namespace

// Operator-apply counter (task 2026-08-02-iteration-phase-timing).
long long fea_matvec_count() { return fea_detail::g_mf_matvecs; }
void fea_matvec_count_reset() { fea_detail::g_mf_matvecs = 0; }

std::vector<double> fea_matfree_apply(const VoxelGrid& grid,
                                      double youngs_modulus, double poisson,
                                      const std::vector<double>& u) {
  return matfree_apply_impl(grid, youngs_modulus, poisson, nullptr, u);
}

std::vector<double> fea_matfree_apply(const VoxelGrid& grid,
                                      const std::vector<double>& youngs_per_voxel,
                                      double poisson,
                                      const std::vector<double>& u) {
  return matfree_apply_impl(grid, 1.0, poisson, &youngs_per_voxel, u);
}

// Composite isotropic-or-cubic matrix-free apply (multiscale production
// wiring): y = K u for the SAME operator assemble_reduced_lattice scatters —
// iso pass (mask == 0 voxels, factor = per-voxel modulus) then the cubic
// combined-block pass (mask != 0 voxels, exact three-block decomposition).
// With an all-zero mask the cubic list is empty and this is fea_matfree_apply
// bit-for-bit.
std::vector<double> fea_matfree_apply_lattice(
    const VoxelGrid& grid, const std::vector<double>& youngs_per_voxel,
    const std::vector<char>& lattice_mask, const std::vector<double>& lattice_c11,
    const std::vector<double>& lattice_c12, const std::vector<double>& lattice_c44,
    double poisson, const std::vector<double>& u) {
  const int ndof = 3 * fea_node_count(grid);
  if (static_cast<int>(u.size()) != ndof)
    throw std::invalid_argument(
        "fea_matfree_apply_lattice: u size != 3*fea_node_count");
  const char* who = "fea_matfree_apply_lattice";
  fea_detail::MfLatticeArrays lat;
  lat.mask = &lattice_mask;
  lat.c11 = &lattice_c11;
  lat.c12 = &lattice_c12;
  lat.c44 = &lattice_c44;
  const Hex8Stiffness Ke = hex8_stiffness(1.0, poisson, grid.spacing);
  std::vector<char> iso_admit(grid.voxel_count(), 1);
  if (lattice_mask.size() != grid.voxel_count())
    throw std::invalid_argument(
        std::string(who) + ": lattice mask size != voxel_count");
  for (std::size_t e = 0; e < iso_admit.size(); ++e)
    iso_admit[e] = lattice_mask[e] == 0 ? 1 : 0;
  std::vector<int> color_offsets, cub_offsets;
  const std::vector<MfElem> elems = fea_detail::mf_build_elems(
      grid, &youngs_per_voxel, who, &color_offsets, &iso_admit);
  const std::vector<fea_detail::MfCubElem> cub =
      fea_detail::mf_build_cubic_elems(grid, lat, who, &cub_offsets, nullptr);
  std::vector<double> y(static_cast<std::size_t>(ndof), 0.0);
  fea_detail::mf_apply_full(elems, color_offsets, Ke, u, y);
  if (!cub.empty()) {
    Hex8Stiffness KA, KB, KC;
    fea_detail::hex8_cubic_reference_blocks(grid.spacing, KA, KB, KC);
    fea_detail::mf_apply_cubic_add(cub, cub_offsets, KA, KB, KC, u, y);
  }
  return y;
}

// Multiscale production wiring — the matrix-free cubic-lattice ROUTE toggle.
// Opt-in, LIBRARY DEFAULT OFF; see fea.hpp for the contract and the tripwire
// constant, and production.cpp for the arming site.
bool fea_set_matfree_cubic_lattice(bool enable) {
  return fea_detail::mf_set_cubic_lattice(enable);
}
bool fea_matfree_cubic_lattice_enabled() {
  return fea_detail::mf_cubic_lattice_enabled();
}

std::size_t fea_matfree_operator_storage_doubles() {
  return static_cast<std::size_t>(Hex8Stiffness::kDof) * Hex8Stiffness::kDof;
}

int fea_set_matfree_threads(int n) { return fea_detail::mf_set_thread_count(n); }

bool fea_set_matfree_galerkin_block_cache(bool enable) {
  return fea_detail::mf_set_galerkin_block_cache(enable);
}

bool fea_set_matfree_mixed_precision(bool enable) {
  return fea_detail::mf_set_mixed_precision(enable);
}

// THE SOLVE DEADLINE (task 2026-08-03-preflight-feasibility-and-divergence,
// guard 3). Disarmed by default; see fea.hpp for the contract and the honest
// determinism statement.
double fea_set_solve_deadline_ms(double absolute_steady_ms) {
  double& d = fea_detail::mf_solve_deadline();
  const double prev = d;
  d = absolute_steady_ms > 0.0 ? absolute_steady_ms : 0.0;
  return prev;
}
double fea_solve_deadline_ms() { return fea_detail::mf_solve_deadline(); }

// Handoff 133 — Krylov recycling / deflation. Opt-in, default OFF; see fea.hpp
// for the contract, the exactness argument and the determinism argument.
bool fea_set_krylov_recycling(bool enable) {
  return fea_detail::rc_set_enabled(enable);
}
bool fea_krylov_recycling_enabled() { return fea_detail::rc_enabled(); }
bool fea_set_krylov_recycle_wrap_multigrid(bool enable) {
  return fea_detail::rc_set_wrap_multigrid(enable);
}
bool fea_krylov_recycle_wrap_multigrid() {
  return fea_detail::rc_wrap_multigrid();
}
int fea_set_krylov_recycle_dim(int k) { return fea_detail::rc_set_dim(k); }
int fea_krylov_recycle_dim() { return fea_detail::rc_dim(); }
int fea_set_krylov_recycle_cycle(int c) { return fea_detail::rc_set_cycle(c); }
int fea_krylov_recycle_cycle() { return fea_detail::rc_cycle(); }
void fea_reset_krylov_recycle_space() { fea_detail::rc_reset_space(); }
bool fea_krylov_recycle_space_active() { return fea_detail::rc_space_active(); }
int fea_krylov_recycle_space_dim() { return fea_detail::rc_space_dim(); }
std::size_t fea_krylov_recycle_bytes() { return fea_detail::rc_space_bytes(); }

// Handoff 2026-07-29-geneo-arming — GenEO two-level deflation. Opt-in, default
// OFF; see fea.hpp for the contract and geneo.hpp for the recipe tripwire.
bool fea_set_geneo_twolevel(bool enable) {
  return fea_detail::geneo_set_enabled(enable);
}
bool fea_geneo_twolevel_enabled() { return fea_detail::geneo_enabled(); }
void fea_reset_geneo_basis() { fea_detail::geneo_reset(); }
int fea_geneo_basis_dim() { return fea_detail::geneo_basis_dim(); }
std::size_t fea_geneo_basis_bytes() { return fea_detail::geneo_basis_bytes(); }
long long fea_geneo_basis_builds() { return fea_detail::geneo_basis_builds(); }
long long fea_geneo_coarse_refreshes() {
  return fea_detail::geneo_coarse_refreshes();
}
long long fea_geneo_armed_solves() { return fea_detail::geneo_armed_solves(); }
// The EFFECTIVE trigger (the 114/132 discipline: run_info must echo what the
// run ACTUALLY executed under, never the constant it usually equals). Production
// never sets a probe config, so this returns kGeneoTriggerIters verbatim.
long long fea_geneo_declined_solves() {
  return fea_detail::geneo_declined_solves();
}
double fea_geneo_refresh_cost_per_column() {
  return fea_detail::kGeneoRefreshCostPerColumn;
}
double fea_geneo_deflated_iter_cost() {
  return fea_detail::kGeneoDeflatedIterCost;
}
int fea_geneo_decision_count() { return fea_detail::geneo_decision_count(); }
GeneoDecisionRecord fea_geneo_decision_at(int i) {
  const fea_detail::GeneoDecision d = fea_detail::geneo_decision_at(i);
  GeneoDecisionRecord r;
  r.solve = d.solve;
  r.action = d.action;
  r.burn = d.burn;
  r.threshold = d.threshold;
  r.dim = d.dim;
  r.engaged_burn = d.engaged_burn;
  r.engaged_tail = d.engaged_tail;
  r.iterations = d.iterations;
  r.converged = d.converged;
  return r;
}
long long fea_geneo_decisions_dropped() {
  return fea_detail::geneo_decisions_dropped();
}
int fea_geneo_trigger_iters() {
  return fea_detail::geneo_probe_config().trigger_iters;
}
double fea_geneo_rebuild_factor() { return fea_detail::kGeneoRebuildFactor; }

// Handoff 114 — read-only accessors for the run version record. Pure reads.
int fea_matfree_thread_count() { return fea_detail::mf_thread_count(); }
bool fea_matfree_galerkin_block_cache_enabled() {
  return fea_detail::mf_galerkin_block_cache_enabled();
}
bool fea_matfree_mixed_precision_enabled() {
  return fea_detail::mf_mixed_precision_enabled();
}

// TO stage 5, section 7: hand the last failed solve's place to the caller that
// refuses the version it ended, and clear it.
FailurePlace fea_take_failure_place() {
  FailurePlace p = fea_detail::g_failure_place;
  fea_detail::g_failure_place = FailurePlace{};
  return p;
}

FeaSolution fea_solve_cg_matfree(const VoxelGrid& grid, double youngs_modulus,
                                 double poisson,
                                 const std::vector<DirichletBC>& bcs,
                                 const std::vector<NodalLoad>& loads,
                                 double tolerance, int max_iterations,
                                 CgInfo* info) {
  return solve_cg_matfree_impl(grid, youngs_modulus, poisson, bcs, loads,
                               tolerance, max_iterations, info, nullptr, nullptr,
                               nullptr);
}

FeaSolution fea_solve_cg_matfree(const VoxelGrid& grid,
                                 const std::vector<double>& youngs_per_voxel,
                                 double poisson,
                                 const std::vector<DirichletBC>& bcs,
                                 const std::vector<NodalLoad>& loads,
                                 double tolerance, int max_iterations,
                                 CgInfo* info, const FeaSolution* initial_guess,
                                 const std::vector<char>* active_mask) {
  return solve_cg_matfree_impl(grid, 1.0, poisson, bcs, loads, tolerance,
                               max_iterations, info, &youngs_per_voxel,
                               initial_guess, active_mask);
}

FeaSolution fea_solve_cg_matfree(const VoxelGrid& grid,
                                 const std::vector<double>& youngs_per_voxel,
                                 double poisson,
                                 const std::vector<DirichletBC>& bcs,
                                 const std::vector<NodalLoad>& loads,
                                 double tolerance, int max_iterations,
                                 CgInfo* info, const FeaSolution* initial_guess,
                                 const std::vector<char>* active_mask,
                                 const SolverSettings& settings,
                                 SolverRunState* run) {
  const fea_detail::SolverSettingsScope scope(settings);
  const fea_detail::RunStateScope run_scope(run);
  return solve_cg_matfree_impl(grid, 1.0, poisson, bcs, loads, tolerance,
                               max_iterations, info, &youngs_per_voxel,
                               initial_guess, active_mask);
}

// E-01: the run state's parts, one per module.
struct SolverRunState::Impl {
  fea_detail::MgRunState* mg = fea_detail::mg_new_run_state();
  fea_detail::RcRunState* rc = fea_detail::rc_new_run_state();
  fea_detail::GeneoRunState* geneo = fea_detail::geneo_new_run_state();
  ~Impl() {
    fea_detail::mg_delete_run_state(mg);
    fea_detail::rc_delete_run_state(rc);
    fea_detail::geneo_delete_run_state(geneo);
  }
};
SolverRunState::SolverRunState() : impl_(new Impl()) {}
SolverRunState::~SolverRunState() = default;

fea_detail::RunStateScope::RunStateScope(SolverRunState* run) {
  if (run == nullptr || run->impl() == nullptr) return;
  on_ = true;
  SolverRunState::Impl* r = run->impl();
  mg_ = mg_set_run_override(r->mg);
  rc_ = rc_set_run_override(r->rc);
  geneo_ = geneo_set_run_override(r->geneo);
}
fea_detail::RunStateScope::~RunStateScope() {
  if (!on_) return;
  mg_set_run_override(mg_);
  rc_set_run_override(rc_);
  geneo_set_run_override(geneo_);
}

SolverSettings fea_current_solver_settings() {
  SolverSettings s;
  s.matfree_threads = fea_detail::mf_thread_count_setting();
  s.galerkin_block_cache = fea_detail::mf_galerkin_block_cache_enabled();
  s.mixed_precision = fea_detail::mf_mixed_precision_enabled();
  s.cubic_lattice = fea_detail::mf_cubic_lattice_enabled();
  s.geneo_twolevel = fea_detail::geneo_enabled();
  s.krylov_recycling = fea_detail::rc_enabled();
  s.krylov_recycle_dim = fea_detail::rc_dim();
  s.krylov_recycle_cycle = fea_detail::rc_cycle();
  s.krylov_recycle_wrap_multigrid = fea_detail::rc_wrap_multigrid();
  s.mg_safe_retry = fea_matfree_mg_safe_retry_enabled();
  s.mg_rearm_period = fea_matfree_mg_rearm_period();
  s.mg_parity_pad_mode = fea_mg_parity_pad_mode();
  s.mg_algebraic_level1 = fea_mg_algebraic_level1_enabled();
  return s;
}

}  // namespace topopt
