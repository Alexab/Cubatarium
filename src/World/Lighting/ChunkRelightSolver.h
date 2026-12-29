#pragma once

#include "World/Lighting/ChunkRelightSnapshot.h"

namespace cutum
{

// Stateless lighting solver operating on captured ChunkRelightSnapshotData.
// Separated from UChunkRelightSnapshot so capture data and solver algorithms
// evolve independently without changing light certificates or storage layouts.
class UChunkRelightSolver
{
public:
  static UChunkRelightSnapshot::ComputeStorageLayout
  GetComputeStorageLayout() noexcept;

  static RelightComputeResult Compute(ChunkRelightSnapshotData &data,
                                      const UBlockRegistry &registry,
                                      GpuLightTransportExecutor gpu = nullptr);

private:
  static void BuildContentCertificate(const ChunkRelightSnapshotData &data,
                                      RelightComputeResult &result);
};

} // namespace cutum
