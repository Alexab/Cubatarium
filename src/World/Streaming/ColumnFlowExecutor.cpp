#include "World/Core/WorldThreadState.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnFlowRecordDomain.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Streaming/ColumnDesiredStage.h"
#include "World/Streaming/ColumnEmergeState.h"
#include "World/Streaming/ColumnRecordCoordinator.h"
#include "World/Streaming/ColumnRecordProducerProtocol.h"
#include "World/Streaming/ColumnTicketMap.h"
#include "World/Streaming/ColumnVisualState.h"

#include "Core/FrameDeadline.h"
#include "World/View/IUWorldCameraView.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ColumnEmergeState.h"
#include "World/Streaming/ColumnRenderablePolicy.h"
#include "World/Streaming/NearFovWorkPriority.h"
#include "World/Streaming/OceanCruisePolicy.h"
#include "World/Streaming/OceanFrontierPolicy.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/VisualStagePolicy.h"
#include "WorldGen/Core/ProceduralSettings.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <unordered_set>
#include <vector>

namespace cutum
{

ColumnFlowRecordDomain UColumnFlowExecutor::ReadRecordDomain(
    const UWorld &world,int requested,glm::ivec3 focus,int radius) const noexcept
{
  ColumnFlowRecordDomain out;
  if(decide_world_!=&world)return out;
  const auto &store=world.GetColumnRecords();
  out.predecessor=store.ReadBirthSource();
  out.executor=this;
  out.scheduler=&SchedulerState;
  out.generation=store.GetFlowIntentGeneration();
  out.mesh_epoch=world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  out.focus=focus;
  out.radius=radius;
  out.requested=requested;
  const auto &settings=world.GetProceduralSettings();
  out.min_y=settings.MinHeight;
  out.max_y=settings.MaxHeight;
  out.bound=out.predecessor.world==&world&&out.predecessor.store==&store&&
      out.predecessor.manager==&world.GetBlockWorld().GetChunkManager()&&
      SchedulerState.LiveCount()<=UColumnFlowScheduler::kMaxLiveTickets;
  return out;
}

bool UColumnFlowExecutor::IsRecordDomainCurrent(const UWorld &world,int requested,
    glm::ivec3 focus,int radius,const ColumnFlowRecordDomain &source) const noexcept
{
  if(!source.Upper())return false;
  const auto now=ReadRecordDomain(world,requested,focus,radius);
  return now.bound&&now.predecessor.Same(source.predecessor)&&now.executor==source.executor&&
      now.scheduler==source.scheduler&&now.generation==source.generation&&
      now.mesh_epoch==source.mesh_epoch&&now.focus==source.focus&&now.radius==source.radius&&
      now.requested==source.requested&&now.min_y==source.min_y&&now.max_y==source.max_y;
}

ColumnRecordBirthProducer UColumnFlowExecutor::MakeRecordBirthProducer(
    UWorld &world,ColumnRecordProducerKind kind,const void *input,
    glm::ivec3 position,const ColumnRecordProducerProtocol &protocol) const noexcept
{
  const auto &store=world.GetColumnRecords();
  // Borrow the existing fixed binding directly. Minting an invocation origin
  // must not enumerate record nodes or reconstruct the source's cell totals.
  const auto &birth=store.Birth;
  const auto clock=birth.clock.lock();
  const auto generation=store.GetFlowIntentGeneration();
  if(!protocol.known||!protocol.items||!input||!clock||
     birth.world!=&world||birth.manager!=&world.GetBlockWorld().GetChunkManager()||
     !birth.frame||birth.overflow||!birth.revision||birth.revision==UINT64_MAX||
     kind<ColumnRecordProducerKind::FlowStage||kind>ColumnRecordProducerKind::FlowFocus||
     !generation||generation==UINT64_MAX)return {};
  ColumnRecordProducerData data;
  data.kind=kind;data.world=&world;data.owner=this;data.input=input;data.position=position;
  data.clock=birth.clock;data.frame=world.GetStreamingFrameEpoch();
  data.input_revision=*clock;data.source_revision=birth.revision;
  data.epoch=world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  data.incarnation=generation;data.protocol=protocol.value;data.items=protocol.items;
  data.min_y=position.y;data.max_y=position.y;
  return ColumnRecordBirthProducer(std::move(data));
}

ColumnRecordBirthProducer UColumnFlowExecutor::MakeItemBirthProducer(
    UWorld &world,ColumnRecordProducerKind kind,const ColumnWorkItem &input) const noexcept
{
  const auto protocol=ColumnRecordProducerProtocol::FlowItem(input,
      world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),
      world.GetColumnRecords().GetFlowIntentGeneration());
  return MakeRecordBirthProducer(world,kind,&input,
      {input.column.x,input.cy,input.column.y},protocol);
}

void UColumnFlowExecutor::BeginFrame()
{
  promote_pending_ = false;
  promote_enqueued_ = false;
  promote_priority_ = 0;
  promote_column_ = glm::ivec2(0);
}

void UColumnFlowExecutor::Clear()
{
  if (decide_world_)
    decide_world_->GetColumnRecords().InvalidateFlowIntents();
  SchedulerState.Clear();
  last_dispatch_frame_.clear();
  dispatch_expiry_.clear();
  relight_retry_after_frame_.clear();
  retry_expiry_.clear();
  intent_cursor_.reset();
  promote_pending_ = false;
  promote_enqueued_ = false;
  promote_priority_ = 0;
  promote_hold_valid_ = false;
  capture_pin_valid_ = false;
  capture_pin_hold_ = false;
  capture_pin_age_ = 0;
  PrevVbPub_ = -1;
  PrevNoTicket_ = -1;
  readiness_cache_.clear();
  readiness_cache_world_ = nullptr;
  decide_world_ = nullptr;
}

void UColumnFlowExecutor::AdvanceCooldownFrame()
{
  ++frame_counter_;
  while (!dispatch_expiry_.empty() &&
         frame_counter_ - dispatch_expiry_.front().second >= kEnqueueCooldownFrames)
  {
    const auto receipt = dispatch_expiry_.front();
    dispatch_expiry_.pop_front();
    const auto current = last_dispatch_frame_.find(receipt.first);
    if (current != last_dispatch_frame_.end() && current->second == receipt.second)
      last_dispatch_frame_.erase(current);
  }
  while (!retry_expiry_.empty() && retry_expiry_.front().second == frame_counter_)
  {
    const auto receipt = retry_expiry_.front();
    retry_expiry_.pop_front();
    const auto current = relight_retry_after_frame_.find(receipt.first);
    if (current != relight_retry_after_frame_.end() && current->second == receipt.second)
      relight_retry_after_frame_.erase(current);
  }
}

namespace
{
// Keep the previous stamp valid until its successor has an expiry entry.
// A failed first append must not leave a key with no retirement path.
template<class Map, class Receipts>
void ArmColumnCooldown(Map &index, Receipts &receipts,
                       const UColumnFlowExecutor::CooldownKey &key, uint32_t stamp)
{
  const auto [it, inserted] = index.try_emplace(key, stamp);
  try
  {
    receipts.emplace_back(key, stamp);
  }
  catch (...)
  {
    if (inserted) index.erase(it);
    throw;
  }
  if (!inserted) it->second = stamp;
}
}

void UColumnFlowExecutor::SetDispatchCooldown(const CooldownKey &key)
{
  ArmColumnCooldown(last_dispatch_frame_, dispatch_expiry_, key, frame_counter_);
}

void UColumnFlowExecutor::SetRelightRetryCooldown(const CooldownKey &key)
{
  ArmColumnCooldown(relight_retry_after_frame_, retry_expiry_, key,
                    frame_counter_ + kEnqueueCooldownFrames);
}

bool UColumnFlowExecutor::ForgetColumnWork(glm::ivec2 column)
{
  bool forgot_work = SchedulerState.RemoveColumn(column);
  if (decide_world_)
    forgot_work = decide_world_->GetColumnRecords().ForgetFlowIntents(column) || forgot_work;
  // Exactly four structural keys can belong to this column. Retirement must
  // not scan the history of every other column on each successful unload.
  for (const auto kind : {ColumnWorkKind::RelightThenMesh,
                          ColumnWorkKind::FirstMesh,
                          ColumnWorkKind::RemeshSeam,
                          ColumnWorkKind::PromoteRelight})
  {
    const auto key = MakeCooldownKey(column, kind);
    forgot_work = last_dispatch_frame_.erase(key) != 0 || forgot_work;
    forgot_work = relight_retry_after_frame_.erase(key) != 0 || forgot_work;
  }
  if (decide_world_)
  {
    auto &records = decide_world_->GetColumnRecords();
    forgot_work = records.GetFlowJobStage(column) != ColumnJobStage::Absent || forgot_work;
    ColumnRecordProducerProtocol protocol;protocol.Position({column.x,0,column.y});
    protocol.Add(static_cast<unsigned>(ColumnJobStage::Absent));protocol.Count(1);
    records.SetFlowJobStage(column, ColumnJobStage::Absent,
        MakeRecordBirthProducer(*decide_world_,ColumnRecordProducerKind::FlowRetirement,
            &column,{column.x,0,column.y},protocol));
  }

  if (promote_pending_ && promote_column_.x == column.x &&
      promote_column_.y == column.y)
  {
    promote_pending_ = false;
    promote_enqueued_ = false;
    promote_priority_ = 0;
    promote_column_ = glm::ivec2(0);
    forgot_work = true;
  }
  if (promote_hold_valid_ && promote_hold_col_.x == column.x &&
      promote_hold_col_.y == column.y)
  {
    promote_hold_valid_ = false;
    forgot_work = true;
  }
  if (capture_pin_valid_ && capture_pin_col_.x == column.x &&
      capture_pin_col_.y == column.y)
  {
    capture_pin_valid_ = false;
    capture_pin_hold_ = false;
    capture_pin_age_ = 0;
    forgot_work = true;
  }
  return forgot_work;
}

