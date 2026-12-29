#include "World/Lighting/LitApplyInstaller.h"

#include "Core/Environment.h"
#include "Core/Platform/Log.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Streaming/AntiFlickerPolicy.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnRecord.h"
#include "World/Streaming/ColumnRecordProducerProtocol.h"
#include "World/Streaming/ColumnRelitRecordDomain.h"
#include "World/Streaming/ColumnVisualState.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/MeshLightStalePolicy.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/RelightInstallPlanner.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "World/Streaming/VisualStagePolicy.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <exception>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

struct ULitApplyInstaller::AttemptRollback
{
  ColumnRecord *Record{};
  uint64_t PreviousAttempt{};
  double PreviousDeadline{};
  int Uncaught{std::uncaught_exceptions()};

  void Arm(ColumnRecord &value) noexcept
  {
    if (Record)
    {
      return;
    }
    Record = &value;
    PreviousAttempt = value.visual_attempt_id;
    PreviousDeadline = value.visual_deadline_ms;
  }

  ~AttemptRollback()
  {
    if (Record && std::uncaught_exceptions() > Uncaught)
    {
      Record->visual_attempt_id = PreviousAttempt;
      Record->visual_deadline_ms = PreviousDeadline;
    }
  }
};

struct ULitApplyInstaller::BandRange
{
  int MinY{INT32_MAX};
  int MaxY{INT32_MIN};
};

struct ULitApplyInstaller::MarkRelitContext
{
  bool PriorityMesh{false};
  bool FinalizePendingGate{true};
  bool PrimaryOnly{false};
  bool VisibleDrawGateRepair{false};
  bool EnterGate{false};
  bool EnterQuiesce{false};
  bool ConsumeMode{false};
  bool SlimInstall{false};
  bool Moving{false};
  bool AuditRelight{false};
  int ColumnMaxY{0};
  int SeaLevel{0};
};

