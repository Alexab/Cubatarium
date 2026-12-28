#include "App/Platform/AppRunner.h"
#include "App/Application.h"
#include "App/CatalogApplyEntry.h"
#include "App/Core.h"
#include "App/Diagnostics/AutoloadResult.h"
#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "App/Platform/DesktopPlatformWindow.h"
#include "App/Platform/IUPlatformPaths.h"
#include "App/Platform/LauncherCatalogHooks.h"
#include "App/Platform/Log.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/AppState.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Influence/InfluenceEvent.h"
#include "Creatures/Player/User.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/Engine/ViewEngine.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/World.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/FramePerfMonitor.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectLibrary.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

namespace cutum
{
int RunEnterGameSmoke(IUPlatformPaths &paths, int in_game_frames)
{
  if (in_game_frames < 1)
  {
    in_game_frames = 5;
  }

  UDesktopPlatformWindow window;
  if (!window.InitializeHidden(1280, 720, "enter-game-smoke"))
  {
    std::cerr << "enter-game-smoke: failed to initialize window" << std::endl;
    return 1;
  }

  try
  {
    IUPlatformPaths::SetGlobal(
        std::shared_ptr<IUPlatformPaths>(&paths, [](IUPlatformPaths *) {}));

    auto texture_base_instance = std::make_shared<UTextureBaseStorage>();
    auto texture_cube_instance =
        std::make_shared<UTextureCubeStorage>(texture_base_instance);
    auto block_definitions = std::make_shared<UBlockDefinitionStorage>();
    auto object_library = std::make_shared<UObjectLibrary>();
    auto item_definitions = std::make_shared<UItemDefinitionStorage>();
    auto view_engine = std::make_shared<UViewEngine>();
    auto world = std::make_shared<UWorld>(texture_cube_instance, view_engine);
    auto text_renderer = std::make_shared<UTextRenderer>();
    if (!text_renderer->Initialize(16))
    {
      std::cerr << "enter-game-smoke: text renderer init failed" << std::endl;
      return 1;
    }
    text_renderer->SetWindowSize(1280, 720);

    auto geometry_engine = std::make_shared<UGeometryEngine>(
        world, texture_base_instance, texture_cube_instance, text_renderer);
    if (!geometry_engine->InitEngine())
    {
      std::cerr << "enter-game-smoke: geometry engine init failed" << std::endl;
      return 1;
    }

    auto core = std::make_shared<UCore>(
        texture_base_instance, texture_cube_instance, object_library,
        item_definitions, world, geometry_engine, view_engine);
    geometry_engine->SetGameContent(core.get());
    texture_cube_instance->SetBlockDefinitions(block_definitions);
    world->SetBlockDefinitionStorage(block_definitions);

    window.SetInstances(core, world, geometry_engine, view_engine);
    window.SetTextRenderer(text_renderer);

    auto application = std::make_shared<UApplication>(
        core, world, geometry_engine, view_engine, text_renderer,
        geometry_engine->GetShaderManager(), block_definitions);
    window.SetApplication(application);

    const CatalogLauncherRootsView launcherRoots{block_definitions,texture_base_instance,texture_cube_instance,object_library,world,geometry_engine,&core,&application,&window};
    const CatalogApplyScope catalogScope(*core,&launcherRoots,ReadLauncherCatalog,LauncherResourcesCurrent);
    application->Startup(paths.ResolveWritable("config.json").string());
    WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"enter-game-smoke","menu");
    if (!application->StartupSucceeded())
    {
      std::cerr << "enter-game-smoke: startup failed" << std::endl;
      return 1;
    }

    application->ScheduleEnterGame();

    const auto started = std::chrono::steady_clock::now();
    int ingame_frames_seen = 0;
    bool loading_seen = false;
    window.SetStopPredicate(
        [&]()
        {
          const auto elapsed_ms =
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - started)
                  .count();
          if (elapsed_ms > 180000)
          {
            return true;
          }
          if (application->GetState() == AppState::Loading)
          {
            loading_seen = true;
          }
          if (application->GetState() == AppState::InGame)
          {
            ++ingame_frames_seen;
            if(ingame_frames_seen==1)WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"enter-game-smoke","in-game");
          }
          return ingame_frames_seen >= in_game_frames;
        });

    window.Run();

    world->PrepareForShutdown();

    LogWorldLoadDiag("enter_game_smoke_end", *world);
    WarnIfTerrainMeshesMissing(*world, "enter-game-smoke");

    const size_t blocks = world->GetBlockWorld().CountNonAir();
    const size_t cache = world->GetMeshService().GetGreedyCacheSize();
    const size_t batches =
        world->GetMeshService().GetCache().GetGreedyOpaqueCutoutRefs().size() +
        world->GetMeshService().GetCache().GetGreedyTransparentRefs().size();
    const size_t vertices = world->GetMeshService().GetGreedyVertexCount();

    int exit_code = 0;
    if (!loading_seen)
    {
      std::cerr << "enter-game-smoke: FAIL loading screen never shown"
                << std::endl;
      exit_code = 1;
    }
    else if (ingame_frames_seen < in_game_frames)
    {
      std::cerr << "enter-game-smoke: FAIL timed out before in-game (frames="
                << ingame_frames_seen << ")" << std::endl;
      exit_code = 1;
    }
    else if (blocks > 0 && cache == 0 && batches == 0)
    {
      std::cerr << "enter-game-smoke: FAIL terrain meshes missing" << std::endl;
      exit_code = 1;
    }
    else
    {
      std::cout << "enter-game-smoke: PASS blocks=" << blocks
                << " greedy_batches=" << batches << std::endl;
    }

    const std::filesystem::path report_path =
        GetExecutableDirectory() / "enter_game_smoke_report.txt";
    std::ofstream report(report_path);
    if (report)
    {
      report << "exit_code=" << exit_code << '\n'
             << "loading_seen=" << (loading_seen ? 1 : 0) << '\n'
             << "ingame_frames=" << ingame_frames_seen << '\n'
             << "default_world=" << core->GetAppSettings().DefaultWorld << '\n'
             << "blocks=" << blocks << '\n'
             << "greedy_cache=" << cache << '\n'
             << "greedy_batches=" << batches << '\n'
             << "greedy_vertices=" << vertices << '\n';
    }

    return exit_code;
  }
  catch (const std::exception &e)
  {
    std::cerr << "enter-game-smoke: exception: " << e.what() << std::endl;
    return 1;
  }
}