void UColumnFlowExecutor::SetCaptureWitnessPin(glm::ivec2 column, bool valid,
                                               int age, bool hold)
{
  capture_pin_valid_ = valid;
  capture_pin_col_ = column;
  capture_pin_age_ = age;
  capture_pin_hold_ = hold;
}

glm::ivec2
UColumnFlowExecutor::ResolveRelightPromoteColumn(glm::ivec2 fallback) const
{
  if (capture_pin_valid_ && capture_pin_hold_)
  {
    return capture_pin_col_;
  }
  if (promote_hold_valid_)
  {
    return promote_hold_col_;
  }
  return fallback;
}

ColumnJobStage UColumnFlowExecutor::GetColumnJobStage(glm::ivec2 column) const
{
  return decide_world_ ? decide_world_->GetColumnRecords().GetFlowJobStage(column)
                       : ColumnJobStage::Absent;
}

void UColumnFlowExecutor::SetColumnJobStage(UWorld &world, glm::ivec2 column,
                                            ColumnJobStage stage)
{
  ColumnRecordProducerProtocol protocol;protocol.Position({column.x,0,column.y});
  protocol.Add(static_cast<unsigned>(stage));protocol.Count(1);
  world.GetColumnRecords().SetFlowJobStage(column, stage,
      MakeRecordBirthProducer(world,ColumnRecordProducerKind::FlowStage,
          &stage,{column.x,0,column.y},protocol));
}

bool UColumnFlowExecutor::SyncColumnJobStageFromWorld(UWorld &world,
                                                      glm::ivec2 column)
{
  const glm::ivec3 ground(column.x, 0, column.y);
  const auto &proc = world.GetProceduralSettings();
  const int min_cy = FloorDiv(proc.MinHeight, CHUNK_SIZE);
  const int max_cy = FloorDiv(proc.MaxHeight, CHUNK_SIZE);
  const UChunkManager &chunk_mgr = world.GetBlockWorld().GetChunkManager();
  const bool has_chunk =
      chunk_mgr.HasChunk(glm::ivec3(column.x, min_cy, column.y));
  if (!has_chunk)
  {
    SetColumnJobStage(world, column, ColumnJobStage::Absent);
    return false;
  }

  UWorldMeshService &mesh = world.GetMeshService();
  const uint64_t input_rev = chunk_mgr.GetInputRevision();
  const void *geom_identity = chunk_mgr.GetGeometryInputRevisionIdentity().get();
  const uint64_t mesh_rev = mesh.GetMeshRevision();
  if (world.IsEnterSessionActive() || readiness_cache_world_ != &world ||
      readiness_cache_input_rev_ != input_rev ||
      readiness_cache_geom_identity_ != geom_identity ||
      readiness_cache_mesh_rev_ != mesh_rev)
  {
    readiness_cache_.clear();
    readiness_cache_world_ = &world;
    readiness_cache_input_rev_ = input_rev;
    readiness_cache_geom_identity_ = geom_identity;
    readiness_cache_mesh_rev_ = mesh_rev;
  }

  const uint64_t col_key =
      (static_cast<uint64_t>(static_cast<uint32_t>(column.x)) << 32) |
      static_cast<uint32_t>(column.y);
  bool lit_ready = false;
  bool render_ready = false;
  uint64_t published_gpu_handle = 0;
  const auto cached = readiness_cache_.find(col_key);
  if (cached != readiness_cache_.end())
  {
    lit_ready = cached->second.lit_ready;
    render_ready = cached->second.render_ready;
    published_gpu_handle = cached->second.published_gpu_handle;
  }
  else
  {
    // Missing queue metadata does not settle a section's calculation debt.
    // Coarse column labels are scheduling projections, not light certificates.
    const auto readiness = world.GetColumnReadiness(ground);
    lit_ready = readiness.lit;
    render_ready = readiness.render;
    // Q6: real published GPU residency token (slot+quads); never fabricate 1.
    // mesh_rev feeds published.mesh_version only (SyncFromWorldTruth), not
    // handle.
    if (render_ready)
    {
      for (int cy = min_cy; cy <= max_cy; ++cy)
      {
        const uint64_t token = mesh.GetCache().QueryLiveGpuResidencyToken(
            glm::ivec3(column.x, cy, column.y));
        if (token != 0)
        {
          published_gpu_handle = token;
          break;
        }
      }
    }
    readiness_cache_.emplace(
        col_key,
        CachedColumnReadiness{lit_ready, render_ready, published_gpu_handle});
  }

  bool gpu_pending = false;
  bool meshing = false;
  bool pending_light = !lit_ready || mesh.HasSoftDeferHeldInColumn(column);
  const bool any_gpu_pending = mesh.GetPendingGpuAppliesCount() > 0 ||
                               mesh.GetCache().GetGpuExtractInFlightCount() > 0;
  const bool any_meshing =
      mesh.GetDirtyCount() > 0 ||
      mesh.GetCache().GetAsyncBuilderInFlightCount() > 0 ||
      mesh.GetCache().GetPendingCaptureCount() > 0 ||
      mesh.GetCache().GetAsyncInFlightCount() > 0;
  const bool check_defer_lit =
      !pending_light &&
      (world.IsLightingRelightDeferred() ||
       world.IsPendingLightBeforeMesh(column) ||
       !world.MayMeshColumn(ground, false));
  if (any_gpu_pending || any_meshing || check_defer_lit)
  {
    for (int cy = min_cy; cy <= max_cy; ++cy)
    {
      const glm::ivec3 coord(column.x, cy, column.y);
      bool gpu_owned = false;
      if (any_gpu_pending)
      {
        gpu_owned =
            mesh.IsPendingGpuApply(coord) || mesh.IsGpuExtractInFlight(coord);
        if (gpu_owned)
        {
          gpu_pending = true;
        }
      }
      // ActiveMeshSourceRevision spans CPU compute and GPU publication. Its
      // continued ownership after transfer is not a second CPU worker. A newer
      // real CPU/capture job can still coexist with an older GPU ticket.
      if (!meshing && any_meshing &&
          (mesh.IsChunkMeshDirty(coord) ||
           mesh.GetCache().HasCpuMeshBuildInFlight(coord) ||
           mesh.GetCache().HasPendingCaptureWork(coord) ||
           (!gpu_owned && mesh.HasInflightMeshBuild(coord))))
      {
        meshing = true;
      }
      if (!pending_light && check_defer_lit &&
          mesh.GetCache().IsDeferMeshUntilLit(coord))
      {
        pending_light = true;
      }
      if ((!any_gpu_pending || gpu_pending) && (!any_meshing || meshing) &&
          (!check_defer_lit || pending_light))
      {
        break;
      }
    }
  }

  ColumnWorldTruth truth{};
  truth.has_chunk = has_chunk;
  truth.pending_light = pending_light;
  truth.lit_ready = lit_ready;
  truth.meshing = meshing;
  truth.gpu_pending = gpu_pending;
  truth.render_ready = render_ready;
  truth.published_gpu_handle = published_gpu_handle;

  ColumnRecordProducerProtocol protocol;protocol.Position(ground);
  protocol.Add(truth.has_chunk);protocol.Add(truth.pending_light);protocol.Add(truth.lit_ready);
  protocol.Add(truth.meshing);protocol.Add(truth.gpu_pending);protocol.Add(truth.render_ready);
  protocol.Add(truth.published_gpu_handle);protocol.Count(1);
  ColumnRecord &rec = world.GetColumnRecords().GetOrCreate(column,
      MakeRecordBirthProducer(world,ColumnRecordProducerKind::FlowTruth,&truth,ground,protocol));
  const ColumnJobStage from_record =
      UColumnRecordCoordinator::SyncFromWorldTruth(rec, truth);
  SetColumnJobStage(world, column, from_record);
#ifdef CUBATARIUM_COLUMN_STAGE_SHADOW
  // Only the diagnostic gauge consumes the legacy result. Keep the
  // coordinator's stage authoritative in both builds.
  return from_record != DeriveColumnJobStage(
      has_chunk, pending_light, lit_ready, meshing, gpu_pending, render_ready);
#else
  return false;
#endif
}

void UColumnFlowExecutor::SyncFocusRingColumnJobStages(UWorld &world,
                                                       glm::ivec3 focus_ground,
                                                       int focus_radius)
{
#ifdef CUBATARIUM_COLUMN_STAGE_SHADOW
  int stage_disagree = 0;
#endif
  const auto ring=ColumnInterestDomain::Read(focus_ground,focus_radius);
  for (int64_t z=ring.min_z; focus_radius>=0 && z<=ring.max_z; ++z)
  {
    for (int64_t x=ring.min_x; x<=ring.max_x; ++x)
    {
      [[maybe_unused]] const bool disagrees =
          SyncColumnJobStageFromWorld(world, {int(x), int(z)});
#ifdef CUBATARIUM_COLUMN_STAGE_SHADOW
      if (disagrees && stage_disagree < INT_MAX)
        ++stage_disagree;
#endif
    }
  }
#ifdef CUBATARIUM_COLUMN_STAGE_SHADOW
  UColumnRecordCoordinator::SetShadowStageDisagreeFocusN(stage_disagree);
#endif
}

void UColumnFlowExecutor::CountFocusRingJobStages(
    glm::ivec3 focus_ground, int focus_radius, int &out_pending_light,
    int &out_meshing, int &out_gpu_pending, int &out_render_ready) const
{
  out_pending_light = 0;
  out_meshing = 0;
  out_gpu_pending = 0;
  out_render_ready = 0;
  const auto ring=ColumnInterestDomain::Read(focus_ground,focus_radius);
  for (int64_t z=ring.min_z; focus_radius>=0 && z<=ring.max_z; ++z)
  {
    for (int64_t x=ring.min_x; x<=ring.max_x; ++x)
    {
      const ColumnJobStage stage = GetColumnJobStage(
          glm::ivec2(int(x),int(z)));
      switch (stage)
      {
      case ColumnJobStage::PendingLight:
        if(out_pending_light<INT_MAX)++out_pending_light;
        break;
      case ColumnJobStage::Meshing:
        if(out_meshing<INT_MAX)++out_meshing;
        break;
      case ColumnJobStage::GpuPending:
        if(out_gpu_pending<INT_MAX)++out_gpu_pending;
        break;
      case ColumnJobStage::RenderReady:
        if(out_render_ready<INT_MAX)++out_render_ready;
        break;
      default:
        break;
      }
    }
  }
}

