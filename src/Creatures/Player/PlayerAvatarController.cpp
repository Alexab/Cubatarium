#include "Creatures/Player/PlayerAvatarController.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Influence/StatusEffectSystem.h"

#include "Core/Diagnostics/DiagnosticCameraStep.h"
#include "Creatures/Locomotion/CreatureMotor.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/Control/IUGameplayViewController.h"
#include "World/Core/World.h"
#include "World/Streaming/PhysicsStepPolicy.h"
#include "World/View/WorldCameraSweep.h"

#include <algorithm>
#include <cmath>
#if defined(__ANDROID__)
#include "Core/Platform/GlfwKeyCompat.h"
#else
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif

namespace cutum
{

namespace
{

float DegreesToRadians(float degrees)
{
  return static_cast<float>(degrees * 0.01745329251994329576923690768489);
}

float WorldCameraBoomSweepBridge(const void *context, glm::vec3 start,
                                 glm::vec3 end, float radius)
{
  const auto *world = static_cast<const UWorld *>(context);
  return world ? SweepCameraVolume(*world, start, end, radius) : 1.0f;
}

} // namespace

UPlayerAvatarController::UPlayerAvatarController()
    : LastFrame(std::chrono::steady_clock::now())
{
  InitLocomotionCollisionProfile();
}

void UPlayerAvatarController::InitLocomotionCollisionProfile()
{
  const PlayerCapsule stand = PlayerCapsule::Standing();
  Locomotion.SetCollisionProfile(
      glm::vec3(stand.halfWidth * 2.0f, stand.height, stand.halfWidth * 2.0f),
      stand.eyeHeight);
}

void UPlayerAvatarController::SyncFreeMoveFromController()
{
  FreeMove = Locomotion.GetMode() == PlayerMovementMode::Flying;
}

void UPlayerAvatarController::OnExternalPositionSet() { Fall.Reset(); }

bool UPlayerAvatarController::IsShiftDown() const
{
  const auto pressed = [](const std::map<size_t, bool> &keys, size_t code)
  {
    const auto it = keys.find(code);
    return it != keys.end() && it->second;
  };
  return pressed(KeysStatus, GLFW_KEY_LEFT_SHIFT) ||
         pressed(KeysStatus, GLFW_KEY_RIGHT_SHIFT);
}

void UPlayerAvatarController::ClearShiftKeyState()
{
  KeysStatus[GLFW_KEY_LEFT_SHIFT] = false;
  KeysStatus[GLFW_KEY_RIGHT_SHIFT] = false;
}

bool UPlayerAvatarController::ConsumeSpacePressedThisFrame()
{
  const bool pressed = SpacePressedThisFrame;
  SpacePressedThisFrame = false;
  return pressed;
}

PlayerInput
UPlayerAvatarController::BuildPlayerInput(bool spaceJustPressed) const
{
  PlayerInput input;
  const auto keyDown = [this](size_t key)
  {
    const auto it = KeysStatus.find(key);
    return it != KeysStatus.end() && it->second;
  };
  input.MoveForward = keyDown(GLFW_KEY_W);
  input.MoveBack = keyDown(GLFW_KEY_S);
  input.MoveLeft = keyDown(GLFW_KEY_A);
  input.MoveRight = keyDown(GLFW_KEY_D);
  input.jumpHeld = keyDown(GLFW_KEY_SPACE);
  input.jumpPressed = spaceJustPressed;
  input.crouchHeld = IsShiftDown();
  input.sprintHeld = SprintActive || keyDown(GLFW_KEY_LEFT_CONTROL) ||
                     keyDown(GLFW_KEY_RIGHT_CONTROL);
  return input;
}

glm::vec3 UPlayerAvatarController::ComputeHorizontalShift(const UCamera &camera,
                                                          float deltaTime) const
{
  const PlayerInput input = BuildPlayerInput(false);
  const bool moving = input.MoveForward || input.MoveBack || input.MoveLeft ||
                      input.MoveRight;
  if (!moving)
  {
    return glm::vec3(0.0f);
  }
  const float velocity = Locomotion.ResolveHorizontalSpeed(input) * deltaTime;
  const glm::vec3 intent = GetMoveIntentDir(camera);
  if (glm::dot(intent, intent) < 1e-10f)
  {
    return glm::vec3(0.0f);
  }
  return intent * velocity;
}

void UPlayerAvatarController::UpdateMoveIntentFromKeys(const UCamera &camera)
{
  const PlayerInput input = BuildPlayerInput(false);
  const bool moving = input.MoveForward || input.MoveBack || input.MoveLeft ||
                      input.MoveRight;
  if (!moving)
  {
    return;
  }
  float forward = 0.0f;
  float rightward = 0.0f;
  if (input.MoveForward)
  {
    forward += 1.0f;
  }
  if (input.MoveBack)
  {
    forward -= 1.0f;
  }
  if (input.MoveLeft)
  {
    rightward -= 1.0f;
  }
  if (input.MoveRight)
  {
    rightward += 1.0f;
  }
  glm::vec3 shift =
      camera.GetViewController().ProjectMoveIntent(camera, forward, rightward);
  shift.y = 0.0f;
  if (glm::dot(shift, shift) < 1e-10f)
  {
    return;
  }
  LastMoveIntentDir = shift / std::sqrt(glm::dot(shift, shift));
  LastMoveIntentValid = true;
  LastMoveIntentTime = std::chrono::steady_clock::now();
}

glm::vec3 UPlayerAvatarController::GetMoveIntentDir(const UCamera &camera) const
{
  auto keyDown = [this](size_t key)
  {
    const auto it = KeysStatus.find(key);
    return it != KeysStatus.end() && it->second;
  };
  float forward = 0.0f;
  float rightward = 0.0f;
  if (keyDown(GLFW_KEY_W))
  {
    forward += 1.0f;
  }
  if (keyDown(GLFW_KEY_S))
  {
    forward -= 1.0f;
  }
  if (keyDown(GLFW_KEY_A))
  {
    rightward -= 1.0f;
  }
  if (keyDown(GLFW_KEY_D))
  {
    rightward += 1.0f;
  }

  glm::vec3 shift = glm::vec3(0.0f);
  if (forward != 0.0f || rightward != 0.0f)
  {
    shift =
        camera.GetViewController().ProjectMoveIntent(camera, forward, rightward);
  }

  if (glm::dot(shift, shift) > 1e-10f)
  {
    return shift;
  }
  if (LastMoveIntentValid)
  {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - LastMoveIntentTime)
                        .count();
    if (ms >= 0 &&
        ms < static_cast<long long>(kStepUpIntentRetainSec * 1000.0f))
    {
      return LastMoveIntentDir;
    }
  }
  return glm::vec3(0.0f);
}

