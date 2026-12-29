#include "WorldGen/Stages/WorldGenStages.h"
#include "Blocks/BlockRegistry.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkMutationSnapshot.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"
#include "World/Objects/ObjectUtil.h"
#include "World/Physics/FluidFillPolicy.h"
#include "World/Physics/FluidSpreadSystem.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Sampling/AquiferSampler.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <optional>

namespace cutum
{

namespace
{

std::optional<UAquiferSampler>
MakeAquiferSealSampler(const WorldGenContext &ctx)
{
  const WorldGenPack &pack = ctx.ActivePack();
  if (ctx.Settings.TerrainBackendMode != TerrainBackend::Density3D ||
      !ctx.Settings.EnableCaves ||
      (pack.Pipeline.Loaded && !pack.Pipeline.Aquifers))
  {
    return std::nullopt;
  }
  return UAquiferSampler(ctx.Settings.Seed, ctx.Settings.SeaLevel,
                         ctx.Settings.MaxHeight, pack.Aquifers,
                         ctx.Settings.MinHeight);
}

bool AllowsAquiferWater(const UAquiferSampler *sampler, glm::ivec3 pos,
                        int seaLevel)
{
  if (sampler == nullptr || pos.y >= seaLevel - 1)
  {
    return true;
  }
  return sampler->SampleAt(pos.x, pos.y, pos.z).Fluid == AquiferFluid::Water;
}

int SealUnderElevatedWater(WorldGenContext &ctx, int baseX, int baseZ)
{
  constexpr int kMaxAboveSea = 25;
  const int sea = ctx.Settings.SeaLevel;
  const int top = std::min(ctx.Settings.MaxHeight - 1, sea + kMaxAboveSea);
  const auto *definitions = ctx.Registry.GetDefinitions();
  if (!definitions || ctx.Blocks.Water == BLOCK_AIR)
  {
    return 0;
  }
  const auto &chunks = ctx.World.GetChunkManager();
  std::array<bool, CHUNK_SIZE * CHUNK_SIZE> covered{};
  int filled = 0;
  for (int y = top; y > sea; --y)
  {
    const auto coord = UChunkManager::WorldToChunk({baseX, y, baseZ});
    const UChunk *chunk = chunks.GetChunk(coord);
    if (!chunk)
    {
      covered.fill(false);
      continue;
    }
    const int ly = y - coord.y * CHUNK_SIZE;
    for (int z = 0; z < CHUNK_SIZE; ++z)
    {
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        bool &wet = covered[static_cast<size_t>(z * CHUNK_SIZE + x)];
        const BlockId id = chunk->GetBlockLocal({x, ly, z});
        if (id == ctx.Blocks.Water)
        {
          wet = true;
          continue;
        }
        if (!wet)
        {
          continue;
        }
        const glm::ivec3 pos(baseX + x, y, baseZ + z);
        if (id != BLOCK_AIR && !ctx.Registry.IsFluidPermeable(id))
        {
          wet = false;
          continue;
        }
        if (id != BLOCK_AIR &&
            PackFluidCellState(ctx.World.GetFluidState(pos)) != 0)
        {
          continue;
        }
        UFluidSpreadSystem::ApplyFluidFill(ctx.World, *definitions, pos,
                                           ctx.Blocks.Water,
                                           FluidCellState::Source());
        ++filled;
      }
    }
  }
  if (filled)
  {
    ctx.AccumulateDirtyColumn(sea + 1, top);
  }
  return filled;
}

enum class ElevatedSideScope
{
  Inside,
  Seam,
};

int SealElevatedWaterSides(WorldGenContext &ctx, int baseX, int baseZ,
                           ElevatedSideScope scope)
{
  constexpr int kMaxAboveSea = 25;
  constexpr std::array<glm::ivec3, 4> kSides = {
      glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0), glm::ivec3(0, 0, -1),
      glm::ivec3(0, 0, 1)};
  const int sea = ctx.Settings.SeaLevel;
  const int top = std::min(ctx.Settings.MaxHeight - 1, sea + kMaxAboveSea);
  const auto *definitions = ctx.Registry.GetDefinitions();
  if (!definitions || ctx.Blocks.Water == BLOCK_AIR ||
      ctx.Blocks.Stone == BLOCK_AIR)
  {
    return 0;
  }
  const auto &chunks = ctx.World.GetChunkManager();
  const BlockId pad = ctx.Registry.GetIdByTypeName("lily_pad");
  int sealed = 0;
  for (int y = top; y > sea; --y)
  {
    const auto coord = UChunkManager::WorldToChunk({baseX, y, baseZ});
    const UChunk *chunk = chunks.GetChunk(coord);
    if (!chunk)
    {
      continue;
    }
    const int ly = y - coord.y * CHUNK_SIZE;
    for (int z = 0; z < CHUNK_SIZE; ++z)
    {
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const bool edge =
            x == 0 || z == 0 || x == CHUNK_SIZE - 1 || z == CHUNK_SIZE - 1;
        if ((scope == ElevatedSideScope::Seam && !edge) ||
            chunk->GetBlockLocal({x, ly, z}) != ctx.Blocks.Water)
        {
          continue;
        }
        const glm::ivec3 pos(baseX + x, y, baseZ + z);
        if (!ctx.World.GetFluidState(pos).IsSource())
        {
          continue;
        }
        const bool open = std::any_of(
            kSides.begin(), kSides.end(),
            [&](glm::ivec3 side)
            {
              const int nx = x + side.x;
              const int nz = z + side.z;
              const bool outside =
                  nx < 0 || nz < 0 || nx >= CHUNK_SIZE || nz >= CHUNK_SIZE;
              if (outside != (scope == ElevatedSideScope::Seam))
              {
                return false;
              }
              const glm::ivec3 next = pos + side;
              return PackFluidCellState(ctx.World.GetFluidState(next)) == 0 &&
                     UFluidFillPolicy::CanReceiveFluid(ctx.World, *definitions,
                                                       next);
            });
        if (!open)
        {
          continue;
        }
        ctx.World.SetBlock(pos, ctx.Blocks.Stone);
        ctx.World.SetFluidState(pos, FluidCellState{});
        const glm::ivec3 above = pos + glm::ivec3(0, 1, 0);
        if (pad != BLOCK_AIR && ctx.World.GetBlock(above) == pad)
        {
          ctx.World.SetBlock(above, BLOCK_AIR);
        }
        ++sealed;
      }
    }
  }
  if (sealed)
  {
    ctx.AccumulateDirtyColumn(sea + 1, top);
  }
  return sealed;
}

