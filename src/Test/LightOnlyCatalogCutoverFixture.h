#pragma once

#include "App/Core.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Render/Camera/Frustum.h"
#include "Render/Engine/GreedyGpuBackend.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/GlIncludes.h"
#include "Render/Lighting/BoundSectionLightProbe.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Render/Mesh/GeometryWorkObservation.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "ResourcePacks/PlaceholderTextureCache.h"
#include "World/Core/World.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/RelightResultInstall.h"
#include "World/Mesh/WorldMeshService.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <vector>

namespace cutum
{
// Attach independently constructed real services before the cold fixture is
// warmed. The measured edit enters only through UCore::SetRuntimeBlockEmission.
struct LightOnlyCatalogCutoverFixtureAccess
{
  static void ConfigureCore(UCore &core,
                            const std::shared_ptr<UBlockDefinitionStorage> &definitions,
                            const std::shared_ptr<UBlockMergeRegistry> &merge,
                            const std::shared_ptr<UPlaceholderTextureCache> &placeholder)
  {
    core.BlockDefinitionsInstance = definitions;
    core.BlockMergeRegistryInstance = merge;
    core.PlaceholderCacheInstance = placeholder;
    core.WorldInstance->SetBlockDefinitionStorage(definitions);
    core.WorldInstance->SetBlockMergeRegistry(merge);
    core.WorldInstance->GetBlockWorld().SetFluidDefinitions(definitions.get());
  }
};

namespace light_only_catalog_cutover_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Rgba = std::array<uint8_t, 4>;
inline const glm::ivec3 Section{0, 0, 0};
inline const glm::ivec3 Emitter{5, 4, 4};
inline const std::array<glm::ivec3, 2> Receivers{{{4, 3, 4}, {4, 3, 5}}};
inline constexpr int Width = 32, Height = 64;
inline constexpr std::array<std::array<int, 2>, 2> Pixels{{{16, 16}, {16, 48}}};
inline constexpr Rgba Background{17, 31, 47, 255};
inline constexpr float FloorDepth = .75f;
inline constexpr float D24Quantum = 1.f / 16777215.f;

inline void Require(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

inline std::array<int, 3> Components(glm::ivec3 value) { return {value.x, value.y, value.z}; }

inline glm::mat4 Projection()
{
  // Screen x is world x over [3.5,4.5] and screen y is world z over [3.5,5.5].
  // Orthographic clip z is (4.5-worldY)/2. Both authored top faces are at .75
  // window depth, the y=15 roof is clipped, and the emitter is off the crop.
  glm::mat4 matrix(0.f);
  matrix[0][0] = 2.f;
  matrix[2][1] = 1.f;
  matrix[1][2] = -.5f;
  matrix[3] = {-8.f, -4.5f, 2.25f, 1.f};
  return matrix;
}

inline uint8_t SourceBlockLight(int emission, size_t probe)
{
  // The paired AIR cells are one and two unobstructed axial steps from the
  // same opaque emitting cell, under the authored roof with sky=0 at both.
  return static_cast<uint8_t>(emission - (probe == 0 ? 1 : 2));
}

inline Rgba SourceColor(uint8_t block)
{
  // Desktop fshader_greedy normal color, white albedo, day=1, minAmbient=0.
  // RGB is a linear RGBA8 code, with GL_FRAMEBUFFER_SRGB and dither disabled.
  const auto color = static_cast<uint8_t>(std::lround(255. * (.005 + .345 * block / 15.)));
  return {color, color, color, 255};
}

inline void SetUniforms(UShaderProgram &program,
                        const SectionRenderLightBindings &bindings)
{
  program.Use();
  program.SetMat4("mvp_matrix", Projection());
  program.SetInt("texture0", 0);
  program.SetInt("uAnimFrameCount", 1);
  program.SetInt("uSectionLightAtlas", 7);
  program.SetInt("uSectionLightBindings", 8);
  program.SetInt("uGreedyShaderMode", 0);
  program.SetBool("uUseSurfaceSectionLight", true);
  program.SetBool("uUseSurfaceSectionLightDrawTable", false);
  program.SetFloat("uEnvDayFactor", 1.f);
  program.SetFloat("uEnvSkyLightScale", 1.f);
  program.SetFloat("uFluidAlpha", 1.f);
  for (const char *name : {"uEnvNightFactor", "uEnvMinAmbient", "uEnvLightDebugMode",
                           "uFogEnabled", "uAirFogEnabled", "uUnderwaterFogEnabled",
                           "uEnvWetness", "uEnvPrecipIntensity", "uTextureVariation",
                           "uLightPreviewOverride", "uLightPreviewFade"})
    program.SetFloat(name, 0.f);
  const auto incarnation = bindings.ShaderIncarnation();
  const auto location = program.GetUniformLocation("uSectionLightTableIncarnation");
  Require(location >= 0 && (incarnation[0] || incarnation[1]), "normal shader reads the live table incarnation");
  glUniform2uiv(location, 1, incarnation.data());
}

struct OffscreenTarget
{
  GLuint Fbo{}, Color{}, Depth{}, Vao{};

  void Initialize()
  {
    glGenFramebuffers(1, &Fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, Fbo);
    glGenTextures(1, &Color);
    glBindTexture(GL_TEXTURE_2D, Color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, Width, Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, Color, 0);
    glGenTextures(1, &Depth);
    glBindTexture(GL_TEXTURE_2D, Depth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, Width, Height, 0,
                 GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, Depth, 0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glGenVertexArrays(1, &Vao);
    Require(Fbo && Color && Depth && Vao && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "fixed normal fixture owns an actual RGBA8/D24 target");
  }

  void Clear() const
  {
    glBindFramebuffer(GL_FRAMEBUFFER, Fbo);
    glViewport(0, 0, Width, Height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDepthRange(0.0, 1.0);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    for (const auto mode : {GL_BLEND, GL_CULL_FACE, GL_DITHER, GL_FRAMEBUFFER_SRGB, GL_SCISSOR_TEST,
                            GL_STENCIL_TEST, GL_POLYGON_OFFSET_FILL, GL_MULTISAMPLE})
      glDisable(mode);
    const float clearColor[]{Background[0] / 255.f, Background[1] / 255.f, Background[2] / 255.f, 1.f};
    const float clearDepth = 1.f;
    glClearBufferfv(GL_COLOR, 0, clearColor);
    glClearBufferfv(GL_DEPTH, 0, &clearDepth);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_PACK_SWAP_BYTES, GL_FALSE);
  }

  ~OffscreenTarget()
  {
    glDeleteVertexArrays(1, &Vao);
    glDeleteFramebuffers(1, &Fbo);
    glDeleteTextures(1, &Color);
    glDeleteTextures(1, &Depth);
  }
};

inline uint64_t ReadBufferHash(GLuint buffer, size_t offset, size_t size)
{
  std::vector<uint8_t> bytes(size);
  GLint previous{};
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
  glBindBuffer(GL_COPY_READ_BUFFER, buffer);
  glGetBufferSubData(GL_COPY_READ_BUFFER, static_cast<GLintptr>(offset),
                     static_cast<GLsizeiptr>(size), bytes.data());
  glBindBuffer(GL_COPY_READ_BUFFER, static_cast<GLuint>(previous));
  uint64_t hash = 14695981039346656037ull;
  for (const uint8_t byte : bytes)
    hash = (hash ^ byte) * 1099511628211ull;
  return hash;
}

inline void BindGeometry(const GreedyGpuBatch &batch, GLuint vao)
{
  Require(batch.pooled && batch.vbo && batch.ebo && batch.poolAllocationId && batch.indexCountGl > 0,
          "draw consumes actual retained vertex-pool ranges");
  glBindVertexArray(vao);
  glBindBuffer(GL_ARRAY_BUFFER, batch.vbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, batch.ebo);
  const auto attribute = [&](GLuint index, GLint size, size_t offset)
  {
    glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, sizeof(GreedyMeshVertex),
                         reinterpret_cast<void *>(batch.vboByteOffset + offset));
    glEnableVertexAttribArray(index);
  };
  attribute(0, 3, offsetof(GreedyMeshVertex, px));
  attribute(1, 1, offsetof(GreedyMeshVertex, faceIndex));
  attribute(2, 2, offsetof(GreedyMeshVertex, u));
  attribute(3, 1, offsetof(GreedyMeshVertex, skyLight));
  attribute(4, 1, offsetof(GreedyMeshVertex, blockLight));
  attribute(5, 1, offsetof(GreedyMeshVertex, wetness));
  attribute(6, 1, offsetof(GreedyMeshVertex, lightPreview));
}

inline Json BufferIdentity(const GreedyGpuBatch &batch)
{
  return {{"allocation", batch.poolAllocationId}, {"generation", batch.poolGeneration},
          {"vbo", batch.vbo}, {"ebo", batch.ebo}, {"vbo_offset", batch.vboByteOffset},
          {"ebo_offset", batch.eboByteOffset}, {"vertices", batch.vertexCount},
          {"indices", batch.indexCount}, {"material", batch.blockId}, {"batch_index", batch.batchIndex},
          {"vertex_hash", ReadBufferHash(batch.vbo, batch.vboByteOffset, batch.vertexCount * sizeof(GreedyMeshVertex))},
          {"index_hash", ReadBufferHash(batch.ebo, batch.eboByteOffset, batch.indexCount * sizeof(uint32_t))}};
}

inline Json SerializeGeometry(const SectionGeometryRenderInputs &inputs)
{
  Json stamps = Json::array();
  for (const auto &stamp : inputs.stamps)
    stamps.push_back({{"coord", Components(stamp.coord)}, {"incarnation", stamp.incarnation},
                      {"content", stamp.content}, {"has_boundary_content", stamp.hasBoundaryContent},
                      {"boundary_content", stamp.boundaryContent}, {"missing_evidence", int(stamp.missingEvidence)},
                      {"reads_light", stamp.readsLight}, {"reads_content", stamp.readsContent}});
  return {{"world_geometry_identity", *inputs.world_geometry_identity}, {"coord", Components(inputs.coord)},
          {"vertical_profile", {inputs.profile.MinY, inputs.profile.MaxY, inputs.profile.SeaLevelY,
                                inputs.profile.BedrockTopY, inputs.profile.DatumY}}, {"stamps", std::move(stamps)}};
}

inline Json Render(UChunkMeshCache &cache, const UTextureCubeStorage &textures,
                   SectionRenderLightBindings &bindings, UGreedyGpuBackend &backend,
                   GreedyGpuPassCache &pass, UShaderProgram &program, OffscreenTarget &target,
                   BoundSectionLightProbe &boundProbe, const SectionRenderLightSnapshot &field,
                   const std::shared_ptr<SectionRenderLightBinding> &lease, BlockId receiver,
                   int emission, bool removed, const std::vector<glm::ivec3> &sections,
                   Json &publicationReceipt)
{
  cache.UpdateVisibleInstances(Frustum{}, Projection(), {4.f, 4.f, 4.f});
  cache.BeginGpuPassDirtyFrame();
  std::vector<GreedyBatchRef> refs;
  for (const auto &ref : cache.GetGreedyOpaqueCutoutRefs())
    if (ref.chunkCoord == Section)
      refs.push_back(ref);
  std::vector<GreedyBatchRef> residentRefs;
  bool authoredCountsMatch = sections.size() == 9;
  for (const auto coord : sections)
  {
    const size_t previousCount = residentRefs.size();
    cache.AppendGreedyPassBatchRefs(coord, false, residentRefs);
    authoredCountsMatch = authoredCountsMatch &&
        residentRefs.size() - previousCount == (coord == Section ? 2u : 1u);
  }
  const auto key = [](glm::ivec3 coord, uint16_t index, BlockId block)
  { return std::array<int, 5>{coord.x, coord.y, coord.z, index, block}; };
  std::vector<std::array<int, 5>> expectedKeys, actualKeys, visibleKeys, residentVisibleKeys;
  for (const auto &ref : residentRefs)
    expectedKeys.push_back(key(ref.chunkCoord, ref.batchIndex, ref.blockId));
  for (const auto &ref : refs)
    visibleKeys.push_back(key(ref.chunkCoord, ref.batchIndex, ref.blockId));
  backend.RefreshPassRefs(pass, cache, refs, cache.GetMeshRevision(), cache.GetCullRevision(), 1);
  // RefreshPassRefs consumes all geometry dirty keys and retains resident rows
  // outside the selected view. Only the two actual root refs should draw here.
  Json resident = Json::array();
  bool coherent = true;
  for (const auto &batch : pass.batches)
  {
    const auto batchKey = key(batch.chunkCoord, batch.batchIndex, batch.blockId);
    actualKeys.push_back(batchKey);
    if (batch.chunkCoord == Section)
      residentVisibleKeys.push_back(batchKey);
    const GreedyBatchRef ref{batch.chunkCoord, batch.batchIndex, batch.blockId};
    const auto *cpu = cache.TryGetGreedyBatch(ref);
    const bool current = cpu && !cpu->Transparent && !cpu->AlphaCutout && !batch.AlphaCutout &&
        cpu->blockId == batch.blockId && cpu->vertices.size() == batch.vertexCount &&
        cpu->indices.size() == batch.indexCount && batch.renderLightBinding &&
        cpu->renderLightBinding == batch.renderLightBinding &&
        cache.GetPublishedRenderLightBinding(batch.chunkCoord) == batch.renderLightBinding &&
        batch.renderLightBinding->IsLive() && batch.pooled && batch.poolAllocationId &&
        batch.vbo && batch.vbo == pass.poolVbo && batch.ebo && batch.ebo == pass.poolEbo;
    coherent = coherent && current;
    resident.push_back({{"source_key", batchKey}, {"current_cpu_source", current}, {"pooled", batch.pooled},
                        {"allocation", batch.poolAllocationId}, {"generation", batch.poolGeneration},
                        {"vbo", batch.vbo}, {"ebo", batch.ebo}, {"vbo_offset", batch.vboByteOffset},
                        {"ebo_offset", batch.eboByteOffset}, {"vertices", batch.vertexCount}, {"indices", batch.indexCount}});
  }
  for (auto *keys : {&expectedKeys, &actualKeys, &visibleKeys, &residentVisibleKeys})
    std::sort(keys->begin(), keys->end());
  std::sort(resident.begin(), resident.end(), [](const Json &a, const Json &b)
  { return a.at("source_key") < b.at("source_key"); });
  const bool residentMatches = actualKeys == expectedKeys &&
      std::adjacent_find(actualKeys.begin(), actualKeys.end()) == actualKeys.end();
  const bool visibleMatches = visibleKeys.size() == 2 && visibleKeys == residentVisibleKeys;
  const bool passCurrent = pass.meshRevision == cache.GetMeshRevision() && pass.cullRevision == cache.GetCullRevision() &&
      pass.sortRevision == 1 && pass.PendingGeometryDirty.empty();
  const bool passOk = pass.usesVertexPool && authoredCountsMatch && residentMatches && visibleMatches && coherent && passCurrent;
  publicationReceipt = {{"status", passOk ? "PASS" : "FAIL"}, {"visible_refs", refs.size()},
      {"expected_resident_batches", residentRefs.size()}, {"actual_resident_batches", pass.batches.size()},
      {"resident_visible_batches", residentVisibleKeys.size()}, {"retained_sections", sections.size()},
      {"expected_resident_source_keys", expectedKeys}, {"actual_resident_source_keys", actualKeys},
      {"visible_source_keys", visibleKeys}, {"resident_rows", std::move(resident)},
      {"authored_source_counts_match", authoredCountsMatch},
      {"uses_vertex_pool", pass.usesVertexPool}, {"coherent_cpu_sources", coherent},
      {"resident_sources_unique_and_complete", residentMatches}, {"visible_sources_exact", visibleMatches},
      {"pass_revisions_current", passCurrent}, {"pending_geometry_dirty", pass.PendingGeometryDirty.size()},
      {"pass_mesh_revision", pass.meshRevision}, {"cache_mesh_revision", cache.GetMeshRevision()},
      {"pass_cull_revision", pass.cullRevision}, {"cache_cull_revision", cache.GetCullRevision()}};
  Require(passOk, "opaque pass has every unique current resident source and both selected visible batches");
  target.Clear();
  Require(bindings.Bind(7, 8), "real section atlas and table are bound for the normal draw");
  SetUniforms(program, bindings);
  const auto handleLocation = program.GetUniformLocation("uSurfaceSectionLightHandle");
  Require(handleLocation >= 0, "normal material has a live direct field handle uniform");
  Json draws = Json::array(), gpuIdentity = Json::array();
  bool receiverIssued = false;
  for (const auto &batch : pass.batches)
  {
    if (batch.chunkCoord != Section)
      continue;
    Require(batch.renderLightBinding == lease && !batch.AlphaCutout,
            "actual opaque draw inherits its cache section lease and material");
    const auto words = bindings.PrepareDraw(batch.renderLightBinding);
    Require(words && *words == lease->ShaderWords() && bindings.IsResident(lease),
            "draw uses exact current resident field words");
    const auto texture = textures.GetTextures().at(batch.blockId).GetTextureId();
    Require(texture != 0, "draw uses the committed material atlas");
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    GLint width{}, height{}, minFilter{}, magFilter{};
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &minFilter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &magFilter);
    Require(width == 6 && height == 1 && minFilter == GL_NEAREST && magFilter == GL_NEAREST,
            "actual committed box uses the fixed six-face nearest material atlas");
    std::array<uint8_t, 24> atlas{};
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas.data());
    Require(std::all_of(atlas.begin(), atlas.end(), [](uint8_t channel) { return channel == 255; }),
            "actual material atlas contains only the opaque white source swatch");
    program.SetInt("uAlphaCutout", 0);
    glUniform4uiv(handleLocation, 1, words->data());
    BindGeometry(batch, target.Vao);
    glDrawElements(GL_TRIANGLES, batch.indexCountGl, GL_UNSIGNED_INT,
                   reinterpret_cast<void *>(batch.eboByteOffset));
    auto gpu = BufferIdentity(batch);
    gpuIdentity.push_back(gpu);
    gpu["actual_material"] = {{"texture", texture}, {"extent", {width, height}}, {"min_filter", minFilter},
                               {"mag_filter", magFilter}, {"level0_rgba", atlas}};
    gpu["bound_field_words"] = *words;
    gpu["actual_issue"] = true;
    if (batch.blockId == receiver)
    {
      Require(!receiverIssued, "the opaque receiver has one actual material batch");
      const auto observed = boundProbe.Capture(program.GetProgramID(), *words, {0, 0, 0}, *field.Volume());
      Require(observed.captured && observed.valid && observed.cpu_matches && !observed.draw_table &&
                  observed.program == program.GetProgramID() && observed.handle == *words &&
                  observed.atlas_texture && observed.table_texture,
              "actual bound shader samples the entire current CPU-certified padded field");
      const auto packed = [&](size_t i)
      {
        const auto cell = Receivers[i] + glm::ivec3(0, 1, 0);
        return observed.data.cells[SectionLightVolume::Index(cell.x, cell.y, cell.z)];
      };
      for (size_t i = 0; i < Receivers.size(); ++i)
        Require(packed(i) == (SourceBlockLight(emission, i) << 4u), "bound physical sky/block match authored AIR cells");
      gpu["actual_field"] = {{"program", observed.program}, {"atlas", observed.atlas_texture},
                             {"table", observed.table_texture}, {"cpu_equal", observed.cpu_matches},
                             {"packed", {packed(0), packed(1)}}};
      receiverIssued = true;
    }
    draws.push_back(std::move(gpu));
  }
  Require(receiverIssued, "the receiver was submitted using the production normal program");
  pass.VertexPool.SignalDrawComplete();
  Json pixels = Json::array();
  for (size_t i = 0; i < Pixels.size(); ++i)
  {
    const auto point = Pixels[i];
    const bool covered = !(removed && i == 1);
    const auto expected = covered ? SourceColor(SourceBlockLight(emission, i)) : Background;
    const float expectedDepth = covered ? FloorDepth : 1.f;
    Rgba rgba{};
    float depth{};
    glReadPixels(point[0], point[1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glReadPixels(point[0], point[1], 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    pixels.push_back({{"pixel", point}, {"rgba", rgba}, {"depth", depth}, {"expected_rgba", expected},
                      {"expected_depth", expectedDepth}});
  }
  Require(glGetError() == GL_NO_ERROR, "pooled draw and framebuffer readback have no GL error");
  return {{"gpu_geometry", std::move(gpuIdentity)}, {"draws", std::move(draws)}, {"pixels", std::move(pixels)}};
}

inline void RequirePixels(const Json &row)
{
  for (const auto &pixel : row.at("pixels"))
    Require(pixel.at("rgba") == pixel.at("expected_rgba") &&
                std::abs(pixel.at("depth").get<float>() - pixel.at("expected_depth").get<float>()) <= D24Quantum,
            "fixed source-derived RGBA8 and D24 match the actual normal framebuffer");
}

inline Json VoxelIdentity(const UBlockWorld &world)
{
  std::vector<std::array<int, 4>> blocks;
  world.ForEachBlock([&](glm::ivec3 cell, BlockId id)
  {
    if (id != BLOCK_AIR)
      blocks.push_back({cell.x, cell.y, cell.z, id});
  });
  std::sort(blocks.begin(), blocks.end());
  return blocks;
}

inline Json ObserveFrame(UWorld &world, const UTextureCubeStorage &textures,
                         SectionRenderLightBindings &bindings, UGreedyGpuBackend &backend,
                         GreedyGpuPassCache &pass, UShaderProgram &program, OffscreenTarget &target,
                         BoundSectionLightProbe &boundProbe, BlockId receiver, int emission, bool removed,
                         const std::vector<glm::ivec3> &sections, Json &publicationReceipt)
{
  auto &cache = world.GetMeshService().GetCache();
  auto &blocks = world.GetBlockWorld();
  const auto geometry = cache.GetPublishedGeometryRenderInputs(Section);
  const auto currentGeometry = blocks.CaptureCurrentGeometryRenderInputs(Section);
  const auto field = blocks.CaptureRenderLightSnapshot(Section);
  const auto cachedField = cache.GetPublishedRenderLightSnapshot(Section);
  const auto lease = cache.GetPublishedRenderLightBinding(Section);
  const auto currentCatalog = world.GetBlockRegistry().GetDefinitionsCatalogSnapshot();
  Require(geometry && geometry->Matches(currentGeometry) && cache.IsPublishedMeshCurrentForInputs(Section, blocks) &&
              field && cachedField && field->Volume() && field->LightCatalog() == currentCatalog &&
              cachedField->LightCatalog() == currentCatalog && cachedField->Volume() &&
              cachedField->Volume()->cells == field->Volume()->cells &&
              lease && lease->Matches(cache.GetCaptureStore().WorldEpoch(), *geometry, *field) &&
              lease->LightSnapshot().LightCatalog() == currentCatalog && bindings.IsResident(lease),
          "live cache artifact, current full lighting catalog, and resident GL binding agree");
  Json samples = Json::array();
  for (size_t i = 0; i < Receivers.size(); ++i)
  {
    const auto cell = Receivers[i] + glm::ivec3(0, 1, 0);
    const auto sample = blocks.SampleSceneLight(cell);
    Require(blocks.GetBlock(cell) == BLOCK_AIR && sample.IsReady() &&
                sample.state == SceneLightState::Computed && sample.packed &&
                *sample.packed == (SourceBlockLight(emission, i) << 4u) &&
                sample.field_incarnation == field->FieldIncarnation() && sample.field_revision == field->FieldRevision(),
            "current typed AIR sample matches the authored light and live draw field");
    samples.push_back({{"cell", Components(cell)}, {"ready", sample.IsReady()}, {"state", "Computed"},
                       {"packed", *sample.packed}, {"field_incarnation", sample.field_incarnation},
                       {"field_revision", sample.field_revision}});
  }
  auto row = Render(cache, textures, bindings, backend, pass, program, target, boundProbe,
                    *field, lease, receiver, emission, removed, sections, publicationReceipt);
  row["geometry"] = SerializeGeometry(*geometry);
  row["mesh_publication_count"] = cache.GetPublishCount(Section);
  row["mesh_revision"] = cache.GetMeshRevision();
  row["section_mesh_revision"] = cache.GetChunkMeshRevision(Section);
  row["geometry_publication_revision"] = cache.GetMeshPublishRevs(Section).geom_rev;
  row["pass_publication_version"] = pass.publicationVersion;
  row["full_catalog"] = reinterpret_cast<uintptr_t>(currentCatalog.get());
  row["lease"] = reinterpret_cast<uintptr_t>(lease.get());
  row["lease_words"] = lease->ShaderWords();
  row["field_incarnation"] = field->FieldIncarnation();
  row["field_revision"] = field->FieldRevision();
  row["samples"] = std::move(samples);
  row["emission"] = emission;
  return row;
}

template<class Counts> Json Counters(const Counts &counts)
{
  return {{"mesh_submit_attempts", counts.MeshSubmitAttempts}, {"mesh_accepted", counts.MeshAccepted},
          {"mesh_worker_starts", counts.MeshWorkerStarts}, {"cpu_mesh_builds", counts.CpuMeshBuilds},
          {"gpu_geometry_dispatches", counts.GpuGeometryDispatches}, {"pool_allocation_attempts", counts.PoolAllocationAttempts},
          {"vertex_write_calls", counts.VertexWriteCalls}, {"vertex_write_bytes", counts.VertexWriteBytes},
          {"index_write_calls", counts.IndexWriteCalls}, {"index_write_bytes", counts.IndexWriteBytes},
          {"geometry_copy_calls", counts.GeometryCopyCalls}, {"geometry_copy_bytes", counts.GeometryCopyBytes}};
}

inline unsigned UnknownGeometryNeighbors(const UBlockWorld &blocks, glm::ivec3 coord)
{
  const std::array<glm::ivec3, 6> offsets{{{-1, 0, 0}, {1, 0, 0}, {0, -1, 0},
                                           {0, 1, 0}, {0, 0, -1}, {0, 0, 1}}};
  unsigned mask{};
  for (size_t i = 0; i < offsets.size(); ++i)
    if (blocks.CaptureInputStamp(coord + offsets[i], false, true).missingEvidence == MissingChunkEvidence::Unknown)
      mask |= 1u << i;
  return mask;
}

inline Json Settle(UWorld &world, Json *receipt = nullptr, const char *phase = "settle",
                   const std::function<void()> &beforeMeshDrain = {})
{
  auto &mesh = world.GetMeshService();
  auto &blocks = world.GetBlockWorld();
  auto &registry = world.GetBlockRegistry();
  auto &cache = mesh.GetCache();
  int completed{}, scheduled{}, syncRebuilt{};
  const auto fail = [&](const char *reason, int tick) -> Json
  {
    if (receipt)
    {
      Json sectors = Json::array();
      const auto catalog = registry.GetDefinitionsCatalogSnapshot();
      blocks.GetChunkManager().ForEachChunk([&](const UChunk &chunk)
      {
        const auto coord = chunk.GetCoord();
        int32_t index{}, size{};
        const auto queue = cache.GetDirtyQueueTrace(coord, index, size);
        const auto *demand = cache.GetRenderDemandStore().Find(coord);
        sectors.push_back({{"coord", Components(coord)}, {"unknown_geometry_faces", UnknownGeometryNeighbors(blocks, coord)},
            {"current_render_field", bool(blocks.CaptureRenderLightSnapshot(coord))},
            {"current_light_calculation", blocks.HasCompleteLightSamplingCalculation(coord, catalog)},
            {"current_light_settlement", world.HasCurrentChunkSliceLightSettlement(coord)},
            {"field_revision", chunk.GetLightFieldRevision()}, {"demand_epoch", demand ? demand->world_epoch : 0},
            {"settled_light_revision", demand ? demand->settled_light_rev : 0},
            {"desired_geometry_revision", demand ? demand->desired_geom_rev : 0},
            {"dirty_queue_kind", queue}, {"dirty_queue_index", index}, {"dirty_queue_size", size},
            {"capture_pending", cache.HasPendingCaptureWork(coord)}, {"mesh_inflight", cache.HasInflightMeshBuild(coord)},
            {"geometry_awaiting_light", cache.IsGeometryAwaitingLight(coord)},
            {"publications", cache.GetPublishCount(coord)}, {"drawable", cache.HasDrawableGreedyMesh(coord)}});
      });
      const auto &defer = cache.GetLastMeshSnapshotDeferStats();
      (*receipt)["terminal_settle_failure"] = {{"phase", phase}, {"reason", reason}, {"drain_ticks", tick},
          {"capture_epoch", cache.GetCaptureStore().WorldEpoch()},
          {"physical_capture", cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField},
          {"emission_pending", world.HasPendingBlockEmissionRefresh()}, {"light_pending", world.HasPendingAsyncRelightWork()},
          {"mesh_pending", cache.HasPendingAsyncMeshWork()}, {"mesh_completed", cache.GetMeshCompletedSize()},
          {"dirty", cache.GetDirtyCount()}, {"capture_pending", cache.GetPendingCaptureCount()},
          {"gpu_pending", cache.GetPendingGpuAppliesCount()}, {"geometry_awaiting_light", cache.GetGeometryAwaitingLightCount()},
          {"field_refresh_pending", cache.GetPublishedLightRefreshPendingCount()},
          {"completed", completed}, {"scheduled", scheduled}, {"sync_rebuilt", syncRebuilt},
          {"last_capture_defer", {{"missing_faces", defer.MissingNeighborFaces}, {"missing_band", defer.MissingCaptureBand},
              {"dependencies", defer.DependencyChanged}, {"publication_rejected", defer.PublicationRejected},
              {"store_commit_rejected", defer.StoreCommitRejected}, {"allocation_refused", defer.AllocationRefused},
              {"budget", defer.RefreshCountBudget}, {"pipeline_bytes", defer.PipelineBytes}}},
          {"sections", std::move(sectors)}};
    }
    throw std::runtime_error(reason);
  };
  for (int tick = 0; tick < 32; ++tick)
  {
    const bool lightServed = world.DrainPendingBlockEmissionRefresh();
    if (world.HasPendingAsyncRelightWork())
    {
      if (!world.WaitForPendingRelightJobsFor(std::chrono::seconds(2)))
        fail("fixed-scene actual light workers do not reach idle", tick + 1);
      world.DrainAsyncRelightResults(32, true, false);
    }
    if (beforeMeshDrain)
      beforeMeshDrain();
    const auto stats = mesh.RebuildDirtyChunksWithStats(blocks, registry, 32, 32);
    completed += stats.Completed;
    scheduled += stats.Scheduled;
    syncRebuilt += stats.SyncRebuilt;
    if (!mesh.WaitForAsyncMeshIdleFor(std::chrono::seconds(2)))
      fail("fixed-scene actual mesh workers do not reach idle", tick + 1);
    if (lightServed && !world.HasPendingAsyncRelightWork() && !cache.HasPendingAsyncMeshWork() &&
        !cache.HasPendingDirty() && !cache.GetPendingCaptureCount() && !cache.GetPendingGpuAppliesCount())
      return {{"drain_ticks", tick + 1}, {"completed", completed}, {"scheduled", scheduled},
              {"sync_rebuilt", syncRebuilt}, {"quiescent", true}};
  }
  return fail("fixed scene does not settle through actual light and mesh drains", 32);
}

inline void Run(const fs::path &root, const fs::path &reportPath, Json &report)
{
  auto &receipt = report["cutover"];
  receipt = {{"status", "FAIL"}, {"section", Components(Section)}, {"emitter", Components(Emitter)},
             {"receivers", {Components(Receivers[0]), Components(Receivers[1])}},
             {"roof_xz_inclusive", {-16, 31}}, {"roof_y", 15}, {"viewport", {Width, Height}},
             {"normal_shader", {"shaders/vshader_greedy.glsl", "shaders/fshader_greedy.glsl"}},
             {"expected_emission_rgba", {SourceColor(13), SourceColor(5)}},
             {"scope", "Fixed direct indexed desktop Full, production CPU mesh cache, pooled VBO/EBO and section field draw binding."}};
  auto baseTextures = std::make_shared<UTextureBaseStorage>();
  auto textures = std::make_shared<UTextureCubeStorage>(baseTextures);
  struct TextureCleanup
  {
    UTextureCubeStorage &Storage;
    ~TextureCleanup() { Storage.Clear(); }
  } textureCleanup{*textures};
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  auto merge = std::make_shared<UBlockMergeRegistry>();
  auto placeholder = std::make_shared<UPlaceholderTextureCache>(
      reportPath.parent_path() / "light-only-placeholder", 16, glm::vec3(1.f));
  auto world = std::make_shared<UWorld>(textures, nullptr);
  UCore core(baseTextures, textures, nullptr, nullptr, world, nullptr, nullptr);
  LightOnlyCatalogCutoverFixtureAccess::ConfigureCore(core, definitions, merge, placeholder);
  merge->Rebuild({}, placeholder, 16);
  const std::string white = "s5_cutover_white";
  const std::array<std::string, 6> stems{white, white, white, white, white, white};
  BlockDefinition stone;
  stone.Name = "s5_cutover_receiver";
  stone.Physics = BlockPhysicsProfile::Solid();
  BlockDefinition emitter = stone;
  emitter.Name = "s5_cutover_emitter";
  emitter.Lighting.Emission = 14;
  merge->RegisterRuntimeBlock(stone, stems);
  merge->RegisterRuntimeBlock(emitter, stems);
  const auto flush = merge->FlushRuntimeOverlay();
  Require(flush.PatchedDescriptors.size() == 2 && flush.RemovedBlockIds.empty(),
          "real runtime catalog contains the two committed source descriptors");
  merge->PopulateBlockDefinitionStorage(*definitions);
  const auto receiver = merge->ResolveName(stone.Name), source = merge->ResolveName(emitter.Name);
  Require(receiver != BLOCK_AIR && source != BLOCK_AIR && receiver != source,
          "actual runtime authoring assigns distinct persistent receiver and emitter IDs");
  baseTextures->RegisterPixels(white, {1, 1, {255, 255, 255, 255}});
  textures->SetBlockDefinitions(definitions);
  textures->BuildFromDescriptors(merge->GetCubeDescriptors());
  receipt["source_id"] = source;
  receipt["receiver_id"] = receiver;

  world->SetStreamingEnabled(false);
  auto procedural = world->GetProceduralSettings();
  procedural.MinHeight = 0;
  procedural.MaxHeight = 31;
  procedural.SeaLevel = 0;
  procedural.AsyncRelight = false;
  world->SetProceduralSettings(procedural, false);
  auto settings = RenderSettings::Default();
  settings.GreedyMeshing = settings.FaceQuads = settings.AsyncMeshing = true;
  settings.GpuPackedMeshing = false;
  settings.Lighting = LightingMode::Full;
  settings.LightingModeExplicit = true;
  world->SetRenderSettings(settings);
  auto &registry = world->GetBlockRegistry();
  Require(registry.IsSolid(receiver) && registry.IsSolid(source) && registry.GetLightEmission(source) == 14,
          "actual registry observes the authored opaque roof, receivers and emission14");
  auto &blocks = world->GetBlockWorld();
  blocks.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (int x = -16; x <= 31; ++x)
    for (int z = -16; z <= 31; ++z)
      blocks.SetBlock({x, 15, z}, receiver);
  for (const auto cell : Receivers)
    blocks.SetBlock(cell, receiver);
  blocks.SetBlock(Emitter, source);
  const auto voxels = VoxelIdentity(blocks);
  Require(voxels.size() == 48 * 48 + 3 && blocks.GetBlock(Emitter) == source,
          "the authored roof, pair of floors and emitter are the entire fixed geometry");
  std::vector<glm::ivec3> targets;
  for (int x = -1; x <= 1; ++x)
    for (int z = -1; z <= 1; ++z)
      targets.push_back({x, 0, z});
  RelightJobSpec initialSpec;
  initialSpec.min_world_y = 0;
  initialSpec.max_world_y = 31;
  const auto initial = UChunkRelightSnapshot::CaptureSections(blocks, initialSpec, targets).Compute(registry);
  Require(initial.inputs_complete && initial.chunks.size() == targets.size(), "the actual cold solver completes all roof sections");
  for (const auto &section : initial.chunks)
    Require(InstallComputedLight(blocks, section, true, true), "cold light installs ordinary interior and padded data");
  const auto oldCatalog = registry.GetDefinitionsCatalogSnapshot();
  Require(blocks.RecordLightCalculation(initial, oldCatalog) == targets.size(), "cold light records all ordinary certificates");
  auto &mesh = world->GetMeshService();
  auto &cache = mesh.GetCache();
  auto bindings = std::make_shared<SectionRenderLightBindings>();
  const std::weak_ptr<SectionRenderLightBindings> bindingOwner(bindings);
  // PrepareForWorld follows the normal capture epoch and world geometry identity.
  cache.SetPrepareRenderLightFn([bindingOwner](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                                              const SectionRenderLightSnapshot &light)
      -> std::shared_ptr<SectionRenderLightBinding>
  {
    const auto live = bindingOwner.lock();
    return live ? live->PrepareForWorld(epoch, geometry, light) : nullptr;
  });
  // RebuildAll would clear the cache and bump the capture epoch, then drain
  // immediately. Install the same ordinary dirty cohort first, record the
  // verified light settlement on that final epoch, then run the ordinary drain.
  mesh.RebuildDirtyChunksWithStats(blocks, registry, 0, 0);
  cache.MarkAllDirtyFromWorld(blocks, true);
  Require(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField,
          "cold fixture enters the actual PhysicalField capture policy before requesting geometry");
  auto &bootstrap = receipt["cold_bootstrap"];
  bootstrap = {{"capture_epoch", cache.GetCaptureStore().WorldEpoch()}, {"sections", Json::array()}};
  for (const auto coord : targets)
  {
    const auto unknown = UnknownGeometryNeighbors(blocks, coord);
    const bool certificate = blocks.HasCompleteLightSamplingCalculation(coord, oldCatalog);
    const bool settledBefore = world->HasCurrentChunkSliceLightSettlement(coord);
    world->NoteChunkSliceLightCalculationSettled(coord);
    const bool settled = world->HasCurrentChunkSliceLightSettlement(coord);
    bootstrap["sections"].push_back({{"coord", Components(coord)}, {"unknown_geometry_faces", unknown},
        {"current_light_calculation", certificate}, {"settled_before_notification", settledBefore},
        {"settled_after_notification", settled}});
    Require(!unknown && certificate && settled,
            "cold publication has known source neighbors and actual current light settlement in the final mesh epoch");
  }
  receipt["cold_settle"] = Settle(*world, &receipt, "cold_baseline");
  Require(cache.HasDrawableGreedyMesh(Section) && !cache.HasLiveGpuDraw(Section) &&
              cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField,
          "selected scene warms the actual CPU physical geometry publication to idle");

  UGreedyGpuBackend backend;
  GreedyGpuPassCache pass;
  pass.passId = GreedyGpuPassId::Opaque;
  struct PassCleanup
  {
    UGreedyGpuBackend &Backend;
    GreedyGpuPassCache &Pass;
    ~PassCleanup() { Backend.DestroyPass(Pass); }
  } passCleanup{backend, pass};
  UShaderProgram program;
  Require(program.CreateFromFiles((root / "shaders/vshader_greedy.glsl").string(),
                                  (root / "shaders/fshader_greedy.glsl").string()),
          "cutover fixture links actual desktop normal material program");
  OffscreenTarget target;
  target.Initialize();
  BoundSectionLightProbe probe;

  auto &before = receipt["baseline"];
  auto &passReceipts = receipt["opaque_pass"];
  before = ObserveFrame(*world, *textures, *bindings, backend, pass, program, target, probe,
                        receiver, 14, false, targets, passReceipts["baseline"]);
  RequirePixels(before);
  auto &after = receipt["emission_only"];
  {
    GeometryWorkObservation work;
    UGeometryWorkObservationScope observe(work);
    const auto oldLease = cache.GetPublishedRenderLightBinding(Section);
    Require(oldLease && oldLease->LightSnapshot().LightCatalog() == oldCatalog,
            "the predecessor is the actual bound catalog before the scalar edit");
    const auto oldField = oldLease->LightSnapshot();
    const auto publication = core.SetRuntimeBlockEmission(source, 6);
    Require(publication.Status == BlockEmissionPublicationStatus::Published && publication.Id == source &&
                publication.PreviousEmission == 14 && publication.Emission == 6 &&
                publication.PreviousCatalog == oldCatalog && publication.CurrentCatalog != oldCatalog &&
                publication.CurrentCatalog == registry.GetDefinitionsCatalogSnapshot() &&
                SameGeometryCatalog(publication.PreviousCatalog, publication.CurrentCatalog) &&
                registry.GetLightEmission(source) == 6 && blocks.GetBlock(Emitter) == source,
            "ordinary typed Core publication changes only the live same-ID emission with preserved geometry lineage");
    bool sawStaleBinding = false;
    const auto verifyStaleBinding = [&]
    {
      if (sawStaleBinding)
        return;
      const auto currentField = blocks.CaptureRenderLightSnapshot(Section);
      if (!currentField)
        return;
      const auto geometry = blocks.CaptureCurrentGeometryRenderInputs(Section);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      Require(currentField->LightCatalog() == publication.CurrentCatalog &&
                  oldField.LightCatalog() == publication.PreviousCatalog &&
                  currentField->MatchesGeometry(oldLease->GeometryInputs()) &&
                  oldLease->LightSnapshot().LightCatalog() == oldCatalog &&
                  oldLease->Matches(epoch, geometry, oldField) &&
                  !oldLease->Matches(epoch, geometry, *currentField),
              "before cache refresh the actual old binding retains its old field but rejects new full authority over the same geometry");
      receipt["stale_binding_before_cache_refresh"] = {{"lease", reinterpret_cast<uintptr_t>(oldLease.get())},
          {"world_epoch", epoch}, {"old_field_revision", oldField.FieldRevision()},
          {"current_field_revision", currentField->FieldRevision()}, {"same_geometry", true},
          {"matches_old_full_field", true}, {"matches_current_full_field", false}};
      sawStaleBinding = true;
    };
    const auto settled = Settle(*world, &receipt, "emission_only", verifyStaleBinding);
    Require(sawStaleBinding, "the same emission service window sees the stale binding before refreshing it");
    after = ObserveFrame(*world, *textures, *bindings, backend, pass, program, target, probe,
                         receiver, 6, false, targets, passReceipts["emission_only"]);
    after["mesh_service"] = settled;
    after["geometry_work"] = Counters(work.Snapshot());
  }
  RequirePixels(after);
  Require(std::all_of(after.at("geometry_work").begin(), after.at("geometry_work").end(),
                      [](const Json &value) { return value == 0; }) &&
              after.at("mesh_service").at("scheduled") == 0 && after.at("mesh_service").at("sync_rebuilt") == 0,
          "whole emission service and draw window contains zero actual geometry jobs, allocations and writes");
  for (const char *key : {"geometry", "mesh_publication_count", "mesh_revision", "section_mesh_revision",
                          "geometry_publication_revision", "lease", "lease_words", "gpu_geometry"})
    Require(after.at(key) == before.at(key), "emission preserves geometry, published lease and resident GPU buffer payload identity");
  Require(passReceipts.at("baseline").at("resident_rows") == passReceipts.at("emission_only").at("resident_rows"),
          "emission retains all resident opaque allocations including offscreen roof sections");
  const auto &oldDraws = before.at("draws");
  const auto &newDraws = after.at("draws");
  Require(oldDraws.size() == newDraws.size(), "emission retains every submitted material row");
  for (size_t i = 0; i < oldDraws.size(); ++i)
  {
    Require(oldDraws[i].at("actual_material") == newDraws[i].at("actual_material"),
            "emission retains each actual material texture and all source atlas bytes");
    if (oldDraws[i].contains("actual_field"))
      for (const char *key : {"program", "atlas", "table"})
        Require(oldDraws[i].at("actual_field").at(key) == newDraws[i].at("actual_field").at(key),
                "emission refreshes the field through the same actual shader atlas and table");
  }
  Require(after.at("full_catalog") != before.at("full_catalog") && after.at("field_incarnation") == before.at("field_incarnation") &&
              after.at("field_revision").get<uint64_t>() > before.at("field_revision").get<uint64_t>() && VoxelIdentity(blocks) == voxels,
          "emission installs new field authority and leaves every authored block unchanged");

  auto &control = receipt["geometry_edit"];
  {
    GeometryWorkObservation work;
    UGeometryWorkObservationScope observe(work);
    Require(world->DelBlockAt(Receivers[1]) && blocks.GetBlock(Receivers[1]) == BLOCK_AIR,
            "ordinary world geometry edit removes only the second floor receiver");
    const auto settled = Settle(*world, &receipt, "geometry_edit");
    control = ObserveFrame(*world, *textures, *bindings, backend, pass, program, target, probe,
                           receiver, 6, true, targets, passReceipts["geometry_edit"]);
    control["mesh_service"] = settled;
    control["geometry_work"] = Counters(work.Snapshot());
  }
  RequirePixels(control);
  auto editedVoxels = voxels;
  const auto deleted = std::find(editedVoxels.begin(), editedVoxels.end(), std::array<int, 4>{4, 3, 5, receiver});
  Require(deleted != editedVoxels.end(), "geometry control refers to the original second authored voxel");
  editedVoxels.erase(deleted);
  const auto &writes = control.at("geometry_work");
  Require(control.at("geometry") != after.at("geometry") && VoxelIdentity(blocks) == editedVoxels &&
              control.at("gpu_geometry") != after.at("gpu_geometry") && writes.at("cpu_mesh_builds").get<uint64_t>() > 0 &&
              writes.at("gpu_geometry_dispatches") == 0 && writes.at("vertex_write_bytes").get<uint64_t>() > 0 &&
              writes.at("index_write_bytes").get<uint64_t>() > 0,
          "ordinary geometry removal changes source and retained storage, and the actual work observers record a CPU rebuild and uploads");
  receipt["status"] = "PASS";
}

} // namespace light_only_catalog_cutover_fixture
} // namespace cutum
