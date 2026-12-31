#include "World/IO/AsyncChunkIO.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Core/Platform/Log.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/IO/AsyncChunkIoJobsInternal.h"
#include "World/IO/AtomicWorldFile.h"
#include "World/IO/ChunkCodec.h"
#include "World/IO/ChunkStorageService.h"
#include "World/IO/ColumnLightFlagsWriter.h"
#include "World/IO/JsonChunkSerializer.h"
#include "World/Lighting/LightCacheCertificate.h"
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cutum
{
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace
{
bool IsAsyncChunkIoTraceEnabled()
{
  const char *value = std::getenv("CUBA_WORLD_COLUMN_SOURCE_TRACE");
  return value && value[0] == '1';
}

bool IsStreamingDetailTraceEnabled()
{
  const char *value = std::getenv("CUBA_STREAMING_DETAIL_TRACE");
  return value && value[0] == '1';
}

void LogColumnLightFlagsSaveResult(
    const AsyncColumnLightFlagsSaveResult &result)
{
  const bool trace_detail =
      IsStreamingDetailTraceEnabled() &&
      (result.worker_queue_wait_ms >= 10.0 ||
       result.worker_service_ms >= 50.0);
  if (result.success && !trace_detail)
    return;

  struct LogThrottle
  {
    std::mutex mutex;
    std::chrono::steady_clock::time_point next_log_at{};
    uint64_t suppressed{0};
  };
  static LogThrottle throttle;

  // Result diagnostics run on the dedicated save worker, and repeated failures
  // are rate-limited so a broken target cannot flood the log or stall saves.
  uint64_t suppressed = 0;
  {
    std::lock_guard<std::mutex> lock(throttle.mutex);
    const auto now = std::chrono::steady_clock::now();
    if (now < throttle.next_log_at)
    {
      ++throttle.suppressed;
      return;
    }
    suppressed = throttle.suppressed;
    throttle.suppressed = 0;
    throttle.next_log_at = now + std::chrono::seconds(1);
  }

  const std::string message =
      result.success
          ? "detail=light_flags_save_result revision=" +
                std::to_string(result.revision) +
                " folder=" + result.worldFolder +
                " success=1 worker_queue_wait_ms=" +
                std::to_string(result.worker_queue_wait_ms) +
                " worker_service_ms=" +
                std::to_string(result.worker_service_ms) +
                " suppressed_since_previous=" + std::to_string(suppressed)
          : "outcome=light_flags_write_failed folder=" + result.worldFolder +
                " revision=" + std::to_string(result.revision) +
                " error=" + result.error + " worker_queue_wait_ms=" +
                std::to_string(result.worker_queue_wait_ms) +
                " worker_service_ms=" +
                std::to_string(result.worker_service_ms) +
                " suppressed_since_previous=" + std::to_string(suppressed);
  CubatariumLogInfo(result.success ? "StreamingDetail" : "WorldColumnSave",
                    message);
}

template <class Call, class Observer>
decltype(auto) WithCodecProbe(bool enabled, const Call &call, Observer observe)
{
  if (!enabled)
    return call(nullptr);
  const IoCodecProbe probe{
      &observe, [](void *context, const IoCodecStorage &sample) noexcept
      { (*static_cast<Observer *>(context))(sample); }};
  return call(&probe);
}

// A slice file above the committed top may only appear once the column commit
// record is on disk. Jobs of one batch run concurrently; serialize the rare
// record creation (first saves and taller columns only).
bool EnsureColumnCommitRecord(const std::string &folder, glm::ivec3 ground,
                              int committedTop, std::error_code &error)
{
  static std::mutex record_mutex;
  std::lock_guard<std::mutex> lock(record_mutex);
  return UChunkCodec::BeginColumnCommit(folder, ground, committedTop, &error);
}

std::shared_ptr<AsyncIoCredit> ReserveIoCredits(
    const std::shared_ptr<std::atomic<size_t>> &counter, size_t limit,
    size_t slots)
{
  if (slots > limit)
    return {};
  auto count = counter->load(std::memory_order_relaxed);
  do
  {
    if (count > limit - slots)
      return {};
  } while (!counter->compare_exchange_weak(count, count + slots,
                                           std::memory_order_relaxed));
  try
  {
    return std::make_shared<AsyncIoCredit>(counter, slots);
  }
  catch (...)
  {
    counter->fetch_sub(slots, std::memory_order_relaxed);
    throw;
  }
}

} // namespace

void UAsyncChunkIO::SeedLoadDelivery(AsyncChunkLoadResult &r,
                                     const UWorldPersistence *producer,
                                     uint64_t storage_identity,
                                     const UBlockRegistry &registry) const noexcept
{
  auto &s = r.Delivery;
  s.producer = producer;
  s.registry = &registry;
  s.storage_identity = storage_identity;
  s.credit_identity = r.readCredit ? r.readCredit->identity : 0;
  s.demand = r.demandId;
  s.coord = r.coord;
  s.token = r.token;
  s.cancellation = r.cancellation;
}

void UAsyncChunkIO::PrepareLoadPublication(
    AsyncChunkLoadResult &r) const noexcept
{
  auto &s = r.Delivery;
  s.format = r.format;
  s.success = r.success;
  s.published = true;
  if (r.decodedBuffer)
    r.decodedBuffer->BindIoReadIdentity(s.credit_identity);
}

bool UAsyncChunkIO::IsTerrainLoadResultBound(
    const AsyncChunkLoadResult &r, const UWorldPersistence &producer,
    const UChunkStorageService &storage,
    const UBlockRegistry &registry) const noexcept
{
  const auto &s = r.Delivery;
  if (!s.published || s.producer != &producer || s.registry != &registry ||
      !s.storage_identity ||
      s.storage_identity != storage.GetKnownAirEvidenceIdentity() ||
      !r.readCredit || r.readCredit->slots != 1 || !s.credit_identity ||
      s.credit_identity != r.readCredit->identity ||
      r.readCredit->outstanding.get() != OutstandingLoads.get() ||
      r.readCredit->outstanding.owner_before(OutstandingLoads) ||
      OutstandingLoads.owner_before(r.readCredit->outstanding) ||
      r.coord != s.coord || r.demandId != s.demand ||
      r.token.coord != s.token.coord || r.token.sequence != s.token.sequence ||
      r.format != s.format || r.success != s.success || !r.cancellation ||
      r.cancellation->load(std::memory_order_acquire) ||
      s.cancellation.owner_before(r.cancellation) ||
      r.cancellation.owner_before(s.cancellation) ||
      s.cancellation.lock().get() != r.cancellation.get())
    return false;
  return r.decodedBuffer
             ? r.decodedBuffer->IsIoReadIdentity(s.credit_identity)
             : !r.success || r.format == ChunkDiskFormat::Absent;
}

std::shared_ptr<AsyncIoCredit> UAsyncChunkIO::ReserveTerrainWrites(size_t count)
{
  return ReserveIoCredits(OutstandingWrites, kMaxOutstandingWrites, count);
}

std::weak_ptr<std::atomic<size_t>> UAsyncChunkIO::TerrainWriteOwner(
    const std::shared_ptr<AsyncIoCredit> &credit) const noexcept
{
  if (!credit || !credit->slots || credit->slots > kMaxOutstandingWrites ||
      credit->outstanding.get() != OutstandingWrites.get() ||
      credit->outstanding.owner_before(OutstandingWrites) ||
      OutstandingWrites.owner_before(credit->outstanding))
    return {};
  return OutstandingWrites;
}

std::shared_ptr<AsyncIoCredit> UAsyncChunkIO::ReserveFlagSave()
{
  return ReserveIoCredits(OutstandingFlagSaves, kMaxOutstandingFlagSaves, 1);
}

AsyncIoAdmissionSource UAsyncChunkIO::ReadAdmissionSource() const
{
  AsyncIoAdmissionSource out;
  out.io = this;
  out.owners = {OutstandingLoads, OutstandingWrites, OutstandingFlagSaves,
                OutstandingIndexWarmups};
  out.admitted = {GetOutstandingLoadCount(), GetOutstandingWriteCount(),
                  GetOutstandingFlagSaveCount(),
                  GetOutstandingIndexWarmupCount()};
  out.limits[0] = kMaxOutstandingLoads;
  out.covered |= 1;
  out.limits[1] = kMaxOutstandingWrites;
  out.covered |= 2;
  out.limits[2] = kMaxOutstandingFlagSaves;
  out.covered |= 4;
  out.limits[3] = kMaxOutstandingIndexWarmups;
  out.covered |= 8;
  out.completed = {CompletedLoads.Size(), CompletedSaves.Size(),
                   CompletedColumnLightFlagsSaves.Size()};
  return out;
}

bool UAsyncChunkIO::IsAdmissionSourceBound(
    const AsyncIoAdmissionSource &source) const noexcept
{
  if (source.io != this || !source.Complete() ||
      source.limits != std::array<size_t, 4>{kMaxOutstandingLoads,
                                             kMaxOutstandingWrites,
                                             kMaxOutstandingFlagSaves,
                                             kMaxOutstandingIndexWarmups})
    return false;
  const std::array counters{&OutstandingLoads, &OutstandingWrites,
                            &OutstandingFlagSaves, &OutstandingIndexWarmups};
  for (size_t i = 0; i < counters.size(); ++i)
    if (source.owners[i].owner_before(*counters[i]) ||
        counters[i]->owner_before(source.owners[i]))
      return false;
  return true;
}

void UAsyncChunkIO::SaveFlagsJob::operator()()
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Flags,
                       AsyncIoWorkerStage::Entered, revision, {});
  const auto worker_started = std::chrono::steady_clock::now();
  AsyncColumnLightFlagsSaveResult result;
  result.writeCredit = credit;
  result.worldFolder = std::move(worldFolder);
  result.revision = revision;
  result.worker_queue_wait_ms = std::chrono::duration<double, std::milli>(
                                    worker_started - enqueue_started)
                                    .count();
  try
  {
    const std::string escaped_signature = json(lightSignature).dump();
    const std::filesystem::path target =
        std::filesystem::path(result.worldFolder) / "column_light.json";
    const std::filesystem::path temp = target.string() + ".tmp";
    const auto observe = [&](AsyncIoWorkerStage stage, size_t stack_bytes)
    {
      if ((!owner->WorkerProbe || !owner->WorkerProbe->phase.IsOpen()) &&
          !(stage == AsyncIoWorkerStage::Codec &&
            IsTerrainIoStorageTraceEnabled()))
        return;
      AsyncIoWorkerLocals locals(result);
      locals.target_path = &target;
      locals.temporary_path = &temp;
      locals.flag_columns = completeColumns.size();
      StlSourceStorage scratch;
      scratch.Text(escaped_signature);
      const IoCodecStorage codec{IoCodecKind::FlagsWrite,
                                 scratch.bytes.requested, 0, 0, stack_bytes,
                                 scratch.bytes.supported};
      locals.codec = &codec;
      owner->ObserveWorker(*this, AsyncIoJobKind::Flags, stage, revision,
                           locals);
    };
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec)
    {
      result.error = "create_directories: " + ec.message();
    }
    else
    {
      WorldFileWriteStage stage = WorldFileWriteStage::None;
      ec = WriteWorldFileAtomically(
          target, temp,
          [&](std::ostream &file)
          {
            {
              std::array<char, kFlagRowBufferBytes> row;
              observe(AsyncIoWorkerStage::Codec, row.size());
              SortUniqueColumnLightCacheColumns(completeColumns);
              StreamColumnLightFlags(file, completeColumns, escaped_signature,
                                     row);
              std::vector<glm::ivec2>{}.swap(completeColumns);
            }
            observe(AsyncIoWorkerStage::Encoded, 0);
          },
          WorldFileDurability::Flushed, &stage);
      if (!ec)
        result.success = true;
      else if (stage == WorldFileWriteStage::Open)
        result.error = "open_temp_failed";
      else if (stage == WorldFileWriteStage::Replace)
        result.error = "replace_failed: " + ec.message();
      else if (stage == WorldFileWriteStage::Flush)
        result.error = "flush_temp_failed: " + ec.message();
      else
        result.error = "write_temp_failed";
    }
  }
  catch (const std::exception &e)
  {
    result.error = std::string("exception: ") + e.what();
  }
  catch (...)
  {
    result.error = "unknown_exception";
  }
  std::vector<glm::ivec2>{}.swap(completeColumns);
  result.worker_service_ms = std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() -
                                 worker_started)
                                 .count();
  LogColumnLightFlagsSaveResult(result);
  const uint64_t result_revision = result.revision;
  double publish_wait_ms = 0.0;
  double publish_held_ms = 0.0;
  owner->ObserveWorker(*this, AsyncIoJobKind::Flags,
                       AsyncIoWorkerStage::BeforePublish, revision,
                       AsyncIoWorkerLocals(result));
  owner->CompletedColumnLightFlagsSaves.Push(std::move(result),
                                             &publish_wait_ms,
                                             &publish_held_ms);
  if (IsStreamingDetailTraceEnabled() &&
      (publish_wait_ms >= 1.0 || publish_held_ms >= 1.0))
  {
    const std::string message =
        "detail=light_flags_result_publish revision=" +
        std::to_string(result_revision) +
        " queue_wait_ms=" + std::to_string(publish_wait_ms) +
        " queue_held_ms=" + std::to_string(publish_held_ms);
    CubatariumLogInfo("StreamingDetail", message);
  }
}

