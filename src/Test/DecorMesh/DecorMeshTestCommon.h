#pragma once

#if !defined(CUTUM_ORDINARY_NEW_OBSERVATION_IMPL)
#define CUTUM_ORDINARY_NEW_OBSERVATION_DECL_ONLY
#endif

#include "Test/TestSupport.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "Render/Engine/FluidMediumVolume.h"
#include "World/Mesh/WorldMeshService.h"
#include "Test/SelectedLightPublicationFixture.h"
#include "Test/LightSampleAdmissionFixture.h"
#include "Test/ModernPendingSourceGateFixture.h"
#include "Test/ModernPendingSourceAdmissionFixture.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Render/Mesh/MeshGpuPacketBudget.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/NameStorageSource.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/NoSurfaceCacheEntry.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Camera/Frustum.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Lighting/RetainedSectionLightDraw.h"
#if defined(SECTION_LIGHT_BINDING_DRIVER)
#include "Render/Engine/CrossGpuBackend.h"
#include "Render/Engine/MdiVertexPoolStore.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TerrainGpuBufferReport.h"
#include "Render/GlIncludes.h"
#include "Render/Lighting/SectionLightBindingTable.h"
#include "Render/Lighting/SectionLightDrawTable.h"
#include "Test/CrossMaterialReferenceFixture.h"
#include "Test/Native/WindowsGpuMemoryFixture.h"
#include "Test/Native/WindowsGpuProcessLifetimeFixture.h"
#include <GLFW/glfw3.h>
#endif
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/MeshScheduleBudget.h"
#include "Render/Mesh/FaceMaskComputeSource.h"
#include "Render/Gl/ComputeBufferBindings.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Mesh/GpuGreedyFaceExtract.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GpuGreedyOpaqueEmit.h"
#include "Render/Mesh/GreedyMeshEmitter.h"
#include "Render/Mesh/GreedyMesher.h"
#include "Render/Mesh/IUChunkMesher.h"
#include "Render/Mesh/MeshCaptureToken.h"
#include "Render/Pipeline/GreedyDrawCategory.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/FlatLightingPipeline.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Streaming/DependencyStampBuilder.h"
#include "World/Streaming/MeshLitGate.h"
#include "Diagnostics/MemoryAccounting/CatalogPublicationRoots.h"
#include "Diagnostics/MemoryAccounting/CatalogMeshSources.h"
#include "Diagnostics/MemoryAccounting/CatalogRuntimeDomain.h"
#include "Test/CatalogQueueOwnersCommon.h"
#include "Test/OrdinaryNewObservation.h"
#if defined(SECTION_LIGHT_BINDING_DRIVER)
#include "Render/Mesh/GreedyFaceBatchBuilder.h"
#include "Test/GpuLegacyFaceStorageFixture.h"
#include "Test/GpuPackedAsyncRangeFixture.h"
#include "Test/GpuPackedMutableReadFixture.h"
#include "Test/GpuPackedHostPhaseFixture.h"
#include "Test/GpuPackedActiveWorkerFixture.h"
#include "Test/GpuPackedActiveCohortFixture.h"
#include "Test/GpuPackedStockTransientFixture.h"
#include "Test/GpuPackedKickStorageFixture.h"
#include "Test/GpuPackedSyncFinishFixture.h"
#endif
#include <nlohmann/json.hpp>
#include <chrono>
#include <thread>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <future>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>
#include <unordered_map>

#if defined(SECTION_LIGHT_BINDING_DRIVER)
#include "Test/Support/HeadlessGlContext.h"
#endif

namespace cutum
{
#if defined(SECTION_LIGHT_BINDING_DRIVER)
struct GpuMeshPipelineReadbackTestAccess
{
  static UGpuMeshPipeline::GpuApplyTicket Acquire(UGpuMeshPipeline &pipeline)
  {
    UGpuMeshPipeline::GpuApplyTicket ticket;
    pipeline.AcquireReadbackSlot(ticket);
    return ticket;
  }
  static void ResetStorage(UGpuMeshPipeline &pipeline)
  {
    pipeline.DestroyReadbackPbo();
  }
};
struct MdiVertexPoolStoreDriverTestAccess
{
  static void Rebuild(UMdiVertexPoolStore &store, GreedyGpuPassCache &cache)
  {
    store.RebuildIndirectCmdTable(cache);
  }
};
struct SectionLightDrawTableTestAccess
{
  static void FailTransfer(SectionLightDrawTable &table, bool enabled)
  {
    table.BeforeTransfer =
        enabled ? +[](void *) { glBindBuffer(GL_ARRAY_BUFFER, 0); } : nullptr;
  }
};
struct CrossGpuBackendDriverTestAccess
{
  struct Fault
  {
    unsigned fail_on{0}, calls{0};
  };
  static void Arm(UCrossGpuBackend &backend, Fault &fault)
  {
    backend.TransferContext = &fault;
    backend.BeforeTransfer = [](unsigned target, void *context)
    {
      auto &f = *static_cast<Fault *>(context);
      if (++f.calls == f.fail_on)
        glBindBuffer(target, 0); // The actual following transfer must fail.
    };
  }
  static void *Fence(const UCrossGpuBackend &backend)
  {
    return backend.StagingFence;
  }
  static void Busy(UCrossGpuBackend &backend)
  {
    backend.PollStagingFence = [](void *) -> unsigned { return GL_TIMEOUT_EXPIRED; };
  }
  static void Clear(UCrossGpuBackend &backend)
  {
    backend.PollStagingFence = nullptr;
    backend.BeforeTransfer = nullptr;
    backend.TransferContext = nullptr;
  }
};
#endif
struct MeshBuilderAdmissionTestAccess
{
  static void BlockWorker(UAsyncMeshBuilder &builder,catalog_queue_test::Gate &gate)
  {builder.Pool.Enqueue([&gate]{gate.Pause();});}
  static void LimitPool(UAsyncMeshBuilder &builder) { builder.Pool.SetMaxPendingJobCount(1); }
  // Controlled stale-delivery fault: the real completed result retains its
  // retry permission while the submission epoch changes before delivery.
  static void AdvanceDeliveryEpoch(UAsyncMeshBuilder &builder)
  { builder.Epoch.fetch_add(1,std::memory_order_acq_rel); }
  static size_t SeedEarlierDiscardedRetries(UAsyncMeshBuilder &builder, size_t count)
  {
    std::lock_guard<std::mutex> owner_lock(builder.InFlightMutex);
    std::lock_guard<std::mutex> discarded_lock(builder.DiscardedMutex);
    for (size_t i = 0; i < count; ++i)
      builder.DiscardedRetries.try_emplace(glm::ivec3(1000 + static_cast<int>(i), 0, 0), 1000 + i);
    return builder.DiscardedRetries.bucket_count();
  }
  static size_t DiscardedBucketCount(UAsyncMeshBuilder &builder)
  {
    std::lock_guard<std::mutex> lock(builder.DiscardedMutex);
    return builder.DiscardedRetries.bucket_count();
  }
};

struct ChunkMeshCaptureAdmissionTestAccess
{
  static bool HasStaleSyncView(const UChunkMeshCache &cache)
  {
    return cache.Dirty.LaneViewStale(true);
  }

  static size_t AfterBuckets(const UChunkMeshCache &cache)
  {
    return cache.RemeshAfterApply.Storage().bucket_count();
  }

  static void EnableWorker(UChunkMeshCache &cache)
  {
    cache.WorkerCaptureEnabled_ = true;
    cache.EnsureCaptureWorker();
  }

