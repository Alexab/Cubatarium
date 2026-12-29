#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Math/GridMath.h"
#include "World/Persistence/WorldPersistence.h"
#include "WorldGen/Core/ProceduralSettings.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace cutum_test
{

namespace
{

namespace fs = std::filesystem;
using cutum::BlockDefinition;
using cutum::BlockPhysicsProfile;
using cutum::ProceduralSettings;
using cutum::TerrainColumnRead;
using cutum::UBlockDefinitionStorage;
using cutum::UWorld;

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

std::shared_ptr<UBlockDefinitionStorage> MakeTestDefs()
{
  auto defs = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone;
  stone.Id = 8;
  stone.Name = "stone";
  stone.Physics = BlockPhysicsProfile::Solid();
  BlockDefinition plank;
  plank.Id = 9;
  plank.Name = "plank";
  plank.Physics = BlockPhysicsProfile::Solid();
  defs->ReplaceAll({{8, stone}, {9, plank}}, {{"stone", 8}, {"plank", 9}});
  return defs;
}

std::shared_ptr<cutum::UTextureCubeStorage> MakeTestTextureCube()
{
  auto base = std::make_shared<cutum::UTextureBaseStorage>();
  return std::make_shared<cutum::UTextureCubeStorage>(std::move(base));
}

void ConfigureWorld(UWorld &world, const std::string &folder,
                    std::shared_ptr<UBlockDefinitionStorage> defs)
{
  world.SetBlockDefinitionStorage(std::move(defs));
  world.GetBlockRegistry().Reload();
  ProceduralSettings settings = world.GetProceduralSettings();
  settings.MinHeight = 0;
  settings.MaxHeight = 63;
  settings.AsyncChunkIo = true;
  world.SetProceduralSettings(settings, false);
  world.GetBlockWorld().SetVerticalProfile({0, 63});
  world.SetWorldFolderPath(folder);
}

void FillColumnFloor(cutum::UBlockWorld &bw, glm::ivec3 ground, int y,
                     cutum::BlockId block_id)
{
  for (int lx = 0; lx < cutum::CHUNK_SIZE; ++lx)
    for (int lz = 0; lz < cutum::CHUNK_SIZE; ++lz)
      bw.SetBlock(glm::ivec3(ground.x * 16 + lx, y, ground.z * 16 + lz),
                  block_id);
}

bool PumpUntilQuiescent(
    UWorld &world,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(5000))
{
  auto *persistence = world.GetPersistenceService();
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline)
  {
    persistence->TickAsyncChunkIo(world, 16, 10.0);
    if (persistence->IsAsyncChunkIoQuiescent())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  persistence->TickAsyncChunkIo(world, 64, 50.0);
  return persistence->IsAsyncChunkIoQuiescent();
}

} // namespace

int RunAsyncTerrainIoSmTests()
{
  int failures = 0;
  const auto check = [&](bool cond, const char *msg)
  {
    if (!cond)
    {
      std::cerr << "FAIL [async_terrain_io_sm]: " << msg << "\n";
      ++failures;
    }
  };

  auto defs = MakeTestDefs();

  // 1. Absent column returns TerrainColumnRead::Absent cleanly.
  {
    TempDir dir("t22a_absent");
    UWorld world(MakeTestTextureCube(), nullptr);
    ConfigureWorld(world, dir.Path.string(), defs);
    check(PumpUntilQuiescent(world), "warmup reaches quiescence");
    const TerrainColumnRead read =
        world.GetPersistenceService()->RequestAsyncTerrainColumnLoad(
            world, glm::ivec3(5, 0, -4), 101);
    check(read == TerrainColumnRead::Absent,
          "unsaved column reports TerrainColumnRead::Absent");
    check(!world.GetPersistenceService()->IsTerrainColumnDiskLoadPending(
              glm::ivec3(5, 0, -4)),
          "absent column leaves no pending disk load");
  }

  // 2. Round-trip async column load with internal known-absent AIR slice.
  {
    TempDir dir("t22a_load_roundtrip");
    const std::string folder = dir.Path.string();
    const glm::ivec3 ground(2, 0, -1);
    int min_cy = 0;

    {
      UWorld writer(MakeTestTextureCube(), nullptr);
      ConfigureWorld(writer, folder, defs);
      min_cy = cutum::FloorDiv(writer.GetProceduralSettings().MinHeight,
                               cutum::CHUNK_SIZE);
      auto &bw = writer.GetBlockWorld();
      FillColumnFloor(bw, ground, min_cy * 16, 8);
      bw.SetBlock(glm::ivec3(ground.x * 16 + 3, min_cy * 16 + 2,
                             ground.z * 16 + 4),
                  8);
      bw.SetBlock(glm::ivec3(ground.x * 16 + 5, (min_cy + 2) * 16 + 2,
                             ground.z * 16 + 6),
                  9);
      const bool saved_bottom = writer.GetChunkStorage().SaveChunk(
          glm::ivec3(ground.x, min_cy, ground.z),
          *bw.GetChunkManager().GetChunk(
              glm::ivec3(ground.x, min_cy, ground.z)),
          folder, writer.GetBlockRegistry());
      const bool saved_top = writer.GetChunkStorage().SaveChunk(
          glm::ivec3(ground.x, min_cy + 2, ground.z),
          *bw.GetChunkManager().GetChunk(
              glm::ivec3(ground.x, min_cy + 2, ground.z)),
          folder, writer.GetBlockRegistry());
      check(saved_bottom && saved_top, "seeded bottom and top slices on disk");
    }

    UWorld reader(MakeTestTextureCube(), nullptr);
    ConfigureWorld(reader, folder, defs);
    check(PumpUntilQuiescent(reader), "reader warmup quiescent");

    auto *persistence = reader.GetPersistenceService();
    const TerrainColumnRead read =
        persistence->RequestAsyncTerrainColumnLoad(reader, ground, 202);
    check(read == TerrainColumnRead::Pending,
          "saved column enters Pending state");
    check(persistence->IsTerrainColumnDiskLoadPending(ground),
          "pending state visible before drain");
    check(PumpUntilQuiescent(reader),
          "async terrain load completes and finalizes within timeout");
    check(!persistence->IsTerrainColumnDiskLoadPending(ground),
          "pending load cleared after finalization");
    check(!reader.GetBlockWorld()
               .GetChunkManager()
               .HasUnresolvedTerrainColumnRead(ground),
          "completed column read is resolved");
    check(reader.GetBlockWorld().GetBlock(glm::ivec3(
              ground.x * 16 + 3, min_cy * 16 + 2, ground.z * 16 + 4)) == 8,
          "bottom slice block restored");
    check(reader.GetBlockWorld().GetBlock(glm::ivec3(
              ground.x * 16 + 5, (min_cy + 2) * 16 + 2, ground.z * 16 + 6)) ==
              9,
          "top slice block restored");
    check(reader.GetBlockWorld().GetChunkManager().HasLoadedAirSlice(
              glm::ivec3(ground.x, min_cy + 1, ground.z)),
          "internal missing slice installed as known-absent AIR");
  }

  // 3. Cancellation and CancelAsyncTerrainColumnLoadsOutsideRadius.
  {
    TempDir dir("t22a_cancel");
    const std::string folder = dir.Path.string();
    {
      UWorld writer(MakeTestTextureCube(), nullptr);
      ConfigureWorld(writer, folder, defs);
      for (const glm::ivec3 col : {glm::ivec3(0, 0, 0), glm::ivec3(10, 0, 0)})
      {
        writer.GetBlockWorld().SetBlock(
            glm::ivec3(col.x * 16 + 1, 1, col.z * 16 + 1), 8);
        writer.GetChunkStorage().SaveChunk(
            col, *writer.GetBlockWorld().GetChunkManager().GetChunk(col), folder,
            writer.GetBlockRegistry());
      }
    }

    UWorld reader(MakeTestTextureCube(), nullptr);
    ConfigureWorld(reader, folder, defs);
    check(PumpUntilQuiescent(reader), "cancel test warmup quiescent");
    auto *persistence = reader.GetPersistenceService();
    const auto r_near = persistence->RequestAsyncTerrainColumnLoad(
        reader, glm::ivec3(0, 0, 0), 301);
    const auto r_far = persistence->RequestAsyncTerrainColumnLoad(
        reader, glm::ivec3(10, 0, 0), 302);
    check(r_near == TerrainColumnRead::Pending &&
              r_far == TerrainColumnRead::Pending,
          "both near and far loads entered Pending");
    const int cancelled =
        persistence->CancelAsyncTerrainColumnLoadsOutsideRadius(
            reader, glm::ivec3(0, 0, 0), 4);
    check(cancelled == 1,
          "CancelAsyncTerrainColumnLoadsOutsideRadius cancels only far column");
    check(persistence->IsTerrainColumnDiskLoadPending(glm::ivec3(0, 0, 0)),
          "near column remains pending after radius cancel");
    check(!persistence->IsTerrainColumnDiskLoadPending(glm::ivec3(10, 0, 0)),
          "far column no longer pending after radius cancel");
    persistence->CancelAsyncTerrainColumnLoad(reader, glm::ivec3(0, 0, 0));
    check(!persistence->IsTerrainColumnDiskLoadPending(glm::ivec3(0, 0, 0)),
          "explicit CancelAsyncTerrainColumnLoad clears pending state");
    check(PumpUntilQuiescent(reader),
          "cancelled loads settle to quiescence cleanly");
  }

  // 4. Corrupt binary slice triggers unresolved read failure + retry cooldown.
  {
    TempDir dir("t22a_corrupt");
    const std::string folder = dir.Path.string();
    const glm::ivec3 ground(-3, 0, 4);
    fs::create_directories(dir.Path / "chunks");
    {
      std::ofstream bad(dir.Path / "chunks" / "-3_0_4.cchunk",
                        std::ios::binary | std::ios::trunc);
      bad << "CORRUPT_BINARY_FRAME_DATA";
    }

    UWorld reader(MakeTestTextureCube(), nullptr);
    ConfigureWorld(reader, folder, defs);
    check(PumpUntilQuiescent(reader), "corrupt test warmup quiescent");
    auto *persistence = reader.GetPersistenceService();
    const auto read =
        persistence->RequestAsyncTerrainColumnLoad(reader, ground, 401);
    check(read == TerrainColumnRead::Pending,
          "corrupt slice enters Pending read");
    check(PumpUntilQuiescent(reader), "corrupt read drains to quiescence");
    check(reader.GetBlockWorld()
              .GetChunkManager()
              .HasUnresolvedTerrainColumnRead(ground),
          "corrupt slice marks column read unresolved");
    const auto retry =
        persistence->RequestAsyncTerrainColumnLoad(reader, ground, 402);
    check(retry == TerrainColumnRead::Deferred,
          "immediate retry after corrupt failure is deferred by cooldown");
  }

  // 5. Async column save + unload save receipt round-trip.
  {
    TempDir dir("t22a_async_save");
    const std::string folder = dir.Path.string();
    const glm::ivec3 ground(1, 0, 2);

    UWorld writer(MakeTestTextureCube(), nullptr);
    ConfigureWorld(writer, folder, defs);
    check(PumpUntilQuiescent(writer), "save test warmup quiescent");
    const int min_cy = cutum::FloorDiv(writer.GetProceduralSettings().MinHeight,
                                       cutum::CHUNK_SIZE);
    auto &bw = writer.GetBlockWorld();
    FillColumnFloor(bw, ground, min_cy * 16, 8);
    bw.SetBlock(glm::ivec3(ground.x * 16 + 2, min_cy * 16 + 5,
                           ground.z * 16 + 3),
                8);
    bw.SetBlock(glm::ivec3(ground.x * 16 + 4, (min_cy + 1) * 16 + 4,
                           ground.z * 16 + 5),
                9);

    auto *persistence = writer.GetPersistenceService();
    const bool queued =
        persistence->RequestAsyncTerrainColumnSave(writer, ground);
    check(queued, "RequestAsyncTerrainColumnSave queues async column write");
    check(PumpUntilQuiescent(writer), "async column save finishes cleanly");
    check(!writer.GetChunkStorage().IsColumnSavePending(ground),
          "pending save flag cleared after ACK");
    check(writer.GetChunkStorage().GetHighestChunkSliceOnDisk(folder, ground) >=
              min_cy + 1,
          "disk index updated with saved highest slice");

    const bool unload_ok =
        persistence->TrySaveTerrainColumnForUnload(writer, ground);
    check(unload_ok || PumpUntilQuiescent(writer),
          "TrySaveTerrainColumnForUnload completes or drains cleanly");
    check(PumpUntilQuiescent(writer), "post-unload save quiescent");
    check(persistence->TrySaveTerrainColumnForUnload(writer, ground),
          "completed unload save receipt allows unload");
  }

  return failures;
}

} // namespace cutum_test
