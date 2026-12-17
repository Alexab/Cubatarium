#pragma once

#include "Core/Memory/AllocationCountingResource.h"
#include "World/Streaming/ColumnDesiredStage.h"
#include "World/Streaming/ColumnEmergeState.h"
#include "World/Streaming/ColumnJobGraph.h"
#include "World/Streaming/ColumnRetirementOrder.h"
#include "World/Streaming/ColumnVisualState.h"
#include "World/Streaming/ColumnFlowScheduler.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "World/Streaming/ColumnRecordBirthSource.h"
#include <cstdint>
#include <array>
#include <algorithm>
#include <glm/glm.hpp>
#include <map>
#include <optional>
#include <vector>

namespace cutum
{
// Admission intent belongs to the world record, not an overflow work queue.
// Each kind has one losslessly coalesced scope; accepting a ticket transfers
// just that kind to its executable admission owner.
struct ColumnFlowIntent
{
  bool pending{false};
  int cy{kColumnWorkWholeRemeshBandCy};
  int priority{0};
  bool scan_full_focus{false};

  void Merge(const ColumnWorkItem &item)
  {
    if (!pending)
    {
      cy = item.cy;
      priority = item.priority;
      scan_full_focus = item.scan_full_focus;
    }
    else
    {
      if (cy != item.cy)
        cy = kColumnWorkWholeColumnCy;
      priority = std::max(priority, item.priority);
      scan_full_focus = scan_full_focus || item.scan_full_focus;
    }
    pending = true;
  }
};

/// Published draw residency (independent of pending replacement work).
struct ColumnPublishedState
{
  uint32_t mesh_version{0};
  /// Opaque residency token; 0 = none. Render maps to real GPU handle.
  uint64_t gpu_handle{0};
  uint32_t bounds_version{0};
  /// 1 when render_ready mirrored without a real GPU handle (shadow cutover).
  bool shadow_synthetic{false};
};

/// In-flight pipeline work (may coexist with published).
struct ColumnPendingState
{
  uint64_t token{0};
  ColumnJobStage stage{ColumnJobStage::Absent};
  uint32_t deps{0};
  ColumnJobPriority priority{ColumnJobPriority::Background};
};

/// Repair / backlog debt marker (scheduling hints, not visual truth).
struct ColumnDebtState
{
  uint8_t reason{0};
  uint64_t created_at_ms{0};
  uint64_t last_progress_at_ms{0};
};

/// Phase 2+ SoT: one runtime record per ground column (xz).
/// Dual-written with legacy ColumnEmergeStates until cutover.
struct ColumnRecord
{
  std::array<ColumnFlowIntent, 4> flow_intent{};
  uint64_t flow_intent_epoch{0};
  uint64_t flow_intent_generation{0};
  ColumnJobStage flow_job_stage{ColumnJobStage::Absent};
  uint64_t flow_job_stage_generation{0};
  ColumnEmergeState emerge{ColumnEmergeState::Empty};
  ColumnDesiredStage desired{ColumnDesiredStage::None};
  uint32_t content_rev{0};
  uint32_t light_rev{0};
  uint32_t mesh_rev{0};
  /// 0 = idle; else opaque job token (async mesh / relight / gpu).
  uint64_t inflight_job{0};
  bool pending_light{false};
  bool sticky_remesh{false};
  bool light_complete_disk{false};
  bool raa_pending{false};
  /// Column has resident voxel data (ground chunk present).
  bool resident{false};
  /// Scheduling projections refreshed by SyncFromWorldTruth from canonical
  /// section proofs. Retained resource identity alone is not current completion.
  bool current_light{false};
  bool current_publication{false};
  ColumnPublishedState published{};
  ColumnPendingState pending{};
  ColumnDebtState debt{};
  /// Sysreset v2: owning visual FSM (mesh+light co-publish).
  ColumnVisualState visual{ColumnVisualState::Ready};
  /// Frames with real publish progress (lit rev advance / MarkRelit→Dirty).
  /// Not "GPU queued". PreferKick requires this > 0 while Publishing.
  int publish_progress_frames{0};
  /// PreferKick-without-Dirty stall counter while NeedRelight.
  int prefer_kick_stall_frames{0};
  /// Sysreset v3: sticky/overlay face debt (bit per face 0..5). X-ray until remesh.
  uint8_t face_debt_mask{0};
  /// Frames face debt has been outstanding (stall escape / telemetry).
  int face_debt_frames{0};
  /// A40: Relight terminal equal-rev FullyDark (LegalDark) — PendingLight may
  /// clear and draw may show; observational FD census alone is not a hole.
  bool legal_dark_settled{false};
  /// A41: exclusive visual SoT class (see VisualObligationPolicy.h).
  VisualObligation visual_obligation{VisualObligation::None};
  uint64_t visual_attempt_id{0};
  double visual_deadline_ms{0};
};

inline uint64_t PackColumnKey(glm::ivec2 xz)
{
  return (static_cast<uint64_t>(static_cast<uint32_t>(xz.x)) << 32) |
         static_cast<uint32_t>(xz.y);
}

inline bool ColumnHasPublishedRender(const ColumnRecord &rec)
{
  return rec.published.gpu_handle != 0 || rec.published.mesh_version > 0;
}

inline bool ColumnHasActivePending(const ColumnRecord &rec)
{
  return rec.pending.token != 0;
}

/// Thin store mirrored from SetColumnEmergeState / ticket updates.
class UColumnRecordStore
{
public:
  UColumnRecordStore() : Records(&Memory) {}
  UColumnRecordStore(const UColumnRecordStore &) = delete;
  UColumnRecordStore &operator=(const UColumnRecordStore &) = delete;
  // Embedded resource identity must stay at this world's stable address.
  UColumnRecordStore(UColumnRecordStore &&) = delete;
  UColumnRecordStore &operator=(UColumnRecordStore &&) = delete;

