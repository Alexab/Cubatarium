#include "App/ConfigStore.h"

#include "App/LegacyConfigAdapter.h"
#include "App/RuntimeTuningConfig.h"
#include "Core/Platform/GameDataRoot.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "Core/Settings/GraphicsQualityProfile.h"
#include "World/Diagnostics/CreatureMovementDiagnostics.h"
#include "World/IO/AtomicWorldFile.h"
#include "WorldGen/Core/ProceduralConfigIO.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace cutum
{

namespace
{

using json = nlohmann::json;

void ApplyStandardPhysicsDefaults(PhysicsProfile &profile,
                                  PhysicsFeatureFlags &flags)
{
  profile = PhysicsProfile::Standard;
  flags.EnableBlockEvents = true;
  flags.EnableFalling = true;
  flags.EnableFluids = true;
  flags.EnableCollisionBroadphase = true;
  flags.EnableCollisionReadinessGate = true;
  flags.FallingShadowMode = true;
  flags.LiquidShadowMode = false;
}

json SerializeGameplaySection(const EngineConfigData &cfg)
{
  json gameplay;
  gameplay["step_up"] = cfg.StepUpEnabled;
  gameplay["foliage_climb"] = cfg.FoliageClimbEnabled;
  gameplay["entity_collision"] = cfg.EntityCollisionEnabled;
  gameplay["ride_carry_yaw"] = cfg.RideCarryYawEnabled;
  gameplay["activity_tick_hz"] = cfg.ActivityTickHz;
  gameplay["creature_scheduler"] = cfg.CreatureSchedulerEnabled;
  gameplay["creature_habitat_survival"] = cfg.CreatureHabitatSurvivalEnabled;
  gameplay["creature_groups"] = cfg.CreatureGroupsEnabled;
  gameplay["creature_ecology"] = cfg.CreatureEcologyEnabled;
  gameplay["creature_bonds"] = cfg.CreatureBondsEnabled;
  gameplay["creature_movement_diag"] = cfg.CreatureMovementDiagEnabled;
  gameplay["bot_world_edits"] = BotWorldEditPolicyToString(cfg.BotWorldEdits);
  return gameplay;
}

json SerializePhysicsSection(const EngineConfigData &cfg)
{
  json physics;
  physics["profile"] = ToString(cfg.ActivePhysicsProfile);
  physics["enable_falling"] = cfg.PhysicsFlags.EnableFalling;
  physics["enable_fluids"] = cfg.PhysicsFlags.EnableFluids;
  physics["enable_block_events"] = cfg.PhysicsFlags.EnableBlockEvents;
  physics["enable_collision_broadphase"] =
      cfg.PhysicsFlags.EnableCollisionBroadphase;
  physics["enable_collision_readiness_gate"] =
      cfg.PhysicsFlags.EnableCollisionReadinessGate;
  physics["falling_shadow_mode"] = cfg.PhysicsFlags.FallingShadowMode;
  physics["liquid_shadow_mode"] = cfg.PhysicsFlags.LiquidShadowMode;
  physics["liquid_debug_trace"] = cfg.PhysicsFlags.LiquidDebugTrace;
  physics["enable_collision_dda"] = cfg.PhysicsFlags.EnableCollisionDda;
  physics["block_events_per_tick_max"] =
      cfg.PhysicsBudgetsConfig.BlockEventsPerTickMax;
  physics["block_queue_soft_limit"] =
      cfg.PhysicsBudgetsConfig.BlockQueueSoftLimit;
  physics["block_queue_hard_limit"] =
      cfg.PhysicsBudgetsConfig.BlockQueueHardLimit;
  physics["liquid_events_per_tick_max"] =
      cfg.PhysicsBudgetsConfig.LiquidEventsPerTickMax;
  physics["fluid_blocks_per_tick_max"] =
      cfg.PhysicsBudgetsConfig.FluidBlocksPerTickMax;
  physics["liquid_queue_soft_limit"] =
      cfg.PhysicsBudgetsConfig.LiquidQueueSoftLimit;
  physics["liquid_queue_hard_limit"] =
      cfg.PhysicsBudgetsConfig.LiquidQueueHardLimit;
  physics["falling_events_per_tick_max"] =
      cfg.PhysicsBudgetsConfig.FallingEventsPerTickMax;
  physics["collision_safety_radius_chunks"] =
      cfg.PhysicsBudgetsConfig.CollisionSafetyRadiusChunks;
  physics["visual_remesh_per_tick_max"] =
      cfg.PhysicsBudgetsConfig.VisualRemeshPerTickMax;
  physics["collision_rebuild_per_tick_max"] =
      cfg.PhysicsBudgetsConfig.CollisionRebuildPerTickMax;
  physics["visual_remesh_queue_soft_limit"] =
      cfg.PhysicsBudgetsConfig.VisualRemeshQueueSoftLimit;
  physics["visual_remesh_queue_hard_limit"] =
      cfg.PhysicsBudgetsConfig.VisualRemeshQueueHardLimit;
  physics["collision_rebuild_queue_soft_limit"] =
      cfg.PhysicsBudgetsConfig.CollisionRebuildQueueSoftLimit;
  physics["collision_rebuild_queue_hard_limit"] =
      cfg.PhysicsBudgetsConfig.CollisionRebuildQueueHardLimit;
  physics["liquid_update_radius_chunks"] =
      cfg.PhysicsBudgetsConfig.LiquidUpdateRadiusChunks;
  physics["falling_scan_radius_chunks"] =
      cfg.PhysicsBudgetsConfig.FallingScanRadiusChunks;
  return physics;
}

json SerializeRenderSection(const RenderSettings &render)
{
  json renderJson;
  renderJson["performance_preset"] =
      GraphicsQualityProfile::ToConfigString(render.Preset);
  renderJson["lighting_mode"] =
      GraphicsQualityProfile::ToLightingModeString(render.Lighting);
  renderJson["greedy_meshing"] = render.GreedyMeshing;
  renderJson["async_meshing"] = render.AsyncMeshing;
  renderJson["gpu_packed_meshing"] = render.GpuPackedMeshing;
  renderJson["face_quads"] = render.FaceQuads;
  renderJson["frustum_culling"] = render.FrustumCulling;
  renderJson["batch_cache"] = render.BatchCache;
  renderJson["creature_debug_bounds"] = render.CreatureDebugBounds;
  renderJson["creature_debug_labels"] = render.CreatureDebugLabels;
  renderJson["creature_name_labels"] = render.CreatureNameLabels;
  renderJson["creature_local_light"] = render.CreatureLocalLight;
  renderJson["creature_textured_parts"] = render.CreatureTexturedParts;
  renderJson["creature_wireframe_overlay"] = render.CreatureWireframeOverlay;
  renderJson["distance_fog"] = render.DistanceFog;
  renderJson["distance_fog_start_ratio"] = render.DistanceFogStartRatio;
  renderJson["distance_fog_density"] = render.DistanceFogDensity;
  renderJson["distance_fog_horizontal"] = render.DistanceFogHorizontal;
  renderJson["altitude_adaptive_fog"] = render.AltitudeAdaptiveFog;
  renderJson["adaptive_render_distance"] = render.AdaptiveRenderDistance;
  renderJson["altitude_fog_threshold_blocks"] =
      render.AltitudeFogThresholdBlocks;
  renderJson["altitude_fog_penalty_per_16_blocks"] =
      render.AltitudeFogPenaltyPer16Blocks;
  renderJson["gradient_sky"] = render.GradientSky;
  renderJson["horizon_fog_radial"] = render.HorizonFogRadial;
  renderJson["horizon_fog_celestial_tint"] = render.HorizonFogCelestialTint;
  renderJson["distance_fog_end_margin_blocks"] =
      render.DistanceFogEndMarginBlocks;
  renderJson["fog_pull_in_enabled"] = render.FogPullInEnabled;
  renderJson["fog_rd_min"] = render.FogRdMin;
  renderJson["fog_water_unfinished_boost"] = render.FogWaterUnfinishedBoost;
  renderJson["fog_water_start_ratio_cap"] = render.FogWaterStartRatioCap;
  renderJson["altitude_use_terrain_surface"] =
      render.AltitudeUseTerrainSurface;
  renderJson["vsync"] = render.VSync;
  renderJson["msaa_samples"] = render.MsaaSamples;
  renderJson["android_gpu_enabled"] = render.AndroidGpuEnabled;
  return renderJson;
}

json SerializeResourcePacksSection(const ResourcePacksConfig &packs)
{
  json resourcePacks;
  resourcePacks["default_selection_version"] = 2;
  resourcePacks["default_primary"] = packs.DefaultPrimary;
  resourcePacks["default_secondary"] = packs.DefaultSecondary;
  if (!packs.DefaultEnabled.empty())
  {
    resourcePacks["default_enabled"] = packs.DefaultEnabled;
  }
  json placeholder;
  placeholder["tile_size"] = packs.PlaceholderTileSize;
  placeholder["background"] = packs.PlaceholderBackground;
  placeholder["max_entries"] = packs.PlaceholderCacheMaxEntries;
  resourcePacks["placeholder"] = placeholder;
  return resourcePacks;
}

} // namespace

StartupPaths
UConfigStore::ResolveStartupPaths(const std::string &configFileName)
{
  StartupPaths paths;
#ifdef __ANDROID__
  if (auto *platformPaths = IUPlatformPaths::TryGet())
  {
    paths.ExeDir = platformPaths->WritableRoot();
    paths.ConfigFilePath = std::filesystem::path(configFileName);
    paths.WorldPath = platformPaths->ResolveWritable("worlds");
    paths.WorkDir = platformPaths->AssetRoot();
  }
  else
  {
    paths.ExeDir = GetExecutableDirectory();
    paths.ConfigFilePath = std::filesystem::path(configFileName);
    paths.WorldPath = paths.ExeDir / "worlds";
    paths.WorkDir = paths.ExeDir;
  }
  std::error_code pathEc;
  std::filesystem::current_path(paths.WorkDir, pathEc);
  std::filesystem::create_directories(paths.WorldPath);
#else
  paths.ExeDir = GetExecutableDirectory();
  const auto cwd = std::filesystem::current_path();
  std::filesystem::path projectDir = cwd;
  if (auto fromExe = TryFindProjectRoot(paths.ExeDir))
  {
    projectDir = *fromExe;
  }
  else if (auto fromCwd = TryFindProjectRoot(cwd))
  {
    projectDir = *fromCwd;
  }
  else
  {
    projectDir = FindProjectRoot(cwd);
  }
  std::error_code pathEc;
  std::filesystem::current_path(projectDir, pathEc);
  paths.ConfigFilePath = paths.ExeDir / configFileName;
  paths.WorldPath = paths.ExeDir / "worlds";
  paths.WorkDir = projectDir;
#endif
  return paths;
}

AppSettingsSnapshot UConfigStore::ToAppSettingsSnapshot(
    const EngineConfigData &cfg, const ResourcePackSelection &defaultPacks)
{
  AppSettingsSnapshot snapshot;
  snapshot.DefaultUser = cfg.DefaultUserName;
  snapshot.DefaultWorld = cfg.DefaultWorldName;
  snapshot.RenderDistanceChunks = cfg.RenderDistanceChunks;
  snapshot.StreamingEnabled = cfg.StreamingEnabled;
  snapshot.StepUpEnabled = cfg.StepUpEnabled;
  snapshot.FoliageClimbEnabled = cfg.FoliageClimbEnabled;
  snapshot.EntityCollisionEnabled = cfg.EntityCollisionEnabled;
  snapshot.RideCarryYawEnabled = cfg.RideCarryYawEnabled;
  snapshot.ActivityTickHz = cfg.ActivityTickHz;
  snapshot.BotWorldEdits = BotWorldEditPolicyToString(cfg.BotWorldEdits);
  snapshot.Render = cfg.Render;
  snapshot.Ui = cfg.Ui;
  snapshot.Audio = cfg.Audio;
  snapshot.DefaultResourcePacks = defaultPacks;
  snapshot.DefaultResourcePacksEnabled =
      snapshot.DefaultResourcePacks.AllIds();
  return snapshot;
}

void UConfigStore::ApplyAppSettingsSnapshot(EngineConfigData &cfg,
                                            const AppSettingsSnapshot &settings)
{
  cfg.DefaultUserName = settings.DefaultUser;
  cfg.DefaultWorldName = settings.DefaultWorld;
  cfg.RenderDistanceChunks = settings.RenderDistanceChunks;
  cfg.StreamingEnabled = settings.StreamingEnabled;
  cfg.StepUpEnabled = settings.StepUpEnabled;
  cfg.FoliageClimbEnabled = settings.FoliageClimbEnabled;
  cfg.EntityCollisionEnabled = settings.EntityCollisionEnabled;
  cfg.RideCarryYawEnabled = settings.RideCarryYawEnabled;
  cfg.ActivityTickHz = settings.ActivityTickHz;
  cfg.BotWorldEdits = ParseBotWorldEditPolicy(settings.BotWorldEdits);
  cfg.Render = settings.Render;
  cfg.Ui = settings.Ui;
  ApplyPlayerControlsFromUi(cfg.Ui);
  cfg.Audio = ClampAudioSettings(settings.Audio);
}

void UConfigStore::ApplyDefaults(EngineConfigData &out)
{
  out.DefaultWorldName.clear();
  out.DefaultUserName = "Username";
  out.WorldSeed = 12345u;
  out.TerrainType = "heightmap";
  out.ProceduralTemplate = ProceduralSettings{};
  out.ProceduralTemplate.Seed = out.WorldSeed;
  ResetToGeneratorDefaults(out.ProceduralTemplate);
  out.RenderDistanceChunks = 4;
  out.StreamingEnabled = true;
  out.ChunkStorageFormat = "binary";
  out.DefaultTimeOfDay = 0.08f;
  out.DefaultDayLengthMinutes = 20.0f;
  out.DefaultWeather = "clear";
  out.DefaultLightingMinAmbient = 0.12f;
  out.DefaultEnvironmentConfig = EnvironmentConfig{};
  out.DefaultEnvironmentConfig.Validate();
  out.Render = RenderSettings::Default();
  out.ResourcePacks = ResourcePacksConfig{};
  ApplyStandardPhysicsDefaults(out.ActivePhysicsProfile, out.PhysicsFlags);
  const ResourcePackSelection defaults = DefaultResourcePackSelection();
  out.ResourcePacks.DefaultPrimary = defaults.Primary;
  out.ResourcePacks.DefaultSecondary = defaults.Secondary;
  out.ResourcePacks.DefaultEnabled = defaults.AllIds();
}

void UConfigStore::ParseGameplaySection(const json &gameplay,
                                        EngineConfigData &out)
{
  out.StepUpEnabled = gameplay.value("step_up", true);
  out.FoliageClimbEnabled = gameplay.value("foliage_climb", true);
  out.EntityCollisionEnabled = gameplay.value("entity_collision", true);
  out.RideCarryYawEnabled = gameplay.value("ride_carry_yaw", false);
  out.ActivityTickHz = gameplay.value("activity_tick_hz", 20.0f);
  out.CreatureSchedulerEnabled = gameplay.value("creature_scheduler", true);
  out.CreatureHabitatSurvivalEnabled =
      gameplay.value("creature_habitat_survival", true);
  out.CreatureGroupsEnabled = gameplay.value("creature_groups", true);
  out.CreatureEcologyEnabled = gameplay.value("creature_ecology", true);
  out.CreatureBondsEnabled = gameplay.value("creature_bonds", true);
  out.CreatureMovementDiagEnabled =
      gameplay.value("creature_movement_diag", false);
  out.BotWorldEdits = ParseBotWorldEditPolicy(
      gameplay.value("bot_world_edits", std::string("role")));
}

void UConfigStore::ParsePhysicsSection(const json &physics,
                                       EngineConfigData &out)
{
  out.ActivePhysicsProfile =
      PhysicsProfileFromString(physics.value("profile", "standard"));
  out.PhysicsFlags.EnableFalling = physics.value("enable_falling", true);
  out.PhysicsFlags.EnableFluids = physics.value("enable_fluids", true);
  out.PhysicsFlags.EnableBlockEvents =
      physics.value("enable_block_events", true);
  out.PhysicsFlags.EnableCollisionBroadphase =
      physics.value("enable_collision_broadphase", true);
  out.PhysicsFlags.EnableCollisionReadinessGate =
      physics.value("enable_collision_readiness_gate", true);
  out.PhysicsFlags.FallingShadowMode =
      physics.value("falling_shadow_mode", true);
  out.PhysicsFlags.LiquidShadowMode =
      physics.value("liquid_shadow_mode", false);
  out.PhysicsFlags.LiquidDebugTrace =
      physics.value("liquid_debug_trace", false);
  out.PhysicsFlags.EnableCollisionDda =
      physics.value("enable_collision_dda", false);
  out.PhysicsBudgetsConfig.BlockEventsPerTickMax =
      physics.value("block_events_per_tick_max", 128);
  out.PhysicsBudgetsConfig.BlockQueueSoftLimit =
      physics.value("block_queue_soft_limit", 2048);
  out.PhysicsBudgetsConfig.BlockQueueHardLimit =
      physics.value("block_queue_hard_limit", 8192);
  out.PhysicsBudgetsConfig.LiquidEventsPerTickMax =
      physics.value("liquid_events_per_tick_max", 128);
  out.PhysicsBudgetsConfig.FluidBlocksPerTickMax =
      physics.value("fluid_blocks_per_tick_max",
                    out.PhysicsBudgetsConfig.LiquidEventsPerTickMax);
  out.PhysicsBudgetsConfig.LiquidQueueSoftLimit =
      physics.value("liquid_queue_soft_limit", 2048);
  out.PhysicsBudgetsConfig.LiquidQueueHardLimit =
      physics.value("liquid_queue_hard_limit", 8192);
  out.PhysicsBudgetsConfig.FallingEventsPerTickMax =
      physics.value("falling_events_per_tick_max", 128);
  out.PhysicsBudgetsConfig.CollisionSafetyRadiusChunks =
      physics.value("collision_safety_radius_chunks", 1);
  out.PhysicsBudgetsConfig.VisualRemeshPerTickMax =
      physics.value("visual_remesh_per_tick_max", 8);
  out.PhysicsBudgetsConfig.CollisionRebuildPerTickMax =
      physics.value("collision_rebuild_per_tick_max", 16);
  out.PhysicsBudgetsConfig.VisualRemeshQueueSoftLimit =
      physics.value("visual_remesh_queue_soft_limit", 512);
  out.PhysicsBudgetsConfig.VisualRemeshQueueHardLimit =
      physics.value("visual_remesh_queue_hard_limit", 4096);
  out.PhysicsBudgetsConfig.CollisionRebuildQueueSoftLimit =
      physics.value("collision_rebuild_queue_soft_limit", 512);
  out.PhysicsBudgetsConfig.CollisionRebuildQueueHardLimit =
      physics.value("collision_rebuild_queue_hard_limit", 4096);
  out.PhysicsBudgetsConfig.LiquidUpdateRadiusChunks =
      physics.value("liquid_update_radius_chunks", 2);
  out.PhysicsBudgetsConfig.FallingScanRadiusChunks =
      physics.value("falling_scan_radius_chunks", 2);
}

void UConfigStore::ParseEnvironmentSection(const json &env,
                                           EngineConfigData &out)
{
  out.DefaultEnvironmentConfig = EnvironmentConfig::FromJson(env);
  out.DefaultTimeOfDay = out.DefaultEnvironmentConfig.TimeOfDay;
  out.DefaultDayLengthMinutes = out.DefaultEnvironmentConfig.DayLengthMinutes;
  out.DefaultLightingMinAmbient = out.DefaultEnvironmentConfig.MinAmbient;
  if (env.contains("weather") && env["weather"].is_string())
  {
    out.DefaultWeather = env["weather"].get<std::string>();
  }
}

void UConfigStore::ParseRenderSection(const json &r, RenderSettings &out)
{
  if (r.contains("performance_preset") && r["performance_preset"].is_string())
  {
    const std::string preset = r["performance_preset"].get<std::string>();
    out = RenderSettings::FromPreset(
        GraphicsQualityProfile::ParseConfigString(preset));
  }
  else
  {
    out = RenderSettings::Default();
  }
  out.GreedyMeshing = r.value("greedy_meshing", out.GreedyMeshing);
  out.AsyncMeshing = r.value("async_meshing", out.AsyncMeshing);
  if (r.contains("lighting_mode") && r["lighting_mode"].is_string())
  {
    out.Lighting = GraphicsQualityProfile::ParseLightingModeString(
        r["lighting_mode"].get<std::string>());
    out.LightingModeExplicit = true;
  }
  else
  {
    out.Lighting =
        GraphicsQualityProfile::FromPreset(out.Preset).GetLightingMode();
    out.LightingModeExplicit = false;
  }
  out.GpuPackedMeshing = r.value("gpu_packed_meshing", out.GpuPackedMeshing);
  out.FaceQuads = r.value("face_quads", out.FaceQuads);
  out.FrustumCulling = r.value("frustum_culling", out.FrustumCulling);
  out.BatchCache = r.value("batch_cache", out.BatchCache);
  out.CreatureDebugBounds =
      r.value("creature_debug_bounds", out.CreatureDebugBounds);
  out.CreatureDebugLabels =
      r.value("creature_debug_labels", out.CreatureDebugLabels);
  out.CreatureNameLabels =
      r.value("creature_name_labels", out.CreatureNameLabels);
  out.CreatureLocalLight =
      r.value("creature_local_light", out.CreatureLocalLight);
  out.CreatureTexturedParts =
      r.value("creature_textured_parts", out.CreatureTexturedParts);
  out.CreatureWireframeOverlay =
      r.value("creature_wireframe_overlay", out.CreatureWireframeOverlay);
  out.DistanceFog = r.value("distance_fog", out.DistanceFog);
  out.DistanceFogStartRatio =
      r.value("distance_fog_start_ratio", out.DistanceFogStartRatio);
  out.DistanceFogDensity =
      r.value("distance_fog_density", out.DistanceFogDensity);
  out.DistanceFogHorizontal =
      r.value("distance_fog_horizontal", out.DistanceFogHorizontal);
  out.AltitudeAdaptiveFog =
      r.value("altitude_adaptive_fog", out.AltitudeAdaptiveFog);
  out.AdaptiveRenderDistance =
      r.value("adaptive_render_distance", out.AdaptiveRenderDistance);
  out.AltitudeFogThresholdBlocks = r.value("altitude_fog_threshold_blocks",
                                           out.AltitudeFogThresholdBlocks);
  out.AltitudeFogPenaltyPer16Blocks = r.value(
      "altitude_fog_penalty_per_16_blocks", out.AltitudeFogPenaltyPer16Blocks);
  out.GradientSky = r.value("gradient_sky", out.GradientSky);
  out.HorizonFogRadial = r.value("horizon_fog_radial", out.HorizonFogRadial);
  out.HorizonFogCelestialTint =
      r.value("horizon_fog_celestial_tint", out.HorizonFogCelestialTint);
  out.DistanceFogEndMarginBlocks =
      r.value("distance_fog_end_margin_blocks", out.DistanceFogEndMarginBlocks);
  out.FogPullInEnabled = r.value("fog_pull_in_enabled", out.FogPullInEnabled);
  out.FogRdMin = std::max(1, r.value("fog_rd_min", out.FogRdMin));
  out.FogWaterUnfinishedBoost =
      r.value("fog_water_unfinished_boost", out.FogWaterUnfinishedBoost);
  out.FogWaterStartRatioCap = std::clamp(
      r.value("fog_water_start_ratio_cap", out.FogWaterStartRatioCap), 0.05f,
      0.9f);
  out.AltitudeUseTerrainSurface = r.value("altitude_use_terrain_surface",
                                          out.AltitudeUseTerrainSurface);
  out.VSync = r.value("vsync", out.VSync);
  out.MsaaSamples = std::clamp(r.value("msaa_samples", out.MsaaSamples), 0, 16);
  out.AndroidGpuEnabled =
      r.value("android_gpu_enabled", out.AndroidGpuEnabled);
  if (out.GreedyMeshing && !out.FaceQuads)
  {
    std::cout << "Render: greedy_meshing enabled — auto-enabling face_quads"
              << std::endl;
    out.FaceQuads = true;
  }
}

void UConfigStore::ParseFromJson(const json &d, EngineConfigData &out,
                                 bool applyGlobalSideEffects)
{
  out.DefaultWorldName = d.value("default_world", "");
  out.DefaultUserName = d.value("default_user", "");
  out.WorldSeed = d.value("world_seed", 12345u);
  out.ProceduralTemplate = ParseProceduralTemplateFromConfig(d);
  out.WorldSeed = out.ProceduralTemplate.Seed;
  out.TerrainType =
      ProceduralGeneratorToString(out.ProceduralTemplate.Generator);
  out.RenderDistanceChunks = d.value("render_distance_chunks", 4);
  out.StreamingEnabled = d.value("streaming_enabled", true);
  if (d.contains("chunk_storage") && d["chunk_storage"].is_string())
  {
    out.ChunkStorageFormat = d["chunk_storage"].get<std::string>();
  }
  else
  {
    out.ChunkStorageFormat = "binary";
  }

  if (d.contains("gameplay") && d["gameplay"].is_object())
  {
    ParseGameplaySection(d["gameplay"], out);
  }
  if (applyGlobalSideEffects)
  {
    UCreatureMovementDiagnostics::SetEnabled(out.CreatureMovementDiagEnabled);
  }

  if (d.contains("physics") && d["physics"].is_object())
  {
    ParsePhysicsSection(d["physics"], out);
  }
  else
  {
    ApplyStandardPhysicsDefaults(out.ActivePhysicsProfile, out.PhysicsFlags);
  }

  if (d.contains("environment") && d["environment"].is_object())
  {
    ParseEnvironmentSection(d["environment"], out);
  }

  if (d.contains("render") && d["render"].is_object())
  {
    ParseRenderSection(d["render"], out.Render);
  }
  else
  {
    out.Render = RenderSettings::Default();
  }

  if (d.contains("ui") && d["ui"].is_object())
  {
    ReadLegacyUiSettings(d["ui"], out.Ui);
  }
  if (applyGlobalSideEffects)
  {
    ApplyPlayerControlsFromUi(out.Ui);
  }

  if (d.contains("audio") && d["audio"].is_object())
  {
    ReadAudioSettings(d["audio"], out.Audio);
  }
  out.ResourcePacks = UResourcePackResolver::ParseFromJson(d);

  if (applyGlobalSideEffects)
  {
    const json *physicsTuning =
        (d.contains("physics") && d["physics"].is_object()) ? &d["physics"]
                                                            : nullptr;
    const json *renderTuning =
        (d.contains("render") && d["render"].is_object()) ? &d["render"]
                                                          : nullptr;
    const json *proceduralTuning =
        (d.contains("procedural") && d["procedural"].is_object())
            ? &d["procedural"]
            : nullptr;
    const json *memoryTuning =
        (d.contains("memory") && d["memory"].is_object()) ? &d["memory"]
                                                          : nullptr;
    ApplyRuntimeTuningFromConfig(physicsTuning, renderTuning, proceduralTuning,
                                 memoryTuning);
  }
}

json UConfigStore::SerializeToJson(const EngineConfigData &cfg)
{
  json systemData;
  systemData["default_world"] = cfg.DefaultWorldName;
  systemData["default_user"] = cfg.DefaultUserName;
  systemData["world_seed"] = cfg.WorldSeed;
  WriteProceduralTemplateConfig(systemData, cfg.ProceduralTemplate);
  systemData["render_distance_chunks"] = cfg.RenderDistanceChunks;
  systemData["streaming_enabled"] = cfg.StreamingEnabled;
  systemData["chunk_storage"] = cfg.ChunkStorageFormat;
  systemData["gameplay"] = SerializeGameplaySection(cfg);
  systemData["physics"] = SerializePhysicsSection(cfg);
  systemData["render"] = SerializeRenderSection(cfg.Render);
  systemData["environment"] = cfg.DefaultEnvironmentConfig.ToJson();
  WriteUiSettings(systemData, cfg.Ui);
  json audioJson;
  WriteAudioSettings(audioJson, cfg.Audio);
  systemData["audio"] = std::move(audioJson);
  systemData["resource_packs"] =
      SerializeResourcePacksSection(cfg.ResourcePacks);
  return systemData;
}

bool UConfigStore::LoadFromFile(const std::filesystem::path &path,
                                EngineConfigData &out, bool *outFileFound,
                                bool applyGlobalSideEffects,
                                std::string *outError)
{
  std::ifstream file(path);
  if (!file.is_open())
  {
    if (outFileFound)
    {
      *outFileFound = false;
    }
    ApplyDefaults(out);
    return true;
  }
  if (outFileFound)
  {
    *outFileFound = true;
  }
  std::stringstream buffer;
  buffer << file.rdbuf();
  file.close();
  try
  {
    const json parsed = json::parse(buffer.str());
    ParseFromJson(parsed, out, applyGlobalSideEffects);
    return true;
  }
  catch (const std::exception &e)
  {
    if (outError)
    {
      *outError = e.what();
    }
    return false;
  }
}

bool UConfigStore::SaveToFileAtomically(const std::filesystem::path &path,
                                        const EngineConfigData &cfg,
                                        std::string *outError)
{
  const json systemData = SerializeToJson(cfg);
  const std::string payload = systemData.dump(4);
  const std::error_code ec = WriteWorldFileAtomically(
      path, [&](std::ostream &output) { output << payload; },
      WorldFileDurability::Flushed);
  if (ec)
  {
    if (outError)
    {
      *outError = ec.message();
    }
    return false;
  }
  return true;
}

} // namespace cutum
