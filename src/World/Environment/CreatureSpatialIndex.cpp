#include "World/Environment/CreatureSpatialIndex.h"
#include "World/Math/CollisionVolume.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

void UCreatureSpatialIndex::Clear()
{
  Cells.clear();
  Tracked.clear();
}

UCreatureSpatialIndex::CellKey
UCreatureSpatialIndex::CellForPosition(const glm::vec3 &origin)
{
  CellKey key;
  key.x = WorldCoordToBlockIndex(origin.x) >> 1;
  key.z = WorldCoordToBlockIndex(origin.z) >> 1;
  return key;
}

UCreatureSpatialIndex::CellRange
UCreatureSpatialIndex::ComputeCellRangeForVolume(const CollisionVolume &vol)
{
  // Every cell (2x2 blocks) covering the body's block range plus one block
  // of margin, per axis. Inserts and queries use the same rule, so two
  // overlapping AABBs always share a cell.
  const glm::ivec3 center = WorldPosToBlock(vol.center);
  const int radiusX = static_cast<int>(std::ceil(vol.halfExtents.x)) + 1;
  const int radiusZ = static_cast<int>(std::ceil(vol.halfExtents.z)) + 1;
  // Same mapping as CellForPosition (arithmetic shift floors negatives).
  CellRange range;
  range.MinX = (center.x - radiusX) >> 1;
  range.MaxX = (center.x + radiusX) >> 1;
  range.MinZ = (center.z - radiusZ) >> 1;
  range.MaxZ = (center.z + radiusZ) >> 1;
  return range;
}

void UCreatureSpatialIndex::RemoveEntryFromCells(const Entry &entry)
{
  CollisionVolume vol;
  vol.center = entry.volCenter;
  vol.halfExtents = entry.halfExtents;
  const CellRange range = ComputeCellRangeForVolume(vol);
  for (int x = range.MinX; x <= range.MaxX; ++x)
  {
    for (int z = range.MinZ; z <= range.MaxZ; ++z)
    {
      const CellKey key{x, z};
      const auto it = Cells.find(key);
      if (it == Cells.end())
      {
        continue;
      }
      auto &bucket = it->second;
      bucket.erase(std::remove_if(bucket.begin(), bucket.end(),
                                  [&](const Entry &candidate)
                                  { return candidate.Id == entry.Id; }),
                   bucket.end());
      if (bucket.empty())
      {
        Cells.erase(it);
      }
    }
  }
}

void UCreatureSpatialIndex::InsertEntryIntoCells(const Entry &entry)
{
  // Insert into every cell the entry's AABB touches, mirroring
  // RemoveEntryFromCells: queries gather cells by query volume, so a
  // single-cell insert lets wide bodies slip past overlap checks.
  CollisionVolume vol;
  vol.center = entry.volCenter;
  vol.halfExtents = entry.halfExtents;
  const CellRange range = ComputeCellRangeForVolume(vol);
  for (int x = range.MinX; x <= range.MaxX; ++x)
  {
    for (int z = range.MinZ; z <= range.MaxZ; ++z)
    {
      Cells[CellKey{x, z}].push_back(entry);
    }
  }
}

void UCreatureSpatialIndex::Upsert(CreatureId id, const glm::vec3 &origin,
                                   const glm::vec3 &half_extents)
{
  if (id == 0)
  {
    return;
  }
  const auto tracked_it = Tracked.find(id);
  if (tracked_it != Tracked.end())
  {
    const Entry &existing = tracked_it->second;
    if (glm::length(existing.bodyOrigin - origin) < 1e-4f &&
        glm::length(existing.halfExtents - half_extents) < 1e-4f)
    {
      return;
    }
    RemoveEntryFromCells(existing);
  }
  Entry entry;
  entry.Id = id;
  entry.bodyOrigin = origin;
  entry.halfExtents = half_extents;
  // bodyOrigin is the FEET position; the collision AABB is centered at
  // feet + half height (matches UCreature::GetCollisionVolume).
  entry.volCenter = origin + glm::vec3(0.0f, half_extents.y, 0.0f);
  Tracked[id] = entry;
  InsertEntryIntoCells(entry);
}

void UCreatureSpatialIndex::Remove(CreatureId id)
{
  const auto tracked_it = Tracked.find(id);
  if (tracked_it == Tracked.end())
  {
    return;
  }
  RemoveEntryFromCells(tracked_it->second);
  Tracked.erase(tracked_it);
}

void UCreatureSpatialIndex::PruneExcept(
    const std::unordered_set<CreatureId> &alive)
{
  StaleScratch.clear();
  if (StaleScratch.capacity() < Tracked.size())
  {
    StaleScratch.reserve(Tracked.size());
  }
  for (const auto &entry : Tracked)
  {
    if (alive.find(entry.first) == alive.end())
    {
      StaleScratch.push_back(entry.first);
    }
  }
  for (const CreatureId id : StaleScratch)
  {
    Remove(id);
  }
}

