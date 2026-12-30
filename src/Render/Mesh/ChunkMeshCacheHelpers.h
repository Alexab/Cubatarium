#pragma once

#include "Core/Environment.h"
#include "Core/Platform/Log.h"
#include "Render/Camera/Frustum.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "World/Core/BlockWorld.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <sstream>

namespace cutum::mesh_cache_detail
{

inline bool IsGreedyStorageTraceEnabled() noexcept
{
  static const bool enabled =
      IsEnvironmentFlagEnabledUncached("CUBATARIUM_WORLD_MEMORY_PHASES");
  return enabled;
}

inline const std::optional<glm::ivec3> &PublicationTraceChunk()
{
  static const auto target = []() -> std::optional<glm::ivec3>
  {
    const char *value = std::getenv("CUBA_TRACE_CHUNK");
    int x = 0;
    int y = 0;
    int z = 0;
    if (value && std::sscanf(value, "%d,%d,%d", &x, &y, &z) == 3)
    {
      return glm::ivec3(x, y, z);
    }
    return {};
  }();
  return target;
}

inline bool IsPublicationTraceChunk(glm::ivec3 coord)
{
  const auto &target = PublicationTraceChunk();
  return target && *target == coord;
}

inline uint32_t UnknownGeometryInputMask(const ChunkInputStamp *stamps)
{
  if (!stamps)
  {
    return 127;
  }
  uint32_t mask = 0;
  for (unsigned n = 0; n < 7; ++n)
  {
    if (!stamps[n].readsContent ||
        (!stamps[n].incarnation &&
         stamps[n].missingEvidence != MissingChunkEvidence::KnownAir))
    {
      mask |= 1u << n;
    }
  }
  return mask;
}

inline void LogSlowMeshCaptureStage(
    const char *stage, glm::ivec3 coord,
    std::chrono::steady_clock::time_point startedAt)
{
  const double elapsedMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - startedAt)
          .count();
  constexpr double kSlowCaptureLogThresholdMs = 25.0;
  if (elapsedMs >= kSlowCaptureLogThresholdMs)
  {
    std::ostringstream message;
    message << "stage=" << stage << " coord=(" << coord.x << "," << coord.y
            << "," << coord.z << ") elapsed_ms=" << elapsedMs;
    CubatariumLogInfo("MeshCaptureSlow", message.str());
  }
}

