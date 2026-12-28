#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Platform/Log.h"
#include "Gpu/GlIncludes.h"
#include "Gpu/RenderBackendCaps.h"
#include "Render/Engine/FluidSurfaceMap.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "World/Core/BlockWorld.h"

#include <GLFW/glfw3.h>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>

using cutum::BlockDefinition;
using cutum::BlockId;
using cutum::BlockRenderStyle;
using cutum::FluidKind;
using cutum::UBlockDefinitionStorage;
using cutum::UBlockRegistry;
using cutum::UBlockWorld;
using cutum::UChunkMeshCache;
using cutum::UFluidSurfaceMap;

namespace
{

constexpr BlockId kStone = 8;
constexpr BlockId kWater = 9;

int gFailures = 0;

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL [fluid_surface_map_driver_test]: " << msg << std::endl;
    ++gFailures;
  }
}

struct HiddenGlWindow
{
  GLFWwindow *Window{nullptr};

  bool Init()
  {
    if (!glfwInit())
    {
      return false;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    Window = glfwCreateWindow(64, 64, "fluid_surface_map_driver_test", nullptr,
                              nullptr);
    if (!Window)
    {
      glfwTerminate();
      return false;
    }
    glfwMakeContextCurrent(Window);
    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK)
    {
      glfwDestroyWindow(Window);
      Window = nullptr;
      glfwTerminate();
      return false;
    }
    while (glGetError() != GL_NO_ERROR)
    {
    }
    return true;
  }

  ~HiddenGlWindow()
  {
    if (Window)
    {
      glfwDestroyWindow(Window);
      glfwTerminate();
    }
  }
};

std::shared_ptr<UBlockDefinitionStorage> MakeFluidTestDefinitions()
{
  auto storage = std::make_shared<UBlockDefinitionStorage>();

  BlockDefinition stone;
  stone.Name = "stone";
  stone.Render.Style = BlockRenderStyle::UCube;
  stone.Render.Transparent = false;
  stone.Physics = cutum::BlockPhysicsProfile::Solid();

  BlockDefinition water;
  water.Name = "water";
  water.Render.Style = BlockRenderStyle::Fluid;
  water.Render.Transparent = true;
  water.Physics = cutum::BlockPhysicsProfile::FromPreset("water");

  std::unordered_map<BlockId, BlockDefinition> by_id;
  by_id[kStone] = stone;
  by_id[kWater] = water;
  std::unordered_map<std::string, BlockId> name_to_id;
  name_to_id["stone"] = kStone;
  name_to_id["water"] = kWater;
  storage->ReplaceAll(std::move(by_id), std::move(name_to_id));
  return storage;
}

} // namespace

