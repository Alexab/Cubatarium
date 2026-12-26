#include "World/Physics/FluidSpreadSystem.h"
#include "Test/FluidTestHelpers.h"

#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include "World/Chunks/ChunkMutationSnapshot.h"
#include "World/Math/FluidCellState.h"
#include "World/Streaming/ShoreSealGate.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenContext.h"
#include "WorldGen/Core/WorldGenPack.h"
#include "WorldGen/Sampling/AquiferSampler.h"
#include "WorldGen/Stages/WorldGenStages.h"

#include <iostream>
#include <memory>
#include <unordered_set>

namespace
{

constexpr const char *kTestName = "fluid_worldgen_seal_test";
constexpr cutum::BlockId kStone = 8;
constexpr cutum::BlockId kWater = 9;

static cutum::WorldGenContext MakeSealContext(cutum::UBlockWorld &world,
                                              cutum::UBlockRegistry &registry,
                                              int sea_level = 63,
                                              bool density_caves = false)
{
  cutum::ProceduralSettings settings;
  settings.FillWater = true;
  settings.SeaLevel = sea_level;
  if (density_caves)
  {
    settings.TerrainBackendMode = cutum::TerrainBackend::Density3D;
    settings.EnableCaves = true;
  }
  cutum::WorldGenContext ctx(world, registry, settings);
  ctx.Blocks.Stone = kStone;
  ctx.Blocks.Water = kWater;
  return ctx;
}

static void FillStoneColumn(cutum::UBlockWorld &world, int x, int z, int top_y)
{
  for (int y = 0; y <= top_y; ++y)
  {
    world.SetBlock(glm::ivec3(x, y, z), kStone);
  }
}

static void TestFillColumnBelowSea()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 58);
  cutum::FillFluidColumn(ctx, 0, 0, 58);

  for (int y = 59; y <= 63; ++y)
  {
    FluidTest::Expect(world.GetBlock(glm::ivec3(0, y, 0)) == kWater, kTestName,
                      "below-sea column fills with water");
  }
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 58, 0)) == kStone, kTestName,
                    "surface block remains stone");
}

static void TestFillColumnAboveSea()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 65);
  cutum::FillFluidColumn(ctx, 0, 0, 65);

  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 63, 0)) != kWater, kTestName,
                    "above-sea column has no water fill");
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 65, 0)) == kStone, kTestName,
                    "surface block remains stone above sea");
}

static void TestFillColumnAfterRavineCarve()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry, 48);
  FillStoneColumn(world, 0, 0, 48);
  for (int y = 16; y <= 48; ++y)
  {
    world.SetBlock(glm::ivec3(0, y, 0), cutum::BLOCK_AIR);
  }

  cutum::FillFluidColumn(ctx, 0, 0, 48);

  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 15, 0)) == kStone, kTestName,
                    "ravine floor remains stone");
  for (int y = 16; y <= 48; ++y)
  {
    FluidTest::Expect(world.GetBlock(glm::ivec3(0, y, 0)) == kWater, kTestName,
                      "ravine-carved column fills to sea from actual floor");
  }
}

static void TestSealSinglePocket()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 58);
  world.SetBlock(glm::ivec3(0, 61, 0), kWater);
  world.SetFluidState(glm::ivec3(0, 61, 0), cutum::FluidCellState::Source());
  world.SetBlock(glm::ivec3(1, 61, 0), cutum::BLOCK_AIR);

  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock(glm::ivec3(1, 61, 0)) == kWater, kTestName,
                    "single air pocket seals to water");
}

static glm::ivec3 FindAquiferPosition(
    const cutum::UAquiferSampler &sampler, cutum::AquiferFluid fluid,
    int sea_level, int max_height)
{
  for (int y = 4; y < sea_level - 1; ++y)
  {
    for (int x = 1; x < cutum::CHUNK_SIZE - 1; ++x)
    {
      for (int z = 1; z < cutum::CHUNK_SIZE - 1; ++z)
      {
        if (sampler.SampleAt(x, y, z).Fluid == fluid)
        {
          return glm::ivec3(x, y, z);
        }
      }
    }
  }
  return glm::ivec3(-1, max_height, -1);
}

