#include "WorldGen/Core/PipelineChunkPopulatorInternal.h"

#include "Core/Memory/RuntimeInlineSource.h"
#include "Core/Platform/Log.h"
#include "Diagnostics/MemoryAccounting/AllocatorOwnerCensus.h"
#include "Diagnostics/MemoryAccounting/PipelineAllocatorThreadView.h"
#include "Diagnostics/MemoryAccounting/PopulationAllocatorObserver.h"
#include "Diagnostics/MemoryAccounting/PopulationScratchBudget.h"
#include "Diagnostics/MemoryAccounting/RuntimeSettingsText.h"
#include "WorldGen/Pipelines/ComposableWorldGenerator.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <string>

namespace cutum
{

namespace
{

std::mutex gPopulateDiagMutex;
ChunkPopulateTiming gLastPopulateTiming;

struct PopulateMetricWindow
{
  std::array<double, kChunkPopulateMetricWindow> Values{};
  size_t Size{0};
  size_t Next{0};

  void Append(double value)
  {
    Values[Next] = value;
    Next = (Next + 1) % Values.size();
    Size = std::min(Size + 1, Values.size());
  }
};

struct PopulateMetricSamples
{
  PopulateMetricWindow Total;
  PopulateMetricWindow Sample;
  PopulateMetricWindow Terrain;
  PopulateMetricWindow Carve;
  PopulateMetricWindow Post;
  PopulateMetricWindow Seal;
  PopulateMetricWindow Mudflow;
  PopulateMetricWindow PocketSeal;
  PopulateMetricWindow PermeableSeal;
  PopulateMetricWindow PermeableFloorScan;
  PopulateMetricWindow PermeableRestore;
  PopulateMetricWindow PermeableWaterlog;
  PopulateMetricWindow PocketReseal;
  PopulateMetricWindow VegetationPrune;
  std::array<PopulateMetricWindow, WorldGenStageIdCount> PostStages;
};

PopulateMetricSamples gPopulateSamples;
ChunkPopulateSummary gPopulateSummary;

void AppendPopulateMetric(PopulateMetricWindow &samples,
                          ChunkPopulateMetric &metric, double value)
{
  samples.Append(value);
  ++metric.count;
  metric.totalMs += value;
  metric.maxMs = std::max(metric.maxMs, value);
}

void FinalizePopulateMetric(const PopulateMetricWindow &samples,
                            ChunkPopulateMetric &metric)
{
  metric.sampleCount = samples.Size;
  if (samples.Size == 0)
  {
    return;
  }
  // Sorting the ring itself would destroy chronological eviction after a read.
  auto sorted = samples.Values;
  std::sort(sorted.begin(), sorted.begin() + samples.Size);
  metric.medianMs = sorted[(samples.Size - 1) / 2];
  metric.p95Ms = sorted[(samples.Size * 95 + 99) / 100 - 1];
}

void FinalizePopulateSummary()
{
  FinalizePopulateMetric(gPopulateSamples.Total, gPopulateSummary.total);
  FinalizePopulateMetric(gPopulateSamples.Sample, gPopulateSummary.sample);
  FinalizePopulateMetric(gPopulateSamples.Terrain, gPopulateSummary.terrain);
  FinalizePopulateMetric(gPopulateSamples.Carve, gPopulateSummary.carve);
  FinalizePopulateMetric(gPopulateSamples.Post, gPopulateSummary.post);
  FinalizePopulateMetric(gPopulateSamples.Seal, gPopulateSummary.seal);
  FinalizePopulateMetric(gPopulateSamples.Mudflow, gPopulateSummary.mudflow);
  FinalizePopulateMetric(gPopulateSamples.PocketSeal,
                         gPopulateSummary.pocketSeal);
  FinalizePopulateMetric(gPopulateSamples.PermeableSeal,
                         gPopulateSummary.permeableSeal);
  FinalizePopulateMetric(gPopulateSamples.PermeableFloorScan,
                         gPopulateSummary.permeableFloorScan);
  FinalizePopulateMetric(gPopulateSamples.PermeableRestore,
                         gPopulateSummary.permeableRestore);
  FinalizePopulateMetric(gPopulateSamples.PermeableWaterlog,
                         gPopulateSummary.permeableWaterlog);
  FinalizePopulateMetric(gPopulateSamples.PocketReseal,
                         gPopulateSummary.pocketReseal);
  FinalizePopulateMetric(gPopulateSamples.VegetationPrune,
                         gPopulateSummary.vegetationPrune);
  for (size_t i = 0; i < gPopulateSamples.PostStages.size(); ++i)
  {
    FinalizePopulateMetric(gPopulateSamples.PostStages[i],
                           gPopulateSummary.postStages[i]);
  }
}

} // namespace

void ChunkPopulateDiagnostics::Record(const ChunkPopulateTiming &timing,
                                      bool discarded)
{
  std::lock_guard<std::mutex> lock(gPopulateDiagMutex);
  gLastPopulateTiming = timing;
  if (discarded)
  {
    ++gPopulateSummary.discardedCount;
    return;
  }
  ++gPopulateSummary.completedCount;
  AppendPopulateMetric(gPopulateSamples.Total, gPopulateSummary.total,
                       timing.totalMs);
  AppendPopulateMetric(gPopulateSamples.Sample, gPopulateSummary.sample,
                       timing.sampleMs);
  AppendPopulateMetric(gPopulateSamples.Terrain, gPopulateSummary.terrain,
                       timing.terrainMs);
  AppendPopulateMetric(gPopulateSamples.Carve, gPopulateSummary.carve,
                       timing.carveMs);
  AppendPopulateMetric(gPopulateSamples.Post, gPopulateSummary.post,
                       timing.postMs);
  AppendPopulateMetric(gPopulateSamples.Seal, gPopulateSummary.seal,
                       timing.sealMs);
  if (timing.detailEnabled)
  {
    ++gPopulateSummary.detailCount;
    AppendPopulateMetric(gPopulateSamples.Mudflow, gPopulateSummary.mudflow,
                         timing.mudflowMs);
    AppendPopulateMetric(gPopulateSamples.PocketSeal,
                         gPopulateSummary.pocketSeal, timing.pocketSealMs);
    AppendPopulateMetric(gPopulateSamples.PermeableSeal,
                         gPopulateSummary.permeableSeal,
                         timing.permeableSealMs);
    AppendPopulateMetric(gPopulateSamples.PermeableFloorScan,
                         gPopulateSummary.permeableFloorScan,
                         timing.permeableFloorScanMs);
    AppendPopulateMetric(gPopulateSamples.PermeableRestore,
                         gPopulateSummary.permeableRestore,
                         timing.permeableRestoreMs);
    AppendPopulateMetric(gPopulateSamples.PermeableWaterlog,
                         gPopulateSummary.permeableWaterlog,
                         timing.permeableWaterlogMs);
    AppendPopulateMetric(gPopulateSamples.PocketReseal,
                         gPopulateSummary.pocketReseal, timing.pocketResealMs);
    AppendPopulateMetric(gPopulateSamples.VegetationPrune,
                         gPopulateSummary.vegetationPrune,
                         timing.vegetationPruneMs);
    for (size_t i = 0; i < timing.postStageMs.size(); ++i)
    {
      AppendPopulateMetric(gPopulateSamples.PostStages[i],
                           gPopulateSummary.postStages[i],
                           timing.postStageMs[i]);
    }
  }
  gPopulateSummary.mudflowColumns += timing.mudflowColumns;
  gPopulateSummary.mudflowVoxelsMoved += timing.mudflowVoxelsMoved;
  gPopulateSummary.pocketVoxelsFilled += timing.pocketVoxelsFilled;
  gPopulateSummary.permeableColumns += timing.permeableColumns;
  gPopulateSummary.permeableColumnsChanged += timing.permeableColumnsChanged;
  gPopulateSummary.permeableFloorGroundChecks +=
      timing.permeableFloorGroundChecks;
  gPopulateSummary.permeableFloorSlotChecks += timing.permeableFloorSlotChecks;
  gPopulateSummary.permeableRestoreCells += timing.permeableRestoreCells;
  gPopulateSummary.permeableWaterlogCells += timing.permeableWaterlogCells;
  gPopulateSummary.resealVoxelsFilled += timing.resealVoxelsFilled;
  gPopulateSummary.pruneColumns += timing.pruneColumns;
  gPopulateSummary.prunedVoxels += timing.prunedVoxels;
}

ChunkPopulateTiming ChunkPopulateDiagnostics::GetLast()
{
  std::lock_guard<std::mutex> lock(gPopulateDiagMutex);
  return gLastPopulateTiming;
}

ChunkPopulateSummary ChunkPopulateDiagnostics::GetSummary()
{
  std::lock_guard<std::mutex> lock(gPopulateDiagMutex);
  FinalizePopulateSummary();
  gPopulateSummary.sampleStorageBytes = sizeof(gPopulateSamples);
  return gPopulateSummary;
}

void LogChunkPopulation(
    const ChunkPopulateRequest &request, const ChunkPopulateTiming &timing,
    const CoarseHeightCacheStats &coarseCacheStats,
    const UDensityFieldSampler::SamplingCacheStats &samplingCacheStats,
    bool auditSeal)
{
  static thread_local double sLastLogMs = 0.0;
  static thread_local auto sLastLogTp = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  const double sinceLog =
      std::chrono::duration<double, std::milli>(now - sLastLogTp).count();
  if (timing.totalMs >= 40.0 || sinceLog >= 5000.0)
  {
    CubatariumLogInfo(
        "ChunkPopulate",
        "chunk=(" + std::to_string(request.chunkCoord.x) + "," +
            std::to_string(request.chunkCoord.y) + "," +
            std::to_string(request.chunkCoord.z) +
            ") total_ms=" + std::to_string(timing.totalMs) +
            " sample_ms=" + std::to_string(timing.sampleMs) +
            " terrain_ms=" + std::to_string(timing.terrainMs) +
            " carve_ms=" + std::to_string(timing.carveMs) +
            " post_ms=" + std::to_string(timing.postMs) +
            " seal_ms=" + std::to_string(timing.sealMs) +
            " coarse_hits=" + std::to_string(coarseCacheStats.Hits) +
            " coarse_misses=" + std::to_string(coarseCacheStats.Misses) +
            " coarse_out_of_range=" +
            std::to_string(coarseCacheStats.OutOfRange) + " route_hits=" +
            std::to_string(samplingCacheStats.RouteHits) + " route_misses=" +
            std::to_string(samplingCacheStats.RouteMisses) +
            " wobble_hits=" + std::to_string(samplingCacheStats.WobbleHits) +
            " wobble_misses=" +
            std::to_string(samplingCacheStats.WobbleMisses) +
            " sampling_out_of_range=" +
            std::to_string(samplingCacheStats.OutOfRange) +
            (auditSeal
                 ? (" mudflow_ms=" + std::to_string(timing.mudflowMs) +
                    " pocket_ms=" + std::to_string(timing.pocketSealMs) +
                    " permeable_ms=" + std::to_string(timing.permeableSealMs) +
                    " reseal_ms=" + std::to_string(timing.pocketResealMs) +
                    " prune_ms=" + std::to_string(timing.vegetationPruneMs))
                 : std::string()));
    sLastLogTp = now;
    sLastLogMs = timing.totalMs;
  }
  (void)sLastLogMs;
}

PipelineRuntimeInlineLayout GetPipelineRuntimeInlineLayout() noexcept
{
  return {sizeof(std::optional<ThreadLocalPipelineState>),
          sizeof(gPopulateDiagMutex) + sizeof(gLastPopulateTiming) +
              sizeof(gPopulateSamples) + sizeof(gPopulateSummary),
          sizeof(double) + sizeof(std::chrono::steady_clock::time_point),
          {sizeof(ThreadLocalPipelineState::key),
           sizeof(ThreadLocalPipelineState::owners),
           sizeof(ThreadLocalPipelineState::builds),
           sizeof(ThreadLocalPipelineState::world),
           sizeof(ThreadLocalPipelineState::pipeline)}};
}

PipelineAllocatorThreadView
InspectPipelineCallingThreadAllocators(AllocatorOwnerCensus &out,
                                       const UPopulationScratchBudget *activeScratch)
{
  auto &holder = GetThreadLocalPipelineHolder();
  out.CallingThread();
  PipelineAllocatorThreadView view;
  view.tls_holder_bytes = sizeof(holder);
  if (!holder)
  {
    if (activeScratch)
    {
      out.UnknownOwner();
    }
    return view;
  }
  view.initialized = true;
  view.pipeline_present = bool(holder->pipeline);
  view.builds = holder->builds;
  const auto &manager = holder->world.GetChunkManager();
  view.resident_fields = manager.GetSectionLightFieldCount();
  if (activeScratch)
  {
    out.CallingThreadScratch(*activeScratch, manager);
  }
  else if (view.resident_fields || manager.GetResidentChunkCount() ||
           manager.GetFreeListSize())
  {
    out.UnknownOwner();
  }
  else
  {
    out.Manager(manager, nullptr, true, true);
  }
  return view;
}

PipelineStorageSnapshot InspectCallingThreadPipelineStorage() noexcept
{
  auto &holder = GetThreadLocalPipelineHolder();
  PipelineStorageSnapshot out;
  out.layout = UComposableWorldGenerator::GetRetainedStorageLayout();
  out.supported = out.layout.supported;
  if (!holder)
  {
    return out;
  }
  if (holder->pipeline)
  {
    out = holder->pipeline->InspectRetainedStorage(true);
  }
  out.initialized = true;
  out.world = reinterpret_cast<uintptr_t>(&holder->world);
  const auto world = holder->world.InspectPipelineScratchStorage(true);
  out.metadata_allocator = world.allocator;
  out.supported = out.supported && world.supported;
  out.idle = out.idle && !ActiveBufferBudget.job &&
             !ActiveScopedSharedResource &&
             !detail::ActivePopulationAllocatorObserver;
  out.requests[static_cast<size_t>(PipelineStorageCell::WorldMetadata)] =
      world.metadata;
  out.requests[static_cast<size_t>(PipelineStorageCell::WorldMemo)] =
      world.memo;
  out.requests[static_cast<size_t>(PipelineStorageCell::WorldControls)] =
      world.controls;
  return out;
}

ChunkPopulateDiagnostics::ThreadScratchSnapshot
ChunkPopulateDiagnostics::GetThreadScratchSnapshot(bool defaultOwnerProfile)
{
  auto &tls = GetThreadLocalPipeline();
  auto *composable = dynamic_cast<UComposableWorldGenerator *>(tls.pipeline.get());
  size_t seedTextBytes = 0;
  size_t configTextBytes = 0;
  if (composable)
  {
    const auto &text = composable->GetContext().Settings.SeedText;
    const auto data = reinterpret_cast<uintptr_t>(text.data());
    const auto object = reinterpret_cast<uintptr_t>(&text);
    if (data < object || data - object >= sizeof(text))
    {
      seedTextBytes = text.capacity() + 1;
    }
    seedTextBytes += composable->GetRetainedSampleSeedTextCapacityBytes();
    configTextBytes = AddTextCapacityBytes(
        AddTextCapacityBytes(
            RuntimeSettingsTextCapacityBytes(composable->GetContext().Settings),
            ExternalStringCapacityBytes(
                composable->GetContext().WorldgenOwnerPackId)),
        composable->GetRetainedSampleSettingsTextCapacityBytes());
  }
  return {tls.world.GetChunkManager().GetResidentChunkCount(),
          composable && composable->GetChunkCoarseCache() != nullptr,
          seedTextBytes, configTextBytes, tls.builds, sizeof(tls.key),
          sizeof(tls.owners),
          tls.owners.InspectWeakShells(defaultOwnerProfile)};
}

} // namespace cutum
