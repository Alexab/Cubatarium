#pragma once

#include "App/Platform/DesktopPlatformPaths.h"
#include "Render/Items/ItemGltfTextureCache.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Render/Engine/ShaderManager.h"
#include "Test/Native/ModernPendingMaterialCapture.h"
#include <glm/gtc/matrix_transform.hpp>

namespace cutum::modern_pending_material_readback_fixture
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

inline void Require(bool condition, const char *message)
{
  if (!condition) throw std::runtime_error(message);
}

inline Json Matrix(const glm::mat4 &matrix)
{
  auto values = Json::array();
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r) values.push_back(matrix[c][r]);
  return values;
}

/// Transport/borrowed-callback control only. This direct renderer input is not
/// a physical provider/certificate or an original-route material acceptance.
inline void Run(const fs::path &repository, const fs::path &reportPath, Json &report)
{
  const auto owned = reportPath.parent_path() / (reportPath.stem().string() + "-fixture");
  Require(fs::create_directory(owned), "modern material driver needs a fresh owned directory");
  IUPlatformPaths::SetGlobal(std::make_shared<UDesktopPlatformPaths>());
  const auto modelPath = repository / "models/items/raw_meat/model.gltf";
  const auto asset = FindItemSurfaceAsset(modelPath);
  Require(asset && asset->Primitives.size() == 3, "use the shipped three-primitive modern raw_meat");
  UShaderManager shaders;
  ItemSurfaceRenderer renderer;
  Require(renderer.Initialize(shaders), "initialize the ordinary modern item renderer");

  constexpr int width = 320, height = 240;
  const glm::vec3 center = (asset->Low + asset->High) * .5f;
  const glm::vec3 eye = center + glm::vec3(0, .4f, 2.f);
  const glm::vec3 front = glm::normalize(center - eye);
  const auto view = glm::lookAt(eye, center, glm::vec3(0, 1, 0));
  const auto projection = glm::perspective(glm::radians(50.f), float(width) / height, .1f, 20.f);
  Json context{{"eligible_inspection", true},
    {"visit", {{"inspection_capture_id", 27}, {"diagnostic_captures_queued", 27},
                {"pending_diagnostic_capture", 27}, {"rendered_frame_sequence", 1}}},
    {"camera", {{"position", {eye.x, eye.y, eye.z}}, {"front", {front.x, front.y, front.z}},
      {"world_up", {0, 1, 0}}, {"fov_deg", 50.f}, {"aspect_ratio", float(width) / height},
      {"near_plane", .1f}, {"far_plane", 20.f}, {"view", Matrix(view)},
      {"projection", Matrix(projection)}, {"viewport", {0, 0, width, height}}}}};
  auto owner = NativeModernPendingMaterialCapture::Create(owned, 42, glm::ivec3(0),
      {{"scope", "direct renderer transfer control; controlled sample inputs, not field readiness proof"}});
  ItemSurfaceFieldObservation observation;
  observation.ItemInstance = 42;
  observation.Cell = glm::ivec3(0);
  SceneLightSample ordinaryPending;
  ordinaryPending.state = SceneLightState::Transient;
  ordinaryPending.field_incarnation = 2;
  Require(observation.Phase(ordinaryPending, observation.Cell) == ItemSurfaceFieldPhase::Pending,
          "the default observation phase contract remains unchanged without an optical owner");

  // Non-default PACK/PBO and copy-read sentinels exercise all typed reads.
  GLuint pack{}, copy{};
  glGenBuffers(1, &pack); glGenBuffers(1, &copy);
  struct Restore
  {
    GLuint Pack, Copy;
    ~Restore()
    {
      glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); glBindBuffer(GL_COPY_READ_BUFFER, 0);
      for (size_t i = 0; i < FpDepthPackFields.size(); ++i)
        glPixelStorei(FpDepthPackFields[i], i == 0 ? 4 : 0);
      glDeleteBuffers(1, &Pack); glDeleteBuffers(1, &Copy);
    }
  } restore{pack, copy};
  glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
  glBufferData(GL_PIXEL_PACK_BUFFER, 4096, nullptr, GL_STREAM_READ);
  glBindBuffer(GL_COPY_READ_BUFFER, copy);
  glBufferData(GL_COPY_READ_BUFFER, 64, nullptr, GL_STREAM_READ);
  constexpr std::array<GLint, 5> sentinel{8, 337, 3, 2, 1};
  for (size_t i = 0; i < sentinel.size(); ++i) glPixelStorei(FpDepthPackFields[i], sentinel[i]);
  glBindFramebuffer(GL_FRAMEBUFFER, 0); glReadBuffer(GL_BACK); glDrawBuffer(GL_BACK);
  glViewport(0, 0, width, height); glClearDepth(1);
  glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST); glDisable(GL_FRAMEBUFFER_SRGB); glDisable(GL_MULTISAMPLE);
  glDisable(GL_DITHER); glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  Require(ReadFpDepthGlErrors().Clear(), "driver setup has no preceding GL errors");

  for (unsigned phase = 0; phase < 2; ++phase)
  {
    observation.Frame = {};
    auto &frame = observation.Frame;
    frame.BodyId = 18; frame.Admissions = frame.MatchingRequests = 1;
    frame.WorldEpoch = frame.StreamingFrameEpoch = 4;
    frame.RenderedFrameSequence = phase + 1;
    frame.BodyInputsRecorded = frame.OnSupport = frame.Physical = true;
    frame.PhysicalSize = asset->High - asset->Low;
    frame.GroundScale = 1; frame.BodyAge = .5f;
    frame.ModelPath = modelPath;
    frame.ProfileCamera = eye; frame.ProfileLightDirection = {-.4f, .8f, .6f};
    frame.ProfileAmbient = .65f;
    frame.OwnSample.state = phase ? SceneLightState::Computed : SceneLightState::Transient;
    frame.OwnSample.field_incarnation = 2;
    frame.OwnSample.field_revision = phase ? 1 : 0;
    if (phase) frame.OwnSample.packed = 0;
    frame.OwnSampleUsed = phase != 0;
    frame.CpuGain = phase ? 0.f : 1.f;
    frame.PresentationPair = phase ? glm::vec2(0.f) : glm::vec2(1.f, 0.f);
    context["visit"]["rendered_frame_sequence"] = phase + 1;
    context["visit"]["pending_diagnostic_capture"] = phase ? 0 : 27;
    context["eligible_inspection"] = false;
    owner->PrepareFrame(observation, context);
    Require(!observation.Phase(frame.OwnSample, observation.Cell),
            "optical phases are rejected outside the independently supplied inspection gate");
    context["eligible_inspection"] = true;
    owner->PrepareFrame(observation, context);
    const auto chosen = observation.Phase(frame.OwnSample, observation.Cell);
    Require(chosen && *chosen == (phase ? ItemSurfaceFieldPhase::Current : ItemSurfaceFieldPhase::Pending),
            "the new optical gate admits one pending and one later current transport phase");
    glClearColor(.08f, .09f, .12f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    const auto before = SnapshotFpArmTransferState();
    ItemPresentationProfile profile;
    profile.CameraPosition = eye; profile.LightIntensity = frame.CpuGain;
    const auto drawn = renderer.Draw(asset, modelPath, projection * view, glm::mat4(1), {}, profile, nullptr, &frame);
    const auto after = SnapshotFpArmTransferState();
    GLint copyAfter{}; glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &copyAfter);
    Require(drawn == 3 && frame.Draws.size() == 3 && before.Transfer == after.Transfer &&
                before.ReadBuffer == after.ReadBuffer && after.ActiveTexture == GL_TEXTURE0 &&
                after.Unit0Texture == GLint(frame.Draws.back().Texture) &&
                copyAfter == GLint(copy) && !observation.PendingQueued && !observation.CurrentQueued,
            "three ordinary issues restore PACK/PBO/read-FBO/texture/copy state without old PNG flags");
    report["rows"].push_back(owner->Serialize(*chosen));
    Require(owner->Serialize(*chosen).at("passed_capture_contract") == true &&
                owner->Serialize().at("scratch_retained_bytes") == 0,
            "each capture writes all typed payloads and releases its sole scratch");
  }
  Require(owner->Complete() && !observation.Phase(observation.Frame.OwnSample, observation.Cell),
          "completed optical phases cannot be recaptured through the ordinary phase gate");
  report["capture_summary"] = owner->Serialize();
  report["scope"] = "controlled borrowed-callback and GPU transfer regression; no native material/physical certification";
  Require(ReadFpDepthGlErrors().Clear(), "actual modern selected capture has no remaining GL errors");
}
} // namespace cutum::modern_pending_material_readback_fixture
