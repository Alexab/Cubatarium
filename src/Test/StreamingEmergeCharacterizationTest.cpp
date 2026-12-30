#include "World/Streaming/FaceDebtRepairQueue.h"
#include "World/Streaming/FogAndRdController.h"
#include "World/Streaming/SoftDeferEmptyTracker.h"

#include <chrono>
#include <iostream>
#include <vector>

namespace cutum_test
{
namespace
{

int Failures = 0;

void Check(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL [streaming_emerge_char]: " << msg << "\n";
    ++Failures;
  }
}

} // namespace

int RunFogPullInTests()
{
  Failures = 0;
  cutum::UFogAndRdController ctrl;
  const auto t0 = std::chrono::steady_clock::now();

  // 1. Adaptive RD shrinks under heavy dirty backlog and respects hysteresis.
  {
    cutum::AdaptiveRdInput in{};
    in.AdaptiveEnabled = true;
    in.BaseRenderDistance = 6;
    in.DirtyCount = 96;
    in.PhysicsStepMs = 10.0;
    const int rd1 = ctrl.UpdateAdaptiveRenderDistance(in, t0);
    Check(rd1 == 5, "Adaptive RD shrinks by 1 under dirty > 64");
    const int rd2 = ctrl.UpdateAdaptiveRenderDistance(
        in, t0 + std::chrono::milliseconds(500));
    Check(rd2 == 5, "Adaptive RD holds during hysteresis window");
    const int rd3 =
        ctrl.UpdateAdaptiveRenderDistance(in, t0 + std::chrono::seconds(3));
    Check(rd3 == 4, "Adaptive RD shrinks again after hysteresis elapses");
    Check(ctrl.IsAdaptiveBelowBase(6),
          "IsAdaptiveBelowBase detects demoted adaptive RD");
  }

  // 2. Fog pull-in latches on missing mesh, enforces min RD and water boost,
  //    then clears after quiet grace window.
  {
    ctrl.Reset();
    cutum::FogPullInInput fin{};
    fin.FogPullInEnabled = true;
    fin.FogWaterUnfinishedBoost = true;
    fin.EffectiveRenderDistance = 6;
    fin.DistanceFogEndMarginBlocks = 8;
    fin.BaseFogStartRatio = 0.75f;
    fin.FogWaterStartRatioCap = 0.25f;
    fin.FogRdMin = 2;
    fin.FocusMissingMesh = 2;
    fin.MissHoriz = 1;
    fin.FocusUnfinishedAhead = 4;
    fin.NearMeshRepairPressure = 1;
    fin.NearWaterContext = true;

    const auto out_latched = ctrl.UpdateFogPullIn(fin, t0);
    Check(out_latched.HoleDebtNow && out_latched.HoleDebt,
          "Fog pull-in latches hole debt on near missing mesh");
    Check(out_latched.NearWaterUnfinished,
          "Near water context activates water unfinished boost");
    Check(out_latched.FogRd >= fin.FogRdMin &&
              out_latched.FogRd < fin.EffectiveRenderDistance,
          "Latched fog RD pulls in within [FogRdMin, EffectiveRenderDistance)");
    Check(out_latched.FogStartRatio <= fin.FogWaterStartRatioCap + 1e-4f,
          "Water boost clamps fog start ratio");
    Check(out_latched.FogMargin > fin.DistanceFogEndMarginBlocks,
          "Latched hole debt tightens fog end margin");

    // Clear conditions before grace expires keep hold active.
    fin.FocusMissingMesh = 0;
    fin.FocusUnfinishedAhead = 0;
    fin.NearMeshRepairPressure = 0;
    const auto out_grace =
        ctrl.UpdateFogPullIn(fin, t0 + std::chrono::seconds(1));
    Check(out_grace.HoleDebt && out_grace.HoleHoldFrames > 0,
          "Hole debt hold persists inside quiet grace window");

    // After quiet grace window elapses, hole debt clears immediately.
    const auto out_clear =
        ctrl.UpdateFogPullIn(fin, t0 + std::chrono::seconds(5));
    Check(!out_clear.HoleDebt && out_clear.HoleHoldFrames == 0,
          "Clear conditions release hole debt after quiet grace window");
    Check(out_clear.FogRd == fin.EffectiveRenderDistance,
          "Fog RD mirrors visual RD after hole debt clears");
  }

  return Failures;
}

