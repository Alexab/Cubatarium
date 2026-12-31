#pragma once
#include "World/Core/CooperativeTerrainBounds.h"
#include <climits>

namespace cutum
{
struct CooperativeGenerationGrid
{
  TerrainColumnRectangle blocks,columns;
  uint64_t samples{},worker_samples{};
  static std::optional<CooperativeGenerationGrid> From(int x,int z,int render,int collision,int margin) noexcept
  {
    const int64_t radius=std::max<int64_t>(1,render)+std::max<int64_t>(1,collision)+std::max<int64_t>(0,margin);
    const auto half=TerrainColumnRectangle::CheckedChunkOrigin(radius);
    if(!half)return std::nullopt;
    CooperativeGenerationGrid out;out.blocks={int64_t(x)-*half,int64_t(x)+*half,int64_t(z)-*half,int64_t(z)+*half};
    if(out.blocks.min_x<INT_MIN || out.blocks.max_x>INT_MAX || out.blocks.min_z<INT_MIN || out.blocks.max_z>INT_MAX)return std::nullopt;
    const auto samples=out.blocks.CheckedCount();
    out.columns=TerrainColumnRectangle::FromBlocks(out.blocks.min_x,out.blocks.max_x,out.blocks.min_z,out.blocks.max_z);
    const auto columns=out.columns.CheckedCount();
    // Both queues are materialized and both feed the actual int progress row.
    if(!samples || *samples>INT_MAX || !columns || *columns>uint64_t(INT_MAX)/(CHUNK_SIZE*CHUNK_SIZE))return std::nullopt;
    out.samples=*samples;out.worker_samples=*columns*CHUNK_SIZE*CHUNK_SIZE;return out;
  }
};
}
