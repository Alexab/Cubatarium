#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestShaderProgramFailureAtomicity(bool gles)
{
  using namespace cutum;
  const std::string version =
      gles ? "#version 300 es\nprecision highp float;precision highp int;\n"
           : "#version 330 core\n";
  const auto vertex =
      version +
      "out vec3 linkedValue;void main(){"
      "linkedValue=vec3(1,0,0);vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.-1.,0,1);}";
  const auto fragment =
      version + "in vec3 linkedValue;uniform float uValue;"
                "out vec4 color;void main(){color=vec4(linkedValue*uValue,1);}";
  const auto bad_vertex = version + "void main(){ invalid_shader_tokens; }";
  const auto bad_fragment = version + "void main(){ invalid_fragment_tokens; }";
  // Some desktop drivers accept a vec3 -> vec4 varying. A shared active
  // uniform with incompatible types must fail at link time on GL and GLES.
  const auto link_vertex = version + "uniform float linkConflict;"
                                     "void main(){gl_Position=vec4(linkConflict,0.,0.,1.);}";
  const auto bad_link = version + "uniform vec4 linkConflict;out vec4 color;"
                                  "void main(){color=linkConflict;}";
  UShaderProgram program;
  Expect(!program.CreateFromStrings(bad_vertex, fragment) &&
             !program.IsValid() && program.GetProgramID() == 0,
         "failed first shader compilation exposes no program");
  Expect(!program.CreateFromStrings(link_vertex, bad_link) && !program.IsValid(),
         "failed first shader link exposes no program");
  Expect(program.CreateFromStrings(vertex, fragment) && program.IsValid(),
         "shader program recovers after failed initial candidates");
  const auto previous = program.GetProgramID();
  const auto location = program.GetUniformLocation("uValue");
  Expect(location >= 0, "working program caches its active uniform");
  ProbeWorkingProgram(program, "uValue");
  const auto preserved = [&]()
  {
    GLint linked = 0;
    glGetProgramiv(previous, GL_LINK_STATUS, &linked);
    Expect(program.GetProgramID() == previous && program.IsValid() && linked &&
               program.GetUniformLocation("uValue") == location,
           "failed shader replacement retains linked predecessor and uniform "
           "cache");
    ProbeWorkingProgram(program, "uValue");
  };
  Expect(!program.CreateFromStrings(bad_vertex, fragment),
         "malformed vertex candidate is rejected");
  preserved();
  Expect(!program.CreateFromStrings(vertex, bad_fragment),
         "malformed fragment candidate is rejected");
  preserved();
  Expect(!program.CreateFromStrings(link_vertex, bad_link),
         "unlinked shader candidate is rejected");
  preserved();
  Expect(!program.CreateFromFiles("__missing_shader_vertex__",
                                  "__missing_shader_fragment__"),
         "missing shader sources cannot replace a working program");
  preserved();
  std::string replacement = fragment;
  replacement.replace(replacement.find("uValue"), 6, "uReplacement");
  replacement.replace(replacement.find("uValue"), 6, "uReplacement");
  Expect(program.CreateFromStrings(vertex, replacement) &&
             program.GetProgramID() != previous && !glIsProgram(previous) &&
             program.GetUniformLocation("uValue") == -1 &&
             program.GetUniformLocation("uReplacement") >= 0,
         "successful shader replacement retires predecessor and clears uniform "
         "cache");
  ProbeWorkingProgram(program, "uReplacement");
  UShaderManager manager;
  const auto cached = manager.CreateShaderFromStrings("kept", vertex, fragment);
  Expect(cached && !manager.CreateShaderFromStrings("kept", link_vertex, bad_link) &&
             manager.GetShader("kept") == cached && cached->IsValid(),
         "manager keeps prior named program after rejected replacement");
  ProbeWorkingProgram(*cached, "uValue");
  Expect(glGetError() == GL_NO_ERROR,
         "shader failure cases leave no GL errors");
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestProductionGreedyPrograms(bool gles, bool packed)
{
  const std::string root = std::string(CUBATARIUM_SOURCE_DIR) + "/shaders/";
  const std::string directory = root + (gles ? "gles/" : "");
  if (!gles)
  {
    TestFluidSilhouetteCoverage(directory);
    TestFluidPageCheck(directory);
  }
  for (const std::string file :
       {"vshader_greedy.glsl", "vshader_cross_instanced.glsl"})
  {
    cutum::UShaderProgram program;
    Expect(program.CreateFromFiles(directory + file,
                                   directory + "fshader_greedy.glsl"),
           "production greedy/Cross vertex and fragment shader pair links");
    GLint linked = 0;
    glGetProgramiv(program.GetProgramID(), GL_LINK_STATUS, &linked);
    Expect(linked == GL_TRUE,
           "production program reports actual GL link success");
    float alpha = 0;
    glGetUniformfv(program.GetProgramID(),
                   program.GetUniformLocation("uFluidAlpha"), &alpha);
    Expect(alpha == 1.f,
           "production greedy/Cross default alpha is explicitly opaque");
    const auto previous = program.GetProgramID();
    program.Use();
    Expect(
        program.CreateFromFiles(directory + file,
                                directory + "fshader_greedy.glsl"),
        "file shader defaults initialize before replacing an active program");
    GLint active = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &active);
    Expect(static_cast<GLuint>(active) == previous,
           "candidate file defaults restore prior active GL program");
    program.Use();
    Expect(!glIsProgram(previous),
           "using file successor releases deleted active predecessor");
    program.Unuse();
  }
  if (packed)
  {
    cutum::UShaderProgram program;
    Expect(program.CreateFromFiles(root + "vshader_packed_greedy.glsl",
                                   root + "fshader_greedy.glsl"),
           "production desktop packed shader pair links");
  }
  for (const bool skinned : {false, true})
  {
    cutum::UShaderProgram program;
    Expect(program.CreateFromFiles(
               directory +
                   (skinned ? "vshader_creature_skinned.glsl" : "vshader.glsl"),
               directory + (skinned ? "fshader_creature_skinned.glsl"
                                    : "fshader_creature.glsl")),
           "production rigid/skinned creature shader pair links");
    std::array<float, 4> tint{};
    glGetUniformfv(program.GetProgramID(), program.GetUniformLocation("uTint"),
                   tint.data());
    Expect(tint == std::array<float, 4>({1, 1, 1, 1}),
           "production creature default tint is white on desktop and GLES");
    const std::pair<const char *, float> defaults[] = {
        {"uCreatureLitEnabled", 0.f}, {"uEnvMinAmbient", .12f},
        {"uEnvDayFactor", 1.f},       {"uEnvNightFactor", 0.f},
        {"uEnvSkyLightScale", 1.f},   {"uCreatureFogFactor", 0.f},
        {"uFogEnabled", 0.f}};
    for (const auto &entry : defaults)
    {
      float value = -1;
      const auto location = program.GetUniformLocation(entry.first);
      Expect(location >= 0, "creature default uniform remains active");
      glGetUniformfv(program.GetProgramID(), location, &value);
      Expect(
          std::abs(value - entry.second) < .001f,
          "production creature file defaults preserve lighting and fog policy");
    }
    std::array<float, 2> light{};
    glGetUniformfv(program.GetProgramID(),
                   program.GetUniformLocation("uCreatureLight"), light.data());
    Expect(light == std::array<float, 2>({1, 0}),
           "creature default light is direct sky only");
  }
  Expect(glGetError() == GL_NO_ERROR,
         "production shader loading has no GL errors");
}
#endif

