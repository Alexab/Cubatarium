#include "Core/Memory/StlSourceStorage.h"
#include "World/Persistence/WorldPersistence.h"
#include "Core/Platform/Log.h"
#include "World/Persistence/SaveFailurePolicy.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkBuffer.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/ChunkResidencyTrace.h"
#include "World/Chunks/ChunkStreamer.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/SessionTerrainColumn.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/Lighting/ChunkLighting.h"
#include "World/Lighting/LightCacheCertificate.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/GridMath.h"
#include <limits>
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ColumnEmergeState.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/WorldColumnRequestId.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <queue>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

#include "World/Streaming/WorldStreaming.h"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

using json = nlohmann::json;

namespace cutum
{
static void TraceSaveDifferences(const char *event, const UChunkManager &manager,
                                 glm::ivec3 ground, const TerrainColumnSaveStamp &stamp,
                                 uint64_t batch)
{
  if (!TraceChunkResidencyEnabled(ground))
    return;
  stamp.VisitDifferences(manager, [&](glm::ivec3 coord, int mask) {
    TraceChunkResidency(event, coord, {ground.x, mask, ground.z}, batch, &manager);
  });
}


namespace
{

bool IsWorldColumnSourceTraceEnabled()
{
  return WorldColumnSourceTraceEnabled();
}

bool IsWorldColumnSaveTraceEnabled()
{
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBA_WORLD_COLUMN_SAVE_TRACE");
    return value && value[0] == '1';
  }();
  return enabled;
}

bool IsStreamingDetailTraceEnabled()
{
  const char *value = std::getenv("CUBA_STREAMING_DETAIL_TRACE");
  return value && value[0] == '1';
}

void LogWorldColumnSource(const char *source, const char *outcome,
                          glm::ivec3 ground, const std::string &details)
{
  if (!IsWorldColumnSourceTraceEnabled())
  {
    return;
  }
  const std::string message = std::string("source=") + source +
                              " outcome=" + outcome + " coord=(" +
                              std::to_string(ground.x) + ",0," +
                              std::to_string(ground.z) + ") " + details;
  CubatariumLogInfo("WorldColumnSource", message);
}

void LogWorldColumnSave(const char *outcome, glm::ivec3 coord,
                        const std::string &details, bool always = false)
{
  if (!always && !IsWorldColumnSaveTraceEnabled())
  {
    return;
  }
  const std::string message = std::string("outcome=") + outcome + " coord=(" +
                              std::to_string(coord.x) + "," +
                              std::to_string(coord.y) + "," +
                              std::to_string(coord.z) + ") " + details;
  if (always)
  {
    // These are recoverable save/read-admission diagnostics. The resident
    // owner remains authoritative while the normal retry policy runs. The
    // error adapter opens a synchronous player dialog on Windows, so it must
    // not block this path. Fatal storage decisions belong to the save flow.
    CubatariumLogInfo("WorldColumnSave", message);
  }
  else
  {
    CubatariumLogInfo("WorldColumnSave", message);
  }
}

bool HasChunkDataFiles(const std::string &chunks_dir)
{
  if (!std::filesystem::exists(chunks_dir) ||
      !std::filesystem::is_directory(chunks_dir))
  {
    return false;
  }
  for (const auto &entry : std::filesystem::directory_iterator(chunks_dir))
  {
    const auto ext = entry.path().extension();
    if (ext == ".json" || ext == ".cchunk")
    {
      return true;
    }
  }
  return false;
}

bool CanPublishTerrainReadAtCapacity(const UWorld &world, glm::ivec3 ground)
{
  if (world.GetBlockWorld().GetChunkManager().HasResidentTerrainColumn(ground))
    return true;
  const auto *streaming = world.GetStreamingService();
  const auto *streamer = streaming ? streaming->GetStreamer() : nullptr;
  const auto *reserve = streamer ? streamer->GetEntryTerrainReserve() : nullptr;
  return reserve && reserve->Contains(ground);
}

} // namespace

auto UWorldPersistence::MakeStoredUWorldPersistence0()
{
  return [](glm::ivec3 column, const ColumnLightCaptureStats &stats)
    {
      CubatariumLogInfo(
          "PersistedLightCapture",
          "column=(" + std::to_string(column.x) + "," +
              std::to_string(column.z) +
              ") fields=" + std::to_string(stats.fields) +
              " padded=" + std::to_string(stats.padded) +
              " current=" + std::to_string(stats.current) +
              " retained_current=" + std::to_string(stats.retained_current) +
              " equivalent_catalog=" +
              std::to_string(stats.equivalent_catalog) +
              " stale_inputs=" + std::to_string(stats.stale_inputs) +
              " no_context=" + std::to_string(stats.no_context) +
              " exported=" + std::to_string(stats.exported) +
              " frozen_context=" + std::to_string(stats.frozen_context) +
              " complete_context=" + std::to_string(stats.complete_context) +
              " recorded_output=" + std::to_string(stats.recorded_output) +
              " bytes=" + std::to_string(stats.bytes) +
              " stale_sample=" + std::to_string(stats.has_stale_sample) +
              " stale_reason=" + std::to_string(stats.stale_reason) +
              " stale_coord=(" + std::to_string(stats.stale_coord.x) + "," +
              std::to_string(stats.stale_coord.y) + "," +
              std::to_string(stats.stale_coord.z) +
              ") absent_before=" + std::to_string(stats.absent_before) +
              " absent_now=" + std::to_string(stats.absent_now) +
              " incarnation_before=" +
              std::to_string(stats.incarnation_before) +
              " incarnation_now=" + std::to_string(stats.incarnation_now) +
              " content_before=" + std::to_string(stats.content_before) +
              " content_now=" + std::to_string(stats.content_now));
    };
}

UWorldPersistence::UWorldPersistence(UWorld *world_context)
    : RelightQueue(world_context, this), WorldContext(world_context)
{
  ChunkStorage = std::make_unique<UChunkStorageService>();
  AirCancellationProbe =
      DiskAirCancellationProbe(DiskAirCancellationProbe::Parse(
          std::getenv("CUBA_DISK_AIR_CANCEL_PROBE")));
  ReadFailureProbe = DiskReadFailureProbe(DiskAirCancellationProbe::Parse(
      std::getenv("CUBA_DISK_READ_FAILURE_PROBE")));
  if (IsEnvironmentFlagEnabled("CUBA_SURFACE_LIGHT_DIAGNOSTICS"))
    ChunkStorage->ObserveLightCapture =
        MakeStoredUWorldPersistence0();
}

void UWorldPersistence::SetWorldFolderPath(const std::string &path)
{
  if (WorldFolderPath == path)
  {
    return;
  }

  if (WorldContext)
    while (!PendingAsyncColumnLoadSlices.empty())
      CancelAsyncTerrainColumnLoad(*WorldContext, PendingAsyncColumnLoadSlices.begin()->first);

  SaveColumnLightFlagsIfDirty();
  if (!FlushColumnLightFlagsForWorldSwitch())
  {
    const std::string message =
        "outcome=light_flags_flush_timeout folder=" + WorldFolderPath +
        " revision=" + std::to_string(LightFlagStore.GetRevision());
    CubatariumLogInfo("WorldColumnSave", message);
  }

  if (ChunkStorage)
    for (const auto &pending : PendingAsyncColumnSaveSlices)
      ChunkStorage->ClearColumnSavePending(pending.first);
  PendingAsyncColumnSaveSlices.clear();
  WorldFolderPath = path;
  MetadataStore.ResetForFolderChange();
  ReadFailureEditCell.reset();
  ReadFailureRecoverySaveDemand.reset();
  ReadFailureRecoverySaveRequested = false;
  FailedColumnRetryAfter.clear();
  UnloadSaveReceipts.clear();
  PersistedColumnSaveReceipts.clear();
  IncompleteUnloadRetryAfter.clear();
  PendingSectionLightRestores.Clear();
  LightFlagStore.ResetForFolderChange();
  DiskIndexWarmupPending = false;
  if (!WorldFolderPath.empty())
  {
    EnsureChunkIoInitialized();
    DiskIndexWarmupPending =
        !AsyncChunkIo->RequestDiskIndexWarmup(*ChunkStorage, WorldFolderPath);
    LoadColumnLightFlags();
  }
}

void UWorldPersistence::ActivateRelocatedFolder(std::string folder) noexcept
{
  // The session save fenced all old handles and wrote the current flag
  // revision to staging. A full source volume must never be flushed here.
  WorldFolderPath = std::move(folder);
  MetadataStore.OnRelocatedFolder();
  ReadFailureEditCell.reset();
  ReadFailureRecoverySaveDemand.reset();
  ReadFailureRecoverySaveRequested = false;
  FailedColumnRetryAfter.clear();
  UnloadSaveReceipts.clear();
  PersistedColumnSaveReceipts.clear();
  IncompleteUnloadRetryAfter.clear();
  PendingSectionLightRestores.Clear();
  DiskIndexWarmupPending = true;
}

bool UWorldPersistence::HasPersistedTerrainOnDisk(
    const std::string &world_folder_path)
{
  const std::string chunks_dir = world_folder_path + "/chunks";
  if (HasChunkDataFiles(chunks_dir) ||
      UChunkStorageService::HasChunkFilesOnDisk(world_folder_path))
  {
    return true;
  }

  const std::string chunks_file = world_folder_path + "/chunks.json";
  if (!std::filesystem::exists(chunks_file))
  {
    return false;
  }

  try
  {
    std::ifstream file(chunks_file);
    if (!file.is_open())
    {
      return false;
    }
    const json data = json::parse(file);
    const std::string storage = data.value("storage", "");
    return storage == "per_file" || storage == "binary" || storage == "json";
  }
  catch (const json::exception &)
  {
    return false;
  }
}

void UWorldPersistence::EnsureChunkIoInitialized()
{
  if (!AsyncChunkIo)
  {
    AsyncChunkIo = std::make_unique<UAsyncChunkIO>();
  }
  if (!ChunkStorage)
  {
    ChunkStorage = std::make_unique<UChunkStorageService>();
  }
}

void UWorldPersistence::SetChunkWriteFormat(ChunkWriteFormat format)
{
  if (!ChunkStorage)
  {
    ChunkStorage = std::make_unique<UChunkStorageService>();
  }
  ChunkStorage->SetWriteFormat(format);
}

ChunkWriteFormat UWorldPersistence::GetChunkWriteFormat() const
{
  return ChunkStorage ? ChunkStorage->GetSettings().writeFormat
                      : ChunkWriteFormat::Binary;
}

bool UWorldPersistence::IsColumnLightComplete(glm::ivec2 ground_xz) const
{
  return LightFlagStore.IsColumnLightComplete(WorldContext, ground_xz);
}

const std::string &UWorldPersistence::CurrentLightCacheSignature() const
{
  return LightFlagStore.CurrentLightCacheSignature(WorldContext);
}

bool UWorldPersistence::EnsureLightCacheSignatureCurrent()
{
  return LightFlagStore.EnsureLightCacheSignatureCurrent(WorldContext);
}

void UWorldPersistence::SetColumnLightComplete(glm::ivec2 ground_xz,
                                               bool complete,
                                               const char *reason)
{
  LightFlagStore.SetColumnLightComplete(WorldContext, ground_xz, complete,
                                        reason);
}

void UWorldPersistence::ClearColumnLightComplete(glm::ivec2 ground_xz,
                                                 const char *reason)
{
  LightFlagStore.ClearColumnLightComplete(ground_xz, reason);
}

void UWorldPersistence::LoadColumnLightFlags()
{
  LightFlagStore.LoadColumnLightFlags(WorldContext, WorldFolderPath);
}

void UWorldPersistence::SaveColumnLightFlagsIfDirty(
    double *snapshot_ms, double *enqueue_ms, std::size_t *complete_columns_n,
    uint64_t *saved_revision)
{
  if (LightFlagStore.IsDirty() && !WorldFolderPath.empty())
    EnsureChunkIoInitialized();
  LightFlagStore.SaveColumnLightFlagsIfDirty(
      WorldContext, WorldFolderPath, AsyncChunkIo.get(), snapshot_ms,
      enqueue_ms, complete_columns_n, saved_revision);
}

uint64_t UWorldPersistence::WriteSessionLightFlags(const std::string &folder)
{
  return LightFlagStore.WriteSessionLightFlags(WorldContext, folder);
}

bool UWorldPersistence::SessionLightFlagsCurrent(
    uint64_t revision) const noexcept
{
  return LightFlagStore.SessionLightFlagsCurrent(revision);
}

void UWorldPersistence::AcknowledgeSessionLightFlags(uint64_t revision) noexcept
{
  LightFlagStore.AcknowledgeSessionLightFlags(revision);
}

void UWorldPersistence::ProcessColumnLightFlagSaveResults(
    double *queue_mutex_wait_ms, double *queue_mutex_held_ms,
    std::size_t *result_count, AsyncChunkIoTickMetrics *tick_metrics)
{
  LightFlagStore.ProcessColumnLightFlagSaveResults(
      WorldFolderPath, AsyncChunkIo.get(), queue_mutex_wait_ms,
      queue_mutex_held_ms, result_count, tick_metrics);
}

bool UWorldPersistence::FlushColumnLightFlagsForWorldSwitch()
{
  if (LightFlagStore.IsDirty() && !WorldFolderPath.empty())
    EnsureChunkIoInitialized();
  return LightFlagStore.FlushColumnLightFlagsForWorldSwitch(
      WorldContext, WorldFolderPath, AsyncChunkIo.get());
}

// Relight queue methods delegate to UTerrainRelightQueue (src/World/Lighting/TerrainRelightQueue.cpp).
void UWorldPersistence::EnqueueTerrainColumnRelight(
    int world_x, int world_z, const bool priority, int min_y, int max_y,
    const char *producer, UWorld *world_context)
{
  RelightQueue.EnqueueTerrainColumnRelight(world_x, world_z, priority, min_y,
                                           max_y, producer, world_context);
}

void UWorldPersistence::EnqueueBoundaryDependencyRelight(
    UWorld &world, int world_x, int world_z, int min_y, int max_y)
{
  RelightQueue.EnqueueBoundaryDependencyRelight(world, world_x, world_z, min_y,
                                                max_y);
}

bool UWorldPersistence::EnqueueVisibleRelight(
    int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
    int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
    uint8_t *outcome, int *victim_horiz, const char *producer)
{
  return RelightQueue.EnqueueVisibleRelight(
      world_x, world_z, min_y, max_y, focus_ground, max_horiz,
      protected_visible_columns, outcome, victim_horiz, producer);
}

bool UWorldPersistence::EnqueueVisibleDrawGateRelight(
    int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
    int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
    uint8_t *outcome, int *victim_horiz, const char *producer)
{
  return RelightQueue.EnqueueVisibleDrawGateRelight(
      world_x, world_z, min_y, max_y, focus_ground, max_horiz,
      protected_visible_columns, outcome, victim_horiz, producer);
}

void UWorldPersistence::NoteVisibleFirstMeshRelight(glm::ivec2 world_block_key,
                                                    int min_y, int max_y)
{
  RelightQueue.NoteVisibleFirstMeshRelight(world_block_key, min_y, max_y);
}

void UWorldPersistence::ClearVisibleFirstMeshRelightIfNotQueued(
    glm::ivec2 world_block_key)
{
  RelightQueue.ClearVisibleFirstMeshRelightIfNotQueued(world_block_key);
}

bool UWorldPersistence::TryEnqueueTerrainColumnRelight(
    UWorld &world, int world_x, int world_z, bool priority, int min_y,
    int max_y)
{
  return RelightQueue.TryEnqueueTerrainColumnRelight(world, world_x, world_z,
                                                     priority, min_y, max_y);
}

void UWorldPersistence::DeferFarRelightColumn(glm::ivec2 ground_xz, int min_y,
                                              int max_y, bool priority,
                                              const char *reason)
{
  RelightQueue.DeferFarRelightColumn(ground_xz, min_y, max_y, priority, reason);
}

void UWorldPersistence::ClearDeferredFarRelightColumn(glm::ivec2 ground_xz,
                                                      const char *reason)
{
  RelightQueue.ClearDeferredFarRelightColumn(ground_xz, reason);
}

void UWorldPersistence::CollectDeferredFarRelightKeys(
    size_t budget, std::vector<glm::ivec2> &keys)
{
  RelightQueue.CollectDeferredFarRelightKeys(budget, keys);
}

void UWorldPersistence::CollectTerrainRelightMarkerKeys(
    size_t budget, std::vector<glm::ivec2> &keys)
{
  RelightQueue.CollectTerrainRelightMarkerKeys(budget, keys);
}

std::optional<bool> UWorldPersistence::QueryQueuedMetadataOwnerCell(
    ColumnMetadataOwnerCell cell, glm::ivec2 world_key) const noexcept
{
  return RelightQueue.QueryQueuedMetadataOwnerCell(cell, world_key);
}

void UWorldPersistence::RetireTerrainRelightMarkers(glm::ivec2 ground_xz)
{
  RelightQueue.RetireTerrainRelightMarkers(ground_xz);
}

bool UWorldPersistence::TryRetireDeferredFarRelightColumn(glm::ivec2 ground_xz)
{
  return RelightQueue.TryRetireDeferredFarRelightColumn(ground_xz);
}

int UWorldPersistence::AdmitDeferredFarRelightColumns(
    UWorld &world, glm::ivec3 focus_ground, int pin_horiz)
{
  return RelightQueue.AdmitDeferredFarRelightColumns(world, focus_ground,
                                                     pin_horiz);
}

void UWorldPersistence::SetRelightFifoPin(glm::ivec2 chunk_xz, bool valid)
{
  RelightQueue.SetRelightFifoPin(chunk_xz, valid);
}

int UWorldPersistence::TakeRelightFifoOverflowDropped()
{
  return RelightQueue.TakeRelightFifoOverflowDropped();
}

int UWorldPersistence::TakeRelightFifoPinSaved()
{
  return RelightQueue.TakeRelightFifoPinSaved();
}

int UWorldPersistence::TakeRelightFifoPriorityInsert()
{
  return RelightQueue.TakeRelightFifoPriorityInsert();
}

int UWorldPersistence::TakeRelightFifoProtectBlock()
{
  return RelightQueue.TakeRelightFifoProtectBlock();
}