bool AirTouchesLiquidBlock(const WorldGenContext &ctx, glm::ivec3 pos)
{
  static constexpr std::array<glm::ivec3, 6> kDirs = {
      glm::ivec3(0, 1, 0),  glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
      glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0)};
  for (const glm::ivec3 &offset : kDirs)
  {
    const BlockId id = ctx.World.GetBlock(pos + offset);
    if (id == ctx.Blocks.Water || ctx.Registry.IsLiquid(id))
    {
      return true;
    }
  }
  return false;
}

bool AirTouchesLiquidSideOrAbove(const WorldGenContext &ctx, glm::ivec3 pos)
{
  static constexpr std::array<glm::ivec3, 5> kDirs = {
      glm::ivec3(0, 1, 0), glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
      glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1)};
  for (const glm::ivec3 &offset : kDirs)
  {
    const BlockId id = ctx.World.GetBlock(pos + offset);
    if (id != BLOCK_AIR && ctx.Registry.IsLiquid(id))
    {
      return true;
    }
  }
  return false;
}

bool SealShoreAirAdjacencyInChunk(WorldGenContext &ctx, int baseX, int baseZ)
{
  const int sea = ctx.Settings.SeaLevel;
  const int minX = baseX - 1;
  const int maxX = baseX + CHUNK_SIZE;
  const int minZ = baseZ - 1;
  const int maxZ = baseZ + CHUNK_SIZE;
  const BlockId water = ctx.Blocks.Water;
  const std::optional<UAquiferSampler> aquiferSampler =
      MakeAquiferSealSampler(ctx);
  const bool elevated =
      SealUnderElevatedWater(ctx, baseX, baseZ) +
          SealElevatedWaterSides(ctx, baseX, baseZ, ElevatedSideScope::Seam) >
      0;
  const auto ground = UChunkManager::WorldToChunk({baseX, 0, baseZ});
  const auto &chunks = ctx.World.GetChunkManager();
  std::array<std::optional<bool>, 9> admitted{};
  std::array<bool, 9> inspect{};
  std::optional<int> residentCy;
  bool any = false;
  for (int pass = 0; pass < 2; ++pass)
  {
    bool changed = false;
    for (int y = ctx.Settings.MinHeight; y <= sea; ++y)
    {
      const int cy = UChunkManager::WorldToChunk({baseX, y, baseZ}).y;
      if (residentCy != cy)
      {
        for (int dx = -1; dx <= 1; ++dx)
        {
          for (int dz = -1; dz <= 1; ++dz)
          {
            const glm::ivec3 target(ground.x + dx, cy, ground.z + dz);
            const size_t slot = static_cast<size_t>((dx + 1) * 3 + dz + 1);
            if (!chunks.HasChunk(target))
            {
              inspect[slot] = false;
              TraceChunkResidency("shore_air_absent_band", target, ground, 0,
                                  &chunks);
              continue;
            }
            if (!admitted[slot].has_value())
            {
              admitted[slot] = ctx.World.AdmitsTerrainColumnWrite(target);
            }
            inspect[slot] =
                *admitted[slot] || TraceChunkResidencyEnabled(target);
          }
        }
        residentCy = cy;
      }
      for (int x = minX; x <= maxX; ++x)
      {
        const int xSlot = x < baseX ? 0 : (x > baseX + CHUNK_SIZE - 1 ? 2 : 1);
        for (int z = minZ; z <= maxZ; ++z)
        {
          const int zSlot =
              z < baseZ ? 0 : (z > baseZ + CHUNK_SIZE - 1 ? 2 : 1);
          const size_t slot = static_cast<size_t>(xSlot * 3 + zSlot);
          if (!inspect[slot])
          {
            continue;
          }
          const glm::ivec3 pos(x, y, z);
          if (ctx.World.GetBlock(pos) != BLOCK_AIR)
          {
            continue;
          }
          const bool wet = AllowsAquiferWater(
              aquiferSampler ? &*aquiferSampler : nullptr, pos, sea);
          if (wet ? !AirTouchesLiquidBlock(ctx, pos)
                  : (ctx.Blocks.Stone == BLOCK_AIR ||
                     !AirTouchesLiquidSideOrAbove(ctx, pos)))
          {
            continue;
          }
          if (!*admitted[slot])
          {
            TraceChunkResidency(
                wet ? "shore_water_blocked" : "shore_barrier_blocked",
                UChunkManager::WorldToChunk(pos), pos, 0, &chunks);
            inspect[slot] = false;
            continue;
          }
          if (!wet)
          {
            ctx.World.SetBlock(pos, ctx.Blocks.Stone);
            ctx.World.SetFluidState(pos, FluidCellState{});
          }
          else
          {
            ctx.World.SetBlock(pos, water);
            ctx.World.SetFluidState(
                pos, FluidCellState::Source().WithKind(FluidKind::Water));
          }
          changed = true;
          any = true;
        }
      }
    }
    if (!changed)
    {
      break;
    }
  }
  if (any)
  {
    ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, sea);
  }
  return any || elevated;
}