void TestFirstComputedLightPublication(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    bool use_gpu_bindings)
{
  using namespace cutum;
  enum class ProofCase
  {
    Current,
    InvalidatedInFlight,
    Uncertified
  };
  for (const auto proof_case :
       {ProofCase::Current, ProofCase::InvalidatedInFlight,
        ProofCase::Uncertified})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.GetChunkManager().EnsureChunk({1, 0, 0});
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 root(0);
    world.SetBlock({4, 4, 4}, kStone);
    world.SetBlock({15, 8, 8}, kStone);
    auto *chunk = world.GetChunkManager().GetChunk(root);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto result =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(result.chunks.size() == 1 && result.inputs_complete,
           "first publication fixture has known physical inputs");
    chunk->ReplaceComputedLightVolume(*result.chunks[0].padded_light, true,
                                      true);
    Expect(chunk->GetLightFieldRevision() > 0,
           "nonzero field revision exercises unpublished first-light debt");
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    if (proof_case != ProofCase::Uncertified)
      Expect(world.RecordLightCalculation(result, catalog) == 1,
             "first publication fixture installs physical calculation proof");

    if (proof_case != ProofCase::Uncertified)
    {
      const auto captured = ChunkMeshSnapshot::Capture(world, root, 1);
      Expect(captured.certifiedPaddedLight,
             "normal capture selects current padded physical output");
      auto *neighbor = world.GetChunkManager().GetChunk({1, 0, 0});
      neighbor->SetLightLocal({0, 8, 8}, 0, 15);
      const auto recaptured = ChunkMeshSnapshot::Capture(world, root, 1);
      Expect(captured.InputsStillValid(world) &&
                 recaptured.certifiedPaddedLight &&
                 recaptured.GetLightPacked({16, 8, 8}) ==
                     result.chunks[0]
                         .padded_light
                         ->cells[SectionLightVolume::Index(16, 8, 8)] &&
                 recaptured.GetLightPacked({16, 8, 8}) !=
                     neighbor->GetLightPackedLocal({0, 8, 8}),
             "poisoned neighbor light cannot alter certified capture or "
             "invalidate it");
      const auto direct = UGreedyMesher::BuildChunkMesh(world, root, registry);
      const auto immutable =
          UGreedyMesher::BuildChunkMesh(recaptured, registry);
      Expect(
          direct.size() == immutable.size(),
          "direct and immutable geometry agree with poisoned adjacent field");
      for (size_t i = 0; i < direct.size(); ++i)
        Expect(
            direct[i].LightPacked == immutable[i].LightPacked,
            "direct world face lighting uses same certified volume as capture");
    }

    if (proof_case == ProofCase::Current && !use_gpu_bindings)
    {
      UChunkMeshCache epoch_cache;
      int prepare_calls = 0;
      epoch_cache.SetPrepareRenderLightFn(
          [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
              const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            ++prepare_calls;
            return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                            light);
          });
      auto input = ChunkMeshSnapshot::Capture(world, root, 0);
      input.sourceWorldEpoch = epoch_cache.GetCaptureStore().WorldEpoch();
      epoch_cache.GetCaptureStore().BumpWorldEpoch();
      Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, input, registry),
             "old captured epoch cannot borrow current epoch for GPU light "
             "preparation");
      Expect(prepare_calls == 0,
             "stale source epoch is rejected before any resource callback");
      auto current = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
          epoch_cache, world, root);
      auto missing = current;
      missing.sourceWorldEpoch = 0;
      Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, missing, registry),
             "unowned raw capture cannot acquire current render epoch");
      auto future = current;
      ++future.sourceWorldEpoch;
      Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, future, registry) &&
                 prepare_calls == 0,
             "future source epoch cannot allocate renderer resources");
      Expect(ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, current, registry),
             "current capture owner epoch can prepare a compatible binding");
      Expect(
          !epoch_cache.GetCaptureStore().TryCommit(
              root, 0, epoch_cache.GetCaptureStore().WorldEpoch(), input,
              nullptr),
          "capture store cannot relabel old owned snapshot with current epoch");
      auto stored = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
          epoch_cache, world, root, 0);
      Expect(
          stored && stored->sourceWorldEpoch ==
                        epoch_cache.GetCaptureStore().WorldEpoch(),
          "capture store returns its captured owner epoch in snapshot value");
      epoch_cache.SetPrepareRenderLightFn(
          [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
              const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            epoch_cache.GetCaptureStore().BumpWorldEpoch();
            return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                            light);
          });
      Expect(
          !ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(epoch_cache, world,
                                                            current, registry),
          "resource callback epoch transition cannot publish an old candidate");
      auto worker_input = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
          epoch_cache, world, root);
      UAsyncMeshBuilder builder(1);
      Expect(builder.Enqueue(worker_input, registry) &&
                 builder.WaitIdleFor(std::chrono::seconds(5)),
             "actual worker accepts owned geometry snapshot");
      auto completed = builder.DrainCompleted(1);
      Expect(completed.size() == 1 &&
                 completed[0].sourceWorldEpoch ==
                     worker_input.sourceWorldEpoch &&
                 completed[0].sourceWorldEpoch != completed[0].submitEpoch,
             "actual worker carries capture epoch independently of submission "
             "epoch");
      const auto capture_epoch = worker_input.sourceWorldEpoch;
      const auto incarnation = worker_input.inputStamps[0].incarnation;
      Expect(capture_epoch && incarnation && completed.size() == 1 &&
                 completed[0].stageTrace.world_epoch == capture_epoch &&
                 completed[0].stageTrace.incarnation == incarnation &&
                 !completed[0].stageTrace.attempt_id,
             "a worker without a demand record traces its actual capture identity");
      for (int mismatch = 0; mismatch < 3; ++mismatch)
      {
        auto demands = std::make_shared<UChunkRenderDemandStore>();
        demands->NoteDemand(root, 1, 1, 0, 1.0, capture_epoch + (mismatch == 1),
                            incarnation + (mismatch == 2));
        const auto attempt = demands->Find(root)->active_attempt_id;
        builder.SetRenderDemandStore(demands);
        Expect(attempt && builder.Enqueue(worker_input, registry) &&
                   builder.WaitIdleFor(std::chrono::seconds(5)),
               "enqueue the same geometry against a versioned demand");
        const auto rows = builder.DrainCompleted(1);
        Expect(rows.size() == 1 && rows[0].stageTrace.world_epoch == capture_epoch &&
                   rows[0].stageTrace.incarnation == incarnation &&
                   rows[0].stageTrace.attempt_id == (mismatch ? 0 : attempt),
               "only matching world and chunk identities supply a trace attempt");
      }
      epoch_cache.SetPrepareRenderLightFn({});
      Expect(!ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                 epoch_cache, world, input, registry) &&
                 ChunkMeshCaptureAdmissionTestAccess::PrepareOnly(
                     epoch_cache, world, worker_input, registry),
             "capture epoch authority also applies without an optional GPU "
             "callback");
    }
    SectionRenderLightBindings gpu_bindings;
    UChunkMeshCache cache;
    if (use_gpu_bindings && proof_case == ProofCase::Current)
    {
      const auto source = world.CaptureRenderLightSnapshot(root);
      Expect(
          source && gpu_bindings.BeginWorld(
                        cache.GetCaptureStore().WorldEpoch(),
                        source->GeometryInputs().world_geometry_identity, 16,
                        8u * SectionLightVolume::CellCount, 8),
          "actual certified GPU resource store initializes in current world");
    }
    bool reject_resource = false;
    int prepare_calls = 0;
    if (proof_case == ProofCase::Current)
      cache.SetPrepareRenderLightFn(
          [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
              const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            ++prepare_calls;
            if (reject_resource)
              return {};
            if (use_gpu_bindings)
              return gpu_bindings.Prepare(epoch, geometry, light);
            return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                            light);
          });
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus(root, 4, 1);
    cache.MarkDirtyPriority(root);
    Expect(cache.GetLiveDirtyFirstMeshCount() == 1,
           "fixture owns an explicit first-mesh ticket");
    const auto geom = cache.GetChunkMeshRevision(root);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(root, geom, chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                      chunk->GetIncarnation());
    if (proof_case != ProofCase::Uncertified)
      demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                         chunk->GetLightFieldRevision(),
                                         chunk->GetBlockIdRevision());
    Expect(demand.Find(root)->published_light_rev == 0,
           "fixture has no predecessor publication");
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world,
                                                                   root, geom)
               .has_value(),
           "fixture captures exact current first-mesh inputs");
    const auto scheduled =
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    if (scheduled.Scheduled != 1)
      std::cerr << "first-light fixture scheduled=" << scheduled.Scheduled
                << " dirty=" << cache.GetDirtyCount()
                << " first_cap=" << cache.GetLastFirstMeshScheduleEffectiveCap()
                << " skips=" << cache.GetLastMeshDirtyScheduleSkipN()
                << " snapshot_skips="
                << cache.GetLastMeshDirtyScheduleSkipSnapshotN()
                << " other_skips=" << cache.GetLastMeshDirtyScheduleSkipOtherN()
                << " capture=" << cache.HasPendingCaptureWork(root) << '\n';
    Expect(scheduled.Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "one actual asynchronous first-mesh job completes");
    if (proof_case == ProofCase::InvalidatedInFlight)
      world.SetLightingConfigurationIdentity(
          2); // Full mode, different proof input.
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    if (proof_case == ProofCase::InvalidatedInFlight)
    {
      Expect(!cache.HasDrawableGreedyMesh(root) && cache.HasPendingDirty(),
             "proof lost after capture cannot publish a normal first image or "
             "lose its retry obligation");
      continue;
    }
    Expect(cache.HasDrawableGreedyMesh(root),
           "first publication produces actual geometry");
    if (proof_case == ProofCase::Uncertified)
    {
      Expect(cache.HasProvisionalLightPreview(root),
             "computed-looking bytes without a proof remain explicit preview");
      Expect(!cache.GetPublishedRenderLightSnapshot(root),
             "preview publication cannot invent a certified physical field "
             "snapshot");
      continue;
    }
    Expect(!cache.HasProvisionalLightPreview(root) && !cache.HasPendingDirty(),
           "current computed field publishes once without preview/remesh "
           "bootstrap");
    Expect(cache.GetMeshedLightRevision(root) == chunk->GetLightFieldRevision(),
           "first publication carries the computed field revision");
    const auto published_geometry =
        cache.GetPublishedGeometryRenderInputs(root);
    const auto physical_light = world.CaptureRenderLightSnapshot(root);
    const auto published_light = cache.GetPublishedRenderLightSnapshot(root);
    Expect(published_geometry && physical_light && published_light &&
               physical_light->MatchesGeometry(*published_geometry) &&
               published_light->MatchesGeometry(*published_geometry) &&
               published_light->FieldIncarnation() ==
                   physical_light->FieldIncarnation() &&
               published_light->FieldRevision() ==
                   physical_light->FieldRevision(),
           "actual asynchronous publication retains compatible "
           "geometry/catalog/profile provenance");
    SectionRenderLightBindings sync_gpu_bindings;
    CountingPhysicalMesher sync_mesher;
    UChunkMeshCache sync_cache;
    auto sync_settings = settings;
    sync_settings.AsyncMeshing = false;
    sync_cache.SetRenderSettings(sync_settings);
    sync_cache.SetMesherBackend(&sync_mesher);
    sync_cache.RebuildAll(world, registry);
    if (use_gpu_bindings)
      Expect(sync_gpu_bindings.BeginWorld(
                 sync_cache.GetCaptureStore().WorldEpoch(),
                 published_geometry->world_geometry_identity, 16,
                 8u * SectionLightVolume::CellCount, 8),
             "synchronous cache owns its independent capture epoch GPU scope");
    sync_cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (use_gpu_bindings)
            return sync_gpu_bindings.Prepare(epoch, geometry, light);
          return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                          light);
        });
    sync_cache.RebuildChunkImmediate(world, registry, root);
    const auto sync_geometry =
        sync_cache.GetPublishedGeometryRenderInputs(root);
    const auto sync_light = sync_cache.GetPublishedRenderLightSnapshot(root);
    Expect(
        sync_geometry && sync_light &&
            physical_light->MatchesGeometry(*sync_geometry) &&
            sync_light->MatchesGeometry(*sync_geometry),
        "actual synchronous publication retains compatible source provenance");
    cache.UpdateVisibleInstances(Frustum{}, glm::mat4(1.0f), {4, 4, 8});
    const auto *batch = FindGreedyBatchForBlock(
        cache, cache.GetGreedyOpaqueCutoutRefs(), kStone);
    Expect(batch && !batch->vertices.empty(),
           "first publication has an inspectable draw payload");
    for (const auto &vertex : batch->vertices)
      Expect(vertex.lightPreview == 0.0f,
             "normal first publication does not retain encoded preview bits");
    const auto binding = cache.GetPublishedRenderLightBinding(root);
    Expect(binding &&
               binding->Matches(epoch, *published_geometry, *published_light) &&
               batch->renderLightBinding == binding,
           "actual async publication and drawable batch own compatible "
           "resource lease");
    if (use_gpu_bindings)
    {
#if defined(SECTION_LIGHT_BINDING_DRIVER)
      UGreedyGpuBackend backend;
      GreedyGpuPassCache gpu_pass;
      backend.RefreshPassRefs(gpu_pass, cache, cache.GetGreedyOpaqueCutoutRefs(),
                              cache.GetMeshRevision(), cache.GetCullRevision(), 1);
      size_t root_batches = 0;
      for (const auto &gpu_batch : gpu_pass.batches)
        if (gpu_batch.chunkCoord == root)
        {
          ++root_batches;
          Expect(gpu_batch.renderLightBinding == binding,
                 "actual GPU publication carries source CPU artifact light lease");
        }
      Expect(root_batches > 0, "actual GPU publication retains first root mesh");
      backend.DestroyPass(gpu_pass);
      // A drawable uploaded before physical-resource admission was enabled
      // has identical geometry but no lease. A later metadata-only source
      // publication must not reuse that untyped predecessor indefinitely.
      GreedyMeshBatch legacy = *batch;
      legacy.renderLightBinding.reset();
      GreedyGpuPassCache legacy_pass;
      legacy_pass.passId = GreedyGpuPassId::Opaque;
      backend.RefreshPass(legacy_pass, {legacy}, cache.GetMeshRevision(),
                          cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 !legacy_pass.batches[0].renderLightBinding,
             "legacy GPU fixture has real unchanged geometry without field lease");
      std::unordered_set<glm::ivec3, IVec3Hash> drained;
      cache.ConsumeGeometryDirtyChunks(drained);
      cache.BeginGpuPassDirtyFrame();
      const auto cpu_publications = cache.GetPublishCount(root);
      std::vector<GreedyBatchRef> root_refs;
      for (const auto &ref : cache.GetGreedyOpaqueCutoutRefs())
        if (ref.chunkCoord == root)
          root_refs.push_back(ref);
      backend.RefreshPassRefs(legacy_pass, cache, root_refs,
                              cache.GetMeshRevision(), cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 legacy_pass.batches[0].renderLightBinding == binding,
             "GPU reuse cannot omit newly admitted source artifact light lease");
      Expect(cache.GetPublishCount(root) == cpu_publications,
             "field admission repair does not run another CPU geometry publication");
      backend.DestroyPass(legacy_pass);
      backend.RefreshPass(legacy_pass, {legacy}, cache.GetMeshRevision(),
                          cache.GetCullRevision(), 1);
      cache.ConsumeGeometryDirtyChunks(drained);
      cache.BeginGpuPassDirtyFrame();
      backend.RefreshPassRefs(legacy_pass, cache, {}, cache.GetMeshRevision(),
                              cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 legacy_pass.batches[0].renderLightBinding == binding,
             "retained GPU cohorts admit source light outside current visibility refs");
      backend.DestroyPass(legacy_pass);
      backend.RefreshPass(legacy_pass, {legacy}, cache.GetMeshRevision(),
                          cache.GetCullRevision(), 1);
      // Batch indices belong to a source publication, not to the coordinate.
      // The old opaque material occupied index1 in an older material table;
      // its replacement is the current source cohort's actual index0.
      legacy_pass.batches[0].batchIndex = 1;
      backend.RefreshPassRefs(legacy_pass, cache, {}, cache.GetMeshRevision(),
                              cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 legacy_pass.batches[0].batchIndex == 0 &&
                 legacy_pass.batches[0].renderLightBinding == binding,
             "field admission reloads current cohort after material indices change");

      // A packed switch is sent to every pass, including those without this
      // coordinate. A miss must leave the other sections' light leases live.
      const auto absent = root + glm::ivec3(1, 0, 0);
      const auto resident_version = legacy_pass.resident_table_revision;
      const auto published_version = legacy_pass.publicationVersion;
      const auto allocation = legacy_pass.batches[0].poolAllocationId;
      for (auto kind : {PublicationDeltaKind::RepresentationSwitch,
                        PublicationDeltaKind::Remove})
      {
        PublicationDelta delta;
        delta.kind = kind;
        delta.coord = absent;
        legacy_pass.PendingGeometryDirty.insert(absent);
        Expect(!backend.ApplyPublicationDelta(legacy_pass, delta) &&
                   !legacy_pass.PendingGeometryDirty.count(absent),
               "absent section clears its pending work without changing the pass");
        Expect(legacy_pass.batches.size() == 1 &&
                   legacy_pass.batches[0].renderLightBinding == binding &&
                   legacy_pass.batches[0].poolAllocationId == allocation &&
                   legacy_pass.resident_table_revision == resident_version &&
                   legacy_pass.publicationVersion == published_version,
               "missing section removal preserves unrelated GPU light binding");
      }
      backend.RefreshPassRefs(legacy_pass, cache, {}, cache.GetMeshRevision(),
                              cache.GetCullRevision(), 1);
      Expect(legacy_pass.batches.size() == 1 &&
                 legacy_pass.batches[0].poolAllocationId == allocation &&
                 legacy_pass.batches[0].renderLightBinding == binding,
             "retained section needs no reupload after unrelated removal");
      backend.RemoveCoord(legacy_pass, root);
      Expect(legacy_pass.batches.empty() &&
                 legacy_pass.resident_table_revision == resident_version + 1 &&
                 legacy_pass.publicationVersion == published_version + 1,
             "switching the actual section retires its batch exactly once");
      backend.DestroyPass(legacy_pass);
#endif
    }
    const auto published_count = cache.GetPublishCount(root);
    const auto previous_vertices = cache.GetGreedyVertexCount();
    // Create real unsatisfied geometry debt. A remesh of identical already
    // published inputs may legitimately be elided by the scheduler.
    world.SetBlock({6, 4, 4}, kStone);
    const auto replacement_result =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(replacement_result.inputs_complete &&
               replacement_result.chunks.size() == 1,
           "resource rejection fixture has fresh calculated physical inputs");
    chunk->ReplaceComputedLightVolume(
        *replacement_result.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(replacement_result, catalog) == 1,
           "geometry edit installs fresh canonical calculation proof");
    cache.MarkDirtyPriority(root);
    demand.NoteDemand(root, cache.GetChunkMeshRevision(root),
                      chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                      chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(),
                                       chunk->GetBlockIdRevision());
    reject_resource = true;
    const auto snapshot =
        ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
    const int before_packed_prepare = prepare_calls;
    Expect(!ChunkMeshCaptureAdmissionTestAccess::CommitPacked(
               cache, world, registry, snapshot) &&
               cache.GetPublishCount(root) == published_count &&
               cache.GetPublishedRenderLightBinding(root) == binding &&
               cache.GetGreedyVertexCount() == previous_vertices,
           "packed commit cannot retire predecessor when resource preparation "
           "fails");
    Expect(prepare_calls == before_packed_prepare + 1,
           "packed failure reaches actual resource preparation callback");
    cache.MarkDirtyPriority(root);
    cache.GetCaptureStore().Invalidate(root);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, root, cache.GetChunkMeshRevision(root))
               .has_value(),
           "resource-rejected async candidate recaptures current geometry");
    const auto retry_schedule =
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    if (retry_schedule.Scheduled != 1)
      std::cerr << "resource retry scheduled=" << retry_schedule.Scheduled
                << " dirty=" << cache.GetDirtyCount()
                << " pending_capture=" << cache.HasPendingCaptureWork(root)
                << " snapshot_skips="
                << cache.GetLastMeshDirtyScheduleSkipSnapshotN()
                << " other_skips=" << cache.GetLastMeshDirtyScheduleSkipOtherN()
                << '\n';
    Expect(retry_schedule.Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "actual async resource-rejection job finishes");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    Expect(cache.GetPublishCount(root) == published_count &&
               cache.GetPublishedRenderLightBinding(root) == binding &&
               cache.HasPendingDirty(),
           "async resource failure retains predecessor and retry obligation");
    reject_resource = false;
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    Expect(cache.GetPublishCount(root) > published_count &&
               !cache.IsGeometryAwaitingLight(root),
           "resource recovery publishes retained async geometry without "
           "rescheduling");

    const auto sync_binding = sync_cache.GetPublishedRenderLightBinding(root);
    const auto sync_count = sync_cache.GetPublishCount(root);
    Expect(bool(sync_binding), "synchronous candidate owns prepared resource");
    sync_cache.SetPrepareRenderLightFn(
        [](uint64_t, const SectionGeometryRenderInputs &,
           const SectionRenderLightSnapshot &)
            -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
    sync_cache.RebuildChunkImmediate(world, registry, root);
    Expect(sync_cache.GetPublishCount(root) == sync_count &&
               sync_cache.GetPublishedRenderLightBinding(root) ==
                   sync_binding &&
               sync_cache.IsGeometryAwaitingLight(root) &&
               !sync_cache.IsChunkMeshDirty(root),
           "immediate resource failure retains predecessor and completed "
           "geometry");
    sync_cache.RebuildDirtyChunksWithStats(world, registry, 100, 0, false, 0);
    Expect(sync_cache.GetPublishCount(root) == sync_count &&
               sync_cache.IsGeometryAwaitingLight(root) &&
               !sync_cache.IsChunkMeshDirty(root),
           "bounded synchronous drain retains geometry while resource is "
           "unavailable");
    for (const bool dead : {false, true})
    {
      sync_cache.SetPrepareRenderLightFn(
          [dead](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                 const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            auto invalid = std::make_shared<TestRenderLightBinding>(
                dead ? epoch : epoch + 1, geometry, light);
            invalid->live = !dead;
            return invalid;
          });
      sync_cache.RebuildChunkImmediate(world, registry, root);
      Expect(
          sync_cache.GetPublishCount(root) == sync_count &&
              sync_cache.GetPublishedRenderLightBinding(root) == sync_binding &&
              sync_cache.IsGeometryAwaitingLight(root) &&
              !sync_cache.IsChunkMeshDirty(root),
          "wrong-epoch or dead prepared resource cannot replace predecessor");
    }
    sync_cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (use_gpu_bindings)
            return sync_gpu_bindings.Prepare(epoch, geometry, light);
          return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                          light);
        });
    sync_cache.RebuildDirtyChunksWithStats(world, registry, 100, 0, false, 0);
    Expect(
        sync_cache.GetPublishCount(root) > sync_count &&
            !sync_cache.IsChunkMeshDirty(root),
        "resource recovery publishes a synchronous successor and drains retry");
    if (use_gpu_bindings)
    {
      const auto words = binding->ShaderWords();
#if defined(SECTION_LIGHT_BINDING_DRIVER)
      ProbeCertifiedBinding(gpu_bindings, binding);
#endif
      Expect(gpu_bindings.Bind(7, 8) &&
                 gpu_bindings.Refresh(binding, epoch, *physical_light) &&
                 binding->ShaderWords() == words,
             "physical field refresh preserves actual GPU binding identity");
      const auto current_binding =
          sync_cache.GetPublishedRenderLightBinding(root);
      const auto current_words = current_binding->ShaderWords();
      const auto current_geometry = current_binding->GeometryInputs();
      const auto before_field_only_count = sync_cache.GetPublishCount(root);
      const auto before_field_only_vertices = sync_cache.GetGreedyVertexCount();
      const auto before_field_only_builds = sync_mesher.builds.load();
      const auto before_field_only_root_builds = sync_mesher.BuildsFor(root);
      const auto sync_epoch = sync_cache.GetCaptureStore().WorldEpoch();
      sync_cache.SetRepairGuardWorld(&world);
      for (const bool emitter_present : {true, false})
      {
        // Diagonal input changes physical transport but none of the seven
        // geometry face stamps used by this already published artifact.
        world.SetBlock({16, 8, 16}, emitter_present ? kFire : BLOCK_AIR);
        const auto changed =
            UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                .Compute(registry);
        Expect(changed.inputs_complete && changed.chunks.size() == 1,
               "diagonal emitter has complete independent physical inputs");
        chunk->ReplaceComputedLightVolume(*changed.chunks[0].padded_light, true,
                                          true);
        Expect(world.RecordLightCalculation(changed, catalog) == 1,
               "diagonal emitter installs current physical calculation proof");
        const auto new_light = world.CaptureRenderLightSnapshot(root);
        Expect(new_light && new_light->MatchesGeometry(current_geometry) &&
                   UnpackBlock(
                       new_light->Volume()
                           ->cells[SectionLightVolume::Index(15, 8, 15)]) ==
                       (emitter_present ? 12 : 0),
               "diagonal emitter changes physical block light without geometry "
               "change");
        auto &sync_demand = sync_cache.GetRenderDemandStore();
        sync_demand.NoteDemand(root, sync_cache.GetChunkMeshRevision(root),
                               chunk->GetLightFieldRevision(), 0, 3.0,
                               sync_epoch, chunk->GetIncarnation());
        sync_demand.NoteLightCalculationSettled(
            root, sync_epoch, chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        sync_cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
        sync_cache.RebuildDirtyChunksWithStats(world, registry, 100, 100, false,
                                               0);
        if (sync_cache.GetPublishedRenderLightBinding(root) !=
                current_binding ||
            !current_binding->Matches(sync_epoch, current_geometry,
                                      *new_light) ||
            sync_cache.GetPublishCount(root) != before_field_only_count ||
            sync_mesher.builds != before_field_only_builds ||
            sync_cache.GetMeshedLightRevision(root) !=
                chunk->GetLightFieldRevision() ||
            sync_cache.GetGreedyVertexCount() != before_field_only_vertices)
          std::cerr << "field-only activation diagnostic emitter="
                    << emitter_present << " same_binding="
                    << (sync_cache.GetPublishedRenderLightBinding(root) ==
                        current_binding)
                    << " binding_matches="
                    << current_binding->Matches(sync_epoch, current_geometry,
                                                *new_light)
                    << " publish=" << sync_cache.GetPublishCount(root) << "/"
                    << before_field_only_count
                    << " builds=" << sync_mesher.builds << "/"
                    << before_field_only_builds
                    << " root_builds=" << sync_mesher.BuildsFor(root) << "/"
                    << before_field_only_root_builds
                    << " emitter_builds=" << sync_mesher.BuildsFor({1, 0, 1})
                    << " light=" << sync_cache.GetMeshedLightRevision(root)
                    << "/" << chunk->GetLightFieldRevision()
                    << " vertices=" << sync_cache.GetGreedyVertexCount() << "/"
                    << before_field_only_vertices
                    << " geom=" << sync_cache.GetChunkMeshRevision(root) << "/"
                    << sync_cache.GetMeshPublishRevs(root).geom_rev
                    << " active=" << sync_cache.HasInflightMeshBuild(root)
                    << " dirty=" << sync_cache.IsChunkMeshDirty(root)
                    << " field_queue="
                    << sync_cache.GetPublishedLightRefreshPendingCount()
                    << '\n';
        Expect(
            sync_cache.GetPublishedRenderLightBinding(root) ==
                    current_binding &&
                current_binding->Matches(sync_epoch, current_geometry,
                                         *new_light) &&
                current_binding->ShaderWords() == current_words &&
                sync_cache.GetPublishCount(root) == before_field_only_count &&
                sync_mesher.BuildsFor(root) == before_field_only_root_builds &&
                sync_cache.GetMeshedLightRevision(root) ==
                    chunk->GetLightFieldRevision() &&
                sync_cache.GetGreedyVertexCount() == before_field_only_vertices,
            "world/cache light-only update preserves binding and geometry "
            "without remeshing");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
        ProbeCertifiedBinding(sync_gpu_bindings, current_binding);
#endif
      }
      {
        SectionRenderLightBindings retirement_store;
        Expect(retirement_store.BeginWorld(
                   sync_epoch, current_geometry.world_geometry_identity, 1,
                   SectionLightVolume::CellCount, 1),
               "one-slot physical resource retirement fixture initializes");
        auto final_owner = retirement_store.Prepare(
            sync_epoch, current_geometry, current_binding->LightSnapshot());
        Expect(bool(final_owner), "one-slot physical resource acquired");
        const std::weak_ptr<SectionRenderLightBinding> destroyed = final_owner;
        glBindBuffer(GL_TEXTURE_2D, 0); // Deliberate caller GL_INVALID_ENUM.
        final_owner.reset();
        Expect(destroyed.expired() &&
                   !retirement_store.Prepare(sync_epoch, current_geometry,
                                             current_binding->LightSnapshot()),
               "failed final invalidation remains owned until explicit "
               "collection");
        retirement_store.CollectRetired();
        glFinish();
        retirement_store.CollectRetired();
        const auto reused = retirement_store.Prepare(
            sync_epoch, current_geometry, current_binding->LightSnapshot());
        Expect(reused && reused->IsLive(),
               "final lease release retries after GL error without leaking "
               "bounded capacity");
      }
      auto wrong_geometry = *published_geometry;
      ++wrong_geometry.stamps[0].content;
      Expect(
          !gpu_bindings.Prepare(epoch + 1, *published_geometry,
                                *physical_light) &&
              !gpu_bindings.Prepare(epoch, wrong_geometry, *physical_light) &&
              !gpu_bindings.Refresh(binding, epoch + 1, *physical_light),
          "wrong logical world epoch and geometry cannot acquire physical GPU "
          "authority");
      Expect(gpu_bindings.BeginWorld(
                 epoch, published_geometry->world_geometry_identity, 16,
                 8u * SectionLightVolume::CellCount, 8) &&
                 !binding->IsLive() &&
                 binding->ShaderWords() == std::array<uint32_t, 4>{} &&
                 !gpu_bindings.Refresh(binding, epoch, *physical_light),
             "world reset invalidates retained leases even with reused logical "
             "epoch");
      const auto replacement =
          gpu_bindings.Prepare(epoch, *published_geometry, *physical_light);
      Expect(replacement && replacement->IsLive() &&
                 replacement->ShaderWords() != words,
             "new world binding cannot alias a retained predecessor handle");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
      ProbeCertifiedBinding(gpu_bindings, replacement);
#endif
    }
    cache.MarkDirty(root);
    cache.GetCaptureStore().Invalidate(root);
    cache.SetIsLightRepairRemeshFn([](glm::ivec3) { return false; });
    ChunkMeshCaptureAdmissionTestAccess::ReserveOneRepair(cache);
    Expect(!ChunkMeshCaptureAdmissionTestAccess::Acquire(cache, world, registry,
                                                         root),
           "ordinary bright remesh cannot consume the repair reservation");
    Expect(cache.PrioritizeVisibleLightRepairRemesh(root),
           "required geometry debt owns explicit priority repair");
    Expect(ChunkMeshCaptureAdmissionTestAccess::Acquire(cache, world, registry,
                                                        root),
           "priority bright geometry repair can spend one reserved capture "
           "credit");
    cache.GetCaptureStore().Invalidate(root);
    Expect(
        !ChunkMeshCaptureAdmissionTestAccess::Acquire(cache, world, registry,
                                                      root),
        "priority repair cannot spend the same bounded capture credit twice");
  }
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
// Keep the handle probe linked through the physical draws, just as the
// engine keeps its shaders alive. On NVIDIA GLES, destroying the point
// program before linking the Cross program intermittently loses all
// coverage on the next indexed draw, even with the correct VBO and MVP.
void InitCrossHandleProbe(cutum::UShaderProgram &probe, bool gles)
{
  const std::string version =
      gles ? "#version 300 es\nprecision highp float;\nprecision highp int;\n"
           : "#version 330 core\n";
  const auto vertex =
      version + "layout(location=6) in uvec4 field; flat out uvec4 handle;"
                "uniform float width;void main(){handle=field;"
                "gl_Position=vec4(-1.+(float(gl_InstanceID)+.5)*2./width,0,0,1);"
                "gl_PointSize=1.;}";
  const auto fragment =
      version + "flat in uvec4 handle; layout(location=0) out uvec4 value;"
                "void main(){value=handle;}";
  Expect(probe.CreateFromStrings(vertex, fragment) && probe.IsValid(),
         "Cross handle probe program compiles and links");
}

