#include "Test/TestSupport.h"
#include "World/Physics/FluidEditLightBatch.h"
#include "Core/Platform/Log.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/Environment.h"
#include "Test/OrdinaryNewObservation.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/Diagnostics/FlightFrameTiming.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Lighting/ChunkLighting.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/GpuFullLightingPipeline.h"
#include "World/Lighting/LightUtil.h"
#include "World/Lighting/DenseSkyRows.h"
#include "World/Lighting/PersistedSectionLight.h"
#include "World/Lighting/RelightInputValidation.h"
#include "World/Lighting/RelightResultInstall.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <type_traits>
#include <unordered_map>

namespace cutum
{
void SetTestSkylightSeedAvailable(bool available);
uint64_t UJobStageTrace::GetStreamingFrameEpoch() { return 0; }
struct RelightHeapSample
{
  std::string_view phase;
  size_t live, peak;
};
std::array<RelightHeapSample, 20> RelightHeapSamples{};
size_t RelightHeapSampleCount = 0;
void CubatariumLogInfo(const char *tag, const std::string &phase)
{
  if (std::string_view(tag) != "RelightStorage")
    return;
  constexpr std::array<std::string_view, 6> phases{
      "selected", "captured", "computed", "snapshot freed", "installed", "reused"};
  const auto found = std::find(phases.begin(), phases.end(), phase);
  std::lock_guard lock(observation::StateMutex);
  if (!observation::State.active || RelightHeapSampleCount == RelightHeapSamples.size() ||
      found == phases.end())
    std::abort();
  auto &sample = RelightHeapSamples[RelightHeapSampleCount++];
  sample = {*found, observation::State.live, observation::State.peak};
  observation::State.peak = observation::State.live;
}
} // namespace cutum

static constexpr cutum::test::FatalExpectations Expect{"chunk_lighting_propagation_test"};

static std::shared_ptr<cutum::UBlockRegistry> MakeRegistry()
{
  constexpr cutum::BlockId kStone = 8;
  constexpr cutum::BlockId kTorch = 50;
  auto definitions = std::make_shared<cutum::UBlockDefinitionStorage>();
  cutum::BlockDefinition stone;
  stone.Name = "stone";
  stone.Id = kStone;
  stone.Physics = cutum::BlockPhysicsProfile::Solid();
  cutum::BlockDefinition torch;
  torch.Name = "torch";
  torch.Id = kTorch;
  torch.Physics = cutum::BlockPhysicsProfile::Solid();
  torch.Render.Style = cutum::BlockRenderStyle::Cross;
  torch.Lighting.Emission = 14;
  cutum::BlockDefinition water;
  water.Name = "water";
  water.Id = 9;
  water.Physics = cutum::BlockPhysicsProfile::FromPreset("water");
  water.Render.Transparent = true;
  water.Render.Style = cutum::BlockRenderStyle::Fluid;
  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> by_id;
  by_id[kStone] = stone;
  by_id[kTorch] = torch;
  by_id[9] = water;
  std::unordered_map<std::string, cutum::BlockId> name_to_id;
  name_to_id["stone"] = kStone;
  name_to_id["torch"] = kTorch;
  name_to_id["water"] = 9;
  definitions->ReplaceAll(std::move(by_id), std::move(name_to_id));
  return std::make_shared<cutum::UBlockRegistry>(nullptr, definitions);
}

static int SkyAt(const cutum::UBlockWorld &world, glm::ivec3 pos)
{
  const glm::ivec3 chunk_coord = cutum::UChunkManager::WorldToChunk(pos);
  const cutum::UChunk *chunk = world.GetChunkManager().GetChunk(chunk_coord);
  if (!chunk)
  {
    return -1;
  }
  return chunk->GetSkyLightLocal(
      cutum::UChunkManager::WorldToLocal(pos));
}

static int BlockAt(const cutum::UBlockWorld &world, glm::ivec3 pos)
{
  const glm::ivec3 chunk_coord = cutum::UChunkManager::WorldToChunk(pos);
  const cutum::UChunk *chunk = world.GetChunkManager().GetChunk(chunk_coord);
  if (!chunk)
  {
    return -1;
  }
  return chunk->GetBlockLightLocal(
      cutum::UChunkManager::WorldToLocal(pos));
}

static void BuildEnclosedRoom(cutum::UBlockWorld &world, cutum::BlockId stone,
                              int floor_y)
{
  for (int x = 4; x <= 11; ++x)
  {
    for (int z = 4; z <= 11; ++z)
    {
      world.SetBlock(glm::ivec3(x, floor_y, z), stone);
    }
  }
  for (int x = 4; x <= 11; ++x)
  {
    for (int y = floor_y + 1; y <= 15; ++y)
    {
      world.SetBlock(glm::ivec3(x, y, 4), stone);
      world.SetBlock(glm::ivec3(x, y, 11), stone);
    }
  }
  for (int z = 4; z <= 11; ++z)
  {
    for (int y = floor_y + 1; y <= 15; ++y)
    {
      world.SetBlock(glm::ivec3(4, y, z), stone);
      world.SetBlock(glm::ivec3(11, y, z), stone);
    }
  }
}

static void TestSixFaceMaterialAndRemovalContract()
{
  using namespace cutum;
  const std::array<glm::ivec3, 6> directions{{{1,0,0},{-1,0,0},{0,1,0},
                                             {0,-1,0},{0,0,1},{0,0,-1}}};
  for (const auto direction : directions)
  {
    auto definitions = std::make_shared<UBlockDefinitionStorage>();
    BlockDefinition stone, water, torch, cross;
    stone.Physics = BlockPhysicsProfile::Solid();
    water.Physics.IsLiquid = true;
    water.Render.Style = BlockRenderStyle::Fluid;
    torch.Physics = BlockPhysicsProfile::Solid();
    torch.Render.Style = BlockRenderStyle::Cross;
    torch.Lighting.Emission = 14;
    cross.Physics = BlockPhysicsProfile::Solid();
    cross.Render.Style = BlockRenderStyle::Cross;
    const auto install_catalog = [&]
    {
      definitions->ReplaceAll({{8,stone},{9,water},{50,torch},{51,cross}},
          {{"stone",8},{"water",9},{"torch",50},{"cross",51}});
    };
    install_catalog();
    UBlockRegistry registry(nullptr, definitions);
    UBlockWorld world;
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    glm::ivec3 source(15,-33,15);
    if (direction.x < 0 || direction.y < 0 || direction.z < 0)
      source -= direction;
    const glm::ivec3 u = direction.x ? glm::ivec3(0,1,0) : glm::ivec3(1,0,0);
    const glm::ivec3 v = direction.z ? glm::ivec3(0,1,0) : glm::ivec3(0,0,1);
    // A closed one-voxel corridor makes the expected field analytic. Literal
    // directions are independent of the production neighbor traversal table.
    for (int i = -1; i <= 8; ++i)
      for (int a = -1; a <= 1; ++a)
        for (int b = -1; b <= 1; ++b)
          world.SetBlock(source + direction*i + u*a + v*b, 8);
    for (int i = 0; i < 8; ++i)
      world.SetBlock(source + direction*i, BLOCK_AIR);
    world.SetBlock(source, 50);
    Expect(UChunkManager::WorldToChunk(source) !=
               UChunkManager::WorldToChunk(source + direction),
           "six-face fixture crosses the intended section boundary");
    const auto check = [&](int emission, int blocker)
    {
      for (int i = 0; i < 8; ++i)
        Expect(BlockAt(world, source + direction*i) ==
                   (blocker >= 0 && i >= blocker ? 0 : std::max(0, emission-i)),
               "six-face corridor exact attenuation/removal field");
    };
    RelightBlocksAroundEdit(world, registry, {source});
    check(14, -1);
    const auto barrier = source + direction*3;
    world.SetBlock(barrier, 8);
    RelightBlocksAroundEdit(world, registry, {barrier});
    check(14, 3);
    world.SetBlock(barrier, BLOCK_AIR);
    RelightBlocksAroundEdit(world, registry, {barrier});
    check(14, -1);
    const auto material = source + direction*2;
    for (const BlockId id : {BlockId(9), BlockId(51)})
    {
      world.SetBlock(material, id);
      RelightBlocksAroundEdit(world, registry, {material});
      check(14, -1); // water/cross transmit blocklight with normal unit decay
    }
    torch.Lighting.Emission = 6;
    install_catalog();
    RelightBlocksAroundEdit(world, registry, {source});
    check(6, -1);
    world.SetBlock(source, BLOCK_AIR);
    RelightBlocksAroundEdit(world, registry, {source});
    check(0, -1);
  }
}

