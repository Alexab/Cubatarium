#pragma once

// Internal job and credit layouts shared exclusively between AsyncChunkIO.cpp
// and Diagnostics/MemoryAccounting/AsyncChunkIoAccounting.cpp.
#include "Core/Environment.h"
#include "Core/Memory/RootStorageSource.h"
#include "World/IO/AsyncChunkIO.h"

namespace cutum
{

class UChunk;

inline bool IsTerrainIoStorageTraceEnabled() noexcept
{
  static const bool enabled =
      IsEnvironmentFlagEnabledUncached("CUBATARIUM_WORLD_MEMORY_PHASES");
  return enabled;
}

struct AsyncIoWorkerLocals
{
  const AsyncChunkLoadResult *load{};
  const AsyncChunkSaveRequest *save{};
  const AsyncColumnLightFlagsSaveResult *flags{};
  const std::vector<uint8_t> *encoded_bytes{};
  const std::string *file_name{}, *temporary_name{};
  const std::filesystem::path *target_path{}, *temporary_path{};
  const IoCodecStorage *codec{};
  const IoDiskIndexStorage *disk_index{};
  size_t flag_columns{};
  size_t receipt_count{};

  AsyncIoWorkerLocals() = default;
  explicit AsyncIoWorkerLocals(const AsyncChunkLoadResult &value) : load(&value) {}
  explicit AsyncIoWorkerLocals(const AsyncChunkSaveRequest &value) : save(&value) {}
  explicit AsyncIoWorkerLocals(const AsyncColumnLightFlagsSaveResult &value)
      : flags(&value)
  {
  }
};

struct AsyncIoCredit
{
  AsyncIoCredit(std::shared_ptr<std::atomic<size_t>> count, size_t slots) noexcept
      : outstanding(std::move(count)), slots(slots)
  {
  }
  ~AsyncIoCredit() { outstanding->fetch_sub(slots, std::memory_order_relaxed); }
  const std::shared_ptr<std::atomic<size_t>> outstanding;
  const size_t slots;
  const uint64_t identity{NewRootStorageEpoch()};
};

struct UAsyncChunkIO::SaveFlagsJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  std::string worldFolder;
  uint64_t revision;
  std::vector<glm::ivec2> completeColumns;
  std::string lightSignature;
  std::chrono::steady_clock::time_point enqueue_started;

  void operator()();
};

struct UAsyncChunkIO::IndexWarmupJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  UChunkStorageService &storage;
  std::string worldFolder;

  void operator()() const;
};

struct UAsyncChunkIO::LoadJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  const UWorldPersistence *producer;
  uint64_t storage_identity;
  glm::ivec3 coord;
  std::string filePath;
  ChunkGenerationToken token;
  const ChunkDiskFormat format;
  const std::chrono::steady_clock::time_point submitted_at;
  const double format_detect_ms;
  const bool trace_io;
  std::shared_ptr<std::atomic<bool>> cancellation;
  uint64_t demandId;
  UBlockRegistry &registry;
  const ChunkStorageSettings worker_storage_settings;
  bool includeColumnLight;
  std::string worldFolder;
  bool injectInvalidFrame;
  const std::shared_ptr<AsyncLoadReadProbeGate> read_probe_gate;

  void operator()() const;
};

struct UAsyncChunkIO::SaveReceiptsJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  glm::ivec3 column;
  std::shared_ptr<const PersistedColumnLight> receipts;
  std::string worldFolder;
  uint64_t saveBatchId;

  void operator()();
};

struct UAsyncChunkIO::SaveJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  const std::shared_ptr<const UChunk> snapshot;
  const ChunkStorageSettings settings;
  std::string worldFolder;
  glm::ivec3 coord;
  const glm::ivec3 ground;
  uint64_t saveBatchId;
  const std::shared_ptr<AsyncSaveWriteProbeGate> probe_gate;
  const int commitRecordTop;

  void operator()();
};

struct UAsyncChunkIO::RemoveSlices
{
  glm::ivec3 groundCoord;
  const int firstCy;
  const int lastCy;

  bool operator()(UChunkStorageService &worker_storage,
                  const std::string &folder, std::string &error,
                  const IoCodecProbe *probe) const;
};

struct UAsyncChunkIO::RemoveColumn
{
  glm::ivec3 groundCoord;
  const int maxWorldY;
  const int minWorldY;

  bool operator()(UChunkStorageService &worker_storage,
                  const std::string &folder, std::string &error,
                  const IoCodecProbe *probe) const;
};

struct UAsyncChunkIO::CleanupJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  UChunkStorageService &storage;
  glm::ivec3 groundCoord;
  glm::ivec3 resultCoord;
  std::string worldFolder;
  AsyncSaveOperation operation;
  const int64_t cleanupSliceCount;
  StorageCleanupJob cleanup;
  uint64_t saveBatchId;

  void operator()();
};

} // namespace cutum
