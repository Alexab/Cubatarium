#pragma once

#include "World/Math/BlockTypes.h"
#include "World/Math/FluidCellState.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace cutum
{

enum class FluidSpreadPhase : uint8_t
{
  Cell,
  Column
};

struct FluidSpreadChange
{
  glm::ivec3 BlockPos{0};
  glm::ivec3 NeighborPos{0};
  BlockId FluidId{BLOCK_AIR};
  FluidCellState NewState{};
  bool RemovedFluid{false};
};

struct FluidSpreadStats
{
  uint64_t Candidates{0};
  uint64_t Applied{0};
  /// Off-phase liquid tick dropped without work — caller must re-enqueue so
  /// ForceEnqueue place wakes are not silently lost until another seed.
  bool NeedsReschedule{false};
  std::vector<FluidSpreadChange> Changes;
};

} // namespace cutum
