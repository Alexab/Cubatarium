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
  CreatureId GuardTargetForCreature(CreatureId petId) const override;
  CreatureId FindMate(CreatureId Id) const override;
  void MeetMate(CreatureId self, CreatureId mate) override;
  UCreatureGroupRegistry *Groups() override;
  std::optional<glm::vec3> LeaderOrigin(CreatureId Id) const override;

  std::optional<NpcProfile> GetNpcProfile(CreatureId Id) const override;
  FactionId GetCreatureFaction(CreatureId Id) const override;
  float GetCreatureHealthFraction(CreatureId Id) const override;
  bool HasReadyRangedWeapon(CreatureId Id) const override;
  bool SelectCombatWeapon(CreatureId Id, bool preferRanged) override;
  bool TryEatFoodFromInventory(CreatureId Id) override;
  bool TryEquipBestGear(CreatureId Id) override;
  bool TryCraftRoleSupplies(CreatureId Id) override;
  bool AllowsBotWorldEdits(CreatureId Id, bool autonomous) const override;
  bool IsFactionHostile(CreatureId self, CreatureId other) const override;
  std::optional<std::pair<CreatureId, glm::vec3>>
  FindFactionAlarmTarget(CreatureId self,
                         const glm::vec3 &origin) const override;
  std::optional<std::pair<CreatureId, glm::vec3>>
  FindHuntablePrey(CreatureId self, const glm::vec3 &origin,
                   float radius) const override;
  bool TryTendFarmBlock(CreatureId self, const glm::ivec3 &pos) override;

  std::optional<std::pair<CreatureId, glm::vec3>>
  FindShearableLivestock(CreatureId self, const glm::vec3 &origin,
                         float radius) const override;
  bool TryShearLivestock(CreatureId self, CreatureId livestockId) override;
  bool TryFishStep(CreatureId self, const glm::vec3 &bobberPos) override;
  bool HasRawFoodToCook(CreatureId self) const override;
  bool TryCookAtCampfire(CreatureId self, const glm::ivec3 &firePos) override;
  bool TryDepositSurplusToSettlementChest(CreatureId self) override;
  std::optional<glm::vec3>
  FindNextPoiWaypoint(CreatureId self,
                      const glm::vec3 &currentPos) const override;
  bool TryBlacksmithForgeStep(CreatureId self) override;
  std::optional<std::pair<glm::ivec3, std::string>>
  FindNextBlueprintBlockToPlace(CreatureId self,
                                const glm::vec3 &anchor) const override;

  bool HasOffhandShield(CreatureId self) const override;
  bool HasLineOfSightTo(CreatureId self,
                        const glm::vec3 &targetWorld) const override;
  bool SelectWorkTool(CreatureId self, const std::string &category) override;
  bool IsProtectedFromHarvest(CreatureId self,
                              const glm::ivec3 &pos) const override;
  std::optional<glm::vec3>
  GetActiveDialogPartnerPos(CreatureId self) const override;
  std::optional<glm::vec3> FindSettlementChestPos(CreatureId self) const override;
  bool HasSurplusForChest(CreatureId self) const override;
  bool TryWithdrawRoleSuppliesFromChest(CreatureId self) override;
  bool TryClaimOrOccupyBed(CreatureId self, const glm::ivec3 &bedPos,
                           bool sleeping) override;
  bool TryTillOrPlantNear(CreatureId self, const glm::vec3 &farmAnchor) override;
  bool TryPlaceMiningTorch(CreatureId self) override;
  bool TryDrinkOrRefillWater(CreatureId self) override;
  std::optional<glm::vec3>
  FindNearestFriendlyPoiForRaid(CreatureId self,
                                const glm::vec3 &origin) const override;

private:
  UWorld &World;
};

} // namespace cutum

#endif
