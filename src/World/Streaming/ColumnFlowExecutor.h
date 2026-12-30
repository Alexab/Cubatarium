#pragma once

#include "World/Streaming/ColumnFlowScheduler.h"
#include "World/Streaming/ColumnJobGraph.h"
#include "World/Streaming/ColumnVisualSnapshot.h"
#include "World/Streaming/ColumnRecordBirthSource.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <glm/glm.hpp>
#include <unordered_map>

namespace cutum
{

class UWorld;
class UCore;
struct ColumnRecordProducerProtocol;
struct ColumnFlowRecordDomain;

/// V4 single owner for focus column Admit / Recover / Promote / idle pending.
/// ChunkEmergeCoordinator must not call World Admit/Recover/Promote directly —
/// route through this executor (derived should_* + DrainBudget).
class UColumnFlowExecutor
{
public:
  UColumnFlowScheduler &Scheduler() { return SchedulerState; }
  const UColumnFlowScheduler &Scheduler() const { return SchedulerState; }

  void Enqueue(glm::ivec2 column, ColumnWorkKind kind, int priority)
  {
    ColumnWorkItem item{};
    item.column = column;
    item.kind = kind;
    item.priority = priority;
    Enqueue(item);
  }

  void Enqueue(const ColumnWorkItem &item);
  void EnqueueForWorld(UWorld &world, const ColumnWorkItem &item);
  void EnqueueForWorld(UWorld &world, glm::ivec2 column,
                       ColumnWorkKind kind, int priority)
  {
    ColumnWorkItem item{};
    item.column = column;
    item.kind = kind;
    item.priority = priority;
    EnqueueForWorld(world, item);
  }

  void Clear();

  /// Drop queued/cooldown ownership for a column removed from streaming
  /// interest. Async workers have separate stale-result validation.
  bool ForgetColumnWork(glm::ivec2 column);
  size_t DispatchCooldownCount() const { return last_dispatch_frame_.size(); }
  size_t DispatchExpiryCount() const { return dispatch_expiry_.size(); }

  /// Clear per-frame Promote coalesce (call at UpdateStreaming BeginFrame).
  void BeginFrame();

  /// Scan focus truth and enqueue derived work (uses real column coords).
  /// last_frame_ms / pending_async gate stand stale-wave under miss (manual
  /// 131827).
  void TickDerived(UWorld &world, glm::ivec3 focus_ground_horiz,
                   int focus_radius, bool moving, bool missing_visible_mesh,
                   bool visual_holes, bool idle_remesh_debt,
                   bool idle_focus_dirty_debt, int pending_focus_n,
                   int recover_n, int admit_n, double last_frame_ms = 0.0,
                   int pending_async = 0, bool prep_over_budget = false);

  /// Drain up to n queued items; AdvanceColumn uses item.column.
  int DrainBudget(UWorld &world, int n, glm::ivec3 focus_ground_horiz,
                  int focus_radius, int admit_batch = 1);
  ColumnFlowRecordDomain ReadRecordDomain(const UWorld &world,int requested,
      glm::ivec3 focus,int radius) const noexcept;
  bool IsRecordDomainCurrent(const UWorld &world,int requested,glm::ivec3 focus,
      int radius,const ColumnFlowRecordDomain &source) const noexcept;

  /// Idle PendingLight FIFO progress (single owner for DrainIdle*).
  void DrainIdlePendingLight(UWorld &world, glm::ivec3 focus_ground_horiz,
                             int focus_radius, int budget, bool allow_sync,
                             double last_frame_ms, int pending_focus_count,
                             bool missing_visible_mesh);

  /// Coalesce PromoteRelight to one ticket/frame (max priority). Flushed in
  /// DrainBudget — no direct World promote from emerge except via
  /// AdvanceColumn.
  void RequestPromoteRelight(glm::ivec2 near_column, int priority);

  /// True when RequestPromoteRelight ran this frame and Flush not yet done.
  bool HasPendingPromoteRequest() const
  {
    return promote_pending_ && !promote_enqueued_;
  }

  /// Enqueue PromoteRelight (DrainBudget is the exclusive bump owner).
  void RunPromoteRelightNow(UWorld &world, glm::ivec3 focus_ground_horiz,
                            int focus_radius);

  /// P1: while true, RequestPromoteRelight ignores other columns.
  void SetPromoteRelightHold(glm::ivec2 column, bool hold);
  bool HasPromoteRelightHold() const { return promote_hold_valid_; }
  glm::ivec2 GetPromoteRelightHoldColumn() const { return promote_hold_col_; }

