#pragma once

#include "Test/Native/ItemPresentationQa.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Items/ItemInspectionSource.h"
#include "Items/ItemPresentationMath.h"
#include "Render/Engine/CreatureDrawPass.h"
#include "Render/Engine/CreatureLightCache.h"
#include "World/Adapters/WorldRenderReadAdapter.h"
#include "World/Core/World.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/LightUtil.h"
#include "World/Lighting/RelightResultInstall.h"
#include <cmath>
#include <functional>

namespace cutum
{
struct ItemFieldConsumerQaProbe
{
  static void ConfigureCreatureWorldLighting(UCreatureDrawPass &pass, const UWorld &world)
  {
    pass.LightingActive = true;
    UWorldRenderReadAdapter worldView(world);
    pass.ApplyCreatureLightUniforms(worldView, true);
  }

  static bool InitializeLocalItemRenderer(UCreatureDrawPass &pass, UShaderManager &shaders)
  {
    // UCreatureDrawPass has an implicit destructor. Do not call InitBuffers or
    // DestroyBuffers here: both touch the global creature bone palette. Only
    // this local ItemRenderer is initialized; its ordinary member destructor
    // releases its own item geometry without touching the live world UBO.
    pass.ItemRenderer = std::make_unique<ItemSurfaceRenderer>();
    return pass.ItemRenderer->Initialize(shaders);
  }
};
}

namespace cutum::item_field_qa_detail
{
using Json = nlohmann::json;
inline Json Vector(glm::vec3 v) { return Json::array({v.x, v.y, v.z}); }
inline Json Cell(glm::ivec3 v) { return Json::array({v.x, v.y, v.z}); }
inline Json Sample(const SceneLightSample &sample)
{
  return {{"ready", sample.IsReady()}, {"state", int(sample.state)},
          {"packed", sample.packed ? Json(*sample.packed) : Json(nullptr)},
          {"field_incarnation", sample.field_incarnation},
          {"field_revision", sample.field_revision}};
}
inline void Require(bool condition, const char *message)
{
  if (!condition) throw std::runtime_error(message);
}

struct StateRestore
{
  UGlStateScope Gl{kGlMaskIconFbo | GlStateBit::DepthMask | GlStateBit::DepthFunc | GlStateBit::ColorMask};
  const UItemDefinitionStorage *Items{WornEquipmentDrawer::ItemDefinitions()};
  GLboolean Dither{glIsEnabled(GL_DITHER)}, Srgb{glIsEnabled(GL_FRAMEBUFFER_SRGB)}, Scissor{glIsEnabled(GL_SCISSOR_TEST)};
  GLint Pack{}, Unpack{};
  GLint Active{}, Unit0Texture{}, ArrayBuffer{}, Renderbuffer{}, PackBuffer{}, UnpackBuffer{};
  GLfloat Clear[4]{};
  GLdouble ClearDepth{};
  StateRestore()
  {
    glGetIntegerv(GL_PACK_ALIGNMENT, &Pack);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &Unpack);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, Clear);
    glGetDoublev(GL_DEPTH_CLEAR_VALUE, &ClearDepth);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &Active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &Unit0Texture);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &ArrayBuffer);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &Renderbuffer);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &PackBuffer);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &UnpackBuffer);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glDisable(GL_DITHER);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glClearDepth(1);
  }
  ~StateRestore()
  {
    WornEquipmentDrawer::SetItemDefinitions(Items);
    if (Dither) glEnable(GL_DITHER); else glDisable(GL_DITHER);
    if (Srgb) glEnable(GL_FRAMEBUFFER_SRGB); else glDisable(GL_FRAMEBUFFER_SRGB);
    if (Scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    glPixelStorei(GL_PACK_ALIGNMENT, Pack);
    glPixelStorei(GL_UNPACK_ALIGNMENT, Unpack);
    glClearColor(Clear[0], Clear[1], Clear[2], Clear[3]);
    glClearDepth(ClearDepth);
    glBindBuffer(GL_ARRAY_BUFFER, GLuint(ArrayBuffer));
    glBindRenderbuffer(GL_RENDERBUFFER, GLuint(Renderbuffer));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(PackBuffer));
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(UnpackBuffer));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, GLuint(Unit0Texture));
    glActiveTexture(GLenum(Active));
  }
};

inline Json Inputs(UWorld &world)
{
  const auto *actor = world.GetControlledCreature();
  Require(actor != nullptr, "item field QA needs the current controlled actor");
  Json inventory;
  actor->GetInventory().SerializeToJson(inventory);
  const auto &env = world.GetEnvironmentState();
  return {{"eye", Vector(actor->GetEyePosition())}, {"body", Vector(actor->GetBodyOrigin())},
          {"yaw", actor->GetYaw()}, {"inventory", std::move(inventory)},
          {"frame_epoch", world.GetStreamingFrameEpoch()},
          {"time", env.TimeOfDayNormalized}, {"day", env.DayNightFactor},
          {"night", env.MoonNightFactor}, {"sky_attenuation", env.WeatherSkyAttenuation},
          {"precipitation", env.PrecipitationIntensity}, {"weather", int(env.Weather)},
          {"min_ambient", world.GetLightingSettings().MinAmbient}};
}