void UPlayerAvatarController::RecordHorizontalMovement(
    const glm::vec3 &requested, const glm::vec3 &applied)
{
  const glm::vec2 requested_xz(requested.x, requested.z);
  const glm::vec2 applied_xz(applied.x, applied.z);
  const float requested_len = glm::length(requested_xz);
  if (requested_len <= 1e-6)
  {
    return;
  }

  LastMoveRequestedXz += requested_len;
  LastMoveAppliedXz += glm::dot(applied_xz, requested_xz / requested_len);
  ++LastMoveAttemptSubsteps;
  bool blocked = false;
  constexpr float kBlockedMoveEpsilon = 0.001f;
  const float applied_along_x =
      applied.x * (requested.x > 0.0f ? 1.0f : -1.0f);
  const float applied_along_z =
      applied.z * (requested.z > 0.0f ? 1.0f : -1.0f);
  if (std::abs(requested.x) > 1e-6f &&
      applied_along_x + kBlockedMoveEpsilon < std::abs(requested.x))
  {
    ++LastMoveBlockedXSubsteps;
    blocked = true;
  }
  if (std::abs(requested.z) > 1e-6f &&
      applied_along_z + kBlockedMoveEpsilon < std::abs(requested.z))
  {
    ++LastMoveBlockedZSubsteps;
    blocked = true;
  }
  if (blocked)
  {
    ++LastMoveBlockedSubsteps;
  }
}

bool UPlayerAvatarController::TickStepUpAnimation(UCamera &camera,
                                                  const UWorld *world, float dt)
{
  if (!StepUpAnim.Active)
  {
    return false;
  }

  StepUpAnim.Elapsed += dt;
  float t = StepUpAnim.Elapsed / kStepUpAnimDuration;
  if (t >= 1.0f)
  {
    camera.SetPositionInternal(StepUpAnim.TargetPos);
    StepUpAnim.Active = false;
    Locomotion.SyncAfterStepLanding(camera.GetPosition(), world);
    camera.UpdatePose();
    return true;
  }

  t = std::min(1.0f, t);
  const float ease = 1.0f - (1.0f - t) * (1.0f - t);
  const float arc = std::sin(t * 3.14159265f) * 0.14f;
  glm::vec3 desired =
      StepUpAnim.StartPos + (StepUpAnim.TargetPos - StepUpAnim.StartPos) * ease;
  desired.y += arc;
  camera.SetPositionInternal(desired);
  camera.UpdatePose();
  return true;
}

