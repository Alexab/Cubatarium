#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

void TestDenseAirMeshCapture(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  for (const auto root : {glm::ivec3(1, -4, 3), glm::ivec3(1, 1, 3)})
    for (int axis = 0; axis < 3; ++axis)
      for (int sign : {-1, 1})
      {
        glm::ivec3 offset(0);
        offset[axis] = sign;
        const auto air_coord = root + offset;
        if (air_coord.y < -4)
          continue;
        UBlockWorld world;
        auto profile = world.GetVerticalProfile();
        profile.MinY = -64;
        profile.MaxY = 319;
        world.SetVerticalProfile(profile);
        world.SetBlock(root * CHUNK_SIZE + glm::ivec3(8, 15, 8), kStone);
        UChunk legacy(air_coord);
        std::array<uint8_t, CHUNK_VOLUME> light;
        light.fill(0x53);
        legacy.ReplaceLightData(light);
        legacy.SetWeatherState(.5f, 123.125);
        UBinaryChunkSerializer serializer;
        const auto bytes = serializer.Serialize(air_coord, legacy, registry);
        const auto decoded =
            serializer.Deserialize(bytes.bytes, air_coord, registry);
        const auto air = decoded.GetDecodedAirSlice(air_coord);
        auto &manager = world.GetChunkManager();
        const ChunkGenerationToken token{{air_coord.x, 0, air_coord.z}, 0};
        Expect(air && manager.InstallLoadedAirSlice(*air, token, 0, false) &&
                   !manager.HasChunk(air_coord) &&
                   world.IsKnownAbsentAirChunk(air_coord),
               "dense decoded AIR fixture has explicit empty geometry without "
               "a holder");
        Expect(!ChunkMeshSnapshot::IsAbsentOpenSkyChunk(world, air_coord),
               "loaded internal AIR does not imply open sky illumination");
        const auto snapshot = ChunkMeshSnapshot::Capture(
            world, root, 7, nullptr, nullptr, MeshLightInputs::PhysicalField);
        Expect(snapshot.inputStampsValid && snapshot.InputsStillValid(world),
               "new geometry capture with dense loaded AIR must be immediately "
               "current");
        const unsigned face = axis * 2 + (sign > 0 ? 1 : 0);
        Expect((snapshot.boundaryOverlay.missingNeighborFaces & (1u << face)) ==
                   0,
               "explicit loaded AIR is not unknown shell debt");
        UMeshCaptureStore store;
        store.SetLightInputsPolicy(MeshLightInputs::PhysicalField);
        Expect(store.CaptureAndStore(world, root, 7) &&
                   store.TryGet(world, root, 7) && store.TryGet(world, root, 7),
               "dense AIR geometry capture survives real commit and repeated "
               "cache lookup");
        const auto baked = ChunkMeshSnapshot::Capture(world, root, 7);
        const unsigned light_offset =
            (offset.y + 1) * 9 + (offset.z + 1) * 3 + offset.x + 1;
        Expect((baked.openSkyAbsentMask & (1u << light_offset)) == 0,
               "geometry AIR proof must not enable legacy sky15 fallback");
        manager.RemoveChunk(air_coord);
        Expect(!snapshot.InputsStillValid(world) &&
                   !store.TryGet(world, root, 7),
               "AIR retirement invalidates captured known-empty dependencies");
        manager.EnsureSectionLightField(air_coord);
        Expect(!ChunkMeshSnapshot::IsKnownAirAbsentFaceNeighbor(
                   world, air_coord, axis, sign),
               "field allocation alone cannot certify mesh AIR boundary");
        const auto unknown = ChunkMeshSnapshot::Capture(
            world, root, 7, nullptr, nullptr, MeshLightInputs::PhysicalField);
        Expect(unknown.InputsStillValid(world) &&
                   (unknown.boundaryOverlay.missingNeighborFaces &
                    (1u << face)) != 0,
               "unknown shell remains explicitly unknown and self-consistent");
      }
}

void
TestPhysicalCaptureOwnership(cutum::UBlockRegistry &registry,
                             const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.SetBlock({8, 8, 8}, kStone);
  UMeshCaptureStore store;
  const auto epoch = store.WorldEpoch();
  const auto original_generation = store.CapturePolicyGeneration();
  auto baked = store.CaptureAndStore(world, root, 7);
  Expect(baked.has_value(), "capture policy initial owned capture");
  Expect(store.SetLightInputsPolicy(MeshLightInputs::PhysicalField) &&
             store.Size() == 0 && store.WorldEpoch() == epoch &&
             store.CapturePolicyGeneration() != original_generation,
         "capture policy change clears captures without changing world epoch");
  const MeshCaptureToken token{epoch, 7, 1, store.LightInputsPolicy(),
                               store.CapturePolicyGeneration()};
  auto band = world.ReadChunkBandForCapture(root, token);
  Expect(band && band->lightInputs == MeshLightInputs::PhysicalField &&
             band->sourceWorldEpoch == epoch &&
             band->sourceCaptureGeneration == token.capture_policy_generation,
         "world band records actual capture policy and generation");
  auto deps = BuildMeshCaptureDependencyStamp(world, root, 7, registry,
                                              token.light_inputs,
                                              token.capture_policy_generation);
  Expect(store.TryCommit(root, 7, epoch, *band, &deps),
         "current physical band commits with matching dependency owner");
  const auto stable_generation = store.CapturePolicyGeneration();
  Expect(!store.SetLightInputsPolicy(MeshLightInputs::PhysicalField) &&
             store.CapturePolicyGeneration() == stable_generation &&
             store.Size() == 1,
         "repeated capture policy preserves cached capture and generation");
  auto *chunk = world.GetChunkManager().GetChunk(root);
  chunk->SetLightLocal({8, 9, 8}, 15, 4);
  auto current_deps = BuildMeshCaptureDependencyStamp(
      world, root, 7, registry, token.light_inputs,
      token.capture_policy_generation);
  Expect(CaptureDependencyStillValid(deps, current_deps) &&
             deps.Matches(current_deps) && store.TryGet(world, root, 7),
         "physical capture owner survives actual field mutation");
  auto wrong_deps = deps;
  ++wrong_deps.capture_policy_generation;
  Expect(!store.TryCommit(root, 7, epoch, *band, &wrong_deps) &&
             !CaptureDependencyStillValid(deps, wrong_deps) &&
             !deps.Matches(wrong_deps),
         "capture dependency generation rejects obsolete owner");
  wrong_deps = deps;
  wrong_deps.mesh_light_inputs = MeshLightInputs::Baked;
  Expect(!store.TryCommit(root, 7, epoch, *band, &wrong_deps) &&
             !CaptureDependencyStillValid(deps, wrong_deps),
         "capture dependency policy rejects incompatible inputs");
  const auto refreshed = store.RefreshIncrementalShell(world, root, 7, 0x3f);
  Expect(refreshed &&
             refreshed->lightInputs == MeshLightInputs::PhysicalField &&
             std::none_of(refreshed->inputStamps.begin(),
                          refreshed->inputStamps.end(),
                          [](const auto &stamp) { return stamp.readsLight; }),
         "physical shell refresh preserves geometry-only stamps");
  world.SetBlock({8, 8, 8}, BLOCK_AIR);
  Expect(!store.TryGet(world, root, 7),
         "physical capture owner still rejects actual geometry mutation");
  store.SetLightInputsPolicy(MeshLightInputs::Baked);
  Expect(!store.TryCommit(root, 7, epoch, *baked),
         "capture policy ABA rejects old same-mode owned result");
  store.SetLightInputsPolicy(MeshLightInputs::PhysicalField);
  Expect(!store.TryCommit(root, 7, epoch, *band, &deps),
         "physical capture policy ABA rejects old owned result");
  auto unowned = ChunkMeshSnapshot::Capture(world, root, 7, nullptr, nullptr,
                                            MeshLightInputs::PhysicalField);
  auto partial_owner = unowned;
  partial_owner.sourceWorldEpoch = epoch;
  Expect(!store.TryCommit(root, 7, epoch, partial_owner),
         "capture with missing policy generation cannot be rebound");
  Expect(store.TryCommit(root, 7, epoch, unowned),
         "explicit unowned raw capture can be adopted by current owner");
  auto invalid_token = token;
  invalid_token.capture_policy_generation = 0;
  Expect(!world.ReadChunkBandForCapture(root, invalid_token),
         "world band rejects missing capture policy generation");
}

void TestMeshResultCaptureOwnership(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (const auto policy :
       {MeshLightInputs::Baked, MeshLightInputs::PhysicalField})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({8, 8, 8}, kStone);
    const glm::ivec3 root(0);
    UChunkMeshCache cache;
    cache.MarkDirtyPriority(root);
    auto &store = cache.GetCaptureStore();
    store.SetLightInputsPolicy(policy);
    const auto revision = cache.GetChunkMeshRevision(root);
    const auto captured = store.CaptureAndStore(world, root, revision);
    Expect(bool(captured),
           "mesh policy fixture captures actual owned geometry");
    UAsyncMeshBuilder builder(1);
    Expect(builder.Enqueue(*captured, registry) &&
               builder.WaitIdleFor(std::chrono::seconds(5)),
           "actual mesh worker completes versioned capture");
    auto results = builder.DrainCompleted(1);
    Expect(results.size() == 1 && results[0].lightInputs == policy &&
               results[0].sourceCaptureGeneration ==
                   captured->sourceCaptureGeneration &&
               results[0].sourceWorldEpoch == captured->sourceWorldEpoch,
           "actual mesh worker preserves original capture policy generation");
    store.SetLightInputsPolicy(policy == MeshLightInputs::Baked
                                   ? MeshLightInputs::PhysicalField
                                   : MeshLightInputs::Baked);
    store.SetLightInputsPolicy(policy);
    const auto replacement = store.CaptureAndStore(world, root, revision);
    Expect(
        replacement && replacement->sourceCaptureGeneration !=
                           captured->sourceCaptureGeneration,
        "replacement capture has a new generation with same source revision");
    ChunkMeshCaptureAdmissionTestAccess::TrackSource(cache, root, revision);
    ChunkMeshCaptureAdmissionTestAccess::Apply(cache, world, registry,
                                               std::move(results[0]));
    Expect(cache.GetPublishCount(root) == 0 &&
               ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, root,
                                                                 revision) &&
               store.TryGet(world, root, revision),
           "obsolete mesh result cannot publish or erase replacement capture "
           "owner");
    if (policy == MeshLightInputs::PhysicalField)
    {
      Expect(builder.Enqueue(*replacement, registry) &&
                 builder.WaitIdleFor(std::chrono::seconds(5)),
             "unsupported receiver fixture builds actual current physical "
             "geometry");
      auto unsupported = builder.DrainCompleted(1);
      Expect(unsupported.size() == 1,
             "unsupported receiver gets actual worker result");
      ChunkMeshCaptureAdmissionTestAccess::Apply(cache, world, registry,
                                                 std::move(unsupported[0]));
      Expect(cache.GetPublishCount(root) == 0 &&
                 ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, root,
                                                                   revision),
             "physical mesh cannot publish through a receiver without field "
             "support");
    }
  }
}

