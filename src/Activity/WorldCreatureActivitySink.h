#ifndef WORLDCREATUREACTIVITYSINK_H
#define WORLDCREATUREACTIVITYSINK_H

#include "Activity/IUCreatureActivitySink.h"

namespace cutum
{

class UWorld;

class UWorldCreatureActivitySink : public IUCreatureActivitySink
{
public:
  explicit UWorldCreatureActivitySink(UWorld &world);

  std::optional<CreatureActivityView>
  GetCreatureView(CreatureId Id) const override;
  std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId Id) const override;
  void SetIntent(CreatureId Id, const CreatureIntent &intent) override;
  const UWorld &GetWorld() const override { return World; }
  bool HabitatSurvivalEnabled() const override;
  bool EcologyEnabled() const override;
  bool EatPlant(CreatureId Id, const ForageSpot &spot) override;
  bool IsPrey(CreatureId hunter, CreatureId other) const override;
  bool MayFight(CreatureId self, CreatureId other) const override;
  bool IsHostileTarget(CreatureId self, CreatureId other) const override;
  glm::vec3 SteerAlongPath(CreatureNavigationState &nav, CreatureId id,
                           const std::string &typeId,
                           const glm::vec3 &bodyOrigin, const glm::vec3 &goal,
                           const NavigationQuery &query, float dt,
                           float arriveRadius = 0.45f) const override;
  bool BondsEnabled() const override;
  bool SeesTreat(CreatureId Id) const override;
  CreatureId GuardTarget() const override;
  CreatureId FindMate(CreatureId Id) const override;
  void MeetMate(CreatureId self, CreatureId mate) override;
  UCreatureGroupRegistry *Groups() override;
  std::optional<glm::vec3> LeaderOrigin(CreatureId Id) const override;

private:
  UWorld &World;
};

} // namespace cutum

#endif
