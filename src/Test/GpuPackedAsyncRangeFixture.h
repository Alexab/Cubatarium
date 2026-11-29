#pragma once

#include "Core/Jobs/PipelineAdmission.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Test/GpuPackedSyncFinishFixture.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Lighting/FlatLightingPipeline.h"

namespace cutum::gpu_packed_async_range_fixture
{
using gpu_packed_kick_fixture::Check;
using gpu_packed_sync_finish_fixture::FinishProbe;
using gpu_packed_sync_finish_fixture::kPatchSide;
using gpu_packed_sync_finish_fixture::kTopFirst;
using gpu_packed_sync_finish_fixture::kTopQuads;
inline constexpr BlockId kSolid = gpu_packed_kick_fixture::kPreviousShell;

inline void BuildTopWindow(UBlockWorld &world, glm::ivec3 coord)
{
  auto &manager = world.GetChunkManager();
  auto &center = *manager.GetChunk(coord);
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        center.SetBlockLocal({x, y, z}, kSolid);

  for (int axis = 0; axis < 3; ++axis)
    for (int step : {-1, 1})
    {
      glm::ivec3 neighbor_coord = coord;
      neighbor_coord[axis] += step;
      manager.EnsureChunk(neighbor_coord);
      auto &neighbor = *manager.GetChunk(neighbor_coord);
      const auto u = (axis + 1) % 3;
      const auto v = (axis + 2) % 3;
      glm::ivec3 local{};
      local[axis] = step > 0 ? 0 : CHUNK_SIZE - 1;
      for (local[v] = 0; local[v] < CHUNK_SIZE; ++local[v])
        for (local[u] = 0; local[u] < CHUNK_SIZE; ++local[u])
        {
          const bool window = axis == 1 && step == 1 &&
              local.x >= 3 && local.x < 3 + kPatchSide &&
              local.z >= 3 && local.z < 3 + kPatchSide;
          neighbor.SetBlockLocal(local, window ? BLOCK_AIR : kSolid);
        }
    }
  for (int x = 3; x < 3 + kPatchSide; ++x)
    for (int z = 3; z < 3 + kPatchSide; ++z)
      center.SetBlockLocal({x, CHUNK_SIZE - 1, z},
                           static_cast<BlockId>(kTopFirst + (x - 3) * kPatchSide + z - 3));
}

template <class CacheAccess>
void Run(Check expect, UBlockRegistry &registry, const UBlockDefinitionStorage *definitions,
         RenderSettings settings)
{
  const auto fixture_storage = UGpuMeshPipeline::OrdinaryRangeStorageUpper(kTopQuads);
  const auto max_storage =
      UGpuMeshPipeline::OrdinaryRangeStorageUpper(UGpuMeshSlotAllocator::kMaxQuadsPerSlot);
  const auto empty_storage = UGpuMeshPipeline::OrdinaryRangeStorageUpper(0);
  const auto outside_storage =
      UGpuMeshPipeline::OrdinaryRangeStorageUpper(UGpuMeshSlotAllocator::kMaxQuadsPerSlot + 1u);
  expect(fixture_storage.reallocation_peak.supported && fixture_storage.reallocation_peak.requested == 1920 &&
             fixture_storage.retained_capacity.requested == 1152 &&
             max_storage.reallocation_peak.supported && max_storage.reallocation_peak.requested == 73758 &&
             max_storage.retained_capacity.requested == 44247 &&
             empty_storage.reallocation_peak.supported && empty_storage.reallocation_peak.requested == 0 &&
             !outside_storage.reallocation_peak.supported,
         "the measured fixture size and full source-derived ordinary range domain have separate bounds");

  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  auto &credits = UPipelineAdmission::Get();
  constexpr size_t range_prefixes = 3;
  for (size_t prefix = 0; prefix < range_prefixes; ++prefix)
  {
    const auto gpu_baseline = credits.GpuPendingBytes();
    const auto result_baseline = credits.ResultPendingBytes();
    const glm::ivec3 coord(0, 0, 0);
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetBlock({8, 8, 8}, kSolid);
    UGpuGreedyMesher backend;
    UChunkMeshCache cache;
    cache.SetMesherBackend(&backend);
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus(coord, 4, 1);
    CacheAccess::InitPacked(cache, UGpuMeshPipeline::kReadbackRing + 2);
    auto &pipeline = *cache.GetGpuMeshPipeline();
    auto &allocator = pipeline.GetAllocator();
    UFlatLightingPipeline flat;
    const auto admit = [&] {
      cache.MarkDirtyPriority(coord);
      flat.FillAllLoadedChunks(world);
      const auto *chunk = world.GetChunkManager().GetChunk(coord);
      auto snapshot = CacheAccess::CaptureOwned(cache, world, coord);
      const auto revision = snapshot.sourceRevision;
      const auto epoch = snapshot.sourceWorldEpoch;
      auto &demand = cache.GetRenderDemandStore();
      demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(),
                        0, 1.0, epoch, chunk->GetIncarnation());
      demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                        chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      expect(CacheAccess::AdmitCpuThenAdvanceReceiptFrame(cache, std::move(snapshot), registry) &&
                 cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "the actual worker accepts and completes the captured Flat geometry");
      const auto ready = cache.InspectPublicationStorage({});
      expect(ready.completed_results == 1 && ready.completed_gpu_snapshots == 1,
             "the worker result owns a real deferred GPU snapshot");
      cache.DrainAsyncMeshResults(world, registry, 1);
      expect(cache.GetPendingGpuAppliesCount() == 1 && credits.GpuPendingBytes() > gpu_baseline &&
                 credits.ResultPendingBytes() > result_baseline,
             "ordinary cache admission binds both real credits to the pending GPU payload");
    };

    admit();
    for (int step = 0; step < 8 && cache.GetPendingGpuAppliesCount(); ++step)
    {
      CacheAccess::DrainPacked(cache, world, registry);
      glFinish();
    }
    const auto *prior = allocator.GetSlot(coord);
    expect(cache.GetPendingGpuAppliesCount() == 0 && cache.HasLiveGpuDraw(coord) &&
               cache.IsPublishedMeshCurrentForInputs(coord, world) && prior &&
               prior->QuadCount == gpu_packed_kick_fixture::kFaceCount &&
               credits.GpuPendingBytes() == gpu_baseline && credits.ResultPendingBytes() == result_baseline,
           "actual worker, cache and driver first establish a current packed predecessor");
    const auto prior_index = static_cast<int>(prior->OffsetQuads / UGpuMeshSlotAllocator::kMaxQuadsPerSlot);
    const auto prior_generation = prior->generation;
    const auto prior_faces = gpu_packed_kick_fixture::ReadFaces(allocator, prior_index);
    const auto previous = cache.GetPublishCount(coord);
    auto *old_ranges = CacheAccess::PublishedPackedRanges(cache, coord).data();

    BuildTopWindow(world, coord);
    admit();
    FinishProbe probe(FinishProbe::Mode::ObserveRanges, prefix);
    CacheAccess::KickOnly(cache, registry);
    expect(CacheAccess::AdvancePackedToKicked(cache, registry), "the real candidate obtains its packed quad fence");
    glFinish();
    const auto *owner = &CacheAccess::PackedRangePending(cache);
    const auto *catalog = owner->inputCatalog.get();
    const auto *result_credit = owner->resultCredit.get();
    const auto *gpu_credit = owner->gpuCredit.get();
    const auto result_charged = credits.ResultPendingBytes();
    const auto gpu_charged = credits.GpuPendingBytes();
    const auto revision = owner->sourceRevision;
    const auto job = owner->stageTrace.job_id;
    const auto staging = owner->ticket.slotKey;
    const auto ring = gpu_packed_kick_fixture::Access::Ring(pipeline);
    const auto readback_index = owner->ticket.pboIndex;
    const auto readback_generation = owner->ticket.readbackKey.Generation();
    const auto free_slots = allocator.GetFreeSlotCount();
    gpu_packed_kick_fixture::SnapshotBytes bytes{};
    std::memcpy(bytes.data(), &owner->snapshot, bytes.size());
    expect(job && catalog == registry.GetDefinitionsCatalogSnapshot().get() &&
               result_credit && result_credit->Held() && gpu_credit && gpu_credit->Held() &&
               owner->ticket.quadCount == kTopQuads && owner->ticket.fence &&
               pipeline.OwnsReadbackSlot(owner->ticket) && allocator.OwnsStagingSlot(staging) &&
               !cache.IsChunkMeshDirty(coord),
           "the actual worker packet owns distinct admission guards, exact inputs and both driver keys");
    {
      observation::Scope observe;
      CacheAccess::DrainPacked(cache, world, registry);
      const auto spent = observation::Snapshot();
      expect(probe.range_start_attempts != SIZE_MAX && probe.range_start_live == 0 &&
                 spent.attempts == probe.range_start_attempts + prefix + 1 &&
                 spent.refusals == 1 && spent.live == 0 && spent.blocks == 0,
             "one real range refusal frees all partially assembled output and stops the drain quantum");
    }
    expect(cache.GetPendingGpuAppliesCount() == 1 && !CacheAccess::HasHeldPackedDelivery(cache) &&
               &CacheAccess::PackedRangePending(cache) == owner && owner->stageTrace.job_id == job &&
               owner->sourceRevision == revision && CacheAccess::TracksSource(cache, coord, revision) &&
               owner->inputCatalog.get() == catalog && owner->resultCredit.get() == result_credit &&
               result_credit->Held() && owner->gpuCredit.get() == gpu_credit && gpu_credit->Held() &&
               credits.ResultPendingBytes() == result_charged && credits.GpuPendingBytes() == gpu_charged &&
               allocator.GetFreeSlotCount() == free_slots && allocator.OwnsStagingSlot(owner->ticket.slotKey) &&
               owner->ticket.slotKey.Index() == staging.Index() &&
               owner->ticket.slotKey.Generation() == staging.Generation() &&
               owner->ticket.pboIndex == readback_index &&
               owner->ticket.readbackKey.Generation() == readback_generation &&
               pipeline.OwnsReadbackSlot(owner->ticket) && gpu_packed_kick_fixture::Access::Ring(pipeline) == ring &&
               !owner->ticket.fence && owner->ticket.valid &&
               std::memcmp(bytes.data(), &owner->snapshot, bytes.size()) == 0,
           "the same queued owner retains both leases, credits, immutable inputs and consumed-fence state");
    gpu_packed_sync_finish_fixture::CheckFenceRetirement(expect, probe);
    const auto after_refusal = gpu_packed_kick_fixture::ReadFaces(allocator, prior_index);
    expect(cache.GetPublishCount(coord) == previous && !cache.IsChunkMeshDirty(coord) &&
               cache.GetChunkMeshRevision(coord) == revision && cache.HasLiveGpuDraw(coord) &&
               allocator.GetSlot(coord) == prior && prior->still_live_draw && prior->generation == prior_generation &&
               CacheAccess::PublishedPackedRanges(cache, coord).data() == old_ranges &&
               std::memcmp(prior_faces.data(), after_refusal.data(), sizeof(after_refusal)) == 0 &&
               glGetError() == GL_NO_ERROR,
           "allocation refusal preserves the predecessor geometry, revision and publication without requeue");

    CacheAccess::DrainPacked(cache, world, registry);
    const auto *successor = allocator.GetSlot(coord);
    expect(cache.GetPublishCount(coord) == previous + 1 && cache.GetPendingGpuAppliesCount() == 0 &&
               !CacheAccess::HasHeldPackedDelivery(cache) && !CacheAccess::TracksSource(cache, coord, revision) &&
               cache.IsPublishedMeshCurrentForInputs(coord, world) && cache.HasLiveGpuDraw(coord) &&
               successor == allocator.GetSlotByIndex(staging.Index()) && successor->still_live_draw &&
               successor->generation == staging.Generation() && !prior->allocated &&
               credits.ResultPendingBytes() == result_baseline && credits.GpuPendingBytes() == gpu_baseline &&
               probe.fences == 2 && probe.quad_waits == 1 && glGetError() == GL_NO_ERROR,
           "the next ordinary drain publishes that same staging generation once with no redispatch or recapture");
    gpu_packed_sync_finish_fixture::CheckRanges(expect, CacheAccess::PublishedPackedRanges(cache, coord));
    if (prefix + 1 == range_prefixes)
    {
      const auto fresh = allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
      const auto current = CacheAccess::CaptureOwned(cache, world, coord);
      const auto current_catalog = registry.GetDefinitionsCatalogSnapshot();
      gpu_packed_kick_fixture::CheckFullRing(expect, pipeline, current, registry, current_catalog.get(), fresh);
      expect(allocator.ReleaseStagingSlot(fresh), "all eight readback and staging leases can be reused");
    }
  }
  std::cout << "gpu_packed_async_ranges prefixes=3 faces=64 retained=1152 fixture_upper=1920"
            << " full_upper=73758 full_retained=44247"
            << " real_credit_pairs=3 old_draws_preserved=3 same_owner_publications=3 readback_reused=8\n";
}
} // namespace cutum::gpu_packed_async_range_fixture