  /// FP-A3: cruise capture witness pin — redirect PromoteRelight to pin column.
  void SetCaptureWitnessPin(glm::ivec2 column, bool valid, int age, bool hold);

  /// FP-D3: promote target under witness / miss hold (else fallback).
  glm::ivec2 ResolveRelightPromoteColumn(glm::ivec2 fallback) const;

  /// True if column has a live ColumnFlow repair/admit/promote ticket queued
  /// or is inside post-dispatch cooldown.
  bool HasRepairTicket(glm::ivec2 column) const;
  /// A staging world's same XZ cannot borrow the active world's queue owner.
  bool HasTicketForWorld(const UWorld &world, glm::ivec2 column,
                         ColumnWorkKind kind) const;
  bool HasRepairTicketForWorld(const UWorld &world, glm::ivec2 column) const;
  /// True when a ticket owns repair/admission for this exact column.
  /// PromoteRelight is a region-wide queue-maintenance pass and is not a
  /// per-column repair owner for visible-black attribution.
  bool HasTargetedRepairTicket(glm::ivec2 column) const;

  /// Sticky/seam remesh budget (ColumnFlow-only; SyncIdle lives in Dispatch).
  void DrainRemeshSeamBudget(UWorld &world, int max_columns);

  ColumnJobStage GetColumnJobStage(glm::ivec2 column) const;
  void SetColumnJobStage(UWorld &world, glm::ivec2 column, ColumnJobStage stage);
  /// R2.7: derive stage from world/mesh truth and sync stored map.
  /// Define CUBATARIUM_COLUMN_STAGE_SHADOW to report legacy stage differences.
  /// Otherwise the stage is still synchronized and the return value is false.
  bool SyncColumnJobStageFromWorld(UWorld &world, glm::ivec2 column);
  void SyncFocusRingColumnJobStages(UWorld &world, glm::ivec3 focus_ground,
                                    int focus_radius);
  /// Q6: bind world for Decide* record_want during Enqueue (frame-scoped).
  void BindDecideWorld(UWorld *world)
  {
    // Initial producers may queue before the first consumer binds its world.
    if (decide_world_ != nullptr && decide_world_ != world)
      Clear();
    decide_world_ = world;
  }
  void RetireWorld(const UWorld *world)
  {
    if (decide_world_ == world)
      Clear();
  }
  /// Focus-ring census for JSONL (PendingLight / Meshing / GpuPending /
  /// RenderReady).
  void CountFocusRingJobStages(glm::ivec3 focus_ground, int focus_radius,
                               int &out_pending_light, int &out_meshing,
                               int &out_gpu_pending,
                               int &out_render_ready) const;