int main()
{
  cutum::CubatariumSetSuppressErrorDialogs(true);
  HiddenGlWindow gl;
  if (!gl.Init())
  {
    std::cerr << "fluid_surface_map_driver_test: no GL context (skip)"
              << std::endl;
    return 77;
  }

  // Probe GL caps so FluidSurfaceMap runs with real driver caps.
  cutum::RefreshRenderBackendCapsFromGl();

  UBlockRegistry registry(nullptr, MakeFluidTestDefinitions());
  registry.Reload();

  UBlockWorld world;
  // Populate a 16x16 water basin at chunk (0, 0, 0): stone floor y=0..3, water y=4..9.
  for (int x = 0; x < 16; ++x)
  {
    for (int z = 0; z < 16; ++z)
    {
      for (int y = 0; y <= 3; ++y)
      {
        world.SetBlock(glm::ivec3(x, y, z), kStone);
      }
      for (int y = 4; y <= 9; ++y)
      {
        world.SetBlock(glm::ivec3(x, y, z), kWater);
      }
    }
  }

  UChunkMeshCache cache;
  cache.SetRenderDistanceChunks(2);

  UFluidSurfaceMap surfaceMap;
  surfaceMap.EnsureGpuResources();

  const glm::ivec3 camBlock(8, 12, 8);
  uint64_t epoch = 1;
  const bool validFirst = surfaceMap.Update(
      world, registry, cache, camBlock, /*scanHintY=*/12, /*meshRevision=*/1,
      /*lastWallMs=*/4.0, /*cruise_throttle=*/false, /*enter_throttle=*/false,
      /*streamingFrameEpoch=*/epoch++);
  Expect(validFirst && surfaceMap.IsValid(),
         "initial Update produces a valid GPU fluid surface map");
  Expect(surfaceMap.GetSizeBlocks() > 0, "surface map window has positive size");
  Expect(surfaceMap.GetLastFrameStats().FullRebuild,
         "first build starts full window seed/upload");

  // Cooperative cold-seed builds ground tiles incrementally across frames
  // (FullRebuild stays true while ColdSeedGz_ != INT32_MAX or PendingRebuild
  // is non-empty). Pump until all cold tiles have drained and uploaded.
  for (int i = 0;
       i < 256 && (surfaceMap.GetLastFrameStats().FullRebuild ||
                   surfaceMap.GetLastFrameStats().DirtyChunksPending > 0);
       ++i)
  {
    surfaceMap.Update(world, registry, cache, camBlock, 12, 1, 4.0, false,
                      false, epoch++);
  }
  Expect(!surfaceMap.GetLastFrameStats().FullRebuild &&
             surfaceMap.GetLastFrameStats().DirtyChunksPending == 0,
         "cooperative cold-seed finishes full window rebuild and drains pending chunks");

  float surfaceY = -1000.0f;
  const bool sampled = surfaceMap.SampleSurfaceWorld(glm::ivec2(8, 8), surfaceY);
  Expect(sampled, "SampleSurfaceWorld finds populated water column at (8,8)");
  Expect(surfaceY >= 9.0f && surfaceY <= 10.5f,
         "sampled water surface height matches top water block y=9");

  // Dry column outside the populated basin reports no surface.
  float drySurfaceY = 0.0f;
  Expect(!surfaceMap.SampleSurfaceWorld(glm::ivec2(40, 40), drySurfaceY),
         "unpopulated column reports no fluid surface");

  // Steady-state Update at the same position must avoid full GPU rebuild.
  const bool validSteady = surfaceMap.Update(
      world, registry, cache, camBlock, 12, 1, 4.0, false, false, epoch++);
  Expect(validSteady && !surfaceMap.GetLastFrameStats().FullRebuild,
         "steady-state Update avoids redundant full GPU upload");

  // Raise water surface by 1 block and invalidate the column in the cache.
  for (int x = 0; x < 16; ++x)
  {
    for (int z = 0; z < 16; ++z)
    {
      world.SetBlock(glm::ivec3(x, 10, z), kWater);
    }
  }
  cache.InvalidateFluidSurfaceForColumn(glm::ivec3(0, 0, 0), false);
  for (int i = 0; i < 16; ++i)
  {
    surfaceMap.Update(world, registry, cache, camBlock, 12, 2, 4.0, false,
                      false, epoch++);
    if (surfaceMap.GetLastFrameStats().DirtyChunksPending == 0)
    {
      break;
    }
  }
  float raisedSurfaceY = -1000.0f;
  Expect(surfaceMap.SampleSurfaceWorld(glm::ivec2(8, 8), raisedSurfaceY) &&
             raisedSurfaceY > surfaceY + 0.5f,
         "dirty column patch raises sampled water surface height");

  // Exercise 3D medium volume lifecycle + retirement cleanup with zero GL errors.
  surfaceMap.PrepareMedium(world, registry, cache, camBlock, true);
  surfaceMap.AdvanceMedium(world, registry, cache, camBlock, epoch++);
  surfaceMap.Bind(0, 1, 2);
  surfaceMap.BindMedium(nullptr, true, nullptr);
  surfaceMap.PrepareMedium(world, registry, cache, camBlock, false);

  surfaceMap.DestroyGpuResources();
  Expect(!surfaceMap.IsValid(),
         "DestroyGpuResources resets surface map validity cleanly");
  Expect(glGetError() == GL_NO_ERROR,
         "no GL errors during fluid surface map lifecycle");

  if (gFailures != 0)
  {
    std::cerr << gFailures << " failure(s)" << std::endl;
    return 1;
  }
  std::cout << "fluid_surface_map_driver_test: PASS" << std::endl;
  return 0;
}
