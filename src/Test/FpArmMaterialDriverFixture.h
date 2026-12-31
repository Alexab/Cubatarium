#pragma once

#include "App/Platform/DesktopPlatformPaths.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Render/Engine/ShaderManager.h"
#include "Test/Native/FpArmMaterialReadback.h"
#include "Test/Native/FpToolDepthReadback.h"
#include "Test/Native/ItemPresentationQa.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace cutum::fp_arm_material_fixture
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
  constexpr int width = 1280, height = 720, atlasSize = 256;
  constexpr char skinKey[] = "human/appearance_male_chestnut";
  const std::array<unsigned char, 4> albedo{192, 128, 64, 255};
  const auto human = repository / "models/creatures/human";
  const auto owned = reportPath.parent_path() / (reportPath.stem().string() + "-fixture");
  const auto texture = owned / "creatures/human/textures/appearance_male_chestnut.png";
  Require(fs::create_directory(owned), "FP arm fixture requires new asset storage");
  fs::create_directories(texture.parent_path());
  {
    std::vector<std::array<unsigned char, 4>> pixels(atlasSize * atlasSize, albedo);
    Require(stbi_write_png(texture.string().c_str(), atlasSize, atlasSize, 4,
                           pixels.data(), atlasSize * 4) == 1,
            "write isolated uniform arm atlas");
  }
  report["inputs"] = {{"geometry", (human / "appearance/male_short.geo.json").generic_string()},
                       {"staged_constant_atlas", texture.generic_string()}, {"rgba", albedo},
                       {"extent", {width, height}}, {"dispatch", "DIRECT_RENDERER_API"}};

  IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  UCreatureDefinitionStorage species;
  Require(species.LoadFile((human / "creature.json").string()), "load authored human definition");
  USkinDefinitionStorage skins;
  const auto appearance = std::make_shared<ResolvedCreatureAppearance>(
      ResolveCreatureAppearance(species, skins, "human", "", HumanAppearance{}));
  auto textures = std::make_shared<UCreatureTextureStorage>();
  Require(textures->LoadFromCreatureAndSkinRoots((owned / "creatures").string(), "") &&
              textures->GetTexture(skinKey) != 0, "upload the fixture atlas through the creature catalog");
  auto shaders = std::make_shared<UShaderManager>();
  UFpViewmodelRenderer renderer(nullptr, nullptr, nullptr, textures, shaders);
  Require(renderer.Initialize() && !shaders->HasShader("fp_legacy_item"),
          "fresh FP renderer has neither a world arm shader nor a prior draw");
  UItemQaTarget target(width, height);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glClearDepth(1.0);

  struct RightArmDepth
  {
    unsigned Fbo{0};
    int Width{0}, Height{0};
    std::vector<float> Pixels;
    bool Read{false};
  } depth{target.Fbo, width, height, std::vector<float>(width * height)};
  std::array<std::array<int, 2>, 3> probes{};
  size_t probeCount = 0;
  const auto selectProbes = [&] {
    // The direct driver isolates the right arm on an empty target. Select
    // interior support from depth once, before reading any colors. The
    // separate native oracle reconstructs support from authored geometry.
    for (int y = 3; y < height - 3 && probeCount < probes.size(); y += 2)
      for (int x = width / 2 + 3; x < width - 3 && probeCount < probes.size(); x += 2)
      {
        bool interior = true;
        for (int dy = -2; dy <= 2; ++dy)
          for (int dx = -2; dx <= 2; ++dx)
            interior &= depth.Pixels[(y + dy) * width + x + dx] < 1.f;
        for (size_t i = 0; i < probeCount; ++i)
        {
          const auto dx = probes[i][0] - x, dy = probes[i][1] - y;
          interior &= dx * dx + dy * dy >= 24 * 24;
        }
        if (interior)
          probes[probeCount++] = {x, y};
      }
    Require(probeCount == probes.size(), "three fixed interior right-arm probes exist");
  };

  FpViewmodelDrawParams params;
  params.TargetFramebuffer = target.Fbo;
  params.FramebufferW = width;
  params.FramebufferH = height;
  params.SpeciesId = "human";
  params.Definition = species.Get("human");
  params.Appearance = appearance;
  Require(!params.LightWorldArms, "ordinary studio parameters default to the original arm material");
  const std::array<const char *, 4> phases{"world_zero", "world_quarter", "world_one", "studio_after_world"};
  const std::array<float, 4> gains{0.f, .25f, 1.f, .25f};
  const std::array<std::array<int, 4>, 4> expected{{
      {0, 0, 0, 255}, {102, 66, 30, 255}, {192, 128, 64, 255}, {192, 128, 64, 255}}};
  for (size_t phase = 0; phase < phases.size(); ++phase)
  {
    target.Bind();
    depth.Read = false;
    FpArmMaterialAudit material;
    FpToolOcclusionAudit occlusion;
    occlusion.ArmMaterial = &material;
    occlusion.DepthOwner = &depth;
    occlusion.RecordDepth = [](void *owner, FpToolDepthStage stage) {
      if (stage != FpToolDepthStage::RightArm)
        return;
      auto &read = *static_cast<RightArmDepth *>(owner);
      const auto receipt = ReadFpToolDepth(read.Fbo, 0, 0, read.Width, read.Height,
                                          read.Pixels.data());
      Require(receipt.Accepted() && receipt.Prior.Clear() && !read.Read,
              "actual ordered right-arm depth readback");
      read.Read = true;
    };
    FpViewmodelDrawAudit observed;
    observed.ToolOcclusion = &occlusion;
    params.Audit = &observed;
    params.LightWorldArms = phase < 3;
    params.ItemLightIntensity = gains[phase];
    renderer.DrawWorldOverlay(params);
    Require(depth.Read && material.IssueCount == 3 && !material.Overflow && !material.Unsupported &&
                occlusion.Arms.size() == 6 && occlusion.HasArmSource &&
                occlusion.Backend == "bone_skeleton" && occlusion.Appearance == "male/short/chestnut" &&
                material.SkinKey == skinKey && material.SkinTexture == textures->GetTexture(skinKey),
            "actual selected authored right/left arm draws and atlas");
    if (phase == 0)
      selectProbes();
    Require(material.WorldRequested == params.LightWorldArms &&
                material.WorldProgramReady == params.LightWorldArms &&
                material.ExpectedProgram && material.UnlitProgram &&
                (material.ExpectedProgram != material.UnlitProgram) == params.LightWorldArms,
            "gameplay uses the dedicated field program; studio uses the previous program");
    Json row{{"phase", phases[phase]}, {"world_requested", material.WorldRequested},
             {"requested_intensity", material.RequestedIntensity}, {"program", material.ExpectedProgram},
             {"unlit_program", material.UnlitProgram}, {"skin_key", material.SkinKey},
             {"actual_arm_issues", Json::array()}, {"pixels", Json::array()}};
    for (const auto &arm : occlusion.Arms)
    {
      const GLint light = glGetUniformLocation(arm.Program, "uLightIntensity");
      float value = 0.f;
      if (light >= 0)
        glGetUniformfv(arm.Program, light, &value);
      Require(arm.Program == material.ExpectedProgram && arm.Texture == material.SkinTexture &&
                  arm.Indices == 36 && arm.MvpLocation >= 0 &&
                  (light >= 0) == params.LightWorldArms &&
                  (!params.LightWorldArms || std::abs(value - gains[phase]) < 1e-6f),
              "both arms issue matching geometry under the actual selected program and uniform");
      row["actual_arm_issues"].push_back({{"left", arm.Left}, {"bone", arm.Bone},
                                         {"cube", arm.Cube}, {"mesh_hash", arm.MeshHash},
                                         {"program", arm.Program}, {"texture", arm.Texture},
                                         {"light_location", light}, {"uniform_intensity", value}});
    }
    for (const auto &issue : material.Issues)
    {
      Require(issue.Linked && issue.SamplerValue == 0 && issue.ActiveTexture == GL_TEXTURE0 &&
                  issue.SamplerBinding == 0 && issue.TextureWidth == atlasSize &&
                  issue.TextureHeight == atlasSize && issue.MinFilter == GL_NEAREST &&
                  issue.MagFilter == GL_NEAREST && !issue.FramebufferSrgb &&
                  (issue.LightLocation >= 0) == params.LightWorldArms &&
                  (params.LightWorldArms ? issue.AnimFrameLocation < 0 && issue.AnimFrameCountLocation < 0
                                         : issue.AnimFrameValue == 0 && issue.AnimFrameCountValue == 1),
              "actual right-arm draw joins the unanimated nearest atlas and chosen fragment branch");
    }
    bool allPixelsMatch = true;
    for (const auto &[x, y] : probes)
    {
      std::array<unsigned char, 4> rgba{};
      float finalDepth = 1.f;
      glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
      glReadPixels(x, y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &finalDepth);
      const float rightDepth = depth.Pixels[y * width + x];
      row["pixels"].push_back({{"pixel", {x, y}}, {"actual", rgba}, {"expected", expected[phase]},
                               {"right_depth", rightDepth}, {"final_depth", finalDepth}});
      bool channels_match = rgba[3] == expected[phase][3];
      for (size_t channel = 0; channel < 3; ++channel)
        channels_match &= std::abs(int(rgba[channel]) - expected[phase][channel]) <= 2;
      allPixelsMatch &= channels_match && rightDepth < 1.f &&
          std::abs(rightDepth - finalDepth) <= 1e-6f;
    }
    report["rows"].push_back(std::move(row));
    Require(allPixelsMatch,
            "right-arm pixels match the authored test texel and actual selected light branch");
    Require(glGetError() == GL_NO_ERROR, "arm-material driver observed no GL errors");
  }

  const auto initial = SnapshotFpArmTransferState();
  struct TransferRestore
  {
    const FpArmTransferState &Initial;
    GLuint Pbo{0};
    ~TransferRestore()
    {
      glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(Initial.Transfer.PixelPackBuffer));
      glDeleteBuffers(1, &Pbo);
      for (size_t i = 0; i < FpDepthPackFields.size(); ++i)
        glPixelStorei(FpDepthPackFields[i], Initial.Transfer.Pack[i]);
      glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(Initial.Transfer.ReadFramebuffer));
      glReadBuffer(static_cast<GLenum>(Initial.ReadBuffer));
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(Initial.Unit0Texture));
      glActiveTexture(static_cast<GLenum>(Initial.ActiveTexture));
    }
  } transferRestore{initial};
  std::array<unsigned char, 32> sentinel{};
  sentinel.fill(0xa7);
  glGenBuffers(1, &transferRestore.Pbo);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, transferRestore.Pbo);
  glBufferData(GL_PIXEL_PACK_BUFFER, sentinel.size(), sentinel.data(), GL_STATIC_READ);
  const std::array<GLint, 5> pack{8, width + 8, 3, 2, GL_TRUE};
  for (size_t i = 0; i < pack.size(); ++i)
    glPixelStorei(FpDepthPackFields[i], pack[i]);
  glReadBuffer(GL_NONE);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, target.Texture);
  glActiveTexture(GL_TEXTURE3);
  const auto poisoned = SnapshotFpArmTransferState();
  Require(poisoned.Transfer.PixelPackBuffer == static_cast<GLint>(transferRestore.Pbo) &&
              poisoned.Transfer.Pack == pack && poisoned.ReadBuffer == GL_NONE &&
              poisoned.ActiveTexture == GL_TEXTURE3 && poisoned.Unit0Texture == GLint(target.Texture) &&
              target.Texture != textures->GetTexture(skinKey) && glGetError() == GL_NO_ERROR,
          "seed exact non-default PBO, pack, read-buffer and texture state");
  const auto restored = [&](const FpArmTransferReceipt &receipt) {
    return receipt.StateRestored() && receipt.Before == poisoned && receipt.After == poisoned &&
           SnapshotFpArmTransferState() == poisoned;
  };

  static_assert(sizeof(float) == 4);
  auto *bytes = reinterpret_cast<unsigned char *>(depth.Pixels.data());
  const size_t capacity = depth.Pixels.size() * sizeof(float);
  const auto color = ReadFpArmRgba(target.Fbo, width, height, bytes, capacity);
  report["transfer"]["frame_rgba"] = FpArmTransferJson(color);
  Require(color.Accepted() && restored(color), "actual frame RGBA transfer restores the poisoned state");
  for (const auto &[x, y] : probes)
    Require(std::equal(albedo.begin(), albedo.end(), bytes + (y * width + x) * 4),
            "restored color transfer joins the preceding studio arm texel");

  constexpr size_t atlasBytes = atlasSize * atlasSize * 4;
  const GLuint atlasTexture = textures->GetTexture(skinKey);
  const auto atlas = ReadFpArmAtlas(atlasTexture, atlasSize, atlasSize, bytes, capacity);
  report["transfer"]["atlas_rgba"] = FpArmTransferJson(atlas);
  Require(atlas.Accepted() && restored(atlas), "actual level-zero atlas transfer restores the poisoned state");
  for (size_t i = 0; i < atlasBytes; i += albedo.size())
    Require(std::equal(albedo.begin(), albedo.end(), bytes + i), "actual level-zero atlas bytes match their source");

  std::memset(bytes, 0x5c, atlasBytes);
  const auto extent = ReadFpArmAtlas(atlasTexture, atlasSize - 1, atlasSize, bytes, capacity);
  report["transfer"]["wrong_atlas_extent"] = FpArmTransferJson(extent);
  Require(extent.SetupAttempted && !extent.TextureExtentMatches && !extent.ReadAttempted &&
              !extent.Accepted() && restored(extent), "wrong actual atlas extent refuses any read and restores state");
  const auto shortBuffer = ReadFpArmRgba(target.Fbo, width, height, bytes, 3);
  report["transfer"]["short_frame_buffer"] = FpArmTransferJson(shortBuffer);
  Require(!shortBuffer.SetupAttempted && !shortBuffer.ReadAttempted && !shortBuffer.Accepted() &&
              SnapshotFpArmTransferState() == poisoned &&
              std::all_of(bytes, bytes + atlasBytes, [](unsigned char value) { return value == 0x5c; }),
          "refused transfers leave destination guards and GL state untouched");
  std::array<unsigned char, 32> retainedSentinel{};
  glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, retainedSentinel.size(), retainedSentinel.data());
  Require(retainedSentinel == sentinel && glGetError() == GL_NO_ERROR,
          "client transfers leave the existing pixel-pack buffer untouched");
  report["transfer"]["destination_guards_unchanged"] = true;
  report["transfer"]["pbo_sentinel_unchanged"] = true;
}
} // namespace cutum::fp_arm_material_fixture
