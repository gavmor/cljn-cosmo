// Minimal folly::CacheLocality / AccessSpreader implementation for the
// Cosmopolitan build, replacing folly/concurrency/CacheLocality.cpp.
//
// Why: that TU OOM-kills cc1plus under cosmoc++ (GCC 14 + libcxx,
// <format> + folly headers, fat x86_64+aarch64) even alone at -O0 on a
// memory-capped builder. What the runtime actually needs is narrow:
// folly::SharedMutex (jank var write mutex) calls
// CacheLocality::system().numCpus and AccessSpreader striping.
//
// Semantics preserved: uniform topology (one cache level, identity
// locality index), numCpus from hardware_concurrency, getcpu falls
// back to sequential thread ids (resolveVdsoFunc returns nullptr, as
// it does on any non-Linux-vdso platform). Striping is therefore
// correct, just not cache-topology-aware.
#include <folly/concurrency/CacheLocality.h>

#include <algorithm>
#include <atomic>
#include <numeric>
#include <thread>

namespace folly {

CacheLocality::CacheLocality(std::vector<std::vector<size_t>> equivClasses)
    : equivClassesByCpu(std::move(equivClasses)) {
  numCpus = equivClassesByCpu.size();
  numCachesByLevel = {numCpus};
  localityIndexByCpu.resize(numCpus);
  std::iota(localityIndexByCpu.begin(), localityIndexByCpu.end(), size_t{0});
}

CacheLocality CacheLocality::uniform(size_t numCpus) {
  if (numCpus == 0) {
    numCpus = 1;
  }
  std::vector<std::vector<size_t>> equivClassesByCpu(numCpus, {0});
  return CacheLocality{std::move(equivClassesByCpu)};
}

template <>
const CacheLocality& CacheLocality::system<std::atomic>() {
  static const CacheLocality instance = uniform(
      std::max(1u, std::thread::hardware_concurrency()));
  return instance;
}

CacheLocality CacheLocality::readFromSysfsTree(
    const std::function<std::string(std::string const&)>&) {
  return uniform(std::max(1u, std::thread::hardware_concurrency()));
}

CacheLocality CacheLocality::readFromSysfs() {
  return uniform(std::max(1u, std::thread::hardware_concurrency()));
}

CacheLocality CacheLocality::readFromProcCpuinfoLines(
    std::vector<std::string> const&) {
  return uniform(std::max(1u, std::thread::hardware_concurrency()));
}

CacheLocality CacheLocality::readFromProcCpuinfo() {
  return uniform(std::max(1u, std::thread::hardware_concurrency()));
}

Getcpu::Func Getcpu::resolveVdsoFunc() {
  return nullptr;
}

unsigned SequentialThreadId::get() {
  static std::atomic<unsigned> global{0};
  static thread_local unsigned local{0};
  return local ? local : (local = ++global);
}

unsigned HashingThreadId::get() {
  return static_cast<unsigned>(
      std::hash<std::thread::id>{}(std::this_thread::get_id()));
}

namespace detail {

int AccessSpreaderBase::degenerateGetcpu(unsigned* cpu, unsigned* node, void*) {
  if (cpu != nullptr) {
    *cpu = 0;
  }
  if (node != nullptr) {
    *node = 0;
  }
  return 0;
}

bool AccessSpreaderBase::initialize(
    GlobalState& state,
    Getcpu::Func (&pickGetcpuFunc)(),
    const CacheLocality& (&system)()) {
  auto& cacheLocality = system();
  auto n = std::max<size_t>(1, cacheLocality.numCpus);
  for (size_t width = 0; width <= kMaxCpus; ++width) {
    auto& row = state.table[width];
    auto numStripes = std::max(size_t{1}, width);
    for (size_t cpu = 0; cpu < kMaxCpus; ++cpu) {
      auto index = cacheLocality.localityIndexByCpu[cpu % n];
      row[cpu] = static_cast<CompactStripe>((index * numStripes) / n);
    }
  }
  state.getcpu.exchange(pickGetcpuFunc(), std::memory_order_acq_rel);
  return true;
}

} // namespace detail
} // namespace folly