namespace
{

using Clock = std::chrono::high_resolution_clock;

double ElapsedMs(Clock::time_point t0, Clock::time_point t1)
{
  return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

ColumnChunkSnapshot BuildLitApplyChunkSnapshot(
    UWorldMeshService *mesh, const UBlockWorld &block_world, glm::ivec3 coord,
    bool revision_stale_only)
{
  ColumnChunkSnapshot snap;
  snap.coord = coord;
  if (!mesh)
  {
    return snap;
  }
  UChunkMeshCache::LitApplyMeshProbe probe{};
  mesh->FillLitApplyMeshProbe(coord, probe);
  snap.has_drawable = probe.has_drawable;
  snap.has_greedy = probe.has_greedy;
  snap.is_dirty = probe.is_dirty;
  snap.raa_pending = probe.raa_pending;
  snap.gpu_pending = probe.gpu_pending;
  snap.inflight = probe.inflight;
  snap.soft_defer = probe.soft_defer;
  snap.fully_dark = probe.fully_dark;
  snap.meshed_light_rev = probe.meshed_light_rev;
  if (const UChunk *chunk = block_world.GetChunkManager().GetChunk(coord))
  {
    snap.light_field_rev = chunk->GetLightFieldRevision();
  }
  if (revision_stale_only)
  {
    snap.still_stale =
        IsMeshLightStale(snap.meshed_light_rev, snap.light_field_rev);
    // N04 H3: GPU dark-face still_stale only feeds force via planner when
    // ticket drained; equal-rev alone is not automatic remesh demand.
    if (!snap.still_stale && snap.fully_dark)
    {
      snap.still_stale = IsMeshLightStaleGpu(
          probe.gpu_resident, probe.gpu_has_dark_face, snap.meshed_light_rev,
          snap.light_field_rev);
    }
  }
  else if (snap.fully_dark)
  {
    snap.still_stale = IsMeshLightStaleGpu(
        probe.gpu_resident, probe.gpu_has_dark_face, snap.meshed_light_rev,
        snap.light_field_rev);
  }
  const bool has_dark_surface =
      probe.gpu_has_dark_face ||
      mesh->GetCache().ChunkHasFullyDarkFace(coord);
  if (!snap.still_stale && snap.has_drawable && has_dark_surface &&
      mesh->ChunkHasStaleDarkFaces(coord, block_world))
  {
    snap.still_stale = true;
  }
  return snap;
}

void LogRelightTerminalAudit(const glm::ivec2 &key,
                             const LitApplyColumnInput &in,
                             const UChunkRenderDemandStore &demand,
                             const ColumnRecord &rec, bool any_still_stale,
                             bool equal_rev_fd, bool lit_or_lighting,
                             uint64_t open_sky_event,
                             bool open_sky_repair_pending,
                             bool open_sky_repair_published)
{
  std::string dark_slices;
  for (const ColumnChunkSnapshot &snap : in.relit_chunks)
  {
    if (!snap.fully_dark)
    {
      continue;
    }
    if (!dark_slices.empty())
    {
      dark_slices += ";";
    }
    dark_slices += std::to_string(snap.coord.x) + "," +
                   std::to_string(snap.coord.y) + "," +
                   std::to_string(snap.coord.z) + "@" +
                   std::to_string(snap.meshed_light_rev) + ":" +
                   std::to_string(snap.light_field_rev) + ":" +
                   std::to_string(snap.still_stale);
    if (const ChunkRenderDemandRecord *slice_demand = demand.Find(snap.coord))
    {
      dark_slices += ":" +
                     std::to_string(slice_demand->open_sky_repair_event_id) +
                     ":" +
                     std::to_string(slice_demand->open_sky_repair_pending) +
                     ":" +
                     std::to_string(slice_demand->open_sky_repair_published) +
                     ":" +
                     std::to_string(
                         slice_demand->open_sky_repair_published_attempt_id);
    }
  }
  CubatariumLogInfo(
      "RelightAudit",
      "relight_terminal event=open_sky_dark column=(" + std::to_string(key.x) +
          "," + std::to_string(key.y) + ") fully_dark=1 stale_dark=" +
          std::to_string(any_still_stale) +
          " equal_rev_fd=" + std::to_string(equal_rev_fd) +
          " lit_or_lighting=" + std::to_string(lit_or_lighting) + " event=" +
          std::to_string(open_sky_event) + " repair_pending=" +
          std::to_string(open_sky_repair_pending) + " repair_published=" +
          std::to_string(open_sky_repair_published) +
          " repair_once=" + std::to_string(in.light_repair_once) +
          " settled=" + std::to_string(in.column_settled) + " obligation=" +
          std::to_string(static_cast<int>(rec.visual_obligation)) +
          " attempt=" + std::to_string(rec.visual_attempt_id) +
          " slices=" + dark_slices);
}

void LogStalePlanAudit(const LitApplyColumnInput &in, const LitApplyPlan &plan)
{
  for (const ColumnChunkSnapshot &snap : in.relit_chunks)
  {
    if (!snap.has_drawable || !snap.still_stale)
    {
      continue;
    }
    const bool dirty_priority =
        std::find(plan.mark_dirty_priority.begin(),
                  plan.mark_dirty_priority.end(), snap.coord) !=
        plan.mark_dirty_priority.end();
    const bool dirty_normal =
        std::find(plan.mark_dirty.begin(), plan.mark_dirty.end(), snap.coord) !=
        plan.mark_dirty.end();
    CubatariumLogInfo(
        "RelightAudit",
        "stale_plan coord=(" + std::to_string(snap.coord.x) + "," +
            std::to_string(snap.coord.y) + "," + std::to_string(snap.coord.z) +
            ") path=" + std::to_string(static_cast<int>(plan.path)) +
            " dirty_priority=" + std::to_string(dirty_priority) +
            " dirty_normal=" + std::to_string(dirty_normal) +
            " schedule_n=" + std::to_string(plan.schedule_n) +
            " drawable=" + std::to_string(snap.has_drawable) +
            " dark=" + std::to_string(snap.fully_dark) + " field_light_rev=" +
            std::to_string(snap.light_field_rev) + " meshed_light_rev=" +
            std::to_string(snap.meshed_light_rev) +
            " dirty_before=" + std::to_string(snap.is_dirty) +
            " inflight=" + std::to_string(snap.inflight) +
            " raa=" + std::to_string(snap.raa_pending) +
            " gpu_pending=" + std::to_string(snap.gpu_pending) +
            " consume=" + std::to_string(in.consume_mode) +
            " primary_only=" + std::to_string(in.primary_only) +
            " focus_horiz=" + std::to_string(in.focus_horiz) +
            " force_stale=" + std::to_string(in.force_stale_ticket) +
            " light_repair_once=" + std::to_string(in.light_repair_once));
  }
}

} // namespace

void ULitApplyInstaller::Reset() noexcept
{
  NextLrAttempt = 1;
  NextVisualAttempt = 1;
  NextStaleAttempt = 1;
  StandSeamRelitFrames = 0;
}

ColumnRecordBirthProducer ULitApplyInstaller::BuildPlanOrigin(
    const UWorld &world, const LitApplyPlan &plan,
    const ColumnRecordProducerProtocol &birth_protocol,
    const glm::ivec3 &ground, bool finalize_gate, bool light_repair_reserved,
    ColumnRecordProducerKind kind, glm::ivec3 position, int admitted)
{
  auto protocol = birth_protocol;
  protocol.Position(ground);
  protocol.Add(finalize_gate);
  if (light_repair_reserved)
  {
    protocol.Add(light_repair_reserved);
  }
  protocol.Add(static_cast<uint32_t>(admitted));
  if (!protocol.known)
  {
    return ColumnRecordBirthProducer{};
  }
  return world.MakeColumnRecordBirthProducer(kind, &plan, position,
                                             protocol.value, protocol.items);
}

bool ULitApplyInstaller::CheckShadowDemandSkip(
    UWorld &world, UWorldMeshService *mesh, const LitApplyPlan &plan,
    const glm::ivec3 &coord, const glm::ivec2 &column, const glm::ivec3 &ground,
    bool finalize_gate, bool light_repair_reserved,
    AttemptRollback &attempt_rollback)
{
  if (!kChunkDemandShadow())
  {
    return false;
  }
  uint64_t desired_geom = 0;
  uint64_t desired_light = 0;
  uint64_t incarnation = 0;
  if (const UChunk *ch = world.BlockWorld.GetChunkManager().GetChunk(coord))
  {
    // Demand geom rev shares the MeshRevisions domain used by Published.
    desired_geom = mesh->GetChunkMeshRevision(coord);
    desired_light = ch->GetLightFieldRevision();
    incarnation = ch->GetIncarnation();
  }
  UChunkRenderDemandStore &demand = world.GetRenderDemandStore();
  const uint64_t world_epoch =
      mesh->GetCache().GetCaptureStore().WorldEpoch();
  demand.BindIdentity(coord, world_epoch, incarnation);
  const MeshPublishRevs pub = mesh->GetCache().GetMeshPublishRevs(coord);
  uint64_t pub_geom = pub.geom_rev;
  uint64_t pub_light = pub.light_rev;
  if (pub_light == 0)
  {
    UChunkMeshCache::LitApplyMeshProbe probe{};
    mesh->FillLitApplyMeshProbe(coord, probe);
    if (probe.meshed_light_rev != 0)
    {
      pub_light = probe.meshed_light_rev;
    }
  }
  demand.NotePublishedRevs(coord, pub_geom, pub_light);
  const DemandResult dr =
      demand.NoteDemand(coord, desired_geom, desired_light,
                        /*desired_coverage_gen=*/0, /*now_ms=*/0.0, world_epoch,
                        incarnation);
  const UChunk *target_chunk =
      world.BlockWorld.GetChunkManager().GetChunk(coord);
  const bool missing_first_mesh =
      target_chunk && target_chunk->GetNonAirCount() > 0 &&
      !mesh->HasDrawableGreedyMesh(coord) &&
      !mesh->HasMeshSatisfyingColumnReady(coord);
  // A21 residual R2 / A37 H4: FullyDark is light desire, not geometry miss.
  UChunkMeshCache::LitApplyMeshProbe dark_probe{};
  mesh->FillLitApplyMeshProbe(coord, dark_probe);
  const bool fully_dark_drawable =
      dark_probe.has_drawable && dark_probe.fully_dark;
  const bool stale_dark_drawable =
      dark_probe.has_drawable &&
      (dark_probe.gpu_has_dark_face ||
       mesh->GetCache().ChunkHasFullyDarkFace(coord)) &&
      mesh->ChunkHasStaleDarkFaces(coord, world.BlockWorld);
  const glm::ivec2 col_xz(coord.x, coord.z);
  const bool open_sky = world.EnterVisualGateCtrl.WasOpenSkyApplied(col_xz);
  const uint64_t open_sky_event =
      world.EnterVisualGateCtrl.OpenSkyEventId(col_xz);
  if (open_sky && fully_dark_drawable && target_chunk)
  {
    demand.NoteOpenSkyRepairRequired(coord, open_sky_event,
                                     target_chunk->GetLightFieldRevision());
  }
  const bool open_sky_repair_published = demand.HasOpenSkyRepairPublished(
      coord,
      target_chunk ? target_chunk->GetLightFieldRevision() : desired_light);
  const bool needs_dark_repair =
      stale_dark_drawable ||
      (fully_dark_drawable && !open_sky_repair_published);
  if (dr == DemandResult::AlreadySatisfied && !needs_dark_repair &&
      !missing_first_mesh)
  {
    ++world.PhysicsTelemetryData.DemandAlreadySatisfiedSkipN;
    return true;
  }
  if (dr == DemandResult::AlreadySatisfied && needs_dark_repair)
  {
    // OpenSky equal-rev FullyDark persists until this exact slice gets a
    // newer mesh publication. Enclosed cave darkness remains on its
    // separate relight/legal-dark path and never invents a Dirty rev.
    mesh->GetCache().InvalidateMeshCapture(coord);
    if (open_sky)
    {
      const auto birth_protocol = ColumnRecordProducerProtocol::Plan(plan);
      ColumnRecord &orec = world.GetColumnRecords().GetOrCreate(
          col_xz,
          BuildPlanOrigin(world, plan, birth_protocol, ground, finalize_gate,
                          light_repair_reserved,
                          ColumnRecordProducerKind::PlanDarkRepair, coord));
      orec.legal_dark_settled = false;
      orec.visual_obligation = VisualObligation::LightRepair;
      const bool live_pipeline = LightRepairHasLivePipeline(
          mesh->IsRemeshAfterApplyPending(coord),
          mesh->IsPendingGpuApply(coord), mesh->HasInflightMeshBuild(coord));
      const double now_ms = VisualObligationNowMs();
      // Terminal already reserved this call's attempt before planning.
      // Consume it without treating its fresh deadline as another owner.
      // A real pipeline still owns its work and is never bypassed.
      const bool consume_reserved_attempt =
          light_repair_reserved && col_xz == column && !live_pipeline;
      if (!consume_reserved_attempt &&
          ShouldRemintLightRepairDirty(
              /*obligation=*/true, live_pipeline, orec.visual_attempt_id,
              orec.visual_deadline_ms, now_ms))
      {
        attempt_rollback.Arm(orec);
        orec.visual_attempt_id = NextLrAttempt++;
        orec.visual_deadline_ms = StampLightRepairDeadlineMs(now_ms);
        return false; // Fall through to MarkDirty.
      }
      if (!consume_reserved_attempt)
      {
        ++world.PhysicsTelemetryData.MarkRelitScheduleN;
        return true;
      }
    }
    else if (world.Persistence)
    {
      const auto block_origin = RepairChunkBlockOrigin(coord);
      if (!block_origin)
      {
        return true;
      }
      world.Persistence->EnqueueTerrainColumnRelight(
          block_origin->x, block_origin->z, /*priority=*/true, block_origin->y,
          block_origin->y + CHUNK_SIZE - 1, __FUNCTION__, &world);
      ++world.PhysicsTelemetryData.MarkRelitScheduleN;
      return true;
    }
    else
    {
      return true;
    }
  }
  return false;
}

void ULitApplyInstaller::RecordAdmittedStageTrace(
    UWorld &world, UWorldMeshService *mesh, const glm::ivec3 &coord,
    bool priority, bool visible_remesh_priority, bool recent_draw_gate_reject,
    double stage_ms, double demand_now_ms)
{
  JobStageSpan span{};
  span.cx = coord.x;
  span.cy = coord.y;
  span.cz = coord.z;
  span.stage = JobStage::Admitted;
  span.queue_reason = priority ? 1 : 0;
  span.outcome =
      visible_remesh_priority ? 1u : (recent_draw_gate_reject ? 2u : 0u);
  span.stage_ms = stage_ms;
  // A23 D0: always stamp desired/source revs on Admit (even when shadow OFF).
  if (const UChunk *ch = world.BlockWorld.GetChunkManager().GetChunk(coord))
  {
    span.desired_rev = ch->GetLightFieldRevision();
    span.source_rev = mesh->GetChunkMeshRevision(coord);
    span.desired_light_rev = ch->GetLightFieldRevision();
    span.source_geom_rev = span.source_rev;
    span.source_light_rev = ch->GetLightFieldRevision();
  }
  const MeshPublishRevs pub = mesh->GetCache().GetMeshPublishRevs(coord);
  if (pub.light_rev != 0)
  {
    span.published_rev = pub.light_rev;
    span.published_light_rev = pub.light_rev;
  }
  else
  {
    UChunkMeshCache::LitApplyMeshProbe probe{};
    mesh->FillLitApplyMeshProbe(coord, probe);
    span.published_rev = probe.meshed_light_rev;
    span.published_light_rev = probe.meshed_light_rev;
  }
  // A25 R1 / A31: stamp demand-store desired/published + active attempt.
  UChunkRenderDemandStore &demand = world.GetRenderDemandStore();
  uint64_t attempt_id = 0;
  if (const ChunkRenderDemandRecord *drec = demand.Find(coord))
  {
    attempt_id = drec->active_attempt_id;
    (void)StampChunkRenderDemandTrace(span, demand, coord);
    if (drec->desired_light_rev != 0)
    {
      span.desired_rev = drec->desired_light_rev;
      span.desired_light_rev = drec->desired_light_rev;
    }
    if (drec->published_light_rev != 0)
    {
      span.published_rev = drec->published_light_rev;
      span.published_light_rev = drec->published_light_rev;
    }
  }
  span.attempt_id = attempt_id;
  UJobStageTrace::Note(span);
  // Keep lifecycle clocks on the VisualObligationNowMs timeline;
  // span.stage_ms is only the duration of this MarkRelit operation.
  demand.NoteStageProgress(coord, JobStage::Admitted, attempt_id,
                           demand_now_ms);
}

void ULitApplyInstaller::AdmitDirtyChunk(
    UWorld &world, UWorldMeshService *mesh, const LitApplyPlan &plan,
    const glm::ivec3 &coord, bool priority, const glm::ivec3 &focus_g,
    const glm::ivec2 &column, const glm::ivec3 &ground, bool finalize_gate,
    bool light_repair_reserved, bool audit_relight,
    AttemptRollback &attempt_rollback, int &dirty_admitted_n)
{
  const auto dirty_t0 = Clock::now();
  if (world.HasBlockRegistry() &&
      mesh->GetCache().RequestPublishedLightRefresh(
          world.BlockWorld, world.GetBlockRegistry(), coord))
  {
    return;
  }
  // A validated no-delta calculation is not new geometry. Re-admitting a
  // current zero-quad publication as a missing image perpetually advances
  // its mesh revision and prevents enter warmup from ever settling.
  if (world.HasCurrentOccludedSlicePublication(coord))
  {
    return;
  }

  const int64_t horiz =
      ChunkRepairHorizontalDistance({coord.x, coord.z}, {focus_g.x, focus_g.z});
  const double demand_now_ms = VisualObligationNowMs();
  if (CheckShadowDemandSkip(world, mesh, plan, coord, column, ground,
                            finalize_gate, light_repair_reserved,
                            attempt_rollback))
  {
    return;
  }

  // Preserve an exact retry owner for every drawable whose installed light
  // mesh revision is behind the chunk's current light field.
  const UChunk *relit_chunk =
      world.BlockWorld.GetChunkManager().GetChunk(coord);
  const uint64_t field_light_rev =
      relit_chunk ? relit_chunk->GetLightFieldRevision() : 0;
  const uint64_t meshed_light_rev =
      mesh->GetCache().GetMeshedLightRevision(coord);
  const uint64_t published_light_rev =
      mesh->GetCache().GetMeshPublishRevs(coord).light_rev;
  const bool revision_stale = meshed_light_rev < field_light_rev ||
                              published_light_rev < field_light_rev;
  const bool provisional_preview =
      mesh->GetCache().HasProvisionalLightPreview(coord);
  const bool stale_drawable = relit_chunk &&
                              mesh->HasDrawableGreedyMesh(coord) &&
                              (provisional_preview || revision_stale);
  if (stale_drawable && (revision_stale || horiz <= 4))
  {
    const bool had_stale_remesh_debt =
        mesh->GetCache().HasPendingStaleLightRemesh(coord);
    mesh->QueueStaleLightRemesh(coord);
    if (!had_stale_remesh_debt &&
        mesh->GetCache().HasPendingStaleLightRemesh(coord))
    {
      world.GetRenderDemandStore().NoteLifecycleEvent(
          coord, DemandTransitionKind::StaleLightRemeshQueued);
    }
  }

  // Sysreset v5: hinterland drops when admit dry; focus horiz<=4 always
  // enqueues (PreferKick==0 cannot own pending GPU alone).
  const bool dirty_admit_budget = mesh->TryConsumeDirtyAdmit();
  if (!dirty_admit_budget && horiz > 4)
  {
    if (stale_drawable && audit_relight)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "dirty_admit coord=(" + std::to_string(coord.x) + "," +
              std::to_string(coord.y) + "," + std::to_string(coord.z) +
              ") result=denied_far priority=" + std::to_string(priority) +
              " horiz=" + std::to_string(horiz) + " focus=(" +
              std::to_string(focus_g.x) + "," + std::to_string(focus_g.z) +
              ") field_light_rev=" + std::to_string(field_light_rev) +
              " meshed_light_rev=" + std::to_string(meshed_light_rev) +
              " durable_owner=" +
              std::to_string(
                  mesh->GetCache().HasPendingStaleLightRemesh(coord)) +
              " invalidation_backlog=" +
              std::to_string(mesh->GetCache().GetStaleLightRemeshBacklogN()) +
              " dirty=" + std::to_string(mesh->IsChunkMeshDirty(coord)));
    }
    return;
  }
  if (audit_relight)
  {
    UChunkMeshCache::LitApplyMeshProbe probe{};
    mesh->FillLitApplyMeshProbe(coord, probe);
    if (probe.has_drawable && probe.meshed_light_rev < field_light_rev)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "dirty_admit coord=(" + std::to_string(coord.x) + "," +
              std::to_string(coord.y) + "," + std::to_string(coord.z) +
              ") result=" +
              std::string(dirty_admit_budget ? "admitted" : "focus_bypass") +
              " priority=" + std::to_string(priority) +
              " horiz=" + std::to_string(horiz) + " focus=(" +
              std::to_string(focus_g.x) + "," + std::to_string(focus_g.z) +
              ") field_light_rev=" + std::to_string(field_light_rev) +
              " meshed_light_rev=" + std::to_string(probe.meshed_light_rev) +
              " dirty=" + std::to_string(mesh->IsChunkMeshDirty(coord)));
    }
  }
  // A23 D0/D1: equal-rev CaptureStore hit re-bakes the same dark vertices —
  // Invalidate so the next build re-reads GetLightData().
  {
    UChunkMeshCache::LitApplyMeshProbe dark_probe{};
    mesh->FillLitApplyMeshProbe(coord, dark_probe);
    if (dark_probe.has_drawable &&
        (dark_probe.fully_dark ||
         ((dark_probe.gpu_has_dark_face ||
           mesh->GetCache().ChunkHasFullyDarkFace(coord)) &&
          mesh->ChunkHasStaleDarkFaces(coord, world.BlockWorld))))
    {
      mesh->GetCache().InvalidateMeshCapture(coord);
    }
  }
  bool recent_draw_gate_reject = false;
  bool visible_remesh_priority = false;
  if (priority)
  {
    mesh->MarkDirtyPriority(coord,
                            MeshRevisionBumpReason::PriorityRelitInstallRepair);
    recent_draw_gate_reject = world.WasRecentlyRendererDrawGateRejected(coord);
    if (recent_draw_gate_reject)
    {
      visible_remesh_priority =
          mesh->GetCache().PrioritizeVisibleLightRepairRemesh(coord);
    }
    ++world.PhysicsTelemetryData.FmDirtyEnqueueN;
    ++world.PhysicsTelemetryData.FmDirtyEnqueueFromMarkRelitN;
  }
  else
  {
    mesh->MarkDirty(coord, MeshRevisionBumpReason::MarkRelitInstall);
  }
  // A drawable light repair belongs in the protected remesh lane no matter
  // whether the first dirty owner came from the ordinary budget, focus
  // bypass, or the priority admission path.
  if (stale_drawable)
  {
    visible_remesh_priority =
        mesh->GetCache().PrioritizeVisibleLightRepairRemesh(coord);
    world.GetRenderDemandStore().NoteLifecycleEvent(
        coord, DemandTransitionKind::StaleLightRemeshDirtyAdmitted);
  }
  ++world.PhysicsTelemetryData.MarkRelitScheduleN;
  ++dirty_admitted_n;
  UChunkRenderDemandStore &repair_demand = world.GetRenderDemandStore();
  if (audit_relight &&
      repair_demand.HasOpenSkyRepairPending(coord, field_light_rev))
  {
    int32_t dirty_queue_index = -1;
    int32_t dirty_queue_size = 0;
    const uint8_t dirty_queue_kind = mesh->GetCache().GetDirtyQueueTrace(
        coord, dirty_queue_index, dirty_queue_size);
    const ChunkRenderDemandRecord *repair = repair_demand.Find(coord);
    CubatariumLogInfo(
        "RelightAudit",
        "open_sky_repair_admit coord=(" + std::to_string(coord.x) + "," +
            std::to_string(coord.y) + "," + std::to_string(coord.z) +
            ") event=" +
            std::to_string(repair ? repair->open_sky_repair_event_id : 0) +
            " target_light=" + std::to_string(field_light_rev) +
            " published_geom=" +
            std::to_string(mesh->GetCache().GetMeshPublishRevs(coord).geom_rev) +
            " mesh_revision=" +
            std::to_string(mesh->GetCache().GetChunkMeshRevision(coord)) +
            " dirty=" + std::to_string(mesh->IsChunkMeshDirty(coord)) +
            " dirty_queue=" + std::to_string(dirty_queue_kind) + ":" +
            std::to_string(dirty_queue_index) + "/" +
            std::to_string(dirty_queue_size) + " dirty_age_frames=" +
            std::to_string(mesh->GetCache().GetDirtyQueueAgeFrames(coord)) +
            " inflight=" + std::to_string(mesh->HasInflightMeshBuild(coord)) +
            " gpu_pending=" + std::to_string(mesh->IsPendingGpuApply(coord)));
  }
  RecordAdmittedStageTrace(world, mesh, coord, priority,
                           visible_remesh_priority, recent_draw_gate_reject,
                           ElapsedMs(dirty_t0, Clock::now()), demand_now_ms);
}

