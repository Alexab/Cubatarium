#pragma once

#include "WorldGen/Core/WorldGenStageId.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Sampling/AquiferSampler.h"
#include "WorldGen/Sampling/BiomeDefinitionRegistry.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include "Diagnostics/MemoryAccounting/ImmutableCatalogInputSource.h"
#include <mutex>
#include <memory>
#include <limits>
#include <utility>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

struct ProceduralSettings;

enum class WorldGenBiomeMode
{
  Procedural,
  Image
};

struct BiomeSubBiomePackRule
{
  std::string SubsurfaceSlot;
  float VegetationWeightMul{1.0f};
  float DecorationWeightMul{1.0f};
  float NoiseThreshold{-1.0f};
};

enum class BiomeDomain
{
  Surface,
  Cave,
};

struct BiomeClimateRange
{
  bool Enabled{false};
  float Min{0.0f};
  float Max{1.0f};
};

struct BiomeClimateProfile
{
  BiomeClimateRange Temperature;
  BiomeClimateRange Moisture;
  BiomeClimateRange Continentalness;
  BiomeClimateRange Erosion;
  BiomeClimateRange Weirdness;
  BiomeClimateRange Ridge;
  float Weight{1.0f};
  bool Enabled{false};
};

struct BiomeWeatherProfile
{
  float TemperatureOffset{0.0f};
  float PrecipitationMultiplier{1.0f};
  float WindExposure{1.0f};
  bool Defined{false};
};

struct BiomePackDefinition
{
  int SchemaVersion{1};
  BiomeDomain Domain{BiomeDomain::Surface};
  BiomeClimateProfile Climate;
  BiomeWeatherProfile Weather;
  BiomeHeightProfile Height;
  std::string SurfaceSlot;
  std::string SubsurfaceSlot;
  // Optional palette used instead of the above for worldgen profile >= 3.
  std::string SurfaceSlotV3;
  std::string SubsurfaceSlotV3;
  std::unordered_map<std::string, float> FeatureWeights;
  std::unordered_map<std::string, BiomeSubBiomePackRule> SubBiomes;
};

struct HeightLayerPackConfig
{
  float Scale{0.003f};
  int Octaves{2};
  float Weight{0.63f};
};

struct PackHeightConfig
{
  int SchemaVersion{2};
  HeightLayerPackConfig Continental;
  HeightLayerPackConfig Regional;
  HeightLayerPackConfig Detail;
  HeightLayerPackConfig Rolling;
  float SeaBias{0.45f};
  float CurveExponent{1.12f};
  float JitterScale{0.03f};
  float JitterAmplitude{1.0f};
  float JitterErosionDamp{0.85f};
  struct OceanProfile
  {
    float DeepOceanEnd{0.22f};
    float ShelfEnd{0.38f};
    float CoastEnd{0.68f};
    float DeepOceanDepthRatio{0.78f};
    float ShelfDepthRatio{0.50f};
    float CoastDepthRatio{0.40f};
    float LowlandHeightRatio{0.03f};
    float HillHeightRatio{0.13f};
    float HighlandHeightRatio{0.22f};
  } Ocean;
  bool Loaded{false};
};

struct ClimateAxisPackConfig
{
  float Scale{0.002f};
  int Octaves{3};
  int SeedOffset{0};
};

struct PackClimateConfig
{
  ClimateAxisPackConfig Temperature;
  ClimateAxisPackConfig Moisture;
  ClimateAxisPackConfig Continentalness;
  ClimateAxisPackConfig Erosion;
  ClimateAxisPackConfig Weirdness;
  ClimateAxisPackConfig Ridge;
  // Normalized temperature reduction per block above sea level, used for
  // mountain snowline selection. Older climate packs inherit this default.
  float TemperatureLapsePerBlock{0.00135f};
  bool Loaded{false};
};

struct PackOreRule
{
  std::string Slot;
  int YPeak{32};
  int YSpread{24};
  int VeinSize{4};
  float Rarity{0.1f};
  int MaxSurfaceOffset{5};
  bool BelowSeaLevel{false};
  int SeedModulo{0};
};

struct PackOresConfig
{
  std::vector<PackOreRule> Rules;
  bool Loaded{false};
};

struct PackCavesConfig
{
  int MaxDepthBelowSurface{48};
  int MinDepthBelowSurface{2};
  float ChunkGateThreshold{0.25f};
  bool UseDensityField{true};
  float DensityCaveAmplitude{0.15f};
  float CheeseScale{0.015f};
  float CheeseWeight{1.0f};
  float SpaghettiScale{0.045f};
  float SpaghettiWeight{0.55f};
  float NoodleScale{0.08f};
  float NoodleWeight{0.30f};
  bool Loaded{false};
};