bool UPlayerAvatarController::ApplyHorizontalMovement(UCamera &camera,
                                                      const UWorld *world,
                                                      float deltaTime)
{
  if (TickStepUpAnimation(camera, world, deltaTime))
  {
    return true;
  }

  UpdateMoveIntentFromKeys(camera);

  PlayerInput stepInput = BuildPlayerInput(false);
  float statusSpeedMul = 1.0f;
  if (world)
  {
    if (const UCreature *controlled = world->GetControlledCreature())
    {
      statusSpeedMul = StatusEffectSystem::GetMoveSpeedMultiplier(*controlled);
      if (world->GetGameMode() == WorldGameMode::Survival)
      {
        const float fatigue = controlled->GetVitals().fatigue;
        if (fatigue >= 98.0f)
        {
          FatigueSprintBlocked = true;
        }
        else if (fatigue <= 80.0f)
        {
          FatigueSprintBlocked = false;
        }
        stepInput.allowSprint = !FatigueSprintBlocked;
      }
      else
      {
        FatigueSprintBlocked = false;
      }
    }
  }
  const bool moving = stepInput.MoveForward || stepInput.MoveBack ||
                      stepInput.MoveLeft || stepInput.MoveRight;
  glm::vec3 wish(0.0f);
  float speed = 0.0f;
  if (moving)
  {
    wish = GetMoveIntentDir(camera);
    speed = Locomotion.ResolveHorizontalSpeed(stepInput) * statusSpeedMul;
  }

  const glm::vec3 requested(wish.x * speed * deltaTime, 0.0f,
                            wish.z * speed * deltaTime);
  const glm::vec3 start = camera.GetPosition();

  const CreatureMotorHorizontalResult motor = ApplyCreatureMotorHorizontal(
      *world, start, Locomotion, wish, speed, deltaTime,
      world->GetMovementCollisionSkipId(), world->IsStepUpEnabled(),
      stepInput.jumpHeld, false);

  bool stepped = false;
  if (motor.wantsStepUpAnim)
  {
    StepUpAnim.Active = true;
    StepUpAnim.StartPos = motor.stepUpStart;
    StepUpAnim.TargetPos = motor.stepUpTarget;
    StepUpAnim.Elapsed = 0.0f;
    stepped = true;
    TickStepUpAnimation(camera, world, deltaTime);
  }
  else
  {
    glm::vec3 nextPos = motor.eyePos;
    if (moving && PlayerMovementSafety::ProtectEdge(
                      world->GetGameMode(), stepInput.crouchHeld,
                      Locomotion.IsOnGround(), Locomotion.IsSwimming(),
                      Locomotion.GetMountSupportId() != 0))
    {
      const auto cap = camera.GetPlayerCapsule();
      nextPos = PlayerMovementSafety::KeepSupport(
          start, nextPos, [&](const glm::vec3 &eye)
          {
            return world->HasGroundSupport(eye, cap) &&
                   !world->CheckCollision(eye, cap,
                                          world->GetMovementCollisionSkipId());
          });
    }
    camera.SetPositionInternal(nextPos);
  }
  if (!motor.wantsStepUpAnim)
  {
    RecordHorizontalMovement(requested, camera.GetPosition() - start);
  }
  camera.UpdatePose();
  return motor.moved || stepped;
}