void
ProbeCrossGpuHandles(const cutum::CrossGpuBatch &gpu,
                     const std::vector<std::array<uint32_t, 4>> &expected,
                     GLuint program)
{
  GLuint texture = 0, fbo = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI,
               static_cast<GLsizei>(expected.size()), 1, 0, GL_RGBA_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         texture, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "Cross handle integer framebuffer complete");
  glViewport(0, 0, static_cast<GLsizei>(expected.size()), 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glUseProgram(program);
  glUniform1f(glGetUniformLocation(program, "width"), float(expected.size()));
  glBindVertexArray(gpu.vao);
  GLint integer = 0, divisor = 0, stride = 0;
  glGetVertexAttribiv(6, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &integer);
  glGetVertexAttribiv(6, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
  glGetVertexAttribiv(6, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
  Expect(integer && divisor == 1 && stride == sizeof(cutum::CrossInstanceGpu),
         "production Cross VAO transports integer words per instance");
  glDrawArraysInstanced(GL_POINTS, 0, 1, static_cast<GLsizei>(expected.size()));
  std::vector<std::array<uint32_t, 4>> actual(expected.size());
  glReadPixels(0, 0, static_cast<GLsizei>(expected.size()), 1, GL_RGBA_INTEGER,
               GL_UNSIGNED_INT, actual.data());
  Expect(actual == expected,
         "actual Cross instanced draw retains all four artifact handle words");
  glBindVertexArray(0);
  glUseProgram(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &texture);
  Expect(glGetError() == GL_NO_ERROR, "Cross handle probe has no GL errors");
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void ProbeCrossPhysicalShader(
    cutum::UCrossGpuBackend &backend, const cutum::CrossGpuBatch &gpu,
    cutum::SectionRenderLightBindings &owner,
    const std::shared_ptr<cutum::SectionRenderLightBinding> &binding,
    size_t index, glm::ivec3 cell, std::array<uint32_t, 4> expected, bool gles,
    bool override_handle = false, bool invalid_handle = false,
    bool physical_light = true)
{
  using namespace cutum;
  std::ifstream file(std::string(CUBATARIUM_SOURCE_DIR) +
                     (gles ? "/shaders/gles/vshader_cross_instanced.glsl"
                           : "/shaders/vshader_cross_instanced.glsl"));
  std::ostringstream contents;
  contents << file.rdbuf();
  Expect(file.good() && !contents.str().empty(),
         "production Cross vertex shader is available");
  const auto compile = [](GLenum type, const std::string &source)
  {
    const auto shader = glCreateShader(type);
    const auto *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
      char log[4096]{};
      glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
      std::cerr << log << '\n';
    }
    Expect(ok != 0, "production Cross physical shader compiles");
    return shader;
  };
  const auto vs =
      compile(GL_VERTEX_SHADER,
              SectionLightBindingTable::ExpandShaderInterface(contents.str()));
  const std::string version =
      gles ? "#version 300 es\nprecision highp float;precision highp int;\n"
           : "#version 330 core\n";
  const auto fs = compile(
      GL_FRAGMENT_SHADER,
      version + "in float vSkyLight;in float vBlockLight;flat in float "
                "vSectionLightValid;"
                "layout(location=0) out uvec4 value;void main(){value=uvec4("
                "uint(round(vSkyLight*15.)),uint(round(vBlockLight*15.)),"
                "uint(vSectionLightValid),1u);}");
  const auto program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  GLint ok = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  Expect(ok != 0, "production Cross physical shader links");
  GLuint texture = 0, fbo = 0;
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, 1, 1, 0, GL_RGBA_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         texture, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "Cross physical integer framebuffer is complete");
  const std::array<uint32_t, 4> clear{};
  glClearBufferuiv(GL_COLOR, 0, clear.data());
  glViewport(0, 0, 1, 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glUseProgram(program);
  // Place the 1x1 sample inside the authored triangle. Its center in the
  // previous symmetric projection lay on the cards' shared diagonals.
  const glm::mat4 matrix = test::cross_material_reference::AuthoredProjection(
      BlockDecorShape::Cross, cell);
  glUniformMatrix4fv(glGetUniformLocation(program, "mvp_matrix"), 1, GL_FALSE,
                     &matrix[0][0]);
  glUniform1i(glGetUniformLocation(program, "uDecorShape"), 0);
  glUniform1i(glGetUniformLocation(program, "uUseSectionLight"),
              physical_light);
  glUniform1i(glGetUniformLocation(program, "uOverrideSectionLightHandle"),
              override_handle || invalid_handle);
  auto words = owner.PrepareDraw(binding);
  Expect(words && owner.Bind(7, 8),
         "Cross physical range prepares exact field");
  if (invalid_handle)
    *words = {};
  glUniform4uiv(glGetUniformLocation(program, "uSectionLightHandle"), 1,
                words->data());
  const auto incarnation = owner.ShaderIncarnation();
  glUniform2uiv(glGetUniformLocation(program, "uSectionLightTableIncarnation"),
                1, incarnation.data());
  glUniform1i(glGetUniformLocation(program, "uSectionLightAtlas"), 7);
  glUniform1i(glGetUniformLocation(program, "uSectionLightBindings"), 8);
  // Distinguish an uncovered sample from a covered one with incorrect light.
  GLuint coverage = 0, covered = 0;
  glGenQueries(1, &coverage);
  glBeginQuery(GL_ANY_SAMPLES_PASSED, coverage);
  const bool drawn = backend.DrawRange(gpu, index, 1);
  glEndQuery(GL_ANY_SAMPLES_PASSED);
  glGetQueryObjectuiv(coverage, GL_QUERY_RESULT, &covered);
  glDeleteQueries(1, &coverage);
  Expect(drawn, "actual Cross range draw accepts the requested instance");
  std::array<uint32_t, 4> actual{};
  glReadPixels(0, 0, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, actual.data());
  if (!covered || actual != expected)
    std::cerr << "Cross physical index=" << index << " cell=" << cell.x
              << ',' << cell.y << ',' << cell.z << " covered=" << covered
              << " shape=" << int(gpu.shape) << " error=" << glGetError()
              << " actual=" << actual[0] << ',' << actual[1]
              << ',' << actual[2] << ',' << actual[3]
              << " expected=" << expected[0] << ',' << expected[1] << ','
              << expected[2] << ',' << expected[3] << '\n';
  Expect(covered != 0, "Cross physical range covers the authored sample");
  Expect(actual == expected,
         "production Cross shader samples canonical sky/block and validity");
  glBindVertexArray(gpu.vao);
  void *offset = nullptr;
  glGetVertexAttribPointerv(3, GL_VERTEX_ATTRIB_ARRAY_POINTER, &offset);
  Expect(offset == nullptr, "Cross range restores instance base after draw");
  glBindVertexArray(0);
  glUseProgram(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &texture);
  glDeleteProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);
  Expect(glGetError() == GL_NO_ERROR, "Cross physical probe has no GL errors");
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void
TestCrossPassFailureAtomicity(cutum::UBlockRegistry &registry,
                              const cutum::UBlockDefinitionStorage *definitions,
                              GLuint handle_program)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4, 4, 4}, kTallGrass);
  world.SetBlock({20, 4, 4}, kSolidCross);
  RelightJobSpec spec;
  spec.min_world_y = 0;
  spec.max_world_y = 15;
  const auto physical = UChunkRelightSnapshot::CaptureSections(
                            world, spec, {{0, 0, 0}, {1, 0, 0}})
                            .Compute(registry);
  Expect(physical.inputs_complete && physical.chunks.size() == 2,
         "Cross atomic fixture computes real physical fields");
  for (const auto &data : physical.chunks)
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        data.coord, *data.padded_light, true, true);
  Expect(world.RecordLightCalculation(
             physical, registry.GetDefinitionsCatalogSnapshot()) == 2,
         "Cross atomic fixture installs physical proof");
  const std::array<SectionRenderLightSnapshot, 2> fields{
      *world.CaptureRenderLightSnapshot({0, 0, 0}),
      *world.CaptureRenderLightSnapshot({1, 0, 0})};
  SectionRenderLightBindings owner;
  Expect(owner.BeginWorld(
             23, world.GetChunkManager().GetGeometryInputRevisionIdentity(), 16,
             8u * SectionLightVolume::CellCount, 8),
         "Cross atomic physical resource owner initializes");
  using Weak = std::weak_ptr<SectionRenderLightBinding>;
  const auto make_rows = [&](std::vector<Weak> &weak)
  {
    std::vector<CrossInstanceBatch> result;
    weak.clear();
    for (size_t n = 0; n < fields.size(); ++n)
    {
      auto binding = owner.Prepare(23, fields[n].GeometryInputs(), fields[n]);
      Expect(bool(binding),
             "Cross atomic candidate obtains certified physical lease");
      weak.push_back(binding);
      CrossInstanceBatch batch;
      batch.blockId = n ? kSolidCross : kTallGrass;
      CrossInstanceGpu instance;
      instance.center = glm::vec3(float(n * 16 + 4), 4, 4);
      instance.renderLightHandle = binding->ShaderWords();
      AppendCrossInstance(batch, instance, binding);
      result.push_back(std::move(batch));
    }
    return result;
  };
  const auto expired = [](const std::vector<Weak> &weak)
  {
    return std::all_of(weak.begin(), weak.end(),
                       [](const Weak &w) { return w.expired(); });
  };
  const auto all_live = [](const std::vector<Weak> &weak)
  {
    return std::all_of(weak.begin(), weak.end(),
                       [](const Weak &w) { return !w.expired(); });
  };
  const auto words = [](const std::vector<CrossInstanceBatch> &rows)
  {
    std::vector<std::array<uint32_t, 4>> result;
    for (const auto &row : rows)
      result.push_back(row.instances[0].renderLightHandle);
    return result;
  };
  UCrossGpuBackend backend;
  CrossGpuPassCache pass;
  std::vector<Weak> original_weak;
  auto initial = make_rows(original_weak);
  const auto original_words = words(initial);
  Expect(backend.RefreshPass(pass, initial, 1, 1, 1, 1),
         "Cross atomic initial pass publishes");
  initial.clear();
  const std::array<GLuint, 2> original_buffers{pass.batches[0].instanceVbo,
                                               pass.batches[1].instanceVbo};
  const std::array<GLuint, 2> original_vaos{pass.batches[0].vao,
                                            pass.batches[1].vao};
  const auto unchanged = [&]()
  {
    Expect(pass.batches.size() == 2 && pass.meshRevision == 1 &&
               pass.cullRevision == 1 &&
               pass.batches[0].instanceVbo == original_buffers[0] &&
               pass.batches[1].instanceVbo == original_buffers[1] &&
               pass.batches[0].vao == original_vaos[0] &&
               pass.batches[1].vao == original_vaos[1] &&
               all_live(original_weak),
           "failed Cross publication retains complete predecessor buffers "
           "leases and revisions");
    for (size_t n = 0; n < 2; ++n)
      ProbeCrossGpuHandles(pass.batches[n], {original_words[n]}, handle_program);
  };
  std::vector<Weak> rejected_weak;
  auto rejected = make_rows(rejected_weak);
  glBindBuffer(GL_TEXTURE_2D, 0);
  Expect(!backend.RefreshPass(pass, rejected, 2, 2, 2, 2),
         "Cross caller GL error rejects before publication");
  unchanged();
  CrossGpuBackendDriverTestAccess::Fault late{2};
  CrossGpuBackendDriverTestAccess::Arm(backend, late);
  Expect(!backend.RefreshPass(pass, rejected, 2, 2, 2, 2) && late.calls == 2,
         "actual second Cross transfer error rejects whole staged pass");
  CrossGpuBackendDriverTestAccess::Clear(backend);
  rejected.clear();
  Expect(expired(rejected_weak),
         "failed staged Cross uploads release every candidate field lease");
  unchanged();
  Expect(glGetError() == GL_NO_ERROR,
         "handled Cross transfer failure leaves no latent GL error");
  auto invalid_shape = make_rows(rejected_weak);
  invalid_shape[1].shape = static_cast<BlockDecorShape>(255);
  Expect(!backend.RefreshPass(pass, invalid_shape, 2, 2, 2, 2),
         "invalid later Cross shape cannot publish a valid prefix");
  invalid_shape.clear();
  Expect(expired(rejected_weak),
         "invalid shape rollback releases staged field leases");
  unchanged();
  std::vector<Weak> committed_weak;
  auto recovered = make_rows(committed_weak);
  auto expected = words(recovered);
  Expect(backend.RefreshPass(pass, recovered, 2, 2, 2, 2),
         "same desired Cross revision retries successfully after transfer "
         "failure");
  recovered.clear();
  Expect(expired(original_weak) && all_live(committed_weak),
         "atomic swap releases predecessor ownership and keeps only committed "
         "fields");
  for (size_t n = 0; n < 2; ++n)
    ProbeCrossGpuHandles(pass.batches[n], {expected[n]}, handle_program);
  Expect(CrossGpuBackendDriverTestAccess::Fence(backend) != nullptr,
         "retired Cross scratch owns a fence before reuse");
  std::set<GLuint> buffer_names(original_buffers.begin(),
                                original_buffers.end());
  for (const auto &batch : pass.batches)
    buffer_names.insert(batch.instanceVbo);
  Expect(!backend.RefreshPass(pass, {}, 2, 2, 3, 3),
         "Cross same-revision shortcut cannot bypass live desire validation");
  for (uint64_t revision = 3; revision <= 6; ++revision)
  {
    if (revision == 3 || revision == 4)
      CrossGpuBackendDriverTestAccess::Busy(backend);
    else
      CrossGpuBackendDriverTestAccess::Clear(backend);
    std::vector<Weak> next_weak;
    auto next = make_rows(next_weak);
    expected = words(next);
    Expect(
        backend.RefreshPass(pass, next, revision, revision, revision, revision),
        "Cross publishes each successor even when the previous GPU read is busy");
    next.clear();
    Expect(expired(committed_weak),
           "scratch buffers do not retain obsolete physical ownership");
    committed_weak = std::move(next_weak);
    for (size_t n = 0; n < 2; ++n)
    {
      buffer_names.insert(pass.batches[n].instanceVbo);
      ProbeCrossGpuHandles(pass.batches[n], {expected[n]}, handle_program);
    }
  }
  Expect(buffer_names.size() == 4,
         "two Cross batches reuse only two complete sets of instance buffers");
  const auto retired_fence =
      static_cast<GLsync>(CrossGpuBackendDriverTestAccess::Fence(backend));
  Expect(retired_fence && glIsSync(retired_fence),
         "Cross scratch fence remains owned until reuse or shutdown");
  // Keep page owners alive during the sync query. Their final release can
  // create atlas retirement fences and immediately reuse the deleted address.
  std::vector<std::shared_ptr<SectionRenderLightBinding>> closing_leases;
  for (const auto &batch : pass.batches)
    for (const auto &range : batch.lightRanges)
      closing_leases.push_back(range.binding);
  backend.DestroyAll(pass);
  Expect(!CrossGpuBackendDriverTestAccess::Fence(backend) &&
             !glIsSync(retired_fence),
         "Cross shutdown deletes its scratch fence before releasing page owners");
  closing_leases.clear();
  Expect(expired(committed_weak),
         "Cross shutdown releases committed and scratch field leases");
  for (auto buffer : buffer_names)
    Expect(!glIsBuffer(buffer),
           "Cross shutdown deletes active and scratch instance storage");

  UCrossGpuBackend empty_backend;
  CrossGpuPassCache empty;
  std::vector<Weak> first_weak;
  auto first = make_rows(first_weak);
  CrossGpuBackendDriverTestAccess::Fault first_fault{2};
  CrossGpuBackendDriverTestAccess::Arm(empty_backend, first_fault);
  Expect(
      !empty_backend.RefreshPass(empty, first, 1, 1, 1, 1) &&
          empty.batches.empty() && empty.meshRevision == 0 &&
          empty.cullRevision == 0,
      "failed first Cross publication cannot expose a partially uploaded pass");
  CrossGpuBackendDriverTestAccess::Clear(empty_backend);
  Expect(empty_backend.RefreshPass(empty, first, 1, 1, 1, 1),
         "first Cross publication recovers without changing desired revision");
  first.clear();
  empty_backend.DestroyAll(empty);
  Expect(expired(first_weak) && glGetError() == GL_NO_ERROR,
         "initial Cross failure recovery retires all resources cleanly");

  auto selection_rows = make_rows(first_weak);
  Expect(empty_backend.RefreshPass(empty, selection_rows, 7, 9, 7, 9, {1, 1}),
         "Cross selection initially publishes both ready sections");
  const auto second_words = selection_rows[1].instances[0].renderLightHandle;
  Expect(empty_backend.RefreshPass(empty, {selection_rows[1]}, 7, 9, 7, 9,
                                   {0, 1}) &&
             empty.batches.size() == 1 &&
             empty.instanceSelection == std::vector<uint8_t>({0, 1}) &&
             empty.meshRevision == 7 && empty.cullRevision == 9,
         "readiness loss updates actual Cross selection at unchanged mesh and "
         "cull revisions");
  ProbeCrossGpuHandles(empty.batches[0], {second_words}, handle_program);
  const auto selected_buffer = empty.batches[0].instanceVbo;
  CrossGpuBackendDriverTestAccess::Fault selection_fault{1};
  CrossGpuBackendDriverTestAccess::Arm(empty_backend, selection_fault);
  Expect(empty_backend.RefreshPass(empty, {selection_rows[1]}, 7, 9, 7, 9,
                                   {0, 1}) &&
             selection_fault.calls == 0 &&
             empty.batches[0].instanceVbo == selected_buffer,
         "unchanged exact readiness selection reuses its GPU buffers");
  Expect(!empty_backend.RefreshPass(empty, {selection_rows[0]}, 7, 9, 7, 9,
                                    {1, 0}) &&
             selection_fault.calls == 1 &&
             empty.batches[0].instanceVbo == selected_buffer &&
             empty.instanceSelection == std::vector<uint8_t>({0, 1}),
         "failed Cross readiness replacement retains previous selection "
         "identity atomically for retry");
  CrossGpuBackendDriverTestAccess::Clear(empty_backend);
  ProbeCrossGpuHandles(empty.batches[0], {second_words}, handle_program);
  const auto first_words = selection_rows[0].instances[0].renderLightHandle;
  Expect(empty_backend.RefreshPass(empty, {selection_rows[0]}, 7, 9, 7, 9,
                                   {1, 0}) &&
             empty.instanceSelection == std::vector<uint8_t>({1, 0}),
         "Cross readiness recovers without inventing a geometry revision");
  ProbeCrossGpuHandles(empty.batches[0], {first_words}, handle_program);
  selection_rows.clear();
  empty_backend.DestroyAll(empty);
  Expect(expired(first_weak) && empty.instanceSelection.empty() &&
             glGetError() == GL_NO_ERROR,
         "Cross selection shutdown releases exact source ownership and mask");
}
#endif

