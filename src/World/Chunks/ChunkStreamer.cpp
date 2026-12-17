#include "World/Chunks/ChunkStreamer.h"
#include "World/Diagnostics/FlightColumnEdits.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "App/Platform/Log.h"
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

bool IsStreamerUnloadTraceEnabled()
{
  const char *value = std::getenv("CUBA_STREAMER_UNLOAD_TRACE");
  return value && value[0] == '1';
}

void LogStreamerUnloadPhase(const char *phase, glm::ivec3 ground,
                            const std::string &details)
{
  const std::string message =
      std::string("phase=") + phase + " coord=(" +
      std::to_string(ground.x) + ",0," + std::to_string(ground.z) + ") " +
      details;
  CubatariumLogInfo("StreamerUnloadPhase", message);
}

// A cursor/deferred coordinate is only a scheduling hint. Another unload can
// retire its data before it is visited; saving that absence would cause
// persistence to classify the column as incomplete and delete its disk copy.
bool HasTerrainUnloadAuthority(const UBlockWorld &world, glm::ivec3 ground,
                               int min_cy, int max_cy)
{
  if (world.GetChunkManager().HasUnresolvedTerrainColumnRead(ground))
    return false;
  bool geometry = false;
  bool decoded_data = false;
  bool decoded_profile = true;
  for (int cy = min_cy; cy <= max_cy; ++cy)
  {
    const glm::ivec3 slice(ground.x, cy, ground.z);
    geometry |= world.GetChunkManager().HasChunk(slice);
    const bool decoded =
        world.GetChunkManager().HasDecodedTerrainSlice(slice);
    decoded_data |= decoded;
    decoded_profile &= decoded;
  }
  if (decoded_profile)
    return true;
  if (!geometry)
    return false;
  // One geometry holder is not completion authority for a partial disk load.
  // Scan before deciding: decoded AIR may occur above that holder, while
  // decoded non-AIR may occur below cy=0. Preserve both and local edits until
  // the ordinary column-completion contract permits saving them together.
  if (decoded_data)
    return IsTerrainChunkComplete(world, ground,
                                  (max_cy + 1) * CHUNK_SIZE - 1,
                                  kNoTerrainChunkSlice, min_cy * CHUNK_SIZE);
  // Legacy procedural-only partial columns retain their existing cleanup
  // contract. Replacing that contract requires explicit producer receipts.
  return true;
}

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

  return px0 <= cx1 && px1 >= cx0 && py0 <= cy1 && py1 >= cy0 && pz0 <= cz1 &&
         pz1 >= cz0;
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
    if (IsTerrainChunkCompleteCached(ground))
    {
      ++TerrainEvidenceRevision;
      ProcedurallyGenerated.insert(ground);
    }
  }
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
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.insert(chunkCoord);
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
    TraceFlightColumnEdit("clear_committed", chunkCoord, World.GetChunkManager());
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
      TraceFlightColumnEdit("clear_disk", chunkCoord, World.GetChunkManager());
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
    TraceFlightColumnEdit("clear_async", chunkCoord, World.GetChunkManager());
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

void UChunkStreamer::NoteUnloadSaveCompleted(glm::ivec3 ground)
{
  const auto capacity = CompletedUnloadColumns.size();
  if (CompletedUnloadCount == capacity)
  {
    TraceChunkResidency("hint_full", ground, ground, CompletedUnloadCount, &World.GetChunkManager());
    return;
  }
  ground.y = 0;
  for (size_t i = 0; i < CompletedUnloadCount; ++i)
    if (CompletedUnloadColumns[(CompletedUnloadHead + i) % capacity] == ground)
    {
      TraceChunkResidency("hint_duplicate", ground, ground, i, &World.GetChunkManager());
      return;
    }
  TraceChunkResidency("hint_push", ground, ground, CompletedUnloadCount, &World.GetChunkManager());
  CompletedUnloadColumns[(CompletedUnloadHead + CompletedUnloadCount) % capacity] = ground;
  ++CompletedUnloadCount;
}

