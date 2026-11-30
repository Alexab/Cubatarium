#pragma once

#include "Test/BlockEmissionWorldRetryFixture.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Lighting/PersistedSectionLight.h"

namespace cutum::field_lifecycle_regression_fixture
{
using namespace light_only_catalog_cutover_fixture;
using block_emission_world_retry_fixture::Scene;

inline const glm::ivec3 HaloEmitter{22, 4, 4};
inline const glm::ivec3 HaloSample{17, 4, 4};
inline constexpr const char *White = "s5_cutover_white";

inline void PrepareScene(Scene &scene)
{
  const std::array<std::string, 6> stems{White, White, White, White, White, White};
  BlockDefinition receiver;
  receiver.Name = "s5_cutover_receiver";
  receiver.Physics = BlockPhysicsProfile::Solid();
  auto source = receiver;
  source.Name = "s5_cutover_emitter";
  source.Lighting.Emission = 14;
  scene.Merge->RegisterRuntimeBlock(receiver, stems);
  scene.Merge->RegisterRuntimeBlock(source, stems);
  const auto flush = scene.Merge->FlushRuntimeOverlay();
  Require(flush.PatchedDescriptors.size() == 2 && flush.RemovedBlockIds.empty() &&
              scene.Merge->ResolveName(receiver.Name) == scene.Receiver &&
              scene.Merge->ResolveName(source.Name) == scene.Source,
          "the original two material descriptors preserve the source voxel IDs");
  scene.Merge->PopulateBlockDefinitionStorage(*scene.Definitions);
  scene.BaseTextures->RegisterPixels(White, {1, 1, {255, 255, 255, 255}});
  scene.Textures->SetBlockDefinitions(scene.Definitions);
  scene.Textures->BuildFromDescriptors(scene.Merge->GetCubeDescriptors());

  auto procedural = scene.World->GetProceduralSettings();
  procedural.MinHeight = 0;
  procedural.MaxHeight = 31;
  procedural.SeaLevel = 0;
  procedural.AsyncRelight = false;
  scene.World->SetProceduralSettings(procedural, false);
  auto settings = RenderSettings::Default();
  settings.GreedyMeshing = settings.FaceQuads = settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = false;
  settings.Lighting = LightingMode::Full;
  settings.LightingModeExplicit = true;
  scene.World->SetRenderSettings(settings);
  // During reload the nine saved sections are unknown until actually decoded.
  scene.Blocks().SetKnownOpenSkyAbsentQuery([](glm::ivec3 coord)
  {
    return !(coord.y == 0 && coord.x >= -1 && coord.x <= 1 && coord.z >= -1 && coord.z <= 1);
  });
}

inline void UseBindings(UChunkMeshCache &cache, const std::shared_ptr<SectionRenderLightBindings> &bindings)
{
  const std::weak_ptr<SectionRenderLightBindings> owner(bindings);
  cache.SetPrepareRenderLightFn([owner](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                                       const SectionRenderLightSnapshot &light)
  {
    const auto live = owner.lock();
    return live ? live->PrepareForWorld(epoch, geometry, light) : nullptr;
  });
}

inline RelightComputeResult Compute(Scene &scene)
{
  RelightJobSpec spec;
  spec.min_world_y = 0;
  spec.max_world_y = 31;
  auto result = UChunkRelightSnapshot::CaptureSections(scene.Blocks(), spec, scene.Targets).Compute(scene.Registry());
  Require(result.inputs_complete && result.include_skylight && result.include_block_light &&
              result.chunks.size() == scene.Targets.size(),
          "the roof calculation captures both complete physical domains for all nine sections");
  return result;
}

inline void SettleCurrentProofs(Scene &scene, Json &receipt)
{
  receipt = Json::array();
  const auto catalog = scene.Registry().GetDefinitionsCatalogSnapshot();
  for (const auto coord : scene.Targets)
  {
    const auto unknown = UnknownGeometryNeighbors(scene.Blocks(), coord);
    const bool current = scene.Blocks().HasCompleteLightSamplingCalculation(coord, catalog);
    if (current)
      scene.World->NoteChunkSliceLightCalculationSettled(coord);
    const bool settled = scene.World->HasCurrentChunkSliceLightSettlement(coord);
    receipt.push_back({{"coord", Components(coord)}, {"unknown_geometry_faces", unknown},
                       {"current_certified", current}, {"settled", settled}});
    Require(!unknown && current && settled, "each section has known geometry and actual current light settlement");
  }
}

inline void AdmitGeometry(Scene &scene, Json &proofs)
{
  scene.Mesh().RebuildDirtyChunksWithStats(scene.Blocks(), scene.Registry(), 0, 0);
  auto &cache = scene.Mesh().GetCache();
  cache.MarkAllDirtyFromWorld(scene.Blocks(), true);
  Require(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField,
          "the cache admits the scene under the actual Full physical capture policy");
  SettleCurrentProofs(scene, proofs);
}

struct Passes
{
  UGreedyGpuBackend Backend;
  GreedyGpuPassCache Old, Current;

