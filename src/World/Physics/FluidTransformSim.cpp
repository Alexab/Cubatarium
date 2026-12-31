#include "World/Physics/FluidTransformSim.h"

#include "Blocks/BlockDefinitionStorage.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Math/FluidCellState.h"
#include "World/Physics/FluidBlockResolver.h"
#include "World/Physics/FluidClassification.h"
#include "World/Physics/FluidFillPolicy.h"
#include "World/Physics/FluidSpreadSystem.h"
#include "World/Physics/FluidTuning.h"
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

bool CellHasActiveFluid(const UBlockWorld &blockWorld,
                        const UBlockDefinitionStorage &definitions,
                        glm::ivec3 pos)
{
  const BlockId id = blockWorld.GetBlock(pos);
  if (IsLiquidBlockId(definitions, id))
  {
    return true;
  }
  if (IsFluidPermeableBlockId(definitions, id))
  {
    return FluidCellHasActiveFluid(
        PackFluidCellState(blockWorld.GetFluidState(pos)));
  }
  return false;
}

bool IsLiquidRenewable(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetByIdFast(id))
  {
    return def->Physics.LiquidRenewable;
  }
  return false;
}

int GetSpreadPeriod(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetByIdFast(id))
  {
    return std::max(1, def->Physics.FluidSpreadPeriodTicks);
  }
  return 5;
}

int GetFluidMaxLevel(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetByIdFast(id))
  {
    return std::max(1, def->Physics.FluidMaxLevel);
  }
  return static_cast<int>(FLUID_LEVEL_MAX);
}

int GetLiquidViscosity(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetByIdFast(id))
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
  const int maxLevel = GetFluidMaxLevel(definitions, id);
  const int minLevel =
      static_cast<int>(FLUID_LEVEL_MAX) + 1 - GetLiquidRange(definitions, id);
  if (minLevel > maxLevel)
  {
    return 1;
  }
  return std::max(0, minLevel);
}

/// W6.5 (water audit E-1): flag-gated flowing-water decay.
int EffectiveMinSurviveLevel(const UBlockDefinitionStorage &definitions,
                             BlockId id)
{
  const int minSurvive = MinSurviveLevel(definitions, id);
  if (URuntimeTuning::Get().WaterFlowingDries &&
      IsWaterKindBlockId(definitions, id))
  {
    return std::max(1, minSurvive);
  }
  return minSurvive;
}

FluidCellState EffectiveFluidState(const UBlockWorld &blockWorld,
                                   const UBlockDefinitionStorage &definitions,
                                   glm::ivec3 blockPos)
{
  FluidCellState state = blockWorld.GetFluidState(blockPos);
  const BlockId blockId = blockWorld.GetBlock(blockPos);
  if (IsLiquidBlockId(definitions, blockId) && state.Level == 0 &&
      state.Falling == 0)
  {
    if (PackFluidCellState(state) == 0)
    {
      return FluidCellState::Source();
    }
  }
  return state;
}

int LevelFromState(const FluidCellState &state)
{
  return state.IsSource() ? 0 : static_cast<int>(state.Level);
}

void RecordChange(FluidSpreadStats &stats, glm::ivec3 blockPos,
                  glm::ivec3 neighborPos, BlockId fluidId,
                  FluidCellState newState, bool removedFluid,
                  const char *reason)
{
  ++stats.Applied;
  stats.Changes.push_back(
      {blockPos, neighborPos, fluidId, newState, removedFluid});
  ULiquidDebugTrace::Instance().Record(blockPos, neighborPos, reason);
}

int LevelFromNeighbor(const FluidCellState &neighborState, NeighborAxis axis)
{
  const int nbLevel = LevelFromState(neighborState);
  switch (axis)
  {
  case NeighborAxis::Upper:
    if (neighborState.IsSource())
    {
      return 1;
    }
    if (nbLevel > 0)
    {
      return std::min(static_cast<int>(FLUID_LEVEL_MAX),
                      nbLevel + URuntimeTuning::Get().WaterDropBoost);
    }
    break;
  case NeighborAxis::Lower:
    break;
  case NeighborAxis::Horizontal:
    if (neighborState.Falling != 0)
    {
      break;
    }
    if (neighborState.IsSource())
    {
      return 1;
    }
    if (nbLevel > 0)
    {
      return nbLevel + 1;
    }
    break;
  }
  return 0;
}

// A continuous drop sets the level inside a wet permeable block without
// letting adjacent hosts increment each other forever.
int ResolveIncomingLevel(int incoming, int upper, int limit, bool waterlogged)
{
  return waterlogged && upper > 0 && upper <= limit ? upper : incoming;
}

