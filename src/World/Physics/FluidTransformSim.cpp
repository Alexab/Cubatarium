#include "World/Physics/FluidTransformSim.h"


#include "Blocks/BlockDefinitionStorage.h"
#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"
#include "World/Physics/FluidBlockResolver.h"
#include "World/Physics/FluidFillPolicy.h"
#include "World/Physics/FluidKindPresetUtil.h"
#include "World/Physics/FluidPermeabilityUtil.h"
#include "World/Physics/FluidSpreadSystem.h"
#include "World/Physics/FluidTuning.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Physics/LiquidDebugTrace.h"

#include <algorithm>
#include <array>

namespace cutum
{

namespace
{

enum class NeighborAxis
{
  Upper,
  Lower,
  Horizontal,
};

bool IsLiquidId(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetById(id))
  {
    return def->Physics.IsLiquid;
  }
  return false;
}

bool IsWaterKind(const UBlockDefinitionStorage &definitions, BlockId id)
{
  return IsWaterFluidDefinition(definitions.GetById(id));
}

bool IsFluidPermeableId(const UBlockDefinitionStorage &definitions, BlockId id)
{
  return IsFluidPermeableFromDefinition(id, definitions.GetById(id),
                                        IsLiquidId(definitions, id));
}

bool CellHasActiveFluid(const UBlockWorld &blockWorld,
                        const UBlockDefinitionStorage &definitions,
                        glm::ivec3 pos)
{
  const BlockId id = blockWorld.GetBlock(pos);
  if (IsLiquidId(definitions, id))
  {
    return true;
  }
  if (IsFluidPermeableId(definitions, id))
  {
    return FluidCellHasActiveFluid(
        PackFluidCellState(blockWorld.GetFluidState(pos)));
  }
  return false;
}

bool IsLiquidRenewable(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetById(id))
  {
    return def->Physics.LiquidRenewable;
  }
  return false;
}

int GetSpreadPeriod(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetById(id))
  {
    return std::max(1, def->Physics.FluidSpreadPeriodTicks);
  }
  return 5;
}

int GetFluidMaxLevel(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetById(id))
  {
    return std::max(1, def->Physics.FluidMaxLevel);
  }
  return static_cast<int>(FLUID_LEVEL_MAX);
}

int GetLiquidViscosity(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetById(id))
  {
    return std::max(1, static_cast<int>(def->Physics.LiquidViscosity));
  }
  return 1;
}

int GetLiquidRange(const UBlockDefinitionStorage &definitions, BlockId id)
{
  return std::min(static_cast<int>(FLUID_LEVEL_MAX) + 1,
                  GetFluidMaxLevel(definitions, id) + 1);
}

int MinSurviveLevel(const UBlockDefinitionStorage &definitions, BlockId id)
{
  const int max_level = GetFluidMaxLevel(definitions, id);
  const int min_level = static_cast<int>(FLUID_LEVEL_MAX) + 1 -
                        GetLiquidRange(definitions, id);
  if (min_level > max_level)
  {
    return 1;
  }
  return std::max(0, min_level);
}

/// W6.5 (water audit E-1): flag-gated flowing-water decay. With
/// `physics.fluid_tuning.water_flowing_dries`, non-source water needs at
/// least one incoming neighbor level to survive — an isolated flowing cell
/// dries (transform_dry) instead of persisting forever. Default off keeps
/// the historical stable-puddle behavior; worldgen water is all sources and
/// is unaffected either way.
int EffectiveMinSurviveLevel(const UBlockDefinitionStorage &definitions,
                             BlockId id)
{
  const int min_survive = MinSurviveLevel(definitions, id);
  if (URuntimeTuning::Get().WaterFlowingDries &&
      IsWaterFluidDefinition(definitions.GetById(id)))
  {
    return std::max(1, min_survive);
  }
  return min_survive;
}

FluidCellState EffectiveFluidState(const UBlockWorld &blockWorld,
                                   const UBlockDefinitionStorage &definitions,
                                   glm::ivec3 block_pos)
{
  FluidCellState state = blockWorld.GetFluidState(block_pos);
  const BlockId block_id = blockWorld.GetBlock(block_pos);
  if (IsLiquidId(definitions, block_id) && state.Level == 0 &&
      state.Falling == 0)
  {
    const uint8_t packed = PackFluidCellState(state);
    if (packed == 0)
    {
      return FluidCellState::Source();
    }
  }
  return state;
}

