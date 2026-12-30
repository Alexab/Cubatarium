#include "Render/Mesh/ChunkMeshCacheHelpers.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/MeshCaptureWorker.h"
#include "Render/Mesh/MeshScheduleBudget.h"
#include "World/Diagnostics/Profile.h"
#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "World/Mesh/Contracts/MeshPublishContract.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <new>
#include <sstream>
#include <vector>

namespace cutum
{
using namespace mesh_cache_detail;
void UChunkMeshCache::CaptureDirtyRevisitSnapshot()
{
  PrevDirtyForRevisit.clear();
  constexpr size_t kRevisitCap = 512;
  try
  {
    for (const glm::ivec3 &coord : Dirty.Pending())
    {
      if (PrevDirtyForRevisit.size() >= kRevisitCap)
        break;
      PrevDirtyForRevisit.insert(coord);
    }
  }
  catch (const std::bad_alloc &)
  {
    // Revisit statistics are optional. Discard an incomplete sample.
    PrevDirtyForRevisit.clear();
  }
}

int UChunkMeshCache::GetAsyncInFlightCount() const
{
  return GetAsyncBuilderInFlightCount() +
         static_cast<int>(GpuExtractInFlight.size());
}

int UChunkMeshCache::GetAsyncBuilderInFlightCount() const
{
  return AsyncBuilder ? AsyncBuilder->GetInFlightCount() : 0;
}

size_t UChunkMeshCache::GetMeshCompletedSize() const
{
  return AsyncBuilder ? AsyncBuilder->GetCompletedSize() : 0;
}

size_t UChunkMeshCache::GetMeshCompletedCapacity() const
{
  return AsyncBuilder ? AsyncBuilder->GetCompletedCapacity() : 0;
}

uint64_t UChunkMeshCache::GetMeshCompletedDiscardedOverflow() const
{
  return AsyncBuilder ? AsyncBuilder->GetCompletedDiscardedOverflow() : 0;
}

void UChunkMeshCache::SetMeshCompletedCapacity(size_t cap)
{
  EnsureAsyncBuilder();
  if (AsyncBuilder)
  {
    AsyncBuilder->SetCompletedCapacity(cap);
  }
}

uint64_t UChunkMeshCache::GetMeshDiscardedLateCount() const
{
  if (!AsyncBuilder)
  {
    return 0;
  }
  return AsyncBuilder->GetDiscardedLateCount();
}

uint64_t UChunkMeshCache::GetMeshDiscardedLateEpochCount() const
{
  if (!AsyncBuilder)
  {
    return 0;
  }
  return AsyncBuilder->GetDiscardedLateEpochCount();
}

uint64_t UChunkMeshCache::GetMeshDiscardedLateJobMismatchCount() const
{
  if (!AsyncBuilder)
  {
    return 0;
  }
  return AsyncBuilder->GetDiscardedLateJobMismatchCount();
}

bool UChunkMeshCache::TryTransferMeshRetryToDirty(const UBlockWorld &world,
                                                 glm::ivec3 coord,
                                                 bool bump_revision)
{
  try
  {
    if (!IsPendingGpuApply(coord) && GpuExtractInFlight.count(coord) == 0)
    {
      // Keep orphan metadata until the existing request is restored. The
      // recovery path skips same-frame admission and active-job coalescing.
      const auto reason = bump_revision ? MeshRevisionBumpReason::PriorityDirtyEnqueued
                                        : MeshRevisionBumpReason::PriorityWorldCoreRepair;
      MarkDirtyPriorityImpl(coord, reason, bump_revision, /*orphaned_retry=*/true);
      if (ActiveMeshSourceRevision.count(coord) && world.GetChunkManager().HasChunk(coord))
      {
        auto &demand = GetRenderDemandStore();
        const auto *record = demand.Find(coord);
        if (record && record->world_epoch == CaptureStore.WorldEpoch() &&
            record->incarnation == ChunkIncarnationAtBridge(world, coord))
          demand.NoteInstallResult(coord, InstallResult::RejectedRetryable, 0, 0,
                                   DemandActiveAttemptId(demand, coord));
      }
      ActiveMeshSourceRevision.erase(coord);
      RemeshAfterApply.erase(coord);
      ScheduledThisFrame_.erase(coord);
    }
    else
      MarkDirtyPriority(coord);
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  return true;
}

void UChunkMeshCache::ConsumeMeshOverflowRetries(const UBlockWorld &world)
{
  for (const auto &retry : AsyncBuilder->SnapshotOverflowRetries())
  {
    if (!AsyncBuilder->OwnsOverflowRetry(retry))
      continue;
    if (!TryTransferMeshRetryToDirty(world, retry.coord))
      break;
    AsyncBuilder->AcknowledgeOverflowRetry(retry);
  }
}

void UChunkMeshCache::ConsumeDiscardedMeshRetries(const UBlockWorld &world)
{
  for (const auto &retry : AsyncBuilder->SnapshotDiscardedRetries())
  {
    if (!AsyncBuilder->OwnsDiscardedRetry(retry))
      continue;
    const auto coord = retry.coord;
    const bool soft_held = IsSoftDeferHeld(coord);
    const bool repair = ActiveMeshSourceRevision.count(coord) ||
        ShouldRequeueAfterMeshDiscardBridge(HasDrawableGreedyMesh(coord), soft_held,
                                      ChunkHasFullyDarkFace(coord),
                                      soft_held ? GetSoftDeferHeldAge(coord) : 0);
    if (repair && !TryTransferMeshRetryToDirty(world, coord))
      break;
    AsyncBuilder->AcknowledgeDiscardedRetry(retry);
  }
}

void UChunkMeshCache::ClearSynchronousMeshDelivery()
{
  if (SynchronousMeshDeliveryApplying_)
  {
    SynchronousMeshDeliveryCancelled_ = true;
    return;
  }
  SynchronousMeshDelivery_.reset();
  SynchronousMeshDeliveryRegistered_ = false;
  SynchronousMeshDeliveryCancelled_ = false;
}

int UChunkMeshCache::DrainSynchronousMeshDelivery(const UBlockWorld &world,
                                                  UBlockRegistry &registry)
{
  if (!SynchronousMeshDelivery_ || SynchronousMeshDeliveryApplying_)
    return 0;
  auto &result = *SynchronousMeshDelivery_;
  const auto coord = result.coord;
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  if (!chunk)
  {
    if (SynchronousMeshDeliveryRegistered_)
      ActiveMeshSourceRevision.erase(coord);
    ClearSynchronousMeshDelivery();
    return 0;
  }
  if (!MeshCaptureOwnerStillCurrent(world, result.sourceWorldEpoch,
                                    result.sourceCaptureGeneration,
                                    result.lightInputs) ||
      result.sourceRevision != MeshRevisions.Current(coord))
  {
    if (TryTransferMeshRetryToDirty(world, coord))
      ClearSynchronousMeshDelivery();
    return 0;
  }
  if (!SynchronousMeshDeliveryRegistered_)
  {
    try
    {
      auto &demand = GetRenderDemandStore();
      demand.NoteDemand(coord, result.sourceRevision, chunk->GetLightFieldRevision(),
                        0, 0.0, result.sourceWorldEpoch, chunk->GetIncarnation());
      if (world.HasCompleteLightSamplingCalculation(coord, world.GetCurrentLightCatalog()))
        demand.NoteLightCalculationSettled(
            coord, result.sourceWorldEpoch, chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      ActiveMeshSourceRevision.insert_or_assign(coord, result.sourceRevision);
    }
    catch (const std::bad_alloc &)
    {
      LastApplyWasRetainedPrior_ = true;
      return 0;
    }
    SynchronousMeshDeliveryRegistered_ = true;
  }
  bool refused = false;
  const auto before = GetPublishCount(coord);
  SynchronousMeshDeliveryApplying_ = true;
  try
  {
    ApplyMeshResult(world, registry, std::move(result), &refused);
  }
  catch (...)
  {
    SynchronousMeshDeliveryApplying_ = false;
    if (SynchronousMeshDeliveryCancelled_)
      ClearSynchronousMeshDelivery();
    throw;
  }
  SynchronousMeshDeliveryApplying_ = false;
  if (!refused || SynchronousMeshDeliveryCancelled_)
  {
    ClearSynchronousMeshDelivery();
    const auto mesh = GreedyCache.find(coord);
    if (mesh != GreedyCache.end())
    {
      const auto sequence = mesh->second.PendingNotice.sequence;
      for (const auto stage : {MeshNoticeStage::GeometryDirty, MeshNoticeStage::Boundary,
                               MeshNoticeStage::Coverage, MeshNoticeStage::LitDrawable,
                               MeshNoticeStage::LitPending, MeshNoticeStage::Repair})
        DispatchMeshPublicationNotice(world, coord, sequence, stage);
    }
  }
  else
    LastApplyWasRetainedPrior_ = true;
  return GetPublishCount(coord) != before;
}

void UChunkMeshCache::DropReturnedMeshResult(glm::ivec3 coord)
{
  if (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord)
    ClearSynchronousMeshDelivery();
  ReturnedMeshResults_.erase(std::remove_if(ReturnedMeshResults_.begin(),
      ReturnedMeshResults_.end(), [&](const auto &result)
      {
        if (result.coord != coord)
          return false;
        if (result.jobId)
          UJobStageTrace::NoteTerminal(result.stageTrace, JobStage::Cancelled,
                                       JobTerminalReason::JobIdentityReplaced);
        return true;
      }), ReturnedMeshResults_.end());
}

void UChunkMeshCache::ClearReturnedMeshResults(JobTerminalReason reason)
{
  ++MeshDeliveryReset_;
  SynchronousDirtyCursor_ = {};
  SynchronousDirtyNext_ = {};
  SynchronousDirtyRemeshNext_ = false;
  ClearSynchronousMeshDelivery();
  for (const auto &result : ReturnedMeshResults_)
    if (result.jobId)
      UJobStageTrace::NoteTerminal(result.stageTrace, JobStage::Cancelled, reason);
  ReturnedMeshResults_.clear();
}

void UChunkMeshCache::RequestCpuSettingsRetirement()
{
  CpuSettingsRetirementPending_ = CpuSettingsRetirementPending_ ||
      MeshCompletionBatchApplying_ || SynchronousMeshDelivery_ ||
      !ReturnedMeshResults_.empty() || !GeometryAwaitingLight_.empty() ||
      !ActiveMeshSourceRevision.empty() ||
      !PendingCaptureSet_.empty() || !PendingCaptureReady_.empty() ||
      (AsyncBuilder && AsyncBuilder->HasPendingWork());
}

int UChunkMeshCache::DrainMeshCompletions(const UBlockWorld &world,
                                         UBlockRegistry &registry,
                                         int max_count, int &completed)
{
  if (MeshCompletionBatchApplying_)
    return 0;
  MeshCompletionBatchApplying_ = true;
  struct BatchDeliveryGuard
  {
    bool &applying;
    ~BatchDeliveryGuard() { applying = false; }
  };
  const BatchDeliveryGuard guard{MeshCompletionBatchApplying_};

  int consumed = 0;
  while (consumed < max_count)
  {
    // Binding preparation can reenter cache lifecycle code. Keep references
    // stable in the local batch until that callback returns.
    std::vector<MeshBuildResult> batch;
    if (ReturnedMeshResults_.empty())
    {
      // Retire any empty caller backing before allocating a fresh batch.
      std::vector<MeshBuildResult>().swap(ReturnedMeshResults_);
      const int take = std::min(kMeshDeliveryBatchSize, max_count - consumed);
      static const bool trace_enabled =
          IsEnvironmentFlagEnabledUncached("CUBATARIUM_MESH_DRAIN_PREPARATION");
      const bool trace = StlSourceStorage::SupportedProfile() && trace_enabled &&
                         MeshDrainStorageSamples_ < 8;
      const auto frame = trace ? UJobStageTrace::GetStreamingFrameEpoch() : 0;
      if (trace &&
          (MeshDrainStorageSamples_ < 4 || frame >= NextMeshDrainSampleFrame_))
      {
        UAsyncMeshBuilder::DrainPreparationStorage storage;
        batch = AsyncBuilder->DrainCompleted(take, &storage);
        ObserveMeshDrainPreparation(storage, frame);
      }
      else
      {
        batch = AsyncBuilder->DrainCompleted(take);
      }
    }
    else
      batch.swap(ReturnedMeshResults_);
    if (batch.empty())
      break;
    const auto reset = MeshDeliveryReset_;
    auto next = batch.begin();
    for (; next != batch.end() && consumed < max_count; ++next)
    {
      bool refused = false;
      {
        const ActiveMeshDelivery active{batch, static_cast<size_t>(next - batch.begin())};
        struct ActiveDeliveryGuard
        {
          const ActiveMeshDelivery *&slot;
          ~ActiveDeliveryGuard() { slot = nullptr; }
        };
        const ActiveDeliveryGuard delivery_guard{ActiveMeshDelivery_};
        ActiveMeshDelivery_ = &active;
        const auto publication_before = GetPublishCount(next->coord);
        const bool decoded_flat =
            world.GetLightingConfigurationIdentity() == static_cast<uint64_t>(LightingMode::Flat) &&
            next->lightInputs == MeshLightInputs::Baked &&
            !next->GpuExtractPending && !next->PendingSnapshot;
        try { ApplyMeshResult(world, registry, std::move(*next), &refused); }
        catch (const std::bad_alloc &)
        {
          const auto owner = ActiveMeshSourceRevision.find(next->coord);
          if (!decoded_flat || GetPublishCount(next->coord) != publication_before ||
              owner == ActiveMeshSourceRevision.end() || owner->second != next->sourceRevision)
            throw;
          // Return the same uncommitted completion with its credit; the next
          // ordinary drain retries validation without rebuilding voxel data.
          refused = true;
          LastApplyWasRetainedPrior_ = true;
        }
      }
      if (!refused)
      {
        // A terminal result can still own an expanded candidate. Retire it
        // before applying the next item, and release its credit afterwards.
        std::vector<GreedyMeshBatch>().swap(next->batches);
        next->crossCenters.clear();
        next->PendingSnapshot.reset();
        next->ResultCredit.reset();
        ++consumed;
        completed += !LastApplyWasRetainedPrior_;
      }
      if (reset != MeshDeliveryReset_)
      {
        if (!refused)
          ++next;
        for (; next != batch.end(); ++next)
          if (next->jobId)
            UJobStageTrace::NoteTerminal(next->stageTrace, JobStage::Cancelled,
                                         JobTerminalReason::SubmissionEpochChanged);
        return consumed;
      }
      if (refused)
        break;
      if (CpuSettingsRetirementPending_ || PendingKeepDirtyCancellation_)
      {
        ++next;
        break;
      }
    }
    if (next != batch.end())
    {
      batch.erase(batch.begin(), next);
      ReturnedMeshResults_.swap(batch);
      break;
    }
    if (CpuSettingsRetirementPending_ || PendingKeepDirtyCancellation_)
      break;
  }
  return consumed;
}

UChunkMeshCache::AsyncDrainStats UChunkMeshCache::DrainAsyncMeshResults(UBlockWorld &world,
                                            UBlockRegistry &registry,
                                            int max_per_frame, bool idle_progress)
{
  if (!ConfigureCapturePolicy(world))
    return {};
  AdmitDeferredSynchronousMeshes(world, max_per_frame);
  DrainMeshPublicationNotices(world, max_per_frame);
  const auto delivery = MeshDeliveryBudgetAsyncFlagsBridge(max_per_frame);
  if (delivery.Baked)
    DrainBakedMeshFollowUp(world);
  if (delivery.Sync)
    DrainSynchronousMeshDelivery(world, registry);
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return {};
  }
  ConsumeMeshOverflowRetries(world);
  ConsumeDiscardedMeshRetries(world);
  // Q8: soft shared deadline on apply. Hole/deep keep applying (visual floor).
  const bool apply_critical =
      WorkAdmission.mode == MeshWorkAdmission::Mode::HoleDrain ||
      WorkAdmission.mode == MeshWorkAdmission::Mode::DeepBacklog;
  if (UFrameDeadline::ShouldDeferProducer(apply_critical))
  {
    // Share the existing frame unit. Only attempt one already-built result,
    // leaving lighting follow-up and all other exhausted work deferred.
    if (!idle_progress || max_per_frame <= 0 ||
        WorkAdmission.mode != MeshWorkAdmission::Mode::Normal ||
        WorkAdmission.enforce_schedule_lanes || MeshCompletionBatchApplying_ ||
        (ReturnedMeshResults_.empty() && GetMeshCompletedSize() == 0) ||
        UFrameDeadline::ShouldDeferProducer(true))
      return {0, 0, true};
    auto &deadline = UFrameDeadline::Get();
    const int before = deadline.CriticalUnitExceededN();
    int completed = 0;
    int consumed = 0;
    {
      struct FinishUnit
      {
        ~FinishUnit() { UFrameDeadline::NoteCriticalUnitFinished(); }
      } finish;
      consumed = DrainMeshCompletions(world, registry, 1, completed);
    }
    return {consumed, completed, false, true, deadline.LastCriticalUnitMs(),
            deadline.CriticalUnitExceededN() > before};
  }
  (void)DrainGeometryAwaitingLight(world, registry, max_per_frame);
  int completed = 0;
  const int consumed = DrainMeshCompletions(world, registry, max_per_frame, completed);
  return {consumed, completed, false};
}

void UChunkMeshCache::ResetImmediateMeshStats()
{
  LastMeshImmediateMs = 0.0;
  LastMeshImmediateCount = 0;
}

void UChunkMeshCache::RebuildChunkImmediate(const UBlockWorld &world,
                                            UBlockRegistry &registry,
                                            glm::ivec3 chunkCoord)
{
  const auto t0 = std::chrono::high_resolution_clock::now();
  if (SynchronousMeshDelivery_ &&
      (SynchronousMeshDeliveryApplying_ || SynchronousMeshDelivery_->coord != chunkCoord))
  {
    // An explicit edit must invalidate even a same-coordinate delivery that
    // is currently returning from a binding callback.
    if (const auto *chunk = world.GetChunkManager().GetChunk(chunkCoord))
    {
      if (!TryAdmitSynchronousMesh(*chunk, /*immediate=*/true, /*promote_priority=*/true))
        return;
    }
    InvalidateInFlightMeshBuild(chunkCoord, MeshRevisionBumpReason::InvalidateImmediateRebuild);
    return;
  }
  MeshScheduleBudget::Begin(MeshScheduleBudget::Pass::Immediate, 1);
  if (TryRebuildSynchronousChunk(world, registry, chunkCoord, /*immediate=*/true) !=
      SynchronousRebuildResult::Processed)
    return;
  InvalidateVisibleList();
  LastMeshImmediateMs += std::chrono::duration<double, std::milli>(
                             std::chrono::high_resolution_clock::now() - t0)
                             .count();
  ++LastMeshImmediateCount;
}
void UChunkMeshCache::RebuildChunkLegacy(
    const UBlockWorld &world, UBlockRegistry &registry, glm::ivec3 chunkCoord,
    std::vector<FaceInstance> &chunkInstances)
{
  const UChunk *chunk = world.GetChunkManager().GetChunk(chunkCoord);
  if (!chunk)
  {
    return;
  }
  for (int z = 0; z < CHUNK_SIZE; ++z)
  {
    for (int y = 0; y < CHUNK_SIZE; ++y)
    {
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const glm::ivec3 local(x, y, z);
        const BlockId Id = chunk->GetBlockLocal(local);
        if (!registry.IsSolid(Id))
        {
          continue;
        }
        const glm::ivec3 worldPos(chunkCoord.x * CHUNK_SIZE + x,
                                  chunkCoord.y * CHUNK_SIZE + y,
                                  chunkCoord.z * CHUNK_SIZE + z);
        if (IsFullyEnclosed(world, worldPos))
        {
          continue;
        }
        FaceInstance instance;
        instance.Id = Id;
        instance.model = glm::translate(glm::mat4(1.0f), BlockCenter(worldPos));
        chunkInstances.push_back(instance);
      }
    }
  }
}
bool UChunkMeshCache::TryAdmitSynchronousMesh(const UChunk &chunk, bool immediate,
                                            bool promote_priority)
{
  auto &link = chunk.MeshAdmission;
  if (link.owner == &DeferredSynchronousMeshes)
    return false;
  const glm::ivec3 coord = chunk.GetCoord();
  try
  {
    if (promote_priority || !Dirty.Contains(coord))
      Dirty.MarkDirtyPriority(coord);
    return true;
  }
  catch (const std::bad_alloc &)
  {
    if (Dirty.Contains(coord))
      return true;
    // Each live world has one renderer. Do not take an existing link away
    // from a different cache using the same fixture world.
    if (link.owner)
      throw;
    link.Append(DeferredSynchronousMeshes, chunk);
    if (immediate)
    {
      try
      {
        // Retire any build with pre-edit inputs while the resident section
        // keeps the replacement request.
        InvalidateInFlightMeshBuild(coord, MeshRevisionBumpReason::InvalidateDeferredEdit);
      }
      catch (const std::bad_alloc &)
      {
        // A first source revision can be assigned after Dirty admits the work.
      }
    }
    return false;
  }
}

void UChunkMeshCache::AdmitDeferredSynchronousMeshes(const UBlockWorld &world, int budget)
{
  auto &root = DeferredSynchronousMeshes;
  const auto visits = MeshScheduleBudget::Begin(MeshScheduleBudget::Pass::Deferred, SIZE_MAX, budget);
  for (size_t n = 0; n < visits && !root.Empty(); ++n)
  {
    auto &link = *root.next;
    const auto &chunk = *link.chunk;
    const auto coord = chunk.GetCoord();
    if (world.GetChunkManager().GetChunk(coord) != &chunk)
    {
      link.Unlink();
      continue;
    }
    try
    {
      if (!Dirty.Contains(coord))
        Dirty.MarkDirtyPriority(coord);
    }
    catch (const std::bad_alloc &)
    {
      link.Append(root, chunk);
      break;
    }
    link.Unlink();
  }
}

void UChunkMeshCache::DropDeferredSynchronousMeshes(glm::ivec3 first, int max_y)
{
  auto &root = DeferredSynchronousMeshes;
  for (auto *link = root.next; link != &root;)
  {
    auto *next = link->next;
    const auto coord = link->chunk->GetCoord();
    if (coord.x == first.x && coord.z == first.z && first.y <= coord.y && coord.y <= max_y)
      link->Unlink();
    link = next;
  }
}

void UChunkMeshCache::DropBakedMeshFollowUp(glm::ivec3 first, int max_y)
{
  if (BakedMeshFollowUp_)
  {
    const auto coord = BakedMeshFollowUp_->coord;
    if (coord.x == first.x && coord.z == first.z && first.y <= coord.y && coord.y <= max_y)
      BakedMeshFollowUp_.reset();
  }
}

void UChunkMeshCache::DrainBakedMeshFollowUp(const UBlockWorld &world)
{
  if (!BakedMeshFollowUp_ || ApplyingBakedMeshFollowUp_)
    return;
  ApplyingBakedMeshFollowUp_ = true;
  struct Finish { bool &applying; ~Finish() { applying = false; } } finish{ApplyingBakedMeshFollowUp_};
  using Step = BakedMeshFollowUp::Step;
  try
  {
    while (BakedMeshFollowUp_)
    {
      const auto pending = *BakedMeshFollowUp_;
      const auto coord = pending.coord;
      if (pending.world_epoch != CaptureStore.WorldEpoch() ||
          pending.capture_generation != CaptureStore.CapturePolicyGeneration() ||
          pending.incarnation != ChunkIncarnationAtBridge(world, coord) ||
          pending.publish_count != GetPublishCount(coord))
      {
        BakedMeshFollowUp_.reset();
        return;
      }
      switch (pending.step)
      {
      case Step::FaceDebt:
        NoteFaceDebtOverlayMask(coord, pending.missing_faces);
        break;
      case Step::Demand:
        if (kChunkDemandShadow())
        {
          auto &demand = GetRenderDemandStore();
          const auto revs = GetMeshPublishRevs(coord);
          demand.BindIdentity(coord, pending.world_epoch, pending.incarnation);
          const uint64_t attempt = DemandActiveAttemptId(demand, coord);
          const uint64_t coverage = DemandCoverageGenToPublish(demand, coord);
          demand.NoteInstallResult(coord, InstallResult::Published, revs.geom_rev,
                                   revs.light_rev, attempt, coverage);
          JobStageSpan span{};
          span.cx = coord.x;
          span.cy = coord.y;
          span.cz = coord.z;
          span.stage = JobStage::Published;
          span.outcome = static_cast<uint8_t>(InstallResult::Published);
          span.attempt_id = attempt;
          span.published_rev = revs.geom_rev;
          span.published_light_rev = revs.light_rev;
          span.source_geom_rev = revs.geom_rev;
          span.source_light_rev = revs.light_rev;
          (void)StampChunkRenderDemandTrace(span, demand, coord);
          UJobStageTrace::Note(span);
        }
        break;
      case Step::Boundary:
        NoteBoundaryOverlayPublished(coord, pending.missing_faces);
        break;
      case Step::Coverage:
        if (pending.first_coverage && OnFirstDrawableCoverage)
          OnFirstDrawableCoverage(coord);
        break;
      case Step::LitDrawable:
        if (pending.lit_drawable && OnLitDrawableCommitted)
          OnLitDrawableCommitted(coord);
        break;
      case Step::PackedSuccessor:
        if (pending.keep_packed)
        {
          const bool pending_gpu = IsPendingGpuApply(coord);
          if (pending_gpu && pending.prefer_gpu)
            PreferKickPendingGpuQueued(coord);
          else if (!pending_gpu && !Dirty.Contains(coord) && !HasInflightMeshBuild(coord) &&
                   RemeshAfterApply.count(coord) == 0)
            MarkDirtyPriority(coord);
        }
        break;
      case Step::LitPending:
        if (pending.notify_lit && OnLitPendingNeeded)
          OnLitPendingNeeded(coord);
        BakedMeshFollowUp_.reset();
        return;
      }
      if (BakedMeshFollowUp_)
        BakedMeshFollowUp_->step = static_cast<Step>(static_cast<int>(pending.step) + 1);
    }
  }
  catch (const std::bad_alloc &)
  {
    // The installed mesh owns its draw references. The normal drain retries
    // only the pending notification for this exact publication.
  }
}

UChunkMeshCache::SynchronousRebuildResult UChunkMeshCache::TryRebuildSynchronousChunk(
    const UBlockWorld &world, UBlockRegistry &registry, glm::ivec3 coord,
    bool immediate)
{
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  if (chunk && !TryAdmitSynchronousMesh(*chunk, immediate))
    return SynchronousRebuildResult::DeferredCoordinate;

  bool physical = false;
  try
  {
    // A completion built before an explicit edit must never overwrite it.
    if (immediate)
      InvalidateInFlightMeshBuild(coord, MeshRevisionBumpReason::InvalidateImmediateEdit);
    if (!ConfigureCapturePolicy(world))
      return SynchronousRebuildResult::DeferredBatch;
    physical = CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField;
    if (BakedMeshFollowUp_ || ApplyingBakedMeshFollowUp_)
      return SynchronousRebuildResult::DeferredBatch;
    RebuildChunk(world, registry, coord, physical);
  }
  catch (const std::bad_alloc &)
  {
    if (!Dirty.Contains(coord))
      throw;
    // The original lane, priority and age survive partial mesh construction.
    // The normal scheduler retries without allocating a replacement ticket.
    return SynchronousRebuildResult::DeferredCoordinate;
  }
  if (physical && SynchronousMeshDelivery_)
    DrainSynchronousMeshDelivery(world, registry);
  if (BakedMeshFollowUp_)
    DrainBakedMeshFollowUp(world);
  return SynchronousRebuildResult::Processed;
}

UChunkMeshCache::MeshDeliveryStorage UChunkMeshCache::InspectMeshDeliveryStorage() const
{
  MeshDeliveryStorage out;
  StlSourceStorage slots, prefix, current, suffix, parked, ready_slots, ready_backing, inactive;
  if (ActiveMeshDelivery_)
  {
    const auto &[batch, index] = *ActiveMeshDelivery_;
    out.active_index = index;
    out.local_count = batch.size();
    out.local_capacity = batch.capacity();
    slots.VectorBacking(batch);
    for (size_t i = 0; i < batch.size(); ++i)
    {
      const auto &result = batch[i];
      AddMeshResultBacking(i < index ? prefix : i == index ? current : suffix, result);
      if (i < index)
        out.prefix_payloads += result.batches.capacity() != 0 || !result.crossCenters.empty() ||
                               result.PendingSnapshot || result.ResultCredit;
    }
  }
  out.parked_count = ReturnedMeshResults_.size();
  parked.VectorBacking(ReturnedMeshResults_);
  for (const auto &result : ReturnedMeshResults_)
    AddMeshResultBacking(parked, result);
  if (AsyncBuilder)
    AsyncBuilder->InspectCompletedStorage(
        [&](size_t capacity) {
          out.ready_capacity = capacity;
          ready_slots.Buffer(capacity, sizeof(MeshBuildResult));
        }, [&](const MeshBuildResult &result, bool ready) {
          out.ready_count += ready;
          out.inactive_count += !ready;
          out.ready_credits += ready && result.ResultCredit && result.ResultCredit->Held();
          AddMeshResultBacking(ready ? ready_backing : inactive, result);
        });
  out.slots = slots.bytes;
  out.prefix = prefix.bytes;
  out.current = current.bytes;
  out.suffix = suffix.bytes;
  out.parked = parked.bytes;
  out.ready_slots = ready_slots.bytes;
  out.ready_backing = ready_backing.bytes;
  out.inactive_backing = inactive.bytes;
  return out;
}

void UChunkMeshCache::ObserveMeshDrainPreparation(
    const UAsyncMeshBuilder::DrainPreparationStorage &storage, uint64_t frame) noexcept
{
  if (!storage.prepared)
    return;
  try
  {
    // These publication-thread owners have not changed since preparation.
    // The worker ring and retry table were observed before it under lock.
    const auto retained = InspectPublicationBacking();
    for (const auto &part : {storage.ring_slots, storage.ready_backing, storage.inactive_backing,
                            storage.task_allocator, retained.published_cpu, retained.awaiting_cpu,
                            retained.returned_cpu, retained.synchronous_delivery_cpu,
                            retained.packed_delivery_cpu, retained.gpu_pending_host,
                            retained.capture_cache.backing})
      if (!part.supported || part.overflow)
        return;
    std::ostringstream out;
    out << "{\"schema\":\"mesh-drain-preparation.v1\""
        << ",\"cache\":" << reinterpret_cast<uintptr_t>(this)
        << ",\"world_epoch\":" << CaptureStore.WorldEpoch()
        << ",\"frame_epoch\":" << frame
        << ",\"sample\":" << MeshDrainStorageSamples_ + 1
        << ",\"first_job\":" << storage.first_job
        << ",\"last_job\":" << storage.last_job
        << ",\"preparation\":{\"take\":" << storage.take
        << ",\"stale\":" << storage.stale
        << ",\"staged\":" << storage.staged
        << ",\"result_shell_bytes\":" << sizeof(MeshBuildResult)
        << ",\"terminal_event_bytes\":" << storage.terminal_event_bytes
        << ",\"retry_entries_before\":" << storage.retry_entries
        << ",\"retry_buckets_before\":" << storage.retry_buckets_before
        << ",\"retry_buckets_after\":" << storage.retry_buckets_after
        << ",\"ring_slots\":" << storage.slot_capacity
        << ",\"ring_ready\":" << storage.ready
        << ",\"ring_inactive\":" << storage.inactive
        << ",\"ring_slot_bytes\":" << storage.ring_slots.requested
        << ",\"ring_ready_backing_bytes\":" << storage.ready_backing.requested
        << ",\"ring_inactive_backing_bytes\":" << storage.inactive_backing.requested
        << ",\"job_table_bytes\":" << storage.job_table_bytes
        << ",\"retry_table_bytes\":" << storage.retry_table_bytes
        << ",\"mesh_task_bytes\":" << storage.mesh_task_bytes
        << ",\"mesh_task_allocator_bytes\":" << storage.task_allocator.requested
        << "},\"retained_mesh\":{\"published_cpu_bytes\":" << retained.published_cpu.requested
        << ",\"awaiting_cpu_bytes\":" << retained.awaiting_cpu.requested
        << ",\"returned_cpu_bytes\":" << retained.returned_cpu.requested
        << ",\"synchronous_delivery_cpu_bytes\":" << retained.synchronous_delivery_cpu.requested
        << ",\"packed_delivery_cpu_bytes\":" << retained.packed_delivery_cpu.requested
        << ",\"gpu_pending_cpu_bytes\":" << retained.gpu_pending_host.requested
        << ",\"capture_cache_entries\":" << retained.capture_cache.entries
        << ",\"capture_cache_bytes\":" << retained.capture_cache.backing.requested << "}}";
    CubatariumLogInfo("MeshDrainPreparation", out.str());
    ++MeshDrainStorageSamples_;
    NextMeshDrainSampleFrame_ = frame + 60;
  }
  catch (const std::exception &)
  {
    // The trace never owns the delivery.
  }
}

void UChunkMeshCache::ObserveGpuBatchReadbackStorage(
    const MeshBuildResult &result, size_t old_output_capacity) noexcept
{
  try
  {
    const auto greedy = GreedyCache.find(result.coord);
    const auto legacy = Cache.find(result.coord);
    const bool prior_draw = greedy != GreedyCache.end() && greedy->second.PublishCount &&
        (!greedy->second.batches.empty() || HasCrossInstances(greedy->second.crossCenters));
    auto &count = GpuBatchStorageSampleCounts[prior_draw];
    if (count == 4)
      return;
    StlSourceStorage delivered;
    delivered.VectorBacking(result.batches);
    size_t rectangles = 0;
    for (const auto &batch : result.batches)
    {
      rectangles += batch.indices.size() / 6;
      delivered.VectorBacking(batch.vertices);
      delivered.VectorBacking(batch.indices);
    }
    const auto readback = GpuOpaqueBatchReadbackStorageUpper(rectangles, result.batches.size());
    if (!readback.supported)
      return;

    StlSourceStorage owner, prior;
    owner.Add(sizeof(MeshBuildResult) + sizeof(ChunkMeshSnapshot));
    if (result.ResultCredit)
      owner.Add(sizeof(UPipelineCreditGuard));
    owner.Buffer(old_output_capacity, sizeof(GreedyMeshBatch));
    owner.Hash(result.crossCenters);
    for (const auto &entry : result.crossCenters)
      owner.VectorBacking(entry.second);
    if (greedy != GreedyCache.end())
      AddMeshCpuBacking(prior, greedy->second.batches, greedy->second.crossCenters);
    if (legacy != Cache.end())
      prior.VectorBacking(legacy->second);
    auto joined = readback;
    NameStorageAdd(joined, owner.bytes.requested);
    NameStorageAdd(joined, prior.bytes.requested);
    if (joined.overflow || owner.bytes.overflow || prior.bytes.overflow ||
        delivered.bytes.overflow || delivered.bytes.requested > readback.requested)
      return;
    const auto &snapshot = *result.PendingSnapshot;
    std::ostringstream out;
    out << "{\"schema\":\"gpu-batch-readback-storage.v1\""
        << ",\"cache\":" << reinterpret_cast<uintptr_t>(this)
        << ",\"world_epoch\":" << result.sourceWorldEpoch
        << ",\"capture_generation\":" << result.sourceCaptureGeneration
        << ",\"source_revision\":" << result.sourceRevision
        << ",\"coord\":[" << result.coord.x << ',' << result.coord.y << ',' << result.coord.z << ']'
        << ",\"job_id\":" << result.jobId << ",\"sample\":" << count + 1
        << ",\"prior_draw\":" << (prior_draw ? "true" : "false")
        << ",\"prior_cpu_bytes\":" << prior.bytes.requested
        << ",\"snapshot_bytes\":" << sizeof(snapshot)
        << ",\"result_owners_bytes\":" << owner.bytes.requested
        << ",\"rectangles\":" << rectangles << ",\"materials\":" << result.batches.size()
        << ",\"delivered_bytes\":" << delivered.bytes.requested
        << ",\"readback_upper_bytes\":" << readback.requested
        << ",\"joined_upper_bytes\":" << joined.requested;
    if (ActiveMeshDelivery_ && &ActiveMeshDelivery_->batch[ActiveMeshDelivery_->index] == &result)
    {
      const auto delivery = InspectMeshDeliveryStorage();
      if (delivery.slots.requested < sizeof(MeshBuildResult) ||
          delivery.local_capacity > kMeshDeliveryBatchSize || delivery.prefix_payloads)
        return;
      auto with_delivery = joined;
      // The prior subtotal already owns the active result's inline shell.
      NameStorageAdd(with_delivery, delivery.slots.requested - sizeof(MeshBuildResult));
      for (const auto part : {delivery.prefix, delivery.suffix, delivery.parked,
                              delivery.ready_slots, delivery.ready_backing, delivery.inactive_backing})
      {
        with_delivery.supported &= part.supported;
        with_delivery.overflow |= part.overflow;
        NameStorageAdd(with_delivery, part.requested);
      }
      if (!with_delivery.supported || with_delivery.overflow)
        return;
      out << ",\"delivery\":{\"active_index\":" << delivery.active_index
          << ",\"local_count\":" << delivery.local_count
          << ",\"local_capacity\":" << delivery.local_capacity
          << ",\"parked_count\":" << delivery.parked_count
          << ",\"result_shell_bytes\":" << sizeof(MeshBuildResult)
          << ",\"local_slots_bytes\":" << delivery.slots.requested
          << ",\"prefix_backing_bytes\":" << delivery.prefix.requested
          << ",\"suffix_backing_bytes\":" << delivery.suffix.requested
          << ",\"parked_bytes\":" << delivery.parked.requested
          << ",\"ready_count\":" << delivery.ready_count
          << ",\"ready_capacity\":" << delivery.ready_capacity
          << ",\"ready_credits\":" << delivery.ready_credits
          << ",\"inactive_count\":" << delivery.inactive_count
          << ",\"ring_slots_bytes\":" << delivery.ready_slots.requested
          << ",\"ready_backing_bytes\":" << delivery.ready_backing.requested
          << ",\"inactive_backing_bytes\":" << delivery.inactive_backing.requested
          << ",\"joined_upper_bytes\":" << with_delivery.requested << '}';
    }
    out << '}';
    CubatariumLogInfo("GpuBatchReadbackStorage", out.str());
    ++count;
  }
  catch (const std::exception &)
  {
    // An optional observation does not own the pending delivery.
  }
}

uint8_t UChunkMeshCache::ObserveSynchronousGreedyStorage(
    const ChunkMeshSnapshot &snapshot, const IUChunkMesher *backend,
    const std::vector<GreedyQuad> &quads,
    const std::unordered_map<BlockId, GreedyMeshBatch> &grouping,
    const std::vector<GreedyMeshBatch> &batches,
    const std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &cross_centers,
    bool physical) noexcept
{
  if (!IsGreedyStorageTraceEnabled() ||
      (quads.empty() && !HasCrossInstances(cross_centers)))
    return 0;
  try
  {
    const auto greedy = GreedyCache.find(snapshot.coord);
    const auto legacy = Cache.find(snapshot.coord);
    const bool same_slice_prior = greedy != GreedyCache.end() && greedy->second.PublishCount &&
        (!greedy->second.batches.empty() || HasCrossInstances(greedy->second.crossCenters));
    const size_t group = 2 * static_cast<size_t>(physical) + static_cast<size_t>(same_slice_prior);
    auto &count = SyncStorageSampleCounts[group];
    if (count == kSyncStorageSamplesPerGroup)
      return 0;

    StlSourceStorage quad_storage, grouping_storage, candidate_storage, prior_storage;
    quad_storage.VectorBacking(quads);
    grouping_storage.Hash(grouping);
    for (const auto &entry : grouping)
    {
      grouping_storage.VectorBacking(entry.second.vertices);
      grouping_storage.VectorBacking(entry.second.indices);
    }
    AddMeshCpuBacking(candidate_storage, batches, cross_centers);
    if (greedy != GreedyCache.end())
      AddMeshCpuBacking(prior_storage, greedy->second.batches, greedy->second.crossCenters);
    if (legacy != Cache.end())
      prior_storage.VectorBacking(legacy->second);
    NameStorageEnvelope geometry{0, true, false};
    for (const auto part : {quad_storage.bytes, grouping_storage.bytes, candidate_storage.bytes})
    {
      geometry.supported &= part.supported;
      geometry.overflow |= part.overflow;
      NameStorageAdd(geometry, part.requested);
    }
    auto combined = geometry;
    combined.supported &= prior_storage.bytes.supported;
    combined.overflow |= prior_storage.bytes.overflow;
    const auto shell = physical ? sizeof(MeshBuildResult) : 0;
    NameStorageAdd(combined, shell);
    NameStorageAdd(combined, prior_storage.bytes.requested);
    if (!combined.supported || combined.overflow)
      return 0;

    const bool stock = !backend || typeid(*backend) == typeid(UCpuGreedyMesher);
    const auto stock_bound = UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper();
    const auto sequence = group * kSyncStorageSamplesPerGroup + count;
    const auto prior_count = GetPublishCount(snapshot.coord);
    std::ostringstream out;
    out << "{\"schema\":\"synchronous-greedy-working-storage.v1\""
        << ",\"cache\":" << reinterpret_cast<uintptr_t>(this)
        << ",\"sample\":" << sequence + 1
        << ",\"coord\":[" << snapshot.coord.x << ',' << snapshot.coord.y << ',' << snapshot.coord.z << ']'
        << ",\"world_epoch\":" << snapshot.sourceWorldEpoch
        << ",\"capture_generation\":" << snapshot.sourceCaptureGeneration
        << ",\"source_revision\":" << snapshot.sourceRevision
        << ",\"prior_publications\":" << prior_count
        << ",\"physical\":" << (physical ? "true" : "false")
        << ",\"same_slice_prior\":" << (same_slice_prior ? "true" : "false")
        << ",\"stock_cpu\":" << (stock ? "true" : "false")
        << ",\"stock_geometry_upper_bytes\":" << (stock && stock_bound.supported ? stock_bound.requested : 0)
        << ",\"snapshot_stack_bytes\":" << sizeof(snapshot)
        << ",\"quads\":" << quads.size() << ",\"batches\":" << batches.size()
        << ",\"quad_bytes\":" << quad_storage.bytes.requested
        << ",\"grouping_bytes\":" << grouping_storage.bytes.requested
        << ",\"candidate_bytes\":" << candidate_storage.bytes.requested
        << ",\"candidate_shell_bytes\":" << shell
        << ",\"prior_cpu_bytes\":" << prior_storage.bytes.requested
        << ",\"joined_requested_bytes\":" << combined.requested << '}';
    CubatariumLogInfo("SynchronousGreedyWorkingStorage", out.str());
    SyncStorageCheckpoints[sequence] = {snapshot.coord, snapshot.sourceWorldEpoch,
                                      snapshot.sourceCaptureGeneration, snapshot.sourceRevision,
                                      prior_count, physical, false};
    ++count;
    return static_cast<uint8_t>(sequence + 1);
  }
  catch (const std::exception &)
  {
    // An optional observation cannot change the pending replacement.
    return 0;
  }
}

void UChunkMeshCache::NoteSynchronousGreedyPublication(
    uint8_t sequence, glm::ivec3 coord, uint64_t world_epoch, uint64_t capture_generation,
    uint64_t revision, bool physical) noexcept
{
  if (!sequence || sequence > SyncStorageCheckpoints.size())
    return;
  try
  {
    const auto mesh = GreedyCache.find(coord);
    if (mesh == GreedyCache.end() || mesh->second.PublishRevs.geom_rev != revision)
      return;
    auto &sample = SyncStorageCheckpoints[sequence - 1];
    if (sample.published || !sample.world_epoch || sample.world_epoch != world_epoch ||
        sample.capture_generation != capture_generation || sample.revision != revision ||
        sample.coord != coord || sample.physical != physical ||
        mesh->second.PublishCount <= sample.prior_count)
      return;
    std::ostringstream out;
    out << "{\"cache\":" << reinterpret_cast<uintptr_t>(this) << ",\"sample\":" << unsigned(sequence)
        << ",\"coord\":[" << coord.x << ',' << coord.y << ',' << coord.z << ']'
        << ",\"world_epoch\":" << world_epoch << ",\"capture_generation\":" << capture_generation
        << ",\"source_revision\":" << revision
        << ",\"publications\":" << mesh->second.PublishCount << '}';
    CubatariumLogInfo("SynchronousGreedyWorkingPublished", out.str());
    sample.published = true;
  }
  catch (const std::exception &)
  {
    // The publication already belongs to the cache.
  }
}


} // namespace cutum