  UAllocationCountingResource::Snapshot GetAllocationSnapshot() const
  {
    return Memory.GetSnapshot();
  }
  ColumnRecord &GetOrCreate(glm::ivec2 xz,const ColumnRecordBirthProducer &origin={})
  {
    return GetOrCreateFor({xz,ColumnRecordBirthCell::Raw},origin);
  }

  static constexpr size_t GetBirthSourceInlineBytes() noexcept {return sizeof(ColumnRecordBirthState);}
  ColumnRecordBirthSource ReadBirthSource() const noexcept
  {
    ColumnRecordBirthSource out;out.store=this;out.world=Birth.world;out.manager=Birth.manager;out.clock=Birth.clock;
    if(const auto clock=Birth.clock.lock()){out.input_revision=*clock;out.frame=Birth.frame?*Birth.frame:0;out.bound=Birth.world&&Birth.manager&&Birth.frame;}
    out.epoch=Birth.epoch;out.revision=Birth.revision;out.last=Birth.last;out.last_frame=Birth.last_frame;
    out.producer=Birth.producer;out.producer_declarations=Birth.producer_declarations;out.last_producer_valid=Birth.last_producer_valid;
    out.live_nodes=Records.size();out.overflow=Birth.overflow;out.has_last=Birth.has_last;
    out.reserved_nodes=Birth.reserved_nodes;out.untyped_nodes=Birth.untyped_nodes;
    out.node_request_bytes=ColumnRecordNodeRequestBytes<decltype(Records)>();
    for(unsigned i=0;i<static_cast<unsigned>(ColumnRecordBirthCell::Count);++i)
      if(const auto count=QueryBirthCell(static_cast<ColumnRecordBirthCell>(i))){out.declarations[i]=*count;out.covered|=1u<<i;}
    return out;
  }
  bool IsBirthSourceCurrent(const ColumnRecordBirthSource &source) const noexcept
  {
    return source.Known()&&source.Same(ReadBirthSource());
  }
  bool IsProducerSourceCurrent(const ColumnRecordBirthSource &source) const noexcept
  {return source.ProducerAttemptsUpper().has_value()&&source.Same(ReadBirthSource());}