bool IsWaterColumnSlotBlock(const WorldGenContext &ctx,
                            UBlockRegistry &registry, BlockId id, int y,
                            int floorY)
{
  if (id == BLOCK_AIR)
  {
    return true;
  }
  if (id == ctx.Blocks.Water || registry.IsLiquid(id))
  {
    return true;
  }
  if (registry.IsFluidPermeable(id))
  {
    return true;
  }
  return y > floorY && id == ctx.Blocks.Dirt;
}

int FindWaterColumnFloorY(const WorldGenContext &ctx, int x, int z, int sea,
                          FluidPermeableSealStats *stats)
{
  for (int y = sea - 1; y >= ctx.Settings.MinHeight; --y)
  {
    if (stats)
    {
      ++stats->floorGroundChecks;
    }
    const glm::ivec3 ground(x, y, z);
    if (!IsSolidPlantGround(ctx.World, ctx.Registry, ground))
    {
      continue;
    }
    for (int wy = y + 1; wy <= sea; ++wy)
    {
      if (stats)
      {
        ++stats->floorSlotChecks;
      }
      const BlockId aboveId = ctx.World.GetBlock(glm::ivec3(x, wy, z));
      if (!IsWaterColumnSlotBlock(ctx, ctx.Registry, aboveId, wy, y))
      {
        return ctx.Settings.MinHeight - 1;
      }
    }
    return y;
  }
  return ctx.Settings.MinHeight - 1;
}

