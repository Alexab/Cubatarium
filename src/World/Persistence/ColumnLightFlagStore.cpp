#include "World/Persistence/ColumnLightFlagStore.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Core/Platform/Log.h"
#include "World/Core/World.h"
#include "World/IO/AsyncChunkIO.h"
#include "World/IO/AtomicWorldFile.h"
#include "World/IO/ColumnLightFlagReader.h"
#include "World/IO/ColumnLightFlagsWriter.h"
#include "World/Lighting/LightCacheCertificate.h"
#include "World/Persistence/WorldPersistence.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <system_error>
#include <thread>
#include <vector>

namespace cutum
{

using json = nlohmann::json;

bool UColumnLightFlagStore::IsColumnLightComplete(const UWorld *world_context,
                                                  glm::ivec2 ground_xz) const
{
  const auto &signature = CurrentLightCacheSignature(world_context);
  return !signature.empty() && signature == LightCompleteSignature &&
         LightCompleteColumns.count(ground_xz) != 0 && world_context &&
         world_context->HasCurrentColumnLightCoverage(
             ground_xz, world_context->GetProceduralSettings().MinHeight,
             world_context->GetProceduralSettings().MaxHeight);
}

const std::string &UColumnLightFlagStore::CurrentLightCacheSignature(
    const UWorld *world_context) const
{
  static const std::string unavailable;
  if (!world_context || !world_context->HasBlockRegistry())
    return unavailable;
  const auto catalog =
      world_context->GetBlockRegistry().GetDefinitionsCatalogSnapshot();
  if (!catalog)
    return unavailable;
  const auto &profile = world_context->GetBlockWorld().GetVerticalProfile();
  const int mode =
      static_cast<int>(world_context->GetRenderSettings().Lighting);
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

bool UColumnLightFlagStore::EnsureLightCacheSignatureCurrent(
    const UWorld *world_context)
{
  const auto &signature = CurrentLightCacheSignature(world_context);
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

void UColumnLightFlagStore::SetColumnLightComplete(const UWorld *world_context,
                                                   glm::ivec2 ground_xz,
                                                   bool complete,
                                                   const char *reason)
{
  if (complete)
  {
    if (!world_context ||
        !world_context->HasCurrentColumnLightCoverage(
            ground_xz, world_context->GetProceduralSettings().MinHeight,
            world_context->GetProceduralSettings().MaxHeight))
      return;
    if (!EnsureLightCacheSignatureCurrent(world_context))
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

void UColumnLightFlagStore::ClearColumnLightComplete(glm::ivec2 ground_xz,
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

void UColumnLightFlagStore::ResetLightCompleteColumns()
{
  LightCompleteColumns.clear();
  if (LightCompleteColumns.bucket_count() > 8)
  {
    try
    {
      decltype(LightCompleteColumns){}.swap(LightCompleteColumns);
    }
    catch (const std::bad_alloc &)
    {
    }
  }
}

void UColumnLightFlagStore::ResetForFolderChange()
{
  ResetLightCompleteColumns();
  LightCompleteSignature.clear();
  LightCompleteDirty = false;
  LightCompleteLoaded = false;
  ++LightCompleteRevision;
  LightCompleteSaveFailures = 0;
  LightCompleteSaveRetryAt = {};
}

void UColumnLightFlagStore::LoadColumnLightFlags(
    const UWorld *world_context, const std::string &world_folder_path)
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
              " world=" + world_folder_path +
              " complete_n=" + std::to_string(LightCompleteColumns.size()));
    }
  };
  if (world_folder_path.empty())
  {
    log_load("empty_world_path");
    return;
  }
  const std::string path = world_folder_path + "/column_light.json";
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
    auto signature = CurrentLightCacheSignature(world_context);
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
  }
}

void UColumnLightFlagStore::SaveColumnLightFlagsIfDirty(
    const UWorld *world_context, const std::string &world_folder_path,
    UAsyncChunkIO *async_io, double *snapshot_ms, double *enqueue_ms,
    std::size_t *complete_columns_n, uint64_t *saved_revision)
{
  if (!EnsureLightCacheSignatureCurrent(world_context))
    return;
  if (!LightCompleteDirty || world_folder_path.empty() ||
      LightCompleteSaveInFlight ||
      std::chrono::steady_clock::now() < LightCompleteSaveRetryAt || !async_io)
    return;

  auto credit = async_io->ReserveFlagSave();
  if (!credit)
    return;
  const auto snapshot_started = std::chrono::steady_clock::now();
  std::vector<glm::ivec2> complete_columns;
  complete_columns.reserve(LightCompleteColumns.size());
  for (const glm::ivec2 &col : LightCompleteColumns)
    complete_columns.push_back(col);
  if (snapshot_ms)
  {
    *snapshot_ms = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - snapshot_started)
                       .count();
  }
  if (complete_columns_n)
    *complete_columns_n = complete_columns.size();