void UWorldPersistence::PromoteTerrainColumnRelight(glm::ivec2 world_block_key)
{
  RelightQueue.PromoteTerrainColumnRelight(world_block_key);
}

bool UWorldPersistence::PrioritizeTerrainColumnRelight(
    glm::ivec2 world_block_key, bool pin_in_flight)
{
  return RelightQueue.PrioritizeTerrainColumnRelight(world_block_key,
                                                     pin_in_flight);
}

int UWorldPersistence::PromoteNearTerrainColumnRelights(
    glm::ivec3 focus_ground, int radius_chunks)
{
  return RelightQueue.PromoteNearTerrainColumnRelights(focus_ground,
                                                       radius_chunks);
}

void UWorldPersistence::DrainTerrainColumnRelights(UWorld &world,
                                                   int max_bg_columns)
{
  RelightQueue.DrainTerrainColumnRelights(world, max_bg_columns);
}

int UWorldPersistence::GetPendingTerrainColumnRelightCount() const
{
  return RelightQueue.GetPendingTerrainColumnRelightCount();
}

std::optional<UWorldPersistence::RelightQueueStorage>
UWorldPersistence::ReadRelightQueueStorage(
    const UWorld &world, const ColumnMetadataQueueBound &queue,
    const DeferredColumnAdmissionSource &deferred,
    const MarkerColumnAdmissionSource &markers) const noexcept
{
  return RelightQueue.ReadRelightQueueStorage(*this, world, queue, deferred,
                                              markers);
}

TerrainRelightQueueSizes UWorldPersistence::GetTerrainRelightQueueSizes() const
{
  return RelightQueue.GetTerrainRelightQueueSizes();
}

bool UWorldPersistence::IsTerrainColumnRelightQueued(
    glm::ivec2 world_block_key) const
{
  return RelightQueue.IsTerrainColumnRelightQueued(world_block_key);
}

int UWorldPersistence::CancelTerrainColumnRelight(glm::ivec2 world_block_key)
{
  return RelightQueue.CancelTerrainColumnRelight(world_block_key);
}

UWorldPersistence::TerrainColumnRelightQueueInfo
UWorldPersistence::GetTerrainColumnRelightQueueInfo(
    glm::ivec2 world_block_key) const
{
  return RelightQueue.GetTerrainColumnRelightQueueInfo(world_block_key);
}

int UWorldPersistence::TrimFarRelightFifoFarthest(glm::ivec3 focus_ground,
                                                  int soft_cap,
                                                  int protect_horiz)
{
  return RelightQueue.TrimFarRelightFifoFarthest(focus_ground, soft_cap,
                                                 protect_horiz);
}

void UWorldPersistence::ClearPendingRelights(const char *reason)
{
  RelightQueue.ClearPendingRelights(reason);
}

