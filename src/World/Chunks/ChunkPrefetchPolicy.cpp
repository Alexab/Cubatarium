#include "World/Chunks/ChunkStreamer.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkLoadPriority.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/IO/TerrainSliceInstallDomain.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Math/GridMath.h"
#include "World/Physics/CollisionReadiness.h"
#include "World/Streaming/RequiredDataCoverage.h"
#include "World/Streaming/StreamerAmortizePolicy.h"
#include "World/Streaming/WorldColumnRequestId.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>

#include "World/Chunks/ChunkPrefetchPolicy.h"

namespace cutum
{

void UChunkPrefetchPolicy::PrefetchAhead(
    UChunkStreamer &streamer, glm::ivec3 feet_chunk,
    glm::vec3 view_forward_xz, float movement_speed, float speed_threshold,
    int *out_ops)
{
  streamer.PrefetchAhead(feet_chunk, view_forward_xz, movement_speed,
                         speed_threshold, out_ops);
}

void UChunkPrefetchPolicy::PrefetchKeepShell(
    UChunkStreamer &streamer, glm::ivec3 feet_chunk, int max_ops, int *out_ops)
{
  streamer.PrefetchKeepShell(feet_chunk, max_ops, out_ops);
}

void UChunkStreamer::PrefetchAhead(glm::ivec3 feet_chunk,
                                   glm::vec3 view_forward_xz,
                                   float movement_speed, float speed_threshold,
                                   int *out_ops)
{
  int queued = 0;
  if (!Enabled || !AsyncGeneration || !OnRequestAsyncChunk)
  {
    if (out_ops)
    {
      *out_ops = 0;
    }
    return;
  }
  if (movement_speed < speed_threshold)
  {
    if (out_ops)
    {
      *out_ops = 0;
    }
    return;
  }
  view_forward_xz.y = 0.0f;
  if (glm::length(view_forward_xz) < 0.01f)
  {
    if (out_ops)
    {
      *out_ops = 0;
    }
    return;
  }
  const glm::vec3 forward = glm::normalize(view_forward_xz);
  const glm::ivec3 feet_ground(feet_chunk.x, 0, feet_chunk.z);
  LoadPriorityCenter = feet_ground;
  // Scale ahead depth with speed so flight does not outrun the fill bubble.
  // Threshold: 2 steps; 1.5x: 4; 2.5x+: 6. Also queue ±1 lateral at each step.
  int max_steps = 2;
  if (movement_speed >= speed_threshold * 2.5f)
  {
    max_steps = 6;
  }
  else if (movement_speed >= speed_threshold * 1.5f)
  {
    max_steps = 4;
  }
  // Era25 I-F5: under frontier_pressure, deepen forward corridor (UE load-ahead).
  if (FrontierLoadAhead)
  {
    max_steps = std::max(max_steps, 6);
  }
  max_steps = std::min(max_steps, std::max(2, VisualRenderDistance));

  const glm::vec3 right(-forward.z, 0.0f, forward.x);
  auto try_queue = [&](int cx, int cz)
  {
    const glm::ivec3 coord(cx, 0, cz);
    if (!CanAdmitTerrainColumn(coord))
      return;
    const int dist = std::max(std::abs(coord.x - feet_ground.x),
                              std::abs(coord.z - feet_ground.z));
    if (dist > VisualRenderDistance || dist < 1)
    {
      return;
    }
    // Frontier load-ahead may queue beyond NearLoad hole clamp (budgeted ops).
    if (NearLoadRadius >= 0 && dist > NearLoadRadius && !FrontierLoadAhead)
    {
      return;
    }
    if (ProcedurallyGenerated.count(coord) &&
        IsTerrainChunkCompleteCached(coord))
    {
      return;
    }
    if (OnIsChunkCommitted && OnIsChunkCommitted(coord))
    {
      return;
    }
    if (OnIsColumnPending && OnIsColumnPending(coord))
    {
      return;
    }
    // Prefetch may queue several steps ahead; pending inward is enough so the
    // corridor does not wait a full commit per step.
    if (!RingPrerequisitesMet(coord, /*allow_pending_inward=*/true))
    {
      return;
    }
    if (OnRequestAsyncChunk(coord, ChunkLoadPriorityFor(coord),
                            NewWorldColumnRequestIdForTrace())) ++queued;
  };

  for (int step = 1; step <= max_steps; ++step)
  {
    const float ahead_blocks =
        static_cast<float>(step * CHUNK_SIZE) +
        static_cast<float>(CHUNK_SIZE) * 0.5f;
    const float ax = forward.x * ahead_blocks;
    const float az = forward.z * ahead_blocks;
    const int cx = feet_ground.x +
                   static_cast<int>(std::round(ax / static_cast<float>(CHUNK_SIZE)));
    const int cz = feet_ground.z +
                   static_cast<int>(std::round(az / static_cast<float>(CHUNK_SIZE)));
    try_queue(cx, cz);
    if (step >= 2 && glm::length(right) > 0.01f && !ShedPrefetchLateral)
    {
      const float side = static_cast<float>(CHUNK_SIZE);
      const int cx_l =
          feet_ground.x +
          static_cast<int>(std::round((ax - right.x * side) /
                                      static_cast<float>(CHUNK_SIZE)));
      const int cz_l =
          feet_ground.z +
          static_cast<int>(std::round((az - right.z * side) /
                                      static_cast<float>(CHUNK_SIZE)));
      const int cx_r =
          feet_ground.x +
          static_cast<int>(std::round((ax + right.x * side) /
                                      static_cast<float>(CHUNK_SIZE)));
      const int cz_r =
          feet_ground.z +
          static_cast<int>(std::round((az + right.z * side) /
                                      static_cast<float>(CHUNK_SIZE)));
      try_queue(cx_l, cz_l);
      try_queue(cx_r, cz_r);
    }
  }
  if (out_ops)
  {
    *out_ops = queued;
  }
}

void UChunkStreamer::PrefetchKeepShell(glm::ivec3 feet_chunk, int max_ops,
                                       int *out_ops)
{
  int queued = 0;
  int attempts = 0;
  if (!Enabled || !AsyncGeneration || !OnRequestAsyncChunk || max_ops <= 0)
  {
    if (out_ops)
    {
      *out_ops = 0;
    }
    return;
  }
  const int mode = URuntimeTuning::Get().KeepShellAmortizeMode;
  if (KeepModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
  {
    if (out_ops)
    {
      *out_ops = 0;
    }
    return;
  }

  const glm::ivec3 feet_ground(feet_chunk.x, 0, feet_chunk.z);
  LoadPriorityCenter = feet_ground;

  const int keep_rd = KeepRenderDistance;
  const int vis_rd = VisualRenderDistance;
  const int side = 2 * keep_rd + 1;
  const int total_cells = side * side;
  const bool use_cursor = KeepModeUsesScanCursor(mode);
  const bool cheap = KeepModeUsesCheapFilter(mode);
  const int scan_budget =
      use_cursor ? kKeepShellScanBudgetPerFrame : total_cells;

  std::vector<glm::ivec3> shortlist;
  shortlist.reserve(static_cast<size_t>(max_ops * 4));

  int scanned = 0;
  int idx = KeepShellScanIndex;
  while (scanned < scan_budget &&
         (cheap ? static_cast<int>(shortlist.size()) < max_ops * 3
                : attempts < max_ops))
  {
    if (KeepModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
    {
      break;
    }
    const int local = idx % total_cells;
    ++idx;
    ++scanned;
    const int lx = (local % side) - keep_rd;
    const int lz = (local / side) - keep_rd;
    const int dist = std::max(std::abs(lx), std::abs(lz));
    if (dist <= vis_rd || dist > keep_rd)
    {
      continue;
    }
    const glm::ivec3 coord(feet_ground.x + lx, 0, feet_ground.z + lz);
    if (!CanAdmitTerrainColumn(coord))
      continue;
    if (OnIsChunkCommitted && OnIsChunkCommitted(coord))
    {
      continue;
    }
    if (OnIsColumnPending && OnIsColumnPending(coord))
    {
      continue;
    }
    // V5 visual SLA: do not expand keep shell onto unfinished FOV columns
    // (OnIsColumnPendingLight = !IsColumnVisualReadyForRing).
    if (OnIsColumnPendingLight && OnIsColumnPendingLight(coord))
    {
      continue;
    }
    if (!cheap)
    {
      if (ProcedurallyGenerated.count(coord) &&
          IsTerrainChunkCompleteCached(coord))
      {
        continue;
      }
      if (!RingPrerequisitesMet(coord))
      {
        continue;
      }
      const int prio =
          ChunkLoadPriorityFor(coord) + PriorityParams.ViewAheadBonus + 500;
      ++attempts;
      if (OnRequestAsyncChunk(coord, prio, NewWorldColumnRequestIdForTrace())) ++queued;
      continue;
    }
    shortlist.push_back(coord);
  }
  KeepShellScanIndex = idx % std::max(1, total_cells);

  if (cheap)
  {
    std::sort(shortlist.begin(), shortlist.end(),
              [this](const glm::ivec3 &a, const glm::ivec3 &b)
              { return ChunkLoadPriorityFor(a) < ChunkLoadPriorityFor(b); });
    for (const glm::ivec3 &coord : shortlist)
    {
      if (attempts >= max_ops)
      {
        break;
      }
      if (KeepModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
      {
        break;
      }
      if (ProcedurallyGenerated.count(coord) &&
          IsTerrainChunkCompleteCached(coord))
      {
        continue;
      }
      if (!RingPrerequisitesMet(coord))
      {
        continue;
      }
      const int prio =
          ChunkLoadPriorityFor(coord) + PriorityParams.ViewAheadBonus + 500;
      ++attempts;
      if (OnRequestAsyncChunk(coord, prio, NewWorldColumnRequestIdForTrace())) ++queued;
    }
  }

  if (out_ops)
  {
    *out_ops = queued;
  }
}


} // namespace cutum
