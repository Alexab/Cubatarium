#pragma once

#include "App/Platform/DesktopPlatformPaths.h"
#include "Diagnostics/MemoryAccounting/CreatureQueueStorage.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/Gltf/CreatureGltfBonePalette.h"
#include "Creatures/Visual/Gltf/CreatureGltfLoader.h"
#include "Creatures/Visual/SkinnedCreatureFieldAudit.h"
#include "Gui/Preview/CreaturePreviewRenderer.h"
#include "Render/Engine/CreatureDrawPass.h"
#include "Render/Textures/GlTextureOwner.h"
#include "Test/Native/FpArmMaterialReadback.h"
#include "Test/Native/ItemPresentationQa.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <vector>

namespace cutum::creature_preview_isolation_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

inline void Require(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

inline uint64_t ImageHash(const std::vector<uint8_t> &pixels)
{
  uint64_t hash = 14695981039346656037ull;
  for (uint8_t byte : pixels)
  {
    hash ^= byte;
    hash *= 1099511628211ull;
  }
  return hash;
}

inline std::array<float, 16> MatrixValues(const glm::mat4 &matrix)
{
  std::array<float, 16> values{};
  for (int col = 0; col < 4; ++col)
    for (int row = 0; row < 4; ++row)
      values[col * 4 + row] = matrix[col][row];
  return values;
}

inline void Run(const fs::path &repository, const fs::path &reportPath, Json &report)
{
  // The production creature slot icon calls this exact 64px view with the
  // defaults for animation, pose, equipment and ordinary opaque background.
  constexpr int size = 64;
  constexpr float yaw = 45.f, pitch = 32.f;
  constexpr size_t bytes = size * size * 4;
  constexpr float worldIdleTime = .06f;
  const auto rat = repository / "models/creatures/rat";
  const auto model = rat / "model.gltf";
  const auto skin = rat / "textures/body.png";
  const auto owned = reportPath.parent_path() / (reportPath.stem().string() + "-fixture");
  const auto stagedSkin = owned / "creatures/rat/textures/body.png";
  Require(fs::create_directory(owned), "preview isolation fixture owns fresh output storage");
  fs::create_directories(stagedSkin.parent_path());
  Require(fs::copy_file(skin, stagedSkin), "stage the original rat body texture byte-for-byte");

  IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  auto definitions = std::make_shared<UCreatureDefinitionStorage>();
  Require(definitions->LoadFile((rat / "creature.json").string()), "load the shipped rat definition");
  auto skins = std::make_shared<USkinDefinitionStorage>();
  auto textures = std::make_shared<UCreatureTextureStorage>();
  Require(textures->LoadFromCreatureAndSkinRoots((owned / "creatures").string(), ""),
          "load the real rat body texture through the ordinary creature catalog");
  const GLuint expectedTexture = textures->GetTexture("rat/body");
  const auto asset = CreatureGltfLoader::LoadFromFile(model.string());
  Require(expectedTexture && asset && asset->loaded && asset->hasSkin && asset->primitives.size() == 1,
          "use the real source rat texture and single skinned primitive");
  const auto &mesh = asset->primitives.front();
  const auto worldPalette = ComputeGltfSkinMatrices(*asset, &asset->animations.at(asset->animationIndexByName.at("idle")),
                                                     worldIdleTime, true);
  Require(mesh.skinned && mesh.mesh.interleavedPosUv.size() == 480 * 5 &&
              mesh.mesh.indices.size() == 720 && worldPalette.size() == 17,
          "actual source rat shape is 480 vertices, 720 indices and 17 bones");

  const auto shaders = std::make_shared<UShaderManager>();
  UCreatureDrawPass worldPass;
  struct Retire
  {
    UCreatureDrawPass &WorldPass;
    ~Retire()
    {
      WorldPass.DestroyBuffers();
      CreatureMeshGpuCache::Instance().DestroyAll();
    }
  } retire{worldPass};
  Require(worldPass.InitBuffers(*shaders), "initialize the real world creature draw pass");
  UCreaturePreviewRenderer preview(definitions, skins, textures, shaders);
  Require(preview.Initialize(), "initialize the ordinary creature preview renderer");
  const auto worldProgram = shaders->GetShader("creature_skinned");
  const auto previewProgram = shaders->GetShader("creature_preview_skinned");
  Require(worldProgram && previewProgram && worldProgram->GetProgramID() != previewProgram->GetProgramID(),
          "real shared manager owns distinct world and preview linked program names");

  UItemQaTarget worldTarget(size, size);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glClearDepth(1.0);
  const glm::mat4 worldMvp(1.f);
  report["inputs"] = {{"model", model.generic_string()}, {"texture", skin.generic_string()},
      {"texture_key", "rat/body"}, {"extent", {size, size}}, {"yaw", yaw}, {"pitch", pitch},
      {"animation_time", 0}, {"default_opaque_background", true}, {"world_animation_time", worldIdleTime},
      {"program_source", {{"vertex", (repository / "shaders/vshader_creature_skinned.glsl").generic_string()},
                          {"fragment", (repository / "shaders/fshader_creature_skinned.glsl").generic_string()}}},
      {"scope", "CONTROLLED_WORLD_PREDECESSORS_AND_ORDINARY_CREATURE_ICON"}};

  std::array<std::vector<uint8_t>, 2> worldRgba, previewRgba;
  std::array<uint64_t, 4> predecessorHashes{};
  glm::mat4 precedingPreviewMvp{0.f};
  const auto writeRgba = [&](const char *kind, size_t phase, const std::vector<uint8_t> &pixels,
                             size_t covered, const FpArmTransferReceipt &receipt) {
    const auto file = reportPath.stem().string() + "-" + kind + "-sky" + std::to_string(phase) + ".rgba8";
    Require(WriteExclusiveFpArmBytes(reportPath.parent_path() / file, pixels.data(), pixels.size()),
            "write new complete actual RGBA proof");
    return Json{{"file", file}, {"bytes", pixels.size()}, {"fnv64", ImageHash(pixels)},
                {"covered_pixels", covered}, {"readback", FpArmTransferJson(receipt)}};
  };

  // Retain both predecessor owners so their identities cannot be reused. The
  // ordinary preview overwrites the shared UBO between the two world draws.
  const std::array<std::shared_ptr<const std::vector<glm::mat4>>, 2> predecessorPalettes{
      std::make_shared<const std::vector<glm::mat4>>(worldPalette),
      std::make_shared<const std::vector<glm::mat4>>(worldPalette)};
  for (size_t phase = 0; phase < predecessorPalettes.size(); ++phase)
  {
    worldTarget.Bind();
    glClearColor(.08f, .09f, .12f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    worldProgram->Use();
    worldProgram->SetFloat("uCreatureLitEnabled", 1.f);
    worldPass.SetActiveLight({static_cast<float>(phase), 0.f});
    worldPass.SetActiveFog(0.f);

    auto world = SkinnedCreatureFieldAudit{};
    world.QueueKeyQualified = true;
    world.QueuedMatches = 1;
    world.Primitive = &mesh;
    world.Palette = predecessorPalettes[phase].get();
    world.Issue.Mesh = &mesh.mesh;
    world.Issue.SubmittedTexture = expectedTexture;
    world.Issue.SubmittedMvp = worldMvp;
    {
      USkinnedCreatureFieldAuditScope audit(&world);
      worldPass.DrawSkinnedMesh(worldMvp, expectedTexture, mesh, predecessorPalettes[phase]);
    }
    Require(world.Issues == 1 && world.Gpu.Readback && world.Gpu.BufferStateRestored &&
                world.Gpu.VertexCount == 480 && world.Gpu.IndexCount == 720 && world.PaletteGpu.ReadCount == 17 &&
                world.Issue.UniformsPresent && world.Issue.Program == worldProgram->GetProgramID() &&
                world.Issue.Texture == expectedTexture && world.Issue.LitEnabled == 1.f &&
                world.Issue.Light == glm::vec2(static_cast<float>(phase), 0.f) && world.Issue.Mvp == worldMvp &&
                world.Gpu.CpuHashes == world.Gpu.GpuHashes &&
                std::equal(worldPalette.begin(), worldPalette.end(), world.PaletteGpu.Matrices.begin()),
            "actual predecessor uses the same uploaded source geometry/17 matrices under its selected field gain");
    if (phase == 0)
      predecessorHashes = world.Gpu.GpuHashes;
    Require(world.Gpu.GpuHashes == predecessorHashes, "both predecessor draws use the exact same mesh bytes");

    auto &worldPixels = worldRgba[phase];
    worldPixels.resize(bytes);
    const auto worldRead = ReadFpArmRgba(worldTarget.Fbo, size, size, worldPixels.data(), worldPixels.size());
    Require(worldRead.Accepted(), "controlled predecessor RGBA readback restores transfer state");
    size_t worldCoverage = 0;
    for (size_t at = 3; at < bytes; at += 4)
    {
      Require(worldPixels[at] == 0 || worldPixels[at] == 255, "world body coverage is exact opaque or clear");
      worldCoverage += worldPixels[at] == 255;
    }
    Require(worldCoverage > 0 && worldCoverage < size * size, "predecessor draws a nonempty visible body");
    const auto worldReceipt = writeRgba("world", phase, worldPixels, worldCoverage, worldRead);

    CreaturePreviewSkinnedAudit observed;
    UGlTextureOwner image;
    struct SampleQuery
    {
      GLuint Name{};
      ~SampleQuery() { if (Name) glDeleteQueries(1, &Name); }
    } query;
    glGenQueries(1, &query.Name);
    Require(query.Name != 0, "allocate a visible-preview sample query");
    {
      struct QueryScope
      {
        explicit QueryScope(GLuint name) { glBeginQuery(GL_SAMPLES_PASSED, name); }
        ~QueryScope() { glEndQuery(GL_SAMPLES_PASSED); }
      } queryScope(query.Name);
      UCreaturePreviewSkinnedAuditScope audit(&observed);
      image = UGlTextureOwner(preview.RenderToUniqueTexture("rat", "", size, yaw, pitch));
    }
    GLuint samples = 0;
    glGetQueryObjectuiv(query.Name, GL_QUERY_RESULT, &samples);
    const int viewport[] = {0, 0, size, size};
    Require(image.Get() && observed.Issues == 1 && !observed.Overflow && observed.UniformsPresent &&
                observed.ExpectedProgram == previewProgram->GetProgramID() && observed.Program == observed.ExpectedProgram &&
                observed.Program != world.Issue.Program && observed.SubmittedTexture == expectedTexture &&
                observed.Texture == expectedTexture && observed.SamplerUnit == 0 && observed.ActiveUnit == 0 &&
                observed.VertexCount == 480 && observed.IndexCount == 720 && observed.BoneCount == 17 &&
                observed.PaletteBuffer == world.PaletteGpu.Buffer && observed.PaletteBinding == 0 &&
                observed.PaletteDeclaredBytes == 6144 && observed.MeshHash == mesh.GpuHash &&
                observed.ColorAttachment == image.Get() && observed.Framebuffer && observed.VertexArray && samples > 0 &&
                std::equal(observed.Viewport.begin(), observed.Viewport.end(), viewport) &&
                observed.Light == glm::vec2(1.f, 0.f) && observed.Tint == glm::vec4(1.f) &&
                observed.LitEnabled == 0.f && observed.FogEnabled == 0.f,
            "ordinary icon issue has its own unlit program, real rat texture and actual framebuffer attachment");
    if (phase == 0)
      precedingPreviewMvp = observed.BoundMvp;
    Require(observed.BoundMvp == precedingPreviewMvp, "ordinary icon poses and projections match exactly");

    auto &iconPixels = previewRgba[phase];
    iconPixels.resize(bytes);
    const auto iconRead = ReadFpArmAtlas(image.Get(), size, size, iconPixels.data(), iconPixels.size());
    Require(iconRead.Accepted(), "preview RGBA readback restores transfer state");
    constexpr std::array<size_t, 4> corners{0, (size - 1) * 4, (size - 1) * size * 4, bytes - 4};
    std::array<uint8_t, 4> background{};
    std::copy_n(iconPixels.begin(), background.size(), background.begin());
    for (const auto corner : corners)
      Require(std::equal(background.begin(), background.end(), iconPixels.begin() + corner),
              "ordinary preview has its common default clear background at all corners");
    size_t iconCoverage = 0;
    for (size_t at = 0; at < bytes; at += 4)
    {
      Require(iconPixels[at + 3] == 255, "ordinary icon destination is opaque");
      iconCoverage += !std::equal(background.begin(), background.end(), iconPixels.begin() + at);
    }
    Require(iconCoverage > 0 && iconCoverage < size * size, "ordinary preview draws a nonempty body on its original background");
    const auto iconReceipt = writeRgba("preview", phase, iconPixels, iconCoverage, iconRead);
    report["rows"].push_back({{"phase", phase == 0 ? "world_sky_zero" : "world_sky_one"},
      {"world", {{"program", world.Issue.Program}, {"texture", world.Issue.Texture}, {"vertex_count", world.Gpu.VertexCount},
        {"index_count", world.Gpu.IndexCount}, {"palette_count", world.PaletteGpu.ReadCount},
        {"light", {world.Issue.Light.x, world.Issue.Light.y}}, {"lit_enabled", world.Issue.LitEnabled},
        {"gpu_hashes", world.Gpu.GpuHashes}, {"bound_mvp", MatrixValues(world.Issue.Mvp)},
        {"rgba", worldReceipt}}},
      {"preview", {{"program", observed.Program}, {"expected_program", observed.ExpectedProgram}, {"texture", observed.Texture},
        {"submitted_texture", observed.SubmittedTexture}, {"vertex_count", observed.VertexCount}, {"index_count", observed.IndexCount},
        {"palette_count", observed.BoneCount}, {"sampler_unit", observed.SamplerUnit}, {"active_unit", observed.ActiveUnit},
        {"lit_enabled", observed.LitEnabled}, {"fog_enabled", observed.FogEnabled}, {"light", {observed.Light.x, observed.Light.y}},
        {"tint", {observed.Tint.x, observed.Tint.y, observed.Tint.z, observed.Tint.w}}, {"viewport", observed.Viewport},
        {"framebuffer", observed.Framebuffer}, {"color_attachment", observed.ColorAttachment}, {"returned_texture", image.Get()},
        {"samples_passed", samples}, {"bound_mvp", MatrixValues(observed.BoundMvp)},
        {"palette_buffer", observed.PaletteBuffer}, {"palette_binding", observed.PaletteBinding},
        {"palette_declared_bytes", observed.PaletteDeclaredBytes}, {"rgba", iconReceipt}}}});
  }

  bool sameCoverage = true;
  size_t changedWorldRgb = 0;
  for (size_t at = 0; at < bytes; at += 4)
  {
    sameCoverage &= worldRgba[0][at + 3] == worldRgba[1][at + 3];
    changedWorldRgb += worldRgba[0][at + 3] == 255 && worldRgba[1][at + 3] == 255 &&
        !std::equal(worldRgba[0].begin() + at, worldRgba[0].begin() + at + 3, worldRgba[1].begin() + at);
  }
  const bool previewEqual = previewRgba[0] == previewRgba[1];
  report["world_same_coverage"] = sameCoverage;
  report["world_changed_rgb_pixels"] = changedWorldRgb;
  report["preview_rgba_equal"] = previewEqual;
  Require(sameCoverage && changedWorldRgb > 0 && previewEqual && glGetError() == GL_NO_ERROR,
          "different real preceding world colors leave the whole ordinary icon RGBA unchanged");
  // Keep the two reference renders independent of the extra queue observation.
  std::weak_ptr<const std::vector<glm::mat4>> palette;
  size_t submissions = 0, backing = 0;
  preview.SetQaEnvelopeProbe(std::nullopt, [&](CreatureDrawQueue &queue, const glm::mat4 &) {
    ++submissions;
    const auto storage = CreatureQueueStorage::FrameUpper(queue);
    Require(&queue != &worldPass.GetDrawQueue() && queue.Size() == 1 && storage.supported &&
            queue.InspectSources().initialCapacity == 0 && queue.InspectSources().total == 1,
            "separate single-request preview queue");
    palette = queue.InspectRequests().front().BoneMatrices;
    backing = CreatureQueueStorage::Inspect(queue).retained;
    Require(!palette.expired() && backing == sizeof(CreatureDrawRequest) &&
            backing == storage.flushPeak, "preview request owns a live pose");
  });
  UGlTextureOwner observedIcon(preview.RenderToUniqueTexture("rat", "", size, yaw, pitch));
  preview.SetQaEnvelopeProbe(std::nullopt);
  Require(observedIcon.Get() && submissions == 1 && palette.expired() && glGetError() == GL_NO_ERROR,
          "preview queue and visual release pose on return");
  report["preview_queue"] = {{"inline",sizeof(CreatureDrawQueue)},{"backing",backing},
                             {"pose_released",true},{"submissions",submissions}};
}
} // namespace cutum::creature_preview_isolation_fixture
