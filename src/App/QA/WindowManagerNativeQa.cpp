#include "App/QA/WindowManagerNativeQa.h"

#define GLFW_INCLUDE_NONE
#include "Items/ItemSurfaceFieldObservation.h"
#include "Render/Camera/Camera.h"
#include "Test/Native/ModernPendingMaterialCapture.h"
#include "Test/Native/SelectedLightRecovery.h"
#include "Test/Native/WestWetProgressReceipt.h"
#include "World/Core/World.h"
#include "World/Lighting/LightPublicationObservation.h"
#include <GLFW/glfw3.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <utility>

namespace cutum::native_qa
{

namespace
{

nlohmann::json ReadModernPendingCausalRequest()
{
  const auto *path = std::getenv("CUBA_MODERN_ITEM_FIELD_OBSERVE");
  if (!path || !*path)
    return nlohmann::json::object();
  std::ifstream input{std::filesystem::path(path)};
  nlohmann::json request;
  input >> request;
  if (!request.value("require_causal_material", false))
    return nlohmann::json::object();
  const auto world = request.at("world").get<std::string>();
  if (request.at("item_instance") != uint64_t{117625122491269154ull} ||
      request.at("cell") != nlohmann::json::array({-326, -60, 51}) ||
      request.at("width") != 1280 || request.at("height") != 720 ||
      world.size() < 2 || world.substr(world.size() - 2) != "QA")
    throw std::runtime_error(
        "Modern causal material R1 requires its original isolated item/route profile");
  return request;
}

nlohmann::json RenderCameraEvidence(const std::shared_ptr<UCamera> &camera,
                                    int width, int height)
{
  const auto vector = [](glm::vec3 v) { return nlohmann::json{v.x, v.y, v.z}; };
  const auto matrix = [](const glm::mat4 &value)
  {
    auto json = nlohmann::json::array();
    for (int col = 0; col != 4; ++col)
      for (int row = 0; row != 4; ++row)
        json.push_back(value[col][row]);
    return json;
  };
  const auto lens = camera->GetPerspectiveLens();
  return {{"position", vector(camera->GetRenderPosition())},
          {"front", vector(camera->GetFront())},
          {"world_up", vector(camera->GetWorldUp())},
          {"fov_deg", lens.VerticalFovDegrees},
          {"aspect_ratio", lens.AspectRatio},
          {"near_plane", lens.NearPlane},
          {"far_plane", lens.FarPlane},
          {"view", matrix(camera->GetViewMatrix())},
          {"projection", matrix(camera->GetProjection())},
          {"viewport", {0, 0, width, height}}};
}

} // namespace

struct UWindowManagerNativeQaSession::Impl
{
  std::unique_ptr<WestWetProgressReceipt> WestWetProgress;
  std::unique_ptr<NativeModernPendingMaterialCapture> ModernMaterial;
  std::unique_ptr<NativeSelectedLightRecovery> SelectedRecovery;
  nlohmann::json InspectionAnchor;
  std::filesystem::path ModernMaterialReport;
  bool ModernMaterialWritten{false};