void ULitApplyInstaller::ExecuteLitApplyPlan(UWorld &world,
                                             const LitApplyPlan &plan,
                                             const glm::ivec2 &column,
                                             const glm::ivec3 &ground,
                                             bool finalize_gate,
                                             bool light_repair_reserved)
{
  if (!world.MeshService)
  {
    return;
  }
  // Unsupported block coordinates retain their existing pending owner.
  if (!ColumnRelitRecordDomain::PlanSupported(plan, column, ground))
  {
    return;
  }
  UWorldMeshService *const mesh = world.MeshService.get();
  AttemptRollback attempt_rollback;
  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  const auto birth_protocol = ColumnRecordProducerProtocol::Plan(plan);
  const glm::ivec3 birth_position(column.x, ground.y, column.y);
  ColumnRecord &col_rec = world.GetColumnRecords().GetOrCreate(
      column,
      BuildPlanOrigin(world, plan, birth_protocol, ground, finalize_gate,
                      light_repair_reserved,
                      ColumnRecordProducerKind::PlanEntry, birth_position));
  for (const glm::ivec3 &coord : plan.prefer_kick_gpu)
  {
    mesh->PreferKickPendingGpuQueued(coord);
    ++world.PhysicsTelemetryData.MarkRelitPreferKickN;
  }
  // Ownership LightConverge: PreferKick does NOT NotePublishProgress /
  // Publishing (v3 honesty / dd7871ab). Progress only after Dirty admit below.
  if (plan.note_prefer_kick_stall)
  {
    world.GetColumnRecords().NotePreferKickStall(
        column,
        BuildPlanOrigin(world, plan, birth_protocol, ground, finalize_gate,
                        light_repair_reserved,
                        ColumnRecordProducerKind::PlanStall, birth_position));
  }
  for (const glm::ivec3 &coord : plan.request_raa)
  {
    mesh->RequestRemeshAfterApply(coord);
    ++world.PhysicsTelemetryData.MarkRelitRemeshAfterApplyN;
  }
  if (!plan.mark_dirty_priority.empty() || !plan.mark_dirty.empty())
  {
    const auto dirty_t0 = Clock::now();
    const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
    const glm::ivec3 focus_g = UChunkManager::WorldToChunk(focus_block);
    int dirty_admitted_n = 0;
    for (const glm::ivec3 &coord : plan.mark_dirty_priority)
    {
      AdmitDirtyChunk(world, mesh, plan, coord, /*priority=*/true, focus_g,
                      column, ground, finalize_gate, light_repair_reserved,
                      audit_relight, attempt_rollback, dirty_admitted_n);
    }
    for (const glm::ivec3 &coord : plan.mark_dirty)
    {
      AdmitDirtyChunk(world, mesh, plan, coord, /*priority=*/false, focus_g,
                      column, ground, finalize_gate, light_repair_reserved,
                      audit_relight, attempt_rollback, dirty_admitted_n);
    }
    world.PhysicsTelemetryData.MarkRelitMarkDirtyMs +=
        ElapsedMs(dirty_t0, Clock::now());
    // Progress honesty: only when >=1 Dirty actually admitted.
    if (dirty_admitted_n > 0)
    {
      world.GetColumnRecords().NotePublishProgress(
          column,
          BuildPlanOrigin(world, plan, birth_protocol, ground, finalize_gate,
                          light_repair_reserved,
                          ColumnRecordProducerKind::PlanProgress,
                          birth_position, dirty_admitted_n));
      if (col_rec.visual == ColumnVisualState::NeedRelight ||
          col_rec.visual == ColumnVisualState::NeedRemesh ||
          col_rec.visual == ColumnVisualState::Ready)
      {
        col_rec.visual = ColumnVisualState::Publishing;
      }
    }
  }
  world.PhysicsTelemetryData.MarkRelitSkipAlreadyDirtyN +=
      plan.skip_already_dirty_n;
  world.PhysicsTelemetryData.MarkRelitSkipInflightN += plan.skip_inflight_n;
  world.PhysicsTelemetryData.MarkRelitSuppressEnterSettledN +=
      plan.suppress_enter_settled_n;
  if (plan.path == ColumnInstallPath::PrimaryConsume)
  {
    ++world.PhysicsTelemetryData.MarkRelitPathPrimaryConsumeN;
  }
  if (plan.erase_inflight)
  {
    world.ReleaseInactiveAsyncRelightColumn(column);
  }
  if (finalize_gate && plan.erase_pending_light)
  {
    world.ClearPendingLightBeforeMesh(column);
  }
  if (finalize_gate && !world.IsPendingLightBeforeMesh(column))
  {
    world.SetColumnEmergeState(ground, plan.fsm_after);
    if (world.Persistence && plan.persistence_light_complete)
    {
      world.Persistence->SetColumnLightComplete(column, true,
                                                "relight_install_finalized");
    }
    if (plan.fsm_after == ColumnEmergeState::LitReady &&
        col_rec.visual == ColumnVisualState::Publishing)
    {
      col_rec.visual = ColumnVisualState::Ready;
      col_rec.publish_progress_frames = 0;
      col_rec.prefer_kick_stall_frames = 0;
    }
  }
  if (plan.enqueue_first_mesh)
  {
    const glm::ivec2 fm_col =
        plan.first_mesh_column.x != 0 || plan.first_mesh_column.y != 0
            ? plan.first_mesh_column
            : column;
    GetColumnFlowExecutor().EnqueueForWorld(world, fm_col,
                                            ColumnWorkKind::FirstMesh,
                                            /*priority=*/70);
    ++world.PhysicsTelemetryData.MarkRelitEnqueueFirstMeshN;
  }
}

