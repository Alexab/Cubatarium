#include "Test/TestSupport.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Render/Engine/FluidMediumVolume.h"
#include "Render/Mesh/GpuFluidColumnScan.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "World/Fluids/FluidSurfaceColumnSlice.h"
#include "World/Math/GridMath.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <unordered_map>

static constexpr cutum::test::FatalExpectations Expect{"fluid_surface_slice_test"};

static std::shared_ptr<cutum::UBlockDefinitionStorage> MakeDefinitions()
{
  constexpr cutum::BlockId kWater = 9;
  constexpr cutum::BlockId kLava = 11;
  constexpr cutum::BlockId kStone = 8;
  auto definitions = std::make_shared<cutum::UBlockDefinitionStorage>();
  cutum::BlockDefinition water;
  water.Name = "water";
  water.Id = kWater;
  water.Physics = cutum::BlockPhysicsProfile::FromPreset("water");
  water.Render.Transparent = true;
  water.Render.Style = cutum::BlockRenderStyle::Fluid;
  cutum::BlockDefinition lava;
  lava.Name = "lava";
  lava.Id = kLava;
  lava.Physics = cutum::BlockPhysicsProfile::FromPreset("lava");
  lava.Render.Transparent = true;
  lava.Render.Style = cutum::BlockRenderStyle::Fluid;
  cutum::BlockDefinition stone;
  stone.Name = "stone";
  stone.Id = kStone;
  stone.Physics = cutum::BlockPhysicsProfile::Solid();
  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> by_id;
  by_id[kWater] = water;
  by_id[kLava] = lava;
  by_id[kStone] = stone;
  std::unordered_map<std::string, cutum::BlockId> name_to_id;
  name_to_id["water"] = kWater;
  name_to_id["lava"] = kLava;
  name_to_id["stone"] = kStone;
  definitions->ReplaceAll(std::move(by_id), std::move(name_to_id));
  return definitions;
}

static void FillFlatOcean(cutum::UBlockWorld &world, cutum::BlockId water_id,
                          int sea_y, int min_x, int max_x, int min_z, int max_z)
{
  for (int x = min_x; x <= max_x; ++x)
  {
    for (int z = min_z; z <= max_z; ++z)
    {
      world.SetBlock(glm::ivec3(x, sea_y, z), water_id);
    }
  }
}

