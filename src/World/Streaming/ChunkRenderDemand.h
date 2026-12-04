#pragma once

#include "World/Chunks/ChunkManager.h"
#include "World/Diagnostics/JobStageTrace.h"

#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <iterator>
#include <list>
#include <unordered_map>
#include <vector>

namespace cutum
{

/// A31: demand lifecycle writers are production authority.
/// Env CUBA_DEMAND_SHADOW=1 → observe-only (writers skipped at callsites).
inline bool &ChunkDemandAuthorityEnabled()
{
  static bool enabled = []() {
    if (const char *env = std::getenv("CUBA_DEMAND_SHADOW"))
    {
      // CUBA_DEMAND_SHADOW=1 → shadow/observe only (authority OFF).
      return !(env[0] == '1' || env[0] == 't' || env[0] == 'T');
    }
    return true;
  }();
  return enabled;
}

/// Historical name: when true, NoteDemand/Install/Reconcile writers run.
/// A31 default ON (was constexpr false). Prefer ChunkDemandAuthorityEnabled().
inline bool kChunkDemandShadow() { return ChunkDemandAuthorityEnabled(); }

/// A21 P2.7 cutover: when true, column ClearFaceDebt is forbidden (sole writer =
/// per-chunk demand store). Default ON after residual R3 AF evidence path.
/// Rollback: set false or env CUBA_DEMAND_CUTOVER=0 (never leave both cutover ON
/// and column clears active).
/// A37 H2: cutover without authority is forbidden — cutover ⇒ authority ON.
inline bool &ChunkDemandCutoverEnabled()
{
  static bool enabled = []() {
    if (const char *env = std::getenv("CUBA_DEMAND_CUTOVER"))
    {
      return env[0] != '0' && env[0] != '\0';
    }
    return true;
  }();
  // Sole-writer: cutover implies lifecycle authority.
  if (enabled && !ChunkDemandAuthorityEnabled())
  {
    ChunkDemandAuthorityEnabled() = true;
  }
  return enabled;
}

/// True while legacy column FaceDebt clear is still allowed (shadow / pre-cutover).
inline bool ChunkDemandAllowsColumnFaceDebtClear()
{
  return !ChunkDemandCutoverEnabled();
}

enum class DemandResult : uint8_t
{
  NewDemand = 0,
  Coalesced,
  AlreadySatisfied
};

enum class InstallResult : uint8_t
{
  Published = 0,
  RetainedAwaitingSuccessor,
  RejectedRetryable,
  CancelledSuperseded
};

struct ChunkRenderDemandRecord
{
  struct LightSampleLease
  {
    uint64_t id{0};
    uint64_t through_frame{0};
    bool fresh_queued{false};
    uint64_t fresh_generation{0};
  };
  glm::ivec3 coord{};
  uint64_t world_epoch{0};
  uint64_t incarnation{0};
  // Consumer demand only. Physical readiness belongs to SectionLightField.
  LightSampleLease light_sample_lease;
  /// Geometry values are UChunkMeshRevisionRegistry source revisions.
  /// Light values are UChunk light-field revisions; never compare across domains.
  uint64_t desired_geom_rev{0};
  uint64_t desired_light_rev{0};
  uint64_t desired_coverage_gen{0};
  uint64_t published_geom_rev{0};
  uint64_t published_light_rev{0};
  uint64_t published_coverage_gen{0};
  uint64_t last_published_attempt_id{0};
  /// Last successfully computed chunk-light revision, including no-change
  /// results. This is distinct from mesh publication and column LitReady.
  uint64_t settled_light_rev{0};
  uint64_t settled_block_id_rev{0};
  bool has_settled_light{false};
  uint64_t active_attempt_id{0};
  JobStage active_stage{JobStage::Created};
  double last_progress_ms{0.0};
  double attempt_created_ms{0.0};
  /// Last bounded retry time for an unpublished geometry revision that lost
  /// every concrete queue/worker owner. This is an admission cooldown, not
  /// successful stage progress.
  double last_unowned_geometry_retry_ms{0.0};
  uint64_t unowned_geometry_retry_geom_rev{0};
  /// Retry delay depends on whether a concrete owner was admitted.
  double unowned_geometry_retry_cooldown_ms{0.0};
  bool has_active_attempt{false};
  bool retained_awaiting_successor{false};
  /// Optional peer coverage generation per face 0..5.
  uint64_t waiting_peer_gen[6]{};
  /// P2.4 shadow FaceDebt keyed by this chunkXYZ (column mask remains legacy).
  uint8_t face_debt_mask{0};
  /// Face debt caused by this slice's published missing-neighbor overlay.
  /// Kept separate so only a newer publication of this slice can clear it.
  uint8_t overlay_face_debt_mask{0};
  /// Face debt from peer/seam obligations, independent of boundary overlays.
  uint8_t peer_face_debt_mask{0};
  /// Peer and target-light state that last triggered a BoundaryOverlay target
  /// refresh. Retrying against unchanged inputs after every target publication
  /// creates an unbounded desired-geometry revision loop.
  uint8_t overlay_repair_attempted_mask{0};
  uint64_t overlay_repair_peer_incarnation[6]{};
  uint64_t overlay_repair_peer_coverage_gen[6]{};
  uint64_t overlay_repair_target_light_rev[6]{};
  /// Per-slice OpenSky repair lifecycle. A dark slice settles only after a
  /// newer attempt publishes the required light revision for this gate event.
  bool open_sky_repair_pending{false};
  bool open_sky_repair_published{false};
  uint64_t open_sky_repair_event_id{0};
  uint64_t open_sky_repair_target_light_rev{0};
  uint64_t open_sky_repair_baseline_geom_rev{0};
  uint64_t open_sky_repair_baseline_attempt_id{0};
  uint64_t open_sky_repair_baseline_published_attempt_id{0};
  uint64_t open_sky_repair_published_geom_rev{0};
  uint64_t open_sky_repair_published_light_rev{0};
  uint64_t open_sky_repair_published_attempt_id{0};
  // Intrusive coordinates, not extra owning nodes. Rehash-independent;
  // copied records retain links within their independent copied store.
  struct MaintenanceLinks
  {
    glm::ivec3 previous{0};
    glm::ivec3 next{0};
  } maintenance_links;
};

/// A light field can keep its revision after a block ID change. This checks
/// the section's own calculation identity; neighbor/sky proofs are separate.
inline bool
LightSettlementMatchesCurrentChunk(const ChunkRenderDemandRecord *record,
                                   const UChunk *chunk, uint64_t world_epoch)
{
  return record && chunk && record->has_settled_light &&
         record->world_epoch == world_epoch &&
         record->incarnation == chunk->GetIncarnation() &&
         record->settled_block_id_rev == chunk->GetBlockIdRevision() &&
         record->settled_light_rev == chunk->GetLightFieldRevision();
}

/// Per-world section demand state, owned by its mesh service/cache.
/// Main-thread access only; workers receive immutable trace values.
class UChunkRenderDemandStore
{
public:
  UChunkRenderDemandStore() = default;

