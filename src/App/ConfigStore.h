#ifndef CONFIG_STORE_H
#define CONFIG_STORE_H

#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/UiSettings.h"
#include "Core/Settings/AudioSettings.h"
#include "Core/Settings/RenderSettings.h"
#include "Creatures/Core/CreatureCapabilities.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "World/Environment/EnvironmentConfig.h"
#include "World/Physics/PhysicsProfile.h"
#include "WorldGen/Core/ProceduralSettings.h"

#include <cstdint>
#include <filesystem>
#include <nlohmann/json_fwd.hpp>
#include <string>

namespace cutum
{

struct EngineConfigData
{
  std::string DefaultWorldName;
  std::string DefaultUserName{"Username"};

  uint32_t WorldSeed{12345};
  std::string TerrainType{"heightmap"};
  ProceduralSettings ProceduralTemplate;
  int RenderDistanceChunks{4};
  bool StreamingEnabled{true};
  std::string ChunkStorageFormat{"binary"};

  bool StepUpEnabled{true};
  bool FoliageClimbEnabled{true};
  bool EntityCollisionEnabled{true};
  bool RideCarryYawEnabled{false};
  float ActivityTickHz{20.0f};
  bool CreatureSchedulerEnabled{true};
  bool CreatureHabitatSurvivalEnabled{true};
  bool CreatureGroupsEnabled{true};
  bool CreatureEcologyEnabled{true};
  bool CreatureBondsEnabled{true};
  bool CreatureMovementDiagEnabled{false};
  BotWorldEditPolicy BotWorldEdits{BotWorldEditPolicy::Role};

  float DefaultTimeOfDay{0.08f};
  float DefaultDayLengthMinutes{20.0f};
  std::string DefaultWeather{"clear"};
  float DefaultLightingMinAmbient{0.12f};
  EnvironmentConfig DefaultEnvironmentConfig{};

  PhysicsProfile ActivePhysicsProfile{PhysicsProfile::Standard};
  PhysicsFeatureFlags PhysicsFlags;
  PhysicsBudgets PhysicsBudgetsConfig = MakeGamePhysicsBudgets();

  RenderSettings Render;
  UiSettings Ui;
  AudioSettings Audio;
  ResourcePacksConfig ResourcePacks;
};

struct StartupPaths
{
  std::filesystem::path WorkDir;
  std::filesystem::path ExeDir;
  std::filesystem::path WorldPath;
  std::filesystem::path ConfigFilePath;
};

class UConfigStore
{
public:
  static StartupPaths ResolveStartupPaths(const std::string &configFileName);
  static AppSettingsSnapshot
  ToAppSettingsSnapshot(const EngineConfigData &cfg,
                        const ResourcePackSelection &defaultPacks);
  static void ApplyAppSettingsSnapshot(EngineConfigData &cfg,
                                       const AppSettingsSnapshot &settings);
  static void ApplyDefaults(EngineConfigData &out);
  static void ParseGameplaySection(const nlohmann::json &gameplay,
                                   EngineConfigData &out);
  static void ParsePhysicsSection(const nlohmann::json &physics,
                                  EngineConfigData &out);
  static void ParseEnvironmentSection(const nlohmann::json &env,
                                      EngineConfigData &out);
  static void ParseRenderSection(const nlohmann::json &render,
                                 RenderSettings &out);
  static void ParseFromJson(const nlohmann::json &root, EngineConfigData &out,
                            bool applyGlobalSideEffects = true);

  static nlohmann::json SerializeToJson(const EngineConfigData &cfg);

  static bool LoadFromFile(const std::filesystem::path &path,
                           EngineConfigData &out, bool *outFileFound = nullptr,
                           bool applyGlobalSideEffects = true,
                           std::string *outError = nullptr);
  static bool SaveToFileAtomically(const std::filesystem::path &path,
                                   const EngineConfigData &cfg,
                                   std::string *outError = nullptr);
};

} // namespace cutum

#endif // CONFIG_STORE_H