bool RestoreWaterColumnCell(WorldGenContext &ctx, glm::ivec3 pos, int floorY,
                            int sea)
{
  const BlockId water = ctx.Blocks.Water;
  const BlockId id = ctx.World.GetBlock(pos);
  if (id == water)
  {
    if (PackFluidCellState(ctx.World.GetFluidState(pos)) == 0)
    {
      ctx.World.SetFluidState(
          pos, FluidCellState::Source().WithKind(FluidKind::Water));
      return true;
    }
    return false;
  }
  if (ctx.Registry.IsFluidPermeable(id))
  {
    if (pos.y <= sea && ctx.Registry.GetTypeNameById(id) == "lily_pad")
    {
      ctx.World.SetBlock(pos, water);
      ctx.World.SetFluidState(
          pos, FluidCellState::Source().WithKind(FluidKind::Water));
      return true;
    }
    if (PackFluidCellState(ctx.World.GetFluidState(pos)) != 0)
    {
      return false;
    }
    ctx.World.SetFluidState(
        pos, FluidCellState::Flowing(1).WithKind(FluidKind::Water));
    return true;
  }
  if (pos.y <= floorY || pos.y > sea)
  {
    return false;
  }
  if (id == BLOCK_AIR || id == ctx.Blocks.Dirt ||
      ctx.Registry.BlocksMovement(id))
  {
    ctx.World.SetBlock(pos, water);
    ctx.World.SetFluidState(
        pos, FluidCellState::Source().WithKind(FluidKind::Water));
    return true;
  }
  return false;
}

bool WaterlogCoastalPermeableStack(WorldGenContext &ctx, int x, int z,
                                   int floorY, int sea,
                                   FluidPermeableSealStats *stats)
{
  if (floorY < ctx.Settings.MinHeight || floorY >= sea)
  {
    return false;
  }
  const int maxY = std::min(ctx.Settings.MaxHeight - 1, sea);
  bool changed = false;
  for (int y = floorY + 1; y <= maxY; ++y)
  {
    if (stats)
    {
      ++stats->waterlogCells;
    }
    const glm::ivec3 pos(x, y, z);
    const BlockId id = ctx.World.GetBlock(pos);
    if (id == BLOCK_AIR)
    {
      break;
    }
    if (ctx.Registry.IsLiquid(id))
    {
      continue;
    }
    if (!ctx.Registry.IsFluidPermeable(id))
    {
      break;
    }
    if (PackFluidCellState(ctx.World.GetFluidState(pos)) != 0)
    {
      continue;
    }
    ctx.World.SetFluidState(
        pos, FluidCellState::Flowing(1).WithKind(FluidKind::Water));
    changed = true;
  }
  return changed;
}