  const ColumnRecord *Find(glm::ivec2 xz) const
  {
    const auto it = Records.find(PackColumnKey(xz));
    return it == Records.end() ? nullptr : &it->second;
  }

  ColumnFlowIntent &NoteFlowIntent(const ColumnWorkItem &item, uint64_t epoch,const ColumnRecordBirthProducer &origin={})
  {
    auto &record = GetOrCreateFor({item.column,ColumnRecordBirthCell::Intent,static_cast<int>(item.kind),item.cy,item.priority,epoch,item.scan_full_focus},origin);
    if (record.flow_intent_epoch != epoch ||
        record.flow_intent_generation != FlowIntentGeneration)
    {
      record.flow_intent = {};
      record.flow_intent_epoch = epoch;
      record.flow_intent_generation = FlowIntentGeneration;
    }
    auto &intent = record.flow_intent[static_cast<size_t>(item.kind)];
    intent.Merge(item);
    return intent;
  }

  const ColumnRecord *FindFlowIntents(glm::ivec2 column, uint64_t epoch) const
  {
    const auto *record = Find(column);
    return record && record->flow_intent_epoch == epoch &&
        record->flow_intent_generation == FlowIntentGeneration ? record : nullptr;
  }

  bool ForgetFlowIntents(glm::ivec2 column)
  {
    const auto it = Records.find(PackColumnKey(column));
    if (it == Records.end()) return false;
    bool pending = false;
    for (const auto &intent : it->second.flow_intent)
      pending = pending || intent.pending;
    it->second.flow_intent = {};
    return pending;
  }

  // Retire the admission domain in O(1), without scanning world records.
  void InvalidateFlowIntents() { ++FlowIntentGeneration; Birth.Advance(Birth.revision); }
  uint64_t GetFlowIntentGeneration() const noexcept { return FlowIntentGeneration; }

  ColumnJobStage GetFlowJobStage(glm::ivec2 column) const
  {
    const auto *record = Find(column);
    return record && record->flow_job_stage_generation == FlowIntentGeneration
        ? record->flow_job_stage : ColumnJobStage::Absent;
  }

  void SetFlowJobStage(glm::ivec2 column, ColumnJobStage stage,const ColumnRecordBirthProducer &origin={})
  {
    if (stage == ColumnJobStage::Absent && !Find(column))
      return;
    auto &record = GetOrCreateFor({column,ColumnRecordBirthCell::Stage,static_cast<int>(stage)},origin);
    record.flow_job_stage = stage;
    record.flow_job_stage_generation = FlowIntentGeneration;
  }

  void SetEmerge(glm::ivec2 xz, ColumnEmergeState state,const ColumnRecordBirthProducer &origin={})
  {
    GetOrCreateFor({xz,ColumnRecordBirthCell::Emerge,static_cast<int>(state)},origin).emerge = state;
  }

  void SetDesired(glm::ivec2 xz, ColumnDesiredStage stage,const ColumnRecordBirthProducer &origin={})
  {
    GetOrCreateFor({xz,ColumnRecordBirthCell::Desired,static_cast<int>(stage)},origin).desired = stage;
  }

  void SetVisual(glm::ivec2 xz, ColumnVisualState state,const ColumnRecordBirthProducer &origin={})
  {
    GetOrCreateFor({xz,ColumnRecordBirthCell::Visual,static_cast<int>(state)},origin).visual = state;
  }

  void NotePublishProgress(glm::ivec2 xz,const ColumnRecordBirthProducer &origin={})
  {
    ColumnRecord &rec = GetOrCreateFor({xz,ColumnRecordBirthCell::Publish},origin);
    if (rec.publish_progress_frames < 8)
    {
      ++rec.publish_progress_frames;
    }
    rec.prefer_kick_stall_frames = 0;
    if (rec.visual == ColumnVisualState::NeedRelight ||
        rec.visual == ColumnVisualState::NeedRemesh)
    {
      rec.visual = ColumnVisualState::Publishing;
    }
  }

  void NotePreferKickStall(glm::ivec2 xz,const ColumnRecordBirthProducer &origin={})
  {
    ColumnRecord &rec = GetOrCreateFor({xz,ColumnRecordBirthCell::Stall},origin);
    ++rec.prefer_kick_stall_frames;
  }

