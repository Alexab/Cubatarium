#ifndef CHUNKSTREAMER_H
#define CHUNKSTREAMER_H

#include "Creatures/Player/PlayerCapsule.h"
#include "World/Chunks/ChunkLoadPriority.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/TerrainIngressSource.h"
#include "World/IO/ChunkStorageTypes.h"
#include "World/Math/BlockTypes.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

class UBlockRegistry;
class UBlockWorld;
class UCore;

/// H1 SoT 185830: EnsureChunkLoaded never advances a full 256-subcol column in
/// one Sync Update slice — budget matches collision sync.
inline constexpr int kStreamerEnsureSyncSubColumns = 32;

/// Load-loop stop before EnsureChunkLoaded (unit-tested with FrameDeadline).
inline bool StreamerLoadLoopShouldBreak(bool frame_deadline_exhausted,
                                        int load_ops, int max_load_ops,
                                        double elapsed_ms, double soft_ms,
                                        double hard_ms)
{
  if (frame_deadline_exhausted)
  {
    return true;
  }
  if (load_ops >= max_load_ops)
  {
    return true;
  }
  if (elapsed_ms >= soft_ms && load_ops > 0)
  {
    return true;
  }
  if (elapsed_ms >= hard_ms)
  {
    return true;
  }
  return false;
}

struct StreamingFrameStats
{
  void Reset()
  {
    loadsThisFrame = 0;
    unloadsThisFrame = 0;
    savesThisFrame = 0;
    unloadCandidatesThisFrame = 0;
    unloadVetoesThisFrame = 0;
    unloadActiveWorkInvalidatedThisFrame = 0;
    asyncQueuedThisFrame = 0;
    diskCompleteThisFrame = 0;
    genCommitThisFrame = 0;
    ringGateBlocked = 0;
    nearLoadSkipped = 0;
    loadCandidates = 0;
    loadedCoords.clear();
    unloadedCoords.clear();
  }

  int loadsThisFrame{0};
  int unloadsThisFrame{0};
  int savesThisFrame{0};
  int unloadCandidatesThisFrame{0};
  int unloadVetoesThisFrame{0};
  int unloadActiveWorkInvalidatedThisFrame{0};
  /// Async column requests issued this frame (EnsureChunkLoaded queued work).
  int asyncQueuedThisFrame{0};
  /// Era25: sync Ensure completed via OnLoadChunk (disk-hit honesty).
  int diskCompleteThisFrame{0};
  /// Era25: async gen commits applied this frame (scheduler Tick).
  int genCommitThisFrame{0};
  /// Candidates that failed RingPrerequisitesMet this frame.
  int ringGateBlocked{0};
  /// Candidates skipped by NearLoadRadius clamp.
  int nearLoadSkipped{0};
  int loadCandidates{0};
  std::vector<glm::ivec3> loadedCoords;
  std::vector<glm::ivec3> unloadedCoords;
};

class UChunkStreamer
{
  friend struct CooperativeTerrainHandoffSourceProbe;
  friend struct TerrainCreatorGenerationContextProbe;
  friend class UWorldStreaming;
  friend class UChunkUnloadScheduler;
  friend class UChunkPrefetchPolicy;
public:
  UChunkStreamer(const UChunkStreamer &) = delete;
  UChunkStreamer &operator=(const UChunkStreamer &) = delete;
  using LoadChunkFn = std::function<TerrainColumnRead(glm::ivec3, uint64_t demand_id)>;
  using SaveChunkFn = std::function<void(glm::ivec3)>;
  using MarkDirtyFn = std::function<void(glm::ivec3)>;
  using UnloadChunkFn = std::function<void(glm::ivec3)>;
  /// Return false to refuse unload this frame (chunks stay loaded).
  using UnloadColumnFn = std::function<bool(glm::ivec3 ground, int max_cy)>;
  /// False defers this sample without advancing its generation cursor.
  using GenerateColumnFn = std::function<bool(int x, int z, bool terrainAtCapacity)>;
  using RequestAsyncChunkFn =
      std::function<bool(glm::ivec3, int priority, uint64_t demand_id)>;
  using IsChunkCommittedFn = std::function<bool(glm::ivec3)>;
  using IsColumnPendingFn = std::function<bool(glm::ivec3)>;
  /// True while column awaits first light before mesh (visual hole).
  using IsColumnPendingLightFn = std::function<bool(glm::ivec3)>;

  UChunkStreamer(UBlockWorld &world, UBlockRegistry &registry, uint32_t Seed,
                 int baseY, int MaxHeight, int MinHeight);

