#ifndef IUCREATUREACTIVITYSINK_H
#define IUCREATUREACTIVITYSINK_H

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Core/CreatureIntent.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include <optional>

namespace cutum
{

class UWorld;
class UCreatureGroupRegistry;

struct CreatureBehaviorSnapshot
{
  CreatureBehaviorParams behavior;
  CreatureLocomotionCapabilities locomotion;
  CreatureHabitat habitat{CreatureHabitat::Terrestrial};
  CreatureEcologyParams ecology;
  glm::vec3 boundsSize{0.6f, 1.8f, 0.6f};
};

class IUCreatureActivitySink
{
public:
  virtual ~IUCreatureActivitySink() = default;
  virtual std::optional<CreatureActivityView>
  GetCreatureView(CreatureId Id) const = 0;
  virtual std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId Id) const = 0;
  virtual void SetIntent(CreatureId Id, const CreatureIntent &intent) = 0;
  virtual const UWorld &GetWorld() const = 0;
  virtual bool HabitatSurvivalEnabled() const { return true; }
  /// Null while groups are switched off.
  virtual UCreatureGroupRegistry *Groups() { return nullptr; }
  /// Where a leader is, unless it cannot lead now (carried, possessed).
  virtual std::optional<glm::vec3> LeaderOrigin(CreatureId) const
  {
    return std::nullopt;
  }
};

} // namespace cutum

#endif