bool RestoreWaterColumnAt(WorldGenContext &ctx, int x, int z, int sea,
                          FluidPermeableSealStats *stats)
{
  const auto floorStart = std::chrono::steady_clock::now();
  const int floorY = FindWaterColumnFloorY(ctx, x, z, sea, stats);
  if (stats)
  {
    stats->floorScanMs += std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - floorStart)
                              .count();
  }
  if (floorY < ctx.Settings.MinHeight || floorY >= sea)
  {
    return false;
  }
  const auto restoreStart = std::chrono::steady_clock::now();
  bool changed = false;
  for (int y = floorY + 1; y <= sea; ++y)
  {
    if (stats)
    {
      ++stats->restoreCells;
    }
    if (RestoreWaterColumnCell(ctx, glm::ivec3(x, y, z), floorY, sea))
    {
      changed = true;
    }
  }
  if (stats)
  {
    stats->restoreMs += std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - restoreStart)
                            .count();
  }
  const auto waterlogStart = std::chrono::steady_clock::now();
  if (WaterlogCoastalPermeableStack(ctx, x, z, floorY, sea, stats))
  {
    changed = true;
  }
  if (stats)
  {
    stats->waterlogMs += std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - waterlogStart)
                             .count();
  }
  return changed;
}

bool TrimWaterSurfaceSpikesInChunk(WorldGenContext &ctx, int baseX, int baseZ)
{
  const BlockId water = ctx.Blocks.Water;
  const int topY =
      std::min(ctx.Settings.MaxHeight - 1, ctx.Settings.SeaLevel + 1);
  static constexpr glm::ivec3 kHoriz[4] = {
      {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
  bool changed = false;
  for (int lz = 0; lz < CHUNK_SIZE; ++lz)
  {
    for (int lx = 0; lx < CHUNK_SIZE; ++lx)
    {
      const int x = baseX + lx;
      const int z = baseZ + lz;
      int surfaceY = ctx.Settings.MinHeight - 1;
      for (int y = topY; y >= ctx.Settings.MinHeight; --y)
      {
        const BlockId id = ctx.World.GetBlock(glm::ivec3(x, y, z));
        if (id == BLOCK_AIR)
        {
          continue;
        }
        if (id == water)
        {
          surfaceY = y;
        }
        break;
      }
      if (surfaceY < ctx.Settings.MinHeight)
      {
        continue;
      }
      const glm::ivec3 pos(x, surfaceY, z);
      if (PackFluidCellState(ctx.World.GetFluidState(pos)) == 0 ||
          !ctx.World.IsAir(pos + glm::ivec3(0, 1, 0)))
      {
        continue;
      }
      int lowerNeighbours = 0;
      int overtoppedBanks = 0;
      for (const glm::ivec3 &offset : kHoriz)
      {
        const glm::ivec3 n = pos + offset;
        if (!ctx.World.IsAir(n))
        {
          continue;
        }
        const BlockId belowN = ctx.World.GetBlock(n - glm::ivec3(0, 1, 0));
        if (belowN == water)
        {
          ++lowerNeighbours;
        }
        else if (belowN != BLOCK_AIR && !ctx.Registry.IsLiquid(belowN) &&
                 ctx.Registry.BlocksMovement(belowN))
        {
          ++overtoppedBanks;
        }
      }
      if (lowerNeighbours >= 3 ||
          (overtoppedBanks >= 1 && surfaceY <= ctx.Settings.SeaLevel - 2))
      {
        ctx.World.SetBlock(pos, BLOCK_AIR);
        ctx.World.SetFluidState(pos, FluidCellState{});
        changed = true;
      }
    }
  }
  if (changed)
  {
    ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, topY);
  }
  return changed;
}

bool RemoveSubmergedFloatingDecorInChunk(WorldGenContext &ctx, int baseX,
                                         int baseZ)
{
  const BlockId water = ctx.Blocks.Water;
  const BlockId pad = ctx.Registry.GetIdByTypeName("lily_pad");
  if (pad == BLOCK_AIR || water == BLOCK_AIR)
  {
    return false;
  }
  const int topY =
      std::min(ctx.Settings.MaxHeight - 1, ctx.Settings.SeaLevel + 2);
  bool changed = false;
  for (int lz = -1; lz <= CHUNK_SIZE; ++lz)
  {
    for (int lx = -1; lx <= CHUNK_SIZE; ++lx)
    {
      const int x = baseX + lx;
      const int z = baseZ + lz;
      for (int y = topY; y >= ctx.Settings.MinHeight; --y)
      {
        const glm::ivec3 pos(x, y, z);
        const BlockId id = ctx.World.GetBlock(pos);
        if (id == pad)
        {
          if (!ctx.World.AdmitsTerrainColumnWrite(
                  UChunkManager::WorldToChunk(pos)))
          {
            break;
          }
          if (!ctx.Registry.IsLiquid(
                  ctx.World.GetBlock(pos - glm::ivec3(0, 1, 0))))
          {
            ctx.World.SetBlock(pos, BLOCK_AIR);
            ctx.World.SetFluidState(pos, FluidCellState{});
            changed = true;
            continue;
          }
          if (ctx.Registry.IsLiquid(
                  ctx.World.GetBlock(pos + glm::ivec3(0, 1, 0))))
          {
            ctx.World.SetBlock(pos, water);
            ctx.World.SetFluidState(
                pos, FluidCellState::Source().WithKind(FluidKind::Water));
            changed = true;
          }
          continue;
        }
        if (id != BLOCK_AIR && id != water)
        {
          break;
        }
      }
    }
  }
  if (changed)
  {
    ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, topY);
  }
  return changed;
}

} // namespace