static void TestSyncContract(const std::string &mode)
{
  using namespace cutum;
  auto registry = MakeRegistry();
  UBlockWorld world;
  world.GetChunkManager().EnsureChunk({0, -3, 0});
  auto *target = world.GetChunkManager().GetChunk({0, -3, 0});
  if (mode == "--unknown-boundary")
  {
    std::vector<glm::ivec3> changed;
    ApplyEnterOpenSkyBoundary(world, *registry, 0, 0, -48, -33, &changed);
    Expect(target->GetSkyLightLocal({15, 8, 8}) == 0,
           "unknown unloaded border cannot inject maximum daytime sky");
    return;
  }
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  if (mode == "--sparse-sky")
  {
    // Read-only proven-air sections between two writable sections still carry
    // incoming direct sky. A noncontiguous write set must not create a roof.
    world.GetChunkManager().EnsureChunk({0, 19, 0});
    RelightJobSpec spec;
    spec.min_world_y = -64;
    spec.max_world_y = 319;
    const auto result = UChunkRelightSnapshot::CaptureSections(
                            world, spec, {{0, -3, 0}, {0, 19, 0}})
                            .Compute(*registry);
    const auto it = std::find_if(result.chunks.begin(), result.chunks.end(),
                                 [](const auto &c)
                                 { return c.coord == glm::ivec3(0, -3, 0); });
    Expect(it != result.chunks.end() &&
               UnpackSky(it->light_packed[UChunk::LocalIndex({8, 8, 8})]) == 15,
           "known empty vertical gaps carry direct sky between sparse write "
           "sections");
    return;
  }
  if (mode == "--sync-parity")
  {
    world.SetBlock({16, -40, 8}, 50);
    world.SetBlock({6, -39, 8}, 8);
    auto *neighbor = world.GetChunkManager().GetChunk({1, -3, 0});
    neighbor->SetLightLocal({0, 8, 8}, 3, 15);
    const auto halo = neighbor->GetLightData();
    for (int mask : {1, 2, 3})
    {
      std::array<uint8_t, CHUNK_VOLUME> poison;
      poison.fill(PackLight(2, 7));
      target->ReplaceLightData(poison);
      RelightJobSpec spec;
      spec.min_world_y = -64;
      spec.max_world_y = 319;
      spec.include_skylight = (mask & 1) != 0;
      spec.include_block_light = (mask & 2) != 0;
      auto snapshot =
          UChunkRelightSnapshot::CaptureSections(world, spec, {{0, -3, 0}});
      auto result = snapshot.Compute(*registry);
      Expect(result.chunks.size() == 1 && result.chunks[0].padded_light,
             "padded light for each channel combination");
      for (int z = -2; z < 18; ++z)
        for (int y = -2; y < 18; ++y)
          for (int x = -2; x < 18; ++x)
          {
            const glm::ivec3 p(x, -48 + y, z);
            const auto expected = PackLight(snapshot.GetSkyLight(p), snapshot.GetBlockLight(p));
            Expect(result.chunks[0].padded_light->cells[SectionLightVolume::Index(x, y, z)] == expected,
                   "padded row agrees with scalar lookup across section boundaries");
          }
      Expect(result.chunks.size() == 1 && result.inputs_complete,
             "explicit capture writes one complete section");
      RelightChunk(world, *registry, {0, -3, 0}, spec.include_block_light,
                   spec.include_skylight);
      for (int i = 0; i < CHUNK_VOLUME; ++i)
      {
        const auto expected = PackLight(
            spec.include_skylight ? UnpackSky(result.chunks[0].light_packed[i])
                                  : 2,
            spec.include_block_light
                ? UnpackBlock(result.chunks[0].light_packed[i])
                : 7);
        Expect(target->GetLightData()[i] == expected,
               "sync and async solver agree for every cell and preserve "
               "uncomputed channel");
      }
      Expect(halo == neighbor->GetLightData(),
             "domain solve preserves neighboring live fields");
    }
    return;
  }
  if (mode == "--edit-contract")
  {
    world.SetBlock({15, -40, 8}, 50);
    world.GetChunkManager().EnsureChunk({1, -3, 0});
    RelightBlocksAroundAll(world, *registry, {{15, -40, 8}},
                           world.GetVerticalProfile().MaxY);
    Expect(BlockAt(world, {15, -40, 8}) == 14,
           "full relight includes sections below zero");
    RelightBlocksAroundEdit(world, *registry, {{15, -40, 8}});
    Expect(BlockAt(world, {16, -40, 8}) == 13,
           "edit lights neighboring section across negative-Y seam");
    world.SetBlock({15, -40, 8}, BLOCK_AIR);
    RelightBlocksAroundEdit(world, *registry, {{15, -40, 8}});
    Expect(BlockAt(world, {16, -40, 8}) == 0,
           "source removal clears old neighboring emission");
    for (int x = -16; x < 32; ++x)
      for (int z = -16; z < 32; ++z)
        world.SetBlock({x, 304, z}, 8);
    RelightBlocksAroundEdit(world, *registry, {{8, 304, 8}});
    Expect(SkyAt(world, {8, -40, 8}) == 0,
           "high roof edit darkens deep loaded section");
    world.SetBlock({8, 304, 8}, BLOCK_AIR);
    std::vector<glm::ivec3> edits(256, {8, -40, 8});
    edits.push_back({8, 304, 8});
    RelightBlocksAroundEdit(world, *registry, edits);
    Expect(SkyAt(world, {8, -40, 8}) == 15,
           "opening high shaft relights deep section across proven empty gaps");
    const auto revision = target->GetLightFieldRevision();
    RelightBlocksAroundEdit(world, *registry, {{8, 304, 8}});
    Expect(revision == target->GetLightFieldRevision(),
           "no-op edit calculation keeps stable light identity");

    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; x += 2)
        world.SetBlock({x, -40, z}, 50);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto snapshot =
        UChunkRelightSnapshot::CaptureSections(world, spec, {{0, -3, 0}})
            .Compute(*registry);
    Expect(snapshot.inputs_complete && snapshot.chunks.size() == 1,
           "dense edit scratch is computed with the complete signed halo");
    const auto &cells = snapshot.chunks.front().light_packed;
    Expect(UnpackBlock(cells[UChunk::LocalIndex({8, 8, 8})]) == 14 &&
               UnpackBlock(cells[UChunk::LocalIndex({9, 8, 8})]) == 13,
           "compact flood keeps dense emission and adjacent propagation");
    constexpr uint64_t max_cells = 27 * CHUNK_VOLUME;
    for (const auto *work : {&snapshot.sky_flood_work, &snapshot.block_flood_work})
    {
      Expect(work->peak_pending_nodes > 0 && work->peak_pending_nodes <= 2 * max_cells &&
                 work->popped_nodes - work->queued_seeds <= max_cells,
             "each channel schedules at most one seed and one upgrade per voxel");
      Expect(work->peak_queue_requested_bytes >= work->peak_pending_nodes * sizeof(size_t),
             "queue peak includes every pending packed index");
      std::cout << "edit_flood queued_seeds=" << work->queued_seeds
                << " popped=" << work->popped_nodes
                << " peak_pending=" << work->peak_pending_nodes
                << " queue_peak_bytes=" << work->peak_queue_requested_bytes << '\n';
    }
    return;
  }
  if (mode == "--sync-noop")
  {
    world.SetBlock({8, -40, 8}, 50);
    RelightChunk(world, *registry, {0, -3, 0});
    const auto before = target->GetLightData();
    const auto revision = target->GetLightFieldRevision();
    RelightChunk(world, *registry, {0, -3, 0});
    Expect(before == target->GetLightData(),
           "unchanged sync inputs produce identical light bytes");
    Expect(revision == target->GetLightFieldRevision(),
           "no-op sync calculation preserves light field identity");
    return;
  }
  world.SetBlock({16, -40, 8}, 50);
  auto *neighbor = world.GetChunkManager().GetChunk({1, -3, 0});
  if (mode == "--sync-neighbor")
    neighbor->SetLightLocal({0, 8, 8}, 0, 14);
  const auto halo_before = neighbor->GetLightData();
  const auto halo_revision = neighbor->GetLightFieldRevision();
  RelightChunk(world, *registry, {0, -3, 0}, true, false);
  if (mode == "--sync-neighbor")
    Expect(target->GetBlockLightLocal({15, 8, 8}) == 13,
           "sync calculation derives source geometry even with already lit "
           "neighboring field");
  else
    Expect(
        halo_before == neighbor->GetLightData() &&
            halo_revision == neighbor->GetLightFieldRevision(),
        "single-section sync calculation never mutates read-only halo light");
}

static void TestMixedLightEditReuse()
{
  using namespace cutum;
  auto registry = MakeRegistry();
  const auto catalog = registry->GetDefinitionsCatalogSnapshot();
  UBlockWorld world;
  world.SetVerticalProfile(WorldVerticalProfile(-48, -17, -40));
  world.SetLightingConfigurationIdentity(1);
  world.SetFluidDefinitions(registry->GetDefinitions());
  world.SetKnownAirColumnFloorQuery(
      [](glm::ivec3) { return std::optional<int>(-3); },
      [] { return UBlockWorld::KnownAirEvidenceVersion{}; });
  const glm::ivec3 left(-1, -3, 0), right(1, -3, 0);
  const glm::ivec3 emitter(16, -40, 8);
  world.SetBlock({-1, -40, 8}, 9);
  world.SetBlock(emitter, 8);
  RelightChunk(world, *registry, left, true, true);
  RelightChunk(world, *registry, right, true, true);
  const auto sky = world.GetRecordedLightInputContext(left, LightDomain::Sky);
  const auto block = world.GetRecordedLightInputContext(left, LightDomain::Block);
  for (const BlockId id : {50, 8})
  {
    world.SetBlock(emitter, id);
    Expect(world.HasCompleteLightSamplingCalculation(left, catalog) &&
               !world.HasCompleteLightSamplingCalculation(right, catalog),
           "mixed edit requires one current and one stale section");
    RelightJobSpec spec;
    spec.min_world_y = -48;
    spec.max_world_y = -17;
    const auto full = UChunkRelightSnapshot::CaptureSections(world, spec, {left, right})
                          .Compute(*registry);
    RelightBlocksAroundEdit(world, *registry, {{15, -40, 8}, emitter});
    Expect(full.chunks.size() == 2 && full.inputs_complete, "full reference covers both sections");
    for (const auto &data : full.chunks)
    {
      const auto light = world.GetCurrentLightSamplingVolume(data.coord);
      Expect(light && data.padded_light && light->cells == data.padded_light->cells,
             "mixed edit matches full padded reference for placement and removal");
    }
    Expect(sky && block && sky == world.GetRecordedLightInputContext(left, LightDomain::Sky) &&
               block == world.GetRecordedLightInputContext(left, LightDomain::Block),
           "mixed edit retains both independent current proofs");
  }
}