static void TestCooperativeCpuTile(cutum::UBlockRegistry &registry,
                                   const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  SetPreferGpuFluidColumnScan(false);
  UFrameDeadline::Get().BeginFrame(0.0);
  UBlockWorld world;
  world.SetVerticalProfile({-160, 31, -40});
  world.SetFluidDefinitions(&definitions);
  const glm::ivec3 ground(1, 0, 3);
  const glm::ivec3 bottomBandCell(16, -107, 48);
  const glm::ivec3 wet(18, -43, 52);
  world.SetBlock(bottomBandCell, 9);
  world.SetBlock(wet, 9);
  world.SetBlock(wet - glm::ivec3(0, 1, 0), 9);

  FluidSurfaceCpuBuild build;
  FluidSurfaceCpuBudget refused(0.0);
  Expect(!build.Step(world, registry, 7, ground, -43, refused) &&
             build.ScannedColumns() == 0 && refused.ColumnsStarted() == 0,
         "refused frame leaves a pending tile without reading columns");
  FluidSurfaceCpuBudget one(0.1);
  Expect(!build.Step(world, registry, 7, ground, -43, one) &&
             one.ColumnsStarted() == 1 && build.ScannedColumns() == 1,
         "shared allowance admits one column and no partial tile");
  Expect(!build.Step(world, registry, 7, ground, -43, one) &&
             one.ColumnsStarted() == 1 && build.ScannedColumns() == 1,
         "second pass shares the consumed allowance");

  world.SetBlock(bottomBandCell, BLOCK_AIR);
  Expect(!build.Step(world, registry, 7, ground, -43, refused) &&
             build.ScannedColumns() == 0,
         "edit to earliest negative section invalidates a read column");
  FluidSurfaceCpuBudget replacement(0.1);
  Expect(!build.Step(world, registry, 7, ground, -43, replacement) &&
             build.ScannedColumns() == 1,
         "changed source starts a new candidate");
  Expect(!build.Step(world, registry, 8, ground, -43, refused) &&
             build.ScannedColumns() == 0,
         "old epoch cursor cannot be reused");
  const auto finish = [&](uint64_t epoch)
  {
    int charged = 0;
    for (int frame = 0; frame < CHUNK_SIZE * CHUNK_SIZE; ++frame)
    {
      FluidSurfaceCpuBudget budget;
      const auto *slice = build.Step(world, registry, epoch, ground, -43, budget);
      charged += budget.ColumnsStarted();
      Expect(budget.ColumnsStarted() * FluidSurfaceCpuBudget::kMaxReadsPerColumn *
                     FluidSurfaceCpuBudget::kEstimatePerReadMs <=
                 FluidSurfaceCpuBudget::kSyncBudgetMs,
             "one update cannot admit the former full-tile scan");
      if (slice)
      {
        Expect(charged == CHUNK_SIZE * CHUNK_SIZE, "all columns precede completion");
        return slice;
      }
    }
    return static_cast<const FluidSurfaceColumnSlice *>(nullptr);
  };
  const auto *current = finish(8);
  Expect(current && current->HasSurface(2, 4) && !current->HasSurface(0, 0),
         "current tile has the surviving wet ray and no stale bottom band cell");
  for (int z = 0; z < CHUNK_SIZE; ++z)
  {
    for (int x = 0; x < CHUNK_SIZE; ++x)
    {
      const auto direct = FindFluidColumnSurfaceAt(
          world, registry, ground.x * CHUNK_SIZE + x, ground.z * CHUNK_SIZE + z,
          -43);
      Expect(current->HasSurface(x, z) == direct.valid,
             "complete CPU tile has exact independent wet/dry coverage");
      if (direct.valid)
      {
        Expect(current->SurfaceBlockY[z][x] == direct.surfaceBlockY &&
                   current->BottomBlockY[z][x] == direct.bottomBlockY &&
                   current->FluidId[z][x] == direct.fluidId,
               "complete CPU tile preserves exact top/bottom/material");
      }
    }
  }
  world.SetBlock(wet, BLOCK_AIR);
  world.SetBlock(wet - glm::ivec3(0, 1, 0), BLOCK_AIR);
  build.Reset();
  Expect(!build.Ground() && !build.Step(world, registry, 8, ground, -43, refused),
         "retired payload cannot answer a new request");
  const auto *dry = finish(8);
  Expect(dry, "complete dry source is a real result");
  for (int z = 0; z < CHUNK_SIZE; ++z)
  {
    for (int x = 0; x < CHUNK_SIZE; ++x)
    {
      Expect(!dry->HasSurface(x, z), "removing the final source completes dry");
    }
  }
}

// A generated column stores no section for the open sky above its water. The
// proof that it is air can arrive after the water page was built, without any
// block changing.
static void TestWaterPageBelowProvenSky(cutum::UBlockRegistry &registry,
                                        const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  UFrameDeadline::Get().BeginFrame(0.0);
  UBlockWorld world;
  world.SetVerticalProfile({0, 127, 63});
  world.SetFluidDefinitions(&definitions);
  FillFlatOcean(world, 9, 63, 0, 15, 0, 15);
  bool proven = false;
  world.SetKnownOpenSkyAbsentQuery([&](glm::ivec3) { return proven; });

  FluidMediumVolume volume;
  const glm::ivec3 eye(8, 60, 8);
  Expect(volume.RefreshDomain(world, registry, 1, eye, 0, 1024), "water domain is accepted");
  const auto &domain = volume.GetDomain();
  const int water = domain.Index(glm::ivec3(0, 3, 0) - domain.Origin);
  const int sky = domain.Index(glm::ivec3(0, 4, 0) - domain.Origin);
  // Returns how often the water page was offered, and its last surface cell.
  const auto sweep = [&](uint16_t &surface)
  {
    int offered = 0;
    for (int frame = 0; frame < 200; ++frame)
    {
      FluidSurfaceCpuBudget budget;
      volume.Advance(world, budget);
      if (!volume.CanUpload(world))
        continue;
      if (domain.Index(volume.UploadPage()) == water)
      {
        ++offered;
        surface = volume.GetCells()[FluidMediumCellIndex({5, 15, 5})];
      }
      Expect(volume.Publish(world), "an unchanged page is published");
    }
    return offered;
  };

  uint16_t surface = kMediumDry;
  Expect(sweep(surface) == 1, "a page below an unknown section is built once");
  Expect(surface == kMediumUnknown, "water below an unknown section stays unknown");
  Expect(volume.Ready(water) && !volume.Ready(sky), "the unknown section has no page");
  proven = true;
  Expect(sweep(surface) == 1, "the page is built again once the sky is proven");
  Expect((surface >> 8) == static_cast<uint16_t>(FluidKind::Water) && (surface & 255u) > 0,
         "water below proven sky has a surface");
  Expect(volume.Ready(water) && !volume.Ready(sky),
         "proven sky gets no page, the sea seen from above keeps its tint");
}

