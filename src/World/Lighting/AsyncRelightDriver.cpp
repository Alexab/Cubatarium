#include "World/Lighting/AsyncRelightDriver.h"

#include "Core/Environment.h"
#include "Core/FrameDeadline.h"
#include "Core/Platform/Log.h"
#include "Core/Jobs/SharedCpuJobPool.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Lighting/AsyncRelightBuilder.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/ColumnRelightInputs.h"
#include "World/Lighting/DenseSkyRows.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightChangeSet.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnFrameObservation.h"
#include "World/Streaming/ColumnRelightInstallDomain.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/WorldStreaming.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

struct UAsyncRelightDriver::DrainBudget
{
  bool Moving{false};
  bool EnterPass{false};
  int VbNoTicketN{0};
  int VbFocusN{0};
  int VbStalledN{0};
  bool ConsumeMode{false};
  int RelightApplyCap{0};
  int PlFocusN{0};
  bool DeferSide{false};
  double UnitMsPrev{0.0};
  double LightUnitMsPrev{0.0};
  double InstallUnitMsPrev{0.0};
  int ReadyAtStart{0};
  int FifoSoftCap{0};
  bool ThroughputMode{false};
  double SliceMs{0.0};
  int EarnedCap{0};
};

struct UAsyncRelightDriver::ApplyPreparation
{
  LightChangeSet Changes;
  std::vector<glm::ivec3> StaleMesh;
  std::vector<glm::ivec3> FirstMesh;
  std::unordered_map<glm::ivec2, glm::ivec2, UWorld::GroundColumnHash>
      BoundaryBands;
  std::vector<std::shared_ptr<SectionLightVolume>> ResidentVolumes;
  std::shared_ptr<const RelightComputeResult> Proof;
  int AirOutputs{0};
};