int RunSoftDeferEmptyTests()
{
  Failures = 0;
  cutum::USoftDeferEmptyTracker tracker;

  const glm::ivec3 c0(0, 1, 0);
  const glm::ivec3 c1(1, 1, 0);
  const glm::ivec3 c2(2, 1, 0);

  // Frame 1: observe 3 empties with max_owned = 2 -> owns 2, ages = 1.
  const auto s1 = tracker.UpdateObserved({c0, c1, c2}, /*max_owned=*/2);
  Check(s1.ActiveCount == 3 && s1.MaxAgeFrames == 1,
        "First tick records all observed empties at age 1");
  Check(s1.NewlyOwnedCount == 2 && tracker.OwnedCount() == 2,
        "Ownership respects max_owned cap");
  Check(tracker.IsOwned(c0) && tracker.IsOwned(c1) && !tracker.IsOwned(c2),
        "Initial ownership starts at offset 0");

  // Frame 2: c0 healed (absent), c1 & c2 remain -> c0 pruned, c2 promoted.
  const auto s2 = tracker.UpdateObserved({c1, c2}, /*max_owned=*/2);
  Check(s2.PrunedCount == 1 && !tracker.IsOwned(c0) &&
            tracker.GetAgeFrames(c0) == 0,
        "Healed empty is pruned from age and ownership sets");
  Check(tracker.GetAgeFrames(c1) == 2 && tracker.GetAgeFrames(c2) == 2,
        "Surviving empties increment age to 2");
  Check(tracker.IsOwned(c1) && tracker.IsOwned(c2) && tracker.OwnedCount() == 2,
        "Rotating scan promotes newly eligible empty into freed owner slot");

  // O18 scratch buffer reuse preserves allocated capacity across ticks.
  auto &buf_a = tracker.AcquireScratchA();
  buf_a.reserve(32);
  buf_a.push_back(c1);
  const size_t cap_before = tracker.ScratchACapacity();
  auto &buf_a2 = tracker.AcquireScratchA();
  Check(buf_a2.empty() && tracker.ScratchACapacity() >= cap_before &&
            cap_before >= 32,
        "Scratch buffer clears without releasing capacity between ticks");

  tracker.Reset();
  Check(tracker.ActiveCount() == 0 && tracker.OwnedCount() == 0 &&
            tracker.GetScanOffset() == 0,
        "Reset clears tracker state completely");
  return Failures;
}

int RunFaceDebtRepairTests()
{
  Failures = 0;
  cutum::UFaceDebtRepairQueue queue;
  const glm::ivec3 a(0, 0, 0);
  const glm::ivec3 b(1, 0, 0);
  const glm::ivec3 c(2, 0, 0);

  Check(queue.Enqueue(a) && queue.Enqueue(b) && queue.Enqueue(c),
        "Distinct coordinates enqueue into face debt queue");
  Check(!queue.Enqueue(b) && queue.Size() == 3,
        "Duplicate coordinate is deduplicated");

  // Budgeted drain: process 2 of 3; resolve a, requeue b.
  std::vector<glm::ivec3> visited;
  const int processed = queue.Drain(
      2,
      [&](glm::ivec3 coord)
      {
        visited.push_back(coord);
        return coord == a ? cutum::UFaceDebtRepairQueue::DrainAction::Resolved
                          : cutum::UFaceDebtRepairQueue::DrainAction::Requeue;
      });
  Check(processed == 2 && visited.size() == 2 && visited[0] == a &&
            visited[1] == b,
        "Drain respects FIFO order and budget");
  Check(!queue.Contains(a) && queue.Contains(b) && queue.Contains(c) &&
            queue.Size() == 2,
        "Resolved item is removed and requeued item stays tracked");

  // Epoch reset clears queue when epoch changes and is a no-op when unchanged.
  queue.ResetForEpoch(7);
  Check(queue.Empty() && queue.GetWorldEpoch() == 7,
        "ResetForEpoch clears pending items on epoch transition");
  Check(queue.Enqueue(c), "Coordinate can be re-enqueued after epoch reset");
  queue.ResetForEpoch(7);
  Check(queue.Size() == 1 && queue.Contains(c),
        "ResetForEpoch with identical epoch preserves pending items");

  return Failures;
}

} // namespace cutum_test
