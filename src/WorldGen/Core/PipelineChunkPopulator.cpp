#include "WorldGen/Core/PipelineChunkPopulatorInternal.h"

#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Diagnostics/MemoryAccounting/PopulationAllocatorObserver.h"
#include "Diagnostics/MemoryAccounting/PopulationScratchBudget.h"
#include "Diagnostics/MemoryAccounting/RuntimeSettingsText.h"
#include "Diagnostics/MemoryAccounting/SettingsTextBudget.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Objects/ObjectUtil.h"
#include "WorldGen/Core/BlockWorldColumnWriter.h"
#include "WorldGen/Core/Noise.h"
#include "WorldGen/Core/WorldGenBlockResolver.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Core/WorldGenStageId.h"
#include "WorldGen/Core/WorldGeneratorDescriptor.h"
#include "WorldGen/Features/CaveCarver.h"
#include "WorldGen/Features/ObjectFeaturePlacer.h"
#include "WorldGen/Features/RavineCarver.h"
#include "WorldGen/Features/ValleyCarver.h"
#include "WorldGen/Pipelines/ColumnGenerationService.h"
#include "WorldGen/Pipelines/ComposableWorldGenerator.h"
#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include "WorldGen/Stages/MudflowErosion.h"
#include "WorldGen/Stages/WorldGenStages.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