void UColumnFlowExecutor::RequestPromoteRelight(glm::ivec2 near_column,
                                                int priority)
{
  if (capture_pin_valid_ && capture_pin_hold_ &&
      near_column != capture_pin_col_)
  {
    near_column = capture_pin_col_;
  }
  if (promote_hold_valid_ && near_column != promote_hold_col_)
  {
    return;
  }
  if (!promote_pending_)
  {
    promote_pending_ = true;
    promote_column_ = near_column;
    promote_priority_ = priority;
    return;
  }
  if (priority > promote_priority_)
  {
    promote_priority_ = priority;
    promote_column_ = near_column;
  }
}

void UColumnFlowExecutor::SetPromoteRelightHold(glm::ivec2 column, bool hold)
{
  promote_hold_valid_ = hold;
  promote_hold_col_ = column;
}

void UColumnFlowExecutor::FlushPromoteRequest()
{
  if (!promote_pending_ || promote_enqueued_)
  {
    return;
  }
  Enqueue(promote_column_, ColumnWorkKind::PromoteRelight, promote_priority_);
  promote_enqueued_ = true;
}

namespace
{
size_t ColumnFlowKindIndex(ColumnWorkKind kind)
{
  return static_cast<size_t>(kind);
}

const ColumnRecord &RecordForDecide(UWorld &world, glm::ivec2 column)
{
  if (const ColumnRecord *rec = world.GetColumnRecords().Find(column))
  {
    return *rec;
  }
  auto &scratch=detail::CallingWorldThreadState().FallbackRecord;
  scratch = {};
  scratch.resident = world.GetBlockWorld().GetChunkManager().HasChunk(
      glm::ivec3(column.x, 0, column.y));
  return scratch;
}
} // namespace

void UColumnFlowExecutor::EnqueueForWorld(UWorld &world, const ColumnWorkItem &item)
{
  const auto epoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  world.GetColumnRecords().NoteFlowIntent(item, epoch,
      MakeItemBirthProducer(world,ColumnRecordProducerKind::FlowWorldIntent,item));
  // A callback for another/staging world must not retarget the active queue.
  // Its intent is picked up when that world's consumer binds normally.
  if (decide_world_ == &world)
    Enqueue(item);
}

bool UColumnFlowExecutor::TransferToScheduler(UWorld &world, const ColumnWorkItem &incoming)
{
  auto item = incoming;
  const auto epoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
  auto &intent = world.GetColumnRecords().NoteFlowIntent(item, epoch,
      MakeItemBirthProducer(world,ColumnRecordProducerKind::FlowTransfer,incoming));
  item.cy = intent.cy;
  item.priority = intent.priority;
  item.scan_full_focus = intent.scan_full_focus;
  const bool accepted = SchedulerState.Enqueue(item);
  if (accepted) intent = {};
  return accepted;
}

void UColumnFlowExecutor::Enqueue(const ColumnWorkItem &incoming)
{
  ColumnWorkItem item = incoming;
  const bool targeted_first_mesh_waits_for_light =
      item.kind == ColumnWorkKind::FirstMesh && !item.scan_full_focus &&
      decide_world_ != nullptr &&
      decide_world_->IsPendingLightBeforeMesh(item.column) &&
      (!IsConcreteColumnWorkCy(item.cy) ||
       decide_world_->IsPendingLightBeforeMeshSlice(
           glm::ivec3(item.column.x, item.cy, item.column.y)));
  if (targeted_first_mesh_waits_for_light)
  {
    // A targeted slice cannot pass the PendingLight draw/mesh gate. A wider
    // column debt does not block a slice with a current light settlement.
    return;
  }
  if (item.kind == ColumnWorkKind::RelightThenMesh &&
      decide_world_ != nullptr &&
      (decide_world_->IsTerrainColumnRelightQueued(item.column) ||
       decide_world_->IsAsyncRelightColumnInFlight(item.column)))
  {
    // Persistence FIFO / async capture is the executable owner. PendingLight
    // debt alone must not create a duplicate Flow relight ticket.
    return;
  }
  const bool actionable_relight_debt =
      (item.kind == ColumnWorkKind::RelightThenMesh ||
       item.kind == ColumnWorkKind::PromoteRelight) &&
      decide_world_ != nullptr &&
      decide_world_->IsPendingLightBeforeMesh(item.column) &&
      !decide_world_->IsTerrainColumnRelightQueued(item.column) &&
      !decide_world_->IsAsyncRelightColumnInFlight(item.column);
  const bool new_ticket = !SchedulerState.Contains(item.column, item.kind);
  bool legacy_want = true;
  bool record_want = true;
  if (decide_world_ != nullptr)
  {
    const ColumnRecord &rec = RecordForDecide(*decide_world_, item.column);
    switch (item.kind)
    {
    case ColumnWorkKind::FirstMesh:
      record_want = UColumnRecordCoordinator::RecordWantsFirstMeshEnqueue(rec);
      break;
    case ColumnWorkKind::RelightThenMesh:
    case ColumnWorkKind::PromoteRelight:
      record_want = UColumnRecordCoordinator::RecordWantsRelightEnqueue(rec);
      break;
    case ColumnWorkKind::RemeshSeam:
      record_want = UColumnRecordCoordinator::RecordWantsSeamEnqueue(rec);
      break;
    default:
      break;
    }
    // Keep-until-replace (plan M11): active pending on record means legacy
    // must not re-feed the same producer class. Aligns ShadowCompare with
    // FirstMeshOwner semantics and stops Decide mismatch spam (095318).
    if (!record_want && ColumnHasActivePending(rec))
    {
      legacy_want = false;
    }
  }
  if (item.kind == ColumnWorkKind::FirstMesh)
  {
    // Q6: ShadowCompare keeps legacy enqueue; FirstMeshOwner uses record want.
    if (!UColumnRecordCoordinator::DecideFirstMeshEnqueue(
            legacy_want, record_want, item.column, new_ticket))
    {
      return;
    }
  }
  else if (item.kind == ColumnWorkKind::RelightThenMesh ||
           item.kind == ColumnWorkKind::PromoteRelight)
  {
    if (!UColumnRecordCoordinator::DecideRelightEnqueue(
            legacy_want, record_want, item.column, new_ticket) &&
        !actionable_relight_debt)
    {
      return;
    }
  }
  else if (item.kind == ColumnWorkKind::RemeshSeam)
  {
    if (!UColumnRecordCoordinator::DecideSeamEnqueue(legacy_want, record_want,
                                                     item.column, new_ticket))
    {
      return;
    }
  }
  ColumnFlowIntent *intent = nullptr;
  if (decide_world_)
  {
    const auto epoch = decide_world_->GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    intent = &decide_world_->GetColumnRecords().NoteFlowIntent(item, epoch,
        MakeItemBirthProducer(*decide_world_,ColumnRecordProducerKind::FlowEnqueue,incoming));
    item.cy = intent->cy;
    item.priority = intent->priority;
    item.scan_full_focus = intent->scan_full_focus;
  }
  const auto key = MakeCooldownKey(item.column, item.kind);
  const auto it = last_dispatch_frame_.find(key);
  const bool replace_blocked_first_mesh =
      item.kind == ColumnWorkKind::RelightThenMesh && actionable_relight_debt &&
      SchedulerState.Contains(item.column, ColumnWorkKind::FirstMesh);
  if (it != last_dispatch_frame_.end() &&
      frame_counter_ - it->second < kEnqueueCooldownFrames &&
      !replace_blocked_first_mesh)
  {
    return;
  }
  if (replace_blocked_first_mesh &&
      SchedulerState.ReplaceColumnTicket(item, ColumnWorkKind::FirstMesh))
  {
    if (intent) *intent = {};
    return;
  }
  if (decide_world_)
    TransferToScheduler(*decide_world_, item);
  else
    SchedulerState.Enqueue(item);
  // Era17: do NOT arm last_dispatch at Enqueue — HasRepairTicket is Contains
  // only. last_dispatch_frame_ remains enqueue cooldown after Dispatch.
}

void UColumnFlowExecutor::ReplayAdmissionIntents(UWorld &world)
{
  std::vector<glm::ivec2> keys;
  try
  {
    world.GetColumnRecords().CollectKeysAfter(intent_cursor_, ColumnFlowRecordDomain::ReplayKeys, keys);
  }
  catch (const std::bad_alloc &)
  {
    // The cursor advanced only past keys already collected.
  }
  for (const auto column : keys)
  {
    const auto *record = world.GetColumnRecords().FindFlowIntents(column,
        world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch());
    if (!record) continue;
    for (size_t kind = 0; kind < record->flow_intent.size(); ++kind)
    {
      const auto intent = record->flow_intent[kind];
      if (!intent.pending) continue;
      ColumnWorkItem item{};
      item.column = column;
      item.kind = static_cast<ColumnWorkKind>(kind);
      item.cy = intent.cy;
      item.priority = intent.priority;
      item.scan_full_focus = intent.scan_full_focus;
      try
      {
        Enqueue(item);
      }
      catch (const std::bad_alloc &)
      {
        // The durable intent survives until scheduler admission succeeds.
      }
    }
  }
}

void UColumnFlowExecutor::RunPromoteRelightNow(UWorld &world,
                                               glm::ivec3 focus_ground_horiz,
                                               int /*focus_radius*/)
{
  (void)world;
  RequestPromoteRelight(glm::ivec2(focus_ground_horiz.x, focus_ground_horiz.z),
                        40);
}

bool UColumnFlowExecutor::HasRepairTicket(glm::ivec2 column) const
{
  // Era17 I-H1: ticket SoT = live Flow queue membership only (not live-window).
  // Progress (Dirty/Inflight/PendingLight) is tracked separately via
  // UWorld::ColumnHasRepairProgress for NoTicket / Collect skip.
  return SchedulerState.ContainsColumn(column);
}

