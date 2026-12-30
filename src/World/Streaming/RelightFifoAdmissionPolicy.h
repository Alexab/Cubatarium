#pragma once

#include "World/Streaming/RelightFifoCorePolicy.h"

namespace cutum
{
inline int RelightThroughputMinApplyCap(
    bool throughput_mode, double cap_unit_ms, double slice_ms,
    int visible_black_stalled_n, int ready_at_start, int fifo_n,
    int fifo_soft_cap, int pending_light_n, bool consume_mode = false,
    bool moving = true, int visible_black_fully_dark_repair_n = 0)
{
  if (!throughput_mode)
  {
    return 1;
  }
  if (visible_black_stalled_n > 0 || visible_black_fully_dark_repair_n >= 20)
  {
    return 3;
  }
  const bool cheap = RelightApplyUnitIsCheap(cap_unit_ms, slice_ms);
  if (cheap && RelightThroughputHasBacklog(ready_at_start, fifo_n, fifo_soft_cap,
                                           pending_light_n))
  {
    return consume_mode && !moving ? 4 : 3;
  }
  if (consume_mode && !moving)
  {
    return 4;
  }
  return 2;
}

/// FZ2.7-B2b: throughput_mode = consume OR primary_only defer.
/// FZ2.7-B2d: backlog uses shared RelightThroughputHasBacklog helper.
inline bool ShouldUseThroughputApplyCap(
    bool consume_mode, bool defer_side, bool enter_pass, double slice_ms,
    double last_unit_apply_ms, double last_light_unit_ms,
    double last_install_unit_ms, int ready_at_start, int fifo_n,
    int fifo_soft_cap, int pending_light_focus_n, int pending_light_n)
{
  if (enter_pass)
  {
    return false;
  }
  if (consume_mode || defer_side)
  {
    return true;
  }
  const double cap_unit =
      RelightApplyCapUnitMs(last_unit_apply_ms, last_light_unit_ms,
                            last_install_unit_ms);
  if (cap_unit > 0.1 && cap_unit <= slice_ms * 0.5)
  {
    return true;
  }
  if (ready_at_start >= 2)
  {
    return true;
  }
  if (RelightThroughputHasBacklog(ready_at_start, fifo_n, fifo_soft_cap,
                                  pending_light_n))
  {
    return true;
  }
  if (pending_light_focus_n > 24)
  {
    return true;
  }
  return false;
}

/// FZ2.7-B2b: throughput_mode = consume OR primary_only defer.
/// FZ2.7-B2d: min_cap=3 when cheap unit + consumer backlog.
inline int EarnedRelightApplyCap(int drain_budget, double slice_ms,
                                 double /*elapsed_ms*/,
                                 double last_unit_apply_ms, bool throughput_mode,
                                 int visible_black_stalled_n = 0,
                                 double last_light_unit_ms = 0.0,
                                 double last_install_unit_ms = 0.0,
                                 int ready_at_start = 0, int fifo_n = 0,
                                 int fifo_soft_cap = 0, int pending_light_n = 0,
                                 bool consume_mode = false, bool moving = true,
                                 int visible_black_fully_dark_repair_n = 0)
{
  if (!throughput_mode)
  {
    return drain_budget;
  }
  const double cap_unit = RelightApplyCapUnitMs(
      last_unit_apply_ms, last_light_unit_ms, last_install_unit_ms);
  const int min_cap = RelightThroughputMinApplyCap(
      throughput_mode, cap_unit, slice_ms, visible_black_stalled_n,
      ready_at_start, fifo_n, fifo_soft_cap, pending_light_n, consume_mode,
      moving, visible_black_fully_dark_repair_n);
  const int time_cap =
      (cap_unit > 0.1)
          ? std::max(1, static_cast<int>(slice_ms / cap_unit))
          : min_cap;
  // FZ2.7-A: time_cap wins — do not force min_cap when the slice cannot fit it.
  int earned = (time_cap < min_cap) ? time_cap : std::max(min_cap, time_cap);
  // FZ2.7-P2: cheap light+install + ready queue → Drain min(ready,4) without
  // restoring min_cap=3 over a fat time_cap.
  const bool cheap_16 = cap_unit > 0.1 && cap_unit <= 16.0 / 3.0;
  if (cheap_16 && ready_at_start >= 2)
  {
    const int time_cap_16 =
        std::max(1, static_cast<int>(16.0 / cap_unit));
    const int ready_n = ready_at_start < 4 ? ready_at_start : 4;
    const int boost = time_cap_16 < ready_n ? time_cap_16 : ready_n;
    if (boost > earned)
    {
      earned = boost;
    }
  }
  return std::min(drain_budget, earned);
}

/// RateMatch R0: stop Apply slice after ≥1 column when wall ≥ MissReservedMs.
/// FZ2.5-Perf1 consume: stop at earned cap OR slice_ms (not 1@8ms when cheap).
/// Enter FOV lit pass is exempt (full Enter budget).
/// FZ2.7-B2b: throughput_mode covers primary_only defer as well as consume.
inline bool ShouldStopRelightApplySlice(double elapsed_ms, int applied_n,
                                        double slice_ms, bool enter_pass,
                                        bool throughput_mode = false,
                                        int earned_cap = 0,
                                        double last_unit_apply_ms = 0.0,
                                        int visible_black_stalled_n = 0,
                                        double last_light_unit_ms = 0.0,
                                        double last_install_unit_ms = 0.0,
                                        int ready_at_start = 0, int fifo_n = 0,
                                        int fifo_soft_cap = 0,
                                        int pending_light_n = 0)
{
  if (enter_pass || applied_n < 1)
  {
    return false;
  }
  const double cap_unit = RelightApplyCapUnitMs(
      last_unit_apply_ms, last_light_unit_ms, last_install_unit_ms);
  if (throughput_mode)
  {
    const int min_cap = RelightThroughputMinApplyCap(
        throughput_mode, cap_unit, slice_ms, visible_black_stalled_n,
        ready_at_start, fifo_n, fifo_soft_cap, pending_light_n);
    const int cap =
        earned_cap > 0
            ? earned_cap
            : EarnedRelightApplyCap(
                  applied_n + 1, slice_ms, elapsed_ms, last_unit_apply_ms, true,
                  visible_black_stalled_n, last_light_unit_ms,
                  last_install_unit_ms, ready_at_start, fifo_n, fifo_soft_cap,
                  pending_light_n);
    if (applied_n >= cap)
    {
      return true;
    }
    if (cap_unit > 0.1)
    {
      const int time_cap =
          std::max(1, static_cast<int>(slice_ms / cap_unit));
      if (time_cap >= 2 && applied_n >= time_cap)
      {
        return true;
      }
      (void)min_cap;
      return false;
    }
    return elapsed_ms >= slice_ms;
  }
  return elapsed_ms >= slice_ms;
}

/// FZ2.7-P1: GPU-sky / packed noop must still MarkRelit when repair is owed.
inline bool ShouldForceMarkRelitOnUnchangedLight(
    bool consume_mode, int visible_black_focus_n, bool has_repair_ticket,
    bool fully_dark, int64_t horiz, int vb_thresh = 40)
{
  if (consume_mode)
  {
    return true;
  }
  if (visible_black_focus_n > vb_thresh)
  {
    return true;
  }
  if (has_repair_ticket)
  {
    return true;
  }
  if (fully_dark && horiz >= 0 && horiz <= kVisualStageLitDrawableHoriz)
  {
    return true;
  }
  return false;
}

/// FZ2.5-P0b / N04 H3: stalled RelightThenMesh on FullyDark lit ring —
/// force MarkRelit when ticket still owed **or** GPU/dark still_stale after
/// drain. Do not force all equal-rev FullyDark consume (LegalDark caves).
/// SoT 115048: ticketed FullyDark forces even outside consume_mode (stop
/// plateau repair=42 with force_stale≡0 while MarkRelit still invoked).
inline bool ShouldForceMarkRelitForTicketedStale(
    bool consume_mode, bool has_repair_ticket, bool fully_dark,
    bool still_stale, int64_t horiz,
    int ring = kVisualStageLitDrawableHoriz)
{
  if (!fully_dark || horiz < 0 || horiz > ring)
  {
    return false;
  }
  if (has_repair_ticket)
  {
    return true;
  }
  return consume_mode && still_stale;
}

/// PreferKick when FD+drawable have pending GPU/RAA **and** real publish
/// progress (v3 / dd7871ab black-clean). Progress = Dirty admit / lit publish,
/// not PreferKick alone (v4 chicken-egg regress).
inline bool ShouldPreferKickOverRemeshDirtyOnTicketedFullyDark(
    bool /*force_stale_ticket*/, bool fully_dark, bool has_drawable,
    bool pending_gpu_or_raa, bool has_publish_progress = false)
{
  return fully_dark && has_drawable && pending_gpu_or_raa &&
         has_publish_progress;
}

/// NeedRelight ∧ PreferKick without progress for N frames → force Dirty once.
inline bool ShouldForceDirtyAfterPreferKickStall(bool fully_dark_drawable,
                                                 bool pending_gpu_or_raa,
                                                 bool has_publish_progress,
                                                 int stall_frames,
                                                 int stall_limit = 8)
{
  if (!fully_dark_drawable || !pending_gpu_or_raa || has_publish_progress)
  {
    return false;
  }
  return stall_frames >= stall_limit;
}

/// Sysreset v5: Dirty bit set but no GPU pending after stall → re-ForceDirty
/// (escape stall-only path that left PreferKick≡0 / blacks).
inline bool ShouldForceDirtyWhenStuckDirtyNoPending(bool fully_dark_drawable,
                                                    bool is_dirty,
                                                    bool pending_gpu_or_raa,
                                                    int stall_frames,
                                                    int stall_limit = 8)
{
  return fully_dark_drawable && is_dirty && !pending_gpu_or_raa &&
         stall_frames >= stall_limit;
}

/// N04 T2: remesh ticketed FullyDark when Flow ticket exists but ColumnHasRepairProgress
/// is false (SoftDefer≠progress). Cap at call site; MarkDirty not Priority.
inline bool ShouldRemeshTicketedFullyDarkStalled(bool has_repair_ticket,
                                                bool has_repair_progress,
                                                bool fully_dark_drawable,
                                                int64_t horiz,
                                                int ring =
                                                    kVisualStageLitDrawableHoriz)
{
  return has_repair_ticket && !has_repair_progress && fully_dark_drawable &&
         horiz >= 0 && horiz <= ring;
}

/// SoT 141300: FullyDark drawable with sky already in chunk field — Note+FIFO
/// alone left MarkRelit≡0 / fifo≡0 on stand (repair=37 stall=15). Remesh with
/// sky present can bake lit faces without waiting for a dead Capture cycle.
/// Without sky, keep Note-only (light=0 remesh SoftDefer-rejects).
inline bool ShouldRemeshFullyDarkWhenSkyPresent(bool fully_dark, bool any_sky)
{
  return fully_dark && any_sky;
}

/// A23 LightConverge: focus FullyDark heal bifurcate — remesh only when the
/// bake can read a non-zero / stale field (sky band or stale-dark faces).
/// Equal-rev remesh without Invalidate is a CaptureStore no-op.
inline bool ShouldHealFullyDarkWithRemesh(bool any_sky, bool stale_dark_faces)
{
  return any_sky || stale_dark_faces;
}

/// A23: void / no-sky FullyDark without stale-dark faces — Relight owns heal;
/// Dirty is forbidden (SoftDefer rejects light=0 remesh).
inline bool ShouldHealFullyDarkWithRelightOnly(bool fully_dark, bool any_sky,
                                              bool stale_dark_faces)
{
  return fully_dark && !any_sky && !stale_dark_faces;
}

/// A24 R1: never drop pending FullyDark mesh to "prefer holes over blacks".
/// D2 keeps PendingLight while FD → RemoveChunk fired more often (manual
/// 155529 near_focus_holes 12/20). Keep greedy/GPU; heal via Relight/Dirty.
inline bool ShouldDropPendingFullyDarkMesh(bool /*pending*/,
                                           bool /*fully_dark*/,
                                           bool /*had_live_gpu*/)
{
  return false;
}

/// A24 R3: narrow equal-rev PL+FD force — not every MarkRelit (A22 flood),
/// only after cooldown while still FullyDark on focus lit ring.
inline bool ShouldCooldownForceEqualRevPendingFullyDark(
    bool pending_light, bool any_fully_dark, bool any_light_rev_ahead,
    int64_t focus_horiz, int frames_since_last_force, int cooldown_frames = 45,
    int ring = kVisualStageLitDrawableHoriz)
{
  if (!pending_light || !any_fully_dark || any_light_rev_ahead)
  {
    return false;
  }
  if (focus_horiz < 0 || focus_horiz > ring)
  {
    return false;
  }
  if (cooldown_frames < 1)
  {
    cooldown_frames = 1;
  }
  return frames_since_last_force >= cooldown_frames;
}

/// S0: Apply drain count = min(budget, ready). Budget ≤0 → 0.
inline int ClampRelightDrainN(int budget, int ready_n)
{
  if (budget <= 0 || ready_n <= 0)
  {
    return 0;
  }
  return budget < ready_n ? budget : ready_n;
}

/// Admit Capture iff pipeline depth below Apply capacity (not worker max alone).
inline bool ShouldAdmitRelightCapture(int completed_n, int inflight_n,
                                      int depth_cap)
{
  if (depth_cap <= 0)
  {
    return true;
  }
  return (completed_n + inflight_n) < depth_cap;
}

/// FZ2.7-C: Capture pipeline depth from earned apply, not apply_n_prev+1.
/// Manual 141417: consume earned(budget=2) stayed 2 → completed med 0, fifo 55.
inline int RelightCapturePipelineDepthCap(
    int apply_n_prev, int max_inflight, double slice_ms, double last_unit_ms,
    double last_light_unit_ms, double last_install_unit_ms, int ready_n,
    int fifo_n, int fifo_soft_cap, int pending_light_n, bool consume_mode)
{
  const int base = std::max(1, apply_n_prev) + 1;
  const double cap_unit = RelightApplyCapUnitMs(
      last_unit_ms, last_light_unit_ms, last_install_unit_ms);
  const bool cheap = RelightApplyUnitIsCheap(cap_unit, slice_ms);
  const bool backlog = RelightThroughputHasBacklog(
      ready_n, fifo_n, fifo_soft_cap, pending_light_n);
  int cap = base;
  if (cheap && (consume_mode || backlog))
  {
    const int earned = EarnedRelightApplyCap(
        /*drain_budget=*/8, slice_ms, 0.0, last_unit_ms, true, 0,
        last_light_unit_ms, last_install_unit_ms, ready_n, fifo_n,
        fifo_soft_cap, pending_light_n);
    cap = std::max(base, std::min(6, earned));
  }
  // FZ2.7-P7: fifo piled, ready empty — refill even if prior unit unknown (0).
  if (!RelightApplyUnitIsExpensive(cap_unit, slice_ms) && fifo_n >= 50 &&
      ready_n <= 1)
  {
    cap = std::max(cap, 4);
  }
  // I15-A1: consume_mode earns +2 depth (not blanket producer floor).
  if (consume_mode)
  {
    cap = std::max(cap, std::min(base + 2, 6));
  }
  if (max_inflight > 0)
  {
    cap = std::min(max_inflight, cap);
  }
  return std::max(1, cap);
}

/// FZ2.7: fifo starve after Apply must not clamp Capture to 1 (154945 completed=0).
/// FZ2.7-P10: completed==0 means no consumer progress — inflight alone must not
/// block the refill floor (workers busy ≠ Completed fed).
inline int RelightCaptureBgFloorForFifoStarve(int bg_cap, int fifo_n,
                                              int fifo_soft_cap, int completed_n,
                                              int inflight_n, double cap_unit_ms)
{
  const bool fifo_starve =
      fifo_n >= 50 || (fifo_soft_cap > 0 && fifo_n >= fifo_soft_cap / 2);
  if (!fifo_starve)
  {
    return bg_cap;
  }
  if (RelightApplyUnitIsExpensive(cap_unit_ms))
  {
    return bg_cap;
  }
  constexpr int kFloorN = 3;
  if (completed_n <= 0)
  {
    return bg_cap > kFloorN ? bg_cap : kFloorN;
  }
  if (completed_n + inflight_n >= 4)
  {
    return bg_cap;
  }
  return bg_cap > kFloorN ? bg_cap : kFloorN;
}

/// Phase 5.7R4: unified Relight FIFO owner — all producers share backpressure.
inline bool RelightFifoBackpressured(int relight_fifo_n,
                                     int fifo_backpressure = 16)
{
  return relight_fifo_n >= fifo_backpressure;
}

/// FZ2.7-P10 / 5.7R5: depth-full SoftDefer floor — keep refill when Completed
/// empty. Phase 5.7R5: do not raise Capture when Relight BP + Apply idle
/// (170947 CaptureFloor +12/period fed fifo storm).
inline int SoftDeferCaptureFloorWhenDepthFull(bool soft_defer_or_miss_hole,
                                              int bg_cap,
                                              int completed_n = -1,
                                              bool fifo_starve = false,
                                              int relight_fifo_n = -1,
                                              int apply_n_prev = -1,
                                              int fifo_backpressure = 16)
{
  if (relight_fifo_n >= 0 && apply_n_prev == 0 &&
      RelightFifoBackpressured(relight_fifo_n, fifo_backpressure))
  {
    return bg_cap;
  }
  // Phase 5.7R6: Apply idle + SoftDefer/miss backlog — do not raise Capture.
  if (apply_n_prev == 0 && soft_defer_or_miss_hole && completed_n <= 0)
  {
    return bg_cap;
  }
  if (fifo_starve && completed_n <= 0)
  {
    return bg_cap < 3 ? 3 : bg_cap;
  }
  if (!soft_defer_or_miss_hole)
  {
    return bg_cap;
  }
  return bg_cap < 1 ? 1 : bg_cap;
}

/// FZ2.7-P11: fifo starve + Completed empty — hot SoftDefer must not clamp to 1.
inline bool RelightFifoIsConsumerStarved(int fifo_n, int fifo_soft_cap,
                                         int completed_n)
{
  if (completed_n > 0)
  {
    return false;
  }
  return fifo_n >= 50 ||
         (fifo_soft_cap > 0 && fifo_n >= fifo_soft_cap / 2);
}

inline bool ShouldBypassCaptureHotSoftDeferClamp(int fifo_n, int fifo_soft_cap,
                                                 int completed_n)
{
  return RelightFifoIsConsumerStarved(fifo_n, fifo_soft_cap, completed_n);
}

/// P11: when consumer starved and fifo at cap, trim outside LitDrawable only.
inline int RelightFifoEffectiveTrimProtectHoriz(int fifo_n, int soft_cap,
                                                int completed_n)
{
  if (completed_n <= 0 && soft_cap > 0 && fifo_n >= soft_cap)
  {
    return kVisualStageLitDrawableHoriz;
  }
  return RelightFifoTrimProtectHoriz();
}

/// FZ2.7-P10: sim kill clamps boosts, not Completed-empty refill floor.
inline int ClampCaptureBgAfterSimKill(int bg_cap, bool sim_hot, int completed_n,
                                      int fifo_n)
{
  if (!sim_hot)
  {
    return bg_cap;
  }
  const bool refill =
      completed_n <= 0 &&
      (fifo_n >= 50);
  if (refill)
  {
    return bg_cap < 1 ? 1 : (bg_cap > 3 ? 3 : bg_cap);
  }
  return bg_cap < 1 ? bg_cap : 1;
}

/// Keep live GPU draw when it is still lit (prior-lit hold). FullyDark live
/// plugs hide in LitDrawable ring (zero-in-frame) — do not keep black opaque.
/// Horiz still gated to protect / LitDrawable ring.
inline bool ShouldKeepLiveGpuOpaqueDespiteFullyDark(
    bool has_live_gpu_draw, int64_t horiz, bool has_repair_progress,
    int keep_horiz = RelightFifoTrimProtectHoriz(),
    bool live_gpu_fully_dark = false)
{
  (void)has_repair_progress;
  if (live_gpu_fully_dark)
  {
    return false;
  }
  return has_live_gpu_draw && horiz >= 0 && horiz <= keep_horiz;
}

/// FZ2.7-P4: hide-until-lit must not toggle a live GPU slot in LitDrawable.
inline bool ShouldHideFullyDarkOverLiveGpu(
    bool has_live_gpu_draw, int64_t horiz, bool fully_dark)
{
  if (!fully_dark)
  {
    return false;
  }
  // fully_dark=true ⇒ live GPU is the unlit plug — do not keep opaque.
  if (ShouldKeepLiveGpuOpaqueDespiteFullyDark(has_live_gpu_draw, horiz, false,
                                              RelightFifoTrimProtectHoriz(),
                                              /*live_gpu_fully_dark=*/true))
  {
    return false;
  }
  return true;
}

/// P2/P6/LitRing/Flicker: cruise Apply — caps from per-column unit cost, not
/// batch wall. Near-PL floor preserved. Early-out cap=1 only when unit_ms>8
/// (or NPrev≤1 with batch>8).

} // namespace cutum
