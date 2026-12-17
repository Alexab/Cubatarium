#pragma once
#include "World/Streaming/BoundarySpatialDomain.h"
#include "World/Streaming/ColumnCoordinatorRecordDomain.h"
#include "World/Streaming/ColumnRelitRecordDomain.h"
#include "World/Streaming/SeaSeamRemeshPolicy.h"

namespace cutum
{
// Read on the world thread before each operation. Retained entries belong
// to separate containers, even when their section coordinates coincide.
struct BoundaryOwnerDomain
{
  using Spatial = BoundarySpatialDomain;
  using Bounds = Spatial::Bounds;

  static std::optional<Bounds> Relit(const LitApplyPlan &plan, glm::ivec2 col,
                                     glm::ivec3 ground)
  {
    if (!ColumnRelitRecordDomain::PlanSupported(plan, col, ground)) return std::nullopt;
    Bounds result{};
    for (const auto *list : {&plan.mark_dirty_priority, &plan.mark_dirty,
                             &plan.prefer_kick_gpu, &plan.request_raa})
    {
      const uint64_t n = list->size();
      const auto next = Spatial::Add(result, {n != 0, n, n});
      if (!next) return std::nullopt;
      result = *next;
    }
    // All four lists are scoped to one XZ. Repeated entries still cost visits.
    result.columns = result.visits != 0;
    return result;
  }

  template<class Cache>
  static const auto &DirtyOwner(const Cache &cache) { return cache.Dirty; }

  template<class Cache>
  static std::optional<glm::ivec3> SyncKey(const Cache &cache)
  {
    if (cache.SynchronousMeshDelivery_) return cache.SynchronousMeshDelivery_->coord;
    return std::nullopt;
  }

  template<class Cache, class World, class Mode, class Policy>
  static bool StableMeshPolicy(const Cache &cache,const World &world,Mode full,Mode flat,
                               Policy physical,Policy baked)
  {
    const auto expected=cache.Render.GreedyMeshing && cache.PrepareRenderLight &&
        cache.Render.Lighting==full && world.GetLightingConfigurationIdentity()!=uint64_t(flat)
        ? physical : baked;
    return !cache.PendingKeepDirtyCancellation_ && !cache.CpuSettingsRetirementPending_ &&
        !cache.PackedSettingsRetirementPending_ && cache.CaptureStore.LightInputsPolicy()==expected;
  }

  template<class Cache>
  static std::array<size_t,8> CancellationOwners(const Cache &cache) noexcept
  {
    return {cache.ActiveMeshSourceRevision.size(),cache.PendingCaptureSet_.size(),
            cache.PendingCaptureReady_.size(),cache.GeometryAwaitingLight_.size(),
            cache.ReturnedMeshResults_.size(),size_t(bool(cache.SynchronousMeshDelivery_)),
            cache.PendingGpuApplies.size(),size_t(cache.HasGpuDeliveryOwner())};
  }

  // A priority request can add an unqueued pin only for one of these
  // owners. Dirty's existing keys and both pin sets are charged separately.
  // Read before a batch of priority calls, not across worker transfers.
  template<class Cache>
  static std::array<size_t,8> PriorityOwners(const Cache &cache) noexcept
  {
    return {cache.RemeshAfterApply.size(),cache.ActiveMeshSourceRevision.size(),
            cache.PublishedLightRefreshPending_.size(),size_t(bool(cache.SynchronousMeshDelivery_)),
            cache.GetGpuExtractInFlightCount(),cache.GetPendingGpuAppliesCount(),
            cache.PendingCaptureSet_.size(),cache.PendingCaptureReady_.size()};
  }

  // Predecessors that can transfer a key into Dirty during one rebuild.
  // The held callback cap only bounds refreshes. Every held section can
  // become eligible for its own transfer during spawn quiescence.
  template<class Cache>
  static std::array<size_t, 13> RebuildQueues(const Cache &cache) noexcept
  {
    return {cache.ActiveMeshSourceRevision.size(), cache.RemeshAfterApply.size(),
            cache.PendingMeshDependencyInvalidations_.size(), cache.PendingStaleLightRemeshes_.size(),
            cache.PublishedLightRefreshQueue_.size(), cache.GreedyCache.size(),
            cache.SoftDeferHeld.size(), cache.RemeshDeferredRing_.size(),
            cache.PendingCaptureSet_.size(), cache.PendingCaptureReady_.size(),
            cache.GeometryAwaitingLight_.size(), cache.ReturnedMeshResults_.size(),
            cache.EnterTerminalHeld.size()};
  }

  struct Retained
  {
    uint64_t dependencies{}, stale{}, demand{}, queued{}, membership{}, seams{};
    std::optional<uint64_t> Entries() const noexcept
    {
      uint64_t sum = 0;
      for (auto count : {dependencies, stale, demand, queued, membership, seams})
      {
        if (count > UINT64_MAX - sum) return std::nullopt;
        sum += count;
      }
      return sum;
    }
  };