inline double Decode(double x)
{ return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4); }
inline double Encode(double x)
{ return x <= .0031308 ? 12.92 * x : 1.055 * std::pow(std::max(x, 0.), 1. / 2.4) - .055; }

struct ReferenceProfile
{
  glm::vec3 Camera{0, 0, 3}, Direction{-.4f, .8f, .6f};
  float Ambient{.65f}, Intensity{1};
};
inline std::array<int, 3> ReferenceRgb(glm::vec3 local, const glm::mat4 &model,
                                       const ReferenceProfile &profile)
{
  static constexpr int texel[]{192, 128, 64};
  const auto n = glm::normalize(glm::transpose(glm::inverse(glm::mat3(model))) * glm::vec3(0, 0, 1));
  const auto l = glm::normalize(profile.Direction);
  const auto v = glm::normalize(profile.Camera - glm::vec3(model * glm::vec4(local, 1)));
  const auto h = glm::normalize(l + v);
  const double diffuse = std::max(0., double(glm::dot(n, l)));
  const double highlight = std::pow(std::max(0., double(glm::dot(n, h))), 8.);
  std::array<int, 3> result{};
  for (int channel = 0; channel < 3; ++channel)
  {
    const double albedo = Decode(texel[channel] / 255.);
    const double lit = albedo * (profile.Ambient + (1. - profile.Ambient) * diffuse) + .035 * highlight * .35;
    result[channel] = int(std::lround(std::clamp(Encode(lit * profile.Intensity), 0., 1.) * 255.));
  }
  return result;
}

inline const std::array<glm::vec3, 3> &LocalProbes()
{
  static const std::array<glm::vec3, 3> probes{{{.20f, 0, 0}, {.30f, .10f, 0}, {.35f, .20f, 0}}};
  return probes;
}
inline Json Matrix(const glm::mat4 &matrix)
{
  Json columns = Json::array();
  for (int column = 0; column < 4; ++column)
    columns.push_back({matrix[column][0], matrix[column][1], matrix[column][2], matrix[column][3]});
  return columns;
}
inline Json ProjectionReceipt(const glm::mat4 &model, const glm::mat4 &vp, int width, int height)
{
  Json receipt{{"target", {width, height}}, {"model_columns", Matrix(model)},
               {"mvp_columns", Matrix(vp * model)}, {"all_inside", true}, {"probes", Json::array()}};
  for (const auto probe : LocalProbes())
  {
    const auto clip = vp * model * glm::vec4(probe, 1);
    const bool finite = std::isfinite(clip.x) && std::isfinite(clip.y) && std::isfinite(clip.z) &&
                        std::isfinite(clip.w) && clip.w > 1e-6f;
    Json entry{{"local", Vector(probe)}, {"clip", {clip.x, clip.y, clip.z, clip.w}}, {"in_front", finite}};
    bool inside = false;
    if (finite)
    {
      const auto ndc = glm::vec3(clip) / clip.w;
      const auto pixel = glm::vec2((ndc.x * .5f + .5f) * width, (ndc.y * .5f + .5f) * height);
      inside = pixel.x >= 0 && pixel.x < width && pixel.y >= 0 && pixel.y < height && std::abs(ndc.z) <= 1;
      entry["ndc"] = Vector(ndc);
      entry["pixel_float"] = {pixel.x, pixel.y};
    }
    entry["inside"] = inside;
    receipt["all_inside"] = receipt["all_inside"].get<bool>() && inside;
    receipt["probes"].push_back(std::move(entry));
  }
  return receipt; // All projected coordinates exist before any bounds Require.
}
inline glm::mat4 AuthoredFpModel(bool left)
{
  // Fresh idle renderer, explicit compatibility palm, raw_meat authored grip:
  // root T(+-0.52,-0.86,-0.30)*Rx88*Ry+-6*(left mirror), then
  // T(socket)*Rx28*Rx-90*Rx-25*S(0.95*0.85*0.95). No readback enters this model.
  auto root = glm::translate(glm::mat4(1), glm::vec3(left ? -.52f : .52f, -.86f, -.30f)) *
              glm::rotate(glm::mat4(1), glm::radians(88.f), glm::vec3(1,0,0)) *
              glm::rotate(glm::mat4(1), glm::radians(left ? -6.f : 6.f), glm::vec3(0,1,0));
  if (left) root *= glm::scale(glm::mat4(1), glm::vec3(-1,1,1));
  return root * glm::translate(glm::mat4(1), glm::vec3(left ? -.04f : .04f, -.62f, -.14f)) *
         glm::rotate(glm::mat4(1), glm::radians(-87.f), glm::vec3(1,0,0)) *
         glm::scale(glm::mat4(1), glm::vec3(.95f * .85f * .95f));
}