void UWorldPersistence::FinalizeAsyncTerrainColumnLoad(
    UWorld &world, glm::ivec3 ground_coord, PendingAsyncColumnLoadState &state)
{
  const auto finalize_started = std::chrono::steady_clock::now();
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  const auto async_io_trace_details = [&]()
  {
    if (!IsWorldColumnSourceTraceEnabled() || !AsyncChunkIo)
    {
      return std::string{};
    }
    const double finalize_prelog_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - finalize_started)
            .count();
    const auto interval_ms = [](auto begin, auto end)
    {
      return std::to_string(begin == std::chrono::steady_clock::time_point{} || end < begin
                                ? -1.0
                                : std::chrono::duration<double, std::milli>(end - begin).count());
    };
    return " timing_slices=" + std::to_string(state.timing_slice_count) +
           " through_slices_ms=" + interval_ms(state.requested_at, state.slices_completed_at) +
           " restore_round_ms=" + interval_ms(state.slices_completed_at, state.restore_round_completed_at) +
           " ready_wait_ms=" + interval_ms(state.restore_round_completed_at, finalize_started) +
           " disk_discovery_ms=" + std::to_string(state.disk_discovery_ms) +
           " format_detect_ms=" + std::to_string(state.format_detect_ms) +
           " worker_queue_ms=" + std::to_string(state.worker_queue_ms) +
           " worker_queue_max_ms=" + std::to_string(state.worker_queue_max_ms) +
           " file_open_ms=" + std::to_string(state.file_open_ms) +
           " file_read_ms=" + std::to_string(state.file_read_ms) +
           " file_read_max_ms=" + std::to_string(state.file_read_max_ms) +
           " disk_probe_ms=" + std::to_string(state.disk_probe_ms) +
           " disk_probe_max_ms=" + std::to_string(state.disk_probe_max_ms) +
           " result_wait_ms=" + std::to_string(state.result_wait_ms) +
           " result_wait_max_ms=" + std::to_string(state.result_wait_max_ms) +
           " deserialize_ms=" + std::to_string(state.deserialize_ms) +
           " deserialize_max_ms=" + std::to_string(state.deserialize_max_ms) +
           " apply_ms=" + std::to_string(state.apply_ms) +
           " apply_max_ms=" + std::to_string(state.apply_max_ms) +
           " deserialize_apply_ms=" +
           std::to_string(state.deserialize_apply_ms) +
           " deserialize_apply_max_ms=" +
           std::to_string(state.deserialize_apply_max_ms) +
           " finalize_prelog_ms=" + std::to_string(finalize_prelog_ms) +
           " chunkio_workers=" +
           std::to_string(AsyncChunkIo->GetWorkerCount()) +
           " chunkio_load_workers=" +
           std::to_string(AsyncChunkIo->GetLoadWorkerCount()) +
           " chunkio_background_workers=" +
           std::to_string(AsyncChunkIo->GetBackgroundWorkerCount()) +
           " chunkio_pending_jobs=" +
           std::to_string(AsyncChunkIo->GetPendingJobCount()) +
           " chunkio_active_jobs=" +
           std::to_string(AsyncChunkIo->GetActiveJobCount()) +
           " chunkio_load_pending_jobs=" +
           std::to_string(AsyncChunkIo->GetLoadPendingJobCount()) +
           " chunkio_background_pending_jobs=" +
           std::to_string(AsyncChunkIo->GetBackgroundPendingJobCount()) +
           " chunkio_load_active_jobs=" +
           std::to_string(AsyncChunkIo->GetLoadActiveJobCount()) +
           " chunkio_background_active_jobs=" +
           std::to_string(AsyncChunkIo->GetBackgroundActiveJobCount()) +
           " chunkio_ready_loads=" +
           std::to_string(AsyncChunkIo->GetLoadResultQueueDepth()) +
           " chunkio_ready_saves=" +
           std::to_string(AsyncChunkIo->GetSaveResultQueueDepth()) +
           " pending_disk_columns=" +
           std::to_string(PendingAsyncColumnLoadSlices.size());
  };
  const int max_height = world.ProceduralTemplate.MaxHeight;
  const int min_height = world.ProceduralTemplate.MinHeight;

  const bool has_disk = state.highest_cy_on_disk != kNoChunkSliceOnDisk;
  if (has_disk && !state.had_disk_read_failure && !state.had_invalid_token)
    if (!ChunkStorage->ResolveTerrainColumnRead(world.BlockWorld,
                                                WorldFolderPath, ground_coord,
                                                max_height, min_height))
    {
      state.had_disk_read_failure = true;
      world.BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(
          ground_coord);
    }
  const bool complete =
      IsTerrainChunkComplete(world.BlockWorld, ground_coord, max_height,
                             state.highest_cy_on_disk == kNoChunkSliceOnDisk
                                 ? kNoTerrainChunkSlice
                                 : state.highest_cy_on_disk,
                             min_height);
  const bool should_retry = has_disk && (state.had_disk_read_failure ||
                                         state.had_invalid_token || !complete);
  const double load_ms =
      state.requested_at == std::chrono::steady_clock::time_point{}
          ? 0.0
          : std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - state.requested_at)
                .count();

  if (should_retry && state.highest_cy_on_disk >= FloorDiv(min_height, CHUNK_SIZE) &&
      state.retry_generation < kMaxAsyncColumnLoadRetries)
  {
    world.BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(
        ground_coord);
    LogWorldColumnSource(
        "disk", "retry", ground_coord,
        "highest_cy=" + std::to_string(state.highest_cy_on_disk) +
            " demand_id=" + std::to_string(state.demand_id) +
            " retry=" + std::to_string(state.retry_generation + 1) +
            " read_failed=" + (state.had_disk_read_failure ? "1" : "0") +
            " token_invalid=" + (state.had_invalid_token ? "1" : "0") +
            " complete=" + (complete ? "1" : "0") + " elapsed_ms=" +
            std::to_string(load_ms) + async_io_trace_details());
    PendingAsyncColumnLoadState retry_state;
    retry_state.cancellation = std::make_shared<std::atomic<bool>>(false);
    if (state.cancellation)
      state.cancellation->store(true, std::memory_order_release);
    PendingSectionLightRestores.CancelColumn(ground_coord);
    if (world.Streaming)
      world.Streaming->GetChunkGenTokens().Bump(ground_coord);
    retry_state.demand_id = NextWorldColumnRequestId();
    retry_state.highest_cy_on_disk = state.highest_cy_on_disk;
    retry_state.requested_at = state.requested_at;
    retry_state.disk_discovery_ms = state.disk_discovery_ms;
    retry_state.retry_generation = state.retry_generation + 1;
    retry_state.timing_slice_count = state.timing_slice_count;
    retry_state.format_detect_ms = state.format_detect_ms;
    retry_state.worker_queue_ms = state.worker_queue_ms;
    retry_state.worker_queue_max_ms = state.worker_queue_max_ms;
    retry_state.file_open_ms = state.file_open_ms;
    retry_state.file_read_ms = state.file_read_ms;
    retry_state.file_read_max_ms = state.file_read_max_ms;
    retry_state.disk_probe_ms = state.disk_probe_ms;
    retry_state.disk_probe_max_ms = state.disk_probe_max_ms;
    retry_state.result_wait_ms = state.result_wait_ms;
    retry_state.result_wait_max_ms = state.result_wait_max_ms;
    retry_state.deserialize_ms = state.deserialize_ms;
    retry_state.deserialize_max_ms = state.deserialize_max_ms;
    retry_state.apply_ms = state.apply_ms;
    retry_state.apply_max_ms = state.apply_max_ms;
    retry_state.deserialize_apply_ms = state.deserialize_apply_ms;
    retry_state.deserialize_apply_max_ms = state.deserialize_apply_max_ms;
    try
    {
      BeginTerrainColumnRead(world, ground_coord, retry_state, false);
      TraceChunkResidency("disk_column_retry", ground_coord, ground_coord,
                          state.demand_id, &world.BlockWorld.GetChunkManager());
      TraceChunkResidency("disk_column_queued", ground_coord, ground_coord,
                          retry_state.demand_id,
                          &world.BlockWorld.GetChunkManager());
    }
    catch (...)
    {
      retry_state.cancellation->store(true, std::memory_order_release);
      throw; // The original map row still owns its exact installed terrain.
    }
    static_assert(std::is_nothrow_move_assignable_v<PendingAsyncColumnLoadState>);
    retry_state.installed_terrain = std::move(state.installed_terrain);
    state = std::move(retry_state);
    return;
  }

  if (!complete)
  {
    LogWorldColumnSource(
        "disk", "incomplete", ground_coord,
        "highest_cy=" + std::to_string(state.highest_cy_on_disk) +
            " demand_id=" + std::to_string(state.demand_id) +
            " retry=" + std::to_string(state.retry_generation) +
            " read_failed=" + (state.had_disk_read_failure ? "1" : "0") +
            " token_invalid=" + (state.had_invalid_token ? "1" : "0") +
            " elapsed_ms=" + std::to_string(load_ms) +
            async_io_trace_details());
    if (has_disk)
    {
      world.BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(
          ground_coord);
      FailedColumnRetryAfter[ground_coord] =
          std::chrono::steady_clock::now() + std::chrono::seconds(1);
      TraceChunkResidency("disk_read_exhausted", ground_coord, ground_coord,
                          state.demand_id, &world.BlockWorld.GetChunkManager());
    }
    return;
  }

  if (state.had_disk_read_failure || state.had_invalid_token)
  {
    world.BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(
        ground_coord);
    FailedColumnRetryAfter[ground_coord] =
        std::chrono::steady_clock::now() + std::chrono::seconds(1);
    return;
  }
  FailedColumnRetryAfter.erase(ground_coord);
  if (has_disk && ReadFailureProbe.Enabled())
    TraceChunkResidency("disk_read_recovered", ground_coord, ground_coord,
                        state.demand_id, &world.BlockWorld.GetChunkManager());

  if (has_disk && !state.had_disk_read_failure && !state.had_invalid_token)
  {
    TraceChunkResidency("disk_column_complete", ground_coord, ground_coord,
                        state.demand_id, &world.BlockWorld.GetChunkManager());
    if (world.BlockRegistry && !WorldFolderPath.empty())
    {
      const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
      const auto &settings = world.GetProceduralSettings();
      TerrainColumnSaveStamp disk_stamp(world.BlockWorld.GetChunkManager(),
                                        ground_coord, settings.MinHeight,
                                        settings.MaxHeight);
      RecordPersistedColumnSave(ground_coord, WorldFolderPath,
                                settings.MinHeight, settings.MaxHeight,
                                catalog, std::move(disk_stamp), /*durable=*/true);
    }
  }
  LogWorldColumnSource(
      has_disk ? "disk" : "empty-disk-column", "complete", ground_coord,
      "highest_cy=" + std::to_string(state.highest_cy_on_disk) +
          " demand_id=" + std::to_string(state.demand_id) +
          " disk_light=" + (state.had_disk_light ? "1" : "0") +
          " retry=" + std::to_string(state.retry_generation) +
          " elapsed_ms=" + std::to_string(load_ms) + async_io_trace_details());

  if (!world.Streaming || !world.Streaming->GetStreamer())
  {
    return;
  }

  if (has_disk)
    world.Streaming->QueueLoadedTerrainPhysics(world, ground_coord,
                                               state.highest_cy_on_disk);

  // Initial spatial loading has not restored the player yet. Its own
  // relight phase consumes all complete columns at the saved focus, then
  // queues the approach meshes. Per-slice streaming work here would target
  // the old focus and create meshes for the outer, input-only ring.
  const bool initial_load = world.CoopSession && world.CoopSession->Active &&
      world.CoopSession->Kind == WorldCoopKind::Load && !world.BlockWorldReady &&
      world.IsLightingRelightDeferred() && world.BlockRegistry;
  if ((has_disk || complete) && !initial_load)
  {
    const glm::ivec3 focus_ground =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const int focus_radius = world.GetRenderDistanceChunks() + 1;
    const bool near_focus =
        std::abs(ground_coord.x - focus_ground.x) <= focus_radius &&
        std::abs(ground_coord.z - focus_ground.z) <= focus_radius;
    const ProceduralSettings &settings = world.GetProceduralSettings();

    // Default relight range (used when the mesh gate isn't blocking yet).
    const int relight_min_full =
        std::max(settings.MinHeight, settings.SeaLevel - CHUNK_SIZE * 2);
    const int relight_max_full = settings.MaxHeight;

    if (!world.IsLightingRelightDeferred() && !state.had_disk_light)
    {
      // Mesh gate band = sea±2 CHUNK ∪ player when near (same as commit).
      const int sea = settings.SeaLevel;
      int dirty_min = std::max(settings.MinHeight, sea - CHUNK_SIZE);
      int dirty_max = std::min(settings.MaxHeight, sea + CHUNK_SIZE * 2);
      if (near_focus)
      {
        const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
        dirty_min = std::min(dirty_min, std::max(settings.MinHeight,
                                                 focus_block.y - CHUNK_SIZE));
        dirty_max =
            std::max(dirty_max, std::min(settings.MaxHeight,
                                         focus_block.y + CHUNK_SIZE * 2));
      }

      // SoftDefer: finalize_pending_gate must line up with the mesh-gate band.
      const int horiz = std::max(std::abs(ground_coord.x - focus_ground.x),
                                 std::abs(ground_coord.z - focus_ground.z));
      const glm::ivec2 col_xz(ground_coord.x, ground_coord.z);
      const auto note_commit_pl = [&](int dmin, int dmax)
      {
        // FZ2.2-C1b/C1c: FullyDark-only + idempotent Note.
        if (!world.ColumnFullyDarkSolidDrawable(col_xz))
        {
          return;
        }
        world.TryNotePendingLightBeforeMesh(ground_coord, dmin, dmax,
                                            __FUNCTION__);
      };
      const int fifo_n = GetPendingTerrainColumnRelightCount();
      const int soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
      const float fifo_frac = URuntimeTuning::Get().RelightFifoAdmitFrac;
      const bool defer_far =
          world.IsEnterLitGateActive()
              ? (fifo_n >= UTerrainRelightQueue::kTerrainRelightFifoCapacity - 4)
              : ShouldDeferFarRelightEnqueueOnFifoPressure(
                    horiz, RelightMissPinMaxHoriz(), fifo_n, soft_cap,
                    fifo_frac);
      if (defer_far)
      {
        DeferFarRelightColumn(col_xz, dirty_min, dirty_max, near_focus,
                              "disk_load_commit_fifo_pressure");
        note_commit_pl(dirty_min, dirty_max);
        ++world.GetPhysicsTelemetryMutable().RelightDeferredFarEnqueueN;
      }
      else
      {
        EnqueueTerrainColumnRelight(ground_coord.x * CHUNK_SIZE,
                                    ground_coord.z * CHUNK_SIZE, near_focus,
                                    dirty_min, dirty_max, __FUNCTION__, &world);
        note_commit_pl(dirty_min, dirty_max);
      }
      // FZ2-T2 / FZ2.2-C1a: lit-ring seed — off by default (Fz2LitRingSeed).
      if (URuntimeTuning::Get().Fz2LitRingSeed && near_focus &&
          horiz <= kVisualStageLitDrawableHoriz && world.IsEnterLitGateActive())
      {
        const glm::ivec2 world_key(col_xz.x * CHUNK_SIZE,
                                   col_xz.y * CHUNK_SIZE);
        if (!IsTerrainColumnRelightQueued(world_key) &&
            !world.IsAsyncRelightColumnInFlight(col_xz) &&
            !world.IsPendingLightBeforeMesh(col_xz) &&
            world.ColumnFullyDarkSolidDrawable(col_xz))
        {
          EnqueueTerrainColumnRelight(
              ground_coord.x * CHUNK_SIZE, ground_coord.z * CHUNK_SIZE,
              /*priority=*/true, dirty_min, dirty_max, __FUNCTION__, &world);
          world.TryNotePendingLightBeforeMesh(ground_coord, dirty_min,
                                              dirty_max, __FUNCTION__);
        }
      }
      // Focus: first-mesh Dirty immediately (preview). Far waits MarkRelit
      // under Yellow/Red via commit path; disk-load always Dirty near.
      if (near_focus)
      {
        world.GetMeshService().MarkTerrainChunkMeshDirtySeamed(
            ground_coord, dirty_min, dirty_max, false,
            MeshRevisionBumpReason::PersistenceTerrainLoad);
        // TD-ARCH-015: warm Capture store on first-mesh admit (not remesh).
        world.GetMeshService().PrefetchMeshCaptureBand(
            world.GetBlockWorld(), ground_coord, dirty_min, dirty_max);
      }
    }
    else if (ShouldTrustDiskLightmap(state.had_disk_light,
                                     IsColumnLightComplete(glm::ivec2(
                                         ground_coord.x, ground_coord.z)),
                                     world.IsLightingRelightDeferred()))
    {
      // Trusted disk lightmap: remesh only — no Capture FIFO refeed.
      // Bake-before-present: Dirty without LitReady until non-FullyDark
      // drawable settle (no near_focus LitReady bypass — that caused
      // VB/flicker). Seamed neighbors off: avoid 3x3 Dirty dual with neighbor
      // FirstMesh/RAA.
      ++world.GetPhysicsTelemetryMutable().DiskLightTrustedN;
      const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
      int dirty_min = std::max(settings.MinHeight, focus_block.y - CHUNK_SIZE);
      int dirty_max =
          std::min(settings.MaxHeight, focus_block.y + CHUNK_SIZE * 2);
      if (settings.FillWater)
      {
        dirty_min =
            std::min(dirty_min, std::max(settings.MinHeight,
                                         settings.SeaLevel - CHUNK_SIZE));
        dirty_max =
            std::max(dirty_max, std::min(settings.MaxHeight,
                                         settings.SeaLevel + CHUNK_SIZE * 2));
      }
      world.GetMeshService().MarkTerrainChunkMeshDirtySeamed(
          ground_coord, dirty_min, dirty_max, false,
          MeshRevisionBumpReason::PersistenceTerrainLoad);
      const int cy0 = FloorDiv(dirty_min, CHUNK_SIZE);
      const int cy1 = FloorDiv(dirty_max, CHUNK_SIZE);
      bool has_lit_drawable = false;
      bool remesh_in_flight = false;
      for (int cy = cy0; cy <= cy1; ++cy)
      {
        const glm::ivec3 coord(ground_coord.x, cy, ground_coord.z);
        if (world.GetMeshService().HasDrawableGreedyMesh(coord) &&
            !world.GetMeshService().GetCache().ChunkHasFullyDarkFace(coord))
        {
          has_lit_drawable = true;
        }
        if (ColumnHasRemeshOwner(
                world.GetMeshService().IsChunkMeshDirty(coord),
                world.GetMeshService().IsRemeshAfterApplyPending(coord),
                world.GetMeshService().IsPendingGpuApply(coord),
                world.GetMeshService().HasInflightMeshBuild(coord)))
        {
          remesh_in_flight = true;
        }
      }
      if (ShouldSetLitReadyOnTrustedDisk(has_lit_drawable, remesh_in_flight))
      {
        world.SetColumnEmergeState(ground_coord, ColumnEmergeState::LitReady);
      }
      else
      {
        world.SetColumnEmergeState(ground_coord, ColumnEmergeState::Meshing);
        world.NoteStickyRemeshAfterLight(
            glm::ivec2(ground_coord.x, ground_coord.z));
      }
      // Seam repair: at most one incomplete cardinal neighbor near focus.
      if (near_focus)
      {
        static const glm::ivec2 kCardinals[] = {
            {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (const glm::ivec2 &d : kCardinals)
        {
          const glm::ivec2 n(ground_coord.x + d.x, ground_coord.z + d.y);
          if (IsColumnLightComplete(n))
          {
            continue;
          }
          world.GetColumnFlowExecutor().EnqueueForWorld(
              world, n, ColumnWorkKind::RelightThenMesh,
              /*priority=*/50);
          ++world.GetPhysicsTelemetryMutable().DiskLightRepairedN;
          break;
        }
      }
    }
    else
    {
      // Disk light present but not complete, or relight deferred: Capture path.
      TryEnqueueTerrainColumnRelight(world, ground_coord.x * CHUNK_SIZE,
                                     ground_coord.z * CHUNK_SIZE, near_focus,
                                     relight_min_full, relight_max_full);

      // Disk already lit: remesh visible band only (player ∪ sea), not full
      // 0..MaxHeight (that flooded Dirty on every column load).
      const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
      int dirty_min = std::max(settings.MinHeight, focus_block.y - CHUNK_SIZE);
      int dirty_max =
          std::min(settings.MaxHeight, focus_block.y + CHUNK_SIZE * 2);
      if (settings.FillWater)
      {
        dirty_min =
            std::min(dirty_min, std::max(settings.MinHeight,
                                         settings.SeaLevel - CHUNK_SIZE));
        dirty_max =
            std::max(dirty_max, std::min(settings.MaxHeight,
                                         settings.SeaLevel + CHUNK_SIZE * 2));
      }
      world.GetMeshService().MarkTerrainChunkMeshDirtySeamed(
          ground_coord, dirty_min, dirty_max, near_focus,
          MeshRevisionBumpReason::PersistenceTerrainLoad);
    }
  }
  world.Streaming->GetStreamer()->NotifyChunkCommitted(ground_coord);
  if (ReadFailureEditCell && !ReadFailureRecoverySaveRequested &&
      UChunkManager::WorldToChunk(*ReadFailureEditCell).x == ground_coord.x &&
      UChunkManager::WorldToChunk(*ReadFailureEditCell).z == ground_coord.z)
    ReadFailureRecoverySaveDemand = state.demand_id;
}

std::size_t UWorldPersistence::DrainPendingSectionLightRestores(UWorld &world)
{
  if (!world.BlockRegistry || !world.Streaming)
    return 0;
  const auto stats = PendingSectionLightRestores.Drain(
      world.BlockWorld, world.BlockRegistry->GetDefinitionsCatalogSnapshot(),
      [&](glm::ivec3 coord, uint64_t owner)
      {
        return world.Streaming->GetChunkGenTokens()
                   .Current({coord.x, 0, coord.z})
                   .sequence == owner;
      },
      [&](glm::ivec3 coord)
      { world.NoteChunkSliceLightCalculationSettled(coord); });
  if (stats.restored || stats.rejected || stats.cancelled)
  {
    std::string rejection_details;
    for (size_t n = 0; n < stats.reasons.size(); ++n)
      if (stats.reasons[n])
        rejection_details +=
            " reject_" +
            std::string(SectionLightRestoreFailureName(
                static_cast<SectionLightRestoreFailure>(n))) +
            "=" + std::to_string(stats.reasons[n]);
    CubatariumLogInfo(
        "PersistedLight",
        "restored=" + std::to_string(stats.restored) +
            " rejected=" + std::to_string(stats.rejected) +
            " cancelled=" + std::to_string(stats.cancelled) + " pending=" +
            std::to_string(PendingSectionLightRestores.Size()) + " bytes=" +
            std::to_string(PendingSectionLightRestores.RetainedBytes()) +
            rejection_details);
    if (stats.first_rejected)
    {
      const auto &[coord, d] = *stats.first_rejected;
      const auto xyz = [](glm::ivec3 v)
      {
        return std::to_string(v.x) + "," + std::to_string(v.y) + "," +
               std::to_string(v.z);
      };
      CubatariumLogInfo("PersistedLightReject",
                        "target=" + xyz(coord) + " reason=" +
                            SectionLightRestoreFailureName(d.reason) +
                            " has_input=" + std::to_string(d.has_input) +
                            " input=" + xyz(d.input_coord) +
                            " known=" + std::to_string(d.current_known) +
                            " expected=" + std::to_string(d.expected) +
                            " current=" + std::to_string(d.current));
    }
  }
  return stats.restored + stats.rejected + stats.cancelled +
         stats.waiting + stats.current;
}

AsyncChunkIoTickMetrics UWorldPersistence::TickAsyncChunkIo(
    UWorld &world, std::size_t max_slice_applies_override, double max_apply_ms,
    std::optional<std::size_t> terrain_limit, const RequiredDataLease *entry_reserve,
    ChunkIoDrainIntent intent)
{
  NoteTerrainIoWorld(world);
  const auto tick_started = std::chrono::steady_clock::now();
  AsyncChunkIoTickMetrics metrics;
  if (!ChunkStorage)
  {
    metrics.tick_wall_ms = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - tick_started)
                               .count();
    metrics.unattributed_ms = metrics.tick_wall_ms;
    return metrics;
  }
  ExpireTerrainReadCooldowns(tick_started);
  if (DiskIndexWarmupPending && AsyncChunkIo && intent == ChunkIoDrainIntent::Ordinary)
    DiskIndexWarmupPending =
        !AsyncChunkIo->RequestDiskIndexWarmup(*ChunkStorage, WorldFolderPath);

  const auto light_flags_result_drain_started =
      std::chrono::steady_clock::now();
  ProcessColumnLightFlagSaveResults(
      &metrics.light_flags_result_queue_mutex_wait_ms,
      &metrics.light_flags_result_queue_mutex_held_ms,
      &metrics.light_flags_result_count, &metrics);
  metrics.light_flags_result_drain_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - light_flags_result_drain_started)
          .count();
  if (IsStreamingDetailTraceEnabled() &&
      (metrics.light_flags_result_drain_ms >= 25.0 ||
       metrics.light_flags_result_queue_mutex_wait_ms >= 2.0 ||
       metrics.light_flags_result_queue_mutex_held_ms >= 2.0))
  {
    const double other_ms =
        (std::max)(0.0, metrics.light_flags_result_drain_ms -
                            metrics.light_flags_result_queue_mutex_wait_ms -
                            metrics.light_flags_result_queue_mutex_held_ms);
    const std::string message =
        "detail=light_flags_result_drain elapsed_ms=" +
        std::to_string(metrics.light_flags_result_drain_ms) +
        " queue_wait_ms=" +
        std::to_string(metrics.light_flags_result_queue_mutex_wait_ms) +
        " queue_held_ms=" +
        std::to_string(metrics.light_flags_result_queue_mutex_held_ms) +
        " result_processing_ms=" + std::to_string(other_ms) +
        " results_n=" + std::to_string(metrics.light_flags_result_count);
    CubatariumLogInfo("StreamingDetail", message);
  }
  bool light_restores_drained = false;
  std::vector<AsyncChunkLoadResult> completed_loads;
  if (AsyncChunkIo && world.ProceduralTemplate.AsyncChunkIo)
  {
    if (AirCancellationProbe.Enabled())
      AirCancellationProbe.ObserveFocus(
          UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock()));
    if (ReadFailureProbe.Enabled())
      ReadFailureProbe.ObserveFocus(
          UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock()));
    const auto discard_started = std::chrono::steady_clock::now();
    metrics.cancelled_discard_n = AsyncChunkIo->DiscardCancelledLoads();
    metrics.discard_cancelled_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - discard_started)
            .count();
    const bool trace_async_io = IsWorldColumnSourceTraceEnabled();
    const double frame_ms = world.GetLastMovementFrameMs();
    std::size_t max_slice_applies = max_slice_applies_override;
    if (max_slice_applies == 0)
    {
      max_slice_applies = 10;
      if (frame_ms > 24.0)
      {
        max_slice_applies = 4;
      }
      else if (frame_ms > 16.0)
      {
        max_slice_applies = 6;
      }
    }
    const double effective_apply_budget_ms =
        max_apply_ms > 0.0
            ? max_apply_ms
            : (frame_ms > 24.0 ? 4.0 : (frame_ms > 16.0 ? 5.0 : 6.0));
    const auto apply_started = std::chrono::steady_clock::now();
    std::size_t applied_slices = 0;
    const auto apply_budget_expired = [&]()
    {
      const bool expired = applied_slices > 0 &&
                           std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - apply_started)
                                   .count() >= effective_apply_budget_ms;
      metrics.apply_time_budget_hit = metrics.apply_time_budget_hit || expired;
      return expired;
    };
    const glm::ivec3 focus_chunk =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const auto result_selection_time = std::chrono::steady_clock::now();
    const auto result_rank = [&](const AsyncChunkLoadResult &load)
    {
      const glm::ivec3 ground(load.coord.x, 0, load.coord.z);
      const bool has_pending_column =
          PendingAsyncColumnLoadSlices.find(ground) !=
          PendingAsyncColumnLoadSlices.end();
      const int distance = (std::max)(std::abs(load.coord.x - focus_chunk.x),
                                      std::abs(load.coord.z - focus_chunk.z));
      int age_bonus = 0;
      if (load.submittedAt != std::chrono::steady_clock::time_point{} &&
          result_selection_time > load.submittedAt)
      {
        const double age_sec = std::chrono::duration<double>(
                                   result_selection_time - load.submittedAt)
                                   .count();
        age_bonus = (std::min)(256, static_cast<int>(age_sec / 5.0));
      }
      return std::tuple<int, int, std::chrono::steady_clock::time_point>{
          has_pending_column ? 0 : 1, (std::max)(0, distance - age_bonus),
          load.submittedAt};
    };
    // Match the ranked batch to this tick's existing adaptive apply-count
    // limit. The time budget can still stop application early and requeue the
    // remainder, while budget-eligible ticks can drain beyond a fixed batch of
    // four without rescanning the whole queue after every applied slice.
    const auto &chunks = world.BlockWorld.GetChunkManager();
    const auto can_apply = [&](const AsyncChunkLoadResult &load)
    {
      if (!terrain_limit || chunks.GetResidentTerrainColumnCount() < *terrain_limit)
        return true;
      const glm::ivec3 ground(load.coord.x, 0, load.coord.z);
      if ((entry_reserve && entry_reserve->Contains(ground)) || chunks.HasResidentTerrainColumn(ground))
        return true;
      const auto pending = PendingAsyncColumnLoadSlices.find(ground);
      // Obsolete results can still release their credit at saturation.
      return pending == PendingAsyncColumnLoadSlices.end() ||
             load.demandId != pending->second.demand_id ||
             load.cancellation != pending->second.cancellation ||
             !load.token.IsValidFor(ground, world.Streaming
                 ? world.Streaming->GetChunkGenTokens().Current(ground).sequence
                 : load.token.sequence);
    };
    const std::size_t residents = chunks.GetResidentTerrainColumnCount();
    // Each disk result can install at most one new horizontal terrain column.
    // Limit a batch that can cross the threshold. Once full, filter on the
    // actual resident key so other slices of an admitted column still progress.
    const std::size_t max_ranked_loads = terrain_limit && residents < *terrain_limit
        ? std::min(max_slice_applies, *terrain_limit - residents)
        : max_slice_applies;
    const auto field_input_required = [&](const AsyncChunkLoadResult &load)
    {
      const glm::ivec3 column(load.coord.x, 0, load.coord.z);
      const auto pending = PendingAsyncColumnLoadSlices.find(column);
      return pending != PendingAsyncColumnLoadSlices.end() &&
             load.cancellation &&
             !load.cancellation->load(std::memory_order_acquire) &&
             load.demandId == pending->second.demand_id &&
             load.cancellation == pending->second.cancellation &&
             world.MeshService &&
             world.MeshService->GetCache().NeedsPhysicalFieldInputColumn(
                 column);
    };
    const bool prefer_field_input =
        PreferFieldInputLoadNext_ && world.MeshService &&
        world.MeshService->GetCache().GetGeometryAwaitingLightCount() != 0;
    try
    {
      completed_loads = AsyncChunkIo->DrainConsumerLoadsUpTo(
          max_ranked_loads, result_rank, field_input_required, prefer_field_input,
          &metrics.ready_loads_before_n, &metrics.result_selection_mutex_wait_ms,
          &metrics.result_selection_mutex_held_ms, can_apply);
    }
    catch (const std::bad_alloc &)
    {
      // Ranking leaves the entire batch queued on refusal. Try on a later tick.
    }
    AsyncChunkIo->ObserveReturnedStorage(AsyncIoJobKind::Load, {&completed_loads, nullptr, nullptr});
    metrics.result_selection_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - result_selection_time)
            .count();
    metrics.selected_loads_n = completed_loads.size();
    const auto result_apply_started = std::chrono::steady_clock::now();
    std::size_t next_load = 0;
    std::size_t return_from = 0;
    bool pending_slice_marked = false;
    try
    {
      while (next_load < completed_loads.size() &&
             applied_slices < max_slice_applies)
      {
        if (apply_budget_expired())
        {
          break;
        }
        AsyncChunkLoadResult &load = completed_loads[next_load++];
        return_from = next_load - 1;
        pending_slice_marked = false;
        ++applied_slices;
        const glm::ivec3 ground(load.coord.x, 0, load.coord.z);
        auto pending_it = PendingAsyncColumnLoadSlices.find(ground);
        if (pending_it == PendingAsyncColumnLoadSlices.end())
        {
          if (load.cancellation &&
              load.cancellation->load(std::memory_order_acquire))
          {
            TraceChunkResidency("disk_result_cancelled", load.coord, ground,
                                load.demandId,
                                &world.BlockWorld.GetChunkManager());
            ++metrics.cancelled_discard_n;
          }
          return_from = next_load;
          if (apply_budget_expired())
          {
            break;
          }
          continue;
        }

        PendingAsyncColumnLoadState &state = pending_it->second;
        const bool same_demand = load.demandId == state.demand_id &&
                                 load.cancellation == state.cancellation;
        const bool result_cancelled =
            !load.cancellation ||
            load.cancellation->load(std::memory_order_acquire);
        if (!same_demand || result_cancelled)
        {
          TraceChunkResidency(result_cancelled ? "disk_result_cancelled"
                                               : "disk_result_stale",
                              load.coord, ground, load.demandId,
                              &world.BlockWorld.GetChunkManager());
          LogWorldColumnSource(
              "disk", "stale_result", ground,
              "demand_id=" + std::to_string(load.demandId) +
                  " active_demand_id=" + std::to_string(state.demand_id) +
                  " same_owner=" + (same_demand ? "1" : "0") +
                  " cancelled=" + (result_cancelled ? "1" : "0"));
          return_from = next_load;
          continue;
        }
        if (state.remaining_results == 0)
        {
          return_from = next_load;
          continue; // This completed owner is waiting for restore/finalization.
        }
        if (!state.consumed_slices.insert(load.coord).second)
        {
          TraceChunkResidency("disk_result_duplicate", load.coord, ground,
                              load.demandId, &world.BlockWorld.GetChunkManager());
          return_from = next_load;
          continue;
        }
        pending_slice_marked = true;
        if (trace_async_io && prefer_field_input && applied_slices == 1 &&
            field_input_required(load))
          LogWorldColumnSource("disk", "field_input_promoted", ground,
                               "slice_y=" + std::to_string(load.coord.y) +
                                   " demand_id=" + std::to_string(load.demandId));
        if (trace_async_io)
        {
          ++state.timing_slice_count;
          state.format_detect_ms += load.formatDetectMs;
          if (load.workerStartedAt != std::chrono::steady_clock::time_point{} &&
              load.submittedAt != std::chrono::steady_clock::time_point{})
          {
            const double worker_queue_ms =
                std::chrono::duration<double, std::milli>(load.workerStartedAt -
                                                          load.submittedAt)
                    .count();
            state.worker_queue_ms += worker_queue_ms;
            state.worker_queue_max_ms =
                std::max(state.worker_queue_max_ms, worker_queue_ms);
          }
          state.file_open_ms += load.fileOpenMs;
          state.file_read_ms += load.fileReadMs;
          state.file_read_max_ms =
              std::max(state.file_read_max_ms, load.fileReadMs);
          state.deserialize_ms += load.deserializeMs;
          state.deserialize_max_ms =
              std::max(state.deserialize_max_ms, load.deserializeMs);
          if (load.workerFinishedAt != std::chrono::steady_clock::time_point{})
          {
            const double result_wait_ms =
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - load.workerFinishedAt)
                    .count();
            state.result_wait_ms += result_wait_ms;
            state.result_wait_max_ms =
                std::max(state.result_wait_max_ms, result_wait_ms);
          }
        }
        // The requested format is already carried with a successful worker
        // result. Re-check the filesystem only after a read failure, where the
        // file may have disappeared between request and open.
        ChunkDiskFormat disk_format = load.format;
        if (!load.success && load.format != ChunkDiskFormat::Absent)
        {
          const auto probe_started =
              trace_async_io ? std::chrono::steady_clock::now()
                             : std::chrono::steady_clock::time_point{};
          disk_format =
              ChunkStorage->DetectFormatOnDisk(WorldFolderPath, load.coord);
          if (trace_async_io)
          {
            const double probe_ms =
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - probe_started)
                    .count();
            state.disk_probe_ms += probe_ms;
            state.disk_probe_max_ms = std::max(state.disk_probe_max_ms, probe_ms);
          }
        }
        const uint64_t current_sequence =
            world.Streaming
                ? world.Streaming->GetChunkGenTokens().Current(ground).sequence
                : load.token.sequence;
        const bool token_valid = load.token.IsValidFor(ground, current_sequence);
        if (token_valid && load.columnLight && !result_cancelled)
          for (const auto &receipt : *load.columnLight)
            state.has_persisted_light =
                PendingSectionLightRestores.Offer(receipt, load.token.sequence) ||
                state.has_persisted_light;

        const auto world_apply_started = std::chrono::steady_clock::now();
        const auto owned_air_before =
            state.installed_terrain.GetAirInstallCount();
        bool chunk_input_changed = false;
        const auto apply_started_at =
            trace_async_io ? std::chrono::steady_clock::now()
                           : std::chrono::steady_clock::time_point{};
        const auto known_io_context=[&](bool input_supported)
        {
          if(!input_supported||!world.BlockRegistry||world.Persistence.get()!=this||!world.Streaming||!world.Streaming->GetStreamer())return false;
          const auto *streamer=world.Streaming->GetStreamer();
          const auto ingress=streamer->GetTerrainIngressSource();
          const auto source=ReadTerrainReadAdmissionSource(world);
          return ingress.Complete()&&ingress.manager==&world.BlockWorld.GetChunkManager()&&ingress.owner==streamer&&
            IsTerrainReadAdmissionSourceBound(world,source)&&load.token.IsValidFor(ground,state.token.sequence)&&
            AsyncChunkIo->IsTerrainLoadResultBound(load,*this,*ChunkStorage,*world.BlockRegistry);
        };
        if (!token_valid)
        {
          state.had_invalid_token = true;
        }
        else if (load.success && world.BlockRegistry && load.decodedBuffer)
        {
          if(world.Streaming&&world.Streaming->GetStreamer())world.Streaming->GetStreamer()->RecordTerrainIngress(TerrainColumnRectangle{ground.x,ground.x,ground.z,ground.z}); // Actual decoded IO ingress preinstall source.
          {
            const auto frame=load.decodedBuffer->ReadDecodedTerrainWriteSource(load.coord);
            const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
                known_io_context(load.decodedBuffer->IsDecodedTerrainWriteSourceCurrent(frame))?
                  TerrainCreationProducerKind::Io:TerrainCreationProducerKind::Unsupported,uint64_t{1});
            chunk_input_changed = ApplyTerrainSliceLoad(
              world.BlockWorld, load.coord, load.decodedBuffer.get(), nullptr,
              load.token, current_sequence, result_cancelled,
              &state.installed_terrain);
          }
          if (!chunk_input_changed)
            state.had_disk_read_failure = true;
          else if (load.decodedBuffer->HasChunkLightData())
            state.had_disk_light = true;
        }
        else if (disk_format == ChunkDiskFormat::Absent)
        {
          // Revalidate exact absence now, not just the worker's old observation.
          const auto air = ChunkStorage->ReadKnownAbsentTerrainSlice(
              WorldFolderPath, load.coord);
          if(air&&world.Streaming&&world.Streaming->GetStreamer())world.Streaming->GetStreamer()->RecordTerrainIngress(TerrainColumnRectangle{ground.x,ground.x,ground.z,ground.z}); // Actual absent IO ingress preinstall source.
          {
            const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
                known_io_context(bool(air))?TerrainCreationProducerKind::Io:TerrainCreationProducerKind::Unsupported,uint64_t{1});
            chunk_input_changed =
              air &&
              ApplyTerrainSliceLoad(world.BlockWorld, load.coord, nullptr, &*air,
                                    load.token, current_sequence,
                                    result_cancelled, &state.installed_terrain);
          }
          if (!chunk_input_changed)
            state.had_disk_read_failure = true;
        }
        else
        {
          state.had_disk_read_failure = true;
        }
        const bool installed_air =
            state.installed_terrain.GetAirInstallCount() > owned_air_before;
        if (chunk_input_changed && load.success && load.decodedBuffer)
          AsyncChunkIo->NoteTerrainStorageConsumed(AsyncIoJobKind::Load, load.demandId, load.coord);
        if (state.had_disk_read_failure || state.had_invalid_token)
          world.BlockWorld.GetChunkManager().MarkTerrainColumnReadUnresolved(
              ground);
        if (load.injectedInvalidFrame && token_valid && load.success &&
            load.decodedBuffer &&
            !load.decodedBuffer->HasDecodedTerrainFrame(load.coord) &&
            !chunk_input_changed)
        {
          TraceChunkResidency("disk_read_frame_rejected", load.coord, ground,
                              state.demand_id,
                              &world.BlockWorld.GetChunkManager());
          if (ReadFailureProbe.CheckSaveOnce())
            ObserveReadFailureSaveProbe(world, ground, state.demand_id);
        }
        if (installed_air)
          TraceChunkResidency("disk_air_owned", load.coord, ground,
                              state.demand_id,
                              &world.BlockWorld.GetChunkManager());
        if (chunk_input_changed && TraceChunkResidencyEnabled(load.coord))
        {
          auto &manager = world.BlockWorld.GetChunkManager();
          TraceChunkResidency("disk_slice_read_valid", load.coord, ground,
                              state.demand_id, &manager);
          if (const auto *chunk = manager.GetChunk(load.coord))
            TraceChunkResidency("disk_geometry_owner", load.coord, ground,
                                chunk->GetIncarnation(), &manager);
          else if (const auto field = manager.GetSectionLightField(load.coord))
            TraceChunkResidency("disk_air_owner", load.coord, ground,
                                field->GetIncarnation(), &manager);
          if (ReadFailureEditCell &&
              UChunkManager::WorldToChunk(*ReadFailureEditCell) == load.coord)
            TraceChunkResidency("disk_read_edit_current", load.coord,
                                *ReadFailureEditCell,
                                manager.GetBlock(*ReadFailureEditCell), &manager);
        }
        if (chunk_input_changed && world.MeshService)
        {
          // Query caches must observe each installed slice, even while the
          // remaining column results postpone all finalize/visual dirty work.
          world.MeshService->InvalidateFluidSurfaceForColumn(ground, true);
          // Disk slices are applied incrementally, before column finalization.
          // Invalidate dependent drawable meshes at each successful slice so
          // neighbors cannot keep a mesh captured against the old halo while
          // the rest of this column is still loading.
          world.MeshService->QueueMeshDependencyInvalidationsForChunk(
              world.BlockWorld, load.coord, "disk_slice_apply");
        }
        metrics.world_apply_ms +=
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - world_apply_started)
                .count();
        if (trace_async_io)
        {
          const double apply_ms =
              std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now() - apply_started_at)
                  .count();
          state.apply_ms += apply_ms;
          state.apply_max_ms = std::max(state.apply_max_ms, apply_ms);
          const double deserialize_apply_ms = load.deserializeMs + apply_ms;
          state.deserialize_apply_ms += deserialize_apply_ms;
          state.deserialize_apply_max_ms =
              std::max(state.deserialize_apply_max_ms, deserialize_apply_ms);
        }

        --state.remaining_results;
        pending_slice_marked = false;
        return_from = next_load;
        const bool staged_result =
            AirCancellationProbe.Enabled() && installed_air &&
            std::any_of(completed_loads.begin() + next_load,
                        completed_loads.end(),
                        [&](const auto &ready)
                        {
                          return ready.demandId == state.demand_id &&
                                 ready.cancellation == state.cancellation;
                        });
        if (AirCancellationProbe.Enabled() &&
            AirCancellationProbe.TryCancel(
                ground, installed_air,
                world.BlockWorld.GetChunkManager().HasResidentGeometryColumn(
                    ground),
                state.remaining_results, staged_result))
        {
          TraceChunkResidency("disk_air_probe_cancel", ground, ground,
                              state.demand_id,
                              &world.BlockWorld.GetChunkManager());
          // Actual cancellation invalidates the request and removes only its
          // exact AIR installs. A fresh request uses the normal disk IO path.
          CancelAsyncTerrainColumnLoad(world, ground);
          if (world.Streaming)
            world.Streaming->GetChunkGenTokens().Bump(ground);
          RequestAsyncTerrainColumnLoad(world, ground,
                                        NextWorldColumnRequestId());
          continue; // state/pending_it were erased by cancellation
        }
        if (state.remaining_results > 0)
        {
          if (apply_budget_expired())
          {
            break;
          }
          continue;
        }

        // A query during incremental installation may have cached false.
        // Recheck actual terrain while the optional light tickets rotate.
        if (!state.had_disk_read_failure && !state.had_invalid_token &&
            world.Streaming && world.Streaming->GetStreamer())
          world.Streaming->GetStreamer()->InvalidateTerrainSliceEvidence(ground);

        // Keep the sole demand/install owner for one fair optional-cache round.
        // A cache miss still takes ordinary recovery,never grants readiness.
        static_assert(SectionLightRestoreQueue::MaxCount <= UINT16_MAX);
        if (trace_async_io)
          state.slices_completed_at = std::chrono::steady_clock::now();
        state.restore_visits_remaining = static_cast<uint16_t>(
            state.has_persisted_light && !state.had_disk_read_failure &&
                    !state.had_invalid_token
                ? PendingSectionLightRestores.Size()
                : 0);

        if (apply_budget_expired())
        {
          break;
        }
      }
      metrics.processed_loads_n = next_load;
      metrics.applied_slices_n = applied_slices;
      metrics.requeued_loads_n = completed_loads.size() - next_load;
      metrics.result_processing_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - result_apply_started)
              .count();
      if (applied_slices > 0)
        PreferFieldInputLoadNext_ = !PreferFieldInputLoadNext_;
      if (next_load < completed_loads.size())
      {
        const auto requeue_started = std::chrono::steady_clock::now();
        std::size_t deferred_end = next_load;
        for (std::size_t i = next_load; i < completed_loads.size(); ++i)
        {
          const auto &load = completed_loads[i];
          if (load.cancellation &&
              load.cancellation->load(std::memory_order_acquire))
          {
            TraceChunkResidency("disk_result_cancelled", load.coord,
                                {load.coord.x, 0, load.coord.z}, load.demandId,
                                &world.BlockWorld.GetChunkManager());
            ++metrics.cancelled_discard_n;
            continue;
          }
          // Keep the live suffix in order using the selected result backing.
          if (i != deferred_end)
            std::swap(completed_loads[deferred_end], completed_loads[i]);
          ++deferred_end;
        }
        metrics.requeued_loads_n = deferred_end - next_load;
        AsyncChunkIo->RequeueLoads(completed_loads.data() + next_load, metrics.requeued_loads_n,
                                   &metrics.result_requeue_mutex_wait_ms,
                                   &metrics.result_requeue_mutex_held_ms);
        metrics.result_requeue_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - requeue_started)
                .count();
      }

    }
    catch (...)
    {
      if (pending_slice_marked)
      {
        const auto &failed = completed_loads[return_from];
        const auto pending = PendingAsyncColumnLoadSlices.find({failed.coord.x, 0, failed.coord.z});
        if (pending != PendingAsyncColumnLoadSlices.end() &&
            pending->second.demand_id == failed.demandId &&
            pending->second.cancellation == failed.cancellation)
          pending->second.consumed_slices.erase(failed.coord);
      }
      // Physical read credits cover the borrowed batch and the existing ring.
      // Keep the exact decoded data, tokens and cancellation owners for retry.
      if (return_from < completed_loads.size())
        AsyncChunkIo->RequeueLoads(completed_loads.data() + return_from,
                                  completed_loads.size() - return_from);
      throw;
    }

    // Applied and discarded results release credits before the next wave.
    // Deferred plans remain in their original column owners while full.
    completed_loads.clear();

    // One existing bounded restore pass, not one sweep per completed column.
    const std::size_t restore_visits = DrainPendingSectionLightRestores(world);
    light_restores_drained = true;
    std::array<glm::ivec3, kMaxPendingTerrainColumnLoads> ready_columns{};
    std::size_t ready_count = 0;
    for (auto &[ground, pending] : PendingAsyncColumnLoadSlices)
    {
      if (pending.remaining_results != 0)
        continue;
      // Cancellation/replacement can remove tickets before their turn. An
      // empty optional queue must never retain a completed IO owner forever.
      pending.restore_visits_remaining = static_cast<uint16_t>(
          std::min<std::size_t>(pending.restore_visits_remaining,
              PendingSectionLightRestores.Size() + restore_visits));
      pending.restore_visits_remaining -= static_cast<uint16_t>(
          std::min<std::size_t>(pending.restore_visits_remaining, restore_visits));
      if (trace_async_io && pending.restore_visits_remaining == 0 &&
          pending.restore_round_completed_at == std::chrono::steady_clock::time_point{})
        pending.restore_round_completed_at = std::chrono::steady_clock::now();
      if (pending.restore_visits_remaining == 0 && ready_count < ready_columns.size())
        ready_columns[ready_count++] = ground;
    }
    // New completions cannot repeatedly overtake an older retained owner.
    std::sort(ready_columns.begin(), ready_columns.begin() + ready_count,
              [&](glm::ivec3 a, glm::ivec3 b)
              {
                const auto ta = PendingAsyncColumnLoadSlices.at(a).requested_at;
                const auto tb = PendingAsyncColumnLoadSlices.at(b).requested_at;
                return std::tie(ta, a.x, a.z) < std::tie(tb, b.x, b.z);
              });
    std::size_t finalized = 0;
    for (std::size_t n = 0; n < ready_count && finalized < max_slice_applies; ++n)
    {
      const bool expired = (applied_slices > 0 || finalized > 0) &&
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - apply_started).count() >=
              effective_apply_budget_ms;
      if (expired)
      {
        metrics.apply_time_budget_hit = true;
        break;
      }
      const auto ground = ready_columns[n];
      const auto pending = PendingAsyncColumnLoadSlices.find(ground);
      if (pending == PendingAsyncColumnLoadSlices.end() || pending->second.remaining_results != 0)
        continue;
      const auto finalize_started = std::chrono::steady_clock::now();
      // A refused handoff leaves the actual map owner available for retry.
      FinalizeAsyncTerrainColumnLoad(world, ground, pending->second);
      if (pending->second.remaining_results == 0)
        PendingAsyncColumnLoadSlices.erase(ground);
      ++finalized;
      const double finalize_ms = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - finalize_started).count();
      metrics.column_finalize_ms += finalize_ms;
      metrics.result_processing_ms += finalize_ms;
    }
    // Includes retry rows just prepared above, as in the original handoff.
    PumpTerrainColumnReads(world);
  }

  // Switching to synchronous reads does not cancel already submitted writes.
  // Consume their ACKs even when no new asynchronous work is being admitted.
  if (AsyncChunkIo)
  {
    const auto save_drain_started = std::chrono::steady_clock::now();
    const auto drain_saves = [&] {
      auto results = AsyncChunkIo->DrainSaves();
      AsyncChunkIo->ObserveReturnedStorage(AsyncIoJobKind::Save, {&completed_loads, &results, nullptr});
      return results;
    };
    for (AsyncChunkSaveRequest &save : drain_saves())
    {
      const bool cleanup = save.IsCleanup();
      if (!cleanup)
      {
        ++metrics.saves_processed_n;
      }
      // A successful old-folder job still changed that folder's disk index.
      // This is independent of permission to ACK/retire current-world data.
      if (save.success && !cleanup)
        ChunkStorage->RecordChunkSliceSaved(save.worldFolder, save.coord);
      auto pending_it = PendingAsyncColumnSaveSlices.find(save.groundCoord);
      if (save.worldFolder != WorldFolderPath ||
          pending_it == PendingAsyncColumnSaveSlices.end() ||
          !pending_it->second.Consume(save))
        continue; // Late, duplicate or foreign ACK cannot complete this save.

      if (save.success)
        AsyncChunkIo->NoteTerrainStorageConsumed(TerrainSaveJobKind(save.operation), save.saveBatchId, save.coord);

      if (pending_it->second.Complete())
      {
        // Every slice is on disk: retire the column commit record. A record
        // that cannot be removed keeps the save unacknowledged for a retry.
        std::error_code commit_error;
        const bool committed = pending_it->second.Succeeded() &&
            (!pending_it->second.WritesSlices() ||
             ChunkStorage->CompleteColumnCommit(save.worldFolder, save.groundCoord, &commit_error));
        if (commit_error)
          LogWorldColumnSave("commit_record_retire_failed", save.groundCoord,
                             "error=" + commit_error.message(), true);
        if (auto receipt = UnloadSaveReceipts.find(save.groundCoord);
            receipt != UnloadSaveReceipts.end() && receipt->second.batch == save.saveBatchId)
        {
          receipt->second.complete = true;
          receipt->second.success = committed;
          TraceSaveDifferences("stamp_at_ack", world.BlockWorld.GetChunkManager(),
                               save.groundCoord, receipt->second.stamp, save.saveBatchId);
          if (receipt->second.success && world.Streaming && world.Streaming->GetStreamer())
            world.Streaming->GetStreamer()->NoteUnloadSaveCompleted(save.groundCoord);
          TraceChunkResidency(receipt->second.success ? "unload_save_ack" : "unload_save_failed",
                              save.groundCoord, save.groundCoord, save.saveBatchId,
                              &world.BlockWorld.GetChunkManager());
          receipt->second.retryAfter = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        }
        PendingAsyncColumnSaveSlices.erase(pending_it);
        ChunkStorage->ClearColumnSavePending(save.groundCoord);
      }
      if (save.success && !IsWorldColumnSaveTraceEnabled())
        continue;
      const char *outcome;
      std::string details;
      if (cleanup)
      {
        outcome = save.operation == AsyncSaveOperation::LightReceipts
                      ? (save.success ? "light_receipts_written"
                                      : "light_receipts_failed")
                      : (save.success ? "stale_cleanup_done"
                                      : "stale_cleanup_failed");
        details = std::string("operation=") + AsyncSaveOperationName(save.operation) +
                  " slices=" + std::to_string(save.cleanupSliceCount) +
                  " duration_ms=" + std::to_string(save.cleanupMs);
      }
      else
      {
        outcome = save.success ? "slice_written" : "slice_failed";
        details = "file=" + ChunkStorage->ChunkFilePath(save.worldFolder, save.coord, save.format);
      }
      if (!save.error.empty())
      {
        details += " error=" + save.error;
      }
      details +=
          " pending_columns=" +
          std::to_string(PendingAsyncColumnSaveSlices.size()) +
          " io_jobs=" + std::to_string(AsyncChunkIo->GetPendingJobCount()) +
          " io_active=" + std::to_string(AsyncChunkIo->GetActiveJobCount()) +
          " io_load_jobs=" +
          std::to_string(AsyncChunkIo->GetLoadPendingJobCount()) +
          " io_background_jobs=" +
          std::to_string(AsyncChunkIo->GetBackgroundPendingJobCount());
      LogWorldColumnSave(outcome, save.coord, details, !save.success);
    }
    metrics.save_drain_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - save_drain_started)
            .count();
  }
  if (!light_restores_drained)
    DrainPendingSectionLightRestores(world);
  if (ReadFailureRecoverySaveDemand && ReadFailureEditCell &&
      intent == ChunkIoDrainIntent::Ordinary)
  {
    // Flight-sim disables autosave. Keep the recovered demand until the
    // real write path admits it so an occupied budget cannot hide the check.
    auto ground = UChunkManager::WorldToChunk(*ReadFailureEditCell);
    ground.y = 0;
    if (RequestAsyncTerrainColumnSave(world, ground))
    {
      TraceChunkResidency("disk_read_recovery_save_queued", ground, ground,
                          *ReadFailureRecoverySaveDemand, &world.BlockWorld.GetChunkManager());
      ReadFailureRecoverySaveRequested = true;
      ReadFailureRecoverySaveDemand.reset();
    }
  }
  const auto light_flags_save_started = std::chrono::steady_clock::now();
  if (intent == ChunkIoDrainIntent::Ordinary)
    SaveColumnLightFlagsIfDirty(&metrics.light_flags_snapshot_ms,
                                &metrics.light_flags_enqueue_ms,
                                &metrics.light_flags_complete_columns_n,
                                &metrics.light_flags_saved_revision);
  metrics.light_flags_save_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - light_flags_save_started)
          .count();
  const auto queue_snapshot_started = std::chrono::steady_clock::now();
  if (AsyncChunkIo)
  {
    const JobThreadPoolSnapshot load = AsyncChunkIo->GetLoadPoolSnapshot();
    const JobThreadPoolSnapshot background =
        AsyncChunkIo->GetBackgroundPoolSnapshot();
    metrics.load_pending_jobs_n = load.pending;
    metrics.load_active_jobs_n = load.active;
    metrics.load_workers_n = load.workers;
    metrics.background_pending_jobs_n = background.pending;
    metrics.background_active_jobs_n = background.active;
    metrics.background_workers_n = background.workers;
    metrics.load_result_queue_depth_n = AsyncChunkIo->GetLoadResultQueueDepth();
    metrics.save_result_queue_depth_n = AsyncChunkIo->GetSaveResultQueueDepth();
    const AsyncChunkLoadQueuePushMetrics push_metrics =
        AsyncChunkIo->TakeLoadResultPushMetrics();
    metrics.load_result_push_mutex_wait_ms = push_metrics.mutex_wait_ms;
    metrics.load_result_push_mutex_held_ms = push_metrics.mutex_held_ms;
    metrics.load_result_push_mutex_wait_max_ms = push_metrics.mutex_wait_max_ms;
    metrics.load_result_push_mutex_held_max_ms = push_metrics.mutex_held_max_ms;
    metrics.load_result_push_n = push_metrics.push_count;
  }
  metrics.queue_snapshot_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - queue_snapshot_started)
          .count();
  metrics.tick_wall_ms = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - tick_started)
                             .count();
  const double attributed_ms =
      metrics.light_flags_result_drain_ms + metrics.discard_cancelled_ms +
      metrics.result_selection_ms + metrics.result_processing_ms +
      metrics.result_requeue_ms + metrics.save_drain_ms +
      metrics.light_flags_save_ms + metrics.queue_snapshot_ms;
  metrics.unattributed_ms =
      (std::max)(0.0, metrics.tick_wall_ms - attributed_ms);
  return metrics;
}

