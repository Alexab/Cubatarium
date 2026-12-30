#include "World/Streaming/FogAndRdController.h"

#include "World/Streaming/FogPullInPolicy.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include "World/Streaming/OceanCruisePolicy.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/View/DistanceFog.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cutum
{

void UFogAndRdController::Reset()
{
  AdaptiveEffectiveRd = -1;
  PhysMsEma = 0.0;
  AdaptiveRdLastAdjust = {};
  FogPullInRd = -1;
  FogPullInLastAdjust = {};
  FogPullInLastShrink = {};
  FogPullInHoleHoldFrames = 0;
  FogPullInLastDebtSeen = {};
  FogPullInMarginHeld = -1;
  FogPullInStartRatioHeld = -1.0f;
  FogPresentedHorizonBlocks = -1.0f;
  FogPresentedStartBlocks = -1.0f;
  FogHorizonSmoother = {};
  FogStartSmoother = {};
  FogPresentationLastUpdate = {};
}

int UFogAndRdController::UpdateAdaptiveRenderDistance(
    const AdaptiveRdInput &in, std::chrono::steady_clock::time_point now)
{
  PhysMsEma = PhysMsEma <= 0.0 ? in.PhysicsStepMs
                               : (0.85 * PhysMsEma + 0.15 * in.PhysicsStepMs);
  if (!in.AdaptiveEnabled)
  {
    AdaptiveEffectiveRd = -1;
    return in.BaseRenderDistance;
  }

  if (AdaptiveEffectiveRd < 0)
  {
    AdaptiveEffectiveRd = in.BaseRenderDistance;
  }
  const int rd_ceiling = in.BaseRenderDistance;
  const double since_adjust =
      AdaptiveRdLastAdjust.time_since_epoch().count() == 0
          ? kAdaptiveRdHysteresisSec
          : std::chrono::duration<double>(now - AdaptiveRdLastAdjust).count();
  if (since_adjust >= kAdaptiveRdHysteresisSec)
  {
    int next = AdaptiveEffectiveRd;
    if (in.DirtyCount > 64 || in.GenBacklogTotal > 12 || PhysMsEma > 40.0)
    {
      next = std::max(kAdaptiveRdMin, AdaptiveEffectiveRd - 1);
    }
    else if (AdaptiveEffectiveRd < rd_ceiling && in.DirtyCount < 48 &&
             PhysMsEma < 28.0)
    {
      const bool hole_drain_or_deep =
          in.MeshAdmissionMode ==
              static_cast<int>(MeshWorkAdmission::Mode::HoleDrain) ||
          in.MeshAdmissionMode ==
              static_cast<int>(MeshWorkAdmission::Mode::DeepBacklog);
      const int fm_floor =
          RimIngressFmScheduleFloor(true, in.MissHoriz, in.DirtyFmN);
      const bool clamp_rd = ShouldClampIngressForLitConvergenceDebt(
          hole_drain_or_deep, in.MissHoriz, in.DirtyFmN,
          in.MeshDirtyScheduleOkN, in.RelightFifoN, fm_floor);
      if (!clamp_rd)
      {
        next = std::min(rd_ceiling, AdaptiveEffectiveRd + 1);
      }
    }
    if (next != AdaptiveEffectiveRd)
    {
      AdaptiveEffectiveRd = next;
      AdaptiveRdLastAdjust = now;
    }
  }
  AdaptiveEffectiveRd =
      std::clamp(AdaptiveEffectiveRd, kAdaptiveRdMin, rd_ceiling);
  return AdaptiveEffectiveRd;
}

void UFogAndRdController::ClampAdaptiveAfterMemoryShrink(int new_effective_rd)
{
  if (AdaptiveEffectiveRd >= 0)
  {
    AdaptiveEffectiveRd = new_effective_rd;
  }
}

bool UFogAndRdController::IsAdaptiveBelowBase(int rd_base) const noexcept
{
  return AdaptiveEffectiveRd >= 0 && AdaptiveEffectiveRd < rd_base;
}

FogPullInOutput UFogAndRdController::UpdateFogPullIn(
    const FogPullInInput &in, std::chrono::steady_clock::time_point now)
{
  FogPullInOutput out{};
  out.FogRd = in.EffectiveRenderDistance;
  out.FogMargin = in.DistanceFogEndMarginBlocks;
  out.FogStartRatio = in.BaseFogStartRatio;

  if (in.FogPullInEnabled)
  {
    if (FogPullInRd < 0)
    {
      FogPullInRd = out.FogRd;
    }
    if (FogPullInMarginHeld < 0)
    {
      FogPullInMarginHeld = out.FogMargin;
    }
    if (FogPullInStartRatioHeld < 0.0f)
    {
      FogPullInStartRatioHeld = out.FogStartRatio;
    }
    out.HoleDebtNow = ShouldLatchFogHoleDebtNow(
        in.FocusMissingMesh, in.MissHoriz, in.FocusUnfinishedAhead,
        in.VisibleBlackFullyDarkStalledN, in.VisibleBlackFocusN);
    out.ClearConditions = ShouldClearFogHoleDebtLatch(
        in.FocusMissingMesh, in.NearMeshRepairPressure, in.FocusUnfinishedAhead,
        in.VisibleBlackFullyDarkStalledN, in.VisibleBlackFocusN);

    const double debt_quiet_sec =
        FogPullInLastDebtSeen.time_since_epoch().count() == 0
            ? std::numeric_limits<double>::infinity()
            : std::chrono::duration<double>(now - FogPullInLastDebtSeen)
                  .count();
    out.DebtQuietMs =
        std::isfinite(debt_quiet_sec) ? debt_quiet_sec * 1000.0 : -1.0;

    if (out.HoleDebtNow)
    {
      FogPullInHoleHoldFrames = kFogHoleHoldFrames;
      FogPullInLastDebtSeen = now;
    }
    else if (out.ClearConditions && debt_quiet_sec >= kFogDebtClearGraceSec)
    {
      FogPullInHoleHoldFrames = 0;
    }
    else if (debt_quiet_sec >= kFogDebtClearGraceSec &&
             ShouldDecayFogHoleDebtHold(in.FocusMissingMesh,
                                        FogPullInHoleHoldFrames))
    {
      FogPullInHoleHoldFrames =
          std::max(0, FogPullInHoleHoldFrames - kFogHoleDecayPerFrame);
    }

    out.HoleHoldFrames = FogPullInHoleHoldFrames;
    out.HoleDebt = FogPullInHoleHoldFrames > 0;
    out.NearWaterUnfinished =
        in.FogWaterUnfinishedBoost && out.HoleDebt && in.NearWaterContext;

    if (!out.HoleDebt)
    {
      FogPullInRd = in.EffectiveRenderDistance;
      FogPullInMarginHeld = in.DistanceFogEndMarginBlocks;
      FogPullInStartRatioHeld = in.BaseFogStartRatio;
      out.FogRd = FogPullInRd;
      out.FogMargin = FogPullInMarginHeld;
      out.FogStartRatio = FogPullInStartRatioHeld;
    }
    else
    {
      int target = in.EffectiveRenderDistance;
      int target_margin = in.DistanceFogEndMarginBlocks;
      float target_start = in.BaseFogStartRatio;
      const int unfinished_eff = std::max(in.FocusUnfinishedAhead, 1);
      int pull = 1 + std::min(2, unfinished_eff / 3) +
                 (in.NearMeshRepairPressure > 0 ? 1 : 0);
      if (out.NearWaterUnfinished)
      {
        pull += 1;
        target_margin += 24;
        target_start = std::min(target_start, in.FogWaterStartRatioCap);
      }
      else
      {
        target_start = std::min(target_start, 0.35f);
      }
      target = std::min(target, in.EffectiveRenderDistance - pull);
      target_margin += 16 + std::min(32, unfinished_eff * 4);
      if (in.FocusUnfinishedAhead > 0)
      {
        target_margin += 8 + std::min(24, in.FocusUnfinishedAhead * 3);
      }
      if (in.FocusMissingMesh > 0 &&
          (in.StreamPressure >= 2 || in.WallMs > in.FogPullInSevereWallMs))
      {
        target = std::min(target, target - 1);
        target_margin += 8;
        target_start = std::min(target_start, 0.40f);
      }
      const int fog_rd_max = std::max(1, in.EffectiveRenderDistance);
      const int fog_rd_min =
          std::min(fog_rd_max, std::max(1, in.FogRdMin));
      target = std::clamp(target, fog_rd_min, fog_rd_max);
      const double since_shrink =
          FogPullInLastShrink.time_since_epoch().count() == 0
              ? in.FogPullInShrinkSec
              : std::chrono::duration<double>(now - FogPullInLastShrink)
                    .count();
      if (target < FogPullInRd)
      {
        const bool urgent = in.NearMeshRepairPressure > 0 ||
                            in.FocusUnfinishedAhead >= 3 ||
                            (out.HoleDebtNow && in.PendingGpuAppliesN >= 8);
        if (urgent || since_shrink >= in.FogPullInShrinkSec)
        {
          FogPullInRd = urgent ? target : std::max(target, FogPullInRd - 1);
          FogPullInLastAdjust = now;
          FogPullInLastShrink = now;
        }
      }
      FogPullInRd = std::min(FogPullInRd, in.EffectiveRenderDistance);
      if (target_margin > FogPullInMarginHeld)
      {
        FogPullInMarginHeld = target_margin;
      }
      if (target_start < FogPullInStartRatioHeld)
      {
        FogPullInStartRatioHeld = target_start;
      }
      out.FogRd = FogPullInRd;
      out.FogMargin = FogPullInMarginHeld;
      out.FogStartRatio = FogPullInStartRatioHeld;
    }
    FogPullInRd = std::min(FogPullInRd, in.EffectiveRenderDistance);
    out.FogRd = FogPullInRd;
  }
  else
  {
    FogPullInRd = -1;
    FogPullInHoleHoldFrames = 0;
    FogPullInLastDebtSeen = {};
    FogPullInMarginHeld = -1;
    FogPullInStartRatioHeld = -1.0f;
  }

  const float target_horizon =
      std::min(FogHorizonBlocks(out.FogRd, out.FogMargin),
               RenderHorizonBlocks(in.EffectiveRenderDistance));
  const float target_start_max = std::max(16.0f, target_horizon * 0.85f);
  const float target_start = std::clamp(
      std::max(16.0f,
               target_horizon * std::clamp(out.FogStartRatio, 0.0f, 1.0f)),
      16.0f, target_start_max);

  if (FogPresentedHorizonBlocks < 0.0f || FogPresentedStartBlocks < 0.0f)
  {
    FogPresentedHorizonBlocks = target_horizon;
    FogPresentedStartBlocks = target_start;
    FogHorizonSmoother = {target_horizon, 0.0f};
    FogStartSmoother = {target_start, 0.0f};
  }
  else
  {
    double delta_sec =
        FogPresentationLastUpdate.time_since_epoch().count() == 0
            ? 0.0
            : std::chrono::duration<double>(now - FogPresentationLastUpdate)
                  .count();
    delta_sec = std::clamp(delta_sec, 0.0, 0.1);
    const FogRangeSmootherParams smoother_params{};
    FogPresentedHorizonBlocks = StepFogRangeSmoother(
        FogHorizonSmoother, target_horizon, static_cast<float>(delta_sec),
        smoother_params);
    FogPresentedStartBlocks = StepFogRangeSmoother(
        FogStartSmoother, target_start, static_cast<float>(delta_sec),
        smoother_params);
  }
  FogPresentedHorizonBlocks =
      std::min(FogPresentedHorizonBlocks,
               RenderHorizonBlocks(in.EffectiveRenderDistance));
  FogPresentedStartBlocks =
      std::clamp(FogPresentedStartBlocks, 16.0f,
                 std::max(16.0f, FogPresentedHorizonBlocks * 0.85f));
  FogHorizonSmoother.Value = FogPresentedHorizonBlocks;
  FogStartSmoother.Value = FogPresentedStartBlocks;
  FogPresentationLastUpdate = now;
  out.PresentedStartBlocks = FogPresentedStartBlocks;
  out.PresentedHorizonBlocks = FogPresentedHorizonBlocks;
  return out;
}

} // namespace cutum
