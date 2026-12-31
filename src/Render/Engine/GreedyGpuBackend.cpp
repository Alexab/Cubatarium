#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Engine/GreedyVertexPool.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Camera/Frustum.h"
#include "Render/Camera/GpuPassRefreshPolicy.h"
#include "Gpu/GlIncludes.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/RuntimeTuning.h"
#include <algorithm>
#include <cassert>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

void GreedyGpuPassCache::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  out.Add(Role::GreedyPool, VertexPool.VertexBuffer());
  out.Add(Role::GreedyPool, VertexPool.IndexBuffer());
  for (const auto &batch : batches)
  {
    // Pooled batches resolve their shared storage through the current pool.
    if (!batch.pooled)
    {
      out.Add(Role::GreedyBatch, batch.vbo);
      out.Add(Role::GreedyBatch, batch.ebo);
    }
  }
  for (const auto name : {IndirectCmdsBuffer, BatchSphereSsbo, CullAabbMaxSsbo, CullVisSsbo})
    out.Add(Role::GreedyDraw, name);
  LightDrawTable.InspectGpuBuffers(out);
}

namespace
{

constexpr unsigned int kArrayBuffer = GL_ARRAY_BUFFER;
constexpr unsigned int kElementArrayBuffer = GL_ELEMENT_ARRAY_BUFFER;

GreedyGpuRefreshTelem *gRefreshTelem = nullptr;

void NoteUploadFull()
{
  if (gRefreshTelem)
  {
    ++gRefreshTelem->UploadFullN;
  }
}

void NoteCmdReorder()
{
  if (gRefreshTelem)
  {
    ++gRefreshTelem->CmdReorderN;
  }
}

void NoteOrderOnlyFail(TransparentOrderOnlyFailReason reason)
{
  if (gRefreshTelem)
  {
    gRefreshTelem->OrderOnlyFailReason = static_cast<int>(reason);
  }
}

void ApplyPoolBudget(UGreedyVertexPool &pool)
{
  const auto &tune = URuntimeTuning::Get();
  const size_t max_bytes =
      static_cast<size_t>(std::max(0, tune.GpuVertexPoolMaxMb)) * 1024ull *
      1024ull;
  pool.SetMaxCapacityBytes(max_bytes);
  const size_t reserve_bytes =
      static_cast<size_t>(std::max(0, tune.GpuVertexPoolReserveMb)) * 1024ull *
      1024ull;
  if (reserve_bytes > 0)
  {
    // Split reserve ~3:1 vertex:index as a coarse heuristic.
    const size_t v = (reserve_bytes * 3) / 4;
    const size_t i = reserve_bytes - v;
    pool.EnsureMinCapacity(v, i);
  }
}

} // namespace

void UGreedyGpuBackend::BindRefreshTelem(GreedyGpuRefreshTelem *telem)
{
  gRefreshTelem = telem;
}

void UGreedyGpuBackend::UploadBuffer(GLuint &buffer, size_t &capacity_bytes,
                                     unsigned int target, const void *data,
                                     size_t byte_size)
{
  if (byte_size == 0)
  {
    return;
  }
  if (buffer == 0)
  {
    glGenBuffers(1, &buffer);
  }
  glBindBuffer(target, buffer);
  if (byte_size > capacity_bytes)
  {
    glBufferData(target, static_cast<GLsizeiptr>(byte_size), nullptr,
                 GL_DYNAMIC_DRAW);
    capacity_bytes = byte_size;
    glBufferSubData(target, 0, static_cast<GLsizeiptr>(byte_size), data);
  }
  else
  {
    glBufferSubData(target, 0, static_cast<GLsizeiptr>(byte_size), data);
  }
}