void ULitApplyInstaller::HandleEmptyRelitChunks(
    UWorld &world, const std::vector<glm::ivec2> &primary_grounds,
    bool finalize_pending_gate, bool slim_install, bool enter_quiesce)
{
  if (!slim_install)
  {
    const auto empty_t0 = Clock::now();
    for (const glm::ivec2 &g : primary_grounds)
    {
      world.ReleaseInactiveAsyncRelightColumn(g);
      if (!finalize_pending_gate)
      {
        continue;
      }
      if (!world.ClearPendingLightBeforeMesh(g) ||
          !world.HasCurrentColumnLightCoverage(
              g, world.ProceduralTemplate.MinHeight,
              world.ProceduralTemplate.MaxHeight))
      {
        continue;
      }
      world.SetColumnEmergeState(glm::ivec3(g.x, 0, g.y),
                                 ColumnEmergeState::LitReady);
      if (world.MeshService && !enter_quiesce)
      {
        const glm::ivec3 ground(g.x, 0, g.y);
        const int sea = world.ProceduralTemplate.SeaLevel;
        const int max_y = world.ProceduralTemplate.MaxHeight;
        const int dirty_min = RepairBlockBandLower(
            sea, CHUNK_SIZE, world.ProceduralTemplate.MinHeight);
        const int dirty_max = RepairBlockBandUpper(sea, CHUNK_SIZE * 2, max_y);
        world.MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
            ground, dirty_min, dirty_max,
            /*include_horizontal_neighbors=*/false,
            MeshRevisionBumpReason::PriorityRelitInstallRepair);
      }
    }
    world.PhysicsTelemetryData.MarkRelitEmptyRelitMs +=
        ElapsedMs(empty_t0, Clock::now());
    return;
  }
  for (const glm::ivec2 &g : primary_grounds)
  {
    world.ReleaseInactiveAsyncRelightColumn(g);
    if (!finalize_pending_gate)
    {
      continue;
    }
    if (!world.ClearPendingLightBeforeMesh(g) ||
        !world.HasCurrentColumnLightCoverage(
            g, world.ProceduralTemplate.MinHeight,
            world.ProceduralTemplate.MaxHeight))
    {
      continue;
    }
    world.SetColumnEmergeState(glm::ivec3(g.x, 0, g.y),
                               ColumnEmergeState::LitReady);
  }
}

