#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include "WorldGen/Sampling/BiomeSource.h"

namespace cutum
{

BiomeWeightSet UProceduralClimateBiomeSource::SampleSurfaceWeights(
    int x, int z, int coarseY, int seaLevel, int maxHeight) const
{
  return Sampler.WeightsAt(x, z, coarseY, seaLevel, maxHeight);
}

BiomeId UProceduralClimateBiomeSource::Sample3D(int x, int y, int z,
                                                int surfaceY, int seaLevel,
                                                int maxHeight) const
{
  return Sampler.At3D(x, y, z, surfaceY, seaLevel, maxHeight);
}

BiomeKey UProceduralClimateBiomeSource::Sample3DKey(int x, int y, int z,
                                                    int surfaceY, int seaLevel,
                                                    int maxHeight) const
{
  return Sample3DKeyRef(x, y, z, surfaceY, seaLevel, maxHeight).Get();
}

BiomeKeyRef UProceduralClimateBiomeSource::Sample3DKeyRef(
    int x, int y, int z, int surfaceY, int seaLevel, int maxHeight) const
{
  return Sampler.At3DKeyRef(x, y, z, surfaceY, seaLevel, maxHeight);
}

BiomeWeightSet ImageMapBiomeSource::SampleSurfaceWeights(int x, int z,
                                                         int coarseY,
                                                         int seaLevel,
                                                         int maxHeight) const
{
  (void)coarseY;
  (void)seaLevel;
  (void)maxHeight;
  BiomeWeightSet weights;
  const BiomeId biome = UWorldGenPack::BiomeAtImage(x, z);
  weights.SetWeight(BiomeHandleForId(biome), 1.0f);
  return weights;
}

BiomeId ImageMapBiomeSource::Sample3D(int x, int y, int z, int surfaceY,
                                      int seaLevel, int maxHeight) const
{
  if (y >= surfaceY - 2)
  {
    return UWorldGenPack::BiomeAtImage(x, z);
  }
  return CaveSampler.At3D(x, y, z, surfaceY, seaLevel, maxHeight);
}

BiomeKey ImageMapBiomeSource::Sample3DKey(int x, int y, int z, int surfaceY,
                                          int seaLevel, int maxHeight) const
{
  return Sample3DKeyRef(x, y, z, surfaceY, seaLevel, maxHeight).Get();
}

BiomeKeyRef ImageMapBiomeSource::Sample3DKeyRef(int x, int y, int z,
                                                int surfaceY, int seaLevel,
                                                int maxHeight) const
{
  if (y >= surfaceY - 2)
  {
    return BiomeKeyRefForId(UWorldGenPack::BiomeAtImage(x, z));
  }
  return CaveSampler.At3DKeyRef(x, y, z, surfaceY, seaLevel, maxHeight);
}

} // namespace cutum
