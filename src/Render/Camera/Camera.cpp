#include "Render/Camera/Camera.h"

#include "Render/Camera/CameraBasisLogic.h"
#include "Render/Camera/CameraLens.h"
#include "Render/Camera/CameraLookSettings.h"
#include "World/View/CameraVolumeSweep.h"
#include "Render/Camera/Control/IUGameplayViewController.h"
#include "World/View/ViewRayMath.h"

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace cutum
{

glm::mat4 UCamera::GetPose() const { return Pose; }

glm::mat4 UCamera::GetProjection() const { return Projection; }

glm::mat4 UCamera::GetViewMatrix() const { return Pose; }

glm::mat4 UCamera::GetMvpMatrix() const { return MvpMatrix; }

glm::vec3 UCamera::GetPosition() const { return Position; }

void UCamera::SetPosition(const glm::vec3 &value,
                          PositionAssignmentAudit::Origin origin)
{
  NotifyAvatarExternalPositionSet();
  PositionAssignmentAudit_.NoteAssignment(Position, value, origin);
  if (glm::distance(Position, value) > .5f)
  {
    CameraSafe = false;
  }
  Position = value;
  UpdatePose();
}

float UCamera::GetYaw() const { return Yaw; }

float UCamera::GetPitch() const { return Pitch; }

void UCamera::SetOrientation(float yaw, float pitch)
{
  Yaw = yaw;
  Pitch = pitch;
  if (Pitch > 89.0f)
  {
    Pitch = 89.0f;
  }
  if (Pitch < -89.0f)
  {
    Pitch = -89.0f;
  }
  UpdateCameraVectors();
  UpdatePose();
}

glm::vec3 UCamera::GetFront() const { return Front; }

glm::vec3 UCamera::GetRight() const { return Right; }

glm::vec3 UCamera::GetUp() const { return Up; }

glm::vec3 UCamera::GetWorldUp() const { return WorldUp; }

const IUGameplayViewController &UCamera::GetViewController() const
{
  return GameplayViewControllerFor(IsIsometricProjection());
}

CreatureViewOrientation UCamera::ResolveCreatureViewOrientation() const
{
  return GetViewController().ResolveCreatureOrientation(
      *this, GetAvatarMoveIntentDir());
}

WorldCameraOrientation UCamera::ResolveWorldViewOrientation() const
{
  const CreatureViewOrientation o = ResolveCreatureViewOrientation();
  return WorldCameraOrientation{o.YawDeg, o.PitchDeg};
}

void UCamera::SetViewEngine(UViewEngine *view_engine)
{
  ViewEngineInstance = view_engine;
}

void UCamera::SetAspectRatio(float value)
{
  AspectRatio = value;
  UpdatePose();
}

void UCamera::SetViewportSize(int width, int height)
{
  ViewportWidth = std::max(width, 0);
  ViewportHeight = std::max(height, 0);
  if (ViewportHeight > 0)
  {
    AspectRatio =
        static_cast<float>(ViewportWidth) / static_cast<float>(ViewportHeight);
  }
  UpdatePose();
}

bool UCamera::TryGetCenterViewRay(glm::vec3 &out_origin,
                                  glm::vec3 &out_dir) const
{
  if (IsIsometricProjection() && PointerScreenValid)
  {
    return TryGetViewRayAtScreen(PointerScreenX, PointerScreenY, out_origin,
                                 out_dir);
  }
  if (ViewportWidth <= 0 || ViewportHeight <= 0)
  {
    if (IsIsometricProjection())
    {
      out_origin = GetRenderPosition();
      const glm::vec3 target = GetViewController().ComputeLookTarget(*this);
      out_dir = target - out_origin;
      const float len = glm::length(out_dir);
      if (len > 1.0e-6f)
      {
        out_dir /= len;
        return true;
      }
    }
    out_origin = GetRenderPosition();
    out_dir =
        glm::normalize(glm::vec3(glm::inverse(Pose) * glm::vec4(0, 0, -1, 0)));
    return true;
  }
  const float mouse_x = static_cast<float>(ViewportWidth) * 0.5f;
  const float mouse_y = static_cast<float>(ViewportHeight) * 0.5f;
  return TryGetViewRayAtScreen(mouse_x, mouse_y, out_origin, out_dir);
}

bool UCamera::TryGetViewRayAtScreen(float screen_x, float screen_y,
                                    glm::vec3 &out_origin,
                                    glm::vec3 &out_dir) const
{
  if (ViewportWidth <= 0 || ViewportHeight <= 0)
  {
    if (IsIsometricProjection())
    {
      out_origin = GetRenderPosition();
      const glm::vec3 target = GetViewController().ComputeLookTarget(*this);
      out_dir = target - out_origin;
      const float len = glm::length(out_dir);
      if (len > 1.0e-6f)
      {
        out_dir /= len;
        return true;
      }
    }
    out_origin = GetRenderPosition();
    out_dir =
        glm::normalize(glm::vec3(glm::inverse(Pose) * glm::vec4(0, 0, -1, 0)));
    return true;
  }

  // GLFW/cursor Y is top-left; glm::unProject expects bottom-left.
  const float gl_y = static_cast<float>(ViewportHeight) - screen_y;
  const glm::ivec4 viewport(0, 0, ViewportWidth, ViewportHeight);
  if (!ScreenPointToWorldRay(Pose, Projection, viewport, screen_x, gl_y,
                             out_origin, out_dir))
  {
    if (IsIsometricProjection())
    {
      out_origin = GetRenderPosition();
      const glm::vec3 target = GetViewController().ComputeLookTarget(*this);
      out_dir = target - out_origin;
      const float len = glm::length(out_dir);
      if (len > 1.0e-6f)
      {
        out_dir /= len;
        return true;
      }
    }
    out_origin = GetRenderPosition();
    out_dir =
        glm::normalize(glm::vec3(glm::inverse(Pose) * glm::vec4(0, 0, -1, 0)));
  }
  return true;
}

void UCamera::SetPointerScreenPos(float screen_x, float screen_y)
{
  PointerScreenX = screen_x;
  PointerScreenY = screen_y;
  PointerScreenValid = true;
}

void UCamera::RotateIsoYaw(int delta_steps)
{
  if (!IsIsometricProjection())
  {
    return;
  }
  SetIsoYawIndex(IsoYawIndex + delta_steps);
}

void UCamera::ApplyFpsLookDelta(float Xoffset, float Yoffset,
                                bool constrainPitch)
{
  const float lookScale = CameraLook::EffectiveSensitivityScale();
  Xoffset *= this->MouseSensitivity * lookScale;
  Yoffset *= this->MouseSensitivity * lookScale;
  if (CameraLook::EffectiveInvertY())
  {
    Yoffset = -Yoffset;
  }

  this->Yaw += Xoffset;
  this->Pitch += Yoffset;

  if (constrainPitch)
  {
    if (this->Pitch > 89.0f)
    {
      this->Pitch = 89.0f;
    }
    if (this->Pitch < -89.0f)
    {
      this->Pitch = -89.0f;
    }
  }

  UpdateCameraVectors();
}

void UCamera::ApplyFpsZoomScroll(float Yoffset)
{
  if (this->Zoom >= 1.0f && this->Zoom <= 45.0f)
  {
    this->Zoom -= Yoffset;
  }
  if (this->Zoom <= 1.0f)
  {
    this->Zoom = 1.0f;
  }
  if (this->Zoom >= 45.0f)
  {
    this->Zoom = 45.0f;
  }
  UpdatePose();
}

void UCamera::UpdateCameraVectors()
{
  ComputeFpsCameraBasis(static_cast<float>(Yaw), static_cast<float>(Pitch),
                        Front, Right, Up, WorldUp);
  UpdatePose();
}

void UCamera::CycleFpsPerspective()
{
  Perspective = CycleCameraPerspective(Perspective);
  UpdatePose();
}

void UCamera::CyclePerspective() { GetViewController().CycleView(*this); }

void UCamera::SetProjectionMode(ProjectionMode mode)
{
  Mode = mode;
  if (IsIsometricProjection())
  {
    Perspective = CameraPerspective::ThirdPersonBack;
    AimYawDeg = Yaw;
    IsoOrbitYawDeg =
        -90.0f + 45.0f + static_cast<float>(IsoYawIndex) * 90.0f;
    ApplyIsometricOrientation();
  }
  UpdatePose();
}

void UCamera::SetOrthoSize(float value)
{
  OrthoSize = std::clamp(value, 4.0f, 256.0f);
  UpdatePose();
}

void UCamera::SetIsoYawIndex(int index)
{
  IsoYawIndex = ((index % 4) + 4) % 4;
  IsoOrbitYawDeg = -90.0f + 45.0f + static_cast<float>(IsoYawIndex) * 90.0f;
  if (IsIsometricProjection())
  {
    ApplyIsometricOrientation();
  }
  UpdatePose();
}

void UCamera::SetIsoPitchDeg(float degrees)
{
  IsoPitchDeg = std::clamp(degrees, 15.0f, 60.0f);
  if (IsIsometricProjection())
  {
    ApplyIsometricOrientation();
  }
  UpdatePose();
}

void UCamera::SetIsoViewPreset(IsoViewPreset preset)
{
  IsoBoomPreset = preset;
  UpdatePose();
}

float UCamera::GetIsoBoomDistance() const
{
  return IsoBoomDistanceForPreset(IsoBoomPreset);
}

void UCamera::SetAimYawDeg(float yaw_deg) { AimYawDeg = yaw_deg; }

void UCamera::AddAimYawDeg(float delta_deg) { AimYawDeg += delta_deg; }

void UCamera::SetIsoOrbitYawDeg(float yaw_deg)
{
  IsoOrbitYawDeg = yaw_deg;
  if (IsIsometricProjection())
  {
    ApplyIsometricOrientation();
  }
  else
  {
    UpdatePose();
  }
}

void UCamera::AddIsoOrbitYawDeg(float delta_deg)
{
  SetIsoOrbitYawDeg(IsoOrbitYawDeg + delta_deg);
}

void UCamera::SnapIsoCameraYaw(int delta_steps)
{
  GetViewController().SnapCameraYaw(*this, delta_steps);
}

void UCamera::ApplyIsometricOrientation()
{
  Yaw = IsoOrbitYawDeg;
  Pitch = -IsoPitchDeg;
  UpdateCameraVectors();
}

void UCamera::ApplyWorldViewSettings(const WorldViewSettings &settings)
{
  WorldViewSettings validated = settings;
  validated.Validate();
  Mode = ProjectionModeFromWorld(validated.Projection);
  OrthoSize = validated.OrthoSize;
  IsoYawIndex = validated.IsoYawIndex;
  IsoPitchDeg = validated.IsoPitchDeg;
  IsoBoomPreset = validated.IsoBoomPreset;
  if (IsIsometricProjection())
  {
    Perspective = CameraPerspective::ThirdPersonBack;
    AimYawDeg = Yaw;
    IsoOrbitYawDeg =
        -90.0f + 45.0f + static_cast<float>(IsoYawIndex) * 90.0f;
    ApplyIsometricOrientation();
  }
  else
  {
    UpdatePose();
  }
}

WorldViewSettings UCamera::CaptureWorldViewSettings() const
{
  WorldViewSettings settings;
  settings.Projection = WorldProjectionModeFromProjection(Mode);
  settings.OrthoSize = OrthoSize;
  settings.IsoYawIndex = IsoYawIndex;
  settings.IsoPitchDeg = IsoPitchDeg;
  settings.IsoBoomPreset = IsoBoomPreset;
  settings.Validate();
  return settings;
}

void UCamera::UpdatePose() { UpdatePoseWithSweep(nullptr, nullptr, 0.0f); }

void UCamera::UpdatePoseWithSweep(const void *sweepCtx,
                                  CameraBoomSweepFn sweepFn, float returnDt)
{
  const IUGameplayViewController &controller = GetViewController();
  const glm::vec3 desired = controller.ComputeCameraWorldPosition(*this);
  if (!CameraSafe || IsIsometricProjection() ||
      Perspective == CameraPerspective::FirstPerson)
  {
    RenderPosition = desired;
  }
  if (sweepFn && !IsIsometricProjection() &&
      Perspective != CameraPerspective::FirstPerson)
  {
    const float radius = CameraVolumeRadius(NearPlane, Fov, AspectRatio);
    const bool reset = !CameraSafe || ResolvedPerspective != Perspective ||
                       glm::distance(CameraPivot, Position) > 2.f;
    const glm::vec3 boom = desired - Position;
    auto sweep = [&](glm::vec3 a, glm::vec3 b)
    { return sweepFn(sweepCtx, a, b, radius); };
    auto safe = [&](glm::vec3 v) { return sweep(v, v) >= 1.f; };
    auto continuous = [&](glm::vec3 v)
    {
      return safe(v) && (reset || sweep(LastSafeCamera, v) >= 1.f) &&
             sweep(Position, v) >= 1.f;
    };
    const float allowed = sweep(Position, desired);
    glm::vec3 candidate = Position + boom * std::max(0.f, allowed - .001f);
    if (!reset)
    {
      const float distance = glm::distance(Position, candidate);
      const float previous = glm::distance(Position, LastSafeCamera);
      if (distance > previous)
      {
        candidate = Position +
                    glm::normalize(boom) *
                        glm::mix(previous, distance,
                                 1.f - std::exp(-returnDt / .067f));
      }
      const float path = sweep(LastSafeCamera, candidate);
      if (path < 1.f)
      {
        candidate = LastSafeCamera +
                    (candidate - LastSafeCamera) * std::max(0.f, path - .001f);
      }
      const float boomPath = sweep(Position, candidate);
      if (boomPath < 1.f)
      {
        candidate = Position +
                    (candidate - Position) * std::max(0.f, boomPath - .001f);
      }
      if (!continuous(candidate))
      {
        bool found = false;
        for (float t : {.125f, .25f, .5f, .75f, 1.f})
        {
          const glm::vec3 recovery = glm::mix(LastSafeCamera, CameraPivot, t);
          if (continuous(recovery))
          {
            candidate = recovery;
            found = true;
            break;
          }
        }
        if (!found && safe(LastSafeCamera))
        {
          candidate = LastSafeCamera;
        }
      }
    }
    if (!safe(candidate))
    {
      bool recovered = false;
      for (float d : {.05f, .1f, .2f, .35f, .5f})
      {
        for (const auto direction : {glm::vec3(0, 1, 0), glm::vec3(0, -1, 0),
                                     glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0),
                                     glm::vec3(0, 0, 1), glm::vec3(0, 0, -1)})
        {
          const auto test = Position + direction * d;
          if (safe(test) &&
              (reset || !safe(LastSafeCamera) ||
               sweep(LastSafeCamera, test) >= 1.f))
          {
            candidate = test;
            recovered = true;
            break;
          }
        }
        if (recovered)
        {
          break;
        }
      }
      if (!recovered && CameraSafe && safe(LastSafeCamera))
      {
        candidate = LastSafeCamera;
      }
    }
    if (safe(candidate))
    {
      LastSafeCamera = candidate;
      CameraSafe = true;
    }
    RenderPosition = CameraSafe ? LastSafeCamera : candidate;
    if (sweep(Position, RenderPosition) >= 1.f)
    {
      CameraPivot = Position;
    }
    ResolvedPerspective = Perspective;
  }
  else if (IsIsometricProjection() ||
           Perspective == CameraPerspective::FirstPerson)
  {
    CameraSafe = false;
  }

  const glm::vec3 camWorld = RenderPosition;
  glm::vec3 target = controller.ComputeLookTarget(*this);
  if (!IsIsometricProjection() &&
      Perspective == CameraPerspective::ThirdPersonFront)
  {
    target =
        glm::distance(camWorld, Position) > .01f ? Position : Position + Front;
  }
  const glm::vec3 up = IsIsometricProjection() ? WorldUp : Up;
  Pose = glm::lookAt(camWorld, target, up);

  if (Mode == ProjectionMode::OrthographicIsometric)
  {
    Projection = CameraLens::BuildIsometricOrtho(OrthoSize, AspectRatio,
                                                 NearPlane, FarPlane);
  }
  else
  {
    Fov = CameraLook::EffectiveFovDegrees();
    Projection =
        CameraLens::BuildPerspective(Fov, AspectRatio, NearPlane, FarPlane);
  }

  MvpMatrix = Projection * Pose;
}