static void TestFluidLightInputIdentity()
{
  TestMixedLightEditReuse();
  using namespace cutum;
  auto registry = MakeRegistry();
  const auto catalog = registry->GetDefinitionsCatalogSnapshot();
  const glm::ivec3 cell(-1, -38, 8), section(-1, -3, 0);
  const WorldVerticalProfile profile(-48, -17, -40);
  const auto populate = [&](UBlockWorld &world, uint8_t level)
  {
    world.SetVerticalProfile(profile);
    world.SetLightingConfigurationIdentity(1);
    world.SetFluidDefinitions(registry->GetDefinitions());
    world.SetKnownAirColumnFloorQuery(
        [](glm::ivec3) { return std::optional<int>(-3); },
        [] { return UBlockWorld::KnownAirEvidenceVersion{}; });
    world.SetBlock(cell, 9);
    world.SetFluidState(cell, FluidCellState::Flowing(level).WithKind(FluidKind::Water));
  };
  UBlockWorld world;
  populate(world, 4);
  RelightBlocksAroundEdit(world, *registry, {cell});
  const auto light = world.GetCurrentLightSamplingVolume(section);
  const auto proof = world.GetRecordedLightInputContext(section, LightDomain::Sky);
  const auto receipt = CaptureSectionLight(world, section, catalog);
  const auto geometry = world.CaptureGeometryRenderInputs(section, catalog);
  Expect(light && proof && receipt && geometry.valid, "initial signed water cell is certified");
  RelightJobSpec spec;
  spec.min_world_y = profile.MinY;
  spec.max_world_y = profile.MaxY;
  const auto pending = UChunkRelightSnapshot::CaptureSections(world, spec, {section}).Compute(*registry);
  const auto light_clock = world.GetChunkManager().GetGeometryInputRevision();
  const auto full_clock = world.GetChunkManager().GetInputRevision();
  world.SetFluidState(cell, FluidCellState::Flowing(1).WithKind(FluidKind::Water));
  Expect(world.GetChunkManager().GetGeometryInputRevision() == light_clock &&
             world.GetChunkManager().GetInputRevision() != full_clock &&
             !geometry.Matches(world.CaptureGeometryRenderInputs(section, catalog)),
         "fluid changes advance full wet mesh identity while preserving block input");
  Expect(ValidateRelightInputs(pending, world, catalog, true) == RelightInputValidation::Current,
         "a pending block-input result stays current after a fluid-only mutation");
  const auto stats = world.GetLightInputValidationStats();
  RelightBlocksAroundEdit(world, *registry, {cell});
  Expect(world.GetRecordedLightInputContext(section, LightDomain::Sky) == proof &&
             world.GetCurrentLightSamplingVolume(section) == light &&
             world.GetLightInputValidationStats().memo_hits > stats.memo_hits &&
             world.GetLightInputValidationStats().epoch_resets == stats.epoch_resets,
         "fluid-only edits reuse the proof, transport volume and cached validation");
  FluidEditLightBatch batch;
  batch.Add(cell, light_clock != world.GetChunkManager().GetGeometryInputRevision());
  Expect(batch.CanReuse(world, LightingMode::Full, catalog) &&
             !batch.CanReuse(world, LightingMode::Flat, catalog) &&
             !batch.CanReuse(world, LightingMode::Full, nullptr),
         "only a current physical lighting volume supports level-only reuse");
  auto mixed = batch;
  mixed.Add(cell, true);
  mixed.Add(cell, false);
  Expect(!mixed.CanReuse(world, LightingMode::Full, catalog),
         "a later level update cannot hide a prior geometry change");
  auto missing = batch;
  missing.Add(cell + glm::ivec3(0, 16, 0), false);
  Expect(!missing.CanReuse(world, LightingMode::Full, catalog),
         "every touched section needs a complete padded proof");
  UBlockWorld stale;
  populate(stale, 4);
  RelightBlocksAroundEdit(stale, *registry, {cell});
  stale.SetBlock({0, -38, 8}, 50);
  Expect(!batch.CanReuse(stale, LightingMode::Full, catalog),
         "neighbor change after the fluid tick blocks light reuse");
  const auto refreshed = CaptureSectionLight(world, section, catalog);
  Expect(refreshed && refreshed->checksum == receipt->checksum, "fluid level preserves the disk receipt");

  UBlockWorld restored;
  populate(restored, 2);
  Expect(RestoreSectionLight(restored, *receipt, catalog) == SectionLightRestoreResult::Restored &&
             restored.GetFluidState(cell).Level == 2 &&
             restored.HasCompleteLightSamplingCalculation(section, catalog),
         "a disk receipt restores over a different packed fluid level");
  auto full_content_result =
      UChunkRelightSnapshot::CaptureSections(restored, spec, {section}).Compute(*registry);
  for (auto &stamp : full_content_result.read_set)
    stamp = restored.CaptureInputStamp(stamp.coord, false, true);
  full_content_result.content_certificate.reset();
  Expect(restored.RecordLightCalculation(full_content_result, catalog) == 1 &&
             restored.HasCompleteLightCalculation(section, catalog),
         "a legacy full-content result can be recorded");
  restored.SetFluidState(cell, FluidCellState::Flowing(3).WithKind(FluidKind::Water));
  Expect(!restored.HasCompleteLightCalculation(section, catalog),
         "a full-content reader must still expire after fluid changes");

  world.SetBlock(cell, 8);
  Expect(ValidateRelightInputs(pending, world, catalog, true) == RelightInputValidation::ReadSet &&
             !world.GetCurrentLightSamplingVolume(section),
         "material replacement invalidates pending and installed light");
  world.SetBlock(cell, 9);
  Expect(ValidateRelightInputs(pending, world, catalog, true) == RelightInputValidation::ReadSet,
         "returning to the old block ID does not revive a pending result");
  std::cout << "fluid_light_input_identity: OK\n";
}

static void TestLightVolumeRevisions()
{
  using namespace cutum;
  UBlockWorld world;
  auto &manager = world.GetChunkManager();
  const glm::ivec3 coord(-2, -1, 3);
  manager.EnsureChunk(coord);
  auto &chunk = *manager.GetChunk(coord);
  const auto &field = chunk.GetSectionLightField();
  SectionLightVolume volume;

  // Independent byte-wise reference for both channels, the halo and the
  // save plane. A halo-only change must leave the saved revision alone.
  const auto check = [&](bool sky, bool block, bool preallocated)
  {
    const auto previous = field.GetPaddedData();
    const auto domains = field.GetPaddedDomains();
    auto padded = previous ? *previous : SectionLightVolume{};
    const auto snapshot = padded;
    auto packed = field.GetData();
    const auto sky_revision = field.GetSkyRevision();
    const auto block_revision = field.GetBlockRevision();
    const auto revision = field.GetRevision();
    const auto input = manager.GetInputRevision();
    const auto stored = manager.CaptureTerrainSaveState(coord).light;
    bool sky_changed = sky && !(domains & 1);
    bool block_changed = block && !(domains & 2);
    const auto merge = [&](uint8_t &dst, uint8_t src)
    {
      if (sky && (dst & 15) != (src & 15))
      {
        sky_changed = true;
        dst = (dst & 0xf0) | (src & 15);
      }
      if (block && (dst >> 4) != (src >> 4))
      {
        block_changed = true;
        dst = (dst & 15) | (src & 0xf0);
      }
    };
    for (size_t i = 0; i < padded.cells.size(); ++i)
      merge(padded.cells[i], volume.cells[i]);
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int y = 0; y < CHUNK_SIZE; ++y)
        for (int x = 0; x < CHUNK_SIZE; ++x)
          merge(packed[UChunk::LocalIndex({x, y, z})],
                volume.cells[SectionLightVolume::Index(x, y, z)]);
    const bool saved = packed != field.GetData();
    const bool changed = sky_changed || block_changed;
    auto buffer = preallocated ? std::make_shared<SectionLightVolume>() : nullptr;
    Expect(chunk.ReplaceComputedLightVolume(volume, sky, block, buffer) == changed,
           "light installation reports only changed channels");
    Expect(field.GetData() == packed && field.GetPaddedData() &&
               field.GetPaddedData()->cells == padded.cells &&
               field.GetPaddedDomains() == (domains | (sky ? 1 : 0) | (block ? 2 : 0)),
           "the stored plane and sampling volume match independent channel merges");
    Expect(field.GetRevision() == revision + changed &&
               field.GetSkyRevision() == sky_revision + sky_changed &&
               field.GetBlockRevision() == block_revision + block_changed &&
               manager.GetInputRevision() == input + changed &&
               manager.CaptureTerrainSaveState(coord).light == stored + saved,
           "only affected revisions advance once per installation");
    Expect((!previous || previous->cells == snapshot.cells) &&
               (changed || previous == field.GetPaddedData()) &&
               (!changed || !buffer || field.GetPaddedData() == buffer),
           "old sampling snapshots are immutable and unchanged fields keep their owner");
  };

  check(true, false, false);
  check(false, true, true);
  for (size_t i = 0; i < volume.cells.size(); ++i)
    volume.cells[i] = static_cast<uint8_t>(i * 37 + (i >> 4));
  check(true, true, false);
  check(true, true, true);
  for (int bit = 0; bit < 8; ++bit)
    for (int x = 0; x < CHUNK_SIZE; ++x)
    {
      const auto i = SectionLightVolume::Index(x, CHUNK_SIZE - 1, CHUNK_SIZE - 1);
      const auto halo = volume.cells.size() - 1 - x;
      volume.cells[halo] ^= 1u << bit;
      check(true, true, x % 2 == 0);
      volume.cells[i] ^= 1u << bit;
      check(false, false, false);
      check(bit >= 4, bit < 4, true);
      check(bit < 4, bit >= 4, false);
    }
  chunk.ClearLightLocal({0, 0, 0});
  check(true, true, true);
}

static void TestPaddedLightInterior()
{
  using namespace cutum;
  RelightChunkLightData result;
  Expect(!ComputedLightInteriorMatches(result, true, true),
         "missing sampling volume cannot confirm an interior");
  auto volume = std::make_shared<SectionLightVolume>();
  result.padded_light = volume;
  volume->cells.fill(0xa7); // The halo is outside the interior comparison.
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const auto value = static_cast<uint8_t>(17 * x + 23 * y + 31 * z);
        result.light_packed[UChunk::LocalIndex({x, y, z})] = value;
        volume->cells[SectionLightVolume::Index(x, y, z)] = value;
      }
  Expect(ComputedLightInteriorMatches(result, true, true),
         "packed interior and padded rows share the chunk coordinate order");
  for (auto &value : result.light_packed)
  {
    value ^= 0x01;
    Expect(!ComputedLightInteriorMatches(result, true, true) &&
               !ComputedLightInteriorMatches(result, true, false) &&
               ComputedLightInteriorMatches(result, false, true),
           "every sky nibble must match when selected");
    value ^= 0x81;
    Expect(!ComputedLightInteriorMatches(result, true, true) &&
               ComputedLightInteriorMatches(result, true, false) &&
               !ComputedLightInteriorMatches(result, false, true),
           "every block nibble must match when selected");
    value ^= 0x80;
  }
}