  ChunkRenderDemandRecord *Find(glm::ivec3 coord);
  const ChunkRenderDemandRecord *Find(glm::ivec3 coord) const;
  ChunkRenderDemandRecord &GetOrCreate(glm::ivec3 coord);
  /// Bind coordinate state to one live world/chunk generation. A mismatch
  /// retires the old attempt and all of its revisions/debts before reuse.
  void BindIdentity(glm::ivec3 coord, uint64_t world_epoch,
                    uint64_t incarnation);
  /// Forget demand state when the corresponding chunk slice is unloaded.
  void Remove(glm::ivec3 coord);
  /// Retire the geometry domain while preserving an independent consumer.
  void RemoveGeometry(glm::ivec3 coord);
  /// World/frame zero are valid. A lease never certifies computed light.
  void RequestLightSample(glm::ivec3 coord, uint64_t world_epoch,
                          uint64_t frame, uint64_t retain_frames = 2);
  bool HasLightSampleDemand(glm::ivec3 coord, uint64_t world_epoch,
                            uint64_t frame) const;
  struct LightSampleDrainStats
  {
    size_t visited{0}, active{0}, expired{0}, stale{0};
    size_t examined{0}, fresh_active{0}, fair_active{0};
  };
  /// Optional work predicate enables fresh/pending and ordinary fairness lanes.
  /// No lane certifies light readiness. At most visit_budget live/expired
  /// requests and 4*visit_budget bookkeeping entries are examined per drain
  /// after one-time lane initialization; callbacks may update this store.
  LightSampleDrainStats DrainLightSampleDemands(
      uint64_t world_epoch, uint64_t frame, size_t visit_budget,
      const std::function<void(glm::ivec3)> &visit,
      const std::function<bool(glm::ivec3)> &needs_work = {});
  size_t GetLightSampleQueueSize() const { return LightSampleQueue_.size(); }
  // Existing producer identity;observing it adds no owner or per-row state.
  uint64_t LightSampleLeaseSerial() const noexcept {return NextLightSampleLeaseId_;}

