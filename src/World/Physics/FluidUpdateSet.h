#ifndef FLUIDUPDATESET_H
#define FLUIDUPDATESET_H

#include "World/Physics/PhysicsProfile.h"
#include <deque>
#include <glm/glm.hpp>
#include <unordered_set>
#include <vector>

// Fluid cells can be retired with their terrain section (RemoveSection).
#define CUBATARIUM_FLUID_TERRAIN_ADMISSION 1

namespace cutum
{

class UBlockWorld;
class UBlockDefinitionStorage;

struct FluidUpdateSetStats
{
  uint64_t Enqueued{0};
  uint64_t Processed{0};
  uint64_t Dropped{0};
  size_t Depth{0};
};

class UFluidUpdateSet
{
public:
  void SetBudgets(const PhysicsBudgets &budgets) { Budgets = budgets; }
  bool Enqueue(glm::ivec3 block_pos);
  void EnqueueFrontier(const UBlockWorld &world,
                       const UBlockDefinitionStorage &definitions,
                       glm::ivec3 center, int radius_blocks);
  /// Cells one tick may take, before any limit of the caller.
  int GetTickBudget() const;
  std::vector<glm::ivec3> PopBudgeted();
  std::vector<glm::ivec3> PopBudgeted(int budget);
  const FluidUpdateSetStats &GetStats() const { return Stats; }
  void Clear();
  /// Drops queued and retry cells of a retired terrain section; a later
  /// incarnation of the section must not inherit them. Returns cells removed.
  size_t RemoveSection(glm::ivec3 section);
  size_t Size() const { return Keys.size(); }

private:
  struct IVec3Hash
  {
    size_t operator()(const glm::ivec3 &v) const
    {
      size_t hash = static_cast<size_t>(v.x * 73856093);
      hash ^= static_cast<size_t>(v.y * 19349663);
      hash ^= static_cast<size_t>(v.z * 83492791);
      return hash;
    }
  };

  /// W6.3 (water audit E-2): cells dropped at the hard limit are remembered
  /// (bounded) and re-enqueued once the queue drains below half the limit —
  /// a large flood no longer stalls silently until an unrelated wake.
  static constexpr size_t kMaxDroppedRetry = 4096;
  static constexpr size_t kRetryBatchMax = 256;

  PhysicsBudgets Budgets;
  std::unordered_set<glm::ivec3, IVec3Hash> Keys;
  std::deque<glm::ivec3> Fifo;
  std::deque<glm::ivec3> DroppedRetry;
  FluidUpdateSetStats Stats;
};

} // namespace cutum

#endif
