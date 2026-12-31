#pragma once

#if defined(SECTION_LIGHT_BINDING_DRIVER)
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Engine/CrossGpuBackend.h"
#include "Render/Engine/ShaderManager.h"
#include "Gpu/GlIncludes.h"
#include "Render/Lighting/SectionRenderLightBindings.h"
#include "Test/CrossGlesDepthReadback.h"
#include "World/Core/BlockWorld.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/RelightResultInstall.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <optional>

namespace cutum::test::cross_material_reference
{
inline void Require(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "cross_material_reference: " << message << '\n';
    std::exit(1);
  }
}

inline float AuthoredRandom(uint32_t value)
{
  value ^= value >> 16;
  value *= 0x7feb352du;
  value ^= value >> 15;
  value *= 0x846ca68bu;
  value ^= value >> 16;
  return float(value & 0x00ffffffu) / 16777216.f;
}

// An authored card, not a readback of the backend's template or framebuffer.
// The crop lies strictly inside its first triangle: V=.1, U=.25..75.
struct ReferenceCard
{
  std::array<glm::vec3, 3> triangle;
  float top_u{1};
};

inline ReferenceCard AuthoredFirstCard(BlockDecorShape shape)
{
  if (shape == BlockDecorShape::Cross)
    return {{{{-.5f, -.5f, -.5f}, {.5f, -.5f, .5f}, {.5f, .5f, .5f}}}, 1};
  if (shape == BlockDecorShape::Pad)
    return {{{{-.46f, -.48f, -.46f}, {.46f, -.48f, -.46f},
               {.46f, -.48f, .46f}}}, 1};
  // angle, lateral, width, height, lean, top width, top UV width.
  std::array<float, 7> card{};
  switch (shape)
  {
  case BlockDecorShape::Tuft: card = {0, -.17f, .56f, .58f, -.08f, .58f, .86f}; break;
  case BlockDecorShape::Cluster: card = {0, -.17f, .30f, .60f, -.07f, .18f, .24f}; break;
  case BlockDecorShape::Reed: card = {.15f, -.20f, .14f, .72f, .035f, .18f, .24f}; break;
  case BlockDecorShape::Flame: card = {0, -.06f, .56f, .95f, -.08f, .18f, .24f}; break;
  case BlockDecorShape::Mushroom: card = {0, -.14f, .38f, .78f, -.025f, .18f, .24f}; break;
  case BlockDecorShape::Torch: card = {0, 0, .70f, .96f, .045f, .18f, .24f}; break;
  default: Require(false, "every authored decor shape has a reference card");
  }
  const glm::vec2 tangent(std::cos(card[0]), std::sin(card[0]));
  const auto origin = tangent * card[1];
  const auto half = tangent * (card[2] * .5f);
  const auto top = origin + glm::vec2(std::sin(card[0]), -std::cos(card[0])) * card[4];
  const auto point = [](glm::vec2 xz, float y) { return glm::vec3(xz.x, y, xz.y); };
  return {{{point(origin - half, -.5f), point(origin + half, -.5f),
             point(top + half * card[5], -.5f + card[3])}}, .5f + card[6] * .5f};
}

