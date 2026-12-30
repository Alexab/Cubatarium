#pragma once

#include "World/Streaming/EnterWarmupSettlePolicy.h"

namespace cutum
{
inline float EnterGpuWarmupProgressFraction(int fifo_n, int fifo_peak, int gpu_n,
                                            int gpu_peak, int ring_n,
                                            int ring_peak, int fov_debt,
                                            int fov_peak)
{
  return 1.0f - EnterGpuWarmupDebtFraction(fifo_n, fifo_peak, gpu_n, gpu_peak,
                                           ring_n, ring_peak, fov_debt, fov_peak);
}

/// Era44: clamp display progress so bar never regresses (Era34 pattern).
inline float EnterGpuWarmupMonotonicProgress(float raw_prog, float &display_prog)
{
  display_prog = std::max(display_prog, raw_prog);
  return display_prog;
}

/// Era51: mesh warmup bar — resolved/total from queue depth (not cumulative
/// rebuild ops).
/// Monotonic substage total for mesh warmup: pending work can GROW
/// mid-phase (re-dirty, relight installs), so the displayed total is
/// max(start, seen) - it never decreases, and the raw pending number stays
/// out of the user-facing text (progress-bar UX plan U1).
inline size_t MeshWarmupDisplayTotal(size_t start_pending,
                                     size_t max_pending_seen)
{
  return std::max<size_t>({1, start_pending, max_pending_seen});
}

/// A build returning to Dirty can be counted as completed every frame.
/// Only a new low in the combined dirty and in-flight queue drains debt.
/// This signal is for handing work to streaming, never for entering play.
inline bool MeshWarmupBacklogStalled(size_t pending, size_t &minimum, int &ticks)
{
  if (pending == 0 || pending < minimum)
  {
    minimum = pending;
    ticks = 0;
    return false;
  }
  constexpr int observation_ticks = 64;
  return ++ticks >= observation_ticks;
}

inline size_t MeshWarmupResolved(size_t pending_now, size_t display_total)
{
  return pending_now >= display_total ? 0
                                      : display_total - pending_now;
}

inline float MeshWarmupResolvedFraction(size_t pending_now,
                                        size_t display_total)
{
  const size_t total = MeshWarmupDisplayTotal(display_total, 1);
  return static_cast<float>(MeshWarmupResolved(pending_now, total)) /
         static_cast<float>(total);
}

inline std::string FormatMeshWarmupProgress(size_t pending_now,
                                            size_t display_total)
{
  const size_t total = MeshWarmupDisplayTotal(display_total, 1);
  return "Building meshes... " +
         std::to_string(MeshWarmupResolved(pending_now, total)) + "/" +
         std::to_string(total);
}

/// Monotonic display debt: only decreases, never jumps up (single home for
/// the pattern previously duplicated in the coop session and the runner).
inline int MonotonicDisplayDebt(int prevDisplay, int rawDebt)
{
  return prevDisplay < rawDebt ? prevDisplay : rawDebt;
}

/// Diagnostic: mesh/light holes remaining. Not an enter InGame gate (SOTA:
/// IsEnterGpuWarmupReady = spawn-ring Presentable + lit + vis).
inline bool NeedsCruiseStabilize(const EnterLitSample &sample,
                                 int pending_light_focus,
                                 bool visual_holes, int focus_not_render_ready)
{
  if (sample.mesh_dirty || sample.mesh_gpu_pending_near > 0 ||
      sample.mesh_async_pending || sample.ring_not_ready > 0 ||
      sample.mesh_visual_warmup)
  {
    return true;
  }
  if (visual_holes || focus_not_render_ready > 0 || pending_light_focus > 0)
  {
    return true;
  }
  return false;
}

/// InGame when spawn ring + mesh blockers + lit snapshot debt + visibility
/// ready. Visibility is the r=4 worklist (remaining==0 and no stale dark), not
/// void telem / fifo / terminal-held. No extra cruise-stabilize gate.
inline bool IsEnterGpuWarmupReady(bool ring_ready, int fov_debt,
                                  bool mesh_blockers_clear, bool min_frames_done,
                                  bool visibility_ready = true)
{
  return min_frames_done && ring_ready && fov_debt <= 0 && mesh_blockers_clear &&
         visibility_ready;
}

/// Era51: skip GPU destroy when coop PrepareView already settled spawn ring.
inline bool ShouldResetRenderStateForGpuWarmup(bool spawn_prepared_by_coop)
{
  return !spawn_prepared_by_coop;
}

/// Era51: coop load can exit GpuWarmup after min frames — upload meshes before
/// InGame, not only on the last warmup frame (ResetWorldRenderState otherwise
/// leaves an empty world).
inline bool ShouldWarmupGreedyGpuDuringEnter(int gpu_warmup_frames_remaining,
                                             bool spawn_prepared_by_coop,
                                             int frame_index,
                                             int min_warmup_frames)
{
  if (gpu_warmup_frames_remaining == 1)
  {
    return true;
  }
  return spawn_prepared_by_coop && frame_index >= min_warmup_frames - 1;
}

/// Era44: documented last-resort after abort-drain (default ≥150s post-stabilize).
inline bool ShouldForceEnterInGameAfterAbortDrain(double elapsed_ms,
                                                  int force_ingame_ms)
{
  return force_ingame_ms > 0 &&
         elapsed_ms >= static_cast<double>(force_ingame_ms);
}

/// Stabilize P0: release enter after abort-drain wall when underfeet is lit/true-dark
/// present — does not bypass full visibility (residual FOV debt may remain).
inline bool ShouldReleaseEnterAfterAbortUnderfeetCap(
    bool abort_drain, double elapsed_ms, int force_ingame_ms,
    bool underfeet_present_ready, int underfeet_gpu_pending)
{
  if (!abort_drain || !underfeet_present_ready || underfeet_gpu_pending > 0)
  {
    return false;
  }
  return ShouldForceEnterInGameAfterAbortDrain(elapsed_ms, force_ingame_ms);
}

/// Phase5 S4 / Phase5.1: force wall → soft-exit Loading even if underfeet never
/// becomes present (stuck mesh_missing / SoftDefer orphan).
/// AbortDrain is optional: it only arms on !ring_ready, so a ring-ready
/// visibility/underfeet stall would hang forever without this bypass
/// (Phase5.1 fly-heavy / fz-cold-enter: ring=0, debt=0, frozen=1 for 390s).
/// Phase 5.4.1: do not require fov_debt==0 — sticky lit/visibility debt must
/// not defeat the last-resort wall (fz hang after Quiesce vis-debt gate).
inline bool ShouldForceEnterLoadSoftExit(bool abort_drain, double elapsed_ms,
                                         int force_ingame_ms, int fov_debt)
{
  (void)abort_drain;
  (void)fov_debt;
  return ShouldForceEnterInGameAfterAbortDrain(elapsed_ms, force_ingame_ms);
}

/// Phase 5.2.0: load-world PrepareView soft settle when combined debt is clean
/// and underfeet present (create-spawn already has SoftLeaveCreateSpawn).
/// Distinct from SoftExit (150s, no underfeet) and SoftLeaveCreate (lit-ready).
inline bool ShouldForceEnterLoadSoftCleanDebt(double elapsed_ms,
                                             int combined_debt,
                                             bool underfeet_present)
{
  if (combined_debt > 0 || !underfeet_present)
  {
    return false;
  }
  return elapsed_ms >= static_cast<double>(CreateSpawnWarmupSoftWallMs());
}

/// A35 / A31 realign R0: soft_force / soft_clean must not PASS-enter while
/// MeshService still holds a large dirty residual (EnterLit mesh_dirty=0 can
/// false-clear when hinterland debt is ignored). Cap keeps finite load.
inline bool EnterMeshDirtyResidualBlocksSoftSettle(size_t mesh_service_dirty_n,
                                                   size_t residual_cap = 32)
{
  return mesh_service_dirty_n > residual_cap;
}

/// Era35 P1: SoftDefer empty scan cy-window for near-FOV columns (horiz<=2)
/// covers full column (0..max_cy) so air chunks with trees/leaves above
/// preferred_cy+2 are not permanently stuck as SoftDefer empty.
inline int SoftDeferCyWindowNearTop(int max_cy, int preferred_cy, int64_t horiz,
                                    int near_r = 2)
{
  if (horiz <= near_r)
  {
    return max_cy;
  }
  return std::min(max_cy, preferred_cy + 2);
}

/// Era35 P2: dynamic SoftDefer empty ownership cap based on current empty count.
inline int SoftDeferOwnershipCap(int softdefer_empty_n)
{
  return std::min(24, softdefer_empty_n / 4 + 12);
}

/// Era35 P4: cruise catch-up emerge budget boost when SoftDefer empty lag.
inline double CruiseCatchUpEmergeBudgetMs(double base_ms,
                                          int softdefer_empty_n,
                                          bool moving)
{
  if (!moving || softdefer_empty_n <= 5)
  {
    return base_ms;
  }
  return base_ms * 1.5;
}

/// Era35 P4: cruise catch-up ownership cap boost.
inline int CruiseCatchUpOwnershipCap(int base_cap, int softdefer_empty_n,
                                     bool moving)
{
  if (!moving || softdefer_empty_n <= 5)
  {
    return base_cap;
  }
  return std::max(base_cap, 18);
}

/// Era44b: elapsed suffix for enter warmup status strings.
inline std::string FormatEnterWarmupElapsed(double elapsed_ms)
{
  const int sec = static_cast<int>(elapsed_ms / 1000.0);
  return " (" + std::to_string(sec) + "s)";
}

/// Era44b/48: shared enter warmup status — mesh/gpu blockers beat fifo/lit queue.
inline std::string BuildEnterWarmupStatus(const EnterLitSample &sample,
                                          int fov_debt, bool ring_ready,
                                          bool abort_drain, double elapsed_ms,
                                          int hard_wall_ms,
                                          int visibility_debt = 0)
{
  const bool slow = elapsed_ms >= static_cast<double>(hard_wall_ms);
  const std::string elapsed_suffix = FormatEnterWarmupElapsed(elapsed_ms);
  if (abort_drain && !ring_ready)
  {
    std::string status =
        "Finishing terrain (slow)… fifo=" + std::to_string(sample.fifo_n) +
        " gpu=" + std::to_string(sample.mesh_gpu_pending_near) + " ring=" +
        std::to_string(sample.ring_not_ready);
    if (sample.mesh_async_pending)
    {
      status += " async=1";
    }
    status += elapsed_suffix;
    if (slow)
    {
      status += " (slow)";
    }
    return status;
  }
  if (sample.mesh_dirty || sample.mesh_missing_greedy ||
      sample.mesh_gpu_pending_near > 0 || sample.mesh_async_pending ||
      !ring_ready)
  {
    std::string status =
        "Building terrain… gpu=" +
        std::to_string(sample.mesh_gpu_pending_near);
    if (sample.mesh_async_pending)
    {
      status += " async=1";
    }
    status += " dirty=" + std::to_string(sample.mesh_dirty ? 1 : 0);
    status += elapsed_suffix;
    if (slow)
    {
      status += " (slow)";
    }
    return status;
  }
  if (visibility_debt > 0)
  {
    std::string status =
        "Finishing view… " + std::to_string(visibility_debt) + " left";
    status += elapsed_suffix;
    if (slow)
    {
      status += " (slow)";
    }
    return status;
  }
  if (fov_debt > 0 || sample.fifo_n > 0 || sample.inflight > 0)
  {
    std::string status = "Lighting queue… fifo=" + std::to_string(sample.fifo_n) +
                         " inflight=" + std::to_string(sample.inflight);
    if (fov_debt > 0)
    {
      status += " debt=" + std::to_string(fov_debt);
    }
    status += elapsed_suffix;
    if (slow)
    {
      status += " (slow)";
    }
    return status;
  }
  if (sample.ring_not_ready > 0)
  {
    std::string status =
        "Finishing view… ring=" + std::to_string(sample.ring_not_ready) +
        " left" + elapsed_suffix;
    if (slow)
    {
      status += " (slow)";
    }
    return status;
  }
  return "Preparing view..." + elapsed_suffix;
}

/// Era44b/48: combined debt for coop/gpu_warmup progress (mesh_dirty weighted).
inline int EnterWarmupCombinedDebt(const EnterLitSample &sample, int fov_debt)
{
  return sample.fifo_n + sample.mesh_gpu_pending_near + sample.ring_not_ready +
         fov_debt + sample.visibility_debt + (sample.mesh_dirty ? 8 : 0);
}

/// Era44b: status prefers mesh/gpu over fifo when both are active.
inline bool EnterWarmupStatusPrefersMeshOverFifo(const EnterLitSample &sample,
                                                 int fov_debt, bool ring_ready,
                                                 bool abort_drain)
{
  const std::string status =
      BuildEnterWarmupStatus(sample, fov_debt, ring_ready, abort_drain, 0.0, 0);
  return status.rfind("Building terrain", 0) == 0 ||
         status.rfind("Finishing terrain", 0) == 0;
}

/// Era45 B5: allow seam MarkDirty on enter until spawn ring ready.
inline bool ShouldSuppressRelightSeamDirtyForEnterGate(
    bool enter_lit_gate_active, bool spawn_mesh_ring_ready, bool base_suppress)
{
  if (enter_lit_gate_active && !spawn_mesh_ring_ready)
  {
    return false;
  }
  return base_suppress;
}

/// Era45 B2: ownership policy for MarkRelit → RemeshAfterApply.
enum class RemeshAfterLitApplyDecision
{
  Schedule,
  SkipAlreadyDirty,
  SkipAlreadyRaa,
  PreferKickGpu,
  SkipInflight,
  SkipEnterLitQuiesce,
};

/// FullyDark under quiesce remeshes only when this apply had a light/voxel delta.
inline RemeshAfterLitApplyDecision ClassifyRemeshAfterLitApply(
    bool is_dirty, bool raa_pending, bool gpu_pending, bool inflight,
    bool enter_lit_quiesce = false, bool fully_dark_drawable = false,
    bool column_visual_ready = false, bool light_or_voxel_delta = false,
    bool stale_field = false)
{
  if (is_dirty)
  {
    return RemeshAfterLitApplyDecision::SkipAlreadyDirty;
  }
  if (raa_pending)
  {
    return RemeshAfterLitApplyDecision::SkipAlreadyRaa;
  }
  if (gpu_pending)
  {
    // Stale FullyDark under enter quiesce must MarkDirty/RAA — PreferKick alone
    // left black_sticky flicker with pending≈45 (manual 20260820).
    if (enter_lit_quiesce && fully_dark_drawable && stale_field)
    {
      return RemeshAfterLitApplyDecision::Schedule;
    }
    return RemeshAfterLitApplyDecision::PreferKickGpu;
  }
  if (inflight)
  {
    return RemeshAfterLitApplyDecision::SkipInflight;
  }
  if (enter_lit_quiesce && fully_dark_drawable)
  {
    if (ShouldSpinFullyDarkRemesh(true, stale_field, light_or_voxel_delta))
    {
      return RemeshAfterLitApplyDecision::SkipEnterLitQuiesce;
    }
    if (ShouldRemeshAfterLightApply(light_or_voxel_delta) || stale_field)
    {
      return RemeshAfterLitApplyDecision::Schedule;
    }
    return RemeshAfterLitApplyDecision::SkipEnterLitQuiesce;
  }
  if (enter_lit_quiesce && column_visual_ready && !stale_field)
  {
    return RemeshAfterLitApplyDecision::SkipEnterLitQuiesce;
  }
  if (enter_lit_quiesce)
  {
    return RemeshAfterLitApplyDecision::Schedule;
  }
  return RemeshAfterLitApplyDecision::Schedule;
}

/// When Dirty/GPU/Inflight already owns the chunk, do not latch a second
/// RemeshAfterApply (ColPipe P2: dual Dirty+RAA refeed dirty_revisit forever).
inline bool ShouldLatchRemeshAfterApplyWhileOwned(
    RemeshAfterLitApplyDecision /*decision*/,
    bool /*fully_dark_or_stale*/ = true)
{
  return false;
}

/// Idle stand: chronic DarkFaceNearN must not reopen recover every 2 frames
/// (manual 160656: dark≈4000 forever → RelightThenMesh+RemeshSeam flicker).
inline int RecoverWatchdogFramesForDarkNear(bool moving)
{
  return moving ? 2 : 45;
}

/// Idle RemeshSeam storm: raw dark_n stays high in caves; only sticky debt
/// or moving dark pressure should refeed Seam (manual 160656 stand flicker).
inline bool ShouldEnqueueRecoverRemeshSeamStorm(bool moving, int dark_n,
                                               int black_sticky)
{
  if (black_sticky > 0)
  {
    return true;
  }
  if (!moving)
  {
    return false;
  }
  return dark_n > 200;
}

/// Do not re-Enqueue RelightThenMesh when the column already owns light work.
inline bool ShouldEnqueueUrgentDarkRelight(bool pending_dark_preview,
                                           bool urgent_dark_pending,
                                           bool already_owns_light_work)
{
  if (already_owns_light_work)
  {
    return false;
  }
  return pending_dark_preview || urgent_dark_pending;
}

/// True when Dirty/RAA/GPU/inflight already owns remesh for this column.
inline bool ColumnHasRemeshOwner(bool is_dirty, bool raa_pending,
                                 bool gpu_pending, bool inflight)
{
  return is_dirty || raa_pending || gpu_pending || inflight;
}

/// After lit apply: RemeshSeam only when no RAA/GPU owner (Sodium PreferKick).
inline bool ShouldEnqueueRemeshSeamAfterLit(bool had_mesh, bool enter_quiesce,
                                           bool any_drawable,
                                           bool column_has_remesh_owner)
{
  if (!had_mesh || enter_quiesce || column_has_remesh_owner)
  {
    return false;
  }
  // Drawable remesh is owned by RemeshAfterApply / PreferKick — not RemeshSeam.
  return !any_drawable;
}

/// Era46 C / 162400: ring blocker label for heartbeat (mesh gate honesty).
inline const char *EnterWarmupRingBlockerLabel(bool mesh_dirty,
                                               int gpu_pending_near,
                                               bool async_pending,
                                               bool missing_greedy,
                                               bool visual_warmup = false)
{
  if (mesh_dirty)
  {
    return "dirty";
  }
  if (gpu_pending_near > 0)
  {
    return "gpu";
  }
  if (async_pending)
  {
    return "async";
  }
  if (missing_greedy)
  {
    return "missing";
  }
  if (visual_warmup)
  {
    return "visual";
  }
  return "none";
}


} // namespace cutum
