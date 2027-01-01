#include "World/Poi/EncounterSpawner.h"
#include "Core/PortableHash.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Spawning/CreaturePopulationRules.h"
#include "Game/ModePolicy.h"
#include "World/Core/World.h"
#include "World/Environment/BotSpawnService.h"
#include "World/Interaction/WorldBlockStateStore.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Objects/ObjectUtil.h"
#include "World/Poi/ChunkDormantBotStore.h"
#include "World/Poi/WorldPoiRegistry.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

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

bool PlacePrefabOrFloor(UWorld &world, const std::string &prefabName,
                        const glm::ivec3 &anchor)
{
  if (auto *lib = world.GetObjectLibrary())
  {
    if (const auto prefab = lib->GetShared(prefabName))
    {
      const ObjectPlacementStats stats =
          PlaceObjectAt(world.GetBlockWorld(), world.GetBlockRegistry(),
                        *prefab, anchor, false, {},
                        [&](glm::ivec3 p, BlockId b)
                        { world.GetBlockWorld().SetBlock(p, b); });
      if (stats.placedCount > 0)
        return true;
    }
  }
  const BlockId cobble = world.GetBlockRegistry().GetIdByTypeName("mtg_cobble");
  if (cobble != BLOCK_AIR)
  {
    for (int dx = -2; dx <= 2; ++dx)
      for (int dz = -2; dz <= 2; ++dz)
        world.GetBlockWorld().SetBlock(anchor + glm::ivec3(dx, 0, dz), cobble);
    return true;
  }
  return false;
}

void LayCobbleRoad(UWorld &world, const glm::ivec3 &from, const glm::ivec3 &to)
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
    for (int w = -1; w <= 1; ++w)
    {
      world.GetBlockWorld().SetBlock(glm::ivec3(x + w, from.y, z), cobble);
      world.GetBlockWorld().SetBlock(glm::ivec3(x, from.y, z + w), cobble);
    }
  }
}

} // namespace

