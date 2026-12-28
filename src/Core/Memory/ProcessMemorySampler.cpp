#include "Core/Memory/ProcessMemorySampler.h"

#include <atomic>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

// Psapi depends on the Win32 types declared above. Keep this SDK include group
// separate.
#include "Core/Memory/WindowsProcessMemory.h"
#pragma comment(lib, "psapi.lib")
#else
#include <fstream>
#include <unistd.h>
#endif

namespace cutum
{
namespace
{

std::atomic<double> CachedPrivateMb{0.0};
std::atomic<double> CachedRssMb{0.0};
std::atomic<uint64_t> CachedSampleFrame{0};
std::atomic<bool> HasCachedSample{false};

void PublishSample(const ProcessMemorySample &sample, uint64_t frameIndex) noexcept
{
  if (!sample.Observed)
  {
    return;
  }
  CachedRssMb.store(sample.WorkingSetMb, std::memory_order_relaxed);
  CachedPrivateMb.store(sample.PrivateMb, std::memory_order_relaxed);
  CachedSampleFrame.store(frameIndex, std::memory_order_relaxed);
  HasCachedSample.store(true, std::memory_order_release);
}

} // namespace

ProcessMemorySample UProcessMemorySampler::SampleNow() noexcept
{
  ProcessMemorySample result;
#ifdef _WIN32
  const auto memory = ReadWindowsProcessMemory();
  if (memory.observed)
  {
    constexpr double kBytesPerMb = 1024.0 * 1024.0;
    result.WorkingSetMb = static_cast<double>(memory.workingSet) / kBytesPerMb;
    result.PrivateMb = static_cast<double>(memory.privateCommit) / kBytesPerMb;
    result.Observed = true;
  }
#elif defined(__linux__) || defined(__ANDROID__)
  std::ifstream statm("/proc/self/statm");
  unsigned long long sizePages = 0;
  unsigned long long residentPages = 0;
  unsigned long long sharedPages = 0;
  if (statm >> sizePages >> residentPages >> sharedPages)
  {
    const long pageSize = sysconf(_SC_PAGESIZE);
    if (pageSize > 0)
    {
      constexpr double kBytesPerMb = 1024.0 * 1024.0;
      const double pageMb = static_cast<double>(pageSize) / kBytesPerMb;
      result.WorkingSetMb = static_cast<double>(residentPages) * pageMb;
      const unsigned long long privatePages =
          residentPages > sharedPages ? (residentPages - sharedPages) : 0;
      result.PrivateMb = static_cast<double>(privatePages) * pageMb;
      result.Observed = true;
    }
  }
#endif
  return result;
}

ProcessMemorySample UProcessMemorySampler::SampleAndRecordNow() noexcept
{
  const ProcessMemorySample sample = SampleNow();
  PublishSample(sample, CachedSampleFrame.load(std::memory_order_relaxed));
  return sample;
}

ProcessMemorySample UProcessMemorySampler::SampleIfDue(
    uint64_t frameIndex, uint64_t minIntervalFrames) noexcept
{
  const bool haveCached = HasCachedSample.load(std::memory_order_acquire);
  const uint64_t lastFrame = CachedSampleFrame.load(std::memory_order_relaxed);
  const bool due = !haveCached || frameIndex < lastFrame ||
                   (frameIndex - lastFrame) >= minIntervalFrames;
  if (due)
  {
    const ProcessMemorySample fresh = SampleNow();
    if (fresh.Observed)
    {
      PublishSample(fresh, frameIndex);
      return fresh;
    }
  }
  ProcessMemorySample cached;
  cached.WorkingSetMb = CachedRssMb.load(std::memory_order_relaxed);
  cached.PrivateMb = CachedPrivateMb.load(std::memory_order_relaxed);
  cached.Observed = HasCachedSample.load(std::memory_order_acquire);
  return cached;
}

double UProcessMemorySampler::GetLastPrivateMb() noexcept
{
  return CachedPrivateMb.load(std::memory_order_relaxed);
}

double UProcessMemorySampler::GetLastRssMb() noexcept
{
  return CachedRssMb.load(std::memory_order_relaxed);
}

void UProcessMemorySampler::ResetForTest() noexcept
{
  CachedPrivateMb.store(0.0, std::memory_order_relaxed);
  CachedRssMb.store(0.0, std::memory_order_relaxed);
  CachedSampleFrame.store(0, std::memory_order_relaxed);
  HasCachedSample.store(false, std::memory_order_release);
}

} // namespace cutum