int LevelFromState(const FluidCellState &state)
{
  if (state.IsSource())
  {
    return 0;
  }
  return static_cast<int>(state.Level);
}

void RecordChange(FluidSpreadStats &stats, glm::ivec3 block_pos,
                  glm::ivec3 neighbor_pos, BlockId fluid_id,
                  FluidCellState new_state, bool removed_fluid,
                  const char *reason)
{
  ++stats.Applied;
  stats.Changes.push_back(
      {block_pos, neighbor_pos, fluid_id, new_state, removed_fluid});
  ULiquidDebugTrace::Instance().Record(block_pos, neighbor_pos, reason);
}

int LevelFromNeighbor(const FluidCellState &neighbor_state,
                         NeighborAxis axis)
{
  const int nb_level = LevelFromState(neighbor_state);
  switch (axis)
  {
  case NeighborAxis::Upper:
    if (neighbor_state.IsSource())
    {
      return 1;
    }
    if (nb_level > 0)
    {
      const int boosted = std::min(static_cast<int>(FLUID_LEVEL_MAX),
                                   nb_level + URuntimeTuning::Get().WaterDropBoost);
      return boosted;
    }
    break;
  case NeighborAxis::Lower:
    break;
  case NeighborAxis::Horizontal:
    if (neighbor_state.Falling != 0)
    {
      break;
    }
    if (neighbor_state.IsSource())
    {
      return 1;
    }
    if (nb_level > 0)
    {
      return nb_level + 1;
    }
    break;
  }
  return 0;
}

// A continuous drop sets the level inside a wet permeable block. Taking
// the maximum with lateral flow lets two adjacent hosts increment each
// other's level until exhaustion, reset to the drop and repeat forever.
// Source rules still take precedence. Without a drop, drain as usual.
int ResolveIncomingLevel(int incoming, int upper, int limit, bool waterlogged)
{
  return waterlogged && upper > 0 && upper <= limit ? upper : incoming;
}

bool HorizontalSpreadAllowed(const UBlockWorld &blockWorld,
                             const UBlockDefinitionStorage &definitions,
                             glm::ivec3 block_pos, int min_world_y)
{
  const glm::ivec3 below(block_pos.x, block_pos.y - 1, block_pos.z);
  return below.y < min_world_y ||
         !UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, below);
}

bool SpreadDownWouldChange(const UBlockWorld &blockWorld,
                           const UBlockDefinitionStorage &definitions,
                           glm::ivec3 block_pos, BlockId fluid_id,
                           int min_world_y)
{
  const glm::ivec3 below(block_pos.x, block_pos.y - 1, block_pos.z);
  if (below.y < min_world_y ||
      !UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, below))
  {
    return false;
  }
  const FluidCellState below_state = FluidCellState::Flowing(1, true);
  const FluidCellState stored_below =
      UFluidFillPolicy::StoredFluidStateForCell(blockWorld, definitions, below,
                                                below_state);
  const bool replace_below =
      UFluidFillPolicy::ShouldReplaceBlockWithFluid(blockWorld, definitions,
                                                    below);
  const BlockId below_id = blockWorld.GetBlock(below);
  const FluidCellState current_below =
      replace_below ? FluidCellState{} : blockWorld.GetFluidState(below);
  if (!replace_below && IsFluidPermeableId(definitions, below_id))
  {
    return LevelFromState(current_below) <
           LevelFromState(stored_below);
  }
  if (replace_below)
  {
    return true;
  }
  return below_id == fluid_id &&
         (current_below.Level != stored_below.Level ||
          current_below.Falling != stored_below.Falling ||
          current_below.IsSource() != stored_below.IsSource() ||
          current_below.GetKind() != stored_below.GetKind());
}