struct PackAquifersConfig : AquiferParams
{
  bool Loaded{false};
};

struct PackRavinesConfig
{
  bool Enabled{true};
  int Rarity{600};
  int MinDepth{8};
  int MaxDepth{40};
  int AquaticMaxDepth{5};
  bool FillWater{false};
  std::string FeatherMode{"smoothstep"};
  bool Loaded{false};
};

struct PackValleysConfig
{
  bool Enabled{true};
  int MaxDepth{12};
  float WidthSigma{2.5f};
  float AquaticDepthScale{0.4f};
  float RiverNoiseScale{0.008f};
  bool FillWater{false};
  float WaterMinStrength{0.65f};
  float WaterMinMoisture{0.42f};
  int WaterSurfaceDepth{0};
  int WaterMaxElevationAboveSea{24};
  bool Loaded{false};
};

struct PackLakesConfig
{
  bool Enabled{true};
  int CellSize{128};
  int ChancePerCell{5};
  int RadiusMin{7};
  int RadiusMax{15};
  int MinElevationAboveSea{2};
  int MaxElevationAboveSea{24};
  int MaxExcavationDepth{18};
  int BasinDepthMin{3};
  int BasinDepthMax{7};
  float MinContinentalness{0.40f};
  float MaxContinentalness{0.96f};
  float MinMoisture{0.32f};
  float MaxTemperature{0.75f};
  bool Loaded{false};
};

struct WorldGenPackPipeline
{
  bool Loaded{false};
  bool Fluids{false};
  bool Ravines{false};
  bool Valleys{false};
  bool Lakes{false};
  bool Ores{false};
  bool Caves{false};
  bool Vegetation{false};
  bool GroundCover{false};
  bool Decoration{false};
  bool Structures{false};
  bool LavaPools{false};
  bool FirePatch{false};
  bool Geology{false};
  bool Aquifers{false};
  bool CaveFeatures{false};
  std::vector<WorldGenStageId> StageOrder;
};

struct WorldGenPackInfo
{
  std::string Id;
  std::string Description;
};

inline bool CheckedBiomeMapRgbBytes(size_t width,size_t height,size_t &bytes) noexcept
{
  bytes=0;
  if(!width || !height || width>std::numeric_limits<size_t>::max()/3/height) return false;
  bytes=width*height*3;return true;
}

class WorldGenBiomeMapImage
{
public:
  struct DecoderFree {void operator()(unsigned char *pixels) const noexcept;};
  using OwnedPixels=std::unique_ptr<unsigned char,DecoderFree>;
  WorldGenBiomeMapImage(int width,int height,OwnedPixels pixels,size_t bytes) noexcept
      :Width(width),Height(height),Pixels(std::move(pixels)),Bytes(bytes) {}
  const int Width,Height;
  const unsigned char *Data() const noexcept {return Pixels.get();}
  size_t ByteCount() const noexcept {return Bytes;}
  size_t DecodedRequestBytes() const noexcept;
private:
  OwnedPixels Pixels;
  size_t Bytes;
};

// The path is borrowed; the immutable result owns the decoder allocation.
std::shared_ptr<const WorldGenBiomeMapImage> DecodeWorldGenBiomeMapImage(const char *path);

struct WorldGenPack
{
  std::string Id{"default"};
  WorldGenBiomeMode BiomeMode{WorldGenBiomeMode::Procedural};
  std::string BiomeMapImagePath;
  // Decoded payload belongs to this immutable publication; pack copies share it.
  std::shared_ptr<const WorldGenBiomeMapImage> BiomeMapImage;
  int BiomeMapBlockScale{4};
  float BiomeBlendRadius{-1.0f};
  WorldGenPackPipeline Pipeline;
  PackHeightConfig Height;
  PackClimateConfig Climate;
  PackOresConfig Ores;
  PackCavesConfig Caves;
  PackAquifersConfig Aquifers;
  PackRavinesConfig Ravines;
  PackValleysConfig Valleys;
  PackLakesConfig Lakes;
  std::unordered_map<std::string, BiomePackDefinition> Biomes;
  std::shared_ptr<const UBiomeDefinitionRegistry> BiomeRegistry;
  std::vector<BiomeHandle> SurfaceClimateBiomes;
  std::vector<BiomeHandle> CaveClimateBiomes;
};

enum class WorldGenPackDocument {Root, Pipeline, Height, Climate, Ores,
  Valleys, Lakes, Ravines, Caves, Aquifers};