int main()
{
  const auto definitions = MakeDefinitions();
  cutum::UBlockRegistry registry(nullptr, definitions);
  TestWaterPageBelowProvenSky(registry, *definitions);
  TestCooperativeCpuTile(registry, *definitions);
  // Preserve the existing packed scan oracle under its ordinary test stub.
  cutum::SetPreferGpuFluidColumnScan(true);
  cutum::UBlockWorld world;
  world.SetFluidDefinitions(definitions.get());

  constexpr cutum::BlockId kWater = 9;
  constexpr cutum::BlockId kLava = 11;
  constexpr int kSeaY = 63;

  FillFlatOcean(world, kWater, kSeaY, 0, 15, 0, 15);

  const cutum::FluidSurfaceColumnSlice slice =
      cutum::BuildFluidSurfaceColumnSlice(world, registry, glm::ivec3(0, 0, 0),
                                          kSeaY);
  for (int lz = 0; lz < cutum::CHUNK_SIZE; ++lz)
  {
    for (int lx = 0; lx < cutum::CHUNK_SIZE; ++lx)
    {
      Expect(slice.HasSurface(lx, lz), "flat ocean fills chunk slice");
      Expect(slice.SurfaceBlockY[lz][lx] == kSeaY, "ocean surface block y");
      Expect(slice.BottomBlockY[lz][lx] == kSeaY, "ocean bottom block y");
      Expect(slice.FluidId[lz][lx] == kWater, "ocean fluid id");
    }
  }

  const int corners[4][2] = {{0, 0}, {15, 0}, {0, 15}, {15, 15}};
  for (const auto &corner : corners)
  {
    const int bx = corner[0];
    const int bz = corner[1];
    const cutum::FluidColumnSurface direct =
        cutum::FindFluidColumnSurfaceAt(world, registry, bx, bz, kSeaY);
    Expect(direct.valid, "corner column valid");
    Expect(slice.SurfaceBlockY[bz][bx] == direct.surfaceBlockY,
           "slice matches direct query block y");
    Expect(slice.FluidId[bz][bx] == direct.fluidId,
           "slice matches direct query fluid id");
  }

  world.SetBlock(glm::ivec3(5, 10, 5), kLava);
  const cutum::FluidSurfaceColumnSlice lava_slice =
      cutum::BuildFluidSurfaceColumnSlice(world, registry, glm::ivec3(0, 0, 0),
                                          20);
  Expect(lava_slice.FluidId[5][5] == kLava, "lava pool column uses lava id");
  Expect(lava_slice.SurfaceBlockY[5][5] == 10, "lava pool surface block y");
  Expect(lava_slice.BottomBlockY[5][5] == 10, "lava pool bottom block y");
  Expect(cutum::FluidSurfaceIndexForBlock(kLava, registry) == 2,
         "lava maps to shader index 2");
  Expect(cutum::FluidSurfaceIndexForBlock(kWater, registry) == 1,
         "water maps to shader index 1");

  world.SetBlock(glm::ivec3(7, 10, 7), kWater);
  world.SetBlock(glm::ivec3(7, 15, 7), kWater);
  const cutum::FluidColumnSurface disjoint =
      cutum::FindFluidColumnSurfaceAt(world, registry, 7, 7, 12);
  Expect(disjoint.valid, "disjoint water column is valid");
  Expect(disjoint.bottomBlockY == 15,
         "disjoint water bottom is surface segment only");
  Expect(disjoint.surfaceBlockY == 15, "disjoint water surface block y");

  for (int y = 11; y <= 14; ++y)
  {
    world.SetBlock(glm::ivec3(8, y, 8), kWater);
  }
  world.SetBlock(glm::ivec3(8, 10, 8), kWater);
  world.SetBlock(glm::ivec3(8, 15, 8), kWater);
  const cutum::FluidColumnSurface contiguous =
      cutum::FindFluidColumnSurfaceAt(world, registry, 8, 8, 12);
  Expect(contiguous.valid, "contiguous water column is valid");
  Expect(contiguous.bottomBlockY == 10, "contiguous water bottom block y");
  Expect(contiguous.surfaceBlockY == 15, "contiguous water surface block y");

  std::cout << "fluid_surface_slice_test: ok" << std::endl;
  return 0;
}
