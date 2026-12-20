#include "World/Physics/FluidFillPolicy.h"

#include "Blocks/BlockDefinitionStorage.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"
#include "World/Physics/FluidKindPresetUtil.h"
#include "World/Physics/FluidPermeabilityUtil.h"

namespace cutum
{

namespace
{

bool IsLiquidId(const UBlockDefinitionStorage &definitions, BlockId id)
{
  if (const BlockDefinition *def = definitions.GetById(id))
  {
    return def->Physics.IsLiquid;
  }
  return false;
}

bool IsFluidPermeableId(const UBlockDefinitionStorage &definitions, BlockId id)
{
  return IsFluidPermeableFromDefinition(id, definitions.GetById(id),
                                        IsLiquidId(definitions, id));
}

bool IsWaterKind(const UBlockDefinitionStorage &definitions, BlockId id)
{
  return IsWaterFluidDefinition(definitions.GetById(id));
}

FluidKind FluidKindFromBlockId(const UBlockDefinitionStorage &definitions,
                               BlockId id)
{
  return FluidKindFromDefinition(definitions.GetById(id));
}

// Missing chunks read as AIR, so a bare HasChunk guard both blocked fluid
// from real air (known-air sections have no chunk object) and let it write
// into stray chunks of columns that are not resident (edge fragments, which
// then conflict with the column's disk install). Fluid may write a section
// only inside a column the world admits; a known-air section of such a
// column inside the vertical profile gets its chunk on the first write.
bool FluidSectionWritable(const UBlockWorld &blockWorld, glm::ivec3 pos)
{
  const glm::ivec3 section = UChunkManager::WorldToChunk(pos);
  if (!blockWorld.AdmitsTerrainColumnWrite(section))
    return false;
  if (blockWorld.GetChunkManager().HasChunk(section))
    return true;
  // Without this bound fluid GetOrCreateChunk'd unbounded sections
  // (manual 204426: 300MB->13GB after water+lava spread).
  const auto &profile = blockWorld.GetVerticalProfile();
  if (section.y < profile.MinChunkY(CHUNK_SIZE) || section.y > profile.MaxChunkY(CHUNK_SIZE))
    return false;
  return blockWorld.IsKnownAbsentAirChunk(section);
}

} // namespace

FluidCellState UFluidFillPolicy::NormalizeFluidKind(
    const UBlockDefinitionStorage &definitions, BlockId fluid_id,
    FluidCellState state)
{
  if (state.HasExplicitKind())
  {
    return state;
  }
  const FluidKind kind = FluidKindFromBlockId(definitions, fluid_id);
  if (kind == FluidKind::None)
  {
    return state;
  }
  return state.WithKind(kind);
}

bool UFluidFillPolicy::CanReceiveFluid(const UBlockWorld &blockWorld,
                                       const UBlockDefinitionStorage &definitions,
                                       glm::ivec3 pos)
{
  if (!FluidSectionWritable(blockWorld, pos))
  {
    return false;
  }
  if (blockWorld.IsAir(pos))
  {
    return true;
  }
  const BlockId id = blockWorld.GetBlock(pos);
  if (IsFluidPermeableId(definitions, id))
  {
    return true;
  }
  if (const BlockDefinition *def = definitions.GetById(id))
  {
    return def->Physics.Floodable && !def->Physics.IsLiquid;
  }
  return false;
}

bool UFluidFillPolicy::ShouldReplaceBlockWithFluid(
    const UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    glm::ivec3 pos)
{
  if (blockWorld.IsAir(pos))
  {
    return true;
  }
  const BlockId id = blockWorld.GetBlock(pos);
  if (IsFluidPermeableId(definitions, id))
  {
    return false;
  }
  if (const BlockDefinition *def = definitions.GetById(id))
  {
    return def->Physics.Floodable && !def->Physics.IsLiquid;
  }
  return false;
}

FluidCellState UFluidFillPolicy::StoredFluidStateForCell(
    const UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    glm::ivec3 pos, FluidCellState state)
{
  if (ShouldReplaceBlockWithFluid(blockWorld, definitions, pos))
  {
    return state;
  }
  const BlockId id = blockWorld.GetBlock(pos);
  if (IsFluidPermeableId(definitions, id) && state.IsSource())
  {
    FluidCellState flowing = FluidCellState::Flowing(1);
    if (state.HasExplicitKind())
    {
      flowing.SetKind(state.GetKind());
    }
    return flowing;
  }
  return state;
}

void UFluidFillPolicy::ApplyFluidFill(UBlockWorld &blockWorld,
                                      const UBlockDefinitionStorage &definitions,
                                      glm::ivec3 pos, BlockId fluid_id,
                                      FluidCellState state)
{
  if (!FluidSectionWritable(blockWorld, pos))
  {
    return;
  }
  const FluidCellState with_kind =
      NormalizeFluidKind(definitions, fluid_id, state);
  const FluidCellState stored =
      StoredFluidStateForCell(blockWorld, definitions, pos, with_kind);
  if (ShouldReplaceBlockWithFluid(blockWorld, definitions, pos))
  {
    blockWorld.SetBlock(pos, fluid_id);
  }
  blockWorld.SetFluidState(pos, stored);
}

} // namespace cutum