namespace
{

using Clock = std::chrono::high_resolution_clock;

double ElapsedMs(Clock::time_point t0, Clock::time_point t1)
{
  return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void AccumulateRelightEnqueueTimings(PhysicsTelemetry &telemetry,
                                     const AsyncRelightEnqueueTimings &timings)
{
  telemetry.RelightCaptureLockWaitMs += timings.capture_lock_wait_ms;
  telemetry.RelightSnapshotCopyMs += timings.snapshot_copy_ms;
  telemetry.RelightDependencyStampMs += timings.dependency_stamp_ms;
  telemetry.RelightSubmitSetupMs += timings.submit_setup_ms;
  telemetry.RelightQueueSubmitMs += timings.queue_submit_ms;
}

bool TraceMeshOwnersEnabled()
{
  return IsEnvironmentFlagEnabled("CUBATARIUM_MESH_OWNER_TRACE");
}

void LogMeshOwnerRelightResult(uint64_t epoch,
                               const RelightComputeResult &result, int changed,
                               int certificates)
{
  const auto &spec = result.retry_spec;
  if (!epoch || !TraceMeshOwnersEnabled() || !spec.column_center_only ||
      spec.block_positions.empty())
  {
    return;
  }
  uint64_t geometry = 14695981039346656037ull;
  uint64_t light = geometry;
  const auto mix = [](uint64_t &tag, uint64_t value)
  { tag = (tag ^ value) * 1099511628211ull; };
  for (const auto &stamp : result.read_set)
  {
    mix(geometry, stamp.coord.x);
    mix(geometry, stamp.coord.y);
    mix(geometry, stamp.coord.z);
    mix(geometry, stamp.incarnation);
    mix(geometry, static_cast<uint64_t>(stamp.missingEvidence));
    mix(geometry, stamp.readsContent);
    if (stamp.readsContent)
    {
      mix(geometry, static_cast<uint64_t>(stamp.contentInput));
      mix(geometry, stamp.content);
    }
    mix(light, stamp.readsLight);
    if (stamp.readsLight)
    {
      mix(light, stamp.lightIncarnation);
      mix(light, stamp.light);
    }
  }
  const auto pos = UChunkManager::WorldToChunk(spec.block_positions.front());
  CubatariumLogInfo(
      "MeshOwnerResult",
      "epoch=" + std::to_string(epoch) + " column=" + std::to_string(pos.x) +
          "," + std::to_string(pos.z) + " job=" + std::to_string(result.job_id) +
          " band=" + std::to_string(spec.min_world_y) + "," +
          std::to_string(spec.max_world_y) +
          " inputs=" + std::to_string(result.read_set.size()) +
          " geometry=" + std::to_string(geometry) +
          " light=" + std::to_string(light) +
          " unknown=" + std::to_string(result.unknown_input_chunks) +
          " complete=" + std::to_string(result.inputs_complete) +
          " outputs=" + std::to_string(result.chunks.size()) +
          " stale=" + std::to_string(changed < 0) +
          " changed=" + std::to_string(changed) +
          " certificates=" + std::to_string(certificates));
}

void AuditChunkLightDelta(const RelightComputeResult &result,
                          const RelightChunkLightData &chunk_data,
                          const UChunk &chunk)
{
  const auto &before = chunk.GetLightData();
  uint64_t sky_changed_n = 0;
  uint64_t block_changed_n = 0;
  int first_changed_index = -1;
  uint8_t first_before = 0;
  uint8_t first_after = 0;
  std::array<uint64_t, 6> boundary_sky_changed{};
  std::array<uint64_t, 6> boundary_block_changed{};
  std::string boundary_samples;
  int boundary_sample_n = 0;
  for (int i = 0; i < CHUNK_VOLUME; ++i)
  {
    const uint8_t old_packed = before[static_cast<size_t>(i)];
    const uint8_t new_packed = chunk_data.light_packed[static_cast<size_t>(i)];
    const int local_x = i % CHUNK_SIZE;
    const int local_y = (i / CHUNK_SIZE) % CHUNK_SIZE;
    const int local_z = i / (CHUNK_SIZE * CHUNK_SIZE);
    bool relevant_changed = false;
    const bool sky_changed =
        result.include_skylight && (old_packed & 0x0F) != (new_packed & 0x0F);
    const bool block_changed =
        result.include_block_light && (old_packed >> 4) != (new_packed >> 4);
    if (sky_changed)
    {
      ++sky_changed_n;
      relevant_changed = true;
    }
    if (block_changed)
    {
      ++block_changed_n;
      relevant_changed = true;
    }
    if (first_changed_index < 0 && relevant_changed)
    {
      first_changed_index = i;
      first_before = old_packed;
      first_after = new_packed;
    }
    if (!sky_changed && !block_changed)
    {
      continue;
    }
    const std::array<bool, 6> on_boundary = {
        local_x == 0, local_x == CHUNK_SIZE - 1,
        local_y == 0, local_y == CHUNK_SIZE - 1,
        local_z == 0, local_z == CHUNK_SIZE - 1};
    const glm::ivec3 world_pos =
        chunk_data.coord * CHUNK_SIZE + glm::ivec3(local_x, local_y, local_z);
    for (size_t face = 0; face < on_boundary.size(); ++face)
    {
      if (!on_boundary[face])
      {
        continue;
      }
      if (sky_changed)
      {
        ++boundary_sky_changed[face];
      }
      if (block_changed)
      {
        ++boundary_block_changed[face];
      }
      if (boundary_sample_n < 12)
      {
        if (!boundary_samples.empty())
        {
          boundary_samples += ";";
        }
        boundary_samples += "(" + std::to_string(world_pos.x) + "," +
                            std::to_string(world_pos.y) + "," +
                            std::to_string(world_pos.z) +
                            ")=" + std::to_string(old_packed) + "->" +
                            std::to_string(new_packed);
        ++boundary_sample_n;
      }
    }
  }
  if (sky_changed_n > 0 || block_changed_n > 0)
  {
    const int local_x = first_changed_index % CHUNK_SIZE;
    const int local_y = (first_changed_index / CHUNK_SIZE) % CHUNK_SIZE;
    const int local_z = first_changed_index / (CHUNK_SIZE * CHUNK_SIZE);
    const glm::ivec3 first_world =
        chunk_data.coord * CHUNK_SIZE + glm::ivec3(local_x, local_y, local_z);
    CubatariumLogInfo(
        "RelightAudit",
        "light_delta job=" + std::to_string(result.job_id) + " coord=(" +
            std::to_string(chunk_data.coord.x) + "," +
            std::to_string(chunk_data.coord.y) + "," +
            std::to_string(chunk_data.coord.z) +
            ") sky_voxels=" + std::to_string(sky_changed_n) +
            " block_voxels=" + std::to_string(block_changed_n) + " first=(" +
            std::to_string(first_world.x) + "," +
            std::to_string(first_world.y) + "," +
            std::to_string(first_world.z) +
            ") packed=" + std::to_string(first_before) + "->" +
            std::to_string(first_after) +
            " boundary_sky=" + std::to_string(boundary_sky_changed[0]) + "," +
            std::to_string(boundary_sky_changed[1]) + "," +
            std::to_string(boundary_sky_changed[2]) + "," +
            std::to_string(boundary_sky_changed[3]) + "," +
            std::to_string(boundary_sky_changed[4]) + "," +
            std::to_string(boundary_sky_changed[5]) +
            " boundary_block=" + std::to_string(boundary_block_changed[0]) +
            "," + std::to_string(boundary_block_changed[1]) + "," +
            std::to_string(boundary_block_changed[2]) + "," +
            std::to_string(boundary_block_changed[3]) + "," +
            std::to_string(boundary_block_changed[4]) + "," +
            std::to_string(boundary_block_changed[5]) + " boundary_samples=" +
            (boundary_samples.empty() ? "none" : boundary_samples));
  }
}

void AuditSlicePostInstall(const UWorld &world, UWorldMeshService *mesh,
                           const RelightComputeResult &result,
                           const RelightChunkLightData &chunk_data,
                           const UChunk &chunk, bool installed,
                           int &audit_unsatisfied_solid_n,
                           int &audit_ownerless_solid_n)
{
  const glm::ivec2 column(chunk_data.coord.x, chunk_data.coord.z);
  const bool drawable = mesh && mesh->HasDrawableGreedyMesh(chunk_data.coord);
  const bool provisional_light_preview =
      mesh && mesh->GetCache().HasProvisionalLightPreview(chunk_data.coord);
  const bool satisfying =
      mesh && mesh->HasMeshSatisfyingColumnReady(chunk_data.coord);
  const bool dirty = mesh && mesh->GetCache().IsChunkMeshDirty(chunk_data.coord);
  const bool mesh_inflight =
      mesh && mesh->HasInflightMeshBuild(chunk_data.coord);
  const bool gpu_pending = mesh && mesh->IsPendingGpuApply(chunk_data.coord);
  const bool gpu_extract = mesh && mesh->IsGpuExtractInFlight(chunk_data.coord);
  const bool capture_pending =
      mesh && mesh->GetCache().HasPendingCaptureWork(chunk_data.coord);
  int32_t dirty_queue_index = -1;
  int32_t dirty_queue_size = 0;
  const uint8_t dirty_queue_kind =
      mesh ? mesh->GetCache().GetDirtyQueueTrace(
                 chunk_data.coord, dirty_queue_index, dirty_queue_size)
           : 0;
  const uint64_t dirty_queue_age_frames =
      mesh ? mesh->GetCache().GetDirtyQueueAgeFrames(chunk_data.coord) : 0;
  const auto &flow_scheduler = world.GetColumnFlowExecutor().Scheduler();
  const bool first_mesh_ticket =
      flow_scheduler.Contains(column, ColumnWorkKind::FirstMesh);
  const bool relight_ticket =
      flow_scheduler.Contains(column, ColumnWorkKind::RelightThenMesh) ||
      flow_scheduler.Contains(column, ColumnWorkKind::PromoteRelight);
  const bool mesh_owner = dirty || mesh_inflight || gpu_pending ||
                          gpu_extract || capture_pending || first_mesh_ticket;
  if (chunk.GetNonAirCount() > 0 && !drawable && !satisfying)
  {
    ++audit_unsatisfied_solid_n;
    if (!mesh_owner)
    {
      ++audit_ownerless_solid_n;
    }
  }
  const MeshPublishRevs published =
      mesh ? mesh->GetCache().GetMeshPublishRevs(chunk_data.coord)
           : MeshPublishRevs{};
  const ChunkRenderDemandRecord *demand =
      world.GetRenderDemandStore().Find(chunk_data.coord);
  const uint64_t settled_rev = demand ? demand->settled_light_rev : 0;
  const bool has_settled = demand && demand->has_settled_light;
  const uint64_t meshed_light =
      mesh ? mesh->GetCache().GetMeshedLightRevision(chunk_data.coord) : 0;
  CubatariumLogInfo(
      "RelightAudit",
      "slice job=" + std::to_string(result.job_id) + " coord=(" +
          std::to_string(chunk_data.coord.x) + "," +
          std::to_string(chunk_data.coord.y) + "," +
          std::to_string(chunk_data.coord.z) +
          ") non_air=" + std::to_string(chunk.GetNonAirCount()) +
          " installed=" + std::to_string(installed) +
          " drawable=" + std::to_string(drawable) +
          " provisional_light_preview=" +
          std::to_string(provisional_light_preview) +
          " satisfying=" + std::to_string(satisfying) +
          " dirty=" + std::to_string(dirty) +
          " mesh_inflight=" + std::to_string(mesh_inflight) +
          " gpu_pending=" + std::to_string(gpu_pending) +
          " gpu_extract=" + std::to_string(gpu_extract) +
          " capture_pending=" + std::to_string(capture_pending) +
          " raa_pending=" +
          std::to_string(mesh &&
                         mesh->IsRemeshAfterApplyPending(chunk_data.coord)) +
          " mesh_revision=" +
          std::to_string(mesh ? mesh->GetChunkMeshRevision(chunk_data.coord)
                              : 0) +
          " active_source_revision=" +
          std::to_string(mesh ? mesh->GetCache().GetInflightSourceRevision(
                                    chunk_data.coord)
                              : 0) +
          " scheduled_this_frame=" +
          std::to_string(mesh && mesh->GetCache().WasScheduledThisFrame(
                                     chunk_data.coord)) +
          " dirty_queue=" + std::to_string(dirty_queue_kind) + ":" +
          std::to_string(dirty_queue_index) + "/" +
          std::to_string(dirty_queue_size) +
          " dirty_age_frames=" + std::to_string(dirty_queue_age_frames) +
          " first_mesh_ticket=" + std::to_string(first_mesh_ticket) +
          " relight_ticket=" + std::to_string(relight_ticket) +
          " field_light_rev=" + std::to_string(chunk.GetLightFieldRevision()) +
          " settled=" + std::to_string(has_settled) + ":" +
          std::to_string(settled_rev) +
          " published=" + std::to_string(published.geom_rev) + ":" +
          std::to_string(published.light_rev) +
          " meshed_light_rev=" + std::to_string(meshed_light));
}

void AuditSliceHandoff(const UWorld &world, UWorldMeshService &mesh,
                       const UWorldPersistence *persistence,
                       const RelightComputeResult &result,
                       const std::vector<glm::ivec3> &relit_coords,
                       const std::vector<glm::ivec2> &primary_grounds,
                       const LightChangeSet &light_changes,
                       const std::vector<glm::ivec3> &stale_mesh_coords,
                       bool primary_only_apply)
{
  const auto &flow_scheduler = world.GetColumnFlowExecutor().Scheduler();
  const uint64_t current_world_epoch =
      mesh.GetCache().GetCaptureStore().WorldEpoch();
  for (const RelightChunkLightData &chunk_data : result.chunks)
  {
    const UChunk *chunk =
        world.GetBlockWorld().GetChunkManager().GetChunk(chunk_data.coord);
    if (!chunk || chunk->GetNonAirCount() == 0)
    {
      continue;
    }
    const glm::ivec2 column(chunk_data.coord.x, chunk_data.coord.z);
    const glm::ivec2 block_key(column.x * CHUNK_SIZE, column.y * CHUNK_SIZE);
    const ChunkRenderDemandRecord *demand =
        world.GetRenderDemandStore().Find(chunk_data.coord);
    const MeshPublishRevs published =
        mesh.GetCache().GetMeshPublishRevs(chunk_data.coord);
    const uint64_t field_light_rev = chunk->GetLightFieldRevision();
    const uint64_t meshed_light_rev =
        mesh.GetCache().GetMeshedLightRevision(chunk_data.coord);
    const bool drawable = mesh.HasDrawableGreedyMesh(chunk_data.coord);
    const bool provisional_light_preview =
        mesh.GetCache().HasProvisionalLightPreview(chunk_data.coord);
    const bool satisfying = mesh.HasMeshSatisfyingColumnReady(chunk_data.coord);
    const bool settled_current =
        world.HasCurrentChunkSliceLightSettlement(chunk_data.coord);
    if (satisfying && settled_current && meshed_light_rev >= field_light_rev)
    {
      continue;
    }
    const bool queued =
        persistence && persistence->IsTerrainColumnRelightQueued(block_key);
    const auto queue_info =
        persistence ? persistence->GetTerrainColumnRelightQueueInfo(block_key)
                    : UWorldPersistence::TerrainColumnRelightQueueInfo{};
    const bool first_mesh =
        flow_scheduler.Contains(column, ColumnWorkKind::FirstMesh);
    const bool relight_flow =
        flow_scheduler.Contains(column, ColumnWorkKind::RelightThenMesh) ||
        flow_scheduler.Contains(column, ColumnWorkKind::PromoteRelight);
    const bool has_repair_ticket =
        world.GetColumnFlowExecutor().HasRepairTicket(column);
    const bool markrelit_input =
        std::find(relit_coords.begin(), relit_coords.end(), chunk_data.coord) !=
        relit_coords.end();
    const bool primary_source =
        std::find(primary_grounds.begin(), primary_grounds.end(), column) !=
        primary_grounds.end();
    const bool light_changed =
        std::find(light_changes.changed_coords.begin(),
                  light_changes.changed_coords.end(),
                  chunk_data.coord) != light_changes.changed_coords.end();
    const bool stale_mesh_input =
        std::find(stale_mesh_coords.begin(), stale_mesh_coords.end(),
                  chunk_data.coord) != stale_mesh_coords.end();
    int32_t dirty_queue_index = -1;
    int32_t dirty_queue_size = 0;
    const uint8_t dirty_queue_kind = mesh.GetCache().GetDirtyQueueTrace(
        chunk_data.coord, dirty_queue_index, dirty_queue_size);
    const uint64_t dirty_queue_age_frames =
        mesh.GetCache().GetDirtyQueueAgeFrames(chunk_data.coord);
    CubatariumLogInfo(
        "RelightAudit",
        "slice_handoff job=" + std::to_string(result.job_id) + " coord=(" +
            std::to_string(chunk_data.coord.x) + "," +
            std::to_string(chunk_data.coord.y) + "," +
            std::to_string(chunk_data.coord.z) +
            ") non_air=" + std::to_string(chunk->GetNonAirCount()) +
            " installed=" + std::to_string(light_changed) +
            " stale_mesh_input=" + std::to_string(stale_mesh_input) +
            " primary_source=" + std::to_string(primary_source) +
            " primary_only=" + std::to_string(primary_only_apply) +
            " finalize=" + std::to_string(result.finalize_pending_gate) +
            " draw_gate=" + std::to_string(result.visible_draw_gate_repair) +
            " markrelit_input=" + std::to_string(markrelit_input) +
            " settled_current=" + std::to_string(settled_current) +
            " demand_identity=" +
            std::to_string(demand ? demand->world_epoch : 0) + ":" +
            std::to_string(demand ? demand->incarnation : 0) + "/" +
            std::to_string(current_world_epoch) + ":" +
            std::to_string(chunk->GetIncarnation()) + " settled=" +
            std::to_string(demand && demand->has_settled_light) + ":" +
            std::to_string(demand ? demand->settled_light_rev : 0) +
            " field_light_rev=" + std::to_string(field_light_rev) +
            " desired_published_light=" +
            std::to_string(demand ? demand->desired_light_rev : 0) + ":" +
            std::to_string(demand ? demand->published_light_rev : 0) +
            " mesh_published=" + std::to_string(published.geom_rev) + ":" +
            std::to_string(published.light_rev) + " mesh_revision=" +
            std::to_string(mesh.GetChunkMeshRevision(chunk_data.coord)) +
            " meshed_light_rev=" + std::to_string(meshed_light_rev) +
            " drawable=" + std::to_string(drawable) +
            " provisional_light_preview=" +
            std::to_string(provisional_light_preview) +
            " satisfying=" + std::to_string(satisfying) + " dirty=" +
            std::to_string(mesh.IsChunkMeshDirty(chunk_data.coord)) +
            " dirty_queue=" + std::to_string(dirty_queue_kind) + ":" +
            std::to_string(dirty_queue_index) + "/" +
            std::to_string(dirty_queue_size) +
            " dirty_age_frames=" + std::to_string(dirty_queue_age_frames) +
            " mesh_inflight=" +
            std::to_string(mesh.HasInflightMeshBuild(chunk_data.coord)) +
            " raa_pending=" +
            std::to_string(mesh.IsRemeshAfterApplyPending(chunk_data.coord)) +
            " active_source_revision=" +
            std::to_string(
                mesh.GetCache().GetInflightSourceRevision(chunk_data.coord)) +
            " scheduled_this_frame=" +
            std::to_string(
                mesh.GetCache().WasScheduledThisFrame(chunk_data.coord)) +
            " gpu_pending=" +
            std::to_string(mesh.IsPendingGpuApply(chunk_data.coord)) +
            " pending_light=" +
            std::to_string(world.IsPendingLightBeforeMesh(column)) +
            " relight_queued=" + std::to_string(queued) +
            " queue=" + std::to_string(queue_info.keyed) + ":" +
            std::to_string(queue_info.queue_index) + "/" +
            std::to_string(queue_info.queue_size) + ":" +
            std::to_string(queue_info.min_world_y) + ":" +
            std::to_string(queue_info.max_world_y) + " async_inflight=" +
            std::to_string(world.IsAsyncRelightColumnInFlight(column)) +
            " first_mesh_ticket=" + std::to_string(first_mesh) +
            " relight_flow_ticket=" + std::to_string(relight_flow) +
            " repair_ticket=" + std::to_string(has_repair_ticket) +
            " defer_until_lit=" +
            std::to_string(mesh.GetCache().IsDeferMeshUntilLit(chunk_data.coord)));
  }
}

} // namespace

void UAsyncRelightDriver::Reset() noexcept { LastWatchdogReportMs = 0.0; }

void UAsyncRelightDriver::ApplyEditFastRelight(
    UWorld &world, const std::vector<glm::ivec3> &block_positions,
    PhysicsEditInvalidations *batch)
{
  if (world.LightingRelightDeferred || !world.BlockRegistry ||
      block_positions.empty())
  {
    return;
  }
  if (world.MeshService)
  {
    world.MeshService->InvalidateEditMeshNeighborhood(block_positions, batch);
  }
  const auto t0 = Clock::now();
  {
    ScopedEditFastLight edit_fast_light;
    const auto &profile = world.BlockWorld.GetVerticalProfile();
    if (world.GetLightingPipeline().GetMode() == LightingMode::Full &&
        world.ProceduralTemplate.AsyncRelight && profile.IsValid())
    {
      // Trace downward through each edited column until the first opaque block
      // to find the lowest world Y optically reachable by direct skylight or
      // 15-block flood. Recompute that active band synchronously (including
      // recorded known-absent AIR receipts so SceneLightRefresh stays current)
      // and refresh unaffected deep underground certificates asynchronously.
      int sync_min_y = profile.MaxY;
      std::unordered_map<glm::ivec2, int, IVec2Hash> lowest_edit_y;
      for (const glm::ivec3 &pos : block_positions)
      {
        const glm::ivec2 xz(pos.x, pos.z);
        auto [it, inserted] = lowest_edit_y.try_emplace(xz, pos.y);
        if (!inserted)
        {
          it->second = std::min(it->second, pos.y);
        }
      }
      for (const auto &[xz, edit_y] : lowest_edit_y)
      {
        int y = edit_y - 1;
        while (y >= profile.MinY &&
               IsLightTransparent(
                   *world.BlockRegistry,
                   world.BlockWorld.GetBlock(glm::ivec3(xz.x, y, xz.y))))
        {
          --y;
        }
        const int local_min = std::max(profile.MinY, y - kMaxLightLevel);
        sync_min_y = std::min(sync_min_y, local_min);
      }
      // Align sync_min_y down to the chunk boundary so every slice touched by
      // the active band is included cleanly, while strictly lower slices stay
      // in the background certificate refresh band.
      const int sync_min_chunk_y = FloorDiv(sync_min_y, CHUNK_SIZE);
      const int sync_band_min_y =
          std::max(profile.MinY, sync_min_chunk_y * CHUNK_SIZE);
      RelightBlocksAroundEditBounded(world.BlockWorld, *world.BlockRegistry,
                                     block_positions, sync_band_min_y,
                                     /*include_known_air_receipts=*/true);
      if (sync_band_min_y > profile.MinY && HasAsyncRelightAdmissionRoom(world))
      {
        EnsureAsyncRelightBuilder(world);
        RelightJobSpec deep_spec;
        deep_spec.block_positions = block_positions;
        deep_spec.min_world_y = profile.MinY;
        deep_spec.max_world_y = sync_band_min_y - 1;
        deep_spec.include_skylight = true;
        deep_spec.include_block_light = true;
        deep_spec.frontier_iterations = 0;
        deep_spec.job_id = ++world.NextAsyncRelightJobId;
        deep_spec.Admission = MakeRelightAdmission(
            world, deep_spec, deep_spec.job_id, nullptr,
            RelightRequestAdmission::Path::NewWorld);
        AccumulateRelightEnqueueTimings(
            world.PhysicsTelemetryData,
            world.AsyncRelight->EnqueueWorldJob(
                world.BlockWorld, std::move(deep_spec), *world.BlockRegistry));
      }
    }
    else
    {
      world.GetLightingPipeline().RelightBlocksAroundEdit(
          world.BlockWorld, *world.BlockRegistry, block_positions);
    }
  }
  world.PhysicsTelemetryData.FastRelightMs = ElapsedMs(t0, Clock::now());
}

void UAsyncRelightDriver::UpdateEditRelightTelemetry(UWorld &world)
{
  if (world.Persistence)
  {
    world.PhysicsTelemetryData.PendingBackgroundRelights = static_cast<uint64_t>(
        world.Persistence->GetPendingTerrainColumnRelightCount());
  }
}

void UAsyncRelightDriver::TickPlayerRelightMeshBurst(UWorld &world)
{
  if (world.PlayerRelightMeshBurstFrames > 0)
  {
    --world.PlayerRelightMeshBurstFrames;
  }
}

RelightRequestAdmission UAsyncRelightDriver::MakeRelightAdmission(
    const UWorld &world, const RelightJobSpec &input, uint64_t job_id,
    const RelightJobSpec *predecessor,
    RelightRequestAdmission::Path path) noexcept
{
  RelightRequestAdmission out;
  if (!world.AsyncRelight || !job_id)
  {
    return out;
  }
  const auto clock =
      world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  const auto world_epoch =
      world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  if (predecessor)
  {
    const auto &prior = predecessor->GetAdmission();
    if (!prior.Matches(&world, world.AsyncRelight.get(), clock, world_epoch,
                       predecessor->job_id) ||
        job_id <= predecessor->job_id ||
        path == RelightRequestAdmission::Path::NewWorld ||
        path == RelightRequestAdmission::Path::Generic)
    {
      return out;
    }
    out = prior;
    out.PredecessorId = predecessor->job_id;
  }
  else
  {
    if (path != RelightRequestAdmission::Path::NewWorld)
    {
      return out;
    }
    out.World = &world;
    out.Builder = world.AsyncRelight.get();
    out.Clock = clock;
    out.WorldEpoch = world_epoch;
    out.RootId = job_id;
    out.Limit = UWorld::kAsyncRelightRequestLimit;
  }
  const auto profile = world.BlockWorld.GetVerticalProfile();
  out.MinY = profile.MinY;
  out.MaxY = profile.MaxY;
  out.Input = RelightCaptureInputDomain::Read(profile, input);
  out.JobId = job_id;
  out.Epoch = world.AsyncRelight->SubmitEpoch();
  out.Kind = path;
  return out;
}

std::shared_ptr<USharedCpuJobPool> UAsyncRelightDriver::EnsureSharedCpuJobPool(
    UWorld &world)
{
  if (!world.SharedCpuPool)
  {
    world.SharedCpuPool = std::make_shared<USharedCpuJobPool>();
  }
  return world.SharedCpuPool;
}

void UAsyncRelightDriver::EnsureAsyncRelightBuilder(UWorld &world)
{
  if (!world.AsyncRelight)
  {
    const std::size_t threads = static_cast<std::size_t>(
        std::clamp(world.ProceduralTemplate.RelightThreadCount, 1, 8));
    world.AsyncRelight = std::make_unique<UAsyncRelightBuilder>(
        threads, EnsureSharedCpuJobPool(world));
  }
}

bool UAsyncRelightDriver::HasAsyncRelightJobIdRoom(const UWorld &world) const
{
  return world.NextAsyncRelightJobId != (std::numeric_limits<uint64_t>::max)();
}

bool UAsyncRelightDriver::HasAsyncRelightAdmissionRoom(
    const UWorld &world) const
{
  if (!world.BlockRegistry || !HasAsyncRelightJobIdRoom(world))
  {
    return false;
  }
  const size_t queued =
      world.DeferredRelightRetries.Size() +
      world.ReturnedRelightResult.has_value() +
      (world.AsyncRelight ? world.AsyncRelight->GetOutstandingRequestCount()
                          : 0);
  return queued < UWorld::kAsyncRelightRequestLimit;
}

RelightCaptureInputDomain UAsyncRelightDriver::ReadDeferredRelightInput(
    const UWorld &world, uint64_t job_id) noexcept
{
  const auto *job = world.DeferredRelightRetries.FindJob(job_id);
  if (!job || !world.AsyncRelight || !world.MeshService)
  {
    return {};
  }
  const auto &source = job->GetAdmission();
  if (!source.Matches(
          &world, world.AsyncRelight.get(),
          world.BlockWorld.GetChunkManager().GetInputRevisionIdentity(),
          world.MeshService->GetCache().GetCaptureStore().WorldEpoch(), job_id))
  {
    return {};
  }
  const auto *input = source.InputFor(world.BlockWorld.GetVerticalProfile());
  if (!input || input->positions != job->block_positions.size() ||
      input->air != job->known_air_output_sections.size() ||
      input->samples != job->light_sample_output_sections.size())
  {
    return {};
  }
  return *input;
}

std::optional<RelightOwnerInputs> UAsyncRelightDriver::ReadRelightOwnerInputs(
    const UWorld &world) const
{
  RelightOwnerInputs out;
  const auto *builder = world.AsyncRelight.get();
  if (!world.MeshService)
  {
    return std::nullopt;
  }
  const auto clock =
      world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  const auto epoch =
      world.MeshService->GetCache().GetCaptureStore().WorldEpoch();
  const auto profile = world.BlockWorld.GetVerticalProfile();
  if (!profile.IsValid() || !clock)
  {
    return std::nullopt;
  }
  const auto add = [&](const RelightQueueInputs &inputs, size_t count,
                       RelightInputTotals &target)
  {
    if (!inputs.Current(&world, builder, clock, epoch, profile, count))
    {
      return false;
    }
    target.Join(inputs.Inputs());
    return true;
  };
  if (!add(world.DeferredRelightRetries.Inputs,
           world.DeferredRelightRetries.Size(), out.obligations))
  {
    return std::nullopt;
  }
  if (world.ReturnedRelightResult)
  {
    const auto &result = *world.ReturnedRelightResult;
    const auto &source = result.retry_spec.GetAdmission();
    const auto *input = source.InputFor(profile);
    if (!input || !source.Matches(&world, builder, clock, epoch, result.job_id) ||
        result.retry_spec.job_id != result.job_id ||
        source.BuilderEpoch() != result.submitEpoch)
    {
      return std::nullopt;
    }
    out.obligations.Retain(*input);
  }
  if (builder)
  {
    std::lock_guard<std::mutex> active(builder->InFlightMutex);
    std::lock_guard<std::mutex> discarded(builder->DiscardedSourcesMutex);
    std::lock_guard<std::mutex> workers(builder->CaptureStorageMutex);
    if (builder->InFlight.size() != builder->RetryObligations.size() ||
        !add(builder->ActiveInputs, builder->RetryObligations.size(),
             out.obligations) ||
        !add(builder->DiscardedInputs, builder->DiscardedJobs.size(),
             out.obligations) ||
        !add(builder->OverflowInputs, builder->OverflowJobs.size(),
             out.obligations) ||
        !add(builder->CompletedInputs, builder->Completed.Size(),
             out.completed))
    {
      return std::nullopt;
    }
    out.workers = builder->WorkerInputs;
  }
  if (!out.PhysicalUpper().Upper())
  {
    return std::nullopt;
  }
  return out;
}

bool UAsyncRelightDriver::EnqueueAsyncPlayerRelight(
    UWorld &world, const std::vector<glm::ivec3> &block_positions,
    int min_world_y)
{
  if (!HasAsyncRelightAdmissionRoom(world))
  {
    return false;
  }
  EnsureAsyncRelightBuilder(world);
  RelightJobSpec spec;
  spec.block_positions = block_positions;
  spec.min_world_y = min_world_y;
  spec.max_world_y = world.ProceduralTemplate.MaxHeight;
  spec.include_skylight = true;
  spec.include_block_light = true;
  spec.frontier_iterations = kRelightFrontierIterationsEdit;
  spec.job_id = ++world.NextAsyncRelightJobId;
  spec.Admission = MakeRelightAdmission(world, spec, spec.job_id, nullptr,
                                        RelightRequestAdmission::Path::NewWorld);
  AccumulateRelightEnqueueTimings(
      world.PhysicsTelemetryData,
      world.AsyncRelight->EnqueueWorldJob(world.BlockWorld, std::move(spec),
                                          *world.BlockRegistry));
  return true;
}

bool UAsyncRelightDriver::EnqueueAsyncTerrainColumnRelight(
    UWorld &world, int world_x, int world_z, int min_y, int max_y,
    bool include_skylight, bool include_block_light, bool finalize_pending_gate,
    bool visible_draw_gate_repair, const char *audit_source)
{
  if (!HasAsyncRelightAdmissionRoom(world))
  {
    return false;
  }
  const glm::ivec3 chunk =
      UChunkManager::WorldToChunk(glm::ivec3(world_x, min_y, world_z));
  const glm::ivec2 col(chunk.x, chunk.z);
  world.NotePendingLightBeforeMesh(glm::ivec3(col.x, 0, col.y), min_y, max_y,
                                   audit_source);
  const auto trace = [&](const char *outcome, uint64_t job = 0,
                         const ChunkInputStamp *missing = nullptr)
  {
    if (!world.StreamingFrameEpoch || !TraceMeshOwnersEnabled())
    {
      return;
    }
    std::string line =
        "epoch=" + std::to_string(world.StreamingFrameEpoch) +
        " column=" + std::to_string(col.x) + "," + std::to_string(col.y) +
        " band=" + std::to_string(min_y) + "," + std::to_string(max_y) +
        " outcome=" + outcome + " job=" + std::to_string(job) +
        " finalize=" + std::to_string(finalize_pending_gate) +
        " visible=" + std::to_string(visible_draw_gate_repair) +
        " source=" + (audit_source ? audit_source : "unspecified");
    if (missing)
    {
      line += " missing=" + std::to_string(missing->coord.x) + "," +
              std::to_string(missing->coord.y) + "," +
              std::to_string(missing->coord.z);
    }
    CubatariumLogInfo("MeshOwnerCapture", line);
  };
  if (IsAsyncRelightColumnInFlight(world, col))
  {
    trace("inflight");
    return true;
  }

  std::vector<glm::ivec3> output_sections;
  std::vector<glm::ivec3> air_outputs;
  std::vector<glm::ivec3> sample_outputs;
  size_t resident_sample_outputs = 0;
  std::shared_ptr<const RelightComputeResult> transient;
  const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
  for (int cy = FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE);
       cy <= FloorDiv(world.ProceduralTemplate.MaxHeight, CHUNK_SIZE); ++cy)
  {
    const glm::ivec3 coord(col.x, cy, col.y);
    const bool in_band =
        cy >= FloorDiv(min_y, CHUNK_SIZE) && cy <= FloorDiv(max_y, CHUNK_SIZE);
    const bool leased =
        world.MeshService &&
        world.GetRenderDemandStore().HasLightSampleDemand(
            coord, world.MeshService->GetCache().GetCaptureStore().WorldEpoch(),
            world.StreamingFrameEpoch);
    const bool needs_sample =
        leased &&
        !world.BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog);
    const bool has_geometry = world.BlockWorld.GetChunkManager().HasChunk(coord);
    if (has_geometry)
    {
      if (!in_band && !needs_sample)
      {
        continue;
      }
    }
    else
    {
      if (!leased || (!in_band && !needs_sample) ||
          !world.BlockWorld.IsKnownAbsentAirChunk(coord))
      {
        continue;
      }
      air_outputs.push_back(coord);
    }
    if (needs_sample)
    {
      sample_outputs.push_back(coord);
      resident_sample_outputs += has_geometry ? 1 : 0;
    }
    output_sections.push_back(coord);
    if (!transient)
    {
      if (include_skylight &&
          world.BlockWorld.GetLightCalculationState(coord, LightDomain::Sky,
                                                    catalog) ==
              LightCalculationState::Transient)
      {
        transient =
            world.BlockWorld.GetRecordedLightInputContext(coord, LightDomain::Sky);
      }
      else if (include_block_light &&
               world.BlockWorld.GetLightCalculationState(
                   coord, LightDomain::Block, catalog) ==
                   LightCalculationState::Transient)
      {
        transient = world.BlockWorld.GetRecordedLightInputContext(
            coord, LightDomain::Block);
      }
    }
  }

  if (transient && !output_sections.empty() &&
      world.BlockWorld.LightCalculationsStillCurrent(
          output_sections, include_skylight, include_block_light, catalog,
          true))
  {
    ColumnRelightInputs inputs{col, FloorDiv(min_y, CHUNK_SIZE),
                               FloorDiv(max_y, CHUNK_SIZE), include_skylight};
    for (const auto sample : sample_outputs)
    {
      inputs.IncludeSample(sample.y);
    }
    const ChunkInputStamp *missing = nullptr;
    for (const auto &stamp : transient->read_set)
    {
      if (stamp.incarnation ||
          stamp.missingEvidence != MissingChunkEvidence::Unknown)
      {
        continue;
      }
      missing = &stamp;
      if (inputs.Contains(stamp.coord))
      {
        break;
      }
    }
    const bool narrower = missing && !inputs.Contains(missing->coord);
    if (missing && (narrower || world.StreamingFrameEpoch % 64 == 0) &&
        IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
    {
      CubatariumLogInfo(
          "RelightAudit",
          "column_inputs column=(" + std::to_string(col.x) + "," +
              std::to_string(col.y) + ") missing=(" +
              std::to_string(missing->coord.x) + "," +
              std::to_string(missing->coord.y) + "," +
              std::to_string(missing->coord.z) +
              ") band=" + std::to_string(inputs.bottom) + ":" +
              std::to_string(inputs.top) + " retry=" + std::to_string(narrower));
    }
    if (!narrower)
    {
      std::vector<glm::ivec3> complete;
      for (const auto &coord : output_sections)
      {
        if (world.BlockWorld.HasCompleteLightSamplingCalculation(coord, catalog))
        {
          complete.push_back(coord);
        }
      }
      if (!complete.empty())
      {
        world.MarkRelitChunksForMesh(complete, true, {col},
                                     finalize_pending_gate, false, true);
      }
      world.ClearPendingLightBeforeMesh(col);
      ReleaseInactiveAsyncRelightColumn(world, col);
      trace("wait_inputs", 0, missing);
      if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
      {
        CubatariumLogInfo("RelightAudit",
                          "pending wait_inputs column=(" +
                              std::to_string(col.x) + "," +
                              std::to_string(col.y) +
                              ") band=" + std::to_string(min_y) + ":" +
                              std::to_string(max_y));
      }
      return true;
    }
  }

  EnsureAsyncRelightBuilder(world);
  RelightJobSpec spec;
  spec.block_positions = {glm::ivec3(world_x, min_y, world_z)};
  spec.min_world_y = min_y;
  spec.max_world_y = max_y;
  spec.include_skylight = include_skylight;
  spec.include_block_light = include_block_light;
  spec.frontier_iterations = kRelightFrontierIterationsColumn;
  spec.finalize_pending_gate = finalize_pending_gate;
  spec.visible_draw_gate_repair = visible_draw_gate_repair;
  spec.column_center_only = true;
  spec.follows_terrain_column_lifetime = true;
  spec.known_air_output_sections = std::move(air_outputs);
  spec.light_sample_output_sections = std::move(sample_outputs);
  if (world.DeferredRelightRetries.ContainsColumnRequest(spec) ||
      world.AsyncRelight->HasDeferredColumnRequest(spec))
  {
    trace("deferred");
    return true;
  }
  spec.job_id = ++world.NextAsyncRelightJobId;
  trace("builder", spec.job_id);
  spec.Admission = MakeRelightAdmission(world, spec, spec.job_id, nullptr,
                                        RelightRequestAdmission::Path::NewWorld);
  world.AsyncRelightColumnsInFlight[col] = spec.job_id;
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    std::string sample_ys = "[";
    for (const auto &target : spec.light_sample_output_sections)
    {
      if (sample_ys.size() > 1)
      {
        sample_ys += ",";
      }
      sample_ys += std::to_string(target.y);
    }
    sample_ys += "]";
    CubatariumLogInfo(
        "RelightAudit",
        "job_submit job=" + std::to_string(spec.job_id) + " column=(" +
            std::to_string(col.x) + "," + std::to_string(col.y) + ") band=" +
            std::to_string(min_y) + ":" + std::to_string(max_y) + " source=" +
            std::string(audit_source ? audit_source : "unspecified") +
            " sky=" + std::to_string(include_skylight) +
            " block=" + std::to_string(include_block_light) +
            " finalize=" + std::to_string(finalize_pending_gate) + " visible=" +
            std::to_string(visible_draw_gate_repair) + " air_requested=" +
            std::to_string(spec.known_air_output_sections.size()) +
            " samples_requested=" +
            std::to_string(spec.light_sample_output_sections.size()) +
            " resident_samples_requested=" +
            std::to_string(resident_sample_outputs) +
            " sample_ys=" + sample_ys);
  }
  AccumulateRelightEnqueueTimings(
      world.PhysicsTelemetryData,
      world.AsyncRelight->EnqueueWorldJob(world.BlockWorld, std::move(spec),
                                          *world.BlockRegistry));
  world.PhysicsTelemetryData.RelightCaptureFullN =
      world.AsyncRelight->GetLastCaptureFullChunks();
  world.PhysicsTelemetryData.RelightCaptureNeighborLightN =
      world.AsyncRelight->GetLastCaptureNeighborLightChunks();
  return true;
}

