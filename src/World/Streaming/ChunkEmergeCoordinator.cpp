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
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/MeshCaptureWorker.h"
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
}

void UChunkEmergeCoordinator::ResetFaceDebtEpoch(UWorld &world)
{
  const uint64_t mesh_world_epoch =
      world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  if (FaceDebtWorldEpoch_ != mesh_world_epoch)
  {
    PendingFaceDebtRepairs_.clear();
    PendingFaceDebtRepairSet_.clear();
    FaceDebtWorldEpoch_ = mesh_world_epoch;
  }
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

#ifndef NDEBUG
int gMeshTelemetryTick{0};
#endif

} // namespace

UChunkEmergeCoordinator::FrameBudget UChunkEmergeCoordinator::ComputeBudget(
    const ProceduralSettings &procedural, float movement_speed,
    int default_load_ops, double last_frame_ms) const
{
  FrameBudget budget;
  const bool boost = movement_speed > procedural.MovementSpeedBoostThreshold;
  budget.MaxChunkCommits = boost ? procedural.MaxChunkCommitsPerFrameBoost
                                 : procedural.MaxChunkCommitsPerFrame;
  budget.MaxLoadOps =
      boost ? procedural.MaxLoadOpsPerFrameBoost : default_load_ops;
  budget.MaxMeshDrain = kDefaultMeshDrain;
  budget.MaxMeshSchedule = kDefaultMeshSchedule;
  const bool moving = movement_speed > procedural.MovementPrefetchThreshold;
  if (moving)
  {
    // Phase C: 8ms emerge contract — cap mesh work while cruising.
    budget.MaxMeshDrain = std::min(budget.MaxMeshDrain, 6);
    budget.MaxMeshSchedule = std::min(budget.MaxMeshSchedule, 6);
    budget.MaxChunkCommits = std::min(budget.MaxChunkCommits, 1);
  }
  if (last_frame_ms > 24.0)
  {
    // Hitch: cut commits/load, keep mesh drain so Dirty does not spiral.
    budget.MaxChunkCommits = 1;
    budget.MaxLoadOps = std::max(1, budget.MaxLoadOps / 2);
  }
  else if (last_frame_ms > 20.0 && boost)
  {
    budget.MaxChunkCommits = std::max(2, budget.MaxChunkCommits) - 1;
    budget.MaxLoadOps = std::max(2, budget.MaxLoadOps) - 1;
  }
  if (boost && last_frame_ms <= 20.0)
  {
    budget.MaxMeshDrain =
        std::max(budget.MaxMeshDrain, MeshDeliveryBudget::Scale(budget.MaxChunkCommits, 2, 0));
    budget.MaxMeshSchedule = budget.MaxMeshDrain;
  }
  return budget;
}

UChunkEmergeCoordinator::FrameBudget
UChunkEmergeCoordinator::WarmupBudget(int mesh_flush)
{
  FrameBudget budget;
  budget.MaxChunkCommits = mesh_flush;
  budget.MaxLoadOps = mesh_flush;
  budget.MaxMeshDrain = mesh_flush;
  budget.MaxMeshSchedule = mesh_flush;
  return budget;
}

UChunkEmergeCoordinator::FrameBudget
UChunkEmergeCoordinator::CooperativeWarmupBudget(int coop_budget)
{
  // Era20: shrink vs Era19×8/128 (enter app_update≈2s), but keep enough to
  // seed r≤2 before InGame so land miss doesn't stick from empty spawn ring.
  const int mesh = MeshDeliveryBudget::Warmup(false, coop_budget);
  FrameBudget budget;
  budget.MaxMeshDrain = mesh;
  budget.MaxMeshSchedule = mesh;
  return budget;
}