static void TestAquiferAwarePocketSeal()
{
  constexpr int sea_level = 63;
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry, sea_level, true);
  const cutum::UAquiferSampler sampler(
      ctx.Settings.Seed, ctx.Settings.SeaLevel, ctx.Settings.MaxHeight,
      cutum::UWorldGenPack::AquifersConfig());

  const glm::ivec3 dry = FindAquiferPosition(
      sampler, cutum::AquiferFluid::Dry, sea_level, ctx.Settings.MaxHeight);
  FluidTest::Expect(dry.x >= 0, kTestName,
                    "find dry underground aquifer cell for seal test");
  const glm::ivec3 dry_source = dry + glm::ivec3(1, 0, 0);
  world.SetBlock(dry_source, kWater);
  world.SetFluidState(dry_source,
                      cutum::FluidCellState::Source().WithKind(
                          cutum::FluidKind::Water));
  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock(dry) == cutum::BLOCK_AIR, kTestName,
                    "pocket sealing leaves dry aquifer cavities empty");

  cutum::UBlockWorld wet_world;
  cutum::UBlockRegistry wet_registry(
      nullptr, FluidTest::MakeTestFluidDefinitions());
  auto wet_ctx = MakeSealContext(wet_world, wet_registry, sea_level, true);
  const cutum::UAquiferSampler wet_sampler(
      wet_ctx.Settings.Seed, wet_ctx.Settings.SeaLevel,
      wet_ctx.Settings.MaxHeight, cutum::UWorldGenPack::AquifersConfig());
  const glm::ivec3 wet = FindAquiferPosition(
      wet_sampler, cutum::AquiferFluid::Water, sea_level,
      wet_ctx.Settings.MaxHeight);
  FluidTest::Expect(wet.x >= 0, kTestName,
                    "find wet underground aquifer cell for seal test");
  const glm::ivec3 wet_source = wet - glm::ivec3(1, 0, 0);
  wet_world.SetBlock(wet_source, kWater);
  wet_world.SetFluidState(wet_source,
                          cutum::FluidCellState::Source().WithKind(
                              cutum::FluidKind::Water));
  cutum::SealFluidPocketsInChunk(wet_ctx, 0, 0);
  FluidTest::Expect(wet_world.GetBlock(wet) == kWater, kTestName,
                    "pocket sealing still fills water-classified aquifers");
}

static void TestAquiferColumnRespectsLocalFluid()
{
  constexpr int sea_level = 63;
  constexpr cutum::BlockId kLava = 10;
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry, sea_level);
  ctx.Settings.FillLava = true;
  ctx.Blocks.Lava = kLava;
  cutum::AquiferParams aquifer_params =
      cutum::UWorldGenPack::AquifersConfig();
  aquifer_params.DryCellChance = 0.30f;
  aquifer_params.BarrierBand = 8.0f;
  aquifer_params.BarrierNoiseThreshold = -1.0f;
  aquifer_params.PressureDifferenceThreshold = 0;
  aquifer_params.LavaMaxY = 16;
  aquifer_params.LavaCellChance = 0.75f;
  const cutum::UAquiferSampler sampler(
      ctx.Settings.Seed, ctx.Settings.SeaLevel, ctx.Settings.MaxHeight,
      aquifer_params);

  const glm::ivec3 dry = FindAquiferPosition(
      sampler, cutum::AquiferFluid::Dry, sea_level, ctx.Settings.MaxHeight);
  const glm::ivec3 wet = FindAquiferPosition(
      sampler, cutum::AquiferFluid::Water, sea_level, ctx.Settings.MaxHeight);
  const glm::ivec3 lava = FindAquiferPosition(
      sampler, cutum::AquiferFluid::Lava, sea_level, ctx.Settings.MaxHeight);
  const glm::ivec3 barrier = FindAquiferPosition(
      sampler, cutum::AquiferFluid::Barrier, sea_level, ctx.Settings.MaxHeight);
  FluidTest::Expect(dry.x >= 0 && wet.x >= 0 && lava.x >= 0 && barrier.x >= 0,
                    kTestName, "find each aquifer class for column fill test");

  cutum::FillAquiferColumn(ctx, dry.x, dry.z, sea_level + 1, sampler);
  cutum::FillAquiferColumn(ctx, wet.x, wet.z, sea_level + 1, sampler);
  cutum::FillAquiferColumn(ctx, lava.x, lava.z, sea_level + 1, sampler);
  cutum::FillAquiferColumn(ctx, barrier.x, barrier.z, sea_level + 1, sampler);

  FluidTest::Expect(world.GetBlock(dry) == cutum::BLOCK_AIR, kTestName,
                    "dry aquifer cell remains air instead of receiving water");
  FluidTest::Expect(world.GetBlock(wet) == kWater, kTestName,
                    "water aquifer cell receives water");
  FluidTest::Expect(world.GetBlock(lava) == kLava, kTestName,
                    "deep lava aquifer cell receives lava");
  FluidTest::Expect(world.GetBlock(barrier) == kStone, kTestName,
                    "aquifer barrier cell is closed with stone");
}

