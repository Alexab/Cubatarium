#pragma once
#include "World/Streaming/BoundaryProjection.h"
#include "World/Streaming/ColumnRelightInstallDomain.h"
#include "World/Streaming/DirtyStreamingReserve.h"

namespace cutum
{
// One owner-thread drain. Read before consuming any result, including
// a previously returned one. The next drain requires fresh inputs.
struct DirtyRelightDomain
{
  using Projection = BoundaryProjection;
  using Install = ColumnRelightInstallDomain;
  using Storage = std::optional<ChunkDirtyStorageDomain>;

  static Projection::Result Footprint(uint64_t targets, uint64_t grounds,
                                      int minimum, int maximum, int sea)
  {
    // Every changed result may invalidate all 26 neighbors. Stale and
    // ownerless supplements refer to the same output list. Also allow
    // one independent first-mesh repair for every returned section.
    const auto plan = Projection::RelitFootprint(targets, grounds, minimum, maximum, sea);
    const auto changes = BoundarySpatialDomain::BatchUpper(targets);
    const auto combined = Projection::Join(Projection::Join(plan, changes),
                                            Projection::Bounds{targets,targets,targets});
    if (!combined || combined->sections > INT_MAX) return std::nullopt;
    return combined;
  }

  template<class World>
  static Storage Drain(const World &world, const Install &source, int effective_cap)
  {
    if (effective_cap < 0) return std::nullopt;
    const auto upper = source.Upper(world,effective_cap);
    if (!upper) return std::nullopt;
    const auto &s = world.GetProceduralSettings();
    return Price(world,Footprint(upper->targets,upper->positions,s.MinHeight,s.MaxHeight,s.SeaLevel));
  }

  template<class World>
  static Storage Batch(World &world, const std::vector<glm::ivec3> &chunks,
                       const std::vector<glm::ivec2> &grounds)
  {
    return Price(world,Projection::RelitBatch(world,chunks,grounds));
  }

  template<class World>
  static Storage Plan(const World &world, const LitApplyPlan &plan,
                      glm::ivec2 column, glm::ivec3 ground)
  {
    if (!ColumnRelitRecordDomain::PlanUpper(world.GetColumnRecords(),plan,column,ground,true))
      return std::nullopt;
    return Price(world,Projection::Plan(plan,column,ground));
  }

private:
  template<class World>
  static Storage Price(const World &world, const Projection::Result &bounds)
  {
    if (!bounds || bounds->sections > INT_MAX) return std::nullopt;
    return DirtyStreamingReserve{}.Project(world.GetMeshService(),size_t(bounds->sections));
  }
};
}