bool UAsyncChunkIO::RequestSaveColumnLightFlags(
    std::string worldFolder, const uint64_t revision,
    std::vector<glm::ivec2> completeColumns, std::string lightSignature)
{
  auto credit = ReserveFlagSave();
  if (!credit)
    return false;
  QueueColumnLightFlagsSave(std::move(credit), std::move(worldFolder), revision,
                            std::move(completeColumns),
                            std::move(lightSignature));
  return true;
}

void UAsyncChunkIO::QueueColumnLightFlagsSave(
    std::shared_ptr<AsyncIoCredit> credit, std::string worldFolder,
    uint64_t revision, std::vector<glm::ivec2> columns,
    std::string lightSignature)
{
  const auto enqueue_started = std::chrono::steady_clock::now();
  ColumnLightFlagsPool.Enqueue(SaveFlagsJob{
      std::move(credit), this, std::move(worldFolder), revision,
      std::move(columns), std::move(lightSignature), enqueue_started});
}

void UAsyncChunkIO::IndexWarmupJob::operator()() const
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Warmup,
                       AsyncIoWorkerStage::Entered, 0, {});
  const bool fixture = owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen();
  const bool trace = IsTerrainIoStorageTraceEnabled();
  IoCodecStorage directory_peak;
  try
  {
    WithCodecProbe(
        fixture || trace,
        [&](const IoCodecProbe *probe)
        { storage.PrepareHighestChunkSliceIndex(worldFolder, probe); },
        [&](const IoCodecStorage &codec) noexcept
        {
          directory_peak = codec;
          AsyncIoWorkerLocals locals;
          locals.codec = &codec;
          owner->ObserveWorker(*this, AsyncIoJobKind::Warmup,
                               AsyncIoWorkerStage::Codec, 0, locals);
        });
  }
  catch (const std::filesystem::filesystem_error &error)
  {
    CubatariumLogInfo("WorldColumnSource", error.what());
    return;
  }
  if (!fixture && !trace)
    return;
  try
  {
    AsyncIoWorkerLocals locals;
    const auto index = storage.InspectDiskIndexStorage(&worldFolder);
    locals.disk_index = &index;
    if (!fixture && directory_peak.kind == IoCodecKind::DiskDirectoryEntry)
      locals.codec = &directory_peak;
    owner->ObserveWorker(*this, AsyncIoJobKind::Warmup,
                         AsyncIoWorkerStage::Finished, 0, locals);
  }
  catch (const std::exception &)
  {
  }
}