void TestCrossLightArtifactTransport(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, unsigned handle_program,
    bool gles)
{
  const bool gpu = handle_program != 0;
  using namespace cutum;
  SectionRenderLightBindings owner;
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  UCrossGpuBackend backend;
  CrossGpuPassCache pass;
#endif
  std::weak_ptr<SectionRenderLightBinding> weak_first, weak_second;
  std::vector<std::array<uint32_t, 4>> expected;
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int x : {4, 5, 20, 21})
      world.SetBlock({x, 4, 4}, kTallGrass);
    world.SetBlock({15, 8, 15}, kTallGrass);
    RelightJobSpec spec;
    spec.min_world_y = 0;
    spec.max_world_y = 15;
    const auto physical = UChunkRelightSnapshot::CaptureSections(
                              world, spec, {{0, 0, 0}, {1, 0, 0}})
                              .Compute(registry);
    Expect(physical.inputs_complete && physical.chunks.size() == 2,
           "Cross fixture computes two real physical fields");
    for (const auto &data : physical.chunks)
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          data.coord, *data.padded_light, true, true);
    Expect(world.RecordLightCalculation(
               physical, registry.GetDefinitionsCatalogSnapshot()) == 2,
           "Cross fixture installs physical field provenance");
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.FrustumCulling = false;
    settings.AsyncMeshing = false;
    cache.SetRenderSettings(settings);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    cache.SetPrepareRenderLightFn(
        [&](uint64_t source, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (gpu)
            return owner.PrepareForWorld(source, geometry, light);
          return std::make_shared<TestRenderLightBinding>(source, geometry,
                                                          light);
        });
    cache.RebuildChunkImmediate(world, registry, {0, 0, 0});
    cache.RebuildChunkImmediate(world, registry, {1, 0, 0});
    cache.UpdateVisibleInstances(Frustum{}, glm::mat4(1), glm::vec3(0));
    auto first = cache.GetPublishedRenderLightBinding({0, 0, 0});
    auto second = cache.GetPublishedRenderLightBinding({1, 0, 0});
    Expect(first && second && first != second,
           "Cross section artifacts own distinct physical leases");
    weak_first = first;
    weak_second = second;
    auto flattened = cache.GetCrossBatches();
    Expect(flattened.size() == 1 && flattened[0].instances.size() == 5 &&
               flattened[0].lightRanges.size() == 2,
           "actual cache flatten retains two source section ranges");
    auto filtered =
        FilterCrossInstances(flattened[0], [](const CrossInstanceGpu &i)
                             { return i.center.x >= 5.0f; });
    Expect(filtered.instances.size() == 4 && filtered.lightRanges.size() == 2,
           "actual Cross filter compacts instances and both source ranges");
    size_t covered = 0;
    for (const auto &range : filtered.lightRanges)
    {
      Expect(range.first == covered && range.count > 0 && range.binding,
             "filtered ranges cover each retained instance exactly once");
      for (size_t n = range.first; n < range.first + range.count; ++n)
      {
        const auto &i = filtered.instances[n];
        const auto binding = i.center.x < 16 ? first : second;
        Expect(range.binding == binding &&
                   i.renderLightHandle == binding->ShaderWords(),
               "flatten/filter words and lease belong to the exact original "
               "artifact");
        expected.push_back(i.renderLightHandle);
      }
      covered += range.count;
    }
    Expect(covered == filtered.instances.size(),
           "filtered lease ranges cover whole GPU input");
    if (gpu)
    {
#if defined(SECTION_LIGHT_BINDING_DRIVER)
      Expect(first->ShaderWords() != second->ShaderWords(),
             "actual GPU owner gives source sections distinguishable handles");
      backend.RefreshPass(pass, {filtered}, 1, 1, 1, 1);
      Expect(pass.batches.size() == 1 &&
                 pass.batches[0].lightRanges.size() == 2,
             "production Cross GPU pass owns both field leases");
      ProbeCrossGpuHandles(pass.batches[0], expected, handle_program);
      // The cache can flatten the two sections in either order. The sample
      // must still exercise a nonzero offset in the published instance VBO.
      size_t probe = filtered.instances.size();
      for (size_t i = 0; i < filtered.instances.size(); ++i)
        if (filtered.instances[i].center == glm::vec3(15, 8, 15))
        {
          Expect(probe == filtered.instances.size(), "unique Cross probe cell");
          probe = i;
        }
      Expect(probe > 0 && probe < filtered.instances.size() &&
                 filtered.instances[probe].renderLightHandle == first->ShaderWords(),
             "Cross boundary cell carries the first lease at a nonzero offset");
      ProbeCrossPhysicalShader(backend, pass.batches[0], owner, first, probe,
                               {15, 8, 15}, {15, 0, 1, 1}, gles);
      ProbeCrossPhysicalShader(backend, pass.batches[0], owner, first, probe,
                               {15, 8, 15}, {0, 0, 0, 1}, gles, true, true);
      const auto buffer = pass.batches[0].instanceVbo;
      const auto words = first->ShaderWords();
      world.SetBlock({16, 8, 16}, kFire);
      const auto changed =
          UChunkRelightSnapshot::CaptureSections(world, spec, {{0, 0, 0}})
              .Compute(registry);
      Expect(changed.inputs_complete && changed.chunks.size() == 1,
             "Cross field-only successor has complete real transport inputs");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          {0, 0, 0}, *changed.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 changed, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "Cross field successor installs canonical proof");
      const auto successor = world.CaptureRenderLightSnapshot({0, 0, 0});
      Expect(
          successor && successor->MatchesGeometry(first->GeometryInputs()) &&
              UnpackBlock(successor->Volume()
                              ->cells[SectionLightVolume::Index(15, 8, 15)]) ==
                  12 &&
              owner.Refresh(first, epoch, *successor) &&
              first->ShaderWords() == words,
          "Cross source changes physical light with the same geometry handle");
      ProbeCrossPhysicalShader(backend, pass.batches[0], owner, first, probe,
                               {15, 8, 15}, {15, 12, 1, 1}, gles);
      SectionRenderLightBindings fallback;
      Expect(fallback.BeginWorld(
                 epoch, first->GeometryInputs().world_geometry_identity, 1,
                 SectionLightVolume::CellCount, 1, true),
             "minimal Cross fallback owner initializes");
      auto fallback_binding =
          fallback.Prepare(epoch, first->GeometryInputs(), *successor);
      Expect(fallback_binding && !fallback.IsResident(fallback_binding),
             "minimal Cross owner requires ordered fallback");
      ProbeCrossPhysicalShader(backend, pass.batches[0], fallback,
                               fallback_binding, probe, {15, 8, 15}, {15, 12, 1, 1},
                               gles, true);
      glBindBuffer(GL_ARRAY_BUFFER, buffer);
      const auto bytes = filtered.instances.size() * sizeof(CrossInstanceGpu);
      const auto *mapped = glMapBufferRange(
          GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(bytes), GL_MAP_READ_BIT);
      Expect(mapped &&
                 std::memcmp(mapped, filtered.instances.data(), bytes) == 0,
             "physical Cross light refresh leaves every actual instance byte "
             "unchanged");
      Expect(glUnmapBuffer(GL_ARRAY_BUFFER) == GL_TRUE &&
                 pass.batches[0].instanceVbo == buffer &&
                 pass.meshRevision == 1 && pass.cullRevision == 1,
             "Cross field refresh preserves geometry buffer and publication "
             "revisions");
      glBindBuffer(GL_ARRAY_BUFFER, 0);
      ProbeCrossGpuHandles(pass.batches[0], expected, handle_program);
