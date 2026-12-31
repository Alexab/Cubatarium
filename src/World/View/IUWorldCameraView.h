#pragma once

#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "World/View/WorldViewSettings.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>

namespace cutum
{

class UCamera;
class UCreatureLocomotionController;
class UViewEngine;
class UWorld;

/// Read-only snapshot of the viewer's pose and projection for World/Streaming/Mesh.
struct ViewerPose
{
  glm::vec3 Position{0.0f};
  glm::vec3 RenderPosition{0.0f};
  glm::vec3 Front{0.0f, 0.0f, -1.0f};
  float Yaw{0.0f};
  float Pitch{0.0f};
  glm::mat4 ViewMatrix{1.0f};
  glm::mat4 ProjectionMatrix{1.0f};
  bool Valid{false};
};

struct WorldCameraOrientation
{
  float YawDeg{0.0f};
  float PitchDeg{0.0f};
};

/// Abstract World-layer camera contract implemented by UCamera so World and
/// Creatures never depend on Render/Camera/Camera.h or Render/Engine/ViewEngine.h.
class IUWorldCameraView
{
public:
  virtual ~IUWorldCameraView() = default;

  virtual glm::vec3 GetPosition() const = 0;
  virtual glm::vec3 GetRenderPosition() const = 0;
  virtual glm::vec3 GetFront() const = 0;
  virtual float GetYaw() const = 0;
  virtual float GetPitch() const = 0;
  virtual glm::mat4 GetViewMatrix() const = 0;
  virtual glm::mat4 GetProjection() const = 0;

  ViewerPose CaptureViewerPose() const
  {
    return ViewerPose{GetPosition(),    GetRenderPosition(), GetFront(),
                      GetYaw(),         GetPitch(),          GetViewMatrix(),
                      GetProjection(),  true};
  }

  virtual void SetPositionFromWorld(const glm::vec3 &value) = 0;
  virtual void SetPositionRiderCarry(const glm::vec3 &value) = 0;
  virtual void SetOrientation(float yaw, float pitch) = 0;
  virtual void ApplyWorldViewSettings(const WorldViewSettings &settings) = 0;
  virtual WorldViewSettings CaptureWorldViewSettings() const = 0;

  virtual bool IsIsometricProjection() const = 0;
  virtual bool IsThirdPersonPerspective() const = 0;
  virtual int GetViewportWidth() const = 0;
  virtual int GetViewportHeight() const = 0;
  virtual bool TryGetCenterViewRay(glm::vec3 &out_origin,
                                   glm::vec3 &out_dir) const = 0;

  virtual bool GetFreeMove() const = 0;
  virtual void SetFreeMove(bool value) = 0;
  virtual bool HasAnchoredFeet() const = 0;
  virtual PlayerCapsule GetPlayerCapsule() const = 0;
  virtual float GetDeltaTime() const = 0;
  virtual float GetStanceBlend() const = 0;
  virtual float GetLandingDamage() const = 0;
  virtual float GetPhysicsAccumulatorSec() const = 0;
  virtual int GetLastPhysicsSubsteps() const = 0;

  virtual double GetLastGroundSupportMs() const = 0;
  virtual double GetLastLocomotionMs() const = 0;
  virtual double GetLastHorizMoveMs() const = 0;
  virtual double GetLastMoveRequestedXz() const = 0;
  virtual double GetLastMoveAppliedXz() const = 0;
  virtual int GetLastMoveAttemptSubsteps() const = 0;
  virtual int GetLastMoveBlockedSubsteps() const = 0;
  virtual int GetLastMoveBlockedXSubsteps() const = 0;
  virtual int GetLastMoveBlockedZSubsteps() const = 0;
  virtual int GetLastFlightGroundContacts() const = 0;
  virtual bool GetLastFreeMoveAtStart() const = 0;

  virtual bool DoMovement(const UWorld *world) = 0;
  virtual void ResolveRenderCamera(const UWorld &world, float dt) = 0;
  virtual void ResetVerticalPhysics() = 0;
  virtual void SuspendFallThroughUnloadedChunks() = 0;
  virtual void
  ApplyCreatureLocomotion(const CreatureLocomotionCapabilities &caps,
                          const CreatureBoundsProfile &bounds,
                          float eyeHeight) = 0;
  virtual const UCreatureLocomotionController &
  GetLocomotionController() const = 0;
  virtual UCreatureLocomotionController &GetLocomotionController() = 0;
  virtual CreatureInput GetMovementInput() const = 0;
  virtual WorldCameraOrientation ResolveWorldViewOrientation() const = 0;
};

/// Abstract provider implemented by UViewEngine so WorldViewBinding and
/// diagnostics do not include Render/Engine/ViewEngine.h.
class IUViewCameraProvider
{
public:
  virtual ~IUViewCameraProvider() = default;

  virtual std::shared_ptr<IUWorldCameraView> GetActiveCameraView() const = 0;
  virtual std::shared_ptr<IUWorldCameraView>
  GetCameraView(size_t index) const = 0;
  virtual std::shared_ptr<UCamera> GetConcreteCamera(size_t index) const = 0;
  virtual size_t CreateUserCameraAt(const glm::vec3 &spawnEye) = 0;
  virtual bool SetActiveCamera(size_t index) = 0;
  virtual uint64_t GetDurationUpdateMks() const = 0;
};

std::shared_ptr<IUViewCameraProvider>
AsViewCameraProvider(const std::shared_ptr<UViewEngine> &engine);

} // namespace cutum
