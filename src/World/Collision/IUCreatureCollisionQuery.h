#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "World/Math/CollisionVolume.h"
#include <vector>

namespace cutum
{

struct CreatureCollisionBox
{
  CreatureId Id{0};
  CollisionVolume Volume;
};

/// Narrow query interface used by UWorldCollision to query solid creature
/// volumes without linking to UWorldEnvironment or UCreature.
class IUCreatureCollisionQuery
{
public:
  virtual ~IUCreatureCollisionQuery() = default;

  virtual CreatureId GetControlledCreatureId() const = 0;

  virtual bool CheckCreatureCollisionVolume(const CollisionVolume &vol,
                                            CreatureId skipCreatureId) const = 0;

  virtual bool AnyCreatureVolumeOverlapsExcluding(
      const CollisionVolume &vol, CreatureId skipA, CreatureId skipB) const = 0;

  virtual void QueryOverlappingNonPlayerCreatureVolumes(
      const CollisionVolume &vol, CreatureId skipCreatureId,
      CreatureId skipSecondId,
      std::vector<CreatureCollisionBox> &out) const = 0;
};

} // namespace cutum