static void TestSealChain8()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 58);
  world.SetBlock(glm::ivec3(0, 61, 0), kWater);
  world.SetFluidState(glm::ivec3(0, 61, 0), cutum::FluidCellState::Source());
  for (int x = 1; x <= 8; ++x)
  {
    world.SetBlock(glm::ivec3(x, 61, 0), cutum::BLOCK_AIR);
  }

  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  for (int x = 1; x <= 8; ++x)
  {
    FluidTest::Expect(world.GetBlock(glm::ivec3(x, 61, 0)) == kWater,
                      kTestName, "8-cell air chain seals fully");
  }
}

static void TestSealChain9()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 58);
  world.SetBlock(glm::ivec3(0, 61, 0), kWater);
  world.SetFluidState(glm::ivec3(0, 61, 0), cutum::FluidCellState::Source());
  // W5.4 raised the seal flood from 8 to 16 passes. A 15-cell chain (the
  // box is one chunk, x 0..15) now seals fully — previously the 9th cell
  // stayed open.
  for (int x = 1; x <= 15; ++x)
  {
    world.SetBlock(glm::ivec3(x, 61, 0), cutum::BLOCK_AIR);
  }

  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  for (int x = 1; x <= 15; ++x)
  {
    FluidTest::Expect(world.GetBlock(glm::ivec3(x, 61, 0)) == kWater,
                      kTestName, "15-cell air chain seals within 16 passes");
  }
}

static void TestElevatedWaterDoesNotRaiseTheOcean()
{
  using namespace cutum;
  for (bool committed : {false, true})
  {
    UBlockWorld world;
    UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDecorDefinitions());
    auto ctx = MakeSealContext(world, registry);
    // One high river over a hole in the bank and a lower sea on both sides
    // of the chunk seam. Include a resident air slice in the next column.
    for (int x = 12; x <= 16; ++x)
      world.SetBlock({x, 63, 8}, kWater);
    world.GetChunkManager().EnsureChunk({1, 4, 0});
    world.SetBlock({14, 68, 8}, kWater);
    world.SetBlock({14, 65, 8}, kStone);
    for (int y = 66; y <= 68; ++y)
      for (const glm::ivec3 bank : {glm::ivec3(13, y, 8), glm::ivec3(15, y, 8),
                                    glm::ivec3(14, y, 7), glm::ivec3(14, y, 9)})
        world.SetBlock(bank, kStone);
    world.SetBlock({13, 64, 8}, 10);
    for (int pass = 0; pass < 2; ++pass)
    {
      if (committed)
        SealFluidShoreAirOnChunkCommitted(world, registry, ctx.Settings, "",
                                         {0, 4, 0});
      else
        SealFluidPocketsInChunk(ctx, 0, 0);
    }
    FluidTest::Expect(world.GetBlock({14, 67, 8}) == kWater &&
                      world.GetBlock({14, 66, 8}) == kWater,
                      kTestName, "seal holes below high water");
    FluidTest::Expect(world.GetBlock({14, 64, 8}) == BLOCK_AIR &&
                      world.GetBlock({14, 65, 8}) == kStone,
                      kTestName, "do not raise sea through a river bed");
    for (int x : {12, 15, 16})
      for (int y = 64; y <= (x == 15 ? 65 : 68); ++y)
        FluidTest::Expect(world.GetBlock({x, y, 8}) == BLOCK_AIR, kTestName,
                          "high river must not turn open air over the sea into sources");
    FluidTest::Expect(world.GetBlock({13, 64, 8}) == 10 &&
                      PackFluidCellState(world.GetFluidState({13, 64, 8})) == 0,
                      kTestName, "open air decor stays dry beside a high river");
  }
}

