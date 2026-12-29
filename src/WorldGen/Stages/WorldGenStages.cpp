#include "WorldGen/Stages/WorldGenStages.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Platform/Log.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"
#include "World/Objects/ObjectUtil.h"
#include "WorldGen/Core/ColumnHash.h"
#include "WorldGen/Core/Noise.h"
#include "WorldGen/Sampling/AquiferSampler.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iostream>

namespace cutum
{

int AdjustSurfaceYForSpawnIsland(int worldX, int worldZ, int naturalSurfaceY,
                                 const ProceduralSettings &settings,
                                 int centerX, int centerZ)
{
  (void)worldX;
  (void)worldZ;
  (void)centerX;
  (void)centerZ;
  return std::clamp(naturalSurfaceY, settings.MinHeight + 1,
                    settings.MaxHeight);
}

void FillTerrainColumn(WorldGenContext &ctx, int x, int z, int surfaceY,
                       const ColumnLayerRule &rule)
{
  if (surfaceY < ctx.Settings.MinHeight + 1)
  {
    return;
  }
  const int bedrockTop = std::clamp(ctx.Settings.BedrockTopY,
                                    ctx.Settings.MinHeight, surfaceY);
  for (int y = ctx.Settings.MinHeight; y <= surfaceY; ++y)
  {
    BlockId id = rule.fillerBlock;
    if (y <= bedrockTop)
    {
      id = ctx.Blocks.Bedrock;
    }
    else if (y < surfaceY - rule.dirtDepth - rule.stoneDepthBelowDirt)
    {
      id = rule.fillerBlock;
    }
    else if (y < surfaceY - rule.dirtDepth)
    {
      id = rule.fillerBlock;
    }
    else if (y < surfaceY)
    {
      id = rule.subsurfaceBlock;
    }
    else
    {
      id = rule.surfaceBlock;
    }
    ctx.World.SetBlock(glm::ivec3(x, y, z), id);
  }
  const int maxY = std::max(surfaceY, ctx.Settings.SeaLevel);
  ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, maxY);
}

bool FillAquiferColumn(WorldGenContext &ctx, int x, int z, int surfaceY,
                       const UAquiferSampler &sampler)
{
  const bool waterAvailable =
      ctx.Settings.FillWater && ctx.Blocks.Water != BLOCK_AIR;
  const bool lavaAvailable =
      ctx.Settings.FillLava && ctx.Blocks.Lava != BLOCK_AIR;
  if ((!waterAvailable && !lavaAvailable) || surfaceY < 4)
  {
    return false;
  }

  const int scanTop = std::min(surfaceY - 1, ctx.Settings.MaxHeight - 1);
  bool changed = false;
  for (int y = ctx.Settings.MinHeight; y <= scanTop; ++y)
  {
    const glm::ivec3 pos(x, y, z);
    if (ctx.World.GetBlock(pos) != BLOCK_AIR)
    {
      continue;
    }

    const AquiferSample sample = sampler.SampleAt(x, y, z);
    if (sample.Fluid == AquiferFluid::Barrier && ctx.Blocks.Stone != BLOCK_AIR)
    {
      ctx.World.SetBlock(pos, ctx.Blocks.Stone);
      ctx.World.SetFluidState(pos, FluidCellState{});
      changed = true;
      continue;
    }

    BlockId fluidBlock = BLOCK_AIR;
    FluidKind fluidKind = FluidKind::None;
    if (sample.Fluid == AquiferFluid::Water && waterAvailable)
    {
      fluidBlock = ctx.Blocks.Water;
      fluidKind = FluidKind::Water;
    }
    else if (sample.Fluid == AquiferFluid::Lava && lavaAvailable)
    {
      fluidBlock = ctx.Blocks.Lava;
      fluidKind = FluidKind::Lava;
    }
    if (fluidBlock == BLOCK_AIR)
    {
      continue;
    }
    ctx.World.SetBlock(pos, fluidBlock);
    ctx.World.SetFluidState(pos, FluidCellState::Source().WithKind(fluidKind));
    changed = true;
  }
  if (changed)
  {
    ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, scanTop);
  }
  return changed;
}

void FillFluidColumn(WorldGenContext &ctx, int x, int z, int surfaceY)
{
  if (!ctx.Settings.FillWater || ctx.Blocks.Water == BLOCK_AIR)
  {
    return;
  }
  const int sea = ctx.Settings.SeaLevel;
  const int maxScanY =
      std::max(ctx.Settings.MinHeight + 1, ctx.Settings.MaxHeight - 1);
  const int topSolid = FindTopSolidSurfaceY(
      ctx.World, ctx.Registry, x, z, maxScanY, ctx.Settings.MinHeight);
  const int fillBase = topSolid >= 0 ? topSolid : surfaceY;
  if (fillBase >= sea)
  {
    return;
  }
  for (int y = fillBase + 1; y <= sea; ++y)
  {
    const glm::ivec3 pos(x, y, z);
    if (ctx.World.GetBlock(pos) == BLOCK_AIR)
    {
      ctx.World.SetBlock(pos, ctx.Blocks.Water);
      ctx.World.SetFluidState(
          pos, FluidCellState::Source().WithKind(FluidKind::Water));
    }
  }
  ctx.AccumulateDirtyColumn(fillBase, sea);
}

