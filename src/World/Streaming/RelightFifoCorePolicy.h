#pragma once

#include <cstdint>
// BUDGET_MS: 15.8  // prep_schedule_policy_ms med envelope (fly-heavy 233454); FIFO/heal schedule share

#include "World/Streaming/ColumnJobGraph.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/Streaming/VisualStagePolicy.h"

#include <algorithm>


namespace cutum
{

// Coalescing can restore the top of a partially serviced boundary column.
// Bound proof checks and always leave a real capture for finalization.
template <class Covered>
inline int PendingBoundaryCaptureTop(int bottom, int top, int height,
                                     Covered covered, int pending_top = INT32_MAX)
{
  if (height <= 0)
    return top;
  // A full-height coalesce can repeatedly restore more than two completed
  // bands. The pending envelope is only a hint. Prove the entire skipped
  // interval against current inputs, including any newly requested samples.
  if (pending_top >= bottom && int64_t(top) - pending_top > 2LL * height &&
      covered(pending_top + 1, top))
    top = pending_top;
  for (int i = 0; i < 2 && top - bottom > height; ++i)
  {
    if (!covered(top - height + 1, top))
      break;
    top -= height;
  }
  return top;
}

/// FZ2.6-Perf0: why Apply loop stopped (binding constraint SoT).
enum class ApplyBinding : uint8_t
{
  QueueEmpty = 0,
  TimeSlice = 1,
  CountCap = 2,
  FatUnit = 3,
};

/// FZ2.6-Perf1: consume idle slice (not defer stage).
inline double RelightConsumeSliceMs(double miss_reserved_ms, bool consume_mode,
                                    bool moving)
{
  if (consume_mode && !moving)
  {
    return std::max(miss_reserved_ms, 16.0);
  }
  return miss_reserved_ms;
}

/// FZ2.6-Perf2 / FZ2.7-C: do not boost Capture/mesh when consumer-bound.
/// Cost-bound: light_unit > slice/3 even if fifo is not at cap.
inline bool ShouldSuppressProducerBoostWhenConsumerBound(
    int apply_n_prev, int fifo_n, int soft_cap, ApplyBinding binding,
    double last_light_unit_ms = 0.0, double slice_ms = 0.0)
{
  if (apply_n_prev >= 2)
  {
    return false;
  }
  const bool fifo_bound = soft_cap > 0 && fifo_n >= soft_cap - 1;
  const bool cost_bound =
      slice_ms > 0.1 && last_light_unit_ms > slice_ms / 3.0;
  if (!fifo_bound && !cost_bound)
  {
    return false;
  }
  if (cost_bound)
  {
    return true;
  }
  return binding == ApplyBinding::TimeSlice || binding == ApplyBinding::FatUnit;
}

/// FZ2.7-P9: never suppress Capture refill while Completed is empty and fifo piled.
inline bool ShouldSuppressProducerBoostWhenConsumerBoundP9(
    int apply_n_prev, int fifo_n, int soft_cap, ApplyBinding binding,
    double last_light_unit_ms, double slice_ms, int completed_n)
{
  if (completed_n <= 0 &&
      (fifo_n >= 50 || (soft_cap > 0 && fifo_n >= soft_cap / 2)))
  {
    return false;
  }
  return ShouldSuppressProducerBoostWhenConsumerBound(
      apply_n_prev, fifo_n, soft_cap, binding, last_light_unit_ms, slice_ms);
}

/// FZ2.7-P9: sim kill-switch — no Capture/Apply producer boost.
inline bool ShouldKillProducerBoostOnSimHot(double sim_ms_prev,
                                            double kill_ms = 135.0)
{
  return sim_ms_prev > kill_ms;
}

/// FZ2.7-P9: Apply floor/budget raise only when Completed has work.
inline bool ShouldRaiseApplyBudgetOnlyWhenReady(int ready_n)
{
  return ready_n >= 1;
}

/// FZ2.7-P9: one-shot MarkMissing on LitReady slim — not every Apply.
inline bool ShouldMarkMissingOnceOnLitReady(bool finalize_gate,
                                            bool slim_or_consume, int schedule_n,
                                            int64_t focus_horiz,
                                            bool focus_has_no_mesh_debt,
                                            int protect_horiz =
                                                kVisualStageProtectHoriz)
{
  if (!finalize_gate || !slim_or_consume || schedule_n > 0)
  {
    return false;
  }
  if (!focus_has_no_mesh_debt)
  {
    return false;
  }
  return focus_horiz >= 0 && focus_horiz <= protect_horiz;
}

/// FP-A2: cruise moving holes — MarkMissing even without consume_mode slim.
inline bool ShouldMarkMissingOnCruiseMovingHoles(bool moving, bool visual_holes,
                                                 int64_t focus_horiz,
                                                 int protect_horiz = 4)
{
  return moving && visual_holes && focus_horiz >= 0 &&
         focus_horiz <= protect_horiz;
}

/// FZ2.7-P9: !drawable protect ring must not leave-in SoftDefer thrash.
inline bool ShouldLeaveInDirtyUnderPlForSchedule(bool leave_in_pl_policy,
                                                 bool has_drawable)
{
  return leave_in_pl_policy && has_drawable;
}

/// FZ2.7-P12 B1/B2: do not trim PendingLight while holes + unfinished/PL debt.
inline bool ShouldTrimPendingLightUnderHoles(bool visual_holes, int unfinished,
                                             int pending_light_focus)
{
  if (!visual_holes)
  {
    return true;
  }
  if (unfinished > 20 || pending_light_focus > 15)
  {
    return false;
  }
  return true;
}

/// FZ2.7-P12 B4: already-Noted hole — do not expand PL bands (churn).
inline bool ShouldSuppressDuplicatePendingLightWithoutMeshProgress(
    bool already_pending, bool has_greedy_mesh)
{
  return already_pending && !has_greedy_mesh;
}

/// FZ2.7-P12 C2: better_horiz hop only if Δhoriz≥2 under unfinished storm.
inline bool ShouldAllowBetterHorizWitnessRetarget(int unfinished, int cand_horiz,
                                                  int64_t pin_horiz,
                                                  bool moving = false,
                                                  int schedule_ok_n = 99,
                                                  int dirty_fm_n = 0,
                                                  int64_t miss_horiz = -1)
{
  if (pin_horiz <= 0 || cand_horiz <= 0)
  {
    return false;
  }
  if (moving && miss_horiz >= 2 && miss_horiz <= 4)
  {
    const int floor = RimIngressFmScheduleFloor(true, miss_horiz, dirty_fm_n);
    if (floor > 0 && schedule_ok_n < floor)
    {
      return false;
    }
  }
  if (unfinished > 30)
  {
    return cand_horiz + 1 < pin_horiz;
  }
  return cand_horiz < pin_horiz;
}

/// FZ2.7-P12 C5: damp land-frontier hops while cruise unfinished is high.
/// FP1: lower thresh — 081522 unf med 7 still retargeted every frame.
inline bool ShouldDampWitnessRetargetOnUnfinishedCruise(bool moving,
                                                        int unfinished,
                                                        int thresh = 7)
{
  return moving && unfinished > thresh;
}

/// I13-A3: manual-idle rim witness — damp better_horiz hops (movement_speed=0
/// bypasses unfinished cruise damp; 150840 retarget thrash on autofly path).
inline bool ShouldDampWitnessRetargetOnRimIdleCruise(bool rim_witness_idle,
                                                     int witness_horiz)
{
  return rim_witness_idle && witness_horiz >= 0 && witness_horiz <= 4;
}

/// FP1: nh≤2 witness pin hold age (frames) before allowing capture retarget.
inline constexpr int RelightWitnessPinHoldFrames = 120;

/// FZ2.6-P0b: stalled ticket completion prefers mesh_drain over schedule.
inline bool ShouldPrioritizeMeshDrainForTicketedConsume(
    bool consume_mode, int mark_relit_schedule_n,
    int visible_black_stalled_n, int vb_thresh = 40,
    int visible_black_progress_n = 0, int dark_face_void_near_n = 0,
    bool moving = true)
{
  (void)vb_thresh;
  if (!consume_mode)
  {
    return false;
  }
  if (visible_black_stalled_n >= 1)
  {
    return true;
  }
  if (!moving && visible_black_progress_n > 0 && dark_face_void_near_n > 0)
  {
    return true;
  }
  return mark_relit_schedule_n > 0 && visible_black_stalled_n > 0;
}

/// FZ2.6-P0b: schedule boost only when drain path not sufficient.
inline bool ShouldPrioritizeMeshScheduleForTicketedConsume(
    bool consume_mode, int visible_black_focus_n,
    int visible_black_stalled_n, int mark_relit_schedule_n,
    int vb_no_ticket_n = 0, bool moving = true, int vb_thresh = 40)
{
  if (ShouldPrioritizeMeshDrainForTicketedConsume(
          consume_mode, mark_relit_schedule_n, visible_black_stalled_n,
          vb_thresh))
  {
    return false;
  }
  // I10-A1: stop drain schedule floor when VB debt without stalled tickets.
  if (!moving && visible_black_focus_n >= 25 &&
      (vb_no_ticket_n >= 1 || visible_black_stalled_n >= 1))
  {
    return consume_mode;
  }
  return consume_mode && visible_black_focus_n > vb_thresh &&
         visible_black_stalled_n > 0;
}

/// FZ2.6-Perf0 / FZ2.7-A: classify binding. Cap-stop wins over wall≈slice.
inline ApplyBinding ClassifyApplyBinding(int applied_n, int ready_at_start,
                                         bool stopped_by_time,
                                         bool stopped_by_cap, double unit_ms,
                                         double slice_ms, int earned_cap = 0)
{
  if (applied_n <= 0 && ready_at_start <= 0)
  {
    return ApplyBinding::QueueEmpty;
  }
  if ((earned_cap >= 2 && applied_n >= earned_cap) || stopped_by_cap)
  {
    return ApplyBinding::CountCap;
  }
  if (applied_n == 1 && unit_ms > slice_ms * 0.9)
  {
    return ApplyBinding::FatUnit;
  }
  if (stopped_by_time)
  {
    return ApplyBinding::TimeSlice;
  }
  return ApplyBinding::CountCap;
}

/// Era40: miss / SoftDefer-empty Relight pin covers LitDrawable ring (not only
/// near horiz<=2). Matches hide-until-lit publication radius.
inline int RelightMissPinMaxHoriz(int ring = kVisualStageLitDrawableHoriz)
{
  return ring;
}

// Deferred work must be retried across the full streaming focus (RD+1).
// Otherwise entry can wait forever on a visible column outside the fixed
// miss pin even after the FIFO has drained. Keep near priority independent.
inline int DeferredRelightServiceRadius(int focus_radius)
{
  return std::max(RelightMissPinMaxHoriz(), focus_radius);
}

/// P1: far FIFO overflow must not pop the pinned miss / PromoteRelightHold key.
inline bool ShouldProtectRelightFifoPinKey(int victim_cx, int victim_cz,
                                           bool pin_valid, int pin_cx,
                                           int pin_cz)
{
  return pin_valid && victim_cx == pin_cx && victim_cz == pin_cz;
}

/// FZ2.7: TrimFar LitDrawable=4 dropped in-view ocean (154945 fifo_drop 467).
inline int RelightFifoTrimProtectHoriz()
{
  return kVisualStageProtectHoriz;
}

inline bool ShouldProtectRelightFifoMissRim(int victim_cx, int victim_cz,
                                            bool pin_valid, int pin_cx,
                                            int pin_cz,
                                            int rim = RelightMissPinMaxHoriz())
{
  if (!pin_valid)
  {
    return false;
  }
  const int dx =
      victim_cx < pin_cx ? pin_cx - victim_cx : victim_cx - pin_cx;
  const int dz =
      victim_cz < pin_cz ? pin_cz - victim_cz : victim_cz - pin_cz;
  const int dist = dx > dz ? dx : dz;
  return dist <= rim;
}

inline bool ShouldProtectRelightFifoTrimVictim(
    int victim_cx, int victim_cz, bool pin_valid, int pin_cx, int pin_cz,
    bool focus_valid, int focus_cx, int focus_cz,
    int protect_horiz = RelightFifoTrimProtectHoriz())
{
  if (ShouldProtectRelightFifoPinKey(victim_cx, victim_cz, pin_valid, pin_cx,
                                     pin_cz))
  {
    return true;
  }
  if (ShouldProtectRelightFifoMissRim(victim_cx, victim_cz, pin_valid, pin_cx,
                                      pin_cz))
  {
    return true;
  }
  if (!focus_valid)
  {
    return false;
  }
  const int dx = victim_cx < focus_cx ? focus_cx - victim_cx : victim_cx - focus_cx;
  const int dz = victim_cz < focus_cz ? focus_cz - victim_cz : victim_cz - focus_cz;
  const int dist = dx > dz ? dx : dz;
  return dist <= protect_horiz;
}

/// P1: nh≤2 pin always lives in the priority deque (not far overflow).
inline bool ShouldForcePinColumnPriority(bool is_pin_key, int64_t miss_horiz,
                                         int witness_hold_n = 0)
{
  if (!is_pin_key || miss_horiz < 0)
  {
    return false;
  }
  // I10-B1: LitDrawable ring witness pin when hold active.
  if (witness_hold_n > 0 && miss_horiz <= RelightMissPinMaxHoriz())
  {
    return true;
  }
  return miss_horiz <= kVisualStageNearFovHoriz;
}

/// Cruise PL debt after ring clamp: Apply floor when pending_light≥16
/// (was >30 Enter thresh — left PL∈[16,30] undrained under prior-lit hold).
inline bool ShouldUseHighPlCruiseApplyFloor(bool moving,
                                            int pending_light_focus_n,
                                            int enter_pl_thresh = 16)
{
  return moving && pending_light_focus_n >= enter_pl_thresh;
}

/// Floor so Apply can keep pace with DynamicCaptureMovingBgCap (≤2).
inline int HighPlCruiseApplyFloorN()
{
  return 4;
}

/// FZ2.5-Perf1 / SRBR-P1: ticketed VB debt — focus black has repair tickets.
/// Soft no_ticket≤8: 112418 stand no_ticket≈6 with VB≈107 never entered
/// consume when gated on ==0 only.
inline bool ShouldConsumeTicketedVbDebt(int vb_no_ticket_n,
                                        int visible_black_focus_n,
                                        int visible_black_stalled_n,
                                        int vb_thresh = 40,
                                        int no_ticket_soft = 8)
{
  (void)visible_black_stalled_n;
  return vb_no_ticket_n <= no_ticket_soft &&
         visible_black_focus_n > vb_thresh;
}

/// SRBR-P1: stand ticketed VB + unlit≈PL — remesh/MarkRelit must not starve.
inline bool ShouldConsumeUnlitTicketedVbStand(bool moving,
                                              int visible_black_focus_n,
                                              int vb_no_ticket_n,
                                              int unlit_hidden_n,
                                              int pending_light_focus_n,
                                              int vb_thresh = 50,
                                              int no_ticket_soft = 8,
                                              int unlit_pl_floor = 20)
{
  if (moving || visible_black_focus_n < vb_thresh)
  {
    return false;
  }
  if (vb_no_ticket_n < 0 || vb_no_ticket_n > no_ticket_soft)
  {
    return false;
  }
  return unlit_hidden_n >= unlit_pl_floor &&
         pending_light_focus_n >= unlit_pl_floor;
}

/// FZ2.7-B1d: cruise/defer primary_only uses slim install (no orphan/seam).
inline bool ShouldUsePrimarySlimInstallPath(bool primary_only, bool enter_gate,
                                            bool enter_quiesce)
{
  return primary_only && !enter_gate && !enter_quiesce;
}

/// FZ2.7-B3: enter primary_only also uses slim install (no orphan seamed).
inline bool ShouldUseEnterSlimInstallPath(bool enter_gate, bool enter_quiesce,
                                          bool primary_only)
{
  return enter_gate && !enter_quiesce && primary_only;
}

/// FZ2.7-B1d: orphan ground MarkTerrain is expensive — skip on slim paths.
inline bool ShouldSkipMarkRelitOrphanGround(bool primary_only,
                                            bool consume_mode)
{
  return primary_only || consume_mode;
}

/// FZ2.7-B1e: FOV lit-debt scan only while enter gate is active.
inline bool ShouldCountEnterFovLitDebtForMarkRelit(bool enter_gate)
{
  return enter_gate;
}

/// FZ2.7-B1f: primary_only / slim — do not materialize neighbor bands.
inline bool ShouldFilterMarkRelitBandsToPrimary(bool primary_only_or_slim)
{
  return primary_only_or_slim;
}

/// FZ2.7-A: EMA on cap_unit so one fat frame does not flip throughput_mode.
inline double RelightSmoothCapUnitMs(double prev_ema, double sample,
                                     double alpha = 0.3)
{
  if (sample <= 0.1)
  {
    return prev_ema;
  }
  if (prev_ema <= 0.1)
  {
    return sample;
  }
  return alpha * sample + (1.0 - alpha) * prev_ema;
}

/// FZ2.7-B5: per-column cost for earned-cap math (light+install when both known).
inline double RelightApplyCapUnitMs(double last_unit_apply_ms,
                                    double last_light_unit_ms,
                                    double last_install_unit_ms)
{
  if (last_light_unit_ms > 0.1 && last_install_unit_ms > 0.1)
  {
    return last_light_unit_ms + last_install_unit_ms;
  }
  if (last_light_unit_ms > 0.1)
  {
    return last_light_unit_ms;
  }
  return last_unit_apply_ms;
}

/// GPU-sky noop unit is ~0.07ms — still cheap. 0.0 is unknown (no prior sample).
inline bool RelightApplyUnitIsCheap(double cap_unit_ms, double slice_ms = 16.0)
{
  return cap_unit_ms > 0.0 && cap_unit_ms <= slice_ms / 3.0;
}

inline bool RelightApplyUnitIsExpensive(double cap_unit_ms,
                                        double slice_ms = 16.0)
{
  return cap_unit_ms > slice_ms / 3.0;
}

/// FZ2.7-B2c: cruise slice wide enough for ≥2 cheap applies per drain.
/// FZ2.7-B2d: widen to cap_unit×3 (≤16ms moving) so min_cap=3 fits in slice.
inline double RelightThroughputSliceMs(double miss_reserved_ms, bool consume_mode,
                                       bool moving, bool throughput_mode,
                                       double cap_unit_ms,
                                       int ready_at_start = 0)
{
  double slice_ms = RelightConsumeSliceMs(miss_reserved_ms, consume_mode, moving);
  const bool cheap_cruise = RelightApplyUnitIsCheap(cap_unit_ms);
  // FZ2.7-P2: cheap completed queue — widen consume moving 8ms so Drain can
  // take min(ready,4). Still hard-capped at 16ms moving.
  if (throughput_mode && consume_mode && cheap_cruise && ready_at_start >= 2)
  {
    const double cruise_max = moving ? 16.0 : 20.0;
    slice_ms = std::min(cruise_max, std::max(slice_ms, 16.0));
    return slice_ms;
  }
  if (!throughput_mode || consume_mode)
  {
    return slice_ms;
  }
  slice_ms = std::max(slice_ms, 12.0);
  if (cap_unit_ms > 0.1)
  {
    slice_ms = std::max(slice_ms, cap_unit_ms * 3.0);
    const double cruise_max = moving ? 16.0 : 20.0;
    slice_ms = std::min(slice_ms, cruise_max);
  }
  return slice_ms;
}

/// FZ2.7-B2d: completed queue / fifo / PL depth — consumer should batch harder.
inline bool RelightThroughputHasBacklog(int ready_at_start, int fifo_n,
                                        int fifo_soft_cap, int pending_light_n)
{
  return ready_at_start >= 2 ||
         (fifo_soft_cap > 0 && fifo_n >= fifo_soft_cap / 2) ||
         pending_light_n > 30 ||
         (ready_at_start <= 1 && fifo_n >= 24);
}

/// FZ2.7-B2d: min applies before stop (apply_util≥0.15 ⇒ med≥3 when cheap+backlog).
/// G1: FullyDarkPendingRepair ≥20 restores the stalled-ticket floor after Note-PL
/// converted stall→repair (else cruise stays at apply_med=1 while VB≥40).

} // namespace cutum
