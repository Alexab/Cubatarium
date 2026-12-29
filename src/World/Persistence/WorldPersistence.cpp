#include "Core/Memory/StlSourceStorage.h"
#include "World/Persistence/WorldPersistence.h"
#include "Core/Platform/Log.h"
#include "World/Persistence/SaveFailurePolicy.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Core/CreaturePersistenceJson.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Player/Player.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Player/User.h"
#include "Creatures/Stats/CreatureStatsJson.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureVisualFactory.h"
#include "Game/ModePolicy.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"
#include "Game/WorldMetadataJson.h"
#include "World/View/IUWorldCameraView.h"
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
#include "World/IO/AtomicWorldFile.h"
#include "World/IO/BlockIdTable.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/IO/ColumnLightFlagReader.h"
#include "World/IO/ColumnLightFlagsWriter.h"
#include "World/Lighting/ChunkLighting.h"
#include "World/Lighting/LightCacheCertificate.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/GridMath.h"
#include <limits>
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnEmergeState.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/ColumnFlowScheduler.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/NearFovWorkPriority.h"
#include "World/Streaming/RelightCaptureQueue.h"
#include "World/Streaming/RelightFifoPolicy.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/WorldColumnRequestId.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <queue>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

#include "World/Environment/EnvironmentConfig.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/View/WorldViewSettings.h"
#include "WorldGen/Core/ProceduralConfigIO.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenSets.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include "World/Persistence/OwnershipSnapshot.h"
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

// The shared FIFO holds at most the default runtime pressure budget, including
// priority work. The visible reserve below owns up to eight additional targets.
constexpr int kTerrainRelightFifoCapacity = 96;
constexpr int kVisibleDrawGateRelightTargetLimit = 8;
constexpr int kVisibleRelightFifoBackpressure = 16 + kVisibleDrawGateRelightTargetLimit;
constexpr auto kDeferredFarRelightAgeServiceDelay =
    std::chrono::milliseconds(1500);
constexpr auto kDeferredFarRelightAgeServiceInterval =
    std::chrono::milliseconds(250);

glm::ivec2 RelightColumnOrigin(glm::ivec2 block_xz)
{
  return glm::ivec2(FloorDiv(block_xz.x, CHUNK_SIZE),
                   FloorDiv(block_xz.y, CHUNK_SIZE)) * CHUNK_SIZE;
}

std::optional<glm::ivec2> RelightBlockOrigin(glm::ivec2 column)
{
  const int64_t x = int64_t(column.x) * CHUNK_SIZE;
  const int64_t z = int64_t(column.y) * CHUNK_SIZE;
  if (x < std::numeric_limits<int>::min() || x > std::numeric_limits<int>::max() ||
      z < std::numeric_limits<int>::min() || z > std::numeric_limits<int>::max())
    return std::nullopt;
  return glm::ivec2(static_cast<int>(x), static_cast<int>(z));
}

// The per-frame mesh census cannot distinguish a newly deferred column from
// one that was admitted and displaced again within the same frame.
void TraceMeshRelight(const UWorld *world, const UTerrainRelightMarkers &markers,
                      glm::ivec2 column, int queued, const char *event,
                      const char *reason, int distance = -1)
{
  static const bool enabled = IsEnvironmentFlagEnabled("CUBATARIUM_MESH_OWNER_TRACE");
  if (!enabled || !world || !world->GetStreamingFrameEpoch())
    return;
  const auto key = RelightBlockOrigin(column);
  const auto kind = key ? markers.VisibleKind(*key) : std::nullopt;
  const auto steady_us = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  CubatariumLogInfo("MeshOwnerRelight",
      "epoch=" + std::to_string(world->GetStreamingFrameEpoch()) +
      " steady_us=" + std::to_string(steady_us) +
      " column=" + std::to_string(column.x) + "," + std::to_string(column.y) +
      " event=" + event + " reason=" + (reason ? reason : "unknown") +
      " fifo=" + std::to_string(queued) +
      " distance=" + std::to_string(distance) +
      " first=" + std::to_string(kind == RelightBandKind::FirstMesh) +
      " draw=" + std::to_string(kind == RelightBandKind::DrawGate) +
      " pending=" + std::to_string(world->IsPendingLightBeforeMesh(column)));
}

int ColumnTopBlockY(const UWorld &world, glm::ivec2 ground_xz, int max_y)
{
  const glm::ivec3 ground(ground_xz.x, 0, ground_xz.y);
  const int top_cy =
      GetHighestNonAirChunkSlice(world.GetBlockWorld(), ground, max_y,
                                 world.GetProceduralSettings().MinHeight);
  if (top_cy == kNoTerrainChunkSlice)
  {
    return -1;
  }
  return std::min(max_y, (top_cy + 1) * CHUNK_SIZE - 1);
}

bool ColumnSurfaceBandNeedsRelight(const UWorld &world, glm::ivec2 ground_xz,
                                   int band_min, int band_max)
{
  const UWorldMeshService &mesh = world.GetMeshService();
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
    if (!mesh.HasGreedyMesh(coord))
    {
      continue;
    }
    if (mesh.GetCache().ChunkHasFullyDarkFace(coord))
    {
      return true;
    }
  }
  return world.IsPendingLightBeforeMesh(ground_xz);
}

// Only inspect faces after checking current coverage of this exact band.
// Coarse Empty/LitReady and an absent mesh cannot certify disk light.
bool CoveredBandHasUnsettledOrStaleDarkFace(const UWorld &world,
                                            glm::ivec2 ground_xz,
                                            int band_min, int band_max)
{
  // A zero-light face is not automatically stale (caves and shaded faces are
  // common). Keep relight work while that slice is unsettled, or when the
  // current light field proves the baked dark face stale.
  const UWorldMeshService &mesh = world.GetMeshService();
  const int cy0 = FloorDiv(band_min, CHUNK_SIZE);
  const int cy1 = FloorDiv(band_max, CHUNK_SIZE);
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
    if (!mesh.HasGreedyMesh(coord) ||
        !mesh.GetCache().ChunkHasFullyDarkFace(coord))
    {
      continue;
    }
    if (!world.HasCurrentChunkSliceLightSettlement(coord) ||
        mesh.GetCache().ChunkHasStaleDarkFaces(coord, world.GetBlockWorld()))
    {
      return true;
    }
  }
  return world.IsPendingLightBeforeMesh(ground_xz);
}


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
    : WorldContext(world_context)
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
        " revision=" + std::to_string(LightCompleteRevision);
    CubatariumLogInfo("WorldColumnSave", message);
  }

  if (ChunkStorage)
    for (const auto &pending : PendingAsyncColumnSaveSlices)
      ChunkStorage->ClearColumnSavePending(pending.first);
  PendingAsyncColumnSaveSlices.clear();
  WorldFolderPath = path;
  BoundBlockCatalog.reset();
  WorldMetadataRetryAt = {};
  ReadFailureEditCell.reset();
  ReadFailureRecoverySaveDemand.reset();
  ReadFailureRecoverySaveRequested = false;
  FailedColumnRetryAfter.clear();
  UnloadSaveReceipts.clear();
  PendingSectionLightRestores.Clear();
  ResetLightCompleteColumns();
  LightCompleteSignature.clear();
  LightCompleteDirty = false;
  LightCompleteLoaded = false;
  ++LightCompleteRevision;
  LightCompleteSaveFailures = 0;
  LightCompleteSaveRetryAt = {};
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
  WorldMetadataRetryAt = {};
  ReadFailureEditCell.reset();
  ReadFailureRecoverySaveDemand.reset();
  ReadFailureRecoverySaveRequested = false;
  FailedColumnRetryAfter.clear();
  UnloadSaveReceipts.clear();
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
  const auto &signature = CurrentLightCacheSignature();
  return !signature.empty() && signature == LightCompleteSignature &&
         LightCompleteColumns.count(ground_xz) != 0 && WorldContext &&
         WorldContext->HasCurrentColumnLightCoverage(
             ground_xz, WorldContext->ProceduralTemplate.MinHeight,
             WorldContext->ProceduralTemplate.MaxHeight);
}

const std::string &UWorldPersistence::CurrentLightCacheSignature() const
{
  static const std::string unavailable;
  if (!WorldContext || !WorldContext->BlockRegistry)
    return unavailable;
  const auto catalog =
      WorldContext->BlockRegistry->GetDefinitionsCatalogSnapshot();
  if (!catalog)
    return unavailable;
  const auto &profile = WorldContext->BlockWorld.GetVerticalProfile();
  const int mode = static_cast<int>(WorldContext->GetRenderSettings().Lighting);
  if (catalog != LightSignatureCatalog || profile.MinY != LightSignatureMinY ||
      profile.MaxY != LightSignatureMaxY || mode != LightSignatureMode)
  {
    CachedExpectedLightSignature =
        MakeLightCacheSignature(profile, *catalog, mode);
    LightSignatureCatalog = catalog;
    LightSignatureMinY = profile.MinY;
    LightSignatureMaxY = profile.MaxY;
    LightSignatureMode = mode;
  }
  return CachedExpectedLightSignature;
}

bool UWorldPersistence::EnsureLightCacheSignatureCurrent()
{
  const auto &signature = CurrentLightCacheSignature();
  if (signature.empty())
    return false;
  if (LightCompleteSignature != signature)
  {
    ResetLightCompleteColumns();
    LightCompleteSignature = signature;
    LightCompleteDirty = true;
    ++LightCompleteRevision;
  }
  return true;
}

void UWorldPersistence::SetColumnLightComplete(glm::ivec2 ground_xz,
                                               bool complete,
                                               const char *reason)
{
  if (complete)
  {
    // A partial band, transient result or mesh handoff cannot certify a
    // persisted whole-column flag.
    if (!WorldContext ||
        !WorldContext->HasCurrentColumnLightCoverage(
            ground_xz, WorldContext->ProceduralTemplate.MinHeight,
            WorldContext->ProceduralTemplate.MaxHeight))
      return;
    if (!EnsureLightCacheSignatureCurrent())
      return;
    if (LightCompleteColumns.insert(ground_xz).second)
    {
      LightCompleteDirty = true;
      ++LightCompleteRevision;
      if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
      {
        CubatariumLogInfo(
            "RelightAudit",
            "light_flags event=set column=(" + std::to_string(ground_xz.x) +
                "," + std::to_string(ground_xz.y) +
                ") reason=" + std::string(reason ? reason : "unspecified") +
                " revision=" + std::to_string(LightCompleteRevision));
      }
    }
  }
  else
  {
    ClearColumnLightComplete(ground_xz, reason ? reason : "set_incomplete");
  }
}

void UWorldPersistence::ClearColumnLightComplete(glm::ivec2 ground_xz,
                                                 const char *reason)
{
  if (LightCompleteColumns.erase(ground_xz) > 0)
  {
    LightCompleteDirty = true;
    ++LightCompleteRevision;
    if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
    {
      CubatariumLogInfo(
          "RelightAudit",
          "light_flags event=clear column=(" + std::to_string(ground_xz.x) +
              "," + std::to_string(ground_xz.y) +
              ") reason=" + std::string(reason ? reason : "unspecified") +
              " revision=" + std::to_string(LightCompleteRevision));
    }
  }
}

void UWorldPersistence::ResetLightCompleteColumns()
{
  LightCompleteColumns.clear();
  // Retire the previous binding's high-water bucket array. The cleared set
  // can still be reused if the replacement empty table cannot be allocated.
  if (LightCompleteColumns.bucket_count() > 8)
  {
    try { decltype(LightCompleteColumns){}.swap(LightCompleteColumns); }
    catch (const std::bad_alloc &) {}
  }
}

void UWorldPersistence::LoadColumnLightFlags()
{
  ResetLightCompleteColumns();
  LightCompleteSignature.clear();
  LightCompleteDirty = false;
  LightCompleteLoaded = true;
  const bool audit = IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  const auto log_load = [&](const char *outcome)
  {
    if (audit)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "light_flags event=load outcome=" + std::string(outcome) +
              " world=" + WorldFolderPath +
              " complete_n=" + std::to_string(LightCompleteColumns.size()));
    }
  };
  if (WorldFolderPath.empty())
  {
    log_load("empty_world_path");
    return;
  }
  const std::string path = WorldFolderPath + "/column_light.json";
  if (!std::filesystem::exists(path))
  {
    log_load("missing");
    return;
  }
  try
  {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
    {
      log_load("open_failed");
      return;
    }
    auto signature = CurrentLightCacheSignature();
    switch (ReadColumnLightFlags(file, signature, LightCompleteColumns))
    {
    case ColumnLightFlagRead::Loaded:
      LightCompleteSignature.swap(signature);
      log_load("loaded");
      break;
    case ColumnLightFlagRead::InvalidDocument:
      log_load("parse_failed");
      break;
    case ColumnLightFlagRead::Incompatible:
      log_load("signature_or_schema_mismatch");
      break;
    }
  }
  catch (const std::bad_alloc &)
  {
    // The staged set was never published. Normal lighting still runs.
  }
}

void UWorldPersistence::SaveColumnLightFlagsIfDirty(
    double *snapshot_ms, double *enqueue_ms, std::size_t *complete_columns_n,
    uint64_t *saved_revision)
{
  if (!EnsureLightCacheSignatureCurrent())
    return;
  if (!LightCompleteDirty || WorldFolderPath.empty() ||
      LightCompleteSaveInFlight ||
      std::chrono::steady_clock::now() < LightCompleteSaveRetryAt)
  {
    return;
  }

  EnsureChunkIoInitialized();
  if (!AsyncChunkIo)
  {
    return;
  }

  auto credit = AsyncChunkIo->ReserveFlagSave();
  if (!credit)
    return;
  const auto snapshot_started = std::chrono::steady_clock::now();
  std::vector<glm::ivec2> complete_columns;
  complete_columns.reserve(LightCompleteColumns.size());
  for (const glm::ivec2 &col : LightCompleteColumns)
  {
    complete_columns.push_back(col);
  }
  if (snapshot_ms)
  {
    *snapshot_ms = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - snapshot_started)
                       .count();
  }
  if (complete_columns_n)
  {
    *complete_columns_n = complete_columns.size();
  }
  std::string folder = WorldFolderPath;
  const auto revision = LightCompleteRevision;
  const auto count = complete_columns.size();
  const auto enqueue_started = std::chrono::steady_clock::now();
  AsyncChunkIo->QueueColumnLightFlagsSave(std::move(credit), folder, revision,
      std::move(complete_columns), LightCompleteSignature);
  LightCompleteSaveWorldFolder = std::move(folder);
  LightCompleteSaveRevision = revision;
  if (saved_revision)
  {
    *saved_revision = LightCompleteSaveRevision;
  }
  LightCompleteSaveInFlight = true;
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    CubatariumLogInfo(
        "RelightAudit",
        "light_flags event=save_queued world=" + LightCompleteSaveWorldFolder +
            " revision=" + std::to_string(LightCompleteSaveRevision) +
            " complete_n=" + std::to_string(count));
  }
  if (enqueue_ms)
  {
    *enqueue_ms = std::chrono::duration<double, std::milli>(
                      std::chrono::steady_clock::now() - enqueue_started)
                      .count();
  }
}

uint64_t UWorldPersistence::WriteSessionLightFlags(const std::string &folder)
{
  const bool signature_current = EnsureLightCacheSignatureCurrent();
  if (!LightCompleteDirty)
    return LightCompleteRevision;
  if (!signature_current || LightCompleteSaveInFlight)
    throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again),
                            "Current light settings are not ready to save");
  const auto path = std::filesystem::path(folder) / "column_light.json";
  const auto escaped_signature = json(LightCompleteSignature).dump();
  std::array<char, kFlagRowBufferBytes> row;
  const auto error = WriteWorldFileAtomically(path, [&](std::ostream &file) {
    StreamColumnLightFlags(file, LightCompleteColumns, escaped_signature, row);
  }, WorldFileDurability::Flushed);
  if (error)
    throw std::filesystem::filesystem_error("Cannot save column light metadata", path, error);
  return LightCompleteRevision;
}

bool UWorldPersistence::SessionLightFlagsCurrent(uint64_t revision) const noexcept
{
  return revision == LightCompleteRevision && !LightCompleteSaveInFlight;
}

void UWorldPersistence::AcknowledgeSessionLightFlags(uint64_t revision) noexcept
{
  if (SessionLightFlagsCurrent(revision))
  {
    LightCompleteDirty = false;
    LightCompleteSaveFailures = 0;
    LightCompleteSaveRetryAt = {};
  }
}

void UWorldPersistence::ProcessColumnLightFlagSaveResults(
    double *queue_mutex_wait_ms, double *queue_mutex_held_ms,
    std::size_t *result_count, AsyncChunkIoTickMetrics *tick_metrics)
{
  if (queue_mutex_wait_ms)
  {
    *queue_mutex_wait_ms = 0.0;
  }
  if (queue_mutex_held_ms)
  {
    *queue_mutex_held_ms = 0.0;
  }
  if (result_count)
  {
    *result_count = 0;
  }
  if (!AsyncChunkIo)
  {
    return;
  }
  std::vector<AsyncColumnLightFlagsSaveResult> results =
      AsyncChunkIo->DrainColumnLightFlagsSaves(queue_mutex_wait_ms,
                                               queue_mutex_held_ms);
  AsyncChunkIo->ObserveReturnedStorage(AsyncIoJobKind::Flags, {nullptr, nullptr, &results});
  if (result_count)
  {
    *result_count = results.size();
  }
  for (AsyncColumnLightFlagsSaveResult &result : results)
  {
    if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
    {
      CubatariumLogInfo(
          "RelightAudit",
          "light_flags event=save_result outcome=" +
              std::string(result.success ? "success" : "failure") +
              " world=" + result.worldFolder +
              " revision=" + std::to_string(result.revision) +
              " current_revision=" + std::to_string(LightCompleteRevision) +
              " queue_wait_ms=" + std::to_string(result.worker_queue_wait_ms) +
              " worker_ms=" + std::to_string(result.worker_service_ms) +
              (result.error.empty() ? "" : " error=" + result.error));
    }
    if (tick_metrics)
    {
      tick_metrics->light_flags_last_result_revision = result.revision;
      tick_metrics->light_flags_last_result_success = result.success ? 1 : 0;
      tick_metrics->light_flags_worker_queue_wait_ms =
          result.worker_queue_wait_ms;
      tick_metrics->light_flags_worker_service_ms = result.worker_service_ms;
    }
    if (!LightCompleteSaveInFlight || result.worldFolder != LightCompleteSaveWorldFolder ||
        result.revision != LightCompleteSaveRevision)
      continue;
    LightCompleteSaveInFlight = false;
    LightCompleteSaveWorldFolder.clear();
    LightCompleteSaveRevision = 0;
    LightCompleteSaveRetryAt = {};

    if (result.success)
    {
      AsyncChunkIo->NoteTerrainStorageConsumed(AsyncIoJobKind::Flags, result.revision, glm::ivec3(0));
      LightCompleteSaveFailures = 0;
      if (result.worldFolder == WorldFolderPath &&
          result.revision == LightCompleteRevision)
      {
        LightCompleteDirty = false;
      }
      continue;
    }

    if (result.worldFolder == WorldFolderPath)
    {
      LightCompleteDirty = true;
      ++LightCompleteSaveFailures;
      const unsigned int exponent =
          std::min<unsigned int>(LightCompleteSaveFailures - 1, 6);
      const auto retry_delay = std::chrono::milliseconds(
          std::min<int>(30000, 250 * (1 << exponent)));
      LightCompleteSaveRetryAt = std::chrono::steady_clock::now() + retry_delay;
    }
  }
}

bool UWorldPersistence::FlushColumnLightFlagsForWorldSwitch()
{
  if (!LightCompleteDirty || WorldFolderPath.empty())
  {
    return true;
  }
  EnsureChunkIoInitialized();
  if (!AsyncChunkIo)
  {
    return false;
  }

  constexpr auto kFlushTimeout = std::chrono::seconds(10);
  const auto deadline = std::chrono::steady_clock::now() + kFlushTimeout;
  while (std::chrono::steady_clock::now() < deadline)
  {
    ProcessColumnLightFlagSaveResults();
    SaveColumnLightFlagsIfDirty();
    if (!LightCompleteDirty && !LightCompleteSaveInFlight)
    {
      return true;
    }

    const auto now = std::chrono::steady_clock::now();
    if (LightCompleteSaveInFlight || AsyncChunkIo->GetOutstandingFlagSaveCount())
    {
      const auto remaining =
          std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
      (void)AsyncChunkIo->WaitForColumnLightFlagsSaveIdleFor(
          std::min(remaining, std::chrono::milliseconds(100)));
    }
    else if (LightCompleteSaveRetryAt > now)
    {
      const auto remaining =
          std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
      const auto retry_wait =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              LightCompleteSaveRetryAt - now);
      std::this_thread::sleep_for(std::min(
          remaining, std::min(retry_wait, std::chrono::milliseconds(100))));
    }
  }
  ProcessColumnLightFlagSaveResults();
  return !LightCompleteDirty && !LightCompleteSaveInFlight;
}

void UWorldPersistence::EnqueueTerrainColumnRelight(int world_x, int world_z,
                                                    const bool priority,
                                                    int min_y, int max_y,
                                                    const char *producer,
                                                    UWorld *world_context)
{
  EnqueueTerrainColumnRelightImpl(world_x, world_z, priority, min_y, max_y,
                                  /*visible_admission=*/false, producer,
                                  world_context);
}

void UWorldPersistence::EnqueueBoundaryDependencyRelight(UWorld &world,
                                                         int world_x,
                                                         int world_z, int min_y,
                                                         int max_y)
{
  const glm::ivec2 ground_xz(FloorDiv(world_x, CHUNK_SIZE),
                             FloorDiv(world_z, CHUNK_SIZE));
  const glm::ivec2 world_key(ground_xz.x * CHUNK_SIZE,
                             ground_xz.y * CHUNK_SIZE);
  RelightMarkers.MarkBoundary(world_key);

  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const int distance = std::max(std::abs(ground_xz.x - focus.x),
                                std::abs(ground_xz.y - focus.z));
  // Direct neighbors near the active view need prompt repair. Far work still
  // uses the normal bounded FIFO/deferred path.
  const bool priority = distance <= 1;
  EnqueueTerrainColumnRelightImpl(
      world_key.x, world_key.y, priority, min_y, max_y,
      /*visible_admission=*/false, "boundary_dependency", &world);
}

void UWorldPersistence::TraceDeniedRelightAdmission(
    glm::ivec2 ground_xz, int min_y, int max_y, UWorld *world_context,
    const char *producer, int fifo_n, int horiz, glm::ivec2 key, bool priority)
{
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    int loaded_slices = 0;
    int settled_slices = 0;
    int pending_slices = 0;
    int audit_min_y = -1;
    int audit_max_y = -1;
    bool band_needs_relight = false;
    std::string dark_face_cy;
    std::string unsettled_dark_face_cy;
    std::string stale_dark_face_checked_cy;
    std::string stale_dark_face_witness;
    bool pending_column = false;
    bool lit_ready = false;
    if (world_context)
    {
      pending_column = world_context->IsPendingLightBeforeMesh(ground_xz);
      lit_ready = world_context->IsColumnLitReady(
          glm::ivec3(ground_xz.x, 0, ground_xz.y));
      const int world_min_y = world_context->ProceduralTemplate.MinHeight;
      const int world_max_y = world_context->ProceduralTemplate.MaxHeight;
      audit_min_y = std::clamp(min_y, world_min_y, world_max_y);
      const int requested_max_y = max_y >= audit_min_y ? max_y : world_max_y;
      audit_max_y = std::clamp(requested_max_y, audit_min_y, world_max_y);
      const auto deferred = DeferredFarRelightColumns.find(ground_xz);
      if (deferred != DeferredFarRelightColumns.end())
      {
        const int deferred_min_y =
            std::clamp(deferred->second.y_band.x, world_min_y, world_max_y);
        const int deferred_max_y = deferred->second.y_band.y >= deferred_min_y
                                       ? std::clamp(deferred->second.y_band.y,
                                                    deferred_min_y, world_max_y)
                                       : world_max_y;
        audit_min_y = std::min(audit_min_y, deferred_min_y);
        audit_max_y = std::max(audit_max_y, deferred_max_y);
      }
      band_needs_relight =
          !world_context->HasCurrentColumnLightCoverage(ground_xz, audit_min_y, audit_max_y) ||
          CoveredBandHasUnsettledOrStaleDarkFace(*world_context, ground_xz,
                                                 audit_min_y, audit_max_y);
      const int min_cy = FloorDiv(audit_min_y, CHUNK_SIZE);
      const int max_cy = FloorDiv(audit_max_y, CHUNK_SIZE);
      const UChunkManager &chunks = world_context->BlockWorld.GetChunkManager();
      const UWorldMeshService &mesh = world_context->GetMeshService();
      for (int cy = min_cy; cy <= max_cy; ++cy)
      {
        const glm::ivec3 coord(ground_xz.x, cy, ground_xz.y);
        if (chunks.GetChunk(coord))
        {
          ++loaded_slices;
          if (world_context->HasCurrentChunkSliceLightSettlement(coord))
          {
            ++settled_slices;
          }
          if (world_context->IsPendingLightBeforeMeshSlice(coord))
          {
            ++pending_slices;
          }
        }
        if (mesh.HasGreedyMesh(coord) &&
            mesh.GetCache().ChunkHasFullyDarkFace(coord))
        {
          if (!dark_face_cy.empty())
          {
            dark_face_cy += ",";
          }
          dark_face_cy += std::to_string(cy);
          if (!world_context->HasCurrentChunkSliceLightSettlement(coord))
          {
            if (!unsettled_dark_face_cy.empty())
            {
              unsettled_dark_face_cy += ",";
            }
            unsettled_dark_face_cy += std::to_string(cy);
          }
          else
          {
            if (!stale_dark_face_checked_cy.empty())
            {
              stale_dark_face_checked_cy += ",";
            }
            stale_dark_face_checked_cy += std::to_string(cy);
            UChunkMeshCache::StaleDarkWitness witness{};
            if (mesh.GetCache().ChunkHasStaleDarkFaces(
                    coord, world_context->GetBlockWorld(), &witness))
            {
              if (!stale_dark_face_witness.empty())
              {
                stale_dark_face_witness += ",";
              }
              stale_dark_face_witness +=
                  std::to_string(cy) + "@" +
                  std::to_string(witness.sampled_block.x) + "," +
                  std::to_string(witness.sampled_block.y) + "," +
                  std::to_string(witness.sampled_block.z);
            }
          }
        }
      }
    }
    CubatariumLogInfo(
        "RelightAudit",
        "relight_fifo event=deny source=" +
            std::string(producer ? producer : "unspecified") + " column=(" +
            std::to_string(ground_xz.x) + "," + std::to_string(ground_xz.y) +
            ") block_key=(" + std::to_string(key.x) + "," +
            std::to_string(key.y) + ") band=" + std::to_string(min_y) + ":" +
            std::to_string(max_y) + " priority=" + std::to_string(priority) +
            " horiz=" + std::to_string(horiz) +
            " fifo_n=" + std::to_string(fifo_n) + " priority_n=" +
            std::to_string(PendingTerrainColumnRelightsPriority.size()) +
            " deferred_far_n=" +
            std::to_string(DeferredFarRelightColumns.size()) +
            " world_state=" + (world_context ? "available" : "unavailable") +
            " pending_column=" + std::to_string(pending_column) +
            " lit_ready=" + std::to_string(lit_ready) +
            " loaded_slices=" + std::to_string(loaded_slices) +
            " settled_slices=" + std::to_string(settled_slices) +
            " pending_slices=" + std::to_string(pending_slices) +
            " audit_band=" + std::to_string(audit_min_y) + ":" +
            std::to_string(audit_max_y) + " band_needs=" +
            std::to_string(band_needs_relight) + " dark_face_cy=" +
            (dark_face_cy.empty() ? std::string("none") : dark_face_cy) +
            " unsettled_dark_face_cy=" +
            (unsettled_dark_face_cy.empty() ? std::string("none")
                                            : unsettled_dark_face_cy) +
            " stale_dark_face_checked_cy=" +
            (stale_dark_face_checked_cy.empty() ? std::string("none")
                                                : stale_dark_face_checked_cy) +
            " stale_dark_face=" +
            (stale_dark_face_witness.empty() ? std::string("none")
                                             : stale_dark_face_witness));
  }
}

