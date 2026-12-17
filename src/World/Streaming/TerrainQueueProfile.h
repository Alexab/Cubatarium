#pragma once
#include "World/Streaming/TerrainQueueIngress.h"
#include "World/Streaming/BoundaryOwnerDomain.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ChunkRenderDemand.h"

namespace cutum
{
// Reusable numerical ceiling, borrowed from one world epoch. This is a
// qualification check, not a game quota. Check every next transfer, even
// after eviction. A refusal leaves its caller responsible for the input.
// Starting a new profile cannot establish compliance with an earlier one.
class TerrainQueueProfile
{
public:
  static std::optional<TerrainQueueProfile> Begin(const UWorld &world,
      std::optional<size_t> face_allowance=std::nullopt)
  {
    const auto *s=world.GetStreamingService();
    if (!s) return std::nullopt;
    const auto source=s->ReadTerrainAdmittedUnionSource(world);
    const auto terrain=TerrainQueueIngress::Terrain(world,source);
    const auto before=TerrainQueueStorage::Read(*s,0,0,0);
    if (!terrain || !before || !TerrainQueueIngress::Face(world,MemberCallbackCell::FaceDebt,{},0))
      return std::nullopt;
    const auto &chunks=world.GetBlockWorld().GetChunkManager();
    const auto &cache=world.GetMeshService().GetCache();
    // Conservative initial allowance. Same-key publication consumes at
    // most one queue entry. Owners can overlap; reserve them separately.
    // Unrelated or later arrivals must also fit before they may qualify.
    size_t faces=1; // one direct publisher without a resident predecessor
    const auto add=[&](size_t n) {
      if (n>SIZE_MAX-faces) return false;
      faces+=n;
      return true;
    };
    if (!add(chunks.GetResidentChunkCount()) || !add(world.GetRenderDemandStore().Size()) ||
        !add(terrain->seeds-before->seeds)) return std::nullopt;
    for (auto n:BoundaryOwnerDomain::CancellationOwners(cache)) if (!add(n)) return std::nullopt;
    for (auto n:BoundaryOwnerDomain::RebuildQueues(cache)) if (!add(n)) return std::nullopt;
    if (face_allowance) faces=std::min(faces,*face_allowance);
    const auto bound=TerrainQueueStorage::Read(*s,terrain->seeds-before->seeds,
        terrain->shores-before->shores,faces);
    const auto clock=chunks.GetInputRevisionIdentity();
    const auto epoch=cache.GetCaptureStore().WorldEpoch();
    if (!bound || !clock || epoch==UINT64_MAX ||
        !s->IsTerrainAdmittedUnionSourceCurrent(world,source)) return std::nullopt;
    return TerrainQueueProfile{*bound,clock,epoch};
  }

  const TerrainQueueStorage &Limit() const noexcept {return limit;}
  bool Terrain(const UWorld &world,const TerrainAdmittedUnionSource &source) const
  {
    if (!Current(world)) return false;
    const auto next=TerrainQueueIngress::Terrain(world,source);
    return next && limit.Covers(*next);
  }
  bool Face(const UWorld &world,MemberCallbackCell cell,glm::ivec3 key,uint8_t mask) const
  {
    if (!Current(world)) return false;
    const auto next=TerrainQueueIngress::Face(world,cell,key,mask);
    return next && limit.Covers(*next);
  }

private:
  TerrainQueueProfile(TerrainQueueStorage value,const std::shared_ptr<const uint64_t> &clock,
                      uint64_t epoch):limit(value),identity(clock),world_epoch(epoch) {}
  bool Current(const UWorld &world) const
  {
    if (world.GetStreamingService()!=limit.owner || identity.expired() ||
        world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch()!=world_epoch) return false;
    const auto clock=world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();
    return !identity.owner_before(clock) && !clock.owner_before(identity);
  }
  TerrainQueueStorage limit;
  std::weak_ptr<const uint64_t> identity;
  uint64_t world_epoch;
};
}