bool UColumnFlowExecutor::HasTicketForWorld(const UWorld &world,
                                           glm::ivec2 column,
                                           ColumnWorkKind kind) const
{
  return decide_world_ == &world && SchedulerState.Contains(column, kind);
}

bool UColumnFlowExecutor::HasRepairTicketForWorld(const UWorld &world,
                                                 glm::ivec2 column) const
{
  return decide_world_ == &world && HasRepairTicket(column);
}

bool UColumnFlowExecutor::HasTargetedRepairTicket(glm::ivec2 column) const
{
  return SchedulerState.Contains(column, ColumnWorkKind::RelightThenMesh) ||
         SchedulerState.Contains(column, ColumnWorkKind::FirstMesh) ||
         SchedulerState.Contains(column, ColumnWorkKind::RemeshSeam);
}

void UColumnFlowExecutor::DrainRemeshSeamBudget(UWorld &world, int max_columns)
{
  // Q8: soft deadline — RemeshSeam is not FirstMesh critical progress.
  if (UFrameDeadline::ShouldDeferProducer(/*critical_progress=*/false))
  {
    return;
  }
  // One AdvanceColumn(RemeshSeam) == SyncIdle(1); budget N needs a single
  // SyncIdle(N) because Enqueue dedupes (column,kind) and cannot queue N
  // identical seams.
  if (max_columns > 0)
  {
    world.SyncIdleFocusGreedyRemesh(max_columns);
  }
}

void UColumnFlowExecutor::AdvanceColumn(UWorld &world,
                                        const ColumnWorkItem &work,
                                        glm::ivec3 focus_ground_horiz,
                                        int focus_radius, int admit_batch)
{
  const auto dispatch_key = MakeCooldownKey(work.column, work.kind);
  SetDispatchCooldown(dispatch_key);
  ColumnEmergeState requested = ColumnEmergeState::Meshing;
  switch (work.kind)
  {
  case ColumnWorkKind::RelightThenMesh:
  case ColumnWorkKind::PromoteRelight:
    requested = ColumnEmergeState::Lighting;
    SetColumnJobStage(world, work.column, ColumnJobStage::PendingLight);
    break;
  case ColumnWorkKind::FirstMesh:
  case ColumnWorkKind::RemeshSeam:
    requested = ColumnEmergeState::Meshing;
    SetColumnJobStage(world, work.column, ColumnJobStage::Meshing);
    break;
  }
  const glm::ivec3 ground(work.column.x, 0, work.column.y);
  world.SetColumnEmergeState(ground, requested);
  // Closeout E0/E: TicketMap desire + one-inflight mirror on ColumnRecord.
  {
    const int horiz = static_cast<int>(std::min<int64_t>(INT_MAX,
        ChunkRepairHorizontalDistance(work.column,{focus_ground_horiz.x,focus_ground_horiz.z})));
    const ColumnTicketLevel ticket = TicketLevelForRing(horiz);
    const bool missing = work.kind == ColumnWorkKind::FirstMesh;
    const bool pending = work.kind == ColumnWorkKind::RelightThenMesh ||
                         work.kind == ColumnWorkKind::PromoteRelight;
    const bool dark = work.kind == ColumnWorkKind::RemeshSeam;
    const ColumnDesiredStage desired = DesiredStageFromTicket(
        ticket, world.GetColumnEmergeState(ground), missing, pending, dark);
    auto protocol=ColumnRecordProducerProtocol::FlowItem(work,
        world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),
        world.GetColumnRecords().GetFlowIntentGeneration());
    protocol.Add(static_cast<unsigned>(desired));
    auto &rec = world.GetColumnRecords().GetOrCreate(work.column,
        MakeRecordBirthProducer(world,ColumnRecordProducerKind::FlowWork,&work,
            {work.column.x,work.cy,work.column.y},protocol));
    rec.desired = desired;
    // Every flow ticket requests admission, including FirstMesh and seam
    // repair. It is not a worker job. A refused/no-op admission must not
    // manufacture a token which survives the next world-truth sync and
    // suppresses recovery. Dirty/capture/CPU/GPU owners supply actual pending
    // state through SyncColumnJobStageFromWorld after admission.
  }
  const glm::ivec2 *only = work.scan_full_focus ? nullptr : &work.column;
  glm::vec2 forward_xz = world.GetLastMovementDirXz();
  // P1: idle / below prefetch — always camera look for FirstMesh FOV fill.
  const bool idle_like =
      world.GetLastMovementSpeed() <=
      world.GetProceduralSettings().MovementPrefetchThreshold;
  if (idle_like || glm::length(forward_xz) < 0.01f)
  {
    if (const auto camera = world.GetCurrentCameraView())
    {
      const glm::vec3 front = camera->GetFront();
      forward_xz = glm::vec2(front.x, front.z);
    }
  }
  switch (work.kind)
  {
  case ColumnWorkKind::FirstMesh:
  {
    world.AdmitFocusVisibleMissing(admit_batch, forward_xz, only, work.cy);
    int admitted = 0;
    for (const UWorld::AdmitFocusMarkRange &item :
         world.GetAdmitFocusMarkBuffer())
    {
      const glm::ivec3 ground(item.column.x, 0, item.column.y);
      const int marked = world.GetMeshService().MarkMissingSlicesDirtyPriority(
          world.GetBlockWorld(), ground, item.min_y, item.max_y);
      world.GetPhysicsTelemetryMutable().AdmitMarkedN += marked;
      if (marked > 0)
      {
        world.SetColumnEmergeState(ground, ColumnEmergeState::Meshing);
        admitted += marked;
      }
    }
    world.ClearAdmitFocusMarkBuffer();
    if (admitted > 0)
    {
      world.GetPhysicsTelemetryMutable().FmDirtyEnqueueFromColumnFlowN +=
          admitted;
      world.GetPhysicsTelemetryMutable().FmDirtyEnqueueN += admitted;
    }
    break;
  }
  case ColumnWorkKind::RelightThenMesh:
    world.RecoverUnlitFocusMeshes(1, only);
    if (world.IsPendingLightBeforeMesh(work.column) &&
        !world.IsTerrainColumnRelightQueued(work.column) &&
        !world.IsAsyncRelightColumnInFlight(work.column))
    {
      const CooldownKey retry_key =
          MakeCooldownKey(work.column, ColumnWorkKind::RelightThenMesh);
      SetRelightRetryCooldown(retry_key);
      TransferToScheduler(world, work);
    }
    else
    {
      relight_retry_after_frame_.erase(
          MakeCooldownKey(work.column, ColumnWorkKind::RelightThenMesh));
    }
    break;
  case ColumnWorkKind::RemeshSeam:
    if (only)
    {
      // Era16: targeted column remesh — SyncIdle scans whole sticky set and
      // stormed emerge when every VisibleBlack ticket dispatched RemeshSeam.
      // Era17: noop Remesh must not leave enqueue cooldown (re-derive next
      // tick).
      if (world.RemeshColumnSeamTicket(*only) <= 0)
      {
        last_dispatch_frame_.erase(MakeCooldownKey(work.column, work.kind));
      }
    }
    else
    {
      world.SyncIdleFocusGreedyRemesh(1);
    }
    break;
  case ColumnWorkKind::PromoteRelight:
    // NearTerrain: far FIFO → priority. PendingLight pass only when focus has
    // light debt (ghost / Keys repair) — skip second O(n) scan otherwise.
    world.PromoteNearTerrainColumnRelights(focus_ground_horiz, focus_radius);
    if (world.HasPendingLightBeforeMeshNear(focus_ground_horiz, focus_radius))
    {
      world.PromotePendingLightRelightsNear(focus_ground_horiz, focus_radius);
    }
    if (world.IsPendingLightBeforeMesh(work.column) &&
        !world.IsTerrainColumnRelightQueued(work.column) &&
        !world.IsAsyncRelightColumnInFlight(work.column))
    {
      ColumnWorkItem retry = work;
      retry.kind = ColumnWorkKind::RelightThenMesh;
      retry.scan_full_focus = false;
      retry.cy = kColumnWorkWholeRemeshBandCy;
      const CooldownKey retry_key =
          MakeCooldownKey(retry.column, ColumnWorkKind::RelightThenMesh);
      SetRelightRetryCooldown(retry_key);
      TransferToScheduler(world, retry);
    }
    break;
  }
}