bool UAsyncRelightDriver::EnqueueAsyncChunkSkylightRelight(
    UWorld &world, glm::ivec3 chunk_coord, int frontier_iterations)
{
  return EnqueueAsyncChunkRelight(world, chunk_coord, true, false,
                                  frontier_iterations);
}

bool UAsyncRelightDriver::EnqueueAsyncChunkRelight(UWorld &world,
                                                   glm::ivec3 chunk_coord,
                                                   bool include_skylight,
                                                   bool include_block_light,
                                                   int frontier_iterations)
{
  if (!include_skylight && !include_block_light)
  {
    return true;
  }
  if (!HasAsyncRelightAdmissionRoom(world))
  {
    return false;
  }
  EnsureAsyncRelightBuilder(world);
  const glm::ivec3 origin = chunk_coord * CHUNK_SIZE;
  RelightJobSpec spec;
  spec.block_positions = {origin};
  spec.min_world_y = origin.y;
  spec.max_world_y =
      (std::min)(world.ProceduralTemplate.MaxHeight, origin.y + CHUNK_SIZE - 1);
  spec.include_skylight = include_skylight;
  spec.include_block_light = include_block_light;
  spec.frontier_iterations = frontier_iterations;
  spec.job_id = ++world.NextAsyncRelightJobId;
  spec.Admission = MakeRelightAdmission(world, spec, spec.job_id, nullptr,
                                        RelightRequestAdmission::Path::NewWorld);
  AccumulateRelightEnqueueTimings(
      world.PhysicsTelemetryData,
      world.AsyncRelight->EnqueueWorldJob(world.BlockWorld, std::move(spec),
                                          *world.BlockRegistry));
  return true;
}