bool UWorldPoiRegistry::BuildSettlementInWorld(UWorld &world,
                                               WorldPoiRecord &poi)
{
  if (poi.Built)
    return true;
  const glm::ivec3 &a = poi.Anchor;
  switch (poi.Kind)
  {
  case PoiKind::Village:
    PlacePrefabOrFloor(world, "village_cottage", a + glm::ivec3(-10, 0, 0));
    PlacePrefabOrFloor(world, "village_cottage", a + glm::ivec3(12, 0, 0));
    PlacePrefabOrFloor(world, "village_smithy", a + glm::ivec3(0, 0, -10));
    PlacePrefabOrFloor(world, "village_stall", a + glm::ivec3(0, 0, 10));
    PlacePrefabOrFloor(world, "village_pen", a + glm::ivec3(10, 0, 11));
    PlacePrefabOrFloor(world, "campfire_ring", a);
    LayCobbleRoad(world, a + glm::ivec3(-10, 0, 0), a + glm::ivec3(12, 0, 0));
    LayCobbleRoad(world, a + glm::ivec3(0, 0, -10), a + glm::ivec3(0, 0, 10));
    break;
  case PoiKind::FishingDock:
    PlacePrefabOrFloor(world, "dock_wood", a);
    PlacePrefabOrFloor(world, "campfire_ring", a + glm::ivec3(0, 0, -6));
    break;
  case PoiKind::HunterLodge:
    PlacePrefabOrFloor(world, "hunter_lodge", a);
    break;
  case PoiKind::LumberCamp:
    PlacePrefabOrFloor(world, "village_cottage", a);
    PlacePrefabOrFloor(world, "campfire_ring", a + glm::ivec3(0, 0, 5));
    break;
  case PoiKind::QuarryCamp:
    PlacePrefabOrFloor(world, "village_smithy", a);
    PlacePrefabOrFloor(world, "campfire_ring", a + glm::ivec3(0, 0, 5));
    break;
  case PoiKind::BanditCamp:
    PlacePrefabOrFloor(world, "bandit_tent", a + glm::ivec3(-5, 0, 0));
    PlacePrefabOrFloor(world, "bandit_tent", a + glm::ivec3(5, 0, 0));
    PlacePrefabOrFloor(world, "campfire_ring", a);
    break;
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
      store.DepositItem(chest, InventoryEntryKind::Item, "cooked_meat", 4);
      store.DepositItem(chest, InventoryEntryKind::Item, "arrow", 16);
      store.DepositItem(chest, InventoryEntryKind::Item, "iron_ingot", 2);
    }
    else
    {
      store.DepositItem(chest, InventoryEntryKind::Item, "bread", 6);
      store.DepositItem(chest, InventoryEntryKind::Item, "grain", 8);
      store.DepositItem(chest, InventoryEntryKind::Block, "wood", 16);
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
  world.ForEachCreature(
      [&](const UCreature &c)
      {
        if (c.IsPlayerCharacter() || c.IsPossessed() || c.ExternalMotion)
          return;
        if (!c.IsScenarioNpc())
          return;
        ++activeBotCount;
        if (ShouldOffload(c.GetBodyOrigin(), playerAnchors))
          toOffload.push_back(c.GetId());
      });

  for (CreatureId id : toOffload)
  {
    const UCreature *c = world.GetCreature(id);
    if (!c)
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
    rec.InventoryJson = nlohmann::json::object();
    c->GetInventory().SerializeToJson(rec.InventoryJson);
    rec.OffloadedAtDayTime = timeOfDayNormalized;

    Records.push_back(std::move(rec));
    world.RemoveCreature(id);
    if (activeBotCount > 0)
      --activeBotCount;
  }

  for (auto it = Records.begin(); it != Records.end();)
  {
    if (activeBotCount >= CreaturePopulationRules::ActiveBotWorldLimit)
      break;
    const glm::vec3 catchUpPos =
        ComputeScheduleCatchUpPosition(*it, timeOfDayNormalized);
    if (!ShouldRestore(catchUpPos, playerAnchors) &&
        !ShouldRestore(it->LastBodyOrigin, playerAnchors))
    {
      ++it;
      continue;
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
      restored->SetOrientation(it->Yaw, 0.f);
      restored->GetVitals().maxHealth = std::max(1.f, it->MaxHealth);
      restored->GetVitals().health =
          std::clamp(it->Health, 1.f, restored->GetVitals().maxHealth);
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
    UWorldPoiRegistry::BuildSettlementInWorld(world, *poi);
  }

  size_t activeBots = CountActiveScenarioBots(world);
  int spawned = 0;
  for (auto &slot : poi->Slots)
  {
    if (activeBots >= CreaturePopulationRules::ActiveBotWorldLimit)
      break;
    if (slot.AssignedCreatureId != 0)
    {
      if (world.GetCreature(slot.AssignedCreatureId) != nullptr)
        continue;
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
      if (slot.BedPos)
      {
        world.GetBlockStateStore().ClaimBed(
            glm::ivec3(static_cast<int>(std::floor(slot.BedPos->x)),
                       static_cast<int>(std::floor(slot.BedPos->y)),
                       static_cast<int>(std::floor(slot.BedPos->z))),
            id);
      }
      ++activeBots;
      ++spawned;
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
                      uint64_t salt) -> CreatureId
  {
    if (activeBots >= CreaturePopulationRules::ActiveBotWorldLimit)
      return 0;
    BotSpawnSpec spec;
    spec.RoleId = role;
    spec.BodyOrigin = basePos + offset;
    spec.Seed = seed ^ salt;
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
    if (spawnOne("wandering_trader", glm::vec3(0.f), 0x111ULL) != 0)
      ++spawned;
    if (spawnOne("guard", glm::vec3(2.f, 0.f, 0.f), 0x222ULL) != 0)
      ++spawned;
    break;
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
          const int probeX = (cx + dx) * kCellSize + kCellSize / 2;
          const int probeZ = (cz + dz) * kCellSize + kCellSize / 2;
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
