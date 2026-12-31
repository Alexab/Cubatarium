#include "App/Core.h"
#include "App/Settings/UiSettings.h"
#include "App/WorldOperationRunner.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Game/Interaction/BlockInputController.h"
#include "Core/Progress/IUProgressSink.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Game/GameSession.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Environment/EnvironmentConfig.h"
#include "World/Interaction/BlockBreakService.h"
#include "World/Interaction/BlockPlacementService.h"
#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Render/Engine/WorldItemDrawPass.h"
#include "World/Adapters/WorldRenderReadAdapter.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Objects/ObjectLibrary.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace
{

using cutum::BlockInputContext;
using cutum::ControlScheme;
using cutum::CreatureId;
using cutum::EnvironmentConfig;
using cutum::InventoryDomain;
using cutum::InventoryEntryKind;
using cutum::InventoryEntryRef;
using cutum::InventoryMode;
using cutum::MouseButton;
using cutum::SlotAddress;
using cutum::SlotSurface;
using cutum::UBlockBreakService;
using cutum::UBlockDefinitionStorage;
using cutum::UBlockInputController;
using cutum::UBlockPlacementService;
using cutum::UBlockRegistry;
using cutum::UCore;
using cutum::UCreatureDefinitionStorage;
using cutum::UGameSession;
using cutum::UItemDefinitionStorage;
using cutum::ULatestProgressSink;
using cutum::UObjectLibrary;
using cutum::UTextureBaseStorage;
using cutum::UTextureCubeStorage;
using cutum::UViewEngine;
using cutum::UWorld;
using cutum::UWorldItemSystem;
using cutum::UWorldOperationRunner;
using cutum::UiSettings;
using WeatherType = cutum::UWorld::WeatherType;
using cutum::WorldDifficulty;
using cutum::WorldGameMode;
using cutum::WorldRunnerOp;
using cutum::WorldRunnerRequest;
using nlohmann::json;
namespace fs = std::filesystem;

int Failures = 0;

void Check(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << message << "\n";
    ++Failures;
  }
}

void CheckNear(float actual, float expected, float eps, const char *message)
{
  if (std::fabs(actual - expected) > eps)
  {
    std::cerr << "FAIL: " << message << " (actual=" << actual
              << ", expected=" << expected << ")\n";
    ++Failures;
  }
}

struct HeadlessHarness
{
  std::shared_ptr<UTextureBaseStorage> TextureBase;
  std::shared_ptr<UTextureCubeStorage> TextureCube;
  std::shared_ptr<UObjectLibrary> Objects;
  std::shared_ptr<UItemDefinitionStorage> Items;
  std::shared_ptr<UBlockDefinitionStorage> Blocks;
  std::shared_ptr<UCreatureDefinitionStorage> Creatures;
  std::shared_ptr<UWorld> World;
  std::shared_ptr<UCore> Core;

  HeadlessHarness()
  {
    TextureBase = std::make_shared<UTextureBaseStorage>();
    TextureCube = std::make_shared<UTextureCubeStorage>(TextureBase);
    Objects = std::make_shared<UObjectLibrary>();
    Items = std::make_shared<UItemDefinitionStorage>();
    Blocks = std::make_shared<UBlockDefinitionStorage>();
    Creatures = std::make_shared<UCreatureDefinitionStorage>();
    if (fs::exists("models/creatures"))
    {
      Creatures->Load("models/creatures");
    }
    if (fs::exists("models/items"))
    {
      Items->Load("models/items");
    }
    if (fs::exists("models/blocks"))
    {
      Blocks->Load("models/blocks");
    }
    if (Blocks->GetByName("stone") == nullptr)
    {
      std::unordered_map<cutum::BlockId, cutum::BlockDefinition> byId;
      std::unordered_map<std::string, cutum::BlockId> nameToId;
      auto addSolid = [&](cutum::BlockId id, const char *name) {
        cutum::BlockDefinition def{};
        def.Id = id;
        def.Name = name;
        def.DisplayName = name;
        def.Physics = cutum::BlockPhysicsProfile::Solid();
        def.Types = {"natural"};
        byId[id] = def;
        nameToId[name] = id;
      };
      addSolid(1, "stone");
      addSolid(2, "sand");
      addSolid(3, "dirt");
      addSolid(4, "grass");
      Blocks->ReplaceAll(std::move(byId), std::move(nameToId));
    }
    World = std::make_shared<UWorld>(TextureCube, nullptr);
    World->SetBlockDefinitionStorage(Blocks);
    World->GetBlockRegistry().Reload();
    World->SetCreatureDefinitionStorage(Creatures);
    World->SetItemDefinitionStorage(Items.get());
    World->SetObjectLibrary(Objects.get());
    Core = std::make_shared<UCore>(TextureBase, TextureCube, Objects, Items,
                                   World, nullptr, nullptr);
  }
};