static void TestRiverStepsAreHeldBySills()
{
  using namespace cutum;
  // A river along x that drops one block at x=8 and one at the chunk seam.
  const auto level = [](int x) { return x < 8 ? 67 : x < 16 ? 66 : 65; };
  const auto build = [&](UBlockWorld &world, int from, int to)
  {
    for (int x = from; x < to; ++x)
    {
      for (int y = 63; y <= 68; ++y)
        for (int z : {4, 6})
          world.SetBlock({x, y, z}, kStone);
      world.SetBlock({x, 63, 5}, kStone);
      for (int y = 64; y <= level(x); ++y)
      {
        world.SetBlock({x, y, 5}, kWater);
        world.SetFluidState({x, y, 5}, FluidCellState::Source());
      }
    }
    if (from == 0)
      for (int y = 63; y <= 68; ++y)
        world.SetBlock({0, y, 5}, kStone);
  };
  UBlockWorld world;
  UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDecorDefinitions());
  auto ctx = MakeSealContext(world, registry);
  build(world, 0, 16);
  // A tree of this column reached over the edge into an empty section.
  world.SetBlock({16, 70, 5}, kStone);
  SealFluidPocketsInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock({7, 67, 5}) == kStone &&
                        PackFluidCellState(world.GetFluidState({7, 67, 5})) == 0,
                    kTestName, "a river step ends in a dry sill");
  FluidTest::Expect(world.GetBlock({6, 67, 5}) == kWater &&
                        world.GetBlock({7, 66, 5}) == kWater &&
                        world.GetBlock({8, 66, 5}) == kWater &&
                        world.GetBlock({8, 67, 5}) == BLOCK_AIR,
                    kTestName, "both reaches keep their water");
  FluidTest::Expect(world.GetBlock({15, 66, 5}) == kWater, kTestName,
                    "an unknown neighbor does not decide the seam");
  build(world, 16, 31);
  world.SetBlock({31, 64, 5}, kStone);
  world.SetBlock({31, 65, 5}, kStone);
  // Something the player dug beside a source before the neighbor arrived.
  world.SetBlock({3, 67, 6}, BLOCK_AIR);
  SealFluidShoreAirOnChunkCommitted(world, registry, ctx.Settings, "", {0, 4, 0});
  FluidTest::Expect(world.GetBlock({15, 66, 5}) == kStone, kTestName,
                    "the seam step is held once its neighbor is resident");
  FluidTest::Expect(world.GetBlock({3, 67, 5}) == kWater, kTestName,
                    "a committed column is not sealed inside");
  world.SetBlock({3, 67, 6}, kStone);
  const auto *definitions = registry.GetDefinitions();
  for (int x = 1; x < 31; ++x)
    for (int y = 64; y <= 67; ++y)
      if (world.GetBlock({x, y, 5}) == kWater || world.IsAir({x, y, 5}))
        FluidTest::Expect(
            !UFluidSpreadSystem::HasSpreadTarget(world, *definitions, {x, y, 5}),
            kTestName, "a held river has nothing left to flow");
}

// The sea touches a dry cave only across a chunk seam. The worker cannot see
// that, the deferred pass over the committed columns closes it.
static void TestSeaWaitsForItsBarrier()
{
  using namespace cutum;
  std::unordered_set<glm::ivec3, IVec3Hash> queued;
  FluidTest::Expect(!ShoreSealPendingAround(queued, {4, 3, -2}), kTestName,
                    "without queued passes water may wake");
  for (int dz = -2; dz <= 2; ++dz)
    for (int dx = -2; dx <= 2; ++dx)
    {
      queued = {glm::ivec3(4 + dx, 0, -2 + dz)};
      const bool touches = std::abs(dx) <= 1 && std::abs(dz) <= 1;
      FluidTest::Expect(ShoreSealPendingAround(queued, {4, -1, -2}) == touches, kTestName,
                        "a pass of the column or a neighbor holds the water");
    }
}