  static bool WaitForCaptureWorker(UChunkMeshCache &cache)
  {
    cache.CaptureWorker->PumpUntilIdle(std::chrono::seconds(5));
    return cache.CaptureWorker->GetInFlightCount() == 0;
  }

  static void DrainWorker(UChunkMeshCache &cache, const UBlockWorld &world,
                          const UBlockRegistry &registry)
  {
    cache.DrainCaptureWorkerCommits(world, &registry);
  }

  static uint64_t WorkerCaptureId(const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    const auto pending = cache.PendingCaptureSet_.find(coord);
    return pending == cache.PendingCaptureSet_.end() ? 0 : pending->second.capture_id;
  }

  static bool WorkerPacketExists(const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    return cache.CaptureWorker->HasCapture(coord);
  }

  static bool WorkerCaptureReady(const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    return cache.PendingCaptureReady_.count(coord) != 0;
  }

  static void RequeueSoftDefer(UChunkMeshCache &cache)
  {
    cache.RequeueSoftDeferHeld();
  }

  static void SeedPublishedLightRepair(UChunkMeshCache &cache, glm::ivec3 coord)
  {
    cache.Dirty.MarkDirtyPriority(coord);
  }

  static void SeedCaptureTransition(UChunkMeshCache &cache, glm::ivec3 pending,
                                    glm::ivec3 returned, glm::ivec3 dirty)
  {
    cache.PendingCaptureSet_.emplace(pending, UChunkMeshCache::PendingCaptureEntry{0, 3});
    cache.ReturnedMeshResults_.emplace_back().coord = returned;
    cache.Dirty.MarkDirtyPriority(dirty);
    cache.Dirty.AdvanceScheduleFrame();
  }
  static void ParkCompletedCpuBatch(UChunkMeshCache &cache)
  {
    cache.ReturnedMeshResults_ = cache.AsyncBuilder->DrainCompleted(8);
  }

  static size_t ReturnedCpuBatchSize(const UChunkMeshCache &cache)
  {
    return cache.ReturnedMeshResults_.size();
  }
  static const ChunkMeshSnapshot *ReturnedSnapshot(const UChunkMeshCache &cache, size_t index)
  {
    return cache.ReturnedMeshResults_.at(index).PendingSnapshot.get();
  }
  static const MeshBuildResult &ReturnedResultAt(const UChunkMeshCache &cache, size_t index)
  {
    return cache.ReturnedMeshResults_.at(index);
  }
  static int DrainCpuDeliveries(UChunkMeshCache &cache, const UBlockWorld &world,
                                UBlockRegistry &registry, int max_count = 2)
  {
    int completed = 0;
    return cache.DrainMeshCompletions(world, registry, max_count, completed);
  }
  static void OpenAsyncBuilder(UChunkMeshCache &cache) { cache.EnsureAsyncBuilder(); }
  using DeliveryStorage = UChunkMeshCache::MeshDeliveryStorage;
  static DeliveryStorage InspectDelivery(const UChunkMeshCache &cache)
  {
    return cache.InspectMeshDeliveryStorage();
  }

  static void RecordCaptureReceipt(UChunkMeshCache &cache, glm::ivec3 coord,
                                   uint64_t revision, bool ready)
  {
    if (ready)
      cache.PendingCaptureReady_.emplace(coord, revision);
    else
      cache.PendingCaptureSet_.emplace(coord, UChunkMeshCache::PendingCaptureEntry{revision, 3});
  }

  static bool RetainsCaptureTransition(const UChunkMeshCache &cache,
                                       glm::ivec3 pending, glm::ivec3 returned,
                                       glm::ivec3 dirty)
  {
    const auto found = cache.PendingCaptureSet_.find(pending);
    return found != cache.PendingCaptureSet_.end() && found->second.age_frames == 3 &&
           cache.ReturnedMeshResults_.size() == 1 &&
           cache.ReturnedMeshResults_.front().coord == returned &&
           cache.Dirty.GetCount() == 1 && cache.Dirty.IsFirstMesh(dirty) &&
           cache.Dirty.GetEnqueueAgeFrames(dirty) == 1;
  }

  static size_t TransitionWorkerResults(UChunkMeshCache &cache)
  {
    return cache.AsyncBuilder->WaitIdleFor(std::chrono::seconds(5))
               ? cache.AsyncBuilder->GetCompletedSize() : SIZE_MAX;
  }

  static void ParkExistingRemesh(UChunkMeshCache &cache, glm::ivec3 coord)
  {
    if (cache.DeferRemeshCoord(coord))
      cache.Dirty.Erase(coord);
  }

  static std::optional<ChunkMeshSnapshot>
  CaptureForSchedule(UChunkMeshCache &cache, const UBlockWorld &world,
                     glm::ivec3 coord, uint64_t revision)
  {
    cache.ConfigureCapturePolicy(world);
    return cache.GetCaptureStore().CaptureAndStore(world, coord, revision);
  }
  static bool AdmitCpuThenAdvanceReceiptFrame(UChunkMeshCache &cache,
      ChunkMeshSnapshot snapshot, UBlockRegistry &registry)
  {
    cache.EnsureAsyncBuilder();
    const auto coord = snapshot.coord;
    const auto revision = snapshot.sourceRevision;
    if (!cache.AsyncBuilder->Enqueue(std::move(snapshot), registry)) return false;
    cache.ActiveMeshSourceRevision[coord] = revision;
    cache.Dirty.Erase(coord);
    // Isolate the actual admission/owner handoff and next-frame marker reset;
    // receipt consumption itself uses the public cache API under test.
    cache.ScheduledThisFrame_.clear();
    return true;
  }
  static void GateOneCpuWorker(UChunkMeshCache &cache, catalog_queue_test::Gate &gate)
  {
    cache.AsyncBuilder = std::make_unique<UAsyncMeshBuilder>(1);
    cache.AsyncBuilder->SetRenderDemandStore(cache.RenderDemandStore);
    cache.EnsureAsyncBuilder();
    MeshBuilderAdmissionTestAccess::BlockWorker(*cache.AsyncBuilder, gate);
    gate.Wait();
  }
  static UAsyncMeshBuilder &ActiveWorkerBuilder(UChunkMeshCache &cache)
  {
    return *cache.AsyncBuilder;
  }
  static void PrepareActiveCohortWorkers(UChunkMeshCache &cache)
  {
    cache.AsyncBuilder = std::make_unique<UAsyncMeshBuilder>(2);
    cache.AsyncBuilder->SetRenderDemandStore(cache.RenderDemandStore);
    cache.EnsureAsyncBuilder();
  }
  static void HoldActiveWorkerStart(UAsyncMeshBuilder &builder, catalog_queue_test::Gate &gate)
  {
    MeshBuilderAdmissionTestAccess::BlockWorker(builder, gate);
    gate.Wait();
  }
  static MeshEnqueueResult ScheduleCpu(UChunkMeshCache &cache,
                                       ChunkMeshSnapshot snapshot,
                                       UBlockRegistry &registry)
  {
    const auto coord = snapshot.coord;
    const auto result = cache.TryScheduleCpuMesh(std::move(snapshot), registry, false);
    if (result == MeshEnqueueResult::Accepted)
      cache.Dirty.Erase(coord);
    return result;
  }
  static bool HasFirstMeshWatch(const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    return cache.FmDirtyGpuWatchAge_.count(coord) != 0;
  }
  static void TrackSource(UChunkMeshCache &cache, glm::ivec3 coord,
                          uint64_t revision)
  {
    cache.ActiveMeshSourceRevision[coord] = revision;
  }
  static bool TracksSource(const UChunkMeshCache &cache, glm::ivec3 coord,
                           uint64_t revision)
  {
    const auto it = cache.ActiveMeshSourceRevision.find(coord);
    return it != cache.ActiveMeshSourceRevision.end() && it->second == revision;
  }
  static void AdvanceDeliveryEpoch(UChunkMeshCache &cache)
  {
    MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(*cache.AsyncBuilder);
  }
  static bool SnapshotHasDiscardedRetry(const UChunkMeshCache &cache)
  {
    return !cache.AsyncBuilder->SnapshotDiscardedRetries().empty();
  }
  static void Apply(UChunkMeshCache &cache, const UBlockWorld &world,
                    UBlockRegistry &registry, MeshBuildResult &&result)
  {
    cache.ApplyMeshResult(world, registry, std::move(result));
  }