void UCreatureSpatialIndex::Rebuild(
    const std::function<void(const std::function<void(
        CreatureId, const glm::vec3 &, const glm::vec3 &)> &)> &enumerator)
{
  Clear();
  enumerator(
      [this](CreatureId id, const glm::vec3 &origin,
             const glm::vec3 &half_extents)
      { Upsert(id, origin, half_extents); });
}

std::vector<CreatureId>
UCreatureSpatialIndex::QueryRadius(const glm::vec3 &center, float radius,
                                   CreatureId skip_id) const
{
  std::vector<CreatureId> out;
  // Entries occupy every cell their AABB touches, so a query walking
  // neighboring cells can meet the same entry twice — report each once.
  SeenScratch.clear();
  const float radius_sq = radius * radius;
  const int cell_radius = static_cast<int>(std::ceil(radius / 2.0f)) + 1;
  const CellKey center_cell = CellForPosition(center);
  for (int dx = -cell_radius; dx <= cell_radius; ++dx)
  {
    for (int dz = -cell_radius; dz <= cell_radius; ++dz)
    {
      const CellKey key{center_cell.x + dx, center_cell.z + dz};
      const auto it = Cells.find(key);
      if (it == Cells.end())
      {
        continue;
      }
      for (const Entry &entry : it->second)
      {
        if (entry.Id == skip_id ||
            std::find(SeenScratch.begin(), SeenScratch.end(), entry.Id) !=
                SeenScratch.end())
        {
          continue;
        }
        const glm::vec3 delta = entry.bodyOrigin - center;
        const float dist_sq = delta.x * delta.x + delta.z * delta.z;
        if (dist_sq <= radius_sq)
        {
          SeenScratch.push_back(entry.Id);
          out.push_back(entry.Id);
        }
      }
    }
  }
  return out;
}

std::vector<CreatureNeighborView>
UCreatureSpatialIndex::QueryNeighbors(const glm::vec3 &center, float radius,
                                      CreatureId skip_id) const
{
  std::vector<CreatureNeighborView> out;
  SeenScratch.clear();
  const float radius_sq = radius * radius;
  const int cell_radius = static_cast<int>(std::ceil(radius / 2.0f)) + 1;
  const CellKey center_cell = CellForPosition(center);
  for (int dx = -cell_radius; dx <= cell_radius; ++dx)
  {
    for (int dz = -cell_radius; dz <= cell_radius; ++dz)
    {
      const CellKey key{center_cell.x + dx, center_cell.z + dz};
      const auto it = Cells.find(key);
      if (it == Cells.end())
      {
        continue;
      }
      for (const Entry &entry : it->second)
      {
        if (entry.Id == skip_id ||
            std::find(SeenScratch.begin(), SeenScratch.end(), entry.Id) !=
                SeenScratch.end())
        {
          continue;
        }
        const glm::vec3 delta = entry.bodyOrigin - center;
        const float dist_sq = delta.x * delta.x + delta.z * delta.z;
        if (dist_sq <= radius_sq)
        {
          CreatureNeighborView neighbor;
          neighbor.Id = entry.Id;
          neighbor.bodyOrigin = entry.bodyOrigin;
          SeenScratch.push_back(entry.Id);
          out.push_back(neighbor);
        }
      }
    }
  }
  return out;
}

std::vector<CreatureNeighborView>
UCreatureSpatialIndex::QueryNeighborsOverlappingVolume(
    const CollisionVolume &vol, CreatureId skip_id) const
{
  std::vector<CreatureNeighborView> out;
  SeenScratch.clear();
  const CellRange range = ComputeCellRangeForVolume(vol);
  for (int x = range.MinX; x <= range.MaxX; ++x)
  {
    for (int z = range.MinZ; z <= range.MaxZ; ++z)
    {
      const auto it = Cells.find(CellKey{x, z});
      if (it == Cells.end())
      {
        continue;
      }
      for (const Entry &entry : it->second)
      {
        if (entry.Id == skip_id ||
            std::find(SeenScratch.begin(), SeenScratch.end(), entry.Id) !=
                SeenScratch.end())
        {
          continue;
        }
        if (AabbOverlap(vol.center, vol.halfExtents, entry.volCenter,
                        entry.halfExtents))
        {
          CreatureNeighborView neighbor;
          neighbor.Id = entry.Id;
          neighbor.bodyOrigin = entry.bodyOrigin;
          SeenScratch.push_back(entry.Id);
          out.push_back(neighbor);
        }
      }
    }
  }
  return out;
}

bool UCreatureSpatialIndex::AnyCreatureVolumeOverlaps(const CollisionVolume &vol,
                                                      CreatureId skip_id) const
{
  const CellRange range = ComputeCellRangeForVolume(vol);
  for (int x = range.MinX; x <= range.MaxX; ++x)
  {
    for (int z = range.MinZ; z <= range.MaxZ; ++z)
    {
      const auto it = Cells.find(CellKey{x, z});
      if (it == Cells.end())
      {
        continue;
      }
      for (const Entry &entry : it->second)
      {
        if (entry.Id == skip_id)
        {
          continue;
        }
        if (AabbOverlap(vol.center, vol.halfExtents, entry.volCenter,
                        entry.halfExtents))
        {
          return true;
        }
      }
    }
  }
  return false;
}

} // namespace cutum
