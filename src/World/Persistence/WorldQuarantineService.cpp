#include "World/Persistence/WorldQuarantineService.h"

#include "World/Core/World.h"

#include <algorithm>

namespace cutum
{

void UWorldQuarantineService::ClearForWorldReset(UWorld &world)
{
  world.ClearQuarantinedTerrainColumns();
}

bool UWorldQuarantineService::IsColumnQuarantined(const UWorld &world,
                                                  glm::ivec3 coord)
{
  return world.IsTerrainColumnQuarantined(coord);
}

bool UWorldQuarantineService::HasPendingNonQuarantinedEdits(
    const UWorld &world,
    const std::unordered_set<glm::ivec3, IVec3Hash> &modified_chunks)
{
  return std::any_of(
      modified_chunks.begin(), modified_chunks.end(),
      [&world](glm::ivec3 cell)
      { return !world.IsTerrainColumnQuarantined(cell); });
}

std::string UWorldQuarantineService::FormatUnreadableColumnSaveError(
    glm::ivec3 column)
{
  return "Saved terrain near block (" + std::to_string(column.x * CHUNK_SIZE) +
         ", " + std::to_string(column.z * CHUNK_SIZE) +
         ") could not be read. Quarantine this column to save the rest of the "
         "world. Its files will be kept in the quarantine folder. Unsaved "
         "edits in this column will be lost on exit.";
}

} // namespace cutum