  void SetWorldFolder(const std::string &path);
  void SetCallbacks(LoadChunkFn loadFn, SaveChunkFn saveFn,
                    MarkDirtyFn markDirtyFn, GenerateColumnFn generateColumnFn,
                    UnloadChunkFn unloadFn = nullptr,bool known_ingress_source = false);
  void SetAsyncGeneration(bool enabled) { AsyncGeneration = enabled; }
  void SetAsyncCallbacks(RequestAsyncChunkFn requestFn,
                         IsChunkCommittedFn isCommittedFn,bool known_ingress_source = false);
  void SetColumnPendingCallback(IsColumnPendingFn fn);
  void SetColumnPendingLightCallback(IsColumnPendingLightFn fn);
  void SetGenerationLightingHooks(std::function<void(bool)> defer_relight,
                                  std::function<void(glm::ivec3)> relight_column);
  /// When >= 0, Update/Prefetch only load within Chebyshev radius of load center.
  /// Negative = unlimited (default). Collision-urgent feet loads ignore this.
  void SetNearLoadRadius(int radius_chunks)
  {
    NearLoadRadius = radius_chunks;
  }
  void NotifyChunkCommitted(glm::ivec3 chunkCoord);
  // Invalidate only the derived answer. Generation, seam notifications and
  // light publication still belong to their normal commit paths.
  void InvalidateTerrainSliceEvidence(glm::ivec3 ground) const
  {
    ground.y = 0;
    ++TerrainEvidenceRevision;
    TerrainCompleteCache.erase(ground);
  }
  void MarkPersistedColumnsFromWorld();
  /// Clears all per-world residency/completeness caches and queues when
  /// replacing or resetting the world so stale evidence cannot leak across
  /// worlds while preserving callbacks and render/streaming configuration.
  void ResetForWorldChange();
  void SetRenderDistance(int chunks)
  {
    VisualRenderDistance = std::max(1, chunks);
    KeepRenderDistance =
        std::max(VisualRenderDistance, VisualRenderDistance + KeepPrefetchMargin);
  }
  void SetVisualRenderDistance(int chunks)
  {
    VisualRenderDistance = std::max(1, chunks);
  }
  void SetKeepPrefetchMargin(int margin)
  {
    KeepPrefetchMargin = std::max(0, margin);
    KeepRenderDistance =
        std::max(VisualRenderDistance, VisualRenderDistance + KeepPrefetchMargin);
  }
  void SetKeepRenderDistance(int chunks)
  {
    KeepRenderDistance = std::max(VisualRenderDistance, chunks);
  }
  int GetVisualRenderDistance() const { return VisualRenderDistance; }
  int GetKeepRenderDistance() const { return KeepRenderDistance; }
  size_t GetTerrainColumnAdmissionLimit() const;
  TerrainColumnAdmissionSource GetTerrainColumnAdmissionSourceSnapshot() const noexcept;
  bool IsTerrainColumnAdmissionSourceCurrent(const TerrainColumnAdmissionSource &source) const noexcept
  {return source.supported&&source.Same(GetTerrainColumnAdmissionSourceSnapshot());}
  bool IsTerrainColumnAdmissionFull() const;
  void SetRequiredDataDomain(glm::ivec3 center, int radius, bool entry_reserve = false);
  TerrainIngressSource GetTerrainIngressSource() const noexcept;
  bool IsTerrainIngressSourceCurrent(const TerrainIngressSource &source) const noexcept;
  TerrainIngressState *PrepareTerrainIngress() noexcept;
  void RecordTerrainIngress(const std::optional<TerrainColumnRectangle> &source) noexcept;
  const RequiredDataLease *GetEntryTerrainReserve() const
  { return RequiredDataForEntry ? &RequiredData : nullptr; }
  void ClearEntryTerrainReserve() { SetRequiredDataDomain(RequiredData.center,RequiredData.radius,false); }
  int GetAsyncRequestRetentionRadius(glm::ivec3 origin) const
  {
    return RequiredData.RetentionRadiusAround(
        origin,
        std::max(VisualRenderDistance, KeepRenderDistance + UnloadMargin));
  }
  void SetMaxTerrainHeight(int height) { MaxHeight = height; }
  void SetMinTerrainHeight(int height) { MinHeight = height; }
  void SetEnabled(bool enabled) { Enabled = enabled; }
  bool IsEnabled() const { return Enabled; }
  void SetMaxLoadOpsPerFrame(int value) { MaxLoadOpsPerFrame = value; }
  void SetMaxKeepPrefetchOpsPerFrame(int value)
  {
    MaxKeepPrefetchOpsPerFrame = std::max(0, value);
  }
  void SetMaxUnloadOpsPerFrame(int value)
  {
    MaxUnloadOpsPerFrame = value;
    EffectiveUnloadOpsPerFrame = value;
  }
  void SetUnloadColumnCallback(UnloadColumnFn fn)
  {
    OnUnloadColumn = std::move(fn);
  }
  // A hint only: the unload callback still owns snapshot validation.
  void NoteUnloadSaveCompleted(glm::ivec3 ground);
  void NoteColumnSaveQueued() { ++LastFrameStats.savesThisFrame; }
  void NoteUnloadActiveWorkInvalidated()
  {
    ++LastFrameStats.unloadActiveWorkInvalidatedThisFrame;
  }
  void SetEffectiveUnloadOpsPerFrame(int value)
  {
    EffectiveUnloadOpsPerFrame = value;
  }
  void SetViewForward(glm::vec3 forward_xz) { ViewForwardXz = forward_xz; }
  /// Era25 I-F5: under frontier_pressure, prefer view-forward load-ahead
  /// (widen PrefetchAhead beyond NearLoad clamp; stronger view bias).
  void SetFrontierLoadAhead(bool enabled) { FrontierLoadAhead = enabled; }
  /// Prior-lit ring: skip PrefetchAhead ±1 lateral under soft FM/relight debt.
  void SetShedPrefetchLateral(bool enabled) { ShedPrefetchLateral = enabled; }
  void SetRingGateEnabled(bool enabled) { RingGateEnabled = enabled; }
  void SetCollisionUrgentRing(glm::ivec3 feet_chunk, int radius_chunks,
                              bool urgent);