void UAsyncRelightDriver::TraceRelightWatchdog(UWorld &world)
{
  if (!IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_WATCHDOG"))
  {
    return;
  }
  const double now_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count();
  if (now_ms - LastWatchdogReportMs < 5000.0)
  {
    return;
  }
  LastWatchdogReportMs = now_ms;
  CubatariumLogInfo(
      "RelightStall",
      "watchdog inflight=" +
          std::to_string(world.AsyncRelight->GetInFlightCount()) +
          " oldest_inflight_ms=" +
          std::to_string(world.AsyncRelight->GetOldestInFlightAgeMs()) +
          " completed=" +
          std::to_string(world.AsyncRelight->GetCompletedSize()) + " queued=" +
          std::to_string(world.AsyncRelight->GetQueuedJobCount()) +
          " running=" +
          std::to_string(world.AsyncRelight->GetRunningJobCount()) +
          " workers=" + std::to_string(world.AsyncRelight->GetWorkerCount()) +
          " fifo=" + std::to_string(world.PhysicsTelemetryData.RelightFifoN) +
          " apply_prev=" +
          std::to_string(world.PhysicsTelemetryData.RelightApplyNPrev) +
          " pending_cols=" +
          std::to_string(
              world.Persistence
                  ? world.Persistence->GetPendingTerrainColumnRelightCount()
                  : -1) +
          " capture_stop=" +
          std::to_string(world.PhysicsTelemetryData.RelightCaptureStopReason) +
          " inflight_scan=" +
          std::to_string(
              world.PhysicsTelemetryData.RelightCaptureInflightScanN) +
          " world_inflight_set=" +
          std::to_string(world.AsyncRelightColumnsInFlight.size()) +
          " deferred_ring=" +
          std::to_string(
              world.MeshService
                  ? world.MeshService->GetCache().GetRemeshDeferredCount()
                  : -1));
  {
    UChunkRenderDemandStore::StopBlockerCensus census;
    world.GetRenderDemandStore().CountStopBlockers(
        now_ms,
        [&world](const glm::ivec3 &peer_coord)
        {
          return world.BlockWorld.GetChunkManager().GetChunk(peer_coord) !=
                 nullptr;
        },
        [&world](const glm::ivec3 &coord)
        {
          return !world.MayMeshColumn(glm::ivec3(coord.x, 0, coord.z),
                                      /*underfeet_preview=*/false);
        },
        census);
    for (int i = 0; i < 9; ++i)
    {
      if (census.counts[i] <= 0)
      {
        continue;
      }
      std::string samples;
      for (const glm::ivec3 &c : census.samples[i])
      {
        samples += " (" + std::to_string(c.x) + "," + std::to_string(c.y) +
                   "," + std::to_string(c.z) + ")";
      }
      CubatariumLogInfo(
          "RelightStall",
          "blocker_census " +
              std::string(UChunkRenderDemandStore::StopBlockerCensus::kNames[i]) +
              " n=" + std::to_string(census.counts[i]) + samples);
    }
  }
  {
    std::vector<UChunkRenderDemandStore::UnsatisfiedSample> samples;
    world.GetRenderDemandStore().SampleUnsatisfiedRecords(6, samples);
    for (const auto &s : samples)
    {
      char buf[8];
      std::snprintf(buf, sizeof(buf), "%02x", s.face_debt_mask);
      CubatariumLogInfo(
          "RelightStall",
          "demand_sample coord=(" + std::to_string(s.coord.x) + "," +
              std::to_string(s.coord.y) + "," + std::to_string(s.coord.z) +
              ") des_g=" + std::to_string(s.desired_geom) +
              " pub_g=" + std::to_string(s.published_geom) +
              " des_l=" + std::to_string(s.desired_light) +
              " pub_l=" + std::to_string(s.published_light) +
              " des_c=" + std::to_string(s.desired_coverage) +
              " pub_c=" + std::to_string(s.published_coverage) + " debt=0x" +
              std::string(buf) + " retained=" +
              std::to_string(s.retained ? 1 : 0) +
              " orphan=" + std::to_string(s.orphan ? 1 : 0));
    }
  }
}

void UAsyncRelightDriver::DrainDeferredRetries(
    UWorld &world, int max_per_frame, Clock::time_point t0,
    double miss_reserved_ms)
{
  world.AsyncRelight->TransferOverflowJobs(world.DeferredRelightRetries);
  world.AsyncRelight->TransferDiscardedJobs(world.DeferredRelightRetries);
  if (world.LightingPipeline && !world.LightingPipeline->RequiresLitGate())
  {
    return;
  }
  const int free_slots = (std::max)(
      0, world.AsyncRelight->GetMaxPipelineDepth() -
             world.AsyncRelight->GetInFlightCount());
  bool inline_available = !world.ReturnedRelightResult;
  world.DeferredRelightRetries.Drain(
      static_cast<size_t>((std::max)(0, (std::min)(max_per_frame, free_slots))),
      [&](const RelightJobSpec &original)
      {
        if (!HasAsyncRelightJobIdRoom(world))
        {
          return false;
        }
        const auto job_id = world.NextAsyncRelightJobId + 1;
        auto indexed = world.AsyncRelightColumnsInFlight.end();
        bool inserted = false;
        if (original.column_center_only && !original.block_positions.empty())
        {
          const auto center =
              UChunkManager::WorldToChunk(original.block_positions.front());
          const auto entry = world.AsyncRelightColumnsInFlight.try_emplace(
              glm::ivec2(center.x, center.z), 0);
          indexed = entry.first;
          inserted = entry.second;
        }
        try
        {
          using RetryClock = RelightRetryTiming::Clock;
          RetryClock::time_point deadline{};
          if (inline_available &&
              original.retry_timing.stale_reads >=
                  RelightRetryTiming::InlineAfter)
          {
            const auto now = RetryClock::now();
            const double elapsed = ElapsedMs(t0, Clock::now());
            const double remaining = (std::min)(
                miss_reserved_ms - elapsed, UFrameDeadline::Get().RemainingMs());
            if (remaining > 0.0)
            {
              deadline = now +
                         std::chrono::duration_cast<RetryClock::duration>(
                             std::chrono::duration<double, std::milli>(remaining));
            }
            inline_available = false;
          }
          if (!world.AsyncRelight->SubmitWorldDeferredJob(
                  world.BlockWorld, original, job_id, *world.BlockRegistry,
                  MakeRelightAdmission(
                      world, original, job_id, &original,
                      RelightRequestAdmission::Path::DeferredSuccessor),
                  deadline))
          {
            if (inserted)
            {
              world.AsyncRelightColumnsInFlight.erase(indexed);
            }
            return false;
          }
        }
        catch (...)
        {
          if (inserted)
          {
            world.AsyncRelightColumnsInFlight.erase(indexed);
          }
          throw;
        }
        world.NextAsyncRelightJobId = job_id;
        if (indexed != world.AsyncRelightColumnsInFlight.end())
        {
          indexed->second = job_id;
        }
        return true;
      });
}

UAsyncRelightDriver::DrainBudget UAsyncRelightDriver::ComputeApplyBudget(
    const UWorld &world, int max_per_frame, double miss_reserved_ms) const
{
  using Install = ColumnRelightInstallDomain;
  DrainBudget b{};
  b.Moving = world.LastMovementSpeed >
             world.ProceduralTemplate.MovementPrefetchThreshold;
  b.EnterPass = world.EnterFovLitPassActive;
  b.VbNoTicketN = world.PhysicsTelemetryData.VisibleBlackNoTicketN;
  b.VbFocusN = world.PhysicsTelemetryData.VisibleBlackFocusN;
  b.VbStalledN = world.PhysicsTelemetryData.VisibleBlackStalledN;
  b.ConsumeMode =
      IsTicketedVbConsumeMode(b.VbNoTicketN, b.VbFocusN, b.VbStalledN, b.Moving,
                              world.PhysicsTelemetryData.PendingLightFocus) ||
      ShouldConsumeUnlitTicketedVbStand(
          b.Moving, b.VbFocusN, b.VbNoTicketN,
          static_cast<int>(world.PhysicsTelemetryData.ChunkMeshedUnlitHidden),
          world.PhysicsTelemetryData.PendingLightFocus);
  b.RelightApplyCap = Install::ApplyCap(max_per_frame, b.Moving, b.VbNoTicketN);
  const glm::ivec3 pl_focus_chunk =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  b.PlFocusN = world.CountPendingLightBeforeMeshNear(
      glm::ivec3(pl_focus_chunk.x, 0, pl_focus_chunk.z),
      world.GetStreamingFocusRadius());
  b.DeferSide =
      ShouldDeferHeavyApplySideEffects(
          world.PhysicsTelemetryData.RelightApplyMsPrev,
          world.PhysicsTelemetryData.RelightApplyNPrev) &&
      !ShouldSkipDeferHeavyApplyUnderPl(b.PlFocusN) && !b.ConsumeMode;
  b.UnitMsPrev =
      world.PhysicsTelemetryData.RelightApplyNPrev > 0
          ? (world.PhysicsTelemetryData.RelightApplyMsPrev /
             static_cast<double>(world.PhysicsTelemetryData.RelightApplyNPrev))
          : world.PhysicsTelemetryData.RelightApplyMsPrev;
  b.LightUnitMsPrev =
      world.PhysicsTelemetryData.RelightApplyNPrev > 0 &&
              world.PhysicsTelemetryData.RelightApplyLightMsPrev > 0.0
          ? (world.PhysicsTelemetryData.RelightApplyLightMsPrev /
             static_cast<double>(world.PhysicsTelemetryData.RelightApplyNPrev))
          : 0.0;
  b.InstallUnitMsPrev =
      world.PhysicsTelemetryData.RelightApplyNPrev > 0 &&
              world.PhysicsTelemetryData.RelightApplyInstallMsPrev > 0.0
          ? (world.PhysicsTelemetryData.RelightApplyInstallMsPrev /
             static_cast<double>(world.PhysicsTelemetryData.RelightApplyNPrev))
          : 0.0;
  b.ReadyAtStart = Install::Ready(world.AsyncRelight->GetCompletedSize(),
                                  world.ReturnedRelightResult.has_value());
  b.FifoSoftCap = URuntimeTuning::Get().RelightFifoSoftCap;
  const double cap_unit_raw = RelightApplyCapUnitMs(
      b.UnitMsPrev, b.LightUnitMsPrev, b.InstallUnitMsPrev);
  const double cap_unit_prev = RelightSmoothCapUnitMs(
      world.PhysicsTelemetryData.RelightCapUnitEma, cap_unit_raw);
  b.ThroughputMode = ShouldUseThroughputApplyCap(
      b.ConsumeMode, b.DeferSide, b.EnterPass, miss_reserved_ms, b.UnitMsPrev,
      b.LightUnitMsPrev, b.InstallUnitMsPrev, b.ReadyAtStart,
      world.PhysicsTelemetryData.RelightFifoN, b.FifoSoftCap,
      world.PhysicsTelemetryData.PendingLightFocus,
      world.PhysicsTelemetryData.PendingLightN);
  b.SliceMs = RelightThroughputSliceMs(miss_reserved_ms, b.ConsumeMode, b.Moving,
                                       b.ThroughputMode, cap_unit_prev,
                                       b.ReadyAtStart);
  if (b.VbNoTicketN >= 20 && b.Moving)
  {
    b.SliceMs = (std::max)(b.SliceMs,
                           miss_reserved_ms > 0.0 ? miss_reserved_ms : b.SliceMs);
  }
  if (world.PhysicsTelemetryData.VisibleBlackFullyDarkRepairN >= 20)
  {
    b.SliceMs = (std::max)(b.SliceMs,
                           miss_reserved_ms > 0.0 ? miss_reserved_ms : b.SliceMs);
  }
  const int earned_cap_base = EarnedRelightApplyCap(
      b.RelightApplyCap, b.SliceMs, 0.0, b.UnitMsPrev, b.ThroughputMode,
      b.VbStalledN, b.LightUnitMsPrev, b.InstallUnitMsPrev, b.ReadyAtStart,
      world.PhysicsTelemetryData.RelightFifoN, b.FifoSoftCap,
      world.PhysicsTelemetryData.PendingLightN, b.ConsumeMode, b.Moving,
      world.PhysicsTelemetryData.VisibleBlackFullyDarkRepairN);
  b.EarnedCap = (world.PhysicsTelemetryData.DirtyFmN == 0 &&
                 world.PhysicsTelemetryData.ColumnLoadedNoMeshN > 0)
                    ? (std::max)(earned_cap_base, 2)
                    : earned_cap_base;
  if (b.VbFocusN >= 20 && world.PhysicsTelemetryData.DarkFaceStaleNearN >= 40)
  {
    b.EarnedCap = (std::max)(b.EarnedCap, 3);
  }
  if (world.PhysicsTelemetryData.VisibleBlackFullyDarkRepairN >= 20)
  {
    b.EarnedCap = (std::max)(b.EarnedCap, 3);
  }
  if (b.ConsumeMode)
  {
    b.EarnedCap = Install::Earned(b.EarnedCap, b.RelightApplyCap);
  }
  return b;
}

UAsyncRelightDriver::ValidationOutcome
UAsyncRelightDriver::ValidateOrRequeueResult(UWorld &world,
                                             const RelightComputeResult &result,
                                             bool audit_relight)
{
  using Install = ColumnRelightInstallDomain;
  const auto validation_started = Clock::now();
  bool reject_stale = false;
  const ChunkInputStamp *stale_input = nullptr;
  RelightInputValidation input_validation = RelightInputValidation::Current;
  if (result.work_token.world_epoch != 0 &&
      result.work_token.world_epoch != world.AsyncRelight->SubmitEpoch())
  {
    reject_stale = true;
  }
  if (!reject_stale)
  {
    try
    {
      input_validation = ValidateRelightInputs(
          result, world.BlockWorld,
          world.BlockRegistry->GetDefinitionsCatalogSnapshot(),
          /*require_known_inputs=*/false, &stale_input);
    }
    catch (const std::bad_alloc &)
    {
      return ValidationOutcome::RetryBreak;
    }
    reject_stale = input_validation != RelightInputValidation::Current;
  }
  world.PhysicsTelemetryData.RelightApplyValidationMs +=
      ElapsedMs(validation_started, Clock::now());
  if (!reject_stale)
  {
    return ValidationOutcome::Current;
  }

  if (Install::observer)
  {
    ++Install::observer->rejected;
  }
  LogMeshOwnerRelightResult(world.StreamingFrameEpoch, result, -1, 0);
  if (audit_relight)
  {
    std::string reason = "input_validation=" +
                         std::to_string(static_cast<int>(input_validation));
    if (stale_input)
    {
      const auto now = world.BlockWorld.CaptureInputStamp(
          stale_input->coord, stale_input->readsLight,
          stale_input->readsContent);
      reason = "input=(" + std::to_string(stale_input->coord.x) + "," +
               std::to_string(stale_input->coord.y) + "," +
               std::to_string(stale_input->coord.z) +
               ") incarnation=" + std::to_string(stale_input->incarnation) +
               "->" + std::to_string(now.incarnation) +
               " content=" + std::to_string(stale_input->content) + "->" +
               std::to_string(now.content) +
               " light=" + std::to_string(stale_input->light) + "->" +
               std::to_string(now.light) + " field_incarnation=" +
               std::to_string(stale_input->lightIncarnation) + "->" +
               std::to_string(now.lightIncarnation) +
               " sky_rev=" + std::to_string(stale_input->skyLight) + "->" +
               std::to_string(now.skyLight) +
               " block_rev=" + std::to_string(stale_input->blockLight) + "->" +
               std::to_string(now.blockLight) + " absence=" +
               std::to_string(static_cast<int>(stale_input->missingEvidence)) +
               "->" + std::to_string(static_cast<int>(now.missingEvidence));
    }
    CubatariumLogInfo("RelightAudit",
                      "retry job=" + std::to_string(result.job_id) + " " +
                          reason);
  }
  if (!HasAsyncRelightJobIdRoom(world))
  {
    return ValidationOutcome::RetryBreak;
  }
  try
  {
    auto retry = result.retry_spec;
    if (input_validation == RelightInputValidation::ReadSet)
    {
      const auto now = RelightRetryTiming::Clock::now();
      retry.retry_timing.RejectReadSet(now);
      if (retry.retry_timing.not_before > now)
      {
        if (audit_relight)
        {
          CubatariumLogInfo(
              "RelightAudit",
              "stale_deferred job=" + std::to_string(retry.job_id) +
                  " stale_reads=" +
                  std::to_string(retry.retry_timing.stale_reads) +
                  " last_compute_ms=" +
                  std::to_string(retry.retry_timing.last_compute_ms));
        }
        world.DeferredRelightRetries.AppendOwned(std::move(retry));
        world.ReturnedRelightResult.reset();
        return ValidationOutcome::Requeued;
      }
    }
    else
    {
      retry.retry_timing = {};
    }
    const auto successor = world.NextAsyncRelightJobId + 1;
    retry.job_id = successor;
    retry.Admission = MakeRelightAdmission(
        world, retry, successor, &result.retry_spec,
        RelightRequestAdmission::Path::ReturnedSuccessor);
    if (audit_relight)
    {
      std::string column = "unknown";
      if (!retry.block_positions.empty())
      {
        const auto chunk =
            UChunkManager::WorldToChunk(retry.block_positions.front());
        column = "(" + std::to_string(chunk.x) + "," + std::to_string(chunk.z) +
                 ")";
      }
      CubatariumLogInfo(
          "RelightAudit",
          "job_submit job=" + std::to_string(successor) + " column=" + column +
              " band=" + std::to_string(retry.min_world_y) + ":" +
              std::to_string(retry.max_world_y) +
              " source=stale_retry sky=" + std::to_string(retry.include_skylight) +
              " block=" + std::to_string(retry.include_block_light) +
              " finalize=" + std::to_string(retry.finalize_pending_gate) +
              " visible=" + std::to_string(retry.visible_draw_gate_repair));
    }
    auto indexed = world.AsyncRelightColumnsInFlight.end();
    bool inserted = false;
    if (retry.column_center_only && !retry.block_positions.empty())
    {
      const auto center =
          UChunkManager::WorldToChunk(retry.block_positions.front());
      const auto entry = world.AsyncRelightColumnsInFlight.try_emplace(
          glm::ivec2(center.x, center.z), 0);
      indexed = entry.first;
      inserted = entry.second;
    }
    try
    {
      AccumulateRelightEnqueueTimings(
          world.PhysicsTelemetryData,
          world.AsyncRelight->EnqueueWorldJob(world.BlockWorld, std::move(retry),
                                              *world.BlockRegistry));
    }
    catch (...)
    {
      if (inserted)
      {
        world.AsyncRelightColumnsInFlight.erase(indexed);
      }
      throw;
    }
    if (indexed != world.AsyncRelightColumnsInFlight.end())
    {
      indexed->second = successor;
    }
    world.NextAsyncRelightJobId = successor;
  }
  catch (const std::bad_alloc &)
  {
    return ValidationOutcome::RetryBreak;
  }
  world.ReturnedRelightResult.reset();
  return ValidationOutcome::Requeued;
}

std::optional<UAsyncRelightDriver::ApplyPreparation>
UAsyncRelightDriver::PrepareLightApply(UWorld &world,
                                       const RelightComputeResult &result)
{
  std::optional<ApplyPreparation> prepared;
  try
  {
    auto &work = prepared.emplace();
    work.Changes.changed_coords.reserve(result.chunks.size());
    work.StaleMesh.reserve(result.chunks.size());
    work.FirstMesh.reserve(result.chunks.size());
    std::unordered_set<glm::ivec3, IVec3Hash> computed_coords;
    computed_coords.reserve(result.chunks.size());
    for (const auto &computed : result.chunks)
    {
      computed_coords.insert(computed.coord);
    }
    auto &chunks = world.BlockWorld.GetChunkManager();
    for (size_t index = 0; index < result.chunks.size(); ++index)
    {
      const auto &computed = result.chunks[index];
      const auto *chunk = chunks.GetChunk(computed.coord);
      if (!chunk)
      {
        ++work.AirOutputs;
        InstallComputedLight(world.BlockWorld, computed,
                             result.include_skylight,
                             result.include_block_light);
        continue;
      }
      if (computed.padded_light)
      {
        if (!ComputedLightInteriorMatches(computed, result.include_skylight,
                                          result.include_block_light))
        {
          continue;
        }
        if (work.ResidentVolumes.empty())
        {
          work.ResidentVolumes.resize(result.chunks.size());
        }
        work.ResidentVolumes[index] = std::make_shared<SectionLightVolume>();
      }
      if (!world.Persistence)
      {
        continue;
      }
      const uint8_t boundary_mask = ChangedLightBoundaryMask(
          chunk->GetLightData(), computed.light_packed, result.include_skylight,
          result.include_block_light);
      const std::array<glm::ivec3, 6> offsets = {
          glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0), glm::ivec3(0, 0, -1),
          glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0), glm::ivec3(0, 1, 0)};
      constexpr std::array<uint8_t, 6> face_bits = {
          kHorizontalLightBoundaryXNegative, kHorizontalLightBoundaryXPositive,
          kHorizontalLightBoundaryZNegative, kHorizontalLightBoundaryZPositive,
          kVerticalLightBoundaryYNegative,   kVerticalLightBoundaryYPositive};
      for (size_t face = 0; face < offsets.size(); ++face)
      {
        if ((boundary_mask & face_bits[face]) == 0)
        {
          continue;
        }
        const auto adjacent = OffsetChunkForRepair(computed.coord, offsets[face]);
        if (!adjacent || !RepairChunkBlockOrigin(*adjacent))
        {
          continue;
        }
        const auto neighbor = *adjacent;
        if (computed_coords.count(neighbor) || !chunks.HasChunk(neighbor))
        {
          continue;
        }
        const auto band =
            world.BlockWorld.GetVerticalProfile().SliceBounds(neighbor.y,
                                                              CHUNK_SIZE);
        if (!band)
        {
          continue;
        }
        const auto [low, high] = *band;
        const auto [entry, inserted] = work.BoundaryBands.emplace(
            glm::ivec2(neighbor.x, neighbor.z), glm::ivec2(low, high));
        if (!inserted)
        {
          entry->second.x = (std::min)(entry->second.x, low);
          entry->second.y = (std::max)(entry->second.y, high);
        }
      }
    }
    work.Proof = world.BlockWorld.PrepareLightCalculation(
        result, world.BlockRegistry->GetDefinitionsCatalogSnapshot());
  }
  catch (const std::bad_alloc &)
  {
    return std::nullopt;
  }
  if (!prepared || !prepared->Proof)
  {
    return std::nullopt;
  }
  return prepared;
}

