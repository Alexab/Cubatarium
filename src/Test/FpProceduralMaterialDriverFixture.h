#pragma once

#include "App/Platform/DesktopPlatformPaths.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Test/Native/FpArmMaterialReadback.h"
#include "Test/Native/ItemPresentationQa.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace cutum::fp_procedural_material_fixture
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
  constexpr char item[] = "wood_pickaxe";
  constexpr std::array<unsigned char, 4> metal{180, 185, 195, 255};
  constexpr std::array<int, 3> selectorRgb{185, 190, 200};
  // Independently projected rod + fallback-arm idle pose at 1280x720.
  // Fixed visible strict interior probes (barycentric margin above .32 and
  // separation above 24 pixels) were selected before reading pixels or depth.
  struct Probe { int X, Y; float Depth; };
  constexpr std::array<Probe, 3> probes{{
      {874, 202, .953145159f}, {868, 154, .953578660f}, {930, 60, .947092937f}}};
  const glm::vec3 rodOffset(.04f, -.548170851f, -.275090982f);
  const glm::vec3 rodSize(.0595f, .204174697f, .313125630f);

  const auto source = repository / "content/items/wood_pickaxe.json";
  const auto owned = reportPath.parent_path() / (reportPath.stem().string() + "-fixture");
  Require(fs::create_directory(owned) && fs::create_directory(owned / "definitions"),
          "procedural fixture requires fresh owned definition storage");
  const auto absent = owned / "absent-wood-pickaxe.gltf";
  Require(!fs::exists(absent), "the fallback model is deliberately absent in the owned fixture");
  const auto staged = owned / "definitions/wood_pickaxe.json";
  {
    std::ifstream input(source, std::ios::binary);
    auto definition = Json::parse(input);
    Require(definition.at("id") == item && !definition.at("model").get<std::string>().empty(),
            "use the real ordinary wood pickaxe definition");
    definition["model"] = absent.generic_string();
    std::ofstream output(staged, std::ios::binary);
    output << definition.dump(2) << '\n';
    output.close();
    Require(output.good(), "stage only the model path override");
  }
  report["inputs"] = {{"dispatch", "DIRECT_RENDERER_API"},
                       {"scope", "right procedural rod; fallback arm pose"},
                       {"source_definition", source.generic_string()}, {"staged_definition", staged.generic_string()},
                       {"absent_model", absent.generic_string()}, {"extent", {width, height}},
                       {"solid_texel", metal}, {"source_mesh_hash", expectedMesh}};

  IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  auto items = std::make_shared<UItemDefinitionStorage>();
  items->Load((owned / "definitions").string());
  Require(items->Get(item) && items->Get(item)->ModelPath == absent.generic_string(),
          "actual item catalog resolves the staged absent model");
  auto shaders = std::make_shared<UShaderManager>();
  UFpViewmodelRenderer renderer(items, nullptr, nullptr, nullptr, shaders);
  Require(renderer.Initialize() && !shaders->HasShader("fp_legacy_item"), "initialize the generic FP renderer");
  UItemQaTarget target(width, height);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glClearDepth(1.0);

  InventoryEntryRef entry{InventoryEntryKind::Item, item, 1, false};
  FpViewmodelDrawParams params;
  params.Active = &entry;
  params.FramebufferW = width;
  params.FramebufferH = height;
  params.TargetFramebuffer = target.Fbo;
  Require(!params.LightLegacyWorldItem, "ordinary studio parameters default to generic procedural material");
  constexpr std::array<const char *, 4> phases{"world_zero", "world_quarter", "world_one", "studio_after_world"};
  constexpr std::array<float, 4> gains{0.f, .25f, 1.f, .25f};
  // Piecewise sRGB decoding, linear intensity, then encoding of SolidTex.
  constexpr std::array<std::array<int, 4>, 4> colors{{
      {0,0,0,255}, {95,98,103,255}, {180,185,195,255}, {180,185,195,255}}};
  GLuint firstTexture = 0;
  for (size_t phase = 0; phase < phases.size(); ++phase)
  {
    target.Bind();
    FpProceduralHeldAudit material;
    FpViewmodelDrawAudit observed;
    observed.Procedural = &material;
    params.Audit = &observed;
    params.ItemLightIntensity = gains[phase];
    params.LightLegacyWorldItem = phase < 3;
    renderer.DrawWorldOverlay(params);

    const bool world = params.LightLegacyWorldItem;
    const auto &draw = material.Draw;
    const auto &issue = draw.Binder;
    Require(draw.Requested && draw.Issued && !draw.Overflow && !draw.Unsupported && !draw.Left &&
                draw.Id == item && draw.AtlasName.empty() && draw.SourceMeshHash == expectedMesh &&
                draw.MvpLocation >= 0 && draw.WorldRequested == world && draw.WorldProgramReady == world &&
                material.ModelPath == absent.generic_string() && !material.SourceRead && material.FallbackRod &&
                material.ParsedPartCount == 0 && material.PartCount == 1 && material.IssuedParts == 1 &&
                material.SelectorRgb == selectorRgb && material.TextureRole == "metal_solid" &&
                glm::length(material.PartOffset - rodOffset) <= 1e-6f &&
                glm::length(material.PartSize - rodSize) <= 1e-6f,
            "actual absent-model route issued its single unchanged procedural metal rod");
    if (phase == 0)
      firstTexture = draw.CatalogAtlas;
    Require(firstTexture && draw.CatalogAtlas == firstTexture && issue.Texture == firstTexture &&
                issue.Linked && issue.Program == draw.ExpectedProgram && draw.UnlitProgram &&
                (issue.Program != draw.UnlitProgram) == world && issue.SamplerLocation >= 0 &&
                issue.SamplerValue == 0 && issue.ActiveTexture == GL_TEXTURE0 && !issue.SamplerBinding &&
                issue.TextureWidth == 1 && issue.TextureHeight == 1 && issue.MinFilter == GL_NEAREST &&
                issue.MagFilter == GL_NEAREST && issue.WrapS == GL_REPEAT && issue.WrapT == GL_REPEAT &&
                !issue.FramebufferSrgb && issue.DepthTest && issue.DepthWrite && issue.DepthFunc == GL_LESS &&
                !issue.Cull && issue.Blend && issue.BlendEquationRgb == GL_FUNC_ADD &&
                issue.BlendSrcRgb == GL_SRC_ALPHA && issue.BlendDstRgb == GL_ONE_MINUS_SRC_ALPHA,
            "actual procedural draw binds the owned SolidTex and required GL state");
    Require(world ? issue.LightLocation >= 0 && issue.LightIntensity == gains[phase] &&
                        issue.AnimFrameLocation < 0 && issue.AnimFrameCountLocation < 0
                  : issue.LightLocation < 0 && issue.AnimFrameValue == 0 && issue.AnimFrameCountValue == 1,
            "actual bound gain follows the gameplay branch and studio retains the original material");

    std::array<unsigned char, 4> texel{};
    const auto textureRead = ReadFpArmAtlas(firstTexture, 1, 1, texel.data(), texel.size());
    Require(textureRead.Accepted() && texel == metal, "actual level-zero SolidTex matches its source RGBA");
    Json row{{"phase", phases[phase]}, {"requested_intensity", draw.RequestedIntensity},
             {"program", issue.Program}, {"unlit_program", draw.UnlitProgram}, {"texture", issue.Texture},
             {"light_location", issue.LightLocation}, {"uniform_intensity", issue.LightIntensity},
             {"actual_texel", texel}, {"fallback_rod", material.FallbackRod},
             {"part_offset", {material.PartOffset.x, material.PartOffset.y, material.PartOffset.z}},
             {"part_size", {material.PartSize.x, material.PartSize.y, material.PartSize.z}},
             {"source_mesh_hash", draw.SourceMeshHash}, {"pixels", Json::array()}};
    bool allPixelsMatch = true;
    for (const auto &probe : probes)
    {
      std::array<unsigned char, 4> rgba{};
      float depth = 1.f;
      glReadPixels(probe.X, probe.Y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
      glReadPixels(probe.X, probe.Y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
      row["pixels"].push_back({{"pixel", {probe.X, probe.Y}}, {"expected", colors[phase]},
                               {"actual", rgba}, {"source_depth", probe.Depth}, {"depth", depth}});
      for (size_t i = 0; i < 3; ++i)
        allPixelsMatch &= std::abs(int(rgba[i]) - colors[phase][i]) <= 2;
      allPixelsMatch &= rgba[3] == colors[phase][3] && std::abs(depth - probe.Depth) <= 2e-5f;
    }
    report["rows"].push_back(std::move(row));
    Require(allPixelsMatch && glGetError() == GL_NO_ERROR,
            "the same three procedural pixels match source RGBA and depth across all branches");
  }
}
} // namespace cutum::fp_procedural_material_fixture
