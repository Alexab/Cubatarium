#include "World/Streaming/LeadingLightColumn.h"
#include "Render/Mesh/DirtyDeferredDomain.h"
#include "Render/Mesh/DirtyMotionDomain.h"
#include "Render/Mesh/MeshPublicationThreadState.h"
#include "World/Streaming/MeshDeliveryBudget.h"
#include "Render/Mesh/MeshGpuPacketBudget.h"
#include "Render/Mesh/MeshScheduleBudget.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Engine/WestWetProgress.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "App/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Camera/Frustum.h"
#include "Render/Engine/GreedyPassBatchRefs.h"
#include "Render/GlIncludes.h"
#include "Render/Mesh/AsyncMeshBuilder.h"
#include "Render/Mesh/ChunkMeshRevisionRegistry.h"
#include "Render/Mesh/ChunkMeshSnapshot.h"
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
#include "Render/Mesh/MeshCaptureToken.h"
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
  static const auto target = []() -> std::optional<glm::ivec3>
  {
    const char *value = std::getenv("CUBA_TRACE_CHUNK");
    int x = 0, y = 0, z = 0;
    if (value && std::sscanf(value, "%d,%d,%d", &x, &y, &z) == 3)
      return glm::ivec3(x, y, z);
    return {};
  }();
  return target;
}

bool IsPublicationTraceChunk(glm::ivec3 coord)
{
  const auto &target = PublicationTraceChunk();
  return target && *target == coord;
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

bool UChunkMeshCache::HasPendingDirty() const
{
  return !Dirty.empty() || HasPendingAsyncMeshWork();
}

bool UChunkMeshCache::HasGreedyMesh(glm::ivec3 chunk_coord) const
{
  return GreedyCache.find(chunk_coord) != GreedyCache.end();
}

bool UChunkMeshCache::ChunkHasLiveGpuDraw(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end() || !it->second.GpuResident ||
      it->second.GpuQuadCount == 0)
  {
    return false;
  }
  const UGpuMeshPipeline *pipe = GetGpuMeshPipeline();
  return pipe && pipe->HasGpuMesh(chunk_coord);
}

uint64_t
UChunkMeshCache::QueryLiveGpuResidencyToken(glm::ivec3 chunk_coord) const
{
  if (!ChunkHasLiveGpuDraw(chunk_coord))
  {
    return 0;
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end() || it->second.GpuSlotIndex < 0)
  {
    return 0;
  }
  const UGpuMeshPipeline *pipe = GetGpuMeshPipeline();
  const GpuMeshSlot *slot =
      pipe ? pipe->GetAllocator().GetSlot(chunk_coord) : nullptr;
  const uint32_t quads =
      slot ? slot->QuadCount : static_cast<uint32_t>(it->second.GpuQuadCount);
  if (quads == 0)
  {
    return 0;
  }
  return (static_cast<uint64_t>(quads) << 32) |
         static_cast<uint32_t>(it->second.GpuSlotIndex);
}

void UChunkMeshCache::ClearStaleGpuResidentFlags(glm::ivec3 chunk_coord)
{
  auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return;
  }
  if (!it->second.GpuResident || it->second.GpuQuadCount == 0)
  {
    return;
  }
  it->second.GpuResident = false;
  it->second.GpuSlotIndex = -1;
  it->second.GpuQuadCount = 0;
  it->second.GpuRenderLightBinding.reset();
  it->second.GpuHasDarkFace = false;
  it->second.GpuHasLitDrawableFace = false;
  it->second.GpuBlockRanges.clear();
  it->second.GpuTransparent = false;
}

bool UChunkMeshCache::TryEvictFarthestGpuMeshForStagingSlot(
    const UBlockWorld &world, UGpuMeshPipeline &pipeline)
{
  UGpuMeshSlotAllocator &allocator = pipeline.GetAllocator();
  if (allocator.GetFreeSlotCount() != 0)
  {
    return false;
  }

  // A slot is reusable only when its chunk is outside both the draw horizon
  // and the active rebuild focus. Keep an extra two-chunk guard band so a
  // small camera/focus lag cannot turn an eviction into a visible hole.
  const int protected_radius =
      std::max({RenderDistanceChunks,
                MeshFocusValid ? MeshFocusRadiusChunks : 0, 1}) +
      2;
  auto best = GreedyCache.end();
  bool best_has_cpu_fallback = false;
  int best_horizontal_distance = -1;
  int best_vertical_distance = -1;

  for (auto it = GreedyCache.begin(); it != GreedyCache.end(); ++it)
  {
    const glm::ivec3 coord = it->first;
    const ChunkGreedyMesh &mesh = it->second;
    if (!MeshFocusValid || !mesh.GpuResident || mesh.GpuQuadCount == 0 ||
        !world.GetChunkManager().HasChunk(coord))
    {
      continue;
    }

    const int horizontal_distance =
        std::max(std::abs(coord.x - MeshFocusGroundChunk.x),
                 std::abs(coord.z - MeshFocusGroundChunk.z));
    if (horizontal_distance <= protected_radius)
    {
      continue;
    }

    if (!pipeline.HasGpuMesh(coord))
    {
      continue;
    }
    const GpuMeshSlot *slot = allocator.GetSlot(coord);
    if (!slot || slot->QuadCount == 0 || slot->ChunkCoord != coord)
    {
      continue;
    }

    // Never retire a chunk while work is actively reading or publishing this
    // mesh. Dormant Dirty/RAA/dependency/demand work is not a slot owner: it
    // remains queued and can rebuild the chunk if it returns to the draw ring.
    if (ActiveMeshSourceRevision.count(coord) > 0 || IsPendingGpuApply(coord) ||
        GpuExtractInFlight.count(coord) > 0 ||
        (AsyncBuilder && AsyncBuilder->IsInFlight(coord)) ||
        HasPendingCaptureWork(coord))
    {
      continue;
    }

    const bool has_cpu_fallback = std::any_of(
        mesh.batches.begin(), mesh.batches.end(),
        [](const GreedyMeshBatch &batch)
        { return !batch.vertices.empty() && !batch.indices.empty(); });
    const int vertical_distance = std::abs(coord.y - MeshFocusGroundChunk.y);
    const bool is_better = best == GreedyCache.end() ||
                           (has_cpu_fallback && !best_has_cpu_fallback) ||
                           (has_cpu_fallback == best_has_cpu_fallback &&
                            (horizontal_distance > best_horizontal_distance ||
                             (horizontal_distance == best_horizontal_distance &&
                              vertical_distance > best_vertical_distance)));
    if (is_better)
    {
      best = it;
      best_has_cpu_fallback = has_cpu_fallback;
      best_horizontal_distance = horizontal_distance;
      best_vertical_distance = vertical_distance;
    }
  }

  if (best == GreedyCache.end())
  {
    if (MeshFocusFrameEpoch == 0 ||
        LastGpuSlotNoVictimFrameEpoch_ != MeshFocusFrameEpoch)
    {
      ++GpuSlotNoVictimCount_;
      LastGpuSlotNoVictimFrameEpoch_ = MeshFocusFrameEpoch;
    }
    return false;
  }

  const glm::ivec3 evicted_coord = best->first;
  pipeline.FreeChunk(evicted_coord);
  ClearStaleGpuResidentFlags(evicted_coord);

  // The mesh becomes a first-mesh hole only after it leaves the guarded draw
  // radius. The existing focus hole-fill path will rebuild it if the camera
  // later returns; no far-away Dirty work is injected into the live queue.
  ++GpuSlotEvictionCount_;
  ++MeshRevision;
  GreedyBatchesDirty = true;
  LastFlatCullInputKey = {};
  return true;
}

bool UChunkMeshCache::HasAnyValidatedDrawRefs() const
{
  for (const GreedyBatchRef &ref : GreedyOpaqueCutoutRefs)
  {
    const GreedyMeshBatch *batch = TryGetGreedyBatch(ref);
    if (batch && !batch->vertices.empty() && !batch->indices.empty())
    {
      return true;
    }
  }
  for (const GreedyBatchRef &ref : GreedyTransparentRefs)
  {
    const GreedyMeshBatch *batch = TryGetGreedyBatch(ref);
    if (batch && !batch->vertices.empty() && !batch->indices.empty())
    {
      return true;
    }
  }
  const UGpuMeshPipeline *pipe = GetGpuMeshPipeline();
  if (pipe)
  {
    for (const GpuPackedChunkRef &ref : GpuPackedOpaqueRefs)
    {
      if (pipe->HasGpuMesh(ref.chunkCoord))
      {
        return true;
      }
    }
    for (const GpuPackedChunkRef &ref : GpuPackedTransparentRefs)
    {
      if (pipe->HasGpuMesh(ref.chunkCoord))
      {
        return true;
      }
    }
  }
  return false;
}

bool UChunkMeshCache::HasDrawableGreedyMesh(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  if (it->second.GpuResident && it->second.GpuQuadCount > 0)
  {
    // Quads on GPU are a mesh even if compact cull hid the draw this frame.
    // Requiring live instance count made underfeet_has_mesh=0 / reason=7
    // after enter warmup uploaded geometry (manual 191142 blue screen).
    return true;
  }
  for (const GreedyMeshBatch &batch : it->second.batches)
  {
    if (!batch.vertices.empty() && !batch.indices.empty())
    {
      return true;
    }
  }
  return false;
}

bool UChunkMeshCache::HasPublishedSectionDraw(glm::ivec3 chunk_coord) const
{
  if (HasDrawableGreedyMesh(chunk_coord) || HasLiveGpuDraw(chunk_coord))
    return true;
  const auto it = GreedyCache.find(chunk_coord);
  return it != GreedyCache.end() && HasCrossInstances(it->second.crossCenters);
}

bool UChunkMeshCache::HasActiveBoundaryOverlay(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  return it->second.BoundaryOverlay.active;
}

bool UChunkMeshCache::HasActiveBoundaryOverlayFace(glm::ivec3 chunk_coord,
                                                   int face) const
{
  if (face < 0 || face > 5)
  {
    return false;
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  const BoundaryOverlayState &ov = it->second.BoundaryOverlay;
  if (!ov.active)
  {
    return false;
  }
  return (ov.missingNeighborFaces & static_cast<uint8_t>(1u << face)) != 0;
}

bool UChunkMeshCache::HasMeshSatisfyingColumnReady(glm::ivec3 chunk_coord) const
{
  if (HasDrawableGreedyMesh(chunk_coord))
  {
    return true;
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  // A zero-quad mesh has no prior image to retain while its inputs are being
  // replaced. Do not let an accepted empty result greenwash an outstanding
  // geometry repair; drawable meshes still follow the retain-old-image path
  // above.
  if (Dirty.Contains(chunk_coord) || HasInflightMeshBuild(chunk_coord) ||
      RemeshAfterApply.count(chunk_coord) > 0 ||
      IsPendingGpuApply(chunk_coord) || IsGpuExtractInFlight(chunk_coord))
  {
    return false;
  }
  // The queue flags above are executor-local. A repair can lose its Dirty
  // entry while the per-slice demand remains newer than the last published
  // image; in that case a zero-quad result is not proof that the current
  // geometry is intentionally occluded. Keep the slice unsatisfied so the
  // FirstMesh recovery path can reclaim that orphaned obligation. A drawable
  // prior image takes the retain-old-image path at the start of this method.
  // A retained face debt with every revision published is different: the
  // zero-quad publication IS the current truth (nothing to draw on this
  // side), and the debt parks until the peer loads — it must not pin the
  // slice as missing (PERF-0.30 trace witness: fully-solid interior slices,
  // des==published geom + coverage, face_debt_mask=1 against an unloaded
  // peer, census stuck at MissingMesh for the whole stop).
  if (const ChunkRenderDemandRecord *demand =
          GetRenderDemandStore().Find(chunk_coord))
  {
    const bool geometry_unpublished =
        demand->desired_geom_rev > it->second.PublishRevs.geom_rev;
    const bool coverage_unpublished =
        demand->desired_coverage_gen > demand->published_coverage_gen;
    if (geometry_unpublished || coverage_unpublished ||
        demand->retained_awaiting_successor)
    {
      return false;
    }
  }
  const bool defer_active = ShouldDeferBakedMeshUntilLit(chunk_coord);
  const bool soft_held = SoftDeferHeld.count(chunk_coord) > 0;
  if (IsIntentionalOccludedEmptyReady(true, false, it->second.GpuResident,
                                      it->second.GpuQuadCount, soft_held,
                                      defer_active))
  {
    return true;
  }
  bool cpu_empty = true;
  for (const GreedyMeshBatch &batch : it->second.batches)
  {
    if (!batch.vertices.empty())
    {
      cpu_empty = false;
      break;
    }
  }
  return IsCpuPublishedOccludedEmptyReady(true, false, cpu_empty, soft_held,
                                          defer_active);
}

bool UChunkMeshCache::QueryGreedyGpuResident(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  return it != GreedyCache.end() && it->second.GpuResident;
}

int UChunkMeshCache::QueryGreedyGpuQuadCount(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  return it != GreedyCache.end() ? static_cast<int>(it->second.GpuQuadCount)
                                 : 0;
}

bool UChunkMeshCache::IsGpuExtractInFlight(glm::ivec3 chunk_coord) const
{
  return GpuExtractInFlight.count(chunk_coord) > 0;
}

bool UChunkMeshCache::IsPendingGpuApply(glm::ivec3 chunk_coord) const
{
  if (HasGpuDeliveryOwner() && !GpuDelivery_->applying &&
      GpuDelivery_->pending.coord == chunk_coord)
    return true;
  EnsurePendingGpuIndex();
  return PendingGpuIndex.find(chunk_coord) != PendingGpuIndex.end();
}

bool UChunkMeshCache::IsPendingGpuQueued(glm::ivec3 chunk_coord) const
{
  EnsurePendingGpuIndex();
  const auto it = PendingGpuIndex.find(chunk_coord);
  return it != PendingGpuIndex.end() &&
         it->second == PendingGpuApply::Phase::Queued;
}

bool UChunkMeshCache::IsPendingGpuKickedOrDispatched(
    glm::ivec3 chunk_coord) const
{
  if (GpuDelivery_ && GpuDelivery_->kick_handoff && GpuDelivery_->pending.coord == chunk_coord)
    return true;
  EnsurePendingGpuIndex();
  const auto it = PendingGpuIndex.find(chunk_coord);
  return it != PendingGpuIndex.end() &&
         (it->second == PendingGpuApply::Phase::Kicked ||
          it->second == PendingGpuApply::Phase::Dispatched);
}

void UChunkMeshCache::EnsurePendingGpuIndex() const
{
  if (PendingGpuIndexEpoch == PendingGpuMutationEpoch)
  {
    return;
  }
  PendingGpuIndex.clear();
  PendingGpuIndex.reserve(PendingGpuApplies.size());
  for (const PendingGpuApply &pending : PendingGpuApplies)
  {
    PendingGpuIndex[pending.coord] = pending.phase;
  }
  PendingGpuIndexEpoch = PendingGpuMutationEpoch;
}

bool UChunkMeshCache::PreferKickPendingGpuQueued(glm::ivec3 chunk_coord)
{
  // Closeout F: cancel-stale / reorder GPU apply only — not a remesh owner.
  // Era15 TD-051: also promote Kicked/Dispatched to front so Finish drains
  // nearest tops stall (API was Queued-only → PreferKick no-op under Kick).
  auto promote = [&](PendingGpuApply::Phase want) -> bool
  {
    for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();
         ++it)
    {
      if (it->coord != chunk_coord || it->phase != want)
      {
        continue;
      }
      if (it == PendingGpuApplies.begin())
      {
        return true;
      }
      // Reserve the front before moving the original. A refused deque block
      // or nested default allocation leaves the queued GPU ticket in place.
      const auto offset = it - PendingGpuApplies.begin();
      static_assert(std::is_nothrow_move_assignable_v<PendingGpuApply>);
      PendingGpuApplies.emplace_front();
      const auto old = PendingGpuApplies.begin() + offset + 1;
      PendingGpuApplies.front() = std::move(*old);
      PendingGpuApplies.erase(old);
      TouchPendingGpuIndex();
      return true;
    }
    return false;
  };
  if (promote(PendingGpuApply::Phase::Queued))
  {
    return true;
  }
  if (promote(PendingGpuApply::Phase::Kicked))
  {
    return true;
  }
  return promote(PendingGpuApply::Phase::Dispatched);
}

bool UChunkMeshCache::DropQueuedPendingGpuApply(glm::ivec3 chunk_coord)
{
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end(); ++it)
  {
    if (it->coord != chunk_coord)
    {
      continue;
    }
    if (it->phase != PendingGpuApply::Phase::Queued)
    {
      return false;
    }
    // Queued has no fence/staging yet — erase + clear Active so Immediate can
    // Capture a fresh revision without fighting Kick/Finish.
    ActiveMeshSourceRevision.erase(chunk_coord);
    GpuExtractInFlight.erase(chunk_coord);
    PendingGpuApplies.erase(it);
    TouchPendingGpuIndex();
    return true;
  }
  return false;
}

void UChunkMeshCache::NoteGeometryDirty(glm::ivec3 chunk_coord)
{
  GeometryDirtyChunks.insert(chunk_coord);
}

void UChunkMeshCache::LinkMeshPublicationNotice(MeshPublicationNotice &notice)
{
  notice.previous = LastMeshPublicationNotice_;
  notice.next = nullptr;
  if (LastMeshPublicationNotice_)
    LastMeshPublicationNotice_->next = &notice;
  else
    FirstMeshPublicationNotice_ = &notice;
  LastMeshPublicationNotice_ = &notice;
  ++MeshPublicationNoticeCount_;
}

void UChunkMeshCache::UnlinkMeshPublicationNotice(MeshPublicationNotice &notice)
{
  if (notice.previous)
    notice.previous->next = notice.next;
  else
    FirstMeshPublicationNotice_ = notice.next;
  if (notice.next)
    notice.next->previous = notice.previous;
  else
    LastMeshPublicationNotice_ = notice.previous;
  notice.previous = nullptr;
  notice.next = nullptr;
  --MeshPublicationNoticeCount_;
}

std::pair<UChunkMeshCache::GreedyCacheMap::iterator, bool>
UChunkMeshCache::TryEmplaceGreedyChunk(glm::ivec3 coord)
{
  auto admitted = GreedyCache.try_emplace(coord);
  if (admitted.second &&
      !ReconcileOrder.LinkAfterSuccessfulAdmission(GreedyCache, coord))
  {
    // A failed link owns no queue ticket; undo only this new placeholder.
    GreedyCache.erase(admitted.first);
    throw std::logic_error("Resident reconciliation admission link mismatch");
  }
  return admitted;
}

void UChunkMeshCache::EraseGreedyChunk(glm::ivec3 coord)
{
  const auto mesh = GreedyCache.find(coord);
  if (mesh == GreedyCache.end())
    return;
  if (!ReconcileOrder.UnlinkBeforeErase(GreedyCache, coord))
    throw std::logic_error("Resident reconciliation retirement link mismatch");
  if (mesh->second.PendingNotice.stages)
    UnlinkMeshPublicationNotice(mesh->second.PendingNotice);
  GreedyCache.erase(mesh);
}

uint64_t UChunkMeshCache::QueueMeshPublicationNotice(
    const UBlockWorld &world, glm::ivec3 coord, bool had_mesh, bool is_drawable,
    bool lit_drawable, bool lit_pending, MeshPublicationEffects effects)
{
  auto &mesh = GreedyCache.at(coord);
  auto &notice = mesh.PendingNotice;
  const auto epoch = CaptureStore.WorldEpoch();
  const auto capture_generation = CaptureStore.CapturePolicyGeneration();
  const auto incarnation = ChunkIncarnationAt(world, coord);
  constexpr auto coverage = static_cast<uint8_t>(MeshNoticeStage::Coverage);
  const bool carry_coverage = is_drawable && (notice.stages & coverage) &&
      notice.world_epoch == epoch && notice.capture_generation == capture_generation &&
      notice.incarnation == incarnation && notice.publication + 1u == mesh.PublishCount;
  if (notice.stages)
    UnlinkMeshPublicationNotice(notice);
  notice.stages = 0;
  if (effects.path != MeshPublicationPath::KeepPacked)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::GeometryDirty);
  if (OnBoundaryOverlayPublished)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::Boundary);
  if (OnFirstDrawableCoverage &&
      (carry_coverage || ShouldNotifyFirstDrawableCoverage(had_mesh, is_drawable)))
    notice.stages |= coverage;
  if (OnLitDrawableCommitted && lit_drawable)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::LitDrawable);
  if (OnLitPendingNeeded && lit_pending)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::LitPending);
  if (notice.stages || RemeshAfterApply.count(coord) || effects.refresh_after_stale)
    notice.stages |= static_cast<uint8_t>(MeshNoticeStage::Repair);
  if (!notice.stages)
    return 0;
  notice.coord = coord;
  notice.publication = mesh.PublishCount;
  notice.world_epoch = epoch;
  notice.capture_generation = capture_generation;
  notice.incarnation = incarnation;
  notice.sequence = ++NextMeshPublicationNotice_;
  notice.effects = effects;
  // The resident mesh owns the list node. Publication and retry need no
  // additional allocation, and a refusal cannot consume a completed peer.
  LinkMeshPublicationNotice(notice);
  return notice.sequence;
}

void UChunkMeshCache::FinishMeshPublicationRepair(glm::ivec3 coord,
                                                   MeshPublicationEffects effects)
{
  if (RemeshAfterApply.count(coord))
  {
    const bool gpu_pending = IsPendingGpuApply(coord);
    // A newer CPU result already owns the next completion. Its publication
    // will consume modifications that arrived while it was being built.
    if (gpu_pending || !ActiveMeshSourceRevision.count(coord))
    {
      const bool needs_first_mesh = !HasDrawableGreedyMesh(coord);
      const bool packed = effects.path == MeshPublicationPath::Packed;
      const bool fully_dark_drawable =
          !needs_first_mesh && ChunkHasFullyDarkFace(coord) &&
          (!packed || !ChunkHasLitDrawableFace(coord));
      const bool enter_gate =
          EnterGateBlocksRaaMarkDirty(EnterLitQuiesce, EnterGpuQuiesceDrain);
      if (gpu_pending)
      {
        if (effects.path != MeshPublicationPath::KeepPacked || effects.prefer_kept_packed)
          PreferKickPendingGpuQueued(coord);
      }
      else if (ShouldMarkDirtyAfterRemeshAfterApplyCommit(
                   Dirty.Contains(coord), false, enter_gate, needs_first_mesh, fully_dark_drawable) &&
               (!packed || !ShouldSkipSecondaryFullyDarkDirty(fully_dark_drawable)))
      {
        try
        {
          if (needs_first_mesh || (!packed && fully_dark_drawable))
            MarkDirtyPriority(coord);
          else
            MarkDirty(coord);
        }
        catch (const std::bad_alloc &)
        {
          // If the queue owns the repair already, a failed revision or
          // diagnostic update must still force a fresh capture.
          if (Dirty.Contains(coord))
            CaptureStore.Invalidate(coord);
          throw;
        }
        ++RaaCommitMarkDirtyN;
      }
      RemeshAfterApply.erase(coord);
    }
  }
  if (effects.refresh_after_stale && HasDrawableGreedyMesh(coord) && !Dirty.Contains(coord))
  {
    Dirty.MarkDirty(coord);
    ++MeshApplyStaleAcceptedRefreshCount;
  }
}

void UChunkMeshCache::DispatchMeshPublicationNotice(
    const UBlockWorld &world, glm::ivec3 coord, uint64_t sequence,
    MeshNoticeStage stage)
{
  if (!sequence || DispatchingMeshPublicationNotice_)
    return;
  // A synchronous Apply still owns its result until it returns. Completion
  // observers must see the retired delivery, or they reject the current draw
  // as in-flight and consume their only completion event. The installed mesh
  // retains the notice, including refusal/retry state, across that boundary.
  if (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord)
    return;
  auto mesh = GreedyCache.find(coord);
  if (mesh == GreedyCache.end())
    return;
  auto &notice = mesh->second.PendingNotice;
  if (!notice.stages || notice.sequence != sequence)
    return;
  if (notice.publication != mesh->second.PublishCount ||
      notice.world_epoch != CaptureStore.WorldEpoch() ||
      notice.capture_generation != CaptureStore.CapturePolicyGeneration() ||
      notice.incarnation != ChunkIncarnationAt(world, coord))
  {
    UnlinkMeshPublicationNotice(notice);
    notice.stages = 0;
    return;
  }
  const auto bit = static_cast<uint8_t>(stage);
  if ((notice.stages & bit) == 0 || (notice.stages & (bit - 1)) != 0)
    return;

  DispatchingMeshPublicationNotice_ = true;
  struct FinishDispatch
  {
    bool &dispatching;
    ~FinishDispatch() { dispatching = false; }
  } finish{DispatchingMeshPublicationNotice_};
  try
  {
    switch (stage)
    {
    case MeshNoticeStage::GeometryDirty:
      NoteGeometryDirty(coord);
      break;
    case MeshNoticeStage::Boundary:
      NoteBoundaryOverlayPublished(coord, notice.effects.missing_faces);
      break;
    case MeshNoticeStage::Coverage:
      if (OnFirstDrawableCoverage)
        OnFirstDrawableCoverage(coord);
      break;
    case MeshNoticeStage::LitDrawable:
      if (OnLitDrawableCommitted)
        OnLitDrawableCommitted(coord);
      break;
    case MeshNoticeStage::LitPending:
      if (OnLitPendingNeeded)
        OnLitPendingNeeded(coord);
      break;
    case MeshNoticeStage::Repair:
      FinishMeshPublicationRepair(coord, notice.effects);
      break;
    }
  }
  catch (const std::bad_alloc &)
  {
    return;
  }
  // A callback can evict the mesh or enqueue a newer publication in its place.
  mesh = GreedyCache.find(coord);
  if (mesh != GreedyCache.end())
  {
    auto &current = mesh->second.PendingNotice;
    if (current.stages && current.sequence == sequence)
    {
      current.stages &= static_cast<uint8_t>(~bit);
      if (!current.stages)
        UnlinkMeshPublicationNotice(current);
    }
  }
}

void UChunkMeshCache::DrainMeshPublicationNotices(const UBlockWorld &world,
                                                  int max_count)
{
  if (DispatchingMeshPublicationNotice_)
    return;
  const auto available = std::min(MeshPublicationNoticeCount_,
                                  MeshDeliveryBudget::Limited(max_count));
  for (size_t i = 0; i < available && FirstMeshPublicationNotice_; ++i)
  {
    auto &notice = *FirstMeshPublicationNotice_;
    const auto coord = notice.coord;
    const auto sequence = notice.sequence;
    UnlinkMeshPublicationNotice(notice);
    LinkMeshPublicationNotice(notice);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::GeometryDirty);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::Boundary);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::Coverage);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::LitDrawable);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::LitPending);
    DispatchMeshPublicationNotice(world, coord, sequence, MeshNoticeStage::Repair);
  }
}

void UChunkMeshCache::AppendGreedyPassBatchRefs(
    glm::ivec3 coord, bool transparent_pass,
    std::vector<GreedyBatchRef> &out) const
{
  const auto it = GreedyCache.find(coord);
  if (it == GreedyCache.end())
    return;
  AppendGreedyPassBatchRefsFromBatches(coord, transparent_pass,
                                       it->second.batches, out);
}

void UChunkMeshCache::BeginGpuPassDirtyFrame() const
{
  GpuPassDirtyFrame = GeometryDirtyChunks;
}

bool UChunkMeshCache::GpuPassDirtyHitsChunk(glm::ivec3 chunk_coord) const
{
  return GpuPassDirtyFrame.count(chunk_coord) > 0;
}

void UChunkMeshCache::ConsumeGeometryDirtyChunks(
    std::unordered_set<glm::ivec3, IVec3Hash> &out) const
{
  out.swap(GeometryDirtyChunks);
  GeometryDirtyChunks.clear();
}

bool UChunkMeshCache::BatchesHaveFullyDarkFace(
    const std::vector<GreedyMeshBatch> &batches)
{
  // A21 P4: observational dark-face census only. Do NOT use as sole remesh
  // / LightValidity trigger — zero sky+block is legal in caves. Remesh demand
  // comes from light revision mismatch or explicit invalid
  // (MeshLightStalePolicy). Bottom faces (−Y, faceIndex 5) are normally light=0
  // (air/solid below has no skylight). Counting them made
  // SoftDefer/reject/sticky treat every outdoor mesh as "dark" and drowned
  // sticky side/top bake in diagnostics.
  for (const GreedyMeshBatch &batch : batches)
  {
    for (const GreedyMeshVertex &v : batch.vertices)
    {
      if (v.faceIndex >= 4.5f && v.faceIndex < 5.5f)
      {
        continue;
      }
      if (v.skyLight <= 0.0f && v.blockLight <= 0.0f)
      {
        return true;
      }
    }
  }
  return false;
}

bool UChunkMeshCache::BatchesHaveLitDrawableFace(
    const std::vector<GreedyMeshBatch> &batches)
{
  for (const GreedyMeshBatch &batch : batches)
  {
    for (const GreedyMeshVertex &v : batch.vertices)
    {
      if (v.faceIndex >= 4.5f && v.faceIndex < 5.5f)
      {
        continue;
      }
      if (v.skyLight > 0.0f || v.blockLight > 0.0f)
      {
        return true;
      }
    }
  }
  return false;
}

bool UChunkMeshCache::ChunkHasFullyDarkFace(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  if (it->second.GpuResident)
  {
    return it->second.GpuHasDarkFace;
  }
  return it->second.CpuHasDarkFace;
}

bool UChunkMeshCache::ChunkHasLitDrawableFace(glm::ivec3 chunk_coord) const
{
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  // Keep-until-replace: classify the live GPU image independently from any
  // CPU staging batches that may be waiting to replace it.
  if (ChunkHasLiveGpuDraw(chunk_coord))
  {
    return it->second.GpuHasLitDrawableFace;
  }
  return it->second.CpuHasLitDrawableFace;
}

void UChunkMeshCache::FillLitApplyMeshProbe(glm::ivec3 chunk_coord,
                                            LitApplyMeshProbe &out) const
{
  out = LitApplyMeshProbe{};
  const auto it = GreedyCache.find(chunk_coord);
  if (it != GreedyCache.end())
  {
    out.has_greedy = true;
    const ChunkGreedyMesh &mesh = it->second;
    out.meshed_light_rev = mesh.MeshedLightRevision;
    out.gpu_resident = mesh.GpuResident;
    out.gpu_has_dark_face = mesh.GpuHasDarkFace;
    if (mesh.GpuResident && mesh.GpuQuadCount > 0)
    {
      out.has_drawable = true;
    }
    else
    {
      for (const GreedyMeshBatch &batch : mesh.batches)
      {
        if (!batch.vertices.empty() && !batch.indices.empty())
        {
          out.has_drawable = true;
          break;
        }
      }
    }
    if (out.has_drawable)
    {
      const bool has_dark_surface =
          mesh.GpuResident ? mesh.GpuHasDarkFace : mesh.CpuHasDarkFace;
      const bool has_lit_surface = ChunkHasLitDrawableFace(chunk_coord);
      // A dark vertex is common on shaded/cave faces. Only a drawable with no
      // lit side/top surface is a fully-dark mesh candidate for repair policy.
      out.fully_dark = has_dark_surface && !has_lit_surface;
    }
  }
  out.is_dirty = Dirty.Contains(chunk_coord);
  out.raa_pending = RemeshAfterApply.count(chunk_coord) > 0;
  out.inflight = ActiveMeshSourceRevision.find(chunk_coord) !=
                 ActiveMeshSourceRevision.end();
  out.soft_defer = SoftDeferHeld.count(chunk_coord) > 0;
  out.gpu_pending = IsPendingGpuApply(chunk_coord);
}

bool UChunkMeshCache::ChunkHasStaleDarkFaces(glm::ivec3 chunk_coord,
                                             const UBlockWorld &world,
                                             StaleDarkWitness *witness) const
{
  // The scan below samples light of the chunk itself and of its six face
  // neighbors and reads the published vertices; the answer can only change
  // when one of those inputs changes. Profiling (sample_profile) showed this
  // function at ~17% of the main thread, called many times per frame per
  // chunk, so memoize on the exact inputs. Witness callers want the sampled
  // cell, so they take the uncached path.
  if (witness)
  {
    return ChunkHasStaleDarkFacesUncached(chunk_coord, world, witness);
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  uint64_t key = 1469598103934665603ull;
  auto mix = [&key](uint64_t value)
  { key ^= value + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2); };
  const ChunkGreedyMesh &mesh = it->second;
  // Full physical draws use their private field. Baked zero vertices carry
  // no illumination evidence; resource liveness/refresh has separate owners.
  if (mesh.RenderLightBinding && mesh.RenderLight &&
      mesh.RenderGeometryInputs.valid &&
      mesh.RenderLight->MatchesGeometry(mesh.RenderGeometryInputs))
    return false;
  // A mesh baked from exactly the light that is current now (same light
  // revision, same neighbor halo signatures) is a deterministic function of
  // that input: rebuilding it would reproduce the same vertices. Its dark
  // faces are real (caves, undersides), so it cannot be "stale dark". Without
  // this the heuristic scan below kept flagging such chunks and the remesh
  // loop republished identical meshes (traced: same chunk, same light/content
  // revisions, dozens of consecutive commits) which also flipped the
  // provisional-light preview flag and made light levels blink while moving.
  if (mesh.MeshedLightHaloSignaturesValid && !mesh.ProvisionalLightPreview)
  {
    const UChunk *center = world.GetChunkManager().GetChunk(chunk_coord);
    if (center && center->GetLightFieldRevision() == mesh.MeshedLightRevision &&
        GetPublishedLightHaloState(chunk_coord, world, nullptr, nullptr) ==
            PublishedLightHaloState::MatchesCurrent)
    {
      return false;
    }
  }
  mix(mesh.PublishRevs.geom_rev);
  mix(mesh.MeshedLightRevision);
  mix(mesh.GpuResident ? (1ull + mesh.GpuQuadCount) : 0ull);
  mix(mesh.GpuHasDarkFace ? 1ull : 0ull);
  mix(static_cast<uint64_t>(mesh.batches.size()));
  static constexpr glm::ivec3 kOffsets[7] = {{0, 0, 0}, {1, 0, 0},  {-1, 0, 0},
                                             {0, 1, 0}, {0, -1, 0}, {0, 0, 1},
                                             {0, 0, -1}};
  for (const glm::ivec3 &offset : kOffsets)
  {
    const UChunk *chunk =
        world.GetChunkManager().GetChunk(chunk_coord + offset);
    mix(chunk ? chunk->GetIncarnation() : 0ull);
    mix(chunk ? chunk->GetLightFieldRevision() : 0ull);
    mix(chunk ? chunk->GetContentRevision() : 0ull);
  }
  const auto memo = StaleDarkMemo_.find(chunk_coord);
  if (memo != StaleDarkMemo_.end() && memo->second.first == key)
  {
    return memo->second.second;
  }
  const bool result =
      ChunkHasStaleDarkFacesUncached(chunk_coord, world, nullptr);
  if (StaleDarkMemo_.size() > 16384)
  {
    StaleDarkMemo_.clear();
  }
  StaleDarkMemo_[chunk_coord] = {key, result};
  return result;
}

bool UChunkMeshCache::ChunkHasStaleDarkFacesUncached(
    glm::ivec3 chunk_coord, const UBlockWorld &world,
    StaleDarkWitness *witness) const
{
  if (witness)
  {
    *witness = {};
  }
  const auto it = GreedyCache.find(chunk_coord);
  if (it == GreedyCache.end())
  {
    return false;
  }
  if (it->second.RenderLightBinding && it->second.RenderLight &&
      it->second.RenderGeometryInputs.valid &&
      it->second.RenderLight->MatchesGeometry(it->second.RenderGeometryInputs))
    return false;
  auto face_air_offset = [](int fi) -> glm::ivec3
  {
    switch (fi)
    {
    case 0:
      return {0, 0, 1};
    case 1:
      return {1, 0, 0};
    case 2:
      return {0, 0, -1};
    case 3:
      return {-1, 0, 0};
    case 4:
      return {0, 1, 0};
    default:
      return {0, -1, 0};
    }
  };
  auto note_witness = [&](glm::ivec3 sampled_block, uint8_t packed_light,
                          uint8_t face_index, bool gpu_probe)
  {
    if (!witness)
    {
      return;
    }
    witness->sampled_block = sampled_block;
    witness->source_chunk = UChunkManager::WorldToChunk(sampled_block);
    witness->packed_light = packed_light;
    witness->face_index = face_index;
    witness->gpu_probe = gpu_probe;
    if (const UChunk *source =
            world.GetChunkManager().GetChunk(witness->source_chunk))
    {
      witness->source_incarnation = source->GetIncarnation();
      witness->source_light_revision = source->GetLightFieldRevision();
    }
  };
  // GPU-resident meshes clear CPU batches — probe sky light on solids / +Y air.
  // Any-light was too aggressive (caves + surface mixed → remesh forever).
  if (it->second.batches.empty())
  {
    if (!(it->second.GpuResident && it->second.GpuHasDarkFace))
    {
      return false;
    }
    const UChunk *chunk = world.GetChunkManager().GetChunk(chunk_coord);
    if (!chunk)
    {
      return false;
    }
    const glm::ivec3 base = chunk_coord * CHUNK_SIZE;
    for (int z = 0; z < CHUNK_SIZE; z += 2)
    {
      for (int y = 0; y < CHUNK_SIZE; y += 2)
      {
        for (int x = 0; x < CHUNK_SIZE; x += 2)
        {
          const glm::ivec3 local(x, y, z);
          if (chunk->GetBlockLocal(local) == BLOCK_AIR)
          {
            continue;
          }
          const glm::ivec3 solid = base + local;
          const uint8_t solid_light = SampleLightPacked(world, solid);
          if (UnpackSky(solid_light) > 0)
          {
            note_witness(solid, solid_light, 255, true);
            return true;
          }
          const glm::ivec3 above = solid + glm::ivec3(0, 1, 0);
          const uint8_t above_light = SampleLightPacked(world, above);
          if (UnpackSky(above_light) > 0)
          {
            note_witness(above, above_light, 4, true);
            return true;
          }
        }
      }
    }
    return false;
  }
  for (const GreedyMeshBatch &batch : it->second.batches)
  {
    // AppendGreedyQuad writes exactly four vertices per rectangle and assigns
    // the same packed light sample to all four. Probe the rectangle center,
    // not each corner: a corner lies on the boundary between voxel cells, and
    // mapping that point independently can inspect a lit neighbor outside the
    // quad. That made valid dark faces look stale and repeatedly schedule the
    // same no-op remesh.
    for (size_t vertex = 0; vertex + 3 < batch.vertices.size(); vertex += 4)
    {
      const GreedyMeshVertex &v0 = batch.vertices[vertex];
      const GreedyMeshVertex &v1 = batch.vertices[vertex + 1];
      const GreedyMeshVertex &v2 = batch.vertices[vertex + 2];
      const GreedyMeshVertex &v3 = batch.vertices[vertex + 3];
      const GreedyMeshVertex &v = v0;
      if (v.skyLight > 0.0f || v.blockLight > 0.0f)
      {
        continue;
      }
      const int fi = static_cast<int>(v.faceIndex + 0.5f);
      if (fi == 5)
      {
        continue; // −Y bottoms often legitimately unlit
      }
      const glm::ivec3 off = face_air_offset(fi);
      const glm::vec3 face_center =
          (glm::vec3(v0.px, v0.py, v0.pz) + glm::vec3(v1.px, v1.py, v1.pz) +
           glm::vec3(v2.px, v2.py, v2.pz) + glm::vec3(v3.px, v3.py, v3.pz)) *
          0.25f;
      const glm::ivec3 solid(
          WorldCoordToBlockIndex(face_center.x -
                                 0.5f * static_cast<float>(off.x)),
          WorldCoordToBlockIndex(face_center.y -
                                 0.5f * static_cast<float>(off.y)),
          WorldCoordToBlockIndex(face_center.z -
                                 0.5f * static_cast<float>(off.z)));
      const glm::ivec3 air = solid + off;
      const uint8_t air_light = SampleLightPacked(world, air);
      if (air_light != 0)
      {
        note_witness(air, air_light, static_cast<uint8_t>(fi), false);
        return true;
      }
      const uint8_t solid_light = SampleLightPacked(world, solid);
      if (solid_light != 0)
      {
        note_witness(solid, solid_light, static_cast<uint8_t>(fi), false);
        return true;
      }
    }
  }
  return false;
}

bool UChunkMeshCache::FindNearestDarkFaceNear(
    const glm::vec3 &camera_pos, float max_dist, int chunk_radius,
    DarkFaceHit &out, int *out_count_near, const UBlockWorld *world,
    int *out_stale_dark, int *out_void_edge) const
{
  if (out_count_near)
  {
    *out_count_near = 0;
  }
  if (out_stale_dark)
  {
    *out_stale_dark = 0;
  }
  if (out_void_edge)
  {
    *out_void_edge = 0;
  }
  if (max_dist <= 0.0f || chunk_radius < 0 || GreedyCache.empty())
  {
    return false;
  }
  const float max_dist2 = max_dist * max_dist;
  const glm::ivec3 cam_chunk = UChunkManager::WorldToChunk(
      glm::ivec3(WorldCoordToBlockIndex(camera_pos.x),
                 WorldCoordToBlockIndex(camera_pos.y),
                 WorldCoordToBlockIndex(camera_pos.z)));
  bool found = false;
  float best_d2 = max_dist2;
  DarkFaceHit best{};
  int count = 0;
  int stale_n = 0;
  int void_n = 0;
  auto face_air_offset = [](int fi) -> glm::ivec3
  {
    switch (fi)
    {
    case 0:
      return {0, 0, 1};
    case 1:
      return {1, 0, 0};
    case 2:
      return {0, 0, -1};
    case 3:
      return {-1, 0, 0};
    case 4:
      return {0, 1, 0};
    default:
      return {0, -1, 0};
    }
  };
  for (const auto &entry : GreedyCache)
  {
    const glm::ivec3 &cc = entry.first;
    const glm::ivec2 col_xz(cc.x, cc.z);
    const bool chunk_terminal =
        SoftDeferHeld.count(cc) > 0 || EnterTerminalHeld.count(cc) > 0;
    const bool col_done = EnterGateDoneColumns.count(col_xz) > 0;
    const int dx = std::abs(cc.x - cam_chunk.x);
    const int dy = std::abs(cc.y - cam_chunk.y);
    const int dz = std::abs(cc.z - cam_chunk.z);
    if ((std::max)(dx, (std::max)(dy, dz)) > chunk_radius)
    {
      continue;
    }
    for (const GreedyMeshBatch &batch : entry.second.batches)
    {
      for (const GreedyMeshVertex &v : batch.vertices)
      {
        // Skip −Y bottoms — same as BatchesHaveFullyDarkFace.
        if (v.faceIndex >= 4.5f && v.faceIndex < 5.5f)
        {
          continue;
        }
        if (v.skyLight > 0.0f || v.blockLight > 0.0f)
        {
          continue;
        }
        const float ddx = v.px - camera_pos.x;
        const float ddy = v.py - camera_pos.y;
        const float ddz = v.pz - camera_pos.z;
        const float d2 = ddx * ddx + ddy * ddy + ddz * ddz;
        if (d2 > max_dist2)
        {
          continue;
        }
        bool is_void_edge = false;
        bool is_stale = false;
        if (world)
        {
          const int fi = static_cast<int>(v.faceIndex + 0.5f);
          const glm::ivec3 off = face_air_offset(fi);
          const glm::ivec3 solid(
              WorldCoordToBlockIndex(v.px - 0.5f * static_cast<float>(off.x)),
              WorldCoordToBlockIndex(v.py - 0.5f * static_cast<float>(off.y)),
              WorldCoordToBlockIndex(v.pz - 0.5f * static_cast<float>(off.z)));
          const glm::ivec3 air = solid + off;
          if (SampleLightPacked(*world, air) != 0 ||
              SampleLightPacked(*world, solid) != 0)
          {
            is_stale = true;
          }
          else
          {
            is_void_edge = true;
          }
        }
        // Era52: terminal / gate-Done / LitReady void-edge — not unfinished
        // void.
        if (EnterVoidTelemFaceExcluded(
                chunk_terminal, col_done, is_void_edge, EnterGpuQuiesceDrain,
                EnterVoidTelemLitReadyFn && EnterVoidTelemLitReadyFn(col_xz)))
        {
          continue;
        }
        ++count;
        if (is_stale)
        {
          ++stale_n;
        }
        else if (is_void_edge)
        {
          ++void_n;
        }
        if (d2 < best_d2)
        {
          best_d2 = d2;
          best.block = glm::ivec3(WorldCoordToBlockIndex(v.px),
                                  WorldCoordToBlockIndex(v.py),
                                  WorldCoordToBlockIndex(v.pz));
          best.chunk = cc;
          best.blockId = batch.blockId;
          best.faceIndex = static_cast<int>(v.faceIndex);
          best.dist = std::sqrt(d2);
          found = true;
        }
      }
    }
    // GPU-resident FullyDark (no CPU batches): count near dark chunks.
    if (entry.second.batches.empty() && entry.second.GpuResident &&
        entry.second.GpuHasDarkFace && entry.second.GpuQuadCount > 0)
    {
      const glm::vec3 center(
          static_cast<float>(cc.x * CHUNK_SIZE + CHUNK_SIZE / 2),
          static_cast<float>(cc.y * CHUNK_SIZE + CHUNK_SIZE / 2),
          static_cast<float>(cc.z * CHUNK_SIZE + CHUNK_SIZE / 2));
      const float ddx = center.x - camera_pos.x;
      const float ddy = center.y - camera_pos.y;
      const float ddz = center.z - camera_pos.z;
      const float d2 = ddx * ddx + ddy * ddy + ddz * ddz;
      if (d2 <= max_dist2)
      {
        const bool is_stale = world && ChunkHasStaleDarkFaces(cc, *world);
        const bool is_void_edge = !is_stale;
        if (!EnterVoidTelemFaceExcluded(
                chunk_terminal, col_done, is_void_edge, EnterGpuQuiesceDrain,
                EnterVoidTelemLitReadyFn && EnterVoidTelemLitReadyFn(col_xz)))
        {
          ++count;
          if (is_stale)
          {
            ++stale_n;
          }
          else
          {
            ++void_n;
          }
          if (d2 < best_d2)
          {
            best_d2 = d2;
            best.chunk = cc;
            best.block = glm::ivec3(cc.x * CHUNK_SIZE, cc.y * CHUNK_SIZE,
                                    cc.z * CHUNK_SIZE);
            best.dist = std::sqrt(d2);
            found = true;
          }
        }
      }
    }
  }
  if (out_count_near)
  {
    *out_count_near = count;
  }
  if (out_stale_dark)
  {
    *out_stale_dark = stale_n;
  }
  if (out_void_edge)
  {
    *out_void_edge = void_n;
  }
  if (found)
  {
    out = best;
  }
  return found;
}

bool UChunkMeshCache::IsChunkMeshDirty(glm::ivec3 chunk_coord) const
{
  if (Dirty.Contains(chunk_coord))
    return true;
  const auto &root = DeferredSynchronousMeshes;
  for (auto *link = root.next; link != &root; link = link->next)
    if (link->chunk->GetCoord() == chunk_coord)
      return true;
  return false;
}

uint8_t UChunkMeshCache::GetDirtyQueueTrace(glm::ivec3 chunk_coord,
                                            int32_t &index, int32_t &size) const
{
  index = -1;
  size = 0;
  if (!Dirty.Contains(chunk_coord))
    return 0;
  const bool first = Dirty.IsFirstMesh(chunk_coord);
  const auto lane = Dirty.PendingLane(first);
  size = static_cast<int32_t>(lane.size());
  int32_t position = 0;
  for (const auto key : lane)
  {
    if (key == chunk_coord)
    {
      index = position;
      break;
    }
    ++position;
  }
  return first ? 1 : (Dirty.IsPriorityRemesh(chunk_coord) ? 2 : 3);
}

int UChunkMeshCache::MaybeDropFarthestDirty(glm::ivec3 focus_ground_chunk,
                                            size_t soft_cap, int min_keep_horiz)
{
  return Dirty.MaybeDropFarthest(focus_ground_chunk, soft_cap, min_keep_horiz,
                                 [this](glm::ivec3 c)
                                 { return !HasGreedyMesh(c); });
}

bool UChunkMeshCache::HasCpuMeshBuildInFlight(glm::ivec3 chunk_coord) const
{
  return AsyncBuilder && AsyncBuilder->IsInFlight(chunk_coord);
}

UChunkMeshCache::SectionWorkObservation
UChunkMeshCache::ObserveSectionWork(glm::ivec3 coord) const
{
  if (GeometryAwaitingLight_.count(coord))
    return {"geometry_awaiting_light", "consume_retained_geometry"};
  if (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord)
    return {"synchronous_mesh_delivery", "consume_retained_geometry"};
  if (std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
                  [coord](const auto &result) { return result.coord == coord; }))
    return {"returned_cpu_mesh_result", "retry_result_delivery"};
  if (HasGpuDeliveryOwner() && GpuDelivery_->pending.coord == coord)
    return {"packed_mesh_delivery", "retry_result_delivery"};
  if (IsPendingGpuQueued(coord))
    return {"gpu_mesh_queue", "dispatch_gpu_geometry"};
  if (IsPendingGpuApply(coord) || IsGpuExtractInFlight(coord))
    return {"gpu_mesh_pipeline", "consume_gpu_result"};
  if (HasCpuMeshBuildInFlight(coord))
    return {"async_mesh_builder", "complete_or_drain_cpu_result"};
  if (AsyncBuilder && AsyncBuilder->OwnsJobOrRetry(coord))
    return {"async_mesh_builder_retry", "admit_geometry_retry"};
  if (HasPendingCaptureWork(coord))
    return {"mesh_capture", "consume_geometry_capture"};
  if (PublishedLightRefreshPending_.count(coord))
    return {"published_light_refresh", "refresh_published_light"};
  if (Dirty.Contains(coord))
    return {"dirty_mesh_queue", "admit_geometry"};
  return {"none", "recover_publication_demand"};
}

bool UChunkMeshCache::HasInflightMeshBuild(glm::ivec3 chunk_coord) const
{
  return PublishedLightRefreshPending_.count(chunk_coord) ||
         HasInflightGeometryBuild(chunk_coord);
}

bool UChunkMeshCache::HasInflightGeometryBuild(glm::ivec3 coord) const
{
  return (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord) ||
         ActiveMeshSourceRevision.count(coord);
}

uint64_t
UChunkMeshCache::GetInflightSourceRevision(glm::ivec3 chunk_coord) const
{
  const auto it = ActiveMeshSourceRevision.find(chunk_coord);
  if (it == ActiveMeshSourceRevision.end())
  {
    return 0;
  }
  return it->second;
}

bool UChunkMeshCache::HasMissingGreedyMeshInHorizontalRadius(
    const UBlockWorld &world, glm::ivec3 center_ground_chunk, int radius_chunks,
    glm::ivec3 *missing_coord_out, bool *memo_hit_out) const
{
  if (missing_coord_out)
  {
    *missing_coord_out = glm::ivec3(0);
  }
  if (memo_hit_out)
  {
    *memo_hit_out = false;
  }
  if (radius_chunks < 0)
  {
    return false;
  }
  if (MissingMemo.epoch == HoleQueryEpoch &&
      MissingMemo.center == center_ground_chunk &&
      MissingMemo.radius == radius_chunks)
  {
    if (memo_hit_out)
    {
      *memo_hit_out = true;
    }
    if (missing_coord_out && MissingMemo.result)
    {
      *missing_coord_out = MissingMemo.missing_coord;
    }
    return MissingMemo.result;
  }
  // Ground-focus queries inspect the configured vertical world range. A
  // concrete vertical focus narrows the scan to its presentable slice band.
  int cy_scan_lo = world.GetVerticalProfile().MinChunkY(CHUNK_SIZE);
  int cy_scan_hi = world.GetVerticalProfile().MaxChunkY(CHUNK_SIZE);
  if (center_ground_chunk.y != 0)
  {
    cy_scan_lo = RepairBlockBandLower(center_ground_chunk.y, 1, cy_scan_lo);
    cy_scan_hi = RepairBlockBandUpper(center_ground_chunk.y, 1, cy_scan_hi);
  }
  bool missing = false;
  glm::ivec3 missing_coord{0};
  world.GetChunkManager().ForEachChunk(
      [&](const UChunk &chunk)
      {
        if (missing)
        {
          return;
        }
        const glm::ivec3 coord = chunk.GetCoord();
        if (coord.y < cy_scan_lo || coord.y > cy_scan_hi)
        {
          return;
        }
        const auto dx = ChunkRepairAxisDistance(coord.x, center_ground_chunk.x);
        const auto dz = ChunkRepairAxisDistance(coord.z, center_ground_chunk.z);
        if (std::max(dx, dz) > radius_chunks)
        {
          return;
        }
        if (HasMeshSatisfyingColumnReady(coord))
        {
          return;
        }
        // Empty SoftDefer / undrawn placeholder (!ready, often !GpuResident) is
        // still a hole for solid chunks (manual 101824). Intentional 0-quad
        // GPU commits are ready via HasMeshSatisfyingColumnReady.
        if (IsPendingGpuApply(coord))
        {
          return;
        }
        if (AsyncBuilder && AsyncBuilder->IsInFlight(coord))
        {
          return; // pipeline already building — not a stuck hole
        }
        // Ignore empty air slices — they never get a mesh and must not keep
        // underfeet_need / near_focus_holes stuck true forever.
        if (!chunk.IsAirOnly())
        {
          missing = true;
          missing_coord = coord;
        }
      });
  MissingMemo.epoch = HoleQueryEpoch;
  MissingMemo.center = center_ground_chunk;
  MissingMemo.radius = radius_chunks;
  MissingMemo.result = missing;
  MissingMemo.missing_coord = missing_coord;
  if (missing_coord_out && missing)
  {
    *missing_coord_out = missing_coord;
  }
  return missing;
}

void UChunkMeshCache::BeginHoleQueryFrame(glm::ivec3 focus_ground_chunk)
{
  if (focus_ground_chunk != LastHoleQueryFocus_)
  {
    LastHoleQueryFocus_ = focus_ground_chunk;
    RequeueDeferredRemesh(static_cast<int>(RemeshDeferredRing_.size()));
  }
  // Share expensive missing/nearest queries within one streaming update, but
  // refresh their memo at the next frame. Mesh state can change asynchronously
  // while the focus remains in the same chunk; focus-only invalidation could
  // otherwise preserve a stale hole result until the player crossed a border.
  ++HoleQueryEpoch;
}

bool UChunkMeshCache::DeferRemeshCoord(const glm::ivec3 &coord)
{
  if (RemeshDeferredSet_.count(coord) > 0)
    return true;
  // The bounded execution index cannot silently retire another live request.
  // A refused transfer stays in Dirty, owned by the caller until space returns.
  if (static_cast<int>(RemeshDeferredRing_.size()) >= kRemeshDeferredRingMax)
    return false;
  // Only release the caller's Dirty ticket after both indexes own it.
  try
  {
    const auto entry = RemeshDeferredSet_.insert(coord);
    try
    {
      if (!RemeshDeferredRing_.Push(coord))
      {
        RemeshDeferredSet_.erase(entry.first);
        return false;
      }
    }
    catch (...)
    {
      RemeshDeferredSet_.erase(entry.first);
      throw;
    }
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  return true;
}

void UChunkMeshCache::RequeueDeferredRemesh(int max_n)
{
  if (max_n <= 0 || RemeshDeferredRing_.empty())
  {
    return;
  }
  const auto capped = DirtyDeferredDomain::Budget(RemeshDeferredRing_.size(), max_n);
  for (size_t i = 0; i < capped; ++i)
  {
    const glm::ivec3 c = RemeshDeferredRing_.front();
    try
    {
      if (!Dirty.Contains(c))
        Dirty.MarkDirty(c);
    }
    catch (const std::bad_alloc &)
    {
      // Retry this same head on the next drain, retaining both indexes.
      break;
    }
    RemeshDeferredRing_.pop_front();
    RemeshDeferredSet_.erase(c);
  }
}

bool UChunkMeshCache::FindNearestMissingGreedyMesh(
    const UBlockWorld &world, glm::ivec3 center_ground_chunk, int radius_chunks,
    glm::ivec3 &out_coord) const
{
  if (radius_chunks < 0)
  {
    return false;
  }
  if (NearestMemo.epoch == HoleQueryEpoch &&
      NearestMemo.center == center_ground_chunk &&
      NearestMemo.radius == radius_chunks)
  {
    if (NearestMemo.found)
    {
      out_coord = NearestMemo.coord;
    }
    return NearestMemo.found;
  }
  // Ring-order + early exit. ForEachChunk over the whole resident set used to
  // cost 70–120ms mesh_emerge_prep on hole frames (CB spike_holes) while
  // searching for a nearest xz that is usually underfeet (r≤1).
  // Ground-focus queries inspect the configured vertical world range. A
  // concrete vertical focus narrows the scan to its presentable slice band.
  const UChunkManager &chunks = world.GetChunkManager();
  int cy_scan_lo = world.GetVerticalProfile().MinChunkY(CHUNK_SIZE);
  int cy_scan_hi = world.GetVerticalProfile().MaxChunkY(CHUNK_SIZE);
  if (center_ground_chunk.y != 0)
  {
    cy_scan_lo = RepairBlockBandLower(center_ground_chunk.y, 1, cy_scan_lo);
    cy_scan_hi = RepairBlockBandUpper(center_ground_chunk.y, 1, cy_scan_hi);
  }
  auto chunk_is_solid_missing = [&](glm::ivec3 coord) -> bool
  {
    if (HasMeshSatisfyingColumnReady(coord))
    {
      return false;
    }
    // SRBR-P0.2: do not skip Inflight/PendingGpu — HasMissing still counts
    // them; skipping left pin aiming rim while underfeet hole was Inflight
    // (094710 dirty=0 miss=1). PipelineOwns/keep-Dirty handle dual feed.
    const UChunk *chunk = chunks.GetChunk(coord);
    if (!chunk)
    {
      return false;
    }
    const bool any_solid = !chunk->IsAirOnly();
    if (!any_solid)
    {
      return false;
    }
    // SoftDefer-empty far below focus cy must not win nearest (enter SoT is
    // presentable band; 100846 pinned miss_cy=0 bedrock while uf_ready=1).
    constexpr int kSoftDeferEmptyNearestCySlack = 1;
    if (HasGreedyMesh(coord) && !HasDrawableGreedyMesh(coord) &&
        ChunkRepairAxisDistance(coord.y, center_ground_chunk.y) >
            kSoftDeferEmptyNearestCySlack)
    {
      return false;
    }
    return true;
  };
  bool found = false;
  glm::ivec3 best{0};
  // Probe nearby rings first. For large or vertically sparse queries,
  // visit residents once in the same logical (ring, height, z, x, y) order.
  using Rank = std::tuple<int64_t, int64_t, int, int, int>;
  Rank best_rank{};
  auto consider = [&](glm::ivec3 coord, int64_t ring) {
    const Rank rank{ring, ChunkRepairAxisDistance(coord.y, center_ground_chunk.y),
                    coord.z, coord.x, coord.y};
    if ((!found || rank < best_rank) && chunk_is_solid_missing(coord))
    {
      best_rank = rank;
      best = coord;
      found = true;
    }
  };
  const int64_t height = int64_t(cy_scan_hi) - cy_scan_lo + 1;
  const auto probes = std::max<size_t>(256, chunks.GetResidentChunkCount());
  for (int64_t ring = 0; height > 0 && ring <= radius_chunks && !found; ++ring)
  {
    const uint64_t side = 2 * ring + 1;
    if (side > probes / uint64_t(height) / side)
    {
      chunks.ForEachChunk([&](const UChunk &chunk) {
        const auto coord = chunk.GetCoord();
        if (coord.y < cy_scan_lo || coord.y > cy_scan_hi) return;
        const auto distance = ChunkRepairHorizontalDistance(
            {coord.x, coord.z}, {center_ground_chunk.x, center_ground_chunk.z});
        if (distance >= ring && distance <= radius_chunks)
          consider(coord, distance);
      });
      break;
    }
    for (int64_t dz = -ring; dz <= ring; ++dz)
    {
      const auto z = int64_t(center_ground_chunk.z) + dz;
      if (z < INT_MIN || z > INT_MAX) continue;
      const auto step = std::abs(dz) == ring ? 1 : 2 * ring;
      for (int64_t dx = -ring; dx <= ring; dx += step)
      {
        const auto x = int64_t(center_ground_chunk.x) + dx;
        if (x < INT_MIN || x > INT_MAX) continue;
        for (int cy = cy_scan_lo; cy <= cy_scan_hi; ++cy)
          consider({int(x), cy, int(z)}, ring);
      }
    }
  }
  NearestMemo.epoch = HoleQueryEpoch;
  NearestMemo.center = center_ground_chunk;
  NearestMemo.radius = radius_chunks;
  NearestMemo.found = found;
  NearestMemo.coord = best;
  if (found)
  {
    out_coord = best;
  }
  return found;
}

void UChunkMeshCache::BumpChunkMeshRevision(glm::ivec3 chunk_coord,
                                            MeshRevisionBumpReason reason)
{
  const uint64_t revision_before = MeshRevisions.Current(chunk_coord);
  const uint64_t mesh_revision = MeshRevisions.Bump(chunk_coord);
  // Demand geometry must follow this same source-revision domain. A demand can
  // be noted before MarkDirty bumps the mesh generation, so advance the target
  // here rather than comparing Chunk::ContentRevision with PublishedRev.
  if (kChunkDemandShadow())
  {
    UChunkRenderDemandStore &demand = GetRenderDemandStore();
    if (const ChunkRenderDemandRecord *rec = demand.Find(chunk_coord))
    {
      if (rec->desired_geom_rev != mesh_revision &&
          (rec->desired_geom_rev != 0 || rec->desired_light_rev != 0 ||
           rec->desired_coverage_gen != 0 || rec->face_debt_mask != 0))
      {
        const uint64_t desired_light = rec->desired_light_rev;
        const uint64_t desired_coverage = rec->desired_coverage_gen;
        demand.NoteDemand(chunk_coord, mesh_revision, desired_light,
                          desired_coverage);
      }
    }
  }
  if (UJobStageTrace::VisualBlackTraceEnabled())
  {
    DemandTransitionSpan trace{};
    trace.cx = chunk_coord.x;
    trace.cy = chunk_coord.y;
    trace.cz = chunk_coord.z;
    trace.world_epoch = CaptureStore.WorldEpoch();
    trace.mesh_revision_before = revision_before;
    trace.mesh_revision_after = mesh_revision;
    trace.mesh_revision_bump_reason = reason;
    trace.mesh_dirty_queue_kind = GetDirtyQueueTrace(
        chunk_coord, trace.mesh_dirty_queue_index, trace.mesh_dirty_queue_size);
    trace.mesh_dirty_queue_age_frames = Dirty.GetEnqueueAgeFrames(chunk_coord);
    if (const auto source_it = ActiveMeshSourceRevision.find(chunk_coord);
        source_it != ActiveMeshSourceRevision.end())
    {
      trace.has_active_mesh_source_revision = 1;
      trace.active_mesh_source_revision = source_it->second;
    }
    if (const auto capture_it = PendingCaptureSet_.find(chunk_coord);
        capture_it != PendingCaptureSet_.end())
    {
      trace.has_pending_capture = 1;
      trace.pending_capture_source_revision =
          capture_it->second.source_revision;
    }
    if (const auto ready_it = PendingCaptureReady_.find(chunk_coord);
        ready_it != PendingCaptureReady_.end())
    {
      trace.has_pending_capture_ready = 1;
      trace.pending_capture_ready_source_revision = ready_it->second;
    }
    trace.async_builder_inflight =
        AsyncBuilder && AsyncBuilder->IsInFlight(chunk_coord) ? 1 : 0;
    trace.gpu_extract_inflight =
        GpuExtractInFlight.count(chunk_coord) > 0 ? 1 : 0;
    trace.pending_gpu_apply = IsPendingGpuApply(chunk_coord) ? 1 : 0;
    trace.pending_gpu_queued = IsPendingGpuQueued(chunk_coord) ? 1 : 0;
    trace.pending_gpu_kicked_or_dispatched =
        IsPendingGpuKickedOrDispatched(chunk_coord) ? 1 : 0;
    trace.mesh_scheduled_this_frame =
        ScheduledThisFrame_.count(chunk_coord) > 0 ? 1 : 0;
    if (const ChunkRenderDemandRecord *rec =
            GetRenderDemandStore().Find(chunk_coord))
    {
      trace.incarnation = rec->incarnation;
      trace.previous_attempt_id = rec->active_attempt_id;
      trace.attempt_id = rec->active_attempt_id;
      trace.previous_desired_geom_rev = rec->desired_geom_rev;
      trace.desired_geom_rev = rec->desired_geom_rev;
      trace.previous_desired_light_rev = rec->desired_light_rev;
      trace.desired_light_rev = rec->desired_light_rev;
      trace.previous_desired_coverage_gen = rec->desired_coverage_gen;
      trace.desired_coverage_gen = rec->desired_coverage_gen;
      trace.previous_published_geom_rev = rec->published_geom_rev;
      trace.published_geom_rev = rec->published_geom_rev;
      trace.previous_published_light_rev = rec->published_light_rev;
      trace.published_light_rev = rec->published_light_rev;
      trace.previous_published_coverage_gen = rec->published_coverage_gen;
      trace.published_coverage_gen = rec->published_coverage_gen;
      trace.face_debt_mask = rec->face_debt_mask;
      trace.overlay_face_debt_mask = rec->overlay_face_debt_mask;
      trace.peer_face_debt_mask = rec->peer_face_debt_mask;
      trace.previous_stage = rec->active_stage;
      trace.stage = rec->active_stage;
      trace.had_active_attempt = rec->has_active_attempt ? 1 : 0;
      trace.has_active_attempt = rec->has_active_attempt ? 1 : 0;
      trace.retained_awaiting_successor =
          rec->retained_awaiting_successor ? 1 : 0;
    }
    if (Dirty.Contains(chunk_coord))
    {
      trace.mesh_owner_flags |= 1u << 0;
    }
    if (ActiveMeshSourceRevision.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 1;
    }
    if (PendingCaptureSet_.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 2;
    }
    if (PendingCaptureReady_.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 3;
    }
    if (AsyncBuilder && AsyncBuilder->IsInFlight(chunk_coord))
    {
      trace.mesh_owner_flags |= 1u << 4;
    }
    if (GpuExtractInFlight.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 5;
    }
    if (IsPendingGpuApply(chunk_coord))
    {
      trace.mesh_owner_flags |= 1u << 6;
    }
    if (RemeshAfterApply.count(chunk_coord) > 0)
    {
      trace.mesh_owner_flags |= 1u << 7;
    }
    UJobStageTrace::NoteMeshRevisionBump(trace, revision_before, mesh_revision,
                                         reason, trace.mesh_owner_flags);
  }
  CaptureStore.Invalidate(chunk_coord);
}

void UChunkMeshCache::PumpCaptureWorkerCommits(const UBlockWorld *world,
                                               const UBlockRegistry *registry)
{
  if (!WorkerCaptureEnabled_)
  {
    return;
  }
  EnsureCaptureWorker();
  if (CaptureWorker && world != nullptr)
  {
    CaptureWorker->PumpUntilIdle(std::chrono::milliseconds(2));
    DrainCaptureWorkerCommits(*world, registry);
  }
}

void UChunkMeshCache::PrefetchMeshCapture(const UBlockWorld &world,
                                          glm::ivec3 chunk_coord,
                                          const UBlockRegistry *registry)
try
{
  if (!ConfigureCapturePolicy(world))
    return;
  CaptureStore.SetNeighborVisualDrawableFn(CacheNeighborVisuallyDrawable, this);
  const uint64_t rev = MeshRevisions.Current(chunk_coord);
  if (CaptureStore.TryGet(world, chunk_coord, rev))
  {
    return;
  }
  if (WorkerCaptureEnabled_)
    (void)SubmitWorkerCapture(world, registry, chunk_coord, rev);
  else
    (void)CaptureAndCommitOnMain(world, registry, chunk_coord, rev);
}
catch (const std::bad_alloc &)
{
  // Prefetch can be skipped. The normal mesh request can capture on demand.
}

void UChunkMeshCache::InvalidateMeshCapture(glm::ivec3 chunk_coord)
{
  CaptureStore.Invalidate(chunk_coord);
}

void UChunkMeshCache::InvalidateInFlightMeshBuild(glm::ivec3 chunk_coord)
{
  InvalidateInFlightMeshBuild(chunk_coord, MeshRevisionBumpReason::InvalidatedInFlight);
}

void UChunkMeshCache::InvalidateInFlightMeshBuild(glm::ivec3 chunk_coord,
                                                 MeshRevisionBumpReason reason)
{
  DropPublishedLightRefresh(chunk_coord);
  DropGeometryAwaitingLight(chunk_coord);
  DropReturnedMeshResult(chunk_coord);
  DropGpuDelivery(chunk_coord);
  ActiveMeshSourceRevision.erase(chunk_coord);
  RemeshAfterApply.erase(chunk_coord);
  BumpChunkMeshRevision(chunk_coord, reason);
}

bool UChunkMeshCache::HasDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                     int radius_chunks) const
{
  return CountDirtyWithinHorizontalRadius(center_chunk, radius_chunks) > 0;
}

int UChunkMeshCache::CountDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                      int radius_chunks) const
{
  LastFocusDirtyReconcileDelta_ = 0;
  return Dirty.CountWithinHorizontalRadius(center_chunk, radius_chunks);
}

int UChunkMeshCache::ParkDirtyWithinHorizontalRadius(glm::ivec3 center_chunk,
                                                     int radius_chunks)
{
  if (radius_chunks < 0)
  {
    return 0;
  }
  int parked = 0;
  for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
  {
    const auto dx = ChunkRepairAxisDistance(it->x, center_chunk.x);
    const auto dz = ChunkRepairAxisDistance(it->z, center_chunk.z);
    if (std::max(dx, dz) <= radius_chunks)
    {
      it = Dirty.RemoveAt(it);
      ++parked;
    }
    else
    {
      ++it;
    }
  }
  return parked;
}

bool UChunkMeshCache::FindFirstDirtyInHorizontalRadius(
    glm::ivec3 center_chunk, int radius_chunks, glm::ivec3 &out_coord) const
{
  if (radius_chunks < 0)
  {
    return false;
  }
  for (const glm::ivec3 &coord : Dirty.Pending())
  {
    const auto dx = ChunkRepairAxisDistance(coord.x, center_chunk.x);
    const auto dz = ChunkRepairAxisDistance(coord.z, center_chunk.z);
    if (std::max(dx, dz) <= radius_chunks)
    {
      out_coord = coord;
      return true;
    }
  }
  return false;
}

size_t UChunkMeshCache::GetPendingGpuQueuedCount() const
{
  size_t n = 0;
  for (const PendingGpuApply &p : PendingGpuApplies)
  {
    if (p.phase == PendingGpuApply::Phase::Queued)
    {
      ++n;
    }
  }
  return n;
}

size_t UChunkMeshCache::GetPendingGpuKickedCount() const
{
  size_t n = GpuDelivery_ && GpuDelivery_->kick_handoff ? 1 : 0;
  for (const PendingGpuApply &p : PendingGpuApplies)
  {
    if (p.phase == PendingGpuApply::Phase::Kicked ||
        p.phase == PendingGpuApply::Phase::Dispatched)
    {
      ++n;
    }
  }
  return n;
}

int UChunkMeshCache::CountPendingGpuAppliesInHorizontalRadius(
    glm::ivec3 center_ground_chunk, int radius_chunks) const
{
  if (radius_chunks < 0)
  {
    return 0;
  }
  int count = 0;
  if (GpuDelivery_ && GpuDelivery_->kick_handoff)
  {
    const auto coord = GpuDelivery_->pending.coord;
    if (std::max(ChunkRepairAxisDistance(coord.x, center_ground_chunk.x),ChunkRepairAxisDistance(coord.z, center_ground_chunk.z))<=radius_chunks)
      ++count;
  }
  for (const PendingGpuApply &pending : PendingGpuApplies)
  {
    const auto dx = ChunkRepairAxisDistance(pending.coord.x, center_ground_chunk.x);
    const auto dz = ChunkRepairAxisDistance(pending.coord.z, center_ground_chunk.z);
    if (std::max(dx, dz) <= radius_chunks)
    {
      ++count;
    }
  }
  return count;
}

int UChunkMeshCache::DropRemeshDirtyBeyondRadius(glm::ivec3 center_chunk,
                                                 int keep_radius, int keep_cy,
                                                 bool remesh_only)
{
  if (keep_radius < 0)
  {
    return 0;
  }
  auto beyond_keep = [&](const glm::ivec3 &coord)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(coord.x, center_chunk.x),
                               ChunkRepairAxisDistance(coord.z, center_chunk.z));
    if (horiz > keep_radius)
    {
      return true;
    }
    if (keep_cy != kNoChunkSlice &&
        ChunkRepairAxisDistance(coord.y, center_chunk.y) > keep_cy)
    {
      return true;
    }
    return false;
  };
  const auto trace_dirty_owner = [&](glm::ivec3 coord, const char *event)
  {
    static const auto target = []() -> std::optional<glm::ivec3>
    {
      const char *value = std::getenv("CUBA_TRACE_DIRTY_OWNER");
      int x = 0, y = 0, z = 0;
      if (value && std::sscanf(value, "%d,%d,%d", &x, &y, &z) == 3)
        return glm::ivec3(x, y, z);
      return {};
    }();
    static unsigned emitted = 0;
    if (!target || coord != *target || emitted >= 64)
      return;
    ++emitted;
    const auto published = GetMeshPublishRevs(coord);
    std::ostringstream message;
    message << "event=" << event << " coord=(" << coord.x << "," << coord.y
            << "," << coord.z << ") origin=drop_remesh_beyond_radius"
            << " center=(" << center_chunk.x << "," << center_chunk.y << ","
            << center_chunk.z << ") keep_radius=" << keep_radius
            << " keep_cy=" << keep_cy << " remesh_only=" << remesh_only
            << " first_mesh=" << Dirty.IsFirstMesh(coord)
            << " priority_remesh=" << Dirty.IsPriorityRemesh(coord)
            << " drawable=" << HasDrawableGreedyMesh(coord)
            << " published_draw=" << HasPublishedSectionDraw(coord)
            << " provisional=" << HasProvisionalLightPreview(coord)
            << " geometry_revision=" << MeshRevisions.Current(coord)
            << " published_geometry_revision=" << published.geom_rev;
    CubatariumLogInfo("DirtyOwner", message.str());
  };
  const auto has_live_light_repair_ticket = [this](glm::ivec3 coord)
  { return IsLightRepairRemesh && IsLightRepairRemesh(coord); };
  // The scheduling focus can extend past the render radius. Pruning
  // its first meshes here cancels the just-admitted stop repair each tick.
  const int first_mesh_radius = std::max(RenderDistanceChunks, MeshFocusRadiusChunks);
  int dropped = 0;
  constexpr int kMaxDropPerCall = 6; // A28 T1: DirtyDropped/period ≤800 target
  for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
  {
    if (dropped >= kMaxDropPerCall)
    {
      break;
    }
    if (!beyond_keep(*it))
    {
      ++it;
      continue;
    }
    trace_dirty_owner(*it, "visit");
    // The eye shell is smaller than the required first-paint ring. An actual
    // FirstMesh ticket in that ring must keep its executable owner, including
    // cross-only predecessors and sections outside the preferred Y band.
    // Retire farther work with the existing policy and drop budget below.
    if (MeshFocusValid && Dirty.IsFirstMesh(*it) &&
        std::max(std::abs(static_cast<int64_t>(it->x) - MeshFocusGroundChunk.x),
                 std::abs(static_cast<int64_t>(it->z) - MeshFocusGroundChunk.z)) <=
            static_cast<int64_t>(first_mesh_radius))
    {
      trace_dirty_owner(*it, "retain_required_first_mesh");
      ++it;
      continue;
    }
    // A visible LightRepair obligation can live in the ordinary remesh lane
    // while its column ticket remains active. Pruning by queue class alone
    // repeatedly erased those slices after stop, then the visual census
    // re-admitted them on the next frame. Preserve both explicit priority
    // entries and ordinary remesh entries that still have a live repair owner.
    if (Dirty.IsPriorityRemesh(*it) || has_live_light_repair_ticket(*it))
    {
      ++it;
      continue;
    }
    // Cruise: never drop first-mesh Dirty (creates holes in the focus ring).
    // Empty SoftDefer placeholders are !Drawable — protect like !HasGreedy.
    // Phase 5.7R7.2.1: Cut B fingerprint/cheap SoftDefer skip reverted after
    // manual 093849 schedule_ok/dirty_fm starve (keep Cut A cull diet only).
    if (remesh_only && !HasDrawableGreedyMesh(*it) &&
        RemeshAfterApply.find(*it) == RemeshAfterApply.end())
    {
      ++it;
      continue;
    }
    trace_dirty_owner(*it, "drop");
    RemeshAfterApply.erase(*it);
    it = Dirty.RemoveAt(it);
    ++dropped;
  }
  for (auto it = RemeshAfterApply.begin(); it != RemeshAfterApply.end();)
  {
    if (dropped >= kMaxDropPerCall)
    {
      break;
    }
    if (beyond_keep(it->first) && !has_live_light_repair_ticket(it->first))
    {
      it = RemeshAfterApply.erase(it);
      ++dropped;
    }
    else
    {
      ++it;
    }
  }
  return dropped;
}

int UChunkMeshCache::DropFarFirstMeshDirtyBeyondRadius(glm::ivec3 center_chunk,
                                                       int keep_radius,
                                                       int keep_cy)
{
  if (keep_radius < 0)
  {
    return 0;
  }
  auto beyond_keep = [&](const glm::ivec3 &coord)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(coord.x, center_chunk.x),
                               ChunkRepairAxisDistance(coord.z, center_chunk.z));
    if (horiz > keep_radius)
    {
      return true;
    }
    if (keep_cy != kNoChunkSlice &&
        ChunkRepairAxisDistance(coord.y, center_chunk.y) > keep_cy)
    {
      return true;
    }
    return false;
  };
  int dropped = 0;
  constexpr int kMaxDropPerCall = 4; // A28 T1: never mass-drop FM into thrash
  for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
  {
    if (dropped >= kMaxDropPerCall)
    {
      break;
    }
    if (!beyond_keep(*it) || !Dirty.IsFirstMesh(*it))
    {
      ++it;
      continue;
    }
    RemeshAfterApply.erase(*it);
    it = Dirty.RemoveAt(it);
    ++dropped;
  }
  return dropped;
}

int UChunkMeshCache::PruneGhostDirty(UBlockWorld &world, int cap, int *examined)
{
  // Merge the two FIFO heads by admission/last-visit rank. Moving both
  // owners behind the watermark prevents a second visit to the same chunk.
  const auto watermark = Dirty.MaintenanceSequence;
  auto &pending = Dirty.EnqueueFrameByCoord;
  auto &head = Dirty.MaintenanceHead;
  int visits = 0, removed = 0;
  while (visits < cap && (!pending.empty() || !RemeshAfterApply.empty()))
  {
    const bool dirty_first = RemeshAfterApply.empty() ||
        (!pending.empty() && pending.at(head).rank <= RemeshAfterApply.Rank());
    const auto key = dirty_first ? head : RemeshAfterApply.Head();
    const auto oldest = dirty_first ? pending.at(key).rank : RemeshAfterApply.Rank();
    if (oldest > watermark)
      break;
    ++visits;
    const bool queued = pending.count(key) != 0;
    if (ShouldPruneGhostDirtyCoord(world.GetChunkManager().HasChunk(key)))
    {
      if (queued)
        Dirty.Erase(key);
      RemeshAfterApply.erase(key);
      ++removed;
      continue;
    }
    const auto rank = MeshMaintenanceOrder::Advance(Dirty.MaintenanceSequence);
    if (queued)
      MeshMaintenanceOrder::Visit(pending, head, key, rank);
    if (RemeshAfterApply.count(key))
      RemeshAfterApply.Visit(key, rank);
  }
  if (examined)
    *examined = visits;
  // SoftDeferHeld keeps spawn ownership across unload/reload.
  return removed;
}

bool UChunkMeshCache::HasDirtyInColumnBand(glm::ivec2 ground_xz, int min_y,
                                           int max_y) const
{
  const int cy0 = FloorDiv(min_y, CHUNK_SIZE);
  const int cy1 = FloorDiv(max_y, CHUNK_SIZE);
  for (const glm::ivec3 &coord : Dirty.Pending())
  {
    if (coord.x == ground_xz.x && coord.z == ground_xz.y && coord.y >= cy0 &&
        coord.y <= cy1)
    {
      return true;
    }
  }
  return false;
}

bool UChunkMeshCache::HasSoftDeferHeldInColumn(glm::ivec2 ground_xz) const
{
  for (const glm::ivec3 &coord : SoftDeferHeld)
  {
    if (coord.x == ground_xz.x && coord.z == ground_xz.y)
    {
      return true;
    }
  }
  return false;
}

bool UChunkMeshCache::HoldSoftDeferFirstMesh(glm::ivec3 chunk_coord)
{
  if (!OnSoftDeferHeld)
    return false;
  if (SoftDeferHeld.count(chunk_coord) > 0)
    return true;
  if (SoftDeferHeld.size() >= kSoftDeferHeldCapacity)
    return false;

  // The caller keeps its executable request until both the local membership
  // and the initial ColumnFlow notice are in place.
  try
  {
    SoftDeferHeld.insert(chunk_coord);
    SoftDeferHeldAge.insert_or_assign(chunk_coord, 0);
    OnSoftDeferHeld(chunk_coord);
  }
  catch (const std::bad_alloc &)
  {
    SoftDeferHeldAge.erase(chunk_coord);
    SoftDeferHeld.erase(chunk_coord);
    return false;
  }
  return true;
}

void UChunkMeshCache::HoldEnterTerminal(glm::ivec3 chunk_coord)
{
  if (HoldSoftDeferFirstMesh(chunk_coord))
    EnterTerminalHeld.insert(chunk_coord);
}

void UChunkMeshCache::ClearEnterTerminalHeld()
{
  EnterTerminalHeld.clear();
  ClearEnterGateDoneColumns();
  ClearEnterVoidTelemLitReadyFn();
  EnterPhantomDirtyPrunedTotal = 0;
}

void UChunkMeshCache::SyncEnterGateDoneColumns(
    const std::vector<glm::ivec2> &done_cols)
{
  EnterGateDoneColumns.clear();
  EnterGateDoneColumns.insert(done_cols.begin(), done_cols.end());
}

void UChunkMeshCache::ClearEnterGateDoneColumns()
{
  EnterGateDoneColumns.clear();
}

int UChunkMeshCache::PruneEnterPhantomDirty(const UBlockWorld &world)
{
  if (!EnterGpuQuiesceDrain)
  {
    return 0;
  }
  int pruned = 0;
  for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end();)
  {
    const glm::ivec3 &c = *it;
    // Terminal hold protects an already visible mesh from enter-time churn.
    // A held coordinate with no drawable FirstMesh is still a live visual
    // obligation, not a phantom queue entry.
    const bool terminal_mesh_drawable =
        EnterTerminalHeld.count(c) > 0 && HasDrawableGreedyMesh(c);
    if (ShouldPruneEnterPhantomDirtyCoord(
            terminal_mesh_drawable, world.GetChunkManager().HasChunk(c),
            terminal_mesh_drawable && IsPublishedMeshCurrentForInputs(c, world),
            Dirty.IsPriorityRemesh(c)))
    {
      RemeshAfterApply.erase(c);
      it = Dirty.RemoveAt(it);
      ++pruned;
      continue;
    }
    // Resident FirstMesh / SoftDefer-empty holes keep Dirty — MarkEnter owns.
    ++it;
  }
  EnterPhantomDirtyPrunedTotal += static_cast<uint64_t>(pruned);
  return pruned;
}

void UChunkMeshCache::ClearDirtyAndRemeshAfterApply(glm::ivec3 chunk_coord)
{
  Dirty.Erase(chunk_coord);
  RemeshAfterApply.erase(chunk_coord);
}

void UChunkMeshCache::NoteSoftDeferEmptyPublishAvoided(glm::ivec3 coord)
{
  SoftDeferEmptyAvoidFrames[coord] = 0;
  ++SoftDeferEmptyPublishAvoided;
}

bool UChunkMeshCache::TryHoldSoftDeferEmptyResult(glm::ivec3 coord)
{
  bool staged = false;
  try
  {
    staged = SoftDeferEmptyAvoidFrames.try_emplace(coord, 0).second;
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  if (!HoldSoftDeferFirstMesh(coord))
  {
    if (staged)
      SoftDeferEmptyAvoidFrames.erase(coord);
    return false;
  }
  NoteSoftDeferEmptyPublishAvoided(coord);
  return true;
}

int UChunkMeshCache::PriorLitHold::ElapsedMs(std::chrono::steady_clock::time_point now) const
{
  if (!attempts || now <= started) return 0;
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - started);
  return elapsed.count() >= kPriorLitConvergeDeadlineMs
             ? kPriorLitConvergeDeadlineMs : static_cast<int>(elapsed.count());
}

void UChunkMeshCache::NotePriorLitHold(glm::ivec3 coord)
{
  auto &hold = PriorLitHolds[coord];
  // A reserved node may still be rolled back before the first successful
  // retry handoff. Only a committed hold starts the clock, and only once.
  if (!hold.attempts)
  {
    hold.started = std::chrono::steady_clock::now();
    ++PriorLitHoldN;
  }
  if (hold.attempts < (std::numeric_limits<int>::max)()) ++hold.attempts;
  PriorLitHoldAgeMax = (std::max)(PriorLitHoldAgeMax, hold.attempts);
}

void UChunkMeshCache::ClearPriorLitHoldAge(glm::ivec3 coord)
{
  const auto it = PriorLitHolds.find(coord);
  if (it == PriorLitHolds.end()) return;
  if (it->second.attempts && PriorLitHoldN) --PriorLitHoldN;
  PriorLitHolds.erase(it);
}

int UChunkMeshCache::GetPriorLitHoldAgeMs(glm::ivec3 coord) const
{
  const auto it = PriorLitHolds.find(coord);
  return it == PriorLitHolds.end() ? 0 : it->second.ElapsedMs(std::chrono::steady_clock::now());
}

void UChunkMeshCache::AgeSoftDeferEmptyAvoidFrames()
{
  for (auto it = SoftDeferEmptyAvoidFrames.begin();
       it != SoftDeferEmptyAvoidFrames.end();)
  {
    ++it->second;
    if (it->second > 120)
    {
      it = SoftDeferEmptyAvoidFrames.erase(it);
    }
    else
    {
      ++it;
    }
  }
}

void UChunkMeshCache::MaybeMarkDirtyAfterSoftDeferEmptyAvoid(glm::ivec3 coord,
                                                           bool consuming_dirty)
{
  const bool has_ticket =
      IsPendingGpuApply(coord) || HasInflightMeshBuild(coord) ||
      IsPendingGpuQueued(coord) || IsPendingGpuKickedOrDispatched(coord) ||
      (!consuming_dirty && Dirty.Contains(coord));
  int frames = 999;
  const auto it = SoftDeferEmptyAvoidFrames.find(coord);
  if (it != SoftDeferEmptyAvoidFrames.end())
  {
    frames = it->second;
  }
  const bool underfeet =
      MeshFocusValid &&
      MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk) <= 1;
  if (SoftDeferEmptyShouldMarkDirtyAfterAvoid(has_ticket, frames, 4, underfeet))
  {
    if (SoftDeferHeld.count(coord) > 0)
      TryReleaseSoftDeferToDirty(coord);
    else
      MarkDirtyPriority(coord);
  }
  else if (consuming_dirty)
  {
    Dirty.Erase(coord);
  }
}

bool UChunkMeshCache::TryReleaseSoftDeferToDirty(glm::ivec3 coord)
{
  auto hold = SoftDeferHeld.extract(coord);
  try
  {
    MarkDirtyPriority(coord);
  }
  catch (const std::bad_alloc &)
  {
    // Dirty can already own the request if the revision update refused.
  }
  if (!Dirty.Contains(coord))
  {
    // Inserting the same node back cannot grow the original bucket load.
    SoftDeferHeld.insert(std::move(hold));
    return false;
  }
  SoftDeferHeldAge.erase(coord);
  return true;
}

void UChunkMeshCache::RequeueSoftDeferHeld()
{
  if (SoftDeferHeld.empty())
  {
    SoftDeferHeldAge.clear();
    return;
  }
  const int kRequeueBudget = std::max(0, WorkAdmission.softdefer_requeue);
  int requeued = 0;
  const auto refresh_limit = MeshScheduleBudget::Begin(
      MeshScheduleBudget::Pass::Held, SoftDeferHeld.size());
  size_t ticket_refresh = 0;
  const int dirty_fm_live = GetLiveDirtyFirstMeshCount();
  for (auto it = SoftDeferHeld.begin(); it != SoftDeferHeld.end();)
  {
    const glm::ivec3 coord = *it;
    // Era51b: enter SoftDefer terminal keeps SoftDeferHeld even if drawable
    // FullyDark (Hide⇒Ticket — exclude from void telem / no Dirty requeue).
    if (EnterGpuQuiesceDrain && EnterTerminalHeld.count(coord) > 0 &&
        HasDrawableGreedyMesh(coord))
    {
      ++it;
      continue;
    }
    if (HasDrawableGreedyMesh(coord) || IsPendingGpuApply(coord) ||
        HasInflightMeshBuild(coord) || Dirty.Contains(coord) ||
        HasMeshSatisfyingColumnReady(coord))
    {
      SoftDeferHeldAge.erase(coord);
      it = SoftDeferHeld.erase(it);
      continue;
    }
    // SRBR-P0/enter: keep Held until resident — erase lost spawn ownership
    // (manual 143303: missing=1 dirty=0 ring stuck ~96%).
    if (!ShouldAdmitDirtyCoord(coord))
    {
      ++it;
      continue;
    }
    const bool still_deferred = ShouldDeferBakedMeshUntilLit(coord);
    int horiz = 999;
    bool in_focus = false;
    if (MeshFocusValid)
    {
      horiz = MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk);
      in_focus = horiz <= MeshFocusRadiusChunks;
    }
    const bool miss_or_focus = StarveRemeshForHoles || in_focus;
    // Era22/Era24: refresh FirstMesh Contains while Held. Under miss/focus
    // SoftDefer empty ownership — rim soft cap (not global 2).
    const auto ticket_cap = miss_or_focus ? refresh_limit : std::min<size_t>(refresh_limit, 2);
    if (OnSoftDeferHeld && ticket_refresh < ticket_cap)
    {
      ++ticket_refresh;
      try
      {
        OnSoftDeferHeld(coord);
      }
      catch (const std::bad_alloc &)
      {
        ++it;
        continue;
      }
    }
    int &held_age = SoftDeferHeldAge[coord];
    if (held_age < INT_MAX) ++held_age;
    // R4.3: protect-ring witness stuck in ticket-only Held with empty Dirty FM
    // → force MarkDirty so schedule→GPU finish can progress.
    // R4.5.2: nh≤2 force Dirty even when dirty_fm_live>0 (only this coord).
    const bool near_force_dirty = MeshFocusValid && horiz <= 2 &&
                                  (StarveRemeshForHoles || miss_or_focus) &&
                                  held_age >= 4 && ShouldAdmitDirtyCoord(coord);
    const bool witness_protect = MeshFocusValid && horiz <= 4 &&
                                 (StarveRemeshForHoles || miss_or_focus) &&
                                 dirty_fm_live == 0 && held_age >= 4 &&
                                 ShouldAdmitDirtyCoord(coord);
    if ((witness_protect || near_force_dirty) && still_deferred)
    {
      ++it;
      if (TryReleaseSoftDeferToDirty(coord))
        ++requeued;
      continue;
    }
    // ColPipe P5: while SoftDefer still holds publication, ticket-only —
    // MarkDirty every tick refeeds dirty_revisit + remesh thrash.
    if (still_deferred)
    {
      ++it;
      continue;
    }
    // SoftDefer lifted: one Dirty admit then drop Held (FirstMesh owns heal).
    // EnterLitQuiesce spawn undrawn: force transfer even when Dirty admit is
    // exhausted — otherwise Held+ticket orphan miss+async (225948).
    const bool enter_spawn_transfer = EnterLitQuiesceKeepSpawnUndrawnDirty(
        EnterLitQuiesce, HasDrawableGreedyMesh(coord), horiz,
        kVisualStageLitDrawableHoriz);
    if (!enter_spawn_transfer &&
        (requeued >= kRequeueBudget || !TryConsumeDirtyAdmit()))
    {
      ++it;
      continue;
    }
    ++it;
    if (TryReleaseSoftDeferToDirty(coord))
      ++requeued;
    else if (!enter_spawn_transfer)
      ++DirtyAdmitRemaining;
  }
  // Drop age entries for coords no longer Held (other erase sites).
  for (auto ait = SoftDeferHeldAge.begin(); ait != SoftDeferHeldAge.end();)
  {
    if (SoftDeferHeld.count(ait->first) == 0)
    {
      ait = SoftDeferHeldAge.erase(ait);
    }
    else
    {
      ++ait;
    }
  }
}

bool UChunkMeshCache::ShouldBumpChunkMeshRevisionOnDirty(
    glm::ivec3 chunk_coord, MeshRevisionBumpReason reason) const
{
  if (reason != MeshRevisionBumpReason::PriorityRelitInstallRepair &&
      reason != MeshRevisionBumpReason::PriorityLightDependencyRepair)
  {
    return true;
  }

  // Light-only repair changes a mesh input, not voxel geometry. If a newer
  // geometry revision is already waiting for publication, retain that target
  // and let its fresh light/input stamps cover the repair. Advancing geometry
  // again only invalidates pending work and can keep the drawable predecessor
  // permanently behind.
  return MeshRevisions.Current(chunk_coord) <=
         GetMeshPublishRevs(chunk_coord).geom_rev;
}

bool UChunkMeshCache::TryPrepareRenderLight(
    uint64_t source_world_epoch,
    const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *stamps,
    const SectionGeometryRenderInputs &geometry,
    const std::optional<SectionRenderLightSnapshot> &light, bool provisional,
    std::shared_ptr<SectionRenderLightBinding> &prepared,
    const SectionNoSurfaceProof *no_surface)
{
  prepared.reset();
  const auto trace = [&](const char *decision)
  {
    const glm::ivec3 coord = stamps ? (*stamps)[0].coord : geometry.coord;
    if (!IsPublicationTraceChunk(coord))
      return;
    std::ostringstream message;
    message << "resource coord=(" << coord.x << "," << coord.y << "," << coord.z
            << ") frame_epoch=" << MeshFocusFrameEpoch
            << " decision=" << decision
            << " source_epoch=" << source_world_epoch
            << " current_epoch=" << CaptureStore.WorldEpoch()
            << " geometry_valid=" << geometry.valid << " unknown_mask="
            << UnknownGeometryInputMask(stamps ? stamps->data() : nullptr)
            << " physical_snapshot=" << bool(light)
            << " provisional=" << provisional << " field_geometry_match="
            << (light && light->MatchesGeometry(geometry)) << " catalog_match="
            << (light && light->GeometryInputs().catalog == geometry.catalog);
    CubatariumLogInfo("ChunkPublication", message.str());
  };
  const auto reject = [&](const char *reason)
  {
    trace(reason);
    return false;
  };
  if (source_world_epoch == 0 ||
      source_world_epoch != CaptureStore.WorldEpoch())
    return reject("source_epoch");
  if (!PrepareRenderLight)
    return true;
  if (!GeometryMatchesSourceStamps(stamps, geometry))
    return reject("source_geometry");
  // This private geometry proof is independent of output light. An empty
  // result alone cannot bypass resource admission or certify physical light.
  if (no_surface && no_surface->Matches(geometry))
    return true;
  if (provisional)
    return reject("provisional_light");
  if (!light)
    return reject("missing_physical_snapshot");
  if (!light->MatchesGeometry(geometry))
    return reject("field_geometry");
  auto candidate = PrepareRenderLight(source_world_epoch, geometry, *light);
  if (source_world_epoch != CaptureStore.WorldEpoch())
    return reject("epoch_after_prepare");
  if (!candidate)
    return reject("resource_owner");
  if (!candidate->Matches(source_world_epoch, geometry, *light))
    return reject("binding_mismatch");
  prepared = std::move(candidate);
  trace("prepared");
  return true;
}

bool UChunkMeshCache::CanRefreshPublishedLight(
    const UBlockWorld &world, glm::ivec3 coord,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog) const
{
  const auto found = GreedyCache.find(coord);
  if (!PrepareRenderLight || !Render.GreedyMeshing ||
      Render.Lighting != LightingMode::Full ||
      world.GetLightingConfigurationIdentity() ==
          static_cast<uint64_t>(LightingMode::Flat) ||
      found == GreedyCache.end())
    return false;
  const auto &mesh = found->second;
  const auto trace = [&](const char *reason,
                         const SectionGeometryRenderInputs *current = nullptr)
  {
    if (!IsPublicationTraceChunk(coord))
      return;
    // One selected section only. Repeat a stable state at most every120 paints;
    // transitions retain the exact first refusal without logging every probe.
    const auto field = world.GetChunkManager().GetSectionLightField(coord);
    const auto revision = MeshRevisions.Current(coord);
    const auto field_revision = field ? field->GetRevision() : 0;
    auto &last_cache=detail::CallingMeshPublicationThreadState().LastCache;
    auto &last_state=detail::CallingMeshPublicationThreadState().LastState;
    auto &last_frame=detail::CallingMeshPublicationThreadState().LastFrame;
    std::ostringstream state;
    state << CaptureStore.WorldEpoch() << ':' << reason << ':' << revision
          << ':' << mesh.PublishRevs.geom_rev << ':' << field_revision;
    if (last_cache == this && last_state == state.str() &&
        MeshFocusFrameEpoch >= last_frame &&
        MeshFocusFrameEpoch - last_frame < 120)
      return;
    last_cache = this;
    last_state = state.str();
    last_frame = MeshFocusFrameEpoch;
    std::ostringstream message;
    message << "refresh_admission coord=(" << coord.x << ',' << coord.y << ','
            << coord.z << ") frame_epoch=" << MeshFocusFrameEpoch
            << " decision=" << reason
            << " world_epoch=" << CaptureStore.WorldEpoch()
            << " geometry_revision=" << revision
            << " published_geometry_revision=" << mesh.PublishRevs.geom_rev
            << " publication=" << mesh.PublishCount
            << " source_owner=" << ActiveMeshSourceRevision.count(coord)
            << " pending_gpu=" << IsPendingGpuApply(coord)
            << " bound_field_incarnation="
            << (mesh.RenderLight ? mesh.RenderLight->FieldIncarnation() : 0)
            << " bound_field_revision="
            << (mesh.RenderLight ? mesh.RenderLight->FieldRevision() : 0)
            << " live_field_incarnation="
            << (field ? field->GetIncarnation() : 0)
            << " live_field_revision=" << field_revision;
    if (current)
      for (size_t n = 0; n < current->stamps.size(); ++n)
      {
        const auto &old = mesh.RenderGeometryInputs.stamps[n];
        const auto &now = current->stamps[n];
        if (old.incarnation == now.incarnation && old.content == now.content &&
            old.missingEvidence == now.missingEvidence)
          continue;
        message << " changed_stamp=" << n << " input_coord=(" << now.coord.x
                << ',' << now.coord.y << ',' << now.coord.z
                << ") saved_incarnation=" << old.incarnation
                << " current_incarnation=" << now.incarnation
                << " saved_content=" << old.content
                << " current_content=" << now.content;
        break;
      }
    CubatariumLogInfo("ChunkPublication", message.str());
  };
  const auto reject = [&](const char *reason)
  {
    trace(reason);
    return false;
  };
  if (!mesh.RenderGeometryInputs.valid || !mesh.RenderLight)
    return reject("missing_publication_proof");
  const bool geometry_catalog_current =
      CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField
          ? SameGeometryCatalog(mesh.RenderGeometryInputs.catalog, catalog)
          : mesh.RenderGeometryInputs.catalog == catalog;
  if (!geometry_catalog_current)
    return reject("catalog");
  if (MeshRevisions.Current(coord) != mesh.PublishRevs.geom_rev)
    return reject("geometry_revision");
  if (ActiveMeshSourceRevision.count(coord) || IsPendingGpuApply(coord))
    return reject("active_geometry_owner");
  if (mesh.BoundaryOverlay.active &&
      mesh.BoundaryOverlay.missingNeighborFaces != 0)
    return reject("missing_neighbor_overlay");
  const auto current_geometry =
      world.CaptureGeometryRenderInputs(coord, catalog);
  if (!mesh.RenderGeometryInputs.Matches(current_geometry))
  {
    trace("geometry_inputs", &current_geometry);
    return false;
  }
  const auto compatible = [&](const auto &binding)
  {
    return binding && binding->SupportsLightRefresh() && binding->IsLive() &&
           binding->WorldEpoch() == CaptureStore.WorldEpoch() &&
           binding->GeometryInputs().Matches(mesh.RenderGeometryInputs);
  };
  if (!compatible(mesh.RenderLightBinding))
    return reject("cpu_binding");
  if (mesh.GpuResident && mesh.GpuQuadCount > 0 &&
      !compatible(mesh.GpuRenderLightBinding))
    return reject("gpu_binding");
  trace("eligible");
  return true;
}

bool UChunkMeshCache::QueuePublishedLightRefresh(
    const UBlockWorld &world, glm::ivec3 coord,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog)
try
{
  using Stage = PublishedLightRefreshTicket::Stage;
  if (const auto pending = PublishedLightRefreshPending_.find(coord);
      pending != PublishedLightRefreshPending_.end() &&
      pending->second.stage == Stage::RetireToStaleLight)
    return false;
  if (!CanRefreshPublishedLight(world, coord, catalog))
  {
    DropPublishedLightRefresh(coord);
    return false;
  }
  const auto &mesh = GreedyCache.at(coord);
  const auto retire_repair_hints = [&]()
  {
    Dirty.Erase(coord);
    RemeshAfterApply.erase(coord);
  };
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  const auto epoch = CaptureStore.WorldEpoch();
  auto &demand = GetRenderDemandStore();
  demand.NoteDemand(coord, mesh.PublishRevs.geom_rev,
                    chunk->GetLightFieldRevision(), 0, 0.0, epoch,
                    chunk->GetIncarnation());
  auto pending = PublishedLightRefreshPending_.find(coord);
  if (pending != PublishedLightRefreshPending_.end() &&
      pending->second.world_epoch == CaptureStore.WorldEpoch() &&
      pending->second.publication_count == mesh.PublishCount)
  {
    retire_repair_hints();
    return true;
  }
  // A repair hint is not new executable work. Enter warmup repeatedly asks
  // about already-current sections; creating an owner here would keep the
  // required-presentation barrier closed indefinitely after actual readiness.
  const auto light = world.CaptureRenderLightSnapshot(coord);
  const auto same_data = [&](const SectionRenderLightSnapshot &snapshot)
  {
    return light && snapshot.LightCatalog() == light->LightCatalog() &&
           snapshot.FieldIncarnation() == light->FieldIncarnation() &&
           snapshot.FieldRevision() == light->FieldRevision() &&
           snapshot.Volume() && light->Volume() &&
           (snapshot.Volume() == light->Volume() ||
            snapshot.Volume()->cells == light->Volume()->cells);
  };
  const auto current_binding = [&](const auto &binding)
  {
    return binding && light &&
           binding->Matches(epoch, mesh.RenderGeometryInputs, *light) &&
           same_data(binding->LightSnapshot());
  };
  if (light && light->LightCatalog() == catalog &&
      light->MatchesGeometry(mesh.RenderGeometryInputs) &&
      world.HasCompleteLightSamplingCalculation(coord, catalog) &&
      mesh.MeshedLightRevision == chunk->GetLightFieldRevision() &&
      mesh.PublishRevs.light_rev == chunk->GetLightFieldRevision() &&
      same_data(*mesh.RenderLight) &&
      current_binding(mesh.RenderLightBinding) &&
      (!(mesh.GpuResident && mesh.GpuQuadCount > 0) ||
       current_binding(mesh.GpuRenderLightBinding)))
  {
    PendingStaleLightRemeshes_.erase(coord);
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(),
                                       chunk->GetBlockIdRevision());
    demand.NotePublishedRevs(coord, mesh.PublishRevs.geom_rev,
                             mesh.PublishRevs.light_rev);
    DropPublishedLightRefresh(coord);
    retire_repair_hints();
    return true;
  }
  auto &queue = PublishedLightRefreshQueue_;
  if (pending == PublishedLightRefreshPending_.end())
  {
    const auto position = queue.insert(queue.end(), coord);
    try
    {
      PublishedLightRefreshPending_.emplace(
          coord, PublishedLightRefreshTicket{
                     epoch, mesh.PublishCount, Stage::Refresh, false,
                     NextPublishedLightRefreshTicket_ + 1, position});
    }
    catch (...)
    {
      queue.erase(position);
      throw;
    }
  }
  else
  {
    const auto position = pending->second.position;
    queue.splice(queue.end(), queue, position);
    pending->second = {epoch, mesh.PublishCount, Stage::Refresh, false,
                       NextPublishedLightRefreshTicket_ + 1, position};
  }
  ++NextPublishedLightRefreshTicket_;
  retire_repair_hints();
  return true;
}
catch (const std::bad_alloc &)
{
  return false;
}

bool UChunkMeshCache::RequestPublishedLightRefresh(
    const UBlockWorld &world, const UBlockRegistry &registry, glm::ivec3 coord)
{
  return QueuePublishedLightRefresh(world, coord,
                                    registry.GetDefinitionsCatalogSnapshot());
}

bool UChunkMeshCache::QueuePublishedLightHint(glm::ivec3 coord)
{
  const auto found = GreedyCache.find(coord);
  return RepairGuardWorld && found != GreedyCache.end() &&
         QueuePublishedLightRefresh(*RepairGuardWorld, coord,
                                    RepairGuardWorld->GetCurrentLightCatalog());
}

void UChunkMeshCache::DropPublishedLightRefresh(glm::ivec3 coord)
{
  const auto pending = PublishedLightRefreshPending_.find(coord);
  if (pending == PublishedLightRefreshPending_.end())
    return;
  PublishedLightRefreshQueue_.erase(pending->second.position);
  PublishedLightRefreshPending_.erase(pending);
}

void UChunkMeshCache::RetirePublishedLightRefreshToStaleLight(glm::ivec3 coord)
{
  const auto pending = PublishedLightRefreshPending_.find(coord);
  if (pending == PublishedLightRefreshPending_.end())
    return;
  pending->second.stage = PublishedLightRefreshTicket::Stage::RetireToStaleLight;
  try
  {
    PendingStaleLightRemeshes_.insert(coord);
  }
  catch (const std::bad_alloc &)
  {
    // The existing node retains both the cancellation and its successor.
    return;
  }
  DropPublishedLightRefresh(coord);
}

void UChunkMeshCache::ClearPublishedLightRefresh(bool keep_debt)
{
  if (keep_debt)
  {
    for (auto it = PublishedLightRefreshPending_.begin(); it != PublishedLightRefreshPending_.end();)
      RetirePublishedLightRefreshToStaleLight((it++)->first);
    return;
  }
  PublishedLightRefreshPending_.clear();
  PublishedLightRefreshQueue_.clear();
}

void UChunkMeshCache::FinishPublishedLightRefresh(const UBlockWorld &world,
                                                 glm::ivec3 coord)
{
  using Stage = PublishedLightRefreshTicket::Stage;
  auto pending = PublishedLightRefreshPending_.find(coord);
  const auto ticket = pending->second;
  const auto &mesh = GreedyCache.at(coord);
  const auto &chunks = world.GetChunkManager();
  const auto *chunk = chunks.GetChunk(coord);
  if (!chunk || chunk->GetIncarnation() != mesh.RenderGeometryInputs.stamps[0].incarnation ||
      ticket.world_epoch != CaptureStore.WorldEpoch() || !mesh.RenderLight)
  {
    DropPublishedLightRefresh(coord);
    return;
  }
  const auto geometry_revision = mesh.PublishRevs.geom_rev;
  const auto light_revision = mesh.PublishRevs.light_rev;
  const auto field_incarnation = mesh.RenderLight->FieldIncarnation();
  const auto field_revision = mesh.RenderLight->FieldRevision();
  const auto light_catalog = mesh.RenderLight->LightCatalog();
  const auto same_field = [&]()
  {
    const auto *live_chunk = chunks.GetChunk(coord);
    const auto live_field = chunks.GetSectionLightField(coord);
    return live_chunk && live_chunk->GetLightFieldRevision() == light_revision &&
           world.GetCurrentLightCatalog() == light_catalog &&
           world.HasCompleteLightSamplingCalculation(coord, light_catalog) &&
           live_field && live_field->GetIncarnation() == field_incarnation &&
           live_field->GetRevision() == field_revision &&
           MeshRevisions.Current(coord) == geometry_revision;
  };
  if (!same_field())
  {
    pending->second.stage = Stage::Refresh;
    return;
  }
  if (ticket.stage == Stage::Demand)
  {
    auto &demand = GetRenderDemandStore();
    demand.NoteDemand(coord, geometry_revision, light_revision, 0, 0.0,
                      ticket.world_epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, ticket.world_epoch, chunk->GetIncarnation(),
                                      light_revision, chunk->GetBlockIdRevision());
    demand.NotePublishedRevs(coord, geometry_revision, light_revision);
    if (const auto &target = PublicationTraceChunk(); target && *target == coord)
    {
      std::ostringstream message;
      message << "field_refresh coord=(" << coord.x << "," << coord.y << ","
              << coord.z << ") source_epoch=" << ticket.world_epoch
              << " geometry_publication=" << ticket.publication_count
              << " geometry_revision=" << geometry_revision
              << " field_incarnation=" << field_incarnation
              << " field_revision=" << field_revision;
      CubatariumLogInfo("ChunkPublication", message.str());
    }
    pending->second.stage = Stage::Notify;
  }
  if (ticket.notify_lit && OnLitDrawableCommitted)
    OnLitDrawableCommitted(coord);
  // The callback can retire the exact ticket or request a newer field.
  pending = PublishedLightRefreshPending_.find(coord);
  if (pending == PublishedLightRefreshPending_.end() ||
      pending->second.sequence != ticket.sequence || pending->second.stage != Stage::Notify)
    return;
  if (same_field())
    DropPublishedLightRefresh(coord);
  else
    pending->second.stage = Stage::Refresh;
}

int UChunkMeshCache::DrainPublishedLightRefresh(const UBlockWorld &world,
                                                UBlockRegistry &registry,
                                                int max_count)
{
  if (DrainingPublishedLightRefresh_)
    return 0;
  auto &queue = PublishedLightRefreshQueue_;
  const size_t count =
      std::min(queue.size(),
               MeshDeliveryBudget::Limited(max_count));
  if (count == 0)
    return 0;
  DrainingPublishedLightRefresh_ = true;
  struct DrainGuard
  {
    bool &draining;
    ~DrainGuard() { draining = false; }
  };
  const DrainGuard guard{DrainingPublishedLightRefresh_};

  using Stage = PublishedLightRefreshTicket::Stage;
  int refreshed = 0;
  for (size_t n = 0; n < count && !queue.empty(); ++n)
  try
  {
    const glm::ivec3 coord = queue.front();
    const auto ticket = PublishedLightRefreshPending_.at(coord);
    // Waiters retain their queue node and give the next peer a turn even
    // when the allocator cannot admit a replacement geometry request.
    queue.splice(queue.end(), queue, queue.begin());
    const auto retry_geometry = [&]()
    {
      if (!world.GetChunkManager().HasChunk(coord) || Dirty.Contains(coord) ||
          HasInflightGeometryBuild(coord) || IsPendingGpuApply(coord))
      {
        DropPublishedLightRefresh(coord);
        return;
      }
      Dirty.MarkDirtyPriority(coord);
      try
      {
        InvalidateInFlightMeshBuild(coord, MeshRevisionBumpReason::InvalidatePublishedLightRetry);
      }
      catch (const std::bad_alloc &)
      {
        // Dirty owns the rebuild now. Force recapture if a revision or
        // diagnostic allocation interrupted the retirement.
        CaptureStore.Invalidate(coord);
      }
      InvalidateVisibleList();
    };
    const auto found = GreedyCache.find(coord);
    if (found == GreedyCache.end())
    {
      DropPublishedLightRefresh(coord);
      continue;
    }
    if (found->second.PublishCount != ticket.publication_count)
    {
      DropPublishedLightRefresh(coord);
      continue;
    }
    if (ticket.stage == Stage::RetireToStaleLight)
    {
      if (ticket.world_epoch == CaptureStore.WorldEpoch() &&
          world.GetChunkManager().HasChunk(coord))
        RetirePublishedLightRefreshToStaleLight(coord);
      else
        DropPublishedLightRefresh(coord);
      continue;
    }
    if (ticket.stage != Stage::Refresh)
    {
      FinishPublishedLightRefresh(world, coord);
      continue;
    }
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    if (ticket.world_epoch != CaptureStore.WorldEpoch() ||
        !CanRefreshPublishedLight(world, coord, catalog))
    {
      retry_geometry();
      continue;
    }
    const auto light = world.CaptureRenderLightSnapshot(coord);
    if (!light || light->LightCatalog() != catalog ||
        !light->MatchesGeometry(found->second.RenderGeometryInputs) ||
        !world.HasCompleteLightSamplingCalculation(coord, catalog))
    {
      continue;
    }
    const auto geometry = found->second.RenderGeometryInputs;
    const std::array<std::shared_ptr<SectionRenderLightBinding>, 2> bindings{
        found->second.RenderLightBinding,
        found->second.GpuResident && found->second.GpuQuadCount > 0
            ? found->second.GpuRenderLightBinding
            : nullptr};
    bool success = true;
    for (size_t i = 0; i < bindings.size(); ++i)
    {
      if (!bindings[i] || (i && bindings[i] == bindings[0]))
        continue;
      const auto words = bindings[i]->ShaderWords();
      if (!bindings[i]->RefreshLight(ticket.world_epoch, *light) ||
          !bindings[i]->Matches(ticket.world_epoch, geometry, *light) ||
          bindings[i]->ShaderWords() != words)
      {
        success = false;
        break;
      }
    }
    // A backend callback can cancel, replace storage, or edit the world.
    // Re-find the artifact and prove its source before changing cache metadata.
    const auto current = GreedyCache.find(coord);
    const auto pending = PublishedLightRefreshPending_.find(coord);
    if (pending == PublishedLightRefreshPending_.end() ||
        pending->second.sequence != ticket.sequence ||
        pending->second.stage != Stage::Refresh)
      continue;
    if (current == GreedyCache.end() ||
        current->second.PublishCount != ticket.publication_count)
    {
      DropPublishedLightRefresh(coord);
      continue;
    }
    if (ticket.world_epoch != CaptureStore.WorldEpoch() ||
        !CanRefreshPublishedLight(world, coord,
                                  registry.GetDefinitionsCatalogSnapshot()))
    {
      retry_geometry();
      continue;
    }
    const auto latest = world.CaptureRenderLightSnapshot(coord);
    if (!success || !latest ||
        latest->LightCatalog() != light->LightCatalog() ||
        latest->FieldIncarnation() != light->FieldIncarnation() ||
        latest->FieldRevision() != light->FieldRevision())
    {
      continue;
    }
    auto &mesh = current->second;
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const bool changed =
        mesh.RenderLight->LightCatalog() != light->LightCatalog() ||
        mesh.MeshedLightRevision != chunk->GetLightFieldRevision() ||
        mesh.RenderLight->FieldIncarnation() != light->FieldIncarnation() ||
        mesh.RenderLight->FieldRevision() != light->FieldRevision();
    mesh.RenderLight = *light;
    mesh.MeshedLightRevision = chunk->GetLightFieldRevision();
    mesh.PublishRevs.light_rev = mesh.MeshedLightRevision;
    mesh.ProvisionalLightPreview = false;
    pending->second.stage = Stage::Demand;
    pending->second.notify_lit = changed;
    PendingStaleLightRemeshes_.erase(coord);
    ++PublishedLightRefreshCount_;
    ++refreshed;
    FinishPublishedLightRefresh(world, coord);
  }
  catch (const std::bad_alloc &)
  {
    // The ticket keeps its current stage and yields the turn to other peers.
  }
  return refreshed;
}

void UChunkMeshCache::RecordPublishedGeomStamps(
    ChunkGreedyMesh &mesh,
    const std::array<ChunkInputStamp, kChunkMeshInputStampCount> *stamps,
    SectionGeometryRenderInputs geometry_inputs,
    std::optional<SectionRenderLightSnapshot> source_light,
    const SectionNoSurfaceProof *no_surface, uint64_t source_world_epoch)
{
  SectionGeometryRenderInputs validated_geometry;
  if (stamps && geometry_inputs.valid)
  {
    std::array<ChunkInputStamp, 7> source;
    std::copy_n(stamps->begin(), source.size(), source.begin());
    const auto expected = SectionGeometryRenderInputs::FromStamps(
        source[0].coord, geometry_inputs.world_geometry_identity,
        geometry_inputs.profile, geometry_inputs.catalog, source);
    if (geometry_inputs.Matches(expected))
      validated_geometry = std::move(geometry_inputs);
  }
  std::shared_ptr<const SectionNoSurfaceProof> proof;
  if (source_world_epoch && no_surface &&
      no_surface->Matches(validated_geometry))
    proof = std::make_shared<SectionNoSurfaceProof>(*no_surface);
  if (source_light && !source_light->MatchesGeometry(validated_geometry))
    source_light.reset();

  mesh.RenderGeometryInputs = std::move(validated_geometry);
  mesh.RenderLight = std::move(source_light);
  mesh.NoSurfaceWorldEpoch = proof ? source_world_epoch : 0;
  mesh.PublishedNoSurface = std::move(proof);
  ++mesh.PublishCount;
  if (!stamps)
  {
    mesh.PublishedGeomStampsValid = false;
    return;
  }
  // Index 0 = center, 1..6 = face neighbors (see ChunkMeshSnapshot::Capture).
  for (size_t i = 0; i < mesh.PublishedGeomStamps.size(); ++i)
  {
    mesh.PublishedGeomStamps[i] = (*stamps)[i];
    mesh.PublishedGeomStamps[i].readsLight = false;
    mesh.PublishedGeomStamps[i].readsContent = true;
  }
  mesh.PublishedGeomStampsValid = true;
}

void UChunkMeshCache::ReconcilePublishedMeshInputs(const UBlockWorld &world,
                                                   int max_checks)
{
  ++ReconcileFrame;
  if (max_checks <= 0)
  {
    return;
  }
  constexpr uint64_t kCooldownFrames = 240;
  const UChunkManager &chunks = world.GetChunkManager();
  const auto maintenance = ReconcileOrder.Visit(
      GreedyCache, static_cast<size_t>(max_checks),
      [&](glm::ivec3 coord, ChunkGreedyMesh &mesh)
  {
    const bool physical_no_surface =
        CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField &&
        mesh.PublishedNoSurface;
    if (!physical_no_surface && !mesh.PublishedGeomStampsValid)
      return;
    if (!chunks.GetChunk(coord))
    {
      return;
    }
    if (ScheduledThisFrame_.count(coord) > 0 ||
        Dirty.Contains(coord) || RemeshAfterApply.count(coord) > 0 ||
        HasInflightMeshBuild(coord) || IsPendingGpuApply(coord) ||
        IsPendingGpuQueued(coord) || IsGpuExtractInFlight(coord))
    {
      return;
    }
    bool current = true;
    if (physical_no_surface)
    {
      // NoDraw owns a geometry/catalog/profile/epoch certificate, not sampled
      // light. Raw chunk stamps alone miss catalog and capture-epoch changes.
      current = IsPublishedMeshCurrentForInputs(coord, world);
    }
    else
      for (const ChunkInputStamp &stamp : mesh.PublishedGeomStamps)
      {
        if (!ChunkMeshSnapshot::MeshInputStampMatchesWorld(stamp, world))
        {
          current = false;
          break;
        }
      }
    if (current)
    {
      return;
    }
    const auto last = ReconcileLastRepair.find(coord);
    // A successor publication can incur a distinct new geometry obligation.
    // The prior publication's retry throttle must not delay that repair.
    if (last != ReconcileLastRepair.end() &&
        last->second.Publication == mesh.PublishCount &&
        ReconcileFrame - last->second.Frame < kCooldownFrames)
    {
      return;
    }
    const auto publication = mesh.PublishCount;
    MarkDirty(coord);
    ++ReconcileRedirtyN;
    try
    {
      // Throttling is optional after executable debt has been admitted. A
      // failed admission must never suppress the retained record next pass.
      ReconcileLastRepair[coord] = {ReconcileFrame, publication};
    }
    catch (const std::bad_alloc &)
    {
      // Ordinary Dirty/light owner already exists; leave no cooldown stamp.
    }
  });
  if (maintenance.invalid_cursor)
    throw std::logic_error("Resident reconciliation cursor mismatch");
}

bool UChunkMeshCache::HasPhysicalNoSurfacePublication(glm::ivec3 coord) const
{
  const auto found = GreedyCache.find(coord);
  return CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField &&
         found != GreedyCache.end() && found->second.PublishedNoSurface;
}

bool UChunkMeshCache::IsPublishedMeshCurrentForInputs(
    glm::ivec3 chunk_coord, const UBlockWorld &world) const
{
  const auto it = GreedyCache.find(chunk_coord);
  // A privately certified NoDraw publication has no sampled-light inputs.
  // Validate its current geometry/catalog/epoch and outstanding owners; never
  // stamp a light revision or satisfy an independent field consumer here.
  if (it != GreedyCache.end() && it->second.PublishedNoSurface &&
      CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
    return it->second.NoSurfaceWorldEpoch == CaptureStore.WorldEpoch() &&
           !HasDrawableGreedyMesh(chunk_coord) &&
           HasMeshSatisfyingColumnReady(chunk_coord) &&
           it->second.PublishedNoSurface->Matches(
               world.CaptureCurrentGeometryRenderInputs(chunk_coord));
  if (it != GreedyCache.end() &&
      CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField)
  {
    const auto &mesh = it->second;
    const auto *chunk = world.GetChunkManager().GetChunk(chunk_coord);
    const auto current_catalog = world.GetCurrentLightCatalog();
    if (!chunk || mesh.ProvisionalLightPreview || !mesh.RenderLight ||
        !HasMeshSatisfyingColumnReady(chunk_coord) ||
        !mesh.RenderGeometryInputs.valid ||
        !mesh.RenderGeometryInputs.Matches(
            world.CaptureGeometryRenderInputs(chunk_coord, current_catalog)) ||
        !world.HasCompleteLightSamplingCalculation(
            chunk_coord, current_catalog) ||
        mesh.MeshedLightRevision != chunk->GetLightFieldRevision() ||
        mesh.PublishRevs.light_rev != chunk->GetLightFieldRevision())
      return false;
    const auto light = world.CaptureRenderLightSnapshot(chunk_coord);
    if (!light || light->LightCatalog() != current_catalog ||
        !light->MatchesGeometry(mesh.RenderGeometryInputs))
      return false;
    const auto same_field = [&](const SectionRenderLightSnapshot &snapshot)
    {
      return snapshot.LightCatalog() == light->LightCatalog() &&
             snapshot.FieldIncarnation() == light->FieldIncarnation() &&
             snapshot.FieldRevision() == light->FieldRevision() &&
             snapshot.Volume() && light->Volume() &&
             (snapshot.Volume() == light->Volume() ||
              snapshot.Volume()->cells == light->Volume()->cells);
    };
    const auto current_binding = [&](const auto &binding)
    {
      return binding && binding->IsLive() &&
             binding->Matches(CaptureStore.WorldEpoch(),
                              mesh.RenderGeometryInputs, *light) &&
             same_field(binding->LightSnapshot());
    };
    return same_field(*mesh.RenderLight) &&
           current_binding(mesh.RenderLightBinding) &&
           (!(mesh.GpuResident && mesh.GpuQuadCount > 0) ||
            current_binding(mesh.GpuRenderLightBinding));
  }
  if (it == GreedyCache.end() || !it->second.PublishedGeomStampsValid ||
      !it->second.MeshedLightHaloSignaturesValid ||
      it->second.ProvisionalLightPreview)
  {
    return false;
  }
  // Revision zero is a valid computed dark field. Explicit capture/halo
  // validity above proves initialization; treating zero as missing bypassed
  // the repair guard for occluded cave sections and remeshed them forever.
  if (!ShouldSkipRedundantRepairForPublishedMesh(
          HasMeshSatisfyingColumnReady(chunk_coord)))
  {
    return false;
  }
  const UChunkManager &chunks = world.GetChunkManager();
  const UChunk *center = chunks.GetChunk(chunk_coord);
  if (!center ||
      center->GetLightFieldRevision() != it->second.MeshedLightRevision)
  {
    return false;
  }
  for (const ChunkInputStamp &stamp : it->second.PublishedGeomStamps)
  {
    if (!ChunkMeshSnapshot::MeshInputStampMatchesWorld(stamp, world))
    {
      return false;
    }
  }
  return GetPublishedLightHaloState(chunk_coord, world, nullptr, nullptr) ==
         PublishedLightHaloState::MatchesCurrent;
}

namespace
{
/// Repair-class dirty reasons: re-requested by census/repair passes. They never
/// carry new input (edits and streaming commits use other reasons), so when the
/// published mesh already reflects the current inputs they only cause identical
/// republications (traced: dozens per chunk, flipping the light preview).
bool IsRedundantRepairReason(MeshRevisionBumpReason reason)
{
  return reason == MeshRevisionBumpReason::PriorityWorldStreamingRepair ||
         reason == MeshRevisionBumpReason::PriorityChunkEmergeRepair ||
         reason == MeshRevisionBumpReason::PriorityWorldCoreRepair ||
         reason == MeshRevisionBumpReason::PriorityLightDependencyRepair ||
         reason == MeshRevisionBumpReason::MissingHoleSeamNeighbor ||
         reason == MeshRevisionBumpReason::FaceDebtCallback;
}
} // namespace

void UChunkMeshCache::MarkDirty(glm::ivec3 chunkCoord)
{
  MarkDirty(chunkCoord, MeshRevisionBumpReason::MarkDirtyEnqueued);
}

void UChunkMeshCache::MarkDirty(glm::ivec3 chunkCoord,
                                MeshRevisionBumpReason reason)
{
  // This is an input-change hint, not evidence that completed geometry is
  // obsolete. Its bounded owner validates the actual seven geometry inputs
  // before pairing; real edits retire it there, while repeated repair hints
  // cannot turn the same result back into a worker job.
  if (GeometryAwaitingLight_.count(chunkCoord))
    return;
  if (QueuePublishedLightHint(chunkCoord))
    return;
  static const bool repair_guard_off =
      std::getenv("CUBA_NO_REPAIR_GUARD") != nullptr;
  if (!repair_guard_off && RepairGuardWorld &&
      (IsRedundantRepairReason(reason) ||
       HasPhysicalNoSurfacePublication(chunkCoord)) &&
      IsPublishedMeshCurrentForInputs(chunkCoord, *RepairGuardWorld))
  {
    // The published mesh is a function of exactly these inputs: nothing to
    // repair. Adopt the requested revision so geometry-debt checks that compare
    // Current() with the published revision settle.
    const auto adopt = GreedyCache.find(chunkCoord);
    if (adopt != GreedyCache.end())
    {
      adopt->second.PublishRevs.geom_rev =
          std::max(adopt->second.PublishRevs.geom_rev,
                   MeshRevisions.Current(chunkCoord));
      const auto *chunk =
          RepairGuardWorld->GetChunkManager().GetChunk(chunkCoord);
      const auto *record = GetRenderDemandStore().Find(chunkCoord);
      if (chunk && record && record->world_epoch == CaptureStore.WorldEpoch() &&
          record->incarnation == chunk->GetIncarnation())
      {
        // Cache and demand must observe the same proven equivalent publication.
        // Advancing only the cache leaves an ownerless desired/published gap.
        GetRenderDemandStore().NotePublishedRevs(
            chunkCoord, adopt->second.PublishRevs.geom_rev,
            adopt->second.PublishRevs.light_rev);
      }
    }
    ++RedundantRepairSkipN;
    return;
  }
  if (const char *trace_env = []() -> const char *
      {
        static const char *const v = std::getenv("CUBA_TRACE_CHUNK");
        return v;
      }())
  {
    int tx = 0, ty = 0, tz = 0;
    if (std::sscanf(trace_env, "%d,%d,%d", &tx, &ty, &tz) == 3 &&
        chunkCoord == glm::ivec3(tx, ty, tz))
    {
      std::ostringstream message;
      message << "mark_dirty" << "" << " coord=(" << tx << "," << ty << ","
              << tz << ") reason=" << static_cast<int>(reason)
              << " drawable=" << HasDrawableGreedyMesh(chunkCoord)
              << " inDirty=" << Dirty.Contains(chunkCoord);
      CubatariumLogInfo("ChunkTrace", message.str());
    }
  }
  if (!ShouldAdmitDirtyCoord(chunkCoord))
  {
    return;
  }
  // Era51: EnterTerminalHeld SoftDefer survives MarkDirty under enter gate.
  const bool keep_terminal = EnterGpuQuiesceDrain &&
                             EnterTerminalHeld.count(chunkCoord) > 0 &&
                             HasDrawableGreedyMesh(chunkCoord);
  if (keep_terminal)
  {
    // PreferKick only — do not re-Dirty FullyDark terminal remesh churn.
    if (IsPendingGpuApply(chunkCoord))
    {
      PreferKickPendingGpuQueued(chunkCoord);
    }
    return;
  }
  // Coalesce only while an executable owner still covers the scheduled attempt.
  // A new edit after publication must not be dropped by its historical marker.
  if (ScheduledThisFrame_.count(chunkCoord) > 0 &&
      (HasInflightMeshBuild(chunkCoord) || HasCpuMeshBuildInFlight(chunkCoord) ||
       IsPendingGpuApply(chunkCoord) || IsGpuExtractInFlight(chunkCoord)))
  {
    ++LastDirtyScheduleDedupN;
    return;
  }
  // FZ2.4-P0c / FZ2.7-P3: in-flight coalesce remesh; FirstMesh holes never
  // skip.
  if (ActiveMeshSourceRevision.count(chunkCoord) > 0 && AsyncBuilder &&
      AsyncBuilder->IsInFlight(chunkCoord))
  {
    int64_t horiz = 999;
    if (MeshFocusValid)
    {
      horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    }
    const bool first_mesh_missing = !HasDrawableGreedyMesh(chunkCoord);
    if (ShouldSkipInFlightDirtyReschedule(
            true, ChunkHasFullyDarkFace(chunkCoord), horiz, first_mesh_missing))
    {
      ++LastDirtyScheduleDedupN;
      return;
    }
  }
  SoftDeferHeld.erase(chunkCoord);
  // Mid-flight MarkDirty used to re-insert Dirty while Active stayed set —
  // Apply then immediately rescheduled forever (standing Dirty≈535 async=42).
  // Defer one remesh after Apply instead of stacking Dirty.
  if (ActiveMeshSourceRevision.find(chunkCoord) !=
      ActiveMeshSourceRevision.end())
  {
    if (IsPendingGpuApply(chunkCoord))
    {
      PreferKickPendingGpuQueued(chunkCoord);
      return;
    }
    // Era50 / Q2b: FullyDark under enter drain → RemeshQ (not RAA PreferKick
    // loop).
    if (ChunkHasFullyDarkFace(chunkCoord) &&
        HasDrawableGreedyMesh(chunkCoord) && !EnterLitQuiesce)
    {
      // fall through to Dirty.MarkDirty below (erase Active gate via Dirty)
    }
    else
    {
      // Era47 P3 / Era50: EnterLitQuiesce only when worklist remaining==0.
      if (EnterLitQuiesce && HasDrawableGreedyMesh(chunkCoord))
      {
        return;
      }
      if (RemeshAfterApply.count(chunkCoord) > 0 || Dirty.Contains(chunkCoord))
      {
        return;
      }
      RequestRemeshAfterApply(chunkCoord);
      ++MarkDirtyToRaaN;
      return;
    }
  }
  SoftDeferHeld.erase(chunkCoord);
  // Audit16 R1 Gap C: missing drawable in LitDrawable ∪ presentable cy band
  // must enter FirstMeshQ (MarkDirty alone → RemeshQ and Pass1 never
  // schedules).
  if (MeshFocusValid && !HasDrawableGreedyMesh(chunkCoord))
  {
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    if (horiz <= kVisualStageLitDrawableHoriz)
    {
      const int pref_cy = MeshVerticalPriorityValid ? MeshVerticalPreferredCy
                                                    : MeshFocusGroundChunk.y;
      // Approximate EnterSpawnPresentableCyRange without sea SoT on cache:
      // player±1 expanded one cy down (sea band).
      if (RepairSliceInPreferredBand(chunkCoord.y, pref_cy))
      {
        MarkDirtyPriority(chunkCoord);
        return;
      }
    }
  }
  if (StarveRemeshForHoles && MeshFocusValid && !HasGreedyMesh(chunkCoord))
  {
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    if (horiz <= kVisualStageLitDrawableHoriz)
    {
      MarkDirtyPriority(chunkCoord);
      return;
    }
  }
  const size_t before = Dirty.GetCount();
  Dirty.MarkDirty(chunkCoord);
  if (Dirty.GetCount() == before)
  {
    return;
  }
  int64_t horiz = 999;
  if (MeshFocusValid)
  {
    horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
  }
  if ((!ShouldDeferRimRevisionBumpForPendingGpu(
           MeshFocusValid, horiz, IsPendingGpuApply(chunkCoord),
           HasDrawableGreedyMesh(chunkCoord),
           kI18WitnessComfortEnabled && WitnessSwapGrace_.frames_left > 0 &&
               WitnessSwapGrace_.prior_xz.x == chunkCoord.x &&
               WitnessSwapGrace_.prior_xz.y == chunkCoord.z) ||
       (kI18UnderfeetGraceEnabled && horiz <= 1 &&
        WitnessSwapGrace_.frames_left > 0 &&
        WitnessSwapGrace_.prior_xz.x == chunkCoord.x &&
        WitnessSwapGrace_.prior_xz.y == chunkCoord.z)) &&
      ShouldBumpChunkMeshRevisionOnDirty(chunkCoord, reason))
  {
    BumpChunkMeshRevision(chunkCoord, reason);
  }
  // Do not InvalidateFluidSurface here: full-column remesh calls MarkDirty for
  // every cy×seam and kept fluid_map_dirty permanently high (100+), burning
  // 100–500ms/frame. Fluid map is invalidated once per column on gen/light.
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
}
void UChunkMeshCache::MarkDirtyPriority(glm::ivec3 chunkCoord)
{
  MarkDirtyPriority(chunkCoord, MeshRevisionBumpReason::PriorityDirtyEnqueued);
}

void UChunkMeshCache::MarkDirtyPriority(glm::ivec3 chunkCoord,
                                        MeshRevisionBumpReason reason)
{
  MarkDirtyPriorityImpl(chunkCoord, reason,
                        ShouldBumpChunkMeshRevisionOnDirty(chunkCoord, reason));
}

void UChunkMeshCache::RequeueDirtyPriority(glm::ivec3 chunkCoord,
                                           MeshRevisionBumpReason reason)
{
  MarkDirtyPriorityImpl(chunkCoord, reason, false);
}

void UChunkMeshCache::MarkDirtyPriorityImpl(glm::ivec3 chunkCoord,
                                            MeshRevisionBumpReason reason,
                                            bool bump_revision,
                                            bool orphaned_retry)
{
  // A completed result is a live owner even after the worker releases it.
  // Revalidate actual input identities in the bounded queue instead of
  // invalidating that owner on an untyped dirty/repair notification.
  if ((!orphaned_retry && GeometryAwaitingLight_.count(chunkCoord)) ||
      std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
                  [&](const auto &result) { return result.coord == chunkCoord; }))
    return;
  if (QueuePublishedLightHint(chunkCoord))
    return;
  static const bool repair_guard_off =
      std::getenv("CUBA_NO_REPAIR_GUARD") != nullptr;
  if (!repair_guard_off && RepairGuardWorld &&
      (IsRedundantRepairReason(reason) ||
       HasPhysicalNoSurfacePublication(chunkCoord)) &&
      IsPublishedMeshCurrentForInputs(chunkCoord, *RepairGuardWorld))
  {
    // The published mesh is a function of exactly these inputs: nothing to
    // repair. Adopt the requested revision so geometry-debt checks that compare
    // Current() with the published revision settle.
    const auto adopt = GreedyCache.find(chunkCoord);
    if (adopt != GreedyCache.end())
    {
      adopt->second.PublishRevs.geom_rev =
          std::max(adopt->second.PublishRevs.geom_rev,
                   MeshRevisions.Current(chunkCoord));
      const auto *chunk =
          RepairGuardWorld->GetChunkManager().GetChunk(chunkCoord);
      const auto *record = GetRenderDemandStore().Find(chunkCoord);
      if (chunk && record && record->world_epoch == CaptureStore.WorldEpoch() &&
          record->incarnation == chunk->GetIncarnation())
      {
        // Cache and demand must observe the same proven equivalent publication.
        // Advancing only the cache leaves an ownerless desired/published gap.
        GetRenderDemandStore().NotePublishedRevs(
            chunkCoord, adopt->second.PublishRevs.geom_rev,
            adopt->second.PublishRevs.light_rev);
      }
    }
    ++RedundantRepairSkipN;
    return;
  }
  if (const char *trace_env = []() -> const char *
      {
        static const char *const v = std::getenv("CUBA_TRACE_CHUNK");
        return v;
      }())
  {
    int tx = 0, ty = 0, tz = 0;
    if (std::sscanf(trace_env, "%d,%d,%d", &tx, &ty, &tz) == 3 &&
        chunkCoord == glm::ivec3(tx, ty, tz))
    {
      std::ostringstream message;
      message << "mark_dirty" << "_priority" << " coord=(" << tx << "," << ty
              << "," << tz << ") reason=" << static_cast<int>(reason)
              << " drawable=" << HasDrawableGreedyMesh(chunkCoord)
              << " inDirty=" << Dirty.Contains(chunkCoord);
      CubatariumLogInfo("ChunkTrace", message.str());
    }
  }
  if (!ShouldAdmitDirtyCoord(chunkCoord))
  {
    return;
  }
  const bool keep_terminal = EnterGpuQuiesceDrain &&
                             EnterTerminalHeld.count(chunkCoord) > 0 &&
                             HasDrawableGreedyMesh(chunkCoord);
  if (keep_terminal)
  {
    if (IsPendingGpuApply(chunkCoord))
    {
      PreferKickPendingGpuQueued(chunkCoord);
    }
    return;
  }
  // SRBR-P0.2: SoftDeferHeld under enter → transfer Dirty before
  // ScheduledThisFrame dedup (MarkEnter was a no-op while SoftDeferHeld+ticket
  // owned 000708).
  if (ShouldForceEnterHoleDirty(EnterLitQuiesce, EnterGpuQuiesceDrain) &&
      SoftDeferHeld.count(chunkCoord) > 0 && !HasDrawableGreedyMesh(chunkCoord))
  {
    const bool existed = Dirty.Contains(chunkCoord);
    Dirty.MarkDirtyPriority(chunkCoord);
    SoftDeferHeld.erase(chunkCoord);
    RemeshAfterApply.erase(chunkCoord);
    if (bump_revision && !existed)
    {
      BumpChunkMeshRevision(chunkCoord,
                            MeshRevisionBumpReason::PriorityEnterSoftDefer);
    }
    InstancesDirty = true;
    GreedyBatchesDirty = true;
    CrossBatchesDirty = true;
    return;
  }
  // SRBR-P0.2: enter FirstMesh hole → one Dirty owner immediately. Bypass
  // Active/RAA/PreferKick — SoftDeferHeld handled above.
  // Do not Invalidate live Inflight here (try_schedule keep-Dirty owns wait).
  if (ShouldForceEnterHoleDirty(EnterLitQuiesce, EnterGpuQuiesceDrain) &&
      !HasDrawableGreedyMesh(chunkCoord) &&
      SoftDeferHeld.count(chunkCoord) == 0)
  {
    const bool existed = Dirty.Contains(chunkCoord);
    Dirty.MarkDirtyPriority(chunkCoord);
    RemeshAfterApply.erase(chunkCoord);
    if (bump_revision && !existed)
    {
      BumpChunkMeshRevision(chunkCoord,
                            MeshRevisionBumpReason::PriorityEnterFirstMesh);
    }
    InstancesDirty = true;
    GreedyBatchesDirty = true;
    CrossBatchesDirty = true;
    return;
  }
  if (!orphaned_retry && ScheduledThisFrame_.count(chunkCoord) > 0 &&
      (HasInflightMeshBuild(chunkCoord) || HasCpuMeshBuildInFlight(chunkCoord) ||
       IsPendingGpuApply(chunkCoord) || IsGpuExtractInFlight(chunkCoord)))
  {
    ++LastDirtyScheduleDedupN;
    return;
  }
  // FZ2.4-P0c / FZ2.7-P3: in-flight coalesce remesh; FirstMesh holes never
  // skip.
  if (!orphaned_retry && ActiveMeshSourceRevision.count(chunkCoord) > 0 && AsyncBuilder &&
      AsyncBuilder->IsInFlight(chunkCoord))
  {
    int64_t horiz = 999;
    if (MeshFocusValid)
    {
      horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    }
    const bool first_mesh_missing = !HasDrawableGreedyMesh(chunkCoord);
    if (ShouldSkipInFlightDirtyReschedule(
            true, ChunkHasFullyDarkFace(chunkCoord), horiz, first_mesh_missing))
    {
      ++LastDirtyScheduleDedupN;
      return;
    }
  }
  const bool was_soft_held = SoftDeferHeld.count(chunkCoord) > 0;
  if (!orphaned_retry)
    SoftDeferHeld.erase(chunkCoord);
  int64_t miss_horiz = 999;
  if (MeshFocusValid)
  {
    miss_horiz = ChunkRepairHorizontalDistance(
        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
  }
  if (!orphaned_retry && ActiveMeshSourceRevision.find(chunkCoord) !=
      ActiveMeshSourceRevision.end())
  {
    // Hole (!Drawable): Active+RemeshAfterApply-only left miss sticky after
    // CancelOutside / epoch DiscardedLate (manual 213543). Invalidate only
    // orphan Active (no builder / GPU pending) — invalidating live flight
    // every SoftDefer tick caused DiscardedLate storms (phase2 autofly).
    if (!HasDrawableGreedyMesh(chunkCoord))
    {
      const bool inflight =
          AsyncBuilder && AsyncBuilder->IsInFlight(chunkCoord);
      const bool gpu_pending =
          GpuExtractInFlight.find(chunkCoord) != GpuExtractInFlight.end();
      const bool pending_gpu_apply = IsPendingGpuApply(chunkCoord);
      // SoftDefer empty / Hide⇒Ticket undrawn (EnterLitQuiesce Invalidate
      // below).
      const bool soft_undrawn = was_soft_held || HasGreedyMesh(chunkCoord);
      // FZ2.7-P17: FirstMesh miss undrawn always holds supersede under live
      // flight (manual 100413: !soft_undrawn Forgot → discarded_late storm).
      const bool miss_undrawn = true;
      if (pending_gpu_apply &&
          !ShouldForceEnterHoleDirty(EnterLitQuiesce, EnterGpuQuiesceDrain))
      {
        PreferKickPendingGpuQueued(chunkCoord);
        return;
      }
      // SRBR-P0.2: enter gate/quiesce hole → one Dirty owner. Do not Invalidate
      // live Inflight (aborts heal); PreferKick pending GPU. P17 miss_undrawn
      // KEEP outside enter.
      const bool live_flight = inflight || gpu_pending || pending_gpu_apply;
      const bool enter_hole_force =
          ShouldForceEnterHoleDirty(EnterLitQuiesce, EnterGpuQuiesceDrain);
      if (enter_hole_force)
      {
        if (pending_gpu_apply)
        {
          PreferKickPendingGpuQueued(chunkCoord);
        }
        RemeshAfterApply.erase(chunkCoord);
        // fall through to Dirty.MarkDirtyPriority below (Inflight may finish)
      }
      else if (pending_gpu_apply)
      {
        PreferKickPendingGpuQueued(chunkCoord);
        return;
      }
      else if (live_flight ||
               (ShouldHoldInflightSupersedeUnderMissUndrawn(
                    soft_undrawn || miss_undrawn, live_flight,
                    /*has_drawable=*/false) &&
                !ShouldBypassRaAParkForCruiseFirstMesh(
                    WorkAdmission.mode == MeshWorkAdmission::Mode::HoleDrain ||
                        WorkAdmission.admission_carve_out,
                    miss_horiz,
                    !HasDrawableGreedyMesh(chunkCoord) && LastDirtyFmN == 0,
                    ColumnLoadedNoMeshPressure_ > 0, LastMeshDirtyScheduleOkN,
                    /*first_mesh_floor=*/4,
                    IsFmConsumerStarved(LastDirtyFmN,
                                        LastMeshDirtyScheduleOkN))))
      {
        if (RemeshAfterApply.count(chunkCoord) > 0 ||
            Dirty.Contains(chunkCoord))
        {
          return;
        }
        RequestRemeshAfterApply(chunkCoord);
        ++MarkDirtyToRaaN;
        return;
      }
      else
      {
        InvalidateInFlightMeshBuild(chunkCoord, MeshRevisionBumpReason::InvalidateOrphanedBuild);
        if (AsyncBuilder)
        {
          AsyncBuilder->ForgetInflight(chunkCoord);
        }
      }
    }
    else
    {
      if (IsPendingGpuApply(chunkCoord))
      {
        PreferKickPendingGpuQueued(chunkCoord);
        return;
      }
      // Era50 / Q2b: FullyDark remesh under enter drain → RemeshQ
      // (StaleVertexLight), not FirstMeshQ. Demote if Closeout C parked it in
      // FM.
      if (ChunkHasFullyDarkFace(chunkCoord) && !EnterLitQuiesce)
      {
        const bool existed_dark = Dirty.Contains(chunkCoord);
        Dirty.MarkDirty(chunkCoord, /*demote_first_mesh=*/true);
        if (bump_revision && !existed_dark)
        {
          BumpChunkMeshRevision(
              chunkCoord, MeshRevisionBumpReason::PriorityFullyDarkRemesh);
        }
        InstancesDirty = true;
        GreedyBatchesDirty = true;
        CrossBatchesDirty = true;
        return;
      }
      // Era47 P3 / Era50: EnterLitQuiesce only when worklist remaining==0.
      if (EnterLitQuiesce)
      {
        return;
      }
      if (RemeshAfterApply.count(chunkCoord) > 0 || Dirty.Contains(chunkCoord))
      {
        return;
      }
      RequestRemeshAfterApply(chunkCoord);
      ++MarkDirtyToRaaN;
      return;
    }
  }
  // Re-prioritize / re-queue: bump only when newly entering Dirty.
  // Q2b: MissingResident → FirstMeshQ; published FullyDark → RemeshQ.
  const bool existed = Dirty.Contains(chunkCoord);
  const bool has_drawable = HasDrawableGreedyMesh(chunkCoord);
  const bool fully_dark = ChunkHasFullyDarkFace(chunkCoord);
  if (ShouldRouteRemeshToFirstMeshQueue(has_drawable, fully_dark))
  {
    Dirty.MarkDirtyPriority(chunkCoord);
  }
  else
  {
    Dirty.MarkDirty(chunkCoord, /*demote_first_mesh=*/true);
  }
  if (orphaned_retry)
    SoftDeferHeld.erase(chunkCoord);
  if (bump_revision && !existed)
  {
    BumpChunkMeshRevision(chunkCoord, reason);
  }
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
}

bool UChunkMeshCache::PrioritizeVisibleLightRepairRemesh(glm::ivec3 chunkCoord)
{
  // There is no RemeshQ member while an active build owns a follow-up in RAA.
  // Remember priority only for that explicit deferred owner; requests with no
  // live queue/build owner must not leave a detached marker behind.
  if (!Dirty.Contains(chunkCoord) && RemeshAfterApply.count(chunkCoord) == 0)
  {
    return false;
  }
  if (!Dirty.PrioritizeRemesh(chunkCoord))
  {
    return false;
  }
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
  return true;
}

bool UChunkMeshCache::PrioritizeScreenRayRepair(glm::ivec3 chunkCoord)
{
  // The slice may have entered RemeshQ before the camera reached it. An exact
  // solid ray witness with no drawable still needs its first publication;
  // transfer that existing ticket without a revision bump or age reset.
  if (Dirty.Contains(chunkCoord) && !HasDrawableGreedyMesh(chunkCoord) &&
      !Dirty.IsFirstMesh(chunkCoord))
    Dirty.MarkDirtyPriority(chunkCoord);
  if (Dirty.IsFirstMesh(chunkCoord))
    return Dirty.PrioritizeScreenRayFirstMesh(chunkCoord);
  // The current Dirty ticket can be consumed while the async/capture/GPU
  // pipeline still owns the target. Keep the exact ray witness through that
  // owner so a later FaceDebtCallback successor does not return to ordinary
  // RemeshQ behind unrelated work.
  const bool has_owner =
      Dirty.Contains(chunkCoord) || RemeshAfterApply.count(chunkCoord) > 0 ||
      ActiveMeshSourceRevision.count(chunkCoord) > 0 ||
      HasInflightMeshBuild(chunkCoord) || IsGpuExtractInFlight(chunkCoord) ||
      IsPendingGpuApply(chunkCoord) || IsPendingGpuQueued(chunkCoord) ||
      IsPendingGpuKickedOrDispatched(chunkCoord) ||
      HasPendingCaptureWork(chunkCoord);
  if (!has_owner)
  {
    return false;
  }
  if (!Dirty.PrioritizeScreenRayRemesh(chunkCoord))
  {
    return false;
  }
  InstancesDirty = true;
  GreedyBatchesDirty = true;
  CrossBatchesDirty = true;
  return true;
}

void UChunkMeshCache::ClearSatisfiedScreenRayRepairPin(glm::ivec3 chunkCoord)
{
  if (Dirty.Contains(chunkCoord) || RemeshAfterApply.count(chunkCoord) > 0 ||
      MeshRevisions.Current(chunkCoord) >
          GetMeshPublishRevs(chunkCoord).geom_rev)
  {
    return;
  }
  // A mesh publication can close the current revision while the slice still
  // owns face/coverage debt. FaceDebtCallback may create a successor after
  // ApplyMeshResult returns, so publishing one revision is not sufficient to
  // retire a ray witness for a still-visible hole.
  if (const ChunkRenderDemandRecord *demand =
          GetRenderDemandStore().Find(chunkCoord))
  {
    if (demand->desired_geom_rev > demand->published_geom_rev ||
        demand->desired_coverage_gen > demand->published_coverage_gen ||
        demand->face_debt_mask != 0 || demand->retained_awaiting_successor)
    {
      return;
    }
  }
  Dirty.ClearDeferredScreenRayRemesh(chunkCoord);
}

void UChunkMeshCache::QueueMeshDependencyInvalidations(
    const UBlockWorld &world,
    const std::vector<glm::ivec3> &changed_input_chunks, const char *cause)
{
  const UChunkManager &chunks = world.GetChunkManager();
  // Relight and open-sky propagation change mesh light inputs without changing
  // voxel geometry. Keep that distinction through the coalescing queue so a
  // stream of neighbor light updates does not keep advancing the geometry
  // target past the mesh already being built. Any geometry-capable cause wins
  // when both kinds of input touch the same dependent before the drain.
  const bool light_only_dependency =
      cause && (std::strcmp(cause, "relight_light_change") == 0 ||
                std::strcmp(cause, "enter_open_sky_boundary") == 0);
  const MeshRevisionBumpReason dependency_reason =
      light_only_dependency
          ? MeshRevisionBumpReason::PriorityLightDependencyRepair
          : MeshRevisionBumpReason::PriorityDirtyEnqueued;
  const bool retain_open_sky_lifecycle =
      cause && std::strcmp(cause, "enter_open_sky_boundary") == 0;
  const auto published_halo_differs_from =
      [this, &chunks, &world](glm::ivec3 dependent_coord,
                              glm::ivec3 changed_coord)
  {
    const auto mesh = GreedyCache.find(dependent_coord);
    if (mesh == GreedyCache.end() ||
        !mesh->second.MeshedLightHaloSignaturesValid)
    {
      return false;
    }
    const auto checked_offset = MeshRepairNeighborOffset(dependent_coord, changed_coord);
    if (!checked_offset)
    {
      return false;
    }
    const glm::ivec3 neighbor_offset = *checked_offset;

    size_t signature_index = 0;
    for (int dy = -1; dy <= 1; ++dy)
    {
      for (int dz = -1; dz <= 1; ++dz)
      {
        for (int dx = -1; dx <= 1; ++dx)
        {
          if (dx == 0 && dy == 0 && dz == 0)
          {
            continue;
          }
          if (neighbor_offset == glm::ivec3(dx, dy, dz))
          {
            const UChunk *neighbor = chunks.GetChunk(changed_coord);
            return mesh->second.MeshedLightHaloSignatures[signature_index] !=
                   ChunkMeshLightHaloSignature(
                       neighbor, neighbor_offset,
                       !neighbor && ChunkMeshSnapshot::IsAbsentOpenSkyChunk(
                                        world, changed_coord));
          }
          ++signature_index;
        }
      }
    }
    return false;
  };
  for (const glm::ivec3 changed_coord : changed_input_chunks)
  {
    if (retain_open_sky_lifecycle)
    {
      UJobStageTrace::WatchOpenSkyLifecycleChunk(
          changed_coord.x, changed_coord.y, changed_coord.z);
    }
    for (int dy = -1; dy <= 1; ++dy)
    {
      for (int dz = -1; dz <= 1; ++dz)
      {
        for (int dx = -1; dx <= 1; ++dx)
        {
          if (dx == 0 && dy == 0 && dz == 0)
          {
            continue;
          }
          const auto checked_coord = OffsetChunkForRepair(changed_coord, {dx,dy,dz});
          if (!checked_coord)
            continue;
          const glm::ivec3 dependent_coord = *checked_coord;
          if (!chunks.HasChunk(dependent_coord) ||
              !ShouldQueueMeshDependencyInvalidation(
                  HasGreedyMesh(dependent_coord),
                  HasDrawableGreedyMesh(dependent_coord),
                  HasActiveBoundaryOverlay(dependent_coord)))
          {
            continue;
          }
          if (retain_open_sky_lifecycle)
          {
            UJobStageTrace::WatchOpenSkyLifecycleChunk(
                dependent_coord.x, dependent_coord.y, dependent_coord.z);
          }
          const auto [pending, inserted] =
              PendingMeshDependencyInvalidations_.try_emplace(
                  dependent_coord, dependency_reason);
          if (!inserted && !light_only_dependency)
          {
            pending->second = dependency_reason;
          }
          if (inserted)
          {
            ++MeshDependencyQueuedSinceDrain_;
          }
          // Dependency queue ownership is retired once a Dirty/remesh owner
          // exists. Keep a separate durable repair ticket when the currently
          // published mesh is proven to have sampled an older light halo, so
          // pruning that ordinary owner cannot strand stale drawable output.
          if (published_halo_differs_from(dependent_coord, changed_coord))
          {
            (void)QueueStaleLightRemesh(dependent_coord,
                                        "published_halo_changed");
          }
          if (UJobStageTrace::VisualBlackTraceEnabled() &&
              UJobStageTrace::IsVisualChunkWatched(
                  dependent_coord.x, dependent_coord.y, dependent_coord.z))
          {
            CubatariumLogInfo(
                "RelightAudit",
                std::string("mesh_dependency event=queued frame_epoch=") +
                    std::to_string(UJobStageTrace::GetStreamingFrameEpoch()) +
                    " cause=" + (cause ? cause : "unknown") + " source=(" +
                    std::to_string(changed_coord.x) + "," +
                    std::to_string(changed_coord.y) + "," +
                    std::to_string(changed_coord.z) + ") dependent=(" +
                    std::to_string(dependent_coord.x) + "," +
                    std::to_string(dependent_coord.y) + "," +
                    std::to_string(dependent_coord.z) +
                    ") inserted=" + (inserted ? "1" : "0") + " backlog=" +
                    std::to_string(PendingMeshDependencyInvalidations_.size()));
          }
        }
      }
    }
  }
}

PublishedLightHaloState UChunkMeshCache::GetPublishedLightHaloState(
    glm::ivec3 chunk_coord, const UBlockWorld &world, bool *cache_entry_present,
    bool *signature_stamp_valid) const
{
  if (cache_entry_present)
  {
    *cache_entry_present = false;
  }
  if (signature_stamp_valid)
  {
    *signature_stamp_valid = false;
  }
  const auto mesh = GreedyCache.find(chunk_coord);
  if (mesh == GreedyCache.end())
  {
    return PublishedLightHaloState::Unavailable;
  }
  if (cache_entry_present)
  {
    *cache_entry_present = true;
  }
  // A physical publication owns a certified padded volume independently of
  // the worker's historical baked halo. Compare that actual resource first;
  // raw neighbor light writes cannot invalidate its geometry or its proof.
  if (mesh->second.RenderLightBinding && mesh->second.RenderLight &&
      mesh->second.RenderGeometryInputs.valid)
  {
    const auto current = world.CaptureRenderLightSnapshot(chunk_coord);
    if (signature_stamp_valid)
      *signature_stamp_valid = bool(current);
    if (!current)
      return PublishedLightHaloState::Unavailable;
    return current->MatchesGeometry(mesh->second.RenderGeometryInputs) &&
                   current->LightCatalog() == mesh->second.RenderLight->LightCatalog() &&
                   current->FieldIncarnation() ==
                       mesh->second.RenderLight->FieldIncarnation() &&
                   current->FieldRevision() ==
                       mesh->second.RenderLight->FieldRevision()
               ? PublishedLightHaloState::MatchesCurrent
               : PublishedLightHaloState::DiffersFromCurrent;
  }
  if (!mesh->second.MeshedLightHaloSignaturesValid)
  {
    return PublishedLightHaloState::Unavailable;
  }
  if (signature_stamp_valid)
  {
    *signature_stamp_valid = true;
  }

  const UChunkManager &chunks = world.GetChunkManager();
  size_t signature_index = 0;
  for (int dy = -1; dy <= 1; ++dy)
  {
    for (int dz = -1; dz <= 1; ++dz)
    {
      for (int dx = -1; dx <= 1; ++dx)
      {
        if (dx == 0 && dy == 0 && dz == 0)
        {
          continue;
        }
        const glm::ivec3 offset(dx, dy, dz);
        const auto neighbor_coord = OffsetChunkForRepair(chunk_coord, offset);
        if (!neighbor_coord)
        {
          if (signature_stamp_valid)
            *signature_stamp_valid = false;
          return PublishedLightHaloState::Unavailable;
        }
        const UChunk *neighbor = chunks.GetChunk(*neighbor_coord);
        if (mesh->second.MeshedLightHaloSignatures[signature_index++] !=
            ChunkMeshLightHaloSignature(
                neighbor, offset,
                !neighbor && ChunkMeshSnapshot::IsAbsentOpenSkyChunk(
                                 world, *neighbor_coord)))
        {
          return PublishedLightHaloState::DiffersFromCurrent;
        }
      }
    }
  }
  return PublishedLightHaloState::MatchesCurrent;
}

void UChunkMeshCache::QueueMeshDependencyInvalidation(
    glm::ivec3 dependent_chunk)
{
  QueueMeshDependencyInvalidation(
      dependent_chunk, MeshRevisionBumpReason::PriorityDirtyEnqueued);
}

void UChunkMeshCache::QueueMeshDependencyInvalidation(
    glm::ivec3 dependent_chunk, MeshRevisionBumpReason reason)
{
  if (!ShouldQueueMeshDependencyInvalidation(
          HasGreedyMesh(dependent_chunk),
          HasDrawableGreedyMesh(dependent_chunk),
          HasActiveBoundaryOverlay(dependent_chunk)))
  {
    return;
  }
  const auto [pending, inserted] =
      PendingMeshDependencyInvalidations_.try_emplace(dependent_chunk, reason);
  if (inserted)
  {
    ++MeshDependencyQueuedSinceDrain_;
  }
  else if (reason != MeshRevisionBumpReason::PriorityLightDependencyRepair)
  {
    // This entry point is used for seam/coverage obligations, whose repair can
    // also depend on geometry. Do not let a later light-only input weaken an
    // existing geometry obligation. Geometry-capable input upgrades a
    // coalesced light-only repair.
    pending->second = reason;
  }
  if (UJobStageTrace::VisualBlackTraceEnabled() &&
      UJobStageTrace::IsVisualChunkWatched(dependent_chunk.x, dependent_chunk.y,
                                           dependent_chunk.z))
  {
    const auto retained =
        PendingMeshDependencyInvalidations_.find(dependent_chunk);
    const MeshRevisionBumpReason retained_reason =
        retained == PendingMeshDependencyInvalidations_.end()
            ? reason
            : retained->second;
    CubatariumLogInfo(
        "RelightAudit",
        std::string("mesh_dependency event=queued_single frame_epoch=") +
            std::to_string(UJobStageTrace::GetStreamingFrameEpoch()) +
            " dependent=(" + std::to_string(dependent_chunk.x) + "," +
            std::to_string(dependent_chunk.y) + "," +
            std::to_string(dependent_chunk.z) +
            ") inserted=" + (inserted ? "1" : "0") + " reason=" +
            UJobStageTrace::MeshRevisionBumpReasonName(retained_reason) +
            " backlog=" +
            std::to_string(PendingMeshDependencyInvalidations_.size()));
  }
}

void UChunkMeshCache::QueueStaleLightRemesh(glm::ivec3 chunk_coord,
                                            const char *cause)
{
  if (!HasDrawableGreedyMesh(chunk_coord) ||
      !PendingStaleLightRemeshes_.insert(chunk_coord).second)
  {
    return;
  }
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    CubatariumLogInfo("RelightAudit",
                      "stale_light_debt event=queued coord=(" +
                          std::to_string(chunk_coord.x) + "," +
                          std::to_string(chunk_coord.y) + "," +
                          std::to_string(chunk_coord.z) + ") cause=" +
                          (cause ? cause : "unspecified") + " backlog=" +
                          std::to_string(PendingStaleLightRemeshes_.size()));
  }
}

void UChunkMeshCache::DrainMeshDependencyInvalidations(
    UBlockWorld &world, int max_schedule_per_frame)
{
  LastMeshDependencyQueuedN_ = MeshDependencyQueuedSinceDrain_;
  MeshDependencyQueuedSinceDrain_ = 0;
  LastMeshDependencyAppliedN_ = 0;
  if (PendingMeshDependencyInvalidations_.empty())
  {
    return;
  }

  std::vector<glm::ivec3> candidates;
  try
  {
    candidates.reserve(PendingMeshDependencyInvalidations_.size());
  }
  catch (const std::bad_alloc &)
  {
    // No transfer has started. The persistent index still owns every key.
    return;
  }
  for (const auto &entry : PendingMeshDependencyInvalidations_)
  {
    candidates.push_back(entry.first);
  }
  std::sort(candidates.begin(), candidates.end(),
            [this](glm::ivec3 a, glm::ivec3 b)
            {
              const auto key = [this](glm::ivec3 coord)
              {
                return RepairDependencyOrderKey(
                    coord, MeshFocusGroundChunk, MeshFocusValid);
              };
              return key(a) < key(b);
            });

  // Bound both transfers to an executable owner and retirement of already
  // current publications. Mesh admission/capture/GPU budgets stay unchanged.
  const int enqueue_budget =
      RepairDependencyEnqueueBudget(max_schedule_per_frame);
  int enqueued = 0;
  const auto trace_dependency = [&](const char *event, glm::ivec3 coord,
                                    const char *reason_override = nullptr)
  {
    if (!UJobStageTrace::VisualBlackTraceEnabled() ||
        !UJobStageTrace::IsVisualChunkWatched(coord.x, coord.y, coord.z))
    {
      return;
    }
    const auto pending_reason = PendingMeshDependencyInvalidations_.find(coord);
    const char *reason = reason_override;
    if (!reason)
    {
      reason = pending_reason == PendingMeshDependencyInvalidations_.end()
                   ? "already_drained"
                   : UJobStageTrace::MeshRevisionBumpReasonName(
                         pending_reason->second);
    }
    std::string admission_context;
    if (std::string_view(event) == "admission_failed")
    {
      admission_context =
          " current_inputs=" + std::to_string(IsPublishedMeshCurrentForInputs(coord, world)) +
          " resident_gate=" + std::to_string(ShouldAdmitDirtyCoord(coord)) +
          " guard_world_matches=" + std::to_string(RepairGuardWorld == &world) +
          " awaiting_owner=" + std::to_string(GeometryAwaitingLight_.count(coord) != 0) +
          " returned_owner=" + std::to_string(std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
              [&](const auto &result) { return result.coord == coord; })) +
          " field_hint_owner=" + std::to_string(PublishedLightRefreshPending_.count(coord) != 0) +
          " enter_quiesce=" + std::to_string(EnterLitQuiesce) +
          " enter_gpu_drain=" + std::to_string(EnterGpuQuiesceDrain);
    }
    CubatariumLogInfo(
        "RelightAudit",
        std::string("mesh_dependency event=") + event + " frame_epoch=" +
            std::to_string(UJobStageTrace::GetStreamingFrameEpoch()) +
            " dependent=(" + std::to_string(coord.x) + "," +
            std::to_string(coord.y) + "," + std::to_string(coord.z) +
            ") dirty=" + (Dirty.Contains(coord) ? "1" : "0") + " raa=" +
            (RemeshAfterApply.count(coord) > 0 ? "1" : "0") + " live=" +
            (((AsyncBuilder && AsyncBuilder->IsInFlight(coord)) ||
              IsGpuExtractInFlight(coord) || IsPendingGpuApply(coord))
                 ? "1"
                 : "0") +
            " dep_backlog=" +
            std::to_string(PendingMeshDependencyInvalidations_.size()) +
            " reason=" + reason +
            " applied=" + std::to_string(LastMeshDependencyAppliedN_) + admission_context);
  };
  for (const glm::ivec3 coord : candidates)
  {
    if (enqueued >= enqueue_budget)
    {
      break;
    }
    if (!world.GetChunkManager().HasChunk(coord) ||
        !ShouldQueueMeshDependencyInvalidation(HasGreedyMesh(coord),
                                               HasDrawableGreedyMesh(coord),
                                               HasActiveBoundaryOverlay(coord)))
    {
      trace_dependency("drop_no_resident_publication", coord);
      PendingMeshDependencyInvalidations_.erase(coord);
      continue;
    }

    const bool live_pipeline =
        (AsyncBuilder && AsyncBuilder->IsInFlight(coord)) ||
        IsGpuExtractInFlight(coord) || IsPendingGpuApply(coord);
    if (live_pipeline)
    {
      trace_dependency("defer_live_owner", coord);
      continue;
    }
    if (Dirty.Contains(coord) || RemeshAfterApply.count(coord) > 0)
    {
      trace_dependency("covered_by_existing_owner", coord);
      PendingMeshDependencyInvalidations_.erase(coord);
      continue;
    }

    InvalidateMeshCapture(coord);
    const auto pending = PendingMeshDependencyInvalidations_.find(coord);
    const MeshRevisionBumpReason reason =
        pending == PendingMeshDependencyInvalidations_.end()
            ? MeshRevisionBumpReason::PriorityDirtyEnqueued
            : pending->second;
    MarkDirtyPriority(coord, reason);
    if (Dirty.Contains(coord) || RemeshAfterApply.count(coord) > 0 ||
        (AsyncBuilder && AsyncBuilder->IsInFlight(coord)) ||
        IsGpuExtractInFlight(coord) || IsPendingGpuApply(coord))
    {
      PendingMeshDependencyInvalidations_.erase(coord);
      ++LastMeshDependencyAppliedN_;
      ++enqueued;
      trace_dependency("applied", coord,
                       UJobStageTrace::MeshRevisionBumpReasonName(reason));
      if (OnMeshDependencyAppliedFn_)
      {
        OnMeshDependencyAppliedFn_(coord);
      }
    }
    else if (IsPublishedMeshCurrentForInputs(coord, world))
    {
      // MarkDirtyPriority preserves equivalent revision/demand adoption before
      // returning without work. That proven-current result also settles this
      // dependency;keeping it queued would retry the same no-op indefinitely.
      PendingMeshDependencyInvalidations_.erase(coord);
      ++enqueued;
      trace_dependency("settled_current", coord,
                       UJobStageTrace::MeshRevisionBumpReasonName(reason));
    }
    else
    {
      trace_dependency("admission_failed", coord);
    }
  }
}

void UChunkMeshCache::DrainStaleLightRemeshDebt(UBlockWorld &world,
                                                UBlockRegistry &registry,
                                                int max_schedule_per_frame)
{
  if (max_schedule_per_frame <= 0 || !MeshFocusValid)
  {
    return;
  }

  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  const UChunkManager &chunks = world.GetChunkManager();
  // A denied far repair remains durable but must not be injected into Dirty
  // ahead of the normal admission budget. Include the one-chunk approach ring:
  // it can already be on screen even though it is outside the settled publish
  // ring. The existing one-slot-per-four-frames reserve bounds the extra work.
  const int activation_radius =
      std::max(0, std::min(MeshFocusRadiusChunks,
                           kVisualStageFirstMeshRelightApproachHoriz));
  // Discover settled provisional previews, revision-stale drawables, and
  // drawable stale-dark witnesses only when they enter the active visual ring.
  // Far previews retain their ambient fallback without filling the durable
  // queue during long flights.
  for (const auto &entry : GreedyCache)
  {
    const glm::ivec3 coord = entry.first;
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {coord.x, coord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    if (horiz > activation_radius || !HasDrawableGreedyMesh(coord))
    {
      continue;
    }
    const UChunk *chunk = chunks.GetChunk(coord);
    const uint64_t field_light_rev = chunk ? chunk->GetLightFieldRevision() : 0;
    const bool revision_stale =
        chunk && (GetMeshedLightRevision(coord) < field_light_rev ||
                  GetMeshPublishRevs(coord).light_rev < field_light_rev);
    const bool has_dark_face = ChunkHasFullyDarkFace(coord);
    const bool stale_dark_face =
        has_dark_face && ChunkHasStaleDarkFaces(coord, world);
    if (!entry.second.ProvisionalLightPreview && !revision_stale &&
        !stale_dark_face)
    {
      continue;
    }
    const ChunkRenderDemandRecord *demand = GetRenderDemandStore().Find(coord);
    if (!chunk || chunk->GetNonAirCount() == 0 || !demand ||
        demand->world_epoch != CaptureStore.WorldEpoch() ||
        demand->incarnation != chunk->GetIncarnation() ||
        !LightSettlementMatchesCurrentCalculation(
            demand, chunk, CaptureStore.WorldEpoch(), world,
            registry.GetDefinitionsCatalogSnapshot()) ||
        demand->desired_light_rev > chunk->GetLightFieldRevision())
    {
      continue;
    }
    QueueStaleLightRemesh(coord, "active_ring_light_probe");
  }
  std::vector<glm::ivec3> candidates;
  try
  {
    candidates.reserve(PendingStaleLightRemeshes_.size());
  }
  catch (const std::bad_alloc &)
  {
    // No transfer has started. The persistent index still owns every key.
    return;
  }
  for (const glm::ivec3 coord : PendingStaleLightRemeshes_)
  {
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {coord.x, coord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    if (horiz <= activation_radius)
    {
      candidates.push_back(coord);
    }
  }
  if (candidates.empty())
  {
    return;
  }
  std::sort(candidates.begin(), candidates.end(),
            [this](glm::ivec3 a, glm::ivec3 b)
            {
              const auto key = [this](glm::ivec3 coord)
              {
                return RepairDependencyOrderKey(
                    coord, MeshFocusGroundChunk, MeshFocusValid);
              };
              return key(a) < key(b);
            });

  // Stale-light repair has one enqueue slot per frame, but it still consumes
  // the shared dirty-admission budget. Debt stays in this set when unrelated
  // visible work has exhausted the frame budget.
  constexpr int schedule_budget = 1;
  int admitted = 0;
  for (const glm::ivec3 coord : candidates)
  {
    if (admitted >= schedule_budget)
    {
      break;
    }
    const UChunk *chunk = chunks.GetChunk(coord);
    if (!chunk || chunk->GetNonAirCount() == 0 || !HasDrawableGreedyMesh(coord))
    {
      PendingStaleLightRemeshes_.erase(coord);
      continue;
    }
    if (RequestPublishedLightRefresh(world, registry, coord))
      continue;

    const ChunkRenderDemandRecord *demand = GetRenderDemandStore().Find(coord);
    if (!demand)
    {
      continue;
    }
    if (demand->world_epoch != CaptureStore.WorldEpoch() ||
        demand->incarnation != chunk->GetIncarnation())
    {
      PendingStaleLightRemeshes_.erase(coord);
      continue;
    }
    // Do not hash a published halo while another pipeline stage already owns
    // a replacement. Keep the durable debt and re-evaluate after that owner
    // has either published or been pruned.
    const bool dirty = Dirty.Contains(coord);
    const bool raa_pending = RemeshAfterApply.count(coord) > 0;
    const bool mesh_inflight = HasInflightMeshBuild(coord);
    const bool gpu_owned =
        IsGpuExtractInFlight(coord) || IsPendingGpuApply(coord) ||
        IsPendingGpuQueued(coord) || IsPendingGpuKickedOrDispatched(coord);
    if (dirty || raa_pending || mesh_inflight || gpu_owned)
    {
      continue;
    }
    // A neighboring mutation can queue this repair while the dependent chunk
    // is still receiving its own settled light. Retain the debt, but do not
    // build a mesh against an intermediate field revision.
    const uint64_t field_light_rev = chunk->GetLightFieldRevision();
    if (!LightSettlementMatchesCurrentCalculation(
            demand, chunk, CaptureStore.WorldEpoch(), world,
            registry.GetDefinitionsCatalogSnapshot()) ||
        demand->desired_light_rev > field_light_rev)
    {
      continue;
    }
    // CommitGpuMeshResult rejects a dark candidate while this column-wide gate
    // is active. Retain the durable halo debt, but do not repeatedly build and
    // upload a candidate that cannot be published until relight opens the gate.
    if (!ShouldAdmitVisualMeshRepairUnderLitGate(
            ShouldDeferBakedMeshUntilLit(coord)))
    {
      continue;
    }

    const uint64_t meshed_light_rev = GetMeshedLightRevision(coord);
    const uint64_t published_light_rev = GetMeshPublishRevs(coord).light_rev;
    const bool has_dark_face = ChunkHasFullyDarkFace(coord);
    const bool stale_dark_face =
        has_dark_face && ChunkHasStaleDarkFaces(coord, world);
    const bool provisional_preview = HasProvisionalLightPreview(coord);
    const bool own_light_current = meshed_light_rev >= field_light_rev &&
                                   published_light_rev >= field_light_rev &&
                                   !provisional_preview && !stale_dark_face;
    const PublishedLightHaloState halo_state =
        GetPublishedLightHaloState(coord, world);
    if (own_light_current &&
        halo_state == PublishedLightHaloState::MatchesCurrent)
    {
      PendingStaleLightRemeshes_.erase(coord);
      if (audit_relight)
      {
        CubatariumLogInfo(
            "RelightAudit",
            "stale_light_debt event=published coord=(" +
                std::to_string(coord.x) + "," + std::to_string(coord.y) + "," +
                std::to_string(coord.z) +
                ") field_light_rev=" + std::to_string(field_light_rev) +
                " meshed_light_rev=" + std::to_string(meshed_light_rev) +
                " published_light_rev=" + std::to_string(published_light_rev) +
                " halo_state=" + std::to_string(static_cast<int>(halo_state)) +
                " backlog=" +
                std::to_string(PendingStaleLightRemeshes_.size()));
      }
      continue;
    }
    const int64_t horiz = ChunkRepairHorizontalDistance(
        {coord.x, coord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z});
    // The stale-light probe samples drawable chunks through the complete lit
    // visual ring (up to activation_radius), while the old fallback only
    // reserved service for the two innermost chunks. Under sustained admission
    // pressure, visible debt at radii 3..8 could therefore stay queued for the
    // whole flight. Preserve the shared budget when it is available, then give
    // one bounded repair slot every four scheduler frames anywhere in that
    // same drawable ring.
    const bool reserved_visible_light_slot =
        horiz <= activation_radius && (Dirty.GetScheduleFrame() % 4u) == 0u;
    if (!TryConsumeDirtyAdmit() && !reserved_visible_light_slot)
    {
      break;
    }

    InvalidateMeshCapture(coord);
    MarkDirty(coord, MeshRevisionBumpReason::PriorityRelitInstallRepair);
    // Keep a drawable light repair in RemeshQ and apply the existing visible
    // repair priority. MarkDirtyPriority may route ordinary drawable work to
    // the generic remesh lane, where hole/backlog pruning can discard this
    // durable owner's ticket before its light revision is published.
    (void)PrioritizeVisibleLightRepairRemesh(coord);
    const bool has_owner =
        Dirty.Contains(coord) || RemeshAfterApply.count(coord) > 0 ||
        HasInflightMeshBuild(coord) || IsGpuExtractInFlight(coord) ||
        IsPendingGpuApply(coord) || IsPendingGpuQueued(coord) ||
        IsPendingGpuKickedOrDispatched(coord);
    if (!has_owner)
    {
      continue;
    }
    ++admitted;
    if (OnMeshDependencyAppliedFn_)
    {
      OnMeshDependencyAppliedFn_(coord);
    }
    if (audit_relight)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "stale_light_debt event=admitted coord=(" + std::to_string(coord.x) +
              "," + std::to_string(coord.y) + "," + std::to_string(coord.z) +
              ") field_light_rev=" + std::to_string(field_light_rev) +
              " meshed_light_rev=" + std::to_string(meshed_light_rev) +
              " published_light_rev=" + std::to_string(published_light_rev) +
              " dirty=" + std::to_string(Dirty.Contains(coord)) +
              " raa=" + std::to_string(RemeshAfterApply.count(coord) > 0) +
              " mesh_inflight=" + std::to_string(HasInflightMeshBuild(coord)) +
              " gpu_owned=" + std::to_string(gpu_owned) +
              " halo_state=" + std::to_string(static_cast<int>(halo_state)) +
              " backlog=" + std::to_string(PendingStaleLightRemeshes_.size()));
    }
  }
}

void UChunkMeshCache::RequestPackedSettingsRetirement()
{
  PackedSettingsRetirementPending_ = PackedSettingsRetirementPending_ ||
      GetPendingGpuAppliesCount() != 0 ||
      std::any_of(GeometryAwaitingLight_.begin(), GeometryAwaitingLight_.end(),
                  [](const auto &entry) { return entry.second.gpu.has_value(); });
}

void UChunkMeshCache::ReleasePendingGpuTicket(PendingGpuApply &pending)
{
  pending.kick_notice_step = PendingGpuApply::KickNoticeStep::None;
  // valid describes usable compute output, not ownership of the staging slot.
  // Counter/readback failures can invalidate output before the cache cancels
  // it.
  if (GpuPipeline)
    GpuPipeline->GetAllocator().ReleaseStagingSlot(pending.ticket.slotKey);
  if (GpuPipeline && GpuPipeline->MatchesReadbackStorage(pending.ticket) &&
      pending.ticket.fence)
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    glDeleteSync(pending.ticket.fence);
#endif
  }
  if (GpuPipeline)
    GpuPipeline->ReleaseReadbackSlot(pending.ticket);
  pending.ticket = {};
}

bool UChunkMeshCache::TryDispatchGpuKickNotice(PendingGpuApply &pending)
{
  using Step = PendingGpuApply::KickNoticeStep;
  try
  {
    if (pending.kick_notice_step == Step::Stage)
    {
      if (pending.stageTrace.job_id != 0)
        NoteMeshJobStage(pending.stageTrace, JobStage::GpuKicked);
      pending.kick_notice_step = Step::Extract;
    }
    if (pending.kick_notice_step == Step::Extract)
    {
      GpuExtractInFlight.insert(pending.coord);
      pending.kick_notice_step = Step::Progress;
    }
    if (pending.kick_notice_step == Step::Progress)
    {
      NoteGpuPipelineProgress(pending.coord);
      pending.kick_notice_step = Step::None;
    }
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  return true;
}

void UChunkMeshCache::ResetGpuDelivery()
{
  auto &delivery = *GpuDelivery_;
  auto &pending = delivery.pending;
  delivery.waiting = false;
  delivery.kick_handoff = false;
  delivery.cancelled = false;
  pending.kick_notice_step = PendingGpuApply::KickNoticeStep::None;
  pending.resultCredit.reset();
  pending.gpuCredit.reset();
  pending.inputCatalog.reset();
  pending.snapshot.renderLight.reset();
  pending.snapshot.worldGeometryIdentity.reset();
  pending.crossCenters.clear();
  pending.ticket = {};
  delivery.result = {};
}

void UChunkMeshCache::DropGpuDelivery(glm::ivec3 coord)
{
  if (!HasGpuDeliveryOwner() || GpuDelivery_->pending.coord != coord)
    return;
  auto &delivery = *GpuDelivery_;
  if (delivery.applying)
  {
    delivery.cancelled = true;
    return;
  }
  if (delivery.kick_handoff)
    ReleasePendingGpuTicket(delivery.pending);
  else if (GpuPipeline)
    GpuPipeline->GetAllocator().ReleaseStagingSlot(delivery.result.slotKey);
  if (delivery.pending.stageTrace.job_id)
    UJobStageTrace::NoteTerminal(delivery.pending.stageTrace, JobStage::Cancelled,
                                 JobTerminalReason::JobIdentityReplaced);
  ResetGpuDelivery();
}

bool UChunkMeshCache::PublishGpuDelivery(const UBlockWorld &world,
                                        UBlockRegistry &registry, bool replay)
{
  auto &delivery = *GpuDelivery_;
  auto &pending = delivery.pending;
  const auto coord = pending.coord;
  const auto &snapshot = pending.snapshot;
  if (replay)
  {
    const auto active = ActiveMeshSourceRevision.find(coord);
    if (active == ActiveMeshSourceRevision.end() || active->second != pending.sourceRevision)
    {
      DropGpuDelivery(coord);
      return false;
    }
    if (!world.GetChunkManager().HasChunk(coord))
    {
      ActiveMeshSourceRevision.erase(active);
      DropGpuDelivery(coord);
      return false;
    }
    bool stale = false;
    try
    {
      const auto current_catalog = registry.GetDefinitionsCatalogSnapshot();
      const bool catalog_current = snapshot.lightInputs == MeshLightInputs::PhysicalField
          ? SameGeometryCatalog(pending.inputCatalog, current_catalog)
          : pending.inputCatalog == current_catalog;
      stale = !MeshCaptureOwnerStillCurrent(world, snapshot.sourceWorldEpoch,
                                            snapshot.sourceCaptureGeneration, snapshot.lightInputs) ||
          pending.sourceRevision != MeshRevisions.Current(coord) ||
          !catalog_current ||
          (snapshot.lightInputs == MeshLightInputs::PhysicalField &&
           !snapshot.InputsStillValid(world));
    }
    catch (const std::bad_alloc &)
    {
      return false;
    }
    if (stale)
    {
      delivery.applying = true;
      const bool transferred = TryTransferMeshRetryToDirty(world, coord);
      delivery.applying = false;
      if (transferred)
      {
        CaptureStore.Invalidate(coord);
        DropGpuDelivery(coord);
      }
      return false;
    }
  }
  bool defer = false;
  bool committed = false;
  delivery.applying = true;
  {
    struct FinishApply { bool &flag; ~FinishApply() { flag = false; } } finish{delivery.applying};
    committed = CommitGpuMeshResult(
        world, registry, coord, pending.sourceRevision, std::move(delivery.result),
        std::move(pending.crossCenters), pending.accepted_input_stale,
        snapshot.inputStampsValid ? snapshot.inputStamps[0].light : 0ull,
        snapshot.inputStampsValid, snapshot.boundaryOverlay, pending.accepted_geom_stale,
        pending.stageTrace, snapshot.inputStampsValid ? &snapshot.inputStamps : nullptr,
        snapshot.GeometryRenderInputs(pending.inputCatalog), snapshot.renderLight,
        snapshot.sourceWorldEpoch, std::move(pending.resultCredit), &snapshot.lightHaloSignatures,
        snapshot.lightInputs, snapshot.sourceCaptureGeneration, &defer, &delivery.cancelled);
  }
  if (defer && !delivery.cancelled)
    return false;
  if (!GeometryAwaitingLight_.count(coord))
  {
    const auto active = ActiveMeshSourceRevision.find(coord);
    if (active != ActiveMeshSourceRevision.end() && active->second == pending.sourceRevision)
      ActiveMeshSourceRevision.erase(active);
  }
  if (defer)
    DropGpuDelivery(coord);
  else
    ResetGpuDelivery();
  return committed;
}

void UChunkMeshCache::CancelPendingGpuOutsideLease(glm::ivec3 focus,
                                                   int keep_horiz_lease)
{
  if (HasGpuDeliveryOwner())
  {
    const auto coord = GpuDelivery_->pending.coord;
    const auto distance = std::max(ChunkRepairAxisDistance(coord.x, focus.x), ChunkRepairAxisDistance(coord.z, focus.z));
    if (keep_horiz_lease < 0 || distance > keep_horiz_lease)
      DropGpuDelivery(coord);
  }
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();)
  {
    const auto horiz = std::max(ChunkRepairAxisDistance(it->coord.x, focus.x),
                               ChunkRepairAxisDistance(it->coord.z, focus.z));
    if (keep_horiz_lease >= 0 && horiz <= keep_horiz_lease)
    {
      ++it;
      continue;
    }
    ReleasePendingGpuTicket(*it);
    UJobStageTrace::NoteTerminal(it->stageTrace, JobStage::Cancelled,
                                JobTerminalReason::SubmissionEpochChanged);
    GpuExtractInFlight.erase(it->coord);
    it = PendingGpuApplies.erase(it); // releases pending payload byte credit
    TouchPendingGpuIndex();
  }
}

void UChunkMeshCache::RequeueFailedGpuMesh(glm::ivec3 coord)
{
  // Do not resubmit the same oversized section to the same bounded GPU slot.
  // Retain any drawable predecessor while the ordinary worker budget admits
  // a canonical CPU successor with freshly captured inputs.
  if (CpuMeshRecovery.insert(coord).second)
    CubatariumLogInfo("GpuMeshRecovery", "event=cpu_fallback coord=(" +
                                             std::to_string(coord.x) + "," +
                                             std::to_string(coord.y) + "," +
                                             std::to_string(coord.z) + ")");
  CaptureStore.Invalidate(coord);
  if (HasDrawableGreedyMesh(coord))
    Dirty.MarkDirty(coord);
  else
    Dirty.MarkDirtyPriority(coord);
}

void UChunkMeshCache::EnsureGpuPipeline()
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (!GpuPipelineInitAttempted)
  {
    GpuPipelineInitAttempted = true;
    if (Render.GpuPackedMeshing)
    {
      GpuPipeline = std::make_unique<UGpuMeshPipeline>();
      if (!GpuPipeline->Init())
      {
        GpuPipeline.reset();
      }
    }
  }
#endif
}

UGpuMeshPipeline *UChunkMeshCache::GetGpuMeshPipeline()
{
  EnsureGpuPipeline();
  return GpuPipeline.get();
}

const UGpuMeshPipeline *UChunkMeshCache::GetGpuMeshPipeline() const
{
  return GpuPipeline.get();
}

void UChunkMeshCache::RemoveChunk(glm::ivec3 chunkCoord)
{
  DropDeferredSynchronousMeshes(chunkCoord, chunkCoord.y);
  DropBakedMeshFollowUp(chunkCoord, chunkCoord.y);
  DropPublishedLightRefresh(chunkCoord);
  DropGeometryAwaitingLight(chunkCoord);
  DropReturnedMeshResult(chunkCoord);
  DropGpuDelivery(chunkCoord);
  ClearPriorLitHoldAge(chunkCoord);
  GetRenderDemandStore().RemoveGeometry(chunkCoord);
  CpuMeshRecovery.erase(chunkCoord);
  PendingStaleLightRemeshes_.erase(chunkCoord);
  PendingMeshDependencyInvalidations_.erase(chunkCoord);
  if (GpuPipeline)
  {
    GpuPipeline->FreeChunk(chunkCoord);
  }
  GpuExtractInFlight.erase(chunkCoord);
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();)
  {
    if (it->coord == chunkCoord)
    {
      ActiveMeshSourceRevision.erase(chunkCoord);
      ReleasePendingGpuTicket(*it);
      UJobStageTrace::NoteTerminal(it->stageTrace, JobStage::Cancelled,
                                   JobTerminalReason::ChunkNotResident);
      it = PendingGpuApplies.erase(it);
      TouchPendingGpuIndex();
    }
    else
    {
      ++it;
    }
  }
  Cache.erase(chunkCoord);
  EraseGreedyChunk(chunkCoord);
  NoteGeometryDirty(chunkCoord);
  const auto vIt = GreedyVertexCountByChunk.find(chunkCoord);
  if (vIt != GreedyVertexCountByChunk.end())
  {
    GreedyVertexCountTotal -= vIt->second;
    GreedyVertexCountByChunk.erase(vIt);
  }
  Dirty.Erase(chunkCoord);
  RemeshAfterApply.erase(chunkCoord);
  RemeshDeferredSet_.erase(chunkCoord);
  RemeshDeferredRing_.Erase(chunkCoord);
  ScheduledThisFrame_.erase(chunkCoord);
  if (AsyncBuilder)
    AsyncBuilder->ForgetInflight(chunkCoord);
  MeshRevisions.Erase(chunkCoord);
  ActiveMeshSourceRevision.erase(chunkCoord);
  if (PendingCaptureSet_.erase(chunkCoord) && CaptureWorker)
    CaptureWorker->CancelCoord(chunkCoord);
  PendingCaptureReady_.erase(chunkCoord);
  CaptureStore.Invalidate(chunkCoord);
  SoftDeferHeld.erase(chunkCoord);
  SoftDeferHeldAge.erase(chunkCoord);
  EnterTerminalHeld.erase(chunkCoord);
  GreedyBatchesDirty = true;
  if (chunkCoord.y == 0)
  {
    const glm::ivec3 ground(chunkCoord.x, 0, chunkCoord.z);
    if (CpuFluidSurfaceBuild.Ground() == ground)
    {
      CancelCpuFluidSurfaceBuild();
    }
    FluidSurfaceCache.erase(ground);
    FluidSurfaceDirty.erase(ground);
  }
  ++MeshRevision;
  InstancesDirty = true;
  CrossBatchesDirty = true;
  InvalidateVisibleList();
}

void UChunkMeshCache::RemoveColumn(glm::ivec3 ground_coord, int min_cy,
                                   int max_cy)
{
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  DropDeferredSynchronousMeshes({ground_coord.x, min_cy, ground_coord.z}, max_cy);
  DropBakedMeshFollowUp({ground_coord.x, min_cy, ground_coord.z}, max_cy);
  // Match RemoveChunk, but visit pending tickets once for the signed range.
  // An old ticket can otherwise restore a screen-ray pin after Dirty.Erase.
  for (auto it = PendingGpuApplies.begin(); it != PendingGpuApplies.end();)
  {
    const auto coord = it->coord;
    if (coord.x != ground_coord.x || coord.z != ground_coord.z ||
        coord.y < min_cy || coord.y > max_cy)
    {
      ++it;
      continue;
    }
    ReleasePendingGpuTicket(*it);
    UJobStageTrace::NoteTerminal(it->stageTrace, JobStage::Cancelled,
                                 JobTerminalReason::ChunkNotResident);
    it = PendingGpuApplies.erase(it);
    TouchPendingGpuIndex();
  }
  ForEachChunkRepairSlice(min_cy, max_cy, [&](int cy)
  {
    const glm::ivec3 slice(ground_coord.x, cy, ground_coord.z);
    DropPublishedLightRefresh(slice);
    DropGeometryAwaitingLight(slice);
    DropReturnedMeshResult(slice);
    DropGpuDelivery(slice);
    ClearPriorLitHoldAge(slice);
    GetRenderDemandStore().RemoveGeometry(slice);
    PendingStaleLightRemeshes_.erase(slice);
    PendingMeshDependencyInvalidations_.erase(slice);
    if (GpuPipeline)
    {
      GpuPipeline->FreeChunk(slice);
    }
    Cache.erase(slice);
    EraseGreedyChunk(slice);
    NoteGeometryDirty(slice);
    const auto vIt = GreedyVertexCountByChunk.find(slice);
    if (vIt != GreedyVertexCountByChunk.end())
    {
      GreedyVertexCountTotal -= vIt->second;
      GreedyVertexCountByChunk.erase(vIt);
    }
    Dirty.Erase(slice);
    RemeshAfterApply.erase(slice);
    GpuExtractInFlight.erase(slice);
    RemeshDeferredSet_.erase(slice);
    RemeshDeferredRing_.Erase(slice);
    ScheduledThisFrame_.erase(slice);
    MeshRevisions.Erase(slice);
    ActiveMeshSourceRevision.erase(slice);
    if (PendingCaptureSet_.erase(slice) && CaptureWorker)
      CaptureWorker->CancelCoord(slice);
    PendingCaptureReady_.erase(slice);
    CaptureStore.Invalidate(slice);
    SoftDeferHeld.erase(slice);
    SoftDeferHeldAge.erase(slice);
    if (AsyncBuilder)
    {
      AsyncBuilder->ForgetInflight(slice);
    }
  });
  if (CpuFluidSurfaceBuild.Ground() == ground_coord)
  {
    CancelCpuFluidSurfaceBuild();
  }
  FluidSurfaceCache.erase(ground_coord);
  FluidSurfaceDirty.erase(ground_coord);
  ++MeshRevision;
  GreedyBatchesDirty = true;
  InstancesDirty = true;
  CrossBatchesDirty = true;
  InvalidateVisibleList();
}
size_t UChunkMeshCache::GetGreedyVertexCount() const
{
  return GreedyVertexCountTotal;
}
void UChunkMeshCache::RebuildFlatInstanceList(const Frustum *frustum,
                                              const glm::vec3 *cameraPos,
                                              float maxCullDistance)
{
  const bool horizontal_cull = UseHorizontalCullDistance();
  Instances.clear();
  for (const auto &entry : Cache)
  {
    if (frustum && cameraPos)
    {
      if (!frustum->IntersectsChunkAABB(ChunkAABBMin(entry.first),
                                        ChunkAABBMax(entry.first), *cameraPos,
                                        maxCullDistance, horizontal_cull))
      {
        continue;
      }
    }
    Instances.insert(Instances.end(), entry.second.begin(), entry.second.end());
  }
  InstancesDirty = false;
  ++CullRevision;
}
bool UChunkMeshCache::TrySkipFlatRebuildForVisibleChunks(
    const Frustum *frustum, const glm::vec3 *cameraPos, float maxCullDistance)
{
  if (!frustum || !cameraPos)
  {
    return false;
  }
  if (PendingMeshRevisionBump)
  {
    return false;
  }
  const bool horizontal_cull = UseHorizontalCullDistance();
  const CullInputKey current = MakeCullInputKey(
      CullPassId::FlatVisible, MeshRevision, CullRevision, *cameraPos,
      HashFrustumPlanes(frustum->planes), maxCullDistance, horizontal_cull,
      !LastVisibleChunks.empty() && HasAnyValidatedDrawRefs());
  if (CullInputKeyAllowsCacheReuse(LastFlatCullInputKey, current) &&
      MeshRevision == LastVisibleMeshRevision && !LastVisibleChunks.empty() &&
      HasAnyValidatedDrawRefs())
  {
    return true;
  }
  std::vector<glm::ivec3> visible;
  visible.reserve(GreedyCache.size());
  for (const auto &entry : GreedyCache)
  {
    if (!frustum->IntersectsChunkAABB(ChunkAABBMin(entry.first),
                                      ChunkAABBMax(entry.first), *cameraPos,
                                      maxCullDistance, horizontal_cull))
    {
      continue;
    }
    visible.push_back(entry.first);
  }
  std::sort(visible.begin(), visible.end(),
            [](const glm::ivec3 &a, const glm::ivec3 &b)
            {
              if (a.x != b.x)
              {
                return a.x < b.x;
              }
              if (a.y != b.y)
              {
                return a.y < b.y;
              }
              return a.z < b.z;
            });
  const bool have_draw_refs = HasAnyValidatedDrawRefs();
  // Empty==empty + unchanged revision would lock a sky hole forever
  // (manual 083819: first frustum miss, then skip until look/revision moved).
  // Stale GpuPacked refs (cache GpuResident but slot freed) must not count.
  if (visible == LastVisibleChunks && MeshRevision == LastVisibleMeshRevision &&
      (have_draw_refs || !visible.empty()))
  {
    LastFlatCullInputKey = current;
    LastFlatCullInputKey.resultValid = true;
    return true;
  }
  LastVisibleChunks = std::move(visible);
  LastVisibleMeshRevision = MeshRevision;
  LastFlatCullInputKey = current;
  LastFlatCullInputKey.resultValid = true;
  return false;
}
void UChunkMeshCache::RebuildFlatGreedyBatches(const Frustum *frustum,
                                               const glm::vec3 *cameraPos,
                                               float maxCullDistance)
{
  // Draw refs contain material ranges and batch indices into the published
  // representation. Once its payload changes, the old refs are invalid even
  // if its coordinate and slot remain live. Rebuild before the next draw;
  // rate-limiting this step mixes publication generations and drops surfaces.
  if (frustum && cameraPos && !GreedyBatchesDirty &&
      TrySkipFlatRebuildForVisibleChunks(frustum, cameraPos, maxCullDistance))
  {
    GreedyBatchesDirty = false;
    return;
  }
  const auto t0 = std::chrono::high_resolution_clock::now();
  const bool horizontal_cull = UseHorizontalCullDistance();
  if (frustum && cameraPos)
  {
    // Frustum-culling yields a view-dependent ref list; no persistent index.
  }
  GreedyOpaqueCutoutRefs.clear();
  GreedyTransparentRefs.clear();
  GpuPackedOpaqueRefs.clear();
  GpuPackedTransparentRefs.clear();
  GreedyOpaqueCutoutRefs.reserve(GreedyCache.size() * 4);
  GreedyTransparentRefs.reserve(GreedyCache.size());
  GpuPackedOpaqueRefs.reserve(GreedyCache.size());
  GpuPackedTransparentRefs.reserve(GreedyCache.size());

  for (const auto &entry : GreedyCache)
  {
    if (!ChunkPassesFrustum(frustum, cameraPos, maxCullDistance, entry.first,
                            horizontal_cull))
    {
      continue;
    }
    if (entry.second.GpuResident && entry.second.GpuQuadCount > 0)
    {
      EnsureGpuPipeline();
      if (GpuPipeline && GpuPipeline->HasGpuMesh(entry.first))
      {
        GpuPackedChunkRef pref;
        pref.chunkCoord = entry.first;
        pref.slotIndex = entry.second.GpuSlotIndex;
        pref.renderLightBinding = entry.second.GpuRenderLightBinding;
        pref.blockRanges = entry.second.GpuBlockRanges;
        if (entry.second.GpuTransparent)
        {
          GpuPackedTransparentRefs.push_back(std::move(pref));
        }
        else
        {
          GpuPackedOpaqueRefs.push_back(std::move(pref));
        }
        continue;
      }
      // Stale residency: GreedyCache flags without live SSBO slot (manual
      // 105307: opaque_gpu_packed_n>0 but DrawPackedGpuMeshes no-op).
      ClearStaleGpuResidentFlags(entry.first);
      bool has_cpu_drawable = false;
      for (const GreedyMeshBatch &batch : entry.second.batches)
      {
        if (!batch.vertices.empty() && !batch.indices.empty())
        {
          has_cpu_drawable = true;
          break;
        }
      }
      if (!has_cpu_drawable)
      {
        MarkDirty(entry.first);
      }
    }
    const std::vector<GreedyMeshBatch> &batches = entry.second.batches;
    for (size_t i = 0; i < batches.size(); ++i)
    {
      const GreedyMeshBatch &chunk_batch = batches[i];
      if (chunk_batch.vertices.empty() || chunk_batch.indices.empty())
      {
        continue;
      }
      const GreedyBatchRef ref{entry.first, static_cast<uint16_t>(i),
                               chunk_batch.blockId};
      if (chunk_batch.Transparent)
      {
        GreedyTransparentRefs.push_back(ref);
      }
      else
      {
        GreedyOpaqueCutoutRefs.push_back(ref);
      }
    }
  }

  // Same fallback as RebuildFlatCrossInstances: a bad/empty frustum must not
  // leave GreedyCache undrawn (sky-only while greedy_vertices stay high).
  if (frustum && cameraPos && GreedyOpaqueCutoutRefs.empty() &&
      GreedyTransparentRefs.empty() && GpuPackedOpaqueRefs.empty() &&
      GpuPackedTransparentRefs.empty() && !GreedyCache.empty())
  {
    RebuildFlatGreedyBatches(nullptr, nullptr, 0.0f);
    return;
  }

  GreedyBatchesDirty = false;
  ++CullRevision;
  LastFlatRebuildMs = std::chrono::duration<double, std::milli>(
                          std::chrono::high_resolution_clock::now() - t0)
                          .count();
}
void UChunkMeshCache::RebuildFlatCrossInstances(const Frustum *frustum,
                                                const glm::vec3 *cameraPos,
                                                float maxCullDistance)
{
  const bool horizontal_cull = UseHorizontalCullDistance();
  // Flatten installed artifacts, not queued replacements. A pending
  // revision for one section must never veto another section's plants.
  // Validate contributors against their own publication, including the
  // retained predecessor while the next revision is in flight.
  auto *demand = kChunkDemandShadow() ? &GetRenderDemandStore() : nullptr;
  bool retry = false;
  const auto merge_from_cache = [&](const Frustum *cull_frustum,
                                    const glm::vec3 *cull_camera,
                                    float cull_distance)
      -> std::unordered_map<BlockId, CrossInstanceBatch>
  {
    std::unordered_map<BlockId, CrossInstanceBatch> merged;
    for (const auto &entry : GreedyCache)
    {
      if (!ChunkPassesFrustum(cull_frustum, cull_camera, cull_distance,
                              entry.first, horizontal_cull))
      {
        continue;
      }
      const auto &mesh = entry.second;
      if (!HasCrossInstances(mesh.crossCenters))
        continue;
      const auto &got = mesh.PublishRevs;
      if (demand && got.geom_rev != 0)
      {
        if (const auto *rec = demand->Find(entry.first))
        {
          // A newly tracked section may only have a requested revision.
          // Once published, compare the installed geometry and light as
          // one pair. Never mix a pending light revision with live geometry.
          const bool published = rec->published_geom_rev != 0;
          const auto geom = published ? rec->published_geom_rev : rec->desired_geom_rev;
          const auto light = published ? rec->published_light_rev : rec->desired_light_rev;
          const auto validation = ValidateCrossOrShellPublication(
              got.geom_rev, got.light_rev, /*light_valid=*/true,
              geom ? geom : got.geom_rev, light ? light : got.light_rev);
          if (!PublicationCandidateAccepted(validation))
          {
            NotePublicationRejectClass(validation, PubRejectLightInvalidN,
                                       PubRejectSourceMismatchN, PubRejectOtherN);
            retry = true;
            continue;
          }
        }
      }
      for (const auto &pair : entry.second.crossCenters)
      {
        auto &dst = merged[pair.first];
        dst.blockId = pair.first;
        const auto &binding = entry.second.RenderLightBinding;
        for (auto instance : pair.second)
        {
          instance.renderLightHandle =
              binding ? binding->ShaderWords() : std::array<uint32_t, 4>{};
          AppendCrossInstance(dst, instance, binding);
        }
      }
    }
    return merged;
  };

  std::unordered_map<BlockId, CrossInstanceBatch> merged =
      merge_from_cache(frustum, cameraPos, maxCullDistance);
  if (!retry && frustum && cameraPos && merged.empty() && !GreedyCache.empty() &&
      (CrossBatchesDirty || CrossBatches.empty()))
  {
    merged = merge_from_cache(nullptr, nullptr, 0.0f);
  }
  else if (!retry && frustum && cameraPos && merged.empty() && !GreedyCache.empty())
  {
    return;
  }
  CrossBatches.clear();
  CrossBatches.reserve(merged.size());
  for (auto &pair : merged)
  {
    CrossBatches.push_back(std::move(pair.second));
  }
  CrossBatchesDirty = retry;
}
void UChunkMeshCache::RebuildGreedyVisibleForCull(const Frustum *frustum,
                                                  const glm::vec3 *camera_pos,
                                                  float max_cull_distance)
{
  RebuildFlatGreedyBatches(frustum, camera_pos, max_cull_distance);
}

void UChunkMeshCache::CollectGreedyCullSpheres(
    std::vector<CullSphereEntry> &out) const
{
  out.clear();
  out.reserve(GreedyCache.size());
  for (const auto &entry : GreedyCache)
  {
    const glm::vec3 bmin = ChunkAABBMin(entry.first);
    const glm::vec3 bmax = ChunkAABBMax(entry.first);
    const glm::vec3 center = (bmin + bmax) * 0.5f;
    const float radius = glm::length(bmax - center);
    CullSphereEntry e;
    e.sphere = glm::vec4(center, radius);
    e.coord = entry.first;
    out.push_back(e);
  }
}

void UChunkMeshCache::RebuildFlatGreedyFromVisibilityMask(
    const uint32_t *vis, size_t vis_count,
    const std::vector<CullSphereEntry> &entries)
{
  const auto t0 = std::chrono::high_resolution_clock::now();
  GreedyOpaqueCutoutRefs.clear();
  GreedyTransparentRefs.clear();
  GreedyOpaqueCutoutRefs.reserve(GreedyCache.size() * 4);
  GreedyTransparentRefs.reserve(GreedyCache.size());
  const size_t n = (std::min)(vis_count, entries.size());
  for (size_t i = 0; i < n; ++i)
  {
    if (!vis[i])
    {
      continue;
    }
    const auto it = GreedyCache.find(entries[i].coord);
    if (it == GreedyCache.end())
    {
      continue;
    }
    const std::vector<GreedyMeshBatch> &batches = it->second.batches;
    for (size_t bi = 0; bi < batches.size(); ++bi)
    {
      const GreedyMeshBatch &chunk_batch = batches[bi];
      if (chunk_batch.vertices.empty() || chunk_batch.indices.empty())
      {
        continue;
      }
      const GreedyBatchRef ref{entries[i].coord, static_cast<uint16_t>(bi),
                               chunk_batch.blockId};
      if (chunk_batch.Transparent)
      {
        GreedyTransparentRefs.push_back(ref);
      }
      else
      {
        GreedyOpaqueCutoutRefs.push_back(ref);
      }
    }
  }
  GreedyBatchesDirty = false;
  ++CullRevision;
  LastFlatRebuildMs = std::chrono::duration<double, std::milli>(
                          std::chrono::high_resolution_clock::now() - t0)
                          .count();
}

void UChunkMeshCache::UpdateVisibleInstances(const Frustum &frustum,
                                             const glm::mat4 &viewProj,
                                             const glm::vec3 &cameraPos)
{
  CUBA_ZONE("UpdateVisibleInstances");
  (void)viewProj;
  const float maxCullDistance = MaxCullDistance();
  const bool greedy_refs_empty =
      GreedyOpaqueCutoutRefs.empty() && GreedyTransparentRefs.empty() &&
      GpuPackedOpaqueRefs.empty() && GpuPackedTransparentRefs.empty();
  const CullInputKey current =
      MakeCullInputKey(CullPassId::FlatVisible, MeshRevision, CullRevision,
                       cameraPos, HashFrustumPlanes(frustum.planes),
                       maxCullDistance, UseHorizontalCullDistance(), true);
  // The flat greedy and cross lists are view-dependent. A new camera/frustum
  // must invalidate them even when no mesh result made the cache dirty; the
  // old guard fell through on a key miss but rebuilt only dirty lists, then
  // cached the new key beside stale refs.
  const bool cull_input_changed =
      Render.FrustumCulling &&
      !CullInputKeyAllowsCacheReuse(LastFlatCullInputKey, current);
  const bool needs_greedy_rebuild =
      GreedyBatchesDirty || (greedy_refs_empty && !GreedyCache.empty()) ||
      cull_input_changed;
  const bool needs_cross_rebuild =
      CrossBatchesDirty ||
      (CrossBatches.empty() && TotalCrossCenterCount() > 0) ||
      cull_input_changed;
  if (!InstancesDirty && !needs_greedy_rebuild && !needs_cross_rebuild &&
      CullInputKeyAllowsCacheReuse(LastFlatCullInputKey, current))
  {
    return;
  }
  if (Render.GreedyMeshing)
  {
    // A retry can replace a subset without changing the camera, mesh
    // revision or number of ready instances. Invalidate the GPU selection
    // even when the ordinary greedy pass did not advance its cull key.
    if (needs_cross_rebuild && !needs_greedy_rebuild && CrossBatchesDirty)
      ++CullRevision;
    if (Render.FrustumCulling)
    {
      if (needs_greedy_rebuild)
      {
        const auto t0 = std::chrono::steady_clock::now();
        if (CullBackend)
        {
          CullBackend->RebuildVisible(*this, &frustum, &cameraPos,
                                      maxCullDistance);
        }
        else
        {
          RebuildFlatGreedyBatches(&frustum, &cameraPos, maxCullDistance);
        }
        LastGpuCullMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
      }
      if (needs_cross_rebuild)
      {
        RebuildFlatCrossInstances(&frustum, &cameraPos, maxCullDistance);
      }
    }
    else
    {
      if (needs_greedy_rebuild)
      {
        RebuildFlatGreedyBatches(nullptr, nullptr, 0.0f);
        LastGpuCullMs = 0.0;
      }
      if (needs_cross_rebuild)
      {
        RebuildFlatCrossInstances(nullptr, nullptr, 0.0f);
      }
    }
  }
  else
  {
    if (Render.FrustumCulling)
    {
      RebuildFlatInstanceList(&frustum, &cameraPos, maxCullDistance);
    }
    else
    {
      RebuildFlatInstanceList(nullptr, nullptr, 0.0f);
    }
  }
  // Rebuilds bump CullRevision. Cache the post-rebuild key, or the next frame
  // would observe our own output revision as another input change.
  LastFlatCullInputKey =
      MakeCullInputKey(CullPassId::FlatVisible, MeshRevision, CullRevision,
                       cameraPos, HashFrustumPlanes(frustum.planes),
                       maxCullDistance, UseHorizontalCullDistance(), true);
}
void UChunkMeshCache::EnsureAsyncBuilder()
{
  if (!AsyncBuilder)
  {
    AsyncBuilder = std::make_unique<UAsyncMeshBuilder>();
    AsyncBuilder->SetRenderDemandStore(RenderDemandStore);
  }
  if (AsyncBuilder && MesherBackend)
  {
    AsyncBuilder->SetMesher(MesherBackend);
  }
}

void UChunkMeshCache::EnsureCaptureWorker()
{
  if (!CaptureWorker)
  {
    CaptureWorker = std::make_unique<UMeshCaptureWorker>(1);
  }
}

WorkToken UChunkMeshCache::MakeCaptureWorkToken(glm::ivec3 coord) const
{
  WorkToken token;
  token.world_epoch = CaptureStore.WorldEpoch();
  token.coord = coord;
  token.domain = WorkDomain::MeshCapture;
  token.generation = NextCaptureId_.fetch_add(1, std::memory_order_relaxed);
  return token;
}

UChunkMeshCache::SnapshotAcquireDeferReason UChunkMeshCache::SubmitWorkerCapture(
    const UBlockWorld &world, const UBlockRegistry *registry, glm::ivec3 coord,
    uint64_t source_revision)
{
  if (PendingCaptureSet_.count(coord) || PendingCaptureReady_.count(coord) ||
      PendingCaptureSet_.size() + PendingCaptureReady_.size() >= kMaxPendingCaptureSet)
    return SnapshotAcquireDeferReason::RefreshCountBudget;
  EnsureCaptureWorker();
  if (CaptureWorker->GetInFlightCount() >= kWorkerInflightCap)
    return SnapshotAcquireDeferReason::RefreshCountBudget;
  if (!CaptureStore.TryAcquireSnapshotCredit())
    return SnapshotAcquireDeferReason::PipelineBytes;
  UPipelineCreditGuard credit(PipelineCreditKind::Snapshot, kEstimatedChunkSnapshotBytes, true);

  WorkToken work = MakeCaptureWorkToken(coord);
  work.chunk_incarnation = ChunkIncarnationAt(world, coord);
  const MeshCaptureToken token{work.world_epoch, source_revision, work.generation,
                               CaptureStore.LightInputsPolicy(),
                               CaptureStore.CapturePolicyGeneration()};
  auto band = world.ReadChunkBandForCapture(coord, token, CaptureStore.GetNeighborDrawableFn(),
                                           CaptureStore.GetNeighborDrawableCtx());
  if (!band)
    return SnapshotAcquireDeferReason::MissingCaptureBand;
  DependencyStamp deps;
  deps.content_revision = source_revision;
  deps.mesh_light_inputs = token.light_inputs;
  deps.capture_policy_generation = token.capture_policy_generation;
  if (registry != nullptr)
    deps = BuildMeshCaptureDependencyStamp(world, coord, source_revision, *registry,
                                          token.light_inputs, token.capture_policy_generation);

  auto owned = std::make_unique<UPipelineCreditGuard>(std::move(credit));
  const auto pending = PendingCaptureSet_.try_emplace(
      coord, PendingCaptureEntry{source_revision, 0, work.generation}).first;
  if (!CaptureWorker->Enqueue(std::move(*band), work, deps, std::move(owned)))
  {
    PendingCaptureSet_.erase(pending);
    return SnapshotAcquireDeferReason::AllocationRefused;
  }
  return SnapshotAcquireDeferReason::None;
}

void UChunkMeshCache::CommitCompletedCapture(
    const UBlockWorld &world, const UBlockRegistry *registry,
    UMeshCaptureWorker::CompletedCapture &done)
{
  const glm::ivec3 coord = done.token.coord;
  const auto pending = PendingCaptureSet_.find(coord);
  if (pending == PendingCaptureSet_.end() || pending->second.capture_id != done.token.generation)
    return;
  const bool current = done.world_epoch == CaptureStore.WorldEpoch() &&
      done.token.chunk_incarnation != 0 &&
      done.token.chunk_incarnation == ChunkIncarnationAt(world, coord) &&
      done.source_revision == pending->second.source_revision &&
      done.source_revision == MeshRevisions.Current(coord) &&
      done.snapshot.InputsStillValid(world) &&
      (registry == nullptr || CaptureDependencyStillValid(
          done.deps, BuildMeshCaptureDependencyStamp(world, coord, done.source_revision, *registry,
              CaptureStore.LightInputsPolicy(), CaptureStore.CapturePolicyGeneration())));
  if (!current)
  {
    PendingCaptureSet_.erase(pending);
    return;
  }

  const auto [ready, inserted] = PendingCaptureReady_.try_emplace(coord, done.source_revision);
  try
  {
    if (!CaptureStore.TryCommitRetaining(coord, done.source_revision, done.world_epoch,
                                        done.snapshot, &done.deps, done.credit))
    {
      if (inserted)
        PendingCaptureReady_.erase(ready);
      PendingCaptureSet_.erase(pending);
      return;
    }
  }
  catch (const std::bad_alloc &)
  {
    if (inserted)
      PendingCaptureReady_.erase(ready);
    throw;
  }
  ready->second = done.source_revision;
  PendingCaptureSet_.erase(pending);
  ++LastMeshScheduleRetryAfterCaptureN_;
}

bool UChunkMeshCache::CaptureAndCommitOnMain(
    const UBlockWorld &world, const UBlockRegistry *registry, glm::ivec3 coord,
    uint64_t source_revision, SnapshotAcquireDeferReason *defer_reason)
{
  if (defer_reason)
  {
    *defer_reason = SnapshotAcquireDeferReason::None;
  }
  const auto deferred = [&](SnapshotAcquireDeferReason reason)
  {
    if (defer_reason)
    {
      *defer_reason = reason;
    }
    return false;
  };
  // Q7: same reserve-before-allocate as CaptureAndStore — never allocate band
  // when snapshot credits are exhausted.
  if (!CaptureStore.TryAcquireSnapshotCredit())
  {
    return deferred(SnapshotAcquireDeferReason::PipelineBytes);
  }
  UPipelineCreditGuard credit(PipelineCreditKind::Snapshot,
                              kEstimatedChunkSnapshotBytes, true);

  WorkToken work_token = MakeCaptureWorkToken(coord);
  work_token.chunk_incarnation = ChunkIncarnationAt(world, coord);
  const MeshCaptureToken token{
      work_token.world_epoch, source_revision, work_token.generation,
      CaptureStore.LightInputsPolicy(), CaptureStore.CapturePolicyGeneration()};
  const auto band_read_t0 = std::chrono::steady_clock::now();
  auto band = world.ReadChunkBandForCapture(
      coord, token, CaptureStore.GetNeighborDrawableFn(),
      CaptureStore.GetNeighborDrawableCtx());
  LogSlowMeshCaptureStage("read_chunk_band", coord, band_read_t0);
  if (!band)
  {
    return deferred(SnapshotAcquireDeferReason::MissingCaptureBand);
  }
  DependencyStamp deps;
  deps.mesh_light_inputs = CaptureStore.LightInputsPolicy();
  deps.capture_policy_generation = CaptureStore.CapturePolicyGeneration();
  deps.content_revision = source_revision;
  if (registry != nullptr)
  {
    const auto dependency_check_t0 = std::chrono::steady_clock::now();
    deps = BuildMeshCaptureDependencyStamp(
        world, coord, source_revision, *registry,
        CaptureStore.LightInputsPolicy(),
        CaptureStore.CapturePolicyGeneration());
    const DependencyStamp current = BuildMeshCaptureDependencyStamp(
        world, coord, source_revision, *registry,
        CaptureStore.LightInputsPolicy(),
        CaptureStore.CapturePolicyGeneration());
    if (!CaptureDependencyStillValid(deps, current))
    {
      if (!HasDrawableGreedyMesh(coord) && !Dirty.Contains(coord))
      {
        Dirty.MarkDirtyPriority(coord);
      }
      LogSlowMeshCaptureStage("dependency_stamp_validation", coord,
                              dependency_check_t0);
      return deferred(SnapshotAcquireDeferReason::DependencyChanged);
    }
    LogSlowMeshCaptureStage("dependency_stamp_validation", coord,
                            dependency_check_t0);
  }
  // Audit R12: move credit into Store entry (lifetime until eviction).
  auto owned = std::make_unique<UPipelineCreditGuard>(std::move(credit));
  const auto store_commit_t0 = std::chrono::steady_clock::now();
  if (!CaptureStore.TryCommit(coord, source_revision, work_token.world_epoch,
                              std::move(*band), &deps, std::move(owned)))
  {
    LogSlowMeshCaptureStage("store_commit", coord, store_commit_t0);
    return deferred(SnapshotAcquireDeferReason::StoreCommitRejected);
  }
  LogSlowMeshCaptureStage("store_commit", coord, store_commit_t0);
  return true;
}

void UChunkMeshCache::DrainCaptureWorkerCommits(const UBlockWorld &world,
                                                const UBlockRegistry *registry,
                                                int max_per_frame)
{
  if (!CaptureWorker || !WorkerCaptureEnabled_)
  {
    return;
  }
  if (max_per_frame <= 0)
  {
    return;
  }
  // Q8: soft shared deadline — capture commit is not FirstMesh floor work.
  if (UFrameDeadline::ShouldDeferProducer(/*critical_progress=*/false))
  {
    return;
  }
  try
  {
    CaptureWorker->ConsumeCompleted(max_per_frame, [&](auto &done) {
      CommitCompletedCapture(world, registry, done);
    });
  }
  catch (const std::bad_alloc &)
  {
    // The worker retains the packet and its byte reservation for the next drain.
  }
  LastMeshWorkerInflightN_ = CaptureWorker->GetInFlightCount();
  LastMeshPendingCaptureReadyN_ = static_cast<int>(PendingCaptureReady_.size());
}

bool UChunkMeshCache::IsWorkerCaptureSaturated() const
{
  if (!CaptureWorker || !WorkerCaptureEnabled_)
  {
    return false;
  }
  return CaptureWorker->GetInFlightCount() >= kWorkerInflightCap ||
         PendingCaptureSet_.size() + PendingCaptureReady_.size() >=
             (kMaxPendingCaptureSet * 3) / 4;
}

int UChunkMeshCache::GetPendingCaptureCount() const
{
  return static_cast<int>(PendingCaptureSet_.size());
}

bool UChunkMeshCache::HasPendingCaptureWork(glm::ivec3 chunk_coord) const
{
  return PendingCaptureSet_.count(chunk_coord) > 0 ||
         PendingCaptureReady_.count(chunk_coord) > 0;
}

void UChunkMeshCache::AgePendingCaptureEntries()
{
  LastMeshPendingCaptureStaleN_ = 0;
  LastMeshPendingCaptureMaxAge_ = 0;
  for (auto it = PendingCaptureSet_.begin(); it != PendingCaptureSet_.end();)
  {
    ++it->second.age_frames;
    LastMeshPendingCaptureMaxAge_ =
        std::max(LastMeshPendingCaptureMaxAge_, it->second.age_frames);
    int horiz = 999;
    if (MeshFocusValid)
    {
      horiz = std::max(std::abs(it->first.x - MeshFocusGroundChunk.x),
                       std::abs(it->first.z - MeshFocusGroundChunk.z));
    }
    if (it->second.age_frames > kPendingCaptureStaleFrames &&
        horiz > MeshFocusRadiusChunks + 2)
    {
      if (CaptureWorker)
        CaptureWorker->CancelCoord(it->first);
      PendingCaptureReady_.erase(it->first);
      ++LastMeshPendingCaptureStaleN_;
      it = PendingCaptureSet_.erase(it);
    }
    else
    {
      ++it;
    }
  }
  LastMeshPendingCaptureReadyN_ = static_cast<int>(PendingCaptureReady_.size());
}

uint8_t
UChunkMeshCache::ComputeNeighborShellFaceMask(glm::ivec3 coord,
                                              glm::ivec3 neighbor_coord) const
{
  const glm::ivec3 delta = neighbor_coord - coord;
  if (delta.y != 0)
  {
    return 0;
  }
  if (delta.x == 1 && delta.z == 0)
  {
    return 1u << 1;
  }
  if (delta.x == -1 && delta.z == 0)
  {
    return 1u << 0;
  }
  if (delta.z == 1 && delta.x == 0)
  {
    return 1u << 5;
  }
  if (delta.z == -1 && delta.x == 0)
  {
    return 1u << 4;
  }
  return 0;
}

UChunkMeshCache::SnapshotAcquireResult
UChunkMeshCache::TryAcquireSnapshotForSchedule(const UBlockWorld &world,
                                               UBlockRegistry &registry,
                                               glm::ivec3 coord,
                                               uint64_t source_revision)
try
{
  SnapshotAcquireResult out;
  const auto store_lookup_t0 = std::chrono::steady_clock::now();
  auto cached = CaptureStore.TryGet(world, coord, source_revision);
  LogSlowMeshCaptureStage("store_lookup", coord, store_lookup_t0);
  if (cached)
  {
    ++LastMeshCaptureStoreHitN;
    if (!Dirty.IsFirstMesh(coord) && HasDrawableGreedyMesh(coord))
    {
      uint8_t face_mask = 0;
      for (const glm::ivec3 &dirty_coord : Dirty.Pending())
      {
        if (dirty_coord == coord)
        {
          continue;
        }
        face_mask |= ComputeNeighborShellFaceMask(coord, dirty_coord);
      }
      if (face_mask != 0)
      {
        if (auto refreshed = CaptureStore.RefreshIncrementalShell(
                world, coord, source_revision, face_mask))
        {
          if (!refreshed->inputStampsValid)
          {
            out.kind = SnapshotAcquireKind::Deferred;
            out.deferReason = SnapshotAcquireDeferReason::DependencyChanged;
            return out;
          }
          // A29 U3: shell residual publish shares ArtifactManifest gate.
          {
            const PublicationValidation xv = ValidateCrossOrShellPublication(
                refreshed->sourceRevision,
                refreshed->inputStampsValid ? refreshed->sourceRevision : 0ull,
                refreshed->inputStampsValid, source_revision,
                refreshed->inputStampsValid ? refreshed->sourceRevision : 0ull);
            if (xv != PublicationValidation::Ok)
            {
              out.kind = SnapshotAcquireKind::Deferred;
              out.deferReason = SnapshotAcquireDeferReason::PublicationRejected;
              return out;
            }
          }
          out.kind = SnapshotAcquireKind::Ready;
          out.snapshot = std::move(*refreshed);
          return out;
        }
        out.deferReason = SnapshotAcquireDeferReason::DependencyChanged;
        return out;
      }
    }
    out.kind = SnapshotAcquireKind::Ready;
    out.snapshot = std::move(*cached);
    return out;
  }
  if (WorkerCaptureEnabled_)
  {
    if (PendingCaptureSet_.count(coord))
    {
      DrainCaptureWorkerCommits(world, &registry);
      if (auto hit = CaptureStore.TryGet(world, coord, source_revision))
      {
        ++LastMeshCaptureStoreHitN;
        out.kind = SnapshotAcquireKind::Ready;
        out.snapshot = std::move(*hit);
        PendingCaptureReady_.erase(coord);
        return out;
      }
      if (PendingCaptureSet_.count(coord))
      {
        out.kind = SnapshotAcquireKind::PendingCapture;
        return out;
      }
    }
    // A ready marker may have outlived its store entry or source revision.
    PendingCaptureReady_.erase(coord);
    const auto reason = SubmitWorkerCapture(world, &registry, coord, source_revision);
    if (reason == SnapshotAcquireDeferReason::None)
      out.kind = SnapshotAcquireKind::PendingCapture;
    else
      out.deferReason = reason;
    return out;
  }
  // A42b: LightRepair remesh has an independent reserve; a focus FirstMesh miss
  // may also own one reserved count slot for this scheduling tick.
  // SoftDeferAllowsLightRepairRemesh: drawable + LightRepair / FD / StaleVL.
  const bool light_repair_remesh = SoftDeferAllowsLightRepairRemesh(
      /*soft_defer_active=*/true, HasDrawableGreedyMesh(coord),
      (Dirty.IsPriorityRemesh(coord) ||
       (IsLightRepairRemesh && IsLightRepairRemesh(coord)))
          ? VisualObligation::LightRepair
          : VisualObligation::None,
      ChunkHasFullyDarkFace(coord), ChunkHasStaleDarkFaces(coord, world));
  if (Dirty.IsFirstMesh(coord) && FirstMeshCaptureReserveLeft > 0)
  {
    --FirstMeshCaptureReserveLeft;
  }
  else if (CaptureRefreshBudgetLeft > 0)
  {
    --CaptureRefreshBudgetLeft;
  }
  else if (light_repair_remesh && LightRepairCaptureReserveLeft > 0)
  {
    --LightRepairCaptureReserveLeft;
  }
  else
  {
    out.kind = SnapshotAcquireKind::Deferred;
    out.deferReason = SnapshotAcquireDeferReason::RefreshCountBudget;
    return out;
  }
  SnapshotAcquireDeferReason defer_reason = SnapshotAcquireDeferReason::None;
  const auto main_capture_t0 = std::chrono::steady_clock::now();
  if (CaptureAndCommitOnMain(world, &registry, coord, source_revision,
                             &defer_reason))
  {
    LogSlowMeshCaptureStage("main_capture_total", coord, main_capture_t0);
    const auto committed_lookup_t0 = std::chrono::steady_clock::now();
    auto committed = CaptureStore.TryGet(world, coord, source_revision);
    LogSlowMeshCaptureStage("committed_store_lookup", coord,
                            committed_lookup_t0);
    if (committed)
    {
      out.kind = SnapshotAcquireKind::Ready;
      out.snapshot = std::move(*committed);
      return out;
    }
    defer_reason = SnapshotAcquireDeferReason::DependencyChanged;
  }
  else
  {
    LogSlowMeshCaptureStage("main_capture_total", coord, main_capture_t0);
  }
  out.kind = SnapshotAcquireKind::Deferred;
  out.deferReason = defer_reason;
  return out;
}
catch (const std::bad_alloc &)
{
  // The scheduler still owns the request. The temporary capture credit
  // unwinds with the attempted snapshot, and a later tick can retry.
  return {SnapshotAcquireKind::Deferred, SnapshotAcquireDeferReason::AllocationRefused, {}};
}

int UChunkMeshCache::ComputeCaptureRetryBudget(int max_schedule_per_frame,
                                               int scheduled_ok) const
{
  const int ready_n = static_cast<int>(PendingCaptureReady_.size());
  if (ready_n <= 0)
  {
    return 0;
  }
  const int deficit = std::max(0, ready_n - std::max(0, scheduled_ok));
  const int budget = std::max(max_schedule_per_frame, deficit);
  return std::min(ready_n, budget);
}

bool UChunkMeshCache::ShouldDeferNewCaptureEnqueue(int first_mesh_cap) const
{
  if (first_mesh_cap <= 0)
  {
    return false;
  }
  return static_cast<int>(PendingCaptureReady_.size()) > first_mesh_cap;
}

int UChunkMeshCache::RetryPendingCaptures(UBlockWorld &world,
                                          UBlockRegistry &registry,
                                          int max_per_frame, int &scheduled)
{
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return 0;
  }
  DrainCaptureWorkerCommits(world, &registry);
  if (PendingCaptureReady_.empty() || max_per_frame <= 0)
  {
    return 0;
  }
  std::vector<std::pair<glm::ivec3, uint64_t>> pending;
  try
  {
    pending.reserve(PendingCaptureReady_.size());
    for (const auto &entry : PendingCaptureReady_)
      pending.emplace_back(entry.first, entry.second);
  }
  catch (const std::bad_alloc &)
  {
    return 0;
  }
  if (MeshFocusValid)
  {
    std::sort(pending.begin(), pending.end(),
              [this](const auto &a, const auto &b)
              {
                const int ha =
                    MeshScheduleBudget::Horizontal(a.first, MeshFocusGroundChunk);
                const int hb =
                    MeshScheduleBudget::Horizontal(b.first, MeshFocusGroundChunk);
                return ha < hb;
              });
  }
  int retried = 0;
  for (const auto &[coord, capture_revision] : pending)
  {
    if (retried >= max_per_frame)
    {
      break;
    }
    if (AsyncBuilder->IsInFlight(coord) || ScheduledThisFrame_.count(coord) > 0)
    {
      continue;
    }
    std::optional<ChunkMeshSnapshot> hit;
    try
    {
      hit = CaptureStore.TryGet(world, coord, capture_revision);
      if (!hit || (!Dirty.Contains(coord) && HasDrawableGreedyMesh(coord)))
      {
        PendingCaptureReady_.erase(coord);
        continue;
      }
      if (!Dirty.Contains(coord))
        Dirty.MarkDirtyPriority(coord);
    }
    catch (const std::bad_alloc &)
    {
      // The ready entry remains available to the next scheduling tick.
      break;
    }
    const auto snap_t0 = std::chrono::high_resolution_clock::now();
    ChunkMeshSnapshot snapshot = std::move(*hit);
    LastMeshSnapshotMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - snap_t0)
            .count();
    const bool force_cpu = CpuMeshRecovery.count(snapshot.coord) != 0;
    if (TryScheduleCpuMesh(std::move(snapshot), registry, force_cpu) != MeshEnqueueResult::Accepted)
    {
      continue; // Keep Dirty and PendingCaptureReady for retry.
    }
    Dirty.Erase(coord);
    PendingCaptureReady_.erase(coord);
    ++scheduled;
    ++retried;
  }
  LastMeshPendingCaptureReadyN_ = static_cast<int>(PendingCaptureReady_.size());
  return retried;
}

MeshEnqueueResult UChunkMeshCache::TryScheduleCpuMesh(
    ChunkMeshSnapshot &&snapshot, UBlockRegistry &registry, bool force_cpu)
{
  const auto coord = snapshot.coord;
  const auto revision = snapshot.sourceRevision;
  bool new_active = false;
  bool new_scheduled = false;
  bool new_watch = false;
  auto result = MeshEnqueueResult::AllocationRejected;
  try
  {
    const auto active = ActiveMeshSourceRevision.try_emplace(coord, revision);
    new_active = active.second;
    new_scheduled = ScheduledThisFrame_.insert(coord).second;
    auto watch = FmDirtyGpuWatchAge_.end();
    if (Dirty.IsFirstMesh(coord))
    {
      const auto entry = FmDirtyGpuWatchAge_.try_emplace(coord, 0);
      watch = entry.first;
      new_watch = entry.second;
    }
    result = AsyncBuilder->EnqueueDetailed(std::move(snapshot), registry, force_cpu);
    if (result == MeshEnqueueResult::Accepted)
    {
      active.first->second = revision;
      if (watch != FmDirtyGpuWatchAge_.end())
        watch->second = 0;
      ObserveAdmittedMeshSnapshotStorage();
      return result;
    }
  }
  catch (const std::bad_alloc &)
  {
    // The caller still owns Dirty and the cached capture.
  }
  if (new_watch)
    FmDirtyGpuWatchAge_.erase(coord);
  if (new_scheduled)
    ScheduledThisFrame_.erase(coord);
  if (new_active)
    ActiveMeshSourceRevision.erase(coord);
  return result;
}

void UChunkMeshCache::ObserveAdmittedMeshSnapshotStorage() noexcept
{
  constexpr unsigned max_samples = 8;
  static const bool enabled = IsEnvironmentFlagEnabledUncached("CUBATARIUM_WORLD_MEMORY_PHASES");
  if (!enabled || MeshTaskStorageSamples == max_samples || !MeshFocusFrameEpoch ||
      MeshFocusFrameEpoch == LastMeshTaskStorageSampleFrame || !CaptureStore.Size())
    return;
  try
  {
    // The owner thread keeps the cache stable while the task resource is sampled.
    const auto tasks = AsyncBuilder->InspectTaskStorage();
    if (!tasks.live_allocations)
      return;
    const auto cache = CaptureStore.InspectStorage();
    if (!cache.backing.supported || cache.backing.overflow)
      return;
    const auto slot_limit = UPipelineAdmission::Get().ReadReservations().work_slot_limit;
    std::ostringstream out;
    out << "{\"schema\":\"mesh-task-snapshot-storage.v1\""
        << ",\"frame_epoch\":" << MeshFocusFrameEpoch
        << ",\"capture_world_epoch\":" << CaptureStore.WorldEpoch()
        << ",\"snapshot_bytes\":" << sizeof(ChunkMeshSnapshot)
        << ",\"work_slot_limit\":" << slot_limit
        << ",\"task_count\":" << tasks.live_allocations
        << ",\"task_requested_bytes\":" << tasks.live_bytes
        << ",\"capture_cache_entries\":" << cache.entries
        << ",\"capture_cache_credits\":" << cache.credits
        << ",\"capture_cache_requested_bytes\":" << cache.backing.requested << "}";
    CubatariumLogInfo("MeshTaskSnapshotStorage", out.str());
    LastMeshTaskStorageSampleFrame = MeshFocusFrameEpoch;
    ++MeshTaskStorageSamples;
  }
  catch (const std::exception &)
  {
    // A diagnostic failure leaves the already admitted task and its source intact.
  }
}

void UChunkMeshCache::AgeFmDirtyGpuWatchFrames()
{
  constexpr int kOrphanRequeueAge = 16;
  for (auto it = FmDirtyGpuWatchAge_.begin(); it != FmDirtyGpuWatchAge_.end();)
  {
    ++it->second;
    const glm::ivec3 coord = it->first;
    if (it->second > kFmDirtyGpuWatchMaxAgeFrames)
    {
      ++FmDirtyGpuWatchTimeoutDelta_;
      it = FmDirtyGpuWatchAge_.erase(it);
      continue;
    }
    // R4.5.2: orphan watch with no pipeline owner — requeue Dirty, clear stall.
    if (it->second >= kOrphanRequeueAge && !IsPendingGpuApply(coord) &&
        !IsPendingGpuQueued(coord) &&
        !(AsyncBuilder && AsyncBuilder->IsInFlight(coord)) &&
        !Dirty.Contains(coord) && !HasDrawableGreedyMesh(coord))
    {
      MarkDirtyPriority(coord);
      it = FmDirtyGpuWatchAge_.erase(it);
      continue;
    }
    ++it;
  }
}

int UChunkMeshCache::GetFmDirtyGpuWatchMaxAge() const
{
  int max_age = 0;
  for (const auto &kv : FmDirtyGpuWatchAge_)
  {
    max_age = std::max(max_age, kv.second);
  }
  return max_age;
}

void UChunkMeshCache::SetWitnessSwapGrace(glm::ivec2 prior_xz, int frames)
{
  if (frames <= 0)
  {
    return;
  }
  WitnessSwapGrace_.prior_xz = prior_xz;
  WitnessSwapGrace_.frames_left = frames;
}

void UChunkMeshCache::TickWitnessSwapGrace()
{
  if (WitnessSwapGrace_.frames_left > 0)
  {
    --WitnessSwapGrace_.frames_left;
  }
}

bool UChunkMeshCache::HasWitnessSwapGraceAt(glm::ivec2 coord_xz) const
{
  return cutum::IsWitnessSwapGraceActive(WitnessSwapGrace_, coord_xz);
}

int UChunkMeshCache::CountProvisionalLightPreviewsNear(
    glm::ivec3 focus_chunk, int radius_chunks, int min_cy, int max_cy,
    const std::function<bool(glm::ivec3)> &is_dynamic_preview,
    std::size_t *out_scanned_entries) const
{
  if (out_scanned_entries)
  {
    *out_scanned_entries = 0;
  }
  if (radius_chunks < 0 || max_cy < min_cy)
  {
    return 0;
  }
  int count = 0;
  for (const auto &[coord, mesh] : GreedyCache)
  {
    if (out_scanned_entries)
    {
      ++*out_scanned_entries;
    }
    if (coord.y < min_cy || coord.y > max_cy)
    {
      continue;
    }
    const int horiz = std::max(std::abs(coord.x - focus_chunk.x),
                               std::abs(coord.z - focus_chunk.z));
    if (horiz <= radius_chunks && HasDrawableGreedyMesh(coord))
    {
      if (mesh.ProvisionalLightPreview ||
          (is_dynamic_preview && is_dynamic_preview(coord)))
      {
        ++count;
      }
    }
  }
  return count;
}

bool UChunkMeshCache::TryConsumeFmDirtyGpuWatch(glm::ivec3 coord)
{
  if (FmDirtyGpuWatchAge_.erase(coord) > 0)
  {
    ++FmDirtyToGpuFinishMatchN_;
    return true;
  }
  return false;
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

bool UChunkMeshCache::NeedsPhysicalFieldInputColumn(glm::ivec3 column) const
{
  if (column.y != 0 ||
      CaptureStore.LightInputsPolicy() != MeshLightInputs::PhysicalField)
    return false;
  for (const auto &[coord, pending] : GeometryAwaitingLight_)
  {
    const auto &result = pending.result;
    const auto active = ActiveMeshSourceRevision.find(coord);
    if (std::max(std::abs(coord.x - column.x), std::abs(coord.z - column.z)) <=
            1 &&
        !HasDrawableGreedyMesh(coord) &&
        CaptureStore.MatchesCaptureOwner(result.sourceWorldEpoch,
                                         result.sourceCaptureGeneration,
                                         result.lightInputs) &&
        result.sourceRevision == MeshRevisions.Current(coord) &&
        active != ActiveMeshSourceRevision.end() &&
        active->second == result.sourceRevision)
      return true;
  }
  return false;
}

bool UChunkMeshCache::ConfigureCapturePolicy(const UBlockWorld &world)
{
  if (PendingKeepDirtyCancellation_)
  {
    if (!TryCancelMeshWorkKeepingDirty(*PendingKeepDirtyCancellation_, &world))
      return false;
    PendingKeepDirtyCancellation_.reset();
  }
  const auto policy = Render.GreedyMeshing && PrepareRenderLight &&
                              Render.Lighting == LightingMode::Full &&
                              world.GetLightingConfigurationIdentity() !=
                                  static_cast<uint64_t>(LightingMode::Flat)
                          ? MeshLightInputs::PhysicalField
                          : MeshLightInputs::Baked;
  return TryRetireMeshWorkForSettings(
      &world, CaptureStore.LightInputsPolicy() != policy ? std::optional<MeshLightInputs>(policy)
                                                        : std::nullopt);
}

bool UChunkMeshCache::TryRetireMeshWorkForSettings(
    const UBlockWorld *world, std::optional<MeshLightInputs> new_policy)
{
  const bool capture_policy_changed = new_policy.has_value();
  const bool reset_mesh_work = capture_policy_changed || CpuSettingsRetirementPending_;
  if (!reset_mesh_work && !PackedSettingsRetirementPending_)
    return true;
  if (MeshDeliveryIsApplying())
    return false;

  // Preserve the original lanes, age and deferred priority hints if preparing
  // any replacement fails. Make a staging copy only if a lane must change.
  auto *settings = DirtySettingsDomain::observer;
  if (settings)
    settings->Begin(Dirty, {ActiveMeshSourceRevision.size(), PendingCaptureSet_.size(),
        PendingCaptureReady_.size(), GeometryAwaitingLight_.size(), ReturnedMeshResults_.size(),
        size_t(bool(SynchronousMeshDelivery_)), PendingGpuApplies.size(), size_t(HasGpuDeliveryOwner()),
        GpuExtractInFlight.size(), RemeshAfterApply.size(), SoftDeferHeld.size(),
        capture_policy_changed ? GreedyCache.size() : 0,
        capture_policy_changed ? PublishedLightRefreshPending_.size() : 0});
  std::optional<UChunkDirtySet> replacement;
  const auto stage_retry = [&](glm::ivec3 coord)
  {
    if (world && !world->GetChunkManager().HasChunk(coord))
      return;
    const bool first_mesh = !HasDrawableGreedyMesh(coord);
    const auto &staged = replacement ? *replacement : Dirty;
    if (first_mesh ? staged.IsFirstMesh(coord) : staged.Contains(coord))
      return;
    if (!replacement)
      replacement.emplace(Dirty);
    if (first_mesh)
      replacement->MarkDirtyPriority(coord);
    else
      replacement->MarkDirty(coord);
    if (settings) settings->Check(*replacement, true);
  };
  const auto has_other_mesh_owner = [&](glm::ivec3 coord, uint64_t revision)
  {
    const auto active = ActiveMeshSourceRevision.find(coord);
    const auto awaiting = GeometryAwaitingLight_.find(coord);
    return (active != ActiveMeshSourceRevision.end() && active->second != revision) ||
           (awaiting != GeometryAwaitingLight_.end() && !awaiting->second.gpu) ||
           (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord) ||
           (AsyncBuilder && AsyncBuilder->OwnsJobOrRetry(coord)) ||
           std::any_of(ReturnedMeshResults_.begin(), ReturnedMeshResults_.end(),
                       [&](const auto &result) { return result.coord == coord; });
  };
  const auto visit_packed_sources = [&](const auto &visit)
  {
    if (HasGpuDeliveryOwner())
      visit(GpuDelivery_->pending.coord, GpuDelivery_->pending.sourceRevision);
    for (const auto &pending : PendingGpuApplies)
      visit(pending.coord, pending.sourceRevision);
    for (const auto &[coord, owner] : GeometryAwaitingLight_)
      if (owner.gpu)
        visit(coord, owner.result.sourceRevision);
  };
  try
  {
    if (reset_mesh_work)
    {
      if (capture_policy_changed)
      {
        for (const auto &[coord, mesh] : GreedyCache)
          stage_retry(coord);
        for (const auto &[coord, state] : PublishedLightRefreshPending_)
          stage_retry(coord);
      }
      for (const auto &[coord, revision] : ActiveMeshSourceRevision)
        stage_retry(coord);
      for (const auto &[coord, state] : PendingCaptureSet_)
        stage_retry(coord);
      for (const auto &[coord, state] : PendingCaptureReady_)
        stage_retry(coord);
      for (const auto &[coord, state] : GeometryAwaitingLight_)
        stage_retry(coord);
      for (const auto &result : ReturnedMeshResults_)
        stage_retry(result.coord);
      if (SynchronousMeshDelivery_)
        stage_retry(SynchronousMeshDelivery_->coord);
      if (HasGpuDeliveryOwner())
        stage_retry(GpuDelivery_->pending.coord);
      for (const auto &pending : PendingGpuApplies)
        stage_retry(pending.coord);
      for (const auto &coord : GpuExtractInFlight)
        stage_retry(coord);
      for (const auto &[coord, link] : RemeshAfterApply)
        stage_retry(coord);
      for (const auto &coord : SoftDeferHeld)
        stage_retry(coord);

      // The builder reserves its completed drain before changing submission
      // ownership. Workers cannot publish into the cancelled epoch afterward.
      if (AsyncBuilder)
        AsyncBuilder->CancelPending();
    }
    else
    {
      visit_packed_sources([&](glm::ivec3 coord, uint64_t revision)
      {
        if (!has_other_mesh_owner(coord, revision))
          stage_retry(coord);
      });
    }
  }
  catch (const std::bad_alloc &)
  {
    if (settings)
    {
      settings->refused = true;
      if (replacement) settings->Check(*replacement, true);
      settings->Check(Dirty, false);
    }
    return false;
  }
  static_assert(std::is_nothrow_move_assignable_v<UChunkDirtySet>);
  if (replacement)
    Dirty = std::move(*replacement);
  if (settings)
  {
    settings->committed = true;
    settings->Check(Dirty, false);
  }
  if (!reset_mesh_work)
  {
    visit_packed_sources([&](glm::ivec3 coord, uint64_t revision)
    {
      if (has_other_mesh_owner(coord, revision))
        return;
      ActiveMeshSourceRevision.erase(coord);
      RemeshAfterApply.erase(coord);
      ScheduledThisFrame_.erase(coord);
      CaptureStore.Invalidate(coord);
    });
    for (auto it = GeometryAwaitingLight_.begin(); it != GeometryAwaitingLight_.end();)
    {
      const auto current = it++;
      if (current->second.gpu)
        DropGeometryAwaitingLight(current->first, JobTerminalReason::SubmissionEpochChanged);
    }
    CancelPendingGpuOutsideLease(glm::ivec3(0), -1);
    GpuExtractInFlight.clear();
    PackedSettingsRetirementPending_ = false;
    return true;
  }
  if (capture_policy_changed)
    CaptureStore.SetLightInputsPolicy(*new_policy);
  RetireCaptureRequests({glm::ivec3(0), -1});
  ClearReturnedMeshResults(JobTerminalReason::SubmissionEpochChanged);
  ClearGeometryAwaitingLight(JobTerminalReason::SubmissionEpochChanged);
  if (HasGpuDeliveryOwner())
    DropGpuDelivery(GpuDelivery_->pending.coord);
  for (auto &pending : PendingGpuApplies)
    ReleasePendingGpuTicket(pending);
  PendingGpuApplies.clear();
  TouchPendingGpuIndex();
  GpuExtractInFlight.clear();
  ActiveMeshSourceRevision.clear();
  RemeshAfterApply.clear();
  SoftDeferHeld.clear();
  SoftDeferHeldAge.clear();
  CpuSettingsRetirementPending_ = false;
  PackedSettingsRetirementPending_ = false;
  return true;
}

bool UChunkMeshCache::ShouldDeferBakedMeshUntilLit(glm::ivec3 coord) const
{
  // Physical geometry has no sampled-light inputs. Its separate publication
  // owner still requires the current calculated field before any surface draw.
  return CaptureStore.LightInputsPolicy() == MeshLightInputs::Baked &&
         DeferMeshUntilLit && DeferMeshUntilLit(coord);
}

bool UChunkMeshCache::MeshCaptureOwnerStillCurrent(const UBlockWorld &world,
                                                   uint64_t world_epoch,
                                                   uint64_t generation,
                                                   MeshLightInputs policy) const
{
  return CaptureStore.MatchesCaptureOwner(world_epoch, generation, policy) &&
         (policy != MeshLightInputs::PhysicalField ||
          (PrepareRenderLight && Render.Lighting == LightingMode::Full &&
           world.GetLightingConfigurationIdentity() !=
               static_cast<uint64_t>(LightingMode::Flat)));
}

bool UChunkMeshCache::IsCurrentPhysicalGeometry(
    const UBlockWorld &world, const UBlockRegistry &registry,
    const MeshBuildResult &result) const
{
  const auto current_catalog = registry.GetDefinitionsCatalogSnapshot();
  const bool catalog_current = result.lightInputs == MeshLightInputs::PhysicalField
      ? SameGeometryCatalog(result.InputCatalog, current_catalog)
      : result.InputCatalog == current_catalog;
  return PrepareRenderLight && Render.Lighting == LightingMode::Full &&
         world.GetLightingConfigurationIdentity() !=
             static_cast<uint64_t>(LightingMode::Flat) &&
         MeshCaptureOwnerStillCurrent(world, result.sourceWorldEpoch,
                                      result.sourceCaptureGeneration,
                                      result.lightInputs) &&
         result.InputStampsValid && result.GeometryInputs.valid &&
         (!result.BoundaryOverlay.active ||
          result.BoundaryOverlay.missingNeighborFaces == 0) &&
         result.InputCatalog == result.GeometryInputs.catalog && catalog_current &&
         GeometryMatchesSourceStamps(&result.InputStamps,
                                     result.GeometryInputs) &&
         result.GeometryInputs.Matches(world.CaptureGeometryRenderInputs(
             result.coord, current_catalog));
}

namespace
{
struct MeshPublicationLightStorage
{
  const std::unordered_set<const SectionLightVolume *> &world_volumes;
  std::unordered_set<const SectionLightVolume *> seen;
  StlSourceStorage outside_world;
  size_t references{}, shared_with_world{};

  void LightSnapshot(const SectionRenderLightSnapshot &snapshot)
  {
    const auto *volume = snapshot.Volume().get();
    if (!volume)
      return;
    ++references;
    if (!seen.insert(volume).second)
      return;
    if (world_volumes.count(volume))
      ++shared_with_world;
    else
      outside_world.SharedObject<SectionLightVolume>();
  }
  void Binding(const std::shared_ptr<SectionRenderLightBinding> &binding)
  {
    if (binding)
      LightSnapshot(binding->LightSnapshot());
  }
  void MeshSnapshot(const ChunkMeshSnapshot &snapshot)
  {
    if (snapshot.renderLight)
      LightSnapshot(*snapshot.renderLight);
  }
  void MeshResult(const MeshBuildResult &result)
  {
    if (result.RenderLight)
      LightSnapshot(*result.RenderLight);
    if (result.PendingSnapshot)
      MeshSnapshot(*result.PendingSnapshot);
    for (const auto &batch : result.batches)
      DrawBatch(batch);
  }
  template<class Batch> void DrawBatch(const Batch &batch)
  {
    Binding(batch.renderLightBinding);
  }
  void CrossBatch(const CrossInstanceBatch &batch)
  {
    for (const auto &range : batch.lightRanges)
      Binding(range.binding);
  }
  void Geometry(const SectionGeometryRenderInputs &) {}
  void BlockCatalog(const std::shared_ptr<const BlockDefinitionCatalog> &) {}
  void NoSurface(const std::shared_ptr<const SectionNoSurfaceProof> &) {}
};
} // namespace

NameStorageEnvelope UChunkMeshCache::InspectPackedPendingBacking(
    const PendingGpuApply &pending, packed_host_phase::PacketChildren *children) noexcept
{
  StlSourceStorage backing;
  backing.Hash(pending.crossCenters);
  for (const auto &entry : pending.crossCenters)
    backing.VectorBacking(entry.second);
  const auto cross_bytes = backing.bytes.requested;
  backing.VectorBacking(pending.ticket.blockPalette);
  const size_t result_credit_bytes = pending.resultCredit ? sizeof(UPipelineCreditGuard) : 0;
  const size_t gpu_credit_bytes = pending.gpuCredit ? sizeof(UPipelineCreditGuard) : 0;
  backing.Add(result_credit_bytes);
  backing.Add(gpu_credit_bytes);
  if (children)
  {
    children->bytes = backing.bytes.requested;
    children->cross_entries = pending.crossCenters.size();
    children->cross_bytes = cross_bytes;
    children->palette = UGpuMeshPipeline::InspectPackedHostPalette(pending.ticket);
    children->result_credit_id = reinterpret_cast<uintptr_t>(pending.resultCredit.get());
    children->gpu_credit_id = reinterpret_cast<uintptr_t>(pending.gpuCredit.get());
    children->result_credit_bytes = result_credit_bytes;
    children->gpu_credit_bytes = gpu_credit_bytes;
  }
  return backing.bytes;
}

void UChunkMeshCache::ObservePackedHostPhase(
    const PendingGpuApply &pending, const GpuStagingSlotKey &staging,
    packed_host_phase::Point point, packed_host_phase::RangeKind range_kind,
    packed_host_phase::Outcome outcome, const GpuMeshProcessResult *range,
    bool local_packet) const noexcept
{
  using namespace packed_host_phase;
  Sample sample;
  sample.point = point;
  sample.range_kind = range_kind;
  sample.outcome = outcome;
  sample.cache = reinterpret_cast<uintptr_t>(this);
  sample.pipeline = GpuPipeline->InspectPackedHostPipeline();
  sample.world_epoch = CaptureStore.WorldEpoch();
  sample.frame = MeshFocusFrameEpoch;
  sample.job = pending.stageTrace.job_id;
  sample.capture_generation = pending.snapshot.sourceCaptureGeneration;
  sample.staging_storage = reinterpret_cast<uintptr_t>(staging.StorageIdentity());
  sample.staging_index = staging.Index();
  sample.staging_generation = staging.Generation();
  sample.candidate = UGpuMeshPipeline::InspectPackedHostPalette(pending.ticket);
  const auto current = InspectPublicationBacking();
  sample.published = current.published_cpu;
  sample.awaiting = current.awaiting_cpu;
  sample.returned = current.returned_cpu;
  sample.synchronous_delivery = current.synchronous_delivery_cpu;
  sample.packed_delivery = current.packed_delivery_cpu;
  sample.gpu_pending = current.gpu_pending_host;
  sample.capture_cache = current.capture_cache.backing;
  if (point == Point::FinishBefore || point == Point::Delivery)
  {
    InspectPackedPendingBacking(pending, &sample.owner_children);
    sample.gpu_pending_count = current.gpu_pending_snapshots;
    sample.gpu_pending_queue_bytes = current.gpu_pending_queue_requested_bytes;
    if (GpuDelivery_)
    {
      sample.delivery_owner = reinterpret_cast<uintptr_t>(GpuDelivery_.get());
      if (&pending == &GpuDelivery_->pending)
        sample.delivery_children = sample.owner_children;
      else
        InspectPackedPendingBacking(GpuDelivery_->pending, &sample.delivery_children);
      StlSourceStorage delivery_range;
      delivery_range.VectorBacking(GpuDelivery_->result.blockRanges);
      sample.delivery_range_bytes = delivery_range.bytes.requested;
    }
  }
  const auto published = GreedyCache.find(pending.coord);
  if (published != GreedyCache.end())
  {
    StlSourceStorage backing;
    backing.VectorBacking(published->second.GpuBlockRanges);
    sample.published_range = backing.bytes;
    sample.published_range_id = reinterpret_cast<uintptr_t>(published->second.GpuBlockRanges.data());
  }
  if (AsyncBuilder)
  {
    const auto retry = AsyncBuilder->GetRetryStorageSnapshot();
    sample.worker = reinterpret_cast<uintptr_t>(AsyncBuilder.get());
    sample.worker_in_flight = retry.in_flight_count;
    sample.worker_completed = retry.completed_count;
    sample.worker_job_bytes = retry.jobs.live_bytes;
    sample.worker_retry_bytes = retry.discarded.live_bytes;
    StlSourceStorage slots, ready, inactive, allocator;
    allocator.SharedObject<UConcurrentAllocationCountingResource>();
    AsyncBuilder->InspectCompletedStorage(
        [&](size_t capacity) {
          slots.Buffer(capacity, sizeof(MeshBuildResult));
          sample.worker_task_bytes = AsyncBuilder->InspectTaskStorage().live_bytes;
        }, [&](const MeshBuildResult &value, bool is_ready) {
          AddMeshResultBacking(is_ready ? ready : inactive, value);
        });
    sample.worker_slots = slots.bytes;
    sample.worker_ready = ready.bytes;
    sample.worker_inactive = inactive.bytes;
    sample.worker_task_allocator = allocator.bytes;
  }
  const auto note_palette = [&](const auto &entry, PaletteOwner owner) {
    if (GpuPipeline->OwnsReadbackSlot(entry.ticket))
    {
      auto palette = UGpuMeshPipeline::InspectPackedHostPalette(entry.ticket);
      palette.owner = owner;
      sample.cache_palettes[palette.index] = palette;
    }
  };
  for (const auto &entry : PendingGpuApplies)
    note_palette(entry, PaletteOwner::Pending);
  if (GpuDelivery_)
    note_palette(GpuDelivery_->pending, PaletteOwner::Delivery);
  sample.has_local_packet = local_packet;
  if (local_packet)
  {
    sample.local_packet = InspectPackedPendingBacking(pending);
    sample.local_cross_owner = reinterpret_cast<uintptr_t>(&pending.crossCenters);
    sample.local_cross_entries = pending.crossCenters.size();
    sample.local_result_credit = reinterpret_cast<uintptr_t>(pending.resultCredit.get());
    sample.local_gpu_credit = reinterpret_cast<uintptr_t>(pending.gpuCredit.get());
    sample.local_credit_bytes = (bool(pending.resultCredit) + bool(pending.gpuCredit)) *
                               sizeof(UPipelineCreditGuard);
    sample.local_cross_bytes = sample.local_packet.requested - sample.local_credit_bytes -
                              sample.candidate.bytes;
  }
  if (range)
  {
    StlSourceStorage backing;
    backing.VectorBacking(range->blockRanges);
    sample.range = backing.bytes;
    sample.range_id = reinterpret_cast<uintptr_t>(range->blockRanges.data());
    sample.range_capacity = range->blockRanges.capacity();
  }
  Observe(Context, sample);
}

UChunkMeshCache::PublicationStorage UChunkMeshCache::InspectPublicationBacking() const
{
  PublicationStorage out;
  StlSourceStorage published, awaiting, returned, sync_delivery, gpu_delivery, gpu_pending;
  published.Hash(GreedyCache);
  published.Hash(Cache);
  for (const auto &entry : Cache)
    published.VectorBacking(entry.second);
  for (const auto &[coord, mesh] : GreedyCache)
  {
    AddMeshCpuBacking(published, mesh.batches, mesh.crossCenters);
    published.VectorBacking(mesh.GpuBlockRanges);
    const bool drawable = mesh.GpuResident || !mesh.batches.empty() ||
                          HasCrossInstances(mesh.crossCenters);
    out.published += drawable;
    if (drawable && GeometryAwaitingLight_.count(coord))
    {
      ++out.prior_with_awaiting;
      out.packed_prior_with_awaiting += mesh.GpuResident;
    }
  }
  published.VectorBacking(Instances);
  published.VectorBacking(GreedyOpaqueCutoutRefs);
  published.VectorBacking(GreedyTransparentRefs);
  for (const auto *refs : {&GpuPackedOpaqueRefs, &GpuPackedTransparentRefs})
  {
    published.VectorBacking(*refs);
    for (const auto &ref : *refs)
      published.VectorBacking(ref.blockRanges);
  }
  published.VectorBacking(CrossBatches);
  for (const auto &batch : CrossBatches)
  {
    published.VectorBacking(batch.instances);
    published.VectorBacking(batch.lightRanges);
  }

  awaiting.Hash(GeometryAwaitingLight_);
  awaiting.VectorBacking(GeometryAwaitingLightQueue_);
  out.awaiting = GeometryAwaitingLight_.size();
  for (const auto &entry : GeometryAwaitingLight_)
  {
    const auto &owner = entry.second;
    AddMeshResultBacking(awaiting, owner.result);
    if (owner.gpu)
    {
      awaiting.VectorBacking(owner.gpu->blockRanges);
      ++out.awaiting_packed_slots;
    }
  }
  out.awaiting_packed_slot_bytes = out.awaiting_packed_slots * UGpuMeshSlotAllocator::kBytesPerSlot;
  const auto add_deliveries = [&](const std::vector<MeshBuildResult> &batch) {
    returned.VectorBacking(batch);
    out.returned += batch.size();
    for (const auto &result : batch)
      AddMeshResultBacking(returned, result);
  };
  add_deliveries(ReturnedMeshResults_);
  if (ActiveMeshDelivery_)
    add_deliveries(ActiveMeshDelivery_->batch);
  if (SynchronousMeshDelivery_)
  {
    sync_delivery.Add(sizeof(MeshBuildResult));
    AddMeshResultBacking(sync_delivery, *SynchronousMeshDelivery_);
  }
  const auto add_gpu_payload = [](StlSourceStorage &storage, const PendingGpuApply &pending) {
    const auto backing = InspectPackedPendingBacking(pending);
    storage.Add(backing.requested);
    storage.bytes.supported &= backing.supported;
    storage.bytes.overflow |= backing.overflow;
  };
  // Deque blocks already hold the inline GPU snapshots.
  out.gpu_pending_snapshots = PendingGpuApplies.size();
  out.gpu_pending_queue_requested_bytes = PendingGpuMemory.GetSnapshot().live_bytes;
  gpu_pending.Add(out.gpu_pending_queue_requested_bytes);
  for (const auto &pending : PendingGpuApplies)
    add_gpu_payload(gpu_pending, pending);
  if (GpuDelivery_)
  {
    gpu_delivery.Add(sizeof(PackedGpuDelivery));
    add_gpu_payload(gpu_delivery, GpuDelivery_->pending);
    gpu_delivery.VectorBacking(GpuDelivery_->result.blockRanges);
    if ((GpuDelivery_->waiting && GpuDelivery_->result.slotIndex >= 0) ||
        (GpuDelivery_->kick_handoff && GpuDelivery_->pending.ticket.slotKey.IsValid()))
      out.packed_delivery_slot_bytes = UGpuMeshSlotAllocator::kBytesPerSlot;
  }
  out.gpu_pending_host = gpu_pending.bytes;
  out.capture_cache = CaptureStore.InspectStorage();
  out.published_cpu = published.bytes;
  out.awaiting_cpu = awaiting.bytes;
  out.returned_cpu = returned.bytes;
  out.synchronous_delivery_cpu = sync_delivery.bytes;
  out.packed_delivery_cpu = gpu_delivery.bytes;
  out.pending_publication_notices = MeshPublicationNoticeCount_;
  // This backing is part of published.Hash(GreedyCache) above.
  out.embedded_notice_bytes = GreedyCache.size() * sizeof(MeshPublicationNotice);
  out.synchronous_delivery = bool(SynchronousMeshDelivery_);
  return out;
}

UChunkMeshCache::PublicationStorage UChunkMeshCache::InspectPublicationStorage(
    const std::unordered_set<const SectionLightVolume *> &world_volumes) const
{
  auto out = InspectPublicationBacking();
  MeshPublicationLightStorage light{world_volumes};
  InspectCatalogRoots(light);
  StlSourceStorage completed, completed_inactive, completed_slots;
  StlSourceStorage mesh_task_allocator;
  if (AsyncBuilder)
  {
    mesh_task_allocator.SharedObject<UConcurrentAllocationCountingResource>();
    AsyncBuilder->InspectCompletedStorage(
        [&](size_t slots) {
          out.mesh_tasks = AsyncBuilder->InspectTaskStorage();
          out.completed_slot_capacity = slots;
          completed_slots.Buffer(slots, sizeof(MeshBuildResult));
        }, [&](const MeshBuildResult &result, bool ready) {
          if (ready)
          {
            ++out.completed_results;
            out.completed_gpu_snapshots += bool(result.PendingSnapshot);
            out.completed_result_credits += result.ResultCredit && result.ResultCredit->Held();
          }
          else
            ++out.completed_inactive_slots;
          AddMeshResultBacking(ready ? completed : completed_inactive, result);
          light.MeshResult(result);
        });
  }
  out.completed_result_backing = completed.bytes;
  out.completed_result_inactive_backing = completed_inactive.bytes;
  out.completed_result_slots = completed_slots.bytes;
  out.mesh_task_allocator = mesh_task_allocator.bytes;
  out.light_outside_world = light.outside_world.bytes;
  out.light_references = light.references;
  out.distinct_lights = light.seen.size();
  out.world_shared_lights = light.shared_with_world;
  return out;
}

bool UChunkMeshCache::IsApplyingAwaitingLight(glm::ivec3 coord) const
{
  return ApplyingAwaitingLight_ && ApplyingAwaitingLight_->result.coord == coord;
}

void UChunkMeshCache::ReleaseAwaitingLightStorage(const GeometryAwaitingLight &owner)
{
  if (GpuPipeline && owner.gpu)
    GpuPipeline->GetAllocator().ReleaseStagingSlot(owner.gpu->slotKey);
  GeometryAwaitingLightBytes_ -= owner.bytes;
}

void UChunkMeshCache::DropGeometryAwaitingLight(glm::ivec3 coord,
                                                 JobTerminalReason reason)
{
  const auto found = GeometryAwaitingLight_.find(coord);
  if (found == GeometryAwaitingLight_.end())
    return;
  if (&found->second == ApplyingAwaitingLight_)
  {
    found->second.cancelled = true;
    return;
  }
  if (found->second.result.jobId)
    UJobStageTrace::NoteTerminal(found->second.result.stageTrace,
                                 JobStage::Cancelled,
                                 reason);
  ReleaseAwaitingLightStorage(found->second);
  GeometryAwaitingLight_.erase(found);
  const auto queued = std::find(GeometryAwaitingLightQueue_.begin(),
                                GeometryAwaitingLightQueue_.end(), coord);
  if (queued != GeometryAwaitingLightQueue_.end())
    GeometryAwaitingLightQueue_.erase(queued);
}

void UChunkMeshCache::ClearGeometryAwaitingLight(JobTerminalReason reason)
{
  for (auto it = GeometryAwaitingLight_.begin(); it != GeometryAwaitingLight_.end();)
  {
    auto &owner = it->second;
    if (&owner == ApplyingAwaitingLight_)
    {
      owner.cancelled = true;
      ++it;
      continue;
    }
    if (owner.result.jobId)
      UJobStageTrace::NoteTerminal(owner.result.stageTrace,
                                   JobStage::Cancelled, reason);
    ReleaseAwaitingLightStorage(owner);
    it = GeometryAwaitingLight_.erase(it);
  }
  GeometryAwaitingLightQueue_.clear();
  GeometryAwaitingLightDrainPhase_ = 0;
}

bool UChunkMeshCache::RetainGeometryAwaitingLight(
    const UBlockWorld &world, const UBlockRegistry &registry,
    MeshBuildResult &&result, GpuMeshProcessResult *gpu,
    bool *allocation_refused)
{
  if (result.GpuExtractPending || result.PendingSnapshot ||
      !IsCurrentPhysicalGeometry(world, registry, result) ||
      result.sourceRevision != MeshRevisions.Current(result.coord))
    return false;
  if (gpu && (!GpuPipeline || gpu->slotIndex != gpu->slotKey.Index() ||
              !GpuPipeline->GetAllocator().OwnsStagingSlot(gpu->slotKey)))
    return false;
  const auto active = ActiveMeshSourceRevision.find(result.coord);
  if (active != ActiveMeshSourceRevision.end() &&
      active->second != result.sourceRevision)
    return false;
  StlSourceStorage storage;
  storage.Add(sizeof(GeometryAwaitingLight));
  AddMeshCpuBacking(storage, result.batches, result.crossCenters);
  if (gpu)
  {
    storage.VectorBacking(gpu->blockRanges);
    storage.Add(UGpuMeshSlotAllocator::kBytesPerSlot);
  }
  const size_t bytes = storage.bytes.requested;
  if (storage.bytes.overflow || GeometryAwaitingLight_.count(result.coord))
    return false;
  if (GeometryAwaitingLight_.size() >= kAwaitingLightMaxCount ||
      bytes > kAwaitingLightMaxBytes - GeometryAwaitingLightBytes_)
  {
    // The existing caller owns the retry. Only record why it was needed.
    LastMeshSnapshotDeferStats.GeometryLightCapacityRefused = true;
    return false;
  }
  const glm::ivec3 coord = result.coord;
  auto owner = GeometryAwaitingLight_.end();
  try
  {
    GeometryAwaitingLightQueue_.reserve(kAwaitingLightMaxCount);
    owner = GeometryAwaitingLight_.try_emplace(coord).first;
    if (active == ActiveMeshSourceRevision.end())
      ActiveMeshSourceRevision.try_emplace(coord, result.sourceRevision);
  }
  catch (const std::bad_alloc &)
  {
    if (owner != GeometryAwaitingLight_.end())
      GeometryAwaitingLight_.erase(owner);
    if (allocation_refused)
      *allocation_refused = true;
    return false;
  }
  // Move-assign into the allocated node. Move construction of an STL hash
  // table may need a new sentinel on the pinned Windows implementation.
  static_assert(std::is_nothrow_move_assignable_v<MeshBuildResult>);
  static_assert(std::is_nothrow_move_constructible_v<GpuMeshProcessResult>);
  owner->second.result = std::move(result);
  if (gpu)
    owner->second.gpu.emplace(std::move(*gpu));
  owner->second.bytes = bytes;
  GeometryAwaitingLightQueue_.push_back(coord);
  GeometryAwaitingLightBytes_ += bytes;
  Dirty.Erase(coord);
  RemeshAfterApply.erase(coord);
  LastApplyWasRetainedPrior_ = true;
  if (owner->second.result.jobId)
    NoteMeshJobStage(owner->second.result.stageTrace, JobStage::AwaitingLight);
  return true;
}

bool UChunkMeshCache::NotifyGeometryLightReady(glm::ivec3 coord)
{
  const auto found = GeometryAwaitingLight_.find(coord);
  if (found == GeometryAwaitingLight_.end())
    return false;
  if (!found->second.lightReadyHint)
  {
    found->second.lightReadyHint = true;
    if (IsPublicationTraceChunk(coord))
    {
      std::ostringstream message;
      message << "field_completion_hint coord=(" << coord.x << "," << coord.y
              << "," << coord.z << ") frame_epoch=" << MeshFocusFrameEpoch
              << " source_revision=" << found->second.result.sourceRevision;
      CubatariumLogInfo("ChunkPublication", message.str());
    }
  }
  return true;
}

int UChunkMeshCache::DrainGeometryAwaitingLight(const UBlockWorld &world,
                                                UBlockRegistry &registry,
                                                int max_count)
{
  if (ApplyingAwaitingLight_)
    return 0;
  const size_t count =
      std::min(GeometryAwaitingLightQueue_.size(),
               MeshDeliveryBudget::Limited(max_count));
  int published = 0;
  for (size_t n = 0; n < count && !GeometryAwaitingLightQueue_.empty(); ++n)
  {
    auto selected = GeometryAwaitingLightQueue_.begin();
    // Two checks per four may prefer a completed field; the other two keep
    // FIFO progress even under repeated hints and one-check drain budgets.
    if (GeometryAwaitingLightDrainPhase_ < 2)
    {
      const auto hinted = std::find_if(
          GeometryAwaitingLightQueue_.begin(),
          GeometryAwaitingLightQueue_.end(), [this](glm::ivec3 candidate)
          { return GeometryAwaitingLight_.at(candidate).lightReadyHint; });
      if (hinted != GeometryAwaitingLightQueue_.end())
        selected = hinted;
    }
    GeometryAwaitingLightDrainPhase_ =
        (GeometryAwaitingLightDrainPhase_ + 1) % 4;
    const glm::ivec3 coord = *selected;
    GeometryAwaitingLightQueue_.erase(selected);
    auto &owner = GeometryAwaitingLight_.at(coord);
    owner.lightReadyHint = false;
    auto &ready = owner.result;
    const auto retry = [&]() { GeometryAwaitingLightQueue_.push_back(coord); };
    const auto retire = [&]()
    {
      ReleaseAwaitingLightStorage(owner);
      GeometryAwaitingLight_.erase(coord);
    };
    const auto active = ActiveMeshSourceRevision.find(coord);
    const bool owned = active != ActiveMeshSourceRevision.end() &&
                       active->second == ready.sourceRevision;
    const bool capture_current = MeshCaptureOwnerStillCurrent(
        world, ready.sourceWorldEpoch, ready.sourceCaptureGeneration, ready.lightInputs);
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const bool geometry_current = IsCurrentPhysicalGeometry(world, registry, ready);
    const bool revision_current = ready.sourceRevision == MeshRevisions.Current(coord);
    const bool slot_current = !owner.gpu ||
        (GpuPipeline && GpuPipeline->GetAllocator().OwnsStagingSlot(owner.gpu->slotKey));
    if (!capture_current || !owned || !revision_current || !geometry_current || !slot_current)
    {
      const bool bump_revision = capture_current && owned && revision_current && !geometry_current;
      // A newer active revision already owns its demand. Otherwise establish
      // the current Dirty request before releasing the stale candidate.
      if (chunk && (owned || active == ActiveMeshSourceRevision.end()))
      {
        if (!TryTransferMeshRetryToDirty(world, coord, bump_revision))
        {
          retry();
          continue;
        }
        CaptureStore.Invalidate(coord);
      }
      else if (owned)
        ActiveMeshSourceRevision.erase(active);
      if (ready.jobId)
        UJobStageTrace::NoteTerminal(ready.stageTrace, JobStage::Retired,
            capture_current ? JobTerminalReason::StaleGeometryInput
                            : JobTerminalReason::SubmissionEpochChanged);
      retire();
      continue;
    }

    std::optional<SectionRenderLightSnapshot> light;
    bool settled = false;
    try
    {
      light = world.CaptureRenderLightSnapshot(coord);
      const auto *demand = GetRenderDemandStore().Find(coord);
      settled = light && light->MatchesGeometry(ready.GeometryInputs) &&
          LightSettlementMatchesCurrentCalculation(demand, chunk,
              CaptureStore.WorldEpoch(), world, light->LightCatalog());
    }
    catch (const std::bad_alloc &)
    {
      retry();
      continue;
    }
    if (!settled)
    {
      // Retention removes the Dirty producer. Keep this in-focus consumer
      // visible to the bounded world light service until its field arrives.
      // Never create a new demand identity from an old geometry candidate.
      const auto epoch = CaptureStore.WorldEpoch();
      auto &store = GetRenderDemandStore();
      const auto *record = store.Find(coord);
      if (MeshFocusValid && !IsOutsideScheduleFocus(coord) && chunk &&
          record && record->world_epoch == epoch &&
          record->incarnation == chunk->GetIncarnation())
      {
        try
        {
          store.RequestLightSample(coord, epoch, MeshFocusFrameEpoch, 8);
        }
        catch (const std::bad_alloc &)
        {
          // The retained result remains the retry owner on the next visit.
        }
      }
      retry();
      continue;
    }

    ready.RenderLight = std::move(light);
    ready.ProvisionalLightPreview = false;
    ready.IndependentPhysicalField = true;
    const auto before = GetPublishCount(coord);
    ApplyingAwaitingLight_ = &owner;
    bool deferred = false;
    try
    {
      if (owner.gpu)
      {
        owner.gpu->provisionalLightPreview = false;
        const bool committed = CommitGpuMeshResult(
            world, registry, coord, ready.sourceRevision, std::move(*owner.gpu),
            std::move(ready.crossCenters), false, chunk->GetLightFieldRevision(),
            true, ready.BoundaryOverlay, false, ready.stageTrace,
            &ready.InputStamps, ready.GeometryInputs, ready.RenderLight,
            ready.sourceWorldEpoch, std::move(ready.ResultCredit),
            &ready.InputLightHaloSignatures, ready.lightInputs,
            ready.sourceCaptureGeneration, &deferred, &owner.cancelled);
        if (committed)
        {
          ++LastGpuFinishN;
          NoteGpuPipelineProgress(coord);
        }
      }
      else
        ApplyMeshResult(world, registry, std::move(ready), &deferred);
    }
    catch (...)
    {
      ApplyingAwaitingLight_ = nullptr;
      if (owner.cancelled)
        retire();
      else
        retry();
      throw;
    }
    ApplyingAwaitingLight_ = nullptr;
    if (deferred && !owner.cancelled)
      retry();
    else
      retire();
    published += GetPublishCount(coord) != before;
  }
  return published;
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
    const bool light_repair_only_under_miss =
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
      MeshScheduleBudget::Walk snapshot_walk(Pass::Snapshot, Dirty.GetCount());
      for (auto it = Dirty.Pending().begin(); it != Dirty.Pending().end() && snapshot_walk.Next() &&
                                    scheduled < pre_first_mesh_schedule_limit &&
                                    remesh_scheduled < remesh_cap;)
      {
        if (Dirty.IsFirstMesh(*it))
        {
          ++it;
          continue;
        }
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
    if (MeshFocusValid && first_mesh_cap > 0)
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
      if (forward_length >= 0.01f && scheduled < max_schedule_per_frame &&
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
                                    scheduled < max_schedule_per_frame &&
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
    if (MeshFocusValid && rear_focus_cap > 0 && MeshForwardBiasK > 0.0f)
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
    size_t remesh_scanned = 0;
    const size_t remesh_scan_cap = DirtyRemeshScanCap(max_schedule_per_frame);
    // G1-P1: remesh snapshot slice already spent — skip remesh suffix walk that
    // would thrash FirstMesh prefix and inflate skip_snapshot.
    const bool remesh_slice_done =
        reserve_remesh_snap && remesh_scheduled >= remesh_cap &&
        LastMeshSnapshotMs >= kSnapshotBudgetMs * 0.5;
    MeshScheduleBudget::Walk remesh_walk(Pass::Remesh, Dirty.GetCount());
    for (auto it = Dirty.Pending().begin(); !remesh_slice_done && it != Dirty.Pending().end() && remesh_walk.Next() &&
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
      struct PeakScheduleCaptureContext
      {
        UChunkMeshCache *cache{nullptr};
        UBlockWorld *world{nullptr};
        int scheduled{0};
        int max_schedule{0};
        int pre_first_mesh_limit{0};
        int max_pipeline{0};
        double snapshot_budget_ms{0.0};
        std::chrono::high_resolution_clock::time_point tick_started{};
      } context{this,
                &world,
                scheduled,
                max_schedule_per_frame,
                pre_first_mesh_schedule_limit,
                max_pipeline,
                kSnapshotBudgetMs,
                dirty_tick_t0};
      const auto capture_peak_schedule = [](int32_t cx, int32_t cy, int32_t cz,
                                            uint8_t peak_kind, void *opaque)
      {
        auto *capture = static_cast<PeakScheduleCaptureContext *>(opaque);
        if (!capture || !capture->cache || !capture->world)
        {
          return;
        }
        UChunkMeshCache &cache = *capture->cache;
        const glm::ivec3 coord(cx, cy, cz);
        const UChunk *chunk = capture->world->GetChunkManager().GetChunk(coord);

        VisualBlackTraceRecord trace{};
        trace.sample_kind = 18;
        trace.camera_band_peak_kind = peak_kind;
        trace.camera_band_peak_schedule_phase = 0;
        trace.cause = 255; // End-of-tick snapshot, no try_schedule result.
        trace.cx = cx;
        trace.cy = cy;
        trace.cz = cz;
        trace.focus_cx = cache.MeshFocusGroundChunk.x;
        trace.focus_cz = cache.MeshFocusGroundChunk.z;
        trace.frame_epoch = cache.MeshFocusFrameEpoch;
        trace.renderer_target_resident = chunk ? 1 : 0;
        trace.incarnation = chunk ? chunk->GetIncarnation() : 0;
        trace.non_air_blocks = chunk ? chunk->GetNonAirCount() : 0;
        trace.mesh_revision = cache.MeshRevisions.Current(coord);
        const MeshPublishRevs published = cache.GetMeshPublishRevs(coord);
        trace.published_geom_rev = published.geom_rev;
        trace.published_light_rev = published.light_rev;
        trace.meshed_light_rev = cache.GetMeshedLightRevision(coord);
        trace.field_light_rev = chunk ? chunk->GetLightFieldRevision() : 0;
        trace.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
            coord, trace.mesh_dirty_queue_index, trace.mesh_dirty_queue_size);
        trace.mesh_dirty_queue_age_frames =
            cache.Dirty.GetEnqueueAgeFrames(coord);

        const bool drawable = cache.HasDrawableGreedyMesh(coord);
        const bool builder_inflight =
            cache.AsyncBuilder && cache.AsyncBuilder->IsInFlight(coord);
        const bool gpu_apply = cache.IsPendingGpuApply(coord);
        const bool gpu_queued = cache.IsPendingGpuQueued(coord);
        const bool gpu_kicked = cache.IsPendingGpuKickedOrDispatched(coord);
        const bool gpu_extract = cache.GpuExtractInFlight.find(coord) !=
                                 cache.GpuExtractInFlight.end();
        const bool soft_defer =
            cache.DeferMeshUntilLit && cache.DeferMeshUntilLit(coord);
        trace.mesh_work_owner_flags =
            (cache.Dirty.Contains(coord) ? 1u << 0 : 0u) |
            (builder_inflight ? 1u << 1 : 0u) |
            (cache.IsRemeshAfterApplyPending(coord) ? 1u << 2 : 0u) |
            (gpu_apply ? 1u << 3 : 0u) | (gpu_queued ? 1u << 4 : 0u) |
            (gpu_kicked ? 1u << 5 : 0u) | (gpu_extract ? 1u << 6 : 0u) |
            (cache.HasPendingCaptureWork(coord) ? 1u << 7 : 0u) |
            (cache.IsGeometryAwaitingLight(coord) ? 1u << 12 : 0u);
        trace.flags =
            (drawable ? 1u << 0 : 0u) |
            (cache.Dirty.IsPriorityRemesh(coord) ? 1u << 1 : 0u) |
            (cache.Dirty.IsFirstMesh(coord) ? 1u << 2 : 0u) |
            (cache.Dirty.Contains(coord) ? 1u << 3 : 0u) |
            (builder_inflight ? 1u << 4 : 0u) | (gpu_apply ? 1u << 5 : 0u) |
            (gpu_queued ? 1u << 6 : 0u) | (gpu_kicked ? 1u << 7 : 0u) |
            (gpu_extract ? 1u << 8 : 0u) | (soft_defer ? 1u << 9 : 0u) |
            (cache.StarveRemeshForHoles ? 1u << 10 : 0u) |
            (cache.EnterLitQuiesce ? 1u << 11 : 0u) |
            (cache.EnterGpuQuiesceDrain ? 1u << 12 : 0u) |
            (cache.AsyncBuilder && cache.AsyncBuilder->GetInFlightCount() >=
                                       capture->max_pipeline
                 ? 1u << 13
                 : 0u);
        trace.frontier_horiz_distance_chunks =
            std::max(MeshScheduleBudget::Axis(cx, cache.MeshFocusGroundChunk.x),
                     MeshScheduleBudget::Axis(cz, cache.MeshFocusGroundChunk.z));
        trace.frontier_vertical_distance_chunks =
            MeshScheduleBudget::Axis(cy, cache.MeshFocusGroundChunk.y);
        trace.frontier_max_schedule = capture->max_schedule;
        trace.frontier_first_mesh_cap_base =
            cache.WorkAdmission.enforce_schedule_lanes
                ? std::max(0, cache.WorkAdmission.first_mesh_schedule)
                : cache.WorkAdmission.first_mesh_schedule;
        trace.frontier_first_mesh_cap =
            cache.LastFirstMeshScheduleEffectiveCap_;
        trace.frontier_pre_first_mesh_limit = capture->pre_first_mesh_limit;
        trace.frontier_scheduled_this_tick = capture->scheduled;
        trace.frontier_pipeline_inflight =
            cache.AsyncBuilder ? cache.AsyncBuilder->GetInFlightCount() : 0;
        trace.frontier_pipeline_cap = capture->max_pipeline;
        trace.frontier_soft_defer = soft_defer ? 1 : 0;
        trace.frontier_snapshot_ms = cache.LastMeshSnapshotMs;
        trace.frontier_snapshot_budget_ms = capture->snapshot_budget_ms;
        trace.frontier_tick_elapsed_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() -
                capture->tick_started)
                .count();
        trace.frontier_tick_budget_ms = cache.MeshEmergeTotalBudgetMs;
        trace.frontier_snapshot_credits_left =
            static_cast<int32_t>(cache.CaptureRefreshBudgetLeft);
        trace.frontier_first_mesh_capture_reserve_left =
            cache.FirstMeshCaptureReserveLeft;
        trace.frontier_snapshot_time_defers =
            cache.LastMeshSnapshotDeferStats.ScheduleTimeBudget;
        trace.frontier_snapshot_refresh_defers =
            cache.LastMeshSnapshotDeferStats.RefreshCountBudget;
        trace.frontier_snapshot_pipeline_bytes_defers =
            cache.LastMeshSnapshotDeferStats.PipelineBytes;
        trace.frontier_snapshot_missing_band_defers =
            cache.LastMeshSnapshotDeferStats.MissingCaptureBand;
        trace.frontier_snapshot_dependency_defers =
            cache.LastMeshSnapshotDeferStats.DependencyChanged;
        trace.frontier_snapshot_publication_defers =
            cache.LastMeshSnapshotDeferStats.PublicationRejected;
        trace.frontier_snapshot_store_commit_defers =
            cache.LastMeshSnapshotDeferStats.StoreCommitRejected;
        if (cache.ScheduledThisFrame_.count(coord) != 0)
        {
          trace.flags |= 1u << 14;
        }
        if (const ChunkRenderDemandRecord *demand =
                cache.GetRenderDemandStore().Find(coord))
        {
          trace.world_epoch = demand->world_epoch;
          trace.demand_incarnation = demand->incarnation;
          if (trace.incarnation == 0)
          {
            trace.incarnation = demand->incarnation;
          }
          trace.attempt_id =
              demand->has_active_attempt ? demand->active_attempt_id : 0;
          trace.active_stage = static_cast<uint8_t>(demand->active_stage);
          trace.desired_geom_rev = demand->desired_geom_rev;
          trace.desired_light_rev = demand->desired_light_rev;
          trace.demand_published_geom_rev = demand->published_geom_rev;
          trace.demand_published_light_rev = demand->published_light_rev;
        }
        UJobStageTrace::NoteVisualBlack(trace);
      };
      UJobStageTrace::ForEachCameraBandPeakChunkWatched(
          MeshFocusFrameEpoch, capture_peak_schedule, &context);
    }
    if (MeshFocusValid && UJobStageTrace::VisualBlackTraceEnabled())
    {
      constexpr size_t kFrontierScanLimit = 64;
      constexpr uint64_t kFrontierMinimumAgeFrames = 8;
      const int focus_radius = std::max(2, MeshFocusRadiusChunks);
      const auto first_mesh_queue = Dirty.PendingLane(true);
      const size_t scan_n =
          std::min(kFrontierScanLimit, first_mesh_queue.size());
      size_t selected_index = first_mesh_queue.size();
      uint64_t selected_age = kFrontierMinimumAgeFrames - 1;
      glm::ivec3 selected_coord{};
      const UChunk *selected_chunk = nullptr;
      auto frontier = first_mesh_queue.begin();
      for (size_t i = 0; i < scan_n; ++i, ++frontier)
      {
        const glm::ivec3 coord = *frontier;
        const int horiz = MeshScheduleBudget::Horizontal(coord, MeshFocusGroundChunk);
        if (horiz > focus_radius)
        {
          continue;
        }
        const uint64_t age = Dirty.GetEnqueueAgeFrames(coord);
        if (age < kFrontierMinimumAgeFrames || age <= selected_age)
        {
          continue;
        }
        const UChunk *chunk = world.GetChunkManager().GetChunk(coord);
        if (!chunk || chunk->GetNonAirCount() <= 0 ||
            HasDrawableGreedyMesh(coord))
        {
          continue;
        }
        selected_index = i;
        selected_age = age;
        selected_coord = coord;
        selected_chunk = chunk;
      }
      if (selected_chunk)
      {
        VisualBlackTraceRecord trace{};
        trace.sample_kind = 14;
        trace.focus_state = 1;
        trace.cx = selected_coord.x;
        trace.cy = selected_coord.y;
        trace.cz = selected_coord.z;
        trace.focus_cx = MeshFocusGroundChunk.x;
        trace.focus_cz = MeshFocusGroundChunk.z;
        trace.frame_epoch = MeshFocusFrameEpoch;
        trace.non_air_blocks = selected_chunk->GetNonAirCount();
        trace.incarnation = selected_chunk->GetIncarnation();
        trace.field_light_rev = selected_chunk->GetLightFieldRevision();
        trace.mesh_revision = MeshRevisions.Current(selected_coord);
        const MeshPublishRevs published = GetMeshPublishRevs(selected_coord);
        trace.published_geom_rev = published.geom_rev;
        trace.published_light_rev = published.light_rev;
        trace.meshed_light_rev = GetMeshedLightRevision(selected_coord);
        trace.mesh_dirty_queue_kind = 1;
        trace.mesh_dirty_queue_index = static_cast<int32_t>(selected_index);
        trace.mesh_dirty_queue_size =
            static_cast<int32_t>(first_mesh_queue.size());
        trace.mesh_dirty_queue_age_frames = selected_age;
        trace.frontier_scan_limit = static_cast<int32_t>(kFrontierScanLimit);
        trace.frontier_focus_radius_chunks = focus_radius;
        trace.frontier_horiz_distance_chunks =
            MeshScheduleBudget::Horizontal(selected_coord, MeshFocusGroundChunk);
        trace.frontier_vertical_distance_chunks =
            MeshScheduleBudget::Axis(selected_coord.y, MeshFocusGroundChunk.y);
        trace.frontier_max_schedule = max_schedule_per_frame;
        trace.frontier_first_mesh_cap_base = first_mesh_cap_base;
        trace.frontier_first_mesh_cap = first_mesh_cap;
        trace.frontier_pre_first_mesh_limit = pre_first_mesh_schedule_limit;
        trace.frontier_scheduled_this_tick = scheduled;
        trace.frontier_pipeline_inflight = AsyncBuilder->GetInFlightCount();
        trace.frontier_pipeline_cap = max_pipeline;
        trace.frontier_soft_defer =
            DeferMeshUntilLit && DeferMeshUntilLit(selected_coord) ? 1 : 0;
        trace.frontier_snapshot_ms = LastMeshSnapshotMs;
        trace.frontier_snapshot_budget_ms = kSnapshotBudgetMs;
        trace.frontier_tick_elapsed_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::high_resolution_clock::now() - dirty_tick_t0)
                .count();
        trace.frontier_tick_budget_ms = MeshEmergeTotalBudgetMs;
        trace.frontier_snapshot_credits_left = CaptureRefreshBudgetLeft;
        trace.frontier_first_mesh_capture_reserve_left =
            FirstMeshCaptureReserveLeft;
        trace.frontier_capture_credits_initial =
            LastMeshSnapshotRefreshCreditsInitialN_;
        trace.frontier_snapshot_time_defers =
            LastMeshSnapshotDeferStats.ScheduleTimeBudget;
        trace.frontier_snapshot_refresh_defers =
            LastMeshSnapshotDeferStats.RefreshCountBudget;
        trace.frontier_snapshot_pipeline_bytes_defers =
            LastMeshSnapshotDeferStats.PipelineBytes;
        trace.frontier_snapshot_missing_band_defers =
            LastMeshSnapshotDeferStats.MissingCaptureBand;
        trace.frontier_snapshot_dependency_defers =
            LastMeshSnapshotDeferStats.DependencyChanged;
        trace.frontier_snapshot_publication_defers =
            LastMeshSnapshotDeferStats.PublicationRejected;
        trace.frontier_snapshot_store_commit_defers =
            LastMeshSnapshotDeferStats.StoreCommitRejected;
        const bool builder_inflight = AsyncBuilder->IsInFlight(selected_coord);
        const bool gpu_apply = IsPendingGpuApply(selected_coord);
        const bool gpu_queued = IsPendingGpuQueued(selected_coord);
        const bool gpu_kicked = IsPendingGpuKickedOrDispatched(selected_coord);
        const bool gpu_extract =
            GpuExtractInFlight.find(selected_coord) != GpuExtractInFlight.end();
        const bool soft_defer =
            DeferMeshUntilLit && DeferMeshUntilLit(selected_coord);
        trace.mesh_work_owner_flags =
            (Dirty.Contains(selected_coord) ? 1u << 0 : 0u) |
            (builder_inflight ? 1u << 1 : 0u) |
            (IsRemeshAfterApplyPending(selected_coord) ? 1u << 2 : 0u) |
            (gpu_apply ? 1u << 3 : 0u) | (gpu_queued ? 1u << 4 : 0u) |
            (gpu_kicked ? 1u << 5 : 0u) | (gpu_extract ? 1u << 6 : 0u) |
            (IsGeometryAwaitingLight(selected_coord) ? 1u << 12 : 0u) |
            (IsPublishedLightRefreshPending(selected_coord) ? 1u << 13 : 0u);
        trace.flags = soft_defer ? 1u : 0u;
        if (const ChunkRenderDemandRecord *demand =
                GetRenderDemandStore().Find(selected_coord))
        {
          trace.world_epoch = demand->world_epoch;
          trace.demand_incarnation = demand->incarnation;
          trace.attempt_id = demand->active_attempt_id;
          trace.desired_geom_rev = demand->desired_geom_rev;
          trace.desired_light_rev = demand->desired_light_rev;
          trace.demand_published_geom_rev = demand->published_geom_rev;
          trace.demand_published_light_rev = demand->published_light_rev;
          trace.active_stage = static_cast<uint8_t>(demand->active_stage);
        }
        UJobStageTrace::NoteVisualBlack(trace);
      }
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

void UChunkMeshCache::CaptureDirtyRevisitSnapshot()
{
  PrevDirtyForRevisit.clear();
  constexpr size_t kRevisitCap = 512;
  try
  {
    for (const glm::ivec3 &coord : Dirty.Pending())
    {
      if (PrevDirtyForRevisit.size() >= kRevisitCap)
        break;
      PrevDirtyForRevisit.insert(coord);
    }
  }
  catch (const std::bad_alloc &)
  {
    // Revisit statistics are optional. Discard an incomplete sample.
    PrevDirtyForRevisit.clear();
  }
}

int UChunkMeshCache::GetAsyncInFlightCount() const
{
  return GetAsyncBuilderInFlightCount() +
         static_cast<int>(GpuExtractInFlight.size());
}

int UChunkMeshCache::GetAsyncBuilderInFlightCount() const
{
  return AsyncBuilder ? AsyncBuilder->GetInFlightCount() : 0;
}

size_t UChunkMeshCache::GetMeshCompletedSize() const
{
  return AsyncBuilder ? AsyncBuilder->GetCompletedSize() : 0;
}

size_t UChunkMeshCache::GetMeshCompletedCapacity() const
{
  return AsyncBuilder ? AsyncBuilder->GetCompletedCapacity() : 0;
}

uint64_t UChunkMeshCache::GetMeshCompletedDiscardedOverflow() const
{
  return AsyncBuilder ? AsyncBuilder->GetCompletedDiscardedOverflow() : 0;
}

void UChunkMeshCache::SetMeshCompletedCapacity(size_t cap)
{
  EnsureAsyncBuilder();
  if (AsyncBuilder)
  {
    AsyncBuilder->SetCompletedCapacity(cap);
  }
}

uint64_t UChunkMeshCache::GetMeshDiscardedLateCount() const
{
  if (!AsyncBuilder)
  {
    return 0;
  }
  return AsyncBuilder->GetDiscardedLateCount();
}

uint64_t UChunkMeshCache::GetMeshDiscardedLateEpochCount() const
{
  if (!AsyncBuilder)
  {
    return 0;
  }
  return AsyncBuilder->GetDiscardedLateEpochCount();
}

uint64_t UChunkMeshCache::GetMeshDiscardedLateJobMismatchCount() const
{
  if (!AsyncBuilder)
  {
    return 0;
  }
  return AsyncBuilder->GetDiscardedLateJobMismatchCount();
}

bool UChunkMeshCache::TryTransferMeshRetryToDirty(const UBlockWorld &world,
                                                 glm::ivec3 coord,
                                                 bool bump_revision)
{
  try
  {
    if (!IsPendingGpuApply(coord) && GpuExtractInFlight.count(coord) == 0)
    {
      // Keep orphan metadata until the existing request is restored. The
      // recovery path skips same-frame admission and active-job coalescing.
      const auto reason = bump_revision ? MeshRevisionBumpReason::PriorityDirtyEnqueued
                                        : MeshRevisionBumpReason::PriorityWorldCoreRepair;
      MarkDirtyPriorityImpl(coord, reason, bump_revision, /*orphaned_retry=*/true);
      if (ActiveMeshSourceRevision.count(coord) && world.GetChunkManager().HasChunk(coord))
      {
        auto &demand = GetRenderDemandStore();
        const auto *record = demand.Find(coord);
        if (record && record->world_epoch == CaptureStore.WorldEpoch() &&
            record->incarnation == ChunkIncarnationAt(world, coord))
          demand.NoteInstallResult(coord, InstallResult::RejectedRetryable, 0, 0,
                                   DemandActiveAttemptId(demand, coord));
      }
      ActiveMeshSourceRevision.erase(coord);
      RemeshAfterApply.erase(coord);
      ScheduledThisFrame_.erase(coord);
    }
    else
      MarkDirtyPriority(coord);
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  return true;
}

void UChunkMeshCache::ConsumeMeshOverflowRetries(const UBlockWorld &world)
{
  for (const auto &retry : AsyncBuilder->SnapshotOverflowRetries())
  {
    if (!AsyncBuilder->OwnsOverflowRetry(retry))
      continue;
    if (!TryTransferMeshRetryToDirty(world, retry.coord))
      break;
    AsyncBuilder->AcknowledgeOverflowRetry(retry);
  }
}

void UChunkMeshCache::ConsumeDiscardedMeshRetries(const UBlockWorld &world)
{
  for (const auto &retry : AsyncBuilder->SnapshotDiscardedRetries())
  {
    if (!AsyncBuilder->OwnsDiscardedRetry(retry))
      continue;
    const auto coord = retry.coord;
    const bool soft_held = IsSoftDeferHeld(coord);
    const bool repair = ActiveMeshSourceRevision.count(coord) ||
        ShouldRequeueAfterMeshDiscard(HasDrawableGreedyMesh(coord), soft_held,
                                      ChunkHasFullyDarkFace(coord),
                                      soft_held ? GetSoftDeferHeldAge(coord) : 0);
    if (repair && !TryTransferMeshRetryToDirty(world, coord))
      break;
    AsyncBuilder->AcknowledgeDiscardedRetry(retry);
  }
}

void UChunkMeshCache::ClearSynchronousMeshDelivery()
{
  if (SynchronousMeshDeliveryApplying_)
  {
    SynchronousMeshDeliveryCancelled_ = true;
    return;
  }
  SynchronousMeshDelivery_.reset();
  SynchronousMeshDeliveryRegistered_ = false;
  SynchronousMeshDeliveryCancelled_ = false;
}

int UChunkMeshCache::DrainSynchronousMeshDelivery(const UBlockWorld &world,
                                                  UBlockRegistry &registry)
{
  if (!SynchronousMeshDelivery_ || SynchronousMeshDeliveryApplying_)
    return 0;
  auto &result = *SynchronousMeshDelivery_;
  const auto coord = result.coord;
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  if (!chunk)
  {
    if (SynchronousMeshDeliveryRegistered_)
      ActiveMeshSourceRevision.erase(coord);
    ClearSynchronousMeshDelivery();
    return 0;
  }
  if (!MeshCaptureOwnerStillCurrent(world, result.sourceWorldEpoch,
                                    result.sourceCaptureGeneration,
                                    result.lightInputs) ||
      result.sourceRevision != MeshRevisions.Current(coord))
  {
    if (TryTransferMeshRetryToDirty(world, coord))
      ClearSynchronousMeshDelivery();
    return 0;
  }
  if (!SynchronousMeshDeliveryRegistered_)
  {
    try
    {
      auto &demand = GetRenderDemandStore();
      demand.NoteDemand(coord, result.sourceRevision, chunk->GetLightFieldRevision(),
                        0, 0.0, result.sourceWorldEpoch, chunk->GetIncarnation());
      if (world.HasCompleteLightSamplingCalculation(coord, world.GetCurrentLightCatalog()))
        demand.NoteLightCalculationSettled(
            coord, result.sourceWorldEpoch, chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      ActiveMeshSourceRevision.insert_or_assign(coord, result.sourceRevision);
    }
    catch (const std::bad_alloc &)
    {
      LastApplyWasRetainedPrior_ = true;
      return 0;
    }
    SynchronousMeshDeliveryRegistered_ = true;
  }
  bool refused = false;
  const auto before = GetPublishCount(coord);
  SynchronousMeshDeliveryApplying_ = true;
  try
  {
    ApplyMeshResult(world, registry, std::move(result), &refused);
  }
  catch (...)
  {
    SynchronousMeshDeliveryApplying_ = false;
    if (SynchronousMeshDeliveryCancelled_)
      ClearSynchronousMeshDelivery();
    throw;
  }
  SynchronousMeshDeliveryApplying_ = false;
  if (!refused || SynchronousMeshDeliveryCancelled_)
  {
    ClearSynchronousMeshDelivery();
    const auto mesh = GreedyCache.find(coord);
    if (mesh != GreedyCache.end())
    {
      const auto sequence = mesh->second.PendingNotice.sequence;
      for (const auto stage : {MeshNoticeStage::GeometryDirty, MeshNoticeStage::Boundary,
                               MeshNoticeStage::Coverage, MeshNoticeStage::LitDrawable,
                               MeshNoticeStage::LitPending, MeshNoticeStage::Repair})
        DispatchMeshPublicationNotice(world, coord, sequence, stage);
    }
  }
  else
    LastApplyWasRetainedPrior_ = true;
  return GetPublishCount(coord) != before;
}

void UChunkMeshCache::DropReturnedMeshResult(glm::ivec3 coord)
{
  if (SynchronousMeshDelivery_ && SynchronousMeshDelivery_->coord == coord)
    ClearSynchronousMeshDelivery();
  ReturnedMeshResults_.erase(std::remove_if(ReturnedMeshResults_.begin(),
      ReturnedMeshResults_.end(), [&](const auto &result)
      {
        if (result.coord != coord)
          return false;
        if (result.jobId)
          UJobStageTrace::NoteTerminal(result.stageTrace, JobStage::Cancelled,
                                       JobTerminalReason::JobIdentityReplaced);
        return true;
      }), ReturnedMeshResults_.end());
}

void UChunkMeshCache::ClearReturnedMeshResults(JobTerminalReason reason)
{
  ++MeshDeliveryReset_;
  SynchronousDirtyCursor_ = {};
  SynchronousDirtyNext_ = {};
  SynchronousDirtyRemeshNext_ = false;
  ClearSynchronousMeshDelivery();
  for (const auto &result : ReturnedMeshResults_)
    if (result.jobId)
      UJobStageTrace::NoteTerminal(result.stageTrace, JobStage::Cancelled, reason);
  ReturnedMeshResults_.clear();
}

void UChunkMeshCache::RequestCpuSettingsRetirement()
{
  CpuSettingsRetirementPending_ = CpuSettingsRetirementPending_ ||
      MeshCompletionBatchApplying_ || SynchronousMeshDelivery_ ||
      !ReturnedMeshResults_.empty() || !GeometryAwaitingLight_.empty() ||
      !ActiveMeshSourceRevision.empty() ||
      !PendingCaptureSet_.empty() || !PendingCaptureReady_.empty() ||
      (AsyncBuilder && AsyncBuilder->HasPendingWork());
}

int UChunkMeshCache::DrainMeshCompletions(const UBlockWorld &world,
                                         UBlockRegistry &registry,
                                         int max_count, int &completed)
{
  if (MeshCompletionBatchApplying_)
    return 0;
  MeshCompletionBatchApplying_ = true;
  struct BatchDeliveryGuard
  {
    bool &applying;
    ~BatchDeliveryGuard() { applying = false; }
  };
  const BatchDeliveryGuard guard{MeshCompletionBatchApplying_};

  int consumed = 0;
  while (consumed < max_count)
  {
    // Binding preparation can reenter cache lifecycle code. Keep references
    // stable in the local batch until that callback returns.
    std::vector<MeshBuildResult> batch;
    if (ReturnedMeshResults_.empty())
    {
      // Retire any empty caller backing before allocating a fresh batch.
      std::vector<MeshBuildResult>().swap(ReturnedMeshResults_);
      const int take = std::min(kMeshDeliveryBatchSize, max_count - consumed);
      static const bool trace_enabled =
          IsEnvironmentFlagEnabledUncached("CUBATARIUM_MESH_DRAIN_PREPARATION");
      const bool trace = StlSourceStorage::SupportedProfile() && trace_enabled &&
                         MeshDrainStorageSamples_ < 8;
      const auto frame = trace ? UJobStageTrace::GetStreamingFrameEpoch() : 0;
      if (trace &&
          (MeshDrainStorageSamples_ < 4 || frame >= NextMeshDrainSampleFrame_))
      {
        UAsyncMeshBuilder::DrainPreparationStorage storage;
        batch = AsyncBuilder->DrainCompleted(take, &storage);
        ObserveMeshDrainPreparation(storage, frame);
      }
      else
      {
        batch = AsyncBuilder->DrainCompleted(take);
      }
    }
    else
      batch.swap(ReturnedMeshResults_);
    if (batch.empty())
      break;
    const auto reset = MeshDeliveryReset_;
    auto next = batch.begin();
    for (; next != batch.end() && consumed < max_count; ++next)
    {
      bool refused = false;
      {
        const ActiveMeshDelivery active{batch, static_cast<size_t>(next - batch.begin())};
        struct ActiveDeliveryGuard
        {
          const ActiveMeshDelivery *&slot;
          ~ActiveDeliveryGuard() { slot = nullptr; }
        };
        const ActiveDeliveryGuard delivery_guard{ActiveMeshDelivery_};
        ActiveMeshDelivery_ = &active;
        const auto publication_before = GetPublishCount(next->coord);
        const bool decoded_flat =
            world.GetLightingConfigurationIdentity() == static_cast<uint64_t>(LightingMode::Flat) &&
            next->lightInputs == MeshLightInputs::Baked &&
            !next->GpuExtractPending && !next->PendingSnapshot;
        try { ApplyMeshResult(world, registry, std::move(*next), &refused); }
        catch (const std::bad_alloc &)
        {
          const auto owner = ActiveMeshSourceRevision.find(next->coord);
          if (!decoded_flat || GetPublishCount(next->coord) != publication_before ||
              owner == ActiveMeshSourceRevision.end() || owner->second != next->sourceRevision)
            throw;
          // Return the same uncommitted completion with its credit; the next
          // ordinary drain retries validation without rebuilding voxel data.
          refused = true;
          LastApplyWasRetainedPrior_ = true;
        }
      }
      if (!refused)
      {
        // A terminal result can still own an expanded candidate. Retire it
        // before applying the next item, and release its credit afterwards.
        std::vector<GreedyMeshBatch>().swap(next->batches);
        next->crossCenters.clear();
        next->PendingSnapshot.reset();
        next->ResultCredit.reset();
        ++consumed;
        completed += !LastApplyWasRetainedPrior_;
      }
      if (reset != MeshDeliveryReset_)
      {
        if (!refused)
          ++next;
        for (; next != batch.end(); ++next)
          if (next->jobId)
            UJobStageTrace::NoteTerminal(next->stageTrace, JobStage::Cancelled,
                                         JobTerminalReason::SubmissionEpochChanged);
        return consumed;
      }
      if (refused)
        break;
      if (CpuSettingsRetirementPending_ || PendingKeepDirtyCancellation_)
      {
        ++next;
        break;
      }
    }
    if (next != batch.end())
    {
      batch.erase(batch.begin(), next);
      ReturnedMeshResults_.swap(batch);
      break;
    }
    if (CpuSettingsRetirementPending_ || PendingKeepDirtyCancellation_)
      break;
  }
  return consumed;
}

UChunkMeshCache::AsyncDrainStats UChunkMeshCache::DrainAsyncMeshResults(UBlockWorld &world,
                                            UBlockRegistry &registry,
                                            int max_per_frame, bool idle_progress)
{
  if (!ConfigureCapturePolicy(world))
    return {};
  AdmitDeferredSynchronousMeshes(world, max_per_frame);
  DrainMeshPublicationNotices(world, max_per_frame);
  const auto delivery = MeshDeliveryBudget::Async(max_per_frame);
  if (delivery.baked)
    DrainBakedMeshFollowUp(world);
  if (delivery.sync)
    DrainSynchronousMeshDelivery(world, registry);
  if (!Render.AsyncMeshing || !Render.GreedyMeshing || !AsyncBuilder)
  {
    return {};
  }
  ConsumeMeshOverflowRetries(world);
  ConsumeDiscardedMeshRetries(world);
  // Q8: soft shared deadline on apply. Hole/deep keep applying (visual floor).
  const bool apply_critical =
      WorkAdmission.mode == MeshWorkAdmission::Mode::HoleDrain ||
      WorkAdmission.mode == MeshWorkAdmission::Mode::DeepBacklog;
  if (UFrameDeadline::ShouldDeferProducer(apply_critical))
  {
    // Share the existing frame unit. Only attempt one already-built result,
    // leaving lighting follow-up and all other exhausted work deferred.
    if (!idle_progress || max_per_frame <= 0 ||
        WorkAdmission.mode != MeshWorkAdmission::Mode::Normal ||
        WorkAdmission.enforce_schedule_lanes || MeshCompletionBatchApplying_ ||
        (ReturnedMeshResults_.empty() && GetMeshCompletedSize() == 0) ||
        UFrameDeadline::ShouldDeferProducer(true))
      return {0, 0, true};
    auto &deadline = UFrameDeadline::Get();
    const int before = deadline.CriticalUnitExceededN();
    int completed = 0;
    int consumed = 0;
    {
      struct FinishUnit
      {
        ~FinishUnit() { UFrameDeadline::NoteCriticalUnitFinished(); }
      } finish;
      consumed = DrainMeshCompletions(world, registry, 1, completed);
    }
    return {consumed, completed, false, true, deadline.LastCriticalUnitMs(),
            deadline.CriticalUnitExceededN() > before};
  }
  (void)DrainGeometryAwaitingLight(world, registry, max_per_frame);
  int completed = 0;
  const int consumed = DrainMeshCompletions(world, registry, max_per_frame, completed);
  return {consumed, completed, false};
}

void UChunkMeshCache::ResetImmediateMeshStats()
{
  LastMeshImmediateMs = 0.0;
  LastMeshImmediateCount = 0;
}

void UChunkMeshCache::RebuildChunkImmediate(const UBlockWorld &world,
                                            UBlockRegistry &registry,
                                            glm::ivec3 chunkCoord)
{
  const auto t0 = std::chrono::high_resolution_clock::now();
  if (SynchronousMeshDelivery_ &&
      (SynchronousMeshDeliveryApplying_ || SynchronousMeshDelivery_->coord != chunkCoord))
  {
    // An explicit edit must invalidate even a same-coordinate delivery that
    // is currently returning from a binding callback.
    if (const auto *chunk = world.GetChunkManager().GetChunk(chunkCoord))
    {
      if (!TryAdmitSynchronousMesh(*chunk, /*immediate=*/true, /*promote_priority=*/true))
        return;
    }
    InvalidateInFlightMeshBuild(chunkCoord, MeshRevisionBumpReason::InvalidateImmediateRebuild);
    return;
  }
  MeshScheduleBudget::Begin(MeshScheduleBudget::Pass::Immediate, 1);
  if (TryRebuildSynchronousChunk(world, registry, chunkCoord, /*immediate=*/true) !=
      SynchronousRebuildResult::Processed)
    return;
  InvalidateVisibleList();
  LastMeshImmediateMs += std::chrono::duration<double, std::milli>(
                             std::chrono::high_resolution_clock::now() - t0)
                             .count();
  ++LastMeshImmediateCount;
}
void UChunkMeshCache::RebuildChunkLegacy(
    const UBlockWorld &world, UBlockRegistry &registry, glm::ivec3 chunkCoord,
    std::vector<FaceInstance> &chunkInstances)
{
  const UChunk *chunk = world.GetChunkManager().GetChunk(chunkCoord);
  if (!chunk)
  {
    return;
  }
  for (int z = 0; z < CHUNK_SIZE; ++z)
  {
    for (int y = 0; y < CHUNK_SIZE; ++y)
    {
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const glm::ivec3 local(x, y, z);
        const BlockId Id = chunk->GetBlockLocal(local);
        if (!registry.IsSolid(Id))
        {
          continue;
        }
        const glm::ivec3 worldPos(chunkCoord.x * CHUNK_SIZE + x,
                                  chunkCoord.y * CHUNK_SIZE + y,
                                  chunkCoord.z * CHUNK_SIZE + z);
        if (IsFullyEnclosed(world, worldPos))
        {
          continue;
        }
        FaceInstance instance;
        instance.Id = Id;
        instance.model = glm::translate(glm::mat4(1.0f), BlockCenter(worldPos));
        chunkInstances.push_back(instance);
      }
    }
  }
}
bool UChunkMeshCache::TryAdmitSynchronousMesh(const UChunk &chunk, bool immediate,
                                            bool promote_priority)
{
  auto &link = chunk.MeshAdmission;
  if (link.owner == &DeferredSynchronousMeshes)
    return false;
  const glm::ivec3 coord = chunk.GetCoord();
  try
  {
    if (promote_priority || !Dirty.Contains(coord))
      Dirty.MarkDirtyPriority(coord);
    return true;
  }
  catch (const std::bad_alloc &)
  {
    if (Dirty.Contains(coord))
      return true;
    // Each live world has one renderer. Do not take an existing link away
    // from a different cache using the same fixture world.
    if (link.owner)
      throw;
    link.Append(DeferredSynchronousMeshes, chunk);
    if (immediate)
    {
      try
      {
        // Retire any build with pre-edit inputs while the resident section
        // keeps the replacement request.
        InvalidateInFlightMeshBuild(coord, MeshRevisionBumpReason::InvalidateDeferredEdit);
      }
      catch (const std::bad_alloc &)
      {
        // A first source revision can be assigned after Dirty admits the work.
      }
    }
    return false;
  }
}

void UChunkMeshCache::AdmitDeferredSynchronousMeshes(const UBlockWorld &world, int budget)
{
  auto &root = DeferredSynchronousMeshes;
  const auto visits = MeshScheduleBudget::Begin(MeshScheduleBudget::Pass::Deferred, SIZE_MAX, budget);
  for (size_t n = 0; n < visits && !root.Empty(); ++n)
  {
    auto &link = *root.next;
    const auto &chunk = *link.chunk;
    const auto coord = chunk.GetCoord();
    if (world.GetChunkManager().GetChunk(coord) != &chunk)
    {
      link.Unlink();
      continue;
    }
    try
    {
      if (!Dirty.Contains(coord))
        Dirty.MarkDirtyPriority(coord);
    }
    catch (const std::bad_alloc &)
    {
      link.Append(root, chunk);
      break;
    }
    link.Unlink();
  }
}

void UChunkMeshCache::DropDeferredSynchronousMeshes(glm::ivec3 first, int max_y)
{
  auto &root = DeferredSynchronousMeshes;
  for (auto *link = root.next; link != &root;)
  {
    auto *next = link->next;
    const auto coord = link->chunk->GetCoord();
    if (coord.x == first.x && coord.z == first.z && first.y <= coord.y && coord.y <= max_y)
      link->Unlink();
    link = next;
  }
}

void UChunkMeshCache::DropBakedMeshFollowUp(glm::ivec3 first, int max_y)
{
  if (BakedMeshFollowUp_)
  {
    const auto coord = BakedMeshFollowUp_->coord;
    if (coord.x == first.x && coord.z == first.z && first.y <= coord.y && coord.y <= max_y)
      BakedMeshFollowUp_.reset();
  }
}

void UChunkMeshCache::DrainBakedMeshFollowUp(const UBlockWorld &world)
{
  if (!BakedMeshFollowUp_ || ApplyingBakedMeshFollowUp_)
    return;
  ApplyingBakedMeshFollowUp_ = true;
  struct Finish { bool &applying; ~Finish() { applying = false; } } finish{ApplyingBakedMeshFollowUp_};
  using Step = BakedMeshFollowUp::Step;
  try
  {
    while (BakedMeshFollowUp_)
    {
      const auto pending = *BakedMeshFollowUp_;
      const auto coord = pending.coord;
      if (pending.world_epoch != CaptureStore.WorldEpoch() ||
          pending.capture_generation != CaptureStore.CapturePolicyGeneration() ||
          pending.incarnation != ChunkIncarnationAt(world, coord) ||
          pending.publish_count != GetPublishCount(coord))
      {
        BakedMeshFollowUp_.reset();
        return;
      }
      switch (pending.step)
      {
      case Step::FaceDebt:
        NoteFaceDebtOverlayMask(coord, pending.missing_faces);
        break;
      case Step::Demand:
        if (kChunkDemandShadow())
        {
          auto &demand = GetRenderDemandStore();
          const auto revs = GetMeshPublishRevs(coord);
          demand.BindIdentity(coord, pending.world_epoch, pending.incarnation);
          const uint64_t attempt = DemandActiveAttemptId(demand, coord);
          const uint64_t coverage = DemandCoverageGenToPublish(demand, coord);
          demand.NoteInstallResult(coord, InstallResult::Published, revs.geom_rev,
                                   revs.light_rev, attempt, coverage);
          JobStageSpan span{};
          span.cx = coord.x;
          span.cy = coord.y;
          span.cz = coord.z;
          span.stage = JobStage::Published;
          span.outcome = static_cast<uint8_t>(InstallResult::Published);
          span.attempt_id = attempt;
          span.published_rev = revs.geom_rev;
          span.published_light_rev = revs.light_rev;
          span.source_geom_rev = revs.geom_rev;
          span.source_light_rev = revs.light_rev;
          (void)StampChunkRenderDemandTrace(span, demand, coord);
          UJobStageTrace::Note(span);
        }
        break;
      case Step::Boundary:
        NoteBoundaryOverlayPublished(coord, pending.missing_faces);
        break;
      case Step::Coverage:
        if (pending.first_coverage && OnFirstDrawableCoverage)
          OnFirstDrawableCoverage(coord);
        break;
      case Step::LitDrawable:
        if (pending.lit_drawable && OnLitDrawableCommitted)
          OnLitDrawableCommitted(coord);
        break;
      case Step::PackedSuccessor:
        if (pending.keep_packed)
        {
          const bool pending_gpu = IsPendingGpuApply(coord);
          if (pending_gpu && pending.prefer_gpu)
            PreferKickPendingGpuQueued(coord);
          else if (!pending_gpu && !Dirty.Contains(coord) && !HasInflightMeshBuild(coord) &&
                   RemeshAfterApply.count(coord) == 0)
            MarkDirtyPriority(coord);
        }
        break;
      case Step::LitPending:
        if (pending.notify_lit && OnLitPendingNeeded)
          OnLitPendingNeeded(coord);
        BakedMeshFollowUp_.reset();
        return;
      }
      if (BakedMeshFollowUp_)
        BakedMeshFollowUp_->step = static_cast<Step>(static_cast<int>(pending.step) + 1);
    }
  }
  catch (const std::bad_alloc &)
  {
    // The installed mesh owns its draw references. The normal drain retries
    // only the pending notification for this exact publication.
  }
}

UChunkMeshCache::SynchronousRebuildResult UChunkMeshCache::TryRebuildSynchronousChunk(
    const UBlockWorld &world, UBlockRegistry &registry, glm::ivec3 coord,
    bool immediate)
{
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  if (chunk && !TryAdmitSynchronousMesh(*chunk, immediate))
    return SynchronousRebuildResult::DeferredCoordinate;

  bool physical = false;
  try
  {
    // A completion built before an explicit edit must never overwrite it.
    if (immediate)
      InvalidateInFlightMeshBuild(coord, MeshRevisionBumpReason::InvalidateImmediateEdit);
    if (!ConfigureCapturePolicy(world))
      return SynchronousRebuildResult::DeferredBatch;
    physical = CaptureStore.LightInputsPolicy() == MeshLightInputs::PhysicalField;
    if (BakedMeshFollowUp_ || ApplyingBakedMeshFollowUp_)
      return SynchronousRebuildResult::DeferredBatch;
    RebuildChunk(world, registry, coord, physical);
  }
  catch (const std::bad_alloc &)
  {
    if (!Dirty.Contains(coord))
      throw;
    // The original lane, priority and age survive partial mesh construction.
    // The normal scheduler retries without allocating a replacement ticket.
    return SynchronousRebuildResult::DeferredCoordinate;
  }
  if (physical && SynchronousMeshDelivery_)
    DrainSynchronousMeshDelivery(world, registry);
  if (BakedMeshFollowUp_)
    DrainBakedMeshFollowUp(world);
  return SynchronousRebuildResult::Processed;
}

UChunkMeshCache::MeshDeliveryStorage UChunkMeshCache::InspectMeshDeliveryStorage() const
{
  MeshDeliveryStorage out;
  StlSourceStorage slots, prefix, current, suffix, parked, ready_slots, ready_backing, inactive;
  if (ActiveMeshDelivery_)
  {
    const auto &[batch, index] = *ActiveMeshDelivery_;
    out.active_index = index;
    out.local_count = batch.size();
    out.local_capacity = batch.capacity();
    slots.VectorBacking(batch);
    for (size_t i = 0; i < batch.size(); ++i)
    {
      const auto &result = batch[i];
      AddMeshResultBacking(i < index ? prefix : i == index ? current : suffix, result);
      if (i < index)
        out.prefix_payloads += result.batches.capacity() != 0 || !result.crossCenters.empty() ||
                               result.PendingSnapshot || result.ResultCredit;
    }
  }
  out.parked_count = ReturnedMeshResults_.size();
  parked.VectorBacking(ReturnedMeshResults_);
  for (const auto &result : ReturnedMeshResults_)
    AddMeshResultBacking(parked, result);
  if (AsyncBuilder)
    AsyncBuilder->InspectCompletedStorage(
        [&](size_t capacity) {
          out.ready_capacity = capacity;
          ready_slots.Buffer(capacity, sizeof(MeshBuildResult));
        }, [&](const MeshBuildResult &result, bool ready) {
          out.ready_count += ready;
          out.inactive_count += !ready;
          out.ready_credits += ready && result.ResultCredit && result.ResultCredit->Held();
          AddMeshResultBacking(ready ? ready_backing : inactive, result);
        });
  out.slots = slots.bytes;
  out.prefix = prefix.bytes;
  out.current = current.bytes;
  out.suffix = suffix.bytes;
  out.parked = parked.bytes;
  out.ready_slots = ready_slots.bytes;
  out.ready_backing = ready_backing.bytes;
  out.inactive_backing = inactive.bytes;
  return out;
}

void UChunkMeshCache::ObserveMeshDrainPreparation(
    const UAsyncMeshBuilder::DrainPreparationStorage &storage, uint64_t frame) noexcept
{
  if (!storage.prepared)
    return;
  try
  {
    // These publication-thread owners have not changed since preparation.
    // The worker ring and retry table were observed before it under lock.
    const auto retained = InspectPublicationBacking();
    for (const auto &part : {storage.ring_slots, storage.ready_backing, storage.inactive_backing,
                            storage.task_allocator, retained.published_cpu, retained.awaiting_cpu,
                            retained.returned_cpu, retained.synchronous_delivery_cpu,
                            retained.packed_delivery_cpu, retained.gpu_pending_host,
                            retained.capture_cache.backing})
      if (!part.supported || part.overflow)
        return;
    std::ostringstream out;
    out << "{\"schema\":\"mesh-drain-preparation.v1\""
        << ",\"cache\":" << reinterpret_cast<uintptr_t>(this)
        << ",\"world_epoch\":" << CaptureStore.WorldEpoch()
        << ",\"frame_epoch\":" << frame
        << ",\"sample\":" << MeshDrainStorageSamples_ + 1
        << ",\"first_job\":" << storage.first_job
        << ",\"last_job\":" << storage.last_job
        << ",\"preparation\":{\"take\":" << storage.take
        << ",\"stale\":" << storage.stale
        << ",\"staged\":" << storage.staged
        << ",\"result_shell_bytes\":" << sizeof(MeshBuildResult)
        << ",\"terminal_event_bytes\":" << storage.terminal_event_bytes
        << ",\"retry_entries_before\":" << storage.retry_entries
        << ",\"retry_buckets_before\":" << storage.retry_buckets_before
        << ",\"retry_buckets_after\":" << storage.retry_buckets_after
        << ",\"ring_slots\":" << storage.slot_capacity
        << ",\"ring_ready\":" << storage.ready
        << ",\"ring_inactive\":" << storage.inactive
        << ",\"ring_slot_bytes\":" << storage.ring_slots.requested
        << ",\"ring_ready_backing_bytes\":" << storage.ready_backing.requested
        << ",\"ring_inactive_backing_bytes\":" << storage.inactive_backing.requested
        << ",\"job_table_bytes\":" << storage.job_table_bytes
        << ",\"retry_table_bytes\":" << storage.retry_table_bytes
        << ",\"mesh_task_bytes\":" << storage.mesh_task_bytes
        << ",\"mesh_task_allocator_bytes\":" << storage.task_allocator.requested
        << "},\"retained_mesh\":{\"published_cpu_bytes\":" << retained.published_cpu.requested
        << ",\"awaiting_cpu_bytes\":" << retained.awaiting_cpu.requested
        << ",\"returned_cpu_bytes\":" << retained.returned_cpu.requested
        << ",\"synchronous_delivery_cpu_bytes\":" << retained.synchronous_delivery_cpu.requested
        << ",\"packed_delivery_cpu_bytes\":" << retained.packed_delivery_cpu.requested
        << ",\"gpu_pending_cpu_bytes\":" << retained.gpu_pending_host.requested
        << ",\"capture_cache_entries\":" << retained.capture_cache.entries
        << ",\"capture_cache_bytes\":" << retained.capture_cache.backing.requested << "}}";
    CubatariumLogInfo("MeshDrainPreparation", out.str());
    ++MeshDrainStorageSamples_;
    NextMeshDrainSampleFrame_ = frame + 60;
  }
  catch (const std::exception &)
  {
    // The trace never owns the delivery.
  }
}

void UChunkMeshCache::ObserveGpuBatchReadbackStorage(
    const MeshBuildResult &result, size_t old_output_capacity) noexcept
{
  try
  {
    const auto greedy = GreedyCache.find(result.coord);
    const auto legacy = Cache.find(result.coord);
    const bool prior_draw = greedy != GreedyCache.end() && greedy->second.PublishCount &&
        (!greedy->second.batches.empty() || HasCrossInstances(greedy->second.crossCenters));
    auto &count = GpuBatchStorageSampleCounts[prior_draw];
    if (count == 4)
      return;
    StlSourceStorage delivered;
    delivered.VectorBacking(result.batches);
    size_t rectangles = 0;
    for (const auto &batch : result.batches)
    {
      rectangles += batch.indices.size() / 6;
      delivered.VectorBacking(batch.vertices);
      delivered.VectorBacking(batch.indices);
    }
    const auto readback = GpuOpaqueBatchReadbackStorageUpper(rectangles, result.batches.size());
    if (!readback.supported)
      return;

    StlSourceStorage owner, prior;
    owner.Add(sizeof(MeshBuildResult) + sizeof(ChunkMeshSnapshot));
    if (result.ResultCredit)
      owner.Add(sizeof(UPipelineCreditGuard));
    owner.Buffer(old_output_capacity, sizeof(GreedyMeshBatch));
    owner.Hash(result.crossCenters);
    for (const auto &entry : result.crossCenters)
      owner.VectorBacking(entry.second);
    if (greedy != GreedyCache.end())
      AddMeshCpuBacking(prior, greedy->second.batches, greedy->second.crossCenters);
    if (legacy != Cache.end())
      prior.VectorBacking(legacy->second);
    auto joined = readback;
    NameStorageAdd(joined, owner.bytes.requested);
    NameStorageAdd(joined, prior.bytes.requested);
    if (joined.overflow || owner.bytes.overflow || prior.bytes.overflow ||
        delivered.bytes.overflow || delivered.bytes.requested > readback.requested)
      return;
    const auto &snapshot = *result.PendingSnapshot;
    std::ostringstream out;
    out << "{\"schema\":\"gpu-batch-readback-storage.v1\""
        << ",\"cache\":" << reinterpret_cast<uintptr_t>(this)
        << ",\"world_epoch\":" << result.sourceWorldEpoch
        << ",\"capture_generation\":" << result.sourceCaptureGeneration
        << ",\"source_revision\":" << result.sourceRevision
        << ",\"coord\":[" << result.coord.x << ',' << result.coord.y << ',' << result.coord.z << ']'
        << ",\"job_id\":" << result.jobId << ",\"sample\":" << count + 1
        << ",\"prior_draw\":" << (prior_draw ? "true" : "false")
        << ",\"prior_cpu_bytes\":" << prior.bytes.requested
        << ",\"snapshot_bytes\":" << sizeof(snapshot)
        << ",\"result_owners_bytes\":" << owner.bytes.requested
        << ",\"rectangles\":" << rectangles << ",\"materials\":" << result.batches.size()
        << ",\"delivered_bytes\":" << delivered.bytes.requested
        << ",\"readback_upper_bytes\":" << readback.requested
        << ",\"joined_upper_bytes\":" << joined.requested;
    if (ActiveMeshDelivery_ && &ActiveMeshDelivery_->batch[ActiveMeshDelivery_->index] == &result)
    {
      const auto delivery = InspectMeshDeliveryStorage();
      if (delivery.slots.requested < sizeof(MeshBuildResult) ||
          delivery.local_capacity > kMeshDeliveryBatchSize || delivery.prefix_payloads)
        return;
      auto with_delivery = joined;
      // The prior subtotal already owns the active result's inline shell.
      NameStorageAdd(with_delivery, delivery.slots.requested - sizeof(MeshBuildResult));
      for (const auto part : {delivery.prefix, delivery.suffix, delivery.parked,
                              delivery.ready_slots, delivery.ready_backing, delivery.inactive_backing})
      {
        with_delivery.supported &= part.supported;
        with_delivery.overflow |= part.overflow;
        NameStorageAdd(with_delivery, part.requested);
      }
      if (!with_delivery.supported || with_delivery.overflow)
        return;
      out << ",\"delivery\":{\"active_index\":" << delivery.active_index
          << ",\"local_count\":" << delivery.local_count
          << ",\"local_capacity\":" << delivery.local_capacity
          << ",\"parked_count\":" << delivery.parked_count
          << ",\"result_shell_bytes\":" << sizeof(MeshBuildResult)
          << ",\"local_slots_bytes\":" << delivery.slots.requested
          << ",\"prefix_backing_bytes\":" << delivery.prefix.requested
          << ",\"suffix_backing_bytes\":" << delivery.suffix.requested
          << ",\"parked_bytes\":" << delivery.parked.requested
          << ",\"ready_count\":" << delivery.ready_count
          << ",\"ready_capacity\":" << delivery.ready_capacity
          << ",\"ready_credits\":" << delivery.ready_credits
          << ",\"inactive_count\":" << delivery.inactive_count
          << ",\"ring_slots_bytes\":" << delivery.ready_slots.requested
          << ",\"ready_backing_bytes\":" << delivery.ready_backing.requested
          << ",\"inactive_backing_bytes\":" << delivery.inactive_backing.requested
          << ",\"joined_upper_bytes\":" << with_delivery.requested << '}';
    }
    out << '}';
    CubatariumLogInfo("GpuBatchReadbackStorage", out.str());
    ++count;
  }
  catch (const std::exception &)
  {
    // An optional observation does not own the pending delivery.
  }
}

uint8_t UChunkMeshCache::ObserveSynchronousGreedyStorage(
    const ChunkMeshSnapshot &snapshot, const IUChunkMesher *backend,
    const std::vector<GreedyQuad> &quads,
    const std::unordered_map<BlockId, GreedyMeshBatch> &grouping,
    const std::vector<GreedyMeshBatch> &batches,
    const std::unordered_map<BlockId, std::vector<CrossInstanceGpu>> &cross_centers,
    bool physical) noexcept
{
  if (!IsGreedyStorageTraceEnabled() ||
      (quads.empty() && !HasCrossInstances(cross_centers)))
    return 0;
  try
  {
    const auto greedy = GreedyCache.find(snapshot.coord);
    const auto legacy = Cache.find(snapshot.coord);
    const bool same_slice_prior = greedy != GreedyCache.end() && greedy->second.PublishCount &&
        (!greedy->second.batches.empty() || HasCrossInstances(greedy->second.crossCenters));
    const size_t group = 2 * static_cast<size_t>(physical) + static_cast<size_t>(same_slice_prior);
    auto &count = SyncStorageSampleCounts[group];
    if (count == kSyncStorageSamplesPerGroup)
      return 0;

    StlSourceStorage quad_storage, grouping_storage, candidate_storage, prior_storage;
    quad_storage.VectorBacking(quads);
    grouping_storage.Hash(grouping);
    for (const auto &entry : grouping)
    {
      grouping_storage.VectorBacking(entry.second.vertices);
      grouping_storage.VectorBacking(entry.second.indices);
    }
    AddMeshCpuBacking(candidate_storage, batches, cross_centers);
    if (greedy != GreedyCache.end())
      AddMeshCpuBacking(prior_storage, greedy->second.batches, greedy->second.crossCenters);
    if (legacy != Cache.end())
      prior_storage.VectorBacking(legacy->second);
    NameStorageEnvelope geometry{0, true, false};
    for (const auto part : {quad_storage.bytes, grouping_storage.bytes, candidate_storage.bytes})
    {
      geometry.supported &= part.supported;
      geometry.overflow |= part.overflow;
      NameStorageAdd(geometry, part.requested);
    }
    auto combined = geometry;
    combined.supported &= prior_storage.bytes.supported;
    combined.overflow |= prior_storage.bytes.overflow;
    const auto shell = physical ? sizeof(MeshBuildResult) : 0;
    NameStorageAdd(combined, shell);
    NameStorageAdd(combined, prior_storage.bytes.requested);
    if (!combined.supported || combined.overflow)
      return 0;

    const bool stock = !backend || typeid(*backend) == typeid(UCpuGreedyMesher);
    const auto stock_bound = UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper();
    const auto sequence = group * kSyncStorageSamplesPerGroup + count;
    const auto prior_count = GetPublishCount(snapshot.coord);
    std::ostringstream out;
    out << "{\"schema\":\"synchronous-greedy-working-storage.v1\""
        << ",\"cache\":" << reinterpret_cast<uintptr_t>(this)
        << ",\"sample\":" << sequence + 1
        << ",\"coord\":[" << snapshot.coord.x << ',' << snapshot.coord.y << ',' << snapshot.coord.z << ']'
        << ",\"world_epoch\":" << snapshot.sourceWorldEpoch
        << ",\"capture_generation\":" << snapshot.sourceCaptureGeneration
        << ",\"source_revision\":" << snapshot.sourceRevision
        << ",\"prior_publications\":" << prior_count
        << ",\"physical\":" << (physical ? "true" : "false")
        << ",\"same_slice_prior\":" << (same_slice_prior ? "true" : "false")
        << ",\"stock_cpu\":" << (stock ? "true" : "false")
        << ",\"stock_geometry_upper_bytes\":" << (stock && stock_bound.supported ? stock_bound.requested : 0)
        << ",\"snapshot_stack_bytes\":" << sizeof(snapshot)
        << ",\"quads\":" << quads.size() << ",\"batches\":" << batches.size()
        << ",\"quad_bytes\":" << quad_storage.bytes.requested
        << ",\"grouping_bytes\":" << grouping_storage.bytes.requested
        << ",\"candidate_bytes\":" << candidate_storage.bytes.requested
        << ",\"candidate_shell_bytes\":" << shell
        << ",\"prior_cpu_bytes\":" << prior_storage.bytes.requested
        << ",\"joined_requested_bytes\":" << combined.requested << '}';
    CubatariumLogInfo("SynchronousGreedyWorkingStorage", out.str());
    SyncStorageCheckpoints[sequence] = {snapshot.coord, snapshot.sourceWorldEpoch,
                                      snapshot.sourceCaptureGeneration, snapshot.sourceRevision,
                                      prior_count, physical, false};
    ++count;
    return static_cast<uint8_t>(sequence + 1);
  }
  catch (const std::exception &)
  {
    // An optional observation cannot change the pending replacement.
    return 0;
  }
}

void UChunkMeshCache::NoteSynchronousGreedyPublication(
    uint8_t sequence, glm::ivec3 coord, uint64_t world_epoch, uint64_t capture_generation,
    uint64_t revision, bool physical) noexcept
{
  if (!sequence || sequence > SyncStorageCheckpoints.size())
    return;
  try
  {
    const auto mesh = GreedyCache.find(coord);
    if (mesh == GreedyCache.end() || mesh->second.PublishRevs.geom_rev != revision)
      return;
    auto &sample = SyncStorageCheckpoints[sequence - 1];
    if (sample.published || !sample.world_epoch || sample.world_epoch != world_epoch ||
        sample.capture_generation != capture_generation || sample.revision != revision ||
        sample.coord != coord || sample.physical != physical ||
        mesh->second.PublishCount <= sample.prior_count)
      return;
    std::ostringstream out;
    out << "{\"cache\":" << reinterpret_cast<uintptr_t>(this) << ",\"sample\":" << unsigned(sequence)
        << ",\"coord\":[" << coord.x << ',' << coord.y << ',' << coord.z << ']'
        << ",\"world_epoch\":" << world_epoch << ",\"capture_generation\":" << capture_generation
        << ",\"source_revision\":" << revision
        << ",\"publications\":" << mesh->second.PublishCount << '}';
    CubatariumLogInfo("SynchronousGreedyWorkingPublished", out.str());
    sample.published = true;
  }
  catch (const std::exception &)
  {
    // The publication already belongs to the cache.
  }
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

void UChunkMeshCache::InvalidateFluidSurfaceForChunk(glm::ivec3 chunkCoord)
{
  const glm::ivec3 ground(chunkCoord.x, 0, chunkCoord.z);
  FluidSurfaceDirty.insert(ground);
  const bool resets = CpuFluidSurfaceBuild.Ground() == ground;
  if (auto *row = west_wet_progress::ForGround(ground))
  {
    ++row->DirtyInvalidations;
    row->DirtyResets += static_cast<unsigned>(resets);
  }
  if (resets)
  {
    CpuFluidSurfaceBuild.Reset();
  }
  FluidSurfaceCache.erase(ground);
  InvalidateFluidSurfacePackReuseEntry(ground);
}

void UChunkMeshCache::InvalidateFluidSurfaceForColumn(
    glm::ivec3 ground_chunk_coord, bool include_neighbors)
{
  ForEachHorizontalRepairColumn(ground_chunk_coord, include_neighbors,
                               [&](glm::ivec3 ground)
  {
    InvalidateFluidSurfaceForChunk(ground);
  });
}

void UChunkMeshCache::RebuildFluidSurfaceSlice(const UBlockWorld &world,
                                               UBlockRegistry &registry,
                                               glm::ivec3 groundChunkCoord,
                                               int scanHintY)
{
  FluidSurfaceCache[groundChunkCoord] = BuildFluidSurfaceColumnSlice(
      world, registry, groundChunkCoord, scanHintY);
  // A39 P4: keep dirty while PreferGpu Pending incomplete — cold frame Install.
  if (!IsFluidPackPendingPreferGpuRetry(groundChunkCoord))
  {
    FluidSurfaceDirty.erase(groundChunkCoord);
  }
}

const FluidSurfaceColumnSlice *UChunkMeshCache::GetFluidSurfaceSlice(
    const UBlockWorld &world, UBlockRegistry &registry,
    glm::ivec3 groundChunkCoord, int scanHintY)
{
  FluidSurfaceCpuBudget budget;
  const auto step = AdvanceFluidSurfaceSlice(
      world, registry, groundChunkCoord, scanHintY, budget);
  if (step.State == FluidSurfaceSliceState::Completed)
  {
    AcknowledgeFluidSurfaceStaging(groundChunkCoord);
  }
  return step.Slice;
}

FluidSurfaceSliceStep UChunkMeshCache::AdvanceFluidSurfaceSlice(
    const UBlockWorld &world, UBlockRegistry &registry,
    glm::ivec3 groundChunkCoord, int scanHintY, FluidSurfaceCpuBudget &budget)
{
  if (PreferGpuFluidColumnScan())
  {
    CancelCpuFluidSurfaceBuild();
    (void)DrainFluidSummaryCompletionsIntoPackCache(/*max_n=*/4);
    if (FluidSurfaceDirty.count(groundChunkCoord) ||
        !FluidSurfaceCache.count(groundChunkCoord))
    {
      RebuildFluidSurfaceSlice(world, registry, groundChunkCoord, scanHintY);
    }
    const auto it = FluidSurfaceCache.find(groundChunkCoord);
    return it != FluidSurfaceCache.end()
               ? FluidSurfaceSliceStep{FluidSurfaceSliceState::Cached, &it->second}
               : FluidSurfaceSliceStep{};
  }

  const auto active = CpuFluidSurfaceBuild.Ground();
  auto *row = west_wet_progress::ForGround(groundChunkCoord);
  if (row)
    ++row->Offers;
  else if (auto *progress = west_wet_progress::Active)
    ++progress->OtherOffers;
  if (active != groundChunkCoord && !FluidSurfaceDirty.count(groundChunkCoord))
  {
    const auto it = FluidSurfaceCache.find(groundChunkCoord);
    if (it != FluidSurfaceCache.end())
    {
      if (row)
        ++row->Cached;
      return {FluidSurfaceSliceState::Cached, &it->second};
    }
  }
  if (active && *active != groundChunkCoord)
  {
    if (row)
      row->RecordBlocked(*active,CpuFluidSurfaceBuild.ScannedColumns());
    return {};
  }

  // A started cold/dirty tile owns its original scan band until it is serviced.
  // Camera movement alone does not mix its partially read source with a new band.
  if (active)
  {
    scanHintY = CpuFluidSurfaceBuild.ScanHintY();
  }
  const auto *complete = CpuFluidSurfaceBuild.Step(
      world, registry, CaptureStore.WorldEpoch(), groundChunkCoord, scanHintY,
      budget);
  if (!complete)
  {
    FluidSurfaceCache.erase(groundChunkCoord);
    return {};
  }
  try
  {
    const auto installed = FluidSurfaceCache.insert_or_assign(
        groundChunkCoord, *complete);
    // Keep the candidate and any dirty ticket until staging accepts the tile.
    if (row)
      ++row->CacheInstall;
    return {FluidSurfaceSliceState::Completed, &installed.first->second};
  }
  catch (const std::bad_alloc &)
  {
    if (row)
      ++row->CacheRefusal;
    return {};
  }
}

FluidSurfaceCpuBudget *UChunkMeshCache::GetEarlyFluidSurfaceBudget(uint64_t frameEpoch)
{
  return frameEpoch == EarlyFluidSurfaceBudgetFrame && EarlyFluidSurfaceBudget
             ? &*EarlyFluidSurfaceBudget
             : nullptr;
}

FluidSurfaceCpuBudget &UChunkMeshCache::ShareEarlyFluidSurfaceBudget(uint64_t frameEpoch)
{
  if (auto *budget = GetEarlyFluidSurfaceBudget(frameEpoch))
    return *budget;
  EarlyFluidSurfaceBudgetFrame = frameEpoch;
  return EarlyFluidSurfaceBudget.emplace();
}

int UChunkMeshCache::ResumePendingCpuFluidSurfaceScan(const UBlockWorld &world,
                                                     const UBlockRegistry &registry,
                                                     glm::vec3 renderEye,
                                                     uint64_t frameEpoch)
{
  const auto ground = CpuFluidSurfaceBuild.Ground();
  if (!ground || frameEpoch == 0 || PreferGpuFluidColumnScan() ||
      GetEarlyFluidSurfaceBudget(frameEpoch) ||
      CpuFluidSurfaceBuild.ScannedColumns() == CHUNK_SIZE * CHUNK_SIZE)
  {
    return 0;
  }
  const int64_t radius = GetRenderDistanceChunks();
  const int64_t dx = static_cast<int64_t>(ground->x) -
                     FloorDiv(WorldCoordToBlockIndex(renderEye.x), CHUNK_SIZE);
  const int64_t dz = static_cast<int64_t>(ground->z) -
                     FloorDiv(WorldCoordToBlockIndex(renderEye.z), CHUNK_SIZE);
  if (dx < -radius || dx > radius || dz < -radius || dz > radius)
  {
    return 0;
  }

  const auto &deadline = UFrameDeadline::Get();
  const double sharedRemaining = deadline.RemainingMs();
  if (deadline.BudgetMs() <= 0.0 ||
      sharedRemaining < FluidSurfaceCpuBudget::kColumnEstimateMs)
  {
    return 0;
  }

  auto &budget = ShareEarlyFluidSurfaceBudget(frameEpoch);
  auto *progress = west_wet_progress::Active;
  if (progress)
  {
    progress->EarlyGround = *ground;
    progress->EarlyCursorBefore = CpuFluidSurfaceBuild.ScannedColumns();
    progress->EarlySharedRemainingMs = sharedRemaining;
  }
  // Even a full candidate is revalidated and adopted only by the late path.
  (void)CpuFluidSurfaceBuild.Step(world, registry, CaptureStore.WorldEpoch(), *ground,
                                  CpuFluidSurfaceBuild.ScanHintY(), budget, CHUNK_SIZE);
  if (progress)
  {
    progress->EarlyCursorAfter = CpuFluidSurfaceBuild.ScannedColumns();
    progress->EarlyColumns = budget.ColumnsStarted();
  }
  return budget.ColumnsStarted();
}

void UChunkMeshCache::AcknowledgeFluidSurfaceStaging(glm::ivec3 groundChunkCoord)
{
  if (CpuFluidSurfaceBuild.Ground() == groundChunkCoord &&
      CpuFluidSurfaceBuild.ScannedColumns() == CHUNK_SIZE * CHUNK_SIZE)
  {
    FluidSurfaceDirty.erase(groundChunkCoord);
    CpuFluidSurfaceBuild.Reset();
    if (auto *row = west_wet_progress::ForGround(groundChunkCoord))
      ++row->StageAcknowledged;
  }
}

void UChunkMeshCache::CancelCpuFluidSurfaceBuild()
{
  if (const auto ground = CpuFluidSurfaceBuild.Ground())
  {
    FluidSurfaceCache.erase(*ground);
    CpuFluidSurfaceBuild.Reset();
    if (auto *row = west_wet_progress::ForGround(*ground))
      ++row->Cancellations;
  }
}
} // namespace cutum
