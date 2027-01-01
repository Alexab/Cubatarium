#include "Test/OrdinaryNewObservation.h"
#include "Test/TerrainResidencySourceFixture.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "World/Chunks/ChunkStreamer.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/RuntimeTuning.h"
#include "World/IO/BinaryChunkSerializer.h"
#include "World/IO/TerrainSliceLoad.h"
#include "World/Streaming/StreamerAmortizePolicy.h"
#include <cstdlib>
#include <iostream>
#include <string>

static void Expect(bool value, const char *message)
{
  if (!value)
  {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

static void TestBoundedAdmissionUnderSaveVeto()
{
  using namespace cutum;
  auto &tuning = URuntimeTuning::Get();
  const int prior = tuning.UnloadAmortizeMode;
  tuning.UnloadAmortizeMode = kUnloadAmortizeU0;
  UBlockWorld world;
  UBlockRegistry registry(nullptr);
  UChunkStreamer streamer(world, registry, 1, 0, 319, -64);
  streamer.SetKeepPrefetchMargin(1);
  streamer.SetRenderDistance(2);
  streamer.SetRequiredDataDomain({0, 0, 0}, 1);
  streamer.SetMaxLoadOpsPerFrame(2);
  streamer.SetMaxUnloadOpsPerFrame(1);
  constexpr size_t limit = 11 * 11 + 3 * 3;
  const glm::ivec3 first(100, 0, 3), second(101, 0, 3);
  auto &manager = world.GetChunkManager();
  for (int i = 0; i < static_cast<int>(limit); ++i)
    world.SetBlock({(first.x + i) * CHUNK_SIZE, -64, first.z * CHUNK_SIZE}, 8);
  bool storage_recovered = false;
  streamer.SetUnloadColumnCallback([&](glm::ivec3 column, int) {
    return storage_recovered && column == second;
  });
  int new_loads = 0;
  streamer.SetCallbacks([&](glm::ivec3 column, uint64_t) {
    ++new_loads;
    for (int x = 0; x < CHUNK_SIZE; ++x)
      for (int z = 0; z < CHUNK_SIZE; ++z)
        world.SetBlock({column.x * CHUNK_SIZE + x, -64, column.z * CHUNK_SIZE + z}, 8);
    return TerrainColumnRead::Loaded;
  }, nullptr, nullptr, nullptr);
  const glm::ivec3 feet(0, -64, 0), next(0, 0, 0);
  const glm::vec3 eye(8, -60, 8);
  UFrameDeadline::Get().BeginFrame(0);
  Expect(streamer.GetTerrainColumnAdmissionLimit() == limit && streamer.IsTerrainColumnAdmissionFull(),
         "residency limit includes the keep, advance and consumer footprints");
  streamer.UnloadPass(feet, eye, PlayerCapsule{});
  streamer.EnsureDataColumns({next}, 1);
  streamer.Update(feet, eye, PlayerCapsule{});
  streamer.EnsureCollisionChunks(feet);
  int prefetch_requests = 0;
  streamer.SetAsyncGeneration(true);
  streamer.SetAsyncCallbacks([&](glm::ivec3, int, uint64_t) { ++prefetch_requests; return true; }, nullptr);
  streamer.PrefetchAhead({0, 0, 0}, {1, 0, 0}, 3.0f, 1.0f);
  streamer.PrefetchKeepShell({0, 0, 0}, 4);
  Expect(new_loads == 0 && prefetch_requests == 0 && manager.GetResidentTerrainColumnCount() == limit,
         "new streamer columns stay deferred while vetoed terrain fills the residency limit");
  streamer.SetColumnPendingCallback([](glm::ivec3 column) { return column == glm::ivec3(1, 0, 0); });
  streamer.EnsureCollisionChunks(feet);
  Expect(prefetch_requests == 1 && manager.GetResidentTerrainColumnCount() == limit,
         "an existing async request can refresh at the residency limit");
  streamer.SetColumnPendingCallback(nullptr);
  streamer.SetAsyncGeneration(false);

  storage_recovered = true;
  for (size_t i = 0; i < limit && manager.HasResidentTerrainColumn(second); ++i)
    streamer.UnloadPass(feet, eye, PlayerCapsule{});
  Expect(!manager.HasResidentTerrainColumn(second) && manager.HasResidentTerrainColumn(first),
         "a persistent veto cannot starve another column's successful save");
  streamer.EnsureDataColumns({next}, 1);
  Expect(new_loads == 1 && manager.GetResidentTerrainColumnCount() == limit &&
             streamer.IsTerrainChunkCompleteCached(next) && world.GetBlock({0, -64, 0}) == 8 &&
             world.GetBlock({first.x * CHUNK_SIZE, -64, first.z * CHUNK_SIZE}) == 8,
         "eviction resumes the original demand while preserving unsaved terrain");
  tuning.UnloadAmortizeMode = prior;
}

static void TestSynchronousGenerationResidency()
{
  using namespace cutum;
  UBlockWorld world;
  UBlockRegistry registry(nullptr);
  UChunkStreamer streamer(world, registry, 1, 0, -33, -48);
  streamer.SetKeepPrefetchMargin(0);
  streamer.SetRenderDistance(1);
  streamer.SetRequiredDataDomain({0, 0, 0}, 0);
  const auto limit = streamer.GetTerrainColumnAdmissionLimit();
  const glm::ivec3 home(-3, 0, 4);
  const int base_x = home.x * CHUNK_SIZE;
  const int base_z = home.z * CHUNK_SIZE;
  const glm::ivec3 edit(base_x + CHUNK_SIZE - 1, -48, base_z + CHUNK_SIZE - 1);
  world.SetBlock(edit, 9);
  for (size_t i = 0; i < limit - 2; ++i)
    world.SetBlock({(100 + static_cast<int>(i)) * CHUNK_SIZE, -48, 0}, 8);
  auto &chunks = world.GetChunkManager();
  std::vector<glm::ivec2> generated;
  streamer.SetCallbacks(nullptr, nullptr, nullptr, [&](int x, int z, bool terrain_at_capacity) {
    if (terrain_at_capacity)
      return false;
    const int index = static_cast<int>(generated.size());
    generated.push_back({x, z});
    world.SetBlock({x, -48, z}, 8);
    world.SetBlock({(2 * index + 1) * CHUNK_SIZE, -48, base_z}, 8);
    world.SetBlock({(2 * index + 2) * CHUNK_SIZE, -48, base_z}, 8);
    return true;
  });
  UFrameDeadline::Get().BeginFrame(0);
  streamer.EnsureDataColumns({home}, 1);
  std::cout << "synchronous first batch samples=" << generated.size()
            << " terrain=" << chunks.GetResidentTerrainColumnCount() << " limit=" << limit << '\n';
  Expect(generated.size() == 1 && chunks.GetResidentTerrainColumnCount() == limit + 1,
         "one synchronous sample may cross the terrain threshold before the next sample waits");
  streamer.EnsureDataColumns({home}, 1);
  Expect(generated.size() == 1 && world.GetBlock(edit) == 9,
         "saturation holds generation and preserves existing terrain");
  chunks.RemoveChunk({100, -3, 0});
  chunks.RemoveChunk({101, -3, 0});
  streamer.EnsureDataColumns({home}, 1);
  Expect(generated == std::vector<glm::ivec2>{{base_x, base_z}, {base_x + 1, base_z}} &&
             chunks.GetResidentTerrainColumnCount() == limit + 1 && world.GetBlock(edit) == 9,
         "one freed opportunity resumes the exact signed sample without skipping it");
}

static void TestCompletedSaveRevisit()
{
  using namespace cutum;
  UBlockWorld world;
  UBlockRegistry registry(nullptr);
  const glm::ivec3 first(40, 0, 3), second(41, 0, 3), last(79, 0, 3);
  for (int x = first.x; x <= last.x; ++x)
    world.SetBlock(glm::ivec3(x, -4, 3) * CHUNK_SIZE, 8);
  world.SetBlock({0, -64, 0}, 8);
  UChunkStreamer streamer(world, registry, 1, 0, 319, -64);
  auto &tuning = URuntimeTuning::Get();
  const int prior = tuning.UnloadAmortizeMode;
  tuning.UnloadAmortizeMode = kUnloadAmortizeUB;
  UFrameDeadline::Get().BeginFrame(0);
  std::vector<glm::ivec3> attempts;
  bool allow = false;
  streamer.SetUnloadColumnCallback([&](glm::ivec3 column, int)
  {
    attempts.push_back(column);
    return allow;
  });
  const auto pass = [&]() { streamer.UnloadPass({0, -4, 0}, {8, -60, 8}, PlayerCapsule{}); };
  streamer.SetMaxUnloadOpsPerFrame(1);
  pass();
  Expect(attempts == std::vector<glm::ivec3>{first}, "initial veto advances the ordinary cursor");
  streamer.NoteUnloadSaveCompleted(first);
  streamer.NoteUnloadSaveCompleted(first);
  streamer.NoteUnloadSaveCompleted(last);
  streamer.SetEffectiveUnloadOpsPerFrame(0);
  pass();
  Expect(attempts.size() == 1, "completed save cannot exceed zero unload budget");
  streamer.SetEffectiveUnloadOpsPerFrame(1);
  pass();
  Expect(attempts.size() == 2 && attempts.back() == first &&
             world.GetChunkManager().HasChunk({40, -4, 3}),
         "prompt revisit still honors veto and a one-attempt budget");
  pass();
  Expect(attempts.size() == 3 && attempts.back() == second,
         "ordinary scan gets a turn while completions wait");
  allow = true;
  pass();
  Expect(attempts.size() == 4 && attempts.back() == last &&
             !world.GetChunkManager().HasChunk({79, -4, 3}),
         "duplicate completion cannot delay the next saved column");
  streamer.NoteUnloadSaveCompleted({0, 0, 0});
  streamer.NoteUnloadSaveCompleted(last);
  for (int i = 0; i < 4; ++i)
    pass();
  Expect(attempts.size() == 8 && attempts.back().x == 45 &&
             world.GetChunkManager().HasChunk({0, -4, 0}),
         "near and retired hints must pass the ordinary authority checks");
  tuning.UnloadAmortizeMode = prior;
}

static void TestRetiredUnloadCandidate()
{
  using namespace cutum;
  UBlockWorld world;
  UBlockRegistry registry(nullptr);
  // The cursor snapshots both columns; the second can retire before its turn.
  const glm::ivec3 first(40, -4, 3), second(41, -4, 3);
  world.SetBlock(first * CHUNK_SIZE, 8);
  world.SetBlock(second * CHUNK_SIZE, 8);
  UChunkStreamer streamer(world, registry, 1, 0, 319, -64);
  streamer.SetMaxUnloadOpsPerFrame(1);
  int saved = 0, unloaded = 0;
  streamer.SetCallbacks(
      nullptr, [&](glm::ivec3) { ++saved; }, nullptr, nullptr);
  streamer.SetUnloadColumnCallback(
      [&](glm::ivec3, int)
      {
        ++unloaded;
        return true;
      });
  auto &tuning = URuntimeTuning::Get();
  const int prior = tuning.UnloadAmortizeMode;
  tuning.UnloadAmortizeMode = kUnloadAmortizeUB;
  UFrameDeadline::Get().BeginFrame(0);
  const PlayerCapsule cap;
  const glm::vec3 eye(8, -60, 8);
  streamer.UnloadPass({0, -4, 0}, eye, cap);
  Expect(saved == 1 && unloaded == 1 &&
             !world.GetChunkManager().HasChunk(first),
         "first resident candidate saves once before eviction");
  world.GetChunkManager().RemoveChunk(second);
  streamer.UnloadPass({0, -4, 0}, eye, cap);
  Expect(
      saved == 1 && unloaded == 1,
      "retired cursor candidate cannot save or purge a column with no terrain");
  // Geometry outside the configured vertical domain cannot authorize saving
  // an absent terrain column. It must not repeatedly delete its disk snapshot.
  world.SetBlock({second.x * CHUNK_SIZE, -81, second.z * CHUNK_SIZE}, 8);
  streamer.UnloadPass({0, -4, 0}, eye, cap);
  streamer.UnloadPass({0, -4, 0}, eye, cap);
  Expect(saved == 1 && unloaded == 1,
         "out-of-profile geometry cannot authorize an empty terrain eviction");
  world.SetBlock(second * CHUNK_SIZE, 50);
  streamer.UnloadPass({0, -4, 0}, eye, cap);
  Expect(saved == 2 && unloaded == 2 &&
             !world.GetChunkManager().HasChunk(second),
         "returned resident geometry has a fresh save obligation");
  tuning.UnloadAmortizeMode = prior;
}

static void TestPartialDecodedGeometryCannotAuthorizeUnload()
{
  using namespace cutum;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone;
  stone.Physics = BlockPhysicsProfile::Solid();
  definitions->ReplaceAll({{8, stone}}, {{"stone", 8}});
  UBlockRegistry registry(nullptr, definitions);
  UBinaryChunkSerializer serializer;
  auto &tuning = URuntimeTuning::Get();
  const int prior = tuning.UnloadAmortizeMode;
  for (int mode : {kUnloadAmortizeU0, kUnloadAmortizeUB, kUnloadAmortizeUD})
  {
    tuning.UnloadAmortizeMode = mode;
    UBlockWorld world;
    const glm::ivec3 ground(40, 0, 3), geometry(40, -4, 3);
    const auto original = geometry * CHUNK_SIZE;
    const auto added = original + glm::ivec3(1, 0, 0);
    auto install = [&](int cy)
    {
      const glm::ivec3 coord(ground.x, cy, ground.z);
      UChunk frame(coord);
      frame.SetWeatherState(.25f, 123.125);
      if (cy == -4)
        frame.SetBlockLocal({0, 0, 0}, 8);
      const auto decoded = serializer.Deserialize(
          serializer.Serialize(coord, frame, registry).bytes, coord, registry);
      Expect(ApplyTerrainSliceLoad(world, coord, &decoded, nullptr, {ground, 1},
                                  1, false),
             "mixed unload fixture installs an actual decoded disk frame");
    };
    install(-4);
    install(-3);
    world.SetBlock(original, BLOCK_AIR);
    world.SetBlock(added, 8);
    auto &manager = world.GetChunkManager();
    const auto incarnation = manager.GetChunk(geometry)->GetIncarnation();
    manager.GetChunk(geometry)->SetWeatherState(.75f, 456.125);
    UChunkStreamer streamer(world, registry, 1, 0, 319, -64);
    streamer.SetMaxUnloadOpsPerFrame(1);
    int saves = 0, unloads = 0;
    streamer.SetCallbacks(nullptr, [&](glm::ivec3)
    {
      Expect(world.GetBlock(original) == BLOCK_AIR && world.GetBlock(added) == 8,
             "completed mixed column saves the current local edits");
      ++saves;
    }, nullptr, nullptr);
    streamer.SetUnloadColumnCallback([&](glm::ivec3, int)
    {
      ++unloads;
      return true;
    });
    UFrameDeadline::Get().BeginFrame(0);
    const glm::vec3 eye(8, -60, 8);
    streamer.UnloadPass({0, -4, 0}, eye, PlayerCapsule{});
    streamer.DrainDeferredUnloadSaves({0, -4, 0}, eye, PlayerCapsule{}, 8);
    Expect(saves == 0 && unloads == 0 &&
               manager.GetChunk(geometry) &&
               manager.GetChunk(geometry)->GetIncarnation() == incarnation &&
               world.GetBlock(original) == BLOCK_AIR &&
               world.GetBlock(added) == 8 &&
               manager.GetChunk(geometry)->GetWeatherLastUpdateSec() == 456.125 &&
               manager.HasLoadedAirSlice({40, -3, 3}),
           "partial decoded geometry must not authorize whole-column "
           "save/purge or retire another slice/local edit in any unload mode");
    for (int cy = -2; cy <= 19; ++cy)
      install(cy);
    streamer.UnloadPass({0, -4, 0}, eye, PlayerCapsule{});
    streamer.DrainDeferredUnloadSaves({0, -4, 0}, eye, PlayerCapsule{}, 8);
    Expect(saves == 1 && unloads == 1 && !manager.HasChunk(geometry) &&
               !manager.HasLoadedAirSlice({40, -3, 3}),
           "validated complete decoded profile releases the unload obligation");
  }
  tuning.UnloadAmortizeMode = prior;
}

static void TestAirRetiresWithTerrainColumn()
{
  using namespace cutum;
  auto &tuning = URuntimeTuning::Get();
  const int prior = tuning.UnloadAmortizeMode;
  for (int mode : {kUnloadAmortizeU0, kUnloadAmortizeUB, kUnloadAmortizeUD})
  {
    tuning.UnloadAmortizeMode = mode;
    UBlockWorld world;
    UBlockRegistry registry(nullptr);
    const glm::ivec3 floor(40, -4, 3), air_coord(40, -3, 3);
    for (int x = 0; x < CHUNK_SIZE; ++x)
      for (int z = 0; z < CHUNK_SIZE; ++z)
        world.SetBlock(floor * CHUNK_SIZE + glm::ivec3(x, 0, z), 8);
    UChunk legacy_air(air_coord);
    std::array<uint8_t, CHUNK_VOLUME> pattern;
    pattern.fill(0x53);
    legacy_air.ReplaceLightData(pattern);
    legacy_air.SetWeatherState(.25f, 123.125);
    UBinaryChunkSerializer serializer;
    const auto encoded = serializer.Serialize(air_coord, legacy_air, registry);
    const auto decoded =
        serializer.Deserialize(encoded.bytes, air_coord, registry);
    const auto air = decoded.GetDecodedAirSlice(air_coord);
    auto &manager = world.GetChunkManager();
    Expect(air &&
               manager.InstallLoadedAirSlice(*air, {{40, 0, 3}, 0}, 0, false),
           "real decoded AIR belongs to the terrain column before unload");
    const auto old_incarnation =
        manager.GetSectionLightField(air_coord)->GetIncarnation();
    UChunkStreamer streamer(world, registry, 1, 0, 319, -64);
    streamer.SetMaxUnloadOpsPerFrame(1);
    int saved = 0;
    streamer.SetCallbacks(
        nullptr,
        [&](glm::ivec3)
        {
          auto snapshot = manager.MakeTerrainSaveSnapshot(air_coord);
          Expect(snapshot && snapshot->IsAirOnly() &&
                     snapshot->GetLightData() == pattern &&
                     snapshot->GetWeatherLastUpdateSec() == 123.125,
                 "unload save observes AIR metadata before retiring its "
                 "authority");
          ++saved;
        },
        nullptr, nullptr);
    streamer.SetUnloadColumnCallback([](glm::ivec3, int) { return true; });
    UFrameDeadline::Get().BeginFrame(0);
    streamer.UnloadPass({0, -4, 0}, {8, -60, 8}, PlayerCapsule{});
    Expect(saved == 1 && !manager.HasChunk(floor),
           "real terrain column was saved and its geometry evicted");
    Expect(!manager.HasLoadedAirSlice(air_coord) &&
               !manager.GetSectionLightField(air_coord) &&
               manager.QueryBlock(air_coord * CHUNK_SIZE).IsUnloaded(),
           "streamer eviction must retire loaded AIR data and field ownership "
           "too");
    Expect(manager.InstallLoadedAirSlice(*air, {{40, 0, 3}, 1}, 1, false) &&
               manager.GetSectionLightField(air_coord)->GetIncarnation() !=
                   old_incarnation &&
               !manager.HasChunk(air_coord),
           "returned AIR starts a fresh field without a geometry holder");
  }
  tuning.UnloadAmortizeMode = prior;
}

static void TestAirOnlyColumnLifecycle()
{
  using namespace cutum;
  auto &tuning = URuntimeTuning::Get();
  const int prior = tuning.UnloadAmortizeMode;
  for (int mode : {kUnloadAmortizeU0, kUnloadAmortizeUB, kUnloadAmortizeUD})
  {
    tuning.UnloadAmortizeMode = mode;
    UBlockWorld faulted;
    UBlockRegistry registry(nullptr);
    const glm::ivec3 column(40, 0, -3);
    const auto cell = glm::ivec3(40, -4, -3) * CHUNK_SIZE;
    for (int x = 0; x < CHUNK_SIZE; ++x)
      for (int z = 0; z < CHUNK_SIZE; ++z)
        faulted.SetBlock(cell + glm::ivec3(x, 0, z), 8);
    UChunkStreamer streamer(faulted, registry, 1, 0, 319, -64);
    Expect(streamer.IsTerrainChunkCompleteCached(column),
           "cache fixture is complete before failed read");
    faulted.GetChunkManager().MarkTerrainColumnReadUnresolved(column);
    Expect(!streamer.IsTerrainChunkCompleteCached(column),
           "unresolved read overrides an earlier complete cache entry");
    streamer.SetMaxUnloadOpsPerFrame(1);
    int saves = 0, unloads = 0;
    streamer.SetCallbacks(
        nullptr, [&](glm::ivec3) { ++saves; }, nullptr, nullptr);
    streamer.SetUnloadColumnCallback(
        [&](glm::ivec3, int)
        {
          ++unloads;
          return true;
        });
    UFrameDeadline::Get().BeginFrame(0);
    streamer.UnloadPass({0, -4, 0}, {8, -60, 8}, PlayerCapsule{});
    streamer.DrainDeferredUnloadSaves({0, -4, 0}, {8, -60, 8}, PlayerCapsule{},
                                      8);
    Expect(saves == 0 && unloads == 0 && faulted.GetBlock(cell) == 8,
           "unresolved disk reads cannot authorize geometry save/purge or "
           "retirement in any unload mode");
    int generated = 0, requested = 0;
    streamer.SetCallbacks(nullptr, nullptr, nullptr,
                          [&](int x, int z, bool)
                          {
                            if (UChunkManager::WorldToChunk({x, 0, z}) ==
                                column)
                              ++generated;
                            return true;
                          });
    streamer.SetAsyncGeneration(true);
    streamer.SetAsyncCallbacks(
        [&](glm::ivec3 key, int, uint64_t)
        {
          if (key == column)
            ++requested;
          return true;
        },
        [](glm::ivec3) { return true; });
    UFrameDeadline::Get().BeginFrame(0);
    streamer.EnsureCollisionChunks(cell);
    Expect(faulted.GetBlock(cell) == 8 && generated == 0 && requested > 0,
           "generic ensure retries disk ownership without clearing edits or "
           "generating over a failed read");
  }
  for (int mode : {kUnloadAmortizeU0, kUnloadAmortizeUB, kUnloadAmortizeUD})
    for (bool edit : {false, true})
    {
      tuning.UnloadAmortizeMode = mode;
      UBlockWorld world;
      UBlockRegistry registry(nullptr);
      auto &manager = world.GetChunkManager();
      const glm::ivec3 column(40, 0, -3);
      std::array<uint8_t, CHUNK_VOLUME> pattern;
      pattern.fill(0x53);
      const auto install = [&](int cy)
      {
        const glm::ivec3 coord(column.x, cy, column.z);
        UChunk source(coord);
        source.ReplaceLightData(pattern);
        source.SetWeatherState(.25f, 123.125);
        UBinaryChunkSerializer serializer;
        const auto encoded = serializer.Serialize(coord, source, registry);
        const auto decoded =
            serializer.Deserialize(encoded.bytes, coord, registry);
        const auto air = decoded.GetDecodedAirSlice(coord);
        Expect(air &&
                   manager.InstallLoadedAirSlice(*air, {column, 7}, 7, false),
               "all-air column requires actual validated decoded slices");
      };
      install(4);
      manager.EnsureChunk({column.x, 3, column.z});
      Expect(IsTerrainColumnSaveCandidate(world, column, 319, -64) &&
                 !IsTerrainChunkComplete(world, column, 319, kNoTerrainChunkSlice, -64),
             "geometry with upper decoded data must fail closed without a base");
      manager.RemoveChunk({column.x, 3, column.z});
      for (int cy = -4; cy <= 19; ++cy)
        if (cy != 4)
          install(cy);
      int data_columns = 0;
      manager.ForEachTerrainDataColumn(
          [&](glm::ivec3 key)
          {
            Expect(key == column,
                   "data column enumeration retains signed coordinates");
            ++data_columns;
          });
      Expect(data_columns == 1 &&
                 manager.GetResidentTerrainColumnCount() == 1 &&
                 manager.GetResidentColumnCount() == 0,
             "AIR data is counted separately from geometry columns");
      Expect(IsTerrainColumnSaveCandidate(world, column, 319, -64),
             "normal and cooperative save enumeration can retain AIR-only "
             "columns");
      Expect(manager.GetResidentChunkCount() == 0 &&
                 IsTerrainChunkComplete(world, column, 319,
                                        kNoTerrainChunkSlice, -64),
             "full decoded AIR column is complete without geometry");
      Expect(!TerrainColumnNeedsFill(world, column.x * CHUNK_SIZE,
                                     column.z * CHUNK_SIZE, 319, -64),
             "decoded AIR is data, not a procedural generation hole");
      manager.RemoveChunk({column.x, 0, column.z});
      Expect(
          !IsTerrainColumnSaveCandidate(world, column, 319, -64),
          "partial AIR data cannot enter whole-world save/purge enumeration");
      Expect(!IsTerrainChunkComplete(world, column, 319, kNoTerrainChunkSlice,
                                     -64) &&
                 TerrainColumnNeedsFill(world, column.x * CHUNK_SIZE,
                                        column.z * CHUNK_SIZE, 319, -64),
             "one unknown slice breaks AIR column completeness");
      UChunkStreamer partial(world, registry, 1, 0, 319, -64);
      partial.SetMaxUnloadOpsPerFrame(1);
      int unauthorized_saves = 0;
      partial.SetCallbacks(
          nullptr, [&](glm::ivec3) { ++unauthorized_saves; }, nullptr, nullptr);
      partial.SetUnloadColumnCallback([](glm::ivec3, int) { return true; });
      UFrameDeadline::Get().BeginFrame(0);
      partial.UnloadPass({0, -4, 0}, {8, -60, 8}, PlayerCapsule{});
      Expect(unauthorized_saves == 0 &&
                 manager.HasLoadedAirSlice({column.x, -4, column.z}),
             "partial AIR load cannot authorize whole-column save/purge or "
             "lose its owner");
      install(0);
      if (edit)
      {
        const auto cell = glm::ivec3(column.x, -4, column.z) * CHUNK_SIZE;
        world.SetBlock(cell, 8);
        world.SetBlock(cell, BLOCK_AIR);
        Expect(manager.HasChunk({column.x, -4, column.z}) &&
                   manager.GetResidentTerrainColumnCount() == 1 &&
                   manager.GetResidentColumnCount() == 1 &&
                   IsTerrainChunkComplete(world, column, 319,
                                          kNoTerrainChunkSlice, -64),
               "materializing and editing decoded data preserves full-slice "
               "authority");
        const glm::ivec3 root(column.x, -4, column.z);
        *manager.GetChunk(root) = UChunk(root);
        Expect(!manager.HasDecodedTerrainSlice(root) &&
                   !IsTerrainChunkComplete(world, column, 319,
                                           kNoTerrainChunkSlice, -64),
               "a replacement geometry incarnation cannot inherit decoded data "
               "authority");
        manager.RemoveChunk(root);
        install(-4);
        world.SetBlock(cell, 8);
        world.SetBlock(cell, BLOCK_AIR);
      }
      int saved = 0;
      UChunkStreamer streamer(world, registry, 1, 0, 319, -64);
      streamer.SetMaxUnloadOpsPerFrame(1);
      streamer.SetCallbacks(
          nullptr,
          [&](glm::ivec3 key)
          {
            Expect(key == column, "AIR-only save uses the original column key");
            for (int cy = -4; cy <= 19; ++cy)
            {
              const auto snapshot =
                  manager.MakeTerrainSaveSnapshot({column.x, cy, column.z});
              Expect(snapshot && snapshot->IsAirOnly() &&
                         snapshot->GetLightData() == pattern &&
                         snapshot->GetWeatherLastUpdateSec() == 123.125,
                     "all AIR metadata is observable by save before eviction");
            }
            ++saved;
          },
          nullptr, nullptr);
      streamer.SetUnloadColumnCallback([](glm::ivec3, int) { return true; });
      UFrameDeadline::Get().BeginFrame(0);
      streamer.UnloadPass({0, -4, 0}, {8, -60, 8}, PlayerCapsule{});
      Expect(saved == 1 && manager.GetResidentChunkCount() == 0,
             "AIR-only column participates in bounded save and eviction");
      Expect(manager.GetResidentTerrainColumnCount() == 0 &&
                 manager.GetResidentColumnCount() == 0,
             "materialization never double-counts terrain column residency");
      for (int cy = -4; cy <= 19; ++cy)
        Expect(!manager.HasLoadedTerrainSlice({column.x, cy, column.z}) &&
                   !manager.HasDecodedTerrainSlice({column.x, cy, column.z}) &&
                   !manager.GetSectionLightField({column.x, cy, column.z}),
               "AIR-only eviction retires data and field owners");
      streamer.UnloadPass({0, -4, 0}, {8, -60, 8}, PlayerCapsule{});
      Expect(saved == 1, "retired AIR candidate cannot authorize another save");
    }
  tuning.UnloadAmortizeMode = prior;
  UBlockWorld allocated, fields;
  for (int cy = -4; cy <= 19; ++cy)
  {
    allocated.GetChunkManager().EnsureChunk({40, cy, -3});
    fields.GetChunkManager().EnsureSectionLightField({40, cy, -3});
  }
  Expect(!IsTerrainChunkComplete(allocated, {40, 0, -3}, 319,
                                 kNoTerrainChunkSlice, -64) &&
             !IsTerrainChunkComplete(fields, {40, 0, -3}, 319,
                                     kNoTerrainChunkSlice, -64) &&
             fields.GetChunkManager().GetResidentTerrainColumnCount() == 0,
         "empty geometry allocation and field allocation cannot mint decoded "
         "terrain authority");
  allocated.GetChunkManager().Clear();
  Expect(allocated.GetChunkManager().GetResidentTerrainColumnCount() == 0,
         "clear retires the data column counter too");
}

void TestResetForWorldChangeClearsStaleCompletenessCache()
{
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr);
  cutum::UChunkStreamer streamer(world, registry, 1, 0, 319, -64);
  const glm::ivec3 oldCol(2, 0, 10);
  const glm::ivec3 newCol(-3, 0, -4);
  const auto fillColumn = [&](glm::ivec3 col)
  {
    for (int z = 0; z < cutum::CHUNK_SIZE; ++z)
      for (int x = 0; x < cutum::CHUNK_SIZE; ++x)
        world.SetBlock({col.x * cutum::CHUNK_SIZE + x, -64,
                        col.z * cutum::CHUNK_SIZE + z},
                       8);
  };

  // World 1: oldCol is complete, newCol is absent and cached as false.
  fillColumn(oldCol);
  streamer.NotifyChunkCommitted(oldCol);
  Expect(streamer.IsTerrainChunkCompleteCached(oldCol),
         "world 1 complete column cached true");
  Expect(!streamer.IsTerrainChunkCompleteCached(newCol),
         "world 1 absent column cached false");

  // World replacement clears BlockWorld and resets streamer caches.
  const auto revBefore = streamer.GetTerrainEvidenceRevision();
  world.Clear();
  streamer.ResetForWorldChange();
  Expect(streamer.GetTerrainEvidenceRevision() > revBefore,
         "ResetForWorldChange bumps TerrainEvidenceRevision");
  Expect(!streamer.IsTerrainChunkCompleteCached(oldCol),
         "ResetForWorldChange drops stale true entry from previous world");

  // Even if newCol was probed and cached false before cooperative generation
  // completed, MarkPersistedColumnsFromWorld must revalidate against BlockWorld.
  Expect(!streamer.IsTerrainChunkCompleteCached(newCol),
         "newCol cached false before generation");
  fillColumn(newCol);
  streamer.MarkPersistedColumnsFromWorld();
  Expect(streamer.IsTerrainChunkCompleteCached(newCol),
         "MarkPersistedColumnsFromWorld clears stale false and sees new column");
}

int main(int argc,char **argv)
{
  if(argc==3&&std::string(argv[1])=="--terrain-residency-source")
    return cutum::terrain_residency_source_fixture::Run(argv[2]);
  TestResetForWorldChangeClearsStaleCompletenessCache();
  TestBoundedAdmissionUnderSaveVeto();
  TestSynchronousGenerationResidency();
  TestAirOnlyColumnLifecycle();
  TestAirRetiresWithTerrainColumn();
  TestCompletedSaveRevisit();
  TestRetiredUnloadCandidate();
  TestPartialDecodedGeometryCannotAuthorizeUnload();
  cutum::UBlockWorld world;
  cutum::UBlockRegistry registry(nullptr);
  const glm::ivec3 center(-21, 0, 3);
  for (int dz = -1; dz <= 1; ++dz)
    for (int dx = -1; dx <= 1; ++dx)
      for (int z = 0; z < cutum::CHUNK_SIZE; ++z)
        for (int x = 0; x < cutum::CHUNK_SIZE; ++x)
          world.SetBlock({(center.x + dx) * cutum::CHUNK_SIZE + x, -64,
                          (center.z + dz) * cutum::CHUNK_SIZE + z},
                         8);
  cutum::UChunkStreamer streamer(world, registry, 1, 0, 319, -64);
  int disk_requests = 0, async_requests = 0;
  streamer.SetCallbacks(
      [&](glm::ivec3, uint64_t)
      {
        ++disk_requests;
        return cutum::TerrainColumnRead::Absent;
      },
      nullptr, nullptr, nullptr);
  streamer.SetAsyncGeneration(true);
  streamer.SetAsyncCallbacks(
      [&](glm::ivec3, int, uint64_t) { ++async_requests; return true; },
      [&](glm::ivec3 c) { return streamer.IsTerrainChunkCompleteCached(c); });
  for (int dz = -1; dz <= 1; ++dz)
    for (int dx = -1; dx <= 1; ++dx)
      streamer.NotifyChunkCommitted(center + glm::ivec3(dx, 0, dz));
  const glm::ivec3 feet(center.x * cutum::CHUNK_SIZE + 8, -60,
                        center.z * cutum::CHUNK_SIZE + 8);
  const auto resident_count = world.GetChunkManager().GetResidentChunkCount();
  const auto evidence = streamer.GetTerrainEvidenceRevision();
  for (int frame = 0; frame < 32; ++frame)
    streamer.EnsureCollisionChunks(feet);
  Expect(streamer.GetTerrainEvidenceRevision() == evidence,
         "unchanged collision queries preserve known-air light validation");
  Expect(disk_requests == 0 && async_requests == 0,
         "repeated collision checks must not reload complete low columns");
  Expect(!world.GetChunkManager().HasChunk(center) &&
             world.GetChunkManager().GetResidentChunkCount() == resident_count,
         "ready checks must not materialize y=0 or sky geometry");

  world.SetBlock(
      {center.x * cutum::CHUNK_SIZE, -64, center.z * cutum::CHUNK_SIZE},
      cutum::BLOCK_AIR);
  streamer.NotifyChunkCommitted(center);
  streamer.EnsureCollisionChunks(feet);
  Expect(disk_requests == 0 && async_requests == 0,
         "digging a known floor must not reload over the player's edit");
  Expect(world.GetBlock({center.x * cutum::CHUNK_SIZE, -64,
                         center.z * cutum::CHUNK_SIZE}) == cutum::BLOCK_AIR,
         "collision readiness preserves the edited floor");
  disk_requests = async_requests = 0;
  world.GetChunkManager().RemoveChunk({center.x, -4, center.z});
  streamer.NotifyChunkCommitted(center);
  streamer.EnsureCollisionChunks(feet);
  Expect(disk_requests > 0 && async_requests > 0,
         "an evicted low column must request reload");
  cutum::UBlockWorld partial_world;
  partial_world.SetBlock(
      {center.x * cutum::CHUNK_SIZE, -64, center.z * cutum::CHUNK_SIZE}, 8);
  cutum::UChunkStreamer partial(partial_world, registry, 1, 0, 319, -64);
  disk_requests = async_requests = 0;
  partial.SetCallbacks(
      [&](glm::ivec3 c, uint64_t)
      {
        disk_requests += c == center ? 1 : 0;
        return cutum::TerrainColumnRead::Absent;
      },
      nullptr, nullptr, nullptr);
  partial.SetAsyncGeneration(true);
  partial.SetAsyncCallbacks(
      [&](glm::ivec3 c, int, uint64_t)
      { async_requests += c == center ? 1 : 0; return true; },
      [&](glm::ivec3 c) { return partial.IsTerrainChunkCompleteCached(c); });
  partial.NotifyChunkCommitted(center);
  partial.EnsureCollisionChunks(feet);
  Expect(disk_requests > 0 && async_requests > 0,
         "a never-completed partial column still requests its missing data");
  std::cout << "chunk_streamer_committed_column_test: OK\n";
}
