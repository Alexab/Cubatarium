#pragma once

#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include <cstddef>
#include <cstdint>
#include <memory>

namespace cutum
{
struct ComposableWorldGenConfig;

enum WorldGenFeatureFlags : uint32_t
{
  kFeatureFlatSurfaceY = 1u << 0,
  kFeatureCaves = 1u << 1,
  kFeatureTrees = 1u << 2,
  kFeatureBiomes = 1u << 3,
  kFeatureStructures = 1u << 4,
  kFeatureFluids = 1u << 5,
  kFeatureTuning = 1u << 6,
  kFeatureOres = 1u << 7,
};

struct WorldGeneratorDescriptor
{
  ProceduralGenerator Id;
  const char *DisplayName;
  const char *Description;
  const char *PackId;
  uint32_t FeatureFlags;
  void (*ApplyDefaults)(ProceduralSettings &settings);
  std::unique_ptr<IUWorldGenPipeline> (*Create)(WorldGenContext ctx);
};

class UWorldGeneratorRegistry
{
public:
  static size_t Count();
  static const WorldGeneratorDescriptor &Get(size_t index);
  static const WorldGeneratorDescriptor *Find(ProceduralGenerator id);
  // Reads the same configuration builder as the selected real factory.
  // Settings are already resolved by the caller's actual input path; no
  // defaults,content,pipeline,world or owned payload is created here.
  static bool ReadComposableConfiguration(const ProceduralSettings &settings,
      ComposableWorldGenConfig &out) noexcept;
  static int IndexOf(ProceduralGenerator id);
  static std::unique_ptr<IUWorldGenPipeline> Create(WorldGenContext ctx);
};

} // namespace cutum
