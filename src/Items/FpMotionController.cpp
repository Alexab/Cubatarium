#include "Items/FpMotionController.h"

#include "Items/ItemDefinitionStorage.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace cutum
{

namespace
{

constexpr float kPi = 3.14159265358979323846f;

float UnwrapDeltaDeg(float from, float to)
{
  float d = to - from;
  while (d > 180.f)
  {
    d -= 360.f;
  }
  while (d < -180.f)
  {
    d += 360.f;
  }
  return d;
}

} // namespace

UFpMotionController::UFpMotionController() = default;

void UFpMotionController::ResetInertia()
{
  WieldOffsetX = kInertiaBaseX;
  WieldOffsetY = kInertiaBaseY;
}

void UFpMotionController::Update(float dt, float cameraYawDeg,
                                 float cameraPitchDeg, float moveSpeedHint)
{
  FrameDt = std::clamp(dt, 0.f, .1f);
  BowPoseAdvanced = false;
  if (dt < 0.f)
  {
    dt = 0.f;
  }
  BobPhase += dt * (1.5f + moveSpeedHint * kBobSpeedScale);
  BobX = 0.008f * std::sin(BobPhase);
  BobY = 0.006f * std::sin(BobPhase * 2.f);

  if (!HaveLastAngles)
  {
    LastYaw = cameraYawDeg;
    LastPitch = cameraPitchDeg;
    HaveLastAngles = true;
    WieldOffsetX = kInertiaBaseX;
    WieldOffsetY = kInertiaBaseY;
  }
  else
  {
    const float dYaw = UnwrapDeltaDeg(LastYaw, cameraYawDeg);
    const float dPitch = cameraPitchDeg - LastPitch;
    const float velX = std::fabs(dYaw) / std::max(dt, 0.001f) * 0.01f;
    const float velY = std::fabs(dPitch) / std::max(dt, 0.001f);
    const float gapX = std::fabs(kInertiaBaseX - WieldOffsetX);
    const float gapY = std::fabs(kInertiaBaseY - WieldOffsetY);
    if (velX > 1.f || velY > 1.f)
    {
      if (velX > 1.f)
      {
        const float acc = 0.12f * (velX - gapX * 0.1f) * 0.001f;
        WieldOffsetX += (dYaw < 0.f) ? acc : -acc;
        WieldOffsetX =
            std::clamp(WieldOffsetX, kInertiaBaseX - kInertiaAmpX * 0.5f,
                       kInertiaBaseX + kInertiaAmpX * 0.5f);
      }
      if (velY > 1.f)
      {
        const float acc = 0.12f * (velY - gapY * 0.1f) * 0.001f;
        WieldOffsetY += (dPitch > 0.f) ? acc : -acc;
        WieldOffsetY =
            std::clamp(WieldOffsetY, kInertiaBaseY - kInertiaAmpY * 0.5f,
                       kInertiaBaseY + kInertiaAmpY * 0.5f);
      }
    }
    else
    {
      const float decX = 0.35f * dt * 0.05f;
      const float decY = 0.25f * dt * 0.05f;
      if (WieldOffsetX > kInertiaBaseX)
      {
        WieldOffsetX = std::max(kInertiaBaseX, WieldOffsetX - decX);
      }
      else
      {
        WieldOffsetX = std::min(kInertiaBaseX, WieldOffsetX + decX);
      }
      if (WieldOffsetY > kInertiaBaseY)
      {
        WieldOffsetY = std::max(kInertiaBaseY, WieldOffsetY - decY);
      }
      else
      {
        WieldOffsetY = std::min(kInertiaBaseY, WieldOffsetY + decY);
      }
    }
    LastYaw = cameraYawDeg;
    LastPitch = cameraPitchDeg;
  }

  if (Anim.T >= 0.f && !Anim.Holding)
  {
    const float dur = std::max(0.05f, Anim.Duration);
    Anim.T += dt / dur;
    if (Anim.T >= 1.f)
    {
      if (Anim.HoldAtEnd)
      {
        Anim.T = 1.f;
        Anim.Holding = true;
      }
      else
      {
        Anim.T = -1.f;
        Anim.HaveSnapshot = false;
        DigButton = -1;
      }
    }
  }
  else if (DigAnim >= 0.f && Anim.T < 0.f)
  {
    DigAnim += dt * kSwingSpeed;
    if (DigAnim >= 1.f)
    {
      DigAnim = -1.f;
      DigButton = -1;
    }
  }
}

void UFpMotionController::BeginPresetAnim(const std::string &presetId,
                                          bool holdAtEnd,
                                          const UItemDefinitionStorage *items)
{
  Anim.PresetId = presetId;
  Anim.T = 0.f;
  Anim.Holding = false;
  Anim.HoldAtEnd = holdAtEnd;
  Anim.HaveSnapshot = false;
  Anim.Duration = 0.28f;
  if (items)
  {
    if (const ItemVisualPreset *p = items->VisualPresets().Get(presetId))
    {
      Anim.Snapshot = *p;
      Anim.HaveSnapshot = true;
      Anim.Duration = std::max(0.05f, p->Duration);
      Anim.HoldAtEnd = holdAtEnd || p->HoldAtEnd;
    }
  }
}

void UFpMotionController::NotifySwing(FpSwingKind kind,
                                      const UItemDefinitionStorage *items)
{
  // Place always restarts; Dig/Melee ignored while a one-shot swing plays.
  if (kind != FpSwingKind::Place && Anim.T >= 0.f && !Anim.Holding)
  {
    return;
  }
  DigButton = (kind == FpSwingKind::Place) ? 1 : 0;
  DigAnim = 0.f;
  std::string preset = "dig_tool";
  if (items && !ActiveItemHint.empty())
  {
    if (const ItemDefinition *def = items->Get(ActiveItemHint))
    {
      preset = DefaultSwingPreset(*def, kind);
    }
  }
  else if (kind == FpSwingKind::Place)
  {
    preset = "place_block";
  }
  else if (kind == FpSwingKind::Melee)
  {
    preset = "slash_weapon";
  }
  BeginPresetAnim(preset, false, items);
}

void UFpMotionController::NotifyUseVisual(const std::string &presetId,
                                          bool holdAtEnd,
                                          const UItemDefinitionStorage *items)
{
  if (presetId.empty())
  {
    return;
  }
  BeginPresetAnim(presetId, holdAtEnd, items);
}

void UFpMotionController::ClearHeldVisual()
{
  EndUseVisual();
  BowPoseInitialized = false;
  BowPoseAdvanced = false;
  BowPoseWeight = 0.f;
  HasBowSupport = false;
  BowPoseKey.clear();
}

void UFpMotionController::EndUseVisual()
{
  Anim.T = -1.f;
  Anim.Holding = false;
  Anim.HaveSnapshot = false;
  DigAnim = -1.f;
  DigButton = -1;
}

void UFpMotionController::SetActiveItemHint(const std::string &itemId)
{
  ActiveItemHint = itemId;
}

float UFpMotionController::AdvanceBowPose(bool bowEquipped,
                                          const std::string &bowKey,
                                          float bowCharge)
{
  if (bowKey != BowPoseKey)
  {
    BowPoseKey = bowKey;
    BowPoseInitialized = false;
    HasBowSupport = false;
    BowPoseWeight = 0.f;
  }
  const float clampedCharge = bowEquipped ? std::clamp(bowCharge, 0.f, 1.f) : 0.f;
  const float bowTarget = clampedCharge > 0.f ? 1.f : 0.f;
  if (!bowEquipped)
  {
    BowPoseWeight = 0.f;
  }
  else if (!BowPoseInitialized)
  {
    BowPoseWeight = bowTarget;
  }
  else if (!BowPoseAdvanced)
  {
    BowPoseWeight =
        glm::mix(BowPoseWeight, bowTarget, 1.f - std::exp(-FrameDt / .05f));
  }
  if (std::abs(BowPoseWeight - bowTarget) < .0001f)
  {
    BowPoseWeight = bowTarget;
  }
  BowPoseInitialized = true;
  BowPoseAdvanced = true;
  return BowPoseWeight;
}

void UFpMotionController::SetBowSupportPoint(const glm::vec3 &point)
{
  BowSupportPoint = point;
  HasBowSupport = true;
}

FpToolMotionAudit UFpMotionController::InspectToolMotionForQa() const noexcept
{
  FpToolMotionAudit audit;
  audit.ActiveItem = ActiveItemHint;
  audit.PresetId = Anim.PresetId;
  audit.Snapshot = Anim.HaveSnapshot ? &Anim.Snapshot : nullptr;
  audit.WieldOffset = {WieldOffsetX, WieldOffsetY};
  audit.Bob = {BobX, BobY};
  audit.LastAngles = {LastYaw, LastPitch};
  audit.BobPhase = BobPhase;
  audit.Animation = Anim.T;
  audit.Duration = Anim.Duration;
  audit.Dig = DigAnim;
  audit.FrameDt = FrameDt;
  audit.DigButton = DigButton;
  audit.HaveLastAngles = HaveLastAngles;
  audit.HoldAtEnd = Anim.HoldAtEnd;
  audit.Holding = Anim.Holding;
  return audit;
}

float UFpMotionController::SampleEasing(float t,
                                        ItemVisualEasing easing) noexcept
{
  t = std::clamp(t, 0.f, 1.f);
  switch (easing)
  {
  case ItemVisualEasing::Linear:
    return t;
  case ItemVisualEasing::Smoothstep:
    return t * t * (3.f - 2.f * t);
  case ItemVisualEasing::SinPi:
  default:
    return std::sin(t * kPi);
  }
}

void UFpMotionController::ApplyPresetToOffsets(const ItemVisualArmKeys &arm,
                                               float eased, float &ox,
                                               float &oy, float &oz,
                                               glm::mat4 &swing)
{
  auto lerp2 = [eased](const float v[2], bool has)
  { return has ? (v[0] + (v[1] - v[0]) * eased) : 0.f; };
  if (arm.HasTx)
  {
    ox += lerp2(arm.Tx, true);
  }
  if (arm.HasTy)
  {
    oy += lerp2(arm.Ty, true);
  }
  if (arm.HasTz)
  {
    oz += lerp2(arm.Tz, true);
  }
  const float rx = glm::radians(lerp2(arm.RxDeg, arm.HasRx));
  const float ry = glm::radians(lerp2(arm.RyDeg, arm.HasRy));
  const float rz = glm::radians(lerp2(arm.RzDeg, arm.HasRz));
  glm::quat punch = glm::quat(1.f, 0.f, 0.f, 0.f);
  if (arm.HasRx)
  {
    punch = glm::angleAxis(rx, glm::vec3(1.f, 0.f, 0.f)) * punch;
  }
  if (arm.HasRy)
  {
    punch = glm::angleAxis(ry, glm::vec3(0.f, 1.f, 0.f)) * punch;
  }
  if (arm.HasRz)
  {
    punch = glm::angleAxis(rz, glm::vec3(0.f, 0.f, 1.f)) * punch;
  }
  swing = glm::mat4_cast(punch);
}

glm::mat4 UFpMotionController::BuildRootMatrix(
    bool mirrorX, bool drawingUseHeld, float drawingUsePhase,
    bool drawingAuthoredBow, const UItemDefinitionStorage *items) const
{
  float ox =
      (mirrorX ? -WieldOffsetX : WieldOffsetX) + (mirrorX ? -BobX : BobX);
  float oy = WieldOffsetY + BobY;
  float oz = 0.f;
  glm::mat4 swing(1.f);
  const ItemVisualPreset *heldPreset = nullptr;
  if (drawingUseHeld && drawingUsePhase > 0.f && items && !mirrorX)
  {
    if (const auto *definition = items->Get(ActiveItemHint))
    {
      const bool drink = definition->Use.Action == ItemUseActionKind::Drink;
      if (drink || definition->Use.Action == ItemUseActionKind::Eat)
      {
        heldPreset = items->VisualPresets().Get(
            DefaultUsePreset(*definition, drink ? "drink" : "eat"));
      }
    }
  }
  if (heldPreset)
  {
    // Raise during the first third, then hold until release. A one-shot sin(pi)
    // preset would otherwise lower the item before its authoritative duration.
    const float raised = std::clamp(drawingUsePhase * 3.f, 0.f, 1.f);
    const float eased = raised * raised * (3.f - 2.f * raised);
    ApplyPresetToOffsets(heldPreset->Arm, eased, ox, oy, oz, swing);
  }
  else if (!drawingAuthoredBow && Anim.T >= 0.f && !mirrorX &&
           Anim.HaveSnapshot)
  {
    const float eased = SampleEasing(Anim.T, Anim.Snapshot.Easing);
    ApplyPresetToOffsets(Anim.Snapshot.Arm, eased, ox, oy, oz, swing);
  }
  else if (!drawingAuthoredBow && DigAnim >= 0.f && !mirrorX)
  {
    const float f = DigAnim;
    ox += -0.10f * std::sin(std::pow(f, 0.8f) * kPi);
    oy += 0.05f * std::sin(f * 1.8f * kPi);
    oz += 0.025f;
    const float t = std::sin(f * kPi);
    const glm::quat idle = glm::quat(1.f, 0.f, 0.f, 0.f);
    const glm::quat punch =
        glm::angleAxis(glm::radians(-35.f * t), glm::vec3(1.f, 0.f, 0.f)) *
        glm::angleAxis(glm::radians(20.f * t), glm::vec3(0.f, 1.f, 0.f));
    swing = glm::mat4_cast(glm::slerp(idle, punch, t));
  }

  // Idle: local -Y -> camera forward (-Z). Shoulder sits below the frame
  // so the arm enters from the bottom edge (MC/Luanti FP framing). Small yaw so
  // left/right hands share nearly the same depth.
  // Held socket uses local -Z for "above palm" after this orient.
  const glm::quat orient =
      glm::angleAxis(glm::radians(88.f), glm::vec3(1.f, 0.f, 0.f)) *
      glm::angleAxis(glm::radians(mirrorX ? -6.f : 6.f),
                     glm::vec3(0.f, 1.f, 0.f));
  const float basex = (mirrorX ? -0.40f : 0.40f) + ox;
  const float basey = -0.78f + oy;
  const float basez = -0.30f + oz;
  glm::mat4 root =
      glm::translate(glm::mat4(1.f), glm::vec3(basex, basey, basez)) *
      glm::mat4_cast(orient) * swing;
  if (mirrorX)
  {
    root = root * glm::scale(glm::mat4(1.f), glm::vec3(-1.f, 1.f, 1.f));
  }
  return root;
}

} // namespace cutum
