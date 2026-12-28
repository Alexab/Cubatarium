#ifndef CAMERA_H
#define CAMERA_H

#include <memory>

#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Render/Camera/CameraPerspective.h"
#include "Render/Camera/CameraView.h"
#include "Render/Camera/Control/IUGameplayViewController.h"
#include "Render/Camera/PositionAssignmentAudit.h"
#include "Render/Camera/ProjectionMode.h"
#include "World/View/IUWorldCameraView.h"
#include "World/View/IsoViewPreset.h"
#include "World/View/WorldViewSettings.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace cutum
{

class UCreatureLocomotionController;
class UPlayerAvatarController;
class UViewEngine;
class UWorld;

const float YAW = -90.0f;
const float PITCH = 0.0f;
const float SPEED = 3.0f;
const float SENSITIVTY = 0.25f;
const float ZOOM = 45.0f;

enum Camera_Movement
{
  FORWARD,
  BACKWARD,
  LEFT,
  RIGHT,
  UP,
  DOWN
};

class UCamera : public IUWorldCameraView
{
public:
  UCamera();
  UCamera(const UCamera &other);
  UCamera &operator=(const UCamera &other);
  UCamera(UCamera &&other) noexcept;
  UCamera &operator=(UCamera &&other) noexcept;
  ~UCamera() override;

  UCamera(glm::vec3 position, glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f),
          float yaw = YAW, float pitch = PITCH);
  UCamera(float posX, float posY, float posZ, float upX, float upY, float upZ,
          float yaw, float pitch);

  /// Eye world position (not Render camera position in 3rd person).
  glm::vec3 GetPosition() const override;
  glm::vec3 GetRenderPosition() const override { return RenderPosition; }
  bool ShouldHideLocalBody() const
  {
    return !IsIsometricProjection() &&
           Perspective != CameraPerspective::FirstPerson &&
           glm::distance(RenderPosition, Position) < .65f;
  }
  void ResolveRenderCamera(const UWorld &world, float dt) override;
  float GetCameraCollisionRadius() const;
  void SetPosition(
      const glm::vec3 &value,
      PositionAssignmentAudit::Origin origin =
          PositionAssignmentAudit::Origin::Other);
  void SetPositionFromWorld(const glm::vec3 &value) override
  {
    SetPosition(value, PositionAssignmentAudit::Origin::Other);
  }
  void SetPositionRiderCarry(const glm::vec3 &value) override
  {
    SetPosition(value, PositionAssignmentAudit::Origin::RiderCarry);
  }
  uint64_t GetExternalPositionAssignmentCount() const
  {
    return PositionAssignmentAudit_.Count();
  }
  uint64_t GetRiderCarryPositionAssignmentCount() const
  {
    return PositionAssignmentAudit_.RiderCarryCount();
  }
  uint64_t GetViewpointPositionAssignmentCount() const
  {
    return PositionAssignmentAudit_.ViewpointCount();
  }
  float GetYaw() const override;
  float GetPitch() const override;
  void SetOrientation(float yaw, float pitch) override;
  glm::vec3 GetFront() const override;
  glm::vec3 GetRight() const;
  glm::vec3 GetUp() const;
  glm::vec3 GetWorldUp() const;
  float GetMouseSensitivity() const { return MouseSensitivity; }
  float GetThirdPersonDistance() const { return ThirdPersonDistance; }
  float GetThirdPersonHeight() const { return ThirdPersonHeight; }

  glm::mat4 GetPose() const;
  glm::mat4 GetProjection() const override;
  CameraLensSnapshot GetPerspectiveLens() const
  {
    return {Fov, AspectRatio, NearPlane, FarPlane};
  }
  glm::mat4 GetViewMatrix() const override;
  glm::mat4 GetMvpMatrix() const;

  const IUGameplayViewController &GetViewController() const;
  CreatureViewOrientation ResolveCreatureViewOrientation() const;
  WorldCameraOrientation ResolveWorldViewOrientation() const override;

  bool GetFreeMove() const override;
  double GetLastMoveRequestedXz() const override;
  double GetLastMoveAppliedXz() const override;
  int GetLastMoveAttemptSubsteps() const override;
  int GetLastMoveBlockedSubsteps() const override;
  int GetLastMoveBlockedXSubsteps() const override;
  int GetLastMoveBlockedZSubsteps() const override;
  int GetLastFlightGroundContacts() const override;
  bool GetLastFreeMoveAtStart() const override;
  void SetFreeMove(bool value) override;
  void SetPlanarFreeMoveForward(bool value);

  bool TryToggleFlightOnDoubleSpace();
  bool OnSpacePressed();

  void SetViewEngine(UViewEngine *view_engine);
  void SetAspectRatio(float value);
  void SetViewportSize(int width, int height);
  int GetViewportWidth() const override { return ViewportWidth; }
  int GetViewportHeight() const override { return ViewportHeight; }
  bool TryGetCenterViewRay(glm::vec3 &out_origin,
                           glm::vec3 &out_dir) const override;
  bool TryGetViewRayAtScreen(float screen_x, float screen_y,
                             glm::vec3 &out_origin, glm::vec3 &out_dir) const;
  void SetPointerScreenPos(float screen_x, float screen_y);
  bool HasPointerScreenPos() const { return PointerScreenValid; }
  float GetPointerScreenX() const { return PointerScreenX; }
  float GetPointerScreenY() const { return PointerScreenY; }
  void RotateIsoYaw(int delta_steps);

  bool DoMovement(const UWorld *world) override;
  void ResetVerticalPhysics() override;
  void SuspendFallThroughUnloadedChunks() override;
  void ApplyCreatureLocomotion(const CreatureLocomotionCapabilities &caps,
                               const CreatureBoundsProfile &bounds,
                               float eyeHeight) override;

  PlayerCapsule GetPlayerCapsule() const override;
  float GetAnchoredFeetY() const;
  bool HasAnchoredFeet() const override;
  float GetStanceBlend() const override;
  bool IsCrouching() const;
  float GetDeltaTime() const override;
  int GetLastPhysicsSubsteps() const override;
  float GetPhysicsAccumulatorSec() const override;
  bool IsOnGround() const;
  float GetLandingDamage() const override;
  const UCreatureLocomotionController &GetLocomotionController() const override;
  UCreatureLocomotionController &GetLocomotionController() override;
  bool IsStepUpAnimationActive() const;

  CameraPerspective GetPerspective() const { return Perspective; }
  bool IsThirdPersonPerspective() const override
  {
    return Perspective != CameraPerspective::FirstPerson;
  }
  void CyclePerspective();
  void CycleFpsPerspective();
  void ApplyFpsLookDelta(float x_offset, float y_offset,
                         bool constrain_pitch = true);
  void ApplyFpsZoomScroll(float y_offset);

  ProjectionMode GetProjectionMode() const { return Mode; }
  void SetProjectionMode(ProjectionMode mode);
  float GetOrthoSize() const { return OrthoSize; }
  void SetOrthoSize(float value);
  int GetIsoYawIndex() const { return IsoYawIndex; }
  void SetIsoYawIndex(int index);
  float GetIsoPitchDeg() const { return IsoPitchDeg; }
  void SetIsoPitchDeg(float degrees);
  IsoViewPreset GetIsoViewPreset() const { return IsoBoomPreset; }
  void SetIsoViewPreset(IsoViewPreset preset);
  float GetIsoBoomDistance() const;
  float GetAimYawDeg() const { return AimYawDeg; }
  void SetAimYawDeg(float yaw_deg);
  void AddAimYawDeg(float delta_deg);
  float GetIsoOrbitYawDeg() const { return IsoOrbitYawDeg; }
  void SetIsoOrbitYawDeg(float yaw_deg);
  void AddIsoOrbitYawDeg(float delta_deg);
  void ApplyWorldViewSettings(const WorldViewSettings &settings) override;
  WorldViewSettings CaptureWorldViewSettings() const override;
  bool IsIsometricProjection() const override
  {
    return Mode == ProjectionMode::OrthographicIsometric;
  }

  void UpdateKeyStatus(size_t key_index, bool is_pressed);
  void ResetAllKeyStatus();
  void UpdateFrameTime();
  void UpdateMouseMove(std::shared_ptr<UWorld> world, double xpos, double ypos);
  void UpdatePointerAim(std::shared_ptr<UWorld> world, double xpos,
                        double ypos);
  void ResetMouseMove(double xpos, double ypos);
  void ApplyRelativeMouseMove(float Xoffset, float Yoffset);
  void UpdateMouseScroll(double Xoffset, double Yoffset);
  void SnapIsoCameraYaw(int delta_steps);

  void ClearShiftKeyState();
  void SetSprintActive(bool active);
  CreatureInput GetMovementInput() const override;
  /// One-shot jump edge for fixed-step substeps (Unity FixedInputEvent).
  bool ConsumeSpacePressedThisFrame();

  double GetLastGroundSupportMs() const override;
  double GetLastLocomotionMs() const override;
  double GetLastHorizMoveMs() const override;

  /// Internal hooks used by UPlayerAvatarController without coupling
  /// Render/Camera to World.h.
  void SetPositionInternal(const glm::vec3 &value) { Position = value; }
  void UpdatePose();
  void UpdatePoseWithSweep(const void *sweepCtx, CameraBoomSweepFn sweepFn,
                           float returnDt);

private:
  void NotifyAvatarExternalPositionSet();
  glm::vec3 GetAvatarMoveIntentDir() const;
  void ApplyMouseMoveLookAndRay(double xpos, double ypos,
                                glm::vec3 &out_origin, glm::vec3 &out_dir);
  void ApplyPointerAimAndRay(double xpos, double ypos, glm::vec3 &out_origin,
                             glm::vec3 &out_dir);
  void ApplyIsometricOrientation();
  void UpdateCameraVectors();

  PositionAssignmentAudit PositionAssignmentAudit_;

  float Fov{90.0f};
  float AspectRatio{1.3f};
  float NearPlane{0.1f};
  float FarPlane{512.0f};
  ProjectionMode Mode{ProjectionMode::Perspective};
  float OrthoSize{24.0f};
  int IsoYawIndex{0};
  float IsoPitchDeg{35.264f};
  IsoViewPreset IsoBoomPreset{IsoViewPreset::Standard};
  float AimYawDeg{YAW};
  float IsoOrbitYawDeg{-45.0f};
  int ViewportWidth{0};
  int ViewportHeight{0};

  glm::vec3 Position{0.0f};
  glm::vec3 RenderPosition{0.0f};
  glm::vec3 LastSafeCamera{0.0f};
  glm::vec3 CameraPivot{0.0f};
  bool CameraSafe{false};
  CameraPerspective ResolvedPerspective{CameraPerspective::FirstPerson};
  glm::vec3 Front{0.0f, 0.0f, -1.0f};
  glm::vec3 Up{0.0f, 1.0f, 0.0f};
  glm::vec3 Right{1.0f, 0.0f, 0.0f};
  glm::vec3 WorldUp{0.0f, 1.0f, 0.0f};

  float Yaw{0.0f};
  float Pitch{0.0f};
  float MouseSensitivity{SENSITIVTY};
  float Zoom{ZOOM};

  glm::mat4 Pose{1.0f};
  glm::mat4 Projection{1.0f};
  glm::mat4 MvpMatrix{1.0f};

  UViewEngine *ViewEngineInstance{nullptr};

  double LastMouseX{0.0};
  double LastMouseY{0.0};
  bool FirstMouseCoords{true};
  float PointerScreenX{0.0f};
  float PointerScreenY{0.0f};
  bool PointerScreenValid{false};

  CameraPerspective Perspective{CameraPerspective::FirstPerson};
  float ThirdPersonDistance{4.0f};
  float ThirdPersonHeight{0.5f};

  std::unique_ptr<UPlayerAvatarController> Avatar;
};

} // namespace cutum
#endif
