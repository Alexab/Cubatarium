#pragma once

#include <chrono>
#include <glm/glm.hpp>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <system_error>

namespace cutum
{

class UChunkStorageService;
class UWorld;
struct BlockDefinitionCatalog;

// Owns serialization/deserialization of world_data.json, users.json, and the
// per-world block_ids.json table, plus deferred metadata save retry state.
class UWorldMetadataStore
{
public:
  void LoadUsers(UWorld &world, const std::string &file_name,
                 const nlohmann::json *staged = nullptr);
  void SaveUsers(UWorld &world, const std::string &file_name);
  void LoadWorldData(UWorld &world, const std::string &file_name);
  void SaveWorldData(UWorld &world, const std::string &file_name,
                     const std::string &world_folder_path);

  void ApplyBlockIdTable(UWorld &world, UChunkStorageService *storage,
                         const std::string &world_folder_path);
  void ResetBlockIdTable(UChunkStorageService *storage);
  void PrepareBlockIdTableForSave(UWorld &world, UChunkStorageService *storage,
                                  const std::string &folder,
                                  const std::string &world_folder_path);
  bool PrepareStreamingBlockTable(UWorld &world, UChunkStorageService *storage,
                                  const std::string &world_folder_path,
                                  glm::ivec3 column);

  void RequestWorldMetadataSave() noexcept;
  std::error_code TickWorldMetadataSave(
      UWorld &world, const std::string &world_folder_path,
      std::chrono::steady_clock::time_point now);
  void SuspendWorldMetadataSave() noexcept;

  void ResetForFolderChange() noexcept;
  void OnRelocatedFolder() noexcept;

private:
  static void ParseResourcePackLists(const nlohmann::json &d, UWorld &world);
  static void ApplyLoadedEnvironmentJson(const nlohmann::json &env,
                                         UWorld &world);
  void BindBlockIdTable(UWorld &world, UChunkStorageService *storage,
                        const std::string &folder,
                        const std::string &world_folder_path, bool saving);

  std::chrono::steady_clock::time_point WorldMetadataRetryAt{};
  std::weak_ptr<const BlockDefinitionCatalog> BoundBlockCatalog;
};

} // namespace cutum