void UGreedyGpuBackend::RefreshPass(GreedyGpuPassCache &cache,
                                    const std::vector<GreedyMeshBatch> &batches,
                                    uint64_t mesh_revision,
                                    uint64_t cull_revision,
                                    uint64_t sort_revision)
{
  if (mesh_revision == cache.meshRevision &&
      cull_revision == cache.cullRevision &&
      sort_revision == cache.sortRevision)
  {
    return;
  }
  // A37 H3: reject backwards mesh revision (legacy RefreshPass residual).
  if (cache.meshRevision != 0 && mesh_revision < cache.meshRevision)
  {
    return;
  }

  ApplyPoolBudget(cache.VertexPool);
  std::vector<GreedyGpuBatch> staged;
  staged.reserve(batches.size());
  bool ok = true;
  for (const auto &batch : batches)
  {
    if (batch.vertices.empty() || batch.indices.empty()) continue;
    GreedyGpuBatch gpu;
    UploadBatch(gpu, batch, cache.VertexPool);
    if (!gpu.pooled) { ok = false; break; }
    staged.push_back(gpu);
  }
  if (ok)
  {
    for (auto &gpu : cache.batches) ReleasePooledBatch(gpu, cache.VertexPool);
    cache.batches = std::move(staged);
    cache.meshRevision = mesh_revision;
    cache.cullRevision = cull_revision;
    cache.sortRevision = sort_revision;
    cache.validatedGreedyEpoch = 0;
    cache.validatedMeshOwner = nullptr;
    cache.validatedRefsSize = 0;
    cache.validatedRefsFingerprint = 0;
    cache.IndirectCullReady = false;
    cache.GpuCompactActive = false;
  }
  else
    for (auto &gpu : staged) ReleasePooledBatch(gpu, cache.VertexPool);
  cache.poolVbo = cache.VertexPool.VertexBuffer();
  cache.poolEbo = cache.VertexPool.IndexBuffer();
  cache.usesVertexPool = !cache.batches.empty();
  for (auto &gpu : cache.batches)
    if (gpu.pooled) { gpu.vbo = cache.poolVbo; gpu.ebo = cache.poolEbo; }
  cache.RebuildExecutableCoordIndex();
}

namespace
{
// Matching revisions alone do not prove that the filtered refs still name
// the same resident resources. Hidden rows need the full reconciliation too.
uint64_t ComputeRefsFingerprint(const std::vector<GreedyBatchRef> &refs) noexcept
{
  uint64_t h = refs.size() * 0x9e3779b97f4a7c15ull;
  for (const auto &r : refs)
  {
    const uint64_t v =
        (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.x)) << 42) ^
        (static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.y)) << 21) ^
        static_cast<uint64_t>(static_cast<uint32_t>(r.chunkCoord.z)) ^
        (static_cast<uint64_t>(r.batchIndex) << 48) ^
        (static_cast<uint64_t>(r.blockId) << 32);
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
  }
  return h;
}

bool CanReusePass(GreedyGpuPassCache &cache, const UChunkMeshCache &mesh,
                  const std::vector<GreedyBatchRef> &refs, uint64_t refsFp)
{
  if (cache.passId == GreedyGpuPassId::Unknown || !cache.usesVertexPool ||
      cache.poolVbo != cache.VertexPool.VertexBuffer() ||
      cache.poolEbo != cache.VertexPool.IndexBuffer())
    return false;
  const uint64_t contentEpoch = mesh.GetGreedyCacheContentEpoch();
  if (cache.validatedGreedyEpoch != 0 &&
      cache.validatedGreedyEpoch == contentEpoch &&
      cache.validatedMeshOwner == &mesh &&
      cache.validatedRefsSize == refs.size() &&
      cache.validatedRefsFingerprint == refsFp)
  {
    return true;
  }
  if (refs.size() != cache.batches.size())
    return false;
  const bool transparent = cache.passId == GreedyGpuPassId::Transparent;
  for (size_t i = 0; i < refs.size(); ++i)
  {
    const auto &ref = refs[i];
    const auto &row = cache.batches[i];
    if (!row.pooled || row.chunkCoord != ref.chunkCoord || row.batchIndex != ref.batchIndex ||
        row.vbo != cache.poolVbo || row.ebo != cache.poolEbo ||
        BatchCullAabbDegenerate(row.cullAabbMin, row.cullAabbMax))
      return false;
    const auto view = mesh.TryGetGreedyBatchWithLight(ref);
    const auto *batch = view.batch;
    if (!batch || batch->Transparent != transparent || batch->blockId != row.blockId ||
        (ref.blockId != BLOCK_AIR && ref.blockId != row.blockId) ||
        batch->vertices.empty() || batch->indices.empty() ||
        batch->vertices.size() != row.vertexCount || batch->indices.size() != row.indexCount ||
        batch->AlphaCutout != row.AlphaCutout ||
        view.renderLight != row.renderLightBinding.get())
      return false;
  }
  cache.validatedGreedyEpoch = contentEpoch;
  cache.validatedMeshOwner = &mesh;
  cache.validatedRefsSize = refs.size();
  cache.validatedRefsFingerprint = refsFp;
  return true;
}
} // namespace