bool HasOutboundSpreadTarget(const UBlockWorld &blockWorld,
                             const UBlockDefinitionStorage &definitions,
                             glm::ivec3 block_pos, BlockId fluid_id,
                             int min_world_y)
{
  static constexpr std::array<glm::ivec3, 6> kDirs = {
      glm::ivec3(0, 1, 0),  glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
      glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0)};
  for (const glm::ivec3 &offset : kDirs)
  {
    const glm::ivec3 neighbor_pos = block_pos + offset;
    if (neighbor_pos.y < min_world_y)
    {
      continue;
    }
    if (!UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions,
                                             neighbor_pos))
    {
      continue;
    }
    const BlockId neighbor_id = blockWorld.GetBlock(neighbor_pos);
    if (IsLiquidId(definitions, neighbor_id))
    {
      if (UFluidBlockResolver::ResolveFluidKind(blockWorld, definitions,
                                                neighbor_pos,
                                                neighbor_id) == fluid_id)
      {
        return true;
      }
      continue;
    }
    if (IsFluidPermeableId(definitions, neighbor_id) &&
        CellHasActiveFluid(blockWorld, definitions, neighbor_pos) &&
        UFluidBlockResolver::ResolveFluidBlockId(blockWorld, definitions,
                                                 neighbor_pos) == fluid_id)
    {
      continue;
    }
    return true;
  }
  return false;
}

bool NeighborProvidesFluid(const UBlockWorld &blockWorld,
                           const UBlockDefinitionStorage &definitions,
                           glm::ivec3 neighbor_pos, BlockId fluid_id)
{
  const BlockId neighbor_id = blockWorld.GetBlock(neighbor_pos);
  if (neighbor_id == fluid_id)
  {
    return true;
  }
  if (IsFluidPermeableId(definitions, neighbor_id) &&
      CellHasActiveFluid(blockWorld, definitions, neighbor_pos))
  {
    return UFluidBlockResolver::ResolveFluidKind(blockWorld, definitions,
                                                   neighbor_pos,
                                                   neighbor_id) == fluid_id;
  }
  return false;
}

bool FluidStatesPackedEqual(const FluidCellState &a, const FluidCellState &b)
{
  return PackFluidCellState(a) == PackFluidCellState(b);
}

bool StoredFluidWouldMatchCurrent(
    const UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    glm::ivec3 block_pos, BlockId fluid_id, FluidCellState proposed_state)
{
  const FluidCellState normalized =
      UFluidFillPolicy::NormalizeFluidKind(definitions, fluid_id, proposed_state);
  const FluidCellState stored =
      UFluidFillPolicy::StoredFluidStateForCell(blockWorld, definitions,
                                                 block_pos, normalized);
  return FluidStatesPackedEqual(blockWorld.GetFluidState(block_pos), stored);
}

// A permeable host keeps its block and stores a renewable source as
// flowing water. Compare the normalized packed state before publishing an
// edit, otherwise each wake creates another identical wake indefinitely.
bool SourceWouldChange(const UBlockWorld &world,
                       const UBlockDefinitionStorage &definitions,
                       glm::ivec3 pos, BlockId fluid_id, bool is_liquid,
                       bool waterlogged, FluidCellState current)
{
  if (is_liquid)
    return !current.IsSource();
  return !waterlogged || !StoredFluidWouldMatchCurrent(
      world, definitions, pos, fluid_id, FluidCellState::Source());
}

