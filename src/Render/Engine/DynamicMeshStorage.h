#pragma once

#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Diagnostics/MemoryAccounting/CreatureQueueStorage.h"
#include "Creatures/Visual/CreatureMeshGpuHash.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Engine/GeometryEngine.h"
#include <nlohmann/json.hpp>

namespace cutum
{
// Render-thread diagnostics. Copy descriptors only, never retain a queue owner.
struct DynamicMeshStorage
{
  using Json = nlohmann::json;

  static Json Actors(const CreatureDrawQueue &queue)
  {
    auto resident = Json::array();
    auto pending = Json::array();
    auto &cache = CreatureMeshGpuCache::Instance();
    const std::lock_guard lock(cache.CacheMutex);
    for (const auto *table : {&cache.SkeletalCache, &cache.GltfSkinnedCache})
      for (const auto &[key, entry] : *table)
        resident.push_back({{"skinned", table == &cache.GltfSkinnedCache}, {"key", key},
                            {"vertex_name", entry.vbo}, {"index_name", entry.ebo},
                            {"vertex_bytes", entry.vertexBytes}, {"indices", entry.indexCount}});
    for (const auto &request : queue.InspectRequests())
    {
      if (request.Kind == CreatureDrawKind::SkeletalMesh && request.SkeletalMesh)
      {
        const auto &m = *request.SkeletalMesh;
        pending.push_back({{"skinned", false}, {"key", m.GpuHash ? m.GpuHash : SkeletalMeshGpuHash(m)},
                           {"floats", m.interleavedPosUv.size()}, {"indices", m.indices.size()}});
      }
      else if (request.Kind == CreatureDrawKind::SkinnedMesh && request.SkinnedPrimitive && request.BoneMatrices)
      {
        const auto &m = *request.SkinnedPrimitive;
        pending.push_back({{"skinned", true}, {"key", m.GpuHash ? m.GpuHash : GltfSkinnedMeshGpuHash(m)},
                           {"floats", m.mesh.interleavedPosUv.size()}, {"indices", m.mesh.indices.size()}});
      }
    }
    const auto storage = CreatureQueueStorage::Inspect(queue);
    const auto &sources = queue.InspectSources();
    const auto frame = CreatureQueueStorage::FrameUpper(queue);
    Json envelope = nullptr;
    if (frame.supported)
      envelope = {{"initial_capacity", sources.initialCapacity}, {"submitted", sources.pushed},
                  {"request_upper", sources.total}, {"capacity_upper", frame.nextCapacity},
                  {"push_upper_bytes", frame.pushPeak}, {"flush_upper_bytes", frame.flushPeak},
                  {"rigid", sources.upper[0]}, {"sprite", sources.upper[1]},
                  {"gltf", sources.upper[2]}, {"bone", sources.upper[3]},
                  {"worn", sources.upper[4]}, {"held", sources.upper[5]},
                  {"world_item", sources.upper[6]}};
    Json next = nullptr;
    if (storage.supported)
      next = {{"retained_bytes", storage.retained}, {"capacity", storage.nextCapacity},
              {"replacement_bytes", storage.replacement}, {"push_peak_bytes", storage.pushPeak},
              {"flush_peak_bytes", storage.flushPeak}};
    return {{"resident", std::move(resident)}, {"queued", std::move(pending)},
            {"after_one_append", std::move(next)},
            {"frame_sources", std::move(envelope)},
            {"draw_requests", queue.Size()},
#if defined(_MSVC_STL_VERSION) && _MSC_VER == 1952
            {"sort_scratch_upper_bytes", queue.SortScratchUpperBytes()},
#else
            {"sort_scratch_upper_bytes", nullptr},
#endif
            {"skeletal_revision", cache.SkeletalRevision},
            {"item_revision", UItemDefinitionStorage::ContentRevision()}};
  }

  static Json Geometry(const UGeometryEngine &engine)
  {
    auto batches = Json::array();
    for (const auto &batch : engine.renderBatches)
      batches.push_back({{"material", batch.blockTypeId}, {"matrices", batch.ModelMatrices.size()},
                         {"faces", batch.faceIndices.size()}, {"sizes", batch.quadSizes.size()},
                         {"matrix_capacity", batch.ModelMatrices.capacity()},
                         {"face_capacity", batch.faceIndices.capacity()},
                         {"size_capacity", batch.quadSizes.capacity()}});
    return {{"batches", std::move(batches)}, {"batch_capacity", engine.renderBatches.capacity()},
            {"batch_stride", sizeof(RenderBatch)}, {"cube_name", engine.instanceVBO.Id()},
            {"face_name", engine.instanceBlockVBO.Id()}, {"cube_count", engine.CubeStoreCount},
            {"face_count", engine.FaceStoreCount}};
  }

  static Json Read(UGeometryEngine &engine)
  {
    return {{"actors", Actors(engine.GetCreatureDrawQueue())}, {"geometry", Geometry(engine)}};
  }
};
} // namespace cutum