bool UAsyncChunkIO::RequestDiskIndexWarmup(UChunkStorageService &storage,
                                           const std::string &worldFolder)
{
  if (worldFolder.empty())
    return false;
  auto credit = ReserveIoCredits(OutstandingIndexWarmups,
                                 kMaxOutstandingIndexWarmups, 1);
  if (!credit)
    return false;
  EnqueueBackgroundIo(
      IndexWarmupJob{std::move(credit), this, storage, worldFolder});
  return true;
}

std::array<size_t, 4> UAsyncChunkIO::ReadLoadDeliveryLayout() noexcept
{
  return {sizeof(AsyncIoCredit), sizeof(LoadJob), sizeof(AsyncChunkLoadResult),
          sizeof(UChunkBuffer::Storage)};
}

void UAsyncChunkIO::LoadJob::operator()() const
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Load, AsyncIoWorkerStage::Entered,
                       demandId, {});
  const auto is_cancelled = [&]()
  { return cancellation && cancellation->load(std::memory_order_acquire); };
  if (is_cancelled())
  {
    owner->ObserveWorker(*this, AsyncIoJobKind::Load,
                         AsyncIoWorkerStage::Cancelled, demandId, {});
    return;
  }
  AsyncChunkLoadResult result;
  result.readCredit = credit;
  const auto codec_observer = [&](const IoCodecStorage &codec) noexcept
  {
    AsyncIoWorkerLocals locals(result);
    locals.codec = &codec;
    owner->ObserveWorker(*this, AsyncIoJobKind::Load, AsyncIoWorkerStage::Codec,
                         demandId, locals);
  };
  const auto observe = [&](AsyncIoWorkerStage stage)
  {
    owner->ObserveWorker(*this, AsyncIoJobKind::Load, stage, demandId,
                         AsyncIoWorkerLocals(result));
  };
  const auto publish = [&]
  {
    observe(AsyncIoWorkerStage::BeforePublish);
    owner->PushCompletedLoad(std::move(result));
  };
  result.coord = coord;
  result.demandId = demandId;
  result.token = token;
  result.cancellation = cancellation;
  owner->SeedLoadDelivery(result, producer, storage_identity, registry);
  result.format = format;
  result.submittedAt = submitted_at;
  result.formatDetectMs = format_detect_ms;
  if (trace_io)
    result.workerStartedAt = std::chrono::steady_clock::now();
  if (includeColumnLight)
  {
    result.columnLight = WithCodecProbe(
        owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen(),
        [&](const IoCodecProbe *probe)
        { return UChunkCodec::ReadColumnLight(worldFolder, coord, probe); },
        codec_observer);
  }
  if (is_cancelled())
  {
    observe(AsyncIoWorkerStage::Cancelled);
    return;
  }
  if (format == ChunkDiskFormat::Absent)
  {
    publish();
    return;
  }
  const auto open_started = result.workerStartedAt;
  std::ifstream file(filePath, std::ios::binary);
  if (trace_io)
  {
    result.fileOpenMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - open_started)
                            .count();
  }
  if (!file.is_open())
  {
    if (is_cancelled())
    {
      observe(AsyncIoWorkerStage::Cancelled);
      return;
    }
    if (trace_io)
      result.workerFinishedAt = std::chrono::steady_clock::now();
    publish();
    if (is_cancelled())
      owner->NoteLoadCancellation();
    return;
  }
  if (is_cancelled())
  {
    observe(AsyncIoWorkerStage::Cancelled);
    return;
  }
  if (format == ChunkDiskFormat::Binary)
  {
    const auto read_started = trace_io ? Clock::now() : Clock::time_point{};
    result.payload = UChunkCodec::ReadBinaryChunkBytes(file);
    file.close();
    observe(AsyncIoWorkerStage::ReadBytes);
    if (trace_io)
      result.fileReadMs =
          std::chrono::duration<double, std::milli>(Clock::now() - read_started)
              .count();
    result.success = !result.payload.empty();
  }
  else
  {
    result.success = file.peek() != std::char_traits<char>::eof();
  }

  if (is_cancelled())
  {
    observe(AsyncIoWorkerStage::Cancelled);
    owner->NoteLoadCancellation();
    return;
  }
  if (result.success)
  {
    result.injectedInvalidFrame = injectInvalidFrame;
    if (injectInvalidFrame && format == ChunkDiskFormat::Binary)
    {
      constexpr size_t encoded_x = sizeof(UBinaryChunkSerializer::kMagic) + 1;
      result.payload[result.payload.size() > encoded_x ? encoded_x : 0] ^= 1;
    }
    const auto deserialize_started = std::chrono::steady_clock::now();
    try
    {
      result.decodedBuffer = std::make_unique<UChunkBuffer>(WithCodecProbe(
          owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen(),
          [&](const IoCodecProbe *probe)
          {
            const BlockIdRemap *remap =
                worker_storage_settings.blockIdRemap.get();
            if (format == ChunkDiskFormat::Binary)
              return UChunkCodec::DeserializeChunk(result.payload, coord,
                                                   format, registry, remap,
                                                   probe);
            return UChunkCodec::DeserializeChunkStream(
                file, coord, format, registry, remap, probe,
                injectInvalidFrame);
          },
          codec_observer));
    }
    catch (...)
    {
      result.success = false;
      result.payload.clear();
    }
    result.deserializeMs = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() -
                               deserialize_started)
                               .count();
    observe(AsyncIoWorkerStage::Decoded);
    std::vector<uint8_t>().swap(result.payload);
  }
  if (file.is_open())
    file.close();
  if (read_probe_gate && read_probe_gate->demandId == demandId)
  {
    read_probe_gate->entered.store(true, std::memory_order_release);
    const auto deadline =
        std::chrono::steady_clock::now() + read_probe_gate->limit;
    while (!read_probe_gate->released.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    if (!read_probe_gate->released.load(std::memory_order_acquire))
    {
      read_probe_gate->timedOut.store(true, std::memory_order_release);
      result.success = false;
      result.decodedBuffer.reset();
    }
  }
  if (is_cancelled())
  {
    observe(AsyncIoWorkerStage::Cancelled);
    owner->NoteLoadCancellation();
    return;
  }
  if (trace_io)
    result.workerFinishedAt = std::chrono::steady_clock::now();
  publish();
  if (is_cancelled())
    owner->NoteLoadCancellation();
}