  bool IsPositionInActiveRing(const glm::vec3 &worldPos, glm::ivec3 feetBlockPos,
                            const glm::vec3 &eyePos,
                            const PlayerCapsule &cap) const;

  /// Load chunks around feet for collision — no save/unload.
  void EnsureCollisionChunks(glm::ivec3 feetBlockPos);
  /// Bounded data-only requests for light/mesh consumer halos during loading.
  /// Reuses normal asynchronous load/generation ownership; never unloads.
  int EnsureDataColumns(const std::vector<glm::ivec3> &columns, int budget);
  bool IsCollisionReady(glm::ivec3 feetBlockPos, int radiusChunks) const;

  /// Full streaming pass after Movement: load (unload is separate pass).
  void Update(glm::ivec3 cameraBlockPos, const glm::vec3 &eyePos,
              const PlayerCapsule &cap);
  /// Reset the per-frame counters before early maintenance and load passes.
  void BeginFrameStats()
  {
    LastFrameStats.Reset();
    FrameStatsPrimed = true;
  }
  bool HasDeferredUnloadSaves() const { return !DeferredUnloadSaves.empty(); }
  /// SoT 210431: unload pass timed separately from Update (FrameDeadline).
  void UnloadPass(glm::ivec3 cameraBlockPos, const glm::vec3 &eyePos,
                  const PlayerCapsule &cap);
  /// Drain deferred save+unload queue (mode U-D) within the caller's frame budget.
  void DrainDeferredUnloadSaves(glm::ivec3 feetBlockPos,
                                const glm::vec3 &eyePos,
                                const PlayerCapsule &cap, int max_ops);
  void PrefetchAhead(glm::ivec3 feet_chunk, glm::vec3 view_forward_xz,
                     float movement_speed, float speed_threshold,
                     int *out_ops = nullptr);
  void PrefetchKeepShell(glm::ivec3 feet_chunk, int max_ops,
                         int *out_ops = nullptr);

  const StreamingFrameStats &GetLastFrameStats() const
  {
    return LastFrameStats;
  }

  /// Cached terrain-column complete (invalidated on commit). R4.5.1 public for
  /// Refresh / UpdateStreaming camera-complete reuse. Const: fills mutable cache.
  bool IsTerrainChunkCompleteCached(glm::ivec3 groundCoord) const;
  uint64_t GetTerrainEvidenceRevision() const
  {
    return TerrainEvidenceRevision;
  }
  uint64_t GetTerrainEvidenceIdentity() const
  {
    return TerrainEvidenceIdentity;
  }

private:
  friend void RunTerrainSaveFailureProbe(UCore &core);
  bool EnsureChunkLoaded(glm::ivec3 chunkCoord, bool forceSync = false,
                         bool *out_async_queued = nullptr);
  bool CanAdmitTerrainColumn(glm::ivec3 ground) const;
  bool AdvanceTerrainColumnGeneration(glm::ivec3 chunkCoord, int max_sub_columns,
                                      bool only_empty_columns);
  void InvalidateTerrainCompleteCache(glm::ivec3 groundCoord);
  void UnloadDistantChunks(glm::ivec3 centerChunk, glm::ivec3 feetBlockPos,
                           const glm::vec3 &eyePos, const PlayerCapsule &cap);
  bool ShouldKeepChunkLoaded(glm::ivec3 chunkCoord, glm::ivec3 feetBlockPos,
                             const glm::vec3 &eyePos,
                             const PlayerCapsule &cap) const;
  int ChunkHorizontalDistance(glm::ivec3 groundCoord) const;
  int ChunkLoadPriorityFor(glm::ivec3 groundCoord) const;
  /// Inward ring gate. When allow_pending_inward, a queued/pending neighbor
  /// counts as ready (used by PrefetchAhead so deep steps are not stuck
  /// waiting for commit of the previous step).
  bool RingPrerequisitesMet(glm::ivec3 coord,
                            bool allow_pending_inward = false);