  static bool RetainAwaitingLight(UChunkMeshCache &cache, const UBlockWorld &world,
                                  const UBlockRegistry &registry, MeshBuildResult &result)
  {
    return cache.RetainGeometryAwaitingLight(world, registry, std::move(result));
  }
  static glm::ivec3 AwaitingLightBack(const UChunkMeshCache &cache)
  {
    return cache.GeometryAwaitingLightQueue_.back();
  }
  static glm::ivec3 AwaitingLightFront(const UChunkMeshCache &cache)
  {
    return cache.GeometryAwaitingLightQueue_.front();
  }
  static int DrainAwaitingLight(UChunkMeshCache &cache, const UBlockWorld &world,
                                UBlockRegistry &registry)
  {
    return cache.DrainGeometryAwaitingLight(world, registry, 1);
  }
  static const GreedyMeshVertex *AwaitingLightVertices(const UChunkMeshCache &cache,
                                                     glm::ivec3 coord)
  {
    const auto owner = cache.GeometryAwaitingLight_.find(coord);
    if (owner == cache.GeometryAwaitingLight_.end())
      return nullptr;
    return owner->second.result.batches.front().vertices.data();
  }
  static const GreedyMeshVertex *SynchronousMeshVertices(const UChunkMeshCache &cache,
                                                         glm::ivec3 coord)
  {
    if (cache.SynchronousMeshDelivery_ && cache.SynchronousMeshDelivery_->coord == coord)
      return cache.SynchronousMeshDelivery_->batches.front().vertices.data();
    const auto published = cache.GreedyCache.find(coord);
    if (published != cache.GreedyCache.end() && !published->second.batches.empty())
      return published->second.batches.front().vertices.data();
    return nullptr;
  }
  static const std::vector<GreedyMeshBatch> &PublishedBatchesAt(const UChunkMeshCache &cache,
                                                               glm::ivec3 coord)
  {
    return cache.GreedyCache.at(coord).batches;
  }
  static glm::ivec3 FirstGreedySection(const UChunkMeshCache &cache)
  {
    return cache.GreedyCache.begin()->first;
  }
  static void InvalidateCrossList(UChunkMeshCache &cache)
  {
    cache.CrossBatchesDirty = true;
  }
  static size_t LegacyInstanceCount(const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    const auto found = cache.Cache.find(coord);
    return found != cache.Cache.end() ? found->second.size() : 0;
  }
  static std::optional<uint64_t>
  PublishedOriginalLight(const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    const auto found = cache.GreedyCache.find(coord);
    if (found == cache.GreedyCache.end() ||
        !found->second.PublishedGeomStampsValid)
      return std::nullopt;
    return found->second.PublishedGeomStamps[0].light;
  }
  static ChunkMeshSnapshot CaptureOwned(UChunkMeshCache &cache,
                                        const UBlockWorld &world,
                                        glm::ivec3 coord)
  {
    cache.ConfigureCapturePolicy(world);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto snapshot = ChunkMeshSnapshot::Capture(
        world, coord, cache.GetChunkMeshRevision(coord), nullptr, nullptr,
        cache.GetCaptureStore().LightInputsPolicy());
    snapshot.sourceWorldEpoch = epoch;
    snapshot.sourceCaptureGeneration =
        cache.GetCaptureStore().CapturePolicyGeneration();
    return snapshot;
  }
  static bool PrepareOnly(UChunkMeshCache &cache, const UBlockWorld &world,
                          const ChunkMeshSnapshot &snapshot,
                          UBlockRegistry &registry,
                          const SectionNoSurfaceProof *no_surface = nullptr)
  {
    std::shared_ptr<SectionRenderLightBinding> prepared;
    return cache.TryPrepareRenderLight(
        snapshot.sourceWorldEpoch,
        snapshot.inputStampsValid ? &snapshot.inputStamps : nullptr,
        snapshot.GeometryRenderInputs(registry.GetDefinitionsCatalogSnapshot()),
        snapshot.lightInputs == MeshLightInputs::PhysicalField
            ? world.CaptureRenderLightSnapshot(snapshot.coord)
            : snapshot.renderLight,
        snapshot.provisionalLightPreview, prepared, no_surface);
  }
  static bool CommitEmptyPacked(UChunkMeshCache &cache,
                                const UBlockWorld &world,
                                UBlockRegistry &registry,
                                const ChunkMeshSnapshot &snapshot)
  {
    GpuMeshProcessResult result;
    result.success = true;
    return cache.CommitGpuMeshResult(
        world, registry, snapshot.coord,
        cache.GetChunkMeshRevision(snapshot.coord), std::move(result), {},
        false, snapshot.inputStamps[0].light, true, {}, false, {},
        snapshot.inputStampsValid ? &snapshot.inputStamps : nullptr,
        snapshot.GeometryRenderInputs(registry.GetDefinitionsCatalogSnapshot()),
        snapshot.renderLight, snapshot.sourceWorldEpoch, nullptr,
        &snapshot.lightHaloSignatures, snapshot.lightInputs,
        snapshot.sourceCaptureGeneration);
  }
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  static void QueuePacked(UChunkMeshCache &cache, ChunkMeshSnapshot snapshot,
                          UBlockRegistry &registry)
  {
    cache.EnsureAsyncBuilder();
    if (!cache.GpuPipeline)
    {
      cache.GpuPipeline = std::make_unique<UGpuMeshPipeline>();
      if (!cache.GpuPipeline->Init(2))
        std::abort();
    }
    cache.GpuPipelineInitAttempted = true;
    UChunkMeshCache::PendingGpuApply pending;
    pending.coord = snapshot.coord;
    pending.sourceRevision = snapshot.sourceRevision;
    pending.snapshot = std::move(snapshot);
    pending.inputCatalog = registry.GetDefinitionsCatalogSnapshot();
    pending.queuedAt = pending.phaseSince = std::chrono::steady_clock::now();
    cache.ActiveMeshSourceRevision[pending.coord] = pending.sourceRevision;
    cache.GpuExtractInFlight.insert(pending.coord);
    cache.PendingGpuApplies.push_back(std::move(pending));
    cache.TouchPendingGpuIndex();
  }
  static void DrainPacked(UChunkMeshCache &cache, UBlockWorld &world,
                          UBlockRegistry &registry)
  {
    MeshRebuildTickStats stats;
    cache.ProcessPendingGpuMeshes(world, registry, 8, 1000, stats);
  }
  static void InitPacked(UChunkMeshCache &cache, uint32_t slots = 2)
  {
    cache.EnsureAsyncBuilder();
    cache.GpuPipeline = std::make_unique<UGpuMeshPipeline>();
    if (!cache.GpuPipeline->Init(slots)) std::abort();
    cache.GpuPipelineInitAttempted = true;
  }
  static const auto &PackedRangePending(const UChunkMeshCache &cache)
  {
    return cache.PendingGpuApplies.front();
  }
  static const std::vector<GpuBlockDrawRange> &PublishedPackedRanges(
      const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    return cache.GreedyCache.at(coord).GpuBlockRanges;
  }
  static std::vector<int> HoldAllPackedSlots(UChunkMeshCache &cache)
  {
    std::vector<int> slots;
    auto &allocator = cache.GpuPipeline->GetAllocator();
    while (allocator.GetFreeSlotCount())
      slots.push_back(allocator.AllocateStagingSlot(false));
    return slots;
  }
  static void ReleaseHeldPackedSlots(UChunkMeshCache &cache,
                                      const std::vector<int> &slots)
  {
    for (const auto slot : slots)
      cache.GpuPipeline->GetAllocator().FreeSlotByIndex(slot);
  }
  static uint32_t FreePackedSlots(UChunkMeshCache &cache)
  {
    return cache.GpuPipeline->GetAllocator().GetFreeSlotCount();
  }
  static bool HasHeldPackedDelivery(const UChunkMeshCache &cache)
  {
    return cache.GpuDelivery_ && cache.GpuDelivery_->waiting;
  }
  static bool IsApplyingPackedDelivery(const UChunkMeshCache &cache)
  {
    return HasHeldPackedDelivery(cache) && cache.GpuDelivery_->applying;
  }
  static bool ApplyingDarkPackedDelivery(const UChunkMeshCache &cache, bool stale)
  {
    return IsApplyingPackedDelivery(cache) && cache.GpuDelivery_->pending.accepted_geom_stale == stale &&
           cache.GpuDelivery_->result.hasFullyDarkFace && !cache.GpuDelivery_->result.hasLitDrawableFace;
  }
  static int PriorLitAttempts(const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    const auto it = cache.PriorLitHolds.find(coord);
    return it == cache.PriorLitHolds.end() ? 0 : it->second.attempts;
  }
  static int PriorLitAgeMs(const UChunkMeshCache &cache, glm::ivec3 coord)
  {
    return cache.GetPriorLitHoldAgeMs(coord);
  }
  static void ExpireLitHold(UChunkMeshCache &cache, glm::ivec3 coord)
  {
    cache.NotePriorLitHold(coord);
    cache.PriorLitHolds.at(coord).started -= std::chrono::milliseconds(kPriorLitConvergeDeadlineMs);
  }
  static bool TestPriorLitClock()
  {
    using namespace std::chrono;
    UChunkMeshCache cache;
    const glm::ivec3 coord(-2, -3, 5);
    const auto deadline = milliseconds(kPriorLitConvergeDeadlineMs);
    cache.PriorLitHolds.try_emplace(coord);
    if (cache.GetPriorLitHoldCount() || cache.GetPriorLitHoldAgeMs(coord)) return false;
    cache.NotePriorLitHold(coord);
    const auto &hold = cache.PriorLitHolds.at(coord);
    const auto start = hold.started;
    for (int i = 0; i < 180; ++i) cache.NotePriorLitHold(coord);
    if (hold.started != start || cache.GetPriorLitHoldCount() != 1 ||
        hold.ElapsedMs(start - milliseconds(1)) != 0 ||
        hold.ElapsedMs(start + deadline - microseconds(1)) != kPriorLitConvergeDeadlineMs - 1 ||
        hold.ElapsedMs(start + deadline) != kPriorLitConvergeDeadlineMs ||
        hold.ElapsedMs(start + hours(24 * 50)) != kPriorLitConvergeDeadlineMs) return false;
    cache.RemoveChunk(coord);
    if (cache.GetPriorLitHoldCount() || !cache.PriorLitHolds.empty()) return false;
    ExpireLitHold(cache, coord);
    const glm::ivec3 other(coord.x, coord.y + 1, coord.z);
    cache.NotePriorLitHold(other);
    cache.RemoveColumn(coord, coord.y, coord.y);
    if (cache.GetPriorLitHoldCount() != 1 || cache.PriorLitHolds.count(coord) ||
        !cache.PriorLitHolds.count(other)) return false;
    cache.MarkAllDirty();
    return cache.GetPriorLitHoldCount() == 0 && cache.PriorLitHolds.empty();
  }
  static UGpuMeshPipeline::GpuApplyTicket &KickOnly(UChunkMeshCache &cache,
                                                    UBlockRegistry &registry)
  {
    auto &pending = cache.PendingGpuApplies.front();
    const int slot =
        cache.GpuPipeline->GetAllocator().AllocateStagingSlot(false);
    if (slot < 0 || !cache.GpuPipeline->KickComputePasses(
                        pending.snapshot, registry, pending.coord, slot,
                        pending.ticket, pending.inputCatalog.get()))
      std::abort();
    pending.phase = pending.ticket.awaitingCounters
                        ? UChunkMeshCache::PendingGpuApply::Phase::Dispatched
                        : UChunkMeshCache::PendingGpuApply::Phase::Kicked;
    cache.TouchPendingGpuIndex();
    return pending.ticket;
  }
  static bool AdvancePackedToKicked(UChunkMeshCache &cache, UBlockRegistry &registry)
  {
    auto &pending = cache.PendingGpuApplies.front();
    glFinish();
    const auto status = cache.GpuPipeline->TryCompleteCountersAndEmit(
        pending.ticket, registry, 0);
    if (status != UGpuMeshPipeline::GpuFinishStatus::Ready ||
        !pending.ticket.valid || pending.ticket.awaitingCounters || !pending.ticket.fence)
      return false;
    pending.phase = UChunkMeshCache::PendingGpuApply::Phase::Kicked;
    cache.TouchPendingGpuIndex();
    return true;
  }
  static bool HasCpuRecovery(UChunkMeshCache &cache, glm::ivec3 coord)
  {
    return cache.CpuMeshRecovery.count(coord) != 0;
  }
#endif
  static bool CommitPacked(UChunkMeshCache &cache, const UBlockWorld &world,
                           UBlockRegistry &registry,
                           const ChunkMeshSnapshot &snapshot)
  {
    GpuMeshProcessResult result;
    result.quadCount = 1;
    result.hasLitDrawableFace = true;
    return cache.CommitGpuMeshResult(
        world, registry, snapshot.coord,
        cache.GetChunkMeshRevision(snapshot.coord), std::move(result), {},
        false, snapshot.inputStamps[0].light, true, {}, false, {},
        &snapshot.inputStamps,
        snapshot.GeometryRenderInputs(registry.GetDefinitionsCatalogSnapshot()),
        snapshot.renderLight, snapshot.sourceWorldEpoch, nullptr, nullptr,
        snapshot.lightInputs, snapshot.sourceCaptureGeneration);
  }
  static void ReserveOneRepair(UChunkMeshCache &cache)
  {
    cache.CaptureRefreshBudgetLeft = 0;
    cache.FirstMeshCaptureReserveLeft = 0;
    cache.LightRepairCaptureReserveLeft = 1;
  }
  static void ReserveOneCapture(UChunkMeshCache &cache)
  {
    cache.FirstMeshCaptureReserveLeft = 0;
    cache.CaptureRefreshBudgetLeft = 1;
  }
  static bool Acquire(UChunkMeshCache &cache, const UBlockWorld &world,
                      UBlockRegistry &registry, glm::ivec3 coord)
  {
    const auto result = cache.TryAcquireSnapshotForSchedule(
        world, registry, coord, cache.GetChunkMeshRevision(coord));
    return result.kind == UChunkMeshCache::SnapshotAcquireKind::Ready &&
           result.snapshot.has_value();
  }
};
} // namespace cutum