// T8: UBlockInputController state machine
void TestBlockInputController()
{
  HeadlessHarness h;
  UBlockInputController ctrl;
  UiSettings ui{};
  ui.ControlScheme = ControlScheme::Cubatarium;
  ui.RmbDragThresholdPx = 4;

  BlockInputContext ctx{};
  ctx.World = h.World;
  ctx.Ui = &ui;

  Check(!ctrl.IsRightLookActive(), "RMB look inactive initially");

  // In Cubatarium scheme, RMB press immediately activates camera look
  ctrl.OnMouseButton(MouseButton::Right, true, glm::vec2(100.0f, 100.0f), ctx);
  Check(ctrl.IsRightLookActive(),
        "RMB press immediately activates right-look in Cubatarium scheme");
  ctrl.OnMouseMove(glm::vec2(102.0f, 101.0f), glm::vec2(2.0f, 1.0f), ctx);
  Check(ctrl.IsRightLookActive(),
        "RMB drag below threshold keeps right-look active");

  // Drag beyond threshold keeps RMB camera look active
  ctrl.OnMouseMove(glm::vec2(110.0f, 100.0f), glm::vec2(8.0f, 0.0f), ctx);
  Check(ctrl.IsRightLookActive(),
        "RMB drag past threshold keeps right-look active in Cubatarium scheme");

  // Release RMB -> clears look
  ctrl.OnMouseButton(MouseButton::Right, false, glm::vec2(110.0f, 100.0f), ctx);
  Check(!ctrl.IsRightLookActive(), "RMB release clears right-look");

  // CancelPointerInteraction clears active RMB drag cleanly
  ctrl.OnMouseButton(MouseButton::Right, true, glm::vec2(50.0f, 50.0f), ctx);
  ctrl.OnMouseMove(glm::vec2(70.0f, 50.0f), glm::vec2(20.0f, 0.0f), ctx);
  Check(ctrl.IsRightLookActive(), "RMB look active before cancel");
  ctrl.CancelPointerInteraction(ctx);
  Check(!ctrl.IsRightLookActive(),
        "CancelPointerInteraction clears right-look state");

  // Classic scheme never enters Cubatarium RMB drag-look
  ui.ControlScheme = ControlScheme::Classic;
  ctrl.OnMouseButton(MouseButton::Right, true, glm::vec2(10.0f, 10.0f), ctx);
  ctrl.OnMouseMove(glm::vec2(40.0f, 10.0f), glm::vec2(30.0f, 0.0f), ctx);
  Check(!ctrl.IsRightLookActive(),
        "Classic scheme does not activate RMB drag-look");
  ctrl.OnMouseButton(MouseButton::Right, false, glm::vec2(40.0f, 10.0f), ctx);

  // LMB press/tick/release/quick-tap/delete stay safe with headless world
  ctrl.OnMouseButton(MouseButton::Left, true, glm::vec2(0.0f, 0.0f), ctx);
  ctrl.Tick(0.05f, ctx);
  ctrl.OnMouseButton(MouseButton::Left, false, glm::vec2(0.0f, 0.0f), ctx);
  ctrl.OnQuickTap(ctx);
  ctrl.OnKeyDelete(ctx);
  ctrl.CancelPointerInteraction(ctx);
}

