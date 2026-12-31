#pragma once
#include "World/Core/CooperativeTerrainBounds.h"
#include "Diagnostics/MemoryAccounting/GenerationQueuedInputSource.h"
#include "WorldGen/Core/PipelineSettingsKey.h"
#include "WorldGen/Core/WorldGenRefs.h"
#include <array>

namespace cutum
{
struct WorldGenPack;
class UBiomeDefinitionRegistry;
struct ObjectFeatureConfig;
// Published only by actual grid/preparation paths. A complete immutable input
// key replaces an old cached domain;no attempted-write history is accumulated.
struct CooperativeTerrainGenerationPlanCapture
{
  GenerationInputEnvironment environment;
  std::weak_ptr<const WorldGenPack> pack;
  std::weak_ptr<const UBiomeDefinitionRegistry> biomes;
  std::weak_ptr<const ObjectFeatureConfig> features;
  std::weak_ptr<const WorldGenRefsCatalog> refs;
  PipelineSettingsKey settings{};
  std::array<uint32_t,4> configuration{}; // two enum values,16 flags,all stage bits
  TerrainColumnRectangle patch,envelope;
  const void *producer{};
  const void *objects{};
  uint64_t revision{},resolved_revision{};
  bool known{},worker{};
};
struct CooperativeTerrainGenerationPlanSource
{
  const void *owner{},*world{};
  std::weak_ptr<const uint64_t> clock;
  uint64_t epoch{},frame{},manager_revision{};
  CooperativeTerrainGenerationPlanCapture capture;
  size_t direct_rows{},direct_index{},worker_rows{},worker_index{};
  TerrainColumnRectangle patch;
  bool worker{},grid_ready{},known{};
  size_t Remaining() const noexcept
  {return worker?(worker_index<=worker_rows?worker_rows-worker_index:SIZE_MAX):
      (direct_index<=direct_rows?direct_rows-direct_index:SIZE_MAX);}
  std::optional<uint64_t> InputColumnsUpper() const noexcept
  {
    if(!owner||!world||clock.expired()||!known||capture.revision==UINT64_MAX||Remaining()==SIZE_MAX)return std::nullopt;
    if(!Remaining())return uint64_t{0};
    return grid_ready&&capture.known?capture.envelope.CheckedCount():std::nullopt;
  }
};
}
