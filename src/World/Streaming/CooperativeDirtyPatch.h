#pragma once

#include "World/Core/BlockWorld.h"
#include "World/Core/CooperativeTerrainBounds.h"
#include "World/Streaming/DirtyStreamingReserve.h"

namespace cutum
{
// The creation pass and every warmup retry address the same horizontal
// patch. Bound their union before dispatch, including all overlapping seams.
class CooperativeDirtyPatch
{
  TerrainColumnRectangle centers, halo;
  int low{}, high{};

public:
  CooperativeDirtyPatch(int x0, int x1, int z0, int z1, int minimum, int sea)
      : centers(TerrainColumnRectangle::FromBlocks(x0,x1,z0,z1)),
        halo{centers.min_x-1,centers.max_x+1,centers.min_z-1,centers.max_z+1},
        low(int(std::max<int64_t>(minimum,int64_t(sea)-CHUNK_SIZE))),
        high(int(std::min<int64_t>(INT_MAX,int64_t(sea)+2*CHUNK_SIZE))) {}

  void Apply(UWorldMeshService &mesh) const
  {
    for (auto x=centers.min_x; x<=centers.max_x; ++x)
      for (auto z=centers.min_z; z<=centers.max_z; ++z)
        mesh.MarkTerrainChunkMeshDirty({int(x),0,int(z)},low,high);
  }

  std::optional<size_t> Coordinates() const
  {
    if (low>high || centers.min_x>centers.max_x || centers.min_z>centers.max_z)
      return 0;
    const auto columns=halo.CheckedCount();
    const auto layers=uint64_t(int64_t(FloorDiv(high,CHUNK_SIZE))-FloorDiv(low,CHUNK_SIZE)+1);
    if (!columns || *columns>INT_MAX/layers) return std::nullopt;
    return size_t(*columns*layers);
  }

  bool Contains(glm::ivec3 key) const
  {
    return low<=high && centers.min_x<=centers.max_x && centers.min_z<=centers.max_z &&
           halo.Contains(key.x,key.z) && key.y>=FloorDiv(low,CHUNK_SIZE) &&
           key.y<=FloorDiv(high,CHUNK_SIZE);
  }
};

// ForEachChunk visits exactly the physical map. Its count only bounds that
// walk while the original residency identity and revision remain current.
// The projection is scoped to this world and unchanged creation inputs.
struct CooperativeDirtyPass
{
  CooperativeDirtyPatch patch;
  TerrainResidencySource terrain;
  std::optional<ChunkDirtyStorageDomain> limit;

  template<class World>
  static CooperativeDirtyPass Read(const World &world, CooperativeDirtyPatch patch,
                                    DirtyStreamingReserve reserve)
  {
    const auto &manager=world.GetBlockWorld().GetChunkManager();
    const auto source=manager.GetTerrainResidencySourceSnapshot();
    CooperativeDirtyPass result{patch,source,{}};
    const auto count=patch.Coordinates();
    const auto physical=source.Get(TerrainResidencyCell::GeometryChunks);
    if (count && physical<=INT_MAX-*count && manager.IsTerrainResidencySourceCurrent(source))
      result.limit=reserve.Project(world.GetMeshService(),physical+*count);
    return result;
  }

  template<class World>
  bool Current(const World &world) const
  {
    return limit && world.GetBlockWorld().GetChunkManager().IsTerrainResidencySourceCurrent(terrain)
        && world.GetMeshService().GetCache().GetDirtyStorageSourceSnapshot().owner==limit->owner;
  }

  template<class World>
  bool Contains(const World &world, glm::ivec3 key) const
  {
    return Current(world) &&
           (patch.Contains(key) || world.GetBlockWorld().GetChunkManager().GetChunk(key)!=nullptr);
  }
};
}
