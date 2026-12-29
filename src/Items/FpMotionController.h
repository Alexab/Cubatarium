#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <string>
#include <string_view>

#include "Items/ItemVisualDefaults.h"
#include "Items/ItemVisualPresetLibrary.h"

namespace cutum
{

class UItemDefinitionStorage;

/// Read-only observation of one renderer's motion owner. The caller copies
/// the borrowed preset and strings before advancing or destroying it.
struct FpToolMotionAudit
{
  std::string_view ActiveItem;
  std::string_view PresetId;
  const ItemVisualPreset *Snapshot{nullptr};
  glm::vec2 WieldOffset{0.f};
  glm::vec2 Bob{0.f};
  glm::vec2 LastAngles{0.f};
  float BobPhase{0.f};
  float Animation{-1.f};
  float Duration{0.f};
  float Dig{-1.f};
  float FrameDt{0.f};
  int DigButton{-1};
  bool HaveLastAngles{false};
  bool HoldAtEnd{false};
  bool Holding{false};
};

/// OpenGL-independent first-person viewmodel kinematics: camera-turn inertia,
/// walking bob, one-shot/held preset animations, root arm transform, and bow
/// pose blend state.
class UFpMotionController
{
public:
  static constexpr float kInertiaBaseX = 0.12f;
  static constexpr float kInertiaBaseY = -0.08f;
  static constexpr float kInertiaAmpX = 0.035f;
  static constexpr float kInertiaAmpY = 0.05f;
  static constexpr float kSwingSpeed = 3.5f;
  static constexpr float kBobSpeedScale = 2.0f;

  UFpMotionController();

  void ResetInertia();

  void Update(float dt, float cameraYawDeg, float cameraPitchDeg,
              float moveSpeedHint);
  void NotifySwing(FpSwingKind kind, const UItemDefinitionStorage *items);
  void NotifyUseVisual(const std::string &presetId, bool holdAtEnd,
                       const UItemDefinitionStorage *items);
  void ClearHeldVisual();
  void EndUseVisual();
  void SetActiveItemHint(const std::string &itemId);

  /// Updates the bow pose key/weight once per frame. Returns current weight.
  float AdvanceBowPose(bool bowEquipped, const std::string &bowKey,
                       float bowCharge);

  void SetBowSupportPoint(const glm::vec3 &point);
  bool HasBowSupportPoint() const noexcept { return HasBowSupport; }
  glm::vec3 GetBowSupportPoint() const noexcept { return BowSupportPoint; }
  float GetBowPoseWeight() const noexcept { return BowPoseWeight; }

  float GetFrameDt() const noexcept { return FrameDt; }
  glm::vec2 GetWieldOffset() const noexcept
  {
    return {WieldOffsetX, WieldOffsetY};
  }
  glm::vec2 GetBob() const noexcept { return {BobX, BobY}; }
  float GetBobPhase() const noexcept { return BobPhase; }
  float GetAnimationT() const noexcept { return Anim.T; }
  float GetDigAnim() const noexcept { return DigAnim; }
  bool HasAnimSnapshot() const noexcept { return Anim.HaveSnapshot; }
  const std::string &GetActiveItemHint() const noexcept
  {
    return ActiveItemHint;
  }

  FpToolMotionAudit InspectToolMotionForQa() const noexcept;

  static float SampleEasing(float t, ItemVisualEasing easing) noexcept;
  static void ApplyPresetToOffsets(const ItemVisualArmKeys &arm, float eased,
                                   float &ox, float &oy, float &oz,
                                   glm::mat4 &swing);

  glm::mat4 BuildRootMatrix(bool mirrorX, bool drawingUseHeld,
                            float drawingUsePhase, bool drawingAuthoredBow,
                            const UItemDefinitionStorage *items) const;

private:
  struct FpAnimPlayback
  {
    std::string PresetId;
    float T{-1.f};
    float Duration{0.28f};
    bool HoldAtEnd{false};
    bool Holding{false};
    ItemVisualPreset Snapshot{};
    bool HaveSnapshot{false};
  };

  void BeginPresetAnim(const std::string &presetId, bool holdAtEnd,
                       const UItemDefinitionStorage *items);

  float BobPhase{0.f};
  float DigAnim{-1.f};
  int DigButton{-1};
  float WieldOffsetX{kInertiaBaseX};
  float WieldOffsetY{kInertiaBaseY};
  float LastYaw{0.f};
  float LastPitch{0.f};
  bool HaveLastAngles{false};
  FpAnimPlayback Anim;
  std::string ActiveItemHint;

  float BobX{0.f};
  float BobY{0.f};
  float FrameDt{0.f};

  float BowPoseWeight{0.f};
  bool BowPoseInitialized{false};
  bool BowPoseAdvanced{false};
  bool HasBowSupport{false};
  std::string BowPoseKey;
  glm::vec3 BowSupportPoint{0.f};
};

} // namespace cutum