void UWorldPersistence::EnqueueTerrainColumnRelightImpl(
    int world_x, int world_z, const bool priority, int min_y, int max_y,
    const bool visible_admission, const char *producer, UWorld *world_context)
{
  // Block-space key → column xz for light_complete invalidation.
  const glm::ivec2 ground_xz(FloorDiv(world_x, CHUNK_SIZE),
                             FloorDiv(world_z, CHUNK_SIZE));
  const glm::ivec2 key = ground_xz * CHUNK_SIZE;
  const bool audit_admission =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  const auto log_queue_request = [&](const char *outcome)
  {
    if (!audit_admission)
    {
      return;
    }
    int horiz = 0;
    if (RelightFifoTrimFocusValid)
    {
      horiz = std::max(std::abs(ground_xz.x - RelightFifoTrimFocusCx),
                       std::abs(ground_xz.y - RelightFifoTrimFocusCz));
    }
    int priority_index = -1;
    int fifo_index = -1;
    for (size_t i = 0; i < PendingTerrainColumnRelightsPriority.size(); ++i)
    {
      if (PendingTerrainColumnRelightsPriority[i] == key)
      {
        priority_index = static_cast<int>(i);
        break;
      }
    }
    for (size_t i = 0; i < PendingTerrainColumnRelights.size(); ++i)
    {
      if (PendingTerrainColumnRelights[i] == key)
      {
        fifo_index = static_cast<int>(i);
        break;
      }
    }
    const char *queue =
        priority_index >= 0 ? "priority" : (fifo_index >= 0 ? "fifo" : "none");
    const int queue_index = priority_index >= 0 ? priority_index : fifo_index;
    const auto queued_band = RelightMarkers.FindBand(key, RelightBandKind::Queued);
    const bool pending_light =
        world_context && world_context->IsPendingLightBeforeMesh(ground_xz);
    const bool lit_ready =
        world_context && world_context->IsColumnLitReady(
                             glm::ivec3(ground_xz.x, 0, ground_xz.y));
    CubatariumLogInfo(
        "RelightAudit",
        "relight_admission event=queue_request outcome=" +
            std::string(outcome ? outcome : "unspecified") +
            " source=" + std::string(producer ? producer : "unspecified") +
            " column=(" + std::to_string(ground_xz.x) + "," +
            std::to_string(ground_xz.y) + ") block_key=(" +
            std::to_string(key.x) + "," + std::to_string(key.y) +
            ") requested_band=" + std::to_string(min_y) + ":" +
            std::to_string(max_y) + " queued_band=" +
            (queued_band ? std::to_string(queued_band->x) + ":" +
                               std::to_string(queued_band->y)
                             : std::string("none")) +
            " priority=" + std::to_string(priority) +
            " visible=" + std::to_string(visible_admission) +
            " fifo_n=" + std::to_string(GetPendingTerrainColumnRelightCount()) +
            " horiz=" + std::to_string(horiz) + " keyed=" +
            std::to_string(PendingTerrainColumnRelightKeys.count(key)) +
            " queue=" + queue + " queue_index=" + std::to_string(queue_index) +
            " deferred_far=" +
            std::to_string(DeferredFarRelightColumns.count(ground_xz)) +
            " pending=" + std::to_string(pending_light) +
            " lit_ready=" + std::to_string(lit_ready));
  };
  // Apply the settled/no-op guard before FIFO admission, not only when the
  // queue is full. Otherwise normal-capacity producers can repeatedly capture
  // an already-lit column and create self-sustaining relight churn.
  if (!visible_admission && world_context &&
      !RelightMarkers.HasBoundary(key) &&
      PendingTerrainColumnRelightKeys.count(key) == 0)
  {
    const int world_min_y = world_context->ProceduralTemplate.MinHeight;
    const int world_max_y = world_context->ProceduralTemplate.MaxHeight;
    int no_op_min_y = std::clamp(min_y, world_min_y, world_max_y);
    const int requested_max_y = max_y >= no_op_min_y ? max_y : world_max_y;
    int no_op_max_y = std::clamp(requested_max_y, no_op_min_y, world_max_y);
    const auto deferred = DeferredFarRelightColumns.find(ground_xz);
    if (deferred != DeferredFarRelightColumns.end())
    {
      const int deferred_min_y =
          std::clamp(deferred->second.y_band.x, world_min_y, world_max_y);
      const int deferred_max_y = deferred->second.y_band.y >= deferred_min_y
                                     ? std::clamp(deferred->second.y_band.y,
                                                  deferred_min_y, world_max_y)
                                     : world_max_y;
      no_op_min_y = std::min(no_op_min_y, deferred_min_y);
      no_op_max_y = std::max(no_op_max_y, deferred_max_y);
    }

    const bool pending_light =
        world_context->IsPendingLightBeforeMesh(ground_xz);
    const bool column_lit_ready = !pending_light &&
        world_context->HasCurrentColumnLightCoverage(ground_xz, no_op_min_y, no_op_max_y);
    const bool band_needs_relight = column_lit_ready &&
        CoveredBandHasUnsettledOrStaleDarkFace(*world_context, ground_xz,
                                               no_op_min_y, no_op_max_y);
    if (ShouldSkipNoOpTerrainRelightEnqueue(pending_light, column_lit_ready,
                                            band_needs_relight))
    {
      ++world_context->GetPhysicsTelemetryMutable().RelightSkippedNoOpEnqueueN;
      const bool cleared_deferred = deferred != DeferredFarRelightColumns.end();
      if (cleared_deferred)
      {
        ClearDeferredFarRelightColumn(ground_xz, "already_satisfied");
      }
      if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
      {
        CubatariumLogInfo(
            "RelightAudit",
            "relight_admission event=noop_skip source=" +
                std::string(producer ? producer : "unspecified") + " column=(" +
                std::to_string(ground_xz.x) + "," +
                std::to_string(ground_xz.y) +
                ") band=" + std::to_string(no_op_min_y) + ":" +
                std::to_string(no_op_max_y) +
                " pending=" + std::to_string(pending_light) +
                " lit_ready=" + std::to_string(column_lit_ready) +
                " band_needs=" + std::to_string(band_needs_relight) +
                " cleared_deferred=" + std::to_string(cleared_deferred));
      }
      return;
    }
  }
  // Phase 5.7R5: unified FIFO admit — new enqueues outside nh≤1 blocked under
  // BP. Already-keyed columns may still Promote (drain-owner / pin repair).
  const bool is_pin = ShouldProtectRelightFifoPinKey(
      ground_xz.x, ground_xz.y, RelightFifoPinValid, RelightFifoPinCx,
      RelightFifoPinCz);
  const bool force_priority =
      priority || ShouldForcePinColumnPriority(is_pin, RelightEnqueueMissHoriz_,
                                               RelightEnqueueWitnessHoldN_);
  if (PendingTerrainColumnRelightKeys.count(key) == 0)
  {
    const int fifo_n = static_cast<int>(PendingTerrainColumnRelightKeys.size());
    int horiz = 0;
    if (RelightFifoTrimFocusValid)
    {
      horiz = std::max(std::abs(ground_xz.x - RelightFifoTrimFocusCx),
                       std::abs(ground_xz.y - RelightFifoTrimFocusCz));
    }
    const bool fifo_backpressured =
        !ShouldAdmitRelightFifoEnqueue(fifo_n, horiz);
    const bool saturated_pin = is_pin && force_priority &&
        fifo_n >= kTerrainRelightFifoCapacity;
    if (!visible_admission && fifo_backpressured && !saturated_pin)
    {
      // A prior denial already retained this exact work in DeferredFar. While
      // the same pressure rule still blocks it, repeated producers must merge
      // their coverage into that durable owner instead of re-running the
      // denial path every frame. DeferredFar is serviced before producers on
      // the next capture tick; visible admissions bypass this coalescing path.
      const auto deferred_owner = DeferredFarRelightColumns.find(ground_xz);
      if (deferred_owner != DeferredFarRelightColumns.end())
      {
        // DeferredFar is only an in-memory retry owner. If the process exits
        // before it is serviced, disk must not claim this column's light is
        // complete and let a later load trust a stale lightmap.
        ClearColumnLightComplete(ground_xz, "relight_deferred_backpressure");
        DeferFarRelightColumn(ground_xz, min_y, max_y, priority,
                              "deferred_owner_backpressure");
        if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
        {
          const auto merged = DeferredFarRelightColumns.find(ground_xz);
          const glm::ivec2 band = merged != DeferredFarRelightColumns.end()
                                      ? merged->second.y_band
                                      : glm::ivec2(min_y, max_y);
          CubatariumLogInfo(
              "RelightAudit",
              "relight_admission event=deferred_owner_skip source=" +
                  std::string(producer ? producer : "unspecified") +
                  " column=(" + std::to_string(ground_xz.x) + "," +
                  std::to_string(ground_xz.y) + ") fifo_n=" +
                  std::to_string(fifo_n) + " horiz=" + std::to_string(horiz) +
                  " band=" + std::to_string(band.x) + ":" +
                  std::to_string(band.y));
        }
        return;
      }

      // A reserved first mesh already owns its complete Y interval. Promotion
      // merges that interval into the FIFO, and expiry or displacement moves
      // it to DeferredFar. Repeated producers must not create another owner
      // between visible retries. Keep boundary and draw-gate work independent.
      if (const auto visible = DeferredVisibleDrawGateRelightYBands.find(key);
          visible != DeferredVisibleDrawGateRelightYBands.end() &&
          !is_pin && min_y <= max_y && visible->second.x <= min_y &&
          visible->second.y >= max_y && !RelightMarkers.HasBoundary(key) &&
          RelightMarkers.FindBand(key, RelightBandKind::FirstMesh) &&
          !RelightMarkers.FindBand(key, RelightBandKind::DrawGate))
      {
        ClearColumnLightComplete(ground_xz, "relight_deferred_backpressure");
        log_queue_request("covered_by_visible_first_mesh");
        return;
      }

      TraceDeniedRelightAdmission(ground_xz, min_y, max_y, world_context,
                                  producer, fifo_n, horiz, key, priority);
      // A FIFO admission denial is backpressure, not completion. Keep the
      // exact column/band in DeferredFar so PendingLight cannot outlive every
      // executable or retryable in-memory owner.
      // The retry record itself is not persisted, so also invalidate the disk
      // light-complete bit before returning from this admission path.
      ClearColumnLightComplete(ground_xz, "relight_deferred_backpressure");
      DeferFarRelightColumn(ground_xz, min_y, max_y, priority,
                            "fifo_admission_denied");
      return;
    }
    if (fifo_n >= kTerrainRelightFifoCapacity)
    {
      const bool can_replace = !visible_admission && force_priority &&
          (is_pin || (RelightFifoTrimFocusValid && horiz <= 1));
      if (!can_replace ||
          EvictFarthestTerrainRelight(
              {ground_xz.x, 0, ground_xz.y}, RelightFifoTrimProtectHoriz(),
              {}, "fifo_capacity_replacement") < 0)
      {
        ClearColumnLightComplete(ground_xz, "relight_fifo_capacity");
        DeferFarRelightColumn(ground_xz, min_y, max_y, force_priority,
                              "fifo_capacity_deferred");
        log_queue_request("fifo_capacity_deferred");
        return;
      }
    }
  }
  ClearColumnLightComplete(ground_xz, "relight_enqueued");
  if (max_y >= min_y)
  {
    auto &band = RelightMarkers.EnsureBand(key, RelightBandKind::Queued, glm::ivec2{});
    if (PendingTerrainColumnRelightKeys.count(key) == 0)
    {
      band = glm::ivec2(min_y, max_y);
    }
    else
    {
      band.x = std::min(band.x, min_y);
      band.y = std::max(band.y, max_y);
    }
  }
  if (!PendingTerrainColumnRelightKeys.insert(key).second)
  {
    // Already keyed: promote-from-far or repair Keys-without-deque ghosts.
    // Always run Promote so non-priority requeues cannot leave ghosts stuck
    // (those blocked MarkRelit forever with pending_light≈30, relight_drain≈0).
    PromoteTerrainColumnRelight(key);
    log_queue_request("coalesced");
    return;
  }
  if (force_priority)
  {
    if (is_pin)
    {
      PendingTerrainColumnRelightsPriority.insert(
          PendingTerrainColumnRelightsPriority.begin(), key);
      ++RelightFifoPriorityInsertN;
    }
    else
    {
      PendingTerrainColumnRelightsPriority.push_back(key);
    }
  }
  else
  {
    PendingTerrainColumnRelights.push_back(key);
  }
  const int soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
  // Bound far FIFO growth: drop oldest far entries (priority deque untouched).
  // P1: never pop the pinned miss / hold key — scan for the next victim.
  while (soft_cap > 0 &&
         static_cast<int>(PendingTerrainColumnRelights.size()) > soft_cap)
  {
    auto victim_it = PendingTerrainColumnRelights.end();
    for (auto it = PendingTerrainColumnRelights.begin();
         it != PendingTerrainColumnRelights.end(); ++it)
    {
      const int cx = FloorDiv(it->x, CHUNK_SIZE);
      const int cz = FloorDiv(it->y, CHUNK_SIZE);
      if (ShouldProtectRelightFifoTrimVictim(
              cx, cz, RelightFifoPinValid, RelightFifoPinCx, RelightFifoPinCz,
              RelightFifoTrimFocusValid, RelightFifoTrimFocusCx,
              RelightFifoTrimFocusCz))
      {
        ++RelightFifoPinSavedN;
        continue;
      }
      victim_it = it;
      break;
    }
    if (victim_it == PendingTerrainColumnRelights.end())
    {
      ++RelightFifoProtectBlockN;
      break;
    }
    const glm::ivec2 victim = *victim_it;
    PreserveRelightFifoVictimAsDeferred(victim, /*priority=*/false,
                                        "soft_cap_overflow");
    PendingTerrainColumnRelights.erase(victim_it);
    PendingTerrainColumnRelightKeys.erase(victim);
    RelightMarkers.EraseBand(victim, RelightBandKind::Queued);
    ++RelightFifoOverflowDroppedN;
  }
  log_queue_request("inserted");
}

bool UWorldPersistence::EnqueueVisibleRelight(
    int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
    int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
    uint8_t *outcome, int *out_victim_horiz, const char *producer)
{
  // Outcome: 1=normal admission, 2=no replaceable victim,
  // 3=victim replaced and target queued, 4=target failed after victim removal,
  // 5=already queued, 6=outside horizon, 7=normal admission failed,
  // 8=already in flight, 9=admitted into the bounded visible-repair reserve,
  // 10=visible-repair reserve insertion failed, 14=nearer exact target
  // replaced a farther, not-yet-promoted deferred target.
  if (outcome)
  {
    *outcome = 0;
  }
  if (out_victim_horiz)
  {
    *out_victim_horiz = -1;
  }
  const glm::ivec2 ground_xz(FloorDiv(world_x, CHUNK_SIZE),
                             FloorDiv(world_z, CHUNK_SIZE));
  const glm::ivec2 key = ground_xz * CHUNK_SIZE;
  const int horiz = std::max(std::abs(ground_xz.x - focus_ground.x),
                             std::abs(ground_xz.y - focus_ground.z));
  if (max_horiz < 0 || horiz > max_horiz)
  {
    if (outcome)
    {
      *outcome = 6;
    }
    return false;
  }

  // A visible first-mesh request may be retrying a durable far-deferred
  // relight for the same column. Transfer that band into the visible owner so
  // accepting this request cannot leave a duplicate deferred record behind.
  const auto deferred_far = DeferredFarRelightColumns.find(ground_xz);
  if (deferred_far != DeferredFarRelightColumns.end() &&
      deferred_far->second.y_band.y >= deferred_far->second.y_band.x)
  {
    min_y = std::min(min_y, deferred_far->second.y_band.x);
    max_y = std::max(max_y, deferred_far->second.y_band.y);
  }
  const auto clear_deferred_far = [&]()
  { ClearDeferredFarRelightColumn(ground_xz, "visible_relight_admitted"); };

  if (auto deferred = DeferredVisibleDrawGateRelightYBands.find(key);
      deferred != DeferredVisibleDrawGateRelightYBands.end())
  {
    deferred->second.x = std::min(deferred->second.x, min_y);
    deferred->second.y = std::max(deferred->second.y, max_y);
    clear_deferred_far();
    if (outcome)
    {
      *outcome = 9;
    }
    return true;
  }

  const auto prioritize_visible_repair = [&]()
  {
    auto remove_key = [&](std::deque<glm::ivec2> &queue)
    {
      const auto it = std::find(queue.begin(), queue.end(), key);
      if (it != queue.end())
      {
        queue.erase(it);
      }
    };
    remove_key(PendingTerrainColumnRelights);
    remove_key(PendingTerrainColumnRelightsPriority);

    // Preserve the active miss witness at the front, including when it was
    // still in the far deque. Exact renderer rejects follow it immediately,
    // ahead of generic focus work that can otherwise starve visible repair.
    const glm::ivec2 pin_key(RelightFifoPinCx * CHUNK_SIZE,
                             RelightFifoPinCz * CHUNK_SIZE);
    if (RelightFifoPinValid && pin_key == key)
    {
      PendingTerrainColumnRelightsPriority.push_front(key);
      return;
    }
    bool pin_front = false;
    if (RelightFifoPinValid && pin_key != key &&
        PendingTerrainColumnRelightKeys.count(pin_key) != 0)
    {
      auto pin_it =
          std::find(PendingTerrainColumnRelightsPriority.begin(),
                    PendingTerrainColumnRelightsPriority.end(), pin_key);
      if (pin_it == PendingTerrainColumnRelightsPriority.end())
      {
        pin_it = std::find(PendingTerrainColumnRelights.begin(),
                           PendingTerrainColumnRelights.end(), pin_key);
        if (pin_it != PendingTerrainColumnRelights.end())
        {
          PendingTerrainColumnRelights.erase(pin_it);
          PendingTerrainColumnRelightsPriority.push_front(pin_key);
          pin_front = true;
        }
      }
      else
      {
        if (pin_it != PendingTerrainColumnRelightsPriority.begin())
        {
          PendingTerrainColumnRelightsPriority.erase(pin_it);
          PendingTerrainColumnRelightsPriority.push_front(pin_key);
        }
        pin_front = true;
      }
    }

    auto insert_it = PendingTerrainColumnRelightsPriority.begin();
    if (pin_front)
    {
      ++insert_it;
    }
    PendingTerrainColumnRelightsPriority.insert(insert_it, key);
  };

  if (PendingTerrainColumnRelightKeys.count(key) != 0)
  {
    EnqueueTerrainColumnRelight(world_x, world_z, /*priority=*/true, min_y,
                                max_y, producer ? producer : __FUNCTION__);
    prioritize_visible_repair();
    clear_deferred_far();
    if (outcome)
    {
      *outcome = 5;
    }
    return true;
  }

  const int fifo_n = GetPendingTerrainColumnRelightCount();
  if (fifo_n < kTerrainRelightFifoCapacity &&
      ShouldAdmitRelightFifoEnqueue(fifo_n, horiz))
  {
    // This branch has already admitted against the caller's current focus.
    // Bypass EnqueueTerrainColumnRelight's second pressure check, which uses
    // the FIFO trim focus and can reject the same visible target while moving.
    EnqueueTerrainColumnRelightImpl(world_x, world_z, /*priority=*/true, min_y,
                                    max_y, /*visible_admission=*/true,
                                    producer);
    const bool admitted = PendingTerrainColumnRelightKeys.count(key) != 0;
    if (admitted)
    {
      prioritize_visible_repair();
      clear_deferred_far();
    }
    if (outcome)
    {
      *outcome = admitted ? 1 : 7;
    }
    return admitted;
  }

  const int victim_horiz = EvictFarthestTerrainRelight(
      focus_ground, horiz, protected_visible_columns, "visible_exact_replacement");
  if (victim_horiz < 0)
  {
    // Keep the existing shared-FIFO reserve first. If no safe victim exists,
    // retain a small number of exact draw-gate targets outside the shared FIFO;
    // the capture dequeue promotes these directly when it is ready to consume
    // another item. This preserves visible work without growing/churning the
    // priority deque.
    constexpr int kVisibleRelightReserve = kVisibleDrawGateRelightTargetLimit;
    if (fifo_n < kTerrainRelightFifoCapacity && ShouldAdmitRelightFifoEnqueue(
            fifo_n, horiz, kVisibleRelightFifoBackpressure))
    {
      EnqueueTerrainColumnRelightImpl(world_x, world_z, /*priority=*/true,
                                      min_y, max_y,
                                      /*visible_admission=*/true, producer);
      const bool admitted = PendingTerrainColumnRelightKeys.count(key) != 0;
      if (admitted)
      {
        prioritize_visible_repair();
        clear_deferred_far();
      }
      if (outcome)
      {
        *outcome = admitted ? 9 : 10;
      }
      return admitted;
    }
    if (DeferredVisibleDrawGateRelightYBands.size() <
        static_cast<size_t>(kVisibleRelightReserve))
    {
      ClearColumnLightComplete(ground_xz, "visible_relight_reserved");
      DeferredVisibleDrawGateRelightYBands.emplace(key,
                                                   glm::ivec2(min_y, max_y));
      clear_deferred_far();
      if (outcome)
      {
        *outcome = 9;
      }
      return true;
    }

    // The exact-target side lane is intentionally bounded, but retaining its
    // first eight requests forever can starve a newly visible near target.
    // Replace only an unpromoted entry and only when the incoming target is
    // strictly closer. Keep both the active miss pin and targets already
    // promoted into the shared FIFO out of the victim set.
    auto farthest_deferred = DeferredVisibleDrawGateRelightYBands.end();
    int farthest_deferred_horiz = horiz;
    for (auto it = DeferredVisibleDrawGateRelightYBands.begin();
         it != DeferredVisibleDrawGateRelightYBands.end(); ++it)
    {
      const glm::ivec2 deferred_key = it->first;
      const int deferred_cx = FloorDiv(deferred_key.x, CHUNK_SIZE);
      const int deferred_cz = FloorDiv(deferred_key.y, CHUNK_SIZE);
      if (ShouldProtectRelightFifoPinKey(deferred_cx, deferred_cz,
                                         RelightFifoPinValid, RelightFifoPinCx,
                                         RelightFifoPinCz) ||
          PendingTerrainColumnRelightKeys.count(deferred_key) != 0)
      {
        continue;
      }
      const int deferred_horiz =
          std::max(std::abs(deferred_cx - focus_ground.x),
                   std::abs(deferred_cz - focus_ground.z));
      if (deferred_horiz > farthest_deferred_horiz)
      {
        farthest_deferred = it;
        farthest_deferred_horiz = deferred_horiz;
      }
    }
    if (farthest_deferred != DeferredVisibleDrawGateRelightYBands.end())
    {
      const glm::ivec2 victim = farthest_deferred->first;
      PreserveRelightFifoVictimAsDeferred(victim, /*priority=*/true,
                                          "visible_exact_replacement");
      DeferredVisibleDrawGateRelightYBands.erase(farthest_deferred);
      RelightMarkers.EraseBand(victim, RelightBandKind::DrawGate);
      ClearColumnLightComplete(ground_xz, "visible_relight_reserved");
      DeferredVisibleDrawGateRelightYBands.emplace(key,
                                                   glm::ivec2(min_y, max_y));
      clear_deferred_far();
      if (outcome)
      {
        *outcome = 14;
      }
      return true;
    }
    if (outcome)
    {
      *outcome = 2;
    }
    return false;
  }

  TraceMeshRelight(WorldContext, RelightMarkers, ground_xz, fifo_n,
                   "replace", producer, horiz);
  if (out_victim_horiz)
  {
    *out_victim_horiz = victim_horiz;
  }
  EnqueueTerrainColumnRelightImpl(world_x, world_z, /*priority=*/true, min_y,
                                  max_y, /*visible_admission=*/true, producer);
  const bool admitted = PendingTerrainColumnRelightKeys.count(key) != 0;
  if (admitted)
  {
    prioritize_visible_repair();
    clear_deferred_far();
  }
  if (outcome)
  {
    *outcome = admitted ? 3 : 4;
  }
  return admitted;
}

int UWorldPersistence::EvictFarthestTerrainRelight(
    glm::ivec3 focus_ground, int farther_than,
    const std::vector<glm::ivec2> &protected_columns, const char *reason)
{
  std::deque<glm::ivec2> *victim_queue = nullptr;
  std::deque<glm::ivec2>::iterator victim;
  int victim_horiz = farther_than;
  // A nearer request can take the next turn without sending a visible first
  // mesh back to DeferredFar. Only protect it while the shared FIFO reserve
  // has room. At capacity the existing nearest-first replacement still wins.
  const bool reserve_available = !RelightFifoBackpressured(
      GetPendingTerrainColumnRelightCount(), kVisibleRelightFifoBackpressure);
  const auto find_victim = [&](std::deque<glm::ivec2> &queue)
  {
    for (auto it = queue.begin(); it != queue.end(); ++it)
    {
      const glm::ivec2 column(FloorDiv(it->x, CHUNK_SIZE),
                              FloorDiv(it->y, CHUNK_SIZE));
      const int horiz = std::max(std::abs(column.x - focus_ground.x),
                                 std::abs(column.y - focus_ground.z));
      if (horiz <= victim_horiz ||
          (reserve_available && horiz <= kVisualStageLitDrawableHoriz &&
           RelightMarkers.VisibleKind(*it) == RelightBandKind::FirstMesh) ||
          ShouldProtectRelightFifoPinKey(column.x, column.y, RelightFifoPinValid,
                                        RelightFifoPinCx, RelightFifoPinCz) ||
          std::find(protected_columns.begin(), protected_columns.end(), column) !=
              protected_columns.end())
      {
        continue;
      }
      victim_queue = &queue;
      victim = it;
      victim_horiz = horiz;
    }
  };
  find_victim(PendingTerrainColumnRelights);
  find_victim(PendingTerrainColumnRelightsPriority);
  if (!victim_queue)
    return -1;

  const glm::ivec2 key = *victim;
  TraceMeshRelight(WorldContext, RelightMarkers, key / CHUNK_SIZE,
                   GetPendingTerrainColumnRelightCount(), "evict", reason, victim_horiz);
  PreserveRelightFifoVictimAsDeferred(
      key, victim_queue == &PendingTerrainColumnRelightsPriority, reason);
  victim_queue->erase(victim);
  PendingTerrainColumnRelightKeys.erase(key);
  RelightMarkers.EraseBand(key, RelightBandKind::Queued);
  ++RelightFifoOverflowDroppedN;
  return victim_horiz;
}

