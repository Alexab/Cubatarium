#pragma once

#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Player/PlayerController.h"
#include "Game/Survival/PlayerMovementSafety.h"

#include <chrono>
#include <glm/glm.hpp>
#include <map>

namespace cutum
{

class UCamera;
class UWorld;

/// Owns player avatar movement, locomotion, fall-damage tracking, step-up
/// interpolation and keyboard input state separated out of Render/Camera/UCamera.
class UPlayerAvatarController
{
public:
  UPlayerAvatarController();

  static constexpr float kFixedPhysicsDt = 1.0f / 60.0f;
  static constexpr float kMaxFrameDelta = 0.25f;
  static constexpr int kMaxPhysicsSubsteps = 12;
  static constexpr float kStepUpTriggerDistance = 0.36f;
  static constexpr float kStepUpIntentRetainSec = 0.3f;
  static constexpr float kStepUpAnimDuration = 0.14f;

  struct StepUpAnimation
  {
    bool Active{false};
    glm::vec3 StartPos{0.0f};
    glm::vec3 TargetPos{0.0f};
    float Elapsed{0.0f};
  };

  void InitLocomotionCollisionProfile();
  void SyncFreeMoveFromController();
  void OnExternalPositionSet();

  bool IsShiftDown() const;
  void ClearShiftKeyState();
  PlayerInput BuildPlayerInput(bool spaceJustPressed) const;
  bool ConsumeSpacePressedThisFrame();

  glm::vec3 ComputeHorizontalShift(const UCamera &camera, float deltaTime) const;
  void UpdateMoveIntentFromKeys(const UCamera &camera);
  glm::vec3 GetMoveIntentDir(const UCamera &camera) const;
  void RecordHorizontalMovement(const glm::vec3 &requested,
                                const glm::vec3 &applied);

  bool TickStepUpAnimation(UCamera &camera, const UWorld *world, float dt);
  bool ApplyHorizontalMovement(UCamera &camera, const UWorld *world,
                               float deltaTime);
  void ProcessKeyboard(UCamera &camera, const UWorld *world, int direction,
                       float deltaTime, const PlayerCapsule &collisionCap);
  bool DoMovement(UCamera &camera, const UWorld *world);

  PlayerController Locomotion;
  PlayerMovementSafety::FallTracker Fall;
  float LandingDamage{0.0f};

  bool FreeMove{false};
  bool PlanarFreeMoveForward{false};
  float MovementSpeed{3.0f};

  std::map<size_t, bool> KeysStatus;
  float DeltaTime{0.0f};
  std::chrono::time_point<std::chrono::steady_clock> LastFrame;

  glm::vec3 LastMoveIntentDir{0.0f, 0.0f, -1.0f};
  bool LastMoveIntentValid{false};
  std::chrono::steady_clock::time_point LastMoveIntentTime{};
  StepUpAnimation StepUpAnim;

  bool SprintActive{false};
  bool SpacePressedThisFrame{false};

  float PhysicsAccumulator{0.0f};
  int LastPhysicsSubsteps{0};
  double LastGroundSupportMs{0.0};
  double LastLocomotionMs{0.0};
  double LastHorizMoveMs{0.0};
  double LastMoveRequestedXz{0.0};
  double LastMoveAppliedXz{0.0};
  int LastMoveAttemptSubsteps{0};
  int LastMoveBlockedSubsteps{0};
  int LastMoveBlockedXSubsteps{0};
  int LastMoveBlockedZSubsteps{0};
  int LastFlightGroundContacts{0};
  bool LastFreeMoveAtStart{false};
  mutable bool FatigueSprintBlocked{false};
};

} // namespace cutum