bool HorizontalSpreadAllowed(const UBlockWorld &blockWorld,
                             const UBlockDefinitionStorage &definitions,
                             glm::ivec3 blockPos, int minWorldY)
{
  const glm::ivec3 below(blockPos.x, blockPos.y - 1, blockPos.z);
  return below.y < minWorldY ||
         !UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, below);
}

bool SpreadDownWouldChange(const UBlockWorld &blockWorld,
                           const UBlockDefinitionStorage &definitions,
                           glm::ivec3 blockPos, BlockId fluidId, int minWorldY)
{
  const glm::ivec3 below(blockPos.x, blockPos.y - 1, blockPos.z);
  if (below.y < minWorldY ||
      !UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, below))
  {
    return false;
  }
  const FluidCellState belowState = FluidCellState::Flowing(1, true);
  const FluidCellState storedBelow = UFluidFillPolicy::StoredFluidStateForCell(
      blockWorld, definitions, below, belowState);
  const bool replaceBelow = UFluidFillPolicy::ShouldReplaceBlockWithFluid(
      blockWorld, definitions, below);
  const BlockId belowId = blockWorld.GetBlock(below);
  const FluidCellState currentBelow =
      replaceBelow ? FluidCellState{} : blockWorld.GetFluidState(below);
  if (!replaceBelow && IsFluidPermeableBlockId(definitions, belowId))
  {
    return LevelFromState(currentBelow) < LevelFromState(storedBelow);
  }
  if (replaceBelow)
  {
    return true;
  }
  return belowId == fluidId &&
         (currentBelow.Level != storedBelow.Level ||
          currentBelow.Falling != storedBelow.Falling ||
          currentBelow.IsSource() != storedBelow.IsSource() ||
          currentBelow.GetKind() != storedBelow.GetKind());
}

bool HasOutboundSpreadTarget(const UBlockWorld &blockWorld,
                             const UBlockDefinitionStorage &definitions,
                             glm::ivec3 blockPos, BlockId fluidId,
                             int minWorldY)
{
  static constexpr std::array<glm::ivec3, 6> kDirs = {
      glm::ivec3(0, 1, 0),  glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
      glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0)};
  for (const glm::ivec3 &offset : kDirs)
  {
    const glm::ivec3 neighborPos = blockPos + offset;
    if (neighborPos.y < minWorldY ||
        !UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions,
                                           neighborPos))
    {
      continue;
    }
    const BlockId neighborId = blockWorld.GetBlock(neighborPos);
    if (IsLiquidBlockId(definitions, neighborId))
    {
      if (UFluidBlockResolver::ResolveFluidKind(blockWorld, definitions,
                                                neighborPos,
                                                neighborId) == fluidId)
      {
        return true;
      }
      continue;
    }
    if (IsFluidPermeableBlockId(definitions, neighborId) &&
        CellHasActiveFluid(blockWorld, definitions, neighborPos) &&
        UFluidBlockResolver::ResolveFluidBlockId(blockWorld, definitions,
                                                 neighborPos) == fluidId)
    {
      continue;
    }
    return true;
  }
  return false;
}

bool NeighborProvidesFluid(const UBlockWorld &blockWorld,
                           const UBlockDefinitionStorage &definitions,
                           glm::ivec3 neighborPos, BlockId fluidId)
{
  const BlockId neighborId = blockWorld.GetBlock(neighborPos);
  if (neighborId == fluidId)
  {
    return true;
  }
  if (IsFluidPermeableBlockId(definitions, neighborId) &&
      CellHasActiveFluid(blockWorld, definitions, neighborPos))
  {
    return UFluidBlockResolver::ResolveFluidKind(blockWorld, definitions,
                                                 neighborPos,
                                                 neighborId) == fluidId;
  }
  return false;
}

bool FluidStatesPackedEqual(const FluidCellState &a, const FluidCellState &b)
{
  return PackFluidCellState(a) == PackFluidCellState(b);
}

bool StoredFluidWouldMatchCurrent(const UBlockWorld &blockWorld,
                                  const UBlockDefinitionStorage &definitions,
                                  glm::ivec3 blockPos, BlockId fluidId,
                                  FluidCellState proposedState)
{
  const FluidCellState normalized = UFluidFillPolicy::NormalizeFluidKind(
      definitions, fluidId, proposedState);
  const FluidCellState stored = UFluidFillPolicy::StoredFluidStateForCell(
      blockWorld, definitions, blockPos, normalized);
  return FluidStatesPackedEqual(blockWorld.GetFluidState(blockPos), stored);
}