  void NoteFaceDebt(glm::ivec2 xz, int face = -1,const ColumnRecordBirthProducer &origin={})
  {
    ColumnRecord &rec = GetOrCreateFor({xz,ColumnRecordBirthCell::FaceDebt,face},origin);
    if (face >= 0)
    {
      // Free fn in ColumnVisualState.h — not the store ApplyFaceDebtMask.
      rec.face_debt_mask =
          ::cutum::NoteFaceDebtMask(rec.face_debt_mask, face);
    }
    else if (rec.face_debt_mask == 0)
    {
      // Unknown face: mark all horizontal bits as owed (seam coalesce).
      rec.face_debt_mask = 0x3Fu;
    }
    if (rec.face_debt_frames < 255)
    {
      ++rec.face_debt_frames;
    }
    if (rec.visual == ColumnVisualState::Ready)
    {
      rec.visual = ColumnVisualState::NeedRemesh;
    }
  }

  void ApplyFaceDebtMask(glm::ivec2 xz, uint8_t mask,const ColumnRecordBirthProducer &origin={})
  {
    if (mask == 0)
    {
      return;
    }
    ColumnRecord &rec = GetOrCreateFor({xz,ColumnRecordBirthCell::FaceMask,mask},origin);
    rec.face_debt_mask =
        static_cast<uint8_t>(rec.face_debt_mask | mask);
    if (rec.face_debt_frames < 255)
    {
      ++rec.face_debt_frames;
    }
    if (rec.visual == ColumnVisualState::Ready)
    {
      rec.visual = ColumnVisualState::NeedRemesh;
    }
  }

  bool HasFaceDebtFace(glm::ivec2 xz, int face) const
  {
    const ColumnRecord *rec = Find(xz);
    if (!rec || face < 0 || face > 5)
    {
      return false;
    }
    return (rec->face_debt_mask & static_cast<uint8_t>(1u << face)) != 0;
  }

  void ClearFaceDebt(glm::ivec2 xz, int face = -1,const ColumnRecordBirthProducer &origin={})
  {
    ColumnRecord &rec = GetOrCreateFor({xz,ColumnRecordBirthCell::ClearDebt,face},origin);
    if (face >= 0)
    {
      rec.face_debt_mask = ClearFaceDebtMask(rec.face_debt_mask, face);
    }
    else
    {
      rec.face_debt_mask = 0;
    }
    if (rec.face_debt_mask == 0)
    {
      rec.face_debt_frames = 0;
    }
  }

  void Erase(glm::ivec2 xz)
  {
    const auto it = Records.find(PackColumnKey(xz));
    if (it == Records.end())
      return;
    Retirement.Forget(it->second.retirement);
    Records.erase(it);
    Birth.ReleaseNode();
  }

  void Clear()
  {
    Retirement.Clear();
    Records.clear();
    InvalidateFlowIntents();
    Birth.Cleared();
  }

  size_t Size() const { return Records.size(); }
  const ColumnHistoryWindow &GetHistoryWindow() const { return Retirement.GetHistoryWindow(); }
  void ResetHistoryWindow() { Retirement.ResetHistoryWindow(Records.size()); }

  void CollectRetirementKeys(std::size_t budget, std::vector<glm::ivec2> &keys)
  {
    Retirement.Collect(std::min(budget, Records.size()), keys);
  }

  // Flow intent replay uses coordinate order and snapshots up to 64 keys.
  void CollectKeysAfter(std::optional<uint64_t> &after, size_t budget,
                        std::vector<glm::ivec2> &out) const
  {
    out.clear();
    const size_t count = std::min({budget, size_t{64}, Records.size()});
    if (count == 0)
      return;
    auto it = after ? Records.upper_bound(*after) : Records.begin();
    if (it == Records.end())
      it = Records.begin();
    for (size_t n = 0; n < count; ++n)
    {
      const auto key = it->first;
      out.emplace_back(static_cast<int32_t>(key >> 32),
                       static_cast<int32_t>(static_cast<uint32_t>(key)));
      after = key;
      if (++it == Records.end())
        it = Records.begin();
    }
  }