namespace cutum
{

namespace
{

bool ChunkPassesCaveGate(int chunkWorldX, int chunkWorldZ, uint32_t seed,
                         const CaveParams &params)
{
  if (!params.enableChunkGate)
  {
    return true;
  }
  const float cx = static_cast<float>(chunkWorldX) + CHUNK_SIZE * 0.5f;
  const float cz = static_cast<float>(chunkWorldZ) + CHUNK_SIZE * 0.5f;
  const float gate =
      NormalizedFBM2D(cx * params.scale * 0.25f, cz * params.scale * 0.25f,
                      seed + 3000, 2, 0.5f, 2.0f);
  return gate > params.chunkGateThreshold;
}

void RefreshThreadLocalPipelineContext(UObjectLibrary *prefabs,
                                       const std::string &ownerPackId,
                                       const ProceduralSettings &settings,
                                       const WorldGenContentSnapshot &content,
                                       IUWorldGenPipeline *pipeline)
{
  if (!pipeline)
  {
    return;
  }
  auto *composable = dynamic_cast<UComposableWorldGenerator *>(pipeline);
  if (!composable)
  {
    return;
  }
  WorldGenContext &ctx = composable->GetContext();
  ctx.Objects = prefabs;
  ctx.Pack = content.Pack.get();
  // Replace from a fresh copy: the job reservation covers one snapshot,
  // not an assignment that can retain/grow a previous string allocation.
  ctx.Settings = ProceduralSettings(settings);
  UProceduralWorldGenFactory::ApplyPackDefaults(ctx.Settings);
  ctx.WorldgenOwnerPackId = ownerPackId;
  ctx.ResolveBlockIds();
}

IUWorldGenPipeline *
EnsureThreadLocalPipeline(UBlockRegistry &registry, UObjectLibrary *prefabs,
                          const std::string &ownerPackId,
                          const ProceduralSettings &settings,
                          const WorldGenContentSnapshot &content)
{
  ThreadLocalPipelineState &state = GetThreadLocalPipeline();
  const auto key = MakePipelineSettingsKey(settings);
  if (!state.pipeline || !state.key || *state.key != key ||
      !state.owners.Matches(registry, prefabs, content))
  {
    state.world.Clear();
    // Retire the old reference/context and identity even if creation refuses.
    state.pipeline.reset();
    state.key.reset();
    state.owners = {};
    WorldGenContext ctx{state.world, registry, settings, prefabs};
    ctx.Pack = content.Pack.get();
    ctx.WorldgenOwnerPackId = ownerPackId;
    ctx.ResolveBlockIds();
    state.pipeline = UProceduralWorldGenFactory::Create(std::move(ctx));
    state.key = key;
    state.owners.Assign(registry, prefabs, content);
    ++state.builds;
  }
  else
  {
    state.world.Clear();
    RefreshThreadLocalPipelineContext(prefabs, ownerPackId, settings, content,
                                      state.pipeline.get());
  }
  return state.pipeline.get();
}

double ElapsedMs(std::chrono::steady_clock::time_point start)
{
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now() - start)
      .count();
}

/// RAII: mirror gen-scratch SetBlock/SetFluid into the transfer ChunkBuffer.
struct CaptureBufferScope
{
  UBlockWorld &World;
  CaptureBufferScope(UBlockWorld &world, UChunkBuffer &buffer,
                     glm::ivec3 ownerChunk, const UBlockRegistry &registry,
                     const std::pair<BlockId, int> *treeBlockRanks,
                     size_t treeBlockRankCount)
      : World(world)
  {
    buffer.SetWorldGenOwnerChunk(ownerChunk, registry, treeBlockRanks,
                                 treeBlockRankCount);
    World.SetCaptureBuffer(&buffer);
  }
  ~CaptureBufferScope() { World.SetCaptureBuffer(nullptr); }
  CaptureBufferScope(const CaptureBufferScope &) = delete;
  CaptureBufferScope &operator=(const CaptureBufferScope &) = delete;
};

void FinishPopulationCacheStats(
    UComposableWorldGenerator *composable,
    CoarseHeightCacheStats &coarseCacheStats,
    UDensityFieldSampler::SamplingCacheStats &samplingCacheStats)
{
  if (!composable)
  {
    return;
  }
  if (const UCoarseHeightCache *cache = composable->GetChunkCoarseCache())
  {
    coarseCacheStats = cache->GetStats();
  }
  if (const UDensityFieldSampler *sampler = composable->GetDensitySampler())
  {
    samplingCacheStats = sampler->GetSamplingCacheStats();
  }
}

using ChunkSampleGrid =
    std::array<std::array<ColumnSampleContext, CHUNK_SIZE>, CHUNK_SIZE>;
using ChunkSampleValidGrid =
    std::array<std::array<bool, CHUNK_SIZE>, CHUNK_SIZE>;

void RunChunkCarveAndPostStages(
    UComposableWorldGenerator &composable, UBlockWorld &genWorld,
    UBlockRegistry &registry, const ChunkPopulateRequest &request,
    const ProceduralSettings &settings, int baseX, int baseZ, bool auditSeal,
    const ChunkSampleGrid &samples, const ChunkSampleValidGrid &sampleValid,
    ChunkPopulateTiming &timing, bool &cancelled)
{
  const ComposableTerrainMode terrainMode = composable.GetConfig().TerrainMode;
  if (terrainMode == ComposableTerrainMode::Flat ||
      terrainMode == ComposableTerrainMode::LegacyHash)
  {
    return;
  }

  const auto isCancelled = [&]() -> bool
  { return request.shouldCancel && request.shouldCancel(); };

  WorldGenContext &ctx = composable.GetContext();
  const RavineSurfaceYCallback getSurfaceY =
      [&composable, baseX, baseZ, &samples, &sampleValid](int hx, int hz)
  {
    const int lx = hx - baseX;
    const int lz = hz - baseZ;
    if (lx >= 0 && lx < CHUNK_SIZE && lz >= 0 && lz < CHUNK_SIZE &&
        sampleValid[lz][lx])
    {
      return samples[lz][lx].SurfaceY;
    }
    return composable.SurfaceYAt(hx, hz);
  };

  const auto carveStart = std::chrono::steady_clock::now();
  if (settings.Tuning.useAnalyticValleys && !isCancelled())
  {
    const ValleyParams valleyParams = BuildValleyParams(
        ctx.ActivePack().Valleys, settings.WorldGenProfileVersion);
    CarveChunkValleys(ctx, baseX, baseZ, settings.Seed, valleyParams,
                      settings.SeaLevel, settings.Tuning.riverWidth,
                      getSurfaceY);
  }
  if (composable.GetStageMask().IsEnabled(WorldGenStageId::Ravines) &&
      !isCancelled())
  {
    CarveChunkRavines(ctx, baseX, baseZ, settings.Seed, settings.Ravines,
                      settings.SeaLevel, getSurfaceY);
  }
  timing.carveMs = ElapsedMs(carveStart);

  // Mudflow runs BEFORE post-terrain stages so vegetation roots on the
  // post-erosion surface instead of being undercut onto air.
  if (settings.Tuning.useMudflowErosion && !isCancelled())
  {
    const auto stageStart = auditSeal ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point{};
    int moved = 0;
    ApplyMudflowToChunk(ctx, baseX, baseZ, 2, &moved);
    timing.mudflowColumns += CHUNK_SIZE * CHUNK_SIZE;
    timing.mudflowVoxelsMoved += static_cast<uint64_t>(moved);
    if (auditSeal)
    {
      timing.mudflowMs = ElapsedMs(stageStart);
    }
  }

  const uint32_t skipChunkStages =
      WorldGenStageSkipBit(WorldGenStageId::Valleys) |
      WorldGenStageSkipBit(WorldGenStageId::Ravines);

  const auto postStart = std::chrono::steady_clock::now();
  // Use canonical chunk order for feature placement so footprint conflicts do
  // not depend on the player-centered order used to prime the terrain cache.
  size_t postIndex = 0;
  for (int lz = 0; lz < CHUNK_SIZE && !cancelled; ++lz)
  {
    for (int lx = 0; lx < CHUNK_SIZE; ++lx, ++postIndex)
    {
      if (request.shouldCancel && (postIndex % 4) == 0 &&
          request.shouldCancel())
      {
        cancelled = true;
        break;
      }
      if (!sampleValid[lz][lx])
      {
        continue;
      }
      UBlockWorldColumnWriter writer(genWorld, registry);
      UColumnGenerationService::GenerateColumnPostTerrain(
          composable, writer, baseX + lx, baseZ + lz, skipChunkStages,
          samples[lz][lx], auditSeal ? &timing.postStageMs : nullptr);
    }
  }
  timing.postMs = ElapsedMs(postStart);
}

bool RunChunkFluidSealAndPrune(UComposableWorldGenerator &composable,
                               const ChunkPopulateRequest &request,
                               const ProceduralSettings &settings, int baseX,
                               int baseZ, bool auditSeal,
                               ChunkPopulateTiming &timing,
                               ChunkPopulateResult &result)
{
  const auto sealCancelled = [&]() -> bool
  { return request.shouldCancel && request.shouldCancel(); };

  const auto sealStart = std::chrono::steady_clock::now();
  // Pocket seal on worker (with shouldCancel). Main only drains cheap ShoreAir.
  if (settings.FillWater && !sealCancelled())
  {
    auto stageStart = auditSeal ? std::chrono::steady_clock::now()
                                : std::chrono::steady_clock::time_point{};
    int filled = 0;
    SealFluidPocketsInChunk(composable.GetContext(), baseX, baseZ, &filled);
    timing.pocketVoxelsFilled = static_cast<uint64_t>(filled);
    if (auditSeal)
    {
      timing.pocketSealMs = ElapsedMs(stageStart);
    }
    if (!sealCancelled())
    {
      stageStart = auditSeal ? std::chrono::steady_clock::now()
                             : std::chrono::steady_clock::time_point{};
      int columnsChanged = 0;
      FluidPermeableSealStats permeableStats;
      const bool permeableChanged = SealFluidPermeableDecorInChunk(
          composable.GetContext(), baseX, baseZ, &columnsChanged,
          auditSeal ? &permeableStats : nullptr);
      timing.permeableColumns = CHUNK_SIZE * CHUNK_SIZE;
      timing.permeableColumnsChanged = static_cast<uint64_t>(columnsChanged);
      timing.permeableFloorScanMs = permeableStats.floorScanMs;
      timing.permeableRestoreMs = permeableStats.restoreMs;
      timing.permeableWaterlogMs = permeableStats.waterlogMs;
      timing.permeableFloorGroundChecks = permeableStats.floorGroundChecks;
      timing.permeableFloorSlotChecks = permeableStats.floorSlotChecks;
      timing.permeableRestoreCells = permeableStats.restoreCells;
      timing.permeableWaterlogCells = permeableStats.waterlogCells;
      if (auditSeal)
      {
        timing.permeableSealMs = ElapsedMs(stageStart);
      }
      if (permeableChanged && !sealCancelled())
      {
        stageStart = auditSeal ? std::chrono::steady_clock::now()
                               : std::chrono::steady_clock::time_point{};
        filled = 0;
        SealFluidPocketsInChunk(composable.GetContext(), baseX, baseZ, &filled);
        timing.resealVoxelsFilled = static_cast<uint64_t>(filled);
        if (auditSeal)
        {
          timing.pocketResealMs = ElapsedMs(stageStart);
        }
      }
    }
    result.fluidSealed = !sealCancelled();
  }
  if (sealCancelled())
  {
    timing.sealMs = ElapsedMs(sealStart);
    return false;
  }
  const auto pruneStart = auditSeal ? std::chrono::steady_clock::now()
                                    : std::chrono::steady_clock::time_point{};
  timing.prunedVoxels = static_cast<uint64_t>(
      PruneFloatingVegetationInChunk(composable.GetContext(), baseX, baseZ));
  timing.pruneColumns = CHUNK_SIZE * CHUNK_SIZE;
  if (auditSeal)
  {
    timing.vegetationPruneMs = ElapsedMs(pruneStart);
  }
  timing.sealMs = ElapsedMs(sealStart);
  return true;
}

} // namespace

