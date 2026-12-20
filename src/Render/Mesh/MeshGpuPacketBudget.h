#pragma once
#include "Core/Jobs/PipelineAdmission.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include <algorithm>
#include <chrono>
#include <memory>

namespace cutum
{
struct MeshGpuPacketBudget
{
  static constexpr size_t Minimum(size_t packet)
  {
    return packet + UGpuMeshSlotAllocator::kBytesPerSlot;
  }

  static std::unique_ptr<UPipelineCreditGuard> Reserve(size_t bytes)
  {
    if (!bytes || !UPipelineAdmission::Get().TryAcquireGpuPendingBytes(bytes))
      return {};
    // The guard itself can fail to allocate after admission. Own the
    // reservation on the stack until the packet can take it.
    UPipelineCreditGuard held(PipelineCreditKind::Gpu, bytes, true);
    return std::make_unique<UPipelineCreditGuard>(std::move(held));
  }

  // The loading screen waits for all required publications, including
  // replacements of drawable meshes. Reserve at most the first submission
  // per drain. The loop separately enforces free slots, count and time.
  static constexpr bool ReserveFirstKick(bool entering, bool forced_debt,
                                         bool urgent, int submitted)
  {
    return submitted == 0 && (entering || (forced_debt && urgent));
  }

  // Give new geometry its usual priority for a quarter second. Beyond
  // that, service one oldest packet per drain, even with profiling off.
  using Clock = std::chrono::steady_clock;
  static constexpr auto QueueAgeLimit = std::chrono::milliseconds(250);
  static constexpr bool Overdue(Clock::time_point queued, Clock::time_point now)
  {
    return queued != Clock::time_point{} && now >= queued && now - queued >= QueueAgeLimit;
  }

  template <class Iterator, class Urgent, class Missing>
  static Iterator NextQueued(Iterator begin, Iterator end, Clock::time_point now,
                             bool check_age, bool check_urgent, Urgent urgent, Missing missing)
  {
    auto first = end;
    auto first_missing = end;
    auto oldest = end;
    for (auto it = begin; it != end; ++it)
    {
      if (it->phase != decltype(it->phase)::Queued)
        continue;
      if (check_urgent && urgent(*it))
        return it;
      if (first == end)
        first = it;
      if (check_age && Overdue(it->queuedAt, now) &&
          (oldest == end || it->queuedAt < oldest->queuedAt))
        oldest = it;
      if (oldest == end && first_missing == end && missing(*it))
      {
        if (!check_age && !check_urgent)
          return it;
        first_missing = it;
      }
    }
    if (oldest != end)
      return oldest;
    return first_missing != end ? first_missing : first;
  }

  static constexpr int RingLimit(int request)
  {
    return std::clamp(request, 0, UGpuMeshPipeline::kReadbackRing);
  }
};
}