bool UWorldPersistence::EnqueueVisibleDrawGateRelight(
    int world_x, int world_z, int min_y, int max_y, glm::ivec3 focus_ground,
    int max_horiz, const std::vector<glm::ivec2> &protected_visible_columns,
    uint8_t *outcome, int *out_victim_horiz, const char *producer)
{
  return EnqueueVisibleRelight(world_x, world_z, min_y, max_y, focus_ground,
                               max_horiz, protected_visible_columns, outcome,
                               out_victim_horiz, producer);
}

void UWorldPersistence::NoteVisibleFirstMeshRelight(glm::ivec2 world_block_key,
                                                    int min_y, int max_y)
{
  if (max_y < min_y)
  {
    return;
  }
  RelightMarkers.MergeBand(RelightColumnOrigin(world_block_key), RelightBandKind::FirstMesh,
                           {min_y, max_y});
}

void UWorldPersistence::ClearVisibleFirstMeshRelightIfNotQueued(
    glm::ivec2 world_block_key)
{
  const glm::ivec2 ground_xz(FloorDiv(world_block_key.x, CHUNK_SIZE),
                             FloorDiv(world_block_key.y, CHUNK_SIZE));
  world_block_key = ground_xz * CHUNK_SIZE;
  if (!HasQueuedTerrainRelightOwner(world_block_key) &&
      DeferredFarRelightColumns.count(ground_xz) == 0)
  {
    RelightMarkers.EraseBand(world_block_key, RelightBandKind::FirstMesh);
  }
}

bool UWorldPersistence::TryEnqueueTerrainColumnRelight(UWorld &world,
                                                       int world_x, int world_z,
                                                       const bool priority,
                                                       int min_y, int max_y)
{
  const glm::ivec2 ground_xz(FloorDiv(world_x, CHUNK_SIZE),
                             FloorDiv(world_z, CHUNK_SIZE));
  const int max_y_eff =
      max_y != -1 ? max_y : world.ProceduralTemplate.MaxHeight;
  const int band_min = std::clamp(min_y, world.ProceduralTemplate.MinHeight,
                                  world.ProceduralTemplate.MaxHeight);
  const int band_max = std::clamp(std::max(band_min, max_y_eff), band_min,
                                  world.ProceduralTemplate.MaxHeight);
  const bool pending_light = world.IsPendingLightBeforeMesh(ground_xz);
  const bool column_lit_ready = !pending_light &&
      world.HasCurrentColumnLightCoverage(ground_xz, band_min, band_max);
  const bool band_needs_relight = column_lit_ready &&
      CoveredBandHasUnsettledOrStaleDarkFace(world, ground_xz, band_min, band_max);
  if (ShouldSkipNoOpTerrainRelightEnqueue(pending_light, column_lit_ready,
                                          band_needs_relight))
  {
    ++world.GetPhysicsTelemetryMutable().RelightSkippedNoOpEnqueueN;
    return false;
  }
  EnqueueTerrainColumnRelight(world_x, world_z, priority, min_y, max_y,
                              __FUNCTION__, &world);
  return true;
}

void UWorldPersistence::DeferFarRelightColumn(glm::ivec2 ground_xz, int min_y,
                                              int max_y, bool priority,
                                              const char *reason)
{
  DeferredColumnAdmissions.BeforeInput(DeferredFarRelightColumns.size(),1);
  auto [it, inserted] = DeferredFarRelightColumns.try_emplace(ground_xz);
  const glm::ivec2 old_band =
      inserted ? glm::ivec2(min_y, max_y) : it->second.y_band;
  const bool old_priority = inserted ? false : it->second.priority;
  if (inserted)
  {
    it->second.y_band = glm::ivec2(min_y, max_y);
    it->second.first_deferred_at = std::chrono::steady_clock::now();
    TraceMeshRelight(WorldContext, RelightMarkers, ground_xz,
                     GetPendingTerrainColumnRelightCount(), "defer", reason);
    DeferredFarRelightRetirement.Append(it->second.retirement, ground_xz,
                                       DeferredFarRelightColumns.size());
  }
  else if (max_y >= min_y)
  {
    if (it->second.y_band.y < it->second.y_band.x)
    {
      it->second.y_band = glm::ivec2(min_y, max_y);
    }
    else
    {
      it->second.y_band.x = std::min(it->second.y_band.x, min_y);
      it->second.y_band.y = std::max(it->second.y_band.y, max_y);
    }
  }
  it->second.priority = it->second.priority || priority;

  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT") &&
      (inserted || old_band != it->second.y_band ||
       old_priority != it->second.priority))
  {
    int priority_index = -1;
    int fifo_index = -1;
    for (size_t i = 0; i < PendingTerrainColumnRelightsPriority.size(); ++i)
    {
      if (PendingTerrainColumnRelightsPriority[i] ==
          glm::ivec2(ground_xz.x * CHUNK_SIZE, ground_xz.y * CHUNK_SIZE))
      {
        priority_index = static_cast<int>(i);
        break;
      }
    }
    for (size_t i = 0; i < PendingTerrainColumnRelights.size(); ++i)
    {
      if (PendingTerrainColumnRelights[i] ==
          glm::ivec2(ground_xz.x * CHUNK_SIZE, ground_xz.y * CHUNK_SIZE))
      {
        fifo_index = static_cast<int>(i);
        break;
      }
    }
    const char *queue =
        priority_index >= 0 ? "priority" : (fifo_index >= 0 ? "fifo" : "none");
    const int queue_index = priority_index >= 0 ? priority_index : fifo_index;
    CubatariumLogInfo(
        "RelightAudit",
        "deferred_far owner=defer column=(" + std::to_string(ground_xz.x) +
            "," + std::to_string(ground_xz.y) +
            ") reason=" + std::string(reason ? reason : "unspecified") +
            " outcome=" + (inserted ? "insert" : "merge") +
            " band=" + std::to_string(it->second.y_band.x) + ":" +
            std::to_string(it->second.y_band.y) +
            " priority=" + std::to_string(it->second.priority) + " keyed=" +
            std::to_string(PendingTerrainColumnRelightKeys.count(glm::ivec2(
                ground_xz.x * CHUNK_SIZE, ground_xz.y * CHUNK_SIZE))) +
            " queue=" + queue + " queue_index=" + std::to_string(queue_index) +
            " priority_n=" +
            std::to_string(PendingTerrainColumnRelightsPriority.size()) +
            " fifo_n=" + std::to_string(PendingTerrainColumnRelights.size()) +
            " deferred_far_n=" +
            std::to_string(DeferredFarRelightColumns.size()));
  }
}

void UWorldPersistence::ClearDeferredFarRelightColumn(glm::ivec2 ground_xz,
                                                      const char *reason)
{
  const auto it = DeferredFarRelightColumns.find(ground_xz);
  if (it == DeferredFarRelightColumns.end())
  {
    return;
  }
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    CubatariumLogInfo(
        "RelightAudit",
        "deferred_far owner=clear column=(" + std::to_string(ground_xz.x) +
            "," + std::to_string(ground_xz.y) +
            ") reason=" + std::string(reason ? reason : "unspecified") +
            " band=" + std::to_string(it->second.y_band.x) + ":" +
            std::to_string(it->second.y_band.y) + " priority=" +
            std::to_string(it->second.priority) + " deferred_far_n=" +
            std::to_string(DeferredFarRelightColumns.size()));
  }
  TraceMeshRelight(WorldContext, RelightMarkers, ground_xz,
                   GetPendingTerrainColumnRelightCount(), "clear", reason);
  DeferredFarRelightRetirement.Forget(it->second.retirement);
  DeferredFarRelightColumns.erase(it);
  DeferredColumnAdmissions.Erased(DeferredFarRelightColumns.empty());
}

void UWorldPersistence::CollectDeferredFarRelightKeys(size_t budget,
                                                     std::vector<glm::ivec2> &keys)
{
  DeferredFarRelightRetirement.Collect(std::min(budget, DeferredFarRelightColumns.size()), keys);
}

void UWorldPersistence::CollectTerrainRelightMarkerKeys(size_t budget,
                                                        std::vector<glm::ivec2> &keys)
{
  RelightMarkers.CollectRetirementKeys(budget, keys);
}

std::optional<bool> UWorldPersistence::QueryQueuedMetadataOwnerCell(ColumnMetadataOwnerCell cell,glm::ivec2 world_key) const noexcept
{
  switch(cell)
  {
  case ColumnMetadataOwnerCell::Fifo: return PendingTerrainColumnRelightKeys.count(world_key)!=0;
  case ColumnMetadataOwnerCell::Visible: return DeferredVisibleDrawGateRelightYBands.count(world_key)!=0; // Actual visible reservation retention guard.
  default:return std::nullopt;
  }
}

bool UWorldPersistence::HasQueuedTerrainRelightOwner(glm::ivec2 world_key) const
{
  // Preserve FIFO-first short circuit. Unknown guard coverage retains work.
  for(const auto cell:{ColumnMetadataOwnerCell::Fifo,ColumnMetadataOwnerCell::Visible})
  {
    const auto owner=QueryQueuedMetadataOwnerCell(cell,world_key);
    if(!owner||*owner)return true;
  }
  return false;
}

int UWorldPersistence::EraseTerrainRelightMarkers(glm::ivec2 world_key)
{
  return static_cast<int>(RelightMarkers.EraseColumn(world_key));
}

void UWorldPersistence::RetireTerrainRelightMarkers(glm::ivec2 ground_xz)
{
  const auto key = RelightBlockOrigin(ground_xz);
  if (key && !HasQueuedTerrainRelightOwner(*key) && DeferredFarRelightColumns.count(ground_xz) == 0)
    EraseTerrainRelightMarkers(*key);
}

bool UWorldPersistence::TryRetireDeferredFarRelightColumn(glm::ivec2 ground_xz)
{
  if (DeferredFarRelightColumns.count(ground_xz) == 0)
    return false;
  const auto world_key = RelightBlockOrigin(ground_xz);
  if (world_key && HasQueuedTerrainRelightOwner(*world_key))
    return false;

  ClearColumnLightComplete(ground_xz, "deferred_relight_left_interest");
  ClearDeferredFarRelightColumn(ground_xz, "deferred_relight_left_interest");
  if (world_key)
    EraseTerrainRelightMarkers(*world_key);
  return true;
}

void UWorldPersistence::PreserveRelightFifoVictimAsDeferred(
    glm::ivec2 world_block_key, bool priority, const char *reason)
{
  int min_y = 0;
  int max_y = -1;
  const auto merge_band = [&](glm::ivec2 band)
  {
    if (band.y < band.x)
    {
      return;
    }
    if (max_y < min_y)
    {
      min_y = band.x;
      max_y = band.y;
    }
    else
    {
      min_y = std::min(min_y, band.x);
      max_y = std::max(max_y, band.y);
    }
  };
  for (const auto kind : {RelightBandKind::Queued, RelightBandKind::DrawGate, RelightBandKind::FirstMesh})
  {
    if (const auto band = RelightMarkers.FindBand(world_block_key, kind))
      merge_band(*band);
  }
  // A bounded visible-side-lane victim has no shared-FIFO band entry.
  // Capture its exact interval before the producer erases the old owner.
  if (const auto it = DeferredVisibleDrawGateRelightYBands.find(world_block_key);
      it != DeferredVisibleDrawGateRelightYBands.end())
  {
    merge_band(it->second);
  }
  const glm::ivec2 ground_xz(FloorDiv(world_block_key.x, CHUNK_SIZE),
                             FloorDiv(world_block_key.y, CHUNK_SIZE));
  RelightDeferralReason deferral_reason = RelightDeferralReason::Other;
  if (reason && std::string_view(reason) == "soft_cap_overflow")
  {
    deferral_reason = RelightDeferralReason::SoftCapOverflow;
  }
  else if (reason && std::string_view(reason) == "visible_exact_replacement")
  {
    deferral_reason = RelightDeferralReason::VisibleExactReplacement;
  }
  else if (reason && std::string_view(reason) == "farthest_trim")
  {
    deferral_reason = RelightDeferralReason::FarthestTrim;
  }
  UJobStageTrace::NoteRelightDeferred(ground_xz.x, ground_xz.y,
                                      deferral_reason);
  DeferFarRelightColumn(ground_xz, min_y, max_y, priority, reason);
}

int UWorldPersistence::AdmitDeferredFarRelightColumns(UWorld &world,
                                                      glm::ivec3 focus_ground,
                                                      int pin_horiz)
{
  static const bool audit_admission =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  static auto last_admission_audit = std::chrono::steady_clock::time_point{};
  static auto last_aged_service_detail_audit =
      std::chrono::steady_clock::time_point{};
  if (DeferredFarRelightColumns.empty() || pin_horiz < 0)
  {
    world.GetPhysicsTelemetryMutable().RelightDeferredFarPendingN =
        static_cast<int>(DeferredFarRelightColumns.size());
    return 0;
  }
  const size_t deferred_before = DeferredFarRelightColumns.size();
  const int fifo_before = GetPendingTerrainColumnRelightCount();
  int admitted = 0;
  int in_range = 0;
  int fifo_blocked = 0;
  int already_queued = 0;
  int already_inflight = 0;
  int enqueue_attempts = 0;
  int enqueue_rejected = 0;
  int enqueue_trimmed = 0;
  int aged_service_admitted = 0;
  int aged_service_waiting_previous = 0;
  int nearest_horiz = -1;
  glm::ivec2 nearest_coord{};
  bool have_aged_service_candidate = false;
  glm::ivec2 aged_service_coord{};
  bool aged_service_priority = false;
  int aged_service_horiz = -1;
  auto oldest_aged_service_time = std::chrono::steady_clock::time_point::max();
  const auto admission_now = std::chrono::steady_clock::now();
  const auto distance_to_focus = [&](glm::ivec2 column)
  {
    return std::max(std::abs(int64_t(column.x) - focus_ground.x),
                    std::abs(int64_t(column.y) - focus_ground.z));
  };
  const uint64_t diameter = 2 * uint64_t(pin_horiz) + 1;
  const uint64_t area = diameter * diameter;
  std::vector<glm::ivec2> candidates;
  candidates.reserve(static_cast<size_t>(std::min<uint64_t>(deferred_before, area)));
  if (deferred_before <= area)
  {
    for (const auto &entry : DeferredFarRelightColumns)
      if (distance_to_focus(entry.first) <= pin_horiz)
        candidates.push_back(entry.first);
  }
  else
  {
    const auto lower = [pin_horiz](int axis)
    {
      return std::max<int64_t>(std::numeric_limits<int>::min(), int64_t(axis) - pin_horiz);
    };
    const auto upper = [pin_horiz](int axis)
    {
      return std::min<int64_t>(std::numeric_limits<int>::max(), int64_t(axis) + pin_horiz);
    };
    for (int64_t x = lower(focus_ground.x); x <= upper(focus_ground.x); ++x)
      for (int64_t z = lower(focus_ground.z); z <= upper(focus_ground.z); ++z)
      {
        const glm::ivec2 column(static_cast<int>(x), static_cast<int>(z));
        if (DeferredFarRelightColumns.count(column))
          candidates.push_back(column);
      }
  }
  const size_t outside_range = deferred_before - candidates.size();
  // Give existing inner work first access to ordinary FIFO slots. The
  // independent oldest-request pass still considers both rings together.
  if (pin_horiz > RelightMissPinMaxHoriz())
    std::partition(candidates.begin(), candidates.end(), [&](glm::ivec2 col)
    { return distance_to_focus(col) <= RelightMissPinMaxHoriz(); });

  const auto transfer_to_fifo = [&](glm::ivec2 column, DeferredFarRelightEntry entry)
  {
    const glm::ivec2 world_key = column * CHUNK_SIZE;
    const glm::ivec2 band = entry.y_band;
    const int dropped_before = RelightFifoOverflowDroppedN;
    ++enqueue_attempts;
    // Coalesce the deferred interval into a queued successor, even while an
    // older job is running. Column identity alone does not establish coverage.
    EnqueueTerrainColumnRelightImpl(world_key.x, world_key.y, entry.priority,
                                    band.x, band.y, /*visible_admission=*/true);
    if (!GetTerrainColumnRelightQueueInfo(world_key).in_deque)
    {
      ++enqueue_rejected;
      enqueue_trimmed += RelightFifoOverflowDroppedN > dropped_before ? 1 : 0;
      return false;
    }
    world.TryNotePendingLightBeforeMesh({column.x, 0, column.y}, band.x, band.y, __FUNCTION__);
    // A later admission can displace this key back into deferred storage.
    // Retire the transferred record now so the new deferral survives.
    ClearDeferredFarRelightColumn(column, "deferred_far_admitted");
    ++admitted;
    return true;
  };

  // Admission can add a displaced FIFO key to the map. Walk the captured
  // keys instead of advancing a map iterator across that mutation.
  for (const glm::ivec2 ground_xz : candidates)
  {
    const auto found = DeferredFarRelightColumns.find(ground_xz);
    if (found == DeferredFarRelightColumns.end())
      continue;
    const DeferredFarRelightEntry entry = found->second;
    const int horiz = static_cast<int>(distance_to_focus(ground_xz));
    if (nearest_horiz < 0 || horiz < nearest_horiz)
    {
      nearest_horiz = horiz;
      nearest_coord = ground_xz;
    }
    ++in_range;
    // A different in-flight relight may have satisfied this deferred request
    // after it was recorded. Do not re-admit stale work just because its
    // deferred owner has not yet been revisited; the capture path would later
    // discard the same band as a no-op after it had occupied queue capacity.
    const int band_min =
        std::max(world.ProceduralTemplate.MinHeight, entry.y_band.x);
    const int band_max =
        std::max(band_min, entry.y_band.y >= band_min
                               ? entry.y_band.y
                               : world.ProceduralTemplate.MaxHeight);
    const glm::ivec2 world_key = ground_xz * CHUNK_SIZE;
    const bool boundary_dependency = RelightMarkers.HasBoundary(world_key);
    const bool pending_light = world.IsPendingLightBeforeMesh(ground_xz);
    const bool column_lit_ready = !boundary_dependency && !pending_light &&
        world.HasCurrentColumnLightCoverage(ground_xz, band_min, band_max);
    const bool band_needs_relight = column_lit_ready &&
        CoveredBandHasUnsettledOrStaleDarkFace(world, ground_xz, band_min, band_max);
    if (!boundary_dependency &&
        ShouldSkipNoOpTerrainRelightEnqueue(pending_light, column_lit_ready,
                                            band_needs_relight))
    {
      ++world.GetPhysicsTelemetryMutable().RelightSkippedNoOpEnqueueN;
      ClearDeferredFarRelightColumn(ground_xz, "already_satisfied");
      if (audit_admission)
      {
        CubatariumLogInfo(
            "RelightAudit",
            "deferred_far_skip coord=(" + std::to_string(ground_xz.x) + "," +
                std::to_string(ground_xz.y) +
                ") reason=already_satisfied band=" +
                std::to_string(entry.y_band.x) + ":" +
                std::to_string(entry.y_band.y) +
                " pending=" + std::to_string(pending_light) +
                " lit_ready=" + std::to_string(column_lit_ready) +
                " band_needs=" + std::to_string(band_needs_relight));
      }
      continue;
    }
    // Use the same live-FIFO predicate as EnqueueTerrainColumnRelightImpl.
    // The wider retry radius is a service horizon, not the
    // FIFO's tighter nh<=1 pressure admission rule.
    const int fifo_n = GetPendingTerrainColumnRelightCount();
    const bool queued_before = IsTerrainColumnRelightQueued(world_key);
    if (!queued_before && !ShouldAdmitRelightFifoEnqueue(fifo_n, horiz))
    {
      ++fifo_blocked;
      if (entry.first_deferred_at != std::chrono::steady_clock::time_point{} &&
          admission_now - entry.first_deferred_at >=
              kDeferredFarRelightAgeServiceDelay)
      {
        const bool older = !have_aged_service_candidate ||
                           entry.first_deferred_at < oldest_aged_service_time;
        const bool same_age_but_better =
            have_aged_service_candidate &&
            entry.first_deferred_at == oldest_aged_service_time &&
            (entry.priority != aged_service_priority
                 ? entry.priority
                 : (horiz < aged_service_horiz ||
                    (horiz == aged_service_horiz &&
                     (ground_xz.x < aged_service_coord.x ||
                      (ground_xz.x == aged_service_coord.x &&
                       ground_xz.y < aged_service_coord.y)))));
        if (older || same_age_but_better)
        {
          have_aged_service_candidate = true;
          aged_service_coord = ground_xz;
          aged_service_priority = entry.priority;
          aged_service_horiz = horiz;
          oldest_aged_service_time = entry.first_deferred_at;
        }
      }
      continue;
    }
    already_queued += queued_before ? 1 : 0;
    already_inflight += world.IsAsyncRelightColumnInFlight(ground_xz) ? 1 : 0;
    transfer_to_fifo(ground_xz, entry);
  }
  const int fifo_soft_cap = URuntimeTuning::Get().RelightFifoSoftCap;
  const int aged_service_fifo_limit =
      std::clamp(fifo_soft_cap, 0, kTerrainRelightFifoCapacity) * 3 / 4;
  const bool aged_service_interval_elapsed =
      LastDeferredFarAgeServiceAttemptAt ==
          std::chrono::steady_clock::time_point{} ||
      admission_now - LastDeferredFarAgeServiceAttemptAt >=
          kDeferredFarRelightAgeServiceInterval;
  const glm::ivec2 aged_service_world_key(aged_service_coord.x * CHUNK_SIZE,
                                          aged_service_coord.y * CHUNK_SIZE);
  const bool aged_service_previous_is_same =
      LastDeferredFarAgeServiceWorldKeyValid &&
      LastDeferredFarAgeServiceWorldKey == aged_service_world_key;
  const bool aged_service_previous_waiting =
      have_aged_service_candidate && LastDeferredFarAgeServiceWorldKeyValid &&
      !aged_service_previous_is_same &&
      GetTerrainColumnRelightQueueInfo(LastDeferredFarAgeServiceWorldKey)
          .in_deque;
  if (aged_service_previous_waiting)
  {
    ++aged_service_waiting_previous;
  }
  if (have_aged_service_candidate && aged_service_fifo_limit > 0 &&
      GetPendingTerrainColumnRelightCount() < aged_service_fifo_limit &&
      aged_service_interval_elapsed && !aged_service_previous_waiting)
  {
    LastDeferredFarAgeServiceAttemptAt = admission_now;
    const glm::ivec2 world_key = aged_service_world_key;
    const bool async_owned =
        world.IsAsyncRelightColumnInFlight(aged_service_coord);
    const bool queued_before = IsTerrainColumnRelightQueued(world_key);
    const int aged_service_fifo_before = GetPendingTerrainColumnRelightCount();
    const auto found = DeferredFarRelightColumns.find(aged_service_coord);
    const bool accepted = found != DeferredFarRelightColumns.end() &&
        transfer_to_fifo(aged_service_coord, found->second);
    if (accepted)
    {
      const bool pin_in_flight =
          RelightFifoPinValid && world.IsAsyncRelightColumnInFlight(glm::ivec2(
                                     RelightFifoPinCx, RelightFifoPinCz));
      PrioritizeTerrainColumnRelight(world_key, pin_in_flight);
      ++aged_service_admitted;
      ++world.GetPhysicsTelemetryMutable().RelightDeferredFarAgeAdmitN;
      LastDeferredFarAgeServiceWorldKey = world_key;
      LastDeferredFarAgeServiceWorldKeyValid = true;
    }
    if (audit_admission && (last_aged_service_detail_audit ==
                                std::chrono::steady_clock::time_point{} ||
                            admission_now - last_aged_service_detail_audit >=
                                kDeferredFarRelightAgeServiceInterval))
    {
      last_aged_service_detail_audit = admission_now;
      const auto queue_info = GetTerrainColumnRelightQueueInfo(world_key);
      const bool pin_valid = RelightFifoPinValid;
      const glm::ivec2 pin_coord(RelightFifoPinCx, RelightFifoPinCz);
      const bool pin_in_flight =
          pin_valid && world.IsAsyncRelightColumnInFlight(pin_coord);
      const auto age_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              admission_now - oldest_aged_service_time)
              .count();
      CubatariumLogInfo(
          "RelightAudit",
          std::string("deferred_far_age_service coord=(") +
              std::to_string(aged_service_coord.x) + "," +
              std::to_string(aged_service_coord.y) +
              ") age_ms=" + std::to_string(age_ms) + " focus=(" +
              std::to_string(focus_ground.x) + "," +
              std::to_string(focus_ground.z) +
              ") horiz=" + std::to_string(aged_service_horiz) +
              " fifo=" + std::to_string(aged_service_fifo_before) + "->" +
              std::to_string(GetPendingTerrainColumnRelightCount()) +
              " async=" + (async_owned ? "1" : "0") +
              " queued_before=" + (queued_before ? "1" : "0") +
              " accepted=" + (accepted ? "1" : "0") +
              " queue_keyed=" + (queue_info.keyed ? "1" : "0") +
              " priority=" + (queue_info.priority ? "1" : "0") +
              " queue_index=" + std::to_string(queue_info.queue_index) +
              " queue_size=" + std::to_string(queue_info.queue_size) +
              " pin_valid=" + (pin_valid ? "1" : "0") + " pin=(" +
              std::to_string(pin_coord.x) + "," + std::to_string(pin_coord.y) +
              ") pin_inflight=" + (pin_in_flight ? "1" : "0"));
    }
  }
  auto &telem = world.GetPhysicsTelemetryMutable();
  telem.RelightDeferredFarPendingN =
      static_cast<int>(DeferredFarRelightColumns.size());
  const auto audit_now = std::chrono::steady_clock::now();
  if (audit_admission &&
      (last_admission_audit == std::chrono::steady_clock::time_point{} ||
       audit_now - last_admission_audit >= std::chrono::seconds(1)))
  {
    last_admission_audit = audit_now;
    CubatariumLogInfo(
        "RelightAudit",
        std::string("deferred_far_admit focus=(") +
            std::to_string(focus_ground.x) + "," +
            std::to_string(focus_ground.z) +
            ") pending=" + std::to_string(deferred_before) + "->" +
            std::to_string(DeferredFarRelightColumns.size()) +
            " fifo=" + std::to_string(fifo_before) + "->" +
            std::to_string(GetPendingTerrainColumnRelightCount()) +
            " pin=" + std::to_string(pin_horiz) +
            " in_range=" + std::to_string(in_range) +
            " outside=" + std::to_string(outside_range) +
            " fifo_blocked=" + std::to_string(fifo_blocked) +
            " age_service_admitted=" + std::to_string(aged_service_admitted) +
            " age_service_wait_previous=" +
            std::to_string(aged_service_waiting_previous) +
            " queued=" + std::to_string(already_queued) +
            " inflight=" + std::to_string(already_inflight) +
            " enqueue=" + std::to_string(enqueue_attempts) +
            " rejected=" + std::to_string(enqueue_rejected) +
            " trimmed=" + std::to_string(enqueue_trimmed) +
            " admitted=" + std::to_string(admitted) + " nearest=(" +
            std::to_string(nearest_coord.x) + "," +
            std::to_string(nearest_coord.y) +
            ")/h=" + std::to_string(nearest_horiz));
  }
  return admitted;
}

