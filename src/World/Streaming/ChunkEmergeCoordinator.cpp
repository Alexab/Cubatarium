#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/LeadingLightColumn.h"
#include "World/Streaming/ColumnDirectFlow.h"
#include "World/Mesh/DirtyStreamingReserve.h"
#include "World/Mesh/DirtyTickDomain.h"
#include "World/Streaming/MeshDeliveryBudget.h"
#include "World/Mesh/ColumnGpuRecordDomain.h"
#include "World/Streaming/WorldStreaming.h"
#include "Core/Platform/Log.h"
#include "Core/Environment.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Core/FrameStageWatchdog.h"
#include "World/View/IUWorldCameraView.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/Profile.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/ChunkMeshFace.h"
#include "World/Math/GridMath.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Mesh/Contracts/MeshApplyPolicy.h"
#include "World/Mesh/Contracts/MeshNeighborPolicy.h"
#include "World/Mesh/Contracts/SeamCoverageManifest.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/AntiFlickerPolicy.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnFlowMeshOwnership.h"
#include "World/Streaming/ColumnFlowScheduler.h"
#include "World/Streaming/ColumnRecordProducerProtocol.h"
#include "World/Streaming/ColumnJobGraph.h"
#include "World/Streaming/ColumnRenderablePolicy.h"
#include "World/Streaming/CyOrderPolicy.h"
#include "World/Streaming/EmptyBacklogPolicy.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/FocusIngressPolicy.h"
#include "World/Streaming/FrameStreamingBudget.h"
#include "World/Streaming/IdleRecoveryPolicy.h"
#include "World/Streaming/InputFirstPolicy.h"
#include "World/Streaming/MeshLitGate.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include "World/Streaming/NearFovWorkPriority.h"
#include "World/Streaming/OceanCruisePolicy.h"
#include "World/Streaming/OceanFrontierPolicy.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/SeaSeamRemeshPolicy.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "World/Streaming/VisualStagePolicy.h"
#include "World/Streaming/WorldBorderPolicy.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "glog/logging.h"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <iostream>
#include <thread>
#include <unordered_set>
#include <vector>

#include "World/Streaming/ColumnFrameObservation.h"
#include "World/Streaming/ColumnLiveDomain.h"
#include <fstream>