void ULitApplyInstaller::CollectPrimaryColumnSnapshots(
    UWorld &world, const std::vector<glm::ivec3> &relit_chunks,
    const glm::ivec2 &key, bool revision_stale, LitApplyColumnInput &in)
{
  in.relit_chunks.reserve(4);
  const auto snap_t0 = Clock::now();
  for (const glm::ivec3 &coord : relit_chunks)
  {
    if (coord.x != key.x || coord.z != key.y)
    {
      continue;
    }
    ColumnChunkSnapshot snap = BuildLitApplyChunkSnapshot(
        world.MeshService.get(), world.BlockWorld, coord, revision_stale);
    if (const ColumnRecord *rec = world.GetColumnRecords().Find(key))
    {
      snap.has_publish_progress = rec->publish_progress_frames > 0;
      snap.prefer_kick_stall_frames = rec->prefer_kick_stall_frames;
      snap.visual = rec->visual;
    }
    if (snap.fully_dark && snap.has_drawable)
    {
      ColumnRecordProducerProtocol protocol;
      protocol.Count(1);
      protocol.Snapshot(snap);
      ColumnRecord &rec = world.GetColumnRecords().GetOrCreate(
          key, world.MakeColumnRecordBirthProducer(
                   ColumnRecordProducerKind::RelitSnapshot, &snap, snap.coord,
                   protocol.value, protocol.items));
      if (rec.visual == ColumnVisualState::Ready ||
          rec.visual == ColumnVisualState::PublishedEmpty)
      {
        rec.visual = ColumnVisualState::NeedRelight;
      }
      snap.visual = rec.visual;
    }
    in.relit_chunks.push_back(snap);
    if (snap.has_drawable)
    {
      in.any_drawable = true;
      in.column_has_drawable = true;
    }
    if (snap.has_greedy || snap.soft_defer)
    {
      in.had_mesh = true;
    }
    if (!snap.has_drawable && (snap.has_greedy || snap.soft_defer) &&
        (in.has_fm_ticket || snap.inflight || snap.gpu_pending))
    {
      in.soft_defer_empty_owned = true;
    }
  }
  world.PhysicsTelemetryData.MarkRelitSnapshotMs +=
      ElapsedMs(snap_t0, Clock::now());
}