bool UWorldPersistence::IsAsyncChunkIoQuiescent(ChunkIoDrainIntent intent) const
{
  if (!PendingAsyncColumnLoadSlices.empty() ||
      !PendingAsyncColumnSaveSlices.empty() ||
      LightFlagStore.IsSaveInFlight() ||
      (intent == ChunkIoDrainIntent::Ordinary &&
       !WorldFolderPath.empty() && LightFlagStore.IsDirty()))
  {
    return false;
  }
  if (!AsyncChunkIo)
  {
    return true;
  }
  return !AsyncChunkIo->HasOutstandingJobs() &&
         AsyncChunkIo->CompletedLoadsEmpty() &&
         AsyncChunkIo->CompletedSavesEmpty() &&
         AsyncChunkIo->CompletedColumnLightFlagsSavesEmpty();
}

void UWorldPersistence::TraceAsyncChunkIoShutdownState() const
{
  if (!IsWorldColumnSourceTraceEnabled())
  {
    return;
  }
  const std::string message =
      "outcome=shutdown_state pending_save_columns=" +
      std::to_string(PendingAsyncColumnSaveSlices.size()) +
      " pending_disk_columns=" +
      std::to_string(PendingAsyncColumnLoadSlices.size()) + " io_jobs=" +
      std::to_string(AsyncChunkIo ? AsyncChunkIo->GetPendingJobCount() : 0) +
      " io_active=" +
      std::to_string(AsyncChunkIo ? AsyncChunkIo->GetActiveJobCount() : 0) +
      " ready_saves=" +
      std::to_string(AsyncChunkIo ? AsyncChunkIo->GetSaveResultQueueDepth()
                                  : 0) +
      " ready_loads=" +
      std::to_string(AsyncChunkIo ? AsyncChunkIo->GetLoadResultQueueDepth()
                                  : 0) +
      " light_flags_in_flight=" +
      std::to_string(LightFlagStore.IsSaveInFlight() ? 1 : 0) +
      " light_flags_dirty=" + std::to_string(LightFlagStore.IsDirty() ? 1 : 0);
  CubatariumLogInfo("WorldColumnSave", message);
}