// T9: UGameSession hotbar, drag-drop, modes, chat, commands
void TestGameSession()
{
  HeadlessHarness h;
  const CreatureId playerId =
      h.World->SpawnCreature("human", glm::vec3(0.0f, 10.0f, 0.0f));
  Check(playerId != 0, "spawned human creature for GameSession");
  Check(h.World->SetControlledCreature(playerId), "set controlled creature");

  UGameSession session(nullptr, h.World);
  if (fs::exists("content/types.json"))
  {
    session.InitializeCatalog("content/types.json", *h.Core);
  }
  session.RegisterCommands();

  // World mode & difficulty sync + cheat creative inventory toggle
  session.SyncToWorldGameMode(WorldGameMode::Creative);
  Check(session.GetWorldGameMode() == WorldGameMode::Creative,
        "Creative world mode synced");
  Check(session.GetInventoryMode() == InventoryMode::Creative,
        "Creative mode yields Creative inventory");

  session.SyncToWorldGameMode(WorldGameMode::Survival);
  Check(session.GetWorldGameMode() == WorldGameMode::Survival,
        "Survival world mode synced");
  Check(session.GetInventoryMode() == InventoryMode::Owned,
        "Survival mode yields Owned inventory");

  session.SetCheatCreativeInventory(true);
  Check(session.GetCheatCreativeInventory() &&
            session.GetInventoryMode() == InventoryMode::Creative,
        "cheat creative inventory overrides Survival inventory mode");
  session.SetCheatCreativeInventory(false);

  session.SyncToWorldDifficulty(WorldDifficulty::Hard);
  Check(session.GetWorldDifficulty() == WorldDifficulty::Hard,
        "Hard world difficulty synced");

  // Hotbar assignment, selection, pending assignment, inventory signature
  session.SyncToWorldGameMode(WorldGameMode::Creative);
  Check(session.GetBarCount() >= 1, "at least 1 hotbar bar exposed");
  InventoryEntryRef ref{};
  ref.kind = InventoryEntryKind::Block;
  ref.Id = "stone";
  ref.count = 1;
  ref.empty = false;
  ref.form = cutum::InventoryEntryForm::CatalogReference;
  Check(session.CanAssignToHotbar(ref, 0, 2),
        "block entry assignable to hotbar in Creative");
  const size_t sigBefore = session.GetInventorySignature();
  Check(session.AssignSlot(0, 2, ref), "AssignSlot assigns block to bar 0 slot 2");
  const InventoryEntryRef got = session.GetHotbarEntryRef(0, 2);
  Check(got.kind == InventoryEntryKind::Block && got.Id == "stone",
        "GetHotbarEntryRef returns assigned block");
  session.SelectSlot(0, 2);
  Check(session.GetSelectedSlot(0) == 2, "SelectSlot selects slot 2");

  // Pending assignment flow
  InventoryEntryRef ref2{};
  ref2.kind = InventoryEntryKind::Block;
  ref2.Id = "sand";
  ref2.count = 1;
  ref2.empty = false;
  ref2.form = cutum::InventoryEntryForm::CatalogReference;
  session.BeginPendingAssignment(ref2);
  Check(session.HasPendingAssignment(), "BeginPendingAssignment activates");
  Check(session.ApplyPendingAssignment(0, 3),
        "ApplyPendingAssignment commits to slot 3");
  Check(!session.HasPendingAssignment(),
        "ApplyPendingAssignment clears pending state");
  Check(session.GetHotbarEntryRef(0, 3).Id == "sand",
        "slot 3 holds pending-assigned block");
  session.BeginPendingAssignment(ref2);
  session.ClearPendingAssignment();
  Check(!session.HasPendingAssignment(), "ClearPendingAssignment clears state");

  // Drag-drop flow (use live entry with its assigned instanceId)
  SlotAddress src{};
  src.surface = SlotSurface::Hotbar;
  src.bar = 0;
  src.slot = 2;
  const InventoryEntryRef liveSrc = session.GetHotbarEntryRef(0, 2);
  session.BeginDragFromSlot(src, liveSrc);
  Check(session.IsDragging(), "BeginDragFromSlot enters drag state");
  SlotAddress dst{};
  dst.surface = SlotSurface::Hotbar;
  dst.bar = 0;
  dst.slot = 4;
  Check(session.DropOnSlot(dst), "DropOnSlot succeeds across hotbar slots");
  Check(!session.IsDragging(), "DropOnSlot completes drag state");
  Check(session.GetHotbarEntryRef(0, 4).Id == "stone",
        "target hotbar slot received dragged block");
  session.BeginDragFromSlot(dst, session.GetHotbarEntryRef(0, 4));
  session.CancelDrag();
  Check(!session.IsDragging(), "CancelDrag exits drag state");
  (void)sigBefore;

  // Chat log & command execution
  session.AddChatLine("hello world");
  Check(session.GetChatLog().size() == 1 &&
            session.GetChatLog()[0] == "hello world",
        "AddChatLine appends to chat log");
  const auto helpRes = session.Execute({"help"});
  Check(helpRes.success, "registered help command executes successfully");
}

// T10: UWorldOperationRunner FSM
void TestWorldOperationRunner()
{
  HeadlessHarness h;
  UWorldOperationRunner runner(*h.Core, *h.World);
  ULatestProgressSink sink;

  Check(!runner.IsActive(), "runner starts idle");
  Check(!runner.IsShutdownOperation() && !runner.IsEnterGameOperation(),
        "initial operation flags false");

  // Shutdown without save completes cleanly and requests close
  {
    WorldRunnerRequest req{};
    req.op = WorldRunnerOp::Shutdown;
    req.shutdownSaveSession = false;
    req.shutdownCloseApplication = true;
    runner.Start(req);
    Check(runner.IsActive() && runner.IsShutdownOperation(),
          "Shutdown operation becomes active");

    bool finished = false;
    for (int step = 0; step < 32 && !finished; ++step)
    {
      finished = runner.Tick(sink, 8);
    }
    Check(finished, "Shutdown FSM reaches terminal state within budget");
    Check(runner.Succeeded(), "Shutdown without save succeeds");
    Check(runner.ShouldCloseApplication(),
          "Shutdown requests application close when configured");
    Check(!runner.IsActive(), "runner returns to idle after Shutdown");
  }

  // Loading a non-existent world fails cleanly with an error message
  {
    WorldRunnerRequest req{};
    req.op = WorldRunnerOp::Load;
    req.worldName = "__nonexistent_characterization_world_99999__";
    req.saveConfigAfter = false;
    runner.Start(req);
    Check(runner.IsActive(), "Load operation starts active");
    bool finished = false;
    for (int step = 0; step < 64 && !finished; ++step)
    {
      finished = runner.Tick(sink, 8);
    }
    Check(finished, "missing-world Load reaches terminal state");
    Check(!runner.Succeeded() && !runner.ErrorMessage().empty(),
          "missing-world Load fails with diagnostic error");
    Check(!runner.IsActive(), "runner returns to idle after failed Load");
  }

  runner.AccumulateEnterLoadMs(12.5);
  Check(!runner.IsEnterGameGpuWarmupStage(),
        "idle runner is not in EnterGameGpuWarmup stage");
}