inline bool Capture(UShaderProgram &program, UItemQaTarget &target,
                     const glm::mat4 &model, const glm::mat4 &vp,
                     const ReferenceProfile &profile, Json &row)
{
  GLint post_draw_current{}, linked{};
  glGetIntegerv(GL_CURRENT_PROGRAM, &post_draw_current);
  glGetProgramiv(program.GetProgramID(), GL_LINK_STATUS, &linked);
  row["program_query"] = {{"queried_program_id", program.GetProgramID()},
      {"queried_program_linked", linked == GL_TRUE}, {"post_draw_current_program_id", post_draw_current},
      {"binding_contract", "Query the actual linked item program by ID; production RAII may restore a different current binding after draw"}};
  Require(program.GetProgramID() != 0 && linked == GL_TRUE, "uniform query uses an actual linked item program");
  row["projection_receipt"] = ProjectionReceipt(model, vp, target.Width, target.Height);
  Require(row["projection_receipt"]["all_inside"].get<bool>(),
          "authored item probes lie in front and inside the declared target");
  bool uniforms_match = true;
  const auto float_uniform = [&](const char *name, float expected)
  {
    const auto location = program.GetUniformLocation(name);
    Require(location >= 0, "required item normal-color uniform is active");
    float actual{};
    glGetUniformfv(program.GetProgramID(), location, &actual);
    row["uniforms"][name] = {{"expected", expected}, {"actual", actual}};
    uniforms_match &= std::abs(actual - expected) <= 1e-6f;
  };
  float_uniform("uLightIntensity", profile.Intensity);
  float_uniform("uAmbient", profile.Ambient);
  float_uniform("uFog", 0);
  float_uniform("uRoughness", 1);
  float_uniform("uMetallic", 0);
  GLint mode{};
  glGetUniformiv(program.GetProgramID(), program.GetUniformLocation("uInspectionMode"), &mode);
  uniforms_match &= mode == 0;
  row["uniforms"]["uInspectionMode"] = {{"expected", 0}, {"actual", mode}};
  for (const auto &[name, expected] : std::array<std::pair<const char *, glm::vec3>, 3>{
         {{"uCamera", profile.Camera}, {"uLightDirection", profile.Direction}, {"uEmissive", glm::vec3(0)}}})
  {
    glm::vec3 actual;
    glGetUniformfv(program.GetProgramID(), program.GetUniformLocation(name), &actual[0]);
    uniforms_match &= glm::length(actual - expected) <= 1e-6f;
    row["uniforms"][name] = {{"expected", Vector(expected)}, {"actual", Vector(actual)}};
  }
  const auto mvp = vp * model;
  for (const auto &[name, expected] : std::array<std::pair<const char *, glm::mat4>, 2>{
         {{"uModel", model}, {"uMvp", mvp}}})
  {
    glm::mat4 actual;
    glGetUniformfv(program.GetProgramID(), program.GetUniformLocation(name), &actual[0][0]);
    float max_error{};
    for (int column = 0; column < 4; ++column)
      for (int line = 0; line < 4; ++line)
        max_error = std::max(max_error, std::abs(actual[column][line] - expected[column][line]));
    uniforms_match &= max_error <= 1e-5f;
    row["uniforms"][name] = {{"max_error", max_error}, {"tolerance", 1e-5}};
  }
  bool pixels_match = true;
  // Fixed local probes are selected before any framebuffer is read.
  const auto inverse_mvp = glm::inverse(mvp);
  row["pixels"] = Json::array();
  for (const auto probe : LocalProbes())
  {
    const auto projected = mvp * glm::vec4(probe, 1);
    Require(projected.w > 0, "authored item probe is in front of its fixed camera");
    const auto ndc = glm::vec3(projected) / projected.w;
    const int x = int(std::floor((ndc.x * .5f + .5f) * target.Width));
    const int y = int(std::floor((ndc.y * .5f + .5f) * target.Height));
    Require(x >= 0 && x < target.Width && y >= 0 && y < target.Height,
            "authored item probe lies inside its declared target");
    const auto unproject = [&](float z)
    {
      const auto p = inverse_mvp * glm::vec4((x + .5f) * 2.f / target.Width - 1,
                                             (y + .5f) * 2.f / target.Height - 1, z, 1);
      return glm::vec3(p) / p.w;
    };
    const auto near_point = unproject(-1), far_point = unproject(1);
    Require(std::abs(far_point.z - near_point.z) > 1e-8f, "authored item ray intersects its plane");
    const auto local = near_point + (far_point - near_point) * (-near_point.z / (far_point.z - near_point.z));
    Require(std::abs(local.x) < .46f && std::abs(local.y) < .46f,
            "authored item probes retain an interior geometry margin");
    const auto expected = ReferenceRgb(local, model, profile);
    std::array<uint8_t, 4> actual{};
    float depth{};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
    glReadPixels(x, y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    bool match = actual[3] == 255 && depth >= 0 && depth < 1;
    for (int channel = 0; channel < 3; ++channel)
      match &= std::abs(int(actual[channel]) - expected[channel]) <= 2;
    pixels_match &= match;
    row["pixels"].push_back({{"pixel", {x, y}}, {"local_intersection", Vector(local)},
                              {"expected_rgb", expected}, {"actual_rgba", actual},
                              {"depth", depth}, {"rgb_tolerance", 2}, {"match", match}});
  }
  row["uniform_match"] = uniforms_match;
  row["pixel_match"] = pixels_match;
  row["matcher_status"] = uniforms_match && pixels_match ? "PASS" : "FAIL";
  Require(glGetError() == GL_NO_ERROR, "item normal-color uniform/readback has no GL errors");
  return uniforms_match && pixels_match;
}

inline std::shared_ptr<ItemRenderAsset> AuthoredAsset(const std::filesystem::path &image)
{
  auto asset = std::make_shared<ItemRenderAsset>();
  asset->Materials.emplace_back();
  asset->Materials[0].Albedo = image;
  asset->Nodes.push_back({"fixture_root", glm::mat4(1), glm::mat4(1), -1});
  asset->Low = {-.5f, -.5f, 0};
  asset->High = {.5f, .5f, 0};
  ItemRenderPrimitive primitive;
  primitive.Low = asset->Low;
  primitive.High = asset->High;
  primitive.Vertices = {-.5f,-.5f,0, .5f,.5f, 0,0,1, .5f,-.5f,0, .5f,.5f, 0,0,1,
                         .5f,.5f,0, .5f,.5f, 0,0,1, -.5f,.5f,0, .5f,.5f, 0,0,1};
  primitive.Indices = {0, 1, 2, 0, 2, 3};
  asset->Primitives.push_back(std::move(primitive));
  return asset;
}

class WorldSink final : public ICreatureDrawSink
{
public:
  UCreatureDrawPass &Pass;
  UWorld &World;
  UShaderProgram &Shader;
  UItemQaTarget &Target;
  Json &Rows;
  std::string Route, Phase;
  ReferenceProfile Profile;
  glm::vec2 WrongLight{0};
  bool Wrong{}, Match{true};
  size_t Draws{};
  WorldSink(UCreatureDrawPass &pass, UWorld &world, UShaderProgram &shader,
             UItemQaTarget &target, Json &rows, std::string route, std::string phase, bool wrong)
      : Pass(pass), World(world), Shader(shader), Target(target), Rows(rows),
        Route(std::move(route)), Phase(std::move(phase)), Wrong(wrong) {}
  void SetCreatureLight(const glm::vec2 &value) override
  { Pass.SetActiveLight(Wrong ? WrongLight : value); }
  void SetCreatureFog(float) override { Pass.SetActiveFog(0); }
  void DrawItemSurface(const ItemDrawRequest &source) override
  {
    auto request = source;
    if (Wrong) request.LightSamplePosition.reset();
    Target.Bind();
    const auto before = Pass.GetStats().CreatureDrawCalls;
    UWorldRenderReadAdapter worldView(World);
    Pass.DrawItemSurface(request, worldView);
    const auto issued = Pass.GetStats().CreatureDrawCalls - before;
    Json row{{"route", Route}, {"phase", Phase}, {"issued_primitives", issued},
             {"own_sample_requested", request.LightSamplePosition.has_value()},
             {"expected_match", !Wrong}, {"expected_intensity", Profile.Intensity}};
    Rows.push_back(std::move(row));
    auto &stored_row = Rows.back();
    const bool matches = Capture(Shader, Target, source.Model, source.ViewProjection, Profile, stored_row);
    Match &= issued > 0 && (Wrong ? !matches && !stored_row["uniform_match"].get<bool>() && !stored_row["pixel_match"].get<bool>() : matches);
    ++Draws;
  }
  void DrawTexturedPart(const glm::mat4 &, unsigned, CreaturePartMesh) override { Match = false; }
  void DrawBoneSkeletonMesh(const glm::mat4 &, unsigned, const BoneSkeletonCubeMeshCpu &) override { Match = false; }
  void DrawSkinnedMesh(const glm::mat4 &, unsigned, const GltfPrimitiveCpu &,
                        const std::shared_ptr<const std::vector<glm::mat4>> &) override { Match = false; }
  void DrawBoxWireframe(const glm::mat4 &, const glm::vec4 &) override { Match = false; }
  void DrawBillboard(const glm::mat4 &, unsigned, const glm::vec4 &) override { Match = false; }
};
} // namespace cutum::item_field_qa_detail