bool SourceWouldChange(const UBlockWorld &world,
                       const UBlockDefinitionStorage &definitions,
                       glm::ivec3 pos, BlockId fluidId, bool isLiquid,
                       bool waterlogged, FluidCellState current)
{
  if (isLiquid)
  {
    return !current.IsSource();
  }
  return !waterlogged || !StoredFluidWouldMatchCurrent(
                             world, definitions, pos, fluidId,
                             FluidCellState::Source());
}

enum class FluidTransformAction
{
  None,
  Reschedule,
  SpreadDown,
  BecomeSource,
  DryLiquid,
  DryPermeable,
  SetFlowing,
};

struct FluidTransformDecision
{
  FluidTransformAction Action{FluidTransformAction::None};
  BlockId FluidId{BLOCK_AIR};
  FluidCellState NewState{};
  bool IsLiquid{false};
};

struct FluidCellContext
{
  bool Valid{false};
  bool IsLiquid{false};
  bool IsWaterloggedPermeable{false};
  BlockId FluidId{BLOCK_AIR};
};

FluidCellContext ResolveFluidCellContext(
    const UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    glm::ivec3 blockPos, int seaLevel)
{
  FluidCellContext ctx;
  const BlockId blockId = blockWorld.GetBlock(blockPos);
  ctx.IsLiquid = IsLiquidBlockId(definitions, blockId);
  ctx.IsWaterloggedPermeable =
      !ctx.IsLiquid && IsFluidPermeableBlockId(definitions, blockId) &&
      CellHasActiveFluid(blockWorld, definitions, blockPos);
  const bool isFloodable =
      UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, blockPos);
  if (!ctx.IsLiquid && !isFloodable)
  {
    return ctx;
  }

  BlockId fluidId = UFluidBlockResolver::ResolveFluidKind(
      blockWorld, definitions, blockPos, blockId);
  const FluidCellState cellFluid = blockWorld.GetFluidState(blockPos);
  const bool coastalBand =
      seaLevel >= 0 && ctx.IsWaterloggedPermeable &&
      blockPos.y <= seaLevel + URuntimeTuning::Get().CoastalBandAboveSea &&
      !cellFluid.HasExplicitKind();
  if (fluidId == BLOCK_AIR && coastalBand)
  {
    fluidId = UFluidBlockResolver::ResolveWaterBlockId(definitions);
  }
  if (seaLevel >= 0 && blockPos.y <= seaLevel && ctx.IsLiquid &&
      !IsWaterKindBlockId(definitions, fluidId))
  {
    return ctx;
  }
  if (coastalBand)
  {
    const BlockId waterId =
        UFluidBlockResolver::ResolveWaterBlockId(definitions);
    if (waterId != BLOCK_AIR)
    {
      fluidId = waterId;
    }
  }
  if (fluidId == BLOCK_AIR)
  {
    return ctx;
  }
  ctx.FluidId = fluidId;
  ctx.Valid = true;
  return ctx;
}

