#pragma once

#include <cstdint>
// BUDGET_MS: 0.0  // perf-root P4: measure via Tracy; kill-switch required for new heuristics

#include "World/Diagnostics/EnterLitDiagnostics.h"
#include "World/Math/GridMath.h"
#include "World/Streaming/VisualStagePolicy.h"

#include <algorithm>
#include <string>
#include <utility>


namespace cutum
{

/// Era20/33: spawn mesh ring for enter warmup (HasMissing / gate SoT).
inline constexpr int kEnterSpawnMeshRingHoriz = 2;

/// (Era29 was underfeet r=1; cold create entered InGame with empty FOV.)
inline int EnterVisualWarmupRadiusChunks()
{
  return kVisualStageLitDrawableHoriz;
}

/// Enter worklist / hide / snapshot lit debt share this ring (not RD).
inline int EnterVisualWorkRadiusChunks()
{
  return kVisualStageLitDrawableHoriz;
}

/// SRBR-P0.2: miss probe + pending_light share enter ring (not full RD).
inline bool ShouldUseEnterSpawnMissProbe(bool enter_lit_gate,
                                         bool enter_mesh_warmup,
                                         bool spawn_catch_up, bool moving_fast)
{
  if (enter_lit_gate || enter_mesh_warmup)
  {
    return true;
  }
  // Idle/cooperative enter only — cruise fly must keep full-RD SoT.
  return spawn_catch_up && !moving_fast;
}

/// Do not park spawn-ring Dirty while catch-up / near miss heal is active.
inline bool ShouldSkipParkSpawnRingForMissHeal(bool spawn_catch_up,
                                               bool focus_missing_mesh,
                                               int64_t miss_horiz,
                                               bool enter_session_active = false)
{
  if (enter_session_active)
  {
    return false;
  }
  if (spawn_catch_up)
  {
    return true;
  }
  return focus_missing_mesh && miss_horiz >= 0 &&
         miss_horiz <= kVisualStageLitDrawableHoriz;
}

/// Remesh only when lightmap or voxels actually changed.
inline bool ShouldRemeshAfterLightApply(bool light_or_voxel_delta)
{
  return light_or_voxel_delta;
}

/// No-op FullyDark spin: field already 0 and this tick has no light delta.
inline bool ShouldSpinFullyDarkRemesh(bool fully_dark, bool stale_field,
                                      bool light_delta)
{
  return fully_dark && !stale_field && !light_delta;
}

/// Underfeet slice may exit when lit-bound or true-dark (field 0, not pending).
inline bool EnterUnderfeetSliceReady(bool has_lit_drawable, bool pending_light,
                                     bool true_dark_field_zero)
{
  if (pending_light)
  {
    return false;
  }
  return has_lit_drawable || true_dark_field_zero;
}

/// Underfeet present: slice ready AND focus column is in opaque draw.
/// Do not treat underfeet_need==0 as "no hole".
inline bool EnterUnderfeetPresentReady(bool slice_ready, bool opaque_present)
{
  return slice_ready && opaque_present;
}

/// FullyDark column is enter-resolved only after bake outcome (lit or true-dark).
/// OpenSky / RelightThenMesh alone is never settled.
/// A40: legal_dark_settled (Relight terminal equal-rev) also settles draw/Ready
/// even when OpenSky was not applied (true caves) and overrides pending once
/// the terminal stamp is written (PendingLight clear may lag one frame).
inline bool EnterFullyDarkColumnSettled(bool open_sky_applied, bool pending,
                                        bool lit_ready, bool stale_field,
                                        bool has_lit_drawable,
                                        bool legal_dark_settled = false)
{
  if (legal_dark_settled && lit_ready && !stale_field)
  {
    return true;
  }
  if (pending || !lit_ready)
  {
    return false;
  }
  if (has_lit_drawable)
  {
    return true;
  }
  // true-dark: OpenSky/relight owned, light field 0 (not stale).
  return open_sky_applied && !stale_field;
}

/// A40: after Relight apply, PendingLight clears when every band slice is
/// LitDrawable OR LegalDarkSettled — FD census alone must not block clear.
inline bool ShouldClearPendingAfterRelightTerminal(bool lit_ready,
                                                   bool all_slices_terminal,
                                                   bool any_still_stale)
{
  return lit_ready && all_slices_terminal && !any_still_stale;
}

/// Worklist Done is enter SoT — snapshot debt must not outlive it (manual
/// 173849: Remaining=0 while snapshot_debt stuck 3–10 blocked enter_ready).
inline bool EnterLitSnapshotResolvedByWorklistDone(bool gate_captured,
                                                   bool col_in_worklist,
                                                   bool col_done)
{
  return gate_captured && col_in_worklist && col_done;
}

/// One Sticky remesh attempt under enter gate exhausts snapshot remesh debt
/// for that column (still FullyDark void-edge is accepted after the attempt).
inline bool EnterLitSnapshotResolvedByStickyRemesh(bool enter_gate_active,
                                                   bool sticky_owned,
                                                   bool pending,
                                                   bool lit_ready)
{
  return enter_gate_active && sticky_owned && !pending && lit_ready;
}

/// Underfeet solid-without-drawable force: only when no owner already holds
/// FirstMesh/remesh (else every-frame MarkDirtyPriority livelocks Dirty).
inline bool ShouldForceUnderfeetSolidFirstMeshDirty(
    bool has_drawable, bool has_solid, bool already_dirty, bool soft_held,
    bool inflight, bool pending_gpu, bool raa_pending)
{
  if (has_drawable || !has_solid)
  {
    return false;
  }
  if (already_dirty || soft_held || inflight || pending_gpu || raa_pending)
  {
    return false;
  }
  return true;
}

/// EnterLitQuiesce: SoftDefer empty / undrawn in spawn r≤2 must stay Dirty so
/// FirstMesh can schedule. Parking to SoftDeferHeld then Requeue→prune cancelled
/// Dirty every frame (manual 180247: dirty=0 gpu=0 missing=1 forever).
inline bool EnterLitQuiesceKeepSpawnUndrawnDirty(bool enter_lit_quiesce,
                                                bool has_drawable, int64_t horiz,
                                                int spawn_radius = 2)
{
  return enter_lit_quiesce && !has_drawable && horiz >= 0 &&
         horiz <= spawn_radius;
}

/// EnterLitQuiesce + spawn ring: candidate SoftDefer lift (r≤2).
/// Call sites must also require !PendingLight — lift while pending published
/// SoftDefer-empty as intentional empty → sticky miss dirty=0 (102235/094710).
inline bool EnterLitQuiesceLiftSpawnSoftDefer(bool enter_lit_quiesce, int64_t horiz,
                                             int spawn_radius = 2)
{
  return enter_lit_quiesce && horiz >= 0 && horiz <= spawn_radius;
}

/// SoftDefer lift under enter only when spawn column light is not pending.
/// underfeet_exit_blocked: nh≤1 may lift despite pending_light — InGame exit
/// SoT (manual 202127: missing=1 dirty=0 gpu=0 at 99% progress).
inline bool EnterLitQuiesceMayLiftSpawnSoftDefer(bool enter_lit_quiesce,
                                                 int64_t horiz,
                                                 bool pending_light,
                                                 int spawn_radius = 2,
                                                 bool underfeet_exit_blocked =
                                                     false)
{
  if (underfeet_exit_blocked && horiz >= 0 && horiz <= 1)
  {
    return EnterLitQuiesceLiftSpawnSoftDefer(enter_lit_quiesce, horiz,
                                             spawn_radius);
  }
  return EnterLitQuiesceLiftSpawnSoftDefer(enter_lit_quiesce, horiz,
                                           spawn_radius) &&
         !pending_light;
}

/// Presentable cy band for enter spawn-ring SoT (not bedrock cy=0 alone).
/// Matches underfeet/enter visual band — manual 182802: missing stuck on cy=0
/// SoftDefer empty while underfeet_present_ready=1 at y≈96.
inline void EnterSpawnPresentableCyRange(int player_cy, int sea_cy,
                                         bool fill_water, int max_cy,
                                         int &out_cy0, int &out_cy1,
                                         int min_cy)
{
  out_cy0 = std::max(min_cy, player_cy - 1);
  out_cy1 = std::min(max_cy, std::max(player_cy + 1,
                                      fill_water ? sea_cy + 1 : player_cy + 1));
  if (fill_water)
  {
    out_cy0 = std::min(out_cy0, std::max(min_cy, sea_cy - 1));
  }
}

/// Dirty/GPU/async outside the presentable band must not block enter exit
/// after worklist Done + underfeet present (Era49 comment / manual 182802).
/// Phase 5.5.1: near presentable ready also ignores hinterland even with
/// visibility_debt>0 (debt is cruise PresentableCatchUp, not ring async).
inline bool EnterSpawnRingIgnoresHinterlandMeshDebt(bool enter_gate_active,
                                                    int visibility_debt,
                                                    bool underfeet_present,
                                                    bool near_presentable_ready = false)
{
  if (!enter_gate_active || !underfeet_present)
  {
    return false;
  }
  if (visibility_debt <= 0)
  {
    return true;
  }
  return near_presentable_ready;
}

/// Phase 5.5.1: async that blocks enter ring is near-band only (not full spawn R).
inline int EnterMeshAsyncBlockRadiusChunks(int spawn_radius_chunks)
{
  constexpr int kNearPresentableAsyncR = 2;
  if (spawn_radius_chunks < 0)
  {
    return kNearPresentableAsyncR;
  }
  return spawn_radius_chunks < kNearPresentableAsyncR ? spawn_radius_chunks
                                                      : kNearPresentableAsyncR;
}

/// Phase 5.4.1: Quiesce MUST NOT bypass FOV presentable settle when debt>0
/// (manual 075706 live_blockers + visibility_debt=81).
inline bool EnterVisDebtAllowsExitBypass(int visibility_debt)
{
  return visibility_debt <= 0;
}

/// Phase 5.6.1 / 5.7R4: PresentableCatchUp latch clear after SoftDefer stuck
/// clear. Debt=0 still clears (hinterland drained). Phase 5.7R4: debt>0 clears
/// only on real IsEnterUnderfeetPresentReady (no FocusMissingMesh==0 OR).
/// Ring-ready alone still does NOT clear while debt>0 and underfeet fail.
inline bool EnterPresentableCatchUpClear(int soft_owned_no_gpu, int soft_stuck,
                                         int visibility_debt,
                                         int /*ring_not_ready*/,
                                         int /*focus_missing*/, bool underfeet)
{
  if (soft_owned_no_gpu > 0 || soft_stuck > 0)
  {
    return false;
  }
  if (visibility_debt <= 0)
  {
    return true;
  }
  // Honest underfeet ownership — hinterland debt heals via cruise, not via
  // miss=0 false-clear that killed latch gates (R3 irony).
  return underfeet;
}

/// Phase 5.7R4: before soft_force wall, carve underfeet Dirty/FirstMesh
/// (no AbortDrip / force-wall raise).
inline bool ShouldCarveUnderfeetBeforeSoftForce(bool underfeet_present,
                                                double elapsed_ms,
                                                int force_ingame_ms,
                                                int carve_lead_ms = 8000)
{
  if (underfeet_present || force_ingame_ms <= 0)
  {
    return false;
  }
  const double carve_at =
      static_cast<double>(std::max(0, force_ingame_ms - carve_lead_ms));
  return elapsed_ms >= carve_at;
}

/// Phase 5.7R5: soft_force settle only when underfeet presentable (no
/// soft_force+UF=0 PRODUCT_FAIL). Wall may still force InGame without that
/// settle_reason.
inline bool ShouldAllowEnterSoftForceSettle(bool underfeet_present)
{
  return underfeet_present;
}

/// Phase 5.6.1: skip MarkDirty only when PendingGpu owns OR mesh+VisualReady.
/// Mesh present but !VisualReady must remesh to drain lit debt.
inline bool EnterCatchUpSkipMarkBecauseMeshOwned(bool has_mesh_satisfying,
                                                 bool pending_gpu_apply,
                                                 bool column_visual_ready)
{
  if (pending_gpu_apply)
  {
    return true;
  }
  return has_mesh_satisfying && column_visual_ready;
}

inline bool EnterRingReadyForExit(bool ring_ready, bool session,
                                  bool underfeet, int gpu_pending,
                                  bool underfeet_mesh_ok, int visibility_debt)
{
  return ring_ready ||
         (session && underfeet && gpu_pending <= 0 && underfeet_mesh_ok &&
          EnterVisDebtAllowsExitBypass(visibility_debt));
}

/// Soft abort walls still force via soft_exit_cap / abort_underfeet elsewhere.
/// Quiesce is intentionally absent from this OR.
inline bool EnterVisibilityReadyForExit(bool visibility_ready, bool session,
                                        bool underfeet, int fov_debt,
                                        int gpu_pending, bool abort_drain,
                                        double elapsed_ms, int abort_ms,
                                        int visibility_debt)
{
  if (visibility_ready)
  {
    return true;
  }
  return session && underfeet && fov_debt <= 0 && gpu_pending <= 0 &&
         EnterVisDebtAllowsExitBypass(visibility_debt) &&
         (abort_drain || elapsed_ms >= static_cast<double>(abort_ms));
}

/// Hide FullyDark in enter ring — ColPipe P7: keep-until-replace; never blank.
/// LitRing: enter FullyDark → hole until lit drawable or settled true-dark.
inline bool ShouldHideEnterFullyDark(bool fully_dark, bool /*pending*/,
                                     bool /*stale_field*/,
                                     bool has_lit_drawable, bool true_dark)
{
  if (!fully_dark || has_lit_drawable || true_dark)
  {
    return false;
  }
  return true;
}

/// Load MeshWarmup must not FirstMesh/Dirty spawn ring while relight is deferred.
inline bool ShouldSkipSpawnMeshWhileRelightDeferred(bool lighting_relight_deferred,
                                                    int64_t horiz)
{
  return lighting_relight_deferred && horiz <= kVisualStageLitDrawableHoriz;
}

/// Era34 P0: create-bar SoftDefer settle radius (near FOV); ring 3–4 InGame.
inline int CreateNearFovSoftDeferRadiusChunks()
{
  return 2;
}

/// Era34 P0: soft leave PrepareView after underfeet lit (ms wall).
inline int CreateSpawnWarmupSoftWallMs()
{
  return 12000;
}

/// Era34 P0: hard safety leave PrepareView (ms wall).
inline int CreateSpawnWarmupHardWallMs()
{
  return 20000;
}

/// Era34 P0: tick safety ceiling (≪ Era33 1800).
inline int CreateSpawnWarmupMaxTicks()
{
  return 360;
}

/// Era34 P0: debt_frac = clamp(debt / max(1, denom), 0, 1).
inline float CreateBarDebtFraction(int debt, int denom)
{
  const int d = std::max(1, denom);
  const float frac =
      static_cast<float>(std::max(0, debt)) / static_cast<float>(d);
  return std::min(1.0f, std::max(0.0f, frac));
}

/// Era34 P0: soft leave only after underfeet LitDrawable ready.
inline bool ShouldSoftLeaveCreateSpawnWarmup(bool underfeet_lit_ready,
                                             double elapsed_ms)
{
  return underfeet_lit_ready &&
         elapsed_ms >= static_cast<double>(CreateSpawnWarmupSoftWallMs());
}

/// Era34 P0: hard leave on wall or tick ceiling.
inline bool ShouldHardLeaveCreateSpawnWarmup(double elapsed_ms, int ticks)
{
  return elapsed_ms >= static_cast<double>(CreateSpawnWarmupHardWallMs()) ||
         ticks >= CreateSpawnWarmupMaxTicks();
}

/// Era29 I-E1: underfeet still needs visual warmup when neither lit drawable
/// nor keep-prior GPU is available.
inline bool EnterUnderfeetNeedsLitDrawable(bool has_lit_drawable,
                                           bool keep_prior_gpu)
{
  return !has_lit_drawable && !keep_prior_gpu;
}

/// Era22 / ColPipe: underfeet_need = feet column only (priority/lease).
/// Neighbor hole or PendingLight in r≤1 must NOT latch need when the feet
/// column itself is OK — that remeshed player+nearest forever (manual 175310).
inline bool UnderfeetNeedUrgent(bool missing_feet_column, bool pending_feet,
                                bool underfeet_undrawn)
{
  return missing_feet_column || pending_feet || underfeet_undrawn;
}

/// Streaming pressure / load caps: feet column only (Chebyshev r=0 mesh +
/// pending on focus xz). incomplete_camera_column is the feet ground column.
inline bool FeetColumnUnderfeetNeed(bool incomplete_camera_column,
                                    bool missing_feet_mesh,
                                    bool pending_feet_light)
{
  return incomplete_camera_column || missing_feet_mesh || pending_feet_light;
}

/// Era29 I-E4: SoftDefer empty underfeet needs FirstMesh ownership on bar.
inline bool EnterSoftDeferEmptyNeedsFirstMesh(bool empty_or_held, bool underfeet)
{
  return empty_or_held && underfeet;
}

/// Era29 I-E2: always run budgeted TickEnterStreamingWarmup on progress bar
/// even after cooperative spawn prepare (no MarkAllDirty).
inline bool ShouldRunEnterStreamingWarmupDespiteSpawnPrepared(
    bool /*spawn_prepared*/)
{
  return true;
}

/// A historical prepared flag cannot suppress consumers while current work or
/// presentation debt remains. Keep the existing GPU storage; drain CPU work.
inline bool ShouldDrainPreparedEnterWarmup(bool spawn_prepared, bool live_work,
                                           bool visibility_ready,
                                           bool underfeet_present,
                                           bool required_presentation_ready)
{
  return !spawn_prepared || live_work || !visibility_ready ||
         !underfeet_present || !required_presentation_ready;
}

/// Era29 I-E5: soft enter_app budget ms (KEEP Era20 ~100; allow ≤200).
inline int EnterVisualWarmupAppUpdateSoftMs()
{
  return 200;
}

/// Era29 P4: opaque cmd swing above this on stop/enter ⇒ churn regress soft.
inline int EnterOpaqueChurnSoftMax()
{
  return 200;
}

/// Era29 P3: Capture witness pin frames after PrepareEnterGameSession (vs Era27 T=8).
inline int EnterSpawnCapturePinFrames()
{
  return 16;
}

/// Era29 P3: near FOV CollectFullyDark must not skip on PendingLight alone —
/// report VB honesty so RelightThenMesh dual-queue stays visible (091332).
inline bool CollectFullyDarkShouldSkipForOwnership(int64_t horiz,
                                                   bool has_relight_or_pending,
                                                   int near_honesty_r = 1)
{
  if (horiz <= near_honesty_r)
  {
    return false;
  }
  return has_relight_or_pending;
}

/// Era29 P3: far Unlit (horiz>near_r) with drawable already uploaded — after
/// lit prefer RemeshAfterApply, not MarkDirty remesh-on-lit storm.
inline bool ShouldDampFarUnlitRemeshOnLit(bool has_drawable, int64_t horiz,
                                         int near_r = 2)
{
  return has_drawable && horiz > near_r;
}

/// Era29 P4: idle/stop with live drawable → RemeshAfterApply only (opaque churn).
inline bool ShouldRemeshAfterApplyOnlyOnIdleDrawable(bool idle_or_suppress,
                                                     bool has_drawable)
{
  return idle_or_suppress && has_drawable;
}

/// Era36 B1: visible surface cy-band (surface_cy-1 .. surface_cy+3).

} // namespace cutum