bool UAsyncChunkIO::RequestLoad(glm::ivec3 coord, UChunkStorageService &storage,
                                UBlockRegistry &registry,
                                const std::string &worldFolder,
                                ChunkGenerationToken token,
                                std::shared_ptr<std::atomic<bool>> cancellation,
                                uint64_t demandId, bool includeColumnLight,
                                bool injectInvalidFrame)
{
  return RequestLoadImpl(nullptr, coord, storage, registry, worldFolder, token,
                         std::move(cancellation), demandId, includeColumnLight,
                         injectInvalidFrame);
}

bool UAsyncChunkIO::RequestLoadImpl(
    const UWorldPersistence *producer, glm::ivec3 coord,
    UChunkStorageService &storage, UBlockRegistry &registry,
    const std::string &worldFolder, ChunkGenerationToken token,
    std::shared_ptr<std::atomic<bool>> cancellation, uint64_t demandId,
    bool includeColumnLight, bool injectInvalidFrame)
{
  if (cancellation && cancellation->load(std::memory_order_acquire))
    return false;
  auto credit = ReserveIoCredits(OutstandingLoads, kMaxOutstandingLoads, 1);
  if (!credit)
    return false;
  const bool trace_io = IsAsyncChunkIoTraceEnabled();
  const auto detect_started = trace_io ? std::chrono::steady_clock::now()
                                       : std::chrono::steady_clock::time_point{};
  const ChunkDiskFormat format = storage.DetectFormatOnDisk(worldFolder, coord);
  const double format_detect_ms =
      trace_io ? std::chrono::duration<double, std::milli>(
                     std::chrono::steady_clock::now() - detect_started)
                     .count()
               : 0.0;
  const auto submitted_at = trace_io ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point{};
  if (format == ChunkDiskFormat::Absent && !includeColumnLight)
  {
    AsyncChunkLoadResult result;
    result.readCredit = std::move(credit);
    result.coord = coord;
    result.demandId = demandId;
    result.token = token;
    result.cancellation = cancellation;
    result.submittedAt = submitted_at;
    if (trace_io)
      result.workerFinishedAt = std::chrono::steady_clock::now();
    result.formatDetectMs = format_detect_ms;
    SeedLoadDelivery(result, producer, storage.GetKnownAirEvidenceIdentity(),
                     registry);
    PushCompletedLoad(std::move(result));
    return true;
  }

  auto filePath = format == ChunkDiskFormat::Absent
                      ? std::string{}
                      : storage.ChunkFilePath(worldFolder, coord, format);
  const ChunkStorageSettings worker_storage_settings = storage.GetSettings();
  const auto read_probe_gate = LoadReadProbeGate;
  LoadPool.Enqueue(LoadJob{
      std::move(credit), this, producer, storage.GetKnownAirEvidenceIdentity(),
      coord, std::move(filePath), token, format, submitted_at, format_detect_ms,
      trace_io, cancellation, demandId, registry, worker_storage_settings,
      includeColumnLight, includeColumnLight ? worldFolder : std::string{},
      injectInvalidFrame, read_probe_gate});
  return true;
}