inline glm::vec3 AuthoredWorldPoint(glm::vec3 point, BlockDecorShape shape,
                                    glm::ivec3 cell)
{
  const auto id = static_cast<uint32_t>(shape);
  if (id >= 1 && id <= 6)
  {
    const uint32_t seed = uint32_t(cell.x) * 0x8da6b343u ^
                          uint32_t(cell.y) * 0xd8163841u ^
                          uint32_t(cell.z) * 0xcb1ab31fu ^ id * 0x9e3779b9u;
    float width_x = .72f + AuthoredRandom(seed ^ 0x68bc21ebu) * .56f;
    float width_z = .72f + AuthoredRandom(seed ^ 0x02e5be93u) * .56f;
    float height = .78f + AuthoredRandom(seed ^ 0x967a889bu) * .44f;
    const float yaw = AuthoredRandom(seed ^ 0x3c6ef372u) * 6.28318530718f;
    const float lean_angle = AuthoredRandom(seed ^ 0x4f1bbcdcu) * 6.28318530718f;
    float lean = (AuthoredRandom(seed ^ 0x5f356495u) - .5f) * .30f;
    if (id == 2)
    {
      width_x = .84f + AuthoredRandom(seed ^ 0x68bc21ebu) * .32f;
      width_z = .84f + AuthoredRandom(seed ^ 0x02e5be93u) * .32f;
      height = .86f + AuthoredRandom(seed ^ 0x967a889bu) * .28f;
      lean *= .65f;
    }
    else if (id == 3 || id == 6)
    {
      width_x = .88f + AuthoredRandom(seed ^ 0x68bc21ebu) * .24f;
      width_z = .88f + AuthoredRandom(seed ^ 0x02e5be93u) * .24f;
      height = .86f + AuthoredRandom(seed ^ 0x967a889bu) * .30f;
      lean *= id == 3 ? .65f : .30f;
    }
    else if (id == 4)
    {
      width_x = .92f + AuthoredRandom(seed ^ 0x68bc21ebu) * .16f;
      width_z = .92f + AuthoredRandom(seed ^ 0x02e5be93u) * .16f;
      height = .86f + AuthoredRandom(seed ^ 0x967a889bu) * .28f;
      lean *= .35f;
    }
    else if (id == 5)
    {
      width_x = .92f + AuthoredRandom(seed ^ 0x68bc21ebu) * .16f;
      width_z = .92f + AuthoredRandom(seed ^ 0x02e5be93u) * .16f;
      height = 1;
      lean = 0;
    }
    const float t = std::clamp(point.y + .5f, 0.f, 1.25f);
    glm::vec2 footprint(point.x * width_x, point.z * width_z);
    if (id != 5)
    {
      const float c = std::cos(yaw), s = std::sin(yaw);
      footprint = {c * footprint.x - s * footprint.y,
                   s * footprint.x + c * footprint.y};
    }
    point = {footprint.x + std::cos(lean_angle) * lean * t,
             -.5f + t * height,
             footprint.y + std::sin(lean_angle) * lean * t};
  }
  return point + glm::vec3(cell);
}

inline glm::mat4 AuthoredProjection(BlockDecorShape shape, glm::ivec3 cell)
{
  const auto card = AuthoredFirstCard(shape);
  const auto p0 = AuthoredWorldPoint(card.triangle[0], shape, cell);
  const auto a = AuthoredWorldPoint(card.triangle[1], shape, cell) - p0;
  const auto b = AuthoredWorldPoint(card.triangle[2], shape, cell) - p0;
  const float aa = glm::dot(a, a), ab = glm::dot(a, b), bb = glm::dot(b, b);
  const float determinant = aa * bb - ab * ab;
  Require(determinant > 0, "authored reference triangle is nondegenerate");
  const auto first = (bb * a - ab * b) / determinant;
  const auto second = (aa * b - ab * a) / determinant;
  const auto u = first + card.top_u * second;
  glm::mat4 matrix(0);
  for (int axis = 0; axis < 3; ++axis)
  {
    matrix[axis][0] = 4 * u[axis];
    matrix[axis][1] = 20 * second[axis];
  }
  matrix[3][0] = -4 * glm::dot(u, p0) - 2;
  matrix[3][1] = -20 * glm::dot(second, p0) - 2;
  matrix[3][3] = 1; // Constant clip-z0: covered depth is independently .5.
  return matrix;
}

