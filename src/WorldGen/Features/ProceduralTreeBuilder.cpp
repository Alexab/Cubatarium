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

namespace
{

BlockId ResolveTreeMaterial(WorldGenContext &ctx, const std::string &name,
                            const char *fallback)
{
  const BlockId id =
      ResolvePackScatterBlockId(ctx.Registry, ctx.WorldgenOwnerPackId, name);
  return id == BLOCK_AIR ? ResolvePackScatterBlockId(
                               ctx.Registry, ctx.WorldgenOwnerPackId, fallback)
                         : id;
}

struct TreeVoxelBuffer
{
  BlockId Trunk{BLOCK_AIR};
  GenerationVector<std::pair<glm::ivec3, BlockId>> Voxels;
  GenerationVoxelMap<size_t> VoxelIndex;

  void AddVoxel(int x, int y, int z, BlockId block)
  {
    const uint64_t key = TreeVoxelKey(x, y, z);
    const auto it = VoxelIndex.find(key);
    if (it == VoxelIndex.end())
    {
      VoxelIndex.emplace(key, Voxels.size());
      Voxels.emplace_back(glm::ivec3(x, y, z), block);
    }
    else if (block == Trunk)
    {
      Voxels[it->second].second = Trunk;
    }
  }
};

void BuildV3TreeVoxels(TreeVoxelBuffer &buf, glm::ivec3 base, uint32_t seed,
                       uint32_t heightHash, const TreeSpeciesProfile &profile,
                       int height, int radiusX, int radiusZ, int crownHeight,
                       BlockId trunk, BlockId leaves)
{
  const int foliageR = std::clamp(std::max(radiusX, radiusZ) - 1, 2, 4);
  const auto discOk =
      [](int dx, int dz, int rad, bool trimCorner, uint32_t cornerHash)
  {
    if (rad <= 0)
    {
      return dx == 0 && dz == 0;
    }
    if (std::abs(dx) == rad && std::abs(dz) == rad)
    {
      return !trimCorner && (cornerHash & 1U) != 0U && rad > 1;
    }
    return dx * dx + dz * dz <= rad * rad + rad / 2 + 1;
  };
  const auto addLayer = [&](int cx, int cy, int cz, int rad, bool trim,
                            uint32_t salt, uint32_t outerDropPct = 0U)
  {
    for (int dz = -rad; dz <= rad; ++dz)
    {
      for (int dx = -rad; dx <= rad; ++dx)
      {
        const uint32_t ch =
            FeatureHash(base.x + cx + dx, base.z + cz + dz,
                        seed + salt + static_cast<uint32_t>(cy * 131));
        if (outerDropPct > 0U && rad >= 2 &&
            std::max(std::abs(dx), std::abs(dz)) == rad &&
            ((ch >> 8U) % 100U) < outerDropPct)
        {
          continue;
        }
        if (discOk(dx, dz, rad, trim, ch))
        {
          buf.AddVoxel(cx + dx, cy, cz + dz, leaves);
        }
      }
    }
  };
  switch (profile.CrownShape)
  {
  case TreeCrownShape::Conical:
  {
    for (int y = 0; y < height; ++y)
    {
      buf.AddVoxel(0, y, 0, trunk);
    }
    const int bare = 2 + static_cast<int>((heightHash >> 20U) % 2U);
    buf.AddVoxel(0, height, 0, leaves);
    for (int k = 1; height - k >= bare + 1; ++k)
    {
      const bool skirt = k % 2 == 1;
      if (!skirt && k % 4 != 0)
      {
        continue;
      }
      const int fullRad = std::min(foliageR, (k + 2) / 2);
      const int rad = skirt ? fullRad : 1;
      addLayer(0, height - k, 0, rad, !skirt, 0x53505255U, skirt ? 40U : 0U);
    }
    break;
  }
  case TreeCrownShape::Umbrella:
  {
    const int bend = std::max(2, (height * 3) / 5);
    const int dirIdx = static_cast<int>((heightHash >> 20U) % 4U);
    static constexpr int kDX[4] = {1, 0, -1, 0};
    static constexpr int kDZ[4] = {0, 1, 0, -1};
    int tx = 0;
    int tz = 0;
    for (int y = 0; y < bend; ++y)
    {
      buf.AddVoxel(0, y, 0, trunk);
    }
    int y = bend;
    for (int step = 0; y < height; ++y, ++step)
    {
      if (step % 2 == 0)
      {
        tx += kDX[dirIdx];
        tz += kDZ[dirIdx];
      }
      buf.AddVoxel(tx, y, tz, trunk);
    }
    addLayer(tx, height, tz, foliageR, false, 0x41434143U);
    addLayer(tx, height + 1, tz, std::max(1, foliageR - 1), true, 0x41434144U);
    const int opp = (dirIdx + 2) % 4;
    int sx = 0;
    int sz = 0;
    const int sTop = std::max(bend + 1, height - 2);
    for (int sy = bend; sy < sTop; ++sy)
    {
      if ((sy - bend) % 2 == 0)
      {
        sx += kDX[opp];
        sz += kDZ[opp];
      }
      buf.AddVoxel(sx, sy, sz, trunk);
    }
    addLayer(sx, sTop, sz, std::max(1, foliageR - 1), true, 0x41434145U);
    break;
  }
  case TreeCrownShape::Columnar:
  {
    for (int y = 0; y < height; ++y)
    {
      buf.AddVoxel(0, y, 0, trunk);
    }
    const int layers = std::clamp(crownHeight, 4, 7);
    for (int i = 0; i < layers; ++i)
    {
      const int ly = height + 1 - i;
      int rad = i == 0 ? 1 : std::min(2, 1 + i / 2);
      if (i == layers - 1)
      {
        rad = std::max(1, rad - 1);
      }
      addLayer(0, ly, 0, rad, i == 0 || i == layers - 1, 0x434f4c55U);
    }
    break;
  }
  case TreeCrownShape::Round:
  default:
  {
    for (int y = 0; y < height; ++y)
    {
      buf.AddVoxel(0, y, 0, trunk);
    }
    const int layers = std::clamp(crownHeight, 3, 5);
    for (int i = 0; i < layers; ++i)
    {
      const int ly = height + 1 - i;
      const int rad = i == 0 ? std::max(1, foliageR - 1) : foliageR;
      addLayer(0, ly, 0, rad, i == 0 || i == layers - 1, 0x424c4f42U);
    }
    break;
  }
  }
}

void BuildLegacyTreeBranchesAndLobes(TreeVoxelBuffer &buf, glm::ivec3 base,
                                     uint32_t seed,
                                     const TreeSpeciesProfile &profile,
                                     int height, int radiusX, int radiusZ,
                                     int crownHeight, int crownBase,
                                     int crownTop, float leafDensity,
                                     bool conicalCrown, BlockId trunk,
                                     BlockId leaves)
{
  static constexpr int kBranchDirX[8] = {1, 1, 0, -1, -1, -1, 0, 1};
  static constexpr int kBranchDirZ[8] = {0, 1, 1, 1, 0, -1, -1, -1};
  const auto addConnectedBranch =
      [&](int direction, int startY, int length, uint32_t branchSeed)
  {
    int x = 0;
    int y = startY;
    int z = 0;
    const int dx = kBranchDirX[direction % 8];
    const int dz = kBranchDirZ[direction % 8];
    const bool diagonal = dx != 0 && dz != 0;
    const bool xFirst = (branchSeed & 1U) == 0U;
    for (int step = 1; step <= length; ++step)
    {
      if (!diagonal)
      {
        x += dx;
        buf.AddVoxel(x, y, z, trunk);
      }
      else if (xFirst)
      {
        x += dx;
        buf.AddVoxel(x, y, z, trunk);
        z += dz;
        buf.AddVoxel(x, y, z, trunk);
      }
      else
      {
        z += dz;
        buf.AddVoxel(x, y, z, trunk);
        x += dx;
        buf.AddVoxel(x, y, z, trunk);
      }
      if (step % 2 == 0 && y + 1 < height)
      {
        ++y;
        buf.AddVoxel(x, y, z, trunk);
      }
    }

    const int leafY = y;
    for (int leafDy = -1; leafDy <= 1; ++leafDy)
    {
      for (int leafDz = -1; leafDz <= 1; ++leafDz)
      {
        for (int leafDx = -1; leafDx <= 1; ++leafDx)
        {
          if (std::abs(leafDx) + std::abs(leafDz) + std::abs(leafDy) <= 2)
          {
            buf.AddVoxel(x + leafDx, leafY + leafDy, z + leafDz, leaves);
          }
        }
      }
    }
  };

  for (int lobe = 0; lobe < profile.CrownLobes; ++lobe)
  {
    const uint32_t lobeHash =
        FeatureHash(base.x + lobe * 17, base.z - lobe * 29,
                    seed + 0x4c4f4245U + static_cast<uint32_t>(lobe * 97));
    const int direction = static_cast<int>((lobe * 3 + lobeHash % 8U) % 8U);
    static constexpr int kLobeDirX[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static constexpr int kLobeDirZ[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    const float offsetScale =
        0.38f + static_cast<float>((lobeHash >> 8U) % 31U) / 100.0f;
    const int centerX = static_cast<int>(std::lround(
        static_cast<float>(kLobeDirX[direction]) * radiusX * offsetScale));
    const int centerZ = static_cast<int>(std::lround(
        static_cast<float>(kLobeDirZ[direction]) * radiusZ * offsetScale));
    const int crownSpan = std::max(1, crownTop - crownBase);
    const int centerY =
        crownBase +
        std::clamp(
            static_cast<int>(
                (static_cast<float>((lobeHash >> 16U) % 100U) / 100.0f) *
                crownSpan),
            0, crownSpan);
    const int lobeRx =
        std::max(1, static_cast<int>(std::lround(radiusX * 0.58f)));
    const int lobeRz =
        std::max(1, static_cast<int>(std::lround(radiusZ * 0.58f)));
    const int lobeRy = std::max(1, crownHeight / 3);
    for (int dy = -lobeRy; dy <= lobeRy; ++dy)
    {
      for (int dz = -lobeRz; dz <= lobeRz; ++dz)
      {
        for (int dx = -lobeRx; dx <= lobeRx; ++dx)
        {
          const float distance =
              static_cast<float>(dx * dx) / static_cast<float>(lobeRx * lobeRx) +
              static_cast<float>(dy * dy) / static_cast<float>(lobeRy * lobeRy) +
              static_cast<float>(dz * dz) / static_cast<float>(lobeRz * lobeRz);
          if (distance > 1.0f + profile.CrownIrregularity * 0.35f)
          {
            continue;
          }
          const uint32_t lobeLeafHash = FeatureHash(
              base.x + centerX + dx, base.z + centerZ + dz,
              seed + static_cast<uint32_t>((centerY + dy) * 7919) +
                  lobe * 313U);
          if (static_cast<float>(lobeLeafHash % 10000U) / 10000.0f <=
              leafDensity)
          {
            buf.AddVoxel(centerX + dx, centerY + dy, centerZ + dz, leaves);
          }
        }
      }
    }
  }

  if (conicalCrown)
  {
    const int tiers = profile.BranchCount;
    for (int tier = 0; tier < tiers; ++tier)
    {
      const uint32_t tierHash =
          FeatureHash(base.x + tier * 13, base.z - tier * 7,
                      seed + 0x4252414eU + static_cast<uint32_t>(tier * 31));
      const float tierT =
          static_cast<float>(tier + 1) / static_cast<float>(tiers + 1);
      const int branchY =
          crownBase +
          static_cast<int>(std::lround(tierT * (crownTop - crownBase)));
      const float taper = 1.0f - tierT * 0.82f;
      const int branchLength = std::max(
          1, static_cast<int>(std::lround(
                 static_cast<float>(std::max(radiusX, radiusZ)) * taper *
                 (0.55f +
                  static_cast<float>((tierHash >> 16U) % 31U) / 100.0f))));
      const int rotation = static_cast<int>((tierHash >> 8U) & 1U);
      for (int arm = 0; arm < 4; ++arm)
      {
        const int direction = (arm * 2 + rotation) % 8;
        addConnectedBranch(direction, branchY, branchLength, tierHash + arm);
      }
    }
  }
  else
  {
    for (int branch = 0; branch < profile.BranchCount; ++branch)
    {
      const uint32_t branchHash = FeatureHash(
          base.x + branch * 13, base.z - branch * 7,
          seed + 0x4252414eU + static_cast<uint32_t>(branch * 31));
      const int direction = static_cast<int>(branchHash % 8U);
      const int branchY =
          height / 2 +
          static_cast<int>((branchHash >> 8U) %
                           static_cast<uint32_t>(std::max(1, height / 3)));
      const int branchLengthMax = std::max({2, radiusX, radiusZ});
      const int branchLengthMin = std::max(1, branchLengthMax / 2);
      const int branchLengthRange = branchLengthMax - branchLengthMin + 1;
      const int length =
          branchLengthMin +
          static_cast<int>((branchHash >> 16U) %
                           static_cast<uint32_t>(branchLengthRange));
      addConnectedBranch(direction, branchY, length, branchHash);
    }
  }
}

void BuildLegacyTreeVoxels(TreeVoxelBuffer &buf, glm::ivec3 base, uint32_t seed,
                           const TreeSpeciesProfile &profile, int height,
                           int radiusX, int radiusZ, int crownHeight,
                           float leafDensity, BlockId trunk, BlockId leaves)
{
  for (int y = 0; y < height; ++y)
  {
    buf.AddVoxel(0, y, 0, trunk);
  }

  if (profile.RootChance > 0.0f)
  {
    const uint32_t rootHash = FeatureHash(base.x, base.z, seed + 0x524f4f54U);
    if (static_cast<float>(rootHash % 10000U) / 10000.0f < profile.RootChance)
    {
      static constexpr int kRootX[4] = {1, 0, -1, 0};
      static constexpr int kRootZ[4] = {0, 1, 0, -1};
      const int rotation = static_cast<int>((rootHash >> 8U) % 4U);
      const int rootLength = 1 + static_cast<int>((rootHash >> 12U) % 2U);
      for (int arm = 0; arm < 4; ++arm)
      {
        if (((rootHash >> (arm + 16U)) & 1U) == 0U)
        {
          continue;
        }
        const int dir = (arm + rotation) % 4;
        for (int distance = 1; distance <= rootLength; ++distance)
        {
          buf.AddVoxel(kRootX[dir] * distance, 0, kRootZ[dir] * distance, trunk);
        }
      }
    }
  }

  const bool conicalCrown = profile.CrownShape == TreeCrownShape::Conical;
  const int crownBase = conicalCrown ? std::max(1, height - crownHeight)
                                     : std::max(1, height - crownHeight / 2);
  const int crownTop = conicalCrown ? std::max(crownBase, height - 1)
                                    : height + std::max(1, crownHeight / 2);
  for (int y = crownBase; y <= crownTop; ++y)
  {
    const float t = static_cast<float>(y - crownBase) /
                    static_cast<float>(std::max(1, crownTop - crownBase));
    float shape = 1.0f;
    switch (profile.CrownShape)
    {
    case TreeCrownShape::Conical:
      shape = 1.0f - t * 0.82f;
      break;
    case TreeCrownShape::Umbrella:
      shape = t < 0.62f ? 0.5f + t * 0.55f : 0.84f - (t - 0.62f) * 0.28f;
      break;
    case TreeCrownShape::Columnar:
      shape = 0.76f + 0.12f * std::sin(t * 3.14159265f);
      break;
    case TreeCrownShape::Round:
    default:
    {
      const float normalized = 2.0f * t - 1.0f;
      shape = std::sqrt(std::max(0.08f, 1.0f - normalized * normalized));
      break;
    }
    }
    const int rx = std::max(1, static_cast<int>(std::lround(radiusX * shape)));
    const int rz = std::max(1, static_cast<int>(std::lround(radiusZ * shape)));
    for (int dz = -rz; dz <= rz; ++dz)
    {
      for (int dx = -rx; dx <= rx; ++dx)
      {
        const float ellipse =
            static_cast<float>(dx * dx) / static_cast<float>(rx * rx) +
            static_cast<float>(dz * dz) / static_cast<float>(rz * rz);
        constexpr float kTau = 6.28318530718f;
        const float angle =
            std::atan2(static_cast<float>(dz), static_cast<float>(dx));
        const int sector = static_cast<int>(
            std::floor((angle + 3.14159265359f) * (16.0f / kTau)));
        const uint32_t contourHash =
            FeatureHash(sector, y - crownBase, seed + 0x43524f57U);
        const float contour =
            (static_cast<float>(contourHash % 2001U) / 1000.0f - 1.0f) *
            profile.CrownIrregularity;
        if (ellipse > 1.0f + contour)
        {
          continue;
        }
        uint32_t leafHash = FeatureHash(
            base.x + dx, base.z + dz, seed + static_cast<uint32_t>(y * 7919));
        leafHash ^= static_cast<uint32_t>(y) * 0x9e3779b9U;
        const float leafRoll =
            static_cast<float>(leafHash % 10000U) / 10000.0f;
        const bool crownTip = y == crownTop && dx == 0 && dz == 0;
        if (!crownTip && leafRoll > leafDensity)
        {
          continue;
        }
        buf.AddVoxel(dx, y, dz, leaves);
      }
    }
  }

  BuildLegacyTreeBranchesAndLobes(buf, base, seed, profile, height, radiusX,
                                  radiusZ, crownHeight, crownBase, crownTop,
                                  leafDensity, conicalCrown, trunk, leaves);
}

} // namespace

bool TryPlaceProceduralTree(WorldGenContext &ctx, glm::ivec3 base,
                            const ObjectFeatureRule &rule, uint32_t seed)
{
  const TreeSpeciesProfile &profile = rule.Tree;
  const BlockId trunk =
      ResolveTreeMaterial(ctx, profile.TrunkBlock, "tree_log");
  const BlockId leaves =
      ResolveTreeMaterial(ctx, profile.LeavesBlock, "tree_leaves");
  if (trunk == BLOCK_AIR || leaves == BLOCK_AIR ||
      !ctx.Registry.HasRenderableTexture(trunk) ||
      !ctx.Registry.HasRenderableTexture(leaves))
  {
    return false;
  }
  if (base.y < ctx.Settings.MinHeight || base.y >= ctx.Settings.MaxHeight ||
      !CanPlacePlantAt(ctx.World, ctx.Registry, base))
  {
    return false;
  }
  if (IsTreeVegetationBlock(ctx.Registry,
                            ctx.World.GetBlock(base - glm::ivec3(0, 1, 0))))
  {
    return false;
  }

  const uint32_t heightHash = FeatureHash(base.x, base.z, seed + 0x31415927U);
  const int heightRange = profile.HeightMax - profile.HeightMin + 1;
  const int height =
      profile.HeightMin +
      static_cast<int>(heightHash % static_cast<uint32_t>(heightRange));
  const int radiusX = std::clamp(
      profile.CrownRadiusX + static_cast<int>((heightHash >> 8U) % 3U) - 1, 1,
      9);
  const int radiusZ = std::clamp(
      profile.CrownRadiusZ + static_cast<int>((heightHash >> 11U) % 3U) - 1, 1,
      9);
  const int crownHeight = std::clamp(
      profile.CrownHeight + static_cast<int>((heightHash >> 14U) % 3U) - 1, 2,
      18);
  const float leafDensity = std::clamp(
      profile.LeafDensity +
          static_cast<float>((heightHash >> 17U) % 13U) / 100.0f - 0.06f,
      0.2f, 1.0f);

  TreeVoxelBuffer buf;
  buf.Trunk = trunk;
  if (ctx.Settings.WorldGenProfileVersion >= 3)
  {
    BuildV3TreeVoxels(buf, base, seed, heightHash, profile, height, radiusX,
                      radiusZ, crownHeight, trunk, leaves);
  }
  else
  {
    BuildLegacyTreeVoxels(buf, base, seed, profile, height, radiusX, radiusZ,
                          crownHeight, leafDensity, trunk, leaves);
  }

  int minY = base.y;
  int maxY = base.y;
  GenerationVector<std::pair<glm::ivec3, BlockId>> accepted;
  accepted.reserve(buf.Voxels.size());
  for (const auto &[relative, block] : buf.Voxels)
  {
    const glm::ivec3 worldPos = base + relative;
    if (worldPos.y < ctx.Settings.MinHeight ||
        worldPos.y >= ctx.Settings.MaxHeight)
    {
      return false;
    }
    const BlockId current = ctx.World.GetBlock(worldPos);
    if (block == trunk && IsTreeVegetationBlock(ctx.Registry, current))
    {
      return false;
    }
    if (!ctx.World.IsAir(worldPos) && current != leaves)
    {
      const bool lateralVoxel = relative.x != 0 || relative.z != 0;
      if (block != trunk || lateralVoxel)
      {
        continue;
      }
      return false;
    }
    accepted.emplace_back(relative, block);
    minY = std::min(minY, worldPos.y);
    maxY = std::max(maxY, worldPos.y);
  }
  UVoxelFeatureSink sink(ctx.World);
  for (const auto &[relative, block] : accepted)
  {
    sink.WriteVoxel(base + relative, block);
  }
  ctx.AccumulateDirtyColumn(minY, maxY + 1);
  return !accepted.empty();
}

} // namespace cutum
