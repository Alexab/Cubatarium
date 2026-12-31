#ifndef IU_WORLD_GEN_PALETTE_VIEW_MODEL_H
#define IU_WORLD_GEN_PALETTE_VIEW_MODEL_H

#include "WorldGen/Core/WorldGenSets.h"

namespace cutum
{

class IUWorldGenPaletteViewModel
{
public:
  virtual ~IUWorldGenPaletteViewModel() = default;
  virtual bool HasWorld() const = 0;
  virtual const WorldGenSets &GetWorldGenSets() const = 0;
  virtual WorldGenSets &GetWorldGenSetsMutable() = 0;
  virtual void SetWorldGenSets(WorldGenSets sets) = 0;
  virtual void SaveWorldGenSetsToDisk() = 0;
};

} // namespace cutum

#endif // IU_WORLD_GEN_PALETTE_VIEW_MODEL_H