static void TestTallPhysicsSkylight()
{
  using namespace cutum;
  using Transport = RelightComputeResult::Transport;
  auto registry = MakeRegistry();
  UBlockWorld world;
  world.SetVerticalProfile({-64, 319, 63});
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetFluidDefinitions(registry->GetDefinitions());
  RelightJobSpec spec;
  spec.min_world_y = -64;
  spec.max_world_y = 319;
  spec.include_known_air_outputs = true;

  // A 3x3 edit footprint plus its halo spans 80 x 176 x 80 cells.
  // Block direct sun below Y=32, leaving a side-lit opening under a ledge.
  std::vector<glm::ivec3> targets;
  for (int z = -1; z <= 1; ++z)
    for (int x = -1; x <= 1; ++x)
      for (int y = -4; y <= 5; ++y)
        targets.emplace_back(x, y, z);
  for (int z = -32; z < 48; ++z)
    for (int x = -32; x < 48; ++x)
      world.SetBlock({x, 32, z}, 8);
  world.SetBlock({-1, 32, 0}, BLOCK_AIR);
  world.SetBlock({-1, 33, 0}, 8);
  world.SetBlock({-2, 32, 0}, BLOCK_AIR);
  world.SetBlock({-2, 31, 0}, 8);
  world.SetBlock({0, 49, 0}, 9);

  const auto check = [&](bool expect_rows)
  {
    auto snapshot = UChunkRelightSnapshot::CaptureSections(world, spec, targets);
    const auto reference = snapshot.Compute(*registry);
    const auto no_gpu = [](const LightTransportInput &, std::vector<uint8_t> &,
                           GpuLightTransportWork &, std::string &) {
      Expect(false, "a tall physics volume must not extend GPU admission");
      return false;
    };
    flight_timing::Scope timing(true);
    const auto manual = snapshot.Compute(*registry, no_gpu);
    Expect(manual.transport == Transport::CpuFallback &&
               manual.transport_fallback_reason == "snapshot_dense_domain_over_budget",
           "manual relight retains the full-volume limit");
    {
      ScopedPhysicsLight physics;
      const auto actual = snapshot.Compute(*registry, no_gpu);
      Expect(reference.inputs_complete && actual.inputs_complete &&
                 actual.chunks.size() == targets.size() && reference.chunks.size() == targets.size() &&
                 ValidateRelightInputs(actual, world, registry->GetDefinitionsCatalogSnapshot(), true) ==
                     RelightInputValidation::Current,
             "the full set of outputs and input stamps survives trimming");
      bool side_lit = false;
      for (size_t i = 0; i < reference.chunks.size(); ++i)
      {
        const auto &a = reference.chunks[i], &b = actual.chunks[i];
        Expect(a.coord == b.coord && a.light_packed == b.light_packed &&
                   a.padded_light->cells == b.padded_light->cells,
               "tall physics relight matches the sparse solver including padding");
        if (a.coord == glm::ivec3(-1, 1, 0))
          side_lit = (b.light_packed[UChunk::LocalIndex({15, 14, 0})] & 15) > 0;
      }
      Expect(side_lit, "the first dark section receives light from the adjacent opening");
      Expect(timing.phases.physics_light_over_budget == 1 &&
                 timing.phases.sky_rows_trimmed == size_t(expect_rows) &&
                 timing.phases.sky_rows == size_t(expect_rows),
             "flight timing counts only the physics attempt and successful row solves");
      Expect(actual.transport == (expect_rows ? Transport::Cpu : Transport::CpuFallback),
             "only a bounded sky-only physics band may use dense rows");
    }
    {
      flight_timing::Scope edit_timing(true);
      ScopedEditFastLight edit_scope;
      const auto edit_actual = snapshot.Compute(*registry, no_gpu);
      Expect(edit_actual.transport ==
                     (expect_rows ? Transport::Cpu : Transport::CpuFallback) &&
                 edit_timing.phases.physics_light_over_budget == 0 &&
                 edit_timing.phases.sky_rows_trimmed == size_t(expect_rows) &&
                 edit_actual.chunks.size() == reference.chunks.size(),
             "sync edit fast light trims tall sky volumes without skewing physics counters");
      for (size_t i = 0; i < reference.chunks.size(); ++i)
      {
        const auto &a = reference.chunks[i], &b = edit_actual.chunks[i];
        Expect(a.coord == b.coord && a.light_packed == b.light_packed &&
                   a.padded_light->cells == b.padded_light->cells,
               "tall sync edit relight matches the sparse solver including padding");
      }
    }
  };
  world.SetBlock({0, 55, 0}, 50);
  check(false); // emitter in a narrow light band
  world.SetBlock({0, 55, 0}, BLOCK_AIR);
  world.SetBlock({3, 32, 0}, BLOCK_AIR);
  check(false); // open shaft keeps the entire height active
  world.SetBlock({3, 32, 0}, 8);
  check(true);
}

static void TestSynchronousRelightMemory()
{
  using namespace cutum;
#ifdef _WIN32
  _putenv_s("CUBATARIUM_RELIGHT_STORAGE_DIAGNOSTICS", "1");
  _putenv_s("CUBATARIUM_RELIGHT_AUDIT", "0");
#else
  setenv("CUBATARIUM_RELIGHT_STORAGE_DIAGNOSTICS", "1", 1);
  setenv("CUBATARIUM_RELIGHT_AUDIT", "0", 1);
#endif
  (void)IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT");
  auto registry = MakeRegistry();
  const glm::ivec3 source(-1, -38, 8), receiver(0, -38, 8);
  std::vector<glm::ivec3> positions(64, source);
  positions.emplace_back(-1, 0, 8);
  size_t retained = 0;
  RetainedRelightStorage storage;
  {
    UBlockWorld world;
    world.SetVerticalProfile({-48, 15, -32});
    world.SetFluidDefinitions(registry->GetDefinitions());
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int cx = -2; cx <= 0; ++cx)
      for (int cy = -3; cy <= 0; ++cy)
        for (int cz = -1; cz <= 1; ++cz)
          world.SetBlock({cx * CHUNK_SIZE + 6, cy * CHUNK_SIZE + 2, cz * CHUNK_SIZE + 6}, 8);
    world.SetBlock(source, 50);
    const auto before = world.InspectRetainedRelightStorage();
    if (StlSourceStorage::SupportedProfile())
    {
      const std::vector<glm::ivec3> targets{{0, -3, 0}};
      RelightJobSpec spec;
      spec.min_world_y = -48;
      spec.max_world_y = 15;
      size_t capture_bytes = 0, result_bytes = 0;
      {
        observation::Scope measure;
        auto snapshot = UChunkRelightSnapshot::CaptureSections(world, spec, targets);
        const auto captured = snapshot.InspectBackingStorage();
        capture_bytes = observation::Snapshot().live;
        Expect(captured.supported && captured.requested == capture_bytes &&
                   snapshot.GetCapturedFullChunks() > 0 && snapshot.GetCapturedSkyContextChunks() > 0,
               "snapshot model matches ordinary requests for both geometry maps, stamps and light");
        const auto result = snapshot.Compute(*registry);
        result_bytes = observation::Snapshot().live - capture_bytes;
        StlSourceStorage backing;
        result.AddBackingStorage(backing);
        Expect(result.content_certificate && result.chunks.size() == 1 &&
                   result.chunks.front().padded_light,
               "result contains padded output and its content certificate");
        backing.SharedObject<SectionLightVolume>();
        result.content_certificate->AddStorage(backing);
        Expect(backing.bytes.supported && backing.bytes.requested == result_bytes,
               "result model matches ordinary requests with output and certificate");
      }
      Expect(observation::Snapshot().live == 0, "direct capture and result retire completely");
      std::cout << "sync_relight_backing capture=" << capture_bytes << " result=" << result_bytes << '\n';
    }
    {
      observation::Scope measure;
      RelightBlocksAroundEdit(world, *registry, positions);
      retained = observation::Snapshot().live;
      Expect(RelightHeapSampleCount == 5 && retained > 0 && BlockAt(world, receiver) == 13,
             "measured synchronous edit publishes light in its signed neighboring section");
      const auto context = world.GetRecordedLightInputContext({0, -3, 0}, LightDomain::Block);
      Expect(bool(context), "synchronous edit retains validated installed input");
      RelightBlocksAroundEdit(world, *registry, positions);
      Expect(RelightHeapSampleCount == 7 &&
                 world.GetRecordedLightInputContext({0, -3, 0}, LightDomain::Block) == context &&
                 observation::Snapshot().live == retained,
             "reuse keeps the retained context and retires validation scratch");
    }
    storage = world.InspectRetainedRelightStorage();
    if (StlSourceStorage::SupportedProfile())
    {
      Expect(before.owned.supported && storage.owned.supported &&
                 storage.owned.requested - before.owned.requested == retained &&
                 storage.fields == 36 && storage.padded_volumes == 36 &&
                 storage.contexts == 1 && storage.certificates == 1 && storage.proof_slots == 72,
             "retained model counts one shared context and certificate across both domains");
      auto &manager = world.GetChunkManager();
      manager.RemoveChunk({0, -3, 0});
      const auto retired = world.InspectRetainedRelightStorage();
      const auto field_bytes = storage.field_bytes - retired.field_bytes;
      const auto padded_bytes = storage.padded_bytes - retired.padded_bytes;
      Expect(retired.owned.supported && manager.GetFreeListSize() == 1 &&
                 retired.fields == 35 && retired.padded_volumes == 35 &&
                 retired.proof_slots == 70 && retired.contexts == 1 && retired.certificates == 1 &&
                 field_bytes > 0 && padded_bytes == retained - observation::Snapshot().live,
             "recycling releases padded bytes while the other sections retain the shared context");
      std::cout << "sync_relight_recycle fields=" << retired.fields
                << " pooled=" << manager.GetFreeListSize()
                << " field_released=" << field_bytes << " padded_released=" << padded_bytes << '\n';
    }
  }
  const auto &selected = RelightHeapSamples[0];
  const auto &captured = RelightHeapSamples[1];
  const auto &computed = RelightHeapSamples[2];
  const auto &freed = RelightHeapSamples[3];
  const auto &installed = RelightHeapSamples[4];
  Expect(selected.phase == "selected" && captured.phase == "captured" &&
             computed.phase == "computed" && freed.phase == "snapshot freed" &&
             installed.phase == "installed" && RelightHeapSamples[5].phase == "selected" &&
             RelightHeapSamples[6].phase == "reused",
         "synchronous observation covers selection, capture, computation, retirement and publication");
  Expect(selected.live < selected.peak && captured.live > selected.live &&
             computed.live - freed.live == captured.live - selected.live,
         "selector and snapshot backing retire at the expected phase boundaries");
  Expect(installed.peak < computed.live && observation::Snapshot().live == 0,
         "result install and final teardown release the measured owners");
  constexpr std::array<const char *, 7> names{
      "selected", "captured", "computed", "snapshot_freed", "installed", "reuse_select", "reuse_validate"};
  for (size_t index = 0; index < names.size(); ++index)
    std::cout << "sync_relight_memory phase=" << names[index] << " live=" << RelightHeapSamples[index].live
              << " peak=" << RelightHeapSamples[index].peak << '\n';
  std::cout << "sync_relight_memory retained=" << retained << " after_world_retirement=0\n";
  std::cout << "sync_relight_retained fields=" << storage.fields << " padded=" << storage.padded_volumes
            << " proof_slots=" << storage.proof_slots << " contexts=" << storage.contexts
            << " certificates=" << storage.certificates << " bytes=" << storage.owned.requested << '\n';

  RelightHeapSampleCount = 0;
  size_t frontier_peak = 0, frontier_outputs = 0;
  {
    UBlockWorld world;
    world.SetVerticalProfile({-48, -17, -32});
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int cx = -2; cx <= 2; ++cx)
      world.SetBlock({cx * CHUNK_SIZE + 8, -47, 8}, 8);
    observation::Scope measure;
    const auto outcome = RelightBlocksAroundAllEx(world, *registry, {source},
        -48, -17, true, kRelightFrontierIterationsEdit);
    frontier_outputs = outcome.relit_chunks.size();
    frontier_peak = observation::Snapshot().peak;
    size_t computed_rounds = 0;
    for (size_t n = 0; n < RelightHeapSampleCount; ++n)
    {
      const auto &sample = RelightHeapSamples[n];
      frontier_peak = std::max(frontier_peak, sample.peak);
      if (sample.phase == "computed")
      {
        ++computed_rounds;
        Expect(n + 1 < RelightHeapSampleCount && RelightHeapSamples[n + 1].phase == "snapshot freed" &&
                   RelightHeapSamples[n + 1].live < sample.live,
               "each frontier round releases its snapshot before publication");
      }
    }
    Expect(frontier_outputs == 5 && computed_rounds >= 2,
           "bounded frontier extends the actual selected write set");
  }
  Expect(observation::Snapshot().live == 0, "frontier scratch and retained fields retire");
  std::cout << "sync_relight_frontier outputs=" << frontier_outputs << " peak=" << frontier_peak
            << " after_world_retirement=0\n";
}

