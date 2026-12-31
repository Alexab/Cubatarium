#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

class UWorld;
class UWorldMeshService;
struct ColumnChunkSnapshot;
struct ColumnRecordBirthProducer;
struct ColumnRecordProducerProtocol;
enum class ColumnRecordProducerKind : unsigned;
struct LitApplyColumnInput;
struct LitApplyPlan;

// Installs completed relight calculations into mesh dirty/repair queues and
// updates column emerge/visual states without leaking planner execution into
// UWorld.
class ULitApplyInstaller
{
public:
  void Reset() noexcept;

  void ExecuteLitApplyPlan(UWorld &world, const LitApplyPlan &plan,
                           const glm::ivec2 &column, const glm::ivec3 &ground,
                           bool finalize_gate, bool light_repair_reserved);

  void MarkRelitChunksForMesh(UWorld &world,
                              const std::vector<glm::ivec3> &relit_chunks,
                              bool priority_mesh,
                              const std::vector<glm::ivec2> &primary_grounds,
                              bool finalize_pending_gate = true,
                              bool primary_only = false,
                              bool visible_draw_gate_repair = false);

private:
  struct AttemptRollback;
  struct BandRange;
  struct MarkRelitContext;

  static ColumnRecordBirthProducer BuildPlanOrigin(
      const UWorld &world, const LitApplyPlan &plan,
      const ColumnRecordProducerProtocol &birth_protocol,
      const glm::ivec3 &ground, bool finalize_gate, bool light_repair_reserved,
      ColumnRecordProducerKind kind, glm::ivec3 position, int admitted = 0);

  bool CheckShadowDemandSkip(UWorld &world, UWorldMeshService *mesh,
                             const LitApplyPlan &plan, const glm::ivec3 &coord,
                             const glm::ivec2 &column, const glm::ivec3 &ground,
                             bool finalize_gate, bool light_repair_reserved,
                             AttemptRollback &attempt_rollback);

  void RecordAdmittedStageTrace(UWorld &world, UWorldMeshService *mesh,
                                const glm::ivec3 &coord, bool priority,
                                bool visible_remesh_priority,
                                bool recent_draw_gate_reject,
                                double stage_ms, double demand_now_ms);

  void AdmitDirtyChunk(UWorld &world, UWorldMeshService *mesh,
                       const LitApplyPlan &plan, const glm::ivec3 &coord,
                       bool priority, const glm::ivec3 &focus_g,
                       const glm::ivec2 &column, const glm::ivec3 &ground,
                       bool finalize_gate, bool light_repair_reserved,
                       bool audit_relight, AttemptRollback &attempt_rollback,
                       int &dirty_admitted_n);

  void HandleEmptyRelitChunks(UWorld &world,
                              const std::vector<glm::ivec2> &primary_grounds,
                              bool finalize_pending_gate, bool slim_install,
                              bool enter_quiesce);

  void CollectPrimaryColumnSnapshots(UWorld &world,
                                     const std::vector<glm::ivec3> &relit_chunks,
                                     const glm::ivec2 &key, bool revision_stale,
                                     LitApplyColumnInput &in);

  void EvaluateRelightTerminal(UWorld &world, const glm::ivec2 &key,
                               const glm::ivec3 &ground,
                               LitApplyColumnInput &in, bool any_fully_dark,
                               bool any_still_stale, bool audit_relight,
                               AttemptRollback &attempt_rollback,
                               bool &open_sky_repair_required);

  void ProcessPrimaryColumn(UWorld &world,
                            const std::vector<glm::ivec3> &relit_chunks,
                            const glm::ivec2 &key, const BandRange &band,
                            const glm::ivec3 &ground,
                            const glm::ivec3 &column_origin,
                            int64_t focus_horiz, const MarkRelitContext &ctx);

  void ProcessNeighborSeamColumn(UWorld &world, const glm::ivec2 &key,
                                 const BandRange &band,
                                 const glm::ivec3 &ground, int64_t focus_horiz,
                                 const MarkRelitContext &ctx);

  void FinalizeOrphanPrimaryGrounds(
      UWorld &world, const std::vector<glm::ivec2> &primary_grounds,
      const std::vector<glm::ivec2> &covered_columns, bool priority_mesh);

  uint64_t NextLrAttempt{1};
  uint64_t NextVisualAttempt{1};
  uint64_t NextStaleAttempt{1};
  int StandSeamRelitFrames{0};
};

} // namespace cutum