void UAsyncChunkIO::SaveReceiptsJob::operator()()
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Receipts,
                       AsyncIoWorkerStage::Entered, saveBatchId, {});
  AsyncChunkSaveRequest done;
  done.writeCredit = credit;
  done.saveBatchId = saveBatchId;
  done.coord = done.groundCoord = column;
  done.worldFolder = std::move(worldFolder);
  // Metadata never enters the terrain disk index or changes known-AIR evidence.
  done.operation = AsyncSaveOperation::LightReceipts;
  try
  {
    done.success =
        receipts &&
        WithCodecProbe(
            (owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen()) ||
                IsTerrainIoStorageTraceEnabled(),
            [&](const IoCodecProbe *probe)
            {
              return UChunkCodec::WriteColumnLight(done.worldFolder, column,
                                                   *receipts, nullptr, probe);
            },
            [&](const IoCodecStorage &codec) noexcept
            {
              AsyncIoWorkerLocals locals(done);
              locals.codec = &codec;
              locals.receipt_count = receipts->size();
              owner->ObserveWorker(*this, AsyncIoJobKind::Receipts,
                                   AsyncIoWorkerStage::Codec, saveBatchId,
                                   locals);
            });
    if (!done.success)
      done.error = "column_light_write_failed";
  }
  catch (const std::exception &error)
  {
    done.error = error.what();
  }
  owner->ObserveWorker(*this, AsyncIoJobKind::Receipts,
                       AsyncIoWorkerStage::BeforePublish, saveBatchId,
                       AsyncIoWorkerLocals(done));
  owner->CompletedSaves.Push(std::move(done));
}

