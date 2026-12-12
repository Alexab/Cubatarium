#pragma once
#include "World/Math/ChunkRepairEnvelope.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <optional>

namespace cutum
{
// Pass-entry counts bound attempts, even if every candidate remains dirty.
// A later pass takes a fresh input after any transfers to the active lanes.
struct MeshScheduleBudget
{
  enum class Pass : size_t
  {
    Enter, Prune, Stale, Priority, Snapshot, Ray, Forward, First, Rear, Remesh,
    Visible, Sync, Immediate, Deferred, Held, Count
  };
  static constexpr size_t Count = size_t(Pass::Count);
  std::array<uint64_t, Count> visits{};
  uint64_t resident_scan{};
  bool valid{true};

  // Policy and telemetry fields store nonnegative int distances.
  static int Horizontal(glm::ivec3 coord, glm::ivec3 focus)
  {
    return int(std::min<int64_t>(INT_MAX,
        ChunkRepairHorizontalDistance({coord.x, coord.z}, {focus.x, focus.z})));
  }
  static int Axis(int a, int b)
  {
    return int(std::min<int64_t>(INT_MAX, ChunkRepairAxisDistance(a, b)));
  }
  static constexpr int OuterRadius(int radius)
  {
    return radius == INT_MAX ? radius : radius + 1;
  }
  static constexpr int VisibleCap(int requested, int schedule)
  {
    return requested >= 0 ? requested : std::clamp(schedule, 2, 12);
  }
  static constexpr int SyncCap(int drain, int schedule)
  {
    return std::max(0, std::max(drain, schedule));
  }
  static constexpr size_t Limit(Pass pass, size_t inputs, int budget = INT_MAX)
  {
    switch (pass)
    {
      case Pass::Held: return std::min<size_t>(inputs, 8);
      case Pass::Stale:
      case Pass::Ray: return std::min<size_t>(inputs, 4);
      case Pass::Priority:
      case Pass::Immediate: return std::min<size_t>(inputs, 1);
      case Pass::Forward: return std::min<size_t>(inputs, 256);
      case Pass::Visible:
      case Pass::Deferred:
      case Pass::Sync: return std::min(inputs, size_t(std::max(0, budget)));
      default: return inputs;
    }
  }

  // Optional owner-thread witness. Limits are computed and applied by the
  // scheduler regardless of whether a witness is installed.
  inline static thread_local MeshScheduleBudget *witness{};
  struct Scope
  {
    MeshScheduleBudget *previous = witness;
    explicit Scope(MeshScheduleBudget &out) { witness = &out; }
    ~Scope() { witness = previous; }
    Scope(const Scope &) = delete;
  };
  static size_t Begin(Pass pass, size_t inputs, int budget = INT_MAX)
  {
    const auto n = Limit(pass, inputs, budget);
    if (witness) witness->Include(pass, inputs, budget);
    return n;
  }

  struct Walk
  {
    size_t left;
    Walk(Pass pass, size_t inputs) : left(Begin(pass, inputs)) {}
    bool Next()
    {
      if (!left) return false;
      --left;
      return true;
    }
  };

  void Include(Pass pass, size_t inputs, int budget = INT_MAX)
  {
    if (size_t(pass) >= Count) { valid = false; return; }
    if (pass == Pass::Visible) valid &= Add(resident_scan, inputs);
    valid &= Add(visits[size_t(pass)], Limit(pass, inputs, budget));
  }
  // The caller must bound Dirty at every pass entry, including requeues.
  // Neither today's queue size nor the number of successful builds suffices.
  static MeshScheduleBudget Rebuild(std::optional<size_t> dirty, std::optional<size_t> resident,
                                    int drain, int schedule, int visible, bool async)
  {
    MeshScheduleBudget out;
    if (!dirty) { out.valid = false; return out; }
    const int sync = SyncCap(drain, schedule);
    out.Include(Pass::Deferred, SIZE_MAX, sync);
    out.Include(Pass::Held, SIZE_MAX);
    out.Include(Pass::Enter, *dirty);
    out.Include(Pass::Prune, *dirty);
    if (async)
    {
      for (size_t i = size_t(Pass::Stale); i <= size_t(Pass::Remesh); ++i)
        out.Include(Pass(i), *dirty);
      const int cap = VisibleCap(visible, schedule);
      if (cap && !resident) out.valid = false;
      if (cap && resident) out.Include(Pass::Visible, *resident, cap);
    }
    else out.Include(Pass::Sync, *dirty, sync);
    return out;
  }

  struct Work { uint64_t prune{}, schedule{}, rebuild{}; };
  std::optional<Work> Upper() const
  {
    if (!valid) return std::nullopt;
    Work work;
    for (size_t i = 0; i < size_t(Pass::Deferred); ++i)
    {
      auto &target = i < size_t(Pass::Stale) ? work.prune :
                     i < size_t(Pass::Visible) ? work.schedule : work.rebuild;
      if (!Add(target, visits[i])) return std::nullopt;
    }
    if (!Add(work.prune, visits[size_t(Pass::Held)])) return std::nullopt;
    return work;
  }

  struct CaptureWork { uint64_t drains{}, commits{}, retries{}; };
  // Each acquisition can drain once. Each asynchronous rebuild also has
  // two direct drains and three retries, each with its own leading drain.
  std::optional<CaptureWork> CaptureUpper(uint64_t async_rebuilds, uint64_t outstanding,
                                          uint64_t per_drain) const
  {
    const auto work = Upper();
    if (!work || !outstanding || !per_drain ||
        async_rebuilds > (UINT64_MAX - work->schedule) / 5) return std::nullopt;
    const auto drains = work->schedule + async_rebuilds * 5;
    const auto attempts = std::min(outstanding, per_drain);
    const auto retries = async_rebuilds * 3;
    if (drains > UINT64_MAX / attempts || retries > UINT64_MAX / outstanding)
      return std::nullopt;
    return CaptureWork{drains, drains * attempts, retries * outstanding};
  }
private:
  static bool Add(uint64_t &total, uint64_t value)
  {
    if (value > UINT64_MAX - total) return false;
    total += value;
    return true;
  }
};
}