void UChunkStreamer::UnloadDistantChunks(glm::ivec3 /*centerChunk*/,
                                         glm::ivec3 feetBlockPos,
                                         const glm::vec3 &eyePos,
                                         const PlayerCapsule &cap)
{
  // ForEachChunk over resident set is O(chunks) — skip entirely when budget is 0
  // (was still scanning then breaking; CB wall_no_holes streamer≈100ms+).
  if (EffectiveUnloadOpsPerFrame <= 0)
  {
    return;
  }
  const int mode = URuntimeTuning::Get().UnloadAmortizeMode;
  if (UnloadModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
  {
    return;
  }
  const glm::ivec3 feetChunk = UChunkManager::WorldToChunk(feetBlockPos);
  const int limit = KeepRenderDistance + UnloadMargin;
  const int minCy = FloorDiv(MinHeight, CHUNK_SIZE);
  const int maxCy = FloorDiv(MaxHeight, CHUNK_SIZE);
  const int player_cy_min =
      UChunkManager::WorldToChunk(glm::ivec3(0, static_cast<int>(cap.feetY(eyePos)), 0))
          .y;
  const int player_cy_max =
      UChunkManager::WorldToChunk(glm::ivec3(0, static_cast<int>(eyePos.y), 0)).y;
  const int keep_cy_min = std::max(minCy, player_cy_min - 1);
  const int keep_cy_max = std::min(maxCy, player_cy_max + 1);

  const bool use_cursor = UnloadModeUsesScanCursor(mode) || IsTerrainColumnAdmissionFull();
  const bool trace_unload = IsStreamerUnloadTraceEnabled();
  if (!use_cursor || UnloadColumnSnapshot.empty() ||
      UnloadScanCursor >= UnloadColumnSnapshot.size())
  {
    const auto snapshot_started = std::chrono::steady_clock::now();
    const UChunkManager &chunk_manager = World.GetChunkManager();
    UnloadColumnSnapshot.clear();
    UnloadColumnSnapshot.reserve(chunk_manager.GetResidentTerrainColumnCount());
    chunk_manager.ForEachTerrainDataColumn(
        [&](const glm::ivec3 &ground)
        { UnloadColumnSnapshot.push_back(ground); });
    std::sort(UnloadColumnSnapshot.begin(), UnloadColumnSnapshot.end(),
              [](const glm::ivec3 &a, const glm::ivec3 &b)
              {
                if (a.x != b.x)
                {
                  return a.x < b.x;
                }
                return a.z < b.z;
              });
    UnloadScanCursor = 0;
    if (trace_unload)
    {
      LogStreamerUnloadPhase(
          "snapshot_rebuild", glm::ivec3(0),
          "duration_ms=" +
              std::to_string(std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() -
                                 snapshot_started)
                                 .count()) +
              " resident_chunks=" +
              std::to_string(chunk_manager.GetResidentChunkCount()) +
              " resident_columns=" +
              std::to_string(UnloadColumnSnapshot.size()));
    }
  }

  int unloadOps = 0;
  const int unload_limit = EffectiveUnloadOpsPerFrame;
  const size_t scan_budget =
      use_cursor ? static_cast<size_t>(kUnloadScanBudgetPerFrame)
                 : UnloadColumnSnapshot.size();
  size_t scanned = 0;
  std::unordered_set<glm::ivec3, IVec3Hash> savedColumns;

  auto try_unload_column = [&](const glm::ivec3 &ground, const char *path) -> bool
  {
    const auto candidate_started = std::chrono::steady_clock::now();
    if (UnloadModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
    {
      return false;
    }
    const int dx = std::abs(ground.x - feetChunk.x);
    const int dz = std::abs(ground.z - feetChunk.z);
    if (std::max(dx, dz) <= limit || RequiredData.Contains(ground))
    {
      return true; // scanned ok, not a candidate
    }

    if (!HasTerrainUnloadAuthority(World, ground, minCy, maxCy))
      return true;

    bool keepColumn = false;
    for (int cy = keep_cy_min; cy <= keep_cy_max; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      if (!World.GetChunkManager().HasChunk(slice))
      {
        continue;
      }
      if (ShouldKeepChunkLoaded(slice, feetBlockPos, eyePos, cap))
      {
        keepColumn = true;
        break;
      }
    }
    if (keepColumn)
    {
      return true;
    }
    ++LastFrameStats.unloadCandidatesThisFrame;

    if (UnloadModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
    {
      if (UnloadModeDefersSave(mode) &&
          DeferredUnloadSaveSet.insert(ground).second)
      {
        DeferredUnloadSaves.push_back(ground);
      }
      return false;
    }

    if (OnUnloadColumn)
    {
      const auto unload_callback_started = std::chrono::steady_clock::now();
      TraceChunkResidency(path, ground, ground, CompletedUnloadCount, &World.GetChunkManager());
      const bool unload_allowed = OnUnloadColumn(ground, maxCy);
      const double unload_callback_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - unload_callback_started)
              .count();
      if (trace_unload)
      {
        LogStreamerUnloadPhase(
            unload_allowed ? "column_callback" : "column_callback_veto",
            ground, "duration_ms=" + std::to_string(unload_callback_ms) +
                        " candidate_preflight_ms=" +
                        std::to_string(std::chrono::duration<double,
                                                             std::milli>(
                                           unload_callback_started -
                                           candidate_started)
                                           .count()));
      }
      if (!unload_allowed)
      {
        ++LastFrameStats.unloadVetoesThisFrame;
        // Count a veto as the frame's bounded unload attempt. Otherwise the
        // scan keeps saving every active column without evicting any of them.
        ++unloadOps;
        return true;
      }
    }

    if (OnSaveChunk && savedColumns.insert(ground).second)
    {
      const auto save_callback_started = std::chrono::steady_clock::now();
      OnSaveChunk(ground);
      if (trace_unload)
      {
        LogStreamerUnloadPhase(
            "save_callback", ground,
            "duration_ms=" +
                std::to_string(std::chrono::duration<double, std::milli>(
                                   std::chrono::steady_clock::now() -
                                   save_callback_started)
                                   .count()));
      }
      ++LastFrameStats.savesThisFrame;
    }

    const auto remove_chunks_started = std::chrono::steady_clock::now();
    int removed_slices = 0;
    for (int cy = minCy; cy <= maxCy; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      if (!World.GetChunkManager().HasLoadedTerrainSlice(slice))
      {
        continue;
      }
      World.GetChunkManager().RemoveChunk(slice);
      if (OnUnloadChunk && !OnUnloadColumn)
      {
        OnUnloadChunk(slice);
      }
      LastFrameStats.unloadedCoords.push_back(slice);
      ++LastFrameStats.unloadsThisFrame;
      ++removed_slices;
    }
    if (trace_unload)
    {
      LogStreamerUnloadPhase(
          "chunk_remove", ground,
          "duration_ms=" +
              std::to_string(std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() -
                                 remove_chunks_started)
                                 .count()) +
              " removed_slices=" + std::to_string(removed_slices) +
              " max_cy=" + std::to_string(maxCy));
    }
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(ground);
    InvalidateTerrainCompleteCache(ground);
    DeferredUnloadSaveSet.erase(ground);
    ++unloadOps;
    return true;
  };

  // Spend at most one existing scan slot on a completed write. Alternate
  // with the cursor when a single attempt can consume the whole pass.
  glm::ivec3 revisited(0);
  bool used_hint = false;
  if (CompletedUnloadCount && scan_budget && unload_limit > 0 &&
      (!PreferOrdinaryUnload || (unload_limit > 1 && scan_budget > 1)))
  {
    revisited = CompletedUnloadColumns[CompletedUnloadHead];
    CompletedUnloadHead = (CompletedUnloadHead + 1) % CompletedUnloadColumns.size();
    --CompletedUnloadCount;
    ++scanned;
    used_hint = true;
    PreferOrdinaryUnload = true;
    TraceChunkResidency("hint_pop", revisited, revisited, CompletedUnloadCount, &World.GetChunkManager());
    if (!try_unload_column(revisited, "attempt_hint"))
      return;
  }
  while (unloadOps < unload_limit && scanned < scan_budget &&
         UnloadScanCursor < UnloadColumnSnapshot.size())
  {
    if (UnloadModeRespectsExhausted(mode) && UFrameDeadline::Get().Exhausted())
    {
      break;
    }
    const glm::ivec3 ground = UnloadColumnSnapshot[UnloadScanCursor++];
    ++scanned;
    if (used_hint && ground == revisited)
      continue;
    PreferOrdinaryUnload = false;
    if (!try_unload_column(ground, "attempt_cursor"))
    {
      break;
    }
  }
}

