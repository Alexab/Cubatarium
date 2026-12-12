#pragma once
#include "World/Chunks/ChunkManager.h"

namespace cutum
{
// One Add per distinct block world. The field table also owns absent air
// slices. Resident chunks alias those fields, so no chunk walk is needed.
struct LightFieldOwnerSource
{
  size_t fields{},worlds{},weak_entries{},weak_limit{};
  bool Add(const UChunkManager &manager)
  {
    const auto count=manager.GetSectionLightFieldCount();
    const auto entries=manager.LightMemoSize();
    const auto limit=UChunkManager::LightMemoCapacity(count);
    if (limit==SIZE_MAX || entries>limit || limit>SIZE_MAX-weak_limit ||
        count>SIZE_MAX-fields || worlds==SIZE_MAX) return false;
    fields+=count;
    ++worlds;
    weak_entries+=entries;
    weak_limit+=limit;
    return true;
  }
};
}
