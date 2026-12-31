#pragma once

#include "World/Streaming/MeshWorkDualLanePolicy.h"

namespace cutum
{
struct MeshWorkAdmissionState
{
  int admission_carve_remain{0};
  int hole_drain_reenter_cd{0};
  int hole_drain_fm_fed_frames{0};
  int hole_drain_empty_fm_frames{0};
  int hole_drain_schedule_starved_frames{0};
  int hole_drain_rim_fed_frames{0};
  int hole_drain_pressure_stale_frames{0};
  int prev_column_loaded_no_mesh{0};
  int hole_drain_clnm_drain_frames{0};
  int prev_miss_witness_age{0};
  int miss_witness_age_rising{0};
  int stop_vb_drain_frames{0};

  void Reset() { *this = {}; }
};

inline MeshWorkAdmission
ComputeMeshWorkAdmission(const MeshWorkAdmissionInput &in,
                         MeshWorkAdmissionState &state)
{
  MeshWorkAdmission out;
  // Rim-only miss (nh≥5): UV debt alone must not trap HoleDrain; visual_holes still
  // drives admission (K3 remesh band). Crisis carve/fog use IsNearFocusMissUrgent.
  const bool rim_only_miss =
      in.visual_holes && !in.missing_underfeet &&
      in.nearest_miss_horiz >= 5;
  const bool holes =
      in.visual_holes || in.missing_underfeet || in.rim_hole_pressure ||
      (in.unfinished_visual >= 8 && !rim_only_miss);
  const size_t queued = MeshWorkQueuedApprox(in);
  const bool light_debt =
      holes && (in.pending_light_near >= 16 || in.unfinished_visual >= 8);

  MeshWorkAdmission::Mode mode = MeshWorkPickRawMode(in, holes);
  const int ring = std::max(1, in.ring_depth);
  const size_t queued_exit_cap =
      static_cast<size_t>(std::max(2, ring / 2));
  // J0: never Normal under holes/UV — even with cooled pending/queued FOV floor
  // sch=12 refill thrash (manual 170330 mid i=2: pend=1,mode=0,miss=1,uv=9).
  // Without holes: Warm when Queued refill risk (pending≥8 + queued>half-ring).
  if (mode == MeshWorkAdmission::Mode::Normal)
  {
    if (holes)
    {
      mode = MeshWorkAdmission::Mode::HoleDrain;
    }
    else if (queued > queued_exit_cap && in.pending_gpu >= 8)
    {
      mode = MeshWorkAdmission::Mode::WarmBacklog;
    }
  }
  // Era47 P2: enter gate must not sit in Normal (drain_cap=4 / schedule=1
  // throttles stall gpu_pending plateau while MarkRelit still feeds).
  if (in.enter_lit_gate && mode == MeshWorkAdmission::Mode::Normal)
  {
    mode = (holes || in.pending_gpu >= 8)
               ? MeshWorkAdmission::Mode::HoleDrain
               : MeshWorkAdmission::Mode::WarmBacklog;
  }
  const auto prev = static_cast<MeshWorkAdmission::Mode>(in.prev_mode);
  const bool was_hole_backlog =
      prev == MeshWorkAdmission::Mode::HoleDrain ||
      prev == MeshWorkAdmission::Mode::DeepBacklog;
  // FP-D2: cruise FM starvation carve-out — WarmBacklog when FM queue empty.
  int &admission_carve_remain = state.admission_carve_remain;
  int &hole_drain_reenter_cd = state.hole_drain_reenter_cd;
  const bool holes_moving = holes && in.moving;
  const bool fm_starved = in.dirty_fm_n == 0;
  const bool fm_consumer_starved =
      IsFmConsumerStarved(in.dirty_fm_n, in.mesh_schedule_ok_n);
  const bool schedule_starved = in.mesh_schedule_ok_n == 0;
  const bool suppress_carve = ShouldSuppressFmAdmissionCarveOut(
      in.unfinished_visual, in.column_loaded_no_mesh_n,
      in.mesh_schedule_ok_n, in.dirty_fm_n);
  // R08-lite: one emergency arm ledger (FM starve OR rim consumer drip).
  admission_carve_remain = ArmHoleDrainEmergencyCarveOutFrames(
      admission_carve_remain, holes_moving, fm_starved, schedule_starved,
      suppress_carve, in.rim_hole_pressure, fm_consumer_starved, in.moving,
      in.nearest_miss_horiz);
  // HoleDrain exit: FM queue fed and schedule at floor — leave HoleDrain.
  int &hole_drain_fm_fed_frames = state.hole_drain_fm_fed_frames;
  if (in.dirty_fm_n > 0 &&
      in.mesh_schedule_ok_n >= std::min(4, in.dirty_fm_n))
  {
    ++hole_drain_fm_fed_frames;
  }
  else
  {
    hole_drain_fm_fed_frames = 0;
  }
  const bool stop_vb_hold = ShouldHoldHoleDrainForStopVbPlateau(
      in.moving, in.visible_black_focus_n, in.visible_black_no_ticket_n);
  const bool coverage_sticky = ShouldHoldHoleDrainForCoverageSticky(
      in.column_loaded_no_mesh_n, in.softdefer_empty_owned_n,
      in.post_load_ring_not_ready);
  if (hole_drain_fm_fed_frames >= 8 &&
      mode == MeshWorkAdmission::Mode::HoleDrain && !holes &&
      in.unfinished_visual == 0 && !stop_vb_hold && !coverage_sticky)
  {
    mode = MeshWorkAdmission::Mode::WarmBacklog;
    hole_drain_fm_fed_frames = 0;
  }
  // I12-C2: HoleDrain with empty FM queue — soften to WarmBacklog.
  int &hole_drain_empty_fm_frames = state.hole_drain_empty_fm_frames;
  int &hole_drain_schedule_starved_frames =
      state.hole_drain_schedule_starved_frames;
  if (mode == MeshWorkAdmission::Mode::HoleDrain && in.dirty_fm_n == 0)
  {
    ++hole_drain_empty_fm_frames;
  }
  else
  {
    hole_drain_empty_fm_frames = 0;
  }
  if (mode == MeshWorkAdmission::Mode::HoleDrain && in.dirty_fm_n == 0 &&
      in.mesh_schedule_ok_n == 0)
  {
    ++hole_drain_schedule_starved_frames;
  }
  else
  {
    hole_drain_schedule_starved_frames = 0;
  }
  if (hole_drain_empty_fm_frames >= 4 &&
      mode == MeshWorkAdmission::Mode::HoleDrain &&
      (hole_drain_schedule_starved_frames >= 8 ||
       !(in.nearest_miss_horiz <= 2 && in.missing_underfeet)) &&
      !stop_vb_hold && !coverage_sticky)
  {
    mode = MeshWorkAdmission::Mode::WarmBacklog;
    hole_drain_empty_fm_frames = 0;
  }
  // I10-E1: rim-only HoleDrain exit when FM fed but rim holes persist.
  int &hole_drain_rim_fed_frames = state.hole_drain_rim_fed_frames;
  if (in.dirty_fm_n > 0 &&
      in.mesh_schedule_ok_n >= std::min(4, in.dirty_fm_n) &&
      in.nearest_miss_horiz > 2)
  {
    ++hole_drain_rim_fed_frames;
  }
  else
  {
    hole_drain_rim_fed_frames = 0;
  }
  if (hole_drain_rim_fed_frames >= 8 &&
      mode == MeshWorkAdmission::Mode::HoleDrain && !stop_vb_hold &&
      !coverage_sticky &&
      (!in.rim_hole_pressure || in.unfinished_visual <= 0))
  {
    mode = MeshWorkAdmission::Mode::WarmBacklog;
    hole_drain_rim_fed_frames = 0;
  }
  // R3.7: exit HoleDrain when pressure latched without unfinished progress.
  int &hole_drain_pressure_stale_frames =
      state.hole_drain_pressure_stale_frames;
  if (mode == MeshWorkAdmission::Mode::HoleDrain && in.rim_hole_pressure &&
      in.unfinished_visual <= 0 && in.column_loaded_no_mesh_n <= 0)
  {
    ++hole_drain_pressure_stale_frames;
  }
  else
  {
    hole_drain_pressure_stale_frames = 0;
  }
  if (hole_drain_pressure_stale_frames >= 12 &&
      mode == MeshWorkAdmission::Mode::HoleDrain && !stop_vb_hold &&
      !coverage_sticky)
  {
    mode = MeshWorkAdmission::Mode::WarmBacklog;
    hole_drain_pressure_stale_frames = 0;
  }
  // I11-C1: exit HoleDrain when column_loaded_no_mesh drains (clnm falling).
  int &prev_column_loaded_no_mesh = state.prev_column_loaded_no_mesh;
  int &hole_drain_clnm_drain_frames = state.hole_drain_clnm_drain_frames;
  int &prev_miss_witness_age = state.prev_miss_witness_age;
  int &miss_witness_age_rising = state.miss_witness_age_rising;
  if (in.dirty_fm_n > 0 &&
      in.mesh_schedule_ok_n >= std::min(4, in.dirty_fm_n) &&
      in.column_loaded_no_mesh_n < prev_column_loaded_no_mesh)
  {
    ++hole_drain_clnm_drain_frames;
  }
  else if (in.column_loaded_no_mesh_n >= prev_column_loaded_no_mesh)
  {
    hole_drain_clnm_drain_frames = 0;
  }
  prev_column_loaded_no_mesh = in.column_loaded_no_mesh_n;
  if (in.miss_witness_age_frames > prev_miss_witness_age)
  {
    ++miss_witness_age_rising;
  }
  else
  {
    miss_witness_age_rising = 0;
  }
  prev_miss_witness_age = in.miss_witness_age_frames;
  if (hole_drain_clnm_drain_frames >= 6 &&
      mode == MeshWorkAdmission::Mode::HoleDrain &&
      in.nearest_miss_horiz > 2 && miss_witness_age_rising < 4 &&
      !stop_vb_hold && !coverage_sticky)
  {
    mode = MeshWorkAdmission::Mode::WarmBacklog;
    hole_drain_clnm_drain_frames = 0;
  }
  const bool consume_mode = IsTicketedVbConsumeMode(
      in.visible_black_no_ticket_n, in.visible_black_focus_n,
      /*vb_stalled_n=*/in.visible_black_stalled_n, in.moving,
      in.pending_light_near);
  const bool stop_vb_block_carve =
      !consume_mode && !in.moving && in.visible_black_focus_n > 20 &&
      in.visible_black_no_ticket_n > 0;
  // FP-E2: stop-phase VB drain — after 30s stand with VB orphans, exit HoleDrain.
  int &stop_vb_drain_frames = state.stop_vb_drain_frames;
  if (!in.moving &&
      (in.visible_black_no_ticket_n > 0 || in.visible_black_focus_n >= 20))
  {
    ++stop_vb_drain_frames;
  }
  else
  {
    stop_vb_drain_frames = 0;
  }
  const bool stop_vb_exit_armed =
      !in.moving && stop_vb_drain_frames > 1800 &&
      in.visible_black_focus_n > 0 &&
      mode == MeshWorkAdmission::Mode::HoleDrain &&
      ShouldExitStopVbHoleDrain(stop_vb_drain_frames,
                                in.visible_black_no_ticket_n,
                                in.visible_black_focus_n, consume_mode);
  if (TryApplyHoleDrainWarmCarveOut(
          mode == MeshWorkAdmission::Mode::HoleDrain, admission_carve_remain,
          hole_drain_reenter_cd, stop_vb_block_carve, in.rim_hole_pressure,
          holes_moving, in.missing_underfeet, stop_vb_exit_armed))
  {
    mode = MeshWorkAdmission::Mode::WarmBacklog;
    out.admission_carve_out = true;
  }
  // Exit HoleDrain/Deep only when holes cleared, pending cooled (≤8), and
  // Queued drained below half-ring (avoid Immediate Normal refill).
  if (was_hole_backlog)
  {
    const bool can_exit =
        !holes && in.pending_gpu <= 8 && queued <= queued_exit_cap &&
        !stop_vb_hold;
    const bool near_miss_urgent =
        IsNearFocusMissUrgent(in.visual_holes, in.missing_underfeet,
                              in.nearest_miss_horiz);
    if (!can_exit)
    {
      if (in.pending_gpu >= 24 && !(near_miss_urgent && holes))
      {
        mode = MeshWorkAdmission::Mode::DeepBacklog;
      }
      else if (holes || in.pending_gpu > 8)
      {
        mode = holes ? MeshWorkAdmission::Mode::HoleDrain
                     : MeshWorkAdmission::Mode::WarmBacklog;
      }
      else
      {
        // Pending cooled but Queued still high — stay Warm, not Normal.
        mode = MeshWorkAdmission::Mode::WarmBacklog;
      }
    }
    if (stop_vb_hold && holes == false)
    {
      mode = MeshWorkAdmission::Mode::HoleDrain;
    }
  }

  MeshWorkFillModeDefaults(out, mode, in, queued, holes, light_debt);

  // FP-D2 / FP-G2: carved WarmBacklog FM floor only when holes are mild.
  if (out.admission_carve_out &&
      out.mode == MeshWorkAdmission::Mode::WarmBacklog &&
      in.unfinished_visual <= 2 && in.column_loaded_no_mesh_n < 4)
  {
    out.first_mesh_schedule = std::max(out.first_mesh_schedule, 6);
    if (out.max_schedule > 0)
    {
      out.max_schedule = std::max(out.max_schedule, 6);
    }
  }

  // Phase 3: fixed pools — HoleDrain redistributes remesh → FirstMesh.
  // Warm/Normal keep mode defaults; pool fm floor on Warm blew max_schedule (9 vs 6).
  {
    WorkPoolBudget pools = DefaultCruisePools();
    if (mode == MeshWorkAdmission::Mode::HoleDrain ||
        mode == MeshWorkAdmission::Mode::DeepBacklog)
    {
      pools = HoleDrainPools(pools);
    }
    int fm = 0;
    int remesh = 0;
    int gpu = 0;
    ApplyPoolsToAdmissionCaps(pools, fm, remesh, gpu);
    if (mode == MeshWorkAdmission::Mode::HoleDrain ||
        mode == MeshWorkAdmission::Mode::DeepBacklog)
    {
      out.remesh_schedule = remesh;
      if (out.first_mesh_schedule > 0 && out.max_schedule > 0)
      {
        out.max_schedule = std::max(
            out.max_schedule,
            out.first_mesh_schedule + std::max(0, out.remesh_schedule));
      }
    }
    out.gpu_apply_max = std::max(out.gpu_apply_max, gpu);
    (void)fm;
  }

  // Era17/20: FirstMesh priority class while FOV holes — remesh_schedule=0.
  // Era20: cy≤3 OR mh≤4 (manual 214034 miss_cy=3 mh=4 outside old cy≤1).
  // Era18 P3: unfinished climb under dirty storm — same class when UV>0.
  const bool miss_tops =
      IsMissFirstMeshClass(holes, in.nearest_miss_cy, in.nearest_miss_horiz);
  const bool unfinished_storm =
      holes && in.unfinished_visual > 0 &&
      IsMissFirstMeshClass(true, in.nearest_miss_cy, in.nearest_miss_horiz) &&
      in.pending_gpu >= 12;
  const int no_mesh =
      in.no_mesh_n > 0 ? in.no_mesh_n : in.unfinished_visual;
  const bool coverage_sticky_steal = ShouldHoldHoleDrainForCoverageSticky(
      in.column_loaded_no_mesh_n, in.softdefer_empty_owned_n,
      in.post_load_ring_not_ready);
  const bool steal_fm =
      ShouldStealRemeshToFirstMesh(holes, in.unfinished_visual, in.dirty_fm_n,
                                   no_mesh, coverage_sticky_steal);
  if ((miss_tops || unfinished_storm || steal_fm) &&
      (out.mode == MeshWorkAdmission::Mode::HoleDrain ||
       out.mode == MeshWorkAdmission::Mode::DeepBacklog))
  {
    // Closeout C: steal remesh→FM only when RemeshQ empty (or far-only later).
    // Keep remesh_schedule≥1 when RemeshQ has work (pool reservation, not FloorMs).
    // FZ2.7-P12 A2: unfinished storm + fm/no_mesh<0.5 → full steal even if RemeshQ.
    const int remesh_was = std::max(0, out.remesh_schedule);
    if (steal_fm || in.remesh_queue_n <= 0)
    {
      out.remesh_schedule = 0;
      out.first_mesh_schedule =
          std::max(out.first_mesh_schedule, 6) + remesh_was;
      out.steal_remesh_to_fm = steal_fm;
    }
    else
    {
      // Deep RemeshQ (manual 100319 late): one remesh slot cannot drain med~60.
      if (in.remesh_queue_n >= 32)
      {
        out.remesh_schedule = std::max(2, std::min(remesh_was, 3));
      }
      else
      {
        out.remesh_schedule = std::max(1, std::min(remesh_was, 2));
      }
      const int steal = std::max(0, remesh_was - out.remesh_schedule);
      out.first_mesh_schedule =
          std::max(out.first_mesh_schedule, 6) + steal;
    }
    out.max_schedule =
        std::max(out.max_schedule, out.first_mesh_schedule + out.remesh_schedule);
  }

  // FZ2.7-P13 R2: keep Remesh floor under stale lit-settle even if A2 stole.
  // FM schedule boost from steal is retained; only remesh is restored.
  // MissOwn VB P1: keep ticketed VB protect even in consume_mode when stalled high.
  const bool protect_lit = ShouldProtectLitSettleRemesh(
      holes, in.dark_face_stale_near_n, in.remesh_queue_n, 200,
      in.visible_black_fully_dark_repair_n, 8);
  const bool keep_vb_protect = ShouldKeepRemeshProtectUnderVbStall(
      consume_mode, in.visible_black_stalled_n);
  const bool protect_ticketed_vb =
      keep_vb_protect &&
      ShouldProtectRemeshUnderTicketedVbStand(
          in.moving, in.visible_black_focus_n, in.visible_black_no_ticket_n,
          in.remesh_queue_n);
  const bool protect_ticketed_vb_cruise =
      keep_vb_protect &&
      ShouldProtectRemeshUnderTicketedVbCruise(
          in.moving, in.visible_black_focus_n, in.visible_black_no_ticket_n,
          in.remesh_queue_n);
  if ((protect_lit || protect_ticketed_vb || protect_ticketed_vb_cruise) &&
      (out.mode == MeshWorkAdmission::Mode::HoleDrain ||
       out.mode == MeshWorkAdmission::Mode::DeepBacklog))
  {
    out.protect_lit_settle_remesh = true;
    // SoT 111310: FullyDark plug debt — remesh floor scales with repair census
    // (cap=2 left VB plateau with ok_remesh=2 but age climbing).
    const int fd_repair = in.visible_black_fully_dark_repair_n;
    const int fd_floor =
        fd_repair >= 8 ? std::min(8, 2 + fd_repair / 2) : 2;
    out.remesh_schedule = std::max(out.remesh_schedule, fd_floor);
    out.max_schedule =
        std::max(out.max_schedule, out.first_mesh_schedule + out.remesh_schedule);
  }
  // FullyDark FM fairness P1: under protect, keep FM residual when prior ok_fm
  // was starved (same admission owner; remesh floor stays ≥1 if remesh_q>0).
  if (ShouldYieldRemeshSlotToFmUnderProtect(
          out.protect_lit_settle_remesh, in.dirty_fm_n, in.mesh_schedule_ok_n,
          out.remesh_schedule, out.first_mesh_schedule))
  {
    if (in.remesh_queue_n > 0)
    {
      out.remesh_schedule = std::max(1, out.remesh_schedule - 1);
    }
    else
    {
      out.remesh_schedule = 0;
    }
    out.first_mesh_schedule = std::max(out.first_mesh_schedule, 1);
    out.max_schedule =
        std::max(out.max_schedule, out.first_mesh_schedule + out.remesh_schedule);
  }

  // J1/K2/M2: under HoleDrain/Deep miss backlog, give Finish more wall budget
  // (Kick bias is in ChunkMeshCache kick_cut/finish_cap — keep enqueue capped).
  // M2: pending≥12 already gets Finish wall share 0.85 (was 0.82 at 12 / 0.85 at 16).
  if (holes &&
      (out.mode == MeshWorkAdmission::Mode::HoleDrain ||
       out.mode == MeshWorkAdmission::Mode::DeepBacklog))
  {
    if (in.pending_gpu >= 12)
    {
      out.gpu_budget_frac = std::max(out.gpu_budget_frac, 0.85);
    }
  }

  if (light_debt && out.mode != MeshWorkAdmission::Mode::Normal)
  {
    // Manual 153832: UV≥8 crushed first_mesh; 152933: deep RemeshQ~37 + cap=1
    // starved remesh drain (relight+mesh_emerge wall). Keep FM headroom; drain Q.
    // FZ2.7-P13: stale protect → ceil≥2 even when RemeshQ collapsed (<32).
    if (!out.steal_remesh_to_fm || out.protect_lit_settle_remesh)
    {
      const int remesh_floor =
          out.protect_lit_settle_remesh
              ? 2
              : (in.remesh_queue_n >= 32 ? 2
                                         : (in.remesh_queue_n >= 16 ? 1 : 0));
      const int remesh_ceil =
          out.protect_lit_settle_remesh
              ? (in.remesh_queue_n >= 32 ? 3 : 2)
              : (in.remesh_queue_n >= 32 ? 3 : 1);
      if (miss_tops && in.remesh_queue_n <= 0 && !out.protect_lit_settle_remesh)
      {
        out.remesh_schedule = 0;
      }
      else
      {
        out.remesh_schedule =
            std::min(std::max(out.remesh_schedule, remesh_floor), remesh_ceil);
      }
    }
    out.starve_remesh_horiz = std::max(out.starve_remesh_horiz, 2);
    const int fm = std::max(0, out.first_mesh_schedule);
    const int need = fm + std::max(0, out.remesh_schedule);
    out.max_schedule = std::max(out.max_schedule, need);
    const int max_cap = in.remesh_queue_n >= 32 ? 7 : 5;
    out.max_schedule = std::min(out.max_schedule, std::max(need, max_cap));
  }

  // Near-focus miss must keep HoleDrain schedule (FM6+remesh), not DeepBacklog=2.
  // 163559: pending_gpu≥24 → Deep max=5 while miss_horiz=1 / schedule_ok med=5.
  if (IsNearFocusMissUrgent(in.visual_holes, in.missing_underfeet,
                            in.nearest_miss_horiz) &&
      (out.mode == MeshWorkAdmission::Mode::HoleDrain ||
       out.mode == MeshWorkAdmission::Mode::DeepBacklog))
  {
    out.first_mesh_schedule = std::max(out.first_mesh_schedule, 6);
    const int need =
        out.first_mesh_schedule + std::max(0, out.remesh_schedule);
    out.max_schedule = std::max(out.max_schedule, std::max(need, 8));
  }

  // K3/M3: rim miss outside FirstMesh class with cooled-ish GPU pending — +1
  // remesh for stale/UV without stealing FirstMesh slots.
  // Era20: FirstMesh class owns cy≤3 OR mh≤4; remesh band is mh 5–6.
  // M3: cooled band pending≤12 (was ≤8; med pending~11 skipped the band).
  // Demand contract (audit N07): +1 only when RemeshQ has real demand — otherwise
  // steal already zeroed remesh and dual-lane must not invent remesh slots.
  if (!miss_tops && holes && in.pending_gpu <= 12 &&
      in.remesh_queue_n > 0 && in.nearest_miss_horiz >= 5 &&
      in.nearest_miss_horiz <= 6 &&
      (out.mode == MeshWorkAdmission::Mode::HoleDrain ||
       out.mode == MeshWorkAdmission::Mode::DeepBacklog))
  {
    out.remesh_schedule = std::max(0, out.remesh_schedule) + 1;
    out.starve_remesh_horiz = std::max(out.starve_remesh_horiz, 2);
    const int fm = std::max(0, out.first_mesh_schedule);
    out.max_schedule =
        std::max(out.max_schedule, fm + std::max(0, out.remesh_schedule));
  }
  // I10-E2: HoleDrain schedule floor when FM queue has work but schedule starved.
  if (out.mode == MeshWorkAdmission::Mode::HoleDrain && in.dirty_fm_n > 0 &&
      in.mesh_schedule_ok_n < 2)
  {
    const int fm_floor = std::min(4, in.dirty_fm_n);
    out.max_schedule = std::max(out.max_schedule, std::max(2, fm_floor));
    if (out.first_mesh_schedule > 0)
    {
      out.first_mesh_schedule = std::max(out.first_mesh_schedule, fm_floor);
    }
  }
  // Phase 5.3.3 FirstMeshDripCap: prefer continuous 3–4 over burst 6 after starve.
  // A29 U1: large coverage backlog (clnm/dirty_fm) needs burst FM, not drip.
  if ((mode == MeshWorkAdmission::Mode::HoleDrain ||
       mode == MeshWorkAdmission::Mode::DeepBacklog) &&
      in.empty_backlog_n > 8)
  {
    if (in.column_loaded_no_mesh_n >= 24 || in.dirty_fm_n >= 64)
    {
      const int burst =
          (in.column_loaded_no_mesh_n >= 64 || in.dirty_fm_n >= 128) ? 16 : 12;
      out.first_mesh_schedule = std::max(out.first_mesh_schedule, burst);
      out.max_schedule = std::max(out.max_schedule, burst);
      out.remesh_schedule = 0;
    }
    else
    {
      out.first_mesh_schedule = std::min(out.first_mesh_schedule, 4);
    }
  }

  // Dual-lane: enforce FM+RemeshLit minima after mode/debt floors; never flip
  // remesh-snapshot-before-FM order (focus miss must not reorder).
  {
    const int stale_fd_debt =
        std::max(in.dark_face_stale_near_n, in.visible_black_fully_dark_repair_n);
    const bool holes_or_miss =
        holes || in.missing_underfeet ||
        IsNearFocusMissUrgent(in.visual_holes, in.missing_underfeet,
                              in.nearest_miss_horiz);
    DualLaneScheduleInput din{};
    din.schedule_cap = std::max(out.max_schedule,
                                out.first_mesh_schedule + out.remesh_schedule);
    din.fm_q = in.dirty_fm_n;
    din.remesh_q = in.remesh_queue_n;
    din.focus_missing_or_holes = holes_or_miss;
    din.fm_demand = in.dirty_fm_n > 0 && holes_or_miss;
    din.remesh_lit_demand =
        in.remesh_queue_n > 0 &&
        (out.protect_lit_settle_remesh || stale_fd_debt >= 20);
    din.protect_remesh_floor = out.protect_lit_settle_remesh ? 2 : 0;
    din.steal_remesh_to_fm = out.steal_remesh_to_fm;
    din.prior_first_mesh_schedule = out.first_mesh_schedule;
    din.prior_remesh_schedule = out.remesh_schedule;
    din.rr_token = in.dual_lane_rr_token;
    din.miss_pressure = holes_or_miss;
    // Only reshape when at least one lane has demand under non-Normal pressure.
    if ((din.fm_demand || din.remesh_lit_demand) &&
        out.mode != MeshWorkAdmission::Mode::Normal)
    {
      const DualLaneSchedule lane = ComputeDualLaneSchedule(din);
      out.first_mesh_schedule = lane.first_mesh_schedule;
      out.remesh_schedule = lane.remesh_schedule;
      out.dual_lane_starve_reason =
          static_cast<int>(lane.starve_reason);
      out.dual_lane_rr_token_next = lane.next_rr_token;
      const int need =
          out.first_mesh_schedule + out.remesh_schedule;
      out.max_schedule = std::max(out.max_schedule, need);
    }
    else
    {
      out.dual_lane_rr_token_next = in.dual_lane_rr_token;
      out.dual_lane_starve_reason =
          static_cast<int>(DualLaneStarveReason::None);
    }
  }

  // Hard output backpressure must be the final schedule decision. Earlier
  // admission-pool softening is followed by hole/coverage urgency floors, which
  // can otherwise raise max_schedule back to 12–16 while the queued GPU output
  // pool is already far beyond capacity. Keep a small two-item progress window
  // so focus work can continue while the consumer drains existing results.
  {
    const UnifiedAdmissionPools pools{};
    const int queued_output =
        static_cast<int>(std::min<size_t>(MeshWorkQueuedApprox(in), 100000));
    if (queued_output >= pools.queued_output_slots)
    {
      if (out.mode == MeshWorkAdmission::Mode::Normal)
      {
        out.mode = MeshWorkAdmission::Mode::WarmBacklog;
      }

      const bool holes_or_miss =
          holes || in.missing_underfeet ||
          IsNearFocusMissUrgent(in.visual_holes, in.missing_underfeet,
                                in.nearest_miss_horiz);
      const int stale_fd_debt =
          std::max(in.dark_face_stale_near_n,
                   in.visible_black_fully_dark_repair_n);
      DualLaneScheduleInput bounded{};
      bounded.schedule_cap = 2;
      bounded.fm_q = in.dirty_fm_n;
      bounded.remesh_q = in.remesh_queue_n;
      bounded.focus_missing_or_holes = holes_or_miss;
      bounded.fm_demand =
          in.dirty_fm_n > 0 || in.column_loaded_no_mesh_n > 0;
      bounded.remesh_lit_demand = in.remesh_queue_n > 0;
      bounded.protect_remesh_floor =
          out.protect_lit_settle_remesh ? 1 : 0;
      bounded.steal_remesh_to_fm = false;
      bounded.prior_first_mesh_schedule = out.first_mesh_schedule;
      bounded.prior_remesh_schedule = out.remesh_schedule;
      bounded.rr_token = in.dual_lane_rr_token;
      bounded.miss_pressure =
          holes_or_miss || stale_fd_debt >= 20;
      const DualLaneSchedule lane = ComputeDualLaneSchedule(bounded);
      out.first_mesh_schedule = lane.first_mesh_schedule;
      out.remesh_schedule = lane.remesh_schedule;
      out.max_schedule = 2;
      out.dual_lane_starve_reason =
          static_cast<int>(lane.starve_reason);
      out.dual_lane_rr_token_next = lane.next_rr_token;
    }
  }

  out.stop_vb_drain_frames_report = stop_vb_drain_frames;
  out.stop_vb_budget_active =
      (!in.moving &&
       (in.visible_black_no_ticket_n > 0 || in.visible_black_focus_n >= 20))
          ? 1
          : 0;
  return out;
}

inline MeshWorkAdmission
ComputeMeshWorkAdmission(const MeshWorkAdmissionInput &in)
{
  MeshWorkAdmissionState stateless{};
  return ComputeMeshWorkAdmission(in, stateless);
}

/// Cruise wall P0: remesh DirtyAdmit backpressure when Pressure/fifo/Dirty thrash.
/// FirstMesh / !Drawable paths do not consume DirtyAdmit (enforced in Cache).
struct RemeshAdmitBackpressureInput
{
  int stream_pressure{0}; // 0 Green / 1 Yellow / 2 Red
  int fifo_n{0};
  int dirty_n{0};
  int relight_fifo_soft_cap{96};
  int dirty_thrash_soft_cap{320};
  float fifo_admit_frac{0.75f};
  int admit_cap_red{0};
  int admit_cap_yellow{1};
  bool miss_active{false};
  int remesh_queue_n{0};
  /// FZ2.7-P13: do not clamp remesh below lit-settle floor.
  bool protect_lit_settle_remesh{false};
};

inline bool ShouldApplyRemeshAdmitBackpressure(
    const RemeshAdmitBackpressureInput &in)
{
  if (in.stream_pressure >= 2)
  {
    return true;
  }
  const int fifo_thresh = static_cast<int>(
      static_cast<float>(std::max(1, in.relight_fifo_soft_cap)) *
      std::max(0.1f, in.fifo_admit_frac));
  if (in.fifo_n >= fifo_thresh)
  {
    return true;
  }
  return in.dirty_n > std::max(0, in.dirty_thrash_soft_cap);
}

inline void ApplyRemeshAdmitBackpressure(MeshWorkAdmission &adm,
                                         const RemeshAdmitBackpressureInput &in)
{
  if (!ShouldApplyRemeshAdmitBackpressure(in))
  {
    return;
  }
  const int dirty_over_soft =
      in.dirty_n - static_cast<int>(static_cast<float>(
                       std::max(0, in.dirty_thrash_soft_cap)) *
                   1.1f);
  const bool hard_dirty_pressure =
      in.stream_pressure >= 2 && dirty_over_soft > 0;
  const int admit_cap =
      in.stream_pressure >= 2 ? in.admit_cap_red : in.admit_cap_yellow;
  adm.dirty_admit_budget =
      std::min(adm.dirty_admit_budget, std::max(0, admit_cap));
  if (hard_dirty_pressure)
  {
    // F4a-v2: keep minimal progress (1 admit) to avoid full relight/mesh stall
    // observed in cruise while still reducing dirty flood on red pressure.
    adm.dirty_admit_budget = std::min(adm.dirty_admit_budget, 1);
  }
  // Keep at least 1 remesh slot under miss: dual-Q already prefers FirstMesh;
  // remesh_schedule=0 starved lit settle and caused flicker / late light updates.
  // FZ2.7-P12 A2: unfinished FM-starve steal keeps remesh at 0.
  // FZ2.7-P13: lit-settle protect restores floor≥2 even under steal.
  if (adm.protect_lit_settle_remesh || in.protect_lit_settle_remesh)
  {
    adm.protect_lit_settle_remesh = true;
    adm.remesh_schedule = std::max(adm.remesh_schedule, 2);
    const int remesh_cap = in.remesh_queue_n >= 32 ? 3 : 2;
    adm.remesh_schedule = std::min(adm.remesh_schedule, remesh_cap);
  }
  else if (!adm.steal_remesh_to_fm)
  {
    const int remesh_cap = in.remesh_queue_n >= 32
                               ? (in.miss_active ? 3 : 2)
                               : (in.miss_active && in.remesh_queue_n >= 16 ? 2
                                                                            : 1);
    adm.remesh_schedule = std::min(adm.remesh_schedule, remesh_cap);
  }
  adm.allow_neighbor_dirty = false;
  if (adm.first_mesh_schedule > 0 && adm.max_schedule > 0)
  {
    adm.max_schedule =
        std::max(adm.max_schedule, adm.first_mesh_schedule + adm.remesh_schedule);
  }
}

struct MeshAbortProgress
{
  int schedule{0};
  int drain{0};
};

// Only the otherwise idle abort path may borrow a single asynchronous slot
// from its original frame allocation. Never displace a protected lane.
inline MeshAbortProgress MeshProgressOnIdleAbort(
    const MeshWorkAdmission &adm, uint64_t epoch, int initial_schedule,
    int initial_drain, bool dirty, bool waiting, bool output_pressure)
{
  if (epoch == 0 || epoch % 4 != 0 ||
      adm.mode != MeshWorkAdmission::Mode::Normal || adm.enforce_schedule_lanes)
    return {};
  return {dirty && initial_schedule > 0 && !output_pressure ? 1 : 0,
          waiting && initial_drain > 0 ? 1 : 0};
}

inline int FinalizeSchedule(int proposed_schedule, const MeshWorkAdmission &adm)
{
  proposed_schedule = std::max(0, proposed_schedule);
  if (adm.mode == MeshWorkAdmission::Mode::Normal)
  {
    return proposed_schedule;
  }
  return std::min(proposed_schedule, std::max(0, adm.max_schedule));
}

inline int FinalizeDrain(int proposed_drain, const MeshWorkAdmission &adm)
{
  proposed_drain = std::max(0, proposed_drain);
  if (adm.mode == MeshWorkAdmission::Mode::Normal)
  {
    return proposed_drain;
  }
  // Backlog modes: never starve Apply below admission floor.
  return std::max(proposed_drain, adm.max_drain);
}


} // namespace cutum
