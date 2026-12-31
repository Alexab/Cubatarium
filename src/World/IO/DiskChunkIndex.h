#pragma once

#include "World/IO/ChunkCodec.h"
#include "World/IO/IoCodecStorage.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

// Thread-safe per-world directory index of chunk slices on disk.
// All directory_iterator and filesystem::exists probes execute outside the
// internal cache mutex; results are swapped/merged under a short lock.
class UDiskChunkIndex
{
public:
  static constexpr size_t kMaxCachedDiskIndexes = 4;
  static constexpr size_t kMaxDirtyDiskColumns = 256;
  static constexpr size_t kMaxDirtyDiskSliceSlots = kMaxDirtyDiskColumns * 64;

  struct DiskColumnEvidence
  {
    int highest{kNoChunkSliceOnDisk};
    bool slice_present{false};
  };

  DiskColumnEvidence LookupColumn(const std::string &worldFolder,
                                  glm::ivec3 coord, bool checkSlice) const;
  void PrepareIndex(const std::string &worldFolder,
                    const IoCodecProbe *probe = nullptr) const;
  void RecordChunkSliceSaved(const std::string &worldFolder,
                             glm::ivec3 chunkCoord) const;
  void MarkColumnDirty(const std::string &worldFolder,
                       glm::ivec3 groundCoord) const;
  void InvalidateFolder(const std::string &worldFolder) const;
  IoDiskIndexStorage InspectStorage(
      const std::string *worldFolder = nullptr) const;

  static std::string FolderIndexKey(const std::string &worldFolder);
  static std::vector<int> ScanDiskColumnSlices(const std::string &worldFolder,
                                               glm::ivec3 groundCoord);

  uint64_t GetRevision() const noexcept
  {
    return KnownAirEvidenceRevision.load(std::memory_order_acquire);
  }
  void BumpRevision() const noexcept
  {
    KnownAirEvidenceRevision.fetch_add(1, std::memory_order_release);
  }

private:
  struct DiskTerrainColumnKey
  {
    int x{0};
    int z{0};

    bool operator==(const DiskTerrainColumnKey &other) const noexcept
    {
      return x == other.x && z == other.z;
    }
  };

  struct DiskTerrainColumnKeyHash
  {
    size_t operator()(const DiskTerrainColumnKey &key) const noexcept
    {
      const uint64_t packed =
          (static_cast<uint64_t>(static_cast<uint32_t>(key.x)) << 32) |
          static_cast<uint32_t>(key.z);
      return std::hash<uint64_t>{}(packed);
    }
  };

  struct DiskTerrainColumnIndex
  {
    bool initialized{false};
    uint64_t last_access{0};
    uint64_t dirty_generation{0};
    std::unordered_map<DiskTerrainColumnKey, std::vector<int>,
                       DiskTerrainColumnKeyHash>
        slice_cys;
    std::unordered_set<DiskTerrainColumnKey, DiskTerrainColumnKeyHash>
        dirty_columns;
    size_t dirty_slice_slots{0};

    void RecordSlice(DiskTerrainColumnKey column, int cy);
    bool MarkDirty(DiskTerrainColumnKey column);
  };

  static void BuildIndexFromDisk(const std::string &worldFolder,
                                 DiskTerrainColumnIndex &index,
                                 IoCodecStorage *directory_peak = nullptr);
  static auto FindExistingFolderLocked(
      std::unordered_map<std::string, DiskTerrainColumnIndex> &indexes,
      const std::string &worldFolder)
      -> std::unordered_map<std::string, DiskTerrainColumnIndex>::iterator;
  void InsertBuiltIndexLocked(const std::string &cacheKey,
                              DiskTerrainColumnIndex &&built) const;
  bool ApplyRefreshedColumnLocked(DiskTerrainColumnKey column,
                                  std::vector<int> &&slices,
                                  DiskTerrainColumnIndex &index) const;

  mutable std::atomic<uint64_t> KnownAirEvidenceRevision{0};
  mutable std::mutex CacheMutex;
  mutable uint64_t AccessSequence{0};
  mutable std::unordered_map<std::string, DiskTerrainColumnIndex>
      IndexByFolder;
};

} // namespace cutum