bool UWorldPersistence::TickDrainAsyncChunkIo(UWorld &world, int max_iterations,
                                               ChunkIoDrainIntent intent)
{
  const int iterations = std::max(1, max_iterations);
  for (int i = 0; i < iterations; ++i)
  {
    TickAsyncChunkIo(world, 0, 0.0, std::nullopt, nullptr, intent);
  }
  // Only TickAsyncChunkIo may consume results: even a late old-folder ACK
  // must update its disk index, while current batches retain exact ownership.
  return IsAsyncChunkIoQuiescent(intent);
}

bool UWorldPersistence::TickDrainAsyncChunkIoBounded(
    UWorld &world, std::size_t max_slice_applies, double max_apply_ms,
    ChunkIoDrainIntent intent)
{
  TickAsyncChunkIo(world, max_slice_applies, max_apply_ms, std::nullopt,
                   nullptr, intent);
  return IsAsyncChunkIoQuiescent(intent);
}

void UWorldPersistence::RecordPersistedColumnSave(
    glm::ivec3 ground_coord, const std::string &folder, int min_y, int max_y,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog,
    TerrainColumnSaveStamp stamp, bool durable)
{
  ground_coord.y = 0;
  if (folder.empty() || !catalog || max_y < min_y)
    return;
  auto &rec = PersistedColumnSaveReceipts[ground_coord];
  rec.stamp = std::move(stamp);
  rec.catalog = catalog;
  rec.folder = folder;
  rec.minY = min_y;
  rec.maxY = max_y;
  rec.durable = durable;
  IncompleteUnloadRetryAfter.erase(ground_coord);
}

bool UWorldPersistence::HasCurrentPersistedColumnSave(
    const UWorld &world, glm::ivec3 ground_coord, const std::string &folder,
    int min_y, int max_y,
    const std::shared_ptr<const BlockDefinitionCatalog> &catalog,
    bool require_durable, TerrainColumnSaveStamp *out_stamp,
    bool *out_durable) const
{
  ground_coord.y = 0;
  if (folder.empty() || !catalog || !ChunkStorage)
    return false;
  const auto it = PersistedColumnSaveReceipts.find(ground_coord);
  if (it == PersistedColumnSaveReceipts.end())
    return false;
  const auto &rec = it->second;
  if (rec.folder != folder || rec.minY != min_y || rec.maxY != max_y ||
      rec.catalog != catalog || (require_durable && !rec.durable))
    return false;
  const auto &manager = world.BlockWorld.GetChunkManager();
  if (manager.HasUnresolvedTerrainColumnRead(ground_coord) ||
      ChunkStorage->IsColumnSavePending(ground_coord) ||
      ChunkStorage->HasPendingColumnCommit(folder, ground_coord))
    return false;
  if (!rec.stamp.Covers(ground_coord, min_y, max_y) ||
      !rec.stamp.Matches(manager))
    return false;
  const int highest_data =
      GetHighestTerrainSliceForSave(world.BlockWorld, ground_coord, max_y, min_y);
  if (highest_data == kNoTerrainChunkSlice ||
      ChunkStorage->GetHighestChunkSliceOnDisk(folder, ground_coord) <
          highest_data)
    return false;
  if (out_stamp)
    *out_stamp = rec.stamp;
  if (out_durable)
    *out_durable = rec.durable;
  return true;
}

void UWorldPersistence::ClearPersistedColumnSave(glm::ivec3 ground_coord)
{
  ground_coord.y = 0;
  PersistedColumnSaveReceipts.erase(ground_coord);
}

void UWorldPersistence::ClearAllPersistedColumnSaves()
{
  PersistedColumnSaveReceipts.clear();
  IncompleteUnloadRetryAfter.clear();
}

void UWorldPersistence::FlushAsyncChunkIo(UWorld &world)
{
  if (AsyncChunkIo)
  {
    constexpr int kMaxDrainIterations = 4096;
    for (int i = 0; i < kMaxDrainIterations; ++i)
    {
      if (TickDrainAsyncChunkIo(world, 1))
      {
        AsyncChunkIo->WaitIdle();
        if (IsAsyncChunkIoQuiescent())
        {
          break;
        }
      }
    }
  }
  if (!FlushColumnLightFlagsForWorldSwitch())
  {
    const std::string message =
        "outcome=light_flags_flush_timeout folder=" + WorldFolderPath +
        " revision=" + std::to_string(LightFlagStore.GetRevision());
    CubatariumLogInfo("WorldColumnSave", message);
  }
}

void UWorldPersistence::AbortAsyncChunkIo(UWorld &world)
{
  (void)AbortAsyncChunkIoFor(world, std::chrono::milliseconds(200));
}

bool UWorldPersistence::TryRetireTerrainWritesForWorldReplace(UWorld &world)
{
  // Poll without blocking the main thread. The runner retries this phase.
  (void)AbortAsyncChunkIoFor(world, std::chrono::milliseconds(0));
  if (!PendingAsyncColumnSaveSlices.empty())
    return false;

  // Completed receipts can only authorize eviction of the old resident
  // terrain. Reloading the same folder skips SetWorldFolderPath's cleanup.
  UnloadSaveReceipts.clear();
  PersistedColumnSaveReceipts.clear();
  IncompleteUnloadRetryAfter.clear();
  return true;
}

bool UWorldPersistence::AbortAsyncChunkIoFor(
    UWorld &world, const std::chrono::milliseconds timeout, ChunkIoDrainIntent intent)
{
  if(world.Persistence.get()==this&&world.Streaming)world.Streaming->NoteTerrainLifecycleTransition();
  NoteTerrainIoWorld(world);
  PendingSectionLightRestores.Clear();
  const auto abort_started = std::chrono::steady_clock::now();
  bool cancelled_loads = false;
  for (auto &entry : PendingAsyncColumnLoadSlices)
  {
    auto &state = entry.second;
    if (state.cancellation)
    {
      state.cancellation->store(true, std::memory_order_release);
      cancelled_loads = true;
    }
    const auto retired_air = RetireCancelledAirLoad(world, entry.first, state);
    const double elapsed_ms =
        state.requested_at == std::chrono::steady_clock::time_point{}
            ? 0.0
            : std::chrono::duration<double, std::milli>(abort_started -
                                                        state.requested_at)
                  .count();
    LogWorldColumnSource("disk", "cancelled_abort", entry.first,
                         "demand_id=" + std::to_string(state.demand_id) +
                             " reason=abort_async_io remaining_slices=" +
                             std::to_string(state.remaining_results) +
                             " retired_air=" + std::to_string(retired_air) +
                             " elapsed_ms=" + std::to_string(elapsed_ms));
  }
  if (cancelled_loads && AsyncChunkIo)
  {
    AsyncChunkIo->NoteLoadCancellation();
    (void)AsyncChunkIo->DiscardCancelledLoads();
  }
  PendingAsyncColumnLoadSlices.clear();
  if (!AsyncChunkIo)
  {
    return true;
  }
  // Cancelling a terrain read never cancels an immutable save. Dropping
  // queued save jobs/results loses their completion owners and can let a
  // newer synchronous save race an older active writer to the same files.
  (void)AsyncChunkIo->DiscardCancelledLoads();
  if (timeout.count() > 0)
    (void)AsyncChunkIo->WaitIdleFor(timeout);
  TickAsyncChunkIo(world, 0, 0.0, std::nullopt, nullptr, intent);
  return IsAsyncChunkIoQuiescent(intent);
}

std::optional<int> UWorldPersistence::TerrainReadOrder::TakeNext()
{
  if (std::exchange(focus_pending, false))
    return focus;
  if (std::exchange(sea_pending, false))
    return sea;
  while (below >= min_cy || above <= max_cy)
  {
    // Lower Y wins the tie, matching the original focus-outwards order.
    const bool take_below = below >= min_cy &&
        (above > max_cy || int64_t(focus) - below <= int64_t(above) - focus);
    const int cy = take_below ? below-- : above++;
    if (!sea || cy != *sea)
      return cy;
  }
  return std::nullopt;
}

void UWorldPersistence::BeginTerrainColumnRead(UWorld &world, glm::ivec3 ground,
    PendingAsyncColumnLoadState &state, bool include_light)
{
  const int min_cy = FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE);
  const int max_cy = state.highest_cy_on_disk;
  const int focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock()).y;
  const int sea = FloorDiv(world.ProceduralTemplate.SeaLevel, CHUNK_SIZE);
  state.read_order = {focus, min_cy, max_cy, std::min(focus - 1, max_cy),
                      std::max(focus + 1, min_cy), std::nullopt,
                      focus >= min_cy && focus <= max_cy, false};
  if (world.ProceduralTemplate.FillWater && sea != focus && sea >= min_cy && sea <= max_cy)
  {
    state.read_order.sea = sea;
    state.read_order.sea_pending = true;
  }
  state.remaining_results = max_cy - min_cy + 1;
  state.token = world.Streaming->GetChunkGenTokens().Current(ground);
  state.include_light_receipts = include_light;
}