namespace decor_mesh_test
{

constexpr const char *kTestName = "decor_mesh_integration_test";
constexpr cutum::BlockId kStone = 8;
constexpr cutum::BlockId kFire = 631;
constexpr cutum::BlockId kTallGrass = 568;
constexpr cutum::BlockId kCutoutLeaves = 633;
constexpr cutum::BlockId kSolidGlass = 634;
constexpr cutum::BlockId kSolidCutout = 635;
constexpr cutum::BlockId kTransparentCutout = 636;
constexpr cutum::BlockId kSolidCross = 637;
constexpr cutum::BlockId kWater = 638;
constexpr cutum::BlockId kCubeLiquid = 639;

// Only a lifetime/publication test double. The GPU driver's separate tests
// exercise actual allocation, uploads, shader reads and fences.
class TestRenderLightBinding final : public cutum::SectionRenderLightBinding
{
public:
  TestRenderLightBinding(uint64_t epoch,
                         const cutum::SectionGeometryRenderInputs &geometry,
                         const cutum::SectionRenderLightSnapshot &light)
      : SectionRenderLightBinding(epoch, geometry, light)
  {
  }
  std::array<uint32_t, 4> ShaderWords() const override { return {7, 0, 1, 0}; }
  bool IsLive() const override { return live; }
  bool SupportsLightRefresh() const override { return refreshable; }
  bool RefreshLight(uint64_t epoch,
                    const cutum::SectionRenderLightSnapshot &light) override
  {
    if (!refreshable || reject_refresh || !live || epoch != WorldEpoch() ||
        !light.MatchesGeometry(GeometryInputs()))
      return false;
    SetCompatibleLight(light);
    if (on_refresh)
      on_refresh();
    return live;
  }
  bool live{true};
  bool refreshable{false};
  bool reject_refresh{false};
  std::function<void()> on_refresh;
};


void Expect(bool condition, const char *message);

#if defined(SECTION_LIGHT_BINDING_DRIVER)
class CertifiedBindingReadback
{
public:
  explicit CertifiedBindingReadback(int columns = 1)
  {
    Expect(Program.CreateFromStrings(
               "#version 330 core\n"
               "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
               "gl_Position=vec4(p*2.0-1.0,0,1);}",
               std::string("#version 330 core\n") +
                   cutum::SectionLightBindingTable::ShaderInterface() +
                   "uniform uvec4 handle; uniform ivec3 origin;"
                   "uniform int columnOffset;"
                   "layout(location=0) out uint value;"
                   "void main(){ivec2 p=ivec2(gl_FragCoord.xy)-ivec2(columnOffset,0);"
                   "uint packedLight; bool ok=sectionLightFetch(handle,origin+"
                   "ivec3(p.x-2,p.y%20-2,p.y/20-2),packedLight);"
                   "value=ok?packedLight:256u;}"),
           "certified binding readback program links");
    glGenVertexArrays(1, &Vao);
    glGenTextures(1, &Texture);
    glBindTexture(GL_TEXTURE_2D, Texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, columns * Width, Height, 0,
                 GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
    glGenFramebuffers(1, &Framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, Framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           Texture, 0);
    Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
           "certified binding readback framebuffer complete");
  }