void
TestPhysicalGeometryCapture(cutum::UBlockRegistry &registry,
                            const cutum::UBlockDefinitionStorage *definitions,
                            bool use_gpu)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.GetChunkManager().EnsureChunk({1, 1, 1});
  for (int z = 4; z <= 11; ++z)
    for (int x = 4; x <= 11; ++x)
      world.SetBlock({x, 4, z}, kStone);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto capture = [&](MeshLightInputs policy)
  {
    return ChunkMeshSnapshot::Capture(world, root, 7, nullptr, nullptr, policy);
  };
  auto physical = capture(MeshLightInputs::PhysicalField);
  const auto baked = capture(MeshLightInputs::Baked);
  Expect(physical.lightInputs == MeshLightInputs::PhysicalField &&
             !physical.renderLight && !physical.certifiedPaddedLight &&
             physical.openSkyAbsentMask == 0 &&
             std::all_of(physical.paddedLight.begin(),
                         physical.paddedLight.end(),
                         [](uint8_t value) { return value == 0; }),
         "physical geometry capture owns no baked halo or field proof");
  for (size_t n = 0; n < physical.inputStamps.size(); ++n)
    Expect(!physical.inputStamps[n].readsLight &&
               physical.inputStamps[n].readsContent == (n < 7) &&
               physical.inputStamps[n].light == 0 &&
               physical.inputStamps[n].lightIncarnation == 0,
           "physical geometry capture stamps only its seven geometric inputs");
  const auto canonical = [](const std::vector<GreedyQuad> &quads)
  {
    std::vector<std::array<int, 11>> keys;
    for (const auto &q : quads)
      keys.push_back({q.axis, q.faceSign, q.slice, q.u, q.v, q.width, q.height,
                      q.Id, q.FluidPacked, q.FluidSurface, q.LightPacked});
    std::sort(keys.begin(), keys.end());
    return keys;
  };
  // Waterlogged plants must preserve the same exposed faces, merge boundaries
  // and packed fluid levels for both kinds of mesh lighting.
  if (!use_gpu)
  {
    UBlockWorld mixed;
    mixed.SetFluidDefinitions(definitions);
    mixed.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    constexpr BlockId ids[] = {kStone, kSolidGlass, kWater, kSolidCutout,
                               kTransparentCutout, kTallGrass, kCubeLiquid,
                               kSolidCross, kCutoutLeaves, BLOCK_AIR};
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int y = 0; y < CHUNK_SIZE; ++y)
        for (int x = 0; x < CHUNK_SIZE; ++x)
        {
          const glm::ivec3 pos(x, y, z);
          const auto id = y < 5 ? kStone : y < 11 ? kWater :
                          ids[(x + 3 * z + 7 * y) % std::size(ids)];
          mixed.SetBlock(pos, id);
          if (id == kTallGrass)
            mixed.SetFluidState(pos, FluidCellState::Source().WithKind(FluidKind::Water));
        }
    for (const auto policy : {MeshLightInputs::PhysicalField, MeshLightInputs::Baked})
    {
      const auto input = ChunkMeshSnapshot::Capture(mixed, root, 11, nullptr, nullptr, policy);
      Expect(registry.IsFluidPermeable(kTallGrass) &&
                 std::any_of(input.fluid_packed.begin(), input.fluid_packed.end(),
                             [](uint8_t v) { return FluidCellHasActiveFluid(v); }),
             "mixed section has a fluid-bearing permeable material");
      const auto expected = UGreedyMesher::BuildChunkMesh(input, registry, nullptr);
      const auto build = [&]() { return UGreedyMesher::BuildChunkMesh(input, registry, catalog.get()); };
      Expect(!expected.empty() && canonical(build()) == canonical(expected),
             "mixed face materials match uncached geometry, fluids and light");
      if (std::getenv("CUBA_TEST_TIME_MESH_MATERIALS"))
      {
        std::cout << "ordered_wet_faces=" << static_cast<int>(policy);
        for (const auto &q : build())
          std::cout << ' ' << q.axis << ',' << q.faceSign << ',' << q.slice << ','
                    << q.u << ',' << q.v << ',' << q.width << ',' << q.height << ','
                    << q.Id << ',' << int(q.FluidPacked) << ',' << int(q.FluidSurface)
                    << ',' << int(q.LightPacked);
        std::cout << std::endl;
      }
      if (policy == MeshLightInputs::PhysicalField && std::getenv("CUBA_TEST_TIME_MESH_MATERIALS"))
        for (int sample = 0; sample < 5; ++sample)
        {
          const auto start = std::chrono::steady_clock::now();
          for (int i = 0; i < 24; ++i)
            Expect(build().size() == expected.size(), "stable mixed mesh size");
          const auto elapsed = std::chrono::steady_clock::now() - start;
          std::cout << "mesh_materials_24_us="
                    << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                    << std::endl;
        }
    }
  }
  const auto before =
      UGreedyMesher::BuildChunkMesh(physical, registry, catalog.get());
  Expect(before.size() == 6, "physical slab has six merged geometric surfaces");
  auto *chunk = world.GetChunkManager().GetChunk(root);
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        chunk->SetLightLocal({x, y, z}, (x + z) % 2 ? 15 : 2, y % 3);
  auto changed = capture(MeshLightInputs::PhysicalField);
  Expect(
      physical.InputsStillValid(world) && !baked.InputsStillValid(world) &&
          canonical(UGreedyMesher::BuildChunkMesh(
              changed, registry, catalog.get())) == canonical(before),
      "light mutation preserves physical geometry validity and merge layout");
  const auto changed_baked = capture(MeshLightInputs::Baked);
  Expect(UGreedyMesher::BuildChunkMesh(changed_baked, registry, catalog.get())
                 .size() > before.size(),
         "baked compatibility reader still splits faces by light");
  world.GetChunkManager().GetChunk({1, 1, 1})->SetLightLocal({0, 0, 0}, 0, 14);
  Expect(physical.InputsStillValid(world) &&
             !changed_baked.InputsStillValid(world),
         "diagonal field changes do not invalidate physical geometry");
  changed.light_packed.fill(255);
  changed.paddedLight.fill(255);
  changed.openSkyAbsentMask = ~uint32_t{0};
  Expect(canonical(UGreedyMesher::BuildChunkMesh(
             changed, registry, catalog.get())) == canonical(before) &&
             canonical(MergeOpaqueQuadsStrict(ExtractOpaqueFacesCpu(
                 changed, registry))) == canonical(before),
         "physical CPU and GPU-host merges ignore all historical baked bytes");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  if (use_gpu)
  {
    TestGpuBatchStorage(changed, registry, catalog.get());
    TestDenseGpuBatchReadback(registry, definitions);
    TestGpuBatchDeliveryRetry(registry, definitions);
    UGpuGreedyMesher gpu;
    std::vector<GreedyMeshBatch> batches;
    Expect(gpu.TryExtractOpaqueToBatches(changed, registry, root, batches,
                                         false, true, catalog.get()),
           "physical geometry exercises actual GPU greedy vertex emission");
    size_t indices = 0;
    for (const auto &batch : batches)
    {
      indices += batch.indices.size();
      for (const auto &vertex : batch.vertices)
        Expect(vertex.skyLight == 0 && vertex.blockLight == 0,
               "physical GPU vertex emission does not bake historical light");
    }
    Expect(indices == 36,
           "physical GPU vertex emitter preserves six rectangles");
    UGpuMeshPipeline pipeline;
    Expect(pipeline.Init(1),
           "physical geometry initializes actual packed pipeline");
    const int slot = pipeline.GetAllocator().AllocateStagingSlot(false);
    UGpuMeshPipeline::GpuApplyTicket ticket;
    Expect(slot >= 0 && pipeline.KickComputePasses(changed, registry, root,
                                                   slot, ticket, catalog.get()),
           "physical geometry dispatches actual packed compute");
    glFinish();
    Expect(pipeline.TryCompleteCountersAndEmit(ticket, registry, 0) ==
               UGpuMeshPipeline::GpuFinishStatus::Ready,
           "physical packed counters and emission complete");
    glFinish();
    uint32_t count = 0;
    bool dark = false, lit = false;
    std::vector<GpuBlockDrawRange> ranges;
    Expect(
        pipeline.TryFinishComputePasses(ticket, registry, count, &ranges, &dark,
                                        &lit, 0) ==
                UGpuMeshPipeline::GpuFinishStatus::Ready &&
            count == 6 && !lit,
        "physical packed geometry ignores historical center and padded light");
    pipeline.GetAllocator().ReleaseStagingSlot(ticket.slotKey);
    Expect(glGetError() == GL_NO_ERROR,
           "physical geometry GPU paths have no GL errors");
  }
#else
  (void)use_gpu;
#endif
  world.SetBlock({5, 5, 5}, kStone);
  Expect(!physical.InputsStillValid(world),
         "physical geometry rejects real content edits");
  const auto current = capture(MeshLightInputs::PhysicalField);
  auto profile = world.GetVerticalProfile();
  ++profile.SeaLevelY;
  world.SetVerticalProfile(profile);
  Expect(!current.InputsStillValid(world),
         "physical geometry rejects profile identity changes");
  UBlockWorld seam;
  seam.SetFluidDefinitions(definitions);
  seam.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  seam.SetBlock({15, 8, 8}, kStone);
  seam.SetBlock({16, 8, 8}, kStone);
  const auto ordinary = ChunkMeshSnapshot::Capture(
      seam, root, 7, nullptr, nullptr, MeshLightInputs::PhysicalField);
  const auto hidden_peer = ChunkMeshSnapshot::Capture(
      seam, root, 7, +[](void *, glm::ivec3) { return false; }, nullptr,
      MeshLightInputs::PhysicalField);
  Expect(canonical(UGreedyMesher::BuildChunkMesh(ordinary, registry,
                                                 catalog.get())) ==
                 canonical(UGreedyMesher::BuildChunkMesh(hidden_peer, registry,
                                                         catalog.get())) &&
             UGreedyMesher::BuildChunkMesh(hidden_peer, registry, catalog.get())
                     .size() == 5,
         "physical geometry depends on stored neighbor content rather than "
         "peer visibility");
}

