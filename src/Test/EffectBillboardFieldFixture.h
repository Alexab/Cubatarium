#pragma once

#include "App/Platform/DesktopPlatformPaths.h"
#include "Render/Items/EffectBillboardFieldAudit.h"
#include "Test/LegacyLooseQueueFixture.h"
#include "Test/Native/ItemFieldConsumerQa.h"
#include <array>
#include <cmath>
#include <vector>

namespace cutum::effect_billboard_field_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;
using legacy_loose_queue_fixture::Require;
constexpr int Width = 256;
constexpr std::array<int, 4> Albedo{192, 128, 64, 255};
constexpr std::array<int, 4> GlowColor{96, 96, 64, 255};
constexpr std::array<std::array<int, 2>, 3> Probes{{{159, 77}, {189, 128}, {87, 179}}};

inline double ReferenceGain(glm::vec2 pair, const UWorld &world)
{
  const auto clamp = [](double v, double lo = 0., double hi = 1.) { return std::clamp(v, lo, hi); };
  const auto &env = world.GetEnvironmentState();
  double scale = env.WeatherSkyAttenuation;
  if (env.PrecipitationIntensity > .05)
    scale *= 1 - clamp(env.PrecipitationIntensity) * .12;
  const double day = clamp(env.DayNightFactor * clamp(scale, .82, 1.));
  const double night = clamp(env.MoonNightFactor * (1 - day));
  const double ambient = world.GetLightingSettings().MinAmbient;
  const double dayAmbient = ambient * (.42 + .38 * day);
  const double nightAmbient = ambient * (.18 + .32 * night);
  const double skyAmbient = nightAmbient + (dayAmbient - nightAmbient) * day;
  const double sky = skyAmbient + (1 - skyAmbient) * clamp(pair.x * (day + .18 * (1 - day)));
  const double floor = clamp(ambient * .04, .005, .1);
  const double block = floor + (.9 + (.35 - .9) * day - floor) * pair.y;
  return clamp(std::max(sky, block));
}

