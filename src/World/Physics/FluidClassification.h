#pragma once

#include "Blocks/BlockCatalogQueries.h"
#include "Blocks/BlockDefinition.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "World/Physics/FluidPermeabilityUtil.h"

namespace cutum
{

inline FluidKind FluidKindFromDefinition(const BlockDefinition *def)
{
  if (!def || !def->Physics.IsLiquid)
  {
    return FluidKind::None;
  }
  if (def->Physics.FluidKindPreset != FluidKind::None)
  {
    return def->Physics.FluidKindPreset;
  }
  return def->Physics.FluidMaxLevel >= 7 ? FluidKind::Water : FluidKind::Lava;
}

inline bool IsWaterFluidDefinition(const BlockDefinition *def)
{
  return FluidKindFromDefinition(def) == FluidKind::Water;
}

inline bool IsLavaFluidDefinition(const BlockDefinition *def)
{
  return FluidKindFromDefinition(def) == FluidKind::Lava;
}

inline bool IsLiquidBlockId(const BlockDefinitionCatalog &catalog, BlockId id)
{
  if (const BlockDefinition *def = FindCatalogDefinition(&catalog, id))
  {
    return def->Physics.IsLiquid;
  }
  return false;
}

inline bool IsWaterKindBlockId(const BlockDefinitionCatalog &catalog,
                               BlockId id)
{
  return IsWaterFluidDefinition(FindCatalogDefinition(&catalog, id));
}

inline bool IsFluidPermeableBlockId(const BlockDefinitionCatalog &catalog,
                                    BlockId id)
{
  const BlockDefinition *def = FindCatalogDefinition(&catalog, id);
  return IsFluidPermeableFromDefinition(id, def, def && def->Physics.IsLiquid);
}

inline bool IsLiquidBlockId(const UBlockDefinitionStorage &definitions,
                            BlockId id)
{
  if (const BlockDefinition *def = definitions.GetByIdFast(id))
  {
    return def->Physics.IsLiquid;
  }
  return false;
}

inline bool IsWaterKindBlockId(const UBlockDefinitionStorage &definitions,
                               BlockId id)
{
  return IsWaterFluidDefinition(definitions.GetByIdFast(id));
}

inline bool IsFluidPermeableBlockId(const UBlockDefinitionStorage &definitions,
                                    BlockId id)
{
  const BlockDefinition *def = definitions.GetByIdFast(id);
  return IsFluidPermeableFromDefinition(id, def, def && def->Physics.IsLiquid);
}

inline FluidKind FluidKindFromBlockId(const UBlockDefinitionStorage &definitions,
                                      BlockId id)
{
  return FluidKindFromDefinition(definitions.GetByIdFast(id));
}

} // namespace cutum