void UWorldPersistence::SubmitTerrainColumnReads(UWorld &world, glm::ivec3 ground,
    PendingAsyncColumnLoadState &state)
{
  // Admission and the read-failure probe are both owned by this world thread.
  // Ready cold slices may all wait for a terrain slot. Keep the last read
  // credit for a column whose slices can publish at terrain capacity.
  const auto read_limit = UAsyncChunkIO::kMaxOutstandingLoads -
      (CanPublishTerrainReadAtCapacity(world, ground) ? 0u : 1u);
  while (AsyncChunkIo->GetOutstandingLoadCount() < read_limit)
  {
    auto next = state.read_order;
    const auto cy = next.TakeNext();
    if (!cy)
      return;
    const glm::ivec3 coord(ground.x, *cy, ground.z);
    if (!AsyncChunkIo->RequestTerrainLoad(*this,coord, *ChunkStorage, *world.BlockRegistry, WorldFolderPath,
                                   state.token, state.cancellation, state.demand_id,
                                   state.include_light_receipts, ReadFailureProbe.InjectFor(coord)))
      return;
    state.read_order = next;
    state.include_light_receipts = false;
  }
}

void UWorldPersistence::PumpTerrainColumnReads(UWorld &world)
{
  if (!world.BlockRegistry || AsyncChunkIo->GetOutstandingLoadCount() >= UAsyncChunkIO::kMaxOutstandingLoads)
    return;
  std::array<decltype(PendingAsyncColumnLoadSlices)::iterator, kMaxPendingTerrainColumnLoads> ordered;
  auto end = ordered.begin();
  for (auto it = PendingAsyncColumnLoadSlices.begin(); it != PendingAsyncColumnLoadSlices.end(); ++it)
    *end++ = it;
  // A newer load cannot take capacity ahead of a column admitted earlier.
  std::sort(ordered.begin(), end, [](const auto a, const auto b) {
    return std::tie(a->second.requested_at, a->first.x, a->first.z) <
           std::tie(b->second.requested_at, b->first.x, b->first.z);
  });
  for (auto it = ordered.begin(); it != end; ++it)
    SubmitTerrainColumnReads(world, (*it)->first, (*it)->second);
}

void UWorldPersistence::ExpireTerrainReadCooldowns(std::chrono::steady_clock::time_point now)
{
  for (auto entry = FailedColumnRetryAfter.begin(); entry != FailedColumnRetryAfter.end();)
  {
    if (entry->second <= now)
      entry = FailedColumnRetryAfter.erase(entry);
    else
      ++entry;
  }
}

TerrainColumnRead UWorldPersistence::RequestAsyncTerrainColumnLoad(
    UWorld &world, glm::ivec3 ground_coord, uint64_t demand_id)
{
  NoteTerrainIoWorld(world);
  EnsureChunkIoInitialized();
  if (!AsyncChunkIo || !ChunkStorage || !world.BlockRegistry)
  {
    return TerrainColumnRead::Deferred;
  }
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  const auto now = std::chrono::steady_clock::now();
  if (const auto retry = FailedColumnRetryAfter.find(ground_coord); retry != FailedColumnRetryAfter.end())
  {
    if (now < retry->second)
      return TerrainColumnRead::Deferred;
    FailedColumnRetryAfter.erase(retry);
  }
  if (ChunkStorage->IsColumnSavePending(ground_coord))
    return TerrainColumnRead::Deferred;
  if (PendingAsyncColumnLoadSlices.count(ground_coord))
    return TerrainColumnRead::Pending;
  PendingAsyncColumnLoadState state;
  const bool trace_async_io = IsWorldColumnSourceTraceEnabled();
  if (trace_async_io && demand_id == 0)
  {
    demand_id = NextWorldColumnRequestId();
  }
  state.demand_id = demand_id;
  const auto disk_discovery_started =
      trace_async_io ? std::chrono::steady_clock::now()
                     : std::chrono::steady_clock::time_point{};
  state.highest_cy_on_disk =
      ChunkStorage->GetHighestChunkSliceOnDisk(WorldFolderPath, ground_coord);
  if (trace_async_io)
  {
    state.disk_discovery_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - disk_discovery_started)
            .count();
  }
  if (state.highest_cy_on_disk == kNoChunkSliceOnDisk)
  {
    LogWorldColumnSource("procedural", "disk_miss", ground_coord,
                         "demand_id=" + std::to_string(demand_id) +
                             " highest_cy=-1 pending_save=0 discovery_ms=" +
                             std::to_string(state.disk_discovery_ms));
    return TerrainColumnRead::Absent;
  }
  state.requested_at = std::chrono::steady_clock::now();
  const int min_cy = FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE);
  // Match synchronous loading and ignore disk slices outside the active profile.
  state.highest_cy_on_disk = std::min(state.highest_cy_on_disk,
                                     FloorDiv(world.ProceduralTemplate.MaxHeight, CHUNK_SIZE));
  if (state.highest_cy_on_disk < min_cy)
    return TerrainColumnRead::Absent;
  // Reserve admission for work that can publish at both owner limits.
  const auto reserved = CanPublishTerrainReadAtCapacity(world, ground_coord) ? 0u : 1u;
  if (PendingAsyncColumnLoadSlices.size() >= kMaxPendingTerrainColumnLoads - reserved)
    return TerrainColumnRead::Deferred;
  const auto owner_limit = kMaxTerrainReadOwners - reserved;
  if (PendingAsyncColumnLoadSlices.size() + FailedColumnRetryAfter.size() >= owner_limit)
  {
    ExpireTerrainReadCooldowns(now);
    // The final read completion replaces its active plan with a cooldown on
    // failure. Reserve both phases with the same limit.
    if (PendingAsyncColumnLoadSlices.size() + FailedColumnRetryAfter.size() >= owner_limit)
      return TerrainColumnRead::Deferred;
  }

  BeginTerrainColumnRead(world, ground_coord, state, true);
  state.cancellation = std::make_shared<std::atomic<bool>>(false);
  LogWorldColumnSource(
      "disk", "queued", ground_coord,
      "highest_cy=" + std::to_string(state.highest_cy_on_disk) +
          " demand_id=" + std::to_string(demand_id) +
          " slices=" + std::to_string(state.remaining_results) +
          " discovery_ms=" + std::to_string(state.disk_discovery_ms));

  TraceChunkResidency("disk_column_queued", ground_coord, ground_coord,
                      state.demand_id, &world.BlockWorld.GetChunkManager());
  PendingAsyncColumnLoadSlices.emplace(ground_coord, std::move(state));
  PumpTerrainColumnReads(world);
  return TerrainColumnRead::Pending;
}

void UWorldPersistence::ObserveReadFailureSaveProbe(UWorld &world,
                                                    glm::ivec3 ground,
                                                    uint64_t demand_id)
{
  auto &manager = world.BlockWorld.GetChunkManager();
  const glm::ivec3 cell(ground.x * CHUNK_SIZE + 1, -4 * CHUNK_SIZE + 1,
                        ground.z * CHUNK_SIZE + 1);
  const auto coord = UChunkManager::WorldToChunk(cell);
  const auto *chunk = manager.GetChunk(coord);
  const auto stone = world.BlockRegistry->GetIdByTypeName("stone");
  TraceChunkResidency("disk_read_edit_before", coord, cell,
                      manager.GetBlock(cell), &manager);
  if (chunk && manager.HasDecodedTerrainSlice(coord) && stone != BLOCK_AIR &&
      manager.GetBlock(cell) == stone && world.ReplaceBlockAt(cell, "air"))
  {
    ReadFailureEditCell = cell;
    TraceChunkResidency("disk_read_edit_after", coord, cell,
                        manager.GetBlock(cell), &manager);
    TraceChunkResidency("disk_read_edit_owner", coord, cell,
                        chunk->GetIncarnation(), &manager);
  }
  else
    TraceChunkResidency("disk_read_edit_failed", coord, cell, demand_id,
                        &manager);

  // Bounded diagnostic snapshots of the actual files around the real rejected
  // save API call. Python verifies byte equality and decodes their payloads.
  using Snapshot = std::unordered_map<std::string, std::vector<uint8_t>>;
  const auto capture = [&]() -> std::optional<Snapshot>
  {
    Snapshot files;
    size_t total = 0;
    const auto add = [&](const std::string &relative)
    {
      const auto path = std::filesystem::path(WorldFolderPath) / relative;
      std::error_code ec;
      if (std::filesystem::is_symlink(path, ec) || ec)
        return false;
      const auto bytes = std::filesystem::file_size(path, ec);
      if (ec || bytes > 16 * 1024 * 1024 || total + bytes > 16 * 1024 * 1024)
        return false;
      std::vector<uint8_t> data;
      if (!ChunkStorage->ReadBytesFromFile(path.string(), data))
        return false;
      total += data.size();
      files.emplace(relative, std::move(data));
      return true;
    };
    std::error_code ec;
    for (const auto &entry :
         std::filesystem::directory_iterator(WorldFolderPath, ec))
      if (entry.is_regular_file() &&
          !add(entry.path().filename().generic_string()))
        return {};
    if (ec)
      return {};
    for (int cy = -4; cy <= 19; ++cy)
    {
      const glm::ivec3 slice(ground.x, cy, ground.z);
      const auto format =
          ChunkStorage->DetectFormatOnDisk(WorldFolderPath, slice);
      if (format == ChunkDiskFormat::Absent)
        return {};
      const auto path =
          ChunkStorage->ChunkFilePath(WorldFolderPath, slice, format);
      const auto relative = std::filesystem::path(path)
                                .lexically_relative(WorldFolderPath)
                                .generic_string();
      if (!add(relative))
        return {};
    }
    return files;
  };
  const auto before = capture();
  TraceChunkResidency("disk_read_dirty_before", ground, ground,
                      world.ModifiedChunks.size(), &manager);
  try
  {
    world.SaveSessionSnapshotMetadataOnly(WorldFolderPath);
    TraceChunkResidency("disk_read_save_accepted", ground, ground, demand_id,
                        &manager);
  }
  catch (const std::exception &error)
  {
    TraceChunkResidency(
        std::string_view(error.what()).find("Cannot save unread terrain") == 0
            ? "disk_read_save_rejected"
            : "disk_read_save_unexpected_exception",
        ground, ground, demand_id, &manager);
  }
  TraceChunkResidency("disk_read_dirty_after", ground, ground,
                      world.ModifiedChunks.size(), &manager);
  const auto after = capture();
  if (!before || !after || *before != *after)
    return;
  if (const char *output = std::getenv("CUBA_DISK_READ_FAILURE_ARTIFACTS");
      output && *output)
  {
    const auto root = std::filesystem::path(output);
    json manifest = {{"schema", "disk-read-save-files.v1"},
                     {"column", {ground.x, ground.z}},
                     {"demand_id", demand_id},
                     {"files", json::array()}};
    for (const auto &[relative, data] : *before)
    {
      for (const char *phase : {"before", "after"})
      {
        const auto path = root / phase / relative;
        std::filesystem::create_directories(path.parent_path());
        const auto &payload =
            std::string_view(phase) == "before" ? data : after->at(relative);
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char *>(payload.data()),
                   payload.size());
        if (!file.good())
          return;
      }
      manifest["files"].push_back({{"path", relative}, {"bytes", data.size()}});
    }
    std::ofstream file(root / "manifest.json");
    file << manifest.dump(2) << '\n';
    if (file.good())
      TraceChunkResidency("disk_read_files_snapshot", ground, ground,
                          before->size(), &manager);
  }
}

bool UWorldPersistence::TrySaveTerrainColumnForUnload(UWorld &world,
                                                     glm::ivec3 ground)
{
  if (!world.CanWriteOwnership() || SessionOwnsTerrainWrites(world.CoopSession.get()))
    return false;
  NoteTerrainIoWorld(world);
  ground.y = 0;
  if (!world.BlockRegistry || !ChunkStorage || world.IsTerrainColumnQuarantined(ground) ||
      world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(ground))
    return false;
  const auto &settings = world.GetProceduralSettings();
  const int profile_slices = FloorDiv(settings.MaxHeight, CHUNK_SIZE) -
                             FloorDiv(settings.MinHeight, CHUNK_SIZE) + 1;
  const bool large_profile = profile_slices > int(UAsyncChunkIO::kMaxOutstandingWrites) - 2;
  if (!settings.AsyncChunkIo || large_profile)
  {
    if (ChunkStorage->IsColumnSavePending(ground))
      return false;
    TerrainColumnSaveStamp stamp(world.BlockWorld.GetChunkManager(), ground,
                                 settings.MinHeight, settings.MaxHeight);
    const bool saved = SaveTerrainColumn(ground, world.BlockWorld, *world.BlockRegistry,
                                          settings.MaxHeight, settings.MinHeight);
    if (!saved || !stamp.Matches(world.BlockWorld.GetChunkManager()))
      return false;
    AcknowledgeTerrainColumnEdits(world.BlockWorld.GetChunkManager(),
                                  world.ModifiedChunks, ground, stamp,
                                  settings.MinHeight, settings.MaxHeight);
    if (saved && world.Streaming && world.Streaming->GetStreamer())
      world.Streaming->GetStreamer()->NoteColumnSaveQueued();
    return saved;
  }
  const auto now = std::chrono::steady_clock::now();
  const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
  if (auto receipt = UnloadSaveReceipts.find(ground); receipt != UnloadSaveReceipts.end())
  {
    const auto &saved = receipt->second;
    if (!saved.complete)
      return false;
    if (saved.success && saved.folder == WorldFolderPath &&
        saved.minY == settings.MinHeight && saved.maxY == settings.MaxHeight &&
        saved.catalog == catalog && saved.stamp.Matches(world.BlockWorld.GetChunkManager()))
    {
      TraceChunkResidency("disk_save_committed", ground, ground, saved.batch,
                          &world.BlockWorld.GetChunkManager());
      AcknowledgeTerrainColumnEdits(world.BlockWorld.GetChunkManager(),
                                    world.ModifiedChunks, ground, saved.stamp,
                                    saved.minY, saved.maxY);
      UnloadSaveReceipts.erase(receipt);
      return true;
    }
    if (!saved.success && now < saved.retryAfter)
      return false;
    if (TraceChunkResidencyEnabled(ground))
    {
      const char *reason = !saved.success ? "unload_retry" :
          saved.folder != WorldFolderPath ? "unload_folder_changed" :
          saved.minY != settings.MinHeight || saved.maxY != settings.MaxHeight
              ? "unload_height_changed" :
          saved.catalog != catalog ? "unload_catalog_changed" : "unload_stamp_changed";
      TraceChunkResidency(reason, ground, ground, saved.batch, &world.BlockWorld.GetChunkManager());
      TraceSaveDifferences("stamp_at_revisit", world.BlockWorld.GetChunkManager(),
                           ground, saved.stamp, saved.batch);
    }
    UnloadSaveReceipts.erase(receipt);
  }
  if (ChunkStorage->IsColumnSavePending(ground) || PendingAsyncColumnSaveSlices.count(ground))
    return false;
  TerrainColumnSaveStamp stamp(world.BlockWorld.GetChunkManager(), ground,
                                settings.MinHeight, settings.MaxHeight);
  if (!stamp.Matches(world.BlockWorld.GetChunkManager()))
    return false;
  if (UnloadSaveReceipts.size() >= UAsyncChunkIO::kMaxOutstandingWrites)
  {
    // Only cached acknowledgments and expired retry delays can be displaced.
    // The column and its dirty stamps stay authoritative until unload.
    auto reusable = UnloadSaveReceipts.end();
    for (auto it = UnloadSaveReceipts.begin(); it != UnloadSaveReceipts.end(); ++it)
      if (it->second.complete && (it->second.success || now >= it->second.retryAfter) &&
          (reusable == UnloadSaveReceipts.end() || it->second.retryAfter < reusable->second.retryAfter))
        reusable = it;
    if (reusable == UnloadSaveReceipts.end())
      return false;
    TraceChunkResidency("unload_receipt_displaced", reusable->first, ground,
                        reusable->second.batch, &world.BlockWorld.GetChunkManager());
    UnloadSaveReceipts.erase(reusable);
  }
  const auto receipt = UnloadSaveReceipts.emplace(ground, UnloadSaveReceipt{
      std::move(stamp), catalog, WorldFolderPath, settings.MinHeight, settings.MaxHeight}).first;
  try
  {
    if (!RequestAsyncTerrainColumnSave(world, ground))
    {
      UnloadSaveReceipts.erase(receipt);
      return false;
    }
  }
  catch (...)
  {
    UnloadSaveReceipts.erase(receipt);
    throw;
  }
  const auto batch = PendingAsyncColumnSaveSlices.at(ground).BatchId();
  receipt->second.batch = batch;
  if (world.Streaming && world.Streaming->GetStreamer())
    world.Streaming->GetStreamer()->NoteColumnSaveQueued();
  TraceChunkResidency("disk_save_waiting", ground, ground, batch,
                      &world.BlockWorld.GetChunkManager());
  return false; // Keep RAM until all actual writes ACK this exact snapshot.
}