static void TestPersistedSectionLight()
{
  using namespace cutum;
  auto registry = MakeRegistry();
  const auto catalog = registry->GetDefinitionsCatalogSnapshot();
  const glm::ivec3 root(-2, -3, 1);
  static_assert(!std::is_default_constructible_v<RelightContentCertificate>);
  UBlockWorld unknown;
  unknown.GetChunkManager().EnsureChunk(root);
  RelightJobSpec unknown_spec;
  unknown_spec.min_world_y = -64;
  unknown_spec.max_world_y = 319;
  const auto transient =
      UChunkRelightSnapshot::CaptureSections(unknown, unknown_spec, {root})
          .Compute(*registry);
  Expect(!transient.inputs_complete && !transient.content_certificate,
         "unknown snapshot cannot mint frozen content evidence");
  const glm::ivec3 source = root * CHUNK_SIZE + glm::ivec3(16, 8, 8);
  const glm::ivec3 roof =
      root * CHUNK_SIZE + glm::ivec3(8, 0, 8) + glm::ivec3(0, 352, 0);
  const auto populate = [&](UBlockWorld &world, bool resident)
  {
    world.SetLightingConfigurationIdentity(1);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock(source, 50);
    world.SetBlock(roof, 8);
    if (resident)
      world.GetChunkManager().EnsureChunk(root);
  };
  for (const bool resident : {false, true})
  {
    UBlockWorld original;
    populate(original, resident);
    Expect(!CaptureSectionLight(original, root, catalog),
           "raw or missing light cannot produce a persisted receipt");
    RelightJobSpec spec;
    spec.min_world_y = -64;
    spec.max_world_y = 319;
    spec.include_known_air_outputs = true;
    const auto computed =
        UChunkRelightSnapshot::CaptureSections(original, spec, {root})
            .Compute(*registry);
    Expect(computed.inputs_complete && computed.chunks.size() == 1,
           "persisted fixture has a complete actual sky/block calculation");
    original.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *computed.chunks[0].padded_light, true, true);
    Expect(original.RecordLightCalculation(computed, catalog) == 1,
           "persisted fixture records the installed calculation");
    const auto receipt = CaptureSectionLight(original, root, catalog);
    Expect(
        receipt &&
            UnpackBlock(
                receipt->volume.cells[SectionLightVolume::Index(15, 8, 8)]) ==
                13,
        "persisted receipt retains nonzero transport across the section "
        "border");
    const auto refreshed_catalog =
        std::make_shared<const BlockDefinitionCatalog>(*catalog);
    const auto after_refresh =
        CaptureSectionLight(original, root, refreshed_catalog);
    Expect(after_refresh &&
               after_refresh->volume.cells == receipt->volume.cells &&
               after_refresh->signature == receipt->signature &&
               !original.HasCompleteLightSamplingCalculation(root,
                                                             refreshed_catalog),
           "equivalent catalog refresh exports proven content without granting "
           "runtime pointer compatibility");
    auto changed_export_catalog =
        std::make_shared<BlockDefinitionCatalog>(*catalog);
    changed_export_catalog->ById.at(50).Lighting.Emission = 12;
    Expect(!CaptureSectionLight(original, root, changed_export_catalog),
           "changed emission cannot export an old catalog calculation");
    changed_export_catalog = std::make_shared<BlockDefinitionCatalog>(*catalog);
    changed_export_catalog->ById.at(8).Physics.Movement.Occupancy = 0;
    Expect(!CaptureSectionLight(original, root, changed_export_catalog),
           "changed transmission cannot export an old catalog calculation");
    const auto encoded = EncodeSectionLight(*receipt);
    const auto decoded =
        DecodeSectionLight(nlohmann::json::parse(encoded.dump()));
    Expect(decoded &&
               decoded->volume.cells == computed.chunks[0].padded_light->cells,
           "all 8000 padded cells round-trip without runtime identities");
    UBlockWorld reloaded;
    populate(reloaded, resident);
    const auto cloned_catalog =
        std::make_shared<const BlockDefinitionCatalog>(*catalog);
    Expect(cloned_catalog != catalog &&
               RestoreSectionLight(reloaded, *decoded, cloned_catalog) ==
                   SectionLightRestoreResult::Restored &&
               reloaded.HasCompleteLightSamplingCalculation(root,
                                                            cloned_catalog) &&
               reloaded.GetChunkManager()
                       .GetSectionLightField(root)
                       ->GetPaddedData()
                       ->cells == receipt->volume.cells &&
               bool(reloaded.GetChunkManager().GetChunk(root)) == resident,
           "reload restores calculated padded light with fresh "
           "catalog/field/geometry identities including AIR");
    Expect(reloaded.GetChunkManager()
                   .GetSectionLightField(root)
                   ->GetIncarnation() != original.GetChunkManager()
                                             .GetSectionLightField(root)
                                             ->GetIncarnation(),
           "disk receipts never preserve runtime field incarnation");
    reloaded.SetBlock(source, BLOCK_AIR);
    Expect(
        !reloaded.HasCompleteLightSamplingCalculation(root, cloned_catalog) &&
            RestoreSectionLight(reloaded, *decoded, cloned_catalog) ==
                SectionLightRestoreResult::Rejected,
        "changed neighbor content rejects saved light even with matching "
        "global signature");
    const auto historical = CaptureSectionLight(reloaded, root, cloned_catalog);
    Expect(
        historical && historical->checksum == receipt->checksum &&
            !reloaded.HasCompleteLightSamplingCalculation(root, cloned_catalog),
        "stale geometry exports only the original frozen artifact without "
        "runtime readiness");
    SectionLightRestoreDiagnostic diagnostic;
    UBlockWorld changed_roof;
    populate(changed_roof, resident);
    changed_roof.SetBlock(roof, BLOCK_AIR);
    Expect(RestoreSectionLight(changed_roof, *decoded, catalog, &diagnostic) ==
                   SectionLightRestoreResult::Rejected &&
               diagnostic.reason ==
                   SectionLightRestoreFailure::ContentMismatch &&
               diagnostic.has_input && diagnostic.current_known &&
               diagnostic.expected != diagnostic.current &&
               diagnostic.input_coord == UChunkManager::WorldToChunk(roof) &&
               (!changed_roof.GetChunkManager().GetSectionLightField(root) ||
                !changed_roof.GetChunkManager()
                     .GetSectionLightField(root)
                     ->GetPaddedData()),
           "far upper sky context is validated before installing any field");
    UBlockWorld unavailable;
    unavailable.SetLightingConfigurationIdentity(1);
    Expect(RestoreSectionLight(unavailable, *decoded, catalog, &diagnostic) ==
                   SectionLightRestoreResult::InputsUnavailable &&
               diagnostic.reason == SectionLightRestoreFailure::UnknownInput &&
               diagnostic.has_input && !diagnostic.current_known &&
               !unavailable.GetChunkManager().GetSectionLightField(root),
           "unloaded unknown dependencies defer restore without allocating a "
           "field");
    populate(unavailable, resident);
    Expect(
        RestoreSectionLight(unavailable, *decoded, catalog, &diagnostic) ==
                SectionLightRestoreResult::Restored &&
            diagnostic.reason == SectionLightRestoreFailure::None &&
            !diagnostic.has_input,
        "late known dependencies allow the original disk receipt to restore");
    UBlockWorld incompatible;
    populate(incompatible, resident);
    auto profile = incompatible.GetVerticalProfile();
    ++profile.SeaLevelY;
    incompatible.SetVerticalProfile(profile);
    Expect(RestoreSectionLight(incompatible, *decoded, catalog, &diagnostic) ==
                   SectionLightRestoreResult::Rejected &&
               diagnostic.reason == SectionLightRestoreFailure::Profile,
           "all vertical profile fields participate in disk compatibility");
    incompatible.SetVerticalProfile(original.GetVerticalProfile());
    incompatible.SetLightingConfigurationIdentity(0);
    Expect(RestoreSectionLight(incompatible, *decoded, catalog, &diagnostic) ==
                   SectionLightRestoreResult::Rejected &&
               diagnostic.reason == SectionLightRestoreFailure::Configuration,
           "lighting configuration changes reject persisted completion");
    incompatible.SetLightingConfigurationIdentity(1);
    auto changed_catalog = std::make_shared<BlockDefinitionCatalog>(*catalog);
    changed_catalog->ById.at(50).Lighting.Emission = 12;
    Expect(RestoreSectionLight(incompatible, *decoded, changed_catalog,
                               &diagnostic) ==
                   SectionLightRestoreResult::Rejected &&
               diagnostic.reason == SectionLightRestoreFailure::Materials,
           "optical material changes reject persisted completion");
    auto damaged = *decoded;
    damaged.volume.cells[0] ^= 1;
    Expect(RestoreSectionLight(incompatible, damaged, catalog, &diagnostic) ==
                   SectionLightRestoreResult::Rejected &&
               diagnostic.reason == SectionLightRestoreFailure::Checksum &&
               !DecodeSectionLight(EncodeSectionLight(damaged)),
           "corrupted padded bytes fail both disk and typed restore checksums");
    damaged = *decoded;
    damaged.inputs.erase(damaged.inputs.begin());
    damaged.checksum = persisted_light_detail::Checksum(damaged);
    Expect(
        !DecodeSectionLight(EncodeSectionLight(damaged)) &&
            RestoreSectionLight(incompatible, damaged, catalog, &diagnostic) ==
                SectionLightRestoreResult::Rejected &&
            diagnostic.reason == SectionLightRestoreFailure::Footprint,
        "missing sky/halo dependency fails even with a recomputed payload "
        "checksum");
    auto malformed = encoded;
    malformed["coord"][0] = uint64_t{1} << 40;
    Expect(!DecodeSectionLight(malformed),
           "persisted coordinates cannot narrow");
    malformed = encoded;
    malformed["format_version"] = true;
    Expect(!DecodeSectionLight(malformed),
           "boolean schema version cannot grant disk authority");
    malformed = encoded;
    malformed["inputs"].push_back(malformed["inputs"][0]);
    Expect(!DecodeSectionLight(malformed),
           "duplicate dependency coordinates fail closed");
    malformed = encoded;
    malformed.erase("padded_light");
    Expect(!DecodeSectionLight(malformed),
           "legacy interior bytes are not a padded-field certificate");
    original.SetBlock(source, BLOCK_AIR);
    const auto before_eviction =
        CaptureSectionLight(original, root, refreshed_catalog);
    Expect(before_eviction && before_eviction->checksum == receipt->checksum &&
               RestoreSectionLight(original, *before_eviction,
                                   refreshed_catalog) ==
                   SectionLightRestoreResult::Rejected,
           "export preserves original input contents and reload rejects "
           "changed geometry");
    original.GetChunkManager().RemoveChunk(UChunkManager::WorldToChunk(source));
    original.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return false; });
    const auto after_eviction =
        CaptureSectionLight(original, root, refreshed_catalog);
    Expect(
        after_eviction && after_eviction->checksum == receipt->checksum &&
            !original.HasCompleteLightSamplingCalculation(root,
                                                          refreshed_catalog) &&
            RestoreSectionLight(original, *after_eviction, refreshed_catalog) ==
                SectionLightRestoreResult::InputsUnavailable,
        "retired unknown inputs cannot erase frozen certificate or grant "
        "current readiness");
    original.SetBlock(source, 50);
    original.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const auto restored =
        RestoreSectionLight(original, *after_eviction, refreshed_catalog);
    const auto reexported =
        CaptureSectionLight(original, root, refreshed_catalog);
    Expect(restored == SectionLightRestoreResult::Restored &&
               original.HasCompleteLightSamplingCalculation(
                   root, refreshed_catalog) &&
               reexported && reexported->checksum == receipt->checksum,
           "unchanged reloaded contents restore fresh stamps and retain "
           "reexportable evidence");
    auto raw_bytes =
        original.GetChunkManager().GetSectionLightField(root)->GetData();
    raw_bytes[0] ^= 1;
    original.GetChunkManager().ReplaceSectionLightData(root, raw_bytes);
    Expect(!CaptureSectionLight(original, root, refreshed_catalog),
           "raw field mutation invalidates frozen output evidence");
    auto raw_result =
        UChunkRelightSnapshot::CaptureSections(original, spec, {root})
            .Compute(*registry);
    raw_result.content_certificate.reset();
    original.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *raw_result.chunks[0].padded_light, true, true);
    Expect(
        original.RecordLightCalculation(raw_result, catalog) == 1 &&
            original.HasCompleteLightSamplingCalculation(root, catalog) &&
            !CaptureSectionLight(original, root, catalog),
        "raw legacy result cannot manufacture private frozen content evidence");
    auto substituted =
        UChunkRelightSnapshot::CaptureSections(original, spec, {root})
            .Compute(*registry);
    auto altered_volume = std::make_shared<SectionLightVolume>(
        *substituted.chunks[0].padded_light);
    altered_volume->cells[0] ^= 1;
    substituted.chunks[0].padded_light = altered_volume;
    original.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *altered_volume, true, true);
    Expect(original.RecordLightCalculation(substituted, catalog) == 1 &&
               !CaptureSectionLight(original, root, catalog),
           "borrowed input certificate cannot bless substituted padded output "
           "bytes");
    auto mismatched =
        UChunkRelightSnapshot::CaptureSections(original, spec, {root})
            .Compute(*registry);
    mismatched.read_set.push_back(mismatched.read_set.back());
    original.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *mismatched.chunks[0].padded_light, true, true);
    Expect(original.RecordLightCalculation(mismatched, catalog) == 1 &&
               !CaptureSectionLight(original, root, catalog),
           "borrowed content certificate cannot bless a different runtime read "
           "set");
    for (const bool sky : {true, false})
    {
      auto channel_spec = spec;
      channel_spec.include_skylight = sky;
      channel_spec.include_block_light = !sky;
      const auto channel =
          UChunkRelightSnapshot::CaptureSections(original, channel_spec, {root})
              .Compute(*registry);
      original.GetChunkManager().ReplaceComputedSectionLightVolume(
          root, *channel.chunks[0].padded_light, sky, !sky);
      Expect(original.RecordLightCalculation(channel, catalog) == 1,
             "individual channel records its own private calculated output");
    }
    const auto merged = CaptureSectionLight(original, root, catalog);
    Expect(merged && merged->checksum == receipt->checksum,
           "independent sky and block calculations merge identical frozen "
           "geometry evidence");
    original.SetBlock(root * CHUNK_SIZE + glm::ivec3(8, 8, 8), 8);
    auto block_spec = spec;
    block_spec.include_skylight = false;
    const auto new_block =
        UChunkRelightSnapshot::CaptureSections(original, block_spec, {root})
            .Compute(*registry);
    original.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *new_block.chunks[0].padded_light, false, true);
    Expect(original.RecordLightCalculation(new_block, catalog) == 1 &&
               original.HasRecordedLightSamplingOutput(root) &&
               !CaptureSectionLight(original, root, catalog),
           "independent channel certificates cannot mix incompatible geometry "
           "contents");
  }
}

