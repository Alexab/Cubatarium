#ifndef WORLDLIFECYCLEFACADE_H
#define WORLDLIFECYCLEFACADE_H

#include "App/CreateWorldCli.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "World/View/WorldViewSettings.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cutum
{

class UCreatureTextureStorage;
class UGeometryEngine;
struct WorldLifecycleDeps;

/// World create/load/save/list/location operations (extracted from UCore).
class UWorldLifecycleFacade
{
public:
  const std::vector<std::string> &GetWorldList() const { return WorldList; }
  const std::vector<std::string> &GetPendingNewWorldResourcePacks() const
  {
    return PendingNewWorldResourcePacks;
  }
  const ResourcePackSelection &GetPendingNewWorldPackSelection() const
  {
    return PendingNewWorldPackSelection;
  }

  void ClearPendingNewWorldSettings() { PendingNewWorldSettings.reset(); }
  void PrepareStartupCreationSelection(const ResourcePackSelection &selection)
  {
    PendingNewWorldSettings.reset();
    PendingNewWorldPackSelection = selection;
  }

  std::filesystem::path WorldFolderPath(const WorldLifecycleDeps &deps,
                                        const std::string &worldName) const;
  bool IsWorldFolderAvailable(const WorldLifecycleDeps &deps,
                              const std::string &worldName) const;
  void WriteRelocatedWorldLocation(
      const WorldLifecycleDeps &deps, const std::filesystem::path &source,
      const std::filesystem::path &destination) const;
  bool ShouldCreateWorldOnStartup(const WorldLifecycleDeps &deps) const;

  void CreateNewWorldFromTemplate(const WorldLifecycleDeps &deps);
  void PrepareStartupWorldCreation(const WorldLifecycleDeps &deps);
  void ApplyDefaultEnvironmentToWorld(const WorldLifecycleDeps &deps) const;
  void ApplyLoadedConfigToWorld(
      const WorldLifecycleDeps &deps, UGeometryEngine *geometryEngine,
      const std::shared_ptr<UCreatureTextureStorage> &creatureTextures) const;
  void ApplyRuntimeStreamingToWorld(const WorldLifecycleDeps &deps) const;

  WorldViewSettings GetCurrentWorldViewSettings(
      const WorldLifecycleDeps &deps) const;
  bool ApplyViewSettingsInMemory(const WorldLifecycleDeps &deps,
                                 const WorldViewSettings &view) const;
  bool PersistWorldMetadata(const WorldLifecycleDeps &deps) const;

  void CreateWorld(const WorldLifecycleDeps &deps,
                   const std::string &terrain_type = "");
  void CreateWorldFromProceduralConfig(const WorldLifecycleDeps &deps);
  void CreateNewWorldWithCurrentSettings(const WorldLifecycleDeps &deps);

  void LoadWorld(const WorldLifecycleDeps &deps, const std::string &world_name);
  void LoadLastWorld(const WorldLifecycleDeps &deps);
  void LoadWorldByName(const WorldLifecycleDeps &deps,
                       const std::string &world_name);

  void PrepareLoadWorld(const WorldLifecycleDeps &deps,
                        const std::string &world_name);
  void FinalizeLoadedWorld(const WorldLifecycleDeps &deps);
  void FinalizeEnterGameSession(const WorldLifecycleDeps &deps);

  void EnterGameWorld(const WorldLifecycleDeps &deps);

  void PrepareEnterGameWorldList(const WorldLifecycleDeps &deps);
  void LoadWorldList(const WorldLifecycleDeps &deps,
                     const std::string &world_path);
  void RefreshWorldList(const WorldLifecycleDeps &deps);

  void SaveWorld(const WorldLifecycleDeps &deps, const std::string &world_name);

  void CreateNewWorldWithSettings(
      const WorldLifecycleDeps &deps, const ProceduralSettings &settings,
      const std::vector<std::string> &resourcePacks);
  void CreateNewWorldWithSettings(const WorldLifecycleDeps &deps,
                                  const ProceduralSettings &settings,
                                  const ResourcePackSelection &selection);
  bool CreateWorldHeadless(const WorldLifecycleDeps &deps,
                           const CreateWorldCliArgs &args,
                           CreateWorldReport &report);

  std::string AllocateNextWorldName(const WorldLifecycleDeps &deps) const;

  std::string SetupNewWorldForCreation(const WorldLifecycleDeps &deps);
  void ApplyNewWorldCreationRequest(
      const WorldLifecycleDeps &deps, const ProceduralSettings &settings,
      const ResourcePackSelection &selection,
      const WorldViewSettings &view = {},
      WorldGameMode gameMode = WorldGameMode::Creative,
      WorldDifficulty difficulty = WorldDifficulty::Normal,
      bool allowCheats = true);
  void RefreshWorldListAfterSave(const WorldLifecycleDeps &deps);

private:
  std::vector<std::string> WorldList;
  std::vector<std::string> PendingNewWorldResourcePacks;
  ResourcePackSelection PendingNewWorldPackSelection;
  std::optional<ProceduralSettings> PendingNewWorldSettings;
  WorldViewSettings PendingNewWorldViewSettings;
  WorldGameMode PendingNewWorldGameMode{WorldGameMode::Creative};
  WorldDifficulty PendingNewWorldDifficulty{WorldDifficulty::Normal};
  bool PendingNewWorldAllowCheats{true};

  /// UX U4: directory scan cache - the worlds dir (hundreds of folders)
  /// was iterated on every menu open; reuse the list within the TTL.
  std::chrono::steady_clock::time_point WorldListScannedAt{};
  std::chrono::milliseconds WorldListTtl{std::chrono::seconds(10)};
  std::string WorldListCachedForPath;
};

} // namespace cutum

#endif