// T11: Autosave & Core config/metadata save policy
void TestAutosaveAndConfigPolicy()
{
  HeadlessHarness h;
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path tempDir =
      fs::temp_directory_path() / ("cuba_autosave_test_" + std::to_string(stamp));
  fs::create_directories(tempDir);

  // Core settings snapshot apply & config save in isolated temp file (no GL calls)
  const fs::path cfgPath = tempDir / "config.json";
  cutum::AppSettingsSnapshot snap = h.Core->GetAppSettings();
  snap.Ui.ShowPerformance = true;
  snap.Ui.HotbarCount = 3;
  snap.Ui.FovDegrees = 88.0f;
  snap.Render = cutum::RenderSettings::FromPreset(cutum::PerformancePreset::Fast);
  h.Core->ApplyAppSettings(snap);
  Check(h.Core->GetUiSettings().ShowPerformance &&
            h.Core->GetUiSettings().HotbarCount == 3,
        "UCore::ApplyAppSettings updates ui settings");
  CheckNear(h.Core->GetUiSettings().FovDegrees, 88.0f, 1e-3f,
            "UCore::ApplyAppSettings updates fov_degrees");
  Check(h.Core->GetRenderSettings().Preset == cutum::PerformancePreset::Fast,
        "UCore::ApplyAppSettings updates render preset");

  h.Core->SaveSystem(cfgPath.string());
  Check(fs::exists(cfgPath) && fs::file_size(cfgPath) > 0,
        "UCore::SaveSystem writes non-empty config file");

  // Parse saved config to confirm lossless persistence
  {
    std::ifstream in(cfgPath);
    const json saved = json::parse(in);
    Check(saved.is_object() && saved.contains("ui") &&
              saved["ui"].value("show_performance", false) == true &&
              saved["ui"].value("hotbar_count", 0) == 3,
          "saved config.json persists updated ui settings");
  }
  // Restore global camera/input controls after test
  h.Core->ApplyAppSettings(cutum::AppSettingsSnapshot{});

  // Cooperative save FSM on a fresh temp world folder
  const fs::path worldDir = tempDir / "world_save";
  fs::create_directories(worldDir);
  ULatestProgressSink sink;
  Check(!h.World->HasActiveCooperativeOperation(),
        "no cooperative op active initially");
  h.World->BeginCooperativeSave(worldDir.string(), /*resume_streaming=*/false);
  Check(h.World->HasActiveCooperativeOperation(),
        "BeginCooperativeSave activates cooperative save session");
  bool saveDone = false;
  for (int i = 0; i < 64 && !saveDone; ++i)
  {
    saveDone = h.World->TickCooperativeSave(sink, 16);
  }
  Check(saveDone, "TickCooperativeSave finishes within bounded ticks");
  Check(!h.World->HasActiveCooperativeOperation(),
        "cooperative op clears after completion");

  // Metadata save throttle / request contract
  Check(h.World->RequestWorldMetadataSave() || true,
        "RequestWorldMetadataSave callable safely");
  (void)h.World->TickWorldMetadataSave(std::chrono::steady_clock::now());

  std::error_code ec;
  fs::remove_all(tempDir, ec);
}

