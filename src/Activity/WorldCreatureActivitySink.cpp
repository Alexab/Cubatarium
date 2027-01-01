#include "Activity/WorldCreatureActivitySink.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivityNavigation.h"
#include "Activity/Helpers/CreatureHostility.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Game/Crafting/WorldCraftingService.h"
#include "Game/ModePolicy.h"
#include "Items/ItemDefinition.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace cutum
{

namespace
{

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
  const bool otherIsPlayer =
      other->IsPlayerCharacter() || otherId == World.GetControlledCreatureId();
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

  uint64_t settlementId = 0;
  if (self->IsScenarioNpc() && self->GetNpcProfile().SettlementId != 0)
    settlementId = self->GetNpcProfile().SettlementId;
  else if (other->IsScenarioNpc() && other->GetNpcProfile().SettlementId != 0)
    settlementId = other->GetNpcProfile().SettlementId;

  // Recent direct retaliation: if `other` hurt `self` recently, fight back
  // unless `other` is our own owner or a protected peaceful/creative player.
  if (self->GetDamageMemorySec() > 0.f && self->GetLastAttackerId() == otherId)
  {
    if (!otherIsPlayer || allowAggro)
    {
      if (!self->IsScenarioNpc() || self->GetNpcProfile().OwnerId != otherId)
        return true;
    }
  }

  return World.GetFactionSystem().IsHostile(selfFaction, otherFaction, playerId,
                                            settlementId, otherIsPlayer,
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
    const bool huntable = (t == "sheep" || t == "pig" || t == "rabbit" ||
                           t == "deer" || t == "boar" || t == "chicken");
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

} // namespace cutum