bool UAsyncChunkIO::RequestSaveColumnLight(
    glm::ivec3 column, std::shared_ptr<const PersistedColumnLight> receipts,
    UChunkStorageService &, const std::string &worldFolder,
    uint64_t saveBatchId)
{
  if (receipts)
  {
    if (receipts->size() > kMaxColumnLightSections ||
        receipts->capacity() > kMaxColumnLightOwnerCapacity)
      return false;
    size_t remaining = kMaxColumnLightBytes;
    for (const auto &receipt : *receipts)
    {
      const size_t bytes = receipt ? PersistedLightBytes(*receipt) : 0;
      if (bytes > remaining)
        return false;
      remaining -= bytes;
    }
  }
  auto credit = ReserveTerrainWrites(1);
  if (!credit)
    return false;
  column.y = 0;
  EnqueueBackgroundIo(SaveReceiptsJob{std::move(credit), this, column,
                                      std::move(receipts), worldFolder,
                                      saveBatchId});
  return true;
}

void UAsyncChunkIO::SaveJob::operator()()
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Save, AsyncIoWorkerStage::Entered,
                       saveBatchId, {});
  AsyncChunkSaveRequest done;
  done.writeCredit = credit;
  done.saveBatchId = saveBatchId;
  done.coord = coord;
  done.groundCoord = ground;
  done.worldFolder = std::move(worldFolder);
  const auto finish =
      [this, &done](std::string error = {}, AsyncIoWorkerLocals locals = {})
  {
    done.success = error.empty();
    done.error = std::move(error);
    locals.save = &done;
    owner->ObserveWorker(*this, AsyncIoJobKind::Save,
                         AsyncIoWorkerStage::BeforePublish, saveBatchId,
                         locals);
    owner->CompletedSaves.Push(std::move(done));
  };

  try
  {
    if (!snapshot)
    {
      finish("chunk_missing_before_serialize");
      return;
    }
    if (probe_gate)
    {
      probe_gate->entered.store(true, std::memory_order_release);
      const auto deadline =
          std::chrono::steady_clock::now() + probe_gate->limit;
      while (!probe_gate->released.load(std::memory_order_acquire))
      {
        if (std::chrono::steady_clock::now() >= deadline)
        {
          finish("save_probe_gate_timeout");
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    // Current CCHK4/JSON4 serialization writes numeric block IDs and does not
    // consult registry/catalog state. Do not retain a mutable main-thread
    // registry reference across a reload/world switch.
    const SerializedChunk serialized = WithCodecProbe(
        owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen(),
        [&](const IoCodecProbe *probe)
        { return UChunkCodec::SerializeChunk(coord, *snapshot, settings, probe); },
        [&](const IoCodecStorage &codec) noexcept
        {
          AsyncIoWorkerLocals locals(done);
          locals.codec = &codec;
          owner->ObserveWorker(*this, AsyncIoJobKind::Save,
                               AsyncIoWorkerStage::Codec, saveBatchId, locals);
        });
    done.format = serialized.format;
    const auto filePath =
        UChunkCodec::ChunkFilePath(done.worldFolder, coord, serialized.format);
    AsyncIoWorkerLocals locals(done);
    locals.file_name = &filePath;
    locals.encoded_bytes = &serialized.bytes;

    std::error_code ec;
    std::filesystem::create_directories(
        std::filesystem::path(filePath).parent_path(), ec);
    if (ec)
    {
      finish("create_directories: " + ec.message(), locals);
      return;
    }
    const std::string tempPath = filePath + ".tmp";
    locals.temporary_name = &tempPath;
    owner->ObserveWorker(*this, AsyncIoJobKind::Save,
                         AsyncIoWorkerStage::Encoded, saveBatchId, locals);
    if (coord.y > commitRecordTop)
    {
      std::error_code record_error;
      if (!EnsureColumnCommitRecord(done.worldFolder, ground, commitRecordTop,
                                    record_error))
      {
        finish("commit_record_failed: " + record_error.message(), locals);
        return;
      }
    }
    const std::filesystem::path targetPath(filePath);
    const std::filesystem::path temporaryPath(tempPath);
    locals.target_path = &targetPath;
    locals.temporary_path = &temporaryPath;
    WorldFileWriteStage stage = WorldFileWriteStage::None;
    ec = WriteWorldFileAtomically(
        targetPath, temporaryPath,
        [&](std::ostream &file)
        {
          file.write(reinterpret_cast<const char *>(serialized.bytes.data()),
                     static_cast<std::streamsize>(serialized.bytes.size()));
        },
        TerrainFileDurability(), &stage);
    if (ec)
    {
      finish(stage == WorldFileWriteStage::Open ? std::string("open_temp_failed")
             : stage == WorldFileWriteStage::Replace
                 ? "replace_failed: " + ec.message()
             : stage == WorldFileWriteStage::Flush
                 ? "flush_temp_failed: " + ec.message()
                 : std::string("write_temp_failed"),
             locals);
      return;
    }

    if (serialized.format == ChunkDiskFormat::Binary &&
        settings.writeFormat == ChunkWriteFormat::Binary &&
        settings.deleteLegacyJsonOnBinarySave)
    {
      const std::string legacy_json = UChunkCodec::ChunkFilePath(
          done.worldFolder, coord, ChunkDiskFormat::Json);
      std::error_code cleanup_ec;
      std::filesystem::remove(legacy_json, cleanup_ec);
    }
    finish({}, locals);
  }
  catch (const std::exception &e)
  {
    finish(std::string("serialize_or_write_exception: ") + e.what());
  }
  catch (...)
  {
    finish("serialize_or_write_unknown_exception");
  }
}

bool UAsyncChunkIO::RequestSave(glm::ivec3 coord, UChunkStorageService &storage,
                                const std::string &worldFolder,
                                const UBlockWorld &world, UBlockRegistry &,
                                ChunkGenerationToken, uint64_t saveBatchId)
{
  auto credit = ReserveTerrainWrites(1);
  if (!credit)
    return false;
  auto job = MakeSaveJob(std::move(credit), coord, storage.GetSettings(),
                         worldFolder, world, saveBatchId);
  if (job.snapshot)
    EnqueueBackgroundIo(std::move(job));
  else
    job();
  return true;
}

UAsyncChunkIO::SaveJob UAsyncChunkIO::MakeSaveJob(
    std::shared_ptr<AsyncIoCredit> credit, glm::ivec3 coord,
    const ChunkStorageSettings &settings, const std::string &worldFolder,
    const UBlockWorld &world, uint64_t saveBatchId, int commitRecordTop)
{
  std::shared_ptr<const UChunk> snapshot =
      world.GetChunkManager().MakeTerrainSaveSnapshot(coord);
  const glm::ivec3 ground(coord.x, 0, coord.z);
  return SaveJob{std::move(credit), this,        std::move(snapshot), settings,
                 worldFolder,       coord,       ground,              saveBatchId,
                 SaveWriteProbeGate, commitRecordTop};
}

bool UAsyncChunkIO::RemoveSlices::operator()(
    UChunkStorageService &worker_storage, const std::string &folder,
    std::string &error, const IoCodecProbe *probe) const
{
  bool success = true;
  for (int64_t cy = firstCy; cy <= lastCy; ++cy)
  {
    if (!worker_storage.RemoveChunkSliceFromDisk(
            folder,
            glm::ivec3(groundCoord.x, static_cast<int>(cy), groundCoord.z),
            error.empty() ? &error : nullptr, probe))
      success = false;
  }
  return success;
}

bool UAsyncChunkIO::RemoveColumn::operator()(
    UChunkStorageService &worker_storage, const std::string &folder,
    std::string &error, const IoCodecProbe *probe) const
{
  return worker_storage.RemoveTerrainColumnFromDisk(
      folder, groundCoord, maxWorldY, &error, minWorldY, probe);
}

void UAsyncChunkIO::CleanupJob::operator()()
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Cleanup,
                       AsyncIoWorkerStage::Entered, saveBatchId, {});
  AsyncChunkSaveRequest done;
  done.writeCredit = credit;
  done.saveBatchId = saveBatchId;
  done.coord = resultCoord;
  done.groundCoord = groundCoord;
  done.worldFolder = std::move(worldFolder);
  done.operation = operation;
  done.cleanupSliceCount = cleanupSliceCount;
  const auto started = std::chrono::steady_clock::now();
  try
  {
    bool observed = false;
    done.success = WithCodecProbe(
        (owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen()) ||
            IsTerrainIoStorageTraceEnabled(),
        [&](const IoCodecProbe *probe)
        { return cleanup(storage, done.worldFolder, done.error, probe); },
        [&](const IoCodecStorage &codec) noexcept
        {
          if (observed)
            return;
          observed = true;
          AsyncIoWorkerLocals locals(done);
          locals.codec = &codec;
          owner->ObserveWorker(*this, AsyncIoJobKind::Cleanup,
                               AsyncIoWorkerStage::Codec, saveBatchId, locals);
        });
  }
  catch (const std::exception &e)
  {
    done.success = false;
    done.error = std::string("cleanup_exception: ") + e.what();
  }
  catch (...)
  {
    done.success = false;
    done.error = "cleanup_unknown_exception";
  }
  done.cleanupMs =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - started)
          .count();
  owner->ObserveWorker(*this, AsyncIoJobKind::Cleanup,
                       AsyncIoWorkerStage::BeforePublish, saveBatchId,
                       AsyncIoWorkerLocals(done));
  owner->CompletedSaves.Push(std::move(done));
}