std::optional<ThreadLocalPipelineState> &GetThreadLocalPipelineHolder()
{
  thread_local std::optional<ThreadLocalPipelineState> holder;
  return holder;
}

ThreadLocalPipelineState &GetThreadLocalPipeline()
{
  auto &holder = GetThreadLocalPipelineHolder();
  if (!holder)
  {
    holder.emplace();
  }
  return *holder;
}

UPipelineChunkPopulator::UPipelineChunkPopulator(
    UBlockRegistry &registry, UObjectLibrary *prefabs,
    std::string worldgenOwnerPackId)
    : Registry(registry), Objects(prefabs),
      WorldgenOwnerPackId(std::move(worldgenOwnerPackId))
{
}

RuntimeTextInputSourceSnapshot
ReadRuntimeTextInputSource(const UPipelineChunkPopulator &owner) noexcept
{
  return ReadRuntimeLabelInputSource(owner.WorldgenOwnerPackId);
}

GenerationInputEnvironment
UPipelineChunkPopulator::ReadQueuedInputEnvironment() const noexcept
{
  try
  {
    GenerationInputEnvironment out;
    out.mutable_revision = ReadWorldGenMutableInputRevision();
    out.registry = Registry.GetLifetimeIdentity();
    out.definitions = Registry.GetDefinitionsCatalogSnapshot();
    if (out.mutable_revision != ReadWorldGenMutableInputRevision())
    {
      out.mutable_revision = 0;
    }
    return out;
  }
  catch (...)
  {
    return {};
  }
}