inline void Run(UBlockRegistry &registry, const UBlockDefinitionStorage *definitions,
                BlockId solid, BlockId decor, BlockId emitter, bool gles)
{
  static constexpr int width = 32;
  static constexpr std::array<uint8_t, 3> texel_rgb{192, 128, 64};
  static constexpr std::array<uint8_t, 4> background{17, 31, 47, 255};
  static constexpr const char *names[]{"Cross", "Tuft", "Cluster", "Reed", "Flame",
                                      "Pad", "Mushroom", "Torch"};
  static constexpr const char *fields[]{"direct_sky", "roofed_zero", "roofed_block13"};
  static constexpr uint8_t packed_reference[]{15, 0, 13 << 4};
  // At day=skyScale=1, night=ambient=0: sky15 gives intensity1;
  // zero gives .005; roofed (sky0) block13 gives .005+(.9-.005)*13/15=.7807.
  static constexpr std::array<uint8_t, 3> rgb_reference[]{{192,128,64}, {1,1,0}, {150,100,50}};
  const glm::ivec3 cell(4, 4, 4), root(0);
  const char *backend_name = gles ? "gles" : "desktop";
  if (gles)
  {
    const auto *version = glGetString(GL_VERSION);
    const auto *renderer = glGetString(GL_RENDERER);
    Require(version && renderer &&
                std::string(reinterpret_cast<const char *>(version)).find("OpenGL ES ") == 0,
            "portable material proof runs on an actual OpenGL ES context");
    std::cout << "cross_gles_context version=\"" << version
              << "\" renderer=\"" << renderer << "\" PASS\n";
  }
  GLint previous_viewport[4]{}, previous_depth_func{}, previous_unpack{};
  GLfloat previous_depth_range[2]{};
  GLboolean previous_depth_mask{};
  const bool previous_depth_test = glIsEnabled(GL_DEPTH_TEST);
  const bool previous_dither = glIsEnabled(GL_DITHER);
  const bool previous_blend = glIsEnabled(GL_BLEND);
  const bool previous_cull = glIsEnabled(GL_CULL_FACE);
  const bool previous_scissor = glIsEnabled(GL_SCISSOR_TEST);
  const bool previous_srgb = !gles && glIsEnabled(GL_FRAMEBUFFER_SRGB);
  glGetIntegerv(GL_VIEWPORT, previous_viewport);
  glGetIntegerv(GL_DEPTH_FUNC, &previous_depth_func);
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &previous_unpack);
  glGetFloatv(GL_DEPTH_RANGE, previous_depth_range);
  glGetBooleanv(GL_DEPTH_WRITEMASK, &previous_depth_mask);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  glDepthMask(GL_TRUE);
  if (gles)
  {
    Require(glDepthRangef != nullptr, "actual GLES profile exposes glDepthRangef");
    glDepthRangef(0, 1);
  }
  else
    glDepthRange(0, 1);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DITHER);
  if (!gles) glDisable(GL_FRAMEBUFFER_SRGB);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

  const std::string directory = std::string(CUBATARIUM_SOURCE_DIR) +
                                (gles ? "/shaders/gles/" : "/shaders/");
  UShaderProgram program;
  Require(program.CreateFromFiles(directory + "vshader_cross_instanced.glsl",
                                  directory + "fshader_greedy.glsl"),
          "actual production cross vertex and normal fragment pair links");
  GLuint texture{}, color{}, depth{}, fbo{};
  glGenTextures(1, &texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 12, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glGenTextures(1, &color);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glGenTextures(1, &depth);
  glBindTexture(GL_TEXTURE_2D, depth);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, 1, 0,
               GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
  if (gles)
  {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
  }
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
  Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
          "authored color/depth framebuffer is complete");
  glViewport(0, 0, width, 1);
  constexpr float depth_quantum = 1.f / float((1u << 24u) - 1u);
  std::optional<GlesDepthReadback<width>> gles_depth;
  if (gles)
  {
    gles_depth.emplace();
    Require(gles_depth->Initialize(depth, fbo), "GLES readback receives the actual D24 UNORM attachment");
    for (const float clear : {0.f, .5f, 1.f})
    {
      glClearBufferfv(GL_DEPTH, 0, &clear);
      std::array<float, width> values{};
      Require(gles_depth->Read(values), "GLES depth bridge reads actual depth and restores GL transfer state");
      for (int x = 0; x < width; ++x)
      {
        const bool matches = clear == .5f ? std::abs(values[x] - clear) <= depth_quantum
                                          : values[x] == clear;
        if (!matches)
          std::fprintf(stderr, "cross_gles_clear_mismatch x=%d expected=%.9g actual=%.9g quantum=%.9g\n",
                       x, double(clear), double(values[x]), double(depth_quantum));
        Require(matches, "actual GLES cleared-depth endpoints and midpoint round-trip");
      }
    }
    std::cout << "cross_gles_depth_readback bits=24 normalized=1 clear0=1 clear_half=1 clear1=1 state_restored=1 PASS\n";
  }
  program.Use();
  program.SetInt("texture0", 0);
  program.SetInt("uSectionLightAtlas", 7);
  program.SetInt("uSectionLightBindings", 8);
  program.SetBool("uUseSectionLight", true);
  program.SetBool("uOverrideSectionLightHandle", true);
  program.SetBool("uUseSurfaceSectionLight", false);
  program.SetBool("uUseSurfaceSectionLightDrawTable", false);
  program.SetInt("uGreedyShaderMode", 0);
  program.SetInt("uAnimFrameCount", 1);
  program.SetFloat("uEnvDayFactor", 1);
  program.SetFloat("uEnvSkyLightScale", 1);
  for (const char *uniform : {"uEnvNightFactor", "uEnvMinAmbient", "uEnvLightDebugMode",
                              "uFogEnabled", "uAirFogEnabled", "uUnderwaterFogEnabled",
                              "uEnvWetness", "uEnvPrecipIntensity", "uTextureVariation"})
    program.SetFloat(uniform, 0);
  program.SetFloat("uFluidAlpha", 1);

  for (int scenario = 0; scenario < 3; ++scenario)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock(cell, decor);
    if (scenario)
      for (int x = -16; x < 32; ++x)
        for (int z = -16; z < 32; ++z)
          world.SetBlock({x, 15, z}, solid);
    if (scenario == 2)
    {
      Require(registry.GetDefinitionsCatalogSnapshot()->ById.at(emitter).Lighting.Emission == 14,
              "authored adjacent source has emission14 before solving");
      world.SetBlock(cell + glm::ivec3(1, 0, 0), emitter);
    }
    RelightJobSpec spec;
    spec.min_world_y = 0;
    spec.max_world_y = 31;
    const auto result = UChunkRelightSnapshot::CaptureSections(world, spec, {root}).Compute(registry);
    Require(result.inputs_complete && result.chunks.size() == 1 &&
                InstallComputedLight(world, result.chunks[0], true, true) &&
                world.RecordLightCalculation(result, registry.GetDefinitionsCatalogSnapshot()) == 1,
            "real fixture field is computed, installed and certified");
    const auto field = world.CaptureRenderLightSnapshot(root);
    Require(field && field->Volume() &&
                field->Volume()->cells[SectionLightVolume::Index(4, 4, 4)] == packed_reference[scenario],
            "canonical field matches the independent sky/block oracle before drawing");
    SectionRenderLightBindings owner;
    Require(owner.BeginWorld(103, field->GeometryInputs().world_geometry_identity,
                              1, SectionLightVolume::CellCount, 1),
            "real fixture owner has exactly one page and binding");
    const auto binding = owner.Prepare(103, field->GeometryInputs(), *field);
    Require(binding && owner.IsResident(binding), "actual canonical field obtains a resident lease");
    const auto words = owner.PrepareDraw(binding);
    Require(words.has_value(), "actual resident field prepares its shader handle");
    const auto incarnation = owner.ShaderIncarnation();
    glUniform2uiv(program.GetUniformLocation("uSectionLightTableIncarnation"), 1, incarnation.data());
    glUniform4uiv(program.GetUniformLocation("uSectionLightHandle"), 1, words->data());
    UCrossGpuBackend backend;
    CrossGpuPassCache pass;
    std::vector<CrossInstanceBatch> batches;
    for (int shape = 0; shape < 8; ++shape)
    {
      CrossInstanceBatch batch;
      batch.blockId = decor;
      batch.shape = static_cast<BlockDecorShape>(shape);
      CrossInstanceGpu instance;
      instance.center = glm::vec3(cell) + glm::vec3(-100, 0, 0);
      instance.skyLight = scenario == 0 ? 0 : 1;
      instance.blockLight = scenario == 1 ? 1 : 0; // Deliberately opposing baked light.
      instance.renderLightHandle = *words;
      AppendCrossInstance(batch, instance, binding);
      instance.center = glm::vec3(cell);
      AppendCrossInstance(batch, instance, binding);
      batches.push_back(std::move(batch));
    }
    Require(backend.RefreshPass(pass, batches, 1, 1, 1, 1) && pass.batches.size() == 8,
            "actual backend publishes all eight decor templates and instance leases");
    const auto upload_field = [&](bool wrong)
    {
      Require(owner.Bind(7, 8), "actual field and table bind before mutation or restore");
      glActiveTexture(GL_TEXTURE7);
      GLint name{};
      glGetIntegerv(GL_TEXTURE_BINDING_3D, &name);
      Require(name != 0, "wrong-field control targets the fixture's actual bound atlas");
      std::array<uint8_t, SectionLightVolume::CellCount> corrupt{};
      if (scenario == 1) corrupt.fill(15);
      const auto *data = wrong ? corrupt.data() : field->Volume()->cells.data();
      glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, SectionLightVolume::Width,
                       SectionLightVolume::Width, SectionLightVolume::Width,
                       GL_RED_INTEGER, GL_UNSIGNED_BYTE, data);
      Require(glGetError() == GL_NO_ERROR, "exact one-page mutation or restoration succeeds");
    };
    for (int shape = 0; shape < 8; ++shape)
    {
      const bool mixed = shape == 0 || shape == 5;
      program.SetInt("uDecorShape", shape);
      program.SetMat4("mvp_matrix", AuthoredProjection(static_cast<BlockDecorShape>(shape), cell));
      const auto compare = [&](int pattern, bool wrong_alpha, bool diagnostic, bool wrong_depth = false)
      {
        std::array<uint8_t, 12 * 2 * 4> texels{};
        for (int row = 0; row < 2; ++row)
          for (int column = 0; column < 12; ++column)
          {
            const size_t offset = size_t(row * 12 + column) * 4;
            std::copy(texel_rgb.begin(), texel_rgb.end(), texels.begin() + offset);
            texels[offset + 3] = pattern == 0 ? 0 : pattern == 1 ? 255 : (column % 2) * 255;
          }
        Require(owner.Bind(7, 8), "actual field and table bind for normal material draw");
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 12, 2, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
        program.SetInt("uAlphaCutout", wrong_alpha ? 0 : 1);
        const float clear[]{background[0] / 255.f, background[1] / 255.f,
                            background[2] / 255.f, background[3] / 255.f};
        const float clear_depth = 1;
        glClearBufferfv(GL_COLOR, 0, clear);
        glClearBufferfv(GL_DEPTH, 0, &clear_depth);
        Require(backend.DrawRange(pass.batches[shape], 1, 1),
                "actual production DrawRange submits the nonzero instance base");
        if (wrong_depth)
        {
          const float changed_depth = .25f;
          glClearBufferfv(GL_DEPTH, 0, &changed_depth);
        }
        std::array<uint8_t, width * 4> pixels{};
        std::array<float, width> depths{};
        glReadPixels(0, 0, width, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        if (gles_depth)
          Require(gles_depth->Read(depths), "GLES material draw has a measured depth row and restored GL state");
        else
          glReadPixels(0, 0, width, 1, GL_DEPTH_COMPONENT, GL_FLOAT, depths.data());
        size_t mismatches = 0;
        for (int x = 0; x < width; ++x)
        {
          const bool covered = pattern == 1 || (pattern == 2 && x >= width / 2);
          const auto &rgb = rgb_reference[scenario];
          const auto expected = covered ? std::array<uint8_t, 4>{rgb[0], rgb[1], rgb[2], 255}
                                        : background;
          const std::array<uint8_t, 4> actual{pixels[x * 4], pixels[x * 4 + 1],
                                             pixels[x * 4 + 2], pixels[x * 4 + 3]};
          const bool depth_matches = covered ? std::abs(depths[x] - .5f) <= depth_quantum
                                              : depths[x] == 1;
          if (wrong_depth)
            Require(actual == expected && std::abs(depths[x] - .25f) <= depth_quantum,
                    "depth transport control changes actual depth alone and preserves source RGBA");
          const bool mismatch = actual != expected || !depth_matches;
          if (mismatch && diagnostic && mismatches < 4)
            std::fprintf(stderr, "cross_material_mismatch backend=%s shape=%s field=%s pattern=%d x=%d "
                         "expected_rgba=%d,%d,%d,%d actual_rgba=%d,%d,%d,%d expected_depth=%.9g actual_depth=%.9g\n",
                         backend_name, names[shape], fields[scenario], pattern, x,
                         expected[0], expected[1], expected[2], expected[3],
                         actual[0], actual[1], actual[2], actual[3], covered ? .5 : 1., double(depths[x]));
          mismatches += mismatch;
        }
        Require(glGetError() == GL_NO_ERROR, "normal material draw/readback has no GL errors");
        return mismatches;
      };
      Require(compare(0, false, true) == 0 && compare(1, false, true) == 0,
              "authored constant alpha0/255, normal RGB and depth pass");
      if (mixed)
        Require(compare(2, false, true) == 0, "authored mixed mask retains clear holes and covered pixels");
      upload_field(true);
      Require(compare(1, false, false) == width, "unchanged reference detects wrong actual GPU field at every pixel");
      upload_field(false);
      Require(compare(1, false, true) == 0, "exact certified field restoration restores the original RGB and depth");
      const int alpha_pattern = mixed ? 2 : 0;
      Require(compare(alpha_pattern, true, false) == (mixed ? width / 2 : width),
              "unchanged alpha/depth reference detects the wrong material policy");
      Require(compare(alpha_pattern, false, true) == 0, "original alpha policy restores the exact original reference");
      if (gles && scenario == 0 && shape == 0)
      {
        Require(compare(1, false, false, true) == width && compare(1, false, true) == 0,
                "GLES wrong actual depth rejects unchanged source reference and real drawing restores it");
        std::cout << "cross_gles_depth_control rgba_unchanged=32 wrong_depth_mismatches=32 exact_restore=1 PASS\n";
      }
      std::cout << "cross_material_reference backend=" << backend_name
                << " shape=" << names[shape] << " field=" << fields[scenario]
                << " sky=" << int(packed_reference[scenario] & 15)
                << " block=" << int(packed_reference[scenario] >> 4)
                << " rgb=" << int(rgb_reference[scenario][0]) << ',' << int(rgb_reference[scenario][1])
                << ',' << int(rgb_reference[scenario][2]) << " first_instance=1 positive_pixels="
                << (mixed ? 160 : 128) << " mixed=" << mixed
                << " wrong_field_mismatches=32 wrong_alpha_mismatches=" << (mixed ? 16 : 32)
                << " exact_restores=2 PASS\n";
    }
    backend.DestroyAll(pass);
  }
  program.Unuse();
  gles_depth.reset();
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &depth);
  glDeleteTextures(1, &color);
  glDeleteTextures(1, &texture);
  glDepthFunc(previous_depth_func);
  glDepthMask(previous_depth_mask);
  if (gles) glDepthRangef(previous_depth_range[0], previous_depth_range[1]);
  else glDepthRange(previous_depth_range[0], previous_depth_range[1]);
  if (!previous_depth_test) glDisable(GL_DEPTH_TEST);
  if (previous_dither) glEnable(GL_DITHER);
  if (previous_blend) glEnable(GL_BLEND);
  if (previous_cull) glEnable(GL_CULL_FACE);
  if (previous_scissor) glEnable(GL_SCISSOR_TEST);
  if (previous_srgb) glEnable(GL_FRAMEBUFFER_SRGB);
  glPixelStorei(GL_UNPACK_ALIGNMENT, previous_unpack);
  glViewport(previous_viewport[0], previous_viewport[1], previous_viewport[2], previous_viewport[3]);
  Require(glGetError() == GL_NO_ERROR, "fixture releases its actual GL resources");
}
} // namespace cutum::test::cross_material_reference
#endif