bool TransformWouldChange(const UBlockWorld &blockWorld,
                            const UBlockDefinitionStorage &definitions,
                            glm::ivec3 block_pos, int sea_level,
                            int min_world_y)
{
  const BlockId block_id = blockWorld.GetBlock(block_pos);
  const bool is_liquid = IsLiquidId(definitions, block_id);
  const bool is_waterlogged_permeable =
      !is_liquid && IsFluidPermeableId(definitions, block_id) &&
      CellHasActiveFluid(blockWorld, definitions, block_pos);
  const bool is_floodable =
      UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, block_pos);
  if (!is_liquid && !is_floodable)
  {
    return false;
  }

  BlockId fluid_id = UFluidBlockResolver::ResolveFluidKind(
      blockWorld, definitions, block_pos, block_id);
  const FluidCellState cell_fluid = blockWorld.GetFluidState(block_pos);
  if (fluid_id == BLOCK_AIR && is_waterlogged_permeable && sea_level >= 0 &&
      block_pos.y <= sea_level + URuntimeTuning::Get().CoastalBandAboveSea &&
      !cell_fluid.HasExplicitKind())
  {
    fluid_id = UFluidBlockResolver::ResolveWaterBlockId(definitions);
  }
  if (sea_level >= 0 && block_pos.y <= sea_level && is_liquid &&
      !IsWaterKind(definitions, fluid_id))
  {
    return false;
  }
  if (sea_level >= 0 && is_waterlogged_permeable &&
      block_pos.y <= sea_level + URuntimeTuning::Get().CoastalBandAboveSea &&
      !cell_fluid.HasExplicitKind())
  {
    const BlockId water_id = UFluidBlockResolver::ResolveWaterBlockId(definitions);
    if (water_id != BLOCK_AIR)
    {
      fluid_id = water_id;
    }
  }
  if (fluid_id == BLOCK_AIR)
  {
    return false;
  }

  const int max_level = GetFluidMaxLevel(definitions, fluid_id);
  const int min_survive = EffectiveMinSurviveLevel(definitions, fluid_id);
  const int viscosity = GetLiquidViscosity(definitions, fluid_id);
  const bool renewable = IsLiquidRenewable(definitions, fluid_id);

  FluidCellState current_state =
      (is_liquid || is_waterlogged_permeable)
          ? EffectiveFluidState(blockWorld, definitions, block_pos)
          : FluidCellState::Flowing(
                static_cast<uint8_t>(std::min(max_level,
                                              static_cast<int>(FLUID_LEVEL_MAX))));
  const int current_level =
      (is_liquid || is_waterlogged_permeable)
          ? LevelFromState(current_state)
          : max_level + 1;

  const glm::ivec3 below(block_pos.x, block_pos.y - 1, block_pos.z);
  const bool below_floodable =
      below.y >= min_world_y &&
      UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, below);
  const bool flowing_down = below_floodable;

  if (is_liquid && below_floodable &&
      SpreadDownWouldChange(blockWorld, definitions, block_pos, fluid_id,
                            min_world_y))
  {
    return true;
  }

  static constexpr std::array<glm::ivec3, 6> kDirs = {
      glm::ivec3(0, 1, 0),  glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
      glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0)};
  static constexpr std::array<NeighborAxis, 6> kAxes = {
      NeighborAxis::Upper,      NeighborAxis::Horizontal,
      NeighborAxis::Horizontal, NeighborAxis::Horizontal,
      NeighborAxis::Horizontal, NeighborAxis::Lower};

  int source_count = 0;
  bool source_not_below = false;
  int max_incoming_level = 0;
  int upper_level = 0;

  for (size_t i = 0; i < kDirs.size(); ++i)
  {
    const glm::ivec3 neighbor_pos = block_pos + kDirs[i];
    if (!NeighborProvidesFluid(blockWorld, definitions, neighbor_pos, fluid_id))
    {
      continue;
    }
    const FluidCellState neighbor_state =
        EffectiveFluidState(blockWorld, definitions, neighbor_pos);
    if (neighbor_state.IsSource())
    {
      if (kAxes[i] != NeighborAxis::Lower)
      {
        ++source_count;
        source_not_below = true;
      }
      continue;
    }
    if (is_liquid && kAxes[i] == NeighborAxis::Horizontal &&
        !HorizontalSpreadAllowed(blockWorld, definitions, block_pos,
                                 min_world_y))
    {
      continue;
    }
    const glm::ivec3 side_below(neighbor_pos.x, neighbor_pos.y - 1,
                                neighbor_pos.z);
    if (is_liquid && kAxes[i] == NeighborAxis::Horizontal &&
        side_below.y >= min_world_y &&
        UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, side_below))
    {
      continue;
    }
    const int incoming = LevelFromNeighbor(neighbor_state, kAxes[i]);
    if (kAxes[i] == NeighborAxis::Upper)
      upper_level = incoming;
    max_incoming_level = std::max(max_incoming_level, incoming);
  }
  max_incoming_level = ResolveIncomingLevel(
      max_incoming_level, upper_level, max_level, is_waterlogged_permeable);

  bool new_is_source = false;
  int new_level = 0;

  if ((source_count >= 2 && renewable) ||
      (is_liquid && current_state.IsSource()))
  {
    new_is_source = true;
  }
  else if (source_count >= 1 && source_not_below)
  {
    new_level = 1;
  }
  else
  {
    new_level = max_incoming_level;
    if (is_liquid && viscosity > 1 && new_level != current_level &&
        new_level > 0)
    {
      const int level_inc = new_level - current_level;
      if (level_inc < -viscosity || level_inc > viscosity)
      {
        new_level = current_level + level_inc / viscosity;
      }
      else if (level_inc < 0)
      {
        new_level = current_level - 1;
      }
      else if (level_inc > 0)
      {
        new_level = current_level + 1;
      }
    }
  }

  if (new_is_source)
  {
    return SourceWouldChange(blockWorld, definitions, block_pos, fluid_id,
                             is_liquid, is_waterlogged_permeable, current_state);
  }

  if (new_level <= 0 || new_level < min_survive || new_level > max_level)
  {
    if (is_liquid)
    {
      if (max_incoming_level >= min_survive)
      {
        return false;
      }
      return true;
    }
    if (is_waterlogged_permeable)
    {
      const int current_wet = LevelFromState(current_state);
      if (current_state.HasExplicitKind() && current_wet > 0 &&
          HasOutboundSpreadTarget(blockWorld, definitions, block_pos, fluid_id,
                                  min_world_y))
      {
        return false;
      }
      return current_wet > 0;
    }
    return false;
  }

  const FluidCellState new_state = FluidCellState::Flowing(
      static_cast<uint8_t>(new_level), flowing_down);
  bool unchanged = false;
  if (is_liquid || is_waterlogged_permeable)
  {
    unchanged = !current_state.IsSource() &&
                StoredFluidWouldMatchCurrent(blockWorld, definitions, block_pos,
                                             fluid_id, new_state);
  }
  else
  {
    const FluidCellState stored_new =
        UFluidFillPolicy::StoredFluidStateForCell(blockWorld, definitions,
                                                  block_pos, new_state);
    const bool replace =
        UFluidFillPolicy::ShouldReplaceBlockWithFluid(blockWorld, definitions,
                                                      block_pos);
    if (replace)
    {
      unchanged = blockWorld.GetBlock(block_pos) == fluid_id &&
                  FluidStatesPackedEqual(blockWorld.GetFluidState(block_pos),
                                         stored_new);
    }
    else
    {
      unchanged = FluidStatesPackedEqual(blockWorld.GetFluidState(block_pos),
                                         stored_new);
    }
  }
  return !unchanged;
}

} // namespace