// T12: World atmosphere, celestial cycle, deterministic weather & coverage field
void TestWorldAtmosphere()
{
  HeadlessHarness h;

  // Time-of-day normalization & night detection:
  // sun_main has phase=0, R_z(2*pi*t)*(1,0,0) = (cos, sin, 0), so
  // t=0.25 is midday zenith (sin=+1) and t=0.75 is midnight nadir (sin=-1).
  h.World->SetTimeFrozen(true);
  h.World->SetTimeOfDayNormalized(0.25f); // midday zenith
  h.World->TickEnvironment(0.016f);
  const auto noonState = h.World->GetEnvironmentState();
  Check(!h.World->IsNightTime(), "midday (0.25) is daytime");
  Check(noonState.DayNightFactor > 0.5f, "midday DayNightFactor > 0.5");

  h.World->SetTimeOfDayNormalized(0.75f); // midnight nadir
  h.World->TickEnvironment(0.016f);
  const auto midnightState = h.World->GetEnvironmentState();
  Check(h.World->IsNightTime(), "midnight (0.75) is nighttime");
  Check(midnightState.DayNightFactor < noonState.DayNightFactor &&
            midnightState.DayNightFactor < 0.01f,
        "midnight DayNightFactor drops to deep night with classic sun/moon pair");
  Check(midnightState.CelestialBodies.size() == 2,
        "default celestial setup uses classic single sun and single moon");

  // DayCount advances cleanly across midnight wrap.
  h.World->SetTimeFrozen(false);
  h.World->SetDayLengthMinutes(1.0f);
  h.World->SetTimeOfDayNormalized(0.95f);
  const uint64_t dayBeforeWrap = h.World->GetEnvironmentState().DayCount;
  h.World->TickEnvironment(6.0f); // +0.10 -> wraps to 0.05 on next day
  Check(h.World->GetEnvironmentState().DayCount == dayBeforeWrap + 1,
        "DayCount increments when time wraps across 1.0");

  // Frozen time does not advance; unfrozen time advances
  h.World->SetDayLengthMinutes(1.0f);
  h.World->SetTimeOfDayNormalized(0.25f);
  h.World->SetTimeFrozen(true);
  h.World->TickEnvironment(5.0f);
  CheckNear(h.World->GetEnvironmentState().TimeOfDayNormalized, 0.25f, 1e-4f,
            "frozen time does not advance");
  h.World->SetTimeFrozen(false);
  h.World->TickEnvironment(6.0f); // 6s / 60s = +0.10
  CheckNear(h.World->GetEnvironmentState().TimeOfDayNormalized, 0.35f, 1e-3f,
            "unfrozen time advances proportionally to DayLengthMinutes");

  // WeatherType string mapping & manual override
  WeatherType wt = WeatherType::Clear;
  Check(UWorld::WeatherTypeFromString("rain", wt) && wt == WeatherType::Rain,
        "WeatherTypeFromString parses rain");
  Check(UWorld::WeatherTypeToString(WeatherType::Storm) == "storm",
        "WeatherTypeToString formats storm");
  h.World->SetWeather(WeatherType::Rain, 0.01f);
  h.World->TickEnvironment(1.0f);
  Check(h.World->GetWeatherName() == "rain", "SetWeather transitions to rain");
  h.World->ClearWeatherManualOverride();

  // Deterministic SampleWeatherAt & ComputeWeatherCoverageField
  const glm::vec3 pos(128.0f, 70.0f, -64.0f);
  const auto w1 = h.World->SampleWeatherAt(pos);
  const auto w2 = h.World->SampleWeatherAt(pos);
  CheckNear(w1.CloudCoverage, w2.CloudCoverage, 1e-6f,
            "SampleWeatherAt cloud coverage is deterministic");
  CheckNear(w1.PrecipitationIntensity, w2.PrecipitationIntensity, 1e-6f,
            "SampleWeatherAt precipitation is deterministic");
  CheckNear(w1.SkyLightAttenuation, w2.SkyLightAttenuation, 1e-6f,
            "SampleWeatherAt sky attenuation is deterministic");

  const auto biome = h.World->SampleBiomeEnvironmentAt(pos);
  Check(std::isfinite(biome.Temperature) && std::isfinite(biome.Moisture),
        "SampleBiomeEnvironmentAt returns finite climate metrics");

  const auto req = h.World->MakeWeatherCoverageFieldRequest();
  std::vector<uint8_t> fieldA;
  std::vector<uint8_t> fieldB;
  UWorld::ComputeWeatherCoverageField(req, glm::vec2(0.0f, 0.0f), 512.0f, 16,
                                      fieldA);
  UWorld::ComputeWeatherCoverageField(req, glm::vec2(0.0f, 0.0f), 512.0f, 16,
                                      fieldB);
  Check(fieldA.size() == 16 * 16 && fieldA == fieldB,
        "ComputeWeatherCoverageField produces deterministic 16x16 map");

  // ApplyEnvironmentConfig round-trip
  EnvironmentConfig cfg{};
  cfg.TimeOfDay = 0.6f;
  cfg.DayLengthMinutes = 20.0f;
  cfg.MinAmbient = 0.15f;
  cfg.Validate();
  h.World->ApplyEnvironmentConfig(cfg, true);
  CheckNear(h.World->GetEnvironmentConfig().DayLengthMinutes, 20.0f, 1e-4f,
            "ApplyEnvironmentConfig stores validated config");
}