  ~CertifiedBindingReadback()
  {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    Program.Unuse();
    glBindVertexArray(0);
    glDeleteFramebuffers(1, &Framebuffer);
    glDeleteTextures(1, &Texture);
    glDeleteVertexArrays(1, &Vao);
    Expect(glGetError() == GL_NO_ERROR, "certified GPU field readback has no GL errors");
  }

  void Submit(cutum::SectionRenderLightBindings &store,
              const std::array<uint32_t, 4> &words, glm::ivec3 origin,
              int column = 0)
  {
    Expect(store.Bind(7, 8), "certified field/table resources bind");
    const auto incarnation = store.ShaderIncarnation();
    glBindFramebuffer(GL_FRAMEBUFFER, Framebuffer);
    glBindVertexArray(Vao);
    Program.Use();
    Program.SetInt("uSectionLightAtlas", 7);
    Program.SetInt("uSectionLightBindings", 8);
    Program.SetInt("columnOffset", column * Width);
    Program.SetIVec3("origin", origin);
    glUniform2uiv(Program.GetUniformLocation("uSectionLightTableIncarnation"),
                 1, incarnation.data());
    glUniform4uiv(Program.GetUniformLocation("handle"), 1, words.data());
    glViewport(column * Width, 0, Width, Height);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }

  std::array<uint32_t, cutum::SectionLightVolume::CellCount> Read(int column = 0) const
  {
    std::array<uint32_t, cutum::SectionLightVolume::CellCount> pixels{};
    glBindFramebuffer(GL_FRAMEBUFFER, Framebuffer);
    glReadPixels(column * Width, 0, Width, Height, GL_RED_INTEGER,
                 GL_UNSIGNED_INT, pixels.data());
    return pixels;
  }

private:
  static constexpr int Width = cutum::SectionLightVolume::Width;
  static constexpr int Height = Width * Width;
  cutum::UShaderProgram Program;
  GLuint Vao{}, Texture{}, Framebuffer{};
};
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void ProbeWorkingProgram(cutum::UShaderProgram &program,
                         const std::string &uniform,
                         const char *check = "working shader predecessor still draws its expected uniform color");
void ProbeCertifiedBinding(
    cutum::SectionRenderLightBindings &store,
    const std::shared_ptr<cutum::SectionRenderLightBinding> &binding);
#endif

std::shared_ptr<cutum::UBlockDefinitionStorage> MakeDefinitions();
size_t CountCrossInstances(const std::vector<cutum::CrossInstanceBatch> &batches);
size_t CountGreedyVerticesForBlock(const cutum::UChunkMeshCache &cache,
                                   const std::vector<cutum::GreedyBatchRef> &refs,
                                   cutum::BlockId block_id);
const cutum::GreedyMeshBatch *
FindGreedyBatchForBlock(const cutum::UChunkMeshCache &cache,
                        const std::vector<cutum::GreedyBatchRef> &refs,
                        cutum::BlockId block_id);
void RebuildAndCull(cutum::UChunkMeshCache &cache, cutum::UBlockWorld &world,
                    cutum::UBlockRegistry &registry, const glm::vec3 &camera_pos);
cutum::RenderSettings MakeFrustumMeshSettings();
void RefuseMeshNoticeAllocation(size_t &refusals);

#if defined(SECTION_LIGHT_BINDING_DRIVER)
class DeferredTestMesher final : public cutum::IUChunkMesher
{
public:
  const char *BackendName() const override { return "deferred-test"; }
  std::vector<cutum::GreedyQuad>
  BuildChunkMesh(const cutum::UBlockWorld &world, glm::ivec3 coord,
                 cutum::UBlockRegistry &registry,
                 const cutum::BlockDefinitionCatalog *catalog) override
  {
    return cutum::UGreedyMesher::BuildChunkMesh(world, coord, registry,
                                                catalog);
  }
  std::vector<cutum::GreedyQuad>
  BuildChunkMesh(const cutum::ChunkMeshSnapshot &snapshot,
                 cutum::UBlockRegistry &registry,
                 const cutum::BlockDefinitionCatalog *catalog) override
  {
    return cutum::UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog);
  }
  bool CanDeferGpuExtract(const cutum::ChunkMeshSnapshot &,
                          cutum::UBlockRegistry &,
                          const cutum::BlockDefinitionCatalog *) const override
  {
    ++eligibility_calls;
    return true;
  }
  mutable int eligibility_calls{0};
};
#endif