  UBlockWorld &World;
  UBlockRegistry &Registry;
  std::weak_ptr<const void> RegistryIdentity;
  uint32_t Seed;
  int BaseY;
  int MinHeight;
  int MaxHeight;
  RequiredDataLease RequiredData;
  bool RequiredDataForEntry{false};
  TerrainIngressState TerrainIngress;
  int VisualRenderDistance{4};
  int KeepRenderDistance{6};
  int KeepPrefetchMargin{2};
  int UnloadMargin{1};
  int MaxLoadOpsPerFrame{4};
  int MaxKeepPrefetchOpsPerFrame{2};
  int MaxUnloadOpsPerFrame{2};
  int EffectiveUnloadOpsPerFrame{2};
  bool Enabled{true};
  std::string WorldFolder;

  LoadChunkFn OnLoadChunk;
  SaveChunkFn OnSaveChunk;
  MarkDirtyFn OnMarkDirty;
  UnloadChunkFn OnUnloadChunk;
  UnloadColumnFn OnUnloadColumn;
  GenerateColumnFn OnGenerateColumn;
  RequestAsyncChunkFn OnRequestAsyncChunk;
  IsChunkCommittedFn OnIsChunkCommitted;
  IsColumnPendingFn OnIsColumnPending;
  IsColumnPendingLightFn OnIsColumnPendingLight;
  std::function<void(bool)> OnSetLightingRelightDeferred;
  std::function<void(glm::ivec3)> OnRelightTerrainColumn;
  bool AsyncGeneration{false};
  bool RingGateEnabled{false};
  int NearLoadRadius{-1};
  bool CollisionUrgent{false};
  glm::ivec3 CollisionUrgentCenter{0};
  int CollisionUrgentRadius{0};
  glm::vec3 ViewForwardXz{0.0f, 0.0f, 1.0f};
  bool FrontierLoadAhead{false};
  bool ShedPrefetchLateral{false};
  ChunkLoadPriorityParams PriorityParams;

  std::unordered_set<glm::ivec3, IVec3Hash> ProcedurallyGenerated;
  /// Columns whose current terrain revision already triggered the broad seam
  /// remesh. Cleared whenever a chunk commit invalidates terrain completeness.
  std::unordered_set<glm::ivec3, IVec3Hash> TerrainSeamRemeshNotified;
  struct ColumnGenState
  {
    int cursor{0};
    bool onlyEmptyColumns{false};
  };
  std::unordered_map<glm::ivec3, ColumnGenState, IVec3Hash> ColumnGenStates;
  inline static std::atomic<uint64_t> NextTerrainEvidenceIdentity{1};
  uint64_t TerrainEvidenceIdentity{NextTerrainEvidenceIdentity.fetch_add(1)};
  mutable uint64_t TerrainEvidenceRevision{0};
  mutable std::unordered_map<glm::ivec3, bool, IVec3Hash> TerrainCompleteCache;
  glm::ivec3 LoadPriorityCenter{0};
  StreamingFrameStats LastFrameStats;
  /// Amortized unload scan cursor into last columns snapshot.
  std::vector<glm::ivec3> UnloadColumnSnapshot;
  size_t UnloadScanCursor{0};
  // Fixed storage. Overflow leaves the receipt for the ordinary scan.
  std::array<glm::ivec3, 256> CompletedUnloadColumns{};
  size_t CompletedUnloadHead{0}, CompletedUnloadCount{0};
  bool PreferOrdinaryUnload{false};
  /// Amortized keep-shell annulus cursor (packed cx,cz relative scan index).
  int KeepShellScanIndex{0};
  /// U-D: save+unload deferred when Exhausted mid-pass.
  std::deque<glm::ivec3> DeferredUnloadSaves;
  std::unordered_set<glm::ivec3, IVec3Hash> DeferredUnloadSaveSet;
  bool FrameStatsPrimed{false};
};

} // namespace cutum

#endif
