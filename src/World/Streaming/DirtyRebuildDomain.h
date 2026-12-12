#pragma once
#include "World/Streaming/DirtyDeliveryDomain.h"
#include "World/Streaming/BoundaryOwnerDomain.h"
#include "Render/Mesh/MeshCaptureWorker.h"

namespace cutum
{
// One RebuildDirtyChunksWithStats call on the installed world. Queue walks
// revisit the existing domain. New worker submissions inherit a visited key.
// Publication callbacks may introduce nonresident neighbors, charged separately.
struct DirtyRebuildDomain
{
  struct Limits
  {
    std::array<size_t,13> queues{};
    uint64_t resident{}, deferred{}, workers{}, direct{}, deliveries{}, per_delivery{}, additional{};
    ChunkDirtyStorageDomain storage;
    MeshScheduleBudget passes;
  };

  static std::optional<Limits> Read(const UWorld &world, const ColumnGpuRecordDomain &source,
      int drain, int schedule, bool force, int visible, bool skip)
  {
    const auto *stream=world.GetStreamingService();
    if (!stream || drain<0 || schedule<0 ||
        !source.Same(stream->GetEmergeCoordinator().ReadGpuRecordDomain(world))) return std::nullopt;
    const auto &service=world.GetMeshService();
    const auto &cache=service.GetCache();
    const auto &render=cache.GetRenderSettings();
    const bool async=!force && render.AsyncMeshing && render.GreedyMeshing;
    const auto phase=MeshDeliveryBudget::Rebuild(drain,schedule,source.delivery.admission,skip,!async);
    const auto upper=source.Upper(phase);
    const auto cost=DirtyDeliveryDomain::PerDelivery(world);
    if (!upper || !cost || !*cost) return std::nullopt;

    Limits out;
    out.queues=BoundaryOwnerDomain::RebuildQueues(cache);
    out.resident=world.GetBlockWorld().GetChunkManager().GetResidentChunkCount();
    out.deferred=MeshScheduleBudget::SyncCap(drain,schedule);
    // Two independently drained builder retry snapshots. Capture commits
    // use either existing worker coordinates or keys acquired on this call.
    out.workers=2*UAsyncMeshBuilder::kMaxOwnedCoordinates+UMeshCaptureWorker::kMaxOutstanding;
    auto add=[](uint64_t &sum,uint64_t n) {
      if (n>INT_MAX-sum) return false;
      sum+=n;
      return true;
    };
    for (auto n:out.queues) if (!add(out.direct,n)) return std::nullopt;
    for (auto n:{out.resident,out.deferred,out.workers})
      if (!add(out.direct,n)) return std::nullopt;

    const uint64_t builds=async ? std::min(out.resident,
        uint64_t(MeshScheduleBudget::VisibleCap(visible,schedule))) : out.deferred;
    for (auto n:{phase.notices,phase.refresh,phase.awaiting,phase.baked,phase.sync,
                 phase.completions,upper->kick_attempts,upper->publications,builds})
      if (!add(out.deliveries,n)) return std::nullopt;
    out.per_delivery=*cost;
    if (out.deliveries>(INT_MAX-out.direct)/out.per_delivery) return std::nullopt;
    out.additional=out.direct+out.deliveries*out.per_delivery;
    const auto storage=DirtyStreamingReserve{}.Project(service,size_t(out.additional));
    if (!storage) return std::nullopt;
    out.storage=*storage;
    out.passes=MeshScheduleBudget::Rebuild(storage->coordinates,out.resident,
                                          drain,schedule,visible,async);
    if (!out.passes.Upper() || !source.Upper(phase,out.passes)) return std::nullopt;
    return out;
  }
};
}