void ULitApplyInstaller::EvaluateRelightTerminal(
    UWorld &world, const glm::ivec2 &key, const glm::ivec3 &ground,
    LitApplyColumnInput &in, bool any_fully_dark, bool any_still_stale,
    bool audit_relight, AttemptRollback &attempt_rollback,
    bool &open_sky_repair_required)
{
  const auto protocol = ColumnRecordProducerProtocol::Input(in);
  ColumnRecord &rec = world.GetColumnRecords().GetOrCreate(
      key, protocol.known
               ? world.MakeColumnRecordBirthProducer(
                     ColumnRecordProducerKind::RelitTerminal, &in, ground,
                     protocol.value, protocol.items, in.lit_band.min_y,
                     in.lit_band.max_y)
               : ColumnRecordBirthProducer{});
  const bool open_sky = world.EnterVisualGateCtrl.WasOpenSkyApplied(key);
  const uint64_t open_sky_event = world.EnterVisualGateCtrl.OpenSkyEventId(key);
  UChunkRenderDemandStore &demand = world.GetRenderDemandStore();
  const uint64_t world_epoch =
      world.MeshService->GetCache().GetCaptureStore().WorldEpoch();
  bool all_dark_slices_repaired = true;
  bool open_sky_repair_pending = false;
  int dark_drawable_slice_n = 0;
  for (const ColumnChunkSnapshot &snap : in.relit_chunks)
  {
    if (!snap.fully_dark || !snap.has_drawable)
    {
      continue;
    }
    ++dark_drawable_slice_n;
    const UChunk *chunk =
        world.BlockWorld.GetChunkManager().GetChunk(snap.coord);
    if (open_sky && open_sky_event != 0 && chunk)
    {
      demand.BindIdentity(snap.coord, world_epoch, chunk->GetIncarnation());
      const MeshPublishRevs published =
          world.MeshService->GetCache().GetMeshPublishRevs(snap.coord);
      demand.NotePublishedRevs(snap.coord, published.geom_rev,
                               published.light_rev);
      demand.NoteOpenSkyRepairRequired(snap.coord, open_sky_event,
                                       snap.light_field_rev);
    }
    open_sky_repair_pending =
        open_sky_repair_pending ||
        demand.HasOpenSkyRepairPending(snap.coord, snap.light_field_rev);
    if (open_sky &&
        !demand.IsOpenSkyRepairPublished(snap.coord, open_sky_event,
                                         snap.light_field_rev))
    {
      all_dark_slices_repaired = false;
    }
  }
  const bool open_sky_repair_published =
      open_sky && dark_drawable_slice_n > 0 && all_dark_slices_repaired;
  open_sky_repair_required =
      open_sky_repair_pending ||
      (open_sky && dark_drawable_slice_n > 0 && !open_sky_repair_published);
  const bool lit_or_lighting =
      world.IsColumnLitReady(ground) ||
      world.GetColumnEmergeState(ground) == ColumnEmergeState::Lighting;
  const bool equal_rev_fd = any_fully_dark && !any_still_stale;
  in.light_repair_once = false;

  const auto try_remint_repair = [&](uint64_t &attempt_counter)
  {
    bool live_pipeline = false;
    for (const ColumnChunkSnapshot &snap : in.relit_chunks)
    {
      if (LightRepairHasLivePipeline(snap.raa_pending, snap.gpu_pending,
                                     snap.inflight))
      {
        live_pipeline = true;
        break;
      }
    }
    const double now_ms = VisualObligationNowMs();
    if (ShouldRemintLightRepairDirty(
            /*obligation=*/true, live_pipeline, rec.visual_attempt_id,
            rec.visual_deadline_ms, now_ms))
    {
      for (const ColumnChunkSnapshot &snap : in.relit_chunks)
      {
        if (snap.fully_dark && world.MeshService)
        {
          world.MeshService->GetCache().InvalidateMeshCapture(snap.coord);
        }
      }
      in.light_repair_once = true;
      attempt_rollback.Arm(rec);
      rec.visual_attempt_id = attempt_counter++;
      rec.visual_deadline_ms = StampLightRepairDeadlineMs(now_ms);
      ++world.PhysicsTelemetryData.MarkRelitScheduleN;
    }
  };

  if (equal_rev_fd && lit_or_lighting)
  {
    if (IsLegalDarkEqualRevFullyDark(
            /*fully_dark=*/true, /*still_stale=*/false, open_sky,
            open_sky_repair_pending, open_sky_repair_published))
    {
      rec.legal_dark_settled = true;
      rec.visual_obligation = VisualObligation::LegalDark;
      rec.visual_attempt_id = 0;
      rec.visual_deadline_ms = 0;
      in.column_settled = true;
    }
    else if (NeedsOpenSkyEqualRevLightRepair(
                 /*fully_dark=*/true, /*still_stale=*/false, open_sky,
                 open_sky_repair_pending, open_sky_repair_published))
    {
      rec.legal_dark_settled = false;
      rec.visual_obligation = VisualObligation::LightRepair;
      in.column_settled = false;
      try_remint_repair(NextVisualAttempt);
    }
  }
  else if (any_still_stale)
  {
    rec.legal_dark_settled = false;
    rec.visual_obligation = VisualObligation::LightRepair;
    in.column_settled = false;
    // A41: open_sky still_stale without live pipeline -> SLA Dirty remint.
    if (open_sky)
    {
      try_remint_repair(NextStaleAttempt);
    }
  }
  else if (!any_fully_dark)
  {
    rec.legal_dark_settled = false;
    rec.visual_obligation = VisualObligation::LitDrawable;
    rec.visual_attempt_id = 0;
    rec.visual_deadline_ms = 0;
    in.column_settled = true;
  }
  else
  {
    rec.legal_dark_settled = false;
    in.column_settled = false;
  }

  if (audit_relight && (open_sky || open_sky_repair_pending) && any_fully_dark)
  {
    LogRelightTerminalAudit(key, in, demand, rec, any_still_stale, equal_rev_fd,
                            lit_or_lighting, open_sky_event,
                            open_sky_repair_pending, open_sky_repair_published);
  }
}

void ULitApplyInstaller::ProcessPrimaryColumn(
    UWorld &world, const std::vector<glm::ivec3> &relit_chunks,
    const glm::ivec2 &key, const BandRange &band, const glm::ivec3 &ground,
    const glm::ivec3 &column_origin, int64_t focus_horiz,
    const MarkRelitContext &ctx)
{
  if (!ctx.FinalizePendingGate && !ctx.VisibleDrawGateRepair)
  {
    world.ReleaseInactiveAsyncRelightColumn(key);
    return;
  }

  const auto primary_t0 = Clock::now();
  AttemptRollback attempt_rollback;
  LitApplyColumnInput in{};
  in.column = key;
  in.is_primary = true;
  in.finalize_gate = ctx.FinalizePendingGate;
  in.visible_slice_repair = ctx.VisibleDrawGateRepair;
  in.primary_only = ctx.PrimaryOnly;
  in.consume_mode = ctx.ConsumeMode;
  in.enter_gate = ctx.EnterGate;
  in.enter_quiesce = ctx.EnterQuiesce;
  in.suppress_relight_seam = world.SuppressRelightSeamDirty;
  in.priority_mesh = ctx.PriorityMesh;
  in.moving = ctx.Moving;
  in.focus_horiz = focus_horiz;
  in.lit_band.min_y = band.MinY;
  in.lit_band.max_y = band.MaxY;
  {
    const auto flow_t0 = Clock::now();
    in.has_fm_ticket = GetColumnFlowExecutor().HasTicketForWorld(
        world, key, ColumnWorkKind::FirstMesh);
    in.has_repair_ticket =
        GetColumnFlowExecutor().HasRepairTicketForWorld(world, key);
    world.PhysicsTelemetryData.MarkRelitFlowQueryMs +=
        ElapsedMs(flow_t0, Clock::now());
  }

  const bool revision_stale = ctx.SlimInstall && ctx.PrimaryOnly;
  CollectPrimaryColumnSnapshots(world, relit_chunks, key, revision_stale, in);

  const bool damp_cruise_ingress =
      world.PhysicsTelemetryData.EditImmediateN <= 0 &&
      ShouldDampCruiseIngressSeamRemesh(
          ctx.Moving, world.PhysicsTelemetryData.NearMeshRepairPressure > 0,
          world.PhysicsTelemetryData.MissHoriz);
  const bool damp_stand_vb = ShouldDampMarkRelitRemeshOnStandVbDebt(
      ctx.Moving, world.PhysicsTelemetryData.VisibleBlackNoTicketN,
      world.PhysicsTelemetryData.VisibleBlackFocusN);
  if (!ctx.Moving && world.PhysicsTelemetryData.MarkRelitInvokedN > 0)
  {
    ++StandSeamRelitFrames;
  }
  else
  {
    StandSeamRelitFrames = 0;
  }
  const bool damp_stand_seam_burst = !ctx.Moving && StandSeamRelitFrames > 4;
  // Phase 5.7R6: do not damp SoftDefer-empty remesh under focus lit carve.
  const bool carve_lit = ShouldCarveFocusLitCompletion(
      world.PhysicsTelemetryData.RelightFifoN,
      world.PhysicsTelemetryData.FocusMissingMesh != 0,
      world.PhysicsTelemetryData.MissHoriz, /*pending_light_near=*/true);
  in.damp_soft_empty_remesh =
      !carve_lit &&
      ShouldDampMarkRelitRemeshOnSoftDeferEmpty(
          in.soft_defer_empty_owned, in.any_drawable,
          damp_cruise_ingress || damp_stand_vb || damp_stand_seam_burst);

  bool any_fully_dark = false;
  bool any_still_stale = false;
  for (const ColumnChunkSnapshot &snap : in.relit_chunks)
  {
    any_fully_dark = any_fully_dark || snap.fully_dark;
    any_still_stale = any_still_stale || snap.still_stale;
  }
  in.force_stale_ticket = ShouldForceMarkRelitForTicketedStale(
      ctx.ConsumeMode, in.has_repair_ticket, any_fully_dark, any_still_stale,
      focus_horiz);

  bool open_sky_repair_required = false;
  EvaluateRelightTerminal(world, key, ground, in, any_fully_dark,
                          any_still_stale, ctx.AuditRelight, attempt_rollback,
                          open_sky_repair_required);

  if (in.force_stale_ticket)
  {
    ++world.PhysicsTelemetryData.MarkRelitForceStaleN;
  }
  if (in.has_repair_ticket && !world.ColumnHasRepairProgress(key) &&
      any_fully_dark)
  {
    ++world.PhysicsTelemetryData.MarkRelitHitStalledN;
  }

  const auto plan_t0 = Clock::now();
  LitApplyPlan plan = PlanColumnInstall(in);
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    LogStalePlanAudit(in, plan);
  }
  // A41: keep PL while LightRepair; clear on LegalDark / LitDrawable.
  const bool light_repair =
      any_still_stale || in.light_repair_once || open_sky_repair_required;
  if (light_repair)
  {
    plan.erase_pending_light = false;
    if (any_still_stale && world.Persistence &&
        world.AsyncRelightColumnsInFlight.count(key) == 0)
    {
      world.Persistence->EnqueueTerrainColumnRelight(
          column_origin.x, column_origin.z, /*priority=*/true, band.MinY,
          band.MaxY, __FUNCTION__, &world);
      ++world.PhysicsTelemetryData.MarkRelitScheduleN;
    }
  }
  else if (ShouldClearPendingAfterRelightTerminal(
               world.IsColumnLitReady(ground) ||
                   world.GetColumnEmergeState(ground) ==
                       ColumnEmergeState::Lighting,
               /*all_slices_terminal=*/!any_still_stale, any_still_stale))
  {
    plan.erase_pending_light = true;
  }
  world.PhysicsTelemetryData.MarkRelitPlanMs += ElapsedMs(plan_t0, Clock::now());

  const bool focus_no_mesh_debt =
      world.PhysicsTelemetryData.ColumnLoadedNoMeshN > 0 ||
      world.PhysicsTelemetryData.UnfinishedVisual > 0;
  const bool visual_holes = world.PhysicsTelemetryData.UnfinishedVisual > 0;
  const bool mark_missing_once = ShouldMarkMissingOnceOnLitReady(
      ctx.FinalizePendingGate, ctx.SlimInstall || ctx.ConsumeMode,
      plan.schedule_n, focus_horiz, focus_no_mesh_debt);
  const bool mark_missing_cruise =
      !mark_missing_once &&
      ShouldMarkMissingOnCruiseMovingHoles(ctx.Moving, visual_holes,
                                           focus_horiz, 4) &&
      focus_no_mesh_debt && ctx.FinalizePendingGate && plan.schedule_n == 0;
  if (mark_missing_once || mark_missing_cruise)
  {
    plan.enqueue_first_mesh = true;
    plan.first_mesh_column = key;
    plan.fsm_after = ColumnEmergeState::Meshing;
    ++world.PhysicsTelemetryData.AdmitCandidatesN;
    if (!in.has_fm_ticket)
    {
      plan.erase_pending_light = false;
    }
  }
  const auto exec_t0 = Clock::now();
  ExecuteLitApplyPlan(world, plan, key, ground, ctx.FinalizePendingGate,
                      in.light_repair_once);
  world.PhysicsTelemetryData.MarkRelitExecMs += ElapsedMs(exec_t0, Clock::now());
  world.PhysicsTelemetryData.MarkRelitPrimaryColumnMs +=
      ElapsedMs(primary_t0, Clock::now());
}