void UAsyncRelightDriver::InstallLightResult(
    UWorld &world, const RelightComputeResult &result, ApplyPreparation &work,
    bool audit_relight, int &audit_unsatisfied_solid_n,
    int &audit_ownerless_solid_n)
{
  for (size_t index = 0; index < result.chunks.size(); ++index)
  {
    const auto &chunk_data = result.chunks[index];
    ++world.PhysicsTelemetryData.RelightLightChunksN;
    if (UChunk *chunk =
            world.BlockWorld.GetChunkManager().GetChunk(chunk_data.coord))
    {
      if (audit_relight)
      {
        AuditChunkLightDelta(result, chunk_data, *chunk);
      }
      const bool installed =
          chunk_data.padded_light
              ? (!work.ResidentVolumes.empty() && work.ResidentVolumes[index] &&
                 chunk->ReplaceComputedLightVolume(
                     *chunk_data.padded_light, result.include_skylight,
                     result.include_block_light,
                     std::move(work.ResidentVolumes[index])))
              : InstallComputedLight(*chunk, chunk_data.light_packed,
                                     result.include_skylight,
                                     result.include_block_light);
      if (installed)
      {
        work.Changes.Add(chunk_data.coord);
      }
      else
      {
        ++world.PhysicsTelemetryData.RelightLightSkipN;
        if (world.MeshService &&
            world.MeshService->HasGreedyMesh(chunk_data.coord) &&
            world.MeshService->GetCache().GetMeshedLightRevision(
                chunk_data.coord) != chunk->GetLightFieldRevision())
        {
          work.StaleMesh.push_back(chunk_data.coord);
        }
      }
      if (world.MeshService && chunk->GetNonAirCount() > 0 &&
          !world.MeshService->HasDrawableGreedyMesh(chunk_data.coord) &&
          !world.MeshService->HasMeshSatisfyingColumnReady(chunk_data.coord))
      {
        if (!world.HasMeshOrFirstMeshOwner(chunk_data.coord))
        {
          work.FirstMesh.push_back(chunk_data.coord);
        }
      }
      if (audit_relight)
      {
        AuditSlicePostInstall(world, world.MeshService.get(), result,
                              chunk_data, *chunk, installed,
                              audit_unsatisfied_solid_n,
                              audit_ownerless_solid_n);
      }
    }
  }
  const int certificate_sections =
      world.BlockWorld.PublishLightCalculation(result, work.Proof);
  LogMeshOwnerRelightResult(
      world.StreamingFrameEpoch, result,
      static_cast<int>(work.Changes.changed_coords.size()),
      certificate_sections);
  int air_complete = 0;
  if (audit_relight && work.AirOutputs)
  {
    for (const auto &data : result.chunks)
    {
      if (!world.BlockWorld.GetChunkManager().HasChunk(data.coord) &&
          world.BlockWorld.HasCompleteLightSamplingCalculation(
              data.coord,
              world.BlockRegistry->GetDefinitionsCatalogSnapshot()))
      {
        ++air_complete;
      }
    }
  }
  if (audit_relight)
  {
    const auto &stats = world.BlockWorld.GetLightInputValidationStats();
    CubatariumLogInfo(
        "RelightAudit",
        "calculation_certificate job=" + std::to_string(result.job_id) +
            " sections=" + std::to_string(certificate_sections) +
            " air_outputs=" + std::to_string(work.AirOutputs) +
            " air_complete=" + std::to_string(air_complete) +
            " include_sky=" + std::to_string(result.include_skylight) +
            " include_block=" + std::to_string(result.include_block_light) +
            " inputs_complete=" + std::to_string(result.inputs_complete) +
            " input_checks=" + std::to_string(stats.requests) +
            " input_memo_hits=" + std::to_string(stats.memo_hits) +
            " input_walks=" + std::to_string(stats.dependency_validations) +
            " input_epoch_resets=" + std::to_string(stats.epoch_resets));
  }
  for (const auto &data : result.chunks)
  {
    world.NoteChunkSliceLightCalculationSettled(data.coord);
    if (world.MeshService &&
        world.MeshService->GetCache().HasProvisionalLightPreview(data.coord) &&
        world.BlockWorld.HasCompleteLightSamplingCalculation(
            data.coord,
            world.BlockRegistry->GetDefinitionsCatalogSnapshot()) &&
        !world.MeshService->IsChunkMeshDirty(data.coord) &&
        !world.MeshService->HasInflightMeshBuild(data.coord) &&
        !world.MeshService->IsPendingGpuApply(data.coord) &&
        !world.MeshService->IsGpuExtractInFlight(data.coord) &&
        !world.MeshService->GetCache().HasPendingCaptureWork(data.coord) &&
        std::find(work.StaleMesh.begin(), work.StaleMesh.end(), data.coord) ==
            work.StaleMesh.end())
    {
      work.StaleMesh.push_back(data.coord);
    }
  }
  for (const auto &dependency : work.BoundaryBands)
  {
    world.Persistence->EnqueueBoundaryDependencyRelight(
        world, dependency.first.x * CHUNK_SIZE, dependency.first.y * CHUNK_SIZE,
        dependency.second.x, dependency.second.y);
  }
}

