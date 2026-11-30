#pragma once

namespace cutum
{
class UChunkLoadScheduler;
class UPipelineChunkPopulator;

// Filled only by the fast-exit busy branch. The detached worker's owners
// are intentionally kept alive until the process exits.
struct FastGenerationExitObservation
{
  UChunkLoadScheduler *scheduler{};
  UPipelineChunkPopulator *populator{};
};
} // namespace cutum
