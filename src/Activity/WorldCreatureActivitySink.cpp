#include "Activity/WorldCreatureActivitySink.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivityNavigation.h"
#include "Activity/Helpers/CreatureHostility.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Game/Crafting/WorldCraftingService.h"
#include "Game/Fishing/FishingService.h"
#include "Game/ModePolicy.h"
#include "Game/Survival/SurvivalSystems.h"
#include "Items/ItemDefinition.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ToolCapabilities.h"
#include "World/Core/World.h"
#include "World/Interaction/BlockPlacementService.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Math/GridMath.h"
#include "World/Poi/WorldPoiRegistry.h"
#include "World/Raycast/BlockRaycast.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace cutum
{

namespace
{

struct SettlementSurplusSpec
{
  InventoryEntryKind Kind;
  const char *Id;
  int Keep;
};

constexpr SettlementSurplusSpec kSettlementSurplus[] = {
    {InventoryEntryKind::Item, "grain", 4},
    {InventoryEntryKind::Item, "bread", 3},
    {InventoryEntryKind::Item, "wool", 2},
    {InventoryEntryKind::Item, "leather", 2},
    {InventoryEntryKind::Item, "raw_fish", 2},
    {InventoryEntryKind::Item, "cooked_fish", 3},
    {InventoryEntryKind::Item, "raw_meat", 2},
    {InventoryEntryKind::Item, "cooked_meat", 3},
    {InventoryEntryKind::Block, "wood", 4},
    {InventoryEntryKind::Block, "stone", 4},
    {InventoryEntryKind::Block, "mtg_cobble", 16},
    {InventoryEntryKind::Item, "coal", 4},
    {InventoryEntryKind::Item, "raw_iron", 2},
    {InventoryEntryKind::Item, "raw_copper", 2},
    {InventoryEntryKind::Item, "raw_gold", 2},
    {InventoryEntryKind::Item, "iron_ingot", 2},
};

int ToolTierScore(const std::string &id)
{
  if (id.find("iron_") == 0)
    return 5;
  if (id.find("copper_") == 0)
    return 4;
  if (id.find("gold_") == 0)
    return 3;
  if (id.find("stone_") == 0)
    return 2;
  if (id.find("wood_") == 0)
    return 1;
  return 1;
}

/// Snapshot cache (audit 4.5): GetBehaviorSnapshot used to re-run a
/// string-keyed definition lookup, copy the whole snapshot and reapply the
/// perception aggro multiplier on every agent query. Entries validate
/// against creature/definition pointer identity, current perception and the
/// storage revision, so reloads and stat changes invalidate naturally.
/// Single-threaded world sim; size-capped against slow id churn.
struct CachedSnapshot
{
  const UCreature *creature{nullptr};
  const CreatureDefinition *def{nullptr};
  int perception{0};
  uint64_t defsRevision{0};
  CreatureBehaviorSnapshot snapshot;
};

constexpr size_t kSnapshotCacheMaxEntries = 1024;
std::unordered_map<CreatureId, CachedSnapshot> gBehaviorSnapshotCache;

} // namespace

UWorldCreatureActivitySink::UWorldCreatureActivitySink(UWorld &world)
    : World(world)
{
}

std::optional<CreatureActivityView>
UWorldCreatureActivitySink::GetCreatureView(CreatureId Id) const
{
  const UCreature *creature = World.GetCreature(Id);
  if (!creature)
  {
    return std::nullopt;
  }
  CreatureActivityView view;
  view.Id = creature->GetId();
  view.bodyOrigin = creature->GetBodyOrigin();
  view.typeId = creature->GetTypeId();
  view.possessed = creature->IsPossessed() || creature->ExternalMotion;
  view.isPlayerCharacter = creature->IsPlayerCharacter();
  view.onGround = creature->GetLocomotion().IsOnGround();
  const CreatureVitals &vitals = creature->GetVitals();
  view.satiety = vitals.satiety / std::max(1.f, vitals.maxSatiety);
  view.thirst = vitals.thirst / std::max(1.f, vitals.maxThirst);
  view.attacker =
      creature->GetDamageMemorySec() > 0.f ? creature->GetLastAttackerId() : 0;
  if (World.IsCreatureBondsEnabled())
  {
    const CreatureBond &bond = creature->GetBond();
    view.trust = bond.trust;
    view.tame = bond.tame;
    view.waiting = bond.waiting;
    view.courting = bond.courtSec > 0.f;
  }
  if (const CreatureDefinition *def =
          World.GetCreatureDefinition(creature->GetTypeId()))
  {
    view.behaviorId = def->behavior.Id;
  }
  return view;
}

std::optional<CreatureBehaviorSnapshot>
UWorldCreatureActivitySink::GetBehaviorSnapshot(CreatureId Id) const
{
  const UCreature *creature = World.GetCreature(Id);
  if (!creature)
  {
    gBehaviorSnapshotCache.erase(Id);
    return std::nullopt;
  }
  const CreatureDefinition *def =
      World.GetCreatureDefinition(creature->GetTypeId());
  if (!def)
  {
    gBehaviorSnapshotCache.erase(Id);
    return std::nullopt;
  }
  const auto &storage = World.GetCreatureDefinitionStorage();
  const uint64_t revision =
      storage ? storage->Revision.load(std::memory_order_relaxed) : 0;
  const int perception = creature->GetAttributes().perception;
  if (const auto it = gBehaviorSnapshotCache.find(Id);
      it != gBehaviorSnapshotCache.end() && it->second.creature == creature &&
      it->second.def == def && it->second.perception == perception &&
      it->second.defsRevision == revision)
  {
    // Live box, not the species box: it turns with the body (X/Z swap).
    CreatureBehaviorSnapshot cached = it->second.snapshot;
    cached.boundsSize = creature->GetBounds().profile.restSizeBlocks;
    return cached;
  }

  CreatureBehaviorSnapshot snapshot;
  snapshot.behavior = def->behavior;
  snapshot.locomotion = def->locomotion;
  snapshot.habitat = def->habitat;
  snapshot.ecology = def->ecology;
  snapshot.boundsSize = creature->GetBounds().profile.restSizeBlocks;
  const float perceptionMul = 0.5f + static_cast<float>(perception) / 20.f;
  snapshot.behavior.aggroRadius *= perceptionMul;

  if (gBehaviorSnapshotCache.size() >= kSnapshotCacheMaxEntries)
  {
    gBehaviorSnapshotCache.clear();
  }
  CachedSnapshot &entry = gBehaviorSnapshotCache[Id];
  entry.creature = creature;
  entry.def = def;
  entry.perception = perception;
  entry.defsRevision = revision;
  entry.snapshot = snapshot;
  return snapshot;
}

UCreatureGroupRegistry *UWorldCreatureActivitySink::Groups()
{
  return World.IsCreatureGroupsEnabled() ? &World.GetCreatureGroups() : nullptr;
}

std::optional<glm::vec3>
UWorldCreatureActivitySink::LeaderOrigin(CreatureId Id) const
{
  const UCreature *creature = World.GetCreature(Id);
  if (!creature || creature->ExternalMotion || creature->IsPossessed())
  {
    return std::nullopt;
  }
  return creature->GetBodyOrigin();
}

bool UWorldCreatureActivitySink::HabitatSurvivalEnabled() const
{
  return World.IsCreatureHabitatSurvivalEnabled();
}

bool UWorldCreatureActivitySink::EcologyEnabled() const
{
  return World.IsCreatureEcologyEnabled();
}

bool UWorldCreatureActivitySink::EatPlant(CreatureId Id, const ForageSpot &spot)
{
  UCreature *creature = World.GetCreature(Id);
  return creature &&
         World.GetCreatureEcology().EatPlant(World, *creature, spot);
}

bool UWorldCreatureActivitySink::IsPrey(CreatureId hunter,
                                        CreatureId other) const
{
  const UCreature *self = World.GetCreature(hunter);
  const UCreature *prey = World.GetCreature(other);
  if (!self || !prey || !UCreatureEcology::IsAvailablePrey(World, *prey))
  {
    return false;
  }
  const CreatureDefinition *def =
      World.GetCreatureDefinition(self->GetTypeId());
  return def && def->ecology.diet &&
         def->ecology.diet->Hunts(prey->GetTypeId());
}

bool UWorldCreatureActivitySink::MayFight(CreatureId self,
                                          CreatureId other) const
{
  const UCreature *enemy = World.GetCreature(other);
  if (!enemy || other == self)
  {
    return false;
  }
  if (const UCreature *own = World.GetCreature(self);
      own && own->GetBond().tame &&
      (enemy->IsPlayerCharacter() || enemy->GetBond().tame))
  {
    return false;
  }
  if (enemy->IsPlayerCharacter() ||
      other == World.GetControlledCreatureId())
  {
    return !World.IsPlayerDead() &&
           ModePolicy::AllowsHostileAggro(World.GetGameMode(),
                                          World.GetDifficulty());
  }
  return true;
}

bool UWorldCreatureActivitySink::IsHostileTarget(CreatureId self,
                                                 CreatureId other) const
{
  return IsHostileEngagementTarget(World, self, other);
}

glm::vec3 UWorldCreatureActivitySink::SteerAlongPath(
    CreatureNavigationState &nav, CreatureId id, const std::string &typeId,
    const glm::vec3 &bodyOrigin, const glm::vec3 &goal,
    const NavigationQuery &query, float dt, float arriveRadius) const
{
  return SteerCreatureAlongPath(nav, World, bodyOrigin, goal, query, dt,
                                arriveRadius, id, typeId)
      .move_dir;
}

bool UWorldCreatureActivitySink::BondsEnabled() const
{
  return World.IsCreatureBondsEnabled();
}

bool UWorldCreatureActivitySink::SeesTreat(CreatureId Id) const
{
  const UCreature *animal = World.GetCreature(Id);
  return animal && World.GetCreatureBonds().SeesTreat(World, *animal);
}

CreatureId UWorldCreatureActivitySink::GuardTarget() const
{
  return World.GetCreatureBonds().GuardTarget();
}

CreatureId
UWorldCreatureActivitySink::GuardTargetForCreature(CreatureId petId) const
{
  if (const UCreature *pet = World.GetCreature(petId))
  {
    const CreatureId ownerId = pet->GetBond().ownerId;
    if (ownerId != 0)
      return World.GetCreatureBonds().GuardTargetForOwner(ownerId);
  }
  return World.GetCreatureBonds().GuardTarget();
}

CreatureId UWorldCreatureActivitySink::FindMate(CreatureId Id) const
{
  const UCreature *animal = World.GetCreature(Id);
  return animal ? World.GetCreatureBonds().FindMate(World, *animal) : 0;
}

void UWorldCreatureActivitySink::MeetMate(CreatureId self, CreatureId mate)
{
  World.GetCreatureBonds().NoteMeeting(self, mate);
}

void UWorldCreatureActivitySink::SetIntent(CreatureId Id,
                                           const CreatureIntent &intent)
{
  if (UCreature *creature = World.GetCreature(Id))
  {
    creature->SetIntent(intent);
    if (UCreatureGroupRegistry *groups = Groups())
    {
      // Every order of a leader passes here, whichever brain gave it.
      groups->PublishCourse(Id, {intent.moveDirWorld, intent.moveSpeed > 0.f,
                                 intent.land});
    }
  }
}

std::optional<NpcProfile>
UWorldCreatureActivitySink::GetNpcProfile(CreatureId Id) const
{
  const UCreature *c = World.GetCreature(Id);
  if (!c || !c->IsScenarioNpc())
    return std::nullopt;
  return c->GetNpcProfile();
}

FactionId UWorldCreatureActivitySink::GetCreatureFaction(CreatureId Id) const
{
  const UCreature *c = World.GetCreature(Id);
  return c ? World.ResolveCreatureFaction(*c) : FactionId::Wildlife;
}

float UWorldCreatureActivitySink::GetCreatureHealthFraction(CreatureId Id) const
{
  const UCreature *c = World.GetCreature(Id);
  if (!c)
    return 0.f;
  const auto &v = c->GetVitals();
  return v.health / std::max(1.f, v.maxHealth);
}

bool UWorldCreatureActivitySink::HasReadyRangedWeapon(CreatureId Id) const
{
  const UCreature *c = World.GetCreature(Id);
  const auto *items = World.GetItemDefinitionStorage();
  if (!c || !items || !c->GetActorCapabilities().canShootRanged)
    return false;
  const auto &inv = c->GetInventory();
  for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
  {
    const auto &e = inv.GetSlot(s);
    if (e.empty || e.broken || e.kind != InventoryEntryKind::Item)
      continue;
    const auto *def = items->Get(e.Id);
    if (def && def->Ranged.Enabled)
    {
      if (def->Ranged.AmmoId.empty() ||
          inv.Count(InventoryEntryKind::Item, def->Ranged.AmmoId) > 0)
        return true;
    }
  }
  return false;
}

bool UWorldCreatureActivitySink::SelectCombatWeapon(CreatureId Id,
                                                    bool preferRanged)
{
  UCreature *c = World.GetCreature(Id);
  const auto *items = World.GetItemDefinitionStorage();
  if (!c || !items)
    return false;
  auto &inv = c->GetInventory();
  size_t bestSlot = UCreatureInventory::kSlotCount;
  int bestScore = -1;
  for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
  {
    const auto &e = inv.GetSlot(s);
    if (e.empty || e.broken || e.kind != InventoryEntryKind::Item)
      continue;
    const auto *def = items->Get(e.Id);
    if (!def)
      continue;
    if (preferRanged && def->Ranged.Enabled)
    {
      const bool hasAmmo =
          def->Ranged.AmmoId.empty() ||
          inv.Count(InventoryEntryKind::Item, def->Ranged.AmmoId) > 0;
      if (hasAmmo)
      {
        inv.SetActiveSlot(s / UCreatureInventory::kSlotsPerRow,
                          s % UCreatureInventory::kSlotsPerRow);
        return true;
      }
    }
    const int dmg = def->Tool.Damage.FleshyOrMelee();
    if (!def->Ranged.Enabled && dmg > bestScore)
    {
      bestScore = dmg;
      bestSlot = s;
    }
  }
  if (bestSlot < UCreatureInventory::kSlotCount)
  {
    inv.SetActiveSlot(bestSlot / UCreatureInventory::kSlotsPerRow,
                      bestSlot % UCreatureInventory::kSlotsPerRow);
    return true;
  }
  return false;
}

bool UWorldCreatureActivitySink::TryEatFoodFromInventory(CreatureId Id)
{
  UCreature *c = World.GetCreature(Id);
  const auto *items = World.GetItemDefinitionStorage();
  if (!c || !items || !c->GetActorCapabilities().canUseInventory)
    return false;
  auto &inv = c->GetInventory();
  size_t bestSlot = UCreatureInventory::kSlotCount;
  float bestRestore = 0.f;
  for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
  {
    const auto &e = inv.GetSlot(s);
    if (e.empty || e.broken || e.kind != InventoryEntryKind::Item)
      continue;
    const auto *def = items->Get(e.Id);
    if (!def || def->Use.Action != ItemUseActionKind::Eat)
      continue;
    const float score = def->Use.Satiety + def->Use.Health * 1.5f;
    if (score > bestRestore)
    {
      bestRestore = score;
      bestSlot = s;
    }
  }
  if (bestSlot >= UCreatureInventory::kSlotCount)
    return false;
  const std::string itemId = inv.GetSlot(bestSlot).Id;
  const auto *def = items->Get(itemId);
  if (!def)
    return false;
  if (!inv.Consume(InventoryEntryKind::Item, itemId, 1))
    return false;
  auto &v = c->GetVitals();
  v.satiety = std::min(v.maxSatiety, v.satiety + def->Use.Satiety);
  v.health = std::min(v.maxHealth, v.health + def->Use.Health);
  v.thirst = std::min(v.maxThirst, v.thirst + def->Use.Thirst);
  return true;
}

bool UWorldCreatureActivitySink::TryEquipBestGear(CreatureId Id)
{
  UCreature *c = World.GetCreature(Id);
  const auto *items = World.GetItemDefinitionStorage();
  if (!c || !items || !c->GetActorCapabilities().canUseInventory)
    return false;
  auto &inv = c->GetInventory();
  bool changed = false;

  static constexpr const char *kSlotNames[4] = {"head", "chest", "legs", "feet"};
  auto armorRating = [&](const InventoryEntryRef &e) -> int
  {
    if (e.empty || e.broken || e.kind != InventoryEntryKind::Item)
      return 0;
    const auto *def = items->Get(e.Id);
    if (!def)
      return 0;
    const auto it = def->Armor.ArmorGroups.find("fleshy");
    return it == def->Armor.ArmorGroups.end() ? 0 : it->second;
  };

  for (size_t slot = 0; slot < UCreatureInventory::kArmorSlotCount; ++slot)
  {
    const int curRating = armorRating(inv.GetEquippedArmor(slot));
    size_t bestIdx = UCreatureInventory::kSlotCount;
    int bestRating = curRating;
    for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
    {
      const auto &e = inv.GetSlot(s);
      if (e.empty || e.broken || e.kind != InventoryEntryKind::Item)
        continue;
      const auto *def = items->Get(e.Id);
      if (!def)
        continue;
      if (std::find(def->Armor.Slots.begin(), def->Armor.Slots.end(),
                    kSlotNames[slot]) == def->Armor.Slots.end())
        continue;
      const int rating = armorRating(e);
      if (rating > bestRating)
      {
        bestRating = rating;
        bestIdx = s;
      }
    }
    if (bestIdx < UCreatureInventory::kSlotCount)
    {
      InventoryEntryRef piece = inv.GetSlot(bestIdx);
      piece.count = 1;
      if (inv.EquipArmor(slot, piece, *items, true))
        changed = true;
    }
  }

  // Equip shield into offhand if empty and available
  if (inv.GetEquippedOffhand().empty)
  {
    for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
    {
      const auto &e = inv.GetSlot(s);
      if (e.empty || e.broken || e.kind != InventoryEntryKind::Item)
        continue;
      const auto *def = items->Get(e.Id);
      if (def && def->Block.Enabled)
      {
        InventoryEntryRef shield = e;
        shield.count = 1;
        if (inv.EquipOffhand(shield, *items, true))
        {
          changed = true;
          break;
        }
      }
    }
  }

  return changed;
}

bool UWorldCreatureActivitySink::TryCraftRoleSupplies(CreatureId Id)
{
  UCreature *c = World.GetCreature(Id);
  if (!c || !c->GetActorCapabilities().canCraft)
    return false;
  auto &crafting = World.GetCraftingService();
  auto &inv = c->GetInventory();
  std::string reason;
  // Opportunistic role crafting: arrows for archers/hunters, bread from grain,
  // or repairing active tool if worn.
  if (c->IsScenarioNpc() && IsRangedPreferredRole(c->GetNpcProfile().RoleId) &&
      inv.Count(InventoryEntryKind::Item, "arrow") < 8)
  {
    if (crafting.TryCraftForCreature(World, *c, "arrow", 1, &reason))
      return true;
  }
  if (inv.Count(InventoryEntryKind::Item, "grain") >= 3)
  {
    if (crafting.TryCraftForCreature(World, *c, "bread", 1, &reason))
      return true;
  }
  return crafting.TryRepairActiveForCreature(World, *c, &reason);
}

bool UWorldCreatureActivitySink::AllowsBotWorldEdits(CreatureId Id,
                                                     bool autonomous) const
{
  const UCreature *c = World.GetCreature(Id);
  if (!c)
    return false;
  return AllowsBotWorldEdit(World.GetBotWorldEditPolicy(), autonomous);
}

bool UWorldCreatureActivitySink::IsFactionHostile(CreatureId selfId,
                                                  CreatureId otherId) const
{
  if (selfId == 0 || otherId == 0 || selfId == otherId)
    return false;
  const UCreature *self = World.GetCreature(selfId);
  const UCreature *other = World.GetCreature(otherId);
  if (!self || !other)
    return false;

  const FactionId selfFaction = World.ResolveCreatureFaction(*self);
  const FactionId otherFaction = World.ResolveCreatureFaction(*other);
  const bool otherIsPlayerSide =
      other->IsPlayerCharacter() || otherId == World.GetControlledCreatureId() ||
      otherFaction == FactionId::Player;
  const bool allowAggro =
      !World.IsPlayerDead() &&
      ModePolicy::AllowsHostileAggro(World.GetGameMode(),
                                     World.GetDifficulty());

  CreatureId playerId = 0;
  if (other->IsPlayerCharacter())
    playerId = otherId;
  else if (self->IsPlayerCharacter())
    playerId = selfId;
  else if (self->IsScenarioNpc() && self->GetNpcProfile().OwnerId != 0)
    playerId = self->GetNpcProfile().OwnerId;
  else if (other->IsScenarioNpc() && other->GetNpcProfile().OwnerId != 0)
    playerId = other->GetNpcProfile().OwnerId;

  uint64_t settlementId = 0;
  if (self->IsScenarioNpc() && self->GetNpcProfile().SettlementId != 0)
    settlementId = self->GetNpcProfile().SettlementId;
  else if (other->IsScenarioNpc() && other->GetNpcProfile().SettlementId != 0)
    settlementId = other->GetNpcProfile().SettlementId;

  // Recent direct retaliation: if `other` hurt `self` recently, fight back
  // unless `other` is our own owner or a protected peaceful/creative player.
  if (self->GetDamageMemorySec() > 0.f && self->GetLastAttackerId() == otherId)
  {
    if (!otherIsPlayerSide || allowAggro)
    {
      if (!self->IsScenarioNpc() || self->GetNpcProfile().OwnerId != otherId)
        return true;
    }
  }

  return World.GetFactionSystem().IsHostile(selfFaction, otherFaction, playerId,
                                            settlementId, otherIsPlayerSide,
                                            allowAggro);
}

std::optional<std::pair<CreatureId, glm::vec3>>
UWorldCreatureActivitySink::FindFactionAlarmTarget(
    CreatureId selfId, const glm::vec3 &origin) const
{
  const UCreature *self = World.GetCreature(selfId);
  if (!self)
    return std::nullopt;
  const FactionId selfFaction = World.ResolveCreatureFaction(*self);
  const auto alarm =
      World.GetFactionSystem().FindActiveAlarm(selfFaction, origin);
  if (!alarm || alarm->AggressorId == 0 || alarm->AggressorId == selfId)
    return std::nullopt;
  const UCreature *aggressor = World.GetCreature(alarm->AggressorId);
  if (!aggressor)
    return std::nullopt;
  const bool otherIsPlayer =
      aggressor->IsPlayerCharacter() ||
      alarm->AggressorId == World.GetControlledCreatureId();
  if (otherIsPlayer &&
      (World.IsPlayerDead() ||
       !ModePolicy::AllowsHostileAggro(World.GetGameMode(),
                                      World.GetDifficulty())))
  {
    return std::nullopt;
  }
  return std::make_pair(alarm->AggressorId, aggressor->GetBodyOrigin());
}

std::optional<std::pair<CreatureId, glm::vec3>>
UWorldCreatureActivitySink::FindHuntablePrey(CreatureId selfId,
                                             const glm::vec3 &origin,
                                             float radius) const
{
  const auto neighbors =
      World.QueryCreatureNeighborsInRadius(origin, radius, selfId);
  CreatureId bestId = 0;
  glm::vec3 bestPos{0.f};
  float bestDistSq = radius * radius;
  for (const auto &n : neighbors)
  {
    const UCreature *cand = World.GetCreature(n.Id);
    if (!cand || cand->IsPlayerCharacter() || cand->IsPossessed() ||
        cand->IsScenarioNpc() || cand->GetBond().tame)
      continue;
    const std::string &t = cand->GetTypeId();
    const bool huntable = (t == "bunny" || t == "warthog" || t == "cow" ||
                           t == "sheep" || t == "pig" || t == "chicken" ||
                           t == "rabbit" || t == "deer" || t == "boar");
    if (!huntable)
      continue;
    const glm::vec3 d = n.bodyOrigin - origin;
    const float distSq = d.x * d.x + d.z * d.z;
    if (distSq < bestDistSq)
    {
      bestDistSq = distSq;
      bestId = n.Id;
      bestPos = n.bodyOrigin;
    }
  }
  if (bestId == 0)
    return std::nullopt;
  return std::make_pair(bestId, bestPos);
}

bool UWorldCreatureActivitySink::TryTendFarmBlock(CreatureId selfId,
                                                  const glm::ivec3 &pos)
{
  UCreature *c = World.GetCreature(selfId);
  if (!c || !AllowsBotWorldEdit(World.GetBotWorldEditPolicy(), false))
    return false;
  const BlockId block = World.GetBlockWorld().GetBlock(pos);
  const std::string &blockName = World.GetBlockRegistry().GetTypeNameById(block);
  if (blockName.empty())
    return false;

  // Harvest grass/tall grass or crop blocks into grain/seeds in inventory.
  if (blockName.find("wheat") != std::string::npos ||
      blockName.find("crop") != std::string::npos ||
      blockName.find("grass_tall") != std::string::npos ||
      blockName.find("tall_grass") != std::string::npos)
  {
    World.GetBlockWorld().SetBlock(pos, BLOCK_AIR);
    World.RelightPlayerEdit({pos}, pos.y);
    World.InvalidateBlockMesh();
    c->GetInventory().AddItem("grain", 1);
    c->GetInventory().AddItem("seeds", 1);
    return true;
  }
  return false;
}

std::optional<std::pair<CreatureId, glm::vec3>>
UWorldCreatureActivitySink::FindShearableLivestock(CreatureId selfId,
                                                   const glm::vec3 &origin,
                                                   float radius) const
{
  const auto neighbors =
      World.QueryCreatureNeighborsInRadius(origin, radius, selfId);
  CreatureId bestId = 0;
  glm::vec3 bestPos{0.f};
  float bestDistSq = radius * radius;
  for (const auto &n : neighbors)
  {
    const UCreature *cand = World.GetCreature(n.Id);
    if (!cand || cand->GetTypeId() != "sheep" || cand->GetBond().IsYoung())
      continue;
    const glm::vec3 d = n.bodyOrigin - origin;
    const float d2 = d.x * d.x + d.z * d.z;
    if (d2 < bestDistSq)
    {
      bestDistSq = d2;
      bestId = n.Id;
      bestPos = n.bodyOrigin;
    }
  }
  if (bestId == 0)
    return std::nullopt;
  return std::make_pair(bestId, bestPos);
}

bool UWorldCreatureActivitySink::TryShearLivestock(CreatureId selfId,
                                                   CreatureId livestockId)
{
  UCreature *self = World.GetCreature(selfId);
  UCreature *sheep = World.GetCreature(livestockId);
  if (!self || !sheep)
    return false;
  // Claim sheep ownership for shepherd (Phase 1 Bond.ownerId).
  if (sheep->GetBond().ownerId == 0)
  {
    sheep->GetBond().tame = true;
    sheep->GetBond().ownerId = selfId;
  }
  auto &inv = self->GetInventory();
  // Select shears if present in inventory.
  for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
  {
    const auto &e = inv.GetSlot(s);
    if (!e.empty && !e.broken && e.Id == "shears")
    {
      inv.SetActiveSlot(s / UCreatureInventory::kSlotsPerRow,
                        s % UCreatureInventory::kSlotsPerRow);
      break;
    }
  }
  std::string reason;
  return USurvivalSystems::Instance().UseOnCreatureForCreature(
      World, *self, livestockId, reason);
}

bool UWorldCreatureActivitySink::TryFishStep(CreatureId selfId,
                                             const glm::vec3 &bobberPos)
{
  UCreature *self = World.GetCreature(selfId);
  if (!self || !self->GetActorCapabilities().canFish)
    return false;
  if (!SelectWorkTool(selfId, "fishing_rod"))
    return false;
  auto &fishing = World.GetFishingService();
  // Wait quietly while line is cast and not yet biting.
  if (fishing.IsCasting(selfId) && !fishing.IsBiting(selfId))
    return true;
  std::string caughtId;
  std::string status;
  const uint64_t seed =
      static_cast<uint64_t>(World.GetWorldSeed()) ^
      static_cast<uint64_t>(selfId * 0x9e3779b9ULL) ^
      static_cast<uint64_t>(World.GetWeatherSimulationTimeSec() * 10.0);
  if (!fishing.CastOrReel(selfId, bobberPos, World.DominantBiomeIdAt(bobberPos),
                          World.IsStormyWeather(), seed, caughtId, status))
  {
    return false;
  }
  if (!caughtId.empty())
  {
    InventoryEntryRef e;
    e.kind = InventoryEntryKind::Item;
    e.Id = caughtId;
    e.count = 1;
    e.empty = false;
    auto &inv = self->GetInventory();
    const auto ins = inv.Insert(e);
    if (ins.remainder > 0 && ModePolicy::DropsBlocksOnBreak(World.GetGameMode()))
    {
      e.count = ins.remainder;
      World.GetItemSystem().SpawnStack(
          self->GetBodyOrigin() + glm::vec3(0.f, 0.5f, 0.f), e,
          DomainForMode(World.GetGameMode()));
    }
    if (auto *active = inv.GetActiveEntryRef(); active && !active->broken)
    {
      if (const auto *items = World.GetItemDefinitionStorage())
      {
        if (const auto *def = items->Get(active->Id))
        {
          ApplyItemWear(*active, *def,
                        1.f / std::max(1, def->Tool.PunchAttackUses > 0
                                              ? def->Tool.PunchAttackUses
                                              : 64),
                        IsToolWearEnabled(World.GetGameMode(),
                                          World.GetDifficulty()));
        }
      }
    }
  }
  return true;
}

bool UWorldCreatureActivitySink::HasRawFoodToCook(CreatureId selfId) const
{
  const UCreature *self = World.GetCreature(selfId);
  if (!self || !self->GetActorCapabilities().canUseInventory)
    return false;
  const auto &inv = self->GetInventory();
  return inv.Count(InventoryEntryKind::Item, "raw_fish") > 0 ||
         inv.Count(InventoryEntryKind::Item, "raw_meat") > 0 ||
         inv.Count(InventoryEntryKind::Item, "grain") > 0;
}

bool UWorldCreatureActivitySink::TryCookAtCampfire(CreatureId selfId,
                                                   const glm::ivec3 &firePos)
{
  UCreature *self = World.GetCreature(selfId);
  if (!self)
    return false;
  auto &store = World.GetBlockStateStore();
  auto &inv = self->GetInventory();
  std::string cooked;
  if (store.TakeCookedOutput(firePos, cooked))
  {
    InventoryEntryRef e;
    e.kind = InventoryEntryKind::Item;
    e.Id = cooked;
    e.count = 1;
    e.empty = false;
    const auto ins = inv.Insert(e);
    if (ins.remainder > 0 && ModePolicy::DropsBlocksOnBreak(World.GetGameMode()))
    {
      e.count = ins.remainder;
      World.GetItemSystem().SpawnStack(
          self->GetBodyOrigin() + glm::vec3(0.f, 0.5f, 0.f), e,
          DomainForMode(World.GetGameMode()));
    }
    return true;
  }
  for (const char *rawId : {"raw_fish", "raw_meat", "grain"})
  {
    if (inv.Count(InventoryEntryKind::Item, rawId) > 0 &&
        store.StartCooking(firePos, rawId))
    {
      inv.Consume(InventoryEntryKind::Item, rawId, 1);
      return true;
    }
  }
  return false;
}

bool UWorldCreatureActivitySink::TryDepositSurplusToSettlementChest(
    CreatureId selfId)
{
  UCreature *self = World.GetCreature(selfId);
  if (!self || !self->IsScenarioNpc())
    return false;
  const uint64_t sid = self->GetNpcProfile().SettlementId;
  if (sid == 0)
    return false;
  const auto chestOpt = World.GetPoiRegistry().FindNearestChestForSettlement(
      sid, self->GetBodyOrigin());
  if (!chestOpt)
    return false;
  const glm::ivec3 chestPos = *chestOpt;
  if (glm::distance(self->GetBodyOrigin(), glm::vec3(chestPos)) > 6.f)
    return false;

  auto &inv = self->GetInventory();
  auto &store = World.GetBlockStateStore();
  bool deposited = false;
  for (const auto &sp : kSettlementSurplus)
  {
    const int have = inv.Count(sp.Kind, sp.Id);
    if (have > sp.Keep)
    {
      if (store.TransferFromActorToChest(chestPos, inv, sp.Kind, sp.Id,
                                         have - sp.Keep, selfId))
        deposited = true;
    }
  }
  return deposited;
}

std::optional<glm::vec3>
UWorldCreatureActivitySink::FindNextPoiWaypoint(CreatureId selfId,
                                                const glm::vec3 &currentPos) const
{
  (void)selfId;
  const auto &pois = World.GetPoiRegistry().GetPois();
  std::vector<const WorldPoiRecord *> friendly;
  friendly.reserve(pois.size());
  for (const auto &p : pois)
  {
    if (p.Kind != PoiKind::BanditCamp)
      friendly.push_back(&p);
  }
  if (friendly.empty())
    return std::nullopt;

  std::sort(friendly.begin(), friendly.end(),
            [](const WorldPoiRecord *a, const WorldPoiRecord *b)
            { return a->Id < b->Id; });

  size_t nearestIdx = 0;
  float nearestDist = std::numeric_limits<float>::max();
  for (size_t i = 0; i < friendly.size(); ++i)
  {
    const glm::vec3 anchor(static_cast<float>(friendly[i]->Anchor.x),
                           static_cast<float>(friendly[i]->Anchor.y) + 1.f,
                           static_cast<float>(friendly[i]->Anchor.z));
    const float d = glm::distance(currentPos, anchor);
    if (d < nearestDist)
    {
      nearestDist = d;
      nearestIdx = i;
    }
  }

  size_t pickIdx = nearestIdx;
  if (friendly.size() == 1)
  {
    if (nearestDist <= 14.f)
      return std::nullopt;
  }
  else
  {
    // Advance deterministically around the ring of non-bandit POIs so
    // wandering traders visit every settlement instead of oscillating.
    pickIdx = (nearestIdx + 1) % friendly.size();
  }

  const WorldPoiRecord *best = friendly[pickIdx];
  return glm::vec3(static_cast<float>(best->Anchor.x),
                   static_cast<float>(best->Anchor.y) + 1.f,
                   static_cast<float>(best->Anchor.z));
}

bool UWorldCreatureActivitySink::TryBlacksmithForgeStep(CreatureId selfId)
{
  UCreature *self = World.GetCreature(selfId);
  if (!self || !self->GetActorCapabilities().canCraft)
    return false;
  TryWithdrawRoleSuppliesFromChest(selfId);
  auto &crafting = World.GetCraftingService();
  auto &inv = self->GetInventory();
  std::string reason;
  if (inv.Count(InventoryEntryKind::Item, "raw_iron") > 0)
  {
    if (crafting.TryCraftForCreature(World, *self, "iron_ingot", 1, &reason))
      return true;
  }
  if (inv.Count(InventoryEntryKind::Item, "iron_ingot") >= 2 &&
      inv.Count(InventoryEntryKind::Item, "stick") >= 1)
  {
    if (crafting.TryCraftForCreature(World, *self, "iron_sword", 1, &reason))
      return true;
  }
  return crafting.TryRepairActiveForCreature(World, *self, &reason);
}

std::optional<std::pair<glm::ivec3, std::string>>
UWorldCreatureActivitySink::FindNextBlueprintBlockToPlace(
    CreatureId selfId, const glm::vec3 &anchor) const
{
  const UCreature *self = World.GetCreature(selfId);
  if (!self || !AllowsBotWorldEdit(World.GetBotWorldEditPolicy(), true))
    return std::nullopt;
  if (self->GetInventory().Count(InventoryEntryKind::Block, "mtg_cobble") <= 0)
    return std::nullopt;
  // Simple village road/foundation repair blueprint around anchor: patch any
  // air hole directly under the 5x5 plaza floor around WorkPos with mtg_cobble.
  const int ax = static_cast<int>(std::floor(anchor.x));
  const int ay = static_cast<int>(std::floor(anchor.y)) - 1;
  const int az = static_cast<int>(std::floor(anchor.z));
  for (int dx = -2; dx <= 2; ++dx)
  {
    for (int dz = -2; dz <= 2; ++dz)
    {
      const glm::ivec3 cell(ax + dx, ay, az + dz);
      if (World.GetBlockWorld().GetBlock(cell) == BLOCK_AIR)
      {
        return std::make_pair(cell, std::string("mtg_cobble"));
      }
    }
  }
  return std::nullopt;
}

bool UWorldCreatureActivitySink::HasOffhandShield(CreatureId selfId) const
{
  const UCreature *self = World.GetCreature(selfId);
  const auto *items = World.GetItemDefinitionStorage();
  if (!self || !items)
    return false;
  const auto &off = self->GetInventory().GetEquippedOffhand();
  if (off.empty || off.broken || off.kind != InventoryEntryKind::Item)
    return false;
  const auto *def = items->Get(off.Id);
  return def && def->Block.Enabled;
}

bool UWorldCreatureActivitySink::HasLineOfSightTo(
    CreatureId selfId, const glm::vec3 &targetWorld) const
{
  const UCreature *self = World.GetCreature(selfId);
  if (!self)
    return false;
  const glm::vec3 eye = self->GetBodyOrigin() + glm::vec3(0.f, 1.4f, 0.f);
  const glm::vec3 aim = targetWorld + glm::vec3(0.f, 0.9f, 0.f);
  const glm::vec3 delta = aim - eye;
  const float dist = glm::length(delta);
  if (dist < 0.25f)
    return true;
  const auto hit = RaycastSolidBlocks(World.GetBlockWorld(),
                                      World.GetBlockRegistry(), eye,
                                      delta / dist, dist,
                                      BlockRaycastTargetMode::SolidOnly);
  return !hit.has_value() || hit->distance >= dist - 0.5f;
}

bool UWorldCreatureActivitySink::SelectWorkTool(CreatureId selfId,
                                                const std::string &category)
{
  UCreature *self = World.GetCreature(selfId);
  const auto *items = World.GetItemDefinitionStorage();
  if (!self || !items)
    return false;
  auto &inv = self->GetInventory();
  size_t bestSlot = UCreatureInventory::kSlotCount;
  int bestScore = -1;
  for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
  {
    const auto &e = inv.GetSlot(s);
    if (e.empty || e.broken || e.kind != InventoryEntryKind::Item)
      continue;
    const auto *def = items->Get(e.Id);
    if (!def)
      continue;
    bool match = false;
    if (category == "axe")
      match = e.Id.find("_axe") != std::string::npos ||
              def->Tool.GroupCaps.count("choppy") > 0;
    else if (category == "pickaxe")
      match = e.Id.find("_pickaxe") != std::string::npos ||
              def->Tool.GroupCaps.count("cracky") > 0;
    else if (category == "hoe")
      match = e.Id.find("_hoe") != std::string::npos ||
              def->Use.Interaction == "till";
    else if (category == "fishing_rod")
      match = e.Id == "fishing_rod" || def->Use.Interaction == "fish";
    else if (category == "seeds")
      match = e.Id == "seeds" || def->Use.Interaction == "plant";
    else if (category == "torch")
      match = e.Id == "wood_torch";
    else if (category == "shears")
      match = e.Id == "shears" || def->Use.Interaction == "shear";
    if (!match)
      continue;
    const int score = ToolTierScore(e.Id);
    if (score > bestScore)
    {
      bestScore = score;
      bestSlot = s;
    }
  }
  if (bestSlot < UCreatureInventory::kSlotCount)
  {
    inv.SetActiveSlot(bestSlot / UCreatureInventory::kSlotsPerRow,
                      bestSlot % UCreatureInventory::kSlotsPerRow);
    return true;
  }
  return false;
}

bool UWorldCreatureActivitySink::IsProtectedFromHarvest(
    CreatureId selfId, const glm::ivec3 &pos) const
{
  (void)selfId;
  if (World.GetPoiRegistry().IsInsideAnyBuildingFootprint(pos))
    return true;
  if (World.GetBotWorldEditPolicy() == BotWorldEditPolicy::Role &&
      World.GetBlockStateStore().IsPlayerPlacedBlock(pos))
  {
    return true;
  }
  return false;
}

std::optional<glm::vec3>
UWorldCreatureActivitySink::GetActiveDialogPartnerPos(CreatureId selfId) const
{
  const CreatureId partnerId = World.GetDialogPartnerForNpc(selfId);
  if (partnerId == 0)
    return std::nullopt;
  const UCreature *partner = World.GetCreature(partnerId);
  if (!partner)
    return std::nullopt;
  return partner->GetBodyOrigin();
}

std::optional<glm::vec3>
UWorldCreatureActivitySink::FindSettlementChestPos(CreatureId selfId) const
{
  const UCreature *self = World.GetCreature(selfId);
  if (!self || !self->IsScenarioNpc())
    return std::nullopt;
  const uint64_t sid = self->GetNpcProfile().SettlementId;
  if (sid == 0)
    return std::nullopt;
  const auto chestOpt = World.GetPoiRegistry().FindNearestChestForSettlement(
      sid, self->GetBodyOrigin());
  if (!chestOpt)
    return std::nullopt;
  return glm::vec3(static_cast<float>(chestOpt->x) + 0.5f,
                   static_cast<float>(chestOpt->y),
                   static_cast<float>(chestOpt->z) + 0.5f);
}

bool UWorldCreatureActivitySink::HasSurplusForChest(CreatureId selfId) const
{
  const UCreature *self = World.GetCreature(selfId);
  if (!self || !self->IsScenarioNpc())
    return false;
  if (!FindSettlementChestPos(selfId).has_value())
    return false;
  const auto &inv = self->GetInventory();
  for (const auto &sp : kSettlementSurplus)
  {
    if (inv.Count(sp.Kind, sp.Id) > sp.Keep)
      return true;
  }
  return false;
}

bool UWorldCreatureActivitySink::TryWithdrawRoleSuppliesFromChest(
    CreatureId selfId)
{
  UCreature *self = World.GetCreature(selfId);
  if (!self || !self->IsScenarioNpc())
    return false;
  const uint64_t sid = self->GetNpcProfile().SettlementId;
  if (sid == 0)
    return false;
  const auto chestOpt = World.GetPoiRegistry().FindNearestChestForSettlement(
      sid, self->GetBodyOrigin());
  if (!chestOpt)
    return false;
  if (glm::distance(self->GetBodyOrigin(), glm::vec3(*chestOpt)) > 6.f)
    return false;

  auto &inv = self->GetInventory();
  auto &store = World.GetBlockStateStore();
  const std::string &role = self->GetNpcProfile().RoleId;
  bool withdrew = false;
  auto pull = [&](InventoryEntryKind kind, const char *id, int wantMin,
                  int batch)
  {
    if (inv.Count(kind, id) >= wantMin)
      return;
    const int avail = store.CountInChest(*chestOpt, kind, id);
    if (avail > 0)
    {
      const int take = std::min(avail, batch);
      if (store.TransferFromChestToActor(*chestOpt, inv, kind, id, take, selfId))
        withdrew = true;
    }
  };
  if (role == "blacksmith")
  {
    pull(InventoryEntryKind::Item, "raw_iron", 2, 4);
    pull(InventoryEntryKind::Item, "coal", 2, 4);
    pull(InventoryEntryKind::Item, "stick", 2, 4);
  }
  else if (role == "builder")
  {
    pull(InventoryEntryKind::Block, "mtg_cobble", 8, 16);
    pull(InventoryEntryKind::Block, "wood", 4, 8);
  }
  else if (role == "trader")
  {
    pull(InventoryEntryKind::Item, "grain", 2, 4);
    pull(InventoryEntryKind::Item, "wool", 2, 4);
    pull(InventoryEntryKind::Item, "cooked_fish", 2, 4);
  }
  return withdrew;
}

bool UWorldCreatureActivitySink::TryClaimOrOccupyBed(CreatureId selfId,
                                                     const glm::ivec3 &bedPos,
                                                     bool sleeping)
{
  UCreature *self = World.GetCreature(selfId);
  if (!self)
    return false;
  auto &store = World.GetBlockStateStore();
  glm::ivec3 actualBed = bedPos;
  bool found = store.GetBed(actualBed) != nullptr;
  if (!found)
  {
    for (int dx = -2; dx <= 2 && !found; ++dx)
    {
      for (int dz = -2; dz <= 2 && !found; ++dz)
      {
        for (int dy = -1; dy <= 1 && !found; ++dy)
        {
          const glm::ivec3 probe = bedPos + glm::ivec3(dx, dy, dz);
          if (store.GetBed(probe) != nullptr)
          {
            actualBed = probe;
            found = true;
          }
        }
      }
    }
  }
  if (!found)
  {
    if (const auto freeBed = store.FindUnclaimedBed(self->GetBodyOrigin(), 12.f))
    {
      actualBed = *freeBed;
      found = true;
    }
  }
  if (!found)
    return false;
  const auto *bed = store.GetBed(actualBed);
  if (bed && (bed->ClaimedBy == 0 || bed->ClaimedBy == selfId))
  {
    store.ClaimBed(actualBed, selfId);
    return store.SetBedOccupied(actualBed, selfId, sleeping);
  }
  return false;
}

bool UWorldCreatureActivitySink::TryTillOrPlantNear(CreatureId selfId,
                                                    const glm::vec3 &farmAnchor)
{
  UCreature *self = World.GetCreature(selfId);
  if (!self || !AllowsBotWorldEdit(World.GetBotWorldEditPolicy(), false))
    return false;
  auto &inv = self->GetInventory();
  const int ax = WorldCoordToBlockIndex(farmAnchor.x);
  const int ay = static_cast<int>(std::floor(farmAnchor.y));
  const int az = WorldCoordToBlockIndex(farmAnchor.z);
  const auto &reg = World.GetBlockRegistry();
  const auto &bw = World.GetBlockWorld();
  std::string reason;

  // First try planting seeds on empty farmland.
  if (inv.Count(InventoryEntryKind::Item, "seeds") > 0)
  {
    for (int dx = -3; dx <= 3; ++dx)
    {
      for (int dz = -3; dz <= 3; ++dz)
      {
        for (int dy = -1; dy <= 1; ++dy)
        {
          const glm::ivec3 p(ax + dx, ay + dy, az + dz);
          if (bw.GetBlock(p + glm::ivec3(0, 1, 0)) != BLOCK_AIR)
            continue;
          const std::string &name = reg.GetTypeNameById(bw.GetBlock(p));
          if (name.find("farmland") != std::string::npos)
          {
            if (glm::distance(self->GetBodyOrigin(), glm::vec3(p)) <= 5.f &&
                SelectWorkTool(selfId, "seeds"))
            {
              return USurvivalSystems::Instance().UseAtBlockForCreature(
                  World, *self, p, glm::ivec3(0, 1, 0), reason);
            }
          }
        }
      }
    }
  }

  // Otherwise till nearby grass/dirt into farmland using a hoe.
  for (int dx = -3; dx <= 3; ++dx)
  {
    for (int dz = -3; dz <= 3; ++dz)
    {
      for (int dy = -1; dy <= 1; ++dy)
      {
        const glm::ivec3 p(ax + dx, ay + dy, az + dz);
        if (IsProtectedFromHarvest(selfId, p))
          continue;
        if (bw.GetBlock(p + glm::ivec3(0, 1, 0)) != BLOCK_AIR)
          continue;
        const std::string &name = reg.GetTypeNameById(bw.GetBlock(p));
        if (name == "grass" || name == "dirt" || name == "mtg_dirt" ||
            name == "mtg_dirt_with_grass")
        {
          if (glm::distance(self->GetBodyOrigin(), glm::vec3(p)) <= 5.f &&
              SelectWorkTool(selfId, "hoe"))
          {
            return USurvivalSystems::Instance().UseAtBlockForCreature(
                World, *self, p, glm::ivec3(0, 1, 0), reason);
          }
        }
      }
    }
  }
  return false;
}

bool UWorldCreatureActivitySink::TryPlaceMiningTorch(CreatureId selfId)
{
  UCreature *self = World.GetCreature(selfId);
  if (!self || !AllowsBotWorldEdit(World.GetBotWorldEditPolicy(), false))
    return false;
  auto &inv = self->GetInventory();
  if (inv.Count(InventoryEntryKind::Item, "wood_torch") <= 0)
    return false;
  const glm::ivec3 cell = WorldPosToBlock(self->GetBodyOrigin());
  const auto &bw = World.GetBlockWorld();
  const auto &reg = World.GetBlockRegistry();
  if (bw.GetBlock(cell) != BLOCK_AIR)
    return false;
  const BlockId below = bw.GetBlock(cell - glm::ivec3(0, 1, 0));
  if (below == BLOCK_AIR || !reg.IsSolid(below))
    return false;

  const glm::ivec3 chunkCoord(FloorDiv(cell.x, CHUNK_SIZE),
                              FloorDiv(cell.y, CHUNK_SIZE),
                              FloorDiv(cell.z, CHUNK_SIZE));
  const UChunk *chunk = bw.GetChunkManager().GetChunk(chunkCoord);
  if (!chunk)
    return false;
  const glm::ivec3 local(PositiveMod(cell.x, CHUNK_SIZE),
                         PositiveMod(cell.y, CHUNK_SIZE),
                         PositiveMod(cell.z, CHUNK_SIZE));
  const int light =
      std::max(chunk->GetSkyLightLocal(local), chunk->GetBlockLightLocal(local));
  if (light > 6)
    return false;

  if (UBlockPlacementService::PlaceBlockForCreature(World, *self, cell, "torch",
                                                    false, false))
  {
    inv.Consume(InventoryEntryKind::Item, "wood_torch", 1);
    return true;
  }
  return false;
}

bool UWorldCreatureActivitySink::TryDrinkOrRefillWater(CreatureId selfId)
{
  UCreature *self = World.GetCreature(selfId);
  const auto *items = World.GetItemDefinitionStorage();
  if (!self || !items || !self->GetActorCapabilities().canUseInventory)
    return false;
  auto &inv = self->GetInventory();
  auto &vitals = self->GetVitals();

  // Check for waterskin first (drink or refill near water).
  for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
  {
    auto *e = inv.GetSlotMutable(s);
    if (!e || e->empty || e->broken || e->kind != InventoryEntryKind::Item ||
        e->Id != "waterskin")
      continue;
    if (e->contentsId == "water" && e->contentsUnits > 0)
    {
      --e->contentsUnits;
      if (e->contentsUnits <= 0)
      {
        e->contentsUnits = 0;
        e->contentsId.clear();
      }
      vitals.thirst = std::min(vitals.maxThirst, vitals.thirst + 35.f);
      return true;
    }
    // Check if near water to refill.
    const glm::ivec3 origin = WorldPosToBlock(self->GetBodyOrigin());
    const auto &bw = World.GetBlockWorld();
    const auto &reg = World.GetBlockRegistry();
    bool nearWater = false;
    for (int dx = -3; dx <= 3 && !nearWater; ++dx)
    {
      for (int dz = -3; dz <= 3 && !nearWater; ++dz)
      {
        for (int dy = -2; dy <= 1 && !nearWater; ++dy)
        {
          if (reg.IsLiquid(bw.GetBlock(origin + glm::ivec3(dx, dy, dz))))
            nearWater = true;
        }
      }
    }
    if (nearWater)
    {
      e->contentsId = "water";
      e->contentsUnits = 3; // Refill to 4 and drink 1 immediately.
      vitals.thirst = std::min(vitals.maxThirst, vitals.thirst + 35.f);
      return true;
    }
  }

  // Fallback: any drinkable item in inventory.
  for (size_t s = 0; s < UCreatureInventory::kSlotCount; ++s)
  {
    const auto &e = inv.GetSlot(s);
    if (e.empty || e.broken || e.kind != InventoryEntryKind::Item)
      continue;
    const auto *def = items->Get(e.Id);
    if (!def || def->Use.Action != ItemUseActionKind::Drink ||
        def->Use.Thirst <= 0.f)
      continue;
    if (inv.Consume(InventoryEntryKind::Item, e.Id, 1))
    {
      vitals.thirst =
          std::min(vitals.maxThirst, vitals.thirst + def->Use.Thirst);
      return true;
    }
  }
  return false;
}

std::optional<glm::vec3>
UWorldCreatureActivitySink::FindNearestFriendlyPoiForRaid(
    CreatureId selfId, const glm::vec3 &origin) const
{
  (void)selfId;
  const auto &pois = World.GetPoiRegistry().GetPois();
  const WorldPoiRecord *best = nullptr;
  float bestDist = 240.f;
  for (const auto &p : pois)
  {
    if (p.Kind == PoiKind::BanditCamp)
      continue;
    const glm::vec3 anchor(static_cast<float>(p.Anchor.x),
                           static_cast<float>(p.Anchor.y) + 1.f,
                           static_cast<float>(p.Anchor.z));
    const float d = glm::distance(origin, anchor);
    if (d < bestDist)
    {
      bestDist = d;
      best = &p;
    }
  }
  if (!best)
    return std::nullopt;
  return glm::vec3(static_cast<float>(best->Anchor.x),
                   static_cast<float>(best->Anchor.y) + 1.f,
                   static_cast<float>(best->Anchor.z));
}

} // namespace cutum
