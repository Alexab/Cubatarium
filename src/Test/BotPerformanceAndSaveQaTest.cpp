#include "Activity/Agents/NpcRoleActivityAgent.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Core/RoleAppearancePreset.h"
#include "Creatures/Factions/FactionSystem.h"
#include "Creatures/Visual/HumanAtlasCompositor.h"
#include "Game/Economy/TradeService.h"
#include "Game/Fishing/FishingService.h"
#include "Navigation/NavigationPathBudget.h"
#include "Navigation/UNavigationPathfinder.h"
#include "Test/Support/CreatureActivityMocks.h"
#include "Test/TestSupport.h"
#include "World/Interaction/WorldBlockStateStore.h"
#include "World/Persistence/OwnershipValidation.h"
#include "World/Poi/ChunkDormantBotStore.h"
#include "World/Poi/WorldPoiRegistry.h"
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>
#include <unordered_map>
#include <unordered_set>

using namespace cutum;

static constexpr cutum::test::FatalExpectations Expect{
    "bot_performance_and_save_qa_test"};

namespace
{

class UStressPerceptionMock final : public cutum::test::UWorldPerceptionMockBase
{
public:
  float TimeOfDay{0.42f};
  bool Night{false};
  std::vector<CreatureNeighborView> Actors;

  float GetTimeOfDayNormalized() const override { return TimeOfDay; }
  bool IsNightTime() const override { return Night; }
  bool IsWithinActivityRange(const glm::vec3 &) const override { return true; }

  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                 CreatureId skip_id) const override
  {
    std::vector<CreatureNeighborView> out;
    const float r2 = radius * radius;
    for (const auto &a : Actors)
    {
      if (a.Id == skip_id)
        continue;
      const glm::vec3 d = a.bodyOrigin - center;
      if (d.x * d.x + d.z * d.z <= r2)
        out.push_back(a);
    }
    return out;
  }
};

class UStressSinkMock final : public IUCreatureActivitySink
{
public:
  struct Entry
  {
    CreatureActivityView View;
    CreatureBehaviorSnapshot Snap;
    NpcProfile Profile;
    CreatureIntent LastIntent;
  };
  std::unordered_map<CreatureId, Entry> Map;
  UNavigationPathBudget PathBudget;

  std::optional<CreatureActivityView>
  GetCreatureView(CreatureId Id) const override
  {
    auto it = Map.find(Id);
    return it == Map.end() ? std::nullopt : std::optional(it->second.View);
  }
  std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId Id) const override
  {
    auto it = Map.find(Id);
    return it == Map.end() ? std::nullopt : std::optional(it->second.Snap);
  }
  void SetIntent(CreatureId Id, const CreatureIntent &intent) override
  {
    Map[Id].LastIntent = intent;
  }
  const UWorld &GetWorld() const override
  {
    return *reinterpret_cast<const UWorld *>(this);
  }
  std::optional<NpcProfile> GetNpcProfile(CreatureId Id) const override
  {
    auto it = Map.find(Id);
    return it == Map.end() ? std::nullopt : std::optional(it->second.Profile);
  }
  FactionId GetCreatureFaction(CreatureId Id) const override
  {
    auto it = Map.find(Id);
    return it == Map.end() ? FactionId::Wildlife : it->second.Profile.Faction;
  }
  bool IsFactionHostile(CreatureId self, CreatureId other) const override
  {
    return (GetCreatureFaction(self) == FactionId::Bandits) !=
           (GetCreatureFaction(other) == FactionId::Bandits);
  }
  glm::vec3 SteerAlongPath(CreatureNavigationState &, CreatureId id,
                           const std::string &, const glm::vec3 &from,
                           const glm::vec3 &goal, const NavigationQuery &,
                           float, float) const override
  {
    auto &budget = const_cast<UNavigationPathBudget &>(PathBudget);
    const int share = budget.RequestSearch(id);
    if (share > 0)
      budget.TryConsumeExpand();
    glm::vec3 d = goal - from;
    d.y = 0.f;
    const float len = glm::length(d);
    return len > 1e-4f ? d / len : glm::vec3(0.f);
  }
};

} // namespace

