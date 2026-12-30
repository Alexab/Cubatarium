#pragma once

#include <glm/glm.hpp>

namespace cutum
{

class UChunkStreamer;

/// Owns forward movement prefetching and keep-shell annulus prewarming
/// on behalf of UChunkStreamer.
class UChunkPrefetchPolicy
{
public:
  static void PrefetchAhead(UChunkStreamer &streamer, glm::ivec3 feet_chunk,
                            glm::vec3 view_forward_xz, float movement_speed,
                            float speed_threshold, int *out_ops = nullptr);
  static void PrefetchKeepShell(UChunkStreamer &streamer, glm::ivec3 feet_chunk,
                                int max_ops, int *out_ops = nullptr);
};

} // namespace cutum
