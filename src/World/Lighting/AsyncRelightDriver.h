#pragma once

#include "World/Lighting/RelightQueueInputs.h"
#include "World/Lighting/RelightRequestAdmission.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <vector>

namespace cutum
{

class UWorld;
class USharedCpuJobPool;
class PhysicsEditInvalidations;
struct RelightComputeResult;
struct RelightJobSpec;
struct VisualBlackTraceRecord;

// Drives asynchronous relight submission, retry draining, stale-input
// validation, light field installation, certificate publication, and remesh
// handoff on behalf of UWorld.
class UAsyncRelightDriver
{
public:
  void Reset() noexcept;

  void ApplyEditFastRelight(UWorld &world,
                            const std::vector<glm::ivec3> &block_positions,
                            PhysicsEditInvalidations *batch);
  void UpdateEditRelightTelemetry(UWorld &world);
  void TickPlayerRelightMeshBurst(UWorld &world);

  static RelightRequestAdmission MakeRelightAdmission(
      const UWorld &world, const RelightJobSpec &input, uint64_t job_id,
      const RelightJobSpec *predecessor,
      RelightRequestAdmission::Path path) noexcept;

  std::shared_ptr<USharedCpuJobPool> EnsureSharedCpuJobPool(UWorld &world);
  void EnsureAsyncRelightBuilder(UWorld &world);

  bool HasAsyncRelightJobIdRoom(const UWorld &world) const;
  bool HasAsyncRelightAdmissionRoom(const UWorld &world) const;
  static RelightCaptureInputDomain ReadDeferredRelightInput(
      const UWorld &world, uint64_t job_id) noexcept;
  std::optional<RelightOwnerInputs> ReadRelightOwnerInputs(
      const UWorld &world) const;

  bool EnqueueAsyncPlayerRelight(UWorld &world,
                                 const std::vector<glm::ivec3> &block_positions,
                                 int min_world_y);
  bool EnqueueAsyncTerrainColumnRelight(UWorld &world, int world_x, int world_z,
                                        int min_y, int max_y,
                                        bool include_skylight,
                                        bool include_block_light,
                                        bool finalize_pending_gate,
                                        bool visible_draw_gate_repair,
                                        const char *audit_source);
  bool EnqueueAsyncChunkSkylightRelight(UWorld &world, glm::ivec3 chunk_coord,
                                        int frontier_iterations);
  bool EnqueueAsyncChunkRelight(UWorld &world, glm::ivec3 chunk_coord,
                                bool include_skylight, bool include_block_light,
                                int frontier_iterations);

  int DrainAsyncRelightResults(UWorld &world, int max_per_frame,
                               bool priority_mesh,
                               bool enqueue_background_frontier);

  void TraceRelightWatchdog(UWorld &world);

  bool HasPendingAsyncRelightWork(const UWorld &world) const;
  int GetAsyncRelightInFlightCount(const UWorld &world) const;
  size_t GetRelightCompletedSize(const UWorld &world) const;
  size_t GetRelightCompletedCapacity(const UWorld &world) const;
  uint64_t GetRelightCompletedDiscardedOverflow(const UWorld &world) const;
  void SetRelightCompletedCapacity(UWorld &world, size_t cap);
  bool IsAsyncRelightColumnInFlight(const UWorld &world,
                                    glm::ivec2 ground_xz) const;
  void ReleaseInactiveAsyncRelightColumn(UWorld &world, glm::ivec2 column);
  bool IsTerrainColumnRelightQueued(const UWorld &world,
                                    glm::ivec2 ground_xz) const;
  void PopulateRendererRelightQueueTrace(const UWorld &world,
                                         glm::ivec2 chunk_column,
                                         VisualBlackTraceRecord &trace) const;
  void ReconcileAsyncRelightColumnInFlight(UWorld &world);
  uint64_t GetRelightDiscardedLateCount(const UWorld &world) const;
  void WaitForPendingRelightJobs(UWorld &world);
  bool WaitForPendingRelightJobsFor(UWorld &world,
                                    std::chrono::milliseconds timeout);
  void CancelAsyncRelightWork(UWorld &world);

private:
  struct DrainBudget;
  struct ApplyPreparation;

  enum class ValidationOutcome
  {
    Current,
    Requeued,
    RetryBreak,
  };

  void DrainDeferredRetries(
      UWorld &world, int max_per_frame,
      std::chrono::high_resolution_clock::time_point t0,
      double miss_reserved_ms);

  DrainBudget ComputeApplyBudget(const UWorld &world, int max_per_frame,
                                 double miss_reserved_ms) const;

  ValidationOutcome ValidateOrRequeueResult(UWorld &world,
                                            const RelightComputeResult &result,
                                            bool audit_relight);

  std::optional<ApplyPreparation> PrepareLightApply(
      UWorld &world, const RelightComputeResult &result);

  void InstallLightResult(UWorld &world, const RelightComputeResult &result,
                          ApplyPreparation &work, bool audit_relight,
                          int &audit_unsatisfied_solid_n,
                          int &audit_ownerless_solid_n);

  void ScheduleRemeshAndFinalize(UWorld &world,
                                 const RelightComputeResult &result,
                                 ApplyPreparation &work,
                                 const DrainBudget &budget, bool priority_mesh,
                                 bool enqueue_background_frontier,
                                 bool audit_relight,
                                 int audit_unsatisfied_solid_n,
                                 int audit_ownerless_solid_n);

  void UpdateDrainTelemetry(
      UWorld &world, const DrainBudget &budget, int applied,
      bool stopped_by_time, bool stopped_by_cap,
      std::chrono::high_resolution_clock::time_point t0);

  double LastWatchdogReportMs{0.0};
};

} // namespace cutum
