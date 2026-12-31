#pragma once
#include "World/Chunks/ChunkManager.h"
#include "World/IO/AsyncChunkIO.h"
#include "World/Math/GridMath.h"
#include <limits>
#include <unordered_set>

namespace cutum
{
// Captures data/metadata identities, not voxel copies. Unrelated columns do
// not invalidate this receipt; reuse, edits, fluid/light/weather changes do.
class TerrainColumnSaveStamp
{
public:
  TerrainColumnSaveStamp() = default;
  TerrainColumnSaveStamp(const UChunkManager &manager, glm::ivec3 ground,
                         int min_y, int max_y)
      : Owner(manager.GetInputRevisionIdentity()), Ground(ground),
        MinCy(FloorDiv(min_y, CHUNK_SIZE)), MaxCy(FloorDiv(max_y, CHUNK_SIZE))
  {
    if (max_y < min_y || int64_t(MaxCy) - MinCy + 1 > 65536)
      return;
    for (int cy = MinCy; cy <= MaxCy; ++cy)
      States.push_back(manager.CaptureTerrainSaveState({ground.x, cy, ground.z}));
  }
  template<class Storage> void AddBackingStorage(Storage &out) const
  {
    out.VectorBacking(States);
  }
  bool Matches(const UChunkManager &manager) const
  {
    if (States.empty() || Owner.lock() != manager.GetInputRevisionIdentity())
      return false;
    for (int cy = MinCy; cy <= MaxCy; ++cy)
      if (States[cy - MinCy] != manager.CaptureTerrainSaveState({Ground.x, cy, Ground.z}))
        return false;
    return true;
  }
  // Opt-in diagnostics only. Matches remains the sole stamp acceptance check.
  template<class Visitor>
  void VisitDifferences(const UChunkManager &manager, Visitor visit) const
  {
    if (States.empty() || Owner.lock() != manager.GetInputRevisionIdentity())
    {
      visit(Ground, 128);
      return;
    }
    for (int cy = MinCy; cy <= MaxCy; ++cy)
    {
      const glm::ivec3 coord(Ground.x, cy, Ground.z);
      const auto &a = States[cy - MinCy];
      const auto b = manager.CaptureTerrainSaveState(coord);
      const int mask = (a.terrain != b.terrain ? 1 : 0) |
                       (a.geometry != b.geometry ? 2 : 0) |
                       (a.content != b.content ? 4 : 0) |
                       (a.field != b.field ? 8 : 0) |
                       (a.light != b.light ? 16 : 0) |
                       (a.wetness != b.wetness ? 32 : 0) |
                       (a.weatherTime != b.weatherTime ? 64 : 0);
      if (mask)
        visit(coord, mask);
    }
  }
  bool Covers(glm::ivec3 ground, int min_y, int max_y) const
  {
    return ground == Ground && min_y <= max_y &&
           FloorDiv(min_y, CHUNK_SIZE) == MinCy &&
           FloorDiv(max_y, CHUNK_SIZE) == MaxCy;
  }

private:
  std::weak_ptr<const uint64_t> Owner;
  glm::ivec3 Ground{0};
  int MinCy{0}, MaxCy{-1};
  std::vector<UChunkManager::TerrainSaveState> States;
};

// Only a successfully written, still-current column can acknowledge edits.
// Preserve unrelated columns and edits outside the written vertical profile.
inline size_t AcknowledgeTerrainColumnEdits(
    const UChunkManager &manager,
    std::unordered_set<glm::ivec3, IVec3Hash> &dirty, glm::ivec3 ground,
    const TerrainColumnSaveStamp &stamp, int min_y, int max_y)
{
  if (!stamp.Covers(ground, min_y, max_y) || !stamp.Matches(manager))
    return 0;
  const int min_cy = FloorDiv(min_y, CHUNK_SIZE);
  const int max_cy = FloorDiv(max_y, CHUNK_SIZE);
  size_t count = 0;
  for (auto it = dirty.begin(); it != dirty.end();)
    if (it->x == ground.x && it->z == ground.z && it->y >= min_cy &&
        it->y <= max_cy)
    {
      it = dirty.erase(it);
      ++count;
    }
    else
      ++it;
  return count;
}

// An ACK belongs to one folder/column/batch and one expected operation. A
// stale or duplicate result cannot complete a newer column save.
class ColumnSaveCompletion
{
public:
  static constexpr int Light = std::numeric_limits<int>::min();
  static constexpr int Cleanup = Light + 1;
  ColumnSaveCompletion() = default;
  ColumnSaveCompletion(uint64_t id, std::string folder, glm::ivec3 ground,
                       int min_cy, int highest_cy, bool cleanup)
      : Id(id), Folder(std::move(folder)), Ground(ground), Slices(min_cy <= highest_cy)
  {
    Remaining.insert(Light);
    for (int cy = min_cy; cy <= highest_cy; ++cy) Remaining.insert(cy);
    if (cleanup) Remaining.insert(Cleanup);
  }
  template<class Storage> void AddBackingStorage(Storage &out) const
  {
    out.Text(Folder);
    out.Hash(Remaining);
  }
  bool Consume(const AsyncChunkSaveRequest &done)
  {
    if (!Id || done.saveBatchId != Id || done.worldFolder != Folder ||
        done.groundCoord != Ground || done.coord.x != Ground.x || done.coord.z != Ground.z)
      return false;
    int key = done.coord.y;
    switch (done.operation)
    {
    case AsyncSaveOperation::TerrainSlice:
      if (key == Light || key == Cleanup) return false;
      break;
    case AsyncSaveOperation::LightReceipts:
      key = Light;
      break;
    case AsyncSaveOperation::SliceRange:
      key = Cleanup;
      break;
    default:
      return false;
    }
    if (!Remaining.erase(key)) return false;
    Failed |= !done.success;
    return true;
  }
  bool Complete() const { return Id && Remaining.empty(); }
  bool Succeeded() const { return Complete() && !Failed; }
  /// Slice-writing batches must retire the column commit record.
  bool WritesSlices() const { return Slices; }
  uint64_t BatchId() const { return Id; }
private:
  uint64_t Id{0};
  std::string Folder;
  glm::ivec3 Ground{0};
  std::unordered_set<int> Remaining;
  bool Slices{false};
  bool Failed{false};
};
} // namespace cutum
