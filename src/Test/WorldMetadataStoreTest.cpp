#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Player/User.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Environment/EnvironmentConfig.h"
#include "World/IO/BlockIdTable.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Persistence/ColumnLightFlagStore.h"
#include "World/Persistence/WorldMetadataStore.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/View/WorldViewSettings.h"
#include "WorldGen/Core/ProceduralSettings.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>

namespace cutum_test
{

namespace
{

namespace fs = std::filesystem;
using cutum::BlockDefinition;
using cutum::BlockId;
using cutum::BlockIdTable;
using cutum::BlockPhysicsProfile;
using cutum::ProceduralSettings;
using cutum::UBlockDefinitionStorage;
using cutum::UColumnLightFlagStore;
using cutum::UWorld;
using cutum::WorldDifficulty;
using cutum::WorldGameMode;
using cutum::WorldViewSettings;

struct TempDir
{
  fs::path Path;
  explicit TempDir(const char *tag)
  {
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    Path = fs::temp_directory_path() /
           ("cubatarium_" + std::string(tag) + "_" + std::to_string(stamp));
    fs::create_directories(Path);
  }
  ~TempDir()
  {
    std::error_code ec;
    fs::remove_all(Path, ec);
  }
};

std::shared_ptr<UBlockDefinitionStorage> MakeTestDefs(BlockId stone_id,
                                                      BlockId dirt_id)
{
  auto defs = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone;
  stone.Id = stone_id;
  stone.Name = "stone";
  stone.Physics = BlockPhysicsProfile::Solid();
  BlockDefinition dirt;
  dirt.Id = dirt_id;
  dirt.Name = "dirt";
  dirt.Physics = BlockPhysicsProfile::Solid();
  defs->ReplaceAll({{stone_id, stone}, {dirt_id, dirt}},
                   {{"stone", stone_id}, {"dirt", dirt_id}});
  return defs;
}

std::shared_ptr<cutum::UTextureCubeStorage> MakeTestTextureCube()
{
  auto base = std::make_shared<cutum::UTextureBaseStorage>();
  return std::make_shared<cutum::UTextureCubeStorage>(std::move(base));
}

void AttachMinimalWorldContext(UWorld &world,
                               std::shared_ptr<UBlockDefinitionStorage> defs)
{
  world.SetBlockDefinitionStorage(std::move(defs));
  world.GetBlockRegistry().Reload();
  ProceduralSettings settings = world.GetProceduralSettings();
  settings.MinHeight = 0;
  settings.MaxHeight = 127;
  world.SetProceduralSettings(settings, false);
  world.GetBlockWorld().SetVerticalProfile({0, 127});
}

} // namespace

int RunWorldMetadataStoreTests()
{
  int failures = 0;
  const auto check = [&](bool cond, const char *msg)
  {
    if (!cond)
    {
      std::cerr << "FAIL [world_metadata_store]: " << msg << "\n";
      ++failures;
    }
  };

  // 1. world_data.json round-trip + deferred TickWorldMetadataSave + Suspend
  {
    TempDir dir("t21a_world_data");
    const std::string folder = dir.Path.string();
    auto defs = MakeTestDefs(8, 9);

    UWorld writer(MakeTestTextureCube(), nullptr);
    AttachMinimalWorldContext(writer, defs);
    writer.SetWorldFolderPath(folder);
    writer.SetWorldName("Phase5TestWorld");
    writer.SetSpawnPoint(glm::vec3(12.5f, 70.0f, -34.25f));
    ProceduralSettings proc = writer.GetProceduralSettings();
    proc.Seed = 424242u;
    writer.SetProceduralSettings(proc, false);
    writer.SetResourcePackSelection({"base_pack", "custom_pack"},
                                    {"overlay_pack"}, "base_pack");
    writer.SetCatalogFingerprint("fp-abc-123");
    writer.SetGameMode(WorldGameMode::Survival);
    writer.SetDifficulty(WorldDifficulty::Hardcore);
    writer.SetHardcoreDead(true);
    writer.SetPlayerDead(true);
    WorldViewSettings view;
    view.OrthoSize = 32.0f;
    view.ShowFpWield = false;
    writer.SetViewSettings(view);
    writer.SetTimeFrozen(true);
    writer.SetLightingDebugEnabled(true);
    writer.GetAtmosphere().GetStateMutable().StarVisibilityOverride = 0.75f;
    writer.GetAtmosphere().GetStateMutable().CloudCoverageOverride = 0.4f;

    const std::string data_file = folder + "/world_data.json";
    writer.GetPersistenceService()->SaveWorldData(writer, data_file);
    check(fs::exists(data_file), "SaveWorldData writes world_data.json");

    UWorld reader(MakeTestTextureCube(), nullptr);
    AttachMinimalWorldContext(reader, defs);
    reader.SetWorldFolderPath(folder);
    reader.GetPersistenceService()->LoadWorldData(reader, data_file);

    check(reader.GetWorldName() == "Phase5TestWorld", "WorldName round-trip");
    const glm::vec3 sp = reader.GetSpawnPoint();
    check(std::fabs(sp.x - 12.5f) < 1e-4f && std::fabs(sp.y - 70.0f) < 1e-4f &&
              std::fabs(sp.z + 34.25f) < 1e-4f,
          "SpawnPoint round-trip");
    check(reader.GetWorldSeed() == 424242u, "WorldSeed round-trip");
    check(reader.GetResourcePacksPrimary().size() == 2 &&
              reader.GetResourcePacksPrimary()[0] == "base_pack" &&
              reader.GetResourcePacksSecondary().size() == 1 &&
              reader.GetResourcePacksSecondary()[0] == "overlay_pack" &&
              reader.GetWorldgenOwnerPackId() == "base_pack",
          "ResourcePacks lists round-trip");
    check(reader.GetCatalogFingerprint() == "fp-abc-123",
          "CatalogFingerprint round-trip");
    check(reader.GetGameMode() == WorldGameMode::Survival,
          "GameMode round-trip");
    check(reader.GetDifficulty() == WorldDifficulty::Hardcore,
          "Difficulty round-trip");
    check(reader.IsHardcoreDead() && reader.IsPlayerDead(),
          "Hardcore death state round-trip");
    check(std::fabs(reader.GetViewSettings().OrthoSize - 32.0f) < 1e-3f &&
              !reader.GetViewSettings().ShowFpWield,
          "ViewSettings round-trip");
    check(reader.GetEnvironmentState().TimeFrozen, "TimeFrozen round-trip");
    check(reader.GetLightingSettings().DebugEnabled,
          "Lighting debug flag round-trip");
    check(std::fabs(reader.GetAtmosphere().GetState().StarVisibilityOverride -
                    0.75f) < 1e-3f &&
              std::fabs(reader.GetAtmosphere().GetState().CloudCoverageOverride -
                        0.4f) < 1e-3f,
          "Atmosphere overrides round-trip");

    // Deferred metadata save tick + suspend
    fs::remove(data_file);
    writer.GetPersistenceService()->RequestWorldMetadataSave();
    const auto now = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    const auto ec =
        writer.GetPersistenceService()->TickWorldMetadataSave(writer, now);
    check(!ec && fs::exists(data_file),
          "TickWorldMetadataSave persists requested world_data.json");

    fs::remove(data_file);
    writer.GetPersistenceService()->SuspendWorldMetadataSave();
    const auto ec_suspended =
        writer.GetPersistenceService()->TickWorldMetadataSave(
            writer, now + std::chrono::seconds(30));
    check(!ec_suspended && !fs::exists(data_file),
          "SuspendWorldMetadataSave prevents deferred write");
  }

  // 2. users.json round-trip
  {
    TempDir dir("t21a_users");
    const std::string folder = dir.Path.string();
    auto defs = MakeTestDefs(8, 9);

    UWorld writer(MakeTestTextureCube(), nullptr);
    AttachMinimalWorldContext(writer, defs);
    writer.SetWorldFolderPath(folder);
    writer.AddUser("alice", 0);
    auto alice = writer.GetUser("alice");
    check(alice != nullptr, "AddUser creates alice");
    if (alice)
    {
      alice->SetPosition(glm::vec3(3.0f, 65.0f, -7.0f));
      alice->SetCameraOrientation(45.0f, -12.5f);
      alice->SetSelectedSkinId("explorer_skin");
    }
    const std::string users_file = folder + "/users.json";
    writer.GetPersistenceService()->SaveUsers(writer, users_file);
    check(fs::exists(users_file), "SaveUsers creates users.json");

    UWorld reader(MakeTestTextureCube(), nullptr);
    AttachMinimalWorldContext(reader, defs);
    reader.SetWorldFolderPath(folder);
    reader.GetPersistenceService()->LoadUsers(reader, users_file);
    auto loaded = reader.GetUser("alice");
    check(loaded != nullptr, "LoadUsers restores alice");
    if (loaded)
    {
      check(std::fabs(loaded->GetCameraYaw() - 45.0f) < 1e-3f &&
                std::fabs(loaded->GetCameraPitch() + 12.5f) < 1e-3f,
            "LoadUsers restores camera yaw/pitch");
      check(loaded->GetSelectedSkinId() == "explorer_skin",
            "LoadUsers restores SelectedSkinId");
    }
  }

  // 3. BlockIdTable apply / save / remap / reset
  {
    TempDir dir("t21a_block_ids");
    const std::string folder = dir.Path.string();
    auto defs_initial = MakeTestDefs(8, 9);

    UWorld writer(MakeTestTextureCube(), nullptr);
    AttachMinimalWorldContext(writer, defs_initial);
    writer.SetWorldFolderPath(folder);
    writer.GetPersistenceService()->PrepareBlockIdTableForSave(writer, folder);
    check(fs::exists(dir.Path / BlockIdTable::kFileName),
          "PrepareBlockIdTableForSave writes block_ids.json");
    check(!writer.GetChunkStorage().GetSettings().blockIdRemap,
          "matching runtime catalog installs no remap");

    auto defs_swapped = MakeTestDefs(12, 13);
    UWorld reader(MakeTestTextureCube(), nullptr);
    AttachMinimalWorldContext(reader, defs_swapped);
    reader.SetWorldFolderPath(folder);
    reader.GetPersistenceService()->ApplyBlockIdTable(reader);
    const auto remap = reader.GetChunkStorage().GetSettings().blockIdRemap;
    check(remap != nullptr, "swapped catalog installs blockIdRemap");
    if (remap)
    {
      check(remap->ToRuntime(8) == 12 && remap->ToRuntime(9) == 13,
            "ToRuntime maps saved disk IDs to new runtime IDs");
      check(remap->ToDisk(12) == 8 && remap->ToDisk(13) == 9,
            "ToDisk maps runtime IDs back to saved disk IDs");
    }
    reader.GetPersistenceService()->ResetBlockIdTable();
    check(!reader.GetChunkStorage().GetSettings().blockIdRemap,
          "ResetBlockIdTable clears active remap");
  }

  // 4. UColumnLightFlagStore: signature, session write/ack, reload, async save
  {
    TempDir dir("t21a_light_flags");
    const std::string folder = dir.Path.string();
    auto defs = MakeTestDefs(8, 9);

    UWorld world(MakeTestTextureCube(), nullptr);
    AttachMinimalWorldContext(world, defs);
    world.SetWorldFolderPath(folder);

    UColumnLightFlagStore store;
    check(store.EnsureLightCacheSignatureCurrent(&world),
          "EnsureLightCacheSignatureCurrent succeeds with valid catalog");
    const std::string sig = store.GetSignature();
    check(!sig.empty(), "light signature is non-empty");

    const glm::ivec2 col_a(2, -3);
    const glm::ivec2 col_b(-5, 7);
    store.GetCompleteColumnsMutable().insert(col_a);
    store.GetCompleteColumnsMutable().insert(col_b);
    const uint64_t rev = store.MarkDirtyForProbe();
    check(store.IsDirty() && store.GetRevision() == rev,
          "MarkDirtyForProbe advances revision and sets dirty");

    const uint64_t written_rev = store.WriteSessionLightFlags(&world, folder);
    check(written_rev == rev && store.SessionLightFlagsCurrent(written_rev),
          "WriteSessionLightFlags returns current revision");
    store.AcknowledgeSessionLightFlags(written_rev);
    check(!store.IsDirty(), "AcknowledgeSessionLightFlags clears dirty");

    UColumnLightFlagStore reloaded;
    reloaded.LoadColumnLightFlags(&world, folder);
    check(reloaded.IsLoaded() && reloaded.GetSignature() == sig &&
              reloaded.GetCompleteColumns().size() == 2 &&
              reloaded.GetCompleteColumns().count(col_a) == 1 &&
              reloaded.GetCompleteColumns().count(col_b) == 1,
          "LoadColumnLightFlags restores saved columns and matching signature");

    reloaded.ClearColumnLightComplete(col_b, "unit_test_clear");
    check(reloaded.IsDirty() && reloaded.GetCompleteColumns().size() == 1,
          "ClearColumnLightComplete removes column and marks dirty");

    cutum::UAsyncChunkIO async_io;
    reloaded.SaveColumnLightFlagsIfDirty(&world, folder, &async_io);
    check(reloaded.IsSaveInFlight(), "SaveColumnLightFlagsIfDirty queues save");
    check(async_io.WaitForColumnLightFlagsSaveIdleFor(std::chrono::seconds(5)),
          "async flag save completes within timeout");
    std::size_t result_count = 0;
    reloaded.ProcessColumnLightFlagSaveResults(folder, &async_io, nullptr,
                                               nullptr, &result_count);
    check(result_count == 1 && !reloaded.IsSaveInFlight() && !reloaded.IsDirty(),
          "ProcessColumnLightFlagSaveResults acknowledges save and clears dirty");

    {
      std::ofstream corrupt(dir.Path / "column_light.json",
                            std::ios::binary | std::ios::trunc);
      corrupt << "{not valid json";
    }
    reloaded.LoadColumnLightFlags(&world, folder);
    check(reloaded.GetCompleteColumns().empty() &&
              reloaded.GetSignature().empty(),
          "corrupt column_light.json is rejected cleanly");
  }

  return failures;
}

} // namespace cutum_test
