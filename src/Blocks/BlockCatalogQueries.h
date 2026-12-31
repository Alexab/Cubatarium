#ifndef BLOCKCATALOGQUERIES_H
#define BLOCKCATALOGQUERIES_H

#include "Blocks/BlockDefinition.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "World/Math/BlockTypes.h"
#include <algorithm>

namespace cutum
{

/// Immutable catalog reads for mesh/relight workers (Q4). Prefer these over
/// live UBlockRegistry queries so Reload cannot change mid-job decisions.
inline const BlockDefinition *
FindCatalogDefinition(const BlockDefinitionCatalog *catalog, BlockId id)
{
  if (!catalog || id == BLOCK_AIR)
  {
    return nullptr;
  }
  return catalog->FindFast(id);
}

inline bool CatalogIsTransparent(const BlockDefinitionCatalog *catalog,
                                 BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return true;
  }
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.Flags.size())
    {
      return (catalog->FastFlags.Flags[id] & kBlockFlagTransparent) != 0;
    }
    if (!catalog->HasOverflowIds)
    {
      return false;
    }
  }
  if (const BlockDefinition *def = FindCatalogDefinition(catalog, id))
  {
    return def->Render.Transparent;
  }
  return false;
}

inline bool CatalogIsOpaque(const BlockDefinitionCatalog *catalog, BlockId id)
{
  return !CatalogIsTransparent(catalog, id);
}

inline BlockRenderStyle CatalogGetRenderStyle(
    const BlockDefinitionCatalog *catalog, BlockId id)
{
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.RenderStyle.size())
    {
      return static_cast<BlockRenderStyle>(catalog->FastFlags.RenderStyle[id]);
    }
    if (!catalog->HasOverflowIds)
    {
      return BlockRenderStyle::UCube;
    }
  }
  if (const BlockDefinition *def = FindCatalogDefinition(catalog, id))
  {
    return def->Render.Style;
  }
  return BlockRenderStyle::UCube;
}

inline int CatalogGetLightEmission(const BlockDefinitionCatalog *catalog,
                                   BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return 0;
  }
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.Emission.size())
    {
      return static_cast<int>(catalog->FastFlags.Emission[id]);
    }
    if (!catalog->HasOverflowIds)
    {
      return 0;
    }
  }
  if (const BlockDefinition *def = FindCatalogDefinition(catalog, id))
  {
    return std::clamp(def->Lighting.Emission, 0, 15);
  }
  return 0;
}

inline bool CatalogIsLiquid(const BlockDefinitionCatalog *catalog, BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return false;
  }
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.Flags.size())
    {
      return (catalog->FastFlags.Flags[id] & kBlockFlagLiquid) != 0;
    }
    if (!catalog->HasOverflowIds)
    {
      return false;
    }
  }
  if (const BlockDefinition *def = FindCatalogDefinition(catalog, id))
  {
    return def->Physics.IsLiquid;
  }
  return false;
}

inline bool CatalogIsFloodable(const BlockDefinitionCatalog *catalog,
                               BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return false;
  }
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.Flags.size())
    {
      return (catalog->FastFlags.Flags[id] & kBlockFlagFloodable) != 0;
    }
    if (!catalog->HasOverflowIds)
    {
      return false;
    }
  }
  if (const BlockDefinition *def = FindCatalogDefinition(catalog, id))
  {
    return def->Physics.Floodable;
  }
  return false;
}

inline bool CatalogIsFallingBlock(const BlockDefinitionCatalog *catalog,
                                  BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return false;
  }
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.Flags.size())
    {
      return (catalog->FastFlags.Flags[id] & kBlockFlagFalling) != 0;
    }
    if (!catalog->HasOverflowIds)
    {
      return false;
    }
  }
  if (const BlockDefinition *def = FindCatalogDefinition(catalog, id))
  {
    return def->Physics.Falling;
  }
  return false;
}

inline bool CatalogIsFlammable(const BlockDefinitionCatalog *catalog,
                               BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return false;
  }
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.Flags.size())
    {
      return (catalog->FastFlags.Flags[id] & kBlockFlagFlammable) != 0;
    }
    if (!catalog->HasOverflowIds)
    {
      return false;
    }
  }
  if (const BlockDefinition *def = FindCatalogDefinition(catalog, id))
  {
    return def->Physics.Flammable;
  }
  return false;
}

inline bool CatalogBlocksMovement(const BlockDefinitionCatalog *catalog,
                                  BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return false;
  }
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.Flags.size())
    {
      return (catalog->FastFlags.Flags[id] & kBlockFlagBlocksMovement) != 0;
    }
    if (!catalog->HasOverflowIds)
    {
      // Unknown id: treat as solid (same fail-closed default as opaque mesh).
      return true;
    }
  }
  if (const BlockDefinition *def = FindCatalogDefinition(catalog, id))
  {
    return def->Physics.Movement.Occupancy >= 1.0f;
  }
  // Unknown id: treat as solid (same fail-closed default as opaque mesh).
  return true;
}

inline bool CatalogIsFluidPermeable(const BlockDefinitionCatalog *catalog,
                                    BlockId id)
{
  if (id == BLOCK_AIR)
  {
    return false;
  }
  if (catalog && catalog->FastTablesBuilt)
  {
    if (id < catalog->FastFlags.Flags.size())
    {
      return (catalog->FastFlags.Flags[id] & kBlockFlagFluidPermeable) != 0;
    }
    if (!catalog->HasOverflowIds)
    {
      return false;
    }
  }
  const BlockDefinition *def = FindCatalogDefinition(catalog, id);
  if (!def || def->Physics.IsLiquid)
  {
    return false;
  }
  if (def->Physics.FluidPermeable.has_value())
  {
    return def->Physics.FluidPermeable.value();
  }
  if (def->Physics.Movement.Occupancy >= 1.0f)
  {
    return false;
  }
  return def->Render.Style == BlockRenderStyle::Cross ||
         def->Render.Style == BlockRenderStyle::Cutout;
}

} // namespace cutum

#endif // BLOCKCATALOGQUERIES_H
