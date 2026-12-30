#pragma once


#include "World/Math/GridMath.h"

#include "Core/FrameDeadline.h"
#include "World/Streaming/ColumnTicketMap.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include <algorithm>
#include <cstddef>
#include <climits>
#include <cstdint>


namespace cutum
{

/// Single authority for how much mesh work may *start* this frame given GPU
/// apply backlog and light debt. Floors may propose schedule/drain; Finalize*
/// is the only hard cap. SoftDeferHeld / Admit / neighbor Dirty read the same
/// quotas (no scattered if pending>=12).
struct MeshWorkAdmissionInput
{
  size_t pending_gpu{0};
  size_t pending_gpu_queued{0};
  size_t pending_gpu_kicked{0};
  bool visual_holes{false};
  /// R3.3: rim miss with incremental hole signals (mh≥3).
  bool rim_hole_pressure{false};
  bool missing_underfeet{false};
  bool moving{false};
  int pending_light_near{0};
  int unfinished_visual{0};
  /// Previous frame mode for HoleDrain hysteresis (SoT 100351 Normal thrash).
  uint8_t prev_mode{0};
  /// GPU readback ring depth (kReadbackRing); used for enqueue_gpu_budget.
  int ring_depth{8};
  /// Nearest focus miss Chebyshev horiz; <0 = unknown (skip K3 remesh band).
  int64_t nearest_miss_horiz{-1};
  /// Nearest focus miss signed chunk Y; kNoChunkSlice = unknown. Era17: cy≤1 ⇒ FirstMesh class.
  /// Era20: cy≤3 OR mh≤4 (manual 214034 miss_cy=3 mh=4).
  int nearest_miss_cy{kNoChunkSlice};
  /// Era47 P2: EnterLitGate — never Normal; force HoleDrain/WarmBacklog.
  bool enter_lit_gate{false};
  /// Closeout C: RemeshQ depth — keep remesh_schedule≥1 when nonempty.
  int remesh_queue_n{0};
  /// FZ2.7-P12 A2: Dirty FirstMeshQ depth (prior tick).
  int dirty_fm_n{0};
  /// FP-D2: prior tick mesh_dirty_schedule_ok_n for carve-out trigger.
  int mesh_schedule_ok_n{0};
  /// FZ2.7-P12 A2: no-mesh hole count (phase1: alias unfinished_visual).
  int no_mesh_n{0};
  /// FP-G1/G2: loaded columns without drawable mesh (focus ring).
  int column_loaded_no_mesh_n{0};
  /// FZ2.7-P13 R1: repairable dark faces (mesh dark, field lit).
  int dark_face_stale_near_n{0};
  /// Q2b: FullyDark pending-repair census (VB) — Remesh floor under HoleDrain.
  int visible_black_fully_dark_repair_n{0};
  /// SRBR-P1: ticketed VB stand remesh protect (no stale required).
  int visible_black_focus_n{0};
  int visible_black_no_ticket_n{0};
  int visible_black_stalled_n{0};
  /// I11-C1: miss witness age for HoleDrain exit guard.
  int miss_witness_age_frames{0};
  /// Miss Ownership SLA P2: SoftDeferEmptyOwnedN for HoleDrain exit-guard.
  int softdefer_empty_owned_n{0};
  /// MissOwn VB regress: PostLoadRingNotReady for coverage sticky (not bare miss).
  int post_load_ring_not_ready{0};
  /// Phase 5.3.3: EmptyBacklogN for HoleDrain FirstMesh drip clamp.
  int empty_backlog_n{0};
  /// Dual-lane: round-robin token when schedule_cap==1 (0=FM, 1=Remesh).
  int dual_lane_rr_token{0};
  /// A28 T1: recent DirtyDropped (period/frame) for CapDirtyAdmitUnderThrash.
  int dirty_dropped_recent{0};
};

/// Near-focus miss that blocks view / needs urgent HoleDrain (horiz≤2 or underfeet).
/// Rim miss (horiz≥3) must not latch fog, carve stream, or DeepBacklog forever
/// (manual 152933: nh=4–5 standing → wall med 265 / fog_debt 97%).
inline bool IsNearFocusMissUrgent(bool visual_holes, bool missing_underfeet,
                                  int64_t nearest_miss_horiz)
{
  if (missing_underfeet)
  {
    return true;
  }
  if (!visual_holes)
  {
    return false;
  }
  // FZ2.7-P17: mid-rim mh<=4 (was <=2) — sticky miss on cruise 100413/221516.
  return nearest_miss_horiz >= 0 && nearest_miss_horiz <= 4;
}

/// Era20 I-M1: FirstMesh priority class while FOV holes (manual 214034).
inline bool IsMissFirstMeshClass(bool holes, int nearest_miss_cy,
                                 int64_t nearest_miss_horiz)
{
  if (!holes)
  {
    return false;
  }
  if (nearest_miss_cy != kNoChunkSlice && nearest_miss_cy <= 3)
  {
    return true;
  }
  if (nearest_miss_horiz >= 0 && nearest_miss_horiz <= 4)
  {
    return true;
  }
  return false;
}

struct MeshWorkAdmission
{
  enum class Mode : uint8_t
  {
    Normal = 0,
    WarmBacklog = 1,
    DeepBacklog = 2,
    HoleDrain = 3,
  };