int UColumnFlowExecutor::DrainBudget(UWorld &world, int n,
                                     glm::ivec3 focus_ground_horiz,
                                     int focus_radius, int admit_batch)
{
  BindDecideWorld(&world);
  FlushPromoteRequest();
  AdvanceCooldownFrame();
  ReplayAdmissionIntents(world);
  int drained = 0;
  int deferred_n = 0;
  int cooldown_deferred_n = 0;
  // A deadline-deferred high-priority item must not hide an eligible
  // FirstMesh/repair ticket behind it. Probe a small bounded slice of the
  // queue while counting only successfully dispatched work against n.
  const int probe_budget = ColumnFlowRecordDomain::ProbeBudget(n);
  int probed = 0;
  auto &telemetry = world.GetPhysicsTelemetryMutable();
  telemetry.ColumnFlowQueueLiveN =
      std::max(telemetry.ColumnFlowQueueLiveN,
               static_cast<int>(SchedulerState.LiveCount()));
  telemetry.ColumnFlowQueueStaleHeapN =
      std::max(telemetry.ColumnFlowQueueStaleHeapN,
               static_cast<int>(SchedulerState.StaleCount()));
  const int critical_units_at_entry = UFrameDeadline::Get().CriticalUnitsUsed();
  telemetry.ColumnFlowDrainRequestN =
      std::max(telemetry.ColumnFlowDrainRequestN, n);
  telemetry.ColumnFlowCriticalUnitsAtEntryN = std::max(
      telemetry.ColumnFlowCriticalUnitsAtEntryN, critical_units_at_entry);
  telemetry.ColumnFlowLiveFirstMeshN = std::max(
      telemetry.ColumnFlowLiveFirstMeshN,
      static_cast<int>(SchedulerState.LiveCount(ColumnWorkKind::FirstMesh)));
  telemetry.ColumnFlowLiveRelightN =
      std::max(telemetry.ColumnFlowLiveRelightN,
               static_cast<int>(
                   SchedulerState.LiveCount(ColumnWorkKind::RelightThenMesh)));
  telemetry.ColumnFlowLiveSeamN = std::max(
      telemetry.ColumnFlowLiveSeamN,
      static_cast<int>(SchedulerState.LiveCount(ColumnWorkKind::RemeshSeam)));
  telemetry.ColumnFlowLivePromoteN =
      std::max(telemetry.ColumnFlowLivePromoteN,
               static_cast<int>(
                   SchedulerState.LiveCount(ColumnWorkKind::PromoteRelight)));
  int critical_units_reserved_by_flow = 0;
  int probed_by_kind[4]{};
  int deferred_by_kind[4]{};
  int dispatched_by_kind[4]{};
  double dispatch_ms_max_by_kind[4]{};
  std::vector<ColumnWorkItem> deferred;
  deferred.reserve(static_cast<size_t>(probe_budget));
  ColumnWorkItem work{};
  while (drained < n && probed < probe_budget && SchedulerState.PeekOne(work))
  {
    // The scheduler still owns this exact ticket while cold record admission
    // can fail. After dequeue the durable kind protects deferred work and any
    // exception before an executable successor accepts it.
    auto &records = world.GetColumnRecords();
    const auto intent_epoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    const auto intent_generation = records.GetFlowIntentGeneration();
    const auto record_epoch = records.Birth.epoch;
    auto &prepared_intent = records.NoteFlowIntent(work, intent_epoch,
        MakeItemBirthProducer(world, ColumnRecordProducerKind::FlowTransfer, work));
    if (!SchedulerState.DrainOne(work)) break;
    ++probed;
    const size_t kind_index = ColumnFlowKindIndex(work.kind);
    if (kind_index < 4)
    {
      ++probed_by_kind[kind_index];
    }
    const CooldownKey retry_key =
        MakeCooldownKey(work.column, ColumnWorkKind::RelightThenMesh);
    if (work.kind == ColumnWorkKind::RelightThenMesh)
    {
      const auto retry_it = relight_retry_after_frame_.find(retry_key);
      if (retry_it != relight_retry_after_frame_.end())
      {
        const uint32_t remaining = retry_it->second - frame_counter_;
        if (remaining && remaining <= kEnqueueCooldownFrames)
        {
          deferred.push_back(work);
          if (kind_index < 4)
          {
            ++deferred_by_kind[kind_index];
          }
          ++cooldown_deferred_n;
          continue;
        }
        relight_retry_after_frame_.erase(retry_it);
      }
    }
    // Q8: soft deadline — defer Relight/Seam/Promote when frame budget is
    // exhausted; re-queue and stop. FirstMesh keeps a progress floor.
    // G1/N04: a stalled visible-black ticket already means repair ticket ∧
    // ¬progress. A stale lit field is also presentable repair debt even when
    // it has not aged into the stalled census yet; let one bounded
    // RelightThenMesh unit reach the persistence relight owner under deadline.
    const auto &pt = world.GetPhysicsTelemetry();
    const bool stale_light_repair =
        work.kind == ColumnWorkKind::RelightThenMesh &&
        pt.DrawOracleStaleVertexLightN > 0;
    // A stalled black or stale-light repair ticket must not lose its deadline
    // floor just because a different slice is also missing its first mesh.
    const bool relight_critical =
        work.kind == ColumnWorkKind::RelightThenMesh &&
        (pt.VisibleBlackStalledN > 0 || pt.DrawOracleStaleVertexLightN > 0);
    const bool critical =
        work.kind == ColumnWorkKind::FirstMesh || relight_critical;
    // M118 showed stale-light repairs queued with no local mesh job while the
    // shared deadline admitted only one critical unit. M418 exposed the same
    // cap on FirstMesh: the drain requested >=2, but one unit was dispatched
    // while up to 16 candidates were deferred. Let this drain use a second
    // bounded unit for visible FirstMesh or stale-light repair only when no
    // earlier producer spent the reserve. FrameDeadline still rejects a
    // second unit when the previous critical unit exceeded its measured cap.
    const bool flow_owns_critical_reserve =
        critical_units_at_entry == 0 && critical_units_reserved_by_flow < 2;
    const bool may_use_second_flow_unit =
        flow_owns_critical_reserve &&
        (work.kind == ColumnWorkKind::FirstMesh || stale_light_repair);
    const int critical_unit_limit = may_use_second_flow_unit ? 2 : 1;
    const bool deadline_exhausted_before = UFrameDeadline::Get().Exhausted();
    const int critical_units_before = UFrameDeadline::Get().CriticalUnitsUsed();
    if (UFrameDeadline::ShouldDeferProducer(critical, critical_unit_limit))
    {
      deferred.push_back(work);
      if (kind_index < 4)
      {
        ++deferred_by_kind[kind_index];
      }
      ++deferred_n;
      continue;
    }
    const bool reserved_post_deadline_unit =
        deadline_exhausted_before && critical &&
        UFrameDeadline::Get().CriticalUnitsUsed() > critical_units_before;
    ColumnWorkItem recovery = work;
    recovery.cy = prepared_intent.cy;
    recovery.priority = prepared_intent.priority;
    recovery.scan_full_focus = prepared_intent.scan_full_focus;
    const bool dispatched_scope_covers_intent =
        (work.cy == recovery.cy || work.cy == kColumnWorkWholeColumnCy) &&
        work.priority >= recovery.priority &&
        (work.scan_full_focus || !recovery.scan_full_focus);
    // New same-kind submissions made during admission must remain distinct
    // from this stack-owned input. Restore by merging, never by overwriting.
    prepared_intent = {};
    const auto restore_intent = [&]() noexcept
    {
      if (decide_world_ != &world || records.Birth.epoch != record_epoch ||
          records.GetFlowIntentGeneration() != intent_generation ||
          world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch() != intent_epoch)
        return;
      const auto current = records.Records.find(PackColumnKey(work.column));
      if (current != records.Records.end() &&
          current->second.flow_intent_epoch == intent_epoch &&
          current->second.flow_intent_generation == intent_generation)
        current->second.flow_intent[kind_index].Merge(recovery);
    };
    const auto dispatch_key = MakeCooldownKey(work.column, work.kind);
    const auto previous_dispatch = last_dispatch_frame_.find(dispatch_key);
    const std::optional<uint32_t> previous_dispatch_frame =
        previous_dispatch == last_dispatch_frame_.end()
            ? std::nullopt : std::optional<uint32_t>{previous_dispatch->second};
    const size_t previous_expiry_size = dispatch_expiry_.size();
    const auto dispatch_started = std::chrono::steady_clock::now();
    try
    {
      AdvanceColumn(world, work, focus_ground_horiz, focus_radius, admit_batch);
    }
    catch (...)
    {
      restore_intent();
      if (decide_world_ == &world && records.Birth.epoch == record_epoch &&
          records.GetFlowIntentGeneration() == intent_generation)
      {
        const auto current = last_dispatch_frame_.find(dispatch_key);
        if (!previous_dispatch_frame)
          last_dispatch_frame_.erase(dispatch_key);
        else if (current != last_dispatch_frame_.end())
          current->second = *previous_dispatch_frame;
        if (dispatch_expiry_.size() == previous_expiry_size + 1 &&
            dispatch_expiry_.back().first == dispatch_key &&
            dispatch_expiry_.back().second == frame_counter_)
          dispatch_expiry_.pop_back();
      }
      throw;
    }
    if (!dispatched_scope_covers_intent) restore_intent();
    const double dispatch_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - dispatch_started)
            .count();
    if (kind_index < 4)
    {
      ++dispatched_by_kind[kind_index];
      dispatch_ms_max_by_kind[kind_index] =
          std::max(dispatch_ms_max_by_kind[kind_index], dispatch_ms);
    }
    if (reserved_post_deadline_unit)
    {
      ++critical_units_reserved_by_flow;
      UFrameDeadline::NoteCriticalUnitFinished();
      telemetry.ColumnFlowPostDeadlineUnitMsMax =
          std::max(telemetry.ColumnFlowPostDeadlineUnitMsMax,
                   UFrameDeadline::Get().LastCriticalUnitMs());
    }
    ++drained;
  }
  for (const ColumnWorkItem &item : deferred)
  {
    TransferToScheduler(world, item);
  }
  telemetry.ColumnFlowProbedN = std::max(telemetry.ColumnFlowProbedN, probed);
  telemetry.ColumnFlowCooldownDeferredN =
      std::max(telemetry.ColumnFlowCooldownDeferredN, cooldown_deferred_n);
  telemetry.ColumnFlowProbeBudgetHitN =
      std::max(telemetry.ColumnFlowProbeBudgetHitN,
               drained < n && probed >= probe_budget ? 1 : 0);
  telemetry.ColumnFlowCriticalUnitsAtExitN =
      std::max(telemetry.ColumnFlowCriticalUnitsAtExitN,
               UFrameDeadline::Get().CriticalUnitsUsed());
  telemetry.ColumnFlowProbedFirstMeshN =
      std::max(telemetry.ColumnFlowProbedFirstMeshN, probed_by_kind[1]);
  telemetry.ColumnFlowProbedRelightN =
      std::max(telemetry.ColumnFlowProbedRelightN, probed_by_kind[0]);
  telemetry.ColumnFlowProbedSeamN =
      std::max(telemetry.ColumnFlowProbedSeamN, probed_by_kind[2]);
  telemetry.ColumnFlowProbedPromoteN =
      std::max(telemetry.ColumnFlowProbedPromoteN, probed_by_kind[3]);
  telemetry.ColumnFlowDeferredFirstMeshN =
      std::max(telemetry.ColumnFlowDeferredFirstMeshN, deferred_by_kind[1]);
  telemetry.ColumnFlowDeferredRelightN =
      std::max(telemetry.ColumnFlowDeferredRelightN, deferred_by_kind[0]);
  telemetry.ColumnFlowDeferredSeamN =
      std::max(telemetry.ColumnFlowDeferredSeamN, deferred_by_kind[2]);
  telemetry.ColumnFlowDeferredPromoteN =
      std::max(telemetry.ColumnFlowDeferredPromoteN, deferred_by_kind[3]);
  telemetry.ColumnFlowDispatchedFirstMeshN =
      std::max(telemetry.ColumnFlowDispatchedFirstMeshN, dispatched_by_kind[1]);
  telemetry.ColumnFlowDispatchedRelightN =
      std::max(telemetry.ColumnFlowDispatchedRelightN, dispatched_by_kind[0]);
  telemetry.ColumnFlowDispatchedSeamN =
      std::max(telemetry.ColumnFlowDispatchedSeamN, dispatched_by_kind[2]);
  telemetry.ColumnFlowDispatchedPromoteN =
      std::max(telemetry.ColumnFlowDispatchedPromoteN, dispatched_by_kind[3]);
  telemetry.ColumnFlowDispatchFirstMeshMsMax = std::max(
      telemetry.ColumnFlowDispatchFirstMeshMsMax, dispatch_ms_max_by_kind[1]);
  telemetry.ColumnFlowDispatchRelightMsMax = std::max(
      telemetry.ColumnFlowDispatchRelightMsMax, dispatch_ms_max_by_kind[0]);
  telemetry.ColumnFlowDispatchSeamMsMax = std::max(
      telemetry.ColumnFlowDispatchSeamMsMax, dispatch_ms_max_by_kind[2]);
  telemetry.ColumnFlowDispatchPromoteMsMax = std::max(
      telemetry.ColumnFlowDispatchPromoteMsMax, dispatch_ms_max_by_kind[3]);
  telemetry.ColumnFlowDeferredN += deferred_n;
  telemetry.ColumnBumpDenied += static_cast<int>(SchedulerState.DeniedCount());
  SchedulerState.ClearDeniedCount();
  telemetry.ColumnFlowUpgradeN +=
      static_cast<int>(SchedulerState.UpgradeCount());
  SchedulerState.ClearUpgradeCount();
  return drained;
}

