#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Diagnostics/MemoryAccounting/CatalogLoaderCalls.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "Core/Memory/GenerationString.h"
#include "Diagnostics/MemoryAccounting/PackPublicationHistory.h"
#include "Diagnostics/MemoryAccounting/PackRegistryRetainedSource.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "WorldGen/Core/WorldGenContentPinTls.h"
#include "WorldGen/Core/WorldGenPackLoaderInternal.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{

namespace
{

RavineFeatherMode ParseRavineFeatherMode(const std::string &mode)
{
  if (mode == "linear")
  {
    return RavineFeatherMode::Linear;
  }
  return RavineFeatherMode::Smoothstep;
}

} // namespace

ImmutableCatalogInputSource UWorldGenPack::ActiveSource;
NameStorageEnvelope PackPublicationHistory::ActiveRegistryBody{0, false, false};
std::mutex UWorldGenPack::ActiveSourceMutex;

std::shared_ptr<const WorldGenPack> UWorldGenPack::MakeInitial()
{
  auto pack = std::make_shared<WorldGenPack>();
  NameStorageEnvelope registry;
  pack->BiomeRegistry = std::make_shared<const UBiomeDefinitionRegistry>(
      BuiltinWorldGenBiomeKeys(), &registry);
  const std::shared_ptr<const WorldGenPack> root = pack;
  PackRegistryRetainedSource source;
  CaptureInputSource(ActiveSource, root, source.Finish(*pack, registry));
  PackPublicationHistory::ActiveRegistryBody = registry;
  return pack;
}

std::shared_ptr<const WorldGenPack> UWorldGenPack::Active =
    UWorldGenPack::MakeInitial();
std::string UWorldGenPack::ActivePackDir;

bool UWorldGenPack::LoadFromDirectory(const std::string &packDir)
{
  const WorldGenBuildLifetime building(WorldGenBuildLifetime::Kind::Pack);
  WorldGenPack pack{};
  PackRegistryRetainedSource source;
  const std::filesystem::path root(packDir);
  const std::filesystem::path packJson = root / "pack.json";
  if (!std::filesystem::exists(packJson))
  {
    std::cerr << "WorldGenPack: missing " << packJson.string() << std::endl;
    return false;
  }

  try
  {
    std::ifstream file(packJson);
    const auto rootJson =
        ParseAndCloseCatalogFileJson(file, CatalogJsonKind::Pack);
    ApplyWorldGenPackDocument(WorldGenPackDocument::Root, rootJson, pack);
  }
  catch (const std::exception &e)
  {
    std::cerr << "WorldGenPack: parse error: " << e.what() << std::endl;
    return false;
  }

  LoadWorldGenPackSubDocuments(root, pack, &source);

  const std::filesystem::path biomesDir = root / "biomes";
  if (std::filesystem::exists(biomesDir))
  {
    for (const auto &entry : std::filesystem::directory_iterator(biomesDir))
    {
      if (!entry.is_regular_file() || entry.path().extension() != ".json")
      {
        continue;
      }
      try
      {
        std::ifstream biomeFile(entry.path());
        const auto biomeJson =
            ParseAndCloseCatalogFileJson(biomeFile, CatalogJsonKind::Pack);
        const std::string biomeId =
            biomeJson.value("id", entry.path().stem().string());
        if (!IsValidWorldGenBiomeKey(biomeId))
        {
          throw std::runtime_error("invalid biome ID '" + biomeId + "'");
        }
        if (pack.Biomes.count(biomeId) != 0)
        {
          throw std::runtime_error("duplicate biome ID '" + biomeId + "'");
        }
        NameStorageEnvelope child;
        auto biome = CompileWorldGenBiomeCatalog(biomeJson, biomeId, &child);
        const auto installed = pack.Biomes.emplace(biomeId, std::move(biome));
        source.Biome(installed.first->first, child);
      }
      catch (const std::exception &e)
      {
        std::cerr << "WorldGenPack: biome parse error in "
                  << entry.path().string() << ": " << e.what() << std::endl;
        return false;
      }
    }
  }

  NameStorageEnvelope registry;
  auto biomeIndex = CompileWorldGenPackBiomeIndex(pack, &registry);
  pack.BiomeRegistry = std::move(biomeIndex.Registry);
  pack.SurfaceClimateBiomes = std::move(biomeIndex.Surface);
  pack.CaveClimateBiomes = std::move(biomeIndex.Cave);

  if (pack.BiomeMode == WorldGenBiomeMode::Image &&
      !pack.BiomeMapImagePath.empty())
  {
    const std::filesystem::path imagePath = root / pack.BiomeMapImagePath;
    pack.BiomeMapImage = DecodeWorldGenBiomeMapImage(imagePath.string().c_str());
    if (!pack.BiomeMapImage)
    {
      std::cerr << "WorldGenPack: failed to load biome map image "
                << imagePath.string() << std::endl;
      pack.BiomeMode = WorldGenBiomeMode::Procedural;
    }
  }

  std::cout << "WorldGenPack: loaded '" << pack.Id << "' with "
            << pack.Biomes.size() << " biome profile(s)"
            << (pack.Pipeline.Loaded ? " + pipeline" : "") << std::endl;
  std::string nextDirectory(packDir);
  auto next = std::make_shared<const WorldGenPack>(std::move(pack));
  ImmutableCatalogInputSource nextSource;
  CaptureInputSource(nextSource, next, source.Finish(*next, registry));
  Publish(std::move(next), nextSource, registry);
  ActivePackDir.swap(nextDirectory);
  return true;
}