int main(int argc, char **argv)
{
  if (argc == 2)
  {
    if (std::string(argv[1]) == "--edit-memory")
      TestSynchronousRelightMemory();
    else if (std::string(argv[1]) == "--six-faces")
      TestSixFaceMaterialAndRemovalContract();
    else
      TestSyncContract(argv[1]);
    if (std::string(argv[1]) == "--edit-contract")
      TestFluidLightInputIdentity();
    std::cout << "sync_light_contract_test: OK\n";
    return 0;
  }
  TestLightVolumeRevisions();
  TestPaddedLightInterior();
  TestTallPhysicsSkylight();
  TestPersistedSectionLight();
  constexpr cutum::BlockId kStone = 8;
  constexpr cutum::BlockId kTorch = 50;
  constexpr int kMaxWorldY = cutum::CHUNK_SIZE - 1;
  auto registry = MakeRegistry();
  cutum::UBlockWorld world;
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 chunk_coord(0, 0, 0);

  for (int x = 0; x < cutum::CHUNK_SIZE; ++x)
  {
    for (int z = 0; z < cutum::CHUNK_SIZE; ++z)
    {
      world.SetBlock(glm::ivec3(x, 0, z), kStone);
    }
  }

  cutum::RelightChunk(world, *registry, chunk_coord);
  Expect(SkyAt(world, glm::ivec3(8, 15, 8)) == cutum::kMaxLightLevel,
         "open sky at chunk top");

  for (int x = 4; x <= 11; ++x)
  {
    for (int z = 4; z <= 11; ++z)
    {
      world.SetBlock(glm::ivec3(x, 8, z), kStone);
    }
  }
  for (int x = 4; x <= 11; ++x)
  {
    for (int y = 1; y <= 15; ++y)
    {
      world.SetBlock(glm::ivec3(x, y, 4), kStone);
      world.SetBlock(glm::ivec3(x, y, 11), kStone);
    }
  }
  for (int z = 4; z <= 11; ++z)
  {
    for (int y = 1; y <= 15; ++y)
    {
      world.SetBlock(glm::ivec3(4, y, z), kStone);
      world.SetBlock(glm::ivec3(11, y, z), kStone);
    }
  }

  cutum::RelightChunk(world, *registry, chunk_coord);
  Expect(SkyAt(world, glm::ivec3(8, 5, 8)) == 0, "enclosed room skylight");

  world.SetBlock(glm::ivec3(8, 5, 8), kTorch);
  cutum::RelightChunksAround(world, *registry, glm::ivec3(8, 5, 8), kMaxWorldY);
  Expect(BlockAt(world, glm::ivec3(8, 5, 8)) >= 13, "torch emission");
  Expect(BlockAt(world, glm::ivec3(8, 5, 9)) > 0, "torch blocklight spread");

  world.SetBlock(glm::ivec3(8, 5, 8), cutum::BLOCK_AIR);
  cutum::RelightChunksAround(world, *registry, glm::ivec3(8, 5, 8), kMaxWorldY);
  Expect(BlockAt(world, glm::ivec3(8, 5, 9)) == 0,
         "torch blocklight removed after break");

  for (int x = 0; x < cutum::CHUNK_SIZE; ++x)
  {
    for (int z = 0; z < cutum::CHUNK_SIZE; ++z)
    {
      world.SetBlock(glm::ivec3(x, 0, z), kStone);
    }
  }
  for (int y = 1; y <= 15; ++y)
  {
    world.SetBlock(glm::ivec3(8, y, 8), cutum::BLOCK_AIR);
    world.SetBlock(glm::ivec3(7, y, 8), kStone);
    world.SetBlock(glm::ivec3(9, y, 8), kStone);
    world.SetBlock(glm::ivec3(8, y, 7), kStone);
    world.SetBlock(glm::ivec3(8, y, 9), kStone);
  }
  cutum::RelightChunk(world, *registry, chunk_coord);
  Expect(SkyAt(world, glm::ivec3(8, 1, 8)) > 0, "skylight enters open shaft");
  world.SetBlock(glm::ivec3(8, 2, 8), kStone);
  cutum::RelightChunksAround(world, *registry, glm::ivec3(8, 2, 8), kMaxWorldY);
  Expect(SkyAt(world, glm::ivec3(8, 1, 8)) == 0,
         "skylight blocked by second shaft block");
  world.SetBlock(glm::ivec3(8, 2, 8), cutum::BLOCK_AIR);
  cutum::RelightChunksAround(world, *registry, glm::ivec3(8, 2, 8), kMaxWorldY);
  Expect(SkyAt(world, glm::ivec3(8, 1, 8)) > 0,
         "skylight restored after shaft reopen");

  for (int x = 0; x < cutum::CHUNK_SIZE; ++x)
  {
    for (int z = 0; z < cutum::CHUNK_SIZE; ++z)
    {
      world.SetBlock(glm::ivec3(x, 0, z), kStone);
    }
  }
  BuildEnclosedRoom(world, kStone, 5);
  for (int y = 6; y <= 15; ++y)
  {
    world.SetBlock(glm::ivec3(8, y, 8), kStone);
    world.SetBlock(glm::ivec3(7, y, 8), kStone);
    world.SetBlock(glm::ivec3(9, y, 8), kStone);
    world.SetBlock(glm::ivec3(8, y, 7), kStone);
    world.SetBlock(glm::ivec3(8, y, 9), kStone);
  }
  cutum::RelightChunk(world, *registry, chunk_coord);
  Expect(SkyAt(world, glm::ivec3(8, 6, 8)) == 0,
         "deep room dark before shaft opens");
  for (int y = 6; y <= 15; ++y)
  {
    world.SetBlock(glm::ivec3(8, y, 8), cutum::BLOCK_AIR);
  }
  cutum::RelightBlocksAroundAll(world, *registry, {glm::ivec3(8, 15, 8)},
                                kMaxWorldY);
  Expect(SkyAt(world, glm::ivec3(8, 6, 8)) > 0,
         "deep shaft to surface relights room");

  for (int x = 0; x < cutum::CHUNK_SIZE; ++x)
  {
    for (int z = 0; z < cutum::CHUNK_SIZE; ++z)
    {
      world.SetBlock(glm::ivec3(x, 0, z), kStone);
    }
  }
  for (int y = 6; y <= 15; ++y)
  {
    world.SetBlock(glm::ivec3(8, y, 8), kStone);
    world.SetBlock(glm::ivec3(7, y, 8), kStone);
    world.SetBlock(glm::ivec3(9, y, 8), kStone);
    world.SetBlock(glm::ivec3(8, y, 7), kStone);
    world.SetBlock(glm::ivec3(8, y, 9), kStone);
  }
  world.SetBlock(glm::ivec3(8, 5, 8), kStone);
  for (int x = 8; x <= 17; ++x)
  {
    world.SetBlock(glm::ivec3(x, 5, 8), kStone);
    world.SetBlock(glm::ivec3(x, 6, 8), kStone);
    world.SetBlock(glm::ivec3(x, 4, 8), kStone);
    world.SetBlock(glm::ivec3(x, 5, 7), kStone);
    world.SetBlock(glm::ivec3(x, 5, 9), kStone);
  }
  for (int x = 11; x <= 13; ++x)
  {
    for (int z = 7; z <= 9; ++z)
    {
      world.SetBlock(glm::ivec3(x, 4, z), kStone);
    }
  }
  for (int x = 11; x <= 13; ++x)
  {
    for (int z = 7; z <= 9; ++z)
    {
      for (int y = 6; y <= 8; ++y)
      {
        if (x == 11 || x == 13 || z == 7 || z == 9)
        {
          world.SetBlock(glm::ivec3(x, y, z), kStone);
        }
      }
    }
  }
  for (int x = 11; x <= 13; ++x)
  {
    for (int z = 7; z <= 9; ++z)
    {
      world.SetBlock(glm::ivec3(x, 9, z), kStone);
    }
  }
  cutum::RelightChunk(world, *registry, chunk_coord);
  Expect(SkyAt(world, glm::ivec3(12, 5, 8)) == 0,
         "offset cave dark before shaft opens");
  for (int y = 6; y <= 15; ++y)
  {
    world.SetBlock(glm::ivec3(8, y, 8), cutum::BLOCK_AIR);
  }
  world.SetBlock(glm::ivec3(8, 5, 8), cutum::BLOCK_AIR);
  for (int x = 9; x <= 16; ++x)
  {
    world.SetBlock(glm::ivec3(x, 5, 8), cutum::BLOCK_AIR);
  }
  cutum::RelightBlocksAroundAll(world, *registry, {glm::ivec3(8, 15, 8)},
                                kMaxWorldY);
  Expect(SkyAt(world, glm::ivec3(12, 5, 8)) > 0,
         "offset cave lit after shaft and tunnel open");

  {
    cutum::UBlockWorld neigh_world;
    neigh_world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int x = 0; x < 32; ++x)
    {
      for (int z = 0; z < 16; ++z)
      {
        neigh_world.SetBlock(glm::ivec3(x, 0, z), kStone);
      }
    }
    neigh_world.SetBlock(glm::ivec3(20, 4, 8), kTorch);
    cutum::RelightChunk(neigh_world, *registry, glm::ivec3(0, 0, 0));
    cutum::RelightChunk(neigh_world, *registry, glm::ivec3(1, 0, 0));
    cutum::RelightJobSpec spec;
    spec.block_positions = {glm::ivec3(8, 0, 8)};
    spec.min_world_y = 0;
    spec.max_world_y = 15;
    spec.column_center_only = true;
    spec.frontier_iterations = 0;
    auto snap = cutum::UChunkRelightSnapshot::Capture(neigh_world, spec);
    Expect(snap.GetCapturedFullChunks() == 1,
           "D: center-only copies one full chunk");
    Expect(snap.HasChunk(glm::ivec3(0, 0, 0)),
           "D: center chunk has blocks");
    Expect(!snap.HasChunk(glm::ivec3(1, 0, 0)),
           "D: neighbor not in Blocks");
    Expect(snap.HasLight(glm::ivec3(1, 0, 0)),
           "D: neighbor has scratch light for geometry-derived propagation");
    Expect(snap.GetCapturedNeighborLightChunks() == 0,
           "D: no neighboring light bytes are dependencies");
    Expect(snap.GetCapturedGeometryHaloChunks() >= 1,
           "D: neighboring geometry is captured");
    auto result = snap.Compute(*registry);
    Expect(result.chunks.size() == 1,
           "D: apply only center light");
    bool center_edge_lit = false;
    for (const auto &chunk_data : result.chunks)
    {
      if (chunk_data.coord != glm::ivec3(0, 0, 0))
      {
        continue;
      }
      const glm::ivec3 local(15, 4, 8);
      const int idx = local.x + cutum::CHUNK_SIZE *
                                    (local.y + cutum::CHUNK_SIZE * local.z);
      const int block_light = (chunk_data.light_packed[idx] >> 4) & 0x0F;
      center_edge_lit = block_light > 0;
    }
    Expect(center_edge_lit, "D: neighbor torch seeds center face");
  }

  {
    constexpr int kTallWorldMaxY = 319;
    cutum::UBlockWorld tall_world;
    tall_world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 torch_pos(8, kTallWorldMaxY - 1, 8);
    tall_world.SetBlock(torch_pos, kTorch);
    cutum::RelightBlocksAroundAll(tall_world, *registry, {torch_pos},
                                  kTallWorldMaxY);
    Expect(BlockAt(tall_world, torch_pos + glm::ivec3(0, 1, 0)) > 0,
           "block light propagates inside the top supported chunk slice");
  }

  {
    constexpr int kMinWorldY = -64;
    cutum::UBlockWorld deep_world;
    deep_world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    deep_world.GetChunkManager().EnsureChunk(glm::ivec3(0, -4, 0));
    deep_world.GetChunkManager().EnsureChunk(glm::ivec3(0, -3, 0));
    const glm::ivec3 torch_pos(8, -49, 8);
    deep_world.SetBlock(torch_pos, kTorch);
    cutum::RelightColumn(deep_world, *registry, torch_pos.x, torch_pos.z,
                         kMinWorldY, -33, true, false);
    Expect(BlockAt(deep_world, torch_pos) >= 13,
           "block light source is processed below world Y=0");
    Expect(BlockAt(deep_world, glm::ivec3(8, -48, 8)) > 0,
           "block light crosses the negative chunk seam at Y=-48");
  }

  // E: one union flood per batch must reach the same fixed point the
  // per-chunk floods reached. Three stacked chunks, two torches in separate
  // air shafts; assert exact max-plus attenuation across both chunk seams.
  {
    cutum::UBlockWorld stack_world;
    stack_world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int y = 0; y < 48; ++y)
    {
      for (int x = 0; x < 16; ++x)
      {
        for (int z = 0; z < 16; ++z)
        {
          stack_world.SetBlock(glm::ivec3(x, y, z), kStone);
        }
      }
    }
    for (int y = 0; y < 48; ++y)
    {
      stack_world.SetBlock(glm::ivec3(4, y, 4), cutum::BLOCK_AIR);
      stack_world.SetBlock(glm::ivec3(12, y, 12), cutum::BLOCK_AIR);
    }
    const glm::ivec3 torch_a(4, 6, 4);
    const glm::ivec3 torch_b(12, 26, 12);
    stack_world.SetBlock(torch_a, kTorch);
    stack_world.SetBlock(torch_b, kTorch);

    cutum::RelightJobSpec spec;
    spec.block_positions = {glm::ivec3(8, 0, 8)};
    spec.min_world_y = 0;
    spec.max_world_y = 47;
    spec.column_center_only = true;
    spec.frontier_iterations = 0;
    auto snap = cutum::UChunkRelightSnapshot::Capture(stack_world, spec);
    Expect(snap.GetCapturedFullChunks() == 3,
           "E: center-only copies the three-band stack");
    auto result = snap.Compute(*registry);

    auto block_light_at = [&result](glm::ivec3 pos)
    {
      const glm::ivec3 chunk_coord = cutum::UChunkManager::WorldToChunk(pos);
      for (const auto &chunk_data : result.chunks)
      {
        if (chunk_data.coord != chunk_coord)
        {
          continue;
        }
        const glm::ivec3 local = cutum::UChunkManager::WorldToLocal(pos);
        const int idx = local.x + cutum::CHUNK_SIZE *
                                       (local.y + cutum::CHUNK_SIZE * local.z);
        return (chunk_data.light_packed[idx] >> 4) & 0x0F;
      }
      return -1;
    };

    // Torch A at (4,6,4), emission 14, straight air shaft up: 14 - dy.
    Expect(block_light_at(glm::ivec3(4, 15, 4)) == 5,
           "E: torch A lights bottom-chunk seam face");
    Expect(block_light_at(glm::ivec3(4, 16, 4)) == 4,
           "E: torch A crosses seam into middle chunk");
    Expect(block_light_at(glm::ivec3(4, 19, 4)) == 1,
           "E: torch A reaches attenuation tail in middle chunk");
    Expect(block_light_at(glm::ivec3(4, 20, 4)) == 0,
           "E: torch A exhausts at range");
    // Torch B at (12,26,12): crosses the
    // middleР В Р вЂ Р Р†Р вЂљР’В Р Р†Р вЂљРІвЂћСћtop seam.
    Expect(block_light_at(glm::ivec3(12, 31, 12)) == 9,
           "E: torch B lights middle-chunk seam face");
    Expect(block_light_at(glm::ivec3(12, 32, 12)) == 8,
           "E: torch B crosses seam into top chunk");
    // Both shafts converge in the shared flood without starving either seed.
    Expect(block_light_at(torch_a) == 14, "E: torch A keeps source emission");
    Expect(block_light_at(torch_b) == 14, "E: torch B keeps source emission");
  }

  // Exercise public synchronous entry points with profiles that share neither
  // the default bottom nor the default top. Known absent AIR is explicit.
  for (const auto profile : {cutum::WorldVerticalProfile(-127, -17, -48, -127),
                             cutum::WorldVerticalProfile(32, 79, 48, 32)})
    for (const int y : {profile.MinY + 1, profile.MaxY - 1})
    {
      cutum::UBlockWorld custom;
      custom.SetVerticalProfile(profile);
      custom.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      const glm::ivec3 source(8, y, 8);
      custom.SetBlock(source, kTorch);
      const auto coord = cutum::UChunkManager::WorldToChunk(source);
      cutum::RelightChunkBlockLight(custom, *registry, coord);
      Expect(BlockAt(custom, source) == 14 &&
                 BlockAt(custom, source + glm::ivec3(1, 0, 0)) == 13,
             "sync blocklight must work at both edges of a nondefault profile");
      cutum::RelightJobSpec broad;
      broad.block_positions = {source};
      broad.min_world_y = -1024;
      broad.max_world_y = 1024;
      broad.column_center_only = true;
      broad.include_skylight = false;
      broad.include_block_light = true;
      const auto computed = cutum::UChunkRelightSnapshot::Capture(custom, broad)
                                .Compute(*registry);
      Expect(computed.input_profile.MinY == profile.MinY &&
                 computed.input_profile.MaxY == profile.MaxY &&
                 computed.chunks.size() == 1 && computed.chunks[0].coord == coord,
             "async capture clips a broad request to the configured resident domain");
      const auto adjacent = cutum::UChunkManager::WorldToLocal(
          source + glm::ivec3(1, 0, 0));
      Expect((computed.chunks[0].light_packed[
                  cutum::UChunk::LocalIndex(adjacent)] >> 4) == 13,
             "async computation retains edge emission in a nondefault profile");
      for (const int outside : {profile.MinY-16, profile.MaxY+16})
      {
        broad.min_world_y = outside;
        broad.max_world_y = outside;
        Expect(cutum::UChunkRelightSnapshot::Capture(custom, broad)
                   .Compute(*registry).chunks.empty(),
               "disjoint async requests must not publish any section");
      }
      custom.SetBlock(source, cutum::BLOCK_AIR);
      cutum::RelightBlocksAroundEdit(custom, *registry, {source});
      Expect(BlockAt(custom, source + glm::ivec3(1, 0, 0)) == 0,
             "source removal must clear light inside the configured height band");
      Expect(!custom.GetChunkManager().HasChunk(
                 {0, profile.MinChunkY(cutum::CHUNK_SIZE)-1, 0}) &&
                 !custom.GetChunkManager().HasChunk(
                 {0, profile.MaxChunkY(cutum::CHUNK_SIZE)+1, 0}),
             "relighting must not materialize slices beyond the configured profile");
    }

  // A partial relight at negative Y must use the entire vertical sky context,
  // including attenuation in read-only water above its writable slice.
  cutum::SetTestSkylightSeedAvailable(true);
  for (const bool roof : {true, false})
  {
    cutum::UBlockWorld deep;
    deep.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int x = -16; x < 32; ++x)
      for (int z = -16; z < 32; ++z)
      {
        deep.SetBlock({x, -48, z}, kStone);
        if (roof)
          deep.SetBlock({x, 304, z}, kStone);
        else
          for (int y = -32; y <= -30; ++y)
            deep.SetBlock({x, y, z}, 9);
      }
    const int expected = roof ? 0 : 12;
    cutum::RelightChunk(deep, *registry, {0, -3, 0});
    Expect(SkyAt(deep, {8, -33, 8}) == expected,
           roof ? "sync sky sees roof more than 240 blocks above negative slice"
                : "sync sky retains attenuation across water slice boundary");
    cutum::UGpuFullLightingPipeline desktop_pipeline;
    desktop_pipeline.RelightChunk(deep, *registry, {0, -3, 0});
    Expect(SkyAt(deep, {8, -33, 8}) == expected,
           roof
               ? "desktop pipeline retains full-height roof with seed available"
               : "desktop pipeline retains incoming water attenuation");
    cutum::RelightJobSpec spec;
    spec.block_positions.push_back({8, -48, 8});
    spec.min_world_y = -48;
    spec.max_world_y = -33;
    spec.column_center_only = true;
    spec.include_block_light = false;
    auto snapshot = cutum::UChunkRelightSnapshot::Capture(deep, spec);
    const auto result = snapshot.Compute(*registry);
    Expect(result.chunks.size() == 1,
           "read-only full-height sky context does not expand writable band");
    const int idx = cutum::UChunk::LocalIndex({8, 15, 8});
    Expect((result.chunks.front().light_packed[idx] & 0x0f) == expected,
           roof ? "async sky sees full-height opaque roof"
                : "async sky retains cross-slice liquid attenuation");
    if (roof)
    {
      bool roof_recorded = false;
      for (const auto &stamp : result.read_set)
        roof_recorded |= stamp.coord == glm::ivec3(0, 19, 0) &&
                         stamp.readsContent && !stamp.readsLight;
      Expect(roof_recorded,
             "far roof geometry participates in async result validation");
    }
  }
  cutum::SetTestSkylightSeedAvailable(false);
  {
    using namespace cutum;
    // Stage 2 regression: bounded edit relight refreshes both the local
    // vertical band and already-recorded known-absent AIR receipts in one pass.
    UBlockWorld bounded;
    bounded.SetVerticalProfile(WorldVerticalProfile{0, 63, 16, 0, 0});
    bounded.SetLightingConfigurationIdentity(1);
    bounded.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int cx = -2; cx <= 2; ++cx)
      for (int cz = -2; cz <= 2; ++cz)
        for (int y = 0; y < 32; ++y)
          for (int lx = 0; lx < CHUNK_SIZE; ++lx)
            for (int lz = 0; lz < CHUNK_SIZE; ++lz)
              bounded.SetBlock({cx * CHUNK_SIZE + lx, y, cz * CHUNK_SIZE + lz},
                               kStone);
    const auto catalog = registry->GetDefinitionsCatalogSnapshot();
    const glm::ivec3 air_coord(1, 2, 0);
    {
      RelightJobSpec air_spec;
      air_spec.min_world_y = 0;
      air_spec.max_world_y = 63;
      air_spec.include_skylight = true;
      air_spec.include_block_light = true;
      air_spec.include_known_air_outputs = true;
      auto snap = UChunkRelightSnapshot::CaptureSections(bounded, air_spec,
                                                         {air_coord});
      snap.SetInputCatalog(catalog);
      const auto computed = snap.Compute(*registry);
      Expect(computed.chunks.size() == 1 && computed.inputs_complete,
             "known-air receipt produces one complete computed chunk");
      (void)InstallComputedLight(bounded, computed.chunks[0], true, true);
      const size_t recorded = bounded.RecordLightCalculation(computed, catalog);
      if (recorded != 1 ||
          !bounded.HasCompleteLightSamplingCalculation(air_coord, catalog))
      {
        std::cerr << "bounded debug: recorded=" << recorded
                  << " complete=" << computed.inputs_complete
                  << " padded=" << bool(computed.chunks[0].padded_light)
                  << " has_field="
                  << bool(bounded.GetChunkManager().GetSectionLightField(air_coord))
                  << " has_sampling="
                  << bounded.HasCompleteLightSamplingCalculation(air_coord, catalog)
                  << "\n";
      }
      Expect(recorded == 1 &&
                 bounded.HasCompleteLightSamplingCalculation(air_coord, catalog),
             "known-air receipt seeds cleanly before bounded edit");
    }
    bounded.SetBlock({8, 31, 8}, BLOCK_AIR);
    Expect(!bounded.HasCompleteLightSamplingCalculation(air_coord, catalog),
           "surface break invalidates adjacent known-air receipt");
    RelightBlocksAroundEditBounded(bounded, *registry, {{8, 31, 8}}, 16,
                                   /*include_known_air_receipts=*/true);
    Expect(bounded.HasCompleteLightSamplingCalculation({0, 1, 0}, catalog),
           "bounded edit relight certifies edited surface chunk");
    Expect(bounded.HasCompleteLightSamplingCalculation(air_coord, catalog),
           "bounded edit relight re-certifies adjacent known-air receipt");
  }

  std::cout << "chunk_lighting_propagation_test: OK" << std::endl;
  return 0;
}
