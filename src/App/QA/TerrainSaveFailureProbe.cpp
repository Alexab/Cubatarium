#include "App/Platform/TerrainSaveFailureProbe.h"

#include "App/Core.h"
#include "App/WorldOperationRunner.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Progress/IUProgressSink.h"
#include "Core/Memory/StlSourceStorage.h"
#include "World/Core/World.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/ChunkStorageService.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Physics/WorldChunkDirtyService.h"
#include "World/Physics/WorldBlockPhysicsService.h"
#include "World/Physics/ChunkPhysicsSeed.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightCacheCertificate.h"
#include "World/Lighting/AsyncRelightBuilder.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/Streaming/StreamerAmortizePolicy.h"
#include "World/Chunks/ChunkLoadScheduler.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/SessionTerrainColumn.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnRecordCoordinator.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Camera/Frustum.h"
#include "Render/Backend/RenderBackendFactory.h"
#include "Gpu/DesktopCompute.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "WorldGen/Core/WorldGenContext.h"
#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include "Diagnostics/MemoryAccounting/CatalogStorageCensus.h"
#include "Diagnostics/MemoryAccounting/CatalogRuntimeDomain.h"
#include "Diagnostics/MemoryAccounting/SourceInputStorageCensus.h"
#include "Diagnostics/MemoryAccounting/CatalogFilesystemSourceEnvelope.h"
#include "Diagnostics/MemoryAccounting/CatalogCandidateSourceEnvelope.h"
#include "Diagnostics/MemoryAccounting/RuntimeCoreInlineLayout.h"
#include "Core/Memory/GlogResourceSource.h"
#include "Diagnostics/MemoryAccounting/AllocatorOwnerSource.h"
#include "Test/AllocatorOwnerGraphFixture.h"
#include "Test/AllocatorWorkerThreadFixture.h"
#include "Test/AllocatorReturnedControlsFixture.h"
#include "Test/AsyncIoStorageFixture.h"
#include "Test/WorldOwnedStorageFixture.h"
#include "App/Platform/StreamingSchedulerReinitProbe.h"
#include "Test/Native/TextureAtlasConstructionProbe.h"
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include <array>
#include <filesystem>
#include <atomic>
#include <fstream>
#include <future>
#include <map>
#include <nlohmann/json.hpp>
#include <thread>

namespace cutum
{

// A direct fixture call has no render-map owner to service a cold CPU tile.
inline const FluidSurfaceColumnSlice *CompleteProbeCpuFluidSurface(
    UChunkMeshCache &cache, const UBlockWorld &world, UBlockRegistry &registry,
    glm::ivec3 ground, int hintY)
{
  struct FrameRestore
  {
    UFrameDeadline Saved = UFrameDeadline::Get();
    ~FrameRestore() { UFrameDeadline::Get() = Saved; }
  } restore;
  for (int frame = 0; frame < CHUNK_SIZE * CHUNK_SIZE; ++frame)
  {
    UFrameDeadline::Get().BeginFrame(0.0);
    if (const auto *slice = cache.GetFluidSurfaceSlice(world, registry, ground, hintY))
    {
      return slice;
    }
  }
  return nullptr;
}

template <typename Phase>
#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__)
__attribute__((noinline))
#endif
inline void RunTerrainProbePhase(Phase phase)
{
  phase();
}

#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__)
__attribute__((noinline))
#endif
inline bool WaitForProbeMeshCapture(UChunkMeshCache &cache,UBlockWorld &world,
                                    UBlockRegistry &registry,glm::ivec3 target,
                                    uint64_t revision)
{
  cache.PrefetchMeshCapture(world,target,&registry);
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  do {
    cache.PumpCaptureWorkerCommits(&world,&registry);
    if(cache.GetCaptureStore().TryGet(world,target,revision).has_value()) return true;
    std::this_thread::yield();
  } while(std::chrono::steady_clock::now()<deadline);
  return false;
}
// Opt-in native API probe. All fixtures are new subdirectories of a previously
// nonexistent output directory; no live world, config or source save is edited.
void RunTerrainSaveFailureProbe(UCore &core)
{
  const char *output = std::getenv("CUBA_FLIGHT_QA_TERRAIN_SAVE");
  if (!output || !*output)
    return;
  namespace fs = std::filesystem;
  using Json = nlohmann::json;
  const auto root = fs::absolute(output).lexically_normal();
  if (fs::exists(root))
    throw std::runtime_error("Terrain save probe refuses existing output");
  fs::create_directories(root);
  Json report = {
      {"schema", "terrain-save-failure-native.v1"},
      {"scope", "Actual isolated UWorld cooperative saves, Core full-save "
                "facade and WorldOperationRunner; no application menu/error "
                "rendering or autosave scheduler acceptance"},
      {"status", "FAIL"},
      {"cases", Json::array()}};
  const char *fluid_arrival_stage = nullptr;
  bool fluid_arrival_async = false;
  int fluid_arrival_frontier = -1;
  glm::ivec3 fluid_arrival_section{};
  const auto require = [&](bool value, const char *message)
  {
    if (!value) {
      report["error"]=message;
      std::ofstream(root/"report.json") << report.dump(2) << '\n';
      throw std::runtime_error(message);
    }
  };
  const auto capture = [](const fs::path &folder)
  {
    std::map<std::string, std::vector<uint8_t>> files;
    for (const auto &entry : fs::recursive_directory_iterator(folder))
      if (entry.is_regular_file())
      {
        std::ifstream file(entry.path(), std::ios::binary);
        files[entry.path().lexically_relative(folder).generic_string()] =
            std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {});
      }
    return files;
  };
  const auto physics_seed_sections = [](const UWorldStreaming &streaming)
  {
    std::vector<glm::ivec3> sections;
    for (const auto &work : streaming.DeferredPhysicsSeedQueue)
      sections.push_back(work.Section);
    return sections;
  };
  struct Progress final : IUProgressSink
  {
    Json phases = Json::array();
    void Begin(WorldOperationKind) override {}
    void End(bool, const std::string &) override {}
    void Report(const std::string &phase, float, const std::string &, int, int) override
    {
      if (phases.empty() || phases.back() != phase) phases.push_back(phase);
    }
  };
  try
  {
    // Auxiliary ownership diagnostics must not hide independent save/retry evidence.
    // Keep every failing component in the receipt and fail the aggregate as well.
    bool diagnostics_ok = true;
    const auto allocator_probe = [&](const char *name, auto run)
    {
      try
      {
        report[name] = run();
      }
      catch (const std::exception &error)
      {
        report[name] = {{"status", "FAIL"}, {"error", error.what()}};
      }
      if (report[name].value("status", "") != "PASS")
      {
        diagnostics_ok = false;
        report["diagnostic_failures"].push_back(name);
        if (!report.contains("error"))
          report["error"] = report[name].value("error", std::string(name) + " did not pass");
      }
    };
    const char *selected = std::getenv("CUBA_FLIGHT_QA_TERRAIN_SAVE_VARIANT");
    const bool recovery_only = selected && std::string(selected) == "save_recovery";
    if (recovery_only)
    {
      report["variant"] = "save_recovery";
      // Reproduce the interrupted menu-cycle read at (8, 0). Lighting can
      // already be scheduled even though one solid section is absent in RAM.
      const auto check_partial_lighting = [&]()
      {
        const auto folder = root / "partial-lighting";
        fs::create_directories(folder / "chunks");
        auto owner = std::make_unique<UWorld>(nullptr, nullptr);
        auto &world = *owner;
        world.ProceduralTemplate.MinHeight = -64;
        world.ProceduralTemplate.MaxHeight = 79;
        world.ProceduralTemplate.SeaLevel = 32;
        world.BlockWorld.SetVerticalProfile({-64, 79, 32});
        auto definitions = std::make_shared<UBlockDefinitionStorage>();
        BlockDefinition stone, water;
        stone.Name = "stone";
        stone.Physics = BlockPhysicsProfile::Solid();
        water.Name = "water";
        water.Physics.IsLiquid = true;
        water.Physics.FluidKindPreset = FluidKind::Water;
        water.Render.Style = BlockRenderStyle::Fluid;
        definitions->ReplaceAll({{8, stone}, {9, water}}, {{"stone", 8}, {"water", 9}});
        world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
        world.BlockWorld.SetFluidDefinitions(definitions.get());
        world.SetWorldFolderPath(folder.string());
        auto &storage = world.GetChunkStorage();
        auto &blocks = world.BlockWorld;
        auto &chunks = blocks.GetChunkManager();
        const glm::ivec3 column(8, 0, 0), missing(8, -3, 0), upper(8, 4, 0);
        const glm::ivec3 water_cell = upper * CHUNK_SIZE + glm::ivec3(1, 2, 3);
        const auto flow = FluidCellState::Flowing(3, true).WithKind(FluidKind::Water);
        for (int cy = -4; cy <= 4; ++cy)
        {
          const glm::ivec3 coord(8, cy, 0);
          UChunk frame(coord);
          for (int x = 0; x < CHUNK_SIZE; ++x)
            for (int z = 0; z < CHUNK_SIZE; ++z)
              for (int y = 0; y < (coord == missing ? CHUNK_SIZE : 1); ++y)
                frame.SetBlockLocal({x, y, z}, 8);
          if (coord == upper)
          {
            frame.SetBlockLocal({1, 2, 3}, 9);
            frame.SetFluidLocal({1, 2, 3}, flow);
          }
          require(storage.SaveChunk(coord, frame, folder.string(), *world.BlockRegistry) &&
                      storage.DetectFormatOnDisk(folder.string(), coord) == ChunkDiskFormat::Binary &&
                      storage.LoadChunk(coord, blocks, folder.string(), *world.BlockRegistry) > 0 &&
                      chunks.HasDecodedTerrainSlice(coord), "decode nine real binary terrain sections");
        }
        const auto automatic = [&] {
          return IsSessionTerrainColumnSaveCandidate(world, column, 79, -64);
        };
        require(automatic() && chunks.GetChunk(missing)->GetNonAirCount() == CHUNK_VOLUME &&
                    PackFluidCellState(blocks.GetFluidState(water_cell)) == PackFluidCellState(flow),
                "complete lighting fixture must contain solid terrain and packed water");
        chunks.RemoveChunk(missing);
        world.SetColumnEmergeState(column, ColumnEmergeState::Lighting);
        const auto before = capture(folder / "chunks");
        require(world.GetColumnEmergeState(column) == ColumnEmergeState::Lighting &&
                    !chunks.HasLoadedTerrainSlice(missing) && world.ModifiedChunks.empty() &&
                    !automatic() && !storage.SaveTerrainColumn(column, blocks, folder.string(),
                        *world.BlockRegistry, 79, -64) && capture(folder / "chunks") == before,
                "only enumeration may skip an unedited partial Lighting column");
        const auto cell = column * CHUNK_SIZE;
        blocks.SetBlock(cell, BLOCK_AIR);
        require(world.ModifiedChunks.empty() && automatic(), "unmarked block edit must block partial save");
        blocks.SetBlock(cell, 8);
        blocks.SetFluidState(water_cell, FluidCellState::Flowing(3).WithKind(FluidKind::Water));
        require(world.ModifiedChunks.empty() && automatic(), "unmarked packed fluid edit must block partial save");
        blocks.SetFluidState(water_cell, flow);
        require(!automatic(), "restored voxel and packed fluid must match the source");
        const auto save = [&] {
          Progress progress;
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
          world.BeginCooperativeSave(folder.string(), false);
          while (!world.TickCooperativeSave(progress, 1))
            require(std::chrono::steady_clock::now() < deadline, "partial Lighting save timeout");
        };
        save();
        require(world.GetCooperativeSaveError().empty() && world.ModifiedChunks.empty() &&
                    !chunks.HasLoadedTerrainSlice(missing) && capture(folder / "chunks") == before,
                "a verified partial Lighting read must leave all nine files unchanged");
        world.ModifiedChunks.insert(upper);
        save();
        require(world.GetCooperativeSaveError().find("Terrain is incomplete") != std::string::npos &&
                    world.ModifiedChunks.count(upper) && capture(folder / "chunks") == before,
                "explicit edits still require complete terrain");
        world.ModifiedChunks.erase(upper);
        const auto path = storage.ChunkFilePath(folder.string(), missing, ChunkDiskFormat::Binary);
        std::ofstream(path, std::ios::binary | std::ios::trunc).put('!');
        const auto damaged = capture(folder / "chunks");
        require(fs::file_size(path) == 1 && automatic() && capture(folder / "chunks") == damaged,
                "a corrupt nonresident section cannot prove a complete disk column");
      };
      check_partial_lighting();
      const auto folder = root / "upper-edit";
      fs::create_directories(folder);
      UWorld world(nullptr, nullptr);
      world.ProceduralTemplate.MinHeight = -64;
      world.ProceduralTemplate.MaxHeight = -17;
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.SetWorldFolderPath(folder.string());
      const glm::ivec3 cell(1, -28, 1);
      const auto section = UChunkManager::WorldToChunk(cell);
      world.BlockWorld.SetBlock(cell, 8);
      world.ModifiedChunks.insert(section);
      const auto before = capture(folder);
      Progress progress;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
      world.BeginCooperativeSave(folder.string(), false);
      while (!world.TickCooperativeSave(progress, 1))
        require(std::chrono::steady_clock::now() < deadline, "upper edit save timeout");
      require(world.GetCooperativeSaveError().find("Terrain is incomplete") != std::string::npos &&
                  world.ModifiedChunks.count(section) && world.BlockWorld.GetBlock(cell) == 8 &&
                  capture(folder) == before,
              "an explicit upper edit cannot be skipped or saved without its base");
      report["modified_upper_fragment_preserved"] = true;
    }
    else
    {
    allocator_probe("allocator_owner_graph", [] { return RunAllocatorOwnerGraphProbe(); });
    allocator_probe("allocator_worker_threads", [] { return RunAllocatorWorkerThreadProbe(); });
    allocator_probe("allocator_returned_controls", [] { return RunAllocatorReturnedControlsProbe(); });
    report.update(RunStreamingSchedulerReinitProbe(root / "generation-replacement"));
    report["async_io_storage"] = RunAsyncIoStorageProbe(root / "async-io-storage");
    // Each of these fixtures creates its own world. Keep the failing
    // assertion and the final FAIL verdict, then exercise the other fixtures.
    const auto runIndependent = [&](int line, auto phase)
    {
      try { RunTerrainProbePhase(phase); }
      catch (const std::exception &error)
      {
        diagnostics_ok = false;
        report["phase_failures"].push_back({{"line",line},{"error",error.what()}});
        if (fluid_arrival_stage)
        {
          report["fluid_arrival_failure"] = {
              {"stage", fluid_arrival_stage}, {"async_io", fluid_arrival_async},
              {"frontier", fluid_arrival_frontier},
              {"section", {fluid_arrival_section.x, fluid_arrival_section.y, fluid_arrival_section.z}}};
          fluid_arrival_stage = nullptr;
        }
        if (!report.contains("error"))
          report["error"] = error.what();
        std::ofstream(root/"report.json") << report.dump(2) << '\n';
      }
    };
    runIndependent(__LINE__, [&] {
      using namespace std::chrono_literals;
      auto owner = std::make_unique<UWorld>(nullptr, nullptr);
      auto &world = *owner;
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      ProceduralSettings settings;
      settings.MinHeight = -64;
      settings.MaxHeight = 319;
      settings.AsyncChunkIo = true;
      settings.AsyncRelight = false;
      settings.AsyncChunkGeneration = true;
      world.SetSpawnPoint({8, -63, 8});
      world.SetProceduralSettings(settings, false);
      world.Streaming->InitStreamerCallbacks(world);
      auto &persistence = *world.Persistence;
      auto &storage = persistence.GetChunkStorage();
      auto &streamer = *world.Streaming->GetStreamer();
      const auto folder = root / "read-admission";
      fs::create_directories(folder / "chunks");
      UBinaryChunkSerializer codec;
      const auto write_slice = [&](glm::ivec3 coord) {
        UChunk source(coord);
        if (coord.y >= 19)
          source.SetBlockLocal({1, 1, 1}, 8);
        const auto frame = codec.Serialize(coord, source, *world.BlockRegistry);
        require(storage.WriteBytesAtomically(storage.ChunkFilePath(folder.string(), coord, frame.format),
                                             frame.bytes), "write real terrain slice for load limit");
      };
      constexpr auto columns = UWorldPersistence::kMaxPendingTerrainColumnLoads;
      constexpr auto reads = UAsyncChunkIO::kMaxOutstandingLoads;
      const glm::ivec3 target(0);
      const glm::ivec3 resident(static_cast<int>(columns), 0, 0);
      const glm::ivec3 outside_profile(static_cast<int>(columns + 1), 0, 0);
      for (size_t i = 0; i <= columns; ++i)
        for (int cy = -4; cy <= 19; ++cy)
          write_slice({static_cast<int>(i), cy, 0});
      write_slice({outside_profile.x, 9000, outside_profile.z});
      world.SetWorldFolderPath(folder.string());
      auto &io = *persistence.AsyncChunkIo;
      require(storage.LoadChunk({resident.x, 19, 0}, world.BlockWorld, folder.string(), *world.BlockRegistry) == 1,
              "prepare a decoded resident column with missing lower slices");
      for (size_t i = 1; i < columns; ++i)
        require(persistence.RequestAsyncTerrainColumnLoad(world, {static_cast<int>(i), 0, 0}, i) ==
                    TerrainColumnRead::Pending, "admitted column keeps its remaining slices");
      const auto &retained = persistence.PendingAsyncColumnLoadSlices;
      const glm::ivec3 first_cold(1, 0, 0);
      const auto original = retained.at(first_cold).cancellation;
      require(io.WaitIdleFor(5s), "cold read completions are ready before resident demand");
      const auto cold_credits = io.GetOutstandingLoadCount();
      require(persistence.RequestAsyncTerrainColumnLoad(world, resident, 5001) == TerrainColumnRead::Pending &&
                  io.WaitIdleFor(5s), "admit the resident continuation behind the ready cold reads");
      require(retained.size() == columns && io.GetOutstandingLoadCount() == reads &&
                  persistence.RequestAsyncTerrainColumnLoad(world, {1, 7, 0}, 5000) == TerrainColumnRead::Pending &&
                  retained.at(first_cold).cancellation == original && retained.at(first_cold).demand_id == 1,
              "both production limits saturate and coalescing preserves the admitted owner");
      const auto resident_step = persistence.TickAsyncChunkIo(world, 48, 200.0, 1);
      report["resident_disk_read_saturation"] = {{"cold_credits", cold_credits},
          {"first_resident_applies", resident_step.applied_slices_n}};
      require(cold_credits == reads - 1 && resident_step.applied_slices_n == 1,
              "resident read makes progress while ready cold results cannot publish");
      const auto resident_deadline = std::chrono::steady_clock::now() + 10s;
      while (retained.count(resident))
      {
        persistence.TickAsyncChunkIo(world, 48, 200.0, 1);
        require(std::chrono::steady_clock::now() < resident_deadline,
                "resident read finishes without requiring a cold completion to publish");
        std::this_thread::yield();
      }
      require(IsTerrainChunkComplete(world.BlockWorld, resident, 319, 19, -64) &&
                  world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount() == 1 &&
                  io.GetOutstandingLoadCount() == cold_credits && retained.at(first_cold).cancellation == original,
              "resident completion keeps the original cold owners and credits deferred");
      report["resident_disk_read_saturation"].update({{"status", "PASS"}, {"resident_finished", true},
          {"cold_request_preserved", true}, {"total_read_limit", reads}, {"total_column_limit", columns}});
      bool accepted_at_capacity = true;
      require(persistence.RequestAsyncTerrainColumnLoad(world, target, 6000) == TerrainColumnRead::Deferred &&
                  !streamer.EnsureChunkLoaded(target, true, &accepted_at_capacity) && !accepted_at_capacity &&
                  !world.Streaming->GetChunkScheduler()->IsPending(target) && !retained.count(target),
              "streamer leaves saturated saved terrain with its demand, without procedural fallback");

      const std::vector<glm::ivec3> demand{target};
      const auto deadline = std::chrono::steady_clock::now() + 15s;
      bool target_admitted = false;
      size_t peak_reads = 0;
      size_t peak_columns = 0;
      while (!target_admitted || !retained.empty() || io.GetOutstandingLoadCount())
      {
        persistence.TickAsyncChunkIo(world, 48, 20.0);
        if (!target_admitted)
        {
          streamer.EnsureDataColumns(demand, 1);
          if (const auto it = retained.find(target); it != retained.end())
          {
            require(it->second.highest_cy_on_disk == 19 && it->second.remaining_results == 24,
                    "retry keeps the complete active signed profile");
            target_admitted = true;
          }
        }
        peak_reads = std::max(peak_reads, io.GetOutstandingLoadCount());
        peak_columns = std::max(peak_columns, retained.size());
        require(peak_reads <= reads && peak_columns <= columns && std::chrono::steady_clock::now() < deadline,
                "retained streaming demand drains within both limits");
        std::this_thread::yield();
      }
      require(world.BlockWorld.GetBlock({1, 19 * CHUNK_SIZE + 1, 1}) == 8 &&
                  IsTerrainChunkComplete(world.BlockWorld, target, 319, 19, -64) &&
                  !world.Streaming->GetChunkScheduler()->IsPending(target),
              "normal streaming replay installs the original saved terrain");
      require(persistence.RequestAsyncTerrainColumnLoad(world, outside_profile) == TerrainColumnRead::Pending &&
                  retained.at(outside_profile).remaining_results == 24 && io.GetOutstandingLoadCount() <= 24,
              "out-of-profile filename cannot expand the bounded active read range");
      persistence.CancelAsyncTerrainColumnLoad(world, outside_profile);
      require(io.WaitIdleFor(5s), "cancelled out-of-profile column releases its active jobs");
      io.DiscardCancelledLoads();
      require(io.GetOutstandingLoadCount() == 0 && retained.empty() &&
                  storage.GetHighestChunkSliceOnDisk(folder.string(), outside_profile) == 9000,
              "cancellation retires read credits and leaves the out-of-profile file in place");
      report["bounded_disk_load_admission"] = {{"status", "PASS"}, {"slice_limit", reads},
          {"column_limit", columns}, {"deferred_streamer_recovery", target_admitted},
          {"out_of_profile_bounded", true}, {"final_outstanding", io.GetOutstandingLoadCount()},
          {"final_columns", retained.size()}};

      constexpr auto writes = UAsyncChunkIO::kMaxOutstandingWrites;
      constexpr size_t target_writes = 25;
      const glm::ivec3 missing(300, 19, 300);
      for (size_t i = 0; i < writes - target_writes + 1; ++i)
        require(io.RequestSave(missing, storage, folder.string(), world.BlockWorld,
                               *world.BlockRegistry, {missing, 1}, i + 1),
                "produce a real retained save result for a missing snapshot");
      auto held_writes = io.DrainSaves();
      const glm::ivec3 edited(2, 19 * CHUNK_SIZE + 1, 2), edited_slice(0, 19, 0);
      world.BlockWorld.SetBlock(edited, 8);
      world.ModifiedChunks.insert(edited_slice);
      require(held_writes.size() == writes - target_writes + 1 &&
                  io.GetOutstandingWriteCount() == held_writes.size() &&
                  !persistence.TrySaveTerrainColumnForUnload(world, target) &&
                  !storage.IsColumnSavePending(target) &&
                  !persistence.PendingAsyncColumnSaveSlices.count(target) &&
                  !persistence.UnloadSaveReceipts.count(target) &&
                  world.ModifiedChunks.count(edited_slice) && world.BlockWorld.GetBlock(edited) == 8,
              "insufficient capacity leaves the whole column and edit dirty");
      held_writes.pop_back();
      auto gate = std::make_shared<AsyncSaveWriteProbeGate>();
      io.SaveWriteProbeGate = gate;
      const bool unloaded = persistence.TrySaveTerrainColumnForUnload(world, target);
      const auto write_deadline = std::chrono::steady_clock::now() + 3s;
      while (!gate->entered.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < write_deadline)
        std::this_thread::yield();
      const bool bounded_while_active = gate->entered.load(std::memory_order_acquire) &&
          io.GetPendingJobCount() > 0 && io.GetActiveJobCount() > 0 &&
          io.GetOutstandingWriteCount() == writes;
      gate->released.store(true, std::memory_order_release);
      io.SaveWriteProbeGate.reset();
      require(!unloaded && storage.IsColumnSavePending(target) && bounded_while_active &&
                  world.ModifiedChunks.count(edited_slice),
              "one released slot admits the complete batch through queued and active writes");
      require(io.WaitIdleFor(8s) && io.GetSaveResultQueueDepth() == target_writes &&
                  io.GetOutstandingWriteCount() == writes, "every admitted terrain write publishes an ACK");
      persistence.TickAsyncChunkIo(world);
      require(!storage.IsColumnSavePending(target) && world.ModifiedChunks.count(edited_slice) &&
                  persistence.TrySaveTerrainColumnForUnload(world, target) &&
                  !world.ModifiedChunks.count(edited_slice),
              "all matching ACKs permit the original unload path to acknowledge the edit");
      held_writes.clear();
      UBlockWorld cold;
      cold.SetVerticalProfile(settings.GetVerticalProfile());
      require(io.GetOutstandingWriteCount() == 0 && persistence.PendingAsyncColumnSaveSlices.empty() &&
                  persistence.UnloadSaveReceipts.empty() &&
                  storage.LoadTerrainColumn(target, cold, folder.string(), *world.BlockRegistry, 319, -64) > 0 &&
                  cold.GetBlock(edited) == 8,
              "cold replay preserves the edited terrain and all write reservations retire");

      // The temporary owner travels with a real returned result from a
      // separate fixture folder. WorldPersistence must keep its own revision.
      persistence.ProcessColumnLightFlagSaveResults();
      require(io.WaitForColumnLightFlagsSaveIdleFor(5s), "prior world flag write reaches its ACK");
      persistence.ProcessColumnLightFlagSaveResults();
      const auto foreign_flags = (root / "write-admission-foreign-flags").string();
      require(io.RequestSaveColumnLightFlags(foreign_flags, 9001, {{5, 6}}, "foreign") &&
                  io.WaitForColumnLightFlagsSaveIdleFor(5s), "foreign flags produce a retained ACK");
      auto flags = io.DrainColumnLightFlagsSaves();
      require(flags.size() == 1 && flags[0].success && persistence.EnsureLightCacheSignatureCurrent(),
              "separate flag reservation survives completed delivery");
      const glm::ivec2 flagged(12, 19);
      persistence.LightFlagStore.GetCompleteColumnsMutable().insert(flagged);
      persistence.LightFlagStore.MarkDirtyForProbe();
      persistence.SaveColumnLightFlagsIfDirty();
      require(!persistence.LightFlagStore.IsSaveInFlight() && persistence.LightFlagStore.IsDirty() &&
                  io.GetOutstandingFlagSaveCount() == 1,
              "flag saturation leaves the newest world revision dirty before copying it");
      flags.clear();
      persistence.SaveColumnLightFlagsIfDirty();
      require(persistence.LightFlagStore.IsSaveInFlight() && io.WaitForColumnLightFlagsSaveIdleFor(5s),
              "the next flag save accepts the retained revision");
      persistence.ProcessColumnLightFlagSaveResults();
      require(!persistence.LightFlagStore.IsDirty() && !persistence.LightFlagStore.IsSaveInFlight() &&
                  io.GetOutstandingFlagSaveCount() == 0, "current flag revision ACK retires its reservation");
      persistence.LoadColumnLightFlags();
      require(persistence.LightFlagStore.IsLoaded() && persistence.LightFlagStore.GetCompleteColumns().count(flagged) &&
                  persistence.LightFlagStore.GetSignature() == persistence.CurrentLightCacheSignature(),
              "cold flag replay restores the deferred entry with the current signature");
      require(!persistence.IsColumnLightComplete(flagged),
              "a persisted flag alone does not certify live light coverage");
      const auto flags_path = folder / "column_light.json";
      std::string committed_flags;
      {
        std::ifstream file(flags_path, std::ios::binary);
        committed_flags.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
      }
      const auto install_flags = [&](std::string_view text) {
        std::ofstream file(flags_path, std::ios::binary | std::ios::trunc);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        file.close();
        require(file.good(), "install physical flag reader control");
      };
      std::vector<glm::ivec2> large_flags{flagged};
      for (int n = 0; n < 1024; ++n)
        large_flags.emplace_back(-1 - n, 23);
      const auto grown_flags = EncodeColumnLightCache(std::move(large_flags), persistence.LightFlagStore.GetSignature()).dump();
      install_flags(grown_flags);
      persistence.LoadColumnLightFlags();
      const auto grown_buckets = persistence.LightFlagStore.GetCompleteColumns().bucket_count();
      StlSourceStorage grown_storage;
      grown_storage.Hash(persistence.LightFlagStore.GetCompleteColumns());
      require(persistence.LightFlagStore.GetCompleteColumns().size() == 1025 && persistence.LightFlagStore.GetCompleteColumns().count(flagged) &&
                  !persistence.IsColumnLightComplete(flagged) && grown_buckets >= 1025,
              "physical flags publish their set without granting live coverage");
      install_flags(grown_flags + '\0' + "trailing");
      persistence.LoadColumnLightFlags();
      const auto reset_buckets = persistence.LightFlagStore.GetCompleteColumns().bucket_count();
      require(persistence.LightFlagStore.GetCompleteColumns().empty() && persistence.LightFlagStore.GetSignature().empty() &&
                  reset_buckets < grown_buckets,
              "a refused physical flag result retires the old set and its bucket high water");
      install_flags(committed_flags);
      persistence.LoadColumnLightFlags();
      require(persistence.LightFlagStore.GetCompleteColumns().count(flagged) && !persistence.IsColumnLightComplete(flagged),
              "the original physical flags reload after refusal");
      report["flag_read_publication"] = {{"status", "PASS"}, {"published", 1025},
          {"grown_buckets", grown_buckets}, {"reset_buckets", reset_buckets},
          {"grown_requested_heap", grown_storage.bytes.requested}, {"heap_supported", grown_storage.bytes.supported},
          {"invalid_tail_refused", true}, {"retry", true}};
      report["bounded_disk_write_admission"] = {{"status", "PASS"}, {"write_limit", writes},
          {"required_writes", target_writes}, {"rejected_with_free_slots", target_writes - 1},
          {"bounded_while_active", bounded_while_active}, {"cold_edit", true}, {"deferred_flag_revision", true},
          {"final_writes", io.GetOutstandingWriteCount()}, {"final_flags", io.GetOutstandingFlagSaveCount()}};

      constexpr auto owner_limit = UWorldPersistence::kMaxTerrainReadOwners;
      auto &cooldowns = persistence.FailedColumnRetryAfter;
      const auto fixture_deadline = std::chrono::steady_clock::now() + 60s;
      for (size_t i = 1; i < owner_limit - 1; ++i)
        cooldowns.emplace(glm::ivec3(static_cast<int>(i), 0, 3100), fixture_deadline);
      require(persistence.RequestAsyncTerrainColumnLoad(world, outside_profile) == TerrainColumnRead::Pending &&
                  retained.size() + cooldowns.size() == owner_limit - 1 &&
                  persistence.RequestAsyncTerrainColumnLoad(world, target) == TerrainColumnRead::Pending &&
                  persistence.RequestAsyncTerrainColumnLoad(world, resident) == TerrainColumnRead::Deferred &&
                  persistence.RequestAsyncTerrainColumnLoad(world, missing) == TerrainColumnRead::Absent &&
                  retained.size() + cooldowns.size() == owner_limit,
              "a resident read uses the reserved owner while both phases share the original cap");
      persistence.CancelAsyncTerrainColumnLoad(world, target);
      const auto retry_deadline = std::chrono::steady_clock::now() + 10s;
      while (!retained.empty())
      {
        persistence.TickAsyncChunkIo(world, 48, 20.0);
        require(retained.size() + cooldowns.size() <= owner_limit &&
                    std::chrono::steady_clock::now() < retry_deadline,
                "real retry plans and cooldowns share one owner budget");
        std::this_thread::yield();
      }
      auto &manager = world.BlockWorld.GetChunkManager();
      require(cooldowns.size() == owner_limit - 1 && cooldowns.count(outside_profile) &&
                  manager.HasUnresolvedTerrainColumnRead(outside_profile) &&
                  persistence.RequestAsyncTerrainColumnLoad(world, outside_profile) == TerrainColumnRead::Deferred &&
                  persistence.RequestAsyncTerrainColumnLoad(world, target) == TerrainColumnRead::Pending &&
                  retained.size() + cooldowns.size() == owner_limit,
              "retry exhaustion protects the failed column and keeps admission for a resident read");
      persistence.CancelAsyncTerrainColumnLoad(world, target);
      for (auto &[column, expiry] : cooldowns)
        expiry = std::chrono::steady_clock::now();
      persistence.TickAsyncChunkIo(world);
      require(cooldowns.empty() && manager.HasUnresolvedTerrainColumnRead(outside_profile) &&
                  persistence.RequestAsyncTerrainColumnLoad(world, target) == TerrainColumnRead::Pending,
              "expiry retires timers and restores admission without clearing protection of unread terrain");
      persistence.CancelAsyncTerrainColumnLoad(world, target);
      require(io.WaitIdleFor(5s), "all load attempts drain before the next fixture");
      io.DiscardCancelledLoads();

      auto warmup_gate = std::make_shared<AsyncSaveWriteProbeGate>();
      const auto pool_workers = io.BackgroundIoPool ? 1 : io.LoadPool.GetWorkerCount();
      auto entered = std::make_shared<std::atomic<size_t>>(0);
      for (size_t i = 0; i < pool_workers; ++i)
        io.EnqueueBackgroundIo([warmup_gate, entered] {
          ++*entered;
          const auto until = std::chrono::steady_clock::now() + 6s;
          while (!warmup_gate->released.load() && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(1ms);
        });
      const auto park_deadline = std::chrono::steady_clock::now() + 3s;
      while (entered->load() < pool_workers && std::chrono::steady_clock::now() < park_deadline)
        std::this_thread::yield();
      require(entered->load() == pool_workers, "park the warmup pool");
      const auto past = (root / "warmup-past").string();
      const auto skipped = (root / "warmup-skipped").string();
      const auto current = (root / "warmup-current").string();
      world.SetWorldFolderPath(past);
      require(io.GetOutstandingIndexWarmupCount() == 1 && !persistence.DiskIndexWarmupPending,
              "the first world owns the available warmup slot");
      world.SetWorldFolderPath(skipped);
      world.SetWorldFolderPath(current);
      const bool coalesced = persistence.DiskIndexWarmupPending && io.GetOutstandingIndexWarmupCount() == 1;
      warmup_gate->released.store(true);
      require(coalesced && io.WaitIdleFor(5s) && storage.InspectDiskIndexStorage().folders == 2,
              "rapid world changes leave only the last deferred warmup");
      persistence.TickAsyncChunkIo(world);
      require(!persistence.DiskIndexWarmupPending && io.WaitIdleFor(5s) &&
                  io.GetOutstandingIndexWarmupCount() == 0 && storage.InspectDiskIndexStorage().folders == 3,
              "the current world warms after the old job retires");
      report["bounded_read_retry_and_warmup"] = {{"status", "PASS"}, {"owner_limit", owner_limit},
          {"terminal_failure_retained", true}, {"expired_timers_retired", true},
          {"unread_terrain_protected", true}, {"rapid_world_changes_coalesced", true},
          {"cached_folders", storage.InspectDiskIndexStorage().folders},
          {"final_warmups", io.GetOutstandingIndexWarmupCount()}};
    });
    runIndependent(__LINE__, [&] {
      struct RestoreFramePolicy
      {
        int unload_mode = URuntimeTuning::Get().UnloadAmortizeMode;
        UFrameDeadline deadline = UFrameDeadline::Get();
        ~RestoreFramePolicy()
        {
          URuntimeTuning::Get().UnloadAmortizeMode = unload_mode;
          UFrameDeadline::Get() = deadline;
        }
      } restore;
      URuntimeTuning::Get().UnloadAmortizeMode = kUnloadAmortizeU0;
      auto owner = std::make_unique<UWorld>(nullptr, nullptr);
      auto &world = *owner;
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      ProceduralSettings settings;
      settings.MinHeight = -48;
      settings.MaxHeight = -33;
      settings.SeaLevel = -40;
      settings.AsyncChunkGeneration = false;
      settings.AsyncChunkIo = false;
      settings.AsyncRelight = false;
      world.SetSpawnPoint({8, -45, 8});
      world.SetProceduralSettings(settings, false);
      world.Streaming->InitStreamerCallbacks(world);
      auto &streamer = *world.Streaming->GetStreamer();
      streamer.SetKeepPrefetchMargin(0);
      streamer.SetRenderDistance(1);
      streamer.SetRequiredDataDomain({0, 0, 0}, 0);
      streamer.SetMaxLoadOpsPerFrame(2);
      streamer.SetMaxUnloadOpsPerFrame(1);
      const auto limit = streamer.GetTerrainColumnAdmissionLimit();
      require(limit == 50, "physical residency fixture uses the configured keep and consumer footprints");
      const auto folder = root / "resident-save-admission";
      fs::create_directories(folder / "chunks");
      world.SetWorldFolderPath(folder.string());
      auto &storage = world.Persistence->GetChunkStorage();
      const glm::ivec3 first(-100, -3, 3), second(-99, -3, 3), next(0, -3, 0);
      const glm::ivec3 next_ground(next.x, 0, next.z);
      auto &manager = world.BlockWorld.GetChunkManager();
      for (int i = 0; i < static_cast<int>(limit); ++i)
      {
        const auto coord = first + glm::ivec3(i, 0, 0);
        for (int x = 0; x < CHUNK_SIZE; ++x)
          for (int z = 0; z < CHUNK_SIZE; ++z)
            world.BlockWorld.SetBlock(coord * CHUNK_SIZE + glm::ivec3(x, 0, z), 8);
        world.SetColumnEmergeState({coord.x, 0, coord.z}, ColumnEmergeState::Lighting);
      }
      world.ModifiedChunks.insert(first);
      world.ModifiedChunks.insert(second);
      const auto held_record = glm::ivec2(first.x, first.z);
      const auto record_count = world.GetColumnRecords().Size();
      UChunk incoming(next);
      incoming.SetBlockLocal({1, 0, 1}, 8);
      require(storage.SaveChunk(next, incoming, folder.string(), *world.BlockRegistry),
              "prepare a genuine disk load for the blocked successor");
      const auto blocked_file = fs::path(storage.ChunkFilePath(folder.string(), first, ChunkDiskFormat::Binary) + ".tmp");
      fs::create_directory(blocked_file);
      const auto obstacle = blocked_file / "fixture.txt";
      std::ofstream(obstacle).put('0');
      const glm::ivec3 feet(8, -48, 8);
      const glm::vec3 eye(8, -45, 8);
      UFrameDeadline::Get().BeginFrame(0);
      streamer.UnloadPass(feet, eye, PlayerCapsule{});
      streamer.EnsureDataColumns({next_ground}, 1);
      require(streamer.GetLastFrameStats().unloadVetoesThisFrame == 1 &&
                  manager.GetResidentTerrainColumnCount() == limit && !manager.HasChunk(next) &&
                  world.GetColumnRecords().Size() == record_count && world.GetColumnRecords().Find(held_record) &&
                  world.ModifiedChunks.count(first) && world.BlockWorld.GetBlock(first * CHUNK_SIZE) == 8,
              "physical save failure keeps the exact edit and record and defers the cold column");
      streamer.UnloadPass(feet, eye, PlayerCapsule{});
      require(!manager.HasChunk(second) && manager.HasChunk(first) && !world.ModifiedChunks.count(second) &&
                  fs::exists(storage.ChunkFilePath(folder.string(), second, ChunkDiskFormat::Binary)),
              "one failing column cannot hide another column's successful physical save and unload");
      streamer.EnsureDataColumns({next_ground}, 1);
      const auto resumed_count = manager.GetResidentTerrainColumnCount();
      require(resumed_count == limit && world.BlockWorld.GetBlock(next * CHUNK_SIZE + glm::ivec3(1, 0, 1)) == 8,
              "released residency admits exactly the deferred disk column");
      require(fs::remove(obstacle) && fs::remove(blocked_file), "clear the test-owned write obstruction");
      streamer.SetMaxLoadOpsPerFrame(4);
      for (size_t frame = 0; frame <= limit && manager.HasChunk(first); ++frame)
        streamer.UnloadPass(feet, eye, PlayerCapsule{});
      UBlockWorld cold;
      cold.SetVerticalProfile(settings.GetVerticalProfile());
      require(!manager.HasChunk(first) && !world.ModifiedChunks.count(first) && !world.GetColumnRecords().Find(held_record) &&
                  storage.LoadTerrainColumn({first.x, 0, first.z}, cold, folder.string(), *world.BlockRegistry,
                                            settings.MaxHeight, settings.MinHeight) > 0 &&
                  cold.GetBlock(first * CHUNK_SIZE) == 8,
              "normal unload retries, retires the held record and preserves the edit on cold reload");
      report["resident_save_admission"] = {{"status", "PASS"}, {"resident_limit", limit},
          {"resumed_residents", resumed_count}, {"veto_retained_records", record_count},
          {"physical_veto", true}, {"later_column_saved", true}, {"cold_resumption", true},
          {"old_record_retired", true}, {"recovered_edit_on_disk", true}};
    });
    runIndependent(__LINE__, [&] {
      auto cases = Json::array();
      auto extents = Json::array();
      for (const auto generator : {ProceduralGenerator::Flat, ProceduralGenerator::Heightmap,
                                   ProceduralGenerator::Overworld})
      {
        auto owner = std::make_unique<UWorld>(nullptr, nullptr);
        auto &world = *owner;
        auto definitions = std::make_shared<UBlockDefinitionStorage>();
        BlockDefinition bedrock, stone, grass;
        bedrock.Name = "bedrock";
        stone.Name = "stone";
        grass.Name = "grass";
        bedrock.Physics = stone.Physics = grass.Physics = BlockPhysicsProfile::Solid();
        definitions->ReplaceAll({{7, bedrock}, {8, stone}, {9, grass}},
                                {{"bedrock", 7}, {"stone", 8}, {"grass", 9}});
        world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
        ProceduralSettings settings;
        settings.Generator = generator;
        settings.MinHeight = 0;
        settings.MaxHeight = 15;
        settings.BedrockTopY = 0;
        settings.SeaLevel = 0;
        settings.FlatSurfaceY = 3;
        settings.FillWater = false;
        settings.EnableCaves = false;
        settings.AsyncChunkIo = false;
        settings.AsyncChunkGeneration = false;
        world.SetProceduralSettings(settings);
        world.Streaming->InitStreamerCallbacks(world);
        auto &streamer = *world.Streaming->GetStreamer();
        streamer.SetKeepPrefetchMargin(0);
        streamer.SetRenderDistance(1);
        streamer.SetRequiredDataDomain({0, 0, 0}, 0);
        const auto limit = streamer.GetTerrainColumnAdmissionLimit();
        const glm::ivec3 home(-3, 0, 2);
        const glm::ivec3 first = home * CHUNK_SIZE;
        const auto edit = first + glm::ivec3(CHUNK_SIZE - 1, 0, CHUNK_SIZE - 1);
        world.BlockWorld.SetBlock(edit, 9);
        for (size_t i = 0; i < limit - 1; ++i)
          world.BlockWorld.SetBlock({(100 + static_cast<int>(i)) * CHUNK_SIZE, 0, 0}, 8);
        const auto &chunks = world.BlockWorld.GetChunkManager();
        const auto previous_deadline = UFrameDeadline::Get();
        UFrameDeadline::Get().BeginFrame(0);
        streamer.EnsureDataColumns({home}, 1);
        UFrameDeadline::Get() = previous_deadline;
        const bool local = generator != ProceduralGenerator::Overworld;
        require(chunks.GetResidentTerrainColumnCount() == limit && world.BlockWorld.GetBlock(edit) == 9 &&
                    world.BlockWorld.GetBlock(first) == (local ? BlockId(7) : BLOCK_AIR),
                "real local generation continues at capacity and feature-capable generation waits");
        const auto mode = generator == ProceduralGenerator::Flat ? "Flat" : local ? "LegacyHash" : "Overworld";
        const auto *pipeline = dynamic_cast<const UComposableWorldGenerator *>(world.WorldGen.get());
        require(pipeline, "discover the initialized composable generator");
        const auto footprint = GetWorldGenWriteExtents(*pipeline);
        require(footprint.has_value(), "bound the direct write domain of the initialized generator");
        const auto synchronous_columns = footprint->synchronous_sample.MaxSampleColumns();
        const auto worker_columns = footprint->worker_sample.AlignedChunkColumns();
        require(!local || (synchronous_columns == 1 && worker_columns == 1),
                "local generator estimates agree with its single-column write domain");
        extents.push_back({{"mode", mode}, {"synchronous_columns_upper", synchronous_columns},
                           {"worker_columns_upper", worker_columns}});
        Json row = {{"mode", mode}, {"terrain_limit", limit}, {"wrote_resident_sample", local}};
        if (local)
        {
          UPipelineChunkPopulator populator(*world.BlockRegistry, nullptr, {});
          UChunkGenerationRegistry tokens;
          UChunkLoadScheduler scheduler(populator, tokens);
          require(scheduler.RequestLoad(home, 1, settings), "register local generation with its real scheduler");
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
          int started = 0;
          while (!started && std::chrono::steady_clock::now() < deadline)
          {
            started = scheduler.StartQueuedGenerationWorkers(1);
            if (!started)
              std::this_thread::yield();
          }
          require(started == 1 && scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),
                  "local worker produces its real buffer under the normal budget");
          UBlockWorld output;
          output.SetVerticalProfile(settings.GetVerticalProfile());
          scheduler.Tick(output, 1, 0);
          const auto &destination = output.GetChunkManager();
          require(scheduler.IsCommitted(home) && destination.GetResidentTerrainColumnCount() == 1 &&
                      destination.HasResidentTerrainColumn(home) && output.GetBlock(first) == 7,
                  "real local worker output owns exactly one horizontal column");
          row["worker_output_columns"] = destination.GetResidentTerrainColumnCount();
        }
        cases.push_back(std::move(row));
      }
      report["synchronous_generation_residency"] = {{"status", "PASS"}, {"cases", cases}};
      report["generation_write_extents"] = {{"status", "PASS"}, {"cases", extents}};
    });
    runIndependent(__LINE__, [&] {
      const auto folder = root / "cooperative-terrain";
      const auto directory = folder / "chunks";
      fs::create_directories(directory);
      const glm::ivec3 inside(-1, 0, -2), outside(8, 0, -7);
      const glm::ivec3 edit(4, 15, 5);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition bedrock, stone, grass;
      bedrock.Name = "bedrock";
      stone.Name = "stone";
      grass.Name = "grass";
      bedrock.Physics = stone.Physics = grass.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{7, bedrock}, {8, stone}, {9, grass}},
                              {{"bedrock", 7}, {"stone", 8}, {"grass", 9}});
      const auto make_world = [&](bool parallel) {
        auto world = std::make_unique<UWorld>(nullptr, nullptr);
        world->BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
        ProceduralSettings settings;
        settings.Generator = ProceduralGenerator::Flat;
        settings.MinHeight = 0;
        settings.MaxHeight = 15;
        settings.FlatSurfaceY = 3;
        settings.FillWater = false;
        settings.AsyncChunkGeneration = settings.AsyncChunkIo = parallel;
        world->SetProceduralSettings(settings);
        world->SetRenderDistanceChunks(1);
        world->PhysicsFlags.EnableCollisionReadinessGate = false;
        world->SetSpawnPoint({-1.0f, 3.0f, -17.0f});
        world->SetWorldFolderPath(folder.string());
        world->SetLightingRelightDeferred(true);
        return world;
      };
      const auto setup = make_world(false);
      UBlockWorld source;
      source.SetBlock(inside * CHUNK_SIZE + edit, 9);
      source.SetBlock(outside * CHUNK_SIZE + edit, 8);
      auto &storage = setup->GetChunkStorage();
      for (const auto key : {inside, outside})
        require(storage.SaveChunk(key, *source.GetChunkManager().GetChunk(key), folder.string(),
                                  *setup->BlockRegistry), "save actual legacy terrain slice");
      storage.SetWriteFormat(ChunkWriteFormat::Json);
      require(storage.SaveChunk(inside, *source.GetChunkManager().GetChunk(inside), folder.string(),
                                *setup->BlockRegistry), "write alternate format of the same signed slice");
      std::ofstream(directory / "ignored.txt") << "cooperative scan fixture";

      UWorldCooperativeSession scan;
      scan.BeginLoad(*setup, folder.string());
      scan.ChunkScanCursor = fs::directory_iterator(directory);
      int scan_batches = 0;
      bool scan_done = false;
      for (; scan_batches < 5 && !scan_done;)
      {
        ++scan_batches;
        scan_done = scan.ScanChunkFilesBatch(0);
      }
      auto candidates = scan.ChunkFiles;
      std::sort(candidates.begin(), candidates.end());
      require(scan_done && scan_batches == 4 && candidates.size() == 3 &&
                  std::adjacent_find(candidates.begin(), candidates.end()) == candidates.end(),
              "one-entry batches visit the complete directory without repeated or ignored paths");
      scan.ChunkScanCursor = fs::directory_iterator(directory);
      require(!scan.ScanChunkFilesBatch(0), "a fresh cooperative scan still has unread entries");
      scan.Cancel();
      require(scan.ChunkScanCursor == fs::directory_iterator{} && scan.ChunkFiles.capacity() == 0,
              "cancellation releases the directory cursor and candidate paths");
      scan.BeginLoad(*setup, folder.string());
      require(scan.ChunkFiles.empty() && scan.ChunkScanCursor == fs::directory_iterator{},
              "a replacement session starts with an empty directory plan");
      scan.CurrentPhase = UWorldCooperativeSession::Phase::ScanChunks;
      Progress scan_progress;
      for (int attempt = 0; attempt < 4 && scan.CurrentPhase == UWorldCooperativeSession::Phase::ScanChunks; ++attempt)
        scan.Tick(*setup, scan_progress, 1);
      require(scan.CurrentPhase == UWorldCooperativeSession::Phase::LoadChunks && scan.ChunkFiles == candidates,
              "the normal scan phase publishes the same sorted file list and advances to loading");

      Json cases = Json::array();
      for (const bool parallel : {false, true})
      {
        auto world = make_world(parallel);
        UWorldCooperativeSession op;
        Progress progress;
        op.BeginLoad(*world, folder.string());
        op.ChunkFiles = candidates;
        const auto legacy = op.GetTerrainColumnBounds(std::nullopt);
        op.HandlePhaseLoadChunks(*world, progress, 8);
        auto &chunks = world->BlockWorld.GetChunkManager();
        require(*legacy.CombinedUpper(parallel) == 3 && op.ChunkFilesRead == 3 &&
                    chunks.GetResidentTerrainColumnCount() == 2 && op.ChunkFiles.capacity() == 0 &&
                    op.GetTerrainColumnBounds(std::nullopt).legacy_file_candidates == 3,
                "legacy loading commits two columns, releases all paths and retains the source count");

        op.InitGenerationGrid(*world, true);
        auto *generator = dynamic_cast<UComposableWorldGenerator *>(world->WorldGen.get());
        require(generator != nullptr, "use the current generation context for the cooperative bound");
        const auto extents = GetWorldGenWriteExtents(*generator);
        // Count direct terrain ownership here. A visual warmup has its own
        // smoke run and does not participate in this isolated generation plan.
        generator->GetContext().OnColumnMeshDirty = {};
        const auto planned = op.GetTerrainColumnBounds(extents);
        const auto &generated = parallel ? planned.worker : planned.synchronous;
        require(generated && generated->Count() == 49 && *planned.CombinedUpper(parallel) == 52,
                "a signed Flat patch and the legacy file candidates compose to an upper bound of 52");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!(parallel ? op.AdvanceParallelGeneration(*world, 64) : op.AdvanceGeneration(*world, 2048)))
        {
          if (std::chrono::steady_clock::now() >= deadline)
          {
            const auto pool = op.GetGenerationPoolDomain();
            report["cooperative_timeout"] = {{"parallel", parallel}, {"generated", op.Gen.GenDoneColumns},
                  {"total", op.Gen.GenTotalColumns}, {"pool_pending", pool.pending}, {"pool_active", pool.active}};
            require(false, "cooperative generation must retire within ten seconds");
          }
          std::this_thread::yield();
        }
        size_t actual_generated_domain = 0;
        chunks.ForEachTerrainDataColumn([&](const glm::ivec3 &key) {
          actual_generated_domain += generated->Contains(key.x, key.z);
        });
        require(actual_generated_domain == 49 && chunks.GetResidentTerrainColumnCount() == 50 &&
                    world->BlockWorld.GetBlock(inside * CHUNK_SIZE + edit) == 9 &&
                    world->BlockWorld.GetBlock(outside * CHUNK_SIZE + edit) == 8,
                "the overlap is counted once and both saved edits survive real generation");

        auto spatial_world = make_world(parallel);
        UWorldCooperativeSession spatial;
        spatial.BeginLoad(*spatial_world, folder.string());
        spatial_world->HasPersistedSave = true;
        spatial.Spatial.SpatialStreamingLoad = true;
        spatial.Spatial.SpatialCenter = inside;
        spatial.Spatial.SpatialRadius = 2;
        spatial.HandlePhaseLoadChunks(*spatial_world, progress, 8);
        require(spatial.Spatial.SpatialColumnQueue.size() == 25, "spatial disk plan enumerates its signed square");
        const auto disk_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (spatial.CurrentPhase == UWorldCooperativeSession::Phase::SpatialChunks)
        {
          spatial.HandlePhaseSpatialChunks(*spatial_world, progress, 8);
          require(std::chrono::steady_clock::now() < disk_deadline, "spatial disk plan must retire within ten seconds");
          std::this_thread::yield();
        }
        const auto &spatial_chunks = spatial_world->BlockWorld.GetChunkManager();
        require(spatial_chunks.GetResidentTerrainColumnCount() == 1 &&
                    spatial_chunks.HasResidentTerrainColumn(inside) && !spatial_chunks.HasResidentTerrainColumn(outside),
                "the spatial path reads the in-range edit and leaves the out-of-range column on disk");
        spatial.InitGenerationGrid(*spatial_world, true);
        const auto overlapping = spatial.GetTerrainColumnBounds(extents);
        const auto unknown = spatial.GetTerrainColumnBounds(std::nullopt);
        const WorldGenWriteExtent wide{-34, 24, -16, 20};
        const auto widened = spatial.GetTerrainColumnBounds(WorldGenWriteExtents{wide, wide});
        require(overlapping.spatial_disk.Count() == 25 && *overlapping.CombinedUpper(parallel) == 49 &&
                    !unknown.CombinedUpper(parallel) && unknown.spatial_disk.Count() == 25 &&
                    widened.synchronous->Count() == 110 && widened.worker->Count() == 120 &&
                    *widened.CombinedUpper(false) == 110 && *widened.CombinedUpper(true) == 120,
                "subtract the real overlap and expand the signed worker grid before applying its offsets");
        cases.push_back({{"parallel", parallel}, {"legacy_candidates", 3}, {"legacy_columns", 2},
                         {"flat_generation_upper", 49}, {"legacy_plus_flat_upper", 52},
                         {"legacy_plus_flat_observed", 50}, {"spatial_disk_upper", 25},
                         {"spatial_disk_observed", 1}, {"spatial_plus_flat_upper", 49},
                         {"wide_synchronous_upper", 110}, {"wide_worker_upper", 120}});
      }
      report["cooperative_terrain_bounds"] = {{"status", "PASS"}, {"scan_batches", scan_batches},
          {"scan_cancelled_cursor_released", true}, {"candidate_paths_released", true},
          {"scope", "Physical terrain writes with the isolated direct mesh observer detached"}, {"cases", cases}};
    });
    runIndependent(__LINE__, [&] {
      UObjectLibrary objects;
      auto owner = std::make_unique<UWorld>(nullptr, nullptr);
      auto &world = *owner;
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition bedrock, stone, grass, water;
      bedrock.Name = "bedrock";
      stone.Name = "stone";
      grass.Name = "grass";
      water.Name = "water";
      bedrock.Physics = stone.Physics = grass.Physics = BlockPhysicsProfile::Solid();
      water.Physics = BlockPhysicsProfile::FromPreset("water");
      definitions->ReplaceAll({{7, bedrock}, {8, stone}, {9, grass}, {10, water}},
                              {{"bedrock", 7}, {"stone", 8}, {"grass", 9}, {"water", 10}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      const auto object_dir = root / "direct-edit-objects";
      fs::create_directories(object_dir);
      std::ofstream(object_dir / "cross_edit.json") << R"({"anchor":[5,0,-3],"blocks":[{"dx":5,"dy":0,"dz":-3,"type":"stone"},{"dx":21,"dy":0,"dz":-3,"type":"stone"},{"dx":21,"dy":1,"dz":-3,"type":"grass"},{"dx":5,"dy":0,"dz":-19,"type":"stone"}]})";
      std::ofstream(object_dir / "local_edit.json") << R"({"blocks":[{"dx":0,"dy":0,"dz":0,"type":"stone"},{"dx":0,"dy":1,"dz":0,"type":"grass"}]})";
      objects.Load(object_dir.string(), *world.BlockRegistry);
      world.ObjectLibrary = &objects;
      ProceduralSettings settings;
      settings.Generator = ProceduralGenerator::Flat;
      settings.MinHeight = 0;
      settings.MaxHeight = 31;
      settings.FillWater = false;
      settings.EnableCaves = false;
      settings.AsyncChunkIo = false;
      settings.AsyncChunkGeneration = false;
      world.PhysicsFlags.EnableFluids = false;
      world.SetProceduralSettings(settings);
      world.SetLightingRelightDeferred(true);
      world.Streaming->InitStreamerCallbacks(world);
      auto &streamer = *world.Streaming->GetStreamer();
      streamer.SetKeepPrefetchMargin(0);
      streamer.SetRenderDistance(1);
      streamer.SetRequiredDataDomain({0, 0, 0}, 0);
      const auto limit = streamer.GetTerrainColumnAdmissionLimit();
      const glm::ivec3 anchor(-48, 4, -32);
      const glm::ivec3 edit_above = anchor + glm::ivec3(1, 16, 1);
      const glm::ivec3 cold_add(-120, 4, -80), cold_replace(-136, 4, -96);
      const glm::ivec3 cold_fluid(-152, 4, -112);
      const glm::ivec3 east = anchor + glm::ivec3(CHUNK_SIZE, 0, 0);
      const glm::ivec3 north = anchor + glm::ivec3(0, 0, -CHUNK_SIZE);
      const glm::ivec3 above_east = east + glm::ivec3(0, 1, 0);
      world.BlockWorld.SetBlock({anchor.x, 0, anchor.z}, 8);
      for (size_t i = 0; i < limit - 1; ++i)
        world.BlockWorld.SetBlock({(100 + static_cast<int>(i)) * CHUNK_SIZE, 0, 0}, 8);
      auto &chunks = world.BlockWorld.GetChunkManager();
      const auto dirty_before_refusal = world.ModifiedChunks.size();
      require(!world.AddObject("stone", glm::vec3(cold_add)) && !world.ReplaceBlockAt(cold_replace, "grass") &&
                  !world.PlaceObject("cross_edit", anchor) && chunks.GetResidentTerrainColumnCount() == limit &&
                  world.ModifiedChunks.size() == dirty_before_refusal && world.BlockWorld.IsAir(anchor),
              "a full streaming domain refuses cold edits before world or dirty-state mutation");
      const auto resident_fluid = anchor + glm::ivec3(2, 0, 2);
      const auto ground = UChunkManager::WorldToChunk(anchor);
      require(!world.BlockWorld.AdmitsTerrainColumnWrite(ground) &&
                  !world.AddObject("water", glm::vec3(resident_fluid)) &&
                  world.BlockWorld.IsAir(resident_fluid) && world.ModifiedChunks.size() == dirty_before_refusal &&
                  chunks.GetResidentTerrainColumnCount() == limit,
              "an isolated resident fragment cannot receive fluid, even in an allocated slice");
      // A resident chunk alone is not a complete terrain column. Supply the
      // physical base for every XZ cell, keeping the upper slice absent.
      for (int dx = 0; dx < CHUNK_SIZE; ++dx)
        for (int dz = 0; dz < CHUNK_SIZE; ++dz)
          world.BlockWorld.SetBlock({ground.x * CHUNK_SIZE + dx, 0, ground.z * CHUNK_SIZE + dz}, 8);
      streamer.InvalidateTerrainSliceEvidence(ground);
      require(!chunks.HasChunk(UChunkManager::WorldToChunk(edit_above)) &&
                  chunks.GetResidentTerrainColumnCount() == limit,
              "completing the resident base preserves capacity and the missing upper slice");
      require(world.AddObject("stone", glm::vec3(edit_above)) &&
                  world.BlockWorld.GetBlock(edit_above) == 8,
              "resident solid placement admits a new vertical slice at capacity");
      require(world.ReplaceBlockAt(edit_above, "grass") && world.BlockWorld.GetBlock(edit_above) == 9,
              "resident replacement advances at capacity");
      const auto local_edit = anchor + glm::ivec3(3, 0, 3);
      require(world.PlaceObject("local_edit", local_edit) && world.BlockWorld.GetBlock(local_edit) == 8 &&
                  world.BlockWorld.GetBlock(local_edit + glm::ivec3(0, 1, 0)) == 9,
              "resident prefab commits both voxels at capacity");
      require(world.BlockWorld.AdmitsTerrainColumnWrite(ground) &&
                  world.AddObject("water", glm::vec3(resident_fluid)) &&
                  world.BlockWorld.GetBlock(edit_above) == 9 && world.BlockWorld.GetBlock(resident_fluid) == 10 &&
                  chunks.GetResidentTerrainColumnCount() == limit,
              "resident liquid placement requires a complete column and preserves the new slice at capacity");

      chunks.RemoveChunk({100, 0, 0});
      require(!world.AddObject("water", glm::vec3(cold_fluid)) &&
                  world.AddObject("stone", glm::vec3(cold_add)) &&
                  chunks.GetResidentTerrainColumnCount() == limit,
              "liquid still requires a loaded slice and an ordinary new solid uses one available column");
      chunks.RemoveChunk({101, 0, 0});
      require(world.ReplaceBlockAt(cold_replace, "grass") && chunks.GetResidentTerrainColumnCount() == limit,
              "replacement succeeds when exactly one new column fits");
      chunks.RemoveChunk({102, 0, 0});
      const auto after_one = world.ModifiedChunks.size();
      require(!world.PlaceObject("cross_edit", anchor) && chunks.GetResidentTerrainColumnCount() == limit - 1 &&
                  world.ModifiedChunks.size() == after_one && world.BlockWorld.IsAir(anchor) &&
                  world.BlockWorld.IsAir(east) && world.BlockWorld.IsAir(north),
              "a two-column prefab is refused as a whole when only one column fits");
      chunks.RemoveChunk({103, 0, 0});
      require(world.PlaceObject("cross_edit", anchor) && chunks.GetResidentTerrainColumnCount() == limit &&
                  world.BlockWorld.GetBlock(anchor) == 8 && world.BlockWorld.GetBlock(east) == 8 &&
                  world.BlockWorld.GetBlock(north) == 8 && world.BlockWorld.GetBlock(above_east) == 9,
              "exact retry commits every voxel and charges each new signed XZ column once");
      world.SetStreamingEnabled(false);
      require(world.ReplaceBlockAt({1440, 4, 32}, "stone") && chunks.GetResidentTerrainColumnCount() == limit + 1,
              "the same cold write can create a column in an unstreamed world");
      world.SetStreamingEnabled(true);
      require(!world.ReplaceBlockAt({1456, 4, 32}, "stone") && world.DelBlockAt(anchor) &&
                  chunks.GetResidentTerrainColumnCount() == limit + 1,
              "returning to streaming preserves existing data and blocks new edit columns above capacity");
      world.ObjectLibrary = nullptr;
      report["direct_edit_residency"] = {{"status", "PASS"}, {"terrain_limit", limit},
          {"resident_fragment_fluid_refused", true}, {"resident_base_cells", CHUNK_SIZE * CHUNK_SIZE},
          {"resident_paths_at_capacity", true}, {"new_solid_columns", 1}, {"new_replacement_columns", 1},
          {"new_prefab_columns", 2}, {"prefab_required_voxels", 4}, {"prefab_writes_on_refusal", 0},
          {"unstreamed_columns", limit + 1}, {"over_limit_cold_refused", true}};
    });
    runIndependent(__LINE__, [&] {
      auto owner = std::make_unique<UWorld>(nullptr, nullptr);
      auto &world = *owner;
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, water, lava;
      stone.Name = "stone";
      water.Name = "water";
      lava.Name = "lava";
      stone.Physics = BlockPhysicsProfile::Solid();
      water.Physics = BlockPhysicsProfile::FromPreset("water");
      lava.Physics = BlockPhysicsProfile::FromPreset("lava");
      definitions->ReplaceAll({{8, stone}, {10, water}, {11, lava}},
                              {{"stone", 8}, {"water", 10}, {"lava", 11}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.Collision.SetBlockRegistry(world.BlockRegistry.get());
      PhysicsFeatureFlags flags;
      flags.EnableMaterialRules = true;
      flags.EnableCollisionBroadphase = true;
      world.SetPhysicsProfile(PhysicsProfile::Standard);
      world.SetPhysicsFeatureFlags(flags);

      ProceduralSettings settings;
      settings.Generator = ProceduralGenerator::Flat;
      settings.MinHeight = 0;
      settings.MaxHeight = CHUNK_SIZE - 1;
      settings.FillWater = false;
      settings.AsyncChunkIo = false;
      settings.AsyncChunkGeneration = false;
      settings.AsyncRelight = false;
      world.SetProceduralSettings(settings);
      world.Streaming->InitStreamerCallbacks(world);
      auto &streamer = *world.Streaming->GetStreamer();
      streamer.SetKeepPrefetchMargin(0);
      streamer.SetRenderDistance(1);
      streamer.SetRequiredDataDomain({0, 0, 0}, 0);
      const auto limit = streamer.GetTerrainColumnAdmissionLimit();
      require(limit == 50, "material reaction fixture uses the configured terrain limit");

      const auto folder = root / "physics-material-residency";
      fs::create_directories(folder / "chunks");
      world.SetWorldFolderPath(folder.string());
      const glm::ivec3 water_pos(0, 5, -1), lava_pos(-1, 5, 0);
      const glm::ivec3 contact(-1, 5, -1), other(0, 5, 0);
      const auto target = UChunkManager::WorldToChunk(contact);
      world.BlockWorld.SetBlock(water_pos, 10);
      world.BlockWorld.SetBlock(lava_pos, 11);
      auto &chunks = world.BlockWorld.GetChunkManager();
      for (size_t i = 0; i < limit - 2; ++i)
        chunks.EnsureChunk({100 + static_cast<int>(i), 0, 0});

      const auto publish_water_change = [&] {
        world.PublishBlockPhysicsEvent(water_pos);
        world.BlockPhysicsService->TickBlockPhysics(world);
      };
      publish_water_change();
      require(chunks.GetResidentTerrainColumnCount() == limit && world.ModifiedChunks.empty() &&
                  world.BlockWorld.QueryBlock(contact).IsUnloaded() &&
                  world.BlockWorld.QueryBlock(other).IsUnloaded(),
              "a block event never creates either unloaded material contact at capacity");

      chunks.RemoveChunk({100, 0, 0});
      auto &storage = world.GetChunkStorage();
      auto &registry = *world.BlockRegistry;
      require(storage.SaveChunk(target, UChunk(target), folder.string(), registry) &&
                  storage.LoadChunk(target, world.BlockWorld, folder.string(), registry) == 0 &&
                  chunks.HasLoadedAirSlice(target) && !chunks.HasChunk(target) &&
                  chunks.GetResidentTerrainColumnCount() == limit,
              "load a real decoded AIR slice using the one available terrain column");
      const CollisionVolume contact_volume{BlockCenter(contact), glm::vec3(0.25f)};
      require(!world.Collision.CheckBlockCollisionVolume(contact_volume), "contact is initially clear");

      const PhysicsBudgets budgets;
      auto pressure = budgets;
      pressure.BlockEventsPerTickMax = 1;
      pressure.BlockQueueHardLimit = 1;
      world.SetPhysicsBudgets(pressure);
      auto &physics = *world.BlockPhysicsService;
      const glm::ivec3 unrelated(-15, 5, 15);
      world.PublishBlockPhysicsEvent(water_pos);
      world.PublishBlockPhysicsEvent(unrelated);
      const auto &block_stats = physics.GetBlockQueueStats();
      require(block_stats.Purged == 1 && block_stats.Depth == 1 &&
                  physics.GetDeferredBlockSectionCount() == 1,
              "a live material event is displaced under actual block queue pressure");
      int completed_tick = 0;
      for (int tick = 1; tick <= 8; ++tick)
      {
        physics.TickBlockPhysics(world);
        if (world.BlockWorld.GetBlock(contact) == 8)
        {
          completed_tick = tick;
          break;
        }
        world.PublishBlockPhysicsEvent(unrelated);
      }
      report["displaced_block_material"] = {{"purged", block_stats.Purged},
          {"completed_tick", completed_tick}, {"pressure_limit", 1}};
      require(completed_tick > 1,
              "displaced material work resumes automatically under sustained block queue pressure");
      world.SetPhysicsBudgets(budgets);
      require(world.BlockWorld.QueryBlock(contact).id == 8 && chunks.HasChunk(target) &&
                  !chunks.HasLoadedAirSlice(target) && chunks.GetResidentTerrainColumnCount() == limit &&
                  world.BlockWorld.QueryBlock(other).IsUnloaded() &&
                  world.ModifiedChunks.size() == 1 && world.ModifiedChunks.count(target) == 1,
              "the recovered event changes only the loaded contact and marks its owner for saving");

      auto stopped_budgets = budgets;
      stopped_budgets.VisualRemeshPerTickMax = 0;
      stopped_budgets.CollisionRebuildPerTickMax = 0;
      world.SetPhysicsBudgets(stopped_budgets);
      world.ChunkDirtyService->DrainRebuildQueues(world);
      const auto &telemetry = world.GetPhysicsTelemetry();
      require(telemetry.VisualRemeshBacklog > 0 && telemetry.CollisionRebuildBacklog > 0,
              "both rebuild queues retain the reaction until work can be served");
      world.SetPhysicsBudgets(budgets);
      const auto old_mesh_revision = world.MeshService->GetChunkMeshRevision(target);
      world.ChunkDirtyService->DrainRebuildQueues(world);
      require(world.MeshService->GetChunkMeshRevision(target) > old_mesh_revision &&
                  telemetry.VisualRemeshBacklog == 0 && telemetry.CollisionRebuildBacklog == 0 &&
                  world.Collision.CheckBlockCollisionVolume(contact_volume) &&
                  world.ModifiedChunks.size() == 1 && world.ModifiedChunks.count(target) == 1,
              "the reaction rebuilds mesh and collision without creating neighbor save obligations");
      UBlockWorld reloaded;
      reloaded.SetVerticalProfile(settings.GetVerticalProfile());
      require(world.Persistence->TrySaveTerrainColumnForUnload(world, target) &&
                  world.ModifiedChunks.empty() &&
                  storage.LoadChunk(target, reloaded, folder.string(), registry) == 1 &&
                  reloaded.GetBlock(contact) == 8,
              "normal unload save acknowledges the reaction and a fresh read recovers the stone");
      report["physics_material_residency"] = {{"status", "PASS"}, {"terrain_limit", limit},
          {"cold_contacts_refused", 2}, {"decoded_air_materialized", true},
          {"new_columns_from_reaction", 0}, {"adjacent_save_obligations", 0},
          {"mesh_revision_advanced", true}, {"collision_rebuilt", true},
          {"unload_save_acknowledged", true}, {"fresh_disk_read", true}};

      physics.ResetRuntimeState();
      world.SetPhysicsBudgets(pressure);
      world.BlockWorld.SetBlock(contact, BLOCK_AIR);
      const auto source = UChunkManager::WorldToChunk(water_pos);
      const auto source_incarnation = chunks.GetSectionLightField(source)->GetIncarnation();
      require(storage.SaveChunk(source, *chunks.GetChunk(source), folder.string(), registry),
              "save the material source for the retirement and reload control");
      world.PublishBlockPhysicsEvent(water_pos);
      world.PublishBlockPhysicsEvent(unrelated);
      require(physics.GetDeferredBlockSectionCount() == 1, "old source owns one deferred record");
      chunks.RemoveChunk(source);
      const bool retired = physics.GetDeferredBlockSectionCount() == 0;
      require(retired && storage.LoadChunk(source, world.BlockWorld, folder.string(), registry) == 1 &&
                  chunks.GetSectionLightField(source)->GetIncarnation() != source_incarnation,
              "actual terrain removal retires the old record before a fresh disk load");
      physics.TickBlockPhysics(world);
      physics.TickBlockPhysics(world);
      const bool stale_ignored = world.BlockWorld.QueryBlock(contact).IsAir();

      auto paused = pressure;
      paused.BlockQueueHardLimit = 0;
      paused.BlockEventsPerTickMax = 0;
      world.SetPhysicsBudgets(paused);
      for (int duplicate = 0; duplicate < 12; ++duplicate)
        world.PublishBlockPhysicsEvent(water_pos);
      physics.TickBlockPhysics(world);
      const bool retained_once = physics.GetDeferredBlockSectionCount() == 1 &&
          block_stats.Depth == 0 && world.BlockWorld.QueryBlock(contact).IsAir();
      world.SetPhysicsBudgets(budgets);
      physics.TickBlockPhysics(world);
      const bool fresh_completed = world.BlockWorld.GetBlock(contact) == 8 &&
          physics.GetDeferredBlockSectionCount() == 0;
      require(stale_ignored && retained_once && fresh_completed,
              "a fresh source coalesces while paused and runs after service resumes");

      world.SetPhysicsBudgets(paused);
      world.PublishBlockPhysicsEvent(water_pos);
      require(physics.GetDeferredBlockSectionCount() == 1, "world reset fixture owns deferred work");
      world.BlockWorld.Clear();
      const bool world_retired = physics.GetDeferredBlockSectionCount() == 0 && block_stats.Depth == 0;
      require(world_retired, "world terrain clear retires active and deferred block work");
      report["displaced_block_lifecycle"] = {{"removed", retired}, {"stale_ignored", stale_ignored},
          {"paused_coalesced", retained_once}, {"fresh_completed", fresh_completed},
          {"world_retired", world_retired}};
    });
    runIndependent(__LINE__, [&] {
      struct RestoreDeadline
      {
        UFrameDeadline saved = UFrameDeadline::Get();
        ~RestoreDeadline() { UFrameDeadline::Get() = saved; }
      } restore_deadline;
      UWorld world(nullptr, nullptr);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, sand, water, lava;
      stone.Name = "stone";
      sand.Name = "sand";
      water.Name = "water";
      lava.Name = "lava";
      stone.Physics = BlockPhysicsProfile::Solid();
      sand.Physics = BlockPhysicsProfile::Solid();
      sand.Physics.Falling = true;
      water.Physics = BlockPhysicsProfile::FromPreset("water");
      lava.Physics = BlockPhysicsProfile::FromPreset("lava");
      definitions->ReplaceAll({{8, stone}, {9, sand}, {10, water}, {11, lava}},
                              {{"stone", 8}, {"sand", 9}, {"water", 10}, {"lava", 11}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.Collision.SetBlockRegistry(world.BlockRegistry.get());
      world.SetPhysicsProfile(PhysicsProfile::Standard);
      PhysicsFeatureFlags flags;
      flags.EnableFalling = true;
      flags.FallingShadowMode = false;
      flags.EnableMaterialRules = true;
      world.SetPhysicsFeatureFlags(flags);
      ProceduralSettings settings;
      settings.Generator = ProceduralGenerator::Flat;
      settings.MinHeight = -64;
      settings.MaxHeight = -1;
      settings.FillWater = false;
      settings.AsyncChunkIo = false;
      settings.AsyncChunkGeneration = false;
      settings.AsyncRelight = false;
      world.SetProceduralSettings(settings);
      const auto folder = root / "block-displacement-terrain-boundaries";
      fs::create_directories(folder / "chunks");
      world.SetWorldFolderPath(folder.string());
      world.Streaming->InitStreamerCallbacks(world);
      auto &streamer = *world.Streaming->GetStreamer();
      streamer.SetKeepPrefetchMargin(0);
      streamer.SetRenderDistance(1);
      streamer.SetKeepRenderDistance(1);
      streamer.SetRequiredDataDomain({0, 0, 0}, 0);
      streamer.SetMaxLoadOpsPerFrame(4);
      streamer.SetMaxUnloadOpsPerFrame(8);
      world.MovementDiag.feetChunk = {0, -2, 0};
      auto &physics = *world.BlockPhysicsService;
      auto &terrain = world.BlockWorld;
      auto &chunks = terrain.GetChunkManager();
      auto &storage = world.GetChunkStorage();
      const glm::ivec3 sand_cell(3, -32, 3), landing(3, -33, 3), filler(12, -40, 12);
      terrain.SetBlock(sand_cell, 9);
      terrain.SetBlock(landing + glm::ivec3(0, -1, 0), 8);
      terrain.SetBlock(filler, 8);
      PhysicsBudgets pressure;
      pressure.BlockQueueHardLimit = 1;
      pressure.BlockEventsPerTickMax = 1;
      pressure.FallingEventsPerTickMax = 0;
      world.SetPhysicsBudgets(pressure);
      world.TrySeedFallingAt(sand_cell);
      world.PublishBlockPhysicsEvent(filler);
      require(physics.GetBlockQueueStats().Purged == 1 &&
                  physics.GetDeferredBlockSectionCount() == 1 && terrain.QueryBlock(landing).IsAir(),
              "signed falling fixture displaces an eligible support check");
      physics.TickBlockPhysics(world);
      world.PublishBlockPhysicsEvent(filler);
      physics.TickBlockPhysics(world);
      const bool falling_held = physics.GetDeferredBlockSectionCount() == 1 &&
          terrain.GetBlock(sand_cell) == 9 && terrain.QueryBlock(landing).IsAir();
      pressure.FallingEventsPerTickMax = 1;
      world.SetPhysicsBudgets(pressure);
      int falling_pass = 0;
      for (int pass = 1; pass <= 6 && !falling_pass; ++pass)
      {
        physics.TickBlockPhysics(world);
        if (terrain.GetBlock(landing) == 9)
          falling_pass = pass;
        else
          world.PublishBlockPhysicsEvent(filler);
      }
      const auto upper = UChunkManager::WorldToChunk(sand_cell);
      const auto lower = UChunkManager::WorldToChunk(landing);
      const bool both_dirty = upper != lower && world.ModifiedChunks.size() == 2 &&
          world.ModifiedChunks.count(upper) == 1 && world.ModifiedChunks.count(lower) == 1;
      report["displaced_falling_boundary"] = {{"held_at_zero", falling_held},
          {"passes_after_resume", falling_pass}, {"both_sections_dirty", both_dirty},
          {"upper_cy", upper.y}, {"lower_cy", lower.y}};

      physics.ResetRuntimeState();
      world.ModifiedChunks.clear();
      const glm::ivec3 cold_cell(-112, -40, 3), contact(-113, -40, 3);
      const auto section = UChunkManager::WorldToChunk(contact);
      const auto cold_section = UChunkManager::WorldToChunk(cold_cell);
      const glm::ivec3 ground(section.x, 0, section.z);
      for (int cy = -4; cy <= -1; ++cy)
      {
        const glm::ivec3 slice(section.x, cy, section.z);
        UChunk frame(slice);
        if (slice == section)
        {
          const auto water_cell = UChunkManager::WorldToLocal(contact + glm::ivec3(-1, 0, 0));
          const auto lava_cell = UChunkManager::WorldToLocal(contact + glm::ivec3(0, 0, 1));
          frame.SetBlockLocal(water_cell, 10);
          frame.SetBlockLocal(lava_cell, 11);
          frame.SetFluidLocal(water_cell, FluidCellState::Source().WithKind(FluidKind::Water));
          frame.SetFluidLocal(lava_cell, FluidCellState::Source().WithKind(FluidKind::Lava));
        }
        require(storage.SaveChunk(slice, frame, folder.string(), *world.BlockRegistry),
                "write every section of the boundary column in the normal save format");
      }
      require(streamer.EnsureChunkLoaded(ground, true) && chunks.HasChunk(section) &&
                  IsTerrainChunkComplete(terrain, ground, settings.MaxHeight,
                                         kNoTerrainChunkSlice, settings.MinHeight),
              "save veto fixture starts from a complete column loaded through the streamer");
      auto &column_io = *world.Persistence;
      const glm::ivec2 cold_key(ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE);
      column_io.DeferFarRelightColumn({ground.x, ground.z}, -48, -33, false, "save_veto_relight");
      const bool light_before_unload = column_io.GetTerrainColumnRelightQueueInfo(cold_key).deferred_far;
      const auto incarnation = chunks.GetChunk(section)->GetIncarnation();
      world.PublishBlockPhysicsEvent(cold_cell);
      world.PublishBlockPhysicsEvent(filler);
      require(physics.GetBlockQueueStats().Purged == 1 &&
                  physics.GetDeferredBlockSectionCount() == 1 && terrain.QueryBlock(cold_cell).IsUnloaded(),
              "deferred boundary check belongs to an adjacent loaded section");

      const auto unload = [&]
      {
        UFrameDeadline::Get().BeginFrame(5000);
        streamer.UnloadPass(filler, BlockCenter(filler), PlayerCapsule{});
      };
      storage.MarkColumnSavePending(ground);
      unload();
      const auto vetoes = streamer.GetLastFrameStats().unloadVetoesThisFrame;
      const bool veto_retained = vetoes == 1 && chunks.HasChunk(section) &&
          chunks.GetChunk(section)->GetIncarnation() == incarnation &&
          physics.GetDeferredBlockSectionCount() == 1;
      const bool light_held_at_veto = column_io.GetTerrainColumnRelightQueueInfo(cold_key).deferred_far;
      physics.TickBlockPhysics(world);
      physics.TickBlockPhysics(world);
      const bool reacted_while_vetoed = storage.IsColumnSavePending(ground) &&
          terrain.GetBlock(contact) == 8 && world.ModifiedChunks.count(section) == 1 &&
          !chunks.HasLoadedTerrainSlice(cold_section);
      storage.ClearColumnSavePending(ground);
      for (int pass = 0; pass < 4 && chunks.HasLoadedTerrainSlice(section); ++pass)
        unload();
      const bool unloaded = !chunks.HasLoadedTerrainSlice(section) &&
          physics.GetDeferredBlockSectionCount() == 0;
      const bool light_retired_at_unload = !column_io.GetTerrainColumnRelightQueueInfo(cold_key).deferred_far;
      UBlockWorld cold_read;
      cold_read.SetVerticalProfile(settings.GetVerticalProfile());
      const bool saved_reaction = storage.LoadChunk(section, cold_read, folder.string(), *world.BlockRegistry) > 0 &&
          cold_read.GetBlock(contact) == 8 && world.ModifiedChunks.empty();
      report["displaced_boundary_save_veto"] = {{"save_vetoes", vetoes}, {"owner_retained", veto_retained},
          {"reacted_while_vetoed", reacted_while_vetoed}, {"unloaded", unloaded},
          {"saved_reaction", saved_reaction}, {"owner_cx", section.x}, {"cold_cx", cold_section.x}};
      report["relight_deferred_unload"] = {{"deferred_before_unload", light_before_unload},
          {"held_at_save_veto", light_held_at_veto}, {"retired_at_unload", light_retired_at_unload}};
      require(falling_held && falling_pass > 0 && both_dirty && veto_retained && reacted_while_vetoed &&
                  unloaded && saved_reaction,
              "displaced physics respects falling quota and survives the save veto at a cold face");
      require(light_before_unload && light_held_at_veto && light_retired_at_unload,
              "deferred relight follows the loaded column through save veto and unload");
    });
    runIndependent(__LINE__, [&] {
      struct RestoreDeadline
      {
        UFrameDeadline saved = UFrameDeadline::Get();
        ~RestoreDeadline() { UFrameDeadline::Get() = saved; }
      } restore_deadline;
      UWorld world(nullptr, nullptr);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      auto settings = world.GetRenderSettings();
      settings.Lighting = LightingMode::Full;
      settings.AsyncMeshing = false;
      world.SetRenderSettings(settings);
      world.ProceduralTemplate.MinHeight = -48;
      world.ProceduralTemplate.MaxHeight = 31;
      world.ProceduralTemplate.AsyncRelight = false;
      world.BlockWorld.SetVerticalProfile({-48, 31, -40});
      world.SetSpawnPoint({-24, -40, -40});
      world.BlockWorld.SetBlock({-24, -40, -40}, 8);
      world.BlockWorld.SetBlock({-24, 24, -40}, 8);
      auto &fifo = *world.Persistence;

      fifo.EnqueueTerrainColumnRelight(-32, -48, false, -48, -33, "column_origin", &world);
      fifo.EnqueueTerrainColumnRelight(-17, -33, true, 16, 31, "column_local_edit", &world);
      const bool promoted = fifo.PrioritizeTerrainColumnRelight({-18, -34});
      const auto merged = fifo.GetTerrainColumnRelightQueueInfo({-31, -47});
      const int alias_count = fifo.GetPendingTerrainColumnRelightCount();
      const bool exact = promoted && merged.keyed && merged.priority && merged.y_band_defined &&
          merged.min_world_y == -48 && merged.max_world_y == 31 && alias_count == 1;
      fifo.CancelTerrainColumnRelight({-31, -47});
      const int remaining = fifo.GetPendingTerrainColumnRelightCount();
      fifo.ClearPendingRelights("control_reset_before_capture");

      const glm::ivec2 column(-2, -3);
      const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
      const auto installed = [&]
      {
        return world.BlockWorld.HasCompleteLightSamplingCalculation({-2, -3, -3}, catalog) &&
            world.BlockWorld.HasCompleteLightSamplingCalculation({-2, 1, -3}, catalog);
      };
      const auto has_finalize_marker = [&]
      {
        const auto owner = world.PendingLightBeforeMesh.find(column);
        return owner != world.PendingLightBeforeMesh.end() && owner->second.last_finalize_epoch.has_value();
      };
      const auto capture_once = [&]
      {
        world.AdvanceStreamingFrameEpoch();
        UFrameDeadline::Get().BeginFrame(5000);
        fifo.DrainTerrainColumnRelights(world, 1);
      };
      world.NotePendingLightBeforeMesh({-2, 0, -3}, -48, 31, "relight_owner_control");
      fifo.EnqueueTerrainColumnRelight(-31, -47, false, -48, -33, "column_alias_low", &world);
      fifo.EnqueueTerrainColumnRelight(-17, -33, true, 16, 31, "column_alias_high", &world);
      fifo.EnqueueBoundaryDependencyRelight(world, -18, -34, -48, -33);
      for (int pass = 0; pass < 8 && !installed(); ++pass)
        capture_once();
      const bool solved = installed();
      const bool marker_owned = has_finalize_marker() && !world.ClearPendingLightBeforeMesh(column);
      fifo.CancelTerrainColumnRelight({-31, -47});
      const bool cancel_preserved_debt = !has_finalize_marker() && world.IsPendingLightBeforeMesh(column);
      fifo.EnqueueBoundaryDependencyRelight(world, -32, -48, -48, 31);
      capture_once();
      const bool marked_again = has_finalize_marker();
      fifo.ClearPendingRelights("control_reset_of_scheduling");
      const bool reset_preserved_debt = marked_again && !has_finalize_marker() && world.IsPendingLightBeforeMesh(column);

      for (int y : {-24, -8, 8})
        world.BlockWorld.SetBlock({-24, y, -40}, 8);
      fifo.EnqueueBoundaryDependencyRelight(world, -32, -48, -48, 31);
      for (int pass = 0; pass < 8 && !world.HasCurrentColumnLightCoverage(column, -48, 31); ++pass)
        capture_once();
      const bool completed = world.HasCurrentColumnLightCoverage(column, -48, 31) &&
          world.ClearPendingLightBeforeMesh(column) && !world.IsPendingLightBeforeMesh(column) && !has_finalize_marker();
      world.BlockWorld.SetBlock({-8, -40, -40}, 8);
      const glm::ivec2 before_replace(-1, -3);
      world.NotePendingLightBeforeMesh({before_replace.x, 0, before_replace.y}, -48, -33, "before_replace");
      const bool had_old_work = world.IsPendingLightBeforeMesh(before_replace);
      const bool replaced = world.TryAbandonTerrainForWorldReplace();
      const bool world_retired = had_old_work && replaced && world.PendingLightBeforeMesh.empty() &&
          world.PendingLightRepairScan.empty();
      report["relight_column_owner_bounds"] = {{"alias_count", alias_count}, {"promoted", promoted},
          {"exact_union", exact}, {"remaining_after_cancel", remaining}, {"installed", solved},
          {"marker_owned", marker_owned}, {"cancel_preserved_debt", cancel_preserved_debt},
          {"reset_preserved_debt", reset_preserved_debt}, {"completed", completed},
          {"world_retired", world_retired}};
      require(exact && remaining == 0 && solved && marker_owned && cancel_preserved_debt &&
                  reset_preserved_debt && completed && world_retired,
              "column aliases share the signed band and completed relight leaves no scheduling history");

      const glm::ivec2 waiting(-1, -3);
      world.NotePendingLightBeforeMesh({waiting.x, 0, waiting.y}, -48, -33, "waiting_without_terrain");
      constexpr int retired_count = 96;
      for (int i = 0; i < retired_count; ++i)
      {
        const glm::ivec2 retired(32 + i, -3);
        world.NotePendingLightBeforeMesh({retired.x, 0, retired.y}, -48, -33, "repair_scan_retirement");
        world.RetirePendingLightBeforeMesh(retired);
        world.ClearColumnEmergeState(retired);
      }
      const auto scan_after_retirement = world.PendingLightRepairScan.size();
      const auto live_after_retirement = world.GetPendingLightBeforeMeshCount();
      world.BlockWorld.SetBlock({-24, -40, -40}, 8);
      world.NotePendingLightBeforeMesh({column.x, 0, column.y}, -48, -33, "repair_scan_ready");
      world.RetirePendingLightBeforeMesh(waiting);
      world.NotePendingLightBeforeMesh({waiting.x, 0, waiting.y}, -48, -33, "repair_scan_reissued");
      const auto scan_with_ready = world.PendingLightRepairScan.size();
      const bool reissue_is_last = scan_with_ready == 2 &&
          world.PendingLightRepairScan.front() == column && world.PendingLightRepairScan.back() == waiting;
      world.RecoverPendingLightWork(1);
      const auto ready = fifo.GetTerrainColumnRelightQueueInfo(column * CHUNK_SIZE);
      const bool first_pass_admitted = ready.in_deque && ready.boundary_dependency &&
          ready.y_band_defined && ready.min_world_y == -48 && ready.max_world_y == -33;
      for (int pass = 0; pass < 4 && first_pass_admitted && world.IsPendingLightBeforeMesh(column); ++pass)
        capture_once();
      const bool ready_completed = world.HasCurrentColumnLightCoverage(column, -48, -33) &&
          !world.IsPendingLightBeforeMesh(column);
      const auto scan_after_completion = world.PendingLightRepairScan.size();
      const bool waiting_preserved = world.IsPendingLightBeforeMesh(waiting);
      world.RetirePendingLightBeforeMesh(waiting);
      const auto scan_after_all = world.PendingLightRepairScan.size();

      world.BlockWorld.SetBlock({-8, -40, -40}, 8);
      world.NotePendingLightBeforeMesh({waiting.x, 0, waiting.y}, -48, -33, "repair_scan_proven");
      const bool waits_for_reconcile = world.IsPendingLightBeforeMesh(waiting);
      world.GetLightingPipeline().RelightColumnWithFrontier(world.BlockWorld, *world.BlockRegistry,
          -16, -48, -48, -33, true, true, nullptr);
      const bool proof_installed = world.HasCurrentColumnLightCoverage(waiting, -48, -33);
      world.RecoverPendingLightWork(1);
      const bool scan_retired_proof = waits_for_reconcile && proof_installed &&
          !world.IsPendingLightBeforeMesh(waiting) && world.PendingLightRepairScan.empty() &&
          !fifo.IsTerrainColumnRelightQueued(waiting * CHUNK_SIZE);
      report["pending_light_scan_owners"] = {{"retired", retired_count}, {"live_after_retirement", live_after_retirement},
          {"scan_after_retirement", scan_after_retirement}, {"scan_with_ready", scan_with_ready},
          {"reissue_is_last", reissue_is_last}, {"first_pass_admitted", first_pass_admitted},
          {"ready_completed", ready_completed}, {"waiting_preserved", waiting_preserved},
          {"scan_after_completion", scan_after_completion}, {"scan_after_all", scan_after_all},
          {"scan_retired_proof", scan_retired_proof}};
      require(live_after_retirement == 1 && scan_after_retirement == 1 && reissue_is_last &&
                  first_pass_admitted && ready_completed && waiting_preserved &&
                  scan_after_completion == 1 && scan_after_all == 0 && scan_retired_proof,
              "repair scan visits only live ranges and serves new relight work after retirement churn");

      struct RestoreFifoCap
      {
        int saved = URuntimeTuning::Get().RelightFifoSoftCap;
        ~RestoreFifoCap() { URuntimeTuning::Get().RelightFifoSoftCap = saved; }
      } restore_fifo_cap;
      URuntimeTuning::Get().RelightFifoSoftCap = 96;
      fifo.ClearPendingRelights("deferred_transfer_control");
      fifo.TrimFarRelightFifoFarthest({0, 0, 0}, 96);
      for (int cx = 40; cx < 56; ++cx)
        fifo.EnqueueTerrainColumnRelight(cx * CHUNK_SIZE, 0, false, -48, -33, "deferred_transfer_pressure");

      const glm::ivec2 column_key = column * CHUNK_SIZE;
      for (int y : {-40, -24, -8, 8, 24})
        world.BlockWorld.SetBlock({-24, y, -40}, 8);
      fifo.EnqueueBoundaryDependencyRelight(world, column_key.x, column_key.y, -48, -33);
      const int pressure_admissions = fifo.AdmitDeferredFarRelightColumns(world, {0, 0, 0}, 4);
      const auto under_pressure = fifo.GetTerrainColumnRelightQueueInfo(column_key);
      const bool held_under_pressure = pressure_admissions == 0 && under_pressure.deferred_far &&
          !under_pressure.keyed && under_pressure.boundary_dependency && under_pressure.min_world_y == -48 &&
          under_pressure.max_world_y == -33;
      for (int cx = 40; cx < 56; ++cx)
        fifo.CancelTerrainColumnRelight({cx * CHUNK_SIZE, 0});

      fifo.EnqueueTerrainColumnRelight(column_key.x, column_key.y, false, 16, 31, "deferred_transfer_narrow");
      const auto narrow = fifo.GetTerrainColumnRelightQueueInfo(column_key);
      const bool had_narrow_successor = narrow.in_deque && narrow.deferred_far && narrow.min_world_y == 16 &&
          narrow.max_world_y == 31;
      fifo.AdmitDeferredFarRelightColumns(world, {0, 0, 0}, 4);
      const auto merged_transfer = fifo.GetTerrainColumnRelightQueueInfo(column_key);
      const bool transferred_exact = merged_transfer.in_deque && !merged_transfer.deferred_far &&
          merged_transfer.boundary_dependency && merged_transfer.min_world_y == -48 && merged_transfer.max_world_y == 31;
      for (int pass = 0; pass < 8 && !world.HasCurrentColumnLightCoverage(column, -48, 31); ++pass)
        capture_once();
      const bool installed_transfer = world.HasCurrentColumnLightCoverage(column, -48, 31);
      world.ClearPendingLightBeforeMesh(column);
      report["relight_deferred_transfer"] = {{"held_under_pressure", held_under_pressure},
          {"had_narrow_successor", had_narrow_successor}, {"transferred_exact", transferred_exact},
          {"installed_whole_band", installed_transfer}, {"queued_min_y", merged_transfer.min_world_y},
          {"queued_max_y", merged_transfer.max_world_y}};

      fifo.ClearPendingRelights("deferred_replacement_control");
      URuntimeTuning::Get().RelightFifoSoftCap = 1;
      fifo.TrimFarRelightFifoFarthest({100, 0, 100}, 1);
      const glm::ivec2 first_peer(-5, -3), second_peer(-4, -3);
      for (const auto key : {first_peer, second_peer})
      {
        world.BlockWorld.SetBlock({key.x * CHUNK_SIZE + 8, -40, key.y * CHUNK_SIZE + 8}, 8);
        fifo.DeferFarRelightColumn(key, -48, -33, false, "deferred_replacement_peer");
      }
      fifo.AdmitDeferredFarRelightColumns(world, {-4, 0, -3}, 4);
      const auto first = fifo.GetTerrainColumnRelightQueueInfo(first_peer * CHUNK_SIZE);
      const auto second = fifo.GetTerrainColumnRelightQueueInfo(second_peer * CHUNK_SIZE);
      const auto owns_band = [](const auto &entry)
      {
        return (entry.in_deque || entry.deferred_far) && entry.y_band_defined &&
            entry.min_world_y == -48 && entry.max_world_y == -33;
      };
      const bool replacement_preserved = owns_band(first) && owns_band(second) &&
          first.in_deque != second.in_deque && first.deferred_far != second.deferred_far;
      report["relight_deferred_replacement"] = {{"both_bands_retained", replacement_preserved},
          {"first_queued", first.in_deque}, {"first_deferred", first.deferred_far},
          {"second_queued", second.in_deque}, {"second_deferred", second.deferred_far}};
      require(held_under_pressure && had_narrow_successor && transferred_exact && installed_transfer && replacement_preserved,
              "deferred relight transfers its exact band and retains work displaced during the same pass");

      fifo.ClearPendingRelights("deferred_local_window_control");
      URuntimeTuning::Get().RelightFifoSoftCap = 96;
      fifo.TrimFarRelightFifoFarthest({0, 0, 0}, 96);
      for (int cx = 40; cx < 56; ++cx)
        fifo.EnqueueTerrainColumnRelight(cx * CHUNK_SIZE, 0, false, -48, -33, "deferred_local_window_pressure");
      for (int cx = 96; cx < 192; ++cx)
        fifo.DeferFarRelightColumn({cx, 0}, -48, -33, false, "deferred_outside_service_window");
      const glm::ivec2 older(-2, 0), younger(3, 0);
      const auto time = std::chrono::steady_clock::now();
      for (const auto key : {older, younger})
      {
        world.BlockWorld.SetBlock({key.x * CHUNK_SIZE + 8, -40, 8}, 8);
        fifo.DeferFarRelightColumn(key, -48, -33, false, "deferred_age_service_peers");
      }
      fifo.RelightQueue.DeferredFarRelightColumns.at(older).first_deferred_at = time - std::chrono::seconds(4);
      fifo.RelightQueue.DeferredFarRelightColumns.at(younger).first_deferred_at = time - std::chrono::seconds(2);
      const int aged_admissions = fifo.AdmitDeferredFarRelightColumns(world, {0, 0, 0}, 4);
      const auto aged_entry = fifo.GetTerrainColumnRelightQueueInfo(older * CHUNK_SIZE);
      const auto other_entry = fifo.GetTerrainColumnRelightQueueInfo(younger * CHUNK_SIZE);
      const bool oldest_served = aged_admissions == 1 && aged_entry.in_deque &&
          !aged_entry.deferred_far && aged_entry.priority && owns_band(aged_entry) &&
          other_entry.deferred_far && !other_entry.in_deque && owns_band(other_entry);
      bool outer_retained = fifo.RelightQueue.DeferredFarRelightColumns.size() == 97;
      for (int cx = 96; cx < 192; ++cx)
        outer_retained = outer_retained && fifo.RelightQueue.DeferredFarRelightColumns.count({cx, 0}) == 1;
      const bool replaced_deferred = world.TryAbandonTerrainForWorldReplace() && fifo.RelightQueue.DeferredFarRelightColumns.empty();
      report["relight_deferred_service_window"] = {{"age_admissions", aged_admissions},
          {"oldest_local_band_served", oldest_served}, {"outside_window_retained", outer_retained},
          {"cleared_at_world_replacement", replaced_deferred}};
      require(oldest_served && outer_retained && replaced_deferred,
              "deferred service honors local aging and retires the old world backlog");

      world.SetSpawnPoint({8, -40, 8});
      bool independent_bands_preserved = true;
      for (const bool through_fifo : {false, true})
      {
        const glm::ivec2 separate(through_fifo ? 6 : -6, -3);
        const glm::ivec2 exact_key = separate * CHUNK_SIZE;
        const glm::ivec3 ground(separate.x, 0, separate.y);
        world.BlockWorld.SetBlock({exact_key.x + 8, -40, exact_key.y + 8}, 8);
        world.BlockWorld.SetBlock({exact_key.x + 8, 24, exact_key.y + 8}, 8);
        fifo.TrimFarRelightFifoFarthest({0, 0, 0}, 96);
        for (int cx = 40; cx < 56; ++cx)
          fifo.EnqueueTerrainColumnRelight(cx * CHUNK_SIZE, 0, false, -48, -33, "independent_band_pressure");
        fifo.EnqueueBoundaryDependencyRelight(world, exact_key.x, exact_key.y, 16, 31);
        const auto deferred = fifo.GetTerrainColumnRelightQueueInfo(exact_key);
        const bool older_distinct_band = deferred.deferred_far && !deferred.in_deque &&
            deferred.boundary_dependency && deferred.min_world_y == 16 && deferred.max_world_y == 31;
        for (int cx = 40; cx < 56; ++cx)
          fifo.CancelTerrainColumnRelight({cx * CHUNK_SIZE, 0});

        world.NotePendingLightBeforeMesh(ground, -48, -33, "independent_low_band");
        const bool lower_pending = world.IsPendingLightBeforeMesh(separate);
        if (through_fifo)
        {
          fifo.EnqueueTerrainColumnRelight(exact_key.x, exact_key.y, false, -48, -33, "independent_fifo_band");
          for (int pass = 0; pass < 8 && !world.HasCurrentColumnLightCoverage(separate, -48, -33); ++pass)
            capture_once();
        }
        else
        {
          world.GetLightingPipeline().RelightChunk(world.BlockWorld, *world.BlockRegistry,
                                                   {separate.x, -3, separate.y}, true, true);
        }
        const bool lower_certified = world.HasCurrentColumnLightCoverage(separate, -48, -33);
        const bool upper_still_unproven = !world.HasCurrentColumnLightCoverage(separate, 16, 31);
        const bool lower_retired = world.ClearPendingLightBeforeMesh(separate) &&
            !world.IsPendingLightBeforeMesh(separate) && world.PendingLightRepairScan.empty();
        const auto retained = fifo.GetTerrainColumnRelightQueueInfo(exact_key);
        const bool upper_preserved = retained.deferred_far && !retained.in_deque &&
            retained.min_world_y == 16 && retained.max_world_y == 31;

        const int resumed = fifo.AdmitDeferredFarRelightColumns(world, ground, 4);
        const auto successor = fifo.GetTerrainColumnRelightQueueInfo(exact_key);
        const bool successor_exact = resumed == 1 && successor.in_deque && !successor.deferred_far &&
            successor.boundary_dependency && successor.min_world_y == 16 && successor.max_world_y == 31;
        for (int pass = 0; pass < 8 && successor_exact && !world.HasCurrentColumnLightCoverage(separate, 16, 31); ++pass)
          capture_once();
        const bool upper_certified = world.HasCurrentColumnLightCoverage(separate, 16, 31);
        world.ClearPendingLightBeforeMesh(separate);
        const auto finished = fifo.GetTerrainColumnRelightQueueInfo(exact_key);
        const bool owners_retired = !finished.keyed && !finished.deferred_far && !finished.boundary_dependency &&
            !world.IsPendingLightBeforeMesh(separate) && world.PendingLightRepairScan.empty();
        report["relight_independent_bands"].push_back({{"through_fifo", through_fifo},
            {"upper_deferred_before_low", older_distinct_band}, {"lower_pending", lower_pending},
            {"lower_certified", lower_certified}, {"lower_retired", lower_retired},
            {"upper_still_unproven", upper_still_unproven}, {"upper_preserved", upper_preserved},
            {"upper_boundary_retained", retained.boundary_dependency}, {"upper_successor_exact", successor_exact},
            {"upper_certified", upper_certified}, {"owners_retired", owners_retired}});
        independent_bands_preserved = independent_bands_preserved && older_distinct_band && lower_pending &&
            lower_certified && upper_still_unproven && lower_retired && upper_preserved &&
            retained.boundary_dependency && successor_exact && upper_certified && owners_retired;
        fifo.CancelTerrainColumnRelight(exact_key);
      }
      require(independent_bands_preserved,
              "finishing a lower light range preserves the independent upper boundary request");

      fifo.ClearPendingRelights("fifo_terrain_owner_control");
      const glm::ivec2 missing(-1, 0), stale(-50, -50), held(50, 0), ready_column(2, 0);
      const glm::ivec3 held_ground(held.x, 0, held.y);
      world.GetChunkStorage().MarkColumnSavePending(held_ground);
      world.BlockWorld.SetBlock({ready_column.x * CHUNK_SIZE + 8, -40, 8}, 8);
      for (const auto column : {missing, stale, held, ready_column})
        fifo.EnqueueBoundaryDependencyRelight(world, column.x * CHUNK_SIZE, column.y * CHUNK_SIZE, -48, -33);
      for (int pass = 0; pass < 4; ++pass)
        capture_once();
      const auto retained_exact = [&](glm::ivec2 column)
      {
        const auto info = fifo.GetTerrainColumnRelightQueueInfo(column * CHUNK_SIZE);
        return info.in_deque && info.boundary_dependency && info.min_world_y == -48 && info.max_world_y == -33 &&
            !world.IsPendingLightBeforeMesh(column);
      };
      const auto retired_before_capture = [&](glm::ivec2 column)
      {
        const auto info = fifo.GetTerrainColumnRelightQueueInfo(column * CHUNK_SIZE);
        return !info.keyed && !info.in_deque && !info.deferred_far && !info.boundary_dependency &&
            !world.IsPendingLightBeforeMesh(column) && !world.GetColumnRecords().Find(column);
      };
      const bool missing_preserved = retained_exact(missing);
      const bool stale_retired = retired_before_capture(stale);
      const bool save_held = retained_exact(held);
      const bool ready_column_completed = world.HasCurrentColumnLightCoverage(ready_column, -48, -33);
      world.GetChunkStorage().ClearColumnSavePending(held_ground);
      world.BlockWorld.SetBlock({missing.x * CHUNK_SIZE + 8, -40, 8}, 8);
      for (int pass = 0; pass < 4; ++pass)
        capture_once();
      const bool held_retired = retired_before_capture(held);
      const bool arrival_completed = world.HasCurrentColumnLightCoverage(missing, -48, -33) &&
          !fifo.IsTerrainColumnRelightQueued(missing * CHUNK_SIZE);
      report["relight_fifo_terrain_owners"] = {{"preserved_near_missing", missing_preserved},
          {"retired_unowned_outside", stale_retired}, {"preserved_save_hold", save_held},
          {"ready_completed", ready_column_completed}, {"retired_after_save_hold", held_retired},
          {"exact_arrival_completed", arrival_completed}};
      require(missing_preserved && stale_retired && save_held && ready_column_completed && held_retired && arrival_completed,
              "relight FIFO waits for live terrain owners and retires stale keys before capture");

      fifo.ClearPendingRelights("fifo_demanded_air_control");
      world.ProceduralTemplate.AsyncRelight = true;
      const glm::ivec3 air_section(0, -3, -2);
      const glm::ivec2 air_key(air_section.x * CHUNK_SIZE, air_section.z * CHUNK_SIZE);
      const auto air_epoch = world.MeshService->GetCache().GetCaptureStore().WorldEpoch();
      world.GetRenderDemandStore().RequestLightSample(air_section, air_epoch, world.GetStreamingFrameEpoch(), 32);
      const bool demanded_cold_air = world.BlockWorld.IsKnownAbsentAirChunk(air_section) &&
          !world.BlockWorld.GetChunkManager().HasResidentTerrainColumn({air_section.x, 0, air_section.z});
      fifo.EnqueueBoundaryDependencyRelight(world, air_key.x, air_key.y, -48, -33);
      const auto air_catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
      const auto air_jobs_before = world.NextAsyncRelightJobId;
      for (int pass = 0; pass < 6 && !world.BlockWorld.HasCompleteLightSamplingCalculation(air_section, air_catalog); ++pass)
      {
        capture_once();
        if (world.AsyncRelight)
          require(world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)), "demanded AIR FIFO calculation finishes");
        world.DrainAsyncRelightResults(4, false, false);
      }
      const bool air_finished = world.NextAsyncRelightJobId > air_jobs_before &&
          world.BlockWorld.HasCompleteLightSamplingCalculation(air_section, air_catalog) &&
          !fifo.IsTerrainColumnRelightQueued(air_key);
      report["relight_fifo_demanded_air"] = {{"known_air_without_terrain", demanded_cold_air},
          {"finished_and_retired", air_finished}};
      require(demanded_cold_air && air_finished, "demanded AIR without resident terrain remains executable");

      fifo.ClearPendingRelights("fifo_total_capacity_control");
      world.ProceduralTemplate.AsyncRelight = false;
      constexpr int expected_limit = 96;
      constexpr int request_count = 112;
      const glm::ivec2 displaced(-120, -2), near_visible(0, 0), reserved_visible(1, 0);
      const glm::ivec2 displaced_key = displaced * CHUNK_SIZE;
      std::vector<glm::ivec2> requests{displaced};
      world.BlockWorld.SetBlock({displaced_key.x + 8, -40, displaced_key.y + 8}, 8);
      world.BlockWorld.SetBlock({displaced_key.x + 8, 24, displaced_key.y + 8}, 8);
      fifo.EnqueueBoundaryDependencyRelight(world, displaced_key.x, displaced_key.y, -48, -33);
      size_t peak_fifo_entries = 1;
      bool keys_match = true, coalesced_at_limit = false;
      const auto sample_fifo = [&]
      {
        const auto sizes = fifo.GetTerrainRelightQueueSizes();
        peak_fifo_entries = std::max(peak_fifo_entries, sizes.fifo_entries);
        keys_match = keys_match && sizes.fifo_entries == sizes.fifo_keys;
      };
      for (int i = 1; i < request_count; ++i)
      {
        const glm::ivec2 next(20 + i, -2);
        requests.push_back(next);
        fifo.TrimFarRelightFifoFarthest({next.x, 0, next.y}, request_count + 2);
        fifo.EnqueueTerrainColumnRelight(next.x * CHUNK_SIZE, next.y * CHUNK_SIZE,
                                         i % 3 != 1, -48, -33, "fifo_total_capacity");
        sample_fifo();
        if (i == expected_limit - 1)
        {
          fifo.EnqueueBoundaryDependencyRelight(world, displaced_key.x + 15, displaced_key.y + 15, 16, 31);
          const auto merged_band = fifo.GetTerrainColumnRelightQueueInfo(displaced_key);
          coalesced_at_limit = fifo.GetPendingTerrainColumnRelightCount() == expected_limit &&
              merged_band.in_deque && merged_band.boundary_dependency &&
              merged_band.min_world_y == -48 && merged_band.max_world_y == 31;
          sample_fifo();
        }
      }
      const bool most_recent_priority = fifo.IsTerrainColumnRelightQueued(requests.back() * CHUNK_SIZE);
      uint8_t visible_outcome = 0, reserve_outcome = 0;
      const bool visible_admitted = fifo.EnqueueVisibleDrawGateRelight(
          near_visible.x * CHUNK_SIZE, near_visible.y * CHUNK_SIZE, -48, -33,
          {0, 0, 0}, 1, {}, &visible_outcome, nullptr, "fifo_total_visible");
      sample_fifo();
      auto protected_columns = requests;
      protected_columns.push_back(near_visible);
      const bool reserve_admitted = fifo.EnqueueVisibleDrawGateRelight(
          reserved_visible.x * CHUNK_SIZE, reserved_visible.y * CHUNK_SIZE, -48, -33,
          {1, 0, 0}, 1, protected_columns, &reserve_outcome, nullptr, "fifo_total_reserve");
      sample_fifo();
      const auto deferred_reserve = fifo.GetTerrainColumnRelightQueueInfo(reserved_visible * CHUNK_SIZE);
      const auto displaced_band = fifo.GetTerrainColumnRelightQueueInfo(displaced_key);
      size_t deferred_requests = 0;
      bool all_requests_owned = true;
      for (const glm::ivec2 request : requests)
      {
        const auto owner = fifo.GetTerrainColumnRelightQueueInfo(request * CHUNK_SIZE);
        all_requests_owned = all_requests_owned && (owner.in_deque != owner.deferred_far) &&
            owner.y_band_defined && owner.min_world_y == -48 &&
            owner.max_world_y == (request == displaced ? 31 : -33);
        deferred_requests += owner.deferred_far ? 1 : 0;
      }

      world.SetSpawnPoint({reserved_visible.x * CHUNK_SIZE + 8, -40, 8});
      world.BlockWorld.SetBlock({reserved_visible.x * CHUNK_SIZE + 8, -40, 8}, 8);
      capture_once();
      sample_fifo();
      const bool reserve_executed = world.HasCurrentColumnLightCoverage(reserved_visible, -48, -33) &&
          !fifo.GetTerrainColumnRelightQueueInfo(reserved_visible * CHUNK_SIZE).deferred_visible;

      for (const glm::ivec2 request : requests)
        if (request != displaced)
          fifo.CancelTerrainColumnRelight(request * CHUNK_SIZE);
      fifo.CancelTerrainColumnRelight(near_visible * CHUNK_SIZE);
      fifo.CancelTerrainColumnRelight(reserved_visible * CHUNK_SIZE);
      for (const int y : {-24, -8, 8})
        world.BlockWorld.SetBlock({displaced_key.x + 8, y, displaced_key.y + 8}, 8);
      world.SetSpawnPoint({displaced_key.x + 8, -40, displaced_key.y + 8});
      fifo.TrimFarRelightFifoFarthest({displaced.x, 0, displaced.y}, expected_limit);
      const int readmitted = fifo.AdmitDeferredFarRelightColumns(world, {displaced.x, 0, displaced.y}, 4);
      const auto exact_successor = fifo.GetTerrainColumnRelightQueueInfo(displaced_key);
      for (int pass = 0; pass < 8 && !world.HasCurrentColumnLightCoverage(displaced, -48, 31); ++pass)
        capture_once();
      const bool displaced_installed = world.HasCurrentColumnLightCoverage(displaced, -48, 31) &&
          !fifo.IsTerrainColumnRelightQueued(displaced_key);
      report["relight_fifo_total_capacity"] = {{"requests", request_count}, {"peak_fifo_entries", peak_fifo_entries},
          {"keys_match", keys_match}, {"coalesced_at_limit", coalesced_at_limit},
          {"most_recent_priority", most_recent_priority}, {"deferred_requests", deferred_requests},
          {"all_requests_owned", all_requests_owned}, {"displaced_boundary_retained", displaced_band.boundary_dependency},
          {"visible_outcome", visible_outcome}, {"reserve_outcome", reserve_outcome},
          {"reserve_retained_outside_fifo", deferred_reserve.deferred_visible && !deferred_reserve.in_deque},
          {"reserve_executed", reserve_executed}, {"displaced_readmitted", readmitted},
          {"displaced_successor_exact", exact_successor.in_deque && !exact_successor.deferred_far &&
              exact_successor.min_world_y == -48 && exact_successor.max_world_y == 31},
          {"displaced_installed", displaced_installed}};
      require(peak_fifo_entries == expected_limit && keys_match && coalesced_at_limit && most_recent_priority &&
                  all_requests_owned && deferred_requests == request_count - expected_limit + 1 &&
                  displaced_band.deferred_far && displaced_band.boundary_dependency &&
                  visible_admitted && visible_outcome == 3 && reserve_admitted && reserve_outcome == 9 &&
                  deferred_reserve.deferred_visible && !deferred_reserve.in_deque && reserve_executed &&
                  readmitted == 1 && exact_successor.in_deque && !exact_successor.deferred_far &&
                  exact_successor.min_world_y == -48 && exact_successor.max_world_y == 31 && displaced_installed,
              "relight FIFO bounds both lanes, serves exact visible work and retains signed displaced work");
    });
    runIndependent(__LINE__, [&] {
      UWorld world(nullptr, nullptr);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
      auto settings = world.GetRenderSettings();
      settings.Lighting = LightingMode::Full;
      settings.AsyncMeshing = false;
      world.SetRenderSettings(settings);
      world.SetSpawnPoint({8, -56, 8});
      auto &records = world.GetColumnRecords();
      const auto empty_records = records.GetAllocationSnapshot();
      const glm::ivec2 resident(3, 3), held(3, 2);
      const glm::ivec3 held_ground(held.x, 0, held.y);
      world.GetChunkStorage().MarkColumnSavePending(held_ground);
      world.BlockWorld.SetBlock({resident.x * CHUNK_SIZE + 8, -56,
                                 resident.y * CHUNK_SIZE + 8}, 8);
      for (int x = -4; x < 4; ++x)
        for (int z = -4; z < 4; ++z)
          world.NotePendingLightBeforeMesh({x, 0, z}, kDefaultWorldMinY,
                                           kDefaultWorldMaxY, "pending_full_profile");
      size_t owned_sections = 0;
      bool exact_extents = true;
      for (const auto &[column, range] : world.PendingLightBeforeMesh)
      {
        owned_sections += range.Size();
        exact_extents = exact_extents && range.min_y == kDefaultWorldMinY &&
            range.max_y == kDefaultWorldMaxY && range.Contains(-4) && range.Contains(19);
      }
      const auto initial_ranges = world.GetPendingLightBeforeMeshCount();
      const auto initial_scan = world.PendingLightRepairScan.size();
      const auto initial_records = records.Size();
      const size_t occupied_terrain = world.BlockWorld.GetChunkManager().GetResidentTerrainColumnCount();
      world.SetSpawnPoint({1048, -56, 1048});
      UColumnFlowExecutor flow;
      auto &streaming = *world.Streaming;
      size_t peak_visits = 0;
      for (int pass = 0; pass < 4; ++pass)
      {
        const auto retired = streaming.RetireUnownedColumnRecords(world, flow, {65, 0, 65}, 4, 64);
        peak_visits = std::max(peak_visits, retired.visited);
      }
      const bool retained_owners = world.GetPendingLightBeforeMeshCount() == 2 &&
          world.PendingLightRepairScan.size() == 2 && records.Size() == 2 &&
          world.IsPendingLightBeforeMesh(resident) && world.IsPendingLightBeforeMesh(held);
      world.GetChunkStorage().ClearColumnSavePending(held_ground);
      for (int pass = 0; pass < 2; ++pass)
        streaming.RetireUnownedColumnRecords(world, flow, {65, 0, 65}, 4, 32);
      const bool released_owner = !world.IsPendingLightBeforeMesh(held) && !records.Find(held) &&
          world.IsPendingLightBeforeMesh(resident) && world.PendingLightRepairScan.size() == 1;
      const bool replaced = world.TryAbandonTerrainForWorldReplace() && records.Size() == 0 &&
          world.GetPendingLightBeforeMeshCount() == 0 && world.PendingLightRepairScan.empty() &&
          records.GetAllocationSnapshot().live_bytes == empty_records.live_bytes;
      report["relight_pending_range_capacity"] = {{"ranges", initial_ranges},
          {"scan_entries", initial_scan}, {"records", initial_records}, {"terrain_columns", occupied_terrain},
          {"exact_extents", exact_extents}, {"pending_sections", owned_sections},
          {"coverage_value_bytes", sizeof(PendingLightCoverage)},
          {"range_value_bytes", sizeof(UWorld::PendingRelightMeshColumnRange)},
          {"maximum_record_visits", peak_visits}, {"resident_and_save_hold_preserved", retained_owners},
          {"released_save_hold_retired", released_owner}, {"world_replacement_retires_all", replaced}};
      require(initial_ranges == 64 && initial_scan == 64 && initial_records == 64 && occupied_terrain == 1 &&
                  exact_extents && owned_sections == 64 * 24 && sizeof(PendingLightCoverage) == 12 &&
                  peak_visits == 32 && retained_owners && released_owner && replaced,
              "full-profile light ranges keep exact section counts and retire with their terrain owners");
    });
    runIndependent(__LINE__, [&] {
      UWorld world(nullptr, nullptr);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.ProceduralTemplate.MinHeight = -48;
      world.ProceduralTemplate.MaxHeight = 31;
      world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
      auto render = world.GetRenderSettings();
      render.Lighting = LightingMode::Full;
      render.AsyncMeshing = false;
      world.SetRenderSettings(render);
      world.SetSpawnPoint({8, -40, 8});
      const glm::ivec2 ready(-24, -9), partial(-20, 14), stale(16, -12), near_column(0, 0);
      constexpr int initial_waiters = 32;
      constexpr int added_waiters = 8;
      const auto note_waiter = [&](int i)
      {
        world.NotePendingLightBeforeMesh({80 + i, 0, -3}, -48, -33, "pressure_waiter");
      };
      for (int i = 0; i < initial_waiters; ++i)
        note_waiter(i);
      for (const auto column : {ready, partial, stale, near_column})
      {
        const auto origin = column * CHUNK_SIZE;
        world.BlockWorld.SetBlock({origin.x + 8, -40, origin.y + 8}, 8);
        if (column == partial)
        {
          world.BlockWorld.SetBlock({origin.x + 8, 24, origin.y + 8}, 8);
          world.NotePendingLightBeforeMesh({column.x, 0, column.y}, 16, 31, "pressure_reconcile_upper");
        }
        world.NotePendingLightBeforeMesh({column.x, 0, column.y}, -48, -33, "pressure_reconcile");
        world.GetLightingPipeline().RelightChunk(world.BlockWorld, *world.BlockRegistry,
                                                 {column.x, -3, column.y}, true, true);
        world.MeshService->RebuildChunkImmediate(world.BlockWorld, *world.BlockRegistry,
                                                 {column.x, -3, column.y});
      }
      const bool ready_mesh = world.MeshService->HasGreedyMesh({ready.x, -3, ready.y});
      const bool ready_proof = world.HasCurrentColumnLightCoverage(ready, -48, -33);
      const bool near_proof = world.HasCurrentColumnLightCoverage(near_column, -48, -33);
      const bool stale_was_current = world.HasCurrentColumnLightCoverage(stale, -48, -33);
      world.BlockWorld.SetBlock({stale.x * CHUNK_SIZE + 9, -40, stale.y * CHUNK_SIZE + 8}, 8);
      const bool stale_proof = stale_was_current && !world.HasCurrentColumnLightCoverage(stale, -48, -33);
      const auto starting_scan = world.PendingLightRepairScan.front();
      const auto initial_count = world.GetPendingLightBeforeMeshCount();
      const int disabled = world.ReconcilePendingLightUnderPressure(0);
      const bool disabled_kept_cursor = world.PendingLightRepairScan.front() == starting_scan;
      const int first = world.ReconcilePendingLightUnderPressure(1);
      const bool rotated_32 = first == 0 && world.PendingLightRepairScan.front() == ready &&
          world.GetPendingLightBeforeMeshCount() == initial_count;

      for (int i = initial_waiters; i < initial_waiters + added_waiters; ++i)
        note_waiter(i);
      const size_t pressured_count = world.GetPendingLightBeforeMeshCount();
      const int soft_cap = static_cast<int>(pressured_count - 2);
      const int second = world.ReconcilePendingLightUnderPressure(soft_cap);
      const bool reached_target = world.GetPendingLightBeforeMeshCount() == static_cast<size_t>(soft_cap) &&
          !world.IsPendingLightBeforeMesh(ready) && !world.IsPendingLightBeforeMesh(near_column);
      const auto remaining = world.PendingLightBeforeMesh.find(partial);
      const bool exact_partial = remaining != world.PendingLightBeforeMesh.end() &&
          remaining->second.min_y == 16 && remaining->second.max_y == 31 &&
          remaining->second.Size() == 1 && remaining->second.Contains(1);
      const bool kept_waiters = world.PendingLightRepairScan.size() == world.GetPendingLightBeforeMeshCount() &&
          world.IsPendingLightBeforeMesh(stale) && world.IsPendingLightBeforeMesh({80, -3}) &&
          world.IsPendingLightBeforeMesh({80 + initial_waiters + added_waiters - 1, -3});
      const auto stopped_at = world.PendingLightRepairScan.front();
      const int at_target = world.ReconcilePendingLightUnderPressure(soft_cap);
      const bool no_revisit = world.PendingLightRepairScan.front() == stopped_at;
      const auto queues = world.GetTerrainRelightQueueSizes();
      const bool no_dispatch = queues.fifo_entries == 0 && queues.deferred_columns == 0 &&
          world.GetAsyncRelightInFlightCount() == 0;
      report["pending_light_pressure_reconcile"] = {{"ready_mesh", ready_mesh},
          {"ready_proof", ready_proof}, {"near_proof", near_proof}, {"stale_proof", stale_proof},
          {"initial_ranges", initial_count}, {"disabled_kept_cursor", disabled_kept_cursor},
          {"first_cleared", first}, {"rotated_32", rotated_32}, {"added_waiters", added_waiters},
          {"second_cleared", second}, {"target_ranges", soft_cap}, {"reached_target", reached_target},
          {"exact_partial", exact_partial}, {"kept_waiters", kept_waiters}, {"no_revisit", no_revisit},
          {"no_dispatch", no_dispatch}};
      require(ready_mesh && ready_proof && near_proof && stale_proof && initial_count == 36 &&
                  disabled == 0 && disabled_kept_cursor && rotated_32 && second == 2 && reached_target &&
                  exact_partial && kept_waiters && at_target == 0 && no_revisit && no_dispatch,
              "pending pressure reconciliation services exact proofs with bounded fair visits");
      report["column_light_reconciliation"] = WorldOwnedStorageProbe::ColumnLightReconciliation();
      report["held_section_publication"] = WorldOwnedStorageProbe::HeldSectionPublication();
    });
    runIndependent(__LINE__, [&] {
      struct RestoreDeadline
      {
        UFrameDeadline saved = UFrameDeadline::Get();
        ~RestoreDeadline() { UFrameDeadline::Get() = saved; }
      } restore_deadline;
      UFrameDeadline::Get().BeginFrame(5000);
      UWorld world(nullptr, nullptr);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, torch;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      torch.Name = "torch";
      torch.Physics = BlockPhysicsProfile::Solid();
      torch.Render.Style = BlockRenderStyle::Cross;
      torch.Lighting.Emission = 14;
      definitions->ReplaceAll({{8, stone}, {50, torch}}, {{"stone", 8}, {"torch", 50}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      auto settings = world.GetRenderSettings();
      settings.Lighting = LightingMode::Full;
      settings.AsyncMeshing = false;
      world.SetRenderSettings(settings);
      world.ProceduralTemplate.MinHeight = -48;
      world.ProceduralTemplate.MaxHeight = 31;
      world.BlockWorld.SetVerticalProfile({-48, 31, -40});
      world.SetSpawnPoint({0, -40, 8});
      const auto sample_light = [&](glm::ivec3 position)
      {
        const auto *chunk = world.BlockWorld.GetChunkManager().GetChunk(UChunkManager::WorldToChunk(position));
        return chunk ? chunk->GetBlockLightLocal(UChunkManager::WorldToLocal(position)) : -1;
      };
      const auto jobs_before = world.NextAsyncRelightJobId;
      int edits = 0;
      bool expected_light = true, no_queued_work = true;
      for (const int y : {-40, 24})
      {
        const glm::ivec3 source(-1, y, 8), receiver(0, y, 8);
        world.BlockWorld.SetBlock({-1, y - 1, 8}, 8);
        world.BlockWorld.SetBlock({0, y - 1, 8}, 8);
        world.ProceduralTemplate.AsyncRelight = y > 0;
        for (int repeat = 0; repeat < 8; ++repeat)
        {
          require(world.ReplaceBlockAt(source, "torch"), "normal edit API places a real emitter");
          ++edits;
          expected_light = expected_light && sample_light(source) == 14 && sample_light(receiver) == 13;
          require(world.DelBlockAt(source), "normal break API removes the real emitter");
          ++edits;
          expected_light = expected_light && sample_light(receiver) == 0;
          const auto queues = world.GetTerrainRelightQueueSizes();
          no_queued_work = no_queued_work && queues.fifo_entries == 0 && queues.deferred_columns == 0 &&
              world.NextAsyncRelightJobId == jobs_before;
        }
      }
      report["relight_live_player_edits"] = {{"edits", edits}, {"immediate_cross_column_levels", expected_light},
          {"no_queued_work", no_queued_work}, {"lower_y", -40}, {"upper_y", 24}};
      require(edits == 32 && expected_light && no_queued_work,
              "real player placement and break settle signed cross-column light inline");

      world.ProceduralTemplate.AsyncRelight = false;
      const glm::ivec3 lower(-1, -40, 8), upper(-1, 24, 8);
      world.BlockWorld.SetBlock(lower, 50);
      world.BlockWorld.SetBlock(upper, 50);
      world.RelightPlayerEdit({lower, upper}, -48);
      const bool diagnostic_relight = sample_light({0, -40, 8}) == 13 && sample_light({0, 24, 8}) == 13;
      report["relight_player_diagnostic"] = {{"both_signed_slices_installed", diagnostic_relight}};
      require(diagnostic_relight, "explicit visual QA relight still computes both signed slices");

      UObjectLibrary objects;
      const auto object_dir = root / "bulk-relight-objects";
      fs::create_directories(object_dir);
      nlohmann::json blocks = nlohmann::json::array();
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (const int dy : {0, 1, 64, 65})
          blocks.push_back({{"dx", 0}, {"dy", dy}, {"dz", z}, {"type", "torch"}});
      std::ofstream(object_dir / "signed_relight.json") << nlohmann::json{{"blocks", blocks}};
      objects.Load(object_dir.string(), *world.BlockRegistry);
      world.ObjectLibrary = &objects;
      const glm::ivec3 anchor(-1, -40, 16);
      world.BlockWorld.SetBlock({0, -41, 24}, 8);
      world.BlockWorld.SetBlock({0, 23, 24}, 8);
      const bool placed = world.PlaceObject("signed_relight", anchor);
      world.ObjectLibrary = nullptr;
      const bool prefab_light = sample_light({-1, -40, 24}) == 14 &&
          sample_light({0, -40, 24}) == 13 && sample_light({-1, 24, 24}) == 14 &&
          sample_light({0, 24, 24}) == 13;
      report["relight_signed_bulk_edit"] = {{"positions", blocks.size()},
          {"placed", placed}, {"immediate_cross_column_levels", prefab_light}};
      require(placed && prefab_light, "real bulk edit settles both signed slices before returning");
    });
    runIndependent(__LINE__, [&] {
      struct RestoreDeadline
      {
        UFrameDeadline saved = UFrameDeadline::Get();
        ~RestoreDeadline() { UFrameDeadline::Get() = saved; }
      } restore;
      UFrameDeadline::Get().BeginFrame(5000);
      UWorld world(nullptr, nullptr);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, water, lava;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      water.Name = "water";
      water.Physics = BlockPhysicsProfile::FromPreset("water");
      water.Physics.FluidSpreadPeriodTicks = 1;
      lava.Name = "lava";
      lava.Physics = BlockPhysicsProfile::FromPreset("lava");
      water.Render.Style = lava.Render.Style = BlockRenderStyle::Fluid;
      water.Render.Transparent = lava.Render.Transparent = true;
      definitions->ReplaceAll({{8, stone}, {9, water}, {10, lava}},
          {{"stone", 8}, {"water", 9}, {"lava", 10}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      auto &terrain = world.BlockWorld;
      terrain.SetFluidDefinitions(definitions.get());
      terrain.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      const WorldVerticalProfile profile(-48, -17, -40);
      terrain.SetVerticalProfile(profile);
      world.ProceduralTemplate.MinHeight = profile.MinY;
      world.ProceduralTemplate.MaxHeight = profile.MaxY;
      world.ProceduralTemplate.FillWater = false;
      world.MovementDiag.feetChunk = {0, -2, 0};
      auto render = world.GetRenderSettings();
      render.Lighting = LightingMode::Full;
      render.LightingModeExplicit = true;
      render.AsyncMeshing = false;
      render.GpuPackedMeshing = false;
      world.SetRenderSettings(render);
      world.SetPhysicsProfile(PhysicsProfile::Standard);
      PhysicsFeatureFlags flags;
      flags.EnableFluids = true;
      flags.LiquidShadowMode = false;
      flags.EnableMaterialRules = true;
      world.SetPhysicsFeatureFlags(flags);
      constexpr int water_sources = 16;
      // Light sampling sees open sky outside these two columns, but that
      // does not by itself admit a fluid write inside a terrain fragment.
      for (int x = -CHUNK_SIZE; x < CHUNK_SIZE; ++x)
        for (int z = 0; z < CHUNK_SIZE; ++z)
          terrain.SetBlock({x, profile.MinY, z}, 8);
      require(terrain.AdmitsTerrainColumnWrite({-1, -3, 0}) &&
                  terrain.AdmitsTerrainColumnWrite({0, -3, 0}),
              "both signed receiving columns are complete before the relight tick");
      const glm::ivec3 contact(-1, -33, 14), wet_neighbor(0, -33, 14);
      terrain.SetBlock(contact, 10);
      terrain.SetBlock(wet_neighbor, 9);
      for (const int x : {-1, 0})
        for (int z = 4; z < 12; ++z)
        {
          terrain.SetBlock({x, -34, z}, 8);
          terrain.SetBlock({x, -32, z}, 9);
          world.BlockPhysicsService->PublishFluid({x, -32, z});
        }
      world.PublishBlockPhysicsEvent(wet_neighbor);
      world.BlockPhysicsService->PublishFluid(contact);
      world.GetLightingPipeline().RelightAllLoadedChunks(terrain, *world.BlockRegistry);
      const std::vector<glm::ivec3> sections{{-1,-3,0}, {-1,-2,0}, {0,-3,0}, {0,-2,0}};
      auto &cache = world.GetMeshService().GetCache();
      std::vector<uint64_t> previous_meshes;
      for (const auto coord : sections)
        previous_meshes.push_back(cache.GetPublishCount(coord));
      world.ModifiedChunks.clear();
      world.BlockPhysicsService->TickBlockPhysics(world);

      RelightJobSpec spec;
      spec.min_world_y = profile.MinY;
      spec.max_world_y = profile.MaxY;
      const auto expected =
          UChunkRelightSnapshot::CaptureSections(terrain, spec, sections).Compute(*world.BlockRegistry);
      require(expected.inputs_complete && expected.chunks.size() == sections.size(),
              "fixture supplies the full signed lighting context");
      size_t current_meshes = 0, retained_sections = 0;
      for (size_t index = 0; index < sections.size(); ++index)
      {
        const auto coord = sections[index];
        const auto *chunk = terrain.GetChunkManager().GetChunk(coord);
        require(chunk && expected.chunks[index].coord == coord &&
                    chunk->GetLightData() == expected.chunks[index].light_packed,
                "block physics installs exact final light for each section");
        current_meshes += cache.GetPublishCount(coord) > previous_meshes[index] &&
                          cache.GetMeshedLightRevision(coord) == chunk->GetLightFieldRevision();
        retained_sections += world.ModifiedChunks.count(coord);
      }
      int filled = 0;
      for (const int x : {-1, 0})
        for (int z = 4; z < 12; ++z)
          filled += terrain.GetBlock({x, -33, z}) == 9 &&
                    terrain.GetFluidState({x, -33, z}).Falling != 0;
      const bool reaction_first = terrain.GetBlock(contact) == 8 &&
          PackFluidCellState(terrain.GetFluidState(contact)) == 0 &&
          terrain.GetBlock(wet_neighbor) == 9;
      report["physics_tick_batched_relight"] = {
          {"water_sources", water_sources}, {"downward_fills", filled},
          {"material_before_fluid", reaction_first}, {"retained_sections", retained_sections},
          {"current_immediate_meshes", current_meshes}};
      require(filled == water_sources && reaction_first && retained_sections == sections.size() &&
                  current_meshes == sections.size(),
              "one block-physics tick preserves simulation order, save ownership and immediate light");

      // The receiving cell is already water. One horizontal source changes
      // only its stored flow level, including the mesh's negative-X seam.
      flags.EnableMaterialRules = false;
      world.SetPhysicsFeatureFlags(flags);
      world.BlockPhysicsService->ClearFluidQueue();
      const glm::ivec3 flow(-1, -38, 1), source(0, -38, 1), section(-1, -3, 0);
      for (const auto pos : {flow, source})
      {
        terrain.SetBlock(pos + glm::ivec3(0, -1, 0), 8);
        terrain.SetBlock(pos, 9);
      }
      terrain.SetFluidState(flow, FluidCellState::Flowing(4).WithKind(FluidKind::Water));
      world.ApplyEditFastRelight({flow, source});
      world.NoteChunkSliceLightCalculationSettled(section);
      world.GetMeshService().RebuildChunkImmediate(terrain, *world.BlockRegistry, section);
      const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
      const auto proof = terrain.GetRecordedLightInputContext(section, LightDomain::Sky);
      const auto volume = terrain.GetCurrentLightSamplingVolume(section);
      const auto old_mesh_inputs = terrain.CaptureGeometryRenderInputs(section, catalog);
      const auto meshes = cache.GetPublishCount(section);
      require(proof && volume && old_mesh_inputs.valid && meshes > 0,
              "signed fluid-level control starts with current light and a real mesh");
      world.ModifiedChunks.clear();
      world.BlockPhysicsService->PublishFluid(flow);
      world.BlockPhysicsService->TickBlockPhysics(world);
      const auto state = terrain.GetFluidState(flow);
      const bool light_reused = terrain.GetRecordedLightInputContext(section, LightDomain::Sky) == proof &&
          terrain.GetCurrentLightSamplingVolume(section) == volume &&
          world.HasCurrentChunkSliceLightSettlement(section);
      const bool mesh_updated = !old_mesh_inputs.Matches(terrain.CaptureGeometryRenderInputs(section, catalog)) &&
          cache.GetPublishCount(section) > meshes;
      const bool save_owner = world.ModifiedChunks.count(section) == 1;
      const auto folder = root / "fluid-level-light-reuse";
      fs::create_directories(folder / "chunks");
      require(world.GetChunkStorage().SaveTerrainColumn({-1, 0, 0}, terrain, folder.string(),
                  *world.BlockRegistry, profile.MaxY, profile.MinY),
              "save the changed fluid level with its column");
      UBlockWorld cold;
      cold.SetVerticalProfile(profile);
      cold.SetFluidDefinitions(definitions.get());
      const bool cold_fluid = world.GetChunkStorage().LoadTerrainColumn({-1, 0, 0}, cold,
          folder.string(), *world.BlockRegistry, profile.MaxY, profile.MinY) > 0 &&
          cold.GetBlock(flow) == 9 && PackFluidCellState(cold.GetFluidState(flow)) == PackFluidCellState(state);
      report["physics_fluid_level_light_reuse"] = {
          {"before_level", 4}, {"after_level", state.Level}, {"same_block_id", terrain.GetBlock(flow) == 9},
          {"light_reused", light_reused}, {"mesh_updated", mesh_updated}, {"save_owner", save_owner},
          {"cold_fluid_matches", cold_fluid}, {"chunk_inline_bytes", sizeof(UChunk)},
          {"stamp_inline_bytes", sizeof(ChunkInputStamp)}};
      require(state.Level == 1 && terrain.GetBlock(flow) == 9 && light_reused &&
                  mesh_updated && save_owner && cold_fluid,
              "a real fluid level change preserves light and updates mesh and saved bytes");
    });
    runIndependent(__LINE__, [&] {
      struct RestoreDeadline
      {
        UFrameDeadline saved = UFrameDeadline::Get();
        ~RestoreDeadline() { UFrameDeadline::Get() = saved; }
      } restore;

      enum class Frontier { Flow, Contact, CoveredFlow, CoveredContact, Downward, DenseFlow };
      bool all_resumed = true;
      for (const bool async : {false, true})
      for (const auto frontier : {Frontier::Flow, Frontier::Contact, Frontier::CoveredFlow,
                                   Frontier::CoveredContact, Frontier::Downward, Frontier::DenseFlow})
      {
        fluid_arrival_stage = "prepare";
        fluid_arrival_async = async;
        fluid_arrival_frontier = static_cast<int>(frontier);
        const bool material = frontier == Frontier::Contact || frontier == Frontier::CoveredContact;
        const bool covered = frontier == Frontier::CoveredFlow || frontier == Frontier::CoveredContact;
        const bool downward = frontier == Frontier::Downward;
        const bool dense = frontier == Frontier::DenseFlow;
        if (dense && async)
          continue;
        auto owner = std::make_unique<UWorld>(nullptr, nullptr);
        auto &world = *owner;
        auto defs = std::make_shared<UBlockDefinitionStorage>();
        BlockDefinition stone, water, lava;
        stone.Name = "stone";
        water.Name = "water";
        lava.Name = "lava";
        stone.Physics = BlockPhysicsProfile::Solid();
        water.Physics = BlockPhysicsProfile::FromPreset("water");
        lava.Physics = BlockPhysicsProfile::FromPreset("lava");
        water.Render.Style = lava.Render.Style = BlockRenderStyle::Fluid;
        water.Render.Transparent = lava.Render.Transparent = true;
        defs->ReplaceAll({{8, stone}, {10, water}, {11, lava}},
                         {{"stone", 8}, {"water", 10}, {"lava", 11}});
        world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, defs);
        world.BlockWorld.SetFluidDefinitions(defs.get());
        world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
        world.AllowProceduralFill = false;
        ProceduralSettings procedural;
        procedural.Generator = ProceduralGenerator::Flat;
        procedural.MinHeight = -48;
        procedural.MaxHeight = downward ? -17 : -33;
        procedural.FillWater = false;
        procedural.AsyncChunkIo = async;
        procedural.AsyncChunkGeneration = false;
        procedural.AsyncRelight = false;
        world.SetProceduralSettings(procedural);
        RenderSettings render;
        render.Lighting = LightingMode::Flat;
        render.LightingModeExplicit = true;
        render.AsyncMeshing = false;
        render.GpuPackedMeshing = false;
        world.SetRenderSettings(render);
        world.SetLastMovementFrameMs(dense ? 20 : 1);
        world.SetPhysicsProfile(PhysicsProfile::Standard);
        PhysicsFeatureFlags flags;
        flags.EnableFluids = !material;
        flags.LiquidShadowMode = false;
        flags.EnableMaterialRules = material;
        world.SetPhysicsFeatureFlags(flags);
        constexpr int queue_cap = 3;
        if (dense)
        {
          auto budgets = world.GetPhysicsBudgets();
          budgets.LiquidQueueHardLimit = queue_cap;
          budgets.LiquidQueueSoftLimit = 1;
          budgets.FluidBlocksPerTickMax = 2;
          world.SetPhysicsBudgets(budgets);
        }

        const glm::ivec3 contact = dense ? glm::ivec3(0, -46, 13) : downward ? glm::ivec3(4, -33, 4) :
            material ? glm::ivec3(-1, -40, -1) : glm::ivec3(0, -40, 4);
        const glm::ivec3 source = downward ? contact + glm::ivec3(0, 1, 0) :
            contact + glm::ivec3(material ? 1 : -1, 0, 0);
        const glm::ivec3 lava_pos(-1, -40, 0);
        const auto section = UChunkManager::WorldToChunk(contact);
        fluid_arrival_section = section;
        const glm::ivec3 column(section.x, 0, section.z);
        world.SetSpawnPoint(BlockCenter(contact));
        if (!dense)
          world.BlockWorld.SetBlock(source, 10);
        if (material)
          world.BlockWorld.SetBlock(lava_pos, 11);
        else if (!downward && !dense)
          for (const auto offset : {glm::ivec3(-1, 0, 0), glm::ivec3(0, -1, 0),
                                    glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1)})
            world.BlockWorld.SetBlock(source + offset, 8);
        if (covered)
        {
          world.BlockWorld.SetBlock(source + glm::ivec3(0, 1, 0), 8);
          if (material)
            world.BlockWorld.SetBlock(lava_pos + glm::ivec3(0, 1, 0), 8);
        }

        const char *shape = dense ? "dense-" : downward ? "vertical-" : covered ? "covered-" : "";
        const auto folder = root / (std::string("fluid-arrival-") + (async ? "async-" : "sync-") +
                                    shape + (material ? "material" : "flow"));
        fs::create_directories(folder / "chunks");
        world.SetWorldFolderPath(folder.string());
        auto &streaming = *world.Streaming;
        streaming.InitStreamerCallbacks(world);
        auto &streamer = *streaming.GetStreamer();
        UChunk frame(section);
        std::vector<glm::ivec3> dense_receivers;
        if (dense)
        {
          for (int z = 1; z <= 13; z += 2)
            for (int y = -46; y <= -34; y += 2)
            {
              const glm::ivec3 receiver(0, y, z), emitter(-1, y, z);
              dense_receivers.push_back(receiver);
              world.BlockWorld.SetBlock(emitter, 10);
              world.BlockWorld.SetBlock(emitter + glm::ivec3(-1, 0, 0), 8);
              frame.SetBlockLocal(UChunkManager::WorldToLocal(receiver + glm::ivec3(1, 0, 0)), 8);
              for (const auto wall : {glm::ivec3(0, -1, 0), glm::ivec3(0, 1, 0),
                                      glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1)})
              {
                world.BlockWorld.SetBlock(emitter + wall, 8);
                frame.SetBlockLocal(UChunkManager::WorldToLocal(receiver + wall), 8);
              }
            }
        }
        else if (downward)
        {
          for (int z = 0; z < CHUNK_SIZE; ++z)
            for (int x = 0; x < CHUNK_SIZE; ++x)
              frame.SetBlockLocal({x, 0, z}, 8);
        }
        else if (!material)
          frame.SetBlockLocal(UChunkManager::WorldToLocal(contact - glm::ivec3(0, 1, 0)), 8);
        require(world.GetChunkStorage().SaveChunk(section, frame, folder.string(), *world.BlockRegistry),
                "save the test receiver through the real disk format");
        require(world.BlockWorld.QueryBlock(contact).IsUnloaded() &&
                    world.BlockPhysicsService->GetFluidQueueStats().Depth == 0,
                "fluid frontier starts with no loaded receiver or scheduled fluid");

        bool queued = false;
        fluid_arrival_stage = "disk_install";
        const bool ready = streamer.EnsureChunkLoaded(column, !async, &queued);
        if (async)
        {
          fluid_arrival_stage = "drain_disk_io";
          require(!ready && queued && world.Persistence->IsTerrainColumnDiskLoadPending(column) &&
                      streaming.DeferredPhysicsSeedQueue.empty(),
                  "pending worker I/O must not deliver a physics arrival");
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
          while (!world.Persistence->TickDrainAsyncChunkIo(world, 1))
          {
            require(std::chrono::steady_clock::now() < deadline, "fluid frontier disk read deadline");
            std::this_thread::yield();
          }
        }
        const auto &chunks = world.BlockWorld.GetChunkManager();
        require(chunks.HasDecodedTerrainSlice(section) && world.BlockWorld.QueryBlock(contact).IsAir(),
                "disk install provides the real receiver before physics");
        const auto sections = physics_seed_sections(streaming);
        const auto seeds = std::count(sections.begin(), sections.end(), section);
        const auto resident = chunks.GetResidentTerrainColumnCount();
        const BlockId expected = material ? 8 : 10;
        if (dense)
          for (int i = 0; i < queue_cap; ++i)
            world.ForceEnqueueFluidAt({1, -46, 1 + 2 * i});
        bool held_while_full = true;
        uint64_t initial_drops = 0;
        size_t peak_depth = 0;
        int seed_frames = 0;
        for (int tick = 0; tick < (dense ? 200 : 16); ++tick)
        {
          UFrameDeadline::Get().BeginFrame(5000);
          fluid_arrival_stage = "drain_relight";
          world.DrainTerrainRelightQueueBudget(8);
          auto &mesh = world.GetMeshService();
          fluid_arrival_stage = "mesh_rebuild";
          for (const auto coord : {section, UChunkManager::WorldToChunk(source),
                                   UChunkManager::WorldToChunk(lava_pos)})
            if ((!dense || tick == 0) && chunks.HasChunk(coord))
              mesh.RebuildChunkImmediate(world.BlockWorld, *world.BlockRegistry, coord);
          fluid_arrival_stage = "streaming_tick";
          streaming.TickAsyncChunkSystems(world);
          ++seed_frames;
          if (dense && tick < 3)
          {
            held_while_full &= !streaming.DeferredPhysicsSeedQueue.empty();
            initial_drops = world.BlockPhysicsService->GetFluidQueueStats().Dropped;
            if (tick == 2 && (!held_while_full || initial_drops != 0))
              break;
            continue;
          }
          peak_depth = std::max(peak_depth, world.BlockPhysicsService->GetFluidQueueStats().Depth);
          ++world.PhysicsTickCounter;
          fluid_arrival_stage = "physics_tick";
          world.BlockPhysicsService->TickBlockPhysics(world);
          if (world.BlockWorld.GetBlock(contact) == expected && streaming.DeferredPhysicsSeedQueue.empty())
            break;
        }
        const bool changed = world.BlockWorld.GetBlock(contact) == expected;
        const bool retired = streaming.DeferredPhysicsSeedQueue.empty();
        const bool save_owner = world.ModifiedChunks.count(section) == 1;
        const bool no_new_columns = chunks.GetResidentTerrainColumnCount() == resident;
        const bool falling = world.BlockWorld.GetFluidState(contact).Falling != 0;
        if (dense)
        {
          const auto reached = std::count_if(dense_receivers.begin(), dense_receivers.end(),
              [&](glm::ivec3 cell) { return world.BlockWorld.GetBlock(cell) == expected; });
          const bool complete = reached == static_cast<ptrdiff_t>(dense_receivers.size());
          report["disk_fluid_seed_budget"] = {{"accepted", ready}, {"seed_receipts", seeds},
              {"held_while_full", held_while_full}, {"initial_drops", initial_drops},
              {"peak_depth", peak_depth}, {"queue_cap", queue_cap}, {"reached", reached},
              {"receivers", dense_receivers.size()}, {"seed_frames", seed_frames}, {"seed_retired", retired},
              {"save_owner", save_owner}, {"no_new_columns", no_new_columns}};
          all_resumed &= ready && seeds == 1 && held_while_full && initial_drops == 0 &&
                         peak_depth <= queue_cap && complete && retired && save_owner && no_new_columns;
          continue;
        }
        report[covered || downward ? "disk_fluid_shape_wake" : "disk_fluid_frontier_wake"].push_back({
            {"async_io", async}, {"material", material}, {"covered", covered}, {"downward", downward},
            {"accepted", async || ready}, {"cy", section.y},
            {"source_cy", UChunkManager::WorldToChunk(source).y}, {"seed_receipts", seeds}, {"falling", falling},
            {"seed_retired", retired}, {"changed", changed}, {"save_owner", save_owner},
            {"no_new_columns", no_new_columns}});
        all_resumed &= (async || ready) && seeds == 1 && retired && changed && save_owner &&
                       no_new_columns && (!downward || falling);
      }
      fluid_arrival_stage = nullptr;
      require(all_resumed, "ordinary disk arrival wakes flow and material contact without manual events");

      UFluidUpdateSet retry;
      PhysicsBudgets retry_budgets;
      retry_budgets.LiquidQueueHardLimit = 3;
      retry_budgets.LiquidQueueSoftLimit = 1;
      retry_budgets.FluidBlocksPerTickMax = 2;
      retry.SetBudgets(retry_budgets);
      for (int x = 0; x < 9; ++x)
        retry.Enqueue({x, -46, 0});
      std::vector<glm::ivec3> processed;
      size_t peak_retry_depth = retry.Size();
      for (int tick = 0; tick < 10; ++tick)
      {
        const auto cells = retry.PopBudgeted();
        processed.insert(processed.end(), cells.begin(), cells.end());
        peak_retry_depth = std::max(peak_retry_depth, retry.Size());
      }
      bool ordered = processed.size() == 9;
      for (size_t i = 0; i < processed.size(); ++i)
        ordered &= processed[i] == glm::ivec3(static_cast<int>(i), -46, 0);
      report["fluid_queue_retry_budget"] = {{"processed", processed.size()},
          {"ordered", ordered}, {"peak_depth", peak_retry_depth}, {"drops", retry.GetStats().Dropped},
          {"queue_empty", retry.Size() == 0}};
      require(ordered && peak_retry_depth == 3 && retry.GetStats().Dropped == 6 && retry.Size() == 0,
              "fluid retry preserves the unserved suffix when its queue refills");
    });
    runIndependent(__LINE__, [&] {
      struct RestoreDeadline
      {
        UFrameDeadline saved = UFrameDeadline::Get();
        ~RestoreDeadline() { UFrameDeadline::Get() = saved; }
      } restore;

      enum class SeedCase { Repeat, Unload, FixedOrder, Competing };
      bool all_passed = true;
      for (const auto mode : {SeedCase::Repeat, SeedCase::Unload, SeedCase::FixedOrder, SeedCase::Competing})
      {
        const bool fixed_order = mode == SeedCase::FixedOrder;
        const bool competing = fixed_order || mode == SeedCase::Competing;
        auto owner = std::make_unique<UWorld>(nullptr, nullptr);
        auto &world = *owner;
        auto defs = std::make_shared<UBlockDefinitionStorage>();
        BlockDefinition stone, water;
        stone.Name = "stone";
        stone.Physics = BlockPhysicsProfile::Solid();
        water.Name = "water";
        water.Physics = BlockPhysicsProfile::FromPreset("water");
        water.Render.Style = BlockRenderStyle::Fluid;
        water.Render.Transparent = true;
        defs->ReplaceAll({{8, stone}, {10, water}}, {{"stone", 8}, {"water", 10}});
        world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, defs);
        world.BlockWorld.SetFluidDefinitions(defs.get());
        world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
        world.AllowProceduralFill = false;
        ProceduralSettings settings;
        settings.Generator = ProceduralGenerator::Flat;
        settings.MinHeight = -48;
        settings.MaxHeight = -33;
        settings.FillWater = false;
        settings.AsyncChunkIo = false;
        settings.AsyncChunkGeneration = false;
        settings.AsyncRelight = false;
        world.SetProceduralSettings(settings);
        RenderSettings render;
        render.Lighting = LightingMode::Flat;
        render.LightingModeExplicit = true;
        render.AsyncMeshing = false;
        render.GpuPackedMeshing = false;
        world.SetRenderSettings(render);
        world.SetRenderDistanceChunks(1);
        world.SetSpawnPoint(BlockCenter({8, -40, 8}));
        world.SetLastMovementFrameMs(1);
        world.SetPhysicsProfile(PhysicsProfile::Standard);
        PhysicsFeatureFlags flags;
        flags.EnableFluids = true;
        flags.LiquidShadowMode = false;
        world.SetPhysicsFeatureFlags(flags);
        auto budgets = world.GetPhysicsBudgets();
        budgets.LiquidQueueHardLimit = 1;
        budgets.LiquidQueueSoftLimit = 1;
        budgets.FluidBlocksPerTickMax = 1;
        world.SetPhysicsBudgets(budgets);

        const char *name = fixed_order ? "fixed-order" : competing ? "competing" :
            mode == SeedCase::Repeat ? "repeat" : "unload";
        const auto folder = root / (std::string("fluid-seed-") + name);
        fs::create_directories(folder / "chunks");
        world.SetWorldFolderPath(folder.string());
        auto &streaming = *world.Streaming;
        streaming.InitStreamerCallbacks(world);
        auto &streamer = *streaming.GetStreamer();
        streamer.SetKeepPrefetchMargin(0);
        streamer.SetMaxLoadOpsPerFrame(4);
        streamer.SetMaxUnloadOpsPerFrame(8);
        auto &chunks = world.BlockWorld.GetChunkManager();
        const glm::ivec3 first(0, -3, 0), second(2, -3, 0);
        const glm::ivec3 distant(competing ? -4 : 64, -3, 0);
        const glm::ivec3 early(7, 8, 1), late(7, 8, 13);
        const glm::ivec3 step(1, 0, 0);
        const auto world_cell = [](glm::ivec3 section, glm::ivec3 local)
        { return section * CHUNK_SIZE + local; };
        const auto pair = [&](UChunk &frame, glm::ivec3 emitter, bool enabled)
        {
          const auto receiver = emitter + step;
          frame.SetBlockLocal(emitter, enabled ? 10 : 8);
          if (enabled)
            frame.SetFluidLocal(emitter, FluidCellState::Source().WithKind(FluidKind::Water));
          frame.SetBlockLocal(emitter - step, 8);
          frame.SetBlockLocal(receiver + step, 8);
          for (const auto wall : {glm::ivec3(0, -1, 0), glm::ivec3(0, 1, 0),
                                  glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1)})
          {
            frame.SetBlockLocal(emitter + wall, 8);
            frame.SetBlockLocal(receiver + wall, 8);
          }
        };
        const auto load = [&](const UChunk &frame)
        {
          const auto section = frame.GetCoord();
          const glm::ivec3 ground(section.x, 0, section.z);
          require(world.GetChunkStorage().SaveChunk(section, frame, folder.string(), *world.BlockRegistry) &&
                      streamer.EnsureChunkLoaded(ground, true) && chunks.HasDecodedTerrainSlice(section),
                  "load seed lifecycle fixture through normal disk admission");
        };
        const auto find_work = [&](glm::ivec3 section) -> const DeferredPhysicsSeed *
        {
          const auto it = streaming.DeferredPhysicsSeedBySection.find(section);
          return it == streaming.DeferredPhysicsSeedBySection.end() ? nullptr : &*it->second;
        };
        const auto frame_tick = [&](bool run_physics)
        {
          UFrameDeadline::Get().BeginFrame(5000);
          world.AdvanceStreamingFrameEpoch();
          if (competing)
          {
            // Exercise the same work drain at the boundary after a healthy
            // frame grants both lanes their section budgets.
            if (fixed_order)
              streaming.GiveFarPhysicsSeedTurn = false;
            const auto deadline = std::chrono::high_resolution_clock::now() + std::chrono::seconds(1);
            streaming.DrainTerrainPhysicsSeeds(world, first, world.GetStreamingFocusRadius(),
                {2, {1, 8}, deadline}, {1, {1, 8}, deadline});
          }
          else
          {
            world.DrainTerrainRelightQueueBudget(8);
            auto &mesh = world.GetMeshService();
            for (const auto section : {first, distant})
              if (chunks.HasChunk(section) &&
                  (!mesh.HasDrawableGreedyMesh(section) || mesh.IsChunkMeshDirty(section)))
                mesh.RebuildChunkImmediate(world.BlockWorld, *world.BlockRegistry, section);
            streaming.TickAsyncChunkSystems(world);
          }
          if (run_physics)
          {
            ++world.PhysicsTickCounter;
            world.BlockPhysicsService->TickBlockPhysics(world);
            if (!competing)
              world.ChunkDirtyService->DrainRebuildQueues(world);
          }
        };
        const auto is_wet = [&](glm::ivec3 section, glm::ivec3 emitter)
        { return world.BlockWorld.GetBlock(world_cell(section, emitter + step)) == 10; };

        if (competing)
        {
          std::vector<glm::ivec3> local_emitters;
          for (int z = 1; z <= 9; z += 2)
            for (int y = 2; y <= 10; y += 2)
              local_emitters.push_back({7, y, z});
          for (const auto section : {first, second})
          {
            UChunk frame(section);
            for (const auto emitter : local_emitters)
              pair(frame, emitter, true);
            load(frame);
          }
          UChunk far_frame(distant);
          pair(far_frame, late, true);
          load(far_frame);
          int first_frame = 0, second_frame = 0, far_frame_done = 0, near_done = 0;
          size_t peak_depth = 0;
          bool far_scanned = false;
          for (int tick = 1; tick <= 320; ++tick)
          {
            frame_tick(true);
            if (const auto *far_work = find_work(distant))
              far_scanned |= far_work->Frontier.Cell > 0;
            peak_depth = std::max(peak_depth, world.BlockPhysicsService->GetFluidQueueStats().Depth);
            if (first_frame == 0 && is_wet(first, local_emitters.front())) first_frame = tick;
            if (second_frame == 0 && is_wet(second, local_emitters.front())) second_frame = tick;
            if (far_frame_done == 0 && is_wet(distant, late)) far_frame_done = tick;
            if (near_done == 0 && std::all_of(local_emitters.begin(), local_emitters.end(),
                [&](glm::ivec3 emitter) { return is_wet(first, emitter) && is_wet(second, emitter); }))
              near_done = tick;
            if (near_done != 0 && far_frame_done != 0 && streaming.DeferredPhysicsSeedQueue.empty())
              break;
          }
          const bool retired = streaming.DeferredPhysicsSeedQueue.empty() && streaming.DeferredPhysicsSeedBySection.empty();
          const bool shared_progress = first_frame > 0 && second_frame > 0 && far_frame_done > 0 &&
              near_done > std::max({first_frame, second_frame, far_frame_done});
          const auto count_wet = [&](glm::ivec3 section)
          {
            return std::count_if(local_emitters.begin(), local_emitters.end(),
                [&](glm::ivec3 emitter) { return is_wet(section, emitter); });
          };
          const auto result_key = fixed_order ? "fluid_seed_fixed_order_control" : "fluid_seed_competing_sections";
          report[result_key] = {{"near_first_frame", first_frame},
              {"near_second_frame", second_frame}, {"far_first_frame", far_frame_done},
              {"near_done_frame", near_done}, {"peak_depth", peak_depth}, {"all_retired", retired},
              {"far_scanned", far_scanned},
              {"near_first_wet", count_wet(first)}, {"near_second_wet", count_wet(second)},
              {"all_progress_before_near_completion", shared_progress}};
          const bool expected_order = fixed_order ? far_frame_done > near_done : shared_progress;
          all_passed &= expected_order && near_done > 0 && retired && peak_depth <= 1;
          continue;
        }

        UChunk initial(first);
        pair(initial, early, false);
        pair(initial, late, true);
        load(initial);
        world.ForceEnqueueFluidAt({15, -48, 15});
        for (int tick = 0; tick < 8 && find_work(first) && find_work(first)->Frontier.Cell == 0; ++tick)
          frame_tick(false);
        const auto *held_work = find_work(first);
        require(held_work && held_work->Frontier.Cell > 0 && !is_wet(first, late),
                "capacity control retains a genuinely started section scan");
        const auto held = held_work->Frontier;
        const auto same_cursor = [&](const DeferredPhysicsSeed *work)
        { return work && work->Frontier.Cell == held.Cell && work->Frontier.Action == held.Action; };

        if (mode == SeedCase::Repeat)
        {
          world.BlockWorld.SetBlock(world_cell(first, early), 10);
          const glm::ivec3 ground(first.x, 0, first.z);
          for (int request = 0; request < 12; ++request)
            streaming.QueueLoadedTerrainPhysics(world, ground, first.y);
          const auto *repeat = find_work(first);
          const bool coalesced = repeat == held_work && same_cursor(repeat) && repeat->Rescan &&
              streaming.DeferredPhysicsSeedQueue.size() == 1 && streaming.DeferredPhysicsSeedBySection.size() == 1;
          bool late_before_early = false;
          for (int tick = 0; tick < 28 && find_work(first); ++tick)
          {
            frame_tick(true);
            late_before_early |= is_wet(first, late) && !is_wet(first, early);
          }
          const bool both_wet = is_wet(first, late) && is_wet(first, early);
          const bool retired = streaming.DeferredPhysicsSeedQueue.empty() && streaming.DeferredPhysicsSeedBySection.empty();
          report["fluid_seed_same_section_rescan"] = {{"coalesced", coalesced}, {"cursor", held.Cell},
              {"late_before_early", late_before_early}, {"both_wet", both_wet}, {"retired", retired}};
          all_passed &= coalesced && late_before_early && both_wet && retired;
          continue;
        }

        UChunk kept(distant);
        kept.SetBlockLocal({8, 0, 8}, 8);
        load(kept);
        const glm::ivec3 old_ground(first.x, 0, first.z);
        const auto old_incarnation = chunks.GetChunk(first)->GetIncarnation();
        const auto observer = world_cell(distant, {8, 8, 8});
        const auto unload = [&]
        {
          UFrameDeadline::Get().BeginFrame(5000);
          streamer.UnloadPass(observer, BlockCenter(observer), PlayerCapsule{});
        };
        chunks.MarkTerrainColumnReadUnresolved(old_ground);
        unload();
        const bool veto_kept_cursor = chunks.HasChunk(first) && same_cursor(find_work(first)) && find_work(distant);
        require(streamer.EnsureChunkLoaded(old_ground, true) &&
                    !chunks.HasUnresolvedTerrainColumnRead(old_ground) &&
                    same_cursor(find_work(first)),
                "normal disk retry clears the read veto and retains the pending cursor");
        for (int pass = 0; pass < 8 && chunks.HasChunk(first); ++pass)
          unload();
        const bool unloaded = !chunks.HasChunk(first) && !find_work(first) && find_work(distant) &&
            physics_seed_sections(streaming) == std::vector<glm::ivec3>{distant};
        const bool reloaded = unloaded && streamer.EnsureChunkLoaded(old_ground, true) && chunks.GetChunk(first) &&
            chunks.GetChunk(first)->GetIncarnation() != old_incarnation;
        const auto *fresh = find_work(first);
        const bool fresh_cursor = reloaded && fresh && fresh->Frontier.Cell == 0 && fresh->Frontier.Action == 0 && !fresh->Rescan;
        for (int tick = 0; tick < 28 && find_work(first); ++tick)
          frame_tick(true);
        const bool fresh_drained = is_wet(first, late) && !find_work(first);
        report["fluid_seed_unload_reload"] = {{"veto_kept_cursor", veto_kept_cursor},
            {"old_cursor", held.Cell}, {"unloaded", unloaded}, {"fresh_cursor", fresh_cursor},
            {"fresh_drained", fresh_drained}};
        all_passed &= veto_kept_cursor && unloaded && fresh_cursor && fresh_drained;
      }
      require(all_passed, "fluid section scans retain, retire and fairly share actual streaming work");
    });
    runIndependent(__LINE__, [&] {
      auto owner = std::make_unique<UWorld>(nullptr, nullptr);
      auto &world = *owner;
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      ProceduralSettings settings;
      settings.MinHeight = -48;
      settings.MaxHeight = -17;
      settings.SeaLevel = -32;
      settings.AsyncChunkIo = true;
      settings.AsyncRelight = false;
      world.SetProceduralSettings(settings, false);
      world.SetSpawnPoint({8, -45, 8});
      world.Streaming->InitStreamerCallbacks(world);
      auto &streamer = *world.Streaming->GetStreamer();
      streamer.SetKeepPrefetchMargin(0);
      streamer.SetRenderDistance(1);
      streamer.SetRequiredDataDomain({0, 0, 0}, 0);
      const auto limit = streamer.GetTerrainColumnAdmissionLimit();
      require(limit == 50, "async result fixture uses the configured terrain limit");

      const auto folder = root / "ready-disk-admission";
      fs::create_directories(folder / "chunks");
      world.SetWorldFolderPath(folder.string());
      auto &persistence = *world.Persistence;
      auto &storage = persistence.GetChunkStorage();
      auto &io = *persistence.AsyncChunkIo;
      auto &chunks = world.BlockWorld.GetChunkManager();
      const glm::ivec3 admitted(0, 0, 0), deferred(1, 0, 0), resident(3, 0, 0), control(4, 0, 0);
      const auto cell = [](glm::ivec3 ground, int cy) {
        return glm::ivec3(ground.x, cy, ground.z) * CHUNK_SIZE + glm::ivec3(1, 1, 1);
      };
      const auto write_column = [&](glm::ivec3 ground) {
        for (int cy = -3; cy <= -2; ++cy)
        {
          const glm::ivec3 slice(ground.x, cy, ground.z);
          UChunk chunk(slice);
          chunk.SetBlockLocal({1, 1, 1}, 8);
          require(storage.SaveChunk(slice, chunk, folder.string(), *world.BlockRegistry),
                  "ready disk admission writes a real signed slice");
        }
      };
      const auto enqueue = [&](glm::ivec3 ground, uint64_t demand, bool install_base = false) {
        write_column(ground);
        if (install_base)
        {
          const glm::ivec3 base(ground.x, -3, ground.z);
          require(storage.LoadChunk(base, world.BlockWorld, folder.string(), *world.BlockRegistry) == 1 &&
                      chunks.HasDecodedTerrainSlice(base),
                  "resident peer already owns its decoded lower slice");
        }
        require(persistence.RequestAsyncTerrainColumnLoad(world, ground, demand) == TerrainColumnRead::Pending,
                "ready disk admission accepts the real saved column");
      };
      for (int i = 0; i < static_cast<int>(limit) - 2; ++i)
        world.BlockWorld.SetBlock(cell({-60 - i, 0, 0}, -3), 8);
      enqueue(admitted, 125001);
      enqueue(deferred, 125002);
      enqueue(resident, 125003, true);
      const auto pending_owner = persistence.PendingAsyncColumnLoadSlices.at(deferred).cancellation;
      require(io.WaitIdleFor(std::chrono::seconds(5)) && io.GetLoadResultQueueDepth() == 6,
              "both signed slices of all three disk requests are ready");
      const auto first = persistence.TickAsyncChunkIo(world, 10, 200.0, limit);
      require(first.applied_slices_n == 1 && chunks.HasResidentTerrainColumn(admitted) &&
                  chunks.GetResidentTerrainColumnCount() == limit && !chunks.HasResidentTerrainColumn(deferred),
              "last available slot is used once even with several ready columns");
      persistence.TickAsyncChunkIo(world, 10, 200.0, limit);
      require(world.BlockWorld.GetBlock(cell(admitted, -3)) == 8 &&
                  world.BlockWorld.GetBlock(cell(admitted, -2)) == 8 &&
                  world.BlockWorld.GetBlock(cell(resident, -2)) == 8 &&
                  !persistence.IsTerrainColumnDiskLoadPending(resident) &&
                  !persistence.IsTerrainColumnDiskLoadPending(admitted),
              "admitted and already resident columns finish while another read is held");
      const auto held = persistence.TickAsyncChunkIo(world, 10, 200.0, limit);
      require(held.selected_loads_n == 0 && io.GetLoadResultQueueDepth() == 2 &&
                  io.GetOutstandingLoadCount() == 2 &&
                  persistence.PendingAsyncColumnLoadSlices.at(deferred).cancellation == pending_owner &&
                  !chunks.HasResidentTerrainColumn(deferred),
              "ready but blocked disk slices keep their exact owner and credits");
      chunks.RemoveChunk({-60, -3, 0});
      persistence.TickAsyncChunkIo(world, 10, 200.0, limit);
      persistence.TickAsyncChunkIo(world, 10, 200.0, limit);
      require(chunks.GetResidentTerrainColumnCount() == limit && io.GetOutstandingLoadCount() == 0 &&
                  !persistence.IsTerrainColumnDiskLoadPending(deferred) &&
                  world.BlockWorld.GetBlock(cell(deferred, -3)) == 8 &&
                  world.BlockWorld.GetBlock(cell(deferred, -2)) == 8,
              "the held demand completes both signed slices after one slot retires");

      enqueue(control, 125004);
      require(io.WaitIdleFor(std::chrono::seconds(5)) && io.GetLoadResultQueueDepth() == 2,
              "unrestricted drain control holds a real completed column");
      persistence.TickAsyncChunkIo(world, 10, 200.0);
      require(chunks.GetResidentTerrainColumnCount() == limit + 1 &&
                  world.BlockWorld.GetBlock(cell(control, -2)) == 8,
              "unrestricted drain demonstrates the old ready-result overshoot");
      report["ready_disk_residency_admission"] = {{"status", "PASS"}, {"resident_limit", limit},
          {"held_load_credits", 2}, {"resident_slices_completed", true},
          {"same_demand_resumed", true}, {"unrestricted_count", limit + 1}};

      struct EntryPopulator final : IUChunkPopulator
      {
        glm::ivec3 required{0}, spill{0};
        ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override
        {
          ChunkPopulateResult result;
          result.coord = request.chunkCoord;
          result.token = request.token;
          const auto block = [](glm::ivec3 column) {
            return glm::ivec3(column.x * CHUNK_SIZE + 1, -47, column.z * CHUNK_SIZE + 1);
          };
          result.buffer.SetBlock(block(result.coord), 8);
          if (result.coord == required)
            result.buffer.SetBlock(block(spill), 8);
          return result;
        }
      };
      // Keep the populator alive until the replacement scheduler has joined.
      EntryPopulator populator;
      auto &streaming = *world.Streaming;
      struct RestoreScheduler
      {
        std::unique_ptr<UChunkLoadScheduler> &scheduler;
        std::unique_ptr<UChunkLoadScheduler> previous;
        ~RestoreScheduler() { scheduler = std::move(previous); }
      } restore{streaming.ChunkScheduler, std::move(streaming.ChunkScheduler)};
      streaming.ChunkScheduler = std::make_unique<UChunkLoadScheduler>(
          populator, streaming.GetChunkGenTokens());
      auto &scheduler = *streaming.ChunkScheduler;
      const auto ready_generation = [&](glm::ivec3 ground, int priority) {
        scheduler.RequestLoad(ground, priority, settings);
        require(scheduler.StartQueuedGenerationWorkers(1) == 1,
                "admit a real ready generation result before entry");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!scheduler.GetCompletedReadyCount() && std::chrono::steady_clock::now() < deadline)
          std::this_thread::yield();
        require(scheduler.GetCompletedReadyCount() == 1,
                "generation fixture holds one completed result");
      };
      world.SetRenderDistanceChunks(1);
      const auto required_domain = RequiredWorldDomain::ForRenderDistance(
          world.GetRequiredPresentationRadius(), world.RequiresLightingLitGate());
      const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
      streamer.SetRequiredDataDomain(focus, required_domain.data);
      const auto warm_limit = streamer.GetTerrainColumnAdmissionLimit();
      std::vector<glm::ivec3> retained_columns;
      for (int i = 0; chunks.GetResidentTerrainColumnCount() < warm_limit + 2; ++i)
      {
        retained_columns.emplace_back(-200 - i, -3, 0);
        world.BlockWorld.SetBlock(retained_columns.back() * CHUNK_SIZE + glm::ivec3(1), 8);
      }
      const glm::ivec3 old_unrestricted(40, 0, -1);
      ready_generation(old_unrestricted, 0);
      scheduler.Tick(world.BlockWorld, 1, 0);
      const bool unrestricted = scheduler.IsCommitted(old_unrestricted) &&
          chunks.GetResidentTerrainColumnCount() == warm_limit + 3;
      require(unrestricted, "the previous unrestricted generation drain installs an optional column past the limit");

      const glm::ivec3 cold_disk(focus.x, 0, focus.z + 1);
      const glm::ivec3 optional_disk(focus.x + required_domain.data + 20, 0, focus.z);
      const glm::ivec3 optional_ready(optional_disk.x + 1, 0, optional_disk.z);
      const glm::ivec3 optional_requested(optional_disk.x + 2, 0, optional_disk.z);
      populator.required = {focus.x, 0, focus.z - required_domain.data};
      populator.spill = populator.required + glm::ivec3(0, 0, -1);
      enqueue(optional_disk, 125005);
      const auto held_disk = persistence.PendingAsyncColumnLoadSlices.at(optional_disk).cancellation;
      std::vector<glm::ivec3> optional_plans;
      for (size_t i = 1; i < UWorldPersistence::kMaxPendingTerrainColumnLoads - 1; ++i)
      {
        optional_plans.emplace_back(optional_disk.x + 5 + static_cast<int>(i), 0, optional_disk.z);
        enqueue(optional_plans.back(), 125100 + i);
      }
      const auto optional_credits = 2 * (optional_plans.size() + 1);
      require(io.WaitIdleFor(std::chrono::seconds(5)) && io.GetLoadResultQueueDepth() == optional_credits,
              "the ordinary plan capacity holds real ready disk slices");
      write_column(cold_disk);
      const bool ordinary_plan_reserved =
          persistence.RequestAsyncTerrainColumnLoad(world, cold_disk, 125006) == TerrainColumnRead::Deferred;
      require(ordinary_plan_reserved, "an ordinary cold request cannot consume the final read plan");

      // Fill the remaining ordinary read credits with obsolete, synthetic
      // completions so the required request must use the final credit.
      while (io.GetOutstandingLoadCount() < UAsyncChunkIO::kMaxOutstandingLoads - 1)
      {
        const auto n = io.GetOutstandingLoadCount();
        const glm::ivec3 stale(-400 - static_cast<int>(n), -3, -9);
        require(io.RequestLoad(stale, storage, *world.BlockRegistry, folder.string(),
                              {{stale.x, 0, stale.z}, 1}, {}, 126000 + n),
                "fill the last ordinary read credits");
      }
      ready_generation(optional_ready, -80);
      scheduler.RequestLoad(optional_requested, -100, settings);
      scheduler.RequestLoad(populator.required, 0, settings);
      const auto ready_token = streaming.GetChunkGenTokens().Current(optional_ready).sequence;
      const auto request_token = streaming.GetChunkGenTokens().Current(optional_requested).sequence;
      const auto before_warmup = chunks.GetResidentTerrainColumnCount();
      world.SetEnterSessionPhase(EnterSessionPhase::GpuWarmup);
      require(streaming.RefreshTerrainAdmission(world) == warm_limit, "entry shares the normal threshold");
      require(persistence.RequestAsyncTerrainColumnLoad(world, cold_disk, 125006) == TerrainColumnRead::Pending,
              "required startup terrain can take the final plan");
      const auto full_read_credit = io.GetOutstandingLoadCount();
      require(full_read_credit == UAsyncChunkIO::kMaxOutstandingLoads,
              "required startup terrain takes the reserved read credit immediately");
      const auto tick_until = [&](auto settled) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!settled() && std::chrono::steady_clock::now() < deadline)
        {
          const auto threshold = streaming.RefreshTerrainAdmission(world);
          const auto *entry = streamer.GetEntryTerrainReserve();
          scheduler.Tick(world.BlockWorld, 3, 3, 0.0, false, threshold, entry);
          persistence.TickAsyncChunkIo(world, 16, 200.0, threshold, entry);
          std::this_thread::yield();
        }
        require(settled(), "await the required terrain owners through both production drains");
      };
      tick_until([&] {
        return scheduler.IsCommitted(populator.required) &&
            !persistence.IsTerrainColumnDiskLoadPending(cold_disk) &&
            io.GetOutstandingLoadCount() == optional_credits;
      });
      const auto *reserve = streamer.GetEntryTerrainReserve();
      const auto after_warmup = chunks.GetResidentTerrainColumnCount();
      const bool required_complete = reserve && reserve->Contains(cold_disk) && reserve->Contains(populator.required) &&
          !reserve->Contains(populator.spill) && !reserve->Contains(optional_disk) &&
          world.BlockWorld.GetBlock(cell(cold_disk, -3)) == 8 &&
          world.BlockWorld.GetBlock(cell(cold_disk, -2)) == 8 &&
          world.BlockWorld.GetBlock(cell(populator.required, -3)) == 8 &&
          world.BlockWorld.GetBlock(cell(populator.spill, -3)) == 8;
      const bool optional_held = !chunks.HasResidentTerrainColumn(optional_disk) &&
          !chunks.HasResidentTerrainColumn(optional_ready) && !chunks.HasResidentTerrainColumn(optional_requested) &&
          scheduler.GetState(optional_ready) == ChunkLoadState::Ready &&
          scheduler.GetState(optional_requested) == ChunkLoadState::Requested &&
          io.GetOutstandingLoadCount() == optional_credits &&
          persistence.PendingAsyncColumnLoadSlices.at(optional_disk).cancellation == held_disk;
      require(required_complete && optional_held && after_warmup == before_warmup + 3 &&
                  chunks.HasChunk(retained_columns.front()),
              "warmup admits exact required work and the whole generated spill while preserving optional owners and resident data");

      world.SetEnterSessionPhase(EnterSessionPhase::Done);
      world.EnterLitGateActive = true;
      const bool gate_only = streaming.RefreshTerrainAdmission(world) == warm_limit &&
          streamer.GetEntryTerrainReserve() && streamer.GetEntryTerrainReserve()->Contains(cold_disk);
      world.EnterLitGateActive = false;
      require(gate_only, "first-paint repair retains required admission after the enter session ends");
      for (const auto &column : optional_plans)
        persistence.CancelAsyncTerrainColumnLoad(world, column);
      while (chunks.GetResidentTerrainColumnCount() + 4 > warm_limit)
      {
        chunks.RemoveChunk(retained_columns.back());
        retained_columns.pop_back();
      }
      tick_until([&] {
        return scheduler.IsCommitted(optional_ready) && scheduler.IsCommitted(optional_requested) &&
            !persistence.IsTerrainColumnDiskLoadPending(optional_disk);
      });
      const bool resumed = !streamer.GetEntryTerrainReserve() &&
          streaming.GetChunkGenTokens().Current(optional_ready).sequence == ready_token &&
          streaming.GetChunkGenTokens().Current(optional_requested).sequence == request_token &&
          world.BlockWorld.GetBlock(cell(optional_disk, -2)) == 8 &&
          chunks.GetResidentTerrainColumnCount() <= warm_limit && !io.GetOutstandingLoadCount();
      require(resumed, "held optional reads and generation resume without a new identity after capacity returns");
      report["entry_terrain_residency"] = {{"status", "PASS"}, {"normal_limit", warm_limit},
          {"required_data_radius", required_domain.data}, {"normal_unrestricted_control", unrestricted},
          {"before_warmup", before_warmup}, {"after_warmup", after_warmup},
          {"required_disjoint_columns", after_warmup - before_warmup}, {"required_complete", required_complete},
          {"whole_spill_preserved", true}, {"optional_held", optional_held}, {"same_owners_resumed", resumed},
          {"gate_only_reserve", gate_only}, {"ordinary_plan_reserved", ordinary_plan_reserved},
          {"required_read_credit_high_water", full_read_credit}, {"optional_loads_held", optional_credits}};
    });
    report["texture_atlas_construction"]=RunTextureAtlasConstructionProbe(root/"texture-atlas");
    const auto json_sources=GetCatalogJsonSourceSnapshot();
    const auto feature_candidate=BoundCatalogCandidateSource(CatalogCandidateKind::Features,{});
    const auto refs_candidate=BoundCatalogCandidateSource(CatalogCandidateKind::Refs,{});
    report["catalog_candidate_fixed_terms"]={{"schema","catalog-candidate-fixed-terms.v1"},
        {"supported",feature_candidate.supported && refs_candidate.supported},
        {"feature_and_diagnostic_shared_blocks",feature_candidate.shared_blocks_bytes},
        {"refs_shared_block",refs_candidate.shared_blocks_bytes},
        {"scope","Compiled coallocation terms included in per-input candidate bound;not native construction peak or process cap. Input DOM/prior pubs/platform terms separate."}};
    GlogResourceCensus glog_resources{};bool glog_resources_ok=false;
#if defined(CUBATARIUM_GLOG_RESOURCE_SOURCE)
    glog_resources_ok=CubatariumGlogResourceSource(glog_resources.data(),glog_resources.size());
#endif
    report["glog_resource_source"]={{"schema","glog-resource-native.v1"},{"query_ok",glog_resources_ok},{"fields",glog_resources},
        {"scope","Quiescent selected retained C++ resources only;custom/stdio/CRT/VLOG/symbolizer/signal/utility/process terms separate."}};
    const auto allocator_owners=GetAllocatorOwnerLayout();
    report["allocator_owner_source"]={{"schema","allocator-owner-native.v1"},{"supported",allocator_owners.supported},
        {"requests",allocator_owners.requests},{"reserve_callback_requests",allocator_owners.reserve_callback_bytes},
        {"release_callback_requests",allocator_owners.release_callback_bytes},
        {"scope","Compiled shared object/control profiles only;complete identity-deduplicated owner domains and E10/E11 overlap required separately."}};
    const auto runtime_inline=GetRuntimeCoreInlineLayout();const auto pipeline_inline=GetPipelineRuntimeInlineLayout();
    report["runtime_inline_source"]={{"schema","runtime-inline-native.v1"},{"widths",runtime_inline.widths},
        {"present",runtime_inline.present},{"supported",runtime_inline.supported},{"pipeline_whole",pipeline_inline.whole},
        {"pipeline_children",pipeline_inline.children},{"population_globals",pipeline_inline.global},{"population_clocks",pipeline_inline.clocks},
        {"scope","Actual native compiled20 named core fixed/TLS rows only;no dynamic/loader/renderer/process bound or inferred thread count."}};
    const auto filesystem_layout=GetCatalogFilesystemLayout();
    report["filesystem_source_layout"]={{"schema","filesystem-source-layout.v1"},{"supported",filesystem_layout.supported},
        {"simple_shared_block",filesystem_layout.simple_shared_block},{"recursive_shared_block",filesystem_layout.recursive_shared_block},
        {"handle_cell",filesystem_layout.handle_cell},{"iterator_inline",filesystem_layout.iterator_inline},
        {"recursive_iterator_inline",filesystem_layout.recursive_iterator_inline},{"entry_inline",filesystem_layout.entry_inline},
        {"creator_inline",filesystem_layout.creator_inline},{"find_data_inline",filesystem_layout.find_data_inline},
        {"filesystem_error_object",filesystem_layout.filesystem_error_object},{"system_error_object",filesystem_layout.system_error_object},
        {"error_code_inline",filesystem_layout.error_code_inline},
        {"scope","Compiled MSVC Release layout only;native does not sample all scan path/depth high-water domains or OS/CRT heap."}};
    report["catalog_json_sources"]={{"schema","catalog-json-source-model.v1"},
        {"active_parsers",json_sources.active},{"peak_active_parsers",json_sources.peak_active},
        {"completed",json_sources.completed},{"failed",json_sources.failed},{"largest_input_bytes",json_sources.largest_input},
        {"largest_requested_heap_upper",json_sources.largest_requested_heap_upper},{"attempts_by_kind",json_sources.attempts},
        {"largest_model_shape",{{"bytes",json_sources.largest_bound_shape.bytes},{"values",json_sources.largest_bound_shape.values},
          {"objects",json_sources.largest_bound_shape.objects},{"arrays",json_sources.largest_bound_shape.arrays},
          {"keys",json_sources.largest_bound_shape.keys},{"strings",json_sources.largest_bound_shape.strings},
          {"string_bytes",json_sources.largest_bound_shape.string_bytes},{"max_depth",json_sources.largest_bound_shape.max_depth},
          {"kind",static_cast<size_t>(json_sources.largest_bound_shape.kind)},{"success",json_sources.largest_bound_shape.success}}},
        {"shape_inline_bytes",sizeof(CatalogJsonSourceShape)},{"process_counters_inline_bytes",sizeof(CatalogJsonSourceSnapshot)},
        {"document_inline_bytes",sizeof(CatalogJsonDocument)},{"sax_inline_bytes",sizeof(detail::CatalogJsonSax)},
        {"scope","Per-source MSVC container/parser/destructor request model;not measured heap or simultaneous process peak;no compiled candidate/publication/CRT/GL cap"}};
    const auto stbi_process=GetStbiProcessAllocationSnapshot();
    report["stbi_process_allocation"]={{"schema","stbi-allocation-requests.v1"},
        {"live_payload_bytes",stbi_process.live_payload_bytes},{"live_request_bytes",stbi_process.live_request_bytes},
        {"live_allocations",stbi_process.live_allocations},{"reserved_request_bytes",stbi_process.reserved_request_bytes},
        {"peak_admitted_request_bytes",stbi_process.peak_admitted_request_bytes},
        {"header_bytes_per_allocation",StbiAllocationHeaderBytes()},{"ledger_inline_bytes",sizeof(UStbiAllocationLedger)},
        {"scope","All linked STBI hooks only; admitted peak includes pending malloc reservations and prefix,not total heap/RSS/GPU/streams"}};
    const auto catalog_content=CaptureWorldGenContentSnapshot();
    const auto catalog_blocks=core.BlockDefinitionsInstance ? core.BlockDefinitionsInstance->GetCatalogSnapshot() : nullptr;
    CatalogResourceRoots catalog_resources;
    catalog_resources.merge=core.BlockMergeRegistryInstance;catalog_resources.placeholder=core.GetPlaceholderCache();
    catalog_resources.texture_bases=core.TextureBaseStorageInstance;catalog_resources.texture_cubes=core.TextureCubeStorageInstance;
    catalog_resources.block_storage=core.BlockDefinitionsInstance;
    catalog_resources.registry=core.WorldInstance ? core.WorldInstance->BlockRegistry.get() : nullptr;
    catalog_resources.active_pack_directory=true;catalog_resources.calling_thread_reads=true;
    const auto storage=MeasureCatalogStorage(&catalog_content,1,&catalog_blocks,1,core.ObjectLibraryInstance,catalog_resources);
    const std::array<WorldGenContentSnapshot,2> catalog_duplicates={catalog_content,catalog_content};
    const auto duplicate_storage=MeasureCatalogStorage(catalog_duplicates.data(),catalog_duplicates.size(),&catalog_blocks,1,core.ObjectLibraryInstance,catalog_resources);
    require(!storage.overflow && duplicate_storage.known_storage_bytes==storage.known_storage_bytes &&
        duplicate_storage.shared_owners==storage.shared_owners && duplicate_storage.msvc_unordered_extra_bytes==storage.msvc_unordered_extra_bytes &&
        duplicate_storage.msvc_tree_extra_bytes==storage.msvc_tree_extra_bytes && duplicate_storage.msvc_list_extra_bytes==storage.msvc_list_extra_bytes,
        "catalog storage census duplicates shared payload or container metadata");
    report["catalog_storage"]={{"schema","catalog-storage-census.v2"},
        {"scope","Supplied worldgen/definition/prefab/merge/texture/placeholder roots, active directory and calling-thread reads. Known storage excludes separate container metadata, shared control/upstream, GPU allocations and unsupplied other-thread/retired roots. Not total heap/RSS or a cap."},
        {"known_storage_bytes",storage.known_storage_bytes},{"object_bytes",storage.object_bytes},
        {"vector_bytes",storage.vector_bytes},{"map_value_bytes",storage.map_value_bytes},
        {"text_bytes",storage.text_bytes},{"diagnostic_bytes",storage.diagnostic_bytes},
        {"list_value_bytes",storage.list_value_bytes},{"tree_tables",storage.tree_tables},{"tree_nodes",storage.tree_nodes},
        {"lists",storage.lists},{"list_nodes",storage.list_nodes},{"msvc_tree_extra_bytes",storage.msvc_tree_extra_bytes},
        {"msvc_list_extra_bytes",storage.msvc_list_extra_bytes},{"calling_thread_inline_bytes",storage.calling_thread_inline_bytes},
        {"vectors",storage.vectors},{"tables",storage.tables},{"nodes",storage.nodes},{"bucket_slots",storage.bucket_slots},
        {"vector_allocations",storage.vector_allocations},{"unordered_model_supported",storage.unordered_model_supported},
        {"msvc_unordered_extra_bytes",storage.msvc_unordered_extra_bytes},
        {"shared_owners",storage.shared_owners},{"snapshot_handle_bytes",storage.input_snapshot_handle_bytes},
        {"packs",storage.Objects(CatalogObjectKind::Pack)},{"biome_registries",storage.Objects(CatalogObjectKind::Biomes)},
        {"feature_configs",storage.Objects(CatalogObjectKind::Features)},{"refs",storage.Objects(CatalogObjectKind::Refs)},
        {"images",storage.Objects(CatalogObjectKind::Image)},{"diagnostic_catalogs",storage.Objects(CatalogObjectKind::Diagnostics)},
        {"block_catalogs",storage.Objects(CatalogObjectKind::Blocks)},{"prefab_indexes",storage.Objects(CatalogObjectKind::PrefabIndex)},
        {"merge_registries",storage.Objects(CatalogObjectKind::Merge)},{"placeholder_caches",storage.Objects(CatalogObjectKind::Placeholder)},
        {"texture_base_stores",storage.Objects(CatalogObjectKind::TextureBases)},{"texture_cube_stores",storage.Objects(CatalogObjectKind::TextureCubes)},
        {"block_stores",storage.Objects(CatalogObjectKind::BlockStorage)},
        {"block_registries",storage.Objects(CatalogObjectKind::Registry)},{"registry_tags",storage.Objects(CatalogObjectKind::RegistryIdentity)},
        {"prefabs",storage.Objects(CatalogObjectKind::Prefab)},{"duplicate_snapshot_deduplicated",true}};
    if(core.WorldInstance) {
      const WorldGenSets *settings[]={&core.WorldInstance->GetWorldGenSets()};
      const auto inputs=MeasureSourceInputStorage(settings,1);
      const WorldGenSets *repeated[]={settings[0],settings[0]};
      const auto duplicate_inputs=MeasureSourceInputStorage(repeated,2);
      require(!inputs.overflow && inputs.settings_roots==1 && duplicate_inputs.settings_roots==1 &&
          inputs.RequestedHeapComponents()==duplicate_inputs.RequestedHeapComponents(),
          "source input census duplicates world settings");
      WorldGenContentSnapshot world_features;
      // Empty-owner alias is a non-owning synchronous view. Never create an
      // independent shared control block for a member of the live UWorld.
      world_features.Features=std::shared_ptr<const ObjectFeatureConfig>(std::shared_ptr<const void>{},
          &core.WorldInstance->GetResolvedObjectFeatures());
      const std::array<WorldGenContentSnapshot,2> with_world={catalog_content,world_features};
      const auto joined=MeasureCatalogStorage(with_world.data(),with_world.size(),&catalog_blocks,1,core.ObjectLibraryInstance,catalog_resources);
      require(!joined.overflow && joined.known_storage_bytes>=storage.known_storage_bytes &&
          joined.shared_owners>=storage.shared_owners,"world resolved feature census invalid");
      report["worldgen_input_storage"]={{"schema","worldgen-input-storage-native.v1"},
          {"settings_roots",inputs.settings_roots},{"settings_inline_bytes",inputs.settings_inline_bytes},
          {"model_supported",inputs.storage.unordered_model_supported},
          {"settings_heap_components",inputs.RequestedHeapComponents()},
          {"settings_known_bytes",inputs.storage.known_storage_bytes},
          {"settings_unordered_metadata",inputs.storage.msvc_unordered_extra_bytes},
          {"settings_large_alignment_extra",inputs.msvc_large_allocation_extra_bytes},
          {"joined_catalog_and_resolved_known_bytes",joined.known_storage_bytes},
          {"resolved_feature_known_delta",joined.known_storage_bytes-storage.known_storage_bytes},
          {"resolved_inline_shell_bytes",sizeof(ObjectFeatureConfig)},
          {"joined_shared_owners",joined.shared_owners},{"joined_feature_configs",joined.Objects(CatalogObjectKind::Features)},
          {"duplicate_settings_deduplicated",true},{"json_roots_observed",0},
          {"scope","Current supplied world settings and resolved feature member only. Settings include actual capacities/MSVC request alignment;inline world member shells separate. Joined catalog census remains known components,not exact heap/RSS/all-version/process cap. No live pre-parsed DOM in this native snapshot;isolated unit covers DOM. No collector owners retained."}};
    }
    // The Flat session deliberately forces CPU backends. Exercise packed
    // retirement under the ordinary desktop policy, on a separate world.
    // Neither test changes the live backend selection or drains its jobs.
    const auto replacement_probe = [&](bool gpu)
    {
      const auto &caps = GetActiveRenderBackendCaps();
      const auto selected_mesher = URenderBackendFactory::Select(caps).Mesher;
      auto &rows = report["mesh_world_replacement"];
      rows.push_back({{"gpu", gpu}, {"status", "FAIL"},
                      {"cpu_forced", caps.ForceCpuBackends},
                      {"packed_allowed", CanUseDesktopPacked(caps)},
                      {"renderer", caps.GlRenderer}, {"version", caps.GlVersion}});
      auto &row = rows.back();
      require(gpu ? CanUseDesktopPacked(caps) && selected_mesher == MesherBackendKind::GpuGreedy
                  : caps.ForceCpuBackends && !CanUseDesktopPacked(caps) &&
                        selected_mesher == MesherBackendKind::CpuGreedy,
              "replacement probe requires the actual backend of the selected session");

      UGpuGreedyMesher gpu_backend;
      SectionRenderLightBindings bindings;
      const auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      const glm::ivec3 coord(0, -3, 0);
      auto owner = std::make_unique<UWorld>(nullptr, nullptr);
      auto &world = *owner;
      world.SetSpawnPoint({8, -40, 8});
      world.ProceduralTemplate.MinHeight = -48;
      world.ProceduralTemplate.MaxHeight = -33;
      world.ProceduralTemplate.SeaLevel = -40;
      world.BlockWorld.SetVerticalProfile({-48, -33, -40});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      RenderSettings settings;
      settings.Lighting = gpu ? LightingMode::Full : LightingMode::Flat;
      settings.LightingModeExplicit = true;
      settings.AsyncMeshing = true;
      settings.GpuPackedMeshing = gpu;
      settings.FrustumCulling = false;
      world.SetRenderSettings(settings);
      require(world.GetLightingPipeline().GetMode() == settings.Lighting,
              "replacement lighting mode must match the backend under test");
      auto &service = world.GetMeshService();
      auto &cache = service.GetCache();
      if (gpu)
      {
        service.SetMesherBackend(&gpu_backend);
        auto *pipeline = cache.GetGpuMeshPipeline();
        require(pipeline && pipeline->IsReady(), "world replacement GPU pipeline initialization");
        cache.SetPrepareRenderLightFn([&](uint64_t epoch,
            const SectionGeometryRenderInputs &geometry, const SectionRenderLightSnapshot &light) {
          return bindings.Prepare(epoch, geometry, light);
        });
      }
      service.SetMeshRebuildFocus({0, 0, 0}, 1, 1);
      service.SetMeshSnapshotBudgetMs(1000);
      service.SetMeshEmergeTotalBudgetMs(1000);
      MeshWorkAdmission admission;
      admission.enforce_schedule_lanes = true;
      admission.max_schedule = admission.first_mesh_schedule = admission.remesh_schedule = 1;
      service.SetMeshWorkAdmission(admission);

      const auto submit = [&](bool successor)
      {
        world.BlockWorld.SetFluidDefinitions(definitions.get());
        world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
        for (int x = 0; x < CHUNK_SIZE; ++x)
          for (int z = 0; z < CHUNK_SIZE; ++z)
            world.BlockWorld.SetBlock({x, -48, z}, 8);
        world.BlockWorld.SetBlock(successor ? glm::ivec3(10, -40, 10) : glm::ivec3(8, -40, 8), 8);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        if (gpu)
        {
          // A Full mesh needs the physical certificate and a real binding
          // for this epoch. The Flat fill helper does no work in Full mode.
          RelightJobSpec spec;
          spec.min_world_y = -48;
          spec.max_world_y = -33;
          auto snapshot = UChunkRelightSnapshot::CaptureSections(world.BlockWorld, spec, {coord});
          const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
          snapshot.SetInputCatalog(catalog);
          const auto result = snapshot.Compute(*world.BlockRegistry);
          require(result.inputs_complete && result.chunks.size() == 1 && result.chunks[0].coord == coord,
                  "world replacement requires a complete section light calculation");
          InstallComputedLight(world.BlockWorld, result.chunks[0], true, true);
          require(world.BlockWorld.RecordLightCalculation(result, catalog) == 1,
                  "world replacement must record the physical field");
          const auto light = world.BlockWorld.CaptureRenderLightSnapshot(coord);
          require(light && bindings.BeginWorld(epoch, light->GeometryInputs().world_geometry_identity,
                                                16, 8u * SectionLightVolume::CellCount, 8),
                  "world replacement light binding must belong to this world");
        }
        else
          world.GetLightingPipeline().FillAllLoadedChunks(world.BlockWorld);
        cache.MarkDirtyPriority(coord);
        const auto *chunk = world.BlockWorld.GetChunkManager().GetChunk(coord);
        require(chunk != nullptr, "world replacement source section absent");
        cache.GetRenderDemandStore().NoteDemand(coord, cache.GetChunkMeshRevision(coord),
            chunk->GetLightFieldRevision(), 0, 1.0, epoch, chunk->GetIncarnation());
        world.NoteChunkSliceLightCalculationSettled(coord);
        require(WaitForProbeMeshCapture(cache, world.BlockWorld, *world.BlockRegistry,
                    coord, cache.GetChunkMeshRevision(coord)), "world replacement actual mesh capture");
        const auto tick = cache.RebuildDirtyChunksWithStats(
            world.BlockWorld, *world.BlockRegistry, 0, 1, false, 0, 1000, true);
        require(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                "world replacement actual worker completes");
        require(cache.GetMeshCompletedSize() == 1, "world replacement worker owns one completion");
        if (gpu || successor)
        {
          // The worker has completed. Give this distinct main-thread drain
          // its own frame budget, independent of GL setup and worker latency.
          const ScopedFrameDeadline deadline(5000);
          const auto drain = service.DrainAsyncMeshResults(world.BlockWorld, *world.BlockRegistry, 1);
          require(!drain.deferred && drain.consumed == 1, "world replacement consumes the exact completion");
        }
      };
      const ScopedFrameDeadline deadline(5000);
      const auto baseline = UPipelineAdmission::Get().GpuPendingBytes();
      submit(false);
      const auto old_epoch = cache.GetCaptureStore().WorldEpoch();
      const bool old_accepted = gpu
          ? cache.GetPendingGpuAppliesCount() == 1 && cache.GetPendingGpuQueuedCount() == 1 &&
                cache.IsPendingGpuApply(coord) && UPipelineAdmission::Get().GpuPendingBytes() > baseline
          : cache.GetMeshCompletedSize() == 1 && cache.GetPendingGpuAppliesCount() == 0;
      row["old_accepted"] = old_accepted;
      row["completed"] = cache.GetMeshCompletedSize();
      row["gpu_queued"] = cache.GetPendingGpuQueuedCount();
      row["gpu_pending"] = cache.GetPendingGpuAppliesCount();
      require(old_accepted, "world replacement retains actual old accepted work");
      auto &fifo = *world.Persistence;
      fifo.EnqueueBoundaryDependencyRelight(world, 0, 0, -48, -33);
      fifo.NoteVisibleFirstMeshRelight({0, 0}, -48, -33);
      fifo.DeferFarRelightColumn({3, 0}, -48, -33, true, "q08_world_retirement");
      require(fifo.IsTerrainColumnRelightQueued({0, 0}) &&
                  fifo.GetTerrainColumnRelightQueueInfo({48, 0}).deferred_far,
              "world retirement has actual queued and deferred work");
      require(world.TryAbandonTerrainForWorldReplace(), "retire idle relight world");
      const auto old_queue = fifo.GetTerrainColumnRelightQueueInfo({0, 0});
      const bool relight_retired = fifo.GetPendingTerrainColumnRelightCount() == 0 &&
          !old_queue.boundary_dependency && !old_queue.y_band_defined &&
          !fifo.GetTerrainColumnRelightQueueInfo({48, 0}).deferred_far;
      report["relight_world_retirement"].push_back({{"gpu", gpu}, {"retired", relight_retired},
          {"queued", fifo.GetPendingTerrainColumnRelightCount()}});
      require(relight_retired, "actual world replacement retires persistence relight owners");
      const bool retired = cache.GetCaptureStore().WorldEpoch() != old_epoch &&
          cache.GetPendingGpuAppliesCount() == 0 && cache.GetMeshCompletedSize() == 0 &&
          !cache.HasInflightMeshBuild(coord) && !cache.HasPendingDirty() &&
          world.BlockWorld.CountNonAir() == 0 && UPipelineAdmission::Get().GpuPendingBytes() == baseline;
      row["retired"] = retired;
      require(retired, "actual UWorld teardown retires old accepted mesh and byte owner");
      const ScopedFrameDeadline successor_deadline(5000);
      service.DrainAsyncMeshResults(world.BlockWorld, *world.BlockRegistry, 8);
      require(!cache.HasPendingDirty() && !cache.HasPublishedSectionDraw(coord),
              "old world result cannot recreate debt or draw after teardown");
      submit(true);
      for (int pass = 0; pass < 16 && cache.GetPendingGpuAppliesCount(); ++pass)
      {
        cache.DrainPendingGpuMeshes(world.BlockWorld, *world.BlockRegistry, 8, 1000);
        glFinish();
      }
      const auto *pipeline = static_cast<const UChunkMeshCache &>(cache).GetGpuMeshPipeline();
      const bool packed = pipeline && pipeline->HasGpuMesh(coord);
      const bool current = world.HasCurrentChunkSlicePublication(coord) &&
          cache.IsPublishedMeshCurrentForInputs(coord, world.BlockWorld) && packed == gpu &&
          !cache.IsChunkMeshDirty(coord) && cache.GetPendingGpuAppliesCount() == 0 &&
          UPipelineAdmission::Get().GpuPendingBytes() == baseline;
      row["current"] = current;
      row["packed_successor"] = packed;
      require(current, "new terrain after actual UWorld teardown publishes current mesh");
      row["status"] = "PASS";
    };
    const char *variant=std::getenv("CUBA_FLIGHT_QA_TERRAIN_SAVE_VARIANT");
    const bool flat_session = variant && std::string(variant) == "flat_publication";
    if (!flat_session)
      runIndependent(__LINE__, [&] { replacement_probe(true); });
    if (flat_session)
    {
      report["variant"]="flat_publication";
      const char *face_phase=std::getenv("CUBA_FLIGHT_QA_FACE_REPAIR_ONLY");
      const bool face_only=face_phase && std::string(face_phase)=="1";
      const char *flow_phase=std::getenv("CUBA_FLIGHT_QA_FLOW_ONLY");
      const bool flow_only=flow_phase && std::string(flow_phase)=="1";
      report["flow_only"]=flow_only;
      report["face_repair_only"]=face_only;
      if (!face_only && !flow_only)
        runIndependent(__LINE__, [&] { replacement_probe(false); });
      report["scope"]="Actual CPU/Flat UWorld section publication/input readiness; no Full solver or framebuffer acceptance";
      const auto &caps=GetActiveRenderBackendCaps();
      require(caps.ForceCpuBackends &&
                  URenderBackendFactory::Select(caps).Mesher==MesherBackendKind::CpuGreedy,
              "Flat probe requires an actually CPU-selected application session");
      UWorld world(nullptr,nullptr);
      world.SetSpawnPoint({8.0f,-40.0f,8.0f});
      world.ProceduralTemplate.MinHeight=-48;
      world.ProceduralTemplate.MaxHeight=-33;
      world.ProceduralTemplate.SeaLevel=-40;
      world.BlockWorld.SetVerticalProfile({-48,-33,-40});
      auto definitions=std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone; stone.Name="stone"; stone.Physics=BlockPhysicsProfile::Solid();
      BlockDefinition water;
      water.Name="water"; water.Physics=BlockPhysicsProfile::FromPreset("water");
      water.Render.Style=BlockRenderStyle::Fluid; water.Render.Transparent=true;
      definitions->ReplaceAll({{8,stone},{9,water}},{{"stone",8},{"water",9}});
      world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
      RenderSettings settings;
      settings.Lighting=LightingMode::Flat; settings.LightingModeExplicit=true;
      settings.AsyncMeshing=false; settings.GpuPackedMeshing=false; settings.FrustumCulling=false;
      world.SetRenderSettings(settings);
      if(const char *queue_roots=std::getenv("CUBA_CATALOG_QUEUE_ROOTS");queue_roots && std::string(queue_roots)=="1") RunTerrainProbePhase([&] {
        // This independent world uses copied definitions and a new save folder.
        // No current application content or live save is replaced.
        auto defs=std::make_shared<UBlockDefinitionStorage>();
        const auto publish=[&](char marker){
          const auto source=definitions->GetCatalogSnapshot();auto ids=source->ById;auto names=source->NameToId;
          ids.at(8).DisplayName=std::string(4096,marker);defs->ReplaceAll(std::move(ids),std::move(names));
          return std::weak_ptr<const BlockDefinitionCatalog>(defs->GetCatalogSnapshot());
        };
        const auto release_reads=[] {UBlockDefinitionStorage::ReleaseThreadReads();UBlockRegistry::ReleaseThreadName();};
        struct Domain:CatalogRuntimeDomain {void Io(const UAsyncChunkIO *io){if(io)io->InspectJobPools(*this);}};
        auto old_a=publish('a');auto owner=std::make_unique<UWorld>(nullptr,nullptr);auto &test=*owner;
        test.ProceduralTemplate.MinHeight=0;test.ProceduralTemplate.MaxHeight=15;test.ProceduralTemplate.SeaLevel=8;
        test.ProceduralTemplate.AsyncChunkIo=true;test.ProceduralTemplate.AsyncRelight=false;
        test.BlockWorld.SetVerticalProfile({0,15,8});test.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,defs);
        test.BlockWorld.SetFluidDefinitions(defs.get());test.SetRenderSettings(settings);
        const auto folder=root/"catalog-save-owner-roots";fs::create_directories(folder);test.SetWorldFolderPath(folder.string());
        const glm::ivec3 column(0),edit(4,4,4);UBinaryChunkSerializer serializer;
        auto frame=std::make_unique<UChunk>(column);frame->SetBlockLocal(edit,8);
        const auto decoded=serializer.Deserialize(serializer.Serialize(column,*frame,*test.BlockRegistry).bytes,column,*test.BlockRegistry);
        require(ApplyTerrainSliceLoad(test.BlockWorld,column,&decoded,nullptr,{column,1},1,false),"catalog save uses complete real decoded terrain");
        test.BlockWorld.SetBlock({5,4,4},8);test.ModifiedChunks.insert(column);
        auto &p=*test.Persistence;p.EnsureChunkIoInitialized();p.CurrentLightCacheSignature();
        auto gate=std::make_shared<AsyncSaveWriteProbeGate>();
        struct Release {std::shared_ptr<AsyncSaveWriteProbeGate> gate;~Release(){gate->released.store(true);}} release{gate};
        p.AsyncChunkIo->SaveWriteProbeGate=gate;
        require(!p.TrySaveTerrainColumnForUnload(test,column) && p.UnloadSaveReceipts.size()==1,"real unload receipt owns captured catalog");
        const auto entered_by=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        while(!gate->entered.load() && std::chrono::steady_clock::now()<entered_by)std::this_thread::yield();
        require(gate->entered.load(),"catalog save writer entered");
        auto old_b=publish('b');p.CurrentLightCacheSignature();release_reads();
        Domain receipt;p.InspectCatalogDomain(receipt);receipt.BlockCatalog(defs->GetCatalogSnapshot());
        require(!old_a.expired() && receipt.Catalogs().Objects(CatalogObjectKind::Blocks)==2,"actual pending receipt joins old and current catalogs");
        gate->released.store(true);p.AsyncChunkIo->SaveWriteProbeGate.reset();
        const auto wait_ack=[&]{
          const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
          while(p.GetChunkStorage().IsColumnSavePending(column)){
            p.TickAsyncChunkIo(test,32,6.0);require(std::chrono::steady_clock::now()<deadline,"catalog save ACK deadline");std::this_thread::yield();
          }
        };
        wait_ack();require(!p.TrySaveTerrainColumnForUnload(test,column),"catalog identity change requires current write before ACK");release_reads();
        require(old_a.expired(),"replaced unload receipt retires old catalog payload");
        wait_ack();require(p.TrySaveTerrainColumnForUnload(test,column) && test.ModifiedChunks.empty(),"current receipt ACK retires dirty obligation");
        UBlockWorld cold;cold.SetVerticalProfile({0,15,8});
        require(p.GetChunkStorage().LoadTerrainColumn(column,cold,folder.string(),*test.BlockRegistry,15,0)>0 && cold.GetBlock(edit)==8 && cold.GetBlock({5,4,4})==8,"current actual save cold data matches");
        auto session=std::make_unique<UWorldCooperativeSession>();session->ScanSaveChunkCoords(test);
        auto old_c=publish('c');p.CurrentLightCacheSignature();release_reads();
        Domain cooperative;session->InspectCatalogDomain(cooperative);p.InspectCatalogDomain(cooperative);cooperative.BlockCatalog(defs->GetCatalogSnapshot());
        require(!old_b.expired() && cooperative.Catalogs().Objects(CatalogObjectKind::Blocks)==2,"actual cooperative save stage retains its captured catalog");
        session.reset();require(old_b.expired(),"cooperative session destruction retires save catalog");
        publish('d');release_reads();Domain signature;p.InspectCatalogDomain(signature);signature.BlockCatalog(defs->GetCatalogSnapshot());
        require(!old_c.expired() && signature.Catalogs().Objects(CatalogObjectKind::Blocks)==2,"signature memo retains previous catalog until refresh");
        p.CurrentLightCacheSignature();release_reads();require(old_c.expired(),"signature refresh retires previous catalog despite weak inspectors");
        // An ACK can arrive just before the player leaves. With no second
        // unload visit, retiring the world must retire its completed receipt
        // even if the next load uses the identical save folder.
        const std::weak_ptr<const BlockDefinitionCatalog> old_d = defs->GetCatalogSnapshot();
        const glm::ivec3 last_edit(6, 4, 4);
        test.BlockWorld.SetBlock(last_edit, 8);
        test.ModifiedChunks.insert(column);
        require(!p.TrySaveTerrainColumnForUnload(test, column) &&
                    p.GetChunkStorage().IsColumnSavePending(column),
                "same-folder test must issue a real unload write");
        wait_ack();
        require(p.UnloadSaveReceipts.at(column).complete && p.UnloadSaveReceipts.at(column).success &&
                    !p.GetChunkStorage().HasPendingColumnCommit(folder.string(), column),
                "same-folder test requires a committed ACK before world retirement");
        UNullProgressSink quiet;
        test.BeginCooperativeSave(folder.string(), false);
        const auto save_by = std::chrono::steady_clock::now() + std::chrono::seconds(12);
        while (!test.TickCooperativeSave(quiet, 16))
        {
          require(std::chrono::steady_clock::now() < save_by, "same-folder session save deadline");
          std::this_thread::yield();
        }
        require(test.GetCooperativeSaveError().empty() && test.ModifiedChunks.empty() &&
                    test.TryAbandonTerrainForWorldReplace(),
                "committed session must permit world replacement");
        test.BeginCooperativeLoad(folder.string()); // Drop the session save's own catalog.
        require(!test.TickCooperativeLoad(quiet, 1) && test.GetWorldFolderPath() == folder.string(),
                "same-folder load must initialize without switching paths");
        test.CancelCooperativeOperation(); // Avoid spatial generation and render warmup here.
        publish('e');
        p.CurrentLightCacheSignature();
        release_reads();
        require(!p.UnloadSaveReceipts.count(column) && old_d.expired(),
                "retired unload ACK must not pin the previous world catalog");
        require(p.GetChunkStorage().LoadTerrainColumn(column, test.BlockWorld, folder.string(),
                    *test.BlockRegistry, 15, 0) > 0 && test.BlockWorld.GetBlock(last_edit) == 8,
                "same-folder reload must retain the final acknowledged edit");
        report["same_folder_retirement"] = {{"status", "PASS"}, {"receipt_released", true},
                                             {"old_catalog_expired", true}, {"cold_latest", true}};
        report["catalog_save_owner_roots"]={{"status","PASS"},{"receipt_union_catalogs",2},{"old_receipt_payloads_after_replace",0},{"current_ack",true},{"cold_latest",true},{"cooperative_save_union_catalogs",2},{"after_session_release",0},{"signature_union_catalogs",2},{"after_signature_refresh",0},{"scope","Actual isolated async save receipt,ACK,cold load,cooperative ScanSaveChunkCoords and signature memo;not full cooperative save,UI relocation or process heap acceptance"}};
      });
      if(!face_only) RunTerrainProbePhase([&] {
        const auto idle_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(UPipelineAdmission::Get().WorkSlotsInUse()!=0 &&
            std::chrono::steady_clock::now()<idle_deadline) std::this_thread::yield();
        require(UPipelineAdmission::Get().WorkSlotsInUse()==0,
            "generation lifecycle starts with idle shared compute");
      {
        // Controlled payload production isolates scheduler ownership; the real
        // pool, ready queue, generation registry and buffer ApplyTo are used.
        struct OwnershipPopulator final : IUChunkPopulator {
          ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override {
            ChunkPopulateResult result;
            result.coord=request.chunkCoord; result.token=request.token;
            result.discarded=request.shouldCancel && request.shouldCancel();
            if(!result.discarded) result.buffer.SetBlock(
                {8+static_cast<int>(request.token.sequence-1)*2,-40,8},8);
            return result;
          }
        } populator;
        UChunkGenerationRegistry generation;
        UChunkLoadScheduler scheduler(populator,generation);
        UBlockWorld terrain;
        terrain.SetFluidDefinitions(definitions.get());
        terrain.SetVerticalProfile({-48,-33,-40});
        const glm::ivec3 column(0);
        generation.Bump(column);
        ProceduralSettings generation_settings;
        generation_settings.MinHeight=-48; generation_settings.MaxHeight=-33;
        const auto wait_ready=[&]() {
          const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
          while(scheduler.GetCompletedReadyCount()==0 && std::chrono::steady_clock::now()<deadline)
            std::this_thread::yield();
          return scheduler.GetCompletedReadyCount()==1;
        };
        unsigned arrivals=0;
        scheduler.SetMarkDirtyFn([&](glm::ivec3,int,int,bool){++arrivals;});
        scheduler.RequestLoad(column,1,generation_settings);
        require(scheduler.StartQueuedGenerationWorkers(1)==1 &&
            wait_ready() &&
            scheduler.GetCompletedReadyCount()==1,"actual generation worker owns a completed payload");
        scheduler.Tick(terrain,0,0);
        require(scheduler.GetState(column)==ChunkLoadState::Ready && arrivals==0,
            "zero commit budget retains actual ready generation result");
        const auto successor_sequence=generation.Bump(column);
        terrain.SetBlock({8,-40,8},9);
        scheduler.Tick(terrain,1,0);
        const bool stale_rejected=terrain.GetBlock({8,-40,8})==9 && arrivals==0 &&
            !scheduler.IsPending(column) && !scheduler.IsCommitted(column) &&
            generation.Current(column).sequence==successor_sequence;
        report["generation_stale_ready"]={{"stale_rejected",stale_rejected},
            {"block",terrain.GetBlock({8,-40,8})},{"arrivals",arrivals}};
        require(stale_rejected,"expired registry token must reject ready buffer without overwriting new terrain or token");
        scheduler.RequestLoad(column,0,generation_settings);
        require(scheduler.StartQueuedGenerationWorkers(1)==1 &&
            wait_ready(),
            "current generation request starts without extra cancellation");
        scheduler.Tick(terrain,1,0);
        const bool current=scheduler.IsCommitted(column) && arrivals==1 &&
            terrain.GetBlock({10,-40,8})==8 && terrain.GetBlock({8,-40,8})==9 &&
            generation.Current(column).sequence==successor_sequence;
        report["generation_stale_ready"]["current_arrival"]=current;
        require(current,"actual current generation buffer applies and notifies once after stale retirement");
      }
      {
        for(int operation=0;operation<4;++operation) for(int phase=0;phase<3;++phase) {
          struct GatePopulator final : IUChunkPopulator {
            std::promise<void> entered,release;
            std::future<void> entered_future=entered.get_future();
            std::shared_future<void> resume=release.get_future().share();
            bool released=false;
            void Release() { if(!released) { released=true; release.set_value(); } }
            ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override {
              ChunkPopulateResult result; result.coord=request.chunkCoord; result.token=request.token;
              result.buffer.SetBlock({request.chunkCoord.x*CHUNK_SIZE+
                  (request.settings.Seed==17?8:10),-40,8},8);
              if(request.settings.Seed==17) {
                entered.set_value();
                (void)resume.wait_for(std::chrono::seconds(5));
              }
              return result; // A late already-computed result must still be rejected.
            }
          } populator;
          UChunkGenerationRegistry generation;
          UChunkLoadScheduler scheduler(populator,generation);
          UBlockWorld terrain; terrain.SetFluidDefinitions(definitions.get());
          terrain.SetVerticalProfile({-48,-33,-40}); terrain.SetBlock({8,-40,8},9);
          const glm::ivec3 column(0); generation.Bump(column);
          ProceduralSettings old_settings; old_settings.MinHeight=-48; old_settings.MaxHeight=-33;
          old_settings.Seed=17;
          unsigned arrivals=0;
          scheduler.SetMarkDirtyFn([&](glm::ivec3,int,int,bool){++arrivals;});
          const auto wait_ready=[&]() {
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while(scheduler.GetCompletedReadyCount()==0 && std::chrono::steady_clock::now()<deadline)
              std::this_thread::yield();
            return scheduler.GetCompletedReadyCount()==1;
          };
          scheduler.RequestLoad(column,0,old_settings);
          if(phase>0) {
            require(scheduler.StartQueuedGenerationWorkers(1)==1 &&
                populator.entered_future.wait_for(std::chrono::seconds(5))==std::future_status::ready,
                "generation cancellation holds actual running producer after compute");
            if(phase==2) {
              populator.Release(); require(wait_ready(),"generation cancellation has actual completed result");
              scheduler.Tick(terrain,0,0);
            }
          }
          const glm::ivec3 retained(1,0,0);
          uint64_t retained_token=0;
          if(operation==3) {
            generation.Bump(retained);
            auto retained_settings=old_settings; retained_settings.Seed=43;
            scheduler.RequestLoad(retained,2,retained_settings);
            retained_token=generation.Current(retained).sequence;
            // Center Y is deliberately unrelated; generation owns XZ columns.
            require(scheduler.CancelPendingOutsideRadius({2,400,0},1)==1 &&
                scheduler.GetState(retained)==ChunkLoadState::Requested &&
                generation.Current(retained).sequence==retained_token,
                "outside radius abandons only old owner and preserves boundary demand");
          }
          if(operation==0) scheduler.Cancel(column);
          if(operation==1) scheduler.Invalidate(column);
          if(operation==2) scheduler.CancelAllPending(std::chrono::milliseconds(0));
          require(!scheduler.IsPending(column),"cancel retires old scheduler owner");
          auto current_settings=old_settings; current_settings.Seed=29;
          scheduler.RequestLoad(column,1,current_settings);
          const auto current_token=generation.Current(column).sequence;
          if(phase==1) { populator.Release(); require(wait_ready(),"late old generation publishes only to ready queue"); }
          scheduler.Tick(terrain,1,0);
          const bool preserved=arrivals==0 && terrain.GetBlock({8,-40,8})==9 &&
              scheduler.GetState(column)==ChunkLoadState::Requested &&
              generation.Current(column).sequence==current_token;
          const char *result_key=operation==3?"generation_outside_lifetime":"generation_cancel_lifetime";
          report[result_key].push_back({{"operation",operation},{"phase",phase},
              {"new_owner_preserved",preserved},{"old_arrivals",arrivals}});
          require(preserved,"cancelled generation cannot install or retire newer queued owner");
          require(scheduler.StartQueuedGenerationWorkers(1)==1 && wait_ready(),
              "new generation owner computes after old retirement");
          scheduler.Tick(terrain,1,0);
          const bool current=scheduler.IsCommitted(column) && arrivals==1 &&
              terrain.GetBlock({10,-40,8})==8 && terrain.GetBlock({8,-40,8})==9 &&
              generation.Current(column).sequence==current_token;
          report[result_key].back()["current_arrival"]=current;
          require(current,"cancelled generation successor installs exactly once");
          if(operation==3) {
            require(scheduler.GetState(retained)==ChunkLoadState::Requested &&
                generation.Current(retained).sequence==retained_token &&
                scheduler.StartQueuedGenerationWorkers(1)==1 && wait_ready(),
                "retained boundary request computes without repeated ingress");
            scheduler.Tick(terrain,1,0);
            const bool retained_arrival=scheduler.IsCommitted(retained) && arrivals==2 &&
                terrain.GetBlock({CHUNK_SIZE+10,-40,8})==8 &&
                generation.Current(retained).sequence==retained_token;
            report[result_key].back()["retained_arrival"]=retained_arrival;
            require(retained_arrival,"outside cancellation preserves actual boundary arrival");
          }
        }
      }
      {
        for(int phase=0;phase<3;++phase) for(int direction=0;direction<2;++direction) {
          struct AdmissionPopulator final : IUChunkPopulator {
            bool hold=false;
            std::atomic_int calls{0};
            std::promise<void> entered,release;
            std::future<void> entered_future=entered.get_future();
            std::shared_future<void> resume=release.get_future().share();
            ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override {
              ++calls;
              ChunkPopulateResult result; result.coord=request.chunkCoord; result.token=request.token;
              result.buffer.SetBlock({request.chunkCoord.x*CHUNK_SIZE+
                  (request.settings.Seed==17?8:request.settings.Seed==29?10:12),-40,8},8);
              if(hold && request.chunkCoord.x==0) {
                entered.set_value(); (void)resume.wait_for(std::chrono::seconds(5));
              }
              return result;
            }
          } populator;
          populator.hold=phase==1;
          UChunkGenerationRegistry generation;
          UChunkLoadScheduler scheduler(populator,generation);
          UBlockWorld terrain; terrain.SetFluidDefinitions(definitions.get());
          terrain.SetVerticalProfile({-48,-33,-40});
          const glm::ivec3 target(0),peer(1,0,0),invalid(0,1,0);
          generation.Bump(target); generation.Bump(peer);
          const auto target_token=generation.Current(target).sequence;
          std::vector<glm::ivec3> arrivals;
          scheduler.SetMarkDirtyFn([&](glm::ivec3 c,int,int,bool){arrivals.push_back(c);});
          ProceduralSettings settings; settings.MinHeight=-48; settings.MaxHeight=-33; settings.Seed=17;
          auto duplicate=settings; duplicate.Seed=99;
          auto peer_settings=settings; peer_settings.Seed=29;
          const auto wait_ready=[&](int count) {
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while(scheduler.GetCompletedReadyCount()!=count && std::chrono::steady_clock::now()<deadline)
              std::this_thread::yield();
            return scheduler.GetCompletedReadyCount()==count;
          };
          scheduler.RequestLoad(invalid,-100,settings);
          require(scheduler.GetState(invalid)==ChunkLoadState::Absent &&
              scheduler.StartQueuedGenerationWorkers(1)==0 && populator.calls==0,
              "non-column request rejected before generation admission");
          const int initial=direction==0?10:-10,final=direction==0?-10:10;
          scheduler.RequestLoad(target,initial,settings);
          scheduler.RequestLoad(target,initial,duplicate);
          if(phase>0) {
            require(scheduler.StartQueuedGenerationWorkers(1)==1,"admission target starts once");
            if(phase==1) require(populator.entered_future.wait_for(std::chrono::seconds(5))==
                std::future_status::ready,"admission holds actual generating target");
            else { require(wait_ready(1),"admission target completed"); scheduler.Tick(terrain,0,0); }
          }
          scheduler.RequestLoad(target,final,duplicate);
          scheduler.RequestLoad(target,final,duplicate);
          scheduler.RequestLoad(peer,0,peer_settings);
          if(phase==1) { populator.release.set_value(); require(wait_ready(1),"admission release target"); }
          require(scheduler.StartQueuedGenerationWorkers(1)==1 && wait_ready(phase==0?1:2),
              "admission preserves one executable request per column");
          scheduler.Tick(terrain,1,0);
          const glm::ivec3 first=direction==0?target:peer,second=direction==0?peer:target;
          require(arrivals.size()==1 && arrivals[0]==first,"live priority orders first actual commit");
          if(phase==0) require(scheduler.StartQueuedGenerationWorkers(1)==1 && wait_ready(1),
              "queued priority refresh preserves remaining request");
          scheduler.Tick(terrain,1,0);
          scheduler.RequestLoad(target,-100,duplicate);
          const bool accepted=arrivals.size()==2 && arrivals[1]==second &&
              scheduler.IsCommitted(target) && scheduler.IsCommitted(peer) &&
              terrain.GetBlock({8,-40,8})==8 && terrain.GetBlock({12,-40,8})==0 &&
              terrain.GetBlock({CHUNK_SIZE+10,-40,8})==8 && populator.calls==2 &&
              generation.Current(target).sequence==target_token &&
              scheduler.StartQueuedGenerationWorkers(1)==0;
          report["generation_admission"].push_back({{"phase",phase},{"direction",direction},
              {"invalid_rejected",true},{"priority_order",true},{"immutable_request",accepted},
              {"single_arrival_per_owner",accepted}});
          require(accepted,"duplicates preserve original payload and committed owner without extra job");
        }
        for(int revoked=0;revoked<2;++revoked) {
          struct DiscardPopulator final : IUChunkPopulator {
            ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override {
              ChunkPopulateResult result; result.coord=request.chunkCoord; result.token=request.token;
              result.discarded=request.settings.Seed==17;
              if(!result.discarded) result.buffer.SetBlock({10,-40,8},8);
              return result;
            }
          } populator;
          UChunkGenerationRegistry generation; UChunkLoadScheduler scheduler(populator,generation);
          UBlockWorld terrain; terrain.SetFluidDefinitions(definitions.get());
          terrain.SetVerticalProfile({-48,-33,-40}); terrain.SetBlock({8,-40,8},9);
          const glm::ivec3 target(0); generation.Bump(target);
          unsigned arrivals=0; scheduler.SetMarkDirtyFn([&](glm::ivec3,int,int,bool){++arrivals;});
          ProceduralSettings settings; settings.MinHeight=-48; settings.MaxHeight=-33; settings.Seed=17;
          const auto wait_ready=[&]() {
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while(scheduler.GetCompletedReadyCount()==0 && std::chrono::steady_clock::now()<deadline)
              std::this_thread::yield();
            return scheduler.GetCompletedReadyCount()==1;
          };
          scheduler.RequestLoad(target,0,settings);
          require(scheduler.StartQueuedGenerationWorkers(1)==1 && wait_ready(),"actual discarded completion ready");
          if(revoked) generation.Bump(target);
          const auto current_token=generation.Current(target).sequence;
          scheduler.Tick(terrain,1,0);
          require(scheduler.GetState(target)==ChunkLoadState::Absent && arrivals==0 &&
              terrain.GetBlock({8,-40,8})==9,"discarded result explicitly retires without terrain arrival");
          settings.Seed=29; scheduler.RequestLoad(target,0,settings);
          const auto successor_token=generation.Current(target).sequence;
          require(revoked ? successor_token==current_token : successor_token>current_token,
              "discarded token retirement preserves newer owner or creates fresh identity");
          require(scheduler.StartQueuedGenerationWorkers(1)==1 && wait_ready(),"discarded owner permits current reissue");
          scheduler.Tick(terrain,1,0);
          const bool current=scheduler.IsCommitted(target) && arrivals==1 &&
              terrain.GetBlock({10,-40,8})==8 && terrain.GetBlock({8,-40,8})==9 &&
              generation.Current(target).sequence==successor_token;
          report["generation_discarded"].push_back({{"registry_revoked",bool(revoked)},
              {"retired_without_arrival",true},{"current_arrival",current}});
          require(current,"current generation completes after discarded terminal outcome");
        }
      }
      });
      if(!face_only && !flow_only) {
      require(world.GetLightingPipeline().GetMode()==LightingMode::Flat && !world.RequiresLightingLitGate(),
              "Flat probe uses actual factory Flat pipeline");
      const glm::ivec3 coord(0,-3,0);
      for(int x=0;x<16;++x) for(int z=0;z<16;++z) world.BlockWorld.SetBlock({x,-48,z},8);
      world.BlockWorld.SetBlock({8,-40,8},8);
      world.GetLightingPipeline().FillAllLoadedChunks(world.BlockWorld);
      auto &mesh=world.GetMeshService(); auto &cache=mesh.GetCache();
      {
        struct DiskScanRestore {
          bool previous=PreferGpuFluidColumnScan();
          UFrameDeadline deadline=UFrameDeadline::Get();
          ~DiskScanRestore() { SetPreferGpuFluidColumnScan(previous); UFrameDeadline::Get()=deadline; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        auto disk_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &disk=*disk_fixture_owner;
        disk.SetSpawnPoint({8,-40,8});
        disk.ProceduralTemplate.MinHeight=-48; disk.ProceduralTemplate.MaxHeight=-17;
        disk.ProceduralTemplate.SeaLevel=-40;
        disk.BlockWorld.SetVerticalProfile({-48,-17,-40});
        disk.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        disk.BlockWorld.SetFluidDefinitions(definitions.get());
        disk.SetRenderSettings(settings);
        const auto folder=root/"fluid-partial-disk";
        fs::create_directories(folder);
        disk.SetWorldFolderPath(folder.string());
        disk.Streaming->EnsureStreamer(disk.BlockWorld,*disk.BlockRegistry,42,disk.ProceduralTemplate);
        UBlockWorld source;
        source.SetVerticalProfile({-48,-17,-40});
        source.SetFluidDefinitions(definitions.get());
        for(int x=0;x<16;++x) for(int z=0;z<16;++z) source.SetBlock({x,-48,z},8);
        source.SetBlock({8,-40,8},9);
        source.SetFluidState({8,-40,8},FluidCellState::Source().WithKind(FluidKind::Water));
        source.SetBlock({8,-24,8},8);
        require(disk.GetChunkStorage().SaveTerrainColumn({0,0,0},source,folder.string(),
                    *disk.BlockRegistry,-17,-48),"partial fluid fixture saves two real disk slices");
        auto &disk_cache=disk.GetMeshService().GetCache();
        SetPreferGpuFluidColumnScan(false);
        const auto *dry=CompleteProbeCpuFluidSurface(disk_cache,disk.BlockWorld,*disk.BlockRegistry,{0,0,0},-40);
        require(dry && !dry->HasSurface(8,8) &&
                    !disk_cache.GetFluidSurfaceDirtyGroundChunks().count({0,0,0}),
                "partial disk fixture has settled warm dry map");
        disk.Persistence->RequestAsyncTerrainColumnLoad(disk,{0,0,0},9601);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        std::size_t applied=0;
        while(applied==0) {
          applied=disk.Persistence->TickAsyncChunkIo(disk,1,1000).applied_slices_n;
          require(std::chrono::steady_clock::now()<deadline,"partial disk first-slice deadline");
          std::this_thread::yield();
        }
        const bool pending=disk.Persistence->IsTerrainColumnDiskLoadPending({0,0,0});
        const bool invalidated=disk_cache.GetFluidSurfaceDirtyGroundChunks().count({0,0,0})!=0;
        const bool premature_ready=disk.IsColumnRenderReady({0,0,0});
        while(!disk.Persistence->TickDrainAsyncChunkIo(disk,1)) {
          require(std::chrono::steady_clock::now()<deadline,"partial disk completion deadline");
          std::this_thread::yield();
        }
        SetPreferGpuFluidColumnScan(true);
        const auto *current=disk_cache.GetFluidSurfaceSlice(disk.BlockWorld,*disk.BlockRegistry,{0,0,0},-40);
        const auto direct=FindFluidColumnSurfaceAt(disk.BlockWorld,*disk.BlockRegistry,8,8,-40);
        const bool final_current=current && direct.valid && current->HasSurface(8,8) &&
            current->SurfaceBlockY[8][8]==-40 && current->SurfaceBlockY[8][8]==direct.surfaceBlockY &&
            current->BottomBlockY[8][8]==direct.bottomBlockY && current->FluidId[8][8]==9;
        report["fluid_partial_disk_arrival"]={{"first_applied",applied},
            {"still_pending",pending},{"invalidated_before_finalize",invalidated},
            {"premature_render_ready",premature_ready},{"final_surface_current",final_current}};
        require(applied==1 && pending && invalidated && !premature_ready && final_current,
                "disk slice arrival invalidates warm fluid map before column finalize");
      }
      {
        struct ScanRestore {
          bool previous=PreferGpuFluidColumnScan();
          UFrameDeadline deadline=UFrameDeadline::Get();
          ~ScanRestore() { SetPreferGpuFluidColumnScan(previous); UFrameDeadline::Get()=deadline; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        SetPreferGpuFluidColumnScan(false);
        bool all_invalidated=true;
        for(int path=0;path<3;++path) {
          const glm::ivec3 ground(100+path*4,0,100);
          const glm::ivec3 cell(ground.x*CHUNK_SIZE+8,-40,ground.z*CHUNK_SIZE+8);
          world.BlockWorld.SetBlock({cell.x,-48,cell.z},8);
          const auto *dry=CompleteProbeCpuFluidSurface(cache,world.BlockWorld,*world.BlockRegistry,ground,-40);
          require(dry && !dry->HasSurface(8,8) &&
                      !cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
                  "arrival probe starts with settled dry map");
          world.BlockWorld.SetBlock(cell,9);
          world.BlockWorld.SetFluidState(cell,FluidCellState::Source().WithKind(FluidKind::Water));
          if(path==0) {
            WorldGenContext context(world.BlockWorld,*world.BlockRegistry,world.ProceduralTemplate,nullptr);
            context.OnColumnMeshDirty=[&](int x,int z,int min_y,int max_y) {
              world.MarkColumnMeshDirty(x,z,min_y,max_y);
            };
            context.ResetColumnDirty(ground.x*CHUNK_SIZE,ground.z*CHUNK_SIZE);
            context.AccumulateDirtyColumn(-40,-40);
            context.FlushColumnDirty();
          } else if(path==1) {
            mesh.MarkTerrainChunkMeshDirtySeamed(ground,-48,-33,false);
          } else {
            mesh.MarkTerrainChunkMeshDirtySeamedPriority(ground,-48,-33,false);
          }
          const bool invalidated=cache.GetFluidSurfaceDirtyGroundChunks().count(ground)!=0;
          // The desktop PreferGpu API actually runs the production CPU packed
          // scan. Preserve this independent arrival-invalidation check.
          SetPreferGpuFluidColumnScan(true);
          const auto direct=FindFluidColumnSurfaceAt(world.BlockWorld,*world.BlockRegistry,
                                                     cell.x,cell.z,-40);
          const auto *current=cache.GetFluidSurfaceSlice(world.BlockWorld,*world.BlockRegistry,ground,-40);
          const bool surface_current=current && direct.valid && current->HasSurface(8,8) &&
              current->SurfaceBlockY[8][8]==direct.surfaceBlockY &&
              current->BottomBlockY[8][8]==direct.bottomBlockY &&
              current->FluidId[8][8]==direct.fluidId && direct.surfaceBlockY==-40 &&
              direct.fluidId==9 && !cache.GetFluidSurfaceDirtyGroundChunks().count(ground);
          SetPreferGpuFluidColumnScan(false);
          report["terrain_arrival_fluid_maps"].push_back({{"path",path},
              {"cy",-3},{"invalidated_before_publication",invalidated},
              {"actual_surface_current",surface_current},
              {"scan_backend","desktop_cpu_packed_scan"},
              {"publications",cache.GetPublishCount({ground.x,-3,ground.z})}});
          all_invalidated &= invalidated && surface_current;
        }
        require(all_invalidated,"terrain arrival invalidates and recomputes warm fluid maps before publication");
      }
      const auto physical=[&] {return world.BlockWorld.HasCompleteLightSamplingCalculation(
          coord,world.BlockRegistry->GetDefinitionsCatalogSnapshot());};
      const auto checkpoint=[&](const char *phase) {
        report["flat_publication_steps"].push_back({{"phase",phase},{"physical",physical()},
            {"complete",world.IsColumnRenderReady({0,0,0})},
            {"section_current",world.HasCurrentChunkSlicePublication(coord)},
            {"inputs_current",cache.IsPublishedMeshCurrentForInputs(coord,world.BlockWorld)},
            {"publications",cache.GetPublishCount(coord)},
            {"drawable",mesh.HasDrawableGreedyMesh(coord)},
            {"presentation_debt",world.SampleRequiredPresentationCoverage().publication_unready_sections}});
      };
      checkpoint("unpublished");
      require(!physical() && !world.IsColumnRenderReady({0,0,0}),"Flat still needs geometry publication");
      {
        struct DemandDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~DemandDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        UColumnFlowExecutor executor;
        executor.Enqueue({0,0},ColumnWorkKind::FirstMesh,100);
        const int refused=executor.DrainBudget(world,1,{0,0,0},1,0);
        executor.SyncColumnJobStageFromWorld(world,{0,0});
        const auto &record=world.GetColumnRecords().GetOrCreate({0,0});
        const bool debt_retained=!world.IsColumnRenderReady({0,0,0}) &&
            !mesh.IsChunkMeshDirty(coord) && !mesh.HasInflightMeshBuild(coord) &&
            record.inflight_job==0 && record.pending.token==0 &&
            UColumnRecordCoordinator::RecordWantsFirstMeshEnqueue(record);
        // Advance only the documented three-frame enqueue cooldown; no
        // sleeping or direct access to the scheduler on the retry path.
        for(int frame=0;frame<3;++frame) executor.DrainBudget(world,0,{0,0,0},1,1);
        executor.Enqueue({0,0},ColumnWorkKind::FirstMesh,100);
        const bool successor_queued=executor.Scheduler().Contains({0,0},ColumnWorkKind::FirstMesh);
        const int admitted=executor.DrainBudget(world,1,{0,0,0},1,1);
        executor.SyncColumnJobStageFromWorld(world,{0,0});
        report["flow_unpublished_demand"]={{"refused_dispatch",refused},
            {"focus_x",world.GetPreferredLoadFocusBlock().x},
            {"focus_z",world.GetPreferredLoadFocusBlock().z},
            {"debt_retained",debt_retained},{"successor_queued",successor_queued},
            {"admitted_dispatch",admitted},{"dirty",mesh.IsChunkMeshDirty(coord)},
            {"pending_stage",static_cast<int>(executor.GetColumnJobStage({0,0}))}};
        require(refused==1 && debt_retained && successor_queued && admitted==1 &&
                    mesh.IsChunkMeshDirty(coord) &&
                    executor.GetColumnJobStage({0,0})==ColumnJobStage::Meshing,
                "unpublished demand survives refusal and returns to actual dirty owner");
      }
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      checkpoint("published");
      require(!physical() && mesh.HasDrawableGreedyMesh(coord) && world.IsColumnRenderReady({0,0,0}),
              "Flat actual publication completes without a physical light certificate");
      const auto previous=cache.GetPublishCount(coord);
      // S4.02: a flow ticket requests admission; a zero admission budget
      // cannot manufacture a running mesh owner in an already settled column.
      {
        struct AdmissionDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~AdmissionDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        UColumnFlowExecutor executor;
        executor.Scheduler().Enqueue({0,0},ColumnWorkKind::FirstMesh,100);
        const int dispatched=executor.DrainBudget(world,1,{0,0,0},1,0);
        executor.SyncColumnJobStageFromWorld(world,{0,0});
        const auto &record=world.GetColumnRecords().GetOrCreate({0,0});
        report["flow_admission_refusal"]={{"dispatched",dispatched},
            {"inflight_job",record.inflight_job},{"pending_token",record.pending.token},
            {"dirty",mesh.IsChunkMeshDirty(coord)},
            {"actual_inflight",mesh.HasInflightMeshBuild(coord)},
            {"render_ready",world.IsColumnRenderReady({0,0,0})},
            {"stage",static_cast<int>(executor.GetColumnJobStage({0,0}))}};
        require(dispatched==1 && record.inflight_job==0 && record.pending.token==0 &&
                    executor.GetColumnJobStage({0,0})==ColumnJobStage::RenderReady,
                "refused FirstMesh admission leaves no fictitious running owner");
        executor.Enqueue({0,0},ColumnWorkKind::RemeshSeam,100);
        const int seam=executor.DrainBudget(world,1,{0,0,0},1,1);
        executor.SyncColumnJobStageFromWorld(world,{0,0});
        report["flow_seam_noop"]={{"dispatched",seam},
            {"inflight_job",record.inflight_job},{"pending_token",record.pending.token},
            {"dirty",mesh.IsChunkMeshDirty(coord)},
            {"stage",static_cast<int>(executor.GetColumnJobStage({0,0}))}};
        require(seam==1 && record.inflight_job==0 && record.pending.token==0 &&
                    !mesh.IsChunkMeshDirty(coord) &&
                    executor.GetColumnJobStage({0,0})==ColumnJobStage::RenderReady,
                "seam no-op leaves no fictitious running owner");
      }
      world.BlockWorld.SetBlock({3,-40,3},8);
      checkpoint("stale_geometry");
      require(!physical() && !world.IsColumnRenderReady({0,0,0}),"Flat geometry mutation invalidates completion");
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      checkpoint("replacement");
      require(!physical() && cache.GetPublishCount(coord)>previous && world.IsColumnRenderReady({0,0,0}) &&
                  world.SampleRequiredPresentationCoverage().publication_unready_sections==0,
              "Flat geometry replacement restores completion without relight");
      {
        struct OverflowDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~OverflowDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        settings.AsyncMeshing=true;
        mesh.SetRenderSettings(settings);
        mesh.SetMeshRebuildFocus({0,0,0},4,1);
        mesh.SetMeshSnapshotBudgetMs(1000);
        mesh.SetMeshEmergeTotalBudgetMs(1000);
        MeshWorkAdmission admission;
        admission.enforce_schedule_lanes=true;
        admission.max_schedule=1;
        admission.first_mesh_schedule=0;
        admission.remesh_schedule=1;
        mesh.SetMeshWorkAdmission(admission);
        mesh.SetMaxOutsideFocusMeshPerFrame(0);
        cache.SetMeshCompletedCapacity(1);
        const auto progress=[&](const char *phase) {
          Json state={{"phase",phase},{"completed",cache.GetMeshCompletedSize()},
              {"overflow",cache.GetMeshCompletedDiscardedOverflow()},
              {"inflight",cache.GetAsyncBuilderInFlightCount()}};
          std::ofstream(root/"mesh-overflow-progress.json") << state.dump(2) << '\n';
        };
        progress("initialized");
        world.BlockWorld.SetBlock({24,-40,8},8);
        mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,{1,-3,0});
        world.BlockWorld.SetBlock({4,-40,4},8);
        world.BlockWorld.SetBlock({25,-40,8},8);
        const auto schedule=[&](glm::ivec3 target) {
          progress("before_capture");
          cache.MarkDirtyPriority(target);
          const auto revision=cache.GetChunkMeshRevision(target);
          require(WaitForProbeMeshCapture(cache,world.BlockWorld,*world.BlockRegistry,target,revision),
                  "overflow fixture captures actual current inputs");
          progress("captured");
          const auto stats=cache.RebuildDirtyChunksWithStats(world.BlockWorld,*world.BlockRegistry,
                                                           0,1,false,0,1000,true);
          report["mesh_overflow_schedule_steps"].push_back({{"target_x",target.x},
              {"scheduled",stats.Scheduled},{"skip_other",cache.GetLastMeshDirtyScheduleSkipOtherN()},
              {"skip_pipeline",cache.GetLastMeshDirtyScheduleSkipPipelineN()},
              {"skip_snapshot",cache.GetLastMeshDirtyScheduleSkipSnapshotN()}});
          progress("scheduling_returned");
          const bool idle=cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5));
          const bool target_owned=cache.HasCpuMeshBuildInFlight(target);
          report["mesh_overflow_schedule_steps"].back()["target_owned"]=target_owned;
          require(stats.Scheduled==1 && idle && target_owned,
                  "overflow fixture completes one real worker job");
          progress("worker_complete");
        };
        const auto overflow_before=cache.GetMeshCompletedDiscardedOverflow();
        const auto publications_before=cache.GetPublishCount(coord);
        schedule(coord);
        schedule({1,-3,0});
        const auto dropped=cache.GetMeshCompletedDiscardedOverflow()-overflow_before;
        progress("before_overflow_drain");
        mesh.DrainAsyncMeshResults(world.BlockWorld,*world.BlockRegistry,0);
        progress("after_overflow_drain");
        const bool dirty=mesh.IsChunkMeshDirty(coord);
        const bool orphan=mesh.HasInflightMeshBuild(coord) && !cache.HasCpuMeshBuildInFlight(coord) &&
            !mesh.IsPendingGpuApply(coord) && !mesh.IsGpuExtractInFlight(coord);
        report["mesh_completed_overflow"]={{"dropped",dropped},{"dirty",dirty},
            {"orphan_inflight",orphan},{"completed",cache.GetMeshCompletedSize()}};
        require(dropped==1 && dirty && !orphan,
                "overflow drain returns dropped mesh debt without orphan inflight owner");
        mesh.DrainAsyncMeshResults(world.BlockWorld,*world.BlockRegistry,1);
        schedule(coord);
        mesh.DrainAsyncMeshResults(world.BlockWorld,*world.BlockRegistry,1);
        report["mesh_overflow_successor"]={{"publications_before",publications_before},
            {"publications_after",cache.GetPublishCount(coord)},
            {"inputs_current",cache.IsPublishedMeshCurrentForInputs(coord,world.BlockWorld)},
            {"section_current",world.HasCurrentChunkSlicePublication(coord)},
            {"dirty",mesh.IsChunkMeshDirty(coord)},
            {"cpu_inflight",cache.HasCpuMeshBuildInFlight(coord)},
            {"inflight",mesh.HasInflightMeshBuild(coord)},
            {"awaiting_field",cache.IsGeometryAwaitingLight(coord)},
            {"gpu_pending",mesh.IsPendingGpuApply(coord)},
            {"preview",cache.HasProvisionalLightPreview(coord)},
            {"stale_geom",cache.GetMeshApplyStaleGeomCount()},
            {"stale_light",cache.GetMeshApplyStaleLightCount()},
            {"stale_revision",cache.GetMeshApplyStaleRevCount()},
            {"drop_no_active",cache.GetMeshApplyDropNoActiveCount()}};
        require(cache.GetPublishCount(coord)>publications_before &&
                    world.HasCurrentChunkSlicePublication(coord),
                "overflow successor actually publishes current mesh");
        report["mesh_completed_overflow"]["actual_successor_published"]=true;
      }
      {
        struct CancelDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~CancelDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        for(bool protected_case : {false,true}) {
        auto cancelled_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &cancelled=*cancelled_fixture_owner;
        cancelled.SetSpawnPoint({8,-40,8});
        cancelled.ProceduralTemplate.MinHeight=-48;
        cancelled.ProceduralTemplate.MaxHeight=-33;
        cancelled.ProceduralTemplate.SeaLevel=-40;
        cancelled.BlockWorld.SetVerticalProfile({-48,-33,-40});
        cancelled.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        cancelled.BlockWorld.SetFluidDefinitions(definitions.get());
        cancelled.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        cancelled.SetRenderSettings(settings);
        for(int x=0;x<(protected_case?32:16);++x) for(int z=0;z<16;++z) cancelled.BlockWorld.SetBlock({x,-48,z},8);
        cancelled.BlockWorld.SetBlock({8,-40,8},8);
        if(protected_case) cancelled.BlockWorld.SetBlock({24,-40,8},8);
        cancelled.GetLightingPipeline().FillAllLoadedChunks(cancelled.BlockWorld);
        auto &cancel_mesh=cancelled.GetMeshService();
        auto &cancel_cache=cancel_mesh.GetCache();
        cancel_mesh.RebuildChunkImmediate(cancelled.BlockWorld,*cancelled.BlockRegistry,coord);
        require(cancelled.HasCurrentChunkSlicePublication(coord),"cancel fixture starts with actual current predecessor");
        if(protected_case) cancel_mesh.RebuildChunkImmediate(cancelled.BlockWorld,*cancelled.BlockRegistry,{1,-3,0});
        cancel_mesh.SetMeshRebuildFocus({0,0,0},1,1);
        cancel_mesh.SetMeshSnapshotBudgetMs(1000);
        cancel_mesh.SetMeshEmergeTotalBudgetMs(1000);
        MeshWorkAdmission admission;
        admission.enforce_schedule_lanes=true; admission.max_schedule=1;
        admission.first_mesh_schedule=1; admission.remesh_schedule=1;
        cancel_mesh.SetMeshWorkAdmission(admission);
        cancel_mesh.SetMaxOutsideFocusMeshPerFrame(0);
        const auto schedule_cancel=[&](bool new_request,glm::ivec3 target) {
          if(new_request) cancel_cache.MarkDirtyPriority(target);
          require(WaitForProbeMeshCapture(cancel_cache,cancelled.BlockWorld,*cancelled.BlockRegistry,
                      target,cancel_cache.GetChunkMeshRevision(target)),"cancel fixture actual capture");
          const auto stats=cancel_cache.RebuildDirtyChunksWithStats(cancelled.BlockWorld,
              *cancelled.BlockRegistry,0,1,false,0,1000,true);
          const bool idle=cancel_cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5));
          report["mesh_cancel_schedule_steps"].push_back({{"protected_case",protected_case},{"target_x",target.x},
              {"scheduled",stats.Scheduled},{"target_owned",cancel_cache.HasCpuMeshBuildInFlight(target)}});
          require(stats.Scheduled==1 && idle && cancel_cache.HasCpuMeshBuildInFlight(target),
                  "cancel fixture completes exact target worker");
        };
        if(!protected_case) {
        const auto before=cancel_cache.GetPublishCount(coord);
        cancelled.BlockWorld.SetBlock({5,-40,5},8);
        schedule_cancel(true,coord);
        const bool completed=cancel_cache.GetMeshCompletedSize()==1;
        const auto requested_revision=cancel_cache.GetInflightSourceRevision(coord);
        report["mesh_cancel_revision_witness"]={{"active",cancel_mesh.HasInflightMeshBuild(coord)},
            {"submitted",requested_revision},{"desired",cancel_mesh.GetChunkMeshRevision(coord)},
            {"published",cancel_cache.GetMeshPublishRevs(coord).geom_rev},
            {"inputs_current",cancel_cache.IsPublishedMeshCurrentForInputs(coord,cancelled.BlockWorld)}};
        cancel_cache.CancelAsyncInFlightKeepDirty();
        report["mesh_completed_cancel"]={{"completed_before_cancel",completed},
            {"dirty",cancel_mesh.IsChunkMeshDirty(coord)},
            {"retained_draw",cancel_mesh.HasDrawableGreedyMesh(coord)},
            {"inflight",cancel_mesh.HasInflightMeshBuild(coord)},
            {"current",cancelled.HasCurrentChunkSlicePublication(coord)}};
        require(completed && cancel_mesh.IsChunkMeshDirty(coord) &&
                    cancel_mesh.HasDrawableGreedyMesh(coord) && !cancel_mesh.HasInflightMeshBuild(coord) &&
                    !cancelled.HasCurrentChunkSlicePublication(coord),
                "cancel keeps executable current mesh debt while retaining predecessor draw");
        schedule_cancel(false,coord);
        cancel_mesh.DrainAsyncMeshResults(cancelled.BlockWorld,*cancelled.BlockRegistry,1);
        const bool successor=cancel_cache.GetPublishCount(coord)>before &&
            cancelled.HasCurrentChunkSlicePublication(coord);
        report["mesh_completed_cancel"]["actual_successor_published"]=successor;
        report["mesh_completed_cancel"]["same_requested_revision"]=
            cancel_mesh.GetChunkMeshRevision(coord)==requested_revision;
        require(successor,"cancelled mesh successor actually publishes current inputs");
        } else {
        const glm::ivec3 outside(1,-3,0);
        cancelled.BlockWorld.SetBlock({6,-40,6},8);
        cancelled.BlockWorld.SetBlock({25,-40,8},8);
        cancel_cache.SetMeshCompletedCapacity(4);
        const auto lease_before=cancel_cache.GetPublishCount(coord);
        const auto outside_before=cancel_cache.GetPublishCount(outside);
        schedule_cancel(true,coord);
        schedule_cancel(true,outside);
        require(cancel_cache.GetMeshCompletedSize()==2,"lease fixture has two exact completed jobs");
        cancel_cache.CancelAsyncInFlightKeepDirty({0,0,0},0);
        const bool protected_cpu=cancel_cache.HasCpuMeshBuildInFlight(coord);
        const bool protected_dirty=cancel_mesh.IsChunkMeshDirty(coord);
        const bool outside_dirty=cancel_mesh.IsChunkMeshDirty(outside);
        report["mesh_protected_cancel"]={{"protected_cpu",protected_cpu},
            {"protected_active",cancel_mesh.HasInflightMeshBuild(coord)},
            {"protected_dirty",protected_dirty},{"completed",cancel_cache.GetMeshCompletedSize()},
            {"outside_cpu",cancel_cache.HasCpuMeshBuildInFlight(outside)},
            {"outside_active",cancel_mesh.HasInflightMeshBuild(outside)},
            {"outside_dirty",outside_dirty}};
        require(protected_cpu && !protected_dirty && cancel_cache.GetMeshCompletedSize()==1 &&
                    !cancel_cache.HasCpuMeshBuildInFlight(outside) &&
                    !cancel_mesh.HasInflightMeshBuild(outside) && outside_dirty,
                "protected lease preserves real completed CPU job while cancelling outside debt");
        cancel_mesh.DrainAsyncMeshResults(cancelled.BlockWorld,*cancelled.BlockRegistry,1);
        const bool protected_published=cancel_cache.GetPublishCount(coord)>lease_before &&
            cancelled.HasCurrentChunkSlicePublication(coord);
        report["mesh_protected_cancel"]["protected_published_without_reschedule"]=protected_published;
        require(protected_published,"protected original job publishes without recapture or reschedule");
        schedule_cancel(false,outside);
        cancel_mesh.DrainAsyncMeshResults(cancelled.BlockWorld,*cancelled.BlockRegistry,1);
        const bool outside_published=cancel_cache.GetPublishCount(outside)>outside_before &&
            cancelled.HasCurrentChunkSlicePublication(outside);
        report["mesh_protected_cancel"]["outside_successor_published"]=outside_published;
        require(outside_published,"outside cancelled debt returns to actual current publication");
        }
        }
      }
      {
        struct FifoDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~FifoDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        auto fifo_world_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &fifo_world=*fifo_world_fixture_owner;
        fifo_world.SetSpawnPoint({8,-40,8});
        fifo_world.ProceduralTemplate.MinHeight=-48;
        fifo_world.ProceduralTemplate.MaxHeight=31;
        fifo_world.ProceduralTemplate.AsyncRelight=false;
        fifo_world.BlockWorld.SetVerticalProfile({-48,31,-40});
        fifo_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        fifo_world.BlockWorld.SetFluidDefinitions(definitions.get());
        fifo_world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        auto full_settings=settings;
        full_settings.Lighting=LightingMode::Full;
        full_settings.AsyncMeshing=false;
        fifo_world.SetRenderSettings(full_settings);
        fifo_world.BlockWorld.SetBlock({8,-40,8},8);
        fifo_world.BlockWorld.SetBlock({8,24,8},8);
        auto &fifo=*fifo_world.Persistence;
        fifo.EnqueueTerrainColumnRelight(0,0,false,-48,-33,"q08_column_negative",&fifo_world);
        fifo.EnqueueTerrainColumnRelight(0,0,true,16,31,"q08_column_positive",&fifo_world);
        fifo.PromoteTerrainColumnRelight({0,0});
        fifo.PromoteTerrainColumnRelight({0,0});
        const auto info=fifo.GetTerrainColumnRelightQueueInfo({0,0});
        const bool exact=info.keyed && info.priority && info.in_deque && info.y_band_defined &&
            info.min_world_y==-48 && info.max_world_y==31 &&
            fifo.GetPendingTerrainColumnRelightCount()==1;
        require(exact,"column FIFO coalescing/promotion preserves signed union exactly once");
        const auto catalog=fifo_world.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto installed=[&]() {
          return fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({0,-3,0},catalog) &&
              fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({0,1,0},catalog);
        };
        for(int n=0;n<8 && !installed();++n) {
          UFrameDeadline::Get().BeginFrame(5000);
          fifo.DrainTerrainColumnRelights(fifo_world,1);
        }
        report["relight_fifo_column_band"]={{"exact_signed_union",exact},
            {"negative_and_positive_installed",installed()},
            {"pending",fifo.GetPendingTerrainColumnRelightCount()}};
        require(installed(),"actual FIFO consumer installs current light in both signed bands");
      }
      {
        struct PressureDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~PressureDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        auto fifo_world_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &fifo_world=*fifo_world_fixture_owner;
        fifo_world.SetSpawnPoint({56,-40,8});
        fifo_world.ProceduralTemplate.MinHeight=-48;
        fifo_world.ProceduralTemplate.MaxHeight=31;
        fifo_world.ProceduralTemplate.AsyncRelight=false;
        fifo_world.BlockWorld.SetVerticalProfile({-48,31,-40});
        fifo_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        fifo_world.BlockWorld.SetFluidDefinitions(definitions.get());
        fifo_world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        auto full_settings=settings;
        full_settings.Lighting=LightingMode::Full;
        full_settings.AsyncMeshing=false;
        fifo_world.SetRenderSettings(full_settings);
        fifo_world.BlockWorld.SetBlock({56,-40,8},8);
        fifo_world.BlockWorld.SetBlock({56,24,8},8);
        auto &fifo=*fifo_world.Persistence;
        fifo.TrimFarRelightFifoFarthest({0,0,0},16);
        for(int n=0;n<16;++n)
          fifo.EnqueueTerrainColumnRelight((n+8)*CHUNK_SIZE,0,false,-48,-33,"q08_pressure_blocker");
        require(fifo.GetPendingTerrainColumnRelightCount()==16,"pressure fixture fills actual FIFO to16");
        fifo.SetColumnLightComplete({3,0},true,"q08_pressure_baseline");
        fifo.EnqueueTerrainColumnRelight(48,0,false,-48,-33,"q08_pressure_negative",&fifo_world);
        fifo.EnqueueTerrainColumnRelight(48,0,true,16,31,"q08_pressure_positive",&fifo_world);
        const auto denied=fifo.GetTerrainColumnRelightQueueInfo({48,0});
        const bool retained=!denied.keyed && denied.deferred_far && denied.y_band_defined &&
            denied.min_world_y==-48 && denied.max_world_y==31 &&
            fifo.GetPendingTerrainColumnRelightCount()==16 && !fifo.IsColumnLightComplete({3,0});
        require(retained,"pressure denial coalesces signed work into deferred owner and invalidates disk complete");
        for(int n=0;n<16;++n) fifo.CancelTerrainColumnRelight({(n+8)*CHUNK_SIZE,0});
        require(fifo.GetPendingTerrainColumnRelightCount()==0,"explicit blocker retirement removes FIFO pressure");
        const int admitted=fifo.AdmitDeferredFarRelightColumns(fifo_world,{3,0,0},4);
        const auto current=fifo.GetTerrainColumnRelightQueueInfo({48,0});
        const bool readmitted=admitted==1 && current.keyed && current.y_band_defined &&
            current.min_world_y==-48 && current.max_world_y==31 && !current.deferred_far;
        require(readmitted,"deferred band re-admits exactly without new producer request");
        const auto catalog=fifo_world.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto installed=[&]() {
          return fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({3,-3,0},catalog) &&
              fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({3,1,0},catalog);
        };
        for(int n=0;n<8 && !installed();++n) {
          UFrameDeadline::Get().BeginFrame(5000);
          fifo.DrainTerrainColumnRelights(fifo_world,1);
        }
        report["relight_fifo_pressure_band"]={{"deferred_exact",retained},
            {"readmitted_without_ingress",readmitted},{"negative_and_positive_installed",installed()},
            {"pending",fifo.GetPendingTerrainColumnRelightCount()}};
        require(installed(),"deferred actual FIFO successor installs both signed light targets");
      }
      {
        struct BoundaryDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~BoundaryDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        auto fifo_world_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &fifo_world=*fifo_world_fixture_owner;
        fifo_world.SetSpawnPoint({-8,-40,-8});
        fifo_world.ProceduralTemplate.MinHeight=-48;
        fifo_world.ProceduralTemplate.MaxHeight=31;
        fifo_world.ProceduralTemplate.AsyncRelight=false;
        fifo_world.BlockWorld.SetVerticalProfile({-48,31,-40});
        fifo_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        fifo_world.BlockWorld.SetFluidDefinitions(definitions.get());
        fifo_world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        auto full_settings=settings;
        full_settings.Lighting=LightingMode::Full;
        full_settings.AsyncMeshing=false;
        fifo_world.SetRenderSettings(full_settings);
        fifo_world.BlockWorld.SetBlock({-8,-40,-8},8);
        fifo_world.BlockWorld.SetBlock({-8,24,-8},8);
        auto &fifo=*fifo_world.Persistence;
        fifo.EnqueueBoundaryDependencyRelight(fifo_world,-1,-1,-48,-33);
        fifo.EnqueueBoundaryDependencyRelight(fifo_world,-8,-8,16,31);
        fifo.EnqueueBoundaryDependencyRelight(fifo_world,-16,-16,-48,-33);
        const auto info=fifo.GetTerrainColumnRelightQueueInfo({-16,-16});
        const bool exact=info.keyed && info.priority && info.in_deque &&
            info.boundary_dependency && info.y_band_defined &&
            info.min_world_y==-48 && info.max_world_y==31 &&
            fifo.GetPendingTerrainColumnRelightCount()==1;
        require(exact,"boundary producer normalizes negative column key and preserves exact signed band once");
        const auto catalog=fifo_world.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto installed=[&]() {
          return fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({-1,-3,-1},catalog) &&
              fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({-1,1,-1},catalog);
        };
        for(int n=0;n<8 && !installed();++n) {
          UFrameDeadline::Get().BeginFrame(5000);
          fifo.DrainTerrainColumnRelights(fifo_world,1);
        }
        const auto terminal=fifo.GetTerrainColumnRelightQueueInfo({-16,-16});
        const bool retired=!terminal.keyed && !terminal.boundary_dependency &&
            fifo.GetPendingTerrainColumnRelightCount()==0;
        report["relight_boundary_band"]={{"exact_signed_union",exact},
            {"negative_and_positive_installed",installed()},{"terminal_marker_retired",retired}};
        require(installed() && retired,"boundary exact target installs current light and retires only completed marker");
      }
      {
        struct VisibleBandDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~VisibleBandDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        for(const bool first_mesh : {false,true}) {
        auto fifo_world_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &fifo_world=*fifo_world_fixture_owner;
        fifo_world.SetSpawnPoint({8,24,8});
        fifo_world.ProceduralTemplate.MinHeight=-48;
        fifo_world.ProceduralTemplate.MaxHeight=31;
        fifo_world.ProceduralTemplate.AsyncRelight=true;
        fifo_world.BlockWorld.SetVerticalProfile({-48,31,-40});
        fifo_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        fifo_world.BlockWorld.SetFluidDefinitions(definitions.get());
        fifo_world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        auto full_settings=settings;
        full_settings.Lighting=LightingMode::Full;
        full_settings.AsyncMeshing=false;
        fifo_world.SetRenderSettings(full_settings);
        fifo_world.BlockWorld.SetBlock({8,-40,8},8);
        fifo_world.BlockWorld.SetBlock({8,24,8},8);
        auto &fifo=*fifo_world.Persistence;
        fifo_world.AsyncRelight=std::make_unique<UAsyncRelightBuilder>(1);
        const auto initial_job=fifo_world.NextAsyncRelightJobId;
        uint8_t first_outcome=0,second_outcome=0;
        if(first_mesh) {
          fifo_world.NoteVisibleFirstMeshRelightBand({0,0},-48,-33);
          fifo.EnqueueTerrainColumnRelight(0,0,false,-48,-33,"q08_first_mesh_negative",&fifo_world);
          fifo_world.NoteVisibleFirstMeshRelightBand({0,0},16,31);
          fifo.EnqueueTerrainColumnRelight(0,0,true,16,31,"q08_first_mesh_positive",&fifo_world);
        } else {
          require(fifo.EnqueueVisibleDrawGateRelight(0,0,-48,-33,{0,0,0},4,{{0,0}},
              &first_outcome,nullptr,"q08_draw_gate_negative"),"draw-gate first band admitted");
          require(fifo.EnqueueVisibleDrawGateRelight(0,0,16,31,{0,0,0},4,{{0,0}},
              &second_outcome,nullptr,"q08_draw_gate_positive"),"draw-gate second band coalesced");
        }
        const auto info=fifo.GetTerrainColumnRelightQueueInfo({0,0});
        const bool exact=info.keyed && info.priority && info.in_deque && info.y_band_defined &&
            info.min_world_y==-48 && info.max_world_y==31 &&
            fifo.GetPendingTerrainColumnRelightCount()==1;
        require(exact,"visible producer preserves both signed targets under one priority key");
        const auto catalog=fifo_world.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto installed=[&]() {
          return fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({0,-3,0},catalog) &&
              fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({0,1,0},catalog);
        };
        int submitted=0;
        for(int n=0;n<8 && !installed();++n) {
          UFrameDeadline::Get().BeginFrame(5000);
          fifo.DrainTerrainColumnRelights(fifo_world,1);
          require(fifo_world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),
              "visible signed-band actual relight worker finishes");
          fifo_world.DrainAsyncRelightResults(8,false,false);
          submitted=static_cast<int>(fifo_world.NextAsyncRelightJobId-initial_job);
        }
        report["relight_visible_bands"].push_back({{"first_mesh",first_mesh},
            {"exact_signed_union",exact},{"first_outcome",first_outcome},
            {"second_outcome",second_outcome},{"actual_jobs",submitted},
            {"negative_and_positive_installed",installed()}});
        require(submitted>0 && installed(),"visible exact bands survive async surface selection and actual install");
        }
      }
      {
        struct TrimDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~TrimDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        for(const bool priority : {false,true}) {
        auto fifo_world_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &fifo_world=*fifo_world_fixture_owner;
        fifo_world.SetSpawnPoint({152,-40,8});
        fifo_world.ProceduralTemplate.MinHeight=-48;
        fifo_world.ProceduralTemplate.MaxHeight=31;
        fifo_world.ProceduralTemplate.AsyncRelight=false;
        fifo_world.BlockWorld.SetVerticalProfile({-48,31,-40});
        fifo_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        fifo_world.BlockWorld.SetFluidDefinitions(definitions.get());
        fifo_world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        auto full_settings=settings;
        full_settings.Lighting=LightingMode::Full;
        full_settings.AsyncMeshing=false;
        fifo_world.SetRenderSettings(full_settings);
        fifo_world.BlockWorld.SetBlock({152,-40,8},8);
        fifo_world.BlockWorld.SetBlock({152,24,8},8);
        auto &fifo=*fifo_world.Persistence;
        fifo.EnqueueTerrainColumnRelight(144,0,priority,-48,31,"q08_trim_target",&fifo_world);
        fifo.EnqueueTerrainColumnRelight(0,0,false,-48,-33,"q08_trim_protected");
        require(fifo.GetPendingTerrainColumnRelightCount()==2,"trim fixture owns target and protected survivor");
        const int trimmed=fifo.TrimFarRelightFifoFarthest({0,0,0},1,0);
        const auto deferred=fifo.GetTerrainColumnRelightQueueInfo({144,0});
        const bool retained=trimmed==1 && !deferred.keyed && deferred.deferred_far &&
            deferred.y_band_defined && deferred.min_world_y==-48 && deferred.max_world_y==31 &&
            fifo.IsTerrainColumnRelightQueued({0,0}) && fifo.GetPendingTerrainColumnRelightCount()==1;
        require(retained,"normal or priority trim transfers exact signed target while protected survivor stays");
        fifo.CancelTerrainColumnRelight({0,0});
        const int admitted=fifo.AdmitDeferredFarRelightColumns(fifo_world,{9,0,0},4);
        const auto readmitted=fifo.GetTerrainColumnRelightQueueInfo({144,0});
        const bool exact=admitted==1 && readmitted.keyed && !readmitted.deferred_far &&
            readmitted.priority==priority && readmitted.y_band_defined &&
            readmitted.min_world_y==-48 && readmitted.max_world_y==31;
        require(exact,"trim successor retains signed interval and priority without new target ingress");
        const auto catalog=fifo_world.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto installed=[&]() {
          return fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({9,-3,0},catalog) &&
              fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({9,1,0},catalog);
        };
        for(int n=0;n<8 && !installed();++n) {
          UFrameDeadline::Get().BeginFrame(5000);
          fifo.DrainTerrainColumnRelights(fifo_world,1);
        }
        report["relight_fifo_trim"].push_back({{"priority",priority},{"deferred_exact",retained},
            {"readmitted_exact",exact},{"negative_and_positive_installed",installed()},
            {"pending",fifo.GetPendingTerrainColumnRelightCount()}});
        require(installed(),"trimmed actual FIFO target eventually installs both signed sections");
        }
      }
      {
        struct EvictionDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          int previous_cap=URuntimeTuning::Get().RelightFifoSoftCap;
          ~EvictionDeadlineRestore() { UFrameDeadline::Get()=previous; URuntimeTuning::Get().RelightFifoSoftCap=previous_cap; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        for(int mode=0;mode<3;++mode) {
        URuntimeTuning::Get().RelightFifoSoftCap=mode==0?1:96;
        auto fifo_world_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &fifo_world=*fifo_world_fixture_owner;
        fifo_world.SetSpawnPoint({216,-40,8});
        fifo_world.ProceduralTemplate.MinHeight=-48;
        fifo_world.ProceduralTemplate.MaxHeight=31;
        fifo_world.ProceduralTemplate.AsyncRelight=false;
        fifo_world.BlockWorld.SetVerticalProfile({-48,31,-40});
        fifo_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        fifo_world.BlockWorld.SetFluidDefinitions(definitions.get());
        fifo_world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        auto full_settings=settings;
        full_settings.Lighting=LightingMode::Full;
        full_settings.AsyncMeshing=false;
        fifo_world.SetRenderSettings(full_settings);
        fifo_world.BlockWorld.SetBlock({216,-40,8},8);
        fifo_world.BlockWorld.SetBlock({216,24,8},8);
        auto &fifo=*fifo_world.Persistence;
        uint8_t outcome=0;
        if(mode==0) {
          fifo.EnqueueTerrainColumnRelight(208,0,false,-48,31,"q08_softcap_victim",&fifo_world);
          fifo.EnqueueTerrainColumnRelight(224,0,false,-48,-33,"q08_softcap_trigger");
        } else {
          std::vector<glm::ivec2> protected_columns;
          const int blockers=mode==1?15:24;
          for(int n=0;n<blockers;++n) {
            const int cx=n+30;
            fifo.EnqueueTerrainColumnRelight(cx*CHUNK_SIZE,0,false,-48,-33,"q08_visible_blocker");
            protected_columns.push_back({cx,0});
          }
          if(mode==1)
            fifo.EnqueueTerrainColumnRelight(208,0,false,-48,31,"q08_visible_fifo_victim",&fifo_world);
          else for(int cx=6;cx<=13;++cx) {
            uint8_t side_outcome=0;
            require(fifo.EnqueueVisibleDrawGateRelight(cx*CHUNK_SIZE,0,-48,31,{0,0,0},20,
                protected_columns,&side_outcome,nullptr,"q08_side_lane_target") && side_outcome==9,
                "visible side lane accepts bounded exact target");
          }
          require(fifo.EnqueueVisibleDrawGateRelight(80,0,-48,-33,{0,0,0},20,protected_columns,
              &outcome,nullptr,"q08_nearer_visible_target") && outcome==(mode==1?3:14),
              "visible replacement selects expected FIFO or bounded side-lane victim");
        }
        const auto deferred=fifo.GetTerrainColumnRelightQueueInfo({208,0});
        const bool retained=!deferred.keyed && !deferred.deferred_visible && deferred.deferred_far &&
            deferred.y_band_defined && deferred.min_world_y==-48 && deferred.max_world_y==31;
        report["relight_fifo_eviction"].push_back({{"mode",mode},{"outcome",outcome},{"retained_exact",retained}});
        require(retained,"every accepted evicted target retains exact deferred band");
        fifo.CancelTerrainColumnRelight({224,0});
        for(int cx=5;cx<=12;++cx) fifo.CancelTerrainColumnRelight({cx*CHUNK_SIZE,0});
        for(int cx=30;cx<54;++cx) fifo.CancelTerrainColumnRelight({cx*CHUNK_SIZE,0});
        URuntimeTuning::Get().RelightFifoSoftCap=96;
        const int admitted=fifo.AdmitDeferredFarRelightColumns(fifo_world,{13,0,0},4);
        const auto restored=fifo.GetTerrainColumnRelightQueueInfo({208,0});
        const bool exact=admitted==1 && restored.keyed && !restored.deferred_far &&
            restored.y_band_defined && restored.min_world_y==-48 && restored.max_world_y==31;
        require(exact,"evicted target restores exact band without fresh target request");
        const auto catalog=fifo_world.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto installed=[&]() {
          return fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({13,-3,0},catalog) &&
              fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({13,1,0},catalog);
        };
        for(int n=0;n<8 && !installed();++n) {
          UFrameDeadline::Get().BeginFrame(5000);
          fifo.DrainTerrainColumnRelights(fifo_world,1);
        }
        report["relight_fifo_eviction"].back()["readmitted_exact"]=exact;
        report["relight_fifo_eviction"].back()["negative_and_positive_installed"]=installed();
        report["relight_fifo_eviction"].back()["pending"]=fifo.GetPendingTerrainColumnRelightCount();
        require(installed(),"evicted actual FIFO target installs both signed sections");
        }
      }
      {
        struct QuiesceFifoDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~QuiesceFifoDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        UFrameDeadline::Get().BeginFrame(5000);
        for(const bool deferred : {false,true}) {
        auto fifo_world_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &fifo_world=*fifo_world_fixture_owner;
        fifo_world.SetSpawnPoint({8,-40,8});
        fifo_world.ProceduralTemplate.MinHeight=-48;
        fifo_world.ProceduralTemplate.MaxHeight=31;
        fifo_world.ProceduralTemplate.AsyncRelight=false;
        fifo_world.BlockWorld.SetVerticalProfile({-48,31,-40});
        fifo_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        fifo_world.BlockWorld.SetFluidDefinitions(definitions.get());
        fifo_world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        auto full_settings=settings;
        full_settings.Lighting=LightingMode::Full;
        full_settings.AsyncMeshing=false;
        fifo_world.SetRenderSettings(full_settings);
        fifo_world.BlockWorld.SetBlock({8,-40,8},8);
        fifo_world.BlockWorld.SetBlock({8,24,8},8);
        auto &fifo=*fifo_world.Persistence;
        if(deferred) fifo.DeferFarRelightColumn({0,0},-48,31,true,"q08_quiesce");
        else fifo.EnqueueTerrainColumnRelight(0,0,true,-48,31,"q08_quiesce",&fifo_world);
        const auto before=fifo.GetTerrainColumnRelightQueueInfo({0,0});
        require(before.y_band_defined && before.min_world_y==-48 && before.max_world_y==31 &&
            (deferred?before.deferred_far:before.keyed),"quiesce fixture owns exact queued or deferred band");
        const auto next_job=fifo_world.NextAsyncRelightJobId;
        fifo_world.QuiesceBackgroundWork(std::chrono::milliseconds(100));
        const auto paused=fifo.GetTerrainColumnRelightQueueInfo({0,0});
        const bool retained=paused.y_band_defined && paused.min_world_y==-48 && paused.max_world_y==31 &&
            (deferred?paused.deferred_far:paused.keyed) && fifo_world.NextAsyncRelightJobId==next_job;
        require(retained,"temporary quiesce retains FIFO/deferred owner without dispatch");
        fifo_world.ResumeAfterSessionSave();
        if(deferred) require(fifo.AdmitDeferredFarRelightColumns(fifo_world,{0,0,0},4)==1,
            "resumed deferred target re-admits without new ingress");
        const auto catalog=fifo_world.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto installed=[&]() {
          return fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({0,-3,0},catalog) &&
              fifo_world.BlockWorld.HasCompleteLightSamplingCalculation({0,1,0},catalog);
        };
        for(int n=0;n<8 && !installed();++n) {
          UFrameDeadline::Get().BeginFrame(5000);
          fifo.DrainTerrainColumnRelights(fifo_world,1);
        }
        report["relight_fifo_quiesce"].push_back({{"deferred",deferred},{"retained",retained},
            {"negative_and_positive_installed",installed()},{"pending",fifo.GetPendingTerrainColumnRelightCount()}});
        require(installed(),"quiesced FIFO/deferred request completes actual current install after resume");
        }
      }
      {
        bool lifecycle_ok=true;
        for(const bool replace : {false,true}) {
          auto pending_world_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
          auto &pending_world=*pending_world_fixture_owner;
          pending_world.ProceduralTemplate.MinHeight=-48;
          pending_world.ProceduralTemplate.MaxHeight=-33;
          pending_world.BlockWorld.SetVerticalProfile({-48,-33,-40});
          pending_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
          pending_world.BlockWorld.SetFluidDefinitions(definitions.get());
          pending_world.SetRenderSettings(settings);
          auto &streaming=*pending_world.Streaming;
          const glm::ivec3 seed(-1,-3,0),shore(-1,0,0);
          // Lifecycle adapter: install already-accepted pending owners directly.
          // Producer/dedupe/physical drain are separate Q11 obligations.
          streaming.QueueTerrainPhysicsSeed(seed);
          streaming.DeferredShoreSealQueue.push_back(shore);
          streaming.DeferredShoreSealQueued.insert(shore);
          streaming.DeferredIntraChunkSealNeeded.insert(shore);
          if(replace) require(pending_world.TryAbandonTerrainForWorldReplace(), "retire idle seed world");
          else pending_world.QuiesceBackgroundWork(std::chrono::milliseconds(100));
          const bool retained=physics_seed_sections(streaming)==std::vector<glm::ivec3>{seed} &&
              streaming.DeferredShoreSealQueue==std::deque<glm::ivec3>{shore} &&
              streaming.DeferredShoreSealQueued.size()==1 && streaming.DeferredShoreSealQueued.count(shore)==1 &&
              streaming.DeferredIntraChunkSealNeeded.size()==1 && streaming.DeferredIntraChunkSealNeeded.count(shore)==1;
          const bool retired=streaming.DeferredPhysicsSeedQueue.empty() && streaming.DeferredShoreSealQueue.empty() &&
              streaming.DeferredShoreSealQueued.empty() && streaming.DeferredIntraChunkSealNeeded.empty();
          if(!replace) pending_world.ResumeAfterSessionSave();
          const bool accepted=replace?retired:retained;
          report["seed_seal_lifetime"].push_back({{"world_replace",replace},{"retained",retained},
              {"retired",retired},{"accepted",accepted}});
          lifecycle_ok=lifecycle_ok && accepted;
        }
        require(lifecycle_ok,"temporary quiesce retains seed/seal owners; permanent world replacement retires them");
      }
      {
        auto arrival_fixture_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &arrival=*arrival_fixture_owner;
        arrival.SetSpawnPoint({8,-40,8});
        arrival.ProceduralTemplate.MinHeight=-48; arrival.ProceduralTemplate.MaxHeight=31;
        arrival.ProceduralTemplate.SeaLevel=-40; arrival.ProceduralTemplate.FillWater=true;
        arrival.BlockWorld.SetVerticalProfile({-48,31,-40});
        arrival.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        arrival.BlockWorld.SetFluidDefinitions(definitions.get());
        arrival.SetRenderSettings(settings);
        arrival.BlockWorld.SetBlock({8,-40,8},9); arrival.BlockWorld.SetBlock({8,24,8},9);
        // A sparse pair of generation events can name distant bands, but
        // their receiving column must have a real base and no unloaded gaps.
        for(int x=0;x<CHUNK_SIZE;++x) for(int z=0;z<CHUNK_SIZE;++z)
          arrival.BlockWorld.SetBlock({x,-48,z},8);
        MaterializeTerrainColumnAirSlices(arrival.BlockWorld,{0,0,0},31,-48);
        require(arrival.BlockWorld.AdmitsTerrainColumnWrite({0,-3,0}) &&
                    arrival.BlockWorld.AdmitsTerrainColumnWrite({0,1,0}),
                "both signed event bands have writable fluid receivers");
        arrival.BlockWorld.SetFluidState({8,-40,8},FluidCellState::Flowing(3).WithKind(FluidKind::Water));
        arrival.BlockWorld.SetFluidState({8,24,8},FluidCellState::Flowing(3).WithKind(FluidKind::Water));
        PhysicsFeatureFlags seed_flags;
        seed_flags.EnableFluids=true; seed_flags.LiquidShadowMode=false;
        arrival.SetPhysicsProfile(PhysicsProfile::Standard);
        arrival.SetPhysicsFeatureFlags(seed_flags);
        auto &streaming=*arrival.Streaming;
        streaming.InitChunkScheduler(arrival);
        require(streaming.ChunkScheduler && streaming.ChunkScheduler->MarkDirty,
                "actual production generation-arrival callback installed");
        // Simulate two accepted column arrivals; execute the registered actual
        // consumer, not a replacement lambda. Q09 proves scheduler invocation.
        streaming.ChunkScheduler->MarkDirty({0,0,0},-40,-40,false);
        streaming.ChunkScheduler->MarkDirty({0,0,0},24,24,true);
        const bool bands=physics_seed_sections(streaming)==
            std::vector<glm::ivec3>{{0,-3,0},{0,1,0}};
        const bool shore=streaming.DeferredShoreSealQueue.size()==1 &&
            streaming.DeferredShoreSealQueued.count({0,0,0})==1 &&
            streaming.DeferredIntraChunkSealNeeded.count({0,0,0})==1;
        auto &physics=*arrival.BlockPhysicsService;
        physics.ClearFluidQueue();
        const auto initial=physics.GetFluidQueueStats();
        std::vector<size_t> depths;
        for (auto work : streaming.DeferredPhysicsSeedQueue) {
          require(SeedPhysicsOnChunkCommitted(arrival, physics, work,
                                             ChunkPhysicsSeedBudgets{}),
                  "both sparse generation bands complete in one slice");
          depths.push_back(physics.GetFluidQueueStats().Depth);
        }
        // Each isolated flowing cell can change itself and the five receivers
        // beside and below it. Probe the actual set via duplicate suppression.
        const auto seeded=physics.GetFluidQueueStats();
        for (const int y : {-40,24})
          for (const auto offset : {glm::ivec3(0),glm::ivec3(-1,0,0),glm::ivec3(1,0,0),
                                    glm::ivec3(0,0,-1),glm::ivec3(0,0,1),glm::ivec3(0,-1,0)})
            physics.PublishFluid(glm::ivec3(8,y,8)+offset);
        const auto checked=physics.GetFluidQueueStats();
        // An upper neighbour must be new. This also excludes disabled admission.
        physics.PublishFluid({8,-39,8});
        physics.PublishFluid({8,25,8});
        const auto controls=physics.GetFluidQueueStats();
        const bool frontier=initial.Depth==0 && depths==std::vector<size_t>{6,12} &&
            seeded.Depth==12 && seeded.Enqueued-initial.Enqueued==12 &&
            checked.Depth==12 && checked.Enqueued==seeded.Enqueued &&
            controls.Depth==14 && controls.Enqueued==seeded.Enqueued+2 && controls.Dropped==initial.Dropped;
        report["seed_arrival_bands"]={{"signed_sections",bands},{"shore_coalesced",shore},
            {"fluid_frontier_depth",seeded.Depth},{"section_depths",depths},
            {"after_expected_duplicates",checked.Depth},{"after_upper_controls",controls.Depth},
            {"actual_seed_completed",frontier}};
        require(bands && shore && frontier,
                "actual generation arrival seeds both signed sections and coalesces shore obligation");
      }
      {
        auto sync_world_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &sync_world=*sync_world_owner;
        sync_world.SetSpawnPoint({8,-40,8});
        sync_world.ProceduralTemplate.MinHeight=-48; sync_world.ProceduralTemplate.MaxHeight=-33;
        sync_world.ProceduralTemplate.SeaLevel=-40; sync_world.ProceduralTemplate.FillWater=true;
        sync_world.BlockWorld.SetVerticalProfile({-48,-33,-40});
        sync_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        sync_world.BlockWorld.SetFluidDefinitions(definitions.get());
        sync_world.SetRenderSettings(settings);
        sync_world.BlockWorld.SetBlock({8,-48,8},8);
        auto &streaming=*sync_world.Streaming;
        streaming.EnsureStreamer(sync_world.BlockWorld,*sync_world.BlockRegistry,17,
                                 sync_world.ProceduralTemplate);
        streaming.InitStreamerCallbacks(sync_world);
        require(streaming.Streamer->OnRelightTerrainColumn && streaming.ChunkScheduler->MarkDirty,
                "actual sync and async production arrival callbacks installed");
        streaming.Streamer->OnRelightTerrainColumn({0,0,0});
        streaming.Streamer->OnRelightTerrainColumn({0,0,0});
        const bool sync_deduped=streaming.DeferredShoreSealQueue.size()==1 &&
            streaming.DeferredShoreSealQueued.count({0,0,0})==1;
        const auto sync_count=streaming.DeferredShoreSealQueue.size();
        streaming.ChunkScheduler->MarkDirty({0,0,0},-48,-33,true);
        const bool shared=streaming.DeferredShoreSealQueue.size()==1 &&
            streaming.DeferredShoreSealQueued.count({0,0,0})==1;
        report["seal_sync_ingress"]={{"sync_deduped",sync_deduped},{"sync_count",sync_count},
            {"shared_async_owner",shared},{"mixed_count",streaming.DeferredShoreSealQueue.size()}};
        require(sync_deduped && shared,"sync shore arrival shares one dedupe owner with async arrival");
      }
      {
        struct DrainEnvironmentRestore {
          UFrameDeadline deadline=UFrameDeadline::Get();
          bool scan=PreferGpuFluidColumnScan();
          ~DrainEnvironmentRestore() { UFrameDeadline::Get()=deadline; SetPreferGpuFluidColumnScan(scan); }
        } restore;
        for(const bool world_replace : {false,true}) {
        auto drain_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &drain=*drain_owner;
        drain.SetSpawnPoint({8,-40,8});
        drain.ProceduralTemplate.MinHeight=-48; drain.ProceduralTemplate.MaxHeight=-33;
        drain.ProceduralTemplate.SeaLevel=-40; drain.ProceduralTemplate.FillWater=true;
        drain.ProceduralTemplate.AsyncRelight=false;
        auto terrain_defs=definitions;
        if(world_replace) {
          // The old world spans both the submerged sections and the flat
          // generator's y=0..3 strata. Keep its aliases local to this probe.
          terrain_defs=std::make_shared<UBlockDefinitionStorage>();
          terrain_defs->ReplaceAll({{8,stone},{9,water}},
              {{"stone",8},{"water",9},{"grass",8},{"dirt",8},{"bedrock",8}});
          drain.ProceduralTemplate.MaxHeight=15;
        }
        drain.BlockWorld.SetVerticalProfile({-48,drain.ProceduralTemplate.MaxHeight,-40});
        drain.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,terrain_defs);
        drain.BlockWorld.SetFluidDefinitions(terrain_defs.get());
        drain.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        drain.SetRenderSettings(settings);
        PhysicsFeatureFlags flags; flags.EnableFluids=true; flags.LiquidShadowMode=false;
        drain.SetPhysicsProfile(PhysicsProfile::Standard); drain.SetPhysicsFeatureFlags(flags);
        drain.SetLastMovementFrameMs(1);
        uint64_t old_incarnation=0;
        if(world_replace) {
          drain.BlockWorld.SetBlock({8,-45,8},8);
          drain.BlockWorld.SetBlock({3*CHUNK_SIZE+8,-44,8},8);
          old_incarnation=drain.BlockWorld.GetChunkManager().GetChunk({0,-3,0})->GetIncarnation();
          auto &old_streaming=*drain.Streaming;
          old_streaming.QueueTerrainPhysicsSeed({0,-3,0});
          old_streaming.QueueTerrainPhysicsSeed({3,-3,0});
          auto &faces=old_streaming.GetEmergeCoordinator();
          faces.ResetFaceDebtEpoch(drain);
          const auto epoch=faces.FaceDebtWorldEpoch_;
          // A target without current demand retires on the first attempt.
          // The second request still belongs to the world being replaced.
          for(int x : {0,3,0,3}) {
            old_streaming.QueueTerrainPhysicsSeed({x,-3,0});
            old_streaming.QueueTerrainShoreSeal({x,0,0},true);
            faces.EnqueueFaceDebtRepair({x,-3,0});
          }
          const auto owns_pair=[&]() {
            for(int x : {0,3})
              if(!old_streaming.DeferredPhysicsSeedBySection.count({x,-3,0}) ||
                 !old_streaming.DeferredShoreSealQueued.count({x,0,0}) ||
                 !old_streaming.DeferredIntraChunkSealNeeded.count({x,0,0})) return false;
            return true;
          };
          require(old_streaming.InitChunkScheduler(drain),"joint generation scheduler");
          {
            auto &scheduler=*old_streaming.ChunkScheduler;
            auto flat=drain.ProceduralTemplate;
            flat.Generator=ProceduralGenerator::Flat;
            flat.FlatSurfaceY=3;
            flat.EnableTrees=flat.EnableGroundCover=flat.EnableDecoration=false;
            flat.EnableStructures=flat.EnableOres=flat.EnableCaves=false;
            const glm::ivec3 home{7,0,0}, excess{2000,0,0};
            constexpr auto cap=UChunkLoadScheduler::kMaxActiveGenerationRequests;
            UFrameDeadline::Get().BeginFrame(5000);
            require(scheduler.RequestLoad(home,0,flat) &&
                    scheduler.StartQueuedGenerationWorkers(1)==1,"joint generation start");
            // WaitForWorkersIdle drains completed results during shutdown.
            // The owner must retain the real output here until Tick installs it.
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            while(!scheduler.GetCompletedReadyCount() && std::chrono::steady_clock::now()<deadline)
              std::this_thread::yield();
            require(scheduler.GetCompletedReadyCount()==1,"joint ready column");
            for(int i=1;i<int(cap);++i)
              require(scheduler.RequestLoad({100+i,0,0},1,flat),"joint request fill");
            const bool refused=!scheduler.RequestLoad(excess,1,flat) && !scheduler.IsPending(excess);
            scheduler.Tick(drain.BlockWorld,0,0);
            faces.DrainFaceDebtRepairs(drain,0);
            const auto held=scheduler.GetGenerationOwnerSourceSnapshot();
            const bool paused=held.OutputSourcesComplete() && held.active==cap && held.queued==cap-1 &&
                held.ready==1 && scheduler.GetState(home)==ChunkLoadState::Ready && owns_pair() &&
                old_streaming.DeferredPhysicsSeedQueue.size()==2 &&
                old_streaming.DeferredShoreSealQueue.size()==2 &&
                faces.PendingFaceDebtRepairs_.size()==2 && faces.PendingFaceDebtRepairSet_.size()==2;
            auto &joint=report["joint_terrain_pressure"];
            joint={{"active",held.active},{"queued",held.queued},{"ready",held.ready},
                   {"refused",refused},{"paused",paused}};
            require(refused && paused,"joint pressure retains generation, seed, shore and face owners");
            UFrameDeadline::Get().BeginFrame(5000);
            scheduler.Tick(drain.BlockWorld,1,0);
            faces.DrainFaceDebtRepairs(drain,1);
            const bool installed=scheduler.IsCommitted(home) &&
                drain.BlockWorld.GetBlock({7*CHUNK_SIZE+8,1,8})==8;
            const bool readmitted=scheduler.RequestLoad(excess,1,flat) && scheduler.IsPending(excess);
            const auto next=scheduler.GetGenerationOwnerSourceSnapshot();
            const bool resumed=next.CountsComplete() && next.active==cap && next.queued==cap &&
                next.ready==0 && owns_pair() && old_streaming.DeferredPhysicsSeedBySection.count({7,0,0}) &&
                old_streaming.DeferredShoreSealQueued.count(home) &&
                faces.PendingFaceDebtRepairs_.size()==1 && faces.PendingFaceDebtRepairSet_.size()==1 &&
                faces.PendingFaceDebtRepairSet_.count({3,-3,0});
            joint["installed"]=installed;
            joint["readmitted"]=readmitted;
            joint["queued_after"]=next.queued;
            joint["seed_after"]=old_streaming.DeferredPhysicsSeedQueue.size();
            joint["shore_after"]=old_streaming.DeferredShoreSealQueue.size();
            joint["face_after"]=faces.PendingFaceDebtRepairs_.size();
            joint["resumed"]=resumed;
            require(installed && readmitted && resumed,"joint generation install and renewed admission");
          }
          require(drain.TryAbandonTerrainForWorldReplace(), "retire joint terrain world");
          faces.ResetFaceDebtEpoch(drain);
          const bool retired=!old_streaming.ChunkScheduler && faces.FaceDebtWorldEpoch_!=epoch &&
              faces.PendingFaceDebtRepairs_.empty() && faces.PendingFaceDebtRepairSet_.empty() &&
              old_streaming.DeferredPhysicsSeedBySection.empty();
          report["joint_terrain_pressure"]["retired"]=retired;
          require(retired,"joint retirement of generation, seed index and old face epoch");
          drain.ProceduralTemplate.MaxHeight=-33;
          drain.BlockWorld.SetVerticalProfile({-48,-33,-40});
          require(drain.BlockWorld.CountNonAir()==0 &&
              old_streaming.DeferredPhysicsSeedQueue.empty() && old_streaming.DeferredShoreSealQueue.empty() &&
              old_streaming.DeferredShoreSealQueued.empty() && old_streaming.DeferredIntraChunkSealNeeded.empty(),
              "actual world replacement retires old terrain and all accepted seed/seal owners");
        }
        for(int x=0;x<CHUNK_SIZE;++x) for(int z=0;z<CHUNK_SIZE;++z)
          drain.BlockWorld.SetBlock({x,-48,z},8);
        drain.BlockWorld.SetBlock({8,-40,8},9);
        drain.BlockWorld.SetFluidState({8,-40,8},FluidCellState::Flowing(3).WithKind(FluidKind::Water));
        const bool fresh_incarnation=!world_replace ||
            drain.BlockWorld.GetChunkManager().GetChunk({0,-3,0})->GetIncarnation()!=old_incarnation;
        require(fresh_incarnation,"replacement terrain owns a fresh actual incarnation");
        auto &streaming=*drain.Streaming;
        auto &drain_mesh=*drain.MeshService;
        auto &drain_cache=drain_mesh.GetCache();
        UFrameDeadline::Get().BeginFrame(5000);
        drain_mesh.RebuildChunkImmediate(drain.BlockWorld,*drain.BlockRegistry,{0,-3,0});
        require(drain_mesh.HasDrawableGreedyMesh({0,-3,0}),"drain starts with actual healthy mesh");
        SetPreferGpuFluidColumnScan(true);
        const auto *before=drain_cache.GetFluidSurfaceSlice(drain.BlockWorld,*drain.BlockRegistry,{0,0,0},-40);
        require(before && before->HasSurface(8,8) && before->BottomBlockY[8][8]==-40,
                "drain starts with actual warm pre-seal fluid map");
        // Accepted pending-owner adapter; actual producer boundaries are covered
        // by the three ingress receipts. Do not invoke seed/seal by hand here.
        streaming.QueueTerrainPhysicsSeed({0,-3,0});
        streaming.QueueTerrainShoreSeal({0,0,0},true);
        bool seed_seen=false,mutation=false,save=false,light=false,map_invalidated=false;
        int ticks=0;
        for(;ticks<16;++ticks) {
          UFrameDeadline::Get().BeginFrame(5000);
          drain.DrainTerrainRelightQueueBudget(8);
          drain_mesh.RebuildChunkImmediate(drain.BlockWorld,*drain.BlockRegistry,{0,-3,0});
          streaming.TickAsyncChunkSystems(drain);
          seed_seen=seed_seen || drain.BlockPhysicsService->GetFluidQueueStats().Depth>0;
          mutation=mutation || drain.BlockWorld.GetBlock({8,-41,8})==9;
          save=save || drain.ModifiedChunks.count({0,-3,0})==1;
          light=light || drain.HasPendingLightBeforeMeshNear({0,0,0},0) ||
              drain.Persistence->GetPendingTerrainColumnRelightCount()>0;
          map_invalidated=map_invalidated || drain_cache.GetFluidSurfaceDirtyGroundChunks().count({0,0,0})==1;
          if(streaming.DeferredPhysicsSeedQueue.empty() && streaming.DeferredShoreSealQueue.empty() &&
              streaming.DeferredShoreSealQueued.empty() && streaming.DeferredIntraChunkSealNeeded.empty()) break;
        }
        const bool terminal=streaming.DeferredPhysicsSeedQueue.empty() && streaming.DeferredShoreSealQueue.empty() &&
            streaming.DeferredShoreSealQueued.empty() && streaming.DeferredIntraChunkSealNeeded.empty();
        const auto direct=FindFluidColumnSurfaceAt(drain.BlockWorld,*drain.BlockRegistry,8,8,-40);
        const auto *current=drain_cache.GetFluidSurfaceSlice(drain.BlockWorld,*drain.BlockRegistry,{0,0,0},-40);
        const bool current_map=current && direct.valid && current->BottomBlockY[8][8]==direct.bottomBlockY &&
            current->SurfaceBlockY[8][8]==direct.surfaceBlockY && direct.bottomBlockY<-40;
        const bool old_world_absent=!world_replace ||
            !drain.BlockWorld.GetChunkManager().HasChunk({3,-3,0});
        report[world_replace?"seed_seal_replace_drain":"seed_seal_streaming_drain"]=
            {{"ticks",ticks+1},{"terminal",terminal},{"world_replace",world_replace},
            {"fresh_incarnation",fresh_incarnation},{"old_world_absent",old_world_absent},
            {"seed_seen",seed_seen},{"actual_seal_mutation",mutation},{"save_owner",save},
            {"light_owner",light},{"map_invalidated",map_invalidated},{"current_map",current_map},
            {"seed_pending",streaming.DeferredPhysicsSeedQueue.size()},
            {"shore_pending",streaming.DeferredShoreSealQueue.size()},
            {"focus_dirty",drain.PhysicsTelemetryData.FocusDirtyChunks},
            {"focus_missing",drain.PhysicsTelemetryData.FocusMissingMesh}};
        require(terminal && seed_seen && mutation && save && light && map_invalidated && current_map && old_world_absent,
                "actual streaming tick drains accepted seed/seal and retains downstream mutation owners");
        }
      }
      {
        struct UnloadDeadlineRestore {
          UFrameDeadline deadline=UFrameDeadline::Get();
          ~UnloadDeadlineRestore() { UFrameDeadline::Get()=deadline; }
        } restore;
        bool all_retired=true;
        for(const bool veto : {true,false}) {
          auto unloaded_owner=std::make_unique<UWorld>(nullptr,nullptr);
          auto &unloaded=*unloaded_owner;
          unloaded.SetSpawnPoint({8,-40,8});
          unloaded.ProceduralTemplate.MinHeight=-48; unloaded.ProceduralTemplate.MaxHeight=-33;
          unloaded.ProceduralTemplate.SeaLevel=-40; unloaded.ProceduralTemplate.FillWater=true;
          unloaded.ProceduralTemplate.AsyncChunkIo=false;
          unloaded.BlockWorld.SetVerticalProfile({-48,-33,-40});
          unloaded.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
          unloaded.BlockWorld.SetFluidDefinitions(definitions.get());
          unloaded.SetRenderSettings(settings);
          const auto folder=root/(veto?"seed-unload-veto":"seed-unload-success");
          fs::create_directories(folder); unloaded.SetWorldFolderPath(folder.string());
          const glm::ivec3 old(0,0,0),kept(64,0,0),old_seed(0,-3,0),kept_seed(64,-3,0);
          for(int x=0;x<CHUNK_SIZE;++x) for(int z=0;z<CHUNK_SIZE;++z) {
            unloaded.BlockWorld.SetBlock({x,-48,z},8);
            unloaded.BlockWorld.SetBlock({64*CHUNK_SIZE+x,-48,z},8);
          }
          require(IsTerrainChunkComplete(unloaded.BlockWorld,old,-33,kNoTerrainChunkSlice,-48),
                  "unload fixture owns complete terrain before veto or save");
          auto &streaming=*unloaded.Streaming;
          streaming.EnsureStreamer(unloaded.BlockWorld,*unloaded.BlockRegistry,17,unloaded.ProceduralTemplate);
          streaming.InitStreamerCallbacks(unloaded);
          streaming.Streamer->SetRenderDistance(3); streaming.Streamer->SetMaxLoadOpsPerFrame(4);
          streaming.Streamer->SetMaxUnloadOpsPerFrame(8);
          streaming.QueueTerrainPhysicsSeed(old_seed);
          streaming.QueueTerrainPhysicsSeed(kept_seed);
          streaming.DeferredShoreSealQueue={old,kept};
          streaming.DeferredShoreSealQueued={old,kept};
          streaming.DeferredIntraChunkSealNeeded={old,kept};
          if(veto) unloaded.BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(old);
          const auto incarnation=unloaded.BlockWorld.GetChunkManager().GetChunk(old_seed)->GetIncarnation();
          UFrameDeadline::Get().BeginFrame(5000);
          PlayerCapsule capsule;
          // Fixed explicit unload observer outside old keep ring, inside kept
          // column. This isolated API scene is not camera travel evidence.
          streaming.Streamer->UnloadPass({64*CHUNK_SIZE+8,-40,8},
              {float(64*CHUNK_SIZE+8),-40,8},capsule);
          const bool old_resident=unloaded.BlockWorld.GetChunkManager().HasChunk(old_seed);
          const bool kept_exact=unloaded.BlockWorld.GetChunkManager().HasChunk(kept_seed) &&
              streaming.DeferredShoreSealQueued.count(kept)==1 &&
              streaming.DeferredIntraChunkSealNeeded.count(kept)==1;
          bool accepted=false;
          if(veto) accepted=old_resident && kept_exact &&
              physics_seed_sections(streaming)==std::vector<glm::ivec3>{old_seed,kept_seed} &&
              streaming.DeferredShoreSealQueue==std::deque<glm::ivec3>{old,kept} &&
              streaming.DeferredShoreSealQueued.count(old)==1 && streaming.DeferredIntraChunkSealNeeded.count(old)==1;
          else accepted=!old_resident && kept_exact &&
              physics_seed_sections(streaming)==std::vector<glm::ivec3>{kept_seed} &&
              streaming.DeferredShoreSealQueue==std::deque<glm::ivec3>{kept} &&
              streaming.DeferredShoreSealQueued.count(old)==0 && streaming.DeferredIntraChunkSealNeeded.count(old)==0;
          report["seed_seal_unload"].push_back({{"veto",veto},{"old_resident",old_resident},
              {"kept_exact",kept_exact},{"accepted",accepted}});
          all_retired=all_retired && accepted;
          if(!veto && accepted) {
            unloaded.BlockWorld.SetBlock({8,-40,8},9);
            streaming.ChunkScheduler->MarkDirty(old,-40,-40,false);
            const bool fresh=unloaded.BlockWorld.GetChunkManager().GetChunk(old_seed)->GetIncarnation()!=incarnation &&
                physics_seed_sections(streaming)==std::vector<glm::ivec3>{kept_seed,old_seed} &&
                streaming.DeferredShoreSealQueue==std::deque<glm::ivec3>{kept,old} &&
                streaming.DeferredShoreSealQueued.count(old)==1 && streaming.DeferredIntraChunkSealNeeded.count(old)==1;
            report["seed_seal_unload"].back()["fresh_reissue"]=fresh;
            all_retired=all_retired && fresh;
          }
        }
        require(all_retired,"unload veto preserves owners; successful unload retires only old column and permits fresh reissue");
      }
      RunTerrainProbePhase([&] {
        auto load_owner=std::make_unique<UWorld>(nullptr,nullptr);
        auto &load_world=*load_owner;
        load_world.SetSpawnPoint({8,-63,8});
        load_world.ProceduralTemplate.MinHeight=-64; load_world.ProceduralTemplate.MaxHeight=319;
        load_world.ProceduralTemplate.SeaLevel=63; load_world.ProceduralTemplate.AsyncChunkIo=true;
        load_world.ProceduralTemplate.AsyncRelight=false;
        load_world.BlockWorld.SetVerticalProfile({-64,319,63});
        load_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        load_world.BlockWorld.SetFluidDefinitions(definitions.get()); load_world.SetRenderSettings(settings);
        const glm::ivec3 column(0),lower(0,-4,0),edit(1,-63,1);
        const auto folder=root/"load-retry-exhaustion"; fs::create_directories(folder);
        load_world.SetWorldFolderPath(folder.string());
        UBlockWorld saved; saved.SetVerticalProfile({-64,319,63});
        saved.SetFluidDefinitions(definitions.get());
        UBinaryChunkSerializer serializer;
        for(int cy=-4;cy<=19;++cy) {
          const glm::ivec3 slice(0,cy,0);
          auto frame=std::make_unique<UChunk>(slice);
          if(cy==-4) {
            for(int x=0;x<CHUNK_SIZE;++x) for(int z=0;z<CHUNK_SIZE;++z)
              frame->SetBlockLocal({x,0,z},8);
            frame->SetBlockLocal({1,1,1},8);
          }
          if(cy==19) frame->SetBlockLocal({8,8,8},8);
          const auto decoded=serializer.Deserialize(serializer.Serialize(slice,*frame,*load_world.BlockRegistry).bytes,
                                                    slice,*load_world.BlockRegistry);
          require(ApplyTerrainSliceLoad(saved,slice,&decoded,nullptr,{column,1},1,false),
                  "retry fixture has24 real decoded terrain frames including AIR");
        }
        auto &persistence=*load_world.Persistence;
        require(persistence.GetChunkStorage().SaveTerrainColumn(column,saved,folder.string(),
                    *load_world.BlockRegistry,319,-64),"retry fixture persisted by actual storage");
        auto registry_owner=std::move(load_world.BlockRegistry);
        persistence.RequestAsyncTerrainColumnLoad(load_world,column,96001);
        const bool dependency_rejected=persistence.PendingAsyncColumnLoadSlices.empty() &&
            load_world.BlockWorld.CountNonAir()==0;
        load_world.BlockRegistry=std::move(registry_owner);
        persistence.RequestAsyncTerrainColumnLoad(load_world,{4,7,0},96002);
        const bool miss_rejected=persistence.PendingAsyncColumnLoadSlices.empty() &&
            load_world.BlockWorld.CountNonAir()==0;
        persistence.GetChunkStorage().MarkColumnSavePending(column);
        persistence.RequestAsyncTerrainColumnLoad(load_world,column,96003);
        const bool save_rejected=persistence.PendingAsyncColumnLoadSlices.empty() &&
            persistence.GetChunkStorage().IsColumnSavePending(column);
        persistence.GetChunkStorage().ClearColumnSavePending(column);
        report["disk_load_admission"]={{"dependency_rejected",dependency_rejected},
            {"disk_miss_rejected",miss_rejected},{"pending_save_rejected",save_rejected}};
        require(dependency_rejected && miss_rejected && save_rejected,
                "load refusal leaves no ghost owner or terrain before dependency/save release");
        persistence.ReadFailureProbe=DiskReadFailureProbe(glm::ivec2(0,0));
        persistence.ReadFailureProbe.ObserveFocus({16,0,0});
        persistence.RequestAsyncTerrainColumnLoad(load_world,{0,7,0},96101);
        require(persistence.IsTerrainColumnDiskLoadPending(column),"retry request admitted");
        const auto initial_owner=persistence.PendingAsyncColumnLoadSlices.at(column).cancellation;
        const auto initial_remaining=persistence.PendingAsyncColumnLoadSlices.at(column).remaining_results;
        const auto initial_token=load_world.Streaming->GetChunkGenTokens().Current(column).sequence;
        persistence.RequestAsyncTerrainColumnLoad(load_world,{0,-99,0},96999);
        const auto &unchanged=persistence.PendingAsyncColumnLoadSlices.at(column);
        const bool duplicate_preserved=unchanged.cancellation==initial_owner && unchanged.demand_id==96101 &&
            unchanged.remaining_results==initial_remaining && persistence.PendingAsyncColumnLoadSlices.size()==1 &&
            load_world.Streaming->GetChunkGenTokens().Current(column).sequence==initial_token;
        report["disk_load_admission"]["normalized_duplicate_preserved"]=duplicate_preserved;
        require(duplicate_preserved,"duplicate normalized request preserves exact accepted owner and token");
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        bool edited=false; uint64_t incarnation=0; int max_retry=0;
        std::unordered_set<uint64_t> demands;
        while(persistence.IsTerrainColumnDiskLoadPending(column)) {
          const auto &pending=persistence.PendingAsyncColumnLoadSlices.at(column);
          max_retry=std::max(max_retry,pending.retry_generation); demands.insert(pending.demand_id);
          persistence.TickAsyncChunkIo(load_world,1,0);
          if(!edited && load_world.BlockWorld.GetChunkManager().HasDecodedTerrainSlice(lower)) {
            load_world.BlockWorld.SetBlock(edit,BLOCK_AIR);
            load_world.ModifiedChunks.insert(lower);
            incarnation=load_world.BlockWorld.GetChunkManager().GetChunk(lower)->GetIncarnation(); edited=true;
            const auto owner=persistence.PendingAsyncColumnLoadSlices.at(column).cancellation;
            const auto demand=persistence.PendingAsyncColumnLoadSlices.at(column).demand_id;
            const auto remaining=persistence.PendingAsyncColumnLoadSlices.at(column).remaining_results;
            persistence.RequestAsyncTerrainColumnLoad(load_world,column,97000);
            const auto &after=persistence.PendingAsyncColumnLoadSlices.at(column);
            const bool partial_preserved=after.cancellation==owner && after.demand_id==demand &&
                after.remaining_results==remaining && load_world.BlockWorld.GetBlock(edit)==BLOCK_AIR;
            report["disk_load_admission"]["partial_duplicate_preserved"]=partial_preserved;
            require(partial_preserved,"partial-load duplicate cannot reset owner, slice count or local edit");
          }
          require(std::chrono::steady_clock::now()<deadline,"actual failed disk batch terminates in10s");
          std::this_thread::yield();
        }
        const auto retained=[&] {
          return edited && load_world.BlockWorld.GetBlock(edit)==BLOCK_AIR &&
              load_world.BlockWorld.GetChunkManager().GetChunk(lower)->GetIncarnation()==incarnation &&
              load_world.ModifiedChunks.count(lower)==1;
        };
        const bool exhausted=max_retry==4 && demands.size()==5 && retained() &&
            load_world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(column) &&
            persistence.FailedColumnRetryAfter.count(column)==1;
        persistence.RequestAsyncTerrainColumnLoad(load_world,column,96102);
        const bool cooldown=!persistence.IsTerrainColumnDiskLoadPending(column);
        require(exhausted && cooldown,"retry exhaustion preserves edit/unresolved owner and throttles reissue");
        // Explicit clock adapter: prove expired-gate recovery without sleeping.
        persistence.FailedColumnRetryAfter[column]=std::chrono::steady_clock::now();
        persistence.RequestAsyncTerrainColumnLoad(load_world,column,96103);
        require(persistence.IsTerrainColumnDiskLoadPending(column),"expired cooldown permits new current load");
        const auto recovered_by=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(persistence.IsTerrainColumnDiskLoadPending(column)) {
          persistence.TickAsyncChunkIo(load_world,1,0);
          require(std::chrono::steady_clock::now()<recovered_by,"current disk reissue completes in10s");
          std::this_thread::yield();
        }
        int decoded_count=0;
        for(int cy=-4;cy<=19;++cy) decoded_count+=load_world.BlockWorld.GetChunkManager().HasDecodedTerrainSlice({0,cy,0});
        const bool recovered=decoded_count==24 && retained() &&
            !load_world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(column) &&
            persistence.FailedColumnRetryAfter.count(column)==0 &&
            load_world.BlockWorld.GetBlock({8,19*CHUNK_SIZE+8,8})==8;
        report["disk_load_retry_exhaustion"]={{"max_retry",max_retry},{"failed_demands",demands.size()},
            {"exhausted_retained",exhausted},{"cooldown_rejected",cooldown},
            {"decoded_sections",decoded_count},{"current_recovered",recovered}};
        report["disk_load_admission"]["current_completion_after_release"]=recovered;
        require(recovered,"actual current disk load fully recovers without replaying local deletion");
        for(int phase=0;phase<4;++phase) {
          auto cancel_owner=std::make_unique<UWorld>(nullptr,nullptr);
          auto &cancel_world=*cancel_owner;
          cancel_world.SetSpawnPoint({8,-63,8});
          cancel_world.ProceduralTemplate.MinHeight=-64; cancel_world.ProceduralTemplate.MaxHeight=319;
          cancel_world.ProceduralTemplate.SeaLevel=63; cancel_world.ProceduralTemplate.AsyncChunkIo=true;
          cancel_world.ProceduralTemplate.AsyncRelight=false;
          cancel_world.BlockWorld.SetVerticalProfile({-64,319,63});
          cancel_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
          cancel_world.BlockWorld.SetFluidDefinitions(definitions.get()); cancel_world.SetRenderSettings(settings);
          cancel_world.SetWorldFolderPath(folder.string());
          const auto base=serializer.Deserialize(serializer.Serialize(lower,*saved.GetChunkManager().GetChunk(lower),
                    *cancel_world.BlockRegistry).bytes,lower,*cancel_world.BlockRegistry);
          require(ApplyTerrainSliceLoad(cancel_world.BlockWorld,lower,&base,nullptr,{column,0},0,false),
                  "cancel fixture starts with owned complete lower base");
          auto &pending=*cancel_world.Persistence; pending.EnsureChunkIoInitialized();
          auto &io=*pending.AsyncChunkIo;
          struct PoolGate {
            std::shared_ptr<std::atomic<int>> entered=std::make_shared<std::atomic<int>>(0);
            std::shared_ptr<std::atomic<bool>> timedOut=std::make_shared<std::atomic<bool>>(false);
            std::promise<void> release;
            std::shared_future<void> resume=release.get_future().share();
            bool released=false;
            void Release() { if(!released) { released=true; release.set_value(); } }
            ~PoolGate() { Release(); }
          };
          std::unique_ptr<PoolGate> pool_gate;
          const auto block_pool=[&] {
            pool_gate=std::make_unique<PoolGate>();
            const auto workers=io.GetLoadWorkerCount();
            for(size_t n=0;n<workers;++n) {
              auto entered=pool_gate->entered; auto resume=pool_gate->resume; auto timed_out=pool_gate->timedOut;
              io.LoadPool.Enqueue([entered,resume,timed_out] {
                ++*entered;
                if(resume.wait_for(std::chrono::seconds(5))!=std::future_status::ready) timed_out->store(true);
              });
            }
            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while(size_t(pool_gate->entered->load())!=workers && std::chrono::steady_clock::now()<until)
              std::this_thread::yield();
            require(size_t(pool_gate->entered->load())==workers,"actual load pool workers held before queued requests");
          };
          const uint64_t old_demand=98000+phase*2,new_demand=old_demand+1;
          std::shared_ptr<AsyncLoadReadProbeGate> read_gate;
          if(phase==0) block_pool();
          if(phase==1) {
            read_gate=std::make_shared<AsyncLoadReadProbeGate>(); read_gate->demandId=old_demand;
            io.LoadReadProbeGate=read_gate;
          }
          pending.RequestAsyncTerrainColumnLoad(cancel_world,column,old_demand);
          const auto old_owner=pending.PendingAsyncColumnLoadSlices.at(column).cancellation;
          if(phase==0) require(io.GetLoadPendingJobCount()==24,"old disk work is actually pool queued");
          if(phase==1) {
            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while(!read_gate->entered.load() && std::chrono::steady_clock::now()<until) std::this_thread::yield();
            require(read_gate->entered.load() && !read_gate->timedOut.load(),"actual old read/decode held running");
          }
          if(phase>=2) {
            require(io.WaitIdleFor(std::chrono::seconds(5)) && io.GetLoadResultQueueDepth()==24,
                    "actual old disk completion cohort ready");
            if(phase==3) {
              for(int n=0;n<24 && !cancel_world.BlockWorld.GetChunkManager().HasLoadedAirSlice({0,-3,0});++n)
                pending.TickAsyncChunkIo(cancel_world,1,0);
              require(cancel_world.BlockWorld.GetChunkManager().HasLoadedAirSlice({0,-3,0}) &&
                  pending.IsTerrainColumnDiskLoadPending(column),"actual old cohort partially installed AIR");
            }
          }
          auto late=phase>=2?io.DrainLoads():std::vector<AsyncChunkLoadResult>{};
          const auto late_count=late.size();
          pending.CancelAsyncTerrainColumnLoad(cancel_world,column);
          require(old_owner->load() && !pending.IsTerrainColumnDiskLoadPending(column),"cancel retires exact disk owner");
          cancel_world.BlockWorld.SetBlock(edit,BLOCK_AIR); cancel_world.ModifiedChunks.insert(lower);
          const auto edited_incarnation=cancel_world.BlockWorld.GetChunkManager().GetChunk(lower)->GetIncarnation();
          io.LoadReadProbeGate.reset();
          if(phase>=2) block_pool();
          pending.RequestAsyncTerrainColumnLoad(cancel_world,column,new_demand);
          const auto new_owner=pending.PendingAsyncColumnLoadSlices.at(column).cancellation;
          require(new_owner!=old_owner,"current disk request owns independent cancellation identity");
          if(phase>=2) {
            io.RequeueLoads(std::move(late)); // delayed actual old payloads, no fabricated buffer
            for(size_t n=0;n<late_count;++n) pending.TickAsyncChunkIo(cancel_world,1,0);
            const auto &current=pending.PendingAsyncColumnLoadSlices.at(column);
            require(current.cancellation==new_owner && current.demand_id==new_demand && current.remaining_results==24 &&
                cancel_world.BlockWorld.GetBlock(edit)==BLOCK_AIR,
                "late old disk payload cannot consume or erase newer pending owner/edit");
          }
          if(pool_gate) pool_gate->Release();
          if(read_gate) read_gate->released.store(true);
          require(io.WaitIdleFor(std::chrono::seconds(5)) && (!read_gate || !read_gate->timedOut.load()) &&
                  (!pool_gate || !pool_gate->timedOut->load()),
                  "actual cancelled/current disk workers finish after barriers release");
          const auto current_by=std::chrono::steady_clock::now()+std::chrono::seconds(10);
          while(pending.IsTerrainColumnDiskLoadPending(column)) {
            pending.TickAsyncChunkIo(cancel_world,1,0);
            require(std::chrono::steady_clock::now()<current_by,"current disk successor completes after cancellation");
            std::this_thread::yield();
          }
          int decoded_sections=0;
          for(int cy=-4;cy<=19;++cy) decoded_sections+=cancel_world.BlockWorld.GetChunkManager().HasDecodedTerrainSlice({0,cy,0});
          const bool successor=decoded_sections==24 && cancel_world.BlockWorld.GetBlock(edit)==BLOCK_AIR &&
              cancel_world.BlockWorld.GetChunkManager().GetChunk(lower)->GetIncarnation()==edited_incarnation &&
              cancel_world.ModifiedChunks.count(lower)==1 &&
              cancel_world.BlockWorld.GetBlock({8,19*CHUNK_SIZE+8,8})==8 &&
              !cancel_world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(column);
          report["disk_load_cancel_stale"].push_back({{"phase",phase},{"late_results",late_count},
              {"old_cancelled",old_owner->load()},{"new_owner_distinct",new_owner!=old_owner},
              {"decoded_sections",decoded_sections},{"current_successor",successor}});
          require(successor,"actual current load completes and retains local deletion after old cancellation");
        }
        // Real peer files let radius cancellation preserve an independently
        // admitted boundary demand; no fabricated pending map entry.
        const glm::ivec3 peer(1,0,0),owned_air(0,-3,0),prior_air(0,-2,0),materialized(1,-47,1);
        auto peer_saved=std::make_unique<UBlockWorld>(); peer_saved->SetVerticalProfile({-64,319,63});
        for(int cy=-4;cy<=19;++cy) {
          const glm::ivec3 slice(1,cy,0); auto frame=std::make_unique<UChunk>(slice);
          if(cy==-4) for(int x=0;x<CHUNK_SIZE;++x) for(int z=0;z<CHUNK_SIZE;++z) frame->SetBlockLocal({x,0,z},8);
          if(cy==19) frame->SetBlockLocal({8,8,8},8);
          const auto decoded=serializer.Deserialize(serializer.Serialize(slice,*frame,*load_world.BlockRegistry).bytes,
                                                    slice,*load_world.BlockRegistry);
          require(ApplyTerrainSliceLoad(*peer_saved,slice,&decoded,nullptr,{peer,0},0,false),"peer disk fixture decoded");
        }
        require(persistence.GetChunkStorage().SaveTerrainColumn(peer,*peer_saved,folder.string(),
                    *load_world.BlockRegistry,319,-64),"peer disk fixture saved");
        for(int operation=0;operation<3;++operation) for(const bool materialize : {false,true}) {
          auto reset_owner=std::make_unique<UWorld>(nullptr,nullptr); auto &reset=*reset_owner;
          reset.SetSpawnPoint({8,-47,8});
          reset.ProceduralTemplate.MinHeight=-64; reset.ProceduralTemplate.MaxHeight=319;
          reset.ProceduralTemplate.SeaLevel=63; reset.ProceduralTemplate.AsyncChunkIo=true;
          reset.ProceduralTemplate.AsyncRelight=false; reset.BlockWorld.SetVerticalProfile({-64,319,63});
          reset.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
          reset.BlockWorld.SetFluidDefinitions(definitions.get()); reset.SetRenderSettings(settings);
          reset.SetWorldFolderPath(folder.string());
          auto prior_frame=std::make_unique<UChunk>(prior_air);
          const auto prior=serializer.Deserialize(serializer.Serialize(prior_air,*prior_frame,*reset.BlockRegistry).bytes,
                                                  prior_air,*reset.BlockRegistry);
          require(ApplyTerrainSliceLoad(reset.BlockWorld,prior_air,&prior,nullptr,{column,0},0,false),
                  "preexisting AIR owner installed independently of cancelled demand");
          const auto prior_incarnation=reset.BlockWorld.GetChunkManager().GetSectionLightField(prior_air)->GetIncarnation();
          auto &pending=*reset.Persistence;
          const uint64_t old_id=99000+operation*4+(materialize?2:0),new_id=old_id+1;
          pending.RequestAsyncTerrainColumnLoad(reset,column,old_id);
          pending.RequestAsyncTerrainColumnLoad(reset,peer,old_id+100);
          auto &io=*pending.AsyncChunkIo;
          const auto old_owner=pending.PendingAsyncColumnLoadSlices.at(column).cancellation;
          const auto peer_owner=pending.PendingAsyncColumnLoadSlices.at(peer).cancellation;
          require(io.WaitIdleFor(std::chrono::seconds(5)) && io.GetLoadResultQueueDepth()==48,
                  "two real disk cohorts completed before exact partial AIR install");
          auto all=io.DrainLoads(); std::vector<AsyncChunkLoadResult> late,peer_results,one;
          for(auto &result:all) {
            if(result.coord==owned_air) one.push_back(std::move(result));
            else if(result.coord.x==0) late.push_back(std::move(result));
            else peer_results.push_back(std::move(result));
          }
          require(one.size()==1 && late.size()==23 && peer_results.size()==24,"actual payload cohorts partitioned");
          io.RequeueLoads(std::move(one)); pending.TickAsyncChunkIo(reset,1,0);
          require(reset.BlockWorld.GetChunkManager().HasLoadedAirSlice(owned_air) &&
              !reset.BlockWorld.GetChunkManager().HasResidentGeometryColumn(column),"only demand-owned AIR partially installed");
          const auto old_air_incarnation=reset.BlockWorld.GetChunkManager().GetSectionLightField(owned_air)->GetIncarnation();
          if(materialize) { reset.BlockWorld.SetBlock(materialized,8); reset.ModifiedChunks.insert(owned_air); }
          const auto peer_token=reset.Streaming->GetChunkGenTokens().Current(peer).sequence;
          if(operation==0) require(pending.CancelAsyncTerrainColumnLoadsOutsideRadius(reset,{1,400,0},0)==1,
                                  "outside radius cancels only abandoned target");
          if(operation==1) (void)pending.AbortAsyncChunkIoFor(reset,std::chrono::milliseconds(0));
          if(operation==2) require(reset.TryAbandonTerrainForWorldReplace(), "retire idle generation before disk reset");
          const auto prior_field=reset.BlockWorld.GetChunkManager().GetSectionLightField(prior_air);
          const bool old_retired=operation==2?
              reset.BlockWorld.CountNonAir()==0 && !prior_field &&
                  !reset.BlockWorld.GetChunkManager().HasLoadedAirSlice(owned_air):
              prior_field && prior_field->GetIncarnation()==prior_incarnation &&
                  (materialize?reset.BlockWorld.GetBlock(materialized)==8:
                      !reset.BlockWorld.GetChunkManager().HasLoadedAirSlice(owned_air) &&
                      !reset.BlockWorld.GetChunkManager().GetSectionLightField(owned_air));
          const bool peer_preserved=operation!=0 ||
              pending.PendingAsyncColumnLoadSlices.at(peer).cancellation==peer_owner && !peer_owner->load() &&
              pending.PendingAsyncColumnLoadSlices.at(peer).remaining_results==24 &&
              reset.Streaming->GetChunkGenTokens().Current(peer).sequence==peer_token;
          require(old_owner->load() && !pending.IsTerrainColumnDiskLoadPending(column) && old_retired && peer_preserved,
                  "retirement removes only exact old AIR; preexisting/materialized/retained owners survive");
          auto current_gate=std::make_shared<AsyncLoadReadProbeGate>(); current_gate->demandId=new_id;
          io.LoadReadProbeGate=current_gate;
          pending.RequestAsyncTerrainColumnLoad(reset,column,new_id);
          const auto current_owner=pending.PendingAsyncColumnLoadSlices.at(column).cancellation;
          const auto entered_by=std::chrono::steady_clock::now()+std::chrono::seconds(5);
          while(!current_gate->entered.load() && std::chrono::steady_clock::now()<entered_by) std::this_thread::yield();
          require(current_gate->entered.load() && !current_gate->timedOut.load(),"current actual disk worker held after retirement");
          io.RequeueLoads(std::move(late));
          for(int n=0;n<23;++n) pending.TickAsyncChunkIo(reset,1,0);
          const auto &current=pending.PendingAsyncColumnLoadSlices.at(column);
          require(current.cancellation==current_owner && current.demand_id==new_id && current.remaining_results==24,
                  "late retired AIR/geometry results cannot consume new load owner");
          current_gate->released.store(true); io.LoadReadProbeGate.reset();
          require(io.WaitIdleFor(std::chrono::seconds(5)) && !current_gate->timedOut.load(),"current worker gate released without timeout");
          io.RequeueLoads(std::move(peer_results));
          const auto completed_by=std::chrono::steady_clock::now()+std::chrono::seconds(10);
          while(!pending.PendingAsyncColumnLoadSlices.empty() || io.GetLoadResultQueueDepth()>0) {
            pending.TickAsyncChunkIo(reset,1,0);
            require(std::chrono::steady_clock::now()<completed_by,"radius/abort/replacement current recovery bound");
            std::this_thread::yield();
          }
          int current_decoded=0,peer_decoded=0;
          for(int cy=-4;cy<=19;++cy) {
            current_decoded+=reset.BlockWorld.GetChunkManager().HasDecodedTerrainSlice({0,cy,0});
            peer_decoded+=reset.BlockWorld.GetChunkManager().HasDecodedTerrainSlice({1,cy,0});
          }
          const auto new_air=reset.BlockWorld.GetChunkManager().GetSectionLightField(owned_air);
          const bool successor=current_decoded==24 &&
              reset.BlockWorld.GetBlock({8,19*CHUNK_SIZE+8,8})==8 &&
              !reset.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(column) &&
              (operation==0?peer_decoded==24:peer_decoded==0) &&
              (materialize && operation!=2?reset.BlockWorld.GetBlock(materialized)==8:
                  new_air && new_air->GetIncarnation()!=old_air_incarnation);
          report["disk_load_outside_reset"].push_back({{"operation",operation},{"materialized",materialize},
              {"exact_retirement",old_retired},{"peer_preserved",peer_preserved},
              {"current_decoded",current_decoded},{"peer_decoded",peer_decoded},{"current_successor",successor}});
          require(successor,"actual current load recovers after exact AIR retirement/radius/abort/world replacement");
        }
        // Save admission shares this actual complete, locally edited terrain.
        auto save_registry=std::move(load_world.BlockRegistry);
        const bool dependency_refused=!persistence.RequestAsyncTerrainColumnSave(load_world,column) &&
            persistence.PendingAsyncColumnSaveSlices.empty() && load_world.ModifiedChunks.count(lower)==1;
        load_world.BlockRegistry=std::move(save_registry);
        auto &save_storage=persistence.GetChunkStorage();
        save_storage.MarkColumnSavePending(column);
        const bool save_pending_refused=!persistence.RequestAsyncTerrainColumnSave(load_world,column) &&
            persistence.PendingAsyncColumnSaveSlices.empty() && save_storage.IsColumnSavePending(column) &&
            load_world.ModifiedChunks.count(lower)==1;
        save_storage.ClearColumnSavePending(column);
        auto incomplete=std::make_unique<UWorld>(nullptr,nullptr);
        incomplete->ProceduralTemplate.MinHeight=-64; incomplete->ProceduralTemplate.MaxHeight=319;
        incomplete->BlockWorld.SetVerticalProfile({-64,319,63});
        incomplete->BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        incomplete->BlockWorld.SetBlock({1,-64,1},8); incomplete->ModifiedChunks.insert(lower);
        incomplete->SetWorldFolderPath((root/"save-admission-incomplete").string());
        incomplete->Persistence->EnsureChunkIoInitialized();
        const bool incomplete_refused=!incomplete->Persistence->RequestAsyncTerrainColumnSave(*incomplete,column) &&
            incomplete->Persistence->PendingAsyncColumnSaveSlices.empty() && incomplete->ModifiedChunks.count(lower)==1 &&
            !incomplete->Persistence->GetChunkStorage().IsColumnSavePending(column);
        const glm::ivec3 latest(3,-63,1);
        load_world.BlockWorld.SetBlock(latest,8); load_world.ModifiedChunks.insert(lower);
        load_world.BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(column);
        const bool unresolved_refused=!persistence.RequestAsyncTerrainColumnSave(load_world,column) &&
            persistence.PendingAsyncColumnSaveSlices.empty() && load_world.ModifiedChunks.count(lower)==1;
        persistence.RequestAsyncTerrainColumnLoad(load_world,column,100101);
        const auto resolved_by=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(persistence.IsTerrainColumnDiskLoadPending(column)) {
          persistence.TickAsyncChunkIo(load_world,1,0);
          require(std::chrono::steady_clock::now()<resolved_by,"save admission read-fault recovery bound");
          std::this_thread::yield();
        }
        const bool resolved=!load_world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(column) &&
            load_world.BlockWorld.GetBlock(latest)==8 && load_world.BlockWorld.GetBlock(edit)==BLOCK_AIR;
        auto save_gate=std::make_shared<AsyncSaveWriteProbeGate>();
        struct ReleaseSaveAdmissionGate {
          std::shared_ptr<AsyncSaveWriteProbeGate> gate;
          ~ReleaseSaveAdmissionGate() { gate->released.store(true); }
        } save_release{save_gate};
        persistence.AsyncChunkIo->SaveWriteProbeGate=save_gate;
        const bool enqueue_not_acknowledged=!persistence.TrySaveTerrainColumnForUnload(load_world,column) &&
            save_storage.IsColumnSavePending(column) && load_world.ModifiedChunks.count(lower)==1;
        const auto save_entered_by=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        while(!save_gate->entered.load() && std::chrono::steady_clock::now()<save_entered_by) std::this_thread::yield();
        require(save_gate->entered.load(),"actual save writer held before duplicate admission");
        const auto batch=persistence.PendingAsyncColumnSaveSlices.at(column).BatchId();
        const bool save_duplicate_preserved=!persistence.RequestAsyncTerrainColumnSave(load_world,column) &&
            persistence.PendingAsyncColumnSaveSlices.at(column).BatchId()==batch &&
            save_storage.IsColumnSavePending(column) && load_world.ModifiedChunks.count(lower)==1;
        save_gate->released.store(true); persistence.AsyncChunkIo->SaveWriteProbeGate.reset();
        const auto saved_by=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(save_storage.IsColumnSavePending(column)) {
          persistence.TickAsyncChunkIo(load_world,32,6.0);
          require(std::chrono::steady_clock::now()<saved_by,"actual save admission ACK completes");
          std::this_thread::yield();
        }
        const bool acknowledged=persistence.TrySaveTerrainColumnForUnload(load_world,column) && load_world.ModifiedChunks.empty();
        auto cold=std::make_unique<UBlockWorld>(); cold->SetVerticalProfile({-64,319,63});
        const bool cold_latest=save_storage.LoadTerrainColumn(column,*cold,folder.string(),*load_world.BlockRegistry,319,-64)>0 &&
            cold->GetBlock(latest)==8 && cold->GetBlock(edit)==BLOCK_AIR;
        report["disk_save_admission"]={{"dependency_refused",dependency_refused},{"save_pending_refused",save_pending_refused},
            {"incomplete_refused",incomplete_refused},{"unresolved_refused",unresolved_refused},{"resolved_current",resolved},
            {"enqueue_not_acknowledged",enqueue_not_acknowledged},{"duplicate_preserved",save_duplicate_preserved},
            {"acknowledged",acknowledged},{"cold_latest",cold_latest}};
        require(dependency_refused && save_pending_refused && incomplete_refused && unresolved_refused && resolved &&
            enqueue_not_acknowledged && save_duplicate_preserved && acknowledged && cold_latest,
            "save admission preserves dirty owner through refusal/duplicate until real ACK and cold latest data");
      });
      }
      if(!flow_only) RunTerrainProbePhase([&] {
        struct FaceDeadlineRestore {
          UFrameDeadline deadline=UFrameDeadline::Get();
          ~FaceDeadlineRestore() { UFrameDeadline::Get()=deadline; }
        } restore;
        auto face_owner=std::make_unique<UWorld>(nullptr,nullptr); auto &face_world=*face_owner;
        face_world.SetSpawnPoint({8,-40,8});
        face_world.ProceduralTemplate.MinHeight=-48; face_world.ProceduralTemplate.MaxHeight=-33;
        face_world.BlockWorld.SetVerticalProfile({-48,-33,-40});
        face_world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        face_world.BlockWorld.SetFluidDefinitions(definitions.get());
        face_world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        face_world.SetRenderSettings(settings);
        auto &face_mesh=*face_world.MeshService; auto &face_cache=face_mesh.GetCache();
        auto &demand=face_world.GetRenderDemandStore();
        auto &repair=face_world.Streaming->GetEmergeCoordinator();
        const glm::ivec3 target(0,-3,0),peer(1,-3,0); const uint8_t bit=2;
        face_world.BlockWorld.SetBlock({8,-40,8},8);
        UFrameDeadline::Get().BeginFrame(5000);
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,target);
        require(face_mesh.HasDrawableGreedyMesh(target),"face repair starts with actual target mesh");
        repair.ResetFaceDebtEpoch(face_world);
        demand.NoteFaceDebt(target,bit,0);
        repair.EnqueueFaceDebtRepair(target); repair.EnqueueFaceDebtRepair(target);
        repair.DrainFaceDebtRepairs(face_world,0);
        const bool deduped=repair.PendingFaceDebtRepairs_.size()==1 && repair.PendingFaceDebtRepairSet_.size()==1;
        repair.DrainFaceDebtRepairs(face_world,1);
        const bool deferred=repair.PendingFaceDebtRepairs_.size()==1 && demand.Find(target) &&
            (demand.Find(target)->face_debt_mask&bit)!=0;
        face_world.BlockWorld.SetBlock({CHUNK_SIZE+8,-40,8},8);
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,peer);
        const auto *peer_base=demand.Find(peer);
        require(peer_base && peer_base->published_geom_rev>0,"peer owns actual geometry before coverage request");
        demand.NoteDemand(peer,peer_base->published_geom_rev,peer_base->published_light_rev,1,0,
                          peer_base->world_epoch,peer_base->incarnation);
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,peer);
        const auto *peer_record=demand.Find(peer);
        require(peer_record && peer_record->published_coverage_gen>0 && face_mesh.HasMeshSatisfyingColumnReady(peer),
                "face repair peer has actual current coverage publication");
        const auto drive=[&]() {
          const auto before=face_cache.GetPublishCount(target);
          repair.DrainFaceDebtRepairs(face_world,1);
          const bool transferred=face_cache.HasPendingMeshDependencyInvalidation(target);
          Json transition={{"before_publications",before},{"dependency_transferred",transferred},
              {"repair_pending",repair.PendingFaceDebtRepairs_.size()},
              {"target_mask",demand.Find(target)?demand.Find(target)->face_debt_mask:255},
              {"peer_coverage",demand.Find(peer)?demand.Find(peer)->published_coverage_gen:0}};
          std::ofstream(root/"face-repair-transitions.json") << transition.dump(2) << '\n';
          for(int frame=0;frame<8;++frame) {
            UFrameDeadline::Get().BeginFrame(5000);
            const auto stats=face_mesh.RebuildDirtyChunksWithStats(face_world.BlockWorld,*face_world.BlockRegistry,8,8);
            require(face_cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                  "face repair worker completes within the probe deadline");
          face_mesh.DrainAsyncMeshResults(face_world.BlockWorld,*face_world.BlockRegistry,8);
            transition["frames"].push_back({{"scheduled",stats.Scheduled},{"sync",stats.SyncRebuilt},
                {"completed",stats.Completed},{"publications",face_cache.GetPublishCount(target)},
                {"inputs_current",face_cache.IsPublishedMeshCurrentForInputs(target,face_world.BlockWorld)},
                {"dirty",face_mesh.IsChunkMeshDirty(target)},{"inflight",face_mesh.HasInflightMeshBuild(target)},
                {"dependency",face_cache.HasPendingMeshDependencyInvalidation(target)}});
            std::ofstream(root/"face-repair-transitions.json") << transition.dump(2) << '\n';
            if(face_cache.GetPublishCount(target)>before &&
                face_cache.IsPublishedMeshCurrentForInputs(target,face_world.BlockWorld)) break;
          }
          const bool current=face_cache.GetPublishCount(target)>before &&
              face_cache.IsPublishedMeshCurrentForInputs(target,face_world.BlockWorld) && demand.Find(target) &&
              demand.Find(target)->face_debt_mask==0 && !face_cache.HasPendingMeshDependencyInvalidation(target) &&
              repair.PendingFaceDebtRepairs_.empty() && repair.PendingFaceDebtRepairSet_.empty();
          transition["current_successor"]=current;
          report["face_repair_transitions"].push_back(std::move(transition));
          return transferred && current;
        };
        const bool first=drive();
        report["face_repair_queue"]={{"deduped",deduped},{"missing_peer_retained",deferred},{"current_successor",first}};
        require(deduped && deferred && first,"face repair retains missing peer and publishes actual current successor");
        const auto old_incarnation=face_world.BlockWorld.GetChunkManager().GetChunk(target)->GetIncarnation();
        demand.NoteFaceDebt(target,bit,peer_record->published_coverage_gen);
        repair.EnqueueFaceDebtRepair(target);
        face_mesh.RemoveColumn({0,0,0},-3,-3);
        face_world.BlockWorld.GetChunkManager().RemoveChunk(target);
        repair.DrainFaceDebtRepairs(face_world,1);
        const bool retired=repair.PendingFaceDebtRepairs_.empty() && repair.PendingFaceDebtRepairSet_.empty();
        face_world.BlockWorld.SetBlock({8,-40,8},8);
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,target);
        const bool fresh=face_world.BlockWorld.GetChunkManager().GetChunk(target)->GetIncarnation()!=old_incarnation;
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,peer);
        demand.NoteFaceDebt(target,bit,demand.Find(peer)->published_coverage_gen);
        repair.EnqueueFaceDebtRepair(target); repair.EnqueueFaceDebtRepair(target);
        const bool reissued=drive();
        report["face_repair_retirement"]={{"removed_owner_retired",retired},{"fresh_incarnation",fresh},
            {"current_reissue",reissued}};
        require(retired && fresh && reissued,"removed face repair owner retires and new incarnation completes");
        const auto replaced_incarnation=face_world.BlockWorld.GetChunkManager().GetChunk(target)->GetIncarnation();
        const auto replaced_epoch=face_cache.GetCaptureStore().WorldEpoch();
        const glm::ivec3 old_only{3,-3,0};
        face_world.BlockWorld.SetBlock({3*CHUNK_SIZE+8,-40,8},8);
        demand.NoteFaceDebt(target,bit,0); demand.NoteFaceDebt(old_only,bit,0);
        repair.EnqueueFaceDebtRepair(target); repair.EnqueueFaceDebtRepair(old_only);
        require(repair.PendingFaceDebtRepairs_.size()==2,"replacement starts with two actual queued repair owners");
        require(face_world.TryAbandonTerrainForWorldReplace(), "retire idle face-repair world");
        // Exact production epoch ingress used at the start of TickMeshEmerge;
        // isolate it from unrelated focus scheduling and admission policies.
        repair.ResetFaceDebtEpoch(face_world);
        const bool epoch_changed=face_cache.GetCaptureStore().WorldEpoch()!=replaced_epoch;
        const bool old_retired=repair.PendingFaceDebtRepairs_.empty() && repair.PendingFaceDebtRepairSet_.empty() &&
            !demand.Find(target) && !demand.Find(old_only) &&
            !face_world.BlockWorld.GetChunkManager().HasChunk(old_only);
        face_world.BlockWorld.SetBlock({8,-40,8},8);
        face_world.BlockWorld.SetBlock({CHUNK_SIZE+8,-40,8},8);
        const bool replacement_fresh=face_world.BlockWorld.GetChunkManager().GetChunk(target)->GetIncarnation()!=replaced_incarnation;
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,target);
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,peer);
        const auto *replacement_peer=demand.Find(peer);
        require(replacement_peer && replacement_peer->published_geom_rev>0,"replacement peer actually publishes");
        demand.NoteDemand(peer,replacement_peer->published_geom_rev,replacement_peer->published_light_rev,
            1,0,replacement_peer->world_epoch,replacement_peer->incarnation);
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,peer);
        require(demand.Find(peer)->published_coverage_gen>0,"replacement peer has actual coverage");
        demand.NoteFaceDebt(target,bit,0); repair.EnqueueFaceDebtRepair(target);
        const bool replacement_current=drive();
        report["face_repair_world_replacement"]={{"epoch_changed",epoch_changed},{"old_owners_retired",old_retired},
            {"fresh_incarnation",replacement_fresh},{"current_successor",replacement_current}};
        require(epoch_changed && old_retired && replacement_fresh && replacement_current,
            "actual world replacement retires old face owners and current replacement publishes");
        repair.SoftDeferPolicy.world=&face_world;
        repair.InstallSoftDeferCallbacks(face_mesh);
        face_mesh.RemoveColumn({1,0,0},-3,-3);
        face_world.BlockWorld.GetChunkManager().RemoveChunk(peer);
        face_world.BlockWorld.SetKnownOpenSkyAbsentQuery([peer](glm::ivec3 c){return c!=peer;});
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,target);
        const bool overlay_published=face_cache.HasActiveBoundaryOverlayFace(target,1) &&
            demand.Find(target) && (demand.Find(target)->overlay_face_debt_mask & bit)!=0;
        require(overlay_published,"actual missing peer capture publishes target boundary overlay");
        repair.EnqueueFaceDebtRepair(target);
        repair.DrainFaceDebtRepairs(face_world,1);
        const bool overlay_waits=repair.PendingFaceDebtRepairSet_.count(target)!=0 &&
            (demand.Find(target)->overlay_face_debt_mask & bit)!=0;
        face_world.BlockWorld.SetBlock({CHUNK_SIZE+8,-40,8},8);
        face_mesh.RebuildChunkImmediate(face_world.BlockWorld,*face_world.BlockRegistry,peer);
        const auto overlay_peer_incarnation=face_world.BlockWorld.GetChunkManager().GetChunk(peer)->GetIncarnation();
        const auto overlay_peer_coverage=demand.Find(peer)->published_coverage_gen;
        const auto overlay_target_light=face_world.BlockWorld.GetChunkManager().GetChunk(target)->GetLightFieldRevision();
        repair.DrainFaceDebtRepairs(face_world,1);
        const bool overlay_transferred=face_cache.HasPendingMeshDependencyInvalidation(target) &&
            (demand.Find(target)->overlay_repair_attempted_mask & bit)!=0;
        const bool same_state_refused=!demand.CanBeginBoundaryOverlayRepair(target,1,
            overlay_peer_incarnation,overlay_peer_coverage,overlay_target_light);
        repair.DrainFaceDebtRepairs(face_world,1);
        const auto overlay_before=face_cache.GetPublishCount(target);
        for(int pass=0;pass<8;++pass) {
          UFrameDeadline::Get().BeginFrame(5000);
          const auto stats=face_mesh.RebuildDirtyChunksWithStats(face_world.BlockWorld,*face_world.BlockRegistry,8,8);
          const bool pending=face_mesh.HasInflightMeshBuild(target);
          require(face_cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                  "overlay repair worker completes within the probe deadline");
          face_mesh.DrainAsyncMeshResults(face_world.BlockWorld,*face_world.BlockRegistry,8);
          repair.DrainFaceDebtRepairs(face_world,1);
          report["overlay_passes"].push_back({{"pass",pass},{"scheduled",stats.Scheduled},
              {"inflight_before_drain",pending},{"inflight_after_drain",face_mesh.HasInflightMeshBuild(target)},
              {"publications_before",overlay_before},{"publications_after",face_cache.GetPublishCount(target)},
              {"dependency",face_cache.HasPendingMeshDependencyInvalidation(target)},
              {"overlay",face_cache.HasActiveBoundaryOverlay(target)}});
          if(!face_cache.HasActiveBoundaryOverlayFace(target,1) && repair.PendingFaceDebtRepairs_.empty()) break;
        }
        const bool overlay_current=face_cache.GetPublishCount(target)>overlay_before &&
            face_cache.IsPublishedMeshCurrentForInputs(target,face_world.BlockWorld) &&
            !face_cache.HasActiveBoundaryOverlay(target) && demand.Find(target)->face_debt_mask==0 &&
            repair.PendingFaceDebtRepairs_.empty() && repair.PendingFaceDebtRepairSet_.empty() &&
            !face_cache.HasPendingMeshDependencyInvalidation(target);
        report["face_repair_overlay"]={{"actual_overlay_published",overlay_published},{"missing_peer_retained",overlay_waits},
            {"dependency_transferred",overlay_transferred},{"same_state_refused",same_state_refused},
            {"current_successor",overlay_current}};
        require(overlay_published && overlay_waits && overlay_transferred && same_state_refused && overlay_current,
            "actual overlay repair waits, admits peer state once and publishes overlay-free current target");
      });
      if(flow_only) RunTerrainProbePhase([&] {
        struct FlowDeadlineRestore {
          UFrameDeadline previous=UFrameDeadline::Get();
          ~FlowDeadlineRestore() { UFrameDeadline::Get()=previous; }
        } restore;
        for(int mode=0;mode<3;++mode) {
          auto owner=std::make_unique<UWorld>(nullptr,nullptr); auto &flow=*owner;
          flow.SetSpawnPoint({8,-40,8});
          flow.ProceduralTemplate.MinHeight=-48; flow.ProceduralTemplate.MaxHeight=47;
          flow.ProceduralTemplate.SeaLevel=-40;
          flow.BlockWorld.SetVerticalProfile({-48,47,-40});
          flow.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
          flow.BlockWorld.SetFluidDefinitions(definitions.get());
          flow.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
          auto flow_settings=settings; flow_settings.AsyncMeshing=false;
          flow.SetRenderSettings(flow_settings);
          flow.BlockWorld.SetBlock({8,-40,8},8); flow.BlockWorld.SetBlock({8,40,8},8);
          auto &mesh=*flow.MeshService; auto &cache=mesh.GetCache();
          UColumnFlowExecutor executor;
          for(int round=0;round<2;++round) {
            if(round) {
              mesh.RemoveColumn({0,0,0},-3,2);
              // Keep a neighbouring ticket/stage while retiring this exact
              // column's real dispatch cooldown and scheduling metadata.
              executor.Scheduler().Enqueue({1,0},ColumnWorkKind::FirstMesh,1);
              executor.SetColumnJobStage(flow,{1,0},ColumnJobStage::Meshing);
              const bool forgotten=executor.ForgetColumnWork({0,0});
              const bool isolated=executor.GetColumnJobStage({0,0})==ColumnJobStage::Absent &&
                  executor.Scheduler().ContainsColumn({1,0}) &&
                  executor.GetColumnJobStage({1,0})==ColumnJobStage::Meshing;
              const bool repeat_noop=!executor.ForgetColumnWork({0,0});
              require(forgotten && isolated && repeat_noop,"flow forget retires exact metadata and preserves neighbour");
              require(executor.ForgetColumnWork({1,0}),"flow peer metadata retires independently");
              auto reentry=ColumnWorkItem{}; reentry.column={0,0}; reentry.cy=-3;
              reentry.kind=ColumnWorkKind::FirstMesh; reentry.priority=90;
              executor.Enqueue(reentry);
              const bool cooldown_released=executor.Scheduler().ContainsColumn({0,0});
              report["flow_forget"].push_back({{"mode",mode},{"forgotten",forgotten},{"isolated",isolated},
                  {"repeat_noop",repeat_noop},{"cooldown_released",cooldown_released}});
              require(cooldown_released,"flow reentry does not inherit old dispatch cooldown");
              executor.Scheduler().RemoveColumn({0,0});
            }
            ColumnWorkItem old{}; old.column={0,0}; old.cy=-3; old.priority=90;
            old.kind=mode==0 ? ColumnWorkKind::FirstMesh :
                (mode==1 ? ColumnWorkKind::RemeshSeam : ColumnWorkKind::RelightThenMesh);
            auto next=old; next.cy=2; next.priority=20; next.kind=ColumnWorkKind::FirstMesh;
            // Accepted ticket adapter: production scheduler coalescing and real
            // executor admission are used; derived producer policy is separate.
            executor.Scheduler().Enqueue(old);
            if(mode==2) require(executor.Scheduler().ReplaceColumnTicket(next,old.kind),"flow dependent replacement accepted");
            else executor.Scheduler().Enqueue(next);
            ColumnWorkItem live{};
            const bool merged=executor.Scheduler().GetLiveTicket({0,0},live) &&
                live.cy==kColumnWorkWholeColumnCy && live.priority==90;
            UFrameDeadline::Get().BeginFrame(5000);
            const auto dispatched=executor.DrainBudget(flow,1,{0,-3,0},1,1);
            const bool both_dirty=mesh.IsChunkMeshDirty({0,-3,0}) && mesh.IsChunkMeshDirty({0,2,0});
            for(int pass=0;pass<8;++pass) {
              UFrameDeadline::Get().BeginFrame(5000);
              mesh.RebuildDirtyChunksWithStats(flow.BlockWorld,*flow.BlockRegistry,8,8);
              if(!mesh.IsChunkMeshDirty({0,-3,0}) && !mesh.IsChunkMeshDirty({0,2,0})) break;
            }
            const bool current=cache.GetPublishCount({0,-3,0})>0 && cache.GetPublishCount({0,2,0})>0 &&
                cache.IsPublishedMeshCurrentForInputs({0,-3,0},flow.BlockWorld) &&
                cache.IsPublishedMeshCurrentForInputs({0,2,0},flow.BlockWorld) &&
                mesh.HasDrawableGreedyMesh({0,-3,0}) && mesh.HasDrawableGreedyMesh({0,2,0});
            report["flow_signed_publication"].push_back({{"mode",mode},{"round",round},
                {"merged",merged},{"dispatched",dispatched},{"both_dirty",both_dirty},{"both_current",current}});
            require(merged && dispatched==1 && both_dirty && current,"merged flow ticket admits and publishes both signed slices");
            executor.SetRelightRetryCooldown(UColumnFlowExecutor::MakeCooldownKey({0,0},ColumnWorkKind::RelightThenMesh));
          }
          const auto cooldown_before=executor.DispatchCooldownCount();
          Json ages=Json::array();
          Json retry_ages=Json::array();
          for(int age=1;age<=3;++age) {
            executor.DrainBudget(flow,0,{0,-3,0},1,1);
            ages.push_back(executor.DispatchCooldownCount());
            retry_ages.push_back(executor.relight_retry_after_frame_.size());
          }
          const bool expires_exactly=cooldown_before==1 && ages[0]==1 && ages[1]==1 && ages[2]==0 &&
              executor.DispatchExpiryCount()==0;
          const bool retry_expired=retry_ages[0]==1 && retry_ages[1]==1 && retry_ages[2]==0 &&
              executor.relight_retry_after_frame_.empty() && executor.retry_expiry_.empty();
          const auto records_before_absent=flow.GetColumnRecords().Size();
          for(int n=0;n<2000;++n) executor.SetColumnJobStage(flow,{n,99},ColumnJobStage::Absent);
          const bool absent_not_stored=flow.GetColumnRecords().Size()==records_before_absent &&
              executor.GetColumnJobStage({0,0})!=ColumnJobStage::Absent;
          executor.SetPromoteRelightHold({0,0},true);
          executor.SetCaptureWitnessPin({0,0},true,7,true);
          executor.Clear();
          const bool cleared=flow.GetColumnRecords().GetFlowJobStage({0,0})==ColumnJobStage::Absent && !executor.promote_hold_valid_ &&
              !executor.capture_pin_valid_ && !executor.capture_pin_hold_ && executor.decide_world_==nullptr &&
              executor.DispatchExpiryCount()==0 && executor.retry_expiry_.empty();
          report["flow_metadata_lifetime"].push_back({{"mode",mode},{"retry_expired",retry_expired},
              {"retry_counts_by_age",retry_ages},
              {"absent_not_stored",absent_not_stored},{"clear_retires_metadata",cleared}});
          require(retry_expired && absent_not_stored && cleared,"flow retired metadata is not retained as history");
          report["flow_cooldown_expiry"].push_back({{"mode",mode},{"before",cooldown_before},
              {"counts_by_age",ages},{"receipts_after",executor.DispatchExpiryCount()},{"exact",expires_exactly}});
          require(expires_exactly,"old expiry receipt preserves renewed cooldown until its exact deadline");
          if(mode==2) {
            struct LateArrivalPopulator final : IUChunkPopulator {
              ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override {
                ChunkPopulateResult result;
                result.coord=request.chunkCoord; result.token=request.token;
                result.buffer.SetBlock({CHUNK_SIZE+8,-40,8},8);
                return result;
              }
            } populator;
            UChunkGenerationRegistry generation;
            UChunkLoadScheduler scheduler(populator,generation);
            ProceduralSettings generation_settings;
            generation_settings.MinHeight=-48; generation_settings.MaxHeight=47;
            unsigned arrivals=0;
            scheduler.SetMarkDirtyFn([&](glm::ivec3,int,int,bool){++arrivals;});
            const bool settled_before=flow.HasCurrentChunkSlicePublication({0,-3,0}) &&
                cache.IsPublishedMeshCurrentForInputs({0,-3,0},flow.BlockWorld);
            scheduler.RequestLoad({1,0,0},100,generation_settings);
            require(scheduler.StartQueuedGenerationWorkers(1)==1,"late arrival starts actual generation worker");
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while(scheduler.GetCompletedReadyCount()==0 && std::chrono::steady_clock::now()<deadline)
              std::this_thread::yield();
            require(scheduler.GetCompletedReadyCount()==1,"late arrival owns actual completed payload");
            scheduler.Tick(flow.BlockWorld,0,0);
            const bool held=arrivals==0 && flow.HasCurrentChunkSlicePublication({0,-3,0});
            scheduler.Tick(flow.BlockWorld,1,0);
            const bool invalidated=arrivals==1 && !flow.HasCurrentChunkSlicePublication({0,-3,0}) &&
                !cache.IsPublishedMeshCurrentForInputs({0,-3,0},flow.BlockWorld);
            const auto before=cache.GetPublishCount({0,-3,0});
            for(int pass=0;pass<8;++pass) {
              UFrameDeadline::Get().BeginFrame(5000);
              mesh.RebuildDirtyChunksWithStats(flow.BlockWorld,*flow.BlockRegistry,8,8);
              if(flow.HasCurrentChunkSlicePublication({0,-3,0})) break;
            }
            const bool recovered=cache.GetPublishCount({0,-3,0})>before &&
                flow.HasCurrentChunkSlicePublication({0,-3,0}) &&
                cache.IsPublishedMeshCurrentForInputs({0,-3,0},flow.BlockWorld);
            report["late_generation_publication_transition"]={{"settled_before",settled_before},
                {"ready_payload_held",held},{"late_apply_invalidates",invalidated},{"real_successor",recovered}};
            require(settled_before && held && invalidated && recovered,
                "late actual generation commit invalidates a settled neighbour until real current republication");
          }
          if(mode==1) {
            mesh.RemoveColumn({0,0,0},-3,2);
            bool filled=true;
            for(size_t i=0;i<UColumnFlowScheduler::kMaxLiveTickets;++i)
              filled=executor.Scheduler().Enqueue({100+static_cast<int>(i),0},ColumnWorkKind::FirstMesh,1) && filled;
            ColumnWorkItem a{}; a.column={0,0}; a.cy=-3; a.priority=90;
            auto b=a; b.cy=2;
            // Owned callback before binding must remain in the world record.
            executor.EnqueueForWorld(flow,a); executor.EnqueueForWorld(flow,b);
            executor.DrainBudget(flow,0,{0,-3,0},1,1);
            const auto epoch=cache.GetCaptureStore().WorldEpoch();
            const auto *retained=flow.GetColumnRecords().FindFlowIntents({0,0},epoch);
            const bool refused_retained=filled && retained && retained->flow_intent[1].pending &&
                retained->flow_intent[1].cy==kColumnWorkWholeColumnCy &&
                !executor.Scheduler().ContainsColumn({0,0}) &&
                executor.Scheduler().LiveCount()==UColumnFlowScheduler::kMaxLiveTickets &&
                executor.Scheduler().CapacityRefusedCount()>0;
            executor.Scheduler().RemoveColumn({100,0});
            executor.DrainBudget(flow,0,{0,-3,0},1,1);
            const auto *readmitted_record=flow.GetColumnRecords().FindFlowIntents({0,0},epoch);
            const bool readmitted=executor.Scheduler().ContainsColumn({0,0}) && readmitted_record &&
                !readmitted_record->flow_intent[1].pending &&
                executor.Scheduler().LiveCount()==UColumnFlowScheduler::kMaxLiveTickets;
            // Explicitly retire synthetic capacity occupants, never execute
            // nonexistent far-column jobs. The target uses real world data.
            for(size_t i=0;i<UColumnFlowScheduler::kMaxLiveTickets;++i)
              executor.Scheduler().RemoveColumn({100+static_cast<int>(i),0});
            UFrameDeadline::Get().BeginFrame(5000);
            const auto dispatched=executor.DrainBudget(flow,1,{0,-3,0},1,1);
            const bool both_dirty=mesh.IsChunkMeshDirty({0,-3,0}) && mesh.IsChunkMeshDirty({0,2,0});
            mesh.RebuildDirtyChunksWithStats(flow.BlockWorld,*flow.BlockRegistry,8,8);
            const bool successor=dispatched==1 && both_dirty &&
                cache.GetPublishCount({0,-3,0})>0 && cache.GetPublishCount({0,2,0})>0 &&
                cache.IsPublishedMeshCurrentForInputs({0,-3,0},flow.BlockWorld) &&
                cache.IsPublishedMeshCurrentForInputs({0,2,0},flow.BlockWorld);
            report["flow_capacity"]={{"limit",UColumnFlowScheduler::kMaxLiveTickets},
                {"refused_intent_retained",refused_retained},{"automatic_readmission",readmitted},
                {"actual_current_successor",successor}};
            require(refused_retained && readmitted && successor,
                "saturated flow queue retains owned callback intent and readmits without fresh ingress");
          }
          if(mode==0) {
            auto &global=flow.GetColumnFlowExecutor();
            struct RestoreGlobalFlow {
              UColumnFlowExecutor &target;
              std::unique_ptr<UColumnFlowExecutor> saved;
              ~RestoreGlobalFlow() { target=std::move(*saved); }
            } restore_global{global,std::make_unique<UColumnFlowExecutor>(std::move(global))};
            global=UColumnFlowExecutor{};
            global.BindDecideWorld(&flow);
            global.Scheduler().Enqueue({0,0},ColumnWorkKind::FirstMesh,90);
            global.Scheduler().Enqueue({3,0},ColumnWorkKind::FirstMesh,20);
            global.SetColumnJobStage(flow,{3,0},ColumnJobStage::Meshing);
            global.SetRelightRetryCooldown(UColumnFlowExecutor::MakeCooldownKey({3,0},ColumnWorkKind::RelightThenMesh));
            flow.SetColumnEmergeState({3,0,0},ColumnEmergeState::Lighting);
            ColumnWorkItem retired_intent{}; retired_intent.column={3,0};
            flow.GetColumnRecords().NoteFlowIntent(retired_intent,cache.GetCaptureStore().WorldEpoch());
            auto unrelated=std::make_unique<UWorld>(nullptr,nullptr);
            require(unrelated->TryAbandonTerrainForWorldReplace(), "retire idle unrelated world");
            const bool foreign_preserved=global.Scheduler().LiveCount()==2 && global.decide_world_==&flow;
            const auto old_inc=flow.BlockWorld.GetChunkManager().GetChunk({0,-3,0})->GetIncarnation();
            require(flow.TryAbandonTerrainForWorldReplace(), "retire idle ticket world");
            const bool retired=global.Scheduler().LiveCount()==0 && global.GetColumnJobStage({3,0})==ColumnJobStage::Absent &&
                global.relight_retry_after_frame_.empty() && global.retry_expiry_.empty() && global.decide_world_==nullptr;
            const bool world_records_retired=flow.GetColumnRecords().Size()==0 && flow.ColumnEmergeStates.empty() &&
                flow.ColumnLightingTelemetryN==0 && flow.ColumnMeshingTelemetryN==0 && flow.ColumnRenderReadyTelemetryN==0;
            flow.BlockWorld.SetBlock({8,-40,8},8); flow.BlockWorld.SetBlock({8,40,8},8);
            global.BindDecideWorld(&flow);
            ColumnWorkItem a{}; a.column={0,0}; a.cy=-3; a.priority=90;
            auto b=a; b.cy=2;
            global.Scheduler().Enqueue(a); global.Scheduler().Enqueue(b);
            UFrameDeadline::Get().BeginFrame(5000);
            const auto dispatched=global.DrainBudget(flow,1,{0,-3,0},1,1);
            mesh.RebuildDirtyChunksWithStats(flow.BlockWorld,*flow.BlockRegistry,8,8);
            const bool successor=dispatched==1 &&
                flow.BlockWorld.GetChunkManager().GetChunk({0,-3,0})->GetIncarnation()!=old_inc &&
                cache.GetPublishCount({0,-3,0})>0 && cache.GetPublishCount({0,2,0})>0 &&
                cache.IsPublishedMeshCurrentForInputs({0,-3,0},flow.BlockWorld) &&
                cache.IsPublishedMeshCurrentForInputs({0,2,0},flow.BlockWorld);
            global.BindDecideWorld(unrelated.get());
            const bool retargeted=global.Scheduler().LiveCount()==0 &&
                flow.GetColumnRecords().GetFlowJobStage({0,0})==ColumnJobStage::Absent &&
                global.DispatchCooldownCount()==0 && global.decide_world_==unrelated.get();
            global.RetireWorld(unrelated.get());
            auto &unrelated_flow=unrelated->GetColumnFlowExecutor();
            unrelated_flow.BindDecideWorld(unrelated.get());
            unrelated_flow.Scheduler().Enqueue({7,0},ColumnWorkKind::FirstMesh,10);
            unrelated.reset();
            const bool destructor_retired=global.Scheduler().LiveCount()==0 && global.decide_world_==nullptr;
            report["flow_world_lifecycle"]={{"foreign_preserved",foreign_preserved},{"old_owner_retired",retired},
                {"world_records_retired",world_records_retired},
                {"current_successor",successor},{"retargeted",retargeted},{"destructor_retired",destructor_retired}};
            require(foreign_preserved && retired && world_records_retired && successor && retargeted && destructor_retired,
                "global flow retires only its world and replacement publishes actual current successor");
          }
          UColumnRecordStore empty_records;
          const auto baseline=empty_records.GetAllocationSnapshot();
          const auto live_records=flow.GetColumnRecords().Size();
          const auto before_memory=flow.GetColumnRecords().GetAllocationSnapshot();
          require(flow.TryAbandonTerrainForWorldReplace(), "retire idle record world");
          const auto after_memory=flow.GetColumnRecords().GetAllocationSnapshot();
          const bool released=flow.GetColumnRecords().Size()==0 &&
              after_memory.live_bytes==baseline.live_bytes &&
              after_memory.live_allocations==baseline.live_allocations;
          report["world_record_allocator"].push_back({{"mode",mode},{"records_before",live_records},
              {"bytes_before",before_memory.live_bytes},{"bytes_after",after_memory.live_bytes},
              {"empty_baseline_bytes",baseline.live_bytes},{"returned_to_baseline",released}});
          require(released,"actual world retirement releases record nodes to allocator baseline");
        }
      });
      if(flow_only) RunTerrainProbePhase([&] {
        using namespace std::chrono_literals;
        const glm::ivec3 home(-2, 0, 1), peer(0, 0, 1), next(2, 0, 1), filler(19, 0, 1);
        const auto section = [](glm::ivec3 ground) { return glm::ivec3(ground.x, -3, ground.z); };
        const auto cell = [&](glm::ivec3 ground) { return section(ground) * CHUNK_SIZE; };
        const glm::ivec3 border(-3, 0, 1), light_cell(-2, 0, 2), light_section(-2, 0, 3), wet(-2, 0, 4);
        const glm::ivec3 unused_fluid(-7, 0, 1);
        struct CrossColumnPopulator final : IUChunkPopulator
        {
          const UBlockRegistry &registry;
          explicit CrossColumnPopulator(const UBlockRegistry &registry) : registry(registry) {}
          ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override
          {
            ChunkPopulateResult result;
            result.coord = request.chunkCoord;
            result.token = request.token;
            const auto coord = result.coord;
            result.buffer.SetWorldGenOwnerChunk({coord.x, -3, coord.z}, registry);
            result.buffer.SetBlock({coord.x * CHUNK_SIZE, -48, coord.z * CHUNK_SIZE}, 8);
            if (coord.x == -2)
            {
              result.buffer.SetBlock({-3 * CHUNK_SIZE, -48, CHUNK_SIZE}, 8);
              result.buffer.SetLightPacked({-2 * CHUNK_SIZE, -48, 2 * CHUNK_SIZE}, 0x37);
              std::array<uint8_t, CHUNK_VOLUME> section_light{};
              section_light[0] = 0x21;
              result.buffer.SetChunkLightData({-2, -3, 3}, section_light);
              result.buffer.SetChunkWeatherState({-2, -3, 4}, 0.5f, 2.0);
              result.buffer.SetFluidPacked({-7 * CHUNK_SIZE, -48, CHUNK_SIZE}, 1);
            }
            return result;
          }
        } populator(*world.BlockRegistry);
        ProceduralSettings request;
        request.MinHeight = -48;
        request.MaxHeight = -33;
        const auto work_deadline = std::chrono::steady_clock::now() + 5s;
        while (UPipelineAdmission::Get().WorkSlotsInUse() && std::chrono::steady_clock::now() < work_deadline)
          std::this_thread::yield();
        const auto enqueue = [&](UChunkLoadScheduler &scheduler, glm::ivec3 column, int priority) {
          require(scheduler.RequestLoad(column, priority, request) &&
                      scheduler.StartQueuedGenerationWorkers(1) == 1 && scheduler.Pool.WaitIdleFor(5s),
                  "generation residency uses a completed worker publication");
        };
        const auto seed = [&](UBlockWorld &terrain) {
          terrain.SetVerticalProfile({-48, -33, -40});
          for (const auto key : {home, peer, filler})
            terrain.SetBlock(cell(key) + glm::ivec3(1, 0, 1), 8);
        };
        const auto applied_cross_inputs = [&](const UBlockWorld &terrain) {
          const auto &chunks = terrain.GetChunkManager();
          const auto *individual = chunks.GetChunk(section(light_cell));
          const auto *complete = chunks.GetChunk(section(light_section));
          const auto *weather = chunks.GetChunk(section(wet));
          return terrain.GetBlock(cell(home)) == 8 && terrain.GetBlock(cell(border)) == 8 &&
                 individual && individual->GetLightPackedLocal({0, 0, 0}) == 0x37 &&
                 complete && complete->GetLightPackedLocal({0, 0, 0}) == 0x21 &&
                 weather && weather->GetSurfaceWetness() == 0.5f && !chunks.HasResidentTerrainColumn(unused_fluid);
        };
        constexpr size_t limit = 3;
        UBlockWorld terrain;
        seed(terrain);
        auto &chunks = terrain.GetChunkManager();
        {
          UChunkBuffer probe;
          probe.SetBlock(cell(home), 8);
          probe.SetFluidPacked(cell(unused_fluid), 1);
          require(!probe.AddsTerrainColumn(chunks), "resident writes and a detached fluid byte need no new column");
          probe.SetBlock(cell(border), 8);
          require(probe.AddsTerrainColumn(chunks), "cross-border block needs a column even with a resident origin");
          probe.SetBlock(cell(border), BLOCK_AIR);
          require(!probe.AddsTerrainColumn(chunks), "erased border writes need no new column");
          probe.SetLightPacked(cell(light_cell), 0);
          require(probe.AddsTerrainColumn(chunks), "explicit zero light still materializes its section");
          probe.Clear();
          probe.SetChunkLightData(section(light_section), {});
          require(probe.AddsTerrainColumn(chunks), "whole-section light-only result needs a new column");
          probe.Clear();
          probe.SetChunkWeatherState(section(wet), 0.5f, 2.0);
          require(probe.AddsTerrainColumn(chunks), "weather-only result needs a new column");
        }
        UChunkGenerationRegistry tokens;
        UChunkLoadScheduler scheduler(populator, tokens);
        enqueue(scheduler, home, 0);
        const auto retained_bytes = scheduler.GetCompletedReadyPayloadBytes();
        const auto source_id = scheduler.ActiveRequestIds.at(home);
        enqueue(scheduler, peer, 1);
        scheduler.Tick(terrain, 8, 0, 0.0, false, limit);
        require(chunks.GetResidentTerrainColumnCount() == limit && !terrain.GetBlock(cell(home)) &&
                    terrain.GetBlock(cell(peer)) == 8 && scheduler.IsCommitted(peer) &&
                    scheduler.GetState(home) == ChunkLoadState::Ready && scheduler.GetRetainedGenerationResultCount() == 1 &&
                    scheduler.GetCompletedReadyPayloadBytes() == retained_bytes && scheduler.ActiveRequestIds.at(home) == source_id,
                "whole cross-column result waits at saturation while a resident-only peer publishes");
        chunks.RemoveChunk(section(filler));
        enqueue(scheduler, next, 2);
        const auto next_token = tokens.Current(next).sequence;
        scheduler.Tick(terrain, 8, 0, 0.0, false, limit);
        const auto crossed_count = chunks.GetResidentTerrainColumnCount();
        require(crossed_count == 6 && applied_cross_inputs(terrain) && scheduler.IsCommitted(home) &&
                    scheduler.GetState(next) == ChunkLoadState::Ready && !chunks.HasResidentTerrainColumn(next),
                "only one whole result crosses the threshold and it retains all its physical inputs");
        for (const auto key : {border, light_cell, light_section, wet})
          chunks.RemoveChunk(section(key));
        scheduler.Tick(terrain, 8, 0, 0.0, false, limit);
        require(chunks.GetResidentTerrainColumnCount() == limit && scheduler.IsCommitted(next) &&
                    terrain.GetBlock(cell(next)) == 8 && tokens.Current(next).sequence == next_token &&
                    scheduler.GetRetainedGenerationResultCount() == 0 && scheduler.BufferReservedBytes() == 0,
                "space releases the existing successor and its original result owner retires");

        UBlockWorld unrestricted;
        seed(unrestricted);
        UChunkGenerationRegistry control_tokens;
        UChunkLoadScheduler control(populator, control_tokens);
        enqueue(control, home, 0);
        control.Tick(unrestricted, 8, 0);
        const auto control_count = unrestricted.GetChunkManager().GetResidentTerrainColumnCount();
        require(control_count == 7 && applied_cross_inputs(unrestricted),
                "unrestricted control adds four columns at the already full threshold");
        report["generation_publication_residency"] = {{"status", "PASS"}, {"threshold", limit},
            {"unrestricted_count", control_count}, {"single_publication_count", crossed_count},
            {"retained_result_bytes", retained_bytes}, {"resident_peer_published", true},
            {"original_successor_published", true}, {"released_generation_bytes", scheduler.BufferReservedBytes()}};
      });
      if(flow_only) RunTerrainProbePhase([&] {
        struct PressurePopulator final : IUChunkPopulator {
          std::atomic<int> calls{0},seed{0};
          std::shared_future<void> settings_gate;
          std::promise<void> *settings_entered{nullptr};
          size_t worker_text_bytes{};
          ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override {
            ++calls; seed=static_cast<int>(request.settings.Seed);
            if(settings_entered) {
              worker_text_bytes=ReadRuntimeTextInputSource(request.settings).payload.requested;
              settings_entered->set_value(); settings_gate.wait();
            }
            ChunkPopulateResult result; result.coord=request.chunkCoord; result.token=request.token;
            result.buffer.SetBlock({request.chunkCoord.x*CHUNK_SIZE+8,-40,
                request.chunkCoord.z*CHUNK_SIZE+8},8);
            return result;
          }
        } populator;
        UChunkGenerationRegistry generation;
        UChunkLoadScheduler scheduler(populator,generation);
        const auto empty_metadata=scheduler.GetMetadataStorageSnapshot();
        const auto empty_completion=scheduler.Completed.GetStorageSnapshot();
        const auto empty_token_allocator=generation.GetAllocationSnapshot();
        UBlockWorld terrain; terrain.SetFluidDefinitions(definitions.get());
        terrain.SetVerticalProfile({-48,-33,-40});
        const glm::ivec3 target(0),peer(1,0,0);
        generation.Bump(target); generation.Bump(peer);
        ProceduralSettings request; request.MinHeight=-48; request.MaxHeight=-33; request.Seed=17;
        scheduler.RequestLoad(target,10,request);
        const auto original_seed=scheduler.QueuedRequests.at(target).settings->value.Seed;
        const auto original_time=scheduler.QueuedRequests.at(target).requestedAt;
        const auto original_token=scheduler.QueuedRequests.at(target).token.sequence;
        auto &credits=UPipelineAdmission::Get();
        const auto background_slots=credits.WorkSlotsInUse();
        const auto idle_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        // The real loaded world may still own compute leases. Main-thread
        // probe execution prevents new application submissions during this
        // bounded wait; do not mistake those existing owners for our leak.
        while(credits.WorkSlotsInUse()!=0 && std::chrono::steady_clock::now()<idle_deadline)
          std::this_thread::yield();
        report["generation_pressure_details"]["background_work_slots_before_isolation"]=background_slots;
        require(credits.WorkSlotsInUse()==0,"generation pressure fixture starts with idle shared compute");
        struct RestoreSlots { ~RestoreSlots(){UPipelineAdmission::Get().SetWorkSlotCap(8);} } restore;
        credits.SetWorkSlotCap(0);
        const bool slot_refused=scheduler.StartQueuedGenerationWorkers(64)==0 &&
            scheduler.GetState(target)==ChunkLoadState::Requested && populator.calls==0 &&
            scheduler.GetPendingQueueCount()==1 && credits.WorkSlotsInUse()==0 &&
            scheduler.GetControlAllocationSnapshot().live_bytes==0;
        report["generation_pressure_details"]["slot"]={{"calls",populator.calls.load()},
            {"state",static_cast<int>(scheduler.GetState(target))},
            {"index",scheduler.GetPendingQueueCount()},{"live",scheduler.QueuedRequests.size()},
            {"global_work_slots",credits.WorkSlotsInUse()},
            {"own_result_slots",scheduler.GetRetainedGenerationResultCount()}};
        auto duplicate=request; duplicate.Seed=99;
        bool exact_index=true;
        for(int refresh=0;refresh<10000;++refresh) {
          scheduler.RequestLoad(target,refresh%7-3,duplicate);
          exact_index=exact_index && scheduler.GetPendingQueueCount()==1 &&
              scheduler.QueuedRequests.size()==1;
        }
        scheduler.RequestLoad(target,-10,duplicate);
        const auto &reranked=scheduler.QueuedRequests.at(target);
        const bool exact=reranked.settings->value.Seed==original_seed &&
            reranked.requestedAt==original_time &&
            reranked.token.sequence==original_token && reranked.priority==-10;
        credits.SetWorkSlotCap(8);
        std::promise<void> entered,release;
        auto entered_future=entered.get_future(); auto release_future=release.get_future().share();
        std::atomic<size_t> entered_count{0}; const auto workers=scheduler.Pool.GetWorkerCount();
        const auto worker_storage=scheduler.Pool.GetWorkerStorageSnapshot();
        std::vector<UJobThreadPool::StackStorageSnapshot> worker_stacks(workers);
        struct ReleasePool { std::promise<void> &p; UJobThreadPool &pool; bool done{false};
          void Release(){if(!done){p.set_value();done=true;}}
          ~ReleasePool(){Release();pool.WaitIdleFor(std::chrono::seconds(5));}
        } release_guard{release,scheduler.Pool};
        for(size_t n=0;n<workers;++n) scheduler.Pool.Enqueue([&,n] {
          worker_stacks[n]=UJobThreadPool::GetCurrentThreadStackStorage();
          if(++entered_count==workers) entered.set_value(); release_future.wait();
        });
        require(entered_future.wait_for(std::chrono::seconds(5))==std::future_status::ready,
            "generation pressure probe controls actual worker scheduling");
        bool stacks_observed=true; size_t stack_reservation=0,stack_commit_sample=0;
        for(const auto &stack:worker_stacks) {
          stacks_observed=stacks_observed && stack.observed && stack.reservation_bytes>0 &&
              stack.committed_bytes>0 && stack.committed_bytes<=stack.reservation_bytes;
          stack_reservation+=stack.reservation_bytes; stack_commit_sample+=stack.committed_bytes;
        }
        report["generation_worker_storage"]={{"workers",workers},{"thread_slots",worker_storage.thread_slots},
            {"thread_object_bytes",worker_storage.thread_bytes},{"all_stack_allocations_observed",stacks_observed},
            {"stack_reservation_bytes",stack_reservation},{"stack_committed_bytes_at_barrier",stack_commit_sample}};
        require(stacks_observed && workers>0 && workers<=kMaxWorkersPerPool &&
            worker_storage.workers==workers && worker_storage.thread_slots>=workers,
            "actual generation pool worker vector and every native stack reservation accounted");
        scheduler.Pool.SetMaxPendingJobCount(1); scheduler.Pool.Enqueue([]{});
        const bool pool_refused=scheduler.StartQueuedGenerationWorkers(64)==0 &&
            scheduler.GetState(target)==ChunkLoadState::Requested && populator.calls==0 &&
            scheduler.QueuedRequests.size()==1 && credits.WorkSlotsInUse()==0 &&
            scheduler.GetControlAllocationSnapshot().live_bytes==0;
        report["generation_pressure_details"]["pool"]={{"calls",populator.calls.load()},
            {"state",static_cast<int>(scheduler.GetState(target))},
            {"index",scheduler.GetPendingQueueCount()},{"live",scheduler.QueuedRequests.size()},
            {"global_work_slots",credits.WorkSlotsInUse()},
            {"own_result_slots",scheduler.GetRetainedGenerationResultCount()}};
        release_guard.Release();
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"generation pressure barriers released");
        unsigned arrivals=0; scheduler.SetMarkDirtyFn([&](glm::ivec3,int,int,bool){++arrivals;});
        scheduler.Tick(terrain,1,1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"normal generation tick admits retained request");
        scheduler.Tick(terrain,1,0);
        const bool successor=populator.calls==1 && populator.seed==17 && arrivals==1 &&
            terrain.GetBlock({8,-40,8})==8 && scheduler.GetState(target)==ChunkLoadState::Committed &&
            credits.WorkSlotsInUse()==0;
        report["generation_pressure_details"]["successor"]={{"calls",populator.calls.load()},
            {"seed",populator.seed.load()},{"arrivals",arrivals},
            {"state",static_cast<int>(scheduler.GetState(target))},
            {"block",terrain.GetBlock({8,-40,8})},{"global_work_slots",credits.WorkSlotsInUse()},
            {"own_result_slots",scheduler.GetRetainedGenerationResultCount()}};
        credits.SetWorkSlotCap(0); scheduler.RequestLoad(peer,0,request);
        scheduler.Tick(terrain,1,1); scheduler.Cancel(peer);
        credits.SetWorkSlotCap(8); scheduler.Tick(terrain,1,1);
        const bool cancelled=populator.calls==1 && scheduler.GetState(peer)==ChunkLoadState::Absent &&
            scheduler.GetPendingQueueCount()==0;
        report["generation_shared_admission"]={{"slot_refused_retained",slot_refused},
            {"pool_refused_retained",pool_refused},{"immutable_request_reranked",exact},
            {"exact_priority_index_after_10000_refreshes",exact_index},
            {"automatic_current_terrain_successor",successor},{"cancelled_refused_request",cancelled}};
        require(slot_refused && pool_refused && exact && exact_index && successor && cancelled,
            "generation shared admission retains exact request and normal tick installs successor");
        bool cohort=true;
        for(size_t n=0;n<UChunkLoadScheduler::kMaxRetainedGenerationResults;++n) {
          const glm::ivec3 c(10+static_cast<int>(n),0,0); generation.Bump(c);
          scheduler.RequestLoad(c,1,request);
          cohort=cohort && scheduler.StartQueuedGenerationWorkers(1)==1;
          require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"bounded generation ready cohort completes");
        }
        const glm::ivec3 next(30,0,0); generation.Bump(next); scheduler.RequestLoad(next,2,request);
        const auto ready_payload_before=scheduler.GetCompletedReadyPayloadBytes();
        const auto full_completion=scheduler.Completed.GetStorageSnapshot();
        const auto full_controls=scheduler.GetControlAllocationSnapshot();
        const bool ready_full=cohort && scheduler.GetRetainedGenerationResultCount()==8 &&
            scheduler.GetCompletedReadyCount()==8 && scheduler.StartQueuedGenerationWorkers(64)==0 &&
            scheduler.GetState(next)==ChunkLoadState::Requested &&
            scheduler.GetAvailableGenerationWorkerSlots()==0 && credits.WorkSlotsInUse()==0;
        scheduler.Tick(terrain,0,64);
        const auto full_tick_batch=scheduler.GetTickBatchStorageSnapshot();
        const bool held=scheduler.GetRetainedGenerationResultCount()==8 && scheduler.GetCompletedReadyCount()==8;
        const bool payload_held=ready_payload_before>=8*CHUNK_VOLUME &&
            scheduler.GetCompletedReadyPayloadBytes()==ready_payload_before;
        scheduler.Cancel({10,0,0});
        scheduler.Tick(terrain,0,64);
        const bool stale_released=scheduler.GetRetainedGenerationResultCount()==7 &&
            scheduler.GetCompletedReadyCount()==7;
        const bool payload_stale_released=scheduler.GetCompletedReadyPayloadBytes()*8==ready_payload_before*7;
        scheduler.Tick(terrain,0,1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"ready credit release admits queued successor");
        const bool readmitted=scheduler.GetRetainedGenerationResultCount()==8 &&
            scheduler.GetCompletedReadyCount()==8 && scheduler.IsPending(next);
        scheduler.Tick(terrain,32,0);
        const auto payload_after_install=scheduler.GetCompletedReadyPayloadBytes();
        const bool installed=scheduler.GetRetainedGenerationResultCount()==0 &&
            scheduler.GetCompletedReadyCount()==0 && terrain.GetBlock({30*CHUNK_SIZE+8,-40,8})==8 &&
            terrain.GetBlock({10*CHUNK_SIZE+8,-40,8})==BLOCK_AIR && credits.WorkSlotsInUse()==0 &&
            scheduler.GetCompletedReadyPayloadBytes()==0;
        scheduler.RequestLoad({50,0,0},1,request); scheduler.StartQueuedGenerationWorkers(1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"ready retirement fixture completes");
        scheduler.CancelAllPending();
        const bool all_retired=scheduler.GetRetainedGenerationResultCount()==0;
        bool fixed_completion=empty_completion.slots==8 && full_completion.count==8 &&
            full_completion.bytes==empty_completion.bytes && scheduler.Completed.DiscardedOverflow()==0;
        bool released_owners=true,queue_plateau=true;
        size_t warm_queue_bytes=0;
        for(int cycle=0;cycle<64;++cycle) {
          for(int n=0;n<8;++n) {
            require(scheduler.RequestLoad({60+n,0,0},0,request),"storage cohort request admitted");
            require(scheduler.StartQueuedGenerationWorkers(1)==1 &&
                scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"storage cohort worker finishes");
          }
          const auto full=scheduler.Completed.GetStorageSnapshot();
          fixed_completion=fixed_completion && full.count==8 && full.bytes==empty_completion.bytes &&
              scheduler.GetRetainedGenerationResultCount()==8;
          scheduler.CancelAllPending();
          const auto idle=scheduler.Completed.GetStorageSnapshot();
          const auto queue=scheduler.Pool.GetQueueAllocationSnapshot();
          if(cycle==31) warm_queue_bytes=queue.live_bytes;
          if(cycle>31) queue_plateau=queue_plateau && queue.live_bytes==warm_queue_bytes;
          released_owners=released_owners && idle.count==0 && idle.bytes==empty_completion.bytes &&
              scheduler.GetRetainedGenerationResultCount()==0 && scheduler.GetCompletedReadyPayloadBytes()==0 &&
              scheduler.BufferReservedBytes()==0 && scheduler.SettingsPayloadBytes()==0 &&
              scheduler.GetControlAllocationSnapshot().live_bytes==0;
        }
        const auto pool_storage=scheduler.Pool.GetQueueAllocationSnapshot();
        const auto tick_batch=scheduler.GetTickBatchStorageSnapshot();
        const auto current_workers=scheduler.Pool.GetWorkerStorageSnapshot();
        report["generation_tick_batch_storage"]={{"full_batch_count",full_tick_batch.count},
            {"full_batch_capacity_bytes",full_tick_batch.capacity_bytes},
            {"peak_capacity_bytes",tick_batch.peak_capacity_bytes},
            {"queue_plus_full_batch_bytes",empty_completion.bytes+full_tick_batch.capacity_bytes}};
        require(full_tick_batch.count==8 && full_tick_batch.capacity_bytes==8*sizeof(UChunkLoadScheduler::PendingResult) &&
            tick_batch.peak_capacity_bytes<=8*sizeof(UChunkLoadScheduler::PendingResult) &&
            current_workers.workers==worker_storage.workers && current_workers.thread_bytes==worker_storage.thread_bytes,
            "Tick transfer metadata and fixed worker storage stay bounded through repeated cohorts");
        const auto control_storage=scheduler.GetControlAllocationSnapshot();
        report["generation_queue_storage"]={{"cohorts",64},{"per_result_inline_bytes",sizeof(UChunkLoadScheduler::PendingResult)},
            {"completion_slots",empty_completion.slots},{"completion_capacity_bytes",empty_completion.bytes},
            {"completion_fixed",fixed_completion},{"retired_payload_owners",released_owners},
            {"pool_deque_idle_bytes",pool_storage.live_bytes},{"pool_deque_peak_bytes",pool_storage.peak_bytes},
            {"pool_deque_live_allocations",pool_storage.live_allocations},
            {"last32_idle_deque_plateau",queue_plateau}};
        report["generation_control_storage"]={{"ready8_bytes",full_controls.live_bytes},
            {"ready8_allocations",full_controls.live_allocations},{"peak_bytes",control_storage.peak_bytes},
            {"after_cancel_bytes",control_storage.live_bytes},{"after_cancel_allocations",control_storage.live_allocations},
            {"slot_refusal_releases",slot_refused},{"pool_refusal_releases",pool_refused}};
        require(full_controls.live_bytes>0 && full_controls.live_allocations==16 &&
            control_storage.live_bytes==0 && control_storage.live_allocations==0,
            "counted generation result and budget controls survive Ready then release exactly");
        require(fixed_completion && released_owners && queue_plateau &&
            scheduler.Completed.DiscardedOverflow()==0,
            "generation queue storage stays fixed and payload owners release over repeated cohorts");
        bool tokens_retired=generation.LiveTokenCount()==0;
        uint64_t previous_token=0;
        for(int n=0;n<128;++n) {
          const glm::ivec3 c(100+n,0,-100-n);
          scheduler.RequestLoad(c,1,request);
          const auto token=generation.Current(c).sequence;
          tokens_retired=tokens_retired && token>previous_token;
          previous_token=token;
          scheduler.Cancel(c);
          tokens_retired=tokens_retired && generation.LiveTokenCount()==0 &&
              scheduler.GetPendingQueueCount()==0;
        }
        report["generation_token_retirement"]={{"cancelled_request_cohorts",128},
            {"no_retained_token_history",tokens_retired},{"live_tokens",generation.LiveTokenCount()}};
        require(tokens_retired,"generation terminal owners release token history without sequence reuse");
        credits.SetWorkSlotCap(0);
        bool admitted_all=true;
        auto long_settings=request;
        long_settings.SeedText=std::string(4096,'s');
        long_settings.WorldGenPackId=std::string(64,'p');
        long_settings.WorldGenPresetId=std::string(96,'r');
        for(size_t n=0;n<UChunkLoadScheduler::kMaxActiveGenerationRequests;++n)
          admitted_all=scheduler.RequestLoad({1000+static_cast<int>(n),0,0},1000000000,long_settings) && admitted_all;
        const bool updated_at_full=scheduler.RequestLoad({1000,0,0},-10,duplicate) &&
            scheduler.QueuedRequests.at({1000,0,0}).settings->value.Seed==17 &&
            scheduler.QueuedRequests.at({1000,0,0}).priority==-10;
        const auto full_metadata=scheduler.GetMetadataStorageSnapshot();
        const auto full_token_allocator=generation.GetAllocationSnapshot();
        const glm::ivec3 desired(5000,0,0);
        const bool explicit_refusal=!scheduler.RequestLoad(desired,0,request) &&
            scheduler.GetState(desired)==ChunkLoadState::Absent && generation.Current(desired).sequence==0;
        const bool rejected_no_allocation=scheduler.GetMetadataStorageSnapshot().containers.live_bytes==
            full_metadata.containers.live_bytes && generation.GetAllocationSnapshot().live_bytes==
            full_token_allocator.live_bytes;
        UChunkStreamer producer(terrain,*world.BlockRegistry,1,0,-33,-48);
        producer.SetAsyncGeneration(true); producer.SetNearLoadRadius(1);
        producer.SetAsyncCallbacks([&](glm::ivec3 c,int priority,uint64_t demand) {
          return scheduler.RequestLoad(c,priority,request,{},false,demand);
        },[&](glm::ivec3 c){return scheduler.IsCommitted(c);});
        producer.SetColumnPendingCallback([&](glm::ivec3 c){return scheduler.IsPending(c);});
        const std::vector<glm::ivec3> required{desired};
        producer.EnsureDataColumns(required,1);
        const bool retained_requirement=admitted_all && explicit_refusal && updated_at_full &&
            scheduler.ActiveTokens.size()==1024 && scheduler.GetPendingQueueCount()==1024 &&
            generation.LiveTokenCount()==1024 && !scheduler.IsPending(desired) &&
            producer.GetLastFrameStats().asyncQueuedThisFrame==0;
        scheduler.Cancel({1000,0,0});
        producer.EnsureDataColumns(required,1);
        const bool producer_replayed=scheduler.IsPending(desired) && scheduler.ActiveTokens.size()==1024 &&
            producer.GetLastFrameStats().asyncQueuedThisFrame==1;
        credits.SetWorkSlotCap(8);
        scheduler.Tick(terrain,1,1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"required-data replay executes actual generation");
        scheduler.Tick(terrain,1,0);
        const bool current_demand=scheduler.IsCommitted(desired) &&
            terrain.GetBlock({5000*CHUNK_SIZE+8,-40,8})==8;
        scheduler.CancelAllPending();
        const bool capacity_retired=scheduler.ActiveTokens.empty() && scheduler.QueuedRequests.empty() &&
            scheduler.GetPendingQueueCount()==0 && generation.LiveTokenCount()==0 &&
            scheduler.GetRetainedGenerationResultCount()==0;
        report["generation_request_capacity"]={{"limit",1024},{"same_key_update_at_full",updated_at_full},
            {"refused_requirement_retained",retained_requirement},{"normal_producer_replayed",producer_replayed},
            {"current_terrain_installed",current_demand},{"reset_releases_owners",capacity_retired}};
        require(retained_requirement && producer_replayed && current_demand && capacity_retired,
            "generation request capacity retains required-data producer demand without overflow storage");
        scheduler.SetMetadataCapacity(4);
        for(int n=0;n<4;++n) {
          require(scheduler.RequestLoad({6000+n,0,0},0,request),"metadata fixture admits within budget");
          scheduler.Tick(terrain,1,1);
          require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"metadata fixture actual buffer ready");
          scheduler.Tick(terrain,1,0);
        }
        const glm::ivec3 fifth(6004,0,0),protected_column(6000,0,0);
        const bool metadata_full=scheduler.MetadataCount()==4 &&
            !scheduler.RequestLoad(fifth,0,request) && generation.Current(fifth).sequence==0;
        const std::vector<glm::ivec3> required_fifth{fifth};
        producer.EnsureDataColumns(required_fifth,1);
        const bool metadata_refused=!scheduler.IsPending(fifth);
        for(int n=1;n<4;++n) terrain.GetChunkManager().RemoveChunk({6000+n,-3,0});
        const auto has_data=[&](glm::ivec3 c) {
          return terrain.GetChunkManager().HasResidentTerrainColumn(c);
        };
        const auto retired_metadata=scheduler.RetireCommittedOutsideInterest({0,0,0},0,has_data,10000);
        const bool live_preserved=retired_metadata==3 && scheduler.MetadataCount()==1 &&
            scheduler.IsCommitted(protected_column) && terrain.GetBlock({6000*CHUNK_SIZE+8,-40,8})==8;
        producer.EnsureDataColumns(required_fifth,1);
        scheduler.Tick(terrain,1,1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"metadata release admits required data");
        scheduler.Tick(terrain,1,0);
        const bool metadata_successor=scheduler.IsCommitted(fifth) &&
            terrain.GetBlock({6004*CHUNK_SIZE+8,-40,8})==8;
        scheduler.SetMetadataCapacity(1);
        const bool shrink_preserves=scheduler.MetadataCount()==2 &&
            !scheduler.RequestLoad({6005,0,0},0,request) &&
            scheduler.RetireCommittedOutsideInterest({0,0,0},0,has_data)==0;
        const auto newer_identity=generation.Bump(protected_column);
        terrain.GetChunkManager().RemoveChunk({6000,-3,0});
        terrain.GetChunkManager().RemoveChunk({6004,-3,0});
        scheduler.RetireCommittedOutsideInterest({0,0,0},0,has_data);
        const bool newer_preserved=scheduler.MetadataCount()==0 &&
            generation.Current(protected_column).sequence==newer_identity;
        generation.Retire(protected_column,newer_identity);
        scheduler.CancelAllPending();
        const auto reset_metadata=scheduler.GetMetadataStorageSnapshot();
        const auto reset_token_allocator=generation.GetAllocationSnapshot();
        const bool allocation_released=reset_metadata.containers.live_bytes==empty_metadata.containers.live_bytes &&
            reset_metadata.pending_string_capacity_bytes==0 &&
            reset_token_allocator.live_bytes==empty_token_allocator.live_bytes;
        report["generation_metadata_allocator"]={{"empty_container_bytes",empty_metadata.containers.live_bytes},
            {"full_container_bytes",full_metadata.containers.live_bytes},
            {"peak_container_bytes",reset_metadata.containers.peak_bytes},
            {"reset_container_bytes",reset_metadata.containers.live_bytes},
            {"full_pending_string_capacity_bytes",full_metadata.pending_string_capacity_bytes},
            {"empty_token_bytes",empty_token_allocator.live_bytes},{"full_token_bytes",full_token_allocator.live_bytes},
            {"reset_token_bytes",reset_token_allocator.live_bytes},{"rejected_no_allocation",rejected_no_allocation},
            {"reset_to_baseline",allocation_released}};
        require(rejected_no_allocation && allocation_released &&
            full_metadata.pending_string_capacity_bytes>=1024*(4096+64+96),
            "metadata allocator and separately charged string payload release to baseline");
        report["generation_metadata_capacity"]={{"test_capacity",4},{"full_refusal",metadata_full && metadata_refused},
            {"unowned_retired_live_data_preserved",live_preserved},{"required_successor",metadata_successor},
            {"shrink_does_not_evict",shrink_preserves},{"newer_identity_preserved",newer_preserved},
            {"final_live_tokens",generation.LiveTokenCount()}};
        require(metadata_full && metadata_refused && live_preserved && metadata_successor &&
            shrink_preserves && newer_preserved && generation.LiveTokenCount()==0,
            "generation metadata budget retains live owners and reclaims abandoned committed history");
        scheduler.SetMetadataCapacity(2048);
        require(scheduler.SettingsPayloadBytes()==0,"settings leases release after all preceding owners retire");
        auto byte_settings=long_settings; byte_settings.SeedText=std::string(8192,'b');
        const auto copies_before=scheduler.SettingsBudget->snapshots_created.load();
        size_t byte_admitted=0;
        glm::ivec3 byte_refused(0);
        for(size_t n=0;n<=UChunkLoadScheduler::kMaxActiveGenerationRequests;++n) {
          const glm::ivec3 c(7000+static_cast<int>(n),0,0);
          if(!scheduler.RequestLoad(c,1000000000,byte_settings)) {byte_refused=c;break;}
          ++byte_admitted;
        }
        const auto charged_before=scheduler.SettingsPayloadBytes();
        const auto copies_for_admission=scheduler.SettingsBudget->snapshots_created.load()-copies_before;
        const bool refusal_before_copy=copies_for_admission==byte_admitted;
        const auto normal_byte_peak=scheduler.SettingsPayloadPeak();
        const auto *first_snapshot=scheduler.QueuedRequests.at({7000,0,0}).settings.get();
        const bool byte_refusal=byte_admitted>0 && byte_admitted<1024 &&
            scheduler.SettingsPayloadLimit()==UChunkLoadScheduler::kSettingsPayloadBudget &&
            charged_before<=UChunkLoadScheduler::kSettingsPayloadBudget &&
            scheduler.GetState(byte_refused)==ChunkLoadState::Absent &&
            generation.Current(byte_refused).sequence==0;
        const bool byte_merge=scheduler.RequestLoad({7000,0,0},-10,duplicate) &&
            scheduler.QueuedRequests.at({7000,0,0}).settings.get()==first_snapshot &&
            scheduler.SettingsPayloadBytes()==charged_before;
        UChunkStreamer byte_producer(terrain,*world.BlockRegistry,1,0,-33,-48);
        byte_producer.SetAsyncGeneration(true); byte_producer.SetNearLoadRadius(1);
        byte_producer.SetAsyncCallbacks([&](glm::ivec3 c,int priority,uint64_t demand) {
          return scheduler.RequestLoad(c,priority,byte_settings,{},false,demand);
        },[&](glm::ivec3 c){return scheduler.IsCommitted(c);});
        byte_producer.SetColumnPendingCallback([&](glm::ivec3 c){return scheduler.IsPending(c);});
        const std::vector<glm::ivec3> byte_required{byte_refused};
        std::promise<void> settings_entered,settings_release;
        auto settings_started=settings_entered.get_future();
        populator.settings_gate=settings_release.get_future().share();
        populator.settings_entered=&settings_entered;
        struct ReleaseSettingsGate {std::promise<void> &p; UJobThreadPool &pool; bool done{false};
          void Release(){if(!done){p.set_value();done=true;}}
          ~ReleaseSettingsGate(){Release();pool.WaitIdleFor(std::chrono::seconds(5));}
        } settings_guard{settings_release,scheduler.Pool};
        require(scheduler.StartQueuedGenerationWorkers(1)==1 &&
            settings_started.wait_for(std::chrono::seconds(5))==std::future_status::ready,
            "settings byte lease fixture holds actual worker");
        scheduler.Cancel({7000,0,0});
        byte_producer.EnsureDataColumns(byte_required,1);
        const bool running_holds=scheduler.SettingsPayloadBytes()==charged_before &&
            !scheduler.IsPending(byte_refused);
        settings_guard.Release();
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"settings worker lease releases after cancellation");
        populator.settings_entered=nullptr; populator.settings_gate={};
        byte_producer.EnsureDataColumns(byte_required,1);
        const bool byte_readmitted=scheduler.IsPending(byte_refused);
        scheduler.Tick(terrain,1,1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"settings pressure successor computes");
        scheduler.Tick(terrain,1,0);
        const bool byte_installed=scheduler.IsCommitted(byte_refused) &&
            terrain.GetBlock({byte_refused.x*CHUNK_SIZE+8,-40,8})==8;
        scheduler.CancelAllPending();
        const bool byte_released=scheduler.SettingsPayloadBytes()==0;
        auto spare_settings=byte_settings;
        spare_settings.SeedText.reserve(UChunkLoadScheduler::kSettingsPayloadBudget*2);
        const auto external_text=[](const ProceduralSettings &s) {
          size_t bytes=0;
          for(const auto *text:{&s.SeedText,&s.WorldGenPackId,&s.WorldGenPresetId}) {
            const auto data=reinterpret_cast<uintptr_t>(text->data());
            const auto object=reinterpret_cast<uintptr_t>(text);
            if(data<object || data-object>=sizeof(*text)) {
              const auto raw=text->capacity()+1;
              bytes+=raw;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
              if(raw>=std::_Big_allocation_threshold) bytes+=std::_Non_user_size;
#endif
            }
          }
          return bytes;
        };
        const size_t fixed_charge=sizeof(UChunkLoadScheduler::OwnedSettings)+sizeof(ProceduralSettings);
        const bool worker_exact=populator.worker_text_bytes==external_text(ProceduralSettings(byte_settings)) &&
            charged_before==byte_admitted*(fixed_charge+2*populator.worker_text_bytes);
        bool canonical_charge=worker_exact,caller_capacity_ignored=true;
        size_t boundary_cases=0;
        for(const size_t length:{0u,1u,15u,16u,17u,31u,32u,47u,48u,255u,256u,4079u,4080u,4095u,4096u,65536u}) {
          spare_settings.SeedText.assign(length,'s');
          spare_settings.WorldGenPackId.assign(length,'p');
          spare_settings.WorldGenPresetId.assign(length,'r');
          const ProceduralSettings canonical(spare_settings);
          ChunkPopulateRequest worker{};
          worker.settings=canonical;
          canonical_charge=canonical_charge && external_text(worker.settings)==external_text(canonical);
          const auto before=scheduler.SettingsBudget->snapshots_created.load();
          const bool accepted=scheduler.RequestLoad({8999,0,0},0,spare_settings);
          if(accepted) {
            const auto &snapshot=*scheduler.QueuedRequests.at({8999,0,0}).settings;
            const size_t expected=sizeof(UChunkLoadScheduler::OwnedSettings)+sizeof(ProceduralSettings)+
                2*external_text(canonical);
            canonical_charge=canonical_charge && snapshot.value.SeedText==canonical.SeedText &&
                snapshot.value.WorldGenPackId==canonical.WorldGenPackId &&
                snapshot.value.WorldGenPresetId==canonical.WorldGenPresetId &&
                external_text(snapshot.value)==external_text(canonical) &&
                snapshot.reservation.charge==expected && scheduler.SettingsPayloadBytes()==expected &&
                scheduler.SettingsBudget->snapshots_created.load()==before+1;
          }
          caller_capacity_ignored=caller_capacity_ignored && accepted &&
              scheduler.SettingsPayloadLimit()==UChunkLoadScheduler::kSettingsPayloadBudget &&
              spare_settings.SeedText.capacity()>=UChunkLoadScheduler::kSettingsPayloadBudget*2;
          scheduler.Cancel({8999,0,0});
          canonical_charge=canonical_charge && scheduler.SettingsPayloadBytes()==0;
          ++boundary_cases;
        }
        auto oversized=byte_settings;
        oversized.SeedText=std::string(UChunkLoadScheduler::kSettingsPayloadBudget/2+128,'h');
        const bool oversized_first=scheduler.RequestLoad({9000,0,0},0,oversized);
        const auto oversized_limit=scheduler.SettingsPayloadLimit();
        const bool single_floor=oversized_first && oversized_limit>UChunkLoadScheduler::kSettingsPayloadBudget &&
            scheduler.SettingsPayloadBytes()==oversized_limit &&
            !scheduler.RequestLoad({9001,0,0},0,oversized);
        scheduler.Cancel({9000,0,0});
        const bool oversized_reentry=scheduler.RequestLoad({9001,0,0},0,oversized);
        scheduler.CancelAllPending();
        report["generation_settings_bytes"]={{"base_budget",UChunkLoadScheduler::kSettingsPayloadBudget},
            {"worker_exact",worker_exact},{"worker_text_bytes",populator.worker_text_bytes},
            {"fixed_charge",fixed_charge},{"charged_before",charged_before},
            {"accepted_before_byte_refusal",byte_admitted},{"normal_peak_charge",normal_byte_peak},
            {"snapshots_created",copies_for_admission},{"refusal_before_copy",refusal_before_copy},
            {"copy_boundary_cases",boundary_cases},{"canonical_capacity_charge",canonical_charge},
            {"caller_spare_capacity_ignored",caller_capacity_ignored},
            {"refusal_without_owner",byte_refusal},{"same_snapshot_merge",byte_merge},
            {"cancelled_worker_holds_charge",running_holds},{"normal_producer_readmission",byte_readmitted},
            {"actual_successor",byte_installed},{"normal_reset_releases",byte_released},
            {"one_oversized_request_floor",single_floor},{"oversized_reentry",oversized_reentry},
            {"oversized_limit",oversized_limit},{"final_charge",scheduler.SettingsPayloadBytes()}};
        require(canonical_charge && caller_capacity_ignored && refusal_before_copy && byte_refusal && byte_merge && running_holds && byte_readmitted && byte_installed &&
            byte_released && single_floor && oversized_reentry && scheduler.SettingsPayloadBytes()==0,
            "settings payload budget retains exact demand through pending worker and normal replay");
        report["generation_ready_credit"]={{"limit",8},{"full_refusal_retained",ready_full},
            {"ready_requeue_holds_credit",held},{"stale_release_exact",stale_released},
            {"automatic_readmission",readmitted},{"actual_install_releases_credit",installed},
            {"cancel_all_releases_credit",all_retired}};
        report["generation_buffer_payload"]={{"ready8_owned_bytes",ready_payload_before},
            {"budget_requeue_holds_bytes",payload_held},{"stale_drops_exact_buffer_bytes",payload_stale_released},
            {"after_install_ready_bytes",payload_after_install}};
        require(ready_full && held && stale_released && readmitted && installed && all_retired,
            "generation result quota spans compute ready install and exact retirement");
        require(payload_held && payload_stale_released,
            "actual generation buffer allocation ownership follows ready requeue and stale retirement");
      });
      if(flow_only) RunTerrainProbePhase([&] {
        struct BufferPopulator final : IUChunkPopulator {
          std::atomic<unsigned> calls{0};
          ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override {
            ++calls;
            ChunkPopulateResult result; result.coord=request.chunkCoord; result.token=request.token;
            for(int n=0;n<1024;++n)
              result.buffer.SetBlock({request.chunkCoord.x*16+n%16,-48+n/256,
                  request.chunkCoord.z*16+(n/16)%16},request.settings.Seed==29 ? 9 : 8);
            return result;
          }
        } populator;
        UChunkGenerationRegistry generation;
        UChunkLoadScheduler scheduler(populator,generation);
        scheduler.BufferBudget=std::make_shared<UBufferAllocationBudget>(256*1024);
        UBlockWorld terrain; terrain.SetFluidDefinitions(definitions.get());
        terrain.SetVerticalProfile({-48,-33,-40});
        ProceduralSettings request; request.MinHeight=-48; request.MaxHeight=-33; request.Seed=17;
        unsigned arrivals=0;
        scheduler.SetMarkDirtyFn([&](glm::ivec3,int,int,bool){++arrivals;});
        auto compute=[&](glm::ivec3 coord,const ProceduralSettings &input) {
          require(scheduler.RequestLoad(coord,0,input),"buffer quota fixture accepts request");
          require(scheduler.StartQueuedGenerationWorkers(1)==1,"buffer quota fixture starts worker");
          require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"buffer quota worker finishes");
        };
        for(int x=0;x<3;++x) compute({x,0,0},request);
        const auto ready_charge=scheduler.BufferReservedBytes();
        const glm::ivec3 target(3,0,0);
        require(scheduler.RequestLoad(target,0,request),"buffer retry request accepted");
        const auto token=scheduler.QueuedRequests.at(target).token.sequence;
        const auto time=scheduler.QueuedRequests.at(target).requestedAt;
        require(scheduler.StartQueuedGenerationWorkers(1)==1 &&
            scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"buffer quota refusal completes normally");
        const bool refused=scheduler.BufferBudget->RefusalCount()>0 &&
            scheduler.BufferReservedBytes()==ready_charge;
        scheduler.Tick(terrain,0,0);
        const auto &retry=scheduler.QueuedRequests.at(target);
        const bool exact=retry.token.sequence==token && retry.requestedAt==time &&
            retry.settings->value.Seed==17;
        const bool no_spin=scheduler.StartQueuedGenerationWorkers(8)==0;
        scheduler.Tick(terrain,8,0);
        const bool drained=scheduler.BufferReservedBytes()==0 && arrivals==3;
        scheduler.Tick(terrain,1,1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"buffer retry computes after drain");
        scheduler.Tick(terrain,1,0);
        const bool installed=scheduler.IsCommitted(target) && arrivals==4 && populator.calls==5 &&
            terrain.GetBlock({56,-48,0})==8 && scheduler.BufferReservedBytes()==0;
        report["generation_buffer_quota"]={{"base_bytes",256*1024},{"ready3_charge",ready_charge},
            {"refused_before_allocation",refused},{"exact_retry",exact},{"no_busy_retry",no_spin},
            {"drain_releases",drained},{"automatic_install",installed},
            {"peak_bytes",scheduler.BufferReservedPeak()},{"limit_bytes",scheduler.BufferBudgetLimit()}};
        require(refused && exact && no_spin && drained && installed &&
            scheduler.BufferReservedPeak()<=scheduler.BufferBudgetLimit() &&
            scheduler.BufferBudgetLimit()==256*1024,
            "actual buffer quota retains demand and automatically recovers after Ready drain");
        scheduler.Tick(terrain,0,0); // reset serial mode after the last owner retires
        for(int x=10;x<13;++x) compute({x,0,0},request);
        const auto refusals_before=scheduler.BufferBudget->RefusalCount();
        compute({13,0,0},request);
        const auto old_token=generation.Current({13,0,0}).sequence;
        require(scheduler.BufferBudget->RefusalCount()>refusals_before,
            "replacement fixture actually refuses old buffer allocation");
        scheduler.Cancel({13,0,0});
        auto replacement=request; replacement.Seed=29;
        require(scheduler.RequestLoad({13,0,0},-3,replacement),"new buffer owner admitted after cancel");
        const auto new_token=scheduler.QueuedRequests.at({13,0,0}).token.sequence;
        scheduler.Tick(terrain,8,0);
        const auto &new_request=scheduler.QueuedRequests.at({13,0,0});
        const bool new_owner=old_token!=new_token && new_request.token.sequence==new_token &&
            new_request.settings->value.Seed==29 && scheduler.BufferReservedBytes()==0;
        scheduler.Tick(terrain,1,1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"replacement buffer computes");
        scheduler.Tick(terrain,1,0);
        const bool replacement_installed=scheduler.IsCommitted({13,0,0}) && arrivals==8 &&
            populator.calls==10 && terrain.GetBlock({216,-48,0})==9 && scheduler.BufferReservedBytes()==0;
        require(new_owner && replacement_installed,"late quota retry cannot resurrect cancelled old owner");

        scheduler.Tick(terrain,0,0);
        require(scheduler.GetRetainedGenerationResultCount()==0,"sole-job fixture has no retained owner");
        scheduler.BufferBudget=std::make_shared<UBufferAllocationBudget>(32*1024);
        compute({20,0,0},request);
        const auto floor=scheduler.BufferBudgetLimit();
        const bool oversized=floor>32*1024 && scheduler.BufferReservedBytes()==floor;
        require(scheduler.RequestLoad({21,0,0},0,replacement),"second floor request accepted");
        const bool floor_blocks=scheduler.StartQueuedGenerationWorkers(1)==0;
        scheduler.Tick(terrain,1,0);
        const bool floor_release=scheduler.BufferReservedBytes()==0;
        scheduler.Tick(terrain,1,1);
        require(scheduler.Pool.WaitIdleFor(std::chrono::seconds(5)),"sole-job floor successor computes");
        scheduler.Tick(terrain,1,0);
        const bool floor_successor=scheduler.IsCommitted({20,0,0}) && scheduler.IsCommitted({21,0,0}) &&
            terrain.GetBlock({328,-48,0})==8 && terrain.GetBlock({344,-48,0})==9 &&
            arrivals==10 && populator.calls==12 && scheduler.BufferReservedBytes()==0;
        report["generation_buffer_quota"]["cancel_preserves_new_owner"]=new_owner;
        report["generation_buffer_quota"]["replacement_installs_once"]=replacement_installed;
        report["generation_buffer_quota"]["sole_job_floor_bytes"]=floor;
        report["generation_buffer_quota"]["sole_job_floor"]=oversized;
        report["generation_buffer_quota"]["floor_blocks_competitor"]=floor_blocks;
        report["generation_buffer_quota"]["floor_owner_release"]=floor_release;
        report["generation_buffer_quota"]["floor_successor"]=floor_successor;
        require(oversized && floor_blocks && floor_release && floor_successor &&
            scheduler.BufferReservedPeak()<=scheduler.BufferBudgetLimit(),
            "one oversized buffer progresses without concurrent unbounded admission");
      });
      if(flow_only) RunTerrainProbePhase([&] {
        auto owner=std::make_unique<UWorld>(nullptr,nullptr); auto &test=*owner;
        test.SetSpawnPoint({8,-40,8});
        test.ProceduralTemplate.MinHeight=-48; test.ProceduralTemplate.MaxHeight=-33;
        test.BlockWorld.SetVerticalProfile({-48,-33,-40});
        test.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        test.BlockWorld.SetFluidDefinitions(definitions.get());
        test.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        auto full=settings; full.Lighting=LightingMode::Full;
        test.SetRenderSettings(full);
        test.AsyncRelight=std::make_unique<UAsyncRelightBuilder>(1);
        test.NextAsyncRelightJobId=9700;
        RelightJobSpec spec;
        spec.job_id=9700; spec.block_positions={{4,-40,4}};
        spec.min_world_y=-48; spec.max_world_y=-33;
        spec.column_center_only=true; spec.include_known_air_outputs=true;
        spec.known_air_output_sections={{0,-3,0}};
        spec.light_sample_output_sections={{0,-3,0}};
        spec.finalize_pending_gate=false;
        auto &credits=UPipelineAdmission::Get();
        struct RestoreSlots { ~RestoreSlots(){UPipelineAdmission::Get().SetWorkSlotCap(8);} } restore;
        credits.SetWorkSlotCap(0);
        test.AsyncRelight->EnqueueJob(test.BlockWorld,spec,*test.BlockRegistry);
        const bool debt_visible=test.HasPendingAsyncRelightWork();
        test.DrainAsyncRelightResults(1,false,false);
        const bool deferred=test.DeferredRelightRetries.Size()==1 &&
            test.AsyncRelight->GetInFlightCount()==0 && test.AsyncRelight->GetQueuedJobCount()==0;
        credits.SetWorkSlotCap(8);
        test.DrainAsyncRelightResults(1,false,false);
        require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),
            "world relight admission successor computes after shared pressure release");
        test.DrainAsyncRelightResults(4,false,false);
        const bool installed=test.BlockWorld.GetChunkManager().GetSectionLightField({0,-3,0})!=nullptr;
        report["relight_shared_admission"]={{"deferred_without_compute",deferred},
            {"refused_debt_visible",debt_visible},{"automatic_air_field_install",installed},
            {"remaining_retry",test.DeferredRelightRetries.Size()}};
        require(debt_visible && deferred && installed && test.DeferredRelightRetries.Empty(),
            "real world retains refused full relight and automatically installs AIR successor");
        require(test.TryAbandonTerrainForWorldReplace(), "retire idle relight retry world");
      });
      if (flow_only) RunTerrainProbePhase([&] {
        bool all_recovered = true;
        for (const bool refuse_proof : {false, true})
        {
          auto owner = std::make_unique<UWorld>(nullptr, nullptr);
          auto &test = *owner;
          test.SetSpawnPoint({8, -40, 8});
          test.ProceduralTemplate.MinHeight = -48;
          test.ProceduralTemplate.MaxHeight = -17;
          test.BlockWorld.SetVerticalProfile({-48, -17, -40});
          test.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
          auto full = settings;
          full.Lighting = LightingMode::Full;
          test.SetRenderSettings(full);
          const glm::ivec3 resident(0, -3, 0), air(0, -2, 0);
          auto &manager = test.BlockWorld.GetChunkManager();
          test.BlockWorld.SetBlock({8, -40, 8}, 8);
          bool armed = false;
          size_t refusals = 0;
          test.BlockWorld.SetKnownOpenSkyAbsentQuery([&](glm::ivec3) {
            if (armed && refuse_proof && manager.GetSectionLightField(air))
            {
              ++refusals;
              throw std::bad_alloc{};
            }
            return true;
          });
          test.AsyncRelight = std::make_unique<UAsyncRelightBuilder>(1);
          test.NextAsyncRelightJobId = 9820;
          RelightJobSpec spec;
          spec.job_id = test.NextAsyncRelightJobId;
          spec.block_positions = {{8, -40, 8}};
          spec.min_world_y = -48;
          spec.max_world_y = -17;
          spec.column_center_only = true;
          spec.follows_terrain_column_lifetime = true;
          spec.known_air_output_sections = {air};
          spec.light_sample_output_sections = {air};
          test.AsyncRelight->EnqueueJob(test.BlockWorld, spec, *test.BlockRegistry);
          test.AsyncRelightColumnsInFlight[{0, 0}] = spec.job_id;
          require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                      test.AsyncRelight->GetCompletedSize() == 1,
                  "computed relight result reaches the actual ready ring");

          const auto revision = manager.GetChunk(resident)->GetLightFieldRevision();
          const auto allocator = manager.GetMetadataAllocationResource();
          if (!refuse_proof)
            allocator->SetBeforeAllocationFn([&](size_t) {
              ++refusals;
              throw std::bad_alloc{};
            });
          bool escaped = false;
          armed = true;
          int first_applied = -1;
          try { first_applied = test.DrainAsyncRelightResults(1, false, false); }
          catch (const std::bad_alloc &) { escaped = true; }
          armed = false;
          allocator->SetBeforeAllocationFn({});
          const auto catalog = test.BlockRegistry->GetDefinitionsCatalogSnapshot();
          const bool retained = test.HasPendingAsyncRelightWork();
          const bool resident_untouched = manager.GetChunk(resident)->GetLightFieldRevision() == revision;
          const bool unproved = !test.BlockWorld.HasCompleteLightSamplingCalculation(air, catalog);
          const bool left_ring = test.AsyncRelight->GetCompletedSize() == 0;
          const bool protected_column = test.IsAsyncRelightColumnInFlight({0, 0});
          const auto &returned = test.ReturnedRelightResult;
          const bool exact_returned = returned && returned->job_id == spec.job_id &&
              returned->retry_spec.light_sample_output_sections == spec.light_sample_output_sections &&
              returned->chunks.size() == 2 && !returned->read_set.empty();
          StlSourceStorage retained_output;
          if (returned) returned->AddOutputStorage(retained_output);
          const glm::ivec3 later_air(2, -3, 0);
          if (!refuse_proof)
          {
            auto later = spec;
            later.job_id = ++test.NextAsyncRelightJobId;
            later.block_positions = {{36, -40, 4}};
            later.max_world_y = -33;
            later.known_air_output_sections = {later_air};
            later.light_sample_output_sections = {later_air};
            test.AsyncRelight->EnqueueJob(test.BlockWorld, std::move(later), *test.BlockRegistry);
            require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                        test.AsyncRelight->GetCompletedSize() == 1,
                    "later result waits in the ring behind returned work");
          }
          const auto ids_before_retry = test.NextAsyncRelightJobId;
          const int retried = test.DrainAsyncRelightResults(1, false, false);
          const bool published = test.BlockWorld.HasCompleteLightSamplingCalculation(air, catalog) &&
              test.BlockWorld.HasCompleteLightSamplingCalculation(resident, catalog);
          const bool same_request = test.NextAsyncRelightJobId == ids_before_retry;
          bool ordered = true;
          if (!refuse_proof)
          {
            ordered = test.AsyncRelight->GetCompletedSize() == 1 &&
                !test.BlockWorld.HasCompleteLightSamplingCalculation(later_air, catalog) &&
                test.DrainAsyncRelightResults(1, false, false) == 1 &&
                test.BlockWorld.HasCompleteLightSamplingCalculation(later_air, catalog);
          }
          const bool retired = !test.HasPendingAsyncRelightWork() && !test.IsAsyncRelightColumnInFlight({0, 0});
          report["relight_apply_refusal"].push_back({{"proof", refuse_proof}, {"refusals", refusals},
              {"escaped", escaped}, {"first_applied", first_applied}, {"left_ring", left_ring},
              {"retained", retained}, {"resident_untouched", resident_untouched}, {"unproved", unproved},
              {"protected_column", protected_column}, {"exact_returned", exact_returned},
              {"returned_bytes", retained_output.bytes.requested}, {"ordered", ordered},
              {"retried", retried}, {"published", published},
              {"same_request", same_request}, {"retired", retired}});
          all_recovered &= refusals == 1 && !escaped && first_applied == 0 && left_ring && retained &&
              resident_untouched && unproved && protected_column && exact_returned &&
              ordered && retried == 1 && published && same_request && retired;
          if (refuse_proof)
          {
            const auto hold_ready = [&] {
              spec.job_id = ++test.NextAsyncRelightJobId;
              test.AsyncRelight->EnqueueJob(test.BlockWorld, spec, *test.BlockRegistry);
              require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                          test.AsyncRelight->GetCompletedSize() == 1,
                      "lifecycle result completes before the controlled refusal");
              armed = true;
              const int applied = test.DrainAsyncRelightResults(1, false, false);
              armed = false;
              return applied == 0 && returned && returned->job_id == spec.job_id;
            };
            const bool held_before_save = hold_ready();
            test.QuiesceBackgroundWork(std::chrono::milliseconds(100));
            const bool paused = test.DeferredRelightRetries.IsSuspended() && returned &&
                returned->job_id == spec.job_id && test.DrainAsyncRelightResults(1, false, false) == 0;
            test.ResumeAfterSessionSave();
            const bool stale_recaptured = test.DrainAsyncRelightResults(1, false, false) == 0 &&
                !returned && test.NextAsyncRelightJobId == spec.job_id + 1;
            require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)), "resumed relight successor computes");
            const bool resumed = test.DrainAsyncRelightResults(1, false, false) == 1 &&
                test.BlockWorld.HasCompleteLightSamplingCalculation(air, catalog);
            const bool held_before_replace = hold_ready();

            test.SetRelightCompletedCapacity(129);
            const auto ceiling = test.GetRelightCompletedCapacity();
            test.SetRelightCompletedCapacity(0);
            const auto automatic = test.GetRelightCompletedCapacity();
            const auto default_capacity = static_cast<size_t>(test.AsyncRelight->GetMaxPipelineDepth());
            test.SetRelightCompletedCapacity(3);
            std::array<RelightJobSpec, 3> later;
            for (size_t i = 0; i < later.size(); ++i)
            {
              const int x = 2 + static_cast<int>(i);
              auto &request = later[i];
              request = spec;
              request.job_id = ++test.NextAsyncRelightJobId;
              request.block_positions = {{16 * x + 4, -40, 4}};
              request.max_world_y = -33;
              request.known_air_output_sections = {{x, -3, 0}};
              request.light_sample_output_sections = request.known_air_output_sections;
              test.AsyncRelight->EnqueueJob(test.BlockWorld, request, *test.BlockRegistry);
              require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                          test.GetRelightCompletedSize() == i + 1,
                      "later relight finishes in ring order while world retains the returned head");
            }

            const auto world_before = test.BlockWorld.InspectRetainedRelightStorage();
            const auto ring_before = test.AsyncRelight->InspectStorage();
            const auto held_id = returned ? returned->job_id : 0;
            StlSourceStorage held_before;
            if (returned) returned->AddOutputStorage(held_before);
            const auto *resident_proof = test.BlockWorld.GetRecordedLightInputContext(resident, LightDomain::Sky).get();
            const auto *air_proof = test.BlockWorld.GetRecordedLightInputContext(air, LightDomain::Sky).get();
            const auto discarded_before = test.GetRelightCompletedDiscardedOverflow();
            const auto requests_before = test.AsyncRelight->GetOutstandingRequestCount() + returned.has_value();

            test.SetRelightCompletedCapacity(1);
            test.AsyncRelight->TransferOverflowJobs(test.DeferredRelightRetries);
            const auto world_after = test.BlockWorld.InspectRetainedRelightStorage();
            const auto ring_after = test.AsyncRelight->InspectStorage();
            StlSourceStorage held_after;
            if (returned) returned->AddOutputStorage(held_after);
            const auto requests_after = test.AsyncRelight->GetOutstandingRequestCount() + returned.has_value() +
                test.DeferredRelightRetries.Size();
            const bool same_fields = world_before.owned.supported && world_after.owned.supported &&
                world_before.owned.requested > 0 && world_before.owned.requested == world_after.owned.requested &&
                world_before.fields >= 2 && world_before.fields == world_after.fields &&
                world_before.padded_volumes >= 2 && world_before.padded_volumes == world_after.padded_volumes &&
                resident_proof && air_proof &&
                resident_proof == test.BlockWorld.GetRecordedLightInputContext(resident, LightDomain::Sky).get() &&
                air_proof == test.BlockWorld.GetRecordedLightInputContext(air, LightDomain::Sky).get();
            const bool preserved_head = returned && held_id == spec.job_id && returned->job_id == held_id &&
                held_before.bytes.requested > 0 && held_before.bytes.requested == held_after.bytes.requested;
            const bool exact_retry = test.DeferredRelightRetries.Size() == 2 &&
                test.DeferredRelightRetries.ContainsColumnRequest(later[0]) &&
                test.DeferredRelightRetries.ContainsColumnRequest(later[1]) &&
                !test.AsyncRelight->HasInFlightJob(later[0].job_id) &&
                !test.AsyncRelight->HasInFlightJob(later[1].job_id) &&
                test.AsyncRelight->HasInFlightJob(later[2].job_id);
            const auto dropped = test.GetRelightCompletedDiscardedOverflow() - discarded_before;
            const auto ring_peak = ring_before.completed_slots.requested + ring_after.completed_slots.requested;
            report["relight_held_ring_resize"] = {
                {"ceiling", ceiling}, {"automatic", automatic}, {"requests_before", requests_before},
                {"requests_after", requests_after}, {"dropped", dropped}, {"exact_retry", exact_retry},
                {"preserved_head", preserved_head}, {"same_fields", same_fields},
                {"world_field_and_proof_bytes", world_after.owned.requested}, {"fields", world_after.fields},
                {"padded_volumes", world_after.padded_volumes}, {"proof_slots", world_after.proof_slots},
                {"proof_contexts", world_after.contexts}, {"held_bytes", held_after.bytes.requested},
                {"ready_before", ring_before.completed}, {"ready_after", ring_after.completed},
                {"ready_bytes_before", ring_before.completed_backing.requested},
                {"ready_bytes_after", ring_after.completed_backing.requested},
                {"slots_before", ring_before.completed_slots.requested},
                {"slots_after", ring_after.completed_slots.requested}, {"slots_during_resize", ring_peak}};
            require(ceiling == UAsyncRelightBuilder::kMaxCompletedSlots && automatic > 0 &&
                        automatic == (std::min)(default_capacity, UAsyncRelightBuilder::kMaxCompletedSlots) &&
                        requests_before == 4 && requests_after == requests_before && same_fields && preserved_head &&
                        exact_retry && dropped == 2 && ring_before.completed == 3 && ring_after.completed == 1 &&
                        ring_before.completed_backing.requested > ring_after.completed_backing.requested &&
                        ring_after.completed_backing.requested > 0,
                    "ring shrink conserves exact work while published fields, proofs and returned head are live");

            const bool replaced = test.TryAbandonTerrainForWorldReplace() &&
                !returned && !test.HasPendingAsyncRelightWork() && manager.GetSectionLightFieldCount() == 0;
            report["relight_apply_refusal_lifecycle"] = {
                {"held_before_save", held_before_save}, {"paused", paused}, {"stale_recaptured", stale_recaptured},
                {"resumed", resumed}, {"held_before_replace", held_before_replace}, {"replaced", replaced}};
            all_recovered &= held_before_save && paused && stale_recaptured && resumed && held_before_replace && replaced;
          }
          if (!refuse_proof)
            require(test.TryAbandonTerrainForWorldReplace(), "retire the relight apply fixture world");
        }
        require(all_recovered, "a refused field or proof install retains the returned result for automatic apply");
      });
      if (flow_only) RunTerrainProbePhase([&] {
        auto owner = std::make_unique<UWorld>(nullptr, nullptr);
        auto &test = *owner;
        test.SetSpawnPoint({-24, -40, -40});
        test.ProceduralTemplate.MinHeight = -48;
        test.ProceduralTemplate.MaxHeight = -1;
        test.BlockWorld.SetVerticalProfile({-48, -1, -32});
        test.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
        test.BlockWorld.SetFluidDefinitions(definitions.get());
        test.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
        auto full = settings;
        full.Lighting = LightingMode::Full;
        test.SetRenderSettings(full);
        for (int y : {-40, -24, -8})
          test.BlockWorld.SetBlock({-24, y, -40}, 8);
        const auto catalog = test.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto settled = [&](int cy) {
          return test.BlockWorld.HasCompleteLightSamplingCalculation({-2, cy, -3}, catalog);
        };
        auto &credits = UPipelineAdmission::Get();
        struct RestoreWorkLimit {
          size_t cap;
          ~RestoreWorkLimit() { UPipelineAdmission::Get().SetWorkSlotCap(cap); }
        } restore{credits.ReadReservations().work_slot_limit};
        credits.SetWorkSlotCap(0);
        const auto first_id = test.NextAsyncRelightJobId;
        size_t peak_retries = 0;
        size_t peak_retry_bytes = 0;
        bool never_computed = true;
        for (int frame = 0; frame < 128; ++frame)
        {
          test.EnqueueAsyncTerrainColumnRelight(-24, -40, -48, -33, true, true,
                                                false, false, "pressure_lower");
          test.EnqueueAsyncTerrainColumnRelight(-24, -40, -48, -33, true, true,
                                                false, false, "pressure_lower");
          test.EnqueueAsyncTerrainColumnRelight(-24, -40, -16, -1, true, true,
                                                true, true, "pressure_upper");
          test.DrainAsyncRelightResults(1, false, false);
          const auto builder = test.AsyncRelight->InspectStorage();
          peak_retries = std::max(peak_retries, builder.retries + test.DeferredRelightRetries.Size());
          peak_retry_bytes = std::max(peak_retry_bytes, builder.retry_storage.requested +
                                                       test.DeferredRelightRetries.InspectStorage().requested);
          never_computed &= test.AsyncRelight->GetQueuedJobCount() == 0 &&
                            test.AsyncRelight->GetRunningJobCount() == 0 &&
                            test.AsyncRelight->GetCompletedSize() == 0;
        }
        auto &proof = report["relight_repeated_pressure"];
        proof = {{"frames", 128}, {"submissions", 384}, {"peak_retries", peak_retries},
                 {"peak_retry_bytes", peak_retry_bytes},
                 {"ids_issued", test.NextAsyncRelightJobId - first_id},
                 {"never_computed", never_computed},
                 {"remaining_blocked", test.DeferredRelightRetries.Size()}};
        require(peak_retries == 2 && test.DeferredRelightRetries.Size() == 2 &&
                    test.NextAsyncRelightJobId - first_id == 2 && never_computed,
                "repeated pressure retains just two independent column requests without replay churn");

        const auto publish_one = [&] {
          credits.SetWorkSlotCap(1);
          test.DrainAsyncRelightResults(1, false, false);
          require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),
                  "released relight request completes");
          credits.SetWorkSlotCap(0);
          test.DrainAsyncRelightResults(1, false, false);
        };
        publish_one();
        const bool lower_first = settled(-3) && !settled(-2) && !settled(-1) &&
            test.DeferredRelightRetries.Size() == 1;
        publish_one();
        const bool upper_second = settled(-3) && !settled(-2) && settled(-1);
        proof["lower_first"] = lower_first;
        proof["upper_second"] = upper_second;
        proof["remaining_retry"] = test.DeferredRelightRetries.Size();
        require(lower_first && upper_second && !test.HasPendingAsyncRelightWork(),
                "separate signed bands install in FIFO order without filling the gap");
        require(test.TryAbandonTerrainForWorldReplace(), "retire repeated-pressure relight world");
      });
      if (flow_only) RunTerrainProbePhase([&] {
        UWorld test(nullptr, nullptr);
        test.ProceduralTemplate.MinHeight = -48;
        test.ProceduralTemplate.MaxHeight = -1;
        test.BlockWorld.SetVerticalProfile(test.ProceduralTemplate.GetVerticalProfile());
        test.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
        test.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
        auto full = settings;
        full.Lighting = LightingMode::Full;
        test.SetRenderSettings(full);

        UColumnFlowExecutor flow;
        auto &stream = *test.Streaming;
        auto &retries = test.DeferredRelightRetries;
        auto &credits = UPipelineAdmission::Get();
        struct RestoreWorkLimit {
          size_t cap;
          ~RestoreWorkLimit() { UPipelineAdmission::Get().SetWorkSlotCap(cap); }
        } restore{credits.ReadReservations().work_slot_limit};
        credits.SetWorkSlotCap(0);

        constexpr int first = -48, steps = 96, radius = 4, route_z = -3;
        const glm::ivec3 resident(first, 0, route_z - 1);
        const glm::ivec3 save(first, 0, route_z - 2);
        const auto origin = [](glm::ivec3 column, int y) {
          return glm::ivec3(column.x * CHUNK_SIZE + 8, y, column.z * CHUNK_SIZE + 8);
        };
        for (const int y : {-40, -24, -8})
          test.BlockWorld.SetBlock(origin(resident, y), 8);
        test.GetChunkStorage().MarkColumnSavePending(save);

        const auto request = [&](glm::ivec3 column, bool upper) {
          RelightJobSpec spec;
          spec.min_world_y = upper ? -16 : -48;
          spec.max_world_y = upper ? -1 : -33;
          spec.column_center_only = true;
          spec.follows_terrain_column_lifetime = true;
          spec.frontier_iterations = kRelightFrontierIterationsColumn;
          spec.finalize_pending_gate = upper;
          spec.visible_draw_gate_repair = upper;
          spec.block_positions = {origin(column, spec.min_world_y)};
          return spec;
        };
        const auto enqueue = [&](glm::ivec3 column) {
          for (const bool upper : {false, true})
          {
            const auto spec = request(column, upper);
            const auto pos = spec.block_positions.front();
            test.EnqueueAsyncTerrainColumnRelight(pos.x, pos.z, spec.min_world_y, spec.max_world_y,
                true, true, spec.finalize_pending_gate, spec.visible_draw_gate_repair, "moving_retry_pressure");
          }
        };
        const auto still_has = [&](glm::ivec3 column) {
          return retries.ContainsColumnRequest(request(column, false)) &&
                 retries.ContainsColumnRequest(request(column, true));
        };
        enqueue(resident);
        enqueue(save);
        size_t peak_retries = 0, peak_retry_bytes = 0;
        size_t peak_visits = 0, retired = 0;
        bool resident_preserved = true, saving_preserved = true, newest_preserved = true, never_computed = true;
        int save_retired_at = -1;
        for (int step = 0; step < steps; ++step)
        {
          const glm::ivec3 focus(first + step, 0, route_z);
          test.SetSpawnPoint(origin(focus, -40));
          if (step == steps / 2)
            test.GetChunkStorage().ClearColumnSavePending(save);
          enqueue(focus);
          test.DrainAsyncRelightResults(1, false, false);
          const auto pass = stream.RetireUnownedColumnRecords(test, flow, focus, radius, 32, true);
          peak_visits = std::max(peak_visits, pass.retry_visited);
          retired += pass.retry_retired;
          peak_retries = std::max(peak_retries, retries.Size());
          peak_retry_bytes = std::max(peak_retry_bytes, retries.InspectStorage().requested);
          resident_preserved &= still_has(resident);
          newest_preserved &= still_has(focus);
          const bool saving = still_has(save);
          if (step < steps / 2)
            saving_preserved &= saving;
          else if (!saving && save_retired_at < 0)
            save_retired_at = step;
          never_computed &= test.AsyncRelight->GetInFlightCount() == 0;
        }
        const glm::ivec3 past_end(first + steps + radius, 0, route_z);
        test.SetSpawnPoint(origin(past_end, -40));
        for (int pass = 0; pass < 4; ++pass)
          retired += stream.RetireUnownedColumnRecords(test, flow, past_end, radius, 32, true).retry_retired;
        constexpr size_t fixture_ceiling = 2 * (radius + 1) + 6;
        auto &proof = report["relight_moving_retry_pressure"];
        proof = {{"steps", steps}, {"radius", radius}, {"submissions", 2 * steps + 4},
                 {"peak_retries", peak_retries}, {"peak_retry_bytes", peak_retry_bytes},
                 {"fixture_ceiling", fixture_ceiling}, {"resident_preserved", resident_preserved},
                 {"saving_preserved", saving_preserved}, {"newest_preserved", newest_preserved},
                 {"save_released_at", steps / 2}, {"save_retired_at", save_retired_at},
                 {"never_computed", never_computed}, {"remaining_after_route", retries.Size()},
                 {"peak_visits", peak_visits}, {"retired", retired}};
        require(resident_preserved && saving_preserved && newest_preserved && never_computed &&
                    peak_retries <= fixture_ceiling && save_retired_at < steps / 2 + 4 &&
                    save_retired_at >= steps / 2 && retries.Size() == 2 &&
                    peak_visits <= 32 && retired == 2 * steps + 2,
                "moving relight pressure retires only requests whose columns have no remaining owner");

        const auto catalog = test.BlockRegistry->GetDefinitionsCatalogSnapshot();
        const auto settled = [&](int y) {
          return test.BlockWorld.HasCompleteLightSamplingCalculation({resident.x, y, resident.z}, catalog);
        };
        const auto publish_one = [&] {
          credits.SetWorkSlotCap(1);
          test.DrainAsyncRelightResults(1, false, false);
          require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)), "retained moving relight completes");
          credits.SetWorkSlotCap(0);
          test.DrainAsyncRelightResults(1, false, false);
        };
        publish_one();
        const bool lower_first = settled(-3) && !settled(-2) && !settled(-1) && retries.Size() == 1;
        publish_one();
        const bool upper_second = settled(-3) && !settled(-2) && settled(-1) && retries.Empty();
        proof["lower_first"] = lower_first;
        proof["upper_second"] = upper_second;
        require(lower_first && upper_second && !test.HasPendingAsyncRelightWork(),
                "retirement preserves FIFO order of surviving independent signed bands");

        const glm::ivec3 sample(past_end.x + 2 * radius, -3, past_end.z);
        const auto epoch = test.MeshService->GetCache().GetCaptureStore().WorldEpoch();
        auto &demand = test.GetRenderDemandStore();
        demand.RequestLightSample(sample, epoch, test.GetStreamingFrameEpoch(), 2);
        const auto sample_pos = origin(sample, -48);
        test.EnqueueAsyncTerrainColumnRelight(sample_pos.x, sample_pos.z, -48, -33,
            true, true, true, true, "moving_retry_air_lease");
        test.DrainAsyncRelightResults(1, false, false);
        stream.RetireUnownedColumnRecords(test, flow, past_end, radius, 32, true);
        const bool lease_preserved = retries.Size() == 1;
        demand.Remove(sample);
        stream.RetireUnownedColumnRecords(test, flow, past_end, radius, 32, true);
        const bool released_lease_retired = retries.Empty();
        proof["air_lease_preserved"] = lease_preserved;
        proof["released_air_lease_retired"] = released_lease_retired;
        require(lease_preserved && released_lease_retired,
                "an independent AIR sample lease preserves its exact retry until released");
        require(test.TryAbandonTerrainForWorldReplace(), "retire moving relight pressure world");
      });
      if (flow_only) RunTerrainProbePhase([&] {
        UWorld test(nullptr, nullptr);
        test.ProceduralTemplate.MinHeight = -48;
        test.ProceduralTemplate.MaxHeight = -1;
        test.ProceduralTemplate.AsyncRelight = true;
        test.BlockWorld.SetVerticalProfile(test.ProceduralTemplate.GetVerticalProfile());
        test.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
        test.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
        auto full = settings;
        full.Lighting = LightingMode::Full;
        test.SetRenderSettings(full);

        constexpr auto limit = UWorld::kAsyncRelightRequestLimit;
        constexpr int attempts = 128, transfer_at = 48;
        const glm::ivec3 focus(-2, 0, -3);
        const glm::ivec2 boundary(-1, -3), startup(-2, -2);
        test.SetSpawnPoint({-24, -40, -40});
        test.BlockWorld.SetBlock({-24, -40, -40}, 8);
        test.BlockWorld.SetBlock({-8, -8, -40}, 8);
        test.BlockWorld.SetBlock({-24, -24, -24}, 8);
        auto &credits = UPipelineAdmission::Get();
        struct RestoreWorkLimit {
          size_t cap;
          ~RestoreWorkLimit() { UPipelineAdmission::Get().SetWorkSlotCap(cap); }
        } restore{credits.ReadReservations().work_slot_limit};
        credits.SetWorkSlotCap(0);
        const auto first_id = test.NextAsyncRelightJobId;
        int refused = 0;
        test.EnqueueAsyncTerrainColumnRelight(-24, -40, -48, -33, true, true,
                                              false, false, "retry_capacity_first");
        for (int i = 1; i < attempts; ++i)
        {
          if (i == transfer_at)
            test.DrainAsyncRelightResults(1, false, false);
          refused += !test.EnqueueAsyncTerrainColumnRelight((100 + i) * CHUNK_SIZE, -40, -48, -33,
                                                true, true, false, false, "retry_capacity_pressure");
        }
        const auto builder = test.AsyncRelight->InspectStorage();
        const size_t world_retries = test.DeferredRelightRetries.Size();
        const size_t bytes = builder.retry_storage.requested + test.DeferredRelightRetries.InspectStorage().requested;
        auto &fifo = *test.Persistence;
        const auto boundary_key = boundary * CHUNK_SIZE;
        fifo.EnqueueBoundaryDependencyRelight(test, boundary_key.x, boundary_key.y, -16, -1);
        const auto capture = [&] {
          test.AdvanceStreamingFrameEpoch();
          UFrameDeadline::Get().BeginFrame(5000);
          fifo.DrainTerrainColumnRelights(test, 1);
        };
        capture();
        const auto held = fifo.GetTerrainColumnRelightQueueInfo(boundary_key);
        const bool boundary_retained = held.in_deque && held.boundary_dependency &&
            held.min_world_y == -16 && held.max_world_y == -1;
        UWorldCooperativeSession cooperative;
        cooperative.Relight.ColumnRelightQueue = {startup};
        Progress progress;
        cooperative.HandlePhaseRelightColumns(test, progress, 1);
        const bool startup_retained = cooperative.Relight.ColumnRelightScheduledIndex == 0;
        const bool section_refused = !test.EnqueueAsyncChunkRelight({startup.x, -2, startup.y}, true, true, 1);
        const bool never_computed = test.AsyncRelight->GetInFlightCount() == 0;
        auto &proof = report["relight_retry_admission_capacity"];
        proof = {{"limit", limit}, {"attempts", attempts}, {"world_retries", world_retries},
                 {"builder_retries", builder.retries}, {"requested_bytes", bytes},
                 {"boundary_retained", boundary_retained}, {"startup_retained", startup_retained},
                 {"refused", refused}, {"section_refused", section_refused},
                 {"never_computed", never_computed}, {"ids_issued", test.NextAsyncRelightJobId - first_id}};
        require(world_retries == transfer_at && builder.retries == limit - transfer_at &&
                    test.NextAsyncRelightJobId - first_id == limit && boundary_retained &&
                    startup_retained && never_computed && section_refused && refused == attempts - limit,
                "relight admission leaves exact boundary and startup work with their producers at capacity");

        const glm::ivec3 edit(-100 * CHUNK_SIZE + 8, -40, -40);
        test.BlockWorld.SetBlock(edit, 8);
        const auto catalog = test.BlockRegistry->GetDefinitionsCatalogSnapshot();
        test.RelightPlayerEdit({edit}, -48);
        const bool edit_completed = test.BlockWorld.HasCompleteLightSamplingCalculation(
            UChunkManager::WorldToChunk(edit), catalog) && test.NextAsyncRelightJobId - first_id == limit;

        const auto publish_one = [&] {
          credits.SetWorkSlotCap(1);
          test.DrainAsyncRelightResults(1, false, false);
          require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)), "admitted relight completes");
          credits.SetWorkSlotCap(0);
          test.DrainAsyncRelightResults(1, false, false);
        };
        publish_one();
        const bool first_installed = test.BlockWorld.HasCompleteLightSamplingCalculation({focus.x, -3, focus.z}, catalog);
        const bool room_returned = test.HasAsyncRelightAdmissionRoom();
        capture();
        UColumnFlowExecutor flow;
        for (int pass = 0; pass < 8; ++pass)
          test.Streaming->RetireUnownedColumnRecords(test, flow, focus, 4, 32, true);
        test.DrainAsyncRelightResults(1, false, false);
        // A nearer first-mesh request may use the first freed slot.
        for (int pass = 0; pass < 4 && fifo.GetTerrainColumnRelightQueueInfo(boundary_key).in_deque; ++pass)
          capture();
        const auto handoff = fifo.GetTerrainColumnRelightQueueInfo(boundary_key);
        const bool boundary_admitted = !handoff.in_deque && !handoff.boundary_dependency;
        cooperative.HandlePhaseRelightColumns(test, progress, 1);
        const bool startup_admitted = cooperative.Relight.ColumnRelightScheduledIndex == 1;
        for (int pass = 0; pass < 6 && test.HasPendingAsyncRelightWork(); ++pass)
          publish_one();
        const bool exact_installed = test.BlockWorld.HasCompleteLightSamplingCalculation({boundary.x, -1, boundary.y}, catalog);
        const bool startup_installed = test.BlockWorld.GetLightCalculationState(
            {startup.x, -2, startup.y}, LightDomain::Sky, catalog) == LightCalculationState::Complete;
        const bool drained = !test.HasPendingAsyncRelightWork();
        proof["first_installed"] = first_installed;
        proof["room_returned"] = room_returned;
        proof["boundary_admitted"] = boundary_admitted;
        proof["boundary_installed"] = exact_installed;
        proof["startup_admitted"] = startup_admitted;
        proof["startup_installed"] = startup_installed;
        proof["edit_completed_synchronously"] = edit_completed;
        proof["drained"] = drained;
        require(first_installed && room_returned && boundary_admitted && exact_installed && startup_admitted &&
                    startup_installed && edit_completed && drained,
                "after room returns both relight producers hand off and finish their retained requests");
        require(test.TryAbandonTerrainForWorldReplace(), "retire relight capacity world");
      });
      if(flow_only) RunTerrainProbePhase([&] {
        struct MetadataPopulator final : IUChunkPopulator {
          ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override {
            ChunkPopulateResult result; result.coord=request.chunkCoord; result.token=request.token;
            result.discarded=true; return result;
          }
        } populator;
        auto owner=std::make_unique<UWorld>(nullptr,nullptr); auto &test=*owner;
        test.SetSpawnPoint({8,-40,8});
        test.ProceduralTemplate.MinHeight=-48; test.ProceduralTemplate.MaxHeight=-33;
        test.BlockWorld.SetVerticalProfile({-48,-33,-40});
        test.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
        test.BlockWorld.SetFluidDefinitions(definitions.get());
        test.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
        test.SetRenderSettings(settings);
        UColumnFlowExecutor flow; flow.BindDecideWorld(&test);
        auto &stream=*test.Streaming; auto &p=*test.Persistence;
        auto &records=test.GetColumnRecords();
        const auto epoch=test.MeshService->GetCache().GetCaptureStore().WorldEpoch();
        for(int n=0;n<100;++n) {
          ColumnWorkItem item{}; item.column={1000+n,0}; item.cy=-3;
          if(n%2==0) records.NoteFlowIntent(item,epoch);
          else flow.Scheduler().Enqueue(item);
          flow.SetColumnJobStage(test,item.column,ColumnJobStage::Meshing);
        }
        for(const int x : {0,1100,1101,1200,1201,1300,1301,1302})
          flow.SetColumnJobStage(test,{x,0},ColumnJobStage::Meshing);
        test.BlockWorld.SetBlock({1100*CHUNK_SIZE+8,-40,8},8);
        const glm::ivec3 air(1101,-3,0);
        auto frame=std::make_unique<UChunk>(air);
        UBinaryChunkSerializer codec;
        const auto decoded=codec.Deserialize(codec.Serialize(air,*frame,*test.BlockRegistry).bytes,air,*test.BlockRegistry);
        require(ApplyTerrainSliceLoad(test.BlockWorld,air,&decoded,nullptr,{{1101,0,0},0},0,false),
            "metadata AIR guard owns actual decoded geometry-free terrain");
        require(!test.BlockWorld.GetChunkManager().HasResidentGeometryColumn({1101,0,0}) &&
            test.BlockWorld.GetChunkManager().HasResidentTerrainColumn({1101,0,0}),"AIR has terrain ownership without geometry");
        // Indexed IO/light guards; physical IO ownership is separately proven
        // by the Q10 receipts. Generation below is a real queued request.
        p.PendingAsyncColumnLoadSlices.try_emplace({1200,0,0});
        p.PendingAsyncColumnSaveSlices.try_emplace({1201,0,0});
        p.RelightQueue.PendingTerrainColumnRelightKeys.insert({1300*CHUNK_SIZE,0});
        test.AsyncRelight=std::make_unique<UAsyncRelightBuilder>(1);
        RelightJobSpec owner_spec;
        owner_spec.job_id=1302;
        owner_spec.block_positions={{1302*CHUNK_SIZE+8,-40,8}};
        owner_spec.min_world_y=-48; owner_spec.max_world_y=-33;
        owner_spec.column_center_only=true;
        test.AsyncRelight->EnqueueJob(test.BlockWorld,owner_spec,*test.BlockRegistry);
        require(test.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
            test.AsyncRelight->GetCompletedSize()==1,"metadata light guard has real undelivered result");
        test.AsyncRelightColumnsInFlight[{1302,0}]=owner_spec.job_id;
        stream.ChunkScheduler=std::make_unique<UChunkLoadScheduler>(populator,stream.ChunkGenTokens);
        stream.ChunkScheduler->RequestLoad({1301,0,0},1,test.ProceduralTemplate);
        report["column_record_owner_preconditions"]={
            {"generation_pending",stream.ChunkScheduler->IsPending({1301,0,0})},
            {"async_light_active",test.IsAsyncRelightColumnInFlight({1302,0})}};
        require(stream.ChunkScheduler->IsPending({1301,0,0}) &&
            test.IsAsyncRelightColumnInFlight({1302,0}),"metadata owner guards are executable before retirement");
        struct RestoreFifoCap
        {
          int saved = URuntimeTuning::Get().RelightFifoSoftCap;
          ~RestoreFifoCap() { URuntimeTuning::Get().RelightFifoSoftCap = saved; }
        } restore_fifo_cap;
        URuntimeTuning::Get().RelightFifoSoftCap = 96;
        p.TrimFarRelightFifoFarthest({0, 0, 0}, 96);
        for (int x = 40; x < 56; ++x)
          p.EnqueueTerrainColumnRelight(x * CHUNK_SIZE, 0, false, -48, -33, "deferred_interest_pressure");
        constexpr int orphan_count = 96;
        constexpr int orphan_first_x = -1700;
        bool exact_orphans_created = true;
        for (int i = 0; i < orphan_count; ++i)
        {
          const glm::ivec2 column(orphan_first_x + i, -3);
          const glm::ivec2 key = column * CHUNK_SIZE;
          p.EnqueueBoundaryDependencyRelight(test, key.x, key.y, -48, -33);
          p.NoteVisibleFirstMeshRelight(key, -48, -33);
          if (i % 2 == 0)
            flow.SetColumnJobStage(test, column, ColumnJobStage::Meshing);
          const auto info = p.GetTerrainColumnRelightQueueInfo(key);
          exact_orphans_created = exact_orphans_created && info.deferred_far && !info.in_deque &&
              info.boundary_dependency && info.min_world_y == -48 && info.max_world_y == -33 &&
              (records.Find(column) != nullptr) == (i % 2 == 0);
        }
        for (int x = 40; x < 56; ++x)
          p.CancelTerrainColumnRelight({x * CHUNK_SIZE, 0});
        const std::array<int, 8> guarded_deferred{0, 1100, 1101, 1200, 1201, 1300, 1301, 1302};
        for (const int x : guarded_deferred)
          p.DeferFarRelightColumn({x, 0}, -48, -33, false, "deferred_interest_guard");
        require(exact_orphans_created && p.RelightQueue.DeferredFarRelightColumns.size() == orphan_count + guarded_deferred.size(),
                "interest retirement control contains signed boundary requests with and without column records");

        const auto zero_budget = stream.RetireUnownedColumnRecords(test, flow, {0, 0, 0}, 4, 0);
        const bool zero_budget_preserved = zero_budget.deferred_visited == 0 && zero_budget.visited == 0 &&
            p.RelightQueue.DeferredFarRelightColumns.size() == orphan_count + guarded_deferred.size();
        size_t most_deferred_retired = 0, most_deferred_visited = 0;
        size_t retired=0,max_visit=0;
        for(int n=0;n<8;++n) {
          const auto previous_deferred = p.RelightQueue.DeferredFarRelightColumns.size();
          const auto result=stream.RetireUnownedColumnRecords(test,flow,{0,0,0},4,10000);
          retired+=result.retired; max_visit=std::max(max_visit,result.visited);
          most_deferred_visited = std::max(most_deferred_visited, result.deferred_visited);
          most_deferred_retired = std::max(most_deferred_retired, previous_deferred - p.RelightQueue.DeferredFarRelightColumns.size());
        }
        size_t bare_deferred_left = 0, associated_records_left = 0, old_markers_left = 0;
        for (int i = 0; i < orphan_count; ++i)
        {
          const glm::ivec2 column(orphan_first_x + i, -3);
          const glm::ivec2 key = column * CHUNK_SIZE;
          bare_deferred_left += p.RelightQueue.DeferredFarRelightColumns.count(column);
          associated_records_left += records.Find(column) != nullptr;
          old_markers_left += p.RelightQueue.RelightMarkers.HasBoundary(key) +
              p.RelightQueue.RelightMarkers.FindBand(key, RelightBandKind::FirstMesh).has_value();
        }
        size_t guarded_count = 0;
        for (const int x : guarded_deferred)
          guarded_count += p.RelightQueue.DeferredFarRelightColumns.count({x, 0});
        bool orphans_gone=true,protected_kept=true;
        for(int n=0;n<100;++n) orphans_gone=orphans_gone && !records.Find({1000+n,0});
        for(const int x : {0,1100,1101,1200,1201,1300,1301,1302}) {
          const bool kept=records.Find({x,0})!=nullptr;
          report["column_record_owner_results"].push_back({{"column_x",x},{"kept",kept}});
          protected_kept=protected_kept && kept;
        }
        p.PendingAsyncColumnLoadSlices.erase({1200,0,0});
        p.PendingAsyncColumnSaveSlices.erase({1201,0,0});
        p.RelightQueue.PendingTerrainColumnRelightKeys.erase({1300*CHUNK_SIZE,0});
        test.AsyncRelightColumnsInFlight.erase({1302,0});
        require(test.AsyncRelight->DrainCompleted(1).size()==1,
            "metadata light owner releases its actual result");
        stream.ChunkScheduler->Cancel({1301,0,0});
        for(int n=0;n<4;++n) stream.RetireUnownedColumnRecords(test,flow,{0,0,0},4,32);
        size_t released_deferred_left = 0;
        for (const int x : {1200, 1201, 1300, 1301, 1302})
          released_deferred_left += p.RelightQueue.DeferredFarRelightColumns.count({x, 0});
        const glm::ivec2 reentered(orphan_first_x, -3);
        const glm::ivec2 reentered_key = reentered * CHUNK_SIZE;
        test.BlockWorld.SetBlock({reentered_key.x + 8, -40, reentered_key.y + 8}, 8);
        p.EnqueueBoundaryDependencyRelight(test, reentered_key.x, reentered_key.y, -48, -33);
        const auto fresh_band = p.GetTerrainColumnRelightQueueInfo(reentered_key);
        const bool reentered_exact = fresh_band.in_deque && !fresh_band.deferred_far &&
            fresh_band.boundary_dependency && fresh_band.min_world_y == -48 && fresh_band.max_world_y == -33;
        p.CancelTerrainColumnRelight(reentered_key);
        report["relight_deferred_interest_retirement"] = {{"staged", orphan_count},
            {"deferred_left", bare_deferred_left}, {"associated_records_left", associated_records_left},
            {"markers_left", old_markers_left}, {"protected_deferred", guarded_count},
            {"released_deferred_left", released_deferred_left}, {"max_retired_per_pass", most_deferred_retired},
            {"max_visited_per_pass", most_deferred_visited}, {"zero_budget_preserved", zero_budget_preserved},
            {"fresh_exact_reentry", reentered_exact}};
        require(bare_deferred_left == 0 && associated_records_left == 0 && old_markers_left == 0 &&
                    guarded_count == guarded_deferred.size() && released_deferred_left == 0 &&
                    most_deferred_retired > 0 && most_deferred_retired <= most_deferred_visited &&
                    most_deferred_visited <= 32 && zero_budget_preserved && reentered_exact,
                "old-interest deferred relight releases unowned bands and preserves live terrain owners");
        bool released_gone=true;
        for(const int x : {1200,1201,1300,1301,1302}) released_gone=released_gone && !records.Find({x,0});
        auto &fresh=records.GetOrCreate({1000,0});
        bool fresh_intent=true; for(const auto &item:fresh.flow_intent) fresh_intent=fresh_intent && !item.pending;
        const bool fresh_stage=records.GetFlowJobStage({1000,0})==ColumnJobStage::Absent;
        test.BlockWorld.SetBlock({1000*CHUNK_SIZE+8,-40,8},8);
        test.MeshService->RebuildChunkImmediate(test.BlockWorld,*test.BlockRegistry,{1000,-3,0});
        const bool current=test.HasCurrentChunkSlicePublication({1000,-3,0});
        report["column_record_interest_retirement"]={{"retired",retired},{"max_visited",max_visit},
            {"orphans_gone",orphans_gone},{"protected_owners_kept",protected_kept},
            {"released_owners_retired",released_gone},{"fresh_intent",fresh_intent},
            {"fresh_stage",fresh_stage},{"current_publication",current}};
        require(max_visit<=32 && orphans_gone && protected_kept && released_gone &&
            flow.Scheduler().LiveCount()==0 && fresh_intent && fresh_stage && current,
            "bounded interest retirement preserves live owners and fresh current reentry");

        p.ClearPendingRelights("relight_marker_retirement_control");
        const auto note_marker = [&](glm::ivec2 key, int kind)
        {
          switch (kind)
          {
            case 0: p.RelightQueue.RelightMarkers.EnsureBand(key, RelightBandKind::Queued, {-48, -33}); break;
            case 1: p.RelightQueue.RelightMarkers.EnsureBand(key, RelightBandKind::DrawGate, {-48, -33}); break;
            case 2: p.NoteVisibleFirstMeshRelight(key, -48, -33); break;
            case 3: p.RelightQueue.RelightMarkers.MarkBoundary(key); break;
          }
        };
        const auto count_markers = [&](glm::ivec2 key)
        {
          return p.RelightQueue.RelightMarkers.Count(key);
        };
        constexpr int marker_first_x = -2700;
        constexpr int marker_count = 96;
        for (int i = 0; i < marker_count; ++i)
        {
          const glm::ivec2 column(marker_first_x + i, 3);
          note_marker(column * CHUNK_SIZE, i % 4);
          if ((i / 4) % 2 == 0)
            flow.SetColumnJobStage(test, column, ColumnJobStage::Meshing);
        }
        const std::array<int, 5> guarded_markers{0, 1100, 1101, 1500, 1501};
        p.EnqueueTerrainColumnRelight(1500 * CHUNK_SIZE, 0, false, -48, -33, "marker_guard_fifo");
        auto &storage = test.GetChunkStorage();
        storage.MarkColumnSavePending({1501, 0, 0});
        for (const int x : guarded_markers)
          for (int kind = 0; kind < 4; ++kind)
            note_marker({x * CHUNK_SIZE, 0}, kind);
        const auto zero_marker_budget = stream.RetireUnownedColumnRecords(test, flow, {0, 0, 0}, 4, 0);
        bool single_budget_rotated = zero_marker_budget.marker_visited == 0;
        for (int kind = 0; kind < 4; ++kind)
        {
          const auto result = stream.RetireUnownedColumnRecords(test, flow, {0, 0, 0}, 4, 1);
          single_budget_rotated = single_budget_rotated && result.marker_visited == 1 &&
              count_markers(glm::ivec2(marker_first_x + kind, 3) * CHUNK_SIZE) == 0;
        }
        size_t max_markers_visited = 0;
        for (int pass = 0; pass < 12; ++pass)
        {
          const auto result = stream.RetireUnownedColumnRecords(test, flow, {0, 0, 0}, 4, 10000);
          max_markers_visited = std::max(max_markers_visited, result.marker_visited);
        }
        std::array<size_t, 4> marker_kinds_left{};
        size_t marker_records_left = 0;
        for (int i = 0; i < marker_count; ++i)
        {
          const glm::ivec2 column(marker_first_x + i, 3);
          marker_kinds_left[i % 4] += count_markers(column * CHUNK_SIZE);
          marker_records_left += records.Find(column) != nullptr;
        }
        size_t guarded_marker_count = 0;
        for (const int x : guarded_markers)
          guarded_marker_count += count_markers({x * CHUNK_SIZE, 0});
        storage.ClearColumnSavePending({1501, 0, 0});
        for (int pass = 0; pass < 4; ++pass)
          stream.RetireUnownedColumnRecords(test, flow, {0, 0, 0}, 4, 32);
        const auto released_markers_left = count_markers({1501 * CHUNK_SIZE, 0});
        report["relight_marker_interest_retirement"] = {{"staged", marker_count},
            {"marker_kinds_left", marker_kinds_left}, {"records_left", marker_records_left},
            {"guarded_markers", guarded_marker_count}, {"released_markers_left", released_markers_left},
            {"single_budget_rotated", single_budget_rotated}, {"max_visited_per_pass", max_markers_visited}};
        require(marker_kinds_left == std::array<size_t, 4>{} && marker_records_left == 0 &&
                    guarded_marker_count == 4 * guarded_markers.size() && released_markers_left == 0 &&
                    single_budget_rotated && max_markers_visited > 0 && max_markers_visited <= 32,
                "old-interest relight markers retire independently of deferred work and column records");

        p.ClearPendingRelights("relight_visible_reserve_marker_control");
        std::vector<glm::ivec2> reserved_blockers;
        for (int x = 20; x < 44; ++x)
        {
          require(p.EnqueueVisibleDrawGateRelight(x * CHUNK_SIZE, 0, -48, -33, {x, 0, 0}, 0, {}),
                  "visible reserve marker control fills the executable queue");
          reserved_blockers.emplace_back(x, 0);
        }
        const glm::ivec2 visible_column(6, -3);
        const glm::ivec2 visible_key = visible_column * CHUNK_SIZE;
        uint8_t visible_outcome = 0;
        const bool visible_reserved = p.EnqueueVisibleDrawGateRelight(visible_key.x, visible_key.y,
            -48, -33, {0, 0, 0}, 8, reserved_blockers, &visible_outcome);
        p.NoteVisibleFirstMeshRelight(visible_key, -48, -33);
        p.ClearVisibleFirstMeshRelightIfNotQueued(visible_key);
        for (int pass = 0; pass < 4; ++pass)
          stream.RetireUnownedColumnRecords(test, flow, {0, 0, 0}, 4, 32);
        const auto held_visible = p.GetTerrainColumnRelightQueueInfo(visible_key);
        const bool kept_visible = visible_reserved && visible_outcome == 9 && held_visible.deferred_visible &&
            !held_visible.in_deque && p.RelightQueue.RelightMarkers.FindBand(visible_key, RelightBandKind::FirstMesh).has_value();
        p.CancelTerrainColumnRelight(visible_key);
        const bool retired_visible = !p.GetTerrainColumnRelightQueueInfo(visible_key).deferred_visible &&
            count_markers(visible_key) == 0;
        report["relight_visible_reserve_marker"] = {{"outcome", visible_outcome},
            {"held_until_cancellation", kept_visible}, {"retired_on_cancellation", retired_visible}};
        require(kept_visible && retired_visible,
                "first mesh band remains owned by the visible reserve until cancellation");
        require(test.TryAbandonTerrainForWorldReplace(), "retire idle metadata world");

        constexpr int marker_radius = 8, new_marker_columns = 8, marker_steps = 96, release_hold_at = 32;
        constexpr int marker_visit_budget = 32, held_columns_count = 1;
        // Choose a lag that covers the current rows, one held column, and
        // the rows admitted while an expired column waits for its turn.
        constexpr int current_columns = new_marker_columns * (marker_radius + 1) + held_columns_count;
        constexpr int net_visits = marker_visit_budget - new_marker_columns;
        constexpr int visit_lag = (current_columns + net_visits - 1) / net_visits;
        constexpr int marker_column_limit = current_columns + new_marker_columns * (visit_lag - 1);
        const glm::ivec3 marker_hold(0, 0, 8);
        const glm::ivec2 marker_hold_key(0, marker_hold.z * CHUNK_SIZE);
        const auto empty_marker_storage = p.RelightQueue.RelightMarkers.GetAllocationSnapshot();
        storage.MarkColumnSavePending(marker_hold);
        for (int kind = 0; kind < 4; ++kind)
          note_marker(marker_hold_key, kind);
        size_t marker_peak = 0, first_marker_visits = 0, marker_visit_peak = 0;
        size_t marker_columns_peak = 0, marker_after_pass_bytes = 0, marker_before_pass_bytes = 0;
        int retired_hold_at = -1;
        bool marker_hold_preserved = true, marker_latest_preserved = true;
        for (int x = 0; x < marker_steps; ++x)
        {
          test.SetSpawnPoint({x * CHUNK_SIZE + 8, -40, 8});
          if (x == release_hold_at)
            storage.ClearColumnSavePending(marker_hold);
          for (int z = 0; z < new_marker_columns; ++z)
            for (int kind = 0; kind < 4; ++kind)
              note_marker(glm::ivec2(x, z) * CHUNK_SIZE, kind);
          marker_before_pass_bytes = std::max(marker_before_pass_bytes, p.GetTerrainRelightQueueSizes().marker_requested_bytes);
          const auto pass = stream.RetireUnownedColumnRecords(test, flow, {x, 0, 0}, marker_radius, marker_visit_budget);
          if (x == 0)
            first_marker_visits = pass.marker_visited;
          marker_visit_peak = std::max(marker_visit_peak, pass.marker_visited);
          const auto queues = p.GetTerrainRelightQueueSizes();
          marker_peak = std::max(marker_peak, queues.marker_entries);
          marker_columns_peak = std::max(marker_columns_peak, queues.marker_columns);
          marker_after_pass_bytes = std::max(marker_after_pass_bytes, queues.marker_requested_bytes);
          const auto held = count_markers(marker_hold_key);
          if (x < release_hold_at)
            marker_hold_preserved = marker_hold_preserved && held == 4;
          else if (held == 0 && retired_hold_at < 0)
            retired_hold_at = x;
          marker_latest_preserved = marker_latest_preserved &&
              count_markers(glm::ivec2(x, new_marker_columns - 1) * CHUNK_SIZE) == 4;
        }
        for (int x = marker_steps; x < marker_steps + marker_radius + marker_steps; ++x)
          stream.RetireUnownedColumnRecords(test, flow, {x, 0, 0}, marker_radius, 32);
        const bool marker_only_retired = p.GetTerrainRelightQueueSizes().marker_entries == 0 &&
            p.GetTerrainRelightQueueSizes().deferred_columns == 0 && records.Size() == 0;

        for (int kind = 0; kind < 4; ++kind)
          note_marker(marker_hold_key, kind);
        p.ClearVisibleFirstMeshRelightIfNotQueued(marker_hold_key);
        const bool removed_one_marker = count_markers(marker_hold_key) == 3 &&
            p.GetTerrainColumnRelightQueueInfo(marker_hold_key).boundary_dependency;
        const int removed_other_markers = p.CancelTerrainColumnRelight(marker_hold_key);
        note_marker(marker_hold_key, 2);
        const bool fresh_marker = count_markers(marker_hold_key) == 1;
        require(test.TryAbandonTerrainForWorldReplace(), "retire the moving marker fixture world");
        const bool retired_on_replacement = p.GetTerrainRelightQueueSizes().marker_entries == 0;
        const auto final_marker_storage = p.RelightQueue.RelightMarkers.GetAllocationSnapshot();
        const bool marker_storage_released = final_marker_storage.live_bytes == empty_marker_storage.live_bytes &&
            final_marker_storage.live_allocations == empty_marker_storage.live_allocations;
        report["moving_marker_retirement"] = {{"steps", marker_steps}, {"columns_per_step", new_marker_columns},
            {"radius", marker_radius}, {"markers_peak", marker_peak}, {"first_visits", first_marker_visits},
            {"max_visited", marker_visit_peak}, {"save_hold_preserved", marker_hold_preserved},
            {"save_hold_release_step", release_hold_at}, {"retired_during_ingress_at", retired_hold_at},
            {"newest_preserved", marker_latest_preserved}, {"marker_only_retired", marker_only_retired},
            {"removed_one_marker", removed_one_marker}, {"removed_other_markers", removed_other_markers},
            {"fresh_marker", fresh_marker}, {"retired_on_replacement", retired_on_replacement},
            {"columns_peak", marker_columns_peak}, {"column_limit", marker_column_limit}, {"visit_lag", visit_lag},
            {"allocator_after_pass_peak", marker_after_pass_bytes}, {"allocator_before_pass_peak", marker_before_pass_bytes},
            {"allocator_empty_bytes", empty_marker_storage.live_bytes},
            {"allocator_released", marker_storage_released}, {"inline_bytes", sizeof(UTerrainRelightMarkers)}};
        require(first_marker_visits == new_marker_columns + held_columns_count && marker_visit_peak <= marker_visit_budget &&
                    marker_columns_peak <= marker_column_limit && marker_hold_preserved &&
                    retired_hold_at >= release_hold_at && retired_hold_at < release_hold_at + visit_lag && marker_latest_preserved &&
                    marker_only_retired && removed_one_marker && removed_other_markers == 3 && fresh_marker &&
                    retired_on_replacement && marker_storage_released && marker_peak == 4 * marker_columns_peak,
                "moving marker retirement visits distinct columns and preserves exact marker lifetimes");

        auto moving_owner = std::make_unique<UWorld>(nullptr, nullptr);
        auto &moving = *moving_owner;
        moving.ProceduralTemplate.MinHeight = -48;
        moving.ProceduralTemplate.MaxHeight = 31;
        moving.BlockWorld.SetVerticalProfile(moving.ProceduralTemplate.GetVerticalProfile());
        moving.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
        auto moving_render = moving.GetRenderSettings();
        moving_render.Lighting = LightingMode::Full;
        moving_render.AsyncMeshing = false;
        moving.SetRenderSettings(moving_render);
        UColumnFlowExecutor moving_flow;
        auto &moving_stream = *moving.Streaming;
        auto &moving_persistence = *moving.Persistence;
        auto &moving_records = moving.GetColumnRecords();
        const auto empty_record_bytes = moving_records.GetAllocationSnapshot().live_bytes;
        constexpr int radius = 32, per_step = 32, steps = 96, release_at = 48;
        constexpr std::array<glm::ivec3, 3> held_columns{{{0, 0, 32}, {0, 0, 33}, {0, 0, 34}}};
        const auto save = held_columns[0], generation = held_columns[1], relight = held_columns[2];
        auto &moving_storage = moving.GetChunkStorage();
        moving_storage.MarkColumnSavePending(save);
        moving_stream.ChunkScheduler = std::make_unique<UChunkLoadScheduler>(populator, moving_stream.ChunkGenTokens);
        moving_stream.ChunkScheduler->RequestLoad(generation, 1, moving.ProceduralTemplate);
        moving.AsyncRelight = std::make_unique<UAsyncRelightBuilder>(1);
        RelightJobSpec spec;
        spec.job_id = 1;
        spec.block_positions = {{8, -40, relight.z * CHUNK_SIZE + 8}};
        spec.min_world_y = -48;
        spec.max_world_y = -33;
        spec.column_center_only = true;
        moving.AsyncRelight->EnqueueJob(moving.BlockWorld, spec, *moving.BlockRegistry);
        require(moving.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                    moving.AsyncRelight->GetCompletedSize() == 1,
                "moving retirement fixture has a completed light result to hold");
        moving.AsyncRelightColumnsInFlight[{relight.x, relight.z}] = spec.job_id;
        for (const auto column : held_columns)
        {
          moving_persistence.DeferFarRelightColumn({column.x, column.z}, -48, -33, true, "moving_retirement_hold");
          moving.NotePendingLightBeforeMesh(column, -48, -33, "moving_retirement_hold");
        }
        bool holds_preserved = true, newest_preserved = true;
        int holds_retired_at = -1;
        size_t deferred_peak = 0, pending_peak = 0, record_peak = 0, visits_peak = 0;
        const auto held_state = [&](glm::ivec3 column)
        {
          const glm::ivec2 key(column.x, column.z);
          return std::array<bool, 3>{moving_persistence.RelightQueue.DeferredFarRelightColumns.count(key) != 0,
              moving.IsPendingLightBeforeMesh(key), moving_records.Find(key) != nullptr};
        };
        for (int x = 0; x < steps; ++x)
        {
          moving.SetSpawnPoint({x * CHUNK_SIZE + 8, -40, 8});
          if (x == release_at)
          {
            moving_storage.ClearColumnSavePending(save);
            moving_stream.ChunkScheduler->Cancel(generation);
            require(moving.AsyncRelight->DrainCompleted(1).size() == 1, "release the held light result");
            moving.AsyncRelightColumnsInFlight.erase({relight.x, relight.z});
          }
          for (int z = 0; z < per_step; ++z)
          {
            moving_persistence.DeferFarRelightColumn({x, z - per_step}, -48, -33, false, "moving_retirement_ingress");
            moving.NotePendingLightBeforeMesh({x, 0, z}, -48, -33, "moving_retirement_ingress");
          }
          const auto pass = moving_stream.RetireUnownedColumnRecords(moving, moving_flow, {x, 0, 0}, radius, per_step);
          visits_peak = std::max({visits_peak, pass.visited, pass.deferred_visited});
          deferred_peak = std::max(deferred_peak, moving_persistence.RelightQueue.DeferredFarRelightColumns.size());
          pending_peak = std::max(pending_peak, moving.GetPendingLightBeforeMeshCount());
          record_peak = std::max(record_peak, moving_records.Size());
          newest_preserved = newest_preserved && moving_persistence.RelightQueue.DeferredFarRelightColumns.count({x, -per_step}) &&
              moving.IsPendingLightBeforeMesh({x, per_step - 1}) && moving_records.Find({x, per_step - 1});
          bool all_released = true;
          for (const auto column : held_columns)
          {
            const auto state = held_state(column);
            if (x < release_at)
              holds_preserved = holds_preserved && std::all_of(state.begin(), state.end(), [](bool kept) { return kept; });
            all_released = all_released && std::none_of(state.begin(), state.end(), [](bool kept) { return kept; });
          }
          if (x >= release_at && all_released && holds_retired_at < 0)
            holds_retired_at = x;
        }
        const auto record_end_bytes = moving_records.GetAllocationSnapshot().live_bytes;
        const auto record_end_count = moving_records.Size();
        const auto bytes_per_record = (record_end_bytes - empty_record_bytes) / record_end_count;
        for (int x = steps; x < steps + radius + 2 * steps; ++x)
          moving_stream.RetireUnownedColumnRecords(moving, moving_flow, {x, 0, 0}, radius, per_step);
        const bool fully_retired = moving_persistence.RelightQueue.DeferredFarRelightColumns.empty() &&
            moving_records.Size() == 0 && moving.PendingLightRepairScan.empty() &&
            moving_records.GetAllocationSnapshot().live_bytes == empty_record_bytes;
        const size_t fixture_ceiling = 2 * (radius + 1) * per_step + 2 * held_columns.size();
        report["moving_column_work_retirement"] = {{"steps", steps}, {"new_per_lane_per_step", per_step},
            {"radius", radius}, {"deferred_peak", deferred_peak}, {"pending_peak", pending_peak},
            {"record_peak", record_peak}, {"record_node_requested_bytes", bytes_per_record},
            {"fixture_ceiling", fixture_ceiling}, {"visits_peak", visits_peak},
            {"holds_preserved", holds_preserved}, {"owners_released_at", release_at},
            {"holds_retired_during_ingress_at", holds_retired_at},
            {"newest_preserved", newest_preserved}, {"fully_retired", fully_retired}};
        require(holds_preserved && newest_preserved && holds_retired_at >= release_at &&
                    visits_peak == per_step && deferred_peak <= fixture_ceiling &&
                    pending_peak <= fixture_ceiling && record_peak <= fixture_ceiling && fully_retired,
                "continuous column admissions preserve owner release and finite retirement turns");

        constexpr int pressure_radius = 4, pressure_steps = 128, history_rows = 16;
        const glm::ivec3 reading(0, 0, 35);
        moving_storage.MarkColumnSavePending(save);
        moving_persistence.PendingAsyncColumnLoadSlices.try_emplace(reading);
        moving_stream.ChunkScheduler->RequestLoad(generation, 1, moving.ProceduralTemplate);
        ++spec.job_id;
        moving.AsyncRelight->EnqueueJob(moving.BlockWorld, spec, *moving.BlockRegistry);
        require(moving.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                    moving.AsyncRelight->GetCompletedSize() == 1,
                "pressure fixture holds an actual relight completion");
        moving.AsyncRelightColumnsInFlight[{relight.x, relight.z}] = spec.job_id;
        const auto note_pressure_column = [&](glm::ivec2 column, int lane)
        {
          if (lane == 0)
            moving_persistence.DeferFarRelightColumn(column, -48, -33, false, "column_history_pressure");
          else if (lane == 1)
            moving.NotePendingLightBeforeMesh({column.x, 0, column.y}, -48, -33, "column_history_pressure");
          else
            moving_persistence.NoteVisibleFirstMeshRelight(column * CHUNK_SIZE, -48, -33);
        };
        const auto history_windows = [&]() {
          return std::array<ColumnHistoryWindow, 4>{
              moving_persistence.GetDeferredHistoryWindow(), moving.PendingLightHistoryWindow,
              moving_persistence.GetMarkerHistoryWindow(), moving_records.GetHistoryWindow()};
        };
        const auto history_live = [&]() {
          const auto queues = moving_persistence.GetTerrainRelightQueueSizes();
          return std::array<size_t, 4>{queues.deferred_columns, moving.GetPendingLightBeforeMeshCount(),
                                     queues.marker_columns, moving_records.Size()};
        };
        moving.ResetColumnHistoryWindows();
        const glm::ivec2 transient(-199, 128);
        for (int lane = 0; lane < 3; ++lane)
        {
          note_pressure_column(transient, lane);
          note_pressure_column(transient, lane);
        }
        moving_persistence.ClearDeferredFarRelightColumn(transient, "column_history_transient");
        moving.RetirePendingLightBeforeMesh(transient);
        moving_persistence.RetireTerrainRelightMarkers(transient);
        moving.ClearColumnEmergeState(transient);
        const auto transient_windows = history_windows();
        const auto transient_live = history_live();
        for (size_t lane = 0; lane < transient_windows.size(); ++lane)
        {
          const auto &window = transient_windows[lane];
          require(window.start == 0 && window.peak == 1 && window.admissions == 1 && transient_live[lane] == 0,
                  "history windows count transient distinct keys and coalesce repeated requests");
        }
        moving.ResetColumnHistoryWindows();
        const std::array<glm::ivec3, 4> pressure_holds{save, reading, generation, relight};
        for (const auto ground : pressure_holds)
          for (int lane = 0; lane < 3; ++lane)
            note_pressure_column({ground.x, ground.z}, lane);
        for (int n = 0; n < history_rows * per_step; ++n)
          for (int lane = 0; lane < 3; ++lane)
            note_pressure_column({-200 - n, 128 * (lane + 1)}, lane);

        size_t pressure_deferred_peak = 0, pressure_marker_peak = 0, pressure_record_peak = 0;
        size_t first_deferred = 0, first_markers = 0, first_records = 0, pressure_visit_peak = 0;
        size_t later_visit_peak = 0;
        size_t deferred_limit_peak = 0, related_limit_peak = 0;
        std::array<size_t, 4> window_peaks{}, later_window_peaks{}, later_admission_peaks{};
        double first_retirement_ms = 0.0, later_retirement_ms_peak = 0.0;
        bool longer_holds_preserved = true, latest_pressure_preserved = true, within_envelope = true;
        for (int x = 0; x < pressure_steps; ++x)
        {
          for (int z = 0; z < per_step; ++z)
            for (int lane = 0; lane < 3; ++lane)
              note_pressure_column({x, z == 0 ? lane : z + 128 * (lane + 1)}, lane);
          const auto windows = history_windows();
          const auto live = history_live();
          for (size_t lane = 0; lane < windows.size(); ++lane)
          {
            const auto &window = windows[lane];
            const size_t expected = x == 0 ? (history_rows + 1) * per_step + pressure_holds.size() : per_step;
            within_envelope = within_envelope && window.admissions == expected &&
                window.peak == live[lane] && window.peak == window.start + window.admissions;
            window_peaks[lane] = std::max(window_peaks[lane], window.peak);
            if (x != 0)
            {
              later_window_peaks[lane] = std::max(later_window_peaks[lane], window.peak);
              later_admission_peaks[lane] = std::max(later_admission_peaks[lane], window.admissions);
            }
          }
          const auto retirement_start = std::chrono::steady_clock::now();
          const auto pass = moving_stream.RetireUnownedColumnRecords(
              moving, moving_flow, {x, 0, 0}, pressure_radius, per_step, /*limit_history=*/true);
          const auto retirement_ms = std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - retirement_start).count();
          moving.ResetColumnHistoryWindows();
          const auto queues = moving_persistence.GetTerrainRelightQueueSizes();
          if (x == 0)
          {
            first_deferred = queues.deferred_columns;
            first_markers = queues.marker_columns;
            first_records = moving_records.Size();
            first_retirement_ms = retirement_ms;
          }
          else
            later_retirement_ms_peak = std::max(later_retirement_ms_peak, retirement_ms);
          pressure_deferred_peak = std::max(pressure_deferred_peak, queues.deferred_columns);
          pressure_marker_peak = std::max(pressure_marker_peak, queues.marker_columns);
          pressure_record_peak = std::max(pressure_record_peak, moving_records.Size());
          const size_t max_lane_visits = std::max({pass.deferred_visited, pass.marker_visited, pass.visited});
          pressure_visit_peak = std::max(pressure_visit_peak, max_lane_visits);
          if (x != 0)
            later_visit_peak = std::max(later_visit_peak, max_lane_visits);
          deferred_limit_peak = std::max(deferred_limit_peak, pass.deferred_limit);
          related_limit_peak = std::max(related_limit_peak, pass.related_limit);
          within_envelope = within_envelope && queues.deferred_columns <= pass.deferred_limit &&
              moving_records.Size() <= pass.related_limit && queues.marker_columns <= pass.related_limit &&
              moving.GetPendingLightBeforeMeshCount() <= moving_records.Size();
          for (const auto ground : pressure_holds)
          {
            const auto state = held_state(ground);
            longer_holds_preserved = longer_holds_preserved &&
                std::all_of(state.begin(), state.end(), [](bool kept) { return kept; }) &&
                moving_persistence.RelightQueue.RelightMarkers.Count({ground.x * CHUNK_SIZE, ground.z * CHUNK_SIZE}) == 1;
          }
          latest_pressure_preserved = latest_pressure_preserved &&
              moving_persistence.GetTerrainColumnRelightQueueInfo({x * CHUNK_SIZE, 0}).deferred_far &&
              moving.IsPendingLightBeforeMesh({x, 1}) &&
              moving_persistence.RelightQueue.RelightMarkers.Count({x * CHUNK_SIZE, 2 * CHUNK_SIZE}) == 1;
        }
        moving_storage.ClearColumnSavePending(save);
        moving_persistence.PendingAsyncColumnLoadSlices.erase(reading);
        moving_stream.ChunkScheduler->Cancel(generation);
        require(moving.AsyncRelight->DrainCompleted(1).size() == 1, "release the pressure fixture relight completion");
        moving.AsyncRelightColumnsInFlight.erase({relight.x, relight.z});
        for (int x = pressure_steps; x < 2 * pressure_steps; ++x)
          moving_stream.RetireUnownedColumnRecords(moving, moving_flow, {x, 0, 0}, pressure_radius, per_step);
        const auto retired_queues = moving_persistence.GetTerrainRelightQueueSizes();
        const bool pressure_fully_retired = retired_queues.deferred_columns == 0 &&
            retired_queues.marker_columns == 0 && moving_records.Size() == 0 &&
            moving.PendingLightRepairScan.empty();
        report["column_history_pressure"] = {{"steps", pressure_steps}, {"per_step", per_step},
            {"first_deferred", first_deferred}, {"first_markers", first_markers}, {"first_records", first_records},
            {"deferred_peak", pressure_deferred_peak}, {"marker_peak", pressure_marker_peak},
            {"record_peak", pressure_record_peak}, {"max_visited", pressure_visit_peak},
            {"max_visited_after_first", later_visit_peak},
            {"window_lanes", {"deferred", "pending", "markers", "records"}},
            {"window_peaks", window_peaks}, {"window_peaks_after_first", later_window_peaks},
            {"window_admission_peaks_after_first", later_admission_peaks},
            {"transient_distinct_key_per_lane", true}, {"first_retirement_ms", first_retirement_ms},
            {"peak_retirement_ms_after_first", later_retirement_ms_peak},
            {"record_store_inline_bytes", sizeof(UColumnRecordStore)},
            {"marker_store_inline_bytes", sizeof(UTerrainRelightMarkers)},
            {"deferred_limit_peak", deferred_limit_peak}, {"related_limit_peak", related_limit_peak},
            {"within_envelope", within_envelope},
            {"holds_preserved", longer_holds_preserved}, {"latest_preserved", latest_pressure_preserved},
            {"fully_retired", pressure_fully_retired}};
        require(pressure_deferred_peak <= 128 && pressure_marker_peak <= 256 && pressure_record_peak <= 256 &&
                    pressure_visit_peak > per_step && within_envelope &&
                    longer_holds_preserved && latest_pressure_preserved && pressure_fully_retired,
                "the retained-history envelope preserves long-lived owners when arrivals match the normal visits");
      });
      if(flow_only) report["cases"].push_back({{"kind","flow_signed_publication"},{"status","PASS"}});
      else if(face_only) report["cases"].push_back({{"kind","face_repair_lifecycle"},{"status","PASS"}});
      else report["cases"].push_back({{"kind","flat_section_publication"},{"status","PASS"},
          {"physical_certificate_absent",true},{"actual_publication_recovers",true},
          {"geometry_mutation_rejected",true},{"replacement_without_relight",true}});
      report["status"] = diagnostics_ok ? "PASS" : "FAIL";
      std::ofstream(root/"report.json") << report.dump(2) << '\n';
      return;


    }
    // S4.01: section physical truth versus surviving coarse column state.
    {
      UGpuGreedyMesher gpu_mesher;
      UWorld world(nullptr,nullptr);
      world.ProceduralTemplate.MinHeight=-48;
      world.ProceduralTemplate.MaxHeight=-33;
      world.ProceduralTemplate.SeaLevel=-40;
      world.BlockWorld.SetVerticalProfile({-48,-33,-40});
      (void)world.GetLightingPipeline();
      auto definitions=std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone,torch;
      stone.Physics=BlockPhysicsProfile::Solid(); stone.Name="stone";
      torch.Render.Style=BlockRenderStyle::Cross; torch.Name="torch"; torch.Lighting.Emission=14;
      definitions->ReplaceAll({{8,stone},{50,torch}},{{"stone",8},{"torch",50}});
      world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
      const glm::ivec3 coord(0,-3,0);
      const auto populate=[&] {
        for(int x=0;x<16;++x) for(int z=0;z<16;++z) world.BlockWorld.SetBlock({x,-48,z},8);
        world.BlockWorld.SetBlock({8,-40,8},50);
      };
      const auto settle=[&] {
        RelightJobSpec spec; spec.min_world_y=-48; spec.max_world_y=-33;
        auto snapshot=UChunkRelightSnapshot::CaptureSections(world.BlockWorld,spec,{coord});
        snapshot.SetInputCatalog(world.BlockRegistry->GetDefinitionsCatalogSnapshot());
        const auto result=snapshot.Compute(*world.BlockRegistry);
        require(result.inputs_complete && result.chunks.size()==1,"section owner fixture complete calculation");
        InstallComputedLight(world.BlockWorld,result.chunks[0],true,true);
        require(world.BlockWorld.RecordLightCalculation(result,
                    world.BlockRegistry->GetDefinitionsCatalogSnapshot())==1,
                "section owner fixture records physical certificate");
        world.NoteChunkSliceLightCalculationSettled(coord);
      };
      populate(); settle();
      world.SetColumnEmergeState({0,0,0},ColumnEmergeState::LitReady);
      require(world.HasCurrentColumnLightCoverage({0,0},-48,-33) &&
                  world.HasCurrentChunkSliceLightSettlement(coord) && world.IsColumnLitReady({0,0,0}),
              "section owner positive ready precondition");
      world.BlockWorld.SetBlock({2,-40,2},8);
      report["section_owner_checkpoint"]={
          {"physical",world.HasCurrentColumnLightCoverage({0,0},-48,-33)},
          {"section_settlement",world.HasCurrentChunkSliceLightSettlement(coord)},
          {"column_ready",world.IsColumnLitReady({0,0,0})},
          {"coarse_state",static_cast<int>(world.GetColumnEmergeState({0,0,0}))},
          {"pending",world.IsPendingLightBeforeMesh({0,0})}};
      require(!world.HasCurrentColumnLightCoverage({0,0},-48,-33) &&
                  !world.HasCurrentChunkSliceLightSettlement(coord) && !world.IsColumnLitReady({0,0,0}),
              "coarse column cannot certify geometry-invalidated section");
      UColumnFlowExecutor section_executor;
      section_executor.BindDecideWorld(&world);
      section_executor.SyncColumnJobStageFromWorld(world,{0,0});
      report["section_owner_job_stage_checkpoint"]={
          {"stage",ColumnJobStageName(section_executor.GetColumnJobStage({0,0}))},
          {"pending_light",world.GetColumnRecords().GetOrCreate({0,0}).pending_light},
          {"physical",world.HasCurrentColumnLightCoverage({0,0},-48,-33)}};
      require(world.GetColumnRecords().GetOrCreate({0,0}).pending_light &&
                  section_executor.GetColumnJobStage({0,0})==ColumnJobStage::PendingLight,
              "executor retains uncertified section light debt without queue metadata");
      settle();
      require(world.IsColumnLitReady({0,0,0}),"section owner recompute restores aggregate");
      section_executor.SyncColumnJobStageFromWorld(world,{0,0});
      require(!world.GetColumnRecords().GetOrCreate({0,0}).pending_light &&
                  section_executor.GetColumnJobStage({0,0})!=ColumnJobStage::PendingLight,
              "executor clears physical light debt after current calculation");
      const auto previous_incarnation=world.BlockWorld.GetChunkManager().GetChunk(coord)->GetIncarnation();
      world.BlockWorld.GetChunkManager().RemoveChunk(coord);
      populate(); world.BlockWorld.SetBlock({2,-40,2},8);
      require(world.BlockWorld.GetChunkManager().GetChunk(coord)->GetIncarnation()!=previous_incarnation &&
                  !world.HasCurrentChunkSliceLightSettlement(coord) && !world.IsColumnLitReady({0,0,0}),
              "old section incarnation cannot confirm replacement aggregate");
      settle();
      const auto revision=world.BlockWorld.GetChunkManager().GetChunk(coord)->GetLightFieldRevision();
      world.NoteChunkSliceLightCalculationSettled(coord);
      world.NoteChunkSliceLightCalculationSettled(coord);
      require(world.IsColumnLitReady({0,0,0}) &&
                  world.BlockWorld.GetChunkManager().GetChunk(coord)->GetLightFieldRevision()==revision,
              "repeated settlement preserves current field identity");
      require(!world.IsColumnLitReady({7,0,7}),"unknown coarse Empty is not physical readiness");
      // An unfinished different slice must not reopen an already-current band.
      world.ProceduralTemplate.MaxHeight=-17;
      auto wider=world.BlockWorld.GetVerticalProfile(); wider.MaxY=-17;
      world.BlockWorld.SetVerticalProfile(wider);
      world.BlockWorld.SetBlock({4,-24,4},8);
      settle();
      require(world.HasCurrentColumnLightCoverage({0,0},-48,-33) &&
                  !world.IsColumnLitReady({0,0,0}),
              "section owner mixed-band precondition");
      require(!world.Persistence->TryEnqueueTerrainColumnRelight(world,0,0,false,-48,-33) &&
                  !world.IsTerrainColumnRelightQueued({0,0}),
              "current band is not requeued because a different slice is unfinished");
      world.SetColumnEmergeState({0,0,0},ColumnEmergeState::Meshing);
      const bool promoted=UChunkEmergeCoordinator::TryPromoteLitColumn(world,{0,0},section_executor);
      report["section_owner_publication_checkpoint"]={
          {"lower_current",world.HasCurrentColumnLightCoverage({0,0},-48,-33)},
          {"upper_current",world.HasCurrentColumnLightCoverage({0,0},-32,-17)},
          {"pending",world.IsPendingLightBeforeMesh({0,0})},
          {"promoted",promoted},
          {"coarse_state",static_cast<int>(world.GetColumnEmergeState({0,0,0}))},
          {"stage",ColumnJobStageName(section_executor.GetColumnJobStage({0,0}))}};
      require(!promoted && world.GetColumnEmergeState({0,0,0})!=ColumnEmergeState::RenderReady,
              "lit publication cannot promote column with uncertified sibling");
      world.SetColumnEmergeState({0,0,0},ColumnEmergeState::LitReady);
      require(!UChunkEmergeCoordinator::TryPromoteLitColumn(world,{0,0},section_executor),
              "coarse LitReady also cannot bypass uncertified sibling");
      RelightJobSpec all_bands;
      all_bands.min_world_y=-48; all_bands.max_world_y=-17;
      auto full_snapshot=UChunkRelightSnapshot::CaptureSections(
          world.BlockWorld,all_bands,{coord,{0,-2,0}});
      full_snapshot.SetInputCatalog(world.BlockRegistry->GetDefinitionsCatalogSnapshot());
      const auto full_result=full_snapshot.Compute(*world.BlockRegistry);
      require(full_result.inputs_complete && full_result.chunks.size()==2,
              "publication aggregate full-column calculation precondition");
      for(const auto &chunk:full_result.chunks)
        InstallComputedLight(world.BlockWorld,chunk,true,true);
      require(world.BlockWorld.RecordLightCalculation(full_result,
                  world.BlockRegistry->GetDefinitionsCatalogSnapshot())==2,
              "publication aggregate records both section certificates");
      world.NoteChunkSliceLightCalculationSettled(coord);
      world.NoteChunkSliceLightCalculationSettled({0,-2,0});
      require(world.IsColumnLitReady({0,0,0}),
              "full calculation restores the current column light aggregate");
      world.ClearColumnEmergeState({0,0});
      require(world.GetColumnEmergeState({0,0,0})==ColumnEmergeState::Empty,
              "completion fixture starts without surviving column metadata");
      report["section_owner_completion_checkpoint"]={
          {"coarse_state",static_cast<int>(world.GetColumnEmergeState({0,0,0}))},
          {"draw_permission",world.GetColumnRenderableState({0,0}).draw_ok},
          {"column_complete",world.IsColumnRenderReady({0,0,0})},
          {"light_current",world.IsColumnLitReady({0,0,0})},
          {"lower_publications",world.GetMeshService().GetCache().GetPublishCount(coord)},
          {"upper_publications",world.GetMeshService().GetCache().GetPublishCount({0,-2,0})}};
      require(!world.IsColumnRenderReady({0,0,0}),
              "draw permission cannot certify missing section publications");
      require(!UChunkEmergeCoordinator::TryPromoteLitColumn(world,{0,0},section_executor),
              "light-ready notification alone cannot certify missing geometry");
      auto &mesh=world.GetMeshService();
      auto &cache=mesh.GetCache();
      SectionRenderLightBindings bindings;
      const auto source_light=world.BlockWorld.CaptureRenderLightSnapshot(coord);
      require(source_light && bindings.BeginWorld(cache.GetCaptureStore().WorldEpoch(),
                  source_light->GeometryInputs().world_geometry_identity,16,
                  8u*SectionLightVolume::CellCount,8),
              "completion fixture initializes actual GPU light resource owner");
      RenderSettings settings;
      settings.AsyncMeshing=false; settings.GpuPackedMeshing=false;
      settings.FrustumCulling=false;
      mesh.SetRenderSettings(settings);
      cache.SetPrepareRenderLightFn([&](uint64_t epoch,
          const SectionGeometryRenderInputs &geometry,const SectionRenderLightSnapshot &light) {
        auto prepared=bindings.Prepare(epoch,geometry,light);
        report["section_owner_resource_prepares"].push_back({{"cy",geometry.coord.y},
            {"geometry_matches",light.MatchesGeometry(geometry)},
            {"field_revision",light.FieldRevision()},{"prepared",static_cast<bool>(prepared)}});
        return prepared;
      });
      int callbacks=0, promotions=0;
      mesh.SetOnLitDrawableCommittedFn([&](glm::ivec3) {
        ++callbacks;
        // Same event bookkeeping as the registered emerge callback, before
        // its production promotion owner checks the complete column.
        world.GetColumnRecords().GetOrCreate({0,0}).visual_obligation=
            VisualObligation::LitDrawable;
        if(UChunkEmergeCoordinator::TryPromoteLitColumn(world,{0,0},section_executor))
          ++promotions;
      });
      const auto checkpoint=[&](const char *phase) {
        Json sections=Json::array();
        for(const auto c:std::array<glm::ivec3,2>{coord,glm::ivec3(0,-2,0)}) {
          const auto published=cache.GetMeshPublishRevs(c);
          sections.push_back({{"cy",c.y},{"publications",cache.GetPublishCount(c)},
              {"drawable",mesh.HasDrawableGreedyMesh(c)},
              {"published_draw",cache.HasPublishedSectionDraw(c)},
              {"publication_current",world.HasCurrentChunkSlicePublication(c)},
              {"satisfying",mesh.HasMeshSatisfyingColumnReady(c)},
              {"inputs_current",cache.IsPublishedMeshCurrentForInputs(c,world.BlockWorld)},
              {"no_surface",world.HasCurrentNoSurfaceProof(c)},
              {"dirty",mesh.IsChunkMeshDirty(c)},{"inflight",mesh.HasInflightMeshBuild(c)},
              {"gpu_pending",mesh.IsPendingGpuApply(c)},{"extract",mesh.IsGpuExtractInFlight(c)},
              {"capture",cache.HasPendingCaptureWork(c)},
              {"mesh_revision",mesh.GetChunkMeshRevision(c)},
              {"published_geometry",published.geom_rev},{"published_light",published.light_rev}});
        }
        report["section_owner_completion_steps"].push_back({{"phase",phase},
            {"terrain_complete",world.IsTerrainColumnCompleteFast({0,0,0})},
            {"light_current",world.IsColumnLitReady({0,0,0})},
            {"complete",world.IsColumnRenderReady({0,0,0})},
            {"presentation_publication_debt",world.SampleRequiredPresentationCoverage().publication_unready_sections},
            {"draw_permission",world.GetColumnRenderableState({0,0}).draw_ok},
            {"callbacks",callbacks},{"promotions",promotions},{"sections",sections}});
      };
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      checkpoint("lower_only");
      require(cache.GetPublishCount(coord)>0 && mesh.HasDrawableGreedyMesh(coord) &&
                  cache.GetPublishedRenderLightBinding(coord) && callbacks==1 && promotions==0 &&
                  world.GetColumnRenderableState({0,0}).draw_ok && !world.IsColumnRenderReady({0,0,0}),
              "actual partial publication may draw but cannot complete column");
      section_executor.SyncColumnJobStageFromWorld(world,{0,0});
      require(section_executor.GetColumnJobStage({0,0})!=ColumnJobStage::RenderReady,
              "executor cannot credit partial draw permission as completion");
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,{0,-2,0});
      checkpoint("both_published");
      require(cache.GetPublishCount({0,-2,0})>0 && mesh.HasDrawableGreedyMesh({0,-2,0}) &&
                  callbacks==2 && promotions==1 && world.IsColumnRenderReady({0,0,0}),
              "actual complete publications promote through real cache callback");
      section_executor.SyncColumnJobStageFromWorld(world,{0,0});
      require(section_executor.GetColumnJobStage({0,0})==ColumnJobStage::RenderReady,
              "actual current CPU publications project RenderReady without GPU identity");
      const auto predecessor=cache.GetPublishedRenderLightBinding(coord);
      const auto old_publication=cache.GetPublishCount(coord);
      world.BlockWorld.SetBlock({3,-40,3},8);
      checkpoint("retained_stale");
      require(cache.GetPublishCount(coord)==old_publication &&
                  cache.GetPublishedRenderLightBinding(coord)==predecessor && predecessor->IsLive() &&
                  world.GetColumnRenderableState({0,0}).draw_ok && !world.IsColumnRenderReady({0,0,0}),
              "retained drawable cannot certify current completion after geometry mutation");
      const auto settle_all=[&] {
        auto current=UChunkRelightSnapshot::CaptureSections(world.BlockWorld,all_bands,{coord,{0,-2,0}});
        current.SetInputCatalog(world.BlockRegistry->GetDefinitionsCatalogSnapshot());
        const auto result=current.Compute(*world.BlockRegistry);
        require(result.inputs_complete && result.chunks.size()==2,"completion successor calculation");
        for(const auto &chunk:result.chunks) InstallComputedLight(world.BlockWorld,chunk,true,true);
        require(world.BlockWorld.RecordLightCalculation(result,
                    world.BlockRegistry->GetDefinitionsCatalogSnapshot())==2,
                "completion successor physical certificates");
        world.NoteChunkSliceLightCalculationSettled(coord);
        world.NoteChunkSliceLightCalculationSettled({0,-2,0});
      };
      settle_all();
      checkpoint("light_only_successor");
      require(world.IsColumnLitReady({0,0,0}) && !world.IsColumnRenderReady({0,0,0}),
              "current light alone cannot certify old geometry publication");
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,{0,-2,0});
      checkpoint("current_successor");
      require(world.IsColumnRenderReady({0,0,0}) && cache.GetPublishCount(coord)>old_publication,
              "current replacement publications restore completion");
      world.BlockWorld.SetBlock({4,-24,4},BLOCK_AIR);
      settle_all();
      checkpoint("no_surface_with_old_drawable");
      require(world.HasCurrentNoSurfaceProof({0,-2,0}) &&
                  mesh.HasDrawableGreedyMesh({0,-2,0}) && !world.IsColumnRenderReady({0,0,0}),
              "no-surface proof cannot retire old drawable publication");
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,{0,-2,0});
      checkpoint("no_surface_retired");
      require(!mesh.HasDrawableGreedyMesh({0,-2,0}) && world.IsColumnRenderReady({0,0,0}) &&
                  !world.IsColumnRenderReady({7,0,7}),
              "actual no-surface retirement completes column while Unknown stays incomplete");
      const auto upper_cross_count=[&] {
        cache.UpdateVisibleInstances(Frustum{},glm::mat4(1),glm::vec3(8,-24,8));
        size_t count=0;
        for(const auto &batch:cache.GetCrossBatches())
          for(const auto &instance:batch.instances)
            if(UChunkManager::WorldToChunk(glm::ivec3(glm::floor(instance.center)))==glm::ivec3(0,-2,0))
              ++count;
        return count;
      };
      world.BlockWorld.SetBlock({4,-24,4},50);
      settle_all();
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,{0,-2,0});
      checkpoint("cross_published");
      require(upper_cross_count()==1 && cache.GetPublishedRenderLightBinding({0,-2,0}) &&
                  world.IsColumnRenderReady({0,0,0}),
              "cross retirement fixture owns one actual current published instance");
      world.BlockWorld.SetBlock({4,-24,4},BLOCK_AIR);
      settle_all();
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      const auto retained_cross=upper_cross_count();
      checkpoint("cross_retained_after_air");
      report["section_owner_cross_checkpoint"]={
          {"retained_cross",retained_cross},
          {"no_surface",world.HasCurrentNoSurfaceProof({0,-2,0})},
          {"greedy_drawable",mesh.HasDrawableGreedyMesh({0,-2,0})},
          {"presentation_publication_debt",world.SampleRequiredPresentationCoverage().publication_unready_sections},
          {"column_complete",world.IsColumnRenderReady({0,0,0})}};
      require(retained_cross==1 && world.HasCurrentNoSurfaceProof({0,-2,0}) &&
                  cache.HasPublishedSectionDraw({0,-2,0}) &&
                  world.SampleRequiredPresentationCoverage().publication_unready_sections==1 &&
                  !world.HasCurrentChunkSlicePublication({0,-2,0}) && !world.IsColumnRenderReady({0,0,0}),
              "no-surface completion cannot ignore retained cross instances");
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,{0,-2,0});
      checkpoint("cross_retired");
      require(upper_cross_count()==0 && !cache.HasPublishedSectionDraw({0,-2,0}) &&
                  world.SampleRequiredPresentationCoverage().publication_unready_sections==0 &&
                  world.HasCurrentChunkSlicePublication({0,-2,0}) && world.IsColumnRenderReady({0,0,0}),
              "actual cross retirement restores completion");
      // H7: actual worker -> deferred GPU apply -> packed publication. The
      // registered production drain is withheld, never a synthetic queue flag.
      struct DeadlineRestore {
        UFrameDeadline previous=UFrameDeadline::Get();
        ~DeadlineRestore() { UFrameDeadline::Get()=previous; }
      } restore_deadline;
      UFrameDeadline::Get().BeginFrame(5000);
      const glm::ivec3 gpu_target(0,-2,0);
      world.BlockWorld.SetBlock({4,-24,4},8);
      settle_all();
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      settings.AsyncMeshing=true; settings.GpuPackedMeshing=true;
      mesh.SetRenderSettings(settings);
      mesh.SetMesherBackend(&gpu_mesher);
      mesh.SetMeshRebuildFocus({0,0,0},4,1);
      mesh.SetMeshSnapshotBudgetMs(1000);
      mesh.SetMeshEmergeTotalBudgetMs(1000);
      auto *gpu_pipeline=cache.GetGpuMeshPipeline();
      report["section_owner_gpu_context"]={{"version",GetActiveRenderBackendCaps().GlVersion},
          {"renderer",GetActiveRenderBackendCaps().GlRenderer},
          {"pipeline_ready",gpu_pipeline && gpu_pipeline->IsReady()}};
      require(gpu_pipeline && gpu_pipeline->IsReady(),"actual GPU mesh pipeline initializes on app context");
      cache.MarkDirtyPriority(gpu_target);
      const auto gpu_revision=cache.GetChunkMeshRevision(gpu_target);
      cache.PrefetchMeshCapture(world.BlockWorld,gpu_target,world.BlockRegistry.get());
      const auto capture_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
      bool captured=false;
      do {
        cache.PumpCaptureWorkerCommits(&world.BlockWorld,world.BlockRegistry.get());
        captured=cache.GetCaptureStore().TryGet(world.BlockWorld,gpu_target,gpu_revision).has_value();
        if(!captured) std::this_thread::yield();
      } while(!captured && std::chrono::steady_clock::now()<capture_deadline);
      checkpoint("gpu_capture_ready");
      require(captured,"actual GPU target capture completes within bounded wait");
      const auto scheduled=cache.RebuildDirtyChunksWithStats(
          world.BlockWorld,*world.BlockRegistry,0,1,false,0,1000,true);
      report["section_owner_gpu_schedule"]={{"scheduled",scheduled.Scheduled},
          {"skip_pipeline",cache.GetLastMeshDirtyScheduleSkipPipelineN()},
          {"skip_snapshot",cache.GetLastMeshDirtyScheduleSkipSnapshotN()},
          {"skip_other",cache.GetLastMeshDirtyScheduleSkipOtherN()}};
      require(scheduled.Scheduled==1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
              "one actual GPU-eligible mesh worker job completes");
      mesh.DrainAsyncMeshResults(world.BlockWorld,*world.BlockRegistry,1);
      section_executor.SyncColumnJobStageFromWorld(world,{0,0});
      checkpoint("gpu_queued");
      report["section_owner_gpu_pending"]={{"queued",cache.GetPendingGpuQueuedCount()},
          {"pending",cache.IsPendingGpuApply(gpu_target)},
          {"extract",cache.IsGpuExtractInFlight(gpu_target)},
          {"cpu_worker",cache.HasCpuMeshBuildInFlight(gpu_target)},
          {"column_complete",world.IsColumnRenderReady({0,0,0})},
          {"section_current",world.HasCurrentChunkSlicePublication(gpu_target)}};
      report["section_owner_gpu_pending"]["job_stage"]=
          ColumnJobStageName(section_executor.GetColumnJobStage({0,0}));
      require(cache.GetPendingGpuQueuedCount()==1 && cache.IsPendingGpuApply(gpu_target) &&
                  section_executor.GetColumnJobStage({0,0})==ColumnJobStage::GpuPending &&
                  !world.HasCurrentChunkSlicePublication(gpu_target) && !world.IsColumnRenderReady({0,0,0}) &&
                  !UChunkEmergeCoordinator::TryPromoteLitColumn(world,{0,0},section_executor),
              "actual queued GPU publication cannot certify completion");
      for(int pass=0;pass<16 && (cache.GetPendingGpuAppliesCount() ||
                               cache.IsGeometryAwaitingLight(gpu_target));++pass) {
        glFinish();
        bindings.CollectRetired();
        cache.DrainPendingGpuMeshes(world.BlockWorld,*world.BlockRegistry,1,1000);
        glFinish();
        report["section_owner_gpu_owner_steps"].push_back({{"pass",pass},
            {"gpu_pending",cache.GetPendingGpuAppliesCount()},
            {"awaiting_field",cache.IsGeometryAwaitingLight(gpu_target)},
            {"field_settled",world.HasCurrentChunkSliceLightSettlement(gpu_target)},
            {"kick",cache.GetLastGpuKickN()},{"finish",cache.GetLastGpuFinishN()}});
      }
      checkpoint("gpu_published");
      const auto *gpu_slot=gpu_pipeline->GetAllocator().GetSlot(gpu_target);
      report["section_owner_gpu_result"]={{"pending",cache.GetPendingGpuAppliesCount()},
          {"kick",cache.GetLastGpuKickN()},{"finish",cache.GetLastGpuFinishN()},
          {"quads",gpu_slot ? gpu_slot->QuadCount : 0},
          {"residency",cache.QueryLiveGpuResidencyToken(gpu_target)},
          {"column_complete",world.IsColumnRenderReady({0,0,0})}};
      require(cache.GetPendingGpuAppliesCount()==0 && cache.GetLastGpuKickN()>0 && cache.GetLastGpuFinishN()>0 &&
                  gpu_slot && gpu_slot->QuadCount>0 && gpu_pipeline->HasGpuMesh(gpu_target) &&
                  cache.QueryLiveGpuResidencyToken(gpu_target)!=0 && world.IsColumnRenderReady({0,0,0}),
              "actual packed GPU successor publishes current geometry and field");
      section_executor.SyncColumnJobStageFromWorld(world,{0,0});
      require(section_executor.GetColumnJobStage({0,0})==ColumnJobStage::RenderReady,
              "actual GPU publication projects current completion");
      const auto retained_gpu=cache.QueryLiveGpuResidencyToken(gpu_target);
      world.BlockWorld.SetBlock({5,-24,4},8);
      settle_all();
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,coord);
      section_executor.SyncColumnJobStageFromWorld(world,{0,0});
      checkpoint("gpu_predecessor_not_current");
      report["section_owner_record_projection"]={
          {"retained_gpu",cache.QueryLiveGpuResidencyToken(gpu_target)},
          {"previous_gpu",retained_gpu},
          {"column_complete",world.IsColumnRenderReady({0,0,0})},
          {"job_stage",ColumnJobStageName(section_executor.GetColumnJobStage({0,0}))},
          {"record_gpu",world.GetColumnRecords().GetOrCreate({0,0}).published.gpu_handle}};
      require(retained_gpu!=0 && cache.QueryLiveGpuResidencyToken(gpu_target)==retained_gpu &&
                  world.GetColumnRecords().GetOrCreate({0,0}).published.gpu_handle==retained_gpu &&
                  !world.IsColumnRenderReady({0,0,0}) &&
                  section_executor.GetColumnJobStage({0,0})==ColumnJobStage::LitReady,
              "real retained GPU resource cannot confirm current replacement in record projection");
      mesh.SetMesherBackend(nullptr);
      mesh.RebuildChunkImmediate(world.BlockWorld,*world.BlockRegistry,gpu_target);
      section_executor.SyncColumnJobStageFromWorld(world,{0,0});
      checkpoint("cpu_successor_after_gpu");
      require(world.IsColumnRenderReady({0,0,0}) && !gpu_pipeline->HasGpuMesh(gpu_target) &&
                  world.GetColumnRecords().GetOrCreate({0,0}).published.gpu_handle==0 &&
                  section_executor.GetColumnJobStage({0,0})==ColumnJobStage::RenderReady,
              "actual CPU successor replaces GPU and remains ready without a GPU handle");
      mesh.SetOnLitDrawableCommittedFn({});
      cache.SetPrepareRenderLightFn({});
      report["cases"].push_back({{"kind","section_owner_column_aggregate"},{"status","PASS"},
          {"stale_geometry_rejected",true},{"replacement_rejected",true},
          {"recompute_recovers",true},{"repeat_idempotent",true},{"band_local_noop",true},
          {"executor_retains_physical_debt",true},{"executor_settle_clears_debt",true},
          {"publication_rejects_uncertified_sibling",true},
          {"publication_current_light_recovers",true},
          {"partial_draw_not_complete",true},{"actual_publication_recovers",true},
          {"retained_geometry_not_complete",true},{"no_surface_requires_retirement",true},
          {"retained_cross_not_complete",true},{"actual_cross_retirement_recovers",true},
          {"actual_gpu_pending_not_complete",true},{"actual_gpu_successor_recovers",true},
          {"record_retained_gpu_not_current",true},{"record_cpu_completion_without_gpu",true}});
    }
    // S3.06: actual factory-selected desktop owner on the app's GL context.
    {
      UWorld world(nullptr, nullptr);
      world.BlockWorld.SetVerticalProfile({-48,47,-17});
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, torch;
      stone.Name = "stone"; stone.Physics = BlockPhysicsProfile::Solid();
      torch.Name = "torch"; torch.Render.Style = BlockRenderStyle::Cross;
      torch.Lighting.Emission = 14;
      definitions->ReplaceAll({{8,stone},{50,torch}},{{"stone",8},{"torch",50}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr,definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
      world.BlockWorld.SetBlock({-1,-40,-8},50);
      for(int x=-32;x<16;++x)
        for(int z=-32;z<16;++z) world.BlockWorld.SetBlock({x,32,z},8);
      auto &pipeline = world.GetLightingPipeline();
      RelightJobSpec spec;
      spec.min_world_y=-48; spec.max_world_y=47;
      auto snapshot=UChunkRelightSnapshot::CaptureSections(
          world.BlockWorld,spec,{{-1,-3,-1}});
      snapshot.SetInputCatalog(world.BlockRegistry->GetDefinitionsCatalogSnapshot());
      const auto expected=snapshot.Compute(*world.BlockRegistry);
      require(expected.inputs_complete && expected.chunks.size()==1,
              "desktop GPU owner probe has complete CPU reference");
      const auto before=GpuLightTransportDispatchCount();
      pipeline.RelightChunk(world.BlockWorld,*world.BlockRegistry,{-1,-3,-1},true,true);
      const auto dispatched=GpuLightTransportDispatchCount()-before;
      const auto field=world.BlockWorld.GetChunkManager().GetSectionLightField({-1,-3,-1});
      require(dispatched==15 && field && field->GetPaddedData() &&
                  field->GetPaddedData()->cells==expected.chunks[0].padded_light->cells &&
                  world.BlockWorld.HasCompleteLightSamplingCalculation(
                      {-1,-3,-1},world.BlockRegistry->GetDefinitionsCatalogSnapshot()),
              "app desktop owner must dispatch real GPU and publish exact certified field");
      require(SyncRelightTransport==nullptr,"app desktop owner restores transport scope");
      report["cases"].push_back({{"kind","desktop_gpu_relight_owner"},
          {"status","PASS"},{"actual_dispatches",dispatched},
          {"cpu_padded_bytes_match",true},{"current_certificate",true},
          {"scope_restored",true}});
    }
    // S3.04: real World lifecycle; no live player/world or disk data involved.
    {
      UWorld world(nullptr, nullptr);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      auto profile = world.BlockWorld.GetVerticalProfile();
      profile.MinY = -48;
      profile.MaxY = -17;
      world.BlockWorld.SetVerticalProfile(profile);
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.AsyncRelight = std::make_unique<UAsyncRelightBuilder>(1);
      world.NextAsyncRelightJobId = 9200;
      RelightJobSpec spec;
      spec.job_id = 9199;
      spec.block_positions = {{4, -40, 4}};
      spec.min_world_y = -48;
      spec.max_world_y = -33;
      spec.column_center_only = true;
      spec.include_known_air_outputs = true;
      spec.known_air_output_sections = {{1, -2, 0}};
      spec.light_sample_output_sections = {{0, -3, 0}};
      spec.finalize_pending_gate = false;
      spec.visible_draw_gate_repair = true;
      world.AsyncRelight->EnqueueJob(world.BlockWorld, spec, *world.BlockRegistry);
      require(world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                  world.AsyncRelight->GetCompletedSize() == 1,
              "relight lifecycle completed predecessor precondition");
      world.QuiesceBackgroundWork(std::chrono::milliseconds(100));
      require(world.DeferredRelightRetries.Size() == 1 &&
                  world.DeferredRelightRetries.IsSuspended() &&
                  world.DrainAsyncRelightResults(4, false, false) == 0 &&
                  world.AsyncRelight->GetInFlightCount() == 0 &&
                  world.BlockWorld.GetChunkManager().GetSectionLightFieldCount() == 0,
              "quiesce retains exact debt without dispatch/publication");
      world.ResumeAfterSessionSave();
      bool exact = false;
      world.DeferredRelightRetries.Drain(1, [&](const RelightJobSpec &retry) {
        exact = retry.job_id == spec.job_id &&
                retry.block_positions == spec.block_positions &&
                retry.min_world_y == spec.min_world_y &&
                retry.max_world_y == spec.max_world_y &&
                retry.column_center_only == spec.column_center_only &&
                retry.include_known_air_outputs == spec.include_known_air_outputs &&
                retry.known_air_output_sections == spec.known_air_output_sections &&
                retry.light_sample_output_sections == spec.light_sample_output_sections &&
                retry.include_skylight == spec.include_skylight &&
                retry.include_block_light == spec.include_block_light &&
                retry.frontier_iterations == spec.frontier_iterations &&
                retry.finalize_pending_gate == spec.finalize_pending_gate &&
                retry.visible_draw_gate_repair == spec.visible_draw_gate_repair;
        return false; // Observe the actual retained request without consuming it.
      });
      require(exact, "World preserves every retry specification field");
      world.DrainAsyncRelightResults(4, false, false);
      require(world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),
              "resumed relight successor worker bound");
      world.DrainAsyncRelightResults(4, false, false);
      require(world.DeferredRelightRetries.Empty() &&
                  world.BlockWorld.GetCurrentLightSamplingVolume({0, -3, 0}) &&
                  world.BlockWorld.GetCurrentLightSamplingVolume({1, -2, 0}),
              "resumed World installs certified AIR and out-of-band target");
      const auto sample = world.BlockWorld.SampleSceneLight({20, -24, 4});
      require(sample.packed && UnpackSky(*sample.packed) == 15,
              "out-of-band AIR receives physical open sky");
      spec.job_id = 9300;
      world.AsyncRelight->EnqueueJob(world.BlockWorld, spec, *world.BlockRegistry);
      require(world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),
              "replacement predecessor worker bound");
      world.CancelAsyncRelightWork();
      require(world.DeferredRelightRetries.Size() == 1,
              "replacement fixture contains old-world debt");
      require(world.TryAbandonTerrainForWorldReplace(), "retire idle relight lifecycle world");
      require(world.DeferredRelightRetries.Empty() &&
                  world.BlockWorld.GetChunkManager().GetSectionLightFieldCount() == 0,
              "world replacement retires old debt and fields");
      report["cases"].push_back({{"kind", "relight_cancel_quiesce_resume"},
          {"status", "PASS"}, {"exact_spec_retained", true},
          {"no_dispatch_during_quiesce", true}, {"certified_air_successor", true},
          {"outside_band_target", true}, {"replacement_retires_debt", true}});
    }
    // Fixed S3.04 install matrix: mutate only after the worker has completed.
    for (const std::string mutation : {"read_set", "catalog", "profile",
                                       "configuration", "incarnation"})
    {
      UWorld world(nullptr, nullptr);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      auto profile = world.BlockWorld.GetVerticalProfile();
      profile.MinY = -48;
      profile.MaxY = -17;
      world.BlockWorld.SetVerticalProfile(profile);
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      auto &manager = world.BlockWorld.GetChunkManager();
      manager.EnsureChunk({1, -3, 0});
      const auto old_incarnation = manager.GetChunk({1, -3, 0})->GetIncarnation();
      world.AsyncRelight = std::make_unique<UAsyncRelightBuilder>(1);
      world.NextAsyncRelightJobId = 9400;
      RelightJobSpec spec;
      spec.job_id = 9399;
      spec.block_positions = {{4, -40, 4}};
      spec.min_world_y = -48;
      spec.max_world_y = -33;
      spec.column_center_only = true;
      spec.include_known_air_outputs = true;
      spec.light_sample_output_sections = {{0, -3, 0}};
      spec.finalize_pending_gate = false;
      auto sync_snapshot = UChunkRelightSnapshot::Capture(world.BlockWorld, spec);
      sync_snapshot.SetInputCatalog(world.BlockRegistry->GetDefinitionsCatalogSnapshot());
      const auto sync_result = sync_snapshot.Compute(*world.BlockRegistry);
      require(ValidateRelightInputs(sync_result, world.BlockWorld,
                  world.BlockRegistry->GetDefinitionsCatalogSnapshot(), true) ==
                  RelightInputValidation::Current,
              "stale matrix requires current complete original inputs");
      world.AsyncRelight->EnqueueJob(world.BlockWorld, spec, *world.BlockRegistry);
      require(world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                  world.AsyncRelight->GetCompletedSize() == 1,
              "stale matrix completed worker precondition");
      auto expected = RelightInputValidation::ReadSet;
      if (mutation == "read_set")
        world.BlockWorld.SetBlock({16, -40, 4}, 8);
      else if (mutation == "catalog")
      {
        stone.Lighting.Emission = 7;
        definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
        expected = RelightInputValidation::Catalog;
      }
      else if (mutation == "profile")
      {
        profile.MaxY = -1;
        world.BlockWorld.SetVerticalProfile(profile);
        expected = RelightInputValidation::Profile;
      }
      else if (mutation == "configuration")
      {
        world.BlockWorld.SetLightingConfigurationIdentity(99);
        expected = RelightInputValidation::Configuration;
      }
      else
      {
        manager.RemoveChunk({1, -3, 0});
        manager.EnsureChunk({1, -3, 0});
        require(manager.GetChunk({1, -3, 0})->GetIncarnation() != old_incarnation,
                "incarnation control must replace equal AIR geometry");
      }
      require(ValidateRelightInputs(sync_result, world.BlockWorld,
                  world.BlockRegistry->GetDefinitionsCatalogSnapshot(), true) == expected,
              "immutable snapshot must reject the exact changed input category");
      const int old_applied = world.DrainAsyncRelightResults(1, false, false);
      require(old_applied == 0 && world.NextAsyncRelightJobId == 9401 &&
                  !manager.GetSectionLightField({0, -3, 0}),
              "World rejects stale completion before publishing and enqueues successor");
      require(world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)),
              "stale successor worker bound");
      require(world.DrainAsyncRelightResults(1, false, false) == 1 &&
                  world.BlockWorld.GetCurrentLightSamplingVolume({0, -3, 0}) &&
                  !world.HasPendingAsyncRelightWork(),
              "World stale successor installs current certified AIR field");
      report["cases"].push_back({{"kind", "relight_stale_" + mutation},
          {"status", "PASS"}, {"validation_reason", static_cast<int>(expected)},
          {"stale_applied", old_applied}, {"successor_job", 9401},
          {"certified_air_successor", true}});
    }
    // S3.05: upper async persistence owner, with actual disk worker results.
    for (const std::string cache_case : {"compatible", "materials", "legacy"})
    {
      const auto folder = root / ("persisted-load-" + cache_case);
      fs::create_directories(folder);
      UWorld world(nullptr, nullptr);
      world.ProceduralTemplate.MinHeight = -48;
      world.ProceduralTemplate.MaxHeight = -17;
      world.ProceduralTemplate.SeaLevel = -33;
      auto profile = world.BlockWorld.GetVerticalProfile();
      profile.MinY = -48;
      profile.MaxY = -17;
      profile.SeaLevelY = -33;
      world.BlockWorld.SetVerticalProfile(profile);
      const auto lighting_identity =
          static_cast<uint64_t>(world.GetLightingPipeline().GetMode());
      require(world.RequiresLightingLitGate() &&
                  world.BlockWorld.GetLightingConfigurationIdentity() == lighting_identity,
              "upper persistence fixture binds the actual Full lighting domain");
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, torch, water;
      stone.Name = "stone";
      stone.Physics = BlockPhysicsProfile::Solid();
      torch.Name = "torch";
      torch.Render.Style = BlockRenderStyle::Cross;
      torch.Lighting.Emission = 14;
      water.Name = "water";
      water.Physics.IsLiquid = true;
      water.Physics.FluidKindPreset = FluidKind::Water;
      water.Render.Style = BlockRenderStyle::Fluid;
      const auto bind = [&] {
        definitions->ReplaceAll({{8, stone}, {50, torch}, {9, water}},
            {{"stone", 8}, {"torch", 50}, {"water", 9}});
      };
      bind();
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.SetWorldFolderPath(folder.string());
      world.Streaming->EnsureStreamer(world.BlockWorld, *world.BlockRegistry,
                                      42, world.ProceduralTemplate);
      require(world.Streaming->HasStreamer() &&
                  std::max(world.ProceduralTemplate.MinHeight,
                      world.ProceduralTemplate.SeaLevel - CHUNK_SIZE * 2) <=
                      world.ProceduralTemplate.MaxHeight,
              "upper persistence requires streamer and valid fallback band");
      auto &storage = world.GetChunkStorage();
      UBlockWorld original;
      original.SetVerticalProfile(profile);
      original.SetLightingConfigurationIdentity(lighting_identity);
      original.SetFluidDefinitions(definitions.get());
      original.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      // A procedural column without decoded AIR slices is complete only when
      // every XZ cell has terrain. Keep a real floor across both columns.
      for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 16; ++z)
          original.SetBlock({x, -48, z}, 8);
      original.SetBlock({16, -24, 4}, 50);
      original.SetBlock({2, -47, 2}, 9);
      const auto fluid = FluidCellState::Flowing(3, true).WithKind(FluidKind::Water);
      original.SetFluidState({2, -47, 2}, fluid);
      RelightJobSpec spec;
      spec.min_world_y = -48;
      spec.max_world_y = -17;
      spec.include_known_air_outputs = true;
      const auto computed = UChunkRelightSnapshot::CaptureSections(
          original, spec, {{0, -2, 0}}).Compute(*world.BlockRegistry);
      require(IsTerrainChunkComplete(original, {0, 0, 0}, -17,
                  kNoTerrainChunkSlice, -48) &&
                  IsTerrainChunkComplete(original, {1, 0, 0}, -17,
                  kNoTerrainChunkSlice, -48),
              "upper persistence source columns must satisfy terrain completeness");
      require(computed.inputs_complete && computed.chunks.size() == 1,
              "upper persistence fixture requires complete actual calculation");
      original.GetChunkManager().ReplaceComputedSectionLightVolume(
          {0, -2, 0}, *computed.chunks[0].padded_light, true, true);
      require(original.RecordLightCalculation(computed,
                  world.BlockRegistry->GetDefinitionsCatalogSnapshot()) == 1 &&
                  storage.SaveTerrainColumn({0, 0, 0}, original, folder.string(),
                      *world.BlockRegistry, -17, -48) &&
                  storage.SaveTerrainColumn({1, 0, 0}, original, folder.string(),
                      *world.BlockRegistry, -17, -48),
              "upper persistence fixture saves terrain and certified AIR cache");
      if (cache_case == "legacy")
        fs::remove(UChunkStorageService::ColumnLightFilePath(folder.string(), {0, 0, 0}));
      if (cache_case == "materials")
      {
        torch.Lighting.Emission = 6;
        bind();
      }
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([&](glm::ivec3 coord) {
        return storage.IsChunkSliceAbsentOnDisk(folder.string(), coord);
      });
      world.Persistence->RequestAsyncTerrainColumnLoad(world, {1, 0, 0}, 9501);
      world.Persistence->RequestAsyncTerrainColumnLoad(world, {0, 0, 0}, 9502);
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
      while (!world.Persistence->TickDrainAsyncChunkIo(world, 4))
      {
        require(std::chrono::steady_clock::now() < deadline,
                "upper persistence load worker/drain deadline");
        std::this_thread::yield();
      }
      const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
      require(world.BlockWorld.GetBlock({16, -24, 4}) == 50 &&
                  world.BlockWorld.GetBlock({0, -48, 0}) == 8 &&
                  world.BlockWorld.GetBlock({2, -47, 2}) == 9 &&
                  PackFluidCellState(world.BlockWorld.GetFluidState({2, -47, 2})) == PackFluidCellState(fluid),
              "upper persistence preserves terrain and packed fluid state");
      if (cache_case == "compatible")
        require(world.BlockWorld.HasCompleteLightSamplingCalculation({0, -2, 0}, catalog) &&
                    world.BlockWorld.GetChunkManager().GetSectionLightField({0, -2, 0})->GetPaddedData()->cells ==
                        computed.chunks[0].padded_light->cells,
                "upper persistence restores compatible AIR cache exactly");
      else
      {
        report["persisted_fallback_checkpoint"] = {
            {"case", cache_case},
            {"column_state", static_cast<int>(world.GetColumnEmergeState({0, 0, 0}))},
            {"coarse_lit_ready", world.IsColumnLitReady({0, 0, 0})},
            {"physical_coverage", world.HasCurrentColumnLightCoverage({0, 0}, -48, -17)},
            {"queued", world.IsTerrainColumnRelightQueued({0, 0})},
            {"noop_skipped", world.GetPhysicsTelemetry().RelightSkippedNoOpEnqueueN}};
        require(!world.BlockWorld.HasCompleteLightSamplingCalculation({0, -2, 0}, catalog) &&
                    world.IsTerrainColumnRelightQueued({0, 0}),
                "upper persistence incompatible/legacy cache retains ordinary relight obligation");
        world.AsyncRelight = std::make_unique<UAsyncRelightBuilder>(1);
        spec.block_positions = {{4, -24, 4}};
        spec.light_sample_output_sections = {{0, -2, 0}};
        spec.column_center_only = true;
        spec.finalize_pending_gate = false;
        world.AsyncRelight->EnqueueJob(world.BlockWorld, spec, *world.BlockRegistry);
        require(world.AsyncRelight->WaitIdleFor(std::chrono::seconds(5)) &&
                    world.DrainAsyncRelightResults(1, false, false) == 1 &&
                    world.BlockWorld.HasCompleteLightSamplingCalculation({0, -2, 0}, catalog),
                "upper persistence cache fallback installs physical certified successor");
      }
      const auto field = world.BlockWorld.GetChunkManager().GetSectionLightField({0, -2, 0});
      require(field && field->GetPaddedData() &&
                  UnpackBlock(field->GetPaddedData()->cells[SectionLightVolume::Index(15, 8, 4)]) ==
                      (cache_case == "materials" ? 5 : 13),
              "upper persistence field reflects actual current emission");
      report["cases"].push_back({{"kind", "persisted_world_load_" + cache_case},
          {"status", "PASS"}, {"real_async_load_owner", true},
          {"terrain_fluid_preserved", true}, {"certified_field", true}});
    }
    // Test receipt delivery, not the shore-sealing algorithm or GPU scan.
    // Resolve the genuinely dry source through the ordinary CPU tile steps.
    const bool original_gpu_scan = PreferGpuFluidColumnScan();
    bool seal_maps_invalidated = true;
    for (bool near_column : {false, true})
    {
      struct RestoreScanPreference
      {
        bool Previous{PreferGpuFluidColumnScan()};
        ~RestoreScanPreference() { SetPreferGpuFluidColumnScan(Previous); }
      } restore_scan_preference;
      SetPreferGpuFluidColumnScan(false);
      UWorld world(nullptr, nullptr);
      world.ProceduralTemplate.MinHeight = -48;
      world.ProceduralTemplate.MaxHeight = -17;
      auto profile = world.BlockWorld.GetVerticalProfile();
      profile.MinY = -48;
      profile.MaxY = -17;
      world.BlockWorld.SetVerticalProfile(profile);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, water;
      stone.Physics = BlockPhysicsProfile::Solid();
      water.Physics.IsLiquid = true;
      water.Physics.FluidKindPreset = FluidKind::Water;
      definitions->ReplaceAll({{8, stone}, {9, water}}, {{"stone", 8}, {"water", 9}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      auto &cache = world.MeshService->GetCache();
      const glm::ivec3 origin(100 * CHUNK_SIZE, 0, 100 * CHUNK_SIZE);
      const std::vector<glm::ivec3> cells{
          origin + glm::ivec3(15, -33, 15),
          origin + glm::ivec3(16, -32, 15),
          origin + glm::ivec3(15, -33, 16)};
      const std::vector<glm::ivec3> columns{{100, 0, 100}, {101, 0, 100},
                                             {100, 0, 101}, {101, 0, 101}};
      for (const auto ground : columns)
      {
        world.BlockWorld.SetBlock({ground.x * CHUNK_SIZE, -48, ground.z * CHUNK_SIZE}, 8);
        const auto *slice = CompleteProbeCpuFluidSurface(cache,world.BlockWorld,
            *world.BlockRegistry, ground, -33);
        require(slice && !slice->HasSurface(15, 15), "seal fixture initial dry cached slice");
        require(cache.GetFluidSurfaceSlice(world.BlockWorld, *world.BlockRegistry,
                    ground, -33) == slice, "seal fixture warm cache hit");
        require(!cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
                "seal fixture must start with settled cache");
      }
      world.ModifiedChunks.clear();
      std::vector<glm::ivec3> changed;
      for (const auto cell : cells)
      {
        world.BlockWorld.SetBlock(cell, 9);
        world.BlockWorld.SetFluidState(cell, FluidCellState::Source().WithKind(FluidKind::Water));
        changed.push_back(UChunkManager::WorldToChunk(cell));
      }
      changed.push_back(changed.front()); // real producer receipts may coalesce
      world.Streaming->PublishFluidSealMutations(world, changed, near_column);
      bool invalidated = true, saved = world.ModifiedChunks.size() == cells.size();
      bool no_mesh = true;
      for (const auto cell : cells)
      {
        const auto coord = UChunkManager::WorldToChunk(cell);
        invalidated &= cache.GetFluidSurfaceDirtyGroundChunks().count({coord.x, 0, coord.z}) == 1;
        saved &= world.ModifiedChunks.count(coord) == 1;
        no_mesh &= !cache.HasGreedyMesh(coord);
      }
      const bool control_untouched = !cache.GetFluidSurfaceDirtyGroundChunks().count(columns.back());
      const bool light_obligation = world.GetPendingLightBeforeMeshCount() >= cells.size();
      const bool passed = invalidated && saved && no_mesh && control_untouched && light_obligation;
      report["cases"].push_back({
          {"kind", near_column ? "seal_map_near" : "seal_map_far"},
          {"status", passed ? "PASS" : "FAIL"}, {"cached_dry_columns", columns.size()},
          {"dirty_map_before_remesh", invalidated}, {"actual_owners_saved", saved},
          {"control_untouched", control_untouched}, {"no_mesh_published", no_mesh},
          {"light_obligation_retained", light_obligation},
          {"scope", "Actual shore-seal receipt owner, cached dry map invalidation before visual work; not seal algorithm, surface recompute, or GPU/framebuffer parity"}});
      seal_maps_invalidated &= passed;
    }
    report["fluid_scan_preference_restored"] = PreferGpuFluidColumnScan() == original_gpu_scan;
    require(report["fluid_scan_preference_restored"].get<bool>(), "seal probe changed live scan preference");
    require(seal_maps_invalidated, "shore-seal receipt did not invalidate cached fluid map");
    // Physics owns persistence independently of the best-effort visual queue.
    // These are raw API fixtures, not persisted procedural-profile fixtures.
    bool fluid_dirty_retained = true;
    for (bool eviction : {false, true})
    {
      const auto folder = root / (eviction ? "fluid-visual-eviction" : "fluid-visual-rejection");
      fs::create_directories(folder);
      UWorld world(nullptr, nullptr);
      world.ProceduralTemplate.MinHeight = -48;
      world.ProceduralTemplate.MaxHeight = -33;
      auto profile = world.BlockWorld.GetVerticalProfile();
      profile.MinY = -48;
      profile.MaxY = -33;
      world.BlockWorld.SetVerticalProfile(profile);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, water;
      stone.Physics = BlockPhysicsProfile::Solid();
      water.Physics.IsLiquid = true;
      water.Physics.FluidKindPreset = FluidKind::Water;
      definitions->ReplaceAll({{8, stone}, {9, water}}, {{"stone", 8}, {"water", 9}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      auto service = std::make_unique<UWorldChunkDirtyService>();
      auto *dirty_service = service.get();
      PhysicsBudgets budgets;
      budgets.VisualRemeshPerTickMax = 0;
      budgets.VisualRemeshQueueSoftLimit = eviction ? 1 : 0;
      budgets.VisualRemeshQueueHardLimit = eviction ? 1 : 0;
      dirty_service->SetBudgets(budgets);
      world.ChunkDirtyService = std::move(service);
      const int columns = eviction ? 2 : 1;
      for (int cx = 0; cx < columns; ++cx)
        for (int x = 0; x < CHUNK_SIZE; ++x)
          for (int z = 0; z < CHUNK_SIZE; ++z)
            world.BlockWorld.SetBlock({cx * CHUNK_SIZE + x, -48, z}, 8);
      world.ModifiedChunks.clear();
      bool before_drain = true;
      for (int cx = 0; cx < columns; ++cx)
      {
        const glm::ivec3 cell(cx * CHUNK_SIZE + 8, -40, 8);
        world.BlockWorld.SetBlock(cell, 9);
        world.BlockWorld.SetFluidState(cell, FluidCellState::Flowing(3).WithKind(FluidKind::Water));
        world.MarkFluidChangeDirty(cell);
        before_drain &= world.ModifiedChunks.count({cx, -3, 0}) == 1;
      }
      dirty_service->DrainRebuildQueues(world);
      bool after_drain = true;
      bool cold_matches = true;
      for (int cx = 0; cx < columns; ++cx)
      {
        after_drain &= world.ModifiedChunks.count({cx, -3, 0}) == 1;
        require(world.GetChunkStorage().SaveTerrainColumn(
                    {cx, 0, 0}, world.BlockWorld, folder.string(),
                    *world.BlockRegistry, -33, -48), "fluid fixture cold save");
        UBlockWorld cold;
        cold.SetVerticalProfile(profile);
        cold.SetFluidDefinitions(definitions.get());
        require(world.GetChunkStorage().LoadTerrainColumn(
                    {cx, 0, 0}, cold, folder.string(), *world.BlockRegistry,
                    -33, -48) > 0, "fluid fixture cold load");
        const glm::ivec3 cell(cx * CHUNK_SIZE + 8, -40, 8);
        cold_matches &= cold.GetBlock(cell) == 9 &&
            PackFluidCellState(cold.GetFluidState(cell)) ==
                PackFluidCellState(world.BlockWorld.GetFluidState(cell));
      }
      const bool capacity_exercised = eviction
          ? world.PhysicsTelemetryData.PurgedUpdates > 0
          : world.PhysicsTelemetryData.DroppedUpdates > 0;
      const bool passed = before_drain && after_drain && cold_matches && capacity_exercised;
      report["cases"].push_back({
          {"kind", eviction ? "fluid_visual_eviction" : "fluid_visual_rejection"},
          {"status", passed ? "PASS" : "FAIL"},
          {"dirty_before_drain", before_drain}, {"dirty_after_drain", after_drain},
          {"capacity_exercised", capacity_exercised},
          {"visual_backlog", world.PhysicsTelemetryData.VisualRemeshBacklog},
          {"cold_block_and_fluid_state", cold_matches},
          {"scope", "Physics mutation ownership and direct cold storage; not autosave scheduling or save acknowledgement"}});
      fluid_dirty_retained &= passed;
    }
    require(fluid_dirty_retained, "physics fluid dirty-save lost before visual drain");
    bool fluid_light_delivered = true;
    const bool original_drying_policy = URuntimeTuning::Get().WaterFlowingDries;
    for (int light_case = 0; light_case < 3; ++light_case)
    {
      const bool removal = light_case == 1;
      const bool player_placement = light_case == 2;
      struct RestoreDryingPolicy
      {
        bool Previous{URuntimeTuning::Get().WaterFlowingDries};
        ~RestoreDryingPolicy() { URuntimeTuning::Get().WaterFlowingDries = Previous; }
      } restore_drying_policy;
      // Stable puddles are the default game policy. Exercise the existing
      // opt-in decay path only in this isolated removal fixture.
      if (removal) URuntimeTuning::Get().WaterFlowingDries = true;
      UWorld world(nullptr, nullptr);
      world.ProceduralTemplate.MinHeight = -48;
      world.ProceduralTemplate.MaxHeight = -17;
      world.ProceduralTemplate.FillWater = false;
      auto profile = world.BlockWorld.GetVerticalProfile();
      profile.MinY = -48;
      profile.MaxY = -17;
      world.BlockWorld.SetVerticalProfile(profile);
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone, water;
      stone.Physics = BlockPhysicsProfile::Solid();
      water.Physics.IsLiquid = true;
      water.Physics.FluidKindPreset = FluidKind::Water;
      water.Physics.FluidSpreadPeriodTicks = 1;
      definitions->ReplaceAll({{8, stone}, {9, water}}, {{"stone", 8}, {"water", 9}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      // Fully resident narrow shaft, closed sides: no unknown terrain or
      // alternate sky path. The falling input crosses Y=-32/-33.
      for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z)
          for (int y = -48; y <= -17; ++y)
            world.BlockWorld.SetBlock({x, y, z}, x == (removal ? 14 : 15) && z == 15 && y > -48 ? BLOCK_AIR : 8);
      const glm::ivec3 cell(15, -33, 15);
      if (removal)
      {
        world.BlockWorld.SetBlock(cell, 9);
        world.BlockWorld.SetFluidState(cell, FluidCellState::Flowing(3).WithKind(FluidKind::Water));
        // Side alcove with solid floor/roof: no downward spread or incoming
        // fluid. Sky enters horizontally from the adjacent open shaft.
        world.BlockWorld.SetBlock(cell + glm::ivec3(1, 0, 0), BLOCK_AIR);
      }
      else if (!player_placement)
        world.BlockWorld.SetBlock(cell + glm::ivec3(0, 1, 0), 9);
      auto &lighting = world.GetLightingPipeline();
      lighting.RelightAllLoadedChunks(world.BlockWorld, *world.BlockRegistry);
      const auto sky = [&]()
      {
        const auto sample = cell + (removal ? glm::ivec3(1, 0, 0) : glm::ivec3(0, -2, 0));
        return world.BlockWorld.GetChunkManager().GetChunk(
            UChunkManager::WorldToChunk(sample))->GetSkyLightLocal(
                UChunkManager::WorldToLocal(sample));
      };
      const int before = sky();
      PhysicsFeatureFlags flags;
      flags.EnableFluids = true;
      flags.LiquidShadowMode = false;
      world.SetPhysicsProfile(PhysicsProfile::Standard);
      world.SetPhysicsFeatureFlags(flags);
      PhysicsBudgets budgets;
      budgets.BlockEventsPerTickMax = 0;
      budgets.LiquidEventsPerTickMax = 1;
      budgets.VisualRemeshPerTickMax = 0;
      world.SetPhysicsBudgets(budgets);
      world.ModifiedChunks.clear();
      bool accepted = true;
      if (player_placement)
      {
        const auto place_position = BlockCenter(cell);
        require(WorldPosToBlock(place_position) == cell, "player fluid fixture coordinate conversion");
        require(world.BlockRegistry->GetIdByTypeName("water") == 9, "player fluid fixture name resolution");
        require(UFluidSpreadSystem::CanReceiveFluid(world.BlockWorld, *world.BlockRegistry, cell),
                "player fluid fixture must accept water");
        accepted = world.AddObject("water", place_position);
      }
      else
      {
        world.BlockPhysicsService->PublishFluid(cell);
        world.BlockPhysicsService->TickBlockPhysics(world);
      }
      const bool mutated = world.BlockWorld.GetBlock(cell) == (removal ? BLOCK_AIR : 9);
      const int delivered = sky();
      // Delivery oracle only: same solver explicitly invoked after recording
      // the tick's result. Independent solver correctness belongs to S3.
      lighting.RelightAllLoadedChunks(world.BlockWorld, *world.BlockRegistry);
      const int reference = sky();
      const bool changed_reference = removal ? reference > before : reference < before;
      const bool dirty_owner = world.ModifiedChunks.count(UChunkManager::WorldToChunk(cell)) == 1;
      const bool source_state = !player_placement ||
          (world.BlockWorld.GetFluidState(cell).IsSource() &&
           world.BlockWorld.GetFluidState(cell).GetKind() == FluidKind::Water);
      const bool passed = accepted && mutated && dirty_owner && source_state &&
          changed_reference && delivered == reference;
      report["cases"].push_back({
          {"kind", player_placement ? "fluid_light_player_placement" :
                   removal ? "fluid_light_removal_alcove" : "fluid_light_addition"},
          {"status", passed ? "PASS" : "FAIL"}, {"mutated", mutated},
          {"accepted", accepted}, {"dirty_owner", dirty_owner},
          {"source_state", source_state}, {"physics_tick_called", !player_placement},
          {"water_flowing_dries", URuntimeTuning::Get().WaterFlowingDries},
          {"sky_before", before}, {"sky_delivered", delivered},
          {"sky_explicit_recompute", reference},
          {"scope", player_placement
               ? "Actual player AddObject light delivery before any physics tick; not independent solver or framebuffer correctness"
               : "Actual nonemissive fluid tick delivery before maintenance; not independent solver or framebuffer correctness"}});
      fluid_light_delivered &= passed;
    }
    report["fluid_drying_policy_restored"] =
        URuntimeTuning::Get().WaterFlowingDries == original_drying_policy;
    require(report["fluid_drying_policy_restored"].get<bool>(), "fluid probe changed live drying policy");
    require(fluid_light_delivered, "nonemissive fluid mutation did not deliver skylight update");
    } // End the additional streaming, rendering and allocation checks.
    for (bool io_failure : {false, true})
    {
      Json fence_evidence = Json::object();
      const auto folder = root / (io_failure ? "write-failure" : "incomplete");
      fs::create_directories(folder);
      UWorld world(nullptr, nullptr);
      world.ProceduralTemplate.MinHeight = -64;
      world.ProceduralTemplate.MaxHeight = -17;
      auto definitions = std::make_shared<UBlockDefinitionStorage>();
      BlockDefinition stone;
      stone.Physics = BlockPhysicsProfile::Solid();
      definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.SetWorldFolderPath(folder.string());
      const glm::ivec3 column(0), floor(0, -4, 0);
      const auto deleted = floor * CHUNK_SIZE + glm::ivec3(1, 2, 3);
      const auto added = deleted + glm::ivec3(1, 0, 0);
      UBlockWorld original;
      UBinaryChunkSerializer codec;
      for (int cy = -4; cy <= -2; ++cy)
      {
        const glm::ivec3 coord(0, cy, 0);
        UChunk frame(coord);
        if (cy != -3) frame.SetBlockLocal({1, 2, 3}, 8);
        const auto decoded = codec.Deserialize(
            codec.Serialize(coord, frame, *world.BlockRegistry).bytes,
            coord, *world.BlockRegistry);
        require(ApplyTerrainSliceLoad(original, coord, &decoded, nullptr,
                                     {column, 1}, 1, false), "original decode");
        if (io_failure || cy == -4)
          require(ApplyTerrainSliceLoad(world.BlockWorld, coord, &decoded, nullptr,
                                       {column, 1}, 1, false), "resident decode");
      }
      auto &storage = world.GetChunkStorage();
      require(storage.SaveTerrainColumn(column, original, folder.string(),
                                       *world.BlockRegistry, -17, -64), "fixture save");
      if (recovery_only)
      {
        const auto files = capture(folder);
        require(IsSessionTerrainColumnSaveCandidate(world, column, -17, -64) == io_failure &&
                    capture(folder) == files,
                "only a fully backed partial read may retain its existing files");
        report[io_failure ? "complete_column_selected" : "partial_read_preserved"] = true;
      }
      world.BlockWorld.SetBlock(deleted, BLOCK_AIR);
      world.BlockWorld.SetBlock(added, 8);
      world.ModifiedChunks.insert(floor);
      const auto dirty = world.ModifiedChunks;
      const auto incarnation = world.BlockWorld.GetChunkManager().GetChunk(floor)->GetIncarnation();
      std::ofstream(folder / "users.json") << "{\"fixture\":true}\n";
      std::ofstream(folder / "world_data.json") << "{\"fixture\":true}\n";
      const fs::path light = UChunkStorageService::ColumnLightFilePath(folder.string(), column);
      const fs::path blocker = light.string() + ".tmp";
      if (io_failure)
      {
        require(fs::create_directory(blocker), "directory blocks temp-file open");
        std::ofstream(blocker / "fixture-blocker") << "keep this file";
      }
      // Settle fixture index/signature work before the no-write comparison.
      // The save fence is allowed to finish earlier IO; that must not be
      // confused with new writes issued by an incomplete save attempt.
      const auto prepared_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
      while (!world.Persistence->TickDrainAsyncChunkIo(world, 8))
      {
        require(std::chrono::steady_clock::now() < prepared_by, "fixture IO preparation timeout");
        std::this_thread::yield();
      }
      const auto before = capture(folder);
      // Redirect only the main-thread facade call to this owned fixture.
      // Restore the live Core even if an assertion or save throws; never
      // construct another Core whose destructor clears global render caches.
      const auto with_fixture_core = [&](auto action)
      {
        const auto previous_world = core.WorldInstance;
        const auto previous_folder = core.ActiveWorldFolder;
        const auto previous_merge = core.BlockMergeRegistryInstance;
        const auto restore = [&]()
        {
          core.WorldInstance = previous_world;
          core.ActiveWorldFolder = previous_folder;
          core.BlockMergeRegistryInstance = previous_merge;
        };
        core.WorldInstance = std::shared_ptr<UWorld>(&world, [](UWorld *) {});
        core.ActiveWorldFolder = folder;
        core.BlockMergeRegistryInstance.reset();
        try
        {
          action();
        }
        catch (...)
        {
          restore();
          throw;
        }
        restore();
      };
      require(world.IsStreamingEnabled() &&
                  UWorld::HasPersistedTerrainOnDisk(folder.string()),
              "facade fixture selects streaming persisted save path");
      bool facade_failed = false;
      with_fixture_core(
          [&]()
          {
            try
            {
              core.SaveWorld("isolated-save-probe");
            }
            catch (const std::exception &error)
            {
              facade_failed = std::string(error.what())
                                  .find(io_failure ? "Terrain save failed"
                                                   : "Terrain is incomplete") !=
                              std::string::npos;
            }
          });
      require(facade_failed, "full Core SaveWorld must reject unsaved terrain "
                             "instead of metadata-only success");
      require(capture(folder) == before && world.ModifiedChunks == dirty,
              "failed full Core SaveWorld preserves files and dirty edits");
      Json runner_failures = Json::array();
      for (auto op : {WorldRunnerOp::SaveThenLoad,
                      WorldRunnerOp::SaveThenCreate, WorldRunnerOp::Shutdown})
      {
        Progress runner_progress;
        with_fixture_core(
            [&]()
            {
              UWorldOperationRunner runner(core, world);
              WorldRunnerRequest request;
              request.op = op;
              request.worldName = "must-not-replace-current-world";
              request.saveConfigAfter = false;
              request.shutdownSaveSession = true;
              request.shutdownCloseApplication = true;
              runner.Start(request);
              const auto runner_by =
                  std::chrono::steady_clock::now() + std::chrono::seconds(12);
              while (!runner.Tick(runner_progress, 1))
              {
                require(std::chrono::steady_clock::now() < runner_by,
                        "failed save runner bound");
                require(
                    std::find(runner_progress.phases.begin(),
                              runner_progress.phases.end(),
                              "teardown") == runner_progress.phases.end(),
                    "save failure must stop runner before replacing terrain");
                std::this_thread::yield();
              }
              require(!runner.Succeeded() && runner.HasSaveFailure() &&
                          !runner.ShouldCloseApplication() &&
                          !runner.ErrorMessage().empty() &&
                          core.GetActiveWorldFolder() == folder &&
                          capture(folder) == before &&
                          world.ModifiedChunks == dirty &&
                          world.BlockWorld.GetBlock(deleted) == BLOCK_AIR &&
                          world.BlockWorld.GetBlock(added) == 8 &&
                          world.BlockWorld.GetChunkManager()
                                  .GetChunk(floor)
                                  ->GetIncarnation() == incarnation,
                      "failed save runner preserves current world and denies "
                      "close");
            });
        runner_failures.push_back(
            {{"operation", op == WorldRunnerOp::Shutdown ? "shutdown"
                           : op == WorldRunnerOp::SaveThenLoad
                               ? "save_then_load"
                               : "save_then_create"},
             {"phases", runner_progress.phases},
             {"status", "PASS"}});
        world.ResumeAfterSessionSave();
      }
      Progress failed;
      world.BeginCooperativeSave(folder.string(), false);
      size_t ticks = 0;
      const auto failed_by = std::chrono::steady_clock::now() + std::chrono::seconds(12);
      while (!world.TickCooperativeSave(failed, 1))
      {
        ++ticks;
        require(std::chrono::steady_clock::now() < failed_by, "save failure must become terminal");
        std::this_thread::yield();
      }
      const auto error = world.GetCooperativeSaveError();
      require(!error.empty() && !world.HasActiveCooperativeOperation(), "failure result");
      require(error.find(io_failure ? "Terrain save failed" : "Terrain is incomplete") != std::string::npos,
              "correct incomplete or filesystem failure branch");
      require(before == capture(folder), "failed save changed files");
      require(world.ModifiedChunks == dirty, "failed save cleared dirty state");
      require(world.BlockWorld.GetBlock(deleted) == BLOCK_AIR &&
              world.BlockWorld.GetBlock(added) == 8 &&
              world.BlockWorld.GetChunkManager().GetChunk(floor)->GetIncarnation() == incarnation,
              "failed save lost RAM edit or owner");
      for (const auto &phase : failed.phases)
        require(phase != "done" && phase != "save_metadata", "failure claimed completion");
      world.SaveSessionSnapshotMetadataOnly(folder.string());
      require(world.ModifiedChunks == dirty,
              "metadata-only refresh must not acknowledge terrain edits");
      if (io_failure)
      {
        require(fs::remove(blocker / "fixture-blocker"), "remove only fixture blocker file");
        require(fs::remove(blocker), "remove only empty fixture blocker directory");
      }
      require(storage.LoadTerrainColumn(column, world.BlockWorld, folder.string(),
                                       *world.BlockRegistry, -17, -64) > 0, "recover disk base");
      Progress recovered;
      world.BeginCooperativeSave(folder.string(), false);
      ticks = 0;
      const auto recovered_by = std::chrono::steady_clock::now() + std::chrono::seconds(12);
      while (!world.TickCooperativeSave(recovered, 1))
      {
        ++ticks;
        require(std::chrono::steady_clock::now() < recovered_by, "recovered save must finish");
        std::this_thread::yield();
      }
      require(world.GetCooperativeSaveError().empty() && world.ModifiedChunks.empty(),
              "retry did not reset error or finish saving");
      UBlockWorld cold;
      require(storage.LoadTerrainColumn(column, cold, folder.string(),
                                       *world.BlockRegistry, -17, -64) > 0 &&
              cold.GetBlock(deleted) == BLOCK_AIR && cold.GetBlock(added) == 8,
              "successful retry lost persisted edit");
      const auto facade_cell = deleted + glm::ivec3(4, 0, 0);
      world.BlockWorld.SetBlock(facade_cell, 8);
      world.ModifiedChunks.insert(floor);
      with_fixture_core([&]() { core.SaveWorld("isolated-save-probe"); });
      UBlockWorld facade_cold;
      require(
          world.ModifiedChunks.empty() &&
              storage.LoadTerrainColumn(column, facade_cold, folder.string(),
                                        *world.BlockRegistry, -17, -64) > 0 &&
              facade_cold.GetBlock(facade_cell) == 8,
          "full Core SaveWorld persists edits in an existing streaming world");
      const auto runner_cell = deleted + glm::ivec3(5, 0, 0);
      world.BlockWorld.SetBlock(runner_cell, 8);
      world.ModifiedChunks.insert(floor);
      Progress runner_retry;
      with_fixture_core(
          [&]()
          {
            UWorldOperationRunner runner(core, world);
            WorldRunnerRequest request;
            request.op = WorldRunnerOp::Save;
            request.saveConfigAfter = false;
            runner.Start(request);
            const auto runner_by =
                std::chrono::steady_clock::now() + std::chrono::seconds(12);
            while (!runner.Tick(runner_retry, 1))
            {
              require(std::chrono::steady_clock::now() < runner_by,
                      "successful save runner bound");
              std::this_thread::yield();
            }
            require(runner.Succeeded() && !runner.HasSaveFailure() &&
                        !runner.ShouldCloseApplication(),
                    "runner retry reports successful save");
          });
      UBlockWorld runner_cold;
      require(
          world.ModifiedChunks.empty() &&
              storage.LoadTerrainColumn(column, runner_cold, folder.string(),
                                        *world.BlockRegistry, -17, -64) > 0 &&
              runner_cold.GetBlock(runner_cell) == 8,
          "runner retry persists resident edit");
      // The unload path must wait for real ACKs and reject an ACK for a
      // snapshot which changed while the worker owned its immutable bytes.
      world.ProceduralTemplate.AsyncChunkIo = true;
      world.Persistence->EnsureChunkIoInitialized();
      const auto drain = [&]()
      {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (storage.IsColumnSavePending(column))
        {
          require(std::chrono::steady_clock::now() < deadline, "async save ACK timeout");
          world.Persistence->TickAsyncChunkIo(world, 32, 6.0);
          std::this_thread::yield();
        }
      };
      const auto during = deleted + glm::ivec3(2, 0, 0);
      world.ModifiedChunks.insert(floor);
      require(!world.Persistence->TrySaveTerrainColumnForUnload(world, column) &&
                  storage.IsColumnSavePending(column), "enqueue cannot admit retirement");
      world.BlockWorld.SetBlock(during, 8);
      // Exercise both an unchanged I/O mode and a switch after submission.
      if (io_failure)
        world.ProceduralTemplate.AsyncChunkIo = false;
      drain();
      if (io_failure)
      {
        require(world.Persistence->PendingAsyncColumnSaveSlices.empty() &&
                    world.Persistence->UnloadSaveReceipts.at(column).complete &&
                    world.ModifiedChunks.count(floor),
                "switching to synchronous reads must still drain the old write ACK");
        world.ProceduralTemplate.AsyncChunkIo = true;
        fence_evidence["ack_after_sync_switch"] = true;
      }
      require(
          !world.Persistence->TrySaveTerrainColumnForUnload(world, column) &&
              storage.IsColumnSavePending(column) &&
              world.ModifiedChunks.count(floor),
          "new local edit must invalidate old ACK without clearing dirty "
          "state");
      drain();
      require(world.Persistence->TrySaveTerrainColumnForUnload(world, column) &&
                  world.BlockWorld.GetChunkManager().HasChunk(floor) &&
                  !world.ModifiedChunks.count(floor),
              "only the current completed save admits retirement");
      if (io_failure)
      {
        require(fs::create_directory(blocker), "async temp blocker is owned");
        std::ofstream(blocker / "fixture-blocker") << "keep this file";
        world.BlockWorld.SetBlock(during, BLOCK_AIR);
        world.ModifiedChunks.insert(floor);
        require(!world.Persistence->TrySaveTerrainColumnForUnload(world, column) &&
                    storage.IsColumnSavePending(column), "failed async save starts with RAM retained");
        drain();
        require(
            !world.Persistence->TrySaveTerrainColumnForUnload(world, column) &&
                !storage.IsColumnSavePending(column) &&
                world.BlockWorld.GetBlock(during) == BLOCK_AIR &&
                world.ModifiedChunks.count(floor) &&
                world.BlockWorld.GetChunkManager().HasChunk(floor),
            "failed completed batch cannot authorize retirement");
        require(fs::remove(blocker / "fixture-blocker") && fs::remove(blocker),
                "remove only the owned async blocker");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!world.Persistence->TrySaveTerrainColumnForUnload(world, column))
        {
          require(std::chrono::steady_clock::now() < deadline, "async recovery timeout");
          world.Persistence->TickAsyncChunkIo(world, 32, 6.0);
          std::this_thread::yield();
        }
      }
      UBlockWorld async_cold;
      require(storage.LoadTerrainColumn(column, async_cold, folder.string(),
                                       *world.BlockRegistry, -17, -64) > 0 &&
                  async_cold.GetBlock(during) == (io_failure ? BLOCK_AIR : 8),
              "actual async recovery persisted the newest edit");
      if (io_failure)
      {
        // A late write to the old folder must update its physical index but
        // cannot acknowledge a save or grant retirement in the new folder.
        world.ProceduralTemplate.MaxHeight = 15;
        for (int cy = -1; cy <= 0; ++cy)
        {
          const glm::ivec3 extra(0, cy, 0);
          UChunk frame(extra);
          if (cy == 0) frame.SetBlockLocal({1, 2, 3}, 8);
          const auto decoded = codec.Deserialize(
              codec.Serialize(extra, frame, *world.BlockRegistry).bytes,
              extra, *world.BlockRegistry);
          require(ApplyTerrainSliceLoad(world.BlockWorld, extra, &decoded, nullptr,
                                       {column, 1}, 1, false), "expanded save fixture");
        }
        require(storage.GetHighestChunkSliceOnDisk(folder.string(), column) == -2,
                "old folder index starts below the new queued ceiling");
        require(!world.Persistence->TrySaveTerrainColumnForUnload(world, column) &&
                    storage.IsColumnSavePending(column), "old-folder save is pending");
        const auto switched = root / "switched-folder";
        world.SetWorldFolderPath(switched.string());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!world.Persistence->TickDrainAsyncChunkIo(world, 32))
        {
          require(std::chrono::steady_clock::now() < deadline, "old-folder ACK drain timeout");
          std::this_thread::yield();
        }
        require(storage.GetHighestChunkSliceOnDisk(folder.string(), column) == 0,
                "late successful old-folder write updates its own index");
        require(!world.Persistence->TrySaveTerrainColumnForUnload(world, column) &&
                    storage.IsColumnSavePending(column),
                "old-folder ACK cannot grant new-folder retirement");
        drain();
        require(world.Persistence->TrySaveTerrainColumnForUnload(world, column),
                "new folder requires its own complete save");
        // Hold an older immutable terrain write while requesting a newer
        // cooperative save to the same folder. No synchronous phase may pass
        // this active write. RAII releases the worker on every assertion exit.
        auto gate = std::make_shared<AsyncSaveWriteProbeGate>();
        struct ReleaseGate
        {
          std::shared_ptr<AsyncSaveWriteProbeGate> value;
          ~ReleaseGate() { value->released.store(true, std::memory_order_release); }
        } release{gate};
        world.Persistence->AsyncChunkIo->SaveWriteProbeGate = gate;
        world.BlockWorld.SetBlock(during, 8);
        require(!world.Persistence->TrySaveTerrainColumnForUnload(world, column),
                "old snapshot is queued before the newer edit");
        const auto entered_by = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!gate->entered.load(std::memory_order_acquire))
        {
          require(std::chrono::steady_clock::now() < entered_by, "writer did not enter probe gate");
          std::this_thread::yield();
        }
        world.BlockWorld.SetBlock(during, BLOCK_AIR);
        world.ModifiedChunks.insert(floor);
        bool snapshot_refused = false;
        try { world.SaveSessionSnapshot(switched.string(), true); }
        catch (const std::runtime_error &error)
        {
          snapshot_refused = std::string(error.what()).find("Pending terrain I/O") != std::string::npos;
        }
        require(snapshot_refused && world.ModifiedChunks.count(floor) == 1,
                "full snapshot cannot bypass a held older writer");
        Progress fenced;
        world.BeginCooperativeSave(switched.string(), false);
        const bool terminal = world.TickCooperativeSave(fenced, 1);
        require(!terminal && !fenced.phases.empty() &&
                    fenced.phases.back() == "save_waiting_for_io" &&
                    world.ModifiedChunks.count(floor) == 1,
                "cooperative save must wait for active writes");
        gate->released.store(true, std::memory_order_release);
        world.Persistence->AsyncChunkIo->SaveWriteProbeGate.reset();
        const auto saved_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!world.TickCooperativeSave(fenced, 1))
        {
          require(std::chrono::steady_clock::now() < saved_by, "fenced save did not finish");
          std::this_thread::yield();
        }
        require(world.GetCooperativeSaveError().empty() && world.ModifiedChunks.empty() &&
                    world.Persistence->IsAsyncChunkIoQuiescent(),
                "new cooperative save must finish after the old batch");
        UBlockWorld final_cold;
        require(storage.LoadTerrainColumn(column, final_cold, switched.string(),
                                         *world.BlockRegistry, 15, -64) > 0 &&
                    final_cold.GetBlock(during) == BLOCK_AIR,
                "old writer cannot overwrite the newer cooperative edit");
        auto slow_gate = std::make_shared<AsyncSaveWriteProbeGate>();
        slow_gate->limit = std::chrono::seconds(20);
        ReleaseGate release_slow{slow_gate};
        world.Persistence->AsyncChunkIo->SaveWriteProbeGate = slow_gate;
        world.BlockWorld.SetBlock(during, 8);
        require(!world.Persistence->TrySaveTerrainColumnForUnload(world, column),
                "timeout probe queues its own older snapshot");
        const auto slow_entered_by = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!slow_gate->entered.load(std::memory_order_acquire))
        {
          require(std::chrono::steady_clock::now() < slow_entered_by, "slow gate not entered");
          std::this_thread::yield();
        }
        world.BlockWorld.SetBlock(during, BLOCK_AIR);
        world.ModifiedChunks.insert(floor);
        Progress timeout_progress;
        world.BeginCooperativeSave(switched.string(), false);
        const auto timed_at = std::chrono::steady_clock::now();
        while (!world.TickCooperativeSave(timeout_progress, 1))
        {
          require(std::chrono::steady_clock::now() - timed_at < std::chrono::seconds(13),
                  "save I/O wait must have a bounded error result");
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const double waited_seconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - timed_at).count();
        require(waited_seconds >= 9.99 && waited_seconds < 13.0,
                "native timeout must respect the actual ten-second wait bound");
        fence_evidence["timeout_seconds"] = waited_seconds;
        fence_evidence["timeout_phases"] = timeout_progress.phases;
        fence_evidence["fenced_save_phases"] = fenced.phases;
        require(!world.GetCooperativeSaveError().empty() &&
                    world.GetCooperativeSaveError().find("World files are still busy") != std::string::npos &&
                    world.ModifiedChunks.count(floor) == 1 &&
                    !world.Persistence->IsAsyncChunkIoQuiescent(),
                "I/O timeout cannot clear edits or pretend the writer stopped");
        for (const auto &phase : timeout_progress.phases)
          require(phase != "done" && phase != "save_metadata" && phase != "scan",
                  "I/O timeout cannot enter a synchronous save phase");
        slow_gate->released.store(true, std::memory_order_release);
        world.Persistence->AsyncChunkIo->SaveWriteProbeGate.reset();
        const auto drain_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!world.Persistence->TickDrainAsyncChunkIo(world, 8))
        {
          require(std::chrono::steady_clock::now() < drain_by, "timeout recovery drain");
          std::this_thread::yield();
        }
        Progress retried;
        world.BeginCooperativeSave(switched.string(), false);
        const auto retry_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!world.TickCooperativeSave(retried, 1))
        {
          require(std::chrono::steady_clock::now() < retry_by, "timeout recovery save");
          std::this_thread::yield();
        }
        UBlockWorld retry_cold;
        require(world.GetCooperativeSaveError().empty() && world.ModifiedChunks.empty() &&
                    world.Persistence->IsAsyncChunkIoQuiescent() &&
                    storage.LoadTerrainColumn(column, retry_cold, switched.string(),
                                              *world.BlockRegistry, 15, -64) > 0 &&
                    retry_cold.GetBlock(during) == BLOCK_AIR,
                "retry after I/O timeout must persist the newer edit");
        Progress late;
        world.BeginCooperativeSave(switched.string(), false);
        const auto chunks_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::find(late.phases.begin(), late.phases.end(), "chunks") == late.phases.end())
        {
          require(std::chrono::steady_clock::now() < chunks_by &&
                      !world.TickCooperativeSave(late, 1), "late-edit save reaches terrain phase");
          std::this_thread::yield();
        }
        world.BlockWorld.SetBlock(during, 8);
        world.ModifiedChunks.insert(floor);
        const glm::ivec3 late_column(1, 0, 0), late_floor(1, -4, 0);
        for (int cy = -4; cy <= 0; ++cy)
        {
          const glm::ivec3 extra(1, cy, 0);
          UChunk frame(extra);
          if (cy == -4) frame.SetBlockLocal({3, 2, 3}, 8);
          const auto decoded = codec.Deserialize(
              codec.Serialize(extra, frame, *world.BlockRegistry).bytes,
              extra, *world.BlockRegistry);
          require(ApplyTerrainSliceLoad(world.BlockWorld, extra, &decoded, nullptr,
                                       {late_column, 1}, 1, false), "late new-column fixture");
        }
        const auto late_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!world.TickCooperativeSave(late, 1))
        {
          require(std::chrono::steady_clock::now() < late_by, "late-edit completion bound");
          std::this_thread::yield();
        }
        require(world.ModifiedChunks.count(floor) && world.ModifiedChunks.count(late_floor),
                "save cannot acknowledge post-write edits or unlisted new columns");
        require(!world.GetCooperativeSaveError().empty(),
                "exit save must refuse to discard newer unsaved data");
        fence_evidence["late_exit_phases"] = late.phases;
        Progress latest;
        world.BeginCooperativeSave(switched.string(), false);
        const auto latest_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!world.TickCooperativeSave(latest, 1))
        {
          require(std::chrono::steady_clock::now() < latest_by, "late-edit retry bound");
          std::this_thread::yield();
        }
        UBlockWorld late_cold;
        require(world.GetCooperativeSaveError().empty() && world.ModifiedChunks.empty() &&
                    storage.LoadTerrainColumn(column, late_cold, switched.string(),
                                              *world.BlockRegistry, 15, -64) > 0 &&
                    storage.LoadTerrainColumn(late_column, late_cold, switched.string(),
                                              *world.BlockRegistry, 15, -64) > 0 &&
                    late_cold.GetBlock(during) == 8 &&
                    late_cold.GetBlock({19, -62, 3}) == 8,
                "retry persists both newer edit and unlisted column");
        // A resumable save may finish its cohort, but newer changes must be
        // retained for the following save rather than silently acknowledged.
        Progress background;
        world.BeginCooperativeSave(switched.string(), true);
        const auto background_by =
            std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::find(background.phases.begin(), background.phases.end(),
                         "save_metadata") == background.phases.end())
        {
          require(std::chrono::steady_clock::now() < background_by &&
                      !world.TickCooperativeSave(background, 1),
                  "resumable save reaches metadata");
          std::this_thread::yield();
        }
        world.BlockWorld.SetBlock(during, BLOCK_AIR);
        world.ModifiedChunks.insert(floor);
        const glm::ivec3 background_column(2, 0, 0), background_floor(2, -4, 0);
        for (int cy = -4; cy <= 0; ++cy)
        {
          const glm::ivec3 extra(2, cy, 0);
          UChunk frame(extra);
          if (cy == -4)
            frame.SetBlockLocal({3, 2, 3}, 8);
          const auto decoded = codec.Deserialize(
              codec.Serialize(extra, frame, *world.BlockRegistry).bytes, extra,
              *world.BlockRegistry);
          require(ApplyTerrainSliceLoad(world.BlockWorld, extra, &decoded,
                                        nullptr, {background_column, 1}, 1,
                                        false),
                  "background new-column fixture");
        }
        while (!world.TickCooperativeSave(background, 1))
        {
          require(std::chrono::steady_clock::now() < background_by,
                  "resumable save completion bound");
          std::this_thread::yield();
        }
        UBlockWorld background_cold;
        require(
            world.GetCooperativeSaveError().empty() &&
                world.ModifiedChunks.count(floor) &&
                world.ModifiedChunks.count(background_floor) &&
                storage.LoadTerrainColumn(column, background_cold,
                                          switched.string(),
                                          *world.BlockRegistry, 15, -64) > 0 &&
                background_cold.GetBlock(during) == 8 &&
                !fs::exists(storage.ChunkFilePath(switched.string(),
                                                  background_floor,
                                                  ChunkDiskFormat::Binary)),
            "resumable save retains newer edits outside its persisted cohort");
        Progress background_retry;
        world.BeginCooperativeSave(switched.string(), true);
        const auto background_retry_by =
            std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (world.CoopSession->CurrentPhase != UWorldCooperativeSession::Phase::ScanSaveChunks)
        {
          require(std::chrono::steady_clock::now() < background_retry_by &&
                      !world.TickCooperativeSave(background_retry, 1),
                  "resumable retry reached the drained save boundary");
          std::this_thread::yield();
        }
        // A writer admitted here could replace a newer session edit after
        // its dirty bit is cleared. A queued unload also returns false.
        require(!world.Persistence->TrySaveTerrainColumnForUnload(world, column) &&
                    !world.Persistence->RequestAsyncTerrainColumnSave(world, column) &&
                    !storage.IsColumnSavePending(column) &&
                    world.Persistence->PendingAsyncColumnSaveSlices.empty() &&
                    world.ModifiedChunks.count(floor),
                "no new unload or direct terrain writer after the session drain");
        fence_evidence["blocked_after_drain"] = true;
        while (!world.TickCooperativeSave(background_retry, 1))
        {
          require(std::chrono::steady_clock::now() < background_retry_by,
                  "resumable retry bound");
          std::this_thread::yield();
        }
        UBlockWorld background_retry_cold;
        require(world.GetCooperativeSaveError().empty() &&
                    world.ModifiedChunks.empty() &&
                    storage.LoadTerrainColumn(
                        column, background_retry_cold, switched.string(),
                        *world.BlockRegistry, 15, -64) > 0 &&
                    storage.LoadTerrainColumn(
                        background_column, background_retry_cold,
                        switched.string(), *world.BlockRegistry, 15, -64) > 0 &&
                    background_retry_cold.GetBlock(during) == BLOCK_AIR &&
                    background_retry_cold.GetBlock({35, -62, 3}) == 8,
                "resumable retry persists deletion and new column");
        fence_evidence["resumable_late_edit_phases"] = background.phases;
      }
      report["cases"].push_back(
          {{"kind", io_failure ? "write_failure" : "incomplete"},
           {"status", "PASS"},
           {"failure", error},
           {"failure_phases", failed.phases},
           {"recovery_phases", recovered.phases},
           {"files_preserved", before.size()},
           {"dirty_preserved", dirty.size()},
           {"cold_edit_preserved", true},
           {"unload_waited_for_ack", true},
           {"newer_edit_invalidated_ack", true},
           {"async_failure_retained", io_failure},
           {"async_cold_edit_preserved", true},
           {"folder_switch_checked", io_failure},
           {"cooperative_write_fence_checked", io_failure},
           {"full_core_save_failure_and_retry_checked", true},
           {"runner_failure_gates", runner_failures},
           {"runner_retry_checked", true},
           {"metadata_only_preserved_dirty", true},
           {"snapshot_fence_checked", io_failure},
           {"io_timeout_and_retry_checked", io_failure},
           {"write_fence_evidence", fence_evidence},
           {"late_edit_and_column_checked", io_failure}});
    }
    report["status"] = diagnostics_ok ? "PASS" : "FAIL";
  }
  catch (const std::exception &error)
  {
    report["error"] = error.what();
    if (fluid_arrival_stage)
      report["fluid_arrival_failure"] = {
          {"stage", fluid_arrival_stage}, {"async_io", fluid_arrival_async},
          {"frontier", fluid_arrival_frontier},
          {"section", {fluid_arrival_section.x, fluid_arrival_section.y, fluid_arrival_section.z}}};
  }
  std::ofstream(root / "report.json") << report.dump(2) << '\n';
}
} // namespace cutum
