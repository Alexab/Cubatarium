#include "WorldGen/Pipelines/ComposableWorldGenerator.h"

#include <cstdlib>

namespace cutum
{

IUWorldGenPipeline::IUWorldGenPipeline(WorldGenContext ctx)
    : Ctx(std::move(ctx))
{
}

glm::vec3 IUWorldGenPipeline::DefaultSpawnPosition(int, int, float) const
{
  std::abort();
}

glm::vec3 IUWorldGenPipeline::ResolvePlayerSpawnPosition(const UBlockWorld &,
                                                         UBlockRegistry &, int,
                                                         int, float) const
{
  std::abort();
}

bool IUWorldGenPipeline::TickSpawnResolve(const UBlockWorld &,
                                          UBlockRegistry &, int, int, int,
                                          glm::vec3 &, float)
{
  std::abort();
}

void IUWorldGenPipeline::GenerateSpawnPatch(int, int, int,
                                            WorldGenColumnProgressFn)
{
  std::abort();
}

void IUWorldGenPipeline::GenerateFullPatch(int, int, int,
                                           WorldGenColumnProgressFn)
{
  std::abort();
}

// Config/metadata unit tests link WorldGeneratorRegistry.cpp solely for
// WorldGeneratorDescriptor lookup (ApplyDefaults / Find). They never construct
// a live WorldGen pipeline; stub UComposableWorldGenerator so those unit tests
// stay fast and decoupled from WorldGen stage implementations.
UComposableWorldGenerator::UComposableWorldGenerator(
    WorldGenContext ctx, ComposableWorldGenConfig config)
    : IUWorldGenPipeline(std::move(ctx)), Config(config)
{
  std::abort();
}

void UComposableWorldGenerator::GenerateColumn(int, int) { std::abort(); }

int UComposableWorldGenerator::SurfaceYAt(int, int) const { std::abort(); }

PipelineStorageSnapshot
UComposableWorldGenerator::InspectRetainedStorage(bool) const noexcept
{
  return {};
}

} // namespace cutum