void UColumnFlowExecutor::TickDerivedFocusAndPending(
    UWorld &world, glm::ivec3 focus_ground_horiz, glm::ivec2 focus,
    int focus_radius, bool moving, bool missing_visible_mesh, bool visual_holes,
    bool idle_remesh_debt, bool idle_focus_dirty_debt, int recover_n,
    int admit_n, const std::vector<glm::ivec2> &pending_cols)
{
  // should_first_mesh FIRST: priority must beat RelightThenMesh (recover+50)
  // or DrainBudget spends the frame on Capture while the rim hole stays empty
  // (manual 131234 p09–12).
  const bool hole_first_mesh = admit_n > 0 &&
                               (missing_visible_mesh || visual_holes) &&
                               ((!moving && !idle_remesh_debt) || moving);
  if (hole_first_mesh)
  {
    ColumnWorkItem item{};
    item.column = focus;
    item.kind = ColumnWorkKind::FirstMesh;
    item.priority = ColumnFlowFirstMeshPriority(
        ColumnFlowRecordDomain::Priority(100LL + admit_n), /*horiz=*/0,
        focus_radius);
    item.scan_full_focus = true;
    item.cy = kColumnWorkWholeRemeshBandCy;
    Enqueue(item);
    // Phase 3: ticket → ColumnRecord.desired dual-write.
    const ColumnTicketLevel ticket = TicketLevelForRing(0);
    const ColumnDesiredStage desired = DesiredStageFromTicket(
        ticket, world.GetColumnEmergeState(glm::ivec3(focus.x, 0, focus.y)),
        true, false, false);
    auto protocol = ColumnRecordProducerProtocol::FlowItem(
        item, world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),
        world.GetColumnRecords().GetFlowIntentGeneration());
    protocol.Add(static_cast<unsigned>(desired));
    protocol.Position(focus_ground_horiz);
    protocol.Add(static_cast<uint32_t>(focus_radius));
    protocol.Add(moving);
    protocol.Add(missing_visible_mesh);
    protocol.Add(visual_holes);
    protocol.Add(idle_remesh_debt);
    protocol.Add(static_cast<uint32_t>(admit_n));
    world.GetColumnRecords().SetDesired(
        focus, desired,
        MakeRecordBirthProducer(world, ColumnRecordProducerKind::FlowFocus,
                                &item, {focus.x, item.cy, focus.y}, protocol));
  }

  // A pending-light column may already have a FirstMesh ticket from an older
  // focus position. That ticket cannot pass the light gate and can keep the
  // single-owner scheduler slot from reaching RelightThenMesh. Repair this
  // bounded set even when the normal recovery producer is paused by idle/debt
  // gates; columns with a real FIFO/async light owner need no replacement.
  // pending_cols is distance-sorted and capped to avoid scanning the full Flow
  // scheduler every frame; replace only one near-FOV ticket per tick.
  const int orphan_reticket_radius = std::min(4, focus_radius);
  int orphaned_mesh_ticket_n = 0;
  for (const glm::ivec2 &col : pending_cols)
  {
    if (orphaned_mesh_ticket_n >= 1)
    {
      break;
    }
    const auto horiz = ChunkRepairHorizontalDistance(col, focus);
    if (horiz > orphan_reticket_radius ||
        !SchedulerState.Contains(col, ColumnWorkKind::FirstMesh) ||
        !world.IsPendingLightBeforeMesh(col) ||
        world.IsTerrainColumnRelightQueued(col) ||
        world.IsAsyncRelightColumnInFlight(col))
    {
      continue;
    }
    Enqueue(col, ColumnWorkKind::RelightThenMesh,
            ColumnFlowRelightPriorityUnderMiss(56 - orphaned_mesh_ticket_n,
                                               horiz, focus_radius,
                                               missing_visible_mesh));
    ++orphaned_mesh_ticket_n;
  }

  // should_relight_then_mesh / should_promote_relight: real pending columns.
  // While missing FirstMesh, keep Relight priority below FirstMesh (≤99).
  if (!idle_remesh_debt && !idle_focus_dirty_debt && recover_n > 0)
  {
    const int64_t relight_hi = missing_visible_mesh ? 55 : (recover_n + 50LL);
    const int promote_hi =
        missing_visible_mesh
            ? 45
            : ColumnFlowRecordDomain::Priority(recover_n + 20LL);
    int enq = 0;
    for (const glm::ivec2 &col : pending_cols)
    {
      if (enq >= recover_n)
      {
        break;
      }
      const auto horiz = ChunkRepairHorizontalDistance(col, focus);
      Enqueue(col, ColumnWorkKind::RelightThenMesh,
              ColumnFlowRelightPriorityUnderMiss(
                  ColumnFlowRecordDomain::Priority(relight_hi - enq), horiz,
                  focus_radius, missing_visible_mesh));
      ++enq;
    }
    // One Promote/frame via coalesce — AdvanceColumn promotes focus radius.
    RequestPromoteRelight(focus, promote_hi);
    if (enq == 0)
    {
      Enqueue(focus, ColumnWorkKind::RelightThenMesh,
              missing_visible_mesh ? 40 : recover_n);
    }
  }
}

void UColumnFlowExecutor::TickDerivedVbConsumeAndLatch(
    UWorld &world, glm::ivec3 focus_ground_horiz, glm::ivec2 focus, bool moving,
    bool missing_visible_mesh, bool vb_consume, bool latch_debt_bias)
{
  const int visible_black_n = world.GetPhysicsTelemetry().VisibleBlackFocusN;
  const int visible_black_no_ticket_n =
      world.GetPhysicsTelemetry().VisibleBlackNoTicketN;
  // Phase 5.7R4: unified fifo owner — vb_consume may focus Relight; ring=0
  // under fifo>=16; latch+moving still underfeet-gated.
  const int miss_horiz = world.GetPhysicsTelemetry().MissHoriz;
  const int relight_fifo_n = world.GetPhysicsTelemetry().RelightFifoN;
  const bool fifo_pressure = RelightFifoBackpressured(relight_fifo_n);
  const bool allow_latch_relight_moving = ShouldAllowLatchRelightMoving(
      latch_debt_bias, moving, missing_visible_mesh, miss_horiz,
      relight_fifo_n);
  if (vb_consume || latch_debt_bias)
  {
    // Phase 5.7R5: under fifo pressure only UF/miss nh≤1 focus Relight (central
    // EnqueueTerrainColumnRelight also admits only nh≤1).
    const bool enqueue_focus_relight =
        (!fifo_pressure || (missing_visible_mesh && miss_horiz <= 1)) &&
        (vb_consume || !moving || allow_latch_relight_moving);
    if (enqueue_focus_relight &&
        !SchedulerState.Contains(focus, ColumnWorkKind::RelightThenMesh))
    {
      Enqueue(focus, ColumnWorkKind::RelightThenMesh,
              latch_debt_bias ? 96 : (moving ? 92 : 95));
      world.GetPhysicsTelemetryMutable().TicketedVbConsumeN++;
    }
    // Ring: fifo pressure OR latch+moving without allow → TopK=0.
    const bool skip_ring = fifo_pressure || (latch_debt_bias && moving &&
                                             !allow_latch_relight_moving);
    if (!skip_ring && (visible_black_no_ticket_n >= 10 || latch_debt_bias))
    {
      const glm::ivec3 fg = focus_ground_horiz;
      int ring_enq = 0;
      // Phase 5.7R3/R4: latch+moving allow → TopK=1 Rscan=1; latch stand
      // TopK=3. vb_consume without latch: keep prior caps but never under
      // fifo_pressure.
      const int kRingTopK =
          latch_debt_bias
              ? (moving ? (allow_latch_relight_moving ? 1 : 0) : 3)
              : (missing_visible_mesh && moving
                     ? 1
                     : ((!moving && visible_black_n >= 25) ? 6 : 3));
      const int kRingScan = (latch_debt_bias && moving) ? 1 : 4;
      const auto ring = ColumnInterestDomain::Read(fg, kRingScan);
      for (int64_t z = ring.min_z; z <= ring.max_z && ring_enq < kRingTopK; ++z)
      {
        for (int64_t x = ring.min_x; x <= ring.max_x && ring_enq < kRingTopK;
             ++x)
        {
          const glm::ivec2 col{int(x), int(z)};
          if (col == focus)
          {
            continue;
          }
          if (SchedulerState.Contains(col, ColumnWorkKind::RelightThenMesh))
          {
            continue;
          }
          // Prefer unfinished columns over arbitrary free slots.
          if (world.IsColumnVisualReady(col))
          {
            continue;
          }
          Enqueue(col, ColumnWorkKind::RelightThenMesh, 88 - ring_enq);
          world.GetPhysicsTelemetryMutable().TicketedVbConsumeN++;
          ++ring_enq;
        }
      }
    }
  }
  // Phase 5.7R6: fifo drained + focus miss/PL — focus RelightThenMesh even
  // without vb_consume/latch (Cut A drained fifo; nobody re-enqueued focus).
  const bool pending_light_near =
      world.HasPendingLightBeforeMeshNear(focus_ground_horiz, /*R=*/4);
  const bool carve_lit = ShouldCarveFocusLitCompletion(
      relight_fifo_n, missing_visible_mesh, miss_horiz, pending_light_near);
  if (carve_lit &&
      !SchedulerState.Contains(focus, ColumnWorkKind::RelightThenMesh) &&
      !SchedulerState.Contains(focus, ColumnWorkKind::FirstMesh))
  {
    Enqueue(focus, ColumnWorkKind::RelightThenMesh, 96);
  }
}

