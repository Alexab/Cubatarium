#include "World/IO/AsyncChunkIO.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/Memory/CallbackStorageSource.h"
#include <type_traits>
#include "Core/Memory/NameStorageSource.h"
#include "Core/Memory/RootStorageSource.h"
#include "Core/Memory/StlSourceStorage.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/IO/AtomicWorldFile.h"
#include "World/IO/ChunkStorageService.h"
#include "World/IO/ColumnLightFlagsWriter.h"
#include "World/IO/JsonChunkSerializer.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Lighting/LightCacheCertificate.h"
#include <charconv>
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

bool IsTerrainIoStorageTraceEnabled() noexcept
{
  static const bool enabled = IsEnvironmentFlagEnabledUncached("CUBATARIUM_WORLD_MEMORY_PHASES");
  return enabled;
}

const char *TerrainIoStorageKindName(AsyncIoJobKind kind) noexcept
{
  switch (kind)
  {
  case AsyncIoJobKind::Load: return "read";
  case AsyncIoJobKind::Save: return "write";
  case AsyncIoJobKind::Flags: return "flags";
  case AsyncIoJobKind::Receipts: return "receipts";
  case AsyncIoJobKind::Cleanup: return "cleanup";
  case AsyncIoJobKind::Warmup: return "index";
  default: return "";
  }
}

bool IsTerrainMetadataStorageKind(AsyncIoJobKind kind) noexcept
{
  return kind == AsyncIoJobKind::Receipts || kind == AsyncIoJobKind::Cleanup;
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
  {
    return;
  }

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

  const std::string message = result.success
      ? "detail=light_flags_save_result revision=" +
            std::to_string(result.revision) + " folder=" + result.worldFolder +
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
} // namespace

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
  explicit AsyncIoWorkerLocals(const AsyncColumnLightFlagsSaveResult &value) : flags(&value) {}
};

namespace
{
template<class Call, class Observer>
decltype(auto) WithCodecProbe(bool enabled, const Call &call, Observer observe)
{
  if (!enabled)
    return call(nullptr);
  const IoCodecProbe probe{&observe, [](void *context, const IoCodecStorage &sample) noexcept {
    (*static_cast<Observer *>(context))(sample);
  }};
  return call(&probe);
}
} // namespace

struct AsyncIoCredit
{
  AsyncIoCredit(std::shared_ptr<std::atomic<size_t>> count, size_t slots) noexcept
      : outstanding(std::move(count)), slots(slots) {}
  ~AsyncIoCredit() { outstanding->fetch_sub(slots, std::memory_order_relaxed); }
  const std::shared_ptr<std::atomic<size_t>> outstanding;
  const size_t slots;
  const uint64_t identity{NewRootStorageEpoch()};
};

void UAsyncChunkIO::SeedLoadDelivery(AsyncChunkLoadResult &r,const UWorldPersistence *producer,
    uint64_t storage_identity,const UBlockRegistry &registry) const noexcept
{
  auto &s=r.Delivery;s.producer=producer;s.registry=&registry;s.storage_identity=storage_identity;
  s.credit_identity=r.readCredit?r.readCredit->identity:0;s.demand=r.demandId;s.coord=r.coord;s.token=r.token;s.cancellation=r.cancellation;
}

void UAsyncChunkIO::PrepareLoadPublication(AsyncChunkLoadResult &r) const noexcept
{
  auto &s=r.Delivery;s.format=r.format;s.success=r.success;s.published=true;
  if(r.decodedBuffer)r.decodedBuffer->BindIoReadIdentity(s.credit_identity);
}

bool UAsyncChunkIO::IsTerrainLoadResultBound(const AsyncChunkLoadResult &r,const UWorldPersistence &producer,
    const UChunkStorageService &storage,const UBlockRegistry &registry) const noexcept
{
  const auto &s=r.Delivery;
  if(!s.published||s.producer!=&producer||s.registry!=&registry||!s.storage_identity||
     s.storage_identity!=storage.GetKnownAirEvidenceIdentity()||!r.readCredit||r.readCredit->slots!=1||
     !s.credit_identity||s.credit_identity!=r.readCredit->identity||
     r.readCredit->outstanding.get()!=OutstandingLoads.get()||
     r.readCredit->outstanding.owner_before(OutstandingLoads)||OutstandingLoads.owner_before(r.readCredit->outstanding)||
     r.coord!=s.coord||r.demandId!=s.demand||r.token.coord!=s.token.coord||r.token.sequence!=s.token.sequence||
     r.format!=s.format||r.success!=s.success||!r.cancellation||r.cancellation->load(std::memory_order_acquire)||
     s.cancellation.owner_before(r.cancellation)||r.cancellation.owner_before(s.cancellation)||
     s.cancellation.lock().get()!=r.cancellation.get())return false;
  return r.decodedBuffer?r.decodedBuffer->IsIoReadIdentity(s.credit_identity):!r.success||r.format==ChunkDiskFormat::Absent;
}

static std::shared_ptr<AsyncIoCredit> ReserveIoCredits(
    const std::shared_ptr<std::atomic<size_t>> &counter, size_t limit, size_t slots)
{
  if (slots > limit)
    return {};
  auto count = counter->load(std::memory_order_relaxed);
  do
  {
    if (count > limit - slots)
      return {};
  } while (!counter->compare_exchange_weak(count, count + slots, std::memory_order_relaxed));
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

std::shared_ptr<AsyncIoCredit> UAsyncChunkIO::ReserveTerrainWrites(size_t count)
{
  return ReserveIoCredits(OutstandingWrites, kMaxOutstandingWrites, count);
}

std::weak_ptr<std::atomic<size_t>> UAsyncChunkIO::TerrainWriteOwner(
    const std::shared_ptr<AsyncIoCredit> &credit) const noexcept
{
  if(!credit || !credit->slots || credit->slots>kMaxOutstandingWrites ||
     credit->outstanding.get()!=OutstandingWrites.get() ||
     credit->outstanding.owner_before(OutstandingWrites) ||
     OutstandingWrites.owner_before(credit->outstanding))return {};
  return OutstandingWrites;
}

std::shared_ptr<AsyncIoCredit> UAsyncChunkIO::ReserveFlagSave()
{
  return ReserveIoCredits(OutstandingFlagSaves, kMaxOutstandingFlagSaves, 1);
}

AsyncIoAdmissionSource UAsyncChunkIO::ReadAdmissionSource() const
{
  AsyncIoAdmissionSource out;out.io=this;
  out.owners={OutstandingLoads,OutstandingWrites,OutstandingFlagSaves,OutstandingIndexWarmups};
  out.admitted={GetOutstandingLoadCount(),GetOutstandingWriteCount(),GetOutstandingFlagSaveCount(),GetOutstandingIndexWarmupCount()};
  out.limits[0]=kMaxOutstandingLoads;out.covered|=1; // Actual load credit-cap source.
  out.limits[1]=kMaxOutstandingWrites;out.covered|=2;
  out.limits[2]=kMaxOutstandingFlagSaves;out.covered|=4;
  out.limits[3]=kMaxOutstandingIndexWarmups;out.covered|=8;
  out.completed={CompletedLoads.Size(),CompletedSaves.Size(),CompletedColumnLightFlagsSaves.Size()};
  return out;
}

bool UAsyncChunkIO::IsAdmissionSourceBound(const AsyncIoAdmissionSource &source) const noexcept
{
  if(source.io!=this || !source.Complete() || source.limits!=std::array<size_t,4>{
      kMaxOutstandingLoads,kMaxOutstandingWrites,kMaxOutstandingFlagSaves,kMaxOutstandingIndexWarmups})return false;
  const std::array counters{&OutstandingLoads,&OutstandingWrites,&OutstandingFlagSaves,&OutstandingIndexWarmups};
  for(size_t i=0;i<counters.size();++i)
    if(source.owners[i].owner_before(*counters[i]) || counters[i]->owner_before(source.owners[i]))return false;
  return true;
}

struct UAsyncChunkIO::SaveFlagsJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  std::string worldFolder;
  uint64_t revision;
  std::vector<glm::ivec2> completeColumns;
  std::string lightSignature;
  Clock::time_point enqueue_started;

  void operator()();
};

void UAsyncChunkIO::SaveFlagsJob::operator()()
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Flags, AsyncIoWorkerStage::Entered, revision, {});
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
    // Validate and quote the signature before opening the temporary file.
    const std::string escaped_signature = json(lightSignature).dump();

    const std::filesystem::path target =
        std::filesystem::path(result.worldFolder) / "column_light.json";
    const std::filesystem::path temp = target.string() + ".tmp";
    const auto observe = [&](AsyncIoWorkerStage stage, size_t stack_bytes) {
      if ((!owner->WorkerProbe || !owner->WorkerProbe->phase.IsOpen()) &&
          !(stage == AsyncIoWorkerStage::Codec && IsTerrainIoStorageTraceEnabled()))
        return;
      AsyncIoWorkerLocals locals(result);
      locals.target_path = &target;
      locals.temporary_path = &temp;
      locals.flag_columns = completeColumns.size();
      StlSourceStorage scratch;
      scratch.Text(escaped_signature);
      const IoCodecStorage codec{IoCodecKind::FlagsWrite, scratch.bytes.requested,
                                0, 0, stack_bytes, scratch.bytes.supported};
      locals.codec = &codec;
      owner->ObserveWorker(*this, AsyncIoJobKind::Flags, stage, revision, locals);
    };
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec)
    {
      result.error = "create_directories: " + ec.message();
    }
    else
    {
      // Column-light flags are world metadata: flushed before the replace.
      WorldFileWriteStage stage = WorldFileWriteStage::None;
      ec = WriteWorldFileAtomically(target, temp, [&](std::ostream &file) {
        {
          std::array<char, kFlagRowBufferBytes> row;
          observe(AsyncIoWorkerStage::Codec, row.size());
          SortUniqueColumnLightCacheColumns(completeColumns);
          StreamColumnLightFlags(file, completeColumns, escaped_signature, row);
          std::vector<glm::ivec2>{}.swap(completeColumns);
        }
        observe(AsyncIoWorkerStage::Encoded, 0);
      }, WorldFileDurability::Flushed, &stage);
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
  owner->ObserveWorker(*this, AsyncIoJobKind::Flags, AsyncIoWorkerStage::BeforePublish, revision,
                       AsyncIoWorkerLocals(result));
  owner->CompletedColumnLightFlagsSaves.Push(std::move(result),
                                       &publish_wait_ms,
                                       &publish_held_ms);
  if (IsStreamingDetailTraceEnabled() &&
      (publish_wait_ms >= 1.0 || publish_held_ms >= 1.0))
  {
    const std::string message =
        "detail=light_flags_result_publish revision=" +
        std::to_string(result_revision) + " queue_wait_ms=" +
        std::to_string(publish_wait_ms) + " queue_held_ms=" +
        std::to_string(publish_held_ms);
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
                          std::move(completeColumns), std::move(lightSignature));
  return true;
}

