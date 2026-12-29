#include "WorldGen/Stages/WorldGenStages.h"
#include "Blocks/BlockRegistry.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "WorldGen/Core/ColumnHash.h"
#include "WorldGen/Core/Noise.h"
#include "WorldGen/Core/WorldGenBlockResolver.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

namespace
{

BlockId ResolveGeologyBlock(WorldGenContext &ctx, const char *name)
{
  const BlockId resolved = ResolvePackScatterBlockId(
      ctx.Registry, ctx.WorldgenOwnerPackId, name);
  return resolved != BLOCK_AIR ? resolved : ctx.Blocks.Stone;
}

bool IsGeodeHost(BlockId id, BlockId stone, BlockId granite, BlockId diorite,
                 BlockId andesite, BlockId deepslate, BlockId tuff)
{
  return id == stone || id == granite || id == diorite || id == andesite ||
         id == deepslate || id == tuff;
}

bool TryGenerateGeode(WorldGenContext &ctx, int x, int z, uint32_t seed,
                      BlockId granite, BlockId diorite, BlockId andesite,
                      BlockId deepslate, BlockId tuff, BlockId smoothBasalt,
                      BlockId calcite, BlockId amethyst)
{
  constexpr int kCellSize = 32;
  constexpr int kAnchorOffset = 8;
  constexpr int kMinRadius = 4;
  constexpr int kMaxRadius = 6;
  static_assert(kCellSize % CHUNK_SIZE == 0);
  static_assert(kAnchorOffset % CHUNK_SIZE >= kMaxRadius);
  static_assert(kAnchorOffset % CHUNK_SIZE + kMaxRadius < CHUNK_SIZE);
  const int cellX = x >= 0 ? x / kCellSize : (x - kCellSize + 1) / kCellSize;
  const int cellZ = z >= 0 ? z / kCellSize : (z - kCellSize + 1) / kCellSize;
  const int anchorX = cellX * kCellSize + kAnchorOffset;
  const int anchorZ = cellZ * kCellSize + kAnchorOffset;
  if (x != anchorX || z != anchorZ || smoothBasalt == ctx.Blocks.Stone ||
      calcite == ctx.Blocks.Stone || amethyst == ctx.Blocks.Stone)
  {
    return false;
  }

  const uint32_t hash = ColumnHash(x, z, seed + 8301);
  uint32_t candidateHash = hash ^ (hash >> 16U);
  candidateHash *= 0x7feb352dU;
  candidateHash ^= candidateHash >> 15U;
  if (candidateHash % 4U != 0U)
  {
    return false;
  }
  const int radius =
      kMinRadius + static_cast<int>((hash >> 8U) % (kMaxRadius - kMinRadius + 1));
  const int highestCenter = ctx.Settings.SeaLevel - radius - 2;
  const int lowestCenter = radius + 2;
  if (highestCenter < lowestCenter)
  {
    return false;
  }
  const int centerY =
      lowestCenter +
      static_cast<int>((hash >> 16U) %
                       static_cast<uint32_t>(highestCenter - lowestCenter + 1));

  for (int dy = -radius; dy <= radius; ++dy)
  {
    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        const int distanceSquared = dx * dx + dy * dy + dz * dz;
        if (distanceSquared > radius * radius)
        {
          continue;
        }
        const BlockId host = ctx.World.GetBlock(
            glm::ivec3(anchorX + dx, centerY + dy, anchorZ + dz));
        if (!IsGeodeHost(host, ctx.Blocks.Stone, granite, diorite, andesite,
                         deepslate, tuff))
        {
          return false;
        }
      }
    }
  }

  for (int dy = -radius; dy <= radius; ++dy)
  {
    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        const float distance =
            std::sqrt(static_cast<float>(dx * dx + dy * dy + dz * dz));
        if (distance > static_cast<float>(radius))
        {
          continue;
        }
        BlockId shell = BLOCK_AIR;
        if (distance >= static_cast<float>(radius) - 0.85f)
        {
          shell = smoothBasalt;
        }
        else if (distance >= static_cast<float>(radius) - 1.8f)
        {
          shell = calcite;
        }
        else if (distance >= static_cast<float>(radius) - 2.7f)
        {
          shell = amethyst;
        }
        else
        {
          const uint32_t interiorHash =
              ColumnHash(anchorX + dx + (centerY + dy) * 31, anchorZ + dz,
                         seed + 8302);
          if (interiorHash % 11U == 0U)
          {
            shell = amethyst;
          }
        }
        ctx.World.SetBlock(
            glm::ivec3(anchorX + dx, centerY + dy, anchorZ + dz), shell);
      }
    }
  }
  ctx.AccumulateDirtyColumn(centerY - radius, centerY + radius);
  return true;
}

} // namespace

bool ApplyGeologyColumn(WorldGenContext &ctx, int x, int z, int surfaceY,
                        uint32_t seed)
{
  if (ctx.Blocks.Stone == BLOCK_AIR || surfaceY < ctx.Settings.MinHeight + 1)
  {
    return false;
  }

  const BlockId granite = ResolveGeologyBlock(ctx, "granite");
  const BlockId diorite = ResolveGeologyBlock(ctx, "diorite");
  const BlockId andesite = ResolveGeologyBlock(ctx, "andesite");
  const BlockId deepslate = ResolveGeologyBlock(ctx, "deepslate");
  const BlockId tuff = ResolveGeologyBlock(ctx, "tuff");
  const BlockId smoothBasalt = ResolveGeologyBlock(ctx, "smooth_basalt");
  const BlockId calcite = ResolveGeologyBlock(ctx, "calcite");
  const BlockId amethyst = ResolveGeologyBlock(ctx, "amethyst_block");
  const float regional = FBM2D(static_cast<float>(x) * 0.009f,
                               static_cast<float>(z) * 0.009f, seed + 8101, 3,
                               0.5f, 2.0f);
  const int deepTransition = std::max(4, ctx.Settings.SeaLevel / 4);
  bool changed = false;
  int minDirty = surfaceY;
  int maxDirty = 0;

  for (int y = ctx.Settings.MinHeight; y <= surfaceY; ++y)
  {
    const glm::ivec3 pos(x, y, z);
    if (ctx.World.GetBlock(pos) != ctx.Blocks.Stone)
    {
      continue;
    }

    BlockId replacement = ctx.Blocks.Stone;
    if (y <= deepTransition)
    {
      replacement = deepslate;
    }
    else
    {
      const float patch = FBM3D(static_cast<float>(x) * 0.032f,
                                static_cast<float>(y) * 0.037f,
                                static_cast<float>(z) * 0.032f, seed + 8102, 2,
                                0.5f, 2.0f);
      if (patch > 0.52f)
      {
        replacement = regional > 0.12f ? granite : diorite;
      }
      else if (patch < -0.60f)
      {
        replacement = andesite;
      }
      else if (patch < -0.47f && regional < -0.20f)
      {
        replacement = tuff;
      }
    }

    if (replacement == ctx.Blocks.Stone)
    {
      continue;
    }
    ctx.World.SetBlock(pos, replacement);
    minDirty = std::min(minDirty, y);
    maxDirty = std::max(maxDirty, y);
    changed = true;
  }
  if (changed)
  {
    ctx.AccumulateDirtyColumn(minDirty, maxDirty);
  }
  const bool geode = TryGenerateGeode(ctx, x, z, seed, granite, diorite,
                                      andesite, deepslate, tuff, smoothBasalt,
                                      calcite, amethyst);
  return changed || geode;
}

} // namespace cutum