class CountingPhysicalMesher final : public cutum::IUChunkMesher
{
public:
  bool deferred{false};
  bool extract_batches{false};
  std::atomic<unsigned> builds{0};
  const char *BackendName() const override { return "counting-physical-cpu"; }
  bool CanDeferGpuExtract(const cutum::ChunkMeshSnapshot &,
                          cutum::UBlockRegistry &,
                          const cutum::BlockDefinitionCatalog *) const override
  {
    return deferred;
  }
  std::vector<cutum::GreedyQuad>
  BuildChunkMesh(const cutum::UBlockWorld &world, glm::ivec3 coord,
                 cutum::UBlockRegistry &registry,
                 const cutum::BlockDefinitionCatalog *catalog) override
  {
    Count(coord);
    return cutum::UGreedyMesher::BuildChunkMesh(world, coord, registry,
                                                catalog);
  }
  std::vector<cutum::GreedyQuad>
  BuildChunkMesh(const cutum::ChunkMeshSnapshot &snapshot,
                 cutum::UBlockRegistry &registry,
                 const cutum::BlockDefinitionCatalog *catalog) override
  {
    Count(snapshot.coord);
    return cutum::UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog);
  }
  unsigned BuildsFor(glm::ivec3 coord) const
  {
    const std::lock_guard<std::mutex> lock(CountsMutex);
    const auto it = BuildsByCoord.find(coord);
    return it == BuildsByCoord.end() ? 0 : it->second;
  }
  bool TryExtractOpaqueToBatches(
      const cutum::ChunkMeshSnapshot &snapshot, cutum::UBlockRegistry &registry,
      glm::ivec3 coord, std::vector<cutum::GreedyMeshBatch> &batches, bool,
      bool, const cutum::BlockDefinitionCatalog *catalog) override
  {
    if (!extract_batches)
      return false;
    batches.clear();
    std::unordered_map<cutum::BlockId, cutum::GreedyMeshBatch> by_id;
    for (const auto &quad : BuildChunkMesh(snapshot, registry, catalog))
    {
      auto &batch = by_id[quad.Id];
      batch.blockId = quad.Id;
      cutum::AppendGreedyQuad(quad, coord, batch.vertices, batch.indices);
    }
    for (auto &entry : by_id)
      batches.push_back(std::move(entry.second));
    return true;
  }

private:
  void Count(glm::ivec3 coord)
  {
    ++builds;
    const std::lock_guard<std::mutex> lock(CountsMutex);
    ++BuildsByCoord[coord];
  }
  mutable std::mutex CountsMutex;
  std::unordered_map<glm::ivec3, unsigned, cutum::IVec3Hash> BuildsByCoord;
};

class GatedPhysicalMesher final : public cutum::IUChunkMesher
{
public:
  std::function<void()> after_build;
  std::atomic<unsigned> builds{0};
  std::atomic<bool> captured_physical{false};
  std::atomic<bool> timed_out{false};
  GatedPhysicalMesher()
      : entered_future(entered.get_future()),
        resume_future(resume.get_future().share())
  {
  }
  const char *BackendName() const override { return "gated-physical-cpu"; }
  bool WaitEntered()
  {
    return entered_future.wait_for(std::chrono::seconds(5)) ==
           std::future_status::ready;
  }
  void Release()
  {
    if (!released)
    {
      released = true;
      resume.set_value();
    }
  }
  std::vector<cutum::GreedyQuad>
  BuildChunkMesh(const cutum::UBlockWorld &world, glm::ivec3 coord,
                 cutum::UBlockRegistry &registry,
                 const cutum::BlockDefinitionCatalog *catalog) override
  {
    ++builds;
    return cutum::UGreedyMesher::BuildChunkMesh(world, coord, registry,
                                                catalog);
  }
  std::vector<cutum::GreedyQuad>
  BuildChunkMesh(const cutum::ChunkMeshSnapshot &snapshot,
                 cutum::UBlockRegistry &registry,
                 const cutum::BlockDefinitionCatalog *catalog) override
  {
    const bool first = builds.fetch_add(1) == 0;
    auto quads =
        cutum::UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog);
    if (first)
    {
      captured_physical =
          snapshot.lightInputs == cutum::MeshLightInputs::PhysicalField &&
          !snapshot.certifiedPaddedLight && !snapshot.renderLight &&
          !snapshot.provisionalLightPreview &&
          std::none_of(snapshot.inputStamps.begin(), snapshot.inputStamps.end(),
                       [](const auto &stamp) { return stamp.readsLight; });
      entered.set_value();
      timed_out = resume_future.wait_for(std::chrono::seconds(5)) !=
                  std::future_status::ready;
    }
    if (after_build)
      after_build();
    return quads;
  }

private:
  std::promise<void> entered;
  std::future<void> entered_future;
  std::promise<void> resume;
  std::shared_future<void> resume_future;
  bool released{false};
};

enum class WorkerCaptureProbe { Admission, Delivery, Eviction, Stale };
enum class CaptureAdmissionPath { Store, Prefetch, Schedule };
enum class PublishedLightRetirement
{
  None,
  CancelAll,
  OutsideLease,
  RemoveBinding,
  FlatSettings,
  FromRefreshCallback,
};

enum class PublishedLightNotification
{
  None,
  Recover,
  Evict,
  Supersede,
};

struct PublishedLightRefusalProbe
{
  size_t cutoff;
  bool after_refresh;
  bool baseline{false};
  bool evict{false};
  bool admission{false};
  PublishedLightRetirement retirement{PublishedLightRetirement::None};
  PublishedLightNotification notification{PublishedLightNotification::None};
};
enum class MeshPublicationProbe { None, Baseline, Recovery, Eviction };
enum class SoftDeferResultProbe { None, Retry, Evict, Capacity };
enum class CpuMeshHandoff { Settings, CancelAll, CancelOutside, ApplySettings, ApplyCancel, LeaseBeforeDelivery };
#if defined(SECTION_LIGHT_BINDING_DRIVER)
enum class PackedRejectionPath { First, StaleDark, StaleDarkWithDirty, ExpiredLit, LiveLit };
#endif
#if defined(SECTION_LIGHT_BINDING_DRIVER)
enum class PackedSettingsPhase { Queued, Dispatched, Kicked, Held, AwaitingLight, Applying };
#endif

// --- DecorFluidMeshTests ---
void TestCrossGrassVisibleWithFrustum(cutum::UBlockWorld &world,
                                      cutum::UBlockRegistry &registry);
void TestCrossUnrelatedDemand(cutum::UBlockRegistry &registry);
void TestCampfireStoneMesh(cutum::UBlockWorld &world,
                           cutum::UBlockRegistry &registry);
void TestGreedyAlphaCutoutIsMaterialScoped(cutum::UBlockWorld &world,
                                           cutum::UBlockRegistry &registry);
void TestNoSurfaceGeometryProof(cutum::UBlockRegistry &registry,
                                const cutum::UBlockDefinitionStorage *definitions);
void TestSecondPlaneGeometryParity(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage *definitions);
void TestMaterialVisibilityParity(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions,
                                  bool gpu, bool gles = false);
void TestCooperativeFluidCache(cutum::UBlockRegistry &registry,
                               const cutum::UBlockDefinitionStorage &definitions);
void TestEarlyCpuFluidSurfaceBudget(cutum::UBlockRegistry &registry,
                                    const cutum::UBlockDefinitionStorage &definitions);
