#include "World/Core/WorldLoadDiagnostics.h"

#include "App/Platform/Log.h"
#include "App/Platform/WindowsMemoryCheckpoint.h"
#include "Core/Environment.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/NativeThreadStack.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkLoadScheduler.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Streaming/WorldStreaming.h"
#include "WorldGen/Core/CatalogConstructionComposition.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <numeric>
#include <sstream>
#include <vector>

namespace cutum
{

namespace
{

int SkyLightAtWorld(const UBlockWorld &block_world, glm::ivec3 world_pos)
{
  const glm::ivec3 chunk_coord = UChunkManager::WorldToChunk(world_pos);
  const UChunk *chunk = block_world.GetChunkManager().GetChunk(chunk_coord);
  if (!chunk)
  {
    return 0;
  }
  return chunk->GetSkyLightLocal(UChunkManager::WorldToLocal(world_pos));
}

size_t CountLoadedChunks(const UBlockWorld &block_world)
{
  size_t count = 0;
  block_world.GetChunkManager().ForEachChunk(
      [&](const UChunk &) { ++count; });
  return count;
}

std::string FormatWorldLoadDiagLine(const std::string &phase, const UWorld &world,
                                    const std::optional<glm::vec3> &camera_pos)
{
  const UWorldMeshService &mesh = world.GetMeshService();
  const UChunkManager &chunks = world.GetBlockWorld().GetChunkManager();
  // Skip full-world scans on save/shutdown — CountNonAir (and even chunk
  // iteration under worker contention) can stall and look like a hang.
  const bool skip_world_scan =
      phase == "drain_async_io" || phase == "scan_save_chunks" ||
      phase == "save_chunks" || phase == "save_metadata" || phase == "done" ||
      phase == "init" || phase == "prepare_enter" || phase == "prepare_view" ||
      phase == "finalize_world" || phase == "mesh_warmup" ||
      phase == "post_load_analysis" || phase == "streaming_handoff";
  std::ostringstream out;
  out << "[WorldLoad] phase=" << phase
      << " chunks="
      << (skip_world_scan ? 0 : CountLoadedChunks(world.GetBlockWorld()))
      << " blocks_non_air="
      << (skip_world_scan ? 0 : world.GetBlockWorld().CountNonAir())
      << " mesh_dirty=" << mesh.GetDirtyCount()
      << " mesh_in_flight=" << mesh.GetAsyncInFlightCount()
      << " greedy_cache=" << mesh.GetGreedyCacheSize()
      << " greedy_batches="
      << (skip_world_scan
              ? 0
              : (mesh.GetCache().GetGreedyOpaqueCutoutRefs().size() +
                 mesh.GetCache().GetGreedyTransparentRefs().size()))
      << " greedy_vertices="
      << (skip_world_scan ? 0 : mesh.GetGreedyVertexCount())
      << " flat_rebuild_ms=" << mesh.GetLastFlatRebuildMs()
      << " resident_terrain_columns=" << chunks.GetResidentTerrainColumnCount()
      << " resident_geometry_columns=" << chunks.GetResidentGeometryColumnCount()
      << " resident_sections=" << chunks.GetResidentChunkCount();
  if (skip_world_scan)
  {
    out << " world_scan_skipped=1";
  }
  if (phase == "streaming_handoff")
  {
    out << " enter_session_active=" << world.IsEnterSessionActive()
        << " enter_lit_gate_active=" << world.IsEnterLitGateActive()
        << " streaming_enabled=" << world.IsStreamingEnabled();
    const UWorldStreaming *streaming = world.GetStreamingService();
    if (const auto *streamer = streaming ? streaming->GetStreamer() : nullptr)
    {
      out << " terrain_column_admission_limit="
          << streamer->GetTerrainColumnAdmissionLimit();
    }
  }
  if (camera_pos)
  {
    out << " camera=(" << camera_pos->x << "," << camera_pos->y << ","
        << camera_pos->z << ")";
  }
  return out.str();
}

} // namespace

void UWorldStreaming::LogWorldMemoryPhase(const UWorld &world, const char *phase,
                                         bool log_relight_census) const
{
  if (!IsEnvironmentFlagEnabled("CUBATARIUM_WORLD_MEMORY_PHASES") ||
      !world.HasBlockRegistry() || !world.MeshService || !world.Persistence)
    return;
  try
  {
    const auto started = std::chrono::steady_clock::now();
    const auto before = ReadWindowsProcessMemory(true);
    const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    std::ostringstream engine_line;
    NameStorageEnvelope terrain;
    UChunkMeshCache::PublicationStorage mesh;
    const auto &mesh_cache = world.MeshService->GetCache();
    {
      std::unordered_set<const SectionLightVolume *> world_volumes;
      terrain = AppendTerrainStorageCensus(world, focus, engine_line, &world_volumes);
      mesh = mesh_cache.InspectPublicationStorage(world_volumes);
    }
    UWorldPersistence::TerrainIoMemorySnapshot io;
    constexpr size_t identity_capacity = 4096;
    {
      std::vector<AsyncIoStorageIdentity> identities(identity_capacity);
      io = world.Persistence->InspectTerrainIoMemory(world.GetBlockWorld().GetChunkManager(),
                                                     identities.data(), identities.size());
    }
    CatalogResourceRoots roots;
    roots.registry = &world.GetBlockRegistry();
    const auto catalog = MeasureCatalogStorage(nullptr, 0, nullptr, 0, {}, roots);
    const auto registry = BoundRetainedCatalogRequests(catalog);
    const auto slots = [](const auto &bytes) {
      return std::accumulate(bytes.begin(), bytes.end(), size_t{0});
    };
    const auto &queues = io.queues;
    NameStorageEnvelope queued{0, !queues.io || queues.retained_supported, queues.overflow};
    for (const auto bytes : {queues.callable_bytes, queues.queued_backing, queues.completed_backing,
                             queues.shared_bytes, queues.warmup_requested, slots(queues.pool_queue_bytes),
                             slots(queues.completed_slots_bytes)})
      NameStorageAdd(queued, bytes);
    auto named = terrain;
    named.supported &= queued.supported && io.index.supported &&
                       io.flag_columns.supported && registry.supported;
    named.overflow |= queued.overflow || io.flag_columns.overflow || registry.overflow;
    for (const auto bytes : {queued.requested, io.index.requested, io.flag_columns.requested,
                            registry.requested_heap_upper})
      NameStorageAdd(named, bytes);
    auto with_publications = named;
    for (const auto part : {mesh.published_cpu, mesh.awaiting_cpu, mesh.returned_cpu,
                            mesh.synchronous_delivery_cpu, mesh.packed_delivery_cpu,
                            mesh.light_outside_world})
    {
      with_publications.supported &= part.supported;
      with_publications.overflow |= part.overflow;
      NameStorageAdd(with_publications, part.requested);
    }
    const auto generation = ChunkScheduler ? ChunkScheduler->InspectReadyStorage() :
        UChunkLoadScheduler::ReadyStorageSnapshot{};
    auto with_retained_payloads = with_publications;
    // Terrain already counts the mesh result slots. These are the distinct
    // captured backing, completed mesh backing, and generation queue owners.
    for (const auto part : {mesh.capture_cache.backing, mesh.completed_result_backing,
                            generation.slots, generation.backing})
    {
      with_retained_payloads.supported &= part.supported;
      with_retained_payloads.overflow |= part.overflow;
      NameStorageAdd(with_retained_payloads, part.requested);
    }
    const size_t live_generation = generation.live_budget_backing.value_or(0);
    const size_t ready_in_generation_budget = generation.ready_budget_backing.requested;
    const bool generation_join_supported = !ChunkScheduler || (
        generation.live_budget_backing.has_value() && generation.ready_budget_backing.supported &&
        !generation.ready_budget_backing.overflow && ready_in_generation_budget <= live_generation &&
        ready_in_generation_budget <= generation.backing.requested);
    const size_t generation_outside_ready =
        generation_join_supported ? live_generation - ready_in_generation_budget : 0;
    auto with_generation_work = with_retained_payloads;
    with_generation_work.supported &= generation_join_supported;
    NameStorageAdd(with_generation_work, generation_outside_ready);
    auto with_mesh_snapshot_owners = with_generation_work;
    for (const auto part : {mesh.mesh_task_allocator, mesh.gpu_pending_host})
    {
      with_mesh_snapshot_owners.supported &= part.supported;
      with_mesh_snapshot_owners.overflow |= part.overflow;
      NameStorageAdd(with_mesh_snapshot_owners, part.requested);
    }
    NameStorageAdd(with_mesh_snapshot_owners, mesh.mesh_tasks.live_bytes);
    const auto stock_mesh_upper = UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper();
    const auto mesh_workers = mesh_cache.GetAsyncBuilderWorkerCount();
    const auto work_slot_limit = UPipelineAdmission::Get().ReadReservations().work_slot_limit;
    const auto stock_mesh_worker_limit = std::min(mesh_workers, work_slot_limit);

    const auto stack_observation = InspectNativeThreadStacks();
    size_t stack_sampled = 0, stack_reserved = 0, stack_committed = 0, stack_guard = 0;
    for (const auto &stack : stack_observation.rows)
    {
      stack_sampled += stack.sampled;
      stack_reserved += stack.reserved;
      stack_committed += stack.committed;
      stack_guard += stack.guard;
    }
    const auto platform = ReadWindowsMemoryCheckpoint();
    const auto after = ReadWindowsProcessMemory(true);
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - started).count();

    const auto engine = engine_line.str();
    if (log_relight_census)
      CubatariumLogInfo("RelightCensus", engine);
    const nlohmann::json report{
        {"schema", "world-memory-phase.v1"}, {"phase", phase},
        {"process_id", platform.processId}, {"frame_epoch", world.GetStreamingFrameEpoch()},
        {"world_epoch", world.MeshService->GetCache().GetCaptureStore().WorldEpoch()},
        {"focus", {focus.x, focus.y, focus.z}}, {"movement_speed", world.GetLastMovementSpeed()},
        {"resident_terrain_columns", world.GetBlockWorld().GetChunkManager().GetResidentTerrainColumnCount()},
        {"streaming_census", engine}, {"sample_micros", elapsed},
        {"named_source", {{"supported", named.supported && !named.overflow},
            {"streaming_bytes", terrain.requested}, {"queued_and_ready_io_bytes", queued.requested},
            {"disk_index_bytes", io.index.requested}, {"flag_table_bytes", io.flag_columns.requested},
            {"registry_upper_bytes", registry.requested_heap_upper}, {"sum_bytes", named.requested}}},
        {"mesh_publications", {{"supported", with_publications.supported && !with_publications.overflow},
            {"published_sections", mesh.published}, {"awaiting_sections", mesh.awaiting},
            {"prior_with_awaiting", mesh.prior_with_awaiting},
            {"packed_prior_with_awaiting", mesh.packed_prior_with_awaiting},
            {"published_cpu_bytes", mesh.published_cpu.requested},
            {"pending_publication_notices", mesh.pending_publication_notices},
            {"embedded_notice_bytes", mesh.embedded_notice_bytes},
            {"awaiting_cpu_bytes", mesh.awaiting_cpu.requested},
            {"returned_cpu_bytes", mesh.returned_cpu.requested}, {"returned_results", mesh.returned},
            {"synchronous_delivery", mesh.synchronous_delivery},
            {"synchronous_delivery_cpu_bytes", mesh.synchronous_delivery_cpu.requested},
            {"packed_delivery_cpu_bytes", mesh.packed_delivery_cpu.requested},
            {"packed_delivery_slot_bytes", mesh.packed_delivery_slot_bytes},
            {"awaiting_admission_charge_bytes", mesh_cache.GetGeometryAwaitingLightBytes()},
            {"awaiting_packed_slots", mesh.awaiting_packed_slots},
            {"awaiting_packed_slot_bytes", mesh.awaiting_packed_slot_bytes},
            {"light_references", mesh.light_references}, {"distinct_lights", mesh.distinct_lights},
            {"world_shared_lights", mesh.world_shared_lights},
            {"light_outside_world_bytes", mesh.light_outside_world.requested},
            {"named_with_publication_bytes", with_publications.requested}}},
        {"retained_payloads", {{"supported", with_retained_payloads.supported && !with_retained_payloads.overflow},
            {"capture_cache_entries", mesh.capture_cache.entries},
            {"capture_cache_credits", mesh.capture_cache.credits},
            {"capture_cache_heap_bytes", mesh.capture_cache.backing.requested},
            {"completed_mesh_results", mesh.completed_results},
            {"completed_mesh_slot_capacity", mesh.completed_slot_capacity},
            {"completed_mesh_credits", mesh.completed_result_credits},
            {"completed_mesh_slot_heap_bytes_in_streaming", mesh.completed_result_slots.requested},
            {"completed_mesh_backing_bytes", mesh.completed_result_backing.requested},
            {"generation_ready_results", generation.ready},
            {"generation_completed_slot_capacity", generation.capacity},
            {"generation_slot_heap_bytes", generation.slots.requested},
            {"generation_ready_buffer_heap_bytes", generation.backing.requested},
            {"named_with_retained_payloads_bytes", with_retained_payloads.requested}}},
        {"stock_cpu_mesh_working_storage", {
            {"supported", stock_mesh_upper.supported && !stock_mesh_upper.overflow},
            {"mesh_worker_count", mesh_workers}, {"shared_work_slot_limit", work_slot_limit},
            {"running_stock_worker_limit", stock_mesh_worker_limit},
            {"per_running_worker_requested_upper_bytes", stock_mesh_upper.requested},
            {"world_requested_upper_bytes", stock_mesh_worker_limit * stock_mesh_upper.requested}}},
        {"generation_buffer_owners", {
            {"scheduler_present", bool(ChunkScheduler)},
            {"supported", with_generation_work.supported && !with_generation_work.overflow},
            {"live_budget_buffer_heap_bytes", live_generation},
            {"ready_in_budget_buffer_heap_bytes", ready_in_generation_budget},
            {"outside_ready_budget_buffer_heap_bytes", generation_outside_ready},
            {"named_with_generation_work_bytes", with_generation_work.requested}}},
        {"mesh_snapshot_owners", {
            {"supported", with_mesh_snapshot_owners.supported && !with_mesh_snapshot_owners.overflow},
            {"snapshot_bytes", sizeof(ChunkMeshSnapshot)},
            {"task_count", mesh.mesh_tasks.live_allocations},
            {"task_requested_bytes", mesh.mesh_tasks.live_bytes},
            {"task_allocator_requested_bytes", mesh.mesh_task_allocator.requested},
            {"ready_gpu_snapshots", mesh.completed_gpu_snapshots},
            {"ready_gpu_snapshots_bytes_in_completed", mesh.completed_gpu_snapshots * sizeof(ChunkMeshSnapshot)},
            {"gpu_pending_snapshots", mesh.gpu_pending_snapshots},
            {"gpu_pending_queue_requested_bytes", mesh.gpu_pending_queue_requested_bytes},
            {"gpu_pending_host_requested_bytes", mesh.gpu_pending_host.requested},
            {"named_with_mesh_snapshot_owners_bytes", with_mesh_snapshot_owners.requested}}},
        {"io", {{"present", queues.io != 0}, {"retained_supported", queued.supported && !queued.overflow},
            {"active_workers", queues.active}, {"active_storage_complete", queues.supported},
            {"identity_capacity", identity_capacity}, {"scratch_exhausted", queues.scratch_exhausted},
            {"shared_blocks", queues.shared_blocks}, {"shared_aliases", queues.shared_aliases},
            {"callable_bytes", queues.callable_bytes}, {"queued_backing_bytes", queues.queued_backing},
            {"completed_backing_bytes", queues.completed_backing}, {"shared_bytes", queues.shared_bytes},
            {"warmup_bytes", queues.warmup_requested}, {"pool_slots_bytes", slots(queues.pool_queue_bytes)},
            {"completion_slots_bytes", slots(queues.completed_slots_bytes)},
            {"admitted_slots", queues.admitted_slots}, {"completed", queues.completed}, {"queued", queues.queued},
            {"pending_read_columns", io.pending_reads}, {"pending_save_columns", io.pending_saves},
            {"save_receipts", io.save_receipts}, {"resident_save_holds", io.resident_save_holds},
            {"restore_sections", io.restore_sections}, {"restore_payload_bytes", io.restore_payload_bytes},
            {"disk_index_columns", io.index.columns}, {"disk_index_slices", io.index.slices}}},
        {"registered_stacks", {{"registered", stack_observation.registered}, {"sampled", stack_sampled},
            {"matched_threads", stack_observation.matched}, {"process_threads", stack_observation.processThreads},
            {"process_threads_observed", stack_observation.processThreadsObserved},
            {"reserved_bytes", stack_reserved}, {"committed_bytes", stack_committed}, {"guard_bytes", stack_guard}}},
        {"process_before", DescribeWindowsProcessCommit(before)}, {"process_after", DescribeWindowsProcessCommit(after)},
        {"windows", DescribeWindowsMemoryCheckpoint(platform)},
        {"gpu", DescribeWindowsGpuMemory(platform.driver)}};
    CubatariumLogInfo("WorldMemoryPhase", report.dump());
  }
  catch (const std::exception &error)
  {
    CubatariumLogError("WorldMemoryPhase", error.what());
  }
}

