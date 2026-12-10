// fine_finish_internal.hpp -- the finish's own threads (fine_finish.cpp, fine_finish_passes.cpp,
// fine_finish_tubes.cpp only; not a public header).
#pragma once

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace topopt {
namespace fine {

int nthreads();  // fine_finish.cpp: set_threads, else the machine's cores (at most 8)

// fn(t) for every t in [0, n), on the finish's threads. Each t writes only its own cells, so the order they run in
// changes nothing; a sum is taken per t and added in t order by the caller.
template <class Fn>
void par(int n, Fn&& fn) {
  const int nt = std::min(nthreads(), n);
  if (nt <= 1) {
    for (int t = 0; t < n; ++t) fn(t);
    return;
  }
  std::atomic<int> next{0};
  std::exception_ptr failed;
  std::mutex mu;
  auto work = [&] {
    try {
      for (int t = next.fetch_add(1); t < n; t = next.fetch_add(1)) fn(t);
    } catch (...) {
      std::lock_guard<std::mutex> g(mu);
      if (!failed) failed = std::current_exception();
      next.store(n);
    }
  };
  std::vector<std::thread> pool;
  for (int t = 1; t < nt; ++t) pool.emplace_back(work);
  work();
  for (std::thread& th : pool) th.join();
  if (failed) std::rethrow_exception(failed);
}

}  // namespace fine
}  // namespace topopt