void ULitApplyInstaller::ProcessNeighborSeamColumn(
    UWorld &world, const glm::ivec2 &key, const BandRange &band,
    const glm::ivec3 &ground, int64_t focus_horiz, const MarkRelitContext &ctx)
{
  if (ctx.PrimaryOnly || focus_horiz > 1)
  {
    return;
  }
  if (world.PendingLightBeforeMesh.count(key) != 0 ||
      !world.IsColumnLitReady(ground))
  {
    return;
  }
  if (ctx.EnterQuiesce || !world.MeshService ||
      world.MeshService->GetDirtyCount() >= 350)
  {
    return;
  }
  const int dirty_min =
      RepairBlockBandLower(band.MinY, 1, world.ProceduralTemplate.MinHeight);
  const int dirty_max = RepairBlockBandUpper(band.MaxY, 1, ctx.ColumnMaxY);
  if (dirty_max < dirty_min)
  {
    return;
  }
  const auto seam_t0 = Clock::now();
  if (!GetColumnFlowExecutor().Scheduler().Contains(key,
                                                    ColumnWorkKind::FirstMesh))
  {
    GetColumnFlowExecutor().EnqueueForWorld(world, key,
                                            ColumnWorkKind::FirstMesh,
                                            /*priority=*/65);
  }
  if (world.MeshService && world.MeshService->IsWorkerCaptureEnabled())
  {
    world.MeshService->PrefetchMeshCapture(world.GetBlockWorld(), ground);
  }
  world.PhysicsTelemetryData.MarkRelitNeighborSeamMs +=
      ElapsedMs(seam_t0, Clock::now());
}

void ULitApplyInstaller::FinalizeOrphanPrimaryGrounds(
    UWorld &world, const std::vector<glm::ivec2> &primary_grounds,
    const std::vector<glm::ivec2> &covered_columns, bool priority_mesh)
{
  const auto orphan_t0 = Clock::now();
  std::unordered_set<glm::ivec2, UWorld::GroundColumnHash> covered(
      covered_columns.begin(), covered_columns.end());
  const int sea = world.ProceduralTemplate.SeaLevel;
  const int column_max_y = world.ProceduralTemplate.MaxHeight;
  for (const glm::ivec2 &g : primary_grounds)
  {
    if (covered.count(g) != 0)
    {
      continue;
    }
    world.ReleaseInactiveAsyncRelightColumn(g);
    if (!world.ClearPendingLightBeforeMesh(g) ||
        !world.HasCurrentColumnLightCoverage(
            g, world.ProceduralTemplate.MinHeight,
            world.ProceduralTemplate.MaxHeight))
    {
      continue;
    }
    const glm::ivec3 ground(g.x, 0, g.y);
    world.SetColumnEmergeState(ground, ColumnEmergeState::LitReady);
    const int dirty_min =
        RepairBlockBandLower(sea, CHUNK_SIZE, world.ProceduralTemplate.MinHeight);
    const int dirty_max =
        RepairBlockBandUpper(sea, CHUNK_SIZE * 2, column_max_y);
    if (priority_mesh)
    {
      world.MeshService->MarkTerrainChunkMeshDirtySeamedPriority(
          ground, dirty_min, dirty_max,
          /*include_horizontal_neighbors=*/false,
          MeshRevisionBumpReason::PriorityRelitInstallRepair);
    }
    else
    {
      world.MeshService->MarkTerrainChunkMeshDirtySeamed(
          ground, dirty_min, dirty_max,
          /*include_horizontal_neighbors=*/false,
          MeshRevisionBumpReason::RelitOrphanGround);
    }
    world.SetColumnEmergeState(ground, ColumnEmergeState::Meshing);
  }
  world.PhysicsTelemetryData.MarkRelitOrphanGroundMs +=
      ElapsedMs(orphan_t0, Clock::now());
}