void UPlayerAvatarController::ProcessKeyboard(
    UCamera &camera, const UWorld *world, int direction, float deltaTime,
    const PlayerCapsule &collisionCap)
{
  const PlayerInput input = BuildPlayerInput(false);
  float speed = Locomotion.ResolveHorizontalSpeed(input);
  if (world)
  {
    const float clamp = world->GetPhysicsTelemetry().StreamSpeedClampScale;
    if (clamp > 0.0f && clamp < 1.0f)
    {
      speed *= clamp;
    }
  }
  const float velocity = speed * deltaTime;
  glm::vec3 shift(0.0f);
  const glm::vec3 horizontal_forward(
      std::cos(DegreesToRadians(camera.GetYaw())), 0.0f,
      std::sin(DegreesToRadians(camera.GetYaw())));
  const glm::vec3 forward =
      FreeMove && !PlanarFreeMoveForward ? camera.GetFront()
                                         : horizontal_forward;

  if (direction == FORWARD)
  {
    shift += forward * velocity;
  }
  else if (direction == BACKWARD)
  {
    shift -= forward * velocity;
  }
  else if (direction == LEFT)
  {
    shift -= camera.GetRight() * velocity;
  }
  else if (direction == RIGHT)
  {
    shift += camera.GetRight() * velocity;
  }
  else if (direction == UP)
  {
    shift += camera.GetUp() * velocity;
  }
  else if (direction == DOWN)
  {
    shift -= camera.GetUp() * velocity;
  }

  if (glm::dot(shift, shift) < 1e-10f)
  {
    return;
  }

  const glm::vec3 start = camera.GetPosition();
  if (world)
  {
    glm::vec3 newPos = world->ResolveMovement(
        start, shift, collisionCap, world->GetMovementCollisionSkipId());
    camera.SetPositionInternal(newPos);
  }
  else
  {
    camera.SetPositionInternal(start + shift);
  }
  RecordHorizontalMovement(shift, camera.GetPosition() - start);
  camera.UpdatePose();
}

