#pragma once

#include "Blocks/BlockDefinitionStorage.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Textures/TextureCube.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Test/Native/ItemPresentationQa.h"
#include "ThirdParty/stb_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <vector>

namespace cutum::fp_held_block_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

inline void Require(bool condition, const char *message)
{
  if (!condition)
    throw std::runtime_error(message);
}

inline void Run(const fs::path &repository, const fs::path &reportPath, Json &report)
{
  constexpr int width = 1280, height = 720;
  constexpr uint64_t expectedMesh = 10769351474325007673ull;
  // Source-projected fixed fallback-arm pose and indexed held cube. These
  // points are inside visible triangles (barycentric minimum > .32), 24 px
  // apart, and away from nearest-sampling texel boundaries. No readback is
  // used to choose them. Texel coordinates refer to the shipped 16px face.
  struct Probe
  {
    int X, Y, U, V;
    float Depth;
    std::array<unsigned char, 4> Source;
  };
  constexpr std::array<Probe, 3> probes{{
      {894, 40, 5, 6, .951248198f, {77, 81, 86, 255}},
      {904, 90, 10, 10, .952235952f, {70, 73, 77, 255}},
      {840, 112, 10, 4, .955617656f, {62, 65, 69, 255}}}};

  const auto pack = repository / "resource_packs/cubatarium_worldgen_cc0";
  const auto definition = pack / "blocks/stone.json";
  const auto texture = pack / "textures/blocks/mt_stone.png";
  const auto descriptor = LoadLegacyCubeDescriptorFile(definition.string());
  Require(descriptor && descriptor->Name == "stone" && descriptor->Id == 560 &&
              descriptor->Textures == std::vector<std::string>(6, "mt_stone"),
          "fixture uses the real stone descriptor and all six authored faces");
  int texWidth = 0, texHeight = 0, channels = 0;
  const std::unique_ptr<unsigned char, decltype(&stbi_image_free)> texels(
      stbi_load(texture.string().c_str(), &texWidth, &texHeight, &channels, 4),
      &stbi_image_free);
  Require(texels && texWidth == 16 && texHeight == 16, "decode shipped opaque stone source");
  for (const auto &probe : probes)
    Require(std::equal(probe.Source.begin(), probe.Source.end(),
                       texels.get() + (probe.V * texWidth + probe.U) * 4),
            "verify each preregistered source face texel");
  report["inputs"] = {{"dispatch", "DIRECT_RENDERER_API"}, {"scope", "right handheld stone; fallback arm pose"},
                       {"definition", definition.generic_string()}, {"texture", texture.generic_string()},
                       {"extent", {width, height}}, {"source_mesh_hash", expectedMesh}};

  const auto definitions = reportPath.parent_path() / (reportPath.stem().string() + "-definitions");
  Require(fs::create_directory(definitions) && fs::copy_file(definition, definitions / "stone.json"),
          "stage the genuine definition in fresh owned fixture storage");
  auto blocks = std::make_shared<UBlockDefinitionStorage>();
  blocks->Load(definitions.string());
  Require(blocks->GetByName("stone") && blocks->GetByName("stone")->Id == descriptor->Id,
          "actual block catalog resolves the same stone");
  auto bases = std::make_shared<UTextureBaseStorage>();
  bases->Register("mt_stone", texture.string());
  auto cubes = std::make_shared<UTextureCubeStorage>(bases);
  struct RetireAtlas
  {
    UTextureCubeStorage &Storage;
    ~RetireAtlas() { Storage.Clear(); }
  } retireAtlas{*cubes};
  cubes->SetBlockDefinitions(blocks);
  MergedCubeDesc merged;
  merged.Name = descriptor->Name;
  merged.Id = static_cast<BlockId>(descriptor->Id);
  std::copy(descriptor->Textures.begin(), descriptor->Textures.end(), merged.Stems.begin());
  cubes->BuildFromDescriptors({merged});
  const auto &atlas = cubes->GetTextures().at(merged.Id);
  Require(atlas.GetTexture() && atlas.GetName() == "stone" && atlas.GetNumTextureFrames() == 1,
          "real texture cube owns the unanimated stone atlas");

  auto shaders = std::make_shared<UShaderManager>();
  UFpViewmodelRenderer renderer(nullptr, blocks, cubes, nullptr, shaders);
  Require(renderer.Initialize() && !shaders->HasShader("fp_legacy_item"), "initialize the generic held-block renderer");
  UItemQaTarget target(width, height);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glClearDepth(1.0);

  InventoryEntryRef entry{InventoryEntryKind::Block, "stone", 1, false};
  FpViewmodelDrawParams params;
  params.Active = &entry;
  params.FramebufferW = width;
  params.FramebufferH = height;
  params.TargetFramebuffer = target.Fbo;
  Require(!params.LightLegacyWorldItem, "ordinary studio parameters default to the generic held-block material");
  constexpr std::array<const char *, 4> phases{"world_zero", "world_quarter", "world_one", "studio_after_world"};
  constexpr std::array<float, 4> gains{0.f, .25f, 1.f, .25f};
  for (size_t phase = 0; phase < phases.size(); ++phase)
  {
    target.Bind();
    FpHeldBlockAudit material;
    FpViewmodelDrawAudit observed;
    observed.HeldBlock = &material;
    params.Audit = &observed;
    params.ItemLightIntensity = gains[phase];
    params.LightLegacyWorldItem = phase < 3;
    renderer.DrawWorldOverlay(params);

    const auto &issue = material.Binder;
    const bool world = params.LightLegacyWorldItem;
    Require(material.Requested && material.Issued && !material.Overflow && !material.Unsupported &&
                !material.Left && material.Id == "stone" && material.AtlasName == "stone" &&
                material.SourceMeshHash == expectedMesh && material.MvpLocation >= 0 &&
                material.WorldRequested == world && material.WorldProgramReady == world &&
                material.RequestedIntensity == gains[phase],
            "one actual right held-stone issue with the fixed source and requested branch");
    Require(material.CatalogAtlas == atlas.GetTexture() && issue.Texture == atlas.GetTexture() &&
                issue.Linked && issue.Program == material.ExpectedProgram && material.UnlitProgram &&
                (issue.Program != material.UnlitProgram) == world && issue.SamplerLocation >= 0 &&
                issue.SamplerValue == 0 && issue.ActiveTexture == GL_TEXTURE0 && !issue.SamplerBinding &&
                issue.TextureWidth == 96 && issue.TextureHeight == 16 && issue.MinFilter == GL_NEAREST &&
                issue.MagFilter == GL_NEAREST && issue.WrapS == GL_REPEAT && issue.WrapT == GL_REPEAT &&
                !issue.FramebufferSrgb && issue.DepthTest && issue.DepthWrite && issue.DepthFunc == GL_LESS &&
                !issue.Cull && issue.Blend && issue.BlendEquationRgb == GL_FUNC_ADD &&
                issue.BlendSrcRgb == GL_SRC_ALPHA && issue.BlendDstRgb == GL_ONE_MINUS_SRC_ALPHA,
            "actual shader samples the catalog cube atlas with the prescribed draw state");
    Require(world ? issue.LightLocation >= 0 && issue.LightIntensity == gains[phase] &&
                        issue.AnimFrameLocation < 0 && issue.AnimFrameCountLocation < 0
                  : issue.LightLocation < 0 && issue.AnimFrameValue == 0 && issue.AnimFrameCountValue == 1,
            "actual bound light changes gameplay while studio ignores the same requested gain");

    Json row{{"phase", phases[phase]}, {"program", issue.Program}, {"unlit_program", material.UnlitProgram},
             {"texture", issue.Texture}, {"light_location", issue.LightLocation},
             {"uniform_intensity", issue.LightIntensity}, {"requested_intensity", material.RequestedIntensity},
             {"source_mesh_hash", material.SourceMeshHash}, {"pixels", Json::array()}};
    bool allPixelsMatch = true;
    for (const auto &probe : probes)
    {
      std::array<unsigned char, 4> rgba{};
      float depth = 1.f;
      glReadPixels(probe.X, probe.Y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
      glReadPixels(probe.X, probe.Y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
      std::array<int, 4> expected{0, 0, 0, probe.Source[3]};
      for (size_t i = 0; i < 3; ++i)
      {
        const double encoded = probe.Source[i] / 255.0;
        const double linear = encoded <= .04045 ? encoded / 12.92
                                                 : std::pow((encoded + .055) / 1.055, 2.4);
        const double lit = linear * (world ? gains[phase] : 1.f);
        expected[i] = std::lround(255.0 * (lit <= .0031308 ? lit * 12.92
            : 1.055 * std::pow(lit, 1.0 / 2.4) - .055));
      }
      row["pixels"].push_back({{"pixel", {probe.X, probe.Y}}, {"source_texel", {probe.U, probe.V}},
                               {"source_rgba", probe.Source}, {"expected", expected}, {"actual", rgba},
                               {"source_depth", probe.Depth}, {"depth", depth}});
      for (size_t i = 0; i < 3; ++i)
        allPixelsMatch &= std::abs(int(rgba[i]) - expected[i]) <= 2;
      allPixelsMatch &= rgba[3] == expected[3] && std::abs(depth - probe.Depth) <= 2e-5f;
    }
    report["rows"].push_back(std::move(row));
    Require(allPixelsMatch && glGetError() == GL_NO_ERROR,
            "same pixels match source stone RGB, alpha, and geometry depth across all light branches");
  }
}
} // namespace cutum::fp_held_block_fixture