namespace cutum
{
void ColumnFrameObservation::Read(UWorld &world, Stage stage, int budget, int schedule,
                                  uint64_t retry) noexcept
{
  static thread_local unsigned rows{};
  if (!Path() || rows >= 32768) return;
  ++rows;
  try
  {
    const auto *stream = world.GetStreamingService();
    const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const auto region = TryRepairFocusEnvelope(world.GetEffectiveRenderDistance(), focus);
    std::ofstream out(Path(), std::ios::app);
    out << world.GetStreamingFrameEpoch() << ',' << int(stage) << ',' << budget << ','
        << schedule << ',' << retry << ',' << world.GetEffectiveRenderDistance();
    if (!stream || !region) { out << ",owner\n"; return; }
    const glm::ivec3 center(focus.x, 0, focus.z);
    const int radius = region->radius;
    // Worker completion may invalidate the borrowed input between reads.
    // Reacquire every operand together, without dispatching or waiting.
    constexpr unsigned max_reads = 4;
    unsigned owner_retries = 0;
    for (unsigned attempt = 1; attempt <= max_reads; ++attempt)
    {
      const auto source = stream->ReadColumnRetryProducerBound(world, retry, center, radius);
      const auto &store = world.GetColumnRecords();
      const auto pre = store.ReadBirthSource();
      const auto boundary = BoundaryProjection::Read(world, center, 1, center, stage == Face ? budget : 0);
      if (!boundary) { out << ",boundary\n"; return; }
      auto parts = ColumnLiveDomain::Handoff(world, source, pre, boundary->stamp, stage == Face ? budget : 0);
      const auto previous = pre.TypedNodesUpper();
      if (!parts || !previous)
      {
        if (attempt < max_reads) { ++owner_retries; continue; }
        const auto &h = source.context.coarse.terrain.handoff;
        out << ",owners," << source.bound << ',' << bool(source.context.coarse.terrain.Components())
            << ',' << bool(source.context.coarse.Components()) << ',' << bool(source.PhaseUpper())
            << ',' << bool(previous) << ',' << source.context.coarse.terrain.handoff.Complete()
            << ',' << source.context.coarse.terrain.retained.creation.ProducerContextComplete()
            << ',' << h.callbacks_known << ',' << h.ingress.Complete() << ',' << h.admission.supported
            << ',' << h.blocks_streaming << ',' << h.generation_enabled << ',' << h.io.Complete()
            << ',' << h.input.Complete() << ',' << h.direct.Complete() << ',' << h.worker.Complete()
            << ',' << bool(h.streamer) << ',' << h.owned_service << ',' << h.input.phase << '\n';
        return;
      }
      const auto &mesh = world.GetMeshService();
      const auto &cache = mesh.GetCache();
      const auto &admission = mesh.GetMeshWorkAdmission();
      const auto dirty = cache.GetDirtyCount();
      const auto resident = world.GetBlockWorld().GetChunkManager().GetResidentChunkCount();
      const auto &render = cache.GetRenderSettings();
      const bool async = render.AsyncMeshing && render.GreedyMeshing;
      std::optional<uint64_t> delta;
      const auto include = [&](const auto &limits) {
        if (limits && limits->nodes >= *previous) delta = limits->nodes - *previous;
      };
      if (stage == Face)
        include(ColumnDirectFlow::Read(world, pre, focus));
      else if (stage == Relight)
        include(ColumnRelightInstallDomain::Read(world).Upper(world, budget));
      else if (stage == Recovery || stage == Flow)
      {
        const auto &executor = world.GetColumnFlowExecutor();
        const auto flow = executor.ReadRecordDomain(world, budget, center, radius);
        if (executor.IsRecordDomainCurrent(world, budget, center, radius, flow))
        {
          if (stage == Flow) include(flow.Upper());
          else include(world.ReadWorldRecordDomain(budget).WithDerived(flow));
        }
      }
      else
      {
        const auto gpu = stream->GetEmergeCoordinator().ReadGpuRecordDomain(world);
        const auto delivery = stage == Rebuild
            ? MeshDeliveryBudget::Rebuild(budget, schedule, admission, true, false)
            : stage == Async ? MeshDeliveryBudget::Async(budget)
                             : MeshDeliveryBudget::Consume(budget, admission);
        const auto work = stage == Rebuild
            ? MeshScheduleBudget::Rebuild(dirty, resident, budget, schedule, 0, async)
            : MeshScheduleBudget{};
        const auto bound = gpu.Upper(delivery, work);
        if (bound && gpu.delivery.source.predecessor.Same(pre)) delta = bound->records.keys;
      }
      if (!delta || !store.IsBirthSourceCurrent(pre))
      {
        if (attempt < max_reads) continue;
        out << ",producer\n";
        return;
      }
      auto &records = (*parts)[ColumnLiveDomain::Records];
      if (!ColumnLiveDomain::Math::Add(records, *delta, records) || !ColumnLiveDomain::Sum(*parts))
      { out << ",overflow\n"; return; }
      out << ",ok," << radius << ',' << *previous << ',' << *delta << ',' << dirty
          << ',' << resident << ',' << async << ',' << admission.max_drain;
      for (auto part : *parts) out << ',' << part;
      out << ',' << *ColumnLiveDomain::Sum(*parts) << ',' << attempt << ',' << owner_retries
          << ',' << source.context.coarse.terrain.handoff.blocks_streaming
          << ',' << source.context.coarse.terrain.handoff.generation_enabled << '\n';
      return;
    }
  }
  catch (...)
  {
    try { std::ofstream(Path(), std::ios::app) << ",exception\n"; }
    catch (...) {} // Leave gameplay unchanged if the trace cannot be written.
  }
}

ColumnGpuRecordDomain UChunkEmergeCoordinator::ReadGpuRecordDomain(const UWorld &world) const noexcept
{
  ColumnGpuRecordDomain result;
  result.delivery.source = ReadRecordDomain(world);
  if (!result.delivery.source.installed) return {};
  const auto &mesh = world.GetMeshService();
  result.delivery.admission = mesh.GetMeshWorkAdmission();
  const auto &cache = mesh.GetCache();
  using Packet = UChunkMeshCache::PendingGpuApply;
  const auto credits = UPipelineAdmission::Get().ReadReservations();
  result.cap = credits.gpu_pending_limit;
  result.reserved = credits.gpu_pending_bytes;
  result.minimum = MeshGpuPacketBudget::Minimum(sizeof(Packet));
  result.revision = cache.PendingGpuMutationEpoch;
  if (cache.GpuDelivery_)
  {
    if (cache.GpuDelivery_->applying) return {};
    result.waiting = cache.GpuDelivery_->waiting;
    result.handoff = cache.GpuDelivery_->kick_handoff;
    if (result.waiting || result.handoff)
    {
      const auto &held = cache.GpuDelivery_->pending.gpuCredit;
      if (!held || !held->Held()) return {};
    }
  }
  for (const auto &packet : cache.PendingGpuApplies)
  {
    if (!packet.gpuCredit || !packet.gpuCredit->Held()) return {};
    switch (packet.phase)
    {
      case Packet::Phase::Queued: ++result.queued; break;
      case Packet::Phase::Dispatched: ++result.dispatched; break;
      case Packet::Phase::Kicked: ++result.kicked; break;
      default: return {};
    }
  }
  result.valid = true;
  return result;
}

ColumnDeliveryRecordDomain ColumnDeliveryRecordDomain::Read(const UWorld &world) noexcept
{
  const auto *streaming = world.GetStreamingService();
  if (!streaming) return {};
  return {streaming->GetEmergeCoordinator().ReadRecordDomain(world),
          world.GetMeshService().GetMeshWorkAdmission()};
}

ColumnCoordinatorRecordDomain UChunkEmergeCoordinator::ReadRecordDomain(
    const UWorld &world) const noexcept
{
  using Domain = ColumnCoordinatorRecordDomain;
  if (!SoftDeferCallbacksInstalled || SoftDeferPolicy.world != &world ||
      !world.GetStreamingService() ||
      &world.GetStreamingService()->GetEmergeCoordinator() != this)
    return {};
  const auto &mesh = world.GetMeshService();
  const auto callbacks = InspectStoredCallbacks(mesh, world, true);
  if (!callbacks.Supported(Domain::Slots)) return {};
  for (size_t i = Domain::First; i < Domain::End; ++i)
  {
    const auto &row = callbacks.rows[i];
    if (!row.present || !row.cell || row.owner != reinterpret_cast<uintptr_t>(this))
      return {};
  }
  const auto source = world.GetColumnRecords().ReadBirthSource();
  if (source.world != &world || source.manager != &world.GetBlockWorld().GetChunkManager() ||
      source.input_revision == UINT64_MAX || !source.TypedNodesUpper())
    return {};
  return {source, this, &mesh, mesh.GetCache().GetCaptureStore().WorldEpoch(), true};
}

ColumnRecordBirthProducer UChunkEmergeCoordinator::MakeRecordBirthProducer(
    UWorld &world,ColumnRecordProducerKind kind,const glm::ivec3 &input,
    glm::ivec3 position,uint64_t detail,uint64_t dependency,uint64_t required) const noexcept
{
  const auto &store=world.GetColumnRecords();
  const auto &birth=store.Birth;
  const auto clock=birth.clock.lock();
  if(SoftDeferPolicy.world!=&world||!clock||birth.world!=&world||
     birth.manager!=&world.GetBlockWorld().GetChunkManager()||!birth.frame||
     *birth.frame==UINT64_MAX||birth.overflow||
     !birth.revision||birth.revision==UINT64_MAX||*clock==UINT64_MAX||
     kind<ColumnRecordProducerKind::CoordinatorSoftHeld||
     kind>ColumnRecordProducerKind::CoordinatorNeighborDebt)return {};
  ColumnRecordProducerProtocol protocol;
  protocol.Position(input);protocol.Position(position);protocol.Count(1);
  protocol.Add(detail);protocol.Add(dependency);protocol.Add(required);
  protocol.Position(SoftDeferPolicy.focus_ground);
  protocol.Add(static_cast<uint32_t>(SoftDeferPolicy.focus_radius));
  const auto &cache=world.GetMeshService().GetCache();
  const auto epoch=cache.GetCaptureStore().WorldEpoch();protocol.Add(epoch);
  for(const auto coord:{input,position})
  {
    const auto *chunk=world.GetBlockWorld().GetChunkManager().GetChunk(coord);
    protocol.Add(chunk?chunk->GetIncarnation():0);
    protocol.Add(chunk?chunk->GetContentRevision():0);
    protocol.Add(chunk?chunk->GetLightFieldRevision():0);
    const auto published=cache.GetMeshPublishRevs(coord);
    protocol.Add(published.geom_rev);protocol.Add(published.light_rev);
    protocol.Add(cache.GetPublishCount(coord));
  }
  const auto *target=world.GetBlockWorld().GetChunkManager().GetChunk(position);
  ColumnRecordProducerData data;
  data.kind=kind;data.world=&world;data.owner=this;data.input=&input;data.position=position;
  data.clock=birth.clock;data.frame=*birth.frame;data.input_revision=*clock;
  data.source_revision=birth.revision;data.epoch=epoch;
  data.incarnation=target?target->GetIncarnation():0;
  data.light_revision=target?target->GetLightFieldRevision():0;
  data.protocol=protocol.value;data.items=protocol.items;
  data.min_y=position.y;data.max_y=position.y;
  return ColumnRecordBirthProducer(std::move(data));
}

bool UChunkEmergeCoordinator::TryPromoteLitColumn(
    UWorld &world, glm::ivec2 col, UColumnFlowExecutor &executor)
{
  if (!world.IsPendingLightBeforeMesh(col))
  {
    const glm::ivec3 ground(col.x, 0, col.y);
    // A22 S2 / A23 D2 / A40: sole RenderReady promotion site. One Y-slice
    // lit commit must not Ready the column while another loaded slice is
    // still FullyDark *without* LegalDarkSettled (multi-Y aggregate).
    // GpuPipeline progress (~620) only flips visual→Publishing — never
    // Ready.
    bool sibling_fully_dark = false;
    {
      UWorldMeshService &mesh = world.GetMeshService();
      const ColumnRecord *settled_rec =
          world.GetColumnRecords().Find(col);
      const bool col_legal =
          settled_rec && (settled_rec->legal_dark_settled ||
                          settled_rec->visual_obligation ==
                              VisualObligation::LegalDark ||
                          settled_rec->visual_obligation ==
                              VisualObligation::LitDrawable);
      const auto &settings = world.GetProceduralSettings();
      const int min_cy = FloorDiv(settings.MinHeight, CHUNK_SIZE);
      const int cy1 = FloorDiv(settings.MaxHeight, CHUNK_SIZE);
      for (int cy = min_cy; cy <= cy1; ++cy)
      {
        const glm::ivec3 sib(col.x, cy, col.y);
        if (mesh.HasGreedyMesh(sib) &&
            mesh.GetCache().ChunkHasFullyDarkFace(sib) && !col_legal)
        {
          sibling_fully_dark = true;
          break;
        }
      }
    }
    // A slice notification cannot certify its siblings. Coarse scheduling
    // labels must not bypass the current section publication/input aggregate.
    if (!sibling_fully_dark && world.IsColumnRenderReady(ground))
    {
      world.SetColumnEmergeState(ground, ColumnEmergeState::RenderReady);
      executor.SetColumnJobStage(world, col, ColumnJobStage::RenderReady);
      return true;
    }
  }
  return false;
}

bool UChunkEmergeCoordinator::HasResidentChunk(glm::ivec3 chunk_coord)
{

  UWorld *world_ptr = SoftDeferPolicy.world;
  if (!world_ptr)
  {
    return true;
  }
  return world_ptr->GetBlockWorld().GetChunkManager().HasChunk(chunk_coord);
}

void UChunkEmergeCoordinator::OnSoftDeferHeld(glm::ivec3 chunk_coord)
{

  UWorld *world_ptr = SoftDeferPolicy.world;
  if (!world_ptr)
  {
    return;
  }
  UWorld &world_ref = *world_ptr;
  const SoftDeferFramePolicy &pol = SoftDeferPolicy;
  const int64_t horiz = std::max(ChunkRepairAxisDistance(chunk_coord.x, pol.focus_ground.x),
                             ChunkRepairAxisDistance(chunk_coord.z, pol.focus_ground.z));
  if (ShouldSkipSpawnMeshWhileRelightDeferred(
          world_ref.IsLightingRelightDeferred(), horiz))
  {
    return;
  }
  // A41: SoftDeferOwned only with repair ticket (FirstMesh enqueue).
  // A42b: never demote live LightRepair — that breaks remesh Capture
  // reserve / SoftDefer schedule fallthrough predicates.
  ColumnRecord &orec = world_ref.GetColumnRecords().GetOrCreate(
      glm::ivec2(chunk_coord.x, chunk_coord.z),
      MakeRecordBirthProducer(world_ref,ColumnRecordProducerKind::CoordinatorSoftHeld,
          chunk_coord,chunk_coord));
  ColumnWorkItem item{};
  item.column = glm::ivec2(chunk_coord.x, chunk_coord.z);
  item.kind = ColumnWorkKind::FirstMesh;
  item.priority = 100;
  item.cy = chunk_coord.y;
  try
  {
    world_ref.GetColumnFlowExecutor().EnqueueForWorld(world_ref, item);
  }
  catch (const std::bad_alloc &)
  {
    // The record already exists. EnqueueForWorld records its intent before
    // trying the active scheduler, so the normal replay can resume admission.
  }
  if (orec.visual_obligation != VisualObligation::LightRepair)
  {
    orec.visual_obligation = VisualObligation::SoftDeferOwned;
    if (orec.visual_attempt_id == 0)
    {
      uint64_t &next_sd_attempt = RuntimeState_.NextSdAttempt;
      orec.visual_attempt_id = next_sd_attempt++;
      orec.visual_deadline_ms =
          StampLightRepairDeadlineMs(VisualObligationNowMs());
    }
  }
}

void UChunkEmergeCoordinator::ResetRuntimeState()
{
  RuntimeState_.Reset();
  AdmissionState_.Reset();
  PrevFocusRing_.reset();
  SoftDeferTracker_.reset();
}

void UChunkEmergeCoordinator::ResetFaceDebtEpoch(UWorld &world)
{
  const uint64_t mesh_world_epoch =
      world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  (void)UFaceDebtRepairQueue::ResetEpochOn(
      PendingFaceDebtRepairs_, PendingFaceDebtRepairSet_, FaceDebtWorldEpoch_,
      mesh_world_epoch);
}

namespace
{
uint64_t PublishedCoverageGeneration(const UChunkRenderDemandStore &demand,
                                     glm::ivec3 coord)
{
  const ChunkRenderDemandRecord *record = demand.Find(coord);
  return record ? record->published_coverage_gen : 0;
}

bool PeerCoverageMeets(uint64_t published, uint64_t required)
{
  return published != 0 && (required == 0 || published >= required);
}


} // namespace

UChunkEmergeCoordinator::FrameBudget UChunkEmergeCoordinator::ComputeBudget(
    const ProceduralSettings &procedural, float movement_speed,
    int default_load_ops, double last_frame_ms) const
{
  return UMeshEmergeBudgeter::ComputeBudget(procedural, movement_speed,
                                            default_load_ops, last_frame_ms);
}

UChunkEmergeCoordinator::FrameBudget
UChunkEmergeCoordinator::WarmupBudget(int mesh_flush)
{
  return UMeshEmergeBudgeter::WarmupBudget(mesh_flush);
}

UChunkEmergeCoordinator::FrameBudget
UChunkEmergeCoordinator::CooperativeWarmupBudget(int coop_budget)
{
  return UMeshEmergeBudgeter::CooperativeWarmupBudget(coop_budget);
}

UChunkEmergeCoordinator::FrameBudget
UChunkEmergeCoordinator::CreateMeshWarmupBudget(int coop_budget)
{
  return UMeshEmergeBudgeter::CreateMeshWarmupBudget(coop_budget);
}

void UChunkEmergeCoordinator::BeginFrame(const ProceduralSettings &procedural,
                                         float movement_speed,
                                         int default_load_ops,
                                         double last_frame_ms)
{
  LimitedFramePending = false;
  LastBudget = ComputeBudget(procedural, movement_speed, default_load_ops,
                             last_frame_ms);
  SeaSeamRemeshCoalesceCols.clear();
  FaceDebtAlreadyKnownRemeshN = 0;
}

void UChunkEmergeCoordinator::EnqueueFaceDebtRepair(glm::ivec3 coord)
{
  (void)UFaceDebtRepairQueue::EnqueueInto(PendingFaceDebtRepairs_,
                                          PendingFaceDebtRepairSet_, coord);
}

void UChunkEmergeCoordinator::DrainFaceDebtRepairs(UWorld &world, int budget)
{
  if (budget <= 0 || PendingFaceDebtRepairs_.empty())
  {
    return;
  }

  UWorldMeshService &mesh = world.GetMeshService();
  UChunkMeshCache &cache = mesh.GetCache();
  UChunkRenderDemandStore &demand = world.GetRenderDemandStore();
  UChunkManager &chunks = world.GetBlockWorld().GetChunkManager();
  const int attempts = RepairQueueAttemptCount(PendingFaceDebtRepairs_.size(), budget);
  for (int i = 0; i < attempts; ++i)
  {
    const glm::ivec3 coord = PendingFaceDebtRepairs_.front();
    // The front remains the executable owner until processing/requeue commits.
    try
    {
      const ChunkRenderDemandRecord *record = demand.Find(coord);
      if (!record || record->face_debt_mask == 0 || !chunks.HasChunk(coord))
      {
        PendingFaceDebtRepairs_.pop_front();
        PendingFaceDebtRepairSet_.erase(coord);
        continue;
      }

      const UChunk *target_chunk = chunks.GetChunk(coord);
      const uint64_t target_light_rev =
          target_chunk ? target_chunk->GetLightFieldRevision() : 0;
      const bool target_has_mesh = cache.HasGreedyMesh(coord);
      if (target_has_mesh)
      {
        uint8_t published_overlay_mask = 0;
        for (int face = 0; face < 6; ++face)
        {
          if (cache.HasActiveBoundaryOverlayFace(coord, face))
          {
            published_overlay_mask = static_cast<uint8_t>(
                published_overlay_mask | static_cast<uint8_t>(1u << face));
          }
        }
        if (target_chunk && target_chunk->GetNonAirCount() == 0)
        {
          published_overlay_mask = 0;
        }
        demand.NoteBoundaryOverlayPublished(coord, published_overlay_mask);
        record = demand.Find(coord);
      }

      uint8_t satisfied_peer_mask = 0;
      uint64_t satisfied_peer_gen[6]{};
      for (int face = 0; face < 6; ++face)
      {
        const uint8_t bit = static_cast<uint8_t>(1u << face);
        if ((record->face_debt_mask & bit) == 0)
        {
          continue;
        }

        const auto checked_face_peer = OffsetChunkForRepair(coord, ChunkMeshFaceNeighborDelta(face));
        if (!checked_face_peer)
          continue; // Unknown peer leaves this face debt at its actual producer.
        const glm::ivec3 peer = *checked_face_peer;
        if ((record->overlay_face_debt_mask & bit) != 0)
        {
          // A missing-neighbor overlay is a target-local capture obligation. A
          // loaded peer means the target snapshot may be stale. Refresh at most
          // once for this peer incarnation/coverage generation; if the target
          // republishes the same overlay, do not mint another geom revision
          // until the peer state changes.
          const UChunk *peer_chunk = chunks.GetChunk(peer);
          if (peer_chunk && target_has_mesh)
          {
            const ChunkRenderDemandRecord *peer_record = demand.Find(peer);
            const uint64_t peer_coverage_gen =
                peer_record ? peer_record->published_coverage_gen : 0;
            if (demand.TryBeginBoundaryOverlayRepair(
                    coord, face, peer_chunk->GetIncarnation(), peer_coverage_gen,
                    target_light_rev))
            {
              mesh.QueueMeshDependencyInvalidation(coord);
            }
          }
          continue;
        }

        if (!target_has_mesh || !chunks.HasChunk(peer))
        {
          continue;
        }
        const bool stable_published_peer = world.HasStablePublishedFaceDebt(peer);
        if (!mesh.HasMeshSatisfyingColumnReady(peer) && !stable_published_peer)
        {
          continue;
        }

        // A later edit can invalidate a published peer's light read-set
        // without changing its local light revision. Retain the face debt
        // while the existing bounded pending-light consumer recalculates that
        // exact slice. A drawable or a remembered settlement revision alone
        // is not a current physical-light proof.
        if (world.RequiresLightingLitGate() &&
            mesh.HasDrawableGreedyMesh(peer) &&
            !world.HasCurrentChunkSliceLightSettlement(peer) &&
            (world.GetBlockWorld().GetRecordedLightInputContext(peer, LightDomain::Sky) ||
             world.GetBlockWorld().GetRecordedLightInputContext(peer, LightDomain::Block)))
        {
          const auto band = world.GetBlockWorld().GetVerticalProfile().SliceBounds(
              peer.y, CHUNK_SIZE);
          if (band)
          {
            world.TryNotePendingLightBeforeMesh(
                glm::ivec3(peer.x, 0, peer.z), band->first, band->second,
                "ChunkEmergeCoordinator.FaceDebtPeerLight");
          }
        }

        const ChunkRenderDemandRecord *peer_record = demand.Find(peer);
        uint64_t peer_coverage_gen =
            peer_record ? peer_record->published_coverage_gen : 0;
        const uint64_t waiting = record->waiting_peer_gen[face];
        // A drawable peer can publish before any coverage was requested. Its
        // subscriber is a real coverage obligation, but there is no peer debt
        // for the normal stable-pair consumer to complete yet. Admit that work
        // through the existing producer only after the actual publication and
        // all six loaded peer inputs qualify; an empty bootstrap publication
        // must retain its unknown generation.
        if (peer_coverage_gen == 0 && peer_record &&
            peer_record->desired_coverage_gen == 0 &&
            peer_record->face_debt_mask == 0 &&
            mesh.HasDrawableGreedyMesh(peer) &&
            peer_record->world_epoch == cache.GetCaptureStore().WorldEpoch() &&
            peer_record->incarnation == chunks.GetChunk(peer)->GetIncarnation() &&
            // A completed publication can retain Admitted metadata from a
            // light-only attempt. The exact publication gate below excludes
            // real dirty/in-flight work and checks revisions and light inputs;
            // that proof, rather than the advisory attempt stage, admits the
            // subscriber's new coverage obligation through NoteFaceDebt.
            world.HasCurrentChunkSlicePublication(peer))
        {
          bool all_face_peers_loaded = true;
          for (int neighbor_face = 0; neighbor_face < 6; ++neighbor_face)
          {
            const auto checked_halo_peer = OffsetChunkForRepair(peer, ChunkMeshFaceNeighborDelta(neighbor_face));
            if (!checked_halo_peer || !chunks.HasChunk(*checked_halo_peer))
            {
              all_face_peers_loaded = false;
              break;
            }
          }
          if (all_face_peers_loaded)
          {
            cache.NoteFaceDebt(peer);
            peer_record = demand.Find(peer);
            peer_coverage_gen = peer_record ? peer_record->published_coverage_gen : 0;
          }
        }
        // Two fully published, intentionally occluded meshes can both have zero
        // coverage solely because each waits for the other's coverage. Their
        // geometry/light revisions are already current and no local overlay is
        // outstanding, so requiring HasMeshSatisfyingColumnReady above creates a
        // cycle with no executable owner. Publish one side of this stable pair;
        // its non-zero coverage then lets the peer clear normally.
        if (peer_coverage_gen == 0 && peer_record &&
            (peer_record->overlay_face_debt_mask &
             static_cast<uint8_t>(1u << (face ^ 1))) == 0 &&
            world.HasStablePublishedFaceDebt(coord) && stable_published_peer)
        {
          peer_coverage_gen = std::max<uint64_t>(
              {1ull, waiting, peer_record->desired_coverage_gen});
        }
        if (peer_coverage_gen == 0 ||
            (waiting != 0 && peer_coverage_gen < waiting))
        {
          continue;
        }
        satisfied_peer_mask = static_cast<uint8_t>(satisfied_peer_mask | bit);
        satisfied_peer_gen[face] = peer_coverage_gen;
      }

      if (satisfied_peer_mask != 0)
      {
        if (target_has_mesh)
        {
          // Queue invalidation before closing the obligation. The dependency
          // queue holds it while a mesh/GPU owner is live.
          mesh.QueueMeshDependencyInvalidation(coord);
        }
        for (int face = 0; face < 6; ++face)
        {
          const uint8_t bit = static_cast<uint8_t>(1u << face);
          if ((satisfied_peer_mask & bit) != 0)
          {
            demand.NoteFaceDebtSatisfied(coord, bit, satisfied_peer_gen[face]);
          }
        }
      }

      const ChunkRenderDemandRecord *updated = demand.Find(coord);
      if (updated && updated->face_debt_mask != 0)
      {
        PendingFaceDebtRepairs_.push_back(coord);
      }
      else
      {
        PendingFaceDebtRepairSet_.erase(coord);
      }
      PendingFaceDebtRepairs_.pop_front();
    }
    catch (const std::bad_alloc &)
    {
      // Both the original front and its membership survive a refused
      // admission, dependency notification, or continuation allocation.
      return;
    }
  }
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks0()
{
  return [this](glm::ivec3 chunk_coord)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return false;
        }
        UWorld &world_ref = *world_ptr;
        UWorldMeshService &mesh_svc = world_ref.GetMeshService();
        const SoftDeferFramePolicy &pol = SoftDeferPolicy;
        const int64_t horiz = std::max(ChunkRepairAxisDistance(chunk_coord.x, pol.focus_ground.x),
                     ChunkRepairAxisDistance(chunk_coord.z, pol.focus_ground.z));
        // SoftDefer ON while RelightDeferred / PendingLight. Lift SoftDefer
        // spawn r≤2 only when !pending — else empty remesh + MarkEnter Dirty
        // storm (110413 hang) or SoftDefer-empty sticky (102235).
        if (ShouldSkipSpawnMeshWhileRelightDeferred(
                world_ref.IsLightingRelightDeferred(), horiz))
        {
          return true;
        }
        const bool underfeet = horiz <= 1;
        const bool pending =
            world_ref.IsPendingLightBeforeMeshSlice(chunk_coord);
        if (EnterLitQuiesceMayLiftSpawnSoftDefer(
                world_ref.IsEnterLitQuiesceLatched(), horiz, pending,
                /*spawn_radius=*/2,
                pol.underfeet_exit_blocked))
        {
          return false;
        }
        const bool is_nearest_hole =
            pol.have_nearest_missing &&
            chunk_coord.x == pol.nearest_missing_hole.x &&
            chunk_coord.z == pol.nearest_missing_hole.z;
        const bool has_mesh = mesh_svc.HasDrawableGreedyMesh(chunk_coord);
        const bool has_greedy = mesh_svc.HasGreedyMesh(chunk_coord);
        const bool in_focus = horiz <= pol.focus_radius;
        const glm::ivec3 ground(chunk_coord.x, 0, chunk_coord.z);
        const bool may_mesh =
            world_ref.MayMeshColumn(ground, /*underfeet_preview=*/false);
        const bool fully_dark =
            has_greedy &&
            mesh_svc.GetCache().ChunkHasFullyDarkFace(chunk_coord);
        const bool starve_hinterland = StarveHinterlandUnlit(
            world_ref.GetPhysicsTelemetry().SoftDeferEmptyNearN,
            pol.pending_focus_count);
        // Starvation applies to hinterland previews. The nearest missing
        // first mesh is a bounded near-FOV exception; its snapshot is marked
        // provisional and rendered with the ambient fallback until relight
        // publishes the settled image.
        const bool allow_unlit =
            (is_nearest_hole || !starve_hinterland) &&
            AllowUnlitFirstMesh(has_mesh, horiz, is_nearest_hole, in_focus,
                                kVisualStageLitDrawableHoriz);
        const bool allow_unlit_hole = AllowUnlitDrawableUnderLightDebt(
            pol.pending_focus_count, pol.unlit_near_count, horiz, fully_dark,
            has_greedy, underfeet);
        (void)pol.missing_visible_mesh;
        return SoftDeferMeshUntilLitPolicy(
            underfeet, has_mesh, world_ref.RequiresLightingLitGate() && pending,
            in_focus, may_mesh, allow_unlit, allow_unlit_hole);
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks1()
{
  return [this](glm::ivec3 chunk_coord) -> bool
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return false;
        }
        const glm::ivec2 xz(chunk_coord.x, chunk_coord.z);
        if (world_ptr->IsPendingLightBeforeMesh(xz))
        {
          return true;
        }
        if (world_ptr->IsSettledDrawGateMeshRepairPending(chunk_coord))
        {
          return true;
        }
        const ColumnRecord *rec = world_ptr->GetColumnRecords().Find(xz);
        return rec && rec->visual_obligation == VisualObligation::LightRepair;
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks2()
{
  return [this](glm::ivec3 chunk_coord)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return;
        }
        UWorld &world_ref = *world_ptr;
        const glm::ivec2 key(chunk_coord.x, chunk_coord.z);
        // ColPipe P5: drawable remesh is MarkRelit/Dirty — not
        // RemeshSeam+sticky.
        if (world_ref.GetMeshService().HasDrawableGreedyMesh(chunk_coord) ||
            world_ref.GetMeshService().IsChunkMeshDirty(chunk_coord) ||
            world_ref.GetMeshService().IsRemeshAfterApplyPending(chunk_coord) ||
            world_ref.GetMeshService().IsPendingGpuApply(chunk_coord) ||
            world_ref.GetMeshService().HasInflightMeshBuild(chunk_coord))
        {
          return;
        }
        // A completed no-change light calculation is still a settlement,
        // including revision zero. Reopening PendingLight here invalidates
        // the proof and repeats dark-first-mesh → relight indefinitely.
        if (world_ref.HasCurrentChunkSliceLightSettlement(chunk_coord))
        {
          return;
        }
        const auto light_band =
            world_ref.GetBlockWorld().GetVerticalProfile().SliceBounds(
                chunk_coord.y, CHUNK_SIZE);
        if (!light_band)
        {
          return;
        }
        const auto [light_band_min, light_band_max] = *light_band;
        if (!world_ref.IsPendingLightBeforeMesh(key))
        {
          // The callback names the exact chunk whose dark first-mesh was
          // deferred. A full-column note invalidates unrelated settled
          // slices and causes the same column to cycle back through relight.
          world_ref.TryNotePendingLightBeforeMesh(
              glm::ivec3(key.x, 0, key.y), light_band_min, light_band_max,
              "ChunkEmergeCoordinator.OnLitPendingNeeded");
        }
        // Phase 5.7R3: SoftDefer lit-pending Relight — same latch
        // underfeet+fifo gate.
        const auto &pt = world_ref.GetPhysicsTelemetry();
        const bool latch_debt =
            pt.EnterSettleSoftForceWithDebt != 0 && pt.VisibilityDebt > 0;
        const bool moving = pt.MovementSpeed > 0.5f;
        const bool vb_consume = IsTicketedVbConsumeMode(
            pt.VisibleBlackNoTicketN, pt.VisibleBlackFocusN,
            pt.VisibleBlackStalledN, moving);
        if (!ShouldEnqueueLatchSideRelight(
                latch_debt, moving, pt.FocusMissingMesh != 0, pt.MissHoriz,
                pt.RelightFifoN, vb_consume))
        {
          return;
        }
        world_ref.GetColumnFlowExecutor().EnqueueForWorld(world_ref, key, ColumnWorkKind::RelightThenMesh,
                                        /*priority=*/70);
        if (world_ref.GetColumnFlowExecutor().HasRepairTicket(key))
        {
          world_ref.NoteVisibleFirstMeshRelightBand(key, light_band_min,
                                                    light_band_max);
        }
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks3()
{
  return [this](glm::ivec3 chunk_coord)
                                    { OnSoftDeferHeld(chunk_coord); };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks4()
{
  return [this](glm::ivec3 chunk_coord)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return;
        }
        UWorld &world_ref = *world_ptr;
        const glm::ivec2 col(chunk_coord.x, chunk_coord.z);
        world_ref.ClearStickyRemeshAfterLightColumn(col);
        // A41: LitDrawable publish clears LightRepair attempt.
        {
          ColumnRecord &orec = world_ref.GetColumnRecords().GetOrCreate(col,
              MakeRecordBirthProducer(world_ref,ColumnRecordProducerKind::CoordinatorLitCommitted,
                  chunk_coord,chunk_coord));
          orec.visual_obligation = VisualObligation::LitDrawable;
          orec.visual_attempt_id = 0;
          orec.visual_deadline_ms = 0;
          orec.legal_dark_settled = false;
        }
        // A21 P2.4/P2.7: per-chunk face debt clears publisher only.
        // Cutover ON → no column ClearFaceDebt (dual-path ban / rollback OFF).
        if (ChunkDemandAllowsColumnFaceDebtClear())
        {
          world_ref.GetColumnRecords().ClearFaceDebt(col,-1,
              MakeRecordBirthProducer(world_ref,ColumnRecordProducerKind::CoordinatorCommittedClear,
                  chunk_coord,chunk_coord,static_cast<uint32_t>(-1)));
        }
        if (kChunkDemandShadow() || ChunkDemandCutoverEnabled())
        {
          // A27/A32: publisher lit ⇒ per-face clear only when peer-ready;
          // also satisfy subscriber neighbors facing this publisher.
          UChunkRenderDemandStore &demand = world_ptr->GetRenderDemandStore();
          // Coverage generations are typed independently from geometry revs.
          const uint64_t pub_gen =
              PublishedCoverageGeneration(demand, chunk_coord);
          if (pub_gen != 0)
          {
            uint8_t clear_mask = 0;
            if (const ChunkRenderDemandRecord *self = demand.Find(chunk_coord))
            {
              for (int f = 0; f < 6; ++f)
              {
                const uint8_t bit = static_cast<uint8_t>(1u << f);
                if ((self->face_debt_mask & bit) == 0)
                {
                  continue;
                }
                if (PeerCoverageMeets(pub_gen, self->waiting_peer_gen[f]))
                {
                  clear_mask = static_cast<uint8_t>(clear_mask | bit);
                }
              }
            }
            else
            {
              // A37 H3: no record ⇒ do not fabricate clear of all faces.
              clear_mask = 0;
            }
            if (clear_mask != 0)
            {
              demand.NoteFaceDebtSatisfied(chunk_coord, clear_mask, pub_gen);
            }
            static const glm::ivec3 kFaceNb[4] = {
                {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
            for (const glm::ivec3 &d : kFaceNb)
            {
              const auto checked_peer_coord = OffsetChunkForRepair(chunk_coord, d);
              if (!checked_peer_coord)
                continue;
              const glm::ivec3 n = *checked_peer_coord;
              const int face_toward = SeaSeamPeerFaceTowardPublisher(d.x, d.z);
              if (face_toward < 0 || face_toward > 5)
              {
                continue;
              }
              const ChunkRenderDemandRecord *nr = demand.Find(n);
              if (!nr || (nr->face_debt_mask &
                          static_cast<uint8_t>(1u << face_toward)) == 0)
              {
                continue;
              }
              if (PeerCoverageMeets(pub_gen, nr->waiting_peer_gen[face_toward]))
              {
                demand.NoteFaceDebtSatisfied(
                    n, static_cast<uint8_t>(1u << face_toward), pub_gen);
              }
            }
          }
        }
        (void)TryPromoteLitColumn(world_ref, col, world_ref.GetColumnFlowExecutor());
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks5()
{
  return [this](glm::ivec3 chunk_coord)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return;
        }
        UWorld &world_ref = *world_ptr;
        const glm::ivec2 col(chunk_coord.x, chunk_coord.z);
        // FaceDebt census only — Dirty admission stays at mismatch writers
        // (material / PublishedEmpty), not light-accepted Retain.
        world_ref.GetColumnRecords().NoteFaceDebt(col,-1,
            MakeRecordBirthProducer(world_ref,ColumnRecordProducerKind::CoordinatorFaceDebt,
                chunk_coord,chunk_coord,static_cast<uint32_t>(-1)));
        EnqueueFaceDebtRepair(chunk_coord);
        // A37 H2: single authority gate (cutover ⇒ authority).
        if (ChunkDemandAuthorityEnabled())
        {
          // Face wait stamps are coverage generations; geometry revisions
          // are a separate domain and cannot be used as a fallback.
          UChunkRenderDemandStore &demand = world_ptr->GetRenderDemandStore();
          const uint64_t world_epoch = world_ref.GetMeshService()
                                           .GetCache()
                                           .GetCaptureStore()
                                           .WorldEpoch();
          auto bind_current_identity = [&](glm::ivec3 coord)
          {
            if (const UChunk *ch =
                    world_ref.GetBlockWorld().GetChunkManager().GetChunk(coord))
            {
              demand.BindIdentity(coord, world_epoch, ch->GetIncarnation());
            }
          };
          bind_current_identity(chunk_coord);
          auto peer_cov_gen = [&](const std::optional<glm::ivec3> &peer) -> uint64_t
          {
            if (!peer)
              return 0; // Unknown generation; the face debt is not satisfied.
            bind_current_identity(*peer);
            return PublishedCoverageGeneration(demand, *peer);
          };
          for (int f = 0; f < 6; ++f)
          {
            const uint8_t bit = static_cast<uint8_t>(1u << f);
            // A39 P3: UnknownPeer keeps waiting=0 (never fabricate need=1).
            const uint64_t need =
                peer_cov_gen(OffsetChunkForRepair(chunk_coord, ChunkMeshFaceNeighborDelta(f)));
            demand.NoteFaceDebt(chunk_coord, bit, need);
          }
          // Coverage desire with face debt; geometry uses the mesh-revision
          // domain consumed by publication, light uses the field revision.
          // Never stub g=1,l=1 — that invents unrelated demand.
          uint64_t g = 0, l = 0;
          uint64_t incarnation = 0;
          if (const UChunk *ch =
                  world_ref.GetBlockWorld().GetChunkManager().GetChunk(
                      chunk_coord))
          {
            g = world_ref.GetMeshService().GetChunkMeshRevision(chunk_coord);
            l = ch->GetLightFieldRevision();
            incarnation = ch->GetIncarnation();
          }
          if (const ChunkRenderDemandRecord *r = demand.Find(chunk_coord))
          {
            if (r->desired_geom_rev != 0)
            {
              g = r->desired_geom_rev;
            }
            if (r->desired_light_rev != 0)
            {
              l = r->desired_light_rev;
            }
            if (g == 0 && r->published_geom_rev != 0)
            {
              g = r->published_geom_rev;
            }
            if (l == 0 && r->published_light_rev != 0)
            {
              l = r->published_light_rev;
            }
          }
          if (g != 0 || l != 0)
          {
            // Geometry and publication use the same mesh-revision domain;
            // coverage can remain independently unsatisfied.
            // Coverage publication needs face_debt_mask==0, and a debt
            // against an unknown peer cannot clear until that peer loads.
            // Desire coverage only when every face peer is loaded; an
            // all-known-peers debt is a live repair, an unknown-peer debt
            // parks (waiting_peer_gen=0) until the peer publishes. Raising
            // coverage for unknown peers held demand_stop_converged false
            // for the whole stop (PERF-0.30: ~378 interior ring-edge
            // records, desired=1 published=0, peers outside the ring).
            bool all_face_peers_loaded = true;
            for (int f = 0; f < 6; ++f)
            {
              const auto checked_coverage_peer = OffsetChunkForRepair(chunk_coord, ChunkMeshFaceNeighborDelta(f));
              if (!checked_coverage_peer || !world_ref.GetBlockWorld().GetChunkManager().GetChunk(*checked_coverage_peer))
              {
                all_face_peers_loaded = false;
                break;
              }
            }
            (void)demand.NoteDemand(chunk_coord, g, l,
                                    /*desired_coverage_gen=*/
                                    all_face_peers_loaded ? 1 : 0,
                                    /*now_ms=*/0.0, world_epoch, incarnation);
          }
        }
        world_ref.NoteUnfinishedColumnDirty(col);
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks6()
{
  return [this](glm::ivec3 chunk_coord)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return;
        }
        UWorldMeshService &mesh_service = world_ptr->GetMeshService();
        // A retained material upload still needs a successor, but repeated
        // rejects must not advance the target that successor is building.
        // Requeue only when demand owns this exact unpublished revision;
        // otherwise create the first dirty target with a normal revision bump.
        if (ChunkDemandAuthorityEnabled())
        {
          const UChunkRenderDemandStore &demand = world_ptr->GetRenderDemandStore();
          const ChunkRenderDemandRecord *record = demand.Find(chunk_coord);
          const uint64_t current_geom_rev =
              mesh_service.GetChunkMeshRevision(chunk_coord);
          if (record && record->has_active_attempt &&
              record->desired_geom_rev == current_geom_rev &&
              record->published_geom_rev < current_geom_rev)
          {
            mesh_service.RequeueDirtyPriority(
                chunk_coord, MeshRevisionBumpReason::FaceDebtMaterialRetry);
            return;
          }
        }
        mesh_service.MarkDirty(chunk_coord,
                               MeshRevisionBumpReason::FaceDebtMaterialRetry);
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks7()
{
  return [this](glm::ivec3 chunk_coord, uint8_t mask)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr || mask == 0)
        {
          return;
        }
        UWorld &world_ref = *world_ptr;
        const glm::ivec2 col(chunk_coord.x, chunk_coord.z);
        if (ChunkDemandAuthorityEnabled())
        {
          UChunkRenderDemandStore &demand = world_ptr->GetRenderDemandStore();
          const uint64_t world_epoch = world_ref.GetMeshService()
                                           .GetCache()
                                           .GetCaptureStore()
                                           .WorldEpoch();
          uint64_t incarnation = 0;
          if (const UChunk *chunk =
                  world_ref.GetBlockWorld().GetChunkManager().GetChunk(
                      chunk_coord))
          {
            incarnation = chunk->GetIncarnation();
            demand.BindIdentity(chunk_coord, world_epoch, incarnation);
          }
          // BoundaryOverlay is a target-local stale-capture obligation. Do
          // not encode it as a peer publication generation.
          demand.NoteBoundaryOverlayDebt(chunk_coord, mask);
          EnqueueFaceDebtRepair(chunk_coord);

          uint64_t geom =
              world_ref.GetMeshService().GetChunkMeshRevision(chunk_coord);
          uint64_t light = 0;
          if (const UChunk *chunk =
                  world_ref.GetBlockWorld().GetChunkManager().GetChunk(
                      chunk_coord))
          {
            light = chunk->GetLightFieldRevision();
          }
          if (const ChunkRenderDemandRecord *record = demand.Find(chunk_coord))
          {
            if (record->desired_geom_rev != 0)
            {
              geom = record->desired_geom_rev;
            }
            if (record->desired_light_rev != 0)
            {
              light = record->desired_light_rev;
            }
            if (geom == 0)
            {
              geom = record->published_geom_rev;
            }
            if (light == 0)
            {
              light = record->published_light_rev;
            }
          }
          if (geom != 0 || light != 0)
          {
            // Same unknown-peer coverage park as SetOnFaceDebtFn: a mask
            // face whose peer is not loaded cannot clear until the peer
            // publishes, so desiring coverage here would only pin the
            // record unsatisfied for the whole stop (PERF-0.30).
            bool all_mask_peers_loaded = true;
            for (int f = 0; f < 6; ++f)
            {
              if ((mask & static_cast<uint8_t>(1u << f)) == 0)
              {
                continue;
              }
              const auto checked_coverage_peer = OffsetChunkForRepair(chunk_coord, ChunkMeshFaceNeighborDelta(f));
              if (!checked_coverage_peer || !world_ref.GetBlockWorld().GetChunkManager().GetChunk(*checked_coverage_peer))
              {
                all_mask_peers_loaded = false;
                break;
              }
            }
            (void)demand.NoteDemand(chunk_coord, geom, light,
                                    /*desired_coverage_gen=*/
                                    all_mask_peers_loaded ? 1 : 0,
                                    /*now_ms=*/0.0, world_epoch, incarnation);
          }
        }
        else
        {
          world_ref.GetColumnRecords().ApplyFaceDebtMask(col, mask,
              MakeRecordBirthProducer(world_ref,ColumnRecordProducerKind::CoordinatorFaceMask,
                  chunk_coord,chunk_coord,mask));
          EnqueueFaceDebtRepair(chunk_coord);
        }
        world_ref.NoteUnfinishedColumnDirty(col);
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks8()
{
  return [this](glm::ivec3 chunk_coord, uint8_t missing_face_mask)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return;
        }
        UWorld &world_ref = *world_ptr;
        const uint64_t world_epoch = world_ref.GetMeshService()
                                         .GetCache()
                                         .GetCaptureStore()
                                         .WorldEpoch();
        if (const UChunk *chunk =
                world_ref.GetBlockWorld().GetChunkManager().GetChunk(
                    chunk_coord))
        {
          UChunkRenderDemandStore &demand = world_ptr->GetRenderDemandStore();
          demand.BindIdentity(chunk_coord, world_epoch,
                              chunk->GetIncarnation());
          if (chunk->GetNonAirCount() == 0)
          {
            missing_face_mask = 0;
          }
          demand.NoteBoundaryOverlayPublished(chunk_coord, missing_face_mask);
        }
        if (missing_face_mask != 0)
        {
          EnqueueFaceDebtRepair(chunk_coord);
        }
        world_ref.NoteUnfinishedColumnDirty(
            glm::ivec2(chunk_coord.x, chunk_coord.z));
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks9()
{
  return [this](glm::ivec3 chunk_coord)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return;
        }
        UWorld &world_ref = *world_ptr;
        const glm::ivec2 col(chunk_coord.x, chunk_coord.z);
        world_ref.GetColumnRecords().NotePublishProgress(col,
            MakeRecordBirthProducer(world_ref,ColumnRecordProducerKind::CoordinatorPublishProgress,
                chunk_coord,chunk_coord));
        ColumnRecord &rec = world_ref.GetColumnRecords().GetOrCreate(col,
            MakeRecordBirthProducer(world_ref,ColumnRecordProducerKind::CoordinatorPublishFollowup,
                chunk_coord,chunk_coord));
        if (rec.visual == ColumnVisualState::NeedRelight ||
            rec.visual == ColumnVisualState::NeedRemesh ||
            rec.visual == ColumnVisualState::Ready)
        {
          rec.visual = ColumnVisualState::Publishing;
        }
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks10()
{
  return [this](glm::ivec3 chunk_coord)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return;
        }
        UWorld &world_ref = *world_ptr;
        // Publisher known → clear own face debt for this chunkXYZ (P2.4).
        // Cutover ON → skip column ClearFaceDebt (would wipe other Y-slices).
        if (ChunkDemandAllowsColumnFaceDebtClear())
        {
          world_ref.GetColumnRecords().ClearFaceDebt(
              glm::ivec2(chunk_coord.x, chunk_coord.z),-1,
              MakeRecordBirthProducer(world_ref,ColumnRecordProducerKind::CoordinatorFirstCoverage,
                  chunk_coord,chunk_coord,static_cast<uint32_t>(-1)));
        }
        if (kChunkDemandShadow() || ChunkDemandCutoverEnabled())
        {
          // A27/A32: first coverage — per-face clear + subscriber satisfy.
          UChunkRenderDemandStore &demand = world_ptr->GetRenderDemandStore();
          const uint64_t pub_gen =
              PublishedCoverageGeneration(demand, chunk_coord);
          bool any_face_ready = false;
          if (const ChunkRenderDemandRecord *self = demand.Find(chunk_coord))
          {
            for (int f = 0; f < 6; ++f)
            {
              if ((self->face_debt_mask & static_cast<uint8_t>(1u << f)) == 0)
              {
                continue;
              }
              if (PeerCoverageMeets(pub_gen, self->waiting_peer_gen[f]))
              {
                any_face_ready = true;
                break;
              }
            }
          }
          // No record ⇒ do not fabricate any_face_ready from required=1.
          if (any_face_ready)
          {
            uint8_t clear_mask = 0;
            if (const ChunkRenderDemandRecord *self = demand.Find(chunk_coord))
            {
              for (int f = 0; f < 6; ++f)
              {
                const uint8_t bit = static_cast<uint8_t>(1u << f);
                if ((self->face_debt_mask & bit) == 0)
                {
                  continue;
                }
                if (PeerCoverageMeets(pub_gen, self->waiting_peer_gen[f]))
                {
                  clear_mask = static_cast<uint8_t>(clear_mask | bit);
                }
              }
            }
            else
            {
              // A37 H3: no record ⇒ do not fabricate clear of all faces.
              clear_mask = 0;
            }
            if (clear_mask != 0)
            {
              demand.NoteFaceDebtSatisfied(chunk_coord, clear_mask, pub_gen);
            }
            static const glm::ivec3 kSatNb[4] = {
                {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
            for (const glm::ivec3 &d : kSatNb)
            {
              const auto checked_peer_coord = OffsetChunkForRepair(chunk_coord, d);
              if (!checked_peer_coord)
                continue;
              const glm::ivec3 n = *checked_peer_coord;
              const int face_toward = SeaSeamPeerFaceTowardPublisher(d.x, d.z);
              if (face_toward < 0 || face_toward > 5)
              {
                continue;
              }
              const ChunkRenderDemandRecord *nr = demand.Find(n);
              if (!nr || (nr->face_debt_mask &
                          static_cast<uint8_t>(1u << face_toward)) == 0)
              {
                continue;
              }
              const uint64_t need = nr->waiting_peer_gen[face_toward];
              if (PeerCoverageMeets(pub_gen, need))
              {
                demand.NoteFaceDebtSatisfied(
                    n, static_cast<uint8_t>(1u << face_toward), pub_gen);
              }
            }
          }
        }
        const ProceduralSettings &settings = world_ref.GetProceduralSettings();
        const int sea_cy = settings.SeaLevel / CHUNK_SIZE;
        const glm::ivec3 focus_block = world_ref.GetPreferredLoadFocusBlock();
        const glm::ivec3 focus_g = UChunkManager::WorldToChunk(focus_block);
        // SoT 090834: near-fluid from air must not open underwater subsea_band.
        const SeaSeamEyeContext seam_eye = ClassifySeaSeamEyeContext(
            static_cast<float>(focus_block.y),
            static_cast<float>(settings.SeaLevel),
            world_ref.HasNearbyFluidSurface(focus_block, 24));
        UWorldMeshService &mesh = world_ref.GetMeshService();
        constexpr auto &kFaceNb = ColumnCoordinatorRecordDomain::Horizontal;
        int face_debt_remesh_n = 0;
        constexpr int kFaceDebtRemeshCap = int(kFaceNb.size());
        for (const glm::ivec3 &d : kFaceNb)
        {
          if (face_debt_remesh_n >= kFaceDebtRemeshCap)
          {
            break;
          }
          const auto checked_peer_coord = OffsetChunkForRepair(chunk_coord, d);
          if (!checked_peer_coord)
            continue;
          const glm::ivec3 n = *checked_peer_coord;
          const int64_t horiz = ChunkRepairHorizontalDistance(
              {n.x,n.z},{focus_g.x,focus_g.z});
          if (horiz > 4)
          {
            continue;
          }
          const int face_toward = SeaSeamPeerFaceTowardPublisher(d.x, d.z);
          const bool face_overlay =
              mesh.HasActiveBoundaryOverlayFace(n, face_toward);
          const bool face_debt = world_ref.GetColumnRecords().HasFaceDebtFace(
              glm::ivec2(n.x, n.z), face_toward);
          // SeamCoverageManifest carries coverage generations, never mesh
          // geometry revisions. Unknown coverage remains unresolved.
          UChunkRenderDemandStore &demand = world_ptr->GetRenderDemandStore();
          const uint64_t peer_pub =
              PublishedCoverageGeneration(demand, chunk_coord);
          uint64_t required = 1;
          if (face_toward >= 0 && face_toward <= 5)
          {
            if (const ChunkRenderDemandRecord *nr = demand.Find(n))
            {
              if (nr->waiting_peer_gen[face_toward] > 0)
              {
                required = nr->waiting_peer_gen[face_toward];
              }
            }
          }
          if (!PeerReadyBeforeSubscribe(peer_pub, required))
          {
            continue;
          }
          // A32 S4: per-face debt + published gens (no broadcast to all 6).
          {
            const uint64_t world_epoch =
                mesh.GetCache().GetCaptureStore().WorldEpoch();
            SeamCoverageManifest seam_debt{};
            seam_debt.chunk_xyz = n;
            seam_debt.world_epoch = world_epoch;
            seam_debt.seam_artifact_generation = peer_pub;
            seam_debt.provisional = true;
            uint64_t published_peer_gen[6]{};
            // Face toward publisher requires peer_pub; other faces read
            // that face's neighbor publish rev (0 = unused / satisfied).
            for (int f = 0; f < 6; ++f)
            {
              const auto checked_manifest_peer = OffsetChunkForRepair(n, ChunkMeshFaceNeighborDelta(f));
              published_peer_gen[f] = checked_manifest_peer
                  ? PublishedCoverageGeneration(demand, *checked_manifest_peer) : 0;
            }
            if (face_toward >= 0 && face_toward <= 5)
            {
              seam_debt.peer_coverage_gen[face_toward] = peer_pub;
              // Publisher is the peer across face_toward — ensure slot.
              published_peer_gen[face_toward] = peer_pub;
            }
            if (!SeamCoverageFullySatisfied(seam_debt, published_peer_gen) ||
                !ShouldCommitSeamCoverage(seam_debt, peer_pub))
            {
              continue;
            }
          }
          if (!ShouldCoalesceNeighborBecameKnownSeam(
                  /*neighbor_now_known=*/true, face_overlay,
                  /*already_coalesced=*/false, face_debt))
          {
            continue;
          }
          if (!TryCoalesceSeaSeamRemesh(n))
          {
            continue;
          }
          world_ref.GetColumnRecords().NoteFaceDebt(glm::ivec2(n.x, n.z),
                                                    face_toward,
              MakeRecordBirthProducer(world_ref,
                  ColumnRecordProducerKind::CoordinatorNeighborDebt,chunk_coord,n,
                  static_cast<uint32_t>(face_toward),peer_pub,required));
          if (face_toward >= 0 && face_toward <= 5)
          {
            demand.NoteFaceDebt(n, static_cast<uint8_t>(1u << face_toward),
                                peer_pub);
          }
          mesh.MarkDirtyPriority(n, MeshRevisionBumpReason::FaceDebtCallback);
          ++face_debt_remesh_n;
        }

        // Vertical shell dependencies are not part of the horizontal sea
        // seam policy below. When a slice gains first drawable coverage,
        // durably requeue an already-published vertical peer that captured
        // this boundary as missing/unlit.
        {
          UChunkRenderDemandStore &demand = world_ptr->GetRenderDemandStore();
          const UChunk *publisher_chunk =
              world_ref.GetBlockWorld().GetChunkManager().GetChunk(chunk_coord);
          const uint64_t publisher_gen =
              PublishedCoverageGeneration(demand, chunk_coord);
          if (publisher_gen != 0)
          {
            for (int dy : {-1, 1})
            {
              const auto checked_vertical_target = OffsetChunkForRepair(chunk_coord, {0,dy,0});
              if (!checked_vertical_target)
                continue;
              const glm::ivec3 target = *checked_vertical_target;
              if (!mesh.HasDrawableGreedyMesh(target))
              {
                continue;
              }
              const int face_toward_publisher =
                  ChunkMeshFaceIndexForDelta({0, -dy, 0});
              const uint8_t face_bit =
                  static_cast<uint8_t>(1u << face_toward_publisher);
              const bool has_overlay = mesh.HasActiveBoundaryOverlayFace(
                  target, face_toward_publisher);
              const UChunk *target_chunk =
                  world_ref.GetBlockWorld().GetChunkManager().GetChunk(target);
              const ChunkRenderDemandRecord *target_demand =
                  demand.Find(target);
              const bool has_face_debt =
                  target_demand &&
                  (target_demand->face_debt_mask & face_bit) != 0;
              if (!has_overlay && !has_face_debt)
              {
                continue;
              }
              const uint64_t required_peer_gen =
                  target_demand
                      ? target_demand->waiting_peer_gen[face_toward_publisher]
                      : 0;
              if (required_peer_gen != 0 && publisher_gen < required_peer_gen)
              {
                continue;
              }
              if (has_overlay &&
                  (!publisher_chunk || !target_chunk ||
                   !demand.CanBeginBoundaryOverlayRepair(
                       target, face_toward_publisher,
                       publisher_chunk->GetIncarnation(), publisher_gen,
                       target_chunk->GetLightFieldRevision())))
              {
                if (has_face_debt)
                {
                  demand.NoteFaceDebtSatisfied(target, face_bit, publisher_gen);
                }
                continue;
              }
              if (has_face_debt)
              {
                demand.NoteFaceDebtSatisfied(target, face_bit, publisher_gen);
              }
              if (has_overlay &&
                  !demand.TryBeginBoundaryOverlayRepair(
                      target, face_toward_publisher,
                      publisher_chunk->GetIncarnation(), publisher_gen,
                      target_chunk->GetLightFieldRevision()))
              {
                continue;
              }
              mesh.QueueMeshDependencyInvalidation(target);
            }
          }
        }
        if (!ShouldRemeshSeaSeamOnFirstDrawable(chunk_coord.y, sea_cy,
                                                seam_eye))
        {
          return;
        }
        int remesh_min_y = 0;
        int remesh_max_y = 0;
        if (!TrySeaSeamRemeshYRangeForPublisher(
                settings.SeaLevel, CHUNK_SIZE, settings.MaxHeight, chunk_coord.y,
                seam_eye, remesh_min_y, remesh_max_y, settings.MinHeight) ||
            remesh_min_y > remesh_max_y)
          return; // No coalescing/admission for an unsupported or empty band.
        for (const glm::ivec3 &d : kFaceNb)
        {
          const auto checked_peer_coord = OffsetChunkForRepair(chunk_coord, d);
          if (!checked_peer_coord)
            continue;
          const glm::ivec3 n = *checked_peer_coord;
          if (!mesh.HasDrawableGreedyMesh(n))
          {
            continue;
          }
          if (!ShouldRemeshSeaSeamOnFirstDrawable(n.y, sea_cy, seam_eye))
          {
            continue;
          }
          const int face_toward = SeaSeamPeerFaceTowardPublisher(d.x, d.z);
          const bool face_overlay =
              mesh.HasActiveBoundaryOverlayFace(n, face_toward);
          const bool peer_dark =
              mesh.GetCache().ChunkHasFullyDarkFace(n) ||
              mesh.ChunkHasStaleDarkFaces(n, world_ref.GetBlockWorld());
          const bool became_known = ShouldCoalesceNeighborBecameKnownSeam(
              /*neighbor_now_known=*/true, face_overlay,
              /*already_coalesced=*/false);
          const bool remesh_peer =
              face_overlay || became_known ||
              ShouldRemeshSeaSurfaceDarkPeer(seam_eye, /*peer_drawable=*/true,
                                             /*peer_in_surface_band=*/true,
                                             face_overlay, peer_dark);
          if (!remesh_peer)
          {
            continue;
          }
          if (!TryCoalesceSeaSeamRemesh(n))
          {
            continue;
          }
          mesh.MarkTerrainChunkMeshDirtySeamed(
              glm::ivec3(n.x, 0, n.z), remesh_min_y, remesh_max_y, false,
              MeshRevisionBumpReason::FirstDrawableSeaSeam);
        }
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks11()
{
  return [this](glm::ivec3 chunk_coord)
      {
        UWorld *world_ptr = SoftDeferPolicy.world;
        if (!world_ptr)
        {
          return;
        }
        world_ptr->NoteUnfinishedColumnDirty(
            glm::ivec2(chunk_coord.x, chunk_coord.z));
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks12()
{
  return [this](glm::ivec2 col)
      {
        return SoftDeferPolicy.world != nullptr &&
               SoftDeferPolicy.world->GetColumnFlowExecutor().HasRepairTicket(col);
      };
}

auto UChunkEmergeCoordinator::MakeStoredInstallSoftDeferCallbacks13()
{
  return [this](glm::ivec3 chunk_coord)
                                  { return HasResidentChunk(chunk_coord); };
}

void UChunkEmergeCoordinator::InstallSoftDeferCallbacks(
    UWorldMeshService &mesh_service)
{
  mesh_service.SetDeferMeshUntilLitFn(
      MakeStoredInstallSoftDeferCallbacks0());
  // A42: SoftDefer must not RemoveAt LightRepair drawable remesh Dirty.
  // A42b: PendingLight ⊆ LightRepair — treat PL as LightRepair for Capture/
  // SoftDefer schedule even if stamp lag behind NotePending.
  mesh_service.SetIsLightRepairRemeshFn(
      MakeStoredInstallSoftDeferCallbacks1());
  mesh_service.SetOnLitPendingNeededFn(
      MakeStoredInstallSoftDeferCallbacks2());
  mesh_service.SetOnSoftDeferHeldFn(MakeStoredInstallSoftDeferCallbacks3());
  mesh_service.SetOnLitDrawableCommittedFn(
      MakeStoredInstallSoftDeferCallbacks4());
  mesh_service.SetOnFaceDebtFn(
      MakeStoredInstallSoftDeferCallbacks5());
  mesh_service.SetOnFaceDebtDirtyFn(
      MakeStoredInstallSoftDeferCallbacks6());
  mesh_service.SetOnFaceDebtMaskFn(
      MakeStoredInstallSoftDeferCallbacks7());
  mesh_service.SetOnBoundaryOverlayPublishedFn(
      MakeStoredInstallSoftDeferCallbacks8());
  mesh_service.SetOnGpuPipelineProgressFn(
      MakeStoredInstallSoftDeferCallbacks9());
  // R06: when coverage publishes, remesh face-neighbors in sea band that
  // still carry sticky BoundaryOverlay toward the publisher (R2 overlay-only;
  // no 3x3; underwater Y = publisher_cy; coalesce one dirty/col/frame).
  // Regression 185830 H1/W1: do NOT broaden to any-active-overlay outside
  // sea-band — remesh flood → FullyDark/blacks + flicker (R1 class).
  // Sysreset v4: FaceDebt|overlay remesh in focus ring (cap 4).
  mesh_service.SetOnFirstDrawableCoverageFn(
      MakeStoredInstallSoftDeferCallbacks10());
  mesh_service.SetOnMeshColumnDirtyFn(
      MakeStoredInstallSoftDeferCallbacks11());
  mesh_service.SetColumnFlowContainsFn(
      MakeStoredInstallSoftDeferCallbacks12());
  mesh_service.SetChunkResidentFn(MakeStoredInstallSoftDeferCallbacks13());
  SoftDeferCallbacksInstalled = true;
}

MemberCallbackStorageSnapshot UChunkEmergeCoordinator::InspectStoredCallbacks(const UWorldMeshService &mesh,const UWorld &world,bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UChunkEmergeCoordinator*>(this);const auto &cache=mesh.GetCache();
  known=known && (!SoftDeferPolicy.world || SoftDeferPolicy.world==&world);
  SetReferenceMemberCallback(out,MemberCallbackCell::DeferMesh,&cache.DeferMeshUntilLit,self.MakeStoredInstallSoftDeferCallbacks0(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::LightRepair,&cache.IsLightRepairRemesh,self.MakeStoredInstallSoftDeferCallbacks1(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::LitPending,&cache.OnLitPendingNeeded,self.MakeStoredInstallSoftDeferCallbacks2(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::SoftHeld,&cache.OnSoftDeferHeld,self.MakeStoredInstallSoftDeferCallbacks3(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::LitCommitted,&cache.OnLitDrawableCommitted,self.MakeStoredInstallSoftDeferCallbacks4(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::FaceDebt,&cache.OnFaceDebt,self.MakeStoredInstallSoftDeferCallbacks5(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::FaceDirty,&cache.OnFaceDebtDirty,self.MakeStoredInstallSoftDeferCallbacks6(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::FaceMask,&cache.OnFaceDebtMask,self.MakeStoredInstallSoftDeferCallbacks7(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::Boundary,&cache.OnBoundaryOverlayPublished,self.MakeStoredInstallSoftDeferCallbacks8(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::GpuProgress,&cache.OnGpuPipelineProgress,self.MakeStoredInstallSoftDeferCallbacks9(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::FirstCoverage,&cache.OnFirstDrawableCoverage,self.MakeStoredInstallSoftDeferCallbacks10(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::MeshColumnDirty,&mesh.OnMeshColumnDirtyFn,self.MakeStoredInstallSoftDeferCallbacks11(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::FlowContains,&mesh.ColumnFlowContainsFn,self.MakeStoredInstallSoftDeferCallbacks12(),1,reinterpret_cast<uintptr_t>(this),known);
  SetReferenceMemberCallback(out,MemberCallbackCell::Resident,&cache.ChunkResidentFn,self.MakeStoredInstallSoftDeferCallbacks13(),1,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