bool UPlayerAvatarController::DoMovement(UCamera &camera, const UWorld *world)
{
  LandingDamage = 0.f;
  LastMoveRequestedXz = 0.0;
  LastMoveAppliedXz = 0.0;
  LastMoveAttemptSubsteps = 0;
  LastMoveBlockedSubsteps = 0;
  LastMoveBlockedXSubsteps = 0;
  LastMoveBlockedZSubsteps = 0;
  LastFlightGroundContacts = 0;
  LastFreeMoveAtStart = false;
  const float frameDt = std::min(static_cast<float>(DeltaTime), kMaxFrameDelta);
  const PlayerCapsule flightCap = PlayerCapsule::Standing();
  const bool freeMoveNow = Locomotion.GetMode() == PlayerMovementMode::Flying;
  if (!freeMoveNow && Locomotion.ConsumeClearShiftRequest())
  {
    ClearShiftKeyState();
  }
  const PlayerInput input = BuildPlayerInput(ConsumeSpacePressedThisFrame());

  bool is_moved(false);
  SyncFreeMoveFromController();
  LastFreeMoveAtStart = FreeMove;
  LastPhysicsSubsteps = 0;
  LastGroundSupportMs = 0.0;
  LastLocomotionMs = 0.0;
  LastHorizMoveMs = 0.0;
  int substep_cap = kMaxPhysicsSubsteps;
  if (world)
  {
    const PhysicsTelemetry &phys = world->GetPhysicsTelemetry();
    substep_cap = std::min(kMaxPhysicsSubsteps,
                           PlayerPhysicsSubstepCap(IsStreamingPhysicsRed(
                               phys.PhaseBudgetOver != 0,
                               phys.FocusMissingMesh != 0,
                               world->GetWallFrameDelta() * 1000.0)));
  }

  if (FreeMove)
  {
    Fall.Reset();
    PhysicsAccumulator += frameDt;
    while (PhysicsAccumulator >= kFixedPhysicsDt &&
           LastPhysicsSubsteps < substep_cap)
    {
      PhysicsAccumulator -= kFixedPhysicsDt;
      ++LastPhysicsSubsteps;
      const float dt = kFixedPhysicsDt;
      const auto tgs0 = std::chrono::high_resolution_clock::now();
      const bool groundedInFlight =
          world && !world->IsPlayerDead() &&
          world->HasGroundSupport(camera.GetPosition(), flightCap);
      LastGroundSupportMs += std::chrono::duration<double, std::milli>(
                                 std::chrono::high_resolution_clock::now() -
                                 tgs0)
                                 .count();
      if (groundedInFlight)
      {
        ++LastFlightGroundContacts;
        if (IsShiftDown())
        {
          ClearShiftKeyState();
        }
        glm::vec3 pos = camera.GetPosition();
        Locomotion.OnLandedFromFlight(world, pos, false);
        camera.SetPositionInternal(pos);
        SyncFreeMoveFromController();
        break;
      }
      if (KeysStatus[GLFW_KEY_W])
      {
        ProcessKeyboard(camera, world, FORWARD, dt, flightCap);
        is_moved = true;
      }
      if (KeysStatus[GLFW_KEY_S])
      {
        ProcessKeyboard(camera, world, BACKWARD, dt, flightCap);
        is_moved = true;
      }
      if (KeysStatus[GLFW_KEY_A])
      {
        ProcessKeyboard(camera, world, LEFT, dt, flightCap);
        is_moved = true;
      }
      if (KeysStatus[GLFW_KEY_D])
      {
        ProcessKeyboard(camera, world, RIGHT, dt, flightCap);
        is_moved = true;
      }
      if (KeysStatus[GLFW_KEY_SPACE])
      {
        ProcessKeyboard(camera, world, UP, dt, flightCap);
        is_moved = true;
      }
      if (IsShiftDown() && world &&
          !world->HasGroundSupport(camera.GetPosition(), flightCap))
      {
        ProcessKeyboard(camera, world, DOWN, dt, flightCap);
        is_moved = true;
      }
      if (!input.jumpHeld)
      {
        Locomotion.NotifySpaceReleased();
      }
    }
  }
  else if (world)
  {
    PhysicsAccumulator += frameDt;
    while (PhysicsAccumulator >= kFixedPhysicsDt &&
           LastPhysicsSubsteps < substep_cap)
    {
      PhysicsAccumulator -= kFixedPhysicsDt;
      ++LastPhysicsSubsteps;

      if (StepUpAnim.Active)
      {
        if (TickStepUpAnimation(camera, world, kFixedPhysicsDt))
        {
          is_moved = true;
        }
        camera.UpdatePose();
        continue;
      }

      {
        const auto th0 = std::chrono::high_resolution_clock::now();
        if (ApplyHorizontalMovement(camera, world, kFixedPhysicsDt))
        {
          is_moved = true;
        }
        LastHorizMoveMs += std::chrono::duration<double, std::milli>(
                               std::chrono::high_resolution_clock::now() - th0)
                               .count();
      }

      if (camera.GetPosition().y <
          world->GetBlockWorld().GetVerticalProfile().MinimumEyeY())
      {
        break;
      }

      {
        const auto tl0 = std::chrono::high_resolution_clock::now();
        glm::vec3 pos = camera.GetPosition();
        const float feetBefore = camera.GetPlayerCapsule().feetY(pos);
        Locomotion.UpdateLocomotion(world, pos, input, kFixedPhysicsDt,
                                    world->GetMovementCollisionSkipId());
        camera.SetPositionInternal(pos);
        const auto cap = camera.GetPlayerCapsule();
        const bool grounded = Locomotion.IsOnGround();
        const bool enabled = PlayerMovementSafety::Settings().FallDamage &&
                             world->GetGameMode() == WorldGameMode::Survival &&
                             !world->IsPlayerDead() &&
                             !Locomotion.IsSwimming() &&
                             Locomotion.GetMountSupportId() == 0;
        const float damage =
            Fall.Step(feetBefore, cap.feetY(pos), grounded, enabled);
        if (damage > 0.f && !world->SampleFluidPhysics(pos, cap).inFluid)
        {
          LandingDamage += damage;
        }
        LastLocomotionMs += std::chrono::duration<double, std::milli>(
                                std::chrono::high_resolution_clock::now() - tl0)
                                .count();
      }
      is_moved = true;
      camera.UpdatePose();
    }
  }

  if (LastPhysicsSubsteps >= substep_cap &&
      PhysicsAccumulator >= kFixedPhysicsDt)
  {
    PhysicsAccumulator =
        ClampPlayerPhysicsCarry(PhysicsAccumulator, kFixedPhysicsDt);
  }

  camera.UpdatePose();
  return is_moved;
}

// --- UCamera avatar-delegating methods (kept in Creatures/Player so Render/Camera
// has zero dependency on World.h, World/Streaming, or Game/Survival) ---

