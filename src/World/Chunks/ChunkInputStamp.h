#pragma once
#include "World/Chunks/Chunk.h"
#include <cstddef>
#include <mutex>

namespace cutum
{
// Mesh lighting may sample face-adjacent cells plus horizontal fallback cells.
// That read set can touch the center chunk and all 26 chunks in its 3x3x3
// neighborhood, so capture and validate the whole neighborhood explicitly.
inline constexpr std::size_t kChunkMeshInputStampCount = 27;
inline constexpr std::size_t kChunkMeshNeighborStampCount =
    kChunkMeshInputStampCount - 1;
inline constexpr int kChunkMeshLightHaloRadius = 2;

inline uint64_t LightHaloSignatureWithSkyEvidence(uint64_t signature,
                                                  bool absent_open_sky)
{
  return absent_open_sky ? signature ^ 0x9e3779b97f4a7c15ull : signature;
}

/// Hash the exact light cells a chunk at `neighbor_offset` contributes to a
/// center chunk's radius-2 padded light input. The signature intentionally
/// ignores unrelated light changes in the neighbor's interior.
inline uint64_t ChunkMeshLightHaloSignatureUncached(const UChunk *neighbor,
                                                    glm::ivec3 neighbor_offset);

inline uint64_t ChunkMeshLightHaloSignature(const UChunk *neighbor,
                                            glm::ivec3 neighbor_offset,
                                            bool absent_open_sky = false)
{
  const int index = (neighbor_offset.y + 1) * 9 + (neighbor_offset.z + 1) * 3 +
                    (neighbor_offset.x + 1);
  if (index < 0 || index >= 27)
  {
    return LightHaloSignatureWithSkyEvidence(
        ChunkMeshLightHaloSignatureUncached(neighbor, neighbor_offset),
        !neighbor && absent_open_sky);
  }
  if (!neighbor)
  {
    // An absent chunk contributes all-zero light; constant per offset.
    static uint64_t absent[27];
    static bool absent_valid[27];
    static std::mutex absent_mutex;
    std::lock_guard<std::mutex> lock(absent_mutex);
    if (!absent_valid[index])
    {
      absent[index] =
          ChunkMeshLightHaloSignatureUncached(nullptr, neighbor_offset);
      absent_valid[index] = true;
    }
    return LightHaloSignatureWithSkyEvidence(absent[index], absent_open_sky);
  }
  uint64_t cached = 0;
  if (neighbor->TryGetCachedHaloSignature(index, cached))
  {
    return cached;
  }
  const uint64_t value =
      ChunkMeshLightHaloSignatureUncached(neighbor, neighbor_offset);
  neighbor->StoreCachedHaloSignature(index, value);
  return value;
}

inline uint64_t ChunkMeshLightHaloSignatureUncached(const UChunk *neighbor,
                                                    glm::ivec3 neighbor_offset)
{
  constexpr uint64_t kFnvOffset = 1469598103934665603ull;
  constexpr uint64_t kFnvPrime = 1099511628211ull;
  glm::ivec3 source_min(0);
  glm::ivec3 source_max(CHUNK_SIZE - 1);
  for (int axis = 0; axis < 3; ++axis)
  {
    if (neighbor_offset[axis] < 0)
    {
      source_min[axis] = CHUNK_SIZE - kChunkMeshLightHaloRadius;
    }
    else if (neighbor_offset[axis] > 0)
    {
      source_max[axis] = kChunkMeshLightHaloRadius - 1;
    }
  }
  uint64_t hash = kFnvOffset;
  for (int y = source_min.y; y <= source_max.y; ++y)
  {
    for (int z = source_min.z; z <= source_max.z; ++z)
    {
      for (int x = source_min.x; x <= source_max.x; ++x)
      {
        const uint8_t packed = neighbor
                                   ? neighbor->GetLightPackedLocal(
                                         glm::ivec3(x, y, z))
                                   : 0;
        hash ^= packed;
        hash *= kFnvPrime;
      }
    }
  }
  return hash;
}

// Captured under the same ownership as voxel/light reads. Geometry readers
// use incarnation/content identity; the mesh's neighbor-light halo is tracked
// separately by exact sampled-cell signatures.
// Mesh face stamps also carry authoritative absence evidence. This is data
// availability, not the neighbor's current rendering/SoftDefer state.
// Neighbor visual residency may affect shell Capture for occlusion preview but
// MUST NOT enter stamp equality / InputsStillValid (SoftDefer 0↔1 thrash).
enum class MissingChunkEvidence : uint8_t
{
  Untracked,
  Unknown,
  KnownAir,
};

enum class ChunkContentInput : uint8_t
{
  Full,
  BlockIds,
};

struct ChunkInputStamp
{
  glm::ivec3 coord{0};
  uint64_t incarnation{0};
  uint64_t content{0};
  uint64_t light{0};
  bool readsLight{true};
  bool readsContent{true};
  // World-aware mesh/light inputs track terrain absence evidence. Raw
  // Matches(UChunk*) only checks resident data identity; world consumers also
  // validate evidence through UBlockWorld::InputStampStillMatches.
  MissingChunkEvidence missingEvidence{MissingChunkEvidence::Untracked};
  uint64_t skyLight{0};
  uint64_t blockLight{0};
  // Independent field lifetime, including computed AIR without a UChunk.
  uint64_t lightIncarnation{0};
  std::array<uint64_t, 6> boundaryContent{};
  bool hasBoundaryContent{false};
  ChunkContentInput contentInput{ChunkContentInput::Full};
  static ChunkInputStamp
  Capture(glm::ivec3 coord, const UChunk *chunk, bool reads_light = true,
          bool reads_content = true,
          const SectionLightField *absent_field = nullptr,
          ChunkContentInput content_input = ChunkContentInput::Full)
  {
    const auto *field = chunk ? &chunk->GetSectionLightField() : absent_field;
    ChunkInputStamp stamp{coord,
                          chunk ? chunk->GetIncarnation() : 0,
                          chunk ? (content_input == ChunkContentInput::BlockIds
                                       ? chunk->GetBlockIdRevision()
                                       : chunk->GetContentRevision()) : 0,
                          field ? field->GetRevision() : 0,
                          reads_light,
                          reads_content};
    stamp.skyLight = field ? field->GetSkyRevision() : 0;
    stamp.blockLight = field ? field->GetBlockRevision() : 0;
    stamp.lightIncarnation = field ? field->GetIncarnation() : 0;
    stamp.contentInput = content_input;
    if (chunk && content_input == ChunkContentInput::Full)
    {
      stamp.boundaryContent = chunk->GetBoundaryContentRevisions();
      stamp.hasBoundaryContent = true;
    }
    return stamp;
  }
  bool Matches(const UChunk *chunk,
               const SectionLightField *absent_field = nullptr) const
  {
    if (!readsContent && !readsLight)
    {
      return true;
    }
    const auto current =
        Capture(coord, chunk, readsLight, readsContent, absent_field, contentInput);
    return (!(readsContent || readsLight) ||
            incarnation == current.incarnation) &&
           (!readsContent || content == current.content) &&
           (!readsLight || (light == current.light &&
                            lightIncarnation == current.lightIncarnation));
  }
};
} // namespace cutum
