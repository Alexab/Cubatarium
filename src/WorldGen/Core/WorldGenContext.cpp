#include "WorldGen/Core/WorldGenContext.h"
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"

#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include "WorldGen/Core/WorldGenPack.h"
#include <algorithm>
#include <iostream>

namespace cutum
{

RuntimeTextInputSourceSnapshot ReadRuntimeTextInputSource(const WorldGenContext &context) noexcept
{return ReadRuntimeTextInputSource(context.Settings,&context.WorldgenOwnerPackId);}

WorldGenContext::WorldGenContext(UBlockWorld &world, UBlockRegistry &registry,
                                 ProceduralSettings settings,
                                 UObjectLibrary *objects)
    : World(world), Registry(registry), Settings(std::move(settings)),
      Objects(objects)
{
}

const WorldGenPack &WorldGenContext::ActivePack() const
{
  return Pack ? *Pack : UWorldGenPack::Get();
}

void WorldGenContext::ResolveBlockIds()
{
  Blocks.Resolve(Registry, WorldgenOwnerPackId);

  if (Settings.FillWater && Blocks.Water == BLOCK_AIR)
  {
    std::cerr << "WorldGen: block type 'water' not loaded — fill_water will "
                 "have no effect"
              << std::endl;
  }
}

ColumnWriteContext WorldGenContext::GetWriteContext()
{
  return ColumnWriteContext{World, Registry, Blocks, OnColumnMeshDirty};
}

void WorldGenContext::ResetColumnDirty(int world_x, int world_z)
{
  ColumnDirtyActive = true;
  ColumnDirtyWorldX = world_x;
  ColumnDirtyWorldZ = world_z;
  ColumnDirtyMinY = 0;
  ColumnDirtyMaxY = -1;
}

void WorldGenContext::AccumulateDirtyColumn(int min_y, int max_y)
{
  if (!ColumnDirtyActive)
  {
    return;
  }
  ColumnDirtyMinY = std::min(ColumnDirtyMinY, min_y);
  ColumnDirtyMaxY = std::max(ColumnDirtyMaxY, max_y);
}

void WorldGenContext::FlushColumnDirty()
{
  if (ColumnDirtyActive && ColumnDirtyMaxY >= ColumnDirtyMinY)
  {
    MarkDirtyColumn(ColumnDirtyWorldX, ColumnDirtyWorldZ, ColumnDirtyMinY,
                    ColumnDirtyMaxY);
  }
  ColumnDirtyActive = false;
}

void WorldGenContext::MarkDirtyColumn(int world_x, int world_z, int min_y,
                                      int max_y) const
{
  if (!OnColumnMeshDirty)
  {
    return;
  }
  OnColumnMeshDirty(world_x, world_z, min_y, max_y);
}

} // namespace cutum
