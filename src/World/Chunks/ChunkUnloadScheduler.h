#pragma once

#include "Creatures/Player/PlayerCapsule.h"

#include <glm/glm.hpp>

namespace cutum
{

class UChunkStreamer;

/// Owns distant-chunk unload scheduling, amortized unload cursor stepping,
/// and deferred unload-save draining on behalf of UChunkStreamer.
class UChunkUnloadScheduler
{
public:
  static void NoteUnloadSaveCompleted(UChunkStreamer &streamer,
                                      glm::ivec3 ground);
  static void UnloadDistantChunks(UChunkStreamer &streamer,
                                  glm::ivec3 centerChunk,
                                  glm::ivec3 feetBlockPos,
                                  const glm::vec3 &eyePos,
                                  const PlayerCapsule &cap);
  static void UnloadPass(UChunkStreamer &streamer, glm::ivec3 cameraBlockPos,
                         const glm::vec3 &eyePos, const PlayerCapsule &cap);
  static void DrainDeferredUnloadSaves(UChunkStreamer &streamer,
                                       glm::ivec3 feetBlockPos,
                                       const glm::vec3 &eyePos,
                                       const PlayerCapsule &cap, int max_ops);
};

} // namespace cutum
