#pragma once
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Streaming/ColumnFlowRecordDomain.h"
#include "World/Streaming/RelightInstallPlanner.h"

namespace cutum
{
// Direct store operations from a single relight notification. Re-read at
// each invocation: neither the vectors nor the world are retained here.
struct ColumnRelitRecordDomain
{
  struct Limits
  {
    uint64_t keys{}, snapshots{}, terminals{}, dirty{}, flow{}, calls{}, nodes{}, bytes{};
  };

  static bool Supported(const std::vector<glm::ivec3> &chunks,
                        const std::vector<glm::ivec2> &grounds) noexcept
  {
    return std::all_of(chunks.begin(), chunks.end(),
               [](glm::ivec3 c) { return RepairChunkBlockOrigin(c).has_value(); }) &&
           std::all_of(grounds.begin(), grounds.end(), [](glm::ivec2 g) {
             return RepairChunkBlockOrigin(g.x) && RepairChunkBlockOrigin(g.y);
           });
  }

  static int LastBlock(int origin) noexcept
  {
    // Precondition: origin was returned by RepairChunkBlockOrigin.
    return origin + (CHUNK_SIZE - 1);
  }

  static bool PlanSupported(const LitApplyPlan &plan, glm::ivec2 column,
                            glm::ivec3 ground) noexcept
  {
    if (!RepairChunkBlockOrigin(ground) || column != glm::ivec2(ground.x, ground.z))
      return false;
    if (plan.enqueue_first_mesh && plan.first_mesh_column != glm::ivec2(0) &&
        plan.first_mesh_column != column) return false;
    // PlanColumnInstall only emits coordinates of its own band's snapshots.
    for (const auto *list : {&plan.mark_dirty_priority, &plan.mark_dirty,
                             &plan.prefer_kick_gpu, &plan.request_raa})
      for (auto c : *list)
        if (c.x != column.x || c.z != column.y || !RepairChunkBlockOrigin(c.y))
          return false;
    return true;
  }

  static std::optional<Limits> PlanUpper(const UColumnRecordStore &store,
      const LitApplyPlan &plan, glm::ivec2 column, glm::ivec3 ground,
      bool finalize) noexcept
  {
    if (!PlanSupported(plan, column, ground)) return std::nullopt;
    Limits v;
    v.keys = 1;
    v.dirty = uint64_t(plan.mark_dirty_priority.size()) + plan.mark_dirty.size();
    if (v.dirty > INT_MAX) return std::nullopt;
    v.flow = plan.enqueue_first_mesh;
    // Entry, optional stall, at most one dark repair per dirty element,
    // one progress note, optional state transition and first mesh transfer.
    v.calls = 1 + plan.note_prefer_kick_stall + v.dirty + (v.dirty != 0) +
              (finalize ? 3 : 0) + v.flow * ColumnFlowRecordDomain::ExternalCalls(true);
    return Price(store, v);
  }

  static std::optional<Limits> BatchUpper(const UColumnRecordStore &store,
      const std::vector<glm::ivec3> &chunks, const std::vector<glm::ivec2> &grounds,
      bool finalize, bool primary_only, bool visible) noexcept
  {
    if (!Supported(chunks, grounds)) return std::nullopt;
    return Project(store, chunks.size(), grounds.size(), finalize, primary_only, visible);
  }

  static std::optional<Limits> Project(const UColumnRecordStore &store,
      uint64_t chunks, uint64_t grounds, bool finalize, bool primary_only, bool visible) noexcept
  {
    // The planner uses signed schedule counters. Each dirty list contains
    // unique snapshot coordinates. Both lists can contain the same slice.
    if (chunks > INT_MAX / 2 || grounds > (UINT64_MAX - 16 * chunks) / 6)
      return std::nullopt;
    Limits v;
    const auto primary = (finalize || visible) ? std::min(chunks, grounds) : 0;
    v.snapshots = primary ? chunks : 0;
    v.terminals = primary;
    v.dirty = 2 * v.snapshots;
    // Each XZ band is either primary or a seam. The first mesh reuses it.
    v.flow = primary_only ? primary : chunks;
    v.keys = primary_only ? primary : chunks;
    if (finalize) v.keys += grounds; // allow every untouched orphan
    // Per primary: terminal, plan entry, stall, progress and optional emerge.
    // Orphans can go through both LitReady and Meshing. Empty input uses
    // only the first of those transitions.
    v.calls = v.snapshots + v.dirty + primary * (finalize ? 7 : 4) +
              v.flow * ColumnFlowRecordDomain::ExternalCalls(true) +
              (finalize ? grounds * (chunks ? 6 : 3) : 0);
    return Price(store, v);
  }

private:
  static std::optional<Limits> Price(const UColumnRecordStore &store, Limits v) noexcept
  {
    const auto source = store.ReadBirthSource();
    const auto before = source.TypedNodesUpper();
    if (!before || v.keys >= UINT64_MAX - *before) return std::nullopt;
    v.nodes = *before + v.keys;
    if (v.nodes >= SIZE_MAX / source.node_request_bytes) return std::nullopt;
    v.bytes = (v.nodes + 1) * source.node_request_bytes;
    return v;
  }
};
}