UCamera::UCamera()
    : Position(glm::vec3(0.0f, 0.0f, 0.0f)),
      Front(glm::vec3(0.0f, 0.0f, -1.0f)),
      WorldUp(glm::vec3(0.0f, 1.0f, 0.0f)), Yaw(0.0f), Pitch(0.0f),
      MouseSensitivity(SENSITIVTY), Zoom(ZOOM),
      Avatar(std::make_unique<UPlayerAvatarController>())
{
  ViewEngineInstance = nullptr;
  AspectRatio = 1.3f;
  NearPlane = 0.1f;
  FarPlane = 512.0f;
  Fov = 90.0f;
  Projection = glm::mat4(1.0f);
  LastMouseX = 0.0;
  LastMouseY = 0.0;
  FirstMouseCoords = true;
  UpdateCameraVectors();
}

UCamera::UCamera(const UCamera &other)
    : PositionAssignmentAudit_(other.PositionAssignmentAudit_), Fov(other.Fov),
      AspectRatio(other.AspectRatio), NearPlane(other.NearPlane),
      FarPlane(other.FarPlane), Mode(other.Mode), OrthoSize(other.OrthoSize),
      IsoYawIndex(other.IsoYawIndex), IsoPitchDeg(other.IsoPitchDeg),
      IsoBoomPreset(other.IsoBoomPreset), AimYawDeg(other.AimYawDeg),
      IsoOrbitYawDeg(other.IsoOrbitYawDeg), ViewportWidth(other.ViewportWidth),
      ViewportHeight(other.ViewportHeight), Position(other.Position),
      RenderPosition(other.RenderPosition),
      LastSafeCamera(other.LastSafeCamera), CameraPivot(other.CameraPivot),
      CameraSafe(other.CameraSafe),
      ResolvedPerspective(other.ResolvedPerspective), Front(other.Front),
      Up(other.Up), Right(other.Right), WorldUp(other.WorldUp), Yaw(other.Yaw),
      Pitch(other.Pitch), MouseSensitivity(other.MouseSensitivity),
      Zoom(other.Zoom), Pose(other.Pose), Projection(other.Projection),
      MvpMatrix(other.MvpMatrix), ViewEngineInstance(other.ViewEngineInstance),
      LastMouseX(other.LastMouseX), LastMouseY(other.LastMouseY),
      FirstMouseCoords(other.FirstMouseCoords),
      PointerScreenX(other.PointerScreenX),
      PointerScreenY(other.PointerScreenY),
      PointerScreenValid(other.PointerScreenValid),
      Perspective(other.Perspective),
      ThirdPersonDistance(other.ThirdPersonDistance),
      ThirdPersonHeight(other.ThirdPersonHeight),
      Avatar(other.Avatar
                 ? std::make_unique<UPlayerAvatarController>(*other.Avatar)
                 : std::make_unique<UPlayerAvatarController>())
{
}

UCamera &UCamera::operator=(const UCamera &other)
{
  if (this != &other)
  {
    UCamera copy(other);
    *this = std::move(copy);
  }
  return *this;
}

UCamera::UCamera(UCamera &&) noexcept = default;
UCamera &UCamera::operator=(UCamera &&) noexcept = default;
UCamera::~UCamera() = default;

UCamera::UCamera(glm::vec3 position, glm::vec3 up, float yaw, float pitch)
    : Position(position), Front(glm::vec3(0.0f, 0.0f, -1.0f)), WorldUp(up),
      Yaw(yaw), Pitch(pitch), MouseSensitivity(SENSITIVTY), Zoom(ZOOM),
      Avatar(std::make_unique<UPlayerAvatarController>())
{
  ViewEngineInstance = nullptr;
  AspectRatio = 1.3f;
  NearPlane = 0.1f;
  FarPlane = 512.0f;
  Fov = 90.0f;
  Projection = glm::mat4(1.0f);
  LastMouseX = 0.0;
  LastMouseY = 0.0;
  FirstMouseCoords = true;
  UpdateCameraVectors();
}

UCamera::UCamera(float posX, float posY, float posZ, float upX, float upY,
                 float upZ, float yaw, float pitch)
    : UCamera(glm::vec3(posX, posY, posZ), glm::vec3(upX, upY, upZ), yaw, pitch)
{
}

void UCamera::NotifyAvatarExternalPositionSet()
{
  if (Avatar)
  {
    Avatar->OnExternalPositionSet();
  }
}

glm::vec3 UCamera::GetAvatarMoveIntentDir() const
{
  return Avatar ? Avatar->GetMoveIntentDir(*this) : glm::vec3(0.0f);
}

bool UCamera::GetFreeMove() const
{
  return Avatar &&
         Avatar->Locomotion.GetMode() == PlayerMovementMode::Flying;
}