  struct Input
  {
    const void *world{}, *coordinator{};
    uint64_t epoch{}, queue_epoch{}, peer_incarnation{}, target_incarnation{};
    uint64_t desired{}, published{}, attempted_peer{}, attempted_coverage{};
    unsigned mask{}, attempted{};
    Retained retained;
    Spatial::Drain drain;
    uint64_t peer_light_notes{}, peer_record_calls{};
    uint64_t scan_columns{}, scan_sections{}, scan_neighbors{}, healed{};
    uint64_t horizontal{}, vertical{}, coalesce_calls{}, seam_sections{};
  };

  template<class World>
  static std::optional<Input> Read(World &world, glm::ivec3 target, int face,
                                    glm::ivec3 publisher, int budget)
  {
    auto *stream = world.GetStreamingService();
    if (!stream || face < 0 || face >= 6) return std::nullopt;
    const auto &owner = stream->GetEmergeCoordinator();
    const auto peer = OffsetChunkForRepair(target, ChunkMeshFaceNeighborDelta(face));
    if (!peer) return std::nullopt;
    auto &cache = world.GetMeshService().GetCache();
    auto &demand = world.GetRenderDemandStore();
    auto &chunks = world.GetBlockWorld().GetChunkManager();
    const auto drain = Spatial::FaceDrain(owner, budget);
    const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const auto region = TryRepairFocusEnvelope(world.GetEffectiveRenderDistance(), focus);
    const auto &settings = world.GetProceduralSettings();
    if (!drain || !region || settings.MinHeight > settings.MaxHeight) return std::nullopt;
    Input v{};
    v.world = &world;
    v.coordinator = &owner;
    v.epoch = cache.GetCaptureStore().WorldEpoch();
    v.queue_epoch = owner.FaceDebtWorldEpoch_;
    v.retained = {cache.PendingMeshDependencyInvalidations_.size(),
                  cache.PendingStaleLightRemeshes_.size(), demand.Size(), drain->retained,
                  owner.PendingFaceDebtRepairSet_.size(), owner.SeaSeamRemeshCoalesceCols.size()};
    if (!v.retained.Entries()) return std::nullopt;
    // A replacement may still own the old queue until ResetFaceDebtEpoch.
    // Include it conservatively. Only same-epoch inputs can authorize work.
    v.drain = *drain;
    v.peer_light_notes = 6 * drain->attempts;
    v.peer_record_calls = 3 * v.peer_light_notes;
    if (const auto *p = chunks.GetChunk(*peer)) v.peer_incarnation = p->GetIncarnation();
    if (const auto *t = chunks.GetChunk(target)) v.target_incarnation = t->GetIncarnation();
    if (const auto *rec = demand.Find(target))
    {
      v.desired = rec->desired_coverage_gen;
      v.published = rec->published_coverage_gen;
      v.mask = rec->face_debt_mask;
      v.attempted = rec->overlay_repair_attempted_mask;
      v.attempted_peer = rec->overlay_repair_peer_incarnation[face];
      v.attempted_coverage = rec->overlay_repair_peer_coverage_gen[face];
    }
    // A failed dirty admission does not increment healed. Coalescing precedes
    // admission, so it needs the entire seven-slice scan, even at cap four.
    const uint64_t side = 2 * std::min(region->radius, 4) + 1;
    v.scan_columns = side * side;
    v.scan_sections = v.scan_columns * 7;
    v.scan_neighbors = v.scan_sections * 4;
    v.healed = std::min<uint64_t>(8, v.scan_sections);
    for (const auto delta : ColumnCoordinatorRecordDomain::Horizontal)
      if (OffsetChunkForRepair(publisher, delta)) ++v.horizontal;
    for (int dy : {-1, 1})
      if (OffsetChunkForRepair(publisher, {0, dy, 0})) ++v.vertical;
    // One first-coverage and one first-drawable callback per projection.
    v.coalesce_calls = 2 * v.horizontal;
    // Cover both eye bands without probing fluid or changing gameplay.
    for (const auto context : {SeaSeamEyeContext::AirNearFluid, SeaSeamEyeContext::Underwater})
    {
      int low{}, high{};
      if (!TrySeaSeamRemeshYRangeForPublisher(settings.SeaLevel, CHUNK_SIZE,
              settings.MaxHeight, publisher.y, context, low, high, settings.MinHeight))
        return std::nullopt;
      const auto band = Spatial::Seamed(publisher, low, high, false);
      v.seam_sections = std::max(v.seam_sections, v.horizontal * band.sections);
    }
    return v;
  }
};
}