GenerationQueuedInputSource
UPipelineChunkPopulator::ReadQueuedInputSource(
    const ChunkPopulateRequest &request) const noexcept
{
  return ReadQueuedInputSourceImpl(request, true);
}

GenerationQueuedInputSource
UPipelineChunkPopulator::ReadUnscheduledGridInputSource(
    const ChunkPopulateRequest &request) const noexcept
{
  return ReadQueuedInputSourceImpl(request, false);
}

GenerationQueuedInputSource UPipelineChunkPopulator::ReadQueuedInputSourceImpl(
    const ChunkPopulateRequest &request, bool columnCaveGate) const noexcept
{
  try
  {
    if (typeid(*this) != typeid(UPipelineChunkPopulator) ||
        !request.content.Pack || !request.content.Features ||
        !TerrainSliceInstallDomain::Addressable(request.chunkCoord, CHUNK_SIZE))
    {
      return {};
    }
    std::optional<UWorldGenContentPinScope> pin;
    if (const auto *current = GetPinnedWorldGenContent())
    {
      if (current->Pack != request.content.Pack ||
          current->Biomes != request.content.Biomes ||
          current->Features != request.content.Features ||
          current->Refs != request.content.Refs)
      {
        return {};
      }
    }
    else
    {
      pin.emplace(request.content);
    }
    USettingsTextBudget settingsBudget(request.settings);
    ProceduralSettings settings = request.settings;
    if (columnCaveGate && settings.EnableCaves &&
        settings.TerrainBackendMode != TerrainBackend::Density3D &&
        !ChunkPassesCaveGate(request.chunkCoord.x * CHUNK_SIZE,
                             request.chunkCoord.z * CHUNK_SIZE, settings.Seed,
                             settings.Caves))
    {
      settings.EnableCaves = false;
    }
    UProceduralWorldGenFactory::ApplyPackDefaults(settings);
    ComposableWorldGenConfig config;
    if (!UWorldGeneratorRegistry::ReadComposableConfiguration(settings, config))
    {
      return {};
    }
    config = ApplyPackPipelineMask(config);
    const auto mask =
        BuildWorldGenStageMask(config, settings, request.content.Pack->Pipeline);
    const auto *objects = request.objects ? request.objects : Objects;
    const WorldGenWriteInputView input{settings, Registry, objects,
                                       *request.content.Features,
                                       WorldgenOwnerPackId};
    // The first pass may initialize builtin providers. A single bounded retry
    // accepts only a coherent real input revision; no preview pipeline exists.
    for (int attempt = 0; attempt < 2; ++attempt)
    {
      const auto environment = ReadQueuedInputEnvironment();
      const auto extent = GetWorldGenWriteExtents(input, config, mask);
      const auto after = ReadQueuedInputEnvironment();
      if (!environment.Complete() || !environment.Same(after))
      {
        continue;
      }
      GenerationQueuedInputSource out;
      out.environment = environment;
      out.write = GenerationColumnWriteSource::From(
          request.chunkCoord,
          extent ? std::optional{extent->worker_sample} : std::nullopt);
      return out;
    }
  }
  catch (...)
  {
    // Metadata refusal keeps the real input/work and rejects proof.
  }
  return {};
}