bool SealFluidPocketsInChunk(WorldGenContext &ctx, int base_x, int base_z,
                             int *out_voxels_filled, int max_passes)
{
  if (!ctx.Settings.FillWater || ctx.Blocks.Water == BLOCK_AIR)
  {
    return false;
  }
  const int sea = ctx.Settings.SeaLevel;
  const UBlockDefinitionStorage *definitions = ctx.Registry.GetDefinitions();
  if (definitions == nullptr)
  {
    return false;
  }

  FluidFloodOptions options;
  options.fluid_id = ctx.Blocks.Water;
  options.source_for_air = true;
  options.max_passes = max_passes > 0 ? max_passes : 16;
  const std::optional<UAquiferSampler> aquiferSampler =
      MakeAquiferSealSampler(ctx);
  if (aquiferSampler)
  {
    options.allow_air_fill = [&aquiferSampler, sea](glm::ivec3 pos)
    { return AllowsAquiferWater(&*aquiferSampler, pos, sea); };
  }
  const int elevated =
      SealUnderElevatedWater(ctx, base_x, base_z) +
      SealElevatedWaterSides(ctx, base_x, base_z, ElevatedSideScope::Inside);
  const int filled = UFluidSpreadSystem::FloodWetPocketsInBox(
      ctx.World, *definitions,
      glm::ivec3(base_x, ctx.Settings.MinHeight, base_z),
      glm::ivec3(base_x + CHUNK_SIZE - 1, sea, base_z + CHUNK_SIZE - 1),
      options);
  if (out_voxels_filled)
  {
    *out_voxels_filled = filled + elevated;
  }
  if (filled > 0)
  {
    ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, sea);
  }
  return filled > 0 || elevated > 0;
}

bool SealFluidPermeableDecorInChunk(WorldGenContext &ctx, int base_x,
                                    int base_z, int *out_columns_changed,
                                    FluidPermeableSealStats *out_stats)
{
  if (!ctx.Settings.FillWater || ctx.Blocks.Water == BLOCK_AIR)
  {
    return false;
  }
  FluidPermeableSealStats stats;
  const int sea = ctx.Settings.SeaLevel;
  bool anyFilled = false;
  int columnsChanged = 0;
  for (int lz = 0; lz < CHUNK_SIZE; ++lz)
  {
    for (int lx = 0; lx < CHUNK_SIZE; ++lx)
    {
      if (RestoreWaterColumnAt(ctx, base_x + lx, base_z + lz, sea,
                               out_stats ? &stats : nullptr))
      {
        anyFilled = true;
        ++columnsChanged;
      }
    }
  }
  if (out_stats)
  {
    *out_stats = stats;
  }
  if (out_columns_changed)
  {
    *out_columns_changed = columnsChanged;
  }
  if (anyFilled)
  {
    ctx.AccumulateDirtyColumn(ctx.Settings.MinHeight, sea + 8);
  }
  return anyFilled;
}

