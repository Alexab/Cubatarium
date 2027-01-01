#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Spawning/CreaturePopulationRules.h"
#include "Test/TestSupport.h"
#include "World/Poi/ChunkDormantBotStore.h"
#include "World/Poi/EncounterSpawner.h"
#include "World/Poi/WorldPoiRegistry.h"
#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>

using namespace cutum;

static constexpr cutum::test::FatalExpectations Expect{
    "world_poi_and_dormant_test"};

int main()
{
  // 1. Spawn source & population quota invariants.
  Expect(!CountsTowardNaturalPopulationLimit(CreatureSpawnSource::Settlement),
         "Settlement bots must not consume wildlife natural population quota");
  Expect(!CountsTowardNaturalPopulationLimit(CreatureSpawnSource::Encounter),
         "Encounter bots must not consume wildlife natural population quota");
  Expect(IsBotManagedSpawnSource(CreatureSpawnSource::Settlement) &&
             IsBotManagedSpawnSource(CreatureSpawnSource::Encounter),
         "Bot-managed spawn sources recognized");
  Expect(CreaturePopulationRules::AbsoluteCreatureLimit == 256 &&
             CreaturePopulationRules::ActiveBotWorldLimit == 64 &&
             CreaturePopulationRules::NaturalWorldLimit == 64,
         "Split quotas (64 wildlife + 64 active bots) inside 256 cap");

  // 2. Deterministic POI planning & BanditCamp >= 120 blocks from spawn rule.
  int banditCount = 0;
  int totalPlanned = 0;
  for (int cx = -3; cx <= 3; ++cx)
  {
    for (int cz = -3; cz <= 3; ++cz)
    {
      const auto a = UWorldPoiRegistry::PlanProceduralPoiForCell(
          424242, cx, cz, 70, "plains", 62);
      const auto b = UWorldPoiRegistry::PlanProceduralPoiForCell(
          424242, cx, cz, 70, "plains", 62);
      Expect(a.has_value() == b.has_value(),
             "POI planning must be deterministic for same seed/cell");
      if (a)
      {
        ++totalPlanned;
        Expect(a->Id == b->Id && a->Kind == b->Kind && a->Anchor == b->Anchor,
               "Deterministic POI id/kind/anchor match (Fnv1a64 MP-0 #3)");
        if (a->Kind == PoiKind::BanditCamp)
        {
          ++banditCount;
          const float dist = std::hypot(static_cast<float>(a->Anchor.x),
                                        static_cast<float>(a->Anchor.z));
          Expect(dist >= UWorldPoiRegistry::kMinBanditDistanceFromSpawn,
                 "BanditCamp must never spawn closer than 120 blocks to spawn");
        }
      }
    }
  }
  Expect(totalPlanned > 0, "at least some macro-cells plan POIs");
  Expect(banditCount > 0, "outer cells can plan BanditCamps");

  // 3. POI registry slot lifecycle + JSON round-trip.
  UWorldPoiRegistry reg;
  auto village =
      UWorldPoiRegistry::CreatePoiTemplate(PoiKind::Village, {200, 64, 200}, 99);
  Expect(village.Slots.size() == 7,
         "Village template creates 7 resident role slots");
  village.Slots[0].AssignedCreatureId = 501;
  const uint64_t vid = reg.RegisterPoi(std::move(village));
  Expect(reg.FindPoi(vid) != nullptr, "FindPoi locates registered village");

  reg.MarkCreatureKilled(501, 120.f);
  Expect(reg.FindPoi(vid)->Slots[0].AssignedCreatureId == 0 &&
             reg.FindPoi(vid)->Slots[0].RespawnCooldownSec == 120.f,
         "MarkCreatureKilled clears assignment and sets respawn cooldown");
  reg.Tick(125.f);
  Expect(reg.FindPoi(vid)->Slots[0].RespawnCooldownSec == 0.f,
         "Tick counts down slot respawn cooldown");

  nlohmann::json savedPois = nlohmann::json::object();
  reg.Serialize(savedPois);
  UWorldPoiRegistry loadedReg;
  loadedReg.Deserialize(savedPois);
  Expect(loadedReg.Count() == 1 && loadedReg.FindPoi(vid) != nullptr &&
             loadedReg.FindPoi(vid)->Slots.size() == 7,
         "WorldPoiRegistry JSON round-trip preserves POIs and slots");

  // 4. MP-0 #5: Multi-player Chunk-Dormant offload/restore & hysteresis.
  const glm::vec3 botPos(300.f, 65.f, 0.f);
  const std::vector<glm::vec3> twoPlayersOneNear = {
      glm::vec3(0.f, 65.f, 0.f),    // 300 blocks away
      glm::vec3(220.f, 65.f, 0.f)}; // 80 blocks away
  Expect(!UChunkDormantBotStore::ShouldOffload(botPos, twoPlayersOneNear),
         "MP-0 #5: must NOT offload bot while second player is within 160 blocks");
  Expect(UChunkDormantBotStore::ShouldRestore(botPos, twoPlayersOneNear),
         "MP-0 #5: must restore bot when second player is within 144 blocks");

  const std::vector<glm::vec3> twoPlayersBothFar = {
      glm::vec3(0.f, 65.f, 0.f),
      glm::vec3(100.f, 65.f, 0.f)}; // 200 blocks away
  Expect(UChunkDormantBotStore::ShouldOffload(botPos, twoPlayersBothFar),
         "MP-0 #5: offload when ALL players are > 160 blocks away");
  Expect(!UChunkDormantBotStore::ShouldRestore(botPos, twoPlayersBothFar),
         "must not restore when all players are > 144 blocks away");

  // Hysteresis band (150 blocks: neither offload nor restore).
  const std::vector<glm::vec3> hysteresisBand = {glm::vec3(150.f, 65.f, 0.f)};
  Expect(!UChunkDormantBotStore::ShouldOffload(botPos, hysteresisBand) &&
             !UChunkDormantBotStore::ShouldRestore(botPos, hysteresisBand),
         "hysteresis zone (144..160) prevents offload/restore thrashing");

  // 5. Schedule catch-up position on dormant restore & JSON round-trip.
  DormantBotRecord rec;
  rec.OriginalId = 777;
  rec.Profile.RoleId = "farmer";
  rec.Profile.DisplayName = "Bram";
  rec.Profile.HasHome = true;
  rec.Profile.HomePos = glm::vec3(10.f, 65.f, 10.f);
  rec.Profile.HasWork = true;
  rec.Profile.WorkPos = glm::vec3(25.f, 65.f, 10.f);
  rec.Profile.HasBed = true;
  rec.Profile.BedPos = glm::vec3(12.f, 65.f, 10.f);
  rec.LastBodyOrigin = glm::vec3(18.f, 65.f, 10.f);
  rec.Appearance.hairstyleId = "curly";
  rec.Appearance.topId = "tunic";

  const glm::vec3 nightPos =
      UChunkDormantBotStore::ComputeScheduleCatchUpPosition(rec, 0.92f);
  Expect(nightPos == rec.Profile.BedPos,
         "night restore catches bot up to BedPos");
  const glm::vec3 workPos =
      UChunkDormantBotStore::ComputeScheduleCatchUpPosition(rec, 0.40f);
  Expect(workPos == rec.Profile.WorkPos,
         "daytime restore catches bot up to WorkPos");

  UChunkDormantBotStore dormantStore;
  dormantStore.AddDormantRecord(rec);
  nlohmann::json savedDormant = nlohmann::json::object();
  dormantStore.Serialize(savedDormant);
  UChunkDormantBotStore loadedDormant;
  loadedDormant.Deserialize(savedDormant);
  Expect(loadedDormant.Count() == 1 &&
             loadedDormant.GetRecords()[0].Profile.DisplayName == "Bram" &&
             loadedDormant.GetRecords()[0].Appearance.hairstyleId == "curly",
         "ChunkDormantBotStore JSON round-trip preserves identity & appearance");

  // 6. Encounter spawner Peaceful & spawn-safe rules.
  for (uint64_t r = 0; r < 40; ++r)
  {
    Expect(UEncounterSpawner::ChooseEncounterKind(r, glm::vec3(50.f, 65.f, 0.f),
                                                  true) !=
               EncounterKind::BanditPatrol,
           "Bandit patrol never spawns within 120 blocks of world spawn");
    Expect(UEncounterSpawner::ChooseEncounterKind(r, glm::vec3(300.f, 65.f, 0.f),
                                                  false) !=
               EncounterKind::BanditPatrol,
           "Bandit patrol never spawns on Peaceful difficulty");
  }

  std::cout << "world_poi_and_dormant_test: OK" << std::endl;
  return 0;
}