#endif
    }
  }
  if (gpu)
  {
#if defined(SECTION_LIGHT_BINDING_DRIVER)
    Expect(!weak_first.expired() && !weak_second.expired(),
           "GPU Cross pass retains source fields after CPU geometry cache and "
           "ranges are destroyed");
    ProbeCrossGpuHandles(pass.batches[0], expected, handle_program);
    backend.DestroyAll(pass);
    Expect(weak_first.expired() && weak_second.expired(),
           "GPU pass destruction releases all Cross field leases");
#endif
  }
  else
    Expect(weak_first.expired() && weak_second.expired(),
           "CPU range owners retire with their geometry artifacts");
}

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestMdiLightDrawTable()
{
  using namespace cutum;
  SectionLightDrawTable table;
  std::vector<SectionLightDrawTable::Words> rows{{0x10000001u, 17, 99, 201},
                                                 {0x80000002u, 29, 109, 211},
                                                 {0xf0000003u, 31, 119, 221}};
  const auto original = rows;
  UShaderProgram program;
  std::ifstream file(std::string(CUBATARIUM_SOURCE_DIR) +
                     "/shaders/vshader_greedy.glsl");
  std::ostringstream vertex;
  vertex << file.rdbuf();
  Expect(program.CreateFromStrings(
             vertex.str(),
             "#version 330 core\nflat in uvec4 vSurfaceRenderLightHandle;"
             "layout(location=0) out uvec4 value;"
             "void main(){value=vSurfaceRenderLightHandle;}"),
         "production greedy vertex transports integer MDI light handles");
  GLuint vao = 0, vbo = 0, ebo = 0, color = 0, fbo = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(1, &vbo);
  glGenBuffers(1, &ebo);
  std::vector<GreedyMeshVertex> vertices(18);
  std::vector<uint32_t> indices(18);
  const int corners[] = {0, 1, 2, 0, 2, 3};
  GreedyGpuPassCache cache;
  cache.usesVertexPool = true;
  cache.poolVbo = vbo;
  cache.poolEbo = ebo;
  cache.batches.resize(3);
  for (int n = 0; n < 3; ++n)
  {
    for (int k = 0; k < 6; ++k)
    {
      auto &v = vertices[n * 6 + k];
      v.px =
          -1.f + (n + ((corners[k] == 1 || corners[k] == 2) ? 1 : 0)) * 2.f / 3;
      v.py = corners[k] >= 2 ? 1.f : -1.f;
      indices[n * 6 + k] = k;
    }
    auto &gpu = cache.batches[n];
    gpu.pooled = true;
    gpu.vertexCount = gpu.indexCount = gpu.indexCountGl = 6;
    gpu.vboByteOffset = n * 6 * sizeof(GreedyMeshVertex);
    gpu.eboByteOffset = n * 6 * sizeof(uint32_t);
  }
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(GreedyMeshVertex),
               vertices.data(), GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GreedyMeshVertex),
                        nullptr);
  glEnableVertexAttribArray(0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(uint32_t),
               indices.data(), GL_STATIC_DRAW);
  glGenTextures(1, &color);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, 3, 1, 0, GL_RGBA_INTEGER,
               GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         color, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "MDI light metadata integer target is complete");
  glViewport(0, 0, 3, 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  program.Use();
  program.SetMat4("mvp_matrix", glm::mat4(1));
  UMdiVertexPoolStore store;
  UMdiVertexPoolStore legacy_store(false);
  Expect(!legacy_store.SupportsDrawLightRows(),
         "legacy indirect capability disables base-instance light rows");
  std::vector<DrawElementsIndirectCommand> legacy_commands;
  Expect(legacy_store.BuildIndirectCommandsRange(cache, 0, 3,
                                                 legacy_commands) == 3 &&
             std::all_of(legacy_commands.begin(), legacy_commands.end(),
                         [](const auto &command)
                         { return command.baseInstance == 0; }),
         "legacy indirect producer keeps the reserved command word zero");
  MdiVertexPoolStoreDriverTestAccess::Rebuild(legacy_store, cache);
  std::array<DrawElementsIndirectCommand, 3> legacy_gpu_commands{};
  glBindBuffer(GL_COPY_READ_BUFFER, cache.IndirectCmdsBuffer);
  glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(legacy_gpu_commands),
                     legacy_gpu_commands.data());
  Expect(!cache.IndirectUsesLightRows &&
             std::all_of(legacy_gpu_commands.begin(), legacy_gpu_commands.end(),
                         [](const auto &command)
                         { return command.baseInstance == 0; }),
         "legacy GPU command table keeps reserved base-instance words zero");
  glBindBuffer(GL_COPY_READ_BUFFER, 0);
  const auto draw = [&](bool gpu_commands, bool hidden_middle = false)
  {
    Expect(table.BindAttribute(), "MDI exact metadata attribute binds");
    const uint32_t clear[] = {0, 0, 0, 0};
    glClearBufferuiv(GL_COLOR, 0, clear);
    if (gpu_commands)
    {
      MdiVertexPoolStoreDriverTestAccess::Rebuild(store, cache);
      Expect(store.SubmitIndirectCommandsGpuRange(cache, 0, 3),
             "actual GPU-resident command table submits light-indexed MDI");
    }
    else
    {
      std::vector<DrawElementsIndirectCommand> commands;
      const auto count =
          store.BuildIndirectCommandsRange(cache, 0, 3, commands);
      Expect(count == (hidden_middle ? 2u : 3u),
             "actual CPU indirect builder retains visible command count");
      Expect(store.SubmitIndirectCommands(commands),
             "actual CPU-built indirect commands submit light-indexed MDI");
    }
    table.SignalDrawComplete();
    std::array<SectionLightDrawTable::Words, 3> actual{};
    glReadPixels(0, 0, 3, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, actual.data());
    for (int n = 0; n < 3; ++n)
      Expect(
          actual[n] == (hidden_middle && n == 1 ? SectionLightDrawTable::Words{}
                                                : original[n]),
          "MDI light words match exact artifact after filtering and reorder");
    Expect(glGetError() == GL_NO_ERROR,
           "MDI light metadata draw has no GL errors");
  };
  Expect(table.Prepare(rows), "MDI initial metadata uploads");
  const auto uploads = table.UploadCount();
  Expect(table.Prepare(rows) && table.UploadCount() == uploads,
         "unchanged MDI light handles do not upload any buffer");
  draw(false);
  draw(true);
  std::swap(rows[0], rows[2]);
  std::swap(cache.batches[0], cache.batches[2]);
  Expect(table.Prepare(rows), "MDI row reorder publishes matching metadata");
  draw(false);
  draw(true);
  cache.batches[1].drawInstanceCount = 0;
  draw(false, true);
  cache.batches[1].drawInstanceCount = 1;
  const auto buffer = table.Buffer();
  const auto before_failure = table.UploadCount();
  auto wrong_rows = rows;
  wrong_rows[0][0] ^= 1u;
  SectionLightDrawTableTestAccess::FailTransfer(table, true);
  Expect(!table.Prepare(wrong_rows),
         "actual failed metadata transfer is rejected");
  SectionLightDrawTableTestAccess::FailTransfer(table, false);
  Expect(table.Buffer() == buffer && table.UploadCount() == before_failure,
         "failed MDI update keeps predecessor storage and publication");
  draw(false);
  Expect(table.Prepare(rows),
         "matching predecessor remains reusable after failure");
  // Destruction is context-owned, with the same buffers and shaders still live.
  table.Reset();
  Expect(table.Buffer() == 0, "MDI light table resets all context resources");
  UGreedyGpuBackend backend;
  backend.DestroyPass(cache);
  glBindVertexArray(vao);
  SectionLightDrawTable::DisableAttribute();
  program.Unuse();
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &color);
  glDeleteBuffers(1, &vbo);
  glDeleteBuffers(1, &ebo);
  glDeleteVertexArrays(1, &vao);
}