  /// Structural cooldown identity (audit N06) — exposed for model tests.
  struct CooldownKey
  {
    int32_t x{0};
    int32_t z{0};
    ColumnWorkKind kind{ColumnWorkKind::FirstMesh};
    bool operator==(const CooldownKey &o) const
    {
      return x == o.x && z == o.z && kind == o.kind;
    }
  };
  struct CooldownKeyHash
  {
    size_t operator()(const CooldownKey &k) const noexcept
    {
      size_t h = static_cast<size_t>(static_cast<uint32_t>(k.x));
      h ^= static_cast<size_t>(static_cast<uint32_t>(k.z)) + 0x9e3779b9 +
           (h << 6) + (h >> 2);
      h ^= static_cast<size_t>(k.kind) + 0x9e3779b9 + (h << 6) + (h >> 2);
      return h;
    }
  };
  static CooldownKey MakeCooldownKey(glm::ivec2 column, ColumnWorkKind kind)
  {
    return CooldownKey{column.x, column.y, kind};
  }

private:
  friend struct ColumnCooldownStorageProbe;
  friend void RunTerrainSaveFailureProbe(UCore &core);
  ColumnRecordBirthProducer MakeRecordBirthProducer(UWorld &world,
      ColumnRecordProducerKind kind,const void *input,glm::ivec3 position,
      const ColumnRecordProducerProtocol &protocol) const noexcept;
  ColumnRecordBirthProducer MakeItemBirthProducer(UWorld &world,
      ColumnRecordProducerKind kind,const ColumnWorkItem &input) const noexcept;
  struct AdmissionSink;
  void AdvanceColumn(UWorld &world, const ColumnWorkItem &work,
                     glm::ivec3 focus_ground_horiz, int focus_radius,
                     int admit_batch);
  void TickDerivedFocusAndPending(UWorld &world, glm::ivec3 focus_ground_horiz,
                                  glm::ivec2 focus, int focus_radius,
                                  bool moving, bool missing_visible_mesh,
                                  bool visual_holes, bool idle_remesh_debt,
                                  bool idle_focus_dirty_debt, int recover_n,
                                  int admit_n,
                                  const std::vector<glm::ivec2> &pending_cols);
  void TickDerivedVbConsumeAndLatch(UWorld &world,
                                    glm::ivec3 focus_ground_horiz,
                                    glm::ivec2 focus, bool moving,
                                    bool missing_visible_mesh, bool vb_consume,
                                    bool latch_debt_bias);
  void TickDerivedVbHealWave(UWorld &world, AdmissionSink &intent_sink,
                             glm::ivec3 focus_ground_horiz, glm::ivec2 focus,
                             int focus_radius, bool moving,
                             bool missing_visible_mesh, bool async_ok,
                             bool cooldown_ok, bool vb_consume,
                             bool nearest_vb_no_ticket, bool void_pressure,
                             int visible_black_n,
                             int visible_black_no_ticket_n, int relight_fifo_n,
                             int repair_cap,
                             const std::vector<glm::ivec2> &pending_cols,
                             std::vector<glm::ivec2> &stale_dark_cols,
                             std::vector<glm::ivec2> &void_dark_cols);
  void TickDerivedClassicRepairWave(
      UWorld &world, AdmissionSink &intent_sink, glm::ivec3 focus_ground_horiz,
      glm::ivec2 focus, int focus_radius, bool missing_visible_mesh,
      bool cooldown_ok, bool allow_stale_wave_base, bool allow_stale_wave,
      bool allow_void_wave, bool nearest_vb_heal, bool nearest_vb_no_ticket,
      bool void_pressure, int recover_n,
      std::chrono::steady_clock::time_point now,
      const std::vector<glm::ivec2> &sticky_cols,
      std::vector<glm::ivec2> &stale_dark_cols,
      std::vector<glm::ivec2> &void_dark_cols);
  void FlushPromoteRequest();
  void AdvanceCooldownFrame();
  void SetDispatchCooldown(const CooldownKey &key);
  void SetRelightRetryCooldown(const CooldownKey &key);
  void ReplayAdmissionIntents(UWorld &world);
  bool TransferToScheduler(UWorld &world, const ColumnWorkItem &item);
  struct AdmissionSink
  {
    UColumnFlowExecutor &executor;
    UWorld &world;
    void Enqueue(glm::ivec2 column, ColumnWorkKind kind, int priority)
    {
      ColumnWorkItem item{};
      item.column = column; item.kind = kind; item.priority = priority;
      executor.TransferToScheduler(world, item);
    }
  };
  std::optional<uint64_t> intent_cursor_;

  UColumnFlowScheduler SchedulerState;
  /// Rate-limit stale-dark NoteColumnRepair waves (manual 092627 thrash).
  std::chrono::steady_clock::time_point LastStaleRepairWave{};
  uint32_t frame_counter_{0};
  /// column+kind → frame when last Dispatched (cooldown 3 frames).
  std::unordered_map<CooldownKey, uint32_t, CooldownKeyHash> last_dispatch_frame_;
  // Dispatch has at most16 probes per advancing frame; three-frame receipts
  // therefore retain at most48 entries, including superseded/forgotten keys.
  std::deque<std::pair<CooldownKey, uint32_t>> dispatch_expiry_;
  /// Failed FIFO admission keeps a live relight ticket while backing off.
  std::unordered_map<CooldownKey, uint32_t, CooldownKeyHash>
      relight_retry_after_frame_;
  std::deque<std::pair<CooldownKey, uint32_t>> retry_expiry_;
  static constexpr uint32_t kEnqueueCooldownFrames = 3;
  /// One PromoteRelight enqueue per streaming+emerge frame (max priority).
  bool promote_pending_{false};
  bool promote_enqueued_{false};
  glm::ivec2 promote_column_{0};
  int promote_priority_{0};
  bool promote_hold_valid_{false};
  glm::ivec2 promote_hold_col_{0};
  bool capture_pin_valid_{false};
  bool capture_pin_hold_{false};
  glm::ivec2 capture_pin_col_{0};
  int capture_pin_age_{0};
  int PrevVbPub_{-1};
  int PrevNoTicket_{-1};
  struct CachedColumnReadiness
  {
    bool lit_ready{false};
    bool render_ready{false};
    uint64_t published_gpu_handle{0};
  };
  const UWorld *readiness_cache_world_{nullptr};
  uint64_t readiness_cache_input_rev_{0};
  const void *readiness_cache_geom_identity_{nullptr};
  uint64_t readiness_cache_mesh_rev_{0};
  std::unordered_map<uint64_t, CachedColumnReadiness> readiness_cache_;
  UWorld *decide_world_{nullptr};
};

} // namespace cutum