static void TestSealChunkBoundarySameWorld()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, -1, 0, 58);
  world.SetBlock(glm::ivec3(-1, 61, 0), kWater);
  world.SetFluidState(glm::ivec3(-1, 61, 0), cutum::FluidCellState::Source());
  world.SetBlock(glm::ivec3(0, 61, 0), cutum::BLOCK_AIR);

  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 61, 0)) == kWater, kTestName,
                    "chunk boundary pocket seals when neighbor water is in world");
}

static void TestSealChunkBoundaryIsolated()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 58);
  world.SetBlock(glm::ivec3(0, 61, 0), cutum::BLOCK_AIR);

  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 61, 0)) == cutum::BLOCK_AIR,
                    kTestName,
                    "isolated air at boundary stays air without neighbor water");
}

static void TestSealPermeableDecorPocket()
{
  cutum::UBlockWorld world;
  constexpr cutum::BlockId kTallGrass = 10;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDecorDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 58);
  world.SetBlock(glm::ivec3(0, 61, 0), kWater);
  world.SetFluidState(glm::ivec3(0, 61, 0), cutum::FluidCellState::Source());
  world.SetBlock(glm::ivec3(1, 61, 0), kTallGrass);

  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock(glm::ivec3(1, 61, 0)) == kTallGrass,
                    kTestName, "permeable decor block preserved during seal");
  FluidTest::Expect(
      cutum::PackFluidCellState(world.GetFluidState(glm::ivec3(1, 61, 0))) != 0,
      kTestName, "permeable decor receives fluid_data during seal");
}

static void TestSealSeabedDecorWithWaterAbove()
{
  cutum::UBlockWorld world;
  constexpr cutum::BlockId kTallGrass = 10;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDecorDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 58);
  world.SetBlock(glm::ivec3(0, 61, 0), kTallGrass);
  world.SetBlock(glm::ivec3(0, 62, 0), kWater);
  world.SetFluidState(glm::ivec3(0, 62, 0), cutum::FluidCellState::Source());

  cutum::SealFluidPermeableDecorInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 61, 0)) == kTallGrass,
                    kTestName, "seabed decor block preserved");
  FluidTest::Expect(
      cutum::PackFluidCellState(world.GetFluidState(glm::ivec3(0, 61, 0))) != 0,
      kTestName, "seabed decor waterlogged when water is above");
}

static void TestRestoreWaterColumnReplacesPrefabDirt()
{
  cutum::UBlockWorld world;
  constexpr cutum::BlockId kSand = 11;
  constexpr cutum::BlockId kDirt = 12;
  constexpr cutum::BlockId kTallGrass = 10;
  auto definitions = FluidTest::MakeTestFluidDecorDefinitions();
  cutum::UBlockRegistry registry(nullptr, definitions);
  auto ctx = MakeSealContext(world, registry, 63);
  ctx.Blocks.Sand = kSand;
  ctx.Blocks.Dirt = kDirt;
  FillStoneColumn(world, 0, 0, 60);
  world.SetBlock(glm::ivec3(0, 61, 0), kStone);
  world.SetBlock(glm::ivec3(0, 62, 0), kSand);
  world.SetBlock(glm::ivec3(0, 63, 0), kDirt);
  world.SetBlock(glm::ivec3(0, 64, 0), kTallGrass);

  cutum::SealFluidPermeableDecorInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 63, 0)) == kWater, kTestName,
                    "prefab dirt in water column becomes water");
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 62, 0)) == kSand, kTestName,
                    "shore sand floor preserved");
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 64, 0)) == kTallGrass,
                    kTestName, "reeds above sea preserved");
  // Decor above the sea surface must not be waterlogged: the flooded cell
  // would render as a water cube standing on the surface with the plant inside.
  FluidTest::Expect(
      cutum::PackFluidCellState(world.GetFluidState(glm::ivec3(0, 64, 0))) == 0,
      kTestName, "reeds above sea not waterlogged");
}