void UAsyncRelightDriver::ScheduleRemeshAndFinalize(
    UWorld &world, const RelightComputeResult &result, ApplyPreparation &work,
    const DrainBudget &budget, bool priority_mesh,
    bool enqueue_background_frontier, bool audit_relight,
    int audit_unsatisfied_solid_n, int audit_ownerless_solid_n)
{
  using Install = ColumnRelightInstallDomain;
  const auto &sources = result.retry_spec.block_positions;
  std::vector<glm::ivec2> primary_grounds;
  primary_grounds.reserve(sources.size());
  for (const glm::ivec3 &pos : sources)
  {
    const glm::ivec3 chunk = UChunkManager::WorldToChunk(pos);
    primary_grounds.push_back(glm::ivec2(chunk.x, chunk.z));
  }
  const bool defer_side_iter =
      ShouldDeferHeavyApplySideEffects(
          world.PhysicsTelemetryData.RelightApplyMsPrev,
          world.PhysicsTelemetryData.RelightApplyNPrev) &&
      !ShouldSkipDeferHeavyApplyUnderPl(budget.PlFocusN) && !budget.ConsumeMode;
  const bool primary_only_apply = budget.ConsumeMode || defer_side_iter;
  const bool force_unchanged_relit =
      !work.StaleMesh.empty() || !work.FirstMesh.empty();
  std::vector<glm::ivec3> relit_coords;
  if (!work.Changes.any_changed() && !force_unchanged_relit)
  {
    for (const glm::ivec2 &g : primary_grounds)
    {
      ReleaseInactiveAsyncRelightColumn(world, g);
      if (result.finalize_pending_gate && world.ClearPendingLightBeforeMesh(g) &&
          world.HasCurrentColumnLightCoverage(g, result.retry_spec.min_world_y,
                                              result.retry_spec.max_world_y))
      {
        world.SetColumnEmergeState(glm::ivec3(g.x, 0, g.y),
                                   ColumnEmergeState::LitReady);
      }
    }
  }
  else
  {
    relit_coords = work.Changes.changed_coords;
    for (const glm::ivec3 &coord : work.StaleMesh)
    {
      if (std::find(relit_coords.begin(), relit_coords.end(), coord) ==
          relit_coords.end())
      {
        relit_coords.push_back(coord);
      }
    }
    for (const glm::ivec3 &coord : work.FirstMesh)
    {
      if (std::find(relit_coords.begin(), relit_coords.end(), coord) ==
          relit_coords.end())
      {
        relit_coords.push_back(coord);
      }
    }
    if (work.Changes.any_changed() && world.MeshService)
    {
      world.MeshService->QueueMeshDependencyInvalidations(
          world.BlockWorld, work.Changes.changed_coords, "relight_light_change");
    }
    if (!work.Changes.any_changed() && relit_coords.empty())
    {
      for (const RelightChunkLightData &chunk_data : result.chunks)
      {
        if (world.BlockWorld.GetChunkManager().GetChunk(chunk_data.coord))
        {
          relit_coords.push_back(chunk_data.coord);
        }
      }
    }
    if (Install::observer)
    {
      Install::observer->Plan(relit_coords.size(), primary_grounds.size());
    }
    world.MarkRelitChunksForMesh(relit_coords, /*priority_mesh=*/true,
                                 primary_grounds, result.finalize_pending_gate,
                                 /*primary_only=*/primary_only_apply,
                                 result.visible_draw_gate_repair);
    for (const glm::ivec3 &coord : work.FirstMesh)
    {
      const bool owner_before = world.HasMeshOrFirstMeshOwner(coord);
      if (!owner_before)
      {
        world.EnsureVisualRepairDirtyPriority(coord);
      }
      if (audit_relight && world.MeshService)
      {
        const glm::ivec2 column(coord.x, coord.z);
        const auto &flow_scheduler = world.GetColumnFlowExecutor().Scheduler();
        const auto &cache = world.MeshService->GetCache();
        const MeshPublishRevs published = cache.GetMeshPublishRevs(coord);
        int32_t dirty_queue_index = -1;
        int32_t dirty_queue_size = 0;
        const uint8_t dirty_queue_kind = cache.GetDirtyQueueTrace(
            coord, dirty_queue_index, dirty_queue_size);
        CubatariumLogInfo(
            "RelightAudit",
            "first_mesh_repair job=" + std::to_string(result.job_id) +
                " coord=(" + std::to_string(coord.x) + "," +
                std::to_string(coord.y) + "," + std::to_string(coord.z) +
                ") action=" + (owner_before ? "preserve_owner" : "ensure") +
                " resident=" +
                std::to_string(
                    world.BlockWorld.GetChunkManager().HasChunk(coord)) +
                " admit=" + std::to_string(cache.ShouldAdmitDirtyCoord(coord)) +
                " enter_lit=" + std::to_string(cache.IsEnterLitQuiesce()) +
                " enter_gpu=" + std::to_string(cache.IsEnterGpuQuiesceDrain()) +
                " terminal_held=" +
                std::to_string(cache.IsEnterTerminalHeld(coord)) +
                " dirty=" + std::to_string(cache.IsChunkMeshDirty(coord)) +
                " dirty_queue=" + std::to_string(dirty_queue_kind) + ":" +
                std::to_string(dirty_queue_index) + "/" +
                std::to_string(dirty_queue_size) + " dirty_age_frames=" +
                std::to_string(cache.GetDirtyQueueAgeFrames(coord)) +
                " inflight=" +
                std::to_string(cache.HasInflightMeshBuild(coord)) + " raa=" +
                std::to_string(cache.IsRemeshAfterApplyPending(coord)) +
                " gpu_pending=" +
                std::to_string(world.MeshService->IsPendingGpuApply(coord)) +
                " gpu_extract=" +
                std::to_string(world.MeshService->IsGpuExtractInFlight(coord)) +
                " scheduled=" +
                std::to_string(cache.WasScheduledThisFrame(coord)) +
                " first_mesh=" +
                std::to_string(
                    flow_scheduler.Contains(column, ColumnWorkKind::FirstMesh)) +
                " mesh_revision=" +
                std::to_string(world.MeshService->GetChunkMeshRevision(coord)) +
                " published_geom=" + std::to_string(published.geom_rev));
      }
    }
    ++world.PhysicsTelemetryData.RelightApplyToMarkRelitN;
  }
  if (audit_relight && world.MeshService)
  {
    AuditSliceHandoff(world, *world.MeshService, world.Persistence.get(),
                      result, relit_coords, primary_grounds, work.Changes,
                      work.StaleMesh, primary_only_apply);
  }
  ++world.PhysicsTelemetryData.RelightApplyN;
  if (result.finalize_pending_gate)
  {
    ++world.PhysicsTelemetryData.RelightApplyFinalN;
  }
  else
  {
    ++world.PhysicsTelemetryData.RelightApplyPartialN;
  }
  if (audit_relight)
  {
    int ownerless_mesh_repair_owned_n = 0;
    if (world.MeshService)
    {
      for (const glm::ivec3 &coord : work.FirstMesh)
      {
        if (world.HasMeshOrFirstMeshOwner(coord))
        {
          ++ownerless_mesh_repair_owned_n;
        }
      }
    }
    CubatariumLogInfo(
        "RelightAudit",
        "apply job=" + std::to_string(result.job_id) +
            " source_count=" + std::to_string(sources.size()) +
            " chunks=" + std::to_string(result.chunks.size()) + " changed=" +
            std::to_string(work.Changes.changed_coords.size()) +
            " stale_mesh=" + std::to_string(work.StaleMesh.size()) +
            " unsatisfied_solid=" + std::to_string(audit_unsatisfied_solid_n) +
            " ownerless_solid=" + std::to_string(audit_ownerless_solid_n) +
            " first_mesh_repair=" + std::to_string(work.FirstMesh.size()) +
            ":" + std::to_string(ownerless_mesh_repair_owned_n) +
            " force_unchanged=" + std::to_string(force_unchanged_relit) +
            " finalize=" + std::to_string(result.finalize_pending_gate) +
            " draw_gate=" + std::to_string(result.visible_draw_gate_repair) +
            " submit_epoch=" + std::to_string(result.submitEpoch));
  }
  for (const glm::ivec2 &g : primary_grounds)
  {
    ReleaseInactiveAsyncRelightColumn(world, g);
  }
  if (priority_mesh && !defer_side_iter && !budget.ConsumeMode)
  {
    world.PlayerRelightMeshBurstFrames = 3;
  }
  if (enqueue_background_frontier && result.frontier_unfinished &&
      world.Persistence && !defer_side_iter && !budget.ConsumeMode)
  {
    for (const glm::ivec3 &pos : sources)
    {
      world.Persistence->TryEnqueueTerrainColumnRelight(
          world, pos.x, pos.z, /*priority=*/false,
          world.ProceduralTemplate.MinHeight, /*max_y=*/-1);
    }
  }
}