void UWorldPersistence::SetRelightFifoPin(glm::ivec2 chunk_xz, bool valid)
{
  RelightFifoPinValid = valid;
  RelightFifoPinCx = chunk_xz.x;
  RelightFifoPinCz = chunk_xz.y;
}

int UWorldPersistence::TakeRelightFifoOverflowDropped()
{
  const int n = RelightFifoOverflowDroppedN;
  RelightFifoOverflowDroppedN = 0;
  return n;
}

int UWorldPersistence::TakeRelightFifoPinSaved()
{
  const int n = RelightFifoPinSavedN;
  RelightFifoPinSavedN = 0;
  return n;
}

int UWorldPersistence::TakeRelightFifoPriorityInsert()
{
  const int n = RelightFifoPriorityInsertN;
  RelightFifoPriorityInsertN = 0;
  return n;
}

int UWorldPersistence::TakeRelightFifoProtectBlock()
{
  const int n = RelightFifoProtectBlockN;
  RelightFifoProtectBlockN = 0;
  return n;
}

void UWorldPersistence::PromoteTerrainColumnRelight(glm::ivec2 world_block_key)
{
  // Queue keys are world-block coordinates; the protected pin is a chunk
  // coordinate. Compare in one coordinate space or every non-origin column
  // is incorrectly treated as a different pinned target.
  const glm::ivec2 column(FloorDiv(world_block_key.x, CHUNK_SIZE),
                          FloorDiv(world_block_key.y, CHUNK_SIZE));
  world_block_key = column * CHUNK_SIZE;
  if (RelightFifoPinValid &&
      column != glm::ivec2(RelightFifoPinCx, RelightFifoPinCz))
  {
    ++RelightFifoProtectBlockN;
    return;
  }
  for (const glm::ivec2 &queued : PendingTerrainColumnRelightsPriority)
  {
    if (queued == world_block_key)
    {
      return;
    }
  }
  auto it = std::find(PendingTerrainColumnRelights.begin(),
                      PendingTerrainColumnRelights.end(), world_block_key);
  if (it != PendingTerrainColumnRelights.end())
  {
    PendingTerrainColumnRelights.erase(it);
    PendingTerrainColumnRelightsPriority.push_back(world_block_key);
    return;
  }
  // Keys-without-deque ghost: Drain used to re-Enqueue in-flight columns and
  // leave Keys set with no FIFO entry — pending_light then stuck forever.
  if (PendingTerrainColumnRelightKeys.count(world_block_key) != 0)
  {
    PendingTerrainColumnRelightsPriority.push_back(world_block_key);
  }
}

bool UWorldPersistence::PrioritizeTerrainColumnRelight(
    glm::ivec2 world_block_key, bool pin_in_flight)
{
  world_block_key = RelightColumnOrigin(world_block_key);
  if (PendingTerrainColumnRelightKeys.count(world_block_key) == 0)
  {
    return false;
  }

  const auto erase_key = [](std::deque<glm::ivec2> &queue, glm::ivec2 key)
  {
    const auto it = std::find(queue.begin(), queue.end(), key);
    if (it != queue.end())
      queue.erase(it);
  };

  const glm::ivec2 pin_key(RelightFifoPinCx * CHUNK_SIZE,
                           RelightFifoPinCz * CHUNK_SIZE);
  const bool target_is_pin = RelightFifoPinValid && pin_key == world_block_key;
  const bool pin_queued = RelightFifoPinValid && !pin_in_flight &&
                          !target_is_pin &&
                          PendingTerrainColumnRelightKeys.count(pin_key) != 0;
  if (pin_queued)
  {
    // Move the witness itself. Removing the target here instead would leave
    // an extra copy of the pin in the FIFO on every promotion.
    erase_key(PendingTerrainColumnRelightsPriority, pin_key);
    erase_key(PendingTerrainColumnRelights, pin_key);
    PendingTerrainColumnRelightsPriority.push_front(pin_key);
  }

  erase_key(PendingTerrainColumnRelightsPriority, world_block_key);
  erase_key(PendingTerrainColumnRelights, world_block_key);
  auto insert_at = PendingTerrainColumnRelightsPriority.begin();
  if (pin_queued && !target_is_pin)
  {
    ++insert_at;
  }
  PendingTerrainColumnRelightsPriority.insert(insert_at, world_block_key);
  return true;
}

bool UWorldPersistence::PrioritizeNearestTerrainColumnRelight(
    UWorld &world, glm::ivec3 focus_ground, int radius_chunks, int scan_cap,
    bool async_capture)
{
  if (radius_chunks < 0 || scan_cap <= 0)
  {
    return false;
  }
  const auto target_service_radius = [&](glm::ivec2 world_key)
  {
    return RelightMarkers.FindBand(world_key, RelightBandKind::FirstMesh)
               ? std::max(radius_chunks,
                          kVisualStageFirstMeshRelightForwardHoriz)
               : radius_chunks;
  };

  // Exact renderer rejections that could not safely enter the shared FIFO stay
  // in a bounded side lane. Promote one just-in-time, ahead of ordinary work
  // but immediately behind the active miss pin. Keep the reservation until the
  // corresponding capture is submitted.
  bool have_visible_target = false;
  bool visible_target_is_deferred = false;
  glm::ivec2 visible_target{};
  glm::ivec2 visible_band{};
  int visible_distance = radius_chunks + 1;
  const bool fifo_full = GetPendingTerrainColumnRelightCount() >= kTerrainRelightFifoCapacity;
  std::vector<glm::ivec2> expired_visible;
  for (const auto &entry : DeferredVisibleDrawGateRelightYBands)
  {
    const glm::ivec2 world_key = entry.first;
    const glm::ivec2 column(FloorDiv(world_key.x, CHUNK_SIZE),
                            FloorDiv(world_key.y, CHUNK_SIZE));
    const int distance = std::max(std::abs(column.x - focus_ground.x),
                                  std::abs(column.y - focus_ground.z));
    const int service_radius = target_service_radius(world_key);
    const bool already_queued =
        PendingTerrainColumnRelightKeys.count(world_key) != 0;
    if (!already_queued && distance > service_radius)
    {
      DeferFarRelightColumn(column, entry.second.x, entry.second.y,
                            /*priority=*/true, "visible_gate_expired");
      RelightMarkers.EraseBand(world_key, RelightBandKind::DrawGate);
      expired_visible.push_back(world_key);
      continue;
    }
    if (distance > service_radius || world.IsAsyncRelightColumnInFlight(column))
    {
      continue;
    }
    if (!already_queued && fifo_full &&
        !HasTerrainRelightCaptureInput(world, column, async_capture))
    {
      continue;
    }
    if (!have_visible_target || distance < visible_distance ||
        (distance == visible_distance &&
         (world_key.x < visible_target.x ||
          (world_key.x == visible_target.x && world_key.y < visible_target.y))))
    {
      have_visible_target = true;
      visible_target_is_deferred = true;
      visible_target = world_key;
      visible_band = entry.second;
      visible_distance = distance;
    }
  }
  for (const glm::ivec2 &world_key : expired_visible)
  {
    DeferredVisibleDrawGateRelightYBands.erase(world_key);
  }

  // Visible repair for admitted columns can only select live FIFO keys.
  // The separate reserve above supplies candidates still waiting for a slot.
  for (const glm::ivec2 world_key : PendingTerrainColumnRelightKeys)
  {
    const auto visible_kind = RelightMarkers.VisibleKind(world_key);
    if (!visible_kind)
    {
      continue;
    }
    const glm::ivec2 column(FloorDiv(world_key.x, CHUNK_SIZE),
                            FloorDiv(world_key.y, CHUNK_SIZE));
    const int distance = std::max(std::abs(column.x - focus_ground.x),
                                  std::abs(column.y - focus_ground.z));
    const int service_radius = *visible_kind == RelightBandKind::FirstMesh
        ? std::max(radius_chunks, kVisualStageFirstMeshRelightForwardHoriz) : radius_chunks;
    if (distance > service_radius ||
        world.IsAsyncRelightColumnInFlight(column))
    {
      continue;
    }
    if (!have_visible_target || distance < visible_distance ||
        (distance == visible_distance &&
         (world_key.x < visible_target.x ||
          (world_key.x == visible_target.x && world_key.y < visible_target.y))))
    {
      have_visible_target = true;
      visible_target_is_deferred = false;
      visible_target = world_key;
      visible_distance = distance;
    }
  }

  if (have_visible_target)
  {
    // The nearest FirstMesh can otherwise win every capture while stepping
    // through the heights of a single column. Alternate the outer part of
    // the publication ring with pending multi-section boundary repairs.
    // Preserve the near FOV, draw-gate reservations and the active miss pin.
    const auto epoch = world.GetStreamingFrameEpoch();
    if (async_capture && epoch && epoch % 2 == 0 && !visible_target_is_deferred &&
        visible_distance > kVisualStageNearFovHoriz && visible_distance <= radius_chunks &&
        !RelightMarkers.HasBoundary(visible_target) &&
        !RelightMarkers.FindBand(visible_target, RelightBandKind::DrawGate))
    {
      for (const auto key : PendingTerrainColumnRelightsPriority)
      {
        if (!RelightMarkers.HasBoundary(key) ||
            !RelightMarkers.FindBand(key, RelightBandKind::FirstMesh) ||
            RelightMarkers.FindBand(key, RelightBandKind::DrawGate))
          continue;
        const auto band = RelightMarkers.FindBand(key, RelightBandKind::Queued);
        if (!band || FloorDiv(band->x, CHUNK_SIZE) >= FloorDiv(band->y, CHUNK_SIZE))
          continue;
        const glm::ivec2 column = key / CHUNK_SIZE;
        const int distance = std::max(std::abs(column.x - focus_ground.x),
                                      std::abs(column.y - focus_ground.z));
        if (distance <= kVisualStageNearFovHoriz || distance > radius_chunks ||
            !world.IsPendingLightBeforeMesh(column) ||
            world.IsAsyncRelightColumnInFlight(column) ||
            !HasTerrainRelightCaptureInput(world, column, async_capture))
          continue;
        visible_target = key;
        TraceMeshRelight(&world, RelightMarkers, column, GetPendingTerrainColumnRelightCount(),
                         "promote", "pending_boundary", distance);
        break;
      }
    }
    if (visible_target_is_deferred &&
        PendingTerrainColumnRelightKeys.count(visible_target) == 0)
    {
      // A ready reserved target gets a slot even when the shared queue is
      // full. The displaced key keeps its band and retry age in DeferredFar.
      if (!fifo_full || EvictFarthestTerrainRelight(focus_ground, -1, {},
                                                   "visible_exact_replacement") >= 0)
      {
        const glm::ivec2 column(FloorDiv(visible_target.x, CHUNK_SIZE),
                                FloorDiv(visible_target.y, CHUNK_SIZE));
        glm::ivec2 queued_band = visible_band;
        const auto deferred = DeferredFarRelightColumns.find(column);
        if (deferred != DeferredFarRelightColumns.end() &&
            deferred->second.y_band.y >= deferred->second.y_band.x)
        {
          queued_band.x = std::min(queued_band.x, deferred->second.y_band.x);
          queued_band.y = std::max(queued_band.y, deferred->second.y_band.y);
        }
        EnqueueTerrainColumnRelightImpl(visible_target.x, visible_target.y,
                                        /*priority=*/true, queued_band.x,
                                        queued_band.y, /*visible_admission=*/true);
        if (PendingTerrainColumnRelightKeys.count(visible_target) != 0)
        {
          ClearDeferredFarRelightColumn(column, "visible_target_admitted");
          if (!RelightMarkers.FindBand(visible_target, RelightBandKind::FirstMesh))
          {
            RelightMarkers.SetBand(visible_target, RelightBandKind::DrawGate, visible_band);
          }
        }
      }
    }
    if (PendingTerrainColumnRelightKeys.count(visible_target) != 0)
    {
      const bool pin_in_flight =
          RelightFifoPinValid && world.IsAsyncRelightColumnInFlight(glm::ivec2(
                                     RelightFifoPinCx, RelightFifoPinCz));
      return PrioritizeTerrainColumnRelight(visible_target, pin_in_flight);
    }
  }

  if (PendingTerrainColumnRelightsPriority.empty())
  {
    return false;
  }

  const int scan_n = std::min(
      static_cast<int>(PendingTerrainColumnRelightsPriority.size()), scan_cap);
  int best_index = -1;
  int best_distance = radius_chunks + 1;
  for (int i = 0; i < scan_n; ++i)
  {
    const glm::ivec2 key = PendingTerrainColumnRelightsPriority[i];
    const glm::ivec2 column(FloorDiv(key.x, CHUNK_SIZE),
                            FloorDiv(key.y, CHUNK_SIZE));
    if (RelightFifoPinValid &&
        column == glm::ivec2(RelightFifoPinCx, RelightFifoPinCz))
    {
      continue;
    }
    if (world.IsAsyncRelightColumnInFlight(column))
    {
      continue;
    }
    const int distance = std::max(std::abs(column.x - focus_ground.x),
                                  std::abs(column.y - focus_ground.z));
    if (distance > radius_chunks)
    {
      continue;
    }
    // Prefer nearer targets; break ties in favor of the oldest queued entry.
    if (best_index < 0 || distance < best_distance ||
        (distance == best_distance && i > best_index))
    {
      best_index = i;
      best_distance = distance;
    }
  }
  if (best_index < 0)
  {
    return false;
  }

  const glm::ivec2 target = PendingTerrainColumnRelightsPriority[best_index];
  const bool pin_in_flight =
      RelightFifoPinValid && world.IsAsyncRelightColumnInFlight(glm::ivec2(
                                 RelightFifoPinCx, RelightFifoPinCz));
  return PrioritizeTerrainColumnRelight(target, pin_in_flight);
}

int UWorldPersistence::PromoteNearTerrainColumnRelights(glm::ivec3 focus_ground,
                                                        int radius_chunks)
{
  if (radius_chunks < 0 || PendingTerrainColumnRelights.empty())
  {
    return 0;
  }
  int promoted = 0;
  for (auto it = PendingTerrainColumnRelights.begin();
       it != PendingTerrainColumnRelights.end();)
  {
    // Keys are block-space column origins (world_x, world_z).
    const int cx = FloorDiv(it->x, CHUNK_SIZE);
    const int cz = FloorDiv(it->y, CHUNK_SIZE);
    const int dist =
        std::max(std::abs(cx - focus_ground.x), std::abs(cz - focus_ground.z));
    if (dist > radius_chunks)
    {
      ++it;
      continue;
    }
    PendingTerrainColumnRelightsPriority.push_back(*it);
    it = PendingTerrainColumnRelights.erase(it);
    ++promoted;
  }
  return promoted;
}

