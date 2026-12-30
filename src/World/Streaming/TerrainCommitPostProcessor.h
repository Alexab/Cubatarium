#pragma once

#include "World/Physics/ChunkPhysicsSeed.h"

#include <chrono>
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

class UWorld;
class UWorldStreaming;

/// Handles terrain commit post-processing: shore barrier sealing, deferred
/// terrain physics seeding, fluid-seal mutation publishing, and async chunk
/// system ticks on behalf of UWorldStreaming.
class UTerrainCommitPostProcessor
{
public:
  static void QueueLoadedTerrainPhysics(UWorldStreaming &streaming,
                                        UWorld &world, glm::ivec3 column,
                                        int highest_disk_cy);
  static void QueueTerrainShoreSeal(UWorldStreaming &streaming,
                                    glm::ivec3 column, bool needs_intra);
  static bool ServeTerrainShoreSeal(UWorldStreaming &streaming, UWorld &world,
                                    glm::ivec3 column, bool near_column);
  static bool ServeNextTerrainShoreSealForSave(UWorldStreaming &streaming,
                                               UWorld &world);
  static int ServeAllTerrainShoreSeals(UWorldStreaming &streaming,
                                       UWorld &world);
  static void QueueTerrainPhysicsSeed(UWorldStreaming &streaming,
                                      glm::ivec3 section);
  static void PublishFluidSealMutations(UWorldStreaming &streaming,
                                        UWorld &world,
                                        std::vector<glm::ivec3> changed_chunks,
                                        bool near_column);
  static void TickAsyncChunkSystems(UWorldStreaming &streaming, UWorld &world);
};

} // namespace cutum
