#pragma once

#include "World/Chunks/Chunk.h"
#include <cstdint>
#include <limits>
#include <vector>

namespace cutum
{

void SetPreferGpuFluidColumnScan(bool prefer);
bool PreferGpuFluidColumnScan();

// The output reserves -1 for an empty column. The highest Y is height - 1.
inline constexpr int kMaxFluidScanHeight = int((std::numeric_limits<int16_t>::max)()) + 1;

/// CPU reference: for each XZ column, find highest Y with fluid flag set.
/// fluid_flags layout: index = (y * CHUNK_SIZE + z) * CHUNK_SIZE + x, y in
/// [0, height).
inline bool ScanFluidColumnsCpu(const uint8_t *fluid_flags, int height,
                                std::vector<int16_t> &out_top_y)
{
  if (!fluid_flags || height <= 0 || height > kMaxFluidScanHeight)
    return false;
  const int n = CHUNK_SIZE;
  out_top_y.assign(static_cast<size_t>(n * n), static_cast<int16_t>(-1));
  for (int z = 0; z < n; ++z)
  {
    for (int x = 0; x < n; ++x)
    {
      int16_t top = -1;
      for (int y = 0; y < height; ++y)
      {
        const size_t i = static_cast<size_t>((y * n + z) * n + x);
        if (fluid_flags[i] != 0)
        {
          top = static_cast<int16_t>(y);
        }
      }
      out_top_y[static_cast<size_t>(z * n + x)] = top;
    }
  }
  return true;
}

/// Desktop uses the CPU scan in the frame loop. GLES may use compute.
bool TryGpuScanFluidColumns(const uint8_t *fluid_flags, int height,
                            std::vector<int16_t> &out_top_y);
/// Explicit compute entry point for the GLES backend and driver checks.
bool TryGpuDispatchFluidColumns(const uint8_t *fluid_flags, int height,
                                std::vector<int16_t> &out_top_y);
void InspectFluidColumnScanGpuBuffers(class TerrainGpuBufferCensus &out);
void ReleaseFluidColumnScanGpuStorage(const void *context = nullptr);

uint64_t GpuFluidColumnScanDispatchCount();
uint64_t ConsumeGpuFluidReadbackCount();

} // namespace cutum