/// Shared evaluation for both UFluidTransformSim::TickBlock and
/// UFluidTransformSim::HasSpreadTarget so dry-run checks and live ticks never
/// drift.
FluidTransformDecision EvaluateFluidTransform(
    const UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    glm::ivec3 blockPos, int seaLevel, int minWorldY, bool enforceSchedule,
    uint64_t physicsTick, FluidSpreadPhase phase)
{
  FluidTransformDecision out;
  const FluidCellContext cell =
      ResolveFluidCellContext(blockWorld, definitions, blockPos, seaLevel);
  if (!cell.Valid)
  {
    return out;
  }
  out.FluidId = cell.FluidId;
  out.IsLiquid = cell.IsLiquid;

  const int maxLevel = GetFluidMaxLevel(definitions, cell.FluidId);
  const int minSurvive = EffectiveMinSurviveLevel(definitions, cell.FluidId);
  const int viscosity = GetLiquidViscosity(definitions, cell.FluidId);
  const bool renewable = IsLiquidRenewable(definitions, cell.FluidId);

  const FluidCellState currentState =
      (cell.IsLiquid || cell.IsWaterloggedPermeable)
          ? EffectiveFluidState(blockWorld, definitions, blockPos)
          : FluidCellState::Flowing(static_cast<uint8_t>(
                std::min(maxLevel, static_cast<int>(FLUID_LEVEL_MAX))));
  const int currentLevel = (cell.IsLiquid || cell.IsWaterloggedPermeable)
                               ? LevelFromState(currentState)
                               : maxLevel + 1;

  const glm::ivec3 below(blockPos.x, blockPos.y - 1, blockPos.z);
  const bool belowFloodable =
      below.y >= minWorldY &&
      UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, below);

  const bool due =
      !enforceSchedule ||
      (cell.IsLiquid && UFluidSpreadSystem::ShouldProcessFluidTick(
                            physicsTick, blockPos,
                            GetSpreadPeriod(definitions, cell.FluidId), phase));
  if (cell.IsLiquid && due && belowFloodable &&
      SpreadDownWouldChange(blockWorld, definitions, blockPos, cell.FluidId,
                            minWorldY))
  {
    out.Action = FluidTransformAction::SpreadDown;
    out.NewState = FluidCellState::Flowing(1, true);
    return out;
  }
  if (enforceSchedule && cell.IsLiquid && !due)
  {
    out.Action = FluidTransformAction::Reschedule;
    return out;
  }

  static constexpr std::array<glm::ivec3, 6> kDirs = {
      glm::ivec3(0, 1, 0),  glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
      glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0)};
  static constexpr std::array<NeighborAxis, 6> kAxes = {
      NeighborAxis::Upper,      NeighborAxis::Horizontal,
      NeighborAxis::Horizontal, NeighborAxis::Horizontal,
      NeighborAxis::Horizontal, NeighborAxis::Lower};

  int sourceCount = 0;
  bool sourceNotBelow = false;
  int maxIncomingLevel = 0;
  int upperLevel = 0;

  for (size_t i = 0; i < kDirs.size(); ++i)
  {
    const glm::ivec3 neighborPos = blockPos + kDirs[i];
    if (!NeighborProvidesFluid(blockWorld, definitions, neighborPos,
                               cell.FluidId))
    {
      continue;
    }
    const FluidCellState neighborState =
        EffectiveFluidState(blockWorld, definitions, neighborPos);
    if (neighborState.IsSource())
    {
      if (kAxes[i] != NeighborAxis::Lower)
      {
        ++sourceCount;
        sourceNotBelow = true;
      }
      continue;
    }
    if (cell.IsLiquid && kAxes[i] == NeighborAxis::Horizontal &&
        !HorizontalSpreadAllowed(blockWorld, definitions, blockPos, minWorldY))
    {
      continue;
    }
    const glm::ivec3 sideBelow(neighborPos.x, neighborPos.y - 1, neighborPos.z);
    if (cell.IsLiquid && kAxes[i] == NeighborAxis::Horizontal &&
        sideBelow.y >= minWorldY &&
        UFluidFillPolicy::CanReceiveFluid(blockWorld, definitions, sideBelow))
    {
      continue;
    }
    const int incoming = LevelFromNeighbor(neighborState, kAxes[i]);
    if (kAxes[i] == NeighborAxis::Upper)
    {
      upperLevel = incoming;
    }
    maxIncomingLevel = std::max(maxIncomingLevel, incoming);
  }
  maxIncomingLevel = ResolveIncomingLevel(maxIncomingLevel, upperLevel,
                                          maxLevel, cell.IsWaterloggedPermeable);

  bool newIsSource = false;
  int newLevel = 0;
  if ((sourceCount >= 2 && renewable) ||
      (cell.IsLiquid && currentState.IsSource()))
  {
    newIsSource = true;
  }
  else if (sourceCount >= 1 && sourceNotBelow)
  {
    newLevel = 1;
  }
  else
  {
    newLevel = maxIncomingLevel;
    if (cell.IsLiquid && viscosity > 1 && newLevel != currentLevel &&
        newLevel > 0)
    {
      const int levelInc = newLevel - currentLevel;
      if (levelInc < -viscosity || levelInc > viscosity)
      {
        newLevel = currentLevel + levelInc / viscosity;
      }
      else if (levelInc < 0)
      {
        newLevel = currentLevel - 1;
      }
      else if (levelInc > 0)
      {
        newLevel = currentLevel + 1;
      }
    }
  }

  if (newIsSource)
  {
    if (SourceWouldChange(blockWorld, definitions, blockPos, cell.FluidId,
                          cell.IsLiquid, cell.IsWaterloggedPermeable,
                          currentState))
    {
      out.Action = FluidTransformAction::BecomeSource;
      out.NewState = FluidCellState::Source();
    }
    return out;
  }

  if (newLevel <= 0 || newLevel < minSurvive || newLevel > maxLevel)
  {
    if (cell.IsLiquid)
    {
      if (maxIncomingLevel < minSurvive)
      {
        out.Action = FluidTransformAction::DryLiquid;
      }
    }
    else if (cell.IsWaterloggedPermeable)
    {
      const int currentWet = LevelFromState(currentState);
      if (currentWet > 0 &&
          !(currentState.HasExplicitKind() &&
            HasOutboundSpreadTarget(blockWorld, definitions, blockPos,
                                    cell.FluidId, minWorldY)))
      {
        out.Action = FluidTransformAction::DryPermeable;
      }
    }
    return out;
  }

  const FluidCellState newState =
      FluidCellState::Flowing(static_cast<uint8_t>(newLevel), belowFloodable);
  bool unchanged = false;
  if (cell.IsLiquid || cell.IsWaterloggedPermeable)
  {
    unchanged = !currentState.IsSource() &&
                StoredFluidWouldMatchCurrent(blockWorld, definitions, blockPos,
                                             cell.FluidId, newState);
  }
  else
  {
    const FluidCellState storedNew = UFluidFillPolicy::StoredFluidStateForCell(
        blockWorld, definitions, blockPos, newState);
    const bool replace = UFluidFillPolicy::ShouldReplaceBlockWithFluid(
        blockWorld, definitions, blockPos);
    unchanged = replace
                    ? (blockWorld.GetBlock(blockPos) == cell.FluidId &&
                       FluidStatesPackedEqual(blockWorld.GetFluidState(blockPos),
                                              storedNew))
                    : FluidStatesPackedEqual(blockWorld.GetFluidState(blockPos),
                                             storedNew);
  }
  if (!unchanged)
  {
    out.Action = FluidTransformAction::SetFlowing;
    out.NewState = newState;
  }
  return out;
}

} // namespace

