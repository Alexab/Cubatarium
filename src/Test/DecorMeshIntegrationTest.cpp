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
#include "WorldGen/Core/CatalogPublicationRoots.h"
#include "WorldGen/Core/CatalogMeshSources.h"
#include "WorldGen/Core/CatalogRuntimeDomain.h"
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

namespace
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

// The GPU fixtures take a plain function pointer.
static void Expect(bool condition, const char *message)
{
  cutum::test::FatalExpectations{kTestName}(condition, message);
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
static void ProbeWorkingProgram(cutum::UShaderProgram &program,
                                const std::string &uniform,
                                const char *check = "working shader predecessor still draws its expected uniform color")
{
  GLuint vao = 0, texture = 0, fbo = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         texture, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "shader replacement probe framebuffer is complete");
  glViewport(0, 0, 1, 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  program.Use();
  program.SetFloat(uniform, .75f);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  std::array<uint8_t, 4> pixel{};
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
  Expect(pixel[0] >= 190 && pixel[0] <= 193 && pixel[1] == 0 && pixel[2] == 0 &&
             pixel[3] == 255, check);
  program.Unuse();
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &texture);
  glDeleteVertexArrays(1, &vao);
  Expect(glGetError() == GL_NO_ERROR,
         "shader replacement probe has no GL errors");
}

static void TestShaderProgramFailureAtomicity(bool gles)
{
  using namespace cutum;
  const std::string version =
      gles ? "#version 300 es\nprecision highp float;precision highp int;\n"
           : "#version 330 core\n";
  const auto vertex =
      version +
      "out vec3 linkedValue;void main(){"
      "linkedValue=vec3(1,0,0);vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.-1.,0,1);}";
  const auto fragment =
      version + "in vec3 linkedValue;uniform float uValue;"
                "out vec4 color;void main(){color=vec4(linkedValue*uValue,1);}";
  const auto bad_vertex = version + "void main(){ invalid_shader_tokens; }";
  const auto bad_fragment = version + "void main(){ invalid_fragment_tokens; }";
  // Some desktop drivers accept a vec3 -> vec4 varying. A shared active
  // uniform with incompatible types must fail at link time on GL and GLES.
  const auto link_vertex = version + "uniform float linkConflict;"
                                     "void main(){gl_Position=vec4(linkConflict,0.,0.,1.);}";
  const auto bad_link = version + "uniform vec4 linkConflict;out vec4 color;"
                                  "void main(){color=linkConflict;}";
  UShaderProgram program;
  Expect(!program.CreateFromStrings(bad_vertex, fragment) &&
             !program.IsValid() && program.GetProgramID() == 0,
         "failed first shader compilation exposes no program");
  Expect(!program.CreateFromStrings(link_vertex, bad_link) && !program.IsValid(),
         "failed first shader link exposes no program");
  Expect(program.CreateFromStrings(vertex, fragment) && program.IsValid(),
         "shader program recovers after failed initial candidates");
  const auto previous = program.GetProgramID();
  const auto location = program.GetUniformLocation("uValue");
  Expect(location >= 0, "working program caches its active uniform");
  ProbeWorkingProgram(program, "uValue");
  const auto preserved = [&]()
  {
    GLint linked = 0;
    glGetProgramiv(previous, GL_LINK_STATUS, &linked);
    Expect(program.GetProgramID() == previous && program.IsValid() && linked &&
               program.GetUniformLocation("uValue") == location,
           "failed shader replacement retains linked predecessor and uniform "
           "cache");
    ProbeWorkingProgram(program, "uValue");
  };
  Expect(!program.CreateFromStrings(bad_vertex, fragment),
         "malformed vertex candidate is rejected");
  preserved();
  Expect(!program.CreateFromStrings(vertex, bad_fragment),
         "malformed fragment candidate is rejected");
  preserved();
  Expect(!program.CreateFromStrings(link_vertex, bad_link),
         "unlinked shader candidate is rejected");
  preserved();
  Expect(!program.CreateFromFiles("__missing_shader_vertex__",
                                  "__missing_shader_fragment__"),
         "missing shader sources cannot replace a working program");
  preserved();
  std::string replacement = fragment;
  replacement.replace(replacement.find("uValue"), 6, "uReplacement");
  replacement.replace(replacement.find("uValue"), 6, "uReplacement");
  Expect(program.CreateFromStrings(vertex, replacement) &&
             program.GetProgramID() != previous && !glIsProgram(previous) &&
             program.GetUniformLocation("uValue") == -1 &&
             program.GetUniformLocation("uReplacement") >= 0,
         "successful shader replacement retires predecessor and clears uniform "
         "cache");
  ProbeWorkingProgram(program, "uReplacement");
  UShaderManager manager;
  const auto cached = manager.CreateShaderFromStrings("kept", vertex, fragment);
  Expect(cached && !manager.CreateShaderFromStrings("kept", link_vertex, bad_link) &&
             manager.GetShader("kept") == cached && cached->IsValid(),
         "manager keeps prior named program after rejected replacement");
  ProbeWorkingProgram(*cached, "uValue");
  Expect(glGetError() == GL_NO_ERROR,
         "shader failure cases leave no GL errors");
}

static void TestFluidSilhouetteCoverage(const std::string &directory)
{
  std::ifstream file(directory + "fshader_greedy.glsl");
  const std::string source{std::istreambuf_iterator<char>(file), {}};
  const auto begin = source.find("uniform highp usampler3D uFluidMediumPages;");
  const auto end = source.find("float computeUnderwaterFogFactor(");
  Expect(begin < end && end != std::string::npos, "desktop fluid trace source present");
  const std::string version = "#version 330 core\n";
  const auto vertex = version +
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.-1.,0,1);}";
  // The centre ray just clips the top corner of the step at (7.5, 8.5).
  // Its negative X subsample reaches the lower floor through clear water.
  const auto fragment = version + source.substr(begin, end - begin) + R"(
    uniform float uValue;
    uniform int expected;
    // Keep the disabled path dynamic as in the main shader. NVIDIA folds a
    // literal -1 into the unreachable surface lookup and rejects the program.
    uniform int disabledAxis;
    out vec4 color;
    bool visible(float x, int axis) {
        float wet, dry, full;
        uint kind, visits, signature;
        bool starts, pending;
        return traceFluidPixel(vec3(9.625,10.625,8), vec3(x,7.5,8),
            vec3(0.02,0,0), vec3(0,0,0.02), axis, wet, dry, full, kind, starts,
            visits, signature, pending) && wet > 0.0 && !pending;
    }
    bool roofPrefix() {
        float wet, dry, full;
        uint kind, visits, signature;
        bool starts, pending;
        bool complete = traceFluidPixel(vec3(9,15,8), vec3(9,16.5,8),
            vec3(0), vec3(0), 1, wet, dry, full, kind, starts, visits, signature, pending);
        return !complete && !pending && starts && kind == 1u &&
            abs(wet - 0.375) < 0.0001 && abs(dry - 0.125) < 0.0001 &&
            abs(full - 1.5) < 0.0001;
    }
    void main() {
        bool ok = !visible(6.5001, disabledAxis) && !visible(6.52, 1)
                  && visible(6.5001, 1) == (expected == 1);
        if (uFluidMediumSections.y > 1)
            ok = ok && (roofPrefix() == (expected == 1));
        color = vec4(ok ? uValue : 0.0, 0, 0, 1);
    })";
  cutum::UShaderProgram program;
  Expect(program.CreateFromStrings(vertex, fragment), "fluid silhouette probe links");
  GLuint textures[2]{};
  glGenTextures(2, textures);
  const auto upload = [&](int slot, int side, const uint16_t *data) {
    glActiveTexture(GL_TEXTURE1 + slot);
    glBindTexture(GL_TEXTURE_3D, textures[slot]);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R16UI, side, side, side, 0,
                 GL_RED_INTEGER, GL_UNSIGNED_SHORT, data);
  };
  const uint16_t tag = 1;
  upload(0, 1, &tag);
  program.Use();
  program.SetInt("uFluidMediumPageTags", 1);
  program.SetInt("uFluidMediumPages", 2);
  program.SetInt("disabledAxis", -1);
  glUniform3i(program.GetUniformLocation("uFluidMediumSections"), 1, 1, 1);
  glUniform1ui(program.GetUniformLocation("uFluidMediumTag"), tag);
  for (int mode = 0; mode < 4; ++mode)
  {
    std::array<uint16_t, 4096> cells{};
    for (int z = 0; z < 16; ++z)
      for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
        {
          const bool floor = y == 7 && mode != 3;
          const bool step = y == 8 && (x >= 8 || mode == 0);
          cells[x + 16 * (y + 16 * z)] = floor ? 2 : step ? (mode == 2 ? 0 : 2) : 384;
        }
    upload(1, 16, cells.data());
    program.Use();
    program.SetInt("expected", mode == 1);
    ProbeWorkingProgram(program, "uValue", "fluid silhouette, full wall, unknown and absent floor");
    // Same view after an X/Z slide. Only the wrapped physical slot
    // contains water and the wall. A logical lookup would read unknown.
    std::array<uint16_t, 8> tags{};
    tags[0] = tag;
    upload(0, 2, tags.data());
    std::vector<uint16_t> ring(32 * 32 * 32);
    for (int z = 0; z < 16; ++z)
      for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
          ring[x + 16 + 32 * (y + 32 * (z + 16))] = cells[x + 16 * (y + 16 * z)];
    // Under a missing ceiling page the source surface is 1/8 below
    // the boundary. Only water contributes a verified wet segment.
    const std::array<uint16_t, 4> cap{2, 0x170, 0, 1};
    ring[25 + 32 * (15 + 32 * 24)] = cap[mode];
    upload(1, 32, ring.data());
    program.Use();
    glUniform3i(program.GetUniformLocation("uFluidMediumSections"), 2, 2, 2);
    glUniform3i(program.GetUniformLocation("uFluidMediumCellOffset"), 16, 0, 16);
    ProbeWorkingProgram(program, "uValue", "fluid silhouette and solid endpoint use the same ring slot");
    program.Use();
    glUniform3i(program.GetUniformLocation("uFluidMediumSections"), 1, 1, 1);
    glUniform3i(program.GetUniformLocation("uFluidMediumCellOffset"), 0, 0, 0);
    program.Unuse();
    upload(0, 1, &tag);
  }
  glDeleteTextures(2, textures);
}

// The page check in front of the cell walk may only drop rays the walk finds
// dry. Random rays through a partly flooded volume are walked in full and
// compared with the answer of the check, once with the page descriptions and
// once without them, where every ray has to be walked.
static void TestFluidPageCheck(const std::string &directory)
{
  using namespace cutum;
  std::ifstream file(directory + "fshader_greedy.glsl");
  const std::string source{std::istreambuf_iterator<char>(file), {}};
  const auto begin = source.find("uniform highp usampler3D uFluidMediumPages;");
  const auto end = source.find("float computeUnderwaterFogFactor(");
  const std::string version = "#version 330 core\n";
  const auto vertex = version +
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.-1.,0,1);}";
  const auto fragment = version + source.substr(begin, end - begin) + R"(
    uniform sampler2D uStart;
    uniform sampler2D uEnd;
    layout(location = 0) out uvec4 result;
    layout(location = 1) out uvec4 sums;
    void main() {
        ivec2 p = ivec2(gl_FragCoord.xy);
        vec3 a = texelFetch(uStart, p, 0).xyz, b = texelFetch(uEnd, p, 0).xyz;
        float wet, dry, full; uint kind, visits, signature;
        bool starts, pending, blocked; ivec3 blocker;
        bool complete = traceFluidMedium(a, b, wet, dry, full, kind, starts,
                                         visits, signature, pending, blocked, blocker);
        bool matters = rayMayMeetFluid(a, b);
        result = uvec4(floatBitsToUint(wet), kind,
                       uint(complete) | uint(starts) << 1 | uint(pending) << 2 |
                       uint(blocked) << 3 | uint(matters) << 4, visits);
        // A second ray a quarter pixel aside, as the silhouette retry sends
        // it. Where the crossing test drops it, the walk has to fail.
        vec3 c = b + (fract(b * 7.31) - 0.5) * 0.12;
        float wet2, dry2, full2; uint kind2, visits2, signature2;
        bool starts2, pending2, blocked2; ivec3 blocker2;
        bool complete2 = traceFluidMedium(a, c, wet2, dry2, full2, kind2, starts2,
                                          visits2, signature2, pending2, blocked2, blocker2);
        bool pruned = blocked && crossesFluidCell(a, c, blocker);
        sums = uvec4(floatBitsToUint(dry), floatBitsToUint(full), uint(pruned), uint(complete2));
    })";
  UShaderProgram program;
  Expect(program.CreateFromStrings(vertex, fragment), "fluid page check probe links");

  constexpr int kPages = 5, kSide = kPages * CHUNK_SIZE, kRays = 128;
  std::mt19937 random(20261222);
  const auto chance = [&](double p) { return std::bernoulli_distribution(p)(random); };
  std::vector<uint16_t> cells(static_cast<size_t>(kSide) * kSide * kSide, kMediumDry);
  std::vector<uint32_t> flagged(kPages * kPages * kPages), plain(flagged.size());
  constexpr uint32_t kTag = 7;
  for (int pz = 0; pz < kPages; ++pz)
    for (int py = 0; py < kPages; ++py)
      for (int px = 0; px < kPages; ++px)
      {
        std::vector<uint16_t> page(CHUNK_VOLUME, kMediumDry);
        const int content = std::uniform_int_distribution<int>(0, 9)(random);
        for (int i = 0; i < CHUNK_VOLUME; ++i)
        {
          const int y = i / CHUNK_SIZE % CHUNK_SIZE;
          if (content == 7 && y < 6)
            page[i] = static_cast<uint16_t>(0x100 | (y == 5 ? 112 : 128));
          else if (content == 8 && chance(0.02))
            page[i] = kMediumBlocked;
          else if (content == 9 && y < 9)
            page[i] = chance(0.01) ? kMediumUnknown : uint16_t(0x180);
        }
        for (int i = 0; i < CHUNK_VOLUME; ++i)
          cells[(px * CHUNK_SIZE + i % CHUNK_SIZE) +
                kSide * ((py * CHUNK_SIZE + i / CHUNK_SIZE % CHUNK_SIZE) +
                         kSide * (pz * CHUNK_SIZE + i / (CHUNK_SIZE * CHUNK_SIZE)))] = page[i];
        const size_t index = px + kPages * (py + kPages * pz);
        const bool missing = chance(0.04);
        plain[index] = missing ? 0u : kTag;
        flagged[index] = missing ? 0u : kTag | MediumPageFlags(page.data(), page.size());
      }

  std::vector<glm::vec4> starts(kRays * kRays), ends(kRays * kRays);
  std::uniform_real_distribution<float> anywhere(-0.4f, kSide - 0.6f);
  std::uniform_int_distribution<int> whole(0, kSide - 1), kind(0, 7);
  for (size_t i = 0; i < starts.size(); ++i)
  {
    glm::vec3 a(anywhere(random), anywhere(random), anywhere(random));
    glm::vec3 b(anywhere(random), anywhere(random), anywhere(random));
    const int k = kind(random);
    if (k == 0) // both ends on cell faces: ties on every axis
      a = glm::vec3(whole(random), whole(random), whole(random)) + 0.5f,
      b = glm::vec3(whole(random), whole(random), whole(random)) + 0.5f;
    if (k == 1) // the usual target: a point on a block face
      b[i % 3] = static_cast<float>(whole(random)) + 0.5f;
    if (k == 2) // axis parallel
      b[(i + 1) % 3] = a[(i + 1) % 3], b[(i + 2) % 3] = a[(i + 2) % 3];
    if (k == 3) // exact diagonal through edges and corners
    {
      a = glm::vec3(whole(random), whole(random), whole(random));
      const int reach = std::min({whole(random), kSide - 1 - int(a.x), kSide - 1 - int(a.y),
                                  kSide - 1 - int(a.z)});
      b = a + glm::vec3(static_cast<float>(reach));
    }
    starts[i] = glm::vec4(a, 0.f);
    ends[i] = glm::vec4(b, 0.f);
  }

  GLuint textures[4]{}, targets[2]{}, framebuffer{}, vao{};
  glGenTextures(4, textures);
  glGenTextures(2, targets);
  glGenFramebuffers(1, &framebuffer);
  glGenVertexArrays(1, &vao);
  const auto nearest = [](GLenum target)
  {
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  };
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_3D, textures[0]);
  nearest(GL_TEXTURE_3D);
  glTexImage3D(GL_TEXTURE_3D, 0, GL_R16UI, kSide, kSide, kSide, 0, GL_RED_INTEGER,
               GL_UNSIGNED_SHORT, cells.data());
  for (int n = 0; n < 2; ++n)
  {
    glActiveTexture(GL_TEXTURE3 + n);
    glBindTexture(GL_TEXTURE_2D, textures[2 + n]);
    nearest(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kRays, kRays, 0, GL_RGBA, GL_FLOAT,
                 (n ? ends : starts).data());
  }
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  for (int n = 0; n < 2; ++n)
  {
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, targets[n]);
    nearest(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, kRays, kRays, 0, GL_RGBA_INTEGER,
                 GL_UNSIGNED_INT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + n, GL_TEXTURE_2D,
                           targets[n], 0);
  }
  const GLenum buffers[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
  glDrawBuffers(2, buffers);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "fluid page check target complete");
  using Pixels = std::vector<glm::uvec4>;
  const auto trace = [&](const std::vector<uint32_t> &tags, Pixels &result, Pixels &sums)
  {
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_3D, textures[1]);
    nearest(GL_TEXTURE_3D);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R32UI, kPages, kPages, kPages, 0, GL_RED_INTEGER,
                 GL_UNSIGNED_INT, tags.data());
    program.Use();
    program.SetInt("uFluidMediumPages", 1);
    program.SetInt("uFluidMediumPageTags", 2);
    program.SetInt("uStart", 3);
    program.SetInt("uEnd", 4);
    glUniform3i(program.GetUniformLocation("uFluidMediumSections"), kPages, kPages, kPages);
    glUniform1ui(program.GetUniformLocation("uFluidMediumTag"), kTag);
    glBindVertexArray(vao);
    glViewport(0, 0, kRays, kRays);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    result.resize(kRays * kRays);
    sums.resize(kRays * kRays);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0, 0, kRays, kRays, GL_RGBA_INTEGER, GL_UNSIGNED_INT, result.data());
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    glReadPixels(0, 0, kRays, kRays, GL_RGBA_INTEGER, GL_UNSIGNED_INT, sums.data());
  };
  Pixels bare, bareSums, described, describedSums;
  trace(plain, bare, bareSums);
  trace(flagged, described, describedSums);
  const auto real = [](uint32_t bits)
  {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  };
  size_t wet = 0, complete = 0, dropped = 0, missed = 0, undescribed = 0, differ = 0;
  size_t pruned = 0, lost = 0;
  for (size_t i = 0; i < bare.size(); ++i)
  {
    const bool effect = (bare[i].z & 1u) && real(bare[i].x) > 0.f;
    const bool drop = !(described[i].z & 16u);
    wet += effect;
    complete += bare[i].z & 1u;
    dropped += drop;
    missed += effect && drop;
    undescribed += !(bare[i].z & 16u);
    pruned += bareSums[i].z;
    lost += bareSums[i].z && bareSums[i].w;
    differ += bare[i].x != described[i].x || bare[i].y != described[i].y ||
              (bare[i].z & 15u) != (described[i].z & 15u) || bareSums[i] != describedSums[i];
  }
  std::cout << "fluid_page_check rays=" << bare.size() << " complete=" << complete
            << " wet=" << wet << " dropped=" << dropped << " missed=" << missed
            << " differ=" << differ << " pruned=" << pruned << " lost=" << lost << std::endl;
  Expect(lost == 0 && pruned > 300, "a dropped silhouette retry could not have completed");
  Expect(missed == 0, "the page check never drops a ray with a wet part");
  Expect(undescribed == 0, "pages without a description are always walked");
  Expect(differ == 0, "page descriptions do not change the walk");
  Expect(wet > 500 && complete > 2000 && dropped > 1000,
         "the rays cover water and walks that can be dropped");
  program.Unuse();
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteVertexArrays(1, &vao);
  glDeleteTextures(4, textures);
  glDeleteTextures(2, targets);
  glActiveTexture(GL_TEXTURE0);
  Expect(glGetError() == GL_NO_ERROR, "fluid page check probe leaves no GL errors");
}

static void TestProductionGreedyPrograms(bool gles, bool packed)
{
  const std::string root = std::string(CUBATARIUM_SOURCE_DIR) + "/shaders/";
  const std::string directory = root + (gles ? "gles/" : "");
  if (!gles)
  {
    TestFluidSilhouetteCoverage(directory);
    TestFluidPageCheck(directory);
  }
  for (const std::string file :
       {"vshader_greedy.glsl", "vshader_cross_instanced.glsl"})
  {
    cutum::UShaderProgram program;
    Expect(program.CreateFromFiles(directory + file,
                                   directory + "fshader_greedy.glsl"),
           "production greedy/Cross vertex and fragment shader pair links");
    GLint linked = 0;
    glGetProgramiv(program.GetProgramID(), GL_LINK_STATUS, &linked);
    Expect(linked == GL_TRUE,
           "production program reports actual GL link success");
    float alpha = 0;
    glGetUniformfv(program.GetProgramID(),
                   program.GetUniformLocation("uFluidAlpha"), &alpha);
    Expect(alpha == 1.f,
           "production greedy/Cross default alpha is explicitly opaque");
    const auto previous = program.GetProgramID();
    program.Use();
    Expect(
        program.CreateFromFiles(directory + file,
                                directory + "fshader_greedy.glsl"),
        "file shader defaults initialize before replacing an active program");
    GLint active = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &active);
    Expect(static_cast<GLuint>(active) == previous,
           "candidate file defaults restore prior active GL program");
    program.Use();
    Expect(!glIsProgram(previous),
           "using file successor releases deleted active predecessor");
    program.Unuse();
  }
  if (packed)
  {
    cutum::UShaderProgram program;
    Expect(program.CreateFromFiles(root + "vshader_packed_greedy.glsl",
                                   root + "fshader_greedy.glsl"),
           "production desktop packed shader pair links");
  }
  for (const bool skinned : {false, true})
  {
    cutum::UShaderProgram program;
    Expect(program.CreateFromFiles(
               directory +
                   (skinned ? "vshader_creature_skinned.glsl" : "vshader.glsl"),
               directory + (skinned ? "fshader_creature_skinned.glsl"
                                    : "fshader_creature.glsl")),
           "production rigid/skinned creature shader pair links");
    std::array<float, 4> tint{};
    glGetUniformfv(program.GetProgramID(), program.GetUniformLocation("uTint"),
                   tint.data());
    Expect(tint == std::array<float, 4>({1, 1, 1, 1}),
           "production creature default tint is white on desktop and GLES");
    const std::pair<const char *, float> defaults[] = {
        {"uCreatureLitEnabled", 0.f}, {"uEnvMinAmbient", .12f},
        {"uEnvDayFactor", 1.f},       {"uEnvNightFactor", 0.f},
        {"uEnvSkyLightScale", 1.f},   {"uCreatureFogFactor", 0.f},
        {"uFogEnabled", 0.f}};
    for (const auto &entry : defaults)
    {
      float value = -1;
      const auto location = program.GetUniformLocation(entry.first);
      Expect(location >= 0, "creature default uniform remains active");
      glGetUniformfv(program.GetProgramID(), location, &value);
      Expect(
          std::abs(value - entry.second) < .001f,
          "production creature file defaults preserve lighting and fog policy");
    }
    std::array<float, 2> light{};
    glGetUniformfv(program.GetProgramID(),
                   program.GetUniformLocation("uCreatureLight"), light.data());
    Expect(light == std::array<float, 2>({1, 0}),
           "creature default light is direct sky only");
  }
  Expect(glGetError() == GL_NO_ERROR,
         "production shader loading has no GL errors");
}
#endif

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

static void ProbeCertifiedBinding(
    cutum::SectionRenderLightBindings &store,
    const std::shared_ptr<cutum::SectionRenderLightBinding> &binding)
{
  CertifiedBindingReadback readback;
  const auto words = store.PrepareDraw(binding);
  Expect(words.has_value(), "physical source prepares a resident or ordered draw");
  readback.Submit(store, *words, binding->GeometryInputs().coord * cutum::CHUNK_SIZE);
  const auto pixels = readback.Read();
  const auto &expected = binding->LightSnapshot().Volume()->cells;
  for (size_t n = 0; n < pixels.size(); ++n)
    Expect(
        pixels[n] == expected[n],
        "published GPU binding reads every certified physical sky/block cell");
}
#endif

static std::shared_ptr<cutum::UBlockDefinitionStorage> MakeDefinitions()
{
  auto definitions = std::make_shared<cutum::UBlockDefinitionStorage>();

  cutum::BlockDefinition stone;
  stone.Name = "stone";
  stone.Physics = cutum::BlockPhysicsProfile::Solid();

  cutum::BlockDefinition fire;
  fire.Name = "fire";
  fire.Physics = cutum::BlockPhysicsProfile::FromPreset("fire");
  fire.Render.Transparent = true;
  fire.Lighting.Emission = 14;

  cutum::BlockDefinition tall_grass;
  tall_grass.Name = "tall_grass";
  tall_grass.Physics = cutum::BlockPhysicsProfile::Solid();
  tall_grass.Physics.Movement.Occupancy = 0.0f;
  tall_grass.Render.Style = cutum::BlockRenderStyle::Cross;
  tall_grass.Render.Transparent = true;

  cutum::BlockDefinition cutout_leaves;
  cutout_leaves.Name = "cutout_leaves";
  cutout_leaves.Physics = cutum::BlockPhysicsProfile::Solid();
  cutout_leaves.Physics.Movement.Occupancy = 0.0f;
  cutout_leaves.Render.Style = cutum::BlockRenderStyle::Cutout;

  cutum::BlockDefinition solid_glass;
  solid_glass.Name = "solid_glass";
  solid_glass.Physics = cutum::BlockPhysicsProfile::Solid();
  solid_glass.Render.Transparent = true;

  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> by_id;
  by_id[kStone] = stone;
  by_id[kFire] = fire;
  by_id[kTallGrass] = tall_grass;
  by_id[kCutoutLeaves] = cutout_leaves;
  by_id[kSolidGlass] = solid_glass;

  std::unordered_map<std::string, cutum::BlockId> name_to_id;
  name_to_id["stone"] = kStone;
  name_to_id["fire"] = kFire;
  name_to_id["tall_grass"] = kTallGrass;
  name_to_id["cutout_leaves"] = kCutoutLeaves;
  name_to_id["solid_glass"] = kSolidGlass;

  auto solid_cutout = stone;
  solid_cutout.Name = "solid_cutout";
  solid_cutout.Render.Style = cutum::BlockRenderStyle::Cutout;
  by_id[kSolidCutout] = solid_cutout;
  auto transparent_cutout = solid_cutout;
  transparent_cutout.Name = "transparent_cutout";
  transparent_cutout.Render.Transparent = true;
  by_id[kTransparentCutout] = transparent_cutout;
  auto solid_cross = stone;
  solid_cross.Name = "solid_cross";
  solid_cross.Render.Style = cutum::BlockRenderStyle::Cross;
  by_id[kSolidCross] = solid_cross;
  auto water = stone;
  water.Name = "water";
  water.Physics = cutum::BlockPhysicsProfile::FromPreset("water");
  water.Render.Style = cutum::BlockRenderStyle::Fluid;
  water.Render.Transparent = true;
  by_id[kWater] = water;
  auto cube_liquid = water;
  cube_liquid.Name = "cube_liquid";
  cube_liquid.Render.Style = cutum::BlockRenderStyle::UCube;
  cube_liquid.Physics.Movement.Occupancy = 1.0f;
  by_id[kCubeLiquid] = cube_liquid;
  for (auto id :
       {kSolidCutout, kTransparentCutout, kSolidCross, kWater, kCubeLiquid})
    name_to_id[by_id[id].Name] = id;
  definitions->ReplaceAll(std::move(by_id), std::move(name_to_id));
  return definitions;
}

static size_t
CountCrossInstances(const std::vector<cutum::CrossInstanceBatch> &batches)
{
  size_t count = 0;
  for (const cutum::CrossInstanceBatch &batch : batches)
  {
    count += batch.instances.size();
  }
  return count;
}

static size_t
CountGreedyVerticesForBlock(const cutum::UChunkMeshCache &cache,
                            const std::vector<cutum::GreedyBatchRef> &refs,
                            cutum::BlockId block_id)
{
  size_t count = 0;
  for (const cutum::GreedyBatchRef &ref : refs)
  {
    const cutum::GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref);
    if (!batch)
    {
      continue;
    }
    if (batch->blockId == block_id)
    {
      count += batch->vertices.size();
    }
  }
  return count;
}

static const cutum::GreedyMeshBatch *
FindGreedyBatchForBlock(const cutum::UChunkMeshCache &cache,
                        const std::vector<cutum::GreedyBatchRef> &refs,
                        cutum::BlockId block_id)
{
  for (const cutum::GreedyBatchRef &ref : refs)
  {
    const cutum::GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref);
    if (batch && batch->blockId == block_id)
    {
      return batch;
    }
  }
  return nullptr;
}

static void RebuildAndCull(cutum::UChunkMeshCache &cache,
                           cutum::UBlockWorld &world,
                           cutum::UBlockRegistry &registry,
                           const glm::vec3 &camera_pos)
{
  cache.MarkAllDirtyFromWorld(world, true);
  const auto resident_count = cache.GetDirtyCount();
  Expect(resident_count > 0, "fixture must enqueue resident chunks");
  const glm::ivec3 absent_chunk(100, 100, 100);
  Expect(!world.GetChunkManager().HasChunk(absent_chunk),
         "ghost fixture must be absent");
  cache.MarkDirty(absent_chunk);
  const auto stats =
      cache.RebuildDirtyChunksWithStats(world, registry, 10000, 10000);
  Expect(cache.GetLastMeshDirtyPruneN() == 1, "prune only the absent chunk");
  Expect(static_cast<size_t>(stats.SyncRebuilt) == resident_count,
         "resident dirty chunks must survive pruning and rebuild");
  Expect(cache.GetGreedyCacheSize() > 0,
         "sync rebuild must publish resident chunks");
  cache.RebuildAll(world, registry);
  const glm::mat4 view =
      glm::lookAt(camera_pos, camera_pos + glm::vec3(0.0f, 0.0f, -1.0f),
                  glm::vec3(0.0f, 1.0f, 0.0f));
  const glm::mat4 proj =
      glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.1f, 512.0f);
  const glm::mat4 vp = proj * view;
  cache.UpdateVisibleInstances(cutum::Frustum::FromViewProjection(vp), vp,
                               camera_pos);
}

static cutum::RenderSettings MakeFrustumMeshSettings()
{
  cutum::RenderSettings settings;
  settings.GreedyMeshing = true;
  settings.FaceQuads = true;
  settings.AsyncMeshing = false;
  settings.FrustumCulling = true;
  return settings;
}

static void TestCrossGrassVisibleWithFrustum(cutum::UBlockWorld &world,
                                             cutum::UBlockRegistry &registry)
{
  for (int x = 0; x < 4; ++x)
  {
    for (int z = 0; z < 4; ++z)
    {
      world.SetBlock(glm::ivec3(x, 10, z), kStone);
      world.SetBlock(glm::ivec3(x, 11, z), kTallGrass);
    }
  }

  cutum::UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.SetRenderDistanceChunks(4);

  const glm::vec3 camera_pos(2.0f, 12.5f, 6.0f);
  RebuildAndCull(cache, world, registry, camera_pos);

  const std::vector<cutum::CrossInstanceBatch> &cross_batches =
      cache.GetCrossBatches();
  if (cross_batches.empty())
  {
    std::cerr << "decor diagnostics: greedy_cache="
              << cache.GetGreedyCacheSize()
              << " vertices=" << cache.GetGreedyVertexCount()
              << " dirty=" << cache.GetDirtyCount() << '\n';
  }
  Expect(!cross_batches.empty(), "cross batches should not be empty");
  Expect(CountCrossInstances(cross_batches) >= 4,
         "cross grass instances should be present with frustum culling");
}

static void TestCrossUnrelatedDemand(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  for (const bool retain_grass : {false, true})
  {
    UBlockWorld world;
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.Lighting = LightingMode::Flat;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    for (int x : {0, 2})
    {
      world.SetBlock({x * CHUNK_SIZE + 4, 3, 4}, kStone);
      if (retain_grass)
        world.SetBlock({x * CHUNK_SIZE + 4, 4, 4}, kTallGrass);
      cache.RebuildChunkImmediate(world, registry, {x, 0, 0});
    }
    const auto visible = [&]()
    {
      cache.UpdateVisibleInstances(Frustum{}, glm::mat4(1), glm::vec3(0));
      return CountCrossInstances(cache.GetCrossBatches());
    };
    Expect(cache.GetGreedyCacheSize() == 2 && visible() == (retain_grass ? 2 : 0),
           "publish two separated sections before advancing demand");

    // Choose the unrelated section by actual iteration order on this STL.
    // Only the other section publishes a new plant before the next flatten.
    const auto stale = ChunkMeshCaptureAdmissionTestAccess::FirstGreedySection(cache);
    const glm::ivec3 peer(2 - stale.x, 0, 0);
    world.SetBlock({peer.x * CHUNK_SIZE + 7, 4, 4}, kTallGrass);
    cache.MarkDirty(peer);
    cache.RebuildChunkImmediate(world, registry, peer);
    Expect(ChunkMeshCaptureAdmissionTestAccess::FirstGreedySection(cache) == stale,
           "replacing an existing peer preserves the first section");
    const auto *chunk = world.GetChunkManager().GetChunk(stale);
    cache.GetRenderDemandStore().NoteDemand(
        stale, cache.GetChunkMeshRevision(stale) + 1, chunk->GetLightFieldRevision(),
        0, 1.0, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation());
    Expect(visible() == (retain_grass ? 3 : 1),
           retain_grass ? "pending replacement keeps its prior grass alongside the new peer plant"
                        : "pending stone-only section cannot suppress grass in another section");
    if (retain_grass && kChunkDemandShadow())
    {
      // Inject an actual publication mismatch, then repair it without
      // moving the camera or installing a new mesh.
      auto &demand = cache.GetRenderDemandStore();
      const auto installed = cache.GetMeshPublishRevs(stale);
      demand.NotePublishedRevs(stale, installed.geom_rev + 1, installed.light_rev);
      ChunkMeshCaptureAdmissionTestAccess::InvalidateCrossList(cache);
      Expect(visible() == 2, "bad publication must reject only its own plants");
      const auto key = cache.GetCullRevision();
      demand.NotePublishedRevs(stale, installed.geom_rev, installed.light_rev);
      Expect(visible() == 3 && cache.GetCullRevision() != key,
             "recovered contributor must invalidate the partial GPU selection");
    }
  }
}

static void TestCampfireStoneMesh(cutum::UBlockWorld &world,
                                  cutum::UBlockRegistry &registry)
{
  const glm::ivec3 anchor(20, 11, 20);
  world.SetBlock(anchor + glm::ivec3(-1, 0, 0), kStone);
  world.SetBlock(anchor + glm::ivec3(0, 0, -1), kStone);
  world.SetBlock(anchor + glm::ivec3(0, 0, 1), kStone);
  world.SetBlock(anchor + glm::ivec3(1, 0, 0), kStone);
  world.SetBlock(anchor + glm::ivec3(0, 1, 0), kFire);

  cutum::UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.SetRenderDistanceChunks(4);

  const glm::vec3 camera_pos(glm::vec3(anchor) + glm::vec3(0.5f, 2.5f, 4.0f));
  RebuildAndCull(cache, world, registry, camera_pos);

  const auto &refs = cache.GetGreedyOpaqueCutoutRefs();
  Expect(CountGreedyVerticesForBlock(cache, refs, kStone) > 0,
         "campfire stone ring should produce opaque greedy vertices");
}

static void
TestGreedyAlphaCutoutIsMaterialScoped(cutum::UBlockWorld &world,
                                      cutum::UBlockRegistry &registry)
{
  using cutum::ShouldUseGreedyAlphaCutout;
  Expect(!ShouldUseGreedyAlphaCutout(false, true, false),
         "opaque alpha discard must stay disabled for ordinary materials");
  Expect(ShouldUseGreedyAlphaCutout(false, false, true),
         "opaque alpha discard must follow the cutout material flag");
  Expect(ShouldUseGreedyAlphaCutout(true, true, false),
         "transparent passes must retain their pass-wide alpha policy");
  Expect(!ShouldUseGreedyAlphaCutout(true, false, true),
         "transparent passes must not inherit opaque material cutout state");

  const glm::ivec3 stone_pos(32, 10, 32);
  const glm::ivec3 leaves_pos(32, 11, 32);
  world.SetBlock(stone_pos, kStone);
  world.SetBlock(leaves_pos, kCutoutLeaves);

  cutum::UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.SetRenderDistanceChunks(4);
  RebuildAndCull(cache, world, registry, glm::vec3(32.5f, 13.5f, 36.0f));

  const auto &opaque_refs = cache.GetGreedyOpaqueCutoutRefs();
  const auto *stone_batch = FindGreedyBatchForBlock(cache, opaque_refs, kStone);
  const auto *leaves_batch =
      FindGreedyBatchForBlock(cache, opaque_refs, kCutoutLeaves);
  Expect(stone_batch != nullptr && !stone_batch->AlphaCutout,
         "ordinary stone batches must not request alpha discard");
  Expect(leaves_batch != nullptr && leaves_batch->AlphaCutout,
         "cutout leaves batches must preserve their alpha discard flag");
}

static void
TestOverflowRetryWithNoDirtyAdmission(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetBlock({1, 2, 3}, kStone);
  UChunk &chunk = *world.GetChunkManager().GetChunk({0, 0, 0});
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        chunk.SetLightLocal({x, y, z}, 15, 0);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  cache.SetRenderSettings(settings);
  cache.RebuildAll(world, registry);
  const auto old_vertices = cache.GetGreedyVertexCount();
  Expect(old_vertices > 0, "retry fixture must have a visible predecessor");
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  world.SetBlock({6, 2, 3}, kStone);
  cache.MarkDirty({0, 0, 0});
  UPipelineAdmission::Get().SetResultCap(0);
  const auto scheduled =
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1);
  Expect(scheduled.Scheduled == 1, "schedule the remesh that will overflow");
  Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "overflow worker finishes");
  Expect(cache.GetMeshCompletedSize() == 0,
         "result budget rejection must exercise overflow");
  MeshWorkAdmission admission;
  admission.dirty_admit_budget = 0;
  cache.SetMeshWorkAdmission(admission);
  // Recovery of existing demand is not admission of a new edit. No new event
  // will arrive to repair a lit predecessor if overflow is silently forgotten.
  cache.RebuildDirtyChunksWithStats(world, registry, 0, 0);
  Expect(cache.GetDirtyCount() > 0 || cache.HasPendingAsyncMeshWork(),
         "overflow retry survives zero dirty admission with a visible "
         "predecessor");
  Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "retry worker finishes");
  UPipelineAdmission::Get().SetResultCap(128 * 1024 * 1024);
  for (int tick = 0; tick < 12; ++tick)
  {
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 8);
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "retry converges");
  }
  Expect(cache.GetGreedyVertexCount() > old_vertices,
         "replacement eventually publishes");
  Expect(!cache.HasPendingDirty(), "retry leaves no orphan demand");
}

// A returning world can have a long queue of outer slices waiting on
// neighbors. A lower slice in the presentation ring still needs its first
// mesh, even when it misses the forward and rear reservations.
static void TestEnterFirstMeshProgress(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Full));
  const glm::ivec3 target(4, -4, 3);
  world.SetBlock(target * CHUNK_SIZE + glm::ivec3(8), kStone);
  world.SetKnownOpenSkyAbsentQuery([target](glm::ivec3 key) {
    return std::abs(key.x - target.x) + std::abs(key.y - target.y) +
               std::abs(key.z - target.z) == 1;
  });
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.Lighting = LightingMode::Full;
  cache.SetPrepareRenderLightFn([](uint64_t, const SectionGeometryRenderInputs &,
                                   const SectionRenderLightSnapshot &)
      -> std::shared_ptr<SectionRenderLightBinding> { return nullptr; });
  cache.SetRenderSettings(settings);
  cache.DrainPendingGpuMeshes(world, registry, 0, 0);
  cache.SetRenderDistanceChunks(4);
  cache.SetMeshRebuildFocus({0, 4, 0}, 5, 1);
  cache.SetMeshVerticalPriority(4, false);
  cache.SetMeshForwardBias(1.0f, {1, 0});
  cache.SetEnterGpuQuiesceDrain(true);
  cache.SetMeshSnapshotBudgetMs(1000);
  cache.SetMeshEmergeTotalBudgetMs(1000);
  MeshWorkAdmission admission;
  admission.enforce_schedule_lanes = true;
  admission.max_schedule = 16;
  admission.first_mesh_schedule = 16;
  admission.remesh_schedule = 1;
  cache.SetMeshWorkAdmission(admission);
  cache.MarkDirtyPriority(target);
  for (int z = -5; z <= 5; ++z)
    for (int x = -5; x <= 5; ++x)
      if (std::max(std::abs(x), std::abs(z)) == 5)
        for (int y = -2; y <= 5; ++y)
        {
          const glm::ivec3 key(x, y, z);
          world.SetBlock(key * CHUNK_SIZE + glm::ivec3(8), kStone);
          if (key == glm::ivec3(-5, 0, 0))
            cache.MarkDirty(key);
          else
            cache.MarkDirtyPriority(key);
        }
  Expect(cache.GetLiveDirtyFirstMeshCount() > UChunkDirtySet::OrderingVisits,
         "entry fixture has a large first-mesh queue");
  Expect(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField,
         "entry fixture has a large physical first-mesh queue");
  const auto witness = ChunkMeshSnapshot::Capture(world, target, 1, nullptr, nullptr,
                                                  MeshLightInputs::PhysicalField);
  Expect(witness.boundaryOverlay.missingNeighborFaces == 0,
         "entry target has all geometry inputs");
  for (int tick = 0; tick < 32; ++tick)
  {
    auto stats = cache.RebuildDirtyChunksWithStats(world, registry, 8, 16, false, 0);
    if (cache.WasScheduledThisFrame(target))
    {
      Expect(stats.Scheduled == 1, "unresolved outer faces remain deferred");
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "entry worker completed");
      return;
    }
  }
  int32_t index = -1, size = 0;
  auto kind = cache.GetDirtyQueueTrace(target, index, size);
  std::cerr << "entry lane=" << int(kind) << " index=" << index << " size=" << size
            << " missing_neighbor=" << cache.GetLastMeshSnapshotDeferStats().MissingNeighborFaces
            << " first=" << cache.GetLastScheduleLaneFmN() << " remesh=" << cache.GetLastScheduleLaneRemeshN() << std::endl;
  Expect(false, "entry must schedule the ready bottom slice behind unresolved outer faces");
}

static int TestMeshDispatchBound(cutum::UBlockRegistry &registry)
{
  TestEnterFirstMeshProgress(registry);
  using namespace cutum;
  UBlockWorld world;
  const auto farKey = [](int i) { return glm::ivec3(20 + i % 17, 0, i / 17); };
  const auto nearKey = [](int i) { return glm::ivec3(i % 9 - 4, 0, i / 9 - 4); };
  const std::array<glm::ivec3, 3> targets{{{6,0,1},{6,0,2},{6,0,3}}};
  const auto load = [&](glm::ivec3 key) {
    world.SetBlock(key * CHUNK_SIZE + glm::ivec3(1,2,3), kStone);
    auto &chunk = *world.GetChunkManager().GetChunk(key);
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x)
          chunk.SetLightLocal({x,y,z}, 15, 0);
  };
  for (int i = 0; i < 257; ++i) load(farKey(i));
  for (int i = 0; i < 72; ++i) load(nearKey(i));
  for (auto key : targets) load(key);
  bool passed = true;
  for (bool first : {true, false})
  {
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    cache.SetRenderSettings(settings);
    if (!first)
    {
      cache.RebuildAll(world, registry);
      for (auto key : targets)
        Expect(cache.HasDrawableGreedyMesh(key), "published remesh predecessor");
    }
    settings.AsyncMeshing = true;
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus({0,0,0}, 6);
    const auto admit = [&](glm::ivec3 key) {
      if (first)
        cache.MarkDirtyPriority(key);
      else
      {
        cache.MarkDirty(key);
        Expect(cache.PrioritizeVisibleLightRepairRemesh(key), "priority repair admitted");
      }
    };
    for (int i = 0; i < 128; ++i) admit(farKey(i));
    for (auto key : targets) admit(key);
    for (int i = 128; i < 257; ++i) admit(farKey(i));
    Expect(cache.GetDirtyCount() == 260, "initial dispatch owners");
    std::array<int,3> service{};
    const int limit = first ? 18 : 36;
    for (int tick = 1; tick <= limit; ++tick)
    {
      admit(nearKey(2*tick-2));
      admit(nearKey(2*tick-1));
      const auto stats = cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "CPU worker completion");
      int hits = 0;
      for (size_t j = 0; j < targets.size(); ++j)
        if (cache.WasScheduledThisFrame(targets[j]))
        {
          ++hits;
          if (!service[j]) service[j] = tick;
        }
      const auto backing = cache.GetDirtyStorageSourceSnapshot();
      const auto &unified = backing.cells[static_cast<size_t>(ChunkDirtyStorageCell::UnifiedQueue)];
      passed &= unified.elements == 0;
      std::cerr << "D04 first=" << first << " tick=" << tick
                << " issued=" << stats.Scheduled << " hits=" << hits
                << " completed=" << cache.GetMeshCompletedSize()
                << " unified=" << unified.elements << " dirty=" << cache.GetDirtyCount() << " fm=" << cache.GetLiveDirtyFirstMeshCount()
                << std::endl;
      passed &= stats.Scheduled == 1 && hits <= 1 && cache.GetMeshCompletedSize() == 1 &&
                cache.GetDirtyCount() > UChunkDirtySet::OrderingVisits &&
                (first ? cache.GetLiveDirtyFirstMeshCount() == static_cast<int>(cache.GetDirtyCount())
                       : cache.GetLiveDirtyFirstMeshCount() == 0);
    }
    std::cerr << "D04 first=" << first << " service=" << service[0] << ","
              << service[1] << "," << service[2] << " limit=" << limit << std::endl;
    for (int tick : service)
      passed &= tick > 0 && tick <= limit;
  }
  return passed ? 0 : 3;
}

static int TestGhostPruneBound()
{
  using namespace cutum;
  UBlockWorld world;
  for (int i = 0; i < 257; ++i)
    world.GetChunkManager().EnsureChunk({i, 0, 0});
  for (int i = 0; i < 512; ++i)
    world.GetChunkManager().EnsureChunk({1000 + i, 0, 0});
  for (const int cap : {24, 64})
  {
    for (int mode = 0; mode < 4; ++mode)
    {
      UChunkMeshCache cache;
      for (int i = 0; i < 257; ++i)
      {
        const glm::ivec3 key(i, 0, 0);
        if (mode == 0 || mode == 2 || (mode == 3 && i % 2))
          cache.MarkDirty(key);
        if (mode == 1 || mode == 2 || (mode == 3 && !(i % 2)))
          cache.RequestRemeshAfterApply(key);
      }
      const auto count = cache.GetDirtyCount();
      const auto after = cache.GetRemeshAfterApplyCount();
      int visits = -1;
      Expect(cache.PruneGhostDirty(world, 0, &visits) == 0 && visits == 0, "zero budget");
      Expect(cache.PruneGhostDirty(world, cap, &visits) == 0 && visits == cap,
             "all live checks consume budget");
      Expect(cache.GetDirtyCount() == count && cache.GetRemeshAfterApplyCount() == after,
             "both pending owners retained");
      const auto state = cache.GetDirtyStorageSourceSnapshot();
      const auto &view = state.cells[static_cast<size_t>(ChunkDirtyStorageCell::UnifiedQueue)];
      Expect(view.elements == 0 && (!count || !state.unified_current), "no unified copy");
      std::cerr << "D03 cap=" << cap << " mode=" << mode << " examined=" << visits
                << " unified=" << view.elements << " removed=0" << std::endl;
      Expect(cache.PruneGhostDirty(world, 514, &visits) == 0 && visits == 257,
             "overlapping owners consume only one visit");
      UBlockWorld absent;
      int calls = 0, removed = 0;
      while (removed < 257 && calls < (257 + cap - 1) / cap)
      {
        const int n = cache.PruneGhostDirty(absent, cap, &visits);
        Expect(n == visits && visits <= cap, "each absent coordinate retired once");
        removed += n;
        ++calls;
      }
      Expect(removed == 257 && !cache.GetDirtyCount() && !cache.GetRemeshAfterApplyCount(),
             "all absent work drains within first traversal");
    }
    UChunkMeshCache mixed;
    for (int i = 0; i < 256; ++i)
      mixed.MarkDirty({i, 0, 0});
    mixed.RequestRemeshAfterApply({999, 0, 0});
    const auto initial = ChunkMeshCaptureAdmissionTestAccess::AfterBuckets(mixed);
    for (int i = 0; i < 256; ++i)
    {
      for (int j = 0; j < 2; ++j)
      {
        const glm::ivec3 fresh(1000 + 2*i + j, 0, 0);
        mixed.MarkDirty(fresh);
        mixed.RequestRemeshAfterApply(fresh);
      }
      const glm::ivec3 anchor(255, 0, 0);
      mixed.ClearDirtyAndRemeshAfterApply(anchor);
      mixed.MarkDirty(anchor);
      mixed.RequestRemeshAfterApply(anchor);
      int visits = -1;
      mixed.PruneGhostDirty(world, cap, &visits);
      Expect(visits == cap, "live arrivals and anchor churn respect budget");
      if (i + 1 == (257 + cap - 1) / cap)
        Expect(!mixed.IsRemeshAfterApplyPending({999, 0, 0}), "oldest RAA not starved");
    }
    Expect(ChunkMeshCaptureAdmissionTestAccess::AfterBuckets(mixed) > initial &&
           mixed.GetDirtyCount() == 768 && mixed.GetRemeshAfterApplyCount() == 513,
           "natural rehash retains all live owners");
    UBlockWorld empty;
    int total = 0;
    for (int tick = 0; tick < (768 + cap - 1) / cap; ++tick)
      total += mixed.PruneGhostDirty(empty, cap);
    Expect(total == 768 && !mixed.GetDirtyCount() && !mixed.GetRemeshAfterApplyCount(),
           "post-churn population drains in one bounded traversal");
    mixed.MarkDirty({7, 0, 0});
    mixed.RequestRemeshAfterApply({7, 0, 0});
    mixed.MarkAllDirty();
    Expect(!mixed.GetDirtyCount() && !mixed.GetRemeshAfterApplyCount(), "reset clears both orders");
    mixed.MarkDirty({7, 0, 0});
    mixed.RequestRemeshAfterApply({7, 0, 0});
    Expect(mixed.PruneGhostDirty(empty, cap) == 1, "same key in successor epoch");
  }
  return 0;
}

static std::size_t TestMeshDirtyHandoff(cutum::UBlockRegistry &registry,
                                        bool emerge, std::size_t refusal,
                                        std::size_t handoff_requests = SIZE_MAX)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  UBlockWorld world;
  const glm::ivec3 coord(0, 0, 0);
  world.SetBlock({1, 2, 3}, kStone);
  UChunk &chunk = *world.GetChunkManager().GetChunk(coord);
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        chunk.SetLightLocal({x, y, z}, 15, 0);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  cache.SetRenderSettings(settings);
  cache.RebuildAll(world, registry);
  const auto old_vertices = cache.GetGreedyVertexCount();
  Expect(old_vertices > 0, "retry handoff fixture publishes its predecessor");
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  world.SetBlock({6, 2, 3}, kStone);
  cache.MarkDirty(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  UPipelineAdmission::Get().SetResultCap(0);
  Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 1).Scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(5s) && cache.GetMeshCompletedSize() == 0 &&
             cache.GetDirtyCount() == 0 && cache.HasPendingAsyncMeshWork() &&
             ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision),
         "real worker leaves one exact retry behind the visible predecessor");
  UPipelineAdmission::Get().SetResultCap(128 * 1024 * 1024);
  MeshWorkAdmission admission;
  admission.dirty_admit_budget = 0;
  cache.SetMeshWorkAdmission(admission);
  const auto consume = [&] {
    if (emerge)
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
    else
      cache.DrainAsyncMeshResults(world, registry, 0);
  };
  std::optional<observation::Scope> allocation;
  cache.SetChunkResidentFn([&](glm::ivec3 queried) {
    if (queried == coord && !allocation && cache.GetDirtyCount() == 0 &&
        ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision))
      allocation.emplace(refusal);
    return true;
  });
  bool threw = false;
  try { consume(); }
  catch (const std::bad_alloc &) { threw = true; }
  const auto measured = observation::Snapshot();
  const bool armed = allocation.has_value();
  allocation.reset();
  cache.SetChunkResidentFn({});
  const bool failed = refusal != SIZE_MAX;
  const bool handoff_failed = failed && refusal < handoff_requests;
  const bool pending = cache.HasPendingAsyncMeshWork();
  const bool source = ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision);
  std::cout << "mesh_dirty_handoff emerge=" << emerge << " failed=" << failed
            << " armed=" << armed << " attempts=" << measured.attempts
            << " refusals=" << measured.refusals << " threw=" << threw
            << " retry=" << pending << " source=" << source
            << " dirty=" << cache.GetDirtyCount() << std::endl;
  Expect(armed && !threw && (measured.refusals != 0) == failed &&
             pending == handoff_failed && source == handoff_failed &&
             cache.GetDirtyCount() == (handoff_failed ? 0u : 1u) &&
             cache.GetChunkMeshRevision(coord) == revision && cache.GetGreedyVertexCount() == old_vertices,
         "allocation refusal preserves the retry and source revision until the Dirty ticket exists");
  if (handoff_failed)
    consume();
  Expect(cache.GetDirtyCount() == 1 && !cache.HasPendingAsyncMeshWork(),
         "retry admission commits exactly one Dirty ticket");
  for (int tick = 0; tick < 12; ++tick)
  {
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 8);
    Expect(cache.WaitForAsyncMeshIdleFor(5s), "retry handoff successor reaches idle");
  }
  Expect(cache.GetGreedyVertexCount() > old_vertices && !cache.HasPendingDirty(),
         "retry handoff publishes the current mesh and releases its ticket");
  std::cout << "mesh_dirty_handoff_successor emerge=" << emerge << " failed=" << failed << " PASS\n";
  return measured.attempts;
}

static std::size_t TestStaleMeshDirtyHandoff(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool emerge,
    std::size_t refusal, std::size_t handoff_requests = SIZE_MAX)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  UBlockWorld world;
  const glm::ivec3 coord(-2, -3, -4);
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(1, 2, 3), kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  const auto &chunk = *world.GetChunkManager().GetChunk(coord);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  cache.MarkDirtyPriority(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(coord, revision, chunk.GetLightFieldRevision(),
                    0, 1.0, epoch, chunk.GetIncarnation());
  demand.NoteLightCalculationSettled(coord, epoch, chunk.GetIncarnation(),
                                    chunk.GetLightFieldRevision(), chunk.GetBlockIdRevision());
  const auto schedule = [&] {
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision).has_value(),
           "stale mesh fixture captures actual current inputs");
    return cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled;
  };
  Expect(schedule() == 1 && cache.WaitForAsyncMeshIdleFor(5s) && cache.GetMeshCompletedSize() == 1,
         "real first mesh reaches the completed queue");
  ChunkMeshCaptureAdmissionTestAccess::AdvanceDeliveryEpoch(cache);
  cache.DrainAsyncMeshResults(world, registry, 1);
  Expect(cache.GetMeshCompletedSize() == 0 && cache.GetMeshDiscardedLateEpochCount() == 1 &&
             cache.InspectAsyncMeshStorage().discarded_count == 1 &&
             cache.HasPendingAsyncMeshWork() &&
             cache.GetDirtyCount() == 0 && cache.GetGreedyVertexCount() == 0,
         "stale first mesh retains one retry without publishing geometry");
  const bool captured_under_refusal = [&] {
    observation::Scope allocation(0);
    return ChunkMeshCaptureAdmissionTestAccess::SnapshotHasDiscardedRetry(cache);
  }();
  Expect(!captured_under_refusal && cache.InspectAsyncMeshStorage().discarded_count == 1,
         "receipt snapshot failure preserves the stale retry");

  MeshWorkAdmission admission;
  admission.dirty_admit_budget = 0;
  cache.SetMeshWorkAdmission(admission);
  const auto consume = [&] {
    if (emerge)
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
    else
      cache.DrainAsyncMeshResults(world, registry, 0);
  };
  std::optional<observation::Scope> allocation;
  cache.SetChunkResidentFn([&](glm::ivec3 queried) {
    if (queried == coord && !allocation && cache.GetDirtyCount() == 0 &&
        ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision))
      allocation.emplace(refusal);
    return true;
  });
  bool threw = false;
  try { consume(); }
  catch (const std::bad_alloc &) { threw = true; }
  const auto measured = observation::Snapshot();
  const bool armed = allocation.has_value();
  allocation.reset();
  cache.SetChunkResidentFn({});
  const bool refused = refusal != SIZE_MAX;
  const bool handoff_failed = refused && refusal < handoff_requests;
  const auto retries = cache.InspectAsyncMeshStorage().discarded_count;
  const bool source = ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision);
  std::cout << "stale_mesh_dirty_handoff emerge=" << emerge << " armed=" << armed
            << " attempts=" << measured.attempts
            << " refusals=" << measured.refusals << " threw=" << threw << " retries=" << retries
            << " source=" << source << " dirty=" << cache.GetDirtyCount() << std::endl;
  Expect(armed && !threw && (measured.refusals != 0) == refused &&
             retries == (handoff_failed ? 1u : 0u) && source == handoff_failed &&
             cache.HasPendingAsyncMeshWork() == handoff_failed &&
             cache.GetChunkMeshRevision(coord) == revision &&
             cache.GetDirtyCount() == (handoff_failed ? 0u : 1u),
         "stale first mesh remains owned through refusal until exactly one Dirty ticket commits");
  if (handoff_failed)
    consume();
  Expect(cache.GetDirtyCount() == 1 && !cache.HasPendingAsyncMeshWork(),
         "stale retry transfers to one current Dirty owner");
  cache.SetMeshWorkAdmission(MeshWorkAdmission{});
  Expect(schedule() == 1 && cache.WaitForAsyncMeshIdleFor(5s),
         "stale mesh successor uses the actual worker");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPublishCount(coord) == 1 && cache.GetGreedyVertexCount() > 0 &&
             cache.IsPublishedMeshCurrentForInputs(coord, world) && !cache.HasPendingDirty(),
         "stale mesh retry publishes its current successor and retires");
  return measured.attempts;
}

static void TestDirtyLaneAllocationRefusal()
{
  using namespace cutum;
  const glm::ivec3 coord(-2, -3, -4), neighbor(-2, -2, -4);
  for (const int transition : {0, 1, 2, 3})
  {
    const bool priority_lane = transition == 0 || transition == 2;
    const bool had_ticket = transition >= 2;
    const bool had_ray_remesh = transition == 1 || transition == 2;
    std::size_t failures = 0;
    for (; failures < 16; ++failures)
    {
      UChunkDirtySet dirty;
      dirty.MarkDirty(neighbor);
      if (transition == 2)
        dirty.MarkDirty(coord);
      if (transition == 3)
      {
        dirty.MarkDirtyPriority(coord);
        Expect(dirty.PrioritizeScreenRayFirstMesh(coord), "pin existing first mesh for demotion");
      }
      if (had_ray_remesh)
        Expect(dirty.PrioritizeScreenRayRemesh(coord), "pin existing or deferred remesh");
      dirty.AdvanceScheduleFrame();
      dirty.AdvanceScheduleFrame();
      const auto enter = [&] {
        if (priority_lane)
          dirty.MarkDirtyPriority(coord);
        else
          dirty.MarkDirty(coord, transition == 3);
      };
      bool refused = false;
      {
        observation::Scope allocation(failures);
        try { enter(); }
        catch (const std::bad_alloc &) { refused = true; }
      }
      if (refused)
      {
        Expect(dirty.GetCount() == (had_ticket ? 2u : 1u) &&
                   dirty.Contains(coord) == had_ticket &&
                   dirty.IsFirstMesh(coord) == (transition == 3) &&
                   dirty.IsScreenRayFirstMesh(coord) == (transition == 3) &&
                   dirty.IsScreenRayRemesh(coord) == had_ray_remesh &&
                   dirty.GetEnqueueAgeFrames(coord) == (had_ticket ? 2u : 0u) &&
                   dirty.CountWithinHorizontalRadius(coord, 0) == (had_ticket ? 2 : 1),
               "failed dirty lane insert preserves age, column count and repair pins");
        enter();
      }
      Expect(dirty.GetCount() == 2 && dirty.Contains(coord) && dirty.Contains(neighbor) &&
                 dirty.IsFirstMesh(coord) == priority_lane &&
                 dirty.CountWithinHorizontalRadius(coord, 0) == 2 &&
                 dirty.IsScreenRayRemesh(coord) == (transition == 1) &&
                 !dirty.IsScreenRayFirstMesh(coord) &&
                 dirty.GetEnqueueAgeFrames(coord) == (transition == 2 ? 2u : 0u),
             "retry commits the exact lane and age once");
      if (!refused)
        break;
    }
    Expect(failures > 0 && failures < 16, "observe each dirty lane allocation prefix");
    std::cout << "dirty_lane_allocation transition=" << transition << " refusals=" << failures
              << " exact=1 PASS\n";
  }
}

static void
TestNoSurfaceGeometryProof(cutum::UBlockRegistry &registry,
                           const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  const glm::ivec3 center(0, -3, 0);
  for (int x = -1; x <= CHUNK_SIZE; ++x)
    for (int y = -49; y <= -32; ++y)
      for (int z = -1; z <= CHUNK_SIZE; ++z)
        world.SetBlock({x, y, z}, kStone);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto classify = [&]()
  { return UGreedyMesher::CaptureNoSurface(world, center, registry, catalog); };
  if (std::getenv("CUBA_TEST_TIME_NO_SURFACE"))
  {
    for (int sample = 0; sample < 5; ++sample)
    {
      const auto start = std::chrono::steady_clock::now();
      for (int i = 0; i < 32; ++i)
        Expect(classify().has_value(), "enclosed section remains occluded");
      const auto elapsed = std::chrono::steady_clock::now() - start;
      std::cout << "no_surface_32_us="
                << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                << std::endl;
    }
  }
  const auto proof = classify();
  Expect(proof.has_value(),
         "enclosed geometry has a NoSurface proof before light calculation");
  Expect(!world.HasCompleteLightSamplingCalculation(center, catalog),
         "NoSurface does not synthesize a physical light calculation");
  Expect(proof->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
         "NoSurface carries current complete geometry inputs");
  world.GetChunkManager().GetChunk(center)->SetLightLocal({8, 8, 8}, 15, 15);
  Expect(proof->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
         "light bytes do not invalidate geometry-only proof");
  const glm::ivec3 opening(16, -40, 8);
  world.SetBlock(opening, BLOCK_AIR);
  Expect(!proof->Matches(world.CaptureGeometryRenderInputs(center, catalog)) &&
             !classify(),
         "neighbor opening invalidates NoSurface and requires surface "
         "publication");
  Expect(!UGreedyMesher::BuildChunkMesh(world, center, registry, catalog.get())
              .empty(),
         "independent actual mesher emits the exposed neighbor wall");
  world.SetBlock(opening, kStone);
  Expect(classify().has_value(), "closing neighbor restores geometry proof");
  for (int axis = 0; axis < 3; ++axis)
    for (int sign : {-1, 1})
    {
      auto edge = center * CHUNK_SIZE + glm::ivec3(CHUNK_SIZE - 1);
      edge[axis] = center[axis] * CHUNK_SIZE + (sign < 0 ? -1 : CHUNK_SIZE);
      for (const auto id : {BLOCK_AIR, kSolidGlass, kWater, kSolidCross, kCubeLiquid})
      {
        world.SetBlock(edge, id);
        Expect(!classify(), "all six faces include their last shell cell");
      }
      world.SetBlock(edge, kStone);
      Expect(classify().has_value(), "closed shell restores proof on every face");
    }
  const glm::ivec3 interior(8, -40, 8);
  for (BlockId id : {kTallGrass, kCutoutLeaves, kSolidGlass, kWater, kCubeLiquid, BlockId(65000)})
  {
    world.SetBlock(interior, id);
    Expect(!classify(),
           "sprites, cutouts and unknown materials cannot certify NoSurface");
  }
  world.SetBlock(interior, BLOCK_AIR);
  Expect(!classify(),
         "interior cavity has visible walls even with closed outer boundary");
  world.SetFluidState(interior,
                      FluidCellState::Source().WithKind(FluidKind::Water));
  Expect(!classify(), "active fluid in AIR cannot certify NoSurface");
  world.SetFluidState(interior, FluidCellState{});
  world.SetBlock(interior, kStone);
  const auto origin = center * CHUNK_SIZE;
  world.SetBlock(origin, BLOCK_AIR);
  Expect(!classify(), "a cavity at the first voxel still exposes interior faces");
  world.SetBlock(origin, kStone);
  const auto current = classify();
  Expect(current.has_value(), "restored solid section is certified");
  NoSurfaceCacheEntry resident{world.CaptureGeometryRenderInputs(center, catalog), current};
  resident.RememberResidentInputs(world, 17);
  Expect(resident.CanReuseInputs(world, catalog, 17) &&
             !resident.CanReuseInputs(world, catalog, 18),
         "resident geometry validation is limited to the sampled frame");
  if (std::getenv("CUBA_TEST_TIME_NO_SURFACE"))
  {
    for (int pass = 0; pass < 6; ++pass)
    {
      const auto begin = std::chrono::steady_clock::now();
      const bool reuse = pass == 1 || pass == 2 || pass == 5;
      for (int i = 0; i < 2048; ++i)
      {
        if (reuse && resident.CanReuseInputs(world, catalog, 17))
          Expect(current->Matches(resident.inputs), "cached resident geometry");
        else
        {
          const auto fresh = world.CaptureGeometryRenderInputs(center, catalog);
          Expect(resident.inputs.Matches(fresh) && current->Matches(fresh), "full geometry");
        }
      }
      const auto elapsed = std::chrono::steady_clock::now() - begin;
      std::cout << "resident_geometry_2048_us="
                << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                << " reuse=" << reuse << std::endl;
    }
  }
  auto other_catalog = std::make_shared<BlockDefinitionCatalog>(*catalog);
  Expect(!resident.CanReuseInputs(world, other_catalog, 17),
         "a catalog change rechecks resident geometry");
  Expect(!current->Matches(
             world.CaptureGeometryRenderInputs(center, other_catalog)),
         "catalog identity invalidates retained NoSurface evidence");
  UBlockWorld other;
  Expect(!resident.CanReuseInputs(other, catalog, 17),
         "a different manager cannot inherit a same-frame geometry validation");
  Expect(!current->Matches(other.CaptureGeometryRenderInputs(center, catalog)),
         "another world cannot reuse the proof");
  const auto profile = world.GetVerticalProfile();
  for (int component = 0; component < 5; ++component)
  {
    auto changed = profile;
    switch (component)
    {
    case 0:
      --changed.MinY;
      break;
    case 1:
      ++changed.MaxY;
      break;
    case 2:
      ++changed.SeaLevelY;
      break;
    case 3:
      ++changed.BedrockTopY;
      break;
    case 4:
      ++changed.DatumY;
      break;
    }
    world.SetVerticalProfile(changed);
    Expect(!resident.CanReuseInputs(world, catalog, 17),
           "profile changes recheck resident geometry");
    Expect(
        !current->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
        "each vertical profile component invalidates retained evidence");
  }
  world.SetVerticalProfile(profile);
  Expect(resident.CanReuseInputs(world, catalog, 17),
         "the original profile still matches the resident inputs");
  world.GetChunkManager().RemoveChunk({1, -3, 0});
  Expect(!resident.CanReuseInputs(world, catalog, 17),
         "same-frame neighbor removal invalidates the resident check");
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  NoSurfaceCacheEntry absent{world.CaptureGeometryRenderInputs(center, catalog), std::nullopt};
  absent.RememberResidentInputs(world, 17);
  Expect(absent.inputs.valid && !absent.CanReuseInputs(world, catalog, 17),
         "AIR evidence from callbacks must always be revalidated");
  world.SetKnownOpenSkyAbsentQuery({});
  Expect(!classify(),
         "unknown face neighbor cannot masquerade as occluded geometry");
  Expect(!current->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
         "neighbor unload invalidates retained geometry evidence");
  for (int y = -48; y <= -33; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      world.SetBlock({16, y, z}, kStone);
  Expect(
      classify().has_value() &&
          !current->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
      "same-coordinate neighbor reload produces fresh evidence");
  for (int y = -48; y <= -33; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        world.SetBlock({x, y, z}, BLOCK_AIR);
  Expect(classify().has_value(),
         "resident AIR proves no draw before calculating light");
  NoSurfaceCacheEntry air{world.CaptureGeometryRenderInputs(center, catalog), classify()};
  air.RememberResidentInputs(world, 17);
  Expect(air.CanReuseInputs(world, catalog, 17), "resident AIR inputs can be reused");
  world.SetFluidState(interior,
                      FluidCellState::Source().WithKind(FluidKind::Water));
  Expect(!air.CanReuseInputs(world, catalog, 17),
         "same-frame fluid edits invalidate geometry even with unchanged block IDs");
  Expect(!classify(), "fluid rejects a previously certified AIR-only section");
}

static void TestDenseAirMeshCapture(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  for (const auto root : {glm::ivec3(1, -4, 3), glm::ivec3(1, 1, 3)})
    for (int axis = 0; axis < 3; ++axis)
      for (int sign : {-1, 1})
      {
        glm::ivec3 offset(0);
        offset[axis] = sign;
        const auto air_coord = root + offset;
        if (air_coord.y < -4)
          continue;
        UBlockWorld world;
        auto profile = world.GetVerticalProfile();
        profile.MinY = -64;
        profile.MaxY = 319;
        world.SetVerticalProfile(profile);
        world.SetBlock(root * CHUNK_SIZE + glm::ivec3(8, 15, 8), kStone);
        UChunk legacy(air_coord);
        std::array<uint8_t, CHUNK_VOLUME> light;
        light.fill(0x53);
        legacy.ReplaceLightData(light);
        legacy.SetWeatherState(.5f, 123.125);
        UBinaryChunkSerializer serializer;
        const auto bytes = serializer.Serialize(air_coord, legacy, registry);
        const auto decoded =
            serializer.Deserialize(bytes.bytes, air_coord, registry);
        const auto air = decoded.GetDecodedAirSlice(air_coord);
        auto &manager = world.GetChunkManager();
        const ChunkGenerationToken token{{air_coord.x, 0, air_coord.z}, 0};
        Expect(air && manager.InstallLoadedAirSlice(*air, token, 0, false) &&
                   !manager.HasChunk(air_coord) &&
                   world.IsKnownAbsentAirChunk(air_coord),
               "dense decoded AIR fixture has explicit empty geometry without "
               "a holder");
        Expect(!ChunkMeshSnapshot::IsAbsentOpenSkyChunk(world, air_coord),
               "loaded internal AIR does not imply open sky illumination");
        const auto snapshot = ChunkMeshSnapshot::Capture(
            world, root, 7, nullptr, nullptr, MeshLightInputs::PhysicalField);
        Expect(snapshot.inputStampsValid && snapshot.InputsStillValid(world),
               "new geometry capture with dense loaded AIR must be immediately "
               "current");
        const unsigned face = axis * 2 + (sign > 0 ? 1 : 0);
        Expect((snapshot.boundaryOverlay.missingNeighborFaces & (1u << face)) ==
                   0,
               "explicit loaded AIR is not unknown shell debt");
        UMeshCaptureStore store;
        store.SetLightInputsPolicy(MeshLightInputs::PhysicalField);
        Expect(store.CaptureAndStore(world, root, 7) &&
                   store.TryGet(world, root, 7) && store.TryGet(world, root, 7),
               "dense AIR geometry capture survives real commit and repeated "
               "cache lookup");
        const auto baked = ChunkMeshSnapshot::Capture(world, root, 7);
        const unsigned light_offset =
            (offset.y + 1) * 9 + (offset.z + 1) * 3 + offset.x + 1;
        Expect((baked.openSkyAbsentMask & (1u << light_offset)) == 0,
               "geometry AIR proof must not enable legacy sky15 fallback");
        manager.RemoveChunk(air_coord);
        Expect(!snapshot.InputsStillValid(world) &&
                   !store.TryGet(world, root, 7),
               "AIR retirement invalidates captured known-empty dependencies");
        manager.EnsureSectionLightField(air_coord);
        Expect(!ChunkMeshSnapshot::IsKnownAirAbsentFaceNeighbor(
                   world, air_coord, axis, sign),
               "field allocation alone cannot certify mesh AIR boundary");
        const auto unknown = ChunkMeshSnapshot::Capture(
            world, root, 7, nullptr, nullptr, MeshLightInputs::PhysicalField);
        Expect(unknown.InputsStillValid(world) &&
                   (unknown.boundaryOverlay.missingNeighborFaces &
                    (1u << face)) != 0,
               "unknown shell remains explicitly unknown and self-consistent");
      }
}

static void
TestPhysicalCaptureOwnership(cutum::UBlockRegistry &registry,
                             const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.SetBlock({8, 8, 8}, kStone);
  UMeshCaptureStore store;
  const auto epoch = store.WorldEpoch();
  const auto original_generation = store.CapturePolicyGeneration();
  auto baked = store.CaptureAndStore(world, root, 7);
  Expect(baked.has_value(), "capture policy initial owned capture");
  Expect(store.SetLightInputsPolicy(MeshLightInputs::PhysicalField) &&
             store.Size() == 0 && store.WorldEpoch() == epoch &&
             store.CapturePolicyGeneration() != original_generation,
         "capture policy change clears captures without changing world epoch");
  const MeshCaptureToken token{epoch, 7, 1, store.LightInputsPolicy(),
                               store.CapturePolicyGeneration()};
  auto band = world.ReadChunkBandForCapture(root, token);
  Expect(band && band->lightInputs == MeshLightInputs::PhysicalField &&
             band->sourceWorldEpoch == epoch &&
             band->sourceCaptureGeneration == token.capture_policy_generation,
         "world band records actual capture policy and generation");
  auto deps = BuildMeshCaptureDependencyStamp(world, root, 7, registry,
                                              token.light_inputs,
                                              token.capture_policy_generation);
  Expect(store.TryCommit(root, 7, epoch, *band, &deps),
         "current physical band commits with matching dependency owner");
  const auto stable_generation = store.CapturePolicyGeneration();
  Expect(!store.SetLightInputsPolicy(MeshLightInputs::PhysicalField) &&
             store.CapturePolicyGeneration() == stable_generation &&
             store.Size() == 1,
         "repeated capture policy preserves cached capture and generation");
  auto *chunk = world.GetChunkManager().GetChunk(root);
  chunk->SetLightLocal({8, 9, 8}, 15, 4);
  auto current_deps = BuildMeshCaptureDependencyStamp(
      world, root, 7, registry, token.light_inputs,
      token.capture_policy_generation);
  Expect(CaptureDependencyStillValid(deps, current_deps) &&
             deps.Matches(current_deps) && store.TryGet(world, root, 7),
         "physical capture owner survives actual field mutation");
  auto wrong_deps = deps;
  ++wrong_deps.capture_policy_generation;
  Expect(!store.TryCommit(root, 7, epoch, *band, &wrong_deps) &&
             !CaptureDependencyStillValid(deps, wrong_deps) &&
             !deps.Matches(wrong_deps),
         "capture dependency generation rejects obsolete owner");
  wrong_deps = deps;
  wrong_deps.mesh_light_inputs = MeshLightInputs::Baked;
  Expect(!store.TryCommit(root, 7, epoch, *band, &wrong_deps) &&
             !CaptureDependencyStillValid(deps, wrong_deps),
         "capture dependency policy rejects incompatible inputs");
  const auto refreshed = store.RefreshIncrementalShell(world, root, 7, 0x3f);
  Expect(refreshed &&
             refreshed->lightInputs == MeshLightInputs::PhysicalField &&
             std::none_of(refreshed->inputStamps.begin(),
                          refreshed->inputStamps.end(),
                          [](const auto &stamp) { return stamp.readsLight; }),
         "physical shell refresh preserves geometry-only stamps");
  world.SetBlock({8, 8, 8}, BLOCK_AIR);
  Expect(!store.TryGet(world, root, 7),
         "physical capture owner still rejects actual geometry mutation");
  store.SetLightInputsPolicy(MeshLightInputs::Baked);
  Expect(!store.TryCommit(root, 7, epoch, *baked),
         "capture policy ABA rejects old same-mode owned result");
  store.SetLightInputsPolicy(MeshLightInputs::PhysicalField);
  Expect(!store.TryCommit(root, 7, epoch, *band, &deps),
         "physical capture policy ABA rejects old owned result");
  auto unowned = ChunkMeshSnapshot::Capture(world, root, 7, nullptr, nullptr,
                                            MeshLightInputs::PhysicalField);
  auto partial_owner = unowned;
  partial_owner.sourceWorldEpoch = epoch;
  Expect(!store.TryCommit(root, 7, epoch, partial_owner),
         "capture with missing policy generation cannot be rebound");
  Expect(store.TryCommit(root, 7, epoch, unowned),
         "explicit unowned raw capture can be adopted by current owner");
  auto invalid_token = token;
  invalid_token.capture_policy_generation = 0;
  Expect(!world.ReadChunkBandForCapture(root, invalid_token),
         "world band rejects missing capture policy generation");
}

static void TestMeshResultCaptureOwnership(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (const auto policy :
       {MeshLightInputs::Baked, MeshLightInputs::PhysicalField})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({8, 8, 8}, kStone);
    const glm::ivec3 root(0);
    UChunkMeshCache cache;
    cache.MarkDirtyPriority(root);
    auto &store = cache.GetCaptureStore();
    store.SetLightInputsPolicy(policy);
    const auto revision = cache.GetChunkMeshRevision(root);
    const auto captured = store.CaptureAndStore(world, root, revision);
    Expect(bool(captured),
           "mesh policy fixture captures actual owned geometry");
    UAsyncMeshBuilder builder(1);
    Expect(builder.Enqueue(*captured, registry) &&
               builder.WaitIdleFor(std::chrono::seconds(5)),
           "actual mesh worker completes versioned capture");
    auto results = builder.DrainCompleted(1);
    Expect(results.size() == 1 && results[0].lightInputs == policy &&
               results[0].sourceCaptureGeneration ==
                   captured->sourceCaptureGeneration &&
               results[0].sourceWorldEpoch == captured->sourceWorldEpoch,
           "actual mesh worker preserves original capture policy generation");
    store.SetLightInputsPolicy(policy == MeshLightInputs::Baked
                                   ? MeshLightInputs::PhysicalField
                                   : MeshLightInputs::Baked);
    store.SetLightInputsPolicy(policy);
    const auto replacement = store.CaptureAndStore(world, root, revision);
    Expect(
        replacement && replacement->sourceCaptureGeneration !=
                           captured->sourceCaptureGeneration,
        "replacement capture has a new generation with same source revision");
    ChunkMeshCaptureAdmissionTestAccess::TrackSource(cache, root, revision);
    ChunkMeshCaptureAdmissionTestAccess::Apply(cache, world, registry,
                                               std::move(results[0]));
    Expect(cache.GetPublishCount(root) == 0 &&
               ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, root,
                                                                 revision) &&
               store.TryGet(world, root, revision),
           "obsolete mesh result cannot publish or erase replacement capture "
           "owner");
    if (policy == MeshLightInputs::PhysicalField)
    {
      Expect(builder.Enqueue(*replacement, registry) &&
                 builder.WaitIdleFor(std::chrono::seconds(5)),
             "unsupported receiver fixture builds actual current physical "
             "geometry");
      auto unsupported = builder.DrainCompleted(1);
      Expect(unsupported.size() == 1,
             "unsupported receiver gets actual worker result");
      ChunkMeshCaptureAdmissionTestAccess::Apply(cache, world, registry,
                                                 std::move(unsupported[0]));
      Expect(cache.GetPublishCount(root) == 0 &&
                 ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, root,
                                                                   revision),
             "physical mesh cannot publish through a receiver without field "
             "support");
    }
  }
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
namespace
{
struct GpuBatchStorageCalls
{
  GpuBatchStorageCalls(size_t refuse_allocation = 0, size_t refuse_upload = 0)
      : RefuseAllocation(refuse_allocation), RefuseUpload(refuse_upload)
  {
    Active = this;
    __glewBufferData = Allocate;
    __glewBufferSubData = Upload;
    __glewDispatchCompute = Dispatch;
    __glewGetBufferSubData = Read;
  }
  ~GpuBatchStorageCalls()
  {
    __glewBufferData = OriginalAllocate;
    __glewBufferSubData = OriginalUpload;
    __glewDispatchCompute = OriginalDispatch;
    __glewGetBufferSubData = OriginalRead;
    Active = nullptr;
  }
  size_t allocations{}, uploads{}, dispatches{}, last_upload_live{}, first_dispatch_live{};
  size_t reads{}, refuse_after_read{}, corrupt_index_read{};
  size_t cpu_refuse_after_last_upload{SIZE_MAX}, attempts_at_refused_upload{SIZE_MAX};
  uint32_t rect_count{};
  std::array<size_t, 4> read_bytes{}, read_live{};
  const cutum::UChunkMeshCache *delivery_cache{};
  std::array<cutum::ChunkMeshCaptureAdmissionTestAccess::DeliveryStorage, 2> deliveries{};
  size_t delivery_observations{};

private:
  const size_t RefuseAllocation, RefuseUpload;
  PFNGLBUFFERDATAPROC OriginalAllocate = __glewBufferData;
  PFNGLBUFFERSUBDATAPROC OriginalUpload = __glewBufferSubData;
  PFNGLDISPATCHCOMPUTEPROC OriginalDispatch = __glewDispatchCompute;
  PFNGLGETBUFFERSUBDATAPROC OriginalRead = __glewGetBufferSubData;
  static inline GpuBatchStorageCalls *Active{};

  static void GLAPIENTRY Allocate(GLenum target, GLsizeiptr size, const void *source, GLenum usage)
  {
    auto &calls = *Active;
    if (target == GL_SHADER_STORAGE_BUFFER && ++calls.allocations == calls.RefuseAllocation)
      size = -1;
    calls.OriginalAllocate(target, size, source, usage);
  }
  static void GLAPIENTRY Upload(GLenum target, GLintptr offset, GLsizeiptr size, const void *source)
  {
    auto &calls = *Active;
    bool refused = false;
    if (target == GL_SHADER_STORAGE_BUFFER)
    {
      calls.last_upload_live = observation::Snapshot().live;
      refused = ++calls.uploads == calls.RefuseUpload;
      if (refused)
        size = -1;
    }
    calls.OriginalUpload(target, offset, size, source);
    if (refused && calls.cpu_refuse_after_last_upload != SIZE_MAX)
    {
      std::lock_guard lock(observation::StateMutex);
      calls.attempts_at_refused_upload = observation::State.attempts;
      observation::State.fail_after = observation::State.attempts + calls.cpu_refuse_after_last_upload;
    }
  }
  static void GLAPIENTRY Dispatch(GLuint x, GLuint y, GLuint z)
  {
    auto &calls = *Active;
    if (calls.dispatches++ == 0)
      calls.first_dispatch_live = observation::Snapshot().live;
    calls.OriginalDispatch(x, y, z);
  }
  static void GLAPIENTRY Read(GLenum target, GLintptr offset, GLsizeiptr size, void *out)
  {
    auto &calls = *Active;
    calls.OriginalRead(target, offset, size, out);
    if (target != GL_SHADER_STORAGE_BUFFER)
      return;
    const auto n = calls.reads++;
    if (calls.delivery_cache && n % 4 == 1 && calls.delivery_observations < calls.deliveries.size())
      calls.deliveries[calls.delivery_observations++] =
          cutum::ChunkMeshCaptureAdmissionTestAccess::InspectDelivery(*calls.delivery_cache);
    if (n >= calls.read_bytes.size())
      return;
    calls.read_bytes[n] = static_cast<size_t>(size);
    calls.read_live[n] = observation::Snapshot().live;
    if (n == 0 && size == 4 * sizeof(uint32_t))
      calls.rect_count = static_cast<uint32_t *>(out)[0];
    if (n == 3 && calls.corrupt_index_read)
      static_cast<uint32_t *>(out)[0] = std::numeric_limits<uint32_t>::max();
    if (calls.refuse_after_read == n + 1)
    {
      std::lock_guard lock(observation::StateMutex);
      observation::State.fail_after = observation::State.attempts;
    }
  }
};

void TestGpuBatchStorage(const cutum::ChunkMeshSnapshot &snapshot,
                         cutum::UBlockRegistry &registry, const cutum::BlockDefinitionCatalog *catalog)
{
  using namespace cutum;
  const ComputeBufferBindings<5> restore;
  GLint alignment{}, caller_program{};
  glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &alignment);
  glGetIntegerv(GL_CURRENT_PROGRAM, &caller_program);
  Expect(alignment > 0, "batch storage fixture queries caller binding alignment");
  GLuint sentinel{};
  glGenBuffers(1, &sentinel);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, sentinel);
  glBufferData(GL_SHADER_STORAGE_BUFFER, alignment * 2, nullptr, GL_STATIC_DRAW);
  glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 4, sentinel, alignment, alignment);
  const auto bindings_preserved = [&] {
    GLint actual{}, indexed{}, program{};
    GLint64 offset{}, size{};
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &actual);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 4, &indexed);
    glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, 4, &offset);
    glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, 4, &size);
    return GLuint(actual) == sentinel && GLuint(indexed) == sentinel &&
        offset == alignment && size == alignment && program == caller_program &&
        glGetError() == GL_NO_ERROR;
  };
  const auto collect = [](const GpuGreedyEmitState &state) {
    TerrainGpuBufferCensus census;
    InspectGpuOpaqueEmitBuffers(state, TerrainGpuBufferRole::GreedyCompute, census);
    return census.Read();
  };
  GpuGreedyEmitState state;
  std::vector<GreedyMeshBatch> batches;
  const auto build = [&] {
    return TryGpuOpaqueEmitToBatches(state, snapshot, registry, snapshot.coord, batches, catalog);
  };
  size_t num_allocations{};
  {
    GpuBatchStorageCalls calls;
    Expect(build() && bindings_preserved() && calls.dispatches == 3 && calls.uploads == 4,
           "cold batch emission publishes after four uploads and restores caller state");
    num_allocations = calls.allocations;
  }
  const auto live = collect(state);
  constexpr size_t expected_extent =
      (kGpuFaceVisibilityVolume + CHUNK_VOLUME + (CHUNK_VOLUME + 1) / 2 +
       (kGpuLightPadVolume + 3) / 4 + 4) * sizeof(uint32_t) +
      kGpuRectsSsboBytes + kMaxGpuRects * (4 * 10 * sizeof(float) + 6 * sizeof(uint32_t));
  Expect(num_allocations == 8 && live.total.objects == 8 &&
             live.total.bytes == expected_extent && !live.failedQueries,
         "all eight fixed logical GL stores exist after cold batch emission");
  DestroyGpuOpaqueEmit(state);
  Expect(!collect(state).references, "cold batch stores retire with their owner");
  for (size_t prefix = 1; prefix <= num_allocations; ++prefix)
  {
    GpuBatchStorageCalls refused(prefix);
    Expect(!build() && batches.empty() && !refused.dispatches &&
               !collect(state).references && bindings_preserved(),
           "every refused GL allocation rolls back before compute");
  }
  Expect(build() && bindings_preserved(), "batch state retries after buffer allocation refusal");
  for (size_t upload = 1; upload <= 4; ++upload)
  {
    GpuBatchStorageCalls refused(0, upload);
    Expect(!build() && batches.empty() && !refused.allocations && !refused.dispatches &&
               collect(state).total.bytes == live.total.bytes && bindings_preserved(),
           "refused uploads prevent stale draw data while retaining owned GL stores");
  }
  std::vector<GreedyMeshBatch>().swap(batches);
  observation::Counts allocations;
  size_t upload_live{}, dispatch_live{};
  {
    GpuBatchStorageCalls warm;
    observation::Scope observe;
    Expect(build() && warm.allocations == 0 && warm.uploads == 4 &&
               warm.dispatches == 3 && bindings_preserved(),
           "warm batch emission reuses its GL stores after upload refusal");
    allocations = observation::Snapshot();
    upload_live = warm.last_upload_live;
    dispatch_live = warm.first_dispatch_live;
    std::vector<GreedyMeshBatch>().swap(batches);
    Expect(observation::Snapshot().live == 0, "batch CPU backing retires after output release");
  }
  const size_t palette_bytes = kGpuBlockTypePaletteCapacity * sizeof(BlockId);
  Expect(upload_live > dispatch_live && dispatch_live == palette_bytes &&
             allocations.live && allocations.peak > upload_live,
         "only the CPU palette remains live when compute begins");
  for (size_t prefix = 0; prefix < allocations.attempts; ++prefix)
  {
    bool caught = false;
    {
      observation::Scope refused(prefix);
      try
      {
        (void)build();
      }
      catch (const std::bad_alloc &)
      {
        caught = true;
      }
      Expect(caught && batches.empty() && observation::Snapshot().live == 0 &&
                 bindings_preserved(), "a refused CPU allocation leaves no partial batch or binding");
    }
  }
  Expect(build() && bindings_preserved(), "batch emission recovers after CPU allocation refusal");
  DestroyGpuOpaqueEmit(state);
  glDeleteBuffers(1, &sentinel);
  std::cout << "gpu_batch_storage objects=" << live.total.objects
            << " logical_bytes=" << live.total.bytes << " upload_live=" << upload_live
            << " dispatch_live=" << dispatch_live << " cpu_peak=" << allocations.peak
            << " cpu_prefixes=" << allocations.attempts
            << " gpu_prefixes=" << num_allocations << " upload_prefixes=4\n";
}

void TestDenseGpuBatchReadback(cutum::UBlockRegistry &registry,
                               const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0, -3, 0);
  const auto origin = coord * CHUNK_SIZE;
  // Alternating cutout materials expose every shared face. One isolated
  // stone touches a solid cutout and contributes four net rectangles.
  for (int n = 0; n < 2730; ++n)
  {
    const glm::ivec3 p(n % CHUNK_SIZE, (n / CHUNK_SIZE) % CHUNK_SIZE,
                       n / (CHUNK_SIZE * CHUNK_SIZE));
    world.SetBlock(origin + p, (p.x + p.y + p.z) % 2 ? kSolidCutout : kTransparentCutout);
  }
  world.SetBlock(origin + glm::ivec3(1, 0, 11), kStone);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto snapshot = ChunkMeshSnapshot::Capture(world, coord, 1);
  const auto oracle = UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog.get());
  Expect(oracle.size() == kMaxGpuRects, "independent CPU profile reaches the exact GPU rectangle limit");
  std::unordered_map<BlockId, size_t> expected;
  for (const auto &face : oracle)
    ++expected[face.Id];

  GpuGreedyEmitState state;
  {
    const ComputeBufferBindings<5> restore;
    Expect(EnsureGpuOpaqueEmit(state), "dense batch fixture initializes the GL programs");
  }
  std::vector<GreedyMeshBatch> batches;
  const auto build = [&](const ChunkMeshSnapshot &input) {
    return TryGpuOpaqueEmitToBatches(state, input, registry, coord, batches, catalog.get());
  };
  Expect(build(snapshot), "dense batch fixture prepares the owned GL stores");
  std::vector<GreedyMeshBatch>().swap(batches);
  const auto upper = GpuOpaqueBatchReadbackStorageUpper(kMaxGpuRects, expected.size());
  Expect(upper.supported && !upper.overflow &&
             !GpuOpaqueBatchReadbackStorageUpper(kMaxGpuRects + 1, expected.size()).supported,
         "desktop readback upper belongs to a valid rectangular result");
  observation::Counts measured;
  std::array<size_t, 4> read_live{};
  {
    GpuBatchStorageCalls calls;
    observation::Scope observe;
    Expect(build(snapshot) && calls.rect_count == kMaxGpuRects && calls.reads == 4 &&
               calls.dispatches == 3 && calls.allocations == 0,
           "driver emits the exact-limit fixture from warm stores");
    measured = observation::Snapshot();
    read_live = calls.read_live;
    const size_t vertices = 4 * kMaxGpuRects * sizeof(GreedyMeshVertex);
    Expect(calls.read_bytes == std::array<size_t, 4>{16, size_t(kGpuRectsSsboBytes),
               4 * kMaxGpuRects * 10 * sizeof(float), 6 * kMaxGpuRects * sizeof(uint32_t)} &&
               read_live[2] < calls.read_bytes[2] + calls.read_bytes[1] &&
               read_live[3] >= vertices + calls.read_bytes[3] &&
               read_live[3] < vertices + calls.read_bytes[3] + calls.read_bytes[2] / 2,
           "material and vertex readback arrays retire before the next readback stage");
    Expect(measured.peak <= upper.requested && measured.peak > read_live[3] &&
               batches.size() == expected.size() && batches.capacity() == batches.size(),
           "readback peak fits the named upper and output reserves exact slots");
    for (const auto &batch : batches)
    {
      const auto count = expected.at(batch.blockId);
      Expect(batch.vertices.size() == 4 * count && batch.indices.size() == 6 * count &&
                 batch.vertices.capacity() == batch.vertices.size() &&
                 batch.indices.capacity() == batch.indices.size(),
             "material group reserves exactly the independent geometry count");
      for (size_t n = 0; n < count; ++n)
      {
        const auto face = batch.vertices[4 * n].faceIndex;
        const bool forward = face == 0 || face == 1 || face == 4;
        const auto winding = forward ? std::array<uint32_t, 6>{0,1,2,0,2,3}
                                     : std::array<uint32_t, 6>{0,3,2,0,2,1};
        for (size_t i = 0; i < 6; ++i)
          Expect(batch.indices[6 * n + i] == 4 * n + winding[i],
                 "material-local indices preserve the actual face winding");
      }
    }
    std::vector<GreedyMeshBatch>().swap(batches);
    Expect(observation::Snapshot().live == 0, "dense output releases all CPU requests");
  }
  for (size_t prefix = 0; prefix < measured.attempts; ++prefix)
  {
    observation::Scope refused(prefix);
    bool caught = false;
    try { (void)build(snapshot); }
    catch (const std::bad_alloc &) { caught = true; }
    Expect(caught && batches.empty() && observation::Snapshot().live == 0,
           "every dense allocation refusal retires all work before returning");
  }
  {
    GpuBatchStorageCalls malformed;
    malformed.corrupt_index_read = 1;
    Expect(!build(snapshot) && batches.empty() && malformed.reads == 4,
           "an invalid GPU index does not deliver a partial material batch");
  }
  world.SetBlock(origin + glm::ivec3(5, 0, 11), kStone);
  const auto overflow = ChunkMeshSnapshot::Capture(world, coord, 2);
  Expect(UGreedyMesher::BuildChunkMesh(overflow, registry, catalog.get()).size() == kMaxGpuRects + 4,
         "independent CPU profile keeps every rectangle past the GPU limit");
  {
    GpuBatchStorageCalls refused;
    Expect(!build(overflow) && batches.empty() && refused.rect_count > kMaxGpuRects &&
               refused.dispatches == 2 && refused.reads == 1,
           "over-limit GPU result stops before any rectangle, vertex or index readback");
  }
  Expect(build(snapshot) && glGetError() == GL_NO_ERROR, "exact-limit mesh retries after every control");
  DestroyGpuOpaqueEmit(state);
  std::cout << "gpu_dense_readback rectangles=" << kMaxGpuRects << " materials=" << expected.size()
            << " cpu_peak=" << measured.peak << " upper=" << upper.requested
            << " output=" << measured.live << " prefixes=" << measured.attempts
            << " materials_read_live=" << read_live[1] << " vertices_read_live=" << read_live[2]
            << " indices_read_live=" << read_live[3] << " overflow_cpu_rectangles=" << kMaxGpuRects + 4 << '\n';
}

void TestGpuBatchDeliveryRetry(cutum::UBlockRegistry &registry,
                               const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  const glm::ivec3 coord(0, -3, 0), suffix(2, -3, 0), queued(4, -3, 0);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(3), kStone);
  world.SetBlock(suffix * CHUNK_SIZE + glm::ivec3(3), kStone);
  world.SetBlock(queued * CHUNK_SIZE + glm::ivec3(3), kStone);
  UGpuGreedyMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  Access::OpenAsyncBuilder(cache);
  const auto submit = [&](glm::ivec3 position) {
    cache.MarkDirty(position);
    return Access::ScheduleCpu(cache, Access::CaptureOwned(cache, world, position), registry) ==
        MeshEnqueueResult::Accepted && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5));
  };
  Expect(submit(coord), "original batch is captured and processed by the worker");
  Expect(Access::DrainCpuDeliveries(cache, world, registry) == 1 &&
             cache.HasDrawableGreedyMesh(coord), "first GPU batch is accepted as old visible geometry");
  const auto previous = cache.GetPublishCount(coord);
  const auto *prior = Access::SynchronousMeshVertices(cache, coord);
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4, 3, 3), kStone);
  Expect(submit(coord) && submit(suffix), "queue replacement and later batch in delivery order");
  Access::ParkCompletedCpuBatch(cache);
  Expect(Access::ReturnedCpuBatchSize(cache) == 2, "two real worker deliveries own pending snapshots");
  const auto *first = Access::ReturnedSnapshot(cache, 0);
  const auto *second = Access::ReturnedSnapshot(cache, 1);
  Expect(first && first->coord == coord && second && second->coord == suffix,
         "pending captures are the original worker payloads");
  Expect(submit(queued), "a third delivery stays in the worker ring during this batch");
  Access::DeliveryStorage during_refusal{};
  {
    GpuBatchStorageCalls refused;
    refused.delivery_cache = &cache;
    refused.refuse_after_read = 2;
    observation::Scope observe;
    Expect(Access::DrainCpuDeliveries(cache, world, registry) == 0 && refused.reads == 2 &&
               refused.delivery_observations == 1 && observation::Snapshot().refusals == 1 &&
               observation::Snapshot().live == 0,
           "readback allocation refusal returns control to the delivery owner");
    during_refusal = refused.deliveries[0];
  }
  Expect(during_refusal.active_index == 0 && during_refusal.local_count == 2 &&
             during_refusal.parked_count == 0 && during_refusal.slots.requested ==
                 2 * sizeof(MeshBuildResult) + NameStorageAlignmentSlack(2 * sizeof(MeshBuildResult)) &&
             during_refusal.current.requested >= sizeof(ChunkMeshSnapshot) &&
             during_refusal.suffix.requested >= sizeof(ChunkMeshSnapshot) &&
             during_refusal.ready_count == 1 && during_refusal.ready_credits == 1 &&
             during_refusal.ready_backing.requested >= sizeof(ChunkMeshSnapshot) &&
             during_refusal.inactive_count > 0 && during_refusal.inactive_backing.requested > 0,
         "current, later, worker-ready and inactive ring owners are visible at the actual readback");
  Expect(Access::ReturnedCpuBatchSize(cache) == 2 && Access::ReturnedSnapshot(cache, 0) == first &&
             Access::ReturnedSnapshot(cache, 1) == second && cache.GetPublishCount(coord) == previous &&
             Access::SynchronousMeshVertices(cache, coord) == prior,
         "allocation refusal preserves both input owners and previous visible backing");
  const auto parked = Access::InspectDelivery(cache);
  Expect(!parked.local_count && parked.parked_count == 2 &&
             parked.parked.requested == during_refusal.slots.requested +
                 during_refusal.current.requested + during_refusal.suffix.requested &&
             parked.ready_backing.requested == during_refusal.ready_backing.requested,
         "the same delivery backing follows the batch into the parked owner");
  Access::DeliveryStorage with_prefix{};
  {
    GpuBatchStorageCalls recovered;
    recovered.delivery_cache = &cache;
    Expect(Access::DrainCpuDeliveries(cache, world, registry) == 2 &&
               !Access::ReturnedCpuBatchSize(cache) && cache.GetPublishCount(coord) > previous &&
               cache.HasDrawableGreedyMesh(suffix) && recovered.delivery_observations == 2,
           "normal drain retries the same two inputs");
    with_prefix = recovered.deliveries[1];
  }
  Expect(with_prefix.active_index == 1 && with_prefix.local_count == 2 &&
             !with_prefix.prefix_payloads && with_prefix.prefix.requested > 0 &&
             with_prefix.prefix.requested < sizeof(ChunkMeshSnapshot) &&
             with_prefix.suffix.requested == 0 && with_prefix.ready_count == 1,
         "the consumed prefix retains its map backing and retires its geometry and credit before the next readback");
  Expect(Access::DrainCpuDeliveries(cache, world, registry) == 1 &&
             cache.HasDrawableGreedyMesh(queued), "the remaining worker result reaches the normal drain");
  const auto empty = Access::InspectDelivery(cache);
  Expect(!empty.ready_count && empty.inactive_count == during_refusal.inactive_count + 1 &&
             empty.inactive_backing.requested > during_refusal.inactive_backing.requested,
         "the emptied worker ring retains its constructed map backing");
  std::cout << "gpu_readback_delivery_retry preserved_prior=1 retained_snapshots=2 recovered=2"
            << " local_slots=" << during_refusal.slots.requested
            << " suffix=" << during_refusal.suffix.requested
            << " ready_backing=" << during_refusal.ready_backing.requested
            << " inactive_slots=" << during_refusal.inactive_count
            << " inactive_backing=" << during_refusal.inactive_backing.requested
            << " parked=" << parked.parked.requested << " prefix=" << with_prefix.prefix.requested << '\n';
}

struct GpuFallbackDeliveryReceipt
{
  explicit GpuFallbackDeliveryReceipt(const cutum::MeshBuildResult &result)
      : snapshot(result.PendingSnapshot.get()), catalog(result.InputCatalog.get()),
        geometry_catalog(result.GeometryInputs.catalog.get()), credit(result.ResultCredit.get()),
        retry(result.RetryAllowed.get()), stamps(Identity(result))
  {
    Expect(snapshot && catalog && catalog == geometry_catalog && credit && credit->Held() &&
               retry && retry->load() && result.GpuExtractPending &&
               result.batches.capacity() == 0,
           "the worker transfers a deferred snapshot and pinned catalog with a live result credit");
    std::memcpy(bytes.data(), snapshot, bytes.size());
  }

  bool Matches(const cutum::MeshBuildResult &result) const
  {
    return result.PendingSnapshot.get() == snapshot && result.InputCatalog.get() == catalog &&
           result.GeometryInputs.catalog.get() == geometry_catalog &&
           result.ResultCredit.get() == credit && credit->Held() &&
           result.RetryAllowed.get() == retry && retry->load() &&
           result.coord == snapshot->coord && result.GpuExtractPending && result.batches.capacity() == 0 &&
           result.ProvisionalLightPreview == snapshot->provisionalLightPreview &&
           Identity(result) == stamps && std::memcmp(bytes.data(), snapshot, bytes.size()) == 0;
  }

  const cutum::ChunkMeshSnapshot *snapshot;
  const cutum::BlockDefinitionCatalog *catalog;
  const cutum::BlockDefinitionCatalog *geometry_catalog;
  const cutum::UPipelineCreditGuard *credit;
  const std::atomic<bool> *retry;

private:
  using Stamps = std::array<uint64_t, 7>;
  static Stamps Identity(const cutum::MeshBuildResult &result)
  {
    return {result.jobId, result.submitEpoch, result.sourceRevision, result.sourceWorldEpoch,
            result.sourceCaptureGeneration, result.stageTrace.job_id, result.stageTrace.world_epoch};
  }

  Stamps stamps;
  std::array<unsigned char, sizeof(cutum::ChunkMeshSnapshot)> bytes;
};

void TestGpuCacheFallbackDelivery(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  const gpu_legacy_face_fixture::MaskEnvironment mask_environment;
  gpu_legacy_face_fixture::MaskEnvironment::Set("0");
  const glm::ivec3 coord(0, -3, 0), suffix(2, -3, 0);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(3), kStone);
  world.SetBlock(suffix * CHUNK_SIZE + glm::ivec3(3), kStone);
  UGpuGreedyMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  Access::OpenAsyncBuilder(cache);
  const auto submit = [&](glm::ivec3 position) {
    cache.MarkDirty(position);
    return Access::ScheduleCpu(cache, Access::CaptureOwned(cache, world, position), registry) ==
        MeshEnqueueResult::Accepted && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5));
  };

  Expect(submit(coord), "worker builds the initial deferred GPU delivery");
  {
    GpuBatchStorageCalls initial;
    Expect(Access::DrainCpuDeliveries(cache, world, registry) == 1 &&
               cache.HasDrawableGreedyMesh(coord) && initial.uploads == 4 &&
               initial.dispatches == 3 && initial.reads == 4,
           "initial publication warms the actual GPU batch path and installs previous geometry");
  }
  const auto previous = cache.GetPublishCount(coord);
  const auto &prior_batches = Access::PublishedBatchesAt(cache, coord);
  Expect(prior_batches.size() == 1 && prior_batches.front().vertices.size() == 24 &&
             prior_batches.front().indices.size() == 36,
         "the previous publication owns one complete stone cube");
  const auto *prior = prior_batches.data();
  const auto *prior_vertices = prior->vertices.data();
  const auto *prior_indices = prior->indices.data();
  std::array<unsigned char, 24 * sizeof(GreedyMeshVertex)> old_vertices;
  std::array<unsigned char, 36 * sizeof(uint32_t)> old_indices;
  std::memcpy(old_vertices.data(), prior_vertices, old_vertices.size());
  std::memcpy(old_indices.data(), prior_indices, old_indices.size());
  const auto baseline_credits = UPipelineAdmission::Get().ResultPendingBytes();

  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kTransparentCutout);
  Expect(submit(coord) && submit(suffix), "real worker creates replacement and suffix deliveries");
  Access::ParkCompletedCpuBatch(cache);
  Expect(Access::ReturnedCpuBatchSize(cache) == 2, "the first and second worker results are parked");
  const auto *head = &Access::ReturnedResultAt(cache, 0);
  const auto *tail = &Access::ReturnedResultAt(cache, 1);
  const GpuFallbackDeliveryReceipt first(*head), second(*tail);
  const auto revision = head->sourceRevision;
  const auto suffix_revision = tail->sourceRevision;
  const bool provisional_light_preview = first.snapshot->provisionalLightPreview;
  const auto pending_credits = UPipelineAdmission::Get().ResultPendingBytes();
  Expect(first.snapshot->coord == coord && second.snapshot->coord == suffix &&
             head->jobId != 0 && tail->jobId != 0 && head->jobId != tail->jobId &&
             head->ProvisionalLightPreview == provisional_light_preview &&
             pending_credits > baseline_credits,
         "the worker preserves delivery identities, result credits and the capture's preview flag");

  size_t extract_attempts{}, batch_attempts{};
  std::vector<GreedyMeshBatch> expected;
  {
    const auto logical_extractions = backend.GetComputeDispatchCount();
    observation::Scope observe;
    {
      const auto quads = backend.BuildChunkMesh(*first.snapshot, registry, first.catalog);
      extract_attempts = observation::Snapshot().attempts;
      const auto num_faces = [&](BlockId id) {
        return std::count_if(quads.begin(), quads.end(), [id](const auto &q) { return q.Id == id; });
      };
      Expect(quads.size() == 12 && num_faces(kStone) == 6 && num_faces(kTransparentCutout) == 6 &&
                 backend.GetComputeDispatchCount() == logical_extractions + 1 &&
                 UGpuGreedyMesher::ConsumeMaskReadbackCount() == 0,
             "the same snapshot produces 12 CPU faces without a mask readback");
    }
    Expect(extract_attempts > 0 && observation::Snapshot().blocks == 0,
           "measure the CPU extraction allocation attempts to their final release");
  }
  {
    const auto quads = backend.BuildChunkMesh(*first.snapshot, registry, first.catalog);
    {
      observation::Scope observe;
      {
        std::vector<GreedyMeshBatch> batches;
        Expect(BuildGreedyFaceBatches(quads, registry, coord, batches, first.catalog),
               "the pinned-catalog conversion produces both material groups");
        batch_attempts = observation::Snapshot().attempts;
      }
      Expect(batch_attempts > 0 && observation::Snapshot().blocks == 0,
             "measure the conversion allocations without counting its retained input");
    }
    Expect(BuildGreedyFaceBatches(quads, registry, coord, expected, first.catalog) && expected.size() == 2,
           "produce the geometry and material comparison for the eventual publication");
    // ApplyMeshResult marks vertices from the capture's provisional-light state.
    for (auto &batch : expected)
      for (auto &vertex : batch.vertices)
        vertex.lightPreview = provisional_light_preview ? 1.0f : 0.0f;
  }

  for (size_t prefix = 0; prefix < extract_attempts + batch_attempts; ++prefix)
  {
    const auto logical_extractions = backend.GetComputeDispatchCount();
    {
      GpuBatchStorageCalls refuse(0, 4);
      refuse.cpu_refuse_after_last_upload = prefix;
      observation::Scope observe;
      const auto consumed = Access::DrainCpuDeliveries(cache, world, registry, 1);
      const auto observed = observation::Snapshot();
      Expect(consumed == 0 && refuse.allocations == 0 && refuse.uploads == 4 &&
                 refuse.dispatches == 0 && refuse.reads == 0 &&
                 refuse.attempts_at_refused_upload != SIZE_MAX &&
                 observed.attempts == refuse.attempts_at_refused_upload + prefix + 1 &&
                 observed.refusals == 1 && observed.live == 0 && observed.blocks == 0 &&
                 backend.GetComputeDispatchCount() == logical_extractions + 1 &&
                 UGpuGreedyMesher::ConsumeMaskReadbackCount() == 0 && glGetError() == GL_NO_ERROR,
             "one actual fallback allocation is refused after the last GPU upload is rejected");
    }
    Expect(Access::ReturnedCpuBatchSize(cache) == 2 && &Access::ReturnedResultAt(cache, 0) == head &&
               &Access::ReturnedResultAt(cache, 1) == tail && first.Matches(*head) && second.Matches(*tail) &&
               Access::TracksSource(cache, coord, revision) &&
               Access::TracksSource(cache, suffix, suffix_revision) &&
               UPipelineAdmission::Get().ResultPendingBytes() == pending_credits,
           "the refusal preserves both result headers, input bytes, catalog, credit and retry owners");
    const auto &published = Access::PublishedBatchesAt(cache, coord);
    Expect(cache.GetPublishCount(coord) == previous && cache.HasDrawableGreedyMesh(coord) &&
               cache.GetPublishCount(suffix) == 0 && published.size() == 1 && published.data() == prior &&
               prior->vertices.size() == 24 && prior->indices.size() == 36 &&
               prior->vertices.data() == prior_vertices && prior->indices.data() == prior_indices &&
               std::memcmp(old_vertices.data(), prior_vertices, old_vertices.size()) == 0 &&
               std::memcmp(old_indices.data(), prior_indices, old_indices.size()) == 0,
           "the refusal leaves old drawable geometry and its publication count intact");
  }

  std::cout << "gpu_cache_fallback_prefixes extract=" << extract_attempts
            << " batch=" << batch_attempts << " preserved_inputs=2 preserved_prior=1\n";
  {
    const auto logical_extractions = backend.GetComputeDispatchCount();
    GpuBatchStorageCalls fallback(0, 4);
    Expect(Access::DrainCpuDeliveries(cache, world, registry, 1) == 1 &&
               fallback.allocations == 0 && fallback.uploads == 4 && fallback.reads == 0 &&
               fallback.dispatches == 0 && backend.GetComputeDispatchCount() == logical_extractions + 1 &&
               UGpuGreedyMesher::ConsumeMaskReadbackCount() == 0 && glGetError() == GL_NO_ERROR,
           "the same delivery now completes the same CPU fallback through the cache");
  }
  const auto &recovered = Access::PublishedBatchesAt(cache, coord);
  Expect(cache.GetPublishCount(coord) == previous + 1 && cache.HasDrawableGreedyMesh(coord) &&
             !Access::TracksSource(cache, coord, revision) && recovered.size() == 2 &&
             recovered.capacity() == 2,
         "normal retry replaces the previous draw in one publication and retires the head owner");
  constexpr std::pair<const char *, float GreedyMeshVertex::*> attributes[] = {
      {"px", &GreedyMeshVertex::px}, {"py", &GreedyMeshVertex::py}, {"pz", &GreedyMeshVertex::pz},
      {"faceIndex", &GreedyMeshVertex::faceIndex}, {"u", &GreedyMeshVertex::u}, {"v", &GreedyMeshVertex::v},
      {"skyLight", &GreedyMeshVertex::skyLight}, {"blockLight", &GreedyMeshVertex::blockLight},
      {"wetness", &GreedyMeshVertex::wetness}, {"lightPreview", &GreedyMeshVertex::lightPreview}};
  bool streams_match = true;
  for (const auto &reference : expected)
  {
    const auto batch = std::find_if(recovered.begin(), recovered.end(),
                                    [&](const auto &item) { return item.blockId == reference.blockId; });
    if (batch == recovered.end())
    {
      std::cerr << "gpu_cache_fallback_material missing_id=" << reference.blockId << '\n';
      streams_match = false;
      continue;
    }
    const bool cutout = reference.blockId == kTransparentCutout;
    const auto indices = std::mismatch(batch->indices.begin(), batch->indices.end(),
                                       reference.indices.begin(), reference.indices.end());
    const auto vertices = std::mismatch(batch->vertices.begin(), batch->vertices.end(),
                                        reference.vertices.begin(), reference.vertices.end(),
                                        [&](const auto &a, const auto &b)
    {
      for (const auto &attribute : attributes)
        if ((a.*attribute.second) != (b.*attribute.second))
          return false;
      return true;
    });
    const bool indices_match = indices.first == batch->indices.end() &&
                               indices.second == reference.indices.end();
    const bool vertices_match = vertices.first == batch->vertices.end() &&
                                vertices.second == reference.vertices.end();
    const bool material_matches = (cutout || reference.blockId == kStone) &&
                                  batch->Transparent == cutout && batch->AlphaCutout == cutout;
    const bool storage_matches = batch->vertices.size() == 24 && batch->vertices.capacity() == 24 &&
                                 batch->indices.size() == 36 && batch->indices.capacity() == 36;
    std::cout << "gpu_cache_fallback_material id=" << reference.blockId
              << " vertices=" << batch->vertices.size() << '/' << batch->vertices.capacity()
              << " reference_vertices=" << reference.vertices.size() << '/' << reference.vertices.capacity()
              << " indices=" << batch->indices.size() << '/' << batch->indices.capacity()
              << " reference_indices=" << reference.indices.size() << '/' << reference.indices.capacity()
              << " transparent=" << batch->Transparent << " cutout=" << batch->AlphaCutout
              << " expected_flags=" << cutout << " capture_provisional_preview=" << provisional_light_preview
              << " material_matches=" << material_matches << " storage_matches=" << storage_matches
              << " indices_match=" << indices_match << " vertices_match=" << vertices_match << '\n';
    if (indices.first != batch->indices.end() && indices.second != reference.indices.end())
      std::cout << "gpu_cache_fallback_first_index id=" << reference.blockId
                << " index=" << indices.first - batch->indices.begin()
                << " actual=" << *indices.first << " expected=" << *indices.second << '\n';
    if (vertices.first != batch->vertices.end() && vertices.second != reference.vertices.end())
    {
      for (const auto &[name, member] : attributes)
        if ((*vertices.first).*member != (*vertices.second).*member)
          std::cout << "gpu_cache_fallback_first_vertex id=" << reference.blockId
                    << " vertex=" << vertices.first - batch->vertices.begin() << " attr=" << name
                    << " actual=" << (*vertices.first).*member
                    << " expected=" << (*vertices.second).*member << '\n';
    }
    streams_match &= material_matches && storage_matches && indices_match && vertices_match;
  }
  Expect(streams_match, "published opaque and cutout streams have exact capacity, indices and vertex attributes");
  const auto suffix_credits = UPipelineAdmission::Get().ResultPendingBytes();
  Expect(Access::ReturnedCpuBatchSize(cache) == 1 && second.Matches(Access::ReturnedResultAt(cache, 0)) &&
             Access::TracksSource(cache, suffix, suffix_revision) && cache.GetPublishCount(suffix) == 0 &&
             suffix_credits > baseline_credits && suffix_credits < pending_credits,
         "head publication leaves the original suffix owner pending with its credit");
  Expect(Access::DrainCpuDeliveries(cache, world, registry, 1) == 1 &&
             Access::ReturnedCpuBatchSize(cache) == 0 && cache.GetPublishCount(suffix) == 1 &&
             cache.HasDrawableGreedyMesh(suffix) &&
             UPipelineAdmission::Get().ResultPendingBytes() == baseline_credits,
         "the ordinary drain independently publishes the suffix and releases its credit");
  std::cout << "gpu_cache_fallback_delivery extract_prefixes=" << extract_attempts
            << " batch_prefixes=" << batch_attempts << " input_owners=2 preserved_prior=1"
            << " published_faces=12 materials=2 per_material_vertices=24 per_material_indices=36"
            << " head_publications=1 suffix_publications=1"
            << " pending_credit_bytes=" << pending_credits - baseline_credits
            << " suffix_credit_bytes=" << suffix_credits - baseline_credits << '\n';
}
} // namespace
#endif

static void
TestPhysicalGeometryCapture(cutum::UBlockRegistry &registry,
                            const cutum::UBlockDefinitionStorage *definitions,
                            bool use_gpu = false)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.GetChunkManager().EnsureChunk({1, 1, 1});
  for (int z = 4; z <= 11; ++z)
    for (int x = 4; x <= 11; ++x)
      world.SetBlock({x, 4, z}, kStone);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto capture = [&](MeshLightInputs policy)
  {
    return ChunkMeshSnapshot::Capture(world, root, 7, nullptr, nullptr, policy);
  };
  auto physical = capture(MeshLightInputs::PhysicalField);
  const auto baked = capture(MeshLightInputs::Baked);
  Expect(physical.lightInputs == MeshLightInputs::PhysicalField &&
             !physical.renderLight && !physical.certifiedPaddedLight &&
             physical.openSkyAbsentMask == 0 &&
             std::all_of(physical.paddedLight.begin(),
                         physical.paddedLight.end(),
                         [](uint8_t value) { return value == 0; }),
         "physical geometry capture owns no baked halo or field proof");
  for (size_t n = 0; n < physical.inputStamps.size(); ++n)
    Expect(!physical.inputStamps[n].readsLight &&
               physical.inputStamps[n].readsContent == (n < 7) &&
               physical.inputStamps[n].light == 0 &&
               physical.inputStamps[n].lightIncarnation == 0,
           "physical geometry capture stamps only its seven geometric inputs");
  const auto canonical = [](const std::vector<GreedyQuad> &quads)
  {
    std::vector<std::array<int, 11>> keys;
    for (const auto &q : quads)
      keys.push_back({q.axis, q.faceSign, q.slice, q.u, q.v, q.width, q.height,
                      q.Id, q.FluidPacked, q.FluidSurface, q.LightPacked});
    std::sort(keys.begin(), keys.end());
    return keys;
  };
  // Waterlogged plants must preserve the same exposed faces, merge boundaries
  // and packed fluid levels for both kinds of mesh lighting.
  if (!use_gpu)
  {
    UBlockWorld mixed;
    mixed.SetFluidDefinitions(definitions);
    mixed.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    constexpr BlockId ids[] = {kStone, kSolidGlass, kWater, kSolidCutout,
                               kTransparentCutout, kTallGrass, kCubeLiquid,
                               kSolidCross, kCutoutLeaves, BLOCK_AIR};
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int y = 0; y < CHUNK_SIZE; ++y)
        for (int x = 0; x < CHUNK_SIZE; ++x)
        {
          const glm::ivec3 pos(x, y, z);
          const auto id = y < 5 ? kStone : y < 11 ? kWater :
                          ids[(x + 3 * z + 7 * y) % std::size(ids)];
          mixed.SetBlock(pos, id);
          if (id == kTallGrass)
            mixed.SetFluidState(pos, FluidCellState::Source().WithKind(FluidKind::Water));
        }
    for (const auto policy : {MeshLightInputs::PhysicalField, MeshLightInputs::Baked})
    {
      const auto input = ChunkMeshSnapshot::Capture(mixed, root, 11, nullptr, nullptr, policy);
      Expect(registry.IsFluidPermeable(kTallGrass) &&
                 std::any_of(input.fluid_packed.begin(), input.fluid_packed.end(),
                             [](uint8_t v) { return FluidCellHasActiveFluid(v); }),
             "mixed section has a fluid-bearing permeable material");
      const auto expected = UGreedyMesher::BuildChunkMesh(input, registry, nullptr);
      const auto build = [&]() { return UGreedyMesher::BuildChunkMesh(input, registry, catalog.get()); };
      Expect(!expected.empty() && canonical(build()) == canonical(expected),
             "mixed face materials match uncached geometry, fluids and light");
      if (std::getenv("CUBA_TEST_TIME_MESH_MATERIALS"))
      {
        std::cout << "ordered_wet_faces=" << static_cast<int>(policy);
        for (const auto &q : build())
          std::cout << ' ' << q.axis << ',' << q.faceSign << ',' << q.slice << ','
                    << q.u << ',' << q.v << ',' << q.width << ',' << q.height << ','
                    << q.Id << ',' << int(q.FluidPacked) << ',' << int(q.FluidSurface)
                    << ',' << int(q.LightPacked);
        std::cout << std::endl;
      }
      if (policy == MeshLightInputs::PhysicalField && std::getenv("CUBA_TEST_TIME_MESH_MATERIALS"))
        for (int sample = 0; sample < 5; ++sample)
        {
          const auto start = std::chrono::steady_clock::now();
          for (int i = 0; i < 24; ++i)
            Expect(build().size() == expected.size(), "stable mixed mesh size");
          const auto elapsed = std::chrono::steady_clock::now() - start;
          std::cout << "mesh_materials_24_us="
                    << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                    << std::endl;
        }
    }
  }
  const auto before =
      UGreedyMesher::BuildChunkMesh(physical, registry, catalog.get());
  Expect(before.size() == 6, "physical slab has six merged geometric surfaces");
  auto *chunk = world.GetChunkManager().GetChunk(root);
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        chunk->SetLightLocal({x, y, z}, (x + z) % 2 ? 15 : 2, y % 3);
  auto changed = capture(MeshLightInputs::PhysicalField);
  Expect(
      physical.InputsStillValid(world) && !baked.InputsStillValid(world) &&
          canonical(UGreedyMesher::BuildChunkMesh(
              changed, registry, catalog.get())) == canonical(before),
      "light mutation preserves physical geometry validity and merge layout");
  const auto changed_baked = capture(MeshLightInputs::Baked);
  Expect(UGreedyMesher::BuildChunkMesh(changed_baked, registry, catalog.get())
                 .size() > before.size(),
         "baked compatibility reader still splits faces by light");
  world.GetChunkManager().GetChunk({1, 1, 1})->SetLightLocal({0, 0, 0}, 0, 14);
  Expect(physical.InputsStillValid(world) &&
             !changed_baked.InputsStillValid(world),
         "diagonal field changes do not invalidate physical geometry");
  changed.light_packed.fill(255);
  changed.paddedLight.fill(255);
  changed.openSkyAbsentMask = ~uint32_t{0};
  Expect(canonical(UGreedyMesher::BuildChunkMesh(
             changed, registry, catalog.get())) == canonical(before) &&
             canonical(MergeOpaqueQuadsStrict(ExtractOpaqueFacesCpu(
                 changed, registry))) == canonical(before),
         "physical CPU and GPU-host merges ignore all historical baked bytes");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  if (use_gpu)
  {
    TestGpuBatchStorage(changed, registry, catalog.get());
    TestDenseGpuBatchReadback(registry, definitions);
    TestGpuBatchDeliveryRetry(registry, definitions);
    UGpuGreedyMesher gpu;
    std::vector<GreedyMeshBatch> batches;
    Expect(gpu.TryExtractOpaqueToBatches(changed, registry, root, batches,
                                         false, true, catalog.get()),
           "physical geometry exercises actual GPU greedy vertex emission");
    size_t indices = 0;
    for (const auto &batch : batches)
    {
      indices += batch.indices.size();
      for (const auto &vertex : batch.vertices)
        Expect(vertex.skyLight == 0 && vertex.blockLight == 0,
               "physical GPU vertex emission does not bake historical light");
    }
    Expect(indices == 36,
           "physical GPU vertex emitter preserves six rectangles");
    UGpuMeshPipeline pipeline;
    Expect(pipeline.Init(1),
           "physical geometry initializes actual packed pipeline");
    const int slot = pipeline.GetAllocator().AllocateStagingSlot(false);
    UGpuMeshPipeline::GpuApplyTicket ticket;
    Expect(slot >= 0 && pipeline.KickComputePasses(changed, registry, root,
                                                   slot, ticket, catalog.get()),
           "physical geometry dispatches actual packed compute");
    glFinish();
    Expect(pipeline.TryCompleteCountersAndEmit(ticket, registry, 0) ==
               UGpuMeshPipeline::GpuFinishStatus::Ready,
           "physical packed counters and emission complete");
    glFinish();
    uint32_t count = 0;
    bool dark = false, lit = false;
    std::vector<GpuBlockDrawRange> ranges;
    Expect(
        pipeline.TryFinishComputePasses(ticket, registry, count, &ranges, &dark,
                                        &lit, 0) ==
                UGpuMeshPipeline::GpuFinishStatus::Ready &&
            count == 6 && !lit,
        "physical packed geometry ignores historical center and padded light");
    pipeline.GetAllocator().ReleaseStagingSlot(ticket.slotKey);
    Expect(glGetError() == GL_NO_ERROR,
           "physical geometry GPU paths have no GL errors");
  }
#else
  (void)use_gpu;
#endif
  world.SetBlock({5, 5, 5}, kStone);
  Expect(!physical.InputsStillValid(world),
         "physical geometry rejects real content edits");
  const auto current = capture(MeshLightInputs::PhysicalField);
  auto profile = world.GetVerticalProfile();
  ++profile.SeaLevelY;
  world.SetVerticalProfile(profile);
  Expect(!current.InputsStillValid(world),
         "physical geometry rejects profile identity changes");
  UBlockWorld seam;
  seam.SetFluidDefinitions(definitions);
  seam.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  seam.SetBlock({15, 8, 8}, kStone);
  seam.SetBlock({16, 8, 8}, kStone);
  const auto ordinary = ChunkMeshSnapshot::Capture(
      seam, root, 7, nullptr, nullptr, MeshLightInputs::PhysicalField);
  const auto hidden_peer = ChunkMeshSnapshot::Capture(
      seam, root, 7, +[](void *, glm::ivec3) { return false; }, nullptr,
      MeshLightInputs::PhysicalField);
  Expect(canonical(UGreedyMesher::BuildChunkMesh(ordinary, registry,
                                                 catalog.get())) ==
                 canonical(UGreedyMesher::BuildChunkMesh(hidden_peer, registry,
                                                         catalog.get())) &&
             UGreedyMesher::BuildChunkMesh(hidden_peer, registry, catalog.get())
                     .size() == 5,
         "physical geometry depends on stored neighbor content rather than "
         "peer visibility");
}

static void
TestSecondPlaneGeometryParity(cutum::UBlockRegistry &registry,
                              const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  int mismatches = 0;
  for (int axis = 0; axis < 3; ++axis)
    for (int sign : {-1, 1})
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      const glm::ivec3 coord(0, -3, 0);
      const auto origin = coord * CHUNK_SIZE;
      glm::ivec3 local(8), direction(0);
      local[axis] = sign < 0 ? 0 : CHUNK_SIZE - 1;
      direction[axis] = sign;
      const auto pos = origin + local;
      const auto beyond = pos + 2 * direction;
      world.SetBlock(pos, kStone);
      world.SetBlock(pos + direction, kSolidGlass);
      world.SetBlock(beyond, kStone);
      const auto catalog = registry.GetDefinitionsCatalogSnapshot();
      const auto face_count = [&](const std::vector<GreedyQuad> &quads)
      {
        return std::count_if(quads.begin(), quads.end(),
                             [&](const GreedyQuad &q)
                             {
                               return q.Id == kStone && q.axis == axis &&
                                      q.faceSign == sign &&
                                      q.slice == local[axis];
                             });
      };
      const auto live =
          UGreedyMesher::BuildChunkMesh(world, coord, registry, catalog.get());
      Expect(face_count(live) == 1,
             "live mesher emits thin-wall face against backed solid glass");
      const auto snapshot = ChunkMeshSnapshot::Capture(world, coord, 0);
      const auto captured =
          UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog.get());
      if (face_count(captured) != face_count(live))
      {
        ++mismatches;
        std::cerr << "second-plane face mismatch axis=" << axis
                  << " sign=" << sign << " live=" << face_count(live)
                  << " snapshot=" << face_count(captured) << '\n';
        continue;
      }
      Expect(snapshot.GetBlock(beyond) == kStone &&
                 snapshot.GetBlockIgnoringOverlay(beyond) == kStone,
             "both snapshot geometry readers expose the captured second plane");
      Expect(snapshot.InputsStillValid(world),
             "unmodified second-plane snapshot is current");
      auto overlay = snapshot;
      BoundaryOverlaySetMissingFaces(
          overlay.boundaryOverlay,
          static_cast<uint8_t>(1u << (axis * 2 + (sign > 0 ? 1 : 0))));
      Expect(overlay.GetBlock(beyond) == BLOCK_AIR &&
                 overlay.GetBlockIgnoringOverlay(beyond) == kStone,
             "second-plane geometry respects the same face overlay as its "
             "adjacent plane");
      auto edge = beyond;
      edge[(axis + 1) % 3] = origin[(axis + 1) % 3] - 1;
      Expect(
          snapshot.GetBlockIgnoringOverlay(edge) == BLOCK_AIR &&
              snapshot.GetBlockIgnoringOverlay(pos + 3 * direction) ==
                  BLOCK_AIR,
          "axial second-plane access never wraps edges or farther coordinates");
      world.SetBlock(beyond, BLOCK_AIR);
      Expect(snapshot.GetBlock(beyond) == kStone &&
                 !snapshot.InputsStillValid(world),
             "second-plane edit invalidates provenance without changing "
             "retained bytes");
      const auto opened = ChunkMeshSnapshot::Capture(world, coord, 1);
      Expect(
          face_count(UGreedyMesher::BuildChunkMesh(world, coord, registry,
                                                   catalog.get())) == 1 &&
              face_count(UGreedyMesher::BuildChunkMesh(opened, registry,
                                                       catalog.get())) == 1,
          "opening behind glass preserves the opaque surface in both readers");
    }
  Expect(mismatches == 0, "all six section seams preserve the live mesher "
                          "second-plane face decision");
}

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

static void TestOldGpuNewGpuOwner(cutum::UBlockRegistry &,
                                  const cutum::UBlockDefinitionStorage *);
static void TestOldGpuNewCpuOwner(cutum::UBlockRegistry &,
                                  const cutum::UBlockDefinitionStorage *,
                                  bool settings_switch = false);

static void
TestDenseCutoutFallback(cutum::GpuGreedyEmitState &state,
                        cutum::UBlockRegistry &registry,
                        const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0, -3, 0);
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(x, y, z),
                       (x + y + z) % 2 ? kSolidCutout : kTransparentCutout);
  const auto snapshot = ChunkMeshSnapshot::Capture(world, coord, 1);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  std::vector<GreedyMeshBatch> batches;
  Expect(!TryGpuOpaqueEmitToBatches(state, snapshot, registry, coord, batches,
                                    catalog.get()) &&
             batches.empty(),
         "dense cutout GPU rectangle overflow is rejected without partial "
         "geometry");
  const auto complete =
      UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog.get());
  Expect(complete.size() == CHUNK_VOLUME * 6u,
         "CPU route preserves all 24576 checkerboard cutout faces after "
         "bounded GPU rejection");
  Expect(glGetError() == GL_NO_ERROR,
         "dense cutout rejection does not issue invalid GL operations");

  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto light =
      UChunkRelightSnapshot::CaptureSections(world, spec, {coord})
          .Compute(registry);
  Expect(light.inputs_complete && light.chunks.size() == 1,
         "dense packed recovery has independent physical light inputs");
  world.GetChunkManager().GetChunk(coord)->ReplaceComputedLightVolume(
      *light.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(light, catalog) == 1,
         "dense recovery installs current physical proof");
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    cache.GetCaptureStore().WorldEpoch(),
                    chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(
      coord, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
      chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  const auto current =
      ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, coord);
  Expect(current.certifiedPaddedLight,
         "packed overflow input carries a certified physical volume");
  ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, current, registry);
  const auto held_slots = ChunkMeshCaptureAdmissionTestAccess::HoldAllPackedSlots(cache);
  ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
  const bool slot_refusal_retained = held_slots.size() == 2 &&
      cache.GetPendingGpuAppliesCount() == 1 && cache.IsPendingGpuQueued(coord) &&
      cache.IsGpuExtractInFlight(coord) && cache.HasInflightMeshBuild(coord) &&
      cache.GetPublishCount(coord) == 0 &&
      ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 0;
  Expect(slot_refusal_retained,
         "staging slot refusal preserves queued snapshot and exact active owner");
  ChunkMeshCaptureAdmissionTestAccess::ReleaseHeldPackedSlots(cache, held_slots);
  std::cout << "gpu_slot_refusal retained=" << slot_refusal_retained << '\n';

  for (int i = 0; i < 8 && cache.GetPendingGpuAppliesCount(); ++i)
  {
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  Expect(cache.GetPendingGpuAppliesCount() == 0 && cache.HasPendingDirty(),
         "actual packed overflow terminates with a recovery obligation");
  Expect(
      ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
      "failed actual GPU ticket releases its staging slot even when invalid");
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
             cache, world, coord, cache.GetChunkMeshRevision(coord))
             .has_value(),
         "overflow recovery can recapture current authoritative inputs");
  const auto retry =
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
  Expect(retry.Scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "overflow retry is submitted to the actual bounded worker queue");
  cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
  std::cout << "packed recovery drawable=" << cache.HasDrawableGreedyMesh(coord)
            << " vertices=" << cache.GetGreedyVertexCount()
            << " dirty=" << cache.HasPendingDirty()
            << " pending=" << cache.GetPendingGpuAppliesCount()
            << " eligibility=" << backend.eligibility_calls << '\n';
  Expect(cache.HasDrawableGreedyMesh(coord) &&
             cache.GetGreedyVertexCount() == CHUNK_VOLUME * 6u * 4u &&
             !cache.HasPendingDirty() &&
             cache.GetPendingGpuAppliesCount() == 0 &&
             backend.eligibility_calls == 0,
         "failed packed section recovers all faces on CPU without GPU retry");
  const auto published = cache.GetPublishCount(coord);
  ChunkMeshCaptureAdmissionTestAccess::QueuePacked(
      cache,
      ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, coord),
      registry);
  for (int i = 0; i < 8 && cache.GetPendingGpuAppliesCount(); ++i)
  {
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  Expect(cache.GetPendingGpuAppliesCount() == 0 &&
             cache.GetPublishCount(coord) == published &&
             cache.GetGreedyVertexCount() == CHUNK_VOLUME * 6u * 4u &&
             cache.HasDrawableGreedyMesh(coord) && cache.HasPendingDirty() &&
             ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
         "another actual packed overflow retains the complete drawable "
         "predecessor");
  cache.RemoveChunk(coord);
  Expect(!ChunkMeshCaptureAdmissionTestAccess::HasCpuRecovery(cache, coord),
         "eviction clears recovery routing instead of retaining coordinates");
  for (int i = 0; i < UGpuMeshPipeline::kReadbackRing + 4; ++i)
  {
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(
        cache,
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, coord),
        registry);
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    Expect(cache.GetPendingGpuAppliesCount() == 1 &&
               ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 1,
           "eviction fixture holds a real dispatched staging/readback ticket");
    cache.RemoveChunk(coord);
    Expect(
        cache.GetPendingGpuAppliesCount() == 0 &&
            ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
        "repeated in-flight eviction releases staging and bounded PBO leases");
  }
  glFinish();
  Expect(glGetError() == GL_NO_ERROR,
         "packed overflow and CPU recovery issue no invalid GL operations");
}

static void TestGpuPendingByteAdmission(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool exact = false)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  const auto baseline = credits.GpuPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetBlock({8, 8, 8}, kStone);
  const glm::ivec3 root(0);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(root, 4, 1);
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  const auto slots = exact ? UGpuMeshPipeline::kDefaultMaxSlots : 2u;
  const auto initial = credits.ReadReservations();
  constexpr auto packet = sizeof(Access::PackedRangePending(cache));
  constexpr auto staging = UGpuMeshSlotAllocator::kBytesPerSlot;
  constexpr auto minimum = packet + staging;
  Access::InitPacked(cache, slots);
  const auto inspect = [&] {
    TerrainGpuBufferCensus census;
    cache.GetGpuMeshPipeline()->InspectGpuBuffers(census);
    const auto snapshot = census.Read();
    const auto &pool = snapshot.roles[static_cast<size_t>(TerrainGpuBufferRole::PackedPool)];
    const auto &reads = snapshot.roles[static_cast<size_t>(TerrainGpuBufferRole::PackedReadback)];
    Expect(snapshot.contextAvailable && !snapshot.failedQueries && !snapshot.overflow &&
               pool.objects == 2 && pool.bytes == slots * (staging + sizeof(DrawIndirectCmd)) &&
               reads.objects == 2 * UGpuMeshPipeline::kReadbackRing &&
               reads.bytes == UGpuMeshPipeline::kReadbackRing * (16 + staging + kGpuRectsSsboBytes),
           "physical GL slot and readback allocations are independent of pending byte charges");
    return std::array<size_t, 2>{pool.bytes, reads.bytes};
  };
  const auto stores = inspect();
  Expect(cache.GetGpuMeshPipeline()->GetAllocator().GetFreeSlotCount() == slots &&
             initial.gpu_pending_limit == 256u * 1024 * 1024 && credits.GpuPendingBytes() == baseline,
         "empty packed store uses no per-packet credits");
  size_t ready_result_bytes = 0;
  cache.MarkDirtyPriority(root);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  const auto revision = cache.GetChunkMeshRevision(root);
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
      0, 1.0, epoch, chunk->GetIncarnation());
  cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
      chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  const auto empty_snapshot_owners = cache.InspectPublicationStorage({});
  size_t ready_snapshot_bytes = 0;
  const auto deliver = [&]() {
    auto input = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(cache, std::move(input), registry) &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "GPU byte fixture actual worker produces deferred snapshot");
    const auto ready = cache.InspectPublicationStorage({});
    ready_snapshot_bytes = ready.completed_result_backing.requested;
    ready_result_bytes = credits.ResultPendingBytes();
    Expect(ready_result_bytes > initial.result_bytes, "deferred ready result owns result credit");
    Expect(ready.completed_results == 1 && ready.completed_gpu_snapshots == 1 &&
               ready.mesh_tasks.live_allocations == 0 && ready.mesh_tasks.live_bytes == 0 &&
               ready_snapshot_bytes >= sizeof(ChunkMeshSnapshot),
           "the ready GPU result owns its own snapshot after the task allocation retires");
    cache.DrainAsyncMeshResults(world, registry, 1);
  };
  credits.SetGpuCap(exact ? baseline + minimum - 1 : baseline);
  deliver();
  const bool refused = cache.GetPendingGpuAppliesCount() == 0 &&
      cache.IsChunkMeshDirty(root) && !cache.HasInflightMeshBuild(root) &&
      cache.GetChunkMeshRevision(root) == revision && credits.GpuPendingBytes() == baseline;
  Expect(refused, "GPU byte refusal returns exact demand without ghost owner");
  const auto refused_snapshot_owners = cache.InspectPublicationStorage({});
  Expect(refused_snapshot_owners.completed_gpu_snapshots == 0 && refused_snapshot_owners.gpu_pending_snapshots == 0 &&
             refused_snapshot_owners.gpu_pending_host.requested == empty_snapshot_owners.gpu_pending_host.requested,
         "refusing GPU admission leaves no ready snapshot or extra pending backing");
  // Clean the baseline's unexpected acceptance so the negative run is bounded.
  if (cache.GetPendingGpuAppliesCount()) cache.CancelAsyncInFlightKeepDirty();
  Expect(credits.ResultPendingBytes() == initial.result_bytes && inspect() == stores,
         "denial retires the ready result without touching preallocated buffers");
  credits.SetGpuCap(exact ? baseline + minimum : initial.gpu_pending_limit);
  deliver();
  const bool charged = cache.GetPendingGpuAppliesCount() == 1 && credits.GpuPendingBytes() > baseline;
  Expect(charged, "accepted pending GPU payload owns byte credit");
  const auto &pending = Access::PackedRangePending(cache);
  Expect(pending.crossCenters.empty() && pending.resultCredit && pending.resultCredit->Held() &&
             pending.gpuCredit && pending.gpuCredit->Held() &&
             credits.ResultPendingBytes() == ready_result_bytes &&
             credits.GpuPendingBytes() == baseline + minimum && inspect() == stores,
         "one queued stone packet owns staging and transferred result credits exactly once");
  credits.SetGpuCap(initial.gpu_pending_limit);
  const auto pending_snapshot_owners = cache.InspectPublicationStorage({});
  Expect(pending_snapshot_owners.completed_gpu_snapshots == 0 && pending_snapshot_owners.gpu_pending_snapshots == 1 &&
             pending_snapshot_owners.gpu_pending_queue_requested_bytes >= sizeof(ChunkMeshSnapshot) &&
             pending_snapshot_owners.gpu_pending_host.requested > pending_snapshot_owners.gpu_pending_queue_requested_bytes,
         "GPU pending queue blocks own the inline snapshot and the packet's separate allocations");
  for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
  {
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  const bool current = cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
      cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPendingGpuAppliesCount() == 0 && credits.GpuPendingBytes() == baseline;
  Expect(current, "GPU byte successor publishes actual current GPU geometry and releases credit");
  Expect(credits.ResultPendingBytes() == initial.result_bytes && inspect() == stores &&
             cache.GetGpuMeshPipeline()->GetAllocator().GetBoundSlotCount() == 1,
         "published mesh retains a physical slot after result and GPU credits retire");
  std::cout << "gpu_credit_join slots=" << slots << " ring=" << UGpuMeshPipeline::kReadbackRing
            << " packet=" << packet << " staging=" << staging << " minimum=" << minimum
            << " commands=" << sizeof(DrawIndirectCmd) << " rects=" << kGpuRectsSsboBytes
            << " pool=" << stores[0] << " readback=" << stores[1]
            << " exact=" << exact << " retired=1\n";
  const auto retired_snapshot_owners = cache.InspectPublicationStorage({});
  Expect(retired_snapshot_owners.gpu_pending_snapshots == 0 &&
             retired_snapshot_owners.gpu_pending_host.requested == retired_snapshot_owners.gpu_pending_queue_requested_bytes,
         "publication retires queued payloads and leaves only reusable deque backing");
  std::cout << "gpu_byte_admission refused=" << refused << " charged=" << charged
            << " current=" << current << '\n';
  std::cout << "mesh_snapshot_gpu_handoff ready_backing=" << ready_snapshot_bytes
            << " snapshot_bytes=" << sizeof(ChunkMeshSnapshot)
            << " pending_queue=" << pending_snapshot_owners.gpu_pending_queue_requested_bytes
            << " pending_total=" << pending_snapshot_owners.gpu_pending_host.requested
            << " retired_queue=" << retired_snapshot_owners.gpu_pending_queue_requested_bytes << '\n';
}

static void TestGpuEnqueueQuotaLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    const std::string_view repair_probe = {})
{
  using namespace cutum;
  for (int mode = repair_probe.empty() ? 0 : 2; mode < 3; ++mode)
  {
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetBlock({8, 8, 8}, kStone);
  const glm::ivec3 root(0);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(root, 4, 1);
  ChunkMeshCaptureAdmissionTestAccess::InitPacked(cache);
  cache.MarkDirtyPriority(root);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  const auto initial_revision = cache.GetChunkMeshRevision(root);
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  cache.GetRenderDemandStore().NoteDemand(root, initial_revision, chunk->GetLightFieldRevision(),
      0, 1.0, epoch, chunk->GetIncarnation());
  cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
      chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  const auto prepare = [&]() {
    flat.FillAllLoadedChunks(world);
    cache.GetRenderDemandStore().NoteDemand(root, cache.GetChunkMeshRevision(root),
        chunk->GetLightFieldRevision(), 0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, root,
        cache.GetChunkMeshRevision(root)).has_value(), "quota fixture captures current input");
  };
  const auto schedule = [&]() {
    prepare();
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0);
    Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "quota fixture actual cache worker finishes");
  };
  const auto drain = [&]() {
    cache.DrainAsyncMeshResults(world, registry, 8);
    for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
    {
      cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
      glFinish();
    }
  };
  if (mode != 0)
  {
    schedule();
    drain();
    Expect(cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
               cache.IsPublishedMeshCurrentForInputs(root, world),
           "quota fixture has actual current GPU predecessor");
    world.SetBlock({10, 8, 8}, kStone);
    cache.MarkDirtyPriority(root);
  }
  schedule();
  const auto revision = cache.GetChunkMeshRevision(root);
  const auto predecessor = cache.GetPublishCount(root);
  MeshWorkAdmission zero;
  zero.enqueue_gpu_budget = 0;
  cache.SetMeshWorkAdmission(zero);
  cache.SetEnterLitQuiesce(mode == 2);
  cache.DrainAsyncMeshResults(world, registry, 8);
  const bool retained = mode == 0
      ? cache.GetPendingGpuAppliesCount() == 1
      : cache.GetPendingGpuAppliesCount() == 0 && !cache.HasInflightMeshBuild(root) &&
          cache.GetPublishCount(root) == predecessor &&
          (mode == 2 ? cache.IsRemeshAfterApplyPending(root) : cache.IsChunkMeshDirty(root));
  Expect(retained && cache.GetChunkMeshRevision(root) == revision,
         "zero GPU enqueue quota retains remesh debt and allows FirstMesh");
  cache.SetEnterLitQuiesce(false);
  MeshWorkAdmission positive;
  positive.enqueue_gpu_budget = 8;
  cache.SetMeshWorkAdmission(positive);
  if (mode != 0)
  {
    // Real main tick promotes parked RAA; zero scheduling keeps this boundary observable.
    if (!repair_probe.empty())
    {
      size_t refusals = 0;
      bool threw = false;
      {
        const observation::Scope allocation(0);
        try
        {
          cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
        }
        catch (const std::bad_alloc &)
        {
          threw = true;
        }
        refusals = observation::Snapshot().refusals;
      }
      const bool pending = cache.IsRemeshAfterApplyPending(root);
      const bool dirty = cache.IsChunkMeshDirty(root);
      Expect(refusals > 0 && !dirty && cache.GetPublishCount(root) == predecessor &&
                 cache.GetGpuMeshPipeline()->HasGpuMesh(root),
             "refused repair keeps the previous real packed publication");
      if (repair_probe == "--packed-parked-repair-baseline")
      {
        Expect(threw && !pending, "original sweep loses the parked packed repair");
        std::cout << "packed_parked_repair_original threw=1 pending=0 dirty=0\n";
        return;
      }
      Expect(!threw && pending && cache.GetChunkMeshRevision(root) == revision,
             "refused repair does not consume the parked packed request");
      std::cout << "packed_parked_repair refusals=" << refusals << " retained=1\n";
    }
    cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
    Expect(cache.IsChunkMeshDirty(root), "quota release exposes executable dirty successor");
    schedule();
  }
  drain();
  const bool current = cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
      cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPublishCount(root) == predecessor + 1 &&
      !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root) &&
      cache.GetPendingGpuAppliesCount() == 0;
  Expect(current, "GPU enqueue quota successor publishes current without new dirty ingress");
  std::cout << "gpu_enqueue_quota mode=" << mode << " retained=" << retained
            << " current=" << current << '\n';
  }
}

static void TestGpuPendingCancellationLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (int mode = 0; mode < 7; ++mode)
    for (int phase = 0; phase < 3; ++phase)
  {
  const auto baseline = UPipelineAdmission::Get().GpuPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetBlock({8, 8, 8}, kStone);
  const glm::ivec3 root(0);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(root, 4, 1);
  ChunkMeshCaptureAdmissionTestAccess::InitPacked(cache);
  cache.MarkDirtyPriority(root);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  const auto initial_revision = cache.GetChunkMeshRevision(root);
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  cache.GetRenderDemandStore().NoteDemand(root, initial_revision, chunk->GetLightFieldRevision(),
      0, 1.0, epoch, chunk->GetIncarnation());
  cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
      chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  const auto prepare = [&]() {
    flat.FillAllLoadedChunks(world);
    const auto current_epoch = cache.GetCaptureStore().WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(root, cache.GetChunkMeshRevision(root),
        chunk->GetLightFieldRevision(), 0, 1.0, current_epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, current_epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, root,
        cache.GetChunkMeshRevision(root)).has_value(), "quota fixture captures current input");
  };
  const auto schedule = [&]() {
    prepare();
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0);
    Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "quota fixture actual cache worker finishes");
  };
  const auto drain = [&]() {
    cache.DrainAsyncMeshResults(world, registry, 8);
    for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
    {
      cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
      glFinish();
    }
  };
  schedule();
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPendingGpuAppliesCount() == 1 &&
             UPipelineAdmission::Get().GpuPendingBytes() > baseline,
         "GPU cancellation starts with actual accepted charged pending result");
  if (phase > 0)
  {
    ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
    glFinish();
    if (phase == 2)
      Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache, registry),
             "actual counter completion and emit establish exact Kicked phase");
  }
  const auto revision = cache.GetChunkMeshRevision(root);
  if (mode == 0) cache.CancelAsyncMeshWork();
  if (mode == 1) cache.CancelAsyncInFlightKeepDirty();
  if (mode == 2) cache.RemoveChunk(root);
  if (mode == 3) cache.CancelInFlightOutsideHorizontalRadius({4, 0, 0}, 0, -1);
  if (mode == 4) cache.CancelAsyncInFlightKeepDirty(root, 0);
  if (mode == 5) cache.MarkAllDirty();
  if (mode == 6)
  {
    const auto generation = cache.GetCaptureStore().CapturePolicyGeneration();
    settings.Lighting = LightingMode::Full;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Full));
    cache.SetPrepareRenderLightFn([](uint64_t, const SectionGeometryRenderInputs &,
                                    const SectionRenderLightSnapshot &)
        -> std::shared_ptr<SectionRenderLightBinding> { return nullptr; });
    cache.SetRenderSettings(settings);
    cache.DrainPendingGpuMeshes(world, registry, 0, 0);
    Expect(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField &&
               cache.GetCaptureStore().CapturePolicyGeneration() != generation &&
               cache.GetCaptureStore().WorldEpoch() == epoch &&
               cache.GetPendingGpuAppliesCount() == 0 &&
               UPipelineAdmission::Get().GpuPendingBytes() == baseline &&
               cache.IsChunkMeshDirty(root),
           "actual policy transition retires pending payload and retains demand");
    settings.Lighting = LightingMode::Flat;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    cache.SetPrepareRenderLightFn({});
    cache.SetRenderSettings(settings);
    cache.DrainPendingGpuMeshes(world, registry, 0, 0);
    Expect(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::Baked &&
               cache.GetCaptureStore().CapturePolicyGeneration() != generation &&
               cache.GetCaptureStore().WorldEpoch() == epoch,
           "actual policy return cannot reuse old same-mode capture generation");
  }

  const bool protected_job = mode == 4;
  const bool boundary = protected_job
      ? cache.GetPendingGpuAppliesCount() == 1 && cache.HasInflightMeshBuild(root) &&
          UPipelineAdmission::Get().GpuPendingBytes() > baseline
      : cache.GetPendingGpuAppliesCount() == 0 && !cache.HasInflightMeshBuild(root) &&
          !cache.IsGpuExtractInFlight(root) &&
          UPipelineAdmission::Get().GpuPendingBytes() == baseline &&
          cache.IsChunkMeshDirty(root) == (mode == 1 || mode == 6);
  Expect(boundary, "GPU cancellation retires exact pending resource or preserves protected owner");
  if (!protected_job)
  {
    cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
    Expect(cache.GetPublishCount(root) == 0, "cancelled GPU result cannot publish late");
    if (mode != 1 && mode != 6) cache.MarkDirtyPriority(root); // explicit new demand after abandonment
    else Expect(cache.GetChunkMeshRevision(root) == revision,
                "KeepDirty retains original request revision");
    schedule();
  }
  drain();
  const bool current = cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
      cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPendingGpuAppliesCount() == 0 && !cache.IsChunkMeshDirty(root) &&
      !cache.IsRemeshAfterApplyPending(root) &&
      UPipelineAdmission::Get().GpuPendingBytes() == baseline;
  Expect(current, "GPU cancellation current or protected successor publishes and releases bytes");
  std::cout << "gpu_pending_cancel mode=" << mode << " phase=" << phase
            << " boundary=" << boundary << " current=" << current << '\n';
  }
}

static void TestPackedLightArtifactOwnership(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.SetBlock({14, 4, 14}, kStone);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(root, 4, 1);
  cache.MarkDirty(root);
  SectionRenderLightBindings owner;
  bool reject_successor = false;
  cache.SetPrepareRenderLightFn(
      [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
          const SectionRenderLightSnapshot &light)
      {
        return reject_successor ? nullptr
                                : owner.PrepareForWorld(epoch, geometry, light);
      });
  const auto settle = [&]()
  {
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1,
           "packed artifact fixture computes complete physical field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *field.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(
               field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "packed artifact fixture records canonical physical proof");
    auto &demand = cache.GetRenderDemandStore();
    const auto *chunk = world.GetChunkManager().GetChunk(root);
    demand.NoteDemand(
        root, cache.GetChunkMeshRevision(root), chunk->GetLightFieldRevision(),
        0, 1.0, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(
        root, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
        chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  };
  const auto flatten = [&]()
  { cache.UpdateVisibleInstances(Frustum{}, glm::mat4(1), glm::vec3(0)); };
  const auto pack = [&]()
  {
    auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, std::move(snapshot),
                                                     registry);
    for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
    {
      ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
      glFinish();
    }
    Expect(cache.GetPendingGpuAppliesCount() == 0,
           "actual packed artifact pipeline completes");
    flatten();
  };
  const auto packed_bytes = [&]()
  {
    const auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
    const auto *slot = allocator.GetSlot(root);
    Expect(slot && slot->QuadCount == 6,
           "actual packed artifact contains all six cube faces");
    std::vector<uint8_t> bytes(slot->QuadCount * sizeof(PackedQuad));
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                       slot->OffsetQuads * sizeof(PackedQuad),
                       static_cast<GLsizeiptr>(bytes.size()), bytes.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return bytes;
  };
  settle();
  pack();
  // Published-field admission is mutually exclusive with a geometry owner.
  // Exercise the guard, not an impossible synthetic field/GPU overlap.
  const auto before_conflict = cache.GetPublishCount(root);
  auto older_geometry = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
  ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, std::move(older_geometry), registry);
  world.SetBlock({16, 4, 16}, kFire);
  settle();
  const bool excluded = !cache.RequestPublishedLightRefresh(world, registry, root) &&
      !cache.IsPublishedLightRefreshPending(root) && cache.GetPendingGpuAppliesCount() == 1;
  Expect(excluded, "published field owner cannot overlap pending GPU geometry owner");
  for (int n=0;n<8 && cache.GetPendingGpuAppliesCount();++n) {
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    glFinish();
  }
  const bool compatible = cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPublishCount(root) == before_conflict + 1 &&
      cache.GetGpuMeshPipeline()->HasGpuMesh(root);
  Expect(compatible, "older physical GPU geometry publishes with current compatible field");
  const auto geometry_publication = cache.GetPublishCount(root);
  const auto geometry_bytes = packed_bytes();
  world.SetBlock({16, 4, 16}, BLOCK_AIR);
  settle();
  Expect(cache.RequestPublishedLightRefresh(world, registry, root),
         "field owner admits after geometry conflict has retired");
  cache.DrainPendingGpuMeshes(world, registry, 8, -1);
  flatten();
  const bool refreshed = !cache.IsPublishedLightRefreshPending(root) &&
      cache.IsPublishedMeshCurrentForInputs(root, world) &&
      cache.GetPublishCount(root) == geometry_publication && packed_bytes() == geometry_bytes &&
      !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root);
  Expect(refreshed, "actual field refresh completes without geometry publication or byte changes");
  ProbeCertifiedBinding(owner, cache.GetPublishedRenderLightBinding(root));
  std::cout << "gpu_field_owner excluded=" << excluded << " compatible=" << compatible
            << " refreshed=" << refreshed << '\n';
  std::cerr << "packed artifact refs=" << cache.GetGpuPackedOpaqueRefs().size()
            << " transparent=" << cache.GetGpuPackedTransparentRefs().size()
            << " resident=" << cache.GetGpuMeshPipeline()->HasGpuMesh(root)
            << " published_binding="
            << bool(cache.GetPublishedRenderLightBinding(root))
            << " dirty=" << cache.HasPendingDirty()
            << " revision=" << cache.GetChunkMeshRevision(root) << '\n';
  Expect(cache.GetGpuPackedOpaqueRefs().size() == 1,
         "actual GPU cube publishes a packed draw reference");
  auto original = cache.GetGpuPackedOpaqueRefs()[0].renderLightBinding;
  Expect(original && original == cache.GetPublishedRenderLightBinding(root),
         "packed draw initially owns its exact physical source");
  const auto original_words = original->ShaderWords();
  const auto original_slot = cache.GetGpuPackedOpaqueRefs()[0].slotIndex;
  const auto original_bytes = packed_bytes();
  const auto original_allocation =
      cache.GetGpuMeshPipeline()->GetAllocator().GetSlot(root)->generation;
  const auto original_publication = cache.GetPublishCount(root);
  cache.SetRepairGuardWorld(&world);
  for (bool emitter_present : {true, false})
  {
    world.SetBlock({16, 4, 16}, emitter_present ? kFire : BLOCK_AIR);
    settle();
    cache.MarkDirtyPriority(root,
                            MeshRevisionBumpReason::PriorityRelitInstallRepair);
    cache.DrainPendingGpuMeshes(world, registry, 8, -1);
    flatten();
    const auto current = world.CaptureRenderLightSnapshot(root);
    Expect(
        current &&
            original->Matches(cache.GetCaptureStore().WorldEpoch(),
                              original->GeometryInputs(), *current) &&
            original->ShaderWords() == original_words &&
            cache.GetPublishedRenderLightBinding(root) == original &&
            cache.GetPublishCount(root) == original_publication &&
            cache.GetGpuPackedOpaqueRefs().size() == 1 &&
            cache.GetGpuPackedOpaqueRefs()[0].slotIndex == original_slot &&
            cache.GetGpuMeshPipeline()
                    ->GetAllocator()
                    .GetSlot(root)
                    ->generation == original_allocation &&
            packed_bytes() == original_bytes &&
            cache.GetMeshedLightRevision(root) ==
                world.GetChunkManager().GetChunk(root)->GetLightFieldRevision(),
        "actual packed world/cache light update preserves SSBO bytes "
        "allocation and publication");
    ProbeCertifiedBinding(owner, original);
  }
  std::weak_ptr<SectionRenderLightBinding> weak_original = original;
  world.SetBlock({14, 4, 14}, BLOCK_AIR);
  world.SetBlock({13, 4, 14}, kStone);
  for (int x = -16; x < 32; ++x)
    for (int z = -16; z < 32; ++z)
      world.SetBlock({x, 31, z}, kStone);
  cache.MarkDirty(root);
  cache.GetCaptureStore().Invalidate(root);
  settle();
  reject_successor = true;
  cache.RebuildChunkImmediate(world, registry, root);
  flatten();
  Expect(cache.GetPublishedRenderLightBinding(root) == original &&
             cache.GetGeometryAwaitingLightCount() == 1 &&
             cache.GetPublishCount(root) == original_publication,
         "actual resource refusal retains packed predecessor and completed CPU "
         "geometry");
  Expect(cache.GetGpuPackedOpaqueRefs().size() == 1 &&
             cache.GetGpuPackedOpaqueRefs()[0].slotIndex == original_slot &&
             packed_bytes() == original_bytes,
         "resource refusal retains the actual complete previous packed slot");
  Expect(cache.GetGpuPackedOpaqueRefs()[0].renderLightBinding == original &&
             original->ShaderWords() == original_words && original->IsLive(),
         "retained packed draw keeps its own field rather than CPU successor "
         "field");
  std::unordered_set<const SectionLightVolume *> current_volumes;
  world.InspectRetainedRelightStorage(&current_volumes);
  const auto overlap = cache.InspectPublicationStorage(current_volumes);
  Expect(overlap.prior_with_awaiting == 1 && overlap.packed_prior_with_awaiting == 1 &&
             overlap.awaiting == 1 && overlap.awaiting_packed_slots == 0 &&
             overlap.light_references > overlap.distinct_lights &&
             overlap.distinct_lights > overlap.world_shared_lights &&
             !current_volumes.count(original->LightSnapshot().Volume().get()),
         "storage observes the packed predecessor, waiting CPU mesh and distinct old light");
  if (overlap.light_outside_world.supported)
    Expect(overlap.published_cpu.requested > 0 && overlap.awaiting_cpu.requested > 0 &&
               overlap.light_outside_world.requested > 0,
           "old light and both CPU backing groups contribute storage");
  original.reset();
  Expect(!weak_original.expired(),
         "live packed slot retains previous physical lease");
  reject_successor = false;
  cache.DrainPendingGpuMeshes(world, registry, 8, -1);
  flatten();
  const auto successor = cache.GetPublishedRenderLightBinding(root);
  Expect(successor && cache.GetGpuPackedOpaqueRefs().empty() &&
             !cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
             weak_original.expired() &&
             cache.GetGeometryAwaitingLightCount() == 0 &&
             cache.GetPublishCount(root) == original_publication + 1,
         "ready zero-field CPU geometry retires packed predecessor without "
         "another build");
  const auto retired_overlap = cache.InspectPublicationStorage(current_volumes);
  Expect(retired_overlap.prior_with_awaiting == 0 &&
             retired_overlap.packed_prior_with_awaiting == 0 &&
             retired_overlap.awaiting == 0 &&
             retired_overlap.distinct_lights == retired_overlap.world_shared_lights,
         "publication retirement leaves only the current world volume");
  std::cout << "mesh_publication_storage overlap=" << overlap.prior_with_awaiting
            << " published_cpu=" << overlap.published_cpu.requested
            << " awaiting_cpu=" << overlap.awaiting_cpu.requested
            << " prior_light=" << overlap.light_outside_world.requested
            << " retired_prior_light=" << retired_overlap.light_outside_world.requested << '\n';
  for (int x = -16; x < 32; ++x)
    for (int z = -16; z < 32; ++z)
      world.SetBlock({x, 31, z}, BLOCK_AIR);
  cache.MarkDirty(root);
  cache.GetCaptureStore().Invalidate(root);
  settle();
  cache.RebuildChunkImmediate(world, registry, root);
  flatten();
  Expect(
      cache.GetGpuPackedOpaqueRefs().empty() &&
          !cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
          weak_original.expired(),
      "visible lit CPU replacement retires packed slot and its source lease");
  pack();
  Expect(cache.GetGpuPackedOpaqueRefs().size() == 1 &&
             cache.GetGpuPackedOpaqueRefs()[0].renderLightBinding ==
                 cache.GetPublishedRenderLightBinding(root),
         "later actual packed publication binds its own successor field");
  auto final_binding = cache.GetGpuPackedOpaqueRefs()[0].renderLightBinding;
  std::weak_ptr<SectionRenderLightBinding> weak_final = final_binding;
  final_binding.reset();
  world.SetBlock({13, 4, 14}, BLOCK_AIR);
  cache.MarkDirty(root);
  cache.GetCaptureStore().Invalidate(root);
  pack();
  Expect(cache.GetGpuPackedOpaqueRefs().empty() &&
             !cache.GetGpuMeshPipeline()->HasGpuMesh(root) &&
             weak_final.expired() &&
             ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
         "actual zero-quad packed successor releases slot and physical field "
         "lease");
  Expect(glGetError() == GL_NO_ERROR,
         "packed artifact ownership fixture has no GL errors");
}
#endif

using FaceCells = std::set<std::tuple<int, int, int, int, int>>;
static FaceCells ExpandFaceCells(const std::vector<cutum::GreedyQuad> &quads)
{
  FaceCells cells;
  for (const auto &q : quads)
    for (int u = q.u; u < q.u + q.width; ++u)
      for (int v = q.v; v < q.v + q.height; ++v)
      {
        glm::ivec3 p;
        p[q.axis] = q.slice;
        p[(q.axis + 1) % 3] = u;
        p[(q.axis + 2) % 3] = v;
        cells.emplace(q.axis, q.faceSign, p.x, p.y, p.z);
      }
  return cells;
}

static void
TestMaterialVisibilityParity(cutum::UBlockRegistry &registry,
                             const cutum::UBlockDefinitionStorage *definitions,
                             bool gpu, bool gles = false)
{
  using namespace cutum;
  ChunkMeshSnapshot unsupported;
  unsupported.blocks[0] = kCubeLiquid;
  const auto pinned = registry.GetDefinitionsCatalogSnapshot();
  Expect(
      !SnapshotIsGpuExtractEligible(unsupported, registry) &&
          !SnapshotIsGpuExtractEligible(unsupported, pinned.get()),
      "physical liquid remains on the fluid path even with cube render style");
  unsupported.blocks[0] = kStone;
  unsupported.fluid_packed[0] =
      PackFluidCellState(FluidCellState::Source().WithKind(FluidKind::Water));
  Expect(!SnapshotIsGpuExtractEligible(unsupported, registry) &&
             !SnapshotIsGpuExtractEligible(unsupported, pinned.get()),
         "supplementary fluid geometry must not be lost through opaque GPU "
         "eligibility");
  int cases = 0, mismatches = 0;
  uint64_t physical_hash = 1469598103934665603ull;
  int physical_mismatches = 0;
  uint64_t canonical_hash = 1469598103934665603ull;
  const auto hash_value = [&](int value)
  {
    const auto bits = static_cast<uint32_t>(value);
    for (int shift = 0; shift < 32; shift += 8)
    {
      canonical_hash ^= (bits >> shift) & 255u;
      canonical_hash *= 1099511628211ull;
    }
  };
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  GpuGreedyEmitState state;
  if (gpu && !gles)
    Expect(EnsureGpuOpaqueEmit(state),
           "actual production compute programs compile");
  if (gpu && gles)
  {
    const auto source = FaceMaskComputeSource(true);
    const auto *bytes = source.c_str();
    const auto shader = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader, 1, &bytes, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
      char message[4096];
      glGetShaderInfoLog(shader, sizeof(message), nullptr, message);
      std::cerr << message << '\n';
    }
    Expect(ok == GL_TRUE,
           "production GLES mask source compiles on actual ES context");
    state.MaskProgram = glCreateProgram();
    glAttachShader(state.MaskProgram, shader);
    glLinkProgram(state.MaskProgram);
    glDeleteShader(shader);
    glGetProgramiv(state.MaskProgram, GL_LINK_STATUS, &ok);
    Expect(ok == GL_TRUE, "production GLES mask source links");
    glGenBuffers(1, &state.OccSsbo);
    glGenBuffers(1, &state.MaskSsbo);
  }
#endif
  for (auto source : {kStone, kSolidGlass, kSolidCutout, kTransparentCutout})
    for (auto neighbor :
         {BlockId(BLOCK_AIR), kStone, kSolidGlass, kSolidCutout,
          kTransparentCutout, kSolidCross, kWater, kCutoutLeaves})
      for (int backing = 0; backing < 4; ++backing)
        for (int axis = 0; axis < 3; ++axis)
          for (int sign : {-1, 1})
          {
            UBlockWorld world;
            world.SetFluidDefinitions(definitions);
            world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
            const glm::ivec3 coord(0, -3, 0);
            glm::ivec3 local(8), direction(0);
            local[axis] = sign < 0 ? 0 : CHUNK_SIZE - 1;
            direction[axis] = sign;
            const auto position = coord * CHUNK_SIZE + local;
            world.SetBlock(position, source);
            world.SetBlock(position + direction, neighbor);
            if (backing & 1)
              world.SetBlock(position - direction, kStone);
            if (backing & 2)
              world.SetBlock(position + 2 * direction, kStone);
            const auto snap = ChunkMeshSnapshot::Capture(world, coord, 1);
            const auto catalog = registry.GetDefinitionsCatalogSnapshot();
            const auto expected = ExpandFaceCells(UGreedyMesher::BuildChunkMesh(
                world, coord, registry, catalog.get()));
            Expect(expected == ExpandFaceCells(UGreedyMesher::BuildChunkMesh(
                                   snap, registry, catalog.get())),
                   "live/snapshot reference parity in material matrix");
            hash_value(cases);
            hash_value(static_cast<int>(expected.size()));
            for (const auto &cell : expected)
            {
              const auto [a, face_sign, x, y, z] = cell;
              for (int value : {a, face_sign, x, y, z})
                hash_value(value);
            }
            // Independent correction to the captured legacy oracle: every
            // opaque cube/cutout face behind a transparent solid must exist.
            // Collision occupancy and cells beyond that neighbor cannot make
            // the transparent material an opaque occluder.
            auto physical = expected;
            for (int z = 0; z < CHUNK_SIZE; ++z)
              for (int y = 0; y < CHUNK_SIZE; ++y)
                for (int x = 0; x < CHUNK_SIZE; ++x)
                {
                  const glm::ivec3 cell(x, y, z);
                  const auto id = snap.GetBlockLocal(cell);
                  if (id == BLOCK_AIR ||
                      CatalogIsTransparent(catalog.get(), id) ||
                      CatalogIsLiquid(catalog.get(), id))
                    continue;
                  for (int a = 0; a < 3; ++a)
                    for (int face_sign : {-1, 1})
                    {
                      glm::ivec3 offset(0);
                      offset[a] = face_sign;
                      const auto other =
                          snap.GetBlock(snap.ChunkOrigin() + cell + offset);
                      const auto style =
                          CatalogGetRenderStyle(catalog.get(), other);
                      if (CatalogIsTransparent(catalog.get(), other) &&
                          CatalogBlocksMovement(catalog.get(), other) &&
                          style != BlockRenderStyle::Cross &&
                          style != BlockRenderStyle::Fluid)
                        physical.emplace(a, face_sign, x, y, z);
                    }
                }
            const auto physical_value = [&](int value)
            {
              const auto bits = static_cast<uint32_t>(value);
              for (int shift = 0; shift < 32; shift += 8)
              {
                physical_hash ^= (bits >> shift) & 255u;
                physical_hash *= 1099511628211ull;
              }
            };
            physical_value(cases);
            physical_value(static_cast<int>(physical.size()));
            for (const auto &cell : physical)
            {
              const auto [a, fs, x, y, z] = cell;
              for (int value : {a, fs, x, y, z})
                physical_value(value);
            }
            FaceCells actual;
            if (!gpu)
              actual = ExpandFaceCells(ExtractOpaqueFacesCpu(snap, registry));
#if defined(SECTION_LIGHT_BINDING_DRIVER)
            else
            {
              std::vector<uint32_t> words, mask(CHUNK_VOLUME);
              BuildPaddedFaceVisibility(snap, registry, catalog.get(), words);
              glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.OccSsbo);
              glBufferData(GL_SHADER_STORAGE_BUFFER,
                           words.size() * sizeof(uint32_t), words.data(),
                           GL_DYNAMIC_DRAW);
              glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.MaskSsbo);
              glBufferData(GL_SHADER_STORAGE_BUFFER,
                           mask.size() * sizeof(uint32_t), nullptr,
                           GL_DYNAMIC_DRAW);
              glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, state.OccSsbo);
              glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, state.MaskSsbo);
              glUseProgram(state.MaskProgram);
              glUniform1ui(glGetUniformLocation(state.MaskProgram, "volume"),
                           CHUNK_VOLUME);
              glUniform1ui(glGetUniformLocation(state.MaskProgram, "side"),
                           CHUNK_SIZE);
              glUniform1ui(glGetUniformLocation(state.MaskProgram, "pad"),
                           kGpuFaceVisibilityPad);
              glDispatchCompute((CHUNK_VOLUME + 63) / 64, 1, 1);
              glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT |
                              GL_BUFFER_UPDATE_BARRIER_BIT);
              const auto *mapped =
                  static_cast<const uint32_t *>(glMapBufferRange(
                      GL_SHADER_STORAGE_BUFFER, 0,
                      mask.size() * sizeof(uint32_t), GL_MAP_READ_BIT));
              Expect(mapped != nullptr,
                     "actual compute result maps for driver reference");
              std::copy_n(mapped, mask.size(), mask.begin());
              Expect(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER) == GL_TRUE,
                     "visibility readback remains valid");
              Expect(glGetError() == GL_NO_ERROR,
                     "actual compute visibility readback succeeds");
              for (int n = 0; n < CHUNK_VOLUME; ++n)
                for (int face = 0; face < 6; ++face)
                  if (mask[n] & (1u << face))
                    actual.emplace(face / 2, face % 2 ? 1 : -1, n % CHUNK_SIZE,
                                   n / (CHUNK_SIZE * CHUNK_SIZE),
                                   (n / CHUNK_SIZE) % CHUNK_SIZE);
            }
#endif
            if (actual != physical)
              ++physical_mismatches;
            ++cases;
            if (actual != expected)
            {
              if (++mismatches <= 4)
                std::cerr << "visibility mismatch gpu=" << gpu
                          << " source=" << source << " neighbor=" << neighbor
                          << " backing=" << backing << " axis=" << axis
                          << " sign=" << sign << '\n';
            }
          }
  std::cout << "material visibility cases=" << cases
            << " mismatches=" << mismatches << " gpu=" << gpu << '\n';
  // Frozen independently from the original live oracle plus the explicit
  // opaque-behind-transparent correction, before changing the shared rules.
  Expect(canonical_hash == 6223292245338193327ull,
         "material rules match the independent corrected visibility oracle");
  std::cout << "canonical_material_visibility_hash=" << canonical_hash << '\n';
  std::cout << "physical_visibility_hash=" << physical_hash
            << " physical_mismatches=" << physical_mismatches << '\n';
  Expect(physical_mismatches == 0,
         "transparent solid must not erase opaque surfaces");
  Expect(mismatches == 0,
         "GPU eligible material faces match canonical live mesher");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  if (gpu && !gles)
  {
    TestDenseCutoutFallback(state, registry, definitions);
    TestGpuPendingByteAdmission(registry, definitions);
    TestGpuPendingByteAdmission(registry, definitions, true);
    TestGpuEnqueueQuotaLifetime(registry, definitions);
    TestGpuPendingCancellationLifetime(registry, definitions);
    TestOldGpuNewCpuOwner(registry, definitions);
    TestOldGpuNewGpuOwner(registry, definitions);
    TestPackedLightArtifactOwnership(registry, definitions);
  }
#endif
}

static void TestCooperativeFluidCache(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  struct FrameRestore
  {
    UFrameDeadline Saved = UFrameDeadline::Get();
    ~FrameRestore() { UFrameDeadline::Get() = Saved; }
  } restore;
  UFrameDeadline::Get().BeginFrame(0.0);
  UBlockWorld world;
  world.SetFluidDefinitions(&definitions);
  UWorldMeshService service;
  auto &cache = service.GetCache();
  const glm::ivec3 cell(18, -43, 52);
  const glm::ivec3 ground(1, 0, 3);
  const glm::ivec3 neighbor(2, 0, 3);
  world.SetBlock(cell, kWater);
  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  FluidSurfaceCpuBudget refused(0.0);
  auto advance = [&](glm::ivec3 key, FluidSurfaceCpuBudget &budget)
  {
    return cache.AdvanceFluidSurfaceSlice(world, registry, key, cell.y, budget);
  };
  const auto pending = advance(ground, refused);
  Expect(pending.State == FluidSurfaceSliceState::Pending && !pending.Slice &&
             cache.PendingCpuFluidSurfaceGround() == ground &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "CPU scan refusal retains the actual dirty owner without a slice");
  Expect(advance(neighbor, refused).State == FluidSurfaceSliceState::Pending &&
             cache.PendingCpuFluidSurfaceGround() == ground,
         "another tile cannot replace the in-progress owner");
  const auto finish = [&]()
  {
    for (int frame = 0; frame < CHUNK_SIZE * CHUNK_SIZE; ++frame)
    {
      FluidSurfaceCpuBudget budget;
      const auto step = advance(ground, budget);
      if (step.State == FluidSurfaceSliceState::Completed)
      {
        return step.Slice;
      }
      Expect(!step.Slice && cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
             "inclusive dirty debt survives each unfinished CPU step");
    }
    return static_cast<const FluidSurfaceColumnSlice *>(nullptr);
  };
  const auto *wet = finish();
  Expect(wet && wet->HasSurface(2, 4) &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "completion has exact fluid and keeps debt until map adoption");
  const auto retry = advance(ground, refused);
  Expect(retry.State == FluidSurfaceSliceState::Completed &&
             retry.Slice == wet && refused.ColumnsStarted() == 0,
         "a refused staging owner can retry completion without rescanning");
  cache.AcknowledgeFluidSurfaceStaging(ground);
  Expect(!cache.PendingCpuFluidSurfaceGround() &&
             !cache.GetFluidSurfaceDirtyGroundChunks().count(ground) &&
             advance(ground, refused).State == FluidSurfaceSliceState::Cached,
         "staging adoption retires the candidate and exposes the warm cache");

  world.SetBlock(cell, BLOCK_AIR);
  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  FluidSurfaceCpuBudget one(0.1);
  Expect(advance(ground, one).State == FluidSurfaceSliceState::Pending &&
             one.ColumnsStarted() == 1,
         "last-fluid mutation invalidates the warm wet tile");
  cache.RemoveColumn(ground, -3, -3);
  Expect(!cache.PendingCpuFluidSurfaceGround(),
         "column retirement releases partial scan ownership");

  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  const auto *dry = finish();
  Expect(dry && !dry->HasSurface(2, 4) &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "real removal settles dry through a new complete source read");
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  cache.MarkAllDirty();
  Expect(!cache.PendingCpuFluidSurfaceGround() &&
             cache.GetCaptureStore().WorldEpoch() != epoch &&
             advance(ground, refused).State == FluidSurfaceSliceState::Pending,
         "world cache epoch retirement rejects the prior complete candidate");
  cache.CancelCpuFluidSurfaceBuild();
  std::cout << "cpu_fluid_surface_progress: PASS slice_bytes="
            << sizeof(FluidSurfaceColumnSlice) << " candidate_inline_bytes="
            << sizeof(FluidSurfaceCpuBuild) << " cache_inline_bytes="
            << sizeof(UChunkMeshCache) << '\n';
}

static void TestEarlyCpuFluidSurfaceBudget(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  struct DeadlineRestore
  {
    UFrameDeadline Saved = UFrameDeadline::Get();
    ~DeadlineRestore() { UFrameDeadline::Get() = Saved; }
  } restore;
  auto &deadline = UFrameDeadline::Get();
  constexpr double sharedMs = 5.0;
  const auto exhaust = [&]
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    Expect(deadline.Exhausted(), "ordinary late admission reaches the existing deadline");
  };

  UBlockWorld world;
  world.SetFluidDefinitions(&definitions);
  UWorldMeshService service;
  auto &cache = service.GetCache();
  const glm::ivec3 ground(1, 0, 3);
  const glm::ivec3 cell(16, -43, 48);
  const glm::vec3 eye(cell);
  world.SetBlock(cell, kWater);
  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  const auto advance = [&](FluidSurfaceCpuBudget &budget)
  {
    return cache.AdvanceFluidSurfaceSlice(world, registry, ground, cell.y, budget);
  };
  const auto expect_pending = [&](const FluidSurfaceSliceStep &step)
  {
    Expect(step.State == FluidSurfaceSliceState::Pending && !step.Slice &&
               cache.PendingCpuFluidSurfaceGround() == ground &&
               cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
           "fluid scan retains its actual dirty owner without publication");
  };

  deadline.BeginFrame(sharedMs);
  Expect(cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, 1) == 0 &&
             !cache.GetEarlyFluidSurfaceBudget(1),
         "early handoff cannot choose a tile before the ordinary owner");
  exhaust();
  FluidSurfaceCpuBudget late;
  expect_pending(advance(late));
  Expect(late.ColumnsStarted() == 0 && deadline.CriticalUnitsUsed() == 0,
         "the late-only schedule scans no column after the shared deadline");

  cache.ResetEarlyFluidSurfaceBudget();
  deadline.BeginFrame(sharedMs);
  const int early = cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, 2);
  Expect(early > 0 && early <= CHUNK_SIZE,
         "early resume scans an actual bounded row before the shared deadline");
  auto *shared = cache.GetEarlyFluidSurfaceBudget(2);
  Expect(shared && shared->ColumnsStarted() == early &&
             !cache.GetEarlyFluidSurfaceBudget(1) &&
             cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, 2) == 0,
         "the exact epoch has one shared allowance and no duplicate producer");
  Expect(cache.PendingCpuFluidSurfaceGround() == ground &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "early column progress leaves the ordinary publication owner pending");

  // Mutate a column actually visited early. Leave the old candidate present to
  // exercise Step's source-stamp revalidation independently of the notification.
  world.SetBlock(cell, BLOCK_AIR);
  exhaust();
  expect_pending(advance(*shared));
  auto *same = cache.GetEarlyFluidSurfaceBudget(2);
  Expect(same == shared, "source change must not replace the same-frame allowance");
  expect_pending(advance(*same));
  Expect(same->ColumnsStarted() == early && deadline.CriticalUnitsUsed() == 0,
         "two late calls and a source restart cannot refund the early allowance");

  // Finish the dry source entirely in the early candidate without a late
  // publication, then invalidate one of its scanned columns before adoption.
  constexpr int tileColumns = CHUNK_SIZE * CHUNK_SIZE;
  uint64_t frame = 3;
  int earlyOnlyColumns = 0;
  for (; frame < 3 + tileColumns; ++frame)
  {
    cache.ResetEarlyFluidSurfaceBudget();
    deadline.BeginFrame(sharedMs);
    earlyOnlyColumns += cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, frame);
    if (earlyOnlyColumns == tileColumns)
      break;
  }
  auto *completeBudget = cache.GetEarlyFluidSurfaceBudget(frame);
  Expect(earlyOnlyColumns == tileColumns && completeBudget &&
             cache.PendingCpuFluidSurfaceGround() == ground &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "full early scan still leaves the actual publication owner pending");
  const int completeCharge = completeBudget->ColumnsStarted();
  world.SetBlock(cell, kWater);
  exhaust();
  expect_pending(advance(*completeBudget));
  Expect(completeBudget->ColumnsStarted() == completeCharge,
         "full early candidate is restamped and rejected without new reads after mutation");

  const FluidSurfaceColumnSlice *wet = nullptr;
  const uint64_t endFrame = ++frame + tileColumns;
  for (; frame < endFrame; ++frame)
  {
    cache.ResetEarlyFluidSurfaceBudget();
    deadline.BeginFrame(sharedMs);
    cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, frame);
    FluidSurfaceCpuBudget fallback;
    auto *frameBudget = cache.GetEarlyFluidSurfaceBudget(frame);
    const auto step = advance(frameBudget ? *frameBudget : fallback);
    if (step.State == FluidSurfaceSliceState::Completed)
    {
      wet = step.Slice;
      break;
    }
    expect_pending(step);
  }
  Expect(wet && wet->HasSurface(0, 0) &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "late adoption publishes the fresh wet source and rejects the old dry candidate");
  cache.AcknowledgeFluidSurfaceStaging(ground);
  Expect(!cache.PendingCpuFluidSurfaceGround() &&
             !cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "only ordinary staging acknowledgement retires candidate and dirty debt");

  world.SetBlock(cell, BLOCK_AIR);
  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  FluidSurfaceCpuBudget seed(0.0);
  expect_pending(advance(seed));
  const uint64_t retainedFrame = 1000;
  cache.ResetEarlyFluidSurfaceBudget();
  deadline.BeginFrame(sharedMs);
  cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, retainedFrame);
  Expect(cache.GetEarlyFluidSurfaceBudget(retainedFrame),
         "the persistent world holds a real previous-frame allowance");
  const auto worldEpoch = cache.GetCaptureStore().WorldEpoch();
  world.Clear();
  cache.MarkAllDirty();
  Expect(cache.GetCaptureStore().WorldEpoch() != worldEpoch &&
             cache.GetEarlyFluidSurfaceBudget(retainedFrame),
         "ordinary data or cache invalidation does not refund a live frame");
  // Same address and nonzero streaming epoch across the real platform boundary.
  cache.ResetEarlyFluidSurfaceBudget();
  Expect(!cache.GetEarlyFluidSurfaceBudget(retainedFrame) &&
             !cache.GetEarlyFluidSurfaceBudget(0),
         "the next loading paint cannot borrow the previous world's allowance");
  std::cout << "early_cpu_fluid_surface_budget: PASS early=" << early
            << " budget_bytes=" << sizeof(FluidSurfaceCpuBudget)
            << " optional_budget_bytes=" << sizeof(std::optional<FluidSurfaceCpuBudget>)
            << " optional_budget_align=" << alignof(std::optional<FluidSurfaceCpuBudget>)
            << " candidate_align=" << alignof(FluidSurfaceCpuBuild)
            << " cache_bytes=" << sizeof(UChunkMeshCache)
            << " cache_align=" << alignof(UChunkMeshCache)
            << " world_mesh_service_bytes=" << sizeof(UWorldMeshService)
            << " world_mesh_service_align=" << alignof(UWorldMeshService) << '\n';
}

static void TestFluidMediumVolume(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  struct DeadlineRestore
  {
    UFrameDeadline Saved = UFrameDeadline::Get();
    ~DeadlineRestore() { UFrameDeadline::Get() = Saved; }
  } restore;
  UFrameDeadline::Get().BeginFrame(0);
  {
    for (int side : {1, 3, 5, 7, 9, 17})
      for (int depth : {1, 2, 3, 4, 5, 6, 24})
        for (int anchor = 0; anchor < depth; ++anchor)
        {
          const FluidMediumDomain grid{{0, 0, 0}, {side, depth, side}, side * depth * side};
          std::vector<bool> seen(grid.Count);
          const glm::ivec3 pivot(side / 2, anchor, side / 2);
          const int width = std::min(side, 5);
          const int height = 1 + std::min(anchor, 2) + std::min(depth - 1 - anchor, 2);
          for (int rank = 0; rank < grid.Count; ++rank)
          {
            const int page = grid.SweepIndex(rank, anchor);
            Expect(page >= 0 && page < grid.Count && !seen[page],
                   "full sweep visits each page exactly once");
            Expect(rank != 0 || grid.Page(page) == pivot, "eye page first");
            seen[page] = true;
            const auto delta = glm::abs(grid.Page(page) - pivot);
            Expect((std::max({delta.x, delta.y, delta.z}) <= 2) ==
                       (rank < width * width * height),
                   "clipped nearby box precedes all outer pages");
          }
        }
    UBlockWorld scene;
    scene.SetVerticalProfile(WorldVerticalProfile(-64, 319));
    scene.SetFluidDefinitions(&definitions);
    const glm::ivec3 camera(22, -43, 51);
    const glm::ivec3 center(1, -3, 3);
    const glm::ivec3 distantPage = center + glm::ivec3(-4, 0, -4);
    for (int z = -2; z <= 2; ++z)
      for (int y = -1; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
          scene.SetBlock((center + glm::ivec3(x, y, z)) * CHUNK_SIZE, kWater);
    scene.SetBlock(distantPage * CHUNK_SIZE, kWater);
    FluidMediumVolume local;
    Expect(local.RefreshDomain(scene, registry, 1, camera, 4, 1024) &&
               local.GetDomain().Count == 1944, "full-height medium fixture");
    for (int tick = 1; tick <= 2592; ++tick)
    {
      FluidSurfaceCpuBudget budget;
      local.Advance(scene, budget);
      if (local.CanUpload(scene))
        Expect(local.Publish(scene), "admitted medium publication");
      if (tick == 2)
        Expect(local.SourceOf(center) && local.SourceOf(center - glm::ivec3(0,0,1)),
               "the closest section across the cave wall boundary is second");
      if (tick == 27)
        for (int z = -1; z <= 1; ++z)
          for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
              Expect(local.SourceOf(center + glm::ivec3(x, y, z)) != nullptr,
                     "all adjacent pages precede distant layers at startup");
      if (tick == 134)
        for (int z = -2; z <= 2; ++z)
          for (int y = -1; y <= 2; ++y)
            for (int x = -2; x <= 2; ++x)
              Expect(local.SourceOf(center + glm::ivec3(x, y, z)) != nullptr,
                     "clipped second ring published within 134 funded ticks");
      if (tick == 108)
        for (int z = -1; z <= 1; ++z)
          for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
              Expect(local.SourceOf(center + glm::ivec3(x, y, z)) != nullptr,
                     "near water pages published within 108 funded ticks");
    }
    Expect(local.SourceOf(distantPage) != nullptr, "full domain retains fair service");
    const auto slot = local.PhysicalPage(center - local.GetDomain().Origin);
    const auto firstTag = local.CurrentTag();
    const auto edited = center + glm::ivec3(0, 1, 1);
    scene.SetBlock(edited * CHUNK_SIZE, kStone);
    const auto shifted = camera + glm::ivec3(CHUNK_SIZE, 0, -CHUNK_SIZE);
    Expect(local.RefreshDomain(scene, registry, 1, shifted, 4, 1024) &&
               local.CurrentTag() != firstTag && local.NeedsTagRemap() &&
               local.SourceOf(center) && local.SourceOf(center)->Page == center &&
               local.PhysicalPage(center - local.GetDomain().Origin) == slot,
           "camera crossing retains a ready underwater page in the same physical slot");
    Expect(!local.SourceOf(edited) && !local.SourceOf(edited - glm::ivec3(0,1,0)) &&
               !local.SourceOf(distantPage + glm::ivec3(9,0,0)),
           "neither invalidated halos nor newly exposed slots inherit old tags");
    local.AcceptTagRemap();
    Expect(local.RefreshDomain(scene, registry, 1, camera, 4, 1024) &&
               local.SourceOf(center) && !local.SourceOf(distantPage) &&
               local.PhysicalPage(center - local.GetDomain().Origin) == slot,
           "reverse crossing keeps the overlap and cannot revive an evicted page");
    Expect(local.RefreshDomain(scene, registry, 2, shifted, 4, 1024) &&
               !local.SourceOf(center) && !local.NeedsTagRemap(),
           "a different world epoch never inherits a medium page");
  }
  UBlockWorld world;
  world.SetVerticalProfile(WorldVerticalProfile(-64, -6));
  world.SetFluidDefinitions(&definitions);
  auto &manager = world.GetChunkManager();
  const glm::ivec3 eye(14, -41, 51);
  const glm::ivec3 a(15, -41, 51), b(16, -41, 51), roofFluid(14, -6, 51);
  const glm::ivec3 aKey(0, -3, 3), bKey(1, -3, 3), airKey(-1, -3, 3), roofKey(0,-1,3);
  const glm::ivec3 unknownKey(2, -3, 3);
  const std::array keys{aKey, bKey, airKey, roofKey};
  int floorCalls = 0;
  world.SetKnownAirColumnFloorQuery([&](glm::ivec3) -> std::optional<int>
  {
    ++floorCalls;
    return -100; // the renderer must not call or assume this expensive upstream proof
  });
  const auto air = [&]
  {
    UChunk detached(airKey);
    UBinaryChunkSerializer serializer;
    const auto blob = serializer.Serialize(airKey, detached, registry);
    return serializer.Deserialize(blob.bytes, airKey, registry).GetDecodedAirSlice(airKey);
  }();
  Expect(air && manager.InstallLoadedAirSlice(*air, {{airKey.x,0,airKey.z},1},1,false),
         "fixture loads real committed decoded AIR with the normal token");
  world.SetBlock(a, kWater);
  world.SetBlock(b, kWater);
  world.SetBlock(roofFluid, kWater);
  auto *roofChunk = manager.GetChunk(roofKey);
  Expect(roofChunk != nullptr, "legal top source is resident");
  roofChunk->SetBlockLocal({14,11,3}, kWater); // stored outside the legal MaxY
  world.SetBlock({15,-33,51}, kWater);
  world.SetBlock({15,-32,51}, kWater);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  Expect(catalog && MediumCell(*catalog,kWater,0x10,kTallGrass,0x01,true)==kMediumUnknown,
         "malformed upper waterlogged source cannot establish covered or exposed water");

  FluidMediumVolume volume;
  const auto refresh = [&](uint64_t epoch)
  {
    Expect(volume.RefreshDomain(world, registry, epoch, eye, 2, 1024),
           "ordinary medium domain uses entire configured world profile");
  };
  refresh(1);
  const auto domain = volume.GetDomain();
  Expect(domain.Extent == glm::ivec3(5,4,5), "ordinary full render reach");
  using Cells = FluidMediumVolume::CellArray;
  std::array<std::optional<Cells>,4> saved;
  const auto index = [&](glm::ivec3 page) { return domain.Index(page - domain.Origin); };
  const auto clear = [&]
  {
    while (volume.HasPendingClears())
      volume.AcceptClear(); // models only the acknowledged GPU-zero leg
  };
  const auto publish = [&]
  {
    if (!volume.CanUpload(world))
      return false;
    const auto page = volume.UploadPage() + domain.Origin;
    for (size_t n = 0; n < keys.size(); ++n)
      if (page == keys[n])
        saved[n] = volume.GetCells();
    Expect(volume.Publish(world), "accepted page keeps exact current source");
    return true;
  };
  const auto fill = [&]
  {
    for (int tick = 0; tick < domain.Count * 2; ++tick)
    {
      if (std::all_of(keys.begin(),keys.end(),
                      [&](glm::ivec3 page){return volume.Ready(index(page));}))
        return;
      FluidSurfaceCpuBudget budget;
      volume.Advance(world, budget);
      publish();
    }
  };
  FluidSurfaceCpuBudget tooLittle(3);
  volume.Advance(world, tooLittle);
  Expect(!volume.CanUpload(world), "the atomic actual source unit refuses inadequate allowance");
  UFrameDeadline::Get().BeginFrame(3);
  FluidSurfaceCpuBudget fullLocalShortShared;
  volume.Advance(world, fullLocalShortShared);
  Expect(!volume.CanUpload(world), "short live shared deadline refuses the entire source unit");
  UFrameDeadline::Get().BeginFrame(0);
  const auto initialTag = volume.CurrentTag();
  fill();
  Expect(volume.Ready(index(aKey)) && volume.Ready(index(bKey)) &&
             volume.Ready(index(airKey)) && volume.Ready(index(roofKey)) &&
             !volume.Ready(index(unknownKey)) && floorCalls == 0,
         "explicit decoded AIR and resident pages publish while unknown and expensive inference do not");
  const auto ray = [&](const glm::dvec3 &end)
  {
    const glm::dvec3 origin = glm::dvec3(domain.Origin * CHUNK_SIZE);
    return TraceFluidMediumSegment(glm::dvec3(eye) - origin, end - origin,
        domain.Extent * CHUNK_SIZE, [&](glm::ivec3 cell)
        {
          const glm::ivec3 page = cell / CHUNK_SIZE + domain.Origin;
          if (!volume.Ready(index(page)))
            return kMediumUnknown;
          for (size_t n = 0; n < keys.size(); ++n)
            if (page == keys[n] && saved[n])
              return (*saved[n])[FluidMediumCellIndex(cell % CHUNK_SIZE)];
          return kMediumUnknown;
        });
  };
  // The endpoint belongs to the visible surface. Only a positive
  // interval in the solid voxel rejects the optical path.
  for (int axis = 0; axis < 3; ++axis)
    for (int direction : {-1, 1})
    {
      glm::dvec3 start(4.0), end(4.0);
      start[axis] += direction * 0.173;
      end[axis] += direction * 2.5;
      const auto sample = [&](glm::ivec3 cell) -> uint16_t {
        return (cell[axis] - 4) * direction > 2 ? kMediumBlocked : 0x0180u;
      };
      const auto surface = TraceFluidMediumSegment(start, end, {9, 9, 9}, sample);
      Expect(surface.Complete && std::abs(surface.Wet - 2.327) < 1e-12,
             "wet segment may end on an opaque face from either direction");
      end[axis] += direction * 0.0001;
      Expect(!TraceFluidMediumSegment(start, end, {9, 9, 9}, sample).Complete,
             "the first real interval behind a solid face blocks the ray");
    }
  const auto original = ray({17.,-41.,51.});
  Expect(original.Complete && std::abs(original.Wet-2.) < 1e-12 &&
             std::abs(original.Dry-1.) < 1e-12 && std::abs(original.Full-3.) < 1e-12,
         "two real sections contribute wet dry full");
  Expect(!ray({34.,-41.,51.}).Complete && !ray({80.,-41.,51.}).Complete,
         "extended rays refuse unresolved sections and rays outside render reach");
  const auto topCell = FluidMediumCellIndex({15,15,3});
  const auto roof = FluidMediumCellIndex({14,10,3});
  Expect(saved[0] && saved[3] && ((*saved[0])[topCell]&255u)==128u &&
             ((*saved[3])[roof]&255u)==112u,
         "actual upper page covers interior top but legal MaxY sees exterior AIR");

  auto *lower = manager.GetChunk(aKey);
  const auto oldBlockRevision = lower->GetBlockIdRevision();
  world.SetFluidState(a,FluidCellState::Flowing(7).WithKind(FluidKind::Water));
  Expect(lower->GetBlockIdRevision()==oldBlockRevision && !volume.Ready(index(aKey)) &&
             volume.Ready(index(bKey)) && volume.CurrentTag()==initialTag && volume.HasPendingClears(),
         "exact packed-fluid mutation demotes only its affected pages");
  clear();
  fill();
  const auto edited = ray({17.,-41.,51.});
  Expect(edited.Complete && std::abs(edited.Wet-1.) < 1e-12 &&
             std::abs(edited.Dry-2.) < 1e-12,
         "unchanged block ID can change true optical fill");
  const auto lowerRevision = lower->GetContentRevision();
  world.SetBlock({15,-32,51},BLOCK_AIR);
  Expect(lower->GetContentRevision()==lowerRevision && !volume.Ready(index(aKey)) &&
             volume.Ready(index(bKey)), "actual +Y edit demotes its dependent lower page only");
  clear();
  fill();
  Expect(((*saved[0])[topCell]&255u)==112u, "actual removed top exposes source fluid fill");

  world.GetChunkManager().RemoveChunk(airKey);
  Expect(!volume.Ready(index(airKey)) && volume.Ready(index(bKey)),
         "committed AIR retirement does not retain a stale dry tag");
  clear();
  Expect(!volume.Ready(index(airKey)), "physical zero acknowledgement does not mint AIR");

  // Give the ordinary source cursor an active changing page on every phase.
  // The actual fluid simulation runs before this admission in DoMovement.
  int hotPublications=0;
  for (int tick=0; tick<domain.Count*3; ++tick)
  {
    world.SetFluidState(a,FluidCellState::Flowing(static_cast<uint8_t>(tick%7+1)).WithKind(FluidKind::Water));
    manager.GetChunk(bKey)->SetLightLocal({0,0,0},tick%16,0);
    world.SetBlock({160,-41,51}, tick%2 ? kStone : BLOCK_AIR);
    clear();
    FluidSurfaceCpuBudget budget;
    volume.Advance(world,budget);
    if (volume.CanUpload(world) && volume.UploadPage()+domain.Origin==aKey)
      ++hotPublications;
    publish();
    Expect(volume.Ready(index(bKey)) && volume.CurrentTag()==initialTag,
           "ongoing hot and unrelated light revisions preserve unchanged peer readiness");
  }
  Expect(hotPublications>1 && floorCalls==0,
         "normal fair cursor publishes coherent repeated hot generations without floor/disk queries");

  // A refused tag from the current real bank is unavailable until zero transfer
  // is acknowledged. Subsequent mutation cannot revive its candidate authority.
  refresh(2);
  FluidSurfaceCpuBudget budget;
  volume.Advance(world,budget);
  Expect(volume.CanUpload(world), "fresh world epoch captures a real source candidate");
  const int current = domain.Index(volume.UploadPage());
  volume.RefuseUncertainPublication();
  Expect(!volume.Ready(current) && volume.HasPendingClears(),
         "successful tag attempt with refused restore requires a physical clear");
  clear();
  Expect(!volume.Ready(current), "old tag never returns on retirement acknowledgement");

  UBlockWorld other;
  other.SetVerticalProfile(world.GetVerticalProfile());
  other.SetFluidDefinitions(&definitions);
  other.SetBlock(a,kWater);
  Expect(volume.QualificationStillCurrent(world,registry,2) &&
             !volume.QualificationStillCurrent(other,registry,2),
         "independent live world cannot bind this domain");
  FluidMediumVolume secondView;
  Expect(!secondView.RefreshDomain(world,registry,2,eye,2,1024),
         "a second view cannot replace the live change owner");
  world.GetChunkManager().Clear();
  Expect(!volume.QualificationStillCurrent(world,registry,2),
         "real same-address world clear disarms all shader authority");
  volume.ResetOrdered();
  Expect(!volume.CurrentTag() &&
             secondView.RefreshDomain(world,registry,2,eye,2,1024),
         "ordered retirement permits fresh source attachment, without a dangling mutation target");
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  UBlockWorld dormant;
  const auto defaultClocks = UBlockWorld::GetPipelineScratchStorageLayout()[2];
  const auto beforeCensus = dormant.InspectPipelineScratchStorage(true);
  Expect(beforeCensus.supported && beforeCensus.controls == defaultClocks &&
             defaultClocks == sizeof(std::_Ref_count_obj2<ChunkInputRevisionClock>) +
               sizeof(std::_Ref_count_obj2<uint64_t>) + sizeof(std::_Ref_count_obj2<const int>),
         "default owner census charges the widened real input clock");
  FluidMediumVolume dormantView;
  Expect(dormantView.RefreshDomain(dormant, registry, 3, eye, 2, 1024),
         "default source qualifies a real transient medium change owner");
  dormantView.ResetOrdered();
  Expect(!dormant.InspectPipelineScratchStorage(true).supported,
         "expired weak grid owner still retains a coallocation outside default profile");
  std::cout << "fluid_medium_volume: default_clocks=" << defaultClocks << '\n';
#endif
  std::cout << "fluid_medium_volume: PASS pages=" << domain.Count
            << " hot_publications=" << hotPublications
            << " volume_inline=" << sizeof(FluidMediumVolume)
            << " page_metadata=" << FluidMediumVolume::PageMetadataBytes()
            << " change_grid=" << sizeof(FluidMediumChangeGrid)
            << " clock=" << sizeof(ChunkInputRevisionClock) << '\n';
}

static void TestFluidMapMutationDelivery(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 cell(15, -33, 15), column(0);
  SetPreferGpuFluidColumnScan(true); // existing deterministic CPU scan backend
  for (const bool waterlogged : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetBlock(cell, waterlogged ? kTallGrass : kWater);
    if (waterlogged)
      world.SetFluidState(cell, FluidCellState::Flowing(3).WithKind(FluidKind::Water));
    UWorldMeshService service;
    const auto *before = service.GetCache().GetFluidSurfaceSlice(
        world, registry, column, cell.y);
    Expect(before && (waterlogged || before->HasSurface(15, 15)),
           "fluid map fixture caches a slice and represents ordinary water");
    if (waterlogged)
      world.SetFluidState(cell, {});
    else
      world.SetBlock(cell, BLOCK_AIR);
    service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
    Expect(service.GetCache().GetFluidSurfaceDirtyGroundChunks().count(column),
           "last-fluid removal must invalidate its cached surface immediately");
    const auto *after = service.GetCache().GetFluidSurfaceSlice(
        world, registry, column, cell.y);
    Expect(after && !after->HasSurface(15, 15),
           "invalidated surface map removes the last fluid before a mesh rebuild");
  }
  UBlockWorld world;
  UWorldMeshService service;
  std::unordered_set<glm::ivec3, IVec3Hash> modified;
  const std::vector<glm::ivec3> changed{{15,-33,15}, {16,-32,15}, {15,-33,16}};
  service.MarkBlocksChunkDirtyBatchFromEdit(
      world, nullptr, changed, modified, true, false);
  Expect(modified.size() == 3 && !modified.count({1, -3, 0}) &&
             service.GetCache().IsChunkMeshDirty({1, -3, 0}),
         "seam neighbors receive mesh work without a terrain save obligation");
  {
    std::unordered_set<glm::ivec3, IVec3Hash> writes{{7, 0, 7}};
    const glm::ivec3 position(-64, 47, 19);
    service.MarkBlockChunkDirtyFromEdit(world, nullptr, position, writes, true, true);
    Expect(writes.size() == 2 && writes.count({7, 0, 7}) && writes.count({-4, 2, 1}) &&
               !writes.count({-5, 2, 1}) && !writes.count({-5, 3, 1}) &&
               service.GetCache().IsChunkMeshDirty({-5, 2, 1}) &&
               service.GetCache().IsChunkMeshDirty({-5, 3, 1}),
           "light ring keeps left and upper neighbors visual and preserves earlier edits");
  }
  for (const auto pos : changed)
  {
    const auto chunk = UChunkManager::WorldToChunk(pos);
    Expect(service.GetCache().GetFluidSurfaceDirtyGroundChunks().count(
               {chunk.x, 0, chunk.z}) && modified.count(chunk),
           "batch seam mutation retains both fluid-map and dirty-save obligations without immediate meshing");
  }
  SetPreferGpuFluidColumnScan(false);
}

static void TestOccludedMeshDependencyRepair(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  UBlockWorld world;
  const glm::ivec3 center(0, -3, 0);
  // A solid section with six known, opaque face neighbors publishes a valid
  // zero-quad result. Opening a neighbor later must make its wall visible.
  for (int x = -1; x <= CHUNK_SIZE; ++x)
    for (int y = -49; y <= -32; ++y)
      for (int z = -1; z <= CHUNK_SIZE; ++z)
        world.SetBlock({x, y, z}, kStone);
  UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.MarkDirty(center);
  cache.RebuildDirtyChunksWithStats(world, registry, 100, 100);
  Expect(cache.HasGreedyMesh(center) && !cache.HasDrawableGreedyMesh(center),
         "enclosed section publishes intentional zero-quad geometry");
  Expect(!cache.HasActiveBoundaryOverlay(center),
         "zero-quad regression must not rely on overlay debt");
  const glm::ivec3 opening(16, -40, 8);
  world.SetBlock(opening, BLOCK_AIR);
  cache.QueueMeshDependencyInvalidations(
      world, {UChunkManager::WorldToChunk(opening)}, "neighbor_geometry_edit");
  Expect(cache.HasPendingMeshDependencyInvalidation(center),
         "bulk dependency changes retain zero-quad section repair");
  cache.RebuildDirtyChunksWithStats(world, registry, 100, 100);
  Expect(cache.HasDrawableGreedyMesh(center),
         "neighbor opening reveals previously occluded section wall");
  world.SetBlock(opening, kStone);
  cache.QueueMeshDependencyInvalidation(center);
  cache.RebuildDirtyChunksWithStats(world, registry, 100, 100);
  Expect(!cache.HasDrawableGreedyMesh(center),
         "closing neighbor restores intentional zero-quad geometry");
  cache.QueueMeshDependencyInvalidation(center);
  Expect(cache.HasPendingMeshDependencyInvalidation(center),
         "single dependency entry point also retains zero-quad repair");
}

static void TestPublicationRefreshesDrawRefs(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetBlock({4, 4, 4}, kStone);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.RebuildAll(world, registry);
  const Frustum frustum{};
  const glm::mat4 view_projection(1.0f);
  const glm::vec3 eye(4.0f, 4.0f, 8.0f);
  cache.UpdateVisibleInstances(frustum, view_projection, eye);
  Expect(!cache.GetGreedyOpaqueCutoutRefs().empty(),
         "publication fixture must have a preceding live draw list");
  // A newly published material changes the draw ranges even when the same
  // section and GPU slot remain resident. There must be no timer during which
  // old ranges can be used with the replacement payload.
  world.SetBlock({6, 4, 4}, kFire);
  cache.MarkDirty({0, 0, 0});
  cache.RebuildDirtyChunksWithStats(world, registry, 100, 100);
  cache.UpdateVisibleInstances(frustum, view_projection, eye);
  Expect(CountGreedyVerticesForBlock(cache, cache.GetGreedyTransparentRefs(),
                                     kFire) > 0,
         "replacement publication immediately refreshes material draw refs");
}

static void TestNoDrawPhysicalResourceAdmission(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const glm::ivec3 root(0);
  for (const bool hidden : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.GetChunkManager().EnsureChunk(root);
    if (hidden)
      for (auto coord : std::vector<glm::ivec3>{root,
                                                {-1, 0, 0},
                                                {1, 0, 0},
                                                {0, -1, 0},
                                                {0, 1, 0},
                                                {0, 0, -1},
                                                {0, 0, 1}})
        for (int z = 0; z < CHUNK_SIZE; ++z)
          for (int y = 0; y < CHUNK_SIZE; ++y)
            for (int x = 0; x < CHUNK_SIZE; ++x)
              world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(x, y, z), kStone);
    const auto proof =
        UGreedyMesher::CaptureNoSurface(world, root, registry, catalog);
    Expect(bool(proof),
           "actual AIR/hidden-solid geometry obtains private NoSurface proof");
    Expect(!world.HasCompleteLightSamplingCalculation(root, catalog),
           "NoDraw fixture has no physical light completion");
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    int callbacks = 0;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t, const SectionGeometryRenderInputs &,
            const SectionRenderLightSnapshot &)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          ++callbacks;
          return {};
        });
    auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, snapshot, registry),
           "empty-looking data without private geometry proof cannot skip "
           "physical resource admission");
    Expect(ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, snapshot, registry, &*proof),
           "private NoSurface proof admits no-draw geometry without a light "
           "resource");
    auto stale = snapshot;
    stale.sourceWorldEpoch = 0;
    Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, stale, registry, &*proof),
           "NoDraw cannot bypass missing source epoch");
    cache.GetRenderDemandStore().RequestLightSample(
        root, cache.GetCaptureStore().WorldEpoch(), 5, 8);
    cache.RebuildChunkImmediate(world, registry, root);
    Expect(
        cache.GetRenderDemandStore().HasLightSampleDemand(
            root, cache.GetCaptureStore().WorldEpoch(), 5),
        "NoDraw publication preserves an active physical point consumer lease");
    Expect(cache.GetPublishedGeometryRenderInputs(root).has_value() &&
               !cache.GetPublishedRenderLightBinding(root) &&
               !cache.GetPublishedRenderLightSnapshot(root) &&
               !cache.HasDrawableGreedyMesh(root) && callbacks == 0,
           "synchronous NoDraw publication allocates no light and publishes no "
           "triangles");
    const auto old_epoch = snapshot.sourceWorldEpoch;
    cache.GetCaptureStore().BumpWorldEpoch();
    Expect(cache.GetCaptureStore().WorldEpoch() != old_epoch &&
               !ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                   cache, world, snapshot, registry, &*proof),
           "private NoDraw evidence cannot revive a previous world epoch");
    UChunkMeshCache packed;
    packed.SetRenderSettings(settings);
    packed.SetPrepareRenderLightFn(
        [&](uint64_t, const SectionGeometryRenderInputs &,
            const SectionRenderLightSnapshot &)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          ++callbacks;
          return {};
        });
    packed.MarkDirtyPriority(root);
    const auto packed_snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(packed, world, root);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
               packed, world, registry, packed_snapshot) &&
               callbacks == 0 && !packed.GetPublishedRenderLightBinding(root),
           "packed zero-quad admission independently verifies actual NoSurface "
           "without allocating light");
    Expect(!world.HasCompleteLightSamplingCalculation(root, catalog),
           "NoDraw publication never certifies a physical field");
    const auto *record = cache.GetRenderDemandStore().Find(root);
    Expect(!record || !record->has_settled_light,
           "NoDraw publication cannot fabricate light settlement");
    snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    auto wrong_geometry = snapshot;
    ++wrong_geometry.inputStamps[0].content;
    Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, wrong_geometry, registry, &*proof),
           "NoDraw proof must match exact seven geometry stamps");
    if (hidden)
    {
      UChunkMeshCache asynchronous;
      settings.AsyncMeshing = true;
      asynchronous.SetRenderSettings(settings);
      asynchronous.SetMeshRebuildFocus(root, 4, 1);
      asynchronous.SetPrepareRenderLightFn(
          [&](uint64_t, const SectionGeometryRenderInputs &,
              const SectionRenderLightSnapshot &)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            ++callbacks;
            return {};
          });
      asynchronous.MarkDirtyPriority(root);
      Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                 asynchronous, world, root,
                 asynchronous.GetChunkMeshRevision(root))
                 .has_value(),
             "hidden NoDraw fixture captures owned async inputs");
      const auto scheduled = asynchronous.RebuildDirtyChunksWithStats(
          world, registry, 0, 1, false, 0);
      Expect(scheduled.Scheduled == 1 &&
                 asynchronous.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "actual async hidden-solid mesh job completes");
      asynchronous.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      Expect(asynchronous.GetPublishedGeometryRenderInputs(root).has_value() &&
                 !asynchronous.GetPublishedRenderLightBinding(root) &&
                 callbacks == 0,
             "actual async NoDraw publication needs no physical allocation "
             "callback");
    }
    world.SetBlock({4, 4, 4}, hidden ? BLOCK_AIR : kStone);
    auto changed =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, changed, registry, &*proof),
           "old NoDraw proof rejects a changed exposed surface");
  }
  for (const BlockId block : {kStone, kTallGrass, kSolidCutout, kWater})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({4, 4, 4}, block);
    Expect(!UGreedyMesher::CaptureNoSurface(world, root, registry, catalog),
           "visible cube sprite cutout and fluid cannot claim NoSurface");
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetPrepareRenderLightFn(
        [](uint64_t, const SectionGeometryRenderInputs &,
           const SectionRenderLightSnapshot &)
            -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
    cache.RebuildChunkImmediate(world, registry, root);
    Expect(!cache.GetPublishedGeometryRenderInputs(root) &&
               cache.GetGeometryAwaitingLightCount() == 1 &&
               cache.HasInflightMeshBuild(root) &&
               !cache.IsChunkMeshDirty(root),
           "drawable source without computed light retains completed geometry");
  }
  UBlockWorld unknown;
  unknown.SetFluidDefinitions(definitions);
  unknown.GetChunkManager().EnsureChunk(root);
  Expect(!UGreedyMesher::CaptureNoSurface(unknown, root, registry, catalog),
         "unknown neighbors cannot certify absent surfaces");
}

static void TestCachedPreviewAfterProofOnlyCompletion(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(
      static_cast<uint64_t>(LightingMode::Full));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.SetBlock({4, 4, 4}, kStone);
  for (int x = -16; x < 32; ++x)
    for (int z = -16; z < 32; ++z)
      world.SetBlock({x, 31, z}, kStone);
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                         .Compute(registry);
  Expect(field.inputs_complete && field.chunks.size() == 1 &&
             field.chunks[0].padded_light,
         "proof-only cache fixture computes a real complete physical field");
  world.GetChunkManager().ReplaceComputedSectionLightVolume(
      root, *field.chunks[0].padded_light, true, true);
  Expect(!world.CaptureRenderLightSnapshot(root),
         "installed light bytes alone do not establish render proof");
  UMeshCaptureStore store;
  UMeshCaptureStore shell_store;
  Expect(shell_store.CaptureAndStore(world, root, 7).has_value(),
         "incremental shell fixture retains an unverified capture");
  const auto before = store.CaptureAndStore(world, root, 7);
  Expect(before && !before->certifiedPaddedLight && !before->renderLight &&
             before->provisionalLightPreview,
         "real unverified zero field is cached as provisional");
  Expect(store.TryGet(world, root, 7).has_value(),
         "unfinished proof does not force repeated capture");
  const auto stamp_before = world.CaptureInputStamp(root, true, true);
  Expect(
      world.RecordLightCalculation(
          field, registry.GetDefinitionsCatalogSnapshot()) == 1 &&
          world.CaptureRenderLightSnapshot(root),
      "recording completed calculation makes physical render proof available");
  const auto stamp_after = world.CaptureInputStamp(root, true, true);
  Expect(stamp_before.light == stamp_after.light &&
             stamp_before.lightIncarnation == stamp_after.lightIncarnation &&
             before->InputsStillValid(world),
         "proof-only completion leaves raw field stamps and captured inputs "
         "unchanged");
  const auto hit = store.TryGet(world, root, 7);
  Expect(
      !hit || (hit->certifiedPaddedLight && hit->renderLight &&
               !hit->provisionalLightPreview),
      "cached provisional snapshot cannot survive proof-only light completion");
  const auto refreshed = hit ? hit : store.CaptureAndStore(world, root, 7);
  Expect(refreshed && refreshed->certifiedPaddedLight &&
             refreshed->renderLight && !refreshed->provisionalLightPreview &&
             refreshed->sourceRevision == 7 &&
             refreshed->sourceWorldEpoch == store.WorldEpoch() &&
             refreshed->renderLight->MatchesGeometry(
                 refreshed->GeometryRenderInputs(
                     registry.GetDefinitionsCatalogSnapshot())),
         "recapture preserves source epoch and geometry with the real "
         "completed field");
  const auto shell = shell_store.RefreshIncrementalShell(world, root, 7, 1);
  Expect(shell && shell->renderLight && shell->certifiedPaddedLight &&
             !shell->provisionalLightPreview &&
             shell->sourceWorldEpoch == shell_store.WorldEpoch(),
         "incremental shell refresh also replaces proof-only stale preview");
  const auto evictions = store.StaleEntryEvictions();
  Expect(store.TryGet(world, root, 7).has_value() &&
             store.StaleEntryEvictions() == evictions,
         "completed immutable capture remains reusable");
}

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

static void TestEmptyPhysicalFluidPublication(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (int lane = 0; lane < 3; ++lane)
    for (const bool initially_calculated : {false, true})
    {
      // Headless packed commit has no allocator slot to retain while waiting;
      // actual-slot retention is covered by the GPU lifecycle driver.
      if (lane == 2 && !initially_calculated)
        continue;
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(
          static_cast<uint64_t>(LightingMode::Full));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      for (const glm::ivec3 coord :
           {root, glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
            glm::ivec3(0, -1, 0), glm::ivec3(0, 1, 0), glm::ivec3(0, 0, -1),
            glm::ivec3(0, 0, 1)})
        for (int z = 0; z < CHUNK_SIZE; ++z)
          for (int y = 0; y < CHUNK_SIZE; ++y)
            for (int x = 0; x < CHUNK_SIZE; ++x)
            {
              const auto pos = coord * CHUNK_SIZE + glm::ivec3(x, y, z);
              world.SetBlock(pos, kWater);
              world.SetFluidState(
                  pos, FluidCellState::Source().WithKind(FluidKind::Water));
            }
      const auto catalog = registry.GetDefinitionsCatalogSnapshot();
      Expect(
          UGreedyMesher::BuildChunkMesh(world, root, registry).empty() &&
              !UGreedyMesher::CaptureNoSurface(world, root, registry, catalog),
          "enclosed liquid emits zero quads without an opaque NoSurface proof");
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = lane == 1;
      settings.FrustumCulling = false;
      cache.SetRenderSettings(settings);
      CountingPhysicalMesher mesher;
      cache.SetMesherBackend(&mesher);
      cache.SetRepairGuardWorld(&world);
      unsigned resource_calls = 0;
      cache.SetPrepareRenderLightFn(
          [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
              const SectionRenderLightSnapshot &light)
          {
            ++resource_calls;
            auto binding = std::make_shared<TestRenderLightBinding>(
                epoch, geometry, light);
            binding->refreshable = true;
            return binding;
          });
      cache.MarkDirtyPriority(root);
      const auto snapshot =
          ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
      const auto revision = cache.GetChunkMeshRevision(root);
      const auto install_actual_field = [&]()
      {
        world.GetChunkManager().GetChunk(root)->SetLightLocal({8, 8, 8}, 7, 7);
        RelightJobSpec spec;
        spec.min_world_y = world.GetVerticalProfile().MinY;
        spec.max_world_y = world.GetVerticalProfile().MaxY;
        const auto field =
            UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                .Compute(registry);
        Expect(field.inputs_complete && field.chunks.size() == 1,
               "empty liquid fixture calculates complete real field inputs");
        world.GetChunkManager().ReplaceComputedSectionLightVolume(
            root, *field.chunks[0].padded_light, true, true);
        Expect(world.RecordLightCalculation(field, catalog) == 1,
               "empty liquid fixture installs actual field provenance");
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        auto &demand = cache.GetRenderDemandStore();
        demand.NoteDemand(root, cache.GetChunkMeshRevision(root),
                          chunk->GetLightFieldRevision(), 0, 0.0,
                          cache.GetCaptureStore().WorldEpoch(),
                          chunk->GetIncarnation());
        demand.NoteLightCalculationSettled(
            root, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      };
      if (initially_calculated)
        install_actual_field();
      if (lane == 2)
      {
        Expect(
            ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
                cache, world, registry, snapshot),
            "empty packed liquid pairs actual field before first publication");
        cache.ClearDirtyAndRemeshAfterApply(root);
      }
      else
      {
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "empty liquid actual mesh worker finishes");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      }
      if (!initially_calculated)
      {
        Expect(mesher.BuildsFor(root) == 1 &&
                   cache.IsGeometryAwaitingLight(root) &&
                   cache.GetPublishCount(root) == 0 && resource_calls == 0,
               "empty liquid geometry retains its owner until actual light");
        for (int tick = 0; tick < 4; ++tick)
          cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
        Expect(mesher.BuildsFor(root) == 1 &&
                   cache.GetChunkMeshRevision(root) == revision,
               "empty liquid field wait cannot rebuild completed geometry");
        install_actual_field();
        cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      }
      const unsigned initial_builds = lane == 2 ? 0 : 1;
      Expect(mesher.BuildsFor(root) == initial_builds &&
                 cache.GetPublishCount(root) == 1 &&
                 cache.HasMeshSatisfyingColumnReady(root) &&
                 !cache.HasDrawableGreedyMesh(root) && resource_calls == 1 &&
                 cache.GetPublishedRenderLightBinding(root) &&
                 cache.GetPublishedRenderLightSnapshot(root) &&
                 cache.GetChunkMeshRevision(root) == revision &&
                 snapshot.inputStamps[0].light == 0,
             "calculated field publishes original empty liquid geometry once");
      const auto prior_binding = cache.GetPublishedRenderLightBinding(root);
      world.SetBlock({16, 8, 8}, BLOCK_AIR);
      world.SetFluidState({16, 8, 8}, FluidCellState{});
      Expect(!UGreedyMesher::BuildChunkMesh(world, root, registry).empty(),
             "neighbor opening exposes actual fluid faces");
      cache.MarkDirty(root);
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "fluid exposure replacement worker finishes");
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      Expect(mesher.BuildsFor(root) == initial_builds + 1 &&
                 cache.IsGeometryAwaitingLight(root) &&
                 cache.GetPublishCount(root) == 1 &&
                 cache.GetPublishedRenderLightBinding(root) == prior_binding,
             "new fluid faces wait for their current field without losing "
             "predecessor");
      install_actual_field();
      cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      Expect(cache.GetPublishCount(root) == 2 &&
                 cache.HasDrawableGreedyMesh(root) && resource_calls == 2,
             "actual successor field publishes exposed fluid geometry");
    }
}

static void
TestNoSurfaceRepairStability(cutum::UBlockRegistry &registry,
                             const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (const bool hidden : {false, true})
    for (int lane = 0; lane < 3; ++lane)
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(
          static_cast<uint64_t>(LightingMode::Full));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.GetChunkManager().EnsureChunk(root);
      if (hidden)
        for (const glm::ivec3 coord :
             {root, glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
              glm::ivec3(0, -1, 0), glm::ivec3(0, 1, 0), glm::ivec3(0, 0, -1),
              glm::ivec3(0, 0, 1)})
          for (int z = 0; z < CHUNK_SIZE; ++z)
            for (int y = 0; y < CHUNK_SIZE; ++y)
              for (int x = 0; x < CHUNK_SIZE; ++x)
                world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(x, y, z),
                               kStone);
      // Install a real nonzero-revision calculation while physical captures
      // retain their light-free worker stamp, as in the native counterexample.
      world.GetChunkManager().GetChunk(root)->SetLightLocal({8, 8, 8}, 7, 7);
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto field =
          UChunkRelightSnapshot::CaptureSections(world, spec, {root})
              .Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "NoSurface repair fixture calculates actual complete light");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          root, *field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "NoSurface repair fixture installs the actual field proof");
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = lane == 1;
      settings.FrustumCulling = false;
      cache.SetRenderSettings(settings);
      CountingPhysicalMesher mesher;
      cache.SetMesherBackend(&mesher);
      cache.SetRepairGuardWorld(&world);
      cache.SetPrepareRenderLightFn(
          [](uint64_t, const SectionGeometryRenderInputs &,
             const SectionRenderLightSnapshot &)
              -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
      cache.MarkDirtyPriority(root);
      if (lane == 2)
      {
        const auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
            cache, world, root);
        Expect(snapshot.inputStamps[0].light == 0 &&
                   world.GetChunkManager()
                           .GetChunk(root)
                           ->GetLightFieldRevision() > 0,
               "packed NoSurface worker and actual field have different light "
               "stamps");
        Expect(ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
                   cache, world, registry, snapshot),
               "packed NoSurface geometry publishes without a field resource");
        cache.ClearDirtyAndRemeshAfterApply(root);
      }
      else
      {
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "NoSurface actual geometry worker finishes");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      }
      const auto revision = cache.GetChunkMeshRevision(root);
      const auto publications = cache.GetPublishCount(root);
      cache.GetRenderDemandStore().RequestLightSample(
          root, cache.GetCaptureStore().WorldEpoch(), 5, 8);
      Expect(
          publications == 1 &&
              cache.IsPublishedMeshCurrentForInputs(root, world),
          "current NoSurface publication is independent of baked light stamps");
      const auto field_revision =
          world.GetChunkManager().GetChunk(root)->GetLightFieldRevision();
      world.GetChunkManager().GetChunk(root)->SetLightLocal({8, 8, 8}, 13, 11);
      Expect(world.GetChunkManager().GetChunk(root)->GetLightFieldRevision() >
                 field_revision,
             "NoSurface light-only control must actually advance the field");
      cache.ReconcilePublishedMeshInputs(world, 1);
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world) &&
                 !cache.IsChunkMeshDirty(root) &&
                 cache.GetChunkMeshRevision(root) == revision &&
                 cache.GetPublishCount(root) == publications,
             "bounded reconciliation must not rebuild NoSurface for a light-only change");
      for (int tick = 0; tick < 4; ++tick)
      {
        cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityChunkEmergeRepair);
        cache.MarkDirty(root, MeshRevisionBumpReason::PriorityWorldCoreRepair);
        cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
        cache.MarkDirtyPriority(root);
        cache.MarkDirty(root);
        Expect(!cache.IsChunkMeshDirty(root) &&
                   cache.GetChunkMeshRevision(root) == revision &&
                   cache.GetPublishCount(root) == publications,
               "repair hints cannot churn current NoSurface geometry");
      }
      Expect(
          !cache.GetPublishedRenderLightBinding(root) &&
              cache.GetRenderDemandStore().HasLightSampleDemand(
                  root, cache.GetCaptureStore().WorldEpoch(), 5),
          "NoSurface repair retirement preserves independent light consumers");
      world.SetFluidDefinitions(nullptr);
      Expect(!cache.IsPublishedMeshCurrentForInputs(root, world),
             "NoSurface repair proof requires the world's current catalog");
      UBlockDefinitionStorage other_definitions;
      world.SetFluidDefinitions(&other_definitions);
      Expect(!cache.IsPublishedMeshCurrentForInputs(root, world),
             "another installed catalog invalidates NoSurface repair evidence");
      cache.ReconcilePublishedMeshInputs(world, 1);
      Expect(cache.IsChunkMeshDirty(root),
             "bounded reconciliation must repair a NoSurface catalog mismatch");
      world.SetFluidDefinitions(definitions);
      // Restoring a catalog does not erase the admitted geometry obligation.
      // Republish through the same lane before testing a new neighbor edit.
      if (lane == 2)
      {
        const auto restored = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
            cache, world, root);
        Expect(ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
                   cache, world, registry, restored),
               "restored catalog republishes certified packed NoSurface");
        cache.ClearDirtyAndRemeshAfterApply(root);
      }
      else
      {
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "catalog repair geometry worker finishes");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      }
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world),
             "actual catalog repair publishes current NoSurface before the next edit");
      if (lane == 2)
      {
        UChunkMeshCache epoch_cache;
        epoch_cache.SetRenderSettings(settings);
        epoch_cache.SetPrepareRenderLightFn(
            [](uint64_t, const SectionGeometryRenderInputs &,
               const SectionRenderLightSnapshot &)
                -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
        epoch_cache.MarkDirtyPriority(root);
        const auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
            epoch_cache, world, root);
        Expect(ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
                   epoch_cache, world, registry, snapshot),
               "epoch fixture publishes certified NoSurface geometry");
        epoch_cache.ClearDirtyAndRemeshAfterApply(root);
        Expect(epoch_cache.IsPublishedMeshCurrentForInputs(root, world),
               "NoSurface epoch fixture starts with current evidence");
        epoch_cache.GetCaptureStore().BumpWorldEpoch();
        Expect(!epoch_cache.IsPublishedMeshCurrentForInputs(root, world),
               "NoSurface repair evidence cannot cross a capture epoch");
        epoch_cache.ReconcilePublishedMeshInputs(world, 1);
        Expect(epoch_cache.IsChunkMeshDirty(root),
               "bounded reconciliation must repair a NoSurface epoch mismatch");
      }
      world.SetBlock(hidden ? glm::ivec3(16, 8, 8) : glm::ivec3(4, 4, 4),
                     hidden ? BLOCK_AIR : kStone);
      Expect(!cache.IsPublishedMeshCurrentForInputs(root, world) &&
                 !UGreedyMesher::BuildChunkMesh(world, root, registry).empty(),
             "geometry edit invalidates NoSurface and exposes real faces");
      // No explicit dependency notification: the bounded fallback must retain
      // zero-quad publications as geometry dependencies in all three lanes.
      cache.ReconcilePublishedMeshInputs(world, 1);
      Expect(cache.IsChunkMeshDirty(root),
             "bounded reconciliation independently repairs stale NoSurface geometry");
      cache.MarkDirtyPriority(
          root, MeshRevisionBumpReason::PriorityChunkEmergeRepair);
      Expect(cache.IsChunkMeshDirty(root),
             "NoSurface retirement cannot erase a later geometry obligation");
    }
}

static void TestUnknownGeometryDefersPhysicalBuild(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 root(0), missing(1, 0, 0);
  for (const bool asynchronous : {false, true})
    for (const bool reserved_remesh : {false, true})
      for (const bool neighbor_pressure : {false, true})
        for (const bool legacy_light_deferred : {false, true})
        {
          UBlockWorld world;
          world.SetFluidDefinitions(definitions);
          world.SetLightingConfigurationIdentity(
              static_cast<uint64_t>(LightingMode::Full));
          world.SetKnownOpenSkyAbsentQuery([&](glm::ivec3 coord)
                                           { return coord != missing; });
          world.SetBlock({15, 8, 8}, kStone);
          CountingPhysicalMesher mesher;
          UChunkMeshCache cache;
          auto settings = MakeFrustumMeshSettings();
          settings.AsyncMeshing = asynchronous;
          settings.FrustumCulling = false;
          cache.SetRenderSettings(settings);
          cache.SetMesherBackend(&mesher);
          if (!legacy_light_deferred)
            cache.SetMeshRebuildFocus(root, 4, 1);
          cache.SetDeferMeshUntilLitFn([legacy_light_deferred](glm::ivec3)
                                       { return legacy_light_deferred; });
          cache.SetPrepareRenderLightFn(
              [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                 const SectionRenderLightSnapshot &light)
              {
                auto binding = std::make_shared<TestRenderLightBinding>(
                    epoch, geometry, light);
                binding->refreshable = true;
                return binding;
              });
          if (legacy_light_deferred)
          {
            cache.SetOnSoftDeferHeldFn([](glm::ivec3) {});
            cache.MarkDirtyPriority(root);
            cache.HoldSoftDeferFirstMesh(root);
            Expect(cache.IsSoftDeferHeld(root),
                   "fixture starts with a legacy light-held first-mesh owner");
            cache.PrefetchMeshCapture(world, root, &registry);
            Expect(!cache.IsSoftDeferHeld(root) && cache.IsChunkMeshDirty(root),
                   "physical policy transfers legacy held target to geometry "
                   "work");
          }
          cache.MarkDirtyPriority(root);
          const auto revision = cache.GetChunkMeshRevision(root);
          for (int tick = 0; tick < 4; ++tick)
            cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
          if (mesher.BuildsFor(root) != 0 || !cache.IsChunkMeshDirty(root) ||
              cache.HasInflightMeshBuild(root) ||
              cache.GetChunkMeshRevision(root) != revision)
            std::cerr << "unknown geometry fixture async=" << asynchronous
                      << " legacy_deferred=" << legacy_light_deferred
                      << " builds=" << mesher.BuildsFor(root)
                      << " dirty=" << cache.IsChunkMeshDirty(root)
                      << " inflight=" << cache.HasInflightMeshBuild(root)
                      << " revision=" << cache.GetChunkMeshRevision(root)
                      << " expected_revision=" << revision << '\n';
          Expect(cache.GetCaptureStore().LightInputsPolicy() ==
                         MeshLightInputs::PhysicalField &&
                     mesher.BuildsFor(root) == 0 &&
                     cache.IsChunkMeshDirty(root) &&
                     !cache.HasInflightMeshBuild(root) &&
                     cache.GetPublishCount(root) == 0 &&
                     cache.GetChunkMeshRevision(root) == revision,
                 "unknown physical geometry keeps one queued target without "
                 "doomed "
                 "builds");
          world.SetBlock({16, 8, 8}, kStone);
          cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
          Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                 "new resident geometry finishes actual worker");
          cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
          Expect(mesher.BuildsFor(root) == 1 &&
                     cache.IsGeometryAwaitingLight(root) &&
                     cache.GetPublishCount(root) == 0 &&
                     cache.GetChunkMeshRevision(root) == revision,
                 "data completion builds original target once before light is "
                 "calculated");
          Expect(
              cache.NeedsPhysicalFieldInputColumn({1, 0, 1}) &&
                  cache.NeedsPhysicalFieldInputColumn({-1, 0, -1}) &&
                  !cache.NeedsPhysicalFieldInputColumn({2, 0, 0}) &&
                  !cache.NeedsPhysicalFieldInputColumn({0, 1, 0}),
              "current first-publication field owner prioritizes exactly its "
              "horizontal data halo");
          RelightJobSpec spec;
          spec.min_world_y = world.GetVerticalProfile().MinY;
          spec.max_world_y = world.GetVerticalProfile().MaxY;
          const auto field =
              UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                  .Compute(registry);
          Expect(field.inputs_complete && field.chunks.size() == 1,
                 "resolved geometry supplies actual complete physical "
                 "calculation");
          world.GetChunkManager().ReplaceComputedSectionLightVolume(
              root, *field.chunks[0].padded_light, true, true);
          Expect(world.RecordLightCalculation(
                     field, registry.GetDefinitionsCatalogSnapshot()) == 1,
                 "resolved data installs actual private field proof");
          const auto *chunk = world.GetChunkManager().GetChunk(root);
          const auto epoch = cache.GetCaptureStore().WorldEpoch();
          cache.GetRenderDemandStore().NoteDemand(
              root, revision, chunk->GetLightFieldRevision(), 0, 1.0, epoch,
              chunk->GetIncarnation());
          cache.GetRenderDemandStore().NoteLightCalculationSettled(
              root, epoch, chunk->GetIncarnation(),
              chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
          cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
          Expect(
              mesher.BuildsFor(root) == 1 && cache.GetPublishCount(root) == 1 &&
                  cache.GetGreedyVertexCount() == 20 &&
                  cache.GetGeometryAwaitingLightCount() == 0 &&
                  cache.GetPublishedRenderLightBinding(root) &&
                  !cache.HasProvisionalLightPreview(root) &&
                  !cache.ChunkHasStaleDarkFaces(root, world) &&
                  cache.GetChunkMeshRevision(root) == revision,
              "resident undrawn neighbor hides shared face and current field "
              "publishes original geometry once");
          Expect(!cache.NeedsPhysicalFieldInputColumn({1, 0, 1}),
                 "published field consumer cannot leave a data priority owner "
                 "behind");
          const auto previous_binding =
              cache.GetPublishedRenderLightBinding(root);
          const auto previous_generation =
              cache.GetCaptureStore().CapturePolicyGeneration();
          settings.Lighting = LightingMode::Flat;
          cache.SetRenderSettings(settings);
          cache.PrefetchMeshCapture(world, root, &registry);
          Expect(cache.GetCaptureStore().LightInputsPolicy() ==
                         MeshLightInputs::Baked &&
                     cache.GetCaptureStore().CapturePolicyGeneration() !=
                         previous_generation &&
                     cache.GetCaptureStore().WorldEpoch() == epoch &&
                     cache.IsChunkMeshDirty(root) &&
                     !cache.HasInflightMeshBuild(root) &&
                     cache.GetPublishedRenderLightBinding(root) ==
                         previous_binding &&
                     cache.GetPublishCount(root) == 1 &&
                     cache.GetChunkMeshRevision(root) == revision,
                 "physical to flat transition queues same target and preserves "
                 "predecessor ownership");
          settings.Lighting = LightingMode::Full;
          cache.SetRenderSettings(settings);
          cache.PrefetchMeshCapture(world, root, &registry);
          Expect(
              cache.GetCaptureStore().LightInputsPolicy() ==
                      MeshLightInputs::PhysicalField &&
                  cache.GetCaptureStore().WorldEpoch() == epoch &&
                  cache.IsChunkMeshDirty(root) &&
                  !cache.HasInflightMeshBuild(root) &&
                  cache.GetPublishedRenderLightBinding(root) ==
                      previous_binding &&
                  mesher.BuildsFor(root) == 1 &&
                  cache.GetChunkMeshRevision(root) == revision,
              "return to physical mode preserves original source and drawable "
              "until replacement");
          if (legacy_light_deferred)
          {
            Expect(
                cache.RequestPublishedLightRefresh(world, registry, root),
                "current geometry settles policy-transition retry before edit");
            world.SetBlock({8, 8, 8}, kStone);
            // Isolate enter-light quiesce from unrelated missing-neighbor
            // pressure.
            cache.SetMeshRebuildFocus(
                neighbor_pressure ? root : glm::ivec3(-1, 0, 0), 1, 2);
            cache.BeginHoleQueryFrame(neighbor_pressure ? root
                                                        : glm::ivec3(-1, 0, 0));
            MeshWorkAdmission admission;
            admission.protect_lit_settle_remesh = reserved_remesh;
            cache.SetMeshWorkAdmission(admission);
            cache.SetEnterLitQuiesce(true);
            cache.MarkDirty(root);
            const auto edited_revision = cache.GetChunkMeshRevision(root);
            if (neighbor_pressure)
            {
              for (int tick = 0; tick < 4; ++tick)
              {
                cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false,
                                                  0);
                Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                       "admitted edit work drains under missing-neighbor "
                       "pressure");
                Expect(cache.IsChunkMeshDirty(root) ||
                           cache.HasInflightMeshBuild(root) ||
                           cache.IsGeometryAwaitingLight(root),
                       "missing-neighbor admission retains physical geometry "
                       "work");
                Expect(cache.GetPublishCount(root) == 1 &&
                           cache.GetPublishedRenderLightBinding(root) ==
                               previous_binding,
                       "admission pressure cannot replace the previous field "
                       "pair");
              }
              cache.SetMeshRebuildFocus({-1, 0, 0}, 1, 6);
              cache.BeginHoleQueryFrame({-1, 0, 0});
              if (asynchronous)
              {
                auto no_remesh = admission;
                no_remesh.enforce_schedule_lanes = true;
                no_remesh.max_schedule = 1;
                no_remesh.first_mesh_schedule = 1;
                no_remesh.remesh_schedule = 0;
                cache.SetMeshWorkAdmission(no_remesh);
                cache.SetMeshRebuildFocus(root, 1, 6);
                cache.BeginHoleQueryFrame(root);
                for (int tick = 0; tick < 2; ++tick)
                  cache.RebuildDirtyChunksWithStats(world, registry, 8, 1,
                                                    false, 0);
                Expect(cache.IsChunkMeshDirty(root) &&
                           mesher.BuildsFor(root) == 1,
                       "missing-neighbor zero quota retains physical geometry "
                       "work");
                cache.SetMeshRebuildFocus({-1, 0, 0}, 1, 8);
                cache.BeginHoleQueryFrame({-1, 0, 0});
                const auto queued_age = cache.GetDirtyQueueAgeFrames(root);
                for (int tick = 0; tick < 2; ++tick)
                  cache.RebuildDirtyChunksWithStats(world, registry, 8, 1,
                                                    false, 0);
                Expect(cache.IsChunkMeshDirty(root) &&
                           cache.GetDirtyQueueAgeFrames(root) > queued_age &&
                           mesher.BuildsFor(root) == 1,
                       "zero remesh quota retains the aged physical edit "
                       "without executing it");
                cache.SetMeshWorkAdmission(admission);
              }
            }
            cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
            Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                   "geometry edit under legacy light quiesce finishes worker");
            cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
            if (mesher.BuildsFor(root) != 2 ||
                !cache.IsGeometryAwaitingLight(root) ||
                cache.GetPublishCount(root) != 1 ||
                cache.GetPublishedRenderLightBinding(root) !=
                    previous_binding ||
                cache.GetChunkMeshRevision(root) != edited_revision)
              std::cerr << "geometry edit fixture async=" << asynchronous
                        << " reserved_remesh=" << reserved_remesh
                        << " neighbor_pressure=" << neighbor_pressure
                        << " builds=" << mesher.BuildsFor(root)
                        << " awaiting_light="
                        << cache.IsGeometryAwaitingLight(root)
                        << " dirty=" << cache.IsChunkMeshDirty(root)
                        << " inflight=" << cache.HasInflightMeshBuild(root)
                        << " publishes=" << cache.GetPublishCount(root)
                        << " previous_binding="
                        << (cache.GetPublishedRenderLightBinding(root) ==
                            previous_binding)
                        << " revision=" << cache.GetChunkMeshRevision(root)
                        << " expected_revision=" << edited_revision << '\n';
            Expect(
                mesher.BuildsFor(root) == 2 &&
                    cache.IsGeometryAwaitingLight(root) &&
                    cache.GetPublishCount(root) == 1 &&
                    cache.GetPublishedRenderLightBinding(root) ==
                        previous_binding &&
                    cache.GetChunkMeshRevision(root) == edited_revision,
                "legacy light quiesce cannot erase a real geometry edit; old "
                "publication survives until the replacement field is current");
          }
        }
}

static void
TestScreenRayFirstPublication(cutum::UBlockRegistry &registry,
                              const cutum::UBlockDefinitionStorage *definitions,
                              int initial_lane = 0)
{
  using namespace cutum;
  const glm::ivec3 root(-5, -3, 3);
  const glm::ivec3 focus(-3, -3, 3);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(
      static_cast<uint64_t>(LightingMode::Full));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(root * CHUNK_SIZE + glm::ivec3(8), kStone);
  std::vector<glm::ivec3> unrelated;
  for (int x = -4; x <= -2; ++x)
    for (int z = 2; z <= 4; ++z)
      for (int y = -3; y <= 8; ++y)
      {
        const glm::ivec3 coord(x, y, z);
        unrelated.push_back(coord);
        world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
      }
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto calculation =
      UChunkRelightSnapshot::CaptureSections(world, spec, {root})
          .Compute(registry);
  Expect(calculation.inputs_complete && calculation.chunks.size() == 1,
         "first-publication ray fixture computes actual physical light");
  auto *chunk = world.GetChunkManager().GetChunk(root);
  chunk->ReplaceComputedLightVolume(*calculation.chunks[0].padded_light, true,
                                    true);
  Expect(world.RecordLightCalculation(calculation, catalog) == 1,
         "first-publication ray fixture installs current field proof");
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshSnapshotBudgetMs(1000);
  cache.SetMeshEmergeTotalBudgetMs(1000);
  MeshWorkAdmission admission;
  admission.enforce_schedule_lanes = true;
  admission.max_schedule = 1;
  admission.first_mesh_schedule = 1;
  admission.remesh_schedule = 0;
  cache.SetMeshWorkAdmission(admission);
  cache.SetPrepareRenderLightFn(
      [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
         const SectionRenderLightSnapshot &light)
          -> std::shared_ptr<SectionRenderLightBinding>
      {
        return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
      });
  if (initial_lane == 0)
    cache.MarkDirtyPriority(root);
  else
  {
    cache.MarkDirty(root);
    if (initial_lane == 2)
      Expect(cache.PrioritizeVisibleLightRepairRemesh(root),
             "first-publication fixture starts with priority remesh ownership");
  }
  // Streaming can enqueue this slice before the camera focus reaches it.
  cache.SetMeshRebuildFocus(focus, 4, 1);
  int32_t queue_index = -1, queue_size = 0;
  Expect(cache.GetDirtyQueueTrace(root, queue_index, queue_size) ==
             (initial_lane == 0 ? 1 : (initial_lane == 1 ? 3 : 2)),
         "first-publication fixture retains its actual pre-focus queue class");
  for (const auto coord : unrelated)
    cache.MarkDirtyPriority(coord);
  const auto revision = cache.GetChunkMeshRevision(root);
  const auto dirty_count = cache.GetDirtyCount();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    cache.GetCaptureStore().WorldEpoch(),
                    chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(
      root, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
      chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  auto paused_admission = admission;
  paused_admission.max_schedule = 0;
  paused_admission.first_mesh_schedule = 0;
  cache.SetMeshWorkAdmission(paused_admission);
  Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0)
                     .Scheduled == 0 &&
             !cache.HasInflightMeshBuild(root),
         "zero FirstMesh quota leaves the existing queued witness unstarted");
  cache.SetMeshWorkAdmission(admission);
  const auto queue_age = cache.GetDirtyQueueAgeFrames(root);
  Expect(queue_age > 0, "ray witness fixture has a nonzero existing queue age");
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world,
                                                                 root, revision)
             .has_value(),
         "first-publication ray fixture captures actual current geometry");
  Expect(!cache.HasDrawableGreedyMesh(root) &&
             !cache.HasInflightMeshBuild(root),
         "first-publication ray witness has only an existing dirty owner");
  Expect(cache.PrioritizeScreenRayRepair(root),
         "screen-ray first-publication witness promotes its existing queued "
         "slice");
  Expect(cache.PrioritizeScreenRayRepair(root) &&
             cache.GetDirtyCount() == dirty_count &&
             cache.GetChunkMeshRevision(root) == revision &&
             cache.GetDirtyQueueAgeFrames(root) == queue_age &&
             cache.GetDirtyQueueTrace(root, queue_index, queue_size) == 1,
         "ray classification and duplicate hints preserve one owner, revision "
         "and age");
  const auto tick =
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
  Expect(tick.Scheduled == 1 && cache.HasInflightMeshBuild(root),
         "one bounded FirstMesh slot serves the exact ray slice before "
         "unrelated debt");
  for (int i = 0; i < 2000 && cache.GetPublishCount(root) == 0; ++i)
  {
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  Expect(mesher.builds == 1 && cache.GetPublishCount(root) == 1 &&
             cache.HasDrawableGreedyMesh(root) &&
             cache.GetPublishedRenderLightBinding(root) &&
             cache.GetMeshPublishRevs(root).geom_rev == revision,
         "ray-prioritized first publication uses one actual worker and current "
         "physical field");
  cache.RemoveChunk(root);
  Expect(!cache.HasScreenRayRepairPin(root) &&
             !cache.PrioritizeScreenRayRepair(root),
         "evicted first-publication witness cannot create a detached repair "
         "owner");
}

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

static std::size_t TestMeshWorkerOverflow(
    cutum::UBlockRegistry &registry, const cutum::UBlockDefinitionStorage *definitions,
    std::size_t refusal, bool bounded, bool test_delivery)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 older(2, 0, 0), incoming(3, 0, 0);
  world.SetBlock(older * CHUNK_SIZE + glm::ivec3(8), kStone);
  world.SetBlock(incoming * CHUNK_SIZE + glm::ivec3(8), kStone);
  GatedPhysicalMesher mesher;
  mesher.Release();
  auto &credits = UPipelineAdmission::Get();
  const auto baseline_bytes = credits.ResultPendingBytes();
  std::optional<observation::Scope> allocation;
  UAsyncMeshBuilder builder(1);
  builder.SetMesher(&mesher);
  builder.SetCompletedCapacity(bounded ? 1 : 0);
  const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
    return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
        nullptr, nullptr, MeshLightInputs::PhysicalField), registry) && builder.WaitIdleFor(5s);
  };
  Expect(submit(older, 821) && builder.GetCompletedSize() == 1, "initial physical mesh ready");
  const auto one_result_bytes = credits.ResultPendingBytes();
  Expect(one_result_bytes > baseline_bytes, "ready mesh owns result credit");
  mesher.after_build = [&] {
    std::set_terminate([] {
      std::fputs("mesh_worker_overflow unexpected termination during allocation refusal\n", stderr);
      std::_Exit(18);
    });
    allocation.emplace(refusal);
  };
  Expect(submit(incoming, 822), "incoming mesh worker reaches idle");
  const auto measured = observation::Snapshot();
  Expect(allocation.has_value(), "incoming mesh allocation interval was armed");
  allocation.reset();
  mesher.after_build = {};
  std::cout << "mesh_worker_allocation_window requests=" << measured.attempts
            << " refusals=" << measured.refusals << std::endl;
  const bool failed = refusal != SIZE_MAX;
  const bool both = !bounded && !failed;
  const auto retained_coord = failed ? older : incoming;
  const auto retry_coord = failed ? incoming : older;
  Expect((measured.refusals != 0) == failed && builder.GetCompletedSize() == (both ? 2u : 1u) &&
             ((both && credits.ResultPendingBytes() > one_result_bytes) ||
              (!both && credits.ResultPendingBytes() == one_result_bytes)),
         "mesh publication preserves ready values and exact result credits");
  const auto retirement = builder.GetCompletedDiscardedOverflow();
  Expect(retirement == (bounded && !failed ? 1u : 0u), "only physical eviction is counted as overflow");
  {
    const auto ready = builder.DrainCompleted(2);
    Expect(ready.size() == (both ? 2u : 1u) && ready.back().coord == retained_coord &&
             ready.back().sourceRevision == (failed ? 821u : 822u) && !ready.back().batches.empty() &&
             (!both || (ready.front().coord == older && ready.front().sourceRevision == 821 &&
                        !ready.front().batches.empty())),
           "ready mesh contents survive publication or refusal in FIFO order");
  }
  Expect(credits.ResultPendingBytes() == baseline_bytes &&
             (!test_delivery || both || !observation::Snapshot().live),
         "delivered and retired meshes release their result backing and credits");
  // The measured worker phase can leave a new retry table node on older builds.
  // Test retrieval refusal on the current representation after ready values retire.
  if (test_delivery && !both)
  {
    bool retained = false;
    {
      observation::Scope fail(0);
      retained = builder.TakeOverflowCoords().empty() && builder.HasPendingWork();
    }
    Expect(retained, "refused retry delivery preserves the exact pending owner");
  }
  const auto retry = builder.TakeOverflowCoords();
  Expect((both ? retry.empty() : retry.size() == 1 && retry.front() == retry_coord) &&
             !builder.HasPendingWork(), "worker leaves one exact retry obligation");
  if (!both)
  {
    Expect(submit(retry.front(), 823), "retry reaches actual mesh worker");
    const auto successor = builder.DrainCompleted(1);
    Expect(successor.size() == 1 && successor.front().coord == retry_coord &&
               successor.front().sourceRevision == 823 && !successor.front().batches.empty(),
           "retry produces current physical geometry");
  }
  Expect(credits.ResultPendingBytes() == baseline_bytes && builder.TakeOverflowCoords().empty(),
         "retry and its credit retire exactly once");
  std::cout << "mesh_worker_overflow bounded=" << bounded << " failed=" << failed
            << " attempts=" << measured.attempts << " refusals=" << measured.refusals
            << " credit_restored=1 exact=1 PASS\n";
  return measured.attempts;
}

static void TestCaptureAndCpuCompletionOwners(
    cutum::UBlockRegistry &registry, const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &slots = URuntimeTuning::Get().MeshCompletedSlots;
  struct RestoreSlots
  {
    int &setting;
    int previous;
    ~RestoreSlots() { setting = previous; }
  } restore{slots, slots};
  auto &credits = UPipelineAdmission::Get();
  const auto base = credits.ReadReservations();
  Expect(base.snapshot_limit == 96u * 1024 * 1024 && base.result_limit == 128u * 1024 * 1024 &&
             base.work_slot_limit == 8, "capture join runs at ordinary admission limits");
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const auto coord = [](int i) { return glm::ivec3(i * 2, 0, 0); };
  for (int i = 0; i < 5; ++i)
    world.SetBlock(coord(i) * CHUNK_SIZE + glm::ivec3(8), kStone);
  UMeshCaptureStore store;
  store.SetLightInputsPolicy(MeshLightInputs::PhysicalField);
  for (int i = 0; i < 512; ++i)
    Expect(store.CaptureAndStore(world, coord(i), 1).has_value(), "populate capture slot");
  const auto capture = store.InspectStorage();
  const auto retained = base.snapshot_bytes + 512 * kEstimatedChunkSnapshotBytes;
  Expect(capture.entries == 512 && capture.credits == 512 &&
             credits.SnapshotPendingBytes() == retained, "all stored snapshots retain credits");
  slots = 0;
  {
    UAsyncMeshBuilder fallback(1);
    Expect(fallback.GetCompletedCapacity() == 6, "zero tuning selects six slots per worker");
  }
  slots = 11;
  GatedPhysicalMesher warm, held;
  warm.Release();
  UAsyncMeshBuilder builder(1);
  builder.SetMesher(&warm);
  Expect(builder.GetCompletedCapacity() == 11, "positive capacity overrides the worker default");
  const auto submit = [&](int i) {
    auto snapshot = store.TryGet(world, coord(i), 1);
    return snapshot && builder.Enqueue(std::move(*snapshot), registry);
  };
  const auto idle = [&] { return builder.WaitIdleFor(std::chrono::seconds(5)); };
  for (int i = 0; i < 3; ++i)
    Expect(submit(i) && idle(), "produce a current mesh in submission order");
  auto first = builder.DrainCompleted(1);
  Expect(first.size() == 1 && first.front().coord == coord(0), "retain first delivery outside ring");
  builder.SetMesher(&held);
  Expect(submit(3) && held.WaitEntered() && submit(4), "one running and one queued mesh");
  const auto tasks = builder.InspectTaskStorage();
  const auto live = credits.ReadReservations();
  Expect(tasks.live_allocations == 2 && live.snapshot_bytes == retained + 2 * sizeof(ChunkMeshSnapshot) &&
             live.work_slots == base.work_slots + 2, "independent queued and executing leases");
  // These physical stone meshes have no GPU snapshot or cross-instance payload.
  const auto charge = [](const MeshBuildResult &result) {
    Expect(result.ResultCredit && result.ResultCredit->Held() && !result.PendingSnapshot &&
               result.crossCenters.empty() && !result.batches.empty(), "real retained CPU geometry");
    size_t bytes = sizeof(MeshBuildResult) + result.batches.capacity() * sizeof(GreedyMeshBatch);
    for (const auto &batch : result.batches)
      bytes += batch.indices.capacity() * sizeof(uint32_t) +
               batch.vertices.capacity() * sizeof(GreedyMeshVertex);
    return bytes;
  };
  StlSourceStorage ready, inactive, returned, ring;
  returned.VectorBacking(first);
  size_t sum = base.result_bytes;
  for (const auto &result : first)
  {
    AddMeshResultBacking(returned, result);
    sum += charge(result);
  }
  builder.InspectCompletedStorage([&](size_t capacity) { ring.Buffer(capacity, sizeof(MeshBuildResult)); },
      [&](const MeshBuildResult &result, bool current) {
        AddMeshResultBacking(current ? ready : inactive, result);
        if (current)
          sum += charge(result);
        else
          Expect(!result.ResultCredit, "inactive slot carries no result credit");
      });
  UAsyncMeshBuilder::DrainPreparationStorage preparation;
  auto second = builder.DrainCompleted(1, &preparation);
  Expect(preparation.prepared && preparation.take == 1 && preparation.ready == 2 &&
             preparation.inactive == 9 && preparation.slot_capacity == 11 &&
             preparation.mesh_task_bytes == tasks.live_bytes &&
             preparation.ring_slots.requested == ring.bytes.requested &&
             preparation.ready_backing.requested == ready.bytes.requested &&
             preparation.inactive_backing.requested == inactive.bytes.requested &&
             second.size() == 1 && second.front().coord == coord(1) &&
             live.result_bytes == sum && credits.ResultPendingBytes() == sum,
         "drain moves one lease without duplicating payload or changing the charged total");
  held.Release();
  Expect(idle() && !held.timed_out && builder.GetCompletedSize() == 3 &&
             !builder.InspectTaskStorage().live_allocations &&
             credits.SnapshotPendingBytes() == retained && credits.WorkSlotsInUse() == base.work_slots,
         "worker leases retire independently from result and capture owners");
  builder.SetCompletedCapacity(2);
  const auto retry = builder.SnapshotOverflowRetries();
  Expect(retry.size() == 1 && retry.front().coord == coord(2) &&
             builder.OwnsOverflowRetry(retry.front()), "shrink transfers only the oldest ready owner");
  builder.SetCompletedCapacity(13);
  auto tail = builder.DrainCompleted(13);
  Expect(builder.GetCompletedCapacity() == 13 && tail.size() == 2 &&
             tail[0].coord == coord(3) && tail[1].coord == coord(4), "growth preserves both successors");
  size_t delivered = base.result_bytes;
  for (const auto *batch : {&first, &second, &tail})
    for (const auto &result : *batch)
      delivered += charge(result);
  Expect(delivered == credits.ResultPendingBytes(), "only four returned results retain credit");
  first.clear();
  second.clear();
  tail.clear();
  Expect(credits.ResultPendingBytes() == base.result_bytes, "last delivery releases all result credits");
  store.Invalidate(coord(2));
  Expect(store.CaptureAndStore(world, coord(2), 1).has_value() && submit(2) && idle(),
         "recapture evicted demand without a new edit");
  auto recovered = builder.DrainCompleted(1);
  Expect(recovered.size() == 1 && recovered.front().coord == coord(2) &&
             !recovered.front().batches.empty() && builder.SnapshotOverflowRetries().empty(),
         "actual successor supersedes the exact retry");
  recovered.clear();
  store.InvalidateAll();
  const auto end = credits.ReadReservations();
  Expect(!builder.HasPendingWork() && end.snapshot_bytes == base.snapshot_bytes &&
             end.result_bytes == base.result_bytes && end.work_slots == base.work_slots &&
             !store.InspectStorage().credits, "all capture and completion leases restored");
  std::cout << "cpu_capture_join entries=" << capture.entries << " store=" << capture.backing.requested
            << " snapshot=" << sizeof(ChunkMeshSnapshot) << " charged=" << live.snapshot_bytes - base.snapshot_bytes
            << " tasks=" << tasks.live_bytes << " ring=" << ring.bytes.requested
            << " ready=" << ready.bytes.requested << " inactive=" << inactive.bytes.requested
            << " returned=" << returned.bytes.requested << " results=" << live.result_bytes - base.result_bytes
            << " delivered=" << delivered - base.result_bytes << " retired=1\n";
}

static void TestSelectiveMeshLeaseWorkerLifecycle(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  // One worker: protected job queued behind a running outside job, with an
  // additional outside queued closure. Two workers: protected completion is
  // already ready when the cancelled outside worker is released late.
  for (const std::size_t workers : {1u, 2u})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 protected_coord(0), running_outside(2, 0, 0),
        queued_outside(3, 0, 0);
    for (const auto coord : {protected_coord, running_outside, queued_outside})
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    auto &admission = UPipelineAdmission::Get();
    const auto snapshot_base = admission.SnapshotPendingBytes();
    const auto result_base = admission.ResultPendingBytes();
    const auto slots_base = admission.WorkSlotsInUse();
    GatedPhysicalMesher mesher;
    UAsyncMeshBuilder builder(workers);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(1);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(
          world, coord, revision, nullptr, nullptr,
          MeshLightInputs::PhysicalField), registry);
    };
    Expect(submit(running_outside, 801) && mesher.WaitEntered(),
           "selective lease barrier holds actual outside worker");
    Expect(submit(protected_coord, 802), "protected mesh job accepted");
    if (workers == 1)
      Expect(submit(queued_outside, 803), "outside queued mesh accepted");
    else
    {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (builder.GetCompletedSize() != 1 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
      Expect(builder.GetCompletedSize() == 1,
             "protected actual completion precedes outside release");
    }
    // Test-only negative control recreates the original whole-builder cancel.
    if (std::getenv("CUBA_TEST_FORCE_GLOBAL_MESH_CANCEL")) builder.CancelPending();
    else builder.CancelPendingOutsideHorizontalRadius({0, 0, 0}, 0);
    Expect(builder.IsInFlight(protected_coord) &&
               !builder.IsInFlight(running_outside) && !builder.IsInFlight(queued_outside),
           "selective cancellation preserves exact protected builder owner");
    if (workers == 1)
      Expect(admission.SnapshotPendingBytes() == snapshot_base + 2 * sizeof(ChunkMeshSnapshot) &&
                 admission.WorkSlotsInUse() == slots_base + 2,
             "outside queued cancellation releases exact snapshot and work-slot credits");
    mesher.Release();
    Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "selective workers finish after explicit barrier release");
    Expect(mesher.builds == 2 && builder.GetCompletedDiscardedOverflow() == 0 &&
               builder.GetCompletedSize() == 1 && builder.GetDiscardedLateJobMismatchCount() >= 1,
           "late outside result never displaces protected completion or computes queued outside job");
    auto results = builder.DrainCompleted(4);
    Expect(results.size() == 1 && results[0].coord == protected_coord &&
               results[0].sourceRevision == 802 && !results[0].batches.empty(),
           "original protected job yields real geometry with unchanged request identity");
    Expect(!builder.IsInFlight(protected_coord) &&
               admission.SnapshotPendingBytes() == snapshot_base &&
               admission.WorkSlotsInUse() == slots_base,
           "selective lifecycle retires worker owners and closure credits");
    results.clear();
    Expect(admission.ResultPendingBytes() == result_base,
           "selective completion releases its exact result credits");
    std::cout << "selective_mesh_lease_worker_case workers=" << workers << " PASS\n";
  }
}

static void TestCacheMeshRemovalLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool replaceBeforeDrain = false)
{
  using namespace cutum;
  bool retired_all = true;
  bool published_all = true;
  for (const bool column : {true, false})
    for (const bool completed : {false, true})
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      const glm::ivec3 root(0);
      world.SetBlock({8, 8, 8}, kStone);
      GatedPhysicalMesher mesher;
      if (completed) mesher.Release();
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetMesherBackend(&mesher);
      cache.SetMeshRebuildFocus(root, 4, 1);
      const auto schedule = [&]() {
        UFlatLightingPipeline flat;
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        const auto revision = cache.GetChunkMeshRevision(root);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
            0, 1.0, epoch, chunk->GetIncarnation());
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                   cache, world, root, revision).has_value(),
               "cache eviction fixture captures exact target");
        const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(tick.Scheduled == 1 && cache.HasCpuMeshBuildInFlight(root),
               "cache eviction fixture owns exact actual worker");
      };
      cache.MarkDirtyPriority(root);
      schedule();
      Expect(mesher.WaitEntered(), "cache eviction worker reaches gate");
      if (completed)
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "cache eviction completed job awaits apply");
      if (column) cache.RemoveColumn(root, 0, 0);
      else cache.RemoveChunk(root);
      const bool owner_retired = !cache.HasCpuMeshBuildInFlight(root);
      uint64_t successor = 0;
      if (replaceBeforeDrain)
      {
        const auto first = world.GetChunkManager().GetChunk(root)->GetIncarnation();
        world.GetChunkManager().RemoveChunk(root);
        world.SetBlock({12,8,8},kStone);
        Expect(world.GetChunkManager().GetChunk(root)->GetIncarnation() != first,
               "CPU replacement changes incarnation");
        cache.MarkDirtyPriority(root);
        successor = cache.GetChunkMeshRevision(root);
      }
      mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
             "cache eviction releases actual worker");
      cache.DrainAsyncMeshResults(world, registry, 8);
      cache.DrainAsyncMeshResults(world, registry, 8);
      if (replaceBeforeDrain)
      {
        Expect(owner_retired && cache.IsChunkMeshDirty(root) && !cache.HasInflightMeshBuild(root) &&
                   cache.GetPublishCount(root) == 0 && cache.GetChunkMeshRevision(root) == successor,
               "late result preserves successor demand");
        schedule();
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "CPU replacement worker");
        cache.DrainAsyncMeshResults(world, registry, 8);
        const bool current = cache.IsPublishedMeshCurrentForInputs(root,world) &&
            cache.GetPublishCount(root) == 1 && cache.GetChunkMeshRevision(root) == successor &&
            !cache.HasPendingDirty() && !cache.IsRemeshAfterApplyPending(root);
        std::cout << "cpu_replacement column=" << column << " completed=" << completed
                  << " current=" << current << std::endl;
        Expect(current,"CPU replacement publishes once");
        continue;
      }
      const bool clean = owner_retired && !cache.IsChunkMeshDirty(root) &&
          !cache.HasInflightMeshBuild(root) && !cache.HasDrawableGreedyMesh(root);
      retired_all = retired_all && clean;
      std::cout << "cache_mesh_removal column=" << column << " completed=" << completed
                << " owner_retired=" << owner_retired << " clean=" << clean << '\n';
      world.SetBlock({12, 8, 8}, kStone);
      cache.MarkDirtyPriority(root);
      schedule();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "fresh cache demand completes actual worker after eviction");
      cache.DrainAsyncMeshResults(world, registry, 8);
      std::cout << "cache_remove_successor drawable=" << cache.HasDrawableGreedyMesh(root)
                << " current=" << cache.IsPublishedMeshCurrentForInputs(root, world)
                << " publications=" << cache.GetPublishCount(root)
                << " dirty=" << cache.IsChunkMeshDirty(root)
                << " active=" << cache.HasInflightMeshBuild(root)
                << " stale=" << cache.GetMeshApplyStaleCount()
                << " stale_rev=" << cache.GetMeshApplyStaleRevCount()
                << " no_active=" << cache.GetMeshApplyDropNoActiveCount() << '\n';
      published_all = published_all && cache.HasDrawableGreedyMesh(root) &&
                      cache.IsPublishedMeshCurrentForInputs(root, world);
    }
  Expect(retired_all, "cache removal retires exact CPU work without resurrecting dirty demand");
  Expect(published_all, "fresh cache demand after eviction publishes current geometry");
}

static void TestCacheMeshCancellationLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool retired_all = true;
  bool published_all = true;
  for (const bool keep_dirty : {false, true})
    for (const bool completed : {false, true})
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      const glm::ivec3 root(0);
      world.SetBlock({8, 8, 8}, kStone);
      GatedPhysicalMesher mesher;
      if (completed) mesher.Release();
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetMesherBackend(&mesher);
      cache.SetMeshRebuildFocus(root, 4, 1);
      const auto schedule = [&]() {
        UFlatLightingPipeline flat;
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        const auto revision = cache.GetChunkMeshRevision(root);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
            0, 1.0, epoch, chunk->GetIncarnation());
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                   cache, world, root, revision).has_value(),
               "cache eviction fixture captures exact target");
        const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(tick.Scheduled == 1 && cache.HasCpuMeshBuildInFlight(root),
               "cache eviction fixture owns exact actual worker");
      };
      cache.MarkDirtyPriority(root);
      schedule();
      Expect(mesher.WaitEntered(), "cache eviction worker reaches gate");
      if (completed)
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "cache eviction completed job awaits apply");
      if (keep_dirty) cache.CancelAsyncInFlightKeepDirty();
      else cache.CancelAsyncMeshWork();
      // Advance a real cache tick so old ScheduledThisFrame cannot hide a late retry.
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
      const bool owner_retired = !cache.HasCpuMeshBuildInFlight(root);
      mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
             "cache eviction releases actual worker");
      cache.DrainAsyncMeshResults(world, registry, 8);
      cache.DrainAsyncMeshResults(world, registry, 8);
      const bool clean = owner_retired && cache.IsChunkMeshDirty(root) == keep_dirty &&
          !cache.HasInflightMeshBuild(root) && !cache.HasDrawableGreedyMesh(root);
      retired_all = retired_all && clean;
      std::cout << "cache_mesh_cancellation keep_dirty=" << keep_dirty << " completed=" << completed
                << " owner_retired=" << owner_retired << " clean=" << clean << '\n';
      if (!keep_dirty)
      {
        world.SetBlock({12, 8, 8}, kStone);
        cache.MarkDirtyPriority(root);
      } // KeepDirty successor must consume returned debt without new ingress.
      schedule();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "fresh cache demand completes actual worker after eviction");
      cache.DrainAsyncMeshResults(world, registry, 8);
      std::cout << "cache_cancel_successor drawable=" << cache.HasDrawableGreedyMesh(root)
                << " current=" << cache.IsPublishedMeshCurrentForInputs(root, world)
                << " publications=" << cache.GetPublishCount(root)
                << " dirty=" << cache.IsChunkMeshDirty(root)
                << " active=" << cache.HasInflightMeshBuild(root)
                << " stale=" << cache.GetMeshApplyStaleCount()
                << " stale_rev=" << cache.GetMeshApplyStaleRevCount()
                << " no_active=" << cache.GetMeshApplyDropNoActiveCount() << '\n';
      published_all = published_all && cache.HasDrawableGreedyMesh(root) &&
                      cache.IsPublishedMeshCurrentForInputs(root, world);
    }
  Expect(retired_all, "cache cancellation preserves only the explicitly transferred dirty obligation");
  Expect(published_all, "cache cancellation successor publishes current geometry without invented debt");
}

static bool TestSameFrameDirtyCoalescing(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool all = true;
  for (int mode = 0; mode < 5; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({8, 8, 8}, kStone);
    const glm::ivec3 root(0);
    GatedPhysicalMesher mesher;
    if (mode != 3) mesher.Release();
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetRepairGuardWorld(&world);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    const auto schedule = [&](int budget = 1) {
      UFlatLightingPipeline flat;
      flat.FillAllLoadedChunks(world);
      const auto *chunk = world.GetChunkManager().GetChunk(root);
      const auto revision = cache.GetChunkMeshRevision(root);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
          0, 1.0, epoch, chunk->GetIncarnation());
      cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
          chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                 cache, world, root, revision).has_value(), "coalescing fixture captures current inputs");
      return cache.RebuildDirtyChunksWithStats(world, registry, 0, budget, false, 0).Scheduled;
    };
    cache.MarkDirtyPriority(root);
    Expect(schedule() == 1 && mesher.WaitEntered(), "coalescing first job reaches actual worker");
    const auto initial_request = cache.GetChunkMeshRevision(root);
    if (mode != 3)
    {
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "coalescing predecessor computes");
      cache.DrainAsyncMeshResults(world, registry, 8);
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world), "coalescing predecessor actually publishes current inputs");
    }
    world.SetBlock({12, 8, 8}, kStone);
    for (int hint = 0; hint < 6; ++hint)
    {
      if (mode == 0 || (mode == 2 && hint % 2 == 0)) cache.MarkDirty(root);
      else cache.MarkDirtyPriority(root);
    }
    if (mode == 3)
    {
      mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
             "active coalescing predecessor retires behind barrier");
      cache.DrainAsyncMeshResults(world, registry, 8);
    }
    const bool retained = cache.IsChunkMeshDirty(root) && !cache.HasCpuMeshBuildInFlight(root) &&
        !cache.HasInflightMeshBuild(root) && cache.GetDirtyCount() == 1;
    const bool revision_ok = cache.GetChunkMeshRevision(root) == initial_request + (mode == 3 ? 0 : 1);
    bool zero_retained = true;
    if (mode == 4)
    {
      MeshWorkAdmission zero;
      zero.enforce_schedule_lanes = true;
      zero.first_mesh_schedule = 1;
      zero.remesh_schedule = 0;
      cache.SetMeshWorkAdmission(zero);
      for (int tick = 0; tick < 2; ++tick)
      {
        const auto admitted = schedule();
        zero_retained = zero_retained && admitted == 0 && mesher.builds == 1 &&
            (cache.IsChunkMeshDirty(root) || cache.IsRemeshDeferred(root)) &&
            cache.GetChunkMeshRevision(root) == initial_request + 1;
      }
      cache.SetMeshWorkAdmission(MeshWorkAdmission{});
      std::cout << "baked_zero_quota retained=" << zero_retained << '\n';
    }
    auto retry_scheduled = schedule();
    const bool budget_retained = retry_scheduled == 1 || cache.IsChunkMeshDirty(root) ||
                                 cache.IsRemeshDeferred(root);
    if (retry_scheduled == 0 && budget_retained)
      retry_scheduled = schedule(8); // Lift admission only; do not create new dirty demand.
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "coalesced current successor computes");
    cache.DrainAsyncMeshResults(world, registry, 8);
    const bool current = retry_scheduled == 1 && cache.IsPublishedMeshCurrentForInputs(root, world) &&
        mesher.builds == 2 && cache.GetPublishCount(root) == (mode == 3 ? 1u : 2u);
    std::cout << "same_frame_publish mode=" << mode << " scheduled=" << retry_scheduled
              << " inputs_current=" << cache.IsPublishedMeshCurrentForInputs(root, world)
              << " builds=" << mesher.builds << " publications=" << cache.GetPublishCount(root)
              << " dirty=" << cache.IsChunkMeshDirty(root) << '\n';
    const auto publications = cache.GetPublishCount(root);
    for (int hint = 0; hint < 6; ++hint)
      cache.MarkDirtyPriority(root, MeshRevisionBumpReason::PriorityWorldCoreRepair);
    const bool no_op = !cache.IsChunkMeshDirty(root) && !cache.HasInflightMeshBuild(root) &&
        cache.GetPublishCount(root) == publications && mesher.builds == 2;
    std::cout << "same_frame_dirty mode=" << mode << " retained=" << retained
              << " revision=" << revision_ok << " budget_retained=" << budget_retained << " current=" << current << " no_op=" << no_op << '\n';
    all = all && retained && revision_ok && zero_retained && budget_retained && current && no_op;
  }
  return all;
}

static bool TestDeferredRemeshRetirement(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool all = true;
  for (int mode = 0; mode < 4; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({8, 8, 8}, kStone);
    const glm::ivec3 root(0);
    GatedPhysicalMesher mesher;
    mesher.Release();
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetRepairGuardWorld(&world);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    const auto schedule = [&]() {
      UFlatLightingPipeline flat;
      flat.FillAllLoadedChunks(world);
      const auto *chunk = world.GetChunkManager().GetChunk(root);
      const auto revision = cache.GetChunkMeshRevision(root);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
          0, 1.0, epoch, chunk->GetIncarnation());
      cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
          chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                 cache, world, root, revision).has_value(), "deferred fixture captures actual current inputs");
      const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0);
      Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "deferred fixture computes exactly one actual job");
      cache.DrainAsyncMeshResults(world, registry, 8);
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world),
             "deferred fixture publishes actual current geometry");
    };
    cache.MarkDirtyPriority(root);
    schedule();
    world.SetBlock({12, 8, 8}, kStone);
    cache.MarkDirty(root);
    const auto request = cache.GetChunkMeshRevision(root);
    // Exact existing producer transfer, isolated from quota-selection policy.
    for (int duplicate = 0; duplicate < 6; ++duplicate)
      ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, root);
    Expect(cache.GetRemeshDeferredCount() == 1 && cache.IsRemeshDeferred(root) &&
               !cache.IsChunkMeshDirty(root) && cache.GetChunkMeshRevision(root) == request,
           "deferred transfer coalesces one exact existing obligation");
    if (mode == 1) cache.RemoveChunk(root);
    if (mode == 2) cache.RemoveColumn(root, 0, 0);
    if (mode == 3) cache.MarkAllDirty();
    if (mode == 1 || mode == 2) world.GetChunkManager().RemoveChunk(root);
    const bool cleared = mode == 0 || cache.GetRemeshDeferredCount() == 0;
    cache.BeginHoleQueryFrame({1, 0, 0});
    const bool outcome = cleared && !cache.IsRemeshDeferred(root) &&
        cache.IsChunkMeshDirty(root) == (mode == 0);
    std::cout << "deferred_remesh mode=" << mode << " cleared=" << cleared
              << " outcome=" << outcome << '\n';
    all = all && outcome;
    if (!outcome) continue; // Preserve failed retirement evidence; never repair it with fresh ingress.
    if (mode != 0)
    {
      world.SetBlock({8, 8, 8}, kStone);
      cache.MarkDirtyPriority(root);
    }
    schedule(); // mode0 consumes the returned existing request, without MarkDirty.
    all = all && mesher.builds == 2 && cache.GetRemeshDeferredCount() == 0 &&
        (mode != 0 || cache.GetChunkMeshRevision(root) == request);
  }
  return all;
}

static bool TestDeferredRemeshCapacity(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool rotate = false)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  std::vector<glm::ivec3> coords;
  for (int i = 0; i < 257; ++i)
  {
    coords.emplace_back(i * 2, 0, 0);
    world.SetBlock(coords.back() * CHUNK_SIZE + glm::ivec3(8), kStone);
  }
  GatedPhysicalMesher mesher;
  mesher.Release();
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  for (const auto coord : coords)
  {
    cache.RebuildChunkImmediate(world, registry, coord);
    Expect(cache.HasDrawableGreedyMesh(coord), "deferred capacity fixture publishes real predecessor");
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(12, 8, 8), kStone);
    cache.MarkDirty(coord);
  }
  for (const auto coord : coords)
    ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, coord);
  for (int duplicate = 0; duplicate < 6; ++duplicate)
    ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, coords.back());
  unsigned owned = 0;
  for (const auto coord : coords)
    owned += cache.IsChunkMeshDirty(coord) || cache.IsRemeshDeferred(coord);
  const bool preserved = cache.GetRemeshDeferredCount() <= 256 && owned == 257;
  std::cout << "deferred_capacity parked=" << cache.GetRemeshDeferredCount()
            << " owned=" << owned << " preserved=" << preserved << '\n';
  if (!preserved) return false; // Never rescue an evicted obligation with new ingress.
  std::vector<uint64_t> revisions;
  std::vector<glm::ivec3> targets;
  if (rotate)
  {
    for (const auto coord : coords)
      revisions.push_back(cache.GetChunkMeshRevision(coord));
    const auto verify = [&](size_t parked) {
      Expect(cache.GetRemeshDeferredCount() == static_cast<int>(parked) &&
                 cache.GetDirtyCount() == coords.size() - parked,
             "bounded remesh ownership counts");
      for (size_t i = 0; i < coords.size(); ++i)
        Expect(cache.IsChunkMeshDirty(coords[i]) != cache.IsRemeshDeferred(coords[i]) &&
                   cache.GetChunkMeshRevision(coords[i]) == revisions[i],
               "exactly one original owner under pressure");
    };
    verify(256);
    cache.BeginHoleQueryFrame({-2, 0, 0});
    verify(192);
    // Give the refused tail the first available slot. Rotate the next
    // 63 obligations through the wrap point without manufacturing demand.
    for (int repeat = 0; repeat < 6; ++repeat)
      ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, coords.back());
    verify(193);
    Expect(cache.IsRemeshDeferred(coords.back()), "previously refused tail admitted");
    for (int i = 1; i < 64; ++i)
      ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, coords[i]);
    verify(256);
    int turns = 0;
    for (int left = 256; left > 0; )
    {
      cache.BeginHoleQueryFrame({++turns, 0, 0});
      left -= std::max(1, left / 4);
      verify(left);
    }
    std::cout << "pressure_wrap tail=1 exclusive=257 turns=" << turns
              << " returned=" << cache.GetDirtyCount() << std::endl;
    targets = coords;
  }
  else
  {
    targets = {coords.front(), coords.back()};
    // Explicitly retire the middle requests; isolate head and the over-cap tail
    // for actual execution without unrelated scheduler fairness assumptions.
    for (std::size_t i = 1; i + 1 < coords.size(); ++i)
    {
      cache.RemoveColumn(coords[i], 0, 0);
      world.GetChunkManager().RemoveChunk(coords[i]);
    }
  }
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshScheduleMaxHorizontalDist(0);
  cache.SetMeshScheduleOverflowPerFrame(0);
  MeshWorkAdmission admission;
  admission.enforce_schedule_lanes = true;
  admission.first_mesh_schedule = 0;
  admission.remesh_schedule = 1;
  cache.SetMeshWorkAdmission(admission);
  cache.BeginHoleQueryFrame({1, 0, 0});
  if (rotate) flat.FillAllLoadedChunks(world);
  size_t completed = 0;
  for (const auto coord : targets)
  {
    const auto request = cache.GetChunkMeshRevision(coord);
    Expect(cache.IsChunkMeshDirty(coord), "capacity request remains executable without new MarkDirty");
    cache.SetMeshRebuildFocus(coord, 1, rotate ? completed + 2 : 2);
    if (!rotate) flat.FillAllLoadedChunks(world);
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(coord, request, chunk->GetLightFieldRevision(),
        0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(coord, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, coord, request).has_value(), "capacity edge captures actual current geometry");
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(tick.Scheduled == 1 && cache.HasCpuMeshBuildInFlight(coord) &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "capacity edge owns exact actual current worker");
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.IsPublishedMeshCurrentForInputs(coord, world) &&
               cache.GetChunkMeshRevision(coord) == request && cache.GetPublishCount(coord) == 2,
           "capacity head and tail publish current inputs without replacing their request");
    ++completed;
  }
  const bool complete = mesher.builds == targets.size() && cache.GetRemeshDeferredCount() == 0 &&
      !cache.HasPendingDirty();
  if (rotate)
  {
    for (size_t i = 0; i < coords.size(); ++i)
      Expect(cache.GetChunkMeshRevision(coords[i]) == revisions[i] &&
                 cache.GetPublishCount(coords[i]) == 2 &&
                 cache.IsPublishedMeshCurrentForInputs(coords[i], world) &&
                 !cache.IsRemeshAfterApplyPending(coords[i]) &&
                 !cache.HasInflightMeshBuild(coords[i]),
             "all returned sections current without a successor request");
    const bool settled = complete && !cache.HasPendingAsyncMeshWork() && !mesher.timed_out;
    std::cout << "pressure_publish completed=" << completed << " builds=" << mesher.builds
              << " dirty=" << cache.GetDirtyCount() << " settled=" << settled << std::endl;
    return settled;
  }
  std::cout << "deferred_capacity edge_publications=" << mesher.builds << " complete=" << complete << '\n';
  return complete;
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
static void TestPackedSectionReplacement(cutum::UBlockRegistry &registry,
                                         const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  GLint major = 0, minor = 0, invocations = 0, bindings = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &invocations);
  glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &bindings);
  Expect(glGetError() == GL_NO_ERROR && (major > 4 || (major == 4 && minor >= 3)) &&
             invocations > 0 && bindings > 0, "section replacement needs packed compute");
  std::cout << "replacement_gl " << major << '.' << minor << " invocations=" << invocations
            << " bindings=" << bindings << std::endl;
  for (int mode = 0; mode < 3; ++mode)
    for (int phase = 0; phase < 3; ++phase)
    {
      auto &credits = UPipelineAdmission::Get();
      const auto baseline = credits.GpuPendingBytes();
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){ return true; });
      const glm::ivec3 root(-1,-3,1), peer(-1,1,1);
      const auto point = [](glm::ivec3 key){ return key * CHUNK_SIZE + glm::ivec3(8); };
      world.SetBlock(point(root), kStone);
      world.SetBlock(point(peer), kStone);
      DeferredTestMesher backend;
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = settings.GpuPackedMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetMesherBackend(&backend);
      cache.SetMeshRebuildFocus(root, 4, 1);
      Access::InitPacked(cache);
      const auto submit = [&](glm::ivec3 key) {
        cache.MarkDirtyPriority(key);
        UFlatLightingPipeline flat;
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(key);
        const auto revision = cache.GetChunkMeshRevision(key);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        auto &demand = cache.GetRenderDemandStore();
        demand.NoteDemand(key,revision,chunk->GetLightFieldRevision(),0,1.0,epoch,chunk->GetIncarnation());
        demand.NoteLightCalculationSettled(key,epoch,chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(),chunk->GetBlockIdRevision());
        auto snapshot = Access::CaptureForSchedule(cache,world,key,revision);
        Expect(snapshot && Access::AdmitCpuThenAdvanceReceiptFrame(cache,*snapshot,registry) &&
                   cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "section transfer worker");
        cache.DrainAsyncMeshResults(world,registry,8);
        Expect(cache.IsPendingGpuQueued(key) && cache.IsGpuExtractInFlight(key) &&
                   credits.GpuPendingBytes() > baseline, "charged queued section");
        return revision;
      };
      const auto first = world.GetChunkManager().GetChunk(root)->GetIncarnation();
      submit(root);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      const auto rootBytes = credits.GpuPendingBytes() - baseline;
      if (phase)
      {
        auto &ticket = Access::KickOnly(cache,registry);
        Expect(ticket.awaitingCounters, "dispatched section awaits counters");
        if (phase == 2)
          Expect(Access::AdvancePackedToKicked(cache,registry), "emitted section has a fence");
      }
      const auto peerRevision = submit(peer);
      const auto both = credits.GpuPendingBytes();
      cache.RequestRemeshAfterApply(root);
      Access::ParkExistingRemesh(cache,root);
      Expect(cache.PrioritizeScreenRayRepair(root) && cache.HasScreenRayRepairPin(root) &&
                 cache.IsRemeshDeferred(root) && cache.GetPendingGpuAppliesCount() == 2 &&
                 both > baseline + rootBytes && cache.IsPendingGpuQueued(root) == !phase &&
                 Access::FreePackedSlots(cache) == (phase ? 1u : 2u), "two distinct section owners");
      if (mode == 0) cache.RemoveChunk(root);
      if (mode == 1) cache.RemoveColumn(root,-4,-2);
      if (mode == 2)
      {
        cache.MarkAllDirty();
        cache.GetRenderDemandStore().Clear();
        world.Clear();
      }
      else world.GetChunkManager().RemoveChunk(root);
      const bool retired = !cache.IsPendingGpuApply(root) && !cache.IsGpuExtractInFlight(root) &&
          !cache.HasInflightMeshBuild(root) && !cache.IsRemeshAfterApplyPending(root) &&
          !cache.IsRemeshDeferred(root) && !cache.IsChunkMeshDirty(root) &&
          !cache.HasScreenRayRepairPin(root) && !cache.PrioritizeScreenRayRepair(root) &&
          Access::FreePackedSlots(cache) == 2 && cache.GetPublishCount(root) == 0;
      const bool neighbor = mode == 2 ?
          cache.GetPendingGpuAppliesCount() == 0 && credits.GpuPendingBytes() == baseline :
          cache.GetPendingGpuAppliesCount() == 1 && cache.IsPendingGpuQueued(peer) &&
          cache.GetInflightSourceRevision(peer) == peerRevision &&
          credits.GpuPendingBytes() == both - rootBytes;
      std::cout << "replacement_boundary mode=" << mode << " phase=" << phase
                << " retired=" << retired << " neighbor=" << neighbor << std::endl;
      Expect(retired && neighbor && (cache.GetCaptureStore().WorldEpoch() != epoch) == (mode == 2),
             "range retirement preserves outside ownership");
      world.SetBlock(point(root) + glm::ivec3(1,0,0),kStone);
      const auto second = world.GetChunkManager().GetChunk(root)->GetIncarnation();
      Expect(mode == 2 || first != second, "local replacement gets new incarnation");
      const auto revision = submit(root);
      for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
      {
        Access::DrainPacked(cache,world,registry);
        glFinish();
      }
      const auto published = [&](glm::ivec3 k,uint64_t rev) {
        return cache.GetPublishCount(k) == 1 && cache.GetChunkMeshRevision(k) == rev &&
            cache.IsPublishedMeshCurrentForInputs(k,world) && cache.GetGpuMeshPipeline()->HasGpuMesh(k) &&
            !cache.IsRemeshAfterApplyPending(k) && !cache.HasInflightMeshBuild(k);
      };
      const bool current = published(root,revision) && (mode == 2 ?
          cache.GetPublishCount(peer) == 0 : published(peer,peerRevision));
      const bool settled = !cache.HasPendingDirty() && !cache.GetPendingGpuAppliesCount() &&
          !cache.GetRemeshDeferredCount() && credits.GpuPendingBytes() == baseline &&
          glGetError() == GL_NO_ERROR;
      std::cout << "replacement_publish mode=" << mode << " phase=" << phase
                << " current=" << current << " settled=" << settled << std::endl;
      Expect(current && settled, "old packed work cannot publish over replacement");
    }
}

static void TestOldGpuNewGpuOwner(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for(int phase=0;phase<3;++phase) {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    world.SetBlock({8,8,8},kStone);
    const glm::ivec3 root(0);
    DeferredTestMesher backend;
    UChunkMeshCache cache;
    auto settings=MakeFrustumMeshSettings();
    settings.AsyncMeshing=true; settings.GpuPackedMeshing=true;
    settings.FrustumCulling=false; settings.Lighting=LightingMode::Flat;
    cache.SetRenderSettings(settings); cache.SetMesherBackend(&backend);
    cache.SetMeshRebuildFocus(root,4,1);
    const auto capture=[&]() {
      UFlatLightingPipeline flat;flat.FillAllLoadedChunks(world);
      const auto *chunk=world.GetChunkManager().GetChunk(root);
      const auto epoch=cache.GetCaptureStore().WorldEpoch();
      auto &d=cache.GetRenderDemandStore();
      d.NoteDemand(root,cache.GetChunkMeshRevision(root),chunk->GetLightFieldRevision(),
          0,1.0,epoch,chunk->GetIncarnation());
      d.NoteLightCalculationSettled(root,epoch,chunk->GetIncarnation(),
          chunk->GetLightFieldRevision(),chunk->GetBlockIdRevision());
      return ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache,world,root);
    };
    cache.MarkDirtyPriority(root);
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache,capture(),registry);
    if(phase>0) {
      ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache,registry);glFinish();
      if(phase==2) Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache,registry),
          "old GPU reaches Kicked before new GPU owner");
    }
    world.SetBlock({12,8,8},kStone);
    cache.InvalidateInFlightMeshBuild(root);
    auto newer=capture();
    Expect(cache.GetCaptureStore().TryCommit(root,newer.sourceRevision,
        newer.sourceWorldEpoch,newer,nullptr),"new GPU owner retains current capture");
    Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(cache,newer,registry) &&
        cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),"new GPU deferred result real worker completes");
    cache.DrainAsyncMeshResults(world,registry,8);
    Expect(cache.GetPendingGpuAppliesCount()==2,"old and new GPU pending owners coexist before retirement");
    std::vector<int> held;
    // New FirstMesh is at queue front: kick it, then retire the old tail.
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache,world,registry);
    const bool pending=cache.GetPendingGpuAppliesCount()==1;
    const bool preserved=cache.GetCaptureStore().TryGet(world,root,newer.sourceRevision).has_value() &&
        !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root) &&
        (pending ? cache.GetInflightSourceRevision(root)==newer.sourceRevision &&
                       cache.IsGpuExtractInFlight(root) && cache.IsPendingGpuApply(root)
                 : cache.IsPublishedMeshCurrentForInputs(root,world));
    if(!preserved) std::cout<<"new_gpu_boundary pending="<<cache.GetPendingGpuAppliesCount()
        <<" active="<<cache.GetInflightSourceRevision(root)<<" expected="<<newer.sourceRevision
        <<" capture="<<cache.GetCaptureStore().TryGet(world,root,newer.sourceRevision).has_value()
        <<" dirty="<<cache.IsChunkMeshDirty(root)<<" raa="<<cache.IsRemeshAfterApplyPending(root)
        <<" extract="<<cache.IsGpuExtractInFlight(root)<<" indexed="<<cache.IsPendingGpuApply(root)<<'\n';
    ChunkMeshCaptureAdmissionTestAccess::ReleaseHeldPackedSlots(cache,held);
    for(int n=0;n<8 && cache.GetPendingGpuAppliesCount();++n) {
      ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache,world,registry);glFinish();
    }
    const bool current=cache.IsPublishedMeshCurrentForInputs(root,world) &&
        cache.GetGpuMeshPipeline()->HasGpuMesh(root) && cache.GetPublishCount(root)==1 &&
        !cache.HasPendingDirty() && !cache.IsRemeshAfterApplyPending(root);
    std::cout<<"old_gpu_new_gpu phase="<<phase<<" preserved="<<preserved<<" current="<<current<<'\n';
    Expect(preserved && current,"old GPU retirement preserves newer actual GPU owner and publication");
  }
}

static void TestOldGpuNewCpuOwner(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage *definitions,
                                  bool settings_switch)
{
  using namespace cutum;
  for (int phase=0; phase<3; ++phase)
    for (const bool edit : {false,true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    world.SetBlock({8,8,8},kStone);
    const glm::ivec3 root(0);
    GatedPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings=MakeFrustumMeshSettings();
    settings.AsyncMeshing=true; settings.GpuPackedMeshing=true;
    settings.FrustumCulling=false; settings.Lighting=LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root,4,1);
    const auto capture=[&]() {
      UFlatLightingPipeline flat; flat.FillAllLoadedChunks(world);
      const auto *chunk=world.GetChunkManager().GetChunk(root);
      const auto epoch=cache.GetCaptureStore().WorldEpoch();
      const auto revision=cache.GetChunkMeshRevision(root);
      auto &d=cache.GetRenderDemandStore();
      d.NoteDemand(root,revision,chunk->GetLightFieldRevision(),0,1.0,epoch,chunk->GetIncarnation());
      d.NoteLightCalculationSettled(root,epoch,chunk->GetIncarnation(),
          chunk->GetLightFieldRevision(),chunk->GetBlockIdRevision());
      return ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache,world,root);
    };
    cache.MarkDirtyPriority(root);
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache,capture(),registry);
    if(phase>0) {
      ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache,registry); glFinish();
      if(phase==2) Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache,registry),
          "mixed owner fixture reaches actual Kicked phase");
    }
    const auto old_revision = cache.GetChunkMeshRevision(root);
    world.SetBlock({12,8,8},kStone);
    if (!settings_switch)
      cache.InvalidateInFlightMeshBuild(root);
    auto newer=capture();
    Expect(!settings_switch || newer.sourceRevision == old_revision,
           "settings control covers a distinct newer job sharing the revision");
    Expect(cache.GetCaptureStore().TryCommit(root,newer.sourceRevision,
        newer.sourceWorldEpoch,newer,nullptr),"mixed owner retains current capture");
    Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
        cache,newer,registry) && mesher.WaitEntered(),"actual newer CPU owner is held at barrier");
    if (settings_switch)
    {
      observation::Counts requests;
      {
        const observation::Scope allocation(0);
        settings.GpuPackedMeshing = false;
        cache.SetRenderSettings(settings);
        cache.DrainPendingGpuMeshes(world, registry, 0, -1.0);
        requests = observation::Snapshot();
      }
      Expect(requests.attempts == 0 && ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2,
             "newer CPU owner lets the obsolete packed result retire without admitting duplicate work");
    }
    else
      ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache,world,registry);
    const bool preserved=cache.HasCpuMeshBuildInFlight(root) &&
        cache.GetInflightSourceRevision(root)==newer.sourceRevision &&
        cache.GetCaptureStore().TryGet(world,root,newer.sourceRevision).has_value() &&
        !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root) &&
        cache.GetPendingGpuAppliesCount()==0;
    if(edit) {world.SetBlock({8,8,12},kStone); cache.MarkDirty(root);}
    const bool genuine=!edit || cache.IsRemeshAfterApplyPending(root);
    mesher.Release();
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "new CPU worker releases explicit barrier");
    cache.DrainAsyncMeshResults(world,registry,8);
    if(edit) {
      auto latest=capture();
      Expect(cache.GetCaptureStore().TryCommit(root,latest.sourceRevision,
          latest.sourceWorldEpoch,latest,nullptr),"real follow-up recaptures input");
      const auto tick=cache.RebuildDirtyChunksWithStats(world,registry,0,8,false,0);
      Expect(tick.Scheduled==1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
          "genuine follow-up actual CPU worker completes");
      cache.DrainAsyncMeshResults(world,registry,8);
    }
    const bool current=cache.IsPublishedMeshCurrentForInputs(root,world) &&
        !cache.HasPendingDirty() && !cache.IsRemeshAfterApplyPending(root) &&
        mesher.builds==(edit?2u:1u);
    std::cout<<"old_gpu_new_cpu phase="<<phase<<" edit="<<edit<<" preserved="<<preserved
             <<" genuine="<<genuine<<" current="<<current;
    if (settings_switch)
      std::cout << " settings_switch=1";
    std::cout << '\n';
    Expect(preserved && genuine && current,"old GPU retirement preserves newer CPU and genuine follow-up");
  }
}
#endif

static bool TestRetryReceiptAndRealRaa(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool all = true;
  for (const bool main_tick : {false, true})
    for (const bool genuine_edit : {false, true})
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.SetBlock({8, 8, 8}, kStone);
      const glm::ivec3 root(0);
      GatedPhysicalMesher rejected_mesher, current_mesher;
      rejected_mesher.Release();
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetRepairGuardWorld(&world);
      cache.SetMesherBackend(&rejected_mesher);
      cache.SetMeshRebuildFocus(root, 4, 1);
      const auto capture = [&]() {
        UFlatLightingPipeline flat;
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        const auto revision = cache.GetChunkMeshRevision(root);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
            0, 1.0, epoch, chunk->GetIncarnation());
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        return ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
      };
      cache.MarkDirtyPriority(root);
      auto input = capture();
      Expect(cache.GetCaptureStore().TryCommit(root, input.sourceRevision,
                 cache.GetCaptureStore().WorldEpoch(), input, nullptr), "retry fixture commits valid captured input");
      UPipelineAdmission::Get().SetResultCap(0);
      const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
      Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "old actual CPU job creates result-rejection receipt");
      UPipelineAdmission::Get().SetResultCap(128 * 1024 * 1024);
      Expect(cache.GetMeshCompletedSize() == 0 && !cache.HasCpuMeshBuildInFlight(root),
             "failed old result has no executable CPU owner before reissue");
      world.SetBlock({12, 8, 8}, kStone);
      cache.InvalidateInFlightMeshBuild(root);
      cache.SetMesherBackend(&current_mesher);
      Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
                 cache, capture(), registry) && current_mesher.WaitEntered(),
             "newer actual CPU job owns target before old receipt consumption");
      const auto current_request = cache.GetInflightSourceRevision(root);
      if (main_tick) cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
      else cache.DrainAsyncMeshResults(world, registry, 0);
      const bool coalesced = cache.HasCpuMeshBuildInFlight(root) &&
          cache.GetInflightSourceRevision(root) == current_request &&
          !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root);
      if (genuine_edit)
      {
        world.SetBlock({8, 8, 12}, kStone);
        for (int duplicate = 0; duplicate < 6; ++duplicate) cache.MarkDirty(root);
      }
      const bool real_debt = !genuine_edit || cache.IsRemeshAfterApplyPending(root);
      current_mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !current_mesher.timed_out,
             "current worker exits behind explicit mutation barrier");
      cache.DrainAsyncMeshResults(world, registry, 8);
      bool current = false;
      if (genuine_edit)
      {
        const bool returned = cache.IsChunkMeshDirty(root);
        auto latest = capture();
        Expect(cache.GetCaptureStore().TryCommit(root, latest.sourceRevision,
                   cache.GetCaptureStore().WorldEpoch(), latest, nullptr),
               "real RAA follow-up captures latest geometry");
        const auto retry = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "real RAA current follow-up computes");
        cache.DrainAsyncMeshResults(world, registry, 8);
        current = returned && retry.Scheduled == 1 && current_mesher.builds == 2;
      }
      else current = current_mesher.builds == 1;
      current = current && cache.IsPublishedMeshCurrentForInputs(root, world) &&
          !cache.HasPendingDirty() && !cache.IsRemeshAfterApplyPending(root);
      std::cout << "retry_raa main=" << main_tick << " edit=" << genuine_edit
                << " coalesced=" << coalesced << " real_debt=" << real_debt
                << " current=" << current << " builds=" << current_mesher.builds << '\n';
      all = all && coalesced && real_debt && current;
    }
  return all;
}

static bool TestMeshAdmissionOwnerLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  const auto reset = [&]() {
    credits.SetWorkSlotCap(8);
    credits.SetSnapshotCap(96 * 1024 * 1024);
    credits.SetResultCap(128 * 1024 * 1024);
  };
  reset();
  bool all = true;
  for (int mode = 0; mode < 4; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 target(2, 0, 0), other(3, 0, 0);
    for (auto coord : {target, other}) world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    GatedPhysicalMesher mesher;
    if (mode != 2) mesher.Release();
    UAsyncMeshBuilder builder(1);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(4);
    MeshBuilderAdmissionTestAccess::LimitPool(builder);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.EnqueueDetailed(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
    };
    if (mode == 2)
    {
      Expect(submit(target, 930) == MeshEnqueueResult::Accepted && mesher.WaitEntered() &&
                 submit(other, 932) == MeshEnqueueResult::Accepted,
             "worker refusal fixture has exact running owner and full queued slot");
    }
    const auto snapshots = credits.SnapshotPendingBytes();
    const auto slots = credits.WorkSlotsInUse();
    const auto results = credits.ResultPendingBytes();
    if (mode == 0) credits.SetWorkSlotCap(0);
    if (mode == 1) credits.SetSnapshotCap(0);
    if (mode == 3) credits.SetResultCap(0);
    const auto outcome = submit(target, 931);
    const auto expected = mode == 0 ? MeshEnqueueResult::WorkSlotRejected :
        mode == 1 ? MeshEnqueueResult::SnapshotBudgetRejected :
        mode == 2 ? MeshEnqueueResult::WorkerPoolRejected : MeshEnqueueResult::Accepted;
    bool good = outcome == expected;
    if (mode != 3)
      good = good && credits.SnapshotPendingBytes() == snapshots &&
          credits.WorkSlotsInUse() == slots && credits.ResultPendingBytes() == results &&
          builder.IsInFlight(target) == (mode == 2);
    mesher.Release();
    Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "admission fixture workers retire behind bounded barrier");
    reset();
    auto completed = builder.DrainCompleted(4);
    if (mode == 2)
      good = good && std::any_of(completed.begin(), completed.end(), [](const auto &r) {
        return r.sourceRevision == 930;
      });
    const auto retry = builder.TakeOverflowCoords();
    good = good && (mode == 3 ? retry.size() == 1 && retry[0] == target : retry.empty());
    completed.clear();
    good = good && credits.SnapshotPendingBytes() == 0 && credits.WorkSlotsInUse() == 0 &&
        credits.ResultPendingBytes() == 0;
    world.SetBlock(target * CHUNK_SIZE + glm::ivec3(12, 8, 8), kStone);
    Expect(submit(target, 933) == MeshEnqueueResult::Accepted &&
               builder.WaitIdleFor(std::chrono::seconds(5)),
           "post-refusal current demand reaches actual worker");
    auto current = builder.DrainCompleted(1);
    std::size_t indices = 0;
    if (current.size() == 1)
      for (const auto &batch : current[0].batches) indices += batch.indices.size();
    good = good && current.size() == 1 && current[0].sourceRevision == 933 && indices > 36;
    std::cout << "mesh_admission_owner mode=" << mode << " outcome=" << static_cast<int>(outcome)
              << " good=" << good << '\n';
    all = all && good;
  }
  reset();
  return all;
}

static void TestCpuMeshBeforeResultCredit(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  const auto baseline = credits.ReadReservations();
  const auto geometry_upper = UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper();
  Expect(baseline.result_bytes == 0 && baseline.result_limit > 0,
         "CPU mesh fixture starts with no results and a healthy result limit");
  for (const bool mixed : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(0);
    const std::array<BlockId, 3> materials{kStone, kSolidGlass, kWater};
    std::size_t cross_count = 0;
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x)
        {
          const std::size_t index = x + y * CHUNK_SIZE + z * CHUNK_SIZE * CHUNK_SIZE;
          if ((x + y + z) % 2 == 0)
          {
            world.SetBlock({x, y, z}, mixed ? materials[index % materials.size()] : kStone);
          }
          else if (mixed && index % 3 == 0)
          {
            world.SetBlock({x, y, z}, kTallGrass);
            ++cross_count;
          }
        }

    const auto capture = [&](uint64_t revision) {
      return ChunkMeshSnapshot::Capture(world, coord, revision, nullptr, nullptr,
                                        MeshLightInputs::PhysicalField);
    };
    auto input = capture(1201);
    catalog_queue_test::Gate gate;
    UAsyncMeshBuilder builder(1);
    MeshBuilderAdmissionTestAccess::BlockWorker(builder, gate);
    gate.Wait();
    credits.SetResultCap(0);
    Expect(builder.EnqueueDetailed(std::move(input), registry, true) == MeshEnqueueResult::Accepted,
           "CPU mesh fixture queues the stock worker behind the gate at zero result capacity");
    Expect(credits.WorkSlotsInUse() == baseline.work_slots + 1 &&
               credits.SnapshotPendingBytes() == baseline.snapshot_bytes + sizeof(ChunkMeshSnapshot),
           "the submission holds a work slot and a snapshot before measurement begins");

    observation::Counts counts;
    bool idle = false;
    {
      const observation::Scope observe;
      gate.Release();
      idle = builder.WaitIdleFor(std::chrono::seconds(5));
      counts = observation::Snapshot();
    }
    Expect(idle && counts.refusals == 0 && counts.attempts > 0 &&
               counts.peak > counts.max_request && counts.live == 0 && counts.blocks == 0,
           "multiple ordinary heap requests overlap during CPU meshing and retire on refusal");
    const auto retries = builder.SnapshotOverflowRetries();
    Expect(builder.GetCompletedSize() == 0 && retries.size() == 1 &&
               retries.front().coord == coord && builder.OwnsOverflowRetry(retries.front()) &&
               credits.WorkSlotsInUse() == baseline.work_slots &&
               credits.SnapshotPendingBytes() == baseline.snapshot_bytes && credits.ResultPendingBytes() == 0,
           "the refused result retires the submitted reservations and keeps one exact retry");

    credits.SetResultCap(baseline.result_limit);
    Expect(builder.EnqueueDetailed(capture(1202), registry, true) == MeshEnqueueResult::Accepted &&
               builder.WaitIdleFor(std::chrono::seconds(5)),
           "current stock CPU work completes after the result limit is restored");
    const auto admitted_bytes = credits.ResultPendingBytes();
    Expect(counts.peak > admitted_bytes &&
               (!geometry_upper.supported || (!geometry_upper.overflow && counts.peak <= geometry_upper.requested)),
           "result credits omit active geometry overlap and the stock source envelope covers the measured peak");
    auto completed = builder.DrainCompleted(1);
    Expect(completed.size() == 1 && completed.front().coord == coord &&
               completed.front().sourceRevision == 1202 && completed.front().jobId != retries.front().job_id &&
               !completed.front().GpuExtractPending && completed.front().ResultCredit &&
               completed.front().ResultCredit->Held() && admitted_bytes > 0 &&
               credits.ResultPendingBytes() == admitted_bytes && builder.SnapshotOverflowRetries().empty(),
           "the replacement owns one real CPU result and transfers its credit to the caller");
    const auto &result = completed.front();
    std::size_t quads = 0;
    for (const auto &batch : result.batches)
      quads += batch.indices.size() / 6;
    const auto cross = result.crossCenters.find(kTallGrass);
    Expect(quads > 512 && result.batches.size() == (mixed ? materials.size() : 1) &&
               (mixed ? result.crossCenters.size() == 1 && cross != result.crossCenters.end() &&
                            cross->second.size() == cross_count
                      : result.crossCenters.empty()),
           "the recovered scene exercises quad growth and the authored material and cross groups");
    completed.clear();
    Expect(credits.ResultPendingBytes() == baseline.result_bytes &&
               credits.WorkSlotsInUse() == baseline.work_slots &&
               credits.SnapshotPendingBytes() == baseline.snapshot_bytes && !builder.OwnsJobOrRetry(coord),
           "releasing the delivered result retires its credit and all remaining ownership");
    std::cout << "mesh_pre_credit scene=" << (mixed ? "mixed" : "checkerboard")
              << " quads=" << quads << " crosses=" << cross_count << " attempts=" << counts.attempts
              << " peak_requested=" << counts.peak << " largest_request=" << counts.max_request
              << " end_requested=" << counts.live << " result_credit=" << admitted_bytes
              << " stock_geometry_upper=" << geometry_upper.requested << '\n';
  }
}

static size_t TestMeshWorkerAllocationRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    bool replace, size_t prefix, bool original = false)
{
  using namespace cutum;
  const glm::ivec3 target(0), peer(3, 0, 0);
  const auto predecessor = replace ? target : peer;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (const auto coord : {target, peer})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
  auto &credits = UPipelineAdmission::Get();
  const auto base_slots = credits.WorkSlotsInUse();
  const auto base_bytes = credits.SnapshotPendingBytes();
  const auto base_results = credits.ResultPendingBytes();
  GatedPhysicalMesher mesher;
  UAsyncMeshBuilder builder(1);
  builder.SetMesher(&mesher);
  const auto capture = [&](glm::ivec3 coord, uint64_t revision)
  {
    return ChunkMeshSnapshot::Capture(world, coord, revision, nullptr, nullptr,
                                      MeshLightInputs::PhysicalField);
  };
  Expect(builder.EnqueueDetailed(capture(predecessor, 901), registry) ==
             MeshEnqueueResult::Accepted && mesher.WaitEntered(),
         "worker allocation fixture pins one real predecessor");
  const auto predecessor_storage = builder.InspectTaskStorage();
  Expect(predecessor_storage.live_allocations == 1 && predecessor_storage.live_bytes >= sizeof(ChunkMeshSnapshot),
         "the running predecessor owns one counted snapshot task");
  auto input = capture(target, 902);
  auto outcome = MeshEnqueueResult::WorkerPoolRejected;
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope observe(prefix);
    try
    {
      outcome = builder.EnqueueDetailed(std::move(input), registry);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  const auto held_slots = credits.WorkSlotsInUse() - base_slots;
  const auto held_bytes = credits.SnapshotPendingBytes() - base_bytes;
  const auto task_storage = builder.InspectTaskStorage();
  const bool target_active = builder.IsInFlight(target);
  mesher.Release();
  Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
         "worker fixture retires its gated tasks");
  auto completed = builder.DrainCompleted(4);
  const auto has_revision = [&](uint64_t revision)
  {
    return std::any_of(completed.begin(), completed.end(), [&](const auto &result)
                       { return result.sourceRevision == revision; });
  };
  if (original)
  {
    Expect(threw && counts.refusals == 1, "initial allocation failure escapes submission");
    if (prefix == 0)
      Expect(held_slots == 2 && has_revision(901), "first failure leaks a work slot");
    else if (prefix == 1)
      Expect(held_bytes == 2 * sizeof(ChunkMeshSnapshot) && has_revision(901),
             "second failure leaks a snapshot reservation");
    else
      Expect(!has_revision(901) && !has_revision(902) && target_active,
             "failed closure construction replaces the live job without a successor");
    std::cout << "mesh_worker_allocation_original prefix=" << prefix
              << " threw=1 slots=" << held_slots << " snapshot_bytes=" << held_bytes
              << " predecessor=" << has_revision(901) << '\n';
    return counts.attempts;
  }

  const bool refused = prefix != SIZE_MAX;
  Expect(!threw && outcome == (refused ? MeshEnqueueResult::AllocationRejected
                                      : MeshEnqueueResult::Accepted) &&
             (counts.refusals > 0) == refused && target_active == (!refused || replace) &&
             held_slots == (refused ? 1u : 2u) &&
             held_bytes == held_slots * sizeof(ChunkMeshSnapshot) &&
             task_storage.live_allocations == held_slots &&
             task_storage.live_bytes == held_slots * predecessor_storage.live_bytes &&
             has_revision(901) == (refused || !replace) && has_revision(902) == !refused,
         "failed admission preserves the predecessor or healthy admission installs its successor");
  completed.clear();
  const auto retired_task_storage = builder.InspectTaskStorage();
  Expect(credits.WorkSlotsInUse() == base_slots &&
             credits.SnapshotPendingBytes() == base_bytes &&
             credits.ResultPendingBytes() == base_results &&
             retired_task_storage.live_allocations == 0 && retired_task_storage.live_bytes == 0 &&
             !builder.IsInFlight(target),
         "drained results release all admission backing");
  if (!refused)
  {
    std::cout << "mesh_worker_allocation replace=" << replace
              << " prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
    std::cout << "mesh_snapshot_tasks replace=" << replace << " task_count=" << task_storage.live_allocations
              << " single_task=" << predecessor_storage.live_bytes << " cohort=" << task_storage.live_bytes
              << " retired=" << retired_task_storage.live_bytes << '\n';
  }
  return counts.attempts;
}

static size_t TestCacheWorkerAllocationRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, size_t prefix)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.SetBlock({8, 8, 8}, kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  GatedPhysicalMesher mesher;
  mesher.Release();
  catalog_queue_test::Gate gate;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(root, 4, 1);
  cache.MarkDirtyPriority(root);
  const auto revision = cache.GetChunkMeshRevision(root);
  const auto age = cache.GetDirtyQueueAgeFrames(root);
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  auto &capture = cache.GetCaptureStore();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    capture.WorldEpoch(), chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(root, capture.WorldEpoch(), chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  auto input = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
      cache, world, root, revision);
  Expect(input.has_value(), "cache-to-worker fixture holds a real capture");
  ChunkMeshCaptureAdmissionTestAccess::GateOneCpuWorker(cache, gate);
  auto &credits = UPipelineAdmission::Get();
  const auto slots = credits.WorkSlotsInUse();
  const auto bytes = credits.SnapshotPendingBytes();
  const auto results = credits.ResultPendingBytes();
  auto submitted = MeshEnqueueResult::WorkerPoolRejected;
  observation::Counts counts;
  {
    const observation::Scope observations(prefix);
    submitted = ChunkMeshCaptureAdmissionTestAccess::ScheduleCpu(
        cache, std::move(*input), registry);
    counts = observation::Snapshot();
  }
  const bool refused = prefix != SIZE_MAX;
  Expect(submitted == (refused ? MeshEnqueueResult::AllocationRejected
                              : MeshEnqueueResult::Accepted) &&
             (counts.refusals > 0) == refused &&
             cache.IsChunkMeshDirty(root) == refused &&
             cache.HasCpuMeshBuildInFlight(root) != refused &&
             cache.GetInflightSourceRevision(root) == (refused ? 0 : revision) &&
             cache.WasScheduledThisFrame(root) != refused &&
             ChunkMeshCaptureAdmissionTestAccess::HasFirstMeshWatch(cache, root) != refused &&
             credits.WorkSlotsInUse() == slots + (refused ? 0 : 1) &&
             credits.SnapshotPendingBytes() == bytes + (refused ? 0 : sizeof(ChunkMeshSnapshot)) &&
             credits.ResultPendingBytes() == results &&
             capture.TryGet(world, root, revision) &&
             (!refused || cache.GetDirtyQueueAgeFrames(root) == age),
         "cache retains capture, original dirty lane and charges when worker handoff refuses");
  gate.Release();
  if (refused)
    Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1,
           "ordinary tick recovers the original request without new ingress");
  Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "the cache fixture drains its worker");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPublishCount(root) == 1 && cache.IsPublishedMeshCurrentForInputs(root, world) &&
             mesher.builds == 1 && !cache.HasPendingDirty() &&
             credits.WorkSlotsInUse() == slots && credits.SnapshotPendingBytes() == bytes &&
             credits.ResultPendingBytes() == results,
         "one current result publishes and releases the worker reservations");
  if (!refused)
  {
    std::cout << "mesh_cache_worker_allocation prefixes=" << counts.attempts
              << " peak=" << counts.peak << '\n';
  }
  return counts.attempts;
}

static bool TestCacheMeshAdmissionDebt(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  bool all = true;
  for (int mode = 0; mode < 3; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 root(0);
    world.SetBlock({8, 8, 8}, kStone);
    GatedPhysicalMesher mesher;
    mesher.Release();
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    UFlatLightingPipeline flat;
    flat.FillAllLoadedChunks(world);
    cache.MarkDirtyPriority(root);
    const auto revision = cache.GetChunkMeshRevision(root);
    const auto *chunk = world.GetChunkManager().GetChunk(root);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
        0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, root, revision).has_value(), "cache refusal fixture starts with valid capture");
    if (mode == 0) credits.SetWorkSlotCap(0);
    if (mode == 1) credits.SetSnapshotCap(0);
    if (mode == 2) credits.SetResultCap(0);
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "cache refusal worker phase finishes");
    credits.SetWorkSlotCap(8);
    credits.SetSnapshotCap(96 * 1024 * 1024);
    credits.SetResultCap(128 * 1024 * 1024);
    cache.DrainAsyncMeshResults(world, registry, 0);
    const bool retained = cache.IsChunkMeshDirty(root) && !cache.HasCpuMeshBuildInFlight(root) &&
        !cache.HasInflightMeshBuild(root) && cache.GetChunkMeshRevision(root) == revision;
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, root, cache.GetChunkMeshRevision(root)).has_value(),
           "retained admission debt can recapture current input without fresh MarkDirty");
    const auto retry = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "cache refusal successor worker finishes");
    cache.DrainAsyncMeshResults(world, registry, 8);
    const bool current = retry.Scheduled == 1 && cache.IsPublishedMeshCurrentForInputs(root, world);
    std::cout << "cache_admission_debt mode=" << mode << " scheduled=" << tick.Scheduled
              << " retained=" << retained << " successor=" << current << '\n';
    all = all && retained && current;
  }
  return all;
}

static bool TestCaptureStoreDemandLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  bool all = true;
  for (int mode = 0; mode < 4; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 root(0);
    world.SetBlock({8, 8, 8}, kStone);
    GatedPhysicalMesher mesher;
    mesher.Release();
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    UFlatLightingPipeline flat;
    flat.FillAllLoadedChunks(world);
    cache.MarkDirtyPriority(root);
    const auto revision = cache.GetChunkMeshRevision(root);
    const auto *chunk = world.GetChunkManager().GetChunk(root);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
        0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    auto &store = cache.GetCaptureStore();
    const auto baseline = credits.SnapshotPendingBytes();
    bool boundary = false;
    if (mode == 0)
    {
      credits.SetSnapshotCap(baseline);
      boundary = !ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
          cache, world, root, revision) && store.Size() == 0;
    }
    else
    {
      Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
          cache, world, root, revision).has_value(), "capture lifecycle initial capture");
      if (mode == 1)
      {
        const auto evictions = store.CapacityEvictions();
        for (size_t n = 0; n < UMeshCaptureStore::kMaxRetainedEntries; ++n)
          Expect(store.CaptureAndStore(world, {static_cast<int>(n + 4), 0, 0}, 1).has_value(),
                 "capacity fixture uses actual main-thread captures");
        boundary = store.Size() == UMeshCaptureStore::kMaxRetainedEntries &&
            store.CapacityEvictions() == evictions + 1 && !store.TryGet(world, root, revision);
      }
      else if (mode == 2)
      {
        const auto evictions = store.PressureEvictions();
        credits.SetSnapshotCap(baseline + kEstimatedChunkSnapshotBytes);
        boundary = store.CaptureAndStore(world, {4, 0, 0}, 1).has_value() &&
            store.PressureEvictions() == evictions + 1 && !store.TryGet(world, root, revision);
      }
      else
      {
        const auto evictions = store.StaleEntryEvictions();
        world.SetBlock({10, 8, 8}, kStone);
        flat.FillAllLoadedChunks(world);
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        boundary = !store.TryGet(world, root, revision) &&
            store.StaleEntryEvictions() == evictions + 1;
      }
    }
    credits.SetSnapshotCap(96 * 1024 * 1024);
    const bool retained = cache.IsChunkMeshDirty(root) &&
        cache.GetChunkMeshRevision(root) == revision && !cache.HasInflightMeshBuild(root);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
        cache, world, root, revision).has_value(), "capture lifecycle recaptures without new dirty ingress");
    const auto retry = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "capture lifecycle successor finishes");
    cache.DrainAsyncMeshResults(world, registry, 8);
    const bool current = retry.Scheduled == 1 && cache.IsPublishedMeshCurrentForInputs(root, world);
    std::cout << "capture_store_lifetime mode=" << mode << " boundary=" << boundary
              << " retained=" << retained << " current=" << current << '\n';
    all = all && boundary && retained && current;
  }
  return all;
}

enum class WorkerCaptureProbe { Admission, Delivery, Eviction, Stale };

static size_t TestWorkerCaptureHandoff(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions,
                                       WorkerCaptureProbe probe, size_t prefix)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  const glm::ivec3 coord(0), voxel(8);
  world.SetBlock(voxel, kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  cache.MarkDirtyPriority(coord);
  Access::EnableWorker(cache);
  const auto revision = cache.GetChunkMeshRevision(coord);
  auto &admission = UPipelineAdmission::Get();
  const auto initial_bytes = admission.SnapshotPendingBytes();
  const auto empty_sources = cache.InspectPublicationStorage({});
  const auto prefetch = [&] { cache.PrefetchMeshCapture(world, coord, &registry); };
  const auto drain = [&] { Access::DrainWorker(cache, world, registry); };

  observation::Counts counts;
  if (probe == WorkerCaptureProbe::Admission)
  {
    {
      observation::Scope allocate(prefix);
      prefetch();
      counts = observation::Snapshot();
    }
    if (prefix != SIZE_MAX)
    {
      Expect(counts.refusals == 1 && cache.IsChunkMeshDirty(coord) &&
                 cache.GetChunkMeshRevision(coord) == revision &&
                 !cache.HasPendingCaptureWork(coord) &&
                 !Access::WorkerPacketExists(cache, coord) &&
                 admission.SnapshotPendingBytes() == initial_bytes,
             "refused worker admission leaves the exact Dirty request and restores the snapshot budget");
      prefetch();
    }
  }
  else
    prefetch();
  Expect(Access::WaitForCaptureWorker(cache), "real capture worker completes the accepted packet");
  const auto id = Access::WorkerCaptureId(cache, coord);
  Expect(id != 0 && Access::WorkerPacketExists(cache, coord) &&
             admission.SnapshotPendingBytes() == initial_bytes + kEstimatedChunkSnapshotBytes,
         "ready worker packet retains the byte credit until cache publication");

  if (probe == WorkerCaptureProbe::Stale)
  {
    world.SetBlock(voxel, BLOCK_AIR);
    drain();
    Expect(!cache.HasPendingCaptureWork(coord) && !Access::WorkerPacketExists(cache, coord) &&
               cache.IsChunkMeshDirty(coord) && admission.SnapshotPendingBytes() == initial_bytes,
           "a world edit retires the old ready packet while the Dirty request survives");
    std::cout << "cache_worker_capture_stale credit_released=1 dirty=1\n";
    return 0;
  }

  if (probe == WorkerCaptureProbe::Delivery || probe == WorkerCaptureProbe::Eviction)
  {
    {
      observation::Scope allocate(prefix);
      drain();
      counts = observation::Snapshot();
    }
    if (prefix != SIZE_MAX)
    {
      Expect(counts.refusals == 1 && Access::WorkerCaptureId(cache, coord) == id &&
                 Access::WorkerPacketExists(cache, coord) &&
                 !Access::WorkerCaptureReady(cache, coord) &&
                 !cache.GetCaptureStore().TryGet(world, coord, revision) &&
                 admission.SnapshotPendingBytes() == initial_bytes + kEstimatedChunkSnapshotBytes,
             "refused cache delivery retains the same ready packet and credit");
      if (probe == WorkerCaptureProbe::Eviction)
      {
        {
          observation::Scope allocate(0);
          drain();
          Expect(observation::Snapshot().refusals == 1, "repeat eviction control refuses delivery");
        }
        cache.RemoveChunk(coord);
        world.GetChunkManager().RemoveChunk(coord);
        drain();
        Expect(!cache.HasPendingCaptureWork(coord) && !Access::WorkerPacketExists(cache, coord) &&
                   admission.SnapshotPendingBytes() == initial_bytes,
               "eviction retires the repeatedly refused ready result and its credit");
        std::cout << "cache_worker_capture_evict refusals=2 credit_released=1\n";
        return 0;
      }
      drain();
    }
  }
  else
    drain();

  Expect(Access::WorkerCaptureId(cache, coord) == 0 && !Access::WorkerPacketExists(cache, coord) &&
             Access::WorkerCaptureReady(cache, coord) && cache.GetCaptureStore().TryGet(world, coord, revision) &&
             admission.SnapshotPendingBytes() == initial_bytes + kEstimatedChunkSnapshotBytes,
         "cache commit transfers the actual packet and its original credit to retained storage");
  if (probe == WorkerCaptureProbe::Delivery && prefix == SIZE_MAX)
  {
    const auto captured = cache.InspectPublicationStorage({});
    Expect(captured.capture_cache.entries == 1 && captured.capture_cache.credits == 1 &&
               (!captured.capture_cache.backing.supported ||
                captured.capture_cache.backing.requested > empty_sources.capture_cache.backing.requested),
           "phase census visits the actual retained capture and its guard");
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                      epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "ordinary scheduling consumes the worker capture for one real mesh build");
    const auto completed = cache.InspectPublicationStorage({});
    Expect(completed.completed_results == 1 && completed.completed_result_credits == 1 &&
               completed.completed_slot_capacity >= completed.completed_results &&
               (!completed.completed_result_backing.supported ||
                completed.completed_result_backing.requested > sizeof(UPipelineCreditGuard)),
           "phase census reads the completed queue's real CPU backing separately from inline slots");
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) == 1 &&
               mesher.builds == 1 && !cache.HasPendingCaptureWork(coord),
           "normal delivery publishes the mesh built from the captured section");
    const auto published = cache.InspectPublicationStorage({});
    Expect(published.completed_results == 0 && published.completed_result_credits == 0 &&
               published.completed_result_backing.requested == 0 &&
               completed.completed_result_slots.requested == published.completed_result_slots.requested,
           "normal delivery retires the queue backing and preserves reusable slots");
    std::cout << "retained_mesh_phase completed=1 after_delivery=0 capture_heap="
              << captured.capture_cache.backing.requested
              << " completed_heap=" << completed.completed_result_backing.requested
              << " slots_heap=" << completed.completed_result_slots.requested << '\n';
  }
  cache.RemoveChunk(coord);
  Expect(!cache.HasPendingCaptureWork(coord) && admission.SnapshotPendingBytes() == initial_bytes,
         "eviction releases any retained cache credit exactly once");
  if (prefix == SIZE_MAX)
    std::cout << "cache_worker_capture_" << (probe == WorkerCaptureProbe::Admission ? "admission" : "delivery")
              << " prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

enum class CaptureAdmissionPath { Store, Prefetch, Schedule };

static size_t TestCaptureAllocationRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    CaptureAdmissionPath path, size_t prefix, bool baseline = false)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0), peer(3, 0, 0);
  for (const auto coord : {root, peer})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  GatedPhysicalMesher mesher;
  mesher.Release();
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(root, 4, 1);
  cache.MarkDirtyPriority(root);
  auto &store = cache.GetCaptureStore();
  auto &credits = UPipelineAdmission::Get();
  const size_t before = credits.SnapshotPendingBytes();
  const auto revision = cache.GetChunkMeshRevision(root);
  constexpr uint64_t peer_revision = 7;
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
             cache, world, peer, peer_revision) &&
             store.Size() == 1 && store.TryGet(world, peer, peer_revision) &&
             credits.SnapshotPendingBytes() == before + kEstimatedChunkSnapshotBytes,
         "a resident peer owns its original capture and snapshot credit");
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  const auto epoch = store.WorldEpoch();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    epoch, chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  ChunkMeshCaptureAdmissionTestAccess::ReserveOneCapture(cache);
  bool ready = false;
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope allocation(prefix);
    try
    {
      switch (path)
      {
      case CaptureAdmissionPath::Store:
        ready = store.CaptureAndStore(world, root, revision).has_value();
        break;
      case CaptureAdmissionPath::Prefetch:
        cache.PrefetchMeshCapture(world, root, &registry);
        ready = store.Size() == 2;
        break;
      case CaptureAdmissionPath::Schedule:
        ready = ChunkMeshCaptureAdmissionTestAccess::Acquire(cache, world, registry, root);
        break;
      }
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  const size_t held_credit = credits.SnapshotPendingBytes() - before;
  if (baseline)
  {
    Expect(threw && counts.refusals == 1 && store.Size() == 1,
           "the original capture refusal escapes its entry point");
    const bool leaked = held_credit == 2 * kEstimatedChunkSnapshotBytes;
    Expect(leaked == (path == CaptureAdmissionPath::Store),
           "the original store leaks its new credit before constructing its guard");
    std::cout << "capture_allocation_original path=" << int(path)
              << " threw=1 leaked_credit=" << leaked << '\n';
    return counts.attempts;
  }
  const bool refused = prefix != SIZE_MAX;
  Expect(!threw && (counts.refusals > 0) == refused && ready != refused &&
             store.Size() == (refused ? 1u : 2u) &&
             held_credit == store.Size() * kEstimatedChunkSnapshotBytes &&
             store.TryGet(world, peer, peer_revision) && cache.IsChunkMeshDirty(root) &&
             cache.GetChunkMeshRevision(root) == revision,
         "capture refusal keeps the exact Dirty request, peer capture and owned credits");

  const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
  Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "ordinary scheduling consumes the retained request without new ingress");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPublishCount(root) == 1 && !cache.IsChunkMeshDirty(root) &&
             cache.IsPublishedMeshCurrentForInputs(root, world) &&
             !cache.HasInflightMeshBuild(root),
         "capture recovery publishes one current mesh");
  cache.RemoveChunk(root);
  cache.RemoveChunk(peer);
  Expect(store.Size() == 0 && credits.SnapshotPendingBytes() == before,
         "capture eviction releases both actual credits");
  if (!refused)
  {
    std::cout << "capture_allocation path=" << int(path) << " prefixes=" << counts.attempts
              << " peak=" << counts.peak << '\n';
  }
  return counts.attempts;
}

static void TestSaturatedCaptureCommit(bool baseline = false)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UMeshCaptureStore store;
  constexpr auto cap = UMeshCaptureStore::kMaxRetainedEntries;
  constexpr uint64_t revision = 7;
  for (size_t n = 0; n <= cap; ++n)
    world.SetBlock({static_cast<int>(n) * CHUNK_SIZE + 8, 8, 8}, kStone);
  for (size_t n = 0; n < cap; ++n)
  {
    const glm::ivec3 coord(static_cast<int>(n), 0, 0);
    auto snapshot = ChunkMeshSnapshot::Capture(world, coord, revision);
    Expect(store.TryCommit(coord, revision, store.WorldEpoch(), std::move(snapshot)),
           "fill the real capture cache to its fixed limit");
  }
  const glm::ivec3 target(static_cast<int>(cap), 0, 0);
  auto snapshot = ChunkMeshSnapshot::Capture(world, target, revision);
  Expect(snapshot.InputsStillValid(world) &&
             store.TryGet(world, glm::ivec3(0), revision),
         "capacity control starts with current resident inputs");
  // Inspecting the first record refreshes its age. The next oldest is the victim.
  const glm::ivec3 victim(1, 0, 0);
  bool accepted = false;
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope refused(0);
    try
    {
      accepted = store.TryCommit(target, revision, store.WorldEpoch(), std::move(snapshot));
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (baseline)
  {
    Expect(threw && !accepted && counts.refusals == 1 && store.Size() == cap - 1 &&
               store.CapacityEvictions() == 1 && !store.TryGet(world, target, revision) &&
               !store.TryGet(world, victim, revision),
           "original insertion evicts a capture before a refused replacement can enter");
    std::cout << "capture_saturated_original size=" << store.Size()
              << " threw=1 evicted_before_insert=1\n";
    return;
  }
  const bool target_current = store.TryGet(world, target, revision).has_value();
  const bool victim_current = store.TryGet(world, victim, revision).has_value();
  const bool full = !threw && accepted && counts.attempts == 0 && store.Size() == cap &&
                    store.CapacityEvictions() == 1 && target_current && !victim_current;
  if (!full)
    std::cerr << "capture_saturated observed accepted=" << accepted << " threw=" << threw
              << " attempts=" << counts.attempts << " size=" << store.Size()
              << " capacity_evictions=" << store.CapacityEvictions()
              << " target=" << target_current << " victim=" << victim_current << '\n';
  Expect(full,
         "replacement at capacity reuses the oldest node without a transient allocation");
  std::cout << "capture_saturated_commit size=" << store.Size()
            << " attempts=" << counts.attempts << " evictions=1\n";
}

static void TestOutsideRadiusCpuMeshLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool boundaries = true;
  // no predecessor; retained predecessor; explicit lease; stale-light lease;
  // stale-light debt beyond its bounded protection ring.
  for (int mode = 0; mode < 5; ++mode)
    for (const bool completed : {false, true})
    {
      const bool predecessor = mode == 1 || mode == 3 || mode == 4;
      const bool protected_job = mode == 2 || mode == 3;
      const glm::ivec3 root(0), focus(mode == 4 ? 32 : 2, 0, 0);
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.SetBlock({8, 8, 8}, kStone);
      GatedPhysicalMesher mesher;
      if (completed) mesher.Release();
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetMeshRebuildFocus(root, 4, 1);
      UFlatLightingPipeline flat;
      if (predecessor)
      {
        flat.FillAllLoadedChunks(world);
        cache.RebuildChunkImmediate(world, registry, root);
        Expect(cache.HasDrawableGreedyMesh(root), "outside-radius fixture retains actual predecessor");
        world.SetBlock({12, 8, 8}, kStone);
      }
      const auto initial_publications = cache.GetPublishCount(root);
      cache.SetMesherBackend(&mesher);
      const auto schedule = [&]() {
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        const auto revision = cache.GetChunkMeshRevision(root);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
            0, 1.0, epoch, chunk->GetIncarnation());
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                   cache, world, root, revision).has_value(), "outside-radius captures exact target");
        const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(tick.Scheduled == 1 && cache.HasCpuMeshBuildInFlight(root),
               "outside-radius fixture owns exact actual CPU job");
      };
      cache.MarkDirtyPriority(root);
      schedule();
      Expect(mesher.WaitEntered(), "outside-radius actual worker reaches barrier");
      if (completed)
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "outside-radius completed result awaits consumption");
      if (mode >= 3)
      {
        cache.QueueStaleLightRemesh(root, "outside-radius-lifecycle-test");
        Expect(cache.HasPendingStaleLightRemesh(root), "actual stale-light repair debt acquires lease candidate");
      }
      cache.SetMeshRebuildFocus(focus, 4, 1);
      cache.CancelInFlightOutsideHorizontalRadius(focus, 0, mode == 2 ? 2 : -1);
      const bool cpu_owner = cache.HasCpuMeshBuildInFlight(root);
      const bool cache_owner = cache.HasInflightMeshBuild(root);
      if (!protected_job)
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
      mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
             "outside-radius worker retires after bounded barrier");
      cache.DrainAsyncMeshResults(world, registry, 8);
      cache.DrainAsyncMeshResults(world, registry, 8);
      const bool terminal = protected_job
          ? cpu_owner && cache_owner && cache.IsPublishedMeshCurrentForInputs(root, world) &&
                cache.GetPublishCount(root) == initial_publications + 1 && mesher.builds == 1
          : !cpu_owner && !cache_owner && !cache.IsChunkMeshDirty(root) &&
                cache.HasDrawableGreedyMesh(root) == predecessor &&
                cache.GetPublishCount(root) == initial_publications;
      boundaries = boundaries && terminal;
      std::cout << "outside_cpu_case mode=" << mode << " completed=" << completed
                << " protected=" << protected_job << " cpu_owner=" << cpu_owner
                << " cache_owner=" << cache_owner << " dirty=" << cache.IsChunkMeshDirty(root)
                << " terminal=" << terminal << '\n';
      if (!protected_job)
      {
        cache.SetMeshRebuildFocus(root, 4, 1);
        cache.MarkDirtyPriority(root);
        schedule();
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "returning demand after radius cancellation computes current geometry");
        cache.DrainAsyncMeshResults(world, registry, 8);
      }
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world),
             "protected original job or returning demand publishes current inputs");
    }
  Expect(boundaries, "outside-radius cancellation retires only unprotected CPU work without resurrection");
}

static void TestCancelledMeshRetryReceipts(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool outcomes = true;
  for (int mode = 0; mode < 4; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 victim(2, 0, 0), newer(3, 0, 0);
    for (const auto coord : {victim, newer})
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    GatedPhysicalMesher mesher;
    mesher.Release();
    UAsyncMeshBuilder builder(2);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(1);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
    };
    Expect(submit(victim, 921) && builder.WaitIdleFor(std::chrono::seconds(5)) &&
               submit(newer, 922) && builder.WaitIdleFor(std::chrono::seconds(5)) &&
               builder.GetCompletedDiscardedOverflow() == 1,
           "cancel receipt fixture produces a real overflow retry before cancellation");
    if (mode == 3)
    {
      builder.ForgetInflight(victim);
      builder.ForgetInflight(newer);
    }
    else if (mode == 0) builder.CancelPending();
    else builder.CancelPendingOutsideHorizontalRadius(mode == 2 ? victim : glm::ivec3(0), 0);
    const auto retry = builder.TakeOverflowCoords();
    const bool expected_retry = mode == 2;
    const bool good = expected_retry ? retry.size() == 1 && retry[0] == victim : retry.empty();
    outcomes = outcomes && good;
    std::cout << "cancel_mesh_receipt mode=" << mode << " retry_count=" << retry.size()
              << " expected=" << expected_retry << '\n';
    Expect(builder.DrainCompleted(4).empty() && !builder.IsInFlight(newer),
           "cancel receipts retire outside completion owners");
    Expect(submit(victim, 923) && builder.WaitIdleFor(std::chrono::seconds(5)),
           "protected retry or fresh post-cancel demand reaches actual worker");
    auto result = builder.DrainCompleted(1);
    Expect(result.size() == 1 && result[0].coord == victim &&
               result[0].sourceRevision == 923 && !result[0].batches.empty(),
           "post-cancel receipt policy permits actual current geometry completion");
  }
  Expect(outcomes, "cancellation retires abandoned retry receipts and preserves protected receipts");
}

static void TestMeshCancellationStorage(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const std::array<glm::ivec3, 4> coordinates = {
      glm::ivec3(3, 0, 0), glm::ivec3(-1, 0, 0), glm::ivec3(4, 0, 0), glm::ivec3(1, 0, 0)};
  const std::array<uint64_t, 4> original = {931, 932, 933, 934};
  for (const bool selective : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (const auto coord : coordinates)
    {
      const auto origin = coord * CHUNK_SIZE;
      world.SetBlock(origin + glm::ivec3(8), kStone);
      world.SetBlock(origin + glm::ivec3(9, 9, 8), kTallGrass);
    }
    UAsyncMeshBuilder builder(1);
    builder.SetCompletedCapacity(5);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry, true) &&
          builder.WaitIdleFor(std::chrono::seconds(5));
    };
    auto &admission = UPipelineAdmission::Get();
    const auto initial_credit = admission.ResultPendingBytes();

    Expect(submit(coordinates[0], 929) && submit(coordinates[1], 930) &&
               builder.DrainCompleted(2).size() == 2,
           "preparing cancellation with a wrapped completion ring");
    for (size_t n = 0; n < coordinates.size(); ++n)
      Expect(submit(coordinates[n], original[n]), "wrapped cancellation completes real CPU work");
    const auto ready_credit = admission.ResultPendingBytes();
    Expect(ready_credit > initial_credit, "wrapped completions retain result credits");

    const auto ready_revisions = [&]() {
      std::array<uint64_t, 4> revisions{};
      size_t ready_count = 0;
      builder.InspectCompletedStorage([](size_t) {}, [&](const MeshBuildResult &item, bool ready) {
        if (ready)
        {
          Expect(ready_count < revisions.size() && !item.batches.empty() &&
                     item.crossCenters.count(kTallGrass) == 1 && item.ResultCredit &&
                     item.ResultCredit->Held(),
                 "ready slot keeps live geometry, cross instances and credit");
          revisions[ready_count++] = item.sourceRevision;
        }
        else
        {
          Expect(item.batches.capacity() == 0 && item.crossCenters.empty() &&
                     !item.PendingSnapshot && !item.ResultCredit && !item.RenderLight &&
                     !item.InputCatalog && !item.GeometryInputs.catalog &&
                     !item.GeometryInputs.world_geometry_identity && !item.RetryAllowed,
                 "inactive slot has retired the original mesh payload owners");
        }
      });
      return revisions;
    };
    Expect(ready_revisions() == original, "wrapped completion ring has the expected four owners");

    const size_t removed = selective ? 2 : 4;
    observation::Counts empty_result_storage;
    {
      observation::Scope measure;
      const MeshBuildResult empty;
      empty_result_storage = observation::Snapshot();
    }
    size_t previous_shape_peak = 0;
    {
      observation::Scope measure;
      const std::vector<MeshBuildResult> previous_destination(removed);
      previous_shape_peak = observation::Snapshot().peak;
    }
    bool cancelled = false;
    size_t refusals = 0;
    for (; refusals < 32; ++refusals)
    {
      observation::Counts storage;
      {
        observation::Scope measure(refusals);
        try
        {
          if (selective)
            builder.CancelPendingOutsideHorizontalRadius(glm::ivec3(0), 1);
          else
            builder.CancelPending();
          cancelled = true;
        }
        catch (const std::bad_alloc &) {}
        storage = observation::Snapshot();
      }
      if (cancelled)
      {
        std::cout << "mesh_cancel_storage selective=" << selective
                  << " victims=" << removed << " refusals=" << refusals
                  << " attempts=" << storage.attempts << " peak=" << storage.peak
                  << " largest_request=" << storage.max_request
                  << " refreshed_ring_backing=" << storage.live
                  << " old_destination_only=" << previous_shape_peak << '\n';
        Expect(storage.peak < previous_shape_peak,
               "the cancellation transaction uses less scratch than the old result array alone");
        Expect(storage.live == removed * empty_result_storage.live &&
                   storage.blocks == removed * empty_result_storage.blocks,
               "cancellation leaves only the freshly empty cross tables in the existing ring");
        break;
      }
      Expect(storage.live == 0 && storage.blocks == 0 && ready_revisions() == original &&
                 builder.GetCompletedCapacity() == 5 &&
                 admission.ResultPendingBytes() == ready_credit &&
                 std::all_of(coordinates.begin(), coordinates.end(), [&](glm::ivec3 coord) {
                   return builder.IsInFlight(coord);
                 }) &&
                 builder.GetDiscardedLateCount() == 0,
             "refused cancellation preserves wrapped FIFO, owners and reservations");
    }
    const std::array<uint64_t, 4> kept = selective
        ? std::array<uint64_t, 4>{932, 934, 0, 0} : std::array<uint64_t, 4>{};
    Expect(cancelled && refusals > 0 && ready_revisions() == kept &&
               builder.GetCompletedCapacity() == 5 &&
               builder.GetDiscardedLateEpochCount() == (selective ? 0u : removed),
           "cancellation retires exact victims and preserves protected FIFO in the same ring");
    const auto kept_credit = admission.ResultPendingBytes();
    Expect(selective ? kept_credit > initial_credit && kept_credit < ready_credit
                     : kept_credit == initial_credit,
           "only the protected completions retain their original credits");
    const auto delivered = builder.DrainCompleted(4).size();
    Expect(delivered == (selective ? 2u : 0u) &&
               admission.ResultPendingBytes() == initial_credit &&
               builder.TakeDiscardedCoords().empty() && builder.TakeOverflowCoords().empty(),
           "the protected batch delivers once and withdrawn jobs leave no retry");
    Expect(submit(coordinates[0], 935), "fresh mesh demand reaches the worker after cancellation");
    {
      const auto fresh = builder.DrainCompleted(1);
      Expect(fresh.size() == 1 && fresh.front().sourceRevision == 935 &&
                 !fresh.front().batches.empty(),
             "fresh demand returns current geometry through the same ring");
    }
    Expect(admission.ResultPendingBytes() == initial_credit,
           "fresh result retires its credit after delivery");
  }
}

static void TestForgottenMeshJobLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool no_retired_retry = true;
  for (int scenario = 0; scenario < 10; ++scenario)
  {
    const bool queued_target = scenario == 0 || scenario >= 8;
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 target(2, 0, 0), blocker(3, 0, 0);
    for (const auto coord : {target, blocker})
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    GatedPhysicalMesher mesher;
    if (scenario == 2) mesher.Release();
    UAsyncMeshBuilder builder(queued_target ? 1 : 2);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(4);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
    };
    if (queued_target)
      Expect(submit(blocker, 910) && mesher.WaitEntered(),
             "forget queued fixture holds unrelated worker");
    Expect(submit(target, 911), "forget fixture accepts target job");
    if (!queued_target)
      Expect(mesher.WaitEntered(), "forget fixture enters target worker");
    if (scenario == 2)
      Expect(builder.WaitIdleFor(std::chrono::seconds(5)),
             "forget completed fixture reaches completed queue");
    if (scenario >= 4)
    {
      if (scenario == 4 || scenario == 6 || scenario == 8) builder.CancelPending();
      else builder.CancelPendingOutsideHorizontalRadius({0, 0, 0}, 0);
    }
    if (scenario == 3 || scenario == 4 || scenario == 5)
    {
      world.SetBlock(target * CHUNK_SIZE + glm::ivec3(12, 8, 8), kStone);
      Expect(submit(target, 912), "post-retirement successor accepted");
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (builder.GetCompletedSize() != 1 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
      auto current = builder.DrainCompleted(1);
      Expect(current.size() == 1 && current[0].sourceRevision == 912 &&
                 !builder.IsInFlight(target),
             "newer same-key job fully retires before old worker release");
    }
    else if (scenario < 4)
      builder.ForgetInflight(target);
    mesher.Release();
    Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "forgotten and superseded workers retire behind barrier");
    auto remaining = builder.DrainCompleted(4);
    Expect(std::none_of(remaining.begin(), remaining.end(), [&](const auto &r) {
             return r.coord == target;
           }) && !builder.IsInFlight(target),
           "retired old target cannot return accepted geometry");
    const auto debt = builder.TakeDiscardedCoords();
    const bool clean = debt.empty() && builder.TakeOverflowCoords().empty();
    no_retired_retry = no_retired_retry && clean;
    std::cout << "forgotten_mesh_case=" << scenario << " retry_count=" << debt.size() << '\n';
    Expect(submit(target, 913) && builder.WaitIdleFor(std::chrono::seconds(5)),
           "fresh demand after retirement reaches actual worker");
    auto current = builder.DrainCompleted(1);
    Expect(current.size() == 1 && current[0].coord == target &&
               current[0].sourceRevision == 913 && !current[0].batches.empty(),
           "fresh demand after retirement completes actual geometry");
    if (scenario >= 8)
      Expect(mesher.builds == 2, "cancelled queued target never enters mesher before fresh demand");
  }
  Expect(no_retired_retry, "forgotten cancelled or fully superseded jobs never resurrect executable debt");
}

static void TestMeshCompletedDrainStorage(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 first(2, 0, 0), second(3, 0, 0);
  world.SetBlock(first * CHUNK_SIZE + glm::ivec3(8), kStone);
  world.SetBlock(second * CHUNK_SIZE + glm::ivec3(8), kStone);
  GatedPhysicalMesher mesher;
  mesher.Release();

  for (const bool stale_first : {false, true})
  {
    UAsyncMeshBuilder builder(1);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(2);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry) &&
          builder.WaitIdleFor(std::chrono::seconds(5));
    };
    Expect(submit(first, 810), "first physical result finishes before drain control");
    if (stale_first)
      MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(builder);
    Expect(submit(second, 811), "second physical result finishes before drain control");
    const auto before = builder.GetRetryStorageSnapshot();
    std::vector<MeshBuildResult> delivered;
    bool drained = false;
    size_t refusals = 0;
    for (; refusals < 32; ++refusals)
    {
      observation::Counts storage;
      {
        observation::Scope measure(refusals);
        delivered = builder.DrainCompleted(2);
        storage = observation::Snapshot();
      }
      drained = storage.refusals == 0;
      if (drained)
      {
        std::cout << "mesh_drain_storage stale_first=" << stale_first
                  << " refusals=" << refusals << " attempts=" << storage.attempts
                  << " observed_peak=" << storage.peak << '\n';
        break;
      }
      const auto after = builder.GetRetryStorageSnapshot();
      const bool preserved = delivered.empty() && !storage.live &&
          builder.GetCompletedSize() == 2 &&
          builder.IsInFlight(first) && builder.IsInFlight(second) &&
          after.discarded_count == 0 && after.overflow_count == 0 &&
          after.discarded.live_bytes == before.discarded.live_bytes &&
          builder.GetDiscardedLateCount() == 0;
      std::cout << "mesh_drain_refusal stale_first=" << stale_first
                << " prefix=" << refusals << " preserved=" << preserved << '\n';
      Expect(preserved, "refused drain preserves both completed values and exact owners");
    }
    Expect(drained && refusals > 0 && delivered.size() == (stale_first ? 1u : 2u),
           "mesh drain retries after allocation refusal and returns only current work");
    Expect(delivered.back().coord == second && delivered.back().sourceRevision == 811 &&
               !delivered.back().batches.empty() && !builder.IsInFlight(second),
           "mesh drain delivers the newest distinct result with its original geometry");
    Expect(!builder.IsInFlight(first) && builder.GetCompletedSize() == 0 &&
               builder.GetDiscardedLateEpochCount() == (stale_first ? 1u : 0u) &&
               builder.GetDiscardedLateJobMismatchCount() == 0,
           "mesh drain retires both owners and records only the exact stale event");
    if (stale_first)
    {
      const auto discarded = builder.SnapshotDiscardedRetries();
      Expect(discarded.size() == 1 && discarded.front().coord == first &&
                 builder.OwnsDiscardedRetry(discarded.front()),
             "mesh drain exposes the exact stale retry without consuming it");
      Expect(submit(first, 812) && !builder.OwnsDiscardedRetry(discarded.front()),
             "successful same-key admission owns the previous retry");
      MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(builder);
      Expect(builder.DrainCompleted(1).empty(), "successor can leave its own stale retry");
      const auto next_retry = builder.SnapshotDiscardedRetries();
      builder.AcknowledgeDiscardedRetry(discarded.front());
      Expect(next_retry.size() == 1 && next_retry.front().job_id != discarded.front().job_id &&
                 builder.OwnsDiscardedRetry(next_retry.front()),
             "old acknowledgement preserves the newer same-key retry");
      const auto transferred = builder.TakeDiscardedCoords();
      Expect(transferred.size() == 1 && transferred.front() == first,
             "mesh drain returns the exact stale retry once");
      delivered.clear();
      Expect(submit(first, 813), "stale mesh retry reaches the physical worker");
      delivered = builder.DrainCompleted(1);
      Expect(delivered.size() == 1 && delivered.front().coord == first &&
                 delivered.front().sourceRevision == 813 && !delivered.front().batches.empty(),
             "stale mesh retry returns current physical geometry");
    }
    else
      Expect(builder.TakeDiscardedCoords().empty() && delivered.front().coord == first &&
                 delivered.front().sourceRevision == 810 && !delivered.front().batches.empty(),
             "mesh drain preserves FIFO for the fully current batch");
    Expect(builder.TakeDiscardedCoords().empty() && builder.TakeOverflowCoords().empty(),
           "mesh drain leaves no duplicate retry ownership");
    std::cout << "mesh_drain_current_successor stale_first=" << stale_first << " PASS\n";
  }
}

static void TestMeshDrainRetryTableGrowth(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  constexpr size_t batch_size = 32;
  constexpr size_t earlier_retries = 512;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UAsyncMeshBuilder builder(1);
  builder.SetCompletedCapacity(48);
  const auto initial_buckets =
      MeshBuilderAdmissionTestAccess::SeedEarlierDiscardedRetries(builder, earlier_retries);
  const auto coord = [](size_t n) { return glm::ivec3(static_cast<int>(n) * 2, 0, 0); };
  const auto submit = [&](size_t n, uint64_t revision) {
    return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord(n), revision,
        nullptr, nullptr, MeshLightInputs::PhysicalField), registry, true) &&
        builder.WaitIdleFor(std::chrono::seconds(5));
  };
  for (size_t n = 0; n < batch_size; ++n)
  {
    world.SetBlock(coord(n) * CHUNK_SIZE + glm::ivec3(8), kStone);
    Expect(submit(n, 1200 + n), "mesh retry growth fixture finishes a real result");
  }
  const auto ready_credit = UPipelineAdmission::Get().ResultPendingBytes();
  const auto before = builder.GetRetryStorageSnapshot();
  Expect(before.completed_count == batch_size && before.discarded_count == earlier_retries &&
             ready_credit > 0,
         "full delivery prefix coexists with the earlier retry table");
  std::array<uint64_t, batch_size> job_ids{};
  size_t index = 0;
  builder.InspectCompletedStorage([](size_t) {}, [&](const MeshBuildResult &result, bool ready) {
    if (ready)
    {
      Expect(index < job_ids.size() && result.coord == coord(index), "retry fixture preserves FIFO order");
      job_ids[index++] = result.jobId;
    }
  });
  Expect(index == batch_size, "retry fixture captured exact ready job identities");
  MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(builder);
  catalog_queue_test::Gate gate;
  MeshBuilderAdmissionTestAccess::BlockWorker(builder, gate);
  gate.Wait();
  const auto pending_coord = coord(batch_size);
  world.SetBlock(pending_coord * CHUNK_SIZE + glm::ivec3(8), kStone);
  Expect(builder.Enqueue(ChunkMeshSnapshot::Capture(world, pending_coord, 1233,
             nullptr, nullptr, MeshLightInputs::PhysicalField), registry, true),
         "a current task stays queued while the old prefix is prepared");
  const auto pending = builder.GetRetryStorageSnapshot();
  const auto task = builder.InspectTaskStorage();
  Expect(pending.in_flight_count == batch_size + 1 && task.live_allocations == 1 &&
             task.live_bytes > 0,
         "the delivery checkpoint shares the builder with one pending task allocation");

  size_t refusals = 0;
  bool drained = false;
  for (; refusals < 160; ++refusals)
  {
    observation::Counts storage;
    UAsyncMeshBuilder::DrainPreparationStorage preparation;
    {
      observation::Scope measure(refusals);
      Expect(builder.DrainCompleted(batch_size, &preparation).empty(),
             "all ready results are from the old epoch");
      storage = observation::Snapshot();
    }
    if (storage.refusals == 0)
    {
      drained = true;
      const auto buckets = MeshBuilderAdmissionTestAccess::DiscardedBucketCount(builder);
      const auto retained = builder.GetRetryStorageSnapshot().discarded.live_bytes;
      Expect(preparation.prepared && preparation.take == batch_size && preparation.stale == batch_size &&
                 preparation.staged == batch_size && preparation.slot_capacity == 48 &&
                 preparation.ready == batch_size && preparation.inactive == 16 &&
                 preparation.first_job == job_ids.front() && preparation.last_job == job_ids.back() &&
                 preparation.retry_entries == earlier_retries &&
                 preparation.retry_buckets_before == initial_buckets &&
                 preparation.retry_buckets_after == buckets &&
                 preparation.retry_table_bytes == before.discarded.live_bytes &&
                 preparation.job_table_bytes == pending.jobs.live_bytes &&
                 preparation.mesh_task_bytes == task.live_bytes,
             "drain census retains the original ready, retry and concurrent pending owners");
      std::cout << "mesh_drain_retry_growth earlier_retries=" << earlier_retries
                << " staged=" << batch_size << " buckets_before=" << initial_buckets
                << " buckets_after=" << buckets << " refusals=" << refusals
                << " observed_peak=" << storage.peak << " refreshed_live=" << storage.live
                << " live_blocks=" << storage.blocks << " retained_pmr_growth="
                << retained - before.discarded.live_bytes << '\n';
      if (StlSourceStorage::SupportedProfile())
      {
        constexpr size_t staged_node_requests = batch_size * 40;
        constexpr size_t receiver_array_request = 1024 * 16;
        constexpr size_t refreshed_cross_requests = batch_size * 176;
        Expect(initial_buckets == 512 && buckets == 1024 && storage.peak <= 219695 &&
                   storage.peak >= 219119 && storage.attempts == 111 &&
                   storage.live == staged_node_requests + receiver_array_request + refreshed_cross_requests &&
                   retained == before.discarded.live_bytes + staged_node_requests + (1024 - 512) * 16,
               "32 stale results and the receiving rehash fit the pinned source envelope");
        const auto retained_named = preparation.ring_slots.requested + preparation.ready_backing.requested +
            preparation.inactive_backing.requested + preparation.job_table_bytes +
            preparation.retry_table_bytes + preparation.mesh_task_bytes + preparation.task_allocator.requested;
        Expect(preparation.ring_slots.requested == 48 * sizeof(MeshBuildResult) + 39 &&
                   preparation.ready_backing.requested > batch_size * 176 &&
                   preparation.inactive_backing.requested == 16 * 176,
               "drain census prices both original ready and inactive constructed slots");
        std::cout << "mesh_drain_preparation_join retained_bytes=" << retained_named
                  << " ready_backing=" << preparation.ready_backing.requested
                  << " inactive_backing=" << preparation.inactive_backing.requested
                  << " ring_slots=" << preparation.ring_slots.requested
                  << " prior_retries=" << preparation.retry_table_bytes
                  << " tracked_jobs=" << preparation.job_table_bytes
                  << " task_bytes=" << preparation.mesh_task_bytes
                  << " task_allocator=" << preparation.task_allocator.requested
                  << " joined_observed=" << retained_named + storage.peak
                  << " joined_upper=" << retained_named + 219695 << '\n';
      }
      break;
    }
    const auto after = builder.GetRetryStorageSnapshot();
    Expect(!preparation.prepared && storage.live == 0 && storage.blocks == 0 &&
               after.completed_count == batch_size &&
               after.in_flight_count == batch_size + 1 && after.discarded_count == earlier_retries &&
               after.discarded.live_bytes == before.discarded.live_bytes &&
               UPipelineAdmission::Get().ResultPendingBytes() == ready_credit &&
               builder.GetDiscardedLateCount() == 0,
           "refused delivery preserves the full ready prefix and the original retry table");
  }
  const auto after = builder.GetRetryStorageSnapshot();
  Expect(drained && refusals > 0 && after.completed_count == 0 && after.in_flight_count == 1 &&
             after.discarded_count == earlier_retries + batch_size &&
             builder.GetDiscardedLateEpochCount() == batch_size,
         "successful preparation merges each stale result into one retry");
  for (size_t n = 0; n < batch_size; ++n)
    Expect(builder.OwnsDiscardedRetry({coord(n), job_ids[n]}),
           "the merged retry retains every exact stale job identity");
  gate.Release();
  Expect(builder.WaitIdleFor(std::chrono::seconds(5)), "pending current task resumes after preparation");
  {
    const auto delivered = builder.DrainCompleted(1);
    Expect(delivered.size() == 1 && delivered.front().sourceRevision == 1233,
           "the sampled pending task returns its original current result");
  }
  Expect(submit(0, 1232), "the merged retry admits current work on the real worker");
  const auto current = builder.DrainCompleted(1);
  Expect(current.size() == 1 && current.front().sourceRevision == 1232 &&
             !current.front().batches.empty() &&
             builder.GetRetryStorageSnapshot().discarded_count == earlier_retries + batch_size - 1,
         "one current result replaces its stale retry and keeps the other receipts");
}

static void TestMeshSameKeySupersession(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (const int scenario : {0, 1, 2, 3})
  {
    const bool running_old = scenario == 1;
    const bool reduce_capacity = scenario == 2;
    const bool push_overflow = scenario == 3;
    std::cout << "mesh_same_key_case push_overflow=" << push_overflow << " capacity_reduction=" << reduce_capacity << " running_old=" << running_old << " START\n";
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(2, 0, 0), origin = coord * CHUNK_SIZE;
    world.SetBlock(origin + glm::ivec3(8), kStone);
    GatedPhysicalMesher mesher;
    if (!running_old) mesher.Release();
    UAsyncMeshBuilder builder(2);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(push_overflow ? 1 : 2);
    const auto submit = [&](uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
    };
    Expect(submit(901) && mesher.WaitEntered(), "same-key predecessor reaches worker barrier");
    if (running_old)
      builder.CancelPendingOutsideHorizontalRadius({0, 0, 0}, 0);
    else
      Expect(builder.WaitIdleFor(std::chrono::seconds(5)), "same-key old completion ready");
    world.SetBlock(origin + glm::ivec3(12, 8, 8), kStone);
    Expect(submit(902), "same-key newer input request accepted");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    const auto ready_count = (running_old || push_overflow) ? 1u : 2u;
    while (builder.GetCompletedSize() < ready_count && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    Expect(builder.GetCompletedSize() == ready_count && builder.IsInFlight(coord),
           "newer same-key completion owns the coordinate before old retirement");
    mesher.Release();
    Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "same-key workers retire after barrier release");
    if (reduce_capacity)
      builder.SetCompletedCapacity(1);
    else if (!running_old && !push_overflow)
      Expect(builder.DrainCompleted(1).empty(), "superseded old completion rejected");
    Expect(builder.IsInFlight(coord) && builder.GetCompletedDiscardedOverflow() == ((reduce_capacity || push_overflow) ? 1u : 0u),
           "old retirement preserves newer same-key owner and result");
    Expect(builder.TakeDiscardedCoords().empty(),
           "superseded same-key result does not return duplicate executable debt");
    Expect(builder.TakeOverflowCoords().empty(),
           "superseded same-key capacity victim does not return duplicate executable debt");
    auto results = builder.DrainCompleted(1);
    std::size_t indices = 0;
    if (results.size() == 1)
      for (const auto &batch : results[0].batches) indices += batch.indices.size();
    Expect(results.size() == 1 && results[0].coord == coord &&
               results[0].sourceRevision == 902 && indices > 36 && !builder.IsInFlight(coord),
           "same-key current result preserves newer two-cube inputs and retires owner once");
    Expect(builder.DrainCompleted(1).empty() && builder.TakeDiscardedCoords().empty(),
           "same-key terminal result and retry debt drain exactly once");
    std::cout << "mesh_same_key_supersession push_overflow=" << push_overflow << " capacity_reduction=" << reduce_capacity << " running_old=" << running_old << " PASS\n";
  }
  // A real victim without a replacement must still return its retry debt.
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 victim(2, 0, 0), kept(3, 0, 0);
  world.SetBlock(victim * CHUNK_SIZE + glm::ivec3(8), kStone);
  world.SetBlock(kept * CHUNK_SIZE + glm::ivec3(8), kStone);
  GatedPhysicalMesher mesher;
  mesher.Release();
  UAsyncMeshBuilder builder(2);
  builder.SetMesher(&mesher);
  builder.SetCompletedCapacity(2);
  const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
    return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
        nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
  };
  auto &admission = UPipelineAdmission::Get();
  const auto base_credit = admission.ResultPendingBytes();
  Expect(submit(victim, 903) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "oldest capacity victim completes first");
  const auto victim_credit = admission.ResultPendingBytes() - base_credit;
  Expect(submit(kept, 904) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "retained capacity result completes second");
  const auto ready_credit = admission.ResultPendingBytes();
  Expect(victim_credit > 0 && ready_credit > base_credit + victim_credit,
         "both completed results own credits before resizing");

  size_t empty_result_backing = 0;
  {
    observation::Scope measure;
    const MeshBuildResult empty;
    empty_result_backing = observation::Snapshot().live;
  }
  const size_t replacement_request =
      sizeof(MeshBuildResult) + NameStorageAlignmentSlack(sizeof(MeshBuildResult));
  const size_t resize_upper = replacement_request + empty_result_backing + sizeof(JobStageSpan);
  size_t refusals = 0;
  bool resized = false;
  for (; refusals < 32; ++refusals)
  {
    observation::Counts storage;
    {
      observation::Scope measure(refusals);
      try
      {
        builder.SetCompletedCapacity(1);
        resized = true;
      }
      catch (const std::bad_alloc &) {}
      storage = observation::Snapshot();
    }
    if (resized)
    {
      std::cout << "mesh_resize_storage refusals=" << refusals << " attempts=" << storage.attempts
                << " observed_peak=" << storage.peak
                << " replacement_shell_request=" << replacement_request
                << " replacement_backing=" << empty_result_backing
                << " retirement_span=" << sizeof(JobStageSpan)
                << " allocation_upper=" << resize_upper << '\n';
      Expect(storage.peak <= resize_upper,
             "mesh shrink allocates replacement storage and a terminal span for the victim");
      break;
    }
    Expect(!storage.live && builder.GetCompletedCapacity() == 2 &&
               builder.GetCompletedSize() == 2 && builder.GetCompletedDiscardedOverflow() == 0 &&
               builder.IsInFlight(victim) && builder.IsInFlight(kept) &&
               admission.ResultPendingBytes() == ready_credit &&
               builder.TakeOverflowCoords().empty(),
           "refused mesh resize preserves both completions, owners and credits");
  }
  Expect(resized && refusals >= 2, "capacity reduction retries after every ring and receipt allocation prefix");
  Expect(admission.ResultPendingBytes() == ready_credit - victim_credit,
         "capacity reduction retires only the evicted result credit");
  const auto retry = builder.TakeOverflowCoords();
  Expect(retry.size() == 1 && retry[0] == victim &&
             !builder.IsInFlight(victim) && builder.IsInFlight(kept),
         "capacity shrink returns exact unowned victim debt and preserves kept owner");
  auto result = builder.DrainCompleted(1);
  Expect(result.size() == 1 && result[0].coord == kept &&
             result[0].sourceRevision == 904,
         "capacity shrink keeps actual newest distinct completion");
  result.clear();
  Expect(submit(retry[0], 905) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "capacity victim retry reaches actual worker");
  result = builder.DrainCompleted(1);
  Expect(result.size() == 1 && result[0].coord == victim &&
             result[0].sourceRevision == 905 && !result[0].batches.empty() &&
             builder.TakeOverflowCoords().empty() && !builder.IsInFlight(victim),
         "capacity victim retry completes real current geometry exactly once");
  std::cout << "mesh_capacity_distinct_victim_retry PASS\n";
  // Repeated actual capacity loss must retain one coordinate obligation,
  // rather than one notification per historical job. Do not drain retries
  // between rounds; each successor is a new real physical mesh submission.
  std::optional<UAsyncMeshBuilder::RetryReceipt> first_retry;
  for(int round=0;round<8;++round) {
    Expect(submit(victim,1000+round*2) && builder.WaitIdleFor(std::chrono::seconds(5)) &&
               submit(kept,1001+round*2) && builder.WaitIdleFor(std::chrono::seconds(5)),
           "repeated overflow cohort completes real jobs");
    auto newest=builder.DrainCompleted(1);
    Expect(newest.size()==1 && newest[0].coord==kept,
           "repeated overflow preserves current distinct owner");
    const auto retry = builder.SnapshotOverflowRetries();
    Expect(retry.size() == 1 && retry.front().coord == victim,
           "each overflow has one exact coordinate and job receipt");
    if (!first_retry)
      first_retry = retry.front();
    else
    {
      builder.AcknowledgeOverflowRetry(*first_retry);
      Expect(!builder.OwnsOverflowRetry(*first_retry) && builder.OwnsOverflowRetry(retry.front()),
             "acknowledging a predecessor leaves the newer same-key retry owned");
    }
  }
  const auto coalesced=builder.TakeOverflowCoords();
  Expect(coalesced.size()==1 && coalesced[0]==victim && builder.TakeOverflowCoords().empty(),
         "eight real overflow victims coalesce into one transferred retry obligation");
  Expect(submit(victim,1100) && builder.WaitIdleFor(std::chrono::seconds(5)) &&
             submit(kept,1101) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "forgotten overflow has actual pending retry");
  builder.ForgetInflight(victim);
  Expect(builder.TakeOverflowCoords().empty() && builder.IsInFlight(kept),
         "keyed retry retirement preserves independent completed owner");
  builder.DrainCompleted(1).clear();
  Expect(submit(victim,1102) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "coalesced retry successor reaches physical worker");
  auto successor=builder.DrainCompleted(1);
  Expect(successor.size()==1 && successor[0].sourceRevision==1102 &&
             !successor[0].batches.empty(),"coalesced retry successor publishes current geometry");
  std::cout << "mesh_retry_history_coalescing rounds=8 obligations=" << coalesced.size() << " PASS\n";
  {
    UAsyncMeshBuilder limited(1);
    limited.SetMesher(&mesher);
    const auto empty_retry=limited.GetRetryStorageSnapshot();
    auto &credits=UPipelineAdmission::Get();
    successor.clear();
    credits.SetResultCap(0);
    const auto enqueue=[&](glm::ivec3 coord,uint64_t revision) {
      return limited.EnqueueDetailed(ChunkMeshSnapshot::Capture(world,coord,revision,
          nullptr,nullptr,MeshLightInputs::PhysicalField),registry);
    };
    bool all_admitted=true;
    for(size_t n=0;n<UAsyncMeshBuilder::kMaxOwnedCoordinates;++n) {
      const auto outcome=enqueue({2000+static_cast<int>(n),0,0},1200+n);
      all_admitted=all_admitted && outcome==MeshEnqueueResult::Accepted;
      if(outcome!=MeshEnqueueResult::Accepted ||
          !limited.WaitIdleFor(std::chrono::seconds(5))) { all_admitted=false; break; }
    }
    Expect(all_admitted,"actual result refusal fills declared distinct retry capacity");
    const auto full_retry=limited.GetRetryStorageSnapshot();
    {
      const auto overflow = limited.SnapshotOverflowRetries();
      Expect(overflow.size() == UAsyncMeshBuilder::kMaxOwnedCoordinates &&
                 overflow.capacity() == overflow.size() &&
                 std::all_of(overflow.begin(), overflow.end(), [&](const auto &item) {
                   return limited.OwnsOverflowRetry(item);
                 }), "full overflow snapshot retains all exact job identities");
    }
    Expect(full_retry.overflow_count==UAsyncMeshBuilder::kMaxOwnedCoordinates &&
        full_retry.in_flight_count==0 && full_retry.discarded_count==0 &&
        full_retry.jobs.live_allocations==empty_retry.jobs.live_allocations+
            UAsyncMeshBuilder::kMaxOwnedCoordinates &&
        full_retry.jobs.live_bytes>empty_retry.jobs.live_bytes,
        "job allocator accounts one actual node per distinct retry");
    const glm::ivec3 refused(4000,0,0),released(2000,0,0);
    const auto snapshot_before=credits.SnapshotPendingBytes();
    const auto result_before=credits.ResultPendingBytes();
    Expect(enqueue(refused,2300)==MeshEnqueueResult::RetryCapacityRejected &&
        !limited.IsInFlight(refused) && credits.WorkSlotsInUse()==0 &&
        credits.SnapshotPendingBytes()==snapshot_before && credits.ResultPendingBytes()==result_before,
        "retry capacity refuses new key without ghost owner or leaked credits");
    Expect(enqueue(released,2301)==MeshEnqueueResult::Accepted &&
        limited.WaitIdleFor(std::chrono::seconds(5)),"same key remains admissible at retry capacity");
    limited.ForgetInflight(released);
    credits.SetResultCap(128*1024*1024);
    world.SetBlock(refused*CHUNK_SIZE+glm::ivec3(8),kStone);
    Expect(enqueue(refused,2302)==MeshEnqueueResult::Accepted &&
        limited.WaitIdleFor(std::chrono::seconds(5)),"one exact retirement restores admission");
    auto fresh=limited.DrainCompleted(1);
    Expect(fresh.size()==1 && fresh[0].coord==refused && fresh[0].sourceRevision==2302 &&
        !fresh[0].batches.empty(),"post-capacity current physical successor completes");
    const auto retained=limited.TakeOverflowCoords();
    Expect(retained.size()==UAsyncMeshBuilder::kMaxOwnedCoordinates-1 &&
        std::find(retained.begin(),retained.end(),released)==retained.end() &&
        std::find(retained.begin(),retained.end(),refused)==retained.end() &&
        limited.TakeOverflowCoords().empty(),"all other admitted retry obligations transfer exactly once");
    const auto empty_again=limited.GetRetryStorageSnapshot();
    Expect(empty_again.jobs.live_allocations==empty_retry.jobs.live_allocations &&
        empty_again.discarded.live_bytes==empty_retry.discarded.live_bytes,
        "retry transfer releases all job nodes while retaining reusable buckets");
    std::cout << "mesh_retry_capacity limit=" << UAsyncMeshBuilder::kMaxOwnedCoordinates
        << " retained=" << retained.size() << " current_successor=" << fresh.size() << " PASS\n";
    std::cout << "mesh_retry_allocator empty=" << empty_retry.jobs.live_bytes
        << " full=" << full_retry.jobs.live_bytes
        << " peak=" << full_retry.jobs.peak_bytes
        << " after=" << empty_again.jobs.live_bytes << '\n';
    fresh.clear();
    bool mixed_admitted=true;
    for(size_t n=0;n<UAsyncMeshBuilder::kMaxOwnedCoordinates;++n) {
      credits.SetResultCap(n%2==0 ? 0 : 128*1024*1024);
      const auto outcome=enqueue({5000+static_cast<int>(n),0,0},3000+n);
      if(outcome!=MeshEnqueueResult::Accepted ||
          !limited.WaitIdleFor(std::chrono::seconds(5))) { mixed_admitted=false; break; }
      if(n%2!=0) {
        MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(limited);
        Expect(limited.DrainCompleted(1).empty(),"stale real completion transfers to discarded retry owner");
      }
    }
    credits.SetResultCap(128*1024*1024);
    const auto mixed=limited.GetRetryStorageSnapshot();
    Expect(mixed_admitted && mixed.overflow_count==512 && mixed.discarded_count==512 &&
        mixed.in_flight_count==0 &&
        enqueue({7000,0,0},4100)==MeshEnqueueResult::RetryCapacityRejected,
        "overflow and stale retries share one distinct-key admission boundary");
    limited.ForgetInflight({5001,0,0});
    Expect(enqueue({7000,0,0},4101)==MeshEnqueueResult::Accepted &&
        limited.WaitIdleFor(std::chrono::seconds(5)) && limited.DrainCompleted(1).size()==1,
        "discarded key retirement restores actual admission");
    const auto mixed_overflow=limited.TakeOverflowCoords();
    const auto mixed_discarded=limited.TakeDiscardedCoords();
    const auto mixed_empty=limited.GetRetryStorageSnapshot();
    Expect(mixed_overflow.size()==512 && mixed_discarded.size()==511 &&
        mixed_empty.jobs.live_allocations==empty_retry.jobs.live_allocations &&
        mixed_empty.discarded.live_bytes==empty_retry.discarded.live_bytes,
        "mixed retry obligations transfer once and all retry nodes release");
    std::cout << "mesh_retry_mixed_capacity overflow=" << mixed_overflow.size()
        << " discarded=" << mixed_discarded.size() << " PASS\n";
    // The cache snapshots receipts and acknowledges by job ID. Exercise that
    // path at the same limit as the destructive coordinate-only test helpers.
    const auto stale_delivery = [&](glm::ivec3 coord, uint64_t revision) {
      if (enqueue(coord, revision) != MeshEnqueueResult::Accepted ||
          !limited.WaitIdleFor(std::chrono::seconds(5)))
        return false;
      MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(limited);
      return limited.DrainCompleted(1).empty();
    };
    constexpr auto count = UAsyncMeshBuilder::kMaxOwnedCoordinates;
    for (size_t n = 0; n < count; ++n)
      Expect(stale_delivery({8000 + static_cast<int>(n), 0, 0}, 5000 + n),
             "each real stale completion retains its own retry");
    const auto saturated = limited.GetRetryStorageSnapshot();
    Expect(saturated.discarded_count == count && !saturated.overflow_count &&
               !saturated.in_flight_count && !saturated.completed_count &&
               enqueue({10000, 0, 0}, 7000) == MeshEnqueueResult::RetryCapacityRejected &&
               !limited.OwnsJobOrRetry({10000, 0, 0}),
           "full discarded table rejects only the new coordinate");
    UAsyncMeshBuilder::RetryReceipt old{};
    {
      const auto receipts = limited.SnapshotDiscardedRetries();
      Expect(receipts.size() == count && receipts.capacity() == count,
             "one receipt per discarded owner in the Release snapshot");
      if (receipts.empty())
        return;
      old = receipts.front();
    }
    Expect(stale_delivery(old.coord, 7001), "replace a discarded job at full capacity");
    limited.AcknowledgeDiscardedRetry(old);
    const auto current = limited.SnapshotDiscardedRetries();
    Expect(!limited.OwnsDiscardedRetry(old) && current.size() == count &&
               current.capacity() == count,
           "obsolete acknowledgement cannot retire the new owner");
    bool replaced = false;
    size_t retired = 0;
    for (const auto &receipt : current)
    {
      if (receipt.coord == old.coord && receipt.job_id != old.job_id)
        replaced = true;
      Expect(limited.OwnsDiscardedRetry(receipt), "unique current discarded receipt");
      limited.AcknowledgeDiscardedRetry(receipt);
      if (!limited.OwnsDiscardedRetry(receipt))
        ++retired;
    }
    const auto acknowledged = limited.GetRetryStorageSnapshot();
    Expect(replaced && retired == count && !limited.HasPendingWork() &&
               acknowledged.discarded.live_allocations == empty_retry.discarded.live_allocations &&
               saturated.discarded.live_allocations == empty_retry.discarded.live_allocations + count &&
               credits.WorkSlotsInUse() == 0 && credits.SnapshotPendingBytes() == snapshot_before &&
               credits.ResultPendingBytes() == result_before,
           "all discarded nodes released once, reusable buckets and no work or byte debt");
    std::cout << "mesh_retry_ack count=" << retired << " replaced=" << replaced
              << " receipt=" << sizeof(UAsyncMeshBuilder::RetryReceipt)
              << " capacity=" << current.capacity()
              << " empty=" << empty_retry.discarded.live_bytes
              << " full=" << saturated.discarded.live_bytes
              << " peak=" << saturated.discarded.peak_bytes
              << " after=" << acknowledged.discarded.live_bytes << " PASS\n";
  }
}

static void TestCertifiedGeometrySurvivesInflightLight(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool use_gpu = false)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (int scenario = 0; scenario < 14; ++scenario)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(
        static_cast<uint64_t>(LightingMode::Full));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({14, 8, 14}, kStone);
    GatedPhysicalMesher mesher;
    SectionRenderLightBindings resources;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    cache.SetRepairGuardWorld(&world);
    int preparations = 0;
    bool reject_resource = scenario == 7;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          ++preparations;
          if (reject_resource)
            return {};
          std::shared_ptr<SectionRenderLightBinding> prepared =
              use_gpu ? resources.PrepareForWorld(epoch, geometry, light)
                      : std::make_shared<TestRenderLightBinding>(
                            epoch, geometry, light);
          if (scenario >= 12)
          {
            cache.GetCaptureStore().SetLightInputsPolicy(
                MeshLightInputs::PhysicalField);
            cache.GetCaptureStore().SetLightInputsPolicy(
                MeshLightInputs::Baked);
          }
          return scenario == 13 ? nullptr : prepared;
        });
    const auto calculate = [&](bool settle = true)
    {
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto result =
          UChunkRelightSnapshot::CaptureSections(world, spec, {root})
              .Compute(registry);
      Expect(result.inputs_complete && result.chunks.size() == 1,
             "inflight-light fixture computes actual current physical field");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          root, *result.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 result, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "inflight-light fixture installs actual calculation certificate");
      const auto *chunk = world.GetChunkManager().GetChunk(root);
      auto &demand = cache.GetRenderDemandStore();
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      demand.NoteDemand(root, cache.GetChunkMeshRevision(root),
                        chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                        chunk->GetIncarnation());
      if (settle)
        demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                           chunk->GetLightFieldRevision(),
                                           chunk->GetBlockIdRevision());
    };
    cache.MarkDirtyPriority(root);
    calculate();
    const auto revision = cache.GetChunkMeshRevision(root);
    const auto old_light =
        world.GetChunkManager().GetChunk(root)->GetLightFieldRevision();
    Expect(
        ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world,
                                                                root, revision)
                .has_value() &&
            cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0)
                    .Scheduled == 1 &&
            mesher.WaitEntered() && mesher.captured_physical && old_light != 0,
        "actual worker pauses after building light-free geometry while current "
        "field exists");
    if (scenario == 1)
    {
      mesher.Release();
      Expect(
          cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
          "completed result remains queued before independent field changes");
    }
    if (scenario == 9)
      for (int x = -16; x < 32; ++x)
        for (int z = -16; z < 32; ++z)
          world.SetBlock({x, 63, z}, kStone);
    else
      world.SetBlock({16, 8, 16}, kFire);
    if (scenario == 3)
      world.SetBlock({13, 8, 14}, kStone);
    if (scenario == 6)
      world.SetBlock({16, 8, 14}, kStone);
    if (scenario != 2)
      calculate(scenario != 10);
    if (scenario == 4)
      cache.GetCaptureStore().BumpWorldEpoch();
    if (scenario == 5)
      cache.CancelAsyncMeshWork();
    if (scenario == 11)
    {
      cache.GetCaptureStore().SetLightInputsPolicy(
          MeshLightInputs::PhysicalField);
      cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::Baked);
    }
    if (scenario == 8)
    {
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
      cache.MarkDirtyPriority(
          root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
    }
    mesher.Release();
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) &&
               !mesher.timed_out,
           "actual worker resumes and returns the original immutable geometry");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    if (scenario >= 11)
    {
      Expect(cache.GetPublishCount(root) == 0 && mesher.builds == 1 &&
                 preparations == (scenario >= 12 ? 1 : 0) &&
                 cache.GetChunkMeshRevision(root) == revision,
             "policy generation change before apply or during preparation "
             "rejects original geometry");
      if (scenario == 11)
        Expect(!cache.HasInflightMeshBuild(root) &&
                   cache.IsChunkMeshDirty(root) &&
                   cache.GetGeometryAwaitingLightCount() == 0,
               "policy transition retires obsolete executable owner and "
               "requeues exact target");
      continue;
    }
    if (scenario == 3 || scenario == 4 || scenario == 5 || scenario == 6)
    {
      Expect(cache.GetPublishCount(root) == 0 && preparations == 0 &&
                 mesher.builds == 1,
             "edited cancelled or wrong-epoch geometry cannot use fresh field "
             "as publication proof");
      if (scenario == 3 || scenario == 6)
      {
        Expect(cache.IsChunkMeshDirty(root),
               "inflight geometry mutation preserves an actual rebuild "
               "obligation");
        const auto next_revision = cache.GetChunkMeshRevision(root);
        Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                   cache, world, root, next_revision)
                       .has_value() &&
                   cache.RebuildDirtyChunksWithStats(world, registry, 0, 1,
                                                     false, 0)
                           .Scheduled == 1 &&
                   cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "changed geometry is captured and computed by a replacement "
               "worker");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
        const auto replacement = cache.GetPublishedRenderLightBinding(root);
        Expect(mesher.builds == 2 && cache.GetPublishCount(root) == 1 &&
                   replacement &&
                   replacement->GeometryInputs().Matches(
                       world.CaptureGeometryRenderInputs(
                           root, registry.GetDefinitionsCatalogSnapshot())),
               "replacement publishes actual edited geometry rather than the "
               "discarded predecessor");
      }
      continue;
    }
    if (scenario == 2 || scenario == 7 || scenario == 10)
    {
      Expect(cache.GetGeometryAwaitingLightCount() == 1 &&
                 cache.HasInflightMeshBuild(root) &&
                 cache.GetPublishCount(root) == 0 && mesher.builds == 1,
             "certified captured geometry survives later unready field or "
             "resource pressure");
      if (scenario == 2)
      {
        Expect(preparations == 0, "unready current field cannot prepare an "
                                  "obsolete captured resource");
        calculate();
      }
      if (scenario == 10)
      {
        Expect(preparations == 0,
               "calculated field without current demand settlement retains "
               "geometry without resource preparation");
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        cache.GetRenderDemandStore().NoteLightCalculationSettled(
            root, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      }
      reject_resource = false;
      cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
    }
    const auto current = world.CaptureRenderLightSnapshot(root);
    const auto binding = cache.GetPublishedRenderLightBinding(root);
    if (cache.GetPublishCount(root) != 1)
      std::cerr << "inflight-light scenario=" << scenario << " gpu=" << use_gpu
                << '\n';
    Expect(current && binding && mesher.builds == 1 &&
               cache.GetPublishCount(root) == 1 &&
               cache.GetChunkMeshRevision(root) == revision &&
               binding->Matches(cache.GetCaptureStore().WorldEpoch(),
                                binding->GeometryInputs(), *current) &&
               cache.GetMeshedLightRevision(root) ==
                   world.GetChunkManager()
                       .GetChunk(root)
                       ->GetLightFieldRevision() &&
               ChunkMeshCaptureAdmissionTestAccess::PublishedOriginalLight(
                   cache, root) == 0,
           "inflight light-only changes publish original geometry once with "
           "current physical field");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
    if (use_gpu)
      ProbeCertifiedBinding(resources, binding);
#endif
    for (int tick = 0; tick < 8; ++tick)
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
    Expect(mesher.builds == 1 && cache.GetPublishCount(root) == 1 &&
               !cache.HasPendingDirty(),
           "late-paired inflight geometry cannot acquire historical-light "
           "remesh debt");
  }
}

static void TestNeighborBoundaryGeometryInputs(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (const glm::ivec3 root : {glm::ivec3(0), glm::ivec3(-2, -4, 3)})
    for (int axis = 0; axis < 3; ++axis)
      for (int sign : {-1, 1})
      {
        UBlockWorld world;
        world.SetFluidDefinitions(definitions);
        world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
        world.SetBlock(root * CHUNK_SIZE + glm::ivec3(8), kStone);
        auto neighbor = root;
        neighbor[axis] += sign;
        world.SetBlock(neighbor * CHUNK_SIZE + glm::ivec3(8), kStone);
        const auto catalog = registry.GetDefinitionsCatalogSnapshot();
        const auto before = world.CaptureGeometryRenderInputs(root, catalog);
        const auto full = world.CaptureInputStamp(neighbor, false, true);
        world.SetBlock(neighbor * CHUNK_SIZE + glm::ivec3(7), kFire);
        const auto interior = world.CaptureGeometryRenderInputs(root, catalog);
        Expect(before.Matches(interior),
               "neighbor interior edit preserves exact face geometry inputs");
        Expect(!world.InputStampStillMatches(full),
               "full calculation input still rejects neighbor interior edits");
        auto legacy = before;
        for (auto &stamp : legacy.stamps)
          stamp.hasBoundaryContent = false;
        Expect(!legacy.Matches(interior), "legacy stamps without boundary "
                                          "evidence retain full-content guard");
        auto boundary = glm::ivec3(7);
        boundary[axis] = sign > 0 ? 1 : CHUNK_SIZE - 2;
        world.SetBlock(neighbor * CHUNK_SIZE + boundary, kStone);
        const auto second_plane =
            world.CaptureGeometryRenderInputs(root, catalog);
        Expect(!interior.Matches(second_plane),
               "distance-two neighbor geometry must invalidate the retained "
               "proof");
        boundary[axis] = sign > 0 ? 0 : CHUNK_SIZE - 1;
        world.SetBlock(neighbor * CHUNK_SIZE + boundary, kStone);
        const auto changed = world.CaptureGeometryRenderInputs(root, catalog);
        Expect(!second_plane.Matches(changed),
               "actual neighboring boundary edit rejects retained geometry");
        auto *chunk = world.GetChunkManager().GetChunk(neighbor);
        chunk->SetFluidLocal(boundary, FluidCellState::Flowing(3));
        Expect(
            !changed.Matches(world.CaptureGeometryRenderInputs(root, catalog)),
            "boundary fluid geometry participates in the same content proof");
        const auto fluid = world.CaptureGeometryRenderInputs(root, catalog);
        chunk->ClearFluidLocal(boundary);
        Expect(!fluid.Matches(world.CaptureGeometryRenderInputs(root, catalog)),
               "clearing boundary fluid also invalidates retained geometry");
        const auto resident = world.CaptureGeometryRenderInputs(root, catalog);
        world.GetChunkManager().RemoveChunk(neighbor);
        world.SetBlock(neighbor * CHUNK_SIZE + glm::ivec3(8), kStone);
        Expect(
            !resident.Matches(world.CaptureGeometryRenderInputs(root, catalog)),
            "neighbor reincarnation cannot reuse matching boundary clock "
            "values");
      }
}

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

static size_t TestPublishedLightRefreshLifecycle(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    std::optional<PublishedLightRefusalProbe> probe = std::nullopt)
{
  using namespace cutum;
  if (!probe)
    TestNeighborBoundaryGeometryInputs(registry, definitions);
  const glm::ivec3 root(0);
  for (bool asynchronous : {false, true})
    for (int lifecycle = 0; lifecycle < (probe ? 1 : 19); ++lifecycle)
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(
          static_cast<uint64_t>(LightingMode::Full));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.SetBlock({14, 8, 14}, kStone);
      if (lifecycle == 18)
        world.SetBlock({8, 0, 31}, kStone);
      CountingPhysicalMesher mesher;
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = asynchronous;
      settings.FrustumCulling = false;
      cache.SetRenderSettings(settings);
      cache.SetMesherBackend(&mesher);
      cache.SetMeshRebuildFocus(root, 4, 1);
      cache.SetRepairGuardWorld(&world);
      cache.SetPrepareRenderLightFn(
          [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
             const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            auto binding = std::make_shared<TestRenderLightBinding>(
                epoch, geometry, light);
            binding->refreshable = true;
            return binding;
          });
      const auto calculate = [&]()
      {
        RelightJobSpec spec;
        spec.min_world_y = world.GetVerticalProfile().MinY;
        spec.max_world_y = world.GetVerticalProfile().MaxY;
        const auto field =
            UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                .Compute(registry);
        Expect(field.inputs_complete && field.chunks.size() == 1,
               "field-refresh fixture computes actual complete physical "
               "transport");
        world.GetChunkManager().ReplaceComputedSectionLightVolume(
            root, *field.chunks[0].padded_light, true, true);
        Expect(world.RecordLightCalculation(
                   field, registry.GetDefinitionsCatalogSnapshot()) == 1,
               "field-refresh fixture installs actual calculation certificate");
      };
      const auto build = [&]()
      {
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        auto &demand = cache.GetRenderDemandStore();
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        const auto revision = cache.GetChunkMeshRevision(root);
        demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0,
                          1.0, epoch, chunk->GetIncarnation());
        demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                           chunk->GetLightFieldRevision(),
                                           chunk->GetBlockIdRevision());
        if (asynchronous)
          Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                     cache, world, root, revision)
                     .has_value(),
                 "field-refresh fixture captures actual async geometry");
        const auto tick =
            cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(asynchronous
                   ? tick.Scheduled == 1 &&
                         cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5))
                   : tick.SyncRebuilt == 1,
               "field-refresh fixture builds actual geometry");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      };
      calculate();
      cache.MarkDirtyPriority(root);
      build();
      auto binding = std::dynamic_pointer_cast<TestRenderLightBinding>(
          cache.GetPublishedRenderLightBinding(root));
      const auto published = cache.GetPublishCount(root);
      const auto geometry_revision = cache.GetChunkMeshRevision(root);
      const auto old_light = cache.GetMeshedLightRevision(root);
      Expect(binding && published == 1 && mesher.builds == 1,
             "field-refresh fixture starts with one actual published geometry "
             "artifact");
      for (int hint = 0; hint < 4; ++hint)
        cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityWorldCoreRepair);
      Expect(!cache.HasInflightMeshBuild(root) && !cache.HasPendingDirty() &&
                 cache.GetPublishedLightRefreshPendingCount() == 0 &&
                 cache.GetPublishedLightRefreshCount() == 0 &&
                 mesher.builds == 1 && cache.GetPublishCount(root) == published,
             "current physical publication does not acquire a new work owner "
             "for repair hints");
      world.SetBlock(lifecycle == 18   ? glm::ivec3(8, 8, 18)
                     : lifecycle == 17 ? glm::ivec3(18, 8, 18)
                                       : glm::ivec3(16, 8, 16),
                     lifecycle == 17 ? kStone : kFire);
      if (probe && probe->admission)
      {
        ChunkMeshCaptureAdmissionTestAccess::SeedPublishedLightRepair(cache, root);
        bool accepted = false;
        observation::Counts counts;
        {
          const observation::Scope allocation(probe->cutoff);
          accepted = cache.RequestPublishedLightRefresh(world, registry, root);
          counts = observation::Snapshot();
        }
        const bool refused = probe->cutoff != SIZE_MAX;
        Expect(accepted != refused && (counts.refusals > 0) == refused,
               "published light admission reports complete registration");
        if (refused)
        {
          Expect(cache.IsChunkMeshDirty(root) && cache.GetDirtyCount() == 1 &&
                     !cache.IsPublishedLightRefreshPending(root),
                 "failed field admission preserves the prior Dirty owner");
          Expect(cache.RequestPublishedLightRefresh(world, registry, root),
                 "field admission can retry with capacity");
        }
        Expect(!cache.IsChunkMeshDirty(root) && cache.GetPublishedLightRefreshPendingCount() == 1,
               "one field request takes ownership after successful registration");
        calculate();
        cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        Expect(!cache.HasPendingDirty() && cache.GetPublishedLightRefreshCount() == 1 &&
                   cache.GetPublishCount(root) == published,
               "one field request refreshes the published artifact without rebuilding");
        if (!refused)
          std::cout << "published_light_admission attempts=" << counts.attempts
                    << " requested_peak=" << counts.peak << " live_after=" << counts.live << '\n';
        return counts.attempts;
      }
      cache.MarkDirtyPriority(
          root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
      cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      Expect(cache.IsPublishedLightRefreshPending(root) &&
                 cache.HasPendingDirty() && !cache.IsChunkMeshDirty(root) &&
                 mesher.builds == 1 &&
                 cache.GetMeshedLightRevision(root) == old_light,
             "unready field update owns work without capturing or rebuilding "
             "geometry");
      calculate();
      if (probe && probe->notification != PublishedLightNotification::None)
      {
        const auto current_light = cache.GetMeshedLightRevision(root);
        const auto new_light = world.GetChunkManager().GetChunk(root)->GetLightFieldRevision();
        Expect(current_light == old_light && new_light != old_light,
               "notification fixture has a distinct ready light field");
        int refreshes = 0;
        binding->on_refresh = [&]() { ++refreshes; };
        int attempts = 0;
        int delivered = 0;
        uint64_t delivered_light = 0;
        size_t refusals = 0;
        bool refuse = true;
        cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 coord)
        {
          Expect(coord == root && cache.GetPublishCount(root) == published &&
                     cache.GetMeshedLightRevision(root) != old_light,
                 "notification receives the installed field without publishing geometry");
          ++attempts;
          if (refuse)
          {
            const observation::Scope allocation(0);
            try
            {
              ::operator delete(::operator new(67));
            }
            catch (const std::bad_alloc &)
            {
              refusals += observation::Snapshot().refusals;
              throw;
            }
          }
          ++delivered;
          delivered_light = cache.GetMeshedLightRevision(root);
        });
        bool threw = false;
        try
        {
          for (int tick = 0; tick < 4; ++tick)
            cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        }
        catch (const std::bad_alloc &)
        {
          threw = true;
        }
        Expect(cache.GetPublishedLightRefreshCount() == 1 &&
                   cache.GetMeshedLightRevision(root) == new_light &&
                   cache.GetPublishedRenderLightBinding(root) == binding &&
                   cache.GetPublishCount(root) == published && mesher.builds == 1 &&
                   refreshes == 1 && delivered == 0 && !cache.IsChunkMeshDirty(root),
               "notification refusal preserves installed field and geometry");
        refuse = false;
        if (probe->baseline)
        {
          Expect(threw && attempts == 1 && refusals == 1 &&
                     !cache.IsPublishedLightRefreshPending(root),
                 "original field publication abandons the failed notification");
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
          Expect(delivered == 0, "original drain has no notification to retry");
          std::cout << "published_light_notification_original threw=1 delivered=0 installed=1\n";
          return refusals;
        }
        Expect(!threw && attempts == 4 && refusals == 4 &&
                   cache.GetPublishedLightRefreshPendingCount() == 1,
               "one pending notification survives each refusal without rewriting the field");
        uint64_t expected_light = new_light;
        const bool evict = probe->notification == PublishedLightNotification::Evict;
        const bool supersede = probe->notification == PublishedLightNotification::Supersede;
        if (evict)
          cache.RemoveChunk(root);
        if (supersede)
        {
          world.SetBlock({16, 8, 16}, 0);
          calculate();
          expected_light = world.GetChunkManager().GetChunk(root)->GetLightFieldRevision();
          Expect(expected_light != new_light &&
                     cache.RequestPublishedLightRefresh(world, registry, root),
                 "a newer field coalesces into the same publication's ticket");
        }
        for (int tick = 0; tick < 3; ++tick)
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        Expect(!cache.HasPendingDirty() && mesher.builds == 1 &&
                   cache.GetPublishedLightRefreshCount() == (supersede ? 2u : 1u) &&
                   refreshes == (supersede ? 2 : 1) &&
                   delivered == (evict ? 0 : 1) &&
                   (evict || (delivered_light == expected_light &&
                              cache.GetPublishCount(root) == published &&
                              cache.GetPublishedRenderLightBinding(root) == binding)),
               "ordinary drain delivers the current field once or retires the evicted notice");
        binding->on_refresh = {};
        std::cout << "published_light_notification mode=" << int(probe->notification)
                  << " refusals=" << refusals << " refreshes=" << refreshes
                  << " delivered=" << delivered << " builds=" << mesher.builds << '\n';
        return refusals;
      }
      if (probe && probe->retirement != PublishedLightRetirement::None)
      {
        const auto mode = probe->retirement;
        const auto retire = [&]()
        {
          switch (mode)
          {
          case PublishedLightRetirement::CancelAll:
          case PublishedLightRetirement::FromRefreshCallback:
            cache.CancelAsyncInFlightKeepDirty();
            break;
          case PublishedLightRetirement::OutsideLease:
            cache.CancelAsyncInFlightKeepDirty({2, 0, 0}, 1);
            break;
          case PublishedLightRetirement::RemoveBinding:
            cache.SetPrepareRenderLightFn({});
            break;
          case PublishedLightRetirement::FlatSettings:
            settings.Lighting = LightingMode::Flat;
            cache.SetRenderSettings(settings);
            break;
          case PublishedLightRetirement::None:
            break;
          }
        };
        if (mode == PublishedLightRetirement::OutsideLease)
        {
          observation::Counts inside;
          {
            const observation::Scope allocation(0);
            cache.CancelAsyncInFlightKeepDirty(root, 0);
            inside = observation::Snapshot();
          }
          Expect(inside.attempts == 0 && cache.IsPublishedLightRefreshPending(root),
                 "keep-dirty cancellation does not touch the protected refresh");
        }
        bool threw = false;
        observation::Counts counts;
        std::optional<observation::Scope> allocation;
        if (mode == PublishedLightRetirement::FromRefreshCallback)
          binding->on_refresh = [&]()
          {
            allocation.emplace(probe->cutoff);
            retire();
          };
        else
          allocation.emplace(probe->cutoff);
        try
        {
          if (mode == PublishedLightRetirement::FromRefreshCallback)
            cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
          else
            retire();
        }
        catch (const std::bad_alloc &)
        {
          threw = true;
        }
        counts = observation::Snapshot();
        Expect(allocation.has_value(), "the retirement control reached its allocation window");
        allocation.reset();
        binding->on_refresh = {};
        if (probe->baseline)
        {
          Expect(threw && counts.refusals > 0 && !cache.IsPublishedLightRefreshPending(root) &&
                     !cache.HasPendingStaleLightRemesh(root) && !cache.IsChunkMeshDirty(root),
                 "original cancellation drops the refresh before its successor allocation");
          std::cout << "published_light_cancel_original refresh_lost=1 stale_debt_missing=1\n";
          return counts.attempts;
        }
        const bool refused = probe->cutoff != SIZE_MAX;
        Expect(!threw && (counts.refusals > 0) == refused &&
                   cache.GetPublishedLightRefreshCount() == 0 &&
                   cache.GetMeshedLightRevision(root) == old_light && cache.GetPublishCount(root) == published,
               "retirement does not publish the old queued field");
        if (refused)
        {
          Expect(cache.IsPublishedLightRefreshPending(root) &&
                     !cache.HasPendingStaleLightRemesh(root) &&
                     !cache.RequestPublishedLightRefresh(world, registry, root) &&
                     cache.GetPublishedLightRefreshPendingCount() == 1,
                 "a refused retirement keeps its one request and cannot be replaced by a fresh hint");
          if (probe->evict)
          {
            cache.RemoveChunk(root);
            cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
            Expect(!cache.HasPendingDirty() && !cache.HasPendingStaleLightRemesh(root),
                   "eviction retires the deferred handoff without recreating work");
            return counts.attempts;
          }
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        }
        Expect(!cache.IsPublishedLightRefreshPending(root) && cache.HasPendingStaleLightRemesh(root) &&
                   cache.GetStaleLightRemeshBacklogN() == 1 && cache.GetPublishedLightRefreshCount() == 0,
               "normal drain transfers precisely one repair without republishing a cancelled field");
        cache.RemoveChunk(root);
        Expect(!cache.HasPendingStaleLightRemesh(root), "eviction also retires the admitted repair");
        if (!refused)
          std::cout << "published_light_cancel mode=" << static_cast<int>(mode)
                    << " attempts=" << counts.attempts << " requested_peak=" << counts.peak << '\n';
        return counts.attempts;
      }
      if (probe)
      {
        const auto change_geometry = [&]() { world.SetBlock({13, 8, 14}, kStone); };
        std::optional<observation::Scope> allocation;
        if (probe->after_refresh)
        {
          binding->on_refresh = [&]()
          {
            if (allocation)
              return;
            change_geometry();
            allocation.emplace(probe->cutoff);
          };
        }
        else
        {
          change_geometry();
          allocation.emplace(probe->cutoff);
        }
        bool threw = false;
        try
        {
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
          if (probe->cutoff == 0 && !probe->baseline)
            for (int attempt = 0; attempt < 3; ++attempt)
              cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        }
        catch (const std::bad_alloc &)
        {
          threw = true;
        }
        const auto counts = observation::Snapshot();
        Expect(allocation.has_value(), "fixture reached the stale light-to-mesh transfer");
        allocation.reset();
        binding->on_refresh = {};
        if (probe->baseline)
        {
          Expect(threw && counts.refusals > 0 && !cache.IsPublishedLightRefreshPending(root) &&
                     !cache.IsChunkMeshDirty(root) && cache.GetPublishCount(root) == published,
                 "original stale field drain loses the rebuild on the first allocation refusal");
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
          Expect(!cache.HasPendingDirty(), "a regular drain cannot recover the lost rebuild");
          std::cout << "published_light_original transfer_refusal=1 rebuild_lost=1\n";
          return counts.attempts;
        }
        const bool refused = probe->cutoff != SIZE_MAX;
        Expect(!threw && (counts.refusals > 0) == refused &&
                   cache.GetPublishCount(root) == published && mesher.builds == 1 &&
                   cache.GetMeshedLightRevision(root) == old_light,
               "stale field transfer preserves the current geometry and light metadata");
        if (refused)
        {
          Expect(cache.IsPublishedLightRefreshPending(root) && !cache.IsChunkMeshDirty(root) &&
                     cache.GetChunkMeshRevision(root) == geometry_revision &&
                     cache.GetPublishedLightRefreshPendingCount() == 1,
                 "refusal retains exactly one original refresh request before Dirty admission");
          if (probe->evict)
          {
            cache.RemoveChunk(root);
            cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
            Expect(!cache.HasPendingDirty() && cache.GetGreedyCacheSize() == 0,
                   "eviction retires a refused refresh before it can enqueue anything");
            return counts.attempts;
          }
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        }
        Expect(!cache.IsPublishedLightRefreshPending(root) && cache.IsChunkMeshDirty(root) &&
                   cache.GetDirtyCount() == 1 && cache.GetChunkMeshRevision(root) == geometry_revision + 1,
               "ordinary drain hands the refresh to exactly one geometry rebuild");
        calculate();
        build();
        Expect(mesher.builds == 2 && cache.GetPublishCount(root) == published + 1 &&
                   !cache.HasPendingDirty() && cache.IsPublishedMeshCurrentForInputs(root, world),
               "normal scheduling publishes the updated geometry once");
        if (!refused)
          std::cout << "published_light_refusal after_refresh=" << probe->after_refresh
                    << " attempts=" << counts.attempts << " requested_peak=" << counts.peak << '\n';
        return counts.attempts;
      }
      if (lifecycle == 17)
        Expect(
            world.GetChunkManager().GetChunk(root)->GetLightFieldRevision() ==
                old_light,
            "proof-only refresh establishes calculation without changing field "
            "bytes or revision");
      switch (lifecycle)
      {
      case 1:
        cache.RemoveChunk(root);
        break;
      case 2:
        cache.RemoveColumn(root, 0, 0);
        break;
      case 3:
        cache.GetCaptureStore().BumpWorldEpoch();
        break;
      case 4:
        world.SetBlock({13, 8, 14}, kStone);
        cache.MarkDirtyPriority(root);
        break;
      case 5:
        world.GetChunkManager().RemoveChunk(root);
        world.SetBlock({14, 8, 14}, kStone);
        break;
      case 6:
        cache.CancelAsyncMeshWork();
        break;
      case 7:
        cache.CancelAsyncInFlightKeepDirty();
        break;
      case 8:
        cache.CancelInFlightOutsideHorizontalRadius({100, 0, 100}, 1);
        break;
      case 9:
        cache.SetPrepareRenderLightFn({});
        break;
      case 10:
        settings.Lighting = LightingMode::Flat;
        cache.SetRenderSettings(settings);
        break;
      case 11:
        binding->reject_refresh = true;
        for (int tick = 0; tick < 8; ++tick)
        {
          cache.MarkDirtyPriority(
              root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
          cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
          Expect(cache.GetPublishedLightRefreshPendingCount() == 1 &&
                     cache.GetMeshedLightRevision(root) == old_light &&
                     mesher.builds == 1 &&
                     cache.GetPublishCount(root) == published &&
                     !cache.IsChunkMeshDirty(root),
                 "unavailable field resource retains one fair retry without "
                 "remeshing");
          Expect(!cache.IsPublishedMeshCurrentForInputs(root, world),
                 "retained predecessor cannot certify an unavailable "
                 "replacement field");
        }
        binding->reject_refresh = false;
        break;
      case 12:
        binding->on_refresh = [&]() { cache.CancelAsyncMeshWork(); };
        break;
      case 13:
        binding->on_refresh = [&]() { world.SetBlock({13, 8, 14}, kStone); };
        break;
      case 14:
        binding->on_refresh = [&]()
        {
          cache.RemoveChunk(root);
          world.GetChunkManager().RemoveChunk(root);
          world.SetBlock({14, 8, 14}, kStone);
        };
        break;
      case 15:
        binding->on_refresh = [&]() { binding->live = false; };
        break;
      case 16:
        binding->on_refresh = [&]()
        {
          cache.CancelAsyncMeshWork();
          Expect(cache.RequestPublishedLightRefresh(world, registry, root),
                 "cancelled field callback can admit a new request for the "
                 "same publication");
        };
        break;
      default:
        break;
      }
      cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      if (lifecycle == 16)
      {
        Expect(
            cache.GetPublishedLightRefreshPendingCount() == 1 &&
                cache.GetPublishedLightRefreshCount() == 0 &&
                cache.GetMeshedLightRevision(root) == old_light,
            "cancelled stack owner cannot consume a replacement field request");
        binding->on_refresh = {};
        cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      }
      const bool updated = lifecycle == 0 || lifecycle == 11 ||
                           lifecycle == 16 || lifecycle == 17 ||
                           lifecycle == 18;
      if (cache.GetPublishedLightRefreshCount() != uint64_t(updated))
        std::cerr << "field-refresh lifecycle=" << lifecycle
                  << " async=" << asynchronous << '\n';
      Expect(cache.GetPublishedLightRefreshPendingCount() == 0 &&
                 cache.GetPublishedLightRefreshCount() == uint64_t(updated) &&
                 mesher.builds == 1,
             "field-refresh cancellation source identity and callback "
             "lifecycle are respected");
      if (lifecycle == 13 || lifecycle == 15)
        Expect(!cache.IsPublishedMeshCurrentForInputs(root, world),
               "changed geometry or dead binding cannot certify a physical "
               "publication after field refresh");
      if (lifecycle == 1 || lifecycle == 2 || lifecycle == 14)
      {
        Expect(cache.GetGreedyCacheSize() == 0 &&
                   cache.GetPublishCount(root) == 0,
               "eviction cannot republish a cancelled physical field");
        continue;
      }
      Expect(cache.GetPublishCount(root) == published,
             "field refresh never changes the geometry publication count");
      if (updated)
      {
        if (lifecycle == 0)
          Expect(cache.IsPublishedMeshCurrentForInputs(root, world),
                 "light-only refresh leaves physical publication current "
                 "without rebuilding legacy baked-light stamps");
        const auto current = world.CaptureRenderLightSnapshot(root);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        Expect(
            current && binding == cache.GetPublishedRenderLightBinding(root) &&
                binding->Matches(cache.GetCaptureStore().WorldEpoch(),
                                 binding->GeometryInputs(), *current) &&
                cache.GetMeshedLightRevision(root) ==
                    chunk->GetLightFieldRevision() &&
                cache.GetChunkMeshRevision(root) == geometry_revision &&
                cache.GetRenderDemandStore().Find(root)->published_light_rev ==
                    chunk->GetLightFieldRevision(),
            "field refresh updates compatible resource and demand while "
            "preserving geometry identity");
      }
      else
        Expect(cache.GetMeshedLightRevision(root) == old_light,
               "cancelled or superseded field work cannot advance published "
               "light metadata");
      if (lifecycle == 4 || lifecycle == 5 || lifecycle == 13)
      {
        binding->on_refresh = {};
        Expect(cache.IsChunkMeshDirty(root),
               "actual geometry edit keeps a rebuild obligation");
        calculate();
        build();
        Expect(mesher.builds == 2 &&
                   cache.GetPublishCount(root) == published + 1,
               "actual changed geometry rebuilds and publishes after field "
               "work retires");
      }
    }
  return 0;
}

static void TestPublishedLightRefreshFairness(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    bool allocation_refused = false)
{
  using namespace cutum;
  for (bool cancel_batch : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetRepairGuardWorld(&world);
    cache.SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
           const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          auto binding =
              std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
          binding->refreshable = true;
          return binding;
        });
    const auto calculate = [&](glm::ivec3 coord)
    {
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto field =
          UChunkRelightSnapshot::CaptureSections(world, spec, {coord})
              .Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "field fairness fixture computes actual complete field");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          coord, *field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "field fairness fixture installs actual calculation proof");
    };
    std::array<glm::ivec3, 9> coords;
    for (size_t n = 0; n < coords.size(); ++n)
    {
      coords[n] = {static_cast<int>(n) * 4, 0, 0};
      world.SetBlock(coords[n] * CHUNK_SIZE + glm::ivec3(14, 8, 14), kStone);
      calculate(coords[n]);
      cache.MarkDirtyPriority(coords[n]);
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
      Expect(cache.GetPublishCount(coords[n]) == 1,
             "field fairness fixture publishes actual synchronous geometry");
    }
    for (const auto coord : coords)
    {
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(16, 8, 16), kFire);
      for (int duplicate = 0; duplicate < 8; ++duplicate)
        cache.MarkDirtyPriority(
            coord, MeshRevisionBumpReason::PriorityRelitInstallRepair);
    }
    Expect(cache.GetPublishedLightRefreshPendingCount() == coords.size() &&
               cache.GetPublishedLightRefreshPendingCount() <=
                   cache.GetGreedyCacheSize() &&
               mesher.builds == coords.size(),
           "field queue deduplicates requests and stays bounded by resident "
           "published artifacts");
    const auto target = coords.back();
    const auto before = cache.GetMeshedLightRevision(target);
    calculate(target);
    auto binding = std::dynamic_pointer_cast<TestRenderLightBinding>(
        cache.GetPublishedRenderLightBinding(target));
    if (cancel_batch)
      binding->on_refresh = [&]() { cache.CancelAsyncMeshWork(); };
    if (allocation_refused)
    {
      observation::Counts counts;
      {
        const observation::Scope allocation(0);
        for (int round = 0; round < 2; ++round)
          cache.ConsumeGpuApplyBacklog(world, registry, 4, 0, 0);
        counts = observation::Snapshot();
      }
      Expect(cache.GetPublishedLightRefreshPendingCount() == coords.size() &&
                 cache.GetPublishedLightRefreshCount() == 0 && counts.peak == 0,
             "every ticket survives two bounded passes without allocation backing");
      cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
      std::cout << "published_light_fairness cancel=" << cancel_batch
                << " validation_refusals=" << counts.refusals << " requested_peak=" << counts.peak
                << " ready_peer_first=1\n";
    }
    else
    {
      for (int round = 0; round < 3; ++round)
        cache.ConsumeGpuApplyBacklog(world, registry, 4, 0, 0);
    }
    Expect(mesher.builds == coords.size() && cache.GetPublishCount(target) == 1,
           "field queue pressure never schedules geometry work");
    if (cancel_batch)
      Expect(cache.GetPublishedLightRefreshPendingCount() == 0 &&
                 cache.GetPublishedLightRefreshCount() == 0 &&
                 cache.GetMeshedLightRevision(target) == before,
             "callback cancellation clears a multi-entry batch without "
             "consuming cancelled work");
    else
    {
      Expect(cache.GetPublishedLightRefreshCount() == 1 &&
                 cache.GetPublishedLightRefreshPendingCount() ==
                     coords.size() - 1 &&
                 cache.GetMeshedLightRevision(target) > before,
             "ready field behind eight unready peers publishes within three "
             "bounded rounds");
      for (size_t n = 0; n + 1 < coords.size(); ++n)
        cache.RemoveColumn(coords[n], 0, 0);
      Expect(cache.GetPublishedLightRefreshPendingCount() == 0 &&
                 cache.GetGreedyCacheSize() == 1,
             "column eviction releases every corresponding field queue ticket");
    }
  }
}

static void TestGeometryWaitsForPhysicalLight(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool use_gpu = false,
    bool synchronous = false, bool deferred = false,
    bool extract_batches = false, bool delivery_refusal_only = false)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (int lifecycle = delivery_refusal_only ? 16 : 0;
       lifecycle < (delivery_refusal_only ? 19 : 16); ++lifecycle)
  {
    const bool delivery_refusal = lifecycle >= 16;
    const bool evict_during_binding = lifecycle == 18;
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(
        static_cast<uint64_t>(LightingMode::Full));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({4, 4, 4}, kStone);
    auto *chunk = world.GetChunkManager().GetChunk(root);
    SectionRenderLightBindings resources;
    CountingPhysicalMesher mesher;
    mesher.deferred = deferred;
    mesher.extract_batches = extract_batches;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = !synchronous;
    if (deferred)
      settings.GpuPackedMeshing = false;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    if (use_gpu)
      Expect(resources.BeginWorld(
                 cache.GetCaptureStore().WorldEpoch(),
                 world
                     .CaptureGeometryRenderInputs(
                         root, registry.GetDefinitionsCatalogSnapshot())
                     .world_geometry_identity,
                 4, 4u * SectionLightVolume::CellCount, 4),
             "awaiting-field GPU owner initializes");
    bool refuse = delivery_refusal && !evict_during_binding;
    std::optional<observation::Scope> refusal;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (refuse)
          {
            if (!refusal)
              refusal.emplace(0);
            return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
          }
          if (evict_during_binding)
            cache.RemoveChunk(root);
          if (use_gpu)
            return resources.Prepare(epoch, geometry, light);
          return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                          light);
        });
    cache.MarkDirtyPriority(root);
    const auto geom = cache.GetChunkMeshRevision(root);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(root, geom, chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                      chunk->GetIncarnation());
    Expect(
        ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world,
                                                                root, geom)
            .has_value(),
        "awaiting-field fixture captures actual geometry before calculation");
    const auto initial =
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(synchronous
               ? initial.SyncRebuilt == 1
               : initial.Scheduled == 1 &&
                     cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "actual builder computes geometry before the physical field");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    Expect(mesher.builds == 1 && cache.HasInflightMeshBuild(root) &&
               !cache.IsChunkMeshDirty(root) &&
               !cache.HasDrawableGreedyMesh(root) &&
               cache.GetGeometryAwaitingLightCount() == 1 &&
               cache.GetGeometryAwaitingLightBytes() > 0,
           "completed geometry keeps one owner while awaiting physical light");
    for (int tick = 0; tick < 8; ++tick)
    {
      if (synchronous && tick == 1)
        cache.SetRenderSettings(settings);
      if (tick == 2)
        cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
      if (tick == 4)
        cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      if (tick == 6)
        cache.DrainAsyncMeshResults(world, registry, 8);
      const auto next =
          cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
      Expect(next.Scheduled == 0 && mesher.builds == 1 &&
                 cache.GetChunkMeshRevision(root) == geom &&
                 cache.HasPendingDirty(),
             "waiting for field cannot resubmit geometry or lose durable work");
    }
    switch (lifecycle)
    {
    case 1:
      world.SetBlock({5, 4, 4}, kStone);
      cache.MarkDirtyPriority(root);
      break;
    case 2:
      cache.RemoveChunk(root);
      break;
    case 3:
      cache.RemoveColumn(root, 0, 0);
      break;
    case 4:
      cache.GetCaptureStore().BumpWorldEpoch();
      break;
    case 5:
      cache.CancelAsyncMeshWork();
      break;
    case 6:
      cache.CancelAsyncInFlightKeepDirty();
      break;
    case 7:
      cache.CancelInFlightOutsideHorizontalRadius({100, 0, 100}, 1);
      break;
    case 8:
      cache.SetPrepareRenderLightFn({});
      break;
    case 9:
      cache.MarkAllDirty();
      break;
    case 10:
      world.SetBlock({5, 4, 4}, kStone);
      break;
    case 11:
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      break;
    case 12:
      settings.AsyncMeshing = synchronous;
      cache.SetRenderSettings(settings);
      break;
    case 13:
      world.GetChunkManager().RemoveChunk(root);
      break;
    case 14:
    {
      const auto previous_incarnation = chunk->GetIncarnation();
      world.GetChunkManager().RemoveChunk(root);
      world.SetBlock({4, 4, 4}, kStone);
      chunk = world.GetChunkManager().GetChunk(root);
      Expect(chunk->GetIncarnation() != previous_incarnation,
             "same-coordinate reload has a distinct geometry incarnation");
      break;
    }
    default:
      break;
    }
    if (lifecycle == 15)
    {
      cache.GetCaptureStore().SetLightInputsPolicy(
          MeshLightInputs::PhysicalField);
      cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::Baked);
    }
    if (lifecycle == 11 || lifecycle == 12)
    {
      Expect(cache.GetGeometryAwaitingLightCount() == 0 &&
                 cache.GetGeometryAwaitingLightBytes() == 0 &&
                 cache.IsChunkMeshDirty(root) &&
                 cache.GetPublishCount(root) == 0,
             "render policy change releases pending owner and preserves retry");
      continue;
    }
    if (lifecycle == 13)
    {
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      Expect(
          cache.GetGeometryAwaitingLightCount() == 0 &&
              cache.GetGeometryAwaitingLightBytes() == 0 &&
              cache.GetPublishCount(root) == 0,
          "world eviction retires pending geometry without cache notification");
      continue;
    }
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1,
           "awaiting-field fixture computes real physical output");
    chunk->ReplaceComputedLightVolume(*field.chunks[0].padded_light, true,
                                      true);
    Expect(world.RecordLightCalculation(
               field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "awaiting-field fixture installs actual calculation proof");
    demand.NoteDemand(root, geom, chunk->GetLightFieldRevision(), 0, 2.0, epoch,
                      chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(),
                                       chunk->GetBlockIdRevision());
    const GreedyMeshVertex *original = nullptr;
    if (delivery_refusal)
    {
      original = ChunkMeshCaptureAdmissionTestAccess::AwaitingLightVertices(cache, root);
      const auto original_credit = UPipelineAdmission::Get().ResultPendingBytes();
      const auto charge = cache.GetGeometryAwaitingLightBytes();
      if (evict_during_binding)
      {
        ChunkMeshCaptureAdmissionTestAccess::DrainAwaitingLight(cache, world, registry);
        Expect(cache.GetPublishCount(root) == 0 && !cache.HasInflightMeshBuild(root) &&
                   cache.GetGeometryAwaitingLightCount() == 0 &&
                   cache.GetGeometryAwaitingLightBytes() == 0 &&
                   UPipelineAdmission::Get().ResultPendingBytes() < original_credit,
               "binding callback eviction retires the CPU node without publishing it");
        std::cout << "ready_field_cpu_reentrant_eviction retired=1\n";
        continue;
      }
      bool retained = true;
      bool threw = false;
      try
      {
        for (int attempt = 0; attempt < 4; ++attempt)
        {
          ChunkMeshCaptureAdmissionTestAccess::DrainAwaitingLight(cache, world, registry);
          retained &= cache.GetGeometryAwaitingLightBytes() == charge &&
              UPipelineAdmission::Get().ResultPendingBytes() == original_credit &&
              ChunkMeshCaptureAdmissionTestAccess::AwaitingLightVertices(cache, root) == original;
        }
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      const auto refusals = refusal ? observation::Snapshot().refusals : 0;
      refusal.reset();
      Expect(!threw && original && retained && refusals >= 4 &&
                 cache.GetPublishCount(root) == 0 && mesher.builds == 1,
             "current CPU field handoff must retain geometry through persistent allocation refusal");
      std::cout << "ready_field_cpu_refusal evict=" << (lifecycle == 17)
                << " refusals=" << refusals << " charge=" << charge << '\n';
      refuse = false;
      if (lifecycle == 17)
      {
        cache.RemoveChunk(root);
        Expect(cache.GetGeometryAwaitingLightCount() == 0 &&
                   cache.GetGeometryAwaitingLightBytes() == 0 &&
                   UPipelineAdmission::Get().ResultPendingBytes() < original_credit,
               "eviction releases the held CPU result and credit after field readiness");
        continue;
      }
    }
    if (synchronous)
      cache.DrainPendingGpuMeshes(world, registry, 8, 0);
    else
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    if (lifecycle && !delivery_refusal)
    {
      if (cache.GetGeometryAwaitingLightCount() != 0 ||
          cache.GetGeometryAwaitingLightBytes() != 0 ||
          cache.GetPublishCount(root) != 0)
        std::cerr << "awaiting-field lifecycle=" << lifecycle << '\n';
      Expect(cache.GetGeometryAwaitingLightCount() == 0 &&
                 cache.GetGeometryAwaitingLightBytes() == 0 &&
                 cache.GetPublishCount(root) == 0 && mesher.builds == 1,
             "edit eviction cancellation or epoch change retires pending "
             "geometry");
      if (lifecycle == 1 || lifecycle == 10 || lifecycle == 14)
        Expect(cache.IsChunkMeshDirty(root) &&
                   cache.GetChunkMeshRevision(root) > geom,
               "actual geometry change advances the retry target after "
               "validation");
      continue;
    }
    const auto binding = cache.GetPublishedRenderLightBinding(root);
    const auto current = world.CaptureRenderLightSnapshot(root);
    Expect(mesher.builds == 1 && cache.GetPublishCount(root) == 1 &&
               cache.HasDrawableGreedyMesh(root) &&
               !cache.HasProvisionalLightPreview(root) && binding && current &&
               binding->Matches(epoch, binding->GeometryInputs(), *current) &&
               cache.GetMeshedLightRevision(root) ==
                   chunk->GetLightFieldRevision(),
           "computed field publishes retained actual geometry without a second "
           "build");
    if (delivery_refusal)
      Expect(ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, root) == original,
             "field recovery publishes the original CPU vertex backing");
    Expect(demand.Find(root)->published_geom_rev == geom &&
               demand.Find(root)->published_light_rev ==
                   chunk->GetLightFieldRevision(),
           "late-paired publication satisfies actual render-demand revisions");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
    if (use_gpu)
      ProbeCertifiedBinding(resources, binding);
#endif
    for (int tick = 0; tick < 8; ++tick)
    {
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
      Expect(mesher.builds == 1 && cache.GetPublishCount(root) == 1 &&
                 !cache.HasPendingDirty(),
             "late physical pairing cannot dirty historical baked halo inputs");
    }
  }
}

static void TestGeometryLightAdmissionRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(-3, 0, 2);
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
  size_t refusals = 0;
  for (size_t prefix = 0; prefix != 16; ++prefix)
  {
    UChunkMeshCache cache;
    cache.SetRenderSettings(MakeFrustumMeshSettings());
    cache.SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
           const SectionRenderLightSnapshot &light)
        { return std::make_shared<TestRenderLightBinding>(epoch, geometry, light); });
    cache.MarkDirtyPriority(coord);
    const auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, coord);
    MeshBuildResult result;
    result.coord = coord;
    result.sourceRevision = snapshot.sourceRevision;
    result.sourceWorldEpoch = snapshot.sourceWorldEpoch;
    result.sourceCaptureGeneration = snapshot.sourceCaptureGeneration;
    result.lightInputs = snapshot.lightInputs;
    result.InputStamps = snapshot.inputStamps;
    result.InputStampsValid = snapshot.inputStampsValid;
    result.InputCatalog = registry.GetDefinitionsCatalogSnapshot();
    result.GeometryInputs = snapshot.GeometryRenderInputs(result.InputCatalog);
    result.batches.emplace_back();
    result.batches.front().vertices.reserve(8);
    result.crossCenters[kStone].reserve(4);
    const auto *vertices = result.batches.front().vertices.data();
    bool retained = false;
    bool threw = false;
    {
      const observation::Scope allocation(prefix);
      try
      {
        retained = ChunkMeshCaptureAdmissionTestAccess::RetainAwaitingLight(
            cache, world, registry, result);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
    }
    Expect(!threw, "awaiting-field admission must report allocation refusal to its caller");
    if (!retained)
    {
      ++refusals;
      Expect(observation::Snapshot().refusals > 0 &&
                 cache.GetGeometryAwaitingLightCount() == 0 &&
                 cache.GetGeometryAwaitingLightBytes() == 0 &&
                 !cache.HasInflightMeshBuild(coord) && cache.IsChunkMeshDirty(coord) &&
                 result.batches.front().vertices.data() == vertices,
             "allocation refusal keeps the dirty obligation and exact candidate");
      Expect(ChunkMeshCaptureAdmissionTestAccess::RetainAwaitingLight(cache, world, registry, result),
             "the original candidate can be admitted after capacity returns");
    }
    Expect(cache.IsGeometryAwaitingLight(coord) && cache.GetGeometryAwaitingLightBytes() > 0 &&
               ChunkMeshCaptureAdmissionTestAccess::AwaitingLightFront(cache) == coord &&
               !cache.IsChunkMeshDirty(coord),
           "admission installs the complete awaiting-field owner once");
    cache.RemoveChunk(coord);
    Expect(cache.GetGeometryAwaitingLightCount() == 0 && cache.GetGeometryAwaitingLightBytes() == 0,
           "eviction returns the awaiting-field owner and byte charge");
    if (retained)
    {
      Expect(refusals > 0, "the fixture reaches at least one refusal");
      std::cout << "awaiting_light_admission_refusal prefixes=" << refusals << '\n';
      return;
    }
  }
  Expect(false, "the awaiting-field admission succeeds within the allocation prefixes");
}

enum class MeshPublicationProbe { None, Baseline, Recovery, Eviction };

static size_t TestOrphanFirstMeshRepair(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, size_t prefix,
    bool original = false, bool evict = false)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0);
  world.SetBlock({8, 8, 8}, kStone);
  UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.SetMeshRebuildFocus(coord, 4, 1);
  cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
  cache.RequestRemeshAfterApply(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope allocation(prefix);
    try
    {
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (original)
  {
    Expect(threw && counts.refusals > 0 && !cache.IsRemeshAfterApplyPending(coord) &&
               !cache.IsChunkMeshDirty(coord),
           "original sweep loses the only first-mesh repair request");
    std::cout << "orphan_first_mesh_repair_original threw=1 pending=0 dirty=0\n";
    return counts.attempts;
  }
  Expect(!threw && cache.GetChunkMeshRevision(coord) == revision &&
             (counts.refusals != 0) == (prefix != SIZE_MAX) &&
             (cache.IsRemeshAfterApplyPending(coord) != cache.IsChunkMeshDirty(coord)),
         "a single owner retains the first-mesh repair across backlog admission");
  if (evict)
  {
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
  }
  cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
  Expect(!cache.IsRemeshAfterApplyPending(coord) &&
             cache.IsChunkMeshDirty(coord) == !evict &&
             cache.GetChunkMeshRevision(coord) == revision,
         "ordinary tick transfers the repair unless its section is evicted");
  if (prefix == SIZE_MAX)
    std::cout << "orphan_first_mesh_repair prefixes=" << counts.attempts
              << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

static size_t TestSoftDeferHoldAdmission(size_t prefix, bool original = false)
{
  cutum::UChunkMeshCache cache;
  const glm::ivec3 coord(12, 0, 0);
  std::vector<glm::ivec3> notices;
  int callback_attempts = 0;
  cache.SetOnSoftDeferHeldFn([&](glm::ivec3 target)
  {
    ++callback_attempts;
    notices.push_back(target);
  });

  bool threw = false;
  observation::Counts counts;
  {
    observation::Scope allocate(prefix);
    try
    {
      cache.HoldSoftDeferFirstMesh(coord);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (original)
  {
    Expect(threw && counts.refusals == 1 && callback_attempts == 1 &&
               cache.IsSoftDeferHeld(coord) && notices.empty(),
           "original hold exposes membership after the first notice fails");
    cache.HoldSoftDeferFirstMesh(coord);
    Expect(callback_attempts == 1 && notices.empty(),
           "original repeated hold skips the missing notice");
    std::cout << "soft_defer_hold_original threw=1 held=1 first_mesh_notice=0 retry_notice=0\n";
    return counts.attempts;
  }
  const bool refused = prefix != SIZE_MAX;
  Expect(!threw && (counts.refusals > 0) == refused &&
             cache.IsSoftDeferHeld(coord) != refused &&
             notices.size() == (refused ? 0 : 1) &&
             cache.GetSoftDeferHeldAge(coord) == 0,
         "hold membership is published only after its initial notice succeeds");
  cache.HoldSoftDeferFirstMesh(coord);
  cache.HoldSoftDeferFirstMesh(coord);
  Expect(cache.IsSoftDeferHeld(coord) && notices.size() == 1 && notices.front() == coord,
         "ordinary retry publishes precisely one accepted hold notice");
  if (!refused)
    std::cout << "soft_defer_hold prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

static void TestSoftDeferHoldTick(cutum::UBlockRegistry &registry,
                                const cutum::UBlockDefinitionStorage *definitions,
                                bool evict)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(20, 0, -3);
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.Lighting = LightingMode::Flat;
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(glm::ivec3(0), 4, 1);
  cache.SetEnterLitQuiesce(true);
  MeshWorkAdmission paused;
  paused.enforce_schedule_lanes = true;
  cache.SetMeshWorkAdmission(paused);

  bool defer_lighting = true;
  cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target) { return defer_lighting && target == coord; });
  std::vector<glm::ivec3> notices;
  bool refuse_notice = true;
  int refusals = 0;
  cache.SetOnSoftDeferHeldFn([&](glm::ivec3 target)
  {
    if (refuse_notice)
    {
      observation::Scope allocate(0);
      try
      {
        // Force the same allocation even after the first delivery grows capacity.
        notices.reserve(notices.capacity() + 1);
      }
      catch (const std::bad_alloc &)
      {
        refusals += static_cast<int>(observation::Snapshot().refusals);
        throw;
      }
    }
    notices.push_back(target);
  });
  cache.MarkDirtyPriority(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto tick = [&] { cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0); };
  tick();
  tick();
  Expect(refusals >= 2 && cache.IsChunkMeshDirty(coord) && !cache.IsSoftDeferHeld(coord) &&
             cache.GetChunkMeshRevision(coord) == revision && notices.empty(),
         "ordinary prune preserves the exact first-mesh request through repeated refusal");
  refuse_notice = false;
  tick();
  Expect(!cache.IsChunkMeshDirty(coord) && cache.IsSoftDeferHeld(coord) && notices.size() == 1,
         "ordinary prune transfers the request once notification succeeds");
  refuse_notice = true;
  const int before_refresh = refusals;
  tick();
  Expect(refusals == before_refresh + 1 && cache.IsSoftDeferHeld(coord) &&
             !cache.IsChunkMeshDirty(coord) && cache.GetSoftDeferHeldAge(coord) == 0,
         "refused refresh preserves the hold without advancing its age");
  if (evict)
  {
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
    tick();
    Expect(!cache.IsSoftDeferHeld(coord) && !cache.IsChunkMeshDirty(coord) &&
               cache.GetSoftDeferHeldAgeMax() == 0 && refusals == before_refresh + 1,
           "eviction retires the hold and its notification retry");
    return;
  }
  refuse_notice = false;
  defer_lighting = false;
  notices.reserve(3);
  {
    observation::Scope allocate(0);
    ChunkMeshCaptureAdmissionTestAccess::RequeueSoftDefer(cache);
    Expect(observation::Snapshot().refusals == 1,
           "the reopened light gate reaches the refused Dirty allocation");
  }
  Expect(cache.IsSoftDeferHeld(coord) && !cache.IsChunkMeshDirty(coord) &&
             cache.GetChunkMeshRevision(coord) == revision,
         "the original hold survives refusal preparing the Dirty admission");
  tick();
  Expect(!cache.IsSoftDeferHeld(coord) && cache.IsChunkMeshDirty(coord) && notices.size() == 3,
         "the normal tick returns the held section to Dirty when lighting opens");
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  cache.SetEnterLitQuiesce(false);
  cache.SetMeshRebuildFocus(coord, 4, 2);
  cache.SetMeshWorkAdmission({});
  const auto recovered_revision = cache.GetChunkMeshRevision(coord);
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(coord, recovered_revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    epoch, chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, recovered_revision)
             .has_value() &&
             cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "the restored request schedules one real first mesh");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) == 1 &&
             mesher.builds == 1,
         "the original retained request delivers a drawable after lighting settles");
  std::cout << "soft_defer_hold_tick refusals=" << refusals << " delivered=" << notices.size() << '\n';
}

static void TestSoftDeferHoldCapacity()
{
  cutum::UChunkMeshCache cache;
  int notices = 0;
  cache.SetOnSoftDeferHeldFn([&](glm::ivec3) { ++notices; });
  for (int x = 0; x < 384; ++x)
    Expect(cache.HoldSoftDeferFirstMesh({x, 0, 0}), "hold admission succeeds below capacity");
  const glm::ivec3 next(384, 0, 0);
  Expect(!cache.HoldSoftDeferFirstMesh(next) && cache.GetSoftDeferHeldCount() == 384 &&
             !cache.IsSoftDeferHeld(next) && notices == 384,
         "full hold queue refuses the new owner without dropping or notifying an existing owner");
  cache.RemoveChunk({0, 0, 0});
  Expect(cache.HoldSoftDeferFirstMesh(next) && cache.IsSoftDeferHeld(next) &&
             cache.GetSoftDeferHeldCount() == 384 && notices == 385,
         "eviction frees one place for the previously refused hold");
  std::cout << "soft_defer_hold_capacity=384 next_after_eviction=1\n";
}

enum class SoftDeferResultProbe { None, Retry, Evict, Capacity };

static void TestSoftDeferReturnedResult(cutum::UBlockWorld &world,
                                      cutum::UBlockRegistry &registry,
                                      cutum::UChunkMeshCache &cache,
                                      glm::ivec3 coord, SoftDeferResultProbe probe)
{
  using cutum::ChunkMeshCaptureAdmissionTestAccess;
  bool refuse = true;
  int refusals = 0;
  std::vector<glm::ivec3> notices;
  cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target) { return target == coord; });
  cache.SetOnSoftDeferHeldFn([&](glm::ivec3 target)
  {
    if (target != coord)
      return;
    if (refuse)
    {
      observation::Scope allocate(0);
      try
      {
        notices.push_back(target);
      }
      catch (const std::bad_alloc &)
      {
        refusals += static_cast<int>(observation::Snapshot().refusals);
        throw;
      }
      return;
    }
    notices.push_back(target);
  });
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto drain = [&] { cache.DrainAsyncMeshResults(world, registry, 8); };
  if (probe == SoftDeferResultProbe::Capacity)
  {
    for (int x = 1; x <= 384; ++x)
      Expect(cache.HoldSoftDeferFirstMesh(coord + glm::ivec3(x, 0, 0)),
             "populate the hold set before draining an independent result");
    drain();
    Expect(ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 0 &&
               !cache.HasInflightMeshBuild(coord) &&
               !cache.IsSoftDeferHeld(coord) && cache.IsChunkMeshDirty(coord) &&
               cache.GetSoftDeferHeldCount() == 384 && cache.HasDrawableGreedyMesh(coord) &&
               cache.GetPublishCount(coord) == 1 && notices.empty() && refusals == 0,
           "full hold admission passes the ready result back to Dirty and unblocks delivery");
    std::cout << "soft_defer_returned_capacity dirty=1 held=384\n";
    return;
  }
  drain();
  drain();
  Expect(refusals == 2 && ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 1 &&
             ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision) &&
             !cache.IsChunkMeshDirty(coord) &&
             !cache.IsSoftDeferHeld(coord) && cache.GetChunkMeshRevision(coord) == revision &&
             cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) == 1,
         "the rejected empty completion keeps its active identity and drawable predecessor");
  if (probe == SoftDeferResultProbe::Evict)
  {
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
    drain();
    Expect(ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 0 &&
               !cache.HasInflightMeshBuild(coord) &&
               !cache.IsSoftDeferHeld(coord) && notices.empty() && refusals == 2,
           "unload retires the refused ready result without delivering its notice");
    return;
  }
  refuse = false;
  drain();
  Expect(ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 0 &&
             !cache.HasInflightMeshBuild(coord) &&
             !cache.IsSoftDeferHeld(coord) && cache.IsChunkMeshDirty(coord) &&
             cache.HasDrawableGreedyMesh(coord) &&
             cache.GetPublishCount(coord) == 1 && notices.size() == 1,
         "successful notice and underfeet admission transfer the result to Dirty with the prior draw");
  std::cout << "soft_defer_returned_result refusals=" << refusals << " delivered=" << notices.size() << '\n';
}

static size_t TestEnterRejectedCpuMeshRepair(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, size_t prefix,
    bool original, bool with_follow_up, bool evict = false,
    SoftDeferResultProbe soft_defer = SoftDeferResultProbe::None)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0), voxel(8);
  world.SetBlock(voxel, kStone);
  UFlatLightingPipeline flat;
  GatedPhysicalMesher mesher;
  mesher.Release();
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  const auto prepare = [&]
  {
    flat.FillAllLoadedChunks(world);
    const auto revision = cache.GetChunkMeshRevision(coord);
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                      epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision)
               .has_value(),
           "enter-gated fixture captures the current inputs");
  };
  const auto schedule = [&]
  {
    prepare();
    Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) &&
               cache.GetMeshCompletedSize() == 1,
           "enter-gated fixture finishes a real CPU build");
  };
  cache.MarkDirtyPriority(coord);
  schedule();
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) == 1,
         "enter-gated fixture keeps a drawable predecessor");

  world.SetBlock(voxel, BLOCK_AIR);
  cache.MarkDirtyPriority(coord);
  schedule();
  if (soft_defer != SoftDeferResultProbe::None)
  {
    TestSoftDeferReturnedResult(world, registry, cache, coord, soft_defer);
    Expect(mesher.builds == 2, "the retained async result needs no replacement build");
    return 0;
  }
  MeshWorkAdmission paused_schedule;
  paused_schedule.enforce_schedule_lanes = true;
  paused_schedule.max_schedule = 0;
  cache.SetMeshWorkAdmission(paused_schedule);
  cache.SetEnterLitQuiesce(true);
  if (with_follow_up)
    cache.RequestRemeshAfterApply(coord);
  std::optional<observation::Scope> allocation;
  int visits = 0;
  cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target)
  {
    Expect(target == coord, "allocation control reaches the gated mesh");
    if (++visits == 1)
      allocation.emplace(prefix);
    return true;
  });
  bool threw = false;
  try
  {
    cache.DrainAsyncMeshResults(world, registry, 8);
  }
  catch (const std::bad_alloc &)
  {
    threw = true;
  }
  const auto counts = observation::Snapshot();
  allocation.reset();
  Expect(visits > 0 && cache.HasDrawableGreedyMesh(coord) &&
             cache.GetPublishCount(coord) == 1 && mesher.builds == 2,
         "the gate keeps the real published predecessor");
  if (original)
  {
    Expect(threw && counts.refusals && !cache.IsRemeshAfterApplyPending(coord) &&
               !cache.IsChunkMeshDirty(coord) && !cache.HasInflightMeshBuild(coord) &&
               !ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache),
           "original gate loses both the completion and the pending repair");
    std::cout << "enter_cpu_repair_original threw=1 retained_completion=0 pending=0 dirty=0\n";
    return counts.attempts;
  }
  Expect(!threw && (counts.refusals != 0) == (prefix != SIZE_MAX) &&
             (cache.IsRemeshAfterApplyPending(coord) ||
              (cache.HasInflightMeshBuild(coord) &&
               ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 1)),
         "either the original completion or the parked request owns the rejected repair");
  cache.SetDeferMeshUntilLitFn([](glm::ivec3) { return true; });
  if (evict)
  {
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
  }
  cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
  if (cache.IsRemeshAfterApplyPending(coord) == evict || cache.HasInflightMeshBuild(coord) ||
      cache.IsChunkMeshDirty(coord) ||
      ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache))
    std::cerr << "enter repair retry prefix=" << prefix << " follow_up=" << with_follow_up
              << " evict=" << evict << " dirty=" << cache.IsChunkMeshDirty(coord)
              << " active=" << cache.HasInflightMeshBuild(coord)
              << " pending=" << cache.IsRemeshAfterApplyPending(coord)
              << " returned=" << ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache)
              << '\n';
  Expect(cache.IsRemeshAfterApplyPending(coord) == !evict && !cache.HasInflightMeshBuild(coord) &&
             !cache.IsChunkMeshDirty(coord) &&
             !ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache),
         "normal drain parks the repair or retires the evicted work");
  if (!evict)
  {
    cache.SetMeshWorkAdmission({});
    for (int tick = 0; tick < 3; ++tick)
      Expect(cache.RebuildDirtyChunksWithStats(world, registry, 8, 8, false, 0).Scheduled == 0 &&
                 cache.GetPublishCount(coord) == 1 && cache.IsRemeshAfterApplyPending(coord) &&
                 mesher.builds == 2,
             "the gate preserves the previous image without rebuilding the same empty result");
    cache.SetMeshWorkAdmission(paused_schedule);
    // The observer cannot start another epoch while a successfully counted
    // node is still live. The cases with unobserved backing cover reopening.
    if (counts.live == 0)
    {
      cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target)
      {
        Expect(target == coord, "the reopening control reaches the parked section");
        if (!allocation)
          allocation.emplace(0);
        return false;
      });
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      const auto reopening = observation::Snapshot();
      allocation.reset();
      Expect(reopening.refusals == 1 && cache.IsRemeshAfterApplyPending(coord) &&
                 !cache.IsChunkMeshDirty(coord) && cache.GetPublishCount(coord) == 1,
             "refused admission after the gate opens keeps the parked repair");
      if (prefix == SIZE_MAX)
        std::cout << "enter_cpu_repair_reopening refusals=" << reopening.refusals << '\n';
    }
    cache.SetDeferMeshUntilLitFn({});
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    Expect(cache.IsChunkMeshDirty(coord) && !cache.IsRemeshAfterApplyPending(coord),
           "opening the light gate transfers repair ownership without new ingress");
    cache.SetEnterLitQuiesce(false);
    cache.SetMeshWorkAdmission({});
    schedule();
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.GetPublishCount(coord) == 2 && mesher.builds == 3 &&
               !cache.HasDrawableGreedyMesh(coord) && !cache.HasPendingDirty() &&
               cache.IsPublishedMeshCurrentForInputs(coord, world),
           "normal scheduling publishes one current empty replacement");
  }
  if (prefix == SIZE_MAX)
    std::cout << "enter_cpu_repair follow_up=" << with_follow_up
              << " prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

static size_t TestPublishedMeshRepairRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, size_t prefix, bool original = false)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0);
  world.SetBlock({8, 8, 8}, kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  GatedPhysicalMesher mesher;
  mesher.Release();
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  cache.MarkDirtyPriority(coord);
  const auto old_revision = cache.GetChunkMeshRevision(coord);
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  auto &demand = cache.GetRenderDemandStore();
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  demand.NoteDemand(coord, old_revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    epoch, chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, old_revision) &&
             cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "follow-up fixture starts with a completed actual mesh");
  cache.RequestRemeshAfterApply(coord);
  std::optional<observation::Scope> allocation;
  int notifications = 0;
  cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 target)
  {
    Expect(target == coord && cache.GetPublishCount(coord) == 1,
           "allocation control starts after the completed mesh is installed");
    ++notifications;
    allocation.emplace(prefix);
  });
  bool threw = false;
  try
  {
    cache.DrainAsyncMeshResults(world, registry, 8);
  }
  catch (const std::bad_alloc &)
  {
    threw = true;
  }
  const auto counts = observation::Snapshot();
  allocation.reset();
  cache.SetOnLitDrawableCommittedFn({});
  Expect(notifications == 1 && cache.GetPublishCount(coord) == 1 && mesher.builds == 1,
         "the follow-up does not change the installed predecessor");
  if (original)
  {
    Expect(threw && counts.refusals == 1 && !cache.IsRemeshAfterApplyPending(coord) &&
               !cache.IsChunkMeshDirty(coord),
           "original repair drops its request before admitting the replacement");
    std::cout << "mesh_repair_original threw=1 remesh_after_apply=0 dirty=0\n";
    return counts.attempts;
  }
  Expect(!threw && (counts.refusals > 0) == (prefix != SIZE_MAX) &&
             (cache.IsRemeshAfterApplyPending(coord) || cache.IsChunkMeshDirty(coord)),
         "repair remains owned by the publication or the Dirty queue");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(!cache.IsRemeshAfterApplyPending(coord) && cache.IsChunkMeshDirty(coord),
         "normal drain transfers the original follow-up once");
  // A content change gives the retained request real replacement work. The
  // fixture world is detached from edit callbacks, so only that request owns it.
  world.SetBlock({9, 8, 8}, kStone);
  flat.FillAllLoadedChunks(world);
  Expect(!cache.IsPublishedMeshCurrentForInputs(coord, world),
         "the retained request has different geometry to replace");
  const auto next_revision = cache.GetChunkMeshRevision(coord);
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, next_revision)
             .has_value(),
         "follow-up capture is available in the same test band as the first capture");
  int scheduled = 0;
  for (int tick = 0; tick < 4 && !scheduled; ++tick)
    scheduled = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled;
  if (scheduled != 1)
  {
    const auto &defer = cache.GetLastMeshSnapshotDeferStats();
    std::cerr << "mesh repair schedule prefix=" << prefix << " next_revision=" << next_revision
              << " dirty=" << cache.IsChunkMeshDirty(coord) << " scheduled=" << scheduled
              << " skip=" << cache.GetLastMeshDirtyScheduleSkipN()
              << " snapshot_skips=" << cache.GetLastMeshDirtyScheduleSkipSnapshotN()
              << " band=" << defer.MissingCaptureBand << " refresh=" << defer.RefreshCountBudget
              << " current=" << cache.IsPublishedMeshCurrentForInputs(coord, world) << '\n';
  }
  Expect(scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "ordinary scheduler builds the retained follow-up");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(!cache.HasPendingDirty() && cache.GetPublishCount(coord) == 2 &&
             mesher.builds == 2 && cache.IsPublishedMeshCurrentForInputs(coord, world),
         "follow-up produces exactly one current replacement");
  if (prefix == SIZE_MAX)
    std::cout << "mesh_repair_allocation prefixes=" << counts.attempts
              << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

static void RefuseMeshNoticeAllocation(size_t &refusals)
{
  const observation::Scope scope(0);
  try
  {
    ::operator delete(::operator new(67));
  }
  catch (const std::bad_alloc &)
  {
    refusals += observation::Snapshot().refusals;
    throw;
  }
}

static void TestReturnedMeshAdmissionRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    MeshPublicationProbe publication = MeshPublicationProbe::None,
    bool boundary = false)
{
  using namespace cutum;
  for (const bool evict : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 first(-3, 0, 2), second(2, 0, 2);
    for (const auto coord : {first, second})
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    bool refuse = true;
    int refusal_visits = 0;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (refuse && geometry.coord == first)
          {
            ++refusal_visits;
            const std::lock_guard lock(observation::StateMutex);
            observation::State.fail_after = observation::State.attempts;
            return {};
          }
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        });
    for (const auto coord : {first, second})
    {
      cache.SetMeshRebuildFocus(coord, 4, 1);
      cache.MarkDirtyPriority(coord);
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "returned mesh fixture computes exact light");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          coord, *field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "returned mesh fixture installs the light certificate");
      const auto *chunk = world.GetChunkManager().GetChunk(coord);
      const auto revision = cache.GetChunkMeshRevision(coord);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      auto &demand = cache.GetRenderDemandStore();
      demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 0.0,
                        epoch, chunk->GetIncarnation());
      demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                         chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision);
      Expect(snapshot && ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
                 cache, std::move(*snapshot), registry) &&
                 cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "returned mesh fixture completes both real worker jobs in order");
    }
    if (publication != MeshPublicationProbe::None)
    {
      refuse = false;
      bool refuse_coverage = true;
      size_t attempts = 0;
      size_t refusals = 0;
      int first_coverage = 0;
      int second_coverage = 0;
      int first_lit = 0;
      int second_lit = 0;
      int first_boundary = 0;
      int second_boundary = 0;
      const auto attempt = [&]()
      {
        ++attempts;
        if (refuse_coverage)
          RefuseMeshNoticeAllocation(refusals);
      };
      if (boundary)
        cache.SetOnBoundaryOverlayPublishedFn([&](glm::ivec3 coord, uint8_t mask)
        {
          Expect(mask == 0 && cache.GetPublishCount(coord) == 1,
                 "boundary callback sees the published section and its original mask");
          if (coord == first)
          {
            attempt();
            ++first_boundary;
          }
          else
          {
            Expect(coord == second, "boundary notification has a fixture coordinate");
            ++second_boundary;
          }
        });
      cache.SetOnFirstDrawableCoverageFn([&](glm::ivec3 coord)
      {
        Expect(cache.GetPublishCount(coord) == 1 &&
                   cache.GetGreedyVertexCount(coord) == 24,
               "coverage notification sees the installed mesh");
        if (coord == first)
        {
          if (!boundary)
            attempt();
          else
            Expect(first_boundary == 1, "coverage follows the delivered boundary");
          ++first_coverage;
        }
        else
        {
          Expect(coord == second, "coverage notification has a fixture coordinate");
          Expect(!boundary || second_boundary == 1, "peer coverage follows its boundary");
          ++second_coverage;
        }
      });
      cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 coord)
      {
        if (coord == first)
          ++first_lit;
        else
          ++second_lit;
      });
      bool threw = false;
      try
      {
        for (int tick = 0; tick < 4; ++tick)
          cache.DrainAsyncMeshResults(world, registry, 8);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      if (publication == MeshPublicationProbe::Baseline)
      {
        Expect(threw && attempts == 1 && refusals == 1 &&
                   cache.GetPublishCount(first) == 1 && cache.GetPublishCount(second) == 0,
               "original callback refusal unwinds the completed CPU batch");
        refuse_coverage = false;
        cache.DrainAsyncMeshResults(world, registry, 8);
        Expect(first_coverage == 0 && first_lit == 0 && cache.GetPublishCount(second) == 0,
               "original drain cannot recover either delivery");
        std::cout << (boundary ? "mesh_boundary_original" : "mesh_publication_original")
                  << " cpu_throw=1 installed=1 following_lost=1\n";
        return;
      }
      const auto held = cache.InspectPublicationStorage({});
      Expect(!threw && attempts == 4 && refusals == attempts &&
                 held.pending_publication_notices == 1 && held.embedded_notice_bytes > 0 &&
                 cache.GetPublishCount(first) == 1 && cache.GetPublishCount(second) == 1 &&
                 first_coverage == 0 && first_lit == 0 && second_coverage == 1 && second_lit == 1 &&
                 (!boundary || (first_boundary == 0 && second_boundary == 1)) &&
                 mesher.builds == 2 && cache.HasPendingAsyncMeshWork(),
             "the refused notice yields to the next completed mesh without rebuilding either");
      const bool evict_notice = publication == MeshPublicationProbe::Eviction;
      if (evict_notice)
      {
        cache.RemoveChunk(first);
        const auto remaining = cache.InspectPublicationStorage({});
        Expect(remaining.pending_publication_notices == 0 &&
                   remaining.embedded_notice_bytes * 2 == held.embedded_notice_bytes,
               "eviction detaches the node and returns its resident backing");
      }
      refuse_coverage = false;
      for (int tick = 0; tick < 3; ++tick)
        cache.DrainAsyncMeshResults(world, registry, 8);
      Expect(!cache.HasPendingAsyncMeshWork() && mesher.builds == 2 &&
                 cache.GetPublishCount(first) == (evict_notice ? 0u : 1u) &&
                 cache.GetPublishCount(second) == 1 &&
                 first_coverage == (evict_notice ? 0 : 1) &&
                 (!boundary || (first_boundary == first_coverage && second_boundary == 1)) &&
                 first_lit == first_coverage && second_coverage == 1 && second_lit == 1,
             "recovery delivers the ordered notices once and eviction retires them");
      std::cout << (boundary ? "mesh_cpu_boundary" : "mesh_cpu_publication")
                << " evict=" << evict_notice << " refusals=" << refusals
                << " publications=" << cache.GetPublishCount(first) + cache.GetPublishCount(second)
                << " coverage=" << first_coverage + second_coverage
                << " resident_notice_bytes=" << held.embedded_notice_bytes << '\n';
      return;
    }
    const auto original = cache.GetChunkMeshRevision(first);
    const auto credits = UPipelineAdmission::Get().ResultPendingBytes();
    bool threw = false;
    int delivery_attempts = 0;
    size_t refusals = 0;
    {
      const observation::Scope observe;
      try
      {
        for (; delivery_attempts < 4; ++delivery_attempts)
          cache.DrainAsyncMeshResults(world, registry, 8);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      refusals = observation::Snapshot().refusals;
    }
    Expect(!threw, "returned mesh apply must retain its result through persistent allocation refusal");
    Expect(refusal_visits > 0 && delivery_attempts == 4 && refusals >= 4 &&
               cache.HasPendingAsyncMeshWork() &&
               cache.GetGeometryAwaitingLightCount() == 0 &&
               cache.HasInflightMeshBuild(first) && cache.HasInflightMeshBuild(second) &&
               cache.GetPublishCount(first) == 0 && cache.GetPublishCount(second) == 0 &&
               UPipelineAdmission::Get().ResultPendingBytes() == credits && mesher.builds == 2,
           "refused head and following completion retain their original result credits");
    if (evict)
    {
      cache.RemoveChunk(first);
      world.GetChunkManager().RemoveChunk(first);
      Expect(!cache.HasInflightMeshBuild(first) && UPipelineAdmission::Get().ResultPendingBytes() < credits,
             "eviction retires the held head and refunds its result credit immediately");
    }
    refuse = false;
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.GetPublishCount(first) == (evict ? 0u : 1u) &&
               cache.GetPublishCount(second) == 1 &&
               (evict || cache.GetChunkMeshRevision(first) == original) && mesher.builds == 2 &&
               !cache.HasInflightMeshBuild(first) && !cache.HasInflightMeshBuild(second) &&
               !cache.HasPendingAsyncMeshWork(),
           "recovery publishes the original current completions without rebuilding");
    std::cout << "returned_mesh_refusal evict=" << evict << " attempts=" << delivery_attempts
              << " refusals=" << refusals << " builds=" << mesher.builds << '\n';
  }
}

enum class CpuMeshHandoff { Settings, CancelAll, CancelOutside, ApplySettings, ApplyCancel, LeaseBeforeDelivery };

static size_t TestCpuMeshLifecycleHandoff(cutum::UBlockRegistry &registry,
                                         const cutum::UBlockDefinitionStorage *definitions,
                                         CpuMeshHandoff mode, size_t cutoff,
                                         bool baseline = false, bool evict_after_refusal = false)
{
  using namespace cutum;
  const glm::ivec3 first(0), second(2, 0, 0), pending_capture(4, 0, 0), ready_capture(6, 0, 0);
  const bool worker_owns_results = mode == CpuMeshHandoff::LeaseBeforeDelivery;
  const bool keep_first = mode == CpuMeshHandoff::CancelOutside || worker_owns_results;
  const bool applying = mode == CpuMeshHandoff::ApplySettings || mode == CpuMeshHandoff::ApplyCancel;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (const auto coord : {first, second, pending_capture, ready_capture})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(first, 8, 1);
  bool invoke_during_apply = applying;
  const auto request = [&]()
  {
    if (mode == CpuMeshHandoff::Settings || mode == CpuMeshHandoff::ApplySettings)
    {
      settings.AsyncMeshing = false;
      cache.SetRenderSettings(settings);
    }
    else if (keep_first)
      cache.CancelAsyncInFlightKeepDirty(first, 0);
    else
      cache.CancelAsyncInFlightKeepDirty();
  };
  cache.SetPrepareRenderLightFn(
      [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
          const SectionRenderLightSnapshot &light) -> std::shared_ptr<SectionRenderLightBinding>
      {
        auto binding = std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        if (std::exchange(invoke_during_apply, false))
          request();
        return binding;
      });
  for (const auto coord : {first, second})
  {
    cache.MarkDirtyPriority(coord);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1, "handoff fixture computes a complete field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(coord, *field.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "handoff fixture installs the field certificate");
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    const auto revision = cache.GetChunkMeshRevision(coord);
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 0, epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision);
    Expect(snapshot && ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
               cache, std::move(*snapshot), registry) &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "real worker produces each CPU result");
  }
  for (const auto coord : {pending_capture, ready_capture})
  {
    const auto revision = cache.GetChunkMeshRevision(coord);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision).has_value(),
           "capture receipt fixture retains an actual immutable snapshot");
    ChunkMeshCaptureAdmissionTestAccess::RecordCaptureReceipt(cache, coord, revision, coord == ready_capture);
  }
  if (!applying && !worker_owns_results)
    ChunkMeshCaptureAdmissionTestAccess::ParkCompletedCpuBatch(cache);
  if (applying)
    cache.DrainAsyncMeshResults(world, registry, 2);
  if (baseline && applying)
  {
    Expect(cache.GetPublishCount(first) == 1 && cache.GetPublishCount(second) == 1,
           "original in-flight batch publishes both old results across the settings change");
    std::cout << "cpu_handoff_original callback_old_publications=2\n";
    return 0;
  }
  const auto retained_results = [&]()
  {
    return worker_owns_results
        ? ChunkMeshCaptureAdmissionTestAccess::TransitionWorkerResults(cache)
        : ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache);
  };
  const auto credits = UPipelineAdmission::Get().ResultPendingBytes();
  Expect(credits > 0 && cache.GetPublishCount(first) == 0 && cache.GetPublishCount(second) == 0 &&
             retained_results() == 2,
         "two exact CPU results are retained at the settings or cancellation boundary");
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope allocation(cutoff);
    try
    {
      if (!applying)
        request();
      cache.DrainAsyncMeshResults(world, registry, 0);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (baseline)
  {
    Expect(threw && counts.refusals > 0 && cache.GetRenderSettings().AsyncMeshing &&
               ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 2,
           "original settings throws before transferring the held result");
    std::cout << "cpu_handoff_original settings_throws=1\n";
    return 0;
  }
  Expect(!threw, "configuration and cancellation defer an allocation refusal");
  if (cutoff != SIZE_MAX)
  {
    Expect(counts.refusals > 0 && cache.GetDirtyCount() == 0 &&
               retained_results() == 2 &&
               cache.HasPendingCaptureWork(pending_capture) && cache.HasPendingCaptureWork(ready_capture) &&
               UPipelineAdmission::Get().ResultPendingBytes() == credits,
           "each refusal preserves both CPU results, both capture receipts and their repair ownership");
    if (evict_after_refusal)
    {
      cache.RemoveChunk(second);
      cache.RemoveColumn(ready_capture, 0, 0);
      world.GetChunkManager().RemoveChunk(second);
      world.GetChunkManager().RemoveChunk(ready_capture);
      Expect(!cache.HasPendingCaptureWork(ready_capture) && retained_results() == 1,
             "eviction removes the old ready receipt and CPU result during a refused handoff");
    }
    cache.DrainAsyncMeshResults(world, registry, 0);
  }
  const auto expected_repairs = evict_after_refusal ? 2u : (keep_first ? 3u : 4u);
  Expect(cache.GetDirtyCount() == expected_repairs &&
             cache.IsChunkMeshDirty(second) == !evict_after_refusal &&
             cache.IsChunkMeshDirty(pending_capture) &&
             cache.IsChunkMeshDirty(ready_capture) == !evict_after_refusal &&
             !cache.HasPendingCaptureWork(pending_capture) && !cache.HasPendingCaptureWork(ready_capture) &&
             retained_results() == (keep_first ? 1u : 0u),
         "one repair per retired owner is admitted and the leased CPU result remains intact");
  if (keep_first)
  {
    Expect(!cache.IsChunkMeshDirty(first) && cache.HasInflightMeshBuild(first),
           "lease preserves the original first result");
    cache.DrainAsyncMeshResults(world, registry, 1);
    Expect(cache.GetPublishCount(first) == 1, "retained leased result publishes through the normal path");
  }
  Expect(UPipelineAdmission::Get().ResultPendingBytes() == 0, "retirement returns all result credits");
  if (cutoff == SIZE_MAX)
    std::cout << "cpu_handoff mode=" << static_cast<int>(mode)
              << " attempts=" << counts.attempts << " requested_peak=" << counts.peak << '\n';
  if (evict_after_refusal)
    std::cout << "cpu_handoff_eviction retired_cpu=1 retired_ready=1 queued_survivors=2\n";
  return counts.attempts;
}

static void TestSynchronousMeshDeliveryRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (const int mode : {0, 1, 2, 3})
  {
    const bool evict_before_publish = mode == 2;
    const bool evict_notice = mode == 3;
    const bool evict = evict_before_publish || evict_notice;
    bool refuse_notice = mode == 1 || evict_notice;
    size_t notice_refusals = 0;
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(2, 0, -3);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1,
           "synchronous mesh fixture computes exact light");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        coord, *field.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "synchronous mesh fixture installs the light certificate");

    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    bool refuse = true;
    int binding_attempts = 0;
    std::optional<observation::Scope> observe;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (refuse)
          {
            ++binding_attempts;
            if (!observe)
              observe.emplace(0);
            return {};
          }
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        });
    cache.SetMeshRebuildFocus(coord, 4, 1);
    int lit_notifications = 0;
    bool callback_owner_retired = true;
    cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 target)
    {
      callback_owner_retired &= target == coord &&
          !cache.HasInflightMeshBuild(coord) && !cache.IsChunkMeshDirty(coord) &&
          cache.GetPublishCount(coord) == 1 &&
          bool(cache.GetPublishedRenderLightBinding(coord)) &&
          cache.IsPublishedMeshCurrentForInputs(coord, world);
      if (refuse_notice)
        RefuseMeshNoticeAllocation(notice_refusals);
      ++lit_notifications;
    });
    bool threw = false;
    int delivery_attempts = 0;
    size_t refusals = 0;
    const GreedyMeshVertex *first_vertices = nullptr;
    bool same_payload = true;
    try
    {
      cache.RebuildChunkImmediate(world, registry, coord);
      first_vertices = ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
      for (++delivery_attempts; delivery_attempts < 4; ++delivery_attempts)
      {
        if (delivery_attempts == 2)
          cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
        else
          cache.DrainAsyncMeshResults(world, registry, 1);
        same_payload &= first_vertices == ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
      }
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    if (observe)
      refusals = observation::Snapshot().refusals;
    observe.reset();
    Expect(!threw, "synchronous mesh delivery must survive persistent allocation refusal");
    const auto revision = cache.GetChunkMeshRevision(coord);
    const auto storage = cache.InspectPublicationStorage({});
    Expect(binding_attempts > 0 && delivery_attempts == 4 && refusals >= 4 &&
               first_vertices && same_payload &&
               storage.synchronous_delivery && storage.synchronous_delivery_cpu.requested > 0 &&
               mesher.builds == 1 && cache.HasPendingAsyncMeshWork() &&
               cache.HasInflightMeshBuild(coord) && cache.GetPublishCount(coord) == 0,
           "synchronous mesh delivery keeps its original result for each retry");
    if (evict_before_publish)
    {
      cache.RemoveChunk(coord);
      world.GetChunkManager().RemoveChunk(coord);
      Expect(!cache.HasPendingAsyncMeshWork() && !cache.HasInflightMeshBuild(coord),
             "eviction retires the held synchronous mesh");
    }
    refuse = false;
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    if (refuse_notice)
    {
      for (int retry = 0; retry < 4; ++retry)
      {
        const auto held = cache.InspectPublicationStorage({});
        Expect(held.pending_publication_notices == 1 && !held.synchronous_delivery &&
                   held.synchronous_delivery_cpu.requested == 0 &&
                   !cache.HasInflightMeshBuild(coord) && callback_owner_retired &&
                   cache.GetPublishCount(coord) == 1 && mesher.builds == 1,
               "a refused synchronous notification belongs to the installed mesh after result retirement");
        cache.RebuildDirtyChunksWithStats(world, registry, 1, 0);
      }
      Expect(notice_refusals >= 5 && lit_notifications == 0,
             "persistent notification refusal preserves one pending completion event");
      if (evict_notice)
      {
        cache.RemoveChunk(coord);
        world.GetChunkManager().RemoveChunk(coord);
      }
      refuse_notice = false;
      cache.RebuildDirtyChunksWithStats(world, registry, 1, 0);
    }
    const auto retired = cache.InspectPublicationStorage({});
    Expect(cache.GetPublishCount(coord) == (evict ? 0u : 1u) &&
               tick.Completed == (evict_before_publish ? 0 : 1) &&
               (evict || (cache.GetChunkMeshRevision(coord) == revision &&
                          cache.GetGreedyVertexCount(coord) == 24 &&
                          ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord) == first_vertices)) &&
               mesher.builds == 1 && !cache.HasPendingAsyncMeshWork() &&
               !retired.synchronous_delivery && retired.synchronous_delivery_cpu.requested == 0 &&
               !cache.HasInflightMeshBuild(coord),
           "recovery publishes the original synchronous geometry without rebuilding");
    std::cout << "sync_mesh_delivery_callback mode=" << mode << " evict=" << evict
              << " notifications=" << lit_notifications
              << " notification_refusals=" << notice_refusals
              << " owner_retired=" << callback_owner_retired << '\n';
    Expect(lit_notifications == (evict ? 0 : 1) && callback_owner_retired,
           "synchronous publication callback observes the retired delivery owner and current draw");
    std::cout << "sync_mesh_delivery_refusal evict=" << evict
              << " attempts=" << delivery_attempts << " refusals=" << refusals
              << " builds=" << mesher.builds
              << " retained_cpu=" << storage.synchronous_delivery_cpu.requested << '\n';
  }
}

static void TestSynchronousDirtyMeshProgress(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 blocked(0, 0, 0), missing_face(1, 0, 0);
  const glm::ivec3 first_mesh(0, 0, 4), remesh(4, 0, 0);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([&](glm::ivec3 coord) {
    return coord != missing_face;
  });
  for (const auto coord : {blocked, first_mesh, remesh})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);

  const auto install_light = [&](glm::ivec3 coord) {
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1 &&
               field.chunks.front().padded_light,
           "synchronous progress fixture computes a complete physical field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        coord, *field.chunks.front().padded_light, true, true);
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    Expect(world.RecordLightCalculation(field, catalog) == 1 &&
               world.HasCompleteLightSamplingCalculation(coord, catalog),
           "synchronous progress fixture installs the matching field certificate");
  };
  install_light(first_mesh);
  install_light(remesh);

  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetPrepareRenderLightFn(
      [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
         const SectionRenderLightSnapshot &light) {
        return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
      });
  MeshScheduleBudget immediate;
  {
    MeshScheduleBudget::Scope observe(immediate);
    cache.RebuildChunkImmediate(world, registry, remesh);
  }
  Expect(immediate.visits[size_t(MeshScheduleBudget::Pass::Immediate)] == 1,
         "immediate rebuild reserves one direct callback sequence");
  Expect(cache.GetPublishCount(remesh) == 1 && mesher.BuildsFor(remesh) == 1,
         "synchronous progress fixture starts with a real drawable predecessor");
  world.SetBlock(remesh * CHUNK_SIZE + glm::ivec3(8), kStone);
  install_light(remesh);
  cache.MarkDirty(remesh);
  cache.MarkDirtyPriority(first_mesh);
  cache.MarkDirtyPriority(blocked);

  int32_t index = -1, size = 0;
  Expect(cache.GetDirtyQueueTrace(blocked, index, size) == 1 && index == 0 && size == 2 &&
             cache.GetDirtyQueueTrace(first_mesh, index, size) == 1 && index == 1 &&
             cache.GetDirtyQueueTrace(remesh, index, size) == 3 && index == 0 &&
             !world.GetChunkManager().GetChunk(missing_face) &&
             !world.IsKnownAbsentAirChunk(missing_face),
         "synchronous progress fixture places unknown geometry before both eligible lanes");

  for (int tick = 0; tick < 4; ++tick)
  {
    const auto builds_before = mesher.builds.load();
    MeshScheduleBudget phase;
    {
      MeshScheduleBudget::Scope observe(phase);
      cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    }
    if (!tick)
      Expect(ChunkMeshCaptureAdmissionTestAccess::HasStaleSyncView(cache),
             "one blocked sync visit did not build the first mesh vector");
    Expect(phase.valid && phase.visits[size_t(MeshScheduleBudget::Pass::Sync)] == 1 &&
               phase.visits[size_t(MeshScheduleBudget::Pass::Deferred)] == 1 &&
               phase.Upper()->rebuild == 1 && !phase.resident_scan,
           "one visit across both lanes including retained work");
    Expect(mesher.builds.load() - builds_before <= 1 &&
               cache.IsChunkMeshDirty(blocked) && cache.GetPublishCount(blocked) == 0 &&
               mesher.BuildsFor(blocked) == 0,
           "unknown head keeps its request without using an eligible build or publication");
  }
  std::cout << "sync_mesh_dirty_progress first_mesh=" << cache.GetPublishCount(first_mesh)
            << " remesh=" << cache.GetPublishCount(remesh)
            << " blocked=" << cache.GetPublishCount(blocked) << '\n';
  Expect(cache.GetPublishCount(first_mesh) == 1 && mesher.BuildsFor(first_mesh) == 1 &&
             cache.IsPublishedMeshCurrentForInputs(first_mesh, world) &&
             cache.GetPublishCount(remesh) == 2 && mesher.BuildsFor(remesh) == 2 &&
             cache.IsPublishedMeshCurrentForInputs(remesh, world),
         "bounded synchronous service reaches ready first mesh and remesh behind an unknown head");

  world.SetBlock(missing_face * CHUNK_SIZE + glm::ivec3(4), kStone);
  install_light(blocked);
  cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
  Expect(cache.GetPublishCount(blocked) == 1 && mesher.BuildsFor(blocked) == 1 &&
             cache.IsPublishedMeshCurrentForInputs(blocked, world) &&
             !cache.IsChunkMeshDirty(blocked),
         "installing the missing neighbor resumes the original synchronous request once");
}

static void TestSynchronousMeshBuildRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    std::optional<size_t> only_prefix = std::nullopt)
{
  using namespace cutum;
  const auto exercise = [&](bool prior, bool scheduled, bool evict, size_t prefix,
                            bool measure = true) {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(2, 0, -3);
    const auto install_light = [&]() {
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "synchronous build fixture computes exact light");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          coord, *field.chunks.front().padded_light, true, true);
      Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "synchronous build fixture installs the current light certificate");
    };
    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
           const SectionRenderLightSnapshot &light) {
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        });
    cache.SetMeshRebuildFocus(coord, 4, 1);
    // Set the physical capture policy before measuring the build itself.
    cache.DrainAsyncMeshResults(world, registry, 0);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    if (prior)
    {
      install_light();
      cache.RebuildChunkImmediate(world, registry, coord);
      Expect(cache.GetPublishCount(coord) == 1 && cache.GetGreedyVertexCount(coord) == 24,
             "synchronous build fixture publishes the original cube");
    }
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    install_light();
    cache.MarkDirtyPriority(coord);
    Expect(cache.IsChunkMeshDirty(coord), "fixture has admitted the exact rebuild");
    cache.RebuildDirtyChunksWithStats(world, registry, 0, 0);
    const auto *original = ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
    const auto publish_before = cache.GetPublishCount(coord);
    const auto dirty_age = cache.GetDirtyQueueAgeFrames(coord);
    const auto attempt = [&]() {
      if (scheduled)
        cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
      else
        cache.RebuildChunkImmediate(world, registry, coord);
    };
    bool threw = false;
    int calls = 1;
    observation::Counts requests;
    try
    {
      std::optional<observation::Scope> allocation;
      if (measure)
        allocation.emplace(prefix);
      attempt();
      for (; evict && calls < 4 && cache.IsChunkMeshDirty(coord); ++calls)
        attempt();
      requests = observation::Snapshot();
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
      requests = observation::Snapshot();
      std::cerr << "sync_mesh_build_refusal prior=" << prior << " scheduled=" << scheduled
                << " evict=" << evict << " prefix=" << prefix << " call=" << calls
                << " attempts=" << requests.attempts << " refusals=" << requests.refusals
                << '\n';
    }
    Expect(!threw, "admitted synchronous mesh build must survive allocation refusal");
    const bool finished_geometry = cache.InspectPublicationStorage({}).synchronous_delivery;
    if (prefix == SIZE_MAX)
    {
      Expect(cache.GetPublishCount(coord) == publish_before + 1 &&
                 cache.GetGreedyVertexCount(coord) == 48 && !cache.IsChunkMeshDirty(coord),
             "synchronous build publishes the exact edited geometry");
      return requests;
    }
    Expect(requests.refusals > 0, "the selected production allocation was refused");
    if (finished_geometry)
    {
      // The completed-slot retry has its own focused control.
      requests.attempts = 0;
      return requests;
    }
    const auto expected_age = dirty_age + (scheduled ? (evict ? 4 : 1) : 0);
    Expect(cache.IsChunkMeshDirty(coord) && cache.GetDirtyCount() == 1 &&
               cache.GetDirtyQueueAgeFrames(coord) == expected_age &&
               cache.GetPublishCount(coord) == publish_before &&
               ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord) == original &&
               !cache.HasInflightMeshBuild(coord),
           "pre-completion refusal retains the exact Dirty owner and prior publication");
    if (evict)
    {
      Expect(requests.refusals >= 4, "four attempts keep the same queued rebuild");
      cache.RemoveChunk(coord);
      world.GetChunkManager().RemoveChunk(coord);
    }
    const auto recovery = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    Expect(!cache.IsChunkMeshDirty(coord) && !cache.HasPendingAsyncMeshWork() &&
               recovery.Completed == (evict ? 0 : 1) &&
               (evict ? cache.GetGreedyVertexCount(coord) == 0
                      : cache.GetPublishCount(coord) == publish_before + 1 &&
                            cache.GetGreedyVertexCount(coord) == 48),
           "the scheduler retires eviction or publishes the exact edited geometry once");
    return requests;
  };
  if (only_prefix)
  {
    exercise(false, false, false, *only_prefix);
    return;
  }
  exercise(false, false, false, SIZE_MAX, false);
  for (const auto [prior, scheduled] : {std::pair{false, false}, std::pair{true, false},
                                       std::pair{true, true}})
  {
    const auto ordinary = exercise(prior, scheduled, false, SIZE_MAX);
    size_t tested_prefixes = 0;
    for (; tested_prefixes < ordinary.attempts; ++tested_prefixes)
      if (exercise(prior, scheduled, false, tested_prefixes).attempts == 0)
        break;
    Expect(tested_prefixes > 0 && tested_prefixes < ordinary.attempts,
           "control crosses from incomplete build to completed delivery");
    exercise(prior, scheduled, true, tested_prefixes / 2);
    std::cout << "sync_mesh_build_refusal prior=" << prior << " scheduled=" << scheduled
              << " prefixes=" << tested_prefixes << " peak=" << ordinary.peak
              << " ordinary_requests=" << ordinary.attempts << '\n';
  }
}

static void TestColdSynchronousMeshAdmissionRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const std::array<glm::ivec3, 4> coords{{{2, 0, -3}, {6, 0, -3}, {10, 0, -3}, {14, 0, -3}}};
  for (const auto coord : coords)
  {
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto light = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(light.inputs_complete && light.chunks.size() == 1,
           "cold admission fixture computes light for the resident section");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(coord, *light.chunks.front().padded_light, true, true);
    Expect(world.RecordLightCalculation(light, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "cold admission fixture installs the light certificate");
  }

  CountingPhysicalMesher mesher;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  const auto configure = [&](UChunkMeshCache &target, UBlockWorld &terrain) {
    target.SetRenderSettings(settings);
    target.SetMesherBackend(&mesher);
    target.SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
           const SectionRenderLightSnapshot &snapshot) {
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, snapshot);
        });
    target.DrainAsyncMeshResults(terrain, registry, 0);
  };
  UChunkMeshCache cache;
  configure(cache, world);
  Expect(cache.GetDirtyCount() == 0 && !cache.HasPendingDirty(),
         "cold admission starts without a Dirty ticket");
  observation::Counts requests;
  {
    const observation::Scope allocation(0);
    for (const auto coord : coords)
      cache.RebuildChunkImmediate(world, registry, coord);
    cache.RebuildChunkImmediate(world, registry, coords.front());
    for (int retry = 0; retry < 4; ++retry)
      cache.DrainAsyncMeshResults(world, registry, 1);
    requests = observation::Snapshot();
  }
  Expect(requests.refusals >= 8 && requests.live == 0 && requests.peak == 0 &&
             cache.GetDirtyCount() == 0 && mesher.builds == 0,
         "resident fallback accepts four cold sections without heap backing");
  for (const auto coord : coords)
    Expect(cache.IsChunkMeshDirty(coord) && cache.GetPublishCount(coord) == 0,
           "each exact section remains pending during persistent refusal");

  cache.RemoveColumn(coords[2], 0, 0);
  const auto incarnation = world.GetChunkManager().GetChunk(coords[3])->GetIncarnation();
  world.GetChunkManager().RemoveChunk(coords[3]);
  world.SetBlock(coords[3] * CHUNK_SIZE + glm::ivec3(4), kStone);
  Expect(world.GetChunkManager().GetChunk(coords[3])->GetIncarnation() != incarnation &&
             !cache.IsChunkMeshDirty(coords[2]) && !cache.IsChunkMeshDirty(coords[3]),
         "cache eviction and resident recycling retire the corresponding pending admission");

  const auto first = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
  Expect(first.Completed == 1 && cache.GetPublishCount(coords[0]) == 1 &&
             cache.GetPublishCount(coords[1]) == 0 && cache.HasPendingDirty(),
         "the normal tick transfers and consumes only one admitted section per budget");
  const auto second = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
  Expect(second.Completed == 1 && !cache.HasPendingDirty() && mesher.builds == 2 &&
             cache.GetPublishCount(coords[0]) == 1 && cache.GetGreedyVertexCount(coords[0]) == 24 &&
             cache.GetPublishCount(coords[1]) == 1 && cache.GetGreedyVertexCount(coords[1]) == 24 &&
             cache.GetPublishCount(coords[2]) == 0 && cache.GetPublishCount(coords[3]) == 0,
         "each retained section publishes once and the two retired sections never build");

  // Either lifetime can end first. A borrowed link belongs to the live section
  // and neither the world nor the cache owns the other object.
  {
    UChunkMeshCache temporary;
    configure(temporary, world);
    {
      const observation::Scope allocation(0);
      temporary.RebuildChunkImmediate(world, registry, coords[0]);
    }
    Expect(temporary.HasPendingDirty(), "the temporary cache owns an exact pending link");
  }
  UChunkMeshCache surviving;
  {
    UBlockWorld temporary;
    temporary.SetBlock(coords[0] * CHUNK_SIZE + glm::ivec3(4), kStone);
    configure(surviving, temporary);
    {
      const observation::Scope allocation(0);
      surviving.RebuildChunkImmediate(temporary, registry, coords[0]);
    }
    Expect(surviving.HasPendingDirty(), "the temporary world owns the pending section");
  }
  Expect(!surviving.HasPendingDirty(), "world destruction unlinks its outstanding section");
  std::cout << "cold_sync_admission refused=" << requests.refusals
            << " requested_peak=" << requests.peak << " linked=4 published=" << mesher.builds
            << " retired=2 chunk_inline_bytes=" << sizeof(UChunk) << '\n';
}

static void TestSynchronousBakedAndLegacyRefusal(
    cutum::UBlockRegistry &registry, bool baseline)
{
  using namespace cutum;
  const auto exercise = [&](bool legacy, size_t prefix) {
    UBlockWorld world;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(2, 0, -3);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.RebuildChunkImmediate(world, registry, coord);
    const auto *previous = ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
    Expect(previous && cache.GetGreedyVertexCount(coord) == 24 && cache.GetPublishCount(coord) == 1,
           "baked fixture starts with a drawable prior mesh");
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    if (legacy)
    {
      settings.GreedyMeshing = false;
      cache.SetRenderSettings(settings);
    }
    cache.MarkDirtyPriority(coord);
    bool escaped = false;
    observation::Counts requests;
    {
      const observation::Scope observe(prefix);
      try
      {
        cache.RebuildChunkImmediate(world, registry, coord);
      }
      catch (const std::bad_alloc &)
      {
        escaped = true;
      }
      requests = observation::Snapshot();
    }
    const bool prior_intact =
        ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord) == previous &&
        cache.GetGreedyVertexCount(coord) == 24 && cache.GetPublishCount(coord) == 1;
    if (baseline)
      return std::tuple{requests, escaped, prior_intact};
    Expect(!escaped, "baked and legacy synchronous rebuilds survive allocation refusal");
    if (requests.refusals != 0)
    {
      Expect(prior_intact && cache.IsChunkMeshDirty(coord),
             "a refused baked or legacy commit preserves the prior drawable and exact retry");
      cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    }
    Expect(!cache.IsChunkMeshDirty(coord) &&
               (legacy ? !cache.HasGreedyMesh(coord) &&
                             ChunkMeshCaptureAdmissionTestAccess::LegacyInstanceCount(cache, coord) == 2
                       : cache.GetGreedyVertexCount(coord) == 48 && cache.GetPublishCount(coord) == 2),
           "the normal tick publishes the edited representation after recovery");
    return std::tuple{requests, escaped, prior_intact};
  };
  for (const bool legacy : {false, true})
  {
    const auto [ordinary, escaped, intact] = exercise(legacy, SIZE_MAX);
    Expect(!escaped && ordinary.attempts > 0, "ordinary synchronous build allocates backing");
    bool found_partial = false;
    for (size_t prefix = 0; prefix < ordinary.attempts; ++prefix)
    {
      const auto [requests, refused, old] = exercise(legacy, prefix);
      if (baseline && refused && !old)
      {
        std::cout << "sync_baked_legacy_baseline legacy=" << legacy << " prefix=" << prefix
                  << " refusals=" << requests.refusals << " prior_intact=0\n";
        found_partial = true;
        break;
      }
    }
    if (baseline)
      Expect(found_partial, "control must expose the original partial publication");
    else
      std::cout << "sync_baked_legacy_refusal legacy=" << legacy
                << " prefixes=" << ordinary.attempts << " requested_peak=" << ordinary.peak << '\n';
  }
}

static void TestColdBakedAndLegacyAdmissionRefusal(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  for (const bool legacy : {false, true})
  {
    UBlockWorld world;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    const glm::ivec3 coord(2, 0, -3);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    settings.GreedyMeshing = !legacy;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    observation::Counts requests;
    {
      const observation::Scope allocation(0);
      cache.RebuildChunkImmediate(world, registry, coord);
      requests = observation::Snapshot();
    }
    Expect(requests.refusals > 0 && requests.peak == 0 && cache.IsChunkMeshDirty(coord) &&
               cache.GetDirtyCount() == 0 && !cache.HasGreedyMesh(coord) &&
               ChunkMeshCaptureAdmissionTestAccess::LegacyInstanceCount(cache, coord) == 0,
           "cold baked and legacy requests retain an exact resident admission without a partial mesh");
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    Expect(tick.Completed == 1 && !cache.HasPendingDirty() &&
               (legacy ? ChunkMeshCaptureAdmissionTestAccess::LegacyInstanceCount(cache, coord) == 1
                       : cache.GetPublishCount(coord) == 1 && cache.GetGreedyVertexCount(coord) == 24),
           "normal scheduling publishes each cold representation once");
    std::cout << "sync_baked_legacy_cold legacy=" << legacy << " refusals=" << requests.refusals
              << " requested_peak=" << requests.peak << '\n';
  }
}

static size_t TestCapturePolicyTransitionRefusal(cutum::UBlockRegistry &registry,
                                                bool toward_physical, size_t cutoff,
                                                bool baseline, bool with_worker = false)
{
  using namespace cutum;
  const auto old_mode = toward_physical ? LightingMode::Flat : LightingMode::Full;
  const auto new_mode = toward_physical ? LightingMode::Full : LightingMode::Flat;
  const glm::ivec3 pending(0), returned(2, 0, 0), dirty(4, 0, 0), worker(6, 0, 0);
  UBlockWorld world;
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(old_mode));
  for (const auto coord : {pending, returned, dirty, worker})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  settings.Lighting = LightingMode::Full;
  cache.SetRenderSettings(settings);
  cache.SetPrepareRenderLightFn(
      [](uint64_t, const SectionGeometryRenderInputs &, const SectionRenderLightSnapshot &)
          -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
  const auto capture = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
      cache, world, pending, cache.GetChunkMeshRevision(pending));
  auto &store = cache.GetCaptureStore();
  Expect(capture && store.Size() == 1, "transition starts with an old-policy capture");
  ChunkMeshCaptureAdmissionTestAccess::SeedCaptureTransition(cache, pending, returned, dirty);
  if (with_worker)
  {
    auto input = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, worker);
    Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
               cache, std::move(input), registry) &&
               ChunkMeshCaptureAdmissionTestAccess::TransitionWorkerResults(cache) == 1,
           "a real old-policy result is pending in the worker completion queue");
  }
  const auto generation = store.CapturePolicyGeneration();
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(new_mode));
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope allocation(cutoff);
    try
    {
      cache.DrainAsyncMeshResults(world, registry, 0);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (baseline)
  {
    Expect(threw && counts.refusals > 0 && store.Size() == 0 &&
               store.CapturePolicyGeneration() != generation &&
               ChunkMeshCaptureAdmissionTestAccess::RetainsCaptureTransition(cache, pending, returned, dirty),
           "baseline confirms policy and immutable capture changed before replacement admission");
    cache.DrainAsyncMeshResults(world, registry, 0);
    Expect(cache.GetDirtyCount() == 1,
           "baseline accepts a repeated request without admitting the stranded transition");
    std::cout << "capture_policy_transition_old_code policy_advanced=1 capture_lost=1 retry_missing=1\n";
    return counts.attempts;
  }
  if (cutoff != SIZE_MAX)
  {
    Expect(!threw && counts.refusals > 0 && store.Size() == 1 &&
               store.CapturePolicyGeneration() == generation &&
               ChunkMeshCaptureAdmissionTestAccess::RetainsCaptureTransition(cache, pending, returned, dirty),
           "allocation refusal preserves the capture generation and exact old owners");
    if (with_worker)
      Expect(ChunkMeshCaptureAdmissionTestAccess::TransitionWorkerResults(cache) == 1 &&
                 ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, worker, cache.GetChunkMeshRevision(worker)),
             "allocation refusal preserves the completed worker result and its active source");
    cache.DrainAsyncMeshResults(world, registry, 0);
  }
  Expect(!threw && store.CapturePolicyGeneration() != generation && store.Size() == 0 &&
             cache.GetPendingCaptureCount() == 0 && cache.GetDirtyCount() == (with_worker ? 4 : 3) &&
             cache.IsChunkMeshDirty(pending) && cache.IsChunkMeshDirty(returned) &&
             cache.IsChunkMeshDirty(dirty),
         "normal drain transfers each old owner to the new policy once");
  if (with_worker)
    Expect(ChunkMeshCaptureAdmissionTestAccess::TransitionWorkerResults(cache) == 0 &&
               cache.IsChunkMeshDirty(worker) && cache.GetPublishCount(worker) == 0,
           "transition retires the old worker result and keeps its replacement");
  cache.DrainAsyncMeshResults(world, registry, 0);
  Expect(cache.GetDirtyCount() == (with_worker ? 4 : 3), "same policy maintains a deduplicated backlog");
  if (cutoff == SIZE_MAX)
    std::cout << "capture_policy_storage toward_physical=" << toward_physical
              << " worker=" << with_worker << " requested_peak=" << counts.peak
              << " live_after=" << counts.live << '\n';
  return counts.attempts;
}

static void TestSynchronousBakedFollowUpRefusal(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  for (const bool evict : {false, true})
  {
    UBlockWorld world;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    const glm::ivec3 coord(2, 0, -3);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.RebuildChunkImmediate(world, registry, coord);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    cache.MarkDirtyPriority(coord);
    int attempts = 0;
    int delivered = 0;
    bool refuse = true;
    std::optional<observation::Scope> allocation;
    cache.SetOnBoundaryOverlayPublishedFn([&](glm::ivec3 target, uint8_t) {
      Expect(target == coord && cache.GetPublishCount(coord) == 2 &&
                 cache.GetGreedyVertexCount(coord) == 48,
             "baked follow-up observes the complete replacement");
      ++attempts;
      if (refuse)
      {
        if (!allocation)
          allocation.emplace(0);
        ::operator delete(::operator new(67));
      }
      ++delivered;
    });
    cache.RebuildChunkImmediate(world, registry, coord);
    const auto *installed = ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
    for (int attempt = 1; attempt < 4; ++attempt)
      cache.DrainAsyncMeshResults(world, registry, 1);
    const auto requests = observation::Snapshot();
    allocation.reset();
    Expect(installed && requests.refusals == 4 && attempts == 4 && delivered == 0 &&
               cache.GetPublishCount(coord) == 2 && !cache.IsChunkMeshDirty(coord) &&
               cache.HasPendingAsyncMeshWork() && mesher.BuildsFor(coord) == 2,
           "persistent follow-up refusal keeps the installed mesh and no rebuild ticket");
    if (evict)
      cache.RemoveChunk(coord);
    refuse = false;
    cache.DrainAsyncMeshResults(world, registry, 1);
    Expect(!cache.HasPendingAsyncMeshWork() && mesher.BuildsFor(coord) == 2 &&
               delivered == (evict ? 0 : 1) &&
               (evict || (cache.GetPublishCount(coord) == 2 &&
                          ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord) == installed)),
           "recovery delivers the original notification once and eviction retires it");
    std::cout << "sync_baked_follow_up evict=" << evict << " refusals=" << requests.refusals
              << " delivered=" << delivered << " builds=" << mesher.BuildsFor(coord) << '\n';
  }
}

static void TestGeometryLightQueueCapacity(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const auto result_credits_before =
      UPipelineAdmission::Get().ResultPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetPrepareRenderLightFn(
      [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
         const SectionRenderLightSnapshot &light)
          -> std::shared_ptr<SectionRenderLightBinding>
      {
        return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
      });
  const auto schedule = [&](glm::ivec3 coord)
  {
    cache.SetMeshRebuildFocus(coord, 4, 1);
    cache.MarkDirtyPriority(coord);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, coord, cache.GetChunkMeshRevision(coord))
               .has_value(),
           "bounded awaiting-field fixture captures actual source");
    Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0)
                       .Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "bounded awaiting-field fixture completes actual mesh job");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
  };
  for (int n = 0; n < 33; ++n)
  {
    const glm::ivec3 coord(n * 3, 0, 0);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    schedule(coord);
    if (cache.GetGeometryAwaitingLightCount() != std::min<size_t>(n + 1, 32))
    {
      std::cerr << "awaiting capacity n=" << n
                << " count=" << cache.GetGeometryAwaitingLightCount()
                << " bytes=" << cache.GetGeometryAwaitingLightBytes()
                << " builds=" << mesher.builds
                << " active=" << cache.HasInflightMeshBuild(coord)
                << " dirty=" << cache.IsChunkMeshDirty(coord) << '\n';
      UJobStageTrace::ForEachNewest(
          16,
          [](const JobStageSpan &span, void *)
          {
            std::cerr << "capacity lifecycle coord=" << span.cx << ','
                      << span.cy << ',' << span.cz << " job=" << span.job_id
                      << " stage=" << UJobStageTrace::StageName(span.stage)
                      << " terminal="
                      << UJobStageTrace::TerminalReasonName(
                             span.terminal_reason)
                      << '\n';
          },
          nullptr);
    }
    Expect(cache.GetGeometryAwaitingLightCount() ==
                   std::min<size_t>(n + 1, 32) &&
               cache.GetGeometryAwaitingLightBytes() <= 32u * 1024u * 1024u,
           "awaiting-field result count and retained payload stay bounded");
    Expect(cache.GetLastMeshSnapshotDeferStats().GeometryLightCapacityRefused == (n == 32),
           "only the refused 33rd mesh requests a streaming handoff");
  }
  const glm::ivec3 last(96, 0, 0);
  Expect(!cache.IsGeometryAwaitingLight(last) && cache.IsChunkMeshDirty(last),
         "full awaiting-field queue preserves the unadmitted geometry retry");
  cache.RemoveChunk({0, 0, 0});
  schedule(last);
  Expect(!cache.GetLastMeshSnapshotDeferStats().GeometryLightCapacityRefused,
         "a successful retry clears the previous capacity refusal");
  Expect(cache.IsGeometryAwaitingLight(last) &&
             cache.GetGeometryAwaitingLightCount() == 32,
         "eviction releases queue capacity for a waiting successor");
  {
    auto &store = cache.GetRenderDemandStore();
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    const auto *target = world.GetChunkManager().GetChunk(last);
    store.NoteDemand(last, cache.GetChunkMeshRevision(last),
                     target->GetLightFieldRevision(), 0, 1.0, epoch,
                     target->GetIncarnation());
    const auto drainRound = [&] {
      for (int i = 0; i < 32; ++i)
        Expect(!ChunkMeshCaptureAdmissionTestAccess::DrainAwaitingLight(cache, world, registry),
               "a light request cannot replace physical calculation proof");
    };
    cache.SetMeshRebuildFocus({0, 0, 0}, 4, 100);
    drainRound();
    Expect(!store.HasLightSampleDemand(last, epoch, 100),
           "out-of-focus retained geometry does not extend its light lease");
    cache.SetMeshRebuildFocus(last, 4, 101);
    drainRound();
    const auto leases = store.GetLightSampleQueueSize();
    Expect(store.HasLightSampleDemand(last, epoch, 109) &&
               !store.HasLightSampleDemand(last, epoch, 110),
           "current retained geometry requests a bounded light retry");
    cache.SetMeshRebuildFocus(last, 4, 102);
    drainRound();
    Expect(store.GetLightSampleQueueSize() == leases &&
               store.HasLightSampleDemand(last, epoch, 110) &&
               cache.GetGeometryAwaitingLightCount() == 32 &&
               !cache.GetPublishCount(last) && mesher.builds == 34,
           "light retry coalesces without duplicating or publishing geometry");
  }
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {last})
                         .Compute(registry);
  auto *chunk = world.GetChunkManager().GetChunk(last);
  Expect(field.inputs_complete && field.chunks.size() == 1,
         "last queued geometry obtains actual physical inputs");
  chunk->ReplaceComputedLightVolume(*field.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(
             field, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "last queued geometry receives current physical proof");
  auto &demand = cache.GetRenderDemandStore();
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  demand.NoteDemand(last, cache.GetChunkMeshRevision(last),
                    chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                    chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(last, epoch, chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(),
                                     chunk->GetBlockIdRevision());
  for (int tick = 0; tick < 8; ++tick)
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
  Expect(cache.GetPublishCount(last) == 1 && mesher.builds == 34 &&
             cache.GetGeometryAwaitingLightCount() == 31,
         "round-robin field admission cannot starve behind unready geometry");
  const auto notified =
      ChunkMeshCaptureAdmissionTestAccess::AwaitingLightBack(cache);
  const auto retained_bytes = cache.GetGeometryAwaitingLightBytes();
  Expect(cache.NotifyGeometryLightReady(notified),
         "an untrusted hint only addresses an existing retained result");
  cache.RebuildDirtyChunksWithStats(world, registry, 4, 0, false, 0);
  Expect(cache.GetPublishCount(notified) == 0 && mesher.builds == 34 &&
             cache.GetGeometryAwaitingLightCount() == 31 &&
             cache.GetGeometryAwaitingLightBytes() == retained_bytes,
         "a completion hint cannot publish without actual current field proof");
  const auto notified_field =
      UChunkRelightSnapshot::CaptureSections(world, spec, {notified})
          .Compute(registry);
  auto *notified_chunk = world.GetChunkManager().GetChunk(notified);
  Expect(notified_field.inputs_complete && notified_field.chunks.size() == 1,
         "completion hint fixture computes actual queued section field");
  notified_chunk->ReplaceComputedLightVolume(
      *notified_field.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(
             notified_field, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "completion hint fixture installs actual current provenance");
  demand.NoteDemand(notified, cache.GetChunkMeshRevision(notified),
                    notified_chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                    notified_chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(notified, epoch,
                                     notified_chunk->GetIncarnation(),
                                     notified_chunk->GetLightFieldRevision(),
                                     notified_chunk->GetBlockIdRevision());
  Expect(cache.NotifyGeometryLightReady(notified) &&
             cache.NotifyGeometryLightReady(notified),
         "field completion coalesces on one existing geometry owner");
  cache.RebuildDirtyChunksWithStats(world, registry, 4, 0, false, 0);
  Expect(cache.GetPublishCount(notified) == 1 && mesher.builds == 34 &&
             cache.GetGeometryAwaitingLightCount() == 30,
         "field completion services retained tail geometry in the next bounded "
         "drain");
  const auto fair =
      ChunkMeshCaptureAdmissionTestAccess::AwaitingLightBack(cache);
  const auto noisy =
      ChunkMeshCaptureAdmissionTestAccess::AwaitingLightFront(cache);
  Expect(fair != noisy, "fairness fixture has distinct actual retained owners");
  const auto fair_field =
      UChunkRelightSnapshot::CaptureSections(world, spec, {fair})
          .Compute(registry);
  auto *fair_chunk = world.GetChunkManager().GetChunk(fair);
  Expect(fair_field.inputs_complete && fair_field.chunks.size() == 1,
         "ordinary retained tail obtains actual physical light");
  fair_chunk->ReplaceComputedLightVolume(*fair_field.chunks[0].padded_light,
                                         true, true);
  Expect(world.RecordLightCalculation(
             fair_field, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "ordinary retained tail installs current light proof");
  demand.NoteDemand(fair, cache.GetChunkMeshRevision(fair),
                    fair_chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                    fair_chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(fair, epoch, fair_chunk->GetIncarnation(),
                                     fair_chunk->GetLightFieldRevision(),
                                     fair_chunk->GetBlockIdRevision());
  for (int tick = 0; tick < 64 && cache.GetPublishCount(fair) == 0; ++tick)
  {
    Expect(cache.NotifyGeometryLightReady(noisy),
           "repeated hint retains its existing owner");
    cache.RebuildDirtyChunksWithStats(world, registry, 1, 0, false, 0);
  }
  Expect(cache.GetPublishCount(fair) == 1 &&
             cache.GetPublishCount(noisy) == 0 && mesher.builds == 34 &&
             cache.GetGeometryAwaitingLightCount() == 29,
         "one-check drains preserve ordinary progress under repeated unready "
         "hints");
  cache.CancelAsyncMeshWork();
  Expect(cache.GetGeometryAwaitingLightCount() == 0 &&
             cache.GetGeometryAwaitingLightBytes() == 0 &&
             UPipelineAdmission::Get().ResultPendingBytes() ==
                 result_credits_before,
         "cancellation releases every retained result and capacity charge");
  Expect(!cache.NotifyGeometryLightReady(notified),
         "field completion cannot create a detached owner after cancellation");
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
static void TestGpuStagingSlotOwnership()
{
  using namespace cutum;
  UGpuMeshSlotAllocator allocator;
  Expect(allocator.Init(2),
         "staging ownership fixture initializes actual GL storage");
  const auto first =
      allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
  Expect(first.IsValid() && allocator.OwnsStagingSlot(first),
         "allocated staging slot receives an exact ownership key");
  Expect(allocator.ReleaseStagingSlot(first),
         "staging key releases its own allocation");
  allocator.FreeSlotByIndex(first.Index());
  Expect(allocator.GetFreeSlotCount() == 2 &&
             !allocator.ReleaseStagingSlot(first),
         "repeated staging release cannot duplicate free-list entries");
  const auto second =
      allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
  Expect(second.Index() == first.Index() &&
             second.Generation() != first.Generation() &&
             !allocator.ReleaseStagingSlot(first) &&
             allocator.OwnsStagingSlot(second),
         "old staging generation cannot free a reused numeric index");
  allocator.BindCommittedSlot({0, 0, 0}, second.Index());
  Expect(!allocator.ReleaseStagingSlot(second) &&
             allocator.HasSlot({0, 0, 0}) &&
             !allocator.CaptureStagingSlotKey(second.Index()).IsValid(),
         "staging cleanup cannot retire a committed live image");
  allocator.Shutdown();
  Expect(!allocator.ReleaseStagingSlot(second) &&
             allocator.GetSlotByIndex(0) == nullptr,
         "shutdown invalidates keys without indexing released storage");
  UGpuMeshSlotAllocator replacement;
  Expect(replacement.Init(2),
         "replacement allocator initializes actual GL storage");
  const auto fresh =
      replacement.CaptureStagingSlotKey(replacement.AllocateStagingSlot(false));
  Expect(fresh.Index() == first.Index() &&
             fresh.Generation() == first.Generation() &&
             !replacement.ReleaseStagingSlot(first) &&
             replacement.OwnsStagingSlot(fresh),
         "allocator replacement cannot alias a retained index and generation");
  replacement.Shutdown();
}

static void TestGpuReadbackOwnership()
{
  using namespace cutum;
  UGpuMeshPipeline pipeline;
  Expect(pipeline.Init(2),
         "readback fixture initializes actual pipeline storage");
  auto first = GpuMeshPipelineReadbackTestAccess::Acquire(pipeline);
  auto stale = first;
  auto old_storage = first;
  Expect(pipeline.OwnsReadbackSlot(first),
         "actual readback reservation owns its key");
  pipeline.ReleaseReadbackSlot(first);
  auto current = GpuMeshPipelineReadbackTestAccess::Acquire(pipeline);
  Expect(current.pboIndex == stale.pboIndex &&
             current.readbackKey.Generation() != stale.readbackKey.Generation(),
         "readback numeric index reuse advances its own generation");
  pipeline.ReleaseReadbackSlot(stale);
  Expect(pipeline.OwnsReadbackSlot(current),
         "old readback release preserves reused PBO");
  Expect(
      pipeline.GetAllocator().Init(2) && pipeline.OwnsReadbackSlot(current),
      "geometry storage reset does not revoke an independent readback owner");
  pipeline.ReleaseReadbackSlot(current);
  GpuMeshPipelineReadbackTestAccess::ResetStorage(pipeline);
  auto fresh = GpuMeshPipelineReadbackTestAccess::Acquire(pipeline);
  Expect(fresh.pboIndex == old_storage.pboIndex &&
             fresh.readbackKey.Generation() ==
                 old_storage.readbackKey.Generation(),
         "actual readback replacement exercises equal numeric index and "
         "generation");
  pipeline.ReleaseReadbackSlot(old_storage);
  Expect(pipeline.OwnsReadbackSlot(fresh),
         "old readback storage cannot release replacement storage");
  pipeline.ReleaseReadbackSlot(fresh);
  std::array<UGpuMeshPipeline::GpuApplyTicket, UGpuMeshPipeline::kReadbackRing>
      tickets;
  for (auto &ticket : tickets)
  {
    ticket = GpuMeshPipelineReadbackTestAccess::Acquire(pipeline);
    Expect(pipeline.OwnsReadbackSlot(ticket),
           "all bounded PBO slots remain reservable");
  }
  Expect(!pipeline.HasFreeReadbackSlot(),
         "actual readback pool observes its hard capacity");
  for (auto &ticket : tickets)
    pipeline.ReleaseReadbackSlot(ticket);
  pipeline.Shutdown();
}

static void TestGpuTicketStorageReplacement(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4, 4, 4}, kStone);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  cache.MarkDirtyPriority({0, 0, 0});
  const auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
      cache, world, {0, 0, 0});
  ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, snapshot, registry);
  auto &ticket = ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
  glFinish();
  auto old_ticket = ticket;
  auto *pipeline = cache.GetGpuMeshPipeline();
  auto &allocator = pipeline->GetAllocator();
  Expect(allocator.Init(2),
         "active compute ticket sees replacement geometry storage");
  const auto replacement =
      allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
  std::vector<uint8_t> sentinel(UGpuMeshSlotAllocator::kBytesPerSlot, 0x5a);
  auto observed = sentinel;
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
  glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sentinel.size(),
                  sentinel.data());
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  uint32_t ignored = 0;
  const auto status =
      ticket.awaitingCounters
          ? pipeline->TryCompleteCountersAndEmit(ticket, registry, 0)
          : pipeline->TryFinishComputePasses(ticket, registry, ignored, nullptr,
                                             nullptr, nullptr, 0);
  Expect(
      status == UGpuMeshPipeline::GpuFinishStatus::Failed,
      "obsolete ticket cannot poll or emit into replacement geometry storage");
  ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
  glFinish();
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, observed.size(),
                     observed.data());
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  Expect(sentinel == observed && allocator.OwnsStagingSlot(replacement) &&
             !cache.HasLiveGpuDraw({0, 0, 0}) &&
             !pipeline->OwnsReadbackSlot(old_ticket),
         "stale compute cleanup preserves replacement bytes and releases its "
         "original PBO");
  std::array<UGpuMeshPipeline::GpuApplyTicket, UGpuMeshPipeline::kReadbackRing>
      tickets;
  for (auto &fresh : tickets)
  {
    fresh = GpuMeshPipelineReadbackTestAccess::Acquire(*pipeline);
    Expect(pipeline->OwnsReadbackSlot(fresh),
           "stale compute cleanup leaves every PBO reusable");
  }
  pipeline->ReleaseReadbackSlot(old_ticket);
  Expect(pipeline->OwnsReadbackSlot(tickets[0]),
         "repeated stale cleanup cannot release fresh readback");
  for (auto &fresh : tickets)
    pipeline->ReleaseReadbackSlot(fresh);
  allocator.ReleaseStagingSlot(replacement);
}

static void TestGpuCapturePolicyTransitions(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  {
    UChunkMeshCache cache;
    cache.SetDeferMeshUntilLitFn([](glm::ivec3) { return true; });
    cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::Baked);
    Expect(cache.ShouldDeferMeshRepairUntilLit({0, 0, 0}),
           "baked repair retains the legacy lighting admission gate");
    cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::PhysicalField);
    Expect(cache.IsDeferMeshUntilLit({0, 0, 0}) &&
               !cache.ShouldDeferMeshRepairUntilLit({0, 0, 0}),
           "physical geometry repair uses publication policy despite raw "
           "column lighting deferral");
  }
  for (const bool kicked : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({4, 4, 4}, kStone);
    const glm::ivec3 root(0);
    DeferredTestMesher backend;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.GpuPackedMeshing = true;
    settings.Lighting = LightingMode::Flat;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&backend);
    cache.SetMeshRebuildFocus(root, 4, 1);
    cache.MarkDirtyPriority(root);
    const auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, snapshot, registry);
    if (kicked)
    {
      ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
      glFinish();
    }
    auto &store = cache.GetCaptureStore();
    store.SetLightInputsPolicy(MeshLightInputs::PhysicalField);
    store.SetLightInputsPolicy(MeshLightInputs::Baked);
    const auto revision = cache.GetChunkMeshRevision(root);
    Expect(bool(store.CaptureAndStore(world, root, revision)),
           "GPU policy fixture captures actual replacement owner");
    ChunkMeshCaptureAdmissionTestAccess::TrackSource(cache, root, revision);
    ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
    Expect(
        cache.GetPendingGpuAppliesCount() == 0 &&
            cache.GetPublishCount(root) == 0 && !cache.HasLiveGpuDraw(root) &&
            ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 2 &&
            ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, root,
                                                              revision) &&
            store.TryGet(world, root, revision),
        "queued or computed GPU policy predecessor releases only its own "
        "resources");
    UFlatLightingPipeline flat;
    flat.FillAllLoadedChunks(world);
    const auto *chunk = world.GetChunkManager().GetChunk(root);
    const auto epoch = store.WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
        0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, root,
        revision).has_value(), "policy successor captures actual current input");
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0);
    Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "policy successor real cache worker finishes without fresh MarkDirty");
    cache.DrainAsyncMeshResults(world, registry, 8);
    for (int n = 0; n < 8 && cache.GetPendingGpuAppliesCount(); ++n)
    {
      cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
      glFinish();
    }
    const bool current = cache.IsPublishedMeshCurrentForInputs(root, world) &&
        cache.GetGpuMeshPipeline()->HasGpuMesh(root) && cache.GetPublishCount(root) == 1 &&
        !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root) &&
        cache.GetPendingGpuAppliesCount() == 0;
    Expect(current, "policy predecessor rejection preserves demanded actual GPU successor");
    std::cout << "gpu_policy_successor kicked=" << kicked << " current=" << current << '\n';
    Expect(glGetError() == GL_NO_ERROR,
           "GPU policy transition has no GL errors");
  }
}

enum class PackedRejectionPath { First, StaleDark, StaleDarkWithDirty, ExpiredLit, LiveLit };

static size_t TestPackedPublicationRejection(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    PackedRejectionPath path, size_t prefix, bool original = false, bool evict = false)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  const bool expired_lit = path == PackedRejectionPath::ExpiredLit;
  const bool live_lit = path == PackedRejectionPath::LiveLit;
  const bool queued_repair = path == PackedRejectionPath::StaleDarkWithDirty;
  const bool stale_dark = path == PackedRejectionPath::StaleDark || queued_repair;
  const bool lit_predecessor = stale_dark || expired_lit || live_lit;
  const glm::ivec3 coord(-2, 0, 1);
  auto &admission = UPipelineAdmission::Get();
  const auto initial_gpu = admission.GpuPendingBytes();
  const auto initial_result = admission.ResultPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  const glm::ivec3 base = coord * CHUNK_SIZE;
  world.SetBlock(base + glm::ivec3(4), kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = lit_predecessor ? LightingMode::Full : LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  Access::InitPacked(cache);
  auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
  const auto free_slots = allocator.GetFreeSlotCount();
  auto &demand = cache.GetRenderDemandStore();
  auto *chunk = world.GetChunkManager().GetChunk(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  const auto incarnation = chunk->GetIncarnation();
  const auto schedule = [&]
  {
    const auto revision = cache.GetChunkMeshRevision(coord);
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                      epoch, incarnation);
    demand.NoteLightCalculationSettled(coord, epoch, incarnation,
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(Access::CaptureForSchedule(cache, world, coord, revision) &&
               cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "packed rejection starts with an actual CPU handoff");
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.GetPendingGpuAppliesCount() == 1 &&
               admission.GpuPendingBytes() > initial_gpu && admission.ResultPendingBytes() > initial_result,
           "the packed candidate owns both byte reservations");
    const auto &ticket = Access::KickOnly(cache, registry);
    if (ticket.awaitingCounters)
      Expect(Access::AdvancePackedToKicked(cache, registry),
             "actual packed geometry reaches the staged slot");
    glFinish();
    return ticket.slotKey;
  };
  cache.MarkDirtyPriority(coord);
  if (lit_predecessor)
  {
    schedule();
    Access::DrainPacked(cache, world, registry);
    Expect(cache.GetPublishCount(coord) == 1 && cache.ChunkHasLitDrawableFace(coord) &&
               cache.HasLiveGpuDraw(coord),
           "dark rejection starts with an actual lit packed predecessor");
    world.SetBlock(base + glm::ivec3(6, 4, 4), kStone);
    chunk->ReplaceLightData({});
    cache.MarkDirty(coord);
  }
  const auto predecessor = cache.GetPublishCount(coord);
  const auto prior_slot = cache.QueryLiveGpuResidencyToken(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto key = schedule();
  const auto held_gpu = admission.GpuPendingBytes();
  const auto held_result = admission.ResultPendingBytes();
  const auto read_quads = [&]
  {
    std::array<uint64_t, 6> quads{};
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                       static_cast<GLintptr>(key.Index()) * allocator.kBytesPerSlot,
                       sizeof(quads), quads.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return quads;
  };
  const auto quads = read_quads();
  Expect(allocator.OwnsStagingSlot(key) &&
             std::any_of(quads.begin(), quads.end(), [](uint64_t q) { return q != 0; }),
         "publication candidate has a live, nonempty driver slot");
  if (stale_dark)
    world.SetBlock(base + glm::ivec3(8, 4, 4), kStone);
  else
    demand.InvalidateLightCalculationSettlement(coord, epoch, incarnation);
  if (queued_repair)
    Access::SeedPublishedLightRepair(cache, coord);
  int debt_attempts = 0;
  int debt_delivered = 0;
  if (expired_lit)
    Access::ExpireLitHold(cache, coord);
  if (expired_lit || live_lit)
  {
    cache.SetOnFaceDebtFn([&](glm::ivec3 target)
    {
      Expect(target == coord, "expiry sends face debt for the rejected section");
      ++debt_attempts;
      ::operator delete(::operator new(67));
      ++debt_delivered;
    });
  }
  std::optional<observation::Scope> allocation;
  int visits = 0;
  cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target)
  {
    if (Access::IsApplyingPackedDelivery(cache))
    {
      Expect(target == coord, "allocation starts in the packed publication gate");
      Expect(!lit_predecessor || Access::ApplyingDarkPackedDelivery(cache, stale_dark),
             "the driver emitted the required current or stale dark candidate");
      if (++visits == 1)
        allocation.emplace(prefix);
    }
    return false;
  });
  bool threw = false;
  try
  {
    Access::DrainPacked(cache, world, registry);
  }
  catch (const std::bad_alloc &)
  {
    threw = true;
  }
  const auto counts = observation::Snapshot();
  allocation.reset();
  cache.SetDeferMeshUntilLitFn({});
  Expect(visits == 1 && cache.GetPublishCount(coord) == predecessor &&
             cache.QueryLiveGpuResidencyToken(coord) == prior_slot,
         "the rejected result preserves the previous publication");
  if (original)
  {
    Expect(threw && counts.refusals && !allocator.OwnsStagingSlot(key) &&
               !cache.IsChunkMeshDirty(coord) &&
               (lit_predecessor || !Access::TracksSource(cache, coord, revision)),
           "original apply retires the slot before acquiring Dirty");
    if (expired_lit)
    {
      Expect(Access::PriorLitAttempts(cache, coord) == 0 && debt_attempts == 1 && debt_delivered == 0,
             "original expiry clears the age and loses face debt when its callback refuses");
      std::cout << "packed_expired_lit_original threw=1 staging=0 dirty=0 age=0 face_debt=0\n";
    }
    else if (live_lit)
    {
      Expect(Access::PriorLitAttempts(cache, coord) == 0 && debt_attempts == 0,
             "original live-lit rejection loses the current hold bookkeeping");
      std::cout << "packed_live_lit_original threw=1 staging=0 dirty=0 age=0 prior_lit=1\n";
    }
    else if (stale_dark)
      std::cout << "packed_stale_dark_original threw=1 staging=0 dirty=0 prior_lit=1\n";
    else
      std::cout << "packed_first_reject_original threw=1 staging=0 active=0 dirty=0\n";
    return counts.attempts;
  }
  const bool refused = prefix != SIZE_MAX;
  Expect(!threw && (counts.refusals != 0) == refused, "controlled rejection attempts are recoverable");
  if (stale_dark || live_lit)
    Expect(cache.GetPriorLitHoldAgeMax() == (refused ? 0 : 1),
           "a refused admission leaves lit hold age unchanged");
  if (live_lit)
    Expect(debt_attempts == 0, "live retention does not emit the expiry notification");
  if (expired_lit)
    Expect(Access::PriorLitAttempts(cache, coord) == (refused ? 1 : 0) &&
               Access::PriorLitAgeMs(cache, coord) == (refused ? kPriorLitConvergeDeadlineMs : 0) &&
               debt_attempts == 1 && debt_delivered == (prefix != 0),
           "expiry retains its age and remembers a successful face-debt delivery");
  if (refused)
    Expect(Access::HasHeldPackedDelivery(cache) && Access::TracksSource(cache, coord, revision) &&
               allocator.OwnsStagingSlot(key) && read_quads() == quads &&
               admission.GpuPendingBytes() == held_gpu && admission.ResultPendingBytes() == held_result,
           "refused retry keeps the exact staging owner and both credits");
  if (evict)
  {
    size_t repeats = 0;
    {
      const observation::Scope refuse_again(0);
      Access::DrainPacked(cache, world, registry);
      repeats = observation::Snapshot().refusals;
    }
    Expect(repeats == 1 && Access::HasHeldPackedDelivery(cache) &&
               Access::TracksSource(cache, coord, revision) && allocator.OwnsStagingSlot(key) &&
               read_quads() == quads && admission.GpuPendingBytes() == held_gpu &&
               admission.ResultPendingBytes() == held_result &&
               (!(stale_dark || live_lit) || cache.GetPriorLitHoldAgeMax() == 0),
           "another driver drain preserves the same candidate during persistent refusal");
    if (expired_lit)
      Expect(Access::PriorLitAttempts(cache, coord) == 1 &&
                 Access::PriorLitAgeMs(cache, coord) == kPriorLitConvergeDeadlineMs &&
                 debt_delivered == (prefix != 0) && debt_attempts == (prefix == 0 ? 2 : 1),
             "a second refusal preserves expiry and its face-debt progress");
    std::cout << (live_lit ? "packed_live_lit_repeat"
                            : expired_lit ? "packed_expired_lit_repeat"
                              : stale_dark ? "packed_stale_dark_repeat" : "packed_first_reject_repeat")
              << " refusals=" << repeats << '\n';
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
  }
  Access::DrainPacked(cache, world, registry);
  Expect(cache.IsChunkMeshDirty(coord) == (!evict && !live_lit) &&
             !Access::HasHeldPackedDelivery(cache) && !Access::TracksSource(cache, coord, revision) &&
             !allocator.OwnsStagingSlot(key) &&
             allocator.GetFreeSlotCount() == free_slots - (lit_predecessor && !evict ? 1u : 0u) &&
             admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == initial_result,
         "retry or eviction retires the slot and credits exactly once");
  if (!evict)
  {
    Expect(lit_predecessor && !queued_repair && !live_lit ? cache.GetChunkMeshRevision(coord) > revision
                                                        : cache.GetChunkMeshRevision(coord) == revision,
           "the requeued work uses the revision required by the rejection policy");
    Expect(cache.IsRemeshAfterApplyPending(coord) == queued_repair,
           "the existing Dirty owner retains exactly one follow-up");
    if (lit_predecessor)
    {
      Expect(cache.QueryLiveGpuResidencyToken(coord) == prior_slot &&
                 (!stale_dark || cache.GetPriorLitHoldAgeMax() == 1),
             "the lit predecessor survives rejection and repair admission");
      if (expired_lit)
        Expect(Access::PriorLitAttempts(cache, coord) == 0 && debt_delivered == 1 &&
                   debt_attempts == (prefix == 0 ? 2 : 1),
               "normal drain delivers face debt once and settles the expired hold");
      if (live_lit)
      {
        Expect(Access::PriorLitAttempts(cache, coord) == 1 &&
                   !ShouldExpirePriorLitHold(Access::PriorLitAgeMs(cache, coord)) && debt_attempts == 0,
               "normal drain counts the still-live hold once");
        cache.SetDeferMeshUntilLitFn([](glm::ivec3) { return true; });
        for (int tick = 0; tick != 3; ++tick)
          Expect(cache.RebuildDirtyChunksWithStats(world, registry, 8, 8, false, 0).Scheduled == 0 &&
                     cache.QueryLiveGpuResidencyToken(coord) == prior_slot,
                 "the light gate retains the image without scheduling repeat work");
        cache.SetDeferMeshUntilLitFn({});
      }
      flat.FillChunkInitialLight(*chunk);
      if (live_lit)
        cache.MarkDirty(coord, MeshRevisionBumpReason::PriorityRelitInstallRepair);
    }
    schedule();
    Access::DrainPacked(cache, world, registry);
    Expect(cache.GetPublishCount(coord) == predecessor + 1 && cache.IsPublishedMeshCurrentForInputs(coord, world) &&
               cache.ChunkHasLitDrawableFace(coord) && cache.GetGpuMeshPipeline()->HasGpuMesh(coord) && !cache.HasPendingDirty() &&
               admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == initial_result,
           "normal scheduling publishes one certified packed successor");
  }
  if (prefix == SIZE_MAX)
    std::cout << (live_lit ? "packed_live_lit"
                            : expired_lit ? "packed_expired_lit"
                              : queued_repair ? "packed_stale_dark_with_dirty"
                                : stale_dark ? "packed_stale_dark" : "packed_first_reject")
              << " prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

static void TestPackedDeliveryAllocationRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool await_field = false,
    MeshPublicationProbe publication = MeshPublicationProbe::None,
    bool boundary = false)
{
  using namespace cutum;
  const glm::ivec3 coord(-2, 0, 1);
  for (int mode = 0; mode != (await_field ? 2 : 3); ++mode)
  {
    const bool evict = mode == 1;
    const bool stale = mode == 2;
    auto &admission = UPipelineAdmission::Get();
    const auto initial_gpu = admission.GpuPendingBytes();
    const auto initial_result = admission.ResultPendingBytes();
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    DeferredTestMesher backend;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.GpuPackedMeshing = true;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&backend);
    cache.SetMeshRebuildFocus(coord, 4, 1);
    ChunkMeshCaptureAdmissionTestAccess::InitPacked(cache);
    bool refuse = true;
    int binding_visits = 0;
    std::optional<observation::Scope> ready_field_refusal;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          ++binding_visits;
          if (refuse)
          {
            if (await_field)
            {
              if (!ready_field_refusal)
                ready_field_refusal.emplace(0);
              return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
            }
            const std::lock_guard lock(observation::StateMutex);
            observation::State.fail_after = observation::State.attempts;
            return {};
          }
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        });
    cache.MarkDirtyPriority(coord);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto revision = cache.GetChunkMeshRevision(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    const auto settle_light = [&]
    {
      const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "packed delivery computes the actual field");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          coord, *field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "packed delivery installs the current field certificate");
      demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1, epoch, chunk->GetIncarnation());
      demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                         chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    };
    if (!await_field)
      settle_light();
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision).has_value() &&
               cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "packed delivery starts with an actual accepted worker job");
    cache.DrainAsyncMeshResults(world, registry, 8);
    const auto held_gpu = admission.GpuPendingBytes();
    const auto held_result = admission.ResultPendingBytes();
    Expect(cache.GetPendingGpuAppliesCount() == 1 && held_gpu > initial_gpu && held_result > initial_result,
           "packed delivery starts with both real admission credits");
    const auto &ticket = ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
    if (ticket.awaitingCounters)
      Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache, registry),
             "packed delivery emits actual staged quads");
    glFinish();
    const auto key = ticket.slotKey;
    auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
    const auto read_slot = [&]()
    {
      std::array<uint64_t, 6> values{};
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
      glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
                         static_cast<GLintptr>(key.Index() * allocator.kBytesPerSlot),
                         sizeof(values), values.data());
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
      return values;
    };
    const auto original_quads = read_slot();
    if (publication != MeshPublicationProbe::None)
    {
      refuse = false;
      bool refuse_lit = true;
      int coverage = 0;
      int lit = 0;
      int boundary_delivered = 0;
      size_t refusals = 0;
      if (boundary)
        cache.SetOnBoundaryOverlayPublishedFn([&](glm::ivec3 target, uint8_t mask)
        {
          Expect(target == coord && mask == 0 && cache.GetPublishCount(coord) == 1 &&
                     allocator.GetSlot(coord) && allocator.GetSlot(coord)->generation == key.Generation(),
                 "packed boundary uses the committed slot and its mask");
          if (refuse_lit)
            RefuseMeshNoticeAllocation(refusals);
          ++boundary_delivered;
        });
      cache.SetOnFirstDrawableCoverageFn([&](glm::ivec3 target)
      {
        Expect(target == coord && cache.GetPublishCount(coord) == 1 &&
                   allocator.GetSlot(coord) && allocator.GetSlot(coord)->generation == key.Generation(),
               "packed coverage uses the committed slot");
        Expect(!boundary || boundary_delivered == 1, "packed coverage follows its boundary");
        ++coverage;
      });
      cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 target)
      {
        Expect(target == coord && coverage == 1 && cache.GetPublishCount(coord) == 1,
               "packed lit notification follows the successful coverage");
        if (!boundary && refuse_lit)
          RefuseMeshNoticeAllocation(refusals);
        ++lit;
      });
      for (int tick = 0; tick < 4; ++tick)
        cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
      const auto held = cache.InspectPublicationStorage({});
      Expect(refusals == 4 && coverage == (boundary ? 0 : 1) && lit == 0 &&
                 boundary_delivered == 0 && read_slot() == original_quads &&
                 held.pending_publication_notices == 1 && held.embedded_notice_bytes > 0 &&
                 cache.GetPublishCount(coord) == 1 && cache.GetPendingGpuAppliesCount() == 0 &&
                 cache.HasPendingAsyncMeshWork() && !cache.HasInflightMeshBuild(coord) &&
                 admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == initial_result,
             "a refused packed lit notification retains the committed slot without its staging credits");
      const bool evict_notice = publication == MeshPublicationProbe::Eviction;
      if (evict_notice)
        cache.RemoveChunk(coord);
      refuse_lit = false;
      for (int tick = 0; tick < 3; ++tick)
        cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
      const auto *slot = allocator.GetSlot(coord);
      Expect(!cache.HasPendingAsyncMeshWork() && coverage == (boundary && evict_notice ? 0 : 1) &&
                 (!boundary || boundary_delivered == coverage) && lit == (evict_notice ? 0 : 1) &&
                 cache.GetPublishCount(coord) == (evict_notice ? 0u : 1u) &&
                 (evict_notice ? !slot : slot && slot->generation == key.Generation()),
             "packed lit delivery completes once or retires with the evicted slot");
      std::cout << (boundary ? "mesh_packed_boundary" : "mesh_packed_publication")
                << " evict=" << evict_notice << " refusals=" << refusals
                << " coverage=" << coverage << " lit=" << lit
                << " resident_notice_bytes=" << held.embedded_notice_bytes << '\n';
      return;
    }
    if (await_field)
    {
      cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
      Expect(cache.GetPendingGpuAppliesCount() == 0 && allocator.OwnsStagingSlot(key) &&
                 cache.IsGeometryAwaitingLight(coord) &&
                 admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == held_result,
             "ready-field control starts with a parked packed slot and its result credit");
      settle_light();
    }
    const auto waiting_charge = cache.GetGeometryAwaitingLightBytes();
    bool threw = false;
    size_t refusals = 0;
    {
      std::optional<observation::Scope> allocation;
      if (!await_field)
        allocation.emplace();
      try
      {
        for (int attempt = 0; attempt < 4; ++attempt)
          if (await_field)
            ChunkMeshCaptureAdmissionTestAccess::DrainAwaitingLight(cache, world, registry);
          else
            cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      if (allocation || ready_field_refusal)
        refusals = observation::Snapshot().refusals;
    }
    ready_field_refusal.reset();
    Expect(!threw, "packed GPU delivery must retain its result through persistent allocation refusal");
    Expect(binding_visits > 0 && refusals >= 4 &&
               cache.GetPendingGpuAppliesCount() == (await_field ? 0 : 1) &&
               cache.GetGeometryAwaitingLightCount() == (await_field ? 1 : 0) &&
               cache.GetGeometryAwaitingLightBytes() == waiting_charge && cache.HasInflightMeshBuild(coord) &&
               cache.GetPublishCount(coord) == 0 && allocator.OwnsStagingSlot(key) &&
               admission.GpuPendingBytes() == (await_field ? initial_gpu : held_gpu) &&
               admission.ResultPendingBytes() == held_result &&
               read_slot() == original_quads,
           "packed GPU refusal preserves the emitted slot, request and both credits");
    if (evict)
    {
      cache.RemoveChunk(coord);
      Expect(cache.GetPendingGpuAppliesCount() == 0 && !allocator.OwnsStagingSlot(key),
             "eviction releases the exact held packed slot immediately");
    }
    if (stale)
      cache.GetCaptureStore().BumpWorldEpoch();
    refuse = false;
    cache.DrainPendingGpuMeshes(world, registry, 8, -1.0);
    const auto *slot = allocator.GetSlot(coord);
    const bool publish = !evict && !stale;
    Expect(cache.GetPendingGpuAppliesCount() == 0 && !cache.HasInflightMeshBuild(coord) &&
               cache.GetGeometryAwaitingLightCount() == 0 && cache.GetGeometryAwaitingLightBytes() == 0 &&
               admission.GpuPendingBytes() == initial_gpu && admission.ResultPendingBytes() == initial_result &&
               cache.GetPublishCount(coord) == (publish ? 1u : 0u) &&
               (publish ? slot && slot->generation == key.Generation() && read_slot() == original_quads : !slot) &&
               (!stale || cache.IsChunkMeshDirty(coord)),
           "packed GPU recovery adopts the original slot or retires the stale or evicted delivery");
    if (await_field)
      std::cout << "ready_field_packed_refusal evict=" << evict << " refusals=" << refusals
                << " charge=" << waiting_charge << '\n';
    else
      std::cout << "packed_delivery_refusal evict=" << evict << " stale=" << stale
                << " refusals=" << refusals << '\n';
  }
}

enum class PackedSettingsPhase { Queued, Dispatched, Kicked, Held, AwaitingLight, Applying };

static size_t TestPackedSettingsHandoff(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions,
                                       PackedSettingsPhase phase, size_t cutoff,
                                       bool baseline = false, bool evict = false)
{
  using namespace cutum;
  const glm::ivec3 coord(-2, 0, 1);
  const bool awaiting = phase == PackedSettingsPhase::AwaitingLight;
  const bool inside_callback = phase == PackedSettingsPhase::Applying;
  auto &admission = UPipelineAdmission::Get();
  const auto initial_gpu = admission.GpuPendingBytes();
  const auto initial_result = admission.ResultPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
  DeferredTestMesher backend;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&backend);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  ChunkMeshCaptureAdmissionTestAccess::InitPacked(cache);
  std::optional<observation::Scope> hold_refusal;
  bool prepare_held = phase == PackedSettingsPhase::Held;
  bool switch_in_callback = inside_callback;
  const auto switch_mode = [&]()
  {
    settings.GpuPackedMeshing = false;
    cache.SetRenderSettings(settings);
  };
  cache.SetPrepareRenderLightFn(
      [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
          const SectionRenderLightSnapshot &light) -> std::shared_ptr<SectionRenderLightBinding>
      {
        if (std::exchange(prepare_held, false))
        {
          hold_refusal.emplace(0);
          return {};
        }
        auto binding = std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        if (std::exchange(switch_in_callback, false))
          switch_mode();
        return binding;
      });
  cache.MarkDirtyPriority(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  auto &demand = cache.GetRenderDemandStore();
  const auto settle_light = [&]()
  {
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1, "packed settings fixture computes the field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(coord, *field.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "packed settings fixture installs a current field");
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1, epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  };
  if (!awaiting)
    settle_light();
  else
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1, epoch, chunk->GetIncarnation());
  const auto schedule = [&]()
  {
    return ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, coord, cache.GetChunkMeshRevision(coord)).has_value() &&
           cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1 &&
           cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5));
  };
  Expect(schedule(), "packed settings fixture starts from a real worker job");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPendingGpuAppliesCount() == 1 && !cache.IsChunkMeshDirty(coord) &&
             admission.GpuPendingBytes() > initial_gpu && admission.ResultPendingBytes() > initial_result,
         "packed settings fixture owns the queued GPU job and both credits");
  auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
  GpuStagingSlotKey key;
  if (phase != PackedSettingsPhase::Queued)
  {
    const auto &ticket = ChunkMeshCaptureAdmissionTestAccess::KickOnly(cache, registry);
    Expect(ticket.awaitingCounters, "packed settings fixture observes dispatched counter state");
    if (phase != PackedSettingsPhase::Dispatched)
      Expect(ChunkMeshCaptureAdmissionTestAccess::AdvancePackedToKicked(cache, registry),
             "packed settings fixture observes emitted and fenced state");
    glFinish();
    key = ticket.slotKey;
    if (phase == PackedSettingsPhase::Held || awaiting || inside_callback)
    {
      cache.DrainPendingGpuMeshes(world, registry, 1, -1.0);
      if (hold_refusal)
      {
        const auto held = observation::Snapshot();
        hold_refusal.reset();
        Expect(held.refusals > 0 && held.live == 0, "hold fixture refuses only the successor publication");
      }
      Expect(awaiting ? cache.IsGeometryAwaitingLight(coord)
                      : ChunkMeshCaptureAdmissionTestAccess::HasHeldPackedDelivery(cache),
             "packed settings fixture retains a completed staging slot");
    }
  }
  const auto gpu_bytes = admission.GpuPendingBytes();
  const auto result_bytes = admission.ResultPendingBytes();
  const auto pending_count = cache.GetPendingGpuAppliesCount();
  const auto awaiting_bytes = cache.GetGeometryAwaitingLightBytes();
  const auto generation = cache.GetCaptureStore().CapturePolicyGeneration();
  observation::Counts counts;
  {
    const observation::Scope allocation(cutoff);
    if (!inside_callback)
      switch_mode();
    cache.DrainPendingGpuMeshes(world, registry, 0, -1.0);
    cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, -1.0);
    counts = observation::Snapshot();
  }
  if (baseline)
  {
    Expect(!cache.GetRenderSettings().GpuPackedMeshing &&
               cache.GetPendingGpuAppliesCount() == 1 && !cache.IsChunkMeshDirty(coord) &&
               admission.GpuPendingBytes() == gpu_bytes && admission.ResultPendingBytes() == result_bytes,
           "original code strands an accepted packed job and both credits after disabling packed mode");
    std::cout << "packed_settings_original stranded_queue=1 retained_credits=2\n";
    return counts.attempts;
  }
  Expect(!cache.GetRenderSettings().GpuPackedMeshing &&
             cache.GetCaptureStore().CapturePolicyGeneration() == generation &&
             cache.GetPublishCount(coord) == 0,
         "packed mode switches without changing capture policy or publishing the old candidate");
  if (cutoff != SIZE_MAX)
  {
    Expect(counts.refusals > 0 && cache.HasPendingDirty() && !cache.IsChunkMeshDirty(coord) &&
               cache.GetPendingGpuAppliesCount() == pending_count &&
               cache.GetGeometryAwaitingLightBytes() == awaiting_bytes &&
               admission.GpuPendingBytes() == gpu_bytes && admission.ResultPendingBytes() == result_bytes &&
               (phase == PackedSettingsPhase::Queued || allocator.OwnsStagingSlot(key)) &&
               ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision),
           "refused packed settings transfer retains the exact slot, credits and source");
    if (evict)
      cache.RemoveChunk(coord);
    cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, -1.0);
  }
  Expect(cache.GetPendingGpuAppliesCount() == 0 && !cache.IsGeometryAwaitingLight(coord) &&
             !cache.IsGpuExtractInFlight(coord) && !cache.HasInflightMeshBuild(coord) &&
             allocator.GetFreeSlotCount() == 2 && admission.GpuPendingBytes() == initial_gpu &&
             admission.ResultPendingBytes() == initial_result && cache.GetDirtyCount() == (evict ? 0u : 1u),
         "ordinary drain releases packed resources only after establishing its replacement");
  if (!evict)
  {
    if (awaiting)
      settle_light();
    Expect(schedule(), "the original request schedules an ordinary replacement");
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.GetPublishCount(coord) == 1 && !cache.HasLiveGpuDraw(coord) &&
               cache.IsPublishedMeshCurrentForInputs(coord, world) && !cache.HasPendingDirty(),
           "the replacement publishes once through the CPU path");
  }
  Expect(glGetError() == GL_NO_ERROR, "packed settings transfer leaves no GL error");
  if (cutoff == SIZE_MAX)
    std::cout << "packed_settings_storage phase=" << static_cast<int>(phase)
              << " requested_peak=" << counts.peak << " live_after=" << counts.live << '\n';
  return counts.attempts;
}

static void TestPackedGeometryWaitsForPhysicalLight(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (int lifecycle = 0; lifecycle < 14; ++lifecycle)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({4, 4, 4}, kStone);
    if (lifecycle == 10)
      for (int x = -16; x < 32; ++x)
        for (int z = -16; z < 32; ++z)
          world.SetBlock({x, 31, z}, kStone);
    if (lifecycle == 9)
      world.SetBlock({68, 4, 4}, kStone);
    auto *chunk = world.GetChunkManager().GetChunk(root);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    if (lifecycle == 10)
    {
      const auto unverified =
          UChunkRelightSnapshot::CaptureSections(world, spec, {root})
              .Compute(registry);
      Expect(unverified.inputs_complete && unverified.chunks.size() == 1,
             "zero-field packed fixture computes complete physical inputs");
      chunk->ReplaceComputedLightVolume(*unverified.chunks[0].padded_light,
                                        true, true);
    }
    const auto captured_light_revision = chunk->GetLightFieldRevision();
    SectionRenderLightBindings resources;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus(root, 4, 1);
    const auto geometry = world.CaptureGeometryRenderInputs(
        root, registry.GetDefinitionsCatalogSnapshot());
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    Expect(resources.BeginWorld(epoch, geometry.world_geometry_identity,
                                lifecycle == 9 ? 1 : 4,
                                4u * SectionLightVolume::CellCount, 4),
           "packed waiting fixture initializes actual physical resources");
    bool reset_during_prepare = false;
    GpuStagingSlotKey replacement_key;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t source_epoch, const SectionGeometryRenderInputs &source,
            const SectionRenderLightSnapshot &light)
        {
          auto binding = resources.Prepare(source_epoch, source, light);
          if (lifecycle >= 12)
          {
            cache.GetCaptureStore().SetLightInputsPolicy(
                MeshLightInputs::PhysicalField);
            cache.GetCaptureStore().SetLightInputsPolicy(
                MeshLightInputs::Baked);
          }
          if (reset_during_prepare)
          {
            auto &slots = cache.GetGpuMeshPipeline()->GetAllocator();
            Expect(slots.Init(2), "callback replaces actual packed storage");
            replacement_key =
                slots.CaptureStagingSlotKey(slots.AllocateStagingSlot(false));
          }
          return lifecycle == 13 ? nullptr : binding;
        });
    cache.MarkDirtyPriority(root);
    auto &demand = cache.GetRenderDemandStore();
    const auto revision = cache.GetChunkMeshRevision(root);
    demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                      epoch, chunk->GetIncarnation());
    const auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    Expect(!snapshot.renderLight && !snapshot.provisionalLightPreview &&
               snapshot.lightInputs == MeshLightInputs::PhysicalField,
           "packed source is light-free geometry before physical calculation "
           "proof");
    ChunkMeshCaptureAdmissionTestAccess::QueuePacked(cache, snapshot, registry);
    for (int tick = 0; tick < 8 && cache.GetPendingGpuAppliesCount(); ++tick)
    {
      ChunkMeshCaptureAdmissionTestAccess::DrainPacked(cache, world, registry);
      glFinish();
    }
    if (cache.GetGeometryAwaitingLightCount() != 1)
      std::cerr << "packed waiting lifecycle=" << lifecycle << '\n';
    Expect(cache.GetLastGpuKickN() == 1 &&
               cache.GetGeometryAwaitingLightCount() == 1 &&
               cache.HasInflightMeshBuild(root) &&
               !cache.HasDrawableGreedyMesh(root) &&
               ChunkMeshCaptureAdmissionTestAccess::FreePackedSlots(cache) == 1,
           "completed packed geometry retains staging ownership while awaiting "
           "light");
    auto &allocator = cache.GetGpuMeshPipeline()->GetAllocator();
    const auto generation = allocator.GetSlotByIndex(0)->generation;
    std::array<PackedQuad, 6> before{}, after{};
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(before),
                       before.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    switch (lifecycle)
    {
    case 1:
      cache.RemoveChunk(root);
      break;
    case 2:
      world.SetBlock({5, 4, 4}, kStone);
      cache.MarkDirtyPriority(root);
      break;
    case 3:
      cache.GetCaptureStore().BumpWorldEpoch();
      break;
    case 4:
      cache.CancelAsyncMeshWork();
      break;
    case 5:
      allocator.FreeSlotByIndex(0);
      replacement_key =
          allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
      break;
    case 6:
      Expect(allocator.Init(2),
             "waiting geometry sees actual allocator reinitialization");
      replacement_key =
          allocator.CaptureStagingSlotKey(allocator.AllocateStagingSlot(false));
      break;
    case 7:
      world.GetChunkManager().RemoveChunk(root);
      world.SetBlock({4, 4, 4}, kStone);
      chunk = world.GetChunkManager().GetChunk(root);
      break;
    case 8:
      reset_during_prepare = true;
      break;
    default:
      break;
    }
    if (lifecycle == 11)
    {
      cache.GetCaptureStore().SetLightInputsPolicy(
          MeshLightInputs::PhysicalField);
      cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::Baked);
    }
    const auto field =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1,
           "packed waiting fixture computes current physical output");
    chunk->ReplaceComputedLightVolume(*field.chunks[0].padded_light, true,
                                      true);
    Expect(world.RecordLightCalculation(
               field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "packed waiting fixture installs actual physical proof");
    demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 2.0,
                      epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(),
                                       chunk->GetBlockIdRevision());
    std::shared_ptr<SectionRenderLightBinding> blocker;
    if (lifecycle == 9)
    {
      const glm::ivec3 other(4, 0, 0);
      const auto other_field =
          UChunkRelightSnapshot::CaptureSections(world, spec, {other})
              .Compute(registry);
      auto *other_chunk = world.GetChunkManager().GetChunk(other);
      Expect(other_field.inputs_complete && other_field.chunks.size() == 1,
             "metadata pressure fixture computes independent real field");
      other_chunk->ReplaceComputedLightVolume(
          *other_field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 other_field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "metadata pressure fixture installs independent physical proof");
      const auto other_snapshot = world.CaptureRenderLightSnapshot(other);
      Expect(bool(other_snapshot), "metadata pressure has a certified source");
      blocker = resources.Prepare(epoch, other_snapshot->GeometryInputs(),
                                  *other_snapshot);
      Expect(bool(blocker),
             "actual metadata capacity is held by another geometry artifact");
    }
    if (lifecycle == 0)
      cache.DrainPendingGpuMeshes(world, registry, 8, 1000);
    else
      cache.DrainAsyncMeshResults(world, registry, 8);
    if ((lifecycle >= 1 && lifecycle <= 8) || lifecycle >= 11)
    {
      if (cache.GetPublishCount(root) != 0)
        std::cerr << "packed unexpected publication lifecycle=" << lifecycle
                  << '\n';
      Expect(
          cache.GetPublishCount(root) == 0 &&
              (lifecycle < 11 ||
               cache.GetChunkMeshRevision(root) == revision) &&
              cache.GetGeometryAwaitingLightCount() == 0 &&
              !cache.HasLiveGpuDraw(root),
          "cancelled edited superseded or reset GPU geometry cannot publish");
      Expect(replacement_key.IsValid()
                 ? allocator.OwnsStagingSlot(replacement_key) &&
                       allocator.GetFreeSlotCount() == 1
                 : allocator.GetFreeSlotCount() == 2,
             "old GPU cleanup releases its own staging slot and preserves a "
             "replacement");
      if (replacement_key.IsValid())
        allocator.ReleaseStagingSlot(replacement_key);
      continue;
    }
    if (lifecycle == 9)
    {
      Expect(cache.GetPublishCount(root) == 0 &&
                 cache.GetGeometryAwaitingLightCount() == 1 &&
                 cache.GetLastGpuKickN() == 1 &&
                 allocator.GetFreeSlotCount() == 1,
             "real metadata exhaustion retains completed packed geometry "
             "without a retry build");
      blocker.reset();
      resources.CollectRetired();
      glFinish();
      resources.CollectRetired();
      cache.DrainAsyncMeshResults(world, registry, 8);
    }
    const auto *published = allocator.GetSlot(root);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, allocator.GetQuadSsbo());
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(after),
                       after.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    Expect(published && published->generation == generation &&
               published->QuadCount == 6 && cache.HasLiveGpuDraw(root) &&
               cache.GetPublishCount(root) == 1 &&
               cache.GetLastGpuKickN() == 1 && cache.GetLastGpuFinishN() == 1 &&
               cache.GetGeometryAwaitingLightCount() == 0 &&
               std::memcmp(before.data(), after.data(), sizeof(before)) == 0,
           "physical completion publishes original packed slot without compute "
           "resubmission");
    const auto binding = cache.GetPublishedRenderLightBinding(root);
    Expect(binding && binding->IsLive(),
           "late packed publication owns an actual GPU field");
    ProbeCertifiedBinding(resources, binding);
    if (lifecycle == 10)
      Expect(chunk->GetLightFieldRevision() == captured_light_revision &&
                 std::all_of(field.chunks[0].padded_light->cells.begin(),
                             field.chunks[0].padded_light->cells.end(),
                             [](uint8_t cell) { return cell == 0; }),
             "completed zero field admits retained packed geometry without a "
             "data revision bump");
    for (int tick = 0; tick < 4; ++tick)
    {
      const auto stats =
          cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
      Expect(stats.Scheduled == 0 && stats.SyncRebuilt == 0 &&
                 cache.GetPublishCount(root) == 1 && !cache.HasPendingDirty(),
             "late packed physical pairing converges without historical light "
             "remesh");
    }
  }
}
#endif

static void TestFirstComputedLightPublication(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    bool use_gpu_bindings = false)
{
  using namespace cutum;
  enum class ProofCase
  {
    Current,
    InvalidatedInFlight,
    Uncertified
  };
  for (const auto proof_case :
       {ProofCase::Current, ProofCase::InvalidatedInFlight,
        ProofCase::Uncertified})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.GetChunkManager().EnsureChunk({1, 0, 0});
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 root(0);
    world.SetBlock({4, 4, 4}, kStone);
    world.SetBlock({15, 8, 8}, kStone);
    auto *chunk = world.GetChunkManager().GetChunk(root);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto result =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(result.chunks.size() == 1 && result.inputs_complete,
           "first publication fixture has known physical inputs");
    chunk->ReplaceComputedLightVolume(*result.chunks[0].padded_light, true,
                                      true);
    Expect(chunk->GetLightFieldRevision() > 0,
           "nonzero field revision exercises unpublished first-light debt");
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    if (proof_case != ProofCase::Uncertified)
      Expect(world.RecordLightCalculation(result, catalog) == 1,
             "first publication fixture installs physical calculation proof");

    if (proof_case != ProofCase::Uncertified)
    {
      const auto captured = ChunkMeshSnapshot::Capture(world, root, 1);
      Expect(captured.certifiedPaddedLight,
             "normal capture selects current padded physical output");
      auto *neighbor = world.GetChunkManager().GetChunk({1, 0, 0});
      neighbor->SetLightLocal({0, 8, 8}, 0, 15);
      const auto recaptured = ChunkMeshSnapshot::Capture(world, root, 1);
      Expect(captured.InputsStillValid(world) &&
                 recaptured.certifiedPaddedLight &&
                 recaptured.GetLightPacked({16, 8, 8}) ==
                     result.chunks[0]
                         .padded_light
                         ->cells[SectionLightVolume::Index(16, 8, 8)] &&
                 recaptured.GetLightPacked({16, 8, 8}) !=
                     neighbor->GetLightPackedLocal({0, 8, 8}),
             "poisoned neighbor light cannot alter certified capture or "
             "invalidate it");
      const auto direct = UGreedyMesher::BuildChunkMesh(world, root, registry);
      const auto immutable =
          UGreedyMesher::BuildChunkMesh(recaptured, registry);
      Expect(
          direct.size() == immutable.size(),
          "direct and immutable geometry agree with poisoned adjacent field");
      for (size_t i = 0; i < direct.size(); ++i)
        Expect(
            direct[i].LightPacked == immutable[i].LightPacked,
            "direct world face lighting uses same certified volume as capture");
    }

    if (proof_case == ProofCase::Current && !use_gpu_bindings)
    {
      UChunkMeshCache epoch_cache;
      int prepare_calls = 0;
      epoch_cache.SetPrepareRenderLightFn(
          [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
              const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            ++prepare_calls;
            return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                            light);
          });
      auto input = ChunkMeshSnapshot::Capture(world, root, 0);
      input.sourceWorldEpoch = epoch_cache.GetCaptureStore().WorldEpoch();
      epoch_cache.GetCaptureStore().BumpWorldEpoch();
      Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, input, registry),
             "old captured epoch cannot borrow current epoch for GPU light "
             "preparation");
      Expect(prepare_calls == 0,
             "stale source epoch is rejected before any resource callback");
      auto current = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
          epoch_cache, world, root);
      auto missing = current;
      missing.sourceWorldEpoch = 0;
      Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, missing, registry),
             "unowned raw capture cannot acquire current render epoch");
      auto future = current;
      ++future.sourceWorldEpoch;
      Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, future, registry) &&
                 prepare_calls == 0,
             "future source epoch cannot allocate renderer resources");
      Expect(ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, current, registry),
             "current capture owner epoch can prepare a compatible binding");
      Expect(
          !epoch_cache.GetCaptureStore().TryCommit(
              root, 0, epoch_cache.GetCaptureStore().WorldEpoch(), input,
              nullptr),
          "capture store cannot relabel old owned snapshot with current epoch");
      auto stored = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
          epoch_cache, world, root, 0);
      Expect(
          stored && stored->sourceWorldEpoch ==
                        epoch_cache.GetCaptureStore().WorldEpoch(),
          "capture store returns its captured owner epoch in snapshot value");
      epoch_cache.SetPrepareRenderLightFn(
          [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
              const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            epoch_cache.GetCaptureStore().BumpWorldEpoch();
            return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                            light);
          });
      Expect(
          !ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(epoch_cache, world,
                                                            current, registry),
          "resource callback epoch transition cannot publish an old candidate");
      auto worker_input = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
          epoch_cache, world, root);
      UAsyncMeshBuilder builder(1);
      Expect(builder.Enqueue(worker_input, registry) &&
                 builder.WaitIdleFor(std::chrono::seconds(5)),
             "actual worker accepts owned geometry snapshot");
      auto completed = builder.DrainCompleted(1);
      Expect(completed.size() == 1 &&
                 completed[0].sourceWorldEpoch ==
                     worker_input.sourceWorldEpoch &&
                 completed[0].sourceWorldEpoch != completed[0].submitEpoch,
             "actual worker carries capture epoch independently of submission "
             "epoch");
      const auto capture_epoch = worker_input.sourceWorldEpoch;
      const auto incarnation = worker_input.inputStamps[0].incarnation;
      Expect(capture_epoch && incarnation && completed.size() == 1 &&
                 completed[0].stageTrace.world_epoch == capture_epoch &&
                 completed[0].stageTrace.incarnation == incarnation &&
                 !completed[0].stageTrace.attempt_id,
             "a worker without a demand record traces its actual capture identity");
      for (int mismatch = 0; mismatch < 3; ++mismatch)
      {
        auto demands = std::make_shared<UChunkRenderDemandStore>();
        demands->NoteDemand(root, 1, 1, 0, 1.0, capture_epoch + (mismatch == 1),
                            incarnation + (mismatch == 2));
        const auto attempt = demands->Find(root)->active_attempt_id;
        builder.SetRenderDemandStore(demands);
        Expect(attempt && builder.Enqueue(worker_input, registry) &&
                   builder.WaitIdleFor(std::chrono::seconds(5)),
               "enqueue the same geometry against a versioned demand");
        const auto rows = builder.DrainCompleted(1);
        Expect(rows.size() == 1 && rows[0].stageTrace.world_epoch == capture_epoch &&
                   rows[0].stageTrace.incarnation == incarnation &&
                   rows[0].stageTrace.attempt_id == (mismatch ? 0 : attempt),
               "only matching world and chunk identities supply a trace attempt");
      }
      epoch_cache.SetPrepareRenderLightFn({});
      Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, input, registry) &&
                 ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                     epoch_cache, world, worker_input, registry),
             "capture epoch authority also applies without an optional GPU "
             "callback");
    }
    SectionRenderLightBindings gpu_bindings;
    UChunkMeshCache cache;
    if (use_gpu_bindings && proof_case == ProofCase::Current)
    {
      const auto source = world.CaptureRenderLightSnapshot(root);
      Expect(
          source && gpu_bindings.BeginWorld(
                        cache.GetCaptureStore().WorldEpoch(),
                        source->GeometryInputs().world_geometry_identity, 16,
                        8u * SectionLightVolume::CellCount, 8),
          "actual certified GPU resource store initializes in current world");
    }
    bool reject_resource = false;
    int prepare_calls = 0;
    if (proof_case == ProofCase::Current)
      cache.SetPrepareRenderLightFn(
          [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
              const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            ++prepare_calls;
            if (reject_resource)
              return {};
            if (use_gpu_bindings)
              return gpu_bindings.Prepare(epoch, geometry, light);
            return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                            light);
          });
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus(root, 4, 1);
    cache.MarkDirtyPriority(root);
    Expect(cache.GetLiveDirtyFirstMeshCount() == 1,
           "fixture owns an explicit first-mesh ticket");
    const auto geom = cache.GetChunkMeshRevision(root);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(root, geom, chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                      chunk->GetIncarnation());
    if (proof_case != ProofCase::Uncertified)
      demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                         chunk->GetLightFieldRevision(),
                                         chunk->GetBlockIdRevision());
    Expect(demand.Find(root)->published_light_rev == 0,
           "fixture has no predecessor publication");
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world,
                                                                   root, geom)
               .has_value(),
           "fixture captures exact current first-mesh inputs");
    const auto scheduled =
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    if (scheduled.Scheduled != 1)
      std::cerr << "first-light fixture scheduled=" << scheduled.Scheduled
                << " dirty=" << cache.GetDirtyCount()
                << " first_cap=" << cache.GetLastFirstMeshScheduleEffectiveCap()
                << " skips=" << cache.GetLastMeshDirtyScheduleSkipN()
                << " snapshot_skips="
                << cache.GetLastMeshDirtyScheduleSkipSnapshotN()
                << " other_skips=" << cache.GetLastMeshDirtyScheduleSkipOtherN()
                << " capture=" << cache.HasPendingCaptureWork(root) << '\n';
    Expect(scheduled.Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "one actual asynchronous first-mesh job completes");
    if (proof_case == ProofCase::InvalidatedInFlight)
      world.SetLightingConfigurationIdentity(
          2); // Full mode, different proof input.
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    if (proof_case == ProofCase::InvalidatedInFlight)
    {
      Expect(!cache.HasDrawableGreedyMesh(root) && cache.HasPendingDirty(),
             "proof lost after capture cannot publish a normal first image or "
             "lose its retry obligation");
      continue;
    }
    Expect(cache.HasDrawableGreedyMesh(root),
           "first publication produces actual geometry");
    if (proof_case == ProofCase::Uncertified)
    {
      Expect(cache.HasProvisionalLightPreview(root),
             "computed-looking bytes without a proof remain explicit preview");
      Expect(!cache.GetPublishedRenderLightSnapshot(root),
             "preview publication cannot invent a certified physical field "
             "snapshot");
      continue;
    }
    Expect(!cache.HasProvisionalLightPreview(root) && !cache.HasPendingDirty(),
           "current computed field publishes once without preview/remesh "
           "bootstrap");
    Expect(cache.GetMeshedLightRevision(root) == chunk->GetLightFieldRevision(),
           "first publication carries the computed field revision");
    const auto published_geometry =
        cache.GetPublishedGeometryRenderInputs(root);
    const auto physical_light = world.CaptureRenderLightSnapshot(root);
    const auto published_light = cache.GetPublishedRenderLightSnapshot(root);
    Expect(published_geometry && physical_light && published_light &&
               physical_light->MatchesGeometry(*published_geometry) &&
               published_light->MatchesGeometry(*published_geometry) &&
               published_light->FieldIncarnation() ==
                   physical_light->FieldIncarnation() &&
               published_light->FieldRevision() ==
                   physical_light->FieldRevision(),
           "actual asynchronous publication retains compatible "
           "geometry/catalog/profile provenance");
    SectionRenderLightBindings sync_gpu_bindings;
    CountingPhysicalMesher sync_mesher;
    UChunkMeshCache sync_cache;
    auto sync_settings = settings;
    sync_settings.AsyncMeshing = false;
    sync_cache.SetRenderSettings(sync_settings);
    sync_cache.SetMesherBackend(&sync_mesher);
    sync_cache.RebuildAll(world, registry);
    if (use_gpu_bindings)
      Expect(sync_gpu_bindings.BeginWorld(
                 sync_cache.GetCaptureStore().WorldEpoch(),
                 published_geometry->world_geometry_identity, 16,
                 8u * SectionLightVolume::CellCount, 8),
             "synchronous cache owns its independent capture epoch GPU scope");
    sync_cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (use_gpu_bindings)
            return sync_gpu_bindings.Prepare(epoch, geometry, light);
          return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                          light);
        });
    sync_cache.RebuildChunkImmediate(world, registry, root);
    const auto sync_geometry =
        sync_cache.GetPublishedGeometryRenderInputs(root);
    const auto sync_light = sync_cache.GetPublishedRenderLightSnapshot(root);
    Expect(
        sync_geometry && sync_light &&
            physical_light->MatchesGeometry(*sync_geometry) &&
            sync_light->MatchesGeometry(*sync_geometry),
        "actual synchronous publication retains compatible source provenance");
    cache.UpdateVisibleInstances(Frustum{}, glm::mat4(1.0f), {4, 4, 8});
    const auto *batch = FindGreedyBatchForBlock(
        cache, cache.GetGreedyOpaqueCutoutRefs(), kStone);
    Expect(batch && !batch->vertices.empty(),
           "first publication has an inspectable draw payload");
    for (const auto &vertex : batch->vertices)
      Expect(vertex.lightPreview == 0.0f,
             "normal first publication does not retain encoded preview bits");
    const auto binding = cache.GetPublishedRenderLightBinding(root);
    Expect(binding &&
               binding->Matches(epoch, *published_geometry, *published_light) &&
               batch->renderLightBinding == binding,
           "actual async publication and drawable batch own compatible "
           "resource lease");
    if (use_gpu_bindings)
    {
#if defined(SECTION_LIGHT_BINDING_DRIVER)
      UGreedyGpuBackend backend;
      GreedyGpuPassCache gpu_pass;
      backend.RefreshPassRefs(gpu_pass, cache, cache.GetGreedyOpaqueCutoutRefs(),
                              cache.GetMeshRevision(), cache.GetCullRevision(), 1);
      size_t root_batches = 0;
      for (const auto &gpu_batch : gpu_pass.batches)
        if (gpu_batch.chunkCoord == root)
        {
          ++root_batches;
          Expect(gpu_batch.renderLightBinding == binding,
                 "actual GPU publication carries source CPU artifact light lease");
        }
      Expect(root_batches > 0, "actual GPU publication retains first root mesh");
      backend.DestroyPass(gpu_pass);
      // A drawable uploaded before physical-resource admission was enabled
      // has identical geometry but no lease. A later metadata-only source
      // publication must not reuse that untyped predecessor indefinitely.
      GreedyMeshBatch legacy = *batch;
      legacy.renderLightBinding.reset();
      GreedyGpuPassCache legacy_pass;
      legacy_pass.passId = GreedyGpuPassId::Opaque;
      backend.RefreshPass(legacy_pass, {legacy}, cache.GetMeshRevision(),
                          cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 !legacy_pass.batches[0].renderLightBinding,
             "legacy GPU fixture has real unchanged geometry without field lease");
      std::unordered_set<glm::ivec3, IVec3Hash> drained;
      cache.ConsumeGeometryDirtyChunks(drained);
      cache.BeginGpuPassDirtyFrame();
      const auto cpu_publications = cache.GetPublishCount(root);
      std::vector<GreedyBatchRef> root_refs;
      for (const auto &ref : cache.GetGreedyOpaqueCutoutRefs())
        if (ref.chunkCoord == root)
          root_refs.push_back(ref);
      backend.RefreshPassRefs(legacy_pass, cache, root_refs,
                              cache.GetMeshRevision(), cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 legacy_pass.batches[0].renderLightBinding == binding,
             "GPU reuse cannot omit newly admitted source artifact light lease");
      Expect(cache.GetPublishCount(root) == cpu_publications,
             "field admission repair does not run another CPU geometry publication");
      backend.DestroyPass(legacy_pass);
      backend.RefreshPass(legacy_pass, {legacy}, cache.GetMeshRevision(),
                          cache.GetCullRevision(), 1);
      cache.ConsumeGeometryDirtyChunks(drained);
      cache.BeginGpuPassDirtyFrame();
      backend.RefreshPassRefs(legacy_pass, cache, {}, cache.GetMeshRevision(),
                              cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 legacy_pass.batches[0].renderLightBinding == binding,
             "retained GPU cohorts admit source light outside current visibility refs");
      backend.DestroyPass(legacy_pass);
      backend.RefreshPass(legacy_pass, {legacy}, cache.GetMeshRevision(),
                          cache.GetCullRevision(), 1);
      // Batch indices belong to a source publication, not to the coordinate.
      // The old opaque material occupied index1 in an older material table;
      // its replacement is the current source cohort's actual index0.
      legacy_pass.batches[0].batchIndex = 1;
      backend.RefreshPassRefs(legacy_pass, cache, {}, cache.GetMeshRevision(),
                              cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 legacy_pass.batches[0].batchIndex == 0 &&
                 legacy_pass.batches[0].renderLightBinding == binding,
             "field admission reloads current cohort after material indices change");

      // A packed switch is sent to every pass, including those without this
      // coordinate. A miss must leave the other sections' light leases live.
      const auto absent = root + glm::ivec3(1, 0, 0);
      const auto resident_version = legacy_pass.resident_table_revision;
      const auto published_version = legacy_pass.publicationVersion;
      const auto allocation = legacy_pass.batches[0].poolAllocationId;
      for (auto kind : {PublicationDeltaKind::RepresentationSwitch,
                        PublicationDeltaKind::Remove})
      {
        PublicationDelta delta;
        delta.kind = kind;
        delta.coord = absent;
        legacy_pass.PendingGeometryDirty.insert(absent);
        Expect(!backend.ApplyPublicationDelta(legacy_pass, delta) &&
                   !legacy_pass.PendingGeometryDirty.count(absent),
               "absent section clears its pending work without changing the pass");
        Expect(legacy_pass.batches.size() == 1 &&
                   legacy_pass.batches[0].renderLightBinding == binding &&
                   legacy_pass.batches[0].poolAllocationId == allocation &&
                   legacy_pass.resident_table_revision == resident_version &&
                   legacy_pass.publicationVersion == published_version,
               "missing section removal preserves unrelated GPU light binding");
      }
      backend.RefreshPassRefs(legacy_pass, cache, {}, cache.GetMeshRevision(),
                              cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 legacy_pass.batches[0].poolAllocationId == allocation &&
                 legacy_pass.batches[0].renderLightBinding == binding,
             "retained section needs no reupload after unrelated removal");
      backend.RemoveCoord(legacy_pass, root);
      Expect(legacy_pass.batches.empty() &&
                 legacy_pass.resident_table_revision == resident_version + 1 &&
                 legacy_pass.publicationVersion == published_version + 1,
             "switching the actual section retires its batch exactly once");
      backend.DestroyPass(legacy_pass);
#endif
    }
    const auto published_count = cache.GetPublishCount(root);
    const auto previous_vertices = cache.GetGreedyVertexCount();
    // Create real unsatisfied geometry debt. A remesh of identical already
    // published inputs may legitimately be elided by the scheduler.
    world.SetBlock({6, 4, 4}, kStone);
    const auto replacement_result =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(replacement_result.inputs_complete &&
               replacement_result.chunks.size() == 1,
           "resource rejection fixture has fresh calculated physical inputs");
    chunk->ReplaceComputedLightVolume(
        *replacement_result.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(replacement_result, catalog) == 1,
           "geometry edit installs fresh canonical calculation proof");
    cache.MarkDirtyPriority(root);
    demand.NoteDemand(root, cache.GetChunkMeshRevision(root),
                      chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                      chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(),
                                       chunk->GetBlockIdRevision());
    reject_resource = true;
    const auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    const int before_packed_prepare = prepare_calls;
    Expect(!ChunkMeshCaptureAdmissionTestAccess::CommitPacked(
               cache, world, registry, snapshot) &&
               cache.GetPublishCount(root) == published_count &&
               cache.GetPublishedRenderLightBinding(root) == binding &&
               cache.GetGreedyVertexCount() == previous_vertices,
           "packed commit cannot retire predecessor when resource preparation "
           "fails");
    Expect(prepare_calls == before_packed_prepare + 1,
           "packed failure reaches actual resource preparation callback");
    cache.MarkDirtyPriority(root);
    cache.GetCaptureStore().Invalidate(root);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, root, cache.GetChunkMeshRevision(root))
               .has_value(),
           "resource-rejected async candidate recaptures current geometry");
    const auto retry_schedule =
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    if (retry_schedule.Scheduled != 1)
      std::cerr << "resource retry scheduled=" << retry_schedule.Scheduled
                << " dirty=" << cache.GetDirtyCount()
                << " pending_capture=" << cache.HasPendingCaptureWork(root)
                << " snapshot_skips="
                << cache.GetLastMeshDirtyScheduleSkipSnapshotN()
                << " other_skips=" << cache.GetLastMeshDirtyScheduleSkipOtherN()
                << '\n';
    Expect(retry_schedule.Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "actual async resource-rejection job finishes");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    Expect(cache.GetPublishCount(root) == published_count &&
               cache.GetPublishedRenderLightBinding(root) == binding &&
               cache.HasPendingDirty(),
           "async resource failure retains predecessor and retry obligation");
    reject_resource = false;
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    Expect(cache.GetPublishCount(root) > published_count &&
               !cache.IsGeometryAwaitingLight(root),
           "resource recovery publishes retained async geometry without "
           "rescheduling");

    const auto sync_binding = sync_cache.GetPublishedRenderLightBinding(root);
    const auto sync_count = sync_cache.GetPublishCount(root);
    Expect(bool(sync_binding), "synchronous candidate owns prepared resource");
    sync_cache.SetPrepareRenderLightFn(
        [](uint64_t, const SectionGeometryRenderInputs &,
           const SectionRenderLightSnapshot &)
            -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
    sync_cache.RebuildChunkImmediate(world, registry, root);
    Expect(sync_cache.GetPublishCount(root) == sync_count &&
               sync_cache.GetPublishedRenderLightBinding(root) ==
                   sync_binding &&
               sync_cache.IsGeometryAwaitingLight(root) &&
               !sync_cache.IsChunkMeshDirty(root),
           "immediate resource failure retains predecessor and completed "
           "geometry");
    sync_cache.RebuildDirtyChunksWithStats(world, registry, 100, 0, false, 0);
    Expect(sync_cache.GetPublishCount(root) == sync_count &&
               sync_cache.IsGeometryAwaitingLight(root) &&
               !sync_cache.IsChunkMeshDirty(root),
           "bounded synchronous drain retains geometry while resource is "
           "unavailable");
    for (const bool dead : {false, true})
    {
      sync_cache.SetPrepareRenderLightFn(
          [dead](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                 const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            auto invalid = std::make_shared<TestRenderLightBinding>(
                dead ? epoch : epoch + 1, geometry, light);
            invalid->live = !dead;
            return invalid;
          });
      sync_cache.RebuildChunkImmediate(world, registry, root);
      Expect(
          sync_cache.GetPublishCount(root) == sync_count &&
              sync_cache.GetPublishedRenderLightBinding(root) == sync_binding &&
              sync_cache.IsGeometryAwaitingLight(root) &&
              !sync_cache.IsChunkMeshDirty(root),
          "wrong-epoch or dead prepared resource cannot replace predecessor");
    }
    sync_cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (use_gpu_bindings)
            return sync_gpu_bindings.Prepare(epoch, geometry, light);
          return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                          light);
        });
    sync_cache.RebuildDirtyChunksWithStats(world, registry, 100, 0, false, 0);
    Expect(
        sync_cache.GetPublishCount(root) > sync_count &&
            !sync_cache.IsChunkMeshDirty(root),
        "resource recovery publishes a synchronous successor and drains retry");
    if (use_gpu_bindings)
    {
      const auto words = binding->ShaderWords();
#if defined(SECTION_LIGHT_BINDING_DRIVER)
      ProbeCertifiedBinding(gpu_bindings, binding);
#endif
      Expect(gpu_bindings.Bind(7, 8) &&
                 gpu_bindings.Refresh(binding, epoch, *physical_light) &&
                 binding->ShaderWords() == words,
             "physical field refresh preserves actual GPU binding identity");
      const auto current_binding =
          sync_cache.GetPublishedRenderLightBinding(root);
      const auto current_words = current_binding->ShaderWords();
      const auto current_geometry = current_binding->GeometryInputs();
      const auto before_field_only_count = sync_cache.GetPublishCount(root);
      const auto before_field_only_vertices = sync_cache.GetGreedyVertexCount();
      const auto before_field_only_builds = sync_mesher.builds.load();
      const auto before_field_only_root_builds = sync_mesher.BuildsFor(root);
      const auto sync_epoch = sync_cache.GetCaptureStore().WorldEpoch();
      sync_cache.SetRepairGuardWorld(&world);
      for (const bool emitter_present : {true, false})
      {
        // Diagonal input changes physical transport but none of the seven
        // geometry face stamps used by this already published artifact.
        world.SetBlock({16, 8, 16}, emitter_present ? kFire : BLOCK_AIR);
        const auto changed =
            UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                .Compute(registry);
        Expect(changed.inputs_complete && changed.chunks.size() == 1,
               "diagonal emitter has complete independent physical inputs");
        chunk->ReplaceComputedLightVolume(*changed.chunks[0].padded_light, true,
                                          true);
        Expect(world.RecordLightCalculation(changed, catalog) == 1,
               "diagonal emitter installs current physical calculation proof");
        const auto new_light = world.CaptureRenderLightSnapshot(root);
        Expect(new_light && new_light->MatchesGeometry(current_geometry) &&
                   UnpackBlock(
                       new_light->Volume()
                           ->cells[SectionLightVolume::Index(15, 8, 15)]) ==
                       (emitter_present ? 12 : 0),
               "diagonal emitter changes physical block light without geometry "
               "change");
        auto &sync_demand = sync_cache.GetRenderDemandStore();
        sync_demand.NoteDemand(root, sync_cache.GetChunkMeshRevision(root),
                               chunk->GetLightFieldRevision(), 0, 3.0,
                               sync_epoch, chunk->GetIncarnation());
        sync_demand.NoteLightCalculationSettled(
            root, sync_epoch, chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        sync_cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
        sync_cache.RebuildDirtyChunksWithStats(world, registry, 100, 100, false,
                                               0);
        if (sync_cache.GetPublishedRenderLightBinding(root) !=
                current_binding ||
            !current_binding->Matches(sync_epoch, current_geometry,
                                      *new_light) ||
            sync_cache.GetPublishCount(root) != before_field_only_count ||
            sync_mesher.builds != before_field_only_builds ||
            sync_cache.GetMeshedLightRevision(root) !=
                chunk->GetLightFieldRevision() ||
            sync_cache.GetGreedyVertexCount() != before_field_only_vertices)
          std::cerr << "field-only activation diagnostic emitter="
                    << emitter_present << " same_binding="
                    << (sync_cache.GetPublishedRenderLightBinding(root) ==
                        current_binding)
                    << " binding_matches="
                    << current_binding->Matches(sync_epoch, current_geometry,
                                                *new_light)
                    << " publish=" << sync_cache.GetPublishCount(root) << "/"
                    << before_field_only_count
                    << " builds=" << sync_mesher.builds << "/"
                    << before_field_only_builds
                    << " root_builds=" << sync_mesher.BuildsFor(root) << "/"
                    << before_field_only_root_builds
                    << " emitter_builds=" << sync_mesher.BuildsFor({1, 0, 1})
                    << " light=" << sync_cache.GetMeshedLightRevision(root)
                    << "/" << chunk->GetLightFieldRevision()
                    << " vertices=" << sync_cache.GetGreedyVertexCount() << "/"
                    << before_field_only_vertices
                    << " geom=" << sync_cache.GetChunkMeshRevision(root) << "/"
                    << sync_cache.GetMeshPublishRevs(root).geom_rev
                    << " active=" << sync_cache.HasInflightMeshBuild(root)
                    << " dirty=" << sync_cache.IsChunkMeshDirty(root)
                    << " field_queue="
                    << sync_cache.GetPublishedLightRefreshPendingCount()
                    << '\n';
        Expect(
            sync_cache.GetPublishedRenderLightBinding(root) ==
                    current_binding &&
                current_binding->Matches(sync_epoch, current_geometry,
                                         *new_light) &&
                current_binding->ShaderWords() == current_words &&
                sync_cache.GetPublishCount(root) == before_field_only_count &&
                sync_mesher.BuildsFor(root) == before_field_only_root_builds &&
                sync_cache.GetMeshedLightRevision(root) ==
                    chunk->GetLightFieldRevision() &&
                sync_cache.GetGreedyVertexCount() == before_field_only_vertices,
            "world/cache light-only update preserves binding and geometry "
            "without remeshing");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
        ProbeCertifiedBinding(sync_gpu_bindings, current_binding);
#endif
      }
      {
        SectionRenderLightBindings retirement_store;
        Expect(retirement_store.BeginWorld(
                   sync_epoch, current_geometry.world_geometry_identity, 1,
                   SectionLightVolume::CellCount, 1),
               "one-slot physical resource retirement fixture initializes");
        auto final_owner = retirement_store.Prepare(
            sync_epoch, current_geometry, current_binding->LightSnapshot());
        Expect(bool(final_owner), "one-slot physical resource acquired");
        const std::weak_ptr<SectionRenderLightBinding> destroyed = final_owner;
        glBindBuffer(GL_TEXTURE_2D, 0); // Deliberate caller GL_INVALID_ENUM.
        final_owner.reset();
        Expect(destroyed.expired() &&
                   !retirement_store.Prepare(sync_epoch, current_geometry,
                                             current_binding->LightSnapshot()),
               "failed final invalidation remains owned until explicit "
               "collection");
        retirement_store.CollectRetired();
        glFinish();
        retirement_store.CollectRetired();
        const auto reused = retirement_store.Prepare(
            sync_epoch, current_geometry, current_binding->LightSnapshot());
        Expect(reused && reused->IsLive(),
               "final lease release retries after GL error without leaking "
               "bounded capacity");
      }
      auto wrong_geometry = *published_geometry;
      ++wrong_geometry.stamps[0].content;
      Expect(
          !gpu_bindings.Prepare(epoch + 1, *published_geometry,
                                *physical_light) &&
              !gpu_bindings.Prepare(epoch, wrong_geometry, *physical_light) &&
              !gpu_bindings.Refresh(binding, epoch + 1, *physical_light),
          "wrong logical world epoch and geometry cannot acquire physical GPU "
          "authority");
      Expect(gpu_bindings.BeginWorld(
                 epoch, published_geometry->world_geometry_identity, 16,
                 8u * SectionLightVolume::CellCount, 8) &&
                 !binding->IsLive() &&
                 binding->ShaderWords() == std::array<uint32_t, 4>{} &&
                 !gpu_bindings.Refresh(binding, epoch, *physical_light),
             "world reset invalidates retained leases even with reused logical "
             "epoch");
      const auto replacement =
          gpu_bindings.Prepare(epoch, *published_geometry, *physical_light);
      Expect(replacement && replacement->IsLive() &&
                 replacement->ShaderWords() != words,
             "new world binding cannot alias a retained predecessor handle");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
      ProbeCertifiedBinding(gpu_bindings, replacement);
#endif
    }
    cache.MarkDirty(root);
    cache.GetCaptureStore().Invalidate(root);
    cache.SetIsLightRepairRemeshFn([](glm::ivec3) { return false; });
    ChunkMeshCaptureAdmissionTestAccess::ReserveOneRepair(cache);
    Expect(!ChunkMeshCaptureAdmissionTestAccess::Acquire(cache, world, registry,
                                                         root),
           "ordinary bright remesh cannot consume the repair reservation");
    Expect(cache.PrioritizeVisibleLightRepairRemesh(root),
           "required geometry debt owns explicit priority repair");
    Expect(ChunkMeshCaptureAdmissionTestAccess::Acquire(cache, world, registry,
                                                        root),
           "priority bright geometry repair can spend one reserved capture "
           "credit");
    cache.GetCaptureStore().Invalidate(root);
    Expect(
        !ChunkMeshCaptureAdmissionTestAccess::Acquire(cache, world, registry,
                                                      root),
        "priority repair cannot spend the same bounded capture credit twice");
  }
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
// Keep the handle probe linked through the physical draws, just as the
// engine keeps its shaders alive. On NVIDIA GLES, destroying the point
// program before linking the Cross program intermittently loses all
// coverage on the next indexed draw, even with the correct VBO and MVP.
static void InitCrossHandleProbe(cutum::UShaderProgram &probe, bool gles)
{
  const std::string version =
      gles ? "#version 300 es\nprecision highp float;\nprecision highp int;\n"
           : "#version 330 core\n";
  const auto vertex =
      version + "layout(location=6) in uvec4 field; flat out uvec4 handle;"
                "uniform float width;void main(){handle=field;"
                "gl_Position=vec4(-1.+(float(gl_InstanceID)+.5)*2./width,0,0,1);"
                "gl_PointSize=1.;}";
  const auto fragment =
      version + "flat in uvec4 handle; layout(location=0) out uvec4 value;"
                "void main(){value=handle;}";
  Expect(probe.CreateFromStrings(vertex, fragment) && probe.IsValid(),
         "Cross handle probe program compiles and links");
}

static void
ProbeCrossGpuHandles(const cutum::CrossGpuBatch &gpu,
                     const std::vector<std::array<uint32_t, 4>> &expected,
                     GLuint program)
{
  GLuint texture = 0, fbo = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI,
               static_cast<GLsizei>(expected.size()), 1, 0, GL_RGBA_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         texture, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "Cross handle integer framebuffer complete");
  glViewport(0, 0, static_cast<GLsizei>(expected.size()), 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glUseProgram(program);
  glUniform1f(glGetUniformLocation(program, "width"), float(expected.size()));
  glBindVertexArray(gpu.vao);
  GLint integer = 0, divisor = 0, stride = 0;
  glGetVertexAttribiv(6, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &integer);
  glGetVertexAttribiv(6, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
  glGetVertexAttribiv(6, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
  Expect(integer && divisor == 1 && stride == sizeof(cutum::CrossInstanceGpu),
         "production Cross VAO transports integer words per instance");
  glDrawArraysInstanced(GL_POINTS, 0, 1, static_cast<GLsizei>(expected.size()));
  std::vector<std::array<uint32_t, 4>> actual(expected.size());
  glReadPixels(0, 0, static_cast<GLsizei>(expected.size()), 1, GL_RGBA_INTEGER,
               GL_UNSIGNED_INT, actual.data());
  Expect(actual == expected,
         "actual Cross instanced draw retains all four artifact handle words");
  glBindVertexArray(0);
  glUseProgram(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &texture);
  Expect(glGetError() == GL_NO_ERROR, "Cross handle probe has no GL errors");
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
static void ProbeCrossPhysicalShader(
    cutum::UCrossGpuBackend &backend, const cutum::CrossGpuBatch &gpu,
    cutum::SectionRenderLightBindings &owner,
    const std::shared_ptr<cutum::SectionRenderLightBinding> &binding,
    size_t index, glm::ivec3 cell, std::array<uint32_t, 4> expected, bool gles,
    bool override_handle = false, bool invalid_handle = false,
    bool physical_light = true)
{
  using namespace cutum;
  std::ifstream file(std::string(CUBATARIUM_SOURCE_DIR) +
                     (gles ? "/shaders/gles/vshader_cross_instanced.glsl"
                           : "/shaders/vshader_cross_instanced.glsl"));
  std::ostringstream contents;
  contents << file.rdbuf();
  Expect(file.good() && !contents.str().empty(),
         "production Cross vertex shader is available");
  const auto compile = [](GLenum type, const std::string &source)
  {
    const auto shader = glCreateShader(type);
    const auto *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
      char log[4096]{};
      glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
      std::cerr << log << '\n';
    }
    Expect(ok != 0, "production Cross physical shader compiles");
    return shader;
  };
  const auto vs =
      compile(GL_VERTEX_SHADER,
              SectionLightBindingTable::ExpandShaderInterface(contents.str()));
  const std::string version =
      gles ? "#version 300 es\nprecision highp float;precision highp int;\n"
           : "#version 330 core\n";
  const auto fs = compile(
      GL_FRAGMENT_SHADER,
      version + "in float vSkyLight;in float vBlockLight;flat in float "
                "vSectionLightValid;"
                "layout(location=0) out uvec4 value;void main(){value=uvec4("
                "uint(round(vSkyLight*15.)),uint(round(vBlockLight*15.)),"
                "uint(vSectionLightValid),1u);}");
  const auto program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  GLint ok = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  Expect(ok != 0, "production Cross physical shader links");
  GLuint texture = 0, fbo = 0;
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, 1, 1, 0, GL_RGBA_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         texture, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "Cross physical integer framebuffer is complete");
  const std::array<uint32_t, 4> clear{};
  glClearBufferuiv(GL_COLOR, 0, clear.data());
  glViewport(0, 0, 1, 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glUseProgram(program);
  // Place the 1x1 sample inside the authored triangle. Its center in the
  // previous symmetric projection lay on the cards' shared diagonals.
  const glm::mat4 matrix = test::cross_material_reference::AuthoredProjection(
      BlockDecorShape::Cross, cell);
  glUniformMatrix4fv(glGetUniformLocation(program, "mvp_matrix"), 1, GL_FALSE,
                     &matrix[0][0]);
  glUniform1i(glGetUniformLocation(program, "uDecorShape"), 0);
  glUniform1i(glGetUniformLocation(program, "uUseSectionLight"),
              physical_light);
  glUniform1i(glGetUniformLocation(program, "uOverrideSectionLightHandle"),
              override_handle || invalid_handle);
  auto words = owner.PrepareDraw(binding);
  Expect(words && owner.Bind(7, 8),
         "Cross physical range prepares exact field");
  if (invalid_handle)
    *words = {};
  glUniform4uiv(glGetUniformLocation(program, "uSectionLightHandle"), 1,
                words->data());
  const auto incarnation = owner.ShaderIncarnation();
  glUniform2uiv(glGetUniformLocation(program, "uSectionLightTableIncarnation"),
                1, incarnation.data());
  glUniform1i(glGetUniformLocation(program, "uSectionLightAtlas"), 7);
  glUniform1i(glGetUniformLocation(program, "uSectionLightBindings"), 8);
  // Distinguish an uncovered sample from a covered one with incorrect light.
  GLuint coverage = 0, covered = 0;
  glGenQueries(1, &coverage);
  glBeginQuery(GL_ANY_SAMPLES_PASSED, coverage);
  const bool drawn = backend.DrawRange(gpu, index, 1);
  glEndQuery(GL_ANY_SAMPLES_PASSED);
  glGetQueryObjectuiv(coverage, GL_QUERY_RESULT, &covered);
  glDeleteQueries(1, &coverage);
  Expect(drawn, "actual Cross range draw accepts the requested instance");
  std::array<uint32_t, 4> actual{};
  glReadPixels(0, 0, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, actual.data());
  if (!covered || actual != expected)
    std::cerr << "Cross physical index=" << index << " cell=" << cell.x
              << ',' << cell.y << ',' << cell.z << " covered=" << covered
              << " shape=" << int(gpu.shape) << " error=" << glGetError()
              << " actual=" << actual[0] << ',' << actual[1]
              << ',' << actual[2] << ',' << actual[3]
              << " expected=" << expected[0] << ',' << expected[1] << ','
              << expected[2] << ',' << expected[3] << '\n';
  Expect(covered != 0, "Cross physical range covers the authored sample");
  Expect(actual == expected,
         "production Cross shader samples canonical sky/block and validity");
  glBindVertexArray(gpu.vao);
  void *offset = nullptr;
  glGetVertexAttribPointerv(3, GL_VERTEX_ATTRIB_ARRAY_POINTER, &offset);
  Expect(offset == nullptr, "Cross range restores instance base after draw");
  glBindVertexArray(0);
  glUseProgram(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &texture);
  glDeleteProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);
  Expect(glGetError() == GL_NO_ERROR, "Cross physical probe has no GL errors");
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
static void
TestCrossPassFailureAtomicity(cutum::UBlockRegistry &registry,
                              const cutum::UBlockDefinitionStorage *definitions,
                              GLuint handle_program)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4, 4, 4}, kTallGrass);
  world.SetBlock({20, 4, 4}, kSolidCross);
  RelightJobSpec spec;
  spec.min_world_y = 0;
  spec.max_world_y = 15;
  const auto physical = UChunkRelightSnapshot::CaptureSections(
                            world, spec, {{0, 0, 0}, {1, 0, 0}})
                            .Compute(registry);
  Expect(physical.inputs_complete && physical.chunks.size() == 2,
         "Cross atomic fixture computes real physical fields");
  for (const auto &data : physical.chunks)
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        data.coord, *data.padded_light, true, true);
  Expect(world.RecordLightCalculation(
             physical, registry.GetDefinitionsCatalogSnapshot()) == 2,
         "Cross atomic fixture installs physical proof");
  const std::array<SectionRenderLightSnapshot, 2> fields{
      *world.CaptureRenderLightSnapshot({0, 0, 0}),
      *world.CaptureRenderLightSnapshot({1, 0, 0})};
  SectionRenderLightBindings owner;
  Expect(owner.BeginWorld(
             23, world.GetChunkManager().GetGeometryInputRevisionIdentity(), 16,
             8u * SectionLightVolume::CellCount, 8),
         "Cross atomic physical resource owner initializes");
  using Weak = std::weak_ptr<SectionRenderLightBinding>;
  const auto make_rows = [&](std::vector<Weak> &weak)
  {
    std::vector<CrossInstanceBatch> result;
    weak.clear();
    for (size_t n = 0; n < fields.size(); ++n)
    {
      auto binding = owner.Prepare(23, fields[n].GeometryInputs(), fields[n]);
      Expect(bool(binding),
             "Cross atomic candidate obtains certified physical lease");
      weak.push_back(binding);
      CrossInstanceBatch batch;
      batch.blockId = n ? kSolidCross : kTallGrass;
      CrossInstanceGpu instance;
      instance.center = glm::vec3(float(n * 16 + 4), 4, 4);
      instance.renderLightHandle = binding->ShaderWords();
      AppendCrossInstance(batch, instance, binding);
      result.push_back(std::move(batch));
    }
    return result;
  };
  const auto expired = [](const std::vector<Weak> &weak)
  {
    return std::all_of(weak.begin(), weak.end(),
                       [](const Weak &w) { return w.expired(); });
  };
  const auto all_live = [](const std::vector<Weak> &weak)
  {
    return std::all_of(weak.begin(), weak.end(),
                       [](const Weak &w) { return !w.expired(); });
  };
  const auto words = [](const std::vector<CrossInstanceBatch> &rows)
  {
    std::vector<std::array<uint32_t, 4>> result;
    for (const auto &row : rows)
      result.push_back(row.instances[0].renderLightHandle);
    return result;
  };
  UCrossGpuBackend backend;
  CrossGpuPassCache pass;
  std::vector<Weak> original_weak;
  auto initial = make_rows(original_weak);
  const auto original_words = words(initial);
  Expect(backend.RefreshPass(pass, initial, 1, 1, 1, 1),
         "Cross atomic initial pass publishes");
  initial.clear();
  const std::array<GLuint, 2> original_buffers{pass.batches[0].instanceVbo,
                                               pass.batches[1].instanceVbo};
  const std::array<GLuint, 2> original_vaos{pass.batches[0].vao,
                                            pass.batches[1].vao};
  const auto unchanged = [&]()
  {
    Expect(pass.batches.size() == 2 && pass.meshRevision == 1 &&
               pass.cullRevision == 1 &&
               pass.batches[0].instanceVbo == original_buffers[0] &&
               pass.batches[1].instanceVbo == original_buffers[1] &&
               pass.batches[0].vao == original_vaos[0] &&
               pass.batches[1].vao == original_vaos[1] &&
               all_live(original_weak),
           "failed Cross publication retains complete predecessor buffers "
           "leases and revisions");
    for (size_t n = 0; n < 2; ++n)
      ProbeCrossGpuHandles(pass.batches[n], {original_words[n]}, handle_program);
  };
  std::vector<Weak> rejected_weak;
  auto rejected = make_rows(rejected_weak);
  glBindBuffer(GL_TEXTURE_2D, 0);
  Expect(!backend.RefreshPass(pass, rejected, 2, 2, 2, 2),
         "Cross caller GL error rejects before publication");
  unchanged();
  CrossGpuBackendDriverTestAccess::Fault late{2};
  CrossGpuBackendDriverTestAccess::Arm(backend, late);
  Expect(!backend.RefreshPass(pass, rejected, 2, 2, 2, 2) && late.calls == 2,
         "actual second Cross transfer error rejects whole staged pass");
  CrossGpuBackendDriverTestAccess::Clear(backend);
  rejected.clear();
  Expect(expired(rejected_weak),
         "failed staged Cross uploads release every candidate field lease");
  unchanged();
  Expect(glGetError() == GL_NO_ERROR,
         "handled Cross transfer failure leaves no latent GL error");
  auto invalid_shape = make_rows(rejected_weak);
  invalid_shape[1].shape = static_cast<BlockDecorShape>(255);
  Expect(!backend.RefreshPass(pass, invalid_shape, 2, 2, 2, 2),
         "invalid later Cross shape cannot publish a valid prefix");
  invalid_shape.clear();
  Expect(expired(rejected_weak),
         "invalid shape rollback releases staged field leases");
  unchanged();
  std::vector<Weak> committed_weak;
  auto recovered = make_rows(committed_weak);
  auto expected = words(recovered);
  Expect(backend.RefreshPass(pass, recovered, 2, 2, 2, 2),
         "same desired Cross revision retries successfully after transfer "
         "failure");
  recovered.clear();
  Expect(expired(original_weak) && all_live(committed_weak),
         "atomic swap releases predecessor ownership and keeps only committed "
         "fields");
  for (size_t n = 0; n < 2; ++n)
    ProbeCrossGpuHandles(pass.batches[n], {expected[n]}, handle_program);
  Expect(CrossGpuBackendDriverTestAccess::Fence(backend) != nullptr,
         "retired Cross scratch owns a fence before reuse");
  std::set<GLuint> buffer_names(original_buffers.begin(),
                                original_buffers.end());
  for (const auto &batch : pass.batches)
    buffer_names.insert(batch.instanceVbo);
  Expect(!backend.RefreshPass(pass, {}, 2, 2, 3, 3),
         "Cross same-revision shortcut cannot bypass live desire validation");
  for (uint64_t revision = 3; revision <= 6; ++revision)
  {
    if (revision == 3 || revision == 4)
      CrossGpuBackendDriverTestAccess::Busy(backend);
    else
      CrossGpuBackendDriverTestAccess::Clear(backend);
    std::vector<Weak> next_weak;
    auto next = make_rows(next_weak);
    expected = words(next);
    Expect(
        backend.RefreshPass(pass, next, revision, revision, revision, revision),
        "Cross publishes each successor even when the previous GPU read is busy");
    next.clear();
    Expect(expired(committed_weak),
           "scratch buffers do not retain obsolete physical ownership");
    committed_weak = std::move(next_weak);
    for (size_t n = 0; n < 2; ++n)
    {
      buffer_names.insert(pass.batches[n].instanceVbo);
      ProbeCrossGpuHandles(pass.batches[n], {expected[n]}, handle_program);
    }
  }
  Expect(buffer_names.size() == 4,
         "two Cross batches reuse only two complete sets of instance buffers");
  const auto retired_fence =
      static_cast<GLsync>(CrossGpuBackendDriverTestAccess::Fence(backend));
  Expect(retired_fence && glIsSync(retired_fence),
         "Cross scratch fence remains owned until reuse or shutdown");
  // Keep page owners alive during the sync query. Their final release can
  // create atlas retirement fences and immediately reuse the deleted address.
  std::vector<std::shared_ptr<SectionRenderLightBinding>> closing_leases;
  for (const auto &batch : pass.batches)
    for (const auto &range : batch.lightRanges)
      closing_leases.push_back(range.binding);
  backend.DestroyAll(pass);
  Expect(!CrossGpuBackendDriverTestAccess::Fence(backend) &&
             !glIsSync(retired_fence),
         "Cross shutdown deletes its scratch fence before releasing page owners");
  closing_leases.clear();
  Expect(expired(committed_weak),
         "Cross shutdown releases committed and scratch field leases");
  for (auto buffer : buffer_names)
    Expect(!glIsBuffer(buffer),
           "Cross shutdown deletes active and scratch instance storage");

  UCrossGpuBackend empty_backend;
  CrossGpuPassCache empty;
  std::vector<Weak> first_weak;
  auto first = make_rows(first_weak);
  CrossGpuBackendDriverTestAccess::Fault first_fault{2};
  CrossGpuBackendDriverTestAccess::Arm(empty_backend, first_fault);
  Expect(
      !empty_backend.RefreshPass(empty, first, 1, 1, 1, 1) &&
          empty.batches.empty() && empty.meshRevision == 0 &&
          empty.cullRevision == 0,
      "failed first Cross publication cannot expose a partially uploaded pass");
  CrossGpuBackendDriverTestAccess::Clear(empty_backend);
  Expect(empty_backend.RefreshPass(empty, first, 1, 1, 1, 1),
         "first Cross publication recovers without changing desired revision");
  first.clear();
  empty_backend.DestroyAll(empty);
  Expect(expired(first_weak) && glGetError() == GL_NO_ERROR,
         "initial Cross failure recovery retires all resources cleanly");

  auto selection_rows = make_rows(first_weak);
  Expect(empty_backend.RefreshPass(empty, selection_rows, 7, 9, 7, 9, {1, 1}),
         "Cross selection initially publishes both ready sections");
  const auto second_words = selection_rows[1].instances[0].renderLightHandle;
  Expect(empty_backend.RefreshPass(empty, {selection_rows[1]}, 7, 9, 7, 9,
                                   {0, 1}) &&
             empty.batches.size() == 1 &&
             empty.instanceSelection == std::vector<uint8_t>({0, 1}) &&
             empty.meshRevision == 7 && empty.cullRevision == 9,
         "readiness loss updates actual Cross selection at unchanged mesh and "
         "cull revisions");
  ProbeCrossGpuHandles(empty.batches[0], {second_words}, handle_program);
  const auto selected_buffer = empty.batches[0].instanceVbo;
  CrossGpuBackendDriverTestAccess::Fault selection_fault{1};
  CrossGpuBackendDriverTestAccess::Arm(empty_backend, selection_fault);
  Expect(empty_backend.RefreshPass(empty, {selection_rows[1]}, 7, 9, 7, 9,
                                   {0, 1}) &&
             selection_fault.calls == 0 &&
             empty.batches[0].instanceVbo == selected_buffer,
         "unchanged exact readiness selection reuses its GPU buffers");
  Expect(!empty_backend.RefreshPass(empty, {selection_rows[0]}, 7, 9, 7, 9,
                                    {1, 0}) &&
             selection_fault.calls == 1 &&
             empty.batches[0].instanceVbo == selected_buffer &&
             empty.instanceSelection == std::vector<uint8_t>({0, 1}),
         "failed Cross readiness replacement retains previous selection "
         "identity atomically for retry");
  CrossGpuBackendDriverTestAccess::Clear(empty_backend);
  ProbeCrossGpuHandles(empty.batches[0], {second_words}, handle_program);
  const auto first_words = selection_rows[0].instances[0].renderLightHandle;
  Expect(empty_backend.RefreshPass(empty, {selection_rows[0]}, 7, 9, 7, 9,
                                   {1, 0}) &&
             empty.instanceSelection == std::vector<uint8_t>({1, 0}),
         "Cross readiness recovers without inventing a geometry revision");
  ProbeCrossGpuHandles(empty.batches[0], {first_words}, handle_program);
  selection_rows.clear();
  empty_backend.DestroyAll(empty);
  Expect(expired(first_weak) && empty.instanceSelection.empty() &&
             glGetError() == GL_NO_ERROR,
         "Cross selection shutdown releases exact source ownership and mask");
}
#endif

static void TestCrossLightArtifactTransport(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, unsigned handle_program = 0,
    bool gles = false)
{
  const bool gpu = handle_program != 0;
  using namespace cutum;
  SectionRenderLightBindings owner;
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  UCrossGpuBackend backend;
  CrossGpuPassCache pass;
#endif
  std::weak_ptr<SectionRenderLightBinding> weak_first, weak_second;
  std::vector<std::array<uint32_t, 4>> expected;
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int x : {4, 5, 20, 21})
      world.SetBlock({x, 4, 4}, kTallGrass);
    world.SetBlock({15, 8, 15}, kTallGrass);
    RelightJobSpec spec;
    spec.min_world_y = 0;
    spec.max_world_y = 15;
    const auto physical = UChunkRelightSnapshot::CaptureSections(
                              world, spec, {{0, 0, 0}, {1, 0, 0}})
                              .Compute(registry);
    Expect(physical.inputs_complete && physical.chunks.size() == 2,
           "Cross fixture computes two real physical fields");
    for (const auto &data : physical.chunks)
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          data.coord, *data.padded_light, true, true);
    Expect(world.RecordLightCalculation(
               physical, registry.GetDefinitionsCatalogSnapshot()) == 2,
           "Cross fixture installs physical field provenance");
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.FrustumCulling = false;
    settings.AsyncMeshing = false;
    cache.SetRenderSettings(settings);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    cache.SetPrepareRenderLightFn(
        [&](uint64_t source, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (gpu)
            return owner.PrepareForWorld(source, geometry, light);
          return std::make_shared<TestRenderLightBinding>(source, geometry,
                                                          light);
        });
    cache.RebuildChunkImmediate(world, registry, {0, 0, 0});
    cache.RebuildChunkImmediate(world, registry, {1, 0, 0});
    cache.UpdateVisibleInstances(Frustum{}, glm::mat4(1), glm::vec3(0));
    auto first = cache.GetPublishedRenderLightBinding({0, 0, 0});
    auto second = cache.GetPublishedRenderLightBinding({1, 0, 0});
    Expect(first && second && first != second,
           "Cross section artifacts own distinct physical leases");
    weak_first = first;
    weak_second = second;
    auto flattened = cache.GetCrossBatches();
    Expect(flattened.size() == 1 && flattened[0].instances.size() == 5 &&
               flattened[0].lightRanges.size() == 2,
           "actual cache flatten retains two source section ranges");
    auto filtered =
        FilterCrossInstances(flattened[0], [](const CrossInstanceGpu &i)
                             { return i.center.x >= 5.0f; });
    Expect(filtered.instances.size() == 4 && filtered.lightRanges.size() == 2,
           "actual Cross filter compacts instances and both source ranges");
    size_t covered = 0;
    for (const auto &range : filtered.lightRanges)
    {
      Expect(range.first == covered && range.count > 0 && range.binding,
             "filtered ranges cover each retained instance exactly once");
      for (size_t n = range.first; n < range.first + range.count; ++n)
      {
        const auto &i = filtered.instances[n];
        const auto binding = i.center.x < 16 ? first : second;
        Expect(range.binding == binding &&
                   i.renderLightHandle == binding->ShaderWords(),
               "flatten/filter words and lease belong to the exact original "
               "artifact");
        expected.push_back(i.renderLightHandle);
      }
      covered += range.count;
    }
    Expect(covered == filtered.instances.size(),
           "filtered lease ranges cover whole GPU input");
    if (gpu)
    {
#if defined(SECTION_LIGHT_BINDING_DRIVER)
      Expect(first->ShaderWords() != second->ShaderWords(),
             "actual GPU owner gives source sections distinguishable handles");
      backend.RefreshPass(pass, {filtered}, 1, 1, 1, 1);
      Expect(pass.batches.size() == 1 &&
                 pass.batches[0].lightRanges.size() == 2,
             "production Cross GPU pass owns both field leases");
      ProbeCrossGpuHandles(pass.batches[0], expected, handle_program);
      // The cache can flatten the two sections in either order. The sample
      // must still exercise a nonzero offset in the published instance VBO.
      size_t probe = filtered.instances.size();
      for (size_t i = 0; i < filtered.instances.size(); ++i)
        if (filtered.instances[i].center == glm::vec3(15, 8, 15))
        {
          Expect(probe == filtered.instances.size(), "unique Cross probe cell");
          probe = i;
        }
      Expect(probe > 0 && probe < filtered.instances.size() &&
                 filtered.instances[probe].renderLightHandle == first->ShaderWords(),
             "Cross boundary cell carries the first lease at a nonzero offset");
      ProbeCrossPhysicalShader(backend, pass.batches[0], owner, first, probe,
                               {15, 8, 15}, {15, 0, 1, 1}, gles);
      ProbeCrossPhysicalShader(backend, pass.batches[0], owner, first, probe,
                               {15, 8, 15}, {0, 0, 0, 1}, gles, true, true);
      const auto buffer = pass.batches[0].instanceVbo;
      const auto words = first->ShaderWords();
      world.SetBlock({16, 8, 16}, kFire);
      const auto changed =
          UChunkRelightSnapshot::CaptureSections(world, spec, {{0, 0, 0}})
              .Compute(registry);
      Expect(changed.inputs_complete && changed.chunks.size() == 1,
             "Cross field-only successor has complete real transport inputs");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          {0, 0, 0}, *changed.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 changed, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "Cross field successor installs canonical proof");
      const auto successor = world.CaptureRenderLightSnapshot({0, 0, 0});
      Expect(
          successor && successor->MatchesGeometry(first->GeometryInputs()) &&
              UnpackBlock(successor->Volume()
                              ->cells[SectionLightVolume::Index(15, 8, 15)]) ==
                  12 &&
              owner.Refresh(first, epoch, *successor) &&
              first->ShaderWords() == words,
          "Cross source changes physical light with the same geometry handle");
      ProbeCrossPhysicalShader(backend, pass.batches[0], owner, first, probe,
                               {15, 8, 15}, {15, 12, 1, 1}, gles);
      SectionRenderLightBindings fallback;
      Expect(fallback.BeginWorld(
                 epoch, first->GeometryInputs().world_geometry_identity, 1,
                 SectionLightVolume::CellCount, 1, true),
             "minimal Cross fallback owner initializes");
      auto fallback_binding =
          fallback.Prepare(epoch, first->GeometryInputs(), *successor);
      Expect(fallback_binding && !fallback.IsResident(fallback_binding),
             "minimal Cross owner requires ordered fallback");
      ProbeCrossPhysicalShader(backend, pass.batches[0], fallback,
                               fallback_binding, probe, {15, 8, 15}, {15, 12, 1, 1},
                               gles, true);
      glBindBuffer(GL_ARRAY_BUFFER, buffer);
      const auto bytes = filtered.instances.size() * sizeof(CrossInstanceGpu);
      const auto *mapped = glMapBufferRange(
          GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(bytes), GL_MAP_READ_BIT);
      Expect(mapped &&
                 std::memcmp(mapped, filtered.instances.data(), bytes) == 0,
             "physical Cross light refresh leaves every actual instance byte "
             "unchanged");
      Expect(glUnmapBuffer(GL_ARRAY_BUFFER) == GL_TRUE &&
                 pass.batches[0].instanceVbo == buffer &&
                 pass.meshRevision == 1 && pass.cullRevision == 1,
             "Cross field refresh preserves geometry buffer and publication "
             "revisions");
      glBindBuffer(GL_ARRAY_BUFFER, 0);
      ProbeCrossGpuHandles(pass.batches[0], expected, handle_program);
#endif
    }
  }
  if (gpu)
  {
#if defined(SECTION_LIGHT_BINDING_DRIVER)
    Expect(!weak_first.expired() && !weak_second.expired(),
           "GPU Cross pass retains source fields after CPU geometry cache and "
           "ranges are destroyed");
    ProbeCrossGpuHandles(pass.batches[0], expected, handle_program);
    backend.DestroyAll(pass);
    Expect(weak_first.expired() && weak_second.expired(),
           "GPU pass destruction releases all Cross field leases");
#endif
  }
  else
    Expect(weak_first.expired() && weak_second.expired(),
           "CPU range owners retire with their geometry artifacts");
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
static void TestMdiLightDrawTable()
{
  using namespace cutum;
  SectionLightDrawTable table;
  std::vector<SectionLightDrawTable::Words> rows{{0x10000001u, 17, 99, 201},
                                                 {0x80000002u, 29, 109, 211},
                                                 {0xf0000003u, 31, 119, 221}};
  const auto original = rows;
  UShaderProgram program;
  std::ifstream file(std::string(CUBATARIUM_SOURCE_DIR) +
                     "/shaders/vshader_greedy.glsl");
  std::ostringstream vertex;
  vertex << file.rdbuf();
  Expect(program.CreateFromStrings(
             vertex.str(),
             "#version 330 core\nflat in uvec4 vSurfaceRenderLightHandle;"
             "layout(location=0) out uvec4 value;"
             "void main(){value=vSurfaceRenderLightHandle;}"),
         "production greedy vertex transports integer MDI light handles");
  GLuint vao = 0, vbo = 0, ebo = 0, color = 0, fbo = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(1, &vbo);
  glGenBuffers(1, &ebo);
  std::vector<GreedyMeshVertex> vertices(18);
  std::vector<uint32_t> indices(18);
  const int corners[] = {0, 1, 2, 0, 2, 3};
  GreedyGpuPassCache cache;
  cache.usesVertexPool = true;
  cache.poolVbo = vbo;
  cache.poolEbo = ebo;
  cache.batches.resize(3);
  for (int n = 0; n < 3; ++n)
  {
    for (int k = 0; k < 6; ++k)
    {
      auto &v = vertices[n * 6 + k];
      v.px =
          -1.f + (n + ((corners[k] == 1 || corners[k] == 2) ? 1 : 0)) * 2.f / 3;
      v.py = corners[k] >= 2 ? 1.f : -1.f;
      indices[n * 6 + k] = k;
    }
    auto &gpu = cache.batches[n];
    gpu.pooled = true;
    gpu.vertexCount = gpu.indexCount = gpu.indexCountGl = 6;
    gpu.vboByteOffset = n * 6 * sizeof(GreedyMeshVertex);
    gpu.eboByteOffset = n * 6 * sizeof(uint32_t);
  }
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(GreedyMeshVertex),
               vertices.data(), GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GreedyMeshVertex),
                        nullptr);
  glEnableVertexAttribArray(0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(uint32_t),
               indices.data(), GL_STATIC_DRAW);
  glGenTextures(1, &color);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, 3, 1, 0, GL_RGBA_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         color, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "MDI light metadata integer target is complete");
  glViewport(0, 0, 3, 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  program.Use();
  program.SetMat4("mvp_matrix", glm::mat4(1));
  UMdiVertexPoolStore store;
  UMdiVertexPoolStore legacy_store(false);
  Expect(!legacy_store.SupportsDrawLightRows(),
         "legacy indirect capability disables base-instance light rows");
  std::vector<DrawElementsIndirectCommand> legacy_commands;
  Expect(legacy_store.BuildIndirectCommandsRange(cache, 0, 3,
                                                 legacy_commands) == 3 &&
             std::all_of(legacy_commands.begin(), legacy_commands.end(),
                         [](const auto &command)
                         { return command.baseInstance == 0; }),
         "legacy indirect producer keeps the reserved command word zero");
  MdiVertexPoolStoreDriverTestAccess::Rebuild(legacy_store, cache);
  std::array<DrawElementsIndirectCommand, 3> legacy_gpu_commands{};
  glBindBuffer(GL_COPY_READ_BUFFER, cache.IndirectCmdsBuffer);
  glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(legacy_gpu_commands),
                     legacy_gpu_commands.data());
  Expect(!cache.IndirectUsesLightRows &&
             std::all_of(legacy_gpu_commands.begin(), legacy_gpu_commands.end(),
                         [](const auto &command)
                         { return command.baseInstance == 0; }),
         "legacy GPU command table keeps reserved base-instance words zero");
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  const auto draw = [&](bool gpu_commands, bool hidden_middle = false)
  {
    Expect(table.BindAttribute(), "MDI exact metadata attribute binds");
    const uint32_t clear[] = {0, 0, 0, 0};
    glClearBufferuiv(GL_COLOR, 0, clear);
    if (gpu_commands)
    {
      MdiVertexPoolStoreDriverTestAccess::Rebuild(store, cache);
      Expect(store.SubmitIndirectCommandsGpuRange(cache, 0, 3),
             "actual GPU-resident command table submits light-indexed MDI");
    }
    else
    {
      std::vector<DrawElementsIndirectCommand> commands;
      const auto count =
          store.BuildIndirectCommandsRange(cache, 0, 3, commands);
      Expect(count == (hidden_middle ? 2u : 3u),
             "actual CPU indirect builder retains visible command count");
      Expect(store.SubmitIndirectCommands(commands),
             "actual CPU-built indirect commands submit light-indexed MDI");
    }
    table.SignalDrawComplete();
    std::array<SectionLightDrawTable::Words, 3> actual{};
    glReadPixels(0, 0, 3, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, actual.data());
    for (int n = 0; n < 3; ++n)
      Expect(
          actual[n] == (hidden_middle && n == 1 ? SectionLightDrawTable::Words{}
                                                : original[n]),
          "MDI light words match exact artifact after filtering and reorder");
    Expect(glGetError() == GL_NO_ERROR,
           "MDI light metadata draw has no GL errors");
  };
  Expect(table.Prepare(rows), "MDI initial metadata uploads");
  const auto uploads = table.UploadCount();
  Expect(table.Prepare(rows) && table.UploadCount() == uploads,
         "unchanged MDI light handles do not upload any buffer");
  draw(false);
  draw(true);
  std::swap(rows[0], rows[2]);
  std::swap(cache.batches[0], cache.batches[2]);
  Expect(table.Prepare(rows), "MDI row reorder publishes matching metadata");
  draw(false);
  draw(true);
  cache.batches[1].drawInstanceCount = 0;
  draw(false, true);
  cache.batches[1].drawInstanceCount = 1;
  const auto buffer = table.Buffer();
  const auto before_failure = table.UploadCount();
  auto wrong_rows = rows;
  wrong_rows[0][0] ^= 1u;
  SectionLightDrawTableTestAccess::FailTransfer(table, true);
  Expect(!table.Prepare(wrong_rows),
         "actual failed metadata transfer is rejected");
  SectionLightDrawTableTestAccess::FailTransfer(table, false);
  Expect(table.Buffer() == buffer && table.UploadCount() == before_failure,
         "failed MDI update keeps predecessor storage and publication");
  draw(false);
  Expect(table.Prepare(rows),
         "matching predecessor remains reusable after failure");
  // Destruction is context-owned, with the same buffers and shaders still live.
  table.Reset();
  Expect(table.Buffer() == 0, "MDI light table resets all context resources");
  UGreedyGpuBackend backend;
  backend.DestroyPass(cache);
  glBindVertexArray(vao);
  SectionLightDrawTable::DisableAttribute();
  program.Unuse();
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &color);
  glDeleteBuffers(1, &vbo);
  glDeleteBuffers(1, &ebo);
  glDeleteVertexArrays(1, &vao);
}

static void TestSurfaceMaterialReference(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool packed)
{
  using namespace cutum;
  static constexpr int width = 32;
  constexpr std::array<uint8_t, 3> texel_rgb{192, 128, 64};
  constexpr std::array<uint8_t, 4> background{17, 31, 47, 255};
  const glm::ivec3 root(-8, -4, 3), origin = root * CHUNK_SIZE;
  const glm::ivec3 saved_floor_cell(-124, -61, 49);
  const int strip_x = saved_floor_cell.x;
  const float floor_y = float(saved_floor_cell.y) + .5f;
  GLint previous_viewport[4]{}, previous_depth_func{};
  GLboolean previous_depth_mask{};
  const bool previous_depth_test = glIsEnabled(GL_DEPTH_TEST);
  const bool previous_dither = glIsEnabled(GL_DITHER);
  glGetIntegerv(GL_VIEWPORT, previous_viewport);
  glGetIntegerv(GL_DEPTH_FUNC, &previous_depth_func);
  glGetBooleanv(GL_DEPTH_WRITEMASK, &previous_depth_mask);

  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (int x = 0; x < CHUNK_SIZE; ++x)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      world.SetBlock({origin.x + x, saved_floor_cell.y, origin.z + z}, kStone);
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto result = UChunkRelightSnapshot::CaptureSections(world, spec, {root}).Compute(registry);
  Expect(result.inputs_complete && result.chunks.size() == 1 &&
             InstallComputedLight(world, result.chunks[0], true, true) &&
             world.RecordLightCalculation(result, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "material reference installs the actual open-sky field certificate");
  const auto field = world.CaptureRenderLightSnapshot(root);
  Expect(field && field->Volume(), "material reference has a canonical padded field");
  // An unobstructed AIR cell above the opaque plane has sky15/block0.
  // This authored expectation is checked before the framebuffer is observed.
  for (int z = 0; z < CHUNK_SIZE; ++z)
    Expect(field->Volume()->cells[SectionLightVolume::Index(
               strip_x - origin.x, saved_floor_cell.y + 1 - origin.y, z)] == 15,
           "material reference independently requires sky15/block0 over its floor");
  SectionRenderLightBindings owner;
  Expect(owner.BeginWorld(57, field->GeometryInputs().world_geometry_identity),
         "material reference initializes real field resources");
  const auto binding = owner.Prepare(57, field->GeometryInputs(), *field);
  Expect(binding && owner.IsResident(binding), "material reference binds the actual field");
  ProbeCertifiedBinding(owner, binding);
  const auto words = owner.PrepareDraw(binding);
  Expect(words.has_value(), "material reference prepares its resident shader handle");

  const std::string directory = std::string(CUBATARIUM_SOURCE_DIR) + "/shaders/";
  UShaderProgram program;
  Expect(program.CreateFromFiles(directory + (packed ? "vshader_packed_greedy.glsl"
                                                    : "vshader_greedy.glsl"),
                                 directory + "fshader_greedy.glsl"),
         "material reference links the production vertex and fragment pair");
  GLuint vao{}, source_buffer{}, texture{}, color{}, depth{}, fbo{};
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(1, &source_buffer);
  if (packed)
  {
    const uint32_t quad[] = {
        uint32_t(strip_x - origin.x) |
            (uint32_t(saved_floor_cell.y - origin.y) << 5u) |
            (16u << 15u) | (1u << 20u) | (4u << 25u),
        0u}; // legacy sky/block are both deliberately zero
    Expect((quad[1] & ((15u << 10u) | (15u << 14u))) == 0,
           "packed material reference source has baked0");
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, source_buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, source_buffer);
  }
  else
  {
    const int corners[]{0, 1, 2, 0, 2, 3};
    std::array<GreedyMeshVertex, 6> vertices{};
    for (size_t n = 0; n < vertices.size(); ++n)
    {
      const int corner = corners[n];
      auto &vertex = vertices[n];
      vertex.px = float(strip_x) + (corner >= 2 ? .5f : -.5f);
      vertex.py = floor_y;
      vertex.pz = float(origin.z) + (corner == 1 || corner == 2 ? 15.5f : -.5f);
      vertex.faceIndex = 4;
      vertex.skyLight = vertex.blockLight = 0;
      vertex.lightPreview = 1;
    }
    glBindBuffer(GL_ARRAY_BUFFER, source_buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STATIC_DRAW);
    const auto attrib = [](GLuint index, GLint size, size_t offset)
    {
      glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, sizeof(GreedyMeshVertex),
                            reinterpret_cast<void *>(offset));
      glEnableVertexAttribArray(index);
    };
    attrib(0, 3, 0);
    attrib(1, 1, offsetof(GreedyMeshVertex, faceIndex));
    attrib(2, 2, offsetof(GreedyMeshVertex, u));
    attrib(3, 1, offsetof(GreedyMeshVertex, skyLight));
    attrib(4, 1, offsetof(GreedyMeshVertex, blockLight));
    attrib(5, 1, offsetof(GreedyMeshVertex, wetness));
    attrib(6, 1, offsetof(GreedyMeshVertex, lightPreview));
  }
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 6, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glGenTextures(1, &color);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glGenTextures(1, &depth);
  glBindTexture(GL_TEXTURE_2D, depth);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, 1, 0,
               GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "material reference color and depth framebuffer is complete");
  glViewport(0, 0, width, 1);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DITHER);
  program.Use();
  glm::mat4 matrix(0.f);
  matrix[2][0] = 2.f / CHUNK_SIZE;
  matrix[0][1] = 2.f;
  matrix[3][0] = -(float(origin.z) + 7.5f) * 2.f / CHUNK_SIZE;
  matrix[3][1] = -float(strip_x) * 2.f;
  matrix[3][3] = 1.f; // clip-z0 independently fixes covered window depth0.5
  program.SetMat4("mvp_matrix", matrix);
  if (packed)
    program.SetIVec3("chunkOrigin", origin);
  program.SetInt("texture0", 0);
  program.SetInt("uSectionLightAtlas", 7);
  program.SetInt("uSectionLightBindings", 8);
  program.SetBool("uUseSurfaceSectionLight", true);
  program.SetBool("uUseSurfaceSectionLightDrawTable", false);
  program.SetInt("uGreedyShaderMode", 0);
  program.SetFloat("uEnvLightDebugMode", 0);
  program.SetFloat("uEnvMinAmbient", 0);
  program.SetFloat("uEnvDayFactor", 1);
  program.SetFloat("uEnvNightFactor", 0);
  program.SetFloat("uEnvSkyLightScale", 1);
  for (const char *uniform : {"uFogEnabled", "uAirFogEnabled", "uUnderwaterFogEnabled",
                              "uEnvWetness", "uEnvPrecipIntensity", "uTextureVariation"})
    program.SetFloat(uniform, 0);
  program.SetFloat("uFluidAlpha", 1);
  program.SetFloat("uLightPreviewOverride", 1);
  program.SetFloat("uLightPreviewFade", 1);
  const auto incarnation = owner.ShaderIncarnation();
  glUniform2uiv(program.GetUniformLocation("uSectionLightTableIncarnation"), 1, incarnation.data());

  // Face4 reverses tile.y but uses v0=0/v1=1 in atlasUVFromWorldPos.
  // With half-texel inset .25, even/odd pixels have V=.625/.375:
  // nearest sampling therefore yields row1/row0, i.e. alpha255/0.
  const auto compare_draw = [&](bool cutout, int pattern, bool wrong_alpha, bool stale)
  {
    std::array<uint8_t, 6 * 2 * 4> texels{};
    for (int row = 0; row < 2; ++row)
      for (int face = 0; face < 6; ++face)
      {
        const size_t index = size_t(row * 6 + face) * 4;
        std::copy(texel_rgb.begin(), texel_rgb.end(), texels.begin() + index);
        texels[index + 3] = pattern == 0 ? 0 : pattern == 1 ? 255 : row * 255;
      }
    Expect(owner.Bind(7, 8), "material reference binds its actual field and table");
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 6, 2, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    const bool alpha_policy = wrong_alpha ? !cutout : cutout;
    program.SetInt("uAlphaCutout", ShouldUseGreedyAlphaCutout(false, false, alpha_policy) ? 1 : 0);
    auto handle = *words;
    if (stale)
      handle[1] ^= 1u;
    glUniform4uiv(program.GetUniformLocation("uSurfaceSectionLightHandle"), 1, handle.data());
    const float clear_color[]{background[0] / 255.f, background[1] / 255.f,
                              background[2] / 255.f, background[3] / 255.f};
    const float clear_depth = 1;
    glClearBufferfv(GL_COLOR, 0, clear_color);
    glClearBufferfv(GL_DEPTH, 0, &clear_depth);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    std::array<uint8_t, width * 4> pixels{};
    std::array<float, width> depths{};
    glReadPixels(0, 0, width, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glReadPixels(0, 0, width, 1, GL_DEPTH_COMPONENT, GL_FLOAT, depths.data());
    size_t mismatches = 0;
    for (int x = 0; x < width; ++x)
    {
      const uint8_t alpha = pattern == 0 ? 0 : pattern == 1 ? 255 : (1 - x % 2) * 255;
      const bool discarded = cutout && alpha == 0;
      const std::array<uint8_t, 4> expected = discarded
          ? background : std::array<uint8_t, 4>{texel_rgb[0], texel_rgb[1], texel_rgb[2], alpha};
      const std::array<uint8_t, 4> actual{pixels[x * 4], pixels[x * 4 + 1],
                                         pixels[x * 4 + 2], pixels[x * 4 + 3]};
      const bool depth_matches = discarded ? depths[x] == 1.f
          : std::abs(depths[x] - .5f) <= 1.f / float((1u << 24u) - 1u);
      const bool mismatch = actual != expected || !depth_matches;
      if (mismatch && !wrong_alpha && !stale && mismatches < 4)
        std::fprintf(stderr,
                     "surface_material_mismatch source=%s material=%s pattern=%d x=%d "
                     "expected_rgba=%d,%d,%d,%d actual_rgba=%d,%d,%d,%d "
                     "expected_depth=%.9g actual_depth=%.9g\n",
                     packed ? "packed" : "cpu", cutout ? "cutout" : "opaque", pattern, x,
                     expected[0], expected[1], expected[2], expected[3],
                     actual[0], actual[1], actual[2], actual[3],
                     discarded ? 1. : .5, double(depths[x]));
      mismatches += mismatch;
    }
    Expect(glGetError() == GL_NO_ERROR, "material reference draw/readback has no GL errors");
    return mismatches;
  };
  for (const bool cutout : {false, true})
  {
    for (int pattern = 0; pattern < 3; ++pattern)
      Expect(compare_draw(cutout, pattern, false, false) == 0,
             "normal physical material RGB, alpha mask and depth match the authored reference");
    Expect(compare_draw(cutout, 1, false, true) == width,
           "stale field handle is detected without changing the reference");
    Expect(compare_draw(cutout, 1, false, false) == 0,
           "restored field handle restores the original normal-color result");
    Expect(compare_draw(cutout, 2, true, false) == width / 2,
           "wrong material alpha policy is detected in the mixed pixel mask");
    Expect(compare_draw(cutout, 2, false, false) == 0,
           "restored alpha policy restores the exact mixed mask and depth");
    std::cout << "surface_material_reference source=" << (packed ? "packed" : "cpu")
              << " material=" << (cutout ? "cutout" : "opaque")
              << " floor_cell=-124,-61,49 baked_sky=0 baked_block=0 canonical_sky=15"
              << " canonical_block=0 gpu_field_cells=8000 pixels=160 mixed_mask=1010"
              << " stale_mismatches=32 alpha_mismatches=16 depth_bits=24 PASS\n";
  }
  program.Unuse();
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteBuffers(1, &source_buffer);
  glDeleteVertexArrays(1, &vao);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &depth);
  glDeleteTextures(1, &color);
  glDeleteTextures(1, &texture);
  glDepthFunc(previous_depth_func);
  glDepthMask(previous_depth_mask);
  if (!previous_depth_test)
    glDisable(GL_DEPTH_TEST);
  if (previous_dither)
    glEnable(GL_DITHER);
  glViewport(previous_viewport[0], previous_viewport[1], previous_viewport[2], previous_viewport[3]);
  Expect(glGetError() == GL_NO_ERROR, "material reference releases its GL objects");
}

static void
TestSurfacePhysicalField(cutum::UBlockRegistry &registry,
                         const cutum::UBlockDefinitionStorage *definitions,
                         bool gles, bool packed, bool distant = false,
                         bool mdi = false)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root =
      distant ? glm::ivec3(-2049, -1, -2050) : glm::ivec3(-1);
  const glm::ivec3 origin = root * 16, center = origin + glm::ivec3(8);
  const glm::ivec3 emitter = origin + glm::ivec3(16, 8, 16);
  world.SetBlock(origin + glm::ivec3(8, 1, 8), kTallGrass);
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto calculate = [&]()
  {
    const auto result =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(result.inputs_complete && result.chunks.size() == 1,
           "surface fixture computes complete physical field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *result.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(
               result, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "surface fixture records real calculation proof");
    return *world.CaptureRenderLightSnapshot(root);
  };
  auto field = calculate();
  SectionRenderLightBindings owner;
  Expect(owner.BeginWorld(19, field.GeometryInputs().world_geometry_identity),
         "surface physical GPU owner initializes");
  auto binding = owner.Prepare(19, field.GeometryInputs(), field);
  auto *draw_owner = &owner;
  Expect(binding && owner.IsResident(binding), "surface field is resident");
  const std::string directory = std::string(CUBATARIUM_SOURCE_DIR) +
                                (gles ? "/shaders/gles/" : "/shaders/");
  UShaderProgram program;
  Expect(
      program.CreateFromFiles(directory + (packed ? "vshader_packed_greedy.glsl"
                                                  : "vshader_greedy.glsl"),
                              directory + "fshader_greedy.glsl"),
      "production surface vertex/fragment pair links");
  GLuint vao = 0, vbo = 0, texture = 0, color = 0, fbo = 0, quads = 0, ebo = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(1, &vbo);
  GreedyGpuPassCache mdi_cache;
  UMdiVertexPoolStore mdi_store;
  UMdiVertexPoolStore legacy_store(false);
  SectionLightDrawTable draw_table;
  if (mdi)
  {
    glGenBuffers(1, &ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    const uint32_t indices[] = {0, 1, 2, 3, 4, 5};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
                 GL_STATIC_DRAW);
    mdi_cache.usesVertexPool = true;
    mdi_cache.poolVbo = vbo;
    mdi_cache.poolEbo = ebo;
    mdi_cache.batches.resize(2);
    auto &batch = mdi_cache.batches[1];
    batch.pooled = true;
    batch.vertexCount = batch.indexCount = batch.indexCountGl = 6;
  }
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  const std::array<uint8_t, 4> white{255, 255, 255, 255};
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               white.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glGenTextures(1, &color);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         color, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "surface reference framebuffer is complete");
  if (packed)
    glGenBuffers(1, &quads);
  glViewport(0, 0, 16, 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  program.Use();
  program.SetInt("texture0", 0);
  // The actual production fragment shader emits the canonical two channels
  // through its normal light-debug output; no test replacement fragment code.
  program.SetFloat("uEnvLightDebugMode", 1);
  program.SetFloat("uLightPreviewOverride", 1);
  program.SetFloat("uLightPreviewFade", 1);
  program.SetFloat("uFluidAlpha", 1);
  const auto draw = [&](int face, int phase, bool physical, bool invalid,
                        bool normal_material = false)
  {
    const int normal = face == 0 || face == 2   ? 2
                       : face == 1 || face == 3 ? 0
                                                : 1;
    const int u = (normal + 1) % 3;
    const int v = (normal + 2) % 3;
    const bool negative = face == 2 || face == 3 || face == 5;
    glm::vec3 pos(center);
    pos[normal] += negative ? .5f : -.5f;
    glm::mat4 matrix(0.f);
    matrix[u][0] = 2.f / 16;
    matrix[v][1] = 2.f;
    matrix[3][0] = -(float(origin[u]) + 7.5f) * 2.f / 16;
    matrix[3][1] = -float(center[v]) * 2.f;
    matrix[3][3] = 1.f;
    program.SetMat4("mvp_matrix", matrix);
    if (packed)
    {
      glm::ivec3 local(8);
      local[u] = 0;
      local[normal] = negative ? 9 : 7;
      const uint32_t words[] = {uint32_t(local.x) | (uint32_t(local.y) << 5) |
                                    (uint32_t(local.z) << 10) | (16u << 15) |
                                    (1u << 20) | (uint32_t(face) << 25),
                                (15u << 10) | (15u << 14)};
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, quads);
      glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(words), words,
                   GL_DYNAMIC_DRAW);
      glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, quads);
      program.SetIVec3("chunkOrigin", origin);
    }
    else
    {
      const int corners[] = {0, 1, 2, 0, 2, 3};
      std::array<GreedyMeshVertex, 6> vertices{};
      for (int n = 0; n < 6; ++n)
      {
        auto p = pos;
        p[u] = float(origin[u]) +
               (corners[n] == 1 || corners[n] == 2 ? 15.5f : -.5f);
        p[v] += corners[n] >= 2 ? .5f : -.5f;
        auto &vertex = vertices[n];
        vertex.px = p.x;
        vertex.py = p.y;
        vertex.pz = p.z;
        vertex.faceIndex = float(face);
        vertex.skyLight = vertex.blockLight =
            1; // deliberately wrong baked data
        vertex.lightPreview = 1;
      }
      glBindBuffer(GL_ARRAY_BUFFER, vbo);
      glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(),
                   GL_DYNAMIC_DRAW);
      const auto attrib = [](GLuint index, GLint size, size_t offset)
      {
        glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE,
                              sizeof(GreedyMeshVertex),
                              reinterpret_cast<void *>(offset));
        glEnableVertexAttribArray(index);
      };
      attrib(0, 3, 0);
      attrib(1, 1, offsetof(GreedyMeshVertex, faceIndex));
      attrib(2, 2, offsetof(GreedyMeshVertex, u));
      attrib(3, 1, offsetof(GreedyMeshVertex, skyLight));
      attrib(4, 1, offsetof(GreedyMeshVertex, blockLight));
      attrib(5, 1, offsetof(GreedyMeshVertex, wetness));
      if (!gles)
        attrib(6, 1, offsetof(GreedyMeshVertex, lightPreview));
    }
    auto handle = draw_owner->PrepareDraw(binding);
    Expect(handle && draw_owner->Bind(7, 8),
           "surface exact field prepares for draw");
    if (invalid)
      *handle = {};
    glUniform4uiv(program.GetUniformLocation("uSurfaceSectionLightHandle"), 1,
                  handle->data());
    const auto incarnation = draw_owner->ShaderIncarnation();
    glUniform2uiv(program.GetUniformLocation("uSectionLightTableIncarnation"),
                  1, incarnation.data());
    program.SetBool("uUseSurfaceSectionLight", physical);
    if (mdi)
    {
      Expect(draw_table.Prepare({{}, *handle}) && draw_table.BindAttribute(),
             "physical surface MDI table prepares nonzero source row");
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    for (unsigned submit = 0; submit < (mdi ? 4u : 1u); ++submit)
    {
      const bool use_draw_table = mdi && submit < 2;
      program.SetBool("uUseSurfaceSectionLightDrawTable", use_draw_table);
      const auto uniform_handle =
          use_draw_table ? SectionLightDrawTable::Words{} : *handle;
      glUniform4uiv(program.GetUniformLocation("uSurfaceSectionLightHandle"), 1,
                    uniform_handle.data());
      GLint atlas_name = 0, table_name = 0;
      if (normal_material)
      {
        const auto scalar = [&](const char *name) {
          GLint value = -1;
          glGetUniformiv(program.GetProgramID(), program.GetUniformLocation(name), &value);
          return value;
        };
        GLint active_program = 0, active_vao = 0, active_fbo = 0, texture_name = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &active_program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &active_vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &active_fbo);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture_name);
        glActiveTexture(GL_TEXTURE7);
        glGetIntegerv(GL_TEXTURE_BINDING_3D, &atlas_name);
        glActiveTexture(GL_TEXTURE8);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &table_name);
        glActiveTexture(GL_TEXTURE0);
        SectionLightDrawTable::Words bound_handle{};
        std::array<uint32_t, 2> bound_incarnation{};
        GLfloat debug_mode = -1.f;
        glGetUniformuiv(program.GetProgramID(), program.GetUniformLocation("uSurfaceSectionLightHandle"), bound_handle.data());
        glGetUniformuiv(program.GetProgramID(), program.GetUniformLocation("uSectionLightTableIncarnation"), bound_incarnation.data());
        glGetUniformfv(program.GetProgramID(), program.GetUniformLocation("uEnvLightDebugMode"), &debug_mode);
        Expect(static_cast<GLuint>(active_program) == program.GetProgramID() &&
                   static_cast<GLuint>(active_vao) == vao && static_cast<GLuint>(active_fbo) == fbo &&
                   static_cast<GLuint>(texture_name) == texture && atlas_name && table_name &&
                   scalar("texture0") == 0 && scalar("uSectionLightAtlas") == 7 &&
                   scalar("uSectionLightBindings") == 8 && scalar("uUseSurfaceSectionLight") == 1 &&
                   scalar("uUseSurfaceSectionLightDrawTable") == int(use_draw_table) &&
                   debug_mode == 0.f && bound_handle == uniform_handle && bound_incarnation == incarnation,
               "actual material draw uses the prepared physical handle and normal shader mode");
        if (use_draw_table)
        {
          GLint row_buffer = 0, enabled = 0, integer = 0, divisor = 0;
          glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &row_buffer);
          glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled);
          glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &integer);
          glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
          Expect(row_buffer && static_cast<GLuint>(row_buffer) == draw_table.Buffer() &&
                     enabled && integer && divisor == 1,
                 "actual MDI vertex array binds the instanced integer field row");
        }
      }
      const float clear[] = {0, 0, 0, 0};
      glClearBufferfv(GL_COLOR, 0, clear);
      if (!mdi)
        glDrawArrays(GL_TRIANGLES, 0, 6);
      else if (submit == 0)
      {
        std::vector<DrawElementsIndirectCommand> commands;
        Expect(mdi_store.BuildIndirectCommandsRange(mdi_cache, 1, 2,
                                                    commands) == 1 &&
                   (!normal_material || commands[0].baseInstance == 1) &&
                   mdi_store.SubmitIndirectCommands(commands),
               "physical surface uses production CPU indirect command at row1");
      }
      else if (submit == 1)
      {
        MdiVertexPoolStoreDriverTestAccess::Rebuild(mdi_store, mdi_cache);
        Expect(mdi_store.SubmitIndirectCommandsGpuRange(mdi_cache, 1, 2),
               "physical surface uses production GPU-resident command at row1");
      }
      else if (submit == 2)
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
      else
      {
        std::vector<DrawElementsIndirectCommand> commands;
        Expect(legacy_store.BuildIndirectCommandsRange(mdi_cache, 1, 2,
                                                       commands) == 1 &&
                   commands[0].baseInstance == 0 &&
                   legacy_store.SubmitIndirectCommands(commands),
               "legacy indirect surface draws exact uniform field with "
               "reserved zero");
      }
      std::array<uint8_t, 64> actual{};
      glReadPixels(0, 0, 16, 1, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
      // Independent source signature for the original phase 1, face 4.
      // Sky 15 contributes .18. Source distance is 24-x; block level is
      // max(0,x-10), with settled strength .9 and ambient floor .005.
      constexpr std::array<uint8_t, 16> material_rgb{
          46, 46, 46, 46, 46, 46, 46, 46, 46, 46, 46, 46, 46, 47, 62, 77};
      for (int x = 0; x < 16; ++x)
      {
        glm::ivec3 cell(center);
        cell[u] = origin[u] + x;
        const int distance = std::abs(cell.x - emitter.x) +
                             std::abs(cell.y - emitter.y) +
                             std::abs(cell.z - emitter.z);
        const int sky = phase == 2 ? 0 : 15;
        // The test catalog's fire emits14; AIR attenuates by1 per axial step.
        const int block = phase == 1 ? std::max(0, 14 - distance) : 0;
        const std::array<uint8_t, 4> expected =
            normal_material ? std::array<uint8_t, 4>{material_rgb[x], material_rgb[x], material_rgb[x], 255}
            : physical && invalid ? std::array<uint8_t, 4>{0, 0, 0, 0}
            : physical ? std::array<uint8_t, 4>{uint8_t(sky * 17),
                                                uint8_t(block * 17), 0, 255}
                       : std::array<uint8_t, 4>{255, 255, 0, 255};
        const std::array<uint8_t, 4> value{actual[x * 4], actual[x * 4 + 1],
                                           actual[x * 4 + 2],
                                           actual[x * 4 + 3]};
        if (value != expected)
          std::cerr << "surface packed=" << packed << " phase=" << phase
                    << " normal_material=" << normal_material << " gles=" << gles << " submit=" << submit
                    << " face=" << face << " cell=" << cell.x << ',' << cell.y
                    << ',' << cell.z << " actual=" << int(value[0]) << ','
                    << int(value[1]) << ',' << int(value[3])
                    << " expected=" << int(expected[0]) << ','
                    << int(expected[1]) << ',' << int(expected[3]) << '\n';
        Expect(
            value == expected,
            "production surface fragment matches independent per-cell light");
      }
      Expect(glGetError() == GL_NO_ERROR,
             "surface physical draw has no GL errors");
      if (normal_material)
      {
        const char *commands[]{"mdi_cpu_command_row1", "mdi_gpu_command_row1",
                               "direct_indexed", "mdi_legacy_reserved_zero"};
        std::cout << "surface_normal_material backend=" << (gles ? "gles" : "desktop")
                  << " command=" << (mdi ? commands[submit] : "direct_arrays")
                  << " atlas=" << atlas_name << " table=" << table_name
                  << " draw_table=" << use_draw_table << " rgba_candidates=16"
                  << " first_rgb=" << int(actual[0]) << " final_rgb="
                  << int(actual[52]) << ',' << int(actual[56]) << ',' << int(actual[60])
                  << " alpha=255 PASS\n";
      }
    }
    if (mdi)
      draw_table.SignalDrawComplete();
  };
  for (int phase = 0; phase < 3; ++phase)
  {
    if (phase == 1)
    {
      const auto previous_words = binding->ShaderWords();
      world.SetBlock(emitter,
                     kFire); // diagonal source, outside seven geometry inputs
      field = calculate();
      Expect(field.MatchesGeometry(binding->GeometryInputs()) &&
                 owner.Refresh(binding, 19, field) &&
                 binding->ShaderWords() == previous_words,
             "surface field changes without geometry or handle replacement");
    }
    else if (phase == 2)
    {
      world.SetBlock(emitter, BLOCK_AIR);
      for (int x = origin.x - 16; x < origin.x + 32; ++x)
        for (int z = origin.z - 16; z < origin.z + 32; ++z)
          world.SetBlock({x, 15, z}, kStone);
      field = calculate();
      binding = owner.Prepare(19, field.GeometryInputs(), field);
      Expect(binding != nullptr,
             "canonical dark surface owns actual zero field");
    }
    for (int face = 0; face < 6; ++face)
      draw(face, phase, true, false);
    if (!packed)
      draw(127, phase, true, false);
    if (phase == 1 && !packed && !distant)
    {
      if (mdi)
        Expect(glMultiDrawElementsIndirect != nullptr,
               "actual desktop normal material profile exposes MDI");
      const bool dither = glIsEnabled(GL_DITHER);
      const bool framebuffer_srgb = !gles && glIsEnabled(GL_FRAMEBUFFER_SRGB);
      glDisable(GL_DITHER);
      if (!gles) glDisable(GL_FRAMEBUFFER_SRGB);
      program.SetFloat("uEnvLightDebugMode", 0);
      program.SetFloat("uEnvSkyLightScale", 1);
      for (const char *uniform : {"uEnvDayFactor", "uEnvNightFactor", "uEnvMinAmbient", "uFogEnabled",
                                  "uAirFogEnabled", "uUnderwaterFogEnabled", "uEnvWetness",
                                  "uEnvPrecipIntensity", "uTextureVariation"})
        program.SetFloat(uniform, 0);
      draw(4, phase, true, false, true);
      program.SetFloat("uEnvLightDebugMode", 1);
      program.SetFloat("uEnvSkyLightScale", 0);
      if (dither) glEnable(GL_DITHER);
      if (framebuffer_srgb) glEnable(GL_FRAMEBUFFER_SRGB);
    }
  }
  draw(4, 2, true, true);
  draw(4, 2, false,
       true); // Flat/baked mode never reads invalid physical handle.
  SectionRenderLightBindings fallback;
  Expect(fallback.BeginWorld(19, field.GeometryInputs().world_geometry_identity,
                             1, SectionLightVolume::CellCount, 1, true),
         "surface minimal-capacity owner initializes");
  binding = fallback.Prepare(19, field.GeometryInputs(), field);
  Expect(binding && !fallback.IsResident(binding),
         "surface minimal-capacity field uses ordered fallback");
  draw_owner = &fallback;
  for (int face = 0; face < 6; ++face)
    draw(face, 2, true, false);
  program.Unuse();
  if (mdi)
  {
    draw_table.Reset();
    UGreedyGpuBackend backend;
    backend.DestroyPass(mdi_cache);
    glDeleteBuffers(1, &ebo);
  }
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (quads)
    glDeleteBuffers(1, &quads);
  glDeleteBuffers(1, &vbo);
  glDeleteVertexArrays(1, &vao);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &color);
  glDeleteTextures(1, &texture);
  if (!gles && !distant && !mdi)
    TestSurfaceMaterialReference(registry, definitions, packed);
}

static void
TestCrossCanonicalDark(cutum::UBlockRegistry &registry,
                       const cutum::UBlockDefinitionStorage *definitions,
                       bool gles)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4, 4, 4}, kTallGrass);
  // Every path around this roof to the sample exceeds the maximum indirect
  // light reach of15cells; no emitter is present. Expected sky/block is0/0.
  for (int x = -16; x < 32; ++x)
    for (int z = -16; z < 32; ++z)
      world.SetBlock({x, 15, z}, kStone);
  RelightJobSpec spec;
  spec.min_world_y = 0;
  spec.max_world_y = 31;
  const auto field =
      UChunkRelightSnapshot::CaptureSections(world, spec, {{0, 0, 0}})
          .Compute(registry);
  Expect(field.inputs_complete && field.chunks.size() == 1 &&
             field.chunks[0]
                     .padded_light->cells[SectionLightVolume::Index(4, 4, 4)] ==
                 0,
         "roofed Cross fixture independently expects canonical zero light");
  world.GetChunkManager().ReplaceComputedSectionLightVolume(
      {0, 0, 0}, *field.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(
             field, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "roofed Cross fixture records completed physical proof");
  const auto light = world.CaptureRenderLightSnapshot({0, 0, 0});
  SectionRenderLightBindings owner;
  auto binding = owner.PrepareForWorld(37, light->GeometryInputs(), *light);
  Expect(bool(binding), "canonical dark Cross source obtains a valid binding");
  CrossInstanceBatch batch;
  batch.blockId = kTallGrass;
  CrossInstanceGpu instance;
  instance.center = {4, 4, 4};
  instance.skyLight = instance.blockLight =
      1; // Deliberately wrong baked values.
  instance.renderLightHandle = binding->ShaderWords();
  AppendCrossInstance(batch, instance, binding);
  UCrossGpuBackend backend;
  CrossGpuPassCache pass;
  Expect(backend.RefreshPass(pass, {batch}, 1, 1, 1, 1),
         "canonical dark Cross geometry publishes");
  ProbeCrossPhysicalShader(backend, pass.batches[0], owner, binding, 0,
                           {4, 4, 4}, {0, 0, 1, 1}, gles);
  ProbeCrossPhysicalShader(backend, pass.batches[0], owner, binding, 0,
                           {4, 4, 4}, {15, 15, 1, 1}, gles, true, true, false);
  backend.DestroyAll(pass);
  cutum::test::cross_material_reference::Run(registry, definitions, kStone, kTallGrass, kFire, gles);
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
static void TestEvictedLightBindingReuse(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 old_coord(-2, -1, 0), new_coord(2, -1, 0);
  const auto old_origin = old_coord * CHUNK_SIZE;
  const auto new_origin = new_coord * CHUNK_SIZE;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(old_origin + glm::ivec3(4), kStone);
  world.SetBlock(new_origin + glm::ivec3(4), kStone);
  world.SetBlock(new_origin + glm::ivec3(8), kFire);

  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  for (const auto coord : {old_coord, new_coord})
  {
    const auto result = UChunkRelightSnapshot::CaptureSections(world, spec, {coord})
                            .Compute(registry);
    Expect(result.inputs_complete && result.chunks.size() == 1 &&
               result.chunks[0].coord == coord && result.chunks[0].padded_light &&
               InstallComputedLight(world, result.chunks[0], true, true) &&
               world.RecordLightCalculation(result, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "eviction fixture computes and certifies each physical field");
  }
  const auto original = world.CaptureRenderLightSnapshot(old_coord);
  const auto successor = world.CaptureRenderLightSnapshot(new_coord);
  Expect(original && successor && original->Volume()->cells != successor->Volume()->cells,
         "eviction fixture has distinct predecessor and successor light values");

  SectionRenderLightBindings resources;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.GpuPackedMeshing = false;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Full;
  cache.SetRenderSettings(settings);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  Expect(resources.BeginWorld(epoch, original->GeometryInputs().world_geometry_identity,
                              1, SectionLightVolume::CellCount, 1),
         "eviction fixture initializes one resident page and binding");
  cache.SetPrepareRenderLightFn(
      [&](uint64_t source_epoch, const SectionGeometryRenderInputs &geometry,
          const SectionRenderLightSnapshot &light) {
        return resources.Prepare(source_epoch, geometry, light);
      });
  cache.RebuildChunkImmediate(world, registry, old_coord);
  Expect(cache.HasDrawableGreedyMesh(old_coord) && cache.GetPublishCount(old_coord) == 1,
         "normal synchronous mesh path publishes the predecessor");

  UGreedyGpuBackend backend;
  GreedyGpuPassCache pass;
  pass.passId = GreedyGpuPassId::Opaque;
  std::vector<GreedyBatchRef> refs;
  cache.AppendGreedyPassBatchRefs(old_coord, false, refs);
  backend.RefreshPassRefs(pass, cache, refs, cache.GetMeshRevision(), cache.GetCullRevision(), 1);
  Expect(pass.batches.size() == 1 &&
             pass.batches.front().renderLightBinding == cache.GetPublishedRenderLightBinding(old_coord) &&
             resources.IsResident(pass.batches.front().renderLightBinding),
         "actual GPU draw cohort holds the published predecessor lease");
  const auto refresh = [&](const std::vector<GreedyBatchRef> &visible) {
    GreedyGpuRefreshTelem stats;
    UGreedyGpuBackend::BindRefreshTelem(&stats);
    backend.RefreshPassRefs(pass, cache, visible, cache.GetMeshRevision(), cache.GetCullRevision(), 1);
    UGreedyGpuBackend::BindRefreshTelem(nullptr);
    return stats.reusedPass;
  };
  const auto originalId = pass.batches.front().poolAllocationId;
  Expect(refresh(refs) && pass.batches.front().poolAllocationId == originalId,
         "unchanged refs reuse the exact resident cohort");
  Expect(!refresh({}) && pass.batches.size() == 1, "hidden resident rows require reconciliation");
  auto different = refs;
  different[0].batchIndex ^= 1;
  // A stale material index must take the ordinary path even with identical epochs.
  Expect(!refresh(different), "changed reference cannot skip publication");
  Expect(pass.batches.size() == 1 && pass.batches.front().renderLightBinding ==
             cache.GetPublishedRenderLightBinding(old_coord), "stale ref retains current physical lease");
  const std::weak_ptr<SectionRenderLightBinding> old_lease = pass.batches.front().renderLightBinding;
  const auto old_words = resources.PrepareDraw(pass.batches.front().renderLightBinding);
  Expect(old_words.has_value(), "predecessor lease prepares a resident draw");

  RenderImageCensus image_names;
  resources.InspectRenderImages(image_names);
  const auto before = image_names.Read();
  constexpr auto logical_bytes = SectionLightVolume::CellCount + 2 * 4 * sizeof(uint32_t);
  const auto have_extent = [](const RenderImageSnapshot &snapshot, GLenum target, GLint format,
                              GLint width, GLint height, GLint depth) {
    return std::any_of(snapshot.images.begin(), snapshot.images.end(), [&](const auto &image) {
      if (image.target != target || image.levels.size() != 1)
        return false;
      const auto &level = image.levels.front();
      return level.format == format && level.width == width &&
             level.height == height && level.depth == depth;
    });
  };
  const auto matches_budget = [&](const RenderImageSnapshot &snapshot) {
    constexpr int width = SectionLightVolume::Width;
    return snapshot.contextAvailable && !snapshot.failedQueries && snapshot.images.size() == 2 &&
           snapshot.logicalBytes == logical_bytes &&
           have_extent(snapshot, GL_TEXTURE_3D, GL_R8UI, width, width, width) &&
           have_extent(snapshot, GL_TEXTURE_2D, GL_RGBA32UI, 2, 1, 1);
  };
  Expect(matches_budget(before),
         "actual one-page atlas and metadata image match the configured budget");
  CertifiedBindingReadback readback(3);
  readback.Submit(resources, *old_words, old_origin, 0);
  cache.RemoveChunk(old_coord);
  const auto acquire_successor = [&]() {
    return resources.Prepare(epoch, successor->GeometryInputs(), *successor);
  };
  Expect(!cache.HasDrawableGreedyMesh(old_coord) && !cache.GetPublishedRenderLightBinding(old_coord) &&
             resources.IsResident(pass.batches.front().renderLightBinding) && !acquire_successor(),
         "eviction removes the cache publication while the draw lease still owns the only page");
  backend.DestroyPass(pass);
  Expect(old_lease.expired() && !acquire_successor(),
         "last draw release retires the page before the caller collects its GPU fence");
  // Wait for completion after releasing the lease and defer all readbacks
  // until the exact slot has been reused.
  glFinish();
  resources.CollectRetired();
  cache.RebuildChunkImmediate(world, registry, new_coord);
  const auto current = cache.GetPublishedRenderLightBinding(new_coord);
  Expect(cache.HasDrawableGreedyMesh(new_coord) && cache.GetPublishCount(new_coord) == 1 &&
             resources.IsResident(current),
         "normal mesh publication reuses the released page once its fence completes");
  const auto new_words = resources.PrepareDraw(current);
  Expect(new_words && (*new_words)[0] == (*old_words)[0] &&
             (*new_words)[1] == (*old_words)[1] + 1 &&
             (*new_words)[2] == (*old_words)[2] && (*new_words)[3] == (*old_words)[3],
         "same atlas and binding slot is reused with a new generation");
  // Probe the old words at the successor origin to test generation rejection.
  readback.Submit(resources, *old_words, new_origin, 1);
  readback.Submit(resources, *new_words, new_origin, 2);
  const auto previous_pixels = readback.Read(0);
  const auto stale_pixels = readback.Read(1);
  const auto current_pixels = readback.Read(2);
  const auto &old_cells = original->Volume()->cells;
  const auto &new_cells = successor->Volume()->cells;
  Expect(std::equal(previous_pixels.begin(), previous_pixels.end(), old_cells.begin()) &&
             std::all_of(stale_pixels.begin(), stale_pixels.end(), [](uint32_t value) { return value == 256; }) &&
             std::equal(current_pixels.begin(), current_pixels.end(), new_cells.begin()),
         "queued predecessor samples survive reuse, stale words are rejected, and new words read the successor");
  const auto after = image_names.Read();
  Expect(matches_budget(after) &&
             std::equal(before.images.begin(), before.images.end(), after.images.begin(),
                        [](const auto &a, const auto &b) {
                          return a.name == b.name && a.logicalBytes == b.logicalBytes;
                        }),
         "reclamation and reuse keep the original driver images and logical allocation");
  GreedyGpuPassCache transparent;
  transparent.passId = GreedyGpuPassId::Transparent;
  GreedyMeshBatch water;
  water.Transparent = true;
  water.vertices.resize(3);
  water.indices = {0, 1, 2};
  water.renderLightBinding = current;
  backend.RefreshPass(transparent, {water}, 1, 1, 1);
  auto &pool = transparent.VertexPool;
  const auto vbo = pool.VertexBuffer(), ebo = pool.IndexBuffer();
  const auto bytes = pool.CapacityBytes();
  const auto id = transparent.batches.at(0).poolAllocationId;
  const auto owners = current.use_count();
  pool.SignalDrawComplete();
  backend.ClearPass(transparent);
  backend.ClearPass(transparent);
  Expect(transparent.batches.empty() && !transparent.usesVertexPool &&
             !transparent.IndirectCullReady && current.use_count() == owners - 1 &&
             pool.CapacityBytes() == bytes && glIsBuffer(vbo) && glIsBuffer(ebo),
         "empty transparent pass releases old draw and binding but keeps the stores");
  glFinish();
  pool.BeginUploadFrame();
  backend.RefreshPass(transparent, {water}, 1, 1, 1);
  Expect(transparent.batches.size() == 1 && pool.VertexBuffer() == vbo && pool.IndexBuffer() == ebo &&
             transparent.batches.front().poolAllocationId != id && !pool.ConsumeDoubleFreeN() &&
             pool.DebugLiveFreeRetiredDisjoint() && current.use_count() == owners,
         "returning water reuses safe storage with a fresh allocation and binding");
  backend.DestroyPass(transparent);
  Expect(!glIsBuffer(vbo) && !glIsBuffer(ebo) && !pool.CapacityBytes(),
         "final destruction still deletes the retained transparent pool");
  std::cout << "section_light_binding_eviction_driver_test: PASS slot=" << (*new_words)[0]
            << " old_generation=" << (*old_words)[1] << " new_generation=" << (*new_words)[1]
            << " old_cells=" << old_cells.size() << " stale_cells=" << stale_pixels.size()
            << " new_cells=" << new_cells.size() << " logical_image_bytes=" << logical_bytes << '\n';
}

static void
TestOrderedFieldBindings(cutum::UBlockRegistry &registry,
                         const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4, 4, 4}, kStone);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  std::vector<glm::ivec3> targets;
  for (int x = 0; x < 7; ++x)
    targets.push_back({x, 0, 0});
  RelightJobSpec spec;
  spec.min_world_y = 0;
  spec.max_world_y = 15;
  spec.include_known_air_outputs = true;
  const auto initial =
      UChunkRelightSnapshot::CaptureSections(world, spec, targets)
          .Compute(registry);
  Expect(initial.inputs_complete && initial.chunks.size() == targets.size(),
         "ordered resource fixture computes all requested physical fields");
  for (const auto &output : initial.chunks)
  {
    Expect(bool(output.padded_light), "computed field retains its padded volume");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        output.coord, *output.padded_light, true, true);
  }
  Expect(world.RecordLightCalculation(initial, catalog) == targets.size(),
         "ordered resource fixture has seven actual certified physical fields");
  const auto root = world.CaptureRenderLightSnapshot({0, 0, 0});
  Expect(bool(root), "root physical field is available");
  constexpr uint64_t epoch = 17;
  SectionRenderLightBindings owner;
  Expect(!owner.BeginWorld(0, root->GeometryInputs().world_geometry_identity),
         "zero source epoch cannot initialize physical resource authority");
  Expect(owner.BeginWorld(epoch, root->GeometryInputs().world_geometry_identity,
                          8, 8u * SectionLightVolume::CellCount, 8, true),
         "bounded physical owner reserves ordered fallback inside eight pages");
  std::vector<std::shared_ptr<SectionRenderLightBinding>> bindings;
  for (auto coord : targets)
  {
    const auto field = world.CaptureRenderLightSnapshot(coord);
    Expect(bool(field), "each requested physical field is computed");
    auto binding = owner.Prepare(epoch, field->GeometryInputs(), *field);
    Expect(binding && binding->IsLive() && owner.IsResident(binding),
           "all seven permanent page/table slots are genuinely occupied");
    bindings.push_back(std::move(binding));
  }
  const auto original_words = bindings[0]->ShaderWords();
  world.SetBlock({16, 8, 16}, kFire);
  const auto changed =
      UChunkRelightSnapshot::CaptureSections(world, spec, {{0, 0, 0}})
          .Compute(registry);
  Expect(changed.inputs_complete && changed.chunks.size() == 1 &&
             bool(changed.chunks[0].padded_light),
         "diagonal emitter computes a complete successor field");
  world.GetChunkManager().ReplaceComputedSectionLightVolume(
      changed.chunks[0].coord, *changed.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(changed, catalog) == 1,
         "diagonal emitter installs new physical light without root geometry "
         "edit");
  const auto updated = world.CaptureRenderLightSnapshot({0, 0, 0});
  Expect(
      updated && updated->MatchesGeometry(bindings[0]->GeometryInputs()) &&
          updated->FieldRevision() != root->FieldRevision(),
      "field-only successor is compatible and has changed physical revision");
  {
    SectionRenderLightBindings isolated;
    Expect(glGetError() == GL_NO_ERROR, "clean context before injecting caller errors");
    glBindBuffer(GL_TEXTURE_2D, 0); // Deliberate GL_INVALID_ENUM, no state change.
    auto first = isolated.PrepareForWorld(epoch, root->GeometryInputs(), *root);
    Expect(first && isolated.IsResident(first) && glGetError() == GL_NO_ERROR,
           "a caller error cannot suppress first physical light publication");
    const auto words = first->ShaderWords();
    glBindBuffer(GL_TEXTURE_2D, 0);
    Expect(isolated.Refresh(first, epoch, *updated) && isolated.IsResident(first) &&
               first->ShaderWords() == words && glGetError() == GL_NO_ERROR,
           "a caller error cannot block an in-place field refresh");
    ProbeCertifiedBinding(isolated, first);
    glBindBuffer(GL_TEXTURE_2D, 0);
    auto next = isolated.Prepare(epoch, bindings[1]->GeometryInputs(),
                                 bindings[1]->LightSnapshot());
    Expect(next && isolated.IsResident(next) && glGetError() == GL_NO_ERROR,
           "caller errors are isolated on later preparations too");
    ProbeCertifiedBinding(isolated, next);

    // Rebuilding a section can temporarily leave its successor without
    // a field. The Cross and packed predecessors still own their own light.
    const auto previous = first->LightSnapshot().FieldRevision();
    const auto missing = PrepareRetainedSectionLightDraw(isolated, first, std::nullopt);
    const auto unrelated = PrepareRetainedSectionLightDraw(
        isolated, first, next->LightSnapshot());
    Expect(missing && unrelated && *missing == words && *unrelated == words &&
               first->LightSnapshot().FieldRevision() == previous,
           "draw the certified predecessor while successor light is unavailable");
    ProbeCertifiedBinding(isolated, first);
    Expect(!PrepareRetainedSectionLightDraw(owner, first, updated),
           "a different owner cannot draw the retained lease");
    isolated.Reset();
    Expect(!PrepareRetainedSectionLightDraw(isolated, first, std::nullopt),
           "reset still revokes a retained lease");
  }
  Expect(owner.Refresh(bindings[0], epoch, *updated) && bindings[0]->IsLive() &&
             !owner.IsResident(bindings[0]) &&
             bindings[0]->ShaderWords() == original_words,
         "full atlas field refresh defers sampling without changing geometry "
         "handles");
  ProbeCertifiedBinding(owner, bindings[0]);
  for (size_t n = 1; n < bindings.size(); ++n)
    ProbeCertifiedBinding(owner, bindings[n]);
  owner.CollectRetired();
  Expect(
      owner.PrepareDraw(bindings[0]).has_value() &&
          owner.IsResident(bindings[0]) &&
          bindings[0]->ShaderWords() == original_words,
      "retired page recovery promotes field without geometry handle rewrite");
  ProbeCertifiedBinding(owner, bindings[0]);
  SectionRenderLightBindings minimum;
  Expect(minimum.BeginWorld(epoch,
                            root->GeometryInputs().world_geometry_identity, 1,
                            SectionLightVolume::CellCount, 1, true),
         "single-page physical owner initializes ordered-only budget");
  auto deferred = minimum.Prepare(epoch, updated->GeometryInputs(), *updated);
  Expect(deferred && deferred->IsLive() && !minimum.IsResident(deferred) &&
             deferred->ShaderWords() == std::array<uint32_t, 4>{},
         "metadata/page exhaustion retains certified source for explicit "
         "ordered draw");
  ProbeCertifiedBinding(minimum, deferred);
  auto other = minimum.Prepare(epoch, bindings[1]->GeometryInputs(),
                               bindings[1]->LightSnapshot());
  Expect(other && other->IsLive(),
         "second geometry artifact needs no additional GPU slot");
  ProbeCertifiedBinding(minimum, other);
  ProbeCertifiedBinding(minimum, deferred);
  Expect(!minimum.Prepare(epoch + 1, updated->GeometryInputs(), *updated) &&
             !minimum.Refresh(deferred, epoch + 1, *updated),
         "capacity fallback cannot bypass source epoch proof");
  minimum.Reset();
  Expect(!deferred->IsLive() && !other->IsLive() &&
             !minimum.PrepareDraw(deferred),
         "world reset invalidates CPU-backed fallback leases too");
}
#endif

static void TestWorldDemandIsolation()
{
  using namespace cutum;
  UChunkMeshCache first_world;
  UChunkMeshCache second_world;
  const glm::ivec3 coord(1, -3, 4);
  auto &first = first_world.GetRenderDemandStore();
  auto &second = second_world.GetRenderDemandStore();
  first.NoteDemand(coord, 7, 11, 0, 1.0, 1, 1);
  Expect(!second.Find(coord), "another world must not inherit section demand");
  second.NoteDemand(coord, 17, 19, 0, 1.0, 1, 1);
  first.NoteLightCalculationSettled(coord, 1, 1, 11, 7);
  Expect(!second.Find(coord)->has_settled_light,
         "another world's lighting proof must remain independent");
  Expect(first.Find(coord)->desired_geom_rev == 7,
         "identical coordinates and generation counters stay world-local");
  second.Clear();
  Expect(first.Find(coord) && first.Find(coord)->desired_light_rev == 11,
         "loading or clearing another world preserves the first world's work");
}

} // namespace

#include "Test/CatalogMeshQueueOwners.h"
#include "Test/RunningMeshCatalogJoinFixture.h"
#include "Test/RunningMeshRenderLightCatalogFixture.h"

static void TestCatalogPublicationRoots(const char *report_path,bool gpu)
{
  using namespace cutum;using Json=nlohmann::json;
  using Proof=SectionNoSurfaceProof;
  static_assert(sizeof(Proof)==sizeof(SectionGeometryRenderInputs));
  const auto baseline=Proof::Owners();
  Expect(baseline.Current() && !baseline.slots,"clean proof ownership baseline");
  struct Epoch {
    UBlockWorld world;UChunkMeshCache cache;SectionRenderLightBindings resources;
    std::unique_ptr<MeshBuildResult> returned;
    std::shared_ptr<const SectionNoSurfaceProof> no_surface;
    std::weak_ptr<const BlockDefinitionCatalog> old;
  } first,second;
  auto definitions=MakeDefinitions();UBlockRegistry registry(nullptr,definitions);
  const auto publish=[&](char tag){
    auto catalog=definitions->GetCatalogSnapshot();auto by_id=catalog->ById;auto names=catalog->NameToId;
    by_id.at(kStone).DisplayName=std::string(32768,tag);
    definitions->ReplaceAll(std::move(by_id),std::move(names));
  };
  const auto build=[&](Epoch &epoch,char tag){
    publish(tag);epoch.old=definitions->GetCatalogSnapshot();
    auto &world=epoch.world;auto &cache=epoch.cache;
    world.SetFluidDefinitions(definitions.get());world.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
    const glm::ivec3 root(0);world.SetBlock({4,4,4},kStone);
    RelightJobSpec spec;spec.min_world_y=world.GetVerticalProfile().MinY;spec.max_world_y=world.GetVerticalProfile().MaxY;
    auto result=UChunkRelightSnapshot::CaptureSections(world,spec,{root}).Compute(registry);
    Expect(result.inputs_complete && result.chunks.size()==1 && result.content_certificate,"catalog roots use real solver-created certificate");
    world.GetChunkManager().GetChunk(root)->ReplaceComputedLightVolume(*result.chunks[0].padded_light,true,true);
    Expect(world.RecordLightCalculation(result,definitions->GetCatalogSnapshot())==1,"catalog roots install real two-domain field proof");
    auto source=world.CaptureRenderLightSnapshot(root);Expect(bool(source),"catalog roots capture real certified field");
    if(gpu)Expect(epoch.resources.BeginWorld(cache.GetCaptureStore().WorldEpoch(),source->GeometryInputs().world_geometry_identity,16,8u*SectionLightVolume::CellCount,8),"catalog roots initialize real GL binding store");
    cache.SetPrepareRenderLightFn([&epoch,gpu](uint64_t version,const SectionGeometryRenderInputs &geometry,const SectionRenderLightSnapshot &light)->std::shared_ptr<SectionRenderLightBinding>{
      if(gpu)return epoch.resources.Prepare(version,geometry,light);
      return std::make_shared<TestRenderLightBinding>(version,geometry,light);
    });
    auto settings=MakeFrustumMeshSettings();settings.AsyncMeshing=false;settings.FrustumCulling=false;cache.SetRenderSettings(settings);
    cache.RebuildChunkImmediate(world,registry,root);
    auto geometry=cache.GetPublishedGeometryRenderInputs(root);auto binding=cache.GetPublishedRenderLightBinding(root);
    Expect(geometry && geometry->catalog==definitions->GetCatalogSnapshot() && binding && binding->IsLive(),"real CPU mesh publication retains catalog in geometry and field binding");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
    if(gpu)ProbeCertifiedBinding(epoch.resources,binding);
#endif
    auto snapshot=ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache,world,root);
    UAsyncMeshBuilder builder(1);Expect(builder.Enqueue(snapshot,registry) && builder.WaitIdleFor(std::chrono::seconds(10)),"actual worker returns catalog-bearing mesh result");
    auto completed=builder.DrainCompleted(1);Expect(completed.size()==1 && completed[0].InputCatalog,"returned mesh result owns immutable input catalog");
    epoch.returned=std::make_unique<MeshBuildResult>(std::move(completed[0]));
    auto stored=cache.GetCaptureStore().CaptureAndStore(world,root,cache.GetChunkMeshRevision(root));
    Expect(bool(stored),"actual capture cache owns its snapshot");
    world.GetChunkManager().EnsureChunk({2,0,0});
    auto proof=UGreedyMesher::CaptureNoSurface(world,{2,0,0},registry,definitions->GetCatalogSnapshot());
    Expect(bool(proof),"actual mesher creates no-surface proof with owned geometry catalog");
    epoch.no_surface=std::make_shared<SectionNoSurfaceProof>(std::move(*proof));
  };
  build(first,'a');build(second,'b');publish('c');UBlockDefinitionStorage::ReleaseThreadReads();
  auto current=definitions->GetCatalogSnapshot();
  Expect(!first.old.expired() && !second.old.expired(),"distinct old payloads remain after actual current publication replacement");
  const auto visit=[&](CatalogPublicationRootInspector &out,Epoch &epoch){epoch.world.InspectCatalogRoots(out);epoch.cache.InspectCatalogRoots(out);out.MeshResult(*epoch.returned);out.NoSurface(epoch.no_surface);};
  CatalogPublicationRootInspector observer;observer.BlockCatalog(current);visit(observer,first);visit(observer,second);
  CatalogRuntimeDomain joined_resources;joined_resources.BlockStorage(definitions);joined_resources.BlockCatalog(current);
  visit(joined_resources,first);visit(joined_resources,second);
  const auto joined_bytes=joined_resources.Catalogs().known_storage_bytes;
  for(int i=0;i<64;++i){joined_resources.BlockStorage(definitions);visit(joined_resources,second);visit(joined_resources,first);}
  Expect(joined_resources.Supported() && joined_resources.Catalogs().Objects(CatalogObjectKind::Blocks)==3 &&
      joined_resources.Catalogs().Objects(CatalogObjectKind::BlockStorage)==1 && joined_resources.Catalogs().known_storage_bytes==joined_bytes,
      "one resource/publication identity set joins current storage with two real old field/mesh/returned catalogs and64 aliases");
  const auto union_census=observer.Catalogs();
  Expect(union_census.Objects(CatalogObjectKind::Blocks)==3 && union_census.text_bytes>=3*32769 && !union_census.overflow,"publication graph finds current plus two independent old catalog payloads and authored name capacities");
  Expect(observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Certificate)==2 && observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Binding)==2 && observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Mesh)==2,"real result/certificate/binding nodes counted once");
  Expect(observer.Counts.Nodes(CatalogPublicationRootInspector::Node::NoSurface)==2,"both returned mesher-created proof catalog owners included");
  CatalogPublicationRootInspector fields,caches,omitted,aliases;
  fields.BlockCatalog(current);first.world.InspectCatalogRoots(fields);second.world.InspectCatalogRoots(fields);
  caches.BlockCatalog(current);first.cache.InspectCatalogRoots(caches);second.cache.InspectCatalogRoots(caches);
  omitted.BlockCatalog(current);
  Expect(fields.Catalogs().Objects(CatalogObjectKind::Blocks)==3 && caches.Catalogs().Objects(CatalogObjectKind::Blocks)==3 && omitted.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"field and published mesh owners independently retain both old versions;omitted-root control misses them");
  for(int i=0;i<64;++i){visit(aliases,second);aliases.BlockCatalog(current);visit(aliases,first);}
  Expect(aliases.Catalogs().known_storage_bytes==union_census.known_storage_bytes && aliases.Catalogs().shared_owners==union_census.shared_owners && aliases.Catalogs().objects==union_census.objects,"64 alias/permuted root traversals deduplicate all catalog payloads and controls");
  auto escaped_field=first.world.GetChunkManager().GetSectionLightField({0,0,0});
  auto escaped_context=first.world.GetRecordedLightInputContext({0,0,0},LightDomain::Sky);
  auto escaped_binding=first.cache.GetPublishedRenderLightBinding({0,0,0});
  SectionGeometryRenderInputs invalid;invalid.catalog=escaped_context->input_catalog;
  CatalogMeshSources sources;
  sources.Geometry(invalid);
  sources.Cache(first.cache);
  sources.Cache(second.cache);
  sources.Cache(first.cache);
  Expect(sources.ExtraProofs()==2,"returned mesher proofs counted without manual registration");
  const auto limits=UPipelineAdmission::Get().ReadReservations();
  CatalogOwnerSourceDomain domain;
  Expect(sources.Bind(domain,limits) && sources.caches==2 && sources.captures==2 &&
         sources.geometry==3 && sources.cache_leases==2 && domain.no_surface_proofs==2 &&
         domain.awaiting_results==64 && CatalogMeshSources::AwaitingBytes==32u*1024u*1024u &&
         domain.capture_snapshots==1024 && domain.pending_gpu==limits.gpu_pending_limit/CatalogMeshSources::PacketMinimum,
         "two cache bounds share one GPU budget and include invalid geometry and returned proofs");
  auto denied=limits;
  denied.gpu_pending_limit=0;
  denied.gpu_pending_bytes=1;
  CatalogMeshSources overflow;
  overflow.geometry=SIZE_MAX;
  overflow.memo_inputs=1;
  Expect(!sources.Bind(domain,denied) && !overflow.Bind(domain,limits) &&
         domain.capture_snapshots==1024,"over-cap and overflowing projections cannot replace the prior domain");
  CatalogPublicationRootInspector invalid_observer;invalid_observer.Geometry(invalid);
  Expect(!invalid.valid && invalid_observer.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"invalid geometry still has an owning catalog slot");invalid={};
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  GreedyGpuPassCache greedy_metadata;CrossGpuPassCache cross_metadata;
  greedy_metadata.batches.resize(1);cross_metadata.batches.resize(1);
  greedy_metadata.batches[0].renderLightBinding=second.cache.GetPublishedRenderLightBinding({0,0,0});
  cross_metadata.batches[0].lightRanges.push_back({0,1,greedy_metadata.batches[0].renderLightBinding});
  sources.BackendRoots(greedy_metadata);
  sources.BackendRoots(cross_metadata);
  CatalogMeshSources reversed;
  reversed.BackendRoots(cross_metadata);
  reversed.BackendRoots(greedy_metadata);
  reversed.Cache(second.cache);
  Expect(sources.Bind(domain,limits) && domain.binding_leases==2 && !domain.backend_leases &&
         reversed.valid && reversed.cache_leases==1 && !reversed.backend_leases,
         "Greedy and Cross metadata aliases are independent of traversal order");
  CatalogPublicationRootInspector metadata;greedy_metadata.InspectCatalogRoots(metadata);cross_metadata.InspectCatalogRoots(metadata);
  Expect(metadata.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"actual backend metadata types deduplicate shared binding catalog");
#endif
  {
    auto alias=first.no_surface;
    Expect(sources.ExtraProofs()==2,"shared aliases do not copy geometry");
    CatalogMeshSources installed;
    installed.NoSurface(alias);
    installed.NoSurface(first.no_surface);
    Expect(installed.proofs==1 && installed.ExtraProofs()==1,"installed alias subtracted once");
    installed.memo_proofs=2;
    Expect(!installed.Bind(domain,limits),"impossible covered count rejects");
    struct Unwind {};
    try
    {
      Proof copy=*alias;
      Proof moved=std::move(copy);
      Expect(Proof::Owners().slots==3,"move transfers a single owning proof");
      copy=*second.no_surface;
      Expect(Proof::Owners().slots==4,"copy assignment into moved-from proof");
      moved=std::move(copy);
      Expect(Proof::Owners().slots==3,"move assignment retires prior proof");
      moved=*alias;
      Expect(Proof::Owners().slots==3,"copy replacement preserves live count");
      throw Unwind{};
    }
    catch (const Unwind &) {}
    Expect(Proof::Owners().slots==2 && !sources.Bind(domain,limits) &&
           domain.no_surface_proofs==2,"same count after unwind requires a new projection");
  }
  std::function<size_t()> callback=[proof=*first.no_surface]{
    CatalogPublicationRootInspector held;
    proof.InspectCatalogRoots(held);
    return held.Counts.catalog_handles;
  };
  CatalogMeshSources callback_sources;
  CatalogOwnerSourceDomain callback_domain;
  Expect(callback_sources.Bind(callback_domain,limits) && callback_domain.no_surface_proofs==3 &&
         callback()==1,"callback owns an independent by-value proof");
  for(auto *epoch:{&first,&second}){epoch->cache.RemoveChunk({0,0,0});epoch->cache.GetCaptureStore().InvalidateAll();epoch->returned.reset();epoch->no_surface.reset();epoch->world.Clear();epoch->resources.Reset();}
  UBlockDefinitionStorage::ReleaseThreadReads();
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  Expect(!second.old.expired(),"backend metadata retains catalog after source cache removal and resource reset");
  CatalogMeshSources after_reset;
  after_reset.BackendRoots(greedy_metadata);
  after_reset.BackendRoots(cross_metadata);
  Expect(after_reset.valid && after_reset.references==2 && after_reset.backend_leases==1,
         "backend still owns one lease after reset");
  greedy_metadata.batches.clear();Expect(!second.old.expired(),"cross metadata independently owns invalid or CPU lease");
  cross_metadata.batches.clear();
#endif
  Expect(second.old.expired() && !first.old.expired(),"collectors retain no strong payload after real owner removal;escaped first roots remain");
  const auto detached=Proof::Owners();
  Expect(detached.slots==1 && callback()==1 && !callback_sources.ExtraProofs(),
         "callback proof remains after both publication owners retire");
  std::thread retire_proof([held=std::move(callback)]() mutable {held={};});
  retire_proof.join();
  const auto retired=Proof::Owners();
  Expect(retired.Current() && retired.slots==baseline.slots && !detached.Current(),
         "final callback release restores baseline");
  CatalogPublicationRootInspector escaped;escaped.LightField(escaped_field);escaped.RelightResult(escaped_context);escaped.Binding(escaped_binding);
  Expect(escaped.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"escaped field/context/binding join one old catalog");
  if(gpu)Expect(!escaped_binding->IsLive(),"reset real GL binding remains an owning CPU object");
  escaped_binding.reset();escaped_field.reset();
  std::thread final_owner([context=std::move(escaped_context)]()mutable{context.reset();});final_owner.join();
  Expect(first.old.expired(),"last cross-thread explicit input context retires old payload despite live weak-only inspectors");
  CatalogPublicationRootInspector final_graph;final_graph.BlockCatalog(current);first.world.InspectCatalogRoots(final_graph);first.cache.InspectCatalogRoots(final_graph);second.world.InspectCatalogRoots(final_graph);second.cache.InspectCatalogRoots(final_graph);
  Expect(final_graph.Catalogs().Objects(CatalogObjectKind::Blocks)==1,"cleared production graph has only current catalog");
  Json report={{"schema","catalog-publication-root-graph.v2"},{"status","PASS"},{"real_GL",gpu},{"old_distinct_versions",2},{"union_catalogs",3},{"union_known_catalog_bytes",union_census.known_storage_bytes},{"omitted_root_catalogs",1},{"certificate_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Certificate)},{"binding_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Binding)},{"no_surface_proof_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::NoSurface)},{"result_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Relight)},{"field_nodes",observer.Counts.Nodes(CatalogPublicationRootInspector::Node::Field)},{"catalog_reference_visits",observer.Counts.catalog_handles},{"alias64_payload_deduplicated",true},{"invalid_owning_geometry_counted",true},{"observer_does_not_retain_payload",true},{"last_cross_thread_payloads",0},{"final_catalogs",1},{"real_GL_readbacks",gpu?2:0}};
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  report["backend_metadata_lease_roots"]={{"greedy_and_cross_catalogs",1},{"source_owner_removal_retains",true},{"last_metadata_release_retires",true},{"scope","Actual metadata types and CPU/GL binding leases;metadata populated directly,no GPU upload transaction acceptance"}};
#endif
  report["unified_resource_publication"]={{"catalogs",3},{"storage_objects",1},{"known_bytes",joined_bytes},{"alias64_deduplicated",true},{"weak_observer_final_retirement",true}};
  report["proof_lifetime"]={{"baseline",baseline.slots},{"returned",sources.proof_owners.slots},
      {"callback",callback_domain.no_surface_proofs},{"detached",detached.slots},
      {"retired",retired.slots},{"revision",retired.revision},{"bytes",sizeof(Proof)}};
  report["mesh_sources"]={{"caches",sources.caches},{"captures",sources.captures},
      {"geometry",sources.geometry},{"leases",domain.binding_leases},{"proofs",domain.no_surface_proofs},
      {"awaiting_max",domain.awaiting_results},{"capture_max",domain.capture_snapshots},
      {"gpu_max",domain.pending_gpu},{"gpu_limit",limits.gpu_pending_limit},
      {"gpu_minimum",CatalogMeshSources::PacketMinimum}};
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  report["mesh_sources"]["reset_leases"]=after_reset.backend_leases;
#endif
  std::ofstream output(report_path);output<<report.dump(2)<<'\n';Expect(bool(output),"catalog root report writes");std::cout<<report.dump()<<'\n';
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
static void TestTerrainGpuBuffers(const char *path)
{
  using namespace cutum;
  using Role = TerrainGpuBufferRole;
  const auto size = [](const TerrainGpuBufferSnapshot &snapshot, Role role) -> const TerrainGpuBufferSize & {
    return snapshot.roles[static_cast<std::size_t>(role)];
  };
  UGreedyGpuBackend greedy;
  GreedyGpuPassCache greedyPass;
  GreedyMeshBatch triangle;
  triangle.blockId = kStone;
  triangle.vertices.resize(3);
  triangle.indices = {0, 1, 2};
  greedy.RefreshPass(greedyPass, {triangle, triangle}, 1, 1, 1);
  Expect(greedyPass.batches.size() == 2 && greedyPass.batches[0].pooled && greedyPass.batches[1].pooled &&
             greedyPass.batches[0].vbo == greedyPass.batches[1].vbo &&
             greedyPass.batches[0].ebo == greedyPass.batches[1].ebo,
         "two real Greedy batches alias the same vertex and index arena");

  UGpuMeshPipeline packed;
  Expect(packed.Init(2), "create packed slot and readback buffers with the real GL driver");
  std::optional<UMdiVertexPoolStore> mdi(std::in_place);
  constexpr size_t mappedBytes = 144;
  const MeshGpuBucketHandle bucket{1, true};
  auto *mapped = mdi->MapBucket(bucket, mappedBytes);
  Expect(mapped != nullptr, "obtain the MDI transfer backing");
  std::memset(mapped, 0x2c, mappedBytes);
  mdi->UnmapBucket(bucket);
  mdi->FlipBucketOwnership(bucket);

  UCrossGpuBackend cross;
  CrossGpuPassCache crossPass;
  CrossInstanceBatch grass;
  grass.blockId = kTallGrass;
  grass.instances.resize(1);
  grass.instances.front().center = {4.f, 2.f, 1.f};
  Expect(cross.RefreshPass(crossPass, {grass}, 1, 1, 1, 1), "publish the predecessor Cross buffer");
  const auto oldCross = crossPass.batches.front().instanceVbo;
  const auto oldCrossCapacity = crossPass.batches.front().instanceCapacityBytes;
  const auto sample = [&] {
    TerrainGpuBufferCensus census;
    greedyPass.InspectGpuBuffers(census);
    cross.InspectGpuBuffers(crossPass, census);
    packed.InspectGpuBuffers(census);
    if (mdi)
      mdi->InspectGpuBuffers(census);
    return census.Read();
  };

  constexpr size_t bytesPerRow = sizeof(SectionLightDrawTable::Words);
  Expect(greedyPass.LightDrawTable.Prepare({{1, 2, 3, 4}}), "publish the first light draw table");
  const auto previousRows = greedyPass.LightDrawTable.Buffer();
  const auto first = sample();
  Expect(first.contextAvailable && !first.failedQueries && size(first, Role::CrossStaging).objects == 0 &&
             size(first, Role::LightRowsAlternate).objects == 0,
         "observe the first set of GPU stores before any predecessor is held");

  GLuint copy{};
  glGenBuffers(1, &copy);
  glBindBuffer(GL_COPY_WRITE_BUFFER, copy);
  glBufferData(GL_COPY_WRITE_BUFFER, sizeof(glm::vec3), nullptr, GL_STREAM_READ);
  glBindBuffer(GL_COPY_READ_BUFFER, oldCross);
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, sizeof(glm::vec3));
  greedyPass.LightDrawTable.SignalDrawComplete();
  const auto instance = grass.instances.front();
  grass.instances.resize(32, instance);
  Expect(cross.RefreshPass(crossPass, {grass}, 2, 2, 2, 2), "publish a Cross successor while preserving predecessor storage");
  Expect(greedyPass.LightDrawTable.Prepare({{4, 3, 2, 1}, {1, 2, 3, 4}}),
         "publish light rows into the alternate physical buffer");
  const auto held = sample();
  GLint readBinding{}, writeBinding{};
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &readBinding);
  glGetIntegerv(GL_COPY_WRITE_BUFFER_BINDING, &writeBinding);
  glm::vec3 predecessor{};
  glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, sizeof(predecessor), &predecessor);
  Expect(static_cast<GLuint>(readBinding) == oldCross && static_cast<GLuint>(writeBinding) == copy &&
             predecessor == glm::vec3(4.f, 2.f, 1.f),
         "the observer preserves both copy targets and an already-submitted predecessor read");
  const auto expectedPacked = 2 * (UGpuMeshSlotAllocator::kBytesPerSlot + sizeof(DrawIndirectCmd));
  const auto expectedReadback = UGpuMeshPipeline::kReadbackRing *
      (16 + UGpuMeshSlotAllocator::kBytesPerSlot + kGpuRectsSsboBytes);
  const auto newCross = crossPass.batches.front().instanceVbo;
  const auto newRows = greedyPass.LightDrawTable.Buffer();
  Expect(held.contextAvailable && !held.failedQueries && !held.overflow &&
             size(held, Role::GreedyPool).objects == 2 &&
             size(held, Role::GreedyPool).bytes == greedyPass.VertexPool.CapacityBytes() &&
             size(held, Role::GreedyBatch).objects == 0 &&
             size(held, Role::CrossCurrent).objects == 1 && size(held, Role::CrossStaging).objects == 1 &&
             size(held, Role::CrossCurrent).bytes == crossPass.batches.front().instanceCapacityBytes &&
             size(held, Role::CrossStaging).bytes == oldCrossCapacity && newCross != oldCross &&
             size(held, Role::LightRowsCurrent).bytes == 2 * bytesPerRow &&
             size(held, Role::LightRowsAlternate).bytes == bytesPerRow && newRows != previousRows &&
             size(held, Role::PackedPool).bytes == expectedPacked && size(held, Role::PackedReadback).bytes == expectedReadback &&
             size(held, Role::MdiScratch).bytes == mappedBytes,
         "measure distinct Greedy, Cross, light-row, packed-slot, readback and MDI backing from the driver");

  TerrainGpuBufferCensus alias;
  alias.Add(Role::CrossStaging, oldCross);
  alias.Add(Role::CrossStaging, oldCross);
  alias.Add(Role::CrossCurrent, oldCross);
  glBindBuffer(GL_TEXTURE_2D, 0);
  const auto aliased = alias.Read();
  Expect(aliased.total.objects == 1 && aliased.total.bytes == oldCrossCapacity && aliased.references == 3 &&
             aliased.sharedAcrossRoles == 1 && glGetError() == GL_INVALID_ENUM,
         "deduplicate equal GL names across routes without consuming an existing GL error");
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  glDeleteBuffers(1, &copy);
  const auto packedName = packed.GetAllocator().GetQuadSsbo();
  const auto poolName = greedyPass.VertexPool.VertexBuffer();
  bool wrongContextPreserved = false;
#ifdef _WIN32
  auto *owner = glfwGetCurrentContext();
  glfwMakeContextCurrent(nullptr);
  packed.Shutdown();
  wrongContextPreserved = packed.IsReady();
  glfwMakeContextCurrent(owner);
  Expect(wrongContextPreserved && glIsBuffer(packedName),
         "packed shutdown with no current context preserves the active owner");
#endif
  cross.DestroyAll(crossPass);
  greedy.DestroyPass(greedyPass);
  packed.Shutdown();
  mdi.reset();
  const auto retired = sample();
  const auto stale = alias.Read();
  Expect(retired.contextAvailable && !retired.references && !retired.total.objects && !retired.total.bytes &&
             stale.namesWithoutObject == 1 && stale.total.objects == 0 &&
             !glIsBuffer(oldCross) && !glIsBuffer(newCross) && !glIsBuffer(previousRows) &&
             !glIsBuffer(newRows) && !glIsBuffer(packedName) && !glIsBuffer(poolName) && glGetError() == GL_NO_ERROR,
         "release the actual store owners and never recreate a deleted name during observation");
  GLuint destructorBuffer{};
  {
    UGpuMeshPipeline shortLived;
    Expect(shortLived.Init(2), "initialize a second packed owner after shutdown");
    destructorBuffer = shortLived.GetAllocator().GetQuadSsbo();
    Expect(glIsBuffer(destructorBuffer), "a scoped packed owner holds real GL backing");
  }
  Expect(!glIsBuffer(destructorBuffer) && glGetError() == GL_NO_ERROR,
         "a packed owner releases GL storage on destruction in its owning context");

  const auto checkPassBudgets = [&](IUMeshGpuStore &store) {
    constexpr size_t mib = 1024 * 1024;
    auto &tuning = URuntimeTuning::Get();
    const int oldReserve = tuning.GpuVertexPoolReserveMb;
    const int oldLimit = tuning.GpuVertexPoolMaxMb;
    tuning.GpuVertexPoolReserveMb = 2;
    UChunkMeshCache mesh;
    GreedyGpuPassCache opaque, cutout, transparent;
    opaque.passId = GreedyGpuPassId::Opaque;
    cutout.passId = GreedyGpuPassId::Cutout;
    transparent.passId = GreedyGpuPassId::Transparent;
    const auto observe = [&] {
      TerrainGpuBufferCensus census;
      opaque.InspectGpuBuffers(census);
      cutout.InspectGpuBuffers(census);
      transparent.InspectGpuBuffers(census);
      return census.Read();
    };
    nlohmann::json rows = nlohmann::json::array();
    uint64_t revision = 0;
    for (int limit : {3, 1, 0})
    {
      tuning.GpuVertexPoolMaxMb = limit;
      ++revision;
      for (auto *pass : {&opaque, &transparent})
      {
        store.RefreshPassRefs(*pass, mesh, {}, revision, revision, revision, false);
        auto &pool = pass->VertexPool;
        Expect(pool.GetMaxCapacityBytes() == limit * mib && pool.CapacityBytes() == 2 * mib,
               "refresh applies per-pass cap without shrinking existing stores");
        if (limit == 1)
          Expect(!pool.EnsureMinCapacity(2 * mib, mib), "lowered cap rejects growth");
      }
      const auto now = observe();
      const auto &stores = size(now, Role::GreedyPool);
      Expect(now.contextAvailable && !now.failedQueries && !now.overflow &&
                 !cutout.VertexPool.CapacityBytes() && stores.objects == 4 && stores.bytes == 4 * mib,
             "opaque and transparent own separate pairs of GL stores");
      rows.push_back({{"cap_bytes_per_pool", opaque.VertexPool.GetMaxCapacityBytes()},
                      {"objects", stores.objects}, {"combined_bytes", stores.bytes}});
    }
    store.DestroyAll(opaque, cutout, transparent);
    const auto closed = observe();
    Expect(closed.contextAvailable && !closed.failedQueries && !closed.total.objects,
           "destroy all pass stores");
    tuning.GpuVertexPoolReserveMb = oldReserve;
    tuning.GpuVertexPoolMaxMb = oldLimit;
    return rows;
  };
  UCpuStagingGpuStore cpuStore;
  UMdiVertexPoolStore mdiStore;
  const nlohmann::json report{{"status", "PASS"}, {"schema", "terrain-gpu-buffer-lifecycle.v1"},
      {"cpu_pass_limits", checkPassBudgets(cpuStore)}, {"mdi_pass_limits", checkPassBudgets(mdiStore)},
      {"first", DescribeTerrainGpuBuffers(first)}, {"held", DescribeTerrainGpuBuffers(held)},
      {"aliased", DescribeTerrainGpuBuffers(aliased)}, {"retired", DescribeTerrainGpuBuffers(retired)},
      {"stale", DescribeTerrainGpuBuffers(stale)}, {"packed_pool_expected", expectedPacked},
      {"packed_readback_expected", expectedReadback}, {"queued_predecessor_read_verified", true},
      {"copy_bindings_preserved", true}, {"existing_gl_error_preserved", true},
      {"wrong_context_shutdown_preserves_owner", wrongContextPreserved}, {"packed_destructor_retired", true}};
  std::ofstream out(path);
  out << report.dump(2) << '\n';
  Expect(static_cast<bool>(out), "write the terrain GPU buffer lifecycle result");
}
#endif

static void TestGpuQueueAge()
{
  using Budget = cutum::MeshGpuPacketBudget;
  using namespace std::chrono_literals;
  const auto now = Budget::Clock::time_point{} + 10s;
  enum class Phase { Queued, Dispatched, Kicked };
  struct Packet
  {
    Phase phase;
    Budget::Clock::time_point queuedAt;
    bool missing;
    bool urgent{false};
  };
  const auto choose = [&](auto &packets, int submitted = 0, bool urgent = false)
  {
    return Budget::NextQueued(packets.begin(), packets.end(), now, submitted == 0, urgent,
        [](const Packet &p) { return p.urgent; }, [](const Packet &p) { return p.missing; });
  };
  std::array<Packet, 5> packets{{
      {Phase::Kicked, now - 5s, true, true},
      {Phase::Dispatched, now - 4s, false},
      {Phase::Queued, now - 249ms, false},
      {Phase::Queued, now - 1ms, true},
      {Phase::Queued, {}, false}}};
  Expect(choose(packets) == packets.begin() + 3, "new first mesh beats young replacements");
  packets[2].queuedAt = now - 250ms;
  Expect(choose(packets) == packets.begin() + 2, "replacement ages into the first slot");
  Expect(choose(packets, 1) == packets.begin() + 3, "only one aged packet per drain");
  packets[4].queuedAt = now - 500ms;
  Expect(choose(packets) == packets.begin() + 4, "oldest queued packet wins after reordering");
  packets[2].urgent = true;
  Expect(choose(packets, 0, true) == packets.begin() + 2, "urgent dark repair keeps precedence");
  packets[3].queuedAt = now - 600ms;
  Expect(choose(packets) == packets.begin() + 3, "an older missing mesh cannot be overtaken");
  packets[3].phase = Phase::Dispatched;
  packets[4].queuedAt = packets[2].queuedAt;
  Expect(choose(packets) == packets.begin() + 2, "equal ages preserve queue order");
  packets[2].phase = packets[4].phase = Phase::Kicked;
  Expect(choose(packets) == packets.end(), "only queued work can be kicked");
  Expect(!Budget::Overdue({}, now) && !Budget::Overdue(now + 1s, now),
         "unknown and future enqueue times grant no priority");

  // New missing meshes are inserted at the front on every single-slot pass.
  // Continuous arrivals must not starve a previously queued replacement.
  std::array<Packet, 2> stream{{{Phase::Queued, now, true}, {Phase::Queued, now, false}}};
  for (int wait = 0; wait <= 250; wait += 10)
  {
    stream[1].queuedAt = now - std::chrono::milliseconds(wait);
    Expect(choose(stream) == stream.begin() + (wait == 250),
           "one-slot service under continuous missing-mesh pressure");
  }
}

// Entering a second world can leave only an already drawable replacement.
static_assert(cutum::MeshGpuPacketBudget::ReserveFirstKick(true, false, false, 0));
static_assert(!cutum::MeshGpuPacketBudget::ReserveFirstKick(true, false, false, 1));
static_assert(!cutum::MeshGpuPacketBudget::ReserveFirstKick(false, false, false, 0));
static_assert(!cutum::MeshGpuPacketBudget::ReserveFirstKick(false, true, false, 0));
static_assert(cutum::MeshGpuPacketBudget::ReserveFirstKick(false, true, true, 0));
static_assert(!cutum::MeshGpuPacketBudget::ReserveFirstKick(true, true, true, 1));

int main(int argc, char **argv)
{
  if (argc == 3 && std::string_view(argv[1]) == "--light-sample-admission")
  {
    try { cutum::light_sample_admission_fixture::Run(argv[2]); return 0; }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
  }
  if ((argc == 4 && (std::string_view(argv[1]) == "--modern-pending-source-gate" ||
                     std::string_view(argv[1]) == "--modern-pending-source-admission")) ||
      (argc == 3 && std::string_view(argv[1]) == "--running-mesh-render-light-catalog"))
  {
    try
    {
      if (argc == 4 && std::string_view(argv[1]) == "--modern-pending-source-admission")
        cutum::modern_pending_source_admission_fixture::Run(argv[2], argv[3]);
      else if (argc == 4)
        return cutum::modern_pending_source_gate_fixture::Run(argv[2], argv[3]) ? 0 : 1;
      else
        cutum::running_mesh_render_light_catalog_fixture::Run(argv[2]);
      return 0;
    }
    catch (const std::exception &error)
    {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }
#if defined(SECTION_LIGHT_BINDING_DRIVER) && CUTUM_WINDOWS_GPU_MEMORY_API
  if ((argc == 3 && std::string(argv[1]) == "--windows-gpu-memory-process") ||
      (argc == 4 && std::string(argv[1]) == "--windows-gpu-memory-process-child"))
  {
    try
    {
      if (argc == 3)
        return cutum::windows_gpu_process_fixture::Run(argv[2]);
      return cutum::windows_gpu_process_fixture::RunChild(
          reinterpret_cast<HANDLE>(std::stoull(argv[2])), reinterpret_cast<HANDLE>(std::stoull(argv[3])));
    }
    catch (const std::exception &error)
    {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }
#endif
  if(argc==3 && std::string(argv[1])=="--catalog-queue-owners"){
    TestCatalogMeshQueueOwners(argv[2]);return 0;
  }
  if(argc==3 && std::string(argv[1])=="--catalog-running-mesh-owner-join"){
    TestRunningMeshCatalogJoin(argv[2]);return 0;
  }
  const std::shared_ptr<cutum::UBlockDefinitionStorage> definitions =
      MakeDefinitions();
  cutum::UBlockRegistry registry(nullptr, definitions);

  if (argc == 2 && std::string_view(argv[1]) == "--cross-unrelated-demand")
  {
    TestCrossUnrelatedDemand(registry);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--fluid-medium-volume")
  {
    TestFluidMediumVolume(registry, *definitions);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--early-cpu-fluid-surface-budget")
  {
    TestEarlyCpuFluidSurfaceBudget(registry, *definitions);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--selected-light-publication-hold")
  {
    cutum::selected_light_publication_fixture::Run(registry, definitions.get(), kStone, Expect);
    return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--mesh-pre-credit-memory")
  {
    TestCpuMeshBeforeResultCredit(registry, definitions.get());
    return 0;
  }

  if (argc == 3 && std::string_view(argv[1]) == "--mesh-worker-allocation-baseline")
  {
    const auto prefix = std::stoull(argv[2]);
    TestMeshWorkerAllocationRefusal(registry, definitions.get(), true, prefix, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-worker-allocation")
  {
    for (const bool replace : {false, true})
    {
      const auto prefixes = TestMeshWorkerAllocationRefusal(
          registry, definitions.get(), replace, SIZE_MAX);
      for (size_t n = 0; n < prefixes; ++n)
        TestMeshWorkerAllocationRefusal(registry, definitions.get(), replace, n);
    }
    const auto cache_prefixes = TestCacheWorkerAllocationRefusal(
        registry, definitions.get(), SIZE_MAX);
    for (size_t n = 0; n < cache_prefixes; ++n)
      TestCacheWorkerAllocationRefusal(registry, definitions.get(), n);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-allocation-baseline")
  {
    TestSaturatedCaptureCommit(true);
    // The store control intentionally observes an unreleased credit. Run it last.
    for (const auto path : {CaptureAdmissionPath::Prefetch, CaptureAdmissionPath::Schedule,
                            CaptureAdmissionPath::Store})
      TestCaptureAllocationRefusal(registry, definitions.get(), path, 0, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-worker-handoff")
  {
    for (const auto probe : {WorkerCaptureProbe::Admission, WorkerCaptureProbe::Delivery})
    {
      const auto prefixes = TestWorkerCaptureHandoff(registry, definitions.get(), probe, SIZE_MAX);
      Expect(prefixes > 0, "worker handoff observes allocations to exercise");
      for (size_t prefix = 0; prefix < prefixes; ++prefix)
        TestWorkerCaptureHandoff(registry, definitions.get(), probe, prefix);
    }
    TestWorkerCaptureHandoff(registry, definitions.get(), WorkerCaptureProbe::Eviction, 0);
    TestWorkerCaptureHandoff(registry, definitions.get(), WorkerCaptureProbe::Stale, SIZE_MAX);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-allocation-refusal")
  {
    for (const auto path : {CaptureAdmissionPath::Store, CaptureAdmissionPath::Prefetch,
                            CaptureAdmissionPath::Schedule})
    {
      const auto prefixes = TestCaptureAllocationRefusal(registry, definitions.get(), path, SIZE_MAX);
      for (size_t n = 0; n < prefixes; ++n)
        TestCaptureAllocationRefusal(registry, definitions.get(), path, n);
    }
    TestSaturatedCaptureCommit();
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-boundary-and-repair-baseline")
  {
    TestReturnedMeshAdmissionRefusal(registry, definitions.get(), MeshPublicationProbe::Baseline, true);
    TestPublishedMeshRepairRefusal(registry, definitions.get(), 0, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-boundary-and-repair")
  {
    for (const auto mode : {MeshPublicationProbe::Recovery, MeshPublicationProbe::Eviction})
      TestReturnedMeshAdmissionRefusal(registry, definitions.get(), mode, true);
    const auto prefixes = TestPublishedMeshRepairRefusal(registry, definitions.get(), SIZE_MAX);
    for (size_t n = 0; n < prefixes; ++n)
      TestPublishedMeshRepairRefusal(registry, definitions.get(), n);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--orphan-first-repair-baseline")
  {
    TestOrphanFirstMeshRepair(registry, definitions.get(), 0, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--orphan-first-repair")
  {
    const auto prefixes = TestOrphanFirstMeshRepair(registry, definitions.get(), SIZE_MAX);
    for (size_t n = 0; n < prefixes; ++n)
      TestOrphanFirstMeshRepair(registry, definitions.get(), n);
    TestOrphanFirstMeshRepair(registry, definitions.get(), 0, false, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--enter-cpu-repair-baseline")
  {
    TestEnterRejectedCpuMeshRepair(registry, definitions.get(), 0, true, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--soft-defer-hold-baseline")
  {
    // The final allocation is the ordinary first-mesh notice.
    const auto prefixes = TestSoftDeferHoldAdmission(SIZE_MAX);
    Expect(prefixes > 0, "soft-defer baseline reaches the notice allocation");
    TestSoftDeferHoldAdmission(prefixes - 1, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--soft-defer-hold")
  {
    const auto prefixes = TestSoftDeferHoldAdmission(SIZE_MAX);
    for (size_t n = 0; n < prefixes; ++n)
      TestSoftDeferHoldAdmission(n);
    TestSoftDeferHoldTick(registry, definitions.get(), false);
    TestSoftDeferHoldTick(registry, definitions.get(), true);
    TestSoftDeferHoldCapacity();
    for (const auto probe : {SoftDeferResultProbe::Retry, SoftDeferResultProbe::Evict,
                             SoftDeferResultProbe::Capacity})
      TestEnterRejectedCpuMeshRepair(registry, definitions.get(), SIZE_MAX, false, false, false, probe);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--enter-cpu-repair")
  {
    for (bool follow_up : {false, true})
    {
      const auto prefixes = TestEnterRejectedCpuMeshRepair(
          registry, definitions.get(), SIZE_MAX, false, follow_up);
      for (size_t n = 0; n < prefixes; ++n)
        TestEnterRejectedCpuMeshRepair(registry, definitions.get(), n, false, follow_up);
    }
    TestEnterRejectedCpuMeshRepair(registry, definitions.get(), 0, false, false, true);
    TestEnterRejectedCpuMeshRepair(registry, definitions.get(), SIZE_MAX, false, true, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-publication-notice-baseline")
  {
    TestReturnedMeshAdmissionRefusal(registry, definitions.get(), MeshPublicationProbe::Baseline);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-publication-notice")
  {
    for (const auto mode : {MeshPublicationProbe::Recovery, MeshPublicationProbe::Eviction})
      TestReturnedMeshAdmissionRefusal(registry, definitions.get(), mode);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--cpu-mesh-handoff-baseline")
  {
    TestCpuMeshLifecycleHandoff(registry, definitions.get(), CpuMeshHandoff::Settings, 0, true);
    TestCpuMeshLifecycleHandoff(registry, definitions.get(), CpuMeshHandoff::ApplySettings, SIZE_MAX, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--cpu-mesh-handoff")
  {
    for (const auto mode : {CpuMeshHandoff::Settings, CpuMeshHandoff::CancelAll,
                            CpuMeshHandoff::CancelOutside, CpuMeshHandoff::ApplySettings,
                            CpuMeshHandoff::ApplyCancel, CpuMeshHandoff::LeaseBeforeDelivery})
    {
      const auto attempts = TestCpuMeshLifecycleHandoff(registry, definitions.get(), mode, SIZE_MAX);
      for (size_t n = 0; n < attempts; ++n)
        TestCpuMeshLifecycleHandoff(registry, definitions.get(), mode, n);
    }
    TestCpuMeshLifecycleHandoff(registry, definitions.get(), CpuMeshHandoff::CancelAll, 0, false, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--published-light-cancel-baseline")
  {
    PublishedLightRefusalProbe probe{1, false, true};
    probe.retirement = PublishedLightRetirement::CancelAll;
    TestPublishedLightRefreshLifecycle(registry, definitions.get(), probe);
    return 0;
  }
  if (argc == 2 && (std::string_view(argv[1]) == "--published-light-notification" ||
                   std::string_view(argv[1]) == "--published-light-notification-baseline"))
  {
    PublishedLightRefusalProbe probe{0, false};
    probe.baseline = std::string_view(argv[1]) == "--published-light-notification-baseline";
    for (const auto mode : {PublishedLightNotification::Recover,
                            PublishedLightNotification::Evict,
                            PublishedLightNotification::Supersede})
    {
      probe.notification = mode;
      TestPublishedLightRefreshLifecycle(registry, definitions.get(), probe);
      if (probe.baseline)
        break;
    }
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--published-light-cancel-refusal")
  {
    const auto exercise = [&](size_t cutoff, PublishedLightRetirement mode, bool evict = false)
    {
      PublishedLightRefusalProbe probe{cutoff, false};
      probe.retirement = mode;
      probe.evict = evict;
      return TestPublishedLightRefreshLifecycle(registry, definitions.get(), probe);
    };
    for (const auto mode : {PublishedLightRetirement::CancelAll,
                            PublishedLightRetirement::OutsideLease,
                            PublishedLightRetirement::RemoveBinding,
                            PublishedLightRetirement::FlatSettings,
                            PublishedLightRetirement::FromRefreshCallback})
    {
      const auto attempts = exercise(SIZE_MAX, mode);
      for (size_t cutoff = 0; cutoff < attempts; ++cutoff)
        exercise(cutoff, mode);
    }
    exercise(0, PublishedLightRetirement::CancelAll, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--published-light-refusal-baseline")
  {
    TestPublishedLightRefreshLifecycle(registry, definitions.get(), PublishedLightRefusalProbe{0, false, true});
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--published-light-refusal")
  {
    std::cout << std::unitbuf;
    for (const bool after_refresh : {false, true})
    {
      const auto attempts = TestPublishedLightRefreshLifecycle(
          registry, definitions.get(), PublishedLightRefusalProbe{SIZE_MAX, after_refresh});
      for (size_t cutoff = 0; cutoff < attempts; ++cutoff)
        TestPublishedLightRefreshLifecycle(registry, definitions.get(), PublishedLightRefusalProbe{cutoff, after_refresh});
    }
    TestPublishedLightRefreshLifecycle(registry, definitions.get(), PublishedLightRefusalProbe{0, false, false, true});
    const auto admissions = TestPublishedLightRefreshLifecycle(
        registry, definitions.get(), PublishedLightRefusalProbe{SIZE_MAX, false, false, false, true});
    for (size_t cutoff = 0; cutoff < admissions; ++cutoff)
      TestPublishedLightRefreshLifecycle(registry, definitions.get(),
                                         PublishedLightRefusalProbe{cutoff, false, false, false, true});
    TestPublishedLightRefreshFairness(registry, definitions.get(), true);
    return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--ready-field-refusal")
  {
    TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false,
                                     false, false, false, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--sync-mesh-delivery-refusal")
  {
    TestSynchronousMeshDeliveryRefusal(registry, definitions.get());
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--sync-mesh-dirty-progress")
  {
    TestSynchronousDirtyMeshProgress(registry, definitions.get());
    return 0;
  }
  if ((argc == 2 || argc == 3) && std::string_view(argv[1]) == "--sync-mesh-build-refusal")
  {
    TestSynchronousMeshBuildRefusal(registry, definitions.get(),
                                   argc == 3 ? std::optional<size_t>(std::stoull(argv[2])) : std::nullopt);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--cold-sync-mesh-admission-refusal")
  {
    TestColdSynchronousMeshAdmissionRefusal(registry, definitions.get());
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-policy-refusal-baseline")
  {
    TestCapturePolicyTransitionRefusal(registry, true, 0, true);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--capture-policy-refusal")
  {
    for (const bool toward_physical : {false, true})
    for (const bool with_worker : {false, true})
    {
      const auto allocations = TestCapturePolicyTransitionRefusal(registry, toward_physical, SIZE_MAX, false, with_worker);
      for (size_t i = 0; i < allocations; ++i)
        TestCapturePolicyTransitionRefusal(registry, toward_physical, i, false, with_worker);
      std::cout << "capture_policy_transition toward_physical=" << toward_physical
                << " worker=" << with_worker << " refusal_cutoffs=" << allocations << '\n';
    }
    return 0;
  }
  if (argc == 2 && (std::string_view(argv[1]) == "--synchronous-baked-legacy-refusal" ||
                    std::string_view(argv[1]) == "--synchronous-baked-legacy-baseline"))
  {
    const bool baseline = std::string_view(argv[1]) == "--synchronous-baked-legacy-baseline";
    TestSynchronousBakedAndLegacyRefusal(registry, baseline);
    if (!baseline)
    {
      TestColdBakedAndLegacyAdmissionRefusal(registry);
      TestSynchronousBakedFollowUpRefusal(registry);
    }
    return 0;
  }
  if (argc == 3 && std::string_view(argv[1]) == "--mesh-overflow-allocation")
  {
    TestMeshWorkerOverflow(registry, definitions.get(), std::stoull(argv[2]), true, false);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-overflow-refusal")
  {
    for (const bool bounded : {true, false})
    {
      const auto attempts = TestMeshWorkerOverflow(registry, definitions.get(), SIZE_MAX, bounded, true);
      for (std::size_t i = 0; i < attempts; ++i)
        TestMeshWorkerOverflow(registry, definitions.get(), i, bounded, true);
    }
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-dispatch-bound")
    return TestMeshDispatchBound(registry);
  if (argc == 2 && std::string_view(argv[1]) == "--ghost-prune-bound")
    return TestGhostPruneBound();
  if (argc == 3 && std::string_view(argv[1]) == "--mesh-dirty-handoff-one")
  {
    TestMeshDirtyHandoff(registry, false, std::stoull(argv[2]));
    return 0;
  }
  if (argc == 3 && std::string_view(argv[1]) == "--stale-mesh-dirty-handoff-one")
  {
    TestStaleMeshDirtyHandoff(registry, definitions.get(), false, std::stoull(argv[2]));
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--stale-mesh-dirty-handoff")
  {
    const auto drain_requests = TestStaleMeshDirtyHandoff(registry, definitions.get(), false, SIZE_MAX);
    Expect(drain_requests > 0, "observe allocations during stale mesh handoff");
    for (std::size_t i = 0; i < drain_requests; ++i)
      TestStaleMeshDirtyHandoff(registry, definitions.get(), false, i);
    const auto emerge_requests = TestStaleMeshDirtyHandoff(registry, definitions.get(), true, SIZE_MAX);
    Expect(emerge_requests >= drain_requests, "emerge includes stale mesh handoff allocations");
    for (std::size_t i = 0; i < emerge_requests; ++i)
      TestStaleMeshDirtyHandoff(registry, definitions.get(), true, i, drain_requests);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--mesh-dirty-handoff")
  {
    TestDirtyLaneAllocationRefusal();
    const auto handoff_requests = TestMeshDirtyHandoff(registry, false, SIZE_MAX);
    for (std::size_t i = 0; i < handoff_requests; ++i)
      TestMeshDirtyHandoff(registry, false, i);
    const auto emerge_requests = TestMeshDirtyHandoff(registry, true, SIZE_MAX);
    Expect(emerge_requests > handoff_requests, "emerge observes the post-handoff revisit sample");
    for (std::size_t i = 0; i < emerge_requests; ++i)
      TestMeshDirtyHandoff(registry, true, i, handoff_requests);
    return 0;
  }

  cutum::UBlockWorld world;
  world.SetFluidDefinitions(definitions.get());

  if(argc==3 && std::string(argv[1])=="--catalog-publication-roots"){
    TestCatalogPublicationRoots(argv[2],false);return 0;
  }

#if defined(SECTION_LIGHT_BINDING_DRIVER)
  const bool gles_visibility_driver =
      argc == 2 && std::string(argv[1]) == "--face-visibility-gles-driver";
  const bool gles_cross_driver =
      argc == 2 && std::string(argv[1]) == "--cross-light-gles-driver";
  const bool gles_context = gles_visibility_driver || gles_cross_driver;
  const bool visibility_driver =
      gles_visibility_driver ||
      (argc == 2 && std::string(argv[1]) == "--face-visibility-driver");
  const bool packed_settings_baseline =
      argc == 2 && std::string_view(argv[1]) == "--packed-settings-baseline";
  const bool packed_settings_driver =
      argc == 2 && std::string_view(argv[1]) == "--packed-settings-handoff-driver";
  const bool packed_boundary_driver =
      argc == 2 && std::string_view(argv[1]) == "--packed-boundary-notice-driver";
  const bool packed_parked_repair =
      argc == 2 && (std::string_view(argv[1]) == "--packed-parked-repair-baseline" ||
                    std::string_view(argv[1]) == "--packed-parked-repair-driver");
  const bool packed_first_reject =
      argc == 2 && (std::string_view(argv[1]) == "--packed-first-reject-baseline" ||
                    std::string_view(argv[1]) == "--packed-first-reject-driver");
  const bool packed_stale_dark =
      argc == 2 && (std::string_view(argv[1]) == "--packed-stale-dark-baseline" ||
                    std::string_view(argv[1]) == "--packed-stale-dark-driver");
  const bool packed_expired_lit =
      argc == 2 && (std::string_view(argv[1]) == "--packed-expired-lit-baseline" ||
                    std::string_view(argv[1]) == "--packed-expired-lit-driver");
  const bool packed_live_lit =
      argc == 2 && (std::string_view(argv[1]) == "--packed-live-lit-baseline" ||
                    std::string_view(argv[1]) == "--packed-live-lit-driver");
  const bool packed_publication_driver = packed_boundary_driver ||
      (argc == 2 && std::string_view(argv[1]) == "--packed-publication-notice-driver");
  const bool packed_lifecycle_driver = packed_settings_baseline || packed_settings_driver ||
      packed_publication_driver || packed_parked_repair || packed_first_reject || packed_stale_dark ||
      packed_expired_lit || packed_live_lit ||
      (argc == 2 && std::string_view(argv[1]) == "--gpu-geometry-light-lifecycle-driver");
  const bool catalog_roots_driver=argc==3 && std::string(argv[1])=="--catalog-publication-roots-driver";
  const bool detach_gpu_texture = argc == 3 && std::string(argv[1]) == "--windows-gpu-memory-detach";
  const bool gpu_memory_driver = detach_gpu_texture || (argc == 3 && std::string(argv[1]) == "--windows-gpu-memory");
  const bool terrain_buffers_driver = argc == 3 && std::string(argv[1]) == "--terrain-gpu-buffers";
  const bool legacy_face_storage_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-legacy-face-storage-driver";
  const bool cache_fallback_delivery_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-cache-fallback-delivery-driver";
  const bool packed_kick_storage_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-packed-kick-storage-driver";
  const bool packed_sync_finish_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-packed-sync-finish-driver";
  const bool packed_histogram_range_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-packed-histogram-range-driver";
  const bool packed_mutable_read_driver =
      argc == 2 && std::string_view(argv[1]) == "--gpu-packed-mutable-read-driver";
  const bool packed_active_worker_driver =
      argc == 3 && std::string_view(argv[1]) == "--gpu-packed-active-worker-driver";
  const bool packed_active_cohort_driver =
      argc == 3 && std::string_view(argv[1]) == "--gpu-packed-active-cohort-driver";
  const bool packed_stock_transient_driver =
      argc == 3 && std::string_view(argv[1]) == "--gpu-packed-stock-transient-driver";
  const bool packed_host_phase_histogram_driver =
      (argc == 2 || argc == 3) && std::string_view(argv[1]) == "--gpu-packed-host-phase-histogram-driver";
  const bool packed_host_phase_driver = packed_host_phase_histogram_driver ||
      ((argc == 2 || argc == 3) && std::string_view(argv[1]) == "--gpu-packed-host-phase-driver");
  const bool packed_async_range_driver = packed_histogram_range_driver ||
      (argc == 2 && std::string_view(argv[1]) == "--gpu-packed-async-range-driver");
  const bool light_binding_eviction_driver =
      argc == 2 && std::string_view(argv[1]) == "--light-binding-eviction-driver";
  if (catalog_roots_driver || visibility_driver || gles_cross_driver || packed_lifecycle_driver || gpu_memory_driver ||
      terrain_buffers_driver || legacy_face_storage_driver || cache_fallback_delivery_driver ||
      packed_kick_storage_driver || packed_sync_finish_driver || packed_async_range_driver || packed_mutable_read_driver ||
      packed_host_phase_driver || packed_active_worker_driver || packed_active_cohort_driver ||
      packed_stock_transient_driver ||
      light_binding_eviction_driver ||
      (argc == 2 && std::string(argv[1]) == "--light-binding-driver"))
  {
    const auto cold_gpu_memory = gpu_memory_driver ? cutum::ReadWindowsMemoryCheckpoint() : cutum::WindowsMemoryCheckpoint{};
    if (gpu_memory_driver && !cold_gpu_memory.driver.apiAvailable)
      return 77;
    if (!glfwInit())
      return 77;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CLIENT_API,
                   gles_context ? GLFW_OPENGL_ES_API : GLFW_OPENGL_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,
                   (visibility_driver && !gles_visibility_driver) ||
                           packed_lifecycle_driver || terrain_buffers_driver || legacy_face_storage_driver ||
                           cache_fallback_delivery_driver || packed_kick_storage_driver || packed_sync_finish_driver ||
                           packed_async_range_driver || packed_mutable_read_driver || packed_host_phase_driver ||
                           packed_active_worker_driver || packed_active_cohort_driver || packed_stock_transient_driver
                       ? 4
                       : 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, gles_context ? 1 : 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, gles_context
                                            ? GLFW_OPENGL_ANY_PROFILE
                                            : GLFW_OPENGL_CORE_PROFILE);
    auto *window = glfwCreateWindow(32, 32, "Certified render light test",
                                    nullptr, nullptr);
    if (!window)
    {
      glfwTerminate();
      return 77;
    }
    glfwMakeContextCurrent(window);
    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK)
    {
      glfwDestroyWindow(window);
      glfwTerminate();
      return 77;
    }
    while (glGetError() != GL_NO_ERROR)
    {
    }
    if ((visibility_driver || packed_lifecycle_driver || legacy_face_storage_driver ||
         cache_fallback_delivery_driver || packed_kick_storage_driver || packed_sync_finish_driver ||
         packed_async_range_driver || packed_mutable_read_driver || packed_host_phase_driver ||
         packed_active_worker_driver || packed_active_cohort_driver || packed_stock_transient_driver) &&
        (!glDispatchCompute || !glMemoryBarrier || !glBindBufferBase))
    {
      glfwDestroyWindow(window);
      glfwTerminate();
      return 77;
    }
    std::cout << "GPU: " << glGetString(GL_RENDERER)
              << " GL: " << glGetString(GL_VERSION) << '\n';
    if (legacy_face_storage_driver)
    {
      cutum::gpu_legacy_face_fixture::Run(Expect);
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (cache_fallback_delivery_driver)
    {
      TestGpuCacheFallbackDelivery(registry, definitions.get());
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (packed_kick_storage_driver)
    {
      cutum::gpu_packed_kick_fixture::Run(Expect, registry);
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (packed_sync_finish_driver)
    {
      cutum::gpu_packed_sync_finish_fixture::Run(Expect, registry);
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (packed_async_range_driver)
    {
      if (packed_histogram_range_driver)
      {
        const auto *sort = std::getenv("CUBATARIUM_GPU_OPAQUE_SORT");
        Expect(sort && std::string_view(sort) == "1",
               "the histogram driver requires CUBATARIUM_GPU_OPAQUE_SORT=1 before Finish");
      }
      cutum::gpu_packed_async_range_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), packed_histogram_range_driver);
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (packed_stock_transient_driver)
    {
      cutum::gpu_packed_stock_transient_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), argv[2]);
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (packed_active_cohort_driver)
    {
      cutum::gpu_packed_active_cohort_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), argv[2]);
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (packed_active_worker_driver)
    {
      cutum::gpu_packed_active_worker_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), argv[2]);
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (packed_host_phase_driver)
    {
      cutum::gpu_packed_host_phase_fixture::Run<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings(), packed_host_phase_histogram_driver,
          argc == 3 ? std::filesystem::path(argv[2]) : std::filesystem::path{});
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (packed_mutable_read_driver)
    {
      cutum::gpu_packed_mutable_read_fixture::Run(Expect, registry);
      cutum::gpu_packed_mutable_read_fixture::RunCacheControls<cutum::ChunkMeshCaptureAdmissionTestAccess>(
          Expect, registry, definitions.get(), MakeFrustumMeshSettings());
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
    if (terrain_buffers_driver)
    {
      TestTerrainGpuBuffers(argv[2]);
      glfwDestroyWindow(window);
      glfwTerminate();
      return 0;
    }
#if CUTUM_WINDOWS_GPU_MEMORY_API
    if (gpu_memory_driver)
    {
      try
      {
        return cutum::windows_gpu_memory_fixture::Run(window, argv[2], cold_gpu_memory, detach_gpu_texture);
      }
      catch (const std::exception &error)
      {
        std::cerr << "GPU memory fixture: " << error.what() << std::endl;
        glfwTerminate();
        return 1;
      }
    }
#endif
    if(catalog_roots_driver){
      TestCatalogPublicationRoots(argv[2],true);
      Expect(glGetError()==GL_NO_ERROR,"real catalog root GL lifecycle leaves no error");
      glfwDestroyWindow(window);glfwTerminate();return 0;
    }
    if (packed_lifecycle_driver)
    {
      if (packed_first_reject || packed_stale_dark || packed_expired_lit || packed_live_lit)
      {
        const std::string_view command = argv[1];
        const bool original = command == "--packed-first-reject-baseline" ||
                              command == "--packed-stale-dark-baseline" ||
                              command == "--packed-expired-lit-baseline" ||
                              command == "--packed-live-lit-baseline";
        const auto path = packed_live_lit ? PackedRejectionPath::LiveLit :
                          packed_expired_lit ? PackedRejectionPath::ExpiredLit :
                          packed_stale_dark ? PackedRejectionPath::StaleDark : PackedRejectionPath::First;
        if (original)
          TestPackedPublicationRejection(registry, definitions.get(), path, 0, true);
        else
        {
          const auto prefixes = TestPackedPublicationRejection(
              registry, definitions.get(), path, SIZE_MAX);
          Expect(prefixes > 0, "the fresh retry admission needs backing storage");
          for (size_t n = 0; n < prefixes; ++n)
            TestPackedPublicationRejection(registry, definitions.get(), path, n);
          TestPackedPublicationRejection(registry, definitions.get(), path, 0, false, true);
          if (packed_expired_lit)
          {
            Expect(prefixes > 1, "repair admission allocates after the face-debt delivery");
            TestPackedPublicationRejection(registry, definitions.get(), path, 1, false, true);
          }
          if (packed_stale_dark)
          {
            const auto queued_prefixes = TestPackedPublicationRejection(
                registry, definitions.get(), PackedRejectionPath::StaleDarkWithDirty, SIZE_MAX);
            Expect(queued_prefixes > 0, "the follow-up with existing Dirty needs backing storage");
            for (size_t n = 0; n < queued_prefixes; ++n)
              TestPackedPublicationRejection(registry, definitions.get(), PackedRejectionPath::StaleDarkWithDirty, n);
          }
        }
        Expect(glGetError() == GL_NO_ERROR, "packed rejection leaves no GL errors");
        glfwDestroyWindow(window);
        glfwTerminate();
        return 0;
      }
      if (packed_parked_repair)
      {
        TestGpuEnqueueQuotaLifetime(registry, definitions.get(), argv[1]);
        Expect(glGetError() == GL_NO_ERROR, "packed repair leaves no GL errors");
        glfwDestroyWindow(window);
        glfwTerminate();
        return 0;
      }
      if (packed_publication_driver)
      {
        for (const auto mode : {MeshPublicationProbe::Recovery, MeshPublicationProbe::Eviction})
          TestPackedDeliveryAllocationRefusal(registry, definitions.get(), false, mode,
                                               packed_boundary_driver);
        Expect(glGetError() == GL_NO_ERROR, "packed notification check has no GL errors");
        glfwDestroyWindow(window);
        glfwTerminate();
        return 0;
      }
      if (packed_settings_baseline)
      {
        TestPackedSettingsHandoff(registry, definitions.get(), PackedSettingsPhase::Queued, SIZE_MAX, true);
        glfwDestroyWindow(window);
        glfwTerminate();
        return 0;
      }
      if (packed_settings_driver)
      {
        std::cout << std::unitbuf;
        for (const auto phase : {PackedSettingsPhase::Queued, PackedSettingsPhase::Dispatched,
                                 PackedSettingsPhase::Kicked, PackedSettingsPhase::Held,
                                 PackedSettingsPhase::AwaitingLight, PackedSettingsPhase::Applying})
        {
          const auto cutoffs = TestPackedSettingsHandoff(registry, definitions.get(), phase, SIZE_MAX);
          Expect(cutoffs > 0, "packed handoff requests successor backing");
          for (size_t cutoff = 0; cutoff < cutoffs; ++cutoff)
            TestPackedSettingsHandoff(registry, definitions.get(), phase, cutoff);
          std::cout << "packed_settings_handoff phase=" << static_cast<int>(phase)
                    << " refusal_cutoffs=" << cutoffs << '\n';
        }
        TestPackedSettingsHandoff(registry, definitions.get(), PackedSettingsPhase::Kicked, 0, false, true);
        TestPackedSettingsHandoff(registry, definitions.get(), PackedSettingsPhase::Held, 0, false, true);
        TestOldGpuNewCpuOwner(registry, definitions.get(), true);
        glfwDestroyWindow(window);
        glfwTerminate();
        return 0;
      }
      TestPhysicalGeometryCapture(registry, definitions.get(), true);
      TestPackedSectionReplacement(registry, definitions.get());
      TestGpuStagingSlotOwnership();
      TestGpuReadbackOwnership();
      TestGpuTicketStorageReplacement(registry, definitions.get());
      TestGpuCapturePolicyTransitions(registry, definitions.get());
      TestPackedDeliveryAllocationRefusal(registry, definitions.get());
      TestPackedDeliveryAllocationRefusal(registry, definitions.get(), true);
      TestPackedGeometryWaitsForPhysicalLight(registry, definitions.get());
      Expect(glGetError() == GL_NO_ERROR, "packed lifecycle has no GL errors");
      glfwDestroyWindow(window);
      glfwTerminate();
      std::cout << "gpu_geometry_light_lifecycle_driver_test: PASS\n";
      return 0;
    }
    TestShaderProgramFailureAtomicity(gles_context);
    TestProductionGreedyPrograms(gles_context,
                                 visibility_driver && !gles_visibility_driver);
    TestSurfacePhysicalField(registry, definitions.get(), gles_context, false);
    TestSurfacePhysicalField(registry, definitions.get(), gles_context, false,
                             true);
    if (visibility_driver && !gles_visibility_driver)
    {
      TestMdiLightDrawTable();
      TestSurfacePhysicalField(registry, definitions.get(), false, false, false,
                               true);
      TestSurfacePhysicalField(registry, definitions.get(), false, true);
    }
    if (light_binding_eviction_driver)
      TestEvictedLightBindingReuse(registry, definitions.get());
    else if (visibility_driver)
      TestMaterialVisibilityParity(registry, definitions.get(), true,
                                   gles_visibility_driver);
    else if (gles_cross_driver)
    {
      cutum::UShaderProgram handle_probe;
      InitCrossHandleProbe(handle_probe, true);
      TestCrossLightArtifactTransport(registry, definitions.get(),
                                      handle_probe.GetProgramID(), true);
      TestCrossPassFailureAtomicity(registry, definitions.get(),
                                    handle_probe.GetProgramID());
      TestCrossCanonicalDark(registry, definitions.get(), true);
    }
    else
    {
      TestNoDrawPhysicalResourceAdmission(registry, definitions.get());
      TestCachedPreviewAfterProofOnlyCompletion(registry, definitions.get());
      TestCertifiedGeometrySurvivesInflightLight(registry, definitions.get(),
                                                 true);
      TestPublishedLightRefreshLifecycle(registry, definitions.get());
      TestPublishedLightRefreshFairness(registry, definitions.get());
      TestGeometryWaitsForPhysicalLight(registry, definitions.get(), true);
      TestGeometryWaitsForPhysicalLight(registry, definitions.get(), true,
                                        true);
      TestFirstComputedLightPublication(registry, definitions.get(), true);
      TestEvictedLightBindingReuse(registry, definitions.get());
      TestOrderedFieldBindings(registry, definitions.get());
      cutum::UShaderProgram handle_probe;
      InitCrossHandleProbe(handle_probe, false);
      TestCrossLightArtifactTransport(registry, definitions.get(),
                                      handle_probe.GetProgramID(), false);
      TestCrossPassFailureAtomicity(registry, definitions.get(),
                                    handle_probe.GetProgramID());
      TestCrossCanonicalDark(registry, definitions.get(), false);
    }
    Expect(glGetError() == GL_NO_ERROR,
           "certified binding integration has no GL errors");
    glfwDestroyWindow(window);
    glfwTerminate();
    if (light_binding_eviction_driver)
      return 0;
    if (visibility_driver)
    {
      std::cout << "gpu_material_visibility_driver_test: PASS (actual "
                   "production compute mask)\n";
      return 0;
    }
    std::cout << "section_render_light_bindings_driver_test: PASS "
                 "(physical proof/publication/resource lifetime; no world "
                 "shader acceptance)\n";
    return 0;
  }
#endif
  TestFluidMapMutationDelivery(registry, definitions.get());
  TestCooperativeFluidCache(registry, *definitions);
  TestCrossGrassVisibleWithFrustum(world, registry);
  TestCrossUnrelatedDemand(registry);
  TestCampfireStoneMesh(world, registry);
  TestGreedyAlphaCutoutIsMaterialScoped(world, registry);
  TestOverflowRetryWithNoDirtyAdmission(registry);
  TestGpuQueueAge();
  Expect(cutum::ChunkMeshCaptureAdmissionTestAccess::TestPriorLitClock(),
         "hold uses elapsed milliseconds and is retired with the owning geometry");
  TestNoSurfaceGeometryProof(registry, definitions.get());
  TestSecondPlaneGeometryParity(registry, definitions.get());
  TestDenseAirMeshCapture(registry);
  TestPhysicalCaptureOwnership(registry, definitions.get());
  TestMeshResultCaptureOwnership(registry, definitions.get());
  TestUnknownGeometryDefersPhysicalBuild(registry, definitions.get());
  TestNoSurfaceRepairStability(registry, definitions.get());
  TestEmptyPhysicalFluidPublication(registry, definitions.get());
  TestPhysicalGeometryCapture(registry, definitions.get());
  TestMaterialVisibilityParity(registry, definitions.get(), false);
  TestOccludedMeshDependencyRepair(registry);
  TestPublicationRefreshesDrawRefs(registry);
  TestNoDrawPhysicalResourceAdmission(registry, definitions.get());
  TestCachedPreviewAfterProofOnlyCompletion(registry, definitions.get());
  TestCaptureAndCpuCompletionOwners(registry, definitions.get());
  TestSelectiveMeshLeaseWorkerLifecycle(registry, definitions.get());
  TestMeshCompletedDrainStorage(registry, definitions.get());
  TestMeshDrainRetryTableGrowth(registry, definitions.get());
  TestMeshSameKeySupersession(registry, definitions.get());
  TestCancelledMeshRetryReceipts(registry, definitions.get());
  TestMeshCancellationStorage(registry, definitions.get());
  const bool same_frame_ok = TestSameFrameDirtyCoalescing(registry, definitions.get());
  const bool deferred_ok = TestDeferredRemeshRetirement(registry, definitions.get());
  const bool deferred_capacity_ok = TestDeferredRemeshCapacity(registry, definitions.get());
  Expect(TestDeferredRemeshCapacity(registry, definitions.get(), true),
         "all deferred requests publish after full rotation");
  const bool retry_raa_ok = TestRetryReceiptAndRealRaa(registry, definitions.get());
  TestOutsideRadiusCpuMeshLifetime(registry, definitions.get());
  Expect(same_frame_ok && deferred_ok && deferred_capacity_ok && retry_raa_ok, "dirty and deferred owners survive zero quota and retire on explicit removal/reset");
  const bool admission_owner_ok = TestMeshAdmissionOwnerLifetime(registry, definitions.get());
  const bool admission_debt_ok = TestCacheMeshAdmissionDebt(registry, definitions.get());
  Expect(TestCaptureStoreDemandLifetime(registry, definitions.get()), "capture store outcomes retain demand and publish current successor");
  Expect(admission_owner_ok && admission_debt_ok, "mesh admission rejects preserve credits owner and executable current debt");
  TestForgottenMeshJobLifetime(registry, definitions.get());
  TestCacheMeshRemovalLifetime(registry, definitions.get());
  TestCacheMeshRemovalLifetime(registry, definitions.get(), true);
  TestCacheMeshCancellationLifetime(registry, definitions.get());
  TestCertifiedGeometrySurvivesInflightLight(registry, definitions.get());
  TestScreenRayFirstPublication(registry, definitions.get());
  TestScreenRayFirstPublication(registry, definitions.get(), 1);
  TestScreenRayFirstPublication(registry, definitions.get(), 2);
  TestPublishedLightRefreshLifecycle(registry, definitions.get());
  TestPublishedLightRefreshFairness(registry, definitions.get());
  TestGeometryWaitsForPhysicalLight(registry, definitions.get());
  TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false, false,
                                    true);
  TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false, false,
                                    true, true);
  TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false, true);
  TestGeometryWaitsForPhysicalLight(registry, definitions.get(), false,
                                   false, false, false, true);
  TestGeometryLightAdmissionRefusal(registry, definitions.get());
  TestReturnedMeshAdmissionRefusal(registry, definitions.get());
  TestSynchronousMeshDeliveryRefusal(registry, definitions.get());
  TestSynchronousMeshBuildRefusal(registry, definitions.get());
  TestColdSynchronousMeshAdmissionRefusal(registry, definitions.get());
  TestSynchronousBakedAndLegacyRefusal(registry, /*baseline=*/false);
  TestColdBakedAndLegacyAdmissionRefusal(registry);
  TestSynchronousBakedFollowUpRefusal(registry);
  TestGeometryLightQueueCapacity(registry, definitions.get());
  TestFirstComputedLightPublication(registry, definitions.get());
  TestCrossLightArtifactTransport(registry, definitions.get());
  TestWorldDemandIsolation();

  std::cout << kTestName << ": OK" << std::endl;
  return 0;
}