  std::string folder = world_folder_path;
  const auto revision = LightCompleteRevision;
  const auto count = complete_columns.size();
  const auto enqueue_started = std::chrono::steady_clock::now();
  async_io->QueueColumnLightFlagsSave(std::move(credit), folder, revision,
                                      std::move(complete_columns),
                                      LightCompleteSignature);
  LightCompleteSaveWorldFolder = std::move(folder);
  LightCompleteSaveRevision = revision;
  if (saved_revision)
    *saved_revision = LightCompleteSaveRevision;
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

uint64_t UColumnLightFlagStore::WriteSessionLightFlags(
    const UWorld *world_context, const std::string &folder)
{
  const bool signature_current =
      EnsureLightCacheSignatureCurrent(world_context);
  if (!LightCompleteDirty)
    return LightCompleteRevision;
  if (!signature_current || LightCompleteSaveInFlight)
    throw std::system_error(
        std::make_error_code(std::errc::resource_unavailable_try_again),
        "Current light settings are not ready to save");
  const auto path = std::filesystem::path(folder) / "column_light.json";
  const auto escaped_signature = json(LightCompleteSignature).dump();
  std::array<char, kFlagRowBufferBytes> row;
  const auto error = WriteWorldFileAtomically(
      path,
      [&](std::ostream &file)
      {
        StreamColumnLightFlags(file, LightCompleteColumns, escaped_signature,
                               row);
      },
      WorldFileDurability::Flushed);
  if (error)
    throw std::filesystem::filesystem_error(
        "Cannot save column light metadata", path, error);
  return LightCompleteRevision;
}

bool UColumnLightFlagStore::SessionLightFlagsCurrent(
    uint64_t revision) const noexcept
{
  return revision == LightCompleteRevision && !LightCompleteSaveInFlight;
}

void UColumnLightFlagStore::AcknowledgeSessionLightFlags(
    uint64_t revision) noexcept
{
  if (SessionLightFlagsCurrent(revision))
  {
    LightCompleteDirty = false;
    LightCompleteSaveFailures = 0;
    LightCompleteSaveRetryAt = {};
  }
}

void UColumnLightFlagStore::ProcessColumnLightFlagSaveResults(
    const std::string &world_folder_path, UAsyncChunkIO *async_io,
    double *queue_mutex_wait_ms, double *queue_mutex_held_ms,
    std::size_t *result_count, AsyncChunkIoTickMetrics *tick_metrics)
{
  if (queue_mutex_wait_ms)
    *queue_mutex_wait_ms = 0.0;
  if (queue_mutex_held_ms)
    *queue_mutex_held_ms = 0.0;
  if (result_count)
    *result_count = 0;
  if (!async_io)
    return;

  std::vector<AsyncColumnLightFlagsSaveResult> results =
      async_io->DrainColumnLightFlagsSaves(queue_mutex_wait_ms,
                                           queue_mutex_held_ms);
  async_io->ObserveReturnedStorage(AsyncIoJobKind::Flags,
                                   {nullptr, nullptr, &results});
  if (result_count)
    *result_count = results.size();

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
    if (!LightCompleteSaveInFlight ||
        result.worldFolder != LightCompleteSaveWorldFolder ||
        result.revision != LightCompleteSaveRevision)
      continue;
    LightCompleteSaveInFlight = false;
    LightCompleteSaveWorldFolder.clear();
    LightCompleteSaveRevision = 0;
    LightCompleteSaveRetryAt = {};

    if (result.success)
    {
      async_io->NoteTerrainStorageConsumed(AsyncIoJobKind::Flags,
                                           result.revision, glm::ivec3(0));
      LightCompleteSaveFailures = 0;
      if (result.worldFolder == world_folder_path &&
          result.revision == LightCompleteRevision)
        LightCompleteDirty = false;
      continue;
    }

    if (result.worldFolder == world_folder_path)
    {
      LightCompleteDirty = true;
      ++LightCompleteSaveFailures;
      const unsigned int exponent =
          (std::min)(LightCompleteSaveFailures - 1u, 6u);
      const auto retry_delay =
          std::chrono::milliseconds((std::min)(30000, 250 * (1 << exponent)));
      LightCompleteSaveRetryAt = std::chrono::steady_clock::now() + retry_delay;
    }
  }
}

bool UColumnLightFlagStore::FlushColumnLightFlagsForWorldSwitch(
    const UWorld *world_context, const std::string &world_folder_path,
    UAsyncChunkIO *async_io)
{
  if (!LightCompleteDirty || world_folder_path.empty())
    return true;
  if (!async_io)
    return false;

  constexpr auto kFlushTimeout = std::chrono::seconds(10);
  const auto deadline = std::chrono::steady_clock::now() + kFlushTimeout;
  while (std::chrono::steady_clock::now() < deadline)
  {
    ProcessColumnLightFlagSaveResults(world_folder_path, async_io);
    SaveColumnLightFlagsIfDirty(world_context, world_folder_path, async_io);
    if (!LightCompleteDirty && !LightCompleteSaveInFlight)
      return true;

    const auto now = std::chrono::steady_clock::now();
    if (LightCompleteSaveInFlight || async_io->GetOutstandingFlagSaveCount())
    {
      const auto remaining =
          std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
      (void)async_io->WaitForColumnLightFlagsSaveIdleFor(
          (std::min)(remaining, std::chrono::milliseconds(100)));
    }
    else if (LightCompleteSaveRetryAt > now)
    {
      const auto remaining =
          std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
      const auto retry_wait =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              LightCompleteSaveRetryAt - now);
      std::this_thread::sleep_for((std::min)(
          remaining, (std::min)(retry_wait, std::chrono::milliseconds(100))));
    }
  }
  ProcessColumnLightFlagSaveResults(world_folder_path, async_io);
  return !LightCompleteDirty && !LightCompleteSaveInFlight;
}

} // namespace cutum