bool SealFluidShoreOnChunkCommitted(UBlockWorld &world,
                                    UBlockRegistry &registry,
                                    const ProceduralSettings &settings,
                                    const std::string &worldgen_owner_pack_id,
                                    glm::ivec3 chunk_coord,
                                    bool include_shore_air,
                                    std::vector<glm::ivec3> *changed_chunks)
{
  if (!settings.FillWater || !world.AdmitsTerrainColumnWrite(chunk_coord))
  {
    return false;
  }
  WorldGenContext ctx(world, registry, settings);
  ctx.WorldgenOwnerPackId = worldgen_owner_pack_id;
  ctx.ResolveBlockIds();
  if (ctx.Blocks.Water == BLOCK_AIR)
  {
    return false;
  }
  const int baseX = chunk_coord.x * CHUNK_SIZE;
  const int baseZ = chunk_coord.z * CHUNK_SIZE;
  std::optional<ChunkMutationSnapshot> mutations;
  if (changed_chunks)
  {
    mutations.emplace(
        world,
        glm::ivec3(chunk_coord.x - 1,
                   settings.GetVerticalProfile().MinChunkY(CHUNK_SIZE),
                   chunk_coord.z - 1),
        glm::ivec3(chunk_coord.x + 1,
                   settings.GetVerticalProfile().MaxChunkY(CHUNK_SIZE),
                   chunk_coord.z + 1));
  }
  const bool sealed = SealFluidPocketsInChunk(ctx, baseX, baseZ, nullptr, 8);
  const bool permeable = SealFluidPermeableDecorInChunk(ctx, baseX, baseZ);
  const bool sealedAfterPermeable =
      permeable ? SealFluidPocketsInChunk(ctx, baseX, baseZ, nullptr, 8)
                : false;
  bool shoreAir = false;
  if (include_shore_air)
  {
    shoreAir = SealShoreAirAdjacencyInChunk(ctx, baseX, baseZ);
  }
  const bool trimmed = TrimWaterSurfaceSpikesInChunk(ctx, baseX, baseZ);
  const bool padsFixed = RemoveSubmergedFloatingDecorInChunk(ctx, baseX, baseZ);
  if (mutations)
  {
    mutations->AppendChanged(world, *changed_chunks);
  }
  return sealed || permeable || sealedAfterPermeable || shoreAir || trimmed ||
         padsFixed;
}

bool SealFluidShoreAirOnChunkCommitted(
    UBlockWorld &world, UBlockRegistry &registry,
    const ProceduralSettings &settings,
    const std::string &worldgen_owner_pack_id, glm::ivec3 chunk_coord,
    std::vector<glm::ivec3> *changed_chunks)
{
  if (!settings.FillWater || !world.AdmitsTerrainColumnWrite(chunk_coord))
  {
    return false;
  }
  WorldGenContext ctx(world, registry, settings);
  ctx.WorldgenOwnerPackId = worldgen_owner_pack_id;
  ctx.ResolveBlockIds();
  if (ctx.Blocks.Water == BLOCK_AIR)
  {
    return false;
  }
  const int baseX = chunk_coord.x * CHUNK_SIZE;
  const int baseZ = chunk_coord.z * CHUNK_SIZE;
  std::optional<ChunkMutationSnapshot> mutations;
  if (changed_chunks)
  {
    mutations.emplace(
        world,
        glm::ivec3(chunk_coord.x - 1,
                   settings.GetVerticalProfile().MinChunkY(CHUNK_SIZE),
                   chunk_coord.z - 1),
        glm::ivec3(chunk_coord.x + 1,
                   settings.GetVerticalProfile().MaxChunkY(CHUNK_SIZE),
                   chunk_coord.z + 1));
  }
  const bool changed = SealShoreAirAdjacencyInChunk(ctx, baseX, baseZ);
  if (mutations)
  {
    mutations->AppendChanged(world, *changed_chunks);
  }
  return changed;
}

} // namespace cutum