void UColumnFlowExecutor::TickDerivedVbHealWave(
    UWorld &world, AdmissionSink &intent_sink, glm::ivec3 focus_ground_horiz,
    glm::ivec2 focus, int focus_radius, bool moving, bool missing_visible_mesh,
    bool async_ok, bool cooldown_ok, bool vb_consume, bool nearest_vb_no_ticket,
    bool void_pressure, int visible_black_n, int visible_black_no_ticket_n,
    int relight_fifo_n, int repair_cap,
    const std::vector<glm::ivec2> &pending_cols,
    std::vector<glm::ivec2> &stale_dark_cols,
    std::vector<glm::ivec2> &void_dark_cols)
{
  const bool enter_fov_lit = world.IsEnterFovLitPassActive();
  // Era26 I-O1: under void_pressure use full focus radius (not VB clamp≤2).
  int vb_radius =
      VoidRelightCollectRadius(focus_radius, missing_visible_mesh,
                               void_pressure, visible_black_no_ticket_n > 0);
  // FZ2.1-B2c: narrow enter collect ring to reduce no_ticket peak.
  if (enter_fov_lit)
  {
    vb_radius = std::min(vb_radius, 3);
  }
  const int stale_cap = nearest_vb_no_ticket
                            ? VisibleBlackNoTicketRepairCap(
                                  visible_black_no_ticket_n,
                                  repair_cap + (missing_visible_mesh ? 4 : 0),
                                  moving, enter_fov_lit)
                            : repair_cap;
  const int void_base = VoidRelightCollectCap(repair_cap, void_pressure);
  const int void_cap =
      nearest_vb_no_ticket
          ? VisibleBlackNoTicketVoidCap(
                visible_black_no_ticket_n,
                OceanVoidRelightDrainCapMoving(void_pressure, void_base),
                moving)
          : OceanVoidRelightDrainCapMoving(void_pressure, void_base);
  world.CollectFullyDarkFocusColumns(focus_ground_horiz, vb_radius,
                                     void_dark_cols, void_cap);
  // Phase 5.7R2: skip CollectStaleDark on VB plateau (O(R²) diet).
  const bool skip_stale_collect = ShouldSkipStaleCollectOnVbPlateau(
      visible_black_n, PrevVbPub_, visible_black_no_ticket_n, PrevNoTicket_,
      vb_consume, cooldown_ok, relight_fifo_n);
  PrevVbPub_ = visible_black_n;
  PrevNoTicket_ = visible_black_no_ticket_n;
  if (!skip_stale_collect)
  {
    world.CollectStaleDarkFocusColumns(focus_ground_horiz, vb_radius,
                                       stale_dark_cols, stale_cap);
  }
  // Drop columns already in PendingLight from stale Remesh set — void columns
  // must RelightThenMesh (Era30 I-O3), not skip as stale-only.
  if (!pending_cols.empty() && !stale_dark_cols.empty())
  {
    std::unordered_set<uint64_t> pending_keys;
    pending_keys.reserve(pending_cols.size() * 2);
    for (const glm::ivec2 &c : pending_cols)
    {
      pending_keys.insert(
          (static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32) |
          static_cast<uint32_t>(c.y));
    }
    std::unordered_set<uint64_t> void_keys;
    void_keys.reserve(void_dark_cols.size() * 2);
    for (const glm::ivec2 &c : void_dark_cols)
    {
      void_keys.insert(
          (static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32) |
          static_cast<uint32_t>(c.y));
    }
    stale_dark_cols.erase(
        std::remove_if(
            stale_dark_cols.begin(), stale_dark_cols.end(),
            [&](const glm::ivec2 &c)
            {
              const uint64_t k =
                  (static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32) |
                  static_cast<uint32_t>(c.y);
              if (!pending_keys.count(k))
              {
                return false;
              }
              const bool void_col = void_keys.count(k) > 0;
              if (ShouldSkipStaleRemeshForPendingVoid(true, void_col))
              {
                ++world.GetPhysicsTelemetryMutable()
                      .StageSkipRemeshPendingLight;
                return true;
              }
              return false;
            }),
        stale_dark_cols.end());
  }
  // Void wins over stale for the same column (Relight only).
  if (!void_dark_cols.empty() && !stale_dark_cols.empty())
  {
    std::unordered_set<uint64_t> void_keys;
    void_keys.reserve(void_dark_cols.size() * 2);
    for (const glm::ivec2 &c : void_dark_cols)
    {
      void_keys.insert(
          (static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32) |
          static_cast<uint32_t>(c.y));
    }
    stale_dark_cols.erase(
        std::remove_if(
            stale_dark_cols.begin(), stale_dark_cols.end(),
            [&](const glm::ivec2 &c)
            {
              const uint64_t k =
                  (static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32) |
                  static_cast<uint32_t>(c.y);
              return void_keys.count(k) > 0;
            }),
        stale_dark_cols.end());
  }
  if (!stale_dark_cols.empty())
  {
    EnqueueVisibleBlackRepairTickets(intent_sink, focus, stale_dark_cols);
  }
  const bool second_pass_idle = nearest_vb_no_ticket && async_ok && !moving &&
                                visible_black_no_ticket_n > 20;
  const bool second_pass_moving =
      nearest_vb_no_ticket && async_ok && moving &&
      visible_black_no_ticket_n > 20 &&
      static_cast<int>(stale_dark_cols.size()) < stale_cap;
  const bool second_pass_enter_peak =
      enter_fov_lit && async_ok && visible_black_no_ticket_n > 40 &&
      static_cast<int>(stale_dark_cols.size()) < stale_cap;
  if ((second_pass_idle || second_pass_moving) && stale_dark_cols.empty())
  {
    const int remain = stale_cap;
    const int second_radius = std::max(1, vb_radius - 1);
    std::vector<glm::ivec2> extra;
    world.CollectStaleDarkFocusColumns(focus_ground_horiz, second_radius, extra,
                                       remain);
    if (!extra.empty())
    {
      EnqueueVisibleBlackRepairTickets(intent_sink, focus, extra);
    }
  }
  else if (second_pass_enter_peak)
  {
    const int remain =
        std::min(enter_fov_lit ? 4 : 1,
                 stale_cap - static_cast<int>(stale_dark_cols.size()));
    if (remain > 0)
    {
      std::vector<glm::ivec2> extra;
      world.CollectStaleDarkFocusColumns(focus_ground_horiz, vb_radius, extra,
                                         remain);
      if (!extra.empty())
      {
        EnqueueVisibleBlackRepairTickets(intent_sink, focus, extra);
      }
    }
  }
  if (!void_dark_cols.empty())
  {
    EnqueueVoidDarkRelightTickets(intent_sink, focus, void_dark_cols);
    for (const glm::ivec2 &col : void_dark_cols)
    {
      if (world.IsPendingLightBeforeMesh(col))
      {
        continue;
      }
      world.EnqueueVoidDarkColumnRelightNote(col);
    }
  }
}