  /// Raise or coalesce desire. AlreadySatisfied when published meets desired.
  DemandResult NoteDemand(glm::ivec3 coord, uint64_t desired_geom_rev,
                          uint64_t desired_light_rev,
                          uint64_t desired_coverage_gen = 0,
                          double now_ms = 0.0,
                          uint64_t world_epoch = 0,
                          uint64_t incarnation = 0);

  /// Returns false if attempt_id mismatches active or stage regresses.
  bool NoteStageProgress(glm::ivec3 coord, JobStage stage,
                         uint64_t attempt_id = 0, double now_ms = 0.0);

  /// Published with has_active_attempt requires matching non-zero attempt_id.
  /// Stale attempt_id (!= active) is ignored. Coverage advances only when
  /// published_coverage_gen > 0 (or face debt clears — see NoteFaceDebtSatisfied).
  bool NoteInstallResult(glm::ivec3 coord, InstallResult result,
                         uint64_t published_geom_rev = 0,
                         uint64_t published_light_rev = 0,
                         uint64_t attempt_id = 0,
                         uint64_t published_coverage_gen = 0);

  struct UnsatisfiedBreakdown
  {
    int geom{0};
    int light{0};
    int face{0};
    int coverage{0};
    int retain{0};
  };
  /// Counts open obligations by class (a record may increment several).
  UnsatisfiedBreakdown CountUnsatisfiedBreakdown() const;

  /// PERF-0.30 diagnostic: fill up to max_samples open records with the
  /// fields that attribute a frozen stop state (which class blocks and
  /// whether the blocking domain is published). Diagnostic-only.
  struct UnsatisfiedSample
  {
    glm::ivec3 coord{0};
    uint64_t desired_geom{0};
    uint64_t published_geom{0};
    uint64_t desired_light{0};
    uint64_t published_light{0};
    uint64_t desired_coverage{0};
    uint64_t published_coverage{0};
    uint8_t face_debt_mask{0};
    bool retained{false};
    bool orphan{false};
  };
  void SampleUnsatisfiedRecords(int max_samples,
                                std::vector<UnsatisfiedSample> &out) const;

  /// A26 N1: sole path to refresh published_* without InstallResult (shadow sync).
  /// Does not clear active/retain flags — use NoteInstallResult for lifecycle.
  void NotePublishedRevs(glm::ivec3 coord, uint64_t published_geom_rev,
                         uint64_t published_light_rev);
  /// PERF-0.30 reclaim cycle breaker: after repeated re-dirty attempts
  /// produced no publication, the geometry/light desire target has climbed
  /// only through queue-operation revision bumps (mark_dirty_enqueued) with
  /// no content change and no build. Rebase the desired revs to the
  /// published truth so the record stops blocking stop convergence; the
  /// stale-light / halo scans re-raise a real demand when the mesh is
  /// genuinely stale, and the next content change re-mints via NoteDemand.
  /// Cancels a live attempt (it has no admission owner by definition here).
  void RebaseDesiredToPublished(glm::ivec3 coord);
  /// Start or refresh this slice's one repair obligation for an OpenSky event.
  void NoteOpenSkyRepairRequired(glm::ivec3 coord, uint64_t event_id,
                                 uint64_t target_light_rev);
  bool IsOpenSkyRepairPending(glm::ivec3 coord, uint64_t event_id,
                              uint64_t target_light_rev) const;
  bool HasOpenSkyRepairPending(glm::ivec3 coord,
                               uint64_t target_light_rev) const;
  bool IsOpenSkyRepairPublished(glm::ivec3 coord, uint64_t event_id,
                                uint64_t target_light_rev) const;
  bool HasOpenSkyRepairPublished(glm::ivec3 coord,
                                 uint64_t target_light_rev) const;
  /// Record a validated lighting computation for this chunk incarnation.
  void NoteLightCalculationSettled(glm::ivec3 coord, uint64_t world_epoch,
                                   uint64_t incarnation,
                                   uint64_t light_field_rev,
                                   uint64_t block_id_rev);
  /// Emit a watched, timestamped marker for a visual-work lifecycle event
  /// owned outside this store (for example stale-remesh queue/admission).
  void NoteLifecycleEvent(glm::ivec3 coord, DemandTransitionKind kind);
  /// Invalidate settlement when a new relight obligation covers this slice.
  void InvalidateLightCalculationSettlement(glm::ivec3 coord,
                                            uint64_t world_epoch,
                                            uint64_t incarnation);

