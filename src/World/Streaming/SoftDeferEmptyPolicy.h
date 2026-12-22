#pragma once
// BUDGET_MS: 0.05  // softdefer_empty_own+prep_softdefer_pre med (fly-heavy 233454)

#include "World/Streaming/VisualStagePolicy.h"

#include <algorithm>
#include <cstdint>

namespace cutum
{

/// Era20: SoftDefer empty placeholder → FirstMesh ticket (pure policy).
/// HasGreedy && !Drawable && solid && !in-flight work.
inline bool IsSoftDeferEmptyPlaceholder(bool has_greedy, bool has_drawable,
                                        bool is_dirty, bool pending_gpu,
                                        bool inflight, bool any_solid)
{
  if (has_drawable || pending_gpu || inflight || is_dirty)
  {
    return false;
  }
  if (!has_greedy || !any_solid)
  {
    return false;
  }
  return true;
}

/// Stuck SoftDefer empty → ColumnFlow FirstMesh while FOV miss OR in-focus
/// SoftDefer-held undrawn (Era32 P3: black-as-hole after LitDrawable ring).
inline bool ShouldEnqueueSoftDeferEmptyFirstMesh(bool empty_placeholder,
                                                 int64_t horiz,
                                                 bool missing_visible_mesh,
                                                 bool in_focus = false)
{
  (void)horiz;
  if (!empty_placeholder)
  {
    return false;
  }
  return missing_visible_mesh || in_focus;
}

/// Era20 I-M2: Imm/Force Dirty escape when miss and async dead (ignore wall).
inline bool ShouldColdAsyncImmEscape(bool missing_visible_mesh, int mesh_async)
{
  return missing_visible_mesh && mesh_async < 2;
}

/// Era22 I-S1: SoftDefer must not drop/park !Drawable FirstMesh without a
/// schedule under miss-class or in-focus (place-to-reveal / SoftDeferHeld SLA).
inline bool ShouldScheduleFirstMeshUnderSoftDefer(bool has_drawable,
                                                  bool miss_or_in_focus,
                                                  int64_t horiz = -1,
                                                  int protect_horiz = 8)
{
  if (has_drawable)
  {
    return false;
  }
  if (miss_or_in_focus)
  {
    return true;
  }
  return horiz >= 0 && horiz <= protect_horiz;
}

/// Era22 I-S2: SoftDeferHeld side-set counts as repair progress for no_ticket
/// honesty (Hide⇒Ticket).
inline bool SoftDeferHeldCountsAsRepairProgress(bool soft_defer_held)
{
  return soft_defer_held;
}

/// Era22 I-V3: VB ticket collect radius. Count uses full focus; under miss
/// collect must not clamp to r≤2 while no_ticket orphans exist.
inline int VisibleBlackTicketCollectRadius(int focus_radius,
                                           bool missing_visible_mesh,
                                           bool visible_black_no_ticket)
{
  const int r = std::max(0, focus_radius);
  if (visible_black_no_ticket || !missing_visible_mesh)
  {
    return r;
  }
  return std::min(2, r);
}

/// Era22 I-V3: enqueue nearest no_ticket VB repair while async has headroom.
inline bool ShouldEnqueueNearestVbNoTicket(bool visible_black_no_ticket,
                                           bool async_ok)
{
  return async_ok && visible_black_no_ticket;
}

/// Era22 I-M8: miss witness age (periods ≈2s) ⇒ PreferKick + admit bump.
/// I9-D3: nh≤1 moving — SLA at 1 period instead of 2.
inline bool ShouldMissTimeSlaKick(bool missing_visible_mesh,
                                  int miss_age_periods,
                                  int sla_periods = 2,
                                  int64_t miss_horiz = 99,
                                  bool moving = false)
{
  if (!missing_visible_mesh)
  {
    return false;
  }
  const int sla =
      (moving && miss_horiz >= 0 && miss_horiz <= 2) ? 1 : sla_periods;
  return miss_age_periods >= sla;
}

/// I15-D1: rim witness latched (missing but not visual_holes) — force finalize.
inline bool ShouldForceMissFinalizeOnTelemetryMismatch(
    bool focus_missing_mesh, bool visual_holes, int64_t miss_horiz,
    int mismatch_frames, int mismatch_thresh = 30)
{
  return focus_missing_mesh && !visual_holes && miss_horiz >= 3 &&
         miss_horiz <= 4 && mismatch_frames > mismatch_thresh;
}

/// I15-D2: stand witness stuck — force finalize even when miss_horiz outside rim band.
inline bool ShouldForceMissFinalizeOnStandWitnessStuck(
    bool moving, bool focus_missing_mesh, int miss_witness_age_frames,
    int age_thresh = 180)
{
  return !moving && focus_missing_mesh && miss_witness_age_frames > age_thresh;
}

/// Closeout F: schedule floor folded into pools — always 0.
inline int AsyncScheduleFloorUnderMiss(bool /*miss_or_unfinished_visual*/)
{
  return 0;
}

/// Era23 I-V6: SoftDeferHeld must not count as void-heal progress while the
/// column still has fully-dark faces (Collect skip masked void on 172232).
inline bool SoftDeferHeldCountsAsVoidProgress(bool soft_defer_held,
                                              bool has_fully_dark_face)
{
  if (has_fully_dark_face)
  {
    return false;
  }
  return soft_defer_held;
}

/// Era23 I-V4 / Era31 I-T1: reserve Relight slots for void>T, miss+void, or VB.
inline bool ShouldReserveVoidRelightSlots(int dark_face_void_near_n,
                                          int visible_black_n,
                                          bool missing_visible_mesh,
                                          int void_threshold = 200)
{
  if (dark_face_void_near_n > void_threshold)
  {
    return true;
  }
  if (visible_black_n > 0)
  {
    return true;
  }
  return missing_visible_mesh && dark_face_void_near_n > 0;
}

/// Era23 I-V4: void collect cap independent of no_ticket nearest-N=1–2.
inline int VoidRelightCollectCap(int repair_cap, bool void_pressure)
{
  const int base = std::max(1, repair_cap);
  if (void_pressure)
  {
    return std::max(base, std::min(4, std::max(2, repair_cap)));
  }
  return base;
}

/// Era23 I-V5: NotePendingLight when enqueueing void Relight (not only Dispatch).
inline bool ShouldNotePendingLightOnVoidEnqueue(bool fully_dark_or_no_sky)
{
  return fully_dark_or_no_sky;
}

/// Era23 I-M9: PreferKick miss witness every miss-frame in FirstMesh class
/// (do not wait age≥2 periods).
/// Miss Ownership SLA P3: coverage sticky (SoftDeferEmpty owned / clnm) also
/// PreferKick even outside mh/cy FirstMesh class (ocean rim sticky).
inline bool ShouldPreferKickMissWitnessEarly(bool missing_visible_mesh,
                                             bool miss_first_mesh_class,
                                             bool coverage_sticky_owned = false)
{
  return missing_visible_mesh &&
         (miss_first_mesh_class || coverage_sticky_owned);
}

/// FZ2.7-P16 U1 / SRBR-P0.2: underfeet/near nh≤2 FirstMesh pin — cruise and
/// idle (no !moving gate). miss_horiz is Chebyshev to focus ground.
inline bool ShouldPinIsolatedMissUnderfeet(bool found_nearest_missing,
                                           int64_t miss_horiz)
{
  return found_nearest_missing && miss_horiz >= 0 && miss_horiz <= 2;
}

/// SRBR-P0.2: spawn-ring catch-up pins nh≤enter work radius (fz-cold-enter).
inline bool ShouldPinIsolatedMissSpawnRing(bool spawn_catch_up,
                                           bool found_nearest_missing,
                                           int64_t miss_horiz,
                                           bool enter_session_active = false)
{
  if (enter_session_active)
  {
    return false;
  }
  return spawn_catch_up && found_nearest_missing && miss_horiz >= 0 &&
         miss_horiz <= kVisualStageLitDrawableHoriz;
}

/// Hold nh≤2 miss witness while the pinned slice is still greedy-missing.
inline bool ShouldHoldNearMissWitness(int64_t pinned_horiz, bool still_missing)
{
  return still_missing && pinned_horiz >= 0 &&
         pinned_horiz <= kVisualStageNearFovHoriz;
}

struct EnterMeshBurstDebt
{
  int ring_not_ready{0};
  int unfinished_visual{0};
  int visibility_debt{0};
  int64_t pending_light{0};
  bool focus_missing_mesh{false};