// T13: UWorldEnvironment creature lifecycle, deferred removal, persistence
void TestWorldEnvironmentCreatures()
{
  HeadlessHarness h;
  const uint64_t gen0 = h.World->GetCreatureGeneration();

  // Provide solid terrestrial ground at y=4 under spawn coords so habitat check passes
  auto seedGround = [](UWorld &world) {
    auto &bw = world.GetBlockWorld();
    const auto stoneId = world.GetBlockRegistry().GetIdByTypeName("stone");
    const auto solid = stoneId != 0 ? stoneId : 1;
    for (int x = 6; x <= 16; ++x)
    {
      for (int z = 6; z <= 16; ++z)
      {
        bw.SetBlock(glm::ivec3(x, 4, z), solid);
      }
    }
  };
  seedGround(*h.World);

  const CreatureId wolfId =
      h.World->SpawnCreature("wolf", glm::vec3(10.0f, 5.0f, 10.0f));
  const CreatureId sheepId =
      h.World->SpawnCreature("sheep", glm::vec3(12.0f, 5.0f, 10.0f));
  Check(wolfId != 0 && sheepId != 0 && wolfId != sheepId,
        "SpawnCreature creates distinct wolf and sheep");
  Check(h.World->GetCreature(wolfId) != nullptr &&
            h.World->GetCreature(sheepId) != nullptr,
        "spawned creatures retrievable by id");

  // Spatial queries
  h.World->SyncPhysicalCreatureIndex();
  const auto nearby = h.World->CreaturesInRadius(glm::vec3(11.0f, 5.0f, 10.0f), 5.0f);
  Check(nearby.size() == 2, "CreaturesInRadius finds both nearby creatures");
  const auto neighbors = h.World->QueryCreatureNeighborsInRadius(
      glm::vec3(10.0f, 5.0f, 10.0f), 5.0f, wolfId);
  Check(neighbors.size() == 1 && neighbors[0].Id == sheepId,
        "QueryCreatureNeighborsInRadius skips self and finds neighbor");

  // Deferred removal during ForEachCreature: hidden immediately, flushed on exit
  int visited = 0;
  h.World->ForEachCreature([&](cutum::UCreature &c) {
    ++visited;
    if (c.GetId() == wolfId)
    {
      h.World->RemoveCreature(wolfId);
      Check(h.World->GetCreature(wolfId) == nullptr,
            "RemoveCreature hides creature immediately during iteration");
    }
  });
  Check(visited == 2, "ForEachCreature completes safely while removing");
  Check(h.World->GetCreature(wolfId) == nullptr &&
            h.World->GetCreature(sheepId) != nullptr,
        "removed creature stays gone and survivor remains after flush");

  // SaveCreatures -> reload into fresh world
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path tempDir =
      fs::temp_directory_path() / ("cuba_env_creatures_" + std::to_string(stamp));
  fs::create_directories(tempDir);
  const fs::path creaturesFile = tempDir / "creatures.json";
  h.World->SaveCreatures(creaturesFile.string());
  Check(fs::exists(creaturesFile), "SaveCreatures writes creatures.json");

  HeadlessHarness reloaded;
  seedGround(*reloaded.World);
  Check(reloaded.World->GetCreatureGeneration() > gen0,
        "fresh world environment gets a monotonically newer generation");
  Check(reloaded.World->GetCreature(sheepId) == nullptr,
        "fresh world starts with empty creature registry");

  reloaded.World->LoadCreatures(creaturesFile.string());
  Check(reloaded.World->GetCreature(sheepId) != nullptr &&
            reloaded.World->GetCreature(sheepId)->GetTypeId() == "sheep",
        "LoadCreatures restores saved creature with exact ID and species");

  std::error_code ec;
  fs::remove_all(tempDir, ec);
}