UChunkEmergeCoordinator::FrameBudget
UChunkEmergeCoordinator::CreateMeshWarmupBudget(int coop_budget)
{
  const auto hardware = std::thread::hardware_concurrency();
  const int threads = int(std::clamp(hardware ? hardware : 4u, 2u, 16u));
  const int mesh = MeshDeliveryBudget::Scale(coop_budget, 24, threads * 32, 512);
  FrameBudget budget;
  budget.MaxMeshDrain = mesh;
  budget.MaxMeshSchedule = mesh;
  return budget;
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
  const auto [entry, inserted] = PendingFaceDebtRepairSet_.insert(coord);
  if (inserted)
  {
    try
    {
      PendingFaceDebtRepairs_.push_back(coord);
    }
    catch (...)
    {
      // The durable debt remains at its producer. A membership marker may
      // suppress retry only after the actual queue has accepted this input.
      PendingFaceDebtRepairSet_.erase(entry);
      throw;
    }
  }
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

static double
MeshPrepElapsedMs(std::chrono::high_resolution_clock::time_point t0)
{

  return std::chrono::duration<double, std::milli>(
             std::chrono::high_resolution_clock::now() - t0)
      .count();
}

void UChunkEmergeCoordinator::TickMeshEmerge(
    UWorld &world, const StreamingPressureCaps &pressure)
{
  CUBA_ZONE("ChunkEmerge.TickMeshEmerge");
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.focus_miss_census");
  ResetFaceDebtEpoch(world);
  const auto emerge_t0 = std::chrono::high_resolution_clock::now();

  auto prep_t = emerge_t0;
  double prep_missing_ms = 0.0;
  double prep_unfinished_ms = 0.0;
  double prep_sticky_ms = 0.0;
  double prep_drop_dirty_ms = 0.0;
  double prep_admission_ms = 0.0;
  double prep_schedule_clamp_ms = 0.0;
  double prep_softdefer_policy_ms = 0.0;
  double prep_isolated_miss_ms = 0.0;
  double prep_column_flow_drain_ms = 0.0;
  double prep_sync_focus_ring_ms = 0.0;
  double prep_recover_ms = 0.0;
  double prep_warmup_ms = 0.0;
  double prep_softdefer_pre_ms = 0.0;
  double prep_dirty_thrash_ms = 0.0;
  double prep_schedule_policy_ms = 0.0;
  double prep_post_admit_drain_ms = 0.0;
  double prep_hole_force_ms = 0.0;
  double prep_cancel_async_ms = 0.0;
  double prep_spawn_ring_ms = 0.0;
  int prep_heavy_walk_n = 0;
  int prep_cancel_async_n = 0;
  UBlockRegistry &registry = world.GetBlockRegistry();
  UWorldMeshService &mesh_service = world.GetMeshService();
  // Count any Immediate this tick (including early idle paths).
  mesh_service.ResetImmediateMeshStats();
  mesh_service.ResetFrameCaptureRetryTelemetry();
  // Cruise SOTA: early ColumnFlow sites only Enqueue; one DrainBudget at end.
  int column_flow_drain_n = 0;
  int column_flow_admit_batch = 1;
  int idle_seam_budget_this_frame = 0;
  // Phase 5.3.2: ≤2 SoftDefer PreferKick / stuck FirstMesh escapes per frame.
  // A29 U1: raise under SoftDefer empty ownership storm (AF SoftDeferOwned~50).
  int stuck_escape_fm_budget = 2;
  auto note_column_flow_drain = [&](int drain_n, int admit_batch)
  {
    column_flow_drain_n = std::max(column_flow_drain_n, drain_n);
    column_flow_admit_batch = std::max(column_flow_admit_batch, admit_batch);
  };
  const ProceduralSettings &procedural = world.GetProceduralSettings();
  const float movement_speed = world.GetLastMovementSpeed();
  // Mesh-while-moving uses prefetch threshold so cruise flight drains Dirty.
  const bool moving = movement_speed > procedural.MovementPrefetchThreshold;
  const bool moving_fast =
      movement_speed > procedural.MovementSpeedBoostThreshold;
  const double last_frame_wall_ms = world.GetLastMovementFrameMs();
  const double last_do_movement_ms = world.GetPhysicsTelemetry().DoMovementMs;
  // Use DoMovement time (actual CPU work) for emerge budgeting so GL swap
  // stalls do not starve the meshing pipeline.
  const double last_frame_ms =
      last_do_movement_ms > 0.5 ? last_do_movement_ms : last_frame_wall_ms;

  const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
  const glm::ivec3 focus_ground = UChunkManager::WorldToChunk(focus_block);
  const glm::ivec3 focus_ground_horiz(focus_ground.x, 0, focus_ground.z);
  const auto repair_focus = TryRepairFocusEnvelope(
      world.GetEffectiveRenderDistance(), focus_ground);
  if (!repair_focus)
    return; // Unsupported numeric envelope retains pending repair owners.
  const int focus_radius = repair_focus->radius;
  using Direct = ColumnDirectFlow;
  Direct::Begin(world, focus_ground);
  mesh_service.GetCache().SetLeadingMeshMotion(
      moving && !world.IsEnterSessionActive() && !world.IsEnterLitGateActive());
  mesh_service.SetMeshRebuildFocus(focus_ground, focus_radius,
                                   world.GetStreamingFrameEpoch());
  // Soft-defer / V2a: no first-mesh while PendingLight except underfeet; remesh
  // of existing mesh is deferred even underfeet (player dig dark overwrite).
  // Cold SoftDefer hole: also allow first-mesh for the single nearest missing
  // chunk (dark preview) so visual_holes cannot plate cold_relight 4–6s while
  // Y-band Capture keeps finalize_gate=false (f2_cold_finalize).
  // Phase5 S3 E-HasMissing: reuse Refresh FocusMissingMesh same epoch.
  // HasMissing first — FindNearest walks all loaded chunks with solid probes
  // even when there is no hole (CB mesh_emerge_prep ~5ms on no-hole fly).
  const auto &ring_for_miss = world.GetFocusRingVisualSample();
  const bool refresh_miss_same_epoch =
      ring_for_miss.valid &&
      ring_for_miss.frame_epoch == world.GetStreamingFrameEpoch();
  constexpr int kFocusVisualMissingMeshBacklogThreshold = 24;
  const auto &focus_visual_telem = world.GetPhysicsTelemetry();
  // FocusVisualMissingMeshN is the ordinary render-readiness census. The
  // separate FocusDataCensusValid flag gates only the opt-in voxel-occupancy
  // diagnostics and must not disable FirstMesh demand in normal play.
  const bool focus_visual_missing_mesh_backlog =
      focus_visual_telem.FocusVisualMissingMeshN >=
      kFocusVisualMissingMeshBacklogThreshold;
  const bool missing_visible_mesh =
      refresh_miss_same_epoch
          ? (world.GetPhysicsTelemetry().FocusMissingMesh != 0 ||
             focus_visual_missing_mesh_backlog)
          : (focus_visual_missing_mesh_backlog ||
             mesh_service.HasMissingGreedyMeshInHorizontalRadius(
                 world.GetBlockWorld(), focus_ground, focus_radius));
  // Era22 I-M8: track miss witness age (~120 frames ≈ 1 period ≈2s).
  if (missing_visible_mesh)
  {
    MissWitnessAgeFrames = std::min(MissWitnessAgeFrames + 1, 1000000);
  }
  else
  {
    MissWitnessAgeFrames = 0;
    MissStuckSelfHealPeriod = 0;
    MissStuckForcePinPeriod = 0;
    MissWitnessRemeshLatched = false;
  }
  glm::ivec3 nearest_missing_hole{};
  bool have_nearest_missing = false;
  int prep_find_nearest_n = 0;
  if (missing_visible_mesh && mesh_service.GetAsyncInFlightCount() < 32)
  {
    const auto &miss_telem = world.GetPhysicsTelemetry();
    if (MissWitnessAgeFrames > 0 && miss_telem.MissHoriz >= 0)
    {
      nearest_missing_hole =
          glm::ivec3(miss_telem.MissCx, miss_telem.MissCy, miss_telem.MissCz);
      have_nearest_missing = true;
    }
    else
    {
      ++prep_find_nearest_n;
      have_nearest_missing = mesh_service.FindNearestMissingGreedyMesh(
          world.GetBlockWorld(), focus_ground, focus_radius,
          nearest_missing_hole);
    }
  }
  prep_missing_ms = MeshPrepElapsedMs(prep_t);
  prep_t = std::chrono::high_resolution_clock::now();
  double prep_pending_light_ms = 0.0;
  double prep_softdefer_setup_ms = 0.0;
  double prep_dirty_count_ms = 0.0;
  double prep_black_sticky_ms = 0.0;
  const auto &ring_sample = world.GetFocusRingVisualSample();
  const bool ring_sample_ok =
      ring_sample.valid &&
      ring_sample.frame_epoch == world.GetStreamingFrameEpoch();
  bool pending_near_light = false;
  int pending_focus_count = 0;
  if (ring_sample_ok)
  {
    pending_focus_count = ring_sample.pending_light;
    pending_near_light = pending_focus_count > 0;
    prep_pending_light_ms = MeshPrepElapsedMs(prep_t);
  }
  else
  {
    pending_near_light =
        world.HasPendingLightBeforeMeshNear(focus_ground_horiz, focus_radius);
    pending_focus_count =
        world.CountPendingLightBeforeMeshNear(focus_ground_horiz, focus_radius);
    prep_pending_light_ms = MeshPrepElapsedMs(prep_t);
  }
  // Resolve enter-warmup outside SoftDefer setup timer —
  // IsCreateSpawnWarmupSettled can O(FOV) scan until latched (was ~33–55ms
  // mislabeled as softdefer_setup).
  const auto warmup_t0 = std::chrono::high_resolution_clock::now();
  // A latched create/preload result cannot switch an active enter session to
  // cruise abort budgets: ready CPU results still need their consumers.
  const bool enter_warmup_active = world.IsEnterSessionActive() ||
                                   world.IsEnterLitGateActive() ||
                                   !world.IsCreateSpawnWarmupSettled();
  prep_warmup_ms = MeshPrepElapsedMs(warmup_t0);
  prep_t = std::chrono::high_resolution_clock::now();
  // Phase5 S3: coalesce DrainIdle / DropRemesh to one call per frame.
  bool want_drain_idle = false;
  int drain_idle_budget = 0;
  bool drain_idle_allow_sync = false;
  int prep_drain_idle_n = 0;
  auto request_drain_idle = [&](int budget, bool allow_sync)
  {
    want_drain_idle = true;
    drain_idle_budget = std::max(drain_idle_budget, budget);
    drain_idle_allow_sync = drain_idle_allow_sync || allow_sync;
    ++prep_drain_idle_n;
  };
  auto flush_drain_idle = [&]()
  {
    if (!want_drain_idle)
    {
      return;
    }
    world.GetColumnFlowExecutor().DrainIdlePendingLight(
        world, focus_ground_horiz, focus_radius, drain_idle_budget,
        drain_idle_allow_sync, last_frame_ms, pending_focus_count,
        missing_visible_mesh);
    want_drain_idle = false;
  };
  bool want_drop_remesh = false;
  int drop_remesh_keep_h = INT_MAX;
  int drop_remesh_keep_cy = kNoChunkSlice;
  bool drop_remesh_only = true;
  bool drop_remesh_use_preferred_cy = false;
  int prep_drop_remesh_n = 0;
  auto request_drop_remesh =
      [&](int keep_h, int keep_cy, bool remesh_only, bool use_preferred_cy)
  {
    want_drop_remesh = true;
    drop_remesh_keep_h = std::min(drop_remesh_keep_h, keep_h);
    if (keep_cy != kNoChunkSlice)
    {
      drop_remesh_keep_cy = (drop_remesh_keep_cy == kNoChunkSlice)
                                ? keep_cy
                                : std::min(drop_remesh_keep_cy, keep_cy);
    }
    drop_remesh_only = drop_remesh_only && remesh_only;
    drop_remesh_use_preferred_cy =
        drop_remesh_use_preferred_cy || use_preferred_cy;
    ++prep_drop_remesh_n;
  };
  // Phase5 S3b: fixed 5ms prep budget from emerge_t0 (shared stream cut).
  constexpr double kPrepBudgetMs = 5.0;
  auto prep_deadline_overrun = [&]()
  { return MeshPrepElapsedMs(emerge_t0) >= kPrepBudgetMs; };
  int prep_deadline_hit = 0;
  const int unlit_near_count = world.GetPhysicsTelemetry().FocusDarkMesh;
  // Stable SoftDefer policy: POD update each frame; Set*Fn once (not every
  // frame).
  SoftDeferPolicy.world = &world;
  SoftDeferPolicy.focus_ground = focus_ground_horiz;
  SoftDeferPolicy.focus_radius = focus_radius;
  SoftDeferPolicy.have_nearest_missing = have_nearest_missing;
  SoftDeferPolicy.nearest_missing_hole = nearest_missing_hole;
  SoftDeferPolicy.missing_visible_mesh = missing_visible_mesh;
  SoftDeferPolicy.pending_focus_count = pending_focus_count;
  SoftDeferPolicy.unlit_near_count = unlit_near_count;
  if (!SoftDeferCallbacksInstalled)
  {
    InstallSoftDeferCallbacks(mesh_service);
  }
  std::optional<DirtyTickDomain::Frame> dirty_frame;
  if (auto *report=DirtyTickDomain::observer)
    dirty_frame.emplace(*report,world,BoundaryOwnerDomain::DirtyOwner(mesh_service.GetCache()));
  if (ColumnFrameObservation::Path())
    ColumnFrameObservation::Read(world, ColumnFrameObservation::Face, std::clamp(LastBudget.MaxMeshSchedule, 1, 8), 0, world.DeferredRelightRetries.FrontJobId());
  DrainFaceDebtRepairs(world, std::clamp(LastBudget.MaxMeshSchedule, 1, 8));
  prep_softdefer_setup_ms = MeshPrepElapsedMs(prep_t);
  prep_t = std::chrono::high_resolution_clock::now();

  const size_t pending_dirty_early = mesh_service.GetDirtyCount();
  const int pending_async_early = mesh_service.GetAsyncInFlightCount();
  // Phase 1a: never second O(R²) CountUnfinished here — reuse Streaming sample.
  bool sample_valid = false;
  const int not_ready_early =
      world.GetLastUnfinishedVisualSample(&sample_valid);
  int focus_dirty_early = 0;
  if (ring_sample_ok)
  {
    focus_dirty_early = ring_sample.dirty_n;
    prep_dirty_count_ms = MeshPrepElapsedMs(prep_t);
  }
  else
  {
    focus_dirty_early = mesh_service.CountDirtyWithinHorizontalRadius(
        focus_ground_horiz, focus_radius);
    prep_dirty_count_ms = MeshPrepElapsedMs(prep_t);
  }
  prep_t = std::chrono::high_resolution_clock::now();
  const bool near_mesh_backlog = focus_dirty_early > 0 || missing_visible_mesh;
  (void)pending_near_light;
  int black_sticky = 0;
  if (ring_sample_ok)
  {
    black_sticky = ring_sample.black_sticky;
    prep_black_sticky_ms = MeshPrepElapsedMs(prep_t);
  }
  else
  {
    black_sticky =
        world.CountBlackStickyFocusMeshes(focus_ground, focus_radius);
    prep_black_sticky_ms = MeshPrepElapsedMs(prep_t);
  }
  prep_unfinished_ms = prep_pending_light_ms + prep_softdefer_setup_ms +
                       prep_dirty_count_ms + prep_black_sticky_ms;
  const double prep_total_ms = MeshPrepElapsedMs(emerge_t0);
  bool prep_over_budget = moving && prep_total_ms > 14.0;
  prep_t = std::chrono::high_resolution_clock::now();
  // Lit-but-dirty catch-up: only when focus still has *missing* mesh pressure.
  // Remesh-of-existing (fd high, nr from Dirty/Active) must not latch forever —
  // IsColumnRenderReady no longer counts Dirty; keep debt off for remesh-only.
  const bool idle_remesh_debt = !moving && pending_focus_count == 0 &&
                                black_sticky == 0 && !missing_visible_mesh &&
                                sample_valid && not_ready_early > 32;
  // Focus lit-but-dirty backlog with nr≈0 still fails F2 fd_end≤280. Use a
  // small persistence latch: activate debt only when dirty is high for several
  // consecutive idle frames and does not improve.
  int &idle_focus_dirty_prev = RuntimeState_.IdleFocusDirtyPrev;
  int &idle_focus_dirty_high_frames = RuntimeState_.IdleFocusDirtyHighFrames;
  const auto focus_dirty_debt =
      EvaluateIdleFocusDirtyDebt(IdleFocusDirtyDebtInput{
          moving, pending_focus_count, black_sticky, missing_visible_mesh,
          focus_dirty_early, idle_focus_dirty_prev,
          idle_focus_dirty_high_frames});
  idle_focus_dirty_prev = focus_dirty_debt.prev_focus_dirty_next;
  idle_focus_dirty_high_frames = focus_dirty_debt.high_frames_next;
  const bool idle_focus_dirty_debt = focus_dirty_debt.active;
  // Pipeline full with no visual light debt → remesh thrash (manual 214430 /
  // 221846: async=42 with Dirty 58–224). Do not require Dirty>200.
  const bool remesh_thrash_only =
      pending_async_early >= 36 && pending_focus_count == 0 &&
      black_sticky == 0 && !missing_visible_mesh && !idle_remesh_debt;
  const bool idle_stop = !moving && (pending_focus_count > 0 ||
                                     black_sticky > 0 || missing_visible_mesh ||
                                     idle_remesh_debt || idle_focus_dirty_debt);
  const bool idle_recovery = idle_stop;
  const bool async_saturated_idle = pending_async_early >= 36;
  int &idle_cancel_cooldown = RuntimeState_.IdleCancelCooldown;
  if (idle_recovery)
  {
    // Light debt with clean visuals (sticky=0, missing=0): promote often so
    // PendingLight cannot sit at ~30+ while relight_drain≈0 after Keys ghosts.
    const bool pending_debt_only =
        pending_focus_count > 0 && black_sticky == 0 && !missing_visible_mesh;
    if (idle_cancel_cooldown <= 0 || async_saturated_idle || pending_debt_only)
    {
      // Never CancelOutside during lit-but-dirty remesh catch-up: Active drop +
      // re-Dirty pinned async≈42 and Dirty≈535 while standing (manual 202805).
      if (!idle_remesh_debt && !idle_focus_dirty_debt)
      {
        mesh_service.CancelInFlightOutsideHorizontalRadius(
            focus_ground_horiz, focus_radius, /*keep_horiz_lease=*/1);
      }
      // Never CancelAsyncInFlightKeepDirty during lit-but-dirty catch-up —
      // that reset async every ~30f and froze focus_dirty≈420 / nr≈52.
      // Underfeet lease: keep Active band while canceling hinterland thrash.
      if (async_saturated_idle && pending_async_early >= 40 &&
          !idle_remesh_debt && !idle_focus_dirty_debt &&
          pending_focus_count > 0)
      {
        if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Cancel);
        mesh_service.CancelAsyncInFlightKeepDirty(focus_ground_horiz,
                                                  /*keep_horiz_lease=*/1);
        if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Direct);
      }
      {
        auto &exec = world.GetColumnFlowExecutor();
        exec.RequestPromoteRelight(
            glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z), 40);
      }
      // Holes (V2a normal): still promote often — 120-frame gap left FIFO cold
      // while pending sat with relight_drain≈0.
      idle_cancel_cooldown =
          pending_debt_only
              ? 4
              : (idle_remesh_debt ? 20
                                  : (pending_focus_count > 0
                                         ? 6
                                         : (async_saturated_idle ? 30 : 60)));
    }
    else
    {
      --idle_cancel_cooldown;
    }
    // V2b: single bounded idle drain — no SyncIdle flood, no Admit×8, no
    // Refresh. High pending: drain every frame so FIFO stays hot after V2a
    // no-mesh enqueue; do not Admit more columns while light debt is heavy.
    int &idle_visual_drain_cd = RuntimeState_.IdleVisualDrainCd;
    int &idle_pending_plateau_frames = RuntimeState_.IdlePendingPlateauFrames;
    int &idle_pending_plateau_last = RuntimeState_.IdlePendingPlateauLast;
    if (pending_focus_count > 0 &&
        pending_focus_count == idle_pending_plateau_last)
    {
      ++idle_pending_plateau_frames;
    }
    else
    {
      idle_pending_plateau_frames = 0;
      idle_pending_plateau_last = pending_focus_count;
    }
    const auto visual_drain = EvaluateIdleVisualDrain(IdleVisualDrainInput{
        last_frame_ms, idle_visual_drain_cd, pending_focus_count,
        missing_visible_mesh, idle_pending_plateau_frames});
    if (visual_drain.run_drain)
    {
      request_drain_idle(visual_drain.budget, visual_drain.allow_sync);
      if (visual_drain.allow_sync)
      {
        idle_pending_plateau_frames = 0;
      }
      if (pending_focus_count <= 8)
      {
        // E2 ownership: enqueue then drain (dispatch all kinds). Enqueue-only
        // starved Admit until recover_watchdog and left holes/pending high.
        // Scheduler dedupes same column+kind, so one FirstMesh carries admit_n.
        const int admit_n = std::min(2, visual_drain.budget);
        auto &exec = world.GetColumnFlowExecutor();
        Direct::Submit(Direct::Single, exec, world, glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z),
                     ColumnWorkKind::FirstMesh, 40 + admit_n);
        note_column_flow_drain(4, admit_n);
      }
      // F2: after stop, clear committed pending more aggressively.
      const int clear_n = world.GetTimeSinceMotionSec() > 0.0 &&
                                  world.GetTimeSinceMotionSec() <= 8.0
                              ? 24
                              : 12;
      world.ClearPendingLightAfterMeshCommitted(clear_n);
      idle_visual_drain_cd = visual_drain.idle_visual_drain_cd_next;
    }
    else if (idle_visual_drain_cd > 0)
    {
      --idle_visual_drain_cd;
    }
    // Sticky remesh outside the wall≤28 visual-drain gate: stop-tail wall is
    // often 40–55ms (F2 sticky grew while SyncIdle never ran). ColumnFlow only.
    int &sticky_remesh_drain_cd = RuntimeState_.StickyRemeshDrainCd;
    if (sticky_remesh_drain_cd > 0)
    {
      --sticky_remesh_drain_cd;
    }
    const auto sticky_drain = EvaluateStickyRemeshDrain(
        StickyRemeshDrainInput{black_sticky, last_frame_ms, moving,
                               /*frames_since_last_drain=*/
                               sticky_remesh_drain_cd > 0 ? 0 : 999});
    if (sticky_drain.run_drain)
    {
      // ColPipe P1: no RemeshSeam focus proxy — DrainRemeshSeamBudget/SyncIdle
      // drains the sticky set; FirstMesh only if feet column has no mesh owner.
      note_column_flow_drain(std::max(1, sticky_drain.budget), 1);
      sticky_remesh_drain_cd = moving ? 0 : 30;
      if (!moving)
      {
        idle_seam_budget_this_frame =
            std::max(idle_seam_budget_this_frame, sticky_drain.budget);
      }
    }
    // I6: after sticky drain, drop lit remesh sticky that no longer has
    // stale-dark (Dirty-only leftover was pinning autofly sticky 2–6).
    if (pending_focus_count == 0 && !missing_visible_mesh && black_sticky > 0)
    {
      world.ClearPendingLightAfterMeshCommitted(std::max(8, black_sticky + 4));
    }
  }
  else
  {
    idle_cancel_cooldown = 0;
  }
  // Cruise: keep sticky tracking to underfeet only so telemetry/effective_holes
  // are not flooded by far MarkRelit remesh debt.
  if (moving)
  {
    world.PruneStickyRemeshOutside(focus_ground_horiz, /*radius=*/1);
  }
  else if (idle_remesh_debt || black_sticky > 4)
  {
    // Idle catch-up: sticky full-focus flood (manual 210341: 7→13) blocked
    // ClearPending and inflated not_ready — keep underfeet only.
    world.PruneStickyRemeshOutside(focus_ground_horiz, /*radius=*/1);
  }
  // I6: long calm stand — drop leftover sticky (void-edge stale can pin
  // count=1). P1 idle-clean: prune leftover sticky quickly once miss/pending
  // clear. Era14: also drop pin sticky when stale-near already 0 (gate
  // black_sticky=1 with stop_dark_face_stale_near_end=0 — remesh ticket
  // drained, set leftover).
  if (!moving && !missing_visible_mesh && black_sticky > 0)
  {
    const int stale_near = world.GetPhysicsTelemetry().DarkFaceStaleNearN;
    const double since_motion = world.GetTimeSinceMotionSec();
    if ((pending_focus_count == 0 && since_motion > 1.5) ||
        (stale_near == 0 && since_motion > 1.0 && black_sticky <= 2))
    {
      world.PruneStickyRemeshOutside(focus_ground_horiz, /*radius=*/0);
      world.ClearPendingLightAfterMeshCommitted(32);
    }
  }
  prep_sticky_ms = MeshPrepElapsedMs(prep_t);
  prep_t = std::chrono::high_resolution_clock::now();
  // visual_holes = missing mesh only; near_focus_holes kept for legacy paths
  // that still want light-debt urgency for relight (not starve).
  const bool visual_holes = missing_visible_mesh;
  // FP2: under cruise holes, preserve near-focus mesh throughput vs flat cap-6.
  if (moving && visual_holes)
  {
    LastBudget.MaxMeshSchedule = std::max(LastBudget.MaxMeshSchedule, 4);
    LastBudget.MaxMeshDrain = std::max(LastBudget.MaxMeshDrain, 4);
  }
  // Same cruise skip as not_ready_early — idle catch-up still counts fully.
  // I5: reuse not_ready_early — second CountUnfinishedVisualNear was duplicate.
  const int focus_not_render_ready = not_ready_early;
  const bool unfinished_visual = visual_holes || focus_not_render_ready > 0;
  const bool near_focus_holes = visual_holes || pending_near_light;
  const bool missing_underfeet =
      have_nearest_missing &&
      std::max(ChunkRepairAxisDistance(nearest_missing_hole.x, focus_ground_horiz.x),
               ChunkRepairAxisDistance(nearest_missing_hole.z, focus_ground_horiz.z)) <= 1;
  const int64_t nearest_miss_h = have_nearest_missing
          ? std::max(ChunkRepairAxisDistance(nearest_missing_hole.x, focus_ground_horiz.x),
                     ChunkRepairAxisDistance(nearest_missing_hole.z, focus_ground_horiz.z))
          : 99;
  const bool near_miss_urgent = missing_underfeet || nearest_miss_h <= 2;
  const bool underfeet_has_mesh =
      world.GetPhysicsTelemetry().UnderfeetHasMesh != 0;
  const bool cruise_clear_candidate =
      moving && underfeet_has_mesh && !near_miss_urgent && !visual_holes;
  // Phase5 S3b: may skip SoftDefer disk / thrash / recover / hole-force when
  // prep overrun — never under visual_holes / underfeet / enter / unfinished /
  // MissHoriz≤2 while a miss is active (deadline over-skip stuck unfinished).
  const int telem_unfinished_for_skip =
      world.GetPhysicsTelemetry().UnfinishedVisual;
  const int telem_miss_h_for_skip = world.GetPhysicsTelemetry().MissHoriz;
  const bool near_miss_skip_protect =
      (have_nearest_missing && nearest_miss_h <= 2) ||
      (missing_visible_mesh && telem_miss_h_for_skip >= 0 &&
       telem_miss_h_for_skip <= 2);
  // Phase5.1 T2: UV≤1 / nr≤1 may still skip (was forever-block at UV>0).
  // Phase5.1: visual_holes no longer forever-blocks SoftDefer/thrash skip —
  // hole_force later still protects FOV unfinished.
  const int unfinished_skip_limit =
      URuntimeTuning::Get().ScheduleShedUv1 ? 1 : 0;
  const bool prep_deadline_skip_ok =
      !missing_underfeet && !enter_warmup_active &&
      telem_unfinished_for_skip <= unfinished_skip_limit &&
      focus_not_render_ready <= unfinished_skip_limit &&
      !near_miss_skip_protect;
  auto note_prep_deadline_skip = [&]()
  {
    if (prep_deadline_overrun() && prep_deadline_skip_ok)
    {
      prep_deadline_hit = 1;
      return true;
    }
    return false;
  };
  if (cruise_clear_candidate)
  {
    ++CruiseClearPeriods;
  }
  else
  {
    CruiseClearPeriods = 0;
  }
  constexpr int kCruiseFastPathClearPeriods = 4;
  const bool cruise_fast_path =
      cruise_clear_candidate &&
      CruiseClearPeriods >= kCruiseFastPathClearPeriods;
  // B3: do not re-scan HasMissing(r=1) — nearest witness already covers
  // underfeet.
  const bool pending_underfeet =
      world.HasPendingLightBeforeMeshNear(focus_ground_horiz, /*radius=*/1);
  prep_unfinished_ms += MeshPrepElapsedMs(prep_t);
  prep_t = std::chrono::high_resolution_clock::now();

  int preferred_cy = focus_ground.y;
  bool prefer_lower_cy = false;
  const int sea_cy = FloorDiv(procedural.SeaLevel, CHUNK_SIZE);
  if (const auto camera = world.GetCurrentCameraView())
  {
    const glm::vec3 eye = camera->GetPosition();
    if (const auto camera_cy = RepairChunkAxisFromPosition(eye.y))
      preferred_cy = *camera_cy; // Otherwise retain the integer block focus.
    const FluidColumnSurface column = world.FindFluidColumnSurface(eye);
    if (ContainsFluidAtHeight(column, eye.y))
    {
      preferred_cy = FloorDiv(column.surfaceBlockY, CHUNK_SIZE);
      prefer_lower_cy = true;
    }
    else if (procedural.FillWater && ChunkRepairAxisDistance(preferred_cy, sea_cy) <= 3)
    {
      // Near sea only — do not force sea_cy when flying with holes
      // (that starved player-altitude approach meshes).
      preferred_cy = sea_cy;
    }
    else if (!procedural.FillWater)
    {
      // Era33 P1: SoftDefer/empty scan prefers ground band over canopy cy.
      prefer_lower_cy = true;
      preferred_cy = std::min(preferred_cy, focus_ground.y);
    }
  }

  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.softdefer_ownership_scan");
  // SoftDefer empty / Hide⇒Ticket: FirstMesh-until-Drawable ownership + age
  // SLA. Era38 A1: collect → NearFovWorkScore sort → near reserve → rim-only
  // offset.
  bool underfeet_undrawn = false;
  auto &phys_telem = world.GetPhysicsTelemetryMutable();
  const int prev_softdefer_empty = phys_telem.SoftDeferEmptyPlaceholderN;
  phys_telem.SoftDeferEmptyPlaceholderN = 0;
  phys_telem.SoftDeferEmptyStuckN = 0;
  phys_telem.SoftDeferEmptyStuckDefer = 0;
  phys_telem.SoftDeferEmptyStuckHoriz = 0;
  phys_telem.SoftDeferEmptyStuckCx = 0;
  phys_telem.SoftDeferEmptyStuckCy = 0;
  phys_telem.SoftDeferEmptyStuckCz = 0;
  phys_telem.SoftDeferEmptyAgeMaxFrames = 0;
  phys_telem.SoftDeferEmptyOwnedN = 0;
  phys_telem.SoftDeferOwnedNoGpuN = 0;
  {
    if (UndrawnForceCd > 0)
    {
      --UndrawnForceCd;
    }
    if (StuckSmokeCd > 0)
    {
      --StuckSmokeCd;
    }
    const int max_cy = FloorDiv(procedural.MaxHeight, CHUNK_SIZE);
    // Rim-only miss: scan ground band, not cy=0..top (152933: scan spikes
    // 41ms).
    int cy0 = (missing_visible_mesh && near_miss_urgent)
                  ? FloorDiv(procedural.MinHeight, CHUNK_SIZE)
                  : std::max(FloorDiv(procedural.MinHeight, CHUNK_SIZE),
                             preferred_cy - 1);
    const int cy1_base = std::min(max_cy, preferred_cy + 2);
    int cy1 = cy1_base;
    if (procedural.FillWater &&
        (enter_warmup_active || !moving || missing_underfeet))
    {
      const int sea = procedural.SeaLevel;
      const int sea_cy0 = FloorDiv(
          RepairBlockBandLower(sea, CHUNK_SIZE, procedural.MinHeight), CHUNK_SIZE);
      const int sea_cy1 = FloorDiv(
          RepairBlockBandUpper(sea, CHUNK_SIZE, procedural.MaxHeight), CHUNK_SIZE);
      cy0 = std::min(cy0, sea_cy0);
      cy1 = std::max(cy1, std::min(max_cy, sea_cy1));
    }
    const int kEmptyOwnershipCap = EnterWarmupSoftDeferOwnershipCap(
        CruiseCatchUpOwnershipCap(SoftDeferOwnershipCap(prev_softdefer_empty),
                                  prev_softdefer_empty, moving),
        prev_softdefer_empty, enter_warmup_active);
    glm::vec2 view_fwd = world.GetLastMovementDirXz();
    if (!moving || glm::length(view_fwd) < 0.01f)
    {
      if (const auto camera = world.GetCurrentCameraView())
      {
        const glm::vec3 front = camera->GetFront();
        view_fwd = glm::vec2(front.x, front.z);
      }
    }
    const float view_flen = glm::length(view_fwd);
    auto view_dot_at = [&](int dx, int dz) -> float
    {
      if (view_flen < 0.01f)
      {
        return 0.0f;
      }
      const float clen = std::sqrt(static_cast<float>(dx * dx + dz * dz));
      if (clen < 0.01f)
      {
        return 1.0f;
      }
      return (static_cast<float>(dx) / clen) * (view_fwd.x / view_flen) +
             (static_cast<float>(dz) / clen) * (view_fwd.y / view_flen);
    };
    struct SoftDeferEmptyCand
    {
      glm::ivec3 coord{};
      int horiz{0};
      float view_dot{0.0f};
      bool empty_placeholder{false};
    };
    // Era39: always recount SoftDefer empty (full focus disk); ownership when
    // Cd ready.
    std::vector<SoftDeferEmptyCand> cands;
    cands.reserve(64);
    std::unordered_set<glm::ivec3, IVec3Hash> seen_empty;
    auto &exec = world.GetColumnFlowExecutor();
    const int heal_r = std::max(1, focus_radius);
    const int diam = repair_focus->diameter;
    const int cells = repair_focus->cells;
    int empty_near_n = 0;
    int &SoftDeferRimScanCd = RuntimeState_.SoftDeferRimScanCd;
    // ColdWall S1: skip disk scan when Owned is empty OR every Owned already
    // has FirstMesh ticket / Dirty / PendingGpu / Inflight (no new empties).
    bool owned_all_ticketed = SoftDeferEmptyOwned.empty();
    if (!owned_all_ticketed)
    {
      owned_all_ticketed = true;
      for (const glm::ivec3 &o : SoftDeferEmptyOwned)
      {
        const glm::ivec2 col(o.x, o.z);
        if (exec.Scheduler().Contains(col, ColumnWorkKind::FirstMesh) ||
            mesh_service.IsChunkMeshDirty(o) ||
            mesh_service.IsPendingGpuApply(o) ||
            mesh_service.HasInflightMeshBuild(o))
        {
          continue;
        }
        owned_all_ticketed = false;
        break;
      }
    }
    const bool skip_softdefer_disk_scan =
        !near_miss_urgent && prev_softdefer_empty == 0 && owned_all_ticketed &&
        (SoftDeferRimScanCd > 0 || (cruise_fast_path && !visual_holes));
    // Ownership HitchBudget: SoftDefer disk scan under FrameDeadline leftover
    // (SoT 161139 early wall/gui hitch — do not burn frame on full-disk probe).
    const bool softdefer_deadline_skip =
        !near_miss_urgent && UFrameDeadline::ShouldDeferSecondaryScan(2.0);
    if (skip_softdefer_disk_scan)
    {
      --SoftDeferRimScanCd;
    }
    else if (!near_miss_urgent && prev_softdefer_empty == 0 &&
             owned_all_ticketed)
    {
      SoftDeferRimScanCd = pending_focus_count > 40 ? 12 : 6;
    }
    else
    {
      SoftDeferRimScanCd = 0;
    }
    prep_softdefer_pre_ms = MeshPrepElapsedMs(prep_t);
    const auto softdefer_scan_t0 = std::chrono::high_resolution_clock::now();
    if (!skip_softdefer_disk_scan && !softdefer_deadline_skip &&
        !note_prep_deadline_skip())
    {
      for (int idx = 0; idx < cells; ++idx)
      {
        const int dx = (idx % diam) - heal_r;
        const int dz = (idx / diam) - heal_r;
        const int horiz = std::max(std::abs(dx), std::abs(dz));
        const int col_cy1 =
            SoftDeferCyWindowNearTop(max_cy, preferred_cy, horiz);
        const int eff_cy1 = std::max(cy1, col_cy1);
        for (int cy = cy0; cy <= eff_cy1; ++cy)
        {
          const glm::ivec3 coord(focus_ground_horiz.x + dx, cy,
                                 focus_ground_horiz.z + dz);
          const bool has_drawable = mesh_service.HasDrawableGreedyMesh(coord);
          const bool has_greedy = mesh_service.HasGreedyMesh(coord);
          const bool is_dirty = mesh_service.IsChunkMeshDirty(coord);
          const bool pending_gpu = mesh_service.IsPendingGpuApply(coord);
          const bool inflight = mesh_service.HasInflightMeshBuild(coord);
          const bool soft_held = mesh_service.IsSoftDeferHeld(coord);
          if (has_drawable || pending_gpu || inflight || is_dirty)
          {
            continue;
          }
          if (!has_greedy && !soft_held)
          {
            continue;
          }
          // ColdWall S1: FirstMesh ticket already owns — skip voxel probe.
          const glm::ivec2 col_xz(coord.x, coord.z);
          if (soft_held &&
              exec.Scheduler().Contains(col_xz, ColumnWorkKind::FirstMesh))
          {
            continue;
          }
          const UChunk *chunk =
              world.GetBlockWorld().GetChunkManager().GetChunk(coord);
          if (!chunk)
          {
            continue;
          }
          bool any_solid = false;
          // ColdWall S1: stride 8 beyond LitDrawable rim (horiz>4).
          const int probe_stride = (horiz <= 2) ? 2 : ((horiz <= 4) ? 4 : 8);
          for (int z = 0; z < CHUNK_SIZE && !any_solid; z += probe_stride)
          {
            for (int x = 0; x < CHUNK_SIZE && !any_solid; x += probe_stride)
            {
              for (int y = 0; y < CHUNK_SIZE && !any_solid; y += probe_stride)
              {
                if (chunk->GetBlockLocal(glm::ivec3(x, y, z)) != BLOCK_AIR)
                {
                  any_solid = true;
                }
              }
            }
          }
          if (!any_solid)
          {
            continue;
          }
          const bool empty_placeholder =
              IsSoftDeferEmptyPlaceholder(has_greedy, has_drawable, is_dirty,
                                          pending_gpu, inflight, any_solid);
          const bool hide_held =
              !has_greedy && soft_held && any_solid && !has_drawable;
          if (!empty_placeholder && !hide_held)
          {
            continue;
          }
          if (empty_placeholder)
          {
            ++phys_telem.SoftDeferEmptyPlaceholderN;
          }
          if (!SoftDeferEmptyNeedsFirstMeshOwnership(
                  empty_placeholder || hide_held, /*miss_or_in_focus=*/true))
          {
            continue;
          }
          seen_empty.insert(coord);
          {
            const auto age_it = SoftDeferEmptyAgeFrames.find(coord);
            if (age_it == SoftDeferEmptyAgeFrames.end())
            {
              SoftDeferEmptyAgeFrames.emplace(coord, 0);
            }
            else
            {
              ++age_it->second;
            }
          }
          const int age_frames = SoftDeferEmptyAgeFrames[coord];
          if (age_frames > phys_telem.SoftDeferEmptyAgeMaxFrames)
          {
            phys_telem.SoftDeferEmptyAgeMaxFrames = age_frames;
          }
          if (horiz > 1)
          {
            ++phys_telem.SoftDeferEmptyStuckN;
            if (phys_telem.SoftDeferEmptyStuckN == 1)
            {
              phys_telem.SoftDeferEmptyStuckCx = coord.x;
              phys_telem.SoftDeferEmptyStuckCy = coord.y;
              phys_telem.SoftDeferEmptyStuckCz = coord.z;
              phys_telem.SoftDeferEmptyStuckHoriz = horiz;
              phys_telem.SoftDeferEmptyStuckDefer = 1;
            }
            if (StuckSmokeCd <= 0)
            {
#if defined(CUBATARIUM_SOFTDEFER_SMOKE)
              std::cerr << "[SoftDeferEmptySmoke] HasGreedy=!Drawable "
                        << "Dirty=0 SoftDefer~1 horiz=" << horiz << " at ("
                        << coord.x << "," << coord.y << "," << coord.z << ")\n";
#endif
              StuckSmokeCd = 120;
            }
          }
          if (horiz <= 2)
          {
            ++empty_near_n;
          }
          SoftDeferEmptyCand cand{};
          cand.coord = coord;
          cand.horiz = horiz;
          cand.view_dot = view_dot_at(dx, dz);
          cand.empty_placeholder = empty_placeholder;
          cands.push_back(cand);
        }
      }
    }
    phys_telem.SoftdeferEmptyScanMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - softdefer_scan_t0)
            .count();
    phys_telem.SoftDeferEmptyNearN = empty_near_n;

    // Era39 P2: remesh drawable face-neighbors when SoftDefer-hidden
    // enters/leaves. Lit drawable seam → RemeshQ (MarkDirty), not FirstMeshQ.
    const auto softdefer_own_t0 = std::chrono::high_resolution_clock::now();
    {
      int seamed = 0;
      auto remesh_drawable_faces =
          [&](glm::ivec3 hidden, bool now_hidden, bool prev_hidden)
      {
        static const glm::ivec3 kFace[4] = {
            {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const glm::ivec3 &d : kFace)
        {
          if (seamed >= 4)
          {
            break;
          }
          const auto checked_hidden_neighbor = OffsetChunkForRepair(hidden, d);
          if (!checked_hidden_neighbor)
            continue;
          const glm::ivec3 nb = *checked_hidden_neighbor;
          const bool has_draw = mesh_service.HasDrawableGreedyMesh(nb);
          if (!ShouldRemeshDrawableForHiddenNeighborSeam(has_draw, now_hidden,
                                                         prev_hidden))
          {
            continue;
          }
          if (!mesh_service.TryConsumeDirtyAdmit())
          {
            continue;
          }
          mesh_service.GetCache().InvalidateMeshCapture(nb);
          mesh_service.MarkDirty(
              nb, MeshRevisionBumpReason::SoftDeferVisibilitySeam);
          ++seamed;
        }
      };
      for (const glm::ivec3 &coord : seen_empty)
      {
        const bool prev = SoftDeferEmptyPrevSeen.count(coord) > 0;
        remesh_drawable_faces(coord, /*now_hidden=*/true, prev);
      }
      for (const glm::ivec3 &coord : SoftDeferEmptyPrevSeen)
      {
        if (seen_empty.count(coord) != 0)
        {
          continue;
        }
        remesh_drawable_faces(coord, /*now_hidden=*/false,
                              /*prev_hidden=*/true);
      }
      SoftDeferEmptyPrevSeen = seen_empty;
    }

    // W2b: approach-heal sticky BoundaryOverlay when face-neighbor already
    // drawable (safety net after prevent-emit; no SoftDefer-for-holes).
    // SoT 111310: AirNearFluid/Underwater also heal FullyDark/void in
    // surface_band.
    {
      const ProceduralSettings &settings = world.GetProceduralSettings();
      const int sea_cy = settings.SeaLevel / CHUNK_SIZE;
      const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
      const SeaSeamEyeContext seam_eye = ClassifySeaSeamEyeContext(
          static_cast<float>(focus_block.y),
          static_cast<float>(settings.SeaLevel),
          world.HasNearbyFluidSurface(focus_block, 24));
      int healed = 0;
      // Cap 8 under sea-surface dark debt so stop-tail FullyDark clears faster
      // (SoT 111310: 4/frame left stall=2 progress=0 for many periods).
      const int heal_cap = (seam_eye == SeaSeamEyeContext::AirNearFluid ||
                            seam_eye == SeaSeamEyeContext::Underwater)
                               ? 8
                               : 4;
      static const glm::ivec3 kFaceHeal[4] = {
          {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
      const glm::ivec3 focus_g = focus_ground_horiz;
      const int scan_r = std::min(focus_radius, 4);
      UChunkRenderDemandStore &overlay_demand = world.GetRenderDemandStore();
      UChunkManager &chunk_manager = world.GetBlockWorld().GetChunkManager();
      for (int dz = -scan_r; dz <= scan_r && healed < heal_cap; ++dz)
      {
        for (int dx = -scan_r; dx <= scan_r && healed < heal_cap; ++dx)
        {
          for (int cy = sea_cy - 4; cy <= sea_cy + 2 && healed < heal_cap; ++cy)
          {
            const glm::ivec3 peer(focus_g.x + dx, cy, focus_g.z + dz);
            // Dark heal always gated to surface_band (|cy-sea|<=2), even when
            // eye is Underwater (subsea_band must not flood via this path).
            const bool in_surface_band = ShouldRemeshSeaSeamOnFirstDrawable(
                peer.y, sea_cy, SeaSeamEyeContext::AirNearFluid);
            if (!in_surface_band &&
                !ShouldRemeshSeaSeamOnFirstDrawable(peer.y, sea_cy, seam_eye))
            {
              continue;
            }
            if (!mesh_service.HasDrawableGreedyMesh(peer))
            {
              continue;
            }
            bool face_toward_with_drawable_nb = false;
            int overlay_repair_face = -1;
            uint64_t overlay_repair_peer_incarnation = 0;
            uint64_t overlay_repair_peer_coverage_gen = 0;
            uint64_t overlay_repair_target_light_rev = 0;
            for (const glm::ivec3 &d : kFaceHeal)
            {
              // d points from this target to its neighbor, so inspect the
              // target's face in d rather than the neighbor's opposite face.
              const int face = ChunkMeshFaceIndexForDelta(d);
              if (!mesh_service.HasActiveBoundaryOverlayFace(peer, face))
              {
                continue;
              }
              const auto checked_overlay_neighbor = OffsetChunkForRepair(peer, d);
              if (!checked_overlay_neighbor)
                continue;
              if (mesh_service.HasDrawableGreedyMesh(*checked_overlay_neighbor))
              {
                face_toward_with_drawable_nb = true;
                const UChunk *target_chunk = chunk_manager.GetChunk(peer);
                const UChunk *face_peer = chunk_manager.GetChunk(*checked_overlay_neighbor);
                if (!target_chunk || !face_peer)
                {
                  continue;
                }
                const ChunkRenderDemandRecord *face_peer_demand =
                    overlay_demand.Find(*checked_overlay_neighbor);
                const uint64_t peer_coverage_gen =
                    face_peer_demand ? face_peer_demand->published_coverage_gen
                                     : 0;
                if (overlay_demand.CanBeginBoundaryOverlayRepair(
                        peer, face, face_peer->GetIncarnation(),
                        peer_coverage_gen,
                        target_chunk->GetLightFieldRevision()))
                {
                  overlay_repair_face = face;
                  overlay_repair_peer_incarnation = face_peer->GetIncarnation();
                  overlay_repair_peer_coverage_gen = peer_coverage_gen;
                  overlay_repair_target_light_rev =
                      target_chunk->GetLightFieldRevision();
                }
              }
            }
            const bool peer_dark =
                mesh_service.GetCache().ChunkHasFullyDarkFace(peer) ||
                mesh_service.ChunkHasStaleDarkFaces(peer,
                                                    world.GetBlockWorld());
            bool needs = false;
            if (in_surface_band &&
                (seam_eye == SeaSeamEyeContext::AirNearFluid ||
                 seam_eye == SeaSeamEyeContext::Underwater))
            {
              needs = ShouldRemeshSeaSurfaceDarkPeer(
                  seam_eye, /*peer_drawable=*/true,
                  /*peer_in_surface_band=*/true, face_toward_with_drawable_nb,
                  peer_dark);
            }
            else
            {
              needs =
                  mesh_service.HasActiveBoundaryOverlay(peer) &&
                  face_toward_with_drawable_nb &&
                  ShouldRemeshSeaSeamOnFirstDrawable(peer.y, sea_cy, seam_eye);
            }
            if (!needs)
            {
              continue;
            }
            if (face_toward_with_drawable_nb && overlay_repair_face < 0)
            {
              // This overlay has already received a repair attempt for every
              // unchanged drawable peer; wait for peer or target-light state
              // to advance instead of dirtying the terrain column each tick.
              continue;
            }
            const auto peer_block_origin = RepairChunkBlockOrigin(peer);
            if (!peer_block_origin)
              continue; // Preserve overlay debt before admission/coalescing.
            if (!TryCoalesceSeaSeamRemesh(peer))
            {
              continue;
            }
            // FullyDark with pending GPU/RAA: PreferKick (no PL re-Note — SoT
            // 111310 v3 PL flood without fifo regressed stop-tail).
            if (peer_dark && (mesh_service.IsPendingGpuApply(peer) ||
                              mesh_service.IsRemeshAfterApplyPending(peer)))
            {
              mesh_service.PreferKickPendingGpuQueued(peer);
              ++healed;
              continue;
            }
            if (!mesh_service.TryConsumeDirtyAdmit())
            {
              continue;
            }
            if (overlay_repair_face >= 0 &&
                !overlay_demand.TryBeginBoundaryOverlayRepair(
                    peer, overlay_repair_face, overlay_repair_peer_incarnation,
                    overlay_repair_peer_coverage_gen,
                    overlay_repair_target_light_rev))
            {
              continue;
            }
            const int ymin = peer_block_origin->y;
            const int ymax = ymin + CHUNK_SIZE - 1;
            mesh_service.MarkTerrainChunkMeshDirtySeamed(
                glm::ivec3(peer.x, 0, peer.z), ymin, ymax, false,
                MeshRevisionBumpReason::SurfaceDarkRepairSeam);
            ++healed;
          }
        }
      }
    }

    if (SoftDeferEmptyShouldApplyOwnership(UndrawnForceCd <= 0))
    {
      std::stable_sort(
          cands.begin(), cands.end(),
          [](const SoftDeferEmptyCand &a, const SoftDeferEmptyCand &b)
          {
            const float sa = NearFovWorkScore(a.horiz, a.view_dot);
            const float sb = NearFovWorkScore(b.horiz, b.view_dot);
            if (sa != sb)
            {
              return sa < sb;
            }
            if (a.view_dot != b.view_dot)
            {
              return a.view_dot > b.view_dot;
            }
            return a.horiz < b.horiz;
          });

      const int near_reserve =
          SoftDeferEmptyNearReserveSlots(kEmptyOwnershipCap);
      std::vector<SoftDeferEmptyCand> near_cands;
      std::vector<SoftDeferEmptyCand> rim_cands;
      near_cands.reserve(cands.size());
      rim_cands.reserve(cands.size());
      for (const SoftDeferEmptyCand &c : cands)
      {
        if (c.horiz <= 2)
        {
          near_cands.push_back(c);
        }
        else
        {
          rim_cands.push_back(c);
        }
      }
      // Era38: rim-only rotation so near ring is never offset-starved.
      if (!rim_cands.empty())
      {
        const int rim_n = static_cast<int>(rim_cands.size());
        const int rot = SoftDeferEmptyScanOffset % rim_n;
        if (rot > 0)
        {
          std::rotate(rim_cands.begin(), rim_cands.begin() + rot,
                      rim_cands.end());
        }
      }

      int marked_n = 0;
      int empty_fm_enqueue_n = 0;
      bool age_drain_done = false;
      auto apply_ownership = [&](const SoftDeferEmptyCand &cand, bool allow_own)
      {
        const glm::ivec3 coord = cand.coord;
        const int horiz = cand.horiz;
        const glm::ivec2 col(coord.x, coord.z);
        const bool has_fm =
            exec.Scheduler().Contains(col, ColumnWorkKind::FirstMesh);
        const bool inflight_or_pending =
            mesh_service.HasInflightMeshBuild(coord) ||
            mesh_service.IsPendingGpuApply(coord) ||
            mesh_service.IsPendingGpuQueued(coord) ||
            mesh_service.IsPendingGpuKickedOrDispatched(coord);
        const bool already_dirty = mesh_service.IsChunkMeshDirty(coord);
        const bool sticky_owned = SoftDeferEmptyOwned.count(coord) > 0;
        // A current published mesh waiting only for peer-face coverage is not
        // an empty placeholder that FirstMesh can repair. Peer changes are
        // observed by RepairFaceDebt; do not repeatedly create generic owners
        // for an unchanged target revision.
        const bool stable_face_debt =
            allow_own && world.HasStablePublishedFaceDebt(coord);
        // CheapRemesh C4: FirstMesh enqueue XOR MarkDirty — not both same
        // frame.
        const bool will_enqueue_fm = allow_own && !stable_face_debt &&
                                     !has_fm &&
                                     empty_fm_enqueue_n < kEmptyOwnershipCap;
        // Do not re-MarkDirtyPriority every scan on sticky Owned / already
        // Dirty.
        if (allow_own && !stable_face_debt && !sticky_owned && !already_dirty &&
            !will_enqueue_fm &&
            !BlockParallelMarkDirtyForColumnFlow(
                world.GetColumnFlowExecutor().GetColumnJobStage(col),
                will_enqueue_fm || has_fm) &&
            SoftDeferEmptyShouldMarkDirty(true, has_fm, inflight_or_pending))
        {
          mesh_service.MarkDirtyPriority(
              coord, MeshRevisionBumpReason::PriorityChunkEmergeRepair);
        }
        if (will_enqueue_fm)
        {
          ++empty_fm_enqueue_n;
          ColumnWorkItem item{};
          item.column = col;
          item.kind = ColumnWorkKind::FirstMesh;
          item.priority = ColumnFlowFirstMeshPriority(105, horiz, heal_r);
          item.scan_full_focus = missing_visible_mesh;
          item.cy = coord.y;
          Direct::Submit(Direct::Ownership, exec, world, item);
        }
        if (allow_own && !stable_face_debt)
        {
          SoftDeferEmptyOwned.insert(coord);
          bool fully_dark_or_void =
              mesh_service.HasDrawableGreedyMesh(coord) &&
              mesh_service.GetCache().ChunkHasFullyDarkFace(coord);
          if (!fully_dark_or_void && cand.empty_placeholder)
          {
            const auto &settings = world.GetProceduralSettings();
            const int min_cy_v = FloorDiv(settings.MinHeight, CHUNK_SIZE);
            const int max_cy_v = FloorDiv(settings.MaxHeight, CHUNK_SIZE);
            for (int cy_v = min_cy_v; cy_v <= max_cy_v; ++cy_v)
            {
              const glm::ivec3 c(col.x, cy_v, col.y);
              if (mesh_service.HasDrawableGreedyMesh(c) &&
                  mesh_service.GetCache().ChunkHasFullyDarkFace(c))
              {
                fully_dark_or_void = true;
                break;
              }
            }
            if (!fully_dark_or_void && world.IsPendingLightBeforeMesh(col))
            {
              fully_dark_or_void = true;
            }
          }
          if (SoftDeferEmptyNeedsParallelVoidRelight(cand.empty_placeholder,
                                                     fully_dark_or_void))
          {
            // Phase 5.7R6: SoftDefer empty → FM ownership only; Relight via
            // ColumnFlow carve (Cut 1). Skip parallel Relight/void Note when
            // owned_no_gpu/stuck or underfeet / rim BP.
            const int fifo_n = phys_telem.RelightFifoN;
            const bool gpu_here =
                mesh_service.IsPendingGpuApply(coord) ||
                mesh_service.IsPendingGpuQueued(coord) ||
                mesh_service.IsPendingGpuKickedOrDispatched(coord);
            const bool owned_no_gpu_or_stuck =
                !gpu_here || SoftDeferEmptyAgeFrames[coord] >= 15;
            if (ShouldSoftDeferEmptyAllowParallelRelight(
                    horiz, fifo_n, owned_no_gpu_or_stuck) &&
                !exec.Scheduler().Contains(col,
                                           ColumnWorkKind::RelightThenMesh))
            {
              ColumnWorkItem relight{};
              relight.column = col;
              relight.kind = ColumnWorkKind::RelightThenMesh;
              relight.priority = ColumnFlowRelightPriorityUnderMiss(
                  95, horiz, heal_r, missing_visible_mesh);
              relight.scan_full_focus = missing_visible_mesh;
              relight.cy = coord.y;
              Direct::Submit(Direct::Ownership, exec, world, relight);
            }
            if (phys_telem.DarkFaceVoidNearN > 200 &&
                ShouldSoftDeferEmptyAllowParallelRelight(horiz, fifo_n,
                                                         owned_no_gpu_or_stuck))
            {
              Direct::Note(Direct::VoidNote);
              world.EnqueueVoidDarkColumnRelightNote(col);
            }
          }
        }
        if (exec.Scheduler().Contains(col, ColumnWorkKind::FirstMesh))
        {
          ++phys_telem.SoftDeferEmptyOwnedN;
        }
        const int age_frames = SoftDeferEmptyAgeFrames[coord];
        if (ShouldEscalateSoftDeferEmptyAge(age_frames))
        {
          const bool gpu_queued =
              mesh_service.IsPendingGpuQueued(coord) ||
              mesh_service.IsPendingGpuKickedOrDispatched(coord);
          if (SoftDeferEmptyPreferKickAfterAgeOnly(
                  true, true, missing_visible_mesh, gpu_queued))
          {
            mesh_service.PreferKickPendingGpuQueued(coord);
          }
          else if (!gpu_queued)
          {
            ColumnWorkItem item{};
            item.column = col;
            item.kind = ColumnWorkKind::FirstMesh;
            item.priority = 110;
            item.scan_full_focus = missing_visible_mesh;
            item.cy = coord.y;
            Direct::Submit(Direct::Ownership, exec, world, item);
            if (!age_drain_done)
            {
              note_column_flow_drain(1, 1);
              age_drain_done = true;
            }
          }
        }
        underfeet_undrawn = true;
      };

      // Near first (sorted), then rim (sorted + rotated). near sticky owns
      // outside cap; cap only admits new ownership.
      (void)near_reserve;
      auto run_list =
          [&](const std::vector<SoftDeferEmptyCand> &list, bool near_ring)
      {
        for (const SoftDeferEmptyCand &cand : list)
        {
          const bool had_own = SoftDeferEmptyOwned.count(cand.coord) > 0;
          const bool sticky = near_ring && SoftDeferEmptyShouldKeepOwnership(
                                               /*still_empty=*/true, had_own);
          bool allow_own = sticky;
          if (!allow_own && marked_n < kEmptyOwnershipCap)
          {
            allow_own = true;
            ++marked_n;
          }
          apply_ownership(cand, allow_own);
        }
      };
      run_list(near_cands, /*near_ring=*/true);
      run_list(rim_cands, /*near_ring=*/false);

      for (auto it = SoftDeferEmptyAgeFrames.begin();
           it != SoftDeferEmptyAgeFrames.end();)
      {
        if (seen_empty.count(it->first) != 0)
        {
          ++it;
          continue;
        }
        const glm::ivec3 &coord = it->first;
        const int64_t dx = ChunkRepairAxisDistance(coord.x, focus_ground_horiz.x);
        const int64_t dz = ChunkRepairAxisDistance(coord.z, focus_ground_horiz.z);
        const bool in_rim =
            std::max(dx, dz) <= heal_r && coord.y >= cy0 && coord.y <= cy1;
        const bool has_drawable = mesh_service.HasDrawableGreedyMesh(coord);
        const bool has_greedy = mesh_service.HasGreedyMesh(coord);
        const bool soft_held = mesh_service.IsSoftDeferHeld(coord);
        const bool still_empty =
            in_rim && !has_drawable && (has_greedy || soft_held);
        SoftDeferEmptyOwned.erase(coord);
        if (SoftDeferEmptyAgeShouldReset(still_empty, /*had_progress=*/false))
        {
          it = SoftDeferEmptyAgeFrames.erase(it);
        }
        else
        {
          ++it;
        }
      }
      if (marked_n > 0 || !cands.empty())
      {
        UndrawnForceCd =
            (missing_visible_mesh &&
             IsMissFirstMeshClass(true, phys_telem.MissCy,
                                  phys_telem.MissHoriz))
                ? 2
                : (phys_telem.SoftDeferEmptyPlaceholderN > 0 ? 2 : 8);
        if (!rim_cands.empty())
        {
          SoftDeferEmptyScanOffset =
              (SoftDeferEmptyScanOffset + kEmptyOwnershipCap) %
              std::max(1, static_cast<int>(rim_cands.size()));
        }
      }
    }
    else
    {
      // Cd cooling: keep sticky OwnedN telemetry honest without Dirty storm.
      for (const SoftDeferEmptyCand &cand : cands)
      {
        const glm::ivec2 col(cand.coord.x, cand.coord.z);
        if (exec.Scheduler().Contains(col, ColumnWorkKind::FirstMesh) ||
            SoftDeferEmptyOwned.count(cand.coord) > 0)
        {
          ++phys_telem.SoftDeferEmptyOwnedN;
        }
        underfeet_undrawn = true;
      }
    }
    phys_telem.SoftdeferEmptyOwnMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - softdefer_own_t0)
            .count();
    // Phase 5.5.0b: owned SoftDefer empty without PendingGpu = no-progress
    // signal. Phase 5.7R2: underfeet nh≤1 fast Dirty/FM (PreferKick only if
    // PendingGpu).
    {
      auto &exec_uf = world.GetColumnFlowExecutor();
      for (const glm::ivec3 &owned : SoftDeferEmptyOwned)
      {
        const bool gpu_queued =
            mesh_service.IsPendingGpuQueued(owned) ||
            mesh_service.IsPendingGpuKickedOrDispatched(owned);
        const bool pending_gpu = mesh_service.IsPendingGpuApply(owned);
        if (!gpu_queued && !pending_gpu)
        {
          ++phys_telem.SoftDeferOwnedNoGpuN;
        }
        const int64_t uf_horiz = std::max(ChunkRepairAxisDistance(owned.x, focus_ground.x),
                                      ChunkRepairAxisDistance(owned.z, focus_ground.z));
        const bool pl_owned =
            world.IsPendingLightBeforeMesh(glm::ivec2(owned.x, owned.z));
        const bool carve = ShouldCarveFocusLitCompletion(
            phys_telem.RelightFifoN, missing_visible_mesh, uf_horiz, pl_owned);
        if (!ShouldSoftDeferEmptyUnderfeetFastHeal(uf_horiz) &&
            !(carve && uf_horiz <= 4))
        {
          continue;
        }
        if (pending_gpu || gpu_queued)
        {
          if (ShouldPreferKickMissWitnessGpu(true))
          {
            mesh_service.PreferKickPendingGpuQueued(owned);
          }
          continue;
        }
        const glm::ivec2 uf_col(owned.x, owned.z);
        const bool dirty = mesh_service.IsChunkMeshDirty(owned);
        const bool fm =
            exec_uf.Scheduler().Contains(uf_col, ColumnWorkKind::FirstMesh);
        if (dirty || fm)
        {
          continue;
        }
        // Phase 5.7R3: ≥8f MarkDirty cooldown; R6 carve+schedule_ok=0 → 2f.
        const uint64_t epoch = world.GetStreamingFrameEpoch();
        const uint64_t last_mark = SoftDeferUnderfeetMarkEpoch.count(owned)
                                       ? SoftDeferUnderfeetMarkEpoch[owned]
                                       : 0ull;
        const bool carve_starved = carve &&
                                   phys_telem.MeshDirtyScheduleOkN == 0 &&
                                   phys_telem.RelightFifoN == 0;
        if (!ShouldSoftDeferFocusLitMarkCooldownOk(last_mark, epoch,
                                                   carve_starved))
        {
          continue;
        }
        if (world.HasStablePublishedFaceDebt(owned))
        {
          continue;
        }
        // The ownership ticket may have temporarily yielded Dirty while its
        // revision is still being captured. Requeue that target instead of
        // invalidating it again on every underfeet cooldown.
        const auto owned_block_origin = RepairChunkBlockOrigin(owned);
        if (!owned_block_origin)
          continue;
        mesh_service.MarkMissingSlicesDirtyPriority(
            world.GetBlockWorld(), owned, owned_block_origin->y,
            owned_block_origin->y + CHUNK_SIZE - 1);
        SoftDeferUnderfeetMarkEpoch[owned] = epoch;
        ColumnWorkItem pin{};
        pin.column = uf_col;
        pin.kind = ColumnWorkKind::FirstMesh;
        pin.priority = 114;
        pin.scan_full_focus = false;
        pin.cy = owned.y;
        Direct::Submit(Direct::Single, exec_uf, world, pin);
        note_column_flow_drain(2, 1);
      }
    }
    prep_softdefer_policy_ms =
        phys_telem.SoftdeferEmptyScanMs + phys_telem.SoftdeferEmptyOwnMs;
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.stuck_firstmesh_recovery");
  // B5: SoftDefer-empty stuck — ColPipe P4: FirstMesh only if not already owned
  // (no MarkDirtyPriority / full-column Dirty storm).
  // FZ2.7-P12 A6: also pin under moving cruise when unfinished storm.
  // Phase 5.3.2: earlier escape when SoftDeferEmptyStuckHoriz∈[1,5] ages.
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.stuck_escape_setup");
  const int unf_stuck = world.GetPhysicsTelemetry().UnfinishedVisual;
  const int soft_stuck_n = phys_telem.SoftDeferEmptyStuckN;
  const int soft_stuck_h = phys_telem.SoftDeferEmptyStuckHoriz;
  const int soft_age_max = phys_telem.SoftDeferEmptyAgeMaxFrames;
  auto try_stuck_escape_fm = [&](const glm::ivec3 &stuck, int priority) -> bool
  {
    if (world.HasStablePublishedFaceDebt(stuck))
    {
      return false;
    }
    if (stuck_escape_fm_budget <= 0)
    {
      return false;
    }
    const glm::ivec2 stuck_col(stuck.x, stuck.z);
    auto &exec = world.GetColumnFlowExecutor();
    UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.stuck_escape_lookup");
    const bool ticketed =
        exec.Scheduler().Contains(stuck_col, ColumnWorkKind::FirstMesh);
    const bool owned = SoftDeferEmptyOwned.count(stuck) > 0;
    UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.stuck_escape_gpu_state");
    const bool gpu_queued = mesh_service.IsPendingGpuQueued(stuck) ||
                            mesh_service.IsPendingGpuKickedOrDispatched(stuck);
    const int age = SoftDeferEmptyAgeFrames.count(stuck) > 0
                        ? SoftDeferEmptyAgeFrames[stuck]
                        : soft_age_max;
    UFrameStageWatchdog::MarkCurrentStage(
        "mesh_emerge.stuck_escape_drawable_query");
    const bool drawable = mesh_service.HasDrawableGreedyMesh(stuck);
    // A29 U1: under near FocusMissing, invalidate Owned-without-GPU earlier.
    const int invalidate_sla =
        (world.GetPhysicsTelemetry().FocusMissingMesh > 0 &&
         nearest_miss_h >= 0 && nearest_miss_h <= 2)
            ? (nearest_miss_h <= 1 ? 4 : 8)
            : 15;
    // Phase 5.5.2: invalidate Owned-without-GPU so escape can remesh.
    if (SoftDeferEmptyInvalidateOwnedWithoutProgress(owned, gpu_queued, age,
                                                     drawable, invalidate_sla))
    {
      UFrameStageWatchdog::MarkCurrentStage(
          "mesh_emerge.stuck_escape_invalidate");
      SoftDeferEmptyOwned.erase(stuck);
      SoftDeferEmptyAgeFrames.erase(stuck);
      if (gpu_queued)
      {
        mesh_service.PreferKickPendingGpuQueued(stuck);
      }
      else
      {
        mesh_service.MarkDirtyPriority(
            stuck, MeshRevisionBumpReason::PriorityChunkEmergeRepair);
        UFrameStageWatchdog::MarkCurrentStage(
            "mesh_emerge.stuck_escape_enqueue");
        ColumnWorkItem pin{};
        pin.column = stuck_col;
        pin.kind = ColumnWorkKind::FirstMesh;
        pin.priority = priority;
        pin.scan_full_focus = missing_visible_mesh;
        pin.cy = stuck.y;
        Direct::Submit(Direct::Escape, exec, world, pin);
        SoftDeferEmptyOwned.insert(stuck);
        SoftDeferEmptyAgeFrames[stuck] = 0;
      }
      note_column_flow_drain(2, 2);
      --stuck_escape_fm_budget;
      return true;
    }
    if (ticketed || owned)
    {
      return false;
    }
    UFrameStageWatchdog::MarkCurrentStage(
        "mesh_emerge.stuck_escape_new_enqueue");
    ColumnWorkItem pin{};
    pin.column = stuck_col;
    pin.kind = ColumnWorkKind::FirstMesh;
    pin.priority = priority;
    pin.scan_full_focus = false;
    pin.cy = stuck.y;
    Direct::Submit(Direct::Escape, exec, world, pin);
    SoftDeferEmptyOwned.insert(stuck);
    note_column_flow_drain(2, 2);
    --stuck_escape_fm_budget;
    return true;
  };
  UFrameStageWatchdog::MarkCurrentStage(
      "mesh_emerge.stuck_escape_candidate_check");
  if ((missing_visible_mesh ||
       world.GetPhysicsTelemetry().FocusMissingMesh > 0) &&
      soft_stuck_n > 0 &&
      (!moving || unf_stuck > 30 ||
       (soft_stuck_h >= 1 && soft_stuck_h <= 5 && soft_age_max >= 30) ||
       soft_stuck_n >= 8 ||
       world.GetPhysicsTelemetry().SoftDeferEmptyOwnedN >= 8))
  {
    if (world.GetPhysicsTelemetry().SoftDeferEmptyOwnedN >= 8 ||
        soft_stuck_n >= 8)
    {
      stuck_escape_fm_budget = std::max(stuck_escape_fm_budget, 8);
    }
    if (world.GetPhysicsTelemetry().SoftDeferEmptyOwnedN >= 16 ||
        soft_stuck_n >= 32)
    {
      stuck_escape_fm_budget = std::max(stuck_escape_fm_budget, Direct::EscapeCap);
    }
    // A29 U1: underfeet/near miss — pin focus column even if SoftDefer owned.
    if (nearest_miss_h <= 1 && stuck_escape_fm_budget > 0)
    {
      const glm::ivec3 pin =
          have_nearest_missing ? nearest_missing_hole : focus_ground_horiz;
      if (!mesh_service.HasDrawableGreedyMesh(pin))
      {
        try_stuck_escape_fm(pin, 126);
      }
    }
    const bool stop_tail_stuck = MissWitnessAgeFrames > 240 &&
                                 world.GetTimeSinceMotionSec() > 4.0 &&
                                 pending_focus_count <= 2;
    const bool cruise_stuck =
        moving && ((unf_stuck > 30 && MissWitnessAgeFrames > 15) ||
                   (soft_stuck_n > 0 && soft_stuck_h >= 1 &&
                    soft_stuck_h <= 5 && soft_age_max >= 30));
    if (stop_tail_stuck || MissWitnessAgeFrames > 120 || cruise_stuck)
    {
      const glm::ivec3 stuck(phys_telem.SoftDeferEmptyStuckCx,
                             phys_telem.SoftDeferEmptyStuckCy,
                             phys_telem.SoftDeferEmptyStuckCz);
      try_stuck_escape_fm(stuck, stop_tail_stuck ? 126 : 115);
    }
  }
  // Phase 5.4.1: FillWater presentable SoftDefer-empty pin without requiring
  // missing_visible_mesh (manual 075706 underwater enter with vis_debt).
  if (procedural.FillWater && stuck_escape_fm_budget > 0)
  {
    UFrameStageWatchdog::MarkCurrentStage(
        "mesh_emerge.stuck_escape_water_range");
    int pin_cy0 = FloorDiv(procedural.MinHeight, CHUNK_SIZE);
    int pin_cy1 = 0;
    const int min_cy_pin = FloorDiv(procedural.MinHeight, CHUNK_SIZE);
    const int max_cy_pin = FloorDiv(procedural.MaxHeight, CHUNK_SIZE);
    EnterSpawnPresentableCyRange(
        preferred_cy, FloorDiv(procedural.SeaLevel, CHUNK_SIZE), true,
        max_cy_pin, pin_cy0, pin_cy1, min_cy_pin);
    // try_stuck_escape_fm can erase and reinsert this same set entry. Snapshot
    // before invoking it so unordered_set erase/rehash cannot invalidate the
    // active range-for iterator and turn this bounded recovery pass into UB.
    std::vector<glm::ivec3> owned_candidates;
    owned_candidates.reserve(SoftDeferEmptyOwned.size());
    for (const glm::ivec3 &coord : SoftDeferEmptyOwned)
    {
      owned_candidates.push_back(coord);
    }
    UFrameStageWatchdog::MarkCurrentStage(
        "mesh_emerge.stuck_escape_owned_iteration");
    for (const glm::ivec3 &coord : owned_candidates)
    {
      if (stuck_escape_fm_budget <= 0)
      {
        break;
      }
      const int64_t dx = ChunkRepairAxisDistance(coord.x, focus_ground_horiz.x);
      const int64_t dz = ChunkRepairAxisDistance(coord.z, focus_ground_horiz.z);
      if (std::max(dx, dz) > 2)
      {
        continue;
      }
      if (coord.y < pin_cy0 || coord.y > pin_cy1)
      {
        continue;
      }
      UFrameStageWatchdog::MarkCurrentStage(
          "mesh_emerge.stuck_escape_owned_drawable_query");
      if (mesh_service.HasDrawableGreedyMesh(coord))
      {
        continue;
      }
      if (!mesh_service.HasGreedyMesh(coord) &&
          !mesh_service.IsSoftDeferHeld(coord))
      {
        continue;
      }
      try_stuck_escape_fm(coord, 120);
    }
  }

  UFrameStageWatchdog::MarkCurrentStage(
      "mesh_emerge.stuck_escape_held_summary");
  phys_telem.SoftDeferHeldN =
      static_cast<int>(mesh_service.GetSoftDeferHeldCount());
  phys_telem.SoftDeferHeldAgeMax =
      mesh_service.GetCache().GetSoftDeferHeldAgeMax();
  // Feet-column need only — missing/pending in r=1 neighbors must not boost
  // Immediate/schedule on the player column (manual 175310 two-chunk flicker).
  const bool missing_feet_column =
      have_nearest_missing && nearest_missing_hole.x == focus_ground_horiz.x &&
      nearest_missing_hole.z == focus_ground_horiz.z;
  UFrameStageWatchdog::MarkCurrentStage(
      "mesh_emerge.stuck_escape_underfeet_light_query");
  const bool pending_feet = world.IsPendingLightBeforeMesh(
      glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z));
  const bool underfeet_need =
      UnderfeetNeedUrgent(missing_feet_column, pending_feet, underfeet_undrawn);
  if (underfeet_undrawn)
  {
    auto &exec = world.GetColumnFlowExecutor();
    Direct::Submit(Direct::Single, exec, world, glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z),
                 ColumnWorkKind::FirstMesh, 110);
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.underfeet_gap_recovery");
  // Sky-only regress: holes SoT false while underfeet has solid without
  // drawable (0-quad fake-ready / SoftDefer empty pruned). Force FirstMesh
  // only when no Dirty/Held/inflight/GPU/RAA owner already holds the slice.
  if (!cruise_fast_path)
  {
    const glm::ivec2 uf(focus_ground_horiz.x, focus_ground_horiz.z);
    const int player_cy = FloorDiv(focus_block.y, CHUNK_SIZE);
    const int cy0 =
        std::max(FloorDiv(world.GetProceduralSettings().MinHeight, CHUNK_SIZE),
                 player_cy - 2);
    const int cy1 =
        std::min(FloorDiv(world.GetProceduralSettings().MaxHeight, CHUNK_SIZE),
                 player_cy + 1);
    bool forced = false;
    for (int cy = cy0; cy <= cy1; ++cy)
    {
      const glm::ivec3 coord(uf.x, cy, uf.y);
      if (mesh_service.HasDrawableGreedyMesh(coord))
      {
        continue;
      }
      const UChunk *chunk =
          world.GetBlockWorld().GetChunkManager().GetChunk(coord);
      if (!chunk)
      {
        continue;
      }
      const bool solid = !chunk->IsAirOnly();
      if (!ShouldForceUnderfeetSolidFirstMeshDirty(
              /*has_drawable=*/false, solid,
              mesh_service.IsChunkMeshDirty(coord),
              mesh_service.IsSoftDeferHeld(coord),
              mesh_service.HasInflightMeshBuild(coord),
              mesh_service.IsPendingGpuApply(coord),
              mesh_service.IsRemeshAfterApplyPending(coord)))
      {
        if (solid && mesh_service.IsSoftDeferHeld(coord))
        {
          forced = true;
        }
        continue;
      }
      forced = true;
    }
    if (forced)
    {
      Direct::Submit(Direct::Single, world.GetColumnFlowExecutor(), world, uf, ColumnWorkKind::FirstMesh, 120);
    }
  }

  mesh_service.SetMeshVerticalPriority(preferred_cy, prefer_lower_cy);
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.lit_dirty_catchup");
  // Lit-but-dirty catch-up: vertical priority left deep Dirty cy forever, so
  // IsColumnRenderReady (full 0..MaxHeight) never cleared (nr≈50 plateau).
  if (idle_remesh_debt)
  {
    mesh_service.ClearMeshVerticalPriority();
  }

  {
    const URuntimeTuning &tune = URuntimeTuning::Get();
    // Idle lit-but-dirty: remesh stays isotropic (no view gate) — only when
    // there are no holes (idle_remesh_debt already implies !missing).
    // P1: with holes / cruise, idle uses camera-front + stronger bias (≥1.5).
    if (idle_remesh_debt)
    {
      mesh_service.SetMeshForwardBias(0.0f, glm::vec2(0.0f));
      mesh_service.SetMaxRearFocusMeshPerFrame(0);
    }
    else
    {
      glm::vec2 fwd = world.GetLastMovementDirXz();
      if (!moving || glm::length(fwd) < 0.01f)
      {
        if (const auto camera = world.GetCurrentCameraView())
        {
          const glm::vec3 front = camera->GetFront();
          fwd = glm::vec2(front.x, front.z);
        }
      }
      const float bias_k = !moving ? std::max(tune.MeshForwardBiasK, 1.5f)
                                   : tune.MeshForwardBiasK;
      mesh_service.SetMeshForwardBias(bias_k, fwd);
      // Era38 A2: no rear Pass1b while near SoftDefer empty or pending debt.
      const bool starve_hinterland = StarveHinterlandUnlit(
          phys_telem.SoftDeferEmptyNearN, pending_focus_count);
      mesh_service.SetMaxRearFocusMeshPerFrame(
          starve_hinterland
              ? 0
              : (moving ? 3 : ((visual_holes || missing_underfeet) ? 2 : 0)));
    }
  }
  int mesh_drain = LastBudget.MaxMeshDrain;
  int mesh_schedule = LastBudget.MaxMeshSchedule;
  // LastBudget may still contain the previous frame's final zero clamp.
  const auto &authorization = LimitedFramePending ? LimitedFrameBudget : LastBudget;
  const int approach_floor = cutum::ApproachMeshFloor(
      moving, world.IsEnterSessionActive() || world.IsEnterLitGateActive(),
      visual_holes || missing_underfeet || world.GetPhysicsTelemetry().FocusMissingMesh > 0 ||
          world.GetPhysicsTelemetry().VisibleBlackFocusN > 0 ||
          world.GetPhysicsTelemetry().PostLoadRingNotReady > 0,
      mesh_service.GetLastDirtyFmN(), authorization.MaxMeshSchedule);
  const int initial_mesh_schedule = authorization.MaxMeshSchedule;
  const int initial_mesh_drain = authorization.MaxMeshDrain;
  auto &progress_stats = world.GetPhysicsTelemetryMutable();
  progress_stats.MeshLimitedFrame = LimitedFramePending;
  progress_stats.MeshPriorZero = mesh_schedule == 0 && mesh_drain == 0;
  LimitedFramePending = false;
  bool idle_abort = false;
  world.GetPhysicsTelemetryMutable().MeshAbortProgressGranted = false;
  if (world.GetPhysicsTelemetry().PostRelightApplyMeshDrainFloor > 0)
  {
    mesh_drain = std::max(
        mesh_drain, world.GetPhysicsTelemetry().PostRelightApplyMeshDrainFloor);
  }
  const size_t pending_dirty = mesh_service.GetDirtyCount();
  const int pending_async = mesh_service.GetAsyncInFlightCount();
  const int pending_gpu_queued_n =
      static_cast<int>(mesh_service.GetPendingGpuQueuedCount());
  const int fifo_n_imm = world.GetPendingTerrainRelightFifoCount();
  const int fifo_cap_imm = URuntimeTuning::Get().RelightFifoSoftCap;

  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.dirty_thrashing_prune");
  // Soft-cap Dirty under Yellow/Red: drop farthest remesh (not holes).
  // Manual 091724: Dirty~400–590 with SoftCap 1200 and async≤29 — thrash never
  // engaged. Use DirtyThrashSoftCap whenever stream Yellow/Red OR async thrash.
  // Anti-pattern: cruise keep_h=0 / eye-shell all-Dirty / remesh-only keep_h=1
  // beyond focus → wall_no_holes↑ dirty↑ / F2 pending (cb_nogui).
  {
    const auto dirty_thrash_t0 = std::chrono::high_resolution_clock::now();
    const auto &mtune = URuntimeTuning::Get();
    auto &phys = world.GetPhysicsTelemetryMutable();
    const int pressure = phys.StreamPressure;
    const auto reserve = DirtyStreamingReserve::Select(mtune, pressure, pending_async);
    if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Reserve,0,0,reserve.requested);
    reserve.Apply(mesh_service);
    if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Direct);
    if (reserve.requested && pending_dirty > reserve.requested && reserve.under_pressure)
    {
      const int dropped = mesh_service.MaybeDropFarthestDirty(
          focus_ground_horiz, reserve.requested, 1);
      phys.DirtyDropped += static_cast<uint64_t>(std::max(0, dropped));
    }
    const bool skip_thrash_second = note_prep_deadline_skip();
    // A28 T1: second thrash pass only under Red pressure (was Yellow).
    if (!skip_thrash_second && pressure >= 2 && pending_dirty > 360 &&
        !visual_holes && !missing_underfeet)
    {
      const int dropped =
          mesh_service.MaybeDropFarthestDirty(focus_ground_horiz, 360, 1);
      phys.DirtyDropped += static_cast<uint64_t>(std::max(0, dropped));
    }
    if (!world.IsEnterFovLitPassActive() && mtune.PendingLightSoftCap > 0 &&
        world.GetPendingLightBeforeMeshCount() >
            static_cast<size_t>(mtune.PendingLightSoftCap) &&
        ShouldTrimPendingLightUnderHoles(
            visual_holes, world.GetPhysicsTelemetry().UnfinishedVisual,
            pending_focus_count))
    {
      phys.PendingLightTrimEmergeN +=
          world.ReconcilePendingLightUnderPressure(mtune.PendingLightSoftCap);
    }
    if (!world.IsEnterFovLitPassActive() && mtune.RelightFifoSoftCap > 0)
    {
      const int dropped = world.TrimFarRelightFifoFarthest(
          focus_ground_horiz, mtune.RelightFifoSoftCap);
      phys.RelightFifoDropped += static_cast<uint64_t>(std::max(0, dropped));
      phys.RelightFifoTrimDeferredTotal +=
          static_cast<uint64_t>(std::max(0, dropped));
      phys.RelightTrimFarN += std::max(0, dropped);
      phys.RelightFifoDropN += std::max(0, dropped);
      // P4: under Red+holes+fifo pressure, trim again toward soft-cap
      // aggressively. Phase 1c: trim = truncate outer tickets alarm, not silent
      // heal.
      const int fifo_live = world.GetPendingTerrainRelightFifoCount();
      const int completed_n = static_cast<int>(world.GetRelightCompletedSize());
      const auto &trim_telem = world.GetPhysicsTelemetry();
      const bool consume_trim = IsTicketedVbConsumeMode(
          trim_telem.VisibleBlackNoTicketN, trim_telem.VisibleBlackFocusN,
          trim_telem.VisibleBlackStalledN, moving,
          trim_telem.PendingLightFocus);
      if (!skip_thrash_second &&
          ShouldCruiseRedFifoSecondTrim(
              pressure, fifo_live, mtune.RelightFifoSoftCap,
              mtune.RelightFifoAdmitFrac,
              visual_holes || missing_visible_mesh || missing_underfeet,
              pending_focus_count, completed_n,
              trim_telem.MarkRelitChainProgressFrames, consume_trim,
              trim_telem.VisibleBlackNoTicketN, trim_telem.VisibleBlackFocusN))
      {
        const int drop2 = world.TrimFarRelightFifoFarthest(
            focus_ground_horiz, std::max(8, mtune.RelightFifoSoftCap * 3 / 4));
        phys.RelightFifoDropped += static_cast<uint64_t>(std::max(0, drop2));
        phys.RelightFifoTrimDeferredTotal +=
            static_cast<uint64_t>(std::max(0, drop2));
        phys.RelightTrimFarN += std::max(0, drop2);
        phys.RelightFifoDropN += std::max(0, drop2);
      }
      // Phase 1c: after trim, drain light from MissReserved carve — not silent
      // heal.
      if (phys.RelightTrimFarN > 0 &&
          (visual_holes || missing_visible_mesh || pending_focus_count > 0))
      {
        const int boost = std::min(8, 2 + phys.RelightTrimFarN / 8);
        request_drain_idle(boost, /*allow_sync=*/false);
      }
    }
    prep_dirty_thrash_ms = MeshPrepElapsedMs(dirty_thrash_t0);
  }

  // Saturated async pool: drop far in-flight work so focus missing can
  // schedule.
  int &async_relief_cooldown = RuntimeState_.AsyncReliefCooldown;
  if ((visual_holes || missing_underfeet || pending_focus_count > 24) &&
      pending_async >= 28)
  {
    if (async_relief_cooldown <= 0)
    {
      mesh_service.CancelInFlightOutsideHorizontalRadius(
          focus_ground_horiz, focus_radius, /*keep_horiz_lease=*/1);
      async_relief_cooldown = (visual_holes || missing_underfeet) ? 30 : 60;
    }
    else
    {
      --async_relief_cooldown;
    }
  }
  else
  {
    async_relief_cooldown = 0;
  }

  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.schedule_admission");
  // SOTA: FirstMesh > Relight > Remesh via queue priority — no starve forks.
  mesh_service.SetStarveOutsideFocusMesh(false);
  {
    const int unf = world.GetPhysicsTelemetry().UnfinishedVisual;
    if ((visual_holes && unf > 30) ||
        world.GetPhysicsTelemetry().FocusMissingMesh > 0)
    {
      mesh_service.SetStarveRemeshForHoles(true);
    }
    else
    {
      mesh_service.SetStarveRemeshForHoles(false);
    }
  }
  // Keep remesh within 2 (or 3 when stale-dark debt) so neighbor black faces
  // repair while FirstMesh fills the hole.
  {
    const int stale_n = world.GetPhysicsTelemetry().DarkFaceStaleNearN;
    mesh_service.SetStarveRemeshKeepHoriz(stale_n > 200 ? 3 : 2);
  }
  // Cruise Dirty flood: drop remesh beyond focus (keep first-mesh) so
  // dirty_med_no_holes clears CB (cb_starve: 652→369). Do not StarveRemesh
  // cruise-wide — that raised spike_holes (269).
  // Anti-pattern: throttle DropRemesh (cb_mid) → spike_max_wall ~4s.
  // Idle extension: stop often sits Dirty~650 / focus_dirty~170 with holes=0
  // (manual_post) — full Dirty sort then burns ~100ms/frame. Same remesh-only
  // prune as cruise; keep first-mesh so SoftDefer holes stay schedulable.
  // Isolated hole (manual 084551 near_h sticky): also prune remesh while
  // missing so Dirty≈300 does not starve the single FirstMesh column.
  // Keep remesh within 3 when stale-dark is high so neighbor black faces stay.
  if (pending_dirty > static_cast<size_t>(std::max(
                          280, URuntimeTuning::Get().DirtyThrashSoftCap)) &&
      (moving || (!moving && pending_focus_count <= 16) || visual_holes ||
       missing_underfeet))
  {
    const int stale_n = world.GetPhysicsTelemetry().DarkFaceStaleNearN;
    const int drop_keep_h = (visual_holes || missing_underfeet)
                                ? std::min(focus_radius, stale_n > 200 ? 3 : 2)
                                : focus_radius;
    request_drop_remesh(drop_keep_h, /*keep_cy=*/kNoChunkSlice,
                        /*remesh_only=*/true,
                        /*use_preferred_cy=*/false);
  }
  const auto schedule_policy_t0 = std::chrono::high_resolution_clock::now();
  // Hoisted: used after schedule_policy (calm cap / DropRemesh).
  const glm::ivec3 focus_dirty_keep(focus_ground.x, preferred_cy,
                                    focus_ground.z);
  auto clamp_emerge_to_phase = [&]()
  {
    const double cap = world.GetPhysicsTelemetry().EmergeBudgetCapMs;
    const bool protect_near = ShouldProtectNearEmergeFromPhaseClamp(
        missing_underfeet ||
            (world.GetPhysicsTelemetry().FocusMissingMesh > 0 &&
             nearest_miss_h <= 2),
        nearest_miss_h, world.GetPhysicsTelemetry().UnderfeetHasMesh != 0);
    mesh_service.SetMeshEmergeTotalBudgetMs(
        static_cast<float>(ApplyPhaseEmergeClamp(
            static_cast<double>(mesh_service.GetMeshEmergeTotalBudgetMs()), cap,
            protect_near)));
  };
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.schedule_policy");
  // Phase5 finishing: StreamSimple / deadline / idle-CPU — skip non-critical
  // schedule_policy walks (CancelAsync, DropRemesh, full focus/FIFO scans).
  // Never shed under visual_holes / underfeet / enter / unfinished_hard / mh≤2.
  const bool stream_simple_policy = URuntimeTuning::Get().StreamSimple;
  const bool schedule_shed_uv1 = URuntimeTuning::Get().ScheduleShedUv1;
  const bool refresh_deadline_hit =
      world.GetPhysicsTelemetry().PrepRefreshDeadlineHit != 0;
  const bool emerge_prep_over = prep_deadline_overrun();
  const int stream_loads_n = world.GetPhysicsTelemetry().StreamLoads;
  const int telem_unfinished = world.GetPhysicsTelemetry().UnfinishedVisual;
  const int telem_miss_h = world.GetPhysicsTelemetry().MissHoriz;
  // Phase5.1 T2: UV=1 is not unfinished_hard (legacy: any UV>0 blocked
  // forever).
  const bool unfinished_hard =
      telem_unfinished > 1 || focus_not_render_ready > 1;
  const bool unfinished_soft_ok =
      telem_unfinished <= 1 && focus_not_render_ready <= 1 && !visual_holes &&
      telem_miss_h >= 3 && !missing_underfeet;
  const bool unfinished_protect =
      schedule_shed_uv1 ? unfinished_hard
                        : (telem_unfinished > 0 || focus_not_render_ready > 0);
  // MissHoriz==0 with no missing mesh means "no miss", not underfeet.
  const bool near_miss_protect =
      (have_nearest_missing && nearest_miss_h <= 2) ||
      (missing_visible_mesh && telem_miss_h >= 0 && telem_miss_h <= 2);
  // Phase5.1: visual_holes no longer forever-blocks shed/soft-exit — hole_force
  // / mh≤2 MarkDirty still run after schedule. Keep underfeet/enter/mh≤2.
  const bool allow_schedule_shed = !missing_underfeet && !enter_warmup_active &&
                                   !unfinished_protect && !near_miss_protect;
  // Mid-body deadline bailout when full schedule else is already running.
  const bool allow_schedule_soft_exit =
      !missing_underfeet && !enter_warmup_active && !near_miss_protect;
  const bool policy_deadline = refresh_deadline_hit || emerge_prep_over;
  // Idle-CPU invariant: stream_loads==0 must not run O(N) schedule walks.
  // unfinished_soft_ok documents rim UV≤1 idle shed (covered by
  // !unfinished_hard).
  const bool idle_cpu_clear = stream_loads_n == 0;
  const bool shed_schedule_policy =
      allow_schedule_shed &&
      (stream_simple_policy || policy_deadline || idle_cpu_clear ||
       (schedule_shed_uv1 && unfinished_soft_ok && idle_cpu_clear));
  const bool idle_cpu_skip_schedule = shed_schedule_policy && idle_cpu_clear;
  if (shed_schedule_policy)
  {
    if ((emerge_prep_over || refresh_deadline_hit) && allow_schedule_shed)
    {
      prep_deadline_hit = 1;
    }
    // Essential cheap assignments only — no CancelAsync / DropRemesh / scans.
    mesh_service.SetSyncHoleFillRadius(1);
    mesh_service.SetMaxOutsideFocusMeshPerFrame(0);
    mesh_service.SetMeshScheduleOverflowPerFrame(0);
    mesh_service.SetMeshScheduleMaxHorizontalDist(-1);
    // Do not bank coalesced DropRemesh across idle shed frames (O(N) flood).
    if (idle_cpu_skip_schedule)
    {
      want_drop_remesh = false;
    }
    // Keep a sane emerge/snapshot floor so admission still drains when loads>0.
    if (!idle_cpu_skip_schedule)
    {
      const double adaptive_moving_emerge =
          std::clamp(0.12 * std::max(WallEmaMs, last_frame_wall_ms), 8.0, 20.0);
      mesh_service.SetMeshEmergeTotalBudgetMs(
          moving ? adaptive_moving_emerge : std::min(StopIdleEmergeMs, 14.0));
      clamp_emerge_to_phase();
      mesh_service.SetMeshSnapshotBudgetMs(6.0);
    }
  }
  else
  {
    // Soft-exit via break: deadline may flip mid-else (~1ms) after
    // emerge_prep_over was sampled false at entry — re-check before expensive
    // walks.
    do
    {
      // Phase 5.7R7: cadence O(N) DropRemesh while moving + schedule_ok>0.
      // KEEP full schedule_policy under FocusMissing — never shed here.
      ++HeavyCadenceFrame;
      const int64_t miss_h_heavy = have_nearest_missing
                                   ? nearest_miss_h
                                   : (missing_visible_mesh ? telem_miss_h : 99);
      const bool focus_xz_changed =
          !HeavyCadenceFocusValid ||
          focus_ground_horiz.x != HeavyCadenceFocusX ||
          focus_ground_horiz.z != HeavyCadenceFocusZ;
      HeavyCadenceFocusX = focus_ground_horiz.x;
      HeavyCadenceFocusZ = focus_ground_horiz.z;
      HeavyCadenceFocusValid = true;
      const double dirty_delta_frac =
          DirtyCountPrior > 0 ? std::abs(static_cast<double>(pending_dirty) -
                                         static_cast<double>(DirtyCountPrior)) /
                                    static_cast<double>(DirtyCountPrior)
                              : 1.0;
      DirtyCountPrior = static_cast<int>(pending_dirty);
      const bool force_heavy_walk = ShouldForceScheduleHeavyWalk(
          missing_visible_mesh, miss_h_heavy, ScheduleOkPrior, focus_xz_changed,
          dirty_delta_frac);
      const bool run_schedule_heavy = ShouldCadenceScheduleHeavyWalk(
          moving, ScheduleOkPrior, HeavyCadenceFrame, /*cadence=*/4,
          force_heavy_walk);
      if (run_schedule_heavy)
      {
        prep_heavy_walk_n = 1;
      }
      // While sticky remesh drains after pending→0, suppress seam MarkDirty
      // even before sticky hits 0 — otherwise remesh thrash pins async≈42 and
      // nr climbs (P0_hole_promote stop). Full idle_remesh_debt with sticky
      // raised wall/sticky (F2_sticky_remesh); only suppress seam here.
      const bool suppress_seam_for_sticky_catchup =
          !moving && pending_focus_count == 0 && !missing_visible_mesh &&
          black_sticky > 0 &&
          (focus_not_render_ready > 15 || focus_dirty_early > 24);
      // Standing remesh storm (manual 202805: Dirty≈535 async=42 holes=0): seam
      // MarkDirty kept re-feeding Dirty while existing meshes remeshed.
      const bool suppress_seam_standing_churn =
          !moving && pending_focus_count == 0 && !missing_visible_mesh &&
          black_sticky == 0 && pending_dirty_early > 48;
      const bool base_suppress = idle_remesh_debt || idle_focus_dirty_debt ||
                                 suppress_seam_for_sticky_catchup ||
                                 suppress_seam_standing_churn;
      UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.spawn_ring_sync");
      // D3.3 / S3: cache spawn-ring readiness. Never assume true off-enter (B3
      // blink). Do not full-query every cruise frame (~25 ms).
      const bool enter_gate_active = world.IsEnterLitGateActive();
      bool &s_ring_cache_valid = RuntimeState_.RingCacheValid;
      bool &s_ring_cached_ready = RuntimeState_.RingCachedReady;
      bool &s_ring_enter_was_active = RuntimeState_.RingEnterWasActive;
      glm::ivec3 &s_ring_cache_focus = RuntimeState_.RingCacheFocus;
      uint64_t &s_ring_world_epoch = RuntimeState_.RingWorldEpoch;
      bool &s_ring_was_dirty = RuntimeState_.RingWasDirty;
      bool &s_ring_had_unfinished = RuntimeState_.RingHadUnfinished;
      bool &s_ring_had_not_ready = RuntimeState_.RingHadNotReady;
      uint64_t &s_ring_next_recheck_epoch = RuntimeState_.RingNextRecheckEpoch;
      const glm::ivec3 ring_focus = focus_ground;
      const uint64_t ring_world_epoch =
          mesh_service.GetCache().GetCaptureStore().WorldEpoch();
      const uint64_t ring_frame_epoch = world.GetStreamingFrameEpoch();
      const int ring_unfinished = world.GetPhysicsTelemetry().UnfinishedVisual;
      const int ring_not_ready =
          world.GetPhysicsTelemetry().PostLoadRingNotReady;
      const bool enter_edge = enter_gate_active != s_ring_enter_was_active;
      const bool ring_dirty = world.NeedsSpawnRingCatchUp();
      // Exact positive debt counts fluctuate as chunks stream in. Invalidate
      // only when a debt category appears or clears, then periodically recheck
      // a ring that is still not ready. This avoids walking the same ring every
      // frame.
      const bool ring_debt_changed =
          ring_dirty != s_ring_was_dirty ||
          (ring_unfinished > 0) != s_ring_had_unfinished ||
          (ring_not_ready > 0) != s_ring_had_not_ready;
      bool need_ring_query =
          enter_gate_active || enter_edge || !s_ring_cache_valid ||
          ring_world_epoch != s_ring_world_epoch || ring_debt_changed ||
          ring_focus.x != s_ring_cache_focus.x ||
          ring_focus.y != s_ring_cache_focus.y ||
          ring_focus.z != s_ring_cache_focus.z ||
          (!s_ring_cached_ready &&
           ring_frame_epoch >= s_ring_next_recheck_epoch);
      bool spawn_ring_ready = s_ring_cached_ready;
      prep_spawn_ring_ms = 0.0;
      if (need_ring_query)
      {
        const auto ring_t0 = std::chrono::high_resolution_clock::now();
        spawn_ring_ready = world.IsSpawnMeshRingReady();
        prep_spawn_ring_ms = MeshPrepElapsedMs(ring_t0);
        s_ring_cached_ready = spawn_ring_ready;
        s_ring_cache_valid = true;
        s_ring_cache_focus = ring_focus;
        s_ring_world_epoch = ring_world_epoch;
        s_ring_next_recheck_epoch = ring_frame_epoch + 8;
      }
      s_ring_was_dirty = ring_dirty;
      s_ring_had_unfinished = ring_unfinished > 0;
      s_ring_had_not_ready = ring_not_ready > 0;
      s_ring_enter_was_active = enter_gate_active;
      world.SetSuppressRelightSeamDirty(
          ShouldSuppressRelightSeamDirtyForEnterGate(
              enter_gate_active, spawn_ring_ready, base_suppress));
      world.GetPhysicsTelemetryMutable().PrepSpawnRingQueryMs =
          prep_spawn_ring_ms;
      UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.hole_fill_scan");
      // Always scan full focus for sync hole-fill when holes exist. Cap rebuild
      // count via sync_cap (cruise tiny, idle larger) — radius=2 while "moving"
      // missed stop holes when residual speed kept moving=true.
      mesh_service.SetSyncHoleFillRadius(
          (visual_holes || missing_underfeet) ? focus_radius : 1);
      // One-shot pipeline flush when holes appear with saturated async — not
      // every frame (Cancel+reschedule thrash hung flight-sim wall time).
      // Phase 5.7R7: KEEP rare flush always; skip only if we somehow re-enter
      // without holes (existing latch). Cadence does not block this path.
      {
        bool &flushed_for_holes = RuntimeState_.FlushedForHoles;
        if (!(visual_holes || missing_underfeet))
        {
          flushed_for_holes = false;
        }
        else if (!flushed_for_holes && pending_async >= 20)
        {
          const auto cancel_t0 = std::chrono::high_resolution_clock::now();
          if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Cancel);
          mesh_service.CancelAsyncInFlightKeepDirty();
          if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Direct);
          prep_cancel_async_ms += MeshPrepElapsedMs(cancel_t0);
          ++prep_cancel_async_n;
          flushed_for_holes = true;
        }
      }
      UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.outside_focus_drain");
      // Healthy Dirty flush: raise outside-focus schedule so keep-shell remesh
      // cannot plateau ~450 forever (kMaxOutsideFocusPerFrame=2 alone).
      // Idle lit-but-dirty: never open outside cap — that regressed not_ready.
      // C2: while focus has undrawn / visual holes, keep a trickle of outside
      // FirstMesh (MaxOutside=0 starved rim behind sticky miss).
      // ColdSupply S2: under Dirty soft pressure prefer focus±LitDrawable — do
      // not open outside 8–12 while PL debt / holes (manual 142000 emerge≈53
      // dirty≈149). Audit16 R1: ColumnLoadedNoMesh / PostLoadRingNotReady must
      // never leave MaxOutside=0 (dirty>450 + PL previously zeroed rim
      // FirstMesh).
      int outside_focus_mesh = 4;
      if (idle_recovery || idle_remesh_debt)
      {
        outside_focus_mesh = 0;
      }
      else if (moving &&
               (visual_holes || missing_underfeet || underfeet_undrawn ||
                pending_dirty > 200 || pending_focus_count > 30 ||
                world.GetPhysicsTelemetry().PostLoadRingNotReady > 0 ||
                world.GetPhysicsTelemetry().ColumnLoadedNoMeshN > 0))
      {
        if ((underfeet_undrawn || missing_underfeet ||
             world.GetPhysicsTelemetry().PostLoadRingNotReady > 0 ||
             world.GetPhysicsTelemetry().ColumnLoadedNoMeshN > 0) &&
            pending_dirty <= 450)
        {
          outside_focus_mesh = 1;
        }
        else if (visual_holes && pending_dirty <= 200 &&
                 pending_focus_count <= 30)
        {
          outside_focus_mesh = 1;
        }
        else
        {
          outside_focus_mesh = 0;
        }
      }
      else if (!moving && focus_not_render_ready > 15 && last_frame_ms <= 28.0)
      {
        outside_focus_mesh = 0;
      }
      else if (!visual_holes && !missing_underfeet &&
               pending_focus_count == 0 && pending_dirty > 200 &&
               last_frame_ms <= 28.0)
      {
        outside_focus_mesh = pending_dirty > 400 ? 12 : 8;
      }
      else if (visual_holes || missing_underfeet)
      {
        outside_focus_mesh = 2;
      }
      if (!idle_recovery && !idle_remesh_debt &&
          (world.GetPhysicsTelemetry().ColumnLoadedNoMeshN > 0 ||
           world.GetPhysicsTelemetry().PostLoadRingNotReady > 0))
      {
        outside_focus_mesh = std::max(outside_focus_mesh, 1);
      }
      if (!idle_recovery && !idle_remesh_debt && !underfeet_undrawn)
        outside_focus_mesh = std::max(outside_focus_mesh, approach_floor);
      mesh_service.SetMaxOutsideFocusMeshPerFrame(outside_focus_mesh);
      // Schedule ring: pending_underfeet alone must NOT clamp to r=1 — that
      // latched MaxHorizontalDist during flight while PendingLight stayed high
      // and carved transverse "roads" of missing GreedyCache (columns loaded,
      // mesh starved). Idle recovery must win over underfeet r=1 — otherwise
      // neighbors admitted after approach never get scheduled while any
      // underfeet hole remains.
      if (idle_recovery || idle_remesh_debt)
      {
        mesh_service.SetMeshScheduleMaxHorizontalDist(focus_radius);
        mesh_service.SetMeshScheduleOverflowPerFrame(0);
      }
      else if (missing_underfeet && !moving && !visual_holes)
      {
        // Standing, only underfeet hole, no focus visual holes: feet first.
        mesh_service.SetMeshScheduleMaxHorizontalDist(1);
        mesh_service.SetMeshScheduleOverflowPerFrame(0);
      }
      else if (missing_underfeet || visual_holes ||
               pressure.focus_pressure_mode)
      {
        // Flight / visual holes: whole focus so lateral columns mesh.
        mesh_service.SetMeshScheduleMaxHorizontalDist(focus_radius);
        const int overflow = missing_underfeet ? (moving_fast ? 2 : 1)
                             : visual_holes    ? (moving ? 3 : 1)
                                               : (moving ? 2 : 1);
        mesh_service.SetMeshScheduleOverflowPerFrame(overflow);
      }
      else
      {
        mesh_service.SetMeshScheduleMaxHorizontalDist(-1);
        mesh_service.SetMeshScheduleOverflowPerFrame(0);
      }
      if (prep_deadline_overrun() && allow_schedule_soft_exit)
      {
        prep_deadline_hit = 1;
        break;
      }
      // Holes / underfeet / light-debt idle: allow more snapshot captures.
      // Focus lit-but-dirty catch-up also needs budget — 6ms left async≈4 and
      // fd flat ~415 for the whole stop (f2_fd_golden). Cap below hole 48ms.
      // Era51 F1a: snapshot budget tracks emerge decay — was blanket 48ms.
      const double snapshot_budget =
          (visual_holes || missing_underfeet ||
           (idle_recovery && pending_focus_count > 0))
              ? std::min(StopIdleEmergeMs + 4.0, 48.0)
              : (idle_focus_dirty_debt ? 28.0 : 6.0);
      mesh_service.SetMeshSnapshotBudgetMs(snapshot_budget);
      // A29 U1: coverage backlog — give FirstMesh more snapshot ms under miss.
      if (world.GetPhysicsTelemetry().FocusMissingMesh > 0 &&
          world.GetPhysicsTelemetry().ColumnLoadedNoMeshN >= 24)
      {
        mesh_service.SetMeshSnapshotBudgetMs(std::max(snapshot_budget, 12.0));
      }
      // Healed idle (miss=0, no pending/holes): default idle emerge 60ms ate
      // wall. Keep 60 only while recovering holes/light. Sticky remesh is async
      // — do not hold the 60ms SyncRebuild band just because black_sticky>0
      // (I4e: sticky=8 kept emerge=60 and sync~35ms on classifier-calm stand).
      const bool healed_idle_emerge =
          !moving && !visual_holes && !missing_underfeet &&
          !missing_visible_mesh && pending_focus_count == 0;
      {
        constexpr double kWallEmaAlpha = 0.1;
        if (WallEmaMs <= 0.0)
        {
          WallEmaMs = last_frame_wall_ms;
        }
        else
        {
          WallEmaMs = WallEmaMs * (1.0 - kWallEmaAlpha) +
                      last_frame_wall_ms * kWallEmaAlpha;
        }
      }
      const double adaptive_moving_emerge =
          std::clamp(0.12 * WallEmaMs, 8.0, 20.0);
      // A29 U1: under FocusMissing + coverage backlog, modest emerge floor
      // (24ms regress raised holes 2→6 — keep 16).
      double moving_emerge = adaptive_moving_emerge;
      if (moving && world.GetPhysicsTelemetry().FocusMissingMesh > 0 &&
          world.GetPhysicsTelemetry().ColumnLoadedNoMeshN >= 24)
      {
        moving_emerge = std::max(moving_emerge, 16.0);
      }
      // Era51 F1a: adaptive stop-phase emerge budget with decay.
      // Industry standard (Cubyz): 12ms/frame hard cap.  Previous blanket 60ms
      // when visual_holes=1 caused stop_wall_med ~110ms.  Now: start at 20ms on
      // stop, decay toward 8ms over ~5s.  Underfeet miss keeps 28ms floor.
      if (moving)
      {
        StopIdleEmergeMs = 20.0; // reset on next stop
      }
      else
      {
        constexpr double kDecay = 0.97; // ~5s to reach 8 from 20 at 30fps
        StopIdleEmergeMs = std::max(8.0, StopIdleEmergeMs * kDecay);
        // B6: persistent stop miss must not decay emerge budget to starvation.
        if (missing_visible_mesh && MissWitnessAgeFrames > 120)
        {
          StopIdleEmergeMs = std::max(StopIdleEmergeMs, 14.0);
        }
      }
      double stop_emerge =
          healed_idle_emerge  ? (idle_focus_dirty_debt ? 28.0 : 14.0)
          : missing_underfeet ? std::max(StopIdleEmergeMs, 28.0)
                              : StopIdleEmergeMs;
      if (!moving && missing_visible_mesh && MissWitnessAgeFrames > 120)
      {
        stop_emerge =
            std::max(stop_emerge, pending_focus_count <= 2 ? 18.0 : 14.0);
      }
      // I18-P1: rim-only stand miss — cap emerge/snapshot after calm stand
      // settle.
      if (!moving && missing_visible_mesh && nearest_miss_h >= 3 &&
          !visual_holes && !missing_underfeet &&
          world.GetTimeSinceMotionSec() > 4.0)
      {
        stop_emerge = std::min(stop_emerge, 12.0);
        mesh_service.SetMeshSnapshotBudgetMs(std::min(snapshot_budget, 4.0));
      }
      mesh_service.SetMeshEmergeTotalBudgetMs(moving ? moving_emerge
                                                     : stop_emerge);
      if (moving && world.GetPhysicsTelemetry().FocusMissingMesh > 0 &&
          world.GetPhysicsTelemetry().ColumnLoadedNoMeshN >= 24)
      {
        mesh_service.SetMeshSnapshotBudgetMs(12.0);
      }
      clamp_emerge_to_phase();
      if (prep_deadline_overrun() && allow_schedule_soft_exit)
      {
        prep_deadline_hit = 1;
        break;
      }
      // Era31 I-T2: cap emerge + defer far stale remesh under ocean heal
      // pressure.
      {
        auto &phys_ocean = world.GetPhysicsTelemetryMutable();
        const bool ocean_heal = IsOceanHealPressure(
            missing_visible_mesh, phys_ocean.DarkFaceVoidNearN,
            phys_ocean.VisibleBlackFocusN);
        if (ocean_heal)
        {
          if (moving)
          {
            mesh_service.SetMeshEmergeTotalBudgetMs(
                OceanHealMeshEmergeBudgetMs());
            clamp_emerge_to_phase();
          }
          if (phys_ocean.DarkFaceVoidNearN > 200)
          {
            mesh_service.SetStarveRemeshKeepHoriz(2);
            request_drop_remesh(/*keep_h=*/2, /*keep_cy=*/2,
                                /*remesh_only=*/true,
                                /*use_preferred_cy=*/false);
          }
        }
        // Era34 P2: SoftDefer empty / holes while moving — clamp emerge + bias
        // FM.
        if (ShouldBiasFirstMeshOverRemesh(phys_ocean.SoftDeferEmptyPlaceholderN,
                                          visual_holes || missing_visible_mesh,
                                          moving) &&
            near_miss_urgent)
        {
          // Era35 P4: boost emerge budget when SoftDefer empty lag during
          // cruise.
          const double cruise_budget = CruiseCatchUpEmergeBudgetMs(
              OceanHealMeshEmergeBudgetMs(),
              phys_ocean.SoftDeferEmptyPlaceholderN, moving);
          mesh_service.SetMeshEmergeTotalBudgetMs(std::min(
              mesh_service.GetMeshEmergeTotalBudgetMs(), cruise_budget));
          clamp_emerge_to_phase();
          mesh_service.SetStarveRemeshForHoles(true);
          mesh_drain = std::max(mesh_drain, 14);
          mesh_schedule = std::max(mesh_schedule, 12);
        }
      }

      // Healthy flight with no visual holes: flush Dirty so pressure can leave
      // Red (Dirty plateaus ~700 trapped Red when exit required dirty<=500).
      // Skip while focus relight debt is high — flush starved MarkRelit
      // (pending~50).
      if (idle_recovery)
      {
        mesh_drain = std::max(mesh_drain, 14);
        mesh_schedule = std::max(mesh_schedule, 12);
      }
      // Lit-but-dirty catch-up: after light gate clears, flush focus remesh
      // hard (outside flush previously ate the budget — dirty↑ while nr plateau
      // ~40). Drop Dirty outside eye shell even when wall is hot (stop wall
      // 80–200). CheapRemesh C6 / Phase5 S3: one coalesced DropRemesh pass.
      {
        if (idle_focus_dirty_debt)
        {
          request_drop_remesh(/*keep_h=*/1, /*keep_cy=*/2,
                              /*remesh_only=*/false,
                              /*use_preferred_cy=*/true);
        }
        if (!moving && !visual_holes && !pending_near_light &&
            focus_dirty_early > 160)
        {
          request_drop_remesh(/*keep_h=*/2, /*keep_cy=*/2,
                              /*remesh_only=*/false,
                              /*use_preferred_cy=*/true);
        }
        // Idle opaque stability (manual 131234): far unlit↔lit remesh churns
        // opaque.
        if (!moving && !visual_holes && !missing_visible_mesh)
        {
          request_drop_remesh(/*keep_h=*/1, /*keep_cy=*/2,
                              /*remesh_only=*/false,
                              /*use_preferred_cy=*/true);
        }
        if (want_drop_remesh && run_schedule_heavy)
        {
          if (prep_deadline_overrun() && allow_schedule_soft_exit)
          {
            prep_deadline_hit = 1;
            break;
          }
          const auto drop_t0 = std::chrono::high_resolution_clock::now();
          const glm::ivec3 drop_center = drop_remesh_use_preferred_cy
                                             ? focus_dirty_keep
                                             : focus_ground_horiz;
          world.GetPhysicsTelemetryMutable().DirtyDropped +=
              static_cast<uint64_t>(
                  std::max(0, mesh_service.DropRemeshDirtyBeyondRadius(
                                  drop_center, drop_remesh_keep_h,
                                  drop_remesh_keep_cy, drop_remesh_only)));
          prep_drop_dirty_ms += MeshPrepElapsedMs(drop_t0);
          want_drop_remesh = false;
        }
        else if (want_drop_remesh)
        {
          // Phase 5.7R7: banked DropRemesh skipped on non-cadence cruise
          // frames.
          want_drop_remesh = false;
        }
      }
      if ((idle_remesh_debt || idle_focus_dirty_debt) && last_frame_ms <= 55.0)
      {
        mesh_service.SetStarveOutsideFocusMesh(true);
        if (!(visual_holes &&
              world.GetPhysicsTelemetry().UnfinishedVisual > 30))
        {
          mesh_service.SetStarveRemeshForHoles(false);
        }
        mesh_service.SetMaxOutsideFocusMeshPerFrame(0);
        if (idle_focus_dirty_debt)
        {
          mesh_drain = std::max(mesh_drain, last_frame_ms <= 36.0 ? 28 : 18);
          mesh_schedule =
              std::max(mesh_schedule, last_frame_ms <= 36.0 ? 18 : 12);
        }
        else
        {
          mesh_drain = std::max(mesh_drain, last_frame_ms <= 16.0 ? 16 : 12);
          mesh_schedule =
              std::max(mesh_schedule, last_frame_ms <= 16.0 ? 12 : 8);
        }
        if (prep_deadline_overrun() && allow_schedule_soft_exit)
        {
          prep_deadline_hit = 1;
          break;
        }
        world.ClearPendingLightAfterMeshCommitted(16);
      }
      UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.budget_selection");
      // Standing, no holes/pending/sticky: prefer drain over schedule so Dirty
      // shrinks without feeding remesh thrash (async pinned at max pipeline).
      if (!moving && !visual_holes && !pending_near_light &&
          black_sticky == 0 && pending_dirty > 200 && last_frame_ms <= 24.0)
      {
        mesh_schedule = std::min(mesh_schedule, 8);
        mesh_drain = std::max(mesh_drain, 14);
      }
      if (!visual_holes && !missing_underfeet && !pending_near_light &&
          pending_dirty > 200 && last_frame_ms <= 28.0)
      {
        // Moving + high Dirty without holes (manual 134418: dirty~520,
        // async~41, wall~40): drain results, do not ramp schedule (feeds remesh
        // thrash).
        if (moving && pending_dirty > 400)
        {
          mesh_drain = std::max(mesh_drain, 20);
          mesh_schedule = std::min(mesh_schedule, 8);
        }
        else if (moving)
        {
          mesh_drain = std::max(mesh_drain, 16);
          mesh_schedule = std::max(mesh_schedule, 16);
        }
        else
        {
          // Standing: drain Completed only — schedule=22 latched async=42
          // forever.
          mesh_drain = std::max(mesh_drain, 24);
          const auto &telem = world.GetPhysicsTelemetry();
          const bool consume_mode =
              IsTicketedVbConsumeMode(telem.VisibleBlackNoTicketN,
                                      telem.VisibleBlackFocusN,
                                      telem.VisibleBlackStalledN,
                                      /*moving=*/false) ||
              ShouldConsumeUnlitTicketedVbStand(
                  false, telem.VisibleBlackFocusN, telem.VisibleBlackNoTicketN,
                  static_cast<int>(telem.ChunkMeshedUnlitHidden),
                  telem.PendingLightFocus);
          const bool prioritize_drain =
              ShouldPrioritizeMeshDrainForTicketedConsume(
                  consume_mode, telem.MarkRelitScheduleN,
                  telem.VisibleBlackStalledN);
          const bool prioritize_schedule =
              ShouldPrioritizeMeshScheduleForTicketedConsume(
                  consume_mode, telem.VisibleBlackFocusN,
                  telem.VisibleBlackStalledN, telem.MarkRelitScheduleN,
                  telem.VisibleBlackNoTicketN, /*moving=*/false);
          if (prioritize_drain)
          {
            mesh_drain = std::max(mesh_drain, 16);
            mesh_schedule = std::min(mesh_schedule, mesh_drain);
          }
          else if (prioritize_schedule && telem.RelightApplyNPrev >= 2)
          {
            mesh_schedule = std::max(mesh_schedule, mesh_drain);
          }
          else
          {
            mesh_schedule = std::min(mesh_schedule, 4);
          }
        }
      }
      if (!moving && !visual_holes && !pending_near_light &&
          pending_dirty > 400 && last_frame_ms <= 20.0)
      {
        mesh_drain = std::max(mesh_drain, 24);
        mesh_schedule = std::max(mesh_schedule, 24);
      }

      // Teleport / cruise landing: one-shot focus remesh boost when entering
      // idle with lit-but-dirty debt (F2), without Recover MarkDirty flood.
      {
        bool &was_moving = RuntimeState_.WasMoving;
        if (!moving && was_moving && focus_dirty_early > 200 &&
            pending_focus_count == 0 && !missing_visible_mesh &&
            last_frame_ms <= 28.0)
        {
          mesh_service.SetStarveOutsideFocusMesh(true);
          mesh_drain = std::max(mesh_drain, 28);
          mesh_schedule = std::max(mesh_schedule, 22);
        }
        was_moving = moving;
      }

      if (moving && near_mesh_backlog)
      {
        // Cap fly drain hard — 24–28 collapsed FPS (~3) while Dirty stayed
        // >1000. Prefer steady 12–16 so mesh/scene can breathe; idle still
        // flushes harder.
        if (pending_dirty > 48 || pending_async > 16)
        {
          mesh_drain = std::max(mesh_drain, moving_fast ? 16 : 14);
          mesh_schedule = std::max(mesh_schedule, moving_fast ? 14 : 12);
        }
        else if (pending_dirty > 16 || pending_async > 8)
        {
          mesh_drain = std::max(mesh_drain, 12);
          mesh_schedule = std::max(mesh_schedule, 12);
        }
      }
      // Gpu packed defer: async telemetry stays low while GPU extract queues
      // build. Feed async harder so unfinished_visual / not_render_ready can
      // clear.
      if ((visual_holes || missing_visible_mesh) && pending_async_early < 8)
      {
        // Era51 F1v: Stop-phase with visual_holes is a "persistent hole heal"
        // regime; don't blindly raise drain/schedule to 16 (it inflates wall).
        // Tie drain/schedule cap to the same stop-phase budget decay.
        const int stop_cap =
            std::clamp(static_cast<int>(StopIdleEmergeMs * 0.5), 6, 10);
        const int gpu_cap = moving ? 12 : stop_cap;
        if (moving)
        {
          mesh_schedule = std::max(mesh_schedule, gpu_cap);
          mesh_drain = std::max(mesh_drain, gpu_cap);
        }
        else
        {
          mesh_schedule = std::min(mesh_schedule, gpu_cap);
          mesh_drain = std::min(mesh_drain, gpu_cap);
        }
      }
      // F2(B): targeted drain/schedule boost only for proven stuck focus-miss.
      // Keep it wall-aware so we do not inflate already-hot stop frames.
      if (!moving && missing_visible_mesh && MissWitnessAgeFrames > 150)
      {
        const int stuck_drain = last_frame_ms <= 90.0 ? 16 : 12;
        const int stuck_schedule = last_frame_ms <= 90.0 ? 12 : 8;
        mesh_drain = std::max(mesh_drain, stuck_drain);
        mesh_schedule = std::max(mesh_schedule, stuck_schedule);
      }
      // F2(B2): stop-tail stuck miss escalation.
      // When miss persists deep into stop (not early settle window), boost
      // drain/schedule harder to finish missing-column emergence by tail.
      const bool stop_tail_stuck =
          !moving && missing_visible_mesh && MissWitnessAgeFrames > 240 &&
          world.GetTimeSinceMotionSec() > 4.0 && pending_focus_count <= 2;
      if (stop_tail_stuck)
      {
        mesh_service.SetStarveOutsideFocusMesh(true);
        const int tail_drain = last_frame_ms <= 90.0 ? 20 : 14;
        const int tail_schedule = last_frame_ms <= 90.0 ? 16 : 10;
        mesh_drain = std::max(mesh_drain, tail_drain);
        mesh_schedule = std::max(mesh_schedule, tail_schedule);
      }
    } while (0);
  } // else !shed_schedule_policy
  prep_schedule_policy_ms = MeshPrepElapsedMs(schedule_policy_t0);
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.final_drain");
  // Phase5 S3: single DrainIdle before admission.
  flush_drain_idle();
  // Early pending_gpu read — MeshWorkAdmission for producers; Finalize after
  // drain-first consume so schedule sees post-Finish pending (F0).
  {
    const int sync_r = SyncFocusRingRadiusUnderDebt(
        focus_radius, world.GetPhysicsTelemetry().IngressDebtLevel,
        world.GetPhysicsTelemetry().PhaseBudgetOver != 0, nearest_miss_h,
        missing_underfeet, world.GetPhysicsTelemetry().NearMeshRepairPressure != 0);
    const auto sync_t0 = std::chrono::high_resolution_clock::now();
    world.GetColumnFlowExecutor().SyncFocusRingColumnJobStages(
        world, focus_ground_horiz, sync_r);
    prep_sync_focus_ring_ms = MeshPrepElapsedMs(sync_t0);
  }
  size_t pending_gpu_n = mesh_service.GetPendingGpuAppliesCount();
  {
    const auto admission_t0 = std::chrono::high_resolution_clock::now();
    MeshWorkAdmissionInput ain{};
    ain.pending_gpu = pending_gpu_n;
    ain.pending_gpu_queued = mesh_service.GetPendingGpuQueuedCount();
    ain.pending_gpu_kicked = mesh_service.GetPendingGpuKickedCount();
    ain.visual_holes = visual_holes || missing_visible_mesh ||
                       world.GetPhysicsTelemetry().FocusMissingMesh > 0;
    ain.rim_hole_pressure = world.GetPhysicsTelemetry().RimHolePressure > 0;
    ain.missing_underfeet = missing_underfeet;
    ain.moving = moving;
    ain.pending_light_near = pending_focus_count;
    ain.unfinished_visual = world.GetPhysicsTelemetry().UnfinishedVisual;
    ain.prev_mode = static_cast<uint8_t>(LastBudget.AdmissionMode);
    ain.dual_lane_rr_token = DualLaneRrToken_;
    ain.ring_depth = UGpuMeshPipeline::kReadbackRing;
    // Era20: miss cy/horiz into early admit (was Finalize-only) so SoftDefer/
    // PreferKick see FirstMesh class for 214034 cy=3/mh=4 witnesses.
    ain.nearest_miss_horiz = world.GetPhysicsTelemetry().MissHoriz;
    ain.nearest_miss_cy = world.GetPhysicsTelemetry().MissCy;
    ain.enter_lit_gate = world.IsEnterLitGateActive();
    ain.remesh_queue_n = mesh_service.GetLastDirtyRemeshN();
    ain.dirty_fm_n = std::max(mesh_service.GetLastDirtyFmN(),
                              mesh_service.GetLiveDirtyFirstMeshCount());
    if (world.GetPhysicsTelemetry().FmDirtyEnqueueN > 0 &&
        !world.IsEnterLitGateActive())
    {
      ain.dirty_fm_n =
          std::max(ain.dirty_fm_n, world.GetPhysicsTelemetry().FmDirtyEnqueueN);
    }
    ain.mesh_schedule_ok_n = mesh_service.GetLastMeshDirtyScheduleOkN();
    ain.no_mesh_n = ain.unfinished_visual;
    ain.column_loaded_no_mesh_n =
        world.GetPhysicsTelemetry().ColumnLoadedNoMeshN;
    ain.dark_face_stale_near_n = world.GetPhysicsTelemetry().DarkFaceStaleNearN;
    ain.visible_black_fully_dark_repair_n =
        world.GetPhysicsTelemetry().VisibleBlackFullyDarkRepairN;
    ain.visible_black_focus_n = world.GetPhysicsTelemetry().VisibleBlackFocusN;
    ain.visible_black_no_ticket_n =
        world.GetPhysicsTelemetry().VisibleBlackNoTicketN;
    ain.visible_black_stalled_n =
        world.GetPhysicsTelemetry().VisibleBlackStalledN;
    ain.miss_witness_age_frames = MissWitnessAgeFrames;
    ain.softdefer_empty_owned_n =
        world.GetPhysicsTelemetry().SoftDeferEmptyOwnedN;
    ain.post_load_ring_not_ready =
        world.GetPhysicsTelemetry().PostLoadRingNotReady;
    ain.empty_backlog_n = EmptyBacklogN(world.GetPhysicsTelemetry());
    {
      const uint64_t dropped_now = world.GetPhysicsTelemetry().DirtyDropped;
      ain.dirty_dropped_recent = static_cast<int>(std::min<uint64_t>(
          100000ull, dropped_now - LastDirtyDroppedForAdmit_));
      // Watermark advances at finalize only.
    }
    if (have_nearest_missing)
    {
      ain.nearest_miss_horiz =
          std::max(ChunkRepairAxisDistance(nearest_missing_hole.x, focus_ground_horiz.x),
                   ChunkRepairAxisDistance(nearest_missing_hole.z, focus_ground_horiz.z));
      ain.nearest_miss_cy = nearest_missing_hole.y;
    }
    {
      MeshWorkAdmission early_adm = ComputeMeshWorkAdmission(ain, AdmissionState_);
      const auto &tune = URuntimeTuning::Get();
      const auto &pt = world.GetPhysicsTelemetry();
      RemeshAdmitBackpressureInput bin{};
      bin.stream_pressure = pt.StreamPressure;
      bin.fifo_n = pt.RelightFifoN;
      bin.dirty_n = static_cast<int>(pending_dirty_early);
      bin.relight_fifo_soft_cap = tune.RelightFifoSoftCap;
      bin.dirty_thrash_soft_cap = tune.DirtyThrashSoftCap;
      bin.fifo_admit_frac = tune.RelightFifoAdmitFrac;
      bin.admit_cap_red = tune.DirtyAdmitCapRed;
      bin.admit_cap_yellow = tune.DirtyAdmitCapYellow;
      bin.miss_active =
          visual_holes || missing_visible_mesh || missing_underfeet;
      bin.remesh_queue_n = mesh_service.GetLastDirtyRemeshN();
      bin.protect_lit_settle_remesh = early_adm.protect_lit_settle_remesh;
      ApplyRemeshAdmitBackpressure(early_adm, bin);
      if (!moving && pt.VisibleBlackNoTicketN > 0 &&
          pt.VisibleBlackFocusN >= 15)
      {
        early_adm.remesh_schedule = std::min(early_adm.remesh_schedule, 1);
      }
      DualLaneRrToken_ = early_adm.dual_lane_rr_token_next;
      mesh_service.SetMeshWorkAdmission(early_adm);
    }
    prep_admission_ms = MeshPrepElapsedMs(admission_t0);
  }
  const auto post_admit_drain_t0 = std::chrono::high_resolution_clock::now();
  if (focus_not_render_ready > 12 && pending_async_early < 10)
  {
    mesh_schedule = std::max(mesh_schedule, 14);
    mesh_drain = std::max(mesh_drain, 14);
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.async_schedule");
  // TD-ARCH-027: FOV unfinished → async throughput floor (not schedule cap).
  // Cap Immediate/sync elsewhere; workers need schedule headroom when Dirty
  // high.
  if ((visual_holes || focus_not_render_ready > 0 ||
       world.GetPhysicsTelemetry().UnfinishedVisual > 0) &&
      pending_async_early < 8)
  {
    mesh_schedule = std::max(mesh_schedule, moving ? 12 : 16);
    mesh_drain = std::max(mesh_drain, moving ? 14 : 18);
  }

  // Standing still with backlog: prioritize drain/complete over new commits so
  // FPS can recover (dirty outside focus used to never clear).
  const bool idle_light_debt_only =
      !moving && pending_near_light && !visual_holes && black_sticky == 0;
  if (!moving && pending_dirty > 32 && !idle_light_debt_only)
  {
    mesh_drain = std::max(mesh_drain, 20);
    mesh_schedule = std::max(mesh_schedule, 12);
  }
  else if (!moving && pending_dirty > 8 && !idle_light_debt_only)
  {
    mesh_drain = std::max(mesh_drain, 16);
    mesh_schedule = std::max(mesh_schedule, 10);
  }
  if (idle_light_debt_only)
  {
    mesh_service.SetStarveOutsideFocusMesh(true);
    mesh_service.SetStarveRemeshForHoles(false);
    mesh_drain = std::min(mesh_drain, last_frame_ms <= 16.0 ? 10 : 6);
    mesh_schedule = std::min(mesh_schedule, 8);
    int &idle_pending_promote_cd = RuntimeState_.IdlePendingPromoteCd;
    int &idle_pending_sync_cd = RuntimeState_.IdlePendingSyncCd;
    if (idle_pending_promote_cd <= 0 && last_frame_ms <= 20.0 &&
        pending_focus_count > 0)
    {
      const bool stop_window = world.GetTimeSinceMotionSec() > 0.0 &&
                               world.GetTimeSinceMotionSec() <= 8.0;
      const int budget = stop_window ? (pending_focus_count > 8 ? 10 : 8)
                                     : (pending_focus_count > 20 ? 6 : 4);
      request_drain_idle(budget, /*allow_sync=*/false);
      const int promoted = budget;
      idle_pending_promote_cd = promoted > 0 ? (stop_window ? 1 : 2) : 6;
    }
    else if (idle_pending_promote_cd > 0)
    {
      --idle_pending_promote_cd;
    }
    if (idle_pending_sync_cd <= 0 && pending_focus_count >= 2 &&
        pending_focus_count <= 5 && black_sticky == 0 && last_frame_ms <= 16.0)
    {
      // Formerly sync RelightTerrainColumn; with AsyncRelight → FIFO only.
      request_drain_idle(/*budget=*/1, /*allow_sync=*/true);
      const int synced = 1;
      idle_pending_sync_cd = synced > 0 ? 60 : 90;
    }
    else if (idle_pending_sync_cd > 0)
    {
      --idle_pending_sync_cd;
    }
  }
  // Era31 I-T1: ocean void heal moving drain floor (even without miss).
  // Era36 B3: land cruise pending-light drain while moving (not ocean-only).
  {
    const int void_n = world.GetPhysicsTelemetry().DarkFaceVoidNearN;
    const int vb_n = world.GetPhysicsTelemetry().VisibleBlackFocusN;
    const bool ocean_heal =
        IsOceanHealPressure(missing_visible_mesh, void_n, vb_n);
    if (moving && ocean_heal)
    {
      int &ocean_void_drain_cd = RuntimeState_.OceanVoidDrainCd;
      if (ocean_void_drain_cd <= 0)
      {
        const int floor =
            OceanHealMovingRelightDrainFloor(ocean_heal, moving, void_n);
        if (floor > 0)
        {
          request_drain_idle(floor, /*allow_sync=*/false);
        }
        ocean_void_drain_cd = 1;
      }
      else
      {
        --ocean_void_drain_cd;
      }
    }
    else if (moving)
    {
      int &land_pending_drain_cd = RuntimeState_.LandPendingDrainCd;
      if (land_pending_drain_cd <= 0)
      {
        const int floor =
            LandMovingRelightDrainFloor(moving, pending_focus_count);
        if (floor > 0)
        {
          request_drain_idle(floor, /*allow_sync=*/false);
        }
        land_pending_drain_cd = 1;
      }
      else
      {
        --land_pending_drain_cd;
      }
    }
  }

  if (world.GetPlayerRelightMeshBurstFrames() > 0)
  {
    mesh_drain = std::max(mesh_drain, 24);
    mesh_schedule = std::max(mesh_schedule, 24);
  }
  if (world.GetEnterGameMeshBurstFrames() > 0)
  {
    mesh_drain = std::max(mesh_drain, 20);
    mesh_schedule = std::max(mesh_schedule, 16);
    if (missing_visible_mesh && world.GetPhysicsTelemetry().MissHoriz <= 1)
    {
      mesh_drain = std::max(mesh_drain, 28);
      mesh_schedule = std::max(mesh_schedule, 24);
    }
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.near_dirty_work");
  // TD-ARCH-021: catch-up while visual ring unfinished — include enter fly.
  if (world.NeedsSpawnRingCatchUp())
  {
    mesh_drain = std::max(mesh_drain, moving ? 20 : 28);
    mesh_schedule = std::max(mesh_schedule, moving ? 16 : 24);
    if (missing_visible_mesh && world.GetPhysicsTelemetry().MissHoriz <= 1)
    {
      mesh_drain = std::max(mesh_drain, moving ? 24 : 28);
      mesh_schedule = std::max(mesh_schedule, moving ? 20 : 24);
    }
    // Hide⇒Ticket drain: sticky/stale-dark unfinished needs SyncIdle, not only
    // Dirty schedule (async can sit on remesh while draw_ok stays false).
    auto &exec = world.GetColumnFlowExecutor();
    Direct::Submit(Direct::Single, exec, world, glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z),
                 ColumnWorkKind::FirstMesh, 80);
    // Audit16 R1: also ticket SoftDefer empty-stuck witness so rim holes get
    // a FirstMesh column job when focus xz already has mesh.
    const auto &pt_cu = world.GetPhysicsTelemetry();
    if (pt_cu.SoftDeferEmptyStuckN > 0 &&
        (pt_cu.SoftDeferEmptyStuckCx != focus_ground_horiz.x ||
         pt_cu.SoftDeferEmptyStuckCz != focus_ground_horiz.z))
    {
      Direct::Submit(Direct::Single, exec, world,
          glm::ivec2(pt_cu.SoftDeferEmptyStuckCx, pt_cu.SoftDeferEmptyStuckCz),
          ColumnWorkKind::FirstMesh, 85);
    }
    note_column_flow_drain(4, 4);
    // ColPipe P1: no RemeshSeam on spawn catch-up (FirstMesh owns hole).
  }

  // Near dirty must keep MeshAsync draining even under hitch frames.
  if (near_mesh_backlog)
  {
    mesh_drain = std::max(mesh_drain, 12);
    mesh_schedule = std::max(mesh_schedule, 12);
  }

  // Awaiting first light / missing mesh under feet only — modest boost.
  if (underfeet_need)
  {
    mesh_drain = std::max(mesh_drain, 20);
    mesh_schedule = std::max(mesh_schedule, 16);
  }
  else if (pending_near_light || near_focus_holes)
  {
    mesh_drain = std::max(mesh_drain, 16);
    mesh_schedule = std::max(mesh_schedule, 16);
  }
  if (visual_holes)
  {
    // Holes with idle async (~2) means schedule was too timid — fill missing.
    mesh_drain = std::max(mesh_drain, moving ? 18 : 24);
    mesh_schedule = std::max(mesh_schedule, moving ? 16 : 24);
    // Cold SoftDefer pool: push schedule so underfeet/first-mesh can enter
    // Dirty after promote (manual 190126: async_med≈1, holes_rate≈0.68).
    if (moving && pending_async < 4)
    {
      mesh_schedule = std::max(mesh_schedule, 20);
      mesh_drain = std::max(mesh_drain, 22);
    }
  }
  // Frontier promote: WorldStreaming FocusIngress + ColumnFlowExecutor
  // PromoteRelight (not a second promote hook here — double-promote hung edge).

  // Floor drain by Dirty backlog so hitch frames do not starve MeshAsync.
  // Cap schedule aggressiveness when underfeet is already OK — flooding
  // schedule while Dirty is high only burns CPU on far-within-focus remesh.
  if (pending_dirty > 0)
  {
    const int dirty_floor =
        std::min(underfeet_need ? 24 : 16,
                 std::max(1, static_cast<int>(pending_dirty) / 4));
    mesh_drain = std::max(mesh_drain, dirty_floor);
    if (last_frame_ms > 24.0 && !underfeet_need && !missing_visible_mesh &&
        !pending_near_light)
    {
      mesh_drain = std::max(mesh_drain, 8);
      mesh_schedule = std::min(mesh_schedule, 4);
    }
    else if (underfeet_need)
    {
      // High drain to finish in-flight underfeet; do not ramp schedule off
      // global Dirty — that re-fed far overflow before feet were visible.
      mesh_schedule = std::max(mesh_schedule, missing_underfeet ? 8 : 12);
    }
    else
    {
      // No underfeet hole: drain results, but do not ramp schedule with Dirty.
      mesh_schedule = std::max(mesh_schedule, std::min(dirty_floor, 12));
    }
  }

  // Hitch: cap *schedule* (snapshot cost). Keep drain higher when holes so
  // completed async frees pipeline slots for reserved focus-missing work.
  // Lit-but-dirty catch-up must not be killed by soft hitch (wall~50–60 from
  // mesh itself) — that left async≈4 and focus_dirty flat at ~420.
  if (last_frame_ms > 24.0)
  {
    if (idle_remesh_debt || idle_focus_dirty_debt)
    {
      const bool heavy_dirty = focus_dirty_early > 280;
      mesh_schedule = std::min(
          mesh_schedule, last_frame_ms > 40.0 ? 14 : (heavy_dirty ? 24 : 20));
      mesh_drain = std::min(
          mesh_drain, last_frame_ms > 40.0 ? 18 : (heavy_dirty ? 36 : 28));
    }
    else
    {
      mesh_schedule =
          std::min(mesh_schedule, visual_holes || missing_underfeet ? 10 : 8);
      mesh_drain =
          std::min(mesh_drain, visual_holes || missing_underfeet ? 20 : 10);
    }
  }
  else if (last_frame_ms > 16.0)
  {
    if (idle_remesh_debt || idle_focus_dirty_debt)
    {
      const bool heavy_dirty = focus_dirty_early > 280;
      mesh_schedule = std::min(mesh_schedule, heavy_dirty ? 26 : 22);
      mesh_drain = std::min(mesh_drain, heavy_dirty ? 36 : 28);
    }
    else
    {
      mesh_schedule = std::min(mesh_schedule, 12);
      mesh_drain =
          std::min(mesh_drain, visual_holes || missing_underfeet ? 16 : 12);
    }
  }

  // Flight FPS guard: clamp schedule while moving; drain may stay higher so
  // MeshAsync does not sit at pipeline depth while focus is missing mesh.
  // Exception: Dirty flush with no visual holes may exceed fly_cap.
  // Phase B: baselines from RuntimeTuning (then StreamingPressure fly_cap).
  if (moving && (visual_holes || missing_underfeet || pending_dirty <= 400))
  {
    const URuntimeTuning &fly_tune = URuntimeTuning::Get();
    int fly_cap =
        last_frame_ms > static_cast<double>(fly_tune.MeshFlyWallHotMs)
            ? fly_tune.MeshFlyCapWallHot
            : (last_frame_ms > static_cast<double>(fly_tune.MeshFlyWallMidMs)
                   ? fly_tune.MeshFlyCapWallMid
                   : fly_tune.MeshFlyCapWallOk);
    if (visual_holes || missing_underfeet)
    {
      fly_cap = std::max(fly_cap, last_frame_ms > static_cast<double>(
                                                      fly_tune.MeshFlyWallHotMs)
                                      ? fly_tune.MeshFlyCapHolesHot
                                      : fly_tune.MeshFlyCapHolesOk);
    }
    fly_cap = ApplyPressureCap(fly_cap, pressure.mesh_fly_cap);
    mesh_schedule = std::min(mesh_schedule, fly_cap);
    if (visual_holes || missing_underfeet)
    {
      mesh_drain = std::min(mesh_drain, std::max(fly_cap, 18));
    }
    else
    {
      mesh_drain = std::min(mesh_drain, fly_cap);
    }
  }
  // Idle healthy holes: drain/schedule hard so focus Dirty can clear without
  // Recover flooding (CancelAsync+recover16 caused Dirty~1400 / emerge spikes).
  else if ((near_focus_holes || underfeet_need) && last_frame_ms <= 20.0)
  {
    mesh_drain = std::max(mesh_drain, 24);
    mesh_schedule = std::max(mesh_schedule, 20);
  }

  // Already-meshed focus columns with sky=0 never remesh unless relight is
  // re-queued (stuck black after premature light=0 mesh). Also: pending+sky
  // (neighbor lit) and missing GreedyCache after gate clear.
  {
    const int pending_light_n =
        static_cast<int>(world.GetPendingLightBeforeMeshCount());
    int recover_n = moving ? 3 : 6;
    if (missing_underfeet || pending_underfeet)
    {
      recover_n = moving ? 6 : 10;
    }
    else if (pending_near_light || missing_visible_mesh)
    {
      recover_n = moving ? 4 : 6;
    }
    // pending_light>~15 kept holes=1 forever — flush the focus gate harder,
    // but not when Dirty/async already can't drain (Recover→Dirty spiral).
    if (pending_light_n > 15)
    {
      const int boost = (pending_dirty > 400 || pending_async > 24)
                            ? (moving ? 6 : 8)
                            : (moving ? 10 : 12);
      recover_n = std::max(recover_n, boost);
    }
    // Focus still awaiting first light: prefer enqueue/LitReady over mesh
    // flood.
    const int pending_focus_n =
        world.CountPendingLightBeforeMeshNear(focus_ground_horiz, focus_radius);
    if (pending_focus_n > 8)
    {
      recover_n = std::max(recover_n, moving ? 8 : 12);
    }
    // Saturated mesh pool: prefer drain over new Recover Dirty — but never
    // starve focus pending-light enqueue when the gate is the hole signal.
    if (pending_async > 24 && pending_dirty > 400 && pending_focus_n <= 8)
    {
      recover_n = std::min(recover_n, moving ? 2 : 3);
    }
    recover_n = ApplyPressureCap(recover_n, pressure.recover_n_cap);
    if (idle_recovery)
    {
      recover_n = std::max(recover_n, async_saturated_idle ? 10 : 6);
    }
    recover_n += URuntimeTuning::Get().RecoverNBoost;
    recover_n = std::max(0, recover_n);
    // Event-driven remesh is MarkRelit; Recover is a low-frequency watchdog.
    // Do NOT run every frame on visual_holes — that flooded Dirty (~600+) and
    // starved async drain (mesh_async stuck at 42 with holes).
    int &recover_watchdog_frames = RuntimeState_.RecoverWatchdogFrames;
    ++recover_watchdog_frames;
    const bool recover_now =
        recover_watchdog_frames >= 8 ||
        ((visual_holes || missing_underfeet) && recover_watchdog_frames >= 4) ||
        (pending_near_light && pending_focus_n > 12 &&
         recover_watchdog_frames >= 4) ||
        (black_sticky > 0 && !moving &&
         recover_watchdog_frames >= RecoverWatchdogFramesForDarkNear(false)) ||
        (!moving && pending_focus_n > 15 && recover_watchdog_frames >= 2) ||
        (world.GetPhysicsTelemetry().DarkFaceNearN > 500 &&
         recover_watchdog_frames >= RecoverWatchdogFramesForDarkNear(moving)) ||
        // Era16: ticket orphans; Era17: also while VisibleBlackFocusN>0
        // (heal-until). Idle: slower cadence — VB=81 stick forever otherwise
        // (manual 160656).
        ((world.GetPhysicsTelemetry().VisibleBlackNoTicketN > 0 ||
          world.GetPhysicsTelemetry().VisibleBlackFocusN > 0) &&
         recover_watchdog_frames >= (moving ? 4 : 30));
    const double running_prep_ms = MeshPrepElapsedMs(emerge_t0);
    // R4.1: ShedFar-only prep skip (ShedRim protect ring must keep heal).
    const bool shed_far_now = world.GetPhysicsTelemetry().IngressDebtLevel ==
                              static_cast<int>(IngressDebtLevel::ShedFar);
    prep_over_budget = moving && running_prep_ms > 14.0;
    const bool prep_shed_skip =
        shed_far_now && running_prep_ms > 12.0 && nearest_miss_h >= 3 &&
        !missing_underfeet && !pending_underfeet &&
        !(missing_visible_mesh ||
          world.GetPhysicsTelemetry().FocusMissingMesh > 0) &&
        !visual_holes;
    prep_post_admit_drain_ms = MeshPrepElapsedMs(post_admit_drain_t0);
    const auto recover_t0 = std::chrono::high_resolution_clock::now();
    if (!note_prep_deadline_skip() && !prep_shed_skip && recover_now &&
        recover_n > 0)
    {
      auto &exec = world.GetColumnFlowExecutor();
      int admit_n =
          (!moving && missing_visible_mesh && !idle_remesh_debt) ? 1
          : (!moving && pending_near_light && !idle_remesh_debt)
              ? 1
              : ((moving && (visual_holes || missing_visible_mesh)) ? 1 : 0);
      if (moving && pending_dirty > 100 && pending_async < 6)
      {
        admit_n = std::max(admit_n, 4);
      }
      // FOV unfinished: always admit FirstMesh (manual_1940 underfeet lag).
      if (visual_holes || missing_underfeet || focus_not_render_ready > 0)
      {
        admit_n = std::max(admit_n, moving ? 3 : 2);
      }
      if (prep_over_budget)
      {
        admit_n = std::min(admit_n, 1);
        recover_n = 0;
      }
      if (ColumnFrameObservation::Path())
        ColumnFrameObservation::Read(world, ColumnFrameObservation::Recovery, recover_n, admit_n, world.DeferredRelightRetries.FrontJobId());
      exec.TickDerived(world, focus_ground_horiz, focus_radius, moving,
                       missing_visible_mesh, visual_holes, idle_remesh_debt,
                       idle_focus_dirty_debt, pending_focus_n, recover_n,
                       admit_n, last_frame_ms, pending_async, prep_over_budget);
      if (!idle_remesh_debt && !idle_focus_dirty_debt)
      {
        const int pending_dark_preview =
            world.CountPendingDarkFocusMeshes(focus_ground, focus_radius);
        const bool urgent_dark_pending =
            pending_focus_n > 0 &&
            world.GetPhysicsTelemetry().DarkFaceNearN > 500;
        const glm::ivec2 focus_xz(focus_ground_horiz.x, focus_ground_horiz.z);
        const bool already_owns_light =
            world.IsPendingLightBeforeMesh(focus_xz) ||
            exec.Scheduler().Contains(focus_xz,
                                      ColumnWorkKind::RelightThenMesh) ||
            exec.Scheduler().Contains(focus_xz, ColumnWorkKind::PromoteRelight);
        if (ShouldEnqueueUrgentDarkRelight(pending_dark_preview > 0,
                                           urgent_dark_pending,
                                           already_owns_light))
        {
          // Must stay below FirstMesh (100+admit). recover_n+100 starved rim
          // admit (land-cruise miss_stuck 6–12s).
          const int relight_prio =
              missing_visible_mesh ? 55 : (recover_n + 100);
          Direct::Submit(Direct::Single, exec, world, focus_xz, ColumnWorkKind::RelightThenMesh, relight_prio);
        }
      }
      // Era19: hitch drain via FrameStreamingBudget — FirstMesh/no_ticket only
      // under miss_first (no VB Capture/Relight storm on hot wall).
      const bool hitch_drain = last_frame_ms > 40.0;
      int drain_n = EvaluateMissFirstDrainN(
          recover_n, missing_visible_mesh,
          world.GetPhysicsTelemetry().VisibleBlackNoTicketN > 0,
          world.GetPhysicsTelemetry().VisibleBlackFocusN > 0, hitch_drain,
          moving, URuntimeTuning::Get().MissFirstFrameBudget);
      note_column_flow_drain(drain_n, 1);
      // ColPipe P1: kill recover RemeshSeam storm (DarkFaceNearN forever).
      // Dark debt → RelightThenMesh only when not already owned (above).
      recover_watchdog_frames = 0;
    }
    prep_recover_ms = MeshPrepElapsedMs(recover_t0);
  }

  const auto hole_force_t0 = std::chrono::high_resolution_clock::now();
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.sync_hole_fill");
  // Sync-rebuild missing solid slices: underfeet always; idle focus holes too.
  // Hitch must NOT disable focus hole sync — last_frame_ms>20 used to skip the
  // whole ring while visual_holes=1 for the entire stop.
  // Hard Immediate budget (manual spike: mesh_emerge≈RebuildChunkImmediate).
  // One greedy column can still overrun the budget once started — while moving
  // never call Immediate (Dirty→async only). Idle keeps bounded Immediate.
  // Immediate stats already reset at TickMeshEmerge entry.
  // Phase B: budgets from RuntimeTuning (streaming_tune.json overlay).
  const auto immediate_budget_t0 = std::chrono::high_resolution_clock::now();
  const URuntimeTuning &imm_tune = URuntimeTuning::Get();
  // Era51 F1b: tighter Immediate cap on stop-phase (was 3/5ms → accum 44ms).
  // On stop: cap per-frame at 2ms so period total stays < 20ms at ~15fps.
  const double hard_immediate_ms =
      !moving ? 2.0
      : last_frame_ms > static_cast<double>(imm_tune.ImmediateHotWallMs)
          ? static_cast<double>(imm_tune.ImmediateBudgetHotMs)
          : static_cast<double>(imm_tune.ImmediateBudgetOkMs);
  auto immediate_ms_used = [&]() -> double
  {
    return std::chrono::duration<double, std::milli>(
               std::chrono::high_resolution_clock::now() - immediate_budget_t0)
        .count();
  };
  auto immediate_budget_ok = [&]() -> bool
  { return !moving && immediate_ms_used() < hard_immediate_ms; };
  // Underfeet Immediate: idle only; ≤1–2/frame + cooldown.
  int &underfeet_immediate_cd = RuntimeState_.UnderfeetImmediateCd;
  if (underfeet_immediate_cd > 0)
  {
    --underfeet_immediate_cd;
  }
  int underfeet_immediate_this_frame = 0;
  const int kMaxUnderfeetImmediate = last_frame_ms > 20.0 ? 1 : 2;

  // Cold SoftDefer hole: promote into FIFO only. Never DrainRelightQueues from
  // MeshEmerge while moving — even 1× sync RelightTerrainColumn is 1–4s
  // (manual 194645: prep≈relight_drain 3–4s with drain_n=1). Streaming owns
  // paced DrainRelightQueues (async enqueue when AsyncRelight is on).
  {
    const FocusIngressDecision cold = EvaluateFocusIngress(FocusIngressInput{
        moving, missing_visible_mesh, pending_focus_count, pending_async,
        last_frame_ms, world.GetPhysicsTelemetry().UnfinishedVisual,
        world.GetPhysicsTelemetry().DarkFaceStaleNearN,
        world.GetPhysicsTelemetry().SoftDeferEmptyPlaceholderN,
        world.GetPhysicsTelemetry().DarkFaceVoidNearN});
    if (cold.active && cold.promote_once &&
        (pending_focus_count > 0 || missing_visible_mesh))
    {
      auto &exec = world.GetColumnFlowExecutor();
      exec.RequestPromoteRelight(
          glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z), 40);
      if (cold.first_mesh_admit > 0)
      {
        Direct::Submit(Direct::Single, exec, world, glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z),
                     ColumnWorkKind::FirstMesh, 80);
      }
    }
    else if (!moving && missing_visible_mesh && pending_focus_count > 0 &&
             last_frame_ms <= 20.0)
    {
      auto &exec = world.GetColumnFlowExecutor();
      exec.RequestPromoteRelight(
          glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z), 40);
      Direct::Submit(Direct::Single, exec, world, glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z),
                   ColumnWorkKind::FirstMesh, 60);
    }
    else if (!moving && (missing_visible_mesh || focus_not_render_ready > 0) &&
             last_frame_ms <= 28.0)
    {
      auto &exec = world.GetColumnFlowExecutor();
      exec.RequestPromoteRelight(
          glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z), 40);
      // Era22: do not RemeshSeam the player column for black_sticky ring debt —
      // that remeshed underfeet forever (manual 172208). Sticky drain +
      // SyncIdle own sticky columns.
      if (missing_visible_mesh)
      {
        const int sticky_sync =
            std::clamp(4 + (focus_not_render_ready > 16 ? 4 : 0), 4, 12);
        Direct::Submit(Direct::Single, exec, world, glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z),
                     ColumnWorkKind::FirstMesh, 40);
        note_column_flow_drain(sticky_sync, 1);
      }
    }
  }

  const bool idle_focus_sync =
      !moving &&
      (missing_visible_mesh || black_sticky > 0 || focus_not_render_ready > 0 ||
       (last_frame_ms <= 20.0 && pending_focus_count > 8));
  // Moving: skip full Immediate ring (MarkDirty flood). Underfeet r≤1 may
  // still Immediate when async is cold (Phase B sticky-miss fix).
  if (moving && (underfeet_need || missing_visible_mesh))
  {
    glm::ivec3 hole{};
    const int mark_r = underfeet_need ? 1 : focus_radius;
    bool have_hole = false;
    if (have_nearest_missing)
    {
      const int64_t nh = std::max(ChunkRepairAxisDistance(nearest_missing_hole.x, focus_ground_horiz.x),
                   ChunkRepairAxisDistance(nearest_missing_hole.z, focus_ground_horiz.z));
      if (nh <= mark_r)
      {
        hole = nearest_missing_hole;
        have_hole = true;
      }
    }
    if (!have_hole && mark_r >= focus_radius && have_nearest_missing)
    {
      hole = nearest_missing_hole;
      have_hole = true;
    }
    if (!have_hole)
    {
      ++prep_find_nearest_n;
      have_hole = mesh_service.FindNearestMissingGreedyMesh(
          world.GetBlockWorld(), focus_ground, mark_r, hole);
      if (have_hole && !have_nearest_missing)
      {
        nearest_missing_hole = hole;
        have_nearest_missing = true;
      }
    }
    if (have_hole)
    {
      const int64_t hole_horiz = std::max(ChunkRepairAxisDistance(hole.x, focus_ground_horiz.x),
                                      ChunkRepairAxisDistance(hole.z, focus_ground_horiz.z));
      (void)hole_horiz;
      // A29 U1: always PreferKick / DirtyPriority the nearest miss column —
      // schedule_ok≫0 with sticky miss (AF warm4) meant miss was off Dirty/GPU.
      if (mesh_service.IsPendingGpuQueued(hole) ||
          mesh_service.IsPendingGpuApply(hole) ||
          mesh_service.IsPendingGpuKickedOrDispatched(hole))
      {
        mesh_service.PreferKickPendingGpuQueued(hole);
      }
      else if (!mesh_service.HasDrawableGreedyMesh(hole) &&
               !mesh_service.HasInflightMeshBuild(hole) &&
               !world.HasStablePublishedFaceDebt(hole))
      {
        // A repeated missing-mesh census must preserve its outstanding
        // revision; otherwise every retry invalidates the next publication.
        if (const auto hole_block_origin = RepairChunkBlockOrigin(hole))
        {
          mesh_service.MarkMissingSlicesDirtyPriority(
              world.GetBlockWorld(), hole, hole_block_origin->y,
              hole_block_origin->y + CHUNK_SIZE - 1);
          Direct::Submit(Direct::Single, world.GetColumnFlowExecutor(), world, glm::ivec2(hole.x, hole.z),
                                          ColumnWorkKind::FirstMesh, 110);
        }
      }
    }
  }
  else if (underfeet_need || idle_focus_sync)
  {
    const int max_y = procedural.MaxHeight;
    int band_min_y = RepairBlockBandLower(focus_block.y, CHUNK_SIZE, procedural.MinHeight);
    int band_max_y = RepairBlockBandUpper(focus_block.y, CHUNK_SIZE * 2, max_y);
    if (procedural.FillWater)
    {
      band_min_y =
          std::min(band_min_y, RepairBlockBandLower(procedural.SeaLevel, CHUNK_SIZE, procedural.MinHeight));
      band_max_y = std::max(
          band_max_y, RepairBlockBandUpper(procedural.SeaLevel, CHUNK_SIZE * 2, max_y));
    }
    const int cy0 = FloorDiv(band_min_y, CHUNK_SIZE);
    const int cy1 = FloorDiv(band_max_y, CHUNK_SIZE);
    const int sea_cy = FloorDiv(procedural.SeaLevel, CHUNK_SIZE);
    // Era33 P1: land — ground/underfeet before canopy (miss_cy≈2–3 / tree tops
    // in void). Ocean — KEEP sea_cy early, then ± expand.
    int prefer_cy = focus_ground.y;
    if (procedural.FillWater && ChunkRepairAxisDistance(focus_ground.y, sea_cy) <= 3)
    {
      prefer_cy = sea_cy;
    }
    else if (!procedural.FillWater)
    {
      // Prefer lowest loaded solid / cy0 as ground band, not camera canopy cy.
      prefer_cy = cy0;
      for (int cy = cy0; cy <= std::min(cy1, focus_ground.y); ++cy)
      {
        const glm::ivec3 probe(focus_ground.x, cy, focus_ground.z);
        const UChunk *probe_chunk =
            world.GetBlockWorld().GetChunkManager().GetChunk(probe);
        if (!probe_chunk)
        {
          continue;
        }
        const bool solid = !probe_chunk->IsAirOnly();
        if (solid)
        {
          prefer_cy = cy;
          break;
        }
      }
    }
    std::vector<int> cy_order = BuildMeshCyVisitOrder(
        cy0, cy1, prefer_cy, sea_cy, procedural.FillWater);
    int immediate = 0;
    // Underfeet alone: camera ±1. Focus visual holes / idle holes: whole ring
    // (mirrors schedule — underfeet r=1 must not starve neighbor first-mesh).
    const int horiz_r = (underfeet_need && !visual_holes && !idle_focus_sync)
                            ? 1
                            : focus_radius;
    const int kMaxImmediate = underfeet_need && !visual_holes
                                  ? kMaxUnderfeetImmediate
                                  : (last_frame_ms > 16.0 ? 2 : Direct::ImmediateCap);
    for (int r = 0; r <= horiz_r && immediate < kMaxImmediate; ++r)
    {
      for (int dz = -r; dz <= r && immediate < kMaxImmediate; ++dz)
      {
        for (int dx = -r; dx <= r && immediate < kMaxImmediate; ++dx)
        {
          if (r > 0 && std::max(std::abs(dx), std::abs(dz)) != r)
          {
            continue;
          }
          if (!immediate_budget_ok())
          {
            goto done_underfeet_immediate;
          }
          const int ring = std::max(std::abs(dx), std::abs(dz));
          if (underfeet_need && ring > 0 &&
              (moving || immediate >= (last_frame_ms > 20.0 ? 1 : 2)))
          {
            // While moving, only sync the camera column for underfeet path.
            continue;
          }
          for (int cy : cy_order)
          {
            if (immediate >= kMaxImmediate || !immediate_budget_ok())
            {
              break;
            }
            const glm::ivec3 coord(focus_ground.x + dx, cy,
                                   focus_ground.z + dz);
            // SoftDefer empty placeholders still HasGreedyMesh but !ready —
            // skipping them left miss sticky while Immediate never ran.
            if (mesh_service.HasMeshSatisfyingColumnReady(coord) ||
                mesh_service.IsPendingGpuApply(coord) ||
                mesh_service.HasInflightMeshBuild(coord))
            {
              continue;
            }
            // Strict visual contract: do not sync-build an unlit first mesh.
            const UChunk *chunk =
                world.GetBlockWorld().GetChunkManager().GetChunk(coord);
            if (!chunk)
            {
              continue;
            }
            const bool any_solid = !chunk->IsAirOnly();
            if (!any_solid)
            {
              continue;
            }
            if (world.HasStablePublishedFaceDebt(coord))
            {
              continue;
            }
            const auto coord_block_origin = RepairChunkBlockOrigin(coord);
            if (!coord_block_origin)
              continue;
            // UnlitFirstMesh SoT: PendingLight must not block Immediate on a
            // missing slice — only remesh stays SoftDefer-gated.
            if (world.IsPendingLightBeforeMesh(glm::ivec2(coord.x, coord.z)))
            {
              Direct::Submit(Direct::Immediate, world.GetColumnFlowExecutor(), world, glm::ivec2(coord.x, coord.z),
                                              ColumnWorkKind::PromoteRelight,
                                              100);
            }
            // ColPipe P4: no underfeet Immediate — DirtyPriority + FirstMesh.
            Direct::Submit(Direct::Immediate, world.GetColumnFlowExecutor(), world, glm::ivec2(coord.x, coord.z),
                                            ColumnWorkKind::FirstMesh, 110);
            mesh_service.MarkMissingSlicesDirtyPriority(
                world.GetBlockWorld(), coord, coord_block_origin->y,
                coord_block_origin->y + CHUNK_SIZE - 1);
            ++immediate;
            continue;
          }
        }
      }
    }
  done_underfeet_immediate:;
  }

  // After Recover may have just cleared PendingLight underfeet — force sync
  // hole-fill this frame (same path place uses, without waiting Dirty drain).
  const bool underfeet_need_after =
      mesh_service.HasMissingGreedyMeshInHorizontalRadius(
          world.GetBlockWorld(), focus_ground, /*radius=*/1) ||
      world.HasPendingLightBeforeMeshNear(focus_ground_horiz, /*radius=*/1);

  // Sync-fill holes: aggressive only for underfeet, not global Dirty flood.
  // Hitch: keep sync tiny — emerge spikes were 270–414ms with sync_cap 8–10.
  int sync_cap = last_frame_ms > 16.0 ? 1 : -1;
  if (pending_async > 0 && last_frame_ms > 24.0)
  {
    sync_cap = sync_cap < 0 ? 2 : std::min(sync_cap, 2);
  }
  if (underfeet_need || underfeet_need_after)
  {
    // Idle: SyncRebuild fill. Moving: sync_cap=0 — SyncRebuild/Immediate both
    // can burn seconds on one greedy column; fill via Dirty→async only.
    if (moving)
    {
      sync_cap = 0;
    }
    else if (last_frame_ms > 24.0)
    {
      sync_cap = std::max(sync_cap, 2);
    }
    else if (last_frame_ms > 16.0)
    {
      sync_cap = std::max(sync_cap, 4);
    }
    else
    {
      sync_cap = std::max(sync_cap, 8);
    }
    mesh_schedule = std::max(mesh_schedule, moving ? 14 : 16);
    mesh_drain = std::max(mesh_drain, moving ? 16 : 16);
  }
  else if (missing_visible_mesh)
  {
    // Cruise: prefer async (sync_cap 0–1). Idle: enough to clear focus ring.
    if (moving)
    {
      sync_cap = 0;
    }
    else
    {
      const int sync_idle = pending_focus_count > 8 ? 2 : 6;
      sync_cap = std::max(sync_cap, sync_idle);
    }
    mesh_schedule = std::max(mesh_schedule, moving ? 12 : 20);
    mesh_drain = std::max(mesh_drain, moving ? 12 : 24);
  }
  else if (pending_near_light)
  {
    const auto &telem = world.GetPhysicsTelemetry();
    const bool consume_mode =
        IsTicketedVbConsumeMode(
            telem.VisibleBlackNoTicketN, telem.VisibleBlackFocusN,
            telem.VisibleBlackStalledN, moving, telem.PendingLightFocus) ||
        ShouldConsumeUnlitTicketedVbStand(
            moving, telem.VisibleBlackFocusN, telem.VisibleBlackNoTicketN,
            static_cast<int>(telem.ChunkMeshedUnlitHidden),
            telem.PendingLightFocus);
    const bool prioritize_drain = ShouldPrioritizeMeshDrainForTicketedConsume(
        consume_mode, telem.MarkRelitScheduleN, telem.VisibleBlackStalledN, 40,
        telem.VisibleBlackProgressN, telem.DarkFaceVoidNearN, moving);
    const bool prioritize_schedule =
        ShouldPrioritizeMeshScheduleForTicketedConsume(
            consume_mode, telem.VisibleBlackFocusN, telem.VisibleBlackStalledN,
            telem.MarkRelitScheduleN, telem.VisibleBlackNoTicketN, moving);
    if (!moving)
    {
      if (prioritize_drain)
      {
        mesh_drain = std::max(mesh_drain, 16);
        mesh_schedule = std::min(mesh_schedule, mesh_drain);
      }
      else if (telem.DarkFaceStaleNearN >= 40 &&
               telem.VisibleBlackProgressN > 0)
      {
        // I12-E2 / I13-D1: stop dark-face progress → mesh_drain floor.
        const int vb_floor = telem.VisibleBlackFocusN > 40 ? 24 : 16;
        mesh_drain = std::max(mesh_drain, vb_floor);
      }
      else if (!moving && telem.VisibleBlackFocusN >= 25 &&
               telem.VisibleBlackNoTicketN >= 1)
      {
        // I13-D1: stop VB plateau without stalled tickets — keep drain alive.
        mesh_drain = std::max(mesh_drain, 20);
      }
      else if (prioritize_schedule && telem.RelightApplyNPrev >= 2)
      {
        mesh_schedule = std::max(mesh_schedule, 12);
        mesh_drain = std::max(mesh_drain, last_frame_ms <= 16.0 ? 10 : 6);
      }
      else
      {
        // Idle light debt: starve remesh so relight/MarkRelit can finish.
        mesh_schedule = std::min(mesh_schedule, 8);
        mesh_drain = std::min(mesh_drain, last_frame_ms <= 16.0 ? 10 : 6);
      }
    }
    else
    {
      mesh_schedule = std::max(mesh_schedule, 10);
      mesh_drain = std::max(mesh_drain, 10);
    }
  }
  else if (idle_recovery && async_saturated_idle)
  {
    sync_cap = std::max(sync_cap, last_frame_ms > 20.0 ? 2 : 4);
    mesh_drain = std::max(mesh_drain, 28);
    // Visual pressure still needs schedule; remesh-only saturation must drain.
    if (pending_focus_count > 0 || black_sticky > 0 || missing_visible_mesh ||
        visual_holes)
    {
      mesh_schedule = std::max(mesh_schedule, 22);
    }
    else
    {
      mesh_schedule = std::min(mesh_schedule, 4);
    }
  }
  else if (idle_recovery && black_sticky > 0 && last_frame_ms <= 40.0)
  {
    sync_cap = std::max(sync_cap, black_sticky > 4 ? 2 : 1);
    mesh_drain = std::max(mesh_drain, black_sticky > 4 ? 18 : 12);
    mesh_schedule = std::max(mesh_schedule, black_sticky > 4 ? 14 : 10);
  }
  else if (near_mesh_backlog)
  {
    sync_cap =
        std::max(sync_cap, pending_async > 0 && last_frame_ms > 24.0 ? 1 : 2);
  }
  else if (!moving && pending_dirty > 64 && last_frame_ms <= 20.0)
  {
    sync_cap = 2;
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.frontier_hole_policy");
  // SoftDefer frontier hole: never RebuildChunkImmediate while PendingLight —
  // that builds dark preview and leaves sticky (manual 091143: holes+pending
  // → sticky 2–5). Promote/async light must clear the gate; mesh fills after.
  // Spike guard (manual 134418): cold async=0 + hole → no non-underfeet sync
  // fill (mesh_emerge 0.7–3s hitch). Moving: non-underfeet always Dirty/async.
  // Era14 TD-ARCH-041: MarkDirty / promote always under miss — Imm only stays
  // behind budget/calm (DISCARD wall as Dirty enqueue gate).
  if (missing_visible_mesh && !note_prep_deadline_skip())
  {
    int &force_hole_cd = RuntimeState_.ForceHoleCd;
    const FocusIngressDecision ingress = EvaluateFocusIngress(FocusIngressInput{
        moving, missing_visible_mesh, pending_focus_count, pending_async,
        last_frame_ms, world.GetPhysicsTelemetry().UnfinishedVisual,
        world.GetPhysicsTelemetry().DarkFaceStaleNearN,
        world.GetPhysicsTelemetry().SoftDeferEmptyPlaceholderN,
        world.GetPhysicsTelemetry().DarkFaceVoidNearN});
    if (force_hole_cd <= 0)
    {
      glm::ivec3 hole{};
      bool have_hole = false;
      if (have_nearest_missing)
      {
        hole = nearest_missing_hole;
        have_hole = true;
      }
      else
      {
        ++prep_find_nearest_n;
        have_hole = mesh_service.FindNearestMissingGreedyMesh(
            world.GetBlockWorld(), focus_ground, focus_radius, hole);
        if (have_hole)
        {
          nearest_missing_hole = hole;
          have_nearest_missing = true;
        }
      }
      if (have_hole)
      {
        auto &exec = world.GetColumnFlowExecutor();
        exec.RequestPromoteRelight(
            glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z), 40);
        exec.RequestPromoteRelight(glm::ivec2(hole.x, hole.z), 90);
        if (moving && ingress.first_mesh_admit > 0)
        {
          Direct::Submit(Direct::Single, exec, world, glm::ivec2(hole.x, hole.z), ColumnWorkKind::FirstMesh,
                       70 + ingress.first_mesh_admit * 10);
        }
        // Orphan Active (HasInflight) without builder flight — ColumnFlow only.
        if (mesh_service.HasInflightMeshBuild(hole))
        {
          const glm::ivec2 hole_xz(hole.x, hole.z);
          if (!exec.Scheduler().Contains(hole_xz, ColumnWorkKind::FirstMesh) &&
              !exec.Scheduler().Contains(hole_xz,
                                         ColumnWorkKind::RelightThenMesh))
          {
            Direct::Submit(Direct::Single, exec, world, hole_xz, ColumnWorkKind::FirstMesh, 85);
          }
        }
        else
        {
          const bool hole_pending =
              world.IsPendingLightBeforeMesh(glm::ivec2(hole.x, hole.z));
          const int64_t hole_horiz = std::max(ChunkRepairAxisDistance(hole.x, focus_ground_horiz.x),
                       ChunkRepairAxisDistance(hole.z, focus_ground_horiz.z));
          const bool hole_underfeet = hole_horiz <= 1;
          const bool is_nearest_hole = have_nearest_missing &&
                                       hole.x == nearest_missing_hole.x &&
                                       hole.z == nearest_missing_hole.z;
          // Never Immediate while PendingLight — dark bake sticks until
          // finalize. Allow sync/Dirty for the nearest missing column after
          // light clears. (Tried Unlit Immediate while pending — land_fix_P1d
          // miss_stuck 48s / wall_med 162; keep MarkDirty + SoftDefer
          // AllowUnlit instead.)
          const bool sync_ok =
              AllowSyncHoleFillForColumn(ingress, hole_underfeet) ||
              (is_nearest_hole && pending_async < 4);
          const double force_frame_cap = 40.0;
          const bool calm_enough_for_imm = last_frame_ms <= 50.0;
          // Era20 I-M2: cold-async Imm escape — ignore wall when async dead
          // under miss (manual 214034: wall~246 Imm=0 + async=0 sticky).
          const bool cold_async_escape =
              ShouldColdAsyncImmEscape(missing_visible_mesh, pending_async) &&
              is_nearest_hole && !hole_pending;
          // ColPipe P4: never RebuildChunkImmediate for FOV holes — FirstMesh
          // only.
          {
            // ColumnFlow FirstMesh for nearest FOV hole — no MarkDirty bypass.
            if (!mesh_service.IsChunkMeshDirty(hole) &&
                !mesh_service.HasInflightMeshBuild(hole))
            {
              Direct::Submit(Direct::Single, exec, world, glm::ivec2(hole.x, hole.z),
                           ColumnWorkKind::FirstMesh, 75);
            }
            // Nudge only *missing* underfeet-ring slices via ColumnFlow
            // FirstMesh.
            if (missing_visible_mesh &&
                mesh_service.GetMeshWorkAdmission().allow_neighbor_dirty)
            {
              for (int dz = -1; dz <= 1; ++dz)
              {
                for (int dx = -1; dx <= 1; ++dx)
                {
                  if (dx == 0 && dz == 0)
                  {
                    continue;
                  }
                  const auto checked_hole_neighbor = OffsetChunkForRepair(hole, {dx,0,dz});
                  if (!checked_hole_neighbor)
                    continue;
                  const glm::ivec3 neighbor = *checked_hole_neighbor;
                  if (!mesh_service.HasDrawableGreedyMesh(neighbor) &&
                      !mesh_service.IsPendingGpuApply(neighbor) &&
                      mesh_service.TryConsumeDirtyAdmit())
                  {
                    Direct::Submit(Direct::Neighbor, exec, world, glm::ivec2(neighbor.x, neighbor.z),
                                 ColumnWorkKind::FirstMesh, 65);
                  }
                }
              }
            }
            // Q2 seam: already-drawable neighbors keep Unknown-culled side
            // faces until remeshed after this hole FirstMesh lands (manual
            // 191432). Cap 4; HoleDrain-safe (does not admit missing
            // neighbors). Q2 seam: already-drawable neighbors keep
            // Unknown-culled side faces until remeshed after this hole
            // FirstMesh lands (manual 191432). Cap 4; HoleDrain-safe. Always
            // under miss — wall cost is async Dirty (p2c holes=0.2 with
            // hot-skip; p2 full seam holes≈0.045). Era51 P3 skip: this path +
            // CanSeedSkylightAtCommit already cover InGame missing→loaded seam;
            // no extra OpenSky/relight ring (enter-only).
            if (missing_visible_mesh)
            {
              int seamed = 0;
              for (int dz = -1; dz <= 1 && seamed < 4; ++dz)
              {
                for (int dx = -1; dx <= 1 && seamed < 4; ++dx)
                {
                  if (dx == 0 && dz == 0)
                  {
                    continue;
                  }
                  const auto checked_hole_neighbor = OffsetChunkForRepair(hole, {dx,0,dz});
                  if (!checked_hole_neighbor)
                    continue;
                  const glm::ivec3 neighbor = *checked_hole_neighbor;
                  if (mesh_service.HasDrawableGreedyMesh(neighbor) &&
                      mesh_service.TryConsumeDirtyAdmit())
                  {
                    // Closeout C: drawable hole-seam → RemeshQ (not FirstMesh).
                    mesh_service.MarkDirty(
                        neighbor,
                        MeshRevisionBumpReason::MissingHoleSeamNeighbor);
                    ++seamed;
                  }
                }
              }
            }
          }
        }
      }
      if (force_hole_cd <= 0)
      {
        force_hole_cd = (pending_async < 4 && pending_focus_count > 0)
                            ? 0
                            : (last_frame_ms > 40.0 ? 4 : (moving ? 2 : 1));
      }
    }
    else
    {
      --force_hole_cd;
    }
  }
  // Relight debt without holes: ease mesh so sim_ms can breathe (manual flight
  // sim_ms~120 when pending~30 and mesh_emerge~70).
  if (!visual_holes && !underfeet_need && pending_focus_count > 28 && moving)
  {
    mesh_schedule = std::min(mesh_schedule, 10);
    mesh_drain = std::min(mesh_drain, 14);
  }
  // Re-assert moving no-hole dirty clamp after later schedule boosts (CB
  // wall_ms_no_holes). snap≤1 raised spike_holes (cb_wall2); keep snap2.
  prep_hole_force_ms = MeshPrepElapsedMs(hole_force_t0);
  {
    const auto schedule_clamp_t0 = std::chrono::high_resolution_clock::now();
    if (!cruise_fast_path)
    {
      const auto &repair_telem = world.GetPhysicsTelemetry();
      const bool focus_repair_debt =
          visual_holes || missing_visible_mesh || missing_underfeet ||
          repair_telem.FocusMissingMesh > 0 ||
          repair_telem.DrawOracleFullyDarkDebtN > 0 ||
          repair_telem.DrawOracleStaleVertexLightN > 0;
      if (moving && !focus_repair_debt && pending_dirty > 280)
      {
        mesh_schedule = std::min(mesh_schedule, 3);
        mesh_drain = std::min(mesh_drain, 10);
        mesh_service.SetMeshSnapshotBudgetMs(2.0);
      }
      // Saturated async on healed lit cruise: retain throughput while any focus
      // FirstMesh, FullyDark, or stale-light repair obligation remains.
      if (moving && !focus_repair_debt && pending_async >= 28)
      {
        mesh_schedule = std::min(mesh_schedule, 2);
        mesh_drain = std::min(mesh_drain, 12);
        mesh_service.SetMeshSnapshotBudgetMs(1.5);
      }
      // Standing remesh thrash only when pipeline is saturated (manual 214430).
      // Do NOT clamp schedule whenever Dirty>100 — that froze Dirty≈270 with
      // async≈4 and left focus remesh starved (manual 220018).
      if (!moving && remesh_thrash_only && !world.NeedsSpawnRingCatchUp() &&
          focus_not_render_ready == 0)
      {
        mesh_schedule = std::min(mesh_schedule, 4);
        mesh_drain = std::max(mesh_drain, 24);
      }
      // Lit remesh-only idle (SoT unfinished=0, no holes): cap schedule so
      // spawn Dirty≈250 remesh does not pin wall≈85 for ~40s and dominate ARCH
      // wall_med.
      if (!moving && pending_focus_count == 0 && !missing_visible_mesh &&
          black_sticky == 0 && not_ready_early == 0 && pending_dirty > 128 &&
          !world.NeedsSpawnRingCatchUp())
      {
        mesh_schedule = std::min(mesh_schedule, 6);
        mesh_drain = std::min(mesh_drain, 14);
        mesh_service.SetMeshSnapshotBudgetMs(2.0);
      }
    }
    prep_schedule_clamp_ms = MeshPrepElapsedMs(schedule_clamp_t0);
  }
  // Remaining Immediate/SyncRebuild budget shares the hard Immediate ceiling.
  // Moving underfeet: keep SyncRebuild ≤~3ms wall so one chunk cannot hitch.
  const double immediate_spent = immediate_ms_used();
  double sync_budget_ms =
      moving
          ? std::min(3.0, std::max(0.5, hard_immediate_ms - immediate_spent))
          : std::max(
                0.5,
                std::min(
                    hard_immediate_ms - immediate_spent,
                    (idle_recovery && black_sticky > 0 && last_frame_ms <= 16.0)
                        ? 6.0
                    : (underfeet_need && last_frame_ms <= 16.0) ? 10.0
                    : (!moving && missing_visible_mesh && last_frame_ms <= 20.0)
                        ? 8.0
                    : (last_frame_ms > 24.0) ? 4.0
                                             : 6.0));
  world.GetPhysicsTelemetryMutable().MeshEmergePrepMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - emerge_t0)
          .count();
  {
    auto &pt = world.GetPhysicsTelemetryMutable();
    pt.MeshEmergePrepMissingMs = prep_missing_ms;
    pt.MeshEmergePrepUnfinishedMs = prep_unfinished_ms;
    pt.MeshEmergePrepStickyMs = prep_sticky_ms;
    pt.MeshEmergePrepDropDirtyMs = prep_drop_dirty_ms;
    pt.PrepPendingLightMs = prep_pending_light_ms;
    pt.PrepBlackStickyMs = prep_black_sticky_ms;
    pt.PrepDirtyCountMs = prep_dirty_count_ms;
    pt.PrepSoftdeferSetupMs = prep_softdefer_setup_ms;
    pt.PrepWarmupMs = prep_warmup_ms;
    pt.PrepSoftdeferPreMs = prep_softdefer_pre_ms;
    pt.PrepDirtyThrashMs = prep_dirty_thrash_ms;
    pt.PrepSchedulePolicyMs = prep_schedule_policy_ms;
    pt.PrepDropRemeshMs = prep_drop_dirty_ms;
    pt.PrepCancelAsyncMs = prep_cancel_async_ms;
    pt.PrepPostAdmitDrainMs = prep_post_admit_drain_ms;
    pt.PrepHoleForceMs = prep_hole_force_ms;
    pt.PrepSchedOtherMs =
        std::max(0.0, prep_schedule_policy_ms - prep_spawn_ring_ms -
                          prep_drop_dirty_ms - prep_cancel_async_ms);
    pt.PrepDeadlineHit = prep_deadline_hit;
    pt.PrepFindNearestN = prep_find_nearest_n;
    pt.PrepDrainIdleN = prep_drain_idle_n;
    pt.PrepDropRemeshN = prep_drop_remesh_n;
    pt.PrepCancelAsyncN = prep_cancel_async_n;
    pt.PrepHeavyWalkN = prep_heavy_walk_n;
    // SoftdeferEmptyScanMs / SoftdeferEmptyOwnMs written during SoftDefer
    // block. A1: pending/softdefer_setup/dirty_count/black_sticky already
    // inside prep_unfinished_ms — do not double-count. IsolatedMiss /
    // ColumnFlowDrain are measured after this latch — exclude from accounted
    // here.
    const double accounted =
        prep_missing_ms + prep_unfinished_ms + prep_sticky_ms +
        prep_drop_dirty_ms + prep_admission_ms + prep_schedule_clamp_ms +
        prep_softdefer_policy_ms + prep_sync_focus_ring_ms + prep_recover_ms +
        prep_warmup_ms + prep_softdefer_pre_ms + prep_dirty_thrash_ms +
        prep_schedule_policy_ms + prep_post_admit_drain_ms + prep_hole_force_ms;
    pt.MeshEmergePrepSelfMs = std::max(0.0, pt.MeshEmergePrepMs - accounted);
    // Compat alias for existing JSON consumers.
    pt.MeshEmergePrepOtherMs = pt.MeshEmergePrepSelfMs;
    pt.PrepAdmissionMs = prep_admission_ms;
    pt.PrepScheduleClampMs = prep_schedule_clamp_ms;
    pt.PrepSoftdeferPolicyMs = prep_softdefer_policy_ms;
    pt.PrepIsolatedMissMs = prep_isolated_miss_ms;
    pt.PrepColumnFlowDrainMs = prep_column_flow_drain_ms;
    pt.PrepSyncFocusRingMs = prep_sync_focus_ring_ms;
    pt.PrepRecoverMs = prep_recover_ms;
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.phase_budget_abort");
  // Phase 5.1 T3: hard abort heavy post-prep when StreamingPhaseBudget spent
  // (StreamMs latched before emerge). Keep mh≤2/underfeet protect + nearest
  // heal. visual_holes no longer blocks abort (else phase wall never holds on
  // land).
  float phase_budget_ms = URuntimeTuning::Get().StreamingPhaseBudgetMs;
  if (enter_warmup_active || world.IsEnterLitGateActive() ||
      world.IsEnterSessionActive())
  {
    phase_budget_ms = std::max(phase_budget_ms, 24.0f);
  }
  const double phase_elapsed_at_prep =
      world.GetPhysicsTelemetry().StreamMs +
      world.GetPhysicsTelemetry().MeshEmergePrepMs;
  const bool phase_abort_heavy =
      phase_budget_ms > 0.0f &&
      phase_elapsed_at_prep >= static_cast<double>(phase_budget_ms) &&
      !enter_warmup_active;
  const double phase_remain =
      phase_budget_ms > 0.0f
          ? std::max(0.0, static_cast<double>(phase_budget_ms) -
                              phase_elapsed_at_prep)
          : std::max(0.0, world.GetPhysicsTelemetry().EmergeBudgetCapMs);
  // Phase 5.1 T5 / 5.2.3 / 5.3.1 CarveUpTo2: miss carve while remain>0 or
  // abort. Rate-limit same hole; allow up to 2 when empty backlog / SoftDefer
  // stuck.
  if (have_nearest_missing &&
      ((nearest_miss_h >= 2 && nearest_miss_h <= 4 && phase_remain > 0.0) ||
       phase_abort_heavy))
  {
    glm::ivec3 &s_last_carve_hole = RuntimeState_.LastCarveHole;
    uint64_t &s_last_carve_epoch = RuntimeState_.LastCarveEpoch;
    const uint64_t epoch = world.GetStreamingFrameEpoch();
    const auto &pt_carve = world.GetPhysicsTelemetry();
    const int holes_to_carve =
        (EmptyBacklogN(pt_carve) >= 8 || pt_carve.SoftDeferEmptyStuckN > 0) ? 2
                                                                            : 1;
    auto try_carve_hole = [&](const glm::ivec3 &hole) -> bool
    {
      const bool same_hole_thrash = hole == s_last_carve_hole &&
                                    s_last_carve_epoch != 0 &&
                                    epoch == s_last_carve_epoch;
      if (same_hole_thrash || mesh_service.HasInflightMeshBuild(hole) ||
          mesh_service.IsPendingGpuApply(hole) ||
          mesh_service.HasMeshSatisfyingColumnReady(hole) ||
          world.HasStablePublishedFaceDebt(hole))
      {
        return false;
      }
      const auto hole_block_origin = RepairChunkBlockOrigin(hole);
      if (!hole_block_origin)
        return false;
      mesh_service.MarkMissingSlicesDirtyPriority(
          world.GetBlockWorld(), hole, hole_block_origin->y,
          hole_block_origin->y + CHUNK_SIZE - 1);
      Direct::Submit(Direct::Carve, world.GetColumnFlowExecutor(), world, glm::ivec2(hole.x, hole.z),
                                      ColumnWorkKind::FirstMesh, 100);
      note_column_flow_drain(1, 1);
      s_last_carve_hole = hole;
      s_last_carve_epoch = epoch;
      return true;
    };
    int carved = 0;
    if (try_carve_hole(nearest_missing_hole))
    {
      ++carved;
    }
    if (carved < holes_to_carve)
    {
      // Second nearest: one ring scan excluding first (NearestMemo returns
      // same).
      const int scan_r = std::max(4, focus_radius);
      const int min_cy =
          FloorDiv(world.GetProceduralSettings().MinHeight, CHUNK_SIZE);
      const int max_cy =
          FloorDiv(world.GetProceduralSettings().MaxHeight, CHUNK_SIZE);
      int cy_lo = min_cy;
      int cy_hi = max_cy;
      if (focus_ground_horiz.y > 0)
      {
        cy_lo = std::max(min_cy, focus_ground_horiz.y - 1);
        cy_hi = std::min(max_cy, focus_ground_horiz.y + 1);
      }
      bool found_second = false;
      glm::ivec3 second_hole{};
      for (int r = 0; r <= scan_r && !found_second; ++r)
      {
        for (int dz = -r; dz <= r && !found_second; ++dz)
        {
          for (int dx = -r; dx <= r && !found_second; ++dx)
          {
            if (r > 0 && std::max(std::abs(dx), std::abs(dz)) != r)
            {
              continue;
            }
            for (int cy = cy_lo; cy <= cy_hi; ++cy)
            {
              const glm::ivec3 cand(focus_ground_horiz.x + dx, cy,
                                    focus_ground_horiz.z + dz);
              if (cand == nearest_missing_hole)
              {
                continue;
              }
              if (mesh_service.HasDrawableGreedyMesh(cand) ||
                  mesh_service.HasMeshSatisfyingColumnReady(cand) ||
                  mesh_service.HasInflightMeshBuild(cand) ||
                  mesh_service.IsPendingGpuApply(cand))
              {
                continue;
              }
              const UChunk *chunk =
                  world.GetBlockWorld().GetChunkManager().GetChunk(cand);
              if (!chunk || chunk->IsAirOnly())
              {
                continue;
              }
              found_second = true;
              second_hole = cand;
              break;
            }
          }
        }
      }
      if (found_second && try_carve_hole(second_hole))
      {
        ++carved;
      }
    }
  }
  const bool abort_needs_drip =
      AbortNeedsDrip(world.GetPhysicsTelemetry(), missing_underfeet,
                     nearest_miss_h, visual_holes);
  const auto &abort_telem = world.GetPhysicsTelemetry();
  const bool repair_debt_reinforce =
      abort_telem.VisibleBlackFullyDarkRepairN > 0 ||
      abort_telem.DrawOracleFullyDarkDebtN > 0 ||
      abort_telem.DrawOracleStaleVertexLightN > 0;
  // Preserve service for visible mesh-repair obligations across the streaming
  // phase abort. FullyDark/stale-light debt can exist with FocusMissingMesh=0.
  const bool presentable_carve =
      abort_telem.FocusMissingMesh > 0 || missing_underfeet ||
      abort_telem.SoftDeferEmptyStuckN > 0 ||
      abort_telem.EnterSettleSoftForceWithDebt != 0 || repair_debt_reinforce;
  const int presentable_floor =
      repair_debt_reinforce ? 6 : (presentable_carve ? 2 : 0);
  if (phase_abort_heavy)
  {
    // Phase 5.3.1 AbortDripCap + Phase 5.4.2 AbortDripN escalate on sticky rim.
    sync_cap = 0;
    if (abort_needs_drip || presentable_carve)
    {
      const int drip =
          abort_needs_drip
              ? AbortDripN(world.GetPhysicsTelemetry(), nearest_miss_h,
                           MissWitnessAgeFrames, missing_underfeet)
              : presentable_floor;
      const int carve = std::max(drip, presentable_floor);
      mesh_schedule = std::min(mesh_schedule, std::max(carve, drip));
      mesh_drain = std::min(mesh_drain, std::max(carve, drip));
      mesh_schedule = std::max(mesh_schedule, carve);
      mesh_drain = std::max(mesh_drain, carve);
    }
    else
    {
      mesh_schedule = 0;
      mesh_drain = 0;
    }
  }
  // Presentable floors even when abort floors below would be dead.
  if (presentable_carve)
  {
    mesh_schedule = std::max(mesh_schedule, presentable_floor);
    mesh_drain = std::max(mesh_drain, presentable_floor);
  }
  // Moving + dirty backlog: ensure minimum async feed rate so dirty queue
  // drains steadily instead of starving.
  if (!phase_abort_heavy && moving && pending_dirty > 100 && pending_async < 8)
  {
    mesh_schedule = std::max(mesh_schedule, 6);
    mesh_drain = std::max(mesh_drain, 8);
  }
  // Targeted C/CB: mesh_dirty_tick_ms was ~1.0–1.2s median on edge — hard-cap
  // drain so emerge cannot burn the whole frame while holes stuck. Do NOT clamp
  // mesh_schedule here when holes (manual_1752 / arch_d2: async≈0 under Dirty).
  // FOV unfinished for schedule floors: live missing mesh only (not held
  // UnfinishedVisual telemetry — missing bump sticks 8 cruise frames and kept
  // schedule floors hot → mid wall≈40).
  const bool fov_unfinished =
      visual_holes || missing_underfeet || missing_visible_mesh;
  if (!phase_abort_heavy && last_frame_ms > 100.0)
  {
    mesh_drain = (pending_dirty > 200) ? std::max(mesh_drain, 6) : 1;
    // Hitch: keep FirstMesh feed if FOV unfinished (manual_1940 async=0+holes).
    mesh_schedule = fov_unfinished ? std::max(mesh_schedule, 8)
                                   : std::max(1, std::min(mesh_schedule, 4));
    sync_cap = 0;
  }
  else if (!phase_abort_heavy && last_frame_ms > 40.0)
  {
    mesh_drain = std::min(mesh_drain, fov_unfinished ? 4 : 2);
    mesh_schedule = std::min(mesh_schedule, fov_unfinished ? (moving ? 10 : 8)
                                                           : (moving ? 6 : 4));
    if (moving && !fov_unfinished)
    {
      sync_cap = 0;
    }
  }
  // Player dig/place: restore a tiny moving Immediate after cruise/hitch clamps
  // so side-wall edits are not SoftDefer-stuck invisible (manual 000459).
  if (world.GetPlayerRelightMeshBurstFrames() > 0)
  {
    sync_cap = std::max(sync_cap, moving ? 1 : 2);
  }
  // F0: SyncRebuild off unless dig/edit burst. Hot-frame gating still left a
  // cool→hot hitch (prev do_move<20 opens sync_cap, SyncRebuild burns
  // 100–300ms).
  if (world.GetPlayerRelightMeshBurstFrames() <= 0)
  {
    sync_cap = 0;
  }
  // TD-ARCH-027 final floor AFTER wall clamps — FOV unfinished never
  // async-starve.
  if (!phase_abort_heavy && fov_unfinished && pending_async < 8)
  {
    mesh_schedule = std::max(mesh_schedule, moving ? 12 : 16);
    mesh_drain = std::max(mesh_drain, moving ? 10 : 14);
  }
  else if (!phase_abort_heavy && pending_dirty > 100 && pending_async < 8 &&
           last_frame_ms <= 100.0)
  {
    mesh_schedule = std::max(mesh_schedule, moving ? 10 : 14);
    mesh_drain = std::max(mesh_drain, moving ? 8 : 12);
  }
  // Lit remesh wall clamp AFTER SoT floors (ARCH_D3): dirty≫0 && no missing/UV.
  // Soft enough to keep mesh_async_med_when_dirty≥4 — schedule=2 starved async
  // (era13_01 wall≈48 / async=2). Prefer snapshot clamp + mild schedule cap.
  if (!phase_abort_heavy && !fov_unfinished && !missing_visible_mesh &&
      world.GetPhysicsTelemetry().UnfinishedVisual == 0 &&
      pending_dirty > 280 && last_frame_ms > 28.0)
  {
    mesh_schedule = std::min(mesh_schedule, moving ? 5 : 7);
    mesh_drain = std::min(mesh_drain, moving ? 10 : 14);
    mesh_service.SetMeshSnapshotBudgetMs(moving ? 1.5 : 2.0);
  }
  // Phase C snapshot budget when healed+backlog (schedule hard-cap →
  // Admission).
  if (!phase_abort_heavy && !fov_unfinished && !missing_visible_mesh &&
      world.GetPhysicsTelemetry().UnfinishedVisual == 0 &&
      pending_gpu_n >= 12 && last_frame_ms > 24.0)
  {
    mesh_service.SetMeshSnapshotBudgetMs(moving ? 1.0 : 1.5);
  }
  // Isolated missing column (manual 084551): FirstMesh every frame while any
  // focus missing — not only held UnfinishedVisual — and prefer admit over
  // remesh when Dirty is high on the rim.
  glm::ivec3 isolated_hole{};
  bool found_nearest_missing = false;
  if (world.IsEnterLitGateActive())
  {
    found_nearest_missing =
        world.FindFirstSpawnRingMissingGreedy(isolated_hole);
  }
  else if (have_nearest_missing)
  {
    isolated_hole = nearest_missing_hole;
    found_nearest_missing = true;
  }
  else
  {
    ++prep_find_nearest_n;
    found_nearest_missing = mesh_service.FindNearestMissingGreedyMesh(
        world.GetBlockWorld(), focus_ground, focus_radius, isolated_hole);
    if (found_nearest_missing)
    {
      nearest_missing_hole = isolated_hole;
      have_nearest_missing = true;
    }
  }
  const bool isolated_missing = visual_holes || missing_visible_mesh ||
                                missing_underfeet || found_nearest_missing;
  if (isolated_missing && phase_abort_heavy)
  {
    // Phase 5.1 T3B: skip DropRemesh / full-scan / admission flood; nearest
    // MarkDirty+FirstMesh already carved above. PreferKick if GPU owns hole.
    const auto isolated_miss_t0 = std::chrono::high_resolution_clock::now();
    if (found_nearest_missing)
    {
      const bool nearest_in_pipeline =
          mesh_service.IsPendingGpuApply(isolated_hole) ||
          mesh_service.HasInflightMeshBuild(isolated_hole) ||
          mesh_service.IsGpuExtractInFlight(isolated_hole);
      if (nearest_in_pipeline)
      {
        mesh_service.PreferKickPendingGpuQueued(isolated_hole);
      }
      note_column_flow_drain(1, 1);
    }
    prep_isolated_miss_ms = MeshPrepElapsedMs(isolated_miss_t0);
  }
  else if (isolated_missing)
  {
    const auto isolated_miss_t0 = std::chrono::high_resolution_clock::now();
    if (pending_dirty > 200)
    {
      mesh_service.DropRemeshDirtyBeyondRadius(focus_ground_horiz, /*keep_h=*/2,
                                               /*keep_cy=*/kNoChunkSlice,
                                               /*remesh_only=*/true);
    }
    // Near miss: drop hinterland FirstMesh Dirty only — never inside the
    // LitDrawable ring (183918 keep_h=2 starved cruise frontier / opaque).
    // A28 T1: under near-focus holes, never DropFarFirstMesh (creates holes).
    if (near_miss_urgent && pending_dirty_early > 96 && !visual_holes &&
        world.GetPhysicsTelemetry().FocusMissingMesh <= 0)
    {
      const int fm_keep_h = FirstMeshPruneKeepHoriz(focus_radius);
      world.GetPhysicsTelemetryMutable().DirtyDropped += static_cast<uint64_t>(
          std::max(0, mesh_service.DropFarFirstMeshDirtyBeyondRadius(
                          focus_ground_horiz, fm_keep_h,
                          /*keep_cy=*/kNoChunkSlice)));
    }
    // Admit floor before remesh — Finalize MeshWorkAdmission caps schedule.
    mesh_schedule = std::max(mesh_schedule, moving ? 12 : 16);
    auto &exec = world.GetColumnFlowExecutor();
    const MeshWorkAdmission &adm = mesh_service.GetMeshWorkAdmission();
    // J2/K1/L1: under HoleDrain backlog, rarer full-focus scan saves wall.
    // DrainBudget cut ONLY when pending_async≥12 (workers already feed ring).
    // Cutting Drain on pending_gpu alone drifted rim mh 2–3→4–5 (manual
    // 192715).
    const bool hole_backlog_mode =
        adm.mode == MeshWorkAdmission::Mode::HoleDrain ||
        adm.mode == MeshWorkAdmission::Mode::DeepBacklog;
    const bool backlog_hole_drain =
        hole_backlog_mode && (pending_async >= 12 || pending_gpu_n >= 12);
    int64_t nearest_miss_nh = -1;
    if (StandWitnessColumnDirtyCd > 0)
    {
      --StandWitnessColumnDirtyCd;
    }
    const bool stop_tail_ownership_mode =
        !moving && missing_visible_mesh && MissWitnessAgeFrames > 240 &&
        world.GetTimeSinceMotionSec() > 4.0 && pending_focus_count <= 2;
    if (found_nearest_missing)
    {
      nearest_miss_nh =
          std::max(ChunkRepairAxisDistance(isolated_hole.x, focus_ground_horiz.x),
                   ChunkRepairAxisDistance(isolated_hole.z, focus_ground_horiz.z));
      const glm::ivec2 hole_col(isolated_hole.x, isolated_hole.z);
      // Stand: Dirty full witness column cy0..band so low-cy rim slices heal
      // alongside exact FirstMesh (manual 131827 miss cy0–2). Cruise: exact cy.
      if (!moving && StandWitnessColumnDirtyCd <= 0)
      {
        StandWitnessColumnDirtyCd = stop_tail_ownership_mode ? 2 : 12;
      }
      // N0c: Admit skips Pending/InFlight — promote Relight instead of no-op
      // FirstMesh enqueue (far-rim sticky mh=5 under dual backlog, 215629).
      const bool nearest_in_pipeline =
          mesh_service.IsPendingGpuApply(isolated_hole) ||
          mesh_service.HasInflightMeshBuild(isolated_hole) ||
          mesh_service.IsGpuExtractInFlight(isolated_hole);
      if (nearest_in_pipeline)
      {
        // R3.7: rim miss in pipeline — PreferKick even without visual_holes.
        mesh_service.PreferKickPendingGpuQueued(isolated_hole);
        const ColumnJobStage hole_stage = exec.GetColumnJobStage(hole_col);
        if (hole_stage == ColumnJobStage::Meshing &&
            MissWitnessAgeFrames > 240 && !exec.HasRepairTicket(hole_col))
        {
          exec.RequestPromoteRelight(hole_col, /*priority=*/60);
          ColumnWorkItem escalate{};
          escalate.column = hole_col;
          escalate.kind = ColumnWorkKind::FirstMesh;
          escalate.priority = 108;
          escalate.scan_full_focus = false;
          escalate.cy = isolated_hole.y;
          Direct::Submit(Direct::Single, exec, world, escalate);
          ++world.GetPhysicsTelemetryMutable().MissSlaKickN;
        }
        if (hole_stage != ColumnJobStage::RenderReady &&
            hole_stage != ColumnJobStage::GpuPending &&
            !exec.HasRepairTicket(hole_col))
        {
          ColumnWorkItem hole_work{};
          hole_work.column = hole_col;
          hole_work.kind = ColumnWorkKind::FirstMesh;
          hole_work.priority = stop_tail_ownership_mode ? 118 : 100;
          hole_work.scan_full_focus = false;
          hole_work.cy = stop_tail_ownership_mode ? -2 : isolated_hole.y;
          Direct::Submit(Direct::Single, exec, world, hole_work);
        }
        exec.RequestPromoteRelight(hole_col, /*priority=*/55);
      }
      else
      {
        ColumnWorkItem hole{};
        hole.column = hole_col;
        hole.kind = ColumnWorkKind::FirstMesh;
        hole.priority = stop_tail_ownership_mode ? 118 : 100;
        hole.scan_full_focus = false;
        hole.cy = stop_tail_ownership_mode ? -2 : isolated_hole.y;
        Direct::Submit(Direct::Single, exec, world, hole);
      }
    }
    // N0b: never cut Drain when known far miss (nh≥4); async≥12 alone still
    // cuts only for closer rim (K1 pending_gpu cut remains forbidden).
    const bool drain_cut =
        hole_backlog_mode && pending_async >= 12 && !(nearest_miss_nh >= 4);
    // Full-focus scan every frame only in Normal; under backlog every 3f
    // (every 5f when GPU/async backlog — scan-only cut).
    // M1: rim plateau (nh 2–3) under HoleDrain/Deep — skip most full-focus
    // scans (nearest FirstMesh + Drain still run). Never skip underfeet
    // (nh≤1). Force a full-focus every 4 skipped frames so other ring holes
    // cannot starve forever (Era33 P2 miss_end=0; was 8 → land miss_end).
    // N0a: far rim nh≥4 — full-scan every frame (ignore FocusScanCd / skip).
    const bool far_rim_force_scan = hole_backlog_mode && nearest_miss_nh >= 4;
    const bool rim_plateau_close =
        !far_rim_force_scan && hole_backlog_mode && found_nearest_missing &&
        nearest_miss_nh >= 2 && nearest_miss_nh <= 3 &&
        world.GetPhysicsTelemetry().RimHolePressure == 0;
    bool skip_full_scan_rim_close = false;
    if (rim_plateau_close)
    {
      ++RimScanSkipStreak;
      if (RimScanSkipStreak < 4)
      {
        skip_full_scan_rim_close = true;
      }
      else
      {
        RimScanSkipStreak = 0;
      }
    }
    else
    {
      RimScanSkipStreak = 0;
    }
    const bool full_scan =
        far_rim_force_scan ||
        (!skip_full_scan_rim_close &&
         (adm.mode == MeshWorkAdmission::Mode::Normal || FocusScanCd <= 0));
    const bool stop_tail_ring_heal = !moving && missing_visible_mesh &&
                                     MissWitnessAgeFrames > 180 &&
                                     world.GetTimeSinceMotionSec() > 3.0;
    if (stop_tail_ring_heal)
    {
      ColumnWorkItem tail_scan{};
      tail_scan.column = glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z);
      tail_scan.kind = ColumnWorkKind::FirstMesh;
      tail_scan.priority = 104;
      tail_scan.scan_full_focus = true;
      tail_scan.cy = kColumnWorkWholeColumnCy;
      Direct::Submit(Direct::Single, exec, world, tail_scan);
      note_column_flow_drain(5, 4);
    }
    else if (full_scan)
    {
      ColumnWorkItem focus_scan{};
      focus_scan.column =
          glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z);
      focus_scan.kind = ColumnWorkKind::FirstMesh;
      focus_scan.priority = 95;
      focus_scan.scan_full_focus = true;
      focus_scan.cy = kColumnWorkWholeRemeshBandCy;
      Direct::Submit(Direct::Single, exec, world, focus_scan);
      FocusScanCd =
          (far_rim_force_scan || adm.mode == MeshWorkAdmission::Mode::Normal)
              ? 0
              : (backlog_hole_drain ? 4 : 2);
    }
    else if (FocusScanCd > 0)
    {
      --FocusScanCd;
    }
    const int admit_n = std::max(1, adm.admit_batch);
    int drain_steps = drain_cut ? (moving ? 2 : 3) : (moving ? 3 : 4);
    // L2: nearest already at rim≥3 — never starve ColumnFlow FirstMesh drain.
    if (hole_backlog_mode && nearest_miss_nh >= 3)
    {
      drain_steps = std::max(drain_steps, moving ? 3 : 4);
    }
    note_column_flow_drain(drain_steps, admit_n);
    // ColPipe P4 / SRBR-P0.2: one miss owner — transfer, never dual
    // SoftDeferHeld+Dirty+Inflight+FirstMesh Enqueue (manual 183649).
    auto pin_isolated_miss = [&](int first_mesh_prio)
    {
      if (!found_nearest_missing)
      {
        return;
      }
      const bool resident =
          world.GetBlockWorld().GetChunkManager().HasChunk(isolated_hole);
      const glm::ivec2 miss_xz(isolated_hole.x, isolated_hole.z);
      auto &exec = world.GetColumnFlowExecutor();
      const bool soft_held = mesh_service.IsSoftDeferHeld(isolated_hole);
      const bool dirty = mesh_service.IsChunkMeshDirty(isolated_hole);
      const bool raa = mesh_service.IsRemeshAfterApplyPending(isolated_hole);
      const bool inflight = mesh_service.HasInflightMeshBuild(isolated_hole);
      const bool pending_gpu = mesh_service.IsPendingGpuApply(isolated_hole);
      const bool fm_ticket =
          exec.Scheduler().Contains(miss_xz, ColumnWorkKind::FirstMesh);
      const bool gpu_drain_busy =
          pending_gpu || mesh_service.IsGpuExtractInFlight(isolated_hole);
      const bool has_drawable =
          mesh_service.HasDrawableGreedyMesh(isolated_hole);
      if (ShouldSkipMissPinWhileGpuDrainOwns(
              MissSliceAlreadyOwned(dirty, raa, inflight, soft_held,
                                    pending_gpu, fm_ticket, has_drawable),
              gpu_drain_busy))
      {
        return;
      }
      if (MissSliceSoftDeferOwns(soft_held))
      {
        const bool soft_still =
            mesh_service.GetCache().IsDeferMeshUntilLit(isolated_hole);
        // SoftDefer lifted (e.g. EnterLitQuiesce spawn ring): transfer to one
        // Dirty — ticket-only while Held left orphan miss+async (225948).
        if (ShouldTransferSoftDeferHeldToDirty(soft_held, soft_still))
        {
          if (!fm_ticket)
          {
            ColumnWorkItem xfer{};
            xfer.column = miss_xz;
            xfer.kind = ColumnWorkKind::FirstMesh;
            xfer.priority = first_mesh_prio;
            xfer.cy = isolated_hole.y;
            Direct::Submit(Direct::Isolated, exec, world, xfer);
          }
          return;
        }
        // Enter gate: pin exact spawn-ring slice (HasMissing SoT), not column
        // ticket — FirstMesh xz enqueue missed cy-specific SoftDefer orphan.
        if (world.IsEnterLitGateActive())
        {
          const int64_t horiz = std::max(ChunkRepairAxisDistance(isolated_hole.x, focus_ground.x),
                       ChunkRepairAxisDistance(isolated_hole.z, focus_ground.z));
          const bool pending = world.IsPendingLightBeforeMesh(miss_xz);
          if (horiz <= kEnterSpawnMeshRingHoriz && pending)
          {
            if (!exec.Scheduler().Contains(miss_xz,
                                           ColumnWorkKind::RelightThenMesh))
            {
              Direct::Submit(Direct::Isolated, exec, world, miss_xz, ColumnWorkKind::RelightThenMesh,
                           first_mesh_prio);
            }
            return;
          }
          if (EnterLitQuiesceMayLiftSpawnSoftDefer(
                  world.IsEnterLitQuiesceLatched(), horiz, pending,
                  /*spawn_radius=*/2,
                  world.IsEnterLitGateActive() &&
                      !world.IsEnterUnderfeetPresentReady()))
          {
            if (!fm_ticket)
            {
              ColumnWorkItem xfer{};
              xfer.column = miss_xz;
              xfer.kind = ColumnWorkKind::FirstMesh;
              xfer.priority = first_mesh_prio;
              xfer.cy = isolated_hole.y;
              Direct::Submit(Direct::Isolated, exec, world, xfer);
            }
            return;
          }
        }
        // Hide⇒Ticket: SoftDefer owns — refresh ticket only (P17 SoftDefer
        // KEEP).
        if (!fm_ticket)
        {
          Direct::Submit(Direct::Isolated, exec, world, miss_xz, ColumnWorkKind::FirstMesh, first_mesh_prio);
        }
        return;
      }
      if (MissSlicePipelineOwns(dirty, raa, inflight, pending_gpu))
      {
        // Enter: sticky Inflight/RAA/Pending without Dirty → force transfer.
        if (!dirty &&
            (world.IsEnterLitGateActive() || world.IsEnterLitQuiesceLatched()))
        {
          if (!fm_ticket)
          {
            ColumnWorkItem xfer{};
            xfer.column = miss_xz;
            xfer.kind = ColumnWorkKind::FirstMesh;
            xfer.priority = first_mesh_prio;
            xfer.cy = isolated_hole.y;
            Direct::Submit(Direct::Isolated, exec, world, xfer);
          }
        }
        return;
      }
      // Column xz ticket without slice Dirty never builds cy-specific mesh.
      if (fm_ticket && !dirty &&
          !mesh_service.HasMeshSatisfyingColumnReady(isolated_hole))
      {
        ColumnWorkItem xfer{};
        xfer.column = miss_xz;
        xfer.kind = ColumnWorkKind::FirstMesh;
        xfer.priority = first_mesh_prio;
        xfer.cy = isolated_hole.y;
        Direct::Submit(Direct::Isolated, exec, world, xfer);
      }
      // Ticket-only without Dirty is incomplete ownership — transfer to Dirty.
      if (!ShouldPinIsolatedMissMarkDirty(
              ShouldAdmitResidentDirty(resident),
              /*already_owned=*/false,
              mesh_service.HasMeshSatisfyingColumnReady(isolated_hole)))
      {
        return;
      }
      if (!exec.Scheduler().Contains(miss_xz, ColumnWorkKind::FirstMesh))
      {
        ColumnWorkItem xfer{};
        xfer.column = miss_xz;
        xfer.kind = ColumnWorkKind::FirstMesh;
        xfer.priority = first_mesh_prio;
        xfer.cy = isolated_hole.y;
        Direct::Submit(Direct::Isolated, exec, world, xfer);
      }
    };
    if (world.IsEnterLitGateActive() && found_nearest_missing)
    {
      pin_isolated_miss(128);
    }
    // FZ2.7-P16 U1: nh≤1 underfeet pin in cruise (was idle-only !moving).
    if (found_nearest_missing)
    {
      const int64_t nh_underfeet = std::max(ChunkRepairAxisDistance(isolated_hole.x, focus_ground_horiz.x),
                   ChunkRepairAxisDistance(isolated_hole.z, focus_ground_horiz.z));
      if (ShouldPinIsolatedMissUnderfeet(found_nearest_missing, nh_underfeet))
      {
        pin_isolated_miss(110);
      }
      else if (ShouldPinIsolatedMissSpawnRing(
                   world.NeedsSpawnRingCatchUp(), found_nearest_missing,
                   nh_underfeet, world.IsEnterSessionActive()))
      {
        pin_isolated_miss(108);
      }
    }
    // Era14 TD-ARCH-042 / Era14.1 A1: DesiredStage Dirty FirstMesh — no Imm
    // primary. Minecraft-style HP quota: nearest tops (cy≤3) PreferKick every
    // miss frame (was stand≥2 / cruise sticky≥5 — too late vs miss sticky).
    if (found_nearest_missing)
    {
      const bool no_drawable =
          !mesh_service.HasDrawableGreedyMesh(isolated_hole);
      const bool no_inflight =
          !mesh_service.HasInflightMeshBuild(isolated_hole);
      const bool queued_stuck = mesh_service.IsPendingGpuQueued(isolated_hole);
      const bool kicked_stuck =
          mesh_service.IsPendingGpuKickedOrDispatched(isolated_hole);
      const bool pipeline_idle =
          no_drawable && !mesh_service.IsPendingGpuApply(isolated_hole) &&
          no_inflight;
      const bool sticky_alive = no_drawable && no_inflight &&
                                (pipeline_idle || queued_stuck || kicked_stuck);
      mesh_service.UpdateStickyNearestHole(isolated_hole, sticky_alive);
      const int64_t nh = std::max(ChunkRepairAxisDistance(isolated_hole.x, focus_ground_horiz.x),
                              ChunkRepairAxisDistance(isolated_hole.z, focus_ground_horiz.z));
      const int sticky_frames = mesh_service.GetStickyNearestHoleFrames();
      const bool tops_hp =
          missing_visible_mesh && isolated_hole.y <= 3 && no_drawable;
      // Era17 P2: cy≤1 miss always PreferKick (FirstMesh class), even mid FOV.
      const bool tops_firstmesh_class =
          missing_visible_mesh && isolated_hole.y <= 1 && no_drawable;

      // A1 HP quota: PreferKick when GPU stuck; Dirty only via
      // pin_isolated_miss.
      if (tops_hp || tops_firstmesh_class)
      {
        pin_isolated_miss(112);
        if (queued_stuck || kicked_stuck ||
            mesh_service.IsPendingGpuApply(isolated_hole))
        {
          mesh_service.PreferKickPendingGpuQueued(isolated_hole);
        }
      }

      // Era23 I-M9: FirstMesh-class PreferKick every miss-frame (age SLA
      // backup). Miss Ownership SLA P3: SoftDeferEmpty/clnm sticky PreferKick
      // outside class.
      {
        const bool miss_fm_class =
            IsMissFirstMeshClass(missing_visible_mesh, isolated_hole.y, nh);
        const bool coverage_sticky_owned =
            world.GetPhysicsTelemetry().SoftDeferEmptyOwnedN > 0 ||
            world.GetPhysicsTelemetry().ColumnLoadedNoMeshN > 0 ||
            world.GetPhysicsTelemetry().PostLoadRingNotReady > 0;
        if (ShouldPreferKickMissWitnessEarly(
                missing_visible_mesh, miss_fm_class, coverage_sticky_owned))
        {
          if (!(tops_hp || tops_firstmesh_class))
          {
            pin_isolated_miss(110);
          }
          if (queued_stuck || kicked_stuck ||
              mesh_service.IsPendingGpuApply(isolated_hole))
          {
            mesh_service.PreferKickPendingGpuQueued(isolated_hole);
          }
        }
        // FZ2.7-P16 U2: column-owned FirstMesh on miss witness nh≤2.
        if (ShouldEnqueueWitnessOwnedFirstMesh(missing_visible_mesh, nh,
                                               no_drawable))
        {
          const glm::ivec2 miss_xz(isolated_hole.x, isolated_hole.z);
          if (!exec.Scheduler().Contains(miss_xz, ColumnWorkKind::FirstMesh))
          {
            ColumnWorkItem owned{};
            owned.column = miss_xz;
            owned.kind = ColumnWorkKind::FirstMesh;
            owned.priority = 110;
            owned.scan_full_focus = false;
            owned.cy = isolated_hole.y;
            Direct::Submit(Direct::Single, exec, world, owned);
          }
        }
        // I10-C2: nh==0 moving undrawn miss — pin every frame.
        if (ShouldRenewMovingNearMissNh0EveryFrame(moving, missing_visible_mesh,
                                                   nh, no_drawable))
        {
          const bool owned = MissSliceAlreadyOwned(
              mesh_service.IsChunkMeshDirty(isolated_hole),
              mesh_service.IsRemeshAfterApplyPending(isolated_hole),
              mesh_service.HasInflightMeshBuild(isolated_hole),
              mesh_service.IsSoftDeferHeld(isolated_hole),
              mesh_service.IsPendingGpuApply(isolated_hole),
              exec.Scheduler().Contains(
                  glm::ivec2(isolated_hole.x, isolated_hole.z),
                  ColumnWorkKind::FirstMesh),
              mesh_service.HasDrawableGreedyMesh(isolated_hole));
          if (!owned)
          {
            pin_isolated_miss(120);
          }
        }
        // I8-D1: nh≤1 moving miss — bump FirstMesh priority even if ticketed.
        if (ShouldRenewMovingNearMissFirstMesh(moving, missing_visible_mesh, nh,
                                               no_drawable))
        {
          ColumnWorkItem renew{};
          renew.column = glm::ivec2(isolated_hole.x, isolated_hole.z);
          renew.kind = ColumnWorkKind::FirstMesh;
          renew.priority = 118;
          renew.scan_full_focus = false;
          renew.cy = isolated_hole.y;
          Direct::Submit(Direct::Single, exec, world, renew);
        }
        // I9-D1: nh≤1 stuck miss — pin when age>60 frames without owner.
        if (moving && missing_visible_mesh && nh <= 1 && no_drawable &&
            MissWitnessAgeFrames > 60)
        {
          const bool owned = MissSliceAlreadyOwned(
              mesh_service.IsChunkMeshDirty(isolated_hole),
              mesh_service.IsRemeshAfterApplyPending(isolated_hole),
              mesh_service.HasInflightMeshBuild(isolated_hole),
              mesh_service.IsSoftDeferHeld(isolated_hole),
              mesh_service.IsPendingGpuApply(isolated_hole),
              exec.Scheduler().Contains(
                  glm::ivec2(isolated_hole.x, isolated_hole.z),
                  ColumnWorkKind::FirstMesh),
              mesh_service.HasDrawableGreedyMesh(isolated_hole));
          if (!owned)
          {
            pin_isolated_miss(120);
          }
        }
        // Era24 P3 / I-E5: miss_cy>1 residual — pin FirstMesh on witness cy
        // (SoftDefer empty heal must not leave higher-cy hole orphaned).
        const int miss_age_periods_now = MissWitnessAgeFrames / 120;
        const bool stop_miss_heal_ok =
            !pending_near_light ||
            (pending_focus_count <= 2 && MissWitnessAgeFrames > 120);
        const bool force_full_column_pin =
            !moving && stop_miss_heal_ok && MissWitnessAgeFrames > 150 &&
            miss_age_periods_now > MissStuckForcePinPeriod;
        if (missing_visible_mesh && isolated_hole.y > 1 && miss_fm_class)
        {
          ColumnWorkItem pin{};
          pin.column = glm::ivec2(isolated_hole.x, isolated_hole.z);
          pin.kind = ColumnWorkKind::FirstMesh;
          pin.priority = stop_tail_ownership_mode ? 116 : 108;
          // B3: in stop-tail ownership mode we target only pinned column to
          // avoid losing FirstMesh ownership to full-ring admission churn.
          pin.scan_full_focus = !stop_tail_ownership_mode;
          pin.cy = isolated_hole.y;
          // Era22 F2c: when we're about to do a full-column pin, don't enqueue
          // the slice-pin first (scheduler is single-ticket-per-column).
          if (!force_full_column_pin)
          {
            Direct::Submit(Direct::Single, exec, world, pin);
          }
          if (queued_stuck || kicked_stuck)
          {
            mesh_service.PreferKickPendingGpuQueued(isolated_hole);
          }
        }
        // FZ2.7-P17: long stand + sticky miss — column-owned FirstMesh even for
        // cy<=1 when heal_deferred left underfeet orphaned (manual 100413).
        // SRBR-P0: only if the slice is resident (112418 ghost Dirty).
        const bool miss_resident =
            world.GetBlockWorld().GetChunkManager().HasChunk(isolated_hole);
        if (!moving && missing_visible_mesh && no_drawable &&
            MissWitnessAgeFrames > 300 && miss_resident)
        {
          const glm::ivec2 miss_xz(isolated_hole.x, isolated_hole.z);
          if (!exec.Scheduler().Contains(miss_xz, ColumnWorkKind::FirstMesh))
          {
            ColumnWorkItem owned{};
            owned.column = miss_xz;
            owned.kind = ColumnWorkKind::FirstMesh;
            owned.priority = 116;
            owned.scan_full_focus = false;
            owned.cy = isolated_hole.y;
            Direct::Submit(Direct::Single, exec, world, owned);
          }
        }
        if (ShouldGuaranteeResidentWitnessFirstMesh(miss_resident, no_drawable,
                                                    nh, moving))
        {
          const glm::ivec2 gxz(isolated_hole.x, isolated_hole.z);
          const bool owned = MissSliceAlreadyOwned(
              mesh_service.IsChunkMeshDirty(isolated_hole),
              mesh_service.IsRemeshAfterApplyPending(isolated_hole),
              mesh_service.HasInflightMeshBuild(isolated_hole),
              mesh_service.IsSoftDeferHeld(isolated_hole),
              mesh_service.IsPendingGpuApply(isolated_hole),
              world.GetColumnFlowExecutor().Scheduler().Contains(
                  gxz, ColumnWorkKind::FirstMesh),
              mesh_service.HasDrawableGreedyMesh(isolated_hole));
          if (!owned)
          {
            pin_isolated_miss(116);
          }
        }
        // I11-A1: completion drain when schedule_ok but witness !drawable.
        {
          const int schedule_ok =
              world.GetPhysicsTelemetry().MeshDirtyScheduleOkN;
          if (ShouldEscalateMissWitnessCompletionDrain(missing_visible_mesh, nh,
                                                       schedule_ok, no_drawable,
                                                       MissWitnessAgeFrames))
          {
            mesh_drain = std::max(mesh_drain, 16);
            const glm::ivec2 miss_xz_pre(isolated_hole.x, isolated_hole.z);
            const bool miss_already_owned_pre =
                mesh_service.IsChunkMeshDirty(isolated_hole) ||
                exec.Scheduler().Contains(miss_xz_pre,
                                          ColumnWorkKind::FirstMesh);
            const bool miss_pending_gpu_pre =
                mesh_service.IsPendingGpuApply(isolated_hole);
            if (ShouldCarveFocusLitCompletion(
                    world.GetPhysicsTelemetry().RelightFifoN,
                    missing_visible_mesh, nh,
                    world.IsPendingLightBeforeMesh(miss_xz_pre)) &&
                miss_resident && !miss_already_owned_pre &&
                !miss_pending_gpu_pre &&
                !world.HasStablePublishedFaceDebt(isolated_hole))
            {
              mesh_service.MarkDirtyPriority(
                  isolated_hole,
                  MeshRevisionBumpReason::PriorityChunkEmergeRepair);
              if (!exec.Scheduler().Contains(miss_xz_pre,
                                             ColumnWorkKind::FirstMesh))
              {
                ColumnWorkItem fm{};
                fm.column = miss_xz_pre;
                fm.kind = ColumnWorkKind::FirstMesh;
                fm.priority = 118;
                fm.scan_full_focus = false;
                fm.cy = isolated_hole.y;
                Direct::Submit(Direct::Single, exec, world, fm);
              }
            }
            if (ShouldPreferKickMissWitnessGpu(
                    mesh_service.IsPendingGpuApply(isolated_hole)) &&
                (queued_stuck || kicked_stuck))
            {
              mesh_service.PreferKickPendingGpuQueued(isolated_hole);
            }
            pin_isolated_miss(118);
          }
          // Phase 5.7R2: underfeet SLA 8/15; rim 30/60; edge-trigger remesh.
          const int remesh_sla = MissWitnessRemeshAgeSla(moving, nh);
          const glm::ivec2 miss_xz_sla(isolated_hole.x, isolated_hole.z);
          const bool miss_already_owned =
              mesh_service.IsChunkMeshDirty(isolated_hole) ||
              exec.Scheduler().Contains(miss_xz_sla, ColumnWorkKind::FirstMesh);
          const bool miss_pending_gpu =
              mesh_service.IsPendingGpuApply(isolated_hole);
          if (miss_pending_gpu || miss_already_owned ||
              mesh_service.HasDrawableGreedyMesh(isolated_hole))
          {
            MissWitnessRemeshLatched = false;
          }
          if (ShouldRemeshMissWitnessEmptyGpuEdge(
                  missing_visible_mesh, miss_pending_gpu, MissWitnessAgeFrames,
                  remesh_sla, miss_already_owned,
                  exec.Scheduler().Contains(miss_xz_sla,
                                            ColumnWorkKind::FirstMesh),
                  MissWitnessRemeshLatched) &&
              !world.HasStablePublishedFaceDebt(isolated_hole) && miss_resident)
          {
            MissWitnessRemeshLatched = true;
            mesh_service.MarkDirtyPriority(
                isolated_hole,
                MeshRevisionBumpReason::PriorityChunkEmergeRepair);
            ++world.GetPhysicsTelemetryMutable().MissWitnessRemeshN;
            if (!exec.Scheduler().Contains(miss_xz_sla,
                                           ColumnWorkKind::FirstMesh))
            {
              ColumnWorkItem fm{};
              fm.column = miss_xz_sla;
              fm.kind = ColumnWorkKind::FirstMesh;
              fm.priority = 114;
              fm.scan_full_focus = false;
              fm.cy = isolated_hole.y;
              Direct::Submit(Direct::Single, exec, world, fm);
              note_column_flow_drain(2, 1);
            }
          }
          // I12-C1: completion stuck + empty FM → column-owned FirstMesh.
          const int miss_completion_thresh = moving ? 30 : 15;
          if (world.GetPhysicsTelemetry().MissCompletionStuckFrames >
                  miss_completion_thresh &&
              mesh_service.GetLastDirtyFmN() == 0 && schedule_ok < 4 &&
              no_drawable && miss_resident)
          {
            const glm::ivec2 miss_xz(isolated_hole.x, isolated_hole.z);
            if (!exec.Scheduler().Contains(miss_xz, ColumnWorkKind::FirstMesh))
            {
              ColumnWorkItem fm{};
              fm.column = miss_xz;
              fm.kind = ColumnWorkKind::FirstMesh;
              fm.priority = 112;
              fm.scan_full_focus = false;
              fm.cy = isolated_hole.y;
              Direct::Submit(Direct::Single, exec, world, fm);
              note_column_flow_drain(2, 1);
              mesh_service.SetFmDirtyEnqueueReserve(1);
            }
          }
        }
        // I12-D3: stale pinned witness with schedule_ok=0 → re-probe nearest
        // miss.
        int &telemetry_mismatch_frames = RuntimeState_.TelemetryMismatchFrames;
        const auto &stream_telem = world.GetPhysicsTelemetry();
        if (stream_telem.FocusMissingMesh > 0 &&
            stream_telem.NearMeshRepairPressure == 0 && stream_telem.MissHoriz >= 3 &&
            stream_telem.MissHoriz <= 4)
        {
          ++telemetry_mismatch_frames;
        }
        else
        {
          telemetry_mismatch_frames = 0;
        }
        if (ShouldForceMissFinalizeOnTelemetryMismatch(
                stream_telem.FocusMissingMesh > 0, stream_telem.NearMeshRepairPressure > 0,
                stream_telem.MissHoriz, telemetry_mismatch_frames) ||
            ShouldForceMissFinalizeOnStandWitnessStuck(
                !moving, stream_telem.FocusMissingMesh > 0,
                MissWitnessAgeFrames))
        {
          mesh_schedule = std::max(mesh_schedule, 6);
          if (nh <= 2)
          {
            mesh_drain = std::max(mesh_drain, 8);
          }
        }
        const int retire_age =
            (no_drawable && MissWitnessAgeFrames > 180) ? 180 : 300;
        if (world.GetPhysicsTelemetry().MeshDirtyScheduleOkN == 0 &&
            MissWitnessAgeFrames > retire_age && nh >= 3)
        {
          glm::ivec3 reprobe{0};
          if (mesh_service.FindNearestMissingGreedyMesh(world.GetBlockWorld(),
                                                        focus_ground_horiz,
                                                        focus_radius, reprobe))
          {
            world.GetPhysicsTelemetryMutable().MissCx = reprobe.x;
            world.GetPhysicsTelemetryMutable().MissCy = reprobe.y;
            world.GetPhysicsTelemetryMutable().MissCz = reprobe.z;
            ++world.GetPhysicsTelemetryMutable().MissWitnessRetargetN;
          }
        }
        // I11-A3: nh≤4 moving rim — column-owned FirstMesh every 120f.
        int &rim_ownership_cd = RuntimeState_.RimOwnershipCd;
        if (moving && nh <= 4 && no_drawable && miss_resident)
        {
          if (--rim_ownership_cd <= 0)
          {
            rim_ownership_cd = 120;
            const glm::ivec2 miss_xz(isolated_hole.x, isolated_hole.z);
            if (!exec.Scheduler().Contains(miss_xz, ColumnWorkKind::FirstMesh))
            {
              ColumnWorkItem rim_pin{};
              rim_pin.column = miss_xz;
              rim_pin.kind = ColumnWorkKind::FirstMesh;
              rim_pin.priority = 112;
              rim_pin.scan_full_focus = false;
              rim_pin.cy = isolated_hole.y;
              Direct::Submit(Direct::Single, exec, world, rim_pin);
              note_column_flow_drain(2, 1);
            }
          }
        }
      }

      // Era22 I-M8: miss witness age >T (~2 periods / ~4s) → PreferKick
      // witness. Admit bump applied after Finalize (so ComputeMeshWorkAdmission
      // cannot overwrite).
      {
        const int miss_age_periods = MissWitnessAgeFrames / 120;
        if (ShouldMissTimeSlaKick(missing_visible_mesh, miss_age_periods, 2, nh,
                                  moving))
        {
          pin_isolated_miss(114);
          mesh_service.PreferKickPendingGpuQueued(isolated_hole);
          mesh_drain = std::max(mesh_drain, 12);
          if (world.GetPhysicsTelemetry().MeshDirtyScheduleOkN == 0)
          {
            mesh_schedule = std::max(mesh_schedule, 12);
          }
          ++world.GetPhysicsTelemetryMutable().MissSlaKickN;
        }
      }

      // I18-A2: rim ingress markrelit→fm→gpu chain stall → PreferKick +
      // schedule.
      {
        int &rim_chain_stall_frames = RuntimeState_.RimChainStallFrames;
        const auto &chain_telem = world.GetPhysicsTelemetry();
        const bool schedule_starved = chain_telem.MeshDirtyScheduleOkN == 0;
        if (moving && nh >= 2 && nh <= 4 &&
            chain_telem.MarkRelitChainProgressFrames == 0 &&
            chain_telem.DirtyFmN > 0 && chain_telem.FmDirtyToGpuFinishN == 0)
        {
          ++rim_chain_stall_frames;
          const int kick_after = RimChainStallKickFrames(schedule_starved);
          if (rim_chain_stall_frames >= kick_after)
          {
            mesh_service.PreferKickPendingGpuQueued(isolated_hole);
            mesh_drain = std::max(mesh_drain, 8);
            mesh_schedule = std::max(mesh_schedule, 6);
            ++world.GetPhysicsTelemetryMutable().MissSlaKickN;
            rim_chain_stall_frames = 0;
          }
        }
        else
        {
          rim_chain_stall_frames = 0;
        }
        // I18-A3c: consumer-starved rim ingress FM schedule floor.
        // Align with RimIngressFmScheduleFloor (nh≤LitDrawable=4).
        if (moving && nh >= 2 && nh <= kVisualStageLitDrawableHoriz &&
            IsFmConsumerStarved(chain_telem.DirtyFmN,
                                chain_telem.MeshDirtyScheduleOkN))
        {
          const int floor =
              RimIngressFmScheduleFloor(true, nh, chain_telem.DirtyFmN);
          if (floor > 0)
          {
            mesh_schedule = std::max(mesh_schedule, floor);
          }
        }
      }

      // Era22 F2b/F2c: periodic re-enqueue to avoid stuck-hole starvation.
      // Every new 120f "miss period" → FirstMesh scan.
      // After age threshold → additionally pin FirstMesh on the isolated hole.
      const bool stop_miss_heal_ok =
          !pending_near_light ||
          (pending_focus_count <= 2 && MissWitnessAgeFrames > 120);
      if (!moving && stop_miss_heal_ok)
      {
        const int miss_age_periods = MissWitnessAgeFrames / 120;

        if (miss_age_periods > 0 && miss_age_periods > MissStuckSelfHealPeriod)
        {
          MissStuckSelfHealPeriod = miss_age_periods;
          ColumnWorkItem heal_scan{};
          heal_scan.column =
              stop_tail_ownership_mode
                  ? glm::ivec2(isolated_hole.x, isolated_hole.z)
                  : glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z);
          heal_scan.kind = ColumnWorkKind::FirstMesh;
          heal_scan.priority = stop_tail_ownership_mode ? 104 : 90;
          // B3: during stop-tail stuck we switch from ring heal-scan to
          // column ownership so pin ticket is not starved by broad admission.
          heal_scan.scan_full_focus = !stop_tail_ownership_mode;
          // Era22 F2b: use full-height missing slice dirtying, not only
          // remesh-band. This targets stuck unfinished_visual that can span
          // above remesh_max.
          heal_scan.cy = kColumnWorkWholeColumnCy;
          Direct::Submit(Direct::Single, exec, world, heal_scan);
          note_column_flow_drain(3, 3);
        }

        if (MissWitnessAgeFrames > 150 &&
            miss_age_periods > MissStuckForcePinPeriod)
        {
          MissStuckForcePinPeriod = miss_age_periods;
          ColumnWorkItem pin{};
          pin.column = glm::ivec2(isolated_hole.x, isolated_hole.z);
          pin.kind = ColumnWorkKind::FirstMesh;
          pin.priority = stop_tail_ownership_mode ? 124 : 112;
          // B3: full-column pin must keep ownership on isolated hole in
          // stop-tail stuck mode instead of rescanning full focus ring.
          pin.scan_full_focus = !stop_tail_ownership_mode;
          // Full column pin: prevent "single-slice" rebuild that doesn't
          // eliminate focus_missing_mesh for stuck holes.
          pin.cy = kColumnWorkWholeColumnCy;
          Direct::Submit(Direct::Single, exec, world, pin);
          if (stop_tail_ownership_mode)
          {
            note_column_flow_drain(4, 4);
          }
          if (queued_stuck || kicked_stuck)
          {
            mesh_service.PreferKickPendingGpuQueued(isolated_hole);
          }
        }
      }

      const bool stand_rim = !moving && nh <= 3;
      int stand_frames = 0;
      if (stand_rim && no_drawable)
      {
        const bool same_stand = isolated_hole.x == StandRimStickyCx &&
                                isolated_hole.y == StandRimStickyCy &&
                                isolated_hole.z == StandRimStickyCz;
        if (same_stand)
        {
          StandRimStickyFrames = std::min(StandRimStickyFrames + 1, 1000000);
        }
        else
        {
          StandRimStickyCx = isolated_hole.x;
          StandRimStickyCy = isolated_hole.y;
          StandRimStickyCz = isolated_hole.z;
          StandRimStickyFrames = 1;
        }
        stand_frames = StandRimStickyFrames;
        // ColPipe P4: PreferKick if GPU stuck; Dirty only once via pin (not
        // every stand frame).
        if (!tops_hp && stand_frames >= 1)
        {
          pin_isolated_miss(108);
        }
        if (!tops_hp && stand_frames >= 1 && (queued_stuck || kicked_stuck))
        {
          mesh_service.PreferKickPendingGpuQueued(isolated_hole);
        }
      }
      else
      {
        StandRimStickyFrames = 0;
        StandRimStickyCx = StandRimStickyCy = StandRimStickyCz = 0;
      }

      // Cruise / far: Kick prefer only — no Immediate escape (F0 +
      // DesiredStage). Era14.1: sticky≥2 (was ≥5) when not already covered by
      // tops_hp.
      if (!tops_hp && !stand_rim && nh <= 5 && sticky_frames >= 2 &&
          (queued_stuck || kicked_stuck))
      {
        mesh_service.PreferKickPendingGpuQueued(isolated_hole);
      }
      if (!tops_hp && !stand_rim && nh <= 3 && sticky_frames >= 2 &&
          pipeline_idle)
      {
        pin_isolated_miss(106);
      }
    }
    else
    {
      mesh_service.UpdateStickyNearestHole(glm::ivec3(0), false);
      StandRimStickyFrames = 0;
      StandRimStickyCx = StandRimStickyCy = StandRimStickyCz = 0;
    }
    prep_isolated_miss_ms = MeshPrepElapsedMs(isolated_miss_t0);
  }
  else if (fov_unfinished && !phase_abort_heavy)
  {
    auto &exec = world.GetColumnFlowExecutor();
    ColumnWorkItem focus_scan{};
    focus_scan.column = glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z);
    focus_scan.kind = ColumnWorkKind::FirstMesh;
    focus_scan.priority = 90;
    focus_scan.scan_full_focus = true;
    focus_scan.cy = kColumnWorkWholeRemeshBandCy;
    Direct::Submit(Direct::Single, exec, world, focus_scan);
    note_column_flow_drain(moving ? 2 : 3, moving ? 2 : 3);
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.cruise_budget_clamp");
  // P3: soft cruise clamp — underfeet (or nh<=1 ahead under HoleDrain/Deep).
  // Applied next movement tick via PhysicsTelemetry.StreamSpeedClampScale.
  // Input-first: do not brake player when SLA is already broken; flight clamp
  // is softer than ground.
  {
    StreamSpeedClampInput cin{};
    cin.moving = moving;
    cin.missing_underfeet = missing_underfeet;
    cin.border_scale = 1.0f;
    cin.player_sla_broken = IsInputFirstPlayerSlaBroken(
        world.GetLastMovementFrameMs(),
        world.GetPhysicsTelemetry().PlayerLocomotionBlockMs);
    if (moving)
    {
      const glm::ivec3 fb = world.GetPreferredLoadFocusBlock();
      const glm::vec3 focus_pos(static_cast<float>(fb.x),
                                static_cast<float>(fb.y),
                                static_cast<float>(fb.z));
      cin.border_scale =
          SoftBorderSpeedScale(focus_pos, world.GetWorldBorder());
      const int void_near = world.GetPhysicsTelemetry().DarkFaceVoidNearN;
      const std::optional<int> terrain_top =
          world.FindHighestSolidY(fb.x, fb.z);
      const float terrain_y =
          terrain_top.has_value() ? static_cast<float>(*terrain_top) : 0.0f;
      cin.airborne = fb.y > terrain_y + 4.0f;
      cin.low_alt_frontier = void_near > 50 && fb.y < terrain_y + 24.0f;
      if (!missing_underfeet && found_nearest_missing)
      {
        const MeshWorkAdmission &adm_now = mesh_service.GetMeshWorkAdmission();
        const bool hole_mode =
            adm_now.mode == MeshWorkAdmission::Mode::HoleDrain ||
            adm_now.mode == MeshWorkAdmission::Mode::DeepBacklog;
        const int64_t nh = std::max(ChunkRepairAxisDistance(isolated_hole.x, focus_ground_horiz.x),
                     ChunkRepairAxisDistance(isolated_hole.z, focus_ground_horiz.z));
        if (hole_mode && nh <= 1)
        {
          const glm::vec2 vel = world.GetLastMovementDirXz();
          const glm::vec2 to_hole(
              static_cast<float>(isolated_hole.x - focus_ground_horiz.x),
              static_cast<float>(isolated_hole.z - focus_ground_horiz.z));
          const float vel_len = glm::length(vel);
          const float hole_len = glm::length(to_hole);
          if (vel_len > 0.01f && hole_len > 0.01f &&
              glm::dot(vel / vel_len, to_hole / hole_len) > 0.5f)
          {
            cin.hole_towards = true;
          }
        }
      }
    }
    world.GetPhysicsTelemetryMutable().StreamSpeedClampScale =
        ComputeStreamSpeedClampScale(cin);
  }
  const UnderfeetReservation uf_res = EvaluateUnderfeetReservation(
      underfeet_need, !(missing_underfeet || underfeet_undrawn),
      world.GetPhysicsTelemetry().UnderfeetPendingLight);
  world.GetPhysicsTelemetryMutable().GpuKickPostDrainN = 0;
  world.GetPhysicsTelemetryMutable().GpuKickSkipNoQueuedN = 0;
  const bool rim_only_visible_miss = missing_visible_mesh &&
                                     nearest_miss_h >= 3 && !visual_holes &&
                                     !missing_underfeet;
  {
    const auto calm_cap = EvaluateIdleMeshDrainCap(IdleMeshDrainCapInput{
        moving, missing_visible_mesh, rim_only_visible_miss,
        pending_focus_count, black_sticky, not_ready_early, last_frame_ms,
        mesh_drain, mesh_schedule});
    if (calm_cap.active)
    {
      mesh_drain = calm_cap.mesh_drain;
      mesh_schedule = calm_cap.mesh_schedule;
      if (calm_cap.snapshot_budget_ms > 0.0)
      {
        mesh_service.SetMeshSnapshotBudgetMs(calm_cap.snapshot_budget_ms);
      }
      if (calm_cap.emerge_total_budget_ms > 0.0)
      {
        mesh_service.SetMeshEmergeTotalBudgetMs(
            calm_cap.emerge_total_budget_ms);
        clamp_emerge_to_phase();
      }
      sync_cap = std::min(sync_cap < 0 ? 0 : sync_cap, calm_cap.sync_cap);
      sync_budget_ms = std::min(sync_budget_ms, calm_cap.sync_budget_ms);
    }
  }
  ApplyUnderfeetReservationFloors(mesh_drain, mesh_schedule, uf_res);
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.column_flow_drain");
  // I9-C2: cruise FM starvation — ColumnFlow drain + underfeet FirstMesh nudge.
  if (moving && !visual_holes && mesh_service.GetLastDirtyFmN() == 0 &&
      mesh_service.GetLastMeshDirtyScheduleOkN() < 4)
  {
    note_column_flow_drain(std::max(column_flow_drain_n, 2), 2);
    Direct::Submit(Direct::Single, world.GetColumnFlowExecutor(), world,
        glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z),
        ColumnWorkKind::FirstMesh, 105);
  }
  // F0: drain-first — ColumnFlow DrainBudget before GPU consume so PreferKick
  // from MarkRelit/tickets lands in the same frame (Sodium one-owner).
  // Single Seam MarkDirty window: DrainRemeshSeamBudget here only (mid-frame
  // sites Enqueue RemeshSeam without SyncIdle MarkDirty).
  if (phase_abort_heavy)
  {
    // Phase 5.3.1 ColumnFlowAbortFirstMesh + Phase 5.4.2 sticky rim → drain≥2.
    if (abort_needs_drip)
    {
      const bool sticky_rim =
          world.GetPhysicsTelemetry().FocusMissingMesh > 0 &&
          nearest_miss_h <= 4;
      column_flow_drain_n = std::max(column_flow_drain_n, sticky_rim ? 2 : 1);
      column_flow_admit_batch =
          std::max(column_flow_admit_batch, sticky_rim ? 2 : 1);
    }
    else if (presentable_carve)
    {
      // Keep a small ColumnFlow feed alive for presentable repair debt. The
      // mesh schedule floor below cannot service a black slice whose ticket
      // has not yet transferred it into Dirty.
      column_flow_drain_n = std::clamp(std::max(column_flow_drain_n, 1), 1, 2);
      column_flow_admit_batch = 1;
    }
    else
    {
      column_flow_drain_n = 0;
      column_flow_admit_batch = 0;
    }
  }
  {
    auto &exec = world.GetColumnFlowExecutor();
    const auto column_flow_t0 = std::chrono::high_resolution_clock::now();
    const int drain_n = (phase_abort_heavy && !abort_needs_drip)
                            ? (presentable_carve ? column_flow_drain_n : 0)
                            : std::max(1, column_flow_drain_n);
    if (ColumnFrameObservation::Path())
      ColumnFrameObservation::Read(world, ColumnFrameObservation::Flow, drain_n, column_flow_admit_batch, world.DeferredRelightRetries.FrontJobId());
    world.GetPhysicsTelemetryMutable().ColumnFlowDrainedN =
        exec.DrainBudget(world, drain_n, focus_ground_horiz, focus_radius,
                         column_flow_admit_batch);
    const int seam_budget =
        phase_abort_heavy
            ? 0
            : (!moving
                   ? idle_seam_budget_this_frame
                   : std::clamp(
                         2 + (black_sticky > 0 ? black_sticky : 0) +
                             (world.GetPhysicsTelemetry().DarkFaceNearN > 200
                                  ? 2
                                  : 0),
                         1, 8));
    if (seam_budget > 0)
    {
      exec.DrainRemeshSeamBudget(world, seam_budget);
    }
    prep_column_flow_drain_ms = MeshPrepElapsedMs(column_flow_t0);
  }
  int gpu_consume_done = 0;
  {
    // Sysreset v3: one telem reset for all Consume calls this emerge frame.
    mesh_service.GetCache().ResetGpuConsumeTelemForFrame();
    const MeshWorkAdmission &early_adm = mesh_service.GetMeshWorkAdmission();
    const int consume_drain = FinalizeDrain(mesh_drain, early_adm);
    if ((world.IsEnterLitGateActive() || world.IsEnterSessionActive()) &&
        mesh_service.GetMeshCompletedSize() > 0 && consume_drain <= 0 &&
        IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
      CubatariumLogInfo(
          "EnterMeshConsumerWitness",
          "completed_queue_without_drain count=" +
              std::to_string(mesh_service.GetMeshCompletedSize()) +
              " warmup=" + std::to_string(enter_warmup_active) +
              " phase_abort=" + std::to_string(phase_abort_heavy));
    const int relight_fifo_n = world.GetPhysicsTelemetry().RelightFifoN;
    const int consume_gpu_base =
        std::max(early_adm.gpu_apply_max,
                 std::max(3, std::max(mesh_drain, mesh_schedule)));
    const int underfeet_apply_nh = missing_underfeet ? 0 : 99;
    int consume_gpu = LandRelightGpuApplyFloor(
        relight_fifo_n, pending_focus_count, consume_gpu_base);
    consume_gpu = NearUnderfeetGpuApplyFloor(
        missing_underfeet, underfeet_apply_nh,
        world.GetPhysicsTelemetry().UnderfeetPendingLight, consume_gpu);
    double consume_budget =
        mesh_service.GetMeshEmergeTotalBudgetMs() * early_adm.gpu_budget_frac;
    // S7 single ledger: no independent 6ms floor — clamp to emerge leftover.
    if (consume_budget < 1.0)
      consume_budget = 1.0;
    // I18-P5: idle vertex-pool upload diet — cap GPU finish when stream calm.
    if (!moving && !visual_holes && !missing_underfeet &&
        world.GetPhysicsTelemetry().StreamPressure == 0 &&
        world.GetTimeSinceMotionSec() > 3.0)
    {
      consume_gpu = std::min(consume_gpu, 2);
      consume_budget = std::min(consume_budget, 4.0);
    }
    if (mesh_service.GetPendingCaptureCount() > 8 ||
        mesh_service.GetCache().GetFmDirtyGpuWatchCount() > 4)
    {
      consume_gpu = std::max(consume_gpu, 4);
      // Sysreset v3: no independent 6ms floor over emerge_cap — clamp to
      // leftover.
      const double left = UFrameDeadline::Get().RemainingMs();
      consume_budget =
          std::min(std::max(consume_budget, 2.0), std::max(1.0, left * 0.5));
    }
    // R4.5.2 / R4.6.2 / Phase 5.3.2: PreferKick near-miss; allow under abort
    // when SoftDefer stuck / empty backlog (rate-limited with stuck escapes).
    const auto &pt_kick = world.GetPhysicsTelemetry();
    const bool near_miss_finish =
        (missing_visible_mesh || pt_kick.FocusMissingMesh > 0) &&
        nearest_miss_h >= 0 && nearest_miss_h <= 4 &&
        (!phase_abort_heavy || pt_kick.SoftDeferEmptyStuckN > 0 ||
         EmptyBacklogN(pt_kick) >= 8);
    if (near_miss_finish && stuck_escape_fm_budget > 0 &&
        (pending_gpu_n > 0 || mesh_service.GetPendingGpuQueuedCount() > 0))
    {
      consume_gpu = std::max(consume_gpu, 4);
      const double left = UFrameDeadline::Get().RemainingMs();
      consume_budget =
          std::min(std::max(consume_budget, 2.0), std::max(1.0, left * 0.5));
      const glm::ivec3 hole =
          found_nearest_missing ? isolated_hole : focus_ground_horiz;
      if (mesh_service.IsPendingGpuQueued(hole) ||
          mesh_service.IsPendingGpuApply(hole) ||
          mesh_service.IsPendingGpuKickedOrDispatched(hole))
      {
        mesh_service.PreferKickPendingGpuQueued(hole);
        --stuck_escape_fm_budget;
      }
      if (stuck_escape_fm_budget > 0 &&
          mesh_service.GetLiveDirtyFirstMeshCount() == 0 &&
          mesh_service.IsSoftDeferHeld(hole))
      {
        mesh_service.MarkDirtyPriority(
            hole, MeshRevisionBumpReason::PriorityChunkEmergeRepair);
        --stuck_escape_fm_budget;
      }
    }
    if (ColumnFrameObservation::Path())
      ColumnFrameObservation::Read(world, ColumnFrameObservation::PreGpu, consume_drain, consume_gpu, world.DeferredRelightRetries.FrontJobId());
    if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::PreGpu,consume_drain);
    gpu_consume_done = mesh_service.ConsumeGpuApplyBacklog(
        world.GetBlockWorld(), registry, consume_drain, consume_gpu,
        consume_budget);
    if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Direct);
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.admission_finalize");
  // E1/F0: Finalize on post-drain pending; floors above only propose.
  {
    pending_gpu_n = mesh_service.GetPendingGpuAppliesCount();
    MeshWorkAdmissionInput ain{};
    ain.pending_gpu = pending_gpu_n;
    ain.pending_gpu_queued = mesh_service.GetPendingGpuQueuedCount();
    ain.pending_gpu_kicked = mesh_service.GetPendingGpuKickedCount();
    ain.visual_holes = visual_holes || missing_visible_mesh ||
                       world.GetPhysicsTelemetry().FocusMissingMesh > 0;
    ain.rim_hole_pressure = world.GetPhysicsTelemetry().RimHolePressure > 0;
    ain.missing_underfeet = missing_underfeet;
    ain.moving = moving;
    ain.pending_light_near = pending_focus_count;
    ain.unfinished_visual = world.GetPhysicsTelemetry().UnfinishedVisual;
    ain.prev_mode = static_cast<uint8_t>(LastBudget.AdmissionMode);
    ain.dual_lane_rr_token = DualLaneRrToken_;
    ain.ring_depth = UGpuMeshPipeline::kReadbackRing;
    // K3: rim mh for remesh band when pending cooled.
    if (found_nearest_missing)
    {
      ain.nearest_miss_horiz =
          std::max(ChunkRepairAxisDistance(isolated_hole.x, focus_ground_horiz.x),
                   ChunkRepairAxisDistance(isolated_hole.z, focus_ground_horiz.z));
      ain.nearest_miss_cy = isolated_hole.y;
    }
    else
    {
      ain.nearest_miss_horiz = world.GetPhysicsTelemetry().MissHoriz;
      ain.nearest_miss_cy = world.GetPhysicsTelemetry().MissCy;
    }
    ain.enter_lit_gate = world.IsEnterLitGateActive();
    ain.remesh_queue_n = mesh_service.GetLastDirtyRemeshN();
    ain.dirty_fm_n = std::max(mesh_service.GetLastDirtyFmN(),
                              mesh_service.GetLiveDirtyFirstMeshCount());
    if (world.GetPhysicsTelemetry().FmDirtyEnqueueN > 0 &&
        !world.IsEnterLitGateActive())
    {
      ain.dirty_fm_n =
          std::max(ain.dirty_fm_n, world.GetPhysicsTelemetry().FmDirtyEnqueueN);
    }
    ain.mesh_schedule_ok_n = mesh_service.GetLastMeshDirtyScheduleOkN();
    ain.no_mesh_n = ain.unfinished_visual;
    ain.column_loaded_no_mesh_n =
        world.GetPhysicsTelemetry().ColumnLoadedNoMeshN;
    ain.dark_face_stale_near_n = world.GetPhysicsTelemetry().DarkFaceStaleNearN;
    ain.visible_black_fully_dark_repair_n =
        world.GetPhysicsTelemetry().VisibleBlackFullyDarkRepairN;
    ain.visible_black_focus_n = world.GetPhysicsTelemetry().VisibleBlackFocusN;
    ain.visible_black_no_ticket_n =
        world.GetPhysicsTelemetry().VisibleBlackNoTicketN;
    ain.visible_black_stalled_n =
        world.GetPhysicsTelemetry().VisibleBlackStalledN;
    ain.miss_witness_age_frames = MissWitnessAgeFrames;
    ain.softdefer_empty_owned_n =
        world.GetPhysicsTelemetry().SoftDeferEmptyOwnedN;
    ain.post_load_ring_not_ready =
        world.GetPhysicsTelemetry().PostLoadRingNotReady;
    ain.empty_backlog_n = EmptyBacklogN(world.GetPhysicsTelemetry());
    {
      const uint64_t dropped_now = world.GetPhysicsTelemetry().DirtyDropped;
      ain.dirty_dropped_recent = static_cast<int>(std::min<uint64_t>(
          100000ull, dropped_now - LastDirtyDroppedForAdmit_));
      LastDirtyDroppedForAdmit_ = dropped_now;
    }
    MeshWorkAdmission adm = ComputeMeshWorkAdmission(ain, AdmissionState_);
    {
      const auto &tune = URuntimeTuning::Get();
      const auto &pt = world.GetPhysicsTelemetry();
      RemeshAdmitBackpressureInput bin{};
      bin.stream_pressure = pt.StreamPressure;
      bin.fifo_n = pt.RelightFifoN;
      bin.dirty_n = static_cast<int>(pending_dirty);
      bin.relight_fifo_soft_cap = tune.RelightFifoSoftCap;
      bin.dirty_thrash_soft_cap = tune.DirtyThrashSoftCap;
      bin.fifo_admit_frac = tune.RelightFifoAdmitFrac;
      bin.admit_cap_red = tune.DirtyAdmitCapRed;
      bin.admit_cap_yellow = tune.DirtyAdmitCapYellow;
      bin.miss_active =
          visual_holes || missing_visible_mesh || missing_underfeet;
      bin.remesh_queue_n = mesh_service.GetLastDirtyRemeshN();
      bin.protect_lit_settle_remesh = adm.protect_lit_settle_remesh;
      ApplyRemeshAdmitBackpressure(adm, bin);
    }
    DualLaneRrToken_ = adm.dual_lane_rr_token_next;
    mesh_service.SetMeshWorkAdmission(adm);
    mesh_schedule = FinalizeSchedule(mesh_schedule, adm);
    mesh_drain = FinalizeDrain(mesh_drain, adm);
    // Era22 I-A1: post-Finalize async floor under miss|UV (TD-027 intent).
    {
      const int uv = world.GetPhysicsTelemetry().UnfinishedVisual;
      const int floor = AsyncScheduleFloorUnderMiss(missing_visible_mesh ||
                                                    fov_unfinished || uv > 0);
      if (floor > 0)
      {
        mesh_schedule = std::max(mesh_schedule, floor);
      }
    }
    // Era22 I-M8: FocusIngress admit bump after Finalize (age SLA).
    {
      const int miss_age_periods = MissWitnessAgeFrames / 120;
      const int64_t nh_kick = have_nearest_missing
              ? std::max(ChunkRepairAxisDistance(isolated_hole.x, focus_ground_horiz.x),
                         ChunkRepairAxisDistance(isolated_hole.z, focus_ground_horiz.z))
              : 99;
      if (ShouldMissTimeSlaKick(missing_visible_mesh, miss_age_periods, 2,
                                nh_kick, moving))
      {
        MeshWorkAdmission bumped = adm;
        bumped.dirty_admit_budget = std::max(bumped.dirty_admit_budget, 2);
        bumped.softdefer_requeue = std::max(bumped.softdefer_requeue, 1);
        bumped.first_mesh_schedule = std::max(bumped.first_mesh_schedule, 6);
        ++world.GetPhysicsTelemetryMutable().MissSlaKickN;
        {
          const auto &tune = URuntimeTuning::Get();
          const auto &pt = world.GetPhysicsTelemetry();
          RemeshAdmitBackpressureInput bin{};
          bin.stream_pressure = pt.StreamPressure;
          bin.fifo_n = pt.RelightFifoN;
          bin.dirty_n = static_cast<int>(pending_dirty);
          bin.relight_fifo_soft_cap = tune.RelightFifoSoftCap;
          bin.dirty_thrash_soft_cap = tune.DirtyThrashSoftCap;
          bin.fifo_admit_frac = tune.RelightFifoAdmitFrac;
          bin.admit_cap_red = tune.DirtyAdmitCapRed;
          bin.admit_cap_yellow = tune.DirtyAdmitCapYellow;
          bin.miss_active =
              visual_holes || missing_visible_mesh || missing_underfeet;
          bin.remesh_queue_n = mesh_service.GetLastDirtyRemeshN();
          bin.protect_lit_settle_remesh = bumped.protect_lit_settle_remesh;
          ApplyRemeshAdmitBackpressure(bumped, bin);
        }
        mesh_service.SetMeshWorkAdmission(bumped);
        mesh_schedule = std::max(mesh_schedule, 12);
      }
    }
    {
      const auto &pt = world.GetPhysicsTelemetry();
      const int stale_keep = pt.DarkFaceStaleNearN > 200 ? 3 : 2;
      mesh_service.SetStarveRemeshKeepHoriz(
          std::max(adm.starve_remesh_horiz, stale_keep));
    }
    if ((visual_holes || missing_underfeet || missing_visible_mesh ||
         world.GetPhysicsTelemetry().FocusMissingMesh > 0) &&
        adm.mode != MeshWorkAdmission::Mode::Normal)
    {
      mesh_service.SetStarveRemeshForHoles(true);
    }
    if (!phase_abort_heavy && adm.promote_relight > 0)
    {
      auto &exec = world.GetColumnFlowExecutor();
      exec.RequestPromoteRelight(
          glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z), 95);
      // Async FIFO only — never sync RelightTerrainColumn on moving hot path.
      exec.DrainIdlePendingLight(world, focus_ground_horiz, focus_radius,
                                 adm.promote_relight, /*allow_sync=*/false,
                                 last_frame_ms, pending_focus_count,
                                 missing_visible_mesh);
    }
    if (adm.mode == MeshWorkAdmission::Mode::HoleDrain ||
        adm.mode == MeshWorkAdmission::Mode::DeepBacklog)
    {
      // MissOwn VB P0: MaxOutside under real coverage debt only (not bare
      // miss). Rim ahead P0: also drip when rim cruise feeds load/FM before
      // sticky debt.
      const auto &pt_rim = world.GetPhysicsTelemetry();
      const bool rim_mesh_debt = pt_rim.ColumnLoadedNoMeshN > 0 ||
                                 pt_rim.PostLoadRingNotReady > 0 ||
                                 pt_rim.SoftDeferEmptyOwnedN > 0;
      const int64_t miss_h_rim = found_nearest_missing
              ? std::max(ChunkRepairAxisDistance(isolated_hole.x, focus_ground_horiz.x),
                         ChunkRepairAxisDistance(isolated_hole.z, focus_ground_horiz.z))
              : pt_rim.MissHoriz;
      const int stream_or_prefetch =
          pt_rim.PrefetchVisualOps + pt_rim.StreamLoads;
      const int dirty_fm_rim =
          std::max(mesh_service.GetLastDirtyFmN(), pt_rim.DirtyFmN);
      const bool rim_cruise_drip = ShouldDripOutsideFocusMeshOnRimCruise(
          moving, miss_h_rim, pt_rim.RimHolePressure > 0, stream_or_prefetch,
          dirty_fm_rim, pt_rim.MeshDirtyScheduleOkN);
      mesh_service.SetMaxOutsideFocusMeshPerFrame(
          (rim_mesh_debt || rim_cruise_drip) ? 1 : 0);
      // F3: prune remesh Dirty flood every HoleDrain frame (keep_h=1; 2 when
      // deep RemeshQ).
      if (pending_dirty > 200 &&
          (visual_holes || missing_visible_mesh || missing_underfeet))
      {
        const int keep_h = mesh_service.GetLastDirtyRemeshN() > 40 ? 2 : 1;
        mesh_service.DropRemeshDirtyBeyondRadius(focus_ground_horiz, keep_h,
                                                 /*keep_cy=*/kNoChunkSlice,
                                                 /*remesh_only=*/true);
      }
      // J2/K1 / Era14.1 A2: under miss never clamp SoftDeferHeld requeue below
      // 1 (was unconditional min(...,1) which could zero via prior adm=0).
      if ((pending_async >= 12 || pending_gpu_n >= 12) && gpu_consume_done > 0)
      {
        MeshWorkAdmission cut = adm;
        const int floor_rq = missing_visible_mesh ? 1 : 0;
        cut.softdefer_requeue =
            std::max(floor_rq, std::min(cut.softdefer_requeue, 1));
        mesh_service.SetMeshWorkAdmission(cut);
      }
    }
    if (repair_debt_reinforce)
    {
      // The regular backpressure policy caps remesh at 2–3 during a dirty,
      // high-pressure cruise. Under measured black repair debt, keep four
      // remesh slots and a bounded aggregate schedule floor so the repair lane
      // can make progress while the normal phase budget remains active.
      MeshWorkAdmission repair_adm = mesh_service.GetMeshWorkAdmission();
      repair_adm.remesh_schedule = std::max(repair_adm.remesh_schedule, 4);
      repair_adm.max_schedule =
          std::max(repair_adm.max_schedule,
                   repair_adm.first_mesh_schedule + repair_adm.remesh_schedule);
      mesh_service.SetMeshWorkAdmission(repair_adm);
      adm = repair_adm;
      mesh_schedule = std::max(mesh_schedule, presentable_floor);
      mesh_drain = std::max(mesh_drain, presentable_floor);
    }
    LastBudget.MaxMeshSchedule = mesh_schedule;
    LastBudget.MaxMeshDrain = mesh_drain;
    LastBudget.AdmissionMode = static_cast<int>(adm.mode);
    LastBudget.DirtyAdmitBudget = adm.dirty_admit_budget;
    LastBudget.GpuApplyMax = adm.gpu_apply_max;
    {
      auto &pt = world.GetPhysicsTelemetryMutable();
      pt.DirtyAdmitBudgetEnd = adm.dirty_admit_budget;
      pt.FirstMeshScheduleCap = adm.first_mesh_schedule;
      pt.RemeshScheduleCap = adm.remesh_schedule;
      pt.RemeshProtectLitSettleN = adm.protect_lit_settle_remesh ? 1 : 0;
      if (adm.admission_carve_out)
      {
        pt.AdmissionCarveOut = 1;
        ++pt.AdmissionCarveOutFrames;
      }
      else
      {
        pt.AdmissionCarveOut = 0;
      }
      pt.StopVbDrainFrames =
          std::max(adm.stop_vb_drain_frames_report, pt.StopVbDrainFrames);
      pt.StopVbBudgetActive = adm.stop_vb_budget_active;
    }
  }
  // I4b: re-assert calm dirty_tick caps after Finalize — admission floors must
  // not restore drain/schedule/emerge budget on clean stand.
  {
    const auto calm_cap = EvaluateIdleMeshDrainCap(IdleMeshDrainCapInput{
        moving, missing_visible_mesh, rim_only_visible_miss,
        pending_focus_count, black_sticky, not_ready_early, last_frame_ms,
        mesh_drain, mesh_schedule});
    if (calm_cap.active)
    {
      mesh_drain = calm_cap.mesh_drain;
      mesh_schedule = calm_cap.mesh_schedule;
      LastBudget.MaxMeshSchedule = mesh_schedule;
      LastBudget.MaxMeshDrain = mesh_drain;
      if (calm_cap.snapshot_budget_ms > 0.0)
      {
        mesh_service.SetMeshSnapshotBudgetMs(calm_cap.snapshot_budget_ms);
      }
      if (calm_cap.emerge_total_budget_ms > 0.0)
      {
        mesh_service.SetMeshEmergeTotalBudgetMs(
            calm_cap.emerge_total_budget_ms);
        clamp_emerge_to_phase();
      }
      sync_cap = std::min(sync_cap < 0 ? 0 : sync_cap, calm_cap.sync_cap);
      sync_budget_ms = std::min(sync_budget_ms, calm_cap.sync_budget_ms);
    }
  }
  ApplyUnderfeetReservationFloors(mesh_drain, mesh_schedule, uf_res);
  mesh_service.SetPendingLightFocusPressure(pending_focus_count);
  // Phase 5.4.2 MissWitnessScheduleFloor: dirty_fm starved -> schedule>=1
  // before AbortDripN reinforce (keeps PreferKick / SoftDefer intent alive).
  if (world.GetPhysicsTelemetry().FocusMissingMesh > 0 &&
      mesh_service.GetLastDirtyFmN() > 0 &&
      mesh_service.GetLastMeshDirtyScheduleOkN() == 0)
  {
    mesh_schedule = std::max(mesh_schedule, 1);
  }
  if (phase_abort_heavy)
  {
    // Reinforce AbortDripCap after late floors (calm/alpha must not starve
    // drip). Repair debt also survives this final clamp, even without a missing
    // mesh.
    const bool presentable_reinforce =
        world.GetPhysicsTelemetry().FocusMissingMesh > 0 || missing_underfeet ||
        world.GetPhysicsTelemetry().SoftDeferEmptyStuckN > 0 ||
        world.GetPhysicsTelemetry().EnterSettleSoftForceWithDebt != 0 ||
        repair_debt_reinforce;
    const int presentable_floor =
        repair_debt_reinforce ? 6 : (presentable_reinforce ? 2 : 0);
    if (abort_needs_drip || presentable_reinforce)
    {
      const int drip =
          abort_needs_drip
              ? AbortDripN(world.GetPhysicsTelemetry(), nearest_miss_h,
                           MissWitnessAgeFrames, missing_underfeet)
              : presentable_floor;
      const int carve = std::max(drip, presentable_floor);
      mesh_schedule = std::max(std::min(mesh_schedule, carve), carve);
      mesh_drain = std::max(std::min(mesh_drain, carve), carve);
    }
    else
    {
      mesh_schedule = 0;
      mesh_drain = 0;
      idle_abort = true;
    }
    LastBudget.MaxMeshSchedule = mesh_schedule;
    LastBudget.MaxMeshDrain = mesh_drain;
  }
  // A29 U1: after AbortDrip crush, restore burst schedule under coverage
  // backlog so Cache min(mesh_schedule, adm.max) is not stuck at drip≈2–4.
  {
    const auto &pt_cov = world.GetPhysicsTelemetry();
    if (pt_cov.FocusMissingMesh > 0 && (pt_cov.ColumnLoadedNoMeshN >= 24 ||
                                        mesh_service.GetLastDirtyFmN() >= 64 ||
                                        pt_cov.SoftDeferEmptyStuckN >= 32))
    {
      const int burst =
          pt_cov.SoftDeferEmptyStuckN >= 32 || pt_cov.ColumnLoadedNoMeshN >= 64
              ? 16
              : 12;
      mesh_schedule = std::max(mesh_schedule, burst);
      mesh_drain = std::max(mesh_drain, burst);
      LastBudget.MaxMeshSchedule = mesh_schedule;
      LastBudget.MaxMeshDrain = mesh_drain;
    }
  }
  mesh_service.SetVisibleBlackNoTicketPressure(
      world.GetPhysicsTelemetry().VisibleBlackNoTicketN);
  mesh_service.SetVisibleBlackFocusPressure(
      world.GetPhysicsTelemetry().VisibleBlackFocusN);
  mesh_service.SetEnterFovLitPressure(world.IsEnterFovLitPassActive());
  mesh_service.SetColumnLoadedNoMeshPressure(
      world.GetPhysicsTelemetry().ColumnLoadedNoMeshN);
  SoftDeferPolicy.underfeet_exit_blocked =
      world.IsEnterLitGateActive() && !world.IsEnterUnderfeetPresentReady();
  mesh_service.SetEnterUnderfeetExitBlocked(SoftDeferPolicy.underfeet_exit_blocked);
  {
    const int dirty_fm_pre_rebuild = mesh_service.GetLastDirtyFmN();
    int fm_reserve =
        ShouldDeferFmDirtyEnqueueReserve(world.IsEnterLitGateActive(),
                                         mesh_service.IsEnterLitQuiesce(),
                                         world.IsEnterFovLitPassActive())
            ? 0
            : ComputeFmDirtyEnqueueReserve(
                  std::max(FmEnqueuePrior,
                           std::max(DirtyFmPrior, dirty_fm_pre_rebuild)),
                  ScheduleOkPrior);
    // Phase 5.6.2: keep-ring FM reserve survives abort without AbortDripN
    // raise.
    const auto &pt = world.GetPhysicsTelemetry();
    const int keep_empty = PresentableBandEmptyPressure(
        pt.UnfinishedVisual, pt.ColumnLoadedNoMeshN,
        static_cast<int>(std::min<uint64_t>(pt.ChunkNotReady, 1000ull)),
        EnterVisualWorkRadiusChunks(), pt.SoftDeferEmptyStuckHoriz,
        pt.MissHoriz);
    fm_reserve = ComputeKeepRingFmDirtyEnqueueReserve(
        fm_reserve, pt.FocusMissingMesh > 0, EmptyBacklogN(pt),
        pt.EnterSettleSoftForceWithDebt != 0, pt.SoftDeferEmptyStuckN,
        keep_empty);
    mesh_service.SetFmDirtyEnqueueReserve(fm_reserve);
    world.GetPhysicsTelemetryMutable().FmDirtyEnqueueReserveN = fm_reserve;
  }
  mesh_service.SetFz2DeferGated(URuntimeTuning::Get().Fz2DeferGated);
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.final_work_limits");
  // F0: SyncRebuild always off in TickMeshEmerge. Dig/edit uses
  // RebuildChunkImmediate (PlayerRelightMeshBurst); SyncRebuild was still
  // burning 100–200ms whenever burst frames were non-zero on cruise.
  sync_cap = 0;
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.output_backpressure");
  // Final output-pipeline backpressure fence. ComputeMeshWorkAdmission is
  // followed by miss, coverage, abort and underfeet floors above; those may
  // deliberately raise the proposed schedule again. Bound the actual work
  // after those policy layers, accounting for jobs that have not reached the
  // GPU queue yet so a just-drained queue cannot immediately refill in a burst.
  {
    const size_t queued_gpu = mesh_service.GetPendingGpuAppliesCount();
    const int async_builder_inflight =
        std::max(0, mesh_service.GetCache().GetAsyncBuilderInFlightCount());
    const int gpu_extract_inflight = static_cast<int>(std::min<size_t>(
        mesh_service.GetCache().GetGpuExtractInFlightCount(), INT_MAX));
    const int async_inflight =
        std::max(0, mesh_service.GetAsyncInFlightCount());
    const int capture_pending =
        std::max(0, mesh_service.GetPendingCaptureCount());
    const size_t completed_waiting =
        mesh_service.GetCache().GetMeshCompletedSize();
    // PendingGpuApplies owns GPU extractions through completion. The legacy
    // async aggregate also includes GpuExtractInFlight for those coordinates,
    // so count only CPU builder jobs beside pending GPU applies.
    const size_t pipeline_outstanding =
        queued_gpu + static_cast<size_t>(async_builder_inflight) +
        static_cast<size_t>(capture_pending) + completed_waiting;
    const UnifiedAdmissionPools pools{};
    constexpr int kBackpressuredScheduleCap = 4;
    const size_t output_slot_limit =
        static_cast<size_t>(pools.queued_output_slots);
    const int output_headroom =
        pipeline_outstanding >= output_slot_limit
            ? 0
            : static_cast<int>(output_slot_limit - pipeline_outstanding);
    const size_t backpressure_threshold =
        output_slot_limit > static_cast<size_t>(kBackpressuredScheduleCap)
            ? output_slot_limit - static_cast<size_t>(kBackpressuredScheduleCap)
            : 0;
    if (idle_abort && mesh_schedule == 0 && mesh_drain == 0)
    {
      const auto progress = MeshProgressOnIdleAbort(
          mesh_service.GetMeshWorkAdmission(), world.GetStreamingFrameEpoch(),
          initial_mesh_schedule, initial_mesh_drain, mesh_service.GetDirtyCount() != 0,
          completed_waiting != 0 || queued_gpu != 0, pipeline_outstanding >= backpressure_threshold);
      mesh_schedule = LastBudget.MaxMeshSchedule = progress.schedule;
      mesh_drain = LastBudget.MaxMeshDrain = progress.drain;
      world.GetPhysicsTelemetryMutable().MeshAbortProgressGranted =
          mesh_schedule != 0 || mesh_drain != 0;
    }
    // Leave room for first meshes on approach before the pipeline clamp.
    // The usual output, admission, horizontal and capture limits still apply.
    if (approach_floor > mesh_schedule && pipeline_outstanding < backpressure_threshold)
    {
      mesh_schedule = LastBudget.MaxMeshSchedule = approach_floor;
      if (idle_abort)
        world.GetPhysicsTelemetryMutable().MeshAbortProgressGranted = true;
    }
    const size_t requested_schedule =
        static_cast<size_t>(std::max(0, mesh_schedule));
    const bool output_backpressure_active =
        pipeline_outstanding >= backpressure_threshold ||
        pipeline_outstanding + requested_schedule > output_slot_limit;
    auto &pipeline_telem = world.GetPhysicsTelemetryMutable();
    pipeline_telem.MeshPipelinePendingGpuN =
        static_cast<int>(std::min<size_t>(queued_gpu, INT_MAX));
    pipeline_telem.MeshPipelineAsyncInFlightN = async_inflight;
    pipeline_telem.MeshPipelineAsyncBuilderInFlightN = async_builder_inflight;
    pipeline_telem.MeshPipelineGpuExtractInFlightN = gpu_extract_inflight;
    pipeline_telem.MeshPipelineCapturePendingN = capture_pending;
    pipeline_telem.MeshPipelineCompletedWaitingN =
        static_cast<int>(std::min<size_t>(completed_waiting, INT_MAX));
    pipeline_telem.MeshPipelineOutstandingN =
        static_cast<int>(std::min<size_t>(pipeline_outstanding, INT_MAX));
    pipeline_telem.MeshPipelineOutputSlots =
        static_cast<int>(std::min<size_t>(output_slot_limit, INT_MAX));
    pipeline_telem.MeshPipelineOutputHeadroomN = output_headroom;
    pipeline_telem.MeshPipelineBackpressureActive =
        output_backpressure_active ? 1 : 0;
    pipeline_telem.MeshPipelineBackpressureReason =
        (pipeline_outstanding >= backpressure_threshold ? 1 : 0) |
        (pipeline_outstanding + requested_schedule > output_slot_limit ? 2 : 0);
    pipeline_telem.MeshPipelineScheduleRequestedN =
        static_cast<int>(std::min<size_t>(requested_schedule, INT_MAX));
    pipeline_telem.MeshPipelineAdmissionScheduleCapN =
        std::max(0, mesh_service.GetMeshWorkAdmission().max_schedule);
    pipeline_telem.MeshPipelineAvailableScheduleCapN =
        output_backpressure_active ? 0 : mesh_schedule;
    pipeline_telem.MeshPipelineScheduleAfterCapN = mesh_schedule;
    pipeline_telem.MeshPipelineFirstMeshCapN =
        mesh_service.GetMeshWorkAdmission().first_mesh_schedule;
    pipeline_telem.MeshPipelineRemeshCapN =
        mesh_service.GetMeshWorkAdmission().remesh_schedule;
    if (output_backpressure_active)
    {
      MeshWorkAdmission bounded = mesh_service.GetMeshWorkAdmission();
      const bool normal_admission =
          bounded.mode == MeshWorkAdmission::Mode::Normal;
      if (bounded.mode == MeshWorkAdmission::Mode::Normal)
      {
        bounded.mode = MeshWorkAdmission::Mode::WarmBacklog;
      }
      const int admission_schedule_cap =
          normal_admission ? kBackpressuredScheduleCap
                           : std::max(0, bounded.max_schedule);
      // In an active backlog, use the output slots that are actually free.
      // The former unconditional four-job clamp left most of this bounded
      // capacity idle: during a visible FirstMesh backlog it held scheduling to
      // 4 even when 7–10 output slots were free, extending the time that
      // ray-hit chunks had terrain but no published mesh. Normal admission
      // keeps its conservative cap; non-normal admission remains bounded by
      // both its policy cap and the measured output headroom.
      const int available_schedule_cap =
          std::min(output_headroom, admission_schedule_cap);
      pipeline_telem.MeshPipelineAdmissionScheduleCapN = admission_schedule_cap;
      pipeline_telem.MeshPipelineAvailableScheduleCapN = available_schedule_cap;

      const int dirty_fm_n = mesh_service.GetLastDirtyFmN();
      const int remesh_n = mesh_service.GetLastDirtyRemeshN();
      const auto &pt = world.GetPhysicsTelemetry();
      const bool focus_missing_or_holes =
          missing_visible_mesh || missing_underfeet || visual_holes ||
          pt.FocusMissingMesh > 0 || pt.UnfinishedVisual > 0;
      DualLaneScheduleInput lane_in{};
      lane_in.schedule_cap = available_schedule_cap;
      lane_in.fm_q = dirty_fm_n;
      lane_in.remesh_q = remesh_n;
      lane_in.focus_missing_or_holes = focus_missing_or_holes;
      lane_in.fm_demand = dirty_fm_n > 0 || pt.ColumnLoadedNoMeshN > 0;
      lane_in.remesh_lit_demand = remesh_n > 0;
      lane_in.protect_remesh_floor = bounded.protect_lit_settle_remesh ? 1 : 0;
      // Rebuild the split from current demand. Carrying prior lane weights
      // preserved a stale 1/3 FirstMesh/remesh split under a growing no-mesh
      // backlog, starving columns that had never acquired a drawable mesh.
      if (lane_in.fm_demand && lane_in.remesh_lit_demand)
      {
        lane_in.prior_first_mesh_schedule =
            std::max(0, available_schedule_cap - 1);
        lane_in.prior_remesh_schedule = 1;
      }
      else if (lane_in.fm_demand)
      {
        lane_in.prior_first_mesh_schedule = available_schedule_cap;
        lane_in.prior_remesh_schedule = 0;
      }
      else if (lane_in.remesh_lit_demand)
      {
        lane_in.prior_first_mesh_schedule = 0;
        lane_in.prior_remesh_schedule = available_schedule_cap;
      }
      lane_in.rr_token = DualLaneRrToken_;
      lane_in.miss_pressure = focus_missing_or_holes ||
                              pt.DarkFaceStaleNearN >= 20 ||
                              pt.VisibleBlackFullyDarkRepairN >= 20;
      const DualLaneSchedule lane = ComputeDualLaneSchedule(lane_in);
      bounded.first_mesh_schedule = lane.first_mesh_schedule;
      bounded.remesh_schedule = lane.remesh_schedule;
      bounded.max_schedule = available_schedule_cap;
      bounded.enforce_schedule_lanes = true;
      bounded.dual_lane_starve_reason = static_cast<int>(lane.starve_reason);
      bounded.dual_lane_rr_token_next = lane.next_rr_token;
      DualLaneRrToken_ = lane.next_rr_token;
      mesh_service.SetMeshWorkAdmission(bounded);
      mesh_schedule =
          std::min(std::max(0, mesh_schedule), available_schedule_cap);
      LastBudget.MaxMeshSchedule = mesh_schedule;
      LastBudget.AdmissionMode = static_cast<int>(bounded.mode);
      auto &pt_out = world.GetPhysicsTelemetryMutable();
      pt_out.FirstMeshScheduleCap = bounded.first_mesh_schedule;
      pt_out.RemeshScheduleCap = bounded.remesh_schedule;
      pipeline_telem.MeshPipelineFirstMeshCapN = bounded.first_mesh_schedule;
      pipeline_telem.MeshPipelineRemeshCapN = bounded.remesh_schedule;
    }
    pipeline_telem.MeshPipelineScheduleAfterCapN = mesh_schedule;
  }
  MeshRebuildTickStats tick_stats{};
  {
    const MeshWorkAdmission &adm = mesh_service.GetMeshWorkAdmission();
    const int post_drain = std::max(mesh_drain, adm.max_drain);
    if (ColumnFrameObservation::Path())
      ColumnFrameObservation::Read(world, ColumnFrameObservation::Rebuild, mesh_drain, mesh_schedule, world.DeferredRelightRetries.FrontJobId());
    if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Rebuild,mesh_drain,mesh_schedule);
    tick_stats = mesh_service.RebuildDirtyChunksWithStats(
        world.GetBlockWorld(), registry, mesh_drain, mesh_schedule,
        /*force_sync=*/false, /*max_sync_rebuild=*/0, sync_budget_ms,
        /*skip_gpu_consume=*/true);
    if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Direct);
    tick_stats.Completed += gpu_consume_done;
    // R4.5.2 / R4.6.2: same-frame second Consume for watches noted during
    // Rebuild.
    if ((missing_visible_mesh ||
         world.GetPhysicsTelemetry().FocusMissingMesh > 0) &&
        nearest_miss_h >= 0 && nearest_miss_h <= 4)
    {
      const int watches = mesh_service.GetCache().GetFmDirtyGpuWatchCount();
      if (watches > 0)
      {
        const MeshWorkAdmission &adm2 = mesh_service.GetMeshWorkAdmission();
        const int second_drain = FinalizeDrain(mesh_drain, adm2);
        const int second_n = std::min(4, watches);
        if (ColumnFrameObservation::Path())
          ColumnFrameObservation::Read(world, ColumnFrameObservation::SecondGpu, second_drain, second_n, world.DeferredRelightRetries.FrontJobId());
        if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::SecondGpu,second_drain);
        tick_stats.Completed += mesh_service.ConsumeGpuApplyBacklog(
            world.GetBlockWorld(), registry, second_drain, second_n,
            mesh_service.GetMeshEmergeTotalBudgetMs() * 0.15);
        if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Direct);
      }
    }
    if (ColumnFrameObservation::Path())
      ColumnFrameObservation::Read(world, ColumnFrameObservation::Async, post_drain, 0, world.DeferredRelightRetries.FrontJobId());
    if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Async,post_drain);
    const auto delivery = mesh_service.DrainAsyncMeshResults(
        world.GetBlockWorld(), registry, post_drain,
        progress_stats.MeshAbortProgressGranted && mesh_drain == 1);
    progress_stats.MeshAsyncCritical = delivery.critical;
    progress_stats.MeshAsyncCriticalMs = delivery.critical_ms;
    progress_stats.MeshAsyncExceeded = delivery.exceeded;
    progress_stats.MeshAsyncBudget = post_drain;
    progress_stats.MeshAsyncConsumed = delivery.consumed;
    progress_stats.MeshAsyncCompleted = delivery.completed;
    progress_stats.MeshAsyncDeferred = delivery.deferred;
    if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Direct);
    {
      const auto &pt = world.GetPhysicsTelemetry();
      const int queued_after_drain =
          static_cast<int>(mesh_service.GetPendingGpuQueuedCount());
      const int stale_vl = pt.DrawOracleStaleVertexLightN;
      const int fully_dark_debt = pt.DrawOracleFullyDarkDebtN;
      const bool focus_miss = pt.FocusMissingMesh > 0;
      const int remesh_ok = mesh_service.GetLastMeshDirtyScheduleOkRemeshN();
      if (cutum::ShouldForceGpuKickPostDrain(queued_after_drain, focus_miss,
                                             stale_vl, fully_dark_debt,
                                             remesh_ok))
      {
        const MeshWorkAdmission &adm2 = mesh_service.GetMeshWorkAdmission();
        const int extra_drain = std::max(1, FinalizeDrain(mesh_drain, adm2));
        const int extra_gpu = std::max(2, std::min(4, queued_after_drain));
        const double extra_budget =
            mesh_service.GetMeshEmergeTotalBudgetMs() * 0.12;
        if (ColumnFrameObservation::Path())
          ColumnFrameObservation::Read(world, ColumnFrameObservation::ExtraGpu, extra_drain, extra_gpu, world.DeferredRelightRetries.FrontJobId());
        if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::ExtraGpu,extra_drain);
        const int post_done = mesh_service.ConsumeGpuApplyBacklog(
            world.GetBlockWorld(), registry, extra_drain, extra_gpu,
            extra_budget);
        if (dirty_frame) dirty_frame->Begin(DirtyTickDomain::Direct);
        tick_stats.Completed += post_done;
        if (post_done > 0)
        {
          world.GetPhysicsTelemetryMutable().GpuKickPostDrainN += 1;
        }
      }
      else if (focus_miss && (stale_vl + fully_dark_debt) >= 20 &&
               queued_after_drain == 0)
      {
        world.GetPhysicsTelemetryMutable().GpuKickSkipNoQueuedN += 1;
      }
    }
    if (tick_stats.Completed > 0 || tick_stats.SyncRebuilt > 0 ||
        (!moving && pending_focus_count > 0))
    {
      world.DrainFocusVisualWork(focus_ground_horiz, focus_radius,
                                 idle_recovery ? 24 : 12);
    }
  }
  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.post_apply_prune");
  // After Apply/RemeshAfterApply: prune again so next frame's FocusDirtyChunks
  // (counted at UpdateStreaming start) sees the eye-shell residual, not the
  // full-focus remesh stack.
  if (idle_focus_dirty_debt)
  {
    mesh_service.DropRemeshDirtyBeyondRadius(focus_dirty_keep, /*keep_h=*/1,
                                             /*keep_cy=*/2);
  }

  FmEnqueuePrior = world.GetPhysicsTelemetry().FmDirtyEnqueueN;
  ScheduleOkPrior = mesh_service.GetLastMeshDirtyScheduleOkN();
  DirtyFmPrior = mesh_service.GetLastDirtyFmN();
  {
    const int unfinished = world.GetPhysicsTelemetry().UnfinishedVisual;
    const int dirty_fm = mesh_service.GetLastDirtyFmN();
    const int schedule_ok = mesh_service.GetLastMeshDirtyScheduleOkN();
    const int watch_n = mesh_service.GetCache().GetFmDirtyGpuWatchCount();
    const int finish_n = world.GetPhysicsTelemetry().FmDirtyToGpuFinishN;
    auto &exec = world.GetColumnFlowExecutor();

    auto enqueue_first_mesh_column = [&](const glm::ivec2 col_xz)
    {
      if (exec.Scheduler().Contains(col_xz, ColumnWorkKind::FirstMesh))
      {
        ColumnWorkItem bump{};
        bump.column = col_xz;
        bump.kind = ColumnWorkKind::FirstMesh;
        bump.priority = 110;
        bump.scan_full_focus = true;
        Direct::Submit(Direct::First, exec, world, bump);
      }
      else if (!exec.Scheduler().ContainsColumn(col_xz))
      {
        ColumnWorkItem fm{};
        fm.column = col_xz;
        fm.kind = ColumnWorkKind::FirstMesh;
        fm.priority = 110;
        fm.scan_full_focus = true;
        Direct::Submit(Direct::First, exec, world, fm);
      }
    };

    if (dirty_fm == 0 && unfinished > 0 &&
        mesh_service.HasMissingGreedyMeshInHorizontalRadius(
            world.GetBlockWorld(), focus_ground_horiz, focus_radius))
    {
      enqueue_first_mesh_column(
          glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z));
    }
    else if (dirty_fm > 0 && schedule_ok == 0 && watch_n == 0 &&
             unfinished > 0 && found_nearest_missing)
    {
      enqueue_first_mesh_column(glm::ivec2(isolated_hole.x, isolated_hole.z));
    }
    else if (watch_n > 0 && finish_n == 0 &&
             mesh_service.GetCache().GetFmDirtyGpuWatchMaxAge() > 30)
    {
      mesh_service.PreferKickPendingGpuQueued(focus_ground_horiz);
    }
  }
  if (UMeshCaptureWorker::kWorkerCaptureEnabled)
  {
    if (!PrevFocusRing_)
    {
      PrevFocusRing_ = std::make_unique<std::unordered_set<uint64_t>>();
    }
    std::unordered_set<uint64_t> &prev_focus_ring = *PrevFocusRing_;
    std::unordered_set<uint64_t> cur_focus_ring;
    cur_focus_ring.reserve(repair_focus->prefetch_columns);
    auto pack_xz = [](int x, int z) -> uint64_t
    {
      return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) |
             static_cast<uint32_t>(z);
    };
    int prefetch_n = 0;
    for (int r = 0; r <= focus_radius; ++r)
    {
      for (int dz = -r; dz <= r; ++dz)
      {
        for (int dx = -r; dx <= r; ++dx)
        {
          if (r > 0 && std::max(std::abs(dx), std::abs(dz)) != r)
          {
            continue;
          }
          const int cx = focus_ground_horiz.x + dx;
          const int cz = focus_ground_horiz.z + dz;
          const uint64_t key = pack_xz(cx, cz);
          cur_focus_ring.insert(key);
          if (prev_focus_ring.count(key) > 0 || prefetch_n >= 4)
          {
            continue;
          }
          const glm::ivec2 col_xz(cx, cz);
          if (world.IsPendingLightBeforeMesh(col_xz))
          {
            continue;
          }
          bool has_mesh = false;
          const int min_cy = FloorDiv(procedural.MinHeight, CHUNK_SIZE);
          const int max_cy = FloorDiv(procedural.MaxHeight, CHUNK_SIZE);
          for (int cy = min_cy; cy <= max_cy && !has_mesh; ++cy)
          {
            const glm::ivec3 coord(cx, cy, cz);
            if (mesh_service.HasDrawableGreedyMesh(coord) ||
                mesh_service.HasMeshSatisfyingColumnReady(coord))
            {
              has_mesh = true;
            }
          }
          if (has_mesh)
          {
            continue;
          }
          mesh_service.PrefetchMeshCapture(world.GetBlockWorld(),
                                           glm::ivec3(cx, 0, cz));
          ++prefetch_n;
        }
      }
    }
    prev_focus_ring = std::move(cur_focus_ring);
  }
  if (UMeshCaptureWorker::kWorkerCaptureEnabled)
  {
    mesh_service.PumpCaptureWorkerCommits();
    world.GetPhysicsTelemetryMutable().MeshScheduleRetryAfterCaptureN =
        mesh_service.GetLastMeshScheduleRetryAfterCaptureN();
    world.GetPhysicsTelemetryMutable().MeshPendingCaptureReadyN =
        mesh_service.GetLastMeshPendingCaptureReadyN();
    world.GetPhysicsTelemetryMutable().MeshWorkerInflightN =
        mesh_service.GetLastMeshWorkerInflightN();
  }
  world.GetPhysicsTelemetryMutable().FirstMeshScheduleEffectiveCap =
      mesh_service.GetLastFirstMeshScheduleEffectiveCap();
  world.GetPhysicsTelemetryMutable().ScheduleLaneStarveReason =
      mesh_service.GetLastScheduleLaneStarveReason();