void UWorldPersistence::DrainTerrainColumnRelights(UWorld &world, int max_bg_columns)
{
  auto &capture_telem = world.GetPhysicsTelemetryMutable();
  const bool audit_relight =
      IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  auto log_capture_state = [&](const char *phase, int cap, int drained)
  {
    if (!audit_relight)
    {
      return;
    }
    const glm::ivec3 focus =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const glm::ivec2 front = !PendingTerrainColumnRelightsPriority.empty()
                                 ? PendingTerrainColumnRelightsPriority.front()
                                 : (!PendingTerrainColumnRelights.empty()
                                        ? PendingTerrainColumnRelights.front()
                                        : glm::ivec2(-1));
    int boundary_markers_in_fifo = 0;
    int boundary_markers_in_deferred = 0;
    int boundary_markers_without_owner = 0;
    int boundary_markers = 0;
    RelightMarkers.VisitBoundaryKeys([&](glm::ivec2 key) {
      ++boundary_markers;
      const bool in_fifo = PendingTerrainColumnRelightKeys.count(key) != 0;
      const glm::ivec2 ground_xz(FloorDiv(key.x, CHUNK_SIZE),
                                 FloorDiv(key.y, CHUNK_SIZE));
      const bool in_deferred = DeferredFarRelightColumns.count(ground_xz) != 0;
      boundary_markers_in_fifo += in_fifo ? 1 : 0;
      boundary_markers_in_deferred += in_deferred ? 1 : 0;
      boundary_markers_without_owner += (in_fifo || in_deferred) ? 0 : 1;
    });
    CubatariumLogInfo(
        "RelightAudit",
        std::string("capture phase=") + phase + " drained=" +
            std::to_string(drained) + " cap=" + std::to_string(cap) +
            " stop=" + std::to_string(capture_telem.RelightCaptureStopReason) +
            " fifo=" + std::to_string(GetPendingTerrainColumnRelightCount()) +
            " boundary_markers=" +
            std::to_string(boundary_markers) +
            " boundary_in_fifo=" + std::to_string(boundary_markers_in_fifo) +
            " boundary_in_deferred=" +
            std::to_string(boundary_markers_in_deferred) +
            " boundary_without_owner=" +
            std::to_string(boundary_markers_without_owner) + " fifo_front=(" +
            std::to_string(front.x) + "," + std::to_string(front.y) +
            ") focus=(" + std::to_string(focus.x) + "," +
            std::to_string(focus.z) + ") pending_light=" +
            std::to_string(world.GetPendingLightBeforeMeshCount()) +
            " inflight=" +
            std::to_string(world.GetAsyncRelightInFlightCount()) +
            " completed=" + std::to_string(world.GetRelightCompletedSize()));
  };
  capture_telem.RelightCaptureStopReason = 0;
  capture_telem.RelightCaptureInFlightN = world.GetAsyncRelightInFlightCount();
  capture_telem.RelightCaptureInFlightLimit = 0;
  capture_telem.RelightCaptureInflightScanN = 0;
  if (world.BlocksAsyncRelightDrain())
  {
    capture_telem.RelightCaptureStopReason = 1;
    log_capture_state("blocked", max_bg_columns, 0);
    return;
  }
  capture_telem.RelightCaptureHotSkipDrawGate = 0;
  {
    const glm::ivec3 focus_chunk =
        UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    RelightFifoTrimFocusValid = true;
    RelightFifoTrimFocusCx = focus_chunk.x;
    RelightFifoTrimFocusCz = focus_chunk.z;
    const glm::ivec3 focus_horiz(focus_chunk.x, 0, focus_chunk.z);
    AdmitDeferredFarRelightColumns(world, focus_horiz,
        DeferredRelightServiceRadius(world.GetStreamingFocusRadius()));
  }
  {
    const auto &phys = world.GetPhysicsTelemetry();
    const auto &exec = GetColumnFlowExecutor();
    if (exec.HasPromoteRelightHold())
    {
      SetRelightFifoPin(exec.GetPromoteRelightHoldColumn(), true);
    }
    else
    {
      SetRelightFifoPin(
          glm::ivec2(phys.MissCx, phys.MissCz),
          phys.FocusMissingMesh > 0 &&
              ShouldHoldPinnedRelightWitness(phys.MissHoriz, true, true));
    }
  }
  auto harvest_fifo_overflow = [&world, this]()
  {
    auto &telem = world.GetPhysicsTelemetryMutable();
    const int overflow = TakeRelightFifoOverflowDropped();
    const int saved = TakeRelightFifoPinSaved();
    const int priority_insert = TakeRelightFifoPriorityInsert();
    const int protect_block = TakeRelightFifoProtectBlock();
    telem.RelightFifoDropN += overflow;
    telem.RelightFifoOverflowDropN += overflow;
    telem.RelightFifoPinSavedN += saved;
    telem.RelightFifoPriorityInsertN += priority_insert;
    telem.RelightFifoProtectBlockN += protect_block;
    telem.RelightFifoDropped += static_cast<uint64_t>(std::max(0, overflow));
    telem.RelightFifoOverflowDroppedTotal +=
        static_cast<uint64_t>(std::max(0, overflow));
  };
  if (max_bg_columns <= 0)
  {
    capture_telem.RelightCaptureStopReason = 2;
    log_capture_state("no_budget", max_bg_columns, 0);
    harvest_fifo_overflow();
    return;
  }
  world.ReconcileAsyncRelightColumnInFlight();
  const int max_y = world.ProceduralTemplate.MaxHeight;
  const glm::ivec3 focus_block = world.GetPreferredLoadFocusBlock();
  const int surface_band_min = RelightSurfaceBandMinY(
      focus_block.y, CHUNK_SIZE, world.ProceduralTemplate.MinHeight);
  const int surface_band_max =
      RelightSurfaceBandMaxY(focus_block.y, CHUNK_SIZE, max_y, max_y,
                             world.ProceduralTemplate.MinHeight);
  const bool async_bg = world.ProceduralTemplate.AsyncRelight &&
                        !world.IsLightingRelightDeferred() &&
                        world.AllowsAsyncLighting();
  const glm::ivec3 focus_chunk =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const int relight_retention_radius = world.Streaming
      ? world.Streaming->GetColumnWorkRetentionRadius(world, focus_chunk) : 0;
  const glm::ivec3 focus_horiz(focus_chunk.x, 0, focus_chunk.z);
  const int focus_radius = world.GetStreamingFocusRadius();
  const int pending_light_focus_n =
      world.CountPendingLightBeforeMeshNear(focus_horiz, focus_radius);
  const int near_fov_pending_light_n = world.CountPendingLightBeforeMeshNear(
      focus_horiz, kVisualStageNearFovHoriz);
  const bool focus_pending_high = pending_light_focus_n > 15;
  const bool focus_pending_mid = pending_light_focus_n > 0;
  const bool visual_holes =
      world.MeshService &&
      world.MeshService->HasMissingGreedyMeshInHorizontalRadius(
          world.GetBlockWorld(), focus_horiz, focus_radius);
  const bool idle_recovery =
      world.GetLastMovementSpeed() <=
          world.ProceduralTemplate.MovementPrefetchThreshold &&
      (focus_pending_mid || visual_holes);
  const URuntimeTuning &tune = URuntimeTuning::Get();
  const bool enter_fov_lit = world.IsEnterFovLitPassActive();
  const int vb_no_ticket_n = world.GetPhysicsTelemetry().VisibleBlackNoTicketN;
  const int vb_focus_n = world.GetPhysicsTelemetry().VisibleBlackFocusN;
  // MultHigh was loaded from tune but unused — use it for idle/mid pending so
  // stop can drain light debt without waiting for holes.
  int inflight_mult = 2;
  if (enter_fov_lit)
  {
    inflight_mult = std::max(3, tune.EnterFovLitInflightMult);
  }
  else if (focus_pending_high || visual_holes)
  {
    inflight_mult = std::max(3, tune.RelightInflightMultHoles);
  }
  else if (idle_recovery || focus_pending_mid)
  {
    inflight_mult = std::max(2, tune.RelightInflightMultHigh);
  }
  const int max_inflight =
      async_bg ? std::clamp(world.ProceduralTemplate.RelightThreadCount, 1, 8) *
                     inflight_mult
               : 0;
  capture_telem.RelightCaptureInFlightN = world.GetAsyncRelightInFlightCount();
  capture_telem.RelightCaptureInFlightLimit = max_inflight;

  // Continuously re-order priority FIFO by effective distance + forward bias.
  if (PendingTerrainColumnRelightsPriority.size() > 1)
  {
    const glm::vec2 fwd = world.GetLastMovementDirXz();
    const float bias_k = tune.MeshForwardBiasK;
    auto effective = [&](glm::ivec2 col) -> float
    {
      const int cx = FloorDiv(col.x, CHUNK_SIZE);
      const int cz = FloorDiv(col.y, CHUNK_SIZE);
      float d = static_cast<float>(
          std::max(std::abs(cx - focus_horiz.x), std::abs(cz - focus_horiz.z)));
      if (bias_k <= 0.0f)
      {
        return d;
      }
      const float flen = glm::length(fwd);
      if (flen < 0.01f)
      {
        return d;
      }
      const float dx = static_cast<float>(cx - focus_horiz.x);
      const float dz = static_cast<float>(cz - focus_horiz.z);
      const float clen = std::sqrt(dx * dx + dz * dz);
      if (clen < 0.01f)
      {
        return d;
      }
      const float bias = std::max(0.0f, (dx / clen) * (fwd.x / flen) +
                                            (dz / clen) * (fwd.y / flen));
      return d - bias_k * bias;
    };
    std::stable_sort(PendingTerrainColumnRelightsPriority.begin(),
                     PendingTerrainColumnRelightsPriority.end(),
                     [&](const glm::ivec2 &a, const glm::ivec2 &b)
                     { return effective(a) < effective(b); });
  }

  // SoftDefer hole: pin nearest missing column to front so the hot-frame
  // Capture bypass clears the lit gate for the visible hole first. If the hole
  // is PendingLight but missing from FIFO (Keys ghost / far-only), enqueue it.
  // P1: nh≤2 pending witness hold — do not hop to a new nearest miss.
  glm::ivec3 soft_defer_hole{};
  bool soft_defer_hole_valid = false;
  const auto &phys_pin = world.GetPhysicsTelemetry();
  RelightEnqueueMissHoriz_ = phys_pin.MissHoriz;
  RelightEnqueueWitnessHoldN_ = phys_pin.RelightWitnessHoldN;
  const glm::ivec2 miss_xz(phys_pin.MissCx, phys_pin.MissCz);
  const bool hold_nh2 =
      visual_holes && phys_pin.FocusMissingMesh > 0 &&
      ShouldHoldPinnedRelightWitness(phys_pin.MissHoriz,
                                     world.IsPendingLightBeforeMesh(miss_xz),
                                     phys_pin.FocusMissingMesh > 0);
  if (hold_nh2)
  {
    soft_defer_hole = glm::ivec3(miss_xz.x, 0, miss_xz.y);
    soft_defer_hole_valid = true;
  }
  else if (visual_holes && world.MeshService)
  {
    soft_defer_hole_valid = world.MeshService->FindNearestMissingGreedyMesh(
        world.GetBlockWorld(), focus_horiz, focus_radius, soft_defer_hole);
  }
  if (soft_defer_hole_valid)
  {
    const glm::ivec2 hole_key(soft_defer_hole.x * CHUNK_SIZE,
                              soft_defer_hole.z * CHUNK_SIZE);
    const glm::ivec2 hole_xz(soft_defer_hole.x, soft_defer_hole.z);
    auto &prio = PendingTerrainColumnRelightsPriority;
    auto &far = PendingTerrainColumnRelights;
    const auto prio_it = std::find(prio.begin(), prio.end(), hole_key);
    if (prio_it != prio.end())
    {
      if (prio_it != prio.begin())
      {
        prio.erase(prio_it);
        prio.push_front(hole_key);
      }
    }
    else
    {
      const auto far_it = std::find(far.begin(), far.end(), hole_key);
      if (far_it != far.end())
      {
        far.erase(far_it);
        prio.push_front(hole_key);
      }
      else
      {
        // Era40: force Enqueue for miss/SoftDefer hole even if not yet in FIFO
        // (PendingLight, or SoftDefer-empty HasGreedy∧!Drawable).
        bool undrawn = false;
        if (world.MeshService)
        {
          const int min_cy_hole =
              FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE);
          const int max_cy_hole = FloorDiv(max_y, CHUNK_SIZE);
          for (int cy = min_cy_hole; cy <= max_cy_hole; ++cy)
          {
            const glm::ivec3 coord(soft_defer_hole.x, cy, soft_defer_hole.z);
            if (world.MeshService->HasGreedyMesh(coord) &&
                !world.MeshService->HasDrawableGreedyMesh(coord))
            {
              undrawn = true;
              break;
            }
          }
        }
        const bool pending_or_void =
            world.IsPendingLightBeforeMesh(hole_xz) || undrawn;
        if (ShouldForceMissColumnFifoEnqueue(/*miss=*/true, pending_or_void,
                                             /*already_in_fifo=*/false,
                                             phys_pin.RelightWitnessHoldN / 60))
        {
          EnqueueTerrainColumnRelight(hole_key.x, hole_key.y, /*priority=*/true,
                                      world.ProceduralTemplate.MinHeight, max_y,
                                      __FUNCTION__, &world);
          const auto again = std::find(prio.begin(), prio.end(), hole_key);
          if (again != prio.end() && again != prio.begin())
          {
            prio.erase(again);
            prio.push_front(hole_key);
          }
        }
      }
    }
  }

  // Era18: while VisibleBlack, pin nearest focus PendingLight column to FIFO
  // front so far orphans do not starve Capture (manual 165953 fifo frozen,
  // pending_light outside focus).
  if (world.GetPhysicsTelemetry().VisibleBlackFocusN > 0)
  {
    std::vector<glm::ivec2> pending_cols;
    world.CollectPendingLightFocusColumns(focus_horiz, focus_radius,
                                          pending_cols, /*max_cols=*/4);
    if (!pending_cols.empty())
    {
      const glm::ivec2 nearest = pending_cols.front();
      const glm::ivec2 nearest_key(nearest.x * CHUNK_SIZE,
                                   nearest.y * CHUNK_SIZE);
      auto &prio = PendingTerrainColumnRelightsPriority;
      auto &far = PendingTerrainColumnRelights;
      const auto prio_it = std::find(prio.begin(), prio.end(), nearest_key);
      if (prio_it != prio.end())
      {
        if (prio_it != prio.begin())
        {
          prio.erase(prio_it);
          prio.push_front(nearest_key);
        }
      }
      else
      {
        const auto far_it = std::find(far.begin(), far.end(), nearest_key);
        if (far_it != far.end())
        {
          far.erase(far_it);
          prio.push_front(nearest_key);
        }
        else
        {
          EnqueueTerrainColumnRelight(
              nearest_key.x, nearest_key.y, /*priority=*/true,
              world.ProceduralTemplate.MinHeight, max_y, __FUNCTION__, &world);
          const auto again = std::find(prio.begin(), prio.end(), nearest_key);
          if (again != prio.end() && again != prio.begin())
          {
            prio.erase(again);
            prio.push_front(nearest_key);
          }
        }
      }
    }
  }

  // Era38 A3 / Era40: pin SoftDefer-empty / miss rim (horiz<=LitDrawable ring)
  // PendingLight columns so Capture clears lit gate before hinterland trees.
  if (world.MeshService)
  {
    auto &prio = PendingTerrainColumnRelightsPriority;
    auto &far = PendingTerrainColumnRelights;
    auto pin_key = [&](glm::ivec2 nearest_key)
    {
      const auto prio_it = std::find(prio.begin(), prio.end(), nearest_key);
      if (prio_it != prio.end())
      {
        if (prio_it != prio.begin())
        {
          prio.erase(prio_it);
          prio.push_front(nearest_key);
        }
        return;
      }
      const auto far_it = std::find(far.begin(), far.end(), nearest_key);
      if (far_it != far.end())
      {
        far.erase(far_it);
        prio.push_front(nearest_key);
        return;
      }
      EnqueueTerrainColumnRelight(
          nearest_key.x, nearest_key.y, /*priority=*/true,
          world.ProceduralTemplate.MinHeight, max_y, __FUNCTION__, &world);
      const auto again = std::find(prio.begin(), prio.end(), nearest_key);
      if (again != prio.end() && again != prio.begin())
      {
        prio.erase(again);
        prio.push_front(nearest_key);
      }
    };
    const int pin_max_horiz = RelightMissPinMaxHoriz();
    const int min_cy_pin =
        FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE);
    const int max_cy_pin = FloorDiv(max_y, CHUNK_SIZE);
    int pinned = 0;
    std::vector<std::pair<int, glm::ivec2>> near_empty;
    near_empty.reserve(
        static_cast<size_t>((pin_max_horiz * 2 + 1) * (pin_max_horiz * 2 + 1)));
    for (int dx = -pin_max_horiz; dx <= pin_max_horiz; ++dx)
    {
      for (int dz = -pin_max_horiz; dz <= pin_max_horiz; ++dz)
      {
        const int horiz = std::max(std::abs(dx), std::abs(dz));
        if (horiz > pin_max_horiz)
        {
          continue;
        }
        const glm::ivec2 col(focus_horiz.x + dx, focus_horiz.z + dz);
        if (!world.IsPendingLightBeforeMesh(col))
        {
          continue;
        }
        bool softdefer_empty = false;
        for (int cy = min_cy_pin; cy <= max_cy_pin; ++cy)
        {
          const glm::ivec3 coord(col.x, cy, col.y);
          if (world.MeshService->HasGreedyMesh(coord) &&
              !world.MeshService->HasDrawableGreedyMesh(coord))
          {
            softdefer_empty = true;
            break;
          }
        }
        if (!softdefer_empty)
        {
          continue;
        }
        near_empty.emplace_back(horiz, col);
      }
    }
    std::stable_sort(near_empty.begin(), near_empty.end(),
                     [](const auto &a, const auto &b)
                     { return a.first > b.first; });
    // Pin farthest first so nearest ends at front after push_front.
    if (!hold_nh2)
    {
      for (const auto &entry : near_empty)
      {
        if (pinned >= 4)
        {
          break;
        }
        const glm::ivec2 key(entry.second.x * CHUNK_SIZE,
                             entry.second.y * CHUNK_SIZE);
        pin_key(key);
        ++pinned;
      }
    }
    // Era40 / P1: pin FOV miss witness. Hold nh≤2 pending until MarkRelit.
    const auto &phys = world.GetPhysicsTelemetry();
    if (phys.FocusMissingMesh > 0 &&
        (hold_nh2 || ShouldPreferMissFinalizeBand(phys.MissHoriz) ||
         phys.MissHoriz <= RelightMissPinMaxHoriz()))
    {
      const glm::ivec2 miss_col(phys.MissCx, phys.MissCz);
      bool undrawn = false;
      for (int cy = min_cy_pin; cy <= max_cy_pin; ++cy)
      {
        const glm::ivec3 coord(miss_col.x, cy, miss_col.y);
        if (world.MeshService->HasGreedyMesh(coord) &&
            !world.MeshService->HasDrawableGreedyMesh(coord))
        {
          undrawn = true;
          break;
        }
      }
      const bool pending_or_void =
          world.IsPendingLightBeforeMesh(miss_col) || undrawn;
      const glm::ivec2 miss_key(miss_col.x * CHUNK_SIZE,
                                miss_col.y * CHUNK_SIZE);
      const bool already_in_fifo =
          PendingTerrainColumnRelightKeys.count(miss_key) != 0;
      if (pending_or_void &&
          (already_in_fifo ||
           ShouldForceMissColumnFifoEnqueue(/*miss=*/true, pending_or_void,
                                            already_in_fifo,
                                            phys.RelightWitnessHoldN / 60)))
      {
        pin_key(miss_key);
      }
    }
  }

  RelightCapturePass<glm::ivec2> capture_pass;
  int skipped_inflight = 0;
  const bool moving = world.GetLastMovementSpeed() >
                      world.ProceduralTemplate.MovementPrefetchThreshold;
  // FP-E2.3: post-stop VB stuck — escalate priority insert after 20s no
  // progress.
  if (!moving && (vb_no_ticket_n > 0 || vb_focus_n >= 20))
  {
    static int stop_vb_stuck_frames = 0;
    static int last_stop_vb_no_ticket = -1;
    static int stop_vb_focus_plateau_frames = 0;
    static int last_stop_vb_focus = -1;
    if (last_stop_vb_no_ticket >= 0 && vb_no_ticket_n >= last_stop_vb_no_ticket)
    {
      ++stop_vb_stuck_frames;
    }
    else
    {
      stop_vb_stuck_frames = 0;
    }
    last_stop_vb_no_ticket = vb_no_ticket_n;
    if (last_stop_vb_focus >= 0 &&
        vb_focus_n >= std::max(20, last_stop_vb_focus - 2))
    {
      ++stop_vb_focus_plateau_frames;
    }
    else
    {
      stop_vb_focus_plateau_frames = 0;
    }
    last_stop_vb_focus = vb_focus_n;
    world.GetPhysicsTelemetryMutable().StopVbStuckFrames =
        std::max(stop_vb_stuck_frames, stop_vb_focus_plateau_frames);
    if (stop_vb_stuck_frames > 1200 || stop_vb_focus_plateau_frames > 600)
    {
      std::vector<glm::ivec2> stuck_cols;
      world.CollectPendingLightFocusColumns(focus_horiz, focus_radius,
                                            stuck_cols,
                                            /*max_cols=*/6);
      for (const glm::ivec2 &col : stuck_cols)
      {
        const glm::ivec2 col_key(col.x * CHUNK_SIZE, col.y * CHUNK_SIZE);
        if (!PendingTerrainColumnRelightKeys.count(col_key))
        {
          EnqueueTerrainColumnRelight(col_key.x, col_key.y, /*priority=*/true,
                                      world.ProceduralTemplate.MinHeight, max_y,
                                      __FUNCTION__, &world);
        }
        else
        {
          PromoteTerrainColumnRelight(col_key);
        }
        ++RelightFifoPriorityInsertN;
      }
    }
  }

  bool draw_gate_target_pinned = false;
  std::vector<glm::ivec2> draw_gate_target_keys;
  // RecentRendererDrawGateRejections is the direct view-level observation.
  // Do not require the separately sampled VisibleBlack census as a second
  // gate: its update cadence can leave zero here while real draw candidates
  // were rejected in the previous render frame.
  if (async_bg && world.MeshService)
  {
    std::vector<DrawGateRelightTarget> draw_gate_targets;
    const int draw_gate_radius =
        std::min(focus_radius, RelightMissPinMaxHoriz());
    world.CollectDrawGateRelightTargets(focus_chunk, draw_gate_radius,
                                        draw_gate_targets,
                                        kVisibleDrawGateRelightTargetLimit);
    std::vector<glm::ivec2> protected_visible_columns;
    protected_visible_columns.reserve(draw_gate_targets.size());
    for (const DrawGateRelightTarget &target : draw_gate_targets)
    {
      if (!target.settled_mesh_repair)
      {
        protected_visible_columns.emplace_back(target.column.x,
                                               target.column.y);
      }
    }
    for (auto target_it = draw_gate_targets.rbegin();
         target_it != draw_gate_targets.rend(); ++target_it)
    {
      const DrawGateRelightTarget &target = *target_it;
      const glm::ivec2 draw_gate_target_key{target.column.x * CHUNK_SIZE,
                                            target.column.y * CHUNK_SIZE};
      // Avoid duplicate capture debt while the column is already being
      // repaired. A queued entry still receives the witness band so it can
      // survive the top-down remainder.
      const bool already_queued =
          IsTerrainColumnRelightQueued(draw_gate_target_key);
      const glm::ivec2 target_column(target.column.x, target.column.y);
      const bool already_inflight =
          world.IsAsyncRelightColumnInFlight(target_column);
      uint8_t draw_gate_admission_outcome = 0;
      int draw_gate_victim_horiz = -1;
      bool target_pinned = false;
      if (target.settled_mesh_repair)
      {
        bool repair_queued = false;
        target_pinned = world.QueueSettledDrawGateMeshRepair(
            target.rejected_slice, &repair_queued);
        // 11=queued an exact mesh-only repair, 12=not admitted, 13=kept an
        // existing repair ticket pinned while its mesh owner/backoff settles.
        draw_gate_admission_outcome =
            !target_pinned ? 12 : (repair_queued ? 11 : 13);
      }
      else if (already_queued || !already_inflight)
      {
        target_pinned = EnqueueVisibleDrawGateRelight(
            draw_gate_target_key.x, draw_gate_target_key.y, target.min_world_y,
            target.max_world_y, focus_chunk, draw_gate_radius,
            protected_visible_columns, &draw_gate_admission_outcome,
            &draw_gate_victim_horiz);
      }
      else
      {
        draw_gate_admission_outcome = 8;
      }
      if (target_pinned)
      {
        draw_gate_target_pinned = true;
        if (std::find(draw_gate_target_keys.begin(),
                      draw_gate_target_keys.end(),
                      draw_gate_target_key) == draw_gate_target_keys.end())
        {
          draw_gate_target_keys.push_back(draw_gate_target_key);
        }
        if (!target.settled_mesh_repair)
        {
          RelightMarkers.MergeBand(draw_gate_target_key, RelightBandKind::DrawGate,
                                   {target.min_world_y, target.max_world_y});
        }
      }
      if (UJobStageTrace::VisualBlackTraceEnabled())
      {
        VisualBlackTraceRecord trace{};
        trace.sample_kind = 3;
        trace.cx = target.rejected_slice.x;
        trace.cy = target.rejected_slice.y;
        trace.cz = target.rejected_slice.z;
        trace.focus_cx = focus_chunk.x;
        trace.focus_cz = focus_chunk.z;
        trace.frame_epoch = world.GetStreamingFrameEpoch();
        trace.camera_x = focus_block.x;
        trace.camera_y = focus_block.y;
        trace.camera_z = focus_block.z;
        trace.draw_gate_ready = 0;
        trace.draw_gate_repair_mode = target.settled_mesh_repair ? 1u : 0u;
        trace.flags = target_pinned
                          ? 4u
                          : (already_inflight && !already_queued ? 1u : 2u);
        trace.cause = draw_gate_admission_outcome;
        trace.face_debt_mask = static_cast<uint8_t>(
            std::clamp(draw_gate_victim_horiz, 0, static_cast<int>(UINT8_MAX)));
        trace.relight_y_band_defined = 1;
        trace.relight_band_min_y = target.min_world_y;
        trace.relight_band_max_y = target.max_world_y;
        if (const ChunkRenderDemandRecord *demand =
                world.GetRenderDemandStore().Find(target.rejected_slice))
        {
          trace.world_epoch = demand->world_epoch;
          trace.demand_incarnation = demand->incarnation;
          trace.attempt_id =
              demand->has_active_attempt ? demand->active_attempt_id : 0;
          trace.desired_geom_rev = demand->desired_geom_rev;
          trace.desired_light_rev = demand->desired_light_rev;
          trace.demand_published_geom_rev = demand->published_geom_rev;
          trace.demand_published_light_rev = demand->published_light_rev;
          trace.settled_light_rev = demand->settled_light_rev;
          trace.has_settled_light = demand->has_settled_light ? 1u : 0u;
          trace.active_stage = static_cast<uint8_t>(demand->active_stage);
        }
        if (const UChunk *chunk =
                world.GetBlockWorld().GetChunkManager().GetChunk(
                    target.rejected_slice))
        {
          trace.non_air_blocks = chunk->GetNonAirCount();
          trace.chunk_content_revision = chunk->GetContentRevision();
          trace.incarnation = chunk->GetIncarnation();
          trace.field_light_rev = chunk->GetLightFieldRevision();
        }
        if (world.MeshService)
        {
          const auto &cache = world.MeshService->GetCache();
          trace.mesh_work_owner_flags =
              (cache.IsChunkMeshDirty(target.rejected_slice) ? 1u << 0 : 0u) |
              (world.MeshService->HasInflightMeshBuild(target.rejected_slice)
                   ? 1u << 1
                   : 0u) |
              (cache.IsRemeshAfterApplyPending(target.rejected_slice) ? 1u << 2
                                                                      : 0u) |
              (cache.IsPendingGpuApply(target.rejected_slice) ? 1u << 3 : 0u) |
              (cache.IsPendingGpuQueued(target.rejected_slice) ? 1u << 4 : 0u) |
              (cache.IsPendingGpuKickedOrDispatched(target.rejected_slice)
                   ? 1u << 5
                   : 0u) |
              (cache.IsGpuExtractInFlight(target.rejected_slice) ? 1u << 6
                                                                 : 0u) |
              (cache.HasPendingCaptureWork(target.rejected_slice) ? 1u << 7
                                                                  : 0u);
          trace.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
              target.rejected_slice, trace.mesh_dirty_queue_index,
              trace.mesh_dirty_queue_size);
          trace.mesh_revision =
              cache.GetChunkMeshRevision(target.rejected_slice);
          const MeshPublishRevs published =
              cache.GetMeshPublishRevs(target.rejected_slice);
          trace.published_geom_rev = published.geom_rev;
          trace.published_light_rev = published.light_rev;
          trace.meshed_light_rev =
              cache.GetMeshedLightRevision(target.rejected_slice);
        }
        const TerrainColumnRelightQueueInfo queue_info =
            GetTerrainColumnRelightQueueInfo(draw_gate_target_key);
        trace.relight_queue_kind =
            queue_info.deferred_visible && !queue_info.keyed
                ? 6
                : (queue_info.deferred_far && !queue_info.keyed
                       ? 7
                       : (!queue_info.keyed
                              ? 0
                              : (!queue_info.in_deque
                                     ? 3
                                     : (queue_info.priority ? 1 : 2))));
        trace.relight_queue_index = queue_info.queue_index;
        trace.relight_queue_size = queue_info.queue_size;
        UJobStageTrace::NoteVisualBlack(trace);
      }
    }
  }

  // Capture() is main-thread and copies a 3x3 column band. Idle used to allow
  // 48–56 Captures/frame with no wall budget → 15–52s spikes and multi-GB
  // snapshot high-water (manual 220018). Always bound Capture wall time.
  // Manual 102936: full-column Capture still ~1.6s — split into top-down Y
  // bands (RelightCaptureBandCy). SoftDefer keeps PendingLight until the
  // final band (finalize_pending_gate=false on partial).
  // Phase B: budgets from RuntimeTuning / streaming_tune.json.
  // Era41b: enter FOV lit pass uses elevated Capture wall to feed workers.
  double capture_drain_budget_ms =
      enter_fov_lit ? static_cast<double>(tune.EnterFovLitCaptureDrainMs)
                    : (moving ? static_cast<double>(tune.CaptureDrainMovingMs)
                              : static_cast<double>(tune.CaptureDrainIdleMs));
  // Narrow PendingLight bands are cheaper now; when focus still has missing
  // mesh plus light debt, allow a bit more Capture time so relight can clear
  // the gate instead of holding mesh_async at 0 for many seconds.
  if (!enter_fov_lit && async_bg && visual_holes && focus_pending_mid)
  {
    capture_drain_budget_ms =
        moving ? static_cast<double>(tune.CaptureDrainHolesMovingMs)
               : static_cast<double>(tune.CaptureDrainHolesIdleMs);
    if (focus_pending_high)
    {
      capture_drain_budget_ms =
          moving ? static_cast<double>(tune.CaptureDrainHighPendingMovingMs)
                 : static_cast<double>(tune.CaptureDrainHighPendingIdleMs);
    }
  }
  const double capture_hot_mult =
      std::max(1.0, static_cast<double>(tune.CaptureHotFrameMult));
  const double capture_hot_skip_ms = capture_drain_budget_ms * capture_hot_mult;
  const double frame_ms_so_far = world.GetWallFrameDelta() * 1000.0;
  // Hot SoftDefer bypass: at most one Capture so cruise hitch stays bounded.
  // Async SoftDefer hole may enqueue even when wall is high (see drain_one).
  int bg_cap = max_bg_columns;
  if (enter_fov_lit && vb_no_ticket_n >= 10)
  {
    bg_cap = std::max(bg_cap, 3);
  }
  else if (enter_fov_lit && vb_no_ticket_n > 0)
  {
    bg_cap = std::max(bg_cap, 2);
  }
  // S2 step A: cruise ≤CaptureMovingBgCap (worker Capture hung — TD-ARCH-015).
  // Era36 B2: dynamic cap based on pending light pressure.
  // Era41b: enter FOV lit keeps caller Capture budget (feed async workers).
  // Cruise SOTA: moving+holes never raise bg above dynamic cap; narrow band_cy.
  int band_cy = std::max(0, tune.RelightCaptureBandCy);
  if (moving && !enter_fov_lit)
  {
    const auto &telem = world.GetPhysicsTelemetry();
    int dynamic_cap = tune.CaptureMovingBgCap;
    // P5 / ColdSupply S1: raise above base 1 when Apply unit cheap; high PL
    // ignores one-frame fifo_drop if pin stable. Do not lift RuntimeTuning
    // base.
    if (ShouldAllowDynamicCaptureMovingBgCap(
            telem.RelightFifoDropNPrev, telem.RelightFifoPinDropNPrev,
            telem.RelightApplyMsPrev, telem.RelightApplyNPrev,
            pending_light_focus_n))
    {
      dynamic_cap = DynamicCaptureMovingBgCap(pending_light_focus_n,
                                              tune.CaptureMovingBgCap);
    }
    bg_cap = ClampCaptureMovingBgCapWithHoles(bg_cap, moving, visual_holes,
                                              dynamic_cap);
  }
  // ColdFix P1 / RateMatch R1: admit depth = Apply capacity (apply_n_prev+1),
  // not raw worker max_inflight — SoftDefer/miss keep floor of 1.
  if (!enter_fov_lit)
  {
    const auto &telem = world.GetPhysicsTelemetry();
    const int completed_n = static_cast<int>(world.GetRelightCompletedSize());
    const int inflight_n = world.GetAsyncRelightInFlightCount();
    const bool consume_mode =
        IsTicketedVbConsumeMode(vb_no_ticket_n, telem.VisibleBlackFocusN,
                                telem.VisibleBlackStalledN, moving);
    const double unit_ms_prev =
        telem.RelightApplyNPrev > 0
            ? (telem.RelightApplyMsPrev /
               static_cast<double>(telem.RelightApplyNPrev))
            : telem.RelightApplyMsPrev;
    const double light_unit =
        telem.RelightApplyNPrev > 0
            ? telem.RelightApplyLightMsPrev /
                  static_cast<double>(telem.RelightApplyNPrev)
            : 0.0;
    const double install_unit =
        telem.RelightApplyNPrev > 0
            ? telem.RelightApplyInstallMsPrev /
                  static_cast<double>(telem.RelightApplyNPrev)
            : 0.0;
    const int depth_cap = RelightCapturePipelineDepthCap(
        telem.RelightApplyNPrev, max_inflight,
        static_cast<double>(tune.MissReservedMs), unit_ms_prev, light_unit,
        install_unit, completed_n, telem.RelightFifoN, tune.RelightFifoSoftCap,
        telem.PendingLightN, consume_mode);
    // I15-A2: stop consume_mode keeps Capture refill floor.
    if (consume_mode && !moving)
    {
      bg_cap = std::max(bg_cap, 3);
    }
    // G1: moving cruise with FullyDarkPendingRepair debt — raise Capture so
    // Apply has completed work (stall→repair left consume on but bg stayed 1).
    if (consume_mode && moving && telem.VisibleBlackFullyDarkRepairN >= 20)
    {
      bg_cap = std::max(bg_cap, 2);
    }
    const int fifo_soft_cap = tune.RelightFifoSoftCap;
    const bool fifo_starve =
        telem.RelightFifoN >= 50 ||
        (fifo_soft_cap > 0 && telem.RelightFifoN >= fifo_soft_cap / 2);
    if (!ShouldAdmitRelightCapture(completed_n, inflight_n, depth_cap))
    {
      const bool soft_defer_or_miss =
          (visual_holes && focus_pending_mid) ||
          (visual_holes &&
           ShouldPreferMissFinalizeBand(world.GetPhysicsTelemetry().MissHoriz));
      bg_cap = SoftDeferCaptureFloorWhenDepthFull(
          soft_defer_or_miss, 0, completed_n, fifo_starve, telem.RelightFifoN,
          telem.RelightApplyNPrev);
    }
    if (fifo_soft_cap > 0 && telem.RelightFifoN >= (fifo_soft_cap * 2) / 3 &&
        completed_n < 2)
    {
      const double light_unit =
          telem.RelightApplyNPrev > 0
              ? telem.RelightApplyLightMsPrev /
                    static_cast<double>(telem.RelightApplyNPrev)
              : 0.0;
      if (ShouldSuppressProducerBoostWhenConsumerBoundP9(
              telem.RelightApplyNPrev, telem.RelightFifoN, fifo_soft_cap,
              static_cast<ApplyBinding>(telem.ApplyBindingPrev), light_unit,
              static_cast<double>(tune.MissReservedMs), completed_n))
      {
        bg_cap = std::min(bg_cap, 1);
      }
    }
    bg_cap = RelightCaptureBgFloorForFifoStarve(
        bg_cap, telem.RelightFifoN, fifo_soft_cap, completed_n, inflight_n,
        RelightApplyCapUnitMs(unit_ms_prev, light_unit, install_unit));
    // P10: sim kill clamps boosts only — keep Completed-empty refill ≤3.
    bg_cap = ClampCaptureBgAfterSimKill(
        bg_cap, ShouldKillProducerBoostOnSimHot(telem.SimMsPrev), completed_n,
        telem.RelightFifoN);
  }
  if (!enter_fov_lit && frame_ms_so_far >= capture_hot_skip_ms &&
      visual_holes && focus_pending_mid)
  {
    const auto &telem_hot = world.GetPhysicsTelemetry();
    const int fifo_soft = tune.RelightFifoSoftCap;
    const int completed_hot = static_cast<int>(world.GetRelightCompletedSize());
    if (!ShouldBypassCaptureHotSoftDeferClamp(telem_hot.RelightFifoN, fifo_soft,
                                              completed_hot))
    {
      bg_cap = std::min(bg_cap, 1);
    }
  }
  if (enter_fov_lit && vb_no_ticket_n >= 10)
  {
    bg_cap = std::max(bg_cap, 2);
  }
  // FZ2.4-P0b: plateau after nt=0 — raise Capture admit to feed Apply.
  if (!enter_fov_lit && ShouldSuppressPendingLightNote(
                            vb_no_ticket_n, pending_light_focus_n,
                            world.GetPhysicsTelemetry().VisibleBlackFocusN))
  {
    const auto &telem_pl = world.GetPhysicsTelemetry();
    const int fifo_soft = tune.RelightFifoSoftCap;
    if (!ShouldSuppressProducerBoostWhenConsumerBoundP9(
            telem_pl.RelightApplyNPrev, telem_pl.RelightFifoN, fifo_soft,
            static_cast<ApplyBinding>(telem_pl.ApplyBindingPrev),
            telem_pl.RelightApplyNPrev > 0
                ? telem_pl.RelightApplyLightMsPrev /
                      static_cast<double>(telem_pl.RelightApplyNPrev)
                : 0.0,
            static_cast<double>(tune.MissReservedMs),
            static_cast<int>(world.GetRelightCompletedSize())) &&
        !ShouldKillProducerBoostOnSimHot(telem_pl.SimMsPrev))
    {
      bg_cap =
          std::max(bg_cap, std::max(2, EnterFovRelightCaptureBudget() / 2));
    }
  }
  // P11: final floor after all late clamps (hot SoftDefer / plateau).
  if (!enter_fov_lit)
  {
    const auto &telem_final = world.GetPhysicsTelemetry();
    const int completed_final =
        static_cast<int>(world.GetRelightCompletedSize());
    const int fifo_soft_final = tune.RelightFifoSoftCap;
    const double unit_ms_final =
        telem_final.RelightApplyNPrev > 0
            ? (telem_final.RelightApplyMsPrev /
               static_cast<double>(telem_final.RelightApplyNPrev))
            : telem_final.RelightApplyMsPrev;
    const double light_unit_final =
        telem_final.RelightApplyNPrev > 0
            ? telem_final.RelightApplyLightMsPrev /
                  static_cast<double>(telem_final.RelightApplyNPrev)
            : 0.0;
    const double install_unit_final =
        telem_final.RelightApplyNPrev > 0
            ? telem_final.RelightApplyInstallMsPrev /
                  static_cast<double>(telem_final.RelightApplyNPrev)
            : 0.0;
    bg_cap = RelightCaptureBgFloorForFifoStarve(
        bg_cap, telem_final.RelightFifoN, fifo_soft_final, completed_final,
        world.GetAsyncRelightInFlightCount(),
        RelightApplyCapUnitMs(unit_ms_final, light_unit_final,
                              install_unit_final));
    bg_cap = ClampCaptureBgAfterSimKill(
        bg_cap, ShouldKillProducerBoostOnSimHot(telem_final.SimMsPrev),
        completed_final, telem_final.RelightFifoN);
  }
  band_cy = EffectiveRelightCaptureBandCy(
      band_cy, moving && !enter_fov_lit, visual_holes,
      FloorDiv(world.ProceduralTemplate.MinHeight, CHUNK_SIZE));
  // G1: sticky hitch + FullyDark repair — clamp Capture flood (193536 wall~113
  // @cap=8). 195525: wall>50@cap≤3 cut Apply too hard (miss_stuck↑); only clamp
  // past ~80ms when thrash is clear.
  {
    const auto &telem_hitch = world.GetPhysicsTelemetry();
    if (!enter_fov_lit && frame_ms_so_far > 80.0 &&
        telem_hitch.VisibleBlackFullyDarkRepairN >= 20)
    {
      bg_cap = std::min(bg_cap, 3);
    }
  }
  // Visible FirstMesh slices can be held behind PendingLight debt even after
  // they have an executable FIFO owner. Streaming may pass a one-column
  // budget here, which leaves the relight worker underfed despite an active
  // near-FOV repair target. Keep this near-FOV boost limited to a short
  // in-flight queue: m13 showed that filling the full worker allowance moved
  // the bottleneck into first-mesh scheduling. Exact draw-gate work retains
  // its existing exception. Time budget, completed-queue backpressure and
  // worker limit still bound the capture loop.
  // M120 observed stale vertex-light debt with a one-column capture cap while
  // async inflight stayed near two of forty slots, the completion queue was
  // empty, and memory pressure was absent. Let that measured debt use the same
  // small refill headroom as a near-FOV pending-light target.
  const bool stale_vertex_light_capture_headroom =
      world.GetPhysicsTelemetry().DrawOracleStaleVertexLightN > 0 &&
      world.GetAsyncRelightInFlightCount() < std::min(max_inflight, 2);
  const bool near_fov_capture_headroom =
      near_fov_pending_light_n > 0 &&
      world.GetAsyncRelightInFlightCount() < std::min(max_inflight, 2);
  if (async_bg &&
      (draw_gate_target_pinned || near_fov_capture_headroom ||
       stale_vertex_light_capture_headroom) &&
      world.GetPhysicsTelemetry().MemoryPressure == 0 &&
      world.GetAsyncRelightInFlightCount() < max_inflight &&
      world.GetRelightCompletedSize() < 2)
  {
    bg_cap = std::max(bg_cap, 2);
  }
  {
    auto &telem = world.GetPhysicsTelemetryMutable();
    telem.CaptureBgCapN = bg_cap;
    telem.CaptureBandCy = band_cy;
  }
  if (async_bg)
    world.ReconcileAsyncRelightColumnInFlight();
  const auto drain_loop_t0 = std::chrono::high_resolution_clock::now();
  auto drain_one = [&]()
  {
    if (capture_pass.Captures() >= bg_cap || !capture_pass.CanContinue())
    {
      capture_telem.RelightCaptureStopReason = 3;
      return false;
    }
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - drain_loop_t0)
            .count();
    if (elapsed_ms >= capture_drain_budget_ms)
    {
      capture_telem.RelightCaptureStopReason = 4;
      return false;
    }
    // Frame already far over Capture budget (sticky hitch) — skip this frame.
    // SoftDefer hole exception: cruise wall often 40–200ms from stream, so the
    // hot-frame skip starved Capture (fifo~96, rd≈0, miss=1 16s+).
    // SoftDefer hole: async enqueue is cheap — always allow one even on hot
    // frames (startup wall 280–450 blocked @sync_skip and plated cold=6). Sync
    // Capture still skips when wall ≥ CaptureSyncSkipWallMs.
    if (capture_pass.Captures() == 0 && frame_ms_so_far >= capture_hot_skip_ms)
    {
      const bool soft_defer_hole = visual_holes && focus_pending_mid;
      // Era40: miss rim (horiz<=4) also bypasses hot-frame Capture skip.
      const bool miss_rim_pin =
          visual_holes &&
          ShouldPreferMissFinalizeBand(world.GetPhysicsTelemetry().MissHoriz,
                                       moving ? kVisualStageNearFovHoriz
                                              : kVisualStageLitDrawableHoriz);
      // Idle PendingLight progress (TD-ARCH-010): when holes=0 the SoftDefer
      // exception never fired and FIFO stalled. Allow one Capture/enqueue if
      // inflight is empty and wall is not catastrophic.
      const bool idle_pending_progress =
          !moving && focus_pending_mid &&
          world.GetAsyncRelightInFlightCount() == 0 &&
          frame_ms_so_far <
              static_cast<double>(tune.CaptureIdlePendingMaxWallMs);
      const bool draw_gate_hot_bypass =
          async_bg && draw_gate_target_pinned &&
          std::any_of(
              draw_gate_target_keys.begin(), draw_gate_target_keys.end(),
              [&](glm::ivec2 target_key)
              {
                return PendingTerrainColumnRelightKeys.count(target_key) != 0 ||
                       DeferredVisibleDrawGateRelightYBands.count(target_key) !=
                           0;
              });
      if (!enter_fov_lit && !soft_defer_hole && !miss_rim_pin &&
          !idle_pending_progress && !draw_gate_hot_bypass)
      {
        capture_telem.RelightCaptureStopReason = 5;
        return false;
      }
      if (!async_bg &&
          frame_ms_so_far >= static_cast<double>(tune.CaptureSyncSkipWallMs) &&
          !idle_pending_progress)
      {
        capture_telem.RelightCaptureStopReason = 6;
        return false;
      }
    }
    const int inflight_now = world.GetAsyncRelightInFlightCount();
    capture_telem.RelightCaptureInFlightN = inflight_now;
    // Keep the FIFO entry and its exact band until World can own it.
    // Only the main thread admits new World requests.
    if (async_bg && (inflight_now >= max_inflight || !world.HasAsyncRelightAdmissionRoom()))
    {
      capture_telem.RelightCaptureStopReason = 7;
      return false;
    }
    if (async_bg && GetPendingTerrainColumnRelightCount() != 0)
    {
      // Generation and meshing share these slots with relight. Keep the
      // priority, exact band and boundary marker in the FIFO while full.
      // The builder still acquires its own slot and handles a racing denial.
      const auto pool = UPipelineAdmission::Get().ReadReservations();
      if (pool.work_slots >= pool.work_slot_limit)
      {
        const auto front = !PendingTerrainColumnRelightsPriority.empty()
                               ? PendingTerrainColumnRelightsPriority.front()
                               : PendingTerrainColumnRelights.front();
        TraceMeshRelight(&world, RelightMarkers, front / CHUNK_SIZE,
                         GetPendingTerrainColumnRelightCount(), "wait", "worker_slots");
        capture_telem.RelightCaptureStopReason = 7;
        return false;
      }
    }
    PrioritizeNearestTerrainColumnRelight(
        world, focus_chunk, RelightMissPinMaxHoriz(), /*scan_cap=*/64, async_bg);
    bool dequeued_priority = false;
    const auto next_column = cutum::PopRelightColumn(
        PendingTerrainColumnRelightsPriority, PendingTerrainColumnRelights,
        [&](glm::ivec2 key)
        {
          const glm::ivec2 column(FloorDiv(key.x, CHUNK_SIZE), FloorDiv(key.y, CHUNK_SIZE));
          if (capture_pass.Waiting(key) ||
              (async_bg && world.IsAsyncRelightColumnInFlight(column)))
            return RelightQueueDecision::Wait;
          if (HasTerrainRelightCaptureInput(world, column, async_bg))
            return RelightQueueDecision::Capture;
          if (!world.Streaming || world.Streaming->HasColumnWorkRetentionOwner(
                                      world, column, focus_chunk, relight_retention_radius))
            return RelightQueueDecision::Wait;
          RetireTerrainRelightColumnState(key, "capture_outside_interest");
          return RelightQueueDecision::Retire;
        },
        dequeued_priority);
    if (!next_column)
    {
      capture_telem.RelightCaptureStopReason = 8;
      return false;
    }
    const glm::ivec2 col = *next_column;
    TraceMeshRelight(&world, RelightMarkers, col / CHUNK_SIZE,
                     GetPendingTerrainColumnRelightCount(),
                     "pop", dequeued_priority ? "priority" : "ordinary");
    const int queue_size_after_dequeue = static_cast<int>(
        dequeued_priority ? PendingTerrainColumnRelightsPriority.size()
                          : PendingTerrainColumnRelights.size());
    if (audit_relight)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "capture dequeue column=(" +
              std::to_string(FloorDiv(col.x, CHUNK_SIZE)) + "," +
              std::to_string(FloorDiv(col.y, CHUNK_SIZE)) +
              ") queue=" + (dequeued_priority ? "priority" : "fifo") +
              " remaining=" + std::to_string(queue_size_after_dequeue));
    }
    int relight_min = world.ProceduralTemplate.MinHeight;
    int relight_max = max_y;
    const auto band = RelightMarkers.FindBand(col, RelightBandKind::Queued);
    const bool queued_band_defined = band.has_value();
    glm::ivec2 queued_band(world.ProceduralTemplate.MinHeight, max_y);
    if (band)
    {
      queued_band = *band;
      relight_min =
          std::max(world.ProceduralTemplate.MinHeight, band->x);
      relight_max = std::min(max_y, band->y);
      RelightMarkers.EraseBand(col, RelightBandKind::Queued);
      if (relight_max < relight_min)
      {
        relight_min = world.ProceduralTemplate.MinHeight;
        relight_max = max_y;
      }
    }
    const glm::ivec2 ground_xz(FloorDiv(col.x, CHUNK_SIZE),
                               FloorDiv(col.y, CHUNK_SIZE));
    bool exact_draw_gate_band = false;
    bool exact_first_mesh_band = false;
    const bool exact_boundary_dependency_band =
        RelightMarkers.HasBoundary(col);
    const auto retire_boundary_capture = [&]()
    {
      // A different band's capture can leave the deferred exact request live.
      if (exact_boundary_dependency_band &&
          DeferredFarRelightColumns.count(ground_xz) == 0 &&
          PendingTerrainColumnRelightKeys.count(col) == 0)
        RelightMarkers.EraseBoundary(col);
    };
    int retained_band_min = -1;
    int retained_band_max = -1;
    if (async_bg)
    {
      if (const auto visible_band = RelightMarkers.FindBand(col, RelightBandKind::DrawGate))
      {
        const int exact_min =
            std::max(world.ProceduralTemplate.MinHeight, visible_band->x);
        const int exact_max = std::min(max_y, visible_band->y);
        if (exact_max >= exact_min)
        {
          exact_draw_gate_band = true;
          if (queued_band_defined && queued_band != *visible_band)
          {
            retained_band_min =
                std::max(world.ProceduralTemplate.MinHeight, queued_band.x);
            retained_band_max = std::min(max_y, queued_band.y);
          }
          else if (queued_band_defined &&
                   world.IsPendingLightBeforeMesh(ground_xz))
          {
            retained_band_min =
                std::max(world.ProceduralTemplate.MinHeight, queued_band.x);
            retained_band_max = std::min(max_y, queued_band.y);
          }
          else if (!queued_band_defined)
          {
            retained_band_min = world.ProceduralTemplate.MinHeight;
            retained_band_max = max_y;
          }
          relight_min = exact_min;
          relight_max = exact_max;
        }
        else
        {
          RelightMarkers.EraseBand(col, RelightBandKind::DrawGate);
          DeferredVisibleDrawGateRelightYBands.erase(col);
        }
      }
    }
    if (!exact_draw_gate_band)
    {
      if (const auto first_mesh_band = RelightMarkers.FindBand(col, RelightBandKind::FirstMesh))
      {
        const int exact_min = std::max(world.ProceduralTemplate.MinHeight,
                                       first_mesh_band->x);
        const int exact_max = std::min(max_y, first_mesh_band->y);
        if (exact_max >= exact_min)
        {
          exact_first_mesh_band = true;
          // Multiple visible slice demands can coalesce under one column key.
          // Preserve the full owned interval; the surface clamp would otherwise
          // silently replace a missing FirstMesh slice with the surface slice.
          relight_min =
              queued_band_defined
                  ? std::min(std::max(world.ProceduralTemplate.MinHeight,
                                      queued_band.x),
                             exact_min)
                  : exact_min;
          relight_max =
              queued_band_defined
                  ? std::max(std::min(max_y, queued_band.y), exact_max)
                  : exact_max;
        }
        else
        {
          RelightMarkers.EraseBand(col, RelightBandKind::FirstMesh);
        }
      }
    }
    // Surface scheduling is optional; durable requested work cannot be clipped.
    const int requested_relight_min = relight_min;
    const int requested_relight_max = relight_max;
    bool surface_band_adjusted = false;
    const int col_top_y = ColumnTopBlockY(world, ground_xz, max_y);
    if (!exact_draw_gate_band && !exact_first_mesh_band &&
        !exact_boundary_dependency_band &&
        !world.IsPendingLightBeforeMesh(ground_xz))
    {
      const auto col_band = RelightSurfaceBandForColumn(
          focus_block.y, col_top_y, CHUNK_SIZE, max_y, relight_min, relight_max,
          world.ProceduralTemplate.MinHeight);
      surface_band_adjusted =
          col_band.first != relight_min || col_band.second != relight_max;
      relight_min = col_band.first;
      relight_max = col_band.second;
    }
    if (relight_max < relight_min)
    {
      auto &telem = world.GetPhysicsTelemetryMutable();
      if (ColumnSurfaceBandNeedsRelight(world, ground_xz, surface_band_min,
                                        surface_band_max))
      {
        relight_min = surface_band_min;
        relight_max = surface_band_max;
        surface_band_adjusted = true;
        ++telem.RelightSkippedUndergroundN;
        world.TryNotePendingLightBeforeMesh(
            glm::ivec3(ground_xz.x, 0, ground_xz.y), relight_min, relight_max,
            __FUNCTION__);
      }
      else if (world.HasCurrentColumnLightCoverage(
                   ground_xz, requested_relight_min, requested_relight_max))
      {
        if (audit_relight)
        {
          CubatariumLogInfo(
              "RelightAudit",
              "capture discard column=(" + std::to_string(ground_xz.x) + "," +
                  std::to_string(ground_xz.y) +
                  ") reason=surface_band_no_relight_needed requested=" +
                  std::to_string(requested_relight_min) + ":" +
                  std::to_string(requested_relight_max));
        }
        world.ClearPendingLightBeforeMesh(ground_xz);
        ++telem.RelightFalseClearN;
        PendingTerrainColumnRelightKeys.erase(col);
        RelightMarkers.EraseBand(col, RelightBandKind::DrawGate);
        RelightMarkers.EraseBand(col, RelightBandKind::FirstMesh);
        retire_boundary_capture();
        DeferredVisibleDrawGateRelightYBands.erase(col);
        return skipped_inflight < std::max(8, max_bg_columns * 4);
      }
      else
      {
        // Surface heuristics cannot discard an unproven underground band.
        relight_min = requested_relight_min;
        relight_max = requested_relight_max;
        surface_band_adjusted = false;
        world.NotePendingLightBeforeMesh({ground_xz.x, 0, ground_xz.y},
                                         relight_min, relight_max,
                                         "retain_unproven_underground");
      }
    }
    const int horiz_dist = std::max(std::abs(ground_xz.x - focus_horiz.x),
                                    std::abs(ground_xz.y - focus_horiz.z));
    // Top-down Y-band: Capture sky first; requeue remainder after enqueue.
    // SoftDefer keeps PendingLight until the final band — cold hole first-mesh
    // is unblocked via MeshLitGate hole-preview in TickMeshEmerge (not here).
    int remainder_min = 0;
    int remainder_max = 0;
    bool has_remainder = false;
    bool finalize_gate = true;
    if (exact_draw_gate_band)
    {
      // This capture settles only the rejected slice. Preserve the coalesced
      // column work and never clear its wider PendingLight obligation here.
      remainder_min = retained_band_min;
      remainder_max = retained_band_max;
      has_remainder = true;
      finalize_gate = false;
    }
    // P2: miss nh≤2 prefers one surface finalize Capture (no partial Y-band).
    // Rim nh=3–4 keeps split. Era41b: enter FOV lit always finalizes.
    const int vb_focus_n = world.GetPhysicsTelemetry().VisibleBlackFocusN;
    const auto &phys_miss = world.GetPhysicsTelemetry();
    static int telemetry_mismatch_frames = 0;
    if (phys_miss.FocusMissingMesh > 0 && phys_miss.NearMeshRepairPressure == 0 &&
        phys_miss.MissHoriz >= 3 && phys_miss.MissHoriz <= 4)
    {
      ++telemetry_mismatch_frames;
    }
    else
    {
      telemetry_mismatch_frames = 0;
    }
    const bool mismatch_finalize_kick =
        ShouldForceMissFinalizeOnTelemetryMismatch(
            phys_miss.FocusMissingMesh > 0, phys_miss.NearMeshRepairPressure > 0,
            phys_miss.MissHoriz, telemetry_mismatch_frames) ||
        ShouldForceMissFinalizeOnStandWitnessStuck(
            !moving, phys_miss.FocusMissingMesh > 0,
            phys_miss.MissWitnessAgeFramesReport);
    const int finalize_ring =
        moving ? kVisualStageNearFovHoriz : kVisualStageLitDrawableHoriz;
    const bool miss_finalize_band =
        enter_fov_lit || mismatch_finalize_kick ||
        (visual_holes &&
         ShouldPreferMissFinalizeBand(horiz_dist, finalize_ring)) ||
        ShouldFinalizeRelightUnderPlPressure(pending_light_focus_n, horiz_dist,
                                             focus_radius) ||
        ShouldFinalizeRelightUnderVbPressure(vb_no_ticket_n, horiz_dist) ||
        ShouldFinalizeRelightUnderVbSteadyPressure(
            vb_focus_n, pending_light_focus_n, horiz_dist);
    if (!exact_draw_gate_band && !exact_first_mesh_band && async_bg &&
        band_cy > 0 && !miss_finalize_band)
    {
      const int band_h = band_cy * CHUNK_SIZE;
      // Idle focus requests can rebuild the same full band every tick,
      // even without a boundary marker. Resume below proven slices for
      // either producer, or the lower pending sections never get a turn.
      if (const auto pending = world.PendingLightBeforeMesh.find(ground_xz);
          !moving && pending != world.PendingLightBeforeMesh.end())
      {
        relight_max = cutum::PendingBoundaryCaptureTop(
            relight_min, relight_max, band_h, [&](int low, int high)
            {
              return world.HasCurrentColumnLightCoverage(ground_xz, low, high);
            }, pending->second.max_y);
      }
      const int span = relight_max - relight_min;
      if (span > band_h)
      {
        const int band_min = std::max(relight_min, relight_max - band_h + 1);
        if (band_min > relight_min)
        {
          remainder_min = relight_min;
          remainder_max = band_min - 1;
          has_remainder = true;
          relight_min = band_min;
          finalize_gate = false;
        }
      }
    }
    {
      auto &telem = world.GetPhysicsTelemetryMutable();
      telem.RelightCaptureColHoriz = horiz_dist;
      if (finalize_gate)
      {
        const uint64_t epoch = world.GetStreamingFrameEpoch();
        const auto owner = world.PendingLightBeforeMesh.find(ground_xz);
        const auto last_finalize_epoch = owner != world.PendingLightBeforeMesh.end()
            ? owner->second.last_finalize_epoch : std::nullopt;
        const bool band_needs = ColumnSurfaceBandNeedsRelight(
            world, ground_xz, relight_min, relight_max);
        const auto &cap_telem = world.GetPhysicsTelemetry();
        const bool consume_mode = IsTicketedVbConsumeMode(
            cap_telem.VisibleBlackNoTicketN, cap_telem.VisibleBlackFocusN,
            cap_telem.VisibleBlackStalledN);
        const bool plateau_suppress = ShouldSuppressPendingLightNote(
            cap_telem.VisibleBlackNoTicketN, pending_light_focus_n,
            cap_telem.VisibleBlackFocusN);
        const bool consume_finalize_carve = consume_mode && band_needs;
        if (!exact_first_mesh_band && plateau_suppress &&
            cap_telem.RelightApplyNPrev == 0 &&
            world.IsAsyncRelightColumnInFlight(ground_xz) &&
            !consume_finalize_carve)
        {
          finalize_gate = false;
          ++telem.RelightFinalizeDedupN;
        }
        else if (!exact_first_mesh_band &&
                 last_finalize_epoch && epoch >= *last_finalize_epoch &&
                 epoch - *last_finalize_epoch < 4 && !band_needs &&
                 !consume_finalize_carve)
        {
          finalize_gate = false;
          ++telem.RelightFinalizeDedupN;
        }
      }
      telem.RelightCaptureFinalize = finalize_gate ? 1 : 0;
      const int span_y = std::max(0, relight_max - relight_min + 1);
      telem.RelightCaptureBandCySpan = (span_y + CHUNK_SIZE - 1) / CHUNK_SIZE;
    }
    if (async_bg && world.IsAsyncRelightColumnInFlight(ground_xz))
    {
      // Ghost InFlight (worker count 0) — reconcile then fall through.
      // Live in-flight: requeue at end; never erase Keys (Keys-without-deque
      // ghosts blocked MarkRelit with pendf plateau / relight_drain≈0).
      world.ReconcileAsyncRelightColumnInFlight();
      if (world.IsAsyncRelightColumnInFlight(ground_xz) &&
          world.GetAsyncRelightInFlightCount() > 0)
      {
        if (has_remainder)
        {
          RelightMarkers.SetBand(col, RelightBandKind::Queued, {remainder_min, remainder_max});
        }
        else if (relight_min > world.ProceduralTemplate.MinHeight ||
                 relight_max < max_y)
        {
          RelightMarkers.SetBand(col, RelightBandKind::Queued, {relight_min, relight_max});
        }
        // ColdApply A5: do not push_back a second deque entry if already keyed.
        if (PendingTerrainColumnRelightKeys.insert(col).second)
        {
          PendingTerrainColumnRelightsPriority.push_back(col);
        }
        else
        {
          PromoteTerrainColumnRelight(col);
        }
        if (audit_relight)
        {
          CubatariumLogInfo(
              "RelightAudit",
              "capture requeue column=(" + std::to_string(ground_xz.x) + "," +
                  std::to_string(ground_xz.y) + ") reason=inflight queue=" +
                  std::to_string(PendingTerrainColumnRelightKeys.count(col)) +
                  " fifo=" +
                  std::to_string(GetPendingTerrainColumnRelightCount()));
        }
        ++skipped_inflight;
        capture_telem.RelightCaptureStopReason = 9;
        ++capture_telem.RelightCaptureInflightScanN;
        return skipped_inflight < std::max(8, max_bg_columns * 4);
      }
    }
    if (frame_ms_so_far >= capture_hot_skip_ms && async_bg &&
        draw_gate_target_pinned &&
        std::find(draw_gate_target_keys.begin(), draw_gate_target_keys.end(),
                  col) != draw_gate_target_keys.end())
    {
      world.GetPhysicsTelemetryMutable().RelightCaptureHotSkipDrawGate = 1;
    }
    TraceMeshRelight(&world, RelightMarkers, ground_xz,
                     GetPendingTerrainColumnRelightCount(), "submit",
                     async_bg ? "async" : "sync", horiz_dist);
    if (exact_draw_gate_band)
    {
      // Keep the precise rejected slice attached while the request is merely
      // dequeued or requeued behind in-flight work. It is consumed only when
      // the corresponding relight job is actually submitted below.
      RelightMarkers.EraseBand(col, RelightBandKind::DrawGate);
    }
    if (exact_first_mesh_band)
    {
      RelightMarkers.EraseBand(col, RelightBandKind::FirstMesh);
    }
    DeferredVisibleDrawGateRelightYBands.erase(col);
    PendingTerrainColumnRelightKeys.erase(col);
    const auto capture_t0 = std::chrono::high_resolution_clock::now();
    if (audit_relight)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "capture submit column=(" + std::to_string(ground_xz.x) + "," +
              std::to_string(ground_xz.y) +
              ") band=" + std::to_string(relight_min) + ":" +
              std::to_string(relight_max) + " queued=" +
              (queued_band_defined ? (std::to_string(queued_band.x) + ":" +
                                      std::to_string(queued_band.y))
                                   : std::string("none")) +
              " requested=" + std::to_string(requested_relight_min) + ":" +
              std::to_string(requested_relight_max) +
              " surface_adjusted=" + std::to_string(surface_band_adjusted) +
              " focus_y=" + std::to_string(focus_block.y) +
              " column_top=" + std::to_string(col_top_y) +
              " finalize=" + std::to_string(finalize_gate) +
              " draw_gate=" + std::to_string(exact_draw_gate_band) +
              " first_mesh_exact=" + std::to_string(exact_first_mesh_band) +
              " boundary_exact=" +
              std::to_string(exact_boundary_dependency_band) +
              " horiz=" + std::to_string(horiz_dist) +
              " fifo=" + std::to_string(GetPendingTerrainColumnRelightCount()) +
              " inflight=" +
              std::to_string(world.GetAsyncRelightInFlightCount()));
    }
    if (async_bg)
    {
      world.EnqueueAsyncTerrainColumnRelight(
          col.x, col.y, relight_min, relight_max, true, true, finalize_gate,
          exact_draw_gate_band,
          exact_boundary_dependency_band ? "boundary_dependency"
                                         : "streaming_fifo");
    }
    else
    {
      world.RelightTerrainColumn(col.x, col.y, relight_min, relight_max, false);
    }
    // Enqueue also accepts an unchanged transient calculation or an
    // already deferred request without starting an asynchronous job.
    const bool submitted = !async_bg || world.IsAsyncRelightColumnInFlight(ground_xz);
    retire_boundary_capture();
    if (submitted && finalize_gate)
    {
      // Only unfinished light work can benefit from this short retry delay.
      const auto owner = world.PendingLightBeforeMesh.find(ground_xz);
      if (owner != world.PendingLightBeforeMesh.end())
        owner->second.last_finalize_epoch = world.GetStreamingFrameEpoch();
    }
    // A sliced job owns only its captured band. Retain every unproved
    // remainder, including negative sections below the surface heuristic.
    if (has_remainder && world.HasCurrentColumnLightCoverage(
                             ground_xz, remainder_min, remainder_max))
      has_remainder = false;
    if (has_remainder)
    {
      RelightMarkers.MarkBoundary(col);
      // SoftDefer: remainder band must stay hot within focus, otherwise
      // finalize_pending_gate=true can be starved and PendingLight keeps
      // rising while mesh_async stays at 0.
      const bool remainder_priority = horiz_dist <= focus_radius;
      // ColdFix / RateMatch R1: stash when Apply-capacity depth is full.
      const auto &telem = world.GetPhysicsTelemetry();
      const bool consume_mode = IsTicketedVbConsumeMode(
          telem.VisibleBlackNoTicketN, telem.VisibleBlackFocusN,
          telem.VisibleBlackStalledN, moving);
      const double unit_ms_prev =
          telem.RelightApplyNPrev > 0
              ? (telem.RelightApplyMsPrev /
                 static_cast<double>(telem.RelightApplyNPrev))
              : telem.RelightApplyMsPrev;
      const double light_unit =
          telem.RelightApplyNPrev > 0
              ? telem.RelightApplyLightMsPrev /
                    static_cast<double>(telem.RelightApplyNPrev)
              : 0.0;
      const double install_unit =
          telem.RelightApplyNPrev > 0
              ? telem.RelightApplyInstallMsPrev /
                    static_cast<double>(telem.RelightApplyNPrev)
              : 0.0;
      const int depth_cap = RelightCapturePipelineDepthCap(
          telem.RelightApplyNPrev, max_inflight,
          static_cast<double>(tune.MissReservedMs), unit_ms_prev, light_unit,
          install_unit, static_cast<int>(world.GetRelightCompletedSize()),
          telem.RelightFifoN, tune.RelightFifoSoftCap, telem.PendingLightN,
          consume_mode);
      const bool depth_full = !ShouldAdmitRelightCapture(
          static_cast<int>(world.GetRelightCompletedSize()),
          world.GetAsyncRelightInFlightCount(), depth_cap);
      if (depth_full && PendingTerrainColumnRelightKeys.count(col) == 0 &&
          GetPendingTerrainColumnRelightCount() < kTerrainRelightFifoCapacity)
      {
        RelightMarkers.SetBand(col, RelightBandKind::Queued, {remainder_min, remainder_max});
        PendingTerrainColumnRelightKeys.insert(col);
        if (remainder_priority)
        {
          PendingTerrainColumnRelightsPriority.push_back(col);
        }
        else
        {
          PendingTerrainColumnRelights.push_back(col);
        }
      }
      else
      {
        EnqueueTerrainColumnRelight(col.x, col.y, remainder_priority,
                                    remainder_min, remainder_max, __FUNCTION__,
                                    &world);
      }
    }
    const double capture_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - capture_t0)
            .count();
    capture_pass.Record(col, submitted);
    capture_telem.RelightCaptureStopReason = 10;
    // One expensive Capture consumes the frame budget — stop the loop.
    if (capture_ms >= capture_drain_budget_ms)
    {
      return false;
    }
    return true;
  };
  while (drain_one())
  {
  }
  log_capture_state("end", bg_cap, capture_pass.Captures());
  harvest_fifo_overflow();
}