void UCamera::SetFreeMove(bool value)
{
  if (!Avatar)
  {
    return;
  }
  Avatar->Locomotion.SetMode(value ? PlayerMovementMode::Flying
                                   : PlayerMovementMode::Walking);
  Avatar->SyncFreeMoveFromController();
  UpdatePose();
}

void UCamera::SetPlanarFreeMoveForward(bool value)
{
  if (Avatar)
  {
    Avatar->PlanarFreeMoveForward = value;
  }
}

bool UCamera::OnSpacePressed()
{
  if (!Avatar)
  {
    return false;
  }
  Avatar->SpacePressedThisFrame = true;
  const bool toggled = Avatar->Locomotion.OnSpacePressed();
  Avatar->SyncFreeMoveFromController();
  return toggled;
}

bool UCamera::TryToggleFlightOnDoubleSpace() { return OnSpacePressed(); }

bool UCamera::ConsumeSpacePressedThisFrame()
{
  return Avatar ? Avatar->ConsumeSpacePressedThisFrame() : false;
}

PlayerCapsule UCamera::GetPlayerCapsule() const
{
  if (!Avatar)
  {
    return PlayerCapsule::Standing();
  }
  if (Avatar->Locomotion.GetStanceBlend() > 0.05f)
  {
    return Avatar->Locomotion.GetCollisionCapsule();
  }
  return Avatar->Locomotion.GetCapsule();
}

float UCamera::GetAnchoredFeetY() const
{
  return Avatar ? Avatar->Locomotion.GetFeetY() : 0.0f;
}

bool UCamera::HasAnchoredFeet() const
{
  return Avatar && Avatar->Locomotion.IsFeetAnchored();
}

float UCamera::GetStanceBlend() const
{
  return Avatar ? Avatar->Locomotion.GetStanceBlend() : 0.0f;
}

bool UCamera::IsCrouching() const
{
  return Avatar && Avatar->Locomotion.GetStanceBlend() > 0.5f;
}

bool UCamera::IsOnGround() const
{
  return Avatar && Avatar->Locomotion.IsOnGround();
}

float UCamera::GetDeltaTime() const { return Avatar ? Avatar->DeltaTime : 0.0f; }

int UCamera::GetLastPhysicsSubsteps() const
{
  return Avatar ? Avatar->LastPhysicsSubsteps : 0;
}

float UCamera::GetPhysicsAccumulatorSec() const
{
  return Avatar ? Avatar->PhysicsAccumulator : 0.0f;
}

float UCamera::GetLandingDamage() const
{
  return Avatar ? Avatar->LandingDamage : 0.0f;
}

const UCreatureLocomotionController &UCamera::GetLocomotionController() const
{
  return Avatar->Locomotion;
}

UCreatureLocomotionController &UCamera::GetLocomotionController()
{
  return Avatar->Locomotion;
}

bool UCamera::IsStepUpAnimationActive() const
{
  return Avatar && Avatar->StepUpAnim.Active;
}

double UCamera::GetLastMoveRequestedXz() const
{
  return Avatar ? Avatar->LastMoveRequestedXz : 0.0;
}

double UCamera::GetLastMoveAppliedXz() const
{
  return Avatar ? Avatar->LastMoveAppliedXz : 0.0;
}

int UCamera::GetLastMoveAttemptSubsteps() const
{
  return Avatar ? Avatar->LastMoveAttemptSubsteps : 0;
}

int UCamera::GetLastMoveBlockedSubsteps() const
{
  return Avatar ? Avatar->LastMoveBlockedSubsteps : 0;
}

int UCamera::GetLastMoveBlockedXSubsteps() const
{
  return Avatar ? Avatar->LastMoveBlockedXSubsteps : 0;
}

int UCamera::GetLastMoveBlockedZSubsteps() const
{
  return Avatar ? Avatar->LastMoveBlockedZSubsteps : 0;
}

int UCamera::GetLastFlightGroundContacts() const
{
  return Avatar ? Avatar->LastFlightGroundContacts : 0;
}

bool UCamera::GetLastFreeMoveAtStart() const
{
  return Avatar && Avatar->LastFreeMoveAtStart;
}

double UCamera::GetLastGroundSupportMs() const
{
  return Avatar ? Avatar->LastGroundSupportMs : 0.0;
}

double UCamera::GetLastLocomotionMs() const
{
  return Avatar ? Avatar->LastLocomotionMs : 0.0;
}