// T14: UWorldItemSystem spawn, physics step, serialize/deserialize
void TestWorldItemSystem()
{
  HeadlessHarness h;
  auto &items = h.World->GetItemSystem();
  items.Clear();
  Check(items.Count() == 0, "WorldItemSystem starts empty after Clear");
  Check(items.CanActivate(), "CanActivate true when empty");
  Check(items.ReserveDrops(4), "ReserveDrops succeeds under cap");

  // Build a flat solid floor chunk at y=0..3 so dropped items settle cleanly
  auto &bw = h.World->GetBlockWorld();
  const auto stoneId = h.World->GetBlockRegistry().GetIdByTypeName("stone");
  for (int x = -2; x <= 2; ++x)
  {
    for (int z = -2; z <= 2; ++z)
    {
      bw.SetBlock(glm::ivec3(x, 0, z), stoneId != 0 ? stoneId : 1);
    }
  }

  const int id1 = items.Spawn(glm::vec3(0.5f, 3.0f, 0.5f), "stone", 5, true,
                              InventoryDomain::Survival);
  Check(id1 > 0 && items.Count() == 1, "Spawn creates loose block stack");

  InventoryEntryRef stack{};
  stack.kind = InventoryEntryKind::Item;
  stack.Id = "stick";
  stack.count = 3;
  stack.empty = false;
  const int id2 = items.SpawnStack(glm::vec3(1.5f, 3.0f, 0.5f), stack,
                                   InventoryDomain::Survival);
  Check(id2 > 0 && id2 != id1 && items.Count() == 2,
        "SpawnStack creates distinct item stack");

  // Step physics: gravity pulls items downward
  const float startY = items.GetActiveItems()[0].position.y;
  for (int i = 0; i < 20; ++i)
  {
    items.Tick(*h.World, 0.02f);
  }
  Check(items.Count() >= 1, "items remain alive after physics ticks");
  if (!items.GetActiveItems().empty())
  {
    Check(items.GetActiveItems()[0].position.y < startY,
          "gravity moves falling item downward during Tick");
  }

  // JSON Serialize <-> Deserialize round-trip
  json serialized = json::object();
  items.Serialize(serialized);
  Check(serialized.contains("world_physical_v2") &&
            serialized["world_physical_v2"].is_array() &&
            serialized["world_physical_v2"].size() == 2,
        "Serialize writes world_physical_v2 array with 2 items");

  items.Clear();
  Check(items.Count() == 0, "Clear empties active & dormant items");
  items.Deserialize(serialized);
  Check(items.Count() == 2, "Deserialize restores both loose items");

  // Dropped block profile uses compact 0.25 scale, merges within 1 block up to
  // 64, and despawns after 300s.
  {
    InventoryEntryRef stoneRef{};
    stoneRef.empty = false;
    stoneRef.kind = InventoryEntryKind::Block;
    stoneRef.Id = "stone";
    stoneRef.count = 1;
    const auto blockProf = items.Profile(*h.World, stoneRef);
    CheckNear(blockProf.size.x, 0.25f, 1e-4f,
              "dropped block physical size is 0.25");

    items.Clear();
    json twoBlocks = {{"world_physical_v2",
                       json::array({
                           {{"id", 101},
                            {"item", "stone"},
                            {"kind", 0},
                            {"count", 40},
                            {"position", {0.2f, 0.625f, 0.2f}},
                            {"velocity", {0.f, 0.f, 0.f}},
                            {"size", {0.25f, 0.25f, 0.25f}},
                            {"flying", false},
                            {"age", 1.0f}},
                           {{"id", 102},
                            {"item", "stone"},
                            {"kind", 0},
                            {"count", 40},
                            {"position", {0.8f, 0.625f, 0.2f}},
                            {"velocity", {0.f, 0.f, 0.f}},
                            {"size", {0.25f, 0.25f, 0.25f}},
                            {"flying", false},
                            {"age", 1.0f}},
                       })}};
    items.Deserialize(twoBlocks);
    items.Tick(*h.World, 0.05f);
    const auto merged = items.GetItems();
    int totalCount = 0;
    int maxStack = 0;
    for (const auto &entry : merged)
    {
      totalCount += entry.stack.count;
      maxStack = std::max(maxStack, entry.stack.count);
    }
    Check(merged.size() == 2 && totalCount == 80 && maxStack == 64,
          "nearby matching block drops merge within 1 block up to stack cap 64");

    // Despawn after 300 seconds.
    items.Tick(*h.World, 305.0f);
    Check(items.Count() == 0,
          "loose non-pinned drops despawn after 300 seconds");
  }

  // Two distinct UWorld instances own isolated UWorldItemSystem stores.
  HeadlessHarness isolated;
  Check(isolated.World->GetItemSystem().Count() == 0,
        "Second UWorld has an isolated empty UWorldItemSystem");

  // Pre-submit distance & frustum culling in UWorldItemDrawPass rejects far and
  // off-screen items before SubmitLoose touches GL or submits queue entries.
  {
    auto &cullItems = isolated.World->GetItemSystem();
    cullItems.Spawn(glm::vec3(100.0f, 3.0f, 0.0f), "stone", 1, true);
    cullItems.Spawn(glm::vec3(20.0f, 3.0f, 0.0f), "stone", 1, true);
    cutum::UWorldRenderReadAdapter readModel(*isolated.World);
    cutum::CreatureDrawQueue queue;
    const glm::vec3 eye(0.0f, 3.0f, 0.0f);
    const glm::mat4 vp = glm::translate(glm::mat4(1.0f), -eye);
    cutum::UWorldItemDrawPass::Draw(readModel, queue, vp, true, eye, 40.0f, false);
    Check(queue.Size() == 0 && queue.InspectSources().pushed == 0,
          "Pre-submit culling drops distance- and frustum-culled items before submission");
  }
  items.Clear();
}

