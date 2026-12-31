#pragma once

#include "World/Streaming/RelightFifoAdmissionPolicy.h"

namespace cutum
{
inline int CruiseRelightApplyBudget(bool moving, double last_apply_ms,
                                    int requested, bool fifo_pin_stable,
                                    bool near_pending_light = false,
                                    int last_apply_n = 0)
{
  if (requested <= 0)
  {
    return 0;
  }
  if (!moving)
  {
    return requested;
  }
  const double unit_ms =
      (last_apply_n > 0)
          ? (last_apply_ms / static_cast<double>(last_apply_n))
          : last_apply_ms;
  const bool unit_blow =
      unit_ms > 8.0 || (last_apply_n <= 1 && last_apply_ms > 8.0);
  if (unit_blow)
  {
    // Probe only while prior batch was near the 8ms edge (manual ~8.2).
    // Hot batches (>12) stay cap=1 so wall_fly does not explode.
    if (fifo_pin_stable && last_apply_n <= 1 && last_apply_ms <= 12.0)
    {
      const int probe = near_pending_light ? 3 : 2;
      return requested < probe ? requested : probe;
    }
    return 1;
  }
  int cap = 1;
  // Manual 093804: apply_ms med≈4.8 kept cap at 1–2 and PL stuck ~57.
  // With unit-cost, same thresholds apply to per-column ms.
  if (fifo_pin_stable && unit_ms >= 0.0 && unit_ms < 3.0)
  {
    cap = 6;
  }
  else if (fifo_pin_stable && unit_ms < 5.0)
  {
    cap = 4;
  }
  else if (fifo_pin_stable && unit_ms < 6.5)
  {
    cap = 3;
  }
  else if (fifo_pin_stable && unit_ms < 8.0)
  {
    cap = 2;
  }
  if (near_pending_light && fifo_pin_stable && unit_ms < 8.0)
  {
    cap = cap < 4 ? 4 : cap;
  }
  // FZ2.7-A: do not raise cruise budget to 3 when unit > slice/3 (16ms moving).
  constexpr double kCruiseSliceMs = 16.0;
  if (RelightApplyUnitIsCheap(unit_ms, kCruiseSliceMs))
  {
    cap = std::max(cap, 3);
  }
  return requested < cap ? requested : cap;
}

/// FZ2.7-P2: cruise budget may be 1 from fat FullRelight; Drain still takes
/// min(ready,4) when light+install cap_unit is cheap vs 16ms.
inline int ClampCruiseDrainToReadyCheap(int cruise_budget, int ready_n,
                                        double cap_unit_ms,
                                        double cruise_slice_ms = 16.0)
{
  if (cruise_budget < 0)
  {
    cruise_budget = 0;
  }
  if (ready_n < 2)
  {
    return cruise_budget;
  }
  if (RelightApplyUnitIsExpensive(cap_unit_ms, cruise_slice_ms))
  {
    return cruise_budget;
  }
  const int want = ready_n < 4 ? ready_n : 4;
  return cruise_budget > want ? cruise_budget : want;
}

/// P3: skip heavy apply side-effects when prior per-column apply blew SLA.
inline bool ShouldDeferHeavyApplySideEffects(double last_apply_ms,
                                             int last_apply_n = 0)
{
  const double unit_ms =
      (last_apply_n > 0)
          ? (last_apply_ms / static_cast<double>(last_apply_n))
          : last_apply_ms;
  return unit_ms > 8.0 || (last_apply_n <= 1 && last_apply_ms > 8.0);
}

/// Era40: force FIFO Enqueue for FOV miss even when Keys/FIFO ghost-empty.
inline bool ShouldForceMissColumnFifoEnqueue(bool miss_or_visual_hole,
                                             bool pending_or_void_or_undrawn,
                                             bool already_in_fifo,
                                             int miss_stuck_sec = 0)
{
  if (miss_stuck_sec >= 10)
  {
    return !already_in_fifo;
  }
  if (!miss_or_visual_hole || !pending_or_void_or_undrawn)
  {
    return false;
  }
  return !already_in_fifo;
}

/// P2: unsplit finalize (`finalize_gate=true`) only for near-FOV witness
/// (nh≤2 default). FP-B1: pass ring=kVisualStageLitDrawableHoriz for nh≤4 cruise.
inline bool ShouldPreferMissFinalizeBand(int64_t miss_horiz,
                                         int ring = kVisualStageNearFovHoriz)
{
  return miss_horiz >= 0 && miss_horiz <= ring;
}

/// ColdPL-1A: under high PL, finalize focus-ring Capture (no partial Y-band).
inline bool ShouldFinalizeRelightUnderPlPressure(int pending_light_focus_n,
                                                 int64_t horiz_dist,
                                                 int focus_radius,
                                                 int pl_thresh = 24)
{
  return pending_light_focus_n > pl_thresh && horiz_dist >= 0 &&
         horiz_dist <= focus_radius;
}

/// FlickerZero V2: finalize Capture on lit ring when VB orphans backlog.
inline bool ShouldFinalizeRelightUnderVbPressure(
    int visible_black_no_ticket_n, int64_t horiz_dist,
    int ring = kVisualStageLitDrawableHoriz, int no_ticket_thresh = 8)
{
  return visible_black_no_ticket_n > no_ticket_thresh && horiz_dist >= 0 &&
         horiz_dist <= ring;
}

/// FlickerZero V4: do not defer lit-ring FullyDark remesh (clears VB debt).
inline bool ShouldSkipDeferRemeshForLitRingFullyDark(
    int64_t horiz, bool fully_dark, int ring = kVisualStageLitDrawableHoriz)
{
  return fully_dark && horiz >= 0 && horiz <= ring;
}

/// G1: under StarveRemeshForHoles, keep remesh that still clears VB.
/// Matching-rev FullyDark was pruned as non-stale (195525: remesh_starve↑,
/// repair~57, gpu_kick~0) while holes pressure protected FirstMesh only.
inline bool ShouldKeepRemeshUnderHoleStarve(int64_t horiz, int keep_horiz,
                                           int lit_horiz, bool stale_dark,
                                           bool fully_dark)
{
  if (horiz < 0)
  {
    return false;
  }
  if (horiz <= keep_horiz)
  {
    return true;
  }
  return horiz <= lit_horiz && (stale_dark || fully_dark);
}

/// FZ2-R1: skip defer only under active VB heal pressure (enter or no_ticket).
inline bool ShouldSkipDeferRemeshUnderVbHealPressure(
    int64_t horiz, bool fully_dark, bool enter_fov_lit, int vb_no_ticket_n,
    int ring = kVisualStageLitDrawableHoriz, int no_ticket_thresh = 8,
    int visible_black_focus_n = 0, int vb_focus_stable_frames = 0)
{
  if (!fully_dark || horiz < 0 || horiz > ring)
  {
    return false;
  }
  // FZ2.2-C3b/O3 / FZ2.3-C3a / FZ2.4-P0c: steady VB debt — force schedule.
  if (!enter_fov_lit && visible_black_focus_n > 30 &&
      vb_focus_stable_frames >= 2)
  {
    return true;
  }
  return enter_fov_lit || vb_no_ticket_n > no_ticket_thresh;
}

/// A40: blanket plateau suppress removed — it froze Note while VB>0 without a
/// terminal Relight outcome (black forever). True duplicates are already
/// filtered by TryNote (IsPendingLight / InFlight). Args retained for call-site
/// ABI + unit regress that suppress must stay OFF.
inline bool ShouldSuppressPendingLightNote(
    int vb_no_ticket_n, int pending_light_focus_n, int visible_black_focus_n,
    int pl_thresh = 15, int vb_thresh = 40)
{
  (void)vb_no_ticket_n;
  (void)pending_light_focus_n;
  (void)visible_black_focus_n;
  (void)pl_thresh;
  (void)vb_thresh;
  return false;
}

/// FZ2-R1: PL leave-in RemoveAt carve-out — only under VB heal pressure.
inline bool ShouldRemoveAtRemeshDespitePlPressure(
    int64_t horiz, bool fully_dark, bool enter_fov_lit, int vb_no_ticket_n,
    int ring = kVisualStageLitDrawableHoriz, int no_ticket_thresh = 8,
    int visible_black_focus_n = 0, int vb_focus_stable_frames = 0)
{
  return ShouldSkipDeferRemeshUnderVbHealPressure(
      horiz, fully_dark, enter_fov_lit, vb_no_ticket_n, ring, no_ticket_thresh,
      visible_black_focus_n, vb_focus_stable_frames);
}

/// FZ2-R4 / FZ2.1-B4: finalize Capture on lit ring when VB steady debt.
inline bool ShouldFinalizeRelightUnderVbSteadyPressure(
    int visible_black_focus_n, int pending_light_focus_n, int64_t horiz_dist,
    int vb_thresh = 25, int pl_thresh = 10,
    int ring = kVisualStageLitDrawableHoriz)
{
  return visible_black_focus_n > vb_thresh &&
         pending_light_focus_n > pl_thresh && horiz_dist >= 0 &&
         horiz_dist <= ring;
}

/// ColdPL-1B: remesh ownership leave-in when PL backlog is high.
inline bool ShouldLeaveInDirtyUnderPlPressure(int pending_light_focus_n,
                                              int pl_thresh = 30)
{
  return pending_light_focus_n > pl_thresh;
}

/// ColdPL-1B: do not defer MarkRelit side-effects while PL is elevated.
inline bool ShouldSkipDeferHeavyApplyUnderPl(int pending_light_focus_n,
                                             int pl_thresh = 30)
{
  return pending_light_focus_n > pl_thresh;
}

/// Hold nh≤2 witness until MarkRelit or greedy appears — pending OR missing.
/// 215411: miss was often cy=2 without pending on that key, so hold never armed.
/// FZ2.7-P12 C4: SoftDefer empty stuck extends hold to LitDrawable (nh≤4).
inline bool ShouldHoldPinnedRelightWitness(int64_t pinned_horiz,
                                          bool pinned_still_pending,
                                          bool pinned_still_missing = false,
                                          bool empty_stuck = false)
{
  const int max_h =
      empty_stuck ? kVisualStageLitDrawableHoriz : kVisualStageNearFovHoriz;
  if (pinned_horiz < 0 || pinned_horiz > max_h)
  {
    return false;
  }
  return pinned_still_pending || pinned_still_missing;
}

/// Overlay on Era27 SoftDefer retarget: nh≤2 pending hold wins over pin_T /
/// better_horiz hop (`softdefer_witness_retarget` 0→192 on 195810).
inline bool ShouldRetargetRelightWitness(bool era27_retarget,
                                         bool hold_nh2_pending)
{
  if (hold_nh2_pending)
  {
    return false;
  }
  return era27_retarget;
}

/// FP-D3: hard-block Site B Capture retarget while witness pin is active.
/// miss_horiz_zero_no_drawable: underfeet undrawn miss may retarget to heal.
/// Miss Ownership SLA P1: hard expire no longer unblocks pinned_still
/// (pin-until-drawable; PreferKick without hop).
inline bool ShouldBlockWitnessCaptureRetarget(bool capture_pin_valid,
                                              bool pinned_still,
                                              bool hold_witness_pin,
                                              bool miss_horiz_zero_no_drawable =
                                                  false,
                                              bool fifo_drop_last_frame =
                                                  false,
                                              int pin_age_frames = 0,
                                              int hard_expire_frames = 48)
{
  (void)pin_age_frames;
  (void)hard_expire_frames;
  if (miss_horiz_zero_no_drawable)
  {
    return false;
  }
  // I10-B3: block retarget after FIFO trim dropped rim witness work.
  if (fifo_drop_last_frame)
  {
    return true;
  }
  return capture_pin_valid && (hold_witness_pin || pinned_still);
}

/// FP-E0: consume ticketed VB when debt is high (invert B3 gate).
inline bool ShouldConsumeTicketedVbDebtHigh(int vb_no_ticket_n,
                                            int visible_black_focus_n,
                                            int vb_thresh = 40,
                                            int no_ticket_high = 10)
{
  return visible_black_focus_n > vb_thresh &&
         vb_no_ticket_n >= no_ticket_high;
}

/// FP-E0 unified: low-nt OR high-nt consume (wire all Persistence/Emerge paths).
/// I8-D2: stop-phase VB drain — lower floor when standing with VB plateau.
inline bool ShouldConsumeTicketedVbStopDrain(bool moving,
                                              int visible_black_focus_n,
                                              int vb_no_ticket_n,
                                              int vb_stalled_n = 0,
                                              int focus_floor = 25)
{
  const int floor =
      vb_no_ticket_n >= 5 ? std::min(focus_floor, 15) : focus_floor;
  return !moving && visible_black_focus_n >= floor &&
         (vb_no_ticket_n >= 1 || vb_stalled_n >= 1 ||
          visible_black_focus_n >= 40);
}

inline bool IsTicketedVbConsumeMode(int vb_no_ticket_n,
                                    int visible_black_focus_n,
                                    int vb_stalled_n = 0,
                                    bool moving = true,
                                    int pending_light_focus_n = 0)
{
  return ShouldConsumeTicketedVbDebt(vb_no_ticket_n, visible_black_focus_n,
                                     vb_stalled_n) ||
         ShouldConsumeTicketedVbDebtHigh(vb_no_ticket_n, visible_black_focus_n) ||
         ShouldConsumeTicketedVbStopDrain(moving, visible_black_focus_n,
                                          vb_no_ticket_n, vb_stalled_n) ||
         ShouldConsumeTicketedVbStalledCruise(moving, vb_stalled_n,
                                              pending_light_focus_n,
                                              visible_black_focus_n);
}

/// Phase 5.7R3: latch Relight while moving only for underfeet miss + fifo
/// backpressure. Hinterland sticky latch alone must not flood RelightThenMesh.
inline bool ShouldAllowLatchRelightMoving(bool latch_debt, bool moving,
                                          bool focus_missing, int64_t miss_horiz,
                                          int relight_fifo_n,
                                          int fifo_backpressure = 16)
{
  return latch_debt && moving && focus_missing && miss_horiz >= 0 &&
         miss_horiz <= 1 && relight_fifo_n < fifo_backpressure;
}

/// Phase 5.7R5: under BP, admit only underfeet/near-miss columns (nh≤1).
/// Existing fifo keys may still Promote; this gates *new* enqueues.
inline bool ShouldAdmitRelightFifoEnqueue(int relight_fifo_n,
                                          int64_t horiz_from_focus,
                                          int fifo_backpressure = 16)
{
  if (!RelightFifoBackpressured(relight_fifo_n, fifo_backpressure))
  {
    return true;
  }
  return horiz_from_focus >= 0 && horiz_from_focus <= 1;
}

/// Phase 5.7R6: when fifo drained, force focus lit-completion (not rim Relight).
inline bool ShouldCarveFocusLitCompletion(int relight_fifo_n,
                                          bool focus_missing,
                                          int64_t miss_horiz,
                                          bool pending_light_near,
                                          int fifo_backpressure = 16)
{
  if (RelightFifoBackpressured(relight_fifo_n, fifo_backpressure))
  {
    return false; // KEEP Cut A: under BP only nh≤1 admit path
  }
  if (!focus_missing && !pending_light_near)
  {
    return false;
  }
  return miss_horiz < 0 || miss_horiz <= 4;
}

/// Phase 5.7R4: SoftDefer / lit-pending Relight — fifo blocks ALL; no
/// vb_consume / !latch unconditional bypass (123314 irony).
inline bool ShouldEnqueueLatchSideRelight(bool latch_debt, bool moving,
                                          bool focus_missing, int64_t miss_horiz,
                                          int relight_fifo_n, bool vb_consume,
                                          int fifo_backpressure = 16)
{
  if (RelightFifoBackpressured(relight_fifo_n, fifo_backpressure))
  {
    return false;
  }
  if (vb_consume)
  {
    // Focus-only path is ColumnFlow; SoftDefer may enqueue one column.
    return true;
  }
  if (!latch_debt)
  {
    if (!moving)
    {
      return true;
    }
    // Moving without latch: underfeet miss only (not hinterland flood).
    return focus_missing && miss_horiz >= 0 && miss_horiz <= 1;
  }
  if (!moving)
  {
    return true;
  }
  return ShouldAllowLatchRelightMoving(latch_debt, moving, focus_missing,
                                       miss_horiz, relight_fifo_n,
                                       fifo_backpressure);
}

/// I18-P2: release witness pin when miss schedule is stuck on stand only.
inline bool ShouldKickMissWitnessPin(int miss_stuck_run_frames,
                                     int schedule_ok_n, int pin_age,
                                     bool moving,
                                     int kick_frames = 180,
                                     int min_pin_age = 120)
{
  if (moving)
  {
    return false;
  }
  return miss_stuck_run_frames >= kick_frames && schedule_ok_n < 2 &&
         pin_age >= min_pin_age;
}

/// R3.4: kick witness pin when Meshing stage exceeds SLA (moving or stand).
inline bool ShouldKickMissWitnessOnMeshingSla(ColumnJobStage stage,
                                              int miss_witness_age_frames,
                                              int meshing_sla_frames = 3600)
{
  return stage == ColumnJobStage::Meshing &&
         miss_witness_age_frames >= meshing_sla_frames;
}

/// FP-A3: extend witness hold past RelightWitnessPinHoldFrames while pinned_still.
/// Miss Ownership SLA P1: pinned_still holds past hard expire (pin-until-drawable).
/// miss_witness_kick remains the escape hatch.
inline bool ShouldExtendWitnessPinHold(int pin_age, bool pinned_still,
                                       int hold_frames =
                                           RelightWitnessPinHoldFrames,
                                       int64_t miss_horiz = 99,
                                       bool vb_no_ticket_rising = false,
                                       bool miss_witness_kick = false,
                                       int hard_expire_frames = 48)
{
  (void)hard_expire_frames;
  if (miss_witness_kick)
  {
    return false;
  }
  if (pinned_still)
  {
    return true;
  }
  // I10-B3: rim miss witness stickiness while VB no_ticket debt rises.
  if (miss_horiz >= 0 && miss_horiz <= 4 && vb_no_ticket_rising)
  {
    return pin_age < std::max(hold_frames, 48);
  }
  return pin_age < hold_frames;
}

/// P3: FirstMeshQ head = underfeet or the just-relit column within its bounded
/// approach horizon (not a quota bump).
inline bool ShouldFirstMeshSortBoost(
    int64_t horiz, bool just_relit_column,
    int max_horiz = kVisualStageNearFovHoriz)
{
  if (horiz == 0)
  {
    return true;
  }
  return just_relit_column && horiz >= 0 && horiz <= max_horiz;
}

/// F3b: skip terrain relight FIFO when column is lit-settled and surface has
/// no FullyDark drawable faces in the requested band.
inline bool ShouldSkipNoOpTerrainRelightEnqueue(bool pending_light_before_mesh,
                                                bool column_lit_ready,
                                                bool surface_band_needs_relight)
{
  if (pending_light_before_mesh || !column_lit_ready)
  {
    return false;
  }
  return !surface_band_needs_relight;
}

/// F3d: under FIFO pressure, defer relight enqueue outside LitDrawable pin ring.
inline bool ShouldDeferFarRelightEnqueueOnFifoPressure(int64_t horiz_from_focus,
                                                       int64_t pin_horiz, int fifo_n,
                                                       int soft_cap,
                                                       float fifo_admit_frac)
{
  if (soft_cap <= 0 || horiz_from_focus <= pin_horiz)
  {
    return false;
  }
  const int thresh = static_cast<int>(
      static_cast<float>(soft_cap) * std::max(0.1f, fifo_admit_frac));
  return fifo_n >= thresh;
}

/// Era40: FIFO full under FOV miss but no apply/inflight progress ⇒ raise Capture.
/// Do not use RelightCompletedN (ring occupancy) — Apply drains it same frame.
inline bool ShouldBoostRelightDrainUnderFifoMissStarve(int fifo_n, int soft_cap,
                                                       int async_inflight,
                                                       bool miss_or_visual_hole,
                                                       double relight_apply_ms_prev)
{
  if (!miss_or_visual_hole || soft_cap <= 0 || fifo_n < soft_cap)
  {
    return false;
  }
  if (async_inflight > 0)
  {
    return false;
  }
  return relight_apply_ms_prev < 0.5;
}

/// Cruise wall P4: Red + fifo≥frac*cap + holes + focus light debt → Capture/trim SLA.
inline bool ShouldCruiseRedFifoLightDrain(int stream_pressure, int fifo_n,
                                          int soft_cap, float fifo_frac,
                                          bool holes_or_miss,
                                          int pending_light_focus)
{
  if (stream_pressure < 2 || !holes_or_miss || pending_light_focus <= 0 ||
      soft_cap <= 0)
  {
    return false;
  }
  const int thresh = static_cast<int>(
      static_cast<float>(soft_cap) * std::max(0.1f, fifo_frac));
  return fifo_n >= thresh;
}

/// P11: second aggressive trim while Completed empty drops needed fifo work.
inline bool ShouldCruiseRedFifoSecondTrim(int stream_pressure, int fifo_n,
                                          int soft_cap, float fifo_frac,
                                          bool holes_or_miss,
                                          int pending_light_focus,
                                          int completed_n,
                                          int markrelit_chain_progress_frames = 0,
                                          bool consume_mode = false,
                                          int vb_no_ticket_n = 0,
                                          int vb_focus_n = 0)
{
  // I15-A3: protect tickets while chain progresses or VB consume drains.
  if (markrelit_chain_progress_frames > 0)
  {
    return false;
  }
  if (consume_mode && (vb_no_ticket_n > 0 || vb_focus_n >= 25))
  {
    return false;
  }
  // I10-B2: consumer-starved trim when fifo full and no apply throughput.
  if (completed_n <= 0)
  {
    return fifo_n >= 90 &&
           ShouldCruiseRedFifoLightDrain(stream_pressure, fifo_n, soft_cap,
                                         fifo_frac, holes_or_miss,
                                         pending_light_focus);
  }
  return ShouldCruiseRedFifoLightDrain(stream_pressure, fifo_n, soft_cap,
                                       fifo_frac, holes_or_miss,
                                       pending_light_focus);
}

/// Era40 P3: analyze soft-fail when FIFO stuck + dropped churn + no apply.
inline bool RelightFifoStuckSoftFail(int fifo_med, int soft_cap,
                                     double relight_apply_ms_med,
                                     int fifo_dropped_delta,
                                     bool miss_end_or_stuck)
{
  if (!miss_end_or_stuck || soft_cap <= 0)
  {
    return false;
  }
  return fifo_med >= soft_cap - 1 && relight_apply_ms_med < 0.5 &&
         fifo_dropped_delta > 0;
}


} // namespace cutum