FluidSpreadStats UFluidTransformSim::TickBlock(
    UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    uint64_t physicsTick, glm::ivec3 blockPos, int seaLevel, bool shadowMode,
    int minWorldY, FluidSpreadPhase phase)
{
  FluidSpreadStats stats;
  ++stats.Candidates;
  if (shadowMode)
  {
    return stats;
  }

  const FluidTransformDecision decision = EvaluateFluidTransform(
      blockWorld, definitions, blockPos, seaLevel, minWorldY,
      /*enforceSchedule=*/true, physicsTick, phase);

  switch (decision.Action)
  {
  case FluidTransformAction::None:
    return stats;
  case FluidTransformAction::Reschedule:
    // Keep the cell alive until its viscosity phase; PopBudgeted already
    // removed it from the queue.
    stats.NeedsReschedule = true;
    return stats;
  case FluidTransformAction::SpreadDown:
  {
    const glm::ivec3 below(blockPos.x, blockPos.y - 1, blockPos.z);
    UFluidFillPolicy::ApplyFluidFill(blockWorld, definitions, below,
                                     decision.FluidId, decision.NewState);
    RecordChange(stats, blockPos, below, decision.FluidId, decision.NewState,
                 false, "spread_down");
    return stats;
  }
  case FluidTransformAction::BecomeSource:
    UFluidFillPolicy::ApplyFluidFill(blockWorld, definitions, blockPos,
                                     decision.FluidId, decision.NewState);
    RecordChange(stats, blockPos, blockPos, decision.FluidId, decision.NewState,
                 false, "transform_source");
    return stats;
  case FluidTransformAction::DryLiquid:
    blockWorld.SetBlock(blockPos, BLOCK_AIR);
    blockWorld.ClearFluidState(blockPos);
    RecordChange(stats, blockPos, blockPos, decision.FluidId, FluidCellState{},
                 true, "transform_dry");
    return stats;
  case FluidTransformAction::DryPermeable:
    blockWorld.ClearFluidState(blockPos);
    RecordChange(stats, blockPos, blockPos, decision.FluidId, FluidCellState{},
                 true, "transform_dry");
    return stats;
  case FluidTransformAction::SetFlowing:
    UFluidFillPolicy::ApplyFluidFill(blockWorld, definitions, blockPos,
                                     decision.FluidId, decision.NewState);
    RecordChange(stats, blockPos, blockPos, decision.FluidId, decision.NewState,
                 false, decision.IsLiquid ? "transform_flow" : "transform_flood");
    return stats;
  }
  return stats;
}

bool UFluidTransformSim::HasSpreadTarget(
    const UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    glm::ivec3 blockPos, int minWorldY)
{
  const FluidTransformDecision decision = EvaluateFluidTransform(
      blockWorld, definitions, blockPos, /*seaLevel=*/-1, minWorldY,
      /*enforceSchedule=*/false, /*physicsTick=*/0, FluidSpreadPhase::Cell);
  return decision.Action != FluidTransformAction::None &&
         decision.Action != FluidTransformAction::Reschedule;
}

} // namespace cutum