void UChunkStreamer::UnloadPass(glm::ivec3 cameraBlockPos, const glm::vec3 &eyePos,
                                const PlayerCapsule &cap)
{
  if (!Enabled)
  {
    return;
  }
  const glm::ivec3 feetBlockPos =
      WorldPosToBlock(glm::vec3(eyePos.x, cap.feetY(eyePos) + 0.01f, eyePos.z));
  const glm::ivec3 loadCenter =
      glm::ivec3(UChunkManager::WorldToChunk(feetBlockPos).x, 0,
                 UChunkManager::WorldToChunk(feetBlockPos).z);
  (void)cameraBlockPos;
  const int unload_mode = URuntimeTuning::Get().UnloadAmortizeMode;
  if ((MaxLoadOpsPerFrame > 2 || unload_mode >= kUnloadAmortizeUD || IsTerrainColumnAdmissionFull()) &&
      EffectiveUnloadOpsPerFrame > 0)
  {
    UnloadDistantChunks(loadCenter, feetBlockPos, eyePos, cap);
  }
}

void UChunkStreamer::DrainDeferredUnloadSaves(glm::ivec3 feetBlockPos,
                                               const glm::vec3 &eyePos,
                                               const PlayerCapsule &cap,
                                               int max_ops)
{
  if (max_ops <= 0 || DeferredUnloadSaves.empty())
  {
    return;
  }
  if (UFrameDeadline::Get().Exhausted())
  {
    return;
  }
  const int minCy = FloorDiv(MinHeight, CHUNK_SIZE);
  const int maxCy = FloorDiv(MaxHeight, CHUNK_SIZE);
  const glm::ivec3 feetChunk = UChunkManager::WorldToChunk(feetBlockPos);
  const int limit = KeepRenderDistance + UnloadMargin;
  const int player_cy_min = UChunkManager::WorldToChunk(
                                glm::ivec3(0, static_cast<int>(cap.feetY(eyePos)), 0))
                                .y;
  const int player_cy_max =
      UChunkManager::WorldToChunk(glm::ivec3(0, static_cast<int>(eyePos.y), 0))
          .y;
  const int keep_cy_min = std::max(minCy, player_cy_min - 1);
  const int keep_cy_max = std::min(maxCy, player_cy_max + 1);
  int ops = 0;
  while (ops < max_ops && !DeferredUnloadSaves.empty())
  {
    if (UFrameDeadline::Get().Exhausted())
    {
      break;
    }
    const glm::ivec3 ground = DeferredUnloadSaves.front();
    DeferredUnloadSaves.pop_front();
    DeferredUnloadSaveSet.erase(ground);
    ++LastFrameStats.unloadCandidatesThisFrame;

    if (RequiredData.Contains(ground) ||
        std::max(std::abs(ground.x - feetChunk.x),
                 std::abs(ground.z - feetChunk.z)) <= limit)
    {
      ++ops;
      continue;
    }
    if (!HasTerrainUnloadAuthority(World, ground, minCy, maxCy))
    {
      ++ops;
      continue;
    }

    bool keepColumn = false;
    for (int cy = keep_cy_min; cy <= keep_cy_max; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      if (World.GetChunkManager().HasChunk(slice) &&
          ShouldKeepChunkLoaded(slice, feetBlockPos, eyePos, cap))
      {
        keepColumn = true;
        break;
      }
    }
    if (keepColumn)
    {
      ++ops;
      continue;
    }

    if (OnUnloadColumn)
    {
      TraceChunkResidency("attempt_deferred", ground, ground, CompletedUnloadCount, &World.GetChunkManager());
      if (!OnUnloadColumn(ground, maxCy))
      {
        ++LastFrameStats.unloadVetoesThisFrame;
        ++ops;
        continue;
      }
    }
    if (OnSaveChunk)
    {
      OnSaveChunk(ground);
      ++LastFrameStats.savesThisFrame;
    }
    for (int cy = minCy; cy <= maxCy; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      if (!World.GetChunkManager().HasLoadedTerrainSlice(slice))
      {
        continue;
      }
      World.GetChunkManager().RemoveChunk(slice);
      if (OnUnloadChunk && !OnUnloadColumn)
      {
        OnUnloadChunk(slice);
      }
      LastFrameStats.unloadedCoords.push_back(slice);
      ++LastFrameStats.unloadsThisFrame;
    }
    ++TerrainEvidenceRevision;
    ProcedurallyGenerated.erase(ground);
    InvalidateTerrainCompleteCache(ground);
    ++ops;
  }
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
