#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include "World/Objects/ObjectUtil.h"
#include "WorldGen/Core/WorldGenBlockResolver.h"
#include "WorldGen/Features/ObjectFeaturePlacerInternal.h"
#include "WorldGen/Features/WorldGenFeatureSink.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace cutum
{

bool TryPlaceProceduralShrub(WorldGenContext &ctx, glm::ivec3 base,
                             const ObjectFeatureRule &rule, uint32_t seed)
{
  const ShrubSpeciesProfile &profile = rule.Shrub;
  BlockId leaves = ResolvePackScatterBlockId(
      ctx.Registry, ctx.WorldgenOwnerPackId, profile.LeavesBlock);
  BlockId stem =
      profile.StemBlock.empty()
          ? BLOCK_AIR
          : ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                      profile.StemBlock);
  BlockId accent =
      profile.AccentBlock.empty()
          ? BLOCK_AIR
          : ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                      profile.AccentBlock);
  if (leaves == BLOCK_AIR)
  {
    leaves = ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId,
                                       "tree_leaves");
  }
  if (stem != BLOCK_AIR && !ctx.Registry.HasRenderableTexture(stem))
  {
    stem = BLOCK_AIR;
  }
  if (accent != BLOCK_AIR && !ctx.Registry.HasRenderableTexture(accent))
  {
    accent = BLOCK_AIR;
  }
  if (leaves == BLOCK_AIR || !ctx.Registry.HasRenderableTexture(leaves) ||
      base.y < ctx.Settings.MinHeight || base.y >= ctx.Settings.MaxHeight ||
      !CanPlacePlantAt(ctx.World, ctx.Registry, base))
  {
    return false;
  }
  if (IsTreeVegetationBlock(ctx.Registry,
                            ctx.World.GetBlock(base - glm::ivec3(0, 1, 0))))
  {
    return false;
  }

  const uint32_t shapeHash = FeatureHash(base.x, base.z, seed + 0x53485255U);
  const int heightRange = profile.HeightMax - profile.HeightMin + 1;
  const int height =
      profile.HeightMin +
      static_cast<int>(shapeHash % static_cast<uint32_t>(heightRange));
  const int radiusX = std::clamp(
      profile.RadiusX + static_cast<int>((shapeHash >> 8U) % 3U) - 1, 1, 7);
  const int radiusZ = std::clamp(
      profile.RadiusZ + static_cast<int>((shapeHash >> 11U) % 3U) - 1, 1, 7);
  const float leafDensity = std::clamp(
      profile.LeafDensity +
          static_cast<float>((shapeHash >> 15U) % 11U) / 100.0f - 0.05f,
      0.2f, 1.0f);

  GenerationVector<std::pair<glm::ivec3, BlockId>> voxels;
  GenerationVoxelMap<size_t> voxelIndex;
  const auto addVoxel = [&](int x, int y, int z, BlockId block)
  {
    if (block == BLOCK_AIR)
    {
      return;
    }
    const uint64_t key = TreeVoxelKey(x, y, z);
    const auto it = voxelIndex.find(key);
    if (it == voxelIndex.end())
    {
      voxelIndex.emplace(key, voxels.size());
      voxels.emplace_back(glm::ivec3(x, y, z), block);
      return;
    }
    if (block == stem ||
        (block == accent && voxels[it->second].second == leaves))
    {
      voxels[it->second].second = block;
    }
  };

  const auto addLeafClump = [&](int centerX, int centerY, int centerZ,
                                int clumpRadiusX, int clumpRadiusY,
                                int clumpRadiusZ, uint32_t clumpSeed)
  {
    for (int dy = -clumpRadiusY; dy <= clumpRadiusY; ++dy)
    {
      if (centerY + dy < 0)
      {
        continue;
      }
      for (int dz = -clumpRadiusZ; dz <= clumpRadiusZ; ++dz)
      {
        for (int dx = -clumpRadiusX; dx <= clumpRadiusX; ++dx)
        {
          const float distance =
              static_cast<float>(dx * dx) /
                  static_cast<float>(clumpRadiusX * clumpRadiusX) +
              static_cast<float>(dy * dy) /
                  static_cast<float>(clumpRadiusY * clumpRadiusY) +
              static_cast<float>(dz * dz) /
                  static_cast<float>(clumpRadiusZ * clumpRadiusZ);
          const float angle =
              std::atan2(static_cast<float>(dz), static_cast<float>(dx));
          const int sector = static_cast<int>(
              std::floor((angle + 3.14159265359f) * (8.0f / 6.28318530718f)));
          const uint32_t contourHash = FeatureHash(
              sector, dy + clumpRadiusY, seed + clumpSeed + 0x434c554dU);
          const float contour =
              (static_cast<float>(contourHash % 2001U) / 1000.0f - 1.0f) *
              profile.CrownIrregularity;
          if (distance > 1.0f + contour)
          {
            continue;
          }
          const uint32_t leafHash = FeatureHash(
              base.x + centerX + dx, base.z + centerZ + dz,
              seed + static_cast<uint32_t>((centerY + dy) * 7919) + clumpSeed);
          if (static_cast<float>(leafHash % 10000U) / 10000.0f <= leafDensity)
          {
            addVoxel(centerX + dx, centerY + dy, centerZ + dz, leaves);
          }
        }
      }
    }
  };

  const int coreY = std::max(1, height / 2);
  addLeafClump(0, coreY, 0, radiusX, std::max(1, height / 2), radiusZ,
               0x434f5245U);
  for (int lobe = 0; lobe < profile.LobeCount; ++lobe)
  {
    const uint32_t lobeHash =
        FeatureHash(base.x + lobe * 23, base.z - lobe * 31,
                    seed + 0x4c4f4245U + static_cast<uint32_t>(lobe * 113));
    const int direction = static_cast<int>(
        (lobe * std::max(1, 8 / profile.LobeCount) + lobeHash % 3U) % 8U);
    static constexpr int kDirX[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static constexpr int kDirZ[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    const float offset =
        0.48f + static_cast<float>((lobeHash >> 8U) % 25U) / 100.0f;
    const int centerX =
        static_cast<int>(std::lround(kDirX[direction] * radiusX * offset));
    const int centerZ =
        static_cast<int>(std::lround(kDirZ[direction] * radiusZ * offset));
    const int centerY = std::clamp(
        coreY + static_cast<int>((lobeHash >> 16U) % 3U) - 1, 0, height);
    addLeafClump(centerX, centerY, centerZ,
                 std::max(1, static_cast<int>(std::lround(radiusX * 0.56f))),
                 std::max(1, height / 3),
                 std::max(1, static_cast<int>(std::lround(radiusZ * 0.56f))),
                 static_cast<uint32_t>(lobe * 313U));
  }

  if (stem != BLOCK_AIR)
  {
    const int stemHeight = std::max(1, (height + 1) / 2);
    for (int y = 0; y < stemHeight; ++y)
    {
      addVoxel(0, y, 0, stem);
    }
  }

  if (accent != BLOCK_AIR && profile.AccentChance > 0.0f)
  {
    for (auto &voxel : voxels)
    {
      if (voxel.second != leaves)
      {
        continue;
      }
      const glm::ivec3 worldPos = base + voxel.first;
      const uint32_t accentHash = FeatureHash(
          worldPos.x, worldPos.z,
          seed + static_cast<uint32_t>(worldPos.y * 7919) + 0x42455252U);
      if (static_cast<float>(accentHash % 10000U) / 10000.0f <
          profile.AccentChance)
      {
        voxel.second = accent;
      }
    }
  }

  int minY = base.y;
  int maxY = base.y;
  GenerationVector<std::pair<glm::ivec3, BlockId>> accepted;
  accepted.reserve(voxels.size());
  for (const auto &[relative, block] : voxels)
  {
    const glm::ivec3 worldPos = base + relative;
    if (worldPos.y < ctx.Settings.MinHeight ||
        worldPos.y >= ctx.Settings.MaxHeight)
    {
      if (block != stem)
      {
        continue;
      }
      return false;
    }
    const BlockId current = ctx.World.GetBlock(worldPos);
    if (!ctx.World.IsAir(worldPos) && current != leaves && current != accent &&
        current != stem)
    {
      if (block == leaves || block == accent)
      {
        continue;
      }
      return false;
    }
    accepted.emplace_back(relative, block);
    minY = std::min(minY, worldPos.y);
    maxY = std::max(maxY, worldPos.y);
  }

  if (accepted.empty())
  {
    return false;
  }

  UVoxelFeatureSink sink(ctx.World);
  for (const auto &[relative, block] : accepted)
  {
    sink.WriteVoxel(base + relative, block);
  }
  ctx.AccumulateDirtyColumn(minY, maxY + 1);
  return true;
}

} // namespace cutum