void TestNoDrawPhysicalResourceAdmission(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const glm::ivec3 root(0);
  for (const bool hidden : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.GetChunkManager().EnsureChunk(root);
    if (hidden)
      for (auto coord : std::vector<glm::ivec3>{root,
                                                {-1, 0, 0},
                                                {1, 0, 0},
                                                {0, -1, 0},
                                                {0, 1, 0},
                                                {0, 0, -1},
                                                {0, 0, 1}})
        for (int z = 0; z < CHUNK_SIZE; ++z)
          for (int y = 0; y < CHUNK_SIZE; ++y)
            for (int x = 0; x < CHUNK_SIZE; ++x)
              world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(x, y, z), kStone);
    const auto proof =
        UGreedyMesher::CaptureNoSurface(world, root, registry, catalog);
    Expect(bool(proof),
           "actual AIR/hidden-solid geometry obtains private NoSurface proof");
    Expect(!world.HasCompleteLightSamplingCalculation(root, catalog),
           "NoDraw fixture has no physical light completion");
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    int callbacks = 0;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t, const SectionGeometryRenderInputs &,
            const SectionRenderLightSnapshot &)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          ++callbacks;
          return {};
        });
    auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, snapshot, registry),
           "empty-looking data without private geometry proof cannot skip "
           "physical resource admission");
    Expect(ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, snapshot, registry, &*proof),
           "private NoSurface proof admits no-draw geometry without a light "
           "resource");
    auto stale = snapshot;
    stale.sourceWorldEpoch = 0;
    Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, stale, registry, &*proof),
           "NoDraw cannot bypass missing source epoch");
    cache.GetRenderDemandStore().RequestLightSample(
        root, cache.GetCaptureStore().WorldEpoch(), 5, 8);
    cache.RebuildChunkImmediate(world, registry, root);
    Expect(
        cache.GetRenderDemandStore().HasLightSampleDemand(
            root, cache.GetCaptureStore().WorldEpoch(), 5),
        "NoDraw publication preserves an active physical point consumer lease");
    Expect(cache.GetPublishedGeometryRenderInputs(root).has_value() &&
               !cache.GetPublishedRenderLightBinding(root) &&
               !cache.GetPublishedRenderLightSnapshot(root) &&
               !cache.HasDrawableGreedyMesh(root) && callbacks == 0,
           "synchronous NoDraw publication allocates no light and publishes no "
           "triangles");
    const auto old_epoch = snapshot.sourceWorldEpoch;
    cache.GetCaptureStore().BumpWorldEpoch();
    Expect(cache.GetCaptureStore().WorldEpoch() != old_epoch &&
               !ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                   cache, world, snapshot, registry, &*proof),
           "private NoDraw evidence cannot revive a previous world epoch");
    UChunkMeshCache packed;
    packed.SetRenderSettings(settings);
    packed.SetPrepareRenderLightFn(
        [&](uint64_t, const SectionGeometryRenderInputs &,
            const SectionRenderLightSnapshot &)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          ++callbacks;
          return {};
        });
    packed.MarkDirtyPriority(root);
    const auto packed_snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(packed, world, root);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
               packed, world, registry, packed_snapshot) &&
               callbacks == 0 && !packed.GetPublishedRenderLightBinding(root),
           "packed zero-quad admission independently verifies actual NoSurface "
           "without allocating light");
    Expect(!world.HasCompleteLightSamplingCalculation(root, catalog),
           "NoDraw publication never certifies a physical field");
    const auto *record = cache.GetRenderDemandStore().Find(root);
    Expect(!record || !record->has_settled_light,
           "NoDraw publication cannot fabricate light settlement");
    snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    auto wrong_geometry = snapshot;
    ++wrong_geometry.inputStamps[0].content;
    Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, wrong_geometry, registry, &*proof),
           "NoDraw proof must match exact seven geometry stamps");
    if (hidden)
    {
      UChunkMeshCache asynchronous;
      settings.AsyncMeshing = true;
      asynchronous.SetRenderSettings(settings);
      asynchronous.SetMeshRebuildFocus(root, 4, 1);
      asynchronous.SetPrepareRenderLightFn(
          [&](uint64_t, const SectionGeometryRenderInputs &,
              const SectionRenderLightSnapshot &)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            ++callbacks;
            return {};
          });
      asynchronous.MarkDirtyPriority(root);
      Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                 asynchronous, world, root,
                 asynchronous.GetChunkMeshRevision(root))
                 .has_value(),
             "hidden NoDraw fixture captures owned async inputs");
      const auto scheduled = asynchronous.RebuildDirtyChunksWithStats(
          world, registry, 0, 1, false, 0);
      Expect(scheduled.Scheduled == 1 &&
                 asynchronous.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "actual async hidden-solid mesh job completes");
      asynchronous.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      Expect(asynchronous.GetPublishedGeometryRenderInputs(root).has_value() &&
                 !asynchronous.GetPublishedRenderLightBinding(root) &&
                 callbacks == 0,
             "actual async NoDraw publication needs no physical allocation "
             "callback");
    }
    world.SetBlock({4, 4, 4}, hidden ? BLOCK_AIR : kStone);
    auto changed =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
               cache, world, changed, registry, &*proof),
           "old NoDraw proof rejects a changed exposed surface");
  }
  for (const BlockId block : {kStone, kTallGrass, kSolidCutout, kWater})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({4, 4, 4}, block);
    Expect(!UGreedyMesher::CaptureNoSurface(world, root, registry, catalog),
           "visible cube sprite cutout and fluid cannot claim NoSurface");
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetPrepareRenderLightFn(
        [](uint64_t, const SectionGeometryRenderInputs &,
           const SectionRenderLightSnapshot &)
            -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
    cache.RebuildChunkImmediate(world, registry, root);
    Expect(!cache.GetPublishedGeometryRenderInputs(root) &&
               cache.GetGeometryAwaitingLightCount() == 1 &&
               cache.HasInflightMeshBuild(root) &&
               !cache.IsChunkMeshDirty(root),
           "drawable source without computed light retains completed geometry");
  }
  UBlockWorld unknown;
  unknown.SetFluidDefinitions(definitions);
  unknown.GetChunkManager().EnsureChunk(root);
  Expect(!UGreedyMesher::CaptureNoSurface(unknown, root, registry, catalog),
         "unknown neighbors cannot certify absent surfaces");
}

void TestCachedPreviewAfterProofOnlyCompletion(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(
      static_cast<uint64_t>(LightingMode::Full));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.SetBlock({4, 4, 4}, kStone);
  for (int x = -16; x < 32; ++x)
    for (int z = -16; z < 32; ++z)
      world.SetBlock({x, 31, z}, kStone);
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                         .Compute(registry);
  Expect(field.inputs_complete && field.chunks.size() == 1 &&
             field.chunks[0].padded_light,
         "proof-only cache fixture computes a real complete physical field");
  world.GetChunkManager().ReplaceComputedSectionLightVolume(
      root, *field.chunks[0].padded_light, true, true);
  Expect(!world.CaptureRenderLightSnapshot(root),
         "installed light bytes alone do not establish render proof");
  UMeshCaptureStore store;
  UMeshCaptureStore shell_store;
  Expect(shell_store.CaptureAndStore(world, root, 7).has_value(),
         "incremental shell fixture retains an unverified capture");
  const auto before = store.CaptureAndStore(world, root, 7);
  Expect(before && !before->certifiedPaddedLight && !before->renderLight &&
             before->provisionalLightPreview,
         "real unverified zero field is cached as provisional");
  Expect(store.TryGet(world, root, 7).has_value(),
         "unfinished proof does not force repeated capture");
  const auto stamp_before = world.CaptureInputStamp(root, true, true);
  Expect(
      world.RecordLightCalculation(
          field, registry.GetDefinitionsCatalogSnapshot()) == 1 &&
          world.CaptureRenderLightSnapshot(root),
      "recording completed calculation makes physical render proof available");
  const auto stamp_after = world.CaptureInputStamp(root, true, true);
  Expect(stamp_before.light == stamp_after.light &&
             stamp_before.lightIncarnation == stamp_after.lightIncarnation &&
             before->InputsStillValid(world),
         "proof-only completion leaves raw field stamps and captured inputs "
         "unchanged");
  const auto hit = store.TryGet(world, root, 7);
  Expect(
      !hit || (hit->certifiedPaddedLight && hit->renderLight &&
               !hit->provisionalLightPreview),
      "cached provisional snapshot cannot survive proof-only light completion");
  const auto refreshed = hit ? hit : store.CaptureAndStore(world, root, 7);
  Expect(refreshed && refreshed->certifiedPaddedLight &&
             refreshed->renderLight && !refreshed->provisionalLightPreview &&
             refreshed->sourceRevision == 7 &&
             refreshed->sourceWorldEpoch == store.WorldEpoch() &&
             refreshed->renderLight->MatchesGeometry(
                 refreshed->GeometryRenderInputs(
                     registry.GetDefinitionsCatalogSnapshot())),
         "recapture preserves source epoch and geometry with the real "
         "completed field");
  const auto shell = shell_store.RefreshIncrementalShell(world, root, 7, 1);
  Expect(shell && shell->renderLight && shell->certifiedPaddedLight &&
             !shell->provisionalLightPreview &&
             shell->sourceWorldEpoch == shell_store.WorldEpoch(),
         "incremental shell refresh also replaces proof-only stale preview");
  const auto evictions = store.StaleEntryEvictions();
  Expect(store.TryGet(world, root, 7).has_value() &&
             store.StaleEntryEvictions() == evictions,
         "completed immutable capture remains reusable");
}