void UColumnFlowExecutor::TickDerivedClassicRepairWave(
    UWorld &world, AdmissionSink &intent_sink, glm::ivec3 focus_ground_horiz,
    glm::ivec2 focus, int focus_radius, bool missing_visible_mesh,
    bool cooldown_ok, bool allow_stale_wave_base, bool allow_stale_wave,
    bool allow_void_wave, bool nearest_vb_heal, bool nearest_vb_no_ticket,
    bool void_pressure, int recover_n,
    std::chrono::steady_clock::time_point now,
    const std::vector<glm::ivec2> &sticky_cols,
    std::vector<glm::ivec2> &stale_dark_cols,
    std::vector<glm::ivec2> &void_dark_cols)
{
  if (!nearest_vb_heal && !nearest_vb_no_ticket && !void_pressure &&
      allow_stale_wave)
  {
    stale_dark_cols.clear();
    const int stale_radius =
        missing_visible_mesh ? std::min(2, focus_radius) : focus_radius;
    const int stale_cap =
        missing_visible_mesh ? 1 : std::min(4, std::max(2, recover_n / 2));
    world.CollectStaleDarkFocusColumns(focus_ground_horiz, stale_radius,
                                       stale_dark_cols, stale_cap);
  }
  if (!nearest_vb_heal && !nearest_vb_no_ticket && !void_pressure &&
      allow_void_wave)
  {
    void_dark_cols.clear();
    const int void_cap = std::min(4, std::max(2, recover_n / 2));
    world.CollectFullyDarkFocusColumns(focus_ground_horiz, /*radius=*/2,
                                       void_dark_cols, void_cap);
  }
  if (!nearest_vb_heal)
  {
    for (const glm::ivec2 &col : sticky_cols)
    {
      if (world.IsPendingLightBeforeMesh(col))
      {
        ++world.GetPhysicsTelemetryMutable().StageSkipRemeshPendingLight;
        continue;
      }
      if (HasRepairTicket(col) || world.ColumnHasRepairProgress(col))
      {
        continue;
      }
      {
        const ColumnRecord *rec = world.GetColumnRecords().Find(col);
        const bool has_pl_or_fifo = world.IsPendingLightBeforeMesh(col) ||
                                    (rec && rec->publish_progress_frames > 0);
        if (rec && ColumnVisualForbidsTicketWithoutFifo(
                       rec->visual, /*has_repair_ticket=*/true, has_pl_or_fifo))
        {
          world.NoteColumnRepairNeeded(col);
          continue;
        }
      }
      if (world.IsColumnDiskLightComplete(col) &&
          !world.IsColumnLitReady(glm::ivec3(col.x, 0, col.y)))
      {
        continue;
      }
      Enqueue(col, ColumnWorkKind::FirstMesh, 40);
    }
    if (!stale_dark_cols.empty())
    {
      EnqueueStickyStaleRepairTickets(intent_sink, focus, /*sticky*/ {},
                                      stale_dark_cols);
    }
    if (!void_dark_cols.empty())
    {
      EnqueueVoidDarkRelightTickets(intent_sink, focus, void_dark_cols);
      for (const glm::ivec2 &col : void_dark_cols)
      {
        if (world.IsPendingLightBeforeMesh(col))
        {
          continue;
        }
        world.EnqueueVoidDarkColumnRelightNote(col);
      }
    }
  }
  if (cooldown_ok && allow_stale_wave_base && !stale_dark_cols.empty() &&
      !nearest_vb_heal)
  {
    for (const glm::ivec2 &col : stale_dark_cols)
    {
      if (world.ShouldDeferRepairReticketUntilGpuApplied(col))
      {
        ++world.GetPhysicsTelemetryMutable().RepairReticketDeferredN;
        continue;
      }
      world.NoteColumnRepairNeeded(col);
    }
    LastStaleRepairWave = now;
    world.GetPhysicsTelemetryMutable().StaleRepairWaveN +=
        static_cast<int>(stale_dark_cols.size());
  }
  else if (cooldown_ok && allow_void_wave && !void_dark_cols.empty() &&
           !nearest_vb_heal)
  {
    LastStaleRepairWave = now;
  }
}

void UColumnFlowExecutor::TickDerived(
    UWorld &world, glm::ivec3 focus_ground_horiz, int focus_radius, bool moving,
    bool missing_visible_mesh, bool visual_holes, bool idle_remesh_debt,
    bool idle_focus_dirty_debt, int /*pending_focus_n*/, int recover_n,
    int admit_n, double /*last_frame_ms*/, int pending_async,
    bool prep_over_budget)
{
  BindDecideWorld(&world);
  AdmissionSink intent_sink{*this, world};
  AdvanceCooldownFrame();
  const glm::ivec2 focus(focus_ground_horiz.x, focus_ground_horiz.z);
  std::vector<glm::ivec2> pending_cols;
  std::vector<glm::ivec2> sticky_cols;
  world.CollectPendingLightFocusColumns(
      focus_ground_horiz, focus_radius, pending_cols,
      ColumnFlowRecordDomain::PendingLimit(recover_n));
  world.CollectStickyRemeshFocusColumns(
      focus_ground_horiz, focus_radius, sticky_cols,
      ColumnFlowRecordDomain::StickyLimit(recover_n));

  TickDerivedFocusAndPending(world, focus_ground_horiz, focus, focus_radius,
                             moving, missing_visible_mesh, visual_holes,
                             idle_remesh_debt, idle_focus_dirty_debt, recover_n,
                             admit_n, pending_cols);

  std::vector<glm::ivec2> stale_dark_cols;
  std::vector<glm::ivec2> void_dark_cols;
  const int stale_n = world.GetPhysicsTelemetry().DarkFaceStaleNearN;
  const int dark_n = world.GetPhysicsTelemetry().DarkFaceNearN;
  const int void_n = world.GetPhysicsTelemetry().DarkFaceVoidNearN;
  const int visible_black_n = world.GetPhysicsTelemetry().VisibleBlackFocusN;
  const int visible_black_no_ticket_n =
      world.GetPhysicsTelemetry().VisibleBlackNoTicketN;
  const int vb_stalled_n = world.GetPhysicsTelemetry().VisibleBlackStalledN;
  const bool vb_consume = IsTicketedVbConsumeMode(
      visible_black_no_ticket_n, visible_black_n, vb_stalled_n, moving);
  const bool latch_debt_bias =
      world.GetPhysicsTelemetry().EnterSettleSoftForceWithDebt != 0 &&
      world.GetPhysicsTelemetry().VisibilityDebt > 0;
  const int relight_fifo_n = world.GetPhysicsTelemetry().RelightFifoN;

  TickDerivedVbConsumeAndLatch(world, focus_ground_horiz, focus, moving,
                               missing_visible_mesh, vb_consume,
                               latch_debt_bias);

  constexpr double kStaleRepairCooldownSec = 2.0;
  const auto now = std::chrono::steady_clock::now();
  const bool cooldown_ok =
      LastStaleRepairWave.time_since_epoch().count() == 0 ||
      std::chrono::duration<double>(now - LastStaleRepairWave).count() >=
          kStaleRepairCooldownSec;
  const bool allow_stale_wave_base =
      cooldown_ok && !prep_over_budget &&
      (stale_n > 40 || (dark_n > 500 && stale_n > 0));
  const bool async_ok = pending_async < 48;
  const bool pending_light = world.GetPhysicsTelemetry().FocusPendingDark > 0;
  const bool lit_pending = world.GetPhysicsTelemetry().FocusStickyRemesh > 0;
  const bool unlit_published =
      pending_light && !missing_visible_mesh &&
      (world.GetPhysicsTelemetry().FocusDarkMesh > 0 ||
       world.GetPhysicsTelemetry().DarkFaceVoidNearN > 0);
  const bool dark_drawable =
      visible_black_n > 0 || world.GetPhysicsTelemetry().DarkFaceVoidNearN > 0;
  const ColumnDesiredDecision desired = DeriveColumnDesiredStage(
      missing_visible_mesh, /*stale_focus=*/allow_stale_wave_base && async_ok,
      /*void_focus=*/!missing_visible_mesh && !moving && cooldown_ok &&
          (void_n > 200 || (void_n > 40 && stale_n > 40)),
      pending_light, lit_pending, unlit_published, dark_drawable);
  const bool nearest_vb_heal = async_ok && visible_black_n > 0;
  const bool nearest_vb_no_ticket =
      ShouldEnqueueNearestVbNoTicket(visible_black_no_ticket_n > 0, async_ok);
  const bool void_pressure = ShouldReserveVoidRelightSlots(
      void_n, visible_black_n, missing_visible_mesh);
  const bool allow_stale_wave =
      desired.stage == ColumnDesiredStage::RemeshSeam ||
      world.GetPhysicsTelemetry().FocusStickyRemesh > 0 ||
      (allow_stale_wave_base && async_ok &&
       (missing_visible_mesh ? (stale_n > 40) : true));
  const bool allow_void_wave =
      desired.stage == ColumnDesiredStage::RelightOnly ||
      desired.stage == ColumnDesiredStage::RelightThenMesh ||
      (!missing_visible_mesh && !moving && cooldown_ok &&
       (void_n > 200 || (void_n > 40 && stale_n > 40)));
  const int repair_cap_base = !moving ? std::min(12, std::max(4, recover_n))
                                      : std::min(6, std::max(2, recover_n / 2));
  const int repair_cap = (moving && visible_black_no_ticket_n > 20)
                             ? std::min(8, repair_cap_base + 2)
                             : repair_cap_base;

  if (nearest_vb_heal || nearest_vb_no_ticket || void_pressure)
  {
    TickDerivedVbHealWave(world, intent_sink, focus_ground_horiz, focus,
                          focus_radius, moving, missing_visible_mesh, async_ok,
                          cooldown_ok, vb_consume, nearest_vb_no_ticket,
                          void_pressure, visible_black_n,
                          visible_black_no_ticket_n, relight_fifo_n, repair_cap,
                          pending_cols, stale_dark_cols, void_dark_cols);
  }

  TickDerivedClassicRepairWave(
      world, intent_sink, focus_ground_horiz, focus, focus_radius,
      missing_visible_mesh, cooldown_ok, allow_stale_wave_base,
      allow_stale_wave, allow_void_wave, nearest_vb_heal, nearest_vb_no_ticket,
      void_pressure, recover_n, now, sticky_cols, stale_dark_cols,
      void_dark_cols);

  if (nearest_vb_heal || !stale_dark_cols.empty() || !void_dark_cols.empty())
  {
    const UWorld::VisibleBlackFocusSample cached =
        world.GetVisibleBlackFocusSample();
    if (cached.valid)
    {
      auto &telem = world.GetPhysicsTelemetryMutable();
      telem.VisibleBlackFocusN = cached.focus_n;
      telem.VisibleBlackNoTicketN = cached.no_ticket_n;
      telem.VisibleBlackProgressN = cached.progress_n;
      telem.VisibleBlackStalledN = cached.stalled_n;
    }
  }
}

void UColumnFlowExecutor::DrainIdlePendingLight(
    UWorld &world, glm::ivec3 focus_ground_horiz, int focus_radius, int budget,
    bool allow_sync, double /*last_frame_ms*/, int /*pending_focus_count*/,
    bool /*missing_visible_mesh*/)
{
  world.DrainIdleFocusPendingLight(focus_ground_horiz, focus_radius, budget);
  if (allow_sync)
  {
    world.DrainIdleFocusPendingLightSync(focus_ground_horiz, focus_radius, 1);
  }
}

} // namespace cutum
