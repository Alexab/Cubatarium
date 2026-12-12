#pragma once
#include "Render/Mesh/ChunkDirtyStorageDomain.h"
#include <climits>

namespace cutum
{
// Cancellation and settings changes stage a replacement before retiring owners.
// Each source contributes at most one coordinate per entry. Overlapping
// coordinates remain charged through the entire transfer attempt.
template<size_t N>
struct DirtyReplacementDomain
{
  using Inputs = std::array<size_t,N>;
  struct Limits
  {
    ChunkDirtyStorageDomain storage;
    size_t original{}, simultaneous{};
  };
  static std::optional<Limits> Read(const UChunkDirtySet &dirty, const Inputs &sources) noexcept
  {
    size_t count=0;
    for (auto n:sources)
    {
      if (n>INT_MAX-count) return std::nullopt;
      count+=n;
    }
    const auto limit=ChunkDirtyStorageDomain::Read(dirty,count,0);
    if (!limit) return std::nullopt;
    const auto original=dirty.GetStorageSourceSnapshot().heap.requested;
    if (limit->transient>SIZE_MAX-original) return std::nullopt;
    return Limits{*limit,original,original+limit->transient};
  }

  struct Witness
  {
    Inputs sources{};
    std::optional<Limits> limit;
    size_t checks{}, staged{};
    bool valid{}, committed{}, refused{};
    void Begin(const UChunkDirtySet &dirty,Inputs inputs) noexcept
    {
      sources=inputs;
      limit=Read(dirty,inputs);
      valid=limit.has_value();
      Check(dirty,false);
    }
    void Check(const UChunkDirtySet &dirty,bool copy) noexcept
    {
      ++checks;
      if (copy) ++staged;
      if (!valid) return;
      const auto now=dirty.GetStorageSourceSnapshot();
      const auto &max=limit->storage;
      valid=now.Complete() && (copy==(now.owner!=max.owner)) && now.heap.requested<=max.retained;
      for(size_t i=0;valid && i<now.Count;++i)
      {
        const auto &a=now.cells[i], &b=max.cells[i];
        valid=a.elements<=b.elements && a.capacity<=b.capacity &&
              a.buffer_requested<=b.buffer_requested && a.requested<=b.requested;
      }
    }
  };
  inline static thread_local Witness *observer{};
  struct Scope
  {
    Witness *prior=observer;
    explicit Scope(Witness &w) { observer=&w; }
    ~Scope() { observer=prior; }
    Scope(const Scope &)=delete;
  };
};
using DirtyMotionDomain = DirtyReplacementDomain<8>;
using DirtySettingsDomain = DirtyReplacementDomain<13>;
}