  Passes() { Old.passId = Current.passId = GreedyGpuPassId::Opaque; }

  ~Passes()
  {
    Backend.DestroyPass(Current);
    Backend.DestroyPass(Old);
  }
};

struct Frame
{
  SectionGeometryRenderInputs Geometry;
  SectionRenderLightSnapshot Field;
  std::shared_ptr<SectionRenderLightBinding> Lease;
  // Only the frame immediately before disk reload keeps a frozen pooled pass.
  const GreedyGpuBatch *Receiver;
};

inline const GreedyGpuBatch &PreparePass(Scene &scene, UGreedyGpuBackend &backend, GreedyGpuPassCache &pass,
                                         size_t rootCount, size_t residentCount, Json &receipt)
{
  auto &cache = scene.Mesh().GetCache();
  cache.UpdateVisibleInstances(Frustum{}, Projection(), {4.f, 4.f, 4.f});
  cache.BeginGpuPassDirtyFrame();
  std::vector<GreedyBatchRef> visible, resident;
  for (const auto &ref : cache.GetGreedyOpaqueCutoutRefs())
    if (ref.chunkCoord == Section)
      visible.push_back(ref);
  for (const auto coord : scene.Targets)
    cache.AppendGreedyPassBatchRefs(coord, false, resident);
  backend.RefreshPassRefs(pass, cache, visible, cache.GetMeshRevision(), cache.GetCullRevision(), 1);

  const auto key = [](const auto &batch)
  { return std::array<int, 5>{batch.chunkCoord.x, batch.chunkCoord.y, batch.chunkCoord.z, batch.batchIndex, batch.blockId}; };
  std::vector<std::array<int, 5>> sourceKeys, publishedKeys, rootKeys, visibleKeys;
  for (const auto &ref : resident)
    sourceKeys.push_back(key(ref));
  for (const auto &ref : visible)
    visibleKeys.push_back(key(ref));
  const GreedyGpuBatch *receiver = nullptr;
  bool coherent = true;
  for (const auto &batch : pass.batches)
  {
    const auto batchKey = key(batch);
    publishedKeys.push_back(batchKey);
    const auto *cpu = cache.TryGetGreedyBatch({batch.chunkCoord, batch.batchIndex, batch.blockId});
    coherent = coherent && cpu && !cpu->Transparent && !cpu->AlphaCutout && !batch.AlphaCutout &&
        cpu->vertices.size() == batch.vertexCount && cpu->indices.size() == batch.indexCount &&
        cpu->renderLightBinding == batch.renderLightBinding && batch.renderLightBinding &&
        batch.renderLightBinding->IsLive() && batch.pooled && batch.poolAllocationId &&
        batch.vbo && batch.vbo == pass.poolVbo && batch.ebo && batch.ebo == pass.poolEbo;
    if (batch.chunkCoord == Section)
    {
      rootKeys.push_back(batchKey);
      if (batch.blockId == scene.Receiver)
      {
        Require(!receiver, "opaque pass contains one receiver range in the selected section");
        receiver = &batch;
      }
    }
  }
  for (auto *keys : {&sourceKeys, &publishedKeys, &rootKeys, &visibleKeys})
    std::sort(keys->begin(), keys->end());
  receipt = {{"source_keys", sourceKeys}, {"actual_keys", publishedKeys}, {"visible_keys", visibleKeys},
             {"root_keys", rootKeys}, {"coherent_cpu_sources", coherent}, {"uses_vertex_pool", pass.usesVertexPool}};
  Require(receiver && pass.usesVertexPool && coherent && publishedKeys.size() == residentCount &&
              sourceKeys == publishedKeys && std::adjacent_find(publishedKeys.begin(), publishedKeys.end()) == publishedKeys.end() &&
              visibleKeys.size() == rootCount && visibleKeys == rootKeys && pass.PendingGeometryDirty.empty() &&
              pass.meshRevision == cache.GetMeshRevision() && pass.cullRevision == cache.GetCullRevision(),
          "the normal pooled pass has all current resident ranges and the exact visible section ranges");
  return *receiver;
}

inline void Draw(const GreedyGpuBatch &batch, const UTextureCubeStorage &textures,
                 UShaderProgram &program, const OffscreenTarget &target,
                 const std::array<uint32_t, 4> &words)
{
  const auto texture = textures.GetTextures().at(batch.blockId).GetTextureId();
  Require(texture, "normal draw has the committed material atlas");
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  const auto location = program.GetUniformLocation("uSurfaceSectionLightHandle");
  Require(location >= 0, "normal shader uses the direct field words");
  program.SetInt("uAlphaCutout", 0);
  glUniform4uiv(location, 1, words.data());
  BindGeometry(batch, target.Vao);
  glDrawElements(GL_TRIANGLES, batch.indexCountGl, GL_UNSIGNED_INT,
                 reinterpret_cast<void *>(batch.eboByteOffset));
}

inline void ReadPixels(const std::array<uint8_t, 2> &block, bool covered, Json &receipt)
{
  receipt = Json::array();
  bool matches = true;
  for (size_t i = 0; i < Pixels.size(); ++i)
  {
    const auto pixel = Pixels[i];
    const auto expected = covered ? SourceColor(block[i]) : Background;
    const float expectedDepth = covered ? FloorDepth : 1.f;
    Rgba rgba{};
    float depth{};
    glReadPixels(pixel[0], pixel[1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glReadPixels(pixel[0], pixel[1], 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    receipt.push_back({{"pixel", pixel}, {"rgba", rgba}, {"expected_rgba", expected},
                       {"depth", depth}, {"expected_depth", expectedDepth}});
    matches = matches && rgba == expected && std::abs(depth - expectedDepth) <= D24Quantum;
  }
  const auto error = glGetError();
  Require(matches && error == GL_NO_ERROR, "both fixed normal RGBA/D24 samples match the source");
}

inline Frame Observe(Scene &scene, UGreedyGpuBackend &backend, GreedyGpuPassCache &pass,
                     SectionRenderLightBindings &bindings, UShaderProgram &program,
                     OffscreenTarget &target, BoundSectionLightProbe &probe, size_t rootCount,
                     size_t residentCount, const std::array<uint8_t, 2> &block, Json &row)
{
  auto &blocks = scene.Blocks();
  auto &cache = scene.Mesh().GetCache();
  const auto catalog = scene.Registry().GetDefinitionsCatalogSnapshot();
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  const auto geometry = cache.GetPublishedGeometryRenderInputs(Section);
  const auto field = blocks.CaptureRenderLightSnapshot(Section);
  const auto cached = cache.GetPublishedRenderLightSnapshot(Section);
  const auto lease = cache.GetPublishedRenderLightBinding(Section);
  Require(geometry && field && cached && cached->Volume() && field->Volume() && lease &&
              geometry->Matches(blocks.CaptureCurrentGeometryRenderInputs(Section)) &&
              cache.IsPublishedMeshCurrentForInputs(Section, blocks) && field->LightCatalog() == catalog &&
              cached->LightCatalog() == catalog && cached->FieldRevision() == field->FieldRevision() &&
              cached->FieldIncarnation() == field->FieldIncarnation() && cached->Volume()->cells == field->Volume()->cells &&
              lease->Matches(epoch, *geometry, *field) && bindings.IsResident(lease),
          "current field, cache geometry and resident direct GL lease agree");
  row["capture_epoch"] = epoch;
  row["geometry"] = SerializeGeometry(*geometry);
  row["field_incarnation"] = field->FieldIncarnation();
  row["field_revision"] = field->FieldRevision();
  row["full_catalog"] = reinterpret_cast<uintptr_t>(catalog.get());
  row["lease"] = reinterpret_cast<uintptr_t>(lease.get());
  row["lease_words"] = lease->ShaderWords();
  row["field_domains_hash"] = {SectionLightDomainHash(*field->Volume(), 0), SectionLightDomainHash(*field->Volume(), 1)};
  row["cpu_packed_cells"] = field->Volume()->cells;
  row["samples"] = Json::array();
  for (size_t i = 0; i < Receivers.size(); ++i)
  {
    const auto cell = Receivers[i] + glm::ivec3(0, 1, 0);
    const auto sample = blocks.SampleSceneLight(cell);
    row["samples"].push_back({{"cell", Components(cell)}, {"packed", sample.packed.value_or(255)},
        {"field_incarnation", sample.field_incarnation}, {"field_revision", sample.field_revision}, {"ready", sample.IsReady()}});
    Require(blocks.GetBlock(cell) == BLOCK_AIR && sample.IsReady() && sample.state == SceneLightState::Computed &&
                sample.packed == (block[i] << 4u) && sample.field_incarnation == field->FieldIncarnation() &&
                sample.field_revision == field->FieldRevision(), "actual AIR samples have the fixed physical channels");
  }
  const auto &receiver = PreparePass(scene, backend, pass, rootCount, residentCount, row["pass"]);
  target.Clear();
  Require(bindings.Bind(7, 8), "normal draws use the actual section light atlas and table");
  SetUniforms(program, bindings);
  for (const auto &batch : pass.batches)
  {
    if (batch.chunkCoord != Section)
      continue;
    Require(batch.renderLightBinding == lease, "each normal root draw carries its published binding");
    const auto words = bindings.PrepareDraw(batch.renderLightBinding);
    Require(words && *words == lease->ShaderWords(), "each issued draw uses the exact leased words");
    Draw(batch, *scene.Textures, program, target, *words);
    if (&batch != &receiver)
      continue;
    const auto observed = probe.Capture(program.GetProgramID(), *words, Section, *field->Volume());
    const auto halo = SectionLightVolume::Index(HaloSample.x, HaloSample.y, HaloSample.z);
    row["bound"] = {{"captured", observed.captured}, {"valid", observed.valid}, {"cpu_equal", observed.cpu_matches},
        {"program", observed.program}, {"atlas", observed.atlas_texture}, {"table", observed.table_texture},
        {"words", observed.handle}, {"halo_packed", observed.data.cells[halo]}, {"packed_cells", observed.data.cells}};
    Require(observed.captured && observed.valid && observed.cpu_matches && !observed.draw_table &&
                observed.program == program.GetProgramID() && observed.handle == *words &&
                observed.atlas_texture && observed.table_texture && observed.data.cells == field->Volume()->cells,
            "the actual bound shader resolves all 8000 certified cells");
    GLint width{}, height{}, minFilter{}, magFilter{};
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &minFilter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &magFilter);
    Require(width == 6 && height == 1 && minFilter == GL_NEAREST && magFilter == GL_NEAREST,
            "the normal receiver uses the original atlas extent and filtering");
    std::array<uint8_t, 24> atlas{};
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas.data());
    row["material"] = {{"id", receiver.blockId}, {"extent", {width, height}}, {"min_filter", minFilter},
                       {"mag_filter", magFilter}, {"atlas_rgba", atlas}};
    Require(std::all_of(atlas.begin(), atlas.end(), [](uint8_t channel) { return channel == 255; }),
            "the actual receiver atlas uses the original white swatch on all faces");
  }
  pass.VertexPool.SignalDrawComplete();
  row["receiver_range"] = BufferIdentity(receiver);
  ReadPixels(block, true, row["pixels"]);
  return {*geometry, *field, lease, &receiver};
}

inline void CheckHalo(const Frame &before, const Frame &after, const Json &beforeRow, const Json &afterRow, Json &receipt)
{
  size_t interiorChanges{}, paddingChanges{};
  const auto &prior = before.Field.Volume()->cells;
  const auto &current = after.Field.Volume()->cells;
  const int radius = SectionLightVolume::Radius;
  for (int z = -radius; z < CHUNK_SIZE + radius; ++z)
    for (int y = -radius; y < CHUNK_SIZE + radius; ++y)
      for (int x = -radius; x < CHUNK_SIZE + radius; ++x)
      {
        const auto index = SectionLightVolume::Index(x, y, z);
        if (prior[index] == current[index])
          continue;
        const bool interior = x >= 0 && x < CHUNK_SIZE && y >= 0 && y < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE;
        if (interior)
          ++interiorChanges;
        else
          ++paddingChanges;
      }
  const auto index = SectionLightVolume::Index(HaloSample.x, HaloSample.y, HaloSample.z);
  const bool sameGeometry = before.Geometry.Matches(after.Geometry);
  const auto &beforeRange = beforeRow.at("receiver_range");
  const auto &afterRange = afterRow.at("receiver_range");
  bool samePayload = true;
  for (const char *key : {"vertices", "indices", "material", "vertex_hash", "index_hash"})
    samePayload = samePayload && beforeRange.at(key) == afterRange.at(key);
  receipt = {{"interior_changes", interiorChanges}, {"padding_changes", paddingChanges}, {"cell", Components(HaloSample)},
             {"packed_before", prior[index]}, {"packed_after", current[index]}, {"root_geometry_compatible", sameGeometry},
             {"root_geometry_payload_equal", samePayload}, {"root_allocation_equal", beforeRange == afterRange}};
  Require(!interiorChanges && paddingChanges == 1 && prior[index] == 0 && current[index] == (1 << 4u) &&
              sameGeometry && samePayload && beforeRange == afterRange &&
              before.Field.LightCatalog() != after.Field.LightCatalog() &&
              before.Field.FieldIncarnation() == after.Field.FieldIncarnation() &&
              after.Field.FieldRevision() > before.Field.FieldRevision(),
          "remote light changes only the authored padded cell and preserves the exact root interior and geometry");
}

inline BlockEmissionPublication SetFixtureEmission(Scene &scene, int previous, int next)
{
  const auto previousCatalog = scene.Registry().GetDefinitionsCatalogSnapshot();
  Require(scene.Registry().GetLightEmission(scene.Source) == previous,
          "runtime emission starts at the exact staged scalar value");
  const auto result = scene.Core.SetRuntimeBlockEmission(scene.Source, next);
  Require(result.Status == BlockEmissionPublicationStatus::Published && result.Id == scene.Source &&
              result.PreviousEmission == previous && result.Emission == next && result.PreviousCatalog == previousCatalog &&
              result.CurrentCatalog == scene.Registry().GetDefinitionsCatalogSnapshot() && result.CurrentCatalog != previousCatalog &&
              SameGeometryCatalog(previousCatalog, result.CurrentCatalog) && scene.Registry().GetLightEmission(scene.Source) == next &&
              scene.World->HasPendingBlockEmissionRefresh(),
          "actual Core publication changes emission alone and owns the pending light refresh");
  return result;
}

inline void SaveAndReload(Scene &scene, const fs::path &folder, const Frame &held, const RelightComputeResult &late, Json &row)
{
  auto &blocks = scene.Blocks();
  auto &cache = scene.Mesh().GetCache();
  auto &storage = scene.World->GetChunkStorage();
  const auto catalog = scene.Registry().GetDefinitionsCatalogSnapshot();
  const auto geometry = VoxelIdentity(blocks);
  const auto oldEpoch = cache.GetCaptureStore().WorldEpoch();
  Require(!fs::exists(folder) && fs::create_directories(folder), "the fixture owns a new exclusive disk archive");
  row["directory"] = folder.generic_string();
  row["saved_columns"] = Json::array();
  for (const auto coord : scene.Targets)
  {
    std::error_code error;
    const bool saved = storage.SaveTerrainColumn(coord, blocks, folder.string(), scene.Registry(), 31, 0, &error, true);
    const auto file = UChunkStorageService::ColumnLightFilePath(folder.string(), coord);
    const auto light = storage.ReadColumnLight(folder.string(), coord);
    const auto current = blocks.CaptureRenderLightSnapshot(coord);
    const bool exact = light && std::any_of(light->begin(), light->end(), [&](const auto &entry)
    { return entry->coord == coord && current && current->Volume() && entry->volume.cells == current->Volume()->cells; });
    row["saved_columns"].push_back({{"coord", Components(coord)}, {"saved", saved}, {"error", error.value()},
        {"light_file", file}, {"decoded_receipts", light ? light->size() : 0}, {"exact_current_disk_field", exact}});
    Require(saved && exact && fs::is_regular_file(file), "terrain save writes each actual column and its exact padded light");
  }
  Require(ValidateRelightInputs(late, blocks, catalog, true) == RelightInputValidation::Current,
          "the retained raw compute is valid on the exact terrain before retirement");
  Require(scene.World->TryAbandonTerrainForWorldReplace(), "world replacement retires actual terrain and cache producers");
  const auto retiredEpoch = cache.GetCaptureStore().WorldEpoch();
  row["retired"] = {{"previous_epoch", oldEpoch}, {"retired_epoch", retiredEpoch},
                    {"held_lease_live", held.Lease->IsLive()}, {"resident_blocks", blocks.CountNonAir()}};
  Require(retiredEpoch != oldEpoch && blocks.CountNonAir() == 0 && held.Lease->IsLive() &&
              !blocks.CaptureRenderLightSnapshot(Section) && !blocks.IsKnownAbsentAirChunk(Section),
          "retirement removes current authority while preserving the retained GL pair and unresolved saved terrain");

  row["loaded_columns"] = Json::array();
  for (const auto coord : scene.Targets)
  {
    const int loaded = storage.LoadTerrainColumn(coord, blocks, folder.string(), scene.Registry(), 31, 0);
    row["loaded_columns"].push_back({{"coord", Components(coord)}, {"loaded", loaded},
        {"root_current_during_load", blocks.HasCompleteLightSamplingCalculation(Section, catalog)}});
    Require(loaded > 0 && blocks.GetChunkManager().HasChunk(coord), "normal disk decoding restores each actual terrain column");
  }
  Require(!geometry.empty() && VoxelIdentity(blocks) == geometry, "the decoded world has the exact saved voxel identity");
  row["light_restore"] = Json::array();
  for (const auto coord : scene.Targets)
  {
    const bool alreadyCurrent = blocks.HasCompleteLightSamplingCalculation(coord, catalog);
    const auto receipts = storage.ReadColumnLight(folder.string(), coord);
    Require(bool(receipts), "deferred restore reads actual on-disk light receipts");
    const auto disk = std::find_if(receipts->begin(), receipts->end(), [&](const auto &entry) { return entry->coord == coord; });
    Require(disk != receipts->end(), "disk retains the original coordinate-specific receipt");
    SectionLightRestoreDiagnostic diagnostic;
    const auto result = alreadyCurrent ? SectionLightRestoreResult::Restored
                                       : RestoreSectionLight(blocks, **disk, catalog, &diagnostic);
    const auto current = blocks.CaptureRenderLightSnapshot(coord);
    row["light_restore"].push_back({{"coord", Components(coord)}, {"current_after_load", alreadyCurrent},
        {"validated_after_all_geometry", !alreadyCurrent}, {"result", int(result)},
        {"diagnostic", SectionLightRestoreFailureName(diagnostic.reason)}, {"disk_checksum", (*disk)->checksum},
        {"current_field_incarnation", current ? current->FieldIncarnation() : 0}});
    Require(result == SectionLightRestoreResult::Restored && current && current->Volume() &&
                current->Volume()->cells == (*disk)->volume.cells && blocks.HasCompleteLightSamplingCalculation(coord, catalog),
            "the production persisted validator establishes a fresh matching field from decoded terrain");
  }
  const auto beforeLate = blocks.CaptureRenderLightSnapshot(Section);
  const ChunkInputStamp *stale{};
  const auto validation = ValidateRelightInputs(late, blocks, catalog, true, &stale);
  const auto accepted = blocks.RecordLightCalculation(late, catalog);
  const auto afterLate = blocks.CaptureRenderLightSnapshot(Section);
  row["late_result"] = {{"validation", int(validation)}, {"accepted_sections", accepted},
        {"stale_coord", stale ? Json(Components(stale->coord)) : Json(nullptr)},
        {"previous_incarnation", stale ? stale->incarnation : 0},
        {"new_incarnation", stale ? blocks.CaptureRelightInputStamp(stale->coord).incarnation : 0}};
  Require(validation == RelightInputValidation::ReadSet && stale && !accepted && beforeLate && afterLate &&
              beforeLate->Volume() == afterLate->Volume() && beforeLate->FieldIncarnation() == afterLate->FieldIncarnation() &&
              beforeLate->FieldRevision() == afterLate->FieldRevision() && !held.Geometry.Matches(afterLate->GeometryInputs()) &&
              held.Field.FieldIncarnation() != afterLate->FieldIncarnation() && held.Field.Volume()->cells == afterLate->Volume()->cells,
          "the stale raw compute cannot recertify the new field with identical terrain and light bytes");
}

inline void Run(const fs::path &root, const fs::path &reportPath, Json &report)
{
  auto &row = report["field_lifecycle"];
  row = {{"status", "FAIL"}, {"section", Components(Section)}, {"removed_source", Components(Emitter)},
         {"placed_source", Components(HaloEmitter)}, {"halo_probe", Components(HaloSample)},
         {"material_emission", 6}, {"expected_packed", {{"baseline", {80, 64}}, {"removed", {0, 0}}, {"halo", 16}}},
         {"viewport", {Width, Height}}, {"pixels", Pixels}, {"depth", FloorDepth}};
  auto oldBindings = std::make_shared<SectionRenderLightBindings>();
  auto newBindings = std::make_shared<SectionRenderLightBindings>();
  Scene scene(reportPath.parent_path() / (reportPath.stem().string() + "-placeholder"), LightingMode::Full);
  struct TextureCleanup
  {
    UTextureCubeStorage &Storage;
    ~TextureCleanup() { Storage.Clear(); }
  } textureCleanup{*scene.Textures};
  PrepareScene(scene);
  auto &cache = scene.Mesh().GetCache();
  UseBindings(cache, oldBindings);
  const auto catalog14 = scene.Registry().GetDefinitionsCatalogSnapshot();
  {
    const auto initial = Compute(scene);
    for (const auto &output : initial.chunks)
      Require(InstallComputedLight(scene.Blocks(), output, true, true), "cold setup uses the ordinary both-domain installer");
    Require(scene.Blocks().RecordLightCalculation(initial, catalog14) == static_cast<int>(scene.Targets.size()),
            "cold setup records the real complete light proofs");
  }
  AdmitGeometry(scene, row["cold_proofs"]);
  row["cold_settle"] = Settle(*scene.World, &row, "cold");
  const auto setupEmission = scene.LowerEmission();
  row["baseline_settle"] = Settle(*scene.World, &row, "emission6_baseline");
  const auto catalog6 = setupEmission.CurrentCatalog;
  Require(scene.Registry().GetDefinitionsCatalogSnapshot() == catalog6 && VoxelIdentity(scene.Blocks()).size() == 48 * 48 + 3,
          "initial emission six retains the exact existing roof, both receivers and the same source voxel");

  Passes passes;
  UShaderProgram program;
  Require(program.CreateFromFiles((root / "shaders/vshader_greedy.glsl").string(),
                                  (root / "shaders/fshader_greedy.glsl").string()),
          "lifecycle uses the existing desktop normal material shaders");
  OffscreenTarget target;
  target.Initialize();
  BoundSectionLightProbe probe;
  const auto before = Observe(scene, passes.Backend, passes.Old, *oldBindings, program, target, probe, 2, 10, {5, 4}, row["baseline"]);

  Require(scene.World->DelBlockAt(Emitter) && scene.Blocks().GetBlock(Emitter) == BLOCK_AIR,
          "normal world editing removes the exact authored source voxel");
  scene.World->RelightPlayerEdit({Emitter}, 0);
  SettleCurrentProofs(scene, row["removal_proofs"]);
  row["removal_settle"] = Settle(*scene.World, &row, "source_removal");
  const auto removed = Observe(scene, passes.Backend, passes.Old, *oldBindings, program, target, probe, 1, 9, {0, 0}, row["source_removal"]);
  Require(!before.Geometry.Matches(removed.Geometry) && before.Field.FieldIncarnation() == removed.Field.FieldIncarnation() &&
              removed.Field.FieldRevision() > before.Field.FieldRevision() && removed.Field.LightCatalog() == catalog6,
          "removal changes physical light and edited geometry within the same field lifetime");

  const auto zeroEmission = SetFixtureEmission(scene, 6, 0);
  row["halo_zero_catalog_settle"] = Settle(*scene.World, &row, "halo_setup_emission_zero");
  Require(scene.World->AddObject("s5_cutover_emitter", glm::vec3(HaloEmitter)) &&
              scene.Blocks().GetBlock(HaloEmitter) == scene.Source && scene.Registry().GetLightEmission(scene.Source) == 0,
          "ordinary setup places the same remote voxel at zero emission before measuring the halo update");
  scene.World->RelightPlayerEdit({HaloEmitter}, 0);
  SettleCurrentProofs(scene, row["halo_setup_proofs"]);
  row["halo_setup_settle"] = Settle(*scene.World, &row, "halo_setup_remote_geometry");
  const auto haloBefore = Observe(scene, passes.Backend, passes.Old, *oldBindings, program, target, probe,
                                  1, 10, {0, 0}, row["halo_baseline"]);
  const auto beforeVoxels = VoxelIdentity(scene.Blocks());
  Require(haloBefore.Field.LightCatalog() == zeroEmission.CurrentCatalog && beforeVoxels.size() == 48 * 48 + 3 &&
              scene.Blocks().GetBlock(Emitter) == BLOCK_AIR && scene.Blocks().GetBlock(HaloEmitter) == scene.Source,
          "the halo baseline is the complete settled geometry and certified zero-emission catalog");
  const auto held = [&]
  {
    GeometryWorkObservation work;
    const UGeometryWorkObservationScope observe(work);
    const auto six = SetFixtureEmission(scene, 0, 6);
    row["halo_settle"] = Settle(*scene.World, &row, "halo_only_scalar_refresh");
    SettleCurrentProofs(scene, row["halo_proofs"]);
    auto frame = Observe(scene, passes.Backend, passes.Old, *oldBindings, program, target, probe,
                         1, 10, {0, 0}, row["halo"]);
    auto &transition = row["halo_transition"];
    CheckHalo(haloBefore, frame, row.at("halo_baseline"), row.at("halo"), transition);
    transition["emission"] = {six.PreviousEmission, six.Emission};
    transition["source_voxels_equal"] = VoxelIdentity(scene.Blocks()) == beforeVoxels;
    transition["full_catalog_current"] = frame.Field.LightCatalog() == six.CurrentCatalog;
    transition["geometry_work"] = Counters(work.Snapshot());
    const auto &counts = transition.at("geometry_work");
    Require(six.PreviousCatalog == zeroEmission.CurrentCatalog && transition.at("source_voxels_equal") == true &&
                transition.at("full_catalog_current") == true && !scene.World->HasPendingBlockEmissionRefresh() &&
                std::all_of(counts.begin(), counts.end(), [](const Json &count) { return count == 0; }),
            "the measured scalar halo update retires all light debt and performs no geometry work");
    return frame;
  }();
  const auto retainedGeometry = BufferIdentity(*held.Receiver);
  const auto oldWords = held.Lease->ShaderWords();
  const auto oldTable = oldBindings->ShaderIncarnation();
  const auto late = Compute(scene);
  SaveAndReload(scene, reportPath.parent_path() / (reportPath.stem().string() + "-columns"), held, late, row["reload"]);

  UseBindings(cache, newBindings);
  AdmitGeometry(scene, row["reload"]["current_proofs"]);
  row["reload"]["settle"] = Settle(*scene.World, &row, "disk_reload");
  const auto current = Observe(scene, passes.Backend, passes.Current, *newBindings, program, target, probe, 1, 10, {0, 0}, row["reload"]["current"]);
  const auto newEpoch = cache.GetCaptureStore().WorldEpoch();
  const bool oldLive = held.Lease->IsLive() && oldBindings->IsResident(held.Lease);
  const bool oldRangeRetained = BufferIdentity(*held.Receiver) == retainedGeometry;
  const bool oldMatchesCurrent = held.Lease->Matches(newEpoch, current.Geometry, current.Field);
  const auto newTable = newBindings->ShaderIncarnation();
  row["reload"]["retained_pair"] = {{"old_capture_epoch", held.Lease->WorldEpoch()}, {"new_capture_epoch", newEpoch},
      {"old_table_incarnation", oldTable}, {"new_table_incarnation", newTable}, {"old_handle", oldWords},
      {"new_handle", current.Lease->ShaderWords()}, {"held_live", oldLive}, {"held_gpu_range_equal", oldRangeRetained},
      {"old_matches_current", oldMatchesCurrent}, {"old_receiver_range", retainedGeometry},
      {"exact_current_padded_bytes", current.Field.Volume()->cells == held.Field.Volume()->cells}};
  Require(oldLive && oldRangeRetained && !oldMatchesCurrent && oldTable != newTable &&
              held.Lease->WorldEpoch() != newEpoch && held.Lease->ShaderWords() == oldWords &&
              current.Field.Volume()->cells == held.Field.Volume()->cells && current.Lease != held.Lease,
          "the retained actual GPU pair cannot qualify as current after a real reload");

  target.Clear();
  Require(oldBindings->Bind(7, 8) && oldBindings->PrepareDraw(held.Lease) == oldWords,
          "the retained GPU pair still issues on its original binding owner");
  SetUniforms(program, *oldBindings);
  Draw(*held.Receiver, *scene.Textures, program, target, oldWords);
  passes.Old.VertexPool.SignalDrawComplete();
  ReadPixels({0, 0}, true, row["reload"]["held_pair_own_table"]);

  target.Clear();
  Require(newBindings->Bind(7, 8), "wrong-handle control uses the same new atlas and table as the current draw");
  SetUniforms(program, *newBindings);
  Draw(*current.Receiver, *scene.Textures, program, target, oldWords);
  passes.Current.VertexPool.SignalDrawComplete();
  ReadPixels({0, 0}, false, row["reload"]["held_handle_on_current_table"]);
  target.Clear();
  const auto words = newBindings->PrepareDraw(current.Lease);
  Require(words && *words == current.Lease->ShaderWords(), "the current pair retains its ordinary live GPU words");
  Draw(*current.Receiver, *scene.Textures, program, target, *words);
  passes.Current.VertexPool.SignalDrawComplete();
  ReadPixels({0, 0}, true, row["reload"]["restored_current_draw"]);
  row["status"] = "PASS";
}
} // namespace cutum::field_lifecycle_regression_fixture