void UAsyncChunkIO::QueueColumnLightFlagsSave(std::shared_ptr<AsyncIoCredit> credit,
    std::string worldFolder, uint64_t revision, std::vector<glm::ivec2> columns,
    std::string lightSignature)
{
  const auto enqueue_started = std::chrono::steady_clock::now();
  ColumnLightFlagsPool.Enqueue(
      SaveFlagsJob{std::move(credit), this, std::move(worldFolder), revision, std::move(columns),
                   std::move(lightSignature), enqueue_started});
}

struct UAsyncChunkIO::IndexWarmupJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  UChunkStorageService &storage;
  std::string worldFolder;

  void operator()() const;
};

void UAsyncChunkIO::IndexWarmupJob::operator()() const
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Warmup, AsyncIoWorkerStage::Entered, 0, {});
  const bool fixture = owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen();
  const bool trace = IsTerrainIoStorageTraceEnabled();
  IoCodecStorage directory_peak;
  try
  {
    WithCodecProbe(fixture || trace,
        [&](const IoCodecProbe *probe) { storage.PrepareHighestChunkSliceIndex(worldFolder, probe); },
        [&](const IoCodecStorage &codec) noexcept {
          directory_peak = codec;
          AsyncIoWorkerLocals locals;
          locals.codec = &codec;
          owner->ObserveWorker(*this, AsyncIoJobKind::Warmup, AsyncIoWorkerStage::Codec, 0, locals);
        });
  }
  catch (const std::filesystem::filesystem_error &error)
  {
    // Demand lookups can rescan after a failed speculative scan.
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
    owner->ObserveWorker(*this, AsyncIoJobKind::Warmup, AsyncIoWorkerStage::Finished, 0, locals);
  }
  catch (const std::exception &)
  {
    // Inspecting the already prepared index is optional.
  }
}

bool UAsyncChunkIO::RequestDiskIndexWarmup(
    UChunkStorageService &storage, const std::string &worldFolder)
{
  if (worldFolder.empty())
    return false;
  auto credit = ReserveIoCredits(OutstandingIndexWarmups, kMaxOutstandingIndexWarmups, 1);
  if (!credit)
    return false;
  EnqueueBackgroundIo(IndexWarmupJob{std::move(credit), this, storage, worldFolder});
  return true;
}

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
  const Clock::time_point submitted_at;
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

std::array<size_t,4> UAsyncChunkIO::ReadLoadDeliveryLayout() noexcept
{return {sizeof(AsyncIoCredit),sizeof(LoadJob),sizeof(AsyncChunkLoadResult),sizeof(UChunkBuffer::Storage)};}

void UAsyncChunkIO::LoadJob::operator()() const
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Load, AsyncIoWorkerStage::Entered, demandId, {});
  const auto is_cancelled = [&]()
  {
    return cancellation &&
           cancellation->load(std::memory_order_acquire);
  };
  if (is_cancelled())
  {
    owner->ObserveWorker(*this, AsyncIoJobKind::Load, AsyncIoWorkerStage::Cancelled, demandId, {});
    return;
  }
  AsyncChunkLoadResult result;
  result.readCredit = credit;
  const auto codec_observer = [&](const IoCodecStorage &codec) noexcept {
    AsyncIoWorkerLocals locals(result);
    locals.codec = &codec;
    owner->ObserveWorker(*this, AsyncIoJobKind::Load, AsyncIoWorkerStage::Codec, demandId, locals);
  };
  const auto observe = [&](AsyncIoWorkerStage stage) {
    owner->ObserveWorker(*this, AsyncIoJobKind::Load, stage, demandId, AsyncIoWorkerLocals(result));
  };
  const auto publish = [&] {
    observe(AsyncIoWorkerStage::BeforePublish);
    owner->PushCompletedLoad(std::move(result));
  };
  result.coord = coord;
  result.demandId = demandId;
  result.token = token;
  result.cancellation = cancellation;
  owner->SeedLoadDelivery(result,producer,storage_identity,registry);
  result.format = format;
  result.submittedAt = submitted_at;
  result.formatDetectMs = format_detect_ms;
  if (trace_io)
    result.workerStartedAt = std::chrono::steady_clock::now();
  if (includeColumnLight)
  {
    UChunkStorageService worker_storage(worker_storage_settings);
    result.columnLight = WithCodecProbe(owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen(),
        [&](const IoCodecProbe *probe) { return worker_storage.ReadColumnLight(worldFolder, coord, probe); },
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
                            std::chrono::steady_clock::now() -
                            open_started)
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
    {
      result.workerFinishedAt = std::chrono::steady_clock::now();
    }
    publish();
    if (is_cancelled())
    {
      owner->NoteLoadCancellation();
    }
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
    result.payload = UChunkStorageService::ReadBinaryChunkBytes(file);
    file.close();
    observe(AsyncIoWorkerStage::ReadBytes);
    if (trace_io)
      result.fileReadMs = std::chrono::duration<double, std::milli>(Clock::now() - read_started).count();
    result.success = !result.payload.empty();
  }
  else
    result.success = file.peek() != std::char_traits<char>::eof();

  if (is_cancelled())
  {
    observe(AsyncIoWorkerStage::Cancelled);
    owner->NoteLoadCancellation();
    return;
  }
  if (result.success)
  {
    // Controlled diagnostic refusal. The source file remains available for retry.
    result.injectedInvalidFrame = injectInvalidFrame;
    if (injectInvalidFrame && format == ChunkDiskFormat::Binary)
    {
      constexpr size_t encoded_x = sizeof(UBinaryChunkSerializer::kMagic) + 1;
      result.payload[result.payload.size() > encoded_x ? encoded_x : 0] ^= 1;
    }
    const auto deserialize_started = std::chrono::steady_clock::now();
    try
    {
      result.decodedBuffer = std::make_unique<UChunkBuffer>(
          WithCodecProbe(owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen(), [&](const IoCodecProbe *probe) {
            // Disk ids follow the world's block table captured at request time.
            const BlockIdRemap *remap = worker_storage_settings.blockIdRemap.get();
            if (format == ChunkDiskFormat::Binary)
            {
              UBinaryChunkSerializer binary;
              binary.SetBlockIdRemap(remap);
              return binary.Deserialize(result.payload, coord, registry, probe);
            }
            UJsonChunkSerializer json_serializer;
            json_serializer.SetBlockIdRemap(remap);
            return json_serializer.DeserializeStream(file, coord, registry, probe, injectInvalidFrame);
          }, codec_observer));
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
    const auto deadline = std::chrono::steady_clock::now() + read_probe_gate->limit;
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
  {
    result.workerFinishedAt = std::chrono::steady_clock::now();
  }
  publish();
  if (is_cancelled())
  {
    owner->NoteLoadCancellation();
  }
}

bool UAsyncChunkIO::RequestLoad(glm::ivec3 coord, UChunkStorageService &storage,
                                UBlockRegistry &registry,
                                const std::string &worldFolder,
                                ChunkGenerationToken token,
                                std::shared_ptr<std::atomic<bool>> cancellation,
                                uint64_t demandId, bool includeColumnLight,
                                bool injectInvalidFrame)
{
  return RequestLoadImpl(nullptr,coord,storage,registry,worldFolder,token,std::move(cancellation),demandId,includeColumnLight,injectInvalidFrame);
}

bool UAsyncChunkIO::RequestTerrainLoad(const UWorldPersistence &producer,glm::ivec3 coord,UChunkStorageService &storage,
    UBlockRegistry &registry,const std::string &folder,ChunkGenerationToken token,
    std::shared_ptr<std::atomic<bool>> cancellation,uint64_t demand,bool includeLight,bool invalidFrame)
{
  const auto *bound=&producer.GetChunkStorage()==&storage&&producer.GetWorldFolderPath()==folder?&producer:nullptr;
  return RequestLoadImpl(bound,coord,storage,registry,folder,token,std::move(cancellation),demand,includeLight,invalidFrame);
}

bool UAsyncChunkIO::RequestLoadImpl(const UWorldPersistence *producer,glm::ivec3 coord,UChunkStorageService &storage,
    UBlockRegistry &registry,const std::string &worldFolder,ChunkGenerationToken token,
    std::shared_ptr<std::atomic<bool>> cancellation,uint64_t demandId,bool includeColumnLight,bool injectInvalidFrame)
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
    {
      result.workerFinishedAt = std::chrono::steady_clock::now();
    }
    result.formatDetectMs = format_detect_ms;
    SeedLoadDelivery(result,producer,storage.GetKnownAirEvidenceIdentity(),registry);
    PushCompletedLoad(std::move(result));
    return true;
  }

  auto filePath = format == ChunkDiskFormat::Absent ? std::string{} :
      storage.ChunkFilePath(worldFolder, coord, format);
  const ChunkStorageSettings worker_storage_settings = storage.GetSettings();
  const auto read_probe_gate = LoadReadProbeGate;
  LoadPool.Enqueue(
      LoadJob{std::move(credit), this, producer, storage.GetKnownAirEvidenceIdentity(), coord, std::move(filePath), token, format, submitted_at, format_detect_ms,
              trace_io, cancellation, demandId, registry, worker_storage_settings,
              includeColumnLight, includeColumnLight ? worldFolder : std::string{}, injectInvalidFrame, read_probe_gate});
  return true;
}

