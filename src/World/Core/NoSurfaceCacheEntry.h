#pragma once

#include "World/Core/BlockWorld.h"
#include "World/Mesh/Contracts/SectionNoSurfaceProof.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace cutum
{
// Ring readiness checks light and publication separately. Both need the
// same geometry evidence. Only a fully resident neighborhood is covered by
// the chunk manager's revision clock: absent neighbors can change their AIR
// evidence through terrain or disk callbacks without a chunk mutation.
struct NoSurfaceCacheEntry
{
  SectionGeometryRenderInputs inputs;
  std::optional<SectionNoSurfaceProof> proof;

  // Called immediately after a fresh seven-section capture or exact match.
  void RememberResidentInputs(const UBlockWorld &world, uint64_t epoch)
  {
    clock.reset();
    if (!inputs.valid)
      return;
    for (const auto &stamp : inputs.stamps)
      if (!stamp.incarnation)
        return;
    clock = world.GetChunkManager().GetInputRevisionIdentity();
    revision = clock ? *clock : 0;
    frame = epoch;
  }

  bool CanReuseInputs(const UBlockWorld &world,
                      const std::shared_ptr<const BlockDefinitionCatalog> &catalog,
                      uint64_t epoch) const
  {
    const auto &chunks = world.GetChunkManager();
    if (!clock || frame != epoch || clock != chunks.GetInputRevisionIdentity() ||
        revision != *clock ||
        inputs.world_geometry_identity != chunks.GetGeometryInputRevisionIdentity() ||
        !SameGeometryCatalog(inputs.catalog, catalog))
      return false;
    const auto &p = world.GetVerticalProfile();
    return inputs.profile.MinY == p.MinY && inputs.profile.MaxY == p.MaxY &&
           inputs.profile.SeaLevelY == p.SeaLevelY &&
           inputs.profile.BedrockTopY == p.BedrockTopY && inputs.profile.DatumY == p.DatumY;
  }

  std::shared_ptr<const uint64_t> clock{};
  uint64_t revision{}, frame{};
};
} // namespace cutum