int PruneFloatingVegetationInChunk(WorldGenContext &ctx, int base_x, int base_z)
{
  const int maxY = ctx.Settings.MaxHeight - 1;
  static const bool dbgPrune = std::getenv("CUBA_DEBUG_PRUNE") != nullptr;
  static std::atomic<int> dbgChunksReported{0};
  const int dbgIndex = dbgPrune ? dbgChunksReported.fetch_add(1) : -1;
  if (dbgPrune && dbgIndex < 3)
  {
    const auto report = [&](const char *typeName)
    {
      const BlockId id = ctx.Registry.GetIdByTypeName(typeName);
      if (id == BLOCK_AIR)
      {
        CubatariumLogInfo("PruneDbg",
                          "chunk#" + std::to_string(dbgIndex) + " (" +
                              std::to_string(base_x) + ',' +
                              std::to_string(base_z) + ") " + typeName +
                              ": not resolved");
        return;
      }
      CubatariumLogInfo(
          "PruneDbg",
          "chunk#" + std::to_string(dbgIndex) + " (" +
              std::to_string(base_x) + ',' + std::to_string(base_z) + ") " +
              typeName + " id=" + std::to_string(id) + " occupancy=" +
              std::to_string(ctx.Registry.Physics(id).Movement.Occupancy) +
              " blocksMovement=" +
              std::to_string(ctx.Registry.BlocksMovement(id) ? 1 : 0) +
              " removable=" +
              std::to_string(IsRemovableFloatingPlantBlock(ctx.Registry, id)
                                 ? 1
                                 : 0) +
              " hasDefinitions=" +
              std::to_string(ctx.Registry.GetDefinitions() != nullptr ? 1 : 0) +
              " pack=" + ctx.WorldgenOwnerPackId);
    };
    report("tree_leaves");
    report("mtg_leaves");
    report("leaves_spruce");
  }
  int removed = 0;
  for (int lz = 0; lz < CHUNK_SIZE; ++lz)
  {
    for (int lx = 0; lx < CHUNK_SIZE; ++lx)
    {
      removed += PruneFloatingPlantsInColumn(ctx.World, ctx.Registry,
                                             base_x + lx, base_z + lz, maxY);
    }
  }
  if (dbgPrune && dbgIndex < 3)
  {
    CubatariumLogInfo("PruneDbg",
                      "chunk#" + std::to_string(dbgIndex) + " (" +
                          std::to_string(base_x) + ',' +
                          std::to_string(base_z) + ") pruned=" +
                          std::to_string(removed));
  }
  if (removed > 0)
  {
    ctx.AccumulateDirtyColumn(ctx.Settings.SeaLevel, maxY);
  }
  return removed;
}

int LegacyHashSurfaceY(int x, int z, const ProceduralSettings &settings)
{
  const int range = std::max(1, settings.MaxHeight - settings.SeaLevel);
  const int surfaceY =
      LegacyHeightAt(x, z, settings.Seed, settings.SeaLevel, range);
  return std::clamp(surfaceY, settings.MinHeight + 1, settings.MaxHeight);
}

void FillLegacyHashColumn(WorldGenContext &ctx, int x, int z)
{
  const BlockId bedrock = ctx.Blocks.Bedrock;
  const BlockId stone = ctx.Blocks.Stone;
  const BlockId grass = ctx.Blocks.Grass;
  if (bedrock == BLOCK_AIR || stone == BLOCK_AIR || grass == BLOCK_AIR)
  {
    std::cerr << "WorldGen: missing block Types for legacy column" << std::endl;
    return;
  }
  const BlockId dirtOrStone =
      ctx.Blocks.Dirt != BLOCK_AIR ? ctx.Blocks.Dirt : stone;
  const int surfaceY = LegacyHashSurfaceY(x, z, ctx.Settings);

  for (int y = ctx.Settings.MinHeight; y <= surfaceY; ++y)
  {
    BlockId id = stone;
    if (y <= ctx.Settings.BedrockTopY)
    {
      id = bedrock;
    }
    else if (y < surfaceY - 1)
    {
      id = stone;
    }
    else if (y == surfaceY - 1)
    {
      id = dirtOrStone;
    }
    else if (y == surfaceY)
    {
      id = grass;
    }
    ctx.World.SetBlock(glm::ivec3(x, y, z), id);
  }
  FillFluidColumn(ctx, x, z, surfaceY);
  ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, surfaceY);
}

void FillFlatColumn(WorldGenContext &ctx, int x, int z)
{
  const int surfaceY = ctx.Settings.FlatSurfaceY;
  if (ctx.Blocks.Bedrock == BLOCK_AIR || ctx.Blocks.Stone == BLOCK_AIR ||
      ctx.Blocks.Grass == BLOCK_AIR)
  {
    return;
  }
  ctx.World.SetBlock(glm::ivec3(x, 0, z), ctx.Blocks.Bedrock);
  ctx.World.SetBlock(glm::ivec3(x, 1, z), ctx.Blocks.Stone);
  ctx.World.SetBlock(glm::ivec3(x, 2, z), ctx.Blocks.Stone);
  ctx.World.SetBlock(glm::ivec3(x, surfaceY, z), ctx.Blocks.Grass);
  ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, surfaceY);
}

} // namespace cutum