bool UWorldPersistence::HasTerrainRelightCaptureInput(const UWorld &world, glm::ivec2 column,
                                                      bool async_capture) const
{
  const auto &blocks = world.GetBlockWorld();
  if (blocks.GetChunkManager().HasResidentTerrainColumn({column.x, 0, column.y}))
    return true;
  if (!async_capture || !world.MeshService)
    return false;

  // A geometry-free column can still produce a demanded physical AIR field.
  const auto &demand = world.GetRenderDemandStore();
  const auto epoch = world.MeshService->GetCache().GetCaptureStore().WorldEpoch();
  const auto &profile = blocks.GetVerticalProfile();
  for (int cy = profile.MinChunkY(CHUNK_SIZE); cy <= profile.MaxChunkY(CHUNK_SIZE); ++cy)
  {
    const glm::ivec3 coord(column.x, cy, column.y);
    if (demand.HasLightSampleDemand(coord, epoch, world.GetStreamingFrameEpoch()) &&
        blocks.IsKnownAbsentAirChunk(coord))
      return true;
  }
  return false;
}

int UWorldPersistence::GetPendingTerrainColumnRelightCount() const
{
  return static_cast<int>(PendingTerrainColumnRelights.size() +
                          PendingTerrainColumnRelightsPriority.size());
}