  /// Face debt keyed by chunkXYZ/face; optional peer coverage generation (P2.4).
  /// peer_gen bumps waiting_peer_gen[f] via max on all set bits (monotonic).
  void NoteFaceDebt(glm::ivec3 chunk_xyz, uint8_t face_mask,
                    uint64_t peer_gen = 0);
  /// Record missing-neighbor faces on this slice's current mesh overlay.
  /// These bits are resolved only by a later publication of this slice.
  void NoteBoundaryOverlayDebt(glm::ivec3 chunk_xyz, uint8_t face_mask);
  /// Replace overlay debt with the mask from a successfully published mesh.
  void NoteBoundaryOverlayPublished(glm::ivec3 chunk_xyz,
                                    uint8_t missing_face_mask);
  /// Return true once per peer incarnation/coverage and target-light revision
  /// while the target still carries the corresponding missing-neighbor face.
  bool CanBeginBoundaryOverlayRepair(glm::ivec3 chunk_xyz, int face,
                                     uint64_t peer_incarnation,
                                     uint64_t peer_coverage_gen,
                                     uint64_t target_light_rev) const;
  bool TryBeginBoundaryOverlayRepair(glm::ivec3 chunk_xyz, int face,
                                     uint64_t peer_incarnation,
                                     uint64_t peer_coverage_gen,
                                     uint64_t target_light_rev);
  /// Clear face bits. peer_gen==0 never clears a face with waiting_peer_gen!=0.
  /// Otherwise clear iff peer_gen >= waiting[f].
  void NoteFaceDebtSatisfied(glm::ivec3 chunk_xyz, uint8_t face_mask,
                             uint64_t peer_gen = 0);

  struct ReconcileStats
  {
    int checked{0};
    int mismatch_desired_vs_published{0};
    int orphan_active{0};
    int retained_awaiting{0};
    /// A40: stalled in-flight reminted to Created (one attempt, no Kick).
    int stalled_reschedule{0};
    /// PERF-0.30: coords whose attempt was cancelled/reminted while the
    /// desired revisions stay ahead of published — the admission owner was
    /// lost, so the caller must re-dirty the chunk into the mesh pipeline.
    /// Bounded; diagnostic and recovery aid, not a work queue.
    std::vector<glm::ivec3> reclaim_coords;
  };
  /// Level check desired vs published; bounded scan for maintenance.
  /// Orphan Created only after grace (attempt_created_ms / last_progress).
  ReconcileStats ReconcileMaintenance(int max_n, double now_ms = 0.0);

  /// Cancel orphan active attempts: Created with no progress past grace.
  int CancelOrphanActiveAttempts(int max_n, double now_ms = 0.0);

  /// Count records where desired != published (incl. coverage/face) and not
  /// Retain-with-live-successor / active.
  int CountUnsatisfiedDemands() const;

  /// After stop: published meets desired (geom/light/coverage), no face debt,
  /// Retain has live successor attempt, no orphan, no stall without progress.
  /// PERF-0.30: optional world-informed loadedness predicate. A coverage
  /// demand blocked only by face debts whose peers are all unloaded cannot
  /// be serviced until a peer loads — with the predicate the caller scopes
  /// such records out of stop convergence; without it the store keeps the
  /// conservative behavior (every open record blocks).
  using PeerLoadedFn = std::function<bool(const glm::ivec3 &peer_coord)>;
  /// PERF-0.30: optional world-informed deferral predicate. A geometry
  /// desire the world currently withholds meshing for (soft-defer empty
  /// placeholder, stand diet) parks instead of blocking stop convergence;
  /// the frontier re-mints it when the deferral lifts.
  using MeshWithheldFn = std::function<bool(const glm::ivec3 &coord)>;
  bool StopConverged(double now_ms = 0.0,
                     const PeerLoadedFn &peer_loaded = {},
                     const MeshWithheldFn &mesh_withheld = {}) const;