void TestUnknownGeometryDefersPhysicalBuild(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 root(0), missing(1, 0, 0);
  for (const bool asynchronous : {false, true})
    for (const bool reserved_remesh : {false, true})
      for (const bool neighbor_pressure : {false, true})
        for (const bool legacy_light_deferred : {false, true})
        {
          UBlockWorld world;
          world.SetFluidDefinitions(definitions);
          world.SetLightingConfigurationIdentity(
              static_cast<uint64_t>(LightingMode::Full));
          world.SetKnownOpenSkyAbsentQuery([&](glm::ivec3 coord)
                                           { return coord != missing; });
          world.SetBlock({15, 8, 8}, kStone);
          CountingPhysicalMesher mesher;
          UChunkMeshCache cache;
          auto settings = MakeFrustumMeshSettings();
          settings.AsyncMeshing = asynchronous;
          settings.FrustumCulling = false;
          cache.SetRenderSettings(settings);
          cache.SetMesherBackend(&mesher);
          if (!legacy_light_deferred)
            cache.SetMeshRebuildFocus(root, 4, 1);
          cache.SetDeferMeshUntilLitFn([legacy_light_deferred](glm::ivec3)
                                       { return legacy_light_deferred; });
          cache.SetPrepareRenderLightFn(
              [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                 const SectionRenderLightSnapshot &light)
              {
                auto binding = std::make_shared<TestRenderLightBinding>(
                    epoch, geometry, light);
                binding->refreshable = true;
                return binding;
              });
          if (legacy_light_deferred)
          {
            cache.SetOnSoftDeferHeldFn([](glm::ivec3) {});
            cache.MarkDirtyPriority(root);
            cache.HoldSoftDeferFirstMesh(root);
            Expect(cache.IsSoftDeferHeld(root),
                   "fixture starts with a legacy light-held first-mesh owner");
            cache.PrefetchMeshCapture(world, root, &registry);
            Expect(!cache.IsSoftDeferHeld(root) && cache.IsChunkMeshDirty(root),
                   "physical policy transfers legacy held target to geometry "
                   "work");
          }
          cache.MarkDirtyPriority(root);
          const auto revision = cache.GetChunkMeshRevision(root);
          for (int tick = 0; tick < 4; ++tick)
            cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
          if (mesher.BuildsFor(root) != 0 || !cache.IsChunkMeshDirty(root) ||
              cache.HasInflightMeshBuild(root) ||
              cache.GetChunkMeshRevision(root) != revision)
            std::cerr << "unknown geometry fixture async=" << asynchronous
                      << " legacy_deferred=" << legacy_light_deferred
                      << " builds=" << mesher.BuildsFor(root)
                      << " dirty=" << cache.IsChunkMeshDirty(root)
                      << " inflight=" << cache.HasInflightMeshBuild(root)
                      << " revision=" << cache.GetChunkMeshRevision(root)
                      << " expected_revision=" << revision << '\n';
          Expect(cache.GetCaptureStore().LightInputsPolicy() ==
                         MeshLightInputs::PhysicalField &&
                     mesher.BuildsFor(root) == 0 &&
                     cache.IsChunkMeshDirty(root) &&
                     !cache.HasInflightMeshBuild(root) &&
                     cache.GetPublishCount(root) == 0 &&
                     cache.GetChunkMeshRevision(root) == revision,
                 "unknown physical geometry keeps one queued target without "
                 "doomed "
                 "builds");
          world.SetBlock({16, 8, 8}, kStone);
          cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
          Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                 "new resident geometry finishes actual worker");
          cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
          Expect(mesher.BuildsFor(root) == 1 &&
                     cache.IsGeometryAwaitingLight(root) &&
                     cache.GetPublishCount(root) == 0 &&
                     cache.GetChunkMeshRevision(root) == revision,
                 "data completion builds original target once before light is "
                 "calculated");
          Expect(
              cache.NeedsPhysicalFieldInputColumn({1, 0, 1}) &&
                  cache.NeedsPhysicalFieldInputColumn({-1, 0, -1}) &&
                  !cache.NeedsPhysicalFieldInputColumn({2, 0, 0}) &&
                  !cache.NeedsPhysicalFieldInputColumn({0, 1, 0}),
              "current first-publication field owner prioritizes exactly its "
              "horizontal data halo");
          RelightJobSpec spec;
          spec.min_world_y = world.GetVerticalProfile().MinY;
          spec.max_world_y = world.GetVerticalProfile().MaxY;
          const auto field =
              UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                  .Compute(registry);
          Expect(field.inputs_complete && field.chunks.size() == 1,
                 "resolved geometry supplies actual complete physical "
                 "calculation");
          world.GetChunkManager().ReplaceComputedSectionLightVolume(
              root, *field.chunks[0].padded_light, true, true);
          Expect(world.RecordLightCalculation(
                     field, registry.GetDefinitionsCatalogSnapshot()) == 1,
                 "resolved data installs actual private field proof");
          const auto *chunk = world.GetChunkManager().GetChunk(root);
          const auto epoch = cache.GetCaptureStore().WorldEpoch();
          cache.GetRenderDemandStore().NoteDemand(
              root, revision, chunk->GetLightFieldRevision(), 0, 1.0, epoch,
              chunk->GetIncarnation());
          cache.GetRenderDemandStore().NoteLightCalculationSettled(
              root, epoch, chunk->GetIncarnation(),
              chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
          cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
          Expect(
              mesher.BuildsFor(root) == 1 && cache.GetPublishCount(root) == 1 &&
                  cache.GetGreedyVertexCount() == 20 &&
                  cache.GetGeometryAwaitingLightCount() == 0 &&
                  cache.GetPublishedRenderLightBinding(root) &&
                  !cache.HasProvisionalLightPreview(root) &&
                  !cache.ChunkHasStaleDarkFaces(root, world) &&
                  cache.GetChunkMeshRevision(root) == revision,
              "resident undrawn neighbor hides shared face and current field "
              "publishes original geometry once");
          Expect(!cache.NeedsPhysicalFieldInputColumn({1, 0, 1}),
                 "published field consumer cannot leave a data priority owner "
                 "behind");
          const auto previous_binding =
              cache.GetPublishedRenderLightBinding(root);
          const auto previous_generation =
              cache.GetCaptureStore().CapturePolicyGeneration();
          settings.Lighting = LightingMode::Flat;
          cache.SetRenderSettings(settings);
          cache.PrefetchMeshCapture(world, root, &registry);
          Expect(cache.GetCaptureStore().LightInputsPolicy() ==
                         MeshLightInputs::Baked &&
                     cache.GetCaptureStore().CapturePolicyGeneration() !=
                         previous_generation &&
                     cache.GetCaptureStore().WorldEpoch() == epoch &&
                     cache.IsChunkMeshDirty(root) &&
                     !cache.HasInflightMeshBuild(root) &&
                     cache.GetPublishedRenderLightBinding(root) ==
                         previous_binding &&
                     cache.GetPublishCount(root) == 1 &&
                     cache.GetChunkMeshRevision(root) == revision,
                 "physical to flat transition queues same target and preserves "
                 "predecessor ownership");
          settings.Lighting = LightingMode::Full;
          cache.SetRenderSettings(settings);
          cache.PrefetchMeshCapture(world, root, &registry);
          Expect(
              cache.GetCaptureStore().LightInputsPolicy() ==
                      MeshLightInputs::PhysicalField &&
                  cache.GetCaptureStore().WorldEpoch() == epoch &&
                  cache.IsChunkMeshDirty(root) &&
                  !cache.HasInflightMeshBuild(root) &&
                  cache.GetPublishedRenderLightBinding(root) ==
                      previous_binding &&
                  mesher.BuildsFor(root) == 1 &&
                  cache.GetChunkMeshRevision(root) == revision,
              "return to physical mode preserves original source and drawable "
              "until replacement");
          if (legacy_light_deferred)
          {
            Expect(
                cache.RequestPublishedLightRefresh(world, registry, root),
                "current geometry settles policy-transition retry before edit");
            world.SetBlock({8, 8, 8}, kStone);
            // Isolate enter-light quiesce from unrelated missing-neighbor
            // pressure.
            cache.SetMeshRebuildFocus(
                neighbor_pressure ? root : glm::ivec3(-1, 0, 0), 1, 2);
            cache.BeginHoleQueryFrame(neighbor_pressure ? root
                                                        : glm::ivec3(-1, 0, 0));
            MeshWorkAdmission admission;
            admission.protect_lit_settle_remesh = reserved_remesh;
            cache.SetMeshWorkAdmission(admission);
            cache.SetEnterLitQuiesce(true);
            cache.MarkDirty(root);
            const auto edited_revision = cache.GetChunkMeshRevision(root);
            if (neighbor_pressure)
            {
              for (int tick = 0; tick < 4; ++tick)
              {
                cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false,
                                                  0);
                Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                       "admitted edit work drains under missing-neighbor "
                       "pressure");
                Expect(cache.IsChunkMeshDirty(root) ||
                           cache.HasInflightMeshBuild(root) ||
                           cache.IsGeometryAwaitingLight(root),
                       "missing-neighbor admission retains physical geometry "
                       "work");
                Expect(cache.GetPublishCount(root) == 1 &&
                           cache.GetPublishedRenderLightBinding(root) ==
                               previous_binding,
                       "admission pressure cannot replace the previous field "
                       "pair");
              }
              cache.SetMeshRebuildFocus({-1, 0, 0}, 1, 6);
              cache.BeginHoleQueryFrame({-1, 0, 0});
              if (asynchronous)
              {
                auto no_remesh = admission;
                no_remesh.enforce_schedule_lanes = true;
                no_remesh.max_schedule = 1;
                no_remesh.first_mesh_schedule = 1;
                no_remesh.remesh_schedule = 0;
                cache.SetMeshWorkAdmission(no_remesh);
                cache.SetMeshRebuildFocus(root, 1, 6);
                cache.BeginHoleQueryFrame(root);
                for (int tick = 0; tick < 2; ++tick)
                  cache.RebuildDirtyChunksWithStats(world, registry, 8, 1,
                                                    false, 0);
                Expect(cache.IsChunkMeshDirty(root) &&
                           mesher.BuildsFor(root) == 1,
                       "missing-neighbor zero quota retains physical geometry "
                       "work");
                cache.SetMeshRebuildFocus({-1, 0, 0}, 1, 8);
                cache.BeginHoleQueryFrame({-1, 0, 0});
                const auto queued_age = cache.GetDirtyQueueAgeFrames(root);
                for (int tick = 0; tick < 2; ++tick)
                  cache.RebuildDirtyChunksWithStats(world, registry, 8, 1,
                                                    false, 0);
                Expect(cache.IsChunkMeshDirty(root) &&
                           cache.GetDirtyQueueAgeFrames(root) > queued_age &&
                           mesher.BuildsFor(root) == 1,
                       "zero remesh quota retains the aged physical edit "
                       "without executing it");
                cache.SetMeshWorkAdmission(admission);
              }
            }
            cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
            Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
                   "geometry edit under legacy light quiesce finishes worker");
            cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
            if (mesher.BuildsFor(root) != 2 ||
                !cache.IsGeometryAwaitingLight(root) ||
                cache.GetPublishCount(root) != 1 ||
                cache.GetPublishedRenderLightBinding(root) !=
                    previous_binding ||
                cache.GetChunkMeshRevision(root) != edited_revision)
              std::cerr << "geometry edit fixture async=" << asynchronous
                        << " reserved_remesh=" << reserved_remesh
                        << " neighbor_pressure=" << neighbor_pressure
                        << " builds=" << mesher.BuildsFor(root)
                        << " awaiting_light="
                        << cache.IsGeometryAwaitingLight(root)
                        << " dirty=" << cache.IsChunkMeshDirty(root)
                        << " inflight=" << cache.HasInflightMeshBuild(root)
                        << " publishes=" << cache.GetPublishCount(root)
                        << " previous_binding="
                        << (cache.GetPublishedRenderLightBinding(root) ==
                            previous_binding)
                        << " revision=" << cache.GetChunkMeshRevision(root)
                        << " expected_revision=" << edited_revision << '\n';
            Expect(
                mesher.BuildsFor(root) == 2 &&
                    cache.IsGeometryAwaitingLight(root) &&
                    cache.GetPublishCount(root) == 1 &&
                    cache.GetPublishedRenderLightBinding(root) ==
                        previous_binding &&
                    cache.GetChunkMeshRevision(root) == edited_revision,
                "legacy light quiesce cannot erase a real geometry edit; old "
                "publication survives until the replacement field is current");
          }
        }
}

