#pragma once

#include <filesystem>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <unordered_map>
#include <vector>
#include <mutex>
#include "Diagnostics/MemoryAccounting/ImmutableCatalogInputSource.h"

namespace cutum
{

struct WorldGenSlotSpec
{
  std::vector<std::string> BlockNames;
  std::string FallbackSlot;
};

using WorldGenRefsCatalog = std::unordered_map<std::string, WorldGenSlotSpec>;

std::shared_ptr<const WorldGenRefsCatalog> CompileWorldGenRefsCatalog(const nlohmann::json &root,ImmutableCatalogInputSource *completedSource=nullptr);

class UWorldGenRefs
{
public:
  static bool LoadFromFile(const std::filesystem::path &path);
  static const WorldGenSlotSpec *GetSlot(const std::string &slotName);
  static std::shared_ptr<const WorldGenRefsCatalog> GetSnapshot();
  static CatalogInputSourcePublication<WorldGenRefsCatalog> GetInputSourceSnapshot();
  static size_t InputSourcePublicationInlineBytes() noexcept;
  static std::shared_ptr<const WorldGenRefsCatalog> GetThreadReadSnapshot();
  static void ReleaseThreadRead() noexcept;
  static bool IsLoaded();

private:
  friend std::shared_ptr<const WorldGenRefsCatalog> CompileWorldGenRefsCatalog(const nlohmann::json &,ImmutableCatalogInputSource *);
  static void CaptureInputSource(ImmutableCatalogInputSource &out,const std::shared_ptr<const WorldGenRefsCatalog> &root,const NameStorageEnvelope &body) noexcept;
  static std::shared_ptr<const WorldGenRefsCatalog> &ThreadReadKeep();
  static std::shared_ptr<const WorldGenRefsCatalog> Active;
  friend class WorldGenPublicationHistory;
  static ImmutableCatalogInputSource ActiveSource;
  static std::mutex ActiveSourceMutex;
};

} // namespace cutum