  /// PERF-0.30 diagnostic: classify the exact rules that hold stop
  /// convergence back, with sample coords per class. Same classifier as
  /// StopConverged; counts[index] maps to StopBlockerCensus::kNames[index].
  struct StopBlockerCensus
  {
    static constexpr const char *kNames[] = {
        "orphan",       "face_revs_behind", "coverage_unscoped",
        "coverage_serviceable", "coverage_behind", "retain_loop",
        "retain_no_attempt", "no_attempt", "stall"};
    int counts[9]{};
    std::vector<glm::ivec3> samples[9];
  };
  void CountStopBlockers(double now_ms, const PeerLoadedFn &peer_loaded,
                         const MeshWithheldFn &mesh_withheld,
                         StopBlockerCensus &out) const;

private:
  /// Detailed StopBlocker ids for the census (definition in the .cpp):
  /// 1=orphan 2=face_revs_behind 3=coverage_unscoped 4=coverage_serviceable
  /// 5=coverage_behind 6=retain_loop 7=retain_no_attempt 8=no_attempt
  /// 9=stall. 0 = converged/skipped.
  int ClassifyStopBlocker(const ChunkRenderDemandRecord &rec, double now_ms,
                          const PeerLoadedFn &peer_loaded,
                          const MeshWithheldFn &mesh_withheld) const;

public:

  uint64_t AlreadySatisfiedSkipN() const { return AlreadySatisfiedSkipN_; }
  uint64_t CoalesceN() const { return CoalesceN_; }
  uint64_t NewDemandN() const { return NewDemandN_; }
  uint64_t ShadowMismatchN() const { return ShadowMismatchN_; }
  uint64_t RetainSuccessorNoteN() const { return RetainSuccessorNoteN_; }
  void NoteShadowMismatch() { ++ShadowMismatchN_; }

  void Clear();
  size_t Size() const { return Records_.size(); }

  /// A31: orphan grace before Created+no-progress cancels (ms).
  static constexpr double kOrphanGraceMs = 250.0;
  /// Max age of active attempt without progress before StopConverged fails.
  static constexpr double kStallFailMs = 30000.0;

private:
  friend struct ChunkRenderDemandMaintenanceTestAccess;

  struct DemandSnapshot
  {
    uint64_t world_epoch{0};
    uint64_t incarnation{0};
    uint64_t attempt_id{0};
    uint64_t desired_geom_rev{0};
    uint64_t desired_light_rev{0};
    uint64_t desired_coverage_gen{0};
    uint64_t published_geom_rev{0};
    uint64_t published_light_rev{0};
    uint64_t published_coverage_gen{0};
    JobStage stage{JobStage::Created};
    bool has_active_attempt{false};
    bool retained_awaiting_successor{false};
    uint8_t face_debt_mask{0};
  };

  static DemandSnapshot SnapshotDemand(const ChunkRenderDemandRecord &rec);
  static UnsatisfiedBreakdown BreakdownFor(const DemandSnapshot &snapshot);
  void UpdateCachedUnsatisfiedBreakdown(const DemandSnapshot &before,
                                       const DemandSnapshot &after);
  void TraceDemandTransition(glm::ivec3 coord, const DemandSnapshot &before,
                             const ChunkRenderDemandRecord &after,
                             DemandTransitionKind kind,
                             double event_ms = 0.0, uint8_t result = 0);

  static bool CoverageSatisfied(const ChunkRenderDemandRecord &rec,
                                uint64_t desired_coverage_gen);
  static bool PublishedMeetsDesired(const ChunkRenderDemandRecord &rec);