void UGreedyGpuBackend::RefreshPassRefs(
    GreedyGpuPassCache &cache, const UChunkMeshCache &meshCache,
    const std::vector<GreedyBatchRef> &refs,
    uint64_t mesh_revision, uint64_t cull_revision, uint64_t sort_revision,
    bool consume_dirty)
{
  std::unordered_set<glm::ivec3, IVec3Hash> dirty;
  if (consume_dirty) meshCache.ConsumeGeometryDirtyChunks(dirty);
  else
    for (const auto &ref : refs)
      if (meshCache.GpuPassDirtyHitsChunk(ref.chunkCoord))
        dirty.insert(ref.chunkCoord);
  ApplyPoolBudget(cache.VertexPool);
  const uint64_t refsFp = ComputeRefsFingerprint(refs);
  if (dirty.empty() && cache.PendingGeometryDirty.empty() &&
      mesh_revision == cache.meshRevision && cull_revision == cache.cullRevision &&
      sort_revision == cache.sortRevision &&
      CanReusePass(cache, meshCache, refs, refsFp))
  {
    if (gRefreshTelem) gRefreshTelem->reusedPass = true;
    NoteOrderOnlyFail(TransparentOrderOnlyFailReason::Ok);
    LastAppliedDeltaKind_ = PublicationDeltaKind::Replace;
    return;
  }
  std::vector<GreedyGpuUploadInput> inputs;
  inputs.reserve(refs.size());
  struct SeenKey
  {
    glm::ivec3 coord{0};
    uint16_t batchIndex{0};
    bool operator==(const SeenKey &o) const
    {
      return coord == o.coord && batchIndex == o.batchIndex;
    }
  };
  struct SeenKeyHash
  {
    size_t operator()(const SeenKey &k) const noexcept
    {
      size_t h = IVec3Hash{}(k.coord);
      h ^= static_cast<size_t>(k.batchIndex) + 0x9e3779b9 + (h << 6) +
           (h >> 2);
      return h;
    }
  };
  std::unordered_set<SeenKey, SeenKeyHash> seen_keys;
  // Audit16 S2: refs are visibility filter only — skip frustum-only guesses
  // without a resident CPU GreedyCache batch (empty Replace/Remove via delta).
  for (const auto &ref : refs)
  {
    const GreedyMeshBatch *batch = meshCache.TryGetGreedyBatch(ref);
    const bool wrong_pass = batch && cache.passId != GreedyGpuPassId::Unknown &&
        batch->Transparent != (cache.passId == GreedyGpuPassId::Transparent);
    const bool stale_material = batch && ref.blockId != BLOCK_AIR &&
                                ref.blockId != batch->blockId;
    if (!batch || wrong_pass || stale_material)
    {
      if (!meshCache.HasLiveGpuDraw(ref.chunkCoord))
        dirty.insert(ref.chunkCoord);
      continue;
    }
    inputs.push_back({ref, batch});
    seen_keys.insert({ref.chunkCoord, ref.batchIndex});
  }
  // Physical resource admission can change while geometry stays byte-identical
  // and its dirty ticket has already been consumed. Reusing an untyped GPU
  // predecessor would silently omit the new source lease. Republish the entire
  // current CPU cohort atomically; never graft a coordinate's latest field onto
  // potentially different retained GPU geometry.
  // GPU cohorts survive visibility filtering, so reconcile retained rows as
  // well as this frame's refs. Only current CPU-authoritative source geometry
  // may replace a cohort; a retained CPU shadow of a live packed slot cannot.
  for (const auto &prior : cache.batches)
  {
    const auto binding = meshCache.GetPublishedRenderLightBinding(prior.chunkCoord);
    if (!binding || binding == prior.renderLightBinding ||
        meshCache.HasLiveGpuDraw(prior.chunkCoord))
      continue;
    const auto geometry = meshCache.GetPublishedGeometryRenderInputs(prior.chunkCoord);
    if (!geometry ||
        !binding->GeometryInputs().Matches(*geometry) ||
        binding->WorldEpoch() != meshCache.GetCaptureStore().WorldEpoch())
      continue;
    // An old batchIndex may now name another material or render pass. The
    // resource delta invalidates the cohort, not that obsolete child index;
    // dirty expansion below loads only the current pass's actual source refs.
    dirty.insert(prior.chunkCoord);
  }
  // Dirty expand: Append only resident GreedyCache keys ∩ dirty (not discovery).
  std::unordered_set<glm::ivec3, IVec3Hash> dirty_union = dirty;
  dirty_union.insert(cache.PendingGeometryDirty.begin(),
                     cache.PendingGeometryDirty.end());
  const bool transparent_pass = cache.passId == GreedyGpuPassId::Transparent;
  if (cache.passId != GreedyGpuPassId::Unknown)
  {
    for (const auto &coord : dirty_union)
    {
      if (!meshCache.HasGreedyMesh(coord))
        continue;
      std::vector<GreedyBatchRef> tmp_refs;
      meshCache.AppendGreedyPassBatchRefs(coord, transparent_pass, tmp_refs);
      for (const auto &ref : tmp_refs)
      {
        if (seen_keys.count({ref.chunkCoord, ref.batchIndex}) > 0)
          continue;
        const GreedyMeshBatch *batch = meshCache.TryGetGreedyBatch(ref);
        if (!batch)
          continue;
        inputs.push_back({ref, batch});
        seen_keys.insert({ref.chunkCoord, ref.batchIndex});
        dirty.insert(coord);
      }
    }
  }
  const auto previous = cache.publicationVersion;
  if (!PublishPassInputs(cache, inputs, dirty, mesh_revision, cull_revision,
                         sort_revision, &meshCache))
    NoteOrderOnlyFail(TransparentOrderOnlyFailReason::PoolNotOk);
  else
  {
    if (previous != cache.publicationVersion) NoteCmdReorder();
    NoteOrderOnlyFail(TransparentOrderOnlyFailReason::Ok);
    if (cache.PendingGeometryDirty.empty() && cache.usesVertexPool &&
        cache.poolVbo == cache.VertexPool.VertexBuffer() &&
        cache.poolEbo == cache.VertexPool.IndexBuffer() &&
        cache.meshRevision == mesh_revision &&
        cache.cullRevision == cull_revision &&
        cache.sortRevision == sort_revision &&
        !refs.empty())
    {
      cache.validatedGreedyEpoch = meshCache.GetGreedyCacheContentEpoch();
      cache.validatedMeshOwner = &meshCache;
      cache.validatedRefsSize = refs.size();
      cache.validatedRefsFingerprint = refsFp;
    }
  }
  if (mesh_revision > cache.meshRevision)
    NotePassMeshRevLag(mesh_revision - cache.meshRevision);
}