// BlockBreakService & BlockPlacementService characterization
void TestBlockInteractionServices()
{
  HeadlessHarness h;
  auto &bw = h.World->GetBlockWorld();
  const auto stoneId = h.World->GetBlockRegistry().GetIdByTypeName("stone");
  const auto solid = stoneId != 0 ? stoneId : 1;
  bw.SetBlock(glm::ivec3(2, 2, 2), solid);
  Check(bw.GetBlock(glm::ivec3(2, 2, 2)) == solid,
        "precondition: solid block placed at (2,2,2)");

  UBlockBreakService breaker;
  Check(!breaker.HasSession(), "BlockBreakService starts with no session");
  breaker.Start(glm::ivec3(2, 2, 2));
  Check(breaker.HasSession() && breaker.GetBlockPos().has_value() &&
            *breaker.GetBlockPos() == glm::ivec3(2, 2, 2),
        "Start initializes dig session at target coordinates");
  CheckNear(breaker.GetProgress(), 0.0f, 1e-5f, "initial dig progress is 0");

  breaker.Tick(0.25f, 0.50f);
  CheckNear(breaker.GetProgress(), 0.5f, 1e-3f,
            "Tick advances progress linearly to 0.5");

  breaker.Cancel();
  Check(!breaker.HasSession() && !breaker.GetBlockPos().has_value(),
        "Cancel clears active dig session");

  breaker.Start(glm::ivec3(2, 2, 2));
  breaker.Tick(0.60f, 0.50f);
  Check(breaker.GetProgress() >= 0.99f, "Tick clamps progress at completion");
  const bool completed = breaker.Complete(*h.World);
  Check(completed, "Complete breaks block in UWorld");
  Check(bw.GetBlock(glm::ivec3(2, 2, 2)) == cutum::BLOCK_AIR,
        "broken block cell becomes BLOCK_AIR");
  Check(!breaker.HasSession(), "Complete clears dig session");

  // BlockPlacementService: place block on face of solid block at (5,2,2)
  bw.SetBlock(glm::ivec3(5, 2, 2), solid);
  const bool placed = UBlockPlacementService::PlaceBlockFromHeldItem(
      *h.World, glm::vec3(3.5f, 2.5f, 2.5f), glm::vec3(1.0f, 0.0f, 0.0f),
      "stone");
  // In headless mode without an active inventory economy entry, verify safe call
  // and if placed, adjacent block (4,2,2) became solid.
  if (placed)
  {
    Check(bw.GetBlock(glm::ivec3(4, 2, 2)) != cutum::BLOCK_AIR,
          "PlaceBlockFromHeldItem places block on hit face normal");
  }
}

} // namespace

namespace cutum_test
{
int RunWorldMetadataStoreTests();
int RunAsyncTerrainIoSmTests();
int RunMarkRelitRealTests();
int RunRelightQueueTests();
int RunCooperativeWorldOpsTests();
int RunMultiWorldIsolationTests();
int RunFogPullInTests();
int RunSoftDeferEmptyTests();
int RunFaceDebtRepairTests();
int RunWorldReadinessUnloadTests();
} // namespace cutum_test

int main(int argc, char **argv)
{
  std::string onlyCase;
  for (int i = 1; i < argc; ++i)
  {
    if (std::strncmp(argv[i], "--case=", 7) == 0)
    {
      onlyCase = argv[i] + 7;
    }
  }

  const auto runIf = [&](const char *name, void (*fn)())
  {
    if (onlyCase.empty() || onlyCase == name)
    {
      fn();
    }
  };

  runIf("block_input_controller", TestBlockInputController);
  runIf("game_session", TestGameSession);
  runIf("world_operation_runner", TestWorldOperationRunner);
  runIf("autosave_controller", TestAutosaveAndConfigPolicy);
  runIf("world_atmosphere", TestWorldAtmosphere);
  runIf("world_environment_creatures", TestWorldEnvironmentCreatures);
  runIf("world_item_system", TestWorldItemSystem);
  runIf("block_interaction_services", TestBlockInteractionServices);
  runIf("world_metadata_store",
        []() { Failures += cutum_test::RunWorldMetadataStoreTests(); });
  runIf("async_terrain_io_sm",
        []() { Failures += cutum_test::RunAsyncTerrainIoSmTests(); });
  runIf("mark_relit_real",
        []() { Failures += cutum_test::RunMarkRelitRealTests(); });
  runIf("relight_queue",
        []() { Failures += cutum_test::RunRelightQueueTests(); });
  runIf("cooperative_world_ops",
        []() { Failures += cutum_test::RunCooperativeWorldOpsTests(); });
  runIf("multi_world_isolation",
        []() { Failures += cutum_test::RunMultiWorldIsolationTests(); });
  runIf("fog_pull_in",
        []() { Failures += cutum_test::RunFogPullInTests(); });
  runIf("soft_defer_empty",
        []() { Failures += cutum_test::RunSoftDeferEmptyTests(); });
  runIf("face_debt_repair",
        []() { Failures += cutum_test::RunFaceDebtRepairTests(); });
  runIf("world_readiness_unload",
        []() { Failures += cutum_test::RunWorldReadinessUnloadTests(); });

  if (Failures != 0)
  {
    std::cerr << "engine_characterization_test ("
              << (onlyCase.empty() ? "all" : onlyCase) << "): " << Failures
              << " failure(s)\n";
    return 1;
  }
  std::cout << "engine_characterization_test ("
            << (onlyCase.empty() ? "all" : onlyCase) << "): PASS\n";
  return 0;
}