  std::unordered_map<glm::ivec3, ChunkRenderDemandRecord, IVec3Hash> Records_;
  struct LightSampleQueueEntry
  {
    glm::ivec3 coord;
    uint64_t lease_id;
    uint64_t fresh_generation{0};
  };
  // Stable nodes let fresh work move its ordinary fairness ticket in O(1).
  // Rebuild iterator indices on copy rather than aliasing another store.
  struct LightSampleQueue
  {
    using Rows = std::list<LightSampleQueueEntry>;
    Rows rows;
    std::unordered_map<uint64_t, Rows::iterator> positions;
    LightSampleQueue() = default;
    LightSampleQueue(const LightSampleQueue &other)
    {
      for (const auto &entry : other.rows)
        push_back(entry);
    }
    LightSampleQueue(LightSampleQueue &&) noexcept = default;
    LightSampleQueue &operator=(LightSampleQueue &&) noexcept = default;
    LightSampleQueue &operator=(const LightSampleQueue &other)
    {
      if (this != &other)
      {
        LightSampleQueue copy(other);
        rows.swap(copy.rows);
        positions.swap(copy.positions);
      }
      return *this;
    }
    bool empty() const { return rows.empty(); }
    size_t size() const { return rows.size(); }
    const LightSampleQueueEntry &front() const { return rows.front(); }
    bool MoveBack(uint64_t id)
    {
      const auto it = positions.find(id);
      if (it == positions.end())
        return false;
      rows.splice(rows.end(), rows, it->second);
      return true;
    }
    void push_back(LightSampleQueueEntry entry)
    {
      if (MoveBack(entry.lease_id))
        return;
      rows.push_back(entry);
      try { positions.emplace(entry.lease_id, std::prev(rows.end())); }
      catch (...)
      {
        rows.pop_back();
        throw;
      }
    }
    void Erase(uint64_t id)
    {
      const auto it = positions.find(id);
      if (it == positions.end())
        return;
      rows.erase(it->second);
      positions.erase(it);
    }
    void pop_front() { Erase(rows.front().lease_id); }
    void clear()
    {
      positions.clear();
      rows.clear();
    }
  };
  LightSampleQueue LightSampleQueue_;
  std::deque<LightSampleQueueEntry> FreshLightSamples_;
  bool FreshLightService_{false}, PreferFreshLightSample_{true};
  LightSampleDrainStats DrainPrioritizedLightSamples(
      uint64_t world_epoch, uint64_t frame, size_t visit_budget,
      const std::function<void(glm::ivec3)> &visit,
      const std::function<bool(glm::ivec3)> &needs_work);
  uint64_t NextLightSampleLeaseId_{1};
  uint64_t NextAttemptId_{1};
  // Next-to-visit coordinate in an intrusive circular queue. New records
  // append immediately before it, behind all current waiters.
  glm::ivec3 ReconcileCursorCoord_{0};
  bool ReconcileCursorValid_{false};
  uint64_t AlreadySatisfiedSkipN_{0};
  uint64_t CoalesceN_{0};
  uint64_t NewDemandN_{0};
  uint64_t ShadowMismatchN_{0};
  uint64_t RetainSuccessorNoteN_{0};
  UnsatisfiedBreakdown CachedUnsatisfiedBreakdown_{};
};

/// Active attempt id from demand record when has_active_attempt; else 0.
inline uint64_t DemandActiveAttemptId(const UChunkRenderDemandStore &store,
                                      glm::ivec3 coord)
{
  if (const ChunkRenderDemandRecord *rec = store.Find(coord))
  {
    if (rec->has_active_attempt)
    {
      return rec->active_attempt_id;
    }
  }
  return 0;
}

/// A38 R1: when face debt closed and coverage desired, publish desired gen.
inline uint64_t DemandCoverageGenToPublish(const UChunkRenderDemandStore &store,
                                          glm::ivec3 coord)
{
  if (const ChunkRenderDemandRecord *rec = store.Find(coord))
  {
    if (rec->desired_coverage_gen > 0 && rec->face_debt_mask == 0 &&
        rec->published_coverage_gen < rec->desired_coverage_gen)
    {
      return rec->desired_coverage_gen;
    }
  }
  return 0;
}

/// Copy the demand identity and typed desired/published stamps into a stage
/// event. Source stamps belong to the job and must be filled by its caller.
inline bool StampChunkRenderDemandTrace(
    JobStageSpan &span, const UChunkRenderDemandStore &store,
    glm::ivec3 coord)
{
  const ChunkRenderDemandRecord *rec = store.Find(coord);
  if (!rec)
  {
    return false;
  }
  span.incarnation = rec->incarnation;
  span.world_epoch = rec->world_epoch;
  span.desired_geom_rev = rec->desired_geom_rev;
  span.desired_light_rev = rec->desired_light_rev;
  span.published_geom_rev = rec->published_geom_rev;
  span.published_light_rev = rec->published_light_rev;
  span.desired_coverage_gen = rec->desired_coverage_gen;
  span.published_coverage_gen = rec->published_coverage_gen;
  span.face_mask = rec->face_debt_mask;
  return true;
}

} // namespace cutum
