#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include "WorldGen/Pipelines/ComposableWorldGenerator.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Core/WorldGenStageMask.h"
#include "WorldGen/Features/BuiltinWorldGenFeatures.h"
#include "WorldGen/Features/CaveCarver.h"
#include "WorldGen/Features/LakeCarver.h"
#include "WorldGen/Features/OreVeinPlacer.h"
#include "WorldGen/Features/ObjectFeaturePlacer.h"
#include "WorldGen/Features/RavineCarver.h"
#include "WorldGen/Features/ValleyCarver.h"
#include "WorldGen/Stages/WorldGenStages.h"
#include "WorldGen/Sampling/DensityFieldSampler.h"
#include <array>
#include <chrono>

namespace cutum
{

void RunTerrainStage(UComposableWorldGenerator &generator,
                     const ColumnSampleContext &sample, int world_x,
                     int world_z)
{
  const ColumnLayerRule rule =
      generator.BuildTerrainRuleFromSample(world_x, world_z, sample);
  if (generator.GetConfig().TerrainMode == ComposableTerrainMode::Density3D)
  {
    if (const UDensityFieldSampler *density_sampler =
            generator.GetDensitySampler())
    {
      FillTerrainColumnFromDensity(generator.GetContext(), world_x, world_z,
                                 sample.SurfaceY, sample.RawSurfaceY, rule,
                                 *density_sampler,
                                 generator.GetAquiferSampler());
      return;
    }
  }
  FillTerrainColumn(generator.GetContext(), world_x, world_z, sample.SurfaceY,
                    rule);
}

namespace
{

struct PostTerrainState
{
  bool placed_tree{false};
};

using PostTerrainStageFn = void (*)(UComposableWorldGenerator &,
                                    const ColumnSampleContext &, int, int,
                                    PostTerrainState &);

void RunGeologyStage(UComposableWorldGenerator &generator,
                     const ColumnSampleContext &sample, int world_x,
                     int world_z, PostTerrainState &)
{
  WorldGenContext &ctx = generator.GetContext();
  ApplyGeologyColumn(ctx, world_x, world_z, sample.SurfaceY,
                     ctx.Settings.Seed);
}

void RunRavinesStage(UComposableWorldGenerator &generator,
                     const ColumnSampleContext &sample, int world_x,
                     int world_z, PostTerrainState &)
{
  WorldGenContext &ctx = generator.GetContext();
  const RavineSurfaceYCallback get_surface_y =
      [&generator](int hx, int hz) { return generator.SurfaceYAt(hx, hz); };
  CarveColumnRavines(ctx, world_x, world_z, sample.SurfaceY, ctx.Settings.Seed,
                     ctx.Settings.Ravines, ctx.Settings.SeaLevel,
                     get_surface_y);
}

void RunValleysStage(UComposableWorldGenerator &generator,
                     const ColumnSampleContext &sample, int world_x,
                     int world_z, PostTerrainState &)
{
  WorldGenContext &ctx = generator.GetContext();
  const ValleyParams params = BuildValleyParams(
      ctx.ActivePack().Valleys, ctx.Settings.WorldGenProfileVersion);
  const ValleySurfaceYCallback get_surface_y =
      [&generator](int hx, int hz) { return generator.SurfaceYAt(hx, hz); };
  CarveColumnValleys(ctx, world_x, world_z, sample.SurfaceY, ctx.Settings.Seed,
                     params, ctx.Settings.SeaLevel,
                     ctx.Settings.Tuning.riverWidth, get_surface_y);
}

void RunLakesStage(UComposableWorldGenerator &generator,
                   const ColumnSampleContext &sample, int world_x, int world_z,
                   PostTerrainState &)
{
  WorldGenContext &ctx = generator.GetContext();
  LakeParams params;
  const PackLakesConfig &pack = ctx.ActivePack().Lakes;
  if (pack.Loaded)
  {
    params.enabled = pack.Enabled;
    params.cellSize = pack.CellSize;
    params.chancePerCell = pack.ChancePerCell;
    params.radiusMin = pack.RadiusMin;
    params.radiusMax = pack.RadiusMax;
    params.minElevationAboveSea = pack.MinElevationAboveSea;
    params.maxElevationAboveSea = pack.MaxElevationAboveSea;
    params.maxExcavationDepth = pack.MaxExcavationDepth;
    params.basinDepthMin = pack.BasinDepthMin;
    params.basinDepthMax = pack.BasinDepthMax;
    params.minContinentalness = pack.MinContinentalness;
    params.maxContinentalness = pack.MaxContinentalness;
    params.minMoisture = pack.MinMoisture;
    params.maxTemperature = pack.MaxTemperature;
  }
  const LakeSurfaceYCallback get_surface_y = [&generator](int hx, int hz)
  { return generator.LakeCenterSurfaceYAt(hx, hz); };
  CarveLakeColumn(ctx, world_x, world_z, sample.SurfaceY, ctx.Settings.Seed,
                  params, ctx.Settings.SeaLevel, get_surface_y);
}

void RunCavesStage(UComposableWorldGenerator &generator,
                   const ColumnSampleContext &sample, int world_x, int world_z,
                   PostTerrainState &)
{
  WorldGenContext &ctx = generator.GetContext();
  CarveColumnCaves(ctx, world_x, world_z, sample.SurfaceY, ctx.Settings.Seed,
                   ctx.Settings.Caves);
}

void RunFluidsStage(UComposableWorldGenerator &generator,
                    const ColumnSampleContext &sample, int world_x, int world_z,
                    PostTerrainState &)
{
  FillFluidColumn(generator.GetContext(), world_x, world_z, sample.SurfaceY);
}

void RunAquifersStage(UComposableWorldGenerator &generator,
                      const ColumnSampleContext &sample, int world_x,
                      int world_z, PostTerrainState &)
{
  const UAquiferSampler *sampler = generator.GetAquiferSampler();
  if (sampler != nullptr)
  {
    WorldGenContext &ctx = generator.GetContext();
    FillAquiferColumn(ctx, world_x, world_z, sample.SurfaceY, *sampler);
  }
}

void RunCaveFeaturesStage(UComposableWorldGenerator &generator,
                          const ColumnSampleContext &sample, int world_x,
                          int world_z, PostTerrainState &)
{
  const auto biome_at_3d = [&generator](int x, int y, int z, int surface_y)
  { return generator.BiomeAt3D(x, y, z, surface_y); };
  const auto biome_key_at_3d = [&generator](int x, int y, int z, int surface_y)
  { return generator.BiomeKeyRefAt3D(x, y, z, surface_y); };
  TryPlaceCaveFeaturesRef(generator.GetContext(), world_x, world_z,
                       sample.SurfaceY, biome_at_3d, biome_key_at_3d);
}

void RunOresStage(UComposableWorldGenerator &generator,
                  const ColumnSampleContext &sample, int world_x, int world_z,
                  PostTerrainState &)
{
  WorldGenContext &ctx = generator.GetContext();
  FillOreVeins(ctx, world_x, world_z, sample.SurfaceY, ctx.Settings.Seed,
               ctx.Settings.Tuning.oreDensity);
}

void RunVegetationStage(UComposableWorldGenerator &generator,
                        const ColumnSampleContext &sample, int world_x,
                        int world_z, PostTerrainState &state)
{
  state.placed_tree = TryPlaceVegetationFeatures(
      generator.GetContext(), world_x, world_z, sample.SurfaceY,
      sample.SurfaceBiome, sample.SurfaceBiomeKey);
}

void RunGroundCoverStage(UComposableWorldGenerator &generator,
                         const ColumnSampleContext &sample, int world_x,
                         int world_z, PostTerrainState &state)
{
  TryPlaceGroundCoverFeatures(generator.GetContext(), world_x, world_z,
                              sample.SurfaceY, sample.SurfaceBiome,
                              state.placed_tree, sample.SurfaceBiomeKey);
}

void RunDecorationStage(UComposableWorldGenerator &generator,
                        const ColumnSampleContext &sample, int world_x,
                        int world_z, PostTerrainState &)
{
  TryPlaceDecorationFeatures(generator.GetContext(), world_x, world_z,
                             sample.SurfaceY, sample.SurfaceBiome,
                             sample.SurfaceBiomeKey);
}

void RunStructuresStage(UComposableWorldGenerator &generator,
                        const ColumnSampleContext &sample, int world_x,
                        int world_z, PostTerrainState &)
{
  TryPlaceStructureFeatures(generator.GetContext(), world_x, world_z,
                            sample.SurfaceY, sample.SurfaceBiome,
                            sample.SurfaceBiomeKey);
}

void RunBuiltinStage(UComposableWorldGenerator &generator,
                     const ColumnSampleContext &sample, int world_x, int world_z,
                     PostTerrainState &, WorldGenStageId stage_id)
{
  if (const IUBuiltinWorldGenFeature *feature =
          BuiltinWorldGenFeatureFor(stage_id))
  {
    feature->TryPlace(generator.GetContext(), sample, world_x, world_z);
  }
}

constexpr std::array<PostTerrainStageFn, WorldGenStageIdCount> BuildStageFnTable()
{
  std::array<PostTerrainStageFn, WorldGenStageIdCount> table{};
  table[static_cast<size_t>(WorldGenStageId::Geology)] = RunGeologyStage;
  table[static_cast<size_t>(WorldGenStageId::Ravines)] = RunRavinesStage;
  table[static_cast<size_t>(WorldGenStageId::Valleys)] = RunValleysStage;
  table[static_cast<size_t>(WorldGenStageId::Lakes)] = RunLakesStage;
  table[static_cast<size_t>(WorldGenStageId::Caves)] = RunCavesStage;
  table[static_cast<size_t>(WorldGenStageId::Aquifers)] = RunAquifersStage;
  table[static_cast<size_t>(WorldGenStageId::CaveFeatures)] =
      RunCaveFeaturesStage;
  table[static_cast<size_t>(WorldGenStageId::Fluids)] = RunFluidsStage;
  table[static_cast<size_t>(WorldGenStageId::Ores)] = RunOresStage;
  table[static_cast<size_t>(WorldGenStageId::Vegetation)] = RunVegetationStage;
  table[static_cast<size_t>(WorldGenStageId::GroundCover)] =
      RunGroundCoverStage;
  table[static_cast<size_t>(WorldGenStageId::Decoration)] = RunDecorationStage;
  table[static_cast<size_t>(WorldGenStageId::Structures)] = RunStructuresStage;
  return table;
}

constexpr std::array<PostTerrainStageFn, WorldGenStageIdCount> kStageFnTable =
    BuildStageFnTable();

void RunStage(UComposableWorldGenerator &generator,
              const ColumnSampleContext &sample, int world_x, int world_z,
              PostTerrainState &state, WorldGenStageId stage_id)
{
  if (BuiltinWorldGenFeatureFor(stage_id))
  {
    RunBuiltinStage(generator, sample, world_x, world_z, state, stage_id);
    return;
  }
  const size_t idx = static_cast<size_t>(stage_id);
  if (idx < kStageFnTable.size() && kStageFnTable[idx] != nullptr)
  {
    kStageFnTable[idx](generator, sample, world_x, world_z, state);
  }
}

const std::vector<WorldGenStageId> &
ResolvedStageOrder(const WorldGenPack *pack = nullptr)
{
  const WorldGenPackPipeline &pipeline =
      pack ? pack->Pipeline : UWorldGenPack::Get().Pipeline;
  if (pipeline.Loaded && !pipeline.StageOrder.empty())
  {
    return pipeline.StageOrder;
  }
  static const std::vector<WorldGenStageId> kDefault =
      DefaultPostTerrainStageOrder();
  return kDefault;
}

} // namespace

uint32_t WorldGenStageSkipBit(WorldGenStageId id)
{
  return 1u << static_cast<uint32_t>(id);
}

template<class Input> static std::optional<WorldGenWriteExtents>
ReadWorldGenWriteExtents(const Input &ctx,const ComposableWorldGenConfig &config,const WorldGenStageMask &mask)
{
  const auto mode = config.TerrainMode;
  if (mode == ComposableTerrainMode::Flat || mode == ComposableTerrainMode::LegacyHash)
    return WorldGenWriteExtents{};

  const auto &settings = ctx.Settings;
  WorldGenWriteExtent common;
  int ravine_reach = 0;
  for (const auto stage : ResolvedStageOrder())
  {
    if (!mask.IsEnabled(stage))
      continue;
    std::optional<ObjectFeaturePool> pool;
    switch (stage)
    {
    case WorldGenStageId::Ravines:
      ravine_reach = MaxRavineColumnWriteReach(settings.Ravines, settings.WorldGenProfileVersion);
      break;
    case WorldGenStageId::Vegetation:
      if (settings.EnableTrees)
        pool = ObjectFeaturePool::Vegetation;
      break;
    case WorldGenStageId::GroundCover:
      if (settings.EnableGroundCover)
        pool = ObjectFeaturePool::GroundCover;
      break;
    case WorldGenStageId::Decoration:
      if (settings.EnableDecoration)
        pool = ObjectFeaturePool::Decoration;
      break;
    case WorldGenStageId::Structures:
      if (settings.EnableStructures)
        pool = ObjectFeaturePool::Structures;
      break;
    case WorldGenStageId::LavaPools:
      if (settings.FillLava)
        common.IncludeRadius(1, 1);
      break;
    case WorldGenStageId::FirePatch:
      if (settings.FillFire)
        common.Include(GetPrefabWriteExtent(ctx, "fire_patch"));
      break;
    case WorldGenStageId::CaveFeatures:
      if (settings.EnableCaves && !CaveFeaturesWriteWithinTerrainColumn(ctx))
        return std::nullopt;
      break;
    default:
      // Terrain, valleys, lakes, caves, fluids, aquifers and ores write to
      // the requested XZ. Geology's geode is aligned inside its source chunk.
      break;
    }
    if (pool)
    {
      const auto extent = GetObjectFeatureWriteExtent(ctx, *pool);
      if (!extent)
        return std::nullopt;
      common.Include(*extent);
    }
  }

  // Populate replaces the column ravine stage with a chunk pass. That pass,
  // the chunk valley and mudflow passes, and the seals stay in the owner XZ
  // rectangle. Pruning can only remove existing blocks.
  WorldGenWriteExtents result{common, common};
  result.synchronous_sample.IncludeRadius(ravine_reach, ravine_reach);
  return result;
}

std::optional<WorldGenWriteExtents> GetWorldGenWriteExtents(const UComposableWorldGenerator &generator)
{return ReadWorldGenWriteExtents(generator.GetContext(),generator.GetConfig(),generator.GetStageMask());}
std::optional<WorldGenWriteExtents> GetWorldGenWriteExtents(const WorldGenWriteInputView &input,const ComposableWorldGenConfig &config,const WorldGenStageMask &mask)
{return ReadWorldGenWriteExtents(input,config,mask);}

void RunPostTerrainStagesExcluding(
    UComposableWorldGenerator &generator, const ColumnSampleContext &sample,
    int world_x, int world_z, uint32_t skip_stage_mask,
    std::array<double, WorldGenStageIdCount> *out_stage_ms)
{
  const WorldGenStageMask &mask = generator.GetStageMask();
  const WorldGenPack &pack = generator.GetContext().ActivePack();
  PostTerrainState state;
  for (WorldGenStageId stage_id : ResolvedStageOrder(&pack))
  {
    if ((skip_stage_mask & WorldGenStageSkipBit(stage_id)) != 0)
    {
      continue;
    }
    if (!mask.IsEnabled(stage_id))
    {
      continue;
    }
    if (out_stage_ms)
    {
      const auto start = std::chrono::steady_clock::now();
      RunStage(generator, sample, world_x, world_z, state, stage_id);
      (*out_stage_ms)[static_cast<size_t>(stage_id)] +=
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - start)
              .count();
    }
    else
    {
      RunStage(generator, sample, world_x, world_z, state, stage_id);
    }
  }
}

void RunPostTerrainStages(UComposableWorldGenerator &generator,
                          const ColumnSampleContext &sample, int world_x,
                          int world_z)
{
  RunPostTerrainStagesExcluding(generator, sample, world_x, world_z, 0);
}

} // namespace cutum