void TestCaptureAndCpuCompletionOwners(
    cutum::UBlockRegistry &registry, const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &slots = URuntimeTuning::Get().MeshCompletedSlots;
  struct RestoreSlots
  {
    int &setting;
    int previous;
    ~RestoreSlots() { setting = previous; }
  } restore{slots, slots};
  auto &credits = UPipelineAdmission::Get();
  const auto base = credits.ReadReservations();
  Expect(base.snapshot_limit == 96u * 1024 * 1024 && base.result_limit == 128u * 1024 * 1024 &&
             base.work_slot_limit == 8, "capture join runs at ordinary admission limits");
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const auto coord = [](int i) { return glm::ivec3(i * 2, 0, 0); };
  for (int i = 0; i < 5; ++i)
    world.SetBlock(coord(i) * CHUNK_SIZE + glm::ivec3(8), kStone);
  UMeshCaptureStore store;
  store.SetLightInputsPolicy(MeshLightInputs::PhysicalField);
  for (int i = 0; i < 512; ++i)
    Expect(store.CaptureAndStore(world, coord(i), 1).has_value(), "populate capture slot");
  const auto capture = store.InspectStorage();
  const auto retained = base.snapshot_bytes + 512 * kEstimatedChunkSnapshotBytes;
  Expect(capture.entries == 512 && capture.credits == 512 &&
             credits.SnapshotPendingBytes() == retained, "all stored snapshots retain credits");
  slots = 0;
  {
    UAsyncMeshBuilder fallback(1);
    Expect(fallback.GetCompletedCapacity() == 6, "zero tuning selects six slots per worker");
  }
  slots = 11;
  GatedPhysicalMesher warm, held;
  warm.Release();
  UAsyncMeshBuilder builder(1);
  builder.SetMesher(&warm);
  Expect(builder.GetCompletedCapacity() == 11, "positive capacity overrides the worker default");
  const auto submit = [&](int i) {
    auto snapshot = store.TryGet(world, coord(i), 1);
    return snapshot && builder.Enqueue(std::move(*snapshot), registry);
  };
  const auto idle = [&] { return builder.WaitIdleFor(std::chrono::seconds(5)); };
  for (int i = 0; i < 3; ++i)
    Expect(submit(i) && idle(), "produce a current mesh in submission order");
  auto first = builder.DrainCompleted(1);
  Expect(first.size() == 1 && first.front().coord == coord(0), "retain first delivery outside ring");
  builder.SetMesher(&held);
  Expect(submit(3) && held.WaitEntered() && submit(4), "one running and one queued mesh");
  const auto tasks = builder.InspectTaskStorage();
  const auto live = credits.ReadReservations();
  Expect(tasks.live_allocations == 2 && live.snapshot_bytes == retained + 2 * sizeof(ChunkMeshSnapshot) &&
             live.work_slots == base.work_slots + 2, "independent queued and executing leases");
  // These physical stone meshes have no GPU snapshot or cross-instance payload.
  const auto charge = [](const MeshBuildResult &result) {
    Expect(result.ResultCredit && result.ResultCredit->Held() && !result.PendingSnapshot &&
               result.crossCenters.empty() && !result.batches.empty(), "real retained CPU geometry");
    size_t bytes = sizeof(MeshBuildResult) + result.batches.capacity() * sizeof(GreedyMeshBatch);
    for (const auto &batch : result.batches)
      bytes += batch.indices.capacity() * sizeof(uint32_t) +
               batch.vertices.capacity() * sizeof(GreedyMeshVertex);
    return bytes;
  };
  StlSourceStorage ready, inactive, returned, ring;
  returned.VectorBacking(first);
  size_t sum = base.result_bytes;
  for (const auto &result : first)
  {
    AddMeshResultBacking(returned, result);
    sum += charge(result);
  }
  builder.InspectCompletedStorage([&](size_t capacity) { ring.Buffer(capacity, sizeof(MeshBuildResult)); },
      [&](const MeshBuildResult &result, bool current) {
        AddMeshResultBacking(current ? ready : inactive, result);
        if (current)
          sum += charge(result);
        else
          Expect(!result.ResultCredit, "inactive slot carries no result credit");
      });
  UAsyncMeshBuilder::DrainPreparationStorage preparation;
  auto second = builder.DrainCompleted(1, &preparation);
  Expect(preparation.prepared && preparation.take == 1 && preparation.ready == 2 &&
             preparation.inactive == 9 && preparation.slot_capacity == 11 &&
             preparation.mesh_task_bytes == tasks.live_bytes &&
             preparation.ring_slots.requested == ring.bytes.requested &&
             preparation.ready_backing.requested == ready.bytes.requested &&
             preparation.inactive_backing.requested == inactive.bytes.requested &&
             second.size() == 1 && second.front().coord == coord(1) &&
             live.result_bytes == sum && credits.ResultPendingBytes() == sum,
         "drain moves one lease without duplicating payload or changing the charged total");
  held.Release();
  Expect(idle() && !held.timed_out && builder.GetCompletedSize() == 3 &&
             !builder.InspectTaskStorage().live_allocations &&
             credits.SnapshotPendingBytes() == retained && credits.WorkSlotsInUse() == base.work_slots,
         "worker leases retire independently from result and capture owners");
  builder.SetCompletedCapacity(2);
  const auto retry = builder.SnapshotOverflowRetries();
  Expect(retry.size() == 1 && retry.front().coord == coord(2) &&
             builder.OwnsOverflowRetry(retry.front()), "shrink transfers only the oldest ready owner");
  builder.SetCompletedCapacity(13);
  auto tail = builder.DrainCompleted(13);
  Expect(builder.GetCompletedCapacity() == 13 && tail.size() == 2 &&
             tail[0].coord == coord(3) && tail[1].coord == coord(4), "growth preserves both successors");
  size_t delivered = base.result_bytes;
  for (const auto *batch : {&first, &second, &tail})
    for (const auto &result : *batch)
      delivered += charge(result);
  Expect(delivered == credits.ResultPendingBytes(), "only four returned results retain credit");
  first.clear();
  second.clear();
  tail.clear();
  Expect(credits.ResultPendingBytes() == base.result_bytes, "last delivery releases all result credits");
  store.Invalidate(coord(2));
  Expect(store.CaptureAndStore(world, coord(2), 1).has_value() && submit(2) && idle(),
         "recapture evicted demand without a new edit");
  auto recovered = builder.DrainCompleted(1);
  Expect(recovered.size() == 1 && recovered.front().coord == coord(2) &&
             !recovered.front().batches.empty() && builder.SnapshotOverflowRetries().empty(),
         "actual successor supersedes the exact retry");
  recovered.clear();
  store.InvalidateAll();
  const auto end = credits.ReadReservations();
  Expect(!builder.HasPendingWork() && end.snapshot_bytes == base.snapshot_bytes &&
             end.result_bytes == base.result_bytes && end.work_slots == base.work_slots &&
             !store.InspectStorage().credits, "all capture and completion leases restored");
  std::cout << "cpu_capture_join entries=" << capture.entries << " store=" << capture.backing.requested
            << " snapshot=" << sizeof(ChunkMeshSnapshot) << " charged=" << live.snapshot_bytes - base.snapshot_bytes
            << " tasks=" << tasks.live_bytes << " ring=" << ring.bytes.requested
            << " ready=" << ready.bytes.requested << " inactive=" << inactive.bytes.requested
            << " returned=" << returned.bytes.requested << " results=" << live.result_bytes - base.result_bytes
            << " delivered=" << delivered - base.result_bytes << " retired=1\n";
}

void TestSelectiveMeshLeaseWorkerLifecycle(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  // One worker: protected job queued behind a running outside job, with an
  // additional outside queued closure. Two workers: protected completion is
  // already ready when the cancelled outside worker is released late.
  for (const std::size_t workers : {1u, 2u})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 protected_coord(0), running_outside(2, 0, 0),
        queued_outside(3, 0, 0);
    for (const auto coord : {protected_coord, running_outside, queued_outside})
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    auto &admission = UPipelineAdmission::Get();
    const auto snapshot_base = admission.SnapshotPendingBytes();
    const auto result_base = admission.ResultPendingBytes();
    const auto slots_base = admission.WorkSlotsInUse();
    GatedPhysicalMesher mesher;
    UAsyncMeshBuilder builder(workers);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(1);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(
          world, coord, revision, nullptr, nullptr,
          MeshLightInputs::PhysicalField), registry);
    };
    Expect(submit(running_outside, 801) && mesher.WaitEntered(),
           "selective lease barrier holds actual outside worker");
    Expect(submit(protected_coord, 802), "protected mesh job accepted");
    if (workers == 1)
      Expect(submit(queued_outside, 803), "outside queued mesh accepted");
    else
    {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (builder.GetCompletedSize() != 1 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
      Expect(builder.GetCompletedSize() == 1,
             "protected actual completion precedes outside release");
    }
    // Test-only negative control recreates the original whole-builder cancel.
    if (std::getenv("CUBA_TEST_FORCE_GLOBAL_MESH_CANCEL")) builder.CancelPending();
    else builder.CancelPendingOutsideHorizontalRadius({0, 0, 0}, 0);
    Expect(builder.IsInFlight(protected_coord) &&
               !builder.IsInFlight(running_outside) && !builder.IsInFlight(queued_outside),
           "selective cancellation preserves exact protected builder owner");
    if (workers == 1)
      Expect(admission.SnapshotPendingBytes() == snapshot_base + 2 * sizeof(ChunkMeshSnapshot) &&
                 admission.WorkSlotsInUse() == slots_base + 2,
             "outside queued cancellation releases exact snapshot and work-slot credits");
    mesher.Release();
    Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "selective workers finish after explicit barrier release");
    Expect(mesher.builds == 2 && builder.GetCompletedDiscardedOverflow() == 0 &&
               builder.GetCompletedSize() == 1 && builder.GetDiscardedLateJobMismatchCount() >= 1,
           "late outside result never displaces protected completion or computes queued outside job");
    auto results = builder.DrainCompleted(4);
    Expect(results.size() == 1 && results[0].coord == protected_coord &&
               results[0].sourceRevision == 802 && !results[0].batches.empty(),
           "original protected job yields real geometry with unchanged request identity");
    Expect(!builder.IsInFlight(protected_coord) &&
               admission.SnapshotPendingBytes() == snapshot_base &&
               admission.WorkSlotsInUse() == slots_base,
           "selective lifecycle retires worker owners and closure credits");
    results.clear();
    Expect(admission.ResultPendingBytes() == result_base,
           "selective completion releases its exact result credits");
    std::cout << "selective_mesh_lease_worker_case workers=" << workers << " PASS\n";
  }
}