static void TestSealAirAboveWaterloggedDecor()
{
  cutum::UBlockWorld world;
  constexpr cutum::BlockId kTallGrass = 10;
  cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDecorDefinitions());
  auto ctx = MakeSealContext(world, registry);
  FillStoneColumn(world, 0, 0, 58);
  world.SetBlock(glm::ivec3(0, 61, 0), kTallGrass);
  world.SetBlock(glm::ivec3(0, 62, 0), cutum::BLOCK_AIR);
  world.SetBlock(glm::ivec3(0, 63, 0), kWater);
  world.SetFluidState(glm::ivec3(0, 63, 0), cutum::FluidCellState::Source());

  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  cutum::SealFluidPermeableDecorInChunk(ctx, 0, 0);
  cutum::SealFluidPocketsInChunk(ctx, 0, 0);
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 61, 0)) == kTallGrass,
                    kTestName, "decor preserved when sealing air gap above");
  FluidTest::Expect(
      cutum::PackFluidCellState(world.GetFluidState(glm::ivec3(0, 61, 0))) != 0,
      kTestName, "decor waterlogged before air gap seals");
  FluidTest::Expect(world.GetBlock(glm::ivec3(0, 62, 0)) == kWater, kTestName,
                    "air above waterlogged decor seals to water");
}

/// V_fluid: IntraChunkSeal helper must match full commit seal with shore_air=false.
static void TestIntraChunkSealMatchesShoreFalse()
{
  auto run = [](bool use_intra_api)
  {
    cutum::UBlockWorld world;
    cutum::UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
    cutum::ProceduralSettings settings;
    settings.FillWater = true;
    settings.SeaLevel = 63;
    FillStoneColumn(world, 0, 0, 58);
    world.SetBlock(glm::ivec3(0, 60, 0), cutum::BLOCK_AIR);
    world.SetBlock(glm::ivec3(0, 61, 0), cutum::BLOCK_AIR);
    world.SetBlock(glm::ivec3(0, 62, 0), cutum::BLOCK_AIR);
    world.SetBlock(glm::ivec3(0, 63, 0), kWater);
    world.SetFluidState(glm::ivec3(0, 63, 0), cutum::FluidCellState::Source());
    if (use_intra_api)
    {
      cutum::SealFluidIntraChunkOnCommitted(world, registry, settings, "",
                                            glm::ivec3(0, 0, 0));
    }
    else
    {
      cutum::SealFluidShoreOnChunkCommitted(world, registry, settings, "",
                                            glm::ivec3(0, 0, 0),
                                            /*include_shore_air=*/false);
    }
    return world.GetBlock(glm::ivec3(0, 62, 0));
  };
  FluidTest::Expect(run(true) == run(false), kTestName,
                    "IntraChunkSeal API matches shore_air=false path");
  FluidTest::Expect(run(true) == kWater, kTestName,
                    "IntraChunkSeal fills wet pocket");
}

static void TestMutationSnapshotTracksContentAndIncarnation()
{
  using namespace cutum;
  UBlockWorld world;
  const glm::ivec3 pos(0, -40, 0), coord(0, -3, 0);
  world.SetBlock(pos, kWater);
  ChunkMutationSnapshot before(world, {-1, -4, -1}, {1, -2, 1});
  world.GetChunkManager().GetChunk(coord)->SetLightLocal({0, 8, 0}, 7, 4);
  std::vector<glm::ivec3> changed;
  before.AppendChanged(world, changed);
  FluidTest::Expect(changed.empty(), kTestName,
                    "light-only changes do not invent fluid/geometry deltas");
  world.SetFluidState(pos, FluidCellState::Source().WithKind(FluidKind::Water));
  world.SetBlock({16, -40, 0}, kStone);
  before.AppendChanged(world, changed);
  FluidTest::Expect(
      changed.size() == 2 &&
          std::find(changed.begin(), changed.end(), coord) != changed.end() &&
          std::find(changed.begin(), changed.end(), glm::ivec3(1, -3, 0)) !=
              changed.end(),
      kTestName,
      "fluid-only edits and creation in an absent neighbor are captured");
  ChunkMutationSnapshot reused(world, coord, coord);
  const auto old_revision =
      world.GetChunkManager().GetChunk(coord)->GetContentRevision();
  world.GetChunkManager().RemoveChunk(coord);
  world.SetBlock(pos, kWater);
  world.SetFluidState(pos, FluidCellState::Source().WithKind(FluidKind::Water));
  FluidTest::Expect(
      world.GetChunkManager().GetChunk(coord)->GetContentRevision() ==
          old_revision,
      kTestName, "reuse fixture has the same local content revision");
  changed.clear();
  reused.AppendChanged(world, changed);
  FluidTest::Expect(
      changed.size() == 1 && changed.front() == coord, kTestName,
      "incarnation reuse cannot hide behind an equal content revision");
}