  int max_schedule{0}; // hard cap; ignored when mode==Normal (Finalize passthrough)
  int max_drain{12};
  int gpu_apply_max{4};
  double gpu_budget_frac{0.5};
  int dirty_admit_budget{8};
  int softdefer_requeue{4};
  int admit_batch{4};
  bool allow_neighbor_dirty{true};
  int promote_relight{0};
  int starve_remesh_horiz{2};
  /// Under holes: guaranteed FirstMesh slots (Pass 1); remesh uses remesh_schedule.
  int first_mesh_schedule{0};
  int remesh_schedule{0};
  /// Caller computed per-lane slots from remaining output-pipeline space.
  /// When set, zero is a hard lane quota and must not fall back to defaults.
  bool enforce_schedule_lanes{false};
  /// Max new Queued GPU applies this frame (Apply enqueue throttle).
  int enqueue_gpu_budget{4};
  /// FZ2.7-P12 A2: full Remesh→FM steal applied (skip remesh floor backpressure).
  bool steal_remesh_to_fm{false};
  /// FZ2.7-P13 R1: lit-settle remesh floor armed (stale dark faces).
  bool protect_lit_settle_remesh{false};
  /// Dual-lane starve telem: 0=None, 1=Cap1YieldFm, 2=Cap1YieldRemesh, 3=NoDemand.
  int dual_lane_starve_reason{0};
  /// Dual-lane: next round-robin token for Cap1 (persist into next frame input).
  int dual_lane_rr_token_next{0};
  Mode mode{Mode::Normal};
  /// FP-A4: this frame used Warm carve-out from HoleDrain FM starvation.
  bool admission_carve_out{false};
  /// I10-A2: stop VB drain frame counter snapshot (not cumulative).
  int stop_vb_drain_frames_report{0};
  int stop_vb_budget_active{0};
};

/// FP-G2: suppress FM carve-out when hole pressure is high — carved WarmBacklog
/// starves FirstMesh vs sustained HoleDrain (manual 190202 holes_rate=1.0).
inline bool ShouldSuppressFmAdmissionCarveOut(int unfinished_visual,
                                              int column_loaded_no_mesh_n,
                                              int mesh_schedule_ok_n,
                                              int dirty_fm_n = 0,
                                              int first_mesh_floor = 4)
{
  if (dirty_fm_n == 0 && mesh_schedule_ok_n == 0)
  {
    return false;
  }
  if (unfinished_visual >= 4 || column_loaded_no_mesh_n >= 4)
  {
    return true;
  }
  return mesh_schedule_ok_n >= first_mesh_floor;
}

/// R08-lite: single HoleDrain→Warm emergency arm ledger (not dual remain
/// writers). Prefer long FM-starvation arm; else short rim consumer drip.
inline int ArmHoleDrainEmergencyCarveOutFrames(
    int current_remain, bool holes_moving, bool fm_queue_empty,
    bool schedule_starved, bool suppress_carve, bool rim_hole_pressure,
    bool fm_consumer_starved, bool moving, int64_t nearest_miss_horiz)
{
  if (holes_moving && fm_queue_empty && schedule_starved && !suppress_carve &&
      !rim_hole_pressure)
  {
    return 90;
  }
  if (fm_consumer_starved && moving && nearest_miss_horiz >= 2 &&
      nearest_miss_horiz <= 3 && current_remain < 4)
  {
    return 4;
  }
  return current_remain;
}

/// Apply the one Warm carve-out under HoleDrain (remain / reenter / stop-VB).
inline bool TryApplyHoleDrainWarmCarveOut(bool mode_is_hole_drain,
                                          int &admission_carve_remain,
                                          int &hole_drain_reenter_cd,
                                          bool stop_vb_block_carve,
                                          bool rim_hole_pressure,
                                          bool holes_moving,
                                          bool missing_underfeet,
                                          bool stop_vb_exit_armed)
{
  if (!mode_is_hole_drain || stop_vb_block_carve)
  {
    return false;
  }
  if (admission_carve_remain > 0 && !rim_hole_pressure)
  {
    --admission_carve_remain;
    hole_drain_reenter_cd = 20;
    return true;
  }
  if (hole_drain_reenter_cd > 0)
  {
    --hole_drain_reenter_cd;
    if (holes_moving && !missing_underfeet && !rim_hole_pressure)
    {
      return true;
    }
  }
  return stop_vb_exit_armed;
}

/// FM consumer starved: dirty queue has work but schedule under floor.
inline bool IsFmConsumerStarved(int dirty_fm_n, int mesh_schedule_ok_n,
                                int first_mesh_floor = 4)
{
  if (dirty_fm_n <= 0)
  {
    return false;
  }
  return mesh_schedule_ok_n < std::min(first_mesh_floor, dirty_fm_n);
}

/// Phase 5.7R7: remesh Dirty walk scan cap (max(48, max_schedule*8)).
inline int DirtyRemeshScanCap(int max_schedule_per_frame)
{
  return int(std::clamp<int64_t>(int64_t(max_schedule_per_frame) * 8, 48, INT_MAX));
}

inline size_t MeshWorkQueuedApprox(const MeshWorkAdmissionInput &in)
{
  if (in.pending_gpu_queued > 0 || in.pending_gpu_kicked > 0)
  {
    return in.pending_gpu_queued;
  }
  if (in.pending_gpu_kicked >= in.pending_gpu)
  {
    return 0;
  }
  return in.pending_gpu - in.pending_gpu_kicked;
}

/// FZ2.7-P12 A2: unfinished storm + FM starved vs no_mesh → full Remesh steal.
/// Miss Ownership SLA P3: coverage sticky steals without unfinished>30 gate.
/// protect_vb_or_lit reserved for callers that want to skip steal entirely.
inline bool ShouldStealRemeshToFirstMesh(bool holes, int unfinished, int dirty_fm,
                                         int no_mesh,
                                         bool coverage_sticky = false,
                                         bool protect_vb_or_lit = false)
{
  if (protect_vb_or_lit)
  {
    return false;
  }
  if (!holes || no_mesh <= 0)
  {
    return false;
  }
  if (coverage_sticky && dirty_fm * 2 < no_mesh)
  {
    return true;
  }
  if (unfinished <= 30)
  {
    return false;
  }
  return dirty_fm * 2 < no_mesh;
}

/// MissOwn VB P1: keep ticketed VB remesh protect even in consume_mode when
/// stalled census is high (lane fairness; not N04 Dirty).
inline bool ShouldKeepRemeshProtectUnderVbStall(bool consume_mode,
                                                int visible_black_stalled_n,
                                                int stalled_thresh = 40)
{
  if (!consume_mode)
  {
    return true;
  }
  return visible_black_stalled_n >= stalled_thresh;
}

/// FZ2.7-P13 R1 / Q2b: drawable FullyDark or stale faces need Remesh floor even
/// under FM steal (201330: repair debt high while remesh_cap starved).
/// SoT 111310: FullyDark plug debt arms protect even when SoftDefer holes=0
/// (stop-tail remesh_cap=0 with dirty_remesh≫0).
inline bool ShouldProtectLitSettleRemesh(bool holes, int dark_face_stale_near,
                                         int remesh_queue_n,
                                         int stale_thresh = 200,
                                         int fully_dark_repair_n = 0,
                                         int fully_dark_thresh = 8)
{
  if (remesh_queue_n <= 0)
  {
    return false;
  }
  if (fully_dark_repair_n >= fully_dark_thresh)
  {
    return true;
  }
  if (!holes)
  {
    return false;
  }
  return dark_face_stale_near > stale_thresh;
}

/// G1-P1 / A11: under holes + RemeshQ + StaleVertexLight/FullyDark debt, reserve
/// snapshot budget for remesh schedules before FirstMesh walk burns the slice.
inline bool ShouldReserveRemeshSnapshotSlice(bool holes, int remesh_q_n,
                                             int stale_or_fully_dark_debt,
                                             int debt_thresh = 20)
{
  return holes && remesh_q_n > 0 && stale_or_fully_dark_debt >= debt_thresh;
}

/// FullyDark FM fairness P0: when FM queue is starved, remesh snapshot must not
/// consume the whole MeshSnapshotBudget (leave residual for Pass1 FM).
/// Does NOT disable remesh slice; does NOT change admission remesh caps / N04.
inline bool ShouldStopRemeshSnapshotForFmResidual(
    bool fm_consumer_starved, int dirty_fm_n, int remesh_scheduled,
    int remesh_cap, double remesh_slice_ms, double snapshot_budget_ms,
    double remesh_budget_frac = 0.65)
{
  if (!fm_consumer_starved || dirty_fm_n <= 0 || snapshot_budget_ms <= 0.0)
  {
    return false;
  }
  if (remesh_scheduled <= 0)
  {
    return false; // allow at least one remesh attempt when cap>0
  }
  if (remesh_cap > 0 && remesh_scheduled >= remesh_cap)
  {
    return true;
  }
  return remesh_slice_ms >= snapshot_budget_ms * remesh_budget_frac;
}

/// FullyDark FM fairness P1: under protect remesh floor, never publish
/// remesh-only schedule while FM consumer is starved. Same admission owner.
inline bool ShouldYieldRemeshSlotToFmUnderProtect(bool protect_lit_settle,
                                                  int dirty_fm_n,
                                                  int prior_schedule_ok_n,
                                                  int remesh_schedule,
                                                  int first_mesh_schedule)
{
  if (!protect_lit_settle || dirty_fm_n <= 0)
  {
    return false;
  }
  if (!IsFmConsumerStarved(dirty_fm_n, prior_schedule_ok_n))
  {
    return false;
  }
  if (first_mesh_schedule <= 0 && remesh_schedule >= 2)
  {
    return true;
  }
  if (first_mesh_schedule < 1 && remesh_schedule >= 1)
  {
    return true;
  }
  return false;
}

/// Dual-lane schedule split (A10/A11): FirstMesh + RemeshLit lane quotas from one
/// admission decision. Order is fixed (remesh snapshot before FM); focus miss must
/// never flip order. Quotas ≠ Capture/Apply/MarkRelit floors.

} // namespace cutum
