#include "World/Poi/EncounterSpawner.h"
#include "Core/PortableHash.h"
#include "Creatures/Bonds/CreatureBonds.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Spawning/CreaturePopulationRules.h"
#include "Game/ModePolicy.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Environment/BotSpawnService.h"
#include "World/Interaction/WorldBlockStateStore.h"
#include "World/Math/GridMath.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Objects/ObjectUtil.h"
#include "World/Poi/ChunkDormantBotStore.h"
#include "World/Poi/WorldPoiRegistry.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_set>

namespace cutum
{

namespace
{

uint64_t NextSplitMix(uint64_t &state) noexcept
{
  state += 0x9e3779b97f4a7c15ULL;
  uint64_t z = state;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

size_t CountActiveScenarioBots(const UWorld &world)
{
  size_t count = 0;
  world.ForEachCreature(
      [&](const UCreature &c)
      {
        if (!c.IsPlayerCharacter() && c.IsScenarioNpc())
          ++count;
      });
  return count;
}

bool AreFootprintChunksResident(const UWorld &world, const glm::ivec3 &anchor,
                                int radiusBlocks)
{
  const auto &cm = world.GetBlockWorld().GetChunkManager();
  const int r = std::max(4, radiusBlocks);
  const glm::ivec3 minC =
      UChunkManager::WorldToChunk(anchor + glm::ivec3(-r, 0, -r));
  const glm::ivec3 maxC =
      UChunkManager::WorldToChunk(anchor + glm::ivec3(r, 8, r));
  for (int cx = minC.x; cx <= maxC.x; ++cx)
  {
    for (int cz = minC.z; cz <= maxC.z; ++cz)
    {
      if (!cm.HasChunk(glm::ivec3(cx, minC.y, cz)))
        return false;
    }
  }
  return true;
}

int AdaptAnchorY(const UWorld &world, const glm::ivec3 &target)
{
  if (const auto groundY = world.QueryGroundFeetYColumn(target.x, target.z))
  {
    const int sampled = static_cast<int>(std::floor(*groundY)) - 1;
    if (std::abs(sampled - target.y) <= 8)
      return sampled;
  }
  return target.y;
}

void RecordBlockSet(UWorld &world, const glm::ivec3 &p, BlockId b,
                    std::vector<glm::ivec3> &changed, int &maxEmission)
{
  if (!world.GetBlockWorld().GetChunkManager().HasChunk(
          UChunkManager::WorldToChunk(p)))
    return;
  if (world.GetBlockWorld().GetBlock(p) == b)
    return;
  world.GetBlockWorld().SetBlock(p, b);
  changed.push_back(p);
  maxEmission =
      std::max(maxEmission, world.GetBlockRegistry().GetLightEmission(b));
}

bool PlacePrefabOrFloor(UWorld &world, const std::string &prefabName,
                        const glm::ivec3 &rawAnchor,
                        std::vector<glm::ivec3> &changed, int &maxEmission)
{
  const glm::ivec3 anchor(rawAnchor.x, AdaptAnchorY(world, rawAnchor),
                          rawAnchor.z);
  const BlockId cobble = world.GetBlockRegistry().GetIdByTypeName("mtg_cobble");
  if (auto *lib = world.GetObjectLibrary())
  {
    if (const auto prefab = lib->GetShared(prefabName))
    {
      // Clear terrain blocks inside the prefab's interior envelope above floor
      // and lay a foundation pad beneath the floor on uneven hills.
      glm::ivec3 bmin(999999), bmax(-999999);
      for (const auto &v : prefab->voxels)
      {
        const glm::ivec3 rel = v.offset - prefab->anchor;
        bmin = glm::min(bmin, rel);
        bmax = glm::max(bmax, rel);
      }
      if (bmin.x <= bmax.x && bmin.z <= bmax.z)
      {
        for (int dx = bmin.x; dx <= bmax.x; ++dx)
        {
          for (int dz = bmin.z; dz <= bmax.z; ++dz)
          {
            // Foundation column down to solid support (max 4 blocks).
            if (cobble != BLOCK_AIR)
            {
              for (int dy = -1; dy >= -4; --dy)
              {
                const glm::ivec3 fp = anchor + glm::ivec3(dx, dy, dz);
                if (world.GetBlockRegistry().BlocksMovement(
                        world.GetBlockWorld().GetBlock(fp)))
                  break;
                RecordBlockSet(world, fp, cobble, changed, maxEmission);
              }
            }
            // Clear interior dirt/hills above floor so doors & rooms are open.
            for (int dy = 1; dy <= std::min(bmax.y, 4); ++dy)
            {
              const glm::ivec3 ip = anchor + glm::ivec3(dx, dy, dz);
              if (world.GetBlockWorld().GetBlock(ip) != BLOCK_AIR)
                RecordBlockSet(world, ip, BLOCK_AIR, changed, maxEmission);
            }
          }
        }
      }
      const ObjectPlacementStats stats =
          PlaceObjectAt(world.GetBlockWorld(), world.GetBlockRegistry(),
                        *prefab, anchor, false, {},
                        [&](glm::ivec3 p, BlockId b)
                        { RecordBlockSet(world, p, b, changed, maxEmission); });
      if (stats.placedCount > 0)
        return true;
    }
  }
  if (cobble != BLOCK_AIR)
  {
    for (int dx = -2; dx <= 2; ++dx)
      for (int dz = -2; dz <= 2; ++dz)
        RecordBlockSet(world, anchor + glm::ivec3(dx, 0, dz), cobble, changed,
                       maxEmission);
    return true;
  }
  return false;
}

void LayCobbleRoad(UWorld &world, const glm::ivec3 &from, const glm::ivec3 &to,
                   std::vector<glm::ivec3> &changed, int &maxEmission)
{
  const BlockId cobble = world.GetBlockRegistry().GetIdByTypeName("mtg_cobble");
  if (cobble == BLOCK_AIR)
    return;
  const int steps = std::max(std::abs(to.x - from.x), std::abs(to.z - from.z));
  for (int i = 0; i <= steps; ++i)
  {
    const float t = steps > 0 ? static_cast<float>(i) / steps : 0.f;
    const int x = static_cast<int>(std::round(from.x + (to.x - from.x) * t));
    const int z = static_cast<int>(std::round(from.z + (to.z - from.z) * t));
    const int y = AdaptAnchorY(world, glm::ivec3(x, from.y, z));
    for (int w = -1; w <= 1; ++w)
    {
      RecordBlockSet(world, glm::ivec3(x + w, y, z), cobble, changed,
                     maxEmission);
      RecordBlockSet(world, glm::ivec3(x, y, z + w), cobble, changed,
                     maxEmission);
    }
  }
}

} // namespace

bool UWorldPoiRegistry::BuildSettlementInWorld(UWorld &world,
                                               WorldPoiRecord &poi)
{
  if (poi.Built)
    return true;
  // Never write blocks into unloaded/uncreated terrain chunks!
  if (!AreFootprintChunksResident(world, poi.Anchor, poi.RadiusBlocks))
    return false;

  std::vector<glm::ivec3> changed;
  changed.reserve(1024);
  int maxEmission = 0;
  {
    const glm::ivec3 &a = poi.Anchor;
    switch (poi.Kind)
    {
    case PoiKind::Village:
      PlacePrefabOrFloor(world, "village_cottage", a + glm::ivec3(-10, 0, 0),
                         changed, maxEmission);
      PlacePrefabOrFloor(world, "village_cottage", a + glm::ivec3(12, 0, 0),
                         changed, maxEmission);
      PlacePrefabOrFloor(world, "village_smithy", a + glm::ivec3(0, 0, -10),
                         changed, maxEmission);
      PlacePrefabOrFloor(world, "village_stall", a + glm::ivec3(0, 0, 10),
                         changed, maxEmission);
      PlacePrefabOrFloor(world, "village_pen", a + glm::ivec3(10, 0, 11),
                         changed, maxEmission);
      PlacePrefabOrFloor(world, "campfire_ring", a, changed, maxEmission);
      LayCobbleRoad(world, a + glm::ivec3(-10, 0, 0), a + glm::ivec3(12, 0, 0),
                    changed, maxEmission);
      LayCobbleRoad(world, a + glm::ivec3(0, 0, -10), a + glm::ivec3(0, 0, 10),
                    changed, maxEmission);
      break;
    case PoiKind::FishingDock:
      PlacePrefabOrFloor(world, "dock_wood", a, changed, maxEmission);
      PlacePrefabOrFloor(world, "campfire_ring", a + glm::ivec3(0, 0, -6),
                         changed, maxEmission);
      break;
    case PoiKind::HunterLodge:
      PlacePrefabOrFloor(world, "hunter_lodge", a, changed, maxEmission);
      break;
    case PoiKind::LumberCamp:
      PlacePrefabOrFloor(world, "village_cottage", a, changed, maxEmission);
      PlacePrefabOrFloor(world, "campfire_ring", a + glm::ivec3(0, 0, 5),
                         changed, maxEmission);
      break;
    case PoiKind::QuarryCamp:
      PlacePrefabOrFloor(world, "village_smithy", a, changed, maxEmission);
      PlacePrefabOrFloor(world, "campfire_ring", a + glm::ivec3(0, 0, 5),
                         changed, maxEmission);
      break;
    case PoiKind::BanditCamp:
      PlacePrefabOrFloor(world, "bandit_tent", a + glm::ivec3(-5, 0, 0),
                         changed, maxEmission);
      PlacePrefabOrFloor(world, "bandit_tent", a + glm::ivec3(5, 0, 0), changed,
                         maxEmission);
      PlacePrefabOrFloor(world, "campfire_ring", a, changed, maxEmission);
      break;
    }
  }

  // Relight, mark dirty for visual remesh, rebuild collision masks, and track
  // ModifiedChunks identically to UWorld::PlaceObject!
  if (!changed.empty())
  {
    world.ApplyEditFastRelight(changed);
    for (const glm::ivec3 &worldPos : changed)
    {
      world.MarkBlockChunkDirty(worldPos, /*sync_neighbor_chunks=*/true,
                                /*sync_light_ring=*/maxEmission > 0);
    }
    world.UpdateEditRelightTelemetry();
    if (maxEmission > 0)
    {
      world.PhysicsTelemetryData.EditLightEmission =
          std::max(world.PhysicsTelemetryData.EditLightEmission, maxEmission);
      world.PlayerRelightMeshBurstFrames = 5;
    }
  }

  auto &store = world.GetBlockStateStore();
  for (const auto &bed : poi.BedBlocks)
    store.RegisterBed(bed, poi.Id);
  for (const auto &cf : poi.CampfireBlocks)
    store.EnsureCampfire(cf, true);
  for (const auto &chest : poi.ChestBlocks)
  {
    store.EnsureChest(chest, poi.Id);
    if (poi.Kind == PoiKind::BanditCamp)
    {
      store.DepositItem(chest, InventoryEntryKind::Item, "coin", 12);
      store.DepositItem(chest, InventoryEntryKind::Item, "cooked_meat", 4);
      store.DepositItem(chest, InventoryEntryKind::Item, "arrow", 16);
      store.DepositItem(chest, InventoryEntryKind::Item, "iron_ingot", 2);
    }
    else
    {
      store.DepositItem(chest, InventoryEntryKind::Item, "bread", 6);
      store.DepositItem(chest, InventoryEntryKind::Item, "grain", 8);
      store.DepositItem(chest, InventoryEntryKind::Item, "raw_iron", 4);
      store.DepositItem(chest, InventoryEntryKind::Item, "coal", 6);
      store.DepositItem(chest, InventoryEntryKind::Item, "stick", 8);
      store.DepositItem(chest, InventoryEntryKind::Block, "wood", 16);
      store.DepositItem(chest, InventoryEntryKind::Block, "mtg_cobble", 24);
    }
  }
  poi.Built = true;
  return true;
}

void UChunkDormantBotStore::EvaluateOffloadAndRestore(
    UWorld &world, const std::vector<glm::vec3> &playerAnchors,
    float timeOfDayNormalized)
{
  if (playerAnchors.empty())
    return;

  size_t activeBotCount = 0;
  std::vector<CreatureId> toOffload;
  std::vector<CreatureId> toDespawnEncounters;
  world.ForEachCreature(
      [&](const UCreature &c)
      {
        if (c.IsPlayerCharacter() || c.IsPossessed() || c.ExternalMotion)
          return;
        if (!c.IsScenarioNpc())
          return;
        ++activeBotCount;
        if (!ShouldOffload(c.GetBodyOrigin(), playerAnchors))
          return;
        // Never offload dead creatures (prevent item duplication) or active
        // combatants or player-following companions.
        if (c.GetVitals().health <= 0.f || c.GetDamageMemorySec() > 0.f)
          return;
        const auto &prof = c.GetNpcProfile();
        if (prof.RoleId == "companion" && prof.Order == CompanionOrder::Follow)
          return;
        // ADR-5: Encounter bots despawn cleanly when > 160 blocks from all
        // players instead of accumulating permanently in dormant_bots.
        if (c.GetSpawnSource() == CreatureSpawnSource::Encounter)
        {
          toDespawnEncounters.push_back(c.GetId());
          return;
        }
        if (!prof.DormantEligible)
          return;
        toOffload.push_back(c.GetId());
      });

  for (CreatureId id : toDespawnEncounters)
  {
    world.RemoveCreature(id);
    if (activeBotCount > 0)
      --activeBotCount;
  }

  for (CreatureId id : toOffload)
  {
    const UCreature *c = world.GetCreature(id);
    if (!c || c->GetVitals().health <= 0.f)
      continue;
    DormantBotRecord rec;
    rec.OriginalId = c->GetId();
    rec.TypeId = c->GetTypeId();
    rec.SkinId = c->GetSkinId();
    rec.Appearance = c->GetHumanAppearance();
    rec.Profile = c->GetNpcProfile();
    rec.SpawnSource = c->GetSpawnSource();
    rec.LastBodyOrigin = c->GetBodyOrigin();
    rec.Yaw = c->GetYaw();
    rec.Health = c->GetVitals().health;
    rec.MaxHealth = c->GetVitals().maxHealth;
    rec.Satiety = c->GetVitals().satiety;
    rec.Thirst = c->GetVitals().thirst;
    rec.Fatigue = c->GetVitals().fatigue;
    rec.InventoryJson = nlohmann::json::object();
    c->GetInventory().SerializeToJson(rec.InventoryJson);
    rec.OffloadedAtDayTime = timeOfDayNormalized;

    Records.push_back(std::move(rec));
    world.RemoveCreature(id);
    if (activeBotCount > 0)
      --activeBotCount;
  }

  const auto &chunkMgr = world.GetBlockWorld().GetChunkManager();
  for (auto it = Records.begin(); it != Records.end();)
  {
    if (activeBotCount >= CreaturePopulationRules::ActiveBotWorldLimit)
      break;
    glm::vec3 catchUpPos =
        ComputeScheduleCatchUpPosition(*it, timeOfDayNormalized);
    if (!ShouldRestore(catchUpPos, playerAnchors) &&
        !ShouldRestore(it->LastBodyOrigin, playerAnchors))
    {
      ++it;
      continue;
    }
    // Wait until the target chunk is actually resident before spawning.
    if (!chunkMgr.HasChunk(
            UChunkManager::WorldToChunk(WorldPosToBlock(catchUpPos))))
    {
      ++it;
      continue;
    }
    // If nighttime BedPos falls inside a solid bed block, nudge to adjacent air.
    const glm::ivec3 cell = WorldPosToBlock(catchUpPos);
    if (world.GetBlockRegistry().BlocksMovement(
            world.GetBlockWorld().GetBlock(cell)))
    {
      static constexpr glm::ivec3 kOffsets[4] = {
          {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
      for (const auto &off : kOffsets)
      {
        const glm::ivec3 cand = cell + off;
        if (!world.GetBlockRegistry().BlocksMovement(
                world.GetBlockWorld().GetBlock(cand)) &&
            !world.GetBlockRegistry().BlocksMovement(
                world.GetBlockWorld().GetBlock(cand + glm::ivec3(0, 1, 0))))
        {
          catchUpPos = glm::vec3(static_cast<float>(cand.x) + 0.5f,
                                 static_cast<float>(cand.y),
                                 static_cast<float>(cand.z) + 0.5f);
          break;
        }
      }
    }

    const CreatureId spawnedId = world.SpawnCreature(
        it->TypeId.empty() ? "bot" : it->TypeId, catchUpPos, it->SkinId,
        it->SpawnSource);
    if (spawnedId == 0)
    {
      ++it;
      continue;
    }
    if (UCreature *restored = world.GetCreature(spawnedId))
    {
      restored->SetHumanAppearance(it->Appearance);
      restored->SetNpcProfile(it->Profile);
      restored->SetControlKind(ActorControlKind::AutonomousBot);
      restored->SetOrientation(it->Yaw, 0.f);
      restored->ResetFallTracker();
      auto &vitals = restored->GetVitals();
      vitals.maxHealth = std::max(1.f, it->MaxHealth);
      vitals.health = std::clamp(it->Health, 1.f, vitals.maxHealth);
      vitals.satiety = std::clamp(it->Satiety, 0.f, vitals.maxSatiety);
      vitals.thirst = std::clamp(it->Thirst, 0.f, vitals.maxThirst);
      vitals.fatigue = std::clamp(it->Fatigue, 0.f, vitals.maxFatigue);
      if (it->InventoryJson.is_object() && !it->InventoryJson.empty())
      {
        restored->GetInventory().SetItemDefinitions(
            world.GetItemDefinitionStorage());
        restored->GetInventory().DeserializeFromJson(it->InventoryJson);
      }
      if (const CreatureDefinition *def =
              world.GetCreatureDefinition(restored->GetTypeId()))
      {
        world.GetCreatureActivityDirector().OnCreatureAdded(
            spawnedId, "npc_role", &def->behavior);
      }
      // Remap bed claims & bonded livestock/wolf owners from OriginalId -> spawnedId.
      if (it->OriginalId != 0 && it->OriginalId != spawnedId)
      {
        world.GetBlockStateStore().RemapBedOwner(it->OriginalId, spawnedId);
        world.GetCreatureBonds().RemapOwner(it->OriginalId, spawnedId);
        const CreatureId oldId = it->OriginalId;
        world.ForEachCreature(
            [oldId, spawnedId](UCreature &other)
            {
              if (other.GetBond().ownerId == oldId)
                other.GetBond().ownerId = spawnedId;
              if (other.IsScenarioNpc() &&
                  other.GetNpcProfile().OwnerId == oldId)
                other.GetNpcProfileMutable().OwnerId = spawnedId;
            });
      }
      if (it->Profile.SettlementId != 0)
      {
        if (auto *poi = world.GetPoiRegistry().FindPoi(it->Profile.SettlementId))
        {
          for (auto &slot : poi->Slots)
          {
            if (slot.AssignedCreatureId == it->OriginalId ||
                (slot.AssignedCreatureId == 0 &&
                 slot.RoleId == it->Profile.RoleId))
            {
              slot.AssignedCreatureId = spawnedId;
              break;
            }
          }
        }
      }
    }
    ++activeBotCount;
    it = Records.erase(it);
  }
}

std::vector<glm::vec3>
UEncounterSpawner::CollectPlayerAnchors(const UWorld &world)
{
  std::vector<glm::vec3> anchors;
  world.ForEachCreature(
      [&](const UCreature &c)
      {
        if (c.IsPlayerCharacter())
          anchors.push_back(c.GetBodyOrigin());
      });
  if (anchors.empty())
  {
    if (const UCreature *controlled = world.GetControlledCreature())
      anchors.push_back(controlled->GetBodyOrigin());
  }
  return anchors;
}

void UEncounterSpawner::Reset(uint64_t seed)
{
  TickAccumulator = 0.f;
  EncounterCooldown = 30.f;
  RngState = seed != 0 ? seed : 0xB075EEDULL;
}

int UEncounterSpawner::PopulatePoiResidents(UWorld &world, uint64_t poiId)
{
  auto *poi = world.GetPoiRegistry().FindPoi(poiId);
  if (!poi)
    return 0;
  const bool allowHostiles =
      ModePolicy::AllowsHostileSpawning(world.GetGameMode(),
                                        world.GetDifficulty());
  if (poi->Kind == PoiKind::BanditCamp && !allowHostiles)
    return 0;

  if (!poi->Built)
  {
    if (!UWorldPoiRegistry::BuildSettlementInWorld(world, *poi))
      return 0;
  }

  size_t activeBots = CountActiveScenarioBots(world);
  int spawned = 0;
  CreatureId shepherdId = 0;
  size_t bedIdx = 0;
  for (auto &slot : poi->Slots)
  {
    if (activeBots >= CreaturePopulationRules::ActiveBotWorldLimit)
      break;
    if (slot.AssignedCreatureId != 0)
    {
      if (world.GetCreature(slot.AssignedCreatureId) != nullptr)
      {
        if (slot.RoleId == "shepherd")
          shepherdId = slot.AssignedCreatureId;
        continue;
      }
      // Check if this resident is currently stored dormant — do not double-spawn!
      bool isDormant = false;
      for (const auto &d : world.GetDormantBotStore().GetRecords())
      {
        if (d.OriginalId == slot.AssignedCreatureId)
        {
          isDormant = true;
          break;
        }
      }
      if (isDormant)
        continue;
      slot.AssignedCreatureId = 0;
    }
    if (slot.RespawnCooldownSec > 0.f)
      continue;

    BotSpawnSpec spec;
    spec.RoleId = slot.RoleId;
    spec.BodyOrigin = slot.SpawnPos;
    if (const auto groundY = world.QueryGroundFeetYColumn(
            static_cast<int>(std::floor(slot.SpawnPos.x)),
            static_cast<int>(std::floor(slot.SpawnPos.z))))
    {
      spec.BodyOrigin.y = *groundY;
    }
    spec.Seed = slot.Seed;
    spec.FactionOverride = poi->Faction;
    spec.SettlementId = poi->Id;
    spec.HomePos = slot.HomePos;
    spec.WorkPos = slot.WorkPos;
    spec.BedPos = slot.BedPos;
    spec.PatrolRoute = poi->PatrolPoints;
    spec.Source = CreatureSpawnSource::Settlement;

    const CreatureId id = UBotSpawnService::SpawnRoleBot(world, spec);
    if (id != 0)
    {
      slot.AssignedCreatureId = id;
      if (slot.RoleId == "shepherd")
        shepherdId = id;
      if (slot.BedPos && bedIdx < poi->BedBlocks.size())
      {
        world.GetBlockStateStore().ClaimBed(poi->BedBlocks[bedIdx++], id);
      }
      ++activeBots;
      ++spawned;
    }
  }

  // Spawn village flock (3 sheep + 1 tamed guard wolf) inside village_pen.
  if (poi->Kind == PoiKind::Village && shepherdId != 0)
  {
    const glm::vec3 penCenter(static_cast<float>(poi->Anchor.x) + 10.f,
                              static_cast<float>(poi->Anchor.y) + 1.f,
                              static_cast<float>(poi->Anchor.z) + 11.f);
    int ownedSheep = 0;
    bool hasWolf = false;
    world.ForEachCreature(
        [&](const UCreature &c)
        {
          if (c.GetBond().ownerId == shepherdId)
          {
            if (c.GetTypeId() == "sheep")
              ++ownedSheep;
            else if (c.GetTypeId() == "wolf")
              hasWolf = true;
          }
        });
    if (world.GetCreatureDefinition("sheep"))
    {
      static constexpr glm::vec2 kSheepOff[3] = {{-1.f, -1.f}, {1.f, -1.f}, {0.f, 1.f}};
      for (int i = ownedSheep; i < 3; ++i)
      {
        glm::vec3 pos = penCenter + glm::vec3(kSheepOff[i].x, 0.f, kSheepOff[i].y);
        if (const auto gy = world.QueryGroundFeetYColumn(
                static_cast<int>(std::floor(pos.x)),
                static_cast<int>(std::floor(pos.z))))
          pos.y = *gy;
        if (const CreatureId sid = world.SpawnCreature(
                "sheep", pos, "", CreatureSpawnSource::Kept))
        {
          if (UCreature *sheep = world.GetCreature(sid))
          {
            sheep->GetBond().tame = true;
            sheep->GetBond().ownerId = shepherdId;
          }
        }
      }
    }
    if (!hasWolf && world.GetCreatureDefinition("wolf"))
    {
      glm::vec3 wpos = penCenter + glm::vec3(-2.f, 0.f, 2.f);
      if (const auto gy = world.QueryGroundFeetYColumn(
              static_cast<int>(std::floor(wpos.x)),
              static_cast<int>(std::floor(wpos.z))))
        wpos.y = *gy;
      if (const CreatureId wid = world.SpawnCreature(
              "wolf", wpos, "", CreatureSpawnSource::Kept))
      {
        if (UCreature *wolf = world.GetCreature(wid))
          UCreatureBonds::MakePet(world, *wolf, shepherdId);
      }
    }
  }
  return spawned;
}

int UEncounterSpawner::SpawnEncounterNear(UWorld &world,
                                          const glm::vec3 &anchor,
                                          EncounterKind kind, uint64_t seed)
{
  if (!world.GetCreatureDefinition("bot"))
    return 0;
  size_t activeBots = CountActiveScenarioBots(world);
  if (activeBots >= CreaturePopulationRules::ActiveBotWorldLimit)
    return 0;

  const float angle =
      static_cast<float>(seed % 360ULL) * (3.14159265f / 180.f);
  const float dist = kEncounterMinDistBlocks +
                     static_cast<float>((seed >> 10) % 24ULL);
  const float wx = anchor.x + std::cos(angle) * dist;
  const float wz = anchor.z + std::sin(angle) * dist;
  const auto groundY = world.QueryGroundFeetYColumn(
      static_cast<int>(std::floor(wx)), static_cast<int>(std::floor(wz)));
  if (!groundY)
    return 0;
  const glm::vec3 basePos(wx, *groundY, wz);

  auto spawnOne = [&](const std::string &role, const glm::vec3 &offset,
                      uint64_t salt, CreatureId ownerId = 0,
                      std::optional<FactionId> factionOv = std::nullopt)
      -> CreatureId
  {
    if (activeBots >= CreaturePopulationRules::ActiveBotWorldLimit)
      return 0;
    glm::vec3 spawnPos = basePos + offset;
    if (const auto y = world.QueryGroundFeetYColumn(
            static_cast<int>(std::floor(spawnPos.x)),
            static_cast<int>(std::floor(spawnPos.z))))
    {
      spawnPos.y = *y;
    }
    BotSpawnSpec spec;
    spec.RoleId = role;
    spec.BodyOrigin = spawnPos;
    spec.Seed = seed ^ salt;
    spec.OwnerId = ownerId;
    spec.FactionOverride = factionOv;
    spec.HomePos = basePos;
    spec.WorkPos = anchor;
    spec.Source = CreatureSpawnSource::Encounter;
    const CreatureId id = UBotSpawnService::SpawnRoleBot(world, spec);
    if (id != 0)
      ++activeBots;
    return id;
  };

  int spawned = 0;
  switch (kind)
  {
  case EncounterKind::WanderingTrader:
  {
    const CreatureId traderId =
        spawnOne("wandering_trader", glm::vec3(0.f), 0x111ULL);
    if (traderId != 0)
    {
      ++spawned;
      // Escort guard follows and protects the wandering trader (OwnerId link).
      if (const CreatureId escortId =
              spawnOne("companion", glm::vec3(2.f, 0.f, 0.f), 0x222ULL,
                       traderId, FactionId::Traders);
          escortId != 0)
      {
        if (UCreature *escort = world.GetCreature(escortId))
        {
          auto &ep = escort->GetNpcProfileMutable();
          ep.Order = CompanionOrder::Follow;
          ep.CombatAssist = true;
        }
        ++spawned;
      }
    }
    break;
  }
  case EncounterKind::LoneHunter:
    if (spawnOne("hunter", glm::vec3(0.f), 0x333ULL) != 0)
      ++spawned;
    break;
  case EncounterKind::BanditPatrol:
    if (spawnOne("bandit_raider", glm::vec3(0.f), 0x444ULL) != 0)
      ++spawned;
    if (spawnOne("bandit_archer", glm::vec3(2.f, 0.f, 1.f), 0x555ULL) != 0)
      ++spawned;
    break;
  }
  return spawned;
}

void UEncounterSpawner::Tick(UWorld &world, float dt)
{
  // Keep deterministic flight-sim views untouched.
  static const bool steadyViews = []
  {
    const char *value = std::getenv("CUBA_FLIGHT_STEADY_VIEWS");
    return value && value[0] == '1' && !value[1];
  }();
  if (steadyViews || dt <= 0.f || !world.GetCreatureDefinition("bot"))
    return;

  world.GetPoiRegistry().Tick(dt);

  TickAccumulator += dt;
  EncounterCooldown = std::max(0.f, EncounterCooldown - dt);
  if (TickAccumulator < kTickIntervalSec)
    return;
  TickAccumulator = std::fmod(TickAccumulator, kTickIntervalSec);

  const std::vector<glm::vec3> anchors = CollectPlayerAnchors(world);
  if (anchors.empty())
    return;

  // 1. Discover procedural POIs in macro-cells around ALL players when opted in.
  if (world.GetProceduralSettings().EnableSettlements)
  {
    constexpr int kCellSize = UWorldPoiRegistry::kSettlementCellBlocks;
    for (const auto &anchor : anchors)
    {
      const int cx =
          static_cast<int>(std::floor(anchor.x / static_cast<float>(kCellSize)));
      const int cz =
          static_cast<int>(std::floor(anchor.z / static_cast<float>(kCellSize)));
      for (int dx = -1; dx <= 1; ++dx)
      {
        for (int dz = -1; dz <= 1; ++dz)
        {
          if (world.GetPoiRegistry().HasPoiInCell(cx + dx, cz + dz))
            continue;
          const auto anchorXZ = UWorldPoiRegistry::ComputeCellAnchorXZ(
              world.GetWorldSeed(), cx + dx, cz + dz);
          if (!anchorXZ)
            continue;
          const int probeX = anchorXZ->x;
          const int probeZ = anchorXZ->z;
          const auto biome = world.SampleBiomeEnvironmentAt(
              glm::vec3(static_cast<float>(probeX), 64.f,
                        static_cast<float>(probeZ)));
          if (auto planned = UWorldPoiRegistry::PlanProceduralPoiForCell(
                  world.GetWorldSeed(), cx + dx, cz + dz, biome.SurfaceHeight,
                  world.DominantBiomeIdAt(
                      glm::vec3(static_cast<float>(probeX),
                                static_cast<float>(biome.SurfaceHeight),
                                static_cast<float>(probeZ))),
                  world.GetProceduralSettings().SeaLevel))
          {
            world.GetPoiRegistry().RegisterPoi(std::move(*planned));
          }
        }
      }
    }
  }

  // 2. Chunk-Dormant offload (>160 blocks from ALL players) and restore (<=144).
  world.GetDormantBotStore().EvaluateOffloadAndRestore(
      world, anchors, world.GetTimeOfDayNormalized());

  // 3. Populate residents for nearby POIs within activation radius.
  for (const auto &poi : world.GetPoiRegistry().GetPois())
  {
    const glm::vec3 poiPos(static_cast<float>(poi.Anchor.x),
                           static_cast<float>(poi.Anchor.y),
                           static_cast<float>(poi.Anchor.z));
    if (UChunkDormantBotStore::MinDistanceXZToAnyAnchor(poiPos, anchors) <=
        kPoiActivationRadiusBlocks)
    {
      PopulatePoiResidents(world, poi.Id);
    }
  }

  // 4. Periodic dynamic encounters (only when EnableSettlements is enabled so
  //    existing fixture worlds / survival tests without settlements stay clean).
  if (world.GetProceduralSettings().EnableSettlements &&
      EncounterCooldown <= 0.f && !anchors.empty())
  {
    const uint64_t roll = NextSplitMix(RngState);
    const glm::vec3 &anchor = anchors[roll % anchors.size()];
    const bool allowHostiles = ModePolicy::AllowsHostileSpawning(
        world.GetGameMode(), world.GetDifficulty());
    const EncounterKind kind = ChooseEncounterKind(roll >> 8, anchor, allowHostiles);
    if (SpawnEncounterNear(world, anchor, kind, roll) > 0)
    {
      EncounterCooldown = kEncounterCooldownSec;
    }
    else
    {
      EncounterCooldown = 20.f;
    }
  }
}

} // namespace cutum