static void TestCommittedShoreSealPreservesRetiredNeighbors()
{
  using namespace cutum;
  for (const glm::ivec3 column : {glm::ivec3(6, 0, 6), glm::ivec3(-6, 0, -6)})
    for (const bool air_only : {false, true})
    {
      UBlockWorld world;
      UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
      ProceduralSettings settings;
      settings.FillWater = true;
      settings.SeaLevel = 63;
      const glm::ivec3 target(column.x * CHUNK_SIZE, 62,
                              column.z * CHUNK_SIZE + 15);
      const glm::ivec3 coord = UChunkManager::WorldToChunk(target);
      const glm::ivec3 source = target + glm::ivec3(-1, 0, 0);
      const glm::ivec3 owner(column.x - 1, 0, column.z);
      world.GetChunkManager().EnsureChunk(coord);
      const auto retired =
          world.GetChunkManager().GetChunk(coord)->GetIncarnation();
      world.GetChunkManager().RemoveChunk(coord);
      world.SetBlock(source, kWater);
      world.SetFluidState(source,
                          FluidCellState::Source().WithKind(FluidKind::Water));
      std::vector<glm::ivec3> changed;
      auto seal = [&]
      {
        changed.clear();
        if (air_only)
          SealFluidShoreAirOnChunkCommitted(world, registry, settings, "",
                                            owner, &changed);
        else
          SealFluidShoreOnChunkCommitted(world, registry, settings, "", owner,
                                         true, &changed);
      };
      const auto resident = world.GetChunkManager().GetResidentChunkCount();
      seal();
      FluidTest::Expect(!world.GetChunkManager().HasChunk(coord) &&
                            world.GetChunkManager().GetResidentChunkCount() ==
                                resident,
                        kTestName,
                        "committed shore maintenance cannot resurrect retired "
                        "neighbor terrain");
      FluidTest::Expect(
          std::find(changed.begin(), changed.end(), coord) == changed.end(),
          kTestName, "unknown shore targets do not publish invented mutations");
      world.GetChunkManager().EnsureChunk(coord);
      FluidTest::Expect(
          world.GetChunkManager().GetChunk(coord)->GetIncarnation() != retired,
          kTestName, "returning neighbor has fresh geometry ownership");
      seal();
      FluidTest::Expect(
          world.GetBlock(target) == kWater &&
              PackFluidCellState(world.GetFluidState(target)) != 0 &&
              std::find(changed.begin(), changed.end(), coord) != changed.end(),
          kTestName,
          "returned resident AIR still receives shore water and publication");
      world.GetChunkManager().RemoveChunk(coord);
      seal();
      FluidTest::Expect(
          !world.GetChunkManager().HasChunk(coord) &&
              world.GetBlock(source) == kWater,
          kTestName,
          "repeated deferred shore work cannot recreate an evicted neighbor");
    }
}