void ULitApplyInstaller::MarkRelitChunksForMesh(
    UWorld &world, const std::vector<glm::ivec3> &relit_chunks,
    bool priority_mesh, const std::vector<glm::ivec2> &primary_grounds,
    bool finalize_pending_gate, bool primary_only,
    bool visible_draw_gate_repair)
{
  // A mixed supported/unsupported batch must not finalize only its valid band.
  if (!ColumnRelitRecordDomain::Supported(relit_chunks, primary_grounds))
  {
    return;
  }
  ++world.PhysicsTelemetryData.MarkRelitInvokedN;
  const auto total_t0 = Clock::now();
  for (const glm::ivec3 &coord : relit_chunks)
  {
    world.NoteChunkSliceLightCalculationSettled(coord);
  }
  MarkRelitContext ctx{};
  ctx.PriorityMesh = priority_mesh;
  ctx.FinalizePendingGate = finalize_pending_gate;
  ctx.PrimaryOnly = primary_only;
  ctx.VisibleDrawGateRepair = visible_draw_gate_repair;
  ctx.EnterGate = world.EnterLitGateActive;
  ctx.AuditRelight = IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  {
    const auto setup_t0 = Clock::now();
    world.EnterLitQuiesceLatched = EnterPublicationQuiesceAllowed(
        ctx.EnterGate,
        ctx.EnterGate && world.SampleRequiredPresentationCoverage(
                                  RequiredPresentationProbeMode::StopOnDebt)
                                  .Ready());
    world.PhysicsTelemetryData.MarkRelitSetupMs +=
        ElapsedMs(setup_t0, Clock::now());
  }
  ctx.EnterQuiesce = ctx.EnterGate && world.EnterLitQuiesceLatched;
  const glm::ivec3 focus_chunk =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const int vb_no_ticket_n = world.PhysicsTelemetryData.VisibleBlackNoTicketN;
  const int vb_focus_n = world.PhysicsTelemetryData.VisibleBlackFocusN;
  const int vb_stalled_n = world.PhysicsTelemetryData.VisibleBlackStalledN;
  ctx.ConsumeMode =
      IsTicketedVbConsumeMode(vb_no_ticket_n, vb_focus_n, vb_stalled_n,
                              /*moving=*/false) ||
      ShouldConsumeUnlitTicketedVbStand(
          false, vb_focus_n, vb_no_ticket_n,
          static_cast<int>(world.PhysicsTelemetryData.ChunkMeshedUnlitHidden),
          world.PhysicsTelemetryData.PendingLightFocus);
  ctx.SlimInstall =
      ShouldUsePrimarySlimInstallPath(primary_only, ctx.EnterGate,
                                      ctx.EnterQuiesce) ||
      ctx.ConsumeMode ||
      ShouldUseEnterSlimInstallPath(ctx.EnterGate, ctx.EnterQuiesce,
                                    primary_only);

  if (relit_chunks.empty())
  {
    HandleEmptyRelitChunks(world, primary_grounds, finalize_pending_gate,
                           ctx.SlimInstall, ctx.EnterQuiesce);
    world.PhysicsTelemetryData.MarkRelitTotalMs +=
        ElapsedMs(total_t0, Clock::now());
    return;
  }

  std::unordered_set<glm::ivec2, UWorld::GroundColumnHash> primary_set;
  primary_set.reserve(primary_grounds.size() * 2 + 1);
  for (const glm::ivec2 &g : primary_grounds)
  {
    primary_set.insert(g);
  }
  if (finalize_pending_gate && world.MeshService && !primary_grounds.empty() &&
      !ctx.SlimInstall)
  {
    world.MeshService->GetCache().SetJustRelitFirstMeshColumn(
        primary_grounds.front(), true);
  }

  std::unordered_map<glm::ivec2, BandRange, UWorld::GroundColumnHash> bands;
  bands.reserve(relit_chunks.size());
  {
    const auto band_t0 = Clock::now();
    for (const glm::ivec3 &coord : relit_chunks)
    {
      const glm::ivec2 col(coord.x, coord.z);
      if (ShouldFilterMarkRelitBandsToPrimary(primary_only ||
                                              ctx.SlimInstall) &&
          primary_set.count(col) == 0)
      {
        continue;
      }
      const auto block_origin = RepairChunkBlockOrigin(coord);
      if (!block_origin)
      {
        continue;
      }
      BandRange &band = bands[col];
      const int chunk_base_y = block_origin->y;
      band.MinY = (std::min)(band.MinY, chunk_base_y);
      band.MaxY =
          (std::max)(band.MaxY, ColumnRelitRecordDomain::LastBlock(chunk_base_y));
    }
    world.PhysicsTelemetryData.MarkRelitBandMs +=
        ElapsedMs(band_t0, Clock::now());
    world.PhysicsTelemetryData.MarkRelitBandsN +=
        static_cast<int>(bands.size());
  }

  ctx.ColumnMaxY = world.ProceduralTemplate.MaxHeight;
  ctx.SeaLevel = world.ProceduralTemplate.SeaLevel;
  ctx.Moving =
      world.LastMovementSpeed > world.ProceduralTemplate.MovementPrefetchThreshold;

  std::vector<glm::ivec2> covered_columns;
  covered_columns.reserve(bands.size());
  for (auto &[key, band] : bands)
  {
    covered_columns.push_back(key);
    const glm::ivec3 ground(key.x, 0, key.y);
    const auto column_origin = RepairChunkBlockOrigin(ground);
    if (!column_origin)
    {
      continue;
    }
    const bool is_primary = primary_set.count(key) != 0;
    const int64_t focus_horiz =
        (std::max)(ChunkRepairAxisDistance(key.x, focus_chunk.x),
                   ChunkRepairAxisDistance(key.y, focus_chunk.z));
    if (is_primary)
    {
      ProcessPrimaryColumn(world, relit_chunks, key, band, ground,
                           *column_origin, focus_horiz, ctx);
    }
    else
    {
      ProcessNeighborSeamColumn(world, key, band, ground, focus_horiz, ctx);
    }
  }

  if (world.MeshService && !relit_chunks.empty() && !primary_only &&
      !ctx.Moving)
  {
    const auto prefetch_t0 = Clock::now();
    for (const glm::ivec3 &coord : relit_chunks)
    {
      world.MeshService->PrefetchMeshCapture(world.GetBlockWorld(), coord);
    }
    world.PhysicsTelemetryData.MarkRelitPrefetchMs +=
        ElapsedMs(prefetch_t0, Clock::now());
  }

  if (!finalize_pending_gate || !world.MeshService ||
      ShouldSkipMarkRelitOrphanGround(primary_only, ctx.ConsumeMode))
  {
    world.PhysicsTelemetryData.MarkRelitTotalMs +=
        ElapsedMs(total_t0, Clock::now());
    return;
  }

  FinalizeOrphanPrimaryGrounds(world, primary_grounds, covered_columns,
                               priority_mesh);
  world.PhysicsTelemetryData.MarkRelitTotalMs +=
      ElapsedMs(total_t0, Clock::now());
  if (kChunkDemandShadow())
  {
    const auto recon = world.GetRenderDemandStore().ReconcileMaintenance(
        /*max_n=*/32, VisualObligationNowMs());
    world.PhysicsTelemetryData.DemandReconcileMismatchN +=
        recon.mismatch_desired_vs_published;
    world.PhysicsTelemetryData.DemandShadowMismatchN =
        world.GetRenderDemandStore().ShadowMismatchN();
  }
}

ULitApplyInstaller &UWorld::GetLitApplyInstaller()
{
  if (!LitApplyInstaller)
  {
    LitApplyInstaller = std::make_unique<ULitApplyInstaller>();
  }
  return *LitApplyInstaller;
}

void UWorld::ExecuteLitApplyPlan(const LitApplyPlan &plan,
                                 const glm::ivec2 &column,
                                 const glm::ivec3 &ground, bool finalize_gate,
                                 bool light_repair_reserved)
{
  GetLitApplyInstaller().ExecuteLitApplyPlan(*this, plan, column, ground,
                                             finalize_gate,
                                             light_repair_reserved);
}

void UWorld::MarkRelitChunksForMesh(const std::vector<glm::ivec3> &relit_chunks,
                                    bool priority_mesh,
                                    const std::vector<glm::ivec2> &primary_grounds,
                                    bool finalize_pending_gate,
                                    bool primary_only,
                                    bool visible_draw_gate_repair)
{
  GetLitApplyInstaller().MarkRelitChunksForMesh(
      *this, relit_chunks, priority_mesh, primary_grounds, finalize_pending_gate,
      primary_only, visible_draw_gate_repair);
}

} // namespace cutum