void UCamera::ApplyMouseMoveLookAndRay(double xpos, double ypos,
                                       glm::vec3 &out_origin,
                                       glm::vec3 &out_dir)
{
  if (FirstMouseCoords)
  {
    LastMouseX = xpos;
    LastMouseY = ypos;
    FirstMouseCoords = false;
  }

  const double Xoffset = xpos - LastMouseX;
  const double Yoffset = LastMouseY - ypos;

  LastMouseX = xpos;
  LastMouseY = ypos;

  ApplyRelativeMouseMove(static_cast<float>(Xoffset),
                         static_cast<float>(Yoffset));
  if (IsIsometricProjection())
  {
    SetPointerScreenPos(static_cast<float>(xpos), static_cast<float>(ypos));
  }
  TryGetCenterViewRay(out_origin, out_dir);
}

void UCamera::ApplyPointerAimAndRay(double xpos, double ypos,
                                    glm::vec3 &out_origin, glm::vec3 &out_dir)
{
  SetPointerScreenPos(static_cast<float>(xpos), static_cast<float>(ypos));
  LastMouseX = xpos;
  LastMouseY = ypos;
  FirstMouseCoords = false;
  TryGetCenterViewRay(out_origin, out_dir);
}

void UCamera::ResetMouseMove(double xpos, double ypos)
{
  LastMouseX = xpos;
  LastMouseY = ypos;
  FirstMouseCoords = true;
  if (IsIsometricProjection())
  {
    SetPointerScreenPos(static_cast<float>(xpos), static_cast<float>(ypos));
  }
}

void UCamera::ApplyRelativeMouseMove(float Xoffset, float Yoffset)
{
  GetViewController().ApplyLookDelta(*this, Xoffset, Yoffset);
}

void UCamera::UpdateMouseScroll(double Xoffset, double Yoffset)
{
  (void)Xoffset;
  GetViewController().ApplyScroll(*this, static_cast<float>(Yoffset));
}

float UCamera::GetCameraCollisionRadius() const
{
  return CameraVolumeRadius(NearPlane, Fov, AspectRatio);
}

} // namespace cutum