inline Json CheckPixels(const std::array<int, 4> &expected)
{
  auto rows = Json::array();
  bool passed = true;
  for (const auto &point : Probes)
  {
    std::array<unsigned char, 4> pixel{};
    glReadPixels(point[0], point[1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
    bool match = pixel[3] == expected[3];
    for (int c = 0; c < 3; ++c)
      match &= std::abs(int(pixel[c]) - expected[c]) <= 2;
    rows.push_back({{"pixel_gl", point}, {"actual_rgba", pixel}, {"expected_rgba", expected}, {"match", match}});
    passed &= match;
  }
  return {{"passed", passed}, {"probes", std::move(rows)}};
}

inline void Run(const fs::path &root, const fs::path &reportPath, Json &report)
{
  (void)root;
  auto &result = report["effect_billboard"];
  result = {{"status", "FAIL"}, {"rows", Json::array()},
      {"scope", "Ordinary production glow/effect billboard draw: explicit unlit material, preceded and followed by the same linked world lit program. No natural effect admission, UI preview, fog, backend or whole S5.04 acceptance."},
      {"authored_albedo", Albedo}, {"authored_tint", {.5f, .75f, 1.f, 1.f}},
      {"expected_unlit_rgba", GlowColor}, {"probe_margin_min", .12}, {"probe_separation_min", 24}, {"rgb_tolerance", 2}};
  IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  UWorld world(MakePhysicsTestTextureStorage(), nullptr);
  const auto &environment = world.GetEnvironmentState();
  result["environment"] = {{"day_night_factor", environment.DayNightFactor},
      {"moon_night_factor", environment.MoonNightFactor},
      {"weather_sky_attenuation", environment.WeatherSkyAttenuation},
      {"precipitation_intensity", environment.PrecipitationIntensity},
      {"min_ambient", world.GetLightingSettings().MinAmbient}};
  UShaderManager shaders;
  UCreatureDrawPass pass;
  struct Cleanup
  {
    UCreatureDrawPass &Pass;
    ~Cleanup() { Pass.DestroyBuffers(); }
  } cleanup{pass};
  Require(pass.InitBuffers(shaders), "effect fixture links the production draw pass");
  const auto shader = shaders.GetShader("creature");
  Require(shader && shader->IsValid(), "effect uses the ordinary world fragment program");
  ItemFieldConsumerQaProbe::ConfigureCreatureWorldLighting(pass, world);
  pass.SetActiveFog(0.f);
  shader->Use();
  shader->SetFloat("uFogEnabled", 0.f);
  shader->Unuse();
  UItemQaTarget target(Width, Width);
  glDisable(GL_DITHER);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  GLuint texture{};
  glGenTextures(1, &texture);
  UGlTextureOwner textureOwner(texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  const std::array<unsigned char, 4> texel{192, 128, 64, 255};
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  const auto mvp = glm::scale(glm::mat4(1.f), glm::vec3(1.6f));
  // The authored quad maps to [25.6,230.4]^2. These centers have
  // triangle barycentric margins > .19 and pairwise distances > 24px.
  for (const auto &point : Probes)
  {
    const double u = (point[0] + .5 - 25.6) / 204.8;
    const double v = (point[1] + .5 - 25.6) / 204.8;
    const double margin = u >= v ? std::min({1-u, u-v, v}) : std::min({1-v, v-u, u});
    Require(margin >= .12, "effect probes come from strict authored quad geometry");
  }
  const auto clear = [&]
  {
    target.Bind();
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  };
  std::vector<unsigned char> initialFrame;
  const std::array<glm::vec2, 4> pairs{{{0, 0}, {0, 1}, {1, 0}, {0, 0}}};
  bool passed = true, wrongLitRejected = false;
  for (size_t index = 0; index < pairs.size(); ++index)
  {
    const auto pair = pairs[index];
    const double gain = ReferenceGain(pair, world);
    std::array<int, 4> litColor = Albedo;
    for (int c = 0; c < 3; ++c)
      litColor[c] = int(std::lround(Albedo[c] * gain));
    pass.SetActiveLight(pair);
    clear();
    pass.DrawTexturedPart(mvp, texture);
    auto litBefore = CheckPixels(litColor);
    const auto litBeforeImage = reportPath.parent_path() / (reportPath.stem().string() + "-lit-before-" + std::to_string(index) + ".png");
    Require(!fs::exists(litBeforeImage) && SaveItemQaTexture(target.Texture, litBeforeImage, Width, Width), "preceding lit image is fresh");
    clear();
    glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ZERO);
    EffectBillboardFieldAudit audit;
    const auto before = pass.GetStats().CreatureDrawCalls;
    {
      UEffectBillboardFieldAuditScope scope(&audit);
      pass.DrawBillboard(mvp, texture, {.5f, .75f, 1.f, 1.f});
    }
    auto glow = CheckPixels(GlowColor);
    float restored = -1.f;
    glGetUniformfv(shader->GetProgramID(), shader->GetUniformLocation("uCreatureLitEnabled"), &restored);
    const bool issue = pass.GetStats().CreatureDrawCalls == before + 1 && audit.Issues == 1 &&
        audit.UniformsPresent && audit.Program == shader->GetProgramID() && audit.Texture == texture &&
        audit.ActiveUnit == 0 && audit.SamplerUnit == 0 && !audit.FramebufferSrgb &&
        audit.LitEnabled == 0.f && audit.Light == pair && audit.Tint == glm::vec4(.5f, .75f, 1.f, 1.f) &&
        audit.Mvp == mvp && restored == 1.f && !glIsEnabled(GL_BLEND);
    std::vector<unsigned char> pixels(size_t(Width) * Width * 4);
    glReadPixels(0, 0, Width, Width, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    bool exactRestore = true;
    if (index == 0)
      initialFrame = pixels;
    else if (index == pairs.size() - 1)
      exactRestore = pixels == initialFrame;
    const auto image = reportPath.parent_path() / (reportPath.stem().string() + "-effect-" + std::to_string(index) + ".png");
    Require(!fs::exists(image) && SaveItemQaTexture(target.Texture, image, Width, Width), "effect output is fresh normal framebuffer data");
    clear();
    pass.DrawTexturedPart(mvp, texture);
    auto litAfter = CheckPixels(litColor);
    const auto litAfterImage = reportPath.parent_path() / (reportPath.stem().string() + "-lit-after-" + std::to_string(index) + ".png");
    Require(!fs::exists(litAfterImage) && SaveItemQaTexture(target.Texture, litAfterImage, Width, Width), "following lit image is fresh");
    const bool phase = issue && glow.at("passed").get<bool>() && litBefore.at("passed").get<bool>() &&
        litAfter.at("passed").get<bool>() && exactRestore && glGetError() == GL_NO_ERROR;
    if (index == 0)
      wrongLitRejected = std::abs(GlowColor[0] - int(std::lround(GlowColor[0] * gain))) > 2;
    result["rows"].push_back({{"phase", index}, {"preceding_world_pair", {pair.x, pair.y}},
        {"independent_lit_gain", gain}, {"lit_before", litBefore}, {"glow", glow}, {"lit_after", litAfter},
        {"image", image.generic_string()}, {"actual_program", audit.Program}, {"actual_texture", audit.Texture},
        {"lit_before_image", litBeforeImage.generic_string()}, {"lit_after_image", litAfterImage.generic_string()},
        {"actual_environment", {{"min_ambient", audit.MinAmbient}, {"day_factor", audit.DayFactor},
                                 {"night_factor", audit.NightFactor}, {"sky_scale", audit.SkyScale}}},
        {"actual_effect_lit_enabled", audit.LitEnabled}, {"restored_world_lit_enabled", restored},
        {"actual_effect_pair", {audit.Light.x, audit.Light.y}}, {"issue_count", audit.Issues},
        {"draw_and_uniforms_match", issue},
        {"full_frame_exact_restore", exactRestore}, {"passed", phase}});
    passed &= phase;
  }
  result["wrong_world_lighting_control_rejected"] = wrongLitRejected;
  result["full_frame_restore_bytes"] = initialFrame.size();
  Require(passed && wrongLitRejected, "normal glow ignores preceding world light and restores the actual world shader");
  result["status"] = "PASS";
}
} // namespace cutum::effect_billboard_field_fixture
