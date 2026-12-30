#pragma once

#include "World/Math/GridMath.h"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <unordered_set>

namespace cutum
{

class UAsyncChunkIO;
class UWorld;
struct AsyncChunkIoTickMetrics;
struct BlockDefinitionCatalog;

// Owns per-world column light-completion flags (column_light.json), signature
// validation, asynchronous persistence state, and session-save synchronization.
class UColumnLightFlagStore
{
public:
  bool IsColumnLightComplete(const UWorld *world_context,
                             glm::ivec2 ground_xz) const;
  void SetColumnLightComplete(const UWorld *world_context, glm::ivec2 ground_xz,
                              bool complete, const char *reason = nullptr);
  void ClearColumnLightComplete(glm::ivec2 ground_xz,
                                const char *reason = nullptr);
  void ResetLightCompleteColumns();
  void ResetForFolderChange();

  const std::string &CurrentLightCacheSignature(
      const UWorld *world_context) const;
  bool EnsureLightCacheSignatureCurrent(const UWorld *world_context);

  void LoadColumnLightFlags(const UWorld *world_context,
                            const std::string &world_folder_path);
  void SaveColumnLightFlagsIfDirty(
      const UWorld *world_context, const std::string &world_folder_path,
      UAsyncChunkIO *async_io, double *snapshot_ms = nullptr,
      double *enqueue_ms = nullptr, std::size_t *complete_columns_n = nullptr,
      uint64_t *saved_revision = nullptr);
  void ProcessColumnLightFlagSaveResults(
      const std::string &world_folder_path, UAsyncChunkIO *async_io,
      double *queue_mutex_wait_ms = nullptr,
      double *queue_mutex_held_ms = nullptr,
      std::size_t *result_count = nullptr,
      AsyncChunkIoTickMetrics *tick_metrics = nullptr);
  bool FlushColumnLightFlagsForWorldSwitch(const UWorld *world_context,
                                           const std::string &world_folder_path,
                                           UAsyncChunkIO *async_io);

  uint64_t WriteSessionLightFlags(const UWorld *world_context,
                                  const std::string &folder);
  bool SessionLightFlagsCurrent(uint64_t revision) const noexcept;
  void AcknowledgeSessionLightFlags(uint64_t revision) noexcept;

  const std::unordered_set<glm::ivec2, IVec2Hash> &GetCompleteColumns()
      const noexcept
  {
    return LightCompleteColumns;
  }
  std::unordered_set<glm::ivec2, IVec2Hash> &GetCompleteColumnsMutable() noexcept
  {
    return LightCompleteColumns;
  }
  const std::shared_ptr<const BlockDefinitionCatalog> &GetSignatureCatalog()
      const noexcept
  {
    return LightSignatureCatalog;
  }
  bool IsDirty() const noexcept { return LightCompleteDirty; }
  bool IsLoaded() const noexcept { return LightCompleteLoaded; }
  bool IsSaveInFlight() const noexcept { return LightCompleteSaveInFlight; }
  const std::string &GetSignature() const noexcept
  {
    return LightCompleteSignature;
  }
  uint64_t GetRevision() const noexcept { return LightCompleteRevision; }
  uint64_t MarkDirtyForProbe() noexcept
  {
    LightCompleteDirty = true;
    return ++LightCompleteRevision;
  }

private:
  std::unordered_set<glm::ivec2, IVec2Hash> LightCompleteColumns;
  bool LightCompleteDirty{false};
  bool LightCompleteLoaded{false};
  std::string LightCompleteSignature;
  mutable std::shared_ptr<const BlockDefinitionCatalog> LightSignatureCatalog;
  mutable int LightSignatureMinY{0};
  mutable int LightSignatureMaxY{-1};
  mutable int LightSignatureMode{-1};
  mutable std::string CachedExpectedLightSignature;
  uint64_t LightCompleteRevision{0};
  bool LightCompleteSaveInFlight{false};
  std::string LightCompleteSaveWorldFolder;
  uint64_t LightCompleteSaveRevision{0};
  unsigned int LightCompleteSaveFailures{0};
  std::chrono::steady_clock::time_point LightCompleteSaveRetryAt{};
};

} // namespace cutum
