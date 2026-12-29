#pragma once
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include "Core/Memory/GenerationAllocator.h"

#include "World/Chunks/ChunkBuffer.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "WorldGen/Core/WorldGenStageId.h"
#include "WorldGen/Core/PipelineOwnerKey.h"
#include <array>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace cutum
{

class UBlockRegistry;
class UObjectLibrary;
class IUWorldGenPipeline;
struct ObjectFeatureConfig;

struct ChunkPopulateRequest
{
  glm::ivec3 chunkCoord;
  ChunkGenerationToken token;
  ProceduralSettings settings;
  glm::ivec2 columnOrigin{0};
  bool hasColumnOrigin{false};
  UObjectLibrary *objects{nullptr};
  /// Captured on schedule thread; pinned for the whole Populate job.
  WorldGenContentSnapshot content;
  std::function<bool()> shouldCancel;
  // Weak exact retained-result lease. Appended to preserve existing aggregate
  // input field order. No extra TLS or input/payload owner.
  GenerationColumnSourceObserver outputSource;
};

struct ChunkPopulateTiming
{
  double totalMs{0.0};
  double sampleMs{0.0};
  double terrainMs{0.0};
  double carveMs{0.0};
  double postMs{0.0};
  double sealMs{0.0};
  double mudflowMs{0.0};
  double pocketSealMs{0.0};
  double permeableSealMs{0.0};
  double permeableFloorScanMs{0.0};
  double permeableRestoreMs{0.0};
  double permeableWaterlogMs{0.0};
  double pocketResealMs{0.0};
  double vegetationPruneMs{0.0};
  std::array<double, WorldGenStageIdCount> postStageMs{};
  uint64_t mudflowColumns{0};
  uint64_t mudflowVoxelsMoved{0};
  uint64_t pocketVoxelsFilled{0};
  uint64_t permeableColumns{0};
  uint64_t permeableColumnsChanged{0};
  uint64_t permeableFloorGroundChecks{0};
  uint64_t permeableFloorSlotChecks{0};
  uint64_t permeableRestoreCells{0};
  uint64_t permeableWaterlogCells{0};
  uint64_t resealVoxelsFilled{0};
  uint64_t pruneColumns{0};
  uint64_t prunedVoxels{0};
  bool detailEnabled{false};
};

inline constexpr size_t kChunkPopulateMetricWindow=1024;

struct ChunkPopulateMetric
{
  // Lifetime accepted samples, sum and maximum; distribution is recent window.
  uint64_t count{0};
  size_t sampleCount{0};
  double totalMs{0.0};
  double medianMs{0.0};
  double p95Ms{0.0};
  double maxMs{0.0};
};

struct ChunkPopulateSummary
{
  size_t distributionWindowCapacity{kChunkPopulateMetricWindow};
  size_t sampleStorageBytes{0};
  uint64_t completedCount{0};
  uint64_t discardedCount{0};
  uint64_t detailCount{0};
  ChunkPopulateMetric total;
  ChunkPopulateMetric sample;
  ChunkPopulateMetric terrain;
  ChunkPopulateMetric carve;
  ChunkPopulateMetric post;
  ChunkPopulateMetric seal;
  ChunkPopulateMetric mudflow;
  ChunkPopulateMetric pocketSeal;
  ChunkPopulateMetric permeableSeal;
  ChunkPopulateMetric permeableFloorScan;
  ChunkPopulateMetric permeableRestore;
  ChunkPopulateMetric permeableWaterlog;
  ChunkPopulateMetric pocketReseal;
  ChunkPopulateMetric vegetationPrune;
  std::array<ChunkPopulateMetric, WorldGenStageIdCount> postStages{};
  uint64_t mudflowColumns{0};
  uint64_t mudflowVoxelsMoved{0};
  uint64_t pocketVoxelsFilled{0};
  uint64_t permeableColumns{0};
  uint64_t permeableColumnsChanged{0};
  uint64_t permeableFloorGroundChecks{0};
  uint64_t permeableFloorSlotChecks{0};
  uint64_t permeableRestoreCells{0};
  uint64_t permeableWaterlogCells{0};
  uint64_t resealVoxelsFilled{0};
  uint64_t pruneColumns{0};
  uint64_t prunedVoxels{0};
};

struct ChunkPopulateDiagnostics
{
  struct ThreadScratchSnapshot {
    size_t resident_chunks{0}; bool coarse_cache_active{false};
    size_t retained_seed_text_capacity_bytes{0};
    size_t retained_config_text_capacity_bytes{0};
    uint64_t pipeline_builds{0};
    size_t pipeline_settings_key_inline_bytes{0},pipeline_owner_key_inline_bytes{0};
    PipelineWeakShellCensus pipeline_weak_shells;
  };
  // Calling-thread diagnostic only; no cross-worker traversal.
  static ThreadScratchSnapshot GetThreadScratchSnapshot(bool default_owner_profile=false);
  static void Record(const ChunkPopulateTiming &timing, bool discarded = false);
  static ChunkPopulateTiming GetLast();
  static ChunkPopulateSummary GetSummary();
};

struct ChunkPopulateResult
{
  glm::ivec3 coord;
  ChunkGenerationToken token;
  UChunkBuffer buffer;
  /// True when populate aborted mid-chunk (cancel); must not ApplyTo/seal.
  bool discarded{false};
  /// IntraChunkSeal already applied in gen buffer (V_fluid: skip pocket seal on
  /// commit). LiveShoreAir still deferred via DeferredShoreSealQueue.
  bool fluidSealed{false};
  std::shared_ptr<GenerationColumnSourceLease> cooperativeSourceLease;
};

class IUChunkPopulator
{
public:
  virtual ~IUChunkPopulator() = default;
  virtual ChunkPopulateResult Populate(const ChunkPopulateRequest &request) = 0;
  virtual GenerationQueuedInputSource ReadQueuedInputSource(const ChunkPopulateRequest &) const noexcept {return {};}
  virtual GenerationInputEnvironment ReadQueuedInputEnvironment() const noexcept {return {};}
  virtual GenerationQueuedInputSource ReadUnscheduledGridInputSource(const ChunkPopulateRequest &) const noexcept {return {};}
};

class UPipelineChunkPopulator : public IUChunkPopulator
{
public:
  UPipelineChunkPopulator(UBlockRegistry &registry, UObjectLibrary *prefabs,
                          std::string worldgenOwnerPackId);
  UPipelineChunkPopulator(const UPipelineChunkPopulator &other)
      : Registry(other.Registry), Objects(other.Objects),
        WorldgenOwnerPackId(other.WorldgenOwnerPackId)
  {
  }

  ChunkPopulateResult Populate(const ChunkPopulateRequest &request) override;
  GenerationQueuedInputSource ReadQueuedInputSource(const ChunkPopulateRequest &request) const noexcept override;
  GenerationInputEnvironment ReadQueuedInputEnvironment() const noexcept override;
  GenerationQueuedInputSource ReadUnscheduledGridInputSource(const ChunkPopulateRequest &request) const noexcept override;
  const std::string &GetQueuedInputOwnerLabel() const noexcept {return WorldgenOwnerPackId;}

private:
  struct FloraRankCache
  {
    static constexpr size_t kInlineCapacity = 128;

    uint64_t MapRevision{0};
    uintptr_t RegistryIdentity{0};
    const void *DefinitionsPtr{nullptr};
    uint64_t DefinitionsGeometryRevision{0};
    const UObjectLibrary *ObjectsPtr{nullptr};
    uint64_t ObjectsRevision{0};
    const ObjectFeatureConfig *FeaturesPtr{nullptr};
    uint64_t FeaturesSignature{0};
    size_t Count{0};
    bool Valid{false};
    std::array<std::pair<BlockId, int>, kInlineCapacity> Entries{};
  };

  GenerationQueuedInputSource ReadQueuedInputSourceImpl(const ChunkPopulateRequest &request,bool column_cave_gate) const noexcept;
  bool TryCopyCachedFloraRanks(
      UObjectLibrary *objects, const ObjectFeatureConfig *features,
      std::array<std::pair<BlockId, int>, FloraRankCache::kInlineCapacity> &outEntries,
      size_t &outCount) const;
  void StoreCachedFloraRanks(
      UObjectLibrary *objects, const ObjectFeatureConfig *features,
      const std::pair<BlockId, int> *entries, size_t count) const;
  friend RuntimeTextInputSourceSnapshot ReadRuntimeTextInputSource(const UPipelineChunkPopulator &) noexcept;
  UBlockRegistry &Registry;
  UObjectLibrary *Objects;
  std::string WorldgenOwnerPackId;
  mutable std::mutex FloraRankCacheMutex;
  mutable FloraRankCache CachedFloraRanks;
};

/// Deterministic cross-chunk priorities for every worldgen feature voxel:
/// procedural trees/shrubs/scatter plus object voxels from the vegetation,
/// ground cover, decoration and structure pools. Blocks absent here fall
/// back to rank 0 (terrain rules) in cross-chunk conflict resolution.
GenerationVector<std::pair<BlockId, int>> CollectFloraFeatureBlockRanks(
    UBlockRegistry &registry, UObjectLibrary *objects,
    const std::string &ownerPackId, const ObjectFeatureConfig *features);

} // namespace cutum