void UGreedyGpuBackend::ClearPass(GreedyGpuPassCache &cache)
{
  ResetPass(cache, true);
}

void UGreedyGpuBackend::DestroyPass(GreedyGpuPassCache &cache)
{
  ResetPass(cache, false);
}

void UGreedyGpuBackend::ResetPass(GreedyGpuPassCache &cache, bool keep_pool)
{
  cache.LightDrawTable.Reset();
  for (GreedyGpuBatch &batch : cache.batches)
  {
    // Reuse only after the last submitted draw fence has retired.
    if (keep_pool)
      ReleasePooledBatch(batch, cache.VertexPool);
    else
      DestroyBatchBuffers(batch);
  }
  cache.batches.clear();
  cache.PendingGeometryDirty.clear();
  cache.publicationVersion = 0;
  cache.resident_table_revision = 0;
  cache.transparent_order_key = 0;
  cache.meshRevision = 0;
  cache.cullRevision = 0;
  cache.sortRevision = 0;
  cache.validatedGreedyEpoch = 0;
  cache.validatedMeshOwner = nullptr;
  cache.validatedRefsSize = 0;
  cache.validatedRefsFingerprint = 0;
  cache.usesVertexPool = false;
  cache.poolVbo = 0;
  cache.poolEbo = 0;
  if (!keep_pool) cache.VertexPool.Destroy();
  if (cache.IndirectCmdsBuffer)
  {
    glDeleteBuffers(1, &cache.IndirectCmdsBuffer);
    cache.IndirectCmdsBuffer = 0;
    cache.IndirectCmdCapacity = 0;
  }
  if (cache.BatchSphereSsbo)
  {
    glDeleteBuffers(1, &cache.BatchSphereSsbo);
    cache.BatchSphereSsbo = 0;
    cache.BatchSphereCapacity = 0;
  }
  if (cache.CullVisSsbo)
  {
    glDeleteBuffers(1, &cache.CullVisSsbo);
    cache.CullVisSsbo = 0;
    cache.CullVisCapacity = 0;
  }
  if (cache.CullAabbMaxSsbo)
  {
    glDeleteBuffers(1, &cache.CullAabbMaxSsbo);
    cache.CullAabbMaxSsbo = 0;
    cache.CullAabbMaxCapacity = 0;
  }
  cache.batchTableRevision = 0;
  cache.LastGoodCullOn = 0;
  cache.ConsecutiveFailOpenN = 0;
  cache.FailOpenProbeTick = 0;
  cache.IndirectCullReady = false;
  cache.GpuCompactActive = false;
  cache.IndirectUsesLightRows = false;
  cache.CompactVisCpuSynced = false;
  cache.RebuildExecutableCoordIndex();
}

void UGreedyGpuBackend::DestroyAll(GreedyGpuPassCache &opaque,
                                   GreedyGpuPassCache &cutout,
                                   GreedyGpuPassCache &transparent)
{
  DestroyPass(opaque);
  DestroyPass(cutout);
  DestroyPass(transparent);
}

} // namespace cutum
