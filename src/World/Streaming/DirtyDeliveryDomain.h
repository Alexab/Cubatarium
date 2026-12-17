#pragma once

#include "World/Core/World.h"
#include "World/Streaming/BoundarySpatialDomain.h"
#include "World/Streaming/ColumnGpuRecordDomain.h"
#include "World/Streaming/DirtyStreamingReserve.h"
#include "World/Streaming/WorldStreaming.h"

namespace cutum
{
// One main-thread delivery call, before any packet, credit or retry transfer.
// Re-read after the call, including after an interrupted publication.
struct DirtyDeliveryDomain
{
  enum class Path { Async, Consume };
  struct Limits
  {
    ChunkDirtyStorageDomain storage;
    uint64_t retries{}, deferred{}, deliveries{}, per_delivery{}, packets{}, additional{};
  };

  static std::optional<uint64_t> PerDelivery(const UWorld &world)
  {
    const auto &s=world.GetProceduralSettings();
    if (s.MinHeight>s.MaxHeight) return std::nullopt;
    const int low=RepairBlockBandLower(s.SeaLevel,CHUNK_SIZE,s.MinHeight);
    const int high=RepairBlockBandUpper(s.SeaLevel,2*CHUNK_SIZE,s.MaxHeight);
    // Air uses the clipped sea band. Underwater can use the publisher
    // slice even when the sea band is empty. Interior peers maximize both.
    const auto band=std::max<uint64_t>(1,BoundarySpatialDomain::Seamed({},low,high,false).sections);
    const auto halo=BoundarySpatialDomain::FaceFront({0,0,0}).sections;
    // One result key, then the coverage/drawable callback pair (two
    // face fronts, four horizontal peers twice, two vertical neighbors,
    // four seam bands). Include the CPU conversion fallback as a second pass.
    return 1+2*(2*halo+2*4+2+4*band);
  }

  static std::optional<Limits> Read(const UWorld &world, const ColumnGpuRecordDomain &source,
                                    Path path, int requested)
  {
    const auto *stream=world.GetStreamingService();
    if (!stream || requested<0 || !source.Same(stream->GetEmergeCoordinator().ReadGpuRecordDomain(world)))
      return std::nullopt;
    const bool async=path==Path::Async;
    const auto phase=async ? MeshDeliveryBudget::Async(requested) :
                             MeshDeliveryBudget::Consume(requested,source.delivery.admission);
    const auto upper=source.Upper(phase);
    if (!upper) return std::nullopt;
    Limits result;
    if (async)
    {
      // Separate snapshots. A worker can move an existing job into retry
      // between them, even if the first snapshot was empty.
      result.retries=2*UAsyncMeshBuilder::kMaxOwnedCoordinates;
      result.deferred=MeshScheduleBudget::Limit(MeshScheduleBudget::Pass::Deferred,SIZE_MAX,requested);
    }
    result.packets=upper->publications;
    // A kick failure and a publication can each transfer work. Allow both
    // for every admitted packet, plus each independent CPU delivery lane.
    for (auto n : {phase.notices,phase.refresh,phase.awaiting,phase.baked,phase.sync,
                   phase.completions,upper->kick_attempts,upper->publications})
    {
      if (n>INT_MAX-result.deliveries) return std::nullopt;
      result.deliveries+=n;
    }
    const auto cost=PerDelivery(world);
    if (!cost) return std::nullopt;
    result.per_delivery=*cost;
    const auto base=result.retries+result.deferred;
    if (base>INT_MAX || result.deliveries>(INT_MAX-base)/result.per_delivery)
      return std::nullopt;
    result.additional=base+result.deliveries*result.per_delivery;
    const auto storage=DirtyStreamingReserve{}.Project(world.GetMeshService(),size_t(result.additional));
    if (!storage) return std::nullopt;
    result.storage=*storage;
    return result;
  }
};
}