  bool Clear() const
  {
    return ring_not_ready <= 0 && unfinished_visual <= 0 &&
           visibility_debt <= 0 && pending_light <= 0 && !focus_missing_mesh;
  }
};

/// The burst after entering a world lasts a number of frames that had time for
/// meshing. Its own dense readiness scans can take the whole streaming budget
/// on a slow machine, so without the second rule such a frame never came and
/// the burst never ended. With nothing left to build it runs out anyway.
inline bool ShouldTickEnterMeshBurst(double remain_general_ms,
                                     bool miss_carve_out,
                                     const EnterMeshBurstDebt &debt)
{
  return remain_general_ms > 0.0 || miss_carve_out || debt.Clear();
}

/// Columns near the player that wait for light go first while the ring is still
/// being entered, and whenever the player stands: flowing water keeps asking
/// for light, and in flight the budget belongs to new columns.
inline bool ShouldBoostFocusRelight(bool entering, bool moving,
                                    int64_t pending_light_focus,
                                    bool frame_ok)
{
  return (entering || !moving) && pending_light_focus > 0 && frame_ok;
}

/// Enter burst: heal pinned underfeet/near miss every frame (miss_stuck SLA).
inline bool ShouldBurstHealPinnedMiss(bool focus_missing_mesh, int64_t miss_horiz,
                                      bool enter_burst, bool spawn_catch_up)
{
  return focus_missing_mesh && miss_horiz >= 0 && miss_horiz <= 1 &&
         (enter_burst || spawn_catch_up);
}

/// TD-ARCH-021: spawn-ring catch-up must run during enter fly (fz-cold-enter).
inline bool ShouldRunSpawnRingCatchUpHeal(bool spawn_catch_up, bool moving_fast,
                                          bool underfeet_miss,
                                          bool enter_session_active = false)
{
  if (enter_session_active)
  {
    return false;
  }
  if (!spawn_catch_up && !underfeet_miss)
  {
    return false;
  }
  return !moving_fast || spawn_catch_up || underfeet_miss;
}

/// I8-D1: moving nh≤1 miss — renew ColumnFlow FirstMesh every frame (budget axis).
inline bool ShouldRenewMovingNearMissFirstMesh(bool moving,
                                               bool focus_missing_mesh,
                                               int64_t miss_horiz,
                                               bool no_drawable_on_witness)
{
  return moving && focus_missing_mesh && no_drawable_on_witness &&
         miss_horiz >= 0 && miss_horiz <= 1;
}

/// I10-C2: moving nh==0 undrawn miss — pin every frame (D1 completion).
inline bool ShouldRenewMovingNearMissNh0EveryFrame(
    bool moving, bool focus_missing_mesh, int64_t miss_horiz,
    bool no_drawable_on_witness)
{
  return moving && focus_missing_mesh && no_drawable_on_witness &&
         miss_horiz == 0;
}

/// FZ2.7-P16 U2: column-owned FirstMesh on miss witness (nh≤2, !drawable).
inline bool ShouldEnqueueWitnessOwnedFirstMesh(bool focus_missing_mesh,
                                               int64_t miss_horiz,
                                               bool no_drawable_on_witness)
{
  if (!focus_missing_mesh || !no_drawable_on_witness)
  {
    return false;
  }
  return miss_horiz >= 0 && miss_horiz <= 4;
}

/// SRBR-P0: Dirty only for resident chunks (!HasChunk = ghost thrash, 112418).
inline bool ShouldAdmitResidentDirty(bool has_chunk) { return has_chunk; }

inline bool ShouldPruneGhostDirtyCoord(bool has_chunk) { return !has_chunk; }

/// Bulk prune per emerge/rebuild tick (schedule RemoveAt×54/frame is the tax).
inline int GhostDirtyPruneCapPerTick(bool visual_holes)
{
  return visual_holes ? 64 : 24;
}

/// SRBR-P0: sticky underfeet/near miss FirstMesh only when the slice is loaded.
/// I11-A3: moving rim nh≤4 also gets column-owned witness FirstMesh.
inline bool ShouldGuaranteeResidentWitnessFirstMesh(bool has_chunk,
                                                    bool no_drawable,
                                                    int64_t miss_horiz,
                                                    bool moving = false)
{
  if (!has_chunk || !no_drawable || miss_horiz < 0)
  {
    return false;
  }
  if (miss_horiz <= 1)
  {
    return true;
  }
  return moving && miss_horiz <= 4;
}

/// I13-B1: rim witness retire age (frames) — was 600 in I12-A4.
constexpr int kRimMissWitnessRetireAgeFrames = 300;

/// I12-A4 / I13-B1: retire stale rim witness when latch persists past SLA.
/// Rim unfinished≤3 is witness artifact (182310); do not require unfinished==0.
inline bool ShouldRetireStaleRimMissWitness(
    int64_t miss_horiz, int unfinished_visual, bool drawable_witness,
    int miss_witness_age_frames, int column_loaded_no_mesh_n,
    int max_unfinished_for_retire = 3)
{
  if (miss_horiz < 3 || drawable_witness || column_loaded_no_mesh_n > 0)
  {
    return false;
  }
  if (miss_witness_age_frames <= kRimMissWitnessRetireAgeFrames)
  {
    return false;
  }
  return unfinished_visual <= max_unfinished_for_retire;
}

/// I11-A1: schedule_ok positive but witness still !drawable — completion drain.
inline bool ShouldEscalateMissWitnessCompletionDrain(
    bool focus_missing_mesh, int64_t miss_horiz, int schedule_ok_n,
    bool no_drawable_witness, int miss_witness_age_frames, int age_thresh = 60)
{
  return focus_missing_mesh && miss_horiz >= 0 && miss_horiz <= 4 &&
         schedule_ok_n >= 1 && no_drawable_witness &&
         miss_witness_age_frames > age_thresh;
}

/// I11-A1: skip re-pin when GPU drain already owns witness slice.
inline bool ShouldSkipMissPinWhileGpuDrainOwns(bool already_owned,
                                              bool gpu_extract_or_pending_apply)
{
  return already_owned && gpu_extract_or_pending_apply;
}

/// SRBR-P0.2 / ColPipe P4: one miss owner — Dirty, RAA, Inflight, SoftDeferHeld,
/// PendingGpu, or FirstMesh ticket. Dual MarkDirty+Enqueue refeed forever.
/// has_drawable_greedy_mesh=false: RAA/Dirty without drawable is not owned.
inline bool MissSliceAlreadyOwned(bool dirty, bool remesh_after_apply,
                                  bool inflight, bool soft_defer_held,
                                  bool pending_gpu, bool first_mesh_ticket,
                                  bool has_drawable_greedy_mesh = true)
{
  if (!has_drawable_greedy_mesh)
  {
    return first_mesh_ticket || inflight || pending_gpu;
  }
  return dirty || remesh_after_apply || inflight || soft_defer_held ||
         pending_gpu || first_mesh_ticket;
}

/// SoftDeferHeld owns Hide⇒Ticket — refresh ticket only, never MarkDirty.
inline bool MissSliceSoftDeferOwns(bool soft_defer_held)
{
  return soft_defer_held;
}

/// Phase 5.6.3: PreferKick empty PendingGpu is not progress — remesh instead.
inline bool ShouldRemeshMissWitnessEmptyGpu(bool focus_missing, bool pending_gpu,
                                            int miss_witness_age,
                                            int age_sla_frames = 60)
{
  return focus_missing && !pending_gpu && miss_witness_age >= age_sla_frames;
}

/// Phase 5.7R2: underfeet nh≤1 remesh SLA 8/15; rim KEEP stand 30 / cruise 60.
inline int MissWitnessRemeshAgeSla(bool moving, int64_t miss_horiz = 99)
{
  if (miss_horiz >= 0 && miss_horiz <= 1)
  {
    return moving ? 15 : 8;
  }
  return moving ? 60 : 30;
}

/// Phase 5.7R2: empty-gpu remesh once per miss episode (edge), not every frame.
inline bool ShouldRemeshMissWitnessEmptyGpuEdge(
    bool focus_missing, bool pending_gpu, int miss_witness_age,
    int age_sla_frames, bool already_dirty, bool fm_ticket,
    bool remeshed_latched)
{
  if (remeshed_latched || already_dirty || fm_ticket)
  {
    return false;
  }
  return ShouldRemeshMissWitnessEmptyGpu(focus_missing, pending_gpu,
                                         miss_witness_age, age_sla_frames);
}

/// Phase 5.7R: stuck remesh under schedule_ok==0 — already-owned gate; first
/// stuck frame remeshes once, then same SLA as empty-gpu path (no every-frame Mark).
inline bool ShouldRemeshMissWitnessStuck(bool focus_missing,
                                         bool schedule_ok_zero,
                                         bool pending_gpu, bool already_dirty,
                                         bool fm_ticket, int miss_witness_age,
                                         int age_sla_frames,
                                         int miss_stuck_run_frames = 0)
{
  if (!focus_missing || !schedule_ok_zero || pending_gpu)
  {
    return false;
  }
  if (already_dirty || fm_ticket)
  {
    return false;
  }
  if (miss_stuck_run_frames <= 0)
  {
    return true;
  }
  return miss_witness_age >= age_sla_frames;
}

/// Phase 5.7R2: SoftDefer empty underfeet (Cheb≤1) — heal without age wait.
inline bool ShouldSoftDeferEmptyUnderfeetFastHeal(int64_t horiz)
{
  return horiz >= 0 && horiz <= 1;
}

/// Phase 5.7R3: rate-limit SoftDefer underfeet MarkDirty storms (≥8 frames).
inline bool ShouldSoftDeferUnderfeetMarkCooldownOk(uint64_t last_mark_frame,
                                                   uint64_t now_frame,
                                                   uint64_t cooldown_frames = 8)
{
  if (last_mark_frame == 0)
  {
    return true;
  }
  return now_frame >= last_mark_frame &&
         (now_frame - last_mark_frame) >= cooldown_frames;
}

/// Phase 5.7R6: carve + schedule_ok=0 — allow Mark every 2f (not global cd<8f).
inline bool ShouldSoftDeferFocusLitMarkCooldownOk(uint64_t last_mark_frame,
                                                 uint64_t now_frame,
                                                 bool carve_schedule_starved,
                                                 uint64_t cooldown_frames = 8)
{
  if (carve_schedule_starved)
  {
    return ShouldSoftDeferUnderfeetMarkCooldownOk(last_mark_frame, now_frame, 2);
  }
  return ShouldSoftDeferUnderfeetMarkCooldownOk(last_mark_frame, now_frame,
                                                  cooldown_frames);
}

/// Phase 5.7R2 / 5.7R4: skip O(R²) CollectStaleDark when VB counts plateau.
/// Phase 5.7R4: fifo≥16 allows skip even under vb_dirty_consumed (VB drain =
/// ticketed Apply/MarkRelit — not Collect+Enqueue storm).
inline bool ShouldSkipStaleCollectOnVbPlateau(int vb_pub, int vb_pub_prev,
                                               int no_ticket, int no_ticket_prev,
                                               bool vb_dirty_consumed,
                                               bool cooldown_ok,
                                               int relight_fifo_n = 0,
                                               int fifo_backpressure = 16)
{
  if (relight_fifo_n >= fifo_backpressure)
  {
    return true;
  }
  if (vb_dirty_consumed)
  {
    return false;
  }
  if (!cooldown_ok)
  {
    return true;
  }
  return vb_pub == vb_pub_prev && no_ticket == no_ticket_prev && no_ticket < 8;
}

/// Phase 5.7.2: PreferKick only when a PendingGpu apply exists.
inline bool ShouldPreferKickMissWitnessGpu(bool pending_gpu_apply)
{
  return pending_gpu_apply;
}

/// Phase 5.7R5: SoftDefer rim under Relight BP → Dirty+FirstMesh only
/// (no RelightThenMesh / void Note — 170947 SoftDefer stuck under fifo starve).
inline bool ShouldSoftDeferRimRelightUnderFifoPressure(int relight_fifo_n,
                                                       int64_t horiz,
                                                       int fifo_backpressure = 16)
{
  if (horiz <= 1)
  {
    return false; // underfeet KEEP: FM path only (existing)
  }
  return relight_fifo_n >= fifo_backpressure;
}

/// Phase 5.7R6: SoftDefer empty parallel Relight — never when owned_no_gpu/stuck
/// or underfeet; rim still blocked under fifo BP (Relight owns ColumnFlow carve).
inline bool ShouldSoftDeferEmptyAllowParallelRelight(int64_t horiz,
                                                     int relight_fifo_n,
                                                     bool owned_no_gpu_or_stuck,
                                                     int fifo_backpressure = 16)
{
  if (owned_no_gpu_or_stuck || ShouldSoftDeferEmptyUnderfeetFastHeal(horiz))
  {
    return false;
  }
  return !ShouldSoftDeferRimRelightUnderFifoPressure(relight_fifo_n, horiz,
                                                     fifo_backpressure);
}

/// SoftDeferHeld ticket-only while SoftDefer still owns publication.
/// SoftDefer lifted → transfer to one Dirty (never Held+ticket orphan).
inline bool ShouldTransferSoftDeferHeldToDirty(bool soft_defer_held,
                                               bool soft_defer_still_active)
{
  return soft_defer_held && !soft_defer_still_active;
}

/// Intentional occluded empty: GpuResident 0-quad after SoftDefer lift publish.
/// SoftDefer sticky empty (Held / defer still ON) must stay !ready (I-M3).
inline bool IsIntentionalOccludedEmptyReady(bool has_greedy, bool has_drawable,
                                            bool gpu_resident, int gpu_quad_count,
                                            bool soft_defer_held,
                                            bool defer_until_lit)
{
  if (!has_greedy || has_drawable || soft_defer_held || defer_until_lit)
  {
    return false;
  }
  return gpu_resident && gpu_quad_count == 0;
}

/// CPU-published occluded empty while I-R1 keeps live SSBO (!GpuResident or
/// stale GpuQuadCount). SoftDefer sticky empty must stay !ready (I-M3).
inline bool IsCpuPublishedOccludedEmptyReady(bool has_greedy, bool has_drawable,
                                             bool cpu_batches_empty,
                                             bool soft_defer_held,
                                             bool defer_until_lit)
{
  if (!has_greedy || has_drawable || soft_defer_held || defer_until_lit ||
      !cpu_batches_empty)
  {
    return false;
  }
  return true;
}

/// Repair passes may skip an unchanged published mesh only when it satisfies
/// the column, including an intentional occluded zero-quad result. An empty
/// placeholder with outstanding geometry/coverage/executor work is not enough.
inline bool ShouldSkipRedundantRepairForPublishedMesh(bool has_satisfying_mesh)
{
  return has_satisfying_mesh;
}

/// EnterLitQuiesce + SoftDefer still active: one Dirty owner (not Held park).
inline bool ShouldEnterSoftDeferEmptyTransferDirty(bool enter_lit_quiesce,
                                                   bool defer_until_lit)
{
  return enter_lit_quiesce && defer_until_lit;
}

/// Mesh pipeline owns the slice — no second Enqueue/MarkDirty.
inline bool MissSlicePipelineOwns(bool dirty, bool remesh_after_apply,
                                  bool inflight, bool pending_gpu)
{
  return dirty || remesh_after_apply || inflight || pending_gpu;
}

/// Pin may MarkDirty only when nothing owns the slice yet.
inline bool ShouldPinIsolatedMissMarkDirty(bool resident, bool already_owned,
                                           bool column_ready)
{
  return resident && !already_owned && !column_ready;
}

/// SRBR-P0.2: under enter gate/quiesce, miss_undrawn must not RAA-park holes
/// (dirty=0 orphan). Force one Dirty owner instead.
inline bool ShouldForceEnterHoleDirty(bool enter_lit_quiesce,
                                      bool enter_gpu_quiesce_drain)
{
  return enter_lit_quiesce || enter_gpu_quiesce_drain;
}

/// SRBR-P0.2: under enter, sticky Inflight on !drawable must not RemoveAt Dirty.
inline bool ShouldKeepEnterHoleDirtyDespiteInflight(bool enter_hole_force,
                                                    bool has_drawable)
{
  return enter_hole_force && !has_drawable;
}

/// Only a proved current terminal publication can make queued work redundant.
/// A priority repair or stale predecessor remains a real section obligation.
inline bool ShouldPruneEnterPhantomDirtyCoord(bool enter_terminal_held,
                                              bool has_chunk,
                                              bool publication_current,
                                              bool priority_repair)
{
  return !has_chunk ||
         (enter_terminal_held && publication_current && !priority_repair);
}

/// Era23 P2: SoftDefer empty PreferKick only when GPU queue is stuck on the
/// same coord (not empty placeholder apply storm).
inline bool ShouldPreferKickSoftDeferEmptyStuck(bool soft_defer_empty,
                                                bool missing_visible_mesh,
                                                bool queued_or_kicked_stuck,
                                                int age_frames = 0,
                                                bool has_drawable = false)
{
  if (has_drawable)
  {
    return false;
  }
  if (soft_defer_empty && missing_visible_mesh && queued_or_kicked_stuck)
  {
    return true;
  }
  return soft_defer_empty && missing_visible_mesh && age_frames >= 15;
}

/// Era23 I-P1: SoftDefer empty / !Drawable place column needs FirstMesh SLA.
inline bool ShouldForceFirstMeshOnPlaceHole(bool soft_defer_empty_or_undrawn,
                                            bool near_or_underfeet)
{
  return soft_defer_empty_or_undrawn && near_or_underfeet;
}

/// Era24 I-E2: SoftDefer empty under FOV miss/focus needs FirstMesh ownership
/// until Drawable (Hide⇒Ticket).
inline bool SoftDeferEmptyNeedsFirstMeshOwnership(bool empty_placeholder,
                                                  bool miss_or_in_focus)
{
  return empty_placeholder && miss_or_in_focus;
}

/// Era24 I-E4: SoftDefer empty age (frames) ⇒ escalate PreferKick/Capture.
/// Era32/33: tighter SLA under FOV miss — 15 frames (~0.25s @60) vs 30
/// (miss_stuck 28–54s / holes≈1.0 when PreferKick waited too long).
inline bool ShouldEscalateSoftDeferEmptyAge(int age_frames,
                                            int sla_frames = 15)
{
  return age_frames >= sla_frames;
}

/// Phase 5.5.2: Owned SoftDefer empty without PendingGpu must not silent-no-op.
inline bool SoftDeferEmptyInvalidateOwnedWithoutProgress(bool owned,
                                                         bool gpu_queued,
                                                         int age_frames,
                                                         bool has_drawable,
                                                         int sla_frames = 15)
{
  if (!owned || has_drawable || gpu_queued)
  {
    return false;
  }
  return age_frames >= sla_frames;
}

/// Era24 I-E3: SoftDefer empty heal is FirstMesh-class only (not Remesh/Relight).
enum class SoftDeferEmptyHealKind : uint8_t
{
  FirstMesh = 0
};

inline SoftDeferEmptyHealKind SoftDeferEmptyHealKindOf()
{
  return SoftDeferEmptyHealKind::FirstMesh;
}

/// Era39: SoftDefer-hidden neighbor (loaded solid, no drawable / SoftDefer
/// empty or Held) must not occlude faces of a ready chunk.
inline bool IsSoftDeferHiddenNeighbor(bool neighbor_chunk_loaded,
                                      bool neighbor_visually_drawable,
                                      bool soft_defer_empty_or_held)
{
  if (!neighbor_chunk_loaded || neighbor_visually_drawable)
  {
    return false;
  }
  return soft_defer_empty_or_held;
}

/// Phase 5.7R7: cadence O(N) DropRemesh / far schedule walks while moving
/// with schedule_ok>0. Never sheds the whole schedule_policy under
/// FocusMissing — only skips heavy walks on non-cadence frames.
/// force: miss_horiz≤1, focus XZ change, Dirty surge, VB edge.
/// Phase 5.7R7.1: broaden force — focus_missing / miss_h≤2 / schedule_ok<4.
inline bool ShouldForceScheduleHeavyWalk(bool focus_missing, int64_t miss_horiz,
                                         int schedule_ok_prior,
                                         bool focus_xz_changed,
                                         double dirty_delta_frac)
{
  return focus_missing || miss_horiz <= 2 || schedule_ok_prior < 4 ||
         focus_xz_changed || dirty_delta_frac > 0.25;
}

inline bool ShouldCadenceScheduleHeavyWalk(bool moving, int schedule_ok,
                                           uint32_t frame, int cadence = 4,
                                           bool force = false)
{
  if (!moving)
  {
    return true;
  }
  if (schedule_ok <= 0)
  {
    return true;
  }
  if (force)
  {
    return true;
  }
  if (cadence <= 1)
  {
    return true;
  }
  return (frame % static_cast<uint32_t>(cadence)) == 0u;
}

} // namespace cutum