#ifndef NDEBUG
  ++gMeshTelemetryTick;
  if (gMeshTelemetryTick % 60 == 0)
  {
    std::cout << "[MeshEmerge] dirty=" << mesh_service.GetDirtyCount()
              << " inflight=" << mesh_service.GetAsyncInFlightCount()
              << " sync=" << tick_stats.SyncRebuilt
              << " completed=" << tick_stats.Completed
              << " scheduled=" << tick_stats.Scheduled
              << " immediate_ms=" << mesh_service.GetLastMeshImmediateMs()
              << " immediate_n=" << mesh_service.GetLastMeshImmediateCount()
              << std::endl;
  }
#endif
  {
    auto &pt = world.GetPhysicsTelemetryMutable();
    pt.MissWitnessAgeFramesReport = MissWitnessAgeFrames;
    if (missing_visible_mesh && pt.MeshDirtyScheduleOkN == 0)
    {
      // Phase 5.7R: stuck remesh gated by SLA + already-Dirty/FM (no
      // every-frame Mark).
      if (found_nearest_missing)
      {
        const glm::ivec2 miss_xz(isolated_hole.x, isolated_hole.z);
        auto &exec_stuck = world.GetColumnFlowExecutor();
        const bool already_dirty = mesh_service.IsChunkMeshDirty(isolated_hole);
        const bool fm_ticket =
            exec_stuck.Scheduler().Contains(miss_xz, ColumnWorkKind::FirstMesh);
        if (ShouldRemeshMissWitnessStuck(
                missing_visible_mesh, true,
                mesh_service.IsPendingGpuApply(isolated_hole), already_dirty,
                fm_ticket, MissWitnessAgeFrames,
                MissWitnessRemeshAgeSla(moving,
                                        world.GetPhysicsTelemetry().MissHoriz),
                MissStuckRunFrames) &&
            !world.HasStablePublishedFaceDebt(isolated_hole))
        {
          mesh_service.MarkDirtyPriority(
              isolated_hole, MeshRevisionBumpReason::PriorityChunkEmergeRepair);
          ++pt.MissWitnessRemeshN;
          if (!exec_stuck.Scheduler().Contains(miss_xz,
                                               ColumnWorkKind::FirstMesh))
          {
            ColumnWorkItem fm{};
            fm.column = miss_xz;
            fm.kind = ColumnWorkKind::FirstMesh;
            fm.priority = 113;
            fm.scan_full_focus = false;
            fm.cy = isolated_hole.y;
            Direct::Submit(Direct::Single, exec_stuck, world, fm);
          }
        }
      }
      ++MissStuckRunFrames;
    }
    else
    {
      MissStuckRunFrames = 0;
    }
    pt.MissStuckRunFrames = MissStuckRunFrames;
    const bool drawable_witness =
        found_nearest_missing &&
        mesh_service.HasDrawableGreedyMesh(isolated_hole);
    if (missing_visible_mesh && !drawable_witness && MissWitnessAgeFrames > 30)
    {
      ++MissCompletionStuckFrames;
    }
    else
    {
      MissCompletionStuckFrames = 0;
    }
    pt.MissCompletionStuckFrames = MissCompletionStuckFrames;
    const int fm_gpu_finish =
        mesh_service.GetCache().ConsumeFmDirtyToGpuFinishMatchN();
    if (fm_gpu_finish > 0)
    {
      pt.FmDirtyToGpuFinishN = fm_gpu_finish;
    }
    if (pt.MarkRelitToFmDirtyN > 0 || pt.FmDirtyEnqueueFromMarkRelitN > 0)
    {
      pt.MarkRelitChainProgressFrames =
          std::min(8, pt.MarkRelitChainProgressFrames + 1);
    }
    else if (pt.MarkRelitChainProgressFrames > 0)
    {
      --pt.MarkRelitChainProgressFrames;
    }
    // I18-F1: ingress debt governor (chain stall coordinated shed).
    {
      int &ingress_debt_streak = RuntimeState_.IngressDebtStreak;
      int &ingress_debt_ok_periods = RuntimeState_.IngressDebtOkPeriods;
      uint64_t &s_prior_witness_retarget = RuntimeState_.PriorWitnessRetarget;
      const int wit_delta = static_cast<int>(
          pt.SoftDeferWitnessRetarget >= s_prior_witness_retarget
              ? pt.SoftDeferWitnessRetarget - s_prior_witness_retarget
              : 0);
      s_prior_witness_retarget = pt.SoftDeferWitnessRetarget;
      const auto &cache = mesh_service.GetCache();
      IngressDebtInput debt_in{};
      debt_in.moving = moving;
      debt_in.chain_progress_frames = pt.MarkRelitChainProgressFrames;
      debt_in.schedule_ok_n = pt.MeshDirtyScheduleOkN;
      debt_in.dirty_fm_n = pt.DirtyFmN;
      debt_in.fm_dirty_gpu_watch_max_age = cache.GetFmDirtyGpuWatchMaxAge();
      debt_in.fm_dirty_gpu_watch_n = cache.GetFmDirtyGpuWatchCount();
      debt_in.softdefer_witness_retarget_delta = wit_delta;
      debt_in.miss_horiz = nearest_miss_h;
      debt_in.fm_dirty_to_gpu_finish_n = pt.FmDirtyToGpuFinishN;
      debt_in.visible_black_focus_n = pt.VisibleBlackFocusN;
      debt_in.focus_missing_mesh = pt.FocusMissingMesh;
      debt_in.underfeet_need = missing_underfeet || underfeet_need;
      IngressDebtLevel debt = EvaluateIngressDebt(debt_in, ingress_debt_streak);
      // R3.6/R4.3: wall overrun → ShedFar only outside protect ring nh∈[2,4].
      if (last_frame_wall_ms > 120.0 && nearest_miss_h >= 3 && !visual_holes &&
          !missing_underfeet && debt < IngressDebtLevel::ShedFar)
      {
        if (IsProtectRingFocusMiss(pt.FocusMissingMesh, nearest_miss_h,
                                   missing_underfeet || underfeet_need))
        {
          debt = IngressDebtLevel::ShedRim;
        }
        else
        {
          debt = IngressDebtLevel::ShedFar;
        }
      }
      if (debt == IngressDebtLevel::Ok)
      {
        ++ingress_debt_ok_periods;
        ingress_debt_streak = 0;
      }
      else
      {
        ingress_debt_ok_periods = 0;
        if (debt >= IngressDebtLevel::Watch)
        {
          ++ingress_debt_streak;
        }
      }
      // Preserve higher debt from WorldViewBinding (R3.8 input-first ShedFar)
      // so that EmergeCoordinator Ok does not overwrite the VB pre-stream
      // latch.
      pt.IngressDebtLevel =
          std::max(pt.IngressDebtLevel, static_cast<int>(debt));
      pt.IngressDebtStreak = ingress_debt_streak;
      pt.FmDirtyGpuWatchN = cache.GetFmDirtyGpuWatchCount();
      pt.FmDirtyGpuWatchMaxAge = cache.GetFmDirtyGpuWatchMaxAge();
      pt.FmDirtyGpuWatchTimeoutDelta = cache.GetFmDirtyGpuWatchTimeoutDelta();
      pt.GpuFinishWatchRimN = cache.GetLastGpuFinishWatchRimN();
      mesh_service.GetCache().ResetFmDirtyGpuWatchTimeoutDelta();
    }
    // R4.1: second sync uses same debt-shrunk radius (skip full RD walk).
    // Phase 5.1 T3: skip SyncFocusRing when phase budget abort (no near holes).
    if (!phase_abort_heavy)
    {
      const int sync_r_end = SyncFocusRingRadiusUnderDebt(
          focus_radius, pt.IngressDebtLevel, pt.PhaseBudgetOver != 0,
          nearest_miss_h, missing_underfeet, pt.NearMeshRepairPressure != 0);
      world.GetColumnFlowExecutor().SyncFocusRingColumnJobStages(
          world, focus_ground_horiz, sync_r_end);
    }
  }

  UFrameStageWatchdog::MarkCurrentStage("mesh_emerge.final_telemetry");
  // Phase 5.3.0: latch empty backlog / abort drip + DetectEmptyBatchEvent.
  {
    auto &pt = world.GetPhysicsTelemetryMutable();
    pt.FocusMissFlowTicketKind = -1;
    pt.FocusMissFlowTicketPriority = 0;
    pt.FocusMissColumnJobStage = -1;
    pt.FocusMissMeshDirty = 0;
    pt.FocusMissBuildInFlight = 0;
    pt.FocusMissPendingGpuApply = 0;
    pt.FocusMissDrawableMesh = 0;
    pt.FocusMissSatisfyingMesh = 0;
    if (pt.FocusMissingMesh > 0)
    {
      const glm::ivec3 miss_chunk(pt.MissCx, pt.MissCy, pt.MissCz);
      const glm::ivec2 miss_column(pt.MissCx, pt.MissCz);
      auto &column_flow = world.GetColumnFlowExecutor();
      ColumnWorkItem ticket{};
      if (column_flow.Scheduler().GetLiveTicket(miss_column, ticket))
      {
        pt.FocusMissFlowTicketKind = static_cast<int>(ticket.kind);
        pt.FocusMissFlowTicketPriority = ticket.priority;
      }
      pt.FocusMissColumnJobStage =
          static_cast<int>(column_flow.GetColumnJobStage(miss_column));
      pt.FocusMissMeshDirty = mesh_service.IsChunkMeshDirty(miss_chunk) ? 1 : 0;
      pt.FocusMissBuildInFlight =
          mesh_service.HasInflightMeshBuild(miss_chunk) ? 1 : 0;
      pt.FocusMissPendingGpuApply =
          mesh_service.IsPendingGpuApply(miss_chunk) ? 1 : 0;
      pt.FocusMissDrawableMesh =
          mesh_service.HasDrawableGreedyMesh(miss_chunk) ? 1 : 0;
      pt.FocusMissSatisfyingMesh =
          mesh_service.HasMeshSatisfyingColumnReady(miss_chunk) ? 1 : 0;
    }
    pt.EmptyBacklogN = EmptyBacklogN(pt);
    pt.PhaseAbortHeavy = phase_abort_heavy ? 1 : 0;
    pt.AbortScheduleFinal = mesh_schedule;
    pt.AbortDrainFinal = mesh_drain;
    const int b = pt.EmptyBacklogN;
    const int64_t now_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count();
    if (b >= EmptyBatchPrevBacklog + 20)
    {
      if (EmptyBatchRiseT0Ms == 0)
      {
        EmptyBatchRiseT0Ms = now_ms;
        EmptyBatchRisePeak = b;
      }
      else
      {
        EmptyBatchRisePeak = std::max(EmptyBatchRisePeak, b);
      }
      EmptyBatchDropMarkMs = 0;
    }
    if (EmptyBatchRiseT0Ms != 0 && (now_ms - EmptyBatchRiseT0Ms) <= 2000 &&
        b <= EmptyBatchRisePeak - 20)
    {
      if (EmptyBatchDropMarkMs == 0)
      {
        EmptyBatchDropMarkMs = now_ms;
      }
      if ((now_ms - EmptyBatchDropMarkMs) <= 1000)
      {
        LOG(INFO) << "empty_batch_event rise_peak=" << EmptyBatchRisePeak
                  << " drop_to=" << b
                  << " dt_rise_ms=" << (now_ms - EmptyBatchRiseT0Ms)
                  << " dt_drop_ms=" << (now_ms - EmptyBatchDropMarkMs)
                  << " abort=" << pt.PhaseAbortHeavy
                  << " schedule=" << pt.AbortScheduleFinal
                  << " drain=" << pt.AbortDrainFinal
                  << " stuck_horiz=" << pt.SoftDeferEmptyStuckHoriz;
        EmptyBatchRiseT0Ms = 0;
        EmptyBatchDropMarkMs = 0;
        EmptyBatchRisePeak = 0;
      }
    }
    if (EmptyBatchRiseT0Ms != 0 && (now_ms - EmptyBatchRiseT0Ms) > 2000)
    {
      EmptyBatchRiseT0Ms = 0;
      EmptyBatchDropMarkMs = 0;
      EmptyBatchRisePeak = 0;
    }
    EmptyBatchPrevBacklog = b;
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
