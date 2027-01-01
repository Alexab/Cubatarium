#ifndef IUCREATUREACTIVITYSINK_H
#define IUCREATUREACTIVITYSINK_H

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Core/CreatureIntent.h"
#include "Creatures/Ecology/PlantFood.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include <optional>

namespace cutum
{

class UWorld;
class UCreatureGroupRegistry;
struct CreatureNavigationState;
struct NavigationQuery;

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
  /// Hunger, grazing and hunting.
  virtual bool EcologyEnabled() const { return false; }
  /// Feeds the animal now; the plant follows shortly. False when the plant is
  /// gone or taken.
  virtual bool EatPlant(CreatureId, const ForageSpot &) { return false; }
  /// The other creature is food for this one and may be taken.
  virtual bool IsPrey(CreatureId /*hunter*/, CreatureId /*other*/) const
  {
    return false;
  }
  /// Hitting back is allowed (a dead or a creative player is left alone).
  virtual bool MayFight(CreatureId /*self*/, CreatureId /*other*/) const
  {
    return false;
  }
  /// Whether `other` is an active hostile engagement target for `self`
  /// (e.g. hostile species or recent player attacker for companion bots).
  virtual bool IsHostileTarget(CreatureId /*self*/, CreatureId /*other*/) const
  {
    return false;
  }
  /// Terrestrial A* steering toward `goal`; returns zero vector when no path is
  /// available (caller falls back to local obstacle-avoidance steering).
  virtual glm::vec3 SteerAlongPath(CreatureNavigationState & /*nav*/,
                                   CreatureId /*id*/,
                                   const std::string & /*typeId*/,
                                   const glm::vec3 & /*bodyOrigin*/,
                                   const glm::vec3 & /*goal*/,
                                   const NavigationQuery & /*query*/,
                                   float /*dt*/,
                                   float /*arriveRadius*/ = 0.45f) const
  {
    return glm::vec3(0.0f);
  }
  /// Trust, luring, pets and young.
  virtual bool BondsEnabled() const { return false; }
  /// The player nearby holds something this animal eats.
  virtual bool SeesTreat(CreatureId) const { return false; }
  /// Whom pets drive off now, 0 when nobody.
  virtual CreatureId GuardTarget() const { return 0; }
  /// Another one of its kind that is looking too, 0 when there is none.
  virtual CreatureId FindMate(CreatureId) const { return 0; }
  virtual void MeetMate(CreatureId /*self*/, CreatureId /*mate*/) {}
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