static void TestCommittedShoreSealDefersIncompleteColumns()
{
  using namespace cutum;
  // World_261 save/reload: both columns had an isolated section below sea
  // level and another in the canopy, but no terrain base or disk owner.
  for (const glm::ivec3 section : {glm::ivec3(9, 2, 6), glm::ivec3(9, 3, 7)})
    for (const bool air_only : {false, true})
    {
      bool complete = false;
      UBlockWorld world;
      UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
      ProceduralSettings settings;
      settings.FillWater = true;
      settings.EnableCaves = false;
      settings.SeaLevel = 63;
      const glm::ivec3 target = section * CHUNK_SIZE + glm::ivec3(0, 14, 7);
      const glm::ivec3 source = target - glm::ivec3(1, 0, 0);
      const glm::ivec3 owner(section.x - 1, 0, section.z);
      const glm::ivec3 fragment = target + glm::ivec3(1, 0, 0);
      world.SetBlock(fragment, kStone);
      world.SetBlock({fragment.x, 4 * CHUNK_SIZE, fragment.z}, kStone);
      world.SetBlock(source, kWater);
      world.SetFluidState(source,
                          FluidCellState::Source().WithKind(FluidKind::Water));
      world.SetTerrainColumnWriteAdmission(
          [](const void *context, glm::ivec3 column)
          { return column.x == 8 || *static_cast<const bool *>(context); },
          &complete);
      const auto before =
          world.GetChunkManager().GetChunk(section)->GetContentRevision();
      std::vector<glm::ivec3> changed;
      auto seal = [&](glm::ivec3 column)
      {
        changed.clear();
        return air_only
                   ? SealFluidShoreAirOnChunkCommitted(
                         world, registry, settings, "", column, &changed)
                   : SealFluidShoreOnChunkCommitted(
                         world, registry, settings, "", column, true, &changed);
      };
      FluidTest::Expect(!seal(section) && changed.empty(), kTestName,
                        "stale shore work for an incomplete owner is deferred");
      seal(owner);
      FluidTest::Expect(
          world.GetBlock(target) == BLOCK_AIR &&
              PackFluidCellState(world.GetFluidState(target)) == 0 &&
              world.GetChunkManager().GetChunk(section)->GetContentRevision() ==
                  before &&
              std::find(changed.begin(), changed.end(), section) == changed.end(),
          kTestName,
          "resident fragments receive neither shore writes nor save obligations");
      complete = true;
      seal(owner);
      FluidTest::Expect(
          world.GetBlock(target) == kWater && world.GetBlock(fragment) == kStone &&
              PackFluidCellState(world.GetFluidState(target)) != 0 &&
              std::find(changed.begin(), changed.end(), section) != changed.end(),
          kTestName, "a later admitted shore pass fills and publishes the seam");
    }
}

static void TestCommittedShoreSealReportsDeepNeighborMutations()
{
  using namespace cutum;
  UBlockWorld world;
  UBlockRegistry registry(nullptr, FluidTest::MakeTestFluidDefinitions());
  ProceduralSettings settings;
  settings.FillWater = true;
  settings.SeaLevel = 63;
  // This positive neighbor-mutation fixture owns resident AIR, not unknown
  // data.
  world.GetChunkManager().EnsureChunk({1, -3, 0});
  world.SetBlock({15, -40, 8}, kWater);
  world.SetFluidState({15, -40, 8},
                      FluidCellState::Source().WithKind(FluidKind::Water));
  std::vector<glm::ivec3> changed;
  const bool sealed = SealFluidShoreAirOnChunkCommitted(
      world, registry, settings, "", {0, -3, 0}, &changed);
  FluidTest::Expect(sealed && world.GetBlock({16, -40, 8}) == kWater, kTestName,
                    "committed shore seal mutates a deep neighboring column");
  FluidTest::Expect(
      std::find(changed.begin(), changed.end(), glm::ivec3(1, -3, 0)) !=
          changed.end(),
      kTestName,
      "change set includes the negative neighboring slice, far below sea band");
  FluidTest::Expect(std::find(changed.begin(), changed.end(),
                              glm::ivec3(0, -3, 0)) != changed.end(),
                    kTestName,
                    "change set also includes the directly sealed column");
}

} // namespace

int main()
{
  TestElevatedWaterDoesNotRaiseTheOcean();
  TestRiverStepsAreHeldBySills();
  TestSeaWaitsForItsBarrier();
  TestCommittedShoreSealPreservesRetiredNeighbors();
  TestCommittedShoreSealDefersIncompleteColumns();
  TestFillColumnBelowSea();
  TestFillColumnAboveSea();
  TestFillColumnAfterRavineCarve();
  TestSealSinglePocket();
  TestAquiferAwarePocketSeal();
  TestAquiferColumnRespectsLocalFluid();
  TestSealChain8();
  TestSealChain9();
  TestSealChunkBoundarySameWorld();
  TestSealChunkBoundaryIsolated();
  TestSealPermeableDecorPocket();
  TestSealSeabedDecorWithWaterAbove();
  TestRestoreWaterColumnReplacesPrefabDirt();
  TestSealAirAboveWaterloggedDecor();
  TestIntraChunkSealMatchesShoreFalse();
  TestMutationSnapshotTracksContentAndIncarnation();
  TestCommittedShoreSealReportsDeepNeighborMutations();

  std::cout << kTestName << ": OK" << std::endl;
  return 0;
}
