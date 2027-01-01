#ifndef IUCREATUREACTIVITYSINK_H
#define IUCREATUREACTIVITYSINK_H

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Core/CreatureIntent.h"
#include "Creatures/Core/NpcProfile.h"
#include "Creatures/Ecology/PlantFood.h"
#include "Creatures/Factions/FactionTypes.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include <optional>
#include <utility>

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
  /// Per-creature owner guard target (supports bot-owned pets & sheepdogs).
  virtual CreatureId GuardTargetForCreature(CreatureId) const
  {
    return GuardTarget();
  }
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

  // --- Phase 3: Scenario NPC & Faction sink helpers (mockable with defaults) ---
  virtual std::optional<NpcProfile> GetNpcProfile(CreatureId) const
  {
    return std::nullopt;
  }
  virtual FactionId GetCreatureFaction(CreatureId) const
  {
    return FactionId::Wildlife;
  }
  virtual float GetCreatureHealthFraction(CreatureId) const { return 1.0f; }
  virtual bool HasReadyRangedWeapon(CreatureId) const { return false; }
  virtual bool SelectCombatWeapon(CreatureId, bool /*preferRanged*/)
  {
    return false;
  }
  virtual bool TryEatFoodFromInventory(CreatureId) { return false; }
  virtual bool TryEquipBestGear(CreatureId) { return false; }
  virtual bool TryCraftRoleSupplies(CreatureId) { return false; }
  virtual bool AllowsBotWorldEdits(CreatureId, bool /*autonomous*/) const
  {
    return false;
  }
  virtual bool IsFactionHostile(CreatureId self, CreatureId other) const
  {
    return IsHostileTarget(self, other);
  }
  virtual std::optional<std::pair<CreatureId, glm::vec3>>
  FindFactionAlarmTarget(CreatureId, const glm::vec3 &) const
  {
    return std::nullopt;
  }
  virtual std::optional<std::pair<CreatureId, glm::vec3>>
  FindHuntablePrey(CreatureId, const glm::vec3 &, float /*radius*/) const
  {
    return std::nullopt;
  }
  virtual bool TryTendFarmBlock(CreatureId, const glm::ivec3 &)
  {
    return false;
  }

  // --- Phase 7: Extended role hooks (mockable with safe defaults) ---
  virtual std::optional<std::pair<CreatureId, glm::vec3>>
  FindShearableLivestock(CreatureId, const glm::vec3 &, float /*radius*/) const
  {
    return std::nullopt;
  }
  virtual bool TryShearLivestock(CreatureId, CreatureId /*livestockId*/)
  {
    return false;
  }
  /// Casts/reels fishing rod via UFishingService (player <-> fisherman parity).
  virtual bool TryFishStep(CreatureId, const glm::vec3 & /*bobberPos*/)
  {
    return false;
  }
  virtual bool HasRawFoodToCook(CreatureId) const { return false; }
  virtual bool TryCookAtCampfire(CreatureId, const glm::ivec3 & /*firePos*/)
  {
    return false;
  }
  virtual bool TryDepositSurplusToSettlementChest(CreatureId) { return false; }
  virtual std::optional<glm::vec3>
  FindNextPoiWaypoint(CreatureId, const glm::vec3 & /*currentPos*/) const
  {
    return std::nullopt;
  }
  virtual bool TryBlacksmithForgeStep(CreatureId) { return false; }
  /// Returns next missing block (pos, blockName) to build/repair for autonomous
  /// builder bots (only acted on when AllowsBotWorldEdits(id, true) is true).
  virtual std::optional<std::pair<glm::ivec3, std::string>>
  FindNextBlueprintBlockToPlace(CreatureId, const glm::vec3 & /*anchor*/) const
  {
    return std::nullopt;
  }

  // --- Remediation hooks (mockable with safe defaults) ---
  virtual bool HasOffhandShield(CreatureId) const { return false; }
  virtual bool HasLineOfSightTo(CreatureId,
                                const glm::vec3 & /*targetWorld*/) const
  {
    return true;
  }
  virtual bool SelectWorkTool(CreatureId, const std::string & /*category*/)
  {
    return false;
  }
  virtual bool IsProtectedFromHarvest(CreatureId,
                                      const glm::ivec3 & /*pos*/) const
  {
    return false;
  }
  virtual std::optional<glm::vec3>
  GetActiveDialogPartnerPos(CreatureId) const
  {
    return std::nullopt;
  }
  virtual std::optional<glm::vec3> FindSettlementChestPos(CreatureId) const
  {
    return std::nullopt;
  }
  virtual bool HasSurplusForChest(CreatureId) const { return false; }
  virtual bool TryWithdrawRoleSuppliesFromChest(CreatureId) { return false; }
  virtual bool TryClaimOrOccupyBed(CreatureId, const glm::ivec3 & /*bedPos*/,
                                   bool /*sleeping*/)
  {
    return false;
  }
  virtual bool TryTillOrPlantNear(CreatureId, const glm::vec3 & /*farmAnchor*/)
  {
    return false;
  }
  virtual bool TryPlaceMiningTorch(CreatureId) { return false; }
  virtual bool TryDrinkOrRefillWater(CreatureId) { return false; }
  virtual std::optional<glm::vec3>
  FindNearestFriendlyPoiForRaid(CreatureId,
                                const glm::vec3 & /*origin*/) const
  {
    return std::nullopt;
  }
};

} // namespace cutum

#endif