void LogWorldMemoryPhase(const char *phase, const UWorld &world)
{
  if (const auto *streaming = world.GetStreamingService())
    streaming->LogWorldMemoryPhase(world, phase);
}

void LogWorldLoadDiag(const std::string &phase, const UWorld &world,
                      const std::optional<glm::vec3> &camera_pos)
{
  const std::string line = FormatWorldLoadDiagLine(phase, world, camera_pos);
  CubatariumLogInfo("WorldLoad", line);
  if (phase == "streaming_handoff" && UWorld::IsColumnHistoryDiagnosticsEnabled())
  {
    CubatariumLogInfo("ColumnHistory", "event=handoff frame_epoch=" +
                      std::to_string(world.GetStreamingFrameEpoch()) +
                      world.FormatColumnHistoryWindow());
  }
  if (phase == "streaming_handoff")
    LogWorldMemoryPhase("streaming_handoff", world);
  std::cerr << line << std::endl;
}

void WarnIfTerrainMeshesMissing(const UWorld &world, const std::string &context)
{
  const UWorldMeshService &mesh = world.GetMeshService();
  const size_t cache_size = mesh.GetGreedyCacheSize();
  const size_t batch_count =
      mesh.GetCache().GetGreedyOpaqueCutoutRefs().size() +
      mesh.GetCache().GetGreedyTransparentRefs().size();
  // Check meshes first: CountNonAir under streamer/mesh worker contention can
  // stall for minutes and looks like a hang on PrepareView.
  if (cache_size > 0 || batch_count > 0)
  {
    return;
  }
  const size_t blocks = world.GetBlockWorld().CountNonAir();
  if (blocks == 0)
  {
    return;
  }
  std::ostringstream msg;
  msg << context << ": terrain blocks present (" << blocks
      << ") but greedy meshes are empty (cache=" << cache_size
      << " batches=" << batch_count << " dirty=" << mesh.GetDirtyCount()
      << " in_flight=" << mesh.GetAsyncInFlightCount() << ")";
  CubatariumLogInfo("WorldLoad", msg.str());
  std::cerr << "[WorldLoad] WARNING: " << msg.str() << std::endl;
}