int RunAutoloadLastWorld(IUPlatformPaths &paths,
                         const AutoloadLastWorldOptions &options)
{
  AutoloadLastWorldOptions opt = options;
  if (opt.InGameFrames < 1)
  {
    opt.InGameFrames = 5;
  }
  if (opt.TimeoutSec <= 0.0)
  {
    opt.TimeoutSec = 600.0;
  }

  UDesktopPlatformWindow window;
  const bool window_ok =
      opt.VisibleWindow
          ? window.Initialize(1280, 720, "Cubatarium autoload")
          : window.InitializeHidden(1280, 720, "Cubatarium autoload");
  if (!window_ok)
  {
    std::cerr << "autoload-last-world: failed to initialize window"
              << std::endl;
    return 1;
  }

  std::string_view stop_reason = "unknown";
  bool saw_load_failure = false;
  try
  {
    IUPlatformPaths::SetGlobal(
        std::shared_ptr<IUPlatformPaths>(&paths, [](IUPlatformPaths *) {}));

    auto texture_base_instance = std::make_shared<UTextureBaseStorage>();
    auto texture_cube_instance =
        std::make_shared<UTextureCubeStorage>(texture_base_instance);
    auto block_definitions = std::make_shared<UBlockDefinitionStorage>();
    auto object_library = std::make_shared<UObjectLibrary>();
    auto item_definitions = std::make_shared<UItemDefinitionStorage>();
    auto view_engine = std::make_shared<UViewEngine>();
    auto world = std::make_shared<UWorld>(texture_cube_instance, view_engine);
    auto text_renderer = std::make_shared<UTextRenderer>();
    if (!text_renderer->Initialize(16))
    {
      std::cerr << "autoload-last-world: text renderer init failed"
                << std::endl;
      return 1;
    }
    text_renderer->SetWindowSize(1280, 720);

    auto geometry_engine = std::make_shared<UGeometryEngine>(
        world, texture_base_instance, texture_cube_instance, text_renderer);
    if (!geometry_engine->InitEngine())
    {
      std::cerr << "autoload-last-world: geometry engine init failed"
                << std::endl;
      return 1;
    }

    auto core = std::make_shared<UCore>(
        texture_base_instance, texture_cube_instance, object_library,
        item_definitions, world, geometry_engine, view_engine);
    geometry_engine->SetGameContent(core.get());
    texture_cube_instance->SetBlockDefinitions(block_definitions);
    world->SetBlockDefinitionStorage(block_definitions);

    window.SetInstances(core, world, geometry_engine, view_engine);
    window.SetTextRenderer(text_renderer);

    auto application = std::make_shared<UApplication>(
        core, world, geometry_engine, view_engine, text_renderer,
        geometry_engine->GetShaderManager(), block_definitions);
    window.SetApplication(application);

    const CatalogLauncherRootsView launcherRoots{block_definitions,texture_base_instance,texture_cube_instance,object_library,world,geometry_engine,&core,&application,&window};
    const CatalogApplyScope catalogScope(*core,&launcherRoots,ReadLauncherCatalog,LauncherResourcesCurrent);
    application->Startup(paths.ResolveWritable("config.json").string());
    WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"autoload","menu");
    if (!application->StartupSucceeded())
    {
      std::cerr << "autoload-last-world: startup failed" << std::endl;
      return 1;
    }

    if (!opt.WorldName.empty())
    {
      AppSettingsSnapshot settings = core->GetAppSettings();
      settings.DefaultWorld = opt.WorldName;
      core->ApplyAppSettings(settings);
    }

    UFramePerfMonitor::EnsureSession();
    application->ScheduleEnterGame();

    const auto started = std::chrono::steady_clock::now();
    int ingame_frames_seen = 0;
    bool loading_seen = false;
    bool drop_player_applied = false;
    glm::vec3 drop_start_position(0.0f);
    bool forced_hardcore_death_applied = false;
    window.SetStopPredicate(
        [&]()
        {
          if (opt.ForceCreatureAiTicks)
          {
            // Headless smoke rendering may exceed the production hitch
            // threshold continuously. Preserve normal simulation updates but
            // let the AI scheduler exercise the same fixed-step behavior.
            world->SetWallFrameDelta(1.0 / 60.0);
          }
          const double elapsed_sec =
              std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                            started)
                  .count();
          if (elapsed_sec >= opt.TimeoutSec)
          {
            stop_reason = "timeout";
            return true;
          }
          if (application->GetState() == AppState::Loading)
          {
            loading_seen = true;
          }
          if (application->IsLoadFailureVisible())
          {
            // Give the window a complete render cycle to record the error.
            if (saw_load_failure)
            {
              stop_reason = "load_failed";
              return true;
            }
            saw_load_failure = true;
          }
          if (application->GetState() == AppState::InGame)
          {
            if (opt.ForceHardcoreDeath && !forced_hardcore_death_applied &&
                world->GetGameMode() == WorldGameMode::Survival &&
                world->GetDifficulty() == WorldDifficulty::Hardcore)
            {
              if (UCreature *player_creature = world->GetPlayerCreature())
              {
                CreatureVitals &vitals = player_creature->GetVitals();
                vitals.fatalWounds = std::max(0, vitals.maxFatalWounds - 1);
                vitals.health = 1.0f;
                CreatureVitalsSystem::ApplyDamage(
                    *world, *player_creature, 1.0f, world->GetGameMode(), "qa");
                forced_hardcore_death_applied = true;
              }
            }
            if (!drop_player_applied && opt.DropPlayerAtY > 0.0f)
            {
              auto camera = world->GetCurrentUserCamera();
              auto user = world->GetCurrentUser();
              if (camera && user)
              {
                drop_start_position = camera->GetPosition();
                drop_start_position.y = opt.DropPlayerAtY;
                camera->SetFreeMove(false);
                camera->SetPosition(drop_start_position);
                camera->ResetVerticalPhysics();
                user->SetPosition(drop_start_position);
                if (UCreature *controlled = world->GetControlledCreature())
                {
                  controlled->SetBodyOrigin(glm::vec3(
                      drop_start_position.x,
                      drop_start_position.y - controlled->GetEyeOffset().y,
                      drop_start_position.z));
                  controlled->GetLocomotion().SetMode(
                      CreatureMovementMode::Walking);
                }
                drop_player_applied = true;
              }
            }
            ++ingame_frames_seen;
            if(ingame_frames_seen==1)WriteCatalogRuntimeDomain(*core,*application,launcherRoots,"autoload","in-game");
            if (ingame_frames_seen >= opt.InGameFrames)
            {
              stop_reason = "ingame_ok";
              return true;
            }
          }
          return false;
        });

    window.Run();

    size_t creature_count = 0;
    size_t natural_creature_count = 0;
    size_t hostile_creature_count = 0;
    size_t natural_hostile_creature_count = 0;
    world->ForEachCreature(
        [&](const UCreature &creature)
        {
          if (creature.IsPlayerCharacter())
          {
            return;
          }
          ++creature_count;
          if (creature.GetSpawnSource() ==
              CreatureSpawnSource::NaturalPopulation)
          {
            ++natural_creature_count;
          }
          const CreatureDefinition *definition =
              world->GetCreatureDefinition(creature.GetTypeId());
          const bool hostile =
              definition &&
              std::find(definition->catalog.tags.begin(),
                        definition->catalog.tags.end(),
                        "hostile") != definition->catalog.tags.end();
          if (hostile)
          {
            ++hostile_creature_count;
            if (creature.GetSpawnSource() ==
                CreatureSpawnSource::NaturalPopulation)
            {
              ++natural_hostile_creature_count;
            }
          }
        });

    const std::filesystem::path world_folder =
        world->GetWorldFolderPath().empty()
            ? (paths.ResolveWritable("worlds") / world->GetWorldName())
            : std::filesystem::path(world->GetWorldFolderPath());
    const std::filesystem::path creature_save_path =
        world_folder / "creatures.json";
    // This diagnostic export is separate from the application's shutdown
    // save. Do not write, or credit stale files, after a failed or partial run.
    const bool export_creatures = CanExportAutoloadCreatures(
        stop_reason, ingame_frames_seen, world->CanWriteOwnership());
    std::error_code creature_save_ec;
    if (export_creatures)
    {
      std::filesystem::create_directories(creature_save_path.parent_path(),
                                          creature_save_ec);
      if (!creature_save_ec)
        world->SaveCreatures(creature_save_path.string());
    }
    size_t saved_creature_count = 0;
    bool creatures_saved = false;
    if (export_creatures && !creature_save_ec)
    {
      std::ifstream creature_save_file(creature_save_path);
      if (creature_save_file)
      {
        try
        {
          nlohmann::json saved_creatures;
          creature_save_file >> saved_creatures;
          if (saved_creatures.contains("creatures") &&
              saved_creatures["creatures"].is_array())
          {
            saved_creature_count = saved_creatures["creatures"].size();
            creatures_saved = saved_creature_count == creature_count;
          }
        }
        catch (const nlohmann::json::exception &)
        {
          creatures_saved = false;
        }
      }
    }

    const UCreature *player = world->GetPlayerCreature();
    const auto player_camera = world->GetCurrentUserCamera();
    const glm::vec3 player_position =
        player_camera ? player_camera->GetPosition() : glm::vec3(0.0f);
    const float player_health = player ? player->GetVitals().health : -1.0f;
    bool drop_test_passed = opt.DropPlayerAtY <= 0.0f;
    const bool hardcore_death_passed =
        !opt.ForceHardcoreDeath ||
        (forced_hardcore_death_applied && world->IsPlayerDead() &&
         world->IsHardcoreDead());
    if (opt.DropPlayerAtY > 0.0f && drop_player_applied && player &&
        player_camera)
    {
      const float feet_y = player_position.y - player->GetEyeOffset().y;
      const auto ground = world->QueryGroundFeetYUnder(
          static_cast<int>(std::floor(player_position.x)),
          static_cast<int>(std::floor(player_position.z)), feet_y);
      drop_test_passed = player_position.y < drop_start_position.y - 10.0f &&
                         ground && std::abs(feet_y - *ground) < 1.0f &&
                         !world->IsPlayerDead() && player_health > 0.0f;
    }

    world->PrepareForShutdown();
    LogWorldLoadDiag("autoload_last_world_end", *world);

    UWorld::EnterGameMeshWarmupBlockers blockers{};
    world->SampleEnterGameMeshWarmupBlockers(blockers);

    const bool window_closed = application->DidCompleteWindowClose();
    const auto [exit_code, exit_reason] = ResolveAutoloadResult(
        stop_reason, loading_seen, ingame_frames_seen, opt.InGameFrames,
        window_closed, drop_test_passed, hardcore_death_passed);

    const std::filesystem::path report_path =
        GetExecutableDirectory() / "logs" / "autoload_report.txt";
    std::error_code ec;
    std::filesystem::create_directories(report_path.parent_path(), ec);
    std::ofstream report(report_path);
    if (report)
    {
      const double elapsed_sec = std::chrono::duration<double>(
                                     std::chrono::steady_clock::now() - started)
                                     .count();
      report << "exit_code=" << exit_code << '\n'
             << "exit_reason=" << exit_reason << '\n'
             << "elapsed_sec=" << elapsed_sec << '\n'
             << "loading_seen=" << (loading_seen ? 1 : 0) << '\n'
             << "ingame_frames=" << ingame_frames_seen << '\n'
             << "ingame_frames_requested=" << opt.InGameFrames << '\n'
             << "window_close_completed=" << (window_closed ? 1 : 0) << '\n'
             << "default_world=" << core->GetAppSettings().DefaultWorld << '\n'
             << "loaded_world_name=" << world->GetWorldName() << '\n'
             << "world_folder=" << world_folder.string() << '\n'
             << "game_mode=" << WorldGameModeToString(world->GetGameMode())
             << '\n'
             << "difficulty=" << WorldDifficultyToString(world->GetDifficulty())
             << '\n'
             << "player_dead=" << (world->IsPlayerDead() ? 1 : 0) << '\n'
             << "hardcore_dead=" << (world->IsHardcoreDead() ? 1 : 0) << '\n'
             << "creatures=" << creature_count << '\n'
             << "natural_creatures=" << natural_creature_count << '\n'
             << "hostile_creatures=" << hostile_creature_count << '\n'
             << "natural_hostile_creatures=" << natural_hostile_creature_count
             << '\n'
             << "player_health=" << player_health << '\n'
             << "player_position=" << player_position.x << ','
             << player_position.y << ',' << player_position.z << '\n'
             << "forced_creature_ai_ticks="
             << (opt.ForceCreatureAiTicks ? 1 : 0) << '\n'
             << "drop_player_applied=" << (drop_player_applied ? 1 : 0) << '\n'
             << "drop_test_passed=" << (drop_test_passed ? 1 : 0) << '\n'
             << "drop_start_position=" << drop_start_position.x << ','
             << drop_start_position.y << ',' << drop_start_position.z << '\n'
             << "forced_hardcore_death_applied="
             << (forced_hardcore_death_applied ? 1 : 0) << '\n'
             << "hardcore_death_passed=" << (hardcore_death_passed ? 1 : 0)
             << '\n'
             << "creatures_saved=" << (creatures_saved ? 1 : 0) << '\n'
             << "saved_creatures=" << saved_creature_count << '\n'
             << "creature_save_path=" << creature_save_path.string() << '\n'
             << "mesh_dirty=" << (blockers.dirty ? 1 : 0) << '\n'
             << "mesh_missing_greedy=" << (blockers.missing_greedy ? 1 : 0)
             << '\n'
             << "mesh_gpu_pending_near=" << blockers.gpu_pending_near << '\n'
             << "mesh_async_pending=" << (blockers.async_mesh_pending ? 1 : 0)
             << '\n'
             << "mesh_visual_warmup=" << (blockers.visual_warmup ? 1 : 0)
             << '\n'
             << "ring_not_ready=" << world->CountPostLoadRingNotReady() << '\n'
             << "spawn_mesh_ring_ready="
             << (world->IsSpawnMeshRingReady() ? 1 : 0) << '\n';
    }

    if (exit_code == 0)
    {
      std::cout << "autoload-last-world: PASS ingame_frames="
                << ingame_frames_seen << " creatures=" << creature_count
                << " natural_creatures=" << natural_creature_count << std::endl;
    }
    else
    {
      std::cerr << "autoload-last-world: FAIL reason=" << exit_reason
                << " ingame_frames=" << ingame_frames_seen << std::endl;
    }

    UFramePerfMonitor::Shutdown();
    return exit_code;
  }
  catch (const std::exception &e)
  {
    std::cerr << "autoload-last-world: exception: " << e.what() << std::endl;
    return 1;
  }
}

} // namespace cutum