inline double MeshJobTraceNowMs()
{
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

inline void NoteMeshJobStage(JobStageSpan span, JobStage stage,
                             uint8_t outcome = 0)
{
  span.stage = stage;
  span.outcome = outcome;
  span.stage_ms = 0.0;
  if (span.created_ms > 0.0)
  {
    span.elapsed_ms = MeshJobTraceNowMs() - span.created_ms;
  }
  UJobStageTrace::Note(span);
}

inline bool GeometryMatchesSourceStamps(
    const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *stamps,
    const SectionGeometryRenderInputs &geometry)
{
  if (!stamps || !geometry.valid)
  {
    return false;
  }
  std::array<ChunkInputStamp, 7> source;
  std::copy_n(stamps->begin(), source.size(), source.begin());
  return geometry.Matches(SectionGeometryRenderInputs::FromStamps(
      source[0].coord, geometry.world_geometry_identity, geometry.profile,
      geometry.catalog, source));
}

inline bool HasCrossInstances(
    const std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &centers)
{
  return std::any_of(centers.begin(), centers.end(),
                     [](const auto &entry) { return !entry.second.empty(); });
}

inline void MergeGreedyBatch(GreedyMeshBatch &dst, const GreedyMeshBatch &src)
{
  if (src.vertices.empty())
  {
    return;
  }
  const uint32_t base = static_cast<uint32_t>(dst.vertices.size());
  dst.vertices.insert(dst.vertices.end(), src.vertices.begin(),
                      src.vertices.end());
  dst.indices.reserve(dst.indices.size() + src.indices.size());
  for (uint32_t index : src.indices)
  {
    dst.indices.push_back(base + index);
  }
}

inline bool ChunkPassesFrustum(const Frustum *frustum,
                               const glm::vec3 *cameraPos,
                               float maxCullDistance, glm::ivec3 chunkCoord,
                               bool horizontalDistance)
{
  if (!frustum || !cameraPos)
  {
    return true;
  }
  return frustum->IntersectsChunkAABB(ChunkAABBMin(chunkCoord),
                                      ChunkAABBMax(chunkCoord), *cameraPos,
                                      maxCullDistance, horizontalDistance);
}

inline bool IsFullyEnclosed(const UBlockWorld &world, glm::ivec3 pos)
{
  for (const glm::ivec3 &offset : NEIGHBOR_OFFSETS)
  {
    if (world.IsAir(pos + offset))
    {
      return false;
    }
  }
  return true;
}

inline bool CacheNeighborVisuallyDrawable(void *ctx, glm::ivec3 neighborChunk)
{
  auto *cache = static_cast<UChunkMeshCache *>(ctx);
  if (!cache)
  {
    return true;
  }
  // Era39: SoftDefer empty / Held / undrawn => not an occluder for shell faces.
  return cache->HasDrawableGreedyMesh(neighborChunk);
}

struct AsyncDeliveryFlagsBridge
{
  bool Baked{false};
  bool Sync{false};
};

// Bridges implemented in ChunkMeshCache.cpp so extracted Render/Mesh TUs need
// zero direct World/Streaming/* or World/Lighting/* includes.
size_t MeshDeliveryBudgetLimitedBridge(int request) noexcept;
AsyncDeliveryFlagsBridge MeshDeliveryBudgetAsyncFlagsBridge(int request) noexcept;
int PriorLitConvergeDeadlineMsBridge() noexcept;
bool EnterGateBlocksRaaMarkDirtyBridge(bool enterLitQuiesce,
                                       bool enterGpuQuiesceDrain);
bool ShouldMarkDirtyAfterRemeshAfterApplyCommitBridge(
    bool alreadyDirty, bool gpuPending, bool enterLitGate,
    bool needsFirstMesh, bool fullyDarkDrawable);
bool EnterVoidTelemFaceExcludedBridge(bool chunkTerminal, bool colDone,
                                      bool voidEdge, bool enterGate,
                                      bool colLitReady);
bool EnterLitQuiesceKeepSpawnUndrawnDirtyLitRingBridge(bool enterLitQuiesce,
                                                       bool hasDrawable,
                                                       int64_t horiz);
DependencyStamp BuildCaptureDependencyStampBridge(
    const UBlockWorld &world, glm::ivec3 coord, uint64_t sourceRevision,
    const UBlockRegistry &registry, MeshLightInputs lightInputs,
    uint64_t policyGeneration);
uint64_t ChunkIncarnationAtBridge(const UBlockWorld &world, glm::ivec3 coord);
bool IsCaptureDependencyStillValidBridge(const DependencyStamp &captured,
                                         const DependencyStamp &current);
bool AllowsLightRepairCaptureReserveBridge(bool hasDrawable, bool isLightRepair,
                                           bool hasFullyDark,
                                           bool hasStaleDark);
bool IsWitnessSwapGraceActiveBridge(const WitnessSwapGrace &grace,
                                    glm::ivec2 coordXZ);
bool SoftDeferEmptyShouldMarkDirtyAfterAvoidBridge(bool hasFmOrPending,
                                                   int framesSinceAvoid,
                                                   int minFrames = 4,
                                                   bool underfeet = false);
bool ShouldRequeueAfterMeshDiscardBridge(bool hasDrawable, bool softDeferHeld,
                                         bool gpuHasDarkFace = false,
                                         int softHeldAge = 0,
                                         int softHeldSla = 15);
bool ShouldAdmitVisualMeshRepairUnderLitGateBridge(bool deferUntilLit);
bool ShouldPruneGhostDirtyCoordBridge(bool hasChunk);
bool IsIntentionalOccludedEmptyReadyBridge(bool hasGreedy, bool hasDrawable,
                                           bool gpuResident, int gpuQuadCount,
                                           bool softDeferHeld,
                                           bool deferUntilLit);
bool IsCpuPublishedOccludedEmptyReadyBridge(bool hasGreedy, bool hasDrawable,
                                            bool cpuBatchesEmpty,
                                            bool softDeferHeld,
                                            bool deferUntilLit);
bool ShouldSkipRedundantRepairForPublishedMeshBridge(bool hasSatisfyingMesh);
bool ShouldForceEnterHoleDirtyBridge(bool enterLitQuiesce,
                                     bool enterGpuQuiesceDrain);
bool ShouldPruneEnterPhantomDirtyCoordBridge(bool enterTerminalHeld,
                                             bool hasChunk,
                                             bool publicationCurrent,
                                             bool priorityRepair);
bool ShouldSkipInFlightDirtyRescheduleBridge(bool inflight, bool fullyDark,
                                             int64_t horiz,
                                             bool firstMeshMissing);
bool LightSettlementMatchesCurrentCalculationBridge(
    const ChunkRenderDemandRecord *record, const UChunk *chunk,
    uint64_t worldEpoch, const UBlockWorld &world,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog);

} // namespace cutum::mesh_cache_detail