bool UWorldPersistence::RequestAsyncTerrainColumnSave(UWorld &world,
                                                      glm::ivec3 ground_coord)
{
  if (SessionOwnsTerrainWrites(world.CoopSession.get()))
    return false;
  NoteTerrainIoWorld(world);
  const auto request_started = std::chrono::steady_clock::now();
  if (!AsyncChunkIo || !ChunkStorage || !world.BlockRegistry)
  {
    return false;
  }
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  if (world.IsTerrainColumnQuarantined(ground_coord))
    return false;
  if (world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(
          ground_coord))
  {
    LogWorldColumnSave("blocked_unresolved_disk_read", ground_coord,
                       "world_folder=" + WorldFolderPath, true);
    return false;
  }
  if (ChunkStorage->IsColumnSavePending(ground_coord) ||
      PendingAsyncColumnSaveSlices.count(ground_coord) > 0)
  {
    return false;
  }
  if (const auto cooldown = IncompleteUnloadRetryAfter.find(ground_coord);
      cooldown != IncompleteUnloadRetryAfter.end())
  {
    if (request_started < cooldown->second)
      return false;
    IncompleteUnloadRetryAfter.erase(cooldown);
  }
  const int max_height = world.ProceduralTemplate.MaxHeight;
  const int min_height = world.ProceduralTemplate.MinHeight;
  const auto completeness_started = std::chrono::steady_clock::now();
  const bool complete =
      IsTerrainChunkComplete(world.BlockWorld, ground_coord, max_height,
                             kNoTerrainChunkSlice, min_height);
  const double completeness_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - completeness_started)
          .count();
  if (!complete)
  {
    IncompleteUnloadRetryAfter[ground_coord] =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    LogWorldColumnSave("blocked_incomplete_terrain", ground_coord,
                       "world_folder=" + WorldFolderPath, true);
    return false; // Incompleteness is never deletion authority.
  }
  if (!PrepareStreamingBlockTable(world, ground_coord))
    return false;
  const int min_cy = FloorDiv(min_height, CHUNK_SIZE);
  const int max_cy = FloorDiv(max_height, CHUNK_SIZE);
  const auto disk_index_started = std::chrono::steady_clock::now();
  const int highest_on_disk =
      ChunkStorage->GetHighestChunkSliceOnDisk(WorldFolderPath, ground_coord);
  const double disk_index_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - disk_index_started)
          .count();
  const auto highest_data_started = std::chrono::steady_clock::now();
  const int highest_data = GetHighestTerrainSliceForSave(
      world.BlockWorld, ground_coord, max_height, min_height);
  const double highest_data_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - highest_data_started)
          .count();
  int highest_to_save = highest_data;
  if (highest_on_disk != kNoChunkSliceOnDisk)
  {
    highest_to_save = highest_to_save == kNoTerrainChunkSlice
                          ? highest_on_disk
                          : std::max(highest_on_disk, highest_to_save);
  }
  const bool field_only = highest_to_save == kNoTerrainChunkSlice;
  const int first_cy = field_only ? 0 : min_cy;
  highest_to_save = field_only ? -1 : std::clamp(highest_to_save, min_cy, max_cy);
  const int save_count = highest_to_save - first_cy + 1;
  const int stale_slice_count = field_only ? 0 : max_cy - highest_to_save;
  // New slice files (a first save or a taller column) need the column commit
  // record on disk first; the I/O job of each such slice ensures it, so the
  // main thread performs no file I/O here.
  const int commit_record_top =
      !field_only && (highest_on_disk == kNoChunkSliceOnDisk || highest_to_save > highest_on_disk)
          ? highest_on_disk
          : (std::numeric_limits<int>::max)();
  auto credit = AsyncChunkIo->ReserveTerrainWrites(
      static_cast<size_t>(save_count) + 1 + (stale_slice_count > 0));
  if (!credit)
    return false;

  const auto materialize_started = std::chrono::steady_clock::now();
  for (int cy = first_cy; cy <= highest_to_save; ++cy)
  {
    const glm::ivec3 slice(ground_coord.x, cy, ground_coord.z);
    if (!world.BlockWorld.GetChunkManager().HasLoadedTerrainSlice(slice))
    {
      LogWorldColumnSave("skip_unknown_slice", ground_coord,
                         "slice_y=" + std::to_string(cy) +
                             " world_folder=" + WorldFolderPath);
      return false;
    }
  }
  const double materialize_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - materialize_started)
          .count();
  // Capture before pending-save absence gates, including field-only columns.
  auto light = ChunkStorage->CaptureColumnLight(ground_coord, world.BlockWorld, *world.BlockRegistry);
  const uint64_t batch_id = NextWorldColumnRequestId();
  const auto pending_started = std::chrono::steady_clock::now();
  const auto pending = PendingAsyncColumnSaveSlices.try_emplace(ground_coord, batch_id,
      WorldFolderPath, ground_coord, first_cy, highest_to_save, stale_slice_count > 0).first;
  const double pending_setup_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - pending_started)
          .count();
  const auto enqueue_started = std::chrono::steady_clock::now();
  try
  {
    ChunkStorage->MarkColumnSavePendingForIo(ground_coord,*AsyncChunkIo,credit);
    AsyncChunkIo->QueueTerrainColumnSave(std::move(credit), ground_coord,
        first_cy, highest_to_save, max_cy, *ChunkStorage, WorldFolderPath,
        world.BlockWorld, std::move(light), batch_id, commit_record_top);
  }
  catch (...)
  {
    ChunkStorage->ClearColumnSavePending(ground_coord);
    PendingAsyncColumnSaveSlices.erase(pending);
    throw;
  }
  const double snapshot_enqueue_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - enqueue_started)
          .count();
  if (field_only)
  {
    LogWorldColumnSave("skip_empty", ground_coord, "world_folder=" + WorldFolderPath);
    return true;
  }
  if (IsWorldColumnSaveTraceEnabled())
  {
    LogWorldColumnSave(
        "queued", ground_coord,
        "slices=" + std::to_string(save_count) +
            " highest_cy=" + std::to_string(highest_to_save) +
            " stale_slices=" + std::to_string(stale_slice_count) +
            " complete_ms=" + std::to_string(completeness_ms) +
            " disk_index_ms=" + std::to_string(disk_index_ms) +
            " highest_data_ms=" + std::to_string(highest_data_ms) +
            " materialize_ms=" + std::to_string(materialize_ms) +
            " snapshot_enqueue_ms=" + std::to_string(snapshot_enqueue_ms) +
            " pending_setup_ms=" + std::to_string(pending_setup_ms) +
            " total_ms=" +
            std::to_string(
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - request_started)
                    .count()) +
            " world_folder=" + WorldFolderPath);
  }
  return true;
}

std::size_t UWorldPersistence::RetireCancelledAirLoad(
    UWorld &world, glm::ivec3 ground_coord, PendingAsyncColumnLoadState &state)
{
  // Called only after this demand's cancellation flag is published. Exact
  // install receipts cannot remove pre-existing, replaced or edited terrain.
  if (!state.cancellation ||
      !state.cancellation->load(std::memory_order_acquire))
    return 0;
  const auto retired =
      state.installed_terrain.RetireAir(world.BlockWorld.GetChunkManager());
  if (!retired.empty())
  {
    if (world.Streaming && world.Streaming->GetStreamer())
      world.Streaming->GetStreamer()->InvalidateTerrainSliceEvidence(ground_coord);
    PendingSectionLightRestores.CancelColumn(ground_coord);
    ClearColumnLightComplete({ground_coord.x, ground_coord.z},
                             "cancelled_disk_air_retired");
    if (world.MeshService)
      world.MeshService->QueueMeshDependencyInvalidations(
          world.BlockWorld, retired, "cancelled_disk_air_retired");
    TraceChunkResidency("disk_air_cancelled", ground_coord, ground_coord,
                        state.demand_id, &world.BlockWorld.GetChunkManager());
  }
  return retired.size();
}

void UWorldPersistence::CancelAsyncTerrainColumnLoad(
    UWorld &world, glm::ivec3 ground_coord, bool retain_for_column_save)
{
  NoteTerrainIoWorld(world);
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  PendingSectionLightRestores.CancelColumn(ground_coord);
  const auto pending = PendingAsyncColumnLoadSlices.find(ground_coord);
  if (pending == PendingAsyncColumnLoadSlices.end())
  {
    return;
  }
  auto state = std::move(pending->second);
  if (state.cancellation)
  {
    state.cancellation->store(true, std::memory_order_release);
  }
  PendingAsyncColumnLoadSlices.erase(pending);
  const auto retired_air =
      retain_for_column_save
          ? 0
          : RetireCancelledAirLoad(world, ground_coord, state);
  if (AsyncChunkIo)
  {
    AsyncChunkIo->NoteLoadCancellation();
    (void)AsyncChunkIo->DiscardCancelledLoads();
  }
  const double elapsed_ms =
      state.requested_at == std::chrono::steady_clock::time_point{}
          ? 0.0
          : std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - state.requested_at)
                .count();
  LogWorldColumnSource(
      "disk", "cancelled_unloaded", ground_coord,
      "demand_id=" + std::to_string(state.demand_id) +
          " remaining_slices=" + std::to_string(state.remaining_results) +
          " retired_air=" + std::to_string(retired_air) +
          " elapsed_ms=" + std::to_string(elapsed_ms));
}

int UWorldPersistence::CancelAsyncTerrainColumnLoadsOutsideRadius(
    UWorld &world, glm::ivec3 center, int radius_chunks)
{
  NoteTerrainIoWorld(world);
  center.y = 0;
  const int radius = std::max(0, radius_chunks);
  int cancelled = 0;
  for (auto pending = PendingAsyncColumnLoadSlices.begin();
       pending != PendingAsyncColumnLoadSlices.end();)
  {
    const glm::ivec3 ground = pending->first;
    const int distance =
        std::max(std::abs(ground.x - center.x), std::abs(ground.z - center.z));
    if (distance <= radius)
    {
      ++pending;
      continue;
    }

    auto state = std::move(pending->second);
    if (state.cancellation)
    {
      state.cancellation->store(true, std::memory_order_release);
    }
    pending = PendingAsyncColumnLoadSlices.erase(pending);
    const auto retired_air = RetireCancelledAirLoad(world, ground, state);
    if (world.Streaming)
    {
      world.Streaming->GetChunkGenTokens().Bump(ground);
    }
    const double elapsed_ms =
        state.requested_at == std::chrono::steady_clock::time_point{}
            ? 0.0
            : std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now() - state.requested_at)
                  .count();
    LogWorldColumnSource(
        "disk", "cancelled_out_of_range", ground,
        "demand_id=" + std::to_string(state.demand_id) +
            " distance_chunks=" + std::to_string(distance) +
            " radius_chunks=" + std::to_string(radius) +
            " remaining_slices=" + std::to_string(state.remaining_results) +
            " retired_air=" + std::to_string(retired_air) +
            " elapsed_ms=" + std::to_string(elapsed_ms));
    ++cancelled;
  }
  if (cancelled > 0 && AsyncChunkIo)
  {
    AsyncChunkIo->NoteLoadCancellation();
    (void)AsyncChunkIo->DiscardCancelledLoads();
  }
  return cancelled;
}

bool UWorldPersistence::IsTerrainColumnDiskLoadPending(
    glm::ivec3 ground_coord) const
{
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  return PendingAsyncColumnLoadSlices.count(ground_coord) > 0;
}

std::optional<bool> UWorldPersistence::QueryColumnMetadataOwnerCell(ColumnMetadataOwnerCell cell,glm::ivec3 ground) const noexcept
{
  ground.y=0;
  switch(cell)
  {
  case ColumnMetadataOwnerCell::Read:return PendingAsyncColumnLoadSlices.count(ground)!=0;
  case ColumnMetadataOwnerCell::SaveBatch:return PendingAsyncColumnSaveSlices.count(ground)!=0;
  case ColumnMetadataOwnerCell::SaveVeto:return ChunkStorage&&ChunkStorage->IsColumnSavePending(ground);
  case ColumnMetadataOwnerCell::Deferred:return RelightQueue.DeferredFarRelightColumns.count({ground.x,ground.z})!=0;
  case ColumnMetadataOwnerCell::Fifo:
  case ColumnMetadataOwnerCell::Visible:
    if(const auto key=UTerrainRelightQueue::RelightBlockOrigin({ground.x,ground.z}))return QueryQueuedMetadataOwnerCell(cell,*key);
    // A block-key queue cannot contain an unrepresentable column origin.
    // Full source qualification still rejects this unsupported input domain.
    return false;
  default:return std::nullopt;
  }
}

bool UWorldPersistence::HasTerrainColumnIoOwner(glm::ivec3 ground) const
{
  for(unsigned i=0;i<3;++i)
  {
    const auto owner=QueryColumnMetadataOwnerCell(static_cast<ColumnMetadataOwnerCell>(i),ground);
    if(!owner||*owner)return true;
  }
  return false;
}

size_t UWorldPersistence::GetTerrainColumnIoOwnerCountUpperBound() const
{
  return PendingAsyncColumnLoadSlices.size() + PendingAsyncColumnSaveSlices.size() +
         (ChunkStorage ? ChunkStorage->PendingSaveColumns.size() : 0);
}

TerrainReadAdmissionSource UWorldPersistence::ReadTerrainReadAdmissionSource(const UWorld &world) const
{
  TerrainReadAdmissionSource out;out.persistence=this;out.world=&world;
  out.world_bound=WorldContext==&world && TerrainIoSourcesWorldKnown;
  out.world_identity=world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();
  out.storage_identity=ChunkStorage?ChunkStorage->GetKnownAirEvidenceIdentity():0;
  out.folder_revision=LightFlagStore.GetRevision();
  out.plans=PendingAsyncColumnLoadSlices.size();out.cooldowns=FailedColumnRetryAfter.size();
  out.plan_limit=kMaxPendingTerrainColumnLoads;out.covered|=1;
  out.owner_limit=kMaxTerrainReadOwners;out.covered|=2; // Actual combined terrain read-owner cap source.
  out.io_enabled=bool(AsyncChunkIo);if(AsyncChunkIo)out.io=AsyncChunkIo->ReadAdmissionSource();
  return out;
}

bool UWorldPersistence::IsTerrainReadAdmissionSourceBound(const UWorld &world,
    const TerrainReadAdmissionSource &source) const
{
  if(!source.Complete() || source.persistence!=this || source.world!=&world || WorldContext!=&world || !TerrainIoSourcesWorldKnown ||
     !ChunkStorage || source.storage_identity!=ChunkStorage->GetKnownAirEvidenceIdentity() ||
     source.folder_revision!=LightFlagStore.GetRevision() || source.plan_limit!=kMaxPendingTerrainColumnLoads ||
     source.owner_limit!=kMaxTerrainReadOwners || source.io_enabled!=bool(AsyncChunkIo))return false;
  const auto identity=world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();
  if(source.world_identity.owner_before(identity) || identity.owner_before(source.world_identity))return false;
  return !AsyncChunkIo || AsyncChunkIo->IsAdmissionSourceBound(source.io);
}

TerrainSaveAdmissionSource UWorldPersistence::ReadTerrainSaveAdmissionSource(const UWorld &world) const
{
  TerrainSaveAdmissionSource out;out.persistence=this;out.world=&world;
  out.world_bound=WorldContext==&world && TerrainIoSourcesWorldKnown;
  out.world_identity=world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();
  if(ChunkStorage)
  {
    out.storage_identity=ChunkStorage->GetKnownAirEvidenceIdentity();
    out.storage_revision=ChunkStorage->GetKnownAirEvidenceRevision();
    out.markers=ChunkStorage->PendingSaveColumns.size();
    out.markers_bound=ChunkStorage->PendingSaveSourceBound(AsyncChunkIo.get());
  }
  out.folder_revision=LightFlagStore.GetRevision();
  out.batches=PendingAsyncColumnSaveSlices.size();out.receipts=UnloadSaveReceipts.size();
  out.batch_limit=UAsyncChunkIO::kMaxOutstandingWrites;out.covered|=1;
  out.receipt_limit=UAsyncChunkIO::kMaxOutstandingWrites;out.covered|=2; // Actual unload-save receipt-cap source.
  if(out.markers_bound){out.marker_limit=UAsyncChunkIO::kMaxOutstandingWrites;out.covered|=4;}
  out.io_enabled=bool(AsyncChunkIo);if(AsyncChunkIo)out.io=AsyncChunkIo->ReadAdmissionSource();
  return out;
}

bool UWorldPersistence::IsTerrainSaveAdmissionSourceBound(const UWorld &world,
    const TerrainSaveAdmissionSource &source) const
{
  if(!source.Complete() || source.persistence!=this || source.world!=&world || WorldContext!=&world ||
     !TerrainIoSourcesWorldKnown || !ChunkStorage ||
     source.storage_identity!=ChunkStorage->GetKnownAirEvidenceIdentity() ||
     source.storage_revision!=ChunkStorage->GetKnownAirEvidenceRevision() ||
     source.folder_revision!=LightFlagStore.GetRevision() || source.batch_limit!=UAsyncChunkIO::kMaxOutstandingWrites ||
     source.marker_limit!=UAsyncChunkIO::kMaxOutstandingWrites || source.receipt_limit!=UAsyncChunkIO::kMaxOutstandingWrites ||
     source.io_enabled!=bool(AsyncChunkIo) || !ChunkStorage->PendingSaveSourceBound(AsyncChunkIo.get()))return false;
  const auto identity=world.GetBlockWorld().GetChunkManager().GetInputRevisionIdentity();
  if(source.world_identity.owner_before(identity) || identity.owner_before(source.world_identity))return false;
  return !AsyncChunkIo || AsyncChunkIo->IsAdmissionSourceBound(source.io);
}

TerrainIoInstallSource UWorldPersistence::ReadTerrainIoInstallSource(const UWorld &world) const
{
  return {ReadTerrainReadAdmissionSource(world),ReadTerrainSaveAdmissionSource(world),
          world.GetBlockWorld().GetChunkManager().GetTerrainResidencySourceSnapshot(),TerrainSliceInstallDomain::Read()};
}

bool UWorldPersistence::IsTerrainIoInstallSourceCurrent(const UWorld &world,
    const TerrainIoInstallSource &source) const
{
  if(!source.Complete() || !source.install.Same(TerrainSliceInstallDomain::Read()) ||
     !IsTerrainReadAdmissionSourceBound(world,source.reads) || !IsTerrainSaveAdmissionSourceBound(world,source.saves) ||
     !world.GetBlockWorld().GetChunkManager().IsTerrainResidencySourceCurrent(source.resident))return false;
  const auto current=ReadTerrainIoInstallSource(world);
  return source.reads.plans==current.reads.plans && source.reads.cooldowns==current.reads.cooldowns &&
         source.saves.batches==current.saves.batches && source.saves.markers==current.saves.markers &&
         source.saves.receipts==current.saves.receipts && source.reads.io.admitted==current.reads.io.admitted &&
         source.reads.io.completed==current.reads.io.completed && source.saves.io.admitted==current.saves.io.admitted &&
         source.saves.io.completed==current.saves.io.completed;
}

bool UWorldPersistence::IsTerrainIoRootBindingCurrent(const UWorld &world,
    const TerrainIoInstallSource &source,const AllocatorSourcePhase &phase,
    const AsyncIoRootBinding &binding) const
{
  // Idle/returned batches need no borrowed storage reference. Their physical
  // IO join still needs an independent submitting-world/root association.
  return IsTerrainIoInstallSourceCurrent(world,source) && AsyncChunkIo && ChunkStorage && world.BlockRegistry &&
         phase.IsOpen() && phase.epoch && binding.epoch==phase.epoch &&
         binding.io==reinterpret_cast<uintptr_t>(AsyncChunkIo.get()) &&
         binding.storage==reinterpret_cast<uintptr_t>(ChunkStorage.get()) &&
         binding.registry==reinterpret_cast<uintptr_t>(world.BlockRegistry.get()) &&
         binding.registry_lifetime==reinterpret_cast<uintptr_t>(world.BlockRegistry->GetLifetimeIdentity().get());
}