void TestFluidMediumVolume(cutum::UBlockRegistry &registry,
                           const cutum::UBlockDefinitionStorage &definitions);
void TestFluidMapMutationDelivery(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
void TestEmptyPhysicalFluidPublication(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions);
void TestNoSurfaceRepairStability(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
void TestWorldDemandIsolation();
void TestGpuQueueAge();
#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestFluidSilhouetteCoverage(const std::string &directory);
void TestFluidPageCheck(const std::string &directory);
#endif

// --- MeshCaptureAdmissionTests ---
void TestDenseAirMeshCapture(cutum::UBlockRegistry &registry);
void TestPhysicalCaptureOwnership(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
void TestMeshResultCaptureOwnership(cutum::UBlockRegistry &registry,
                                    const cutum::UBlockDefinitionStorage *definitions);
void TestPhysicalGeometryCapture(cutum::UBlockRegistry &registry,
                                 const cutum::UBlockDefinitionStorage *definitions,
                                 bool use_gpu = false);
void TestNoDrawPhysicalResourceAdmission(cutum::UBlockRegistry &registry,
                                         const cutum::UBlockDefinitionStorage *definitions);
void TestCachedPreviewAfterProofOnlyCompletion(cutum::UBlockRegistry &registry,
                                               const cutum::UBlockDefinitionStorage *definitions);
void TestUnknownGeometryDefersPhysicalBuild(cutum::UBlockRegistry &registry,
                                            const cutum::UBlockDefinitionStorage *definitions);
void TestCaptureAndCpuCompletionOwners(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions);
void TestSelectiveMeshLeaseWorkerLifecycle(cutum::UBlockRegistry &registry,
                                           const cutum::UBlockDefinitionStorage *definitions);
void TestCpuMeshBeforeResultCredit(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage *definitions);
size_t TestMeshWorkerAllocationRefusal(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions,
                                       bool replace, size_t refuse_after,
                                       bool baseline_only = false);
size_t TestCacheWorkerAllocationRefusal(cutum::UBlockRegistry &registry,
                                        const cutum::UBlockDefinitionStorage *definitions,
                                        size_t refuse_after);
bool TestCaptureStoreDemandLifetime(cutum::UBlockRegistry &registry,
                                    const cutum::UBlockDefinitionStorage *definitions);
size_t TestWorkerCaptureHandoff(cutum::UBlockRegistry &registry,
                                const cutum::UBlockDefinitionStorage *definitions,
                                WorkerCaptureProbe probe, size_t refuse_after);
size_t TestCaptureAllocationRefusal(cutum::UBlockRegistry &registry,
                                    const cutum::UBlockDefinitionStorage *definitions,
                                    CaptureAdmissionPath path, size_t refuse_after,
                                    bool baseline_only = false);
void TestSaturatedCaptureCommit(bool baseline = false);
void TestNeighborBoundaryGeometryInputs(cutum::UBlockRegistry &registry,
                                        const cutum::UBlockDefinitionStorage *definitions);

// --- MeshDirtyHandoffTests ---
void TestOverflowRetryWithNoDirtyAdmission(cutum::UBlockRegistry &registry);
void TestEnterFirstMeshProgress(cutum::UBlockRegistry &registry);
int TestMeshDispatchBound(cutum::UBlockRegistry &registry);
int TestGhostPruneBound();
std::size_t TestMeshDirtyHandoff(cutum::UBlockRegistry &registry, bool emerge,
                                 std::size_t refusal,
                                 std::size_t handoff_requests = SIZE_MAX);
std::size_t TestStaleMeshDirtyHandoff(cutum::UBlockRegistry &registry,
                                      const cutum::UBlockDefinitionStorage *definitions,
                                      bool emerge, std::size_t refusal,
                                      std::size_t handoff_requests = SIZE_MAX);
void TestDirtyLaneAllocationRefusal();
void TestOccludedMeshDependencyRepair(cutum::UBlockRegistry &registry);
void TestPublicationRefreshesDrawRefs(cutum::UBlockRegistry &registry);
void TestScreenRayFirstPublication(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage *definitions,
                                   int initial_lane = 0);
std::size_t TestMeshWorkerOverflow(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage *definitions,
                                   std::size_t refuse_after, bool bounded, bool verify);
void TestCacheMeshRemovalLifetime(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions,
                                  bool cancel_for_unload = false);
void TestCacheMeshCancellationLifetime(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions);
bool TestSameFrameDirtyCoalescing(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
bool TestDeferredRemeshRetirement(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
bool TestDeferredRemeshCapacity(cutum::UBlockRegistry &registry,
                                const cutum::UBlockDefinitionStorage *definitions,
                                bool publish_all = false);
bool TestRetryReceiptAndRealRaa(cutum::UBlockRegistry &registry,
                                const cutum::UBlockDefinitionStorage *definitions);
bool TestMeshAdmissionOwnerLifetime(cutum::UBlockRegistry &registry,
                                    const cutum::UBlockDefinitionStorage *definitions);
bool TestCacheMeshAdmissionDebt(cutum::UBlockRegistry &registry,
                                const cutum::UBlockDefinitionStorage *definitions);
void TestOutsideRadiusCpuMeshLifetime(cutum::UBlockRegistry &registry,
                                      const cutum::UBlockDefinitionStorage *definitions);
void TestCancelledMeshRetryReceipts(cutum::UBlockRegistry &registry,
                                    const cutum::UBlockDefinitionStorage *definitions);
void TestMeshCancellationStorage(cutum::UBlockRegistry &registry,
                                 const cutum::UBlockDefinitionStorage *definitions);
void TestForgottenMeshJobLifetime(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
void TestMeshCompletedDrainStorage(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage *definitions);
void TestMeshDrainRetryTableGrowth(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage *definitions);
void TestMeshSameKeySupersession(cutum::UBlockRegistry &registry,
                                 const cutum::UBlockDefinitionStorage *definitions);

// --- PublishedLightRefusalTests ---
void TestCertifiedGeometrySurvivesInflightLight(cutum::UBlockRegistry &registry,
                                                const cutum::UBlockDefinitionStorage *definitions,
                                                bool use_gpu_bindings = false);
size_t TestPublishedLightRefreshLifecycle(cutum::UBlockRegistry &registry,
                                          const cutum::UBlockDefinitionStorage *definitions,
                                          std::optional<PublishedLightRefusalProbe> probe = std::nullopt);
void TestPublishedLightRefreshFairness(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions,
                                       bool refuse_refresh_alloc = false);
void TestGeometryWaitsForPhysicalLight(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions,
                                       bool use_gpu_bindings = false,
                                       bool preview_fade = false,
                                       bool release_during_relight = false,
                                       bool clear_before_relight = false,
                                       bool refuse_ready_field_alloc = false);
void TestGeometryLightAdmissionRefusal(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions);
size_t TestOrphanFirstMeshRepair(cutum::UBlockRegistry &registry,
                                 const cutum::UBlockDefinitionStorage *definitions,
                                 size_t refuse_after, bool baseline_only = false,
                                 bool fail_repair_enqueue = false);
size_t TestSoftDeferHoldAdmission(size_t prefix, bool original = false);
void TestSoftDeferHoldTick(cutum::UBlockRegistry &registry,
                           const cutum::UBlockDefinitionStorage *definitions,
                           bool refuse_eviction_retry);
void TestSoftDeferHoldCapacity();
void TestSoftDeferReturnedResult(cutum::UBlockWorld &world,
                                 cutum::UBlockRegistry &registry,
                                 cutum::UChunkMeshCache &cache,
                                 glm::ivec3 coord, SoftDeferResultProbe probe);
size_t TestEnterRejectedCpuMeshRepair(cutum::UBlockRegistry &registry,
                                      const cutum::UBlockDefinitionStorage *definitions,
                                      size_t refuse_after, bool baseline_only = false,
                                      bool with_follow_up = false,
                                      bool fail_repair_enqueue = false,
                                      SoftDeferResultProbe soft_defer_probe = SoftDeferResultProbe::None);
size_t TestPublishedMeshRepairRefusal(cutum::UBlockRegistry &registry,
                                      const cutum::UBlockDefinitionStorage *definitions,
                                      size_t refuse_after, bool baseline_only = false);
void TestReturnedMeshAdmissionRefusal(cutum::UBlockRegistry &registry,
                                      const cutum::UBlockDefinitionStorage *definitions,
                                      MeshPublicationProbe probe = MeshPublicationProbe::None,
                                      bool include_boundary_repair = false);

// --- MeshSyncRefusalTests ---
size_t TestCpuMeshLifecycleHandoff(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage *definitions,
                                   CpuMeshHandoff mode, size_t refuse_after,
                                   bool baseline_only = false,
                                   bool evict_during_cancel = false);
void TestSynchronousMeshDeliveryRefusal(cutum::UBlockRegistry &registry,
                                        const cutum::UBlockDefinitionStorage *definitions);
void TestSynchronousDirtyMeshProgress(cutum::UBlockRegistry &registry,
                                      const cutum::UBlockDefinitionStorage *definitions);
void TestSynchronousMeshBuildRefusal(cutum::UBlockRegistry &registry,
                                     const cutum::UBlockDefinitionStorage *definitions,
                                     std::optional<size_t> single_cutoff = std::nullopt);
void TestColdSynchronousMeshAdmissionRefusal(cutum::UBlockRegistry &registry,
                                             const cutum::UBlockDefinitionStorage *definitions);
void TestSynchronousBakedAndLegacyRefusal(cutum::UBlockRegistry &registry,
                                          bool baseline);
void TestColdBakedAndLegacyAdmissionRefusal(cutum::UBlockRegistry &registry);
size_t TestCapturePolicyTransitionRefusal(cutum::UBlockRegistry &registry,
                                          bool toward_physical,
                                          size_t refuse_after,
                                          bool baseline_only = false,
                                          bool with_worker = false);
void TestSynchronousBakedFollowUpRefusal(cutum::UBlockRegistry &registry);
void TestGeometryLightQueueCapacity(cutum::UBlockRegistry &registry,
                                    const cutum::UBlockDefinitionStorage *definitions);

// --- GpuPackedDriverTests ---
#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestGpuBatchStorage(const cutum::ChunkMeshSnapshot &snapshot,
                         cutum::UBlockRegistry &registry,
                         const cutum::BlockDefinitionCatalog *catalog);
void TestDenseGpuBatchReadback(cutum::UBlockRegistry &registry,
                               const cutum::UBlockDefinitionStorage *definitions);
void TestGpuBatchDeliveryRetry(cutum::UBlockRegistry &registry,
                               const cutum::UBlockDefinitionStorage *definitions);
void TestGpuCacheFallbackDelivery(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
void TestDenseCutoutFallback(cutum::GpuGreedyEmitState &state,
                             cutum::UBlockRegistry &registry,
                             const cutum::UBlockDefinitionStorage *definitions);
void TestGpuPendingByteAdmission(cutum::UBlockRegistry &registry,
                                 const cutum::UBlockDefinitionStorage *definitions,
                                 bool exact = false);
void TestGpuEnqueueQuotaLifetime(cutum::UBlockRegistry &registry,
                                 const cutum::UBlockDefinitionStorage *definitions,
                                 std::string_view repair_probe = {});
void TestGpuPendingCancellationLifetime(cutum::UBlockRegistry &registry,
                                        const cutum::UBlockDefinitionStorage *definitions);
void TestPackedLightArtifactOwnership(cutum::UBlockRegistry &registry,
                                      const cutum::UBlockDefinitionStorage *definitions);
void TestPackedSectionReplacement(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
void TestOldGpuNewGpuOwner(cutum::UBlockRegistry &registry,
                           const cutum::UBlockDefinitionStorage *definitions);
void TestOldGpuNewCpuOwner(cutum::UBlockRegistry &registry,
                           const cutum::UBlockDefinitionStorage *definitions,
                           bool refuse_successor = false);
void TestGpuStagingSlotOwnership();
void TestGpuReadbackOwnership();
void TestGpuTicketStorageReplacement(cutum::UBlockRegistry &registry,
                                     const cutum::UBlockDefinitionStorage *definitions);
void TestGpuCapturePolicyTransitions(cutum::UBlockRegistry &registry,
                                     const cutum::UBlockDefinitionStorage *definitions);
size_t TestPackedPublicationRejection(cutum::UBlockRegistry &registry,
                                      const cutum::UBlockDefinitionStorage *definitions,
                                      PackedRejectionPath path, size_t refuse_after,
                                      bool baseline_only = false,
                                      bool fail_repair_enqueue = false);
void TestPackedDeliveryAllocationRefusal(cutum::UBlockRegistry &registry,
                                         const cutum::UBlockDefinitionStorage *definitions,
                                         bool packed_boundary = false,
                                         MeshPublicationProbe probe = MeshPublicationProbe::None,
                                         bool include_boundary_repair = false);
size_t TestPackedSettingsHandoff(cutum::UBlockRegistry &registry,
                                 const cutum::UBlockDefinitionStorage *definitions,
                                 PackedSettingsPhase phase, size_t refuse_after,
                                 bool baseline_only = false,
                                 bool evict_during_cancel = false);
void TestPackedGeometryWaitsForPhysicalLight(cutum::UBlockRegistry &registry,
                                             const cutum::UBlockDefinitionStorage *definitions);
void TestTerrainGpuBuffers(const char *path);
#endif

// --- SectionLightBindingDriverTests ---
void TestFirstComputedLightPublication(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions,
                                       bool use_gpu_bindings = false);
void TestCrossLightArtifactTransport(cutum::UBlockRegistry &registry,
                                     const cutum::UBlockDefinitionStorage *definitions,
                                     unsigned handle_program = 0,
                                     bool gles = false);
#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestShaderProgramFailureAtomicity(bool gles);
void TestProductionGreedyPrograms(bool gles, bool packed);
void InitCrossHandleProbe(cutum::UShaderProgram &probe, bool gles);
void TestCrossPassFailureAtomicity(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage *definitions,
                                   GLuint handle_program);
void TestMdiLightDrawTable();
void TestSurfacePhysicalField(cutum::UBlockRegistry &registry,
                              const cutum::UBlockDefinitionStorage *definitions,
                              bool gles, bool packed, bool distant = false,
                              bool mdi = false);
void TestCrossCanonicalDark(cutum::UBlockRegistry &registry,
                            const cutum::UBlockDefinitionStorage *definitions,
                            bool gles);
void TestEvictedLightBindingReuse(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions);
void TestOrderedFieldBindings(cutum::UBlockRegistry &registry,
                              const cutum::UBlockDefinitionStorage *definitions);
#endif

// --- CatalogMeshOwnersTests ---
void TestCatalogPublicationRoots(const char *report_path, bool gpu);
void RunCatalogMeshQueueOwners(const char *path);
void RunRunningMeshCatalogJoin(const char *path);
void RunRunningMeshRenderLightCatalog(const char *path);

} // namespace decor_mesh_test