bool UWorldGenPack::LoadPackId(const std::string &packId)
{
  static const std::string defaultId = "default";
  const std::string &id = packId.empty() ? defaultId : packId;
  const UGenerationString dir({"content/worldgen_packs/", id});
  if (ActivePackDir == dir.Get() && Get().Id == id && !Get().Biomes.empty())
  {
    return true;
  }
  CatalogLoaderCalls::Begin(CatalogLoaderCalls::Source::Pipeline);
  return LoadFromDirectory(dir.Get());
}

bool UWorldGenPack::ReloadActive()
{
  if (ActivePackDir.empty())
  {
    return LoadPackId("default");
  }
  return LoadFromDirectory(ActivePackDir);
}

std::vector<std::string> UWorldGenPack::ListPackIds()
{
  std::vector<std::string> ids;
  const std::filesystem::path root("content/worldgen_packs");
  if (!std::filesystem::exists(root))
  {
    return ids;
  }
  for (const auto &entry : std::filesystem::directory_iterator(root))
  {
    if (!entry.is_directory())
    {
      continue;
    }
    if (std::filesystem::exists(entry.path() / "pack.json"))
    {
      ids.push_back(entry.path().filename().string());
    }
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

std::vector<WorldGenPackInfo> UWorldGenPack::ListPackInfos()
{
  std::vector<WorldGenPackInfo> infos;
  const std::filesystem::path root("content/worldgen_packs");
  if (!std::filesystem::exists(root))
  {
    return infos;
  }
  for (const auto &entry : std::filesystem::directory_iterator(root))
  {
    if (!entry.is_directory())
    {
      continue;
    }
    const std::filesystem::path packJson = entry.path() / "pack.json";
    if (!std::filesystem::exists(packJson))
    {
      continue;
    }
    try
    {
      std::ifstream file(packJson);
      const auto rootJson =
          ParseAndCloseCatalogFileJson(file, CatalogJsonKind::Pack);
      WorldGenPackInfo info;
      info.Id = rootJson.value("id", entry.path().filename().string());
      info.Description = rootJson.value("description", std::string{});
      infos.push_back(std::move(info));
    }
    catch (const std::exception &ex)
    {
      std::cerr << "WorldGenPack: failed to read " << packJson.string() << ": "
                << ex.what() << std::endl;
    }
  }
  std::sort(infos.begin(), infos.end(),
            [](const WorldGenPackInfo &a, const WorldGenPackInfo &b)
            { return a.Id < b.Id; });
  return infos;
}

PackPublicationHistory *PackPublicationHistory::Observer = nullptr;

PackPublicationHistory::PackPublicationHistory(Entry *storage, size_t capacity)
    : Storage(storage), Capacity(capacity)
{
  std::lock_guard<std::mutex> lock(UWorldGenPack::ActiveSourceMutex);
  if (!Observer && (storage || !capacity))
  {
    Observer = this;
  }
}

PackPublicationHistory::~PackPublicationHistory()
{
  std::lock_guard<std::mutex> lock(UWorldGenPack::ActiveSourceMutex);
  if (Observer == this)
  {
    Observer = nullptr;
  }
  while (Used)
  {
    Storage[--Used] = {};
  }
}

void PackPublicationHistory::Prune() noexcept
{
  size_t live = 0;
  for (size_t i = 0; i < Used; ++i)
  {
    if (!Storage[i].Released())
    {
      if (live != i)
      {
        Storage[live] = std::move(Storage[i]);
      }
      auto &entry = Storage[live];
      if (entry.pack.expired())
      {
        entry.pack.reset();
        entry.source = {};
        if (entry.registry.expired())
        {
          entry.registry.reset();
        }
        if (entry.image.expired())
        {
          entry.image.reset();
        }
      }
      ++live;
    }
  }
  while (Used > live)
  {
    Storage[--Used] = {};
  }
}

void PackPublicationHistory::Retire(const Entry &entry) noexcept
{
  if (Lost || entry.Released())
  {
    return;
  }
  Prune();
  if (Used == Capacity)
  {
    Lost = true;
  }
  else
  {
    Storage[Used++] = entry;
  }
}

bool PackPublicationHistory::Read(Entry *out, size_t capacity, size_t &count)
{
  return ReadRetained(out, capacity, count, true);
}

bool PackPublicationHistory::ReadRetained(Entry *out, size_t capacity,
                                          size_t &count, bool requirePack)
{
  std::lock_guard<std::mutex> lock(UWorldGenPack::ActiveSourceMutex);
  count = 0;
  if (Observer != this || Lost)
  {
    return false;
  }
  Prune();
  if (Used > capacity || (Used && !out))
  {
    return false;
  }
  for (size_t i = 0; i < Used; ++i)
  {
    if (requirePack && Storage[i].pack.expired())
    {
      return false;
    }
  }
  for (size_t i = 0; i < Used; ++i)
  {
    out[i] = Storage[i];
  }
  count = Used;
  return true;
}

void UWorldGenPack::Publish(std::shared_ptr<const WorldGenPack> pack,
                            const ImmutableCatalogInputSource &source,
                            const NameStorageEnvelope &registryBody)
{
  std::lock_guard<std::mutex> lock(ActiveSourceMutex);
  const auto previousRegistry = PackPublicationHistory::ActiveRegistryBody;
  PackPublicationHistory::ActiveRegistryBody = registryBody;
  if (auto *history = PackPublicationHistory::Observer)
  {
    auto old = std::atomic_exchange_explicit(&Active, std::move(pack),
                                             std::memory_order_acq_rel);
    if (old)
    {
      PackPublicationHistory::Entry entry{
          old, ActiveSource, old->BiomeRegistry, old->BiomeMapImage,
          previousRegistry};
      old.reset();
      history->Retire(entry);
    }
    ActiveSource = source;
    return;
  }
  ActiveSource = source;
  std::atomic_store_explicit(&Active, std::move(pack),
                             std::memory_order_release);
}

void UWorldGenPack::CaptureInputSource(
    ImmutableCatalogInputSource &out,
    const std::shared_ptr<const WorldGenPack> &root,
    const NameStorageEnvelope &body) noexcept
{
  out.Declare(root, ImmutableCatalogInputSource::Kind::Pack, body);
}

CatalogInputSourcePublication<WorldGenPack>
UWorldGenPack::GetInputSourceSnapshot()
{
  std::lock_guard<std::mutex> lock(ActiveSourceMutex);
  return {GetSnapshot(), ActiveSource};
}

size_t UWorldGenPack::InputSourcePublicationInlineBytes() noexcept
{
  return sizeof(Active) + sizeof(ActiveSource) + sizeof(ActiveSourceMutex);
}

std::shared_ptr<const WorldGenPack> UWorldGenPack::GetSnapshot()
{
  return std::atomic_load_explicit(&Active, std::memory_order_acquire);
}

std::shared_ptr<const WorldGenPack> &UWorldGenPack::ThreadReadKeep()
{
  thread_local std::shared_ptr<const WorldGenPack> keep;
  return keep;
}

std::shared_ptr<const WorldGenPack> UWorldGenPack::GetThreadReadSnapshot()
{
  return ThreadReadKeep();
}

void UWorldGenPack::ReleaseThreadRead() noexcept { ThreadReadKeep().reset(); }

const WorldGenPack &UWorldGenPack::Get()
{
  if (const WorldGenContentSnapshot *pin = GetPinnedWorldGenContent())
  {
    if (pin->Pack)
    {
      return *pin->Pack;
    }
  }
  auto &keep = ThreadReadKeep();
  keep = GetSnapshot();
  return *keep;
}

const PackHeightConfig &UWorldGenPack::HeightConfig() { return Get().Height; }

const PackClimateConfig &UWorldGenPack::ClimateConfig()
{
  return Get().Climate;
}

const PackOresConfig &UWorldGenPack::OresConfig() { return Get().Ores; }

const PackCavesConfig &UWorldGenPack::CavesConfig() { return Get().Caves; }

const PackAquifersConfig &UWorldGenPack::AquifersConfig()
{
  return Get().Aquifers;
}

const PackRavinesConfig &UWorldGenPack::RavinesConfig()
{
  return Get().Ravines;
}

const PackValleysConfig &UWorldGenPack::ValleysConfig()
{
  return Get().Valleys;
}

const PackLakesConfig &UWorldGenPack::LakesConfig() { return Get().Lakes; }

void UWorldGenPack::ApplyPackCaveDefaults(ProceduralSettings &settings,
                                          bool preserveUserFields)
{
  const PackCavesConfig &caves = Get().Caves;
  if (!caves.Loaded)
  {
    return;
  }
  if (!preserveUserFields)
  {
    settings.Caves.maxDepthBelowSurface = caves.MaxDepthBelowSurface;
  }
  settings.Caves.minDepthBelowSurface = caves.MinDepthBelowSurface;
  settings.Caves.chunkGateThreshold = caves.ChunkGateThreshold;
  settings.Caves.useDensityField = caves.UseDensityField;
  settings.Caves.densityCaveAmplitude = caves.DensityCaveAmplitude;
  settings.Caves.cheeseScale = caves.CheeseScale;
  settings.Caves.cheeseWeight = caves.CheeseWeight;
  settings.Caves.spaghettiScale = caves.SpaghettiScale;
  settings.Caves.spaghettiWeight = caves.SpaghettiWeight;
  settings.Caves.noodleScale = caves.NoodleScale;
  settings.Caves.noodleWeight = caves.NoodleWeight;
}

void UWorldGenPack::ApplyPackRavineDefaults(ProceduralSettings &settings,
                                            bool preserveUserFields)
{
  const PackRavinesConfig &ravines = Get().Ravines;
  if (!ravines.Loaded)
  {
    return;
  }
  if (!preserveUserFields)
  {
    settings.Ravines.enabled = ravines.Enabled;
    settings.Ravines.rarity = ravines.Rarity;
    settings.Ravines.aquaticMaxDepth = ravines.AquaticMaxDepth;
    settings.Ravines.fillWater = ravines.FillWater;
  }
  settings.Ravines.minDepth = ravines.MinDepth;
  settings.Ravines.maxDepth = ravines.MaxDepth;
  settings.Ravines.featherMode = ParseRavineFeatherMode(ravines.FeatherMode);
}

const BiomeHeightProfile *
UWorldGenPack::HeightProfileFor(const WorldGenPack &pack,
                                const std::string &biomeId)
{
  const BiomePackDefinition *def = BiomeDefinitionFor(pack, biomeId);
  return def ? &def->Height : nullptr;
}

const BiomeHeightProfile *
UWorldGenPack::HeightProfileFor(const std::string &biomeId)
{
  return HeightProfileFor(Get(), biomeId);
}

const BiomePackDefinition *
UWorldGenPack::BiomeDefinitionFor(const WorldGenPack &pack,
                                  const std::string &biomeId)
{
  const auto it = pack.Biomes.find(biomeId);
  return it != pack.Biomes.end() ? &it->second : nullptr;
}

const BiomePackDefinition *
UWorldGenPack::BiomeDefinitionFor(const std::string &biomeId)
{
  return BiomeDefinitionFor(Get(), biomeId);
}

float UWorldGenPack::FeatureWeightMultiplier(const WorldGenPack &pack,
                                             const std::string &biomeId,
                                             const std::string &prefabName)
{
  const BiomePackDefinition *def = BiomeDefinitionFor(pack, biomeId);
  if (!def)
  {
    return 1.0f;
  }
  const auto prefabIt = def->FeatureWeights.find(prefabName);
  if (prefabIt != def->FeatureWeights.end())
  {
    return std::max(0.0f, prefabIt->second);
  }
  const UGenerationString mapgenKey({prefabName, "_mapgen"});
  const auto mapgenIt = def->FeatureWeights.find(mapgenKey.Get());
  if (mapgenIt != def->FeatureWeights.end())
  {
    return std::max(0.0f, mapgenIt->second);
  }
  return 1.0f;
}

float UWorldGenPack::FeatureWeightMultiplier(const std::string &biomeId,
                                             const std::string &prefabName)
{
  return FeatureWeightMultiplier(Get(), biomeId, prefabName);
}

float UWorldGenPack::SubBiomePoolWeightMultiplier(const WorldGenPack &pack,
                                                  const std::string &biomeId,
                                                  SubBiomeId subBiome,
                                                  ObjectFeaturePool pool)
{
  const BiomePackDefinition *def = BiomeDefinitionFor(pack, biomeId);
  if (!def)
  {
    return 1.0f;
  }
  const auto subIt = def->SubBiomes.find(SubBiomeIdToString(subBiome));
  if (subIt == def->SubBiomes.end())
  {
    return 1.0f;
  }
  if (pool == ObjectFeaturePool::Vegetation)
  {
    return std::max(0.1f, subIt->second.VegetationWeightMul);
  }
  if (pool == ObjectFeaturePool::Decoration)
  {
    return std::max(0.1f, subIt->second.DecorationWeightMul);
  }
  return 1.0f;
}

float UWorldGenPack::SubBiomePoolWeightMultiplier(const std::string &biomeId,
                                                  SubBiomeId subBiome,
                                                  ObjectFeaturePool pool)
{
  return SubBiomePoolWeightMultiplier(Get(), biomeId, subBiome, pool);
}

} // namespace cutum
