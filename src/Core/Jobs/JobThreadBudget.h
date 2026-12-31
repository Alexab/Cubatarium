#pragma once

#include <cstddef>

namespace cutum
{

enum class JobPoolKind
{
  ChunkGeneration,
  ChunkIo,
  MeshBuild,
  Relight,
  CoopGeneration,
  SharedCpu
};

constexpr std::size_t kMaxWorkersPerPool = 4;
constexpr std::size_t kMaxMeshBuildWorkers = 8;
constexpr std::size_t kMaxSharedCpuWorkers = 6;

std::size_t ComputeWorkerThreadCount(JobPoolKind kind,
                                     std::size_t overrideCount = 0);

} // namespace cutum