void TestCpuMeshBeforeResultCredit(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  const auto baseline = credits.ReadReservations();
  const auto geometry_upper = UAsyncMeshBuilder::StockCpuGeometryWorkingStorageUpper();
  Expect(baseline.result_bytes == 0 && baseline.result_limit > 0,
         "CPU mesh fixture starts with no results and a healthy result limit");
  for (const bool mixed : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(0);
    const std::array<BlockId, 3> materials{kStone, kSolidGlass, kWater};
    std::size_t cross_count = 0;
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x)
        {
          const std::size_t index = x + y * CHUNK_SIZE + z * CHUNK_SIZE * CHUNK_SIZE;
          if ((x + y + z) % 2 == 0)
          {
            world.SetBlock({x, y, z}, mixed ? materials[index % materials.size()] : kStone);
          }
          else if (mixed && index % 3 == 0)
          {
            world.SetBlock({x, y, z}, kTallGrass);
            ++cross_count;
          }
        }

    const auto capture = [&](uint64_t revision) {
      return ChunkMeshSnapshot::Capture(world, coord, revision, nullptr, nullptr,
                                        MeshLightInputs::PhysicalField);
    };
    auto input = capture(1201);
    catalog_queue_test::Gate gate;
    UAsyncMeshBuilder builder(1);
    MeshBuilderAdmissionTestAccess::BlockWorker(builder, gate);
    gate.Wait();
    credits.SetResultCap(0);
    Expect(builder.EnqueueDetailed(std::move(input), registry, true) == MeshEnqueueResult::Accepted,
           "CPU mesh fixture queues the stock worker behind the gate at zero result capacity");
    Expect(credits.WorkSlotsInUse() == baseline.work_slots + 1 &&
               credits.SnapshotPendingBytes() == baseline.snapshot_bytes + sizeof(ChunkMeshSnapshot),
           "the submission holds a work slot and a snapshot before measurement begins");

    observation::Counts counts;
    bool idle = false;
    {
      const observation::Scope observe;
      gate.Release();
      idle = builder.WaitIdleFor(std::chrono::seconds(5));
      counts = observation::Snapshot();
    }
    Expect(idle && counts.refusals == 0 && counts.attempts > 0 &&
               counts.peak > counts.max_request && counts.live == 0 && counts.blocks == 0,
           "multiple ordinary heap requests overlap during CPU meshing and retire on refusal");
    const auto retries = builder.SnapshotOverflowRetries();
    Expect(builder.GetCompletedSize() == 0 && retries.size() == 1 &&
               retries.front().coord == coord && builder.OwnsOverflowRetry(retries.front()) &&
               credits.WorkSlotsInUse() == baseline.work_slots &&
               credits.SnapshotPendingBytes() == baseline.snapshot_bytes && credits.ResultPendingBytes() == 0,
           "the refused result retires the submitted reservations and keeps one exact retry");

    credits.SetResultCap(baseline.result_limit);
    Expect(builder.EnqueueDetailed(capture(1202), registry, true) == MeshEnqueueResult::Accepted &&
               builder.WaitIdleFor(std::chrono::seconds(5)),
           "current stock CPU work completes after the result limit is restored");
    const auto admitted_bytes = credits.ResultPendingBytes();
    Expect(counts.peak > admitted_bytes &&
               (!geometry_upper.supported || (!geometry_upper.overflow && counts.peak <= geometry_upper.requested)),
           "result credits omit active geometry overlap and the stock source envelope covers the measured peak");
    auto completed = builder.DrainCompleted(1);
    Expect(completed.size() == 1 && completed.front().coord == coord &&
               completed.front().sourceRevision == 1202 && completed.front().jobId != retries.front().job_id &&
               !completed.front().GpuExtractPending && completed.front().ResultCredit &&
               completed.front().ResultCredit->Held() && admitted_bytes > 0 &&
               credits.ResultPendingBytes() == admitted_bytes && builder.SnapshotOverflowRetries().empty(),
           "the replacement owns one real CPU result and transfers its credit to the caller");
    const auto &result = completed.front();
    std::size_t quads = 0;
    for (const auto &batch : result.batches)
      quads += batch.indices.size() / 6;
    const auto cross = result.crossCenters.find(kTallGrass);
    Expect(quads > 512 && result.batches.size() == (mixed ? materials.size() : 1) &&
               (mixed ? result.crossCenters.size() == 1 && cross != result.crossCenters.end() &&
                            cross->second.size() == cross_count
                      : result.crossCenters.empty()),
           "the recovered scene exercises quad growth and the authored material and cross groups");
    completed.clear();
    Expect(credits.ResultPendingBytes() == baseline.result_bytes &&
               credits.WorkSlotsInUse() == baseline.work_slots &&
               credits.SnapshotPendingBytes() == baseline.snapshot_bytes && !builder.OwnsJobOrRetry(coord),
           "releasing the delivered result retires its credit and all remaining ownership");
    std::cout << "mesh_pre_credit scene=" << (mixed ? "mixed" : "checkerboard")
              << " quads=" << quads << " crosses=" << cross_count << " attempts=" << counts.attempts
              << " peak_requested=" << counts.peak << " largest_request=" << counts.max_request
              << " end_requested=" << counts.live << " result_credit=" << admitted_bytes
              << " stock_geometry_upper=" << geometry_upper.requested << '\n';
  }
}

size_t TestMeshWorkerAllocationRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    bool replace, size_t prefix, bool original)
{
  using namespace cutum;
  const glm::ivec3 target(0), peer(3, 0, 0);
  const auto predecessor = replace ? target : peer;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (const auto coord : {target, peer})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
  auto &credits = UPipelineAdmission::Get();
  const auto base_slots = credits.WorkSlotsInUse();
  const auto base_bytes = credits.SnapshotPendingBytes();
  const auto base_results = credits.ResultPendingBytes();
  GatedPhysicalMesher mesher;
  UAsyncMeshBuilder builder(1);
  builder.SetMesher(&mesher);
  const auto capture = [&](glm::ivec3 coord, uint64_t revision)
  {
    return ChunkMeshSnapshot::Capture(world, coord, revision, nullptr, nullptr,
                                      MeshLightInputs::PhysicalField);
  };
  Expect(builder.EnqueueDetailed(capture(predecessor, 901), registry) ==
             MeshEnqueueResult::Accepted && mesher.WaitEntered(),
         "worker allocation fixture pins one real predecessor");
  const auto predecessor_storage = builder.InspectTaskStorage();
  Expect(predecessor_storage.live_allocations == 1 && predecessor_storage.live_bytes >= sizeof(ChunkMeshSnapshot),
         "the running predecessor owns one counted snapshot task");
  auto input = capture(target, 902);
  auto outcome = MeshEnqueueResult::WorkerPoolRejected;
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope observe(prefix);
    try
    {
      outcome = builder.EnqueueDetailed(std::move(input), registry);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  const auto held_slots = credits.WorkSlotsInUse() - base_slots;
  const auto held_bytes = credits.SnapshotPendingBytes() - base_bytes;
  const auto task_storage = builder.InspectTaskStorage();
  const bool target_active = builder.IsInFlight(target);
  mesher.Release();
  Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
         "worker fixture retires its gated tasks");
  auto completed = builder.DrainCompleted(4);
  const auto has_revision = [&](uint64_t revision)
  {
    return std::any_of(completed.begin(), completed.end(), [&](const auto &result)
                       { return result.sourceRevision == revision; });
  };
  if (original)
  {
    Expect(threw && counts.refusals == 1, "initial allocation failure escapes submission");
    if (prefix == 0)
      Expect(held_slots == 2 && has_revision(901), "first failure leaks a work slot");
    else if (prefix == 1)
      Expect(held_bytes == 2 * sizeof(ChunkMeshSnapshot) && has_revision(901),
             "second failure leaks a snapshot reservation");
    else
      Expect(!has_revision(901) && !has_revision(902) && target_active,
             "failed closure construction replaces the live job without a successor");
    std::cout << "mesh_worker_allocation_original prefix=" << prefix
              << " threw=1 slots=" << held_slots << " snapshot_bytes=" << held_bytes
              << " predecessor=" << has_revision(901) << '\n';
    return counts.attempts;
  }

  const bool refused = prefix != SIZE_MAX;
  Expect(!threw && outcome == (refused ? MeshEnqueueResult::AllocationRejected
                                      : MeshEnqueueResult::Accepted) &&
             (counts.refusals > 0) == refused && target_active == (!refused || replace) &&
             held_slots == (refused ? 1u : 2u) &&
             held_bytes == held_slots * sizeof(ChunkMeshSnapshot) &&
             task_storage.live_allocations == held_slots &&
             task_storage.live_bytes == held_slots * predecessor_storage.live_bytes &&
             has_revision(901) == (refused || !replace) && has_revision(902) == !refused,
         "failed admission preserves the predecessor or healthy admission installs its successor");
  completed.clear();
  const auto retired_task_storage = builder.InspectTaskStorage();
  Expect(credits.WorkSlotsInUse() == base_slots &&
             credits.SnapshotPendingBytes() == base_bytes &&
             credits.ResultPendingBytes() == base_results &&
             retired_task_storage.live_allocations == 0 && retired_task_storage.live_bytes == 0 &&
             !builder.IsInFlight(target),
         "drained results release all admission backing");
  if (!refused)
  {
    std::cout << "mesh_worker_allocation replace=" << replace
              << " prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
    std::cout << "mesh_snapshot_tasks replace=" << replace << " task_count=" << task_storage.live_allocations
              << " single_task=" << predecessor_storage.live_bytes << " cohort=" << task_storage.live_bytes
              << " retired=" << retired_task_storage.live_bytes << '\n';
  }
  return counts.attempts;
}

size_t TestCacheWorkerAllocationRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, size_t prefix)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0);
  world.SetBlock({8, 8, 8}, kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  GatedPhysicalMesher mesher;
  mesher.Release();
  catalog_queue_test::Gate gate;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(root, 4, 1);
  cache.MarkDirtyPriority(root);
  const auto revision = cache.GetChunkMeshRevision(root);
  const auto age = cache.GetDirtyQueueAgeFrames(root);
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  auto &capture = cache.GetCaptureStore();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    capture.WorldEpoch(), chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(root, capture.WorldEpoch(), chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  auto input = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
      cache, world, root, revision);
  Expect(input.has_value(), "cache-to-worker fixture holds a real capture");
  ChunkMeshCaptureAdmissionTestAccess::GateOneCpuWorker(cache, gate);
  auto &credits = UPipelineAdmission::Get();
  const auto slots = credits.WorkSlotsInUse();
  const auto bytes = credits.SnapshotPendingBytes();
  const auto results = credits.ResultPendingBytes();
  auto submitted = MeshEnqueueResult::WorkerPoolRejected;
  observation::Counts counts;
  {
    const observation::Scope observations(prefix);
    submitted = ChunkMeshCaptureAdmissionTestAccess::ScheduleCpu(
        cache, std::move(*input), registry);
    counts = observation::Snapshot();
  }
  const bool refused = prefix != SIZE_MAX;
  Expect(submitted == (refused ? MeshEnqueueResult::AllocationRejected
                              : MeshEnqueueResult::Accepted) &&
             (counts.refusals > 0) == refused &&
             cache.IsChunkMeshDirty(root) == refused &&
             cache.HasCpuMeshBuildInFlight(root) != refused &&
             cache.GetInflightSourceRevision(root) == (refused ? 0 : revision) &&
             cache.WasScheduledThisFrame(root) != refused &&
             ChunkMeshCaptureAdmissionTestAccess::HasFirstMeshWatch(cache, root) != refused &&
             credits.WorkSlotsInUse() == slots + (refused ? 0 : 1) &&
             credits.SnapshotPendingBytes() == bytes + (refused ? 0 : sizeof(ChunkMeshSnapshot)) &&
             credits.ResultPendingBytes() == results &&
             capture.TryGet(world, root, revision) &&
             (!refused || cache.GetDirtyQueueAgeFrames(root) == age),
         "cache retains capture, original dirty lane and charges when worker handoff refuses");
  gate.Release();
  if (refused)
    Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1,
           "ordinary tick recovers the original request without new ingress");
  Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "the cache fixture drains its worker");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPublishCount(root) == 1 && cache.IsPublishedMeshCurrentForInputs(root, world) &&
             mesher.builds == 1 && !cache.HasPendingDirty() &&
             credits.WorkSlotsInUse() == slots && credits.SnapshotPendingBytes() == bytes &&
             credits.ResultPendingBytes() == results,
         "one current result publishes and releases the worker reservations");
  if (!refused)
  {
    std::cout << "mesh_cache_worker_allocation prefixes=" << counts.attempts
              << " peak=" << counts.peak << '\n';
  }
  return counts.attempts;
}

bool TestCaptureStoreDemandLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  bool all = true;
  for (int mode = 0; mode < 4; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 root(0);
    world.SetBlock({8, 8, 8}, kStone);
    GatedPhysicalMesher mesher;
    mesher.Release();
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    UFlatLightingPipeline flat;
    flat.FillAllLoadedChunks(world);
    cache.MarkDirtyPriority(root);
    const auto revision = cache.GetChunkMeshRevision(root);
    const auto *chunk = world.GetChunkManager().GetChunk(root);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
        0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    auto &store = cache.GetCaptureStore();
    const auto baseline = credits.SnapshotPendingBytes();
    bool boundary = false;
    if (mode == 0)
    {
      credits.SetSnapshotCap(baseline);
      boundary = !ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
          cache, world, root, revision) && store.Size() == 0;
    }
    else
    {
      Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
          cache, world, root, revision).has_value(), "capture lifecycle initial capture");
      if (mode == 1)
      {
        const auto evictions = store.CapacityEvictions();
        for (size_t n = 0; n < UMeshCaptureStore::kMaxRetainedEntries; ++n)
          Expect(store.CaptureAndStore(world, {static_cast<int>(n + 4), 0, 0}, 1).has_value(),
                 "capacity fixture uses actual main-thread captures");
        boundary = store.Size() == UMeshCaptureStore::kMaxRetainedEntries &&
            store.CapacityEvictions() == evictions + 1 && !store.TryGet(world, root, revision);
      }
      else if (mode == 2)
      {
        const auto evictions = store.PressureEvictions();
        credits.SetSnapshotCap(baseline + kEstimatedChunkSnapshotBytes);
        boundary = store.CaptureAndStore(world, {4, 0, 0}, 1).has_value() &&
            store.PressureEvictions() == evictions + 1 && !store.TryGet(world, root, revision);
      }
      else
      {
        const auto evictions = store.StaleEntryEvictions();
        world.SetBlock({10, 8, 8}, kStone);
        flat.FillAllLoadedChunks(world);
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        boundary = !store.TryGet(world, root, revision) &&
            store.StaleEntryEvictions() == evictions + 1;
      }
    }
    credits.SetSnapshotCap(96 * 1024 * 1024);
    const bool retained = cache.IsChunkMeshDirty(root) &&
        cache.GetChunkMeshRevision(root) == revision && !cache.HasInflightMeshBuild(root);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
        cache, world, root, revision).has_value(), "capture lifecycle recaptures without new dirty ingress");
    const auto retry = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "capture lifecycle successor finishes");
    cache.DrainAsyncMeshResults(world, registry, 8);
    const bool current = retry.Scheduled == 1 && cache.IsPublishedMeshCurrentForInputs(root, world);
    std::cout << "capture_store_lifetime mode=" << mode << " boundary=" << boundary
              << " retained=" << retained << " current=" << current << '\n';
    all = all && boundary && retained && current;
  }
  return all;
}

size_t TestWorkerCaptureHandoff(cutum::UBlockRegistry &registry,
                                       const cutum::UBlockDefinitionStorage *definitions,
                                       WorkerCaptureProbe probe, size_t prefix)
{
  using namespace cutum;
  using Access = ChunkMeshCaptureAdmissionTestAccess;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  const glm::ivec3 coord(0), voxel(8);
  world.SetBlock(voxel, kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  cache.MarkDirtyPriority(coord);
  Access::EnableWorker(cache);
  const auto revision = cache.GetChunkMeshRevision(coord);
  auto &admission = UPipelineAdmission::Get();
  const auto initial_bytes = admission.SnapshotPendingBytes();
  const auto empty_sources = cache.InspectPublicationStorage({});
  const auto prefetch = [&] { cache.PrefetchMeshCapture(world, coord, &registry); };
  const auto drain = [&] { Access::DrainWorker(cache, world, registry); };

  observation::Counts counts;
  if (probe == WorkerCaptureProbe::Admission)
  {
    {
      observation::Scope allocate(prefix);
      prefetch();
      counts = observation::Snapshot();
    }
    if (prefix != SIZE_MAX)
    {
      Expect(counts.refusals == 1 && cache.IsChunkMeshDirty(coord) &&
                 cache.GetChunkMeshRevision(coord) == revision &&
                 !cache.HasPendingCaptureWork(coord) &&
                 !Access::WorkerPacketExists(cache, coord) &&
                 admission.SnapshotPendingBytes() == initial_bytes,
             "refused worker admission leaves the exact Dirty request and restores the snapshot budget");
      prefetch();
    }
  }
  else
    prefetch();
  Expect(Access::WaitForCaptureWorker(cache), "real capture worker completes the accepted packet");
  const auto id = Access::WorkerCaptureId(cache, coord);
  Expect(id != 0 && Access::WorkerPacketExists(cache, coord) &&
             admission.SnapshotPendingBytes() == initial_bytes + kEstimatedChunkSnapshotBytes,
         "ready worker packet retains the byte credit until cache publication");

  if (probe == WorkerCaptureProbe::Stale)
  {
    world.SetBlock(voxel, BLOCK_AIR);
    drain();
    Expect(!cache.HasPendingCaptureWork(coord) && !Access::WorkerPacketExists(cache, coord) &&
               cache.IsChunkMeshDirty(coord) && admission.SnapshotPendingBytes() == initial_bytes,
           "a world edit retires the old ready packet while the Dirty request survives");
    std::cout << "cache_worker_capture_stale credit_released=1 dirty=1\n";
    return 0;
  }

  if (probe == WorkerCaptureProbe::Delivery || probe == WorkerCaptureProbe::Eviction)
  {
    {
      observation::Scope allocate(prefix);
      drain();
      counts = observation::Snapshot();
    }
    if (prefix != SIZE_MAX)
    {
      Expect(counts.refusals == 1 && Access::WorkerCaptureId(cache, coord) == id &&
                 Access::WorkerPacketExists(cache, coord) &&
                 !Access::WorkerCaptureReady(cache, coord) &&
                 !cache.GetCaptureStore().TryGet(world, coord, revision) &&
                 admission.SnapshotPendingBytes() == initial_bytes + kEstimatedChunkSnapshotBytes,
             "refused cache delivery retains the same ready packet and credit");
      if (probe == WorkerCaptureProbe::Eviction)
      {
        {
          observation::Scope allocate(0);
          drain();
          Expect(observation::Snapshot().refusals == 1, "repeat eviction control refuses delivery");
        }
        cache.RemoveChunk(coord);
        world.GetChunkManager().RemoveChunk(coord);
        drain();
        Expect(!cache.HasPendingCaptureWork(coord) && !Access::WorkerPacketExists(cache, coord) &&
                   admission.SnapshotPendingBytes() == initial_bytes,
               "eviction retires the repeatedly refused ready result and its credit");
        std::cout << "cache_worker_capture_evict refusals=2 credit_released=1\n";
        return 0;
      }
      drain();
    }
  }
  else
    drain();

  Expect(Access::WorkerCaptureId(cache, coord) == 0 && !Access::WorkerPacketExists(cache, coord) &&
             Access::WorkerCaptureReady(cache, coord) && cache.GetCaptureStore().TryGet(world, coord, revision) &&
             admission.SnapshotPendingBytes() == initial_bytes + kEstimatedChunkSnapshotBytes,
         "cache commit transfers the actual packet and its original credit to retained storage");
  if (probe == WorkerCaptureProbe::Delivery && prefix == SIZE_MAX)
  {
    const auto captured = cache.InspectPublicationStorage({});
    Expect(captured.capture_cache.entries == 1 && captured.capture_cache.credits == 1 &&
               (!captured.capture_cache.backing.supported ||
                captured.capture_cache.backing.requested > empty_sources.capture_cache.backing.requested),
           "phase census visits the actual retained capture and its guard");
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                      epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "ordinary scheduling consumes the worker capture for one real mesh build");
    const auto completed = cache.InspectPublicationStorage({});
    Expect(completed.completed_results == 1 && completed.completed_result_credits == 1 &&
               completed.completed_slot_capacity >= completed.completed_results &&
               (!completed.completed_result_backing.supported ||
                completed.completed_result_backing.requested > sizeof(UPipelineCreditGuard)),
           "phase census reads the completed queue's real CPU backing separately from inline slots");
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) == 1 &&
               mesher.builds == 1 && !cache.HasPendingCaptureWork(coord),
           "normal delivery publishes the mesh built from the captured section");
    const auto published = cache.InspectPublicationStorage({});
    Expect(published.completed_results == 0 && published.completed_result_credits == 0 &&
               published.completed_result_backing.requested == 0 &&
               completed.completed_result_slots.requested == published.completed_result_slots.requested,
           "normal delivery retires the queue backing and preserves reusable slots");
    std::cout << "retained_mesh_phase completed=1 after_delivery=0 capture_heap="
              << captured.capture_cache.backing.requested
              << " completed_heap=" << completed.completed_result_backing.requested
              << " slots_heap=" << completed.completed_result_slots.requested << '\n';
  }
  cache.RemoveChunk(coord);
  Expect(!cache.HasPendingCaptureWork(coord) && admission.SnapshotPendingBytes() == initial_bytes,
         "eviction releases any retained cache credit exactly once");
  if (prefix == SIZE_MAX)
    std::cout << "cache_worker_capture_" << (probe == WorkerCaptureProbe::Admission ? "admission" : "delivery")
              << " prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