ChunkPopulateResult
UPipelineChunkPopulator::Populate(const ChunkPopulateRequest &request)
{
  WorldGenContentSnapshot content =
      request.content.Pack ? request.content : CaptureWorldGenContentSnapshot();
  UWorldGenContentPinScope pin(std::move(content));

  const auto populateStart = std::chrono::steady_clock::now();
  ChunkPopulateTiming timing{};
  CoarseHeightCacheStats coarseCacheStats{};
  UDensityFieldSampler::SamplingCacheStats samplingCacheStats{};
  static const bool auditSeal =
      std::getenv("CUBATARIUM_WORLDGEN_SEAL_AUDIT") != nullptr;
  timing.detailEnabled = auditSeal;

  ChunkPopulateResult result;
  result.coord = request.chunkCoord;
  result.token = request.token;

  USettingsTextBudget localSettingsBudget(request.settings);
  ProceduralSettings settings = request.settings;
  if (settings.EnableCaves &&
      settings.TerrainBackendMode != TerrainBackend::Density3D &&
      !ChunkPassesCaveGate(request.chunkCoord.x * CHUNK_SIZE,
                           request.chunkCoord.z * CHUNK_SIZE, settings.Seed,
                           settings.Caves))
  {
    settings.EnableCaves = false;
  }

  UObjectLibrary *objects = request.objects ? request.objects : Objects;
  // Context cleanup runs before this lease ends, including on quota unwind.
  USettingsTextBudget contextSettingsBudget(settings, WorldgenOwnerPackId);
  ThreadLocalPipelineState &tls = GetThreadLocalPipeline();
  // Refresh can refuse during block-name resolution after copying settings.
  // Install text and pack-pointer cleanup before Ensure.
  struct ReleaseContextText
  {
    ThreadLocalPipelineState &State;
    ~ReleaseContextText()
    {
      if (auto *pipeline =
              dynamic_cast<UComposableWorldGenerator *>(State.pipeline.get()))
      {
        pipeline->GetContext().Pack = nullptr;
        ReleaseRuntimeSettingsText(pipeline->GetContext().Settings);
        std::string{}.swap(pipeline->GetContext().WorldgenOwnerPackId);
      }
    }
  } releaseContextText{tls};

  IUWorldGenPipeline *pipeline = EnsureThreadLocalPipeline(
      Registry, objects, WorldgenOwnerPackId, settings, pin.Get());
  if (!pipeline)
  {
    return result;
  }

  UBlockWorld &genWorld = tls.world;
  UPopulationScratchBudget scratchBudget(genWorld.GetChunkManager(),
                                         ActiveBufferBudget);
  auto *composable = dynamic_cast<UComposableWorldGenerator *>(pipeline);
  // The transferred buffer owns its data independently. Retain pipeline
  // configuration between jobs, but never an idle job's terrain or cache.
  // This guard precedes capture so capture detaches before terrain clears.
  struct ReleasePopulationScratch
  {
    UComposableWorldGenerator *Pipeline;
    ~ReleasePopulationScratch()
    {
      if (Pipeline)
      {
        Pipeline->EndChunkCoarseCache();
      }
    }
  } releaseScratch{composable};
  ObjectFeatureChunkDiagnosticsScope objectFeatureDiagnostics(auditSeal);

  // D1: write gen scratch + transfer buffer together (no final world->buffer
  // scan).
  result.buffer.Clear();
  std::array<std::pair<BlockId, int>, FloraRankCache::kInlineCapacity>
      cachedRanks{};
  size_t cachedRankCount = 0;
  GenerationVector<std::pair<BlockId, int>> uncachedRanks;
  const std::pair<BlockId, int> *rankData = nullptr;
  size_t rankCount = 0;
  if (TryCopyCachedFloraRanks(objects, pin.Get().Features.get(), cachedRanks,
                              cachedRankCount))
  {
    rankData = cachedRanks.data();
    rankCount = cachedRankCount;
  }
  else
  {
    uncachedRanks = CollectFloraFeatureBlockRanks(
        Registry, objects, WorldgenOwnerPackId, pin.Get().Features.get());
    StoreCachedFloraRanks(objects, pin.Get().Features.get(),
                          uncachedRanks.data(), uncachedRanks.size());
    rankData = uncachedRanks.data();
    rankCount = uncachedRanks.size();
  }

  CaptureBufferScope captureScope(genWorld, result.buffer, request.chunkCoord,
                                  Registry, rankData, rankCount);
  result.buffer.BindGenerationColumnSourceObserver(request.outputSource);
  const auto writeExtents =
      composable ? GetWorldGenWriteExtents(*composable) : std::nullopt;
  result.buffer.DeclareGenerationColumnSource(
      writeExtents ? std::optional{writeExtents->worker_sample} : std::nullopt);

  const int baseX = request.chunkCoord.x * CHUNK_SIZE;
  const int baseZ = request.chunkCoord.z * CHUNK_SIZE;
  const int originX =
      request.hasColumnOrigin ? request.columnOrigin.x : (baseX + CHUNK_SIZE / 2);
  const int originZ =
      request.hasColumnOrigin ? request.columnOrigin.y : (baseZ + CHUNK_SIZE / 2);

  std::array<std::pair<int, int>, CHUNK_SIZE * CHUNK_SIZE> columns;
  size_t columnCount = 0;
  for (int lz = 0; lz < CHUNK_SIZE; ++lz)
  {
    for (int lx = 0; lx < CHUNK_SIZE; ++lx)
    {
      columns[columnCount++] = {lx, lz};
    }
  }
  std::sort(columns.begin(),
            columns.begin() + static_cast<ptrdiff_t>(columnCount),
            [baseX, baseZ, originX, originZ](const std::pair<int, int> &a,
                                             const std::pair<int, int> &b)
            {
              const int ax = baseX + a.first;
              const int az = baseZ + a.second;
              const int bx = baseX + b.first;
              const int bz = baseZ + b.second;
              const int da = (ax - originX) * (ax - originX) +
                             (az - originZ) * (az - originZ);
              const int db = (bx - originX) * (bx - originX) +
                             (bz - originZ) * (bz - originZ);
              return da < db;
            });

  ChunkSampleGrid samples{};
  ChunkSampleValidGrid sampleValid{};
  bool cancelled = false;
  if (composable)
  {
    const int blendPad = std::clamp(
        static_cast<int>(std::lround(settings.Tuning.biomeBlendRadius)), 0, 16);
    // blend + coast scan (4) + smoothing neighborhood margin
    composable->BeginChunkCoarseCache(baseX, baseZ, blendPad + 8);
  }

  const auto terrainStart = std::chrono::steady_clock::now();
  double sampleMs = 0.0;
  double fillMs = 0.0;
  for (size_t i = 0; i < columnCount; ++i)
  {
    if (request.shouldCancel && (i % 4) == 0 && request.shouldCancel())
    {
      cancelled = true;
      break;
    }
    const int lx = columns[i].first;
    const int lz = columns[i].second;
    const int worldX = baseX + lx;
    const int worldZ = baseZ + lz;
    if (composable)
    {
      UBlockWorldColumnWriter writer(genWorld, Registry);
      const ComposableTerrainMode terrainMode =
          composable->GetConfig().TerrainMode;
      if (terrainMode == ComposableTerrainMode::Flat ||
          terrainMode == ComposableTerrainMode::LegacyHash)
      {
        UColumnGenerationService::GenerateColumn(*composable, writer, worldX,
                                                 worldZ);
      }
      else
      {
        samples[lz][lx] = UColumnGenerationService::GenerateColumnTerrainOnly(
            *composable, writer, worldX, worldZ, &sampleMs, &fillMs);
        sampleValid[lz][lx] = true;
      }
    }
    else
    {
      pipeline->GenerateColumn(worldX, worldZ);
    }
  }
  timing.terrainMs = ElapsedMs(terrainStart);
  timing.sampleMs = sampleMs > 0.0 ? sampleMs : timing.terrainMs;
  if (fillMs > 0.0)
  {
    timing.terrainMs = fillMs;
  }

  InspectPopulationAllocatorView(
      {request, genWorld, scratchBudget, result.buffer, pipeline});
  if (cancelled || (request.shouldCancel && request.shouldCancel()))
  {
    result.discarded = true;
    result.buffer.Clear();
    timing.totalMs = ElapsedMs(populateStart);
    ChunkPopulateDiagnostics::Record(timing, result.discarded);
    return result;
  }

  if (composable)
  {
    RunChunkCarveAndPostStages(*composable, genWorld, Registry, request,
                               settings, baseX, baseZ, auditSeal, samples,
                               sampleValid, timing, cancelled);
    if (cancelled || (request.shouldCancel && request.shouldCancel()))
    {
      result.discarded = true;
      result.buffer.Clear();
      timing.totalMs = ElapsedMs(populateStart);
      ChunkPopulateDiagnostics::Record(timing, result.discarded);
      return result;
    }
    if (!RunChunkFluidSealAndPrune(*composable, request, settings, baseX, baseZ,
                                   auditSeal, timing, result))
    {
      result.discarded = true;
      result.buffer.Clear();
      timing.totalMs = ElapsedMs(populateStart);
      ChunkPopulateDiagnostics::Record(timing, result.discarded);
      return result;
    }
  }

  FinishPopulationCacheStats(composable, coarseCacheStats, samplingCacheStats);
  timing.totalMs = ElapsedMs(populateStart);
  ChunkPopulateDiagnostics::Record(timing, result.discarded);
  LogChunkPopulation(request, timing, coarseCacheStats, samplingCacheStats,
                     auditSeal);
  return result;
}

} // namespace cutum