void TestSurfaceMaterialReference(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool packed)
{
  using namespace cutum;
  static constexpr int width = 32;
  constexpr std::array<uint8_t, 3> texel_rgb{192, 128, 64};
  constexpr std::array<uint8_t, 4> background{17, 31, 47, 255};
  const glm::ivec3 root(-8, -4, 3), origin = root * CHUNK_SIZE;
  const glm::ivec3 saved_floor_cell(-124, -61, 49);
  const int strip_x = saved_floor_cell.x;
  const float floor_y = float(saved_floor_cell.y) + .5f;
  GLint previous_viewport[4]{}, previous_depth_func{};
  GLboolean previous_depth_mask{};
  const bool previous_depth_test = glIsEnabled(GL_DEPTH_TEST);
  const bool previous_dither = glIsEnabled(GL_DITHER);
  glGetIntegerv(GL_VIEWPORT, previous_viewport);
  glGetIntegerv(GL_DEPTH_FUNC, &previous_depth_func);
  glGetBooleanv(GL_DEPTH_WRITEMASK, &previous_depth_mask);

  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (int x = 0; x < CHUNK_SIZE; ++x)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      world.SetBlock({origin.x + x, saved_floor_cell.y, origin.z + z}, kStone);
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto result = UChunkRelightSnapshot::CaptureSections(world, spec, {root}).Compute(registry);
  Expect(result.inputs_complete && result.chunks.size() == 1 &&
             InstallComputedLight(world, result.chunks[0], true, true) &&
             world.RecordLightCalculation(result, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "material reference installs the actual open-sky field certificate");
  const auto field = world.CaptureRenderLightSnapshot(root);
  Expect(field && field->Volume(), "material reference has a canonical padded field");
  // An unobstructed AIR cell above the opaque plane has sky15/block0.
  // This authored expectation is checked before the framebuffer is observed.
  for (int z = 0; z < CHUNK_SIZE; ++z)
    Expect(field->Volume()->cells[SectionLightVolume::Index(
               strip_x - origin.x, saved_floor_cell.y + 1 - origin.y, z)] == 15,
           "material reference independently requires sky15/block0 over its floor");
  SectionRenderLightBindings owner;
  Expect(owner.BeginWorld(57, field->GeometryInputs().world_geometry_identity),
         "material reference initializes real field resources");
  const auto binding = owner.Prepare(57, field->GeometryInputs(), *field);
  Expect(binding && owner.IsResident(binding), "material reference binds the actual field");
  ProbeCertifiedBinding(owner, binding);
  const auto words = owner.PrepareDraw(binding);
  Expect(words.has_value(), "material reference prepares its resident shader handle");

  const std::string directory = std::string(CUBATARIUM_SOURCE_DIR) + "/shaders/";
  UShaderProgram program;
  Expect(program.CreateFromFiles(directory + (packed ? "vshader_packed_greedy.glsl"
                                                    : "vshader_greedy.glsl"),
                                 directory + "fshader_greedy.glsl"),
         "material reference links the production vertex and fragment pair");
  GLuint vao{}, source_buffer{}, texture{}, color{}, depth{}, fbo{};
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(1, &source_buffer);
  if (packed)
  {
    const uint32_t quad[] = {
        uint32_t(strip_x - origin.x) |
            (uint32_t(saved_floor_cell.y - origin.y) << 5u) |
            (16u << 15u) | (1u << 20u) | (4u << 25u),
        0u}; // legacy sky/block are both deliberately zero
    Expect((quad[1] & ((15u << 10u) | (15u << 14u))) == 0,
           "packed material reference source has baked0");
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, source_buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, source_buffer);
  }
  else
  {
    const int corners[]{0, 1, 2, 0, 2, 3};
    std::array<GreedyMeshVertex, 6> vertices{};
    for (size_t n = 0; n < vertices.size(); ++n)
    {
      const int corner = corners[n];
      auto &vertex = vertices[n];
      vertex.px = float(strip_x) + (corner >= 2 ? .5f : -.5f);
      vertex.py = floor_y;
      vertex.pz = float(origin.z) + (corner == 1 || corner == 2 ? 15.5f : -.5f);
      vertex.faceIndex = 4;
      vertex.skyLight = vertex.blockLight = 0;
      vertex.lightPreview = 1;
    }
    glBindBuffer(GL_ARRAY_BUFFER, source_buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STATIC_DRAW);
    const auto attrib = [](GLuint index, GLint size, size_t offset)
    {
      glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, sizeof(GreedyMeshVertex),
                            reinterpret_cast<void *>(offset));
      glEnableVertexAttribArray(index);
    };
    attrib(0, 3, 0);
    attrib(1, 1, offsetof(GreedyMeshVertex, faceIndex));
    attrib(2, 2, offsetof(GreedyMeshVertex, u));
    attrib(3, 1, offsetof(GreedyMeshVertex, skyLight));
    attrib(4, 1, offsetof(GreedyMeshVertex, blockLight));
    attrib(5, 1, offsetof(GreedyMeshVertex, wetness));
    attrib(6, 1, offsetof(GreedyMeshVertex, lightPreview));
  }
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 6, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glGenTextures(1, &color);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glGenTextures(1, &depth);
  glBindTexture(GL_TEXTURE_2D, depth);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, 1, 0,
               GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "material reference color and depth framebuffer is complete");
  glViewport(0, 0, width, 1);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DITHER);
  program.Use();
  glm::mat4 matrix(0.f);
  matrix[2][0] = 2.f / CHUNK_SIZE;
  matrix[0][1] = 2.f;
  matrix[3][0] = -(float(origin.z) + 7.5f) * 2.f / CHUNK_SIZE;
  matrix[3][1] = -float(strip_x) * 2.f;
  matrix[3][3] = 1.f; // clip-z0 independently fixes covered window depth0.5
  program.SetMat4("mvp_matrix", matrix);
  if (packed)
    program.SetIVec3("chunkOrigin", origin);
  program.SetInt("texture0", 0);
  program.SetInt("uSectionLightAtlas", 7);
  program.SetInt("uSectionLightBindings", 8);
  program.SetBool("uUseSurfaceSectionLight", true);
  program.SetBool("uUseSurfaceSectionLightDrawTable", false);
  program.SetInt("uGreedyShaderMode", 0);
  program.SetFloat("uEnvLightDebugMode", 0);
  program.SetFloat("uEnvMinAmbient", 0);
  program.SetFloat("uEnvDayFactor", 1);
  program.SetFloat("uEnvNightFactor", 0);
  program.SetFloat("uEnvSkyLightScale", 1);
  for (const char *uniform : {"uFogEnabled", "uAirFogEnabled", "uUnderwaterFogEnabled",
                              "uEnvWetness", "uEnvPrecipIntensity", "uTextureVariation"})
    program.SetFloat(uniform, 0);
  program.SetFloat("uFluidAlpha", 1);
  program.SetFloat("uLightPreviewOverride", 1);
  program.SetFloat("uLightPreviewFade", 1);
  const auto incarnation = owner.ShaderIncarnation();
  glUniform2uiv(program.GetUniformLocation("uSectionLightTableIncarnation"), 1, incarnation.data());

  // Face4 reverses tile.y but uses v0=0/v1=1 in atlasUVFromWorldPos.
  // With half-texel inset .25, even/odd pixels have V=.625/.375:
  // nearest sampling therefore yields row1/row0, i.e. alpha255/0.
  const auto compare_draw = [&](bool cutout, int pattern, bool wrong_alpha, bool stale)
  {
    std::array<uint8_t, 6 * 2 * 4> texels{};
    for (int row = 0; row < 2; ++row)
      for (int face = 0; face < 6; ++face)
      {
        const size_t index = size_t(row * 6 + face) * 4;
        std::copy(texel_rgb.begin(), texel_rgb.end(), texels.begin() + index);
        texels[index + 3] = pattern == 0 ? 0 : pattern == 1 ? 255 : row * 255;
      }
    Expect(owner.Bind(7, 8), "material reference binds its actual field and table");
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 6, 2, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    const bool alpha_policy = wrong_alpha ? !cutout : cutout;
    program.SetInt("uAlphaCutout", ShouldUseGreedyAlphaCutout(false, false, alpha_policy) ? 1 : 0);
    auto handle = *words;
    if (stale)
      handle[1] ^= 1u;
    glUniform4uiv(program.GetUniformLocation("uSurfaceSectionLightHandle"), 1, handle.data());
    const float clear_color[]{background[0] / 255.f, background[1] / 255.f,
                              background[2] / 255.f, background[3] / 255.f};
    const float clear_depth = 1;
    glClearBufferfv(GL_COLOR, 0, clear_color);
    glClearBufferfv(GL_DEPTH, 0, &clear_depth);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    std::array<uint8_t, width * 4> pixels{};
    std::array<float, width> depths{};
    glReadPixels(0, 0, width, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glReadPixels(0, 0, width, 1, GL_DEPTH_COMPONENT, GL_FLOAT, depths.data());
    size_t mismatches = 0;
    for (int x = 0; x < width; ++x)
    {
      const uint8_t alpha = pattern == 0 ? 0 : pattern == 1 ? 255 : (1 - x % 2) * 255;
      const bool discarded = cutout && alpha == 0;
      const std::array<uint8_t, 4> expected = discarded
          ? background : std::array<uint8_t, 4>{texel_rgb[0], texel_rgb[1], texel_rgb[2], alpha};
      const std::array<uint8_t, 4> actual{pixels[x * 4], pixels[x * 4 + 1],
                                         pixels[x * 4 + 2], pixels[x * 4 + 3]};
      const bool depth_matches = discarded ? depths[x] == 1.f
          : std::abs(depths[x] - .5f) <= 1.f / float((1u << 24u) - 1u);
      const bool mismatch = actual != expected || !depth_matches;
      if (mismatch && !wrong_alpha && !stale && mismatches < 4)
        std::fprintf(stderr,
                     "surface_material_mismatch source=%s material=%s pattern=%d x=%d "
                     "expected_rgba=%d,%d,%d,%d actual_rgba=%d,%d,%d,%d "
                     "expected_depth=%.9g actual_depth=%.9g\n",
                     packed ? "packed" : "cpu", cutout ? "cutout" : "opaque", pattern, x,
                     expected[0], expected[1], expected[2], expected[3],
                     actual[0], actual[1], actual[2], actual[3],
                     discarded ? 1. : .5, double(depths[x]));
      mismatches += mismatch;
    }
    Expect(glGetError() == GL_NO_ERROR, "material reference draw/readback has no GL errors");
    return mismatches;
  };
  for (const bool cutout : {false, true})
  {
    for (int pattern = 0; pattern < 3; ++pattern)
      Expect(compare_draw(cutout, pattern, false, false) == 0,
             "normal physical material RGB, alpha mask and depth match the authored reference");
    Expect(compare_draw(cutout, 1, false, true) == width,
           "stale field handle is detected without changing the reference");
    Expect(compare_draw(cutout, 1, false, false) == 0,
           "restored field handle restores the original normal-color result");
    Expect(compare_draw(cutout, 2, true, false) == width / 2,
           "wrong material alpha policy is detected in the mixed pixel mask");
    Expect(compare_draw(cutout, 2, false, false) == 0,
           "restored alpha policy restores the exact mixed mask and depth");
    std::cout << "surface_material_reference source=" << (packed ? "packed" : "cpu")
              << " material=" << (cutout ? "cutout" : "opaque")
              << " floor_cell=-124,-61,49 baked_sky=0 baked_block=0 canonical_sky=15"
              << " canonical_block=0 gpu_field_cells=8000 pixels=160 mixed_mask=1010"
              << " stale_mismatches=32 alpha_mismatches=16 depth_bits=24 PASS\n";
  }
  program.Unuse();
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteBuffers(1, &source_buffer);
  glDeleteVertexArrays(1, &vao);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &depth);
  glDeleteTextures(1, &color);
  glDeleteTextures(1, &texture);
  glDepthFunc(previous_depth_func);
  glDepthMask(previous_depth_mask);
  if (!previous_depth_test)
    glDisable(GL_DEPTH_TEST);
  if (previous_dither)
    glEnable(GL_DITHER);
  glViewport(previous_viewport[0], previous_viewport[1], previous_viewport[2], previous_viewport[3]);
  Expect(glGetError() == GL_NO_ERROR, "material reference releases its GL objects");
}

