#include "Render/Mesh/ChunkMeshCacheHelpers.h"
#include "Render/Mesh/CrossInstanceCollector.h"
#include "Render/Mesh/GpuMeshPipeline.h"
#include "Render/Mesh/IUChunkCull.h"
#include "World/Diagnostics/Profile.h"
#include "World/Mesh/Contracts/MeshPublishContract.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace cutum
{
using namespace mesh_cache_detail;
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

} // namespace cutum