UAsyncChunkIO::CleanupJob UAsyncChunkIO::MakeRemoveSlicesJob(
    std::shared_ptr<AsyncIoCredit> credit, glm::ivec3 ground, int firstCy,
    int lastCy, UChunkStorageService &storage, const std::string &worldFolder,
    uint64_t saveBatchId)
{
  const glm::ivec3 result(ground.x, firstCy, ground.z);
  return CleanupJob{std::move(credit),
                    this,
                    storage,
                    ground,
                    result,
                    worldFolder,
                    AsyncSaveOperation::SliceRange,
                    int64_t{lastCy} - firstCy + 1,
                    RemoveSlices{ground, firstCy, lastCy},
                    saveBatchId};
}

bool UAsyncChunkIO::RequestRemoveChunkSlices(
    glm::ivec3 groundCoord, int firstCy, int lastCy,
    UChunkStorageService &storage, const std::string &worldFolder,
    uint64_t saveBatchId)
{
  if (firstCy > lastCy)
    return false;
  auto credit = ReserveTerrainWrites(1);
  if (!credit)
    return false;
  groundCoord.y = 0;
  EnqueueBackgroundIo(MakeRemoveSlicesJob(std::move(credit), groundCoord,
                                          firstCy, lastCy, storage, worldFolder,
                                          saveBatchId));
  return true;
}

