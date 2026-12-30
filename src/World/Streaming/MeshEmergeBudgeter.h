#pragma once

namespace cutum
{

struct ProceduralSettings;

struct EmergeFrameBudget
{
  int MaxChunkCommits{3};
  int MaxLoadOps{4};
  int MaxMeshDrain{8};
  int MaxMeshSchedule{8};
  /// MeshWorkAdmission::Mode after TickMeshEmerge finalize (0=Normal…).
  int AdmissionMode{0};
  int DirtyAdmitBudget{8};
  int GpuApplyMax{4};
};

/// Computes per-frame chunk commit, load, and mesh drain/schedule budgets for
/// streaming emerge and cooperative warmup paths.
class UMeshEmergeBudgeter
{
public:
  static constexpr int kDefaultMeshDrain = 12;
  static constexpr int kDefaultMeshSchedule = 12;
  static constexpr int kWarmupMeshFlush = 256;

  static EmergeFrameBudget ComputeBudget(const ProceduralSettings &procedural,
                                         float movement_speed,
                                         int default_load_ops,
                                         double last_frame_ms = 0.0);
  static EmergeFrameBudget WarmupBudget(int mesh_flush = kWarmupMeshFlush);
  static EmergeFrameBudget CooperativeWarmupBudget(int coop_budget);
  static EmergeFrameBudget CreateMeshWarmupBudget(int coop_budget);
};

} // namespace cutum
