#pragma once
#include "World/Streaming/DirtyDeliveryDomain.h"

namespace cutum
{
// Per edit batch. Every immediate candidate may be demoted to Dirty.
// A later DigSeam tick has a separate input and fresh cache predecessor.
struct DirtyEditDomain
{
  struct Limits
  {
    size_t direct{}, immediate{}, per_delivery{};
    ChunkDirtyStorageDomain storage;
  };

  static std::optional<size_t> Direct(size_t blocks, bool neighbors, bool ring, bool gpu)
  {
    // At most one crossed face per axis. The GPU patch adds all six faces.
    const size_t width=ring ? 27 : neighbors ? (gpu ? 7 : 4) : 1;
    if (blocks>INT_MAX/width) return std::nullopt;
    return blocks*width;
  }

  static std::optional<Limits> Batch(const UWorld &world, const UBlockRegistry *registry,
      const std::vector<glm::ivec3> &blocks, bool neighbors, bool ring)
  {
    const auto direct=Direct(blocks.size(),neighbors,ring,world.GetMeshService().GetPreferGpuStorePatch());
    if (!direct) return std::nullopt;
    // The hot pass admits at most one immediate rebuild except for a
    // single block crossing up to three faces. The policy may select more.
    const size_t hot=registry ? std::min(*direct,blocks.size()==1 ? size_t{4} : size_t{1}) : 0;
    return Price(world,*direct,hot);
  }

  static std::optional<Limits> Seam(const UWorld &world)
  {
    const size_t count=world.GetMeshService().GetDigSeamPendingCount() ? 1 : 0;
    return Price(world,count,count);
  }

private:
  static std::optional<Limits> Price(const UWorld &world,size_t direct,size_t immediate)
  {
    const auto cost=DirtyDeliveryDomain::PerDelivery(world);
    if (!cost) return std::nullopt;
    const size_t unit=size_t(*cost);
    if (immediate>(INT_MAX-direct)/unit) return std::nullopt;
    const auto storage=DirtyStreamingReserve{}.Project(world.GetMeshService(),direct+immediate*unit);
    if (!storage) return std::nullopt;
    return Limits{direct,immediate,unit,*storage};
  }
};
}
