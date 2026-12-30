#pragma once

#include "World/Streaming/EnterWarmupGatePolicy.h"

namespace cutum
{
inline std::pair<int, int> RelightSurfaceBandCy(int surface_block_y,
                                                int chunk_size, int max_cy,
                                                int min_cy)
{
  const int surface_cy = FloorDiv(surface_block_y, chunk_size);
  return {std::max(min_cy, surface_cy - 1),
          std::min(max_cy, surface_cy + 3)};
}

/// Era36 B1: relight Y-band surface clamp — skip underground chunks that
/// are invisible from the surface. Returns min_y clamped to surface band.
inline int RelightSurfaceBandMinY(int surface_block_y, int chunk_size,
                                  int original_min_y)
{
  const int surface_min = surface_block_y - chunk_size;
  return std::max(original_min_y, surface_min);
}

/// Era36 B1: clamp max_y to surface band top (surface_cy+3).
inline int RelightSurfaceBandMaxY(int surface_block_y, int chunk_size,
                                  int max_height, int original_max_y,
                                  int min_height)
{
  const int max_cy = FloorDiv(max_height, chunk_size);
  const int min_cy = FloorDiv(min_height, chunk_size);
  const int cy1 = RelightSurfaceBandCy(surface_block_y, chunk_size, max_cy,
                                       min_cy).second;
  const int surface_max = std::min(max_height, (cy1 + 1) * chunk_size - 1);
  return std::min(original_max_y, surface_max);
}

/// Cruise SOTA / Minetest: trust disk light when had_disk_light && complete.
inline bool ShouldTrustDiskLightmap(bool had_disk_light, bool light_complete,
                                    bool lighting_deferred)
{
  return !lighting_deferred && had_disk_light && light_complete;
}

/// Skip full EnqueueTerrainColumnRelight when disk light is trusted.
inline bool ShouldSkipRelightOnTrustedDiskLight(bool trust_disk_light)
{
  return trust_disk_light;
}

/// Bake-before-present: LitReady on trusted disk only after lit (non-FullyDark)
/// drawable settle — light_complete ≠ mesh ready / Minetest lighting_complete.
inline bool ShouldSetLitReadyOnTrustedDisk(bool has_lit_drawable,
                                           bool remesh_in_flight)
{
  return has_lit_drawable && !remesh_in_flight;
}

/// P5: dynamic moving Capture cap can rise from 1 to 2 only after FIFO/apply
/// stability gates pass (checked by ShouldAllowDynamicCaptureMovingBgCap).
inline int DynamicCaptureMovingBgCap(int pending_light_focus,
                                     int base_cap = 1)
{
  if (pending_light_focus <= 15)
  {
    return base_cap;
  }
  return std::max(base_cap, 2);
}

/// P5 / ColdSupply / RateMatch R1: raise CaptureMovingBgCap above 1 when Apply
/// unit is cheap. High PL (>30): only if apply_n_prev ≥ 2 (Capture≤Apply), not
/// PL alone (manual 190534 Capture=2 Apply=1 → PL plateau).
inline bool ShouldAllowDynamicCaptureMovingBgCap(int fifo_drop_delta,
                                                 int fifo_pin_drop_n,
                                                 double apply_ms,
                                                 int apply_n = 0,
                                                 int pending_light_focus = 0)
{
  if (fifo_pin_drop_n > 0)
  {
    return false;
  }
  const double unit_ms =
      (apply_n > 0) ? (apply_ms / static_cast<double>(apply_n)) : apply_ms;
  if (unit_ms > 8.0)
  {
    return false;
  }
  if (pending_light_focus > 30)
  {
    return apply_n >= 2;
  }
  if (fifo_drop_delta > 0)
  {
    return false;
  }
  return true;
}

/// Cruise SOTA: moving + visual holes — never raise bg above dynamic cap.
inline int ClampCaptureMovingBgCapWithHoles(int bg_cap, bool moving,
                                            bool visual_holes,
                                            int dynamic_cap)
{
  if (!moving)
  {
    return bg_cap;
  }
  const int capped = std::min(bg_cap, std::max(1, dynamic_cap));
  if (visual_holes)
  {
    return std::min(capped, std::max(1, dynamic_cap));
  }
  return capped;
}

/// Cruise SOTA: moving + holes — narrow Capture Y-band (hot surface only).
inline int EffectiveRelightCaptureBandCy(int band_cy, bool moving,
                                         bool visual_holes, int min_cy)
{
  const int base = std::max(min_cy, band_cy);
  if (moving && visual_holes && base > 1)
  {
    return std::max(min_cy, base - 1);
  }
  return base;
}

/// Era36 B3 / Era40: land moving drain when pendf>15 (was 30).
inline bool ShouldDrainPendingLightLandMoving(int pending_light_focus,
                                              int threshold = 15)
{
  return pending_light_focus > threshold;
}

/// Closeout F: floors folded into WorkPoolBudget — always 0 (no *FloorMs).
inline int LandMovingRelightDrainFloor(bool /*moving*/, int /*pending_light_focus*/,
                                       int /*threshold*/ = 15)
{
  return 0;
}

/// Era37 P5: per-column surface Y for relight band (fallback to focus Y).
inline int RelightColumnSurfaceBlockY(int focus_block_y, int column_top_block_y)
{
  if (column_top_block_y >= 0)
  {
    return column_top_block_y;
  }
  return focus_block_y;
}

/// Era37 P5: clamp relight block-Y range to visible surface for one column.
inline std::pair<int, int> RelightSurfaceBandForColumn(int focus_block_y,
                                                      int column_top_block_y,
                                                      int chunk_size,
                                                      int max_height,
                                                      int orig_min_y,
                                                      int orig_max_y,
                                                      int min_world_y)
{
  const int surface_y =
      RelightColumnSurfaceBlockY(focus_block_y, column_top_block_y);
  const int band_min = RelightSurfaceBandMinY(surface_y, chunk_size, orig_min_y);
  const int band_max =
      RelightSurfaceBandMaxY(surface_y, chunk_size, max_height, orig_max_y,
                             min_world_y);
  return {band_min, band_max};
}

/// Era37 P0: allow unlit drawable in LitDrawable ring under light debt.
inline bool AllowUnlitDrawableUnderLightDebt(int pending_focus, int unlit_near,
                                             int64_t horiz, bool fully_dark,
                                             bool has_greedy_mesh,
                                             bool underfeet,
                                             int pending_threshold = 15,
                                             int unlit_threshold = 10,
                                             int lit_ring =
                                                 kVisualStageLitDrawableHoriz)
{
  if (fully_dark || !has_greedy_mesh)
  {
    return false;
  }
  if (underfeet)
  {
    return false;
  }
  if (horiz > lit_ring)
  {
    return false;
  }
  return pending_focus > pending_threshold || unlit_near > unlit_threshold;
}

/// Era37 P1b / Era39 A4 / Era40: boost GPU relight apply when FIFO saturated.
/// Pending threshold 15 so cruise pendf≈14–16 still arms the floor.
inline int LandRelightGpuApplyFloor(int relight_fifo_n, int pending_focus,
                                    int base_gpu_apply, int fifo_threshold = 60,
                                    int pending_threshold = 15)
{
  if (relight_fifo_n <= fifo_threshold || pending_focus <= pending_threshold)
  {
    return base_gpu_apply;
  }
  return std::max(base_gpu_apply, 12);
}

/// B2: near underfeet nh≤1 miss — guarantee at least one GPU apply per frame.
inline int NearUnderfeetGpuApplyFloor(bool missing_underfeet, int64_t nh,
                                      int pending_light, int base_gpu_apply)
{
  if (missing_underfeet && nh <= 1 && pending_light <= 0)
  {
    return std::max(base_gpu_apply, 1);
  }
  return base_gpu_apply;
}

/// Era37 P4: enter warmup SoftDefer empty ownership boost.
inline int EnterWarmupSoftDeferOwnershipCap(int base_cap, int softdefer_empty_n,
                                            bool enter_warmup_active)
{
  if (!enter_warmup_active || softdefer_empty_n <= 5)
  {
    return base_cap;
  }
  return std::max(base_cap, 18);
}

/// Era41/Era42: warn threshold ms for Enter lit pass (not force-abort when
/// EnterLitRequireZero). Runtime: streaming_tune.json `enter_fov_lit_hard_wall_ms`.
inline int EnterFovLitHardWallMs()
{
  return 120000;
}

/// Era41/Era42: Captures per enter lit tick.
/// Override: `enter_fov_lit_capture_budget`.
inline int EnterFovRelightCaptureBudget()
{
  return 16;
}

/// Era41/Era42: async Relight apply budget on enter lit pass.
/// Override: `enter_fov_lit_apply_budget`.
inline int EnterFovRelightApplyBudget()
{
  return 64;
}

/// Era41: progress fraction for Lighting bar (1 - debt/peak).
inline float EnterFovLitProgressFraction(int debt, int peak_debt)
{
  return 1.0f - CreateBarDebtFraction(debt, std::max(1, peak_debt));
}

/// Era41/Era42: hold enter bar while lit debt remains.
/// When require_zero (default), hard-wall does not release the bar.
inline bool ShouldHoldEnterBarForFovLit(int fov_lit_debt, double elapsed_ms,
                                        int hard_wall_ms = EnterFovLitHardWallMs(),
                                        bool require_zero = true,
                                        bool progress_stalled = false)
{
  if (fov_lit_debt <= 0)
  {
    return false;
  }
  // LitRing C: progress stall exits RequireZero (holes OK, no MarkAllDirty).
  if (progress_stalled)
  {
    return false;
  }
  if (require_zero)
  {
    return true;
  }
  return elapsed_ms < static_cast<double>(hard_wall_ms);
}

/// LitRing C: no FOV-lit progress for stall_ms while underfeet already lit
/// (or soft wall elapsed) → abort drain / force InGame with holes OK.
inline int EnterLitProgressStallMs()
{
  return 20000;
}

inline bool EnterLitDebtProgressStalled(int fov_debt, int best_fov_debt,
                                        bool underfeet_present_or_lit,
                                        double ms_since_progress,
                                        double stall_limit_ms,
                                        double elapsed_ms,
                                        double soft_wall_ms)
{
  if (fov_debt <= 0)
  {
    return false;
  }
  if (ms_since_progress < stall_limit_ms)
  {
    return false;
  }
  // Require underfeet present OR soft wall so we never abort mid first paint.
  if (!underfeet_present_or_lit && elapsed_ms < soft_wall_ms)
  {
    return false;
  }
  return fov_debt >= best_fov_debt;
}

/// Era43: skip streaming warmup while enter lit gate drains snapshot.
inline bool ShouldSkipEnterStreamingWarmup(bool enter_lit_gate_active)
{
  return enter_lit_gate_active;
}

/// Era43: block NotePending outside frozen snapshot.
inline bool ShouldBlockNotePendingOutsideSnapshot(bool gate_active,
                                                  bool in_snapshot)
{
  return gate_active && !in_snapshot;
}

/// Era43f: DrainEnterGameMeshWarmup must continue while GPU uploads remain.
inline bool ShouldContinueEnterMeshWarmupDrain(bool spawn_meshes_pending,
                                               bool async_mesh_pending,
                                               int gpu_pending_near)
{
  return spawn_meshes_pending || async_mesh_pending || gpu_pending_near > 0;
}

/// Era46: default mesh budget for enter warmup drain (matches Application).
constexpr int EnterWarmupMeshBudgetDefault()
{
  return 8;
}

/// Era46: coop/gpu_warmup shared drain must call explicit GPU path when blockers.
inline bool EnterWarmupDrainUsesGpuExplicitPath(bool needs_mesh_warmup)
{
  return needs_mesh_warmup;
}

/// Era46 B: after RAA erase on commit — PreferKick if GPU still pending.
inline bool ShouldPreferKickAfterRemeshAfterApplyCommit(bool gpu_pending)
{
  return gpu_pending;
}

/// Era46 B / Era47 P3 / Era49b / sky-fix / 123647: MarkDirty after RAA commit
/// when not already dirty and not GPU. Under enter lit gate — PreferKick only
/// for *lit* drawable remesh; !Drawable FirstMesh AND FullyDark drawable must
/// still MarkDirty or hide-until-lit sticks forever (opaque=0, RAA stuck).
inline bool ShouldMarkDirtyAfterRemeshAfterApplyCommit(
    bool already_dirty, bool gpu_pending, bool enter_lit_gate = false,
    bool needs_first_mesh = false, bool fully_dark_drawable = false)
{
  if (already_dirty || gpu_pending)
  {
    return false;
  }
  if (enter_lit_gate)
  {
    return needs_first_mesh || fully_dark_drawable;
  }
  return true;
}

/// Era49b: enter gate active ⇒ treat as enter_lit_gate for RAA commit policy.
inline bool EnterGateBlocksRaaMarkDirty(bool enter_lit_quiesce,
                                        bool enter_gpu_quiesce_drain)
{
  return enter_lit_quiesce || enter_gpu_quiesce_drain;
}

/// Suppress MarkRelit remesh only when the column is already enter-settled
/// (lit drawable or true-dark). remaining==0 / OpenSky alone must not suppress.
inline bool ShouldSuppressMarkRelitRemeshOnEnterLitQuiesce(
    bool enter_lit_gate_active, bool column_enter_settled,
    int /*fifo_n*/ = 0)
{
  return enter_lit_gate_active && column_enter_settled;
}

/// Era48: cruise/ocean void bias threshold (heal budgets — not enter exit).
inline int EnterVisibilityVoidNearMax()
{
  return 200;
}

/// Era51: enter exit unfinished void must be exactly 0.
inline int EnterVoidExitMax()
{
  return 0;
}

/// Era52: void telem excludes terminal / LitReady void-edge faces under enter.
inline bool EnterVoidTelemFaceExcluded(bool chunk_terminal, bool col_done,
                                       bool void_edge, bool enter_gate,
                                       bool col_lit_ready)
{
  if (chunk_terminal || col_done)
  {
    return true;
  }
  return enter_gate && void_edge && col_lit_ready;
}

/// Era53: stale FullyDark GPU commit under enter gate — latch terminal, no re-Dirty.
inline bool ShouldLatchStaleFullyDarkAfterEnterGpuCommit(
    bool enter_gpu_quiesce_drain, bool has_fully_dark_face,
    bool stale_lit_field, bool already_terminal)
{
  return enter_gpu_quiesce_drain && has_fully_dark_face && stale_lit_field &&
         !already_terminal;
}

/// Skip MarkRelit only after the column already remeshed and is no longer stale.
inline bool ShouldSkipMarkRelitAfterEnterStaleAttempt(bool enter_gate_active,
                                                      bool stale_attempt_owned,
                                                      bool still_stale)
{
  return enter_gate_active && stale_attempt_owned && !still_stale;
}

/// Era54: gate-accepted FullyDark drawable (terminal / column Done) satisfies
/// visual warmup — Relight cannot invent rim light on void-edge (Era50).
inline bool EnterFullyDarkDrawableAcceptedForWarmupExit(
    bool fully_dark_drawable, bool enter_terminal_held, bool gate_column_done)
{
  if (!fully_dark_drawable)
  {
    return false;
  }
  return enter_terminal_held || gate_column_done;
}

/// Era55: HoldEnterTerminal also HoldSoftDeferFirstMesh — SoftDefer underfeet
/// must not reopen Era29 FirstMesh while the slice is already terminal.
inline bool EnterSoftDeferBlocksWarmupExit(bool empty_or_held, bool underfeet,
                                           bool enter_terminal_held)
{
  return EnterSoftDeferEmptyNeedsFirstMesh(empty_or_held, underfeet) &&
         !enter_terminal_held;
}

/// Yield visual warmup only when gate remaining==0 AND underfeet present
/// (slice lit/true-dark + opaque draw). remaining alone is not SoT.
/// Underfeet GPU pending must not be ignored — CPU drawable ≠ first paint.
inline bool EnterVisualWarmupYieldsToGateRemaining(bool enter_gate_active,
                                                   int visibility_debt,
                                                   bool underfeet_present_ready,
                                                   int underfeet_gpu_pending = 0)
{
  return enter_gate_active && visibility_debt <= 0 &&
         underfeet_present_ready && underfeet_gpu_pending <= 0;
}

/// Alias kept for ocean/cruise policy readers.
inline int OceanHealVoidBias()
{
  return EnterVisibilityVoidNearMax();
}

/// Era48 DoD radius for visibility-ready = render distance (caller supplies RD).
inline int EnterVisibilityReadyRadiusChunks(int render_distance_chunks)
{
  return std::max(0, render_distance_chunks);
}

/// Era48/Era51: void telem gate — ignore until first dark-face sample exists.
/// Default void_max is EnterVoidExitMax (0). Cruise callers pass OceanHealVoidBias.
inline bool EnterVisibilityVoidReady(int dark_face_near_n,
                                     int dark_face_void_near_n,
                                     int void_max = EnterVoidExitMax())
{
  if (dark_face_near_n <= 0)
  {
    return true;
  }
  return dark_face_void_near_n <= void_max;
}

/// Era46 C: escalate GPU drain after abort_drain wall (ms).
inline bool ShouldEscalateEnterWarmupGpuDrain(bool abort_drain, double elapsed_ms,
                                              int escalate_ms = 180000)
{
  return abort_drain && escalate_ms > 0 &&
         elapsed_ms >= static_cast<double>(escalate_ms);
}

/// Era43f/Era44: safety valve when mesh blockers persist after lighting done.
/// Era44: triggers abort-drain mode only — does not permit InGame with holes.
inline bool ShouldForceEnterMeshAbort(int fov_debt, bool ring_ready,
                                      double elapsed_ms, int abort_ms)
{
  return fov_debt <= 0 && !ring_ready && abort_ms > 0 &&
         elapsed_ms >= static_cast<double>(abort_ms);
}

/// Era44: combined gpu_warmup debt (fifo/gpu/ring/lit) for honest 93→100% bar.
inline float EnterGpuWarmupDebtFraction(int fifo_n, int fifo_peak, int gpu_n,
                                        int gpu_peak, int ring_n, int ring_peak,
                                        int fov_debt, int fov_peak)
{
  float sum = 0.0f;
  int n = 0;
  if (fifo_peak > 0)
  {
    sum += CreateBarDebtFraction(fifo_n, fifo_peak);
    ++n;
  }
  if (gpu_peak > 0)
  {
    sum += CreateBarDebtFraction(gpu_n, gpu_peak);
    ++n;
  }
  if (ring_peak > 0)
  {
    sum += CreateBarDebtFraction(ring_n, ring_peak);
    ++n;
  }
  if (fov_peak > 0)
  {
    sum += CreateBarDebtFraction(fov_debt, fov_peak);
    ++n;
  }
  if (n == 0)
  {
    return 0.0f;
  }
  return sum / static_cast<float>(n);
}

/// Era44: 1 - weighted debt fraction (monotonic when peaks fixed).

} // namespace cutum