std::optional<UWorldPersistence::RelightQueueStorage>
UWorldPersistence::ReadRelightQueueStorage(
    const UWorld &world, const ColumnMetadataQueueBound &queue,
    const DeferredColumnAdmissionSource &deferred,
    const MarkerColumnAdmissionSource &markers) const noexcept
{
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  const auto &m = queue.metadata;
  const auto d = deferred.ColumnsUpper(), n = markers.ColumnsUpper();
  const auto kinds = markers.MarkerEntriesUpper();
  if (!StlSourceStorage::SupportedProfile() || !d || !n || !kinds ||
      !IsColumnMetadataQueueBoundCurrent(world, m.ground, queue) ||
      !IsDeferredColumnAdmissionSourceCurrent(world, deferred) ||
      !IsMarkerColumnAdmissionSourceCurrent(world, markers) ||
      queue.shared_fifo_limit != 96 || queue.visible_limit != 8 ||
      m.fifo_entries != m.lanes[4] || m.lanes[3] > *d ||
      m.markers[1] > *n || m.markers[0] > *kinds)
    return std::nullopt;

  RelightQueueStorage out;
  // Each deque can retain its own peak. Two coordinates per block, plus
  // a partially occupied block at each end, fit a 64-slot doubling map.
  static_assert(sizeof(glm::ivec2) == 8);
  out.fifo = 2 * 64 * (2 * sizeof(glm::ivec2) + sizeof(void *));
  out.key_buckets = PendingTerrainColumnRelightKeys.bucket_count();
  out.visible_buckets = DeferredVisibleDrawGateRelightYBands.bucket_count();
  // Default MSVC hash growth from 8 to 64 to 512. Price the whole
  // bucket vector even after erasure, plus one sentinel per list.
  if (out.key_buckets > 512 || out.visible_buckets > 64)
    return std::nullopt;
  using Key = decltype(PendingTerrainColumnRelightKeys)::value_type;
  using Band = decltype(DeferredVisibleDrawGateRelightYBands)::value_type;
  StlSourceStorage keys, visible, total;
  keys.Buffer(512, 2 * sizeof(void *));
  keys.Add(97 * sizeof(std::_List_node<Key, void *>));
  visible.Buffer(64, 2 * sizeof(void *));
  visible.Add(9 * sizeof(std::_List_node<Band, void *>));
  out.keys = keys.bytes.requested;
  out.visible = visible.bytes.requested;

  using Far = decltype(DeferredFarRelightColumns)::value_type;
  out.deferred_node = sizeof(std::_Tree_node<Far, void *>);
  out.marker_node = UTerrainRelightMarkers::NodeWidth();
  // Individual small node requests. All marker bits share a column node.
  if (!out.marker_node || out.marker_node >= 4096 || out.deferred_node >= 4096 ||
      *d >= SIZE_MAX / out.deferred_node || *n >= SIZE_MAX / out.marker_node ||
      m.markers[2] != (m.markers[1] + 1) * out.marker_node)
    return std::nullopt;
  out.deferred = (*d + 1) * out.deferred_node;
  out.markers = (*n + 1) * out.marker_node;
  for (auto bytes : {out.fifo, out.keys, out.visible, out.deferred, out.markers})
    total.Add(bytes);
  if (!total.bytes.supported || total.bytes.overflow)
    return std::nullopt;
  out.retained_upper = total.bytes.requested;
  return out;
#else
  return std::nullopt;
#endif
}

TerrainRelightQueueSizes UWorldPersistence::GetTerrainRelightQueueSizes() const
{
  return {PendingTerrainColumnRelights.size() + PendingTerrainColumnRelightsPriority.size(),
          PendingTerrainColumnRelightKeys.size(), DeferredFarRelightColumns.size(),
          DeferredVisibleDrawGateRelightYBands.size(), RelightMarkers.MarkerCount(),
          RelightMarkers.ColumnCount(), RelightMarkers.GetAllocationSnapshot().live_bytes};
}

bool UWorldPersistence::IsTerrainColumnRelightQueued(
    glm::ivec2 world_block_key) const
{
  return PendingTerrainColumnRelightKeys.count(RelightColumnOrigin(world_block_key)) != 0;
}

int UWorldPersistence::RetireTerrainRelightColumnState(glm::ivec2 world_block_key, const char *reason)
{
  const glm::ivec2 ground_xz(FloorDiv(world_block_key.x, CHUNK_SIZE),
                             FloorDiv(world_block_key.y, CHUNK_SIZE));
  int removed = static_cast<int>(PendingTerrainColumnRelightKeys.erase(world_block_key));
  removed += EraseTerrainRelightMarkers(world_block_key);
  removed += DeferredVisibleDrawGateRelightYBands.erase(world_block_key);
  if (WorldContext)
  {
    const auto owner = WorldContext->PendingLightBeforeMesh.find(ground_xz);
    if (owner != WorldContext->PendingLightBeforeMesh.end() && owner->second.last_finalize_epoch)
    {
      owner->second.last_finalize_epoch.reset();
      ++removed;
    }
  }
  if (DeferredFarRelightColumns.count(ground_xz) != 0)
  {
    ClearDeferredFarRelightColumn(ground_xz, reason);
    ++removed;
  }
  if (RelightFifoPinValid && RelightFifoPinCx == ground_xz.x &&
      RelightFifoPinCz == ground_xz.y)
  {
    RelightFifoPinValid = false;
    ++removed;
  }
  return removed;
}

int UWorldPersistence::CancelTerrainColumnRelight(glm::ivec2 world_block_key)
{
  world_block_key = RelightColumnOrigin(world_block_key);
  const auto remove_from_queue = [&](std::deque<glm::ivec2> &queue)
  {
    const auto before = queue.size();
    queue.erase(std::remove(queue.begin(), queue.end(), world_block_key), queue.end());
    return static_cast<int>(before - queue.size());
  };
  const int priority_removed = remove_from_queue(PendingTerrainColumnRelightsPriority);
  const int ordinary_removed = remove_from_queue(PendingTerrainColumnRelights);
  const int removed = priority_removed + ordinary_removed +
      RetireTerrainRelightColumnState(world_block_key, "column_evicted");
  if (removed > 0 && IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    const glm::ivec2 ground_xz = world_block_key / CHUNK_SIZE;
    CubatariumLogInfo("RelightAudit",
                      "cancel relight column=(" + std::to_string(ground_xz.x) +
                          "," + std::to_string(ground_xz.y) +
                          ") removed=" + std::to_string(removed));
  }
  return removed;
}

UWorldPersistence::TerrainColumnRelightQueueInfo
UWorldPersistence::GetTerrainColumnRelightQueueInfo(
    glm::ivec2 world_block_key) const
{
  world_block_key = RelightColumnOrigin(world_block_key);
  TerrainColumnRelightQueueInfo out{};
  out.keyed = PendingTerrainColumnRelightKeys.count(world_block_key) != 0;
  out.boundary_dependency = RelightMarkers.HasBoundary(world_block_key);
  out.deferred_visible =
      DeferredVisibleDrawGateRelightYBands.count(world_block_key) != 0;
  const glm::ivec2 ground_xz(FloorDiv(world_block_key.x, CHUNK_SIZE),
                             FloorDiv(world_block_key.y, CHUNK_SIZE));
  const auto far_it = DeferredFarRelightColumns.find(ground_xz);
  out.deferred_far = far_it != DeferredFarRelightColumns.end();
  if (out.deferred_far)
  {
    out.priority = far_it->second.priority;
    out.y_band_defined = far_it->second.y_band.y >= far_it->second.y_band.x;
    out.min_world_y = far_it->second.y_band.x;
    out.max_world_y = far_it->second.y_band.y;
  }

  auto find_position = [&](const std::deque<glm::ivec2> &queue) -> int
  {
    const auto it = std::find(queue.begin(), queue.end(), world_block_key);
    return it == queue.end() ? -1 : static_cast<int>(it - queue.begin());
  };
  const int priority_index =
      find_position(PendingTerrainColumnRelightsPriority);
  if (priority_index >= 0)
  {
    out.priority = true;
    out.in_deque = true;
    out.queue_index = priority_index;
    out.queue_size =
        static_cast<int>(PendingTerrainColumnRelightsPriority.size());
  }
  else
  {
    const int far_index = find_position(PendingTerrainColumnRelights);
    if (far_index >= 0)
    {
      out.in_deque = true;
      out.queue_index = far_index;
      out.queue_size = static_cast<int>(PendingTerrainColumnRelights.size());
    }
  }

  if (const auto band = RelightMarkers.FindBand(world_block_key, RelightBandKind::Queued))
  {
    out.y_band_defined = true;
    out.min_world_y = band->x;
    out.max_world_y = band->y;
  }
  else if (const auto visible_it =
               DeferredVisibleDrawGateRelightYBands.find(world_block_key);
           visible_it != DeferredVisibleDrawGateRelightYBands.end())
  {
    out.y_band_defined = true;
    out.min_world_y = visible_it->second.x;
    out.max_world_y = visible_it->second.y;
  }
  // After displacement the deferred interval owns all merged heights. The
  // narrower first-mesh marker is only a fallback for an unknown interval.
  else if (const auto first_mesh_band =
               RelightMarkers.FindBand(world_block_key, RelightBandKind::FirstMesh);
           !out.y_band_defined && first_mesh_band)
  {
    out.y_band_defined = true;
    out.min_world_y = first_mesh_band->x;
    out.max_world_y = first_mesh_band->y;
  }
  return out;
}

int UWorldPersistence::TrimFarRelightFifoFarthest(glm::ivec3 focus_ground,
                                                  int soft_cap,
                                                  int protect_horiz)
{
  RelightFifoTrimFocusValid = true;
  RelightFifoTrimFocusCx = focus_ground.x;
  RelightFifoTrimFocusCz = focus_ground.z;
  const int protect =
      protect_horiz >= 0 ? protect_horiz : RelightFifoTrimProtectHoriz();
  auto total_fifo = [this]()
  {
    return static_cast<int>(PendingTerrainColumnRelights.size() +
                            PendingTerrainColumnRelightsPriority.size());
  };
  if (soft_cap <= 0 || total_fifo() <= soft_cap)
  {
    return 0;
  }
  const int need = total_fifo() - soft_cap;
  // Phase 5.7.5 / 5.7R: max-heap farthest + survivor rebuild — O(N + D log N)
  // (no per-drop std::find/erase O(N·D)).
  struct HeapEntry
  {
    int dist{0};
    glm::ivec2 key{0};
    bool operator<(const HeapEntry &o) const { return dist < o.dist; }
  };
  auto push_unprotected =
      [&](const std::deque<glm::ivec2> &q, std::priority_queue<HeapEntry> &heap)
  {
    for (const glm::ivec2 &key : q)
    {
      const int cx = FloorDiv(key.x, CHUNK_SIZE);
      const int cz = FloorDiv(key.y, CHUNK_SIZE);
      const int dist = std::max(std::abs(cx - focus_ground.x),
                                std::abs(cz - focus_ground.z));
      if (ShouldProtectRelightFifoTrimVictim(
              cx, cz, RelightFifoPinValid, RelightFifoPinCx, RelightFifoPinCz,
              true, focus_ground.x, focus_ground.z, protect) ||
          dist <= RelightMissPinMaxHoriz())
      {
        continue;
      }
      heap.push(HeapEntry{dist, key});
    }
  };
  std::priority_queue<HeapEntry> far_heap;
  std::priority_queue<HeapEntry> prio_heap;
  push_unprotected(PendingTerrainColumnRelights, far_heap);
  push_unprotected(PendingTerrainColumnRelightsPriority, prio_heap);
  std::unordered_set<glm::ivec2, IVec2Hash> victims;
  victims.reserve(static_cast<size_t>(std::max(0, need)));
  auto take_victim = [&](std::priority_queue<HeapEntry> &heap) -> bool
  {
    while (!heap.empty())
    {
      const HeapEntry top = heap.top();
      heap.pop();
      const glm::ivec2 victim = top.key;
      const int cx = FloorDiv(victim.x, CHUNK_SIZE);
      const int cz = FloorDiv(victim.y, CHUNK_SIZE);
      const int dist = std::max(std::abs(cx - focus_ground.x),
                                std::abs(cz - focus_ground.z));
      if (ShouldProtectRelightFifoTrimVictim(
              cx, cz, RelightFifoPinValid, RelightFifoPinCx, RelightFifoPinCz,
              true, focus_ground.x, focus_ground.z, protect) ||
          dist <= RelightMissPinMaxHoriz())
      {
        continue;
      }
      if (!victims.insert(victim).second)
      {
        continue;
      }
      return true;
    }
    return false;
  };
  while (static_cast<int>(victims.size()) < need)
  {
    if (!PendingTerrainColumnRelights.empty() && take_victim(far_heap))
    {
      continue;
    }
    if (!PendingTerrainColumnRelightsPriority.empty() && take_victim(prio_heap))
    {
      continue;
    }
    ++RelightFifoProtectBlockN;
    break;
  }
  if (victims.empty())
  {
    return 0;
  }
  auto rebuild = [&](std::deque<glm::ivec2> &q, bool priority)
  {
    std::deque<glm::ivec2> kept;
    for (const glm::ivec2 &key : q)
    {
      if (victims.count(key) == 0)
      {
        kept.push_back(key);
      }
      else
      {
        PreserveRelightFifoVictimAsDeferred(key, priority, "farthest_trim");
        PendingTerrainColumnRelightKeys.erase(key);
        RelightMarkers.EraseBand(key, RelightBandKind::Queued);
      }
    }
    q.swap(kept);
  };
  rebuild(PendingTerrainColumnRelights, /*priority=*/false);
  rebuild(PendingTerrainColumnRelightsPriority, /*priority=*/true);
  return static_cast<int>(victims.size());
}

void UWorldPersistence::ClearPendingRelights(const char *reason)
{
  if (IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    const std::string reason_text = reason ? reason : "unspecified";
    CubatariumLogInfo(
        "RelightAudit",
        "clear pending relights reason=" + reason_text + " priority=" +
            std::to_string(PendingTerrainColumnRelightsPriority.size()) +
            " fifo=" + std::to_string(PendingTerrainColumnRelights.size()) +
            " keyed=" + std::to_string(PendingTerrainColumnRelightKeys.size()) +
            " deferred_far=" +
            std::to_string(DeferredFarRelightColumns.size()) +
            " deferred_visible=" +
            std::to_string(DeferredVisibleDrawGateRelightYBands.size()));
    const auto log_key = [&](const char *owner, glm::ivec2 world_key)
    {
      CubatariumLogInfo(
          "RelightAudit",
          "clear pending relight key reason=" + reason_text +
              " owner=" + owner + " column=(" +
              std::to_string(FloorDiv(world_key.x, CHUNK_SIZE)) + "," +
              std::to_string(FloorDiv(world_key.y, CHUNK_SIZE)) + ")");
    };
    for (const auto &key : PendingTerrainColumnRelightsPriority)
    {
      log_key("priority", key);
    }
    for (const auto &key : PendingTerrainColumnRelights)
    {
      log_key("fifo", key);
    }
    for (const auto &entry : DeferredFarRelightColumns)
    {
      CubatariumLogInfo("RelightAudit",
                        "clear pending relight key reason=" + reason_text +
                            " owner=deferred_far column=(" +
                            std::to_string(entry.first.x) + "," +
                            std::to_string(entry.first.y) + ")");
    }
  }
  PendingTerrainColumnRelights.clear();
  PendingTerrainColumnRelightsPriority.clear();
  PendingTerrainColumnRelightKeys.clear();
  RelightMarkers.Clear();
  DeferredVisibleDrawGateRelightYBands.clear();
  DeferredFarRelightRetirement.Clear();
  DeferredFarRelightColumns.clear();
  DeferredColumnAdmissions.Cleared();
  if (WorldContext)
    for (auto &entry : WorldContext->PendingLightBeforeMesh)
      entry.second.last_finalize_epoch.reset();
  LastDeferredFarAgeServiceAttemptAt = {};
  LastDeferredFarAgeServiceWorldKey = {};
  LastDeferredFarAgeServiceWorldKeyValid = false;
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
    TraceChunkResidency("disk_column_complete", ground_coord, ground_coord,
                        state.demand_id, &world.BlockWorld.GetChunkManager());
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
      if (ShouldDeferFarRelightEnqueueOnFifoPressure(
              horiz, RelightMissPinMaxHoriz(), fifo_n, soft_cap, fifo_frac))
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
          GetColumnFlowExecutor().EnqueueForWorld(world, n, ColumnWorkKind::RelightThenMesh,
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
          const std::vector<glm::ivec3> changed_input_chunks{load.coord};
          world.MeshService->QueueMeshDependencyInvalidations(
              world.BlockWorld, changed_input_chunks, "disk_slice_apply");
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
      !PendingAsyncColumnSaveSlices.empty() || LightCompleteSaveInFlight ||
      (intent == ChunkIoDrainIntent::Ordinary &&
       !WorldFolderPath.empty() && LightCompleteDirty))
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
      std::to_string(LightCompleteSaveInFlight ? 1 : 0) +
      " light_flags_dirty=" + std::to_string(LightCompleteDirty ? 1 : 0);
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
        " revision=" + std::to_string(LightCompleteRevision);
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
  case ColumnMetadataOwnerCell::Deferred:return DeferredFarRelightColumns.count({ground.x,ground.z})!=0;
  case ColumnMetadataOwnerCell::Fifo:
  case ColumnMetadataOwnerCell::Visible:
    if(const auto key=RelightBlockOrigin({ground.x,ground.z}))return QueryQueuedMetadataOwnerCell(cell,*key);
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
  out.folder_revision=LightCompleteRevision;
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
     source.folder_revision!=LightCompleteRevision || source.plan_limit!=kMaxPendingTerrainColumnLoads ||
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
  out.folder_revision=LightCompleteRevision;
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
     source.folder_revision!=LightCompleteRevision || source.batch_limit!=UAsyncChunkIO::kMaxOutstandingWrites ||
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
  flags.Hash(LightCompleteColumns);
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
  const auto key=RelightBlockOrigin({ground.x,ground.z});
  return key&&HasQueuedTerrainRelightOwner(*key);
}

ColumnMetadataOwnerSource UWorldPersistence::ReadColumnMetadataOwnerSource(const UWorld &world,glm::ivec3 ground) const noexcept
{
  ground.y=0;ColumnMetadataOwnerSource out;out.world=&world;out.persistence=this;out.storage=ChunkStorage.get();out.ground=ground;
  const auto &manager=world.BlockWorld.GetChunkManager();out.clock=manager.GetInputRevisionIdentity();out.input_revision=manager.GetInputRevision();
  out.frame=world.GetStreamingFrameEpoch();out.folder_revision=LightCompleteRevision;
  out.owned_service=WorldContext==&world&&world.Persistence.get()==this&&TerrainIoSourcesWorldKnown;
  out.save_veto_provenance_known=ChunkStorage&&ChunkStorage->PendingSaveSourceBound(AsyncChunkIo.get());
  if(ChunkStorage){out.storage_identity=ChunkStorage->GetKnownAirEvidenceIdentity();out.storage_revision=ChunkStorage->GetKnownAirEvidenceRevision();}
  for(unsigned i=0;i<static_cast<unsigned>(ColumnMetadataOwnerCell::Count);++i)
    if(const auto owner=QueryColumnMetadataOwnerCell(static_cast<ColumnMetadataOwnerCell>(i),ground))
    {out.covered|=1u<<i;if(*owner)out.owners|=1u<<i;}
  const auto key=RelightBlockOrigin({ground.x,ground.z});out.block_origin_representable=bool(key);
  if(key)
  {
    for(unsigned i=0;i<3;++i)if(RelightMarkers.FindBand(*key,static_cast<RelightBandKind>(i)))out.marker_kinds|=1u<<i;
    if(RelightMarkers.HasBoundary(*key))out.marker_kinds|=8;
  }
  out.lanes={PendingAsyncColumnLoadSlices.size(),PendingAsyncColumnSaveSlices.size(),
    ChunkStorage?ChunkStorage->PendingSaveColumns.size():0,DeferredFarRelightColumns.size(),
    PendingTerrainColumnRelightKeys.size(),DeferredVisibleDrawGateRelightYBands.size()};
  out.fifo_entries=PendingTerrainColumnRelights.size()+PendingTerrainColumnRelightsPriority.size();
  out.markers={RelightMarkers.MarkerCount(),RelightMarkers.ColumnCount(),RelightMarkers.GetAllocationSnapshot().live_bytes};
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
  out.shared_fifo_limit=kTerrainRelightFifoCapacity;
  out.visible_limit=kVisibleDrawGateRelightTargetLimit;
  out.covered=3;out.bound=true;
  if(!IsColumnMetadataQueueBoundCurrent(world,ground,out))out.bound=false;
  return out;
}

bool UWorldPersistence::IsColumnMetadataQueueBoundCurrent(const UWorld &world,glm::ivec3 ground,
    const ColumnMetadataQueueBound &source) const noexcept
{
  return source.Known()&&source.shared_fifo_limit==kTerrainRelightFifoCapacity&&
      source.visible_limit==kVisibleDrawGateRelightTargetLimit&&
      IsColumnMetadataOwnerSourceCurrent(world,ground,source.metadata);
}

DeferredColumnAdmissionSource UWorldPersistence::ReadDeferredColumnAdmissionSource(const UWorld &world) const noexcept
{
  DeferredColumnAdmissionSource out;out.world=&world;out.persistence=this;
  const auto &manager=world.GetBlockWorld().GetChunkManager();
  out.clock=manager.GetInputRevisionIdentity();out.input_revision=manager.GetInputRevision();
  out.frame=world.GetStreamingFrameEpoch();out.folder_revision=LightCompleteRevision;
  out.revision=DeferredColumnAdmissions.GetRevision();
  if(const auto upper=DeferredColumnAdmissions.ColumnsUpper())out.upper=*upper;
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
  out.context.revision=RelightMarkers.AdmissionRevision();
  out.context.upper=RelightMarkers.AdmittedColumnsUpper().value_or(UINT64_MAX);
  out.owner=&RelightMarkers;out.marker_kinds=RelightMarkers.MarkerKindLimit();
  return out;
}

bool UWorldPersistence::IsMarkerColumnAdmissionSourceCurrent(const UWorld &world,const MarkerColumnAdmissionSource &source) const noexcept
{
  return source.MarkerEntriesUpper()&&source.Same(ReadMarkerColumnAdmissionSource(world));
}

void UWorldPersistence::PublishDeferredHistoryCeiling(uint64_t ceiling) noexcept
{
  if(DeferredFarRelightColumns.size()<=ceiling)DeferredColumnAdmissions.TightenAfterSweep(ceiling);
}