  template <typename Fn> void ForEach(Fn &&fn) const
  {
    for (const auto &kv : Records)
    {
      const int cx = static_cast<int>(static_cast<uint32_t>(kv.first >> 32));
      const int cz = static_cast<int>(static_cast<uint32_t>(kv.first));
      fn(glm::ivec2(cx, cz), static_cast<const ColumnRecord &>(kv.second));
    }
  }

private:
  friend class UWorld;
  friend class UColumnFlowExecutor;
  friend class UChunkEmergeCoordinator;
  friend struct CooperativeTerrainLifecycleSourceProbe;
  void BindBirthSource(const void *world,const void *manager,const std::shared_ptr<const uint64_t> &clock,const uint64_t *frame) noexcept
  {Birth.world=world;Birth.manager=manager;Birth.clock=clock;Birth.frame=frame;}
  // Stage the actual Emerge input without publishing its state. UWorld may
  // still need a map node/dirty notification before committing both mirrors.
  ColumnRecord &PrepareEmerge(glm::ivec2 xz,ColumnEmergeState state,const ColumnRecordBirthProducer &origin={})
  {return GetOrCreateFor({xz,ColumnRecordBirthCell::Emerge,static_cast<int>(state)},origin);}
  std::optional<uint64_t> QueryBirthCell(ColumnRecordBirthCell cell) const noexcept
  {
    switch(cell)
    {
    case ColumnRecordBirthCell::Raw:return Birth.declarations[0]; // Actual raw record birth source row.
    case ColumnRecordBirthCell::Intent:return Birth.declarations[1];
    case ColumnRecordBirthCell::Stage:return Birth.declarations[2];
    case ColumnRecordBirthCell::Emerge:return Birth.declarations[3];
    case ColumnRecordBirthCell::Desired:return Birth.declarations[4];
    case ColumnRecordBirthCell::Visual:return Birth.declarations[5];
    case ColumnRecordBirthCell::Publish:return Birth.declarations[6];
    case ColumnRecordBirthCell::Stall:return Birth.declarations[7];
    case ColumnRecordBirthCell::FaceDebt:return Birth.declarations[8];
    case ColumnRecordBirthCell::FaceMask:return Birth.declarations[9];
    case ColumnRecordBirthCell::ClearDebt:return Birth.declarations[10];
    default:return std::nullopt;
    }
  }
  ColumnRecord &GetOrCreateFor(const ColumnRecordBirthInput &input,const ColumnRecordBirthProducer &origin)
  {
    const auto key=PackColumnKey(input.column);const auto found=Records.lower_bound(key);
    if(found!=Records.end()&&found->first==key)return found->second;
    Birth.Declare(input,origin); // Actual declaration before first fallible record node insertion.
    const auto &data=origin.View();
    const bool typed=Birth.last_producer_valid&&ColumnRecordProducerApi(data.kind)==input.api&&
                     data.items!=UINT64_MAX&&data.kind!=ColumnRecordProducerKind::FlowRetirement;
    const bool previous_untyped=Birth.untyped_nodes;
    Birth.untyped_nodes|=!typed;
    Birth.Advance(Birth.reserved_nodes);
    try
    {
      const auto inserted=Records.try_emplace(found,key);
      Retirement.Append(inserted->second.retirement,input.column,Records.size());
      return inserted->second;
    }
    catch(...)
    {
      Birth.ReleaseNode();
      Birth.untyped_nodes=previous_untyped;
      throw;
    }
  }
  ColumnRecordBirthState Birth;
  struct StoredRecord : ColumnRecord
  {
    UColumnRetirementOrder::Link retirement;
  };
  // Resource outlives the map and tracks every node/sentinel allocation.
  UAllocationCountingResource Memory;
  std::pmr::map<uint64_t, StoredRecord> Records;
  UColumnRetirementOrder Retirement;
  uint64_t FlowIntentGeneration{1};
};

} // namespace cutum