void
TestSurfacePhysicalField(cutum::UBlockRegistry &registry,
                         const cutum::UBlockDefinitionStorage *definitions,
                         bool gles, bool packed, bool distant,
                         bool mdi)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 root =
      distant ? glm::ivec3(-2049, -1, -2050) : glm::ivec3(-1);
  const glm::ivec3 origin = root * 16, center = origin + glm::ivec3(8);
  const glm::ivec3 emitter = origin + glm::ivec3(16, 8, 16);
  world.SetBlock(origin + glm::ivec3(8, 1, 8), kTallGrass);
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto calculate = [&]()
  {
    const auto result =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(result.inputs_complete && result.chunks.size() == 1,
           "surface fixture computes complete physical field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        root, *result.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(
               result, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "surface fixture records real calculation proof");
    return *world.CaptureRenderLightSnapshot(root);
  };
  auto field = calculate();
  SectionRenderLightBindings owner;
  Expect(owner.BeginWorld(19, field.GeometryInputs().world_geometry_identity),
         "surface physical GPU owner initializes");
  auto binding = owner.Prepare(19, field.GeometryInputs(), field);
  auto *draw_owner = &owner;
  Expect(binding && owner.IsResident(binding), "surface field is resident");
  const std::string directory = std::string(CUBATARIUM_SOURCE_DIR) +
                                (gles ? "/shaders/gles/" : "/shaders/");
  UShaderProgram program;
  Expect(
      program.CreateFromFiles(directory + (packed ? "vshader_packed_greedy.glsl"
                                                  : "vshader_greedy.glsl"),
                              directory + "fshader_greedy.glsl"),
      "production surface vertex/fragment pair links");
  GLuint vao = 0, vbo = 0, texture = 0, color = 0, fbo = 0, quads = 0, ebo = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(1, &vbo);
  GreedyGpuPassCache mdi_cache;
  UMdiVertexPoolStore mdi_store;
  UMdiVertexPoolStore legacy_store(false);
  SectionLightDrawTable draw_table;
  if (mdi)
  {
    glGenBuffers(1, &ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    const uint32_t indices[] = {0, 1, 2, 3, 4, 5};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
                 GL_STATIC_DRAW);
    mdi_cache.usesVertexPool = true;
    mdi_cache.poolVbo = vbo;
    mdi_cache.poolEbo = ebo;
    mdi_cache.batches.resize(2);
    auto &batch = mdi_cache.batches[1];
    batch.pooled = true;
    batch.vertexCount = batch.indexCount = batch.indexCountGl = 6;
  }
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  const std::array<uint8_t, 4> white{255, 255, 255, 255};
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               white.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glGenTextures(1, &color);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         color, 0);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "surface reference framebuffer is complete");
  if (packed)
    glGenBuffers(1, &quads);
  glViewport(0, 0, 16, 1);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  program.Use();
  program.SetInt("texture0", 0);
  // The actual production fragment shader emits the canonical two channels
  // through its normal light-debug output; no test replacement fragment code.
  program.SetFloat("uEnvLightDebugMode", 1);
  program.SetFloat("uLightPreviewOverride", 1);
  program.SetFloat("uLightPreviewFade", 1);
  program.SetFloat("uFluidAlpha", 1);
  const auto draw = [&](int face, int phase, bool physical, bool invalid,
                        bool normal_material = false)
  {
    const int normal = face == 0 || face == 2   ? 2
                       : face == 1 || face == 3 ? 0
                                                : 1;
    const int u = (normal + 1) % 3;
    const int v = (normal + 2) % 3;
    const bool negative = face == 2 || face == 3 || face == 5;
    glm::vec3 pos(center);
    pos[normal] += negative ? .5f : -.5f;
    glm::mat4 matrix(0.f);
    matrix[u][0] = 2.f / 16;
    matrix[v][1] = 2.f;
    matrix[3][0] = -(float(origin[u]) + 7.5f) * 2.f / 16;
    matrix[3][1] = -float(center[v]) * 2.f;
    matrix[3][3] = 1.f;
    program.SetMat4("mvp_matrix", matrix);
    if (packed)
    {
      glm::ivec3 local(8);
      local[u] = 0;
      local[normal] = negative ? 9 : 7;
      const uint32_t words[] = {uint32_t(local.x) | (uint32_t(local.y) << 5) |
                                    (uint32_t(local.z) << 10) | (16u << 15) |
                                    (1u << 20) | (uint32_t(face) << 25),
                                (15u << 10) | (15u << 14)};
      glBindBuffer(GL_SHADER_STORAGE_BUFFER, quads);
      glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(words), words,
                   GL_DYNAMIC_DRAW);
      glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, quads);
      program.SetIVec3("chunkOrigin", origin);
    }
    else
    {
      const int corners[] = {0, 1, 2, 0, 2, 3};
      std::array<GreedyMeshVertex, 6> vertices{};
      for (int n = 0; n < 6; ++n)
      {
        auto p = pos;
        p[u] = float(origin[u]) +
               (corners[n] == 1 || corners[n] == 2 ? 15.5f : -.5f);
        p[v] += corners[n] >= 2 ? .5f : -.5f;
        auto &vertex = vertices[n];
        vertex.px = p.x;
        vertex.py = p.y;
        vertex.pz = p.z;
        vertex.faceIndex = float(face);
        vertex.skyLight = vertex.blockLight =
            1; // deliberately wrong baked data
        vertex.lightPreview = 1;
      }
      glBindBuffer(GL_ARRAY_BUFFER, vbo);
      glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(),
                   GL_DYNAMIC_DRAW);
      const auto attrib = [](GLuint index, GLint size, size_t offset)
      {
        glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE,
                              sizeof(GreedyMeshVertex),
                              reinterpret_cast<void *>(offset));
        glEnableVertexAttribArray(index);
      };
      attrib(0, 3, 0);
      attrib(1, 1, offsetof(GreedyMeshVertex, faceIndex));
      attrib(2, 2, offsetof(GreedyMeshVertex, u));
      attrib(3, 1, offsetof(GreedyMeshVertex, skyLight));
      attrib(4, 1, offsetof(GreedyMeshVertex, blockLight));
      attrib(5, 1, offsetof(GreedyMeshVertex, wetness));
      if (!gles)
        attrib(6, 1, offsetof(GreedyMeshVertex, lightPreview));
    }
    auto handle = draw_owner->PrepareDraw(binding);
    Expect(handle && draw_owner->Bind(7, 8),
           "surface exact field prepares for draw");
    if (invalid)
      *handle = {};
    glUniform4uiv(program.GetUniformLocation("uSurfaceSectionLightHandle"), 1,
                  handle->data());
    const auto incarnation = draw_owner->ShaderIncarnation();
    glUniform2uiv(program.GetUniformLocation("uSectionLightTableIncarnation"),
                  1, incarnation.data());
    program.SetBool("uUseSurfaceSectionLight", physical);
    if (mdi)
    {
      Expect(draw_table.Prepare({{}, *handle}) && draw_table.BindAttribute(),
             "physical surface MDI table prepares nonzero source row");
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    for (unsigned submit = 0; submit < (mdi ? 4u : 1u); ++submit)
    {
      const bool use_draw_table = mdi && submit < 2;
      program.SetBool("uUseSurfaceSectionLightDrawTable", use_draw_table);
      const auto uniform_handle =
          use_draw_table ? SectionLightDrawTable::Words{} : *handle;
      glUniform4uiv(program.GetUniformLocation("uSurfaceSectionLightHandle"), 1,
                    uniform_handle.data());
      GLint atlas_name = 0, table_name = 0;
      if (normal_material)
      {
        const auto scalar = [&](const char *name) {
          GLint value = -1;
          glGetUniformiv(program.GetProgramID(), program.GetUniformLocation(name), &value);
          return value;
        };
        GLint active_program = 0, active_vao = 0, active_fbo = 0, texture_name = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &active_program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &active_vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &active_fbo);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture_name);
        glActiveTexture(GL_TEXTURE7);
        glGetIntegerv(GL_TEXTURE_BINDING_3D, &atlas_name);
        glActiveTexture(GL_TEXTURE8);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &table_name);
        glActiveTexture(GL_TEXTURE0);
        SectionLightDrawTable::Words bound_handle{};
        std::array<uint32_t, 2> bound_incarnation{};
        GLfloat debug_mode = -1.f;
        glGetUniformuiv(program.GetProgramID(), program.GetUniformLocation("uSurfaceSectionLightHandle"), bound_handle.data());
        glGetUniformuiv(program.GetProgramID(), program.GetUniformLocation("uSectionLightTableIncarnation"), bound_incarnation.data());
        glGetUniformfv(program.GetProgramID(), program.GetUniformLocation("uEnvLightDebugMode"), &debug_mode);
        Expect(static_cast<GLuint>(active_program) == program.GetProgramID() &&
                   static_cast<GLuint>(active_vao) == vao && static_cast<GLuint>(active_fbo) == fbo &&
                   static_cast<GLuint>(texture_name) == texture && atlas_name && table_name &&
                   scalar("texture0") == 0 && scalar("uSectionLightAtlas") == 7 &&
                   scalar("uSectionLightBindings") == 8 && scalar("uUseSurfaceSectionLight") == 1 &&
                   scalar("uUseSurfaceSectionLightDrawTable") == int(use_draw_table) &&
                   debug_mode == 0.f && bound_handle == uniform_handle && bound_incarnation == incarnation,
               "actual material draw uses the prepared physical handle and normal shader mode");
        if (use_draw_table)
        {
          GLint row_buffer = 0, enabled = 0, integer = 0, divisor = 0;
          glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &row_buffer);
          glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled);
          glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &integer);
          glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
          Expect(row_buffer && static_cast<GLuint>(row_buffer) == draw_table.Buffer() &&
                     enabled && integer && divisor == 1,
                 "actual MDI vertex array binds the instanced integer field row");
        }
      }
      const float clear[] = {0, 0, 0, 0};
      glClearBufferfv(GL_COLOR, 0, clear);
      if (!mdi)
        glDrawArrays(GL_TRIANGLES, 0, 6);
      else if (submit == 0)
      {
        std::vector<DrawElementsIndirectCommand> commands;
        Expect(mdi_store.BuildIndirectCommandsRange(mdi_cache, 1, 2,
                                                    commands) == 1 &&
                   (!normal_material || commands[0].baseInstance == 1) &&
                   mdi_store.SubmitIndirectCommands(commands),
               "physical surface uses production CPU indirect command at row1");
      }
      else if (submit == 1)
      {
        MdiVertexPoolStoreDriverTestAccess::Rebuild(mdi_store, mdi_cache);
        Expect(mdi_store.SubmitIndirectCommandsGpuRange(mdi_cache, 1, 2),
               "physical surface uses production GPU-resident command at row1");
      }
      else if (submit == 2)
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
      else
      {
        std::vector<DrawElementsIndirectCommand> commands;
        Expect(legacy_store.BuildIndirectCommandsRange(mdi_cache, 1, 2,
                                                       commands) == 1 &&
                   commands[0].baseInstance == 0 &&
                   legacy_store.SubmitIndirectCommands(commands),
               "legacy indirect surface draws exact uniform field with "
               "reserved zero");
      }
      std::array<uint8_t, 64> actual{};
      glReadPixels(0, 0, 16, 1, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
      // Independent source signature for the original phase 1, face 4.
      // Sky 15 contributes .18. Source distance is 24-x; block level is
      // max(0,x-10), with settled strength .9 and ambient floor .005.
      constexpr std::array<uint8_t, 16> material_rgb{
          46, 46, 46, 46, 46, 46, 46, 46, 46, 46, 46, 46, 46, 47, 62, 77};
      for (int x = 0; x < 16; ++x)
      {
        glm::ivec3 cell(center);
        cell[u] = origin[u] + x;
        const int distance = std::abs(cell.x - emitter.x) +
                             std::abs(cell.y - emitter.y) +
                             std::abs(cell.z - emitter.z);
        const int sky = phase == 2 ? 0 : 15;
        // The test catalog's fire emits14; AIR attenuates by1 per axial step.
        const int block = phase == 1 ? std::max(0, 14 - distance) : 0;
        const std::array<uint8_t, 4> expected =
            normal_material ? std::array<uint8_t, 4>{material_rgb[x], material_rgb[x], material_rgb[x], 255}
            : physical && invalid ? std::array<uint8_t, 4>{0, 0, 0, 0}
            : physical ? std::array<uint8_t, 4>{uint8_t(sky * 17),
                                                uint8_t(block * 17), 0, 255}
                       : std::array<uint8_t, 4>{255, 255, 0, 255};
        const std::array<uint8_t, 4> value{actual[x * 4], actual[x * 4 + 1],
                                           actual[x * 4 + 2],
                                           actual[x * 4 + 3]};
        if (value != expected)
          std::cerr << "surface packed=" << packed << " phase=" << phase
                    << " normal_material=" << normal_material << " gles=" << gles << " submit=" << submit
                    << " face=" << face << " cell=" << cell.x << ',' << cell.y
                    << ',' << cell.z << " actual=" << int(value[0]) << ','
                    << int(value[1]) << ',' << int(value[3])
                    << " expected=" << int(expected[0]) << ','
                    << int(expected[1]) << ',' << int(expected[3]) << '\n';
        Expect(
            value == expected,
            "production surface fragment matches independent per-cell light");
      }
      Expect(glGetError() == GL_NO_ERROR,
             "surface physical draw has no GL errors");
      if (normal_material)
      {
        const char *commands[]{"mdi_cpu_command_row1", "mdi_gpu_command_row1",
                               "direct_indexed", "mdi_legacy_reserved_zero"};
        std::cout << "surface_normal_material backend=" << (gles ? "gles" : "desktop")
                  << " command=" << (mdi ? commands[submit] : "direct_arrays")
                  << " atlas=" << atlas_name << " table=" << table_name
                  << " draw_table=" << use_draw_table << " rgba_candidates=16"
                  << " first_rgb=" << int(actual[0]) << " final_rgb="
                  << int(actual[52]) << ',' << int(actual[56]) << ',' << int(actual[60])
                  << " alpha=255 PASS\n";
      }
    }
    if (mdi)
      draw_table.SignalDrawComplete();
  };
  for (int phase = 0; phase < 3; ++phase)
  {
    if (phase == 1)
    {
      const auto previous_words = binding->ShaderWords();
      world.SetBlock(emitter,
                     kFire); // diagonal source, outside seven geometry inputs
      field = calculate();
      Expect(field.MatchesGeometry(binding->GeometryInputs()) &&
                 owner.Refresh(binding, 19, field) &&
                 binding->ShaderWords() == previous_words,
             "surface field changes without geometry or handle replacement");
    }
    else if (phase == 2)
    {
      world.SetBlock(emitter, BLOCK_AIR);
      for (int x = origin.x - 16; x < origin.x + 32; ++x)
        for (int z = origin.z - 16; z < origin.z + 32; ++z)
          world.SetBlock({x, 15, z}, kStone);
      field = calculate();
      binding = owner.Prepare(19, field.GeometryInputs(), field);
      Expect(binding != nullptr,
             "canonical dark surface owns actual zero field");
    }
    for (int face = 0; face < 6; ++face)
      draw(face, phase, true, false);
    if (!packed)
      draw(127, phase, true, false);
    if (phase == 1 && !packed && !distant)
    {
      if (mdi)
        Expect(glMultiDrawElementsIndirect != nullptr,
               "actual desktop normal material profile exposes MDI");
      const bool dither = glIsEnabled(GL_DITHER);
      const bool framebuffer_srgb = !gles && glIsEnabled(GL_FRAMEBUFFER_SRGB);
      glDisable(GL_DITHER);
      if (!gles) glDisable(GL_FRAMEBUFFER_SRGB);
      program.SetFloat("uEnvLightDebugMode", 0);
      program.SetFloat("uEnvSkyLightScale", 1);
      for (const char *uniform : {"uEnvDayFactor", "uEnvNightFactor", "uEnvMinAmbient", "uFogEnabled",
                                  "uAirFogEnabled", "uUnderwaterFogEnabled", "uEnvWetness",
                                  "uEnvPrecipIntensity", "uTextureVariation"})
        program.SetFloat(uniform, 0);
      draw(4, phase, true, false, true);
      program.SetFloat("uEnvLightDebugMode", 1);
      program.SetFloat("uEnvSkyLightScale", 0);
      if (dither) glEnable(GL_DITHER);
      if (framebuffer_srgb) glEnable(GL_FRAMEBUFFER_SRGB);
    }
  }
  draw(4, 2, true, true);
  draw(4, 2, false,
       true); // Flat/baked mode never reads invalid physical handle.
  SectionRenderLightBindings fallback;
  Expect(fallback.BeginWorld(19, field.GeometryInputs().world_geometry_identity,
                             1, SectionLightVolume::CellCount, 1, true),
         "surface minimal-capacity owner initializes");
  binding = fallback.Prepare(19, field.GeometryInputs(), field);
  Expect(binding && !fallback.IsResident(binding),
         "surface minimal-capacity field uses ordered fallback");
  draw_owner = &fallback;
  for (int face = 0; face < 6; ++face)
    draw(face, 2, true, false);
  program.Unuse();
  if (mdi)
  {
    draw_table.Reset();
    UGreedyGpuBackend backend;
    backend.DestroyPass(mdi_cache);
    glDeleteBuffers(1, &ebo);
  }
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (quads)
    glDeleteBuffers(1, &quads);
  glDeleteBuffers(1, &vbo);
  glDeleteVertexArrays(1, &vao);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &color);
  glDeleteTextures(1, &texture);
  if (!gles && !distant && !mdi)
    TestSurfaceMaterialReference(registry, definitions, packed);
}

