#include "Render/Mesh/ChunkMeshCacheHelpers.h"
#include "World/Streaming/LeadingLightColumn.h"
#include "Render/Mesh/DirtyDeferredDomain.h"
#include "Render/Mesh/DirtyMotionDomain.h"
#include "Render/Mesh/MeshPublicationThreadState.h"
#include "World/Streaming/MeshDeliveryBudget.h"
#include "Render/Mesh/MeshGpuPacketBudget.h"
#include "Render/Mesh/MeshScheduleBudget.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Diagnostics/WestWetProgress.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Camera/Frustum.h"
#include "Render/Engine/GreedyPassBatchRefs.h"
#include "Gpu/GlIncludes.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/ChunkMeshRevisionRegistry.h"
#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "Render/Mesh/CpuGreedyMesher.h"
#include "Render/Mesh/CrossInstanceCollector.h"
#include "Render/Mesh/CrossMeshEmitter.h"
#include "Render/Mesh/GpuGreedyFaceExtract.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include "Render/Mesh/GreedyFaceBatchBuilder.h"
#include "Render/Mesh/GpuGreedyOpaqueEmit.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/GreedyMeshEmitter.h"
#include "Render/Mesh/GreedyMesher.h"
#include "Render/Mesh/IUChunkCull.h"
#include "Render/Mesh/IUChunkMesher.h"
#include "World/Mesh/Contracts/MeshCaptureToken.h"
#include "Render/Mesh/MeshCaptureWorker.h"
#include "Render/Mesh/MeshReconcileSnapshot.h"
#include "World/Core/BlockWorld.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/Profile.h"
#include "World/Lighting/LightCalculationSettlement.h"
#include "World/Math/GridMath.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Mesh/Contracts/MeshApplyPolicy.h"
#include "World/Mesh/Contracts/MeshPublishContract.h"
#include "World/Streaming/AntiFlickerPolicy.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/DependencyStampBuilder.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/MeshLitGate.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "World/Streaming/VisualStagePolicy.h"
#include "World/View/DistanceFog.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <new>
#include <sstream>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>

namespace cutum
{

namespace
{

// PERF-0.30: the ring must hold the whole deferred population. Requeue
// pops from the front and the diet pass re-defers to the back, so every
// tick rotates the oldest entries out; with cap < population each rotation
// permanently loses coords whose demand records stay open (no_attempt
// blockers, witness acceptance10: no_attempt=45 with a thrashing ring).
constexpr int kRemeshDeferredRingMax = DeferredRemeshRing::Capacity;

bool IsGreedyStorageTraceEnabled() noexcept
{
  static const bool enabled = IsEnvironmentFlagEnabledUncached("CUBATARIUM_WORLD_MEMORY_PHASES");
  return enabled;
}

const std::optional<glm::ivec3> &PublicationTraceChunk()
{
  return mesh_cache_detail::PublicationTraceChunk();
}

bool IsPublicationTraceChunk(glm::ivec3 coord)
{
  return mesh_cache_detail::IsPublicationTraceChunk(coord);
}

uint32_t UnknownGeometryInputMask(const ChunkInputStamp *stamps)
{
  if (!stamps)
    return 127;
  uint32_t mask = 0;
  for (unsigned n = 0; n < 7; ++n)
    if (!stamps[n].readsContent ||
        (!stamps[n].incarnation &&
         stamps[n].missingEvidence != MissingChunkEvidence::KnownAir))
      mask |= 1u << n;
  return mask;
}

void LogSlowMeshCaptureStage(const char *stage, glm::ivec3 coord,
                             std::chrono::steady_clock::time_point started_at)
{
  const double elapsed_ms = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - started_at)
                                .count();
  constexpr double kSlowCaptureLogThresholdMs = 25.0;
  if (elapsed_ms >= kSlowCaptureLogThresholdMs)
  {
    std::ostringstream message;
    message << "stage=" << stage << " coord=(" << coord.x << "," << coord.y
            << "," << coord.z << ") elapsed_ms=" << elapsed_ms;
    CubatariumLogInfo("MeshCaptureSlow", message.str());
  }
}

class UMeshApplyProfileRecorder
{
public:
  enum class Phase : uint8_t
  {
    InputValidation,
    StaleOwnerPolicy,
    GpuExtractDispatch,
    LegacyFallback,
    CandidateClassification,
    CandidateValidation,
    CpuPublication,
    DemandPublication,
    GpuResidencyPolicy,
    PublicationBookkeeping,
    FirstCoverageCallback,
    LitDrawableCallback,
    LitPendingCallback,
    PostPublication,
    Count
  };

  UMeshApplyProfileRecorder(std::ostream *out, uint64_t sequence,
                            glm::ivec3 coord, uint64_t source_revision,
                            size_t input_batch_count, bool gpu_extract_pending)
      : Out(out), Sequence(sequence), Coord(coord),
        SourceRevision(source_revision), InputBatchCount(input_batch_count),
        GpuExtractPending(gpu_extract_pending),
        TotalStart(out ? Clock::now() : Clock::time_point{}),
        PhaseStart(TotalStart)
  {
  }

  ~UMeshApplyProfileRecorder()
  {
    if (!Out)
    {
      return;
    }
    Accumulate(Clock::now());
    *Out << "{\"kind\":\"mesh_apply_profile\",\"seq\":" << Sequence
         << ",\"coord\":[" << Coord.x << ',' << Coord.y << ',' << Coord.z
         << "],\"source_revision\":" << SourceRevision
         << ",\"input_batch_count\":" << InputBatchCount
         << ",\"gpu_extract_pending\":"
         << (GpuExtractPending ? "true" : "false")
         << ",\"total_ms\":" << Milliseconds(TotalStart, Clock::now())
         << ",\"phase_ms\":{";
    for (size_t i = 0; i < static_cast<size_t>(Phase::Count); ++i)
    {
      if (i != 0)
      {
        *Out << ',';
      }
      *Out << '"' << PhaseName(static_cast<Phase>(i)) << "\":" << PhaseMs[i];
    }
    *Out << "}}\n";
    Out->flush();
  }

  void Enter(Phase next)
  {
    if (!Out)
    {
      return;
    }
    Accumulate(Clock::now());
    Current = next;
  }

private:
  using Clock = std::chrono::steady_clock;

  static double Milliseconds(Clock::time_point from, Clock::time_point to)
  {
    return std::chrono::duration<double, std::milli>(to - from).count();
  }

  static const char *PhaseName(Phase phase)
  {
    switch (phase)
    {
    case Phase::InputValidation:
      return "input_validation";
    case Phase::StaleOwnerPolicy:
      return "stale_owner_policy";
    case Phase::GpuExtractDispatch:
      return "gpu_extract_dispatch";
    case Phase::LegacyFallback:
      return "legacy_fallback";
    case Phase::CandidateClassification:
      return "candidate_classification";
    case Phase::CandidateValidation:
      return "candidate_validation";
    case Phase::CpuPublication:
      return "cpu_publication";
    case Phase::DemandPublication:
      return "demand_publication";
    case Phase::GpuResidencyPolicy:
      return "gpu_residency_policy";
    case Phase::PublicationBookkeeping:
      return "publication_bookkeeping";
    case Phase::FirstCoverageCallback:
      return "first_coverage_callback";
    case Phase::LitDrawableCallback:
      return "lit_drawable_callback";
    case Phase::LitPendingCallback:
      return "lit_pending_callback";
    case Phase::PostPublication:
      return "post_publication";
    case Phase::Count:
      break;
    }
    return "unknown";
  }

  void Accumulate(Clock::time_point now)
  {
    const size_t index = static_cast<size_t>(Current);
    if (index < static_cast<size_t>(Phase::Count))
    {
      PhaseMs[index] += Milliseconds(PhaseStart, now);
    }
    PhaseStart = now;
  }

  std::ostream *Out{nullptr};
  uint64_t Sequence{0};
  glm::ivec3 Coord{0};
  uint64_t SourceRevision{0};
  size_t InputBatchCount{0};
  bool GpuExtractPending{false};
  Clock::time_point TotalStart;
  Clock::time_point PhaseStart;
  Phase Current{Phase::InputValidation};
  double PhaseMs[static_cast<size_t>(Phase::Count)]{};
};

double MeshJobTraceNowMs()
{
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void NoteMeshJobStage(JobStageSpan span, JobStage stage, uint8_t outcome = 0)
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

bool CacheNeighborVisuallyDrawable(void *ctx, glm::ivec3 neighbor_chunk)
{
  auto *cache = static_cast<UChunkMeshCache *>(ctx);
  if (!cache)
  {
    return true;
  }
  // Era39: SoftDefer empty / Held / undrawn ⇒ not an occluder for shell faces.
  return cache->HasDrawableGreedyMesh(neighbor_chunk);
}

bool IsFullyEnclosed(const UBlockWorld &world, glm::ivec3 pos)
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

constexpr int kCrossScanBelow = 2;
constexpr int kCrossScanAbove = 4;

bool GeometryMatchesSourceStamps(
    const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *stamps,
    const SectionGeometryRenderInputs &geometry)
{
  if (!stamps || !geometry.valid)
    return false;
  std::array<ChunkInputStamp, 7> source;
  std::copy_n(stamps->begin(), source.size(), source.begin());
  return geometry.Matches(SectionGeometryRenderInputs::FromStamps(
      source[0].coord, geometry.world_geometry_identity, geometry.profile,
      geometry.catalog, source));
}

bool HasCrossInstances(
    const std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &centers)
{
  return std::any_of(centers.begin(), centers.end(),
                     [](const auto &entry) { return !entry.second.empty(); });
}
void MergeGreedyBatch(GreedyMeshBatch &dst, const GreedyMeshBatch &src)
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

bool ChunkPassesFrustum(const Frustum *frustum, const glm::vec3 *cameraPos,
                        float maxCullDistance, glm::ivec3 chunk_coord,
                        bool horizontal_distance)
{
  if (!frustum || !cameraPos)
  {
    return true;
  }
  return frustum->IntersectsChunkAABB(ChunkAABBMin(chunk_coord),
                                      ChunkAABBMax(chunk_coord), *cameraPos,
                                      maxCullDistance, horizontal_distance);
}

} // namespace

size_t UChunkMeshCache::TotalCrossCenterCount() const
{
  size_t count = 0;
  for (const auto &entry : GreedyCache)
  {
    for (const auto &pair : entry.second.crossCenters)
    {
      count += pair.second.size();
    }
  }
  return count;
}
float UChunkMeshCache::MaxCullDistance() const
{
  return RenderHorizonBlocks(RenderDistanceChunks);
}

void UChunkMeshCache::SetMeshRebuildFocus(glm::ivec3 ground_chunk_coord,
                                          int radius_chunks,
                                          uint64_t frame_epoch)
{
  MeshFocusGroundChunk = ground_chunk_coord;
  MeshFocusRadiusChunks = std::max(1, radius_chunks);
  MeshFocusFrameEpoch = frame_epoch;
  MeshFocusValid = true;
}

void UChunkMeshCache::NoteFirstMeshCompletionTrace(glm::ivec3 coord,
                                                   uint64_t job_id,
                                                   double created_ms)
{
  if (!MeshFocusValid || !UJobStageTrace::VisualBlackTraceEnabled())
  {
    return;
  }
  VisualBlackTraceRecord trace{};
  trace.sample_kind = 22;
  trace.cx = coord.x;
  trace.cy = coord.y;
  trace.cz = coord.z;
  trace.focus_cx = MeshFocusGroundChunk.x;
  trace.focus_cz = MeshFocusGroundChunk.z;
  trace.frame_epoch = MeshFocusFrameEpoch;
  trace.frontier_horiz_distance_chunks =
      std::max(std::abs(coord.x - MeshFocusGroundChunk.x),
               std::abs(coord.z - MeshFocusGroundChunk.z));
  trace.frontier_vertical_distance_chunks =
      std::abs(coord.y - MeshFocusGroundChunk.y);
  trace.attempt_id = job_id;
  trace.demand_attempt_age_ms =
      created_ms > 0.0 ? MeshJobTraceNowMs() - created_ms : 0.0;
  UJobStageTrace::NoteVisualBlack(trace);
}

int UChunkMeshCache::SyncRebuildVisibleMissing(UBlockWorld &world,
                                               UBlockRegistry &registry,
                                               int max_sync, double max_ms)
{
  if (!ConfigureCapturePolicy(world))
    return 0;
  if (!MeshFocusValid || max_sync <= 0 || !Render.GreedyMeshing ||
      SynchronousMeshDelivery_)
  {
    return 0;
  }

  const auto budget_t0 = std::chrono::high_resolution_clock::now();
  auto sync_budget_exhausted = [&]() -> bool
  {
    if (max_ms <= 0.0)
    {
      return false;
    }
    return std::chrono::duration<double, std::milli>(
               std::chrono::high_resolution_clock::now() - budget_t0)
               .count() >= max_ms;
  };

  struct Candidate
  {
    glm::ivec3 coord;
    int64_t dist;
    int64_t vert_dist;
    float forward_score;
  };
  std::vector<Candidate> candidates;
  candidates.reserve(64);
  const int prefer_cy = MeshVerticalPriorityValid ? MeshVerticalPreferredCy
                                                  : MeshFocusGroundChunk.y;
  const glm::vec2 fwd_norm = glm::length(MeshForwardXz) > 0.01f
                                 ? glm::normalize(MeshForwardXz)
                                 : glm::vec2(0.0f);
  const auto attempt_limit = MeshScheduleBudget::Begin(MeshScheduleBudget::Pass::Visible,
      world.GetChunkManager().GetResidentChunkCount(), max_sync);
  world.GetChunkManager().ForEachChunk(
      [&](const UChunk &chunk)
      {
        const glm::ivec3 coord = chunk.GetCoord();
        const int64_t dist = ChunkRepairHorizontalDistance(
            {coord.x, coord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
        if (dist > MeshFocusRadiusChunks)
        {
          return;
        }
        // SoftDefer / empty GpuQuadCount placeholders still sit in GreedyCache
        // — FirstMesh must key off Drawable, not mere cache presence (213543).
        if (HasDrawableGreedyMesh(coord))
        {
          return;
        }
        if (chunk.MeshAdmission.owner == &DeferredSynchronousMeshes ||
            IsGeometryAwaitingLight(coord) ||
            (AsyncBuilder && AsyncBuilder->IsInFlight(coord)))
        {
          return;
        }
        if (ShouldDeferBakedMeshUntilLit(coord))
        {
          // Still enqueue Dirty so Pass1/async can fill once MayMesh opens —
          // silent skip left sticky holes when soft-defer was wrong/stale.
          Dirty.MarkDirtyPriority(coord);
          return;
        }
        // Skip empty air slices — they would burn sync budget before solid
        // underfeet (and get an empty GreedyCache entry either way later).
        const bool any_solid = !chunk.IsAirOnly();
        if (!any_solid)
        {
          return;
        }
        float forward_score = 0.0f;
        if (fwd_norm.x != 0.0f || fwd_norm.y != 0.0f)
        {
          const glm::vec2 to_chunk(
              static_cast<float>(int64_t(coord.x) - MeshFocusGroundChunk.x),
              static_cast<float>(int64_t(coord.z) - MeshFocusGroundChunk.z));
          if (glm::length(to_chunk) > 0.01f)
          {
            forward_score = glm::dot(glm::normalize(to_chunk), fwd_norm);
          }
        }
        // Sync hole-fill radius set by emerge (idle=focus, cruise=2).
        if (dist > SyncHoleFillRadius)
        {
          Dirty.MarkDirtyPriority(coord);
          return;
        }
        candidates.push_back(
            {coord, dist, ChunkRepairAxisDistance(coord.y, prefer_cy), forward_score});
      });
  if (candidates.empty())
  {
    return 0;
  }
  // Dist 0 first, ahead in movement direction, near player cy, then dist.
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate &a, const Candidate &b)
            {
              if (a.dist != b.dist)
              {
                return a.dist < b.dist;
              }
              if (a.forward_score != b.forward_score)
              {
                return a.forward_score > b.forward_score;
              }
              if (a.vert_dist != b.vert_dist)
              {
                return a.vert_dist < b.vert_dist;
              }
              return false;
            });

  int rebuilt = 0;
  for (const Candidate &candidate : candidates)
  {
    if (size_t(rebuilt) >= attempt_limit || sync_budget_exhausted() || SynchronousMeshDelivery_)
    {
      break;
    }
    if (!world.GetChunkManager().HasChunk(candidate.coord))
    {
      continue;
    }
    if (ShouldDeferBakedMeshUntilLit(candidate.coord))
    {
      continue;
    }
    if (TryRebuildSynchronousChunk(world, registry, candidate.coord) !=
        SynchronousRebuildResult::Processed)
      break;
    if (!SynchronousMeshDelivery_ && !IsGeometryAwaitingLight(candidate.coord))
      ActiveMeshSourceRevision.erase(candidate.coord);
    GreedyBatchesDirty = true;
    ++rebuilt;
  }
  if (rebuilt > 0)
  {
    CrossBatchesDirty = true;
    PendingMeshRevisionBump = true;
  }
  return rebuilt;
}

void UChunkMeshCache::BumpMeshRevisionIfNeeded()
{
  if (!PendingMeshRevisionBump)
  {
    return;
  }
  ++MeshRevision;
  PendingMeshRevisionBump = false;
  InvalidateVisibleList();
}
void UChunkMeshCache::InvalidateVisibleList()
{
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
  CrossBatchesDirty = true;
  LastFlatCullInputKey = {};
}
void UChunkMeshCache::SetRenderSettings(const RenderSettings &settings)
{
  const bool meshPathChanged = settings.GreedyMeshing != Render.GreedyMeshing;
  const bool lightingChanged = settings.Lighting != Render.Lighting;
  const bool meshSettingsChanged = meshPathChanged || lightingChanged ||
                                   settings.AsyncMeshing != Render.AsyncMeshing;
  if (meshSettingsChanged)
    RequestCpuSettingsRetirement();
  if (meshPathChanged || lightingChanged)
    ClearPublishedLightRefresh(true);
  if (meshSettingsChanged || settings.GpuPackedMeshing != Render.GpuPackedMeshing)
    RequestPackedSettingsRetirement();
  Render = settings;
  if (CpuSettingsRetirementPending_)
    (void)TryRetireMeshWorkForSettings(nullptr);
  if (meshPathChanged)
  {
    for (const auto &entry : Cache)
    {
      MarkDirty(entry.first);
    }
    for (const auto &entry : GreedyCache)
    {
      MarkDirty(entry.first);
    }
    InvalidateVisibleList();
    ++MeshRevision;
  }
}
void UChunkMeshCache::MarkAllDirty()
{
  PendingKeepDirtyCancellation_.reset();
  CpuSettingsRetirementPending_ = false;
  PackedSettingsRetirementPending_ = false;
  CancelPendingGpuOutsideLease(glm::ivec3(0), -1);
  ClearPublishedLightRefresh(false);
  ClearReturnedMeshResults(JobTerminalReason::SubmissionEpochChanged);
  ClearGeometryAwaitingLight(JobTerminalReason::SubmissionEpochChanged);
  DeferredSynchronousMeshes.Clear();
  BakedMeshFollowUp_.reset();
  Dirty.Clear();
  RemeshAfterApply.clear();
  // Coordinate-only repair notifications belong to the retired capture epoch.
  PendingMeshDependencyInvalidations_.clear();
  PendingStaleLightRemeshes_.clear();
  RemeshDeferredRing_.clear();
  RemeshDeferredSet_.clear();
  Cache.clear();
  FirstMeshPublicationNotice_ = nullptr;
  LastMeshPublicationNotice_ = nullptr;
  MeshPublicationNoticeCount_ = 0;
  GreedyCache.clear();
  ++GreedyCacheContentEpoch_;
  PriorLitHolds.clear();
  PriorLitHoldN = 0;
  ReconcileOrder.Clear();
  ReconcileLastRepair.clear();
  GreedyVertexCountByChunk.clear();
  GreedyVertexCountTotal = 0;
  if (auto *row = west_wet_progress::Active)
    ++row->WorldClears;
  CpuFluidSurfaceBuild.Reset();
  FluidSurfaceCache.clear();
  FluidSurfaceDirty.clear();
  ResetFluidSurfacePackReuseCache();
  Instances.clear();
  GreedyOpaqueCutoutRefs.clear();
  GreedyTransparentRefs.clear();
  MeshRevisions.Clear();
  CpuMeshRecovery.clear();
  ActiveMeshSourceRevision.clear();
  CaptureStore.BumpWorldEpoch();
  if (CaptureWorker)
  {
    CaptureWorker->CancelPending();
  }
  PendingCaptureSet_.clear();
  PendingCaptureReady_.clear();
  ++MeshRevision;
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
  InvalidateVisibleList();
}
void UChunkMeshCache::MarkAllDirtyFromWorld(const UBlockWorld &world,
                                            bool clear_existing_caches)
{
  if (clear_existing_caches)
  {
    MarkAllDirty();
  }
  world.GetChunkManager().ForEachChunk([this](const UChunk &chunk)
                                       { MarkDirty(chunk.GetCoord()); });
}
void UChunkMeshCache::RebuildAll(UBlockWorld &world, UBlockRegistry &registry)
{
  MarkAllDirtyFromWorld(world, true);
  RebuildDirtyChunks(world, registry, 10000, 10000);
  if (Render.AsyncMeshing && Render.GreedyMeshing)
  {
    EnsureAsyncBuilder();
    int guard = 0;
    while (HasPendingAsyncMeshWork() && guard++ < 64)
    {
      RebuildDirtyChunks(world, registry, 10000, 10000);
      if (!AsyncBuilder->WaitIdleFor(std::chrono::milliseconds(2000)))
      {
        CancelAsyncMeshWork();
        break;
      }
    }
  }
}

bool UChunkMeshCache::HasPendingAsyncMeshWork() const
{
  if (!DeferredSynchronousMeshes.Empty() || BakedMeshFollowUp_ || FirstMeshPublicationNotice_ ||
      PendingKeepDirtyCancellation_ || CpuSettingsRetirementPending_ ||
      (PackedSettingsRetirementPending_ && GetPendingGpuAppliesCount() != 0) ||
      (HasGpuDeliveryOwner()) ||
      !ReturnedMeshResults_.empty() || SynchronousMeshDelivery_ ||
      !GeometryAwaitingLight_.empty() ||
      !PublishedLightRefreshPending_.empty())
    return true;
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return false;
  }
  return AsyncBuilder->HasPendingWork();
}

bool UChunkMeshCache::HasAsyncInflightInHorizontalRadius(
    glm::ivec3 center_ground_chunk, int radius_chunks) const
{
  for (const auto *notice = FirstMeshPublicationNotice_; notice; notice = notice->next)
    if (std::max(std::abs(notice->coord.x - center_ground_chunk.x),
                 std::abs(notice->coord.z - center_ground_chunk.z)) <= radius_chunks)
      return true;
  for (const auto &[coord, ticket] : PublishedLightRefreshPending_)
    if (std::max(std::abs(coord.x - center_ground_chunk.x),
                 std::abs(coord.z - center_ground_chunk.z)) <= radius_chunks)
      return true;
  for (const auto &entry : GeometryAwaitingLight_)
    if (std::max(std::abs(entry.first.x - center_ground_chunk.x),
                 std::abs(entry.first.z - center_ground_chunk.z)) <=
        radius_chunks)
      return true;
  if (SynchronousMeshDelivery_)
  {
    const auto coord = SynchronousMeshDelivery_->coord;
    if (std::max(std::abs(coord.x - center_ground_chunk.x),
                 std::abs(coord.z - center_ground_chunk.z)) <= radius_chunks)
      return true;
  }
  if (HasGpuDeliveryOwner())
  {
    const auto coord = GpuDelivery_->pending.coord;
    if (std::max(std::abs(coord.x - center_ground_chunk.x),
                 std::abs(coord.z - center_ground_chunk.z)) <= radius_chunks)
      return true;
  }
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return false;
  }
  for (const auto &result : ReturnedMeshResults_)
    if (std::max(std::abs(result.coord.x - center_ground_chunk.x),
                 std::abs(result.coord.z - center_ground_chunk.z)) <= radius_chunks)
      return true;
  return AsyncBuilder->HasInflightInHorizontalRadius(center_ground_chunk,
                                                     radius_chunks);
}

bool UChunkMeshCache::FindFirstUndrawableAsyncMeshInHorizontalBand(
    glm::ivec3 center_ground_chunk, int radius_chunks, int min_cy, int max_cy,
    glm::ivec3 &out_coord, bool &out_completed) const
{
  if (SynchronousMeshDelivery_)
  {
    const auto coord = SynchronousMeshDelivery_->coord;
    const int distance = std::max(std::abs(coord.x - center_ground_chunk.x),
                                  std::abs(coord.z - center_ground_chunk.z));
    if (distance <= radius_chunks && coord.y >= min_cy && coord.y <= max_cy &&
        !HasDrawableGreedyMesh(coord))
    {
      out_coord = coord;
      out_completed = true;
      return true;
    }
  }
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return false;
  }
  for (const auto &result : ReturnedMeshResults_)
  {
    const auto coord = result.coord;
    const int distance = std::max(std::abs(coord.x - center_ground_chunk.x),
                                  std::abs(coord.z - center_ground_chunk.z));
    if (distance <= radius_chunks && coord.y >= min_cy && coord.y <= max_cy &&
        !HasDrawableGreedyMesh(coord))
    {
      out_coord = coord;
      out_completed = true;
      return true;
    }
  }
  return AsyncBuilder->FindFirstUndrawableInflightInHorizontalBand(
      center_ground_chunk, radius_chunks, min_cy, max_cy,
      [this](glm::ivec3 coord) { return HasDrawableGreedyMesh(coord); },
      out_coord, out_completed);
}

bool UChunkMeshCache::HasUnsatisfiedDirtyInHorizontalRadiusBand(
    glm::ivec3 center_chunk, int radius_chunks, int min_cy, int max_cy) const
{
  if (radius_chunks < 0 || min_cy > max_cy)
  {
    return false;
  }
  for (const glm::ivec3 coord : Dirty.Pending())
  {
    const int horiz = std::max(std::abs(coord.x - center_chunk.x),
                               std::abs(coord.z - center_chunk.z));
    if (horiz <= radius_chunks && coord.y >= min_cy && coord.y <= max_cy &&
        !HasMeshSatisfyingColumnReady(coord))
    {
      return true;
    }
  }
  return false;
}

void UChunkMeshCache::WaitForAsyncMeshIdle()
{
  if (Render.AsyncMeshing && Render.GreedyMeshing && AsyncBuilder)
  {
    AsyncBuilder->WaitIdle();
  }
}

bool UChunkMeshCache::WaitForAsyncMeshIdleFor(
    const std::chrono::milliseconds timeout)
{
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return true;
  }
  return AsyncBuilder->WaitIdleFor(timeout);
}

void UChunkMeshCache::CancelAsyncMeshWork()
{
  PendingKeepDirtyCancellation_.reset();
  CpuSettingsRetirementPending_ = false;
  PackedSettingsRetirementPending_ = false;
  RetireCaptureRequests({glm::ivec3(0), -1});
  CancelPendingGpuOutsideLease(glm::ivec3(0), -1);
  ClearPublishedLightRefresh(false);
  ClearReturnedMeshResults(JobTerminalReason::SubmissionEpochChanged);
  ClearGeometryAwaitingLight(JobTerminalReason::SubmissionEpochChanged);
  DeferredSynchronousMeshes.Clear();
  BakedMeshFollowUp_.reset();
  Dirty.Clear();
  ActiveMeshSourceRevision.clear();
  RemeshAfterApply.clear();
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return;
  }
  AsyncBuilder->CancelPending();
}

void UChunkMeshCache::CancelAsyncInFlightKeepDirty()
{
  CancelAsyncInFlightKeepDirty(glm::ivec3(0), /*keep_horiz_lease=*/-1);
}

bool UChunkMeshCache::KeepDirtyCancellation::Outside(glm::ivec3 coord) const
{
  return radius < 0 ||
         std::max(ChunkRepairAxisDistance(coord.x, focus.x), ChunkRepairAxisDistance(coord.z, focus.z)) > radius;
}

bool UChunkMeshCache::MeshDeliveryIsApplying() const
{
  return MeshCompletionBatchApplying_ || SynchronousMeshDeliveryApplying_ ||
         ApplyingAwaitingLight_ || (GpuDelivery_ && GpuDelivery_->applying);
}

bool UChunkMeshCache::MeshPublicationHasPendingRetirement(glm::ivec3 coord) const
{
  return CpuSettingsRetirementPending_ ||
         (PendingKeepDirtyCancellation_ && PendingKeepDirtyCancellation_->Outside(coord));
}

void UChunkMeshCache::RetireCaptureRequests(const KeepDirtyCancellation &request)
{
  if (CaptureWorker && request.radius < 0)
    CaptureWorker->CancelPending();
  for (auto it = PendingCaptureSet_.begin(); it != PendingCaptureSet_.end();)
  {
    const auto coord = it->first;
    if (!request.Outside(coord))
    {
      ++it;
      continue;
    }
    if (CaptureWorker && request.radius >= 0)
      CaptureWorker->CancelCoord(coord);
    CaptureStore.Invalidate(coord);
    it = PendingCaptureSet_.erase(it);
  }
  for (auto it = PendingCaptureReady_.begin(); it != PendingCaptureReady_.end();)
  {
    if (request.Outside(it->first))
    {
      CaptureStore.Invalidate(it->first);
      it = PendingCaptureReady_.erase(it);
    }
    else
      ++it;
  }
}

void UChunkMeshCache::CancelAsyncInFlightKeepDirty(
    glm::ivec3 focus_ground_chunk, int keep_horiz_lease)
{
  PendingKeepDirtyCancellation_ = KeepDirtyCancellation{focus_ground_chunk, keep_horiz_lease};
  if (TryCancelMeshWorkKeepingDirty(*PendingKeepDirtyCancellation_))
    PendingKeepDirtyCancellation_.reset();
}

bool UChunkMeshCache::TryCancelMeshWorkKeepingDirty(const KeepDirtyCancellation &request,
                                                        const UBlockWorld *world)
{
  if (MeshDeliveryIsApplying())
    return false;
  // Every retired owner must have its repair ready before the builder revokes
  // worker receipts. The old queues and Dirty lanes stay live on refusal.
  auto *motion = DirtyMotionDomain::observer;
  if (motion)
    motion->Begin(Dirty, {ActiveMeshSourceRevision.size(), PendingCaptureSet_.size(),
        PendingCaptureReady_.size(), GeometryAwaitingLight_.size(), ReturnedMeshResults_.size(),
        size_t(bool(SynchronousMeshDelivery_)), PendingGpuApplies.size(), size_t(HasGpuDeliveryOwner())});
  std::optional<UChunkDirtySet> replacement;
  const auto stage = [&](glm::ivec3 coord)
  {
    if (!request.Outside(coord) || (world && !world->GetChunkManager().HasChunk(coord)))
      return;
    const auto &target = replacement ? *replacement : Dirty;
    if (target.IsFirstMesh(coord))
      return;
    if (!replacement)
      replacement.emplace(Dirty);
    replacement->MarkDirtyPriority(coord);
    if (motion) motion->Check(*replacement, true);
  };
  try
  {
    for (const auto &entry : ActiveMeshSourceRevision)
      stage(entry.first);
    for (const auto &entry : PendingCaptureSet_)
      stage(entry.first);
    for (const auto &entry : PendingCaptureReady_)
      stage(entry.first);
    for (const auto &entry : GeometryAwaitingLight_)
      stage(entry.first);
    for (const auto &result : ReturnedMeshResults_)
      stage(result.coord);
    if (SynchronousMeshDelivery_)
      stage(SynchronousMeshDelivery_->coord);
    for (const auto &entry : PendingGpuApplies)
      stage(entry.coord);
    if (HasGpuDeliveryOwner())
      stage(GpuDelivery_->pending.coord);
    if (AsyncBuilder)
      AsyncBuilder->CancelPendingOutsideHorizontalRadius(request.focus, request.radius);
  }
  catch (const std::bad_alloc &)
  {
    if (motion)
    {
      motion->refused = true;
      if (replacement) motion->Check(*replacement, true);
      motion->Check(Dirty, false);
    }
    return false;
  }
  if (replacement)
    Dirty = std::move(*replacement);
  for (auto it = PublishedLightRefreshPending_.begin(); it != PublishedLightRefreshPending_.end();)
  {
    const auto coord = (it++)->first;
    if (request.Outside(coord))
      RetirePublishedLightRefreshToStaleLight(coord);
  }
  RetireCaptureRequests(request);
  for (auto it = GeometryAwaitingLight_.begin(); it != GeometryAwaitingLight_.end();)
  {
    const auto coord = (it++)->first;
    if (request.Outside(coord))
      DropGeometryAwaitingLight(coord, JobTerminalReason::SubmissionEpochChanged);
  }
  if (SynchronousMeshDelivery_ && request.Outside(SynchronousMeshDelivery_->coord))
    ClearSynchronousMeshDelivery();
  ReturnedMeshResults_.erase(std::remove_if(ReturnedMeshResults_.begin(),
      ReturnedMeshResults_.end(), [&](const auto &result)
      {
        if (!request.Outside(result.coord))
          return false;
        if (result.jobId)
          UJobStageTrace::NoteTerminal(result.stageTrace, JobStage::Cancelled,
                                       JobTerminalReason::SubmissionEpochChanged);
        return true;
      }), ReturnedMeshResults_.end());
  CancelPendingGpuOutsideLease(request.focus, request.radius);
  for (auto it = ActiveMeshSourceRevision.begin(); it != ActiveMeshSourceRevision.end();)
    it = request.Outside(it->first) ? ActiveMeshSourceRevision.erase(it) : std::next(it);
  RemeshAfterApply.clear();
  if (motion)
  {
    motion->Check(Dirty, false);
    motion->committed = true;
  }
  return true;
}

void UChunkMeshCache::CancelInFlightOutsideHorizontalRadius(
    glm::ivec3 focus_ground_chunk, int radius_chunks, int keep_horiz_lease)
{
  if (radius_chunks < 0)
  {
    return;
  }
  // A relight repair can be outside the temporarily-shrunk render radius while
  // still lying in the protected visual ring. Dropping Active ownership there
  // makes its otherwise-valid async result fail with NoActiveOwner; the durable
  // debt then re-admits it and repeats the same work. Keep only those exact
  // stale-light tickets leased, and only through the bounded repair ring.
  const int stale_light_lease =
      std::max(radius_chunks, RelightFifoTrimProtectHoriz());
  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  const auto keep_stale_light_debt =
      [&](glm::ivec3 coord, int64_t horiz, const char *stage)
  {
    const bool keep =
        horiz <= stale_light_lease && HasPendingStaleLightRemesh(coord);
    if (keep && audit_relight)
    {
      CubatariumLogInfo("RelightAudit",
                        "stale_light_debt event=cancel_lease coord=(" +
                            std::to_string(coord.x) + "," +
                            std::to_string(coord.y) + "," +
                            std::to_string(coord.z) + ") stage=" + stage +
                            " horiz=" + std::to_string(horiz) +
                            " radius=" + std::to_string(radius_chunks) +
                            " protect=" + std::to_string(stale_light_lease));
    }
    return keep;
  };
  std::vector<glm::ivec3> outside;
  outside.reserve(ActiveMeshSourceRevision.size());
  for (const auto &entry : ActiveMeshSourceRevision)
  {
    const glm::ivec3 &coord = entry.first;
    const auto horiz = std::max(ChunkRepairAxisDistance(coord.x, focus_ground_chunk.x),
                               ChunkRepairAxisDistance(coord.z, focus_ground_chunk.z));
    if (horiz <= keep_horiz_lease)
    {
      continue;
    }
    if (keep_stale_light_debt(coord, horiz, "mesh"))
    {
      continue;
    }
    if (horiz > radius_chunks)
    {
      outside.push_back(coord);
    }
  }
  for (const auto &[coord, ticket] : PublishedLightRefreshPending_)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(coord.x, focus_ground_chunk.x),
                               ChunkRepairAxisDistance(coord.z, focus_ground_chunk.z));
    if (horiz > keep_horiz_lease && horiz > radius_chunks &&
        !keep_stale_light_debt(coord, horiz, "physical_field"))
      outside.push_back(coord);
  }
  if (SynchronousMeshDelivery_ && !SynchronousMeshDeliveryRegistered_)
  {
    const auto coord = SynchronousMeshDelivery_->coord;
    const auto distance = std::max(ChunkRepairAxisDistance(coord.x, focus_ground_chunk.x),
                                  ChunkRepairAxisDistance(coord.z, focus_ground_chunk.z));
    if (distance > keep_horiz_lease && distance > radius_chunks)
      outside.push_back(coord);
  }
  for (const glm::ivec3 &coord : outside)
  {
    RetirePublishedLightRefreshToStaleLight(coord);
    DropGeometryAwaitingLight(coord);
    if (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord)
      Dirty.MarkDirtyPriority(coord);
    DropReturnedMeshResult(coord);
    DropGpuDelivery(coord);
    // Retire the exact CPU job too. Leaving it accepted after dropping Active
    // makes a late first mesh re-create dirty demand through NoActiveOwner.
    // Protected leases were excluded above; returning demand gets a fresh job.
    if (AsyncBuilder)
      AsyncBuilder->ForgetInflight(coord);
    ActiveMeshSourceRevision.erase(coord);
    RemeshAfterApply.erase(coord);
  }
  // Phase 2: destroy kicked fences / free staging outside focus — do not
  // touch live ChunkToSlot (only staging via FreeSlotByIndex).
  // Cancellation retires existing work; it must never initialize a new GPU
  // pipeline (including when the selected producer is entirely CPU-based).
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(it->coord.x, focus_ground_chunk.x),
                               ChunkRepairAxisDistance(it->coord.z, focus_ground_chunk.z));
    if (horiz <= keep_horiz_lease || horiz <= radius_chunks ||
        keep_stale_light_debt(it->coord, horiz, "gpu_apply"))
    {
      ++it;
      continue;
    }
    ReleasePendingGpuTicket(*it);
    GpuExtractInFlight.erase(it->coord);
    it = PendingGpuApplies.erase(it);
    TouchPendingGpuIndex();
  }
}

bool UChunkMeshCache::CommitGpuMeshResult(
    const UBlockWorld &world, UBlockRegistry &registry, glm::ivec3 coord,
    uint64_t source_revision, GpuMeshProcessResult &&gpu_result,
    std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &&cross_centers,
    bool accepted_input_stale, uint64_t source_light_revision,
    bool has_source_light_revision, BoundaryOverlayState boundary_overlay,
    bool accepted_geom_stale, JobStageSpan job_trace,
    const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *source_stamps,
    SectionGeometryRenderInputs source_geometry,
    std::optional<SectionRenderLightSnapshot> source_light,
    uint64_t source_world_epoch,
    std::unique_ptr<UPipelineCreditGuard> &&result_credit,
    const std::array<uint64_t, kChunkMeshNeighborStampCount>
        *source_light_signatures,
    MeshLightInputs light_inputs, uint64_t capture_policy_generation,
    bool *defer_delivery, const bool *cancelled)
{
  (void)registry;
  (void)source_revision;
  if (const char *trace_env = []() -> const char *
      {
        static const char *const v = std::getenv("CUBA_TRACE_CHUNK");
        return v;
      }())
  {
    int tx = 0, ty = 0, tz = 0;
    if (std::sscanf(trace_env, "%d,%d,%d", &tx, &ty, &tz) == 3 &&
        coord == glm::ivec3(tx, ty, tz))
    {
      const UChunk *tc = world.GetChunkManager().GetChunk(coord);
      std::ostringstream message;
      message << "gpu_commit coord=(" << tx << "," << ty << "," << tz
              << ") sourceRev=" << source_revision
              << " srcLight=" << source_light_revision
              << " hasSrcLight=" << has_source_light_revision
              << " nowLight=" << (tc ? tc->GetLightFieldRevision() : 0)
              << " acceptedStale=" << accepted_input_stale
              << " acceptedGeomStale=" << accepted_geom_stale
              << " quads=" << gpu_result.quadCount
              << " slot=" << gpu_result.slotKey.Index()
              << " allocation=" << gpu_result.slotKey.Generation()
              << " darkFace=" << gpu_result.hasFullyDarkFace
              << " litFace=" << gpu_result.hasLitDrawableFace
              << " preview=" << gpu_result.provisionalLightPreview;
      CubatariumLogInfo("ChunkTrace", message.str());
    }
  }
  const auto note_terminal = [&](JobTerminalReason reason, uint8_t outcome = 0)
  {
    if (job_trace.job_id == 0)
    {
      return;
    }
    JobStageSpan span = job_trace;
    span.cx = coord.x;
    span.cy = coord.y;
    span.cz = coord.z;
    span.outcome = outcome;
    span.desired_geom_rev = MeshRevisions.Current(coord);
    if (!span.world_epoch)
      span.world_epoch = CaptureStore.WorldEpoch();
    if (const UChunk *chunk = world.GetChunkManager().GetChunk(coord))
    {
      span.desired_light_rev = chunk->GetLightFieldRevision();
    }
    const auto published = GreedyCache.find(coord);
    if (published != GreedyCache.end())
    {
      span.published_geom_rev = published->second.PublishRevs.geom_rev;
      span.published_light_rev = published->second.PublishRevs.light_rev;
    }
    UJobStageTrace::NoteTerminal(span, JobStage::Retired, reason);
  };
  const auto slot_key = gpu_result.slotKey;
  const bool awaiting_light = defer_delivery && IsApplyingAwaitingLight(coord);
  const auto release_candidate = [&]()
  {
    if (GpuPipeline)
      GpuPipeline->GetAllocator().ReleaseStagingSlot(slot_key);
  };
  const auto release_active = [&]()
  {
    if (!defer_delivery)
      return;
    const auto active = ActiveMeshSourceRevision.find(coord);
    if (active != ActiveMeshSourceRevision.end() && active->second == source_revision)
      ActiveMeshSourceRevision.erase(active);
  };
  const auto mark_priority = [&]()
  {
    if (awaiting_light)
    {
      *defer_delivery = !TryTransferMeshRetryToDirty(world, coord, true);
      return;
    }
    release_active();
    MarkDirtyPriority(coord);
  };
  const auto requeue_priority = [&](MeshRevisionBumpReason reason)
  {
    if (awaiting_light)
    {
      *defer_delivery = !TryTransferMeshRetryToDirty(world, coord);
      return;
    }
    release_active();
    RequeueDirtyPriority(coord, reason);
  };
  const auto reject_waiting = [&](bool allocation_refused)
  {
    if (defer_delivery)
    {
      if (allocation_refused || awaiting_light || !TryTransferMeshRetryToDirty(world, coord))
      {
        *defer_delivery = true;
        return;
      }
      CaptureStore.Invalidate(coord);
      release_candidate();
    }
    else
    {
      release_candidate();
      mark_priority();
    }
    note_terminal(JobTerminalReason::PublicationRejected,
                  static_cast<uint8_t>(InstallResult::RejectedRetryable));
  };
  if (!MeshCaptureOwnerStillCurrent(world, source_world_epoch,
                                    capture_policy_generation, light_inputs))
  {
    release_candidate();
    note_terminal(JobTerminalReason::SubmissionEpochChanged);
    return false;
  }
  if (GpuPipeline && (gpu_result.slotIndex >= 0 || gpu_result.quadCount > 0) &&
      (slot_key.Index() != gpu_result.slotIndex ||
       !GpuPipeline->GetAllocator().OwnsStagingSlot(slot_key)))
  {
    note_terminal(JobTerminalReason::GpuPipelineFailed);
    requeue_priority(MeshRevisionBumpReason::PriorityWorldCoreRepair);
    return false;
  }
  if (!world.GetChunkManager().HasChunk(coord))
  {
    if (GpuPipeline && gpu_result.slotIndex >= 0)
    {
      release_candidate();
    }
    note_terminal(JobTerminalReason::ChunkNotResident);
    return false;
  }
  std::optional<SectionNoSurfaceProof> no_surface;
  if (gpu_result.quadCount == 0 && !HasCrossInstances(cross_centers) &&
      source_world_epoch != 0 &&
      source_world_epoch == CaptureStore.WorldEpoch() &&
      GeometryMatchesSourceStamps(source_stamps, source_geometry))
    no_surface = UGreedyMesher::CaptureNoSurface(
        world, coord, registry, registry.GetDefinitionsCatalogSnapshot());
  const bool verified_no_surface =
      no_surface && no_surface->Matches(source_geometry);
  const bool defer_until_lit = ShouldDeferBakedMeshUntilLit(coord);
  const bool had_mesh = HasDrawableGreedyMesh(coord);
  const bool had_lit_mesh = had_mesh && ChunkHasLitDrawableFace(coord);
  const bool had_live_lit_gpu =
      ChunkHasLiveGpuDraw(coord) && ChunkHasLitDrawableFace(coord);
  const int prior_lit_age_ms = GetPriorLitHoldAgeMs(coord);
  const UChunk *source_chunk = world.GetChunkManager().GetChunk(coord);
  const ChunkRenderDemandRecord *slice_demand =
      GetRenderDemandStore().Find(coord);
  const uint64_t current_incarnation = ChunkIncarnationAt(world, coord);
  const bool demand_identity_current =
      source_chunk && slice_demand &&
      slice_demand->world_epoch == CaptureStore.WorldEpoch() &&
      slice_demand->incarnation == current_incarnation;
  std::optional<MeshBuildResult> physical_geometry;
  std::optional<SectionRenderLightSnapshot> current;
  bool light_settled = false;
  try
  {
    if (PrepareRenderLight && Render.Lighting == LightingMode::Full &&
        source_revision == MeshRevisions.Current(coord))
    {
      auto &geometry = physical_geometry.emplace();
      geometry.coord = coord;
      geometry.sourceRevision = source_revision;
      geometry.sourceWorldEpoch = source_world_epoch;
      geometry.sourceCaptureGeneration = capture_policy_generation;
      geometry.lightInputs = light_inputs;
      geometry.jobId = job_trace.job_id;
      geometry.stageTrace = job_trace;
      geometry.InputStampsValid = source_stamps != nullptr;
      if (source_stamps)
        geometry.InputStamps = *source_stamps;
      if (source_light_signatures)
        geometry.InputLightHaloSignatures = *source_light_signatures;
      geometry.InputCatalog = source_geometry.catalog;
      geometry.GeometryInputs = source_geometry;
      geometry.BoundaryOverlay = boundary_overlay;
      if (!IsCurrentPhysicalGeometry(world, registry, geometry))
        physical_geometry.reset();
    }
    if (physical_geometry && !verified_no_surface)
      current = world.CaptureRenderLightSnapshot(coord);
    if (has_source_light_revision || current)
      light_settled = LightSettlementMatchesCurrentCalculation(
          slice_demand, source_chunk, CaptureStore.WorldEpoch(), world,
          registry.GetDefinitionsCatalogSnapshot());
  }
  catch (const std::bad_alloc &)
  {
    if (!defer_delivery)
      throw;
    *defer_delivery = true;
    return false;
  }
  const auto retain_candidate = [&](bool &allocation_refused)
  {
    if (awaiting_light)
      return false;
    auto &geometry = *physical_geometry;
    geometry.crossCenters = std::move(cross_centers);
    geometry.RenderLight = source_light;
    geometry.ProvisionalLightPreview = gpu_result.provisionalLightPreview;
    geometry.ResultCredit = std::move(result_credit);
    if (RetainGeometryAwaitingLight(world, registry, std::move(geometry),
                                    &gpu_result, &allocation_refused))
      return true;
    cross_centers = std::move(geometry.crossCenters);
    result_credit = std::move(geometry.ResultCredit);
    return false;
  };
  if (physical_geometry && !verified_no_surface)
  {
    if (!current || !current->MatchesGeometry(source_geometry) ||
        !light_settled)
    {
      bool allocation_refused = false;
      if (!retain_candidate(allocation_refused))
        reject_waiting(allocation_refused);
      return false;
    }
    source_light = current;
    source_light_revision = source_chunk->GetLightFieldRevision();
    has_source_light_revision = true;
    gpu_result.provisionalLightPreview = false;
    accepted_input_stale = false;
    accepted_geom_stale = false;
    // Full physical shaders sample the validated field, not baked attributes.
    gpu_result.hasFullyDarkFace = false;
    gpu_result.hasLitDrawableFace =
        gpu_result.quadCount > 0 || HasCrossInstances(cross_centers);
  }
  // SoftDefer is column-wide; an exact slice can be settled while another Y
  // slice still owns PendingLight. Permit this dark candidate only when all
  // publication revisions and the explicit per-slice settlement agree.
  const bool current_computed_candidate =
      has_source_light_revision &&
      MeshCandidateMatchesSettledDemand(
          !accepted_input_stale, demand_identity_current,
          light_settled,
          source_revision, MeshRevisions.Current(coord),
          slice_demand ? slice_demand->desired_geom_rev : 0,
          source_light_revision,
          source_chunk ? source_chunk->GetLightFieldRevision() : 0,
          slice_demand ? slice_demand->settled_light_rev : 0,
          slice_demand ? slice_demand->desired_light_rev : 0);
  const bool settled_current_dark_candidate =
      gpu_result.hasFullyDarkFace && !gpu_result.hasLitDrawableFace &&
      (!boundary_overlay.active ||
       boundary_overlay.missingNeighborFaces == 0) &&
      current_computed_candidate;
  if (!had_mesh && !gpu_result.provisionalLightPreview &&
      !current_computed_candidate && !verified_no_surface)
  {
    // A normal first publication has no certified predecessor to retain.
    // Never let stale-accept policy promote a formerly current capture after
    // its inputs changed in flight. The returned candidate owns its exact
    // slot and credits until the current work obligation has a new owner.
    if (defer_delivery)
    {
      if (!TryTransferMeshRetryToDirty(world, coord))
      {
        *defer_delivery = true;
        return false;
      }
      CaptureStore.Invalidate(coord);
    }
    if (GpuPipeline && gpu_result.slotIndex >= 0)
      release_candidate();
    if (!defer_delivery)
    {
      if (kChunkDemandShadow())
        GetRenderDemandStore().NoteInstallResult(
            coord, InstallResult::RejectedRetryable, 0, 0,
            DemandActiveAttemptId(GetRenderDemandStore(), coord));
      requeue_priority(MeshRevisionBumpReason::PriorityWorldCoreRepair);
    }
    note_terminal(JobTerminalReason::PublicationRejected,
                  static_cast<uint8_t>(InstallResult::RejectedRetryable));
    return false;
  }
  // Sysreset v6: geom-stale Accept must not Retain dark over prior lit.
  if (ShouldRejectDarkOnGeomStaleAccept(
          gpu_result.hasFullyDarkFace && !gpu_result.hasLitDrawableFace,
          accepted_geom_stale, had_lit_mesh, had_live_lit_gpu))
  {
    const bool keep_lit_hold = ShouldRetainPriorLitOverUnlitCandidate(
        had_lit_mesh, had_live_lit_gpu, true, prior_lit_age_ms);
    bool inserted_hold = false;
    bool admitted = true;
    try
    {
      // Reserve bookkeeping without aging the hold on failed deliveries.
      if (keep_lit_hold)
        inserted_hold = PriorLitHolds.try_emplace(coord).second;
      if (Dirty.Contains(coord))
        RequestRemeshAfterApply(coord);
      else if (defer_delivery)
        admitted = TryTransferMeshRetryToDirty(world, coord, /*bump_revision=*/true);
      else
        mark_priority();
    }
    catch (const std::bad_alloc &)
    {
      if (!defer_delivery)
      {
        if (inserted_hold)
          PriorLitHolds.erase(coord);
        release_candidate();
        throw;
      }
      admitted = false;
    }
    if (!admitted)
    {
      if (inserted_hold)
        PriorLitHolds.erase(coord);
      *defer_delivery = true;
      return false;
    }
    if (keep_lit_hold)
      NotePriorLitHold(coord);
    CaptureStore.Invalidate(coord);
    release_candidate();
    note_terminal(JobTerminalReason::DarkMeshRejected);
    return false;
  }
  // N04 I3t: accepted stale on prior drawable — keep prior sole live image;
  // queue ordinary Dirty refresh (do not Bind wrong bake / clear batches).
  // SoT 100303: never hold without drawable (empty spoof → SoftDefer hole).
  {
    const bool has_drawable = had_mesh;
    const auto git = GreedyCache.find(coord);
    const bool gpu_resident =
        git != GreedyCache.end() && git->second.GpuResident;
    const bool pipe_has_mesh =
        GpuPipeline != nullptr && GpuPipeline->HasGpuMesh(coord);
    if (IsI3tEmptySpoofHoldSkipped(accepted_input_stale, has_drawable,
                                   gpu_resident, pipe_has_mesh))
    {
      ++I3tHoldEmptySpoofN;
    }
    if (ShouldI3tHoldPriorOnAcceptedStale(accepted_input_stale, has_drawable,
                                          gpu_resident, pipe_has_mesh))
    {
      if (GpuPipeline && gpu_result.slotIndex >= 0)
      {
        release_candidate();
      }
      // Sysreset v3 D4: light-accepted drawable Retain — no Dirty, no FaceDebt.
      ++MeshApplyStaleAcceptedRefreshCount;
      // RetainedPrior: not a published Completed — callers must not
      // ++Completed. A21 P2.6: Retain must keep successor demand (geom/light
      // desire).
      if (kChunkDemandShadow())
      {
        uint64_t succ_geom = 0;
        uint64_t succ_light = 0;
        if (const UChunk *ch = world.GetChunkManager().GetChunk(coord))
        {
          succ_geom = GetChunkMeshRevision(coord);
          succ_light = ch->GetLightFieldRevision();
        }
        UChunkRenderDemandStore &demand = GetRenderDemandStore();
        demand.BindIdentity(coord, CaptureStore.WorldEpoch(),
                            ChunkIncarnationAt(world, coord));
        const uint64_t attempt_id = DemandActiveAttemptId(demand, coord);
        demand.NoteInstallResult(coord,
                                 InstallResult::RetainedAwaitingSuccessor,
                                 /*published_geom_rev=*/0,
                                 /*published_light_rev=*/0, attempt_id);
        {
          JobStageSpan span{};
          span.cx = coord.x;
          span.cy = coord.y;
          span.cz = coord.z;
          span.stage = JobStage::Published;
          span.outcome =
              static_cast<uint8_t>(InstallResult::RetainedAwaitingSuccessor);
          span.terminal_reason = JobTerminalReason::SoftDeferPriorMeshRetained;
          span.job_id = job_trace.job_id;
          span.created_ms = job_trace.created_ms;
          span.attempt_id =
              job_trace.job_id != 0 ? job_trace.attempt_id : attempt_id;
          span.source_geom_rev = source_revision;
          span.source_light_rev =
              has_source_light_revision ? source_light_revision : 0;
          (void)StampChunkRenderDemandTrace(span, demand, coord);
          if (job_trace.job_id != 0)
          {
            NoteMeshJobStage(
                span, JobStage::Published,
                static_cast<uint8_t>(InstallResult::RetainedAwaitingSuccessor));
          }
          else
          {
            UJobStageTrace::Note(span);
          }
        }
        (void)demand.NoteDemand(coord, succ_geom, succ_light,
                                /*desired_coverage_gen=*/0, /*now_ms=*/0.0,
                                CaptureStore.WorldEpoch(),
                                ChunkIncarnationAt(world, coord));
      }
      note_terminal(JobTerminalReason::SoftDeferPriorMeshRetained);
      return false;
    }
  }
  if (ShouldRejectDarkMeshCommit(gpu_result.hasFullyDarkFace &&
                                     !gpu_result.hasLitDrawableFace,
                                 defer_until_lit && had_mesh, had_lit_mesh,
                                 had_live_lit_gpu, prior_lit_age_ms) &&
      !settled_current_dark_candidate &&
      !(gpu_result.provisionalLightPreview && !had_mesh))
  {
    const bool expired_lit_hold = ShouldPublishedEmptyAfterPriorLitExpire(
        had_lit_mesh, had_live_lit_gpu, true, prior_lit_age_ms);
    if (expired_lit_hold && defer_delivery)
    {
      // Keep the slot and the age decision while notification or admission
      // is refused. A successful notification belongs to this delivery.
      try
      {
        if (!gpu_result.expiredLitFaceDebtDelivered)
        {
          NoteFaceDebt(coord);
          gpu_result.expiredLitFaceDebtDelivered = true;
        }
      }
      catch (const std::bad_alloc &)
      {
        *defer_delivery = true;
        return false;
      }
      if ((cancelled && *cancelled) || PackedSettingsRetirementPending_ ||
          MeshPublicationHasPendingRetirement(coord) ||
          !TryTransferMeshRetryToDirty(world, coord, /*bump_revision=*/true))
      {
        *defer_delivery = true;
        return false;
      }
      ClearPriorLitHoldAge(coord);
      CaptureStore.Invalidate(coord);
      release_candidate();
      note_terminal(JobTerminalReason::DarkMeshRejected,
                    static_cast<uint8_t>(InstallResult::RejectedRetryable));
      return false;
    }
    const auto note_rejected_demand = [&]()
    {
      if (!kChunkDemandShadow())
        return;
      UChunkRenderDemandStore &demand = GetRenderDemandStore();
      demand.BindIdentity(coord, CaptureStore.WorldEpoch(),
                          ChunkIncarnationAt(world, coord));
      const uint64_t attempt_id = DemandActiveAttemptId(demand, coord);
      const auto prior = GreedyCache.find(coord);
      demand.NoteInstallResult(coord, InstallResult::RejectedRetryable,
                               prior != GreedyCache.end() ? prior->second.PublishRevs.geom_rev : 0ull,
                               prior != GreedyCache.end() ? prior->second.PublishRevs.light_rev : 0ull,
                               attempt_id);
    };
    const bool retain_lit_hold = ShouldRetainPriorLitOverUnlitCandidate(
        had_lit_mesh, had_live_lit_gpu, true, prior_lit_age_ms);
    const bool stage_lit_hold = retain_lit_hold && defer_delivery;
    if (stage_lit_hold)
    {
      bool inserted_hold = false;
      try
      {
        inserted_hold = PriorLitHolds.try_emplace(coord).second;
        note_rejected_demand();
      }
      catch (const std::bad_alloc &)
      {
        if (inserted_hold)
          PriorLitHolds.erase(coord);
        *defer_delivery = true;
        return false;
      }
    }
    // Free staging only — FreeChunk(coord) would drop the live lit mesh that
    // ProcessSnapshot used to overwrite in-place (opaque collapse 213543).
    if (GpuPipeline && gpu_result.slotIndex >= 0)
    {
      release_candidate();
    }
    if (retain_lit_hold)
    {
      NotePriorLitHold(coord);
    }
    else if (expired_lit_hold)
    {
      ClearPriorLitHoldAge(coord);
      NoteFaceDebt(coord);
      mark_priority();
    }
    else
    {
      ClearPriorLitHoldAge(coord);
    }
    const bool remesh_after = RemeshAfterApply.erase(coord) > 0;
    if (!had_mesh && OnLitPendingNeeded)
    {
      OnLitPendingNeeded(coord);
    }
    else if (ShouldMarkDirtyAfterDarkSoftDeferReject(remesh_after, had_mesh))
    {
      mark_priority();
    }
    if (!stage_lit_hold)
      note_rejected_demand();
    note_terminal(JobTerminalReason::DarkMeshRejected,
                  static_cast<uint8_t>(InstallResult::RejectedRetryable));
    return false;
  }

  // A32 S3: validate BEFORE bind/resident mutate; reject keeps prior.
  // A34: observational dark ≠ LightInvalid (MeshLitGate first-mesh OK).
  {
    ArtifactManifest got{};
    ArtifactManifest expected{};
    got.source_geom_rev = source_revision;
    uint64_t prior_light = 0;
    uint64_t prior_geom = 0;
    uint64_t prior_pub_light = 0;
    const auto pit0 = GreedyCache.find(coord);
    if (pit0 != GreedyCache.end())
    {
      prior_light = pit0->second.MeshedLightRevision;
      prior_geom = pit0->second.PublishRevs.geom_rev;
      prior_pub_light = pit0->second.PublishRevs.light_rev;
    }
    got.source_light_rev =
        has_source_light_revision ? source_light_revision : prior_light;
    expected = got;
    ClearObservationalDarkFromLightValid(got, expected);
    PublicationEpochs draw{};
    draw.artifact_generation = source_revision;
    PublicationEpochs live{};
    live.artifact_generation = prior_geom;
    const PublicationValidation pub_v =
        ValidatePublicationCandidate(got, expected, draw, live);
    if (!PublicationCandidateAccepted(pub_v))
    {
      NotePublicationRejectClass(pub_v, PubRejectLightInvalidN,
                                 PubRejectSourceMismatchN, PubRejectOtherN);
      if (GpuPipeline && gpu_result.slotIndex >= 0)
      {
        release_candidate();
      }
      if (kChunkDemandShadow())
      {
        UChunkRenderDemandStore &demand = GetRenderDemandStore();
        demand.BindIdentity(coord, CaptureStore.WorldEpoch(),
                            ChunkIncarnationAt(world, coord));
        const uint64_t attempt_id = DemandActiveAttemptId(demand, coord);
        demand.NoteInstallResult(coord, InstallResult::RejectedRetryable,
                                 prior_geom, prior_pub_light, attempt_id);
      }
      note_terminal(JobTerminalReason::PublicationRejected,
                    static_cast<uint8_t>(InstallResult::RejectedRetryable));
      mark_priority();
      return false;
    }
    if (prior_geom == 0)
    {
      ++PubAcceptFirstPublishN;
    }
  }

  if (
      []()
      {
        static const bool v = std::getenv("CUBA_TRACE_LIT_TO_DARK") != nullptr;
        return v;
      }())
  {
    // A republish that turns a lit drawable into an all-dark one is what reads
    // as a chunk-wide light blink; log every one with its light provenance.
    const auto prior = GreedyCache.find(coord);
    const bool prior_lit =
        prior != GreedyCache.end() && prior->second.GpuHasLitDrawableFace;
    if (prior_lit && gpu_result.quadCount > 0 && !gpu_result.hasLitDrawableFace)
    {
      const UChunk *tc = world.GetChunkManager().GetChunk(coord);
      std::ostringstream message;
      message << "lit_to_dark coord=(" << coord.x << "," << coord.y << ","
              << coord.z << ") srcLight=" << source_light_revision
              << " nowLight=" << (tc ? tc->GetLightFieldRevision() : 0)
              << " acceptedStale=" << accepted_input_stale
              << " preview=" << gpu_result.provisionalLightPreview
              << " quads=" << gpu_result.quadCount
              << " transparent=" << gpu_result.transparent;
      CubatariumLogInfo("LitToDark", message.str());
    }
  }
  std::shared_ptr<SectionRenderLightBinding> prepared_light;
  bool light_prepared = false;
  try
  {
    light_prepared = TryPrepareRenderLight(
        source_world_epoch, source_stamps, source_geometry, source_light,
        gpu_result.provisionalLightPreview, prepared_light,
        no_surface ? &*no_surface : nullptr);
  }
  catch (const std::bad_alloc &)
  {
    if (!defer_delivery)
      throw;
    *defer_delivery = true;
    return false;
  }
  if (defer_delivery && !(cancelled && *cancelled) &&
      (PackedSettingsRetirementPending_ || MeshPublicationHasPendingRetirement(coord)))
  {
    // A binding callback may change settings while this candidate owns its
    // staging slot. Return it intact to the settings transfer.
    *defer_delivery = true;
    return false;
  }
  if ((cancelled && *cancelled) ||
      !MeshCaptureOwnerStillCurrent(world, source_world_epoch,
                                    capture_policy_generation, light_inputs))
  {
    release_candidate();
    if (awaiting_light && !(cancelled && *cancelled))
      release_active();
    note_terminal(JobTerminalReason::SubmissionEpochChanged);
    return false;
  }
  if (!light_prepared)
  {
    bool allocation_refused = false;
    if (!physical_geometry || !retain_candidate(allocation_refused))
      reject_waiting(allocation_refused);
    return false;
  }
  if (awaiting_light)
  {
    const auto active = ActiveMeshSourceRevision.find(coord);
    if (active == ActiveMeshSourceRevision.end() || active->second != source_revision)
    {
      note_terminal(JobTerminalReason::JobIdentityReplaced);
      return false;
    }
    const bool revision_current = MeshRevisions.Current(coord) == source_revision;
    if (!revision_current || !physical_geometry ||
        !IsCurrentPhysicalGeometry(world, registry, *physical_geometry))
    {
      *defer_delivery = !TryTransferMeshRetryToDirty(world, coord, revision_current);
      if (!*defer_delivery)
        note_terminal(JobTerminalReason::StaleGeometryInput);
      return false;
    }
  }
  if (GpuPipeline && gpu_result.slotIndex >= 0 &&
      !GpuPipeline->GetAllocator().OwnsStagingSlot(slot_key))
  {
    note_terminal(JobTerminalReason::GpuPipelineFailed);
    requeue_priority(MeshRevisionBumpReason::PriorityWorldCoreRepair);
    return false;
  }
  auto mesh = GreedyCache.end();
  try
  {
    mesh = TryEmplaceGreedyChunk(coord).first;
    if (GpuPipeline && gpu_result.quadCount != 0)
      GpuPipeline->GetAllocator().BindCommittedSlot(coord, gpu_result.slotIndex);
  }
  catch (const std::bad_alloc &)
  {
    if (!defer_delivery)
      throw;
    *defer_delivery = true;
    return false;
  }
  release_active();
  ChunkGreedyMesh &chunkMesh = mesh->second;
  int resident_slot_index =
      gpu_result.quadCount > 0 ? gpu_result.slotIndex : -1;
  if (GpuPipeline)
  {
    auto &alloc = GpuPipeline->GetAllocator();
    if (gpu_result.quadCount == 0)
    {
      // A validated empty mesh still satisfies geometry readiness, but it has
      // no draw data and must not pin a scarce packed-quad slot. Retire both
      // the previous live representation and this completed staging slot.
      GpuPipeline->FreeChunk(coord);
      if (gpu_result.slotIndex >= 0)
      {
        release_candidate();
      }
      ++GpuZeroQuadSlotReleaseCount_;
    }
    else
    {
      if (const GpuMeshSlot *slot = alloc.GetSlotByIndex(gpu_result.slotIndex))
      {
        // A27 S3: committed slot implies prior GPU work done.
        alloc.NoteFenceCompletedGeneration(slot->generation);
      }
    }
  }
  chunkMesh.GpuRenderLightBinding =
      gpu_result.quadCount ? prepared_light : nullptr;
  chunkMesh.RenderLightBinding = std::move(prepared_light);
  ClearPriorLitHoldAge(coord);
  chunkMesh.ProvisionalLightPreview = gpu_result.provisionalLightPreview;
  chunkMesh.GpuResident = true;
  chunkMesh.GpuSlotIndex = resident_slot_index;
  chunkMesh.GpuQuadCount = gpu_result.quadCount;
  chunkMesh.GpuTransparent = gpu_result.transparent;
  chunkMesh.GpuHasDarkFace = gpu_result.hasFullyDarkFace;
  chunkMesh.GpuHasLitDrawableFace = gpu_result.hasLitDrawableFace;
  chunkMesh.CpuHasDarkFace = false;
  chunkMesh.CpuHasLitDrawableFace = false;
  chunkMesh.GpuBlockRanges = std::move(gpu_result.blockRanges);
  if (has_source_light_revision)
  {
    chunkMesh.MeshedLightRevision = source_light_revision;
  }
  // S4 fail-closed: do not stamp current world light over a bake without
  // source provenance (hold prior MeshedLightRevision).
  chunkMesh.BoundaryOverlay = boundary_overlay;
  // Sysreset v4: overlay Missing → FaceDebt (sky-through until BecameKnown).
  if (boundary_overlay.active && boundary_overlay.missingNeighborFaces != 0)
  {
    NoteFaceDebtOverlayMask(coord, boundary_overlay.missingNeighborFaces);
  }
  // R03: drop MDI/pool resident BEFORE packed becomes the sole draw source.
  if (OnPackedRepresentationSwitch)
  {
    OnPackedRepresentationSwitch(coord);
  }
  chunkMesh.batches.clear();
  ++GreedyCacheContentEpoch_;
  chunkMesh.crossCenters = std::move(cross_centers);
  GreedyVertexCountByChunk[coord] = 0;
  {
    chunkMesh.PublishRevs.geom_rev = source_revision;
    chunkMesh.PublishRevs.light_rev = chunkMesh.MeshedLightRevision;
    chunkMesh.MeshedLightHaloSignaturesValid =
        source_stamps && source_light_signatures;
    chunkMesh.MeshedLightHaloSignatures =
        source_light_signatures
            ? *source_light_signatures
            : std::array<uint64_t, kChunkMeshNeighborStampCount>{};
    RecordPublishedGeomStamps(
        chunkMesh, source_stamps, std::move(source_geometry),
        std::move(source_light), no_surface ? &*no_surface : nullptr,
        source_world_epoch);
    chunkMesh.GpuBoundContentRev =
        source_stamps ? (*source_stamps)[0].content : 0;
  }
  if (kChunkDemandShadow())
  {
    UChunkRenderDemandStore &demand = GetRenderDemandStore();
    demand.BindIdentity(coord, CaptureStore.WorldEpoch(),
                        ChunkIncarnationAt(world, coord));
    const uint64_t attempt_id = DemandActiveAttemptId(demand, coord);
    const uint64_t cov_pub = DemandCoverageGenToPublish(demand, coord);
    demand.NoteInstallResult(
        coord, InstallResult::Published, chunkMesh.PublishRevs.geom_rev,
        chunkMesh.PublishRevs.light_rev, attempt_id, cov_pub);
    JobStageSpan span{};
    span.cx = coord.x;
    span.cy = coord.y;
    span.cz = coord.z;
    span.stage = JobStage::Published;
    span.outcome = static_cast<uint8_t>(InstallResult::Published);
    span.attempt_id = job_trace.job_id != 0 ? job_trace.attempt_id : attempt_id;
    span.job_id = job_trace.job_id;
    span.published_rev = chunkMesh.PublishRevs.geom_rev;
    span.published_light_rev = chunkMesh.PublishRevs.light_rev;
    span.source_rev = source_revision;
    span.source_geom_rev = source_revision;
    span.source_light_rev = chunkMesh.MeshedLightRevision;
    (void)StampChunkRenderDemandTrace(span, demand, coord);
    if (job_trace.job_id != 0)
    {
      span.attempt_id = job_trace.attempt_id;
      span.created_ms = job_trace.created_ms;
      NoteMeshJobStage(span, JobStage::Published,
                       static_cast<uint8_t>(InstallResult::Published));
    }
    else
    {
      UJobStageTrace::Note(span);
    }
  }
  PendingMeshRevisionBump = true;
  InstancesDirty = true;
  CrossBatchesDirty = true;
  GreedyBatchesDirty = true;
  // R06: first drawable coverage clears neighbor overlay — remesh seam peers.
  const bool is_drawable = HasDrawableGreedyMesh(coord);
  const uint8_t missing_faces = boundary_overlay.active ? boundary_overlay.missingNeighborFaces : 0;
  const auto notice = QueueMeshPublicationNotice(
      world, coord, had_mesh, is_drawable, gpu_result.hasLitDrawableFace,
      !had_mesh && (defer_until_lit || !gpu_result.hasLitDrawableFace),
      {MeshPublicationPath::Packed, missing_faces});
  DispatchMeshPublicationNotice(world, coord, notice, MeshNoticeStage::GeometryDirty);
  DispatchMeshPublicationNotice(world, coord, notice, MeshNoticeStage::Boundary);
  if (!had_mesh && is_drawable)
  {
    NoteFirstMeshCompletionTrace(coord, job_trace.job_id, job_trace.created_ms);
  }
  DispatchMeshPublicationNotice(world, coord, notice, MeshNoticeStage::Coverage);
  // Era49: lit GPU outcome clears StickyRemesh work-set (ready ≠ schedule).
  DispatchMeshPublicationNotice(world, coord, notice, MeshNoticeStage::LitDrawable);
  // While enter worklist still draining, FullyDark+stale gets one Dirty.
  // After lit quiesce (remaining==0) stop the commit→Dirty pump — cruise heals.
  // A10 RelightReplace + S5: MarkRelit owns FullyDark Dirty — enter pump OFF.
  if (false && EnterGpuQuiesceDrain && !EnterLitQuiesce &&
      gpu_result.hasFullyDarkFace && !gpu_result.hasLitDrawableFace &&
      !Dirty.Contains(coord) && !ShouldSkipSecondaryFullyDarkDirty(true))
  {
    const bool stale_lit_field = ChunkHasStaleDarkFaces(coord, world);
    // One remesh after light under enter gate — further FullyDark+sky is
    // residual cave dark (no-op Dirty spin forbidden by Enter SoT).
    if (stale_lit_field && EnterFullyDarkStaleRemeshOnce.insert(coord).second)
    {
      MarkDirty(coord);
    }
  }
  // Era15 TD-050: Unlit FirstMesh publish → LitPending (not every dark remesh).
  DispatchMeshPublicationNotice(world, coord, notice, MeshNoticeStage::LitPending);
  DispatchMeshPublicationNotice(world, coord, notice, MeshNoticeStage::Repair);
  (void)source_revision;
  TryConsumeFmDirtyGpuWatch(coord);
  return true;
}

int UChunkMeshCache::DrainPendingGpuMeshes(UBlockWorld &world,
                                           UBlockRegistry &registry,
                                           int max_count, double budget_ms)
{
  if (!ConfigureCapturePolicy(world))
    return 0;
  const auto start = std::chrono::steady_clock::now();
  DrainMeshPublicationNotices(world, max_count);
  (void)DrainPublishedLightRefresh(world, registry, max_count);
  const int ready = DrainGeometryAwaitingLight(world, registry, max_count);
  const double elapsed = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - start)
                             .count();
  if (ready >= max_count || (budget_ms > 0.0 && elapsed >= budget_ms))
    return ready;
  MeshRebuildTickStats stats{};
  return ready + ProcessPendingGpuMeshes(
                     world, registry, max_count - ready,
                     budget_ms > 0.0 ? budget_ms - elapsed : budget_ms, stats);
}

int UChunkMeshCache::ConsumeGpuApplyBacklog(UBlockWorld &world,
                                            UBlockRegistry &registry,
                                            int max_drain, int gpu_max,
                                            double gpu_budget_ms)
{
  if (!ConfigureCapturePolicy(world))
    return 0;
  // Sysreset v3: accumulate kick/finish across Consume calls in one frame.
  // Emerge coordinator zeros telem once before the first Consume.
  LastGpuKickDeferReason_.clear();
  int done = 0;
  DrainMeshPublicationNotices(world, max_drain);
  (void)DrainPublishedLightRefresh(world, registry, max_drain);
  MeshRebuildTickStats stats{};
  done += DrainGeometryAwaitingLight(world, registry, max_drain);
  if (AsyncBuilder)
  {
    const MeshWorkAdmission &adm = WorkAdmission;
    int drain_cap = FinalizeDrain(max_drain, adm);
    if (adm.mode == MeshWorkAdmission::Mode::Normal && !EnterGpuQuiesceDrain && PendingGpuApplies.size() >= 16)
    {
      drain_cap = std::min(drain_cap, 4);
    }
    const auto drain_t0 = std::chrono::high_resolution_clock::now();
    done += DrainMeshCompletions(world, registry, drain_cap, stats.Completed);
    LastMeshAsyncDrainMs += std::chrono::duration<double, std::milli>(
        std::chrono::high_resolution_clock::now() - drain_t0).count();
  }
  if (Render.GpuPackedMeshing && GetPendingGpuAppliesCount() != 0 && gpu_max > 0)
  {
    const MeshWorkAdmission &adm = WorkAdmission;
    gpu_max = std::max(gpu_max, adm.gpu_apply_max);
    double budget = gpu_budget_ms;
    if (budget <= 0.0)
    {
      budget = MeshEmergeTotalBudgetMs * adm.gpu_budget_frac;
    }
    if ((adm.mode == MeshWorkAdmission::Mode::Normal || EnterGpuQuiesceDrain) &&
        PendingGpuApplies.size() >= 24)
    {
      gpu_max = std::max(gpu_max, 24);
      budget = std::max(budget, MeshEmergeTotalBudgetMs * 0.85);
    }
    const int gpu_done =
        ProcessPendingGpuMeshes(world, registry, gpu_max, budget, stats);
    done += gpu_done;
    if (gpu_done > 0)
    {
      GreedyBatchesDirty = true;
      CrossBatchesDirty = true;
    }
  }
  return done;
}

int UChunkMeshCache::ProcessPendingGpuMeshes(UBlockWorld &world,
                                             UBlockRegistry &registry,
                                             int max_count, double budget_ms,
                                             MeshRebuildTickStats &stats)
{
  if (!ConfigureCapturePolicy(world))
    return 0;
  // Draining CPU/synchronous ready results needs no GL pipeline. In
  // particular, an empty GPU queue must also be safe without a GL context.
  if (!Render.GpuPackedMeshing || GetPendingGpuAppliesCount() == 0 || max_count <= 0 ||
      budget_ms == 0.0 || (GpuDelivery_ && GpuDelivery_->applying))
    return 0;
  EnsureGpuPipeline();
  UGpuMeshPipeline *pipeline = GpuPipeline.get();
  if (!pipeline || !pipeline->IsReady())
  {
    return 0;
  }
  static_assert(std::is_nothrow_move_assignable_v<PendingGpuApply>);
  if (!GpuDelivery_)
  {
    try
    {
      GpuDelivery_ = std::make_unique<PackedGpuDelivery>();
    }
    catch (const std::bad_alloc &)
    {
      return 0;
    }
  }
  if (GpuDelivery_->kick_handoff)
  {
    try { PendingGpuApplies.emplace_back(); }
    catch (const std::bad_alloc &) { return 0; }
    PendingGpuApplies.back() = std::move(GpuDelivery_->pending);
    TouchPendingGpuIndex();
    ResetGpuDelivery();
  }
  if (GpuDelivery_->waiting)
  {
    const auto coord = GpuDelivery_->pending.coord;
    if (!PublishGpuDelivery(world, registry, true))
      return 0;
    ++stats.Completed;
    ++LastGpuFinishN;
    NoteGpuPipelineProgress(coord);
    return 1;
  }
  const auto finish_packed = [&](PendingGpuApply &pending, GpuMeshProcessResult &result,
                                  uint32_t &quad_count) {
    using namespace packed_host_phase;
    RangeKind observed_kind{};
    const bool observing = Observe != nullptr;
    if (observing)
      ObservePackedHostPhase(pending, pending.ticket.slotKey, Point::FinishBefore,
                              RangeKind::None, Outcome::Pending, &result, false);
    const auto state = pipeline->TryFinishComputePasses(
        pending.ticket, registry, quad_count, &result.blockRanges,
        &result.hasFullyDarkFace, &result.hasLitDrawableFace, 0,
        observing ? &observed_kind : nullptr);
    if (observing)
    {
      const auto outcome = state == UGpuMeshPipeline::GpuFinishStatus::Ready ? Outcome::Ready :
          state == UGpuMeshPipeline::GpuFinishStatus::AllocationDeferred ? Outcome::AllocationDeferred :
          state == UGpuMeshPipeline::GpuFinishStatus::NotReady ? Outcome::Pending : Outcome::Failed;
      ObservePackedHostPhase(pending, pending.ticket.slotKey, Point::FinishAfter,
                              observed_kind, outcome, &result, false);
    }
    return state;
  };
  // budget_ms < 0 → unlimited; > 0 → elapsed cap.
  LastGpuKickDeferReason_.clear();

  using GpuProfileClock = std::chrono::steady_clock;
  static std::ofstream gpu_process_profile_file;
  static uint64_t gpu_process_profile_sequence = 0;
  static const char *const gpu_process_profile_env =
      std::getenv("CUBA_GPU_PROCESS_PROFILE");
  std::ostream *gpu_process_profile_sink = nullptr;
  uint64_t gpu_process_profile_seq = 0;
  if (gpu_process_profile_env && gpu_process_profile_env[0] == '1')
  {
    gpu_process_profile_seq = ++gpu_process_profile_sequence;
    if (gpu_process_profile_seq % 8 == 0)
    {
      if (!gpu_process_profile_file.is_open())
      {
        const char *profile_path = std::getenv("CUBA_GPU_PROCESS_PROFILE_PATH");
        if (profile_path && profile_path[0] != '\0')
        {
          gpu_process_profile_file.open(profile_path,
                                        std::ios::out | std::ios::app);
        }
      }
      if (gpu_process_profile_file.good())
      {
        gpu_process_profile_sink = &gpu_process_profile_file;
      }
    }
  }
  const bool gpu_process_profile_sample = gpu_process_profile_sink != nullptr;
  const auto gpu_process_profile_start = gpu_process_profile_sample
                                             ? GpuProfileClock::now()
                                             : GpuProfileClock::time_point{};
  double gpu_profile_revision_validation_ms = 0.0;
  double gpu_profile_counter_poll_ms = 0.0;
  double gpu_profile_counter_fence_wait_ms = 0.0;
  double gpu_profile_counter_readback_ms = 0.0;
  double gpu_profile_packed_emit_ms = 0.0;
  double gpu_profile_quad_readback_copy_ms = 0.0;
  double gpu_profile_quad_finish_ms = 0.0;
  double gpu_profile_quad_finish_max_ms = 0.0;
  glm::ivec3 gpu_profile_quad_finish_max_coord(0);
  bool gpu_profile_quad_finish_max_coord_valid = false;
  double gpu_profile_kick_dispatch_ms = 0.0;
  double gpu_profile_kick_dispatch_max_ms = 0.0;
  glm::ivec3 gpu_profile_kick_dispatch_max_coord(0);
  bool gpu_profile_kick_dispatch_max_coord_valid = false;
  double gpu_profile_kick_pipeline_total_ms = 0.0;
  double gpu_profile_kick_pipeline_unattributed_ms = 0.0;
  double gpu_profile_kick_eligibility_ms = 0.0;
  double gpu_profile_kick_palette_build_ms = 0.0;
  double gpu_profile_kick_readback_slot_ms = 0.0;
  double gpu_profile_kick_cpu_prepare_ms = 0.0;
  double gpu_profile_kick_occupancy_pack_ms = 0.0;
  double gpu_profile_kick_block_pack_ms = 0.0;
  double gpu_profile_kick_light_pack_ms = 0.0;
  double gpu_profile_kick_input_upload_ms = 0.0;
  double gpu_profile_kick_mask_dispatch_ms = 0.0;
  double gpu_profile_kick_counter_reset_ms = 0.0;
  double gpu_profile_kick_greedy_dispatch_ms = 0.0;
  double gpu_profile_kick_counter_copy_submit_ms = 0.0;
  double gpu_profile_commit_ms = 0.0;
  int gpu_profile_counter_ready_n = 0;
  int gpu_profile_counter_not_ready_n = 0;
  int gpu_profile_counter_failed_n = 0;
  int gpu_profile_quad_ready_n = 0;
  int gpu_profile_quad_not_ready_n = 0;
  int gpu_profile_quad_failed_n = 0;
  const size_t gpu_profile_pending_begin = PendingGpuApplies.size();
  const bool gpu_profile_free_readback_begin = pipeline->HasFreeReadbackSlot();
  int gpu_profile_queued_first_mesh_begin = 0;
  int gpu_profile_queued_remesh_begin = 0;
  int gpu_profile_focus_missing_queued_begin = 0;
  double gpu_profile_oldest_pending_ms = 0.0;
  double gpu_profile_oldest_queued_ms = 0.0;
  double gpu_profile_oldest_dispatched_ms = 0.0;
  double gpu_profile_oldest_kicked_ms = 0.0;
  double gpu_profile_oldest_focus_missing_queued_ms = 0.0;
  std::string gpu_profile_kick_stop_reason;

  const auto t0 = std::chrono::high_resolution_clock::now();
  auto elapsed_ms = [&]()
  {
    return std::chrono::duration<double, std::milli>(
               std::chrono::high_resolution_clock::now() - t0)
        .count();
  };
  auto budget_left = [&]()
  { return budget_ms < 0.0 || elapsed_ms() < budget_ms; };

  int queued_n = 0;
  bool queued_missing_mesh = false;
  bool queued_overdue = false;
  const auto pending_age_now = GpuProfileClock::now();
  auto age_ms = [&](GpuProfileClock::time_point since)
  {
    return since == GpuProfileClock::time_point{}
               ? 0.0
               : std::chrono::duration<double, std::milli>(pending_age_now -
                                                           since)
                     .count();
  };
  for (const PendingGpuApply &pending : PendingGpuApplies)
  {
    if (gpu_process_profile_sample)
    {
      gpu_profile_oldest_pending_ms =
          std::max(gpu_profile_oldest_pending_ms, age_ms(pending.queuedAt));
      const double phase_age_ms = age_ms(pending.phaseSince);
      if (pending.phase == PendingGpuApply::Phase::Queued)
      {
        const bool missing = !HasDrawableGreedyMesh(pending.coord);
        if (missing)
        {
          ++gpu_profile_queued_first_mesh_begin;
        }
        else
        {
          ++gpu_profile_queued_remesh_begin;
        }
        gpu_profile_oldest_queued_ms =
            std::max(gpu_profile_oldest_queued_ms, phase_age_ms);
        const int horiz =
            MeshFocusValid
                ? std::max(std::abs(pending.coord.x - MeshFocusGroundChunk.x),
                           std::abs(pending.coord.z - MeshFocusGroundChunk.z))
                : INT_MAX;
        if (missing && horiz <= MeshFocusRadiusChunks)
        {
          ++gpu_profile_focus_missing_queued_begin;
          gpu_profile_oldest_focus_missing_queued_ms = std::max(
              gpu_profile_oldest_focus_missing_queued_ms, phase_age_ms);
        }
      }
      else if (pending.phase == PendingGpuApply::Phase::Dispatched)
      {
        gpu_profile_oldest_dispatched_ms =
            std::max(gpu_profile_oldest_dispatched_ms, phase_age_ms);
      }
      else if (pending.phase == PendingGpuApply::Phase::Kicked)
      {
        gpu_profile_oldest_kicked_ms =
            std::max(gpu_profile_oldest_kicked_ms, phase_age_ms);
      }
    }
    if (pending.phase != PendingGpuApply::Phase::Queued)
    {
      continue;
    }
    ++queued_n;
    queued_overdue = queued_overdue ||
                     MeshGpuPacketBudget::Overdue(pending.queuedAt, pending_age_now);
    queued_missing_mesh =
        queued_missing_mesh || !HasDrawableGreedyMesh(pending.coord);
  }
  const int kick_debt_proxy =
      WorkAdmission.protect_lit_settle_remesh
          ? 20
          : std::max(VisibleBlackFocusPressure_, VisibleBlackNoTicketPressure_);
  const bool focus_kick_debt = StarveRemeshForHoles ||
                               ColumnLoadedNoMeshPressure_ > 0 ||
                               VisibleBlackFocusPressure_ >= 20;
  const bool reserve_missing_mesh_kick =
      queued_missing_mesh && pipeline->HasFreeReadbackSlot() &&
      ShouldForceGpuKickUnderQueuedDebt(queued_n, focus_kick_debt,
                                        kick_debt_proxy);
  // A saturated output queue also needs a bounded kick when the readback ring
  // has room. Without one, existing drawable remeshes are not treated as
  // critical missing-mesh debt; a short frame budget can leave all queued
  // outputs unsubmitted while admission is already clamped to zero.
  const bool output_queue_progress_kick = queued_n > 0 &&
                                          PendingGpuApplies.size() >= 12 &&
                                          pipeline->HasFreeReadbackSlot();
  // Finish polling is opportunistic when a visible first mesh or saturated
  // output queue needs a kick. Keep part of this frame's GPU budget available
  // for that bounded progress kick.
  const bool reserve_overdue_kick = queued_overdue && pipeline->HasFreeReadbackSlot();
  const double finish_budget_ms =
      (reserve_missing_mesh_kick || output_queue_progress_kick || reserve_overdue_kick) &&
              budget_ms > 0.0
          ? std::max(0.0, budget_ms - std::min(1.0, budget_ms * 0.5))
          : budget_ms;
  auto finish_budget_left = [&]()
  { return finish_budget_ms < 0.0 || elapsed_ms() < finish_budget_ms; };

  // Underfeet + rim ingress: finish/kick horiz≤4 before hinterland GPU backlog.
  {
    const glm::ivec3 focus = MeshFocusGroundChunk;
    std::stable_partition(
        PendingGpuApplies.begin(), PendingGpuApplies.end(),
        [&](const PendingGpuApply &p)
        {
          const int horiz = std::max(std::abs(p.coord.x - focus.x),
                                     std::abs(p.coord.z - focus.z));
          return horiz <= 4 && FmDirtyGpuWatchAge_.count(p.coord) > 0;
        });
    std::stable_partition(PendingGpuApplies.begin(), PendingGpuApplies.end(),
                          [&](const PendingGpuApply &p)
                          {
                            const int horiz =
                                std::max(std::abs(p.coord.x - focus.x),
                                         std::abs(p.coord.z - focus.z));
                            return horiz <= 4;
                          });
  }

  // Phase A (174511): ring PBO → up to 4 Kick/Finish per tick; no shared-PBO
  // single-apply bottleneck. Prefer Finish over Kick when budget tight.
  // J1/K2: under HoleDrain/Deep miss backlog, bias Finish vs Kick so ring
  // clears (manual 170330/174559 finish_bl med=3 while pending~15–30).
  const bool hole_finish_bias =
      (WorkAdmission.mode == MeshWorkAdmission::Mode::HoleDrain ||
       WorkAdmission.mode == MeshWorkAdmission::Mode::DeepBacklog) &&
      PendingGpuApplies.size() >= 12;
  const bool hole_finish_deep =
      hole_finish_bias && PendingGpuApplies.size() >= 16;
  int finish_cap =
      MeshGpuPacketBudget::RingLimit(max_count);
  int kick_cap =
      MeshGpuPacketBudget::RingLimit(max_count);
  if (hole_finish_bias)
  {
    finish_cap = std::min(UGpuMeshPipeline::kReadbackRing,
                          std::max(finish_cap, int((int64_t(max_count) * 3 + 3) / 4)));
    kick_cap = std::min(kick_cap, std::max(2, max_count / 2));
  }
  // I18-P0: FM watch finish bias only on real chain stall (not every watch
  // entry).
  {
    const int watch_max_age = GetFmDirtyGpuWatchMaxAge();
    const bool fm_chain_stall_finish_bias =
        !FmDirtyGpuWatchAge_.empty() && PendingGpuApplies.size() >= 6 &&
        watch_max_age >= 6 &&
        (LastMeshDirtyScheduleOkN < 4 || watch_max_age >= 12);
    if (fm_chain_stall_finish_bias)
    {
      finish_cap =
          std::min(UGpuMeshPipeline::kReadbackRing, std::max(finish_cap, 4));
      kick_cap = std::min(kick_cap, std::max(2, max_count / 3));
    }
  }
  int processed = 0;
  int finished = 0;
  int kicked = 0;
  int finish_attempts = 0;
  int gpu_finish_watch_rim_n = 0;
  double local_gpu_finish_ms = 0.0;
  double local_gpu_kick_ms = 0.0;
  const auto finish_pass_t0 = std::chrono::high_resolution_clock::now();
  const auto end_range_refusal = [&](std::chrono::high_resolution_clock::time_point pass_started) {
    // Leave the Kicked packet in its deque position and stop this quantum.
    // A second poll in the same drain would repeat the refused allocation.
    LastGpuKickN += kicked;
    LastGpuFinishN += finished;
    LastGpuFinishWatchRimN_ = gpu_finish_watch_rim_n;
    LastMeshGpuKickMs += local_gpu_kick_ms;
    LastMeshGpuFinishMs += local_gpu_finish_ms +
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - pass_started).count();
    return processed;
  };

  auto note_stale_visual = [&](MeshApplyStaleInputReason reason)
  {
    ++MeshApplyStaleCount;
    ++MeshApplyStaleVisualCount;
    switch (reason)
    {
    case MeshApplyStaleInputReason::StampInvalid:
      ++MeshApplyStaleStampInvalidCount;
      break;
    case MeshApplyStaleInputReason::Catalog:
      ++MeshApplyStaleCatalogCount;
      break;
    case MeshApplyStaleInputReason::Geom:
      ++MeshApplyStaleGeomCount;
      break;
    case MeshApplyStaleInputReason::Light:
      ++MeshApplyStaleLightCount;
      break;
    case MeshApplyStaleInputReason::Ok:
      break;
    }
  };

  auto fail_ticket = [&](PendingGpuApply &pending, JobTerminalReason reason)
  {
    if (pending.stageTrace.job_id != 0)
    {
      UJobStageTrace::NoteTerminal(pending.stageTrace, JobStage::Cancelled,
                                   reason);
    }
    ReleasePendingGpuTicket(pending);
    const auto active = ActiveMeshSourceRevision.find(pending.coord);
    if (MeshCaptureOwnerStillCurrent(world, pending.snapshot.sourceWorldEpoch,
                                     pending.snapshot.sourceCaptureGeneration,
                                     pending.snapshot.lightInputs) &&
        active != ActiveMeshSourceRevision.end() &&
        active->second == pending.sourceRevision)
      ActiveMeshSourceRevision.erase(active);
  };

  // P1-a/b: holes → Priority; drawable+Light → no Dirty (MarkRelit owner);
  // drawable+Geom/Catalog → MarkDirty (not Priority FM storm).
  auto requeue_after_stale_input =
      [&](glm::ivec3 coord, MeshApplyStaleInputReason reason)
  {
    const bool drawable = HasDrawableGreedyMesh(coord);
    if (reason == MeshApplyStaleInputReason::Light && drawable)
      return;
    if (!drawable)
    {
      Dirty.MarkDirtyPriority(coord);
      return;
    }
    Dirty.MarkDirty(coord);
  };

  auto revision_ok = [&](PendingGpuApply &pending, bool &out_drop) -> bool
  {
    out_drop = false;
    if (!MeshCaptureOwnerStillCurrent(world, pending.snapshot.sourceWorldEpoch,
                                      pending.snapshot.sourceCaptureGeneration,
                                      pending.snapshot.lightInputs))
    {
      fail_ticket(pending, JobTerminalReason::SubmissionEpochChanged);
      out_drop = true;
      return false;
    }
    // Supersession is an ownership outcome, not an input-repair event. An
    // older GPU capture must not invalidate the newer job's capture or create
    // Dirty/RAA merely because its own geometry stamps have become stale.
    const auto newer_owner = ActiveMeshSourceRevision.find(pending.coord);
    if (newer_owner != ActiveMeshSourceRevision.end() &&
        ClassifyMeshApplyRevision(true, newer_owner->second, pending.sourceRevision,
                                 MeshRevisions.Current(pending.coord)) ==
            MeshApplyRevDecision::DiscardOlderKeepActive)
    {
      fail_ticket(pending, JobTerminalReason::SupersededByNewerRevision);
      ++MeshApplySupersededCount;
      out_drop = true;
      return false;
    }
    if (pending.phase != PendingGpuApply::Phase::Queued &&
        !GpuPipeline->GetAllocator().OwnsStagingSlot(pending.ticket.slotKey))
    {
      fail_ticket(pending, JobTerminalReason::GpuPipelineFailed);
      RequeueDirtyPriority(pending.coord,
                           MeshRevisionBumpReason::PriorityWorldCoreRepair);
      out_drop = true;
      return false;
    }
    const bool catalog_ok =
        pending.inputCatalog == registry.GetDefinitionsCatalogSnapshot();
    MeshBuildResult geometry;
    geometry.coord = pending.coord;
    geometry.sourceWorldEpoch = pending.snapshot.sourceWorldEpoch;
    geometry.sourceCaptureGeneration = pending.snapshot.sourceCaptureGeneration;
    geometry.lightInputs = pending.snapshot.lightInputs;
    geometry.InputStampsValid = pending.snapshot.inputStampsValid;
    geometry.InputStamps = pending.snapshot.inputStamps;
    geometry.InputCatalog = pending.inputCatalog;
    geometry.GeometryInputs =
        pending.snapshot.GeometryRenderInputs(pending.inputCatalog);
    geometry.BoundaryOverlay = pending.snapshot.boundaryOverlay;
    const bool physical_geometry_current =
        IsCurrentPhysicalGeometry(world, registry, geometry);
    const MeshApplyStaleInputReason stale_reason =
        physical_geometry_current
            ? MeshApplyStaleInputReason::Ok
            : ChunkMeshSnapshot::ClassifyStaleInput(
                  pending.snapshot.inputStampsValid, catalog_ok,
                  pending.snapshot.inputStamps, world,
                  pending.snapshot.lightHaloSignatures,
                  pending.snapshot.certifiedPaddedLight);
    if (physical_geometry_current)
    {
      pending.accepted_input_stale = false;
      pending.accepted_geom_stale = false;
    }
    // P1-b2/P2: light-only always commit; geom+drawable commit (avoid remesh
    // unfinished blink mid-cruise). Holes (!drawable) still fail+Priority.
    const bool accept_input_stale =
        pending.snapshot.lightInputs == MeshLightInputs::Baked &&
        !pending.snapshot.certifiedPaddedLight &&
        (stale_reason == MeshApplyStaleInputReason::Light ||
         (stale_reason == MeshApplyStaleInputReason::Geom &&
          HasDrawableGreedyMesh(pending.coord)));
    if (stale_reason != MeshApplyStaleInputReason::Ok && !accept_input_stale)
    {
      JobTerminalReason terminal_reason = JobTerminalReason::StaleInputStamp;
      switch (stale_reason)
      {
      case MeshApplyStaleInputReason::StampInvalid:
        terminal_reason = JobTerminalReason::StaleInputStamp;
        break;
      case MeshApplyStaleInputReason::Catalog:
        terminal_reason = JobTerminalReason::StaleCatalog;
        break;
      case MeshApplyStaleInputReason::Geom:
        terminal_reason = JobTerminalReason::StaleGeometryInput;
        break;
      case MeshApplyStaleInputReason::Light:
        terminal_reason = JobTerminalReason::StaleLightInput;
        break;
      case MeshApplyStaleInputReason::Ok:
        break;
      }
      fail_ticket(pending, terminal_reason);
      note_stale_visual(stale_reason);
      CaptureStore.Invalidate(pending.coord);
      requeue_after_stale_input(pending.coord, stale_reason);
      out_drop = true;
      return false;
    }
    if (accept_input_stale && stale_reason == MeshApplyStaleInputReason::Light)
      ++MeshApplyStaleLightAcceptedCount;
    if (accept_input_stale && stale_reason == MeshApplyStaleInputReason::Geom)
      ++MeshApplyStaleGeomAcceptedCount;
    if (accept_input_stale &&
        (stale_reason == MeshApplyStaleInputReason::Light ||
         stale_reason == MeshApplyStaleInputReason::Geom))
    {
      pending.accepted_input_stale = true;
      pending.accepted_geom_stale =
          stale_reason == MeshApplyStaleInputReason::Geom;
    }
    const uint64_t expected_revision = MeshRevisions.Current(pending.coord);
    const auto revisionIt = ActiveMeshSourceRevision.find(pending.coord);
    const bool has_active = revisionIt != ActiveMeshSourceRevision.end();
    const uint64_t active_rev = has_active ? revisionIt->second : 0;
    const MeshApplyRevDecision decision = ClassifyMeshApplyRevision(
        has_active, active_rev, pending.sourceRevision, expected_revision);
    if (decision == MeshApplyRevDecision::DropNoActive)
    {
      fail_ticket(pending, JobTerminalReason::NoActiveOwner);
      ++MeshApplyDropNoActiveCount;
      if (!HasDrawableGreedyMesh(pending.coord) &&
          !Dirty.Contains(pending.coord))
      {
        Dirty.MarkDirtyPriority(pending.coord);
      }
      out_drop = true;
      return false;
    }
    if (decision == MeshApplyRevDecision::DiscardOlderKeepActive)
    {
      fail_ticket(pending, JobTerminalReason::SupersededByNewerRevision);
      ++MeshApplySupersededCount;
      out_drop = true;
      return false;
    }
    if (decision == MeshApplyRevDecision::RemeshObsoleteTracked)
    {
      fail_ticket(pending, JobTerminalReason::CurrentRevisionAdvanced);
      ++MeshApplyStaleCount;
      ++MeshApplyStaleRevCount;
      if (!HasDrawableGreedyMesh(pending.coord) &&
          !Dirty.Contains(pending.coord))
      {
        Dirty.MarkDirtyPriority(pending.coord);
      }
      else
      {
        Dirty.MarkDirty(pending.coord);
      }
      out_drop = true;
      return false;
    }
    return true;
  };

  // Pass B0: advance Dispatched (counter poll + emit). RectsHold per PBO →
  // multiple Dispatched OK (≤ kReadbackRing). NotReady leaves in place.
  for (size_t i = 0; i < PendingGpuApplies.size() && finish_budget_left();)
  {
    if (PendingGpuApplies[i].phase != PendingGpuApply::Phase::Dispatched)
    {
      ++i;
      continue;
    }
    PendingGpuApply &pending_ref = PendingGpuApplies[i];
    bool dropped = false;
    const auto revision_profile_t0 = gpu_process_profile_sample
                                         ? GpuProfileClock::now()
                                         : GpuProfileClock::time_point{};
    const bool revision_valid = revision_ok(pending_ref, dropped);
    if (gpu_process_profile_sample)
    {
      gpu_profile_revision_validation_ms +=
          std::chrono::duration<double, std::milli>(GpuProfileClock::now() -
                                                    revision_profile_t0)
              .count();
    }
    if (!revision_valid)
    {
      const auto retired_coord = pending_ref.coord;
      PendingGpuApplies.erase(PendingGpuApplies.begin() +
                              static_cast<std::ptrdiff_t>(i));
      TouchPendingGpuIndex();
      if (!IsPendingGpuApply(retired_coord))
        GpuExtractInFlight.erase(retired_coord);
      continue;
    }
    if (!TryDispatchGpuKickNotice(pending_ref))
      return end_range_refusal(finish_pass_t0);
    const auto counter_profile_t0 = gpu_process_profile_sample
                                        ? GpuProfileClock::now()
                                        : GpuProfileClock::time_point{};
    UGpuMeshPipeline::CounterEmitProfile counter_emit_profile;
    const auto st = pipeline->TryCompleteCountersAndEmit(
        pending_ref.ticket, registry, /*timeout_ns=*/0,
        gpu_process_profile_sample ? &counter_emit_profile : nullptr);
    if (gpu_process_profile_sample)
    {
      gpu_profile_counter_poll_ms +=
          std::chrono::duration<double, std::milli>(GpuProfileClock::now() -
                                                    counter_profile_t0)
              .count();
      gpu_profile_counter_fence_wait_ms += counter_emit_profile.fence_wait_ms;
      gpu_profile_counter_readback_ms +=
          counter_emit_profile.counter_readback_ms;
      gpu_profile_packed_emit_ms += counter_emit_profile.packed_emit_ms;
      gpu_profile_quad_readback_copy_ms +=
          counter_emit_profile.quad_readback_copy_ms;
    }
    if (st == UGpuMeshPipeline::GpuFinishStatus::Ready)
    {
      ++gpu_profile_counter_ready_n;
    }
    if (st == UGpuMeshPipeline::GpuFinishStatus::NotReady)
    {
      ++gpu_profile_counter_not_ready_n;
      ++LastGpuFinishNotReadyN;
      ++i;
      continue;
    }
    if (st == UGpuMeshPipeline::GpuFinishStatus::Failed)
    {
      ++gpu_profile_counter_failed_n;
      const glm::ivec3 failed_coord = pending_ref.coord;
      fail_ticket(pending_ref, JobTerminalReason::GpuPipelineFailed);
      GpuExtractInFlight.erase(failed_coord);
      PendingGpuApplies.erase(PendingGpuApplies.begin() +
                              static_cast<std::ptrdiff_t>(i));
      TouchPendingGpuIndex();
      RequeueFailedGpuMesh(failed_coord);
      continue;
    }
    if (pending_ref.stageTrace.job_id != 0)
    {
      NoteMeshJobStage(pending_ref.stageTrace, JobStage::GpuCountersReady);
    }
    if (pending_ref.ticket.quadCount == 0)
    {
      if (pending_ref.stageTrace.job_id != 0)
      {
        NoteMeshJobStage(pending_ref.stageTrace, JobStage::GpuReady);
      }
      GpuMeshProcessResult gpu_result;
      gpu_result.success = true;
      gpu_result.slotIndex = pending_ref.ticket.slotIndex;
      gpu_result.slotKey = pending_ref.ticket.slotKey;
      gpu_result.quadCount = 0;
      gpu_result.transparent = pending_ref.transparent;
      gpu_result.provisionalLightPreview =
          pending_ref.snapshot.provisionalLightPreview;
      auto &pending = GpuDelivery_->pending;
      pending = std::move(pending_ref);
      PendingGpuApplies.erase(PendingGpuApplies.begin() +
                              static_cast<std::ptrdiff_t>(i));
      TouchPendingGpuIndex();
      if (std::none_of(PendingGpuApplies.begin(), PendingGpuApplies.end(),
                       [&](const auto &entry) { return entry.coord == pending.coord; }))
        GpuExtractInFlight.erase(pending.coord);
      const auto commit_profile_t0 = gpu_process_profile_sample
                                         ? GpuProfileClock::now()
                                         : GpuProfileClock::time_point{};
      GpuDelivery_->result = std::move(gpu_result);
      GpuDelivery_->waiting = true;
      const bool committed = PublishGpuDelivery(world, registry);
      if (GpuDelivery_->waiting)
      {
        LastGpuKickN += kicked;
        LastGpuFinishN += finished;
        return processed;
      }
      if (gpu_process_profile_sample)
      {
        gpu_profile_commit_ms += std::chrono::duration<double, std::milli>(
                                     GpuProfileClock::now() - commit_profile_t0)
                                     .count();
      }
      if (committed)
      {
        NoteGpuPipelineProgress(pending.coord);
        ++processed;
        ++finished;
        ++stats.Completed;
        if (pending.accepted_input_stale &&
            HasDrawableGreedyMesh(pending.coord) &&
            !Dirty.Contains(pending.coord))
        {
          // Sysreset v3 D4: light/geom Accept Retain — no Dirty, no FaceDebt
          // (FaceDebt+Dirty only geom/material mismatch / PublishedEmpty).
          ++MeshApplyStaleAcceptedRefreshCount;
        }
        if (FmDirtyGpuWatchAge_.count(pending.coord) > 0 &&
            IsRimIngressWatchCoord(pending.coord, MeshFocusGroundChunk))
        {
          ++gpu_finish_watch_rim_n;
        }
      }
      continue;
    }
    pending_ref.phase = PendingGpuApply::Phase::Kicked;
    pending_ref.phaseSince = GpuProfileClock::now();
    TouchPendingGpuIndex();
    ++i;
  }

  // Pass B: poll Kicked fences (timeout=0). NotReady leaves ticket in place —
  // never erase+push_back (deque iterator UB / spin). attempts_cap =
  // finish_cap.
  for (size_t i = 0; i < PendingGpuApplies.size() && finished < finish_cap &&
                     finish_attempts < finish_cap && processed < max_count &&
                     finish_budget_left();)
  {
    if (PendingGpuApplies[i].phase != PendingGpuApply::Phase::Kicked)
    {
      ++i;
      continue;
    }
    ++finish_attempts;
    PendingGpuApply &pending_ref = PendingGpuApplies[i];

    bool dropped = false;
    const auto revision_profile_t0 = gpu_process_profile_sample
                                         ? GpuProfileClock::now()
                                         : GpuProfileClock::time_point{};
    const bool revision_valid = revision_ok(pending_ref, dropped);
    if (gpu_process_profile_sample)
    {
      gpu_profile_revision_validation_ms +=
          std::chrono::duration<double, std::milli>(GpuProfileClock::now() -
                                                    revision_profile_t0)
              .count();
    }
    if (!revision_valid)
    {
      const auto retired_coord = pending_ref.coord;
      PendingGpuApplies.erase(PendingGpuApplies.begin() +
                              static_cast<std::ptrdiff_t>(i));
      TouchPendingGpuIndex();
      if (!IsPendingGpuApply(retired_coord))
        GpuExtractInFlight.erase(retired_coord);
      continue;
    }

    if (!TryDispatchGpuKickNotice(pending_ref))
      return end_range_refusal(finish_pass_t0);
    GpuMeshProcessResult gpu_result;
    gpu_result.success = true;
    gpu_result.slotIndex = pending_ref.ticket.slotIndex;
    gpu_result.slotKey = pending_ref.ticket.slotKey;
    uint32_t quad_count = 0;
    const auto quad_finish_profile_t0 = gpu_process_profile_sample
                                            ? GpuProfileClock::now()
                                            : GpuProfileClock::time_point{};
    const auto st = finish_packed(pending_ref, gpu_result, quad_count);
    const double quad_finish_call_ms =
        gpu_process_profile_sample
            ? std::chrono::duration<double, std::milli>(GpuProfileClock::now() -
                                                        quad_finish_profile_t0)
                  .count()
            : 0.0;
    if (gpu_process_profile_sample)
    {
      gpu_profile_quad_finish_ms += quad_finish_call_ms;
      if (quad_finish_call_ms > gpu_profile_quad_finish_max_ms)
      {
        gpu_profile_quad_finish_max_ms = quad_finish_call_ms;
        gpu_profile_quad_finish_max_coord = pending_ref.coord;
        gpu_profile_quad_finish_max_coord_valid = true;
      }
    }
    if (st == UGpuMeshPipeline::GpuFinishStatus::AllocationDeferred)
      return end_range_refusal(finish_pass_t0);
    if (st == UGpuMeshPipeline::GpuFinishStatus::Ready)
    {
      ++gpu_profile_quad_ready_n;
    }
    if (st == UGpuMeshPipeline::GpuFinishStatus::NotReady)
    {
      ++gpu_profile_quad_not_ready_n;
      ++LastGpuFinishNotReadyN;
      ++i;
      continue;
    }
    if (st == UGpuMeshPipeline::GpuFinishStatus::Ready &&
        pending_ref.stageTrace.job_id != 0)
    {
      NoteMeshJobStage(pending_ref.stageTrace, JobStage::GpuReady);
    }
    auto &pending = GpuDelivery_->pending;
    pending = std::move(pending_ref);
    PendingGpuApplies.erase(PendingGpuApplies.begin() +
                            static_cast<std::ptrdiff_t>(i));
    TouchPendingGpuIndex();
    if (std::none_of(PendingGpuApplies.begin(), PendingGpuApplies.end(),
                     [&](const auto &entry) { return entry.coord == pending.coord; }))
      GpuExtractInFlight.erase(pending.coord);
    if (st == UGpuMeshPipeline::GpuFinishStatus::Failed)
    {
      ++gpu_profile_quad_failed_n;
      fail_ticket(pending, JobTerminalReason::GpuPipelineFailed);
      ResetGpuDelivery();
      RequeueFailedGpuMesh(pending.coord);
      continue;
    }
    gpu_result.quadCount = quad_count;
    gpu_result.transparent = pending.transparent;
    gpu_result.provisionalLightPreview =
        pending.snapshot.provisionalLightPreview;
    const auto commit_profile_t0 = gpu_process_profile_sample
                                       ? GpuProfileClock::now()
                                       : GpuProfileClock::time_point{};
    GpuDelivery_->result = std::move(gpu_result);
    GpuDelivery_->waiting = true;
    if (packed_host_phase::Observe)
      ObservePackedHostPhase(pending, pending.ticket.slotKey, packed_host_phase::Point::Delivery,
                              packed_host_phase::RangeKind::None, packed_host_phase::Outcome::Ready,
                              &GpuDelivery_->result, false);
    const bool committed = PublishGpuDelivery(world, registry);
    if (GpuDelivery_->waiting)
    {
      LastGpuKickN += kicked;
      LastGpuFinishN += finished;
      return processed;
    }
    if (gpu_process_profile_sample)
    {
      gpu_profile_commit_ms += std::chrono::duration<double, std::milli>(
                                   GpuProfileClock::now() - commit_profile_t0)
                                   .count();
    }
    if (committed)
    {
      NoteGpuPipelineProgress(pending.coord);
      ++processed;
      ++finished;
      ++stats.Completed;
      if (pending.accepted_input_stale &&
          HasDrawableGreedyMesh(pending.coord) &&
          !Dirty.Contains(pending.coord))
      {
        // Sysreset v3 D4: light/geom Accept Retain — no Dirty, no FaceDebt.
        ++MeshApplyStaleAcceptedRefreshCount;
      }
      if (FmDirtyGpuWatchAge_.count(pending.coord) > 0 &&
          IsRimIngressWatchCoord(pending.coord, MeshFocusGroundChunk))
      {
        ++gpu_finish_watch_rim_n;
      }
    }
  }

  local_gpu_finish_ms +=
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - finish_pass_t0)
          .count();

  // Pass A: Kick Queued while free ring PBO + staging; stop new kicks late so
  // remaining budget can Finish fences that became ready during Kick.
  // J1/K2 miss backlog: cut Kick earlier (not freeze 0.55) so Finish catches
  // up. K2 pending≥16: kick_cut 0.68; M2 pending≥12: 0.70 — above discarded
  // 0.55. N0d: after hole clear, Normal + async refill still needs Finish share
  // (manual 215629 i=17/23 fin=0 wall~113); never use 0.55 under HoleDrain.
  const int async_inflight = GetAsyncInFlightCount();
  int watch_rim_n = 0;
  for (const auto &pending : PendingGpuApplies)
  {
    if (FmDirtyGpuWatchAge_.count(pending.coord) > 0 &&
        IsRimIngressWatchCoord(pending.coord, MeshFocusGroundChunk))
    {
      ++watch_rim_n;
    }
  }
  const double base_kick_cut =
      (WorkAdmission.mode == MeshWorkAdmission::Mode::HoleDrain ||
       WorkAdmission.mode == MeshWorkAdmission::Mode::DeepBacklog)
          ? (hole_finish_deep ? 0.68 : (hole_finish_bias ? 0.70 : 0.90))
          : ((async_inflight >= 16 || PendingGpuApplies.size() >= 12) ? 0.75
                                                                      : 0.55);
  const double kick_cut =
      DynamicKickCutBiasForFmWatch(watch_rim_n, base_kick_cut);
  // A queued replacement for a drawable, fully-dark slice is visual debt even
  // after its Dirty remesh entry has been consumed. Use the per-slice demand
  // record as the durable owner in that phase; otherwise newly queued first
  // meshes can repeatedly take the one debt kick while the hidden replacement
  // waits behind them.
  bool have_urgent_dark_repair = false;
  glm::ivec3 urgent_dark_repair{};
  if (queued_n > 0)
  {
    for (const PendingGpuApply &pending : PendingGpuApplies)
    {
      if (pending.phase != PendingGpuApply::Phase::Queued ||
          !HasDrawableGreedyMesh(pending.coord) ||
          !IsRimIngressWatchCoord(pending.coord, MeshFocusGroundChunk) ||
          !ChunkHasFullyDarkFace(pending.coord))
      {
        continue;
      }
      const ChunkRenderDemandRecord *demand =
          GetRenderDemandStore().Find(pending.coord);
      const bool demand_unpublished =
          demand &&
          (demand->desired_geom_rev > demand->published_geom_rev ||
           demand->desired_light_rev > demand->published_light_rev ||
           demand->desired_coverage_gen > demand->published_coverage_gen ||
           demand->face_debt_mask != 0 || demand->retained_awaiting_successor);
      // A dark mesh without a queued remesh or an open per-slice demand may be
      // legally dark. Promote only explicit work owners, not darkness alone.
      if (!Dirty.IsPriorityRemesh(pending.coord) && !demand_unpublished)
      {
        continue;
      }
      // Do not spend the reserved kick on an owner that is already obsolete;
      // the normal revision check will discard it, but it cannot clear the
      // currently visible obligation.
      if (demand_unpublished &&
          pending.sourceRevision != MeshRevisions.Current(pending.coord))
      {
        continue;
      }
      urgent_dark_repair = pending.coord;
      have_urgent_dark_repair = true;
      break;
    }
  }
  const bool force_kick_debt =
      ShouldForceGpuKickUnderQueuedDebt(
          queued_n,
          StarveRemeshForHoles || ColumnLoadedNoMeshPressure_ > 0 ||
              VisibleBlackFocusPressure_ >= 20 || have_urgent_dark_repair,
          kick_debt_proxy) ||
      output_queue_progress_kick || reserve_overdue_kick;
  if (force_kick_debt)
  {
    kick_cap = std::max(kick_cap, 1);
  }
  if (output_queue_progress_kick)
  {
    // The mesh scheduler admits up to four outputs per pass and the readback
    // ring has eight slots. Permit a bounded two-kick refill at saturation so
    // queued outputs do not outpace GPU service while leaving most ring slots
    // idle. Keep the cap tied to the current processing quantum.
    const int progress_kick_cap = std::min(2, std::max(1, int((int64_t(max_count) + 1) / 2)));
    kick_cap = std::min(kick_cap, progress_kick_cap);
  }
  int debt_forced_kicks = 0;
  bool aged_replacement_kicked = false;
  const auto kick_pass_t0 = std::chrono::high_resolution_clock::now();
  while (kicked < kick_cap && processed < max_count && budget_left() &&
         pipeline->HasFreeReadbackSlot())
  {
    // Give the entry gate the same single progress slot as urgent visual
    // work. A queued replacement can be the last thing blocking entry.
    auto queued_it = MeshGpuPacketBudget::NextQueued(
        PendingGpuApplies.begin(), PendingGpuApplies.end(), pending_age_now,
        queued_overdue && kicked == 0, have_urgent_dark_repair,
        [&](const PendingGpuApply &p) { return p.coord == urgent_dark_repair; },
        [&](const PendingGpuApply &p) { return !HasDrawableGreedyMesh(p.coord); });
    if (queued_it == PendingGpuApplies.end())
    {
      gpu_profile_kick_stop_reason = "no_queued_item";
      break;
    }
    const bool critical_missing = !HasDrawableGreedyMesh(queued_it->coord);
    const bool critical_dark_repair = have_urgent_dark_repair &&
                                      queued_it->coord == urgent_dark_repair;
    const bool aged_replacement = kicked == 0 && !critical_missing && !critical_dark_repair &&
        MeshGpuPacketBudget::Overdue(queued_it->queuedAt, pending_age_now);
    const bool debt_kick_quota = MeshGpuPacketBudget::ReserveFirstKick(
        EnterGpuQuiesceDrain, force_kick_debt,
        critical_missing || critical_dark_repair || output_queue_progress_kick || aged_replacement,
        kicked);
    // Cost-class: do not start Kick if remaining budget < ~2ms unless this is
    // the reserved debt/output-progress submission.
    constexpr double kKickCostClassMs = 2.0;
    if (!debt_kick_quota && !critical_missing && !critical_dark_repair &&
        budget_ms > 0.0 && (budget_ms - elapsed_ms()) < kKickCostClassMs)
    {
      gpu_profile_kick_stop_reason = "kick_cost_cut";
      break;
    }
    if (UFrameDeadline::ShouldDeferProducer(
            /*critical_progress=*/debt_kick_quota || critical_missing ||
            critical_dark_repair))
    {
      if (!(debt_kick_quota || critical_missing || critical_dark_repair))
      {
        if (force_kick_debt && kicked == 0)
        {
          LastGpuKickDeferReason_ = "frame_deadline";
        }
        gpu_profile_kick_stop_reason = "frame_deadline";
        break;
      }
    }
    if (budget_ms > 0.0 && elapsed_ms() >= budget_ms * kick_cut)
    {
      if (!debt_kick_quota)
      {
        if (force_kick_debt && kicked == 0)
        {
          LastGpuKickDeferReason_ = "kick_cut";
        }
        gpu_profile_kick_stop_reason = "kick_cut";
        break; // Finish-only remainder — avoid Kick counter-sync storm
      }
    }
    bool dropped = false;
    const auto revision_profile_t0 = gpu_process_profile_sample
                                         ? GpuProfileClock::now()
                                         : GpuProfileClock::time_point{};
    // Revision validation can allocate temporary geometry inputs. Keep the
    // executable mesh request in its deque cell until that check completes.
    const bool revision_valid = revision_ok(*queued_it, dropped);
    if (gpu_process_profile_sample)
    {
      gpu_profile_revision_validation_ms +=
          std::chrono::duration<double, std::milli>(GpuProfileClock::now() -
                                                    revision_profile_t0)
              .count();
    }
    if (!revision_valid)
    {
      const auto retired_coord = queued_it->coord;
      PendingGpuApplies.erase(queued_it);
      TouchPendingGpuIndex();
      if (!IsPendingGpuApply(retired_coord))
        GpuExtractInFlight.erase(retired_coord);
      continue;
    }

    PendingGpuApply pending = std::move(*queued_it);
    PendingGpuApplies.erase(queued_it);
    TouchPendingGpuIndex();
    if (!IsPendingGpuApply(pending.coord))
      GpuExtractInFlight.erase(pending.coord);

    bool has_transparent = false;
    const BlockDefinitionCatalog *pinned = pending.inputCatalog.get();
    for (BlockId id : pending.snapshot.blocks)
    {
      if (id == 0)
      {
        continue;
      }
      if (pinned)
      {
        if (CatalogIsTransparent(pinned, id) ||
            CatalogGetRenderStyle(pinned, id) == BlockRenderStyle::Cutout)
        {
          has_transparent = true;
          break;
        }
      }
      else if (registry.IsTransparent(id) ||
               registry.GetRenderStyle(id) == BlockRenderStyle::Cutout)
      {
        has_transparent = true;
        break;
      }
    }
    UGpuMeshSlotAllocator &slot_allocator = pipeline->GetAllocator();
    const bool evicted_gpu_mesh =
        slot_allocator.GetFreeSlotCount() == 0 &&
        TryEvictFarthestGpuMeshForStagingSlot(world, *pipeline);
    const int slot_idx = slot_allocator.AllocateStagingSlot(has_transparent);
    if (slot_idx < 0)
    {
      PendingGpuApplies.push_front(std::move(pending));
      TouchPendingGpuIndex();
      GpuExtractInFlight.insert(PendingGpuApplies.front().coord);
      if (force_kick_debt && kicked == 0)
      {
        LastGpuKickDeferReason_ = evicted_gpu_mesh ? "slot_recycle_retry_failed"
                                                   : "no_evictable_victim";
      }
      gpu_profile_kick_stop_reason = "no_staging_slot";
      break;
    }
    const auto kick_profile_t0 = gpu_process_profile_sample
                                     ? GpuProfileClock::now()
                                     : GpuProfileClock::time_point{};
    UGpuMeshPipeline::ComputeKickProfile kick_stages;
    const bool observe_kick = packed_host_phase::Observe != nullptr;
    GpuStagingSlotKey observed_staging;
    if (observe_kick)
    {
      observed_staging = slot_allocator.CaptureStagingSlotKey(slot_idx);
      ObservePackedHostPhase(pending, observed_staging, packed_host_phase::Point::KickBefore,
                              packed_host_phase::RangeKind::None, packed_host_phase::Outcome::Pending,
                              nullptr, true);
    }
    bool kick_allocation_refused = false;
    const bool kick_succeeded = pipeline->KickComputePasses(
        pending.snapshot, registry, pending.coord, slot_idx, pending.ticket,
        pinned, gpu_process_profile_sample ? &kick_stages : nullptr,
        &kick_allocation_refused);
    if (observe_kick)
      ObservePackedHostPhase(pending, observed_staging, packed_host_phase::Point::KickAfter,
                              packed_host_phase::RangeKind::None,
                              kick_succeeded ? packed_host_phase::Outcome::Ready : packed_host_phase::Outcome::Failed,
                              nullptr, true);
    if (gpu_process_profile_sample)
    {
      const double kick_dispatch_call_ms =
          std::chrono::duration<double, std::milli>(GpuProfileClock::now() -
                                                    kick_profile_t0)
              .count();
      gpu_profile_kick_dispatch_ms += kick_dispatch_call_ms;
      if (kick_dispatch_call_ms > gpu_profile_kick_dispatch_max_ms)
      {
        gpu_profile_kick_dispatch_max_ms = kick_dispatch_call_ms;
        gpu_profile_kick_dispatch_max_coord = pending.coord;
        gpu_profile_kick_dispatch_max_coord_valid = true;
      }
      gpu_profile_kick_pipeline_total_ms += kick_stages.total_ms;
      const double kick_pipeline_attributed_ms =
          kick_stages.eligibility_ms + kick_stages.palette_build_ms +
          kick_stages.readback_slot_ms + kick_stages.cpu_prepare_ms +
          kick_stages.input_upload_ms + kick_stages.mask_dispatch_ms +
          kick_stages.counter_reset_ms + kick_stages.greedy_dispatch_ms +
          kick_stages.counter_copy_submit_ms;
      gpu_profile_kick_pipeline_unattributed_ms +=
          std::max(0.0, kick_stages.total_ms - kick_pipeline_attributed_ms);
      gpu_profile_kick_eligibility_ms += kick_stages.eligibility_ms;
      gpu_profile_kick_palette_build_ms += kick_stages.palette_build_ms;
      gpu_profile_kick_readback_slot_ms += kick_stages.readback_slot_ms;
      gpu_profile_kick_cpu_prepare_ms += kick_stages.cpu_prepare_ms;
      gpu_profile_kick_occupancy_pack_ms += kick_stages.occupancy_pack_ms;
      gpu_profile_kick_block_pack_ms += kick_stages.block_pack_ms;
      gpu_profile_kick_light_pack_ms += kick_stages.light_pack_ms;
      gpu_profile_kick_input_upload_ms += kick_stages.input_upload_ms;
      gpu_profile_kick_mask_dispatch_ms += kick_stages.mask_dispatch_ms;
      gpu_profile_kick_counter_reset_ms += kick_stages.counter_reset_ms;
      gpu_profile_kick_greedy_dispatch_ms += kick_stages.greedy_dispatch_ms;
      gpu_profile_kick_counter_copy_submit_ms +=
          kick_stages.counter_copy_submit_ms;
    }
    if (!kick_succeeded)
    {
      gpu_profile_kick_stop_reason = "gpu_kick_failed";
      pipeline->GetAllocator().FreeSlotByIndex(slot_idx);
      if (kick_allocation_refused)
      {
        // Host preparation has not submitted GL work. Keep the section's
        // executable request in ordinary admission, including its resident
        // deferred link when even the dirty node cannot be allocated.
        if (const auto *chunk = world.GetChunkManager().GetChunk(pending.coord))
          (void)TryAdmitSynchronousMesh(*chunk, false, true);
        ActiveMeshSourceRevision.erase(pending.coord);
        GpuExtractInFlight.erase(pending.coord);
        UJobStageTrace::NoteTerminal(pending.stageTrace, JobStage::Cancelled,
                                     JobTerminalReason::GpuPipelineFailed);
        gpu_profile_kick_stop_reason = "host_storage";
        break;
      }
      ActiveMeshSourceRevision.erase(pending.coord);
      RequeueFailedGpuMesh(pending.coord);
      UJobStageTrace::NoteTerminal(pending.stageTrace, JobStage::Cancelled,
                                   JobTerminalReason::GpuPipelineFailed);
      continue;
    }
    pending.transparent = has_transparent;
    pending.phase = pending.ticket.awaitingCounters
                        ? PendingGpuApply::Phase::Dispatched
                        : PendingGpuApply::Phase::Kicked;
    pending.phaseSince = GpuProfileClock::now();
    pending.kick_notice_step = PendingGpuApply::KickNoticeStep::Stage;
    aged_replacement_kicked |= aged_replacement;
    ++kicked;
    try { PendingGpuApplies.emplace_back(); }
    catch (const std::bad_alloc &)
    {
      GpuDelivery_->pending = std::move(pending);
      GpuDelivery_->kick_handoff = true;
      local_gpu_kick_ms += std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - kick_pass_t0).count();
      LastGpuKickN += kicked;
      LastGpuFinishN += finished;
      LastGpuFinishWatchRimN_ = gpu_finish_watch_rim_n;
      LastMeshGpuKickMs += local_gpu_kick_ms;
      LastMeshGpuFinishMs += local_gpu_finish_ms;
      return processed;
    }
    PendingGpuApplies.back() = std::move(pending);
    TouchPendingGpuIndex();
    if (!TryDispatchGpuKickNotice(PendingGpuApplies.back()))
    {
      local_gpu_kick_ms += std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - kick_pass_t0).count();
      LastGpuKickN += kicked;
      LastGpuFinishN += finished;
      LastGpuFinishWatchRimN_ = gpu_finish_watch_rim_n;
      LastMeshGpuKickMs += local_gpu_kick_ms;
      LastMeshGpuFinishMs += local_gpu_finish_ms;
      return processed;
    }
    if (debt_kick_quota)
    {
      ++debt_forced_kicks;
    }
  }
  local_gpu_kick_ms +=
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - kick_pass_t0)
          .count();
  if (force_kick_debt && kicked == 0 && queued_n > 0 &&
      LastGpuKickDeferReason_.empty())
  {
    LastGpuKickDeferReason_ =
        pipeline->HasFreeReadbackSlot() ? "no_kick" : "no_readback";
  }
  if (gpu_profile_kick_stop_reason.empty() && queued_n > 0 && kicked == 0)
  {
    gpu_profile_kick_stop_reason =
        pipeline->HasFreeReadbackSlot() ? "no_kick" : "no_readback_slot";
  }
  else if (gpu_profile_kick_stop_reason.empty() && kicked >= kick_cap)
  {
    gpu_profile_kick_stop_reason = "kick_cap";
  }
  LastGpuKickDebtForcedN += debt_forced_kicks;

  // J1: second Finish pass with Kick-cut remainder (fences ready mid-Kick).
  // G1-P3b: also after debt-forced kick under focus miss when backlog <12.
  const bool focus_miss_or_holes_finish = StarveRemeshForHoles ||
                                          ColumnLoadedNoMeshPressure_ > 0 ||
                                          VisibleBlackFocusPressure_ >= 20;
  const auto second_finish_pass_t0 = std::chrono::high_resolution_clock::now();
  if (ShouldRunSecondGpuFinishPass(hole_finish_bias, force_kick_debt, kicked,
                                   focus_miss_or_holes_finish) &&
      finished < finish_cap && processed < max_count && budget_left())
  {
    for (size_t i = 0; i < PendingGpuApplies.size() && finished < finish_cap &&
                       finish_attempts < finish_cap * 2 &&
                       processed < max_count && budget_left();)
    {
      if (PendingGpuApplies[i].phase != PendingGpuApply::Phase::Kicked)
      {
        ++i;
        continue;
      }
      ++finish_attempts;
      PendingGpuApply &pending_ref = PendingGpuApplies[i];

      bool dropped = false;
      const auto revision_profile_t0 = gpu_process_profile_sample
                                           ? GpuProfileClock::now()
                                           : GpuProfileClock::time_point{};
      const bool revision_valid = revision_ok(pending_ref, dropped);
      if (gpu_process_profile_sample)
      {
        gpu_profile_revision_validation_ms +=
            std::chrono::duration<double, std::milli>(GpuProfileClock::now() -
                                                      revision_profile_t0)
                .count();
      }
      if (!revision_valid)
      {
        const auto retired_coord = pending_ref.coord;
        PendingGpuApplies.erase(PendingGpuApplies.begin() +
                                static_cast<std::ptrdiff_t>(i));
        TouchPendingGpuIndex();
        if (!IsPendingGpuApply(retired_coord))
          GpuExtractInFlight.erase(retired_coord);
        continue;
      }

      if (!TryDispatchGpuKickNotice(pending_ref))
        return end_range_refusal(second_finish_pass_t0);
      GpuMeshProcessResult gpu_result;
      gpu_result.success = true;
      gpu_result.slotIndex = pending_ref.ticket.slotIndex;
      gpu_result.slotKey = pending_ref.ticket.slotKey;
      uint32_t quad_count = 0;
      const auto quad_finish_profile_t0 = gpu_process_profile_sample
                                              ? GpuProfileClock::now()
                                              : GpuProfileClock::time_point{};
      const auto st = finish_packed(pending_ref, gpu_result, quad_count);
      const double quad_finish_call_ms =
          gpu_process_profile_sample
              ? std::chrono::duration<double, std::milli>(
                    GpuProfileClock::now() - quad_finish_profile_t0)
                    .count()
              : 0.0;
      if (gpu_process_profile_sample)
      {
        gpu_profile_quad_finish_ms += quad_finish_call_ms;
        if (quad_finish_call_ms > gpu_profile_quad_finish_max_ms)
        {
          gpu_profile_quad_finish_max_ms = quad_finish_call_ms;
          gpu_profile_quad_finish_max_coord = pending_ref.coord;
          gpu_profile_quad_finish_max_coord_valid = true;
        }
      }
      if (st == UGpuMeshPipeline::GpuFinishStatus::AllocationDeferred)
        return end_range_refusal(second_finish_pass_t0);
      if (st == UGpuMeshPipeline::GpuFinishStatus::Ready)
      {
        ++gpu_profile_quad_ready_n;
      }
      if (st == UGpuMeshPipeline::GpuFinishStatus::NotReady)
      {
        ++gpu_profile_quad_not_ready_n;
        ++LastGpuFinishNotReadyN;
        ++i;
        continue;
      }
      if (st == UGpuMeshPipeline::GpuFinishStatus::Failed)
      {
        ++gpu_profile_quad_failed_n;
      }
      if (st == UGpuMeshPipeline::GpuFinishStatus::Ready &&
          pending_ref.stageTrace.job_id != 0)
      {
        NoteMeshJobStage(pending_ref.stageTrace, JobStage::GpuReady);
      }
      auto &pending = GpuDelivery_->pending;
      pending = std::move(pending_ref);
      PendingGpuApplies.erase(PendingGpuApplies.begin() +
                              static_cast<std::ptrdiff_t>(i));
      TouchPendingGpuIndex();
      if (std::none_of(PendingGpuApplies.begin(), PendingGpuApplies.end(),
                       [&](const auto &entry) { return entry.coord == pending.coord; }))
        GpuExtractInFlight.erase(pending.coord);
      if (st == UGpuMeshPipeline::GpuFinishStatus::Failed)
      {
        fail_ticket(pending, JobTerminalReason::GpuPipelineFailed);
        ResetGpuDelivery();
        RequeueFailedGpuMesh(pending.coord);
        continue;
      }
      gpu_result.quadCount = quad_count;
      gpu_result.transparent = pending.transparent;
      gpu_result.provisionalLightPreview =
          pending.snapshot.provisionalLightPreview;
      const auto commit_profile_t0 = gpu_process_profile_sample
                                         ? GpuProfileClock::now()
                                         : GpuProfileClock::time_point{};
      GpuDelivery_->result = std::move(gpu_result);
      GpuDelivery_->waiting = true;
      if (packed_host_phase::Observe)
        ObservePackedHostPhase(pending, pending.ticket.slotKey, packed_host_phase::Point::Delivery,
                                packed_host_phase::RangeKind::None, packed_host_phase::Outcome::Ready,
                                &GpuDelivery_->result, false);
      const bool committed = PublishGpuDelivery(world, registry);
      if (GpuDelivery_->waiting)
      {
        LastGpuKickN += kicked;
        LastGpuFinishN += finished;
        return processed;
      }
      if (gpu_process_profile_sample)
      {
        gpu_profile_commit_ms += std::chrono::duration<double, std::milli>(
                                     GpuProfileClock::now() - commit_profile_t0)
                                     .count();
      }
      if (committed)
      {
        NoteGpuPipelineProgress(pending.coord);
        ++processed;
        ++finished;
        ++stats.Completed;
        if (pending.accepted_input_stale &&
            HasDrawableGreedyMesh(pending.coord) &&
            !Dirty.Contains(pending.coord))
        {
          // Sysreset v3 D4: light/geom Accept Retain — no Dirty, no FaceDebt
          // (FaceDebt+Dirty only geom/material mismatch / PublishedEmpty).
          ++MeshApplyStaleAcceptedRefreshCount;
        }
        if (FmDirtyGpuWatchAge_.erase(pending.coord) > 0)
        {
          ++FmDirtyToGpuFinishMatchN_;
        }
      }
    }
  }

  local_gpu_finish_ms +=
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - second_finish_pass_t0)
          .count();
  LastGpuKickN += kicked;
  LastGpuFinishN += finished;
  LastGpuFinishWatchRimN_ = gpu_finish_watch_rim_n;
  LastMeshGpuKickMs += local_gpu_kick_ms;
  LastMeshGpuFinishMs += local_gpu_finish_ms;
  if (gpu_process_profile_sample)
  {
    const double total_ms =
        std::chrono::duration<double, std::milli>(GpuProfileClock::now() -
                                                  gpu_process_profile_start)
            .count();
    const double measured_ms =
        gpu_profile_revision_validation_ms + gpu_profile_counter_poll_ms +
        gpu_profile_quad_finish_ms + gpu_profile_kick_dispatch_ms +
        gpu_profile_commit_ms;
    const double other_ms = std::max(0.0, total_ms - measured_ms);
    *gpu_process_profile_sink
        << "{\"kind\":\"gpu_mesh_process_profile\",\"seq\":"
        << gpu_process_profile_seq
        << ",\"pending_begin\":" << gpu_profile_pending_begin
        << ",\"pending_end\":" << PendingGpuApplies.size()
        << ",\"processed\":" << processed << ",\"free_readback_begin\":"
        << (gpu_profile_free_readback_begin ? 1 : 0)
        << ",\"queued_first_mesh_begin\":"
        << gpu_profile_queued_first_mesh_begin
        << ",\"queued_remesh_begin\":" << gpu_profile_queued_remesh_begin
        << ",\"focus_missing_queued_begin\":"
        << gpu_profile_focus_missing_queued_begin
        << ",\"oldest_pending_ms\":" << gpu_profile_oldest_pending_ms
        << ",\"oldest_queued_ms\":" << gpu_profile_oldest_queued_ms
        << ",\"oldest_dispatched_ms\":" << gpu_profile_oldest_dispatched_ms
        << ",\"oldest_kicked_ms\":" << gpu_profile_oldest_kicked_ms
        << ",\"oldest_focus_missing_queued_ms\":"
        << gpu_profile_oldest_focus_missing_queued_ms
        << ",\"max_count\":" << max_count << ",\"budget_ms\":" << budget_ms
        << ",\"queued_begin\":" << queued_n
        << ",\"output_progress_kick\":" << (output_queue_progress_kick ? 1 : 0)
        << ",\"aged_replacement_kicked\":" << (aged_replacement_kicked ? 1 : 0)
        << ",\"kick_cap\":" << kick_cap << ",\"finish_cap\":" << finish_cap
        << ",\"entry_drain\":" << (EnterGpuQuiesceDrain ? 1 : 0)
        << ",\"force_kick_debt\":" << (force_kick_debt ? 1 : 0)
        << ",\"debt_forced_kicks\":" << debt_forced_kicks
        << ",\"kick_stop_reason\":\"" << gpu_profile_kick_stop_reason << "\""
        << ",\"kicked\":" << kicked << ",\"finished\":" << finished
        << ",\"finish_attempts\":" << finish_attempts
        << ",\"max_kick_dispatch_ms\":" << gpu_profile_kick_dispatch_max_ms
        << ",\"max_kick_dispatch_coord_valid\":"
        << (gpu_profile_kick_dispatch_max_coord_valid ? 1 : 0)
        << ",\"max_kick_dispatch_coord\":";
    if (gpu_profile_kick_dispatch_max_coord_valid)
    {
      *gpu_process_profile_sink << "[" << gpu_profile_kick_dispatch_max_coord.x
                                << "," << gpu_profile_kick_dispatch_max_coord.y
                                << "," << gpu_profile_kick_dispatch_max_coord.z
                                << "]";
    }
    else
    {
      *gpu_process_profile_sink << "null";
    }
    *gpu_process_profile_sink
        << ",\"max_quad_finish_ms\":" << gpu_profile_quad_finish_max_ms
        << ",\"max_quad_finish_coord_valid\":"
        << (gpu_profile_quad_finish_max_coord_valid ? 1 : 0)
        << ",\"max_quad_finish_coord\":";
    if (gpu_profile_quad_finish_max_coord_valid)
    {
      *gpu_process_profile_sink << "[" << gpu_profile_quad_finish_max_coord.x
                                << "," << gpu_profile_quad_finish_max_coord.y
                                << "," << gpu_profile_quad_finish_max_coord.z
                                << "]";
    }
    else
    {
      *gpu_process_profile_sink << "null";
    }
    *gpu_process_profile_sink
        << ",\"counter_ready_n\":" << gpu_profile_counter_ready_n
        << ",\"counter_not_ready_n\":" << gpu_profile_counter_not_ready_n
        << ",\"counter_failed_n\":" << gpu_profile_counter_failed_n
        << ",\"quad_ready_n\":" << gpu_profile_quad_ready_n
        << ",\"quad_not_ready_n\":" << gpu_profile_quad_not_ready_n
        << ",\"quad_failed_n\":" << gpu_profile_quad_failed_n
        << ",\"total_ms\":" << total_ms << ",\"phase_ms\":{"
        << "\"revision_validation\":" << gpu_profile_revision_validation_ms
        << ",\"counter_poll\":" << gpu_profile_counter_poll_ms
        << ",\"counter_fence_wait\":" << gpu_profile_counter_fence_wait_ms
        << ",\"counter_readback_access\":" << gpu_profile_counter_readback_ms
        << ",\"packed_emit_dispatch\":" << gpu_profile_packed_emit_ms
        << ",\"quad_readback_copy\":" << gpu_profile_quad_readback_copy_ms
        << ",\"quad_finish\":" << gpu_profile_quad_finish_ms
        << ",\"kick_dispatch\":" << gpu_profile_kick_dispatch_ms
        << ",\"kick_pipeline_total\":" << gpu_profile_kick_pipeline_total_ms
        << ",\"kick_pipeline_unattributed\":"
        << gpu_profile_kick_pipeline_unattributed_ms
        << ",\"kick_eligibility\":" << gpu_profile_kick_eligibility_ms
        << ",\"kick_palette_build\":" << gpu_profile_kick_palette_build_ms
        << ",\"kick_readback_slot\":" << gpu_profile_kick_readback_slot_ms
        << ",\"kick_cpu_prepare\":" << gpu_profile_kick_cpu_prepare_ms
        << ",\"kick_occupancy_pack\":" << gpu_profile_kick_occupancy_pack_ms
        << ",\"kick_block_pack\":" << gpu_profile_kick_block_pack_ms
        << ",\"kick_light_pack\":" << gpu_profile_kick_light_pack_ms
        << ",\"kick_input_upload\":" << gpu_profile_kick_input_upload_ms
        << ",\"kick_mask_dispatch\":" << gpu_profile_kick_mask_dispatch_ms
        << ",\"kick_counter_reset\":" << gpu_profile_kick_counter_reset_ms
        << ",\"kick_greedy_dispatch\":" << gpu_profile_kick_greedy_dispatch_ms
        << ",\"kick_counter_copy_submit\":"
        << gpu_profile_kick_counter_copy_submit_ms
        << ",\"commit\":" << gpu_profile_commit_ms << ",\"other\":" << other_ms
        << "}}\n";
    gpu_process_profile_sink->flush();
  }
  return processed;
}

static std::pair<std::ostream *, uint64_t> MeshApplyProfileOutput()
{
  static std::ofstream apply_profile_file;
  static uint64_t apply_profile_sequence = 0;
  static const char *const profile_enabled_env =
      std::getenv("CUBA_MESH_APPLY_PROFILE");
  std::ostream *profile_sink = nullptr;
  uint64_t profile_sequence = 0;
  if (profile_enabled_env && profile_enabled_env[0] == '1')
  {
    profile_sequence = ++apply_profile_sequence;
    if (profile_sequence % 8 == 0)
    {
      if (!apply_profile_file.is_open())
      {
        const char *profile_path = std::getenv("CUBA_MESH_APPLY_PROFILE_PATH");
        if (profile_path && profile_path[0] != '\0')
        {
          apply_profile_file.open(profile_path, std::ios::out | std::ios::app);
        }
      }
      if (apply_profile_file.good())
      {
        profile_sink = &apply_profile_file;
      }
    }
  }
  return {profile_sink, profile_sequence};
}

void UChunkMeshCache::ApplyMeshResult(const UBlockWorld &world,
                                      UBlockRegistry &registry,
                                      MeshBuildResult &&result, bool *defer_delivery)
{
  const bool awaiting_light = ApplyingAwaitingLight_ &&
      &ApplyingAwaitingLight_->result == &result;
  auto [profile_sink, profile_sequence] = MeshApplyProfileOutput();
  UMeshApplyProfileRecorder apply_profile(
      profile_sink, profile_sequence, result.coord, result.sourceRevision,
      result.batches.size(), result.GpuExtractPending);
  LastApplyWasRetainedPrior_ = false;
  const auto note_terminal = [&](JobTerminalReason reason)
  {
    if (result.jobId == 0)
    {
      return;
    }
    JobStageSpan span = result.stageTrace;
    span.cx = result.coord.x;
    span.cy = result.coord.y;
    span.cz = result.coord.z;
    span.desired_geom_rev = MeshRevisions.Current(result.coord);
    if (!span.world_epoch)
      span.world_epoch = CaptureStore.WorldEpoch();
    if (const UChunk *chunk = world.GetChunkManager().GetChunk(result.coord))
    {
      span.desired_light_rev = chunk->GetLightFieldRevision();
    }
    const auto published = GreedyCache.find(result.coord);
    if (published != GreedyCache.end())
    {
      span.published_geom_rev = published->second.PublishRevs.geom_rev;
      span.published_light_rev = published->second.PublishRevs.light_rev;
    }
    UJobStageTrace::NoteTerminal(span, JobStage::Retired, reason);
  };
  const auto defer_or_requeue_awaiting = [&](bool allocation_refused)
  {
    if (allocation_refused || awaiting_light || !TryTransferMeshRetryToDirty(world, result.coord))
    {
      *defer_delivery = true;
      return;
    }
    CaptureStore.Invalidate(result.coord);
    note_terminal(JobTerminalReason::PublicationRejected);
  };
  if (!DeferredSynchronousMeshes.Empty())
  {
    const auto *chunk = world.GetChunkManager().GetChunk(result.coord);
    if (chunk && chunk->MeshAdmission.owner == &DeferredSynchronousMeshes)
    {
      LastApplyWasRetainedPrior_ = true;
      note_terminal(JobTerminalReason::SupersededByNewerRevision);
      return;
    }
  }
  if ((awaiting_light && ApplyingAwaitingLight_->cancelled) ||
      !MeshCaptureOwnerStillCurrent(world, result.sourceWorldEpoch,
                                    result.sourceCaptureGeneration,
                                    result.lightInputs))
  {
    ++MeshApplyStaleCount;
    note_terminal(JobTerminalReason::SubmissionEpochChanged);
    return;
  }
  const bool catalog_ok =
      result.InputCatalog == registry.GetDefinitionsCatalogSnapshot() &&
      (result.lightInputs != MeshLightInputs::PhysicalField ||
       result.InputCatalog == result.GeometryInputs.catalog);
  const bool current_physical_geometry =
      IsCurrentPhysicalGeometry(world, registry, result);
  const bool completed_physical_geometry = current_physical_geometry &&
                                           !result.GpuExtractPending &&
                                           !result.PendingSnapshot;
  const MeshApplyStaleInputReason stale_reason =
      (result.IndependentPhysicalField || result.GpuExtractPending ||
       completed_physical_geometry ||
       result.lightInputs == MeshLightInputs::PhysicalField) &&
              current_physical_geometry
          ? MeshApplyStaleInputReason::Ok
          : ChunkMeshSnapshot::ClassifyStaleInput(
                result.InputStampsValid, catalog_ok, result.InputStamps, world,
                result.InputLightHaloSignatures, result.CertifiedPaddedLight);
  const bool accept_input_stale =
      result.lightInputs == MeshLightInputs::Baked &&
      !result.CertifiedPaddedLight &&
      (stale_reason == MeshApplyStaleInputReason::Light ||
       (stale_reason == MeshApplyStaleInputReason::Geom &&
        HasDrawableGreedyMesh(result.coord)));
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::StaleOwnerPolicy);
  if (stale_reason != MeshApplyStaleInputReason::Ok && !accept_input_stale)
  {
    ++MeshApplyStaleCount;
    ++MeshApplyStaleVisualCount;
    switch (stale_reason)
    {
    case MeshApplyStaleInputReason::StampInvalid:
      ++MeshApplyStaleStampInvalidCount;
      break;
    case MeshApplyStaleInputReason::Catalog:
      ++MeshApplyStaleCatalogCount;
      break;
    case MeshApplyStaleInputReason::Geom:
      ++MeshApplyStaleGeomCount;
      break;
    case MeshApplyStaleInputReason::Light:
      ++MeshApplyStaleLightCount;
      break;
    case MeshApplyStaleInputReason::Ok:
      break;
    }
    JobTerminalReason terminal_reason = JobTerminalReason::StaleInputStamp;
    switch (stale_reason)
    {
    case MeshApplyStaleInputReason::StampInvalid:
      terminal_reason = JobTerminalReason::StaleInputStamp;
      break;
    case MeshApplyStaleInputReason::Catalog:
      terminal_reason = JobTerminalReason::StaleCatalog;
      break;
    case MeshApplyStaleInputReason::Geom:
      terminal_reason = JobTerminalReason::StaleGeometryInput;
      break;
    case MeshApplyStaleInputReason::Light:
      terminal_reason = JobTerminalReason::StaleLightInput;
      break;
    case MeshApplyStaleInputReason::Ok:
      break;
    }
    if (defer_delivery && result.lightInputs == MeshLightInputs::PhysicalField &&
        world.GetChunkManager().HasChunk(result.coord))
    {
      const auto owner = ActiveMeshSourceRevision.find(result.coord);
      if (owner != ActiveMeshSourceRevision.end() && owner->second == result.sourceRevision)
      {
        if (!TryTransferMeshRetryToDirty(world, result.coord))
        {
          *defer_delivery = true;
          return;
        }
        CaptureStore.Invalidate(result.coord);
        note_terminal(terminal_reason);
        return;
      }
    }
    note_terminal(terminal_reason);
    CaptureStore.Invalidate(result.coord);
    const auto active = ActiveMeshSourceRevision.find(result.coord);
    if (active != ActiveMeshSourceRevision.end() &&
        active->second == result.sourceRevision)
      ActiveMeshSourceRevision.erase(active);
    if (world.GetChunkManager().HasChunk(result.coord))
    {
      const bool drawable = HasDrawableGreedyMesh(result.coord);
      if (!(stale_reason == MeshApplyStaleInputReason::Light && drawable))
      {
        if (drawable)
          Dirty.MarkDirty(result.coord);
        else
          Dirty.MarkDirtyPriority(result.coord);
      }
    }
    return;
  }
  if (accept_input_stale && stale_reason == MeshApplyStaleInputReason::Light)
    ++MeshApplyStaleLightAcceptedCount;
  if (accept_input_stale && stale_reason == MeshApplyStaleInputReason::Geom)
    ++MeshApplyStaleGeomAcceptedCount;
  const bool refresh_after_accept_stale =
      accept_input_stale && (stale_reason == MeshApplyStaleInputReason::Light ||
                             stale_reason == MeshApplyStaleInputReason::Geom);
  auto abandon_fm_watch = [&]()
  {
    // Orphan hygiene: drop watch without counting as GPU finish match.
    FmDirtyGpuWatchAge_.erase(result.coord);
  };
  if (!world.GetChunkManager().HasChunk(result.coord))
  {
    abandon_fm_watch();
    note_terminal(JobTerminalReason::ChunkNotResident);
    return;
  }
  const uint64_t expected_revision = MeshRevisions.Current(result.coord);
  const auto revisionIt = ActiveMeshSourceRevision.find(result.coord);
  if (revisionIt == ActiveMeshSourceRevision.end())
  {
    // CancelOutside / Invalidate cleared Active before Drain. Silent drop of a
    // hole left miss sticky while Dirty plateaued on remesh (manual 213543).
    ++MeshApplyDropNoActiveCount;
    if (!HasDrawableGreedyMesh(result.coord) && !Dirty.Contains(result.coord))
    {
      Dirty.MarkDirtyPriority(result.coord);
      InstancesDirty = true;
      GreedyBatchesDirty = true;
      CrossBatchesDirty = true;
    }
    abandon_fm_watch();
    note_terminal(JobTerminalReason::NoActiveOwner);
    return;
  }
  const MeshApplyRevDecision decision = ClassifyMeshApplyRevision(
      true, revisionIt->second, result.sourceRevision, expected_revision);
  if (decision == MeshApplyRevDecision::DiscardOlderKeepActive)
  {
    // Older async result — keep Active tracking for the newer in-flight rev.
    ++MeshApplySupersededCount;
    abandon_fm_watch();
    note_terminal(JobTerminalReason::SupersededByNewerRevision);
    return;
  }
  if (decision == MeshApplyRevDecision::RemeshObsoleteTracked)
  {
    if (defer_delivery && result.lightInputs == MeshLightInputs::PhysicalField)
    {
      if (!TryTransferMeshRetryToDirty(world, result.coord))
      {
        *defer_delivery = true;
        return;
      }
      CaptureStore.Invalidate(result.coord);
      ++MeshApplyStaleCount;
      ++MeshApplyStaleRevCount;
      abandon_fm_watch();
      note_terminal(JobTerminalReason::CurrentRevisionAdvanced);
      return;
    }
    ActiveMeshSourceRevision.erase(revisionIt);
    GpuExtractInFlight.erase(result.coord);
    // Tracked rev is obsolete vs Current — remesh WITHOUT bumping revision.
    // Remesh class only (TD-ARCH-029); MarkDirtyPriority for holes only.
    ++MeshApplyStaleCount;
    ++MeshApplyStaleRevCount;
    if (!HasDrawableGreedyMesh(result.coord) && !Dirty.Contains(result.coord))
    {
      Dirty.MarkDirtyPriority(result.coord);
    }
    else
    {
      Dirty.MarkDirty(result.coord);
    }
    InstancesDirty = true;
    GreedyBatchesDirty = true;
    CrossBatchesDirty = true;
    abandon_fm_watch();
    note_terminal(JobTerminalReason::CurrentRevisionAdvanced);
    return;
  }

  std::optional<SectionNoSurfaceProof> no_surface;
  bool no_surface_checked = false;
  if (completed_physical_geometry && !HasCrossInstances(result.crossCenters) &&
      std::none_of(
          result.batches.begin(), result.batches.end(), [](const auto &batch)
          { return !batch.vertices.empty() && !batch.indices.empty(); }))
  {
    no_surface_checked = true;
    no_surface = UGreedyMesher::CaptureNoSurface(world, result.coord, registry,
                                                 result.InputCatalog);
  }
  const bool proven_no_draw =
      no_surface && no_surface->Matches(result.GeometryInputs);
  // Empty transparent/fluid output is completed geometry too. Only the
  // private opaque/AIR NoSurface proof can skip actual field pairing.
  if (completed_physical_geometry && !proven_no_draw)
  {
    std::optional<SectionRenderLightSnapshot> light;
    bool settled = false;
    try
    {
      light = world.CaptureRenderLightSnapshot(result.coord);
      const auto *chunk = world.GetChunkManager().GetChunk(result.coord);
      settled = light && light->MatchesGeometry(result.GeometryInputs) &&
          LightSettlementMatchesCurrentCalculation(
              GetRenderDemandStore().Find(result.coord), chunk,
              CaptureStore.WorldEpoch(), world, light->LightCatalog());
    }
    catch (const std::bad_alloc &)
    {
      if (!defer_delivery)
        throw;
      *defer_delivery = true;
      return;
    }
    if (settled)
    {
      // A calculated field may advance while a certified mesh is computing or
      // waiting in Completed. Keep the original geometry/source stamps and
      // pair the actual current field only after executable ownership passed.
      result.RenderLight = *light;
      result.IndependentPhysicalField = true;
      result.ProvisionalLightPreview = false;
      Dirty.Erase(result.coord);
      RemeshAfterApply.erase(result.coord);
    }
    else
    {
      bool allocation_refused = false;
      if (RetainGeometryAwaitingLight(world, registry, std::move(result),
                                      nullptr, &allocation_refused))
        return;
      if (defer_delivery)
      {
        defer_or_requeue_awaiting(allocation_refused);
        return;
      }
      ActiveMeshSourceRevision.erase(revisionIt);
      CaptureStore.Invalidate(result.coord);
      RequeueDirtyPriority(result.coord,
                           MeshRevisionBumpReason::PriorityWorldCoreRepair);
      note_terminal(JobTerminalReason::PublicationRejected);
      return;
    }
  }

  // N04 I3t: accepted light/geom stale on prior drawable — hold prior sole live
  // image; Dirty-refresh (H4) without publishing wrong bake / dual MDI+packed.
  // SoT 100303: never hold without drawable (empty spoof → SoftDefer hole).
  {
    const bool has_drawable = HasDrawableGreedyMesh(result.coord);
    const bool had_lit_mesh =
        has_drawable && ChunkHasLitDrawableFace(result.coord);
    const bool had_live_lit_gpu = ChunkHasLiveGpuDraw(result.coord) &&
                                  ChunkHasLitDrawableFace(result.coord);
    const bool accepted_geom_stale =
        refresh_after_accept_stale &&
        stale_reason == MeshApplyStaleInputReason::Geom;
    // Sysreset v6: CPU geom-stale dark over prior lit → reject + one
    // light-fresh. GPU packed path checks dark at CommitGpuMeshResult
    // (hasFullyDarkFace).
    if (!result.GpuExtractPending &&
        ShouldRejectDarkOnGeomStaleAccept(
            BatchesHaveFullyDarkFace(result.batches) &&
                !BatchesHaveLitDrawableFace(result.batches),
            accepted_geom_stale, had_lit_mesh, had_live_lit_gpu))
    {
      ActiveMeshSourceRevision.erase(revisionIt);
      GpuExtractInFlight.erase(result.coord);
      if (ShouldRetainPriorLitOverUnlitCandidate(
              had_lit_mesh, had_live_lit_gpu, true,
              GetPriorLitHoldAgeMs(result.coord)))
      {
        NotePriorLitHold(result.coord);
      }
      if (!Dirty.Contains(result.coord))
      {
        MarkDirtyPriority(result.coord);
      }
      else
      {
        RequestRemeshAfterApply(result.coord);
      }
      abandon_fm_watch();
      LastApplyWasRetainedPrior_ = true;
      note_terminal(JobTerminalReason::DarkMeshRejected);
      return;
    }
    const auto git = GreedyCache.find(result.coord);
    const bool gpu_resident =
        git != GreedyCache.end() && git->second.GpuResident;
    const bool pipe_has_mesh =
        GpuPipeline != nullptr && GpuPipeline->HasGpuMesh(result.coord);
    if (IsI3tEmptySpoofHoldSkipped(refresh_after_accept_stale, has_drawable,
                                   gpu_resident, pipe_has_mesh))
    {
      ++I3tHoldEmptySpoofN;
    }
    if (ShouldI3tHoldPriorOnAcceptedStale(refresh_after_accept_stale,
                                          has_drawable, gpu_resident,
                                          pipe_has_mesh))
    {
      ActiveMeshSourceRevision.erase(revisionIt);
      GpuExtractInFlight.erase(result.coord);
      // Sysreset v3 D4: I3t light Accept Retain — no Dirty, no FaceDebt.
      ++MeshApplyStaleAcceptedRefreshCount;
      abandon_fm_watch();
      LastApplyWasRetainedPrior_ = true;
      // A21 P2.6: Retain must keep successor demand (geom/light desire).
      if (kChunkDemandShadow())
      {
        uint64_t succ_geom = 0;
        uint64_t succ_light = 0;
        if (const UChunk *ch = world.GetChunkManager().GetChunk(result.coord))
        {
          succ_geom = GetChunkMeshRevision(result.coord);
          succ_light = ch->GetLightFieldRevision();
        }
        UChunkRenderDemandStore &demand = GetRenderDemandStore();
        demand.BindIdentity(result.coord, CaptureStore.WorldEpoch(),
                            ChunkIncarnationAt(world, result.coord));
        const uint64_t attempt_id = DemandActiveAttemptId(demand, result.coord);
        demand.NoteInstallResult(result.coord,
                                 InstallResult::RetainedAwaitingSuccessor,
                                 /*published_geom_rev=*/0,
                                 /*published_light_rev=*/0, attempt_id);
        {
          JobStageSpan span{};
          span.cx = result.coord.x;
          span.cy = result.coord.y;
          span.cz = result.coord.z;
          span.stage = JobStage::Published;
          span.outcome =
              static_cast<uint8_t>(InstallResult::RetainedAwaitingSuccessor);
          span.terminal_reason = JobTerminalReason::SoftDeferPriorMeshRetained;
          span.job_id = result.jobId;
          span.created_ms = result.stageTrace.created_ms;
          span.attempt_id =
              result.jobId != 0 ? result.stageTrace.attempt_id : attempt_id;
          span.source_geom_rev = result.sourceRevision;
          span.source_light_rev =
              result.InputStampsValid ? result.InputStamps[0].light : 0;
          (void)StampChunkRenderDemandTrace(span, demand, result.coord);
          if (result.jobId != 0)
          {
            NoteMeshJobStage(
                span, JobStage::Published,
                static_cast<uint8_t>(InstallResult::RetainedAwaitingSuccessor));
          }
          else
          {
            UJobStageTrace::Note(span);
          }
        }
        (void)demand.NoteDemand(result.coord, succ_geom, succ_light,
                                /*desired_coverage_gen=*/0,
                                /*now_ms=*/0.0, CaptureStore.WorldEpoch(),
                                ChunkIncarnationAt(world, result.coord));
      }
      return;
    }
  }

  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::GpuExtractDispatch);
  // GPU packed-quad path: defer GL compute out of ApplyMeshResult so async
  // drain stays fast and MeshEmergeTotalBudgetMs is not blown on one chunk.
  if (result.GpuExtractPending && result.PendingSnapshot)
  {
    EnsureGpuPipeline();
    if (Render.GpuPackedMeshing && GpuPipeline && GpuPipeline->IsReady())
    {
      // F1: remesh Queued respects ring budget; FirstMesh holes always enqueue.
      const bool missing_first = !HasDrawableGreedyMesh(result.coord);
      if (!missing_first && !TryConsumeEnqueueGpu())
      {
        ActiveMeshSourceRevision.erase(revisionIt);
        GpuExtractInFlight.erase(result.coord);
        // Era47 P3: under enter lit-quiesce park RAA instead of Dirty refeed.
        if (EnterLitQuiesce)
        {
          RequestRemeshAfterApply(result.coord);
          ++MarkDirtyToRaaN;
          if (IsPendingGpuApply(result.coord))
          {
            PreferKickPendingGpuQueued(result.coord);
          }
        }
        else
        {
          Dirty.MarkDirty(result.coord);
        }
        InstancesDirty = true;
        GreedyBatchesDirty = true;
        CrossBatchesDirty = true;
        note_terminal(JobTerminalReason::GpuAdmissionDeferred);
        return;
      }
      if (missing_first)
      {
        (void)TryConsumeEnqueueGpu(); // best-effort; never deny FirstMesh
      }
      // Admission precedes transfer of the immutable capture into the pending
      // queue. The fixed staging reservation also bounds queued work which has
      // not obtained a physical slot yet. Shared catalogs/field resources and
      // the globally preallocated pipeline buffers have separate owners.
      size_t gpu_bytes = MeshGpuPacketBudget::Minimum(sizeof(PendingGpuApply));
      bool gpu_bytes_valid = true;
      for (const auto &cross : result.crossCenters)
      {
        constexpr size_t node_bytes = sizeof(decltype(result.crossCenters)::value_type) +
                                      3 * sizeof(void *);
        const auto limit = std::numeric_limits<size_t>::max();
        if (gpu_bytes > limit - node_bytes ||
            cross.second.capacity() >
                (limit - gpu_bytes - node_bytes) / sizeof(CrossInstanceGpu))
        {
          gpu_bytes_valid = false;
          break;
        }
        gpu_bytes += node_bytes + cross.second.capacity() * sizeof(CrossInstanceGpu);
      }
      PendingGpuApply *slot = nullptr;
      std::unique_ptr<UPipelineCreditGuard> gpu_credit;
      bool inserted = false;
      try
      {
        if (gpu_bytes_valid)
          gpu_credit = MeshGpuPacketBudget::Reserve(gpu_bytes);
        if (gpu_credit)
        {
          const bool front = MeshFocusValid && missing_first &&
              ChunkRepairHorizontalDistance({result.coord.x, result.coord.z},
                                            {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z}) <= MeshFocusRadiusChunks;
          // Complete potentially allocating ownership changes before moving
          // the only executable result out of the caller's retry batch.
          inserted = GpuExtractInFlight.insert(result.coord).second;
          slot = front ? &PendingGpuApplies.emplace_front() : &PendingGpuApplies.emplace_back();
        }
      }
      catch (const std::bad_alloc &)
      {
        if (inserted) GpuExtractInFlight.erase(result.coord);
        if (!defer_delivery) throw;
        *defer_delivery = true;
        LastApplyWasRetainedPrior_ = true;
        return;
      }
      if (!slot)
      {
        ActiveMeshSourceRevision.erase(revisionIt);
        GpuExtractInFlight.erase(result.coord);
        Dirty.MarkDirtyPriority(result.coord);
        note_terminal(JobTerminalReason::GpuAdmissionDeferred);
        return;
      }
      static_assert(std::is_nothrow_move_assignable_v<PendingGpuApply>);
      auto &pending = *slot;
      pending.coord = result.coord;
      pending.sourceRevision = result.sourceRevision;
      pending.snapshot = std::move(*result.PendingSnapshot);
      pending.resultCredit = std::move(result.ResultCredit);
      pending.gpuCredit = std::move(gpu_credit);
      pending.inputCatalog = std::move(result.InputCatalog);
      pending.crossCenters = std::move(result.crossCenters);
      pending.accepted_input_stale = refresh_after_accept_stale;
      pending.accepted_geom_stale =
          refresh_after_accept_stale &&
          stale_reason == MeshApplyStaleInputReason::Geom;
      pending.stageTrace = result.stageTrace;
      pending.queuedAt = std::chrono::steady_clock::now();
      pending.phaseSince = pending.queuedAt;
      if (pending.stageTrace.job_id != 0)
      {
        NoteMeshJobStage(pending.stageTrace, JobStage::GpuQueued);
      }
      result.PendingSnapshot.reset();
      result.GpuExtractPending = false;
      TouchPendingGpuIndex();
      return;
    }
  }

  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::LegacyFallback);

  // Legacy GPF1 readback path (fallback).
  if (result.GpuExtractPending && result.PendingSnapshot && MesherBackend)
  {
    const BlockDefinitionCatalog *pinned = result.InputCatalog.get();
    try
    {
      const auto old_output_capacity = result.batches.capacity();
      const bool extracted = MesherBackend->TryExtractOpaqueToBatches(
          *result.PendingSnapshot, registry, result.coord, result.batches,
          /*deferred_no_gpu_readback=*/false,
          /*greedy_merge_rects=*/false, pinned);
      if (extracted)
      {
        if (IsGreedyStorageTraceEnabled() && typeid(*MesherBackend) == typeid(UGpuGreedyMesher))
          ObserveGpuBatchReadbackStorage(result, old_output_capacity);
      }
      else
      {
        const auto quads = MesherBackend->BuildChunkMesh(*result.PendingSnapshot,
                                                       registry, pinned);
        BuildGreedyFaceBatches(quads, registry, result.coord, result.batches, pinned);
      }
    }
    catch (const std::bad_alloc &)
    {
      if (!defer_delivery)
        throw;
      result.batches.clear();
      LastApplyWasRetainedPrior_ = true;
      *defer_delivery = true;
      return;
    }
    result.PendingSnapshot.reset();
    result.GpuExtractPending = false;
    // Deferred extraction has only now produced completed vertex geometry.
    // Re-enter the normal completed-result validation while its executable
    // owner is still retained: pair the current physical field, or keep one
    // GeometryAwaitingLight owner. Publishing the raw capture's zero light
    // here otherwise bypasses both paths and repeatedly rejects first meshes.
    // Pending flags are cleared, so this conversion re-entry occurs once.
    ApplyMeshResult(world, registry, std::move(result), defer_delivery);
    return;
  }
  const bool completed_flat_geometry =
      world.GetLightingConfigurationIdentity() == static_cast<uint64_t>(LightingMode::Flat) &&
      result.lightInputs == MeshLightInputs::Baked && result.InputStampsValid &&
      stale_reason == MeshApplyStaleInputReason::Ok &&
      !result.GpuExtractPending && !result.PendingSnapshot;
  const bool retain_apply_owner = defer_delivery &&
      (completed_physical_geometry || completed_flat_geometry) && !proven_no_draw;
  const bool new_cpu_drawable = std::any_of(
      result.batches.begin(), result.batches.end(), [](const auto &batch)
      { return !batch.vertices.empty() && !batch.indices.empty(); });
  const bool retain_enter_repair_owner =
      defer_delivery && EnterLitQuiesce && !new_cpu_drawable;
  if (result.ProvisionalLightPreview || result.IndependentPhysicalField)
  {
    for (GreedyMeshBatch &batch : result.batches)
    {
      for (GreedyMeshVertex &vertex : batch.vertices)
      {
        vertex.lightPreview = result.ProvisionalLightPreview ? 1.0f : 0.0f;
      }
    }
  }

  apply_profile.Enter(
      UMeshApplyProfileRecorder::Phase::CandidateClassification);
  const bool defer_until_lit = ShouldDeferBakedMeshUntilLit(result.coord);
  const bool retain_soft_defer_owner =
      defer_delivery && !new_cpu_drawable && !EnterLitQuiesce &&
      (defer_until_lit || SoftDeferHeld.count(result.coord) > 0);
  const bool retain_result_owner =
      retain_apply_owner || retain_enter_repair_owner || retain_soft_defer_owner;
  if (!retain_result_owner)
    ActiveMeshSourceRevision.erase(revisionIt);
  const auto release_apply_owner = [&]
  {
    if (!retain_result_owner)
      return;
    const auto owner = ActiveMeshSourceRevision.find(result.coord);
    if (owner != ActiveMeshSourceRevision.end() && owner->second == result.sourceRevision)
      ActiveMeshSourceRevision.erase(owner);
  };
  // Empty SoftDefer placeholders must not count as had_lit (keep dark forever).
  const bool had_mesh = HasDrawableGreedyMesh(result.coord);
  const bool had_lit_mesh = had_mesh && ChunkHasLitDrawableFace(result.coord);
  const bool had_live_lit_gpu = ChunkHasLiveGpuDraw(result.coord) &&
                                ChunkHasLitDrawableFace(result.coord);
  const bool physical_lighting =
      result.IndependentPhysicalField && current_physical_geometry &&
      result.RenderLight &&
      result.RenderLight->MatchesGeometry(result.GeometryInputs);
  const bool new_cpu_has_dark_face =
      !physical_lighting && BatchesHaveFullyDarkFace(result.batches);
  const bool new_cpu_has_lit_drawable_face =
      physical_lighting
          ? !result.batches.empty() || HasCrossInstances(result.crossCenters)
          : BatchesHaveLitDrawableFace(result.batches);
  const bool new_dark = new_cpu_has_dark_face && !new_cpu_has_lit_drawable_face;
  const int prior_lit_age_ms = GetPriorLitHoldAgeMs(result.coord);
  const UChunk *source_chunk = world.GetChunkManager().GetChunk(result.coord);
  const ChunkRenderDemandRecord *slice_demand =
      GetRenderDemandStore().Find(result.coord);
  const uint64_t current_incarnation = ChunkIncarnationAt(world, result.coord);
  const bool demand_identity_current =
      source_chunk && slice_demand &&
      slice_demand->world_epoch == CaptureStore.WorldEpoch() &&
      slice_demand->incarnation == current_incarnation;
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::CandidateValidation);
  if (!no_surface_checked && !new_cpu_drawable &&
      !HasCrossInstances(result.crossCenters) && result.sourceWorldEpoch != 0 &&
      result.sourceWorldEpoch == CaptureStore.WorldEpoch() &&
      GeometryMatchesSourceStamps(result.InputStampsValid ? &result.InputStamps
                                                          : nullptr,
                                  result.GeometryInputs))
    no_surface = UGreedyMesher::CaptureNoSurface(
        world, result.coord, registry,
        registry.GetDefinitionsCatalogSnapshot());
  const bool verified_no_surface =
      no_surface && no_surface->Matches(result.GeometryInputs);
  const bool current_computed_candidate =
      result.InputStampsValid && !refresh_after_accept_stale &&
      MeshCandidateMatchesSettledDemand(
          stale_reason == MeshApplyStaleInputReason::Ok,
          demand_identity_current,
          LightSettlementMatchesCurrentCalculation(
              slice_demand, source_chunk, CaptureStore.WorldEpoch(), world,
              registry.GetDefinitionsCatalogSnapshot()),
          result.sourceRevision, expected_revision,
          slice_demand ? slice_demand->desired_geom_rev : 0,
          result.IndependentPhysicalField && source_chunk
              ? source_chunk->GetLightFieldRevision()
              : result.InputStamps[0].light,
          source_chunk ? source_chunk->GetLightFieldRevision() : 0,
          slice_demand ? slice_demand->settled_light_rev : 0,
          slice_demand ? slice_demand->desired_light_rev : 0);
  const bool settled_current_dark_candidate =
      new_dark &&
      (!result.BoundaryOverlay.active ||
       result.BoundaryOverlay.missingNeighborFaces == 0) &&
      current_computed_candidate;
  // Flat has no Full field-settlement obligation. Its current geometry still
  // needs the exact current capture and revision; an existing demand must
  // match, while an absent one is bound by the normal publication below.
  const bool current_flat_geometry_candidate =
      world.GetLightingConfigurationIdentity() ==
          static_cast<uint64_t>(LightingMode::Flat) &&
      result.lightInputs == MeshLightInputs::Baked &&
      result.InputStampsValid && !refresh_after_accept_stale &&
      stale_reason == MeshApplyStaleInputReason::Ok &&
      (!slice_demand || demand_identity_current) &&
      result.sourceRevision != 0 && result.sourceRevision == expected_revision &&
      result.sourceRevision >= (slice_demand ? slice_demand->desired_geom_rev : 0);
  if (!had_mesh && !result.ProvisionalLightPreview &&
      !current_computed_candidate && !current_flat_geometry_candidate &&
      !verified_no_surface)
  {
    release_apply_owner();
    if (kChunkDemandShadow())
      GetRenderDemandStore().NoteInstallResult(
          result.coord, InstallResult::RejectedRetryable, 0, 0,
          DemandActiveAttemptId(GetRenderDemandStore(), result.coord));
    RequeueDirtyPriority(result.coord,
                         MeshRevisionBumpReason::PriorityWorldCoreRepair);
    note_terminal(JobTerminalReason::PublicationRejected);
    return;
  }
  if (ShouldRejectDarkMeshCommit(new_dark, defer_until_lit && had_mesh,
                                 had_lit_mesh, had_live_lit_gpu,
                                 prior_lit_age_ms) &&
      !settled_current_dark_candidate &&
      !current_flat_geometry_candidate &&
      !(result.ProvisionalLightPreview && !had_mesh))
  {
    release_apply_owner();
    // Keep prior lit mesh (or hole). MarkRelit owns requeue when
    // SoftDefer+had_mesh.
    if (ShouldRetainPriorLitOverUnlitCandidate(had_lit_mesh, had_live_lit_gpu,
                                               true, prior_lit_age_ms))
    {
      NotePriorLitHold(result.coord);
    }
    else
    {
      ClearPriorLitHoldAge(result.coord);
    }
    const bool remesh_after = RemeshAfterApply.erase(result.coord) > 0;
    if (ShouldMarkDirtyAfterDarkSoftDeferReject(remesh_after, had_mesh))
    {
      MarkDirtyPriority(result.coord);
    }
    note_terminal(JobTerminalReason::DarkMeshRejected);
    return;
  }

  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::CpuPublication);
  ClearPriorLitHoldAge(result.coord);
  auto mesh = GreedyCache.end();
  bool new_placeholder = false;
  try
  {
    const auto admitted = TryEmplaceGreedyChunk(result.coord);
    mesh = admitted.first;
    new_placeholder = admitted.second;
  }
  catch (const std::bad_alloc &)
  {
    if (!retain_result_owner)
      throw;
    *defer_delivery = true;
    return;
  }
  ChunkGreedyMesh &chunkMesh = mesh->second;
  // Era15 TD-ARCH-049 MeshResidency: publish CPU batches before FreeChunk so
  // HasDrawable never drops when GPU was the sole drawable source. Freeing
  // first left a one-frame sky hole (flicker / mesh_discarded_late thrash).
  // After CPU publish, FreeChunk is still required or MDI keeps drawing the
  // stale GPU SSBO while GpuResident is cleared (dark_face_stale spikes).
  const bool had_gpu_resident = chunkMesh.GpuResident && GpuPipeline;
  const bool had_gpu_drawable = had_gpu_resident && chunkMesh.GpuQuadCount > 0;
  size_t new_vertex_count = 0;
  for (const GreedyMeshBatch &b : result.batches)
    new_vertex_count += b.vertices.size();
  // Era20 I-M3: SoftDefer/empty CPU must not FreeChunk a live GPU drawable.
  // Intentional occluded empty (no SoftDefer) still FreeChunks → 0-quad ready.
  if (ShouldKeepPriorGpuOnEmptyCpuReplace(had_gpu_drawable, new_cpu_drawable) &&
      (defer_until_lit || SoftDeferHeld.count(result.coord) > 0))
  {
    if (EnterLitQuiesce && !defer_until_lit)
    {
      if (ShouldAvoidEmptyPublishOverPriorLit(had_live_lit_gpu, had_lit_mesh,
                                              had_gpu_resident,
                                              GetPriorLitHoldAgeMs(result.coord)))
      {
        NoteSoftDeferEmptyPublishAvoided(result.coord);
        ++MeshReplaceHoleAvoided;
        NotePriorLitHold(result.coord);
        release_apply_owner();
        note_terminal(JobTerminalReason::SoftDeferPriorGpuRetained);
        return;
      }
      SoftDeferHeld.erase(result.coord);
      // fall through — publish intentional empty after SoftDefer lift
    }
    else
    {
      ++MeshReplaceHoleAvoided;
      release_apply_owner();
      MarkDirtyPriority(result.coord);
      note_terminal(JobTerminalReason::SoftDeferPriorGpuRetained);
      return;
    }
  }
  // Era24 I-E1 / Era32 I-L3: SoftDefer empty — never erase live GPU resident.
  // Keep prior slot + ticket; Absent+erase only when !GpuResident.
  if ((defer_until_lit || SoftDeferHeld.count(result.coord) > 0) &&
      !new_cpu_drawable)
  {
    // P17 KEEP: EnterLitQuiesce + SoftDefer lifted → publish intentional empty
    // (HasMeshSatisfyingColumnReady). SoftDefer still ON → one Dirty
    // (SRBR-P0.2).
    if (EnterLitQuiesce && !defer_until_lit)
    {
      if (ShouldAvoidEmptyPublishOverPriorLit(had_live_lit_gpu, had_lit_mesh,
                                              had_gpu_resident,
                                              GetPriorLitHoldAgeMs(result.coord)))
      {
        NoteSoftDeferEmptyPublishAvoided(result.coord);
        ++MeshReplaceHoleAvoided;
        NotePriorLitHold(result.coord);
        release_apply_owner();
        note_terminal(JobTerminalReason::SoftDeferPriorGpuRetained);
        return;
      }
      SoftDeferHeld.erase(result.coord);
      RemeshAfterApply.erase(result.coord);
      // fall through to publish / intentional empty
    }
    else if (EnterLitQuiesce)
    {
      if (retain_enter_repair_owner && had_mesh)
      {
        // The prior draw remains valid to present while this slice waits for
        // lighting. A parked repair avoids rebuilding the same empty result.
        try
        {
          RequestRemeshAfterApply(result.coord);
        }
        catch (const std::bad_alloc &)
        {
          *defer_delivery = true;
          return;
        }
        SoftDeferHeld.erase(result.coord);
        release_apply_owner();
        LastApplyWasRetainedPrior_ = true;
        note_terminal(JobTerminalReason::SoftDeferRetryRequired);
        return;
      }
      if (retain_enter_repair_owner && !TryTransferMeshRetryToDirty(world, result.coord, true))
      {
        if (Dirty.Contains(result.coord))
          CaptureStore.Invalidate(result.coord);
        *defer_delivery = true;
        return;
      }
      SoftDeferHeld.erase(result.coord);
      RemeshAfterApply.erase(result.coord);
      release_apply_owner();
      if (!retain_enter_repair_owner)
        MarkDirtyPriority(result.coord);
      note_terminal(JobTerminalReason::SoftDeferRetryRequired);
      return;
    }
    else
    {
      if (!TryHoldSoftDeferEmptyResult(result.coord))
      {
        if (new_placeholder)
          EraseGreedyChunk(result.coord);
        if (defer_delivery)
        {
          // A full hold set must not block unrelated returned mesh results.
          // Keep its retry through Dirty until a hold slot becomes available.
          const bool hold_unavailable = !OnSoftDeferHeld ||
              (SoftDeferHeld.size() >= kSoftDeferHeldCapacity &&
               SoftDeferHeld.count(result.coord) == 0);
          if (!hold_unavailable || !TryTransferMeshRetryToDirty(world, result.coord))
          {
            *defer_delivery = true;
            return;
          }
          LastApplyWasRetainedPrior_ = true;
          note_terminal(JobTerminalReason::SoftDeferRetryRequired);
          return;
        }
        MarkDirtyPriority(result.coord);
        return;
      }
      release_apply_owner();
      if (IsPendingGpuApply(result.coord))
      {
        PreferKickPendingGpuQueued(result.coord);
      }
      if (had_gpu_resident)
      {
        ++MeshReplaceHoleAvoided;
        MaybeMarkDirtyAfterSoftDeferEmptyAvoid(result.coord);
        note_terminal(JobTerminalReason::SoftDeferPriorGpuRetained);
        return;
      }
      // Era39: keep HasGreedy sticky — do not erase GreedyCache (flash).
      MaybeMarkDirtyAfterSoftDeferEmptyAvoid(result.coord);
      note_terminal(JobTerminalReason::SoftDeferFirstMeshHeld);
      return;
    }
  }
  std::shared_ptr<SectionRenderLightBinding> prepared_light;
  bool light_prepared = false;
  try
  {
    light_prepared = TryPrepareRenderLight(
        result.sourceWorldEpoch,
        result.InputStampsValid ? &result.InputStamps : nullptr,
        result.GeometryInputs, result.RenderLight, result.ProvisionalLightPreview,
        prepared_light, no_surface ? &*no_surface : nullptr);
  }
  catch (const std::bad_alloc &)
  {
    if (!retain_apply_owner)
      throw;
    *defer_delivery = true;
    return;
  }
  if (retain_apply_owner && !(awaiting_light && ApplyingAwaitingLight_->cancelled) &&
      !SynchronousMeshDeliveryCancelled_ && MeshPublicationHasPendingRetirement(result.coord))
  {
    *defer_delivery = true;
    return;
  }
  if ((awaiting_light && ApplyingAwaitingLight_->cancelled) ||
      !MeshCaptureOwnerStillCurrent(world, result.sourceWorldEpoch,
                                    result.sourceCaptureGeneration,
                                    result.lightInputs))
  {
    release_apply_owner();
    note_terminal(JobTerminalReason::SubmissionEpochChanged);
    return;
  }
  if (retain_apply_owner)
  {
    const auto active = ActiveMeshSourceRevision.find(result.coord);
    if (active == ActiveMeshSourceRevision.end() ||
        active->second != result.sourceRevision)
    {
      note_terminal(JobTerminalReason::JobIdentityReplaced);
      return;
    }
    if (MeshRevisions.Current(result.coord) != result.sourceRevision ||
        (completed_flat_geometry ? !current_flat_geometry_candidate :
         !IsCurrentPhysicalGeometry(world, registry, result)))
    {
      *defer_delivery = !TryTransferMeshRetryToDirty(world, result.coord);
      if (!*defer_delivery)
        note_terminal(JobTerminalReason::StaleGeometryInput);
      return;
    }
  }
  if (!light_prepared)
  {
    bool allocation_refused = false;
    if (RetainGeometryAwaitingLight(world, registry, std::move(result),
                                    nullptr, &allocation_refused))
      return;
    if (retain_apply_owner)
    {
      defer_or_requeue_awaiting(allocation_refused);
      return;
    }
    release_apply_owner();
    MarkDirtyPriority(result.coord);
    note_terminal(JobTerminalReason::PublicationRejected);
    return;
  }
  // A31-06: validate BEFORE assigning batches; reject keeps prior resident
  // mesh. A34: observational dark ≠ LightInvalid (MeshLitGate / SoftDefer own
  // lit→dark). A35: do NOT compare sourceRevision vs InputStamps.content — that
  // SourceMismatch storm MarkDirty forever (manual
  // pub_reject_source_mismatch×10k).
  {
    ArtifactManifest got{};
    ArtifactManifest expected{};
    if (result.InputStampsValid)
    {
      got.source_geom_rev = result.InputStamps[0].content;
      got.source_light_rev = result.InputStamps[0].light;
    }
    else
    {
      got.source_geom_rev = result.sourceRevision;
      got.source_light_rev = chunkMesh.MeshedLightRevision;
    }
    expected = got;
    ClearObservationalDarkFromLightValid(got, expected);
    PublicationEpochs draw{};
    draw.artifact_generation = result.sourceRevision;
    PublicationEpochs live{};
    live.artifact_generation = chunkMesh.PublishRevs.geom_rev;
    const PublicationValidation pub_v =
        ValidatePublicationCandidate(got, expected, draw, live);
    if (!PublicationCandidateAccepted(pub_v))
    {
      NotePublicationRejectClass(pub_v, PubRejectLightInvalidN,
                                 PubRejectSourceMismatchN, PubRejectOtherN);
      // Rejected candidates keep their existing retry path; only a metadata
      // admission refusal retains this delivery's active identity.
      release_apply_owner();
      if (kChunkDemandShadow())
      {
        UChunkRenderDemandStore &demand = GetRenderDemandStore();
        demand.BindIdentity(result.coord, CaptureStore.WorldEpoch(),
                            ChunkIncarnationAt(world, result.coord));
        const uint64_t attempt_id = DemandActiveAttemptId(demand, result.coord);
        demand.NoteInstallResult(result.coord, InstallResult::RejectedRetryable,
                                 chunkMesh.PublishRevs.geom_rev,
                                 chunkMesh.PublishRevs.light_rev, attempt_id);
        JobStageSpan span{};
        span.cx = result.coord.x;
        span.cy = result.coord.y;
        span.cz = result.coord.z;
        span.stage = JobStage::Published;
        span.outcome = static_cast<uint8_t>(InstallResult::RejectedRetryable);
        span.terminal_reason = JobTerminalReason::PublicationRejected;
        span.job_id = result.jobId;
        span.created_ms = result.stageTrace.created_ms;
        span.attempt_id =
            result.jobId != 0 ? result.stageTrace.attempt_id : attempt_id;
        span.source_geom_rev = result.sourceRevision;
        span.source_light_rev = chunkMesh.MeshedLightRevision;
        (void)StampChunkRenderDemandTrace(span, demand, result.coord);
        if (result.jobId != 0)
        {
          UJobStageTrace::NoteTerminal(span, JobStage::Retired,
                                       JobTerminalReason::PublicationRejected);
        }
        else
        {
          UJobStageTrace::NoteTerminal(span, JobStage::Retired,
                                       JobTerminalReason::PublicationRejected);
        }
      }
      // Keep prior batches; ask for remesh/retry without publishing candidate.
      MarkDirtyPriority(result.coord);
      return;
    }
  }
  // Keep the delivery's identity and payload until publication metadata is
  // admitted. In particular, a material-ID allocation must not fail after
  // batches have moved into a drawable but uncertified cache entry.
  decltype(GreedyVertexCountByChunk)::iterator vertex_count;
  std::vector<uint16_t> ids;
  try
  {
    vertex_count = GreedyVertexCountByChunk.try_emplace(result.coord, 0).first;
    ids.reserve(result.batches.size());
    for (const auto &batch : result.batches)
      ids.push_back(static_cast<uint16_t>(batch.blockId));
  }
  catch (const std::bad_alloc &)
  {
    if (!retain_apply_owner)
      throw;
    *defer_delivery = true;
    return;
  }
  release_apply_owner();
  if (chunkMesh.PublishRevs.geom_rev == 0)
    ++PubAcceptFirstPublishN;
  GreedyVertexCountTotal -= vertex_count->second;
  vertex_count->second = new_vertex_count;
  GreedyVertexCountTotal += new_vertex_count;
  // Write-first: CPU drawable before FreeChunk
  // (ShouldPublishCpuBatchesBeforeFreeGpu).
  for (auto &batch : result.batches)
    batch.renderLightBinding = prepared_light;
  chunkMesh.RenderLightBinding = std::move(prepared_light);
  chunkMesh.batches = std::move(result.batches);
  ++GreedyCacheContentEpoch_;
  chunkMesh.CpuHasDarkFace = new_cpu_has_dark_face;
  chunkMesh.CpuHasLitDrawableFace = new_cpu_has_lit_drawable_face;
  chunkMesh.crossCenters = std::move(result.crossCenters);
  chunkMesh.ProvisionalLightPreview = result.ProvisionalLightPreview;
  // W1 SoT 185830: sync BoundaryOverlay on CPU Apply (heal gates were blind).
  chunkMesh.BoundaryOverlay = result.BoundaryOverlay;
  if (result.BoundaryOverlay.active &&
      result.BoundaryOverlay.missingNeighborFaces != 0)
  {
    NoteFaceDebtOverlayMask(result.coord,
                            result.BoundaryOverlay.missingNeighborFaces);
  }
  // Legacy paths retain the bake stamp. A late-paired physical publication
  // instead records the certified resource that actually lights these draws;
  // the original worker input stamps remain immutable for provenance.
  if (result.InputStampsValid)
  {
    chunkMesh.MeshedLightRevision =
        result.IndependentPhysicalField && source_chunk
            ? source_chunk->GetLightFieldRevision()
            : result.InputStamps[0].light;
    chunkMesh.MeshedLightHaloSignatures = result.InputLightHaloSignatures;
  }
  chunkMesh.MeshedLightHaloSignaturesValid = result.InputStampsValid;
  if (!result.InputStampsValid)
  {
    chunkMesh.MeshedLightHaloSignatures = {};
  }
  {
    chunkMesh.PublishRevs.geom_rev = result.sourceRevision;
    chunkMesh.PublishRevs.light_rev = chunkMesh.MeshedLightRevision;
    if (const char *trace_env = []() -> const char *
        {
          static const char *const v = std::getenv("CUBA_TRACE_CHUNK");
          return v;
        }())
    {
      int tx = 0, ty = 0, tz = 0;
      if (std::sscanf(trace_env, "%d,%d,%d", &tx, &ty, &tz) == 3 &&
          result.coord == glm::ivec3(tx, ty, tz))
      {
        const UChunk *tc = world.GetChunkManager().GetChunk(result.coord);
        std::ostringstream message;
        message << "cpu_commit coord=(" << tx << "," << ty << "," << tz
                << ") sourceRev=" << result.sourceRevision
                << " stampsValid=" << result.InputStampsValid
                << " stampContent=" << result.InputStamps[0].content
                << " stampLight=" << result.InputStamps[0].light
                << " nowLight=" << (tc ? tc->GetLightFieldRevision() : 0)
                << " stampIncarnation=" << result.InputStamps[0].incarnation
                << " nowContent=" << (tc ? tc->GetContentRevision() : 0)
                << " nowIncarnation=" << (tc ? tc->GetIncarnation() : 0)
                << " batches=" << chunkMesh.batches.size();
        CubatariumLogInfo("ChunkTrace", message.str());
      }
    }
    RecordPublishedGeomStamps(
        chunkMesh, result.InputStampsValid ? &result.InputStamps : nullptr,
        std::move(result.GeometryInputs), std::move(result.RenderLight),
        no_surface ? &*no_surface : nullptr, result.sourceWorldEpoch);
    chunkMesh.PublishRevs.material_stamp =
        MeshPublishMaterialStamp(ids.data(), ids.size());
    if (result.SynchronousStorageSample)
      NoteSynchronousGreedyPublication(result.SynchronousStorageSample, result.coord,
                                      result.sourceWorldEpoch, result.sourceCaptureGeneration,
                                      result.sourceRevision, true);
  }
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::DemandPublication);
  // A26 N1 / A31: sole Published lifecycle after validation commit.
  if (kChunkDemandShadow())
  {
    UChunkRenderDemandStore &demand = GetRenderDemandStore();
    demand.BindIdentity(result.coord, CaptureStore.WorldEpoch(),
                        ChunkIncarnationAt(world, result.coord));
    const uint64_t attempt_id = DemandActiveAttemptId(demand, result.coord);
    const uint64_t cov_pub = DemandCoverageGenToPublish(demand, result.coord);
    demand.NoteInstallResult(
        result.coord, InstallResult::Published, chunkMesh.PublishRevs.geom_rev,
        chunkMesh.PublishRevs.light_rev, attempt_id, cov_pub);
    JobStageSpan span{};
    span.cx = result.coord.x;
    span.cy = result.coord.y;
    span.cz = result.coord.z;
    span.stage = JobStage::Published;
    span.outcome = static_cast<uint8_t>(InstallResult::Published);
    span.job_id = result.jobId;
    span.created_ms = result.stageTrace.created_ms;
    span.attempt_id =
        result.jobId != 0 ? result.stageTrace.attempt_id : attempt_id;
    span.published_rev = chunkMesh.PublishRevs.geom_rev;
    span.published_light_rev = chunkMesh.PublishRevs.light_rev;
    span.source_rev = result.sourceRevision;
    span.source_geom_rev = result.sourceRevision;
    span.source_light_rev = chunkMesh.MeshedLightRevision;
    (void)StampChunkRenderDemandTrace(span, demand, result.coord);
    if (result.jobId != 0)
    {
      NoteMeshJobStage(span, JobStage::Published,
                       static_cast<uint8_t>(InstallResult::Published));
    }
    else
    {
      UJobStageTrace::Note(span);
    }
  }
  const uint8_t missing_faces = result.BoundaryOverlay.active
                                   ? result.BoundaryOverlay.missingNeighborFaces
                                   : 0;
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::GpuResidencyPolicy);
  // S4 fail-closed: hold prior MeshedLightRevision without source stamps.
  const bool intentional_empty = new_vertex_count == 0 && !defer_until_lit &&
                                 SoftDeferHeld.count(result.coord) == 0;
  const bool underfeet_lease =
      MeshFocusValid &&
      std::max(std::abs(result.coord.x - MeshFocusGroundChunk.x),
               std::abs(result.coord.z - MeshFocusGroundChunk.z)) <= 1;
  const int gpu_keep_horiz =
      MeshFocusValid
          ? std::max(std::abs(result.coord.x - MeshFocusGroundChunk.x),
                     std::abs(result.coord.z - MeshFocusGroundChunk.z))
          : 999;
  const int gpu_keep_ring =
      std::max({MeshFocusRadiusChunks, kVisualStageLitDrawableHoriz,
                RelightFifoTrimProtectHoriz()});
  // Era21 I-R1: keep live GPU SSBO until BindCommitted (PendingReplace).
  // Underfeet: also retain on intentional empty (no PreferKick storm).
  // P4: vis/keep ring also keeps until Bind (cruise pool 13.8→2 MB).
  // LitRing: lit GpuPacked keep-until-replace (never free into dark plug).
  // A certified lit CPU successor is already a drawable replacement. Waiting
  // for a packed successor that was never queued would hide completed edits.
  const bool show_new_cpu_now =
      current_computed_candidate && chunkMesh.RenderLightBinding &&
      had_gpu_drawable && new_cpu_drawable &&
      (physical_lighting || (!new_dark && !defer_until_lit));
  if (!show_new_cpu_now &&
      ShouldDeferFreeChunkUntilPackedReplace(had_gpu_drawable,
                                             new_cpu_drawable) &&
      (!intentional_empty ||
       ShouldRetainUnderfeetGpuOnEmptyReplace(underfeet_lease, had_gpu_drawable,
                                              intentional_empty) ||
       ShouldKeepPackedDrawUntilBind(had_gpu_drawable, gpu_keep_horiz,
                                     gpu_keep_ring, false) ||
       ShouldKeepLitPackedUntilBind(had_lit_mesh && had_gpu_drawable,
                                    gpu_keep_horiz, gpu_keep_ring, false)))
  {
    ++MeshReplaceHoleAvoided;
    // Keep same live SSBO — do not mark GreedyBatchesDirty/ForceFlat (refs OK).
    // CPU batches still update for Satisfying / seam queries.
    PendingMeshRevisionBump = true;
    CrossBatchesDirty = true;
    // PreferKick only for lit (or non-dark) pending replacement — not
    // dark-over-lit.
    if (IsPendingGpuApply(result.coord) &&
        ShouldPreferKickPendingGpuAfterLitKeep(had_lit_mesh && had_gpu_drawable,
                                               new_dark))
    {
      PreferKickPendingGpuQueued(result.coord);
    }
    // I-R1 keep-until-bind: intentional empty CPU still satisfies column
    // (spawn ring) — publish 0-quad residency without FreeChunk.
    // SoT 100303: I3t hold requires HasDrawableGreedy — empty spoof alone
    // must not block first-fill publish.
    if (intentional_empty)
    {
      chunkMesh.GpuResident = true;
      chunkMesh.GpuSlotIndex = -1;
      chunkMesh.GpuQuadCount = 0;
      chunkMesh.GpuRenderLightBinding.reset();
    }
    const auto notice = QueueMeshPublicationNotice(
        world, result.coord, true, HasDrawableGreedyMesh(result.coord), false,
        !had_mesh && (defer_until_lit || new_dark),
        {MeshPublicationPath::KeepPacked, missing_faces, false,
         ShouldPreferKickPendingGpuAfterLitKeep(had_lit_mesh && had_gpu_drawable, new_dark)});
    DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::Boundary);
    DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::Coverage);
    DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::LitPending);
    DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::Repair);
    ClearSatisfiedScreenRayRepairPin(result.coord);
    return;
  }
  if (had_gpu_resident)
  {
    const bool grace_hold =
        (kI18WitnessComfortEnabled ||
         (kI18UnderfeetGraceEnabled && gpu_keep_horiz <= 1)) &&
        HasWitnessSwapGraceAt(glm::ivec2(result.coord.x, result.coord.z));
    if (!grace_hold)
    {
      // Regress counter: free-first would have holed GPU-only drawable columns.
      if (CpuReplaceFreeFirstWouldHole(had_gpu_drawable, new_cpu_drawable))
      {
        ++MeshReplaceHoleAvoided;
      }
      if (had_gpu_drawable)
      {
        ++FreeChunkLiveN;
      }
      GpuPipeline->FreeChunk(result.coord);
      chunkMesh.GpuResident = false;
      chunkMesh.GpuSlotIndex = -1;
      chunkMesh.GpuQuadCount = 0;
      chunkMesh.GpuRenderLightBinding.reset();
      chunkMesh.GpuHasDarkFace = false;
      chunkMesh.GpuHasLitDrawableFace = false;
      chunkMesh.GpuBlockRanges.clear();
      chunkMesh.GpuTransparent = false;
    }
    else
    {
      ++MeshReplaceHoleAvoided;
    }
  }
  else
  {
    chunkMesh.GpuResident = false;
    chunkMesh.GpuSlotIndex = -1;
    chunkMesh.GpuQuadCount = 0;
    chunkMesh.GpuRenderLightBinding.reset();
    chunkMesh.GpuHasDarkFace = false;
    chunkMesh.GpuHasLitDrawableFace = false;
    chunkMesh.GpuBlockRanges.clear();
    chunkMesh.GpuTransparent = false;
  }
  // Intentional empty: match Immediate / GPU 0-quad ready (HasMeshSatisfying).
  // SoftDefer empty placeholders must stay !ready (I-M3) — do not fake
  // GpuResident 0-quad or miss/holes latch on undrawn SoftDefer.
  if (intentional_empty)
  {
    chunkMesh.GpuResident = true;
    chunkMesh.GpuSlotIndex = -1;
    chunkMesh.GpuQuadCount = 0;
    chunkMesh.GpuRenderLightBinding.reset();
  }
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::PublicationBookkeeping);
  PendingMeshRevisionBump = true;
  InstancesDirty = true;
  CrossBatchesDirty = true;
  GreedyBatchesDirty = true;
  const bool is_drawable = HasDrawableGreedyMesh(result.coord);
  const auto notice = QueueMeshPublicationNotice(
      world, result.coord, had_mesh, is_drawable, !new_dark,
      !had_mesh && (defer_until_lit || new_dark),
      {MeshPublicationPath::Cpu, missing_faces, refresh_after_accept_stale});
  DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::GeometryDirty);
  DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::Boundary);
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::FirstCoverageCallback);
  if (!had_mesh && is_drawable)
  {
    NoteFirstMeshCompletionTrace(result.coord, result.jobId,
                                 result.stageTrace.created_ms);
  }
  DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::Coverage);
  // Era49: lit CPU mesh outcome clears StickyRemesh work-set.
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::LitDrawableCallback);
  DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::LitDrawable);
  // Era15 TD-050: Unlit FirstMesh CPU publish → LitPending.
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::LitPendingCallback);
  DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::LitPending);
  apply_profile.Enter(UMeshApplyProfileRecorder::Phase::PostPublication);
  // Light/content changed while this build was Active — remesh once with a
  // fresh Capture (avoids MarkDirty mid-flight Dirty plateau).
  DispatchMeshPublicationNotice(world, result.coord, notice, MeshNoticeStage::Repair);
  TryConsumeFmDirtyGpuWatch(result.coord);
  ClearSatisfiedScreenRayRepairPin(result.coord);
}

void UChunkMeshCache::RebuildDirtyChunks(UBlockWorld &world,
                                         UBlockRegistry &registry,
                                         int max_drain_per_frame,
                                         int max_schedule_per_frame)
{
  (void)RebuildDirtyChunksWithStats(world, registry, max_drain_per_frame,
                                    max_schedule_per_frame);
}

void UChunkMeshCache::ReconcileMeshReservations(UBlockWorld &world)
{
  // A source-revision reservation is metadata, not an executable owner. Do
  // this before draining completed CPU results: the builder still owns those
  // results until DrainCompleted. A refused delivery can then remain in the
  // bounded returned batch, where the next ordinary tick retries it.
  for (auto it = ActiveMeshSourceRevision.begin();
       it != ActiveMeshSourceRevision.end();)
  {
    const glm::ivec3 coord = it->first;
    if ((AsyncBuilder && AsyncBuilder->OwnsJobOrRetry(coord)) ||
        std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
                    [&](const auto &result)
                    { return result.coord == coord && result.sourceRevision == it->second; }) ||
        (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord) ||
        IsPendingGpuApply(coord) || GpuExtractInFlight.count(coord) != 0 ||
        HasPendingCaptureWork(coord) || GeometryAwaitingLight_.count(coord))
    {
      ++it;
      continue;
    }
    const uint64_t retired_source = it->second;
    if (!world.GetChunkManager().HasChunk(coord))
    {
      it = ActiveMeshSourceRevision.erase(it);
      continue;
    }
    // A failed admission must leave both the revision and the matching
    // demand attempt available to the next reconciliation pass.
    try
    {
      if (HasDrawableGreedyMesh(coord))
        Dirty.MarkDirty(coord);
      else
        Dirty.MarkDirtyPriority(coord);
    }
    catch (const std::bad_alloc &)
    {
      ++it;
      continue;
    }
    it = ActiveMeshSourceRevision.erase(it);
    auto &demand = GetRenderDemandStore();
    const auto *record = demand.Find(coord);
    if (record && record->world_epoch == CaptureStore.WorldEpoch() &&
        record->incarnation == ChunkIncarnationAt(world, coord))
      demand.NoteInstallResult(coord, InstallResult::RejectedRetryable, 0, 0,
                               DemandActiveAttemptId(demand, coord));
    if (std::getenv("CUBATARIUM_RELIGHT_AUDIT"))
      CubatariumLogInfo(
          "MeshOwnerAudit",
          "orphan source retired coord=(" + std::to_string(coord.x) + "," +
              std::to_string(coord.y) + "," + std::to_string(coord.z) +
              ") source=" + std::to_string(retired_source));
  }
}

void UChunkMeshCache::ReconcileRemeshAfterApply(UBlockWorld &world)
{
  // Sky-only / enter: orphan RemeshAfterApply with no Dirty/Active/GPU owner
  // must become Dirty. FullyDark drawable is NOT "owned" — enter
  // PreferKick-only left remesh_after_apply=32 with raa_commit=0 (manual
  // 123647).
  {
    constexpr int kOrphanRaaReconcile = 12;
    int attempted = 0;
    int promoted = 0;
    for (auto it = RemeshAfterApply.begin();
         it != RemeshAfterApply.end() && attempted < kOrphanRaaReconcile;)
    {
      const glm::ivec3 c = it->first;
      const auto published = GreedyCache.find(c);
      const bool publication_owns_repair = published != GreedyCache.end() &&
          (published->second.PendingNotice.stages &
           static_cast<uint8_t>(MeshNoticeStage::Repair)) != 0;
      const bool owned = IsPendingGpuApply(c) ||
                         (AsyncBuilder && AsyncBuilder->OwnsJobOrRetry(c)) ||
                         ActiveMeshSourceRevision.count(c) > 0 ||
                         publication_owns_repair;
      if (owned)
      {
        ++it;
        continue;
      }
      // ColPipe P2: !Drawable → FirstMeshQ; FullyDark only if stale field;
      // lit remesh → RemeshQ. True-dark FullyDark drops RAA without Dirty.
      try
      {
        const bool needs_first_mesh = !HasDrawableGreedyMesh(c);
        const bool enter_drawable = !needs_first_mesh && EnterLitQuiesce &&
            CaptureStore.LightInputsPolicy() == MeshLightInputs::Baked;
        if (enter_drawable && ShouldDeferBakedMeshUntilLit(c))
        {
          ++it;
          continue;
        }
        // A rejected attempt may already have transferred the follow-up to
        // Dirty. Settle that one owner before its next publication.
        if (Dirty.Contains(c))
        {
          if (enter_drawable)
            (void)Dirty.PrioritizeRemesh(c);
          it = RemeshAfterApply.erase(it);
          continue;
        }
        if (!needs_first_mesh && ChunkHasFullyDarkFace(c) &&
            (!ChunkHasStaleDarkFaces(c, world) || ShouldSkipSecondaryFullyDarkDirty(true)))
        {
          it = RemeshAfterApply.erase(it);
          continue;
        }
        if (needs_first_mesh)
          Dirty.MarkDirtyPriority(c);
        else
        {
          if (enter_drawable)
            (void)Dirty.PrioritizeRemesh(c);
          Dirty.MarkDirty(c);
        }
      }
      catch (const std::bad_alloc &)
      {
        // Dark-face classification and queue admission can allocate. Preserve
        // the request until classification settles it or the queue owns it.
        ++attempted;
        ++it;
        continue;
      }
      ++attempted;
      it = RemeshAfterApply.erase(it);
      ++RaaCommitMarkDirtyN;
      ++promoted;
    }
    if (promoted > 0)
    {
      InstancesDirty = true;
      GreedyBatchesDirty = true;
      CrossBatchesDirty = true;
    }
  }
}

MeshRebuildTickStats UChunkMeshCache::RebuildDirtyChunksWithStats(
    UBlockWorld &world, UBlockRegistry &registry, int max_drain_per_frame,
    int max_schedule_per_frame, bool force_sync, int max_sync_rebuild,
    double max_sync_ms, bool skip_gpu_consume)
{
  if (!ConfigureCapturePolicy(world))
    return {};
  using Pass = MeshScheduleBudget::Pass;
  AdmitDeferredSynchronousMeshes(world, std::max(max_drain_per_frame, max_schedule_per_frame));
  DrainMeshPublicationNotices(world, max_drain_per_frame);
  const auto delivery = MeshDeliveryBudget::Rebuild(max_drain_per_frame, max_schedule_per_frame,
                                                    WorkAdmission, skip_gpu_consume, force_sync);
  if (delivery.baked)
    DrainBakedMeshFollowUp(world);
  const int synchronous_delivery_count = delivery.sync
      ? DrainSynchronousMeshDelivery(world, registry) : 0;
  Dirty.AdvanceScheduleFrame();
  const auto has_baked_geometry_debt = [&](glm::ivec3 coord) {
    const auto published = GreedyCache.find(coord);
    return CaptureStore.LightInputsPolicy() == MeshLightInputs::Baked &&
        published != GreedyCache.end() &&
        (!published->second.RenderGeometryInputs.valid ||
         !published->second.RenderGeometryInputs.Matches(
             world.CaptureCurrentGeometryRenderInputs(coord)));
  };
  if (const auto &target = PublicationTraceChunk();
      target && (Dirty.Contains(*target) || HasInflightMeshBuild(*target)))
  {
    // Extra proof queries may warm lazy storage/validation caches. Keep them
    // opt-in so the ordinary target trace only observes scheduling metadata.
    static const bool query_proofs =
        IsEnvironmentFlagEnabled("CUBA_TRACE_CHUNK_LIGHT_PROOF");
    uint32_t unknown_mask = 255; // Not measured, distinct from seven unknowns.
    int sampling_current = -1, render_light = -1, catalog_match = -1;
    if (query_proofs)
    {
      static constexpr glm::ivec3 offsets[] = {
          {0, 0, 0}, {-1, 0, 0}, {1, 0, 0}, {0, -1, 0},
          {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
      std::array<ChunkInputStamp, 7> inputs;
      for (size_t n = 0; n < inputs.size(); ++n)
        inputs[n] = world.CaptureInputStamp(*target + offsets[n], false, true);
      unknown_mask = UnknownGeometryInputMask(inputs.data());
      const auto light = world.CaptureRenderLightSnapshot(*target);
      sampling_current = bool(world.GetCurrentLightSamplingVolume(*target));
      render_light = bool(light);
      catalog_match = light && light->GeometryInputs().catalog ==
                                   registry.GetDefinitionsCatalogSnapshot();
    }
    int32_t index = -1, size = 0;
    const auto queue = GetDirtyQueueTrace(*target, index, size);
    const auto awaiting = GeometryAwaitingLight_.find(*target);
    std::ostringstream message;
    message << "watch coord=(" << target->x << "," << target->y << ","
            << target->z << ") frame_epoch=" << MeshFocusFrameEpoch
            << " revision=" << MeshRevisions.Current(*target)
            << " queue_kind=" << unsigned(queue) << " queue_index=" << index
            << " queue_size=" << size
            << " queue_age=" << GetDirtyQueueAgeFrames(*target)
            << " unknown_mask=" << unknown_mask
            << " sampling_current=" << sampling_current
            << " render_light=" << render_light
            << " render_catalog_match=" << catalog_match
            << " inflight=" << HasInflightMeshBuild(*target)
            << " capture_pending=" << PendingCaptureSet_.count(*target)
            << " awaiting_light=" << GeometryAwaitingLight_.count(*target)
            << " light_refresh=" << PublishedLightRefreshPending_.count(*target)
            << " awaiting_light_gpu="
            << (awaiting != GeometryAwaitingLight_.end() &&
                awaiting->second.gpu.has_value())
            << " async_completed=" << GetMeshCompletedSize();
    CubatariumLogInfo("ChunkPublication", message.str());
  }
  {
    static const bool reconcile_off =
        std::getenv("CUBA_NO_RECONCILE") != nullptr;
    if (!reconcile_off)
    {
      ReconcilePublishedMeshInputs(world, 16);
    }
  }
  const auto dirty_tick_t0 = std::chrono::high_resolution_clock::now();
  auto seg_t0 = dirty_tick_t0;
  auto take_seg_ms = [&seg_t0]() -> double
  {
    const auto now = std::chrono::high_resolution_clock::now();
    const double ms =
        std::chrono::duration<double, std::milli>(now - seg_t0).count();
    seg_t0 = now;
    return ms;
  };
  MeshRebuildTickStats stats;
  stats.Completed = synchronous_delivery_count;
  LastMeshSnapshotDeferStats = {};
  FirstMeshCaptureReserveLeft = 0;
  LastMeshSnapshotFirstMeshRefreshDefersN_ = 0;
  LastMeshSnapshotRemeshRefreshDefersN_ = 0;
  const auto note_snapshot_defer = [this](SnapshotAcquireDeferReason reason)
  {
    switch (reason)
    {
    case SnapshotAcquireDeferReason::RefreshCountBudget:
      ++LastMeshSnapshotDeferStats.RefreshCountBudget;
      break;
    case SnapshotAcquireDeferReason::PipelineBytes:
      ++LastMeshSnapshotDeferStats.PipelineBytes;
      break;
    case SnapshotAcquireDeferReason::MissingCaptureBand:
      ++LastMeshSnapshotDeferStats.MissingCaptureBand;
      break;
    case SnapshotAcquireDeferReason::DependencyChanged:
      ++LastMeshSnapshotDeferStats.DependencyChanged;
      break;
    case SnapshotAcquireDeferReason::PublicationRejected:
      ++LastMeshSnapshotDeferStats.PublicationRejected;
      break;
    case SnapshotAcquireDeferReason::StoreCommitRejected:
      ++LastMeshSnapshotDeferStats.StoreCommitRejected;
      break;
    case SnapshotAcquireDeferReason::MissingNeighborFaces:
      ++LastMeshSnapshotDeferStats.MissingNeighborFaces;
      break;
    case SnapshotAcquireDeferReason::AllocationRefused:
      ++LastMeshSnapshotDeferStats.AllocationRefused;
      break;
    case SnapshotAcquireDeferReason::None:
      break;
    }
  };
  CaptureRefreshBudgetLeft =
      // Refreshes are count-bounded using the measured cost estimate, while the
      // accumulated LastMeshSnapshotMs check below enforces the real time
      // budget. The old 0.35 * ms heuristic allowed only 2–4 new captures even
      // when snapshot time was far below budget, starving missing focus meshes.
      std::clamp(static_cast<int>(std::floor(
                     MeshSnapshotBudgetMs /
                     std::clamp(CaptureSnapshotCostEmaMs_, 0.10, 8.0))),
                 1, 32);
  LastMeshSnapshotRefreshCreditsInitialN_ = CaptureRefreshBudgetLeft;
  // A42b/d: reserve Capture slots for LightRepair remesh (Published owner).
  // Under VB/StaleVL debt allow up to 4 so miss-floor remesh can drain.
  {
    const int lr_cap = (VisibleBlackFocusPressure_ >= 12 ||
                        VisibleBlackNoTicketPressure_ >= 12)
                           ? 4
                           : 2;
    LightRepairCaptureReserveLeft =
        std::min(lr_cap, std::max(1, CaptureRefreshBudgetLeft));
  }
  CaptureRefreshBudgetLeft =
      std::max(1, CaptureRefreshBudgetLeft - LightRepairCaptureReserveLeft);
  // A27 S5: resumable Capture cursor — continue same dirty manifest generation.
  {
    const size_t dirty_n = Dirty.GetCount();
    const uint64_t gen =
        static_cast<uint64_t>(dirty_n) ^
        (static_cast<uint64_t>(CaptureRefreshBudgetLeft) << 32);
    if (!ShouldResumeWorkCursor(CaptureWorkCursor_, gen))
    {
      CaptureWorkCursor_ = ResumableWorkCursor{};
      CaptureWorkCursor_.active = dirty_n > 0;
      CaptureWorkCursor_.manifest_generation = gen;
      CaptureWorkCursor_.total = dirty_n;
      CaptureWorkCursor_.index = 0;
    }
    AdvanceWorkCursor(CaptureWorkCursor_, static_cast<size_t>(std::max(
                                              0, CaptureRefreshBudgetLeft)));
  }
  LastMeshSyncMs = 0.0;
  LastMeshSnapshotMs = 0.0;
  LastMeshDirtyTickMs = 0.0;
  LastMeshDirtyPrePruneMs = 0.0;
  LastMeshDirtyPruneMs = 0.0;
  LastMeshDirtyPruneN = 0;
  LastMeshDirtySortMs = 0.0;
  LastMeshDirtyDrainMs = 0.0;
  LastMeshDirtyDrainN = 0;
  LastMeshDirtyScheduleMs = 0.0;
  const int prior_mesh_dirty_schedule_ok_n = LastMeshDirtyScheduleOkN;
  const int prior_mesh_dirty_schedule_ok_fm_n = LastMeshDirtyScheduleOkFmN;
  LastMeshDirtyScheduleOkN = 0;
  LastMeshDirtyScheduleOkFmN = 0;
  LastMeshDirtyScheduleOkRemeshN = 0;
  LastMeshDirtyScheduleSkipN = 0;
  LastMeshDirtyScheduleSkipPipelineN = 0;
  LastMeshDirtyScheduleSkipSnapshotN = 0;
  LastMeshDirtyScheduleSkipSoftDeferN = 0;
  LastMeshDirtyScheduleSkipLockedN = 0;
  LastMeshDirtyScheduleSkipOrphanN = 0;
  LastMeshDirtyScheduleSkipRemeshStarveN = 0;
  LastMeshDirtyScheduleSkipOtherN = 0;
  LastMeshDirtyScheduleSkipOutsideFocusFmN = 0;
  FmConsumerStarvedActive_ = 0;
  LastMeshDirtyGpuMs = 0.0;
  LastMeshDirtyGpuN = 0;
  LastMeshDirtySyncMs = 0.0;
  LastMeshDirtySyncN = 0;
  // F0 drain-first: ConsumeGpuApplyBacklog owns Kick/Finish before Rebuild.
  // R09: when skip_gpu_consume, preserve Consume's per-frame kick/finish ms —
  // do not wipe them at Rebuild entry (was accumulating across frames when
  // reset lived only on the !skip path, then moved to always-reset wrongly).
  if (!skip_gpu_consume)
  {
    LastMeshGpuKickMs = 0.0;
    LastMeshGpuFinishMs = 0.0;
    LastMeshAsyncDrainMs = 0.0;
  }
  LastMeshCaptureStoreHitN = 0;
  LastMeshCaptureStoreMissN = 0;
  LastMeshPendingCaptureN_ = 0;
  LastMeshWorkerInflightN_ = 0;
  LastMeshPendingCaptureReadyN_ = 0;
  LastMeshPendingCaptureStaleN_ = 0;
  LastMeshPendingCaptureMaxAge_ = 0;
  LastMeshDegradedCaptureN_ = 0;
  CaptureStore.ResetStoreHitCounters();
  LastMeshDirtyPruneN +=
      PruneGhostDirty(world, GhostDirtyPruneCapPerTick(StarveRemeshForHoles));
  LastDirtyTouchN = static_cast<int>(Dirty.GetCount());
  LastDirtyFmN = static_cast<int>(Dirty.GetFirstMeshCount());
  LastDirtyRemeshN = static_cast<int>(Dirty.GetRemeshCount());
  LastDirtyRevisitSameN = 0;
  LastDirtyScheduleDedupN = 0;
  ScheduledThisFrame_.clear();
  ReconcileMeshReservations(world);
  DrainMeshDependencyInvalidations(world, max_schedule_per_frame);
  (void)DrainPublishedLightRefresh(world, registry, max_drain_per_frame);
  DrainStaleLightRemeshDebt(world, registry, max_schedule_per_frame);
  AgeFmDirtyGpuWatchFrames();
  // FmDirtyToGpuFinishMatchN_ cleared after emerge telemetry latch (Consume*).
  ReconcileRemeshAfterApply(world);
  if (!PrevDirtyForRevisit.empty() && !Dirty.empty())
  {
    for (const glm::ivec3 &coord : Dirty.Pending())
    {
      if (PrevDirtyForRevisit.count(coord) > 0)
      {
        ++LastDirtyRevisitSameN;
      }
    }
  }
  // F0 drain-first: ConsumeGpuApplyBacklog owns Kick/Finish before Rebuild.
  // Do not wipe those counters when skip_gpu_consume (SoT gpu_kick_n telem).
  if (!skip_gpu_consume)
  {
    LastGpuKickN = 0;
    LastGpuKickDebtForcedN = 0;
    LastGpuKickDeferReason_.clear();
    LastGpuFinishN = 0;
    LastGpuFinishNotReadyN = 0;
  }
  bool mesh_data_changed = false;

  CaptureStore.SetNeighborVisualDrawableFn(CacheNeighborVisuallyDrawable, this);
  AgeSoftDeferEmptyAvoidFrames();
  RequeueSoftDeferHeld();

  // Keep setup/reconciliation costs separate from the policy-prune passes.
  // The prior first take_seg_ms() ran only after this prefix and mislabeled it
  // as mesh_dirty_prune_ms.
  LastMeshDirtyPrePruneMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - dirty_tick_t0)
          .count();
  seg_t0 = std::chrono::high_resolution_clock::now();

  // Era47: lit-quiesce Dirty prune runs before sort/schedule — sticky
  // SoftDefer/orphan (!HasChunk) otherwise block IsSpawnMeshRingReady
  // forever while gpu/async already 0 (World_174 stuck_dirty y=4).
  // Era49: do NOT RemoveAt unfinished FullyDark drawable Dirty — remesh must
  // finish to VisualReady (PreferKick/RAA alone left void≈856).
  // Convergence (manual 173849/180247): SoftDefer empty outside spawn parks to
  // SoftDeferHeld; spawn r≤2 undrawn KEEPS Dirty so FirstMesh can schedule
  // (park+Requeue cancelled Dirty every frame → missing=1 forever).
  if (EnterLitQuiesce && !Dirty.empty())
  {
    MeshScheduleBudget::Walk enter_walk(Pass::Enter, Dirty.GetCount());
    for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end() && enter_walk.Next();)
    {
      if (!world.GetChunkManager().HasChunk(*it))
      {
        it = Dirty.RemoveAt(it);
        ++LastMeshDirtyPruneN;
        continue;
      }
      // Physical dirty work owns geometry changes, independent of the legacy
      // enter-light quiesce state. Unknown geometry is checked at capture.
      if (CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
      {
        ++it;
        continue;
      }
      // A renderer-rejected visible repair is an outstanding render
      // obligation. Enter/quiesce housekeeping may not transfer it to a
      // passive held state or erase it before a replacement is scheduled.
      if (Dirty.IsPriorityRemesh(*it))
      {
        ++it;
        continue;
      }
      int horiz = 999;
      if (MeshFocusValid)
      {
        horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
      }
      if (HasDrawableGreedyMesh(*it) && ChunkHasFullyDarkFace(*it))
      {
        const glm::ivec2 col(it->x, it->z);
        if (EnterGateDoneColumns.count(col) > 0)
        {
          RemeshAfterApply.erase(*it);
          it = Dirty.RemoveAt(it);
          ++LastMeshDirtyPruneN;
          continue;
        }
        ++it;
        continue;
      }
      const bool soft_empty = HasGreedyMesh(*it) && !HasDrawableGreedyMesh(*it);
      if (soft_empty)
      {
        const bool soft_still = ShouldDeferBakedMeshUntilLit(*it);
        if (soft_still)
        {
          if (!HoldSoftDeferFirstMesh(*it))
          {
            ++it;
            continue;
          }
          it = Dirty.RemoveAt(it);
          ++LastMeshDirtyPruneN;
          continue;
        }
        SoftDeferHeld.erase(*it);
        ++it;
        continue;
      }
      if (HasDrawableGreedyMesh(*it))
      {
        it = Dirty.RemoveAt(it);
        ++LastMeshDirtyPruneN;
        continue;
      }
      if (SoftDeferHeld.count(*it) > 0)
      {
        const bool soft_still = ShouldDeferBakedMeshUntilLit(*it);
        if (soft_still || !EnterLitQuiesce)
        {
          it = Dirty.RemoveAt(it);
          ++LastMeshDirtyPruneN;
          continue;
        }
        SoftDeferHeld.erase(*it);
        ++it;
        continue;
      }
      // Pending-light park: SoftDeferHeld owns FirstMesh; keep Dirty only when
      // we will schedule FirstMesh this frame — or spawn undrawn (180247).
      if (ShouldDeferBakedMeshUntilLit(*it))
      {
        const bool has_drawable = HasDrawableGreedyMesh(*it);
        if (EnterLitQuiesceKeepSpawnUndrawnDirty(true, has_drawable, horiz) ||
            (EnterUnderfeetExitBlocked_ && horiz >= 0 && horiz <= 1))
        {
          ++it;
          continue;
        }
        // A42: LightRepair drawable remesh must stay Dirty under SoftDefer.
        if (SoftDeferAllowsLightRepairRemesh(
                /*soft_defer_active=*/true, has_drawable,
                (Dirty.IsPriorityRemesh(*it) ||
                 (IsLightRepairRemesh && IsLightRepairRemesh(*it)))
                    ? VisualObligation::LightRepair
                    : VisualObligation::None,
                ChunkHasFullyDarkFace(*it), ChunkHasStaleDarkFaces(*it, world)))
        {
          ++it;
          continue;
        }
        bool in_focus = false;
        if (MeshFocusValid)
        {
          in_focus = horiz <= MeshFocusRadiusChunks;
        }
        const bool miss_or_focus = StarveRemeshForHoles || in_focus;
        if (!ShouldScheduleFirstMeshUnderSoftDefer(
                has_drawable, miss_or_focus, horiz,
                RelightFifoTrimProtectHoriz()))
        {
          if (!has_drawable && !HoldSoftDeferFirstMesh(*it))
          {
            ++it;
            continue;
          }
          it = Dirty.RemoveAt(it);
          ++LastMeshDirtyPruneN;
          continue;
        }
      }
      ++it;
    }
  }

  if (!Dirty.empty())
  {
    // When focus holes/pending-light debt are active, huge Dirty sets were
    // being fully sorted on the main thread only to drop most remesh entries
    // later in try_schedule(). Prune obviously unschedulable remesh work before
    // the sort so mesh_dirty_tick_ms cannot dominate the frame at
    // Dirty~400-900. B1: align remesh SoftDefer prune with partial-sort
    // threshold (was 256) so Dirty~96–256 cannot burn sort before schedule
    // under miss pressure.
    if (MeshFocusValid && Dirty.GetCount() > 96)
    {
      MeshScheduleBudget::Walk prune_walk(Pass::Prune, Dirty.GetCount());
      for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end() && prune_walk.Next();)
      {
        // This prune is an admission optimization for ordinary remesh work.
        // Keep exact renderer-visible repair tickets in the active queue.
        if (Dirty.IsPriorityRemesh(*it))
        {
          ++it;
          continue;
        }
        // SoftDefer remesh: drop. Era22 I-S1: under miss/focus !Drawable
        // FirstMesh keep Dirty for schedule (not RemoveAt / Held-park forever).
        // Outside !Drawable → SoftDeferHeld (requeue when MayMesh/focus).
        if (ShouldDeferBakedMeshUntilLit(*it))
        {
          const bool has_drawable = HasDrawableGreedyMesh(*it);
          bool in_focus = false;
          int horiz = 999;
          if (MeshFocusValid)
          {
            horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
            in_focus = horiz <= MeshFocusRadiusChunks;
          }
          const bool miss_or_focus = StarveRemeshForHoles || in_focus;
          if (ShouldScheduleFirstMeshUnderSoftDefer(
                  has_drawable, miss_or_focus, horiz,
                  RelightFifoTrimProtectHoriz()) ||
              SoftDeferAllowsLightRepairRemesh(
                  /*soft_defer_active=*/true, has_drawable,
                  (Dirty.IsPriorityRemesh(*it) ||
                   (IsLightRepairRemesh && IsLightRepairRemesh(*it)))
                      ? VisualObligation::LightRepair
                      : VisualObligation::None,
                  ChunkHasFullyDarkFace(*it),
                  ChunkHasStaleDarkFaces(*it, world)))
          {
            ++it;
            continue;
          }
          if (!has_drawable && !HoldSoftDeferFirstMesh(*it))
          {
            ++it;
            continue;
          }
          it = Dirty.RemoveAt(it);
          ++LastMeshDirtyPruneN;
          continue;
        }
        const bool has_drawable = HasDrawableGreedyMesh(*it);
        if (!has_drawable)
        {
          ++it;
          continue;
        }
        if (StarveRemeshForHoles)
        {
          // Keep near-ring remesh so black faces on neighbors of a hole repair
          // while FirstMesh runs (manual 090713: miss=1 + dark_stale≈2700).
          // G1/195525: FullyDark (even matching revs) in lit ring must stay.
          if (MeshFocusValid)
          {
            const int horiz =
                MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
            if (ShouldKeepRemeshUnderHoleStarve(
                    horiz, StarveRemeshKeepHoriz, kVisualStageLitDrawableHoriz,
                    ChunkHasStaleDarkFaces(*it, world),
                    ChunkHasFullyDarkFace(*it)))
            {
              ++it;
              continue;
            }
          }
          it = Dirty.RemoveAt(it);
          ++LastMeshDirtyPruneN;
          continue;
        }
        if (StarveOutsideFocusMesh)
        {
          const int horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
          if (horiz > MeshFocusRadiusChunks)
          {
            it = Dirty.RemoveAt(it);
            ++LastMeshDirtyPruneN;
            continue;
          }
        }
        ++it;
      }
    }
    LastMeshDirtyPruneMs += take_seg_ms();
    // B4: if prune already blew emerge budget and FOV has no missing mesh,
    // skip sort so schedule/GPU can still run under the remaining wall.
    const double tick_so_far =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - dirty_tick_t0)
            .count();
    const bool memo_holes =
        MissingMemo.epoch == HoleQueryEpoch && MissingMemo.result;
    const bool skip_sort_for_budget = !memo_holes && !StarveRemeshForHoles &&
                                      MeshEmergeTotalBudgetMs > 0.0 &&
                                      tick_so_far >= MeshEmergeTotalBudgetMs;
    const bool skip_sort_high_revisit =
        PendingLightFocusPressure_ <= 30 && Dirty.GetCount() > 0 &&
        LastDirtyRevisitSameN > 0 &&
        static_cast<double>(LastDirtyRevisitSameN) >=
            0.92 * static_cast<double>(Dirty.GetCount());
    const bool skip_sort_vb_heal = (VisibleBlackNoTicketPressure_ > 0 &&
                                    PendingLightFocusPressure_ <= 30) ||
                                   VbFocusBlinkDelta_ > 10;
    ++DirtySortFrameCounter_;
    const bool skip_sort_o4_throttle =
        PendingLightFocusPressure_ <= 30 && Dirty.GetCount() > 0 &&
        LastDirtyRevisitSameN > 0 &&
        static_cast<double>(LastDirtyRevisitSameN) >=
            0.80 * static_cast<double>(Dirty.GetCount()) &&
        (DirtySortFrameCounter_ % 3) != 0;
    // Phase 5.7R7 / R7.1: skip PartialSort only when holes are known-clear
    // (fresh MissingMemo) and not under StarveRemesh / FocusMissing pressure.
    const bool holes_known_clear =
        MissingMemo.epoch == HoleQueryEpoch && !MissingMemo.result;
    const bool skip_sort_schedule_healthy =
        prior_mesh_dirty_schedule_ok_n > 0 && !EnterLitQuiesce &&
        holes_known_clear && !StarveRemeshForHoles &&
        (DirtySortFrameCounter_ % 2) != 0;
    if (!skip_sort_for_budget && !skip_sort_high_revisit &&
        !skip_sort_vb_heal && !skip_sort_o4_throttle &&
        !skip_sort_schedule_healthy)
    {
      try
      {
        if (Dirty.GetCount() > UChunkDirtySet::OrderingVisits)
        {
          UChunkDirtySet::Ranking policy;
          policy.focused = MeshFocusValid;
          policy.focus = MeshFocusGroundChunk;
          policy.preferred = MeshVerticalPreferredCy;
          policy.lower = MeshPreferLowerCy;
          policy.vertical = MeshVerticalPriorityValid;
          policy.forward = MeshForwardXz;
          policy.bias = MeshForwardBiasK;
          policy.radius = MeshFocusRadiusChunks;
          policy.nearRadius = kVisualStageLitDrawableHoriz - 1;
          policy.approachRadius = kVisualStageFirstMeshRelightForwardHoriz;
          policy.relit = JustRelitFirstMeshValid_;
          policy.column = JustRelitFirstMeshColumn_;
          policy.relitRadius = kVisualStageFirstMeshRelightApproachHoriz;
          Dirty.RankLargeQueue(policy, [this](glm::ivec3 c) { return !HasDrawableGreedyMesh(c); });
          if (MeshFocusValid)
            JustRelitFirstMeshValid_ = false;
        }
        else
        {
          // Precompute missing-mesh set once — SortByDistanceKey compares O(n log
          // n) times; per-compare GreedyCache.find was burning wall during flight.
          std::unordered_set<glm::ivec3, IVec3Hash> missing_set;
          missing_set.reserve(Dirty.GetCount());
          for (const glm::ivec3 &coord : Dirty.Pending())
          {
            // Empty SoftDefer placeholders must sort as FirstMesh (missing), not
            // remesh.
            if (!HasDrawableGreedyMesh(coord))
            {
              missing_set.insert(coord);
            }
          }
          auto missing_mesh = [&missing_set](glm::ivec3 coord)
          { return missing_set.find(coord) != missing_set.end(); };
          if (MeshFocusValid)
          {
            // missing → effective horiz (forward bias) → preferred cy.
            // Full sort on Dirty~174–278 still dominated dirty_tick (manual
            // 130338); always partial_sort above 96 with a tighter front window.
            constexpr size_t kPartialSortThreshold = 96;
            constexpr size_t kMinSortFront = 48;
            const size_t sort_front = std::max(
                kMinSortFront,
                static_cast<size_t>(std::max(8, max_schedule_per_frame) * 4 + 16));
            size_t distance_sorted_fm_prefix = 0;
            if (Dirty.GetCount() > kPartialSortThreshold)
            {
              Dirty.PartialSortByDistanceKey(
                  MeshFocusGroundChunk, MeshVerticalPreferredCy, MeshPreferLowerCy,
                  MeshVerticalPriorityValid, missing_mesh, sort_front,
                  MeshForwardBiasK, MeshForwardXz, MeshFocusRadiusChunks);
              distance_sorted_fm_prefix =
                  std::min(sort_front, Dirty.GetFirstMeshCount());
            }
            else
            {
              Dirty.SortByDistanceKey(MeshFocusGroundChunk, MeshVerticalPreferredCy,
                                      MeshPreferLowerCy, MeshVerticalPriorityValid,
                                      missing_mesh, MeshForwardBiasK, MeshForwardXz,
                                      MeshFocusRadiusChunks);
              distance_sorted_fm_prefix = Dirty.GetFirstMeshCount();
            }
            Dirty.BoostForwardApproachFirstMesh(
                MeshFocusGroundChunk, MeshForwardXz,
                kVisualStageLitDrawableHoriz - 1,
                kVisualStageFirstMeshRelightForwardHoriz,
                /*max_vertical_delta=*/3, distance_sorted_fm_prefix,
                MeshVerticalPreferredCy, MeshPreferLowerCy,
                MeshVerticalPriorityValid, MeshForwardBiasK);
            if (JustRelitFirstMeshValid_)
            {
              // Apply the one-sort relight boost after geometric ordering so the
              // exact newly relit column remains first in its bounded neighborhood.
              Dirty.BoostJustRelitNear(MeshFocusGroundChunk,
                                       JustRelitFirstMeshColumn_,
                                       kVisualStageFirstMeshRelightApproachHoriz);
              // MarkRelit grants a one-sort boost to its exact primary column. A
              // persistent flag would keep biasing later FirstMesh work after this
              // bounded handoff has already been applied.
              JustRelitFirstMeshValid_ = false;
            }
          }
          else
          {
            Dirty.PrioritizeChunksWithoutMesh(missing_mesh);
          }
        }
      }
      catch (const std::bad_alloc &)
      {
        if (CaptureStore.LightInputsPolicy() != MeshLightInputs::PhysicalField &&
            Render.AsyncMeshing && !force_sync)
          throw;
        // Ranking is optional when allocation is refused. Both lanes still
        // own their requests and can be consumed in their current order.
      }
    }
    LastMeshDirtySortMs += take_seg_ms();
  }
  else
  {
    LastMeshDirtyPruneMs += take_seg_ms();
  }
  if (MeshFocusValid)
  {
    // Aged priority repairs were observed at queue positions >100 while the
    // focus-ring geometry was still stale. Promote them within their existing
    // RemeshQ prefix; total schedule caps and FirstMesh reservations stay put.
    constexpr uint64_t kPriorityRemeshFairAgeFrames = 30;
    Dirty.PrioritizeAgedPriorityRemeshNearHorizontal(
        MeshFocusGroundChunk, MeshFocusRadiusChunks,
        kPriorityRemeshFairAgeFrames);
  }
  if (!force_sync && Render.AsyncMeshing && Render.GreedyMeshing)
  {
    const int sync_cap = MeshScheduleBudget::VisibleCap(max_sync_rebuild, max_schedule_per_frame);
    if (sync_cap <= 0)
    {
      LastMeshSyncMs = 0.0;
    }
    else
    {
      const auto sync_t0 = std::chrono::high_resolution_clock::now();
      const int sync_filled =
          SyncRebuildVisibleMissing(world, registry, sync_cap, max_sync_ms);
      LastMeshSyncMs = std::chrono::duration<double, std::milli>(
                           std::chrono::high_resolution_clock::now() - sync_t0)
                           .count();
      LastMeshDirtySyncMs += LastMeshSyncMs;
      LastMeshDirtySyncN += sync_filled;
      stats.SyncRebuilt += sync_filled;
      stats.Completed += sync_filled;
      mesh_data_changed = sync_filled > 0;
    }
  }
  seg_t0 = std::chrono::high_resolution_clock::now();
  if (!force_sync && Render.AsyncMeshing && Render.GreedyMeshing)
  {
    EnsureAsyncBuilder();
    EnsureCaptureWorker();
    if (CaptureWorker && WorkerCaptureEnabled_)
    {
      DrainCaptureWorkerCommits(world, &registry);
    }
    // Compact far remesh when backlog starves focus missing (Dirty~800 /
    // async~42). After stale-apply fix: also compact when remesh plateau
    // (dirty≫0, no holes).
    if (MeshFocusValid && Dirty.GetCount() > 200)
    {
      const int in_flight = AsyncBuilder->GetInFlightCount();
      const int compact_horiz = (in_flight >= 16 || Dirty.GetCount() > 280)
                                    ? MeshFocusRadiusChunks
                                    : MeshScheduleBudget::OuterRadius(MeshFocusRadiusChunks);
      // Never compact underfeet (horiz==0); keep remesh only outside.
      if (StarveRemeshForHoles || in_flight >= 16 || Dirty.GetCount() > 280)
      {
        for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
        {
          const int horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
          if (horiz > 0 && horiz > compact_horiz &&
              GreedyCache.find(*it) != GreedyCache.end() &&
              !Dirty.IsFirstMesh(*it) && !Dirty.IsPriorityRemesh(*it))
          {
            it = Dirty.RemoveAt(it);
            ++LastMeshDirtyPruneN;
          }
          else
          {
            ++it;
          }
        }
      }
    }
    ConsumeMeshOverflowRetries(world);
    ConsumeDiscardedMeshRetries(world);
    if (!skip_gpu_consume)
    {
      stats.Completed +=
          DrainGeometryAwaitingLight(world, registry, max_drain_per_frame);
      const MeshWorkAdmission &adm = WorkAdmission;
      int drain_cap = FinalizeDrain(max_drain_per_frame, adm);
      if (adm.mode == MeshWorkAdmission::Mode::Normal && !EnterGpuQuiesceDrain && PendingGpuApplies.size() >= 16)
      {
        // Healed Normal path: prefer Finish over flooding Queued.
        drain_cap = std::min(drain_cap, 4);
      }
      const int drained = DrainMeshCompletions(world, registry, drain_cap, stats.Completed);
      mesh_data_changed |= drained != 0;
      LastMeshDirtyDrainN += drained;
    }
    LastMeshDirtyDrainMs += take_seg_ms();

    if (!skip_gpu_consume && Render.GpuPackedMeshing &&
        GetPendingGpuAppliesCount() != 0)
    {
      const MeshWorkAdmission &adm = WorkAdmission;
      const size_t pending_n = PendingGpuApplies.size();
      double gpu_budget = MeshEmergeTotalBudgetMs * adm.gpu_budget_frac;
      int gpu_max =
          std::max(3, std::max(max_drain_per_frame, max_schedule_per_frame));
      gpu_max = std::max(gpu_max, adm.gpu_apply_max);
      if (adm.mode != MeshWorkAdmission::Mode::Normal)
      {
        const int schedule_cap = adm.enforce_schedule_lanes
                                     ? std::max(0, adm.max_schedule)
                                     : std::max(1, adm.max_schedule);
        max_schedule_per_frame = std::min(max_schedule_per_frame, schedule_cap);
      }
      else if (!EnterGpuQuiesceDrain && pending_n >= 24)
      {
        gpu_max = std::max(gpu_max, 24);
        gpu_budget = std::max(gpu_budget, MeshEmergeTotalBudgetMs * 0.85);
        max_schedule_per_frame = std::min(max_schedule_per_frame, 1);
      }
      else if (EnterGpuQuiesceDrain && pending_n >= 24)
      {
        gpu_max = std::max(gpu_max, 24);
        gpu_budget = std::max(gpu_budget, MeshEmergeTotalBudgetMs * 0.85);
      }
      (void)pending_n;
      const int gpu_done =
          ProcessPendingGpuMeshes(world, registry, gpu_max, gpu_budget, stats);
      LastMeshDirtyGpuN += gpu_done;
      if (gpu_done > 0)
      {
        mesh_data_changed = true;
        GreedyBatchesDirty = true;
        CrossBatchesDirty = true;
      }
    }
    else if (skip_gpu_consume &&
             WorkAdmission.mode != MeshWorkAdmission::Mode::Normal)
    {
      const int schedule_cap = WorkAdmission.enforce_schedule_lanes
                                   ? std::max(0, WorkAdmission.max_schedule)
                                   : std::max(1, WorkAdmission.max_schedule);
      max_schedule_per_frame = std::min(max_schedule_per_frame, schedule_cap);
    }
    LastMeshDirtyGpuMs += take_seg_ms();

    // Era47: after lit-quiesce prune, remaining Dirty are FirstMesh holes —
    // never sit at max_schedule=0 (sticky ring forever).
    if (EnterLitQuiesce && max_schedule_per_frame <= 0 && !Dirty.empty())
    {
      if (!WorkAdmission.enforce_schedule_lanes ||
          WorkAdmission.max_schedule > 0)
      {
        max_schedule_per_frame = 1;
      }
    }
    // R3.7: post-prune live FM count — start-of-tick dirty_fm inflated
    // schedule_starved.
    LastDirtyFmN = static_cast<int>(Dirty.GetFirstMeshCount());
    LastDirtyRemeshN = static_cast<int>(Dirty.GetRemeshCount());
    LastDirtyTouchN = static_cast<int>(Dirty.GetCount());
    const int max_pipeline =
        std::max(max_schedule_per_frame, AsyncBuilder->GetMaxPipelineDepth());
    // Cap main-thread snapshot capture. Default 6ms; raise under visual holes /
    // idle so Dirty~500 can schedule (async was stuck at 1–5).
    const double kSnapshotBudgetMs = MeshSnapshotBudgetMs;
    int scheduled = 0;
    if (CaptureWorker && WorkerCaptureEnabled_)
    {
      stats.Scheduled += RetryPendingCaptures(world, registry, max_schedule_per_frame, scheduled);
    }
    int outside_focus_scheduled = 0;
    int overflow_scheduled = 0;
    int reserved_focus_scheduled = 0;
    int remesh_scheduled = 0;
    int focus_first_mesh_budget_reserve_used = 0;
    const int outside_focus_cap = MaxOutsideFocusMeshPerFrame;
    constexpr int kReservedFocusMissingSlots = 16;
    const MeshWorkAdmission &sched_adm = WorkAdmission;
    // F2: under holes, Pass 1 uses first_mesh_schedule; remesh uses
    // remesh_schedule.
    const int first_mesh_cap_base =
        sched_adm.enforce_schedule_lanes
            ? std::max(0, sched_adm.first_mesh_schedule)
            : (sched_adm.first_mesh_schedule > 0 ? sched_adm.first_mesh_schedule
                                                 : kReservedFocusMissingSlots);
    int first_mesh_cap = first_mesh_cap_base;
    const int fm_q_for_schedule = static_cast<int>(Dirty.GetFirstMeshCount());
    const bool first_mesh_consumer_starved = IsFmConsumerStarved(
        fm_q_for_schedule, prior_mesh_dirty_schedule_ok_fm_n);
    FmConsumerStarvedActive_ = first_mesh_consumer_starved ? 1 : 0;
    if (FmDirtyEnqueueReserveN_ > 0 &&
        !ShouldDeferFmDirtyEnqueueReserve(false, EnterLitQuiesce,
                                          EnterFovLitPressure_))
    {
      first_mesh_cap = ComputeFirstMeshScheduleEffectiveCap(
          first_mesh_cap_base, fm_q_for_schedule, FmDirtyEnqueueReserveN_, 4,
          first_mesh_consumer_starved, prior_mesh_dirty_schedule_ok_fm_n);
    }
    LastFirstMeshScheduleEffectiveCap_ = first_mesh_cap;
    int remesh_cap =
        sched_adm.enforce_schedule_lanes
            ? std::max(0, sched_adm.remesh_schedule)
            : (sched_adm.remesh_schedule > 0 ? sched_adm.remesh_schedule
                                             : max_schedule_per_frame);
    const int remesh_cap_from_admission = remesh_cap;
    // Decide whether the focus still has a missing drawable before running
    // repair/remesh lanes. Their early snapshots must not consume every
    // refresh credit before the FirstMesh lane can reserve its own work.
    bool focus_missing_for_schedule = false;
    if (MeshFocusValid)
    {
      if (MissingMemo.epoch == HoleQueryEpoch &&
          MissingMemo.center.x == MeshFocusGroundChunk.x &&
          MissingMemo.center.z == MeshFocusGroundChunk.z)
      {
        if (MissingMemo.radius == MeshFocusRadiusChunks)
        {
          focus_missing_for_schedule = MissingMemo.result;
        }
        else if (!MissingMemo.result &&
                 MissingMemo.radius >= MeshFocusRadiusChunks)
        {
          focus_missing_for_schedule = false;
        }
        else if (MissingMemo.result &&
                 MissingMemo.radius <= MeshFocusRadiusChunks)
        {
          focus_missing_for_schedule = true;
        }
        else
        {
          focus_missing_for_schedule = HasMissingGreedyMeshInHorizontalRadius(
              world, MeshFocusGroundChunk, MeshFocusRadiusChunks);
        }
      }
      else
      {
        focus_missing_for_schedule = HasMissingGreedyMeshInHorizontalRadius(
            world, MeshFocusGroundChunk, MeshFocusRadiusChunks);
      }
    }
    const bool miss_or_holes_starve =
        StarveRemeshForHoles || focus_missing_for_schedule;
    if (Dirty.GetFirstMeshCount() > 0 && first_mesh_cap > 0)
    {
      // FirstMesh is the only lane that can create a drawable for an empty
      // resident slice. Protect its capture credits before stale-light and
      // visible-repair prepasses; the shared refresh budget must not let those
      // remesh snapshots consume the entire FirstMesh service opportunity.
      constexpr int kFirstMeshCaptureReserveMax = 4;
      FirstMeshCaptureReserveLeft =
          std::min({kFirstMeshCaptureReserveMax, first_mesh_cap,
                    CaptureRefreshBudgetLeft});
      CaptureRefreshBudgetLeft -= FirstMeshCaptureReserveLeft;
    }
    constexpr int kFirstMeshScheduleSlotReserve = 4;
    const int first_mesh_schedule_slot_reserve =
        Dirty.GetFirstMeshCount() > 0 && first_mesh_cap > 0
            ? std::min({kFirstMeshScheduleSlotReserve, first_mesh_cap,
                        max_schedule_per_frame})
            : 0;
    const int pre_first_mesh_schedule_limit =
        std::max(0, max_schedule_per_frame - first_mesh_schedule_slot_reserve);
    bool first_mesh_forward_reserve_candidate = false;
    constexpr uint32_t kFirstMeshForwardReserveTraceFlag = 1u << 14;
    constexpr uint32_t kScreenRayRemeshTraceFlag = 1u << 15;
    constexpr uint32_t kScreenRayRemeshBudgetReserveTraceFlag = 1u << 16;
    int focus_screen_ray_remesh_budget_reserve_used = 0;
    const int rear_focus_cap = std::max(0, MaxRearFocusMeshPerFrame);
    int rear_focus_scheduled = 0;
    const auto leave_in_under_pl = [&](const glm::ivec3 &c)
    {
      if (!ShouldLeaveInRemeshUnderPlPressure())
        return false;
      int horiz = 999;
      if (MeshFocusValid)
      {
        horiz = MeshScheduleBudget::Horizontal(c, MeshFocusGroundChunk);
      }
      if (!Fz2DeferGated_ && ShouldSkipDeferRemeshForLitRingFullyDark(
                                 horiz, ChunkHasFullyDarkFace(c)))
      {
        return false;
      }
      return !ShouldRemoveAtRemeshDespitePlPressure(
          horiz, ChunkHasFullyDarkFace(c), EnterFovLitPressure_,
          VisibleBlackNoTicketPressure_, kVisualStageLitDrawableHoriz, 12,
          VisibleBlackFocusPressure_, VbFocusStableFrames_);
    };

    auto try_schedule = [&](auto it, bool count_outside, bool count_overflow,
                            bool count_reserved) -> decltype(it)
    {
      const glm::ivec3 schedule_coord = *it;
      if (GeometryAwaitingLight_.count(schedule_coord))
        return std::next(it);
      if (!DeferredSynchronousMeshes.Empty())
      {
        const auto *chunk = world.GetChunkManager().GetChunk(schedule_coord);
        if (chunk && chunk->MeshAdmission.owner == &DeferredSynchronousMeshes)
          return std::next(it);
      }
      const bool trace_first_mesh =
          Dirty.IsFirstMesh(schedule_coord) && MeshFocusValid &&
          MeshScheduleBudget::Horizontal(schedule_coord, MeshFocusGroundChunk) <=
              std::max(2, MeshFocusRadiusChunks);
      const bool trace_visible_repair =
          Dirty.IsPriorityRemesh(schedule_coord) &&
          !Dirty.IsFirstMesh(schedule_coord);
      const bool trace_normal_focus_remesh =
          UJobStageTrace::VisualBlackTraceEnabled() &&
          !Dirty.IsFirstMesh(schedule_coord) && MeshFocusValid &&
          MeshScheduleBudget::Horizontal(schedule_coord, MeshFocusGroundChunk) <=
              std::max(2, MeshFocusRadiusChunks);
      uint8_t camera_band_peak_kind = 0;
      const bool trace_camera_band_peak =
          UJobStageTrace::IsCameraBandPeakChunkWatched(
              schedule_coord.x, schedule_coord.y, schedule_coord.z,
              MeshFocusFrameEpoch, &camera_band_peak_kind);
      const bool trace_watched_visual =
          UJobStageTrace::VisualBlackTraceEnabled() &&
          UJobStageTrace::IsVisualChunkWatched(
              schedule_coord.x, schedule_coord.y, schedule_coord.z);
      bool focus_first_mesh_budget_reserve_candidate = false;
      bool focus_screen_ray_remesh_budget_reserve_candidate = false;
      const auto trace_visible_schedule = [&](uint8_t outcome, uint8_t detail,
                                              uint8_t enqueue_reject_reason = 0)
      {
        // Preserve the selected section's history in the log even when the
        // bounded whole-world trace rings overwrite this early event later.
        if (IsPublicationTraceChunk(schedule_coord))
        {
          std::ostringstream message;
          message << "schedule coord=(" << schedule_coord.x << ","
                  << schedule_coord.y << "," << schedule_coord.z
                  << ") frame_epoch=" << MeshFocusFrameEpoch
                  << " outcome=" << unsigned(outcome)
                  << " detail=" << unsigned(detail)
                  << " enqueue_reject=" << unsigned(enqueue_reject_reason)
                  << " revision=" << MeshRevisions.Current(schedule_coord)
                  << " first_mesh=" << Dirty.IsFirstMesh(schedule_coord)
                  << " queue_age=" << GetDirtyQueueAgeFrames(schedule_coord);
          CubatariumLogInfo("ChunkPublication", message.str());
        }
        if ((!trace_camera_band_peak && !trace_visible_repair &&
             !trace_normal_focus_remesh && !trace_first_mesh &&
             !trace_watched_visual) ||
            !UJobStageTrace::VisualBlackTraceEnabled())
        {
          return;
        }
        VisualBlackTraceRecord trace{};
        trace.sample_kind =
            trace_camera_band_peak
                ? 18
                : (trace_watched_visual
                       ? 11
                       : (trace_visible_repair ? 7
                                               : (trace_first_mesh ? 6 : 4)));
        trace.cx = schedule_coord.x;
        trace.cy = schedule_coord.y;
        trace.cz = schedule_coord.z;
        if (trace_camera_band_peak)
        {
          trace.camera_band_peak_kind = camera_band_peak_kind;
          trace.camera_band_peak_schedule_phase = 1;
        }
        trace.frame_epoch = MeshFocusFrameEpoch;
        trace.focus_cx = MeshFocusGroundChunk.x;
        trace.focus_cz = MeshFocusGroundChunk.z;
        trace.cause = outcome;
        if (outcome == 13)
        {
          trace.mesh_snapshot_defer_reason = detail;
        }
        if (outcome == 14)
        {
          trace.mesh_enqueue_reject_reason = enqueue_reject_reason;
        }
        trace.relight_queue_kind = trace_first_mesh ? 5 : 4;
        const auto schedule_queue = Dirty.PendingLane(trace_first_mesh);
        trace.relight_queue_size = static_cast<int32_t>(schedule_queue.size());
        trace.relight_queue_index = -1;
        int32_t position = 0;
        for (const auto key : schedule_queue)
        {
          if (key == schedule_coord)
          {
            trace.relight_queue_index = position;
            break;
          }
          ++position;
        }
        trace.mesh_dirty_queue_kind =
            trace_first_mesh ? 1
                             : (Dirty.IsPriorityRemesh(schedule_coord) ? 2 : 3);
        trace.mesh_dirty_queue_index = trace.relight_queue_index;
        trace.mesh_dirty_queue_size = trace.relight_queue_size;
        trace.mesh_dirty_queue_age_frames =
            Dirty.GetEnqueueAgeFrames(schedule_coord);
        const bool drawable = HasDrawableGreedyMesh(schedule_coord);
        const bool builder_inflight = AsyncBuilder->IsInFlight(schedule_coord);
        const bool gpu_apply = IsPendingGpuApply(schedule_coord);
        const bool gpu_queued = IsPendingGpuQueued(schedule_coord);
        const bool gpu_kicked = IsPendingGpuKickedOrDispatched(schedule_coord);
        const bool gpu_extract =
            GpuExtractInFlight.find(schedule_coord) != GpuExtractInFlight.end();
        const bool soft_defer =
            DeferMeshUntilLit && DeferMeshUntilLit(schedule_coord);
        trace.mesh_work_owner_flags =
            (Dirty.Contains(schedule_coord) ? 1u << 0 : 0u) |
            (builder_inflight ? 1u << 1 : 0u) |
            (IsRemeshAfterApplyPending(schedule_coord) ? 1u << 2 : 0u) |
            (gpu_apply ? 1u << 3 : 0u) | (gpu_queued ? 1u << 4 : 0u) |
            (gpu_kicked ? 1u << 5 : 0u) | (gpu_extract ? 1u << 6 : 0u) |
            (IsGeometryAwaitingLight(schedule_coord) ? 1u << 12 : 0u);
        trace.flags = static_cast<uint32_t>(
            (drawable ? 1u << 0 : 0u) |
            (Dirty.IsPriorityRemesh(schedule_coord) ? 1u << 1 : 0u) |
            (Dirty.IsFirstMesh(schedule_coord) ? 1u << 2 : 0u) |
            (Dirty.Contains(schedule_coord) ? 1u << 3 : 0u) |
            (builder_inflight ? 1u << 4 : 0u) | (gpu_apply ? 1u << 5 : 0u) |
            (gpu_queued ? 1u << 6 : 0u) | (gpu_kicked ? 1u << 7 : 0u) |
            (gpu_extract ? 1u << 8 : 0u) | (soft_defer ? 1u << 9 : 0u) |
            (StarveRemeshForHoles ? 1u << 10 : 0u) |
            (EnterLitQuiesce ? 1u << 11 : 0u) |
            (EnterGpuQuiesceDrain ? 1u << 12 : 0u) |
            (AsyncBuilder->GetInFlightCount() >= max_pipeline ? 1u << 13 : 0u));
        if (first_mesh_forward_reserve_candidate)
        {
          trace.flags |= kFirstMeshForwardReserveTraceFlag;
        }
        if (Dirty.IsScreenRayRemesh(schedule_coord) ||
            Dirty.IsScreenRayFirstMesh(schedule_coord))
        {
          trace.flags |= kScreenRayRemeshTraceFlag;
        }
        if (focus_screen_ray_remesh_budget_reserve_candidate)
        {
          trace.flags |= kScreenRayRemeshBudgetReserveTraceFlag;
        }
        trace.mesh_revision = MeshRevisions.Current(schedule_coord);
        const MeshPublishRevs published = GetMeshPublishRevs(schedule_coord);
        trace.published_geom_rev = published.geom_rev;
        trace.published_light_rev = published.light_rev;
        trace.meshed_light_rev = GetMeshedLightRevision(schedule_coord);
        if (const UChunk *chunk =
                world.GetChunkManager().GetChunk(schedule_coord))
        {
          trace.non_air_blocks = chunk->GetNonAirCount();
          trace.incarnation = chunk->GetIncarnation();
          trace.field_light_rev = chunk->GetLightFieldRevision();
        }
        if (const ChunkRenderDemandRecord *demand =
                GetRenderDemandStore().Find(schedule_coord))
        {
          trace.world_epoch = demand->world_epoch;
          trace.demand_incarnation = demand->incarnation;
          trace.attempt_id = demand->active_attempt_id;
          trace.desired_geom_rev = demand->desired_geom_rev;
          trace.desired_light_rev = demand->desired_light_rev;
          trace.face_debt_mask = demand->face_debt_mask;
          trace.overlay_face_debt_mask = demand->overlay_face_debt_mask;
          trace.peer_face_debt_mask = demand->peer_face_debt_mask;
          trace.demand_published_geom_rev = demand->published_geom_rev;
          trace.demand_published_light_rev = demand->published_light_rev;
          trace.active_stage = static_cast<uint8_t>(demand->active_stage);
        }
        UJobStageTrace::NoteVisualBlack(trace);
      };
      if (AsyncBuilder->GetInFlightCount() >= max_pipeline)
      {
        trace_visible_schedule(1, 0);
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipPipelineN;
        return Dirty.Pending().end();
      }
      if (LastMeshSnapshotMs >= kSnapshotBudgetMs)
      {
        trace_visible_schedule(2, 0);
        ++LastMeshSnapshotDeferStats.ScheduleTimeBudget;
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipSnapshotN;
        return Dirty.Pending().end();
      }
      {
        const double total_elapsed =
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - dirty_tick_t0)
                .count();
        const uint64_t dirty_queue_age_frames =
            Dirty.GetEnqueueAgeFrames(schedule_coord);
        const int focus_horiz =
            MeshFocusValid
                ? MeshScheduleBudget::Horizontal(schedule_coord, MeshFocusGroundChunk)
                : std::numeric_limits<int>::max();
        const int over_budget_reserves_used =
            focus_first_mesh_budget_reserve_used +
            focus_screen_ray_remesh_budget_reserve_used;
        // Preserve the existing one-ticket over-budget escape hatch. A second
        // slot is available only to an aged near-focus FirstMesh miss. Share
        // two total bounded escapes with an aged renderer-confirmed remesh so
        // neither repair class can bypass the tick budget without limit.
        const int focus_first_mesh_budget_reserve_limit =
            dirty_queue_age_frames >= 32 ? 2 : 1;
        focus_first_mesh_budget_reserve_candidate =
            total_elapsed > MeshEmergeTotalBudgetMs && trace_first_mesh &&
            Dirty.IsFirstMesh(schedule_coord) &&
            !HasDrawableGreedyMesh(schedule_coord) &&
            focus_first_mesh_budget_reserve_used <
                focus_first_mesh_budget_reserve_limit &&
            over_budget_reserves_used < 2 &&
            LastMeshSnapshotMs < kSnapshotBudgetMs;
        // A screen-ray pin is direct evidence of drawable geometry debt on a
        // currently sampled pixel. Unlike generic queue work, its age is not a
        // useful urgency threshold: the witness can be only a few frames old
        // and still be the surface the player sees now.
        focus_screen_ray_remesh_budget_reserve_candidate =
            total_elapsed > MeshEmergeTotalBudgetMs && trace_visible_repair &&
            Dirty.IsPriorityRemesh(schedule_coord) &&
            Dirty.IsScreenRayRemesh(schedule_coord) &&
            HasDrawableGreedyMesh(schedule_coord) && MeshFocusValid &&
            focus_horiz <= std::max(2, MeshFocusRadiusChunks) &&
            focus_screen_ray_remesh_budget_reserve_used < 1 &&
            over_budget_reserves_used < 2 &&
            LastMeshSnapshotMs < kSnapshotBudgetMs;
        if (total_elapsed > MeshEmergeTotalBudgetMs &&
            !focus_first_mesh_budget_reserve_candidate &&
            !focus_screen_ray_remesh_budget_reserve_candidate)
        {
          trace_visible_schedule(3, 0);
          ++LastMeshDirtyScheduleSkipN;
          ++LastMeshDirtyScheduleSkipPipelineN;
          return Dirty.Pending().end();
        }
      }
      if (EnterGpuQuiesceDrain && EnterTerminalHeld.count(*it) > 0 &&
          HasDrawableGreedyMesh(*it) && !Dirty.IsPriorityRemesh(*it))
      {
        trace_visible_schedule(4, 0);
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipOtherN;
        return Dirty.RemoveAt(it);
      }
      if (CaptureStore.LightInputsPolicy() == MeshLightInputs::Baked &&
          EnterLitQuiesce && HasDrawableGreedyMesh(*it) &&
          !Dirty.IsPriorityRemesh(*it))
      {
        // Era49: keep FullyDark remesh Dirty under enter quiesce.
        if (ChunkHasFullyDarkFace(*it))
        {
          // fall through to schedule / PreferKick path
        }
        else
        {
          trace_visible_schedule(5, 0);
          ++LastMeshDirtyScheduleSkipN;
          ++LastMeshDirtyScheduleSkipOtherN;
          return Dirty.RemoveAt(it);
        }
      }
      // SoftDeferHeld: SoftDefer ON → SoftDefer owns (RemoveAt). SoftDefer
      // lifted under enter → erase Held keep Dirty.
      if (EnterLitQuiesce && SoftDeferHeld.count(*it) > 0 &&
          !ChunkHasFullyDarkFace(*it) && !Dirty.IsPriorityRemesh(*it))
      {
        const bool soft_still = ShouldDeferBakedMeshUntilLit(*it);
        if (soft_still)
        {
          trace_visible_schedule(6, 0);
          ++LastMeshDirtyScheduleSkipN;
          ++LastMeshDirtyScheduleSkipSoftDeferN;
          return Dirty.RemoveAt(it);
        }
        SoftDeferHeld.erase(*it);
      }
      if (AsyncBuilder->IsInFlight(*it))
      {
        trace_visible_schedule(7, 0);
        // SRBR-P0.2: enter FirstMesh hole — keep Dirty while Inflight owns
        // (do NOT Invalidate: that aborted heal every schedule tick → 233131
        // sticky (-1,3,-1) dirty=1 async forever). Cruise: RemoveAt as before.
        if (ShouldKeepEnterHoleDirtyDespiteInflight(
                ShouldForceEnterHoleDirty(EnterLitQuiesce,
                                          EnterGpuQuiesceDrain),
                HasDrawableGreedyMesh(*it)))
        {
          ++DirtyScheduleSkipInflightN;
          ++LastMeshDirtyScheduleSkipN;
          ++LastMeshDirtyScheduleSkipLockedN;
          return std::next(it);
        }
        // CheapRemesh C0: Inflight owns the chunk — erase Dirty so schedule
        // does not revisit every frame (dirty_revisit thrash). Supersede
        // mid-flight only via Active→RAA latch, not via leave-in-Dirty.
        ++DirtyScheduleSkipInflightN;
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipLockedN;
        if (ShouldLeaveInDirtyUnderPlForSchedule(leave_in_under_pl(*it),
                                                 HasDrawableGreedyMesh(*it)))
        {
          return std::next(it);
        }
        return Dirty.RemoveAt(it);
      }
      // ColdWall S0a: PendingGpu owns the chunk — mirror Inflight RemoveAt.
      if (IsPendingGpuApply(*it) || IsPendingGpuQueued(*it) ||
          IsPendingGpuKickedOrDispatched(*it))
      {
        // A draw-gated repair may be fully dark at the current field-light
        // revision, so ChunkHasStaleDarkFaces is false even though the slice
        // still has a prioritized LightRepair obligation. Finish its queued
        // GPU owner first; the draw gate remains closed until a later mesh is
        // actually publishable.
        const bool visible_repair_gpu_promoted =
            trace_visible_repair && HasDrawableGreedyMesh(*it) &&
            ChunkHasFullyDarkFace(*it) && IsPendingGpuQueued(*it) &&
            PreferKickPendingGpuQueued(*it);
        trace_visible_schedule(8, visible_repair_gpu_promoted ? 1u : 0u);
        // Phase 5.7R6: focus miss / holes — PreferKick + leave-in Dirty
        // (enter quiesce path); do not silent RemoveAt without kick progress.
        if ((EnterLitQuiesce || EnterGpuQuiesceDrain || StarveRemeshForHoles) &&
            !HasDrawableGreedyMesh(*it))
        {
          PreferKickPendingGpuQueued(*it);
          return std::next(it);
        }
        ++DirtyScheduleSkipInflightN;
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipLockedN;
        if (ShouldLeaveInDirtyUnderPlForSchedule(leave_in_under_pl(*it),
                                                 HasDrawableGreedyMesh(*it)))
        {
          return std::next(it);
        }
        return Dirty.RemoveAt(it);
      }
      if (!world.GetChunkManager().HasChunk(*it))
      {
        trace_visible_schedule(9, 0);
        // Era47/Era52: orphan Dirty under streaming freeze must not
        // sticky-block ring. FZ2.7-P10: under holes RemoveAt — leave-in thrash
        // inflated skip without drain.
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipOrphanN;
        if (EnterLitQuiesce || EnterGpuQuiesceDrain || StarveRemeshForHoles)
        {
          return Dirty.RemoveAt(it);
        }
        return Dirty.RemoveAt(it);
      }
      if (ShouldDeferBakedMeshUntilLit(*it))
      {
        const bool has_drawable = HasDrawableGreedyMesh(*it);
        int horiz = 999;
        bool in_focus = false;
        if (MeshFocusValid)
        {
          horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
          in_focus = horiz <= MeshFocusRadiusChunks;
        }
        // Phase 1b: ring≤2 FirstMesh is non-stealable under SoftDefer.
        // Phase 5.7R6: focus miss (StarveRemeshForHoles) always fallthrough.
        const bool near_ring_first_mesh =
            !has_drawable && horiz <= RelightFifoTrimProtectHoriz();
        const bool miss_or_focus = StarveRemeshForHoles || in_focus;
        // A42: LightRepair drawable remesh fallthrough under SoftDefer+PL.
        if (near_ring_first_mesh || StarveRemeshForHoles ||
            (EnterUnderfeetExitBlocked_ && horiz >= 0 && horiz <= 1) ||
            ShouldScheduleFirstMeshUnderSoftDefer(
                has_drawable, miss_or_focus, horiz,
                RelightFifoTrimProtectHoriz()) ||
            SoftDeferAllowsLightRepairRemesh(
                /*soft_defer_active=*/true, has_drawable,
                (Dirty.IsPriorityRemesh(*it) ||
                 (IsLightRepairRemesh && IsLightRepairRemesh(*it)))
                    ? VisualObligation::LightRepair
                    : VisualObligation::None,
                ChunkHasFullyDarkFace(*it), ChunkHasStaleDarkFaces(*it, world)))
        {
          // fall through to Capture/Enqueue
        }
        else
        {
          trace_visible_schedule(10, 0);
          if (Dirty.IsPriorityRemesh(*it))
          {
            ++LastMeshDirtyScheduleSkipN;
            ++LastMeshDirtyScheduleSkipSoftDeferN;
            return std::next(it);
          }
          const bool held = has_drawable || HoldSoftDeferFirstMesh(*it);
          ++LastMeshDirtyScheduleSkipN;
          ++LastMeshDirtyScheduleSkipSoftDeferN;
          // Outer SoftDefer: leave coord in Dirty (std::next) so revisit can
          // rotate after near-ring drains — do not RemoveAt-steal FM slots.
          // Phase 5.7R7.1: R7 RemoveAt beyond NearFov starved FM (manual
          // 153045 SoftDefer stuck / holes_frac↑) — restore leave-in.
          if (!held || (!has_drawable && horiz > kVisualStageNearFovHoriz))
          {
            return std::next(it);
          }
          return Dirty.RemoveAt(it);
        }
      }
      if (StarveRemeshForHoles && HasDrawableGreedyMesh(*it) &&
          !Dirty.IsPriorityRemesh(*it))
      {
        // Keep near-ring remesh for neighbor black-face repair beside holes.
        // G1/195525: FullyDark lit-ring remesh must schedule under hole starve.
        if (MeshFocusValid)
        {
          const int horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
          if (ShouldKeepRemeshUnderHoleStarve(
                  horiz, StarveRemeshKeepHoriz, kVisualStageLitDrawableHoriz,
                  ChunkHasStaleDarkFaces(*it, world),
                  ChunkHasFullyDarkFace(*it)))
          {
            // fall through to schedule
          }
          else
          {
            trace_visible_schedule(11, 0);
            ++LastMeshDirtyScheduleSkipN;
            ++LastMeshDirtyScheduleSkipRemeshStarveN;
            return Dirty.RemoveAt(it);
          }
        }
        else
        {
          ++LastMeshDirtyScheduleSkipN;
          ++LastMeshDirtyScheduleSkipRemeshStarveN;
          return Dirty.RemoveAt(it);
        }
      }
      if (Dirty.IsFirstMesh(*it) &&
          ShouldDeferNewCaptureEnqueue(first_mesh_cap))
      {
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipOtherN;
        return std::next(it);
      }
      const uint64_t source_revision = MeshRevisions.Current(*it);
      if (CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
      {
        uint8_t missing_faces = 0;
        for (int axis = 0; axis < 3; ++axis)
        {
          for (int sign = -1; sign <= 1; sign += 2)
          {
            const int face = axis * 2 + (sign > 0 ? 1 : 0);
            glm::ivec3 neighbor_coord = *it;
            neighbor_coord[axis] += sign;
            if (!world.GetChunkManager().GetChunk(neighbor_coord) &&
                !ChunkMeshSnapshot::IsKnownAirAbsentFaceNeighbor(
                    world, neighbor_coord, axis, sign))
            {
              missing_faces = static_cast<uint8_t>(missing_faces | (1u << face));
            }
          }
        }
        if (missing_faces != 0)
        {
          NoteFaceDebtOverlayMask(*it, missing_faces);
          note_snapshot_defer(SnapshotAcquireDeferReason::MissingNeighborFaces);
          ++LastMeshDirtyScheduleSkipN;
          ++LastMeshDirtyScheduleSkipSnapshotN;
          return std::next(it);
        }
      }
      const auto snap_t0 = std::chrono::high_resolution_clock::now();
      const SnapshotAcquireResult acquire =
          TryAcquireSnapshotForSchedule(world, registry, *it, source_revision);
      if (acquire.kind == SnapshotAcquireKind::PendingCapture)
      {
        trace_visible_schedule(12, 0);
        if (focus_first_mesh_budget_reserve_candidate)
        {
          ++focus_first_mesh_budget_reserve_used;
        }
        if (focus_screen_ray_remesh_budget_reserve_candidate)
        {
          ++focus_screen_ray_remesh_budget_reserve_used;
        }
        ++LastMeshPendingCaptureN_;
        return std::next(it);
      }
      if (acquire.kind == SnapshotAcquireKind::Deferred || !acquire.snapshot)
      {
        trace_visible_schedule(13, static_cast<uint8_t>(acquire.deferReason));
        if (acquire.deferReason ==
            SnapshotAcquireDeferReason::RefreshCountBudget)
        {
          if (Dirty.IsFirstMesh(*it))
          {
            ++LastMeshSnapshotFirstMeshRefreshDefersN_;
          }
          else
          {
            ++LastMeshSnapshotRemeshRefreshDefersN_;
          }
        }
        note_snapshot_defer(acquire.deferReason);
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipSnapshotN;
        // F3: budget=0 skips live refresh only — keep scanning the dirty ring.
        return std::next(it);
      }
      ChunkMeshSnapshot snapshot = std::move(*acquire.snapshot);
      if (snapshot.lightInputs == MeshLightInputs::PhysicalField &&
          snapshot.boundaryOverlay.missingNeighborFaces != 0)
      {
        LastMeshSnapshotMs +=
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - snap_t0)
                .count();
        NoteFaceDebtOverlayMask(*it,
                                snapshot.boundaryOverlay.missingNeighborFaces);
        note_snapshot_defer(SnapshotAcquireDeferReason::MissingNeighborFaces);
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipSnapshotN;
        return std::next(it);
      }
      // Flat capture already carries its actual geometry-only decision. Only
      // Full first publications need the additional light-settlement gate.
      if (snapshot.lightInputs == MeshLightInputs::Baked &&
          world.GetLightingConfigurationIdentity() !=
              static_cast<uint64_t>(LightingMode::Flat) &&
          Dirty.IsFirstMesh(*it) && !HasDrawableGreedyMesh(*it))
      {
        const UChunk *chunk = world.GetChunkManager().GetChunk(*it);
        const ChunkRenderDemandRecord *demand =
            GetRenderDemandStore().Find(*it);
        const bool current_demand =
            chunk && demand &&
            demand->world_epoch == CaptureStore.WorldEpoch() &&
            demand->incarnation == chunk->GetIncarnation();
        const auto catalog = registry.GetDefinitionsCatalogSnapshot();
        // Computation and publication are separate stages. A certified current
        // snapshot can be the first publication of its field; requiring an
        // earlier light publication creates preview -> remesh bootstrap debt.
        const bool light_can_publish_without_preview =
            snapshot.inputStampsValid &&
            (snapshot.certifiedPaddedLight ||
             world.GetLightingConfigurationIdentity() ==
                 static_cast<uint64_t>(LightingMode::Flat)) &&
            MeshCandidateMatchesSettledDemand(
                snapshot.InputsStillValid(world, CacheNeighborVisuallyDrawable,
                                          this),
                current_demand,
                LightSettlementMatchesCurrentCalculation(
                    demand, chunk, CaptureStore.WorldEpoch(), world, catalog),
                snapshot.sourceRevision, MeshRevisions.Current(*it),
                demand ? demand->desired_geom_rev : 0,
                snapshot.inputStamps[0].light,
                chunk ? chunk->GetLightFieldRevision() : 0,
                demand ? demand->settled_light_rev : 0,
                demand ? demand->desired_light_rev : 0);
        if (light_can_publish_without_preview &&
            demand->desired_light_rev > demand->published_light_rev &&
            IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
        {
          CubatariumLogInfo(
              "FirstMeshComputedLight",
              "certified_first_publication coord=(" + std::to_string(it->x) +
                  "," + std::to_string(it->y) + "," + std::to_string(it->z) +
                  ") source_geom=" + std::to_string(snapshot.sourceRevision) +
                  " source_light=" +
                  std::to_string(snapshot.inputStamps[0].light) +
                  " desired_light=" +
                  std::to_string(demand->desired_light_rev) +
                  " prior_published_light=" +
                  std::to_string(demand->published_light_rev));
        }
        // Absence of current per-slice settlement is not evidence that the
        // first mesh is safe to publish with raw zero light.
        snapshot.provisionalLightPreview = !light_can_publish_without_preview;
      }
      const double snapshot_acquire_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - snap_t0)
              .count();
      LastMeshSnapshotMs += snapshot_acquire_ms;
      if (snapshot_acquire_ms > 0.0)
      {
        constexpr double kSnapshotCostEmaAlpha = 0.20;
        CaptureSnapshotCostEmaMs_ = std::clamp(
            CaptureSnapshotCostEmaMs_ * (1.0 - kSnapshotCostEmaAlpha) +
                snapshot_acquire_ms * kSnapshotCostEmaAlpha,
            0.10, 8.0);
      }
      const bool force_cpu = CpuMeshRecovery.count(snapshot.coord) != 0;
      if (IsPublicationTraceChunk(snapshot.coord))
      {
        std::ostringstream message;
        message << "enqueue coord=(" << snapshot.coord.x << ","
                << snapshot.coord.y << "," << snapshot.coord.z
                << ") frame_epoch=" << MeshFocusFrameEpoch
                << " source_revision=" << snapshot.sourceRevision
                << " source_epoch=" << snapshot.sourceWorldEpoch
                << " certified_padded=" << snapshot.certifiedPaddedLight
                << " physical_snapshot=" << bool(snapshot.renderLight)
                << " provisional=" << snapshot.provisionalLightPreview
                << " unknown_mask="
                << UnknownGeometryInputMask(snapshot.inputStamps.data());
        CubatariumLogInfo("ChunkPublication", message.str());
      }
      const MeshEnqueueResult enqueue_result = TryScheduleCpuMesh(
          std::move(snapshot), registry, force_cpu);
      if (enqueue_result != MeshEnqueueResult::Accepted)
      {
        try
        {
          trace_visible_schedule(14, 0, static_cast<uint8_t>(enqueue_result));
        }
        catch (const std::bad_alloc &)
        {
        }
        ++LastMeshDirtyScheduleSkipN;
        return std::next(it);
      }
      if (focus_first_mesh_budget_reserve_candidate)
      {
        ++focus_first_mesh_budget_reserve_used;
      }
      if (focus_screen_ray_remesh_budget_reserve_candidate)
      {
        ++focus_screen_ray_remesh_budget_reserve_used;
      }
      try
      {
        trace_visible_schedule(
            15, focus_first_mesh_budget_reserve_candidate ? 1u : 0u);
      }
      catch (const std::bad_alloc &)
      {
        // Optional tracing cannot interrupt the ownership transfer.
      }
      if (Dirty.IsFirstMesh(*it))
      {
        ++LastMeshDirtyScheduleOkFmN;
      }
      else
      {
        ++LastMeshDirtyScheduleOkRemeshN;
      }
      it = Dirty.RemoveAt(it);
      ++scheduled;
      ++stats.Scheduled;
      if (count_overflow)
      {
        ++overflow_scheduled;
      }
      if (count_outside)
      {
        ++outside_focus_scheduled;
      }
      if (count_reserved)
      {
        ++reserved_focus_scheduled;
      }
      return it;
    };

    // Durable stale-light debt gets the repair slot first. It can bypass a
    // different blocked priority-remesh head, while still using the same
    // bounded try_schedule path and per-frame schedule cap.
    {
      std::vector<glm::ivec3> stale_light_remesh;
      stale_light_remesh.reserve(PendingStaleLightRemeshes_.size());
      for (const glm::ivec3 coord : PendingStaleLightRemeshes_)
      {
        const UChunk *chunk = world.GetChunkManager().GetChunk(coord);
        if (Dirty.Contains(coord) && chunk &&
            GetMeshedLightRevision(coord) < chunk->GetLightFieldRevision())
        {
          stale_light_remesh.push_back(coord);
        }
      }
      std::sort(
          stale_light_remesh.begin(), stale_light_remesh.end(),
          [this](glm::ivec3 a, glm::ivec3 b)
          {
            const auto key = [this](glm::ivec3 coord)
            {
              const int horizontal =
                  MeshFocusValid
                      ? MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk)
                      : 0;
              const int vertical =
                  MeshFocusValid ? MeshScheduleBudget::Axis(coord.y, MeshFocusGroundChunk.y)
                                 : 0;
              return std::tuple<int, int, int, int, int>{
                  horizontal, vertical, coord.x, coord.y, coord.z};
            };
            return key(a) < key(b);
          });

      bool stale_light_scheduled = false;
      const auto stale_limit = MeshScheduleBudget::Begin(Pass::Stale, stale_light_remesh.size());
      size_t stale_light_attempts = 0;
      for (const glm::ivec3 coord : stale_light_remesh)
      {
        if (scheduled >= pre_first_mesh_schedule_limit ||
            stale_light_attempts >= stale_limit)
        {
          break;
        }
        auto it = Dirty.FindPending(coord);
        if (it == Dirty.Pending().end())
        {
          continue;
        }
        ++stale_light_attempts;
        const int scheduled_before = scheduled;
        (void)try_schedule(it, /*count_outside=*/false,
                           /*count_overflow=*/false,
                           /*count_reserved=*/false);
        if (scheduled > scheduled_before)
        {
          ++remesh_scheduled;
          if (remesh_cap > 0)
          {
            --remesh_cap;
          }
          stale_light_scheduled = true;
          break;
        }
      }

      // Preserve the prior visible-repair lane if no stale-light debt used the
      // reserved slot. A bounded stale candidate scan can skip blocked owners.
      if (!stale_light_scheduled)
      {
        // Only the first priority ticket can use this retry. Borrow its key
        // before scheduling so the consumer may retire the linked node.
        const auto repairs = Dirty.PendingLane(false);
        if (repairs.size() && Dirty.IsPriorityRemesh(*repairs.begin()) &&
            MeshScheduleBudget::Begin(Pass::Priority, repairs.size()) &&
            scheduled < pre_first_mesh_schedule_limit)
        {
          const auto it = Dirty.FindPending(*repairs.begin());
          const int scheduled_before = scheduled;
          (void)try_schedule(it, /*count_outside=*/false,
                             /*count_overflow=*/false,
                             /*count_reserved=*/false);
          if (scheduled > scheduled_before)
          {
            ++remesh_scheduled;
            if (remesh_cap > 0)
              --remesh_cap;
          }
        }
      }
    }

    // Pass 1: FirstMeshQ prefix only (dual-queue: remesh never scanned here).
    seg_t0 = std::chrono::high_resolution_clock::now();
    // FZ2.7-P10: under holes PreferKick pending GPU in protect ring before new
    // FM Capture — finish slots, don't raise first_mesh_cap.
    if ((StarveRemeshForHoles || focus_missing_for_schedule) && MeshFocusValid)
    {
      int kicked = 0;
      constexpr int kMaxPreferKickFm = 4;
      for (auto it = Dirty.Pending().begin();
           it != Dirty.Pending().end() && kicked < kMaxPreferKickFm; ++it)
      {
        if (!Dirty.IsFirstMesh(*it))
        {
          break;
        }
        const int horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
        if (horiz > RelightFifoTrimProtectHoriz())
        {
          continue;
        }
        if (IsPendingGpuApply(*it) || IsPendingGpuQueued(*it))
        {
          if (PreferKickPendingGpuQueued(*it))
          {
            ++kicked;
          }
        }
      }
      constexpr int kMaxEmptyStuckKick = 2;
      int empty_kicked = 0;
      // FZ2.7-P12 A3: PreferKick SoftDeferHeld / empty placeholders in protect
      // ring (no UWorld telem — Cache only has UBlockWorld).
      // A29 U1: under focus miss, kick more SoftDefer empties per frame.
      const int empty_kick_cap =
          focus_missing_for_schedule ? 8 : kMaxEmptyStuckKick;
      // MaybeMarkDirtyAfterSoftDeferEmptyAvoid can move the current coord out
      // of SoftDeferHeld while enter-quiesce is active. Advance before calling
      // any kick path so erasing the current member cannot invalidate our
      // iterator.
      for (auto it = SoftDeferHeld.begin();
           it != SoftDeferHeld.end() && empty_kicked < empty_kick_cap;)
      {
        const glm::ivec3 stuck = *it++;
        if (HasDrawableGreedyMesh(stuck))
        {
          continue;
        }
        const int horiz = MeshScheduleBudget::Horizontal(stuck, MeshFocusGroundChunk);
        if (horiz > RelightFifoTrimProtectHoriz())
        {
          continue;
        }
        int age_frames = 15;
        const auto age_it = SoftDeferEmptyAvoidFrames.find(stuck);
        if (age_it != SoftDeferEmptyAvoidFrames.end())
        {
          age_frames = age_it->second;
        }
        const bool empty_placeholder = IsSoftDeferEmptyPlaceholder(
            HasGreedyMesh(stuck), HasDrawableGreedyMesh(stuck),
            Dirty.Contains(stuck),
            IsPendingGpuApply(stuck) || IsPendingGpuQueued(stuck),
            AsyncBuilder && AsyncBuilder->IsInFlight(stuck), true);
        if (!ShouldPreferKickSoftDeferEmptyStuck(
                empty_placeholder || IsSoftDeferHeld(stuck),
                focus_missing_for_schedule, IsPendingGpuQueued(stuck),
                age_frames, HasDrawableGreedyMesh(stuck)))
        {
          continue;
        }
        if (IsPendingGpuApply(stuck) || IsPendingGpuQueued(stuck))
        {
          if (PreferKickPendingGpuQueued(stuck))
          {
            ++empty_kicked;
          }
        }
        else if (StarveRemeshForHoles || focus_missing_for_schedule)
        {
          MaybeMarkDirtyAfterSoftDeferEmptyAvoid(stuck);
          ++empty_kicked;
        }
      }
    }
    // P4 / A29 U1: under focus miss, zero remesh schedule — VB remesh snapshot
    // was burning MeshSnapshotBudgetMs before FirstMesh closed holes (AF
    // fm~300). A42c: keep LightRepair Capture floor — remesh_cap=0 made A42b
    // reserve unreachable (ok_remesh=0 while sticky miss/holes; blacks stay
    // Published).
    if (miss_or_holes_starve)
    {
      remesh_cap = 0;
      if (!sched_adm.enforce_schedule_lanes)
      {
        first_mesh_cap = std::max(first_mesh_cap, 12);
      }
      LastFirstMeshScheduleEffectiveCap_ = first_mesh_cap;
      if (LightRepairCaptureReserveLeft > 0 && Dirty.GetRemeshCount() > 0 &&
          (!sched_adm.enforce_schedule_lanes || remesh_cap_from_admission > 0))
      {
        // Preserve the caller's dual-lane allocation. Raising this to the full
        // light-repair reserve here let remesh consume every schedule slot
        // before the FirstMesh pass under a growing no-drawable backlog.
        remesh_cap =
            std::min(LightRepairCaptureReserveLeft, remesh_cap_from_admission);
      }
      // The schedule-lane split also needs a capture-count split. Previously
      // LightRepair could reserve four refreshes while FirstMesh received only
      // the single residual refresh below. With a large FirstMesh queue this
      // made the advertised 12–16 FM schedule slots unreachable: every later
      // missing-mesh snapshot deferred on RefreshCountBudget. Keep one repair
      // refresh when both lanes have debt, and dedicate up to four available
      // refreshes to FirstMesh. When a sustained backlog of aged priority
      // remeshes exists inside the focus ring, preserve one extra repair
      // capture and lane slot so that visible stale geometry does not drain at
      // only one snapshot per tick. Keep the existing FirstMesh capture
      // reserve and total scheduling cap; the time budget remains
      // authoritative.
      if (Dirty.GetFirstMeshCount() > 0 && first_mesh_cap > 0)
      {
        constexpr uint64_t kPriorityRemeshFairAgeFrames = 30;
        constexpr int kAgedPriorityRemeshBacklogForExtraCapture = 4;
        int aged_priority_remesh_n = 0;
        if (MeshFocusValid)
        {
          const int priority_focus_radius = std::max(0, MeshFocusRadiusChunks);
          aged_priority_remesh_n = static_cast<int>(std::count_if(
              Dirty.PendingLane(false).begin(), Dirty.PendingLane(false).end(),
              [&](const glm::ivec3 &coord)
              {
                const int horizontal =
                    MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk);
                return Dirty.IsPriorityRemesh(coord) &&
                       Dirty.GetEnqueueAgeFrames(coord) >=
                           kPriorityRemeshFairAgeFrames &&
                       horizontal <= priority_focus_radius;
              }));
        }
        const int first_mesh_capture_need = std::min(
            std::max(0, 4 - FirstMeshCaptureReserveLeft), first_mesh_cap);
        const bool add_aged_priority_remesh_slot =
            aged_priority_remesh_n >=
                kAgedPriorityRemeshBacklogForExtraCapture &&
            remesh_cap_from_admission > 0 && !sched_adm.steal_remesh_to_fm &&
            LightRepairCaptureReserveLeft >= 2 &&
            CaptureRefreshBudgetLeft + LightRepairCaptureReserveLeft - 2 >=
                first_mesh_capture_need;
        const int miss_light_repair_capture_floor =
            add_aged_priority_remesh_slot ? 2 : 1;
        if (Dirty.GetRemeshCount() > 0)
        {
          if (LightRepairCaptureReserveLeft > miss_light_repair_capture_floor)
          {
            CaptureRefreshBudgetLeft +=
                LightRepairCaptureReserveLeft - miss_light_repair_capture_floor;
            LightRepairCaptureReserveLeft = miss_light_repair_capture_floor;
          }
        }
        else
        {
          CaptureRefreshBudgetLeft += LightRepairCaptureReserveLeft;
          LightRepairCaptureReserveLeft = 0;
        }

        constexpr int kMissFirstMeshCaptureReserveMax = 4;
        const int fm_capture_reserve =
            std::min({std::max(0, kMissFirstMeshCaptureReserveMax -
                                      FirstMeshCaptureReserveLeft),
                      first_mesh_cap, CaptureRefreshBudgetLeft});
        FirstMeshCaptureReserveLeft += fm_capture_reserve;
        CaptureRefreshBudgetLeft -= fm_capture_reserve;

        // The remesh schedule quota must track the reduced capture reserve too.
        if (Dirty.GetRemeshCount() > 0)
        {
          const int miss_remesh_lane_cap =
              add_aged_priority_remesh_slot
                  ? std::max(2, remesh_cap_from_admission)
                  : remesh_cap_from_admission;
          remesh_cap =
              std::min(miss_remesh_lane_cap, LightRepairCaptureReserveLeft);
        }
        else
        {
          remesh_cap = 0;
        }
      }
    }
    // G1-P1 / A11: under StaleVertexLight/FullyDark debt, spend remesh_schedule
    // snapshot attempts before FirstMesh walk burns MeshSnapshotBudgetMs.
    const int remesh_debt_proxy = WorkAdmission.protect_lit_settle_remesh
                                      ? 20
                                      : std::max(VisibleBlackFocusPressure_,
                                                 VisibleBlackNoTicketPressure_);
    // Debt itself is HoleDrain-class pressure: do not wait for holes telem
    // after SoftDefer/holes cleared while RemeshQ+StaleVertexLight remain
    // (P1b).
    const bool remesh_snap_holes =
        !focus_missing_for_schedule &&
        (StarveRemeshForHoles ||
         sched_adm.mode == MeshWorkAdmission::Mode::HoleDrain ||
         sched_adm.mode == MeshWorkAdmission::Mode::DeepBacklog ||
         remesh_debt_proxy >= 20);
    // A42c: under sticky miss, still run remesh snapshot slice for the LR
    // floor.
    const bool reserve_remesh_snap =
        (!focus_missing_for_schedule &&
         ShouldReserveRemeshSnapshotSlice(
             remesh_snap_holes, static_cast<int>(Dirty.GetRemeshCount()),
             remesh_debt_proxy)) ||
        (focus_missing_for_schedule && remesh_cap > 0 &&
         Dirty.GetRemeshCount() > 0);
    bool light_repair_only_under_miss =
        miss_or_holes_starve && remesh_cap > 0;
    // The miss-path capture split above protects FM refreshes from the earlier
    // LightRepair snapshot slice. Keep the pass order stable; the FirstMesh
    // reserve is consumed only by FirstMesh coordinates in TryAcquireSnapshot.
    auto schedule_remesh_snapshot_slice = [&]()
    {
      if (!reserve_remesh_snap || remesh_cap <= 0 ||
          Dirty.GetRemeshCount() == 0)
      {
        return;
      }
      // FullyDark FM fairness P0: leave snapshot residual for Pass1 FM when
      // FirstMesh queue is starved (same Capture owner; no N04 caps).
      const int dirty_fm_n = static_cast<int>(Dirty.GetFirstMeshCount());
      const bool fm_starved =
          IsFmConsumerStarved(dirty_fm_n, prior_mesh_dirty_schedule_ok_fm_n);
      const double slice_budget_anchor = LastMeshSnapshotMs;
      const auto remesh_slice_lane = Dirty.PendingLane(false);
      MeshScheduleBudget::Walk snapshot_walk(Pass::Snapshot,
                                             remesh_slice_lane.size());
      for (auto it = remesh_slice_lane.begin();
           it != remesh_slice_lane.end() && snapshot_walk.Next() &&
           scheduled < pre_first_mesh_schedule_limit &&
           remesh_scheduled < remesh_cap;)
      {
        // A42c: miss floor is LightRepair / FullyDark Published remesh only —
        // do not reopen A29 U1 hinterland (stale-lit hinterland remesh).
        if (light_repair_only_under_miss && !has_baked_geometry_debt(*it) &&
            !((Dirty.IsPriorityRemesh(*it) ||
               (IsLightRepairRemesh && IsLightRepairRemesh(*it))) ||
              ChunkHasFullyDarkFace(*it) || ChunkHasStaleDarkFaces(*it, world)))
        {
          ++it;
          continue;
        }
        if (LastMeshSnapshotMs >= kSnapshotBudgetMs)
        {
          ++LastMeshSnapshotDeferStats.ScheduleTimeBudget;
          break;
        }
        const double remesh_slice_ms =
            std::max(0.0, LastMeshSnapshotMs - slice_budget_anchor);
        if (ShouldStopRemeshSnapshotForFmResidual(
                fm_starved, dirty_fm_n, remesh_scheduled, remesh_cap,
                remesh_slice_ms, kSnapshotBudgetMs))
        {
          break;
        }
        if (AsyncBuilder->GetInFlightCount() >= max_pipeline)
        {
          break;
        }
        const int scheduled_before = scheduled;
        auto next = try_schedule(it, false, false, false);
        if (next == Dirty.Pending().end())
        {
          break;
        }
        if (scheduled > scheduled_before)
        {
          ++remesh_scheduled;
        }
        it = next;
      }
    };
    // G1-P1 / A11: fixed order — remesh snapshot under debt, then FirstMesh.
    // A29 U1: under focus miss remesh_cap=0 / reserve_remesh_snap=false, so
    // remesh slice is a no-op and FirstMesh gets the full MeshSnapshotBudgetMs.
    // Dual-lane admission owns FM/Remesh caps — no ad-hoc
    // first_mesh_cap=min(1).
    schedule_remesh_snapshot_slice();
    LastScheduleLaneFmN_ = first_mesh_cap;
    LastScheduleLaneRemeshN_ = remesh_cap;
    LastScheduleLaneStarveReason_ = sched_adm.dual_lane_starve_reason;
    if (MeshFocusValid && first_mesh_cap > 0 &&
        (focus_missing_for_schedule || first_mesh_consumer_starved))
    {
      // Keep new holes urgent, but let an older in-focus FirstMesh pass newer
      // arrivals while prior-tick FM service is below its four-item floor.
      // Pixel-ray gaps appeared for settled, non-air chunks at queue ages 13–20
      // and indexes 11–36, before the old 48-frame promotion threshold.
      constexpr uint64_t kFirstMeshFairAgeFrames = 12;
      Dirty.PrioritizeAgedNearHorizontal(
          MeshFocusGroundChunk, MeshFocusRadiusChunks, kFirstMeshFairAgeFrames);
    }
    const auto can_schedule_more = [&]() -> bool
    {
      return scheduled < max_schedule_per_frame &&
             AsyncBuilder->GetInFlightCount() < max_pipeline &&
             LastMeshSnapshotMs < kSnapshotBudgetMs;
    };
    if (MeshFocusValid && first_mesh_cap > 0 && can_schedule_more())
    {
      // A concrete ray hit must also be serviced before its first publication.
      // ColumnFlow admission is not an executor for an already-queued slice.
      // Borrow at most two existing FM slots and four attempts; every normal
      // snapshot, pipeline, time, source and light gate still applies.
      const auto ray_limit = MeshScheduleBudget::Begin(Pass::Ray, Dirty.GetFirstMeshCount());
      std::vector<glm::ivec3> ray_first_mesh;
      for (const auto coord : Dirty.PendingLane(true))
      {
        if (Dirty.IsScreenRayFirstMesh(coord) &&
            MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk) <=
                MeshFocusRadiusChunks &&
            !HasDrawableGreedyMesh(coord))
        {
          ray_first_mesh.push_back(coord);
          if (ray_first_mesh.size() == ray_limit)
            break;
        }
      }
      int ray_first_mesh_scheduled = 0;
      for (const auto coord : ray_first_mesh)
      {
        if (ray_first_mesh_scheduled >= 2 ||
            scheduled >= max_schedule_per_frame ||
            reserved_focus_scheduled >= first_mesh_cap)
          break;
        auto it = Dirty.FindPending(coord);
        if (it == Dirty.Pending().end() || !Dirty.IsFirstMesh(coord))
          continue;
        const int scheduled_before = scheduled;
        const auto next = try_schedule(it, false, false, true);
        if (scheduled > scheduled_before)
          ++ray_first_mesh_scheduled;
        if (next == Dirty.Pending().end())
          break;
      }
      // Spend at most two existing FirstMesh slots on directly forward h3-h7
      // holes seen by renderer ray probes. This is a placement reservation
      // inside the current cap; try_schedule still owns every admission budget.
      const float forward_length = std::sqrt(MeshForwardXz.x * MeshForwardXz.x +
                                             MeshForwardXz.y * MeshForwardXz.y);
      if (forward_length >= 0.01f && can_schedule_more() &&
          reserved_focus_scheduled < first_mesh_cap)
      {
        const float forward_x = MeshForwardXz.x / forward_length;
        const float forward_z = MeshForwardXz.y / forward_length;
        constexpr int kForwardReserveAcceptedLimit = 2;
        const auto forward_limit = MeshScheduleBudget::Begin(Pass::Forward, Dirty.GetCount());
        constexpr int kForwardReserveMinHoriz = 3;
        constexpr int kForwardReserveMaxHoriz = 7;
        constexpr int kForwardReserveVerticalBand = 3;
        constexpr float kForwardReserveMinDot = 0.5f;
        int forward_reserve_scheduled = 0;
        size_t scanned_first_mesh = 0;
        for (auto it = Dirty.Pending().begin();
             it != Dirty.Pending().end() && Dirty.IsFirstMesh(*it) &&
             scanned_first_mesh < forward_limit &&
             forward_reserve_scheduled < kForwardReserveAcceptedLimit &&
             scheduled < max_schedule_per_frame &&
             reserved_focus_scheduled < first_mesh_cap;)
        {
          ++scanned_first_mesh;
          const int64_t dx = int64_t(it->x) - MeshFocusGroundChunk.x;
          const int64_t dz = int64_t(it->z) - MeshFocusGroundChunk.z;
          const int64_t horiz = std::max(std::abs(dx), std::abs(dz));
          const int vertical = MeshScheduleBudget::Axis(it->y, MeshFocusGroundChunk.y);
          const float horizontal_length =
              std::sqrt(static_cast<float>(dx) * static_cast<float>(dx) +
                        static_cast<float>(dz) * static_cast<float>(dz));
          const float forward_dot = horizontal_length > 0.0f
                                        ? (static_cast<float>(dx) * forward_x +
                                           static_cast<float>(dz) * forward_z) /
                                              horizontal_length
                                        : -1.0f;
          if (horiz < kForwardReserveMinHoriz ||
              horiz >
                  std::min(kForwardReserveMaxHoriz, MeshFocusRadiusChunks) ||
              vertical > kForwardReserveVerticalBand ||
              forward_dot < kForwardReserveMinDot || HasDrawableGreedyMesh(*it))
          {
            ++it;
            continue;
          }

          const int scheduled_before = scheduled;
          first_mesh_forward_reserve_candidate = true;
          auto next = try_schedule(it, false, false, true);
          first_mesh_forward_reserve_candidate = false;
          if (next == Dirty.Pending().end())
          {
            break;
          }
          if (scheduled > scheduled_before)
          {
            ++forward_reserve_scheduled;
          }
          it = next;
        }
      }

      int outer_soft_defer_skips = 0;
      constexpr int kMaxOuterSoftDeferSkips = 32;
      MeshScheduleBudget::Walk first_walk(Pass::First, Dirty.GetCount());
      for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end() && first_walk.Next() &&
                                    can_schedule_more() &&
                                    reserved_focus_scheduled < first_mesh_cap;)
      {
        if (!Dirty.IsFirstMesh(*it))
        {
          break; // Dual-Q: remesh suffix — stop Pass1 walk (Phase 1b
                 // early-stop)
        }
        const int dx = MeshScheduleBudget::Axis(it->x, MeshFocusGroundChunk.x);
        const int dz = MeshScheduleBudget::Axis(it->z, MeshFocusGroundChunk.z);
        const int horiz = std::max(dx, dz);
        // At entry a fixed prefix can wait indefinitely for neighbors beyond
        // the data currently available. Keep the ordinary skip limit outside
        // RD, but visit the remaining required slices in this bounded walk.
        // try_schedule still enforces the time, pipeline and capture budgets.
        if (outer_soft_defer_skips >= kMaxOuterSoftDeferSkips &&
            horiz > RenderDistanceChunks)
        {
          ++it;
          continue;
        }
        // A drawable mesh with an unpublished geometry desire is still owed a
        // rebuild: pass-1's unconditional HasDrawableGreedyMesh skip left
        // such entries unscheduled forever (the demand attempt churned
        // created->cancelled while the published stale mesh showed holes —
        // World_245 void witness: (10,4,19) des_g=6 pub_g=5, voxel march
        // hits solid leaves with water drawn behind the missing faces).
        bool drawable_with_geom_debt = false;
        if (HasDrawableGreedyMesh(*it))
        {
          if (const ChunkRenderDemandRecord *rec =
                  GetRenderDemandStore().Find(*it))
          {
            drawable_with_geom_debt =
                rec->desired_geom_rev > rec->published_geom_rev;
          }
        }
        const bool outside = horiz > MeshFocusRadiusChunks;
        const bool overflow = MeshScheduleMaxHorizontalDist >= 0 &&
                              horiz > MeshScheduleMaxHorizontalDist;
        if ((outside && (!CanStartLeadingMesh(
                              LeadingMeshMotion, focus_missing_for_schedule,
                              outside_focus_cap - outside_focus_scheduled,
                              MeshScheduleOverflowPerFrame - overflow_scheduled,
                              MeshScheduleMaxHorizontalDist, MeshFocusRadiusChunks,
                              MeshFocusGroundChunk, *it, MeshForwardXz) ||
                         HasDrawableGreedyMesh(*it))) ||
            (HasDrawableGreedyMesh(*it) && !drawable_with_geom_debt))
        {
          ++LastMeshDirtyScheduleSkipOutsideFocusFmN;
          ++it;
          continue;
        }
        const int scheduled_before = scheduled;
        const int skip_before = LastMeshDirtyScheduleSkipN;
        auto next = try_schedule(it, outside, outside && overflow, true);
        if (next == Dirty.Pending().end())
        {
          break;
        }
        if (scheduled == scheduled_before &&
            LastMeshDirtyScheduleSkipN > skip_before &&
            horiz > kVisualStageNearFovHoriz)
        {
          ++outer_soft_defer_skips;
          if (outer_soft_defer_skips >= kMaxOuterSoftDeferSkips &&
              !EnterGpuQuiesceDrain)
          {
            break; // avoid thrash-walking entire FirstMeshQ for skip telem
          }
        }
        it = next;
      }
    }

    // Pass 1b: reserved rear-hemisphere focus slots so MeshForwardBias cannot
    // leave unfinished columns behind the camera (manual 220707).
    if (MeshFocusValid && rear_focus_cap > 0 && MeshForwardBiasK > 0.0f &&
        can_schedule_more())
    {
      const float flen = std::sqrt(MeshForwardXz.x * MeshForwardXz.x +
                                   MeshForwardXz.y * MeshForwardXz.y);
      if (flen >= 0.01f)
      {
        const float fx = MeshForwardXz.x / flen;
        const float fz = MeshForwardXz.y / flen;
        MeshScheduleBudget::Walk rear_walk(Pass::Rear, Dirty.GetCount());
        for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end() && rear_walk.Next() &&
                                      scheduled < max_schedule_per_frame &&
                                      rear_focus_scheduled < rear_focus_cap;)
        {
          const int dx = MeshScheduleBudget::Axis(it->x, MeshFocusGroundChunk.x);
          const int dz = MeshScheduleBudget::Axis(it->z, MeshFocusGroundChunk.z);
          const int horiz = std::max(dx, dz);
          if (horiz > MeshFocusRadiusChunks)
          {
            ++it;
            continue;
          }
          const float tdx = static_cast<float>(int64_t(it->x) - MeshFocusGroundChunk.x);
          const float tdz = static_cast<float>(int64_t(it->z) - MeshFocusGroundChunk.z);
          const float tlen = std::sqrt(tdx * tdx + tdz * tdz);
          if (tlen < 0.01f || (tdx / tlen) * fx + (tdz / tlen) * fz >= -0.05f)
          {
            ++it;
            continue;
          }
          const int scheduled_before = scheduled;
          auto next = try_schedule(it, false, false, false);
          if (next == Dirty.Pending().end())
          {
            break;
          }
          if (scheduled > scheduled_before)
          {
            ++rear_focus_scheduled;
          }
          it = next;
        }
      }
    }

    // If Pass 1 (FirstMesh) had zero schedulable chunks (e.g. only outer-ring
    // missing neighbors remained) while WorkAdmission allowed remesh work, do
    // not leave required remeshes starved at remesh_cap == 0.
    if (LastMeshDirtyScheduleOkFmN == 0 && scheduled < max_schedule_per_frame &&
        remesh_cap < remesh_cap_from_admission && Dirty.GetRemeshCount() > 0)
    {
      remesh_cap = std::max(remesh_cap, remesh_cap_from_admission);
      if (!StarveRemeshForHoles)
      {
        light_repair_only_under_miss = false;
      }
    }

    RequeueDeferredRemesh(remesh_cap);
    const auto coord_horiz = [this](const glm::ivec3 &c) -> int
    {
      if (!MeshFocusValid)
      {
        return 999;
      }
      return MeshScheduleBudget::Horizontal(c, MeshFocusGroundChunk);
    };
    const auto skip_defer_lit_ring = [this,
                                      &coord_horiz](const glm::ivec3 &c) -> bool
    {
      if (!Fz2DeferGated_)
      {
        return ShouldSkipDeferRemeshForLitRingFullyDark(
            coord_horiz(c), ChunkHasFullyDarkFace(c));
      }
      return ShouldSkipDeferRemeshUnderVbHealPressure(
          coord_horiz(c), ChunkHasFullyDarkFace(c), EnterFovLitPressure_,
          VisibleBlackNoTicketPressure_, kVisualStageLitDrawableHoriz, 12,
          VisibleBlackFocusPressure_, VbFocusStableFrames_);
    };
    // Phase 5.7R7: cap remesh candidate walk — stop after scan_cap probes so
    // Dirty~500 cannot burn dirty_tick when schedule already progressing.
    const size_t remesh_scan_cap = DirtyRemeshScanCap(max_schedule_per_frame);
    // G1-P1: remesh snapshot slice already spent — skip remesh suffix walk that
    // would thrash FirstMesh prefix and inflate skip_snapshot.
    const bool remesh_slice_done =
        reserve_remesh_snap && remesh_scheduled >= remesh_cap &&
        LastMeshSnapshotMs >= kSnapshotBudgetMs * 0.5;
    // Walk RemeshQ directly when Pass 1 already handled in-focus FirstMeshQ so
    // blocked outer-halo FirstMesh entries cannot exhaust remesh_scan_cap
    // before Pass 2 ever reaches RemeshQ.
    const bool walk_remesh_first = MeshFocusValid && first_mesh_cap > 0;
    const std::array<bool, 2> pass2_lanes =
        walk_remesh_first ? std::array<bool, 2>{false, true}
                          : std::array<bool, 2>{true, false};
    MeshScheduleBudget::Walk remesh_walk(Pass::Remesh, Dirty.GetCount());
    for (const bool lane_is_first_mesh : pass2_lanes)
    {
      if (remesh_slice_done || scheduled >= max_schedule_per_frame ||
          AsyncBuilder->GetInFlightCount() >= max_pipeline ||
          LastMeshSnapshotMs >= kSnapshotBudgetMs)
      {
        break;
      }
      if (lane_is_first_mesh &&
          (reserve_remesh_snap ||
           (walk_remesh_first && outside_focus_scheduled >= outside_focus_cap)))
      {
        continue;
      }
      if (!lane_is_first_mesh && remesh_scheduled >= remesh_cap &&
          CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
      {
        continue;
      }
      size_t remesh_scanned = 0;
      const auto pass2_lane = Dirty.PendingLane(lane_is_first_mesh);
      for (auto it = pass2_lane.begin();
           it != pass2_lane.end() && remesh_walk.Next() &&
           scheduled < max_schedule_per_frame;)
      {
        if (reserve_remesh_snap && Dirty.IsFirstMesh(*it))
        {
          ++it;
          continue;
        }
        if (++remesh_scanned > remesh_scan_cap && scheduled > 0 &&
            !StarveRemeshForHoles && !focus_missing_for_schedule)
        {
          break;
        }
      if (AsyncBuilder->GetInFlightCount() >= max_pipeline)
      {
        break;
      }
      if (LastMeshSnapshotMs >= kSnapshotBudgetMs)
      {
        ++LastMeshSnapshotDeferStats.ScheduleTimeBudget;
        break;
      }
      // Era47: enter lit-quiesce — drop lit drawable remesh Dirty (gate
      // blocker). Era49: keep FullyDark drawable Dirty until lit GPU commit.
      if (EnterGpuQuiesceDrain && EnterTerminalHeld.count(*it) > 0 &&
          HasDrawableGreedyMesh(*it) && !Dirty.IsPriorityRemesh(*it))
      {
        it = Dirty.RemoveAt(it);
        continue;
      }
      if (CaptureStore.LightInputsPolicy() == MeshLightInputs::Baked &&
          EnterLitQuiesce && HasDrawableGreedyMesh(*it) &&
          !ChunkHasFullyDarkFace(*it) && !Dirty.IsPriorityRemesh(*it))
      {
        it = Dirty.RemoveAt(it);
        continue;
      }
      if (EnterLitQuiesce && SoftDeferHeld.count(*it) > 0 &&
          !ChunkHasFullyDarkFace(*it) && !Dirty.IsPriorityRemesh(*it))
      {
        it = Dirty.RemoveAt(it);
        continue;
      }
      if (AsyncBuilder->IsInFlight(*it))
      {
        // CheapRemesh C0: Inflight owns the chunk — erase Dirty (same as
        // FirstMesh schedule path). Leave-in-Dirty caused dirty_revisit thrash.
        ++DirtyScheduleSkipInflightN;
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipPipelineN;
        if (leave_in_under_pl(*it))
        {
          ++it;
          continue;
        }
        it = Dirty.RemoveAt(it);
        continue;
      }
      // ColdWall S0a: PendingGpu owns the chunk — mirror Inflight RemoveAt.
      if (IsPendingGpuApply(*it) || IsPendingGpuQueued(*it) ||
          IsPendingGpuKickedOrDispatched(*it))
      {
        ++DirtyScheduleSkipInflightN;
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipPipelineN;
        if (leave_in_under_pl(*it))
        {
          ++it;
          continue;
        }
        it = Dirty.RemoveAt(it);
        continue;
      }
      // D1c: when drain-first left schedule=1 under miss, never spend it on
      // remesh. G1-P1: remesh snapshot slice under debt may use that slot.
      if (!reserve_remesh_snap && focus_missing_for_schedule &&
          max_schedule_per_frame <= 1 && HasDrawableGreedyMesh(*it) &&
          !Dirty.IsPriorityRemesh(*it))
      {
        // Admission pressure does not fulfill a physical geometry edit.
        // Keep its queue owner and age until a remesh slot is available.
        if (CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField ||
            has_baked_geometry_debt(*it))
        {
          ++it;
          continue;
        }
        // ColdWall S0c: remesh starve under miss — erase Dirty (not leave-in).
        it = Dirty.RemoveAt(it);
        continue;
      }
      // F2: remesh quota separate from FirstMesh under HoleDrain/Deep.
      const bool is_remesh = HasDrawableGreedyMesh(*it);
      // A42c: miss floor is LightRepair / FullyDark Published remesh only.
      if (is_remesh && light_repair_only_under_miss && !has_baked_geometry_debt(*it) &&
          !Dirty.IsPriorityRemesh(*it) &&
          !((Dirty.IsPriorityRemesh(*it) ||
             (IsLightRepairRemesh && IsLightRepairRemesh(*it))) ||
            ChunkHasFullyDarkFace(*it) || ChunkHasStaleDarkFaces(*it, world)))
      {
        if (CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
        {
          ++it;
          continue;
        }
        if (!skip_defer_lit_ring(*it) && !DeferRemeshCoord(*it))
        {
          ++it;
          continue;
        }
        it = Dirty.RemoveAt(it);
        continue;
      }
      if (is_remesh && remesh_scheduled >= remesh_cap)
      {
        // Dual-queue: remesh suffix is contiguous after FirstMesh — stop walk.
        // ColdPL-2A: defer over-cap remesh (not leave-in revisit churn).
        if (!Dirty.IsFirstMesh(*it))
        {
          if (Dirty.IsPriorityRemesh(*it) || CaptureStore.LightInputsPolicy() ==
                                                 MeshLightInputs::PhysicalField)
          {
            ++it;
            continue;
          }
          if (!skip_defer_lit_ring(*it) && !DeferRemeshCoord(*it))
          {
            ++it;
            continue;
          }
          it = Dirty.RemoveAt(it);
          continue;
        }
        ++it;
        continue;
      }
      bool outside_focus = false;
      bool schedule_overflow = false;
      if (MeshFocusValid)
      {
        const int dx = MeshScheduleBudget::Axis(it->x, MeshFocusGroundChunk.x);
        const int dz = MeshScheduleBudget::Axis(it->z, MeshFocusGroundChunk.z);
        const int horiz = std::max(dx, dz);
        if (MeshScheduleMaxHorizontalDist >= 0 &&
            horiz > MeshScheduleMaxHorizontalDist)
        {
          if (overflow_scheduled >= MeshScheduleOverflowPerFrame)
          {
            ++it;
            continue;
          }
          schedule_overflow = true;
        }
        if (horiz > MeshFocusRadiusChunks)
        {
          outside_focus = true;
          // Compaction: drop far remesh only (never missing) when Dirty
          // flooded.
          const size_t dirty_n = Dirty.GetCount();
          const int in_flight =
              AsyncBuilder ? AsyncBuilder->GetInFlightCount() : 0;
          const int drop_horiz = (dirty_n > 400 || in_flight >= 32)
                                     ? MeshFocusRadiusChunks
                                     : MeshScheduleBudget::OuterRadius(MeshFocusRadiusChunks);
          if (dirty_n > 400 && GreedyCache.find(*it) != GreedyCache.end() &&
              horiz > drop_horiz && !Dirty.IsPriorityRemesh(*it))
          {
            it = Dirty.RemoveAt(it);
            continue;
          }
          int outside_cap = outside_focus_cap;
          if (StarveOutsideFocusMesh)
          {
            // Empty SoftDefer placeholders are FirstMesh (!Drawable), not
            // remesh.
            const bool missing = !HasDrawableGreedyMesh(*it);
            // MaxOutside==0 must stay hard zero (idle remesh). Old remesh
            // fallback to 1 fed CancelOutside discard storms.
            outside_cap =
                missing ? outside_focus_cap : (outside_focus_cap > 0 ? 1 : 0);
          }
          if (outside_focus_scheduled >= outside_cap)
          {
            if (is_remesh && HasDrawableGreedyMesh(*it) &&
                !Dirty.IsPriorityRemesh(*it))
            {
              if (!skip_defer_lit_ring(*it))
              {
                ++LastMeshDirtyScheduleSkipOutsideFocusFmN;
                if (DeferRemeshCoord(*it))
                  it = Dirty.RemoveAt(it);
                else
                  ++it;
              }
              else
              {
                ++it;
              }
            }
            else
            {
              ++it;
            }
            continue;
          }
        }
      }
      if (!world.GetChunkManager().HasChunk(*it))
      {
        // Keep briefly for in-flight commits; prune far ghosts so Dirty cannot
        // plateau forever on never-loaded seamed neighbors.
        if (MeshFocusValid)
        {
          const int dx = MeshScheduleBudget::Axis(it->x, MeshFocusGroundChunk.x);
          const int dz = MeshScheduleBudget::Axis(it->z, MeshFocusGroundChunk.z);
          const int horiz = std::max(dx, dz);
          if (horiz > MeshFocusRadiusChunks + 2)
          {
            ++LastMeshDirtyScheduleSkipOrphanN;
            it = Dirty.RemoveAt(it);
            continue;
          }
        }
        ++it;
        continue;
      }
      if (ShouldDeferBakedMeshUntilLit(*it))
      {
        const bool has_drawable = HasDrawableGreedyMesh(*it);
        bool in_focus = false;
        int horiz = 999;
        if (MeshFocusValid)
        {
          horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
          in_focus = horiz <= MeshFocusRadiusChunks;
        }
        const bool miss_or_focus = StarveRemeshForHoles || in_focus;
        if (ShouldScheduleFirstMeshUnderSoftDefer(
                has_drawable, miss_or_focus, horiz,
                RelightFifoTrimProtectHoriz()) ||
            SoftDeferAllowsLightRepairRemesh(
                /*soft_defer_active=*/true, has_drawable,
                (Dirty.IsPriorityRemesh(*it) ||
                 (IsLightRepairRemesh && IsLightRepairRemesh(*it)))
                    ? VisualObligation::LightRepair
                    : VisualObligation::None,
                ChunkHasFullyDarkFace(*it), ChunkHasStaleDarkFaces(*it, world)))
        {
          // Era22 I-S1 / A42: fall through to schedule FirstMesh or
          // LightRepair.
        }
        else
        {
          if (Dirty.IsPriorityRemesh(*it))
          {
            ++LastMeshDirtyScheduleSkipN;
            ++LastMeshDirtyScheduleSkipSoftDeferN;
            ++it;
            continue;
          }
          if (!has_drawable && !HoldSoftDeferFirstMesh(*it))
          {
            ++it;
            continue;
          }
          ++LastMeshDirtyScheduleSkipSoftDeferN;
          it = Dirty.RemoveAt(it);
          continue;
        }
      }
      if (StarveRemeshForHoles && HasDrawableGreedyMesh(*it) &&
          !Dirty.IsPriorityRemesh(*it))
      {
        // Keep near-ring remesh for neighbor black-face repair beside holes.
        // G1/195525: FullyDark lit-ring remesh must schedule under hole starve.
        if (MeshFocusValid)
        {
          const int horiz = MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
          if (!ShouldKeepRemeshUnderHoleStarve(
                  horiz, StarveRemeshKeepHoriz, kVisualStageLitDrawableHoriz,
                  ChunkHasStaleDarkFaces(*it, world),
                  ChunkHasFullyDarkFace(*it)))
          {
            ++LastMeshDirtyScheduleSkipRemeshStarveN;
            it = Dirty.RemoveAt(it);
            continue;
          }
        }
        else
        {
          ++LastMeshDirtyScheduleSkipRemeshStarveN;
          it = Dirty.RemoveAt(it);
          continue;
        }
      }
      if (Dirty.IsFirstMesh(*it) &&
          ShouldDeferNewCaptureEnqueue(first_mesh_cap))
      {
        ++it;
        continue;
      }
      const uint64_t source_revision = MeshRevisions.Current(*it);
      if (CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
      {
        uint8_t missing_faces = 0;
        for (int axis = 0; axis < 3; ++axis)
        {
          for (int sign = -1; sign <= 1; sign += 2)
          {
            const int face = axis * 2 + (sign > 0 ? 1 : 0);
            glm::ivec3 neighbor_coord = *it;
            neighbor_coord[axis] += sign;
            if (!world.GetChunkManager().GetChunk(neighbor_coord) &&
                !ChunkMeshSnapshot::IsKnownAirAbsentFaceNeighbor(
                    world, neighbor_coord, axis, sign))
            {
              missing_faces = static_cast<uint8_t>(missing_faces | (1u << face));
            }
          }
        }
        if (missing_faces != 0)
        {
          NoteFaceDebtOverlayMask(*it, missing_faces);
          note_snapshot_defer(SnapshotAcquireDeferReason::MissingNeighborFaces);
          ++LastMeshDirtyScheduleSkipN;
          ++LastMeshDirtyScheduleSkipSnapshotN;
          ++it;
          continue;
        }
      }
      const bool count_as_remesh = HasDrawableGreedyMesh(*it);
      const auto snap_t0 = std::chrono::high_resolution_clock::now();
      const SnapshotAcquireResult acquire =
          TryAcquireSnapshotForSchedule(world, registry, *it, source_revision);
      if (acquire.kind == SnapshotAcquireKind::PendingCapture)
      {
        ++LastMeshPendingCaptureN_;
        ++it;
        continue;
      }
      if (acquire.kind == SnapshotAcquireKind::Deferred || !acquire.snapshot)
      {
        if (acquire.deferReason ==
            SnapshotAcquireDeferReason::RefreshCountBudget)
        {
          if (Dirty.IsFirstMesh(*it))
          {
            ++LastMeshSnapshotFirstMeshRefreshDefersN_;
          }
          else
          {
            ++LastMeshSnapshotRemeshRefreshDefersN_;
          }
        }
        note_snapshot_defer(acquire.deferReason);
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipSnapshotN;
        // F3: budget=0 skips live refresh only — keep scanning the dirty ring.
        ++it;
        continue;
      }
      ChunkMeshSnapshot snapshot = std::move(*acquire.snapshot);
      if (snapshot.lightInputs == MeshLightInputs::PhysicalField &&
          snapshot.boundaryOverlay.missingNeighborFaces != 0)
      {
        LastMeshSnapshotMs +=
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - snap_t0)
                .count();
        NoteFaceDebtOverlayMask(*it,
                                snapshot.boundaryOverlay.missingNeighborFaces);
        note_snapshot_defer(SnapshotAcquireDeferReason::MissingNeighborFaces);
        ++LastMeshDirtyScheduleSkipN;
        ++LastMeshDirtyScheduleSkipSnapshotN;
        ++it;
        continue;
      }
      LastMeshSnapshotMs +=
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - snap_t0)
              .count();
      const uint64_t submitted_revision = snapshot.sourceRevision;
      const bool force_cpu = CpuMeshRecovery.count(snapshot.coord) != 0;
      if (TryScheduleCpuMesh(std::move(snapshot), registry, force_cpu) != MeshEnqueueResult::Accepted)
      {
        ++LastMeshDirtyScheduleSkipN;
        ++it;
        continue;
      }
      if (Dirty.IsFirstMesh(*it))
      {
        ++LastMeshDirtyScheduleOkFmN;
        if (MeshFocusValid && UJobStageTrace::VisualBlackTraceEnabled())
        {
          VisualBlackTraceRecord trace{};
          trace.sample_kind = 21;
          trace.cx = it->x;
          trace.cy = it->y;
          trace.cz = it->z;
          trace.focus_cx = MeshFocusGroundChunk.x;
          trace.focus_cz = MeshFocusGroundChunk.z;
          trace.frame_epoch = MeshFocusFrameEpoch;
          trace.frontier_horiz_distance_chunks =
              MeshScheduleBudget::Horizontal(*it, MeshFocusGroundChunk);
          trace.frontier_vertical_distance_chunks =
              MeshScheduleBudget::Axis(it->y, MeshFocusGroundChunk.y);
          trace.mesh_dirty_queue_age_frames = Dirty.GetEnqueueAgeFrames(*it);
          trace.desired_geom_rev = submitted_revision;
          try
          {
            UJobStageTrace::NoteVisualBlack(trace);
          }
          catch (const std::bad_alloc &)
          {
          }
        }
      }
      it = Dirty.RemoveAt(it);
      ++scheduled;
      ++stats.Scheduled;
      if (count_as_remesh)
      {
        ++remesh_scheduled;
        ++LastMeshDirtyScheduleOkRemeshN;
      }
      if (schedule_overflow)
      {
        ++overflow_scheduled;
      }
      if (outside_focus)
      {
        ++outside_focus_scheduled;
      }
      }
    }
    const int retry_scheduled = RetryPendingCaptures(
        world, registry, std::max(1, MeshDeliveryBudget::Sum(max_schedule_per_frame, -scheduled)),
        scheduled);
    stats.Scheduled += retry_scheduled;
    LastMeshDirtyScheduleOkN = scheduled;
    LastMeshDirtyScheduleMs += take_seg_ms();
    if (InstancesDirty)
    {
      InstancesDirty = false;
    }
    if (mesh_data_changed)
    {
      GreedyBatchesDirty = true;
      CrossBatchesDirty = true;
    }
    BumpMeshRevisionIfNeeded();
    if (Render.GpuPackedMeshing && GetPendingGpuAppliesCount() != 0)
    {
      const double tick_elapsed =
          std::chrono::duration<double, std::milli>(
              std::chrono::high_resolution_clock::now() - dirty_tick_t0)
              .count();
      const double remain =
          std::max(0.0, MeshEmergeTotalBudgetMs - tick_elapsed);
      if (remain > 0.0)
      {
        const MeshWorkAdmission &adm = WorkAdmission;
        const size_t pending_n = PendingGpuApplies.size();
        double gpu_budget = std::min(remain, MeshEmergeTotalBudgetMs *
                                                 adm.gpu_budget_frac * 0.7);
        int gpu_max = std::max(
            2, std::max(max_drain_per_frame, max_schedule_per_frame) / 2);
        if (!PendingCaptureReady_.empty() || GetFmDirtyGpuWatchMaxAge() > 6)
        {
          gpu_budget = std::max(gpu_budget, MeshEmergeTotalBudgetMs * 0.4);
          gpu_max = std::max(gpu_max, 8);
        }
        if (adm.mode != MeshWorkAdmission::Mode::Normal && remain > 1.0)
        {
          gpu_max = std::max(gpu_max, std::min(adm.gpu_apply_max, 16));
          gpu_budget = std::max(
              gpu_budget, std::min(remain, MeshEmergeTotalBudgetMs * 0.5));
        }
        else if (pending_n >= 12 && remain > 1.0)
        {
          gpu_max = std::max(gpu_max, 12);
          gpu_budget = std::max(
              gpu_budget, std::min(remain, MeshEmergeTotalBudgetMs * 0.5));
        }
        const int gpu_done = ProcessPendingGpuMeshes(world, registry, gpu_max,
                                                     gpu_budget, stats);
        LastMeshDirtyGpuN += gpu_done;
        if (gpu_done > 0)
        {
          mesh_data_changed = true;
          GreedyBatchesDirty = true;
          CrossBatchesDirty = true;
        }
      }
    }
    LastMeshDirtyGpuMs += take_seg_ms();
    LastRebuildTickStats = stats;
    LastMeshDirtyTickMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - dirty_tick_t0)
            .count();
    CaptureDirtyRevisitSnapshot();
    LastMeshCaptureStoreHitN += CaptureStore.LastStoreHitN();
    LastMeshCaptureStoreMissN += CaptureStore.LastStoreMissN();
    CaptureStore.ResetStoreHitCounters();
    if (CaptureWorker && WorkerCaptureEnabled_)
    {
      CaptureWorker->PumpUntilIdle(std::chrono::milliseconds(2));
      DrainCaptureWorkerCommits(world, &registry);
      int end_retry_scheduled = 0;
      const int end_retry_budget =
          ComputeCaptureRetryBudget(max_schedule_per_frame, scheduled);
      RetryPendingCaptures(world, registry, end_retry_budget,
                           end_retry_scheduled);
      stats.Scheduled += end_retry_scheduled;
      scheduled += end_retry_scheduled;
      LastMeshDirtyScheduleOkN = scheduled;
      AgePendingCaptureEntries();
    }
    if (MeshFocusValid && UJobStageTrace::VisualBlackTraceEnabled())
    {
      EmitDirtyTickForensicTraces(world, scheduled, max_schedule_per_frame,
                                  first_mesh_cap_base, first_mesh_cap,
                                  pre_first_mesh_schedule_limit, max_pipeline,
                                  kSnapshotBudgetMs, dirty_tick_t0);
    }
    return stats;
  }

  if (!skip_gpu_consume)
    stats.Completed +=
        DrainGeometryAwaitingLight(world, registry, max_drain_per_frame);
  int rebuilt = 0;
  const int sync_budget = MeshScheduleBudget::SyncCap(max_drain_per_frame, max_schedule_per_frame);
  // The existing visit budget covers both lanes. A retained ticket advances
  // its lane's cursor so an unavailable prefix cannot monopolize future ticks.
  // Copy only those visits: publication callbacks can mutate or retire lanes.
  const size_t count = MeshScheduleBudget::Begin(Pass::Sync, Dirty.GetCount(), sync_budget);
  const size_t remesh_share = (count + static_cast<size_t>(SynchronousDirtyRemeshNext_)) / 2;
  const size_t reserved_remesh = std::min(Dirty.GetRemeshCount(), remesh_share);
  const size_t first_mesh_count = std::min(Dirty.GetFirstMeshCount(), count - reserved_remesh);
  const size_t remesh_count = count - first_mesh_count;
  using Ticket = UChunkDirtySet::SyncTicket;
  std::array<Ticket, 2> following{};
  std::vector<Ticket> sync_candidates;
  try
  {
    sync_candidates.reserve(count);
    const auto append = [&](size_t lane, size_t visits) {
      if (!visits)
        return;
      auto next = Dirty.SyncStart(lane == 0, {SynchronousDirtyNext_[lane], SynchronousDirtyCursor_[lane]});
      for (size_t n = 0; n < visits; ++n)
      {
        sync_candidates.push_back(next);
        next = Dirty.SyncNext(next);
      }
      following[lane] = next;
    };
    append(0, first_mesh_count);
    append(1, remesh_count);
  }
  catch (const std::bad_alloc &)
  {
    sync_candidates.clear();
  }
  const auto delivery_reset = MeshDeliveryReset_;
  size_t first_mesh_visited = 0, remesh_visited = 0;
  for (size_t visit = 0; visit < sync_candidates.size(); ++visit)
  {
    if (SynchronousMeshDelivery_ || BakedMeshFollowUp_ || ApplyingBakedMeshFollowUp_)
      break;
    const bool visit_remesh = first_mesh_visited == first_mesh_count ||
        (SynchronousDirtyRemeshNext_ && remesh_visited < remesh_count);
    const size_t candidate_index = visit_remesh ? first_mesh_count + remesh_visited++
                                                : first_mesh_visited++;
    const auto ticket = sync_candidates[candidate_index];
    const auto coord = ticket.coord;
    if (Dirty.SyncCurrent(!visit_remesh, ticket))
    {
      if (IsGeometryAwaitingLight(coord))
      {
        Dirty.Erase(coord);
      }
      else
      {
        LastApplyWasRetainedPrior_ = false;
        const auto result = TryRebuildSynchronousChunk(world, registry, coord);
        if (delivery_reset != MeshDeliveryReset_ ||
            result == SynchronousRebuildResult::DeferredBatch)
          break;
        if (result == SynchronousRebuildResult::Processed)
        {
          ClearSatisfiedScreenRayRepairPin(coord);
          ++rebuilt;
          ++stats.SyncRebuilt;
          if (!LastApplyWasRetainedPrior_)
            ++stats.Completed;
        }
      }
    }
    const size_t lane_end = visit_remesh ? count : first_mesh_count;
    const auto next = candidate_index + 1 < lane_end
        ? sync_candidates[candidate_index + 1] : following[visit_remesh];
    SynchronousDirtyNext_[visit_remesh] = next.coord;
    SynchronousDirtyCursor_[visit_remesh] = next.admission;
    SynchronousDirtyRemeshNext_ = !visit_remesh;
  }
  LastMeshDirtySyncN += rebuilt;
  LastMeshDirtySyncMs += take_seg_ms();
  if (InstancesDirty)
  {
    InstancesDirty = false;
  }
  if (rebuilt > 0)
  {
    GreedyBatchesDirty = true;
    CrossBatchesDirty = true;
  }
  BumpMeshRevisionIfNeeded();
  LastRebuildTickStats = stats;
  LastMeshDirtyTickMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::high_resolution_clock::now() - dirty_tick_t0)
          .count();
  CaptureDirtyRevisitSnapshot();
  return stats;
}

void UChunkMeshCache::RebuildChunk(const UBlockWorld &world,
                                 UBlockRegistry &registry,
                                 glm::ivec3 chunkCoord, bool physical_publication)
{
  const UChunk *chunk = world.GetChunkManager().GetChunk(chunkCoord);
  if (!chunk)
  {
    Dirty.Erase(chunkCoord);
    Cache.erase(chunkCoord);
    EraseGreedyChunk(chunkCoord);
    PendingMeshRevisionBump = true;
    InstancesDirty = true;
    GreedyBatchesDirty = true;
    CrossBatchesDirty = true;
    return;
  }
  if (Render.GreedyMeshing)
  {
    std::unordered_map<BlockId, GreedyMeshBatch> byBlockId;
    if ((physical_publication && HasInflightMeshBuild(chunkCoord)) ||
        MeshRevisions.Current(chunkCoord) == 0)
      InvalidateInFlightMeshBuild(chunkCoord, MeshRevisionBumpReason::InvalidateSynchronousBuild);
    // Sysreset v2: sync rebuild must see BoundaryOverlay (heal sticky faces).
    // Publication/demand revisions use the registry's work generation. Content
    // and light provenance remain in the independently validated snapshot;
    // their hash is not comparable to an admitted mesh-work revision.
    const uint64_t sync_rev = MeshRevisions.Current(chunkCoord);
    const auto sync_catalog = registry.GetDefinitionsCatalogSnapshot();
    const auto sync_epoch = CaptureStore.WorldEpoch();
    const auto sync_capture_generation = CaptureStore.CapturePolicyGeneration();
    const auto captured_inputs = world.GetChunkManager().GetInputRevision();
    ChunkMeshSnapshot sync_snap = ChunkMeshSnapshot::Capture(
        world, chunkCoord, sync_rev, CacheNeighborVisuallyDrawable, this,
        CaptureStore.LightInputsPolicy());
    sync_snap.sourceWorldEpoch = sync_epoch;
    sync_snap.sourceCaptureGeneration = sync_capture_generation;
    if (sync_snap.lightInputs == MeshLightInputs::PhysicalField &&
        sync_snap.boundaryOverlay.missingNeighborFaces != 0)
    {
      NoteFaceDebtOverlayMask(chunkCoord,
                              sync_snap.boundaryOverlay.missingNeighborFaces);
      Dirty.MarkDirtyPriority(chunkCoord);
      LastApplyWasRetainedPrior_ = true;
      return;
    }
    std::unique_ptr<MeshBuildResult> synchronous_result;
    if (physical_publication)
      synchronous_result = std::make_unique<MeshBuildResult>();
    auto *const backend = MesherBackend && !CpuMeshRecovery.count(chunkCoord) ? MesherBackend : nullptr;
    const auto quads = backend ? backend->BuildChunkMesh(sync_snap, registry, sync_catalog.get())
                               : UGreedyMesher::BuildChunkMesh(sync_snap, registry, sync_catalog.get());
    for (const GreedyQuad &q : quads)
    {
      GreedyMeshBatch &batch = byBlockId[q.Id];
      batch.blockId = q.Id;
      batch.Transparent = registry.IsTransparent(q.Id);
      batch.AlphaCutout =
          registry.GetRenderStyle(q.Id) == BlockRenderStyle::Cutout;
      const size_t base_vertex = batch.vertices.size();
      AppendGreedyQuad(q, chunkCoord, batch.vertices, batch.indices);
      for (size_t i = base_vertex; i < batch.vertices.size(); ++i)
      {
        GreedyMeshVertex &vertex = batch.vertices[i];
        ApplyVertexLight(vertex, q.LightPacked);
        const bool top_face = q.axis == 1 && q.faceSign > 0;
        // Material response mask only. Regional, time-varying wetness is
        // applied at draw time so weather changes do not rebuild chunk meshes.
        vertex.wetness = top_face ? 0.15f : 0.05f;
      }
    }
    std::vector<GreedyMeshBatch> new_batches;
    new_batches.reserve(byBlockId.size());
    for (auto &pair : byBlockId)
    {
      pair.second.blockId = pair.first;
      new_batches.push_back(std::move(pair.second));
    }
    if (physical_publication)
    {
      auto &result = *synchronous_result;
      result.coord = chunkCoord;
      result.sourceRevision = sync_rev;
      result.sourceWorldEpoch = sync_epoch;
      result.sourceCaptureGeneration = sync_snap.sourceCaptureGeneration;
      result.lightInputs = sync_snap.lightInputs;
      result.InputStamps = sync_snap.inputStamps;
      result.InputLightHaloSignatures = sync_snap.lightHaloSignatures;
      result.InputStampsValid = sync_snap.inputStampsValid;
      result.CertifiedPaddedLight = sync_snap.certifiedPaddedLight;
      result.InputCatalog = sync_catalog;
      result.GeometryInputs = sync_snap.GeometryRenderInputs(sync_catalog);
      result.RenderLight = sync_snap.renderLight;
      result.BoundaryOverlay = sync_snap.boundaryOverlay;
      result.ProvisionalLightPreview = sync_snap.provisionalLightPreview;
      result.batches = std::move(new_batches);
      CollectCrossInstancesFromSnapshot(sync_snap, registry, sync_catalog.get(),
                                        result.crossCenters);
      result.SynchronousStorageSample = ObserveSynchronousGreedyStorage(
          sync_snap, backend, quads, byBlockId, result.batches, result.crossCenters, true);
      // The completed result is ready to own delivery before the Dirty owner
      // and any previous legacy backing are released.
      SynchronousMeshDelivery_ = std::move(synchronous_result);
      Dirty.Erase(chunkCoord);
      Cache.erase(chunkCoord);
      return;
    }
    const bool defer_until_lit = ShouldDeferBakedMeshUntilLit(chunkCoord);
    // Match CommitGpuMeshResult: empty SoftDefer placeholders (HasGreedy,
    // !Drawable / GpuQuadCount=0) must NOT count as had_lit_mesh — otherwise
    // place Immediate rejects dark rebuild and forever keeps undrawn (184035).
    const bool had_mesh = HasDrawableGreedyMesh(chunkCoord);
    const bool had_lit_mesh = had_mesh && ChunkHasLitDrawableFace(chunkCoord);
    const bool had_live_lit_gpu =
        ChunkHasLiveGpuDraw(chunkCoord) && ChunkHasLitDrawableFace(chunkCoord);
    const bool new_cpu_has_dark_face = BatchesHaveFullyDarkFace(new_batches);
    const bool new_cpu_has_lit_drawable_face =
        BatchesHaveLitDrawableFace(new_batches);
    const bool new_dark =
        new_cpu_has_dark_face && !new_cpu_has_lit_drawable_face;
    const int prior_lit_age_ms = GetPriorLitHoldAgeMs(chunkCoord);
    const UChunk *source_chunk = world.GetChunkManager().GetChunk(chunkCoord);
    const ChunkRenderDemandRecord *slice_demand =
        GetRenderDemandStore().Find(chunkCoord);
    const uint64_t current_incarnation = ChunkIncarnationAt(world, chunkCoord);
    const bool demand_identity_current =
        source_chunk && slice_demand &&
        slice_demand->world_epoch == CaptureStore.WorldEpoch() &&
        slice_demand->incarnation == current_incarnation;
    const uint64_t current_geom_rev = MeshRevisions.Current(chunkCoord);
    const bool settled_current_dark_candidate =
        new_dark && sync_snap.inputStampsValid &&
        sync_snap.InputsStillValid(world, CacheNeighborVisuallyDrawable,
                                   this) &&
        (!sync_snap.boundaryOverlay.active ||
         sync_snap.boundaryOverlay.missingNeighborFaces == 0) &&
        MeshCandidateMatchesSettledDemand(
            true, demand_identity_current,
            LightSettlementMatchesCurrentCalculation(
                slice_demand, source_chunk, CaptureStore.WorldEpoch(), world,
                registry.GetDefinitionsCatalogSnapshot()),
            current_geom_rev, current_geom_rev,
            slice_demand ? slice_demand->desired_geom_rev : 0,
            sync_snap.inputStamps[0].light,
            source_chunk ? source_chunk->GetLightFieldRevision() : 0,
            slice_demand ? slice_demand->settled_light_rev : 0,
            slice_demand ? slice_demand->desired_light_rev : 0);
    const bool current_flat_geometry_candidate =
        new_dark &&
        world.GetLightingConfigurationIdentity() ==
            static_cast<uint64_t>(LightingMode::Flat) &&
        sync_snap.lightInputs == MeshLightInputs::Baked &&
        sync_snap.inputStampsValid &&
        sync_catalog == registry.GetDefinitionsCatalogSnapshot() &&
        sync_snap.InputsStillValid(world, CacheNeighborVisuallyDrawable, this) &&
        (!slice_demand || demand_identity_current) &&
        sync_rev != 0 && sync_rev == current_geom_rev &&
        sync_rev >= (slice_demand ? slice_demand->desired_geom_rev : 0);
    // First mesh (!had_mesh): never SoftDefer-reject dark place — otherwise
    // side-wall / far-focus edits stay invisible until Capture clears the gate.
    if (ShouldRejectDarkMeshCommit(new_dark, defer_until_lit && had_mesh,
                                   had_lit_mesh, had_live_lit_gpu,
                                   prior_lit_age_ms) &&
        !settled_current_dark_candidate && !current_flat_geometry_candidate)
    {
      bool requeue = false;
      // SoftDefer+had_mesh: wait MarkRelit (no Dirty thrash — manual 195432).
      if (ShouldRetainPriorLitOverUnlitCandidate(had_lit_mesh, had_live_lit_gpu,
                                                 true, prior_lit_age_ms))
      {
        NotePriorLitHold(chunkCoord);
      }
      else if (ShouldPublishedEmptyAfterPriorLitExpire(
                   had_lit_mesh, had_live_lit_gpu, new_dark, prior_lit_age_ms))
      {
        // Sysreset v3: expire → PublishedEmpty + FaceDebt, not dark Replace.
        ClearPriorLitHoldAge(chunkCoord);
        NoteFaceDebt(chunkCoord);
        requeue = true;
      }
      else
      {
        ClearPriorLitHoldAge(chunkCoord);
      }
      if (requeue || ShouldMarkDirtyAfterDarkSoftDeferReject(/*remesh_after_apply=*/false,
                                                             had_mesh))
        MarkDirtyPriority(chunkCoord);
      else
        Dirty.Erase(chunkCoord);
      LastApplyWasRetainedPrior_ = true;
      return;
    }
    ClearPriorLitHoldAge(chunkCoord);
    const auto prior_mesh = GreedyCache.find(chunkCoord);
    const MeshPublishRevs prior_revs = prior_mesh != GreedyCache.end()
        ? prior_mesh->second.PublishRevs : MeshPublishRevs{};
    // Era15 TD-ARCH-049: publish CPU batches before FreeChunk (MeshResidency).
    const bool had_gpu_resident = prior_mesh != GreedyCache.end() &&
                                  prior_mesh->second.GpuResident && GpuPipeline;
    const bool had_gpu_drawable = had_gpu_resident && prior_mesh->second.GpuQuadCount > 0;
    size_t new_vertex_count = 0;
    bool new_cpu_drawable = false;
    for (const GreedyMeshBatch &b : new_batches)
    {
      new_vertex_count += b.vertices.size();
      if (!b.vertices.empty() && !b.indices.empty())
      {
        new_cpu_drawable = true;
      }
    }
    // Era20 I-M3: SoftDefer/empty Immediate must not FreeChunk live GPU
    // drawable.
    if (ShouldKeepPriorGpuOnEmptyCpuReplace(had_gpu_drawable,
                                            new_cpu_drawable) &&
        (defer_until_lit || SoftDeferHeld.count(chunkCoord) > 0))
    {
      if (EnterLitQuiesce && !defer_until_lit)
      {
        if (ShouldAvoidEmptyPublishOverPriorLit(had_live_lit_gpu, had_lit_mesh,
                                                had_gpu_resident,
                                                GetPriorLitHoldAgeMs(chunkCoord)))
        {
          NoteSoftDeferEmptyPublishAvoided(chunkCoord);
          ++MeshReplaceHoleAvoided;
          NotePriorLitHold(chunkCoord);
          Dirty.Erase(chunkCoord);
          LastApplyWasRetainedPrior_ = true;
          return;
        }
        SoftDeferHeld.erase(chunkCoord);
        // fall through — publish intentional empty after SoftDefer lift
      }
      else
      {
        ++MeshReplaceHoleAvoided;
        MarkDirtyPriority(chunkCoord);
        LastApplyWasRetainedPrior_ = true;
        return;
      }
    }
    // Era24 I-E1 / Era32 I-L3: SoftDefer empty Immediate — keep GpuResident.
    if ((defer_until_lit || SoftDeferHeld.count(chunkCoord) > 0) &&
        !new_cpu_drawable)
    {
      if (EnterLitQuiesce && !defer_until_lit)
      {
        if (ShouldAvoidEmptyPublishOverPriorLit(had_live_lit_gpu, had_lit_mesh,
                                                had_gpu_resident,
                                                GetPriorLitHoldAgeMs(chunkCoord)))
        {
          NoteSoftDeferEmptyPublishAvoided(chunkCoord);
          ++MeshReplaceHoleAvoided;
          NotePriorLitHold(chunkCoord);
          Dirty.Erase(chunkCoord);
          LastApplyWasRetainedPrior_ = true;
          return;
        }
        SoftDeferHeld.erase(chunkCoord);
        RemeshAfterApply.erase(chunkCoord);
        // fall through to publish intentional empty
      }
      else if (EnterLitQuiesce)
      {
        SoftDeferHeld.erase(chunkCoord);
        RemeshAfterApply.erase(chunkCoord);
        MarkDirtyPriority(chunkCoord);
        LastApplyWasRetainedPrior_ = true;
        return;
      }
      else
      {
        const bool inserted = TryEmplaceGreedyChunk(chunkCoord).second;
        if (!TryHoldSoftDeferEmptyResult(chunkCoord))
        {
          if (inserted)
            EraseGreedyChunk(chunkCoord);
          LastApplyWasRetainedPrior_ = true;
          return;
        }
        if (IsPendingGpuApply(chunkCoord) &&
            ShouldPreferKickPendingGpuAfterLitKeep(
                had_lit_mesh && had_gpu_drawable, /*new_mesh_fully_dark=*/true))
        {
          PreferKickPendingGpuQueued(chunkCoord);
        }
        if (had_gpu_resident)
        {
          ++MeshReplaceHoleAvoided;
          MaybeMarkDirtyAfterSoftDeferEmptyAvoid(chunkCoord, /*consuming_dirty=*/true);
          LastApplyWasRetainedPrior_ = true;
          return;
        }
        // Era39: keep HasGreedy sticky — do not erase GreedyCache (flash).
        MaybeMarkDirtyAfterSoftDeferEmptyAvoid(chunkCoord, /*consuming_dirty=*/true);
        LastApplyWasRetainedPrior_ = true;
        return;
      }
    }
    // A32 S3: ValidatePublicationCandidate BEFORE assigning Immediate batches.
    // A34: observational dark ≠ LightInvalid.
    {
      ArtifactManifest got{};
      ArtifactManifest expected{};
      got.source_geom_rev = sync_rev;
      got.source_light_rev = chunk->GetLightFieldRevision();
      expected = got;
      ClearObservationalDarkFromLightValid(got, expected);
      PublicationEpochs draw{};
      draw.artifact_generation = sync_rev;
      PublicationEpochs live{};
      live.artifact_generation = prior_revs.geom_rev;
      const PublicationValidation pub_v =
          ValidatePublicationCandidate(got, expected, draw, live);
      if (!PublicationCandidateAccepted(pub_v))
      {
        NotePublicationRejectClass(pub_v, PubRejectLightInvalidN,
                                   PubRejectSourceMismatchN, PubRejectOtherN);
        if (kChunkDemandShadow())
        {
          UChunkRenderDemandStore &demand = GetRenderDemandStore();
          demand.BindIdentity(chunkCoord, CaptureStore.WorldEpoch(),
                              ChunkIncarnationAt(world, chunkCoord));
          const uint64_t attempt_id = DemandActiveAttemptId(demand, chunkCoord);
          demand.NoteInstallResult(chunkCoord, InstallResult::RejectedRetryable,
                                   prior_revs.geom_rev,
                                   prior_revs.light_rev, attempt_id);
          JobStageSpan span{};
          span.cx = chunkCoord.x;
          span.cy = chunkCoord.y;
          span.cz = chunkCoord.z;
          span.stage = JobStage::Published;
          span.outcome = static_cast<uint8_t>(InstallResult::RejectedRetryable);
          span.attempt_id = attempt_id;
          span.source_geom_rev = sync_rev;
          span.source_light_rev = chunk->GetLightFieldRevision();
          (void)StampChunkRenderDemandTrace(span, demand, chunkCoord);
          UJobStageTrace::Note(span);
        }
        MarkDirtyPriority(chunkCoord);
        LastApplyWasRetainedPrior_ = true;
        return;
      }
    }
    const auto sync_geometry_inputs =
        sync_catalog == registry.GetDefinitionsCatalogSnapshot()
            ? sync_snap.GeometryRenderInputs(sync_catalog)
            : SectionGeometryRenderInputs{};
    std::unordered_map<BlockId, std::vector<CrossInstanceGpu>>
        sync_cross_centers;
    CollectCrossInstancesFromSnapshot(sync_snap, registry, sync_catalog.get(),
                                      sync_cross_centers);
    std::optional<SectionNoSurfaceProof> no_surface;
    if (PrepareRenderLight && !new_cpu_drawable &&
        !HasCrossInstances(sync_cross_centers))
      no_surface = UGreedyMesher::CaptureNoSurface(world, chunkCoord, registry,
                                                   sync_catalog);
    std::shared_ptr<SectionRenderLightBinding> prepared_light;
    if (!TryPrepareRenderLight(
            sync_snap.sourceWorldEpoch,
            sync_snap.inputStampsValid ? &sync_snap.inputStamps : nullptr,
            sync_geometry_inputs, sync_snap.renderLight, false, prepared_light,
            no_surface ? &*no_surface : nullptr))
    {
      MarkDirtyPriority(chunkCoord);
      LastApplyWasRetainedPrior_ = true;
      return;
    }

    // Preparing a binding can call back into the cache. Revalidate before
    // touching any publication or an iterator into it.
    const UChunk *current = world.GetChunkManager().GetChunk(chunkCoord);
    if (BakedMeshFollowUp_ || ApplyingBakedMeshFollowUp_ || !current ||
        current->GetIncarnation() != current_incarnation ||
        MeshRevisions.Current(chunkCoord) != current_geom_rev ||
        !MeshCaptureOwnerStillCurrent(world, sync_epoch, sync_capture_generation,
                                      sync_snap.lightInputs) ||
        sync_catalog != registry.GetDefinitionsCatalogSnapshot() ||
        captured_inputs != world.GetChunkManager().GetInputRevision())
    {
      LastApplyWasRetainedPrior_ = true;
      return;
    }
    const auto light_revision = current->GetLightFieldRevision();
    const uint64_t material_stamp = [&] {
      std::vector<uint16_t> ids;
      ids.reserve(new_batches.size());
      for (const auto &batch : new_batches)
        ids.push_back(static_cast<uint16_t>(batch.blockId));
      return MeshPublishMaterialStamp(ids.data(), ids.size());
    }();
    const bool intentional_empty = new_vertex_count == 0 && !defer_until_lit &&
                                   SoftDeferHeld.count(chunkCoord) == 0;
    const bool underfeet_lease =
        MeshFocusValid &&
        MeshScheduleBudget::Horizontal(chunkCoord, MeshFocusGroundChunk) <= 1;
    const int gpu_keep_horiz =
        MeshFocusValid
            ? MeshScheduleBudget::Horizontal(chunkCoord, MeshFocusGroundChunk)
            : 999;
    const int gpu_keep_ring =
        std::max({MeshFocusRadiusChunks, kVisualStageLitDrawableHoriz,
                  RelightFifoTrimProtectHoriz()});
    // Era21 I-R1: keep live GPU until BindCommitted (PendingReplace).
    // Underfeet: retain on intentional empty (no PreferKick).
    // P4: vis/keep ring also keeps until Bind.
    // LitRing: lit GpuPacked keep-until-replace.
    // Edit visibility: this Immediate path only produced CPU batches. Keeping
    // the old packed slot "until BindCommitted" leaves the previous geometry on
    // screen forever when no packed replacement is queued (traced: chunk drawn
    // at content revision 4096 while 4099 was published, nothing pending), so
    // a dig/place stayed invisible although the world data changed. A lit,
    // drawable CPU result has no hole/flicker risk: show it now.
    const bool show_new_cpu_now =
        had_gpu_drawable && new_cpu_drawable && !new_dark && !defer_until_lit;
    const bool keep_packed = !show_new_cpu_now &&
        ShouldDeferFreeChunkUntilPackedReplace(had_gpu_drawable,
                                               new_cpu_drawable) &&
        (!intentional_empty ||
         ShouldRetainUnderfeetGpuOnEmptyReplace(
             underfeet_lease, had_gpu_drawable, intentional_empty) ||
         ShouldKeepPackedDrawUntilBind(had_gpu_drawable, gpu_keep_horiz,
                                       gpu_keep_ring, false) ||
         ShouldKeepLitPackedUntilBind(had_lit_mesh && had_gpu_drawable,
                                      gpu_keep_horiz, gpu_keep_ring, false));
    const auto storage_sample = ObserveSynchronousGreedyStorage(
        sync_snap, backend, quads, byBlockId, new_batches, sync_cross_centers, false);
    // Reserve every publication index and proof before replacing any drawable.
    const auto [vertex_count, added_count] = GreedyVertexCountByChunk.try_emplace(chunkCoord, 0);
    auto mesh = GreedyCache.end();
    bool added_mesh = false;
    bool added_geometry_dirty = false;
    try
    {
      if (!keep_packed)
        added_geometry_dirty = GeometryDirtyChunks.insert(chunkCoord).second;
      const auto entry = TryEmplaceGreedyChunk(chunkCoord);
      mesh = entry.first;
      added_mesh = entry.second;
      RecordPublishedGeomStamps(
          mesh->second, sync_snap.inputStampsValid ? &sync_snap.inputStamps : nullptr,
          sync_geometry_inputs, sync_snap.renderLight, no_surface ? &*no_surface : nullptr,
          sync_snap.sourceWorldEpoch);
    }
    catch (...)
    {
      if (added_mesh)
        EraseGreedyChunk(chunkCoord);
      if (added_geometry_dirty)
        GeometryDirtyChunks.erase(chunkCoord);
      if (added_count)
        GreedyVertexCountByChunk.erase(vertex_count);
      throw;
    }

    auto &chunkMesh = mesh->second;
    if (prior_revs.geom_rev == 0)
      ++PubAcceptFirstPublishN;
    for (auto &batch : new_batches)
      batch.renderLightBinding = prepared_light;
    chunkMesh.RenderLightBinding = std::move(prepared_light);
    chunkMesh.batches.swap(new_batches);
    ++GreedyCacheContentEpoch_;
    chunkMesh.crossCenters.swap(sync_cross_centers);
    chunkMesh.CpuHasDarkFace = new_cpu_has_dark_face;
    chunkMesh.CpuHasLitDrawableFace = new_cpu_has_lit_drawable_face;
    chunkMesh.ProvisionalLightPreview = false;
    chunkMesh.PublishRevs = {sync_rev, light_revision, material_stamp};
    chunkMesh.BoundaryOverlay = sync_snap.boundaryOverlay;
    chunkMesh.MeshedLightRevision = light_revision;
    chunkMesh.MeshedLightHaloSignatures = sync_snap.lightHaloSignatures;
    chunkMesh.MeshedLightHaloSignaturesValid = sync_snap.inputStampsValid;
    NoteSynchronousGreedyPublication(storage_sample, chunkCoord, sync_epoch,
                                    sync_capture_generation, sync_rev, false);
    GreedyVertexCountTotal -= vertex_count->second;
    vertex_count->second = new_vertex_count;
    GreedyVertexCountTotal += new_vertex_count;
    Cache.erase(chunkCoord);
    Dirty.Erase(chunkCoord);

    if (keep_packed)
    {
      ++MeshReplaceHoleAvoided;
      if (intentional_empty)
      {
        chunkMesh.GpuResident = true;
        chunkMesh.GpuSlotIndex = -1;
        chunkMesh.GpuQuadCount = 0;
        chunkMesh.GpuRenderLightBinding.reset();
      }
    }
    else
    {
      if (had_gpu_resident)
      {
        if (CpuReplaceFreeFirstWouldHole(had_gpu_drawable, new_cpu_drawable))
          ++MeshReplaceHoleAvoided;
        if (had_gpu_drawable)
          ++FreeChunkLiveN;
        GpuPipeline->FreeChunk(chunkCoord);
      }
      chunkMesh.GpuResident = intentional_empty;
      chunkMesh.GpuSlotIndex = -1;
      chunkMesh.GpuQuadCount = 0;
      chunkMesh.GpuRenderLightBinding.reset();
      chunkMesh.GpuHasDarkFace = false;
      chunkMesh.GpuHasLitDrawableFace = false;
      chunkMesh.GpuBlockRanges.clear();
      chunkMesh.GpuTransparent = false;
    }

    BakedMeshFollowUp_.emplace(BakedMeshFollowUp{
        chunkCoord, sync_epoch, sync_capture_generation, current_incarnation,
        chunkMesh.PublishCount,
        sync_snap.boundaryOverlay.active ? sync_snap.boundaryOverlay.missingNeighborFaces : uint8_t{0},
        keep_packed, ShouldPreferKickPendingGpuAfterLitKeep(had_lit_mesh && had_gpu_drawable, new_dark),
        !had_mesh && (defer_until_lit || new_dark),
        !had_mesh && HasDrawableGreedyMesh(chunkCoord), !new_dark});
    if (keep_packed)
    {
      PendingMeshRevisionBump = true;
      CrossBatchesDirty = true;
      return;
    }
  }
  else
  {
    std::vector<FaceInstance> chunkInstances;
    chunkInstances.reserve(512);
    RebuildChunkLegacy(world, registry, chunkCoord, chunkInstances);
    const bool added_geometry_dirty = GreedyCache.count(chunkCoord) &&
                                      GeometryDirtyChunks.insert(chunkCoord).second;
    auto instances = Cache.end();
    try
    {
      instances = Cache.try_emplace(chunkCoord).first;
    }
    catch (...)
    {
      if (added_geometry_dirty)
        GeometryDirtyChunks.erase(chunkCoord);
      throw;
    }
    instances->second.swap(chunkInstances);
    if (GpuPipeline)
      GpuPipeline->FreeChunk(chunkCoord);
    EraseGreedyChunk(chunkCoord);
    const auto oldIt = GreedyVertexCountByChunk.find(chunkCoord);
    if (oldIt != GreedyVertexCountByChunk.end())
    {
      GreedyVertexCountTotal -= oldIt->second;
      GreedyVertexCountByChunk.erase(oldIt);
    }
    Dirty.Erase(chunkCoord);
  }
  PendingMeshRevisionBump = true;
  InstancesDirty = true;
  CrossBatchesDirty = true;
  GreedyBatchesDirty = true;
}


namespace mesh_cache_detail
{

size_t MeshDeliveryBudgetLimitedBridge(int request) noexcept
{
  return MeshDeliveryBudget::Limited(request);
}

AsyncDeliveryFlagsBridge MeshDeliveryBudgetAsyncFlagsBridge(int request) noexcept
{
  const auto budget = MeshDeliveryBudget::Async(request);
  return {budget.baked != 0, budget.sync != 0};
}

int PriorLitConvergeDeadlineMsBridge() noexcept
{
  return kPriorLitConvergeDeadlineMs;
}

bool EnterGateBlocksRaaMarkDirtyBridge(bool enterLitQuiesce,
                                       bool enterGpuQuiesceDrain)
{
  return EnterGateBlocksRaaMarkDirty(enterLitQuiesce, enterGpuQuiesceDrain);
}

bool ShouldMarkDirtyAfterRemeshAfterApplyCommitBridge(
    bool alreadyDirty, bool gpuPending, bool enterLitGate,
    bool needsFirstMesh, bool fullyDarkDrawable)
{
  return ShouldMarkDirtyAfterRemeshAfterApplyCommit(
      alreadyDirty, gpuPending, enterLitGate, needsFirstMesh,
      fullyDarkDrawable);
}

bool EnterVoidTelemFaceExcludedBridge(bool chunkTerminal, bool colDone,
                                      bool voidEdge, bool enterGate,
                                      bool colLitReady)
{
  return EnterVoidTelemFaceExcluded(chunkTerminal, colDone, voidEdge,
                                    enterGate, colLitReady);
}

bool EnterLitQuiesceKeepSpawnUndrawnDirtyLitRingBridge(bool enterLitQuiesce,
                                                       bool hasDrawable,
                                                       int64_t horiz)
{
  return EnterLitQuiesceKeepSpawnUndrawnDirty(
      enterLitQuiesce, hasDrawable, horiz, kVisualStageLitDrawableHoriz);
}

DependencyStamp BuildCaptureDependencyStampBridge(
    const UBlockWorld &world, glm::ivec3 coord, uint64_t sourceRevision,
    const UBlockRegistry &registry, MeshLightInputs lightInputs,
    uint64_t policyGeneration)
{
  return BuildMeshCaptureDependencyStamp(world, coord, sourceRevision, registry,
                                         lightInputs, policyGeneration);
}

uint64_t ChunkIncarnationAtBridge(const UBlockWorld &world, glm::ivec3 coord)
{
  return ChunkIncarnationAt(world, coord);
}

bool IsCaptureDependencyStillValidBridge(const DependencyStamp &captured,
                                         const DependencyStamp &current)
{
  return CaptureDependencyStillValid(captured, current);
}

bool AllowsLightRepairCaptureReserveBridge(bool hasDrawable, bool isLightRepair,
                                           bool hasFullyDark, bool hasStaleDark)
{
  return SoftDeferAllowsLightRepairRemesh(
      true, hasDrawable,
      isLightRepair ? VisualObligation::LightRepair : VisualObligation::None,
      hasFullyDark, hasStaleDark);
}

bool IsWitnessSwapGraceActiveBridge(const WitnessSwapGrace &grace,
                                    glm::ivec2 coordXZ)
{
  return cutum::IsWitnessSwapGraceActive(grace, coordXZ);
}


bool SoftDeferEmptyShouldMarkDirtyAfterAvoidBridge(bool hasFmOrPending,
                                                   int framesSinceAvoid,
                                                   int minFrames,
                                                   bool underfeet)
{
  return SoftDeferEmptyShouldMarkDirtyAfterAvoid(
      hasFmOrPending, framesSinceAvoid, minFrames, underfeet);
}

bool ShouldRequeueAfterMeshDiscardBridge(bool hasDrawable, bool softDeferHeld,
                                         bool gpuHasDarkFace, int softHeldAge,
                                         int softHeldSla)
{
  return ShouldRequeueAfterMeshDiscard(hasDrawable, softDeferHeld,
                                       gpuHasDarkFace, softHeldAge,
                                       softHeldSla);
}

bool ShouldAdmitVisualMeshRepairUnderLitGateBridge(bool deferUntilLit)
{
  return ShouldAdmitVisualMeshRepairUnderLitGate(deferUntilLit);
}

bool ShouldPruneGhostDirtyCoordBridge(bool hasChunk)
{
  return ShouldPruneGhostDirtyCoord(hasChunk);
}

bool IsIntentionalOccludedEmptyReadyBridge(bool hasGreedy, bool hasDrawable,
                                           bool gpuResident, int gpuQuadCount,
                                           bool softDeferHeld,
                                           bool deferUntilLit)
{
  return IsIntentionalOccludedEmptyReady(hasGreedy, hasDrawable, gpuResident,
                                         gpuQuadCount, softDeferHeld,
                                         deferUntilLit);
}

bool IsCpuPublishedOccludedEmptyReadyBridge(bool hasGreedy, bool hasDrawable,
                                            bool cpuBatchesEmpty,
                                            bool softDeferHeld,
                                            bool deferUntilLit)
{
  return IsCpuPublishedOccludedEmptyReady(hasGreedy, hasDrawable,
                                          cpuBatchesEmpty, softDeferHeld,
                                          deferUntilLit);
}

bool ShouldSkipRedundantRepairForPublishedMeshBridge(bool hasSatisfyingMesh)
{
  return ShouldSkipRedundantRepairForPublishedMesh(hasSatisfyingMesh);
}

bool ShouldForceEnterHoleDirtyBridge(bool enterLitQuiesce,
                                     bool enterGpuQuiesceDrain)
{
  return ShouldForceEnterHoleDirty(enterLitQuiesce, enterGpuQuiesceDrain);
}

bool ShouldPruneEnterPhantomDirtyCoordBridge(bool enterTerminalHeld,
                                             bool hasChunk,
                                             bool publicationCurrent,
                                             bool priorityRepair)
{
  return ShouldPruneEnterPhantomDirtyCoord(enterTerminalHeld, hasChunk,
                                           publicationCurrent, priorityRepair);
}

bool ShouldSkipInFlightDirtyRescheduleBridge(bool inflight, bool fullyDark,
                                             int64_t horiz,
                                             bool firstMeshMissing)
{
  return ShouldSkipInFlightDirtyReschedule(inflight, fullyDark, horiz,
                                           firstMeshMissing);
}

bool LightSettlementMatchesCurrentCalculationBridge(
    const ChunkRenderDemandRecord *record, const UChunk *chunk,
    uint64_t worldEpoch, const UBlockWorld &world,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog)
{
  return LightSettlementMatchesCurrentCalculation(record, chunk, worldEpoch,
                                                  world, catalog);
}

} // namespace mesh_cache_detail
} // namespace cutum
