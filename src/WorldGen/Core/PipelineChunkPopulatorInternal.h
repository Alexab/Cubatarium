#pragma once

#include "World/Core/BlockWorld.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "WorldGen/Core/PipelineOwnerKey.h"
#include "WorldGen/Core/PipelineSettingsKey.h"
#include "WorldGen/Sampling/CoarseHeightCache.h"
#include "WorldGen/Sampling/DensityFieldSampler.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace cutum
{

struct ThreadLocalPipelineState
{
  std::optional<PipelineSettingsKey> key;
  PipelineOwnerKey owners;
  uint64_t builds{0};
  UBlockWorld world;
  std::unique_ptr<IUWorldGenPipeline> pipeline;
};

std::optional<ThreadLocalPipelineState> &GetThreadLocalPipelineHolder();
ThreadLocalPipelineState &GetThreadLocalPipeline();

void LogChunkPopulation(
    const ChunkPopulateRequest &request, const ChunkPopulateTiming &timing,
    const CoarseHeightCacheStats &coarseCacheStats,
    const UDensityFieldSampler::SamplingCacheStats &samplingCacheStats,
    bool auditSeal);

} // namespace cutum