void
TestCrossCanonicalDark(cutum::UBlockRegistry &registry,
                       const cutum::UBlockDefinitionStorage *definitions,
                       bool gles)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4, 4, 4}, kTallGrass);
  // Every path around this roof to the sample exceeds the maximum indirect
  // light reach of15cells; no emitter is present. Expected sky/block is0/0.
  for (int x = -16; x < 32; ++x)
    for (int z = -16; z < 32; ++z)
      world.SetBlock({x, 15, z}, kStone);
  RelightJobSpec spec;
  spec.min_world_y = 0;
  spec.max_world_y = 31;
  const auto field =
      UChunkRelightSnapshot::CaptureSections(world, spec, {{0, 0, 0}})
          .Compute(registry);
  Expect(field.inputs_complete && field.chunks.size() == 1 &&
             field.chunks[0]
                     .padded_light->cells[SectionLightVolume::Index(4, 4, 4)] ==
                 0,
         "roofed Cross fixture independently expects canonical zero light");
  world.GetChunkManager().ReplaceComputedSectionLightVolume(
      {0, 0, 0}, *field.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(
             field, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "roofed Cross fixture records completed physical proof");
  const auto light = world.CaptureRenderLightSnapshot({0, 0, 0});
  SectionRenderLightBindings owner;
  auto binding = owner.PrepareForWorld(37, light->GeometryInputs(), *light);
  Expect(bool(binding), "canonical dark Cross source obtains a valid binding");
  CrossInstanceBatch batch;
  batch.blockId = kTallGrass;
  CrossInstanceGpu instance;
  instance.center = {4, 4, 4};
  instance.skyLight = instance.blockLight =
      1; // Deliberately wrong baked values.
  instance.renderLightHandle = binding->ShaderWords();
  AppendCrossInstance(batch, instance, binding);
  UCrossGpuBackend backend;
  CrossGpuPassCache pass;
  Expect(backend.RefreshPass(pass, {batch}, 1, 1, 1, 1),
         "canonical dark Cross geometry publishes");
  ProbeCrossPhysicalShader(backend, pass.batches[0], owner, binding, 0,
                           {4, 4, 4}, {0, 0, 1, 1}, gles);
  ProbeCrossPhysicalShader(backend, pass.batches[0], owner, binding, 0,
                           {4, 4, 4}, {15, 15, 1, 1}, gles, true, true, false);
  backend.DestroyAll(pass);
  cutum::test::cross_material_reference::Run(registry, definitions, kStone, kTallGrass, kFire, gles);
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestEvictedLightBindingReuse(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 old_coord(-2, -1, 0), new_coord(2, -1, 0);
  const auto old_origin = old_coord * CHUNK_SIZE;
  const auto new_origin = new_coord * CHUNK_SIZE;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(old_origin + glm::ivec3(4), kStone);
  world.SetBlock(new_origin + glm::ivec3(4), kStone);
  world.SetBlock(new_origin + glm::ivec3(8), kFire);

  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  for (const auto coord : {old_coord, new_coord})
  {
    const auto result = UChunkRelightSnapshot::CaptureSections(world, spec, {coord})
                            .Compute(registry);
    Expect(result.inputs_complete && result.chunks.size() == 1 &&
               result.chunks[0].coord == coord && result.chunks[0].padded_light &&
               InstallComputedLight(world, result.chunks[0], true, true) &&
               world.RecordLightCalculation(result, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "eviction fixture computes and certifies each physical field");
  }
  const auto original = world.CaptureRenderLightSnapshot(old_coord);
  const auto successor = world.CaptureRenderLightSnapshot(new_coord);
  Expect(original && successor && original->Volume()->cells != successor->Volume()->cells,
         "eviction fixture has distinct predecessor and successor light values");

  SectionRenderLightBindings resources;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.GpuPackedMeshing = false;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Full;
  cache.SetRenderSettings(settings);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  Expect(resources.BeginWorld(epoch, original->GeometryInputs().world_geometry_identity,
                              1, SectionLightVolume::CellCount, 1),
         "eviction fixture initializes one resident page and binding");
  cache.SetPrepareRenderLightFn(
      [&](uint64_t source_epoch, const SectionGeometryRenderInputs &geometry,
          const SectionRenderLightSnapshot &light) {
        return resources.Prepare(source_epoch, geometry, light);
      });
  cache.RebuildChunkImmediate(world, registry, old_coord);
  Expect(cache.HasDrawableGreedyMesh(old_coord) && cache.GetPublishCount(old_coord) == 1,
         "normal synchronous mesh path publishes the predecessor");

  UGreedyGpuBackend backend;
  GreedyGpuPassCache pass;
  pass.passId = GreedyGpuPassId::Opaque;
  std::vector<GreedyBatchRef> refs;
  cache.AppendGreedyPassBatchRefs(old_coord, false, refs);
  backend.RefreshPassRefs(pass, cache, refs, cache.GetMeshRevision(), cache.GetCullRevision(), 1);
  Expect(pass.batches.size() == 1 &&
             pass.batches.front().renderLightBinding == cache.GetPublishedRenderLightBinding(old_coord) &&
             resources.IsResident(pass.batches.front().renderLightBinding),
         "actual GPU draw cohort holds the published predecessor lease");
  const auto refresh = [&](const std::vector<GreedyBatchRef> &visible) {
    GreedyGpuRefreshTelem stats;
    UGreedyGpuBackend::BindRefreshTelem(&stats);
    backend.RefreshPassRefs(pass, cache, visible, cache.GetMeshRevision(), cache.GetCullRevision(), 1);
    UGreedyGpuBackend::BindRefreshTelem(nullptr);
    return stats.reusedPass;
  };
  const auto originalId = pass.batches.front().poolAllocationId;
  Expect(refresh(refs) && pass.batches.front().poolAllocationId == originalId,
         "unchanged refs reuse the exact resident cohort");
  Expect(!refresh({}) && pass.batches.size() == 1, "hidden resident rows require reconciliation");
  auto different = refs;
  different[0].batchIndex ^= 1;
  // A stale material index must take the ordinary path even with identical epochs.
  Expect(!refresh(different), "changed reference cannot skip publication");
  Expect(pass.batches.size() == 1 && pass.batches.front().renderLightBinding ==
             cache.GetPublishedRenderLightBinding(old_coord), "stale ref retains current physical lease");
  const std::weak_ptr<SectionRenderLightBinding> old_lease = pass.batches.front().renderLightBinding;
  const auto old_words = resources.PrepareDraw(pass.batches.front().renderLightBinding);
  Expect(old_words.has_value(), "predecessor lease prepares a resident draw");

  RenderImageCensus image_names;
  resources.InspectRenderImages(image_names);
  const auto before = image_names.Read();
  constexpr auto logical_bytes = SectionLightVolume::CellCount + 2 * 4 * sizeof(uint32_t);
  const auto have_extent = [](const RenderImageSnapshot &snapshot, GLenum target, GLint format,
                              GLint width, GLint height, GLint depth) {
    return std::any_of(snapshot.images.begin(), snapshot.images.end(), [&](const auto &image) {
      if (image.target != target || image.levels.size() != 1)
        return false;
      const auto &level = image.levels.front();
      return level.format == format && level.width == width &&
             level.height == height && level.depth == depth;
    });
  };
  const auto matches_budget = [&](const RenderImageSnapshot &snapshot) {
    constexpr int width = SectionLightVolume::Width;
    return snapshot.contextAvailable && !snapshot.failedQueries && snapshot.images.size() == 2 &&
           snapshot.logicalBytes == logical_bytes &&
           have_extent(snapshot, GL_TEXTURE_3D, GL_R8UI, width, width, width) &&
           have_extent(snapshot, GL_TEXTURE_2D, GL_RGBA32UI, 2, 1, 1);
  };
  Expect(matches_budget(before),
         "actual one-page atlas and metadata image match the configured budget");
  CertifiedBindingReadback readback(3);
  readback.Submit(resources, *old_words, old_origin, 0);
  cache.RemoveChunk(old_coord);
  const auto acquire_successor = [&]() {
    return resources.Prepare(epoch, successor->GeometryInputs(), *successor);
  };
  Expect(!cache.HasDrawableGreedyMesh(old_coord) && !cache.GetPublishedRenderLightBinding(old_coord) &&
             resources.IsResident(pass.batches.front().renderLightBinding) && !acquire_successor(),
         "eviction removes the cache publication while the draw lease still owns the only page");
  backend.DestroyPass(pass);
  Expect(old_lease.expired() && !acquire_successor(),
         "last draw release retires the page before the caller collects its GPU fence");
  // Wait for completion after releasing the lease and defer all readbacks
  // until the exact slot has been reused.
  glFinish();
  resources.CollectRetired();
  cache.RebuildChunkImmediate(world, registry, new_coord);
  const auto current = cache.GetPublishedRenderLightBinding(new_coord);
  Expect(cache.HasDrawableGreedyMesh(new_coord) && cache.GetPublishCount(new_coord) == 1 &&
             resources.IsResident(current),
         "normal mesh publication reuses the released page once its fence completes");
  const auto new_words = resources.PrepareDraw(current);
  Expect(new_words && (*new_words)[0] == (*old_words)[0] &&
             (*new_words)[1] == (*old_words)[1] + 1 &&
             (*new_words)[2] == (*old_words)[2] && (*new_words)[3] == (*old_words)[3],
         "same atlas and binding slot is reused with a new generation");
  // Probe the old words at the successor origin to test generation rejection.
  readback.Submit(resources, *old_words, new_origin, 1);
  readback.Submit(resources, *new_words, new_origin, 2);
  const auto previous_pixels = readback.Read(0);
  const auto stale_pixels = readback.Read(1);
  const auto current_pixels = readback.Read(2);
  const auto &old_cells = original->Volume()->cells;
  const auto &new_cells = successor->Volume()->cells;
  Expect(std::equal(previous_pixels.begin(), previous_pixels.end(), old_cells.begin()) &&
             std::all_of(stale_pixels.begin(), stale_pixels.end(), [](uint32_t value) { return value == 256; }) &&
             std::equal(current_pixels.begin(), current_pixels.end(), new_cells.begin()),
         "queued predecessor samples survive reuse, stale words are rejected, and new words read the successor");
  const auto after = image_names.Read();
  Expect(matches_budget(after) &&
             std::equal(before.images.begin(), before.images.end(), after.images.begin(),
                        [](const auto &a, const auto &b) {
                          return a.name == b.name && a.logicalBytes == b.logicalBytes;
                        }),
         "reclamation and reuse keep the original driver images and logical allocation");
  GreedyGpuPassCache transparent;
  transparent.passId = GreedyGpuPassId::Transparent;
  GreedyMeshBatch water;
  water.Transparent = true;
  water.vertices.resize(3);
  water.indices = {0, 1, 2};
  water.renderLightBinding = current;
  backend.RefreshPass(transparent, {water}, 1, 1, 1);
  auto &pool = transparent.VertexPool;
  const auto vbo = pool.VertexBuffer(), ebo = pool.IndexBuffer();
  const auto bytes = pool.CapacityBytes();
  const auto id = transparent.batches.at(0).poolAllocationId;
  const auto owners = current.use_count();
  pool.SignalDrawComplete();
  backend.ClearPass(transparent);
  backend.ClearPass(transparent);
  Expect(transparent.batches.empty() && !transparent.usesVertexPool &&
             !transparent.IndirectCullReady && current.use_count() == owners - 1 &&
             pool.CapacityBytes() == bytes && glIsBuffer(vbo) && glIsBuffer(ebo),
         "empty transparent pass releases old draw and binding but keeps the stores");
  glFinish();
  pool.BeginUploadFrame();
  backend.RefreshPass(transparent, {water}, 1, 1, 1);
  Expect(transparent.batches.size() == 1 && pool.VertexBuffer() == vbo && pool.IndexBuffer() == ebo &&
             transparent.batches.front().poolAllocationId != id && !pool.ConsumeDoubleFreeN() &&
             pool.DebugLiveFreeRetiredDisjoint() && current.use_count() == owners,
         "returning water reuses safe storage with a fresh allocation and binding");
  backend.DestroyPass(transparent);
  Expect(!glIsBuffer(vbo) && !glIsBuffer(ebo) && !pool.CapacityBytes(),
         "final destruction still deletes the retained transparent pool");
  std::cout << "section_light_binding_eviction_driver_test: PASS slot=" << (*new_words)[0]
            << " old_generation=" << (*old_words)[1] << " new_generation=" << (*new_words)[1]
            << " old_cells=" << old_cells.size() << " stale_cells=" << stale_pixels.size()
            << " new_cells=" << new_cells.size() << " logical_image_bytes=" << logical_bytes << '\n';
}

void
TestOrderedFieldBindings(cutum::UBlockRegistry &registry,
                         const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock({4, 4, 4}, kStone);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  std::vector<glm::ivec3> targets;
  for (int x = 0; x < 7; ++x)
    targets.push_back({x, 0, 0});
  RelightJobSpec spec;
  spec.min_world_y = 0;
  spec.max_world_y = 15;
  spec.include_known_air_outputs = true;
  const auto initial =
      UChunkRelightSnapshot::CaptureSections(world, spec, targets)
          .Compute(registry);
  Expect(initial.inputs_complete && initial.chunks.size() == targets.size(),
         "ordered resource fixture computes all requested physical fields");
  for (const auto &output : initial.chunks)
  {
    Expect(bool(output.padded_light), "computed field retains its padded volume");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        output.coord, *output.padded_light, true, true);
  }
  Expect(world.RecordLightCalculation(initial, catalog) == targets.size(),
         "ordered resource fixture has seven actual certified physical fields");
  const auto root = world.CaptureRenderLightSnapshot({0, 0, 0});
  Expect(bool(root), "root physical field is available");
  constexpr uint64_t epoch = 17;
  SectionRenderLightBindings owner;
  Expect(!owner.BeginWorld(0, root->GeometryInputs().world_geometry_identity),
         "zero source epoch cannot initialize physical resource authority");
  Expect(owner.BeginWorld(epoch, root->GeometryInputs().world_geometry_identity,
                          8, 8u * SectionLightVolume::CellCount, 8, true),
         "bounded physical owner reserves ordered fallback inside eight pages");
  std::vector<std::shared_ptr<SectionRenderLightBinding>> bindings;
  for (auto coord : targets)
  {
    const auto field = world.CaptureRenderLightSnapshot(coord);
    Expect(bool(field), "each requested physical field is computed");
    auto binding = owner.Prepare(epoch, field->GeometryInputs(), *field);
    Expect(binding && binding->IsLive() && owner.IsResident(binding),
           "all seven permanent page/table slots are genuinely occupied");
    bindings.push_back(std::move(binding));
  }
  const auto original_words = bindings[0]->ShaderWords();
  world.SetBlock({16, 8, 16}, kFire);
  const auto changed =
      UChunkRelightSnapshot::CaptureSections(world, spec, {{0, 0, 0}})
          .Compute(registry);
  Expect(changed.inputs_complete && changed.chunks.size() == 1 &&
             bool(changed.chunks[0].padded_light),
         "diagonal emitter computes a complete successor field");
  world.GetChunkManager().ReplaceComputedSectionLightVolume(
      changed.chunks[0].coord, *changed.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(changed, catalog) == 1,
         "diagonal emitter installs new physical light without root geometry "
         "edit");
  const auto updated = world.CaptureRenderLightSnapshot({0, 0, 0});
  Expect(
      updated && updated->MatchesGeometry(bindings[0]->GeometryInputs()) &&
          updated->FieldRevision() != root->FieldRevision(),
      "field-only successor is compatible and has changed physical revision");
  {
    SectionRenderLightBindings isolated;
    Expect(glGetError() == GL_NO_ERROR, "clean context before injecting caller errors");
    glBindBuffer(GL_TEXTURE_2D, 0); // Deliberate GL_INVALID_ENUM, no state change.
    auto first = isolated.PrepareForWorld(epoch, root->GeometryInputs(), *root);
    Expect(first && isolated.IsResident(first) && glGetError() == GL_NO_ERROR,
           "a caller error cannot suppress first physical light publication");
    const auto words = first->ShaderWords();
    glBindBuffer(GL_TEXTURE_2D, 0);
    Expect(isolated.Refresh(first, epoch, *updated) && isolated.IsResident(first) &&
               first->ShaderWords() == words && glGetError() == GL_NO_ERROR,
           "a caller error cannot block an in-place field refresh");
    ProbeCertifiedBinding(isolated, first);
    glBindBuffer(GL_TEXTURE_2D, 0);
    auto next = isolated.Prepare(epoch, bindings[1]->GeometryInputs(),
                                 bindings[1]->LightSnapshot());
    Expect(next && isolated.IsResident(next) && glGetError() == GL_NO_ERROR,
           "caller errors are isolated on later preparations too");
    ProbeCertifiedBinding(isolated, next);

    // Rebuilding a section can temporarily leave its successor without
    // a field. The Cross and packed predecessors still own their own light.
    const auto previous = first->LightSnapshot().FieldRevision();
    const auto missing = PrepareRetainedSectionLightDraw(isolated, first, std::nullopt);
    const auto unrelated = PrepareRetainedSectionLightDraw(
        isolated, first, next->LightSnapshot());
    Expect(missing && unrelated && *missing == words && *unrelated == words &&
               first->LightSnapshot().FieldRevision() == previous,
           "draw the certified predecessor while successor light is unavailable");
    ProbeCertifiedBinding(isolated, first);
    Expect(!PrepareRetainedSectionLightDraw(owner, first, updated),
           "a different owner cannot draw the retained lease");
    isolated.Reset();
    Expect(!PrepareRetainedSectionLightDraw(isolated, first, std::nullopt),
           "reset still revokes a retained lease");
  }
  Expect(owner.Refresh(bindings[0], epoch, *updated) && bindings[0]->IsLive() &&
             !owner.IsResident(bindings[0]) &&
             bindings[0]->ShaderWords() == original_words,
         "full atlas field refresh defers sampling without changing geometry "
         "handles");
  ProbeCertifiedBinding(owner, bindings[0]);
  for (size_t n = 1; n < bindings.size(); ++n)
    ProbeCertifiedBinding(owner, bindings[n]);
  owner.CollectRetired();
  Expect(
      owner.PrepareDraw(bindings[0]).has_value() &&
          owner.IsResident(bindings[0]) &&
          bindings[0]->ShaderWords() == original_words,
      "retired page recovery promotes field without geometry handle rewrite");
  ProbeCertifiedBinding(owner, bindings[0]);
  SectionRenderLightBindings minimum;
  Expect(minimum.BeginWorld(epoch,
                            root->GeometryInputs().world_geometry_identity, 1,
                            SectionLightVolume::CellCount, 1, true),
         "single-page physical owner initializes ordered-only budget");
  auto deferred = minimum.Prepare(epoch, updated->GeometryInputs(), *updated);
  Expect(deferred && deferred->IsLive() && !minimum.IsResident(deferred) &&
             deferred->ShaderWords() == std::array<uint32_t, 4>{},
         "metadata/page exhaustion retains certified source for explicit "
         "ordered draw");
  ProbeCertifiedBinding(minimum, deferred);
  auto other = minimum.Prepare(epoch, bindings[1]->GeometryInputs(),
                               bindings[1]->LightSnapshot());
  Expect(other && other->IsLive(),
         "second geometry artifact needs no additional GPU slot");
  ProbeCertifiedBinding(minimum, other);
  ProbeCertifiedBinding(minimum, deferred);
  Expect(!minimum.Prepare(epoch + 1, updated->GeometryInputs(), *updated) &&
             !minimum.Refresh(deferred, epoch + 1, *updated),
         "capacity fallback cannot bypass source epoch proof");
  minimum.Reset();
  Expect(!deferred->IsLive() && !other->IsLive() &&
             !minimum.PrepareDraw(deferred),
         "world reset invalidates CPU-backed fallback leases too");
}
#endif

} // namespace decor_mesh_test
