#pragma once

#include "World/Streaming/MeshWorkAdmissionTypes.h"

namespace cutum
{
enum class DualLaneStarveReason : uint8_t
{
  None = 0,
  Cap1YieldFm = 1,
  Cap1YieldRemesh = 2,
  NoDemand = 3,
};

struct DualLaneScheduleInput
{
  int schedule_cap{0};
  int fm_q{0};
  int remesh_q{0};
  bool focus_missing_or_holes{false};
  bool remesh_lit_demand{false};
  bool fm_demand{false};
  int protect_remesh_floor{0};
  bool steal_remesh_to_fm{false};
  int prior_first_mesh_schedule{0};
  int prior_remesh_schedule{0};
  int rr_token{0}; // 0=FM, 1=Remesh
  bool miss_pressure{false}; // prefer remainder to FM when both lanes hot
};

struct DualLaneSchedule
{
  int first_mesh_schedule{0};
  int remesh_schedule{0};
  bool remesh_snapshot_before_fm{true};
  DualLaneStarveReason starve_reason{DualLaneStarveReason::None};
  int next_rr_token{0};
};

inline DualLaneSchedule
ComputeDualLaneSchedule(const DualLaneScheduleInput &in)
{
  DualLaneSchedule out;
  out.remesh_snapshot_before_fm = true;
  out.next_rr_token = in.rr_token;

  bool fm_d = in.fm_demand;
  bool rm_d = in.remesh_lit_demand;
  if (in.protect_remesh_floor > 0 && in.remesh_q > 0)
  {
    rm_d = true;
  }
  if (in.steal_remesh_to_fm && in.protect_remesh_floor == 0)
  {
    rm_d = false;
  }

  const int cap = std::max(0, in.schedule_cap);
  if (cap == 0)
  {
    out.starve_reason = DualLaneStarveReason::NoDemand;
    return out;
  }

  if (fm_d && rm_d && cap >= 2)
  {
    int fm = std::max(1, in.prior_first_mesh_schedule);
    int rm = std::max({1, in.protect_remesh_floor, in.prior_remesh_schedule});
    if (fm + rm > cap)
    {
      // Never drop below 1/1; shrink the larger lane first.
      while (fm + rm > cap && (fm > 1 || rm > 1))
      {
        if (fm > rm && fm > 1)
        {
          --fm;
        }
        else if (rm > 1)
        {
          --rm;
        }
        else if (fm > 1)
        {
          --fm;
        }
        else
        {
          break;
        }
      }
      if (fm + rm > cap)
      {
        // cap==2 with 1+1 is the only remaining legal split.
        fm = 1;
        rm = 1;
      }
    }
    else
    {
      int rem = cap - fm - rm;
      while (rem > 0)
      {
        if (in.miss_pressure || in.focus_missing_or_holes)
        {
          ++fm;
        }
        else
        {
          ++rm;
        }
        --rem;
      }
    }
    out.first_mesh_schedule = fm;
    out.remesh_schedule = rm;
    out.starve_reason = DualLaneStarveReason::None;
    return out;
  }

  if (fm_d && rm_d && cap == 1)
  {
    if (in.rr_token == 0)
    {
      out.first_mesh_schedule = 1;
      out.remesh_schedule = 0;
      out.starve_reason = DualLaneStarveReason::Cap1YieldRemesh;
      out.next_rr_token = 1;
    }
    else
    {
      out.first_mesh_schedule = 0;
      // Cap is hard: protect_remesh_floor must not expand schedule beyond cap.
      out.remesh_schedule =
          std::min(cap, std::max(1, in.protect_remesh_floor));
      out.starve_reason = DualLaneStarveReason::Cap1YieldFm;
      out.next_rr_token = 0;
    }
    return out;
  }

  if (fm_d && !rm_d)
  {
    out.first_mesh_schedule = cap;
    out.remesh_schedule = 0;
    out.starve_reason = DualLaneStarveReason::None;
    return out;
  }
  if (rm_d && !fm_d)
  {
    out.first_mesh_schedule = 0;
    // Cap is hard: protect floor cannot expand remesh beyond schedule_cap.
    out.remesh_schedule = std::min(cap, std::max(cap, in.protect_remesh_floor));
    out.starve_reason = DualLaneStarveReason::None;
    return out;
  }
  out.starve_reason = DualLaneStarveReason::NoDemand;
  return out;
}

/// G1-P3b: after a debt-forced kick under focus miss, run a same-tick Finish
/// pass even when HoleDrain backlog <12 (proxy: pending_kicked=1–2).
inline bool ShouldRunSecondGpuFinishPass(bool hole_finish_bias,
                                         bool force_kick_debt,
                                         int kicked_this_tick,
                                         bool focus_missing_or_holes)
{
  if (hole_finish_bias)
  {
    return true;
  }
  return force_kick_debt && kicked_this_tick > 0 && focus_missing_or_holes;
}

/// G1-P2: Queued GPU work under focus/stale debt must not sit kick-starved.
inline bool ShouldForceGpuKickUnderQueuedDebt(int pending_queued_n,
                                             bool focus_missing_or_holes,
                                             int stale_or_fully_dark_debt = 0,
                                             int debt_thresh = 20)
{
  if (pending_queued_n < 1)
  {
    return false;
  }
  if (focus_missing_or_holes)
  {
    return true;
  }
  return stale_or_fully_dark_debt >= debt_thresh;
}

/// G1-N2: after DrainAsyncMeshResults, remesh work that just reached Queued
/// must get a same-frame kick under focus miss or stale/FullyDark debt.
inline bool ShouldForceGpuKickPostDrain(int pending_queued_n,
                                        bool focus_missing_mesh,
                                        int stale_vertex_light_n,
                                        int fully_dark_debt_n,
                                        int remesh_schedule_ok_n,
                                        int debt_thresh = 20)
{
  if (pending_queued_n < 1)
  {
    return false;
  }
  if (focus_missing_mesh)
  {
    return true;
  }
  const int debt = stale_vertex_light_n + fully_dark_debt_n;
  if (debt >= debt_thresh)
  {
    return true;
  }
  return remesh_schedule_ok_n > 0 && debt >= 1;
}

/// FZ2.7-P17: on long stand with sticky VB + stale plateau, keep remesh
/// protect (floor) but signal callers to prefer column-owned heal over
/// full-ring Dirty thrash. True when idle long enough that eye-black is stuck.
inline bool ShouldPreferStandVbHealOwnership(bool moving,
                                             int visible_black_focus_n,
                                             int stand_age_frames,
                                             int dark_face_stale_near)
{
  if (moving || visible_black_focus_n < 40 || dark_face_stale_near < 200)
  {
    return false;
  }
  return stand_age_frames >= 180;
}

/// I15-B1: do not exit HoleDrain while ticketed VB debt remains.
inline bool ShouldExitStopVbHoleDrain(int stop_vb_drain_frames,
                                      int vb_no_ticket_n, int vb_focus_n,
                                      bool consume_mode)
{
  constexpr int kVbClearFloor = 5;
  if (vb_focus_n <= kVbClearFloor && vb_no_ticket_n <= 0)
  {
    return true;
  }
  if (consume_mode || vb_focus_n >= 20)
  {
    (void)stop_vb_drain_frames;
    return false;
  }
  return stop_vb_drain_frames > 1800 && vb_focus_n <= kVbClearFloor;
}

/// I15-B4: stand VB plateau — keep HoleDrain even when holes telemetry cleared.
inline bool ShouldHoldHoleDrainForStopVbPlateau(bool moving, int vb_focus_n,
                                                int vb_no_ticket_n)
{
  if (moving || vb_focus_n < 15)
  {
    return false;
  }
  return vb_no_ticket_n > 0 || vb_focus_n >= 20;
}

/// MissOwn VB regress P0: HoleDrain sticky only on real coverage debt
/// (clnm / SoftDeferEmpty / PostLoadRingNotReady) — not bare focus_missing.
inline bool ShouldHoldHoleDrainForCoverageSticky(int column_loaded_no_mesh_n,
                                                 int softdefer_empty_owned_n,
                                                 int post_load_ring_not_ready = 0)
{
  return column_loaded_no_mesh_n > 0 || softdefer_empty_owned_n > 0 ||
         post_load_ring_not_ready > 0;
}

/// SRBR-P1: remesh floor under ticketed VB stand (no stale required; P17 cured).
inline bool ShouldProtectRemeshUnderTicketedVbStand(bool moving,
                                                   int visible_black_focus_n,
                                                   int vb_no_ticket_n,
                                                   int remesh_queue_n,
                                                   int vb_thresh = 50,
                                                   int no_ticket_soft = 4)
{
  if (moving || remesh_queue_n <= 0)
  {
    return false;
  }
  return visible_black_focus_n >= vb_thresh && vb_no_ticket_n >= 0 &&
         vb_no_ticket_n <= no_ticket_soft;
}

/// FP3: cruise ticketed VB — remesh floor while moving (081522 VB med 73).
inline bool ShouldProtectRemeshUnderTicketedVbCruise(bool moving,
                                                      int visible_black_focus_n,
                                                      int vb_no_ticket_n,
                                                      int remesh_queue_n,
                                                      int vb_thresh = 40,
                                                      int no_ticket_soft = 8)
{
  if (!moving || remesh_queue_n <= 0)
  {
    return false;
  }
  return visible_black_focus_n >= vb_thresh && vb_no_ticket_n >= 0 &&
         vb_no_ticket_n <= no_ticket_soft;
}

/// A25 R4: cap DirtyAdmit growth under FD repair when drops already thrashing.
inline int CapDirtyAdmitUnderThrash(int dirty_admit_budget, int fd_repair_n,
                                    int dirty_dropped_recent = 0,
                                    int dropped_soft_cap = 800)
{
  int budget = dirty_admit_budget;
  // A28 T1: thrash cap wins over FD raise — admit flood caused dirty_dropped≫800.
  if (dirty_dropped_recent > dropped_soft_cap)
  {
    budget = std::min(budget, 2);
  }
  else if (fd_repair_n >= 20)
  {
    budget = std::max(budget, 4);
  }
  return budget;
}

/// A28 T1: under pool saturation, prefer Finish over remesh flood — never starve
/// FirstMesh/hole admit (A27 clamp-to-1 caused DirtyDropped thrash).
inline void ApplyUnifiedAdmissionPools(MeshWorkAdmission &out,
                                       const MeshWorkAdmissionInput &in,
                                       int snapshot_used = 0,
                                       int retirement_used = 0)
{
  UnifiedAdmissionPools pools{};
  // Queued = not-yet-kicked only; kicked occupies GPU slots separately.
  const int queued = static_cast<int>(in.pending_gpu_queued);
  const int gpu = static_cast<int>(in.pending_gpu_kicked);
  if (CanAdmitUnifiedWork(pools, snapshot_used, queued, gpu, retirement_used))
  {
    return;
  }
  const bool holes = in.visual_holes || in.missing_underfeet ||
                     in.column_loaded_no_mesh_n > 0 || in.dirty_fm_n > 0;
  // Remesh / hinterland admit softens; FirstMesh floor stays when holes.
  out.remesh_schedule = std::min(out.remesh_schedule, holes ? 1 : 0);
  out.allow_neighbor_dirty = false;
  if (holes)
  {
    out.dirty_admit_budget = std::max(out.dirty_admit_budget, 2);
    out.first_mesh_schedule = std::max(out.first_mesh_schedule, 2);
    out.max_schedule =
        std::max(out.max_schedule, out.first_mesh_schedule + out.remesh_schedule);
  }
  else
  {
    out.dirty_admit_budget = std::min(out.dirty_admit_budget, 2);
    out.max_schedule = std::min(out.max_schedule, 2);
  }
}

inline void MeshWorkFillModeDefaults(MeshWorkAdmission &out,
                                     MeshWorkAdmission::Mode mode,
                                     const MeshWorkAdmissionInput &in,
                                     size_t queued, bool holes, bool light_debt)
{
  out.mode = mode;
  const int ring = std::max(1, in.ring_depth);
  switch (mode)
  {
  case MeshWorkAdmission::Mode::DeepBacklog:
    out.max_schedule = 2;
    out.max_drain = 16;
    out.gpu_apply_max = std::max(24, ring * 2);
    out.gpu_budget_frac = 0.85;
    out.dirty_admit_budget = 1;
    out.softdefer_requeue = holes ? 1 : 0;
    out.admit_batch = 1;
    out.allow_neighbor_dirty = false;
    out.starve_remesh_horiz = holes ? 1 : 2;
    out.promote_relight = light_debt ? 4 : (holes ? 2 : 0);
    // LitDrawable drain: PL/FD repair debt → more PromoteRelight under backlog.
    if (in.pending_light_near >= 16 ||
        in.visible_black_fully_dark_repair_n >= 20)
    {
      out.promote_relight = std::max(out.promote_relight, 6);
      // A21 residual R2: keep DirtyAdmit headroom while FD repair census high.
      // A25 R4: CapDirtyAdmitUnderThrash when drops already exceed soft gate.
      out.dirty_admit_budget = CapDirtyAdmitUnderThrash(
          std::max(out.dirty_admit_budget, 4),
          in.visible_black_fully_dark_repair_n, in.dirty_dropped_recent);
    }
    // G2/H: moving holes FirstMesh headroom (was 2; G2→3; H→4 for rim miss_horiz).
    out.first_mesh_schedule = holes ? 4 : 1;
    out.remesh_schedule = holes ? 0 : 1;
    break;
  case MeshWorkAdmission::Mode::HoleDrain:
    out.max_schedule = in.pending_gpu >= 16 ? 2 : 4;
    out.max_drain = 12;
    out.gpu_apply_max = std::max(16, ring * 2);
    out.gpu_budget_frac = 0.75;
    out.dirty_admit_budget =
        std::max(0, 4 - static_cast<int>(std::min<size_t>(queued, 4)));
    out.softdefer_requeue = out.dirty_admit_budget > 0 ? 1 : 0;
    // G3: Held→Dirty headroom under miss (not empty FirstMesh DirtyAdmit).
    if (holes)
    {
      out.softdefer_requeue = std::max(out.softdefer_requeue, 2);
    }
    out.admit_batch = 1;
    out.allow_neighbor_dirty = false;
    out.starve_remesh_horiz = 1;
    out.promote_relight = light_debt ? 4 : 2;
    // LitDrawable drain: raise PromoteRelight under PL≥16 / FD repair census.
    if (in.pending_light_near >= 16 ||
        in.visible_black_fully_dark_repair_n >= 20)
    {
      out.promote_relight = std::max(out.promote_relight, 6);
      // A21 residual R2: keep DirtyAdmit headroom while FD repair census high.
      // A25 R4: CapDirtyAdmitUnderThrash when drops already exceed soft gate.
      out.dirty_admit_budget = CapDirtyAdmitUnderThrash(
          std::max(out.dirty_admit_budget, 4),
          in.visible_black_fully_dark_repair_n, in.dirty_dropped_recent);
    }
    // H/Era14: moving HoleDrain first_mesh 4→6 (best ARCH_D3_LAND near-GO p2c).
    out.first_mesh_schedule = 6;
    out.remesh_schedule = 1;
    if (!in.moving)
    {
      out.max_schedule = std::max(out.max_schedule, 6);
      out.admit_batch = 2;
      out.dirty_admit_budget = std::max(out.dirty_admit_budget, 2);
      out.softdefer_requeue = std::max(out.softdefer_requeue, 1);
      out.first_mesh_schedule = std::max(out.first_mesh_schedule, 6);
      out.remesh_schedule = std::max(out.remesh_schedule, 1);
    }
    else if (holes)
    {
      // FP2: moving HoleDrain must schedule FM despite pending_gpu DeepBacklog cap.
      out.first_mesh_schedule = std::max(out.first_mesh_schedule, 4);
      out.max_schedule = std::max(out.max_schedule, 4);
    }
    else if (in.moving)
    {
      const int rim_fm =
          RimIngressFmScheduleFloor(true, in.nearest_miss_horiz, in.dirty_fm_n);
      if (rim_fm > 0)
      {
        out.first_mesh_schedule = std::max(out.first_mesh_schedule, rim_fm);
        out.max_schedule = std::max(out.max_schedule, rim_fm);
      }
    }
    // I11-C2: rim miss — guarantee remesh, don't starve FM below floor.
    if (holes && in.nearest_miss_horiz >= 0 && in.nearest_miss_horiz <= 4)
    {
      out.remesh_schedule = std::max(out.remesh_schedule, 1);
      const int fm_floor = std::min(4, std::max(1, in.dirty_fm_n));
      if (out.first_mesh_schedule < fm_floor)
      {
        out.first_mesh_schedule = fm_floor;
      }
    }
    break;
  case MeshWorkAdmission::Mode::WarmBacklog:
    out.max_schedule = 6;
    out.max_drain = 12;
    out.gpu_apply_max = std::max(16, ring * 2);
    out.gpu_budget_frac = 0.75;
    out.dirty_admit_budget = 4;
    out.softdefer_requeue = 2;
    out.admit_batch = 2;
    out.allow_neighbor_dirty = true;
    out.starve_remesh_horiz = 2;
    out.promote_relight = in.pending_light_near >= 16 ? 4 : 0;
    out.first_mesh_schedule = holes ? 2 : 3;
    out.remesh_schedule = 3;
    break;
  case MeshWorkAdmission::Mode::Normal:
  default:
    out.max_schedule = 0;
    out.max_drain = 12;
    out.gpu_apply_max = std::max(4, ring);
    out.gpu_budget_frac = holes ? 0.6 : 0.5;
    out.dirty_admit_budget = 8;
    out.softdefer_requeue = 4;
    out.admit_batch = holes ? (in.moving ? 3 : 4) : 4;
    out.allow_neighbor_dirty = true;
    out.starve_remesh_horiz = holes ? 2 : 3;
    out.promote_relight = 0;
    out.first_mesh_schedule = 0; // unused when Normal (full schedule)
    out.remesh_schedule = 0;
    break;
  }
  const int kicked = static_cast<int>(std::min<size_t>(in.pending_gpu_kicked, 64));
  out.enqueue_gpu_budget =
      std::max(0, ring - kicked + (mode == MeshWorkAdmission::Mode::Normal ? 2 : 0));
  if (mode == MeshWorkAdmission::Mode::HoleDrain ||
      mode == MeshWorkAdmission::Mode::DeepBacklog)
  {
    // Prefer Finish: do not refill Queued beyond one ring of headroom.
    out.enqueue_gpu_budget = std::max(0, ring - kicked);
  }
  if (out.first_mesh_schedule > 0 && out.max_schedule > 0)
  {
    out.max_schedule =
        std::max(out.max_schedule, out.first_mesh_schedule + out.remesh_schedule);
  }
  ApplyUnifiedAdmissionPools(out, in);
}

inline MeshWorkAdmission::Mode
MeshWorkPickRawMode(const MeshWorkAdmissionInput &in, bool holes)
{
  const bool near_miss_urgent =
      IsNearFocusMissUrgent(in.visual_holes, in.missing_underfeet,
                            in.nearest_miss_horiz);
  if (in.pending_gpu >= 24)
  {
    // Near witness must not sit in DeepBacklog max_schedule=2 (163559 sch≈5).
    if (near_miss_urgent && holes)
    {
      return MeshWorkAdmission::Mode::HoleDrain;
    }
    return MeshWorkAdmission::Mode::DeepBacklog;
  }
  if (in.pending_gpu >= 12 && holes)
  {
    return MeshWorkAdmission::Mode::HoleDrain;
  }
  if (in.pending_gpu >= 12)
  {
    return MeshWorkAdmission::Mode::WarmBacklog;
  }
  return MeshWorkAdmission::Mode::Normal;
}


} // namespace cutum