struct PackRegistryRetainedSource;
// Borrowed DOM application shared by file loaders and source/semantic checks.
void ApplyWorldGenPackDocument(WorldGenPackDocument kind,
    const nlohmann::json &json, WorldGenPack &pack,PackRegistryRetainedSource *source=nullptr);
BiomePackDefinition CompileWorldGenBiomeCatalog(const nlohmann::json &json,
    const std::string &biomeId,NameStorageEnvelope *completedSource=nullptr);

struct WorldGenPackBiomeIndex
{
  std::shared_ptr<const UBiomeDefinitionRegistry> Registry;
  std::vector<BiomeHandle> Surface;
  std::vector<BiomeHandle> Cave;
};
WorldGenPackBiomeIndex CompileWorldGenPackBiomeIndex(const WorldGenPack &pack,NameStorageEnvelope *registrySource=nullptr);

class UWorldGenPack
{
public:
  static bool LoadFromDirectory(const std::string &packDir);
  static bool LoadPackId(const std::string &packId);
  static bool ReloadActive();
  static std::vector<std::string> ListPackIds();
  static std::vector<WorldGenPackInfo> ListPackInfos();
  /// Prefer GetSnapshot() for cross-thread / long-lived readers.
  static const WorldGenPack &Get();
  static std::shared_ptr<const WorldGenPack> GetSnapshot();
  static CatalogInputSourcePublication<WorldGenPack> GetInputSourceSnapshot();
  static size_t InputSourcePublicationInlineBytes() noexcept;
  static std::shared_ptr<const WorldGenPack> GetThreadReadSnapshot();
  static void ReleaseThreadRead() noexcept;
  static const std::string &GetActiveDirectoryForCensus() {return ActivePackDir;}
  static const PackHeightConfig &HeightConfig();
  static const PackClimateConfig &ClimateConfig();
  static const PackOresConfig &OresConfig();
  static const PackCavesConfig &CavesConfig();
  static const PackAquifersConfig &AquifersConfig();
  static const PackRavinesConfig &RavinesConfig();
  static const PackValleysConfig &ValleysConfig();
  static const PackLakesConfig &LakesConfig();
  /// Copies pack cave/ravine values into `settings`. With
  /// `preserveUserFields` (worldgen profile >= 3) the values the new-world form
  /// exposes (cave max depth; ravine enabled/rarity/aquatic depth/fill water)
  /// are left as the user set them and only the pack-only fields are applied.
  static void ApplyPackCaveDefaults(ProceduralSettings &settings,
                                    bool preserveUserFields = false);
  static void ApplyPackRavineDefaults(ProceduralSettings &settings,
                                      bool preserveUserFields = false);
  static const BiomeHeightProfile *HeightProfileFor(const std::string &biomeId);
  static const BiomeHeightProfile *HeightProfileFor(const WorldGenPack &pack,
                                                    const std::string &biomeId);
  static const BiomePackDefinition *
  BiomeDefinitionFor(const std::string &biomeId);
  static const BiomePackDefinition *
  BiomeDefinitionFor(const WorldGenPack &pack, const std::string &biomeId);
  static float FeatureWeightMultiplier(const std::string &biomeId,
                                       const std::string &prefabName);
  static float FeatureWeightMultiplier(const WorldGenPack &pack,
                                       const std::string &biomeId,
                                       const std::string &prefabName);
  static float SubBiomePoolWeightMultiplier(const std::string &biomeId,
                                            SubBiomeId subBiome,
                                            ObjectFeaturePool pool);
  static float SubBiomePoolWeightMultiplier(const WorldGenPack &pack,
                                            const std::string &biomeId,
                                            SubBiomeId subBiome,
                                            ObjectFeaturePool pool);
  static BiomeId BiomeAtImage(int worldX, int worldZ);
  static BiomeId BiomeAtImage(const WorldGenPack &pack, int worldX, int worldZ);

private:
  static std::shared_ptr<const WorldGenPack> &ThreadReadKeep();
  static std::shared_ptr<const WorldGenPack> MakeInitial();
  static void CaptureInputSource(ImmutableCatalogInputSource &out,const std::shared_ptr<const WorldGenPack> &root,const NameStorageEnvelope &body) noexcept;
  friend class PackPublicationHistory;
  static void Publish(std::shared_ptr<const WorldGenPack> pack,const ImmutableCatalogInputSource &source,
                      const NameStorageEnvelope &registryBody);
  // Published via atomic load/store for cross-thread readers.
  static std::shared_ptr<const WorldGenPack> Active;
  static ImmutableCatalogInputSource ActiveSource;
  static std::mutex ActiveSourceMutex;
  static std::string ActivePackDir;
};

} // namespace cutum
