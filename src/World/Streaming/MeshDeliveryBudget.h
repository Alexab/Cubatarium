#pragma once
#include "World/Streaming/MeshWorkAdmission.h"
#include <climits>

namespace cutum
{
// Direct delivery stages only. A packet kick, a dirty scan and a newly
// scheduled synchronous build have separate budgets.
struct MeshDeliveryBudget
{
  uint64_t notices{}, refresh{}, awaiting{}, baked{}, sync{}, completions{}, gpu_passes{};

  static constexpr int Scale(int value, int factor, int floor, int ceiling = INT_MAX)
  {
    return int(std::clamp<int64_t>(int64_t(value) * factor, floor, ceiling));
  }
  static constexpr int Sum(int a, int b)
  {
    return int(std::clamp<int64_t>(int64_t(a) + b, INT_MIN, INT_MAX));
  }
  static constexpr int Passes(bool create) { return create ? 8 : 1; }
  static constexpr int Warmup(bool create, int budget)
  {
    return create ? Scale(budget, 4, 8) : Scale(budget, 4, 16, 64);
  }
  static constexpr size_t Limited(int request)
  {
    return size_t(std::clamp(request, 0, 4));
  }
  static MeshDeliveryBudget Pending(int request)
  {
    const auto n = Limited(request);
    return {n,n,n,0,0,0,1};
  }
  static MeshDeliveryBudget Consume(int request, const MeshWorkAdmission &admission)
  {
    auto result = Pending(request);
    result.completions = FinalizeDrain(request, admission);
    return result;
  }
  static MeshDeliveryBudget Async(int request)
  {
    const auto n = Limited(request);
    return {n,0,n,request > 0,request > 0,uint64_t(std::max(0, request))};
  }
  static MeshDeliveryBudget Rebuild(int drain, int schedule, const MeshWorkAdmission &admission,
                                    bool skip, bool force_sync)
  {
    auto result = Consume(drain, admission);
    result.baked = drain > 0 || schedule > 0;
    result.sync = drain > 0;
    // The late GPU pass still runs when the early consume is skipped.
    result.gpu_passes = force_sync ? 0 : (skip ? 1 : 2);
    if (skip) result.awaiting = 0;
    if (skip || force_sync) result.completions = 0;
    return result;
  }
};
}