void WarnIfSpawnSkylightMissing(const UWorld &world, const std::string &context)
{
  const size_t blocks = world.GetBlockWorld().CountNonAir();
  if (blocks == 0)
  {
    return;
  }
  const glm::ivec3 feet = world.GetPreferredLoadFocusBlock();
  const std::optional<int> top_y = world.FindHighestSolidY(feet.x, feet.z);
  if (!top_y)
  {
    return;
  }
  // Skylight is stored in transparent voxels; probe open air above the surface.
  const glm::ivec3 probe(feet.x, *top_y + 1, feet.z);
  if (SkyLightAtWorld(world.GetBlockWorld(), probe) > 0)
  {
    return;
  }
  // Fallback: any skylight in the spawn column above the surface.
  for (int y = *top_y + 1; y <= *top_y + 8; ++y)
  {
    if (SkyLightAtWorld(world.GetBlockWorld(), glm::ivec3(feet.x, y, feet.z)) > 0)
    {
      return;
    }
  }
  std::ostringstream msg;
  msg << context << ": terrain blocks present (" << blocks
      << ") but spawn skylight is zero above surface at (" << probe.x << ", "
      << probe.y << ", " << probe.z << ")";
  CubatariumLogInfo("WorldLoad", msg.str());
  std::cerr << "[WorldLoad] WARNING: " << msg.str() << std::endl;
}

} // namespace cutum
