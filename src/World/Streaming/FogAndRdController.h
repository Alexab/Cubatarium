#pragma once

#include "World/View/FogRangeSmoother.h"

#include <chrono>
#include <cstddef>

namespace cutum
{

struct AdaptiveRdInput
{
  bool AdaptiveEnabled{false};
  int BaseRenderDistance{4};
  double PhysicsStepMs{0.0};
  size_t DirtyCount{0};
  int GenBacklogTotal{0};
  int MissHoriz{0};
  int DirtyFmN{0};
  int MeshDirtyScheduleOkN{0};
  int MeshAdmissionMode{0};
  int RelightFifoN{0};
};

struct FogPullInInput
{
  bool FogPullInEnabled{true};
  bool FogWaterUnfinishedBoost{true};
  int EffectiveRenderDistance{4};
  int DistanceFogEndMarginBlocks{0};
  float BaseFogStartRatio{0.75f};
  float FogWaterStartRatioCap{0.30f};
  int FogRdMin{2};
  double FogPullInShrinkSec{1.0};
  double FogPullInSevereWallMs{120.0};
  double WallMs{0.0};
  int FocusMissingMesh{0};
  int MissHoriz{0};
  int FocusUnfinishedAhead{0};
  int NearMeshRepairPressure{0};
  int VisibleBlackFullyDarkStalledN{0};
  int VisibleBlackFocusN{0};
  int PendingGpuAppliesN{0};
  int StreamPressure{0};
  bool NearWaterContext{false};
};

struct FogPullInOutput
{
  int FogRd{4};
  int FogMargin{0};
  float FogStartRatio{0.75f};
  bool NearWaterUnfinished{false};
  bool HoleDebtNow{false};
  bool ClearConditions{false};
  bool HoleDebt{false};
  int HoleHoldFrames{0};
  double DebtQuietMs{-1.0};
  float PresentedStartBlocks{16.0f};
  float PresentedHorizonBlocks{64.0f};
};

/// Owns adaptive effective render distance, fog pull-in hole-debt latch,
/// and asymmetric second-order fog horizon/start presentation smoothing.
class UFogAndRdController
{
public:
  static constexpr int kAdaptiveRdMin = 3;
  static constexpr double kAdaptiveRdHysteresisSec = 2.5;
  static constexpr double kFogDebtClearGraceSec = 4.0;
  static constexpr int kFogHoleHoldFrames = 30;
  static constexpr int kFogHoleDecayPerFrame = 3;

  void Reset();

  int UpdateAdaptiveRenderDistance(const AdaptiveRdInput &in,
                                   std::chrono::steady_clock::time_point now);
  void ClampAdaptiveAfterMemoryShrink(int new_effective_rd);
  bool IsAdaptiveBelowBase(int rd_base) const noexcept;
  int GetAdaptiveEffectiveRd() const noexcept { return AdaptiveEffectiveRd; }

  FogPullInOutput UpdateFogPullIn(const FogPullInInput &in,
                                  std::chrono::steady_clock::time_point now);

  float GetPresentedHorizonBlocks() const noexcept
  {
    return FogPresentedHorizonBlocks;
  }
  float GetPresentedStartBlocks() const noexcept
  {
    return FogPresentedStartBlocks;
  }

private:
  int AdaptiveEffectiveRd{-1};
  double PhysMsEma{0.0};
  std::chrono::steady_clock::time_point AdaptiveRdLastAdjust{};
  int FogPullInRd{-1};
  std::chrono::steady_clock::time_point FogPullInLastAdjust{};
  std::chrono::steady_clock::time_point FogPullInLastShrink{};
  int FogPullInHoleHoldFrames{0};
  std::chrono::steady_clock::time_point FogPullInLastDebtSeen{};
  int FogPullInMarginHeld{-1};
  float FogPullInStartRatioHeld{-1.0f};
  float FogPresentedHorizonBlocks{-1.0f};
  float FogPresentedStartBlocks{-1.0f};
  FogRangeSmootherState FogHorizonSmoother{};
  FogRangeSmootherState FogStartSmoother{};
  std::chrono::steady_clock::time_point FogPresentationLastUpdate{};
};

} // namespace cutum