void UWorldPersistence::PublishMarkerHistoryCeiling(uint64_t ceiling) noexcept
{
  RelightMarkers.CertifyHistoryCeiling(ceiling);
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
  if (!staged && !std::filesystem::exists(file_name))
    return;
  try
  {
    auto d = staged ? *staged : ReadOwnershipJson(file_name);
    if (!staged)
    {
      json empty = {{"creatures",json::array()}};
      ownership::Validate(empty, d);
    }
    bool legacyInventory = false;
    for (const auto &saved : d)
      legacyInventory |=
          saved.is_object() && saved.value("inventory_version", 0) < 4;
    if (legacyInventory && !staged)
    {
      std::error_code backupError;
      std::filesystem::copy_file(file_name, file_name + ".inventory-pre-v4.bak",
                                 std::filesystem::copy_options::skip_existing,
                                 backupError);
      if (backupError)
        throw std::runtime_error("Inventory backup failed: " +
                                 backupError.message());
    }
    world.Users.clear();
    for (auto i = d.begin(); i != d.end(); ++i)
    {
      const auto user_name = i.key();
      const auto user_data = i.value();

      world.AddUser(user_name, user_data.value("player_creature_id", CreatureId{0}));
      auto user = world.GetUser(user_name);
      ownership::Check(user != nullptr, "missing user");
      const auto requiredId = user_data.value("player_creature_id", CreatureId{0});
      ownership::Check(!requiredId || user->GetPlayerCreatureId() == requiredId,
                       "could not restore player identity");
      glm::vec3 position = world.SpawnPoint;
      const auto position_value = user_data.value("position", json::array());
      if (position_value.is_array() && position_value.size() == 3)
      {
        position = glm::vec3(position_value[0].get<float>(),
                             position_value[1].get<float>(),
                             position_value[2].get<float>());
      }
      user->SetPosition(position);
      world.SanitizeUserPosition(user);

      if (user_data.contains("player_creature_id"))
      {
        const CreatureId saved_id =
            user_data["player_creature_id"].get<CreatureId>();
        if (world.GetCreature(saved_id))
        {
          user->SetPlayerCreatureId(saved_id);
          world.Environment.SetPlayerCreatureId(saved_id);
        }
      }
      if (user_data.contains("human_appearance"))
        user->SetHumanAppearance(
            user_data["human_appearance"].get<HumanAppearance>());
      if (user_data.contains("selected_skin_id"))
      {
        user->SetSelectedSkinId(
            user_data["selected_skin_id"].get<std::string>());
      }
      else if (user_data.contains("selected_appearance_type"))
      {
        user->SetSelectedAppearanceTypeId(
            user_data["selected_appearance_type"].get<std::string>());
        user->SetSelectedSkinId(
            user_data["selected_appearance_type"].get<std::string>());
      }
      UCreature *player_creature =
          world.GetCreature(user->GetPlayerCreatureId());
      if (!player_creature && world.Environment.GetPlayerCreatureId() != 0)
      {
        user->SetPlayerCreatureId(world.Environment.GetPlayerCreatureId());
        player_creature =
            world.GetCreature(world.Environment.GetPlayerCreatureId());
      }
      if (!player_creature)
      {
        std::string species_id = "human";
        if (const auto &creature_definitions =
                world.GetCreatureDefinitionStorage())
        {
          const std::string controlled =
              creature_definitions->GetControlledDefaultSpeciesId();
          if (!controlled.empty())
          {
            species_id = controlled;
          }
        }
        const glm::vec3 eye_offset = world.ResolveControlledDefaultEyeOffset();
        const glm::vec3 body_origin = BodyOriginFromEye(position, eye_offset);
        const CreatureId pid = world.SpawnCreature(species_id, body_origin);
        if (pid != 0)
        {
          user->SetPlayerCreatureId(pid);
          world.Environment.SetPlayerCreatureId(pid);
          if (world.Users.size() == 1)
          {
            world.Environment.SetControlledCreatureId(pid);
          }
          if (UPlayer *player = dynamic_cast<UPlayer *>(world.GetCreature(pid)))
          {
            player->BindUser(user);
          }
          player_creature = world.GetCreature(pid);
        }
      }
      if (player_creature)
      {
        const glm::vec3 eye_offset = player_creature->GetEyeOffset();
        player_creature->SetBodyOrigin(
            BodyOriginFromEye(user->GetPosition(), eye_offset));
      }

      float yaw = -90.0f;
      float pitch = 0.0f;
      if (user_data.contains("yaw"))
      {
        yaw = user_data["yaw"].get<float>();
      }
      if (user_data.contains("pitch"))
      {
        pitch = user_data["pitch"].get<float>();
      }
      user->SetCameraOrientation(yaw, pitch);

      const size_t hotbar_count = 2;
      if (player_creature)
      {
        UCreatureInventory &inv = player_creature->GetInventory();
        const bool had_hotbars =
            user_data.contains("hotbars") && user_data["hotbars"].is_array();
        inv.SetItemDefinitions(world.GetItemDefinitionStorage());
        inv.DeserializeFromJson(user_data, hotbar_count);
        inv.SetCreative(world.GetGameMode() == WorldGameMode::Creative);
        if (inv.GetStorage().empty())
        {
          if (ModePolicy::ShouldInitCreativeDefaults(world.GetGameMode()))
          {
            inv.InitCreativeDefaults();
          }
        }
        if (user_data.value("inventory_version", 0) < 3 && (!had_hotbars || inv.IsPrimaryHotbarEmpty()))
        {
          inv.EnsureDefaultHotbar();
        }
        if (const CreatureDefinition *def =
                world.GetCreatureDefinition(player_creature->GetTypeId()))
        {
          player_creature->ApplyStatsFromDefinition(*def);
        }
        if (!CreatureStatsJson::Read(user_data, player_creature->GetVitals(),
                                     player_creature->GetAttributes()))
        {
          // Keep definition defaults.
        }
        else
        {
          player_creature->GetAttributes().ClampAll();
          player_creature->GetVitals().ClampCurrents();
        }
        ReadCreatureEffects(user_data, player_creature->GetStatusEffects());
        player_creature->SetOrientation(ModelYawFromCameraYaw(yaw), pitch);
        player_creature->SetHumanAppearance(user->GetHumanAppearance());
        if (!user->GetSelectedSkinId().empty())
        {
          player_creature->SetSkinId(user->GetSelectedSkinId());
          if (const CreatureDefinition *def =
                  world.GetCreatureDefinition(player_creature->GetTypeId()))
          {
            player_creature->SetVisual(CreateCreatureVisual(*def));
          }
        }
      }

      if (auto camera = world.GetUserCameraView(user_name))
      {
        camera->SetPositionFromWorld(position);
        camera->SetOrientation(yaw, pitch);
      }
    }
  }
  catch (const json::exception &e)
  {
    std::cerr << "JSON parsing error in LoadUsers: " << e.what() << std::endl;
    throw;
  }
}

void UWorldPersistence::SaveUsers(UWorld &world, const std::string &file_name)
{
  world.RequireOwnershipWrite();
  json objects;

  for (auto i = world.Users.begin(); i != world.Users.end(); ++i)
  {
    const auto &user_name = i->first;
    auto user = i->second;

    glm::vec3 position = user->GetPosition();
    float yaw = user->GetCameraYaw();
    float pitch = user->GetCameraPitch();
    if (user_name == world.CurrentUserName)
    {
      if (auto camera = world.GetUserCameraView(user_name))
      {
        position = camera->GetPosition();
        yaw = camera->GetYaw();
        pitch = camera->GetPitch();
        user->SetPosition(position);
        user->SetCameraOrientation(yaw, pitch);
      }
    }

    json user_json;
    user_json["position"] = json::array({position.x, position.y, position.z});
    user_json["yaw"] = yaw;
    user_json["pitch"] = pitch;
    user_json["player_creature_id"] = user->GetPlayerCreatureId();
    user_json["human_appearance"] = user->GetHumanAppearance();
    if (!user->GetSelectedSkinId().empty())
    {
      user_json["selected_skin_id"] = user->GetSelectedSkinId();
    }
    else if (!user->GetSelectedAppearanceTypeId().empty())
    {
      user_json["selected_appearance_type"] =
          user->GetSelectedAppearanceTypeId();
    }

    if (UCreature *player_creature =
            world.GetCreature(user->GetPlayerCreatureId()))
    {
      WriteCreatureEffects(user_json, player_creature->GetStatusEffects());
      player_creature->GetInventory().SerializeToJson(user_json);
      CreatureStatsJson::Write(user_json, player_creature->GetVitals(),
                               player_creature->GetAttributes());
    }

    objects[user_name] = user_json;
  }

  const auto text = objects.dump(4);
  std::error_code failure;
  if (!world.GetChunkStorage().WriteBytesAtomically(
          file_name, std::vector<uint8_t>(text.begin(), text.end()), &failure,
          WorldFileDurability::Flushed))
    throw std::filesystem::filesystem_error(
        "Cannot save user ownership snapshot", file_name, failure);
}

void UWorldPersistence::LoadWorldData(UWorld &world,
                                      const std::string &file_name)
{
  world.SetPlayerDead(false);
  world.SetHardcoreDead(false);
  std::string val;
  std::ifstream file(file_name);
  if (file.is_open())
  {
    std::stringstream buffer;
    buffer << file.rdbuf();
    val = buffer.str();
    file.close();
  }
  else
  {
    std::cerr << "Failed to open world data file: " << file_name << std::endl;
    return;
  }

  try
  {
    json d = json::parse(val);
    std::string world_name_value = d.value("world_name", "");
    json spawn_point_value = d.value("spawn_point", json::array());

    if (world_name_value.empty() || spawn_point_value.empty())
    {
      return;
    }

    if (!spawn_point_value.is_array())
    {
      return;
    }

    if (spawn_point_value.size() != 3)
    {
      return;
    }

    glm::vec3 spawn_point(spawn_point_value[0].get<float>(),
                          spawn_point_value[1].get<float>(),
                          spawn_point_value[2].get<float>());

    world.WorldName = world_name_value;
    world.SpawnPoint = spawn_point;

    if (d.contains("terrain") && d["terrain"].is_string())
    {
      world.TerrainType = d["terrain"].get<std::string>();
    }
    if (d.contains("world_seed"))
    {
      world.WorldSeed = d["world_seed"].get<uint32_t>();
    }
    if (d.contains("procedural") && d["procedural"].is_object())
    {
      world.ProceduralTemplate = ParseProceduralSettings(d);
      world.TerrainType =
          ProceduralGeneratorToString(world.ProceduralTemplate.Generator);
      world.WorldSeed = world.ProceduralTemplate.Seed;
    }
    else
    {
      world.ProceduralTemplate.Seed = world.WorldSeed;
      world.ProceduralTemplate.Generator =
          ProceduralGeneratorFromString(world.TerrainType);
      ResolveProceduralDefaults(world.ProceduralTemplate);
      ApplyGeneratorTierDefaults(world.ProceduralTemplate);
    }
    world.ResourcePacksEnabled.clear();
    world.ResourcePacksPrimary.clear();
    world.ResourcePacksSecondary.clear();
    world.WorldgenOwnerPackId.clear();
    if (d.contains("resource_packs") && d["resource_packs"].is_object())
    {
      const auto &rp = d["resource_packs"];
      auto parse_ids =
          [](const nlohmann::json &arr, std::vector<std::string> &out)
      {
        if (!arr.is_array())
        {
          return;
        }
        out.reserve(arr.size());
        for (const auto &id : arr)
        {
          if (id.is_string())
          {
            out.push_back(id.get<std::string>());
          }
        }
      };
      if (rp.contains("primary") && rp["primary"].is_array())
      {
        parse_ids(rp["primary"], world.ResourcePacksPrimary);
      }
      if (rp.contains("secondary") && rp["secondary"].is_array())
      {
        parse_ids(rp["secondary"], world.ResourcePacksSecondary);
      }
      if (world.ResourcePacksPrimary.empty() && rp.contains("enabled") &&
          rp["enabled"].is_array())
      {
        parse_ids(rp["enabled"], world.ResourcePacksPrimary);
      }
      if (rp.contains("worldgen_owner") && rp["worldgen_owner"].is_string())
      {
        world.WorldgenOwnerPackId = rp["worldgen_owner"].get<std::string>();
      }
      world.ResourcePacksEnabled = world.ResourcePacksPrimary;
      world.ResourcePacksEnabled.insert(world.ResourcePacksEnabled.end(),
                                        world.ResourcePacksSecondary.begin(),
                                        world.ResourcePacksSecondary.end());
    }
    if (d.contains("catalog_fingerprint") &&
        d["catalog_fingerprint"].is_string())
    {
      world.CatalogFingerprint = d["catalog_fingerprint"].get<std::string>();
    }
    else
    {
      world.CatalogFingerprint.clear();
    }
    if (d.contains("worldgen_sets") && d["worldgen_sets"].is_object())
    {
      std::string wg_error;
      if (!world.WorldGenInputs.ParseSettings(d["worldgen_sets"],wg_error))
      {
        std::cerr << "LoadWorldData: worldgen_sets error: " << wg_error
                  << std::endl;
      }
      else
      {
        std::string val_error;
        if (!ValidateWorldGenSets(world.WorldGenInputs.Settings(), val_error))
        {
          std::cerr << "LoadWorldData: worldgen_sets validation: " << val_error
                    << std::endl;
        }
        world.RebuildResolvedObjectFeatures();
      }
    }
    else
    {
      std::cerr << "LoadWorldData: missing required worldgen_sets" << std::endl;
    }

    if (d.contains("view") && d["view"].is_object())
    {
      world.SetViewSettings(WorldViewSettings::FromJson(d["view"]));
    }
    else
    {
      world.SetViewSettings(WorldViewSettings{});
    }

    world.SetThrowSettings(d.value("throw_settings", ThrowSettings{}));
    if (d.contains("game_mode") && d["game_mode"].is_string())
    {
      world.SetGameMode(
          WorldGameModeFromString(d["game_mode"].get<std::string>()));
    }
    else
    {
      world.SetGameMode(WorldGameMode::Creative);
    }

    world.SetDifficulty(ReadWorldDifficulty(d));
    const WorldDeathState deathState = ReadWorldDeathState(d);
    world.SetHardcoreDead(deathState.HardcoreCompleted);
    // The death overlay is driven by PlayerDead. Restore it from the saved
    // Hardcore completion marker so reloading a lost world returns to the
    // spectate/menu choices instead of an input-locked live game.
    world.SetPlayerDead(deathState.PlayerDead);

    if (d.contains("environment") && d["environment"].is_object())
    {
      const json &env = d["environment"];
      EnvironmentConfig config = EnvironmentConfig::FromJson(env);
      world.ApplyEnvironmentConfig(config, false);
      world.SetTimeFrozen(env.value("time_frozen", false));
      if (env.contains("weather") && env["weather"].is_string())
      {
        UWorld::WeatherType weather = UWorld::WeatherType::Clear;
        if (UWorld::WeatherTypeFromString(env["weather"].get<std::string>(),
                                          weather))
        {
          world.SetWeatherInternal(weather,
                                   config.WeatherAuto.TransitionSeconds,
                                   config.WeatherRuntime.ManualOverride);
        }
      }
      if (env.contains("weather_target") && env["weather_target"].is_string())
      {
        UWorld::WeatherType target = UWorld::WeatherType::Clear;
        if (UWorld::WeatherTypeFromString(
                env["weather_target"].get<std::string>(), target))
        {
          world.SetWeatherInternal(target, config.WeatherAuto.TransitionSeconds,
                                   config.WeatherRuntime.ManualOverride);
        }
      }
      if (env.contains("lighting") && env["lighting"].is_object())
      {
        const json &lighting = env["lighting"];
        world.SetLightingDebugEnabled(lighting.value("debug", false));
        world.SetWeatherOverlayEnabled(lighting.value("weather_overlay", true));
        world.SetWeatherParticlesEnabled(
            lighting.value("weather_particles", true));
      }
      if (env.contains("star_visibility"))
      {
        world.GetAtmosphere().GetStateMutable().StarVisibility =
            std::clamp(env.value("star_visibility", 0.0f), 0.0f, 1.0f);
      }
      if (env.contains("cloud_coverage"))
      {
        world.GetAtmosphere().GetStateMutable().CloudCoverage =
            std::clamp(env.value("cloud_coverage", 0.2f), 0.0f, 1.0f);
      }
      if (env.contains("star_visibility_override"))
      {
        world.GetAtmosphere().GetStateMutable().StarVisibilityOverride =
            std::clamp(env.value("star_visibility_override", -1.0f), -1.0f,
                       1.0f);
      }
      if (env.contains("cloud_coverage_override"))
      {
        world.GetAtmosphere().GetStateMutable().CloudCoverageOverride =
            std::clamp(env.value("cloud_coverage_override", -1.0f), -1.0f,
                       1.0f);
      }
      world.EnsureDefaultCelestialBodies();
    }
  }
  catch (const json::exception &e)
  {
    std::cerr << "JSON parsing error in LoadWorldData: " << e.what()
              << std::endl;
  }
}

void UWorldPersistence::RequestWorldMetadataSave() noexcept
{
  if (WorldMetadataRetryAt == std::chrono::steady_clock::time_point{} ||
      WorldMetadataRetryAt == std::chrono::steady_clock::time_point::max())
    WorldMetadataRetryAt = std::chrono::steady_clock::now();
}

std::error_code UWorldPersistence::TickWorldMetadataSave(
    UWorld &world, std::chrono::steady_clock::time_point now)
{
  if (!world.CanWriteOwnership())
    return std::make_error_code(std::errc::operation_not_permitted);
  if (WorldMetadataRetryAt == std::chrono::steady_clock::time_point{} || now < WorldMetadataRetryAt)
    return {};
  WorldMetadataRetryAt = now + kSaveRetryDelay;
  try
  {
    SaveWorldData(world, WorldFolderPath + "/world_data.json");
    return {};
  }
  catch (const std::system_error &error)
  {
    CubatariumLogError("SaveMetadata", error.what());
    return error.code();
  }
  catch (const std::exception &error)
  {
    CubatariumLogError("SaveMetadata", error.what());
    return std::make_error_code(std::errc::io_error);
  }
}

namespace
{
std::vector<std::pair<BlockId, std::string>> RuntimeBlockNames(const UBlockRegistry &registry)
{
  std::vector<std::pair<BlockId, std::string>> names;
  if (const auto catalog = registry.GetDefinitionsCatalogSnapshot())
  {
    names.reserve(catalog->ById.size());
    for (const auto &[id, definition] : catalog->ById)
      if (id != BLOCK_AIR && !definition.Name.empty())
        names.emplace_back(id, definition.Name);
  }
  std::sort(names.begin(), names.end());
  return names;
}

std::error_code WriteBlockIdTable(const std::string &folder, const BlockIdTable &table)
{
  const auto text = table.ToJson();
  // Chunk files written after this point use these disk ids: flush first.
  return WriteWorldFileBytesAtomically(std::filesystem::path(folder) / BlockIdTable::kFileName,
                                       text.data(), text.size(), WorldFileDurability::Flushed);
}
} // namespace

void UWorldPersistence::ResetBlockIdTable()
{
  BoundBlockCatalog.reset();
  if (!ChunkStorage || !ChunkStorage->GetSettings().blockIdRemap)
    return;
  auto settings = ChunkStorage->GetSettings();
  settings.blockIdRemap.reset();
  ChunkStorage->SetSettings(settings);
}

void UWorldPersistence::ApplyBlockIdTable(UWorld &world)
{
  BindBlockIdTable(world, WorldFolderPath, false);
}

void UWorldPersistence::PrepareBlockIdTableForSave(UWorld &world, const std::string &folder)
{
  BindBlockIdTable(world, folder, true);
}

bool UWorldPersistence::PrepareStreamingBlockTable(UWorld &world, glm::ivec3 column)
{
  try
  {
    PrepareBlockIdTableForSave(world, WorldFolderPath);
    return true;
  }
  catch (const std::runtime_error &error)
  {
    LogWorldColumnSave("blocked_block_table", column, error.what(), true);
    return false;
  }
}

void UWorldPersistence::BindBlockIdTable(UWorld &world, const std::string &folder, bool saving)
{
  if (!ChunkStorage || !world.BlockRegistry || folder.empty())
    return;
  const auto path = std::filesystem::path(folder) / BlockIdTable::kFileName;
  const auto catalog = world.BlockRegistry->GetDefinitionsCatalogSnapshot();
  std::optional<BlockIdTable> stored;
  std::error_code ec;
  if (std::filesystem::exists(path, ec))
  {
    // Re-resolve when a runtime overlay replaced the immutable catalog.
    if (saving && folder == WorldFolderPath && catalog && BoundBlockCatalog.lock() == catalog)
      return;
    std::ifstream input(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    stored = BlockIdTable::FromJson(text);
    if (!stored)
      throw BlockIdTableError("Cannot read the world's block ID table. "
                               "Check block_ids.json or restore a backup.");
  }
  else if (ec)
    throw std::filesystem::filesystem_error("Cannot check the world block table", path, ec);
  else if (saving && ChunkStorage->GetSettings().blockIdRemap)
    throw BlockIdTableError("The world block ID table disappeared during this session.");
  UBlockRegistry &registry = *world.BlockRegistry;
  const auto resolution = ResolveBlockIdTable(
      stored, RuntimeBlockNames(registry),
      [&registry](const std::string &name) { return registry.GetIdByTypeName(name); });
  // The remap is usable only after its complete disk ID table is durable.
  // Leave legacy worlds untouched until the first save.
  if ((stored || saving) && resolution.table_changed)
    if (const auto error = WriteBlockIdTable(folder, resolution.table))
      throw std::filesystem::filesystem_error("Cannot update the world block table", path, error);
  auto settings = ChunkStorage->GetSettings();
  if (settings.blockIdRemap != resolution.remap)
  {
    settings.blockIdRemap = resolution.remap;
    ChunkStorage->SetSettings(settings);
  }
  if (folder == WorldFolderPath)
    BoundBlockCatalog = catalog;
  if (resolution.remap)
    CubatariumLogInfo("BlockIds", "block catalog differs from the world's block table: remapped=" +
                                      std::to_string(resolution.remapped_ids) + " placeholders=" +
                                      std::to_string(resolution.placeholder_ids) + " added=" +
                                      std::to_string(resolution.added_ids));
}

void UWorldPersistence::SuspendWorldMetadataSave() noexcept
{
  WorldMetadataRetryAt = std::chrono::steady_clock::time_point::max();
}

void UWorldPersistence::SaveWorldData(UWorld &world,
                                      const std::string &file_name)
{
  world.RequireOwnershipWrite();
  const bool acknowledges_current_metadata =
      WorldMetadataRetryAt != std::chrono::steady_clock::time_point{} &&
      file_name == WorldFolderPath + "/world_data.json";
  json world_data;

  world_data["world_name"] = world.WorldName;
  world_data["terrain"] = world.TerrainType;
  world_data["world_seed"] = world.WorldSeed;
  WriteProceduralSettings(world_data, world.ProceduralTemplate);

  json arr =
      json::array({world.SpawnPoint.x, world.SpawnPoint.y, world.SpawnPoint.z});
  world_data["spawn_point"] = arr;

  if (!world.ResourcePacksPrimary.empty() ||
      !world.ResourcePacksSecondary.empty())
  {
    auto &rp = world_data["resource_packs"];
    if (!world.ResourcePacksPrimary.empty())
    {
      rp["primary"] = world.ResourcePacksPrimary;
    }
    if (!world.ResourcePacksSecondary.empty())
    {
      rp["secondary"] = world.ResourcePacksSecondary;
    }
    if (!world.WorldgenOwnerPackId.empty())
    {
      rp["worldgen_owner"] = world.WorldgenOwnerPackId;
    }
  }
  else if (!world.ResourcePacksEnabled.empty())
  {
    world_data["resource_packs"]["primary"] = world.ResourcePacksEnabled;
  }

  if (!world.CatalogFingerprint.empty())
  {
    world_data["catalog_fingerprint"] = world.CatalogFingerprint;
  }
  WriteWorldGenSets(world_data, world.WorldGenInputs.Settings());
  if (auto camera = world.GetCurrentCameraView())
  {
    world.SetViewSettings(camera->CaptureWorldViewSettings());
  }
  world.GetAtmosphere().SyncDefaultCelestialBodiesToConfig();
  EnvironmentConfig config = world.GetEnvironmentConfig();
  config.TimeOfDay = world.GetEnvironmentState().TimeOfDayNormalized;
  config.DayLengthMinutes = world.GetEnvironmentState().DayLengthMinutes;
  json env = config.ToJson();
  env["time_frozen"] = world.GetEnvironmentState().TimeFrozen;
  env["weather"] =
      UWorld::WeatherTypeToString(world.GetEnvironmentState().Weather);
  env["weather_target"] =
      UWorld::WeatherTypeToString(world.GetEnvironmentState().TargetWeather);
  json weather_auto;
  config.WriteWeatherAutoToJson(weather_auto);
  env["weather_auto"] = weather_auto;
  env["lighting_version"] = 1;
  env["lighting"]["debug"] = world.GetLightingSettings().DebugEnabled;
  env["lighting"]["weather_overlay"] =
      world.GetLightingSettings().WeatherOverlayEnabled;
  env["lighting"]["weather_particles"] =
      world.GetLightingSettings().WeatherParticlesEnabled;
  env["star_visibility"] = world.GetEnvironmentState().StarVisibility;
  env["cloud_coverage"] = world.GetEnvironmentState().CloudCoverage;
  env["star_visibility_override"] =
      world.GetEnvironmentState().StarVisibilityOverride;
  env["cloud_coverage_override"] =
      world.GetEnvironmentState().CloudCoverageOverride;
  world_data["environment"] = env;
  world_data["view"] = world.GetViewSettings().ToJson();
  world_data["throw_settings"] = world.GetThrowSettings();
  world_data["game_mode"] = WorldGameModeToString(world.GetGameMode());
  WriteWorldDifficulty(world_data, world.GetDifficulty());
  WriteHardcoreWorldCompleted(world_data, world.IsHardcoreDead());

  const auto text = world_data.dump(4);
  std::error_code failure;
  if (!world.GetChunkStorage().WriteBytesAtomically(
          file_name, std::vector<uint8_t>(text.begin(), text.end()), &failure,
          WorldFileDurability::Flushed))
    throw std::filesystem::filesystem_error(
        "Cannot save world metadata", file_name, failure);
  // This writer serializes the current world synchronously. A current-folder
  // write covers every UI setting admitted before it, including a later edit
  // during an earlier autosave phase. A staging write must await its locator.
  if (acknowledges_current_metadata)
    WorldMetadataRetryAt = {};
}

MemberCallbackStorageSnapshot UWorldPersistence::InspectStoredLightObserver(bool known)const noexcept {
  MemberCallbackStorageSnapshot out;auto &self=*const_cast<UWorldPersistence*>(this);
  SetReferenceMemberCallback(out,MemberCallbackCell::LightObserver,ChunkStorage?&ChunkStorage->ObserveLightCapture:nullptr,self.MakeStoredUWorldPersistence0(),0,reinterpret_cast<uintptr_t>(this),known);
  return out;
}

} // namespace cutum
