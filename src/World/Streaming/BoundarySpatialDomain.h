#pragma once
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Math/ChunkMeshFace.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include <climits>
#include <vector>

namespace cutum
{
// Per invocation. Columns and sections count distinct keys at most once
// per input. Visits also charge coincident paths and repeated inputs.
// Never subtract shared keys across calls, queue owners or generations.
struct BoundarySpatialDomain
{
  struct Bounds
  {
    uint64_t columns{}, sections{}, visits{}, dependency{}, stale_light{};
  };

  static std::optional<Bounds> Add(Bounds a, Bounds b) noexcept
  {
    if (b.columns > UINT64_MAX - a.columns || b.sections > UINT64_MAX - a.sections ||
        b.visits > UINT64_MAX - a.visits || b.dependency > UINT64_MAX - a.dependency ||
        b.stale_light > UINT64_MAX - a.stale_light)
      return std::nullopt;
    return Bounds{a.columns + b.columns, a.sections + b.sections, a.visits + b.visits,
                  a.dependency + b.dependency, a.stale_light + b.stale_light};
  }

  static constexpr uint64_t Width(int axis) noexcept
  {
    return 1u + (axis != INT_MIN) + (axis != INT_MAX);
  }

  static Bounds Changed(glm::ivec3 input) noexcept
  {
    const auto columns = Width(input.x) * Width(input.z);
    const auto sections = columns * Width(input.y) - 1;
    // The center XZ still occurs in a vertical neighbor. Ordinary and
    // stale-light tickets may coexist for every admitted dependent.
    return {columns, sections, sections, sections, sections};
  }

  static std::optional<Bounds> BatchUpper(uint64_t inputs) noexcept
  {
    if (inputs > UINT64_MAX / 26) return std::nullopt;
    return Bounds{9 * inputs, 26 * inputs, 26 * inputs, 26 * inputs, 26 * inputs};
  }

  static std::optional<Bounds> Dependencies(const std::vector<glm::ivec3> &changed) noexcept
  {
    // No second traversal of changed_input_chunks on a streaming frame.
    if (changed.size() == 1) return Changed(changed.front());
    return BatchUpper(changed.size());
  }

  static Bounds Direct(glm::ivec3) noexcept { return {1, 1, 1, 1, 1}; }

  static Bounds Seamed(glm::ivec3 center, int low, int high, bool neighbors) noexcept
  {
    if (low > high) return {};
    const auto columns = neighbors ? Width(center.x) * Width(center.z) : 1;
    const auto slices = uint64_t(int64_t(FloorDiv(high, CHUNK_SIZE)) -
                                 FloorDiv(low, CHUNK_SIZE) + 1);
    return {columns, columns * slices, columns * slices};
  }

  static Bounds FluidColumns(glm::ivec3 center, bool neighbors) noexcept
  {
    // This counts horizontal invalidation requests, not downstream meshes.
    return Seamed(center, 0, 0, neighbors);
  }

  static Bounds FaceFront(glm::ivec3 target) noexcept
  {
    // The overlay refresh may alter the mask before the face loop. Allow
    // all six faces and all six halo reads per representable peer.
    uint64_t visits = 1, peers = 0;
    for (int face = 0; face < 6; ++face)
    {
      const auto peer = OffsetChunkForRepair(target, ChunkMeshFaceNeighborDelta(face));
      if (!peer) continue;
      ++peers;
      ++visits;
      for (int side = 0; side < 6; ++side)
        if (OffsetChunkForRepair(*peer, ChunkMeshFaceNeighborDelta(side))) ++visits;
    }
    // Closed Manhattan ball of radius two: 13 columns and 25 sections.
    // The dependency notifications themselves address only the target.
    return {std::min<uint64_t>(13, visits), std::min<uint64_t>(25, visits),
            visits, peers + 1, 0};
  }

  struct Drain
  {
    uint64_t retained{}, attempts{}, transient_fronts{};
    Bounds touched{};
  };

  static std::optional<Drain> FaceDrain(const UChunkEmergeCoordinator &owner,
                                        int budget) noexcept
  {
    const auto &queue = owner.PendingFaceDebtRepairs_;
    const uint64_t n = queue.size();
    if (n != owner.PendingFaceDebtRepairSet_.size()) return std::nullopt;
    const uint64_t attempts = RepairQueueAttemptCount(queue.size(), budget);
    if (!attempts) return Drain{n, 0, n, {}};
    if (n == UINT64_MAX || !owner.PendingFaceDebtRepairSet_.count(queue.front()))
      return std::nullopt;
    // Charge the actual front then the worst representable footprint for
    // each remaining attempt. Requeue can temporarily duplicate one front.
    const auto rest = attempts - 1;
    const auto total = Add(FaceFront(queue.front()),
        {13 * rest, 25 * rest, 43 * rest, 7 * rest, 0});
    if (!total) return std::nullopt;
    return Drain{n, attempts, n + 1, *total};
  }
};
}
