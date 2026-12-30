#pragma once

#include "World/Streaming/VisibleBlackAttribution.h"

#include <glm/glm.hpp>

namespace cutum
{

class UWorld;

/// Facade coordinating visual readiness queries, column renderability,
/// unfinished visual census/admission, visible-black attribution, and unlit
/// focus mesh recovery on behalf of UWorld.
class UWorldVisualReadinessService
{
public:
  static bool CanRecoverUnlitFocusMeshes(const UWorld &world, int max_columns);
  static int RecoverUnlitFocusMeshes(UWorld &world, int max_columns,
                                     const glm::ivec2 *only_column = nullptr);
  static int AdmitFocusMeshIngress(UWorld &world, int max_columns);
  static int CountUnfinishedVisualNear(const UWorld &world,
                                       glm::ivec3 focus_ground_chunk,
                                       int radius_chunks);
  static int AdmitUnfinishedVisualDemand(UWorld &world, int max_n);
  static VisibleBlackFocusCounts
  CountVisibleBlackFocusMeshes(const UWorld &world,
                               glm::ivec3 focus_ground_chunk,
                               int radius_chunks);
  static bool IsChunkSliceRenderReady(const UWorld &world,
                                      glm::ivec3 chunk_coord);
  static bool IsColumnBusyForUnload(const UWorld &world, glm::ivec2 col);
};

} // namespace cutum