int main()
{
  // -------------------------------------------------------------------------
  // 1. 60-Bot Stress Benchmark across all 13 roles + UNavigationPathBudget
  // -------------------------------------------------------------------------
  static constexpr std::array<const char *, 16> kAllRoles = {
      "companion",      "villager",        "farmer",       "shepherd",
      "hunter",         "fisherman",       "trader",       "wandering_trader",
      "guard",          "woodcutter",      "miner",        "blacksmith",
      "builder",        "bandit_raider",   "bandit_archer","bandit_leader"};

  UStressPerceptionMock perc;
  UStressSinkMock sink;
  sink.PathBudget.SetExpandsPerTick(256);
  UNpcRoleActivityAgent agent;
  CreatureBehaviorParams bp;

  constexpr int kBotCount = 60;
  for (int i = 0; i < kBotCount; ++i)
  {
    const CreatureId id = static_cast<CreatureId>(100 + i);
    const std::string role = kAllRoles[static_cast<size_t>(i) % kAllRoles.size()];
    const float x = static_cast<float>((i % 10) * 6);
    const float z = static_cast<float>((i / 10) * 6);

    UStressSinkMock::Entry e;
    e.View.Id = id;
    e.View.typeId = "bot";
    e.View.bodyOrigin = {x, 65.f, z};
    e.View.onGround = true;
    e.View.satiety = 0.9f;
    e.Snap.behavior.moveSpeed = 3.0f;
    e.Snap.behavior.aggroRadius = 16.f;
    e.Snap.locomotion.walkSpeed = 3.0f;
    e.Snap.habitat = CreatureHabitat::Terrestrial;
    e.Profile.RoleId = role;
    e.Profile.Faction = DefaultFactionForRole(role);
    e.Profile.HasHome = true;
    e.Profile.HomePos = {x, 65.f, z};
    e.Profile.HasWork = true;
    e.Profile.WorkPos = {x + 5.f, 65.f, z + 3.f};
    e.Profile.HasBed = true;
    e.Profile.BedPos = {x - 2.f, 65.f, z - 2.f};
    sink.Map[id] = std::move(e);
    perc.Actors.push_back({id, {x, 65.f, z}});
    agent.OnCreatureAdded(id, bp);
  }

  constexpr int kTicks = 120;
  const auto t0 = std::chrono::steady_clock::now();
  for (int t = 0; t < kTicks; ++t)
  {
    sink.PathBudget.BeginActivityTick();
    perc.TimeOfDay = static_cast<float>(t % 100) * 0.01f;
    perc.Night = perc.TimeOfDay >= 0.82f || perc.TimeOfDay < 0.22f;
    agent.Tick(perc, sink, 0.1f);
    Expect(sink.PathBudget.GetExpandsUsed() <= 256,
           "UNavigationPathBudget must never exceed per-tick expand cap");
    for (const auto &[id, entry] : sink.Map)
    {
      const glm::vec3 &m = entry.LastIntent.moveDirWorld;
      Expect(std::isfinite(m.x) && std::isfinite(m.y) && std::isfinite(m.z),
             "60-bot stress tick must never emit NaN/Inf motion vectors");
    }
  }
  const double totalMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
          .count();
  const double avgMsPerTick = totalMs / static_cast<double>(kTicks);
  std::cout << "bot_performance_and_save_qa_test: 60 bots x 120 ticks = "
            << totalMs << " ms (" << avgMsPerTick << " ms/tick)" << std::endl;
  Expect(avgMsPerTick < 5.0,
         "60 active bots AI tick must stay comfortably under 5ms budget");

  // -------------------------------------------------------------------------
  // 2. Modular Appearance Preset Roll Variety & Deterministic Key (MP-0 #3)
  // -------------------------------------------------------------------------
  std::unordered_set<std::string> uniqueCompositeKeys;
  for (size_t i = 0; i < 64; ++i)
  {
    const std::string role = kAllRoles[i % kAllRoles.size()];
    const RoleAppearancePreset preset = MakeBuiltinRoleAppearancePreset(role);
    const uint64_t seed = 0xA11CE000ULL + static_cast<uint64_t>(i * 97);
    const HumanAppearance a = RollAppearanceFromPreset(preset, seed);
    const HumanAppearance b = RollAppearanceFromPreset(preset, seed);
    Expect(a.TextureCompositeKey() == b.TextureCompositeKey(),
           "Appearance roll & Fnv1a64 composite key must be deterministic");
    uniqueCompositeKeys.insert(a.TextureCompositeKey());
  }
  Expect(uniqueCompositeKeys.size() >= 48,
         "64 rolled NPCs across 16 roles should produce rich visual diversity");

  // -------------------------------------------------------------------------
  // 3. Full Unified Save/Load Round-Trip QA (Factions, BlockStates, POIs, Dormant)
  // -------------------------------------------------------------------------
  UFactionSystem factions;
  factions.AdjustReputation(1, FactionId::Villagers, 35);
  factions.AdjustReputation(2, FactionId::Villagers, -25);
  factions.AdjustSettlementReputation(1, 5001, 20);

  UWorldBlockStateStore blocks;
  blocks.SetDoorOpen({10, 65, 10}, true, 1, 0.f, true);
  blocks.RegisterBed({12, 65, 10}, 5001);
  blocks.ClaimBed({12, 65, 10}, 101);
  blocks.EnsureChest({14, 65, 10}, 5001);
  blocks.DepositItem({14, 65, 10}, InventoryEntryKind::Item, "coin", 42, 1);
  blocks.StartCooking({16, 65, 10}, "raw_fish");

  UWorldPoiRegistry pois;
  pois.RegisterPoi(UWorldPoiRegistry::CreatePoiTemplate(PoiKind::Village, {0, 64, 0}, 1));
  pois.RegisterPoi(UWorldPoiRegistry::CreatePoiTemplate(PoiKind::FishingDock, {120, 62, 0}, 2));
  pois.RegisterPoi(UWorldPoiRegistry::CreatePoiTemplate(PoiKind::BanditCamp, {240, 68, 240}, 3));

  UChunkDormantBotStore dormant;
  DormantBotRecord drec;
  drec.OriginalId = 301;
  drec.Profile.RoleId = "fisherman";
  drec.Profile.DisplayName = "Oren";
  drec.Profile.SettlementId = 5001;
  drec.Appearance = RollAppearanceFromPreset(
      MakeBuiltinRoleAppearancePreset("fisherman"), 7777ULL);
  drec.LastBodyOrigin = {120.f, 63.f, 2.f};
  dormant.AddDormantRecord(drec);

  nlohmann::json saveDoc = nlohmann::json::object();
  factions.Serialize(saveDoc);
  blocks.Serialize(saveDoc);
  pois.Serialize(saveDoc);
  dormant.Serialize(saveDoc);

  UFactionSystem loadedFactions;
  UWorldBlockStateStore loadedBlocks;
  UWorldPoiRegistry loadedPois;
  UChunkDormantBotStore loadedDormant;
  loadedFactions.Deserialize(saveDoc);
  loadedBlocks.Deserialize(saveDoc);
  loadedPois.Deserialize(saveDoc);
  loadedDormant.Deserialize(saveDoc);

  Expect(loadedFactions.GetReputation(1, FactionId::Villagers) == 35 &&
             loadedFactions.GetReputation(2, FactionId::Villagers) == -25 &&
             loadedFactions.GetSettlementReputation(1, 5001) == 20,
         "Multi-player faction & settlement reputations survive save/load");
  Expect(loadedBlocks.IsDoorOpen({10, 65, 10}) &&
             loadedBlocks.CountInChest({14, 65, 10}, InventoryEntryKind::Item, "coin") == 42 &&
             loadedBlocks.GetBed({12, 65, 10})->ClaimedBy == 101 &&
             loadedBlocks.GetCampfire({16, 65, 10})->CookingInputId == "raw_fish",
         "Block states (door, bed, coin chest, cooking campfire) survive save/load");
  Expect(loadedPois.Count() == 3, "All 3 POIs survive save/load");
  Expect(loadedDormant.Count() == 1 &&
             loadedDormant.GetRecords()[0].Profile.DisplayName == "Oren" &&
             loadedDormant.GetRecords()[0].Appearance.TextureCompositeKey() ==
                 drec.Appearance.TextureCompositeKey(),
         "Dormant NPC identity & modular appearance survive save/load");

  // -------------------------------------------------------------------------
  // 4. Real UHumanAtlasCompositor & UHumanAtlasLayerCache + ownership::Validate
  // -------------------------------------------------------------------------
  {
    UHumanAtlasLayerCache layerCache;
    HumanAppearance look = RollAppearanceFromPreset(
        MakeBuiltinRoleAppearancePreset("blacksmith"), 123456ULL);
#ifdef CUBATARIUM_SOURCE_DIR
    const std::filesystem::path layersRoot =
        std::filesystem::path(CUBATARIUM_SOURCE_DIR) /
        "models/creatures/human/layers";
#else
    const std::filesystem::path layersRoot("models/creatures/human/layers");
#endif
    Expect(UHumanAtlasCompositor::HasModularLayers(layersRoot),
           "Modular human layers exist on disk");
    {
      const auto outImg =
          UHumanAtlasCompositor::Composite(layersRoot, look, "", &layerCache);
      Expect(outImg.Valid && outImg.Width == UHumanAtlasCompositor::kAtlasSize &&
                 outImg.Height == UHumanAtlasCompositor::kAtlasSize &&
                 outImg.Pixels.size() ==
                     static_cast<size_t>(outImg.Width) * outImg.Height * 4,
             "UHumanAtlasCompositor composes a real 256x256 RGBA atlas from disk layers");
      Expect(layerCache.Count() > 0 && layerCache.TotalPixelBytes() > 0,
             "UHumanAtlasLayerCache populates decoded layers and tracks exact byte footprint");
    }

    // Validate unified saveDoc passes ownership::Validate!
    saveDoc["format_version"] = 2;
    saveDoc["creatures"] = nlohmann::json::array();
    nlohmann::json emptyUsers = nlohmann::json::object();
    ownership::Validate(saveDoc, emptyUsers, false);
  }

  std::cout << "bot_performance_and_save_qa_test: OK" << std::endl;
  return 0;
}