struct UAsyncChunkIO::SaveReceiptsJob
{
  std::shared_ptr<AsyncIoCredit> credit;
  UAsyncChunkIO *owner;
  glm::ivec3 column;
  std::shared_ptr<const PersistedColumnLight> receipts;
  const ChunkStorageSettings settings;
  std::string worldFolder;
  uint64_t saveBatchId;

  void operator()();
};

void UAsyncChunkIO::SaveReceiptsJob::operator()()
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Receipts, AsyncIoWorkerStage::Entered, saveBatchId, {});
  AsyncChunkSaveRequest done;
  done.writeCredit = credit;
  done.saveBatchId = saveBatchId;
  done.coord = done.groundCoord = column;
  done.worldFolder = std::move(worldFolder);
  // Metadata never enters the terrain disk index or changes known-AIR
  // evidence.
  done.operation = AsyncSaveOperation::LightReceipts;
  try
  {
    UChunkStorageService worker_storage(settings);
    done.success = receipts && WithCodecProbe(
        (owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen()) || IsTerrainIoStorageTraceEnabled(),
        [&](const IoCodecProbe *probe) {
          return worker_storage.WriteColumnLight(done.worldFolder, column, *receipts, nullptr, probe);
        }, [&](const IoCodecStorage &codec) noexcept {
          AsyncIoWorkerLocals locals(done);
          locals.codec = &codec;
          locals.receipt_count = receipts->size();
          owner->ObserveWorker(*this, AsyncIoJobKind::Receipts, AsyncIoWorkerStage::Codec,
                               saveBatchId, locals);
        });
    if (!done.success)
      done.error = "column_light_write_failed";
  }
  catch (const std::exception &error)
  {
    done.error = error.what();
  }
  owner->ObserveWorker(*this, AsyncIoJobKind::Receipts, AsyncIoWorkerStage::BeforePublish, saveBatchId,
                       AsyncIoWorkerLocals(done));
  owner->CompletedSaves.Push(std::move(done));
}

bool UAsyncChunkIO::RequestSaveColumnLight(
    glm::ivec3 column, std::shared_ptr<const PersistedColumnLight> receipts,
    UChunkStorageService &storage, const std::string &worldFolder, uint64_t saveBatchId)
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
  const auto settings = storage.GetSettings();
  column.y = 0;
  EnqueueBackgroundIo(
      SaveReceiptsJob{std::move(credit), this, column, std::move(receipts), settings,
                      worldFolder, saveBatchId});
  return true;
}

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

namespace
{
// A slice file above the committed top may only appear once the column
// commit record is on disk. Jobs of one batch run concurrently; serialize the
// rare record creation (first saves and taller columns only).
bool EnsureColumnCommitRecord(UChunkStorageService &storage, const std::string &folder,
                              glm::ivec3 ground, int committedTop, std::error_code &error)
{
  static std::mutex record_mutex;
  std::lock_guard<std::mutex> lock(record_mutex);
  return storage.BeginColumnCommit(folder, ground, committedTop, &error);
}
} // namespace

