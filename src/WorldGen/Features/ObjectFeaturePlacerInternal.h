#pragma once

#include "Core/Memory/GenerationAllocator.h"
#include "World/Objects/ObjectUtil.h"
#include "WorldGen/Core/ColumnHash.h"
#include "WorldGen/Core/WorldGenContext.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Features/ObjectFeatureDiagnosticState.h"
#include "WorldGen/Features/ObjectFeaturePlacer.h"
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace cutum
{

template <class V>
using GenerationVoxelMap =
    std::unordered_map<uint64_t, V, std::hash<uint64_t>,
                       std::equal_to<uint64_t>,
                       UGenerationAllocator<std::pair<const uint64_t, V>>>;

inline uint64_t ChunkXZKey(int chunkX, int chunkZ) noexcept
{
  return (static_cast<uint64_t>(static_cast<uint32_t>(chunkX)) << 32) ^
         static_cast<uint64_t>(static_cast<uint32_t>(chunkZ));
}

inline uint32_t FeatureHash(int x, int z, uint32_t seed) noexcept
{
  return ColumnHash(x, z, seed);
}

inline uint64_t TreeVoxelKey(int x, int y, int z) noexcept
{
  return (static_cast<uint64_t>(static_cast<uint16_t>(x + 128)) << 32U) |
         (static_cast<uint64_t>(static_cast<uint16_t>(y + 128)) << 16U) |
         static_cast<uint16_t>(z + 128);
}

// Diagnostics TLS helpers (implemented in ObjectFeatureDiagnostics.cpp)
std::optional<GenerationVoxelMap<int>> &ScatterChunkCountsStorage() noexcept;
bool IsObjectFeatureDiagnosticsEnabled() noexcept;
ObjectFeatureRuleCounters *BeginObjectFeatureRuleEvaluation(
    ObjectFeaturePool pool, size_t ruleIndex,
    const std::shared_ptr<ObjectFeatureDiagnosticCatalog> &catalog);
ObjectFeatureRuleCounters *BindObjectFeatureDiagnosticRule(
    const std::shared_ptr<ObjectFeatureDiagnosticCatalog> &catalog,
    size_t ruleIndex);

class USelectedFeatureProfileScope
{
public:
  USelectedFeatureProfileScope(ObjectFeatureRuleCounters *profile,
                               const std::string &name) noexcept;
  ~USelectedFeatureProfileScope() noexcept;
  USelectedFeatureProfileScope(const USelectedFeatureProfileScope &) = delete;
  USelectedFeatureProfileScope &
  operator=(const USelectedFeatureProfileScope &) = delete;

private:
  ObjectFeatureRuleCounters *Previous{nullptr};
  std::string_view PreviousName;
};

class UObjectFeatureEvaluationScope
{
public:
  explicit UObjectFeatureEvaluationScope(
      ObjectFeatureRuleCounters *profile) noexcept
      : Profile(profile)
  {
    if (Profile)
    {
      Start = std::chrono::steady_clock::now();
    }
  }
  ~UObjectFeatureEvaluationScope() noexcept
  {
    if (!Profile)
    {
      return;
    }
    ++Profile->evaluated;
    Profile->evaluationMs += std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - Start)
                                 .count();
  }
  UObjectFeatureEvaluationScope(const UObjectFeatureEvaluationScope &) = delete;
  UObjectFeatureEvaluationScope &
  operator=(const UObjectFeatureEvaluationScope &) = delete;

private:
  ObjectFeatureRuleCounters *Profile{nullptr};
  std::chrono::steady_clock::time_point Start;
};

// Shared internal placement helpers
bool TryPlaceProceduralTree(WorldGenContext &ctx, glm::ivec3 base,
                            const ObjectFeatureRule &rule, uint32_t seed);
bool TryPlaceProceduralShrub(WorldGenContext &ctx, glm::ivec3 base,
                             const ObjectFeatureRule &rule, uint32_t seed);
bool TryPlaceScatterBlocks(WorldGenContext &ctx, int x, int z, int surfaceY,
                           const ObjectFeatureRule &rule);
bool IsColumnReadyForPlantFeatures(const WorldGenContext &ctx, int x, int z,
                                   int heightmapSurfaceY,
                                   PlacementSurfaceInfo &outSurface);
const ObjectFeatureConfig &GetActiveObjectFeatures(const WorldGenContext &ctx);
void EnsureBuiltinFeaturePlacementStrategies();
int EffectiveSpacing(int spacing, float density) noexcept;
int EffectiveChance(int chancePerColumn, float density) noexcept;

} // namespace cutum