namespace cutum
{
// Opt-in only, on the authored Full open-plane snapshot at full daylight.
// App supplies the real FpItemLight callback. This function never changes the
// world's voxels, camera, inventory, time, weather or lighting settings.
template<class FpLightProvider>
inline void RunItemFieldConsumerQa(const std::filesystem::path &path, UWorld &world,
    std::shared_ptr<UItemDefinitionStorage> definitions, UCreaturePreviewRenderer &preview,
    std::shared_ptr<UShaderManager> shaders, UFpViewmodelRenderer *live_fp,
    FpLightProvider &&fp_light_provider)
{
  using namespace item_field_qa_detail;
  Json report{{"schema", "engine-item-field-consumer-qa.v1"}, {"passed", false},
              {"full_items_status", "OPEN"}, {"rows", Json::array()}, {"checks", Json::array()},
              {"scope", "Authored open-plane modern FP/loose/carrier-held/worn source, uniform and normal RGB; no full items/native/backend/pose acceptance"}};
  const auto before_inputs = Inputs(world);
  const auto live_item_program = shaders ? shaders->GetShader("item_surface") : nullptr;
  const auto live_fp_program = shaders ? shaders->GetShader("fp_viewmodel") : nullptr;
  report["live_shader_map_before"] = {{"item_surface", live_item_program ? live_item_program->GetProgramID() : 0},
                                      {"fp_viewmodel", live_fp_program ? live_fp_program->GetProgramID() : 0}};
  report["inputs_before"] = before_inputs;
  auto check = [&](const std::string &name, bool passed)
  {
    report["checks"].push_back({{"name", name}, {"passed", passed}});
    if (!passed) report["passed"] = false;
  };
  try
  {
    StateRestore state;
    Require(definitions && shaders && live_fp && world.HasBlockRegistry(), "item QA requires actual initialized world, catalog, shaders and FP route");
    auto *actor = world.GetControlledCreature();
    const glm::ivec3 fp_cell(glm::floor(actor->GetEyePosition() + glm::vec3(.5f)));
    const auto loose_position = actor->GetBodyOrigin() + glm::vec3(0, .25f, 0);
    const auto loose_cell = CreatureLightSampleCell(loose_position, [&](glm::ivec3 cell)
        { return world.GetBlockRegistry().BlocksMovement(world.GetBlockWorld().GetBlock(cell)); });
    const auto actual_fp = world.RequestSceneLightSample(fp_cell, SceneLightConsumer::FirstPersonItem);
    const auto actual_loose = world.RequestSceneLightSample(loose_cell, SceneLightConsumer::Item);
    const auto carrier_position = actor->GetBodyOrigin() + glm::vec3(0, actor->GetBounds().currentSizeBlocks.y * .5f, 0);
    const auto carrier_cell = CreatureLightSampleCell(carrier_position, [&](glm::ivec3 cell)
        { return world.GetBlockRegistry().BlocksMovement(world.GetBlockWorld().GetBlock(cell)); });
    const auto actual_carrier = world.RequestSceneLightSample(carrier_cell, SceneLightConsumer::Creature, actor->GetId());
    const auto historical = world.RequestSceneLightSample({-326, -60, 51}, SceneLightConsumer::Item);
    report["first_current_pose_receipt"] = {{"fp_cell", Cell(fp_cell)}, {"fp_sample", Sample(actual_fp)},
        {"loose_position", Vector(loose_position)}, {"loose_cell", Cell(loose_cell)}, {"loose_sample", Sample(actual_loose)},
        {"carrier_cell", Cell(carrier_cell)}, {"carrier_sample", Sample(actual_carrier)}};
    report["historical_pending_case"] = {{"original_source", "996a3e223ce960d025f2f7b45dca2810f9808f60"},
        {"original_status", "FAIL"}, {"original_faults", 9}, {"frames", {1177, 1185}},
        {"cell", {-326, -60, 51}}, {"current_sample", Sample(historical)},
        {"same_original_camera", glm::distance(actor->GetEyePosition(), glm::vec3(-302, -39, 51)) < .01f},
        {"status", "OPEN_ORIGINAL_DRAW_UNIFORM_RGB_NOT_RECONSTRUCTED"},
        {"note", "A current field observation is not a reconstruction of the nine historical draw uniforms/pixels. Pending is never counted as Ready or a physical PASS."}};
    const auto &env = world.GetEnvironmentState();
    Require(world.GetLightingPipeline().GetMode() == LightingMode::Full,
            "item QA needs the authored Full physical-light snapshot, not Flat");
    Require(env.DayNightFactor == 1 && env.WeatherSkyAttenuation == 1 && env.PrecipitationIntensity == 0,
            "item QA requires predetermined full daylight and clear sky");
    Require(std::abs(world.GetLightingSettings().MinAmbient - .12f) <= 1e-7f,
            "nontrivial carrier reference requires authored minAmbient0.12");
    const auto direct_sky = [](const SceneLightSample &sample)
    { return sample.state == SceneLightState::Computed && sample.packed && *sample.packed == PackLight(15, 0) && sample.field_incarnation != 0; };
    Require(direct_sky(actual_fp) && direct_sky(actual_loose) && direct_sky(actual_carrier),
            "independent open-plane sky15/block0 requires current certified FP, loose and carrier fields");
    const float actual_fp_intensity = fp_light_provider();
    report["fp_provider"] = {{"expected_intensity", 1}, {"actual_intensity", actual_fp_intensity}};
    Require(std::abs(actual_fp_intensity - 1) <= 1e-6f, "actual application FP provider matches independent daylight reference");
    const auto frames = std::filesystem::path(path.string() + ".frames");
    std::filesystem::create_directories(frames);
    const auto image = frames / "authored-albedo.png";
    static constexpr unsigned char rgba[]{192,128,64,255, 192,128,64,255, 192,128,64,255, 192,128,64,255};
    Require(stbi_write_png(image.string().c_str(), 2, 2, 4, rgba, 8) != 0, "authored constant item albedo writes");
    const auto model_path = std::filesystem::absolute(frames / "authored-model.gltf");
    std::ofstream(frames / "wear.json") << "{\"bones\":[\"head\"],\"offset\":[0,0,0],\"euler_deg\":[0,0,0],\"scale\":1}";
    const auto asset = AuthoredAsset(std::filesystem::absolute(image));
    const std::string id = "raw_meat";
    const auto *definition = definitions->Get(id);
    Require(definition != nullptr, "authored item inspection uses an existing raw_meat definition");
    UItemInspectionScope inspection({id, model_path, asset});
    WornEquipmentDrawer::SetItemDefinitions(definitions.get());
    // CreateShader replaces a named entry. Fixture owners must never share
    // their mutable program maps with the live game or each other.
    auto world_shader_manager = std::make_shared<UShaderManager>();
    UCreatureDrawPass pass;
    Require(ItemFieldConsumerQaProbe::InitializeLocalItemRenderer(pass, *world_shader_manager),
            "real item consumer initializes only its own item renderer");
    const auto shader = world_shader_manager->GetShader("item_surface");
    Require(shader && shader->IsValid(), "actual item surface shader is present");
    UItemQaTarget target(512, 512);
    report["passed"] = true;
    UBlockWorld dark_world;
    const auto dark_definitions = world.GetBlockRegistry().GetDefinitionsShared();
    Require(dark_definitions && dark_definitions->GetCatalogSnapshot() == world.GetBlockRegistry().GetDefinitionsCatalogSnapshot(),
            "authored carrier solver and sampling share the same definition catalog");
    dark_world.SetFluidDefinitions(dark_definitions.get());
    dark_world.SetVerticalProfile(world.GetBlockWorld().GetVerticalProfile());
    dark_world.SetLightingConfigurationIdentity(world.GetBlockWorld().GetLightingConfigurationIdentity());
    dark_world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const auto stone = world.GetBlockRegistry().GetIdByTypeName("stone");
    Require(stone != BLOCK_AIR && world.GetBlockRegistry().GetDefinitionsCatalogSnapshot()->ById.at(stone).Lighting.Emission == 0,
            "authored roof is existing opaque nonemissive stone");
    for (int x = -16; x < 32; ++x)
      for (int z = -16; z < 32; ++z)
        dark_world.SetBlock({x, 15, z}, stone);
    RelightJobSpec dark_spec;
    dark_spec.min_world_y = 0;
    dark_spec.max_world_y = 31;
    const auto dark_result = UChunkRelightSnapshot::CaptureSections(dark_world, dark_spec, {{0,0,0}}).Compute(world.GetBlockRegistry());
    Require(dark_result.inputs_complete && dark_result.chunks.size() == 1 &&
                InstallComputedLight(dark_world, dark_result.chunks[0], true, true) &&
                dark_world.RecordLightCalculation(dark_result, world.GetBlockRegistry().GetDefinitionsCatalogSnapshot()) == 1,
            "separate authored carrier scene computes and certifies its real field");
    const auto dark_sample = dark_world.SampleSceneLight({4,4,4});
    const auto computed_dark_packed = dark_result.chunks[0].padded_light->cells[SectionLightVolume::Index(4,4,4)];
    const float dark_intensity = std::pow(.096f, 2.2f);
    report["nontrivial_carrier_reference"] = {{"sample", Sample(dark_sample)}, {"cell", {4,4,4}},
        {"computed_packed", computed_dark_packed}, {"expected_packed", 0},
        {"same_solver_sampling_catalog", dark_definitions->GetCatalogSnapshot() == dark_result.input_catalog},
        {"roof", "x,z=-16..31 inclusive;y15;no emitter;every indirect route exceeds15 cells"},
        {"expected_intensity", dark_intensity}, {"formula", "pow(0.12*(0.42+0.38),2.2)"},
        {"scope", "Actual separate authored field supplied to the carrier queue contract; not live actor sample selection or a native cave-world pose"}};
    Require(computed_dark_packed == 0 && dark_sample.state == SceneLightState::Computed && dark_sample.packed && *dark_sample.packed == 0,
            "authored roof independently requires computed sky0/block0 before drawing");
    const auto body = glm::translate(glm::mat4(1), loose_position);
    const auto vp = glm::translate(glm::mat4(1), -loose_position);
    for (const std::string route : {"loose", "carrier_held", "worn"})
    {
      CreatureDrawQueue queue;
      if (route == "loose")
        WornEquipmentDrawer::SubmitLoose(queue, id, vp, body, glm::vec3(1), 0, false);
      else if (route == "carrier_held")
        WornEquipmentDrawer::SubmitWieldedPreview(&queue, nullptr, id, {}, definitions.get(), vp, body,
            [](const std::string &, glm::mat4 &matrix) { matrix = glm::mat4(1); return true; }, false);
      else
      {
        std::array<WornArmorPreviewSlot, kWornArmorSlotCount> slots{};
        slots[0].ItemId = id;
        WornEquipmentDrawer::SubmitPreview(queue, slots, vp, body,
            [](const std::string &, glm::mat4 &matrix) { matrix = glm::mat4(1); return true; });
      }
      Require(queue.Size() > 0, "actual item submit route produces a nonempty draw queue");
      for (const auto &request : queue.InspectRequests())
        Require(request.Kind == CreatureDrawKind::ItemSurface && request.ItemSurface &&
                    request.ItemSurface->LightSamplePosition.has_value() == (route == "loose"),
                "loose uses its own cell; equipment inherits the carrier contract");
      for (int endpoint = 0; endpoint < (route == "loose" ? 1 : 2); ++endpoint)
      {
        const auto carrier_packed = endpoint ? *dark_sample.packed : *actual_carrier.packed;
        queue.StampLight(0, glm::vec2(UnpackSky(carrier_packed), UnpackBlock(carrier_packed)) / 15.f);
        for (int phase = 0; phase < 3; ++phase)
        {
          WorldSink sink(pass, world, *shader, target, report["rows"],
                           route + (endpoint ? "/certified_dark_carrier" : "/direct_sky"),
                           phase == 0 ? "baseline" : phase == 1 ? "wrong_binding" : "restored", phase == 1);
          sink.Profile.Intensity = endpoint ? dark_intensity : 1;
          sink.WrongLight = endpoint ? glm::vec2(1, 0) : glm::vec2(0);
          queue.Flush(sink);
          check(sink.Route + " " + sink.Phase, sink.Draws > 0 && sink.Match);
        }
      }
    }

    // A separate production FP instance keeps the live renderer's motion,
    // animation and held caches untouched. Only modern inspection assets enter.
    auto fp_shader_manager = std::make_shared<UShaderManager>();
    UFpViewmodelRenderer fp(definitions, nullptr, nullptr, nullptr, fp_shader_manager);
    Require(fp.Initialize(), "isolated actual production FP renderer initializes");
    const auto fp_shader = fp_shader_manager->GetShader("item_surface");
    Require(fp_shader && fp_shader->IsValid() && fp_shader != shader &&
                fp_shader->GetProgramID() != shader->GetProgramID(),
            "FP queries the new item program owned by its separate shader manager");
    report["fixture_program_identity"] = {{"world_item_program", shader->GetProgramID()},
        {"fp_item_program", fp_shader->GetProgramID()}, {"separate_local_managers", true},
        {"fp_program_selected_after_initialize", true}};
    const auto fp_vp = glm::perspective(glm::radians(72.f), 1280.f / 720.f, .05f, 10.f) *
                       glm::lookAt(glm::vec3(0), glm::vec3(.05f, -.15f, -1), glm::vec3(0, 1, 0));
    UItemQaTarget fp_target(1280, 720);
    report["fp_projection_preflight"] = Json::array();
    for (const bool left : {false, true})
    {
      auto projected = ProjectionReceipt(AuthoredFpModel(left), fp_vp, 1280, 720);
      projected["hand"] = left ? "left" : "right";
      report["fp_projection_preflight"].push_back(std::move(projected));
    }
    report["fp_pose_precondition"] = {{"palm", "explicit source compatibility socket; no content arm definition"},
        {"raw_meat_wield_scale", DefaultWieldScale(*definition)}, {"raw_meat_fp_scale", definition->Visual.FpScale},
        {"content_human_arm_available_but_not_selected", preview.GetSpecies() && preview.GetSpecies()->Get("human") != nullptr},
        {"actual_human_palm_and_pose_scope", "OPEN; independent of this material consumer crop"}};
    Require(std::all_of(report["fp_projection_preflight"].begin(), report["fp_projection_preflight"].end(),
                        [](const Json &entry) { return entry["all_inside"].get<bool>(); }),
            "both authored FP hand transforms place every fixed probe inside the target");
    float pose_offset[3], pose_euler[3];
    std::string fit_axis;
    ResolveWieldPose(*definition, pose_offset, pose_euler, fit_axis);
    Require(std::abs(DefaultWieldScale(*definition) - .95f) <= 1e-7f &&
                std::abs(definition->Visual.FpScale - 1) <= 1e-7f &&
                std::abs(pose_euler[0] + 25) <= 1e-6f && std::abs(pose_euler[1]) <= 1e-6f && std::abs(pose_euler[2]) <= 1e-6f &&
                std::abs(pose_offset[0]) <= 1e-6f && std::abs(pose_offset[1]) <= 1e-6f && std::abs(pose_offset[2]) <= 1e-6f,
            "raw_meat content matches the authored fixed FP pose before drawing");
    InventoryEntryRef entry;
    entry.empty = false;
    entry.kind = InventoryEntryKind::Item;
    entry.Id = id;
    entry.count = 1;
    for (const bool left : {false, true})
      for (int phase = 0; phase < 3; ++phase)
      {
        fp_target.Bind();
        FpViewmodelDrawAudit audit;
        FpViewmodelDrawParams params;
        params.FramebufferW = 1280;
        params.FramebufferH = 720;
        params.TargetFramebuffer = fp_target.Fbo;
        params.Audit = &audit;
        params.Active = left ? nullptr : &entry;
        params.Offhand = left ? &entry : nullptr;
        params.SpeciesId = "human";
        params.Definition = nullptr; // Explicit deterministic palm for the isolated material fixture.
        params.ItemLightIntensity = phase == 1 ? 0 : actual_fp_intensity;
        fp.DrawWorldOverlay(params);
        Require(audit.Items.size() == 1 && audit.Items[0].Id == id && audit.Items[0].VisiblePrimitives == 1,
                "real FP route issues exactly the authored modern item primitive");
        Json row{{"route", left ? "fp_left" : "fp_right"},
                 {"phase", phase == 0 ? "baseline" : phase == 1 ? "wrong_intensity" : "restored"},
                 {"expected_match", phase != 1}, {"issued_primitives", audit.Items[0].VisiblePrimitives}};
        const auto expected_model = AuthoredFpModel(left);
        float model_error{};
        for (int column = 0; column < 4; ++column)
          for (int line = 0; line < 4; ++line)
            model_error = std::max(model_error, std::abs(expected_model[column][line] - audit.Items[0].ModelWorld[column][line]));
        row["expected_model_columns"] = Matrix(expected_model);
        row["submitted_model_columns"] = Matrix(audit.Items[0].ModelWorld);
        row["submitted_model_max_error"] = model_error;
        row["submitted_projection"] = ProjectionReceipt(audit.Items[0].ModelWorld, fp_vp, 1280, 720);
        report["rows"].push_back(std::move(row));
        auto &stored_row = report["rows"].back();
        Require(model_error <= 1e-5f, "actual FP submission matches the authored fixed pose");
        ReferenceProfile profile;
        profile.Camera = glm::vec3(0);
        const bool matches = Capture(*fp_shader, fp_target, expected_model, fp_vp, profile, stored_row);
        check(stored_row["route"].get<std::string>() + " " + stored_row["phase"].get<std::string>(),
              phase == 1 ? !matches && !stored_row["uniform_match"].get<bool>() && !stored_row["pixel_match"].get<bool>() : matches);
      }
    report["scope_limits"] = "Submitted CPU models join pixels, but FP pose/occlusion/silhouette correctness is separate. Texture/profile/environment and expected intensity are authored; read uniforms or pixels never select expected RGB. Shared UI/static unlit semantics and all legacy/creature/transparent/backend rows remain unchanged and OPEN.";
    report["open_endpoint_rows"] = {"FP own-sample nontrivial field on an actual authored cave-world snapshot",
        "loose own-sample nontrivial field on an actual authored cave-world snapshot",
        "historical pending nine draws at the exact original camera/input scope",
        "legacy FP and loose fallback material routes"};
    report["lifetime_basis"] = "CreatureDrawPass.h declares no destructor. Its implicit member destruction does not call DestroyBuffers. The friend probe initializes only the local ItemRenderer; global creature BonePalette APIs are never called by this fixture.";
    report["rgb_reference"] = {{"sRGB_texel", {192, 128, 64}}, {"material_color", {1,1,1,1}},
        {"ambient", .65}, {"roughness", 1}, {"metallic", 0}, {"emissive", {0,0,0}},
        {"normal_mode", 0}, {"daylight_intensity", 1}, {"rgb_tolerance_UNORM", 2},
        {"formula", "sRGB decode; albedo*(ambient+(1-ambient)*diffuse)+0.035*pow(max(dot(n,h),0),8)*0.35; multiply independently expected intensity1; sRGB encode; round to UNORM8"}};
    Require(glGetError() == GL_NO_ERROR, "item field QA leaves no GL errors");
  }
  catch (const std::exception &error)
  {
    report["passed"] = false;
    report["error"] = error.what();
  }
  report["inputs_after"] = Inputs(world);
  const auto item_program_after = shaders ? shaders->GetShader("item_surface") : nullptr;
  const auto fp_program_after = shaders ? shaders->GetShader("fp_viewmodel") : nullptr;
  report["live_shader_map_after"] = {{"item_surface", item_program_after ? item_program_after->GetProgramID() : 0},
                                     {"fp_viewmodel", fp_program_after ? fp_program_after->GetProgramID() : 0}};
  report["live_shader_map_unchanged"] = item_program_after == live_item_program && fp_program_after == live_fp_program;
  report["world_inputs_unchanged"] = report["inputs_after"] == before_inputs;
  report["passed"] = report["passed"].get<bool>() && report["world_inputs_unchanged"].get<bool>() &&
                     report["live_shader_map_unchanged"].get<bool>();
  report["status"] = report["passed"].get<bool>() ? "PASS_SCOPED_MODERN_ITEMS_LEGACY_PENDING_OPEN" : "FAIL";
  std::ofstream output(path);
  output << report.dump(2) << '\n';
}
} // namespace cutum