void UAsyncRelightDriver::UpdateDrainTelemetry(
    UWorld &world, const DrainBudget &budget, int applied, bool stopped_by_time,
    bool stopped_by_cap, Clock::time_point t0)
{
  const auto t1 = Clock::now();
  if (applied > 0 || world.AsyncRelight->HasPendingWork())
  {
    world.PhysicsTelemetryData.FullRelightMs = ElapsedMs(t0, t1);
  }
  const double frame_unit_ms =
      applied > 0 ? world.PhysicsTelemetryData.FullRelightMs /
                        static_cast<double>(applied)
                  : budget.UnitMsPrev;
  world.PhysicsTelemetryData.ApplyBinding = static_cast<int>(
      ClassifyApplyBinding(applied, budget.ReadyAtStart, stopped_by_time,
                           stopped_by_cap, frame_unit_ms, budget.SliceMs,
                           budget.EarnedCap));
  if (applied > 0)
  {
    const double sample = RelightApplyCapUnitMs(
        frame_unit_ms,
        world.PhysicsTelemetryData.RelightApplyLightMs /
            static_cast<double>(applied),
        world.PhysicsTelemetryData.RelightApplyInstallMs /
            static_cast<double>(applied));
    world.PhysicsTelemetryData.RelightCapUnitEma = RelightSmoothCapUnitMs(
        world.PhysicsTelemetryData.RelightCapUnitEma, sample);
  }
  world.PhysicsTelemetryData.AsyncRelightInflight =
      static_cast<uint64_t>(world.AsyncRelight->GetInFlightCount());
  world.PhysicsTelemetryData.MarkRelitToFmDirtyN =
      world.PhysicsTelemetryData.FmDirtyEnqueueFromMarkRelitN;
  if (applied > 0 && budget.VbFocusN >= 20 &&
      (world.PhysicsTelemetryData.GpuFinishN > 0 ||
       world.PhysicsTelemetryData.MarkRelitToFmDirtyN > 0 ||
       world.PhysicsTelemetryData.MarkRelitChainProgressFrames > 0))
  {
    world.PhysicsTelemetryData.PostRelightApplyMeshDrainFloor = 14;
  }
  if (world.PhysicsTelemetryData.MarkRelitToFmDirtyN > 0 &&
      world.PhysicsTelemetryData.MissCompletionStuckFrames > 30)
  {
    world.PhysicsTelemetryData.PostRelightApplyMeshDrainFloor = (std::max)(
        world.PhysicsTelemetryData.PostRelightApplyMeshDrainFloor, 14);
  }
  world.PhysicsTelemetryData.RelightDiscardedLate =
      world.AsyncRelight->GetDiscardedLateCount();
  world.AsyncRelight->TransferDiscardedJobs(world.DeferredRelightRetries);
}

int UAsyncRelightDriver::DrainAsyncRelightResults(
    UWorld &world, int max_per_frame, bool priority_mesh,
    bool enqueue_background_frontier)
{
  if (!world.AsyncRelight || !world.BlockRegistry || world.ShutdownPrepared ||
      world.DeferredRelightRetries.IsSuspended() ||
      (world.ReturnedRelightResult && world.LightingPipeline &&
       !world.LightingPipeline->RequiresLitGate()))
  {
    return 0;
  }
  if (ColumnFrameObservation::Path())
  {
    ColumnFrameObservation::Read(world, ColumnFrameObservation::Relight,
                                 max_per_frame, 0,
                                 world.DeferredRelightRetries.FrontJobId());
  }
  using Install = ColumnRelightInstallDomain;
  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  if (audit_relight)
  {
    CubatariumLogInfo(
        "RelightAudit",
        "drain cap=" + std::to_string(max_per_frame) + " inflight=" +
            std::to_string(world.AsyncRelight->GetInFlightCount()) +
            " queued=" +
            std::to_string(world.AsyncRelight->GetQueuedJobCount()) +
            " running=" +
            std::to_string(world.AsyncRelight->GetRunningJobCount()) +
            " completed=" +
            std::to_string(world.AsyncRelight->GetCompletedSize()));
  }
  TraceRelightWatchdog(world);
  const auto t0 = Clock::now();
  const double miss_reserved_ms =
      static_cast<double>(URuntimeTuning::Get().MissReservedMs);
  int applied = 0;

  DrainDeferredRetries(world, max_per_frame, t0, miss_reserved_ms);
  DrainBudget budget = ComputeApplyBudget(world, max_per_frame, miss_reserved_ms);
  if (budget.ThroughputMode)
  {
    world.PhysicsTelemetryData.RelightThroughputHoldN = 5;
  }
  else if (!budget.EnterPass &&
           world.PhysicsTelemetryData.RelightThroughputHoldN > 0)
  {
    budget.ThroughputMode = true;
    --world.PhysicsTelemetryData.RelightThroughputHoldN;
  }
  world.PhysicsTelemetryData.RelightApplyPolicyMs += ElapsedMs(t0, Clock::now());

  bool stopped_by_time = false;
  bool stopped_by_cap = false;
  int examined = 0;
  while (examined < budget.RelightApplyCap)
  {
    if (examined > 0 && ElapsedMs(t0, Clock::now()) >= budget.SliceMs)
    {
      stopped_by_time = true;
      break;
    }
    const auto drain_t0 = Clock::now();
    if (!world.ReturnedRelightResult)
    {
      try
      {
        auto batch = world.AsyncRelight->DrainCompleted(/*max_per_frame=*/1);
        if (batch.empty())
        {
          break;
        }
        static_assert(std::is_nothrow_move_constructible_v<RelightComputeResult>);
        world.ReturnedRelightResult.emplace(std::move(batch.front()));
      }
      catch (const std::bad_alloc &)
      {
        break;
      }
    }
    const auto merge_t0 = Clock::now();
    world.PhysicsTelemetryData.RelightDrainCompletedMs +=
        ElapsedMs(drain_t0, merge_t0);
    const RelightComputeResult &result = *world.ReturnedRelightResult;
    ++examined;
    if (Install::observer)
    {
      Install::observer->Examine(world, result);
    }

    const ValidationOutcome validation =
        ValidateOrRequeueResult(world, result, audit_relight);
    if (validation == ValidationOutcome::Requeued)
    {
      continue;
    }
    if (validation == ValidationOutcome::RetryBreak)
    {
      break;
    }

    auto prepared = PrepareLightApply(world, result);
    if (!prepared)
    {
      break;
    }

    struct EndRelightApply
    {
      bool &Active;
      ~EndRelightApply() { Active = false; }
    } end_apply{world.ApplyingReturnedRelight};
    world.ApplyingReturnedRelight = true;
    ++applied;

    int audit_unsatisfied_solid_n = 0;
    int audit_ownerless_solid_n = 0;
    InstallLightResult(world, result, *prepared, audit_relight,
                       audit_unsatisfied_solid_n, audit_ownerless_solid_n);
    const auto light_t1 = Clock::now();
    const double merge_ms = ElapsedMs(merge_t0, light_t1);
    world.PhysicsTelemetryData.RelightMergeLightMs += merge_ms;
    world.PhysicsTelemetryData.RelightApplyLightMs += merge_ms;

    ScheduleRemeshAndFinalize(world, result, *prepared, budget, priority_mesh,
                              enqueue_background_frontier, audit_relight,
                              audit_unsatisfied_solid_n,
                              audit_ownerless_solid_n);
    const auto install_t1 = Clock::now();
    world.PhysicsTelemetryData.RelightApplyInstallMs +=
        ElapsedMs(light_t1, install_t1);

    world.ReturnedRelightResult.reset();
    const double elapsed_ms = ElapsedMs(t0, Clock::now());
    if (ShouldStopRelightApplySlice(
            elapsed_ms, applied, budget.SliceMs, budget.EnterPass,
            budget.ThroughputMode, budget.EarnedCap, budget.UnitMsPrev,
            budget.VbStalledN, budget.LightUnitMsPrev, budget.InstallUnitMsPrev,
            budget.ReadyAtStart, world.PhysicsTelemetryData.RelightFifoN,
            budget.FifoSoftCap, world.PhysicsTelemetryData.PendingLightN))
    {
      stopped_by_cap = applied >= budget.EarnedCap;
      stopped_by_time = elapsed_ms >= budget.SliceMs && !stopped_by_cap;
      break;
    }
  }

  UpdateDrainTelemetry(world, budget, applied, stopped_by_time, stopped_by_cap,
                       t0);
  return applied;
}

bool UAsyncRelightDriver::HasPendingAsyncRelightWork(const UWorld &world) const
{
  return ((!world.LightingPipeline || world.LightingPipeline->RequiresLitGate()) &&
          (world.ReturnedRelightResult ||
           !world.DeferredRelightRetries.Empty())) ||
         (world.AsyncRelight && world.AsyncRelight->HasPendingWork());
}

int UAsyncRelightDriver::GetAsyncRelightInFlightCount(
    const UWorld &world) const
{
  return world.AsyncRelight ? world.AsyncRelight->GetInFlightCount() : 0;
}

size_t UAsyncRelightDriver::GetRelightCompletedSize(const UWorld &world) const
{
  return world.AsyncRelight ? world.AsyncRelight->GetCompletedSize() : 0;
}

size_t UAsyncRelightDriver::GetRelightCompletedCapacity(
    const UWorld &world) const
{
  return world.AsyncRelight ? world.AsyncRelight->GetCompletedCapacity() : 0;
}

uint64_t UAsyncRelightDriver::GetRelightCompletedDiscardedOverflow(
    const UWorld &world) const
{
  return world.AsyncRelight
             ? world.AsyncRelight->GetCompletedDiscardedOverflow()
             : 0;
}

void UAsyncRelightDriver::SetRelightCompletedCapacity(UWorld &world, size_t cap)
{
  EnsureAsyncRelightBuilder(world);
  if (world.AsyncRelight)
  {
    const auto slots =
        cap > 0 ? cap
                : static_cast<size_t>(world.AsyncRelight->GetMaxPipelineDepth());
    world.AsyncRelight->SetCompletedCapacity(slots);
  }
}