UWorldPersistence::IoAdmissionSnapshot UWorldPersistence::ReadIoAdmission() const
{
  if (!AsyncChunkIo)
    return {};
  return {AsyncChunkIo->GetOutstandingLoadCount(), AsyncChunkIo->GetOutstandingWriteCount(),
          AsyncChunkIo->GetOutstandingFlagSaveCount(), UAsyncChunkIO::kMaxOutstandingLoads,
          UAsyncChunkIO::kMaxOutstandingWrites, UAsyncChunkIO::kMaxOutstandingFlagSaves};
}

UWorldPersistence::TerrainIoMemorySnapshot UWorldPersistence::InspectTerrainIoMemory(
    const UChunkManager &chunks, AsyncIoStorageIdentity *scratch, size_t scratch_count) const
{
  TerrainIoMemorySnapshot out;
  if (AsyncChunkIo)
    out.queues = AsyncChunkIo->InspectRetainedIo(scratch, scratch_count);
  out.pending_reads = PendingAsyncColumnLoadSlices.size();
  out.pending_saves = PendingAsyncColumnSaveSlices.size();
  out.save_receipts = UnloadSaveReceipts.size();
  out.restore_sections = PendingSectionLightRestores.Size();
  out.restore_payload_bytes = PendingSectionLightRestores.RetainedBytes();
  StlSourceStorage flags;
  flags.Hash(LightFlagStore.GetCompleteColumns());
  out.flag_columns = flags.bytes;

  for (const auto &entry : PendingAsyncColumnSaveSlices)
    out.resident_save_holds += chunks.HasResidentTerrainColumn(entry.first);
  if (ChunkStorage)
  {
    out.index = ChunkStorage->InspectDiskIndexStorage();
    for (const auto &ground : ChunkStorage->PendingSaveColumns)
      if (!PendingAsyncColumnSaveSlices.count(ground))
        out.resident_save_holds += chunks.HasResidentTerrainColumn(ground);
  }
  for (const auto &entry : UnloadSaveReceipts)
    if ((!entry.second.complete || !entry.second.success) &&
        !PendingAsyncColumnSaveSlices.count(entry.first) &&
        (!ChunkStorage || !ChunkStorage->PendingSaveColumns.count(entry.first)))
      out.resident_save_holds += chunks.HasResidentTerrainColumn(entry.first);
  return out;
}

bool UWorldPersistence::HasTerrainColumnMetadataOwner(glm::ivec3 ground) const
{
  if(HasTerrainColumnIoOwner(ground))
    return true;
  const auto deferred=QueryColumnMetadataOwnerCell(ColumnMetadataOwnerCell::Deferred,ground);
  if(!deferred||*deferred)return true;
  const auto key=UTerrainRelightQueue::RelightBlockOrigin({ground.x,ground.z});
  return key&&RelightQueue.HasQueuedTerrainRelightOwner(*key);
}

ColumnMetadataOwnerSource UWorldPersistence::ReadColumnMetadataOwnerSource(const UWorld &world,glm::ivec3 ground) const noexcept
{
  ground.y=0;ColumnMetadataOwnerSource out;out.world=&world;out.persistence=this;out.storage=ChunkStorage.get();out.ground=ground;
  const auto &manager=world.BlockWorld.GetChunkManager();out.clock=manager.GetInputRevisionIdentity();out.input_revision=manager.GetInputRevision();
  out.frame=world.GetStreamingFrameEpoch();out.folder_revision=LightFlagStore.GetRevision();
  out.owned_service=WorldContext==&world&&world.Persistence.get()==this&&TerrainIoSourcesWorldKnown;
  out.save_veto_provenance_known=ChunkStorage&&ChunkStorage->PendingSaveSourceBound(AsyncChunkIo.get());
  if(ChunkStorage){out.storage_identity=ChunkStorage->GetKnownAirEvidenceIdentity();out.storage_revision=ChunkStorage->GetKnownAirEvidenceRevision();}
  for(unsigned i=0;i<static_cast<unsigned>(ColumnMetadataOwnerCell::Count);++i)
    if(const auto owner=QueryColumnMetadataOwnerCell(static_cast<ColumnMetadataOwnerCell>(i),ground))
    {out.covered|=1u<<i;if(*owner)out.owners|=1u<<i;}
  const auto key=UTerrainRelightQueue::RelightBlockOrigin({ground.x,ground.z});out.block_origin_representable=bool(key);
  if(key)
  {
    for(unsigned i=0;i<3;++i)if(RelightQueue.RelightMarkers.FindBand(*key,static_cast<RelightBandKind>(i)))out.marker_kinds|=1u<<i;
    if(RelightQueue.RelightMarkers.HasBoundary(*key))out.marker_kinds|=8;
  }
  out.lanes={PendingAsyncColumnLoadSlices.size(),PendingAsyncColumnSaveSlices.size(),
    ChunkStorage?ChunkStorage->PendingSaveColumns.size():0,RelightQueue.DeferredFarRelightColumns.size(),
    RelightQueue.PendingTerrainColumnRelightKeys.size(),RelightQueue.DeferredVisibleDrawGateRelightYBands.size()};
  out.fifo_entries=RelightQueue.PendingTerrainColumnRelights.size()+RelightQueue.PendingTerrainColumnRelightsPriority.size();
  out.markers={RelightQueue.RelightMarkers.MarkerCount(),RelightQueue.RelightMarkers.ColumnCount(),RelightQueue.RelightMarkers.GetAllocationSnapshot().live_bytes};
  return out;
}

bool UWorldPersistence::IsColumnMetadataOwnerSourceCurrent(const UWorld &world,glm::ivec3 ground,
    const ColumnMetadataOwnerSource &source) const noexcept
{
  return source.Known()&&source.Same(ReadColumnMetadataOwnerSource(world,ground));
}

ColumnMetadataQueueBound UWorldPersistence::ReadColumnMetadataQueueBound(const UWorld &world,glm::ivec3 ground) const noexcept
{
  ColumnMetadataQueueBound out;
  out.metadata=ReadColumnMetadataOwnerSource(world,ground);
  out.shared_fifo_limit=UTerrainRelightQueue::kTerrainRelightFifoCapacity;
  out.visible_limit=UTerrainRelightQueue::kVisibleDrawGateRelightTargetLimit;
  out.covered=3;out.bound=true;
  if(!IsColumnMetadataQueueBoundCurrent(world,ground,out))out.bound=false;
  return out;
}

bool UWorldPersistence::IsColumnMetadataQueueBoundCurrent(const UWorld &world,glm::ivec3 ground,
    const ColumnMetadataQueueBound &source) const noexcept
{
  return source.Known()&&source.shared_fifo_limit==UTerrainRelightQueue::kTerrainRelightFifoCapacity&&
      source.visible_limit==UTerrainRelightQueue::kVisibleDrawGateRelightTargetLimit&&
      IsColumnMetadataOwnerSourceCurrent(world,ground,source.metadata);
}

DeferredColumnAdmissionSource UWorldPersistence::ReadDeferredColumnAdmissionSource(const UWorld &world) const noexcept
{
  DeferredColumnAdmissionSource out;out.world=&world;out.persistence=this;
  const auto &manager=world.GetBlockWorld().GetChunkManager();
  out.clock=manager.GetInputRevisionIdentity();out.input_revision=manager.GetInputRevision();
  out.frame=world.GetStreamingFrameEpoch();out.folder_revision=LightFlagStore.GetRevision();
  out.revision=RelightQueue.DeferredColumnAdmissions.GetRevision();
  if(const auto upper=RelightQueue.DeferredColumnAdmissions.ColumnsUpper())out.upper=*upper;
  out.bound=WorldContext==&world&&world.Persistence.get()==this&&TerrainIoSourcesWorldKnown;
  return out;
}

bool UWorldPersistence::IsDeferredColumnAdmissionSourceCurrent(const UWorld &world,const DeferredColumnAdmissionSource &source) const noexcept
{
  return source.ColumnsUpper()&&source.Same(ReadDeferredColumnAdmissionSource(world));
}

MarkerColumnAdmissionSource UWorldPersistence::ReadMarkerColumnAdmissionSource(const UWorld &world) const noexcept
{
  MarkerColumnAdmissionSource out;out.context=ReadDeferredColumnAdmissionSource(world);
  out.context.revision=RelightQueue.RelightMarkers.AdmissionRevision();
  out.context.upper=RelightQueue.RelightMarkers.AdmittedColumnsUpper().value_or(UINT64_MAX);
  out.owner=&RelightQueue.RelightMarkers;out.marker_kinds=RelightQueue.RelightMarkers.MarkerKindLimit();
  return out;
}

bool UWorldPersistence::IsMarkerColumnAdmissionSourceCurrent(const UWorld &world,const MarkerColumnAdmissionSource &source) const noexcept
{
  return source.MarkerEntriesUpper()&&source.Same(ReadMarkerColumnAdmissionSource(world));
}

void UWorldPersistence::PublishDeferredHistoryCeiling(uint64_t ceiling) noexcept
{
  if(RelightQueue.DeferredFarRelightColumns.size()<=ceiling)RelightQueue.DeferredColumnAdmissions.TightenAfterSweep(ceiling);
}

void UWorldPersistence::PublishMarkerHistoryCeiling(uint64_t ceiling) noexcept
{
  RelightQueue.RelightMarkers.CertifyHistoryCeiling(ceiling);
}

ColumnMetadataProducerBound UWorldPersistence::ReadColumnMetadataProducerBound(const UWorld &world,glm::ivec3 ground,glm::ivec3 focus,int radius) const noexcept
{
  ColumnMetadataProducerBound out;
  try
  {
    ground.y=0;
    if(!world.GetStreamingService())return out;
    out.coarse=world.GetStreamingService()->ReadColumnCoarseProducerBound(world,{ground.x,ground.z},focus,radius);out.covered|=1;
    out.queue=ReadColumnMetadataQueueBound(world,ground);out.covered|=2;
    out.deferred=ReadDeferredColumnAdmissionSource(world);out.covered|=4;
    out.markers=ReadMarkerColumnAdmissionSource(world);out.covered|=8;out.bound=true;
    if(!IsColumnMetadataProducerBoundCurrent(world,ground,focus,radius,out))out.bound=false;
  }
  catch(...){out.bound=false;}
  return out;
}

bool UWorldPersistence::IsColumnMetadataProducerBoundCurrent(const UWorld &world,glm::ivec3 ground,glm::ivec3 focus,int radius,
    const ColumnMetadataProducerBound &source) const noexcept
{
  try
  {
    return source.BookkeepingColumnsUpper()&&world.GetStreamingService()&&world.GetStreamingService()->IsColumnCoarseProducerBoundCurrent(world,{ground.x,ground.z},focus,radius,source.coarse)&&
        IsColumnMetadataQueueBoundCurrent(world,ground,source.queue)&&IsDeferredColumnAdmissionSourceCurrent(world,source.deferred)&&
        IsMarkerColumnAdmissionSourceCurrent(world,source.markers);
  }
  catch(...){return false;}
}

ColumnMetadataIoQueueBound UWorldPersistence::ReadColumnMetadataIoQueueBound(const UWorld &world,glm::ivec3 ground) const noexcept
{
  ColumnMetadataIoQueueBound out;
  try
  {
    out.queue=ReadColumnMetadataQueueBound(world,ground);
    out.io=ReadTerrainIoInstallSource(world);out.bound=true;
    if(!IsColumnMetadataIoQueueBoundCurrent(world,ground,out))out.bound=false;
  }
  catch(...){out.bound=false;}
  return out;
}

bool UWorldPersistence::IsColumnMetadataIoQueueBoundCurrent(const UWorld &world,glm::ivec3 ground,
    const ColumnMetadataIoQueueBound &source) const noexcept
{
  try
  {
    return source.IndexedColumnsUpper()&&IsColumnMetadataQueueBoundCurrent(world,ground,source.queue)&&
        IsTerrainIoInstallSourceCurrent(world,source.io);
  }
  catch(...){return false;}
}

int UWorldPersistence::LoadTerrainColumn(glm::ivec3 coord,
                                         UBlockWorld &block_world,
                                         UBlockRegistry &registry,
                                         int max_height, int min_height)
{
  if (!ChunkStorage)
  {
    return 0;
  }
  return ChunkStorage->LoadTerrainColumn(coord, block_world, WorldFolderPath,
                                         registry, max_height, min_height);
}

bool UWorldPersistence::SaveTerrainColumn(glm::ivec3 ground_coord,
                                          UBlockWorld &block_world,
                                          UBlockRegistry &registry,
                                          int max_height, int min_height)
{
  if (!ChunkStorage)
  {
    return false;
  }
  if (block_world.GetChunkManager().HasUnresolvedTerrainColumnRead(
          ground_coord))
  {
    LogWorldColumnSave("blocked_unresolved_disk_read", ground_coord,
                       "world_folder=" + WorldFolderPath, true);
    return false;
  }
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  if (!IsTerrainChunkComplete(block_world, ground_coord, max_height,
                              kNoTerrainChunkSlice, min_height))
  {
    LogWorldColumnSave("blocked_incomplete_terrain", ground_coord,
                       "world_folder=" + WorldFolderPath, true);
    return false;
  }
  if (WorldContext && (WorldContext->IsTerrainColumnQuarantined(ground_coord) ||
                       !PrepareStreamingBlockTable(*WorldContext, ground_coord)))
    return false;
  return ChunkStorage->SaveTerrainColumn(ground_coord, block_world, WorldFolderPath,
                                  registry, max_height, min_height);
}

void UWorldPersistence::RemoveTerrainColumnFromDisk(glm::ivec3 ground_coord,
                                                    int max_height,
                                                    int min_height)
{
  if (!ChunkStorage)
  {
    return;
  }
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  ChunkStorage->RemoveTerrainColumnFromDisk(WorldFolderPath, ground_coord,
                                            max_height, nullptr, min_height);
}

void UWorldPersistence::PreserveIncompleteTerrainColumn(
    UBlockWorld &block_world, glm::ivec3 ground_coord)
{
  if (ground_coord.y != 0)
  {
    ground_coord.y = 0;
  }
  // Incompleteness after reading an existing save is not deletion authority.
  if (!ChunkStorage ||
      ChunkStorage->GetHighestChunkSliceOnDisk(WorldFolderPath, ground_coord) ==
          kNoChunkSliceOnDisk)
    return; // An actual disk miss may still start a new procedural producer.
  block_world.GetChunkManager().MarkTerrainColumnReadUnresolved(ground_coord);
  LogWorldColumnSource("disk", "incomplete_preserved", ground_coord,
                       "world_folder=" + WorldFolderPath);
}

void UWorldPersistence::LoadInitialTerrainColumns(UWorld &world,
                                                  glm::vec3 spawn_point,
                                                  int render_distance_chunks)
{
  if (!ChunkStorage || !world.BlockRegistry)
  {
    return;
  }
  const glm::ivec3 spawn_block = WorldPosToBlock(spawn_point);
  const glm::ivec3 center_chunk = UChunkManager::WorldToChunk(spawn_block);
  const int radius = render_distance_chunks + 1;
  for (int dx = -radius; dx <= radius; ++dx)
  {
    for (int dz = -radius; dz <= radius; ++dz)
    {
      const glm::ivec3 ground(center_chunk.x + dx, 0, center_chunk.z + dz);
      LoadTerrainColumn(ground, world.BlockWorld, *world.BlockRegistry,
                        world.ProceduralTemplate.MaxHeight,
                        world.ProceduralTemplate.MinHeight);
      if (!IsTerrainChunkComplete(
              world.BlockWorld, ground, world.ProceduralTemplate.MaxHeight,
              kNoTerrainChunkSlice, world.ProceduralTemplate.MinHeight))
      {
        PreserveIncompleteTerrainColumn(world.BlockWorld, ground);
      }
    }
  }
}

void UWorldPersistence::LoadUsers(UWorld &world, const std::string &file_name,
                                  const json *staged)
{
  MetadataStore.LoadUsers(world, file_name, staged);
}

void UWorldPersistence::SaveUsers(UWorld &world, const std::string &file_name)
{
  MetadataStore.SaveUsers(world, file_name);
}

void UWorldPersistence::LoadWorldData(UWorld &world,
                                      const std::string &file_name)
{
  MetadataStore.LoadWorldData(world, file_name);
}

void UWorldPersistence::RequestWorldMetadataSave() noexcept
{
  MetadataStore.RequestWorldMetadataSave();
}

std::error_code UWorldPersistence::TickWorldMetadataSave(
    UWorld &world, std::chrono::steady_clock::time_point now)
{
  return MetadataStore.TickWorldMetadataSave(world, WorldFolderPath, now);
}

void UWorldPersistence::ResetBlockIdTable()
{
  MetadataStore.ResetBlockIdTable(ChunkStorage.get());
  ClearAllPersistedColumnSaves();
}

void UWorldPersistence::ApplyBlockIdTable(UWorld &world)
{
  MetadataStore.ApplyBlockIdTable(world, ChunkStorage.get(), WorldFolderPath);
}

void UWorldPersistence::PrepareBlockIdTableForSave(UWorld &world,
                                                   const std::string &folder)
{
  MetadataStore.PrepareBlockIdTableForSave(world, ChunkStorage.get(), folder,
                                           WorldFolderPath);
}

bool UWorldPersistence::PrepareStreamingBlockTable(UWorld &world,
                                                   glm::ivec3 column)
{
  return MetadataStore.PrepareStreamingBlockTable(world, ChunkStorage.get(),
                                                  WorldFolderPath, column);
}

void UWorldPersistence::SuspendWorldMetadataSave() noexcept
{
  MetadataStore.SuspendWorldMetadataSave();
}

void UWorldPersistence::SaveWorldData(UWorld &world,
                                      const std::string &file_name)
{
  MetadataStore.SaveWorldData(world, file_name, WorldFolderPath);
}

MemberCallbackStorageSnapshot UWorldPersistence::InspectStoredLightObserver(bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UWorldPersistence*>(this);
  SetReferenceMemberCallback(out,MemberCallbackCell::LightObserver,ChunkStorage?&ChunkStorage->ObserveLightCapture:nullptr,self.MakeStoredUWorldPersistence0(),0,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
