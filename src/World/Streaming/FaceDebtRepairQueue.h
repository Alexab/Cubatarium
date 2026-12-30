#pragma once

#include "World/Math/GridMath.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <unordered_set>

namespace cutum
{

/// Deduplicated FIFO repair queue for chunk face-debt repairs, supporting
/// rollback-safe enqueue, world-epoch reset, and budgeted round-robin drain.
class UFaceDebtRepairQueue
{
public:
  enum class DrainAction
  {
    Resolved,
    Requeue
  };

  bool Enqueue(glm::ivec3 coord);
  void ResetForEpoch(uint64_t world_epoch);
  void Clear();

  /// Process up to budget items in FIFO order. Return Resolved to pop/remove
  /// or Requeue to rotate the item to the back of the queue.
  int Drain(int budget, const std::function<DrainAction(glm::ivec3)> &visitor);

  bool Contains(glm::ivec3 coord) const;
  size_t Size() const noexcept { return Queue_.size(); }
  bool Empty() const noexcept { return Queue_.empty(); }
  uint64_t GetWorldEpoch() const noexcept { return WorldEpoch_; }

  static bool EnqueueInto(std::deque<glm::ivec3> &queue,
                          std::unordered_set<glm::ivec3, IVec3Hash> &set,
                          glm::ivec3 coord);
  static bool ResetEpochOn(std::deque<glm::ivec3> &queue,
                           std::unordered_set<glm::ivec3, IVec3Hash> &set,
                           uint64_t &stored_epoch, uint64_t mesh_world_epoch);

private:
  std::deque<glm::ivec3> Queue_;
  std::unordered_set<glm::ivec3, IVec3Hash> Set_;
  uint64_t WorldEpoch_{0};
};

} // namespace cutum