bool UAsyncRelightDriver::IsAsyncRelightColumnInFlight(
    const UWorld &world, glm::ivec2 ground_xz) const
{
  if (world.ReturnedRelightResult && !world.ApplyingReturnedRelight &&
      (!world.LightingPipeline || world.LightingPipeline->RequiresLitGate()))
  {
    const auto &request = world.ReturnedRelightResult->retry_spec;
    if (request.column_center_only && !request.block_positions.empty())
    {
      const auto center =
          UChunkManager::WorldToChunk(request.block_positions.front());
      if (glm::ivec2(center.x, center.z) == ground_xz)
      {
        return true;
      }
    }
  }
  const auto it = world.AsyncRelightColumnsInFlight.find(ground_xz);
  return it != world.AsyncRelightColumnsInFlight.end() && world.AsyncRelight &&
         world.AsyncRelight->HasInFlightJob(it->second);
}

void UAsyncRelightDriver::ReleaseInactiveAsyncRelightColumn(UWorld &world,
                                                            glm::ivec2 column)
{
  if (!IsAsyncRelightColumnInFlight(world, column))
  {
    world.AsyncRelightColumnsInFlight.erase(column);
  }
}

bool UAsyncRelightDriver::IsTerrainColumnRelightQueued(
    const UWorld &world, glm::ivec2 ground_xz) const
{
  return world.Persistence &&
         world.Persistence->IsTerrainColumnRelightQueued(ground_xz *
                                                         CHUNK_SIZE);
}

void UAsyncRelightDriver::PopulateRendererRelightQueueTrace(
    const UWorld &world, glm::ivec2 chunk_column,
    VisualBlackTraceRecord &trace) const
{
  if (world.Persistence)
  {
    const glm::ivec2 block_key = chunk_column * CHUNK_SIZE;
    const auto queue =
        world.Persistence->GetTerrainColumnRelightQueueInfo(block_key);
    trace.relight_queue_kind =
        queue.deferred_visible && !queue.keyed
            ? 6
            : (queue.deferred_far && !queue.keyed
                   ? 7
                   : (!queue.keyed
                          ? 0
                          : (!queue.in_deque ? 3 : (queue.priority ? 1 : 2))));
    trace.relight_y_band_defined = queue.y_band_defined ? 1 : 0;
    trace.relight_queue_index = queue.queue_index;
    trace.relight_queue_size = queue.queue_size;
    trace.relight_band_min_y = queue.min_world_y;
    trace.relight_band_max_y = queue.max_world_y;
  }
  const auto &flow = world.GetColumnFlowExecutor().Scheduler();
  trace.column_flow_ticket_flags =
      (flow.Contains(chunk_column, ColumnWorkKind::RelightThenMesh) ? 1u << 0
                                                                    : 0u) |
      (flow.Contains(chunk_column, ColumnWorkKind::FirstMesh) ? 1u << 1 : 0u) |
      (flow.Contains(chunk_column, ColumnWorkKind::RemeshSeam) ? 1u << 2 : 0u) |
      (flow.Contains(chunk_column, ColumnWorkKind::PromoteRelight) ? 1u << 3
                                                                   : 0u);
}

void UAsyncRelightDriver::ReconcileAsyncRelightColumnInFlight(UWorld &world)
{
  for (auto it = world.AsyncRelightColumnsInFlight.begin();
       it != world.AsyncRelightColumnsInFlight.end();)
  {
    if (!world.AsyncRelight || !world.AsyncRelight->HasInFlightJob(it->second))
    {
      it = world.AsyncRelightColumnsInFlight.erase(it);
    }
    else
    {
      ++it;
    }
  }
}

uint64_t UAsyncRelightDriver::GetRelightDiscardedLateCount(
    const UWorld &world) const
{
  return world.AsyncRelight ? world.AsyncRelight->GetDiscardedLateCount() : 0;
}

void UAsyncRelightDriver::WaitForPendingRelightJobs(UWorld &world)
{
  if (world.AsyncRelight)
  {
    world.AsyncRelight->WaitIdle();
  }
}

bool UAsyncRelightDriver::WaitForPendingRelightJobsFor(
    UWorld &world, const std::chrono::milliseconds timeout)
{
  if (!world.AsyncRelight)
  {
    return true;
  }
  if (timeout.count() <= 0)
  {
    return !world.AsyncRelight->HasPendingWork();
  }
  return world.AsyncRelight->WaitIdleFor(timeout);
}

void UAsyncRelightDriver::CancelAsyncRelightWork(UWorld &world)
{
  if (!world.AsyncRelight)
  {
    return;
  }
  world.AsyncRelight->CancelPending();
  world.AsyncRelightColumnsInFlight.clear();
  world.AsyncRelight->TransferDiscardedJobs(world.DeferredRelightRetries);
  world.AsyncRelight->TransferOverflowJobs(world.DeferredRelightRetries);
}

ColumnRelightInstallDomain ColumnRelightInstallDomain::Read(const UWorld &world)
{
  const auto *streaming = world.GetStreamingService();
  if (!streaming)
  {
    return {};
  }
  const auto inputs = world.ReadRelightOwnerInputs();
  if (!inputs)
  {
    return {};
  }
  return {world.GetColumnRecords().ReadBirthSource(),
          streaming->ReadColumnRelightProducerSource(world), *inputs,
          world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),
          UWorld::kAsyncRelightRequestLimit};
}

std::optional<ColumnRelightInstallDomain::Limits>
ColumnRelightInstallDomain::Upper(const UWorld &world, int cap) const
{
  if (!Same(Read(world)))
  {
    return std::nullopt;
  }
  return Price(world.GetColumnRecords(), cap);
}

void ColumnRelightInstallDomain::Witness::Examine(
    const UWorld &owner, const RelightComputeResult &result) noexcept
{
  ++examined;
  max_chunks = result.chunks.size();
  max_sources = result.retry_spec.block_positions.size();
  const auto &job = result.retry_spec.GetAdmission();
  const auto *input = job.InputFor(owner.GetBlockWorld().GetVerticalProfile());
  valid &= source && world == &owner && input &&
           job.Matches(&owner, source->producer.builder, source->producer.clock,
                       source->mesh_epoch, result.job_id) &&
           result.job_id == result.retry_spec.job_id &&
           result.submitEpoch == job.BuilderEpoch() &&
           result.submitEpoch == source->producer.submit_epoch &&
           input->positions == max_sources && max_chunks <= input->targets &&
           Input::Add(outputs, max_chunks, outputs) &&
           Input::Add(grounds, max_sources, grounds);
}

// Thin UWorld forwarding delegates -> UAsyncRelightDriver.
void UWorld::ApplyEditFastRelight(
    const std::vector<glm::ivec3> &block_positions,
    PhysicsEditInvalidations *batch)
{
  GetAsyncRelightDriver().ApplyEditFastRelight(*this, block_positions, batch);
}

void UWorld::UpdateEditRelightTelemetry()
{
  GetAsyncRelightDriver().UpdateEditRelightTelemetry(*this);
}

void UWorld::TickPlayerRelightMeshBurst()
{
  GetAsyncRelightDriver().TickPlayerRelightMeshBurst(*this);
}

RelightRequestAdmission UWorld::MakeRelightAdmission(
    const RelightJobSpec &input, uint64_t job_id,
    const RelightJobSpec *predecessor,
    RelightRequestAdmission::Path path) const noexcept
{
  return UAsyncRelightDriver::MakeRelightAdmission(*this, input, job_id,
                                                   predecessor, path);
}

std::shared_ptr<USharedCpuJobPool> UWorld::EnsureSharedCpuJobPool()
{
  return GetAsyncRelightDriver().EnsureSharedCpuJobPool(*this);
}

void UWorld::EnsureAsyncRelightBuilder()
{
  GetAsyncRelightDriver().EnsureAsyncRelightBuilder(*this);
}

bool UWorld::EnqueueAsyncPlayerRelight(
    const std::vector<glm::ivec3> &block_positions, int min_world_y)
{
  return GetAsyncRelightDriver().EnqueueAsyncPlayerRelight(*this,
                                                           block_positions,
                                                           min_world_y);
}

bool UWorld::HasAsyncRelightJobIdRoom() const
{
  return GetAsyncRelightDriver().HasAsyncRelightJobIdRoom(*this);
}

RelightCaptureInputDomain UWorld::ReadDeferredRelightInput(
    uint64_t job_id) const noexcept
{
  return UAsyncRelightDriver::ReadDeferredRelightInput(*this, job_id);
}

std::optional<RelightOwnerInputs> UWorld::ReadRelightOwnerInputs() const
{
  return GetAsyncRelightDriver().ReadRelightOwnerInputs(*this);
}

bool UWorld::HasAsyncRelightAdmissionRoom() const
{
  return GetAsyncRelightDriver().HasAsyncRelightAdmissionRoom(*this);
}

bool UWorld::EnqueueAsyncTerrainColumnRelight(
    int world_x, int world_z, int min_y, int max_y, bool include_skylight,
    bool include_block_light, bool finalize_pending_gate,
    bool visible_draw_gate_repair, const char *audit_source)
{
  return GetAsyncRelightDriver().EnqueueAsyncTerrainColumnRelight(
      *this, world_x, world_z, min_y, max_y, include_skylight,
      include_block_light, finalize_pending_gate, visible_draw_gate_repair,
      audit_source);
}

bool UWorld::EnqueueAsyncChunkSkylightRelight(glm::ivec3 chunk_coord,
                                              int frontier_iterations)
{
  return GetAsyncRelightDriver().EnqueueAsyncChunkSkylightRelight(
      *this, chunk_coord, frontier_iterations);
}

bool UWorld::EnqueueAsyncChunkRelight(glm::ivec3 chunk_coord,
                                      bool include_skylight,
                                      bool include_block_light,
                                      int frontier_iterations)
{
  return GetAsyncRelightDriver().EnqueueAsyncChunkRelight(
      *this, chunk_coord, include_skylight, include_block_light,
      frontier_iterations);
}

void UWorld::TraceRelightWatchdog()
{
  GetAsyncRelightDriver().TraceRelightWatchdog(*this);
}

int UWorld::DrainAsyncRelightResults(int max_per_frame, bool priority_mesh,
                                     bool enqueue_background_frontier)
{
  return GetAsyncRelightDriver().DrainAsyncRelightResults(
      *this, max_per_frame, priority_mesh, enqueue_background_frontier);
}

void UWorld::DrainAsyncRelightResults()
{
  DrainAsyncRelightResults(4, true, true);
}

bool UWorld::HasPendingAsyncRelightWork() const
{
  return GetAsyncRelightDriver().HasPendingAsyncRelightWork(*this);
}

int UWorld::GetAsyncRelightInFlightCount() const
{
  return GetAsyncRelightDriver().GetAsyncRelightInFlightCount(*this);
}

size_t UWorld::GetRelightCompletedSize() const
{
  return GetAsyncRelightDriver().GetRelightCompletedSize(*this);
}

size_t UWorld::GetRelightCompletedCapacity() const
{
  return GetAsyncRelightDriver().GetRelightCompletedCapacity(*this);
}

uint64_t UWorld::GetRelightCompletedDiscardedOverflow() const
{
  return GetAsyncRelightDriver().GetRelightCompletedDiscardedOverflow(*this);
}

void UWorld::SetRelightCompletedCapacity(size_t cap)
{
  GetAsyncRelightDriver().SetRelightCompletedCapacity(*this, cap);
}

bool UWorld::IsAsyncRelightColumnInFlight(glm::ivec2 ground_xz) const
{
  return GetAsyncRelightDriver().IsAsyncRelightColumnInFlight(*this, ground_xz);
}

void UWorld::ReleaseInactiveAsyncRelightColumn(glm::ivec2 column)
{
  GetAsyncRelightDriver().ReleaseInactiveAsyncRelightColumn(*this, column);
}

bool UWorld::IsTerrainColumnRelightQueued(glm::ivec2 ground_xz) const
{
  return GetAsyncRelightDriver().IsTerrainColumnRelightQueued(*this, ground_xz);
}

void UWorld::PopulateRendererRelightQueueTrace(
    glm::ivec2 chunk_column, VisualBlackTraceRecord &trace) const
{
  GetAsyncRelightDriver().PopulateRendererRelightQueueTrace(*this, chunk_column,
                                                            trace);
}

void UWorld::ReconcileAsyncRelightColumnInFlight()
{
  GetAsyncRelightDriver().ReconcileAsyncRelightColumnInFlight(*this);
}

uint64_t UWorld::GetRelightDiscardedLateCount() const
{
  return GetAsyncRelightDriver().GetRelightDiscardedLateCount(*this);
}

void UWorld::WaitForPendingRelightJobs()
{
  GetAsyncRelightDriver().WaitForPendingRelightJobs(*this);
}

bool UWorld::WaitForPendingRelightJobsFor(
    const std::chrono::milliseconds timeout)
{
  return GetAsyncRelightDriver().WaitForPendingRelightJobsFor(*this, timeout);
}

void UWorld::CancelAsyncRelightWork()
{
  GetAsyncRelightDriver().CancelAsyncRelightWork(*this);
}

} // namespace cutum