size_t TestCaptureAllocationRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    CaptureAdmissionPath path, size_t prefix, bool baseline)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root(0), peer(3, 0, 0);
  for (const auto coord : {root, peer})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  GatedPhysicalMesher mesher;
  mesher.Release();
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(root, 4, 1);
  cache.MarkDirtyPriority(root);
  auto &store = cache.GetCaptureStore();
  auto &credits = UPipelineAdmission::Get();
  const size_t before = credits.SnapshotPendingBytes();
  const auto revision = cache.GetChunkMeshRevision(root);
  constexpr uint64_t peer_revision = 7;
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
             cache, world, peer, peer_revision) &&
             store.Size() == 1 && store.TryGet(world, peer, peer_revision) &&
             credits.SnapshotPendingBytes() == before + kEstimatedChunkSnapshotBytes,
         "a resident peer owns its original capture and snapshot credit");
  const auto *chunk = world.GetChunkManager().GetChunk(root);
  const auto epoch = store.WorldEpoch();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    epoch, chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  ChunkMeshCaptureAdmissionTestAccess::ReserveOneCapture(cache);
  bool ready = false;
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope allocation(prefix);
    try
    {
      switch (path)
      {
      case CaptureAdmissionPath::Store:
        ready = store.CaptureAndStore(world, root, revision).has_value();
        break;
      case CaptureAdmissionPath::Prefetch:
        cache.PrefetchMeshCapture(world, root, &registry);
        ready = store.Size() == 2;
        break;
      case CaptureAdmissionPath::Schedule:
        ready = ChunkMeshCaptureAdmissionTestAccess::Acquire(cache, world, registry, root);
        break;
      }
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  const size_t held_credit = credits.SnapshotPendingBytes() - before;
  if (baseline)
  {
    Expect(threw && counts.refusals == 1 && store.Size() == 1,
           "the original capture refusal escapes its entry point");
    const bool leaked = held_credit == 2 * kEstimatedChunkSnapshotBytes;
    Expect(leaked == (path == CaptureAdmissionPath::Store),
           "the original store leaks its new credit before constructing its guard");
    std::cout << "capture_allocation_original path=" << int(path)
              << " threw=1 leaked_credit=" << leaked << '\n';
    return counts.attempts;
  }
  const bool refused = prefix != SIZE_MAX;
  Expect(!threw && (counts.refusals > 0) == refused && ready != refused &&
             store.Size() == (refused ? 1u : 2u) &&
             held_credit == store.Size() * kEstimatedChunkSnapshotBytes &&
             store.TryGet(world, peer, peer_revision) && cache.IsChunkMeshDirty(root) &&
             cache.GetChunkMeshRevision(root) == revision,
         "capture refusal keeps the exact Dirty request, peer capture and owned credits");

  const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
  Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "ordinary scheduling consumes the retained request without new ingress");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPublishCount(root) == 1 && !cache.IsChunkMeshDirty(root) &&
             cache.IsPublishedMeshCurrentForInputs(root, world) &&
             !cache.HasInflightMeshBuild(root),
         "capture recovery publishes one current mesh");
  cache.RemoveChunk(root);
  cache.RemoveChunk(peer);
  Expect(store.Size() == 0 && credits.SnapshotPendingBytes() == before,
         "capture eviction releases both actual credits");
  if (!refused)
  {
    std::cout << "capture_allocation path=" << int(path) << " prefixes=" << counts.attempts
              << " peak=" << counts.peak << '\n';
  }
  return counts.attempts;
}

void TestSaturatedCaptureCommit(bool baseline)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UMeshCaptureStore store;
  constexpr auto cap = UMeshCaptureStore::kMaxRetainedEntries;
  constexpr uint64_t revision = 7;
  for (size_t n = 0; n <= cap; ++n)
    world.SetBlock({static_cast<int>(n) * CHUNK_SIZE + 8, 8, 8}, kStone);
  for (size_t n = 0; n < cap; ++n)
  {
    const glm::ivec3 coord(static_cast<int>(n), 0, 0);
    auto snapshot = ChunkMeshSnapshot::Capture(world, coord, revision);
    Expect(store.TryCommit(coord, revision, store.WorldEpoch(), std::move(snapshot)),
           "fill the real capture cache to its fixed limit");
  }
  const glm::ivec3 target(static_cast<int>(cap), 0, 0);
  auto snapshot = ChunkMeshSnapshot::Capture(world, target, revision);
  Expect(snapshot.InputsStillValid(world) &&
             store.TryGet(world, glm::ivec3(0), revision),
         "capacity control starts with current resident inputs");
  // Inspecting the first record refreshes its age. The next oldest is the victim.
  const glm::ivec3 victim(1, 0, 0);
  bool accepted = false;
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope refused(0);
    try
    {
      accepted = store.TryCommit(target, revision, store.WorldEpoch(), std::move(snapshot));
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (baseline)
  {
    Expect(threw && !accepted && counts.refusals == 1 && store.Size() == cap - 1 &&
               store.CapacityEvictions() == 1 && !store.TryGet(world, target, revision) &&
               !store.TryGet(world, victim, revision),
           "original insertion evicts a capture before a refused replacement can enter");
    std::cout << "capture_saturated_original size=" << store.Size()
              << " threw=1 evicted_before_insert=1\n";
    return;
  }
  const bool target_current = store.TryGet(world, target, revision).has_value();
  const bool victim_current = store.TryGet(world, victim, revision).has_value();
  const bool full = !threw && accepted && counts.attempts == 0 && store.Size() == cap &&
                    store.CapacityEvictions() == 1 && target_current && !victim_current;
  if (!full)
    std::cerr << "capture_saturated observed accepted=" << accepted << " threw=" << threw
              << " attempts=" << counts.attempts << " size=" << store.Size()
              << " capacity_evictions=" << store.CapacityEvictions()
              << " target=" << target_current << " victim=" << victim_current << '\n';
  Expect(full,
         "replacement at capacity reuses the oldest node without a transient allocation");
  std::cout << "capture_saturated_commit size=" << store.Size()
            << " attempts=" << counts.attempts << " evictions=1\n";
}

void TestNeighborBoundaryGeometryInputs(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (const glm::ivec3 root : {glm::ivec3(0), glm::ivec3(-2, -4, 3)})
    for (int axis = 0; axis < 3; ++axis)
      for (int sign : {-1, 1})
      {
        UBlockWorld world;
        world.SetFluidDefinitions(definitions);
        world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
        world.SetBlock(root * CHUNK_SIZE + glm::ivec3(8), kStone);
        auto neighbor = root;
        neighbor[axis] += sign;
        world.SetBlock(neighbor * CHUNK_SIZE + glm::ivec3(8), kStone);
        const auto catalog = registry.GetDefinitionsCatalogSnapshot();
        const auto before = world.CaptureGeometryRenderInputs(root, catalog);
        const auto full = world.CaptureInputStamp(neighbor, false, true);
        world.SetBlock(neighbor * CHUNK_SIZE + glm::ivec3(7), kFire);
        const auto interior = world.CaptureGeometryRenderInputs(root, catalog);
        Expect(before.Matches(interior),
               "neighbor interior edit preserves exact face geometry inputs");
        Expect(!world.InputStampStillMatches(full),
               "full calculation input still rejects neighbor interior edits");
        auto legacy = before;
        for (auto &stamp : legacy.stamps)
          stamp.hasBoundaryContent = false;
        Expect(!legacy.Matches(interior), "legacy stamps without boundary "
                                          "evidence retain full-content guard");
        auto boundary = glm::ivec3(7);
        boundary[axis] = sign > 0 ? 1 : CHUNK_SIZE - 2;
        world.SetBlock(neighbor * CHUNK_SIZE + boundary, kStone);
        const auto second_plane =
            world.CaptureGeometryRenderInputs(root, catalog);
        Expect(!interior.Matches(second_plane),
               "distance-two neighbor geometry must invalidate the retained "
               "proof");
        boundary[axis] = sign > 0 ? 0 : CHUNK_SIZE - 1;
        world.SetBlock(neighbor * CHUNK_SIZE + boundary, kStone);
        const auto changed = world.CaptureGeometryRenderInputs(root, catalog);
        Expect(!second_plane.Matches(changed),
               "actual neighboring boundary edit rejects retained geometry");
        auto *chunk = world.GetChunkManager().GetChunk(neighbor);
        chunk->SetFluidLocal(boundary, FluidCellState::Flowing(3));
        Expect(
            !changed.Matches(world.CaptureGeometryRenderInputs(root, catalog)),
            "boundary fluid geometry participates in the same content proof");
        const auto fluid = world.CaptureGeometryRenderInputs(root, catalog);
        chunk->ClearFluidLocal(boundary);
        Expect(!fluid.Matches(world.CaptureGeometryRenderInputs(root, catalog)),
               "clearing boundary fluid also invalidates retained geometry");
        const auto resident = world.CaptureGeometryRenderInputs(root, catalog);
        world.GetChunkManager().RemoveChunk(neighbor);
        world.SetBlock(neighbor * CHUNK_SIZE + glm::ivec3(8), kStone);
        Expect(
            !resident.Matches(world.CaptureGeometryRenderInputs(root, catalog)),
            "neighbor reincarnation cannot reuse matching boundary clock "
            "values");
      }
}

} // namespace decor_mesh_test
