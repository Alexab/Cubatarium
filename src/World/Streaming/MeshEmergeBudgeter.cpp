#include "World/Streaming/MeshEmergeBudgeter.h"

#include "World/Streaming/MeshDeliveryBudget.h"
#include "WorldGen/Core/ProceduralSettings.h"

#include <algorithm>
#include <thread>

namespace cutum
{

EmergeFrameBudget UMeshEmergeBudgeter::ComputeBudget(
    const ProceduralSettings &procedural, float movement_speed,
    int default_load_ops, double last_frame_ms)
{
  EmergeFrameBudget budget;
  const bool boost = movement_speed > procedural.MovementSpeedBoostThreshold;
  budget.MaxChunkCommits = boost ? procedural.MaxChunkCommitsPerFrameBoost
                                 : procedural.MaxChunkCommitsPerFrame;
  budget.MaxLoadOps =
      boost ? procedural.MaxLoadOpsPerFrameBoost : default_load_ops;
  budget.MaxMeshDrain = kDefaultMeshDrain;
  budget.MaxMeshSchedule = kDefaultMeshSchedule;
  const bool moving = movement_speed > procedural.MovementPrefetchThreshold;
  if (moving)
  {
    // Phase C: 8ms emerge contract — cap mesh work while cruising.
    budget.MaxMeshDrain = std::min(budget.MaxMeshDrain, 6);
    budget.MaxMeshSchedule = std::min(budget.MaxMeshSchedule, 6);
    budget.MaxChunkCommits = std::min(budget.MaxChunkCommits, 1);
  }
  if (last_frame_ms > 24.0)
  {
    // Hitch: cut commits/load, keep mesh drain so Dirty does not spiral.
    budget.MaxChunkCommits = 1;
    budget.MaxLoadOps = std::max(1, budget.MaxLoadOps / 2);
  }
  else if (last_frame_ms > 20.0 && boost)
  {
    budget.MaxChunkCommits = std::max(2, budget.MaxChunkCommits) - 1;
    budget.MaxLoadOps = std::max(2, budget.MaxLoadOps) - 1;
  }
  if (boost && last_frame_ms <= 20.0)
  {
    budget.MaxMeshDrain = std::max(
        budget.MaxMeshDrain,
        MeshDeliveryBudget::Scale(budget.MaxChunkCommits, 2, 0));
    budget.MaxMeshSchedule = budget.MaxMeshDrain;
  }
  return budget;
}

EmergeFrameBudget UMeshEmergeBudgeter::WarmupBudget(int mesh_flush)
{
  EmergeFrameBudget budget;
  budget.MaxChunkCommits = mesh_flush;
  budget.MaxLoadOps = mesh_flush;
  budget.MaxMeshDrain = mesh_flush;
  budget.MaxMeshSchedule = mesh_flush;
  return budget;
}

EmergeFrameBudget UMeshEmergeBudgeter::CooperativeWarmupBudget(int coop_budget)
{
  const int mesh = MeshDeliveryBudget::Warmup(false, coop_budget);
  EmergeFrameBudget budget;
  budget.MaxMeshDrain = mesh;
  budget.MaxMeshSchedule = mesh;
  return budget;
}

EmergeFrameBudget UMeshEmergeBudgeter::CreateMeshWarmupBudget(int coop_budget)
{
  const auto hardware = std::thread::hardware_concurrency();
  const int threads = int(std::clamp(hardware ? hardware : 4u, 2u, 16u));
  const int mesh =
      MeshDeliveryBudget::Scale(coop_budget, 24, threads * 32, 512);
  EmergeFrameBudget budget;
  budget.MaxMeshDrain = mesh;
  budget.MaxMeshSchedule = mesh;
  return budget;
}

} // namespace cutum