bool UAsyncChunkIO::RequestRemoveTerrainColumn(glm::ivec3 groundCoord,
                                               int maxWorldY, int minWorldY,
                                               UChunkStorageService &storage,
                                               const std::string &worldFolder)
{
  auto credit = ReserveTerrainWrites(1);
  if (!credit)
    return false;
  groundCoord.y = 0;
  EnqueueBackgroundIo(CleanupJob{
      std::move(credit), this, storage, groundCoord, groundCoord, worldFolder,
      AsyncSaveOperation::FullColumn, -1,
      RemoveColumn{groundCoord, maxWorldY, minWorldY}, 0});
  return true;
}

void UAsyncChunkIO::QueueTerrainColumnSave(
    std::shared_ptr<AsyncIoCredit> credit, glm::ivec3 ground, int firstCy,
    int highestCy, int lastCy, UChunkStorageService &storage,
    const std::string &worldFolder, const UBlockWorld &world,
    std::shared_ptr<const PersistedColumnLight> light, uint64_t saveBatchId,
    int commitRecordTop)
{
  std::vector<std::function<void()>> jobs;
  jobs.reserve(credit->slots);
  const auto settings = storage.GetSettings();
  jobs.emplace_back(SaveReceiptsJob{credit, this, ground, std::move(light),
                                    worldFolder, saveBatchId});
  for (int cy = firstCy; cy <= highestCy; ++cy)
    jobs.emplace_back(MakeSaveJob(credit, {ground.x, cy, ground.z}, settings,
                                  worldFolder, world, saveBatchId,
                                  commitRecordTop));
  if (firstCy <= highestCy && highestCy < lastCy)
    jobs.emplace_back(MakeRemoveSlicesJob(credit, ground, highestCy + 1, lastCy,
                                          storage, worldFolder, saveBatchId));
  auto &pool = BackgroundIoPool ? *BackgroundIoPool : LoadPool;
  pool.EnqueueBatch(std::move(jobs));
}

std::vector<AsyncChunkLoadResult> UAsyncChunkIO::DrainLoads()
{
  return CompletedLoads.DrainAll();
}

std::vector<AsyncChunkLoadResult> UAsyncChunkIO::DrainLoadsUpTo(
    std::size_t max_count)
{
  return CompletedLoads.DrainUpTo(max_count);
}

std::vector<AsyncChunkSaveRequest> UAsyncChunkIO::DrainSaves()
{
  return CompletedSaves.DrainAll();
}

std::vector<AsyncColumnLightFlagsSaveResult>
UAsyncChunkIO::DrainColumnLightFlagsSaves(double *mutex_wait_ms,
                                          double *mutex_held_ms)
{
  return CompletedColumnLightFlagsSaves.DrainAll(mutex_wait_ms, mutex_held_ms);
}

bool UAsyncChunkIO::WaitForColumnLightFlagsSaveIdleFor(
    const std::chrono::milliseconds timeout)
{
  return ColumnLightFlagsPool.WaitIdleFor(timeout);
}

void UAsyncChunkIO::WaitForColumnLightFlagsSaveIdle()
{
  ColumnLightFlagsPool.WaitIdle();
}

bool UAsyncChunkIO::CompletedColumnLightFlagsSavesEmpty() const
{
  return CompletedColumnLightFlagsSaves.Empty();
}

void UAsyncChunkIO::WaitIdle()
{
  LoadPool.WaitIdle();
  if (BackgroundIoPool)
    BackgroundIoPool->WaitIdle();
}

bool UAsyncChunkIO::WaitIdleFor(const std::chrono::milliseconds timeout)
{
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  if (!LoadPool.WaitIdleFor(timeout))
    return false;
  if (!BackgroundIoPool)
    return true;
  const auto now = std::chrono::steady_clock::now();
  const auto remaining =
      now < deadline ? std::chrono::duration_cast<std::chrono::milliseconds>(
                           deadline - now)
                     : std::chrono::milliseconds(0);
  return BackgroundIoPool->WaitIdleFor(remaining);
}

void UAsyncChunkIO::CancelPending()
{
  LoadPool.CancelPendingJobs();
  if (BackgroundIoPool)
    BackgroundIoPool->CancelPendingJobs();
}

void UAsyncChunkIO::NoteLoadCancellation()
{
  CancelledLoadSweepPending.store(true, std::memory_order_release);
}

std::size_t UAsyncChunkIO::DiscardCancelledLoads()
{
  if (!CancelledLoadSweepPending.exchange(false, std::memory_order_acq_rel))
    return 0;
  return CompletedLoads.EraseIf(
      [](const AsyncChunkLoadResult &result)
      {
        return result.cancellation &&
               result.cancellation->load(std::memory_order_acquire);
      });
}

bool UAsyncChunkIO::CompletedLoadsEmpty() const
{
  return CompletedLoads.Empty();
}

bool UAsyncChunkIO::CompletedSavesEmpty() const
{
  return CompletedSaves.Empty();
}

UChunkBuffer ParseChunkJsonToBuffer(const std::string &jsonText,
                                    glm::ivec3 chunkCoord,
                                    UBlockRegistry &registry)
{
  UJsonChunkSerializer serializer;
  std::vector<uint8_t> bytes(jsonText.begin(), jsonText.end());
  return serializer.Deserialize(bytes, chunkCoord, registry);
}

std::string SerializeChunkToJson(glm::ivec3 chunkCoord, const UChunk &chunk,
                                 UBlockRegistry &registry)
{
  UJsonChunkSerializer serializer;
  const SerializedChunk serialized =
      serializer.Serialize(chunkCoord, chunk, registry);
  return std::string(serialized.bytes.begin(), serialized.bytes.end());
}

} // namespace cutum