  void FinishModernMaterial()
  {
    if (!ModernMaterial || ModernMaterialWritten)
      return;
    SelectedRecovery->Stop();
    ModernMaterial->ReleaseScratch();
    auto report = ModernMaterial->Serialize();
    report["causal"] = SelectedRecovery->Serialize();
    report["inspection_anchor_camera"] = InspectionAnchor;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    if (!WriteExclusiveFpDepthJson(ModernMaterialReport, report))
      throw std::runtime_error(
          "Cannot write fresh modern causal material summary");
#else
    throw std::runtime_error(
        "Modern causal optical capture requires desktop OpenGL");
#endif
    ModernMaterialWritten = true;
  }
};

UWindowManagerNativeQaSession::UWindowManagerNativeQaSession(
    UWorld *world, const ItemSurfaceFieldObservation *itemField)
    : State(std::make_unique<Impl>())
{
  State->WestWetProgress = WestWetProgressReceipt::Create();
  const auto causalRequest = ReadModernPendingCausalRequest();
  if (!causalRequest.empty())
  {
    if (!world || !itemField)
      throw std::runtime_error(
          "Modern causal material capture requires its world and selected item");
    const auto folder =
        std::filesystem::path(std::getenv("CUBA_FLIGHT_CAPTURE_DIR"));
    std::filesystem::create_directories(folder);
    State->ModernMaterialReport =
        folder / "modern_pending.material-summary.json";
    if (std::filesystem::exists(State->ModernMaterialReport))
      throw std::runtime_error("Modern causal material report must be fresh");
    State->ModernMaterial = NativeModernPendingMaterialCapture::Create(
        folder, itemField->ItemInstance, itemField->Cell, causalRequest);
    State->SelectedRecovery = std::make_unique<NativeSelectedLightRecovery>(
        *world, itemField->Cell, causalRequest.at("world").get<std::string>());
  }
}

UWindowManagerNativeQaSession::~UWindowManagerNativeQaSession() = default;

LightPublicationObservation *
UWindowManagerNativeQaSession::GetLightPublicationObserver() noexcept
{
  return State && State->SelectedRecovery
             ? &State->SelectedRecovery->Publication
             : nullptr;
}

void UWindowManagerNativeQaSession::BeginFrame(UWorld *world,
                                               uint64_t renderedFrameSequence)
{
  if (!State)
    return;
  if (State->SelectedRecovery)
    State->SelectedRecovery->BeginFrame(renderedFrameSequence + 1);
  if (State->WestWetProgress)
    State->WestWetProgress->StartFrame(world, renderedFrameSequence);
}

void UWindowManagerNativeQaSession::PrepareRender(
    GLFWwindow *window, UWorld &world, ItemSurfaceFieldObservation &itemField,
    std::optional<unsigned> pendingDiagnosticCapture,
    unsigned diagnosticCapturesQueued, uint64_t nextFrameSequence)
{
  if (!State || !State->ModernMaterial)
    return;
  int width{}, height{};
  glfwGetFramebufferSize(window, &width, &height);
  const auto camera = world.GetCurrentUserCamera();
  auto cameraInputs =
      camera ? RenderCameraEvidence(camera, width, height) : nlohmann::json{};
  if (State->InspectionAnchor.is_null() &&
      pendingDiagnosticCapture == std::optional<unsigned>{27} &&
      width == 1280 && height == 720 && camera)
    State->InspectionAnchor = cameraInputs;
  const bool inVisit =
      !State->InspectionAnchor.is_null() &&
      cameraInputs == State->InspectionAnchor &&
      diagnosticCapturesQueued >= 27 && diagnosticCapturesQueued <= 30 &&
      (!pendingDiagnosticCapture ||
       (*pendingDiagnosticCapture >= 27 && *pendingDiagnosticCapture <= 29));
  const bool authority =
      State->ModernMaterial->HasPending()
          ? State->SelectedRecovery->HasFreshPublication()
          : State->SelectedRecovery->HasHeldCompleteCalculation();
  nlohmann::json context = {
      {"camera", std::move(cameraInputs)},
      {"eligible_inspection", inVisit && authority &&
                                  !State->ModernMaterialWritten &&
                                  !State->SelectedRecovery->Failure()},
      {"visit",
       {{"inspection_capture_id", 27},
        {"diagnostic_captures_queued", diagnosticCapturesQueued},
        {"pending_diagnostic_capture",
         pendingDiagnosticCapture ? nlohmann::json(*pendingDiagnosticCapture)
                                  : nlohmann::json{}},
        {"rendered_frame_sequence", nextFrameSequence}}},
      {"publication_controller", State->SelectedRecovery->Serialize()}};
  State->ModernMaterial->PrepareFrame(itemField, std::move(context));
}

void UWindowManagerNativeQaSession::AfterRender()
{
  if (!State || !State->ModernMaterial)
    return;
  if (State->ModernMaterial->HasPending() &&
      !State->SelectedRecovery->IsReleased())
    State->SelectedRecovery->ReleaseAfterPending();
  if (State->ModernMaterial->Complete() || State->SelectedRecovery->Failure())
    State->FinishModernMaterial();
}

void UWindowManagerNativeQaSession::FinishFrame(UWorld *world,
                                                uint64_t renderedFrameSequence)
{
  if (State && State->WestWetProgress)
    State->WestWetProgress->FinishFrame(world, renderedFrameSequence);
}

void UWindowManagerNativeQaSession::DisarmFrame()
{
  if (State && State->WestWetProgress)
    State->WestWetProgress->DisarmFrame();
}

void UWindowManagerNativeQaSession::Finalize()
{
  if (State)
    State->FinishModernMaterial();
}

} // namespace cutum::native_qa
