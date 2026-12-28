#ifndef WORLD_MOVEMENT_DIAGNOSTICS_H
#define WORLD_MOVEMENT_DIAGNOSTICS_H

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

namespace cutum
{

struct WorldMovementDiagnostics
{
  float deltaTime{0.0f};
  float playerYDrop{0.0f};
  bool feetChunkLoaded{false};
  bool feetIsAir{false};
  bool feetInUnloadList{false};
  glm::ivec3 feetBlock{0};
  glm::ivec3 feetChunk{0};
  int streamingLoads{0};
  int streamingUnloads{0};
  bool hitchDetected{false};
  bool fallThroughSuspected{false};
  size_t meshDrawCount{0};
  double streamingGenMs{0.0};
  double streamingIoMs{0.0};
  double meshRebuildMs{0.0};
  int dirtyChunksPending{0};
  int meshRebuildsThisFrame{0};
  double flatRebuildMs{0.0};
  double countNonAirMs{0.0};
  int asyncMeshInFlight{0};
  int genQueuePending{0};
  int genInFlight{0};
  int genBacklogTotal{0};
  double populateMsLast{0.0};
  double populateMsEma{0.0};
  double populateSampleMs{0.0};
  double populateTerrainMs{0.0};
  double populateCarveMs{0.0};
  double populatePostMs{0.0};
  bool asyncMeshingEnabled{true};
  int greedyCacheEntries{0};
  int framesSinceLoad{0};
  bool meshBacklogCleared{false};
  double physicsStepMs{0.0};
  double physicsMovementMs{0.0};
  double physicsBlockMs{0.0};
  double physicsDrainMs{0.0};
  double wallFrameMs{0.0};
  double swapWaitMs{0.0};
  double simMs{0.0};
  double unaccountedMs{0.0};
  int physicsSimulationSteps{0};
  uint64_t physicsBlockQueueDepth{0};
  uint64_t physicsLiquidQueueDepth{0};
  uint64_t physicsDeferredUpdates{0};
  uint64_t physicsDroppedUpdates{0};
  uint64_t physicsPurgedUpdates{0};
  uint64_t physicsCollisionBroadphaseRejects{0};
  uint64_t physicsCollisionBroadphaseFallbacks{0};
  uint64_t physicsCollisionReadyTransitions{0};
  double physicsCollisionReadyWaitMs{0.0};
  uint64_t physicsVisualRemeshBacklog{0};
  uint64_t physicsCollisionRebuildBacklog{0};
  int pendingBgRelights{0};
  int asyncRelightInflight{0};
  uint64_t relightDiscardedLate{0};
  uint64_t meshDiscardedLate{0};
  double relightCompletedPerSec{0.0};
};

} // namespace cutum

#endif