FluidSpreadStats UFluidTransformSim::TickBlock(
    UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    uint64_t physics_tick, glm::ivec3 block_pos, int sea_level,
    bool shadow_mode, int min_world_y)
{
  FluidSpreadStats stats;
  ++stats.Candidates;
  if (shadow_mode)
  {
    return stats;
  }

  const BlockId block_id = blockWorld.GetBlock(block_pos);
  const bool is_liquid = IsLiquidId(definitions, block_id);
  const bool is_waterlogged_permeable =
      !is_liquid && IsFluidPermeableId(definitions, block_id) &&
      CellHasActiveFluid(blockWorld, definitions, block_pos);
  const bool is_floodable =
      UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, block_pos);
  if (!is_liquid && !is_floodable)
  {
    return stats;
  }

  BlockId fluid_id = UFluidBlockResolver::ResolveFluidKind(
      blockWorld, definitions, block_pos, block_id);
  const FluidCellState cell_fluid = blockWorld.GetFluidState(block_pos);
  if (fluid_id == BLOCK_AIR && is_waterlogged_permeable && sea_level >= 0 &&
      block_pos.y <= sea_level + URuntimeTuning::Get().CoastalBandAboveSea &&
      !cell_fluid.HasExplicitKind())
  {
    fluid_id = UFluidBlockResolver::ResolveWaterBlockId(definitions);
  }
  if (sea_level >= 0 && block_pos.y <= sea_level && is_liquid &&
      !IsWaterKind(definitions, fluid_id))
  {
    return stats;
  }
  if (sea_level >= 0 && is_waterlogged_permeable &&
      block_pos.y <= sea_level + URuntimeTuning::Get().CoastalBandAboveSea &&
      !cell_fluid.HasExplicitKind())
  {
    const BlockId water_id = UFluidBlockResolver::ResolveWaterBlockId(definitions);
    if (water_id != BLOCK_AIR)
    {
      fluid_id = water_id;
    }
  }
  if (fluid_id == BLOCK_AIR)
  {
    return stats;
  }

  const int spread_period = GetSpreadPeriod(definitions, fluid_id);
  const int max_level = GetFluidMaxLevel(definitions, fluid_id);
  const int min_survive = EffectiveMinSurviveLevel(definitions, fluid_id);
  const int viscosity = GetLiquidViscosity(definitions, fluid_id);
  const bool renewable = IsLiquidRenewable(definitions, fluid_id);

  FluidCellState current_state =
      (is_liquid || is_waterlogged_permeable)
          ? EffectiveFluidState(blockWorld, definitions, block_pos)
          : FluidCellState::Flowing(
                static_cast<uint8_t>(std::min(max_level,
                                              static_cast<int>(FLUID_LEVEL_MAX))));
  const int current_level =
      (is_liquid || is_waterlogged_permeable)
          ? LevelFromState(current_state)
          : max_level + 1;

  const glm::ivec3 below(block_pos.x, block_pos.y - 1, block_pos.z);
  const bool below_floodable =
      below.y >= min_world_y &&
      UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, below);
  const bool flowing_down = below_floodable;

  if (is_liquid && below_floodable &&
      UFluidSpreadSystem::ShouldProcessFluidTick(physics_tick, block_pos,
                                                 spread_period))
  {
    const FluidCellState below_state = FluidCellState::Flowing(1, true);
    if (SpreadDownWouldChange(blockWorld, definitions, block_pos, fluid_id,
                              min_world_y))
    {
      UFluidFillPolicy::ApplyFluidFill(blockWorld, definitions, below, fluid_id,
                                       below_state);
      RecordChange(stats, block_pos, below, fluid_id, below_state, false,
                   "spread_down");
      return stats;
    }
  }

  if (is_liquid &&
      !UFluidSpreadSystem::ShouldProcessFluidTick(physics_tick, block_pos,
                                                 spread_period))
  {
    // Keep the cell alive until its viscosity phase; PopBudgeted already
    // removed it from the queue.
    stats.NeedsReschedule = true;
    return stats;
  }

  static constexpr std::array<glm::ivec3, 6> kDirs = {
      glm::ivec3(0, 1, 0),  glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
      glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0)};
  static constexpr std::array<NeighborAxis, 6> kAxes = {
      NeighborAxis::Upper,      NeighborAxis::Horizontal,
      NeighborAxis::Horizontal, NeighborAxis::Horizontal,
      NeighborAxis::Horizontal, NeighborAxis::Lower};

  int source_count = 0;
  bool source_not_below = false;
  int max_incoming_level = 0;
  int upper_level = 0;

  for (size_t i = 0; i < kDirs.size(); ++i)
  {
    const glm::ivec3 neighbor_pos = block_pos + kDirs[i];
    if (!NeighborProvidesFluid(blockWorld, definitions, neighbor_pos, fluid_id))
    {
      continue;
    }
    const FluidCellState neighbor_state =
        EffectiveFluidState(blockWorld, definitions, neighbor_pos);
    if (neighbor_state.IsSource())
    {
      if (kAxes[i] != NeighborAxis::Lower)
      {
        ++source_count;
        source_not_below = true;
      }
      continue;
    }
    if (is_liquid && kAxes[i] == NeighborAxis::Horizontal &&
        !HorizontalSpreadAllowed(blockWorld, definitions, block_pos,
                                 min_world_y))
    {
      continue;
    }
    const glm::ivec3 side_below(neighbor_pos.x, neighbor_pos.y - 1,
                                neighbor_pos.z);
    if (is_liquid && kAxes[i] == NeighborAxis::Horizontal &&
        side_below.y >= min_world_y &&
        UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, side_below))
    {
      continue;
    }
    const int incoming = LevelFromNeighbor(neighbor_state, kAxes[i]);
    if (kAxes[i] == NeighborAxis::Upper)
      upper_level = incoming;
    max_incoming_level = std::max(max_incoming_level, incoming);
  }
  max_incoming_level = ResolveIncomingLevel(
      max_incoming_level, upper_level, max_level, is_waterlogged_permeable);

  bool new_is_source = false;
  int new_level = 0;

  if ((source_count >= 2 && renewable) ||
      (is_liquid && current_state.IsSource()))
  {
    new_is_source = true;
  }
  else if (source_count >= 1 && source_not_below)
  {
    new_level = 1;
  }
  else
  {
    new_level = max_incoming_level;
    if (is_liquid && viscosity > 1 && new_level != current_level &&
        new_level > 0)
    {
      const int level_inc = new_level - current_level;
      if (level_inc < -viscosity || level_inc > viscosity)
      {
        new_level = current_level + level_inc / viscosity;
      }
      else if (level_inc < 0)
      {
        new_level = current_level - 1;
      }
      else if (level_inc > 0)
      {
        new_level = current_level + 1;
      }
    }
  }

  if (new_is_source)
  {
    if (SourceWouldChange(blockWorld, definitions, block_pos, fluid_id,
                          is_liquid, is_waterlogged_permeable, current_state))
    {
      UFluidFillPolicy::ApplyFluidFill(blockWorld, definitions, block_pos,
                                       fluid_id, FluidCellState::Source());
      RecordChange(stats, block_pos, block_pos, fluid_id,
                   FluidCellState::Source(), false, "transform_source");
    }
    return stats;
  }

  if (new_level <= 0 || new_level < min_survive || new_level > max_level)
  {
    if (is_liquid)
    {
      if (max_incoming_level >= min_survive)
      {
        return stats;
      }
      blockWorld.SetBlock(block_pos, BLOCK_AIR);
      blockWorld.ClearFluidState(block_pos);
      RecordChange(stats, block_pos, block_pos, fluid_id, FluidCellState{},
                   true, "transform_dry");
    }
    else if (is_waterlogged_permeable)
    {
      const int current_wet = LevelFromState(current_state);
      if (current_state.HasExplicitKind() && current_wet > 0 &&
          HasOutboundSpreadTarget(blockWorld, definitions, block_pos, fluid_id,
                                  min_world_y))
      {
        return stats;
      }
      blockWorld.ClearFluidState(block_pos);
      RecordChange(stats, block_pos, block_pos, fluid_id, FluidCellState{},
                   true, "transform_dry");
    }
    return stats;
  }

  const FluidCellState new_state = FluidCellState::Flowing(
      static_cast<uint8_t>(new_level), flowing_down);
  bool unchanged = false;
  if (is_liquid || is_waterlogged_permeable)
  {
    unchanged = !current_state.IsSource() &&
                StoredFluidWouldMatchCurrent(blockWorld, definitions, block_pos,
                                             fluid_id, new_state);
  }
  else
  {
    const FluidCellState stored_new =
        UFluidFillPolicy::StoredFluidStateForCell(blockWorld, definitions,
                                                  block_pos, new_state);
    const bool replace =
        UFluidFillPolicy::ShouldReplaceBlockWithFluid(blockWorld, definitions,
                                                      block_pos);
    if (replace)
    {
      unchanged = blockWorld.GetBlock(block_pos) == fluid_id &&
                  FluidStatesPackedEqual(blockWorld.GetFluidState(block_pos),
                                         stored_new);
    }
    else
    {
      unchanged = FluidStatesPackedEqual(blockWorld.GetFluidState(block_pos),
                                         stored_new);
    }
  }
  if (unchanged)
  {
    return stats;
  }

  UFluidFillPolicy::ApplyFluidFill(blockWorld, definitions, block_pos, fluid_id,
                                   new_state);
  RecordChange(stats, block_pos, block_pos, fluid_id, new_state, false,
               is_liquid ? "transform_flow" : "transform_flood");
  return stats;
}

bool UFluidTransformSim::HasSpreadTarget(
    const UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    glm::ivec3 block_pos, int min_world_y)
{
  return TransformWouldChange(blockWorld, definitions, block_pos, -1,
                               min_world_y);
}

} // namespace cutum