void UAsyncChunkIO::SaveJob::operator()()
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Save, AsyncIoWorkerStage::Entered, saveBatchId, {});
  AsyncChunkSaveRequest done;
  done.writeCredit = credit;
  done.saveBatchId = saveBatchId;
  done.coord = coord;
  done.groundCoord = ground;
  done.worldFolder = std::move(worldFolder);
  const auto finish = [this, &done](std::string error = {},
                                    AsyncIoWorkerLocals locals = {})
  {
    done.success = error.empty();
    done.error = std::move(error);
    locals.save = &done;
    owner->ObserveWorker(*this, AsyncIoJobKind::Save, AsyncIoWorkerStage::BeforePublish,
                         saveBatchId, locals);
    owner->CompletedSaves.Push(std::move(done));
  };

  try
  {
    UChunkStorageService worker_storage(settings);
    if (!snapshot)
    {
      finish("chunk_missing_before_serialize");
      return;
    }
    if (probe_gate)
    {
      probe_gate->entered.store(true, std::memory_order_release);
      const auto deadline = std::chrono::steady_clock::now() + probe_gate->limit;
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
    // Current CCHK4/JSON4 serialization writes numeric block IDs and
    // does not consult registry/catalog state. Do not retain a mutable
    // main-thread registry reference across a reload/world switch.
    const SerializedChunk serialized = WithCodecProbe(owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen(),
        [&](const IoCodecProbe *probe) {
          return worker_storage.SerializeChunk(coord, *snapshot, probe);
        }, [&](const IoCodecStorage &codec) noexcept {
          AsyncIoWorkerLocals locals(done);
          locals.codec = &codec;
          owner->ObserveWorker(*this, AsyncIoJobKind::Save, AsyncIoWorkerStage::Codec,
                               saveBatchId, locals);
        });
    done.format = serialized.format;
    const auto filePath = worker_storage.ChunkFilePath(done.worldFolder, coord, serialized.format);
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
    owner->ObserveWorker(*this, AsyncIoJobKind::Save, AsyncIoWorkerStage::Encoded, saveBatchId, locals);
    if (coord.y > commitRecordTop)
    {
      std::error_code record_error;
      if (!EnsureColumnCommitRecord(worker_storage, done.worldFolder, ground, commitRecordTop,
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
    ec = WriteWorldFileAtomically(targetPath, temporaryPath, [&](std::ostream &file) {
      file.write(reinterpret_cast<const char *>(serialized.bytes.data()),
                 static_cast<std::streamsize>(serialized.bytes.size()));
    }, TerrainFileDurability(), &stage);
    if (ec)
    {
      finish(stage == WorldFileWriteStage::Open      ? std::string("open_temp_failed")
             : stage == WorldFileWriteStage::Replace ? "replace_failed: " + ec.message()
             : stage == WorldFileWriteStage::Flush   ? "flush_temp_failed: " + ec.message()
                                                     : std::string("write_temp_failed"),
             locals);
      return;
    }

    if (serialized.format == ChunkDiskFormat::Binary &&
        settings.writeFormat == ChunkWriteFormat::Binary &&
        settings.deleteLegacyJsonOnBinarySave)
    {
      const std::string legacy_json = worker_storage.ChunkFilePath(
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
  auto job = MakeSaveJob(std::move(credit), coord, storage.GetSettings(), worldFolder,
                         world, saveBatchId);
  if (job.snapshot)
    EnqueueBackgroundIo(std::move(job));
  else
    job();
  return true;
}

UAsyncChunkIO::SaveJob UAsyncChunkIO::MakeSaveJob(std::shared_ptr<AsyncIoCredit> credit,
    glm::ivec3 coord, const ChunkStorageSettings &settings, const std::string &worldFolder,
    const UBlockWorld &world, uint64_t saveBatchId, int commitRecordTop)
{
  // The world owns and mutates chunks on the main thread. Take a compact,
  // immutable snapshot here, then do palette/RLE/JSON serialization on the
  // I/O worker so unloading a column does not serialize every vertical slice
  // inside the streaming update.
  std::shared_ptr<const UChunk> snapshot = world.GetChunkManager().MakeTerrainSaveSnapshot(coord);
  const glm::ivec3 ground(coord.x, 0, coord.z);
  return SaveJob{std::move(credit), this, std::move(snapshot), settings, worldFolder,
                 coord, ground, saveBatchId, SaveWriteProbeGate, commitRecordTop};
}

struct UAsyncChunkIO::RemoveSlices
{
  glm::ivec3 groundCoord;
  const int firstCy;
  const int lastCy;

  bool operator()(UChunkStorageService &worker_storage,
                                     const std::string &folder,
                                     std::string &error, const IoCodecProbe *probe) const;
};

bool UAsyncChunkIO::RemoveSlices::operator()(UChunkStorageService &worker_storage,
                                     const std::string &folder,
                                     std::string &error, const IoCodecProbe *probe) const
{
  bool success = true;
  for (int64_t cy = firstCy; cy <= lastCy; ++cy)
  {
    if (!worker_storage.RemoveChunkSliceFromDisk(
            folder, glm::ivec3(groundCoord.x, static_cast<int>(cy), groundCoord.z),
            error.empty() ? &error : nullptr, probe))
      success = false;
  }
  return success;
}

struct UAsyncChunkIO::RemoveColumn
{
  glm::ivec3 groundCoord;
  const int maxWorldY;
  const int minWorldY;

  bool operator()(UChunkStorageService &worker_storage,
                               const std::string &folder, std::string &error,
                               const IoCodecProbe *probe) const;
};

bool UAsyncChunkIO::RemoveColumn::operator()(UChunkStorageService &worker_storage,
                               const std::string &folder, std::string &error,
                               const IoCodecProbe *probe) const
{
  return worker_storage.RemoveTerrainColumnFromDisk(
      folder, groundCoord, maxWorldY, &error, minWorldY, probe);
}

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

void UAsyncChunkIO::CleanupJob::operator()()
{
  owner->ObserveWorker(*this, AsyncIoJobKind::Cleanup, AsyncIoWorkerStage::Entered, saveBatchId, {});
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
        (owner->WorkerProbe && owner->WorkerProbe->phase.IsOpen()) || IsTerrainIoStorageTraceEnabled(),
        [&](const IoCodecProbe *probe) { return cleanup(storage, done.worldFolder, done.error, probe); },
        [&](const IoCodecStorage &codec) noexcept {
          if (observed)
            return;
          observed = true;
          AsyncIoWorkerLocals locals(done);
          locals.codec = &codec;
          owner->ObserveWorker(*this, AsyncIoJobKind::Cleanup, AsyncIoWorkerStage::Codec, saveBatchId, locals);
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
  done.cleanupMs = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - started)
                       .count();
  owner->ObserveWorker(*this, AsyncIoJobKind::Cleanup, AsyncIoWorkerStage::BeforePublish, saveBatchId,
                       AsyncIoWorkerLocals(done));
  owner->CompletedSaves.Push(std::move(done));
}

UAsyncChunkIO::CleanupJob UAsyncChunkIO::MakeRemoveSlicesJob(
    std::shared_ptr<AsyncIoCredit> credit, glm::ivec3 ground, int firstCy, int lastCy,
    UChunkStorageService &storage, const std::string &worldFolder, uint64_t saveBatchId)
{
  const glm::ivec3 result(ground.x, firstCy, ground.z);
  return CleanupJob{std::move(credit), this, storage, ground, result, worldFolder, AsyncSaveOperation::SliceRange,
                    int64_t{lastCy} - firstCy + 1, RemoveSlices{ground, firstCy, lastCy}, saveBatchId};
}

bool UAsyncChunkIO::RequestRemoveChunkSlices(
    glm::ivec3 groundCoord, int firstCy, int lastCy, UChunkStorageService &storage,
    const std::string &worldFolder, uint64_t saveBatchId)
{
  if (firstCy > lastCy)
    return false;
  auto credit = ReserveTerrainWrites(1);
  if (!credit)
    return false;
  groundCoord.y = 0;
  EnqueueBackgroundIo(MakeRemoveSlicesJob(std::move(credit), groundCoord, firstCy, lastCy,
                                          storage, worldFolder, saveBatchId));
  return true;
}

bool UAsyncChunkIO::RequestRemoveTerrainColumn(
    glm::ivec3 groundCoord, int maxWorldY, int minWorldY, UChunkStorageService &storage,
    const std::string &worldFolder)
{
  auto credit = ReserveTerrainWrites(1);
  if (!credit)
    return false;
  groundCoord.y = 0;
  EnqueueBackgroundIo(CleanupJob{std::move(credit), this, storage, groundCoord, groundCoord,
      worldFolder, AsyncSaveOperation::FullColumn, -1, RemoveColumn{groundCoord, maxWorldY, minWorldY}, 0});
  return true;
}

void UAsyncChunkIO::QueueTerrainColumnSave(std::shared_ptr<AsyncIoCredit> credit,
    glm::ivec3 ground, int firstCy, int highestCy, int lastCy, UChunkStorageService &storage,
    const std::string &worldFolder, const UBlockWorld &world,
    std::shared_ptr<const PersistedColumnLight> light, uint64_t saveBatchId,
    int commitRecordTop)
{
  std::vector<std::function<void()>> jobs;
  jobs.reserve(credit->slots);
  const auto settings = storage.GetSettings();
  jobs.emplace_back(SaveReceiptsJob{credit, this, ground, std::move(light), settings,
                                     worldFolder, saveBatchId});
  for (int cy = firstCy; cy <= highestCy; ++cy)
    jobs.emplace_back(MakeSaveJob(credit, {ground.x, cy, ground.z}, settings, worldFolder,
                                  world, saveBatchId, commitRecordTop));
  if (firstCy <= highestCy && highestCy < lastCy)
    jobs.emplace_back(MakeRemoveSlicesJob(credit, ground, highestCy + 1, lastCy, storage,
                                          worldFolder, saveBatchId));
  auto &pool = BackgroundIoPool ? *BackgroundIoPool : LoadPool;
  pool.EnqueueBatch(std::move(jobs));
}

struct AsyncIoStorageInspector
{
  using Io = UAsyncChunkIO;

  // Keep the full retained-storage inspection and the lightweight owner
  // check on exactly the same set of supported production callables.
  template<class Visit>
  static bool VisitPending(const std::function<void()> &fn, Visit &&visit)
  {
    if (const auto *load = fn.target<Io::LoadJob>()) visit(*load, AsyncIoJobKind::Load);
    else if (const auto *save = fn.target<Io::SaveJob>()) visit(*save, AsyncIoJobKind::Save);
    else if (const auto *receipts = fn.target<Io::SaveReceiptsJob>()) visit(*receipts, AsyncIoJobKind::Receipts);
    else if (const auto *flags = fn.target<Io::SaveFlagsJob>()) visit(*flags, AsyncIoJobKind::Flags);
    else if (const auto *warmup = fn.target<Io::IndexWarmupJob>()) visit(*warmup, AsyncIoJobKind::Warmup);
    else if (const auto *cleanup = fn.target<Io::CleanupJob>()) visit(*cleanup, AsyncIoJobKind::Cleanup);
    else return false;
    return true;
  }

  explicit AsyncIoStorageInspector(const Io &io, AsyncIoStorageIdentity *scratch,
                                   size_t scratch_count)
      : Owner(io), Scratch(scratch), ScratchCount(scratch ? scratch_count : 0)
  {
    Result.io = reinterpret_cast<uintptr_t>(&Owner);
    Result.retained_supported = RootOwnerRepresentationSupported;
  }

  AsyncIoStorage Inspect(const AsyncIoReturnedBatches *returned, size_t returned_count)
  {
    const auto visit = [&](const auto &job) { Pending(job); };
    Owner.LoadPool.InspectPendingJobs(visit, [&](auto counts, size_t bytes) {
      Pool(0, counts, bytes);
      if (Owner.BackgroundIoPool)
      {
        Owner.BackgroundIoPool->InspectPendingJobs(visit, [&](auto background, size_t backing) {
          Pool(1, background, backing);
          FlagsAndResults(visit);
        });
      }
      else
        FlagsAndResults(visit);
    });
    RetainedSharedBlocks = Used;
    Result.retained_shared_bytes = Result.shared_bytes;
    InspectingReturned = true;
    if (!returned && returned_count)
      Result.retained_supported = false;
    for (size_t i = 0; returned && i < returned_count; ++i)
    {
      const auto &batch = returned[i];
      const bool repeated = std::any_of(returned, returned + i, [&](const auto &earlier) {
        return (batch.loads && batch.loads == earlier.loads) ||
               (batch.saves && batch.saves == earlier.saves) ||
               (batch.flags && batch.flags == earlier.flags);
      });
      if (repeated)
      {
        Result.retained_supported = false;
        break;
      }
      Returned(0, batch.loads, [&](const auto &value) { LoadResult(value, Result.returned_backing); });
      Returned(1, batch.saves, [&](const auto &value) { SaveResult(value, Result.returned_backing); });
      Returned(2, batch.flags, [&](const auto &value) { FlagsResult(value, Result.returned_backing); });
    }
    Result.supported = Result.retained_supported && Result.active == 0;
    return Result;
  }

  template<class Job>
  static AsyncIoWorkerSample MeasureWorker(const Io &io, uint64_t epoch, const Job &job,
                                          AsyncIoJobKind kind, AsyncIoWorkerStage stage, uint64_t key,
                                          const AsyncIoWorkerLocals &locals) noexcept
  {
    AsyncIoWorkerSample sample;
    sample.job = reinterpret_cast<uintptr_t>(&job);
    sample.thread = std::this_thread::get_id();
    sample.kind = kind;
    sample.stage = stage;
    sample.key = key;
    AsyncIoStorageInspector inspector(io, sample.shared.data(), sample.shared.size());
    inspector.Result.epoch = epoch;
    const std::function<void()> empty;
    inspector.Result.callable_bytes = KnownCallbackRequestBytes<Job>(empty);
    inspector.Capture(job);
    if (locals.load)
      inspector.LoadResult(*locals.load, inspector.Result.completed_backing,
                           &sample.input_bytes, &sample.decoded_bytes);
    if (locals.save)
      inspector.SaveResult(*locals.save, inspector.Result.completed_backing);
    if (locals.flags)
      inspector.FlagsResult(*locals.flags, inspector.Result.completed_backing);
    if (locals.encoded_bytes)
      inspector.Buffer(sample.encoded_bytes, locals.encoded_bytes->capacity(), sizeof(uint8_t));
    if (locals.file_name)
      inspector.Text(sample.path_bytes, *locals.file_name);
    if (locals.temporary_name)
      inspector.Text(sample.path_bytes, *locals.temporary_name);
    if (locals.target_path)
      inspector.Text(sample.path_bytes, locals.target_path->native());
    if (locals.temporary_path)
      inspector.Text(sample.path_bytes, locals.temporary_path->native());
    inspector.Add(inspector.Result.completed_backing, sample.encoded_bytes);
    inspector.Add(inspector.Result.completed_backing, sample.path_bytes);
    if (locals.codec)
    {
      sample.codec = *locals.codec;
      inspector.Result.retained_supported &= sample.codec.supported;
      // A directory scan high point was collected under the index lock and
      // exported after the iterator retired. Only live samples join here.
      if (sample.codec.kind != IoCodecKind::DiskDirectoryEntry)
      {
        inspector.Add(inspector.Result.completed_backing, sample.codec.scratch_bytes);
        inspector.Add(inspector.Result.completed_backing, sample.codec.output_bytes);
      }
    }
    if (locals.disk_index)
      sample.disk_index = *locals.disk_index;
    sample.sources = inspector.Result;
    return sample;
  }

private:
  void Add(size_t &destination, size_t bytes)
  {
    NameStorageEnvelope checked{destination, true, false};
    NameStorageAdd(checked, bytes);
    destination = checked.requested;
    FlagOverflow(checked);
  }

  void FlagOverflow(const NameStorageEnvelope &checked)
  {
    if (checked.overflow)
    {
      Result.overflow = true;
      Result.retained_supported = false;
    }
  }

  void Buffer(size_t &sum, size_t count, size_t width)
  {
    NameStorageEnvelope checked{0, true, false};
    const auto request = NameStorageBufferRequest(count, width, checked);
    FlagOverflow(checked);
    Add(sum, request);
  }

  template<class Char> void Text(size_t &sum, const std::basic_string<Char> &text)
  {
    const auto address = reinterpret_cast<uintptr_t>(text.data());
    const auto object = reinterpret_cast<uintptr_t>(&text);
    if (address < object || address - object >= sizeof(text))
      Buffer(sum, text.capacity() + 1, sizeof(Char));
  }

  void AttachSharedBacking(size_t bytes)
  {
    // Called immediately after admitting the owning control, before visiting
    // any of its separate child controls.
    Scratch[Used - 1].backing = bytes;
    Add(Result.shared_bytes, bytes);
  }

  bool NewSharedAllocation(uintptr_t address, size_t bytes)
  {
    for (size_t i = 0; i < Used; ++i)
    {
      if (Scratch[i].allocation != address)
        continue;
      if (Scratch[i].bytes != bytes)
        Result.retained_supported = false;
      ++Result.shared_aliases;
      if (InspectingReturned)
      {
        const bool credit = Scratch[i].credit_slots != 0;
        Result.returned_credit_aliases += credit;
        if (i < RetainedSharedBlocks)
        {
          ++Result.returned_aliases_in_retained;
          Result.returned_credit_aliases_in_retained += credit;
        }
      }
      return false;
    }
    if (Used == ScratchCount)
    {
      Result.scratch_exhausted = true;
      Result.retained_supported = false;
      return false;
    }
    Scratch[Used++] = {address, bytes};
    Add(Result.shared_bytes, bytes);
    ++Result.shared_blocks;
    return true;
  }

  // Match the actual default factory and its embedded object address before
  // traversing any payload. Const and non-const make_shared are both used.
  template<class T>
  bool Shared(const std::shared_ptr<T> &owner)
  {
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    const auto words = RootOwnerWords(owner);
    if (RootOwnerRepresentationSupported && !owner && !words[1])
      return false;
    if (words[0] && words[1] && words[0] == reinterpret_cast<uintptr_t>(owner.get()))
    {
      const auto *control = reinterpret_cast<const std::_Ref_count_base *>(words[1]);
      using Mutable = std::_Ref_count_obj2<std::remove_const_t<T>>;
      using Const = std::_Ref_count_obj2<const std::remove_const_t<T>>;
      if (typeid(*control) == typeid(Mutable) &&
          std::addressof(static_cast<const Mutable *>(control)->_Storage._Value) == owner.get())
        return NewSharedAllocation(words[1], sizeof(Mutable));
      if (typeid(*control) == typeid(Const) &&
          std::addressof(static_cast<const Const *>(control)->_Storage._Value) == owner.get())
        return NewSharedAllocation(words[1], sizeof(Const));
    }
#else
    if (!owner)
      return false;
#endif
    Result.retained_supported = false;
    return false;
  }

  void Receipts(const std::shared_ptr<const PersistedColumnLight> &column)
  {
    if (!Shared(column))
      return;
    size_t column_backing = 0;
    Buffer(column_backing, column->capacity(), sizeof(PersistedColumnLight::value_type));
    AttachSharedBacking(column_backing);
    for (const auto &section : *column)
    {
      if (!Shared(section))
        continue;
      size_t section_backing = 0;
      Text(section_backing, section->signature);
      Buffer(section_backing, section->inputs.capacity(), sizeof(PersistedSectionLight::Input));
      AttachSharedBacking(section_backing);
    }
  }

  void Snapshot(const std::shared_ptr<const UChunk> &chunk)
  {
#if defined(_WIN64) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
    // SaveJob snapshots originate exclusively at MakeTerrainSaveSnapshot.
    // The shared control is constructed from its ordinary unique allocation.
    const auto words = RootOwnerWords(chunk);
    if (words[0] && words[1] && words[0] == reinterpret_cast<uintptr_t>(chunk.get()))
    {
      using Control = std::_Ref_count_resource<UChunk *, std::default_delete<UChunk>>;
      const auto *control = reinterpret_cast<const std::_Ref_count_base *>(words[1]);
      if (typeid(*control) == typeid(Control))
      {
        if (NewSharedAllocation(words[1], sizeof(Control)))
        {
          AttachSharedBacking(sizeof(UChunk));
          const auto &field = chunk->Light.field;
          if (Shared(field))
          {
            if (field->PaddedLight || field->PaddedDomains ||
                chunk->InputRevision.clock || chunk->InputRevision.geometry_clock)
              Result.retained_supported = false;
            for (const auto &proof : field->LightProofs)
              if (proof.input || proof.owner)
                Result.retained_supported = false;
          }
        }
        return;
      }
    }
#else
    (void)chunk;
#endif
    Result.retained_supported = false;
  }

  void Pending(const std::function<void()> &fn)
  {
    if (!RootOwnerRepresentationSupported) return;
    if (!VisitPending(fn, [&](const auto &job, AsyncIoJobKind kind) {
      ++Result.queued[static_cast<size_t>(kind)];
      Add(Result.callable_bytes, KnownCallbackRequestBytes<std::decay_t<decltype(job)>>(fn));
      Capture(job);
    })) UnknownJob();
  }

  void Borrow(AsyncIoBorrowedRoot &root, const void *object, const void *lifetime = nullptr)
  {
    const auto address = reinterpret_cast<uintptr_t>(object);
    const auto identity = reinterpret_cast<uintptr_t>(lifetime);
    if (!root.references)
    {
      root.object = address;
      root.lifetime = identity;
    }
    root.mixed |= root.object != address || root.lifetime != identity;
    Add(root.references, 1);
  }

  void Capture(const Io::LoadJob &job)
  {
    Borrow(Result.registry_root, &job.registry, job.registry.GetLifetimeIdentity().get());
    Text(Result.queued_backing, job.filePath);
    Text(Result.queued_backing, job.worldFolder);
    Shared(job.cancellation);
    Shared(job.read_probe_gate);
    Credit(job.credit, Owner.OutstandingLoads);
  }

  void Credit(const std::shared_ptr<AsyncIoCredit> &credit,
              const std::shared_ptr<std::atomic<size_t>> &expected)
  {
    if (credit && (credit->outstanding != expected || !credit->slots))
      Result.retained_supported = false;
    if (Shared(credit))
    {
      auto &identity = Scratch[Used - 1];
      identity.credit_counter = reinterpret_cast<uintptr_t>(credit->outstanding.get());
      identity.credit_slots = credit->slots;
      Shared(credit->outstanding);
    }
  }
  void Capture(const Io::SaveJob &job)
  {
    Credit(job.credit, Owner.OutstandingWrites);
    Text(Result.queued_backing, job.worldFolder);
    Snapshot(job.snapshot);
    Shared(job.probe_gate);
  }
  void Capture(const Io::SaveReceiptsJob &job)
  {
    Credit(job.credit, Owner.OutstandingWrites);
    Text(Result.queued_backing, job.worldFolder);
    Receipts(job.receipts);
  }
  void Capture(const Io::SaveFlagsJob &job)
  {
    Credit(job.credit, Owner.OutstandingFlagSaves);
    Text(Result.queued_backing, job.worldFolder);
    Text(Result.queued_backing, job.lightSignature);
    Buffer(Result.queued_backing, job.completeColumns.capacity(), sizeof(glm::ivec2));
  }
  void Capture(const Io::IndexWarmupJob &job)
  {
    Credit(job.credit, Owner.OutstandingIndexWarmups);
    Borrow(Result.storage_root, &job.storage);
    Text(Result.queued_backing, job.worldFolder);
  }
  void Capture(const Io::CleanupJob &job)
  {
    Credit(job.credit, Owner.OutstandingWrites);
    Borrow(Result.storage_root, &job.storage);
    Text(Result.queued_backing, job.worldFolder);
    if (job.cleanup.target<Io::RemoveSlices>())
      Add(Result.callable_bytes, KnownCallbackRequestBytes<Io::RemoveSlices>(job.cleanup));
    else if (job.cleanup.target<Io::RemoveColumn>())
      Add(Result.callable_bytes, KnownCallbackRequestBytes<Io::RemoveColumn>(job.cleanup));
    else
      UnknownJob();
  }

  void LoadResult(const AsyncChunkLoadResult &value, size_t &backing, size_t *input = nullptr,
                  size_t *decoded = nullptr)
  {
    size_t input_backing = 0, decoded_backing = 0;
    Buffer(input_backing, value.payload.capacity(), sizeof(uint8_t));
    Shared(value.cancellation);
    Credit(value.readCredit, Owner.OutstandingLoads);
    Receipts(value.columnLight);
    if (value.decodedBuffer)
    {
      Add(decoded_backing, sizeof(UChunkBuffer));
      Add(decoded_backing, value.decodedBuffer->GetOwnedAllocationBytes());
      const auto &payload = value.decodedBuffer->Payload;
      if (payload && (payload->Budget.budget || payload->Budget.job))
        Result.retained_supported = false;
    }
    if (input)
      *input = input_backing;
    if (decoded)
      *decoded = decoded_backing;
    Add(backing, input_backing);
    Add(backing, decoded_backing);
  }

  void SaveResult(const AsyncChunkSaveRequest &value, size_t &backing)
  {
    Credit(value.writeCredit, Owner.OutstandingWrites);
    Text(backing, value.worldFolder);
    Text(backing, value.error);
  }

  void FlagsResult(const AsyncColumnLightFlagsSaveResult &value, size_t &backing)
  {
    Credit(value.writeCredit, Owner.OutstandingFlagSaves);
    Text(backing, value.worldFolder);
    Text(backing, value.error);
  }

  void UnknownJob()
  {
    ++Result.unknown_jobs;
    Result.retained_supported = false;
  }

  void Pool(size_t index, JobThreadPoolSnapshot counts, size_t bytes)
  {
    Result.pools[index] = counts;
    Result.pool_queue_bytes[index] = bytes;
    Add(Result.active, counts.active);
  }

  template<class T, class Visit, class Finish>
  void Completed(size_t index, const UCompletedJobQueue<T> &queue, Visit &&visit, Finish &&finish)
  {
    queue.InspectStorage([&](size_t capacity) {
      Buffer(Result.completed_slots_bytes[index], capacity, sizeof(T));
    }, [&](const T &value) {
      ++Result.completed[index];
      visit(value);
    }, std::forward<Finish>(finish));
  }

  template<class T, class Visit>
  void Returned(size_t index, const std::vector<T> *batch, Visit &&visit)
  {
    if (!batch)
      return;
    Add(Result.returned[index], batch->size());
    Buffer(Result.returned_slots_bytes[index], batch->capacity(), sizeof(T));
    for (const auto &value : *batch)
      visit(value);
  }

  template<class Visit> void FlagsAndResults(const Visit &visit)
  {
    Owner.ColumnLightFlagsPool.InspectPendingJobs(visit, [&](auto counts, size_t bytes) {
      Pool(2, counts, bytes);
      Shared(Owner.SaveWriteProbeGate);
      Shared(Owner.LoadReadProbeGate);
      const std::array counters{&Owner.OutstandingLoads, &Owner.OutstandingWrites,
                                &Owner.OutstandingFlagSaves, &Owner.OutstandingIndexWarmups};
      for (size_t i = 0; i < counters.size(); ++i)
      {
        const auto &counter = *counters[i];
        Shared(counter);
        Result.credit_counters[i] = reinterpret_cast<uintptr_t>(counter.get());
        Result.admitted_slots[i] = counter->load(std::memory_order_relaxed);
      }
      // Retain the earlier completion locks through the last inspection so
      // all ready backing is from the same instant as the pending closures.
      Completed(0, Owner.CompletedLoads, [&](const AsyncChunkLoadResult &value) {
        LoadResult(value, Result.completed_backing);
      }, [&] {
        Completed(1, Owner.CompletedSaves, [&](const AsyncChunkSaveRequest &value) {
          SaveResult(value, Result.completed_backing);
        }, [&] {
          Completed(2, Owner.CompletedColumnLightFlagsSaves, [&](const AsyncColumnLightFlagsSaveResult &value) {
            FlagsResult(value, Result.completed_backing);
          }, [] {});
        });
      });
    });
  }

  const Io &Owner;
  AsyncIoStorageIdentity *Scratch;
  size_t ScratchCount;
  size_t Used{0};
  size_t RetainedSharedBlocks{0};
  bool InspectingReturned{false};
  AsyncIoStorage Result;
};

std::optional<UAsyncChunkIO::DispatchStorage> UAsyncChunkIO::InspectDispatchStorage(
    const UChunkStorageService &storage, const UBlockRegistry &registry) const
{
  if (!RootOwnerRepresentationSupported) return std::nullopt;
  DispatchStorage out{};
  out.separateBackground = bool(BackgroundIoPool);
  const auto *background = BackgroundIoPool ? BackgroundIoPool.get() : &LoadPool;
  const std::array counters{&OutstandingLoads, &OutstandingWrites, &OutstandingFlagSaves, &OutstandingIndexWarmups};
  std::array<size_t, kAsyncIoCreditKinds> pending{};
  bool valid = true;
  const auto add = [&](size_t &total, size_t n) {
    if (n > SIZE_MAX - total) valid = false;
    else total += n;
  };
  const auto inspect = [&](const UJobThreadPool &pool, const auto &finish) {
    pool.InspectPendingJobs([&](const std::function<void()> &fn) {
      if (!AsyncIoStorageInspector::VisitPending(fn, [&](const auto &job, AsyncIoJobKind kind) {
        using Job = std::decay_t<decltype(job)>;
        auto family = AsyncIoCreditKind::Write;
        const UJobThreadPool *route = background;
        if constexpr (std::is_same_v<Job, LoadJob>)
        {
          family = AsyncIoCreditKind::Load;
          route = &LoadPool;
          if (&job.registry != &registry || job.storage_identity != storage.GetKnownAirEvidenceIdentity())
            valid = false;
        }
        else if constexpr (std::is_same_v<Job, SaveFlagsJob>)
        {
          family = AsyncIoCreditKind::Flags;
          route = &ColumnLightFlagsPool;
        }
        else if constexpr (std::is_same_v<Job, IndexWarmupJob>)
        {
          family = AsyncIoCreditKind::Warmup;
          if (&job.storage != &storage) valid = false;
        }
        else if constexpr (std::is_same_v<Job, CleanupJob>)
        {
          if (&job.storage != &storage) valid = false;
          if (job.cleanup.template target<RemoveSlices>())
            add(out.callableBytes, KnownCallbackRequestBytes<RemoveSlices>(job.cleanup));
          else if (job.cleanup.template target<RemoveColumn>())
            add(out.callableBytes, KnownCallbackRequestBytes<RemoveColumn>(job.cleanup));
          else valid = false;
        }
        const auto i = static_cast<size_t>(family);
        if (job.owner != this || route != &pool || !job.credit || !job.credit->slots ||
            job.credit->outstanding != *counters[i]) valid = false;
        add(pending[i], 1);
        add(out.pending[static_cast<size_t>(kind)], 1);
        add(out.callableBytes, KnownCallbackRequestBytes<Job>(fn));
      })) valid = false;
    }, [&](JobThreadPoolSnapshot state, size_t bytes) {
      if (!state.workers || state.active > state.workers) valid = false;
      add(out.workers, state.workers);
      add(out.active, state.active);
      add(out.queueBytes, bytes);
      finish();
    });
  };
  // Match InspectRetainedIo lock order. Shared multi-slice credits already
  // count all slots. Do not charge the entire batch for every waiting job.
  const auto flags = [&] {
    inspect(ColumnLightFlagsPool, [&] {
      const auto source = ReadAdmissionSource();
      if (!IsAdmissionSourceBound(source)) valid = false;
      out.admitted = source.admitted;
      for (size_t i = 0; i < pending.size(); ++i)
        if (pending[i] > out.admitted[i]) valid = false;
    });
  };
  inspect(LoadPool, [&] {
    if (BackgroundIoPool) inspect(*BackgroundIoPool, flags);
    else flags();
  });
  if (!valid) return std::nullopt;
  return out;
}

AsyncIoStorage UAsyncChunkIO::InspectRetainedIo(AsyncIoStorageIdentity *scratch,
                                               size_t scratch_count,
                                               const AllocatorSourcePhase *phase,
                                               const AsyncIoReturnedBatches *returned,
                                               size_t returned_count) const
{
  auto result = AsyncIoStorageInspector(*this, scratch, scratch_count).Inspect(returned, returned_count);
  if (phase && phase->IsOpen())
    result.epoch = phase->epoch;
  return result;
}

AsyncIoRootBinding UAsyncChunkIO::InspectBorrowedIoRoots(const AllocatorSourcePhase &phase,
                                                        const UChunkStorageService &storage,
                                                        const UBlockRegistry &registry) const
{
  if (!phase.IsOpen() || !phase.epoch)
    return {};
  return {reinterpret_cast<uintptr_t>(this), reinterpret_cast<uintptr_t>(&storage),
          reinterpret_cast<uintptr_t>(&registry),
          reinterpret_cast<uintptr_t>(registry.GetLifetimeIdentity().get()),
          phase.epoch, storage.InspectDiskIndexStorage()};
}

NameStorageEnvelope MeasureRetainedAsyncIoBacking(const AsyncIoStorage &queues) noexcept
{
  NameStorageEnvelope out{0, !queues.io || queues.retained_supported, queues.overflow};
  for (const auto bytes : {queues.callable_bytes, queues.queued_backing,
                           queues.completed_backing, queues.retained_shared_bytes, queues.warmup_requested})
    NameStorageAdd(out, bytes);
  for (const auto bytes : queues.pool_queue_bytes)
    NameStorageAdd(out, bytes);
  for (const auto bytes : queues.completed_slots_bytes)
    NameStorageAdd(out, bytes);
  return out;
}

NameStorageEnvelope MeasureAsyncIoWithReturnedBacking(const AsyncIoStorage &queues) noexcept
{
  auto out = MeasureRetainedAsyncIoBacking(queues);
  if (queues.shared_bytes < queues.retained_shared_bytes)
  {
    out.supported = false;
    return out;
  }
  NameStorageAdd(out, queues.shared_bytes - queues.retained_shared_bytes);
  NameStorageAdd(out, queues.returned_backing);
  for (const auto bytes : queues.returned_slots_bytes)
    NameStorageAdd(out, bytes);
  return out;
}

AsyncIoWorkerRetainedOverlap JoinAsyncIoWorkerAndRetained(
    const AsyncIoWorkerSample &worker, const AsyncIoStorage &queues,
    const AsyncIoStorageIdentity *queue_shared, size_t queue_capacity) noexcept
{
  AsyncIoWorkerRetainedOverlap out;
  out.retained = MeasureRetainedAsyncIoBacking(queues);
  const auto &sources = worker.sources;
  out.worker = {0, sources.retained_supported, sources.overflow};
  for (const auto bytes : {sources.callable_bytes, sources.queued_backing,
                           sources.completed_backing, sources.shared_bytes})
    NameStorageAdd(out.worker, bytes);
  out.joined = out.retained;
  out.joined.supported &= out.worker.supported && queues.io && queues.io == sources.io &&
                          queues.active && worker.job && queue_shared && queues.shared_blocks <= queue_capacity &&
                          queues.shared_bytes == queues.retained_shared_bytes &&
                          queues.returned_slots_bytes == decltype(queues.returned_slots_bytes){} &&
                          sources.shared_blocks <= worker.shared.size();
  out.joined.overflow |= out.worker.overflow;
  if (!out.joined.supported || out.joined.overflow)
    return out;
  NameStorageEnvelope shared{0, true, false};
  const auto *queue_end = queue_shared + queues.shared_blocks;
  for (size_t i = 0; i < sources.shared_blocks; ++i)
  {
    const auto &owned = worker.shared[i];
    const auto alias = std::find_if(queue_shared, queue_end,
                                   [&](const auto &row) { return row.allocation == owned.allocation; });
    if (alias == queue_end)
      continue;
    if (alias->bytes != owned.bytes || alias->backing != owned.backing ||
        alias->credit_counter != owned.credit_counter || alias->credit_slots != owned.credit_slots)
    {
      out.joined.supported = false;
      return out;
    }
    ++out.shared_aliases;
    out.credit_aliases += owned.credit_slots != 0;
    NameStorageAdd(shared, owned.bytes);
    NameStorageAdd(shared, owned.backing);
  }
  out.shared_overlap = shared.requested;
  out.joined.overflow |= shared.overflow;
  if (shared.overflow || shared.requested > std::min(sources.shared_bytes, queues.shared_bytes))
  {
    out.joined.supported = false;
    return out;
  }
  NameStorageAdd(out.joined, out.worker.requested - shared.requested);
  return out;
}

template<class Job>
void UAsyncChunkIO::ObserveWorker(const Job &job, AsyncIoJobKind kind, AsyncIoWorkerStage stage,
                                 uint64_t key, const AsyncIoWorkerLocals &locals) const noexcept
{
  const auto *probe = WorkerProbe;
  if (probe && probe->sample && probe->phase.IsOpen() && probe->phase.epoch)
  {
    const auto sample = AsyncIoStorageInspector::MeasureWorker(
        *this, probe->phase.epoch, job, kind, stage, key, locals);
    probe->sample(probe->context, sample);
    return;
  }
  const bool decoded = kind == AsyncIoJobKind::Load && stage == AsyncIoWorkerStage::Decoded &&
                       locals.load && locals.load->success && locals.load->decodedBuffer &&
                       locals.load->format == ChunkDiskFormat::Binary;
  const bool written = kind == AsyncIoJobKind::Save && stage == AsyncIoWorkerStage::BeforePublish &&
                       locals.save && locals.save->success && locals.encoded_bytes &&
                       locals.save->format == ChunkDiskFormat::Binary;
  const bool flags = kind == AsyncIoJobKind::Flags && stage == AsyncIoWorkerStage::Codec &&
                     locals.flags && locals.codec && locals.flag_columns;
  const bool metadata = stage == AsyncIoWorkerStage::Codec && locals.save && locals.codec &&
                        ((kind == AsyncIoJobKind::Receipts && locals.codec->kind == IoCodecKind::ReceiptWrite) ||
                         (kind == AsyncIoJobKind::Cleanup && locals.codec->kind == IoCodecKind::SliceCleanup));
  const bool indexed = kind == AsyncIoJobKind::Warmup && stage == AsyncIoWorkerStage::Finished &&
                       locals.disk_index && locals.disk_index->selected_initialized && locals.disk_index->supported;
  if (!((key && (decoded || written || flags || metadata)) || indexed) || !IsTerrainIoStorageTraceEnabled())
    return;
  try
  {
    ObserveTerrainStorage(job, kind, stage, key, locals);
  }
  catch (const std::exception &)
  {
    // Measurement does not affect the terrain result or admission.
  }
}

template<class Job>
void UAsyncChunkIO::ObserveTerrainStorage(const Job &job, AsyncIoJobKind kind,
                                         AsyncIoWorkerStage stage, uint64_t key,
                                         const AsyncIoWorkerLocals &locals) const
{
  std::unique_lock lock(TerrainStorageSampleMutex, std::defer_lock);
  if (kind == AsyncIoJobKind::Warmup)
    lock.lock(); // The one warmup report runs after releasing the index lock.
  else if (!lock.try_lock())
    return;
  const auto index = static_cast<size_t>(kind);
  auto &count = TerrainStorageSampleCounts[index];
  auto &checkpoints = TerrainStorageSamples[index];
  const auto coord = locals.save ? locals.save->coord : locals.load ? locals.load->coord : glm::ivec3(0);
  if (kind == AsyncIoJobKind::Warmup)
    key = count + 1;
  if (count == checkpoints.size() ||
      std::any_of(checkpoints.begin(), checkpoints.begin() + count, [&](const auto &previous) {
        return previous.key == key && previous.coord == coord;
      }))
    return;
  const auto worker = AsyncIoStorageInspector::MeasureWorker(*this, 0, job, kind, stage, key, locals);
  std::vector<AsyncIoStorageIdentity> identities(4096);
  const auto queues = InspectRetainedIo(identities.data(), identities.size());
  const auto joined = JoinAsyncIoWorkerAndRetained(
      worker, queues, identities.data(), identities.size());
  if (!joined.joined.supported || joined.joined.overflow)
    return;
  const char *tag = "TerrainIoWorkingStorage";
  json row{
      {"schema", "terrain-io-working-storage.v1"},
      {"io_owner", queues.io},
      {"kind", TerrainIoStorageKindName(kind)}, {"key", key}, {"coord", {coord.x, coord.y, coord.z}},
      {"active_workers", queues.active}, {"queued", queues.queued}, {"ready", queues.completed},
      {"retained_requested_bytes", joined.retained.requested}, {"retained_shared_bytes", queues.shared_bytes},
      {"worker_callable_bytes", worker.sources.callable_bytes},
      {"worker_capture_bytes", worker.sources.queued_backing},
      {"worker_local_bytes", worker.sources.completed_backing},
      {"worker_shared_bytes", worker.sources.shared_bytes}, {"worker_requested_bytes", joined.worker.requested},
      {"shared_overlap_bytes", joined.shared_overlap}, {"shared_aliases", joined.shared_aliases},
      {"credit_aliases", joined.credit_aliases}, {"joined_requested_bytes", joined.joined.requested},
      {"input_bytes", worker.input_bytes}, {"decoded_bytes", worker.decoded_bytes},
      {"encoded_bytes", worker.encoded_bytes}, {"path_bytes", worker.path_bytes}};
  if (kind == AsyncIoJobKind::Flags)
  {
    tag = "TerrainIoFlagWorkingStorage";
    row["schema"] = "terrain-io-flag-working-storage.v1";
    row["flag_column_count"] = locals.flag_columns;
    row["codec_scratch_bytes"] = worker.codec.scratch_bytes;
    row["codec_stack_buffer_bytes"] = worker.codec.stack_buffer_bytes;
  }
  else if (IsTerrainMetadataStorageKind(kind))
  {
    tag = "TerrainIoMetadataWorkingStorage";
    row["schema"] = "terrain-io-metadata-working-storage.v1";
    row["operation"] = AsyncSaveOperationName(locals.save->operation);
    row["receipt_count"] = locals.receipt_count;
    row["cleanup_slice_count"] = locals.save->cleanupSliceCount;
    row["codec_scratch_bytes"] = worker.codec.scratch_bytes;
    row["codec_output_bytes"] = worker.codec.output_bytes;
  }
  else if (kind == AsyncIoJobKind::Warmup)
  {
    tag = "TerrainIoIndexStorage";
    row["schema"] = "terrain-io-index-storage.v1";
    row["storage_owner"] = worker.sources.storage_root.object;
    row["index_requested_bytes"] = worker.disk_index.requested;
    row["index_slice_requested_bytes"] = worker.disk_index.slice_requested;
    row["index_folders"] = worker.disk_index.folders;
    row["index_initialized_folders"] = worker.disk_index.initialized;
    row["index_columns"] = worker.disk_index.columns;
    row["index_slices"] = worker.disk_index.slices;
    row["selected_columns"] = worker.disk_index.selected_columns;
    row["selected_slices"] = worker.disk_index.selected_slices;
    row["directory_peak_recorded"] = worker.codec.kind == IoCodecKind::DiskDirectoryEntry;
    row["historical_directory_heap_bytes"] = worker.codec.scratch_bytes;
    row["historical_directory_stack_bytes"] = worker.codec.stack_buffer_bytes;
  }
  CubatariumLogInfo(tag, row.dump());
  checkpoints[count++] = {key, coord, false};
}

void UAsyncChunkIO::NoteTerrainStorageConsumed(AsyncIoJobKind kind, uint64_t key,
                                               glm::ivec3 coord) const noexcept
{
  if (!key || !IsTerrainIoStorageTraceEnabled())
    return;
  try
  {
    const auto index = static_cast<size_t>(kind);
    std::lock_guard lock(TerrainStorageSampleMutex);
    auto &checkpoints = TerrainStorageSamples[index];
    const auto end = checkpoints.begin() + TerrainStorageSampleCounts[index];
    auto it = std::find_if(checkpoints.begin(), end, [&](const auto &row) {
      return !row.consumed && row.key == key && row.coord == coord;
    });
    if (it == end)
      return;
    const json row{{"io_owner", reinterpret_cast<uintptr_t>(this)}, {"kind", TerrainIoStorageKindName(kind)},
                   {"key", key}, {"coord", {coord.x, coord.y, coord.z}}};
    const char *tag = kind == AsyncIoJobKind::Flags ? "TerrainIoFlagWorkingConsumed" :
        IsTerrainMetadataStorageKind(kind) ? "TerrainIoMetadataWorkingConsumed" : "TerrainIoWorkingConsumed";
    CubatariumLogInfo(tag, row.dump());
    it->consumed = true;
  }
  catch (const std::exception &)
  {
    // The result already belongs to the ordinary consumer.
  }
}

void UAsyncChunkIO::ObserveReturnedStorage(AsyncIoJobKind kind, const AsyncIoReturnedBatches &batches) const noexcept
{
  if (!(batches.loads && !batches.loads->empty()) &&
      !(batches.saves && !batches.saves->empty()) &&
      !(batches.flags && !batches.flags->empty()))
    return;
  if (!IsTerrainIoStorageTraceEnabled())
    return;
  try
  {
    const auto index = static_cast<size_t>(kind);
    std::lock_guard lock(TerrainStorageSampleMutex);
    auto &count = ReturnedStorageSampleCounts[index];
    if (count == kTerrainStorageSamplesPerKind)
      return;
    json transferred;
    const auto add = [&](AsyncIoJobKind actual_kind, uint64_t key, glm::ivec3 coord) {
      const auto actual_index = static_cast<size_t>(actual_kind);
      const auto &working = TerrainStorageSamples[actual_index];
      const auto end = working.begin() + TerrainStorageSampleCounts[actual_index];
      if (std::any_of(working.begin(), end, [&](const auto &row) {
            return !row.consumed && row.key == key && row.coord == coord;
          }))
        transferred.push_back({{"kind", TerrainIoStorageKindName(actual_kind)}, {"key", key},
                               {"coord", {coord.x, coord.y, coord.z}}});
    };
    if (kind == AsyncIoJobKind::Load && batches.loads)
      for (const auto &row : *batches.loads)
        if (row.success)
          add(kind, row.demandId, row.coord);
    if (kind == AsyncIoJobKind::Save && batches.saves)
      for (const auto &row : *batches.saves)
        if (row.success)
          add(TerrainSaveJobKind(row.operation), row.saveBatchId, row.coord);
    if (kind == AsyncIoJobKind::Flags && batches.flags)
      for (const auto &row : *batches.flags)
        if (row.success)
          add(kind, row.revision, glm::ivec3(0));
    if (transferred.empty())
      return;

    // The submitting thread owns these returned vectors throughout the retained inspection.
    std::vector<AsyncIoStorageIdentity> identities(4096);
    const auto queues = InspectRetainedIo(identities.data(), identities.size(), nullptr, &batches, 1);
    const auto retained = MeasureRetainedAsyncIoBacking(queues);
    const auto joined = MeasureAsyncIoWithReturnedBacking(queues);
    if (!joined.supported || joined.overflow)
      return;
    const json row{
        {"schema", "terrain-io-returned-storage.v1"}, {"io_owner", queues.io},
        {"kind", TerrainIoStorageKindName(kind)}, {"cohort", count + 1},
        {"active_workers", queues.active}, {"ready", queues.completed},
        {"retained_requested_bytes", retained.requested},
        {"retained_shared_bytes", queues.retained_shared_bytes}, {"combined_shared_bytes", queues.shared_bytes},
        {"returned_shared_aliases_in_retained", queues.returned_aliases_in_retained},
        {"returned_credit_aliases", queues.returned_credit_aliases},
        {"returned_credit_aliases_in_retained", queues.returned_credit_aliases_in_retained},
        {"returned", queues.returned}, {"returned_slots_bytes", queues.returned_slots_bytes},
        {"returned_backing_bytes", queues.returned_backing}, {"joined_requested_bytes", joined.requested},
        {"transferred", std::move(transferred)}};
    CubatariumLogInfo("TerrainIoReturnedStorage", row.dump());
    ++count;
  }
  catch (const std::exception &)
  {
    // The consumer still owns the original returned batch.
  }
}

AsyncIoExecutionStorage JoinAsyncIoWorkers(
    const AllocatorSourcePhase &phase, const AsyncIoRootBinding &roots,
    const AsyncIoStorage &queues,
    const AsyncIoStorageIdentity *queue_shared, size_t queue_shared_count,
    const AsyncIoWorkerSample *const *workers, size_t worker_count,
    AsyncIoStorageIdentity *scratch, size_t scratch_count) noexcept
{
  AsyncIoExecutionStorage result;
  if (!phase.IsOpen() || !phase.epoch ||
      queues.epoch != phase.epoch || !queues.io || !queues.retained_supported ||
      roots.epoch != phase.epoch || roots.io != queues.io ||
      !roots.storage || !roots.registry || !roots.registry_lifetime ||
      (worker_count && !workers) || worker_count != phase.participants || worker_count != queues.active ||
      queue_shared_count != queues.shared_blocks || (queue_shared_count && !queue_shared) ||
      !scratch)
    return result;

  result.supported = true;
  result.callable_bytes = queues.callable_bytes;
  result.captured_backing = queues.queued_backing;
  result.local_backing = queues.completed_backing;
  result.returned_backing = queues.returned_backing;
  const auto add = [&](size_t &total, size_t amount) {
    if (amount > SIZE_MAX - total)
    {
      result.overflow = true;
      result.supported = false;
      total = SIZE_MAX;
    }
    else
      total += amount;
  };
  const auto shared = [&](const AsyncIoStorageIdentity *nodes, size_t count, size_t expected) {
    size_t bytes = 0;
    for (size_t i = 0; i < count; ++i)
    {
      const auto &node = nodes[i];
      if (!node.allocation || !node.bytes)
      {
        result.supported = false;
        continue;
      }
      add(bytes, node.bytes);
      add(bytes, node.backing);
      const auto *end = scratch + result.shared_blocks;
      const auto *match = std::find_if(scratch, scratch + result.shared_blocks,
          [&](const auto &seen) { return seen.allocation == node.allocation; });
      if (match != end)
      {
        if (match->bytes != node.bytes || match->backing != node.backing ||
            match->credit_counter != node.credit_counter || match->credit_slots != node.credit_slots)
          result.supported = false;
        ++result.shared_aliases;
        continue;
      }
      if (result.shared_blocks == scratch_count)
      {
        result.supported = false;
        continue;
      }
      scratch[result.shared_blocks++] = node;
      add(result.shared_bytes, node.bytes);
      add(result.shared_bytes, node.backing);
      if (node.credit_counter || node.credit_slots)
      {
        const auto counter = std::find(queues.credit_counters.begin(), queues.credit_counters.end(), node.credit_counter);
        if (counter == queues.credit_counters.end() || !node.credit_counter || !node.credit_slots)
          result.supported = false;
        else
          add(result.admitted_slots[static_cast<size_t>(counter - queues.credit_counters.begin())], node.credit_slots);
      }
    }
    if (bytes != expected)
      result.supported = false;
  };
  const auto borrow = [&](size_t &total, const AsyncIoBorrowedRoot &root, size_t expected,
                          uintptr_t object, uintptr_t lifetime) {
    if (root.mixed || root.references != expected ||
        root.object != (expected ? object : 0) || root.lifetime != (expected ? lifetime : 0))
      result.supported = false;
    add(total, root.references);
  };
  add(result.local_backing, queues.warmup_requested);
  shared(queue_shared, queue_shared_count, queues.shared_bytes);
  const auto queued = [&](AsyncIoJobKind kind) { return queues.queued[static_cast<size_t>(kind)]; };
  size_t queued_storage = queued(AsyncIoJobKind::Warmup);
  add(queued_storage, queued(AsyncIoJobKind::Cleanup));
  borrow(result.storage_references, queues.storage_root, queued_storage, roots.storage, 0);
  borrow(result.registry_references, queues.registry_root, queued(AsyncIoJobKind::Load),
         roots.registry, roots.registry_lifetime);
  for (size_t i = 0; i < worker_count; ++i)
  {
    const auto *sample = workers[i];
    if (!sample || sample->sources.io != queues.io || sample->sources.epoch != phase.epoch ||
        !sample->sources.retained_supported || !sample->job || sample->thread == std::thread::id{} ||
        sample->kind >= AsyncIoJobKind::Count || sample->sources.shared_blocks > sample->shared.size())
    {
      result.supported = false;
      continue;
    }
    bool duplicate = false;
    for (size_t j = 0; j < i; ++j)
      if (workers[j] && (workers[j]->job == sample->job || workers[j]->thread == sample->thread))
        duplicate = true;
    if (duplicate)
    {
      result.supported = false;
      continue;
    }
    ++result.participants;
    add(result.callable_bytes, sample->sources.callable_bytes);
    add(result.captured_backing, sample->sources.queued_backing);
    add(result.local_backing, sample->sources.completed_backing);
    shared(sample->shared.data(), sample->sources.shared_blocks, sample->sources.shared_bytes);
    borrow(result.storage_references, sample->sources.storage_root,
           sample->kind == AsyncIoJobKind::Warmup || sample->kind == AsyncIoJobKind::Cleanup,
           roots.storage, 0);
    borrow(result.registry_references, sample->sources.registry_root,
           sample->kind == AsyncIoJobKind::Load, roots.registry, roots.registry_lifetime);
  }
  for (const auto bytes : queues.pool_queue_bytes)
    add(result.queue_slots, bytes);
  for (const auto bytes : queues.completed_slots_bytes)
    add(result.completion_slots, bytes);
  for (const auto bytes : queues.returned_slots_bytes)
    add(result.returned_slots, bytes);
  result.disk_index_requested = roots.disk_index.requested;
  result.supported &= roots.disk_index.supported;
  for (const auto bytes : {result.callable_bytes, result.captured_backing, result.local_backing,
                           result.shared_bytes, result.queue_slots, result.completion_slots,
                           result.returned_slots, result.returned_backing, result.disk_index_requested})
  {
    add(result.requested, bytes);
  }
  if (!phase.IsOpen() || result.participants != worker_count || result.admitted_slots != queues.admitted_slots)
    result.supported = false;
  return result;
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
  return CompletedColumnLightFlagsSaves.DrainAll(mutex_wait_ms,
                                                  mutex_held_ms);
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
  {
    BackgroundIoPool->WaitIdle();
  }
}

bool UAsyncChunkIO::WaitIdleFor(const std::chrono::milliseconds timeout)
{
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  if (!LoadPool.WaitIdleFor(timeout))
  {
    return false;
  }
  if (!BackgroundIoPool)
  {
    return true;
  }
  const auto now = std::chrono::steady_clock::now();
  const auto remaining = now < deadline
                             ? std::chrono::duration_cast<
                                   std::chrono::milliseconds>(deadline - now)
                             : std::chrono::milliseconds(0);
  return BackgroundIoPool->WaitIdleFor(remaining);
}

void UAsyncChunkIO::CancelPending()
{
  LoadPool.CancelPendingJobs();
  if (BackgroundIoPool)
  {
    BackgroundIoPool->CancelPendingJobs();
  }
}

void UAsyncChunkIO::NoteLoadCancellation()
{
  CancelledLoadSweepPending.store(true, std::memory_order_release);
}

std::size_t UAsyncChunkIO::DiscardCancelledLoads()
{
  if (!CancelledLoadSweepPending.exchange(false, std::memory_order_acq_rel))
  {
    return 0;
  }
  return CompletedLoads.EraseIf([](const AsyncChunkLoadResult &result)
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
