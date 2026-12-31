#include "World/IO/DiskChunkIndex.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Diagnostics/MemoryAccounting/CatalogFilesystemSourceEnvelope.h"
#include <algorithm>
#include <filesystem>
#include <string_view>

namespace cutum
{

void UDiskChunkIndex::DiskTerrainColumnIndex::RecordSlice(
    DiskTerrainColumnKey column, int cy)
{
  auto found = slice_cys.find(column);
  if (found == slice_cys.end())
    slice_cys.emplace(column, std::vector<int>{cy});
  else
    UChunkCodec::InsertDiskSlice(found->second, cy);
}

bool UDiskChunkIndex::DiskTerrainColumnIndex::MarkDirty(
    DiskTerrainColumnKey column)
{
  ++dirty_generation;
  const auto found = slice_cys.find(column);
  if (found == slice_cys.end() || dirty_columns.count(column))
    return true;
  const auto slots = found->second.capacity();
  if (dirty_columns.size() >= kMaxDirtyDiskColumns ||
      slots > kMaxDirtyDiskSliceSlots - dirty_slice_slots)
    return false;
  dirty_columns.insert(column);
  dirty_slice_slots += slots;
  return true;
}

std::string UDiskChunkIndex::FolderIndexKey(const std::string &worldFolder)
{
  return std::filesystem::path(UChunkCodec::ChunksDir(worldFolder))
      .lexically_normal()
      .string();
}

std::unordered_map<std::string,
                   UDiskChunkIndex::DiskTerrainColumnIndex>::iterator
UDiskChunkIndex::FindExistingFolderLocked(
    std::unordered_map<std::string, DiskTerrainColumnIndex> &indexes,
    const std::string &worldFolder)
{
  // Known-air validation probes the same folder for each column. Match an
  // already-normalized key without allocating a filesystem path for every
  // stamp. Aliases (including "..") still fall back to lexical normalization.
  constexpr std::string_view suffix = "/chunks";
  for (auto it = indexes.begin(); it != indexes.end(); ++it)
  {
    const auto &key = it->first;
    if (key.size() != worldFolder.size() + suffix.size())
      continue;
    bool equal = true;
    for (size_t i = 0; i < key.size(); ++i)
    {
      const char c = i < worldFolder.size()
                         ? worldFolder[i]
                         : suffix[i - worldFolder.size()];
#ifdef _WIN32
      if (key[i] != (c == '/' ? '\\' : c))
#else
      if (key[i] != c)
#endif
      {
        equal = false;
        break;
      }
    }
    if (equal)
      return it;
  }
  return indexes.end();
}

void UDiskChunkIndex::BuildIndexFromDisk(const std::string &worldFolder,
                                         DiskTerrainColumnIndex &index,
                                         IoCodecStorage *directory_peak)
{
  const std::filesystem::path chunks_dir(UChunkCodec::ChunksDir(worldFolder));
  if (!std::filesystem::exists(chunks_dir) ||
      !std::filesystem::is_directory(chunks_dir))
  {
    index.initialized = true;
    return;
  }

  for (const auto &entry : std::filesystem::directory_iterator(chunks_dir))
  {
    const std::string extension = entry.path().extension().string();
    const auto observe_entry = [&](const std::string *stem)
    {
      if (!directory_peak)
        return;
      const auto layout = GetCatalogFilesystemLayout();
      StlSourceStorage storage;
      storage.Add(layout.simple_shared_block);
      storage.Text(chunks_dir.native());
      storage.Text(entry.path().native());
      storage.Text(extension);
      if (stem)
        storage.Text(*stem);
      const bool supported = layout.supported && storage.bytes.supported;
      if (directory_peak->kind == IoCodecKind::Count)
      {
        directory_peak->kind = IoCodecKind::DiskDirectoryEntry;
        directory_peak->supported = supported;
        directory_peak->stack_buffer_bytes =
            sizeof(chunks_dir) + layout.iterator_inline;
      }
      directory_peak->supported &= supported;
      directory_peak->scratch_bytes =
          (std::max)(storage.bytes.requested, directory_peak->scratch_bytes);
    };
    if (!UChunkCodec::IsChunkSliceExtension(extension))
    {
      observe_entry(nullptr);
      continue;
    }
    const std::string stem = entry.path().stem().string();
    observe_entry(&stem);
    if (const auto coord = UChunkCodec::ParseDiskSliceStem(stem))
      index.RecordSlice({coord->x, coord->z}, coord->y);
  }
  index.initialized = true;
}

std::vector<int> UDiskChunkIndex::ScanDiskColumnSlices(
    const std::string &worldFolder, glm::ivec3 groundCoord)
{
  const std::filesystem::path chunks_dir(UChunkCodec::ChunksDir(worldFolder));
  if (!std::filesystem::exists(chunks_dir) ||
      !std::filesystem::is_directory(chunks_dir))
  {
    return {};
  }
  std::vector<int> slices;
  for (const auto &entry : std::filesystem::directory_iterator(chunks_dir))
  {
    const std::string extension = entry.path().extension().string();
    if (!UChunkCodec::IsChunkSliceExtension(extension))
      continue;
    const auto coord =
        UChunkCodec::ParseDiskSliceStem(entry.path().stem().string());
    if (coord && coord->x == groundCoord.x && coord->z == groundCoord.z)
      UChunkCodec::InsertDiskSlice(slices, coord->y);
  }
  return slices;
}

void UDiskChunkIndex::InsertBuiltIndexLocked(
    const std::string &cacheKey, DiskTerrainColumnIndex &&built) const
{
  auto found = IndexByFolder.find(cacheKey);
  if (found == IndexByFolder.end())
  {
    if (IndexByFolder.size() == kMaxCachedDiskIndexes)
    {
      IndexByFolder.erase(std::min_element(
          IndexByFolder.begin(), IndexByFolder.end(),
          [](const auto &a, const auto &b)
          { return a.second.last_access < b.second.last_access; }));
    }
    found = IndexByFolder.emplace(cacheKey, std::move(built)).first;
    BumpRevision();
  }
  found->second.last_access = ++AccessSequence;
}

bool UDiskChunkIndex::ApplyRefreshedColumnLocked(
    DiskTerrainColumnKey column, std::vector<int> &&slices,
    DiskTerrainColumnIndex &index) const
{
  const auto dirty = index.dirty_columns.find(column);
  if (dirty == index.dirty_columns.end())
    return true;
  const auto previous = index.slice_cys.find(column);
  const bool removed = slices.empty();
  index.dirty_slice_slots -= previous->second.capacity();
  if (removed)
    index.slice_cys.erase(previous);
  else
    previous->second = std::move(slices);
  index.dirty_columns.erase(dirty);
  BumpRevision();

  // Retire bucket history after substantial shrinkage. A failed compaction
  // still leaves this lookup valid; its caller drops the cached folder.
  const auto buckets = index.slice_cys.bucket_count();
  if (removed && buckets > 16 && index.slice_cys.size() < buckets / 4)
  {
    try
    {
      // MSVC rehash retains a larger existing table. Reserve a fresh table and
      // move the original nodes without copying their packed slices.
      decltype(index.slice_cys) compact;
      compact.reserve((std::max)(size_t{8}, index.slice_cys.size() * 2));
      compact.merge(index.slice_cys);
      index.slice_cys.swap(compact);
    }
    catch (const std::bad_alloc &)
    {
      return false;
    }
  }
  return true;
}

UDiskChunkIndex::DiskColumnEvidence UDiskChunkIndex::LookupColumn(
    const std::string &worldFolder, glm::ivec3 coord, bool checkSlice) const
{
  const DiskTerrainColumnKey column{coord.x, coord.z};
  std::string cache_key;
  bool has_key = false;

  for (;;)
  {
    bool need_build = false;
    bool need_refresh = false;
    uint64_t observed_dirty_gen = 0;

    {
      std::lock_guard<std::mutex> lock(CacheMutex);
      const auto found = has_key ? IndexByFolder.find(cache_key)
                                 : FindExistingFolderLocked(IndexByFolder,
                                                            worldFolder);

      if (found == IndexByFolder.end())
      {
        need_build = true;
      }
      else
      {
        auto &index = found->second;
        index.last_access = ++AccessSequence;
        if (index.dirty_columns.count(column) != 0)
        {
          if (!has_key)
          {
            cache_key = found->first;
            has_key = true;
          }
          observed_dirty_gen = index.dirty_generation;
          need_refresh = true;
        }
        else
        {
          DiskColumnEvidence evidence;
          const auto cached = index.slice_cys.find(column);
          if (cached != index.slice_cys.end())
          {
            const auto &slices = cached->second;
            evidence.highest = slices.back();
            evidence.slice_present =
                checkSlice &&
                std::binary_search(slices.begin(), slices.end(), coord.y);
          }
          return evidence;
        }
      }
    }

    if (need_build)
    {
      if (!has_key)
      {
        cache_key = FolderIndexKey(worldFolder);
        has_key = true;
      }
      // Build directory index completely outside CacheMutex.
      DiskTerrainColumnIndex built;
      BuildIndexFromDisk(worldFolder, built, nullptr);
      std::lock_guard<std::mutex> lock(CacheMutex);
      InsertBuiltIndexLocked(cache_key, std::move(built));
      continue;
    }

    if (need_refresh)
    {
      // Scan column slices completely outside CacheMutex.
      auto slices = ScanDiskColumnSlices(worldFolder, coord);
      std::lock_guard<std::mutex> lock(CacheMutex);
      const auto found = IndexByFolder.find(cache_key);
      if (found == IndexByFolder.end())
        continue;
      auto &index = found->second;
      if (index.dirty_generation != observed_dirty_gen)
        continue;
      const bool retain =
          ApplyRefreshedColumnLocked(column, std::move(slices), index);
      DiskColumnEvidence evidence;
      const auto cached = index.slice_cys.find(column);
      if (cached != index.slice_cys.end())
      {
        const auto &current_slices = cached->second;
        evidence.highest = current_slices.back();
        evidence.slice_present =
            checkSlice && std::binary_search(current_slices.begin(),
                                             current_slices.end(), coord.y);
      }
      if (!retain)
        IndexByFolder.erase(found);
      return evidence;
    }
  }
}

void UDiskChunkIndex::PrepareIndex(const std::string &worldFolder,
                                   const IoCodecProbe *probe) const
{
  const std::string cache_key = FolderIndexKey(worldFolder);
  {
    std::lock_guard<std::mutex> lock(CacheMutex);
    const auto found = IndexByFolder.find(cache_key);
    if (found != IndexByFolder.end())
    {
      found->second.last_access = ++AccessSequence;
      return;
    }
  }

  // Scan chunks directory outside CacheMutex, then swap into the cache.
  IoCodecStorage directory_peak;
  DiskTerrainColumnIndex built;
  BuildIndexFromDisk(worldFolder, built, probe ? &directory_peak : nullptr);
  {
    std::lock_guard<std::mutex> lock(CacheMutex);
    InsertBuiltIndexLocked(cache_key, std::move(built));
  }
  // Invoke observer outside CacheMutex so directory iterator scratch is never
  // attributed to live roots.
  if (probe && directory_peak.kind == IoCodecKind::DiskDirectoryEntry)
    probe->sample(probe->context, directory_peak);
}

void UDiskChunkIndex::RecordChunkSliceSaved(const std::string &worldFolder,
                                            glm::ivec3 chunkCoord) const
{
  std::string cache_key;
  bool has_key = false;
  try
  {
    cache_key = FolderIndexKey(worldFolder);
    has_key = true;
    const DiskTerrainColumnKey column{chunkCoord.x, chunkCoord.z};
    uint64_t observed_dirty_gen = 0;
    bool need_disk_verify = false;
    {
      std::lock_guard<std::mutex> lock(CacheMutex);
      const auto folder_index = IndexByFolder.find(cache_key);
      if (folder_index != IndexByFolder.end() &&
          folder_index->second.initialized &&
          !folder_index->second.dirty_columns.count(column))
      {
        const auto &index = folder_index->second;
        const auto found = index.slice_cys.find(column);
        if (found == index.slice_cys.end() ||
            !std::binary_search(found->second.begin(), found->second.end(),
                                chunkCoord.y))
        {
          observed_dirty_gen = index.dirty_generation;
          need_disk_verify = true;
        }
      }
    }

    if (need_disk_verify)
    {
      // Verify file existence outside CacheMutex; an acknowledgement can
      // arrive after a later removal.
      std::error_code ec;
      const bool exists =
          std::filesystem::exists(
              UChunkCodec::ChunkFilePath(worldFolder, chunkCoord,
                                         ChunkDiskFormat::Binary),
              ec) ||
          (!ec && std::filesystem::exists(
                      UChunkCodec::ChunkFilePath(worldFolder, chunkCoord,
                                                 ChunkDiskFormat::Json),
                      ec));
      std::lock_guard<std::mutex> lock(CacheMutex);
      const auto folder_index = IndexByFolder.find(cache_key);
      if (folder_index != IndexByFolder.end())
      {
        if (ec)
        {
          IndexByFolder.erase(folder_index);
        }
        else if (exists && folder_index->second.initialized &&
                 folder_index->second.dirty_generation == observed_dirty_gen &&
                 !folder_index->second.dirty_columns.count(column))
        {
          folder_index->second.RecordSlice(column, chunkCoord.y);
        }
      }
    }
  }
  catch (const std::bad_alloc &)
  {
    // The file is already committed. Retire any index that may be stale so a
    // later lookup rebuilds from the actual disk state.
    std::lock_guard<std::mutex> lock(CacheMutex);
    if (has_key)
      IndexByFolder.erase(cache_key);
    else
      IndexByFolder.clear();
  }
  BumpRevision();
}

void UDiskChunkIndex::MarkColumnDirty(const std::string &worldFolder,
                                      glm::ivec3 groundCoord) const
{
  const std::string cache_key = FolderIndexKey(worldFolder);
  const DiskTerrainColumnKey column{groundCoord.x, groundCoord.z};
  std::lock_guard<std::mutex> lock(CacheMutex);
  const auto folder_index = IndexByFolder.find(cache_key);
  if (folder_index != IndexByFolder.end() && folder_index->second.initialized)
  {
    try
    {
      if (!folder_index->second.MarkDirty(column))
        IndexByFolder.erase(folder_index);
    }
    catch (const std::bad_alloc &)
    {
      IndexByFolder.erase(folder_index);
    }
    BumpRevision();
  }
}

void UDiskChunkIndex::InvalidateFolder(const std::string &worldFolder) const
{
  const std::string cache_key = FolderIndexKey(worldFolder);
  {
    std::lock_guard<std::mutex> lock(CacheMutex);
    IndexByFolder.erase(cache_key);
  }
  BumpRevision();
}

IoDiskIndexStorage UDiskChunkIndex::InspectStorage(
    const std::string *worldFolder) const
{
  const auto selected_key =
      worldFolder ? FolderIndexKey(*worldFolder) : std::string{};
  std::lock_guard<std::mutex> lock(CacheMutex);
  IoDiskIndexStorage result;
  StlSourceStorage storage, slices;
  const auto table = [&](const auto &values)
  {
    ++result.tables;
    result.nodes += values.size();
    result.bucket_slots += values.bucket_count();
    storage.Hash(values);
  };
  result.folders = IndexByFolder.size();
  table(IndexByFolder);
  for (const auto &[path, index] : IndexByFolder)
  {
    const bool selected = worldFolder && path == selected_key;
    if (selected)
    {
      result.selected_initialized = index.initialized;
      result.selected_columns = index.slice_cys.size();
    }
    storage.Text(path);
    result.initialized += index.initialized;
    result.heights += index.slice_cys.size();
    result.columns += index.slice_cys.size();
    result.dirty += index.dirty_columns.size();
    result.dirty_slice_slots += index.dirty_slice_slots;
    table(index.slice_cys);
    table(index.dirty_columns);
    for (const auto &entry : index.slice_cys)
    {
      result.slices += entry.second.size();
      if (selected)
        result.selected_slices += entry.second.size();
      result.slice_slots += entry.second.capacity();
      slices.Buffer(entry.second.capacity(), sizeof(int));
    }
  }
  result.slice_requested = slices.bytes.requested;
  storage.Add(result.slice_requested);
  result.requested = storage.bytes.requested;
  result.supported = storage.bytes.supported && slices.bytes.supported;
  return result;
}

} // namespace cutum
