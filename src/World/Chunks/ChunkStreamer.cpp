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

namespace cutum
{

namespace
{

constexpr int kCollisionSyncSubColumnsPerFrame = kStreamerEnsureSyncSubColumns;
constexpr int kTerrainSubColumnsPerChunk = CHUNK_SIZE * CHUNK_SIZE;

bool ChunkAabbIntersectsPlayer(glm::ivec3 chunkCoord, const glm::vec3 &eyePos,
                               const PlayerCapsule &cap)
{
  const float feetY = cap.feetY(eyePos);
  const float px0 = eyePos.x - cap.halfWidth;
  const float px1 = eyePos.x + cap.halfWidth;
  const float py0 = feetY;
  const float py1 = feetY + cap.height;
  const float pz0 = eyePos.z - cap.halfZ();
  const float pz1 = eyePos.z + cap.halfZ();

  const float cx0 = static_cast<float>(chunkCoord.x * CHUNK_SIZE) - 0.5f;
  const float cx1 = static_cast<float>((chunkCoord.x + 1) * CHUNK_SIZE) - 0.5f;
  const float cy0 = static_cast<float>(chunkCoord.y * CHUNK_SIZE) - 0.5f;
  const float cy1 = static_cast<float>((chunkCoord.y + 1) * CHUNK_SIZE) - 0.5f;
  const float cz0 = static_cast<float>(chunkCoord.z * CHUNK_SIZE) - 0.5f;
  const float cz1 = static_cast<float>((chunkCoord.z + 1) * CHUNK_SIZE) - 0.5f;

  return !(px1 <= cx0 || px0 >= cx1 || py1 <= cy0 || py0 >= cy1 || pz1 <= cz0 ||
           pz0 >= cz1);
}

bool TerrainColumnNeedsGeneration(const UBlockWorld &world, int worldX,
                                  int worldZ, int maxWorldY, int minWorldY)
{
  return TerrainColumnNeedsFill(world, worldX, worldZ, maxWorldY, minWorldY);
}

void MarkTerrainColumnMeshDirty(const UChunkStreamer::MarkDirtyFn &markDirtyFn,
                                glm::ivec3 groundCoord,
                                std::unordered_set<glm::ivec3, IVec3Hash>
                                    &seam_remesh_notified)
{
  if (!markDirtyFn)
  {
    return;
  }
  groundCoord.y = 0;
  // A ready column is revisited by collision/load checks every frame. Seam
  // invalidation is needed when terrain changes, not for every readiness hit.
  if (!seam_remesh_notified.insert(groundCoord).second)
  {
    return;
  }
  markDirtyFn(groundCoord);
}

} // namespace

UChunkStreamer::UChunkStreamer(UBlockWorld &world, UBlockRegistry &registry,
                               uint32_t Seed, int baseY, int MaxHeight,
                               int MinHeight)
    : World(world), Registry(registry), RegistryIdentity(registry.GetLifetimeIdentity()), Seed(Seed), BaseY(baseY),
      MinHeight(MinHeight), MaxHeight(MaxHeight)
{
}

void UChunkStreamer::SetWorldFolder(const std::string &path)
{
  if (WorldFolder != path)
    ++TerrainEvidenceRevision;
  WorldFolder = path;
}

void UChunkStreamer::SetCallbacks(LoadChunkFn loadFn, SaveChunkFn saveFn,
                                  MarkDirtyFn markDirtyFn,
                                  GenerateColumnFn generateColumnFn,
                                  UnloadChunkFn unloadFn,bool known_ingress_source)
{
  if(!known_ingress_source)RecordTerrainIngress(std::nullopt);
  OnLoadChunk = std::move(loadFn);
  OnSaveChunk = std::move(saveFn);
  OnMarkDirty = std::move(markDirtyFn);
  OnGenerateColumn = std::move(generateColumnFn);
  OnUnloadChunk = std::move(unloadFn);
}

void UChunkStreamer::SetAsyncCallbacks(RequestAsyncChunkFn requestFn,
                                       IsChunkCommittedFn isCommittedFn,bool known_ingress_source)
{
  if(!known_ingress_source)RecordTerrainIngress(std::nullopt);
  OnRequestAsyncChunk = std::move(requestFn);
  OnIsChunkCommitted = std::move(isCommittedFn);
}

void UChunkStreamer::SetColumnPendingCallback(IsColumnPendingFn fn)
{
  OnIsColumnPending = std::move(fn);
}

void UChunkStreamer::SetColumnPendingLightCallback(IsColumnPendingLightFn fn)
{
  OnIsColumnPendingLight = std::move(fn);
}

void UChunkStreamer::SetGenerationLightingHooks(
    std::function<void(bool)> defer_relight,
    std::function<void(glm::ivec3)> relight_column)
{
  OnSetLightingRelightDeferred = std::move(defer_relight);
  OnRelightTerrainColumn = std::move(relight_column);
}

void UChunkStreamer::NotifyChunkCommitted(glm::ivec3 chunkCoord)
{
  glm::ivec3 ground(chunkCoord.x, 0, chunkCoord.z);
  InvalidateTerrainCompleteCache(ground);
  if (IsTerrainChunkCompleteCached(ground))
  {
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.insert(ground);
  }
  else
  {
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(ground);
  }
}

bool UChunkStreamer::IsTerrainChunkCompleteCached(glm::ivec3 groundCoord) const
{
  if (groundCoord.y != 0)
  {
    groundCoord.y = 0;
  }
  if (World.GetChunkManager().HasUnresolvedTerrainColumnRead(groundCoord))
  {
    if (TerrainCompleteCache.erase(groundCoord))
      ++TerrainEvidenceRevision;
    return false;
  }
  const auto cached = TerrainCompleteCache.find(groundCoord);
  if (cached != TerrainCompleteCache.end())
  {
    return cached->second;
  }
  // R4.5.1: procedurally sealed columns skip O(256×H) NeedsFill scan.
  if (ProcedurallyGenerated.count(groundCoord) &&
      AreTerrainColumnSlicesLoaded(World, groundCoord, MaxHeight,
                                   kNoTerrainChunkSlice, MinHeight))
  {
    ++TerrainEvidenceRevision;
    TerrainCompleteCache.emplace(groundCoord, true);
    return true;
  }
  const bool complete =
      IsTerrainChunkComplete(World, groundCoord, MaxHeight,
                             kNoTerrainChunkSlice, MinHeight);
  ++TerrainEvidenceRevision;
  TerrainCompleteCache.emplace(groundCoord, complete);
  return complete;
}

void UChunkStreamer::InvalidateTerrainCompleteCache(glm::ivec3 groundCoord)
{
  if (groundCoord.y != 0)
  {
    groundCoord.y = 0;
  }
  ++TerrainEvidenceRevision;
  TerrainCompleteCache.erase(groundCoord);
  ColumnGenStates.erase(groundCoord);
  TerrainSeamRemeshNotified.erase(groundCoord);
}

int UChunkStreamer::ChunkHorizontalDistance(glm::ivec3 groundCoord) const
{
  return ChunkChebyshevDistance(groundCoord, LoadPriorityCenter);
}

int UChunkStreamer::ChunkLoadPriorityFor(glm::ivec3 groundCoord) const
{
  ChunkLoadPriorityParams params = PriorityParams;
  if (FrontierLoadAhead)
  {
    // UE-style forward bias under frontier ingress (not hitch Capture).
    params.ViewBiasWeight = std::max(params.ViewBiasWeight, 40);
    params.ViewAheadBonus = std::max(params.ViewAheadBonus, 800);
  }
  int priority = ComputeChunkLoadPriority(groundCoord, LoadPriorityCenter, ViewForwardXz,
                                          params);
  if (CollisionUrgent)
  {
    // Horizontal only: load candidates are ground (y=0); comparing feet cy
    // made the urgent ring dead whenever the player was above cy 0.
    const int dist = ChunkChebyshevDistance(groundCoord, CollisionUrgentCenter);
    if (dist <= CollisionUrgentRadius)
    {
      priority = ApplyCollisionUrgentBias(priority, true);
    }
  }
  return priority;
}

void UChunkStreamer::SetCollisionUrgentRing(glm::ivec3 feet_chunk, int radius_chunks,
                                            bool urgent)
{
  CollisionUrgent = urgent;
  CollisionUrgentCenter = glm::ivec3(feet_chunk.x, 0, feet_chunk.z);
  CollisionUrgentRadius = radius_chunks;
}

bool UChunkStreamer::RingPrerequisitesMet(glm::ivec3 coord,
                                          bool allow_pending_inward)
{
  const int ring = ChunkHorizontalDistance(coord);
  if (ring <= 1)
  {
    return true;
  }
  // NearLoad / hole fill: never call IsTerrainChunkCompleteCached here —
  // neighbor complete misses dominated streamer_update (CB ~130ms).
  if (NearLoadRadius >= 0)
  {
    return true;
  }
  // Only the inward Chebyshev step(s) toward LoadPriorityCenter.
  // Requiring every shorter-ring neighbor in the 8-neighborhood blocked the
  // forward corridor whenever a lateral inner column lagged ("empty roads").
  const int dx = coord.x - LoadPriorityCenter.x;
  const int dz = coord.z - LoadPriorityCenter.z;
  const int adx = std::abs(dx);
  const int adz = std::abs(dz);

  auto inward_ready = [&](glm::ivec3 neighbor) -> bool
  {
    // Do NOT gate on PendingLight / !LitReady. That created idle empty
    // pockets: pending_light stuck ~30, ring_blocked==candidates,
    // stream_loads=0 while wall~14ms. Light is a mesh concern; ring only
    // orders terrain gen/load. Visual SLA uses OnIsColumnPendingLight via
    // WorldStreaming FocusIngressBudget / MemoryBudget (not this gate).
    // Trust ProcedurallyGenerated alone — IsTerrainChunkCompleteCached after
    // invalidate re-scanned whole columns (CB streamer≈130ms).
    if (ProcedurallyGenerated.count(neighbor))
    {
      return true;
    }
    if (OnIsChunkCommitted && OnIsChunkCommitted(neighbor))
    {
      return true;
    }
    if (allow_pending_inward || !RingGateEnabled)
    {
      // Soft: also allow if inward load already queued (prefetch deep corridor).
      return OnIsColumnPending && OnIsColumnPending(neighbor);
    }
    return false;
  };

  if (adx > adz)
  {
    return inward_ready(
        glm::ivec3(coord.x - (dx > 0 ? 1 : -1), 0, coord.z));
  }
  if (adz > adx)
  {
    return inward_ready(
        glm::ivec3(coord.x, 0, coord.z - (dz > 0 ? 1 : -1)));
  }
  // Diagonal equal |dx|==|dz|: either axis step reduces Chebyshev — pass if
  // any inward neighbor is ready (do not require both).
  const glm::ivec3 nx(coord.x - (dx > 0 ? 1 : -1), 0, coord.z);
  const glm::ivec3 nz(coord.x, 0, coord.z - (dz > 0 ? 1 : -1));
  return inward_ready(nx) || inward_ready(nz);
}

void UChunkStreamer::MarkPersistedColumnsFromWorld()
{
  std::unordered_set<glm::ivec3, IVec3Hash> columns;
  World.GetChunkManager().ForEachChunk(
      [&](const UChunk &chunk)
      {
        const glm::ivec3 coord = chunk.GetCoord();
        columns.insert(glm::ivec3(coord.x, 0, coord.z));
      });
  for (const glm::ivec3 &ground : columns)
  {
    InvalidateTerrainSliceEvidence(ground);
    if (IsTerrainChunkCompleteCached(ground))
    {
      ++TerrainEvidenceRevision;
      ProcedurallyGenerated.insert(ground);
    }
  }
}

void UChunkStreamer::ResetForWorldChange()
{
  ProcedurallyGenerated.clear();
  TerrainSeamRemeshNotified.clear();
  ColumnGenStates.clear();
  TerrainCompleteCache.clear();
  ++TerrainEvidenceRevision;
  UnloadColumnSnapshot.clear();
  UnloadScanCursor = 0;
  CompletedUnloadHead = 0;
  CompletedUnloadCount = 0;
  PreferOrdinaryUnload = false;
  KeepShellScanIndex = 0;
  DeferredUnloadSaves.clear();
  DeferredUnloadSaveSet.clear();
  LoadPriorityCenter = glm::ivec3(0);
  CollisionUrgent = false;
  CollisionUrgentCenter = glm::ivec3(0);
  CollisionUrgentRadius = 0;
  NearLoadRadius = -1;
  FrontierLoadAhead = false;
  ShedPrefetchLateral = false;
  SetRequiredDataDomain(glm::ivec3(0), -1, false);
  LastFrameStats.Reset();
  FrameStatsPrimed = false;
}

bool UChunkStreamer::AdvanceTerrainColumnGeneration(glm::ivec3 chunkCoord,
                                                    int max_sub_columns,
                                                    bool only_empty_columns)
{
  if(!TerrainSliceInstallDomain::Addressable({chunkCoord.x,0,chunkCoord.z},CHUNK_SIZE))
  {RecordTerrainIngress(std::nullopt);return false;}
  if (World.GetChunkManager().HasUnresolvedTerrainColumnRead(chunkCoord))
    return false;
  if (!OnGenerateColumn || max_sub_columns <= 0)
  {
    return IsTerrainChunkCompleteCached(chunkCoord);
  }

  ColumnGenState &state = ColumnGenStates[chunkCoord];
  state.onlyEmptyColumns = only_empty_columns;

  bool generated = false;
  int generated_this_call = 0;
  const auto &chunks = World.GetChunkManager();
  const auto terrain_limit = GetTerrainColumnAdmissionLimit();

  if (OnSetLightingRelightDeferred)
  {
    OnSetLightingRelightDeferred(true);
  }

  while (state.cursor < kTerrainSubColumnsPerChunk &&
         generated_this_call < max_sub_columns)
  {
    const int lx = state.cursor % CHUNK_SIZE;
    const int lz = state.cursor / CHUNK_SIZE;
    const int worldX = chunkCoord.x * CHUNK_SIZE + lx;
    const int worldZ = chunkCoord.z * CHUNK_SIZE + lz;
    if (state.onlyEmptyColumns &&
        !TerrainColumnNeedsGeneration(World, worldX, worldZ, MaxHeight,
                                      MinHeight))
    {
      ++state.cursor;
      continue;
    }
    const bool full = chunks.GetResidentTerrainColumnCount() >= terrain_limit &&
                      !(RequiredDataForEntry && RequiredData.Contains(chunkCoord));
    if (!OnGenerateColumn(worldX, worldZ, full))
      break;
    ++state.cursor;
    generated = true;
    ++generated_this_call;
  }

  if (OnSetLightingRelightDeferred)
  {
    OnSetLightingRelightDeferred(false);
  }

  if (!generated && state.cursor >= kTerrainSubColumnsPerChunk)
  {
    ColumnGenStates.erase(chunkCoord);
    // Synchronous world generation writes blocks directly and does not pass
    // through NotifyChunkCommitted. Any earlier false result may therefore be
    // stale once the cursor has examined the full column.
    ++TerrainEvidenceRevision;
    TerrainCompleteCache.erase(chunkCoord);
    const UChunk *existing = World.GetChunkManager().GetChunk(chunkCoord);
    if (existing != nullptr && IsTerrainChunkCompleteCached(chunkCoord))
    {
      ++TerrainEvidenceRevision;
      ProcedurallyGenerated.insert(chunkCoord);
    }
    return IsTerrainChunkCompleteCached(chunkCoord);
  }

  if (!generated)
  {
    return IsTerrainChunkCompleteCached(chunkCoord);
  }

  // Keep the intermediate 32-subcolumn slices cheap. Terrain completeness is
  // only authoritative after the cursor has visited the whole column; before
  // then a previously cached false must not prevent the completion scan.
  if (state.cursor < kTerrainSubColumnsPerChunk)
  {
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(chunkCoord);
    return false;
  }

  ++TerrainEvidenceRevision;
  TerrainCompleteCache.erase(chunkCoord);
  const bool complete = IsTerrainChunkCompleteCached(chunkCoord);
  if (complete)
  {
    ColumnGenStates.erase(chunkCoord);
    if (OnRelightTerrainColumn)
    {
      OnRelightTerrainColumn(chunkCoord);
    }
    MarkTerrainColumnMeshDirty(OnMarkDirty, chunkCoord,
                               TerrainSeamRemeshNotified);
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.insert(chunkCoord);
  }
  else
  {
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(chunkCoord);
  }
  return complete;
}

void UChunkStreamer::SetRequiredDataDomain(glm::ivec3 center,int radius,bool entry_reserve)
{
  const RequiredDataLease next{glm::ivec3(center.x,0,center.z),radius};
  TerrainIngress.BeginTransition(this,World.GetChunkManager(),next,entry_reserve);
  RequiredData=next;RequiredDataForEntry=entry_reserve;
}

TerrainIngressState *UChunkStreamer::PrepareTerrainIngress() noexcept
{
  TerrainIngress.BeginTransition(this,World.GetChunkManager(),RequiredData,RequiredDataForEntry);
  return &TerrainIngress;
}

void UChunkStreamer::RecordTerrainIngress(const std::optional<TerrainColumnRectangle> &source) noexcept
{PrepareTerrainIngress()->Publish(World.GetChunkManager(),source);}

TerrainIngressSource UChunkStreamer::GetTerrainIngressSource() const noexcept
{return TerrainIngress.Read(World.GetChunkManager());}

bool UChunkStreamer::IsTerrainIngressSourceCurrent(const TerrainIngressSource &source) const noexcept
{return source.Complete()&&source.Same(GetTerrainIngressSource());}

size_t UChunkStreamer::GetTerrainColumnAdmissionLimit() const
{
  return GetTerrainColumnAdmissionSourceSnapshot().ordinary_threshold;
}

TerrainColumnAdmissionSource UChunkStreamer::GetTerrainColumnAdmissionSourceSnapshot() const noexcept
{
  // Same actual inputs as the admission consumer, with checked saturation.
  // RequiredData may have a center independent of the ordinary keep ring.
  return TerrainColumnAdmissionSource::Read(this,KeepRenderDistance,UnloadMargin,RequiredData,RequiredDataForEntry);
}

bool UChunkStreamer::IsTerrainColumnAdmissionFull() const
{
  return World.GetChunkManager().GetResidentTerrainColumnCount() >= GetTerrainColumnAdmissionLimit();
}

bool UChunkStreamer::CanAdmitTerrainColumn(glm::ivec3 ground) const
{
  return !IsTerrainColumnAdmissionFull() ||
         (RequiredDataForEntry && RequiredData.Contains(ground)) ||
         World.GetChunkManager().HasResidentTerrainColumn(ground);
}

bool UChunkStreamer::EnsureChunkLoaded(glm::ivec3 chunkCoord, bool forceSync,
                                       bool *out_async_queued)
{
  if (out_async_queued)
  {
    *out_async_queued = false;
  }
  auto note_queued = [&]()
  {
    if (out_async_queued)
    {
      *out_async_queued = true;
    }
  };

  // Column request keys use y=0 independently of their resident section Ys.
  if (chunkCoord.y != 0)
  {
    return false;
  }
  if (!CanAdmitTerrainColumn(chunkCoord) && !(OnIsColumnPending && OnIsColumnPending(chunkCoord)))
    return false;
  const uint64_t demand_id = NewWorldColumnRequestIdForTrace();

  if (World.GetChunkManager().HasUnresolvedTerrainColumnRead(chunkCoord))
  {
    ProcedurallyGenerated.erase(chunkCoord);
    InvalidateTerrainCompleteCache(chunkCoord);
    if (forceSync && OnLoadChunk)
      OnLoadChunk(chunkCoord, demand_id);
    else if (OnRequestAsyncChunk)
    {
      if (OnRequestAsyncChunk(chunkCoord, ChunkLoadPriorityFor(chunkCoord),
                          demand_id)) note_queued();
    }
    else if (OnLoadChunk)
      OnLoadChunk(chunkCoord, demand_id);
    return IsTerrainChunkCompleteCached(chunkCoord);
  }

  // Hole / NearLoad path: skip IsTerrainChunkComplete column scans — one miss
  // was 80ms+ and blew the load budget (CB spike streamer≈83). Async enqueue
  // only outside underfeet; underfeet keeps full Ensure for F2 cold mesh.
  if (!forceSync && AsyncGeneration && OnRequestAsyncChunk && NearLoadRadius >= 0)
  {
    const int dist = std::max(std::abs(chunkCoord.x - LoadPriorityCenter.x),
                              std::abs(chunkCoord.z - LoadPriorityCenter.z));
    if (dist > 1)
    {
      if (ProcedurallyGenerated.count(chunkCoord))
      {
        return true;
      }
      if (OnIsColumnPending && OnIsColumnPending(chunkCoord))
      {
        // The pending callback also refreshes a procedural request's priority
        // as the focus moves. Persistence I/O and saves ignore this request.
        OnRequestAsyncChunk(chunkCoord, ChunkLoadPriorityFor(chunkCoord),
                            demand_id);
        return false;
      }
      if (OnRequestAsyncChunk(chunkCoord, ChunkLoadPriorityFor(chunkCoord),
                          demand_id)) note_queued();
      return false;
    }
  }

  if (OnIsColumnPending && OnIsColumnPending(chunkCoord))
  {
    if (!forceSync && AsyncGeneration && OnRequestAsyncChunk)
    {
      OnRequestAsyncChunk(chunkCoord, ChunkLoadPriorityFor(chunkCoord),
                          demand_id);
    }
    return IsTerrainChunkCompleteCached(chunkCoord);
  }

  const UChunk *existing = World.GetChunkManager().GetChunk(chunkCoord);
  bool clearedPartialDiskLoad = false;
  // Complete columns can end below cy=0. The column key is not a
  // representative geometry section; requiring its residency repeatedly
  // reloads low terrain through the collision/underfeet path.
  if (IsTerrainChunkCompleteCached(chunkCoord))
  {
    // Collision checks revisit the same nine columns every frame. Reusing
    // an existing marker publishes no new evidence for light validation.
    if (ProcedurallyGenerated.insert(chunkCoord).second)
      ++TerrainEvidenceRevision;
    MarkTerrainColumnMeshDirty(OnMarkDirty, chunkCoord,
                               TerrainSeamRemeshNotified);
    return true;
  }
  if (existing != nullptr && !forceSync && AsyncGeneration &&
      OnIsChunkCommitted && OnIsChunkCommitted(chunkCoord))
  {
    if (IsTerrainChunkCompleteCached(chunkCoord))
    {
      ++TerrainEvidenceRevision;
      ProcedurallyGenerated.insert(chunkCoord);
      MarkTerrainColumnMeshDirty(OnMarkDirty, chunkCoord,
                                 TerrainSeamRemeshNotified);
      return true;
    }
    ClearTerrainColumnChunks(World, chunkCoord, MaxHeight, MinHeight);
    // Clearing a partial committed/disk column removes every terrain slice.
    // Drop the completion marker too: Update uses it as its cheap candidate
    // filter, so retaining it would make the now-absent column permanently
    // invisible to reload and leave its neighbors with unresolvable face debt.
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(chunkCoord);
    InvalidateTerrainCompleteCache(chunkCoord);
    if (OnRequestAsyncChunk)
    {
      if (OnRequestAsyncChunk(chunkCoord, ChunkLoadPriorityFor(chunkCoord),
                          demand_id)) note_queued();
    }
    return false;
  }
  if (existing != nullptr && !OnGenerateColumn && !AsyncGeneration)
  {
    return false;
  }

  if (existing == nullptr)
  {
    const auto disk = OnLoadChunk ? OnLoadChunk(chunkCoord, demand_id) : TerrainColumnRead::Absent;
    if (disk == TerrainColumnRead::Pending)
      note_queued();
    if (disk == TerrainColumnRead::Pending || disk == TerrainColumnRead::Deferred)
      return false;
    if (World.GetChunkManager().HasUnresolvedTerrainColumnRead(chunkCoord))
      return false;
    if (disk == TerrainColumnRead::Loaded)
    {
      // The readiness check before the load may have cached an absent column.
      InvalidateTerrainCompleteCache(chunkCoord);
      if (IsTerrainChunkCompleteCached(chunkCoord))
      {
        ++TerrainEvidenceRevision;
        ProcedurallyGenerated.insert(chunkCoord);
        MarkTerrainColumnMeshDirty(OnMarkDirty, chunkCoord,
                                   TerrainSeamRemeshNotified);
        ++LastFrameStats.diskCompleteThisFrame;
        return true;
      }
      ClearTerrainColumnChunks(World, chunkCoord, MaxHeight, MinHeight);
      InvalidateTerrainCompleteCache(chunkCoord);
      clearedPartialDiskLoad = true;
    }
    if (AsyncGeneration && !forceSync && OnRequestAsyncChunk)
    {
      const int priority = ChunkLoadPriorityFor(chunkCoord);
      if (OnRequestAsyncChunk(chunkCoord, priority, demand_id)) note_queued();
      return OnIsChunkCommitted && OnIsChunkCommitted(chunkCoord) &&
             IsTerrainChunkCompleteCached(chunkCoord);
    }
    if (!OnGenerateColumn)
    {
      return false;
    }
  }
  else if (!OnGenerateColumn)
  {
    if (AsyncGeneration && !forceSync && OnRequestAsyncChunk)
    {
      if (OnRequestAsyncChunk(chunkCoord, ChunkLoadPriorityFor(chunkCoord),
                          demand_id)) note_queued();
      return OnIsChunkCommitted && OnIsChunkCommitted(chunkCoord) &&
             IsTerrainChunkCompleteCached(chunkCoord);
    }
    return false;
  }

  if (existing != nullptr && !clearedPartialDiskLoad && !forceSync &&
      AsyncGeneration && OnRequestAsyncChunk &&
      !IsTerrainChunkCompleteCached(chunkCoord))
  {
    ClearTerrainColumnChunks(World, chunkCoord, MaxHeight, MinHeight);
    // Clearing a partial committed/disk column removes every terrain slice.
    // Drop the completion marker too: Update uses it as its cheap candidate
    // filter, so retaining it would make the now-absent column permanently
    // invisible to reload and leave its neighbors with unresolvable face debt.
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(chunkCoord);
    InvalidateTerrainCompleteCache(chunkCoord);
    ColumnGenStates.erase(chunkCoord);
    if (OnRequestAsyncChunk(chunkCoord, ChunkLoadPriorityFor(chunkCoord),
                        demand_id)) note_queued();
    return OnIsChunkCommitted && OnIsChunkCommitted(chunkCoord) &&
           IsTerrainChunkCompleteCached(chunkCoord);
  }

  // H1 SoT 185830 (narrowed after regress): never sync-advance full 256 on
  // Update. Keep budgeted slice — do NOT force async-only here (that left
  // empty/flicker columns while gen lagged). FrameDeadline still preempts
  // the load loop before the next Ensure.
  if (!forceSync && UFrameDeadline::Get().Exhausted())
  {
    return false;
  }

  const bool onlyEmptyColumns = existing != nullptr && !clearedPartialDiskLoad;
  const int sub_column_budget = kCollisionSyncSubColumnsPerFrame;
  return AdvanceTerrainColumnGeneration(chunkCoord, sub_column_budget,
                                        onlyEmptyColumns);
}

bool UChunkStreamer::ShouldKeepChunkLoaded(glm::ivec3 chunkCoord,
                                           glm::ivec3 feetBlockPos,
                                           const glm::vec3 &eyePos,
                                           const PlayerCapsule &cap) const
{
  if (RequiredData.Contains(chunkCoord))
    return true;
  const glm::ivec3 feetChunk = UChunkManager::WorldToChunk(feetBlockPos);

  for (int dx = -1; dx <= 1; ++dx)
  {
    for (int dy = -1; dy <= 1; ++dy)
    {
      for (int dz = -1; dz <= 1; ++dz)
      {
        if (chunkCoord == feetChunk + glm::ivec3(dx, dy, dz))
        {
          return true;
        }
      }
    }
  }

  const int dx = std::abs(chunkCoord.x - feetChunk.x);
  const int dz = std::abs(chunkCoord.z - feetChunk.z);
  const int horizDist = std::max(dx, dz);
  if (horizDist <= KeepRenderDistance + UnloadMargin)
  {
    return true;
  }

  if (ChunkAabbIntersectsPlayer(chunkCoord, eyePos, cap))
  {
    return true;
  }

  return false;
}

int UChunkStreamer::EnsureDataColumns(const std::vector<glm::ivec3> &columns,
                                      int budget)
{
  return AdmitRequiredDataColumns(
      columns, budget, [this](glm::ivec3 coord)
      { return IsTerrainChunkCompleteCached(coord); }, [this](glm::ivec3 coord)
      { return OnIsColumnPending && OnIsColumnPending(coord); },
      [this](glm::ivec3 coord)
      {
        bool queued = false;
        const bool complete = EnsureChunkLoaded(coord, false, &queued);
        LastFrameStats.asyncQueuedThisFrame += queued ? 1 : 0;
        LastFrameStats.loadsThisFrame += complete ? 1 : 0;
      });
}

bool UChunkStreamer::IsPositionInActiveRing(const glm::vec3 &worldPos,
                                            glm::ivec3 feetBlockPos,
                                            const glm::vec3 &eyePos,
                                            const PlayerCapsule &cap) const
{
  if (!Enabled)
  {
    return true;
  }
  const glm::ivec3 blockPos = WorldPosToBlock(worldPos);
  const glm::ivec3 groundChunk =
      UChunkManager::WorldToChunk(glm::ivec3(blockPos.x, 0, blockPos.z));
  return ShouldKeepChunkLoaded(groundChunk, feetBlockPos, eyePos, cap);
}

void UChunkStreamer::EnsureCollisionChunks(glm::ivec3 feetBlockPos)
{
  if (!Enabled)
  {
    return;
  }

  const glm::ivec3 feetChunk = UChunkManager::WorldToChunk(feetBlockPos);
  LoadPriorityCenter = glm::ivec3(feetChunk.x, 0, feetChunk.z);
  const glm::ivec3 groundCenter(feetChunk.x, 0, feetChunk.z);

  for (int dx = -1; dx <= 1; ++dx)
  {
    for (int dz = -1; dz <= 1; ++dz)
    {
      if (dx == 0 && dz == 0)
      {
        continue;
      }
      const glm::ivec3 coord(groundCenter.x + dx, 0, groundCenter.z + dz);
      EnsureChunkLoaded(coord, false);
    }
  }

  const bool centerReady = EnsureChunkLoaded(groundCenter, false);
  if (!centerReady && OnGenerateColumn)
  {
    EnsureChunkLoaded(groundCenter, true);
  }
}

bool UChunkStreamer::IsCollisionReady(glm::ivec3 feetBlockPos,
                                      int radiusChunks) const
{
  return IsCollisionRingReady(World, feetBlockPos, radiusChunks);
}

void UChunkStreamer::Update(glm::ivec3 cameraBlockPos, const glm::vec3 &eyePos,
                            const PlayerCapsule &cap)
{
  if (!Enabled)
  {
    return;
  }

  if (!FrameStatsPrimed)
  {
    LastFrameStats.Reset();
  }
  FrameStatsPrimed = false;

  const glm::ivec3 centerChunk = UChunkManager::WorldToChunk(cameraBlockPos);
  const glm::ivec3 feetBlockPos =
      WorldPosToBlock(glm::vec3(eyePos.x, cap.feetY(eyePos) + 0.01f, eyePos.z));
  const glm::ivec3 feetChunk = UChunkManager::WorldToChunk(feetBlockPos);
  LoadPriorityCenter = glm::ivec3(feetChunk.x, 0, feetChunk.z);
  const glm::ivec3 loadCenter = LoadPriorityCenter;

  std::vector<glm::ivec3> toLoad;
  // When NearLoadRadius is set (holes / underfeet), only scan that ring —
  // building+sorting full VisualRD² still cost ~150ms on hole frames (CB).
  const int scan_radius =
      NearLoadRadius >= 0
          ? std::min(VisualRenderDistance, NearLoadRadius)
          : (MaxLoadOpsPerFrame <= 2
                 ? std::min(VisualRenderDistance, 4)
                 : VisualRenderDistance);
  toLoad.reserve(static_cast<size_t>((2 * scan_radius + 1) *
                                     (2 * scan_radius + 1)));
  for (int cx = loadCenter.x - scan_radius; cx <= loadCenter.x + scan_radius;
       ++cx)
  {
    for (int cz = loadCenter.z - scan_radius; cz <= loadCenter.z + scan_radius;
         ++cz)
    {
      const glm::ivec3 coord(cx, 0, cz);
      // Trust ProcedurallyGenerated — IsTerrainChunkCompleteCached here caused
      // full-column scans on cache misses across the whole RD (CB streamer spikes).
      if (ProcedurallyGenerated.count(coord) &&
          !World.GetChunkManager().HasUnresolvedTerrainColumnRead(coord))
      {
        continue;
      }
      toLoad.push_back(coord);
    }
  }
  std::sort(toLoad.begin(), toLoad.end(),
            [this](const glm::ivec3 &a, const glm::ivec3 &b)
            {
              return ChunkLoadPriorityFor(a) < ChunkLoadPriorityFor(b);
            });

  const auto update_t0 = std::chrono::steady_clock::now();
  // Soft stop after any completed op; hard stop at 2× even with loadOps==0 so a
  // single EnsureChunkLoaded cannot stack forever (CB streamer≈83 on holes).
  // Allow one cold attempt between soft and hard when still loadOps==0.
  // H1 SoT 185830: also honor FrameDeadline (UpdateStreaming BeginFrame budget).
  const double load_budget_ms = MaxLoadOpsPerFrame <= 2 ? 4.0 : 8.0;
  const double load_hard_ms = load_budget_ms * 2.0;
  int loadOps = 0;
  for (const glm::ivec3 &coord : toLoad)
  {
    ++LastFrameStats.loadCandidates;
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - update_t0)
            .count();
    if (StreamerLoadLoopShouldBreak(UFrameDeadline::Get().Exhausted(), loadOps,
                                    MaxLoadOpsPerFrame, elapsed_ms,
                                    load_budget_ms, load_hard_ms))
    {
      break;
    }
    if (NearLoadRadius >= 0)
    {
      const int dist = std::max(std::abs(coord.x - LoadPriorityCenter.x),
                                std::abs(coord.z - LoadPriorityCenter.z));
      if (dist > NearLoadRadius)
      {
        ++LastFrameStats.nearLoadSkipped;
        continue;
      }
    }
    if (NearLoadRadius < 0 && !RingPrerequisitesMet(coord))
    {
      ++LastFrameStats.ringGateBlocked;
      continue;
    }
    bool async_queued = false;
    if (EnsureChunkLoaded(coord, false, &async_queued))
    {
      LastFrameStats.loadedCoords.push_back(coord);
      ++LastFrameStats.loadsThisFrame;
      ++loadOps;
    }
    else if (async_queued)
    {
      // Count async requests toward the per-frame budget — previously only
      // completed columns counted, so MaxLoadOps never tripped and telemetry
      // showed stream_loads=0 while flying into empty space.
      ++LastFrameStats.asyncQueuedThisFrame;
      ++loadOps;
    }
  }

  // Unload moved to UnloadPass (timed separately under FrameDeadline).
}

} // namespace cutum