double UCamera::GetLastHorizMoveMs() const
{
  return Avatar ? Avatar->LastHorizMoveMs : 0.0;
}

void UCamera::UpdateKeyStatus(size_t key_index, bool is_pressed)
{
  if (!Avatar)
  {
    return;
  }
  if (key_index == GLFW_KEY_SPACE && is_pressed)
  {
    const auto it = Avatar->KeysStatus.find(key_index);
    if (it == Avatar->KeysStatus.end() || !it->second)
    {
      Avatar->SpacePressedThisFrame = true;
    }
  }
  Avatar->KeysStatus[key_index] = is_pressed;
}

void UCamera::ResetAllKeyStatus()
{
  if (!Avatar)
  {
    return;
  }
  for (auto &entry : Avatar->KeysStatus)
  {
    entry.second = false;
  }
  Avatar->SprintActive = false;
}

void UCamera::ClearShiftKeyState()
{
  if (Avatar)
  {
    Avatar->ClearShiftKeyState();
  }
}

void UCamera::SetSprintActive(bool active)
{
  if (Avatar)
  {
    Avatar->SprintActive = active;
  }
}

CreatureInput UCamera::GetMovementInput() const
{
  return Avatar ? Avatar->BuildPlayerInput(false) : CreatureInput{};
}

void UCamera::UpdateFrameTime()
{
  if (!Avatar)
  {
    return;
  }
  auto current_frame = std::chrono::steady_clock::now();
  Avatar->DeltaTime =
      DiagnosticCameraStepActive && Avatar->PlanarFreeMoveForward
          ? UPlayerAvatarController::kFixedPhysicsDt
          : static_cast<float>(
                std::chrono::duration<double>(current_frame - Avatar->LastFrame)
                    .count());
  Avatar->LastFrame = current_frame;
}

void UCamera::ApplyCreatureLocomotion(
    const CreatureLocomotionCapabilities &caps,
    const CreatureBoundsProfile &bounds, float eyeHeight)
{
  if (!Avatar)
  {
    return;
  }
  Avatar->Locomotion.SetCapabilities(caps);
  const glm::vec3 size = bounds.restSizeBlocks.x > 0.0f
                             ? bounds.restSizeBlocks
                             : glm::vec3(0.6f, 1.8f, 0.6f);
  Avatar->Locomotion.SetCollisionProfile(size, eyeHeight);
  Avatar->MovementSpeed = caps.walkSpeed;
}

void UCamera::ResetVerticalPhysics()
{
  if (!Avatar)
  {
    return;
  }
  Avatar->Fall.Reset();
  Avatar->LandingDamage = 0.f;
  Avatar->Locomotion.Reset();
  Avatar->InitLocomotionCollisionProfile();
  Avatar->StepUpAnim.Active = false;
  Avatar->PhysicsAccumulator = 0.0f;
  Avatar->SyncFreeMoveFromController();
  UpdatePose();
}

void UCamera::SuspendFallThroughUnloadedChunks()
{
  if (!Avatar)
  {
    return;
  }
  Avatar->Fall.Reset();
  Avatar->LandingDamage = 0.f;
  if (GetFreeMove())
  {
    return;
  }
  Avatar->Locomotion.ClampVerticalVelocity(0.0f);
}

bool UCamera::DoMovement(const UWorld *world)
{
  return Avatar ? Avatar->DoMovement(*this, world) : false;
}

void UCamera::ResolveRenderCamera(const UWorld &world, float dt)
{
  UpdatePoseWithSweep(&world, &WorldCameraBoomSweepBridge, dt);
}

void UCamera::UpdateMouseMove(std::shared_ptr<UWorld> world, double xpos,
                              double ypos)
{
  glm::vec3 ray_origin;
  glm::vec3 ray_dir;
  ApplyMouseMoveLookAndRay(xpos, ypos, ray_origin, ray_dir);
  if (world)
  {
    world->UpdateIntersection(ray_origin, ray_dir);
  }
}

void UCamera::UpdatePointerAim(std::shared_ptr<UWorld> world, double xpos,
                               double ypos)
{
  glm::vec3 ray_origin;
  glm::vec3 ray_dir;
  ApplyPointerAimAndRay(xpos, ypos, ray_origin, ray_dir);
  if (world)
  {
    world->UpdateIntersection(ray_origin, ray_dir);
  }
}

} // namespace cutum
