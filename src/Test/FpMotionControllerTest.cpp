#include "Items/FpMotionController.h"

#include "Items/ItemDefinitionStorage.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace
{

constexpr const char *kTestName = "fp_motion_controller_test";

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << kTestName << " FAIL: " << msg << "\n";
    std::exit(1);
  }
}

bool Near(float a, float b, float eps = 1e-4f)
{
  return std::fabs(a - b) <= eps;
}

} // namespace

int main()
{
  using namespace cutum;

  // 1. Initial state & inertia base.
  {
    UFpMotionController ctrl;
    const FpToolMotionAudit init = ctrl.InspectToolMotionForQa();
    Expect(Near(init.WieldOffset.x, UFpMotionController::kInertiaBaseX),
           "initial wield offset x");
    Expect(Near(init.WieldOffset.y, UFpMotionController::kInertiaBaseY),
           "initial wield offset y");
    Expect(!init.HaveLastAngles, "no prior angles at construction");
    Expect(init.Animation < 0.f && init.Dig < 0.f, "no active anim at start");
    Expect(Near(ctrl.GetBowPoseWeight(), 0.f), "bow pose weight starts at 0");
  }

  // 2. Yaw unwrap across +/-180 deg seam and inertia kick/decay.
  {
    UFpMotionController ctrl;
    ctrl.Update(0.016f, 179.5f, 0.f, 0.f);
    Expect(ctrl.InspectToolMotionForQa().HaveLastAngles, "angles captured");
    // Tiny 1-degree wrap across +179.5 -> -179.5 must NOT cause a large kick.
    ctrl.Update(0.016f, -179.5f, 0.f, 0.f);
    const glm::vec2 afterWrap = ctrl.GetWieldOffset();
    Expect(Near(afterWrap.x, UFpMotionController::kInertiaBaseX, 1e-3f),
           "small wrap across 180 deg does not spike inertia");

    // Large fast yaw turn kicks WieldOffsetX within clamped amplitude.
    ctrl.Update(0.016f, -100.f, 10.f, 2.f);
    const glm::vec2 kicked = ctrl.GetWieldOffset();
    Expect(kicked.x >= UFpMotionController::kInertiaBaseX -
                           UFpMotionController::kInertiaAmpX * 0.5f - 1e-5f &&
               kicked.x <= UFpMotionController::kInertiaBaseX +
                               UFpMotionController::kInertiaAmpX * 0.5f + 1e-5f,
           "inertia x stays clamped");
    Expect(kicked.y >= UFpMotionController::kInertiaBaseY -
                           UFpMotionController::kInertiaAmpY * 0.5f - 1e-5f &&
               kicked.y <= UFpMotionController::kInertiaBaseY +
                               UFpMotionController::kInertiaAmpY * 0.5f + 1e-5f,
           "inertia y stays clamped");
    Expect(std::fabs(kicked.x - UFpMotionController::kInertiaBaseX) > 1e-5f ||
               std::fabs(kicked.y - UFpMotionController::kInertiaBaseY) > 1e-5f,
           "fast turn shifts wield offset");

    // Stationary ticks decay inertia back to base.
    for (int i = 0; i < 120; ++i)
    {
      ctrl.Update(0.05f, -100.f, 10.f, 0.f);
    }
    const glm::vec2 settled = ctrl.GetWieldOffset();
    Expect(Near(settled.x, UFpMotionController::kInertiaBaseX, 1e-4f) &&
               Near(settled.y, UFpMotionController::kInertiaBaseY, 1e-4f),
           "inertia decays back to base");
  }

  // 3. Bob advancement and negative dt safety.
  {
    UFpMotionController ctrl;
    ctrl.Update(-1.f, 0.f, 0.f, 4.f);
    Expect(Near(ctrl.GetBobPhase(), 0.f) && Near(ctrl.GetFrameDt(), 0.f),
           "negative dt clamped to zero");
    ctrl.Update(0.1f, 0.f, 0.f, 1.f);
    Expect(Near(ctrl.GetBobPhase(), 0.35f), "bob phase scales with move speed");
    Expect(std::fabs(ctrl.GetBob().x) > 0.f, "bob x nonzero");
  }

  // 4. Swing & hold-at-end preset lifecycle.
  {
    UFpMotionController ctrl;
    ctrl.NotifySwing(FpSwingKind::Dig, nullptr);
    FpToolMotionAudit a = ctrl.InspectToolMotionForQa();
    Expect(a.PresetId == "dig_tool" && Near(a.Animation, 0.f) && a.DigButton == 0,
           "dig swing starts dig_tool preset");

    // Advance partway; Melee should be ignored while one-shot is playing.
    ctrl.Update(0.10f, 0.f, 0.f, 0.f);
    ctrl.NotifySwing(FpSwingKind::Melee, nullptr);
    Expect(ctrl.InspectToolMotionForQa().PresetId == "dig_tool",
           "melee ignored during active one-shot swing");

    // Place always restarts even mid-swing.
    ctrl.NotifySwing(FpSwingKind::Place, nullptr);
    a = ctrl.InspectToolMotionForQa();
    Expect(a.PresetId == "place_block" && Near(a.Animation, 0.f) &&
               a.DigButton == 1,
           "place restarts immediately");

    // Complete the one-shot animation.
    ctrl.Update(0.5f, 0.f, 0.f, 0.f);
    a = ctrl.InspectToolMotionForQa();
    Expect(a.Animation < 0.f && a.DigButton == -1, "one-shot completes cleanly");

    // Hold-at-end animation stays at T==1 until EndUseVisual.
    ctrl.NotifyUseVisual("drink_potion", true, nullptr);
    ctrl.Update(0.5f, 0.f, 0.f, 0.f);
    a = ctrl.InspectToolMotionForQa();
    Expect(Near(a.Animation, 1.f) && a.Holding && a.HoldAtEnd,
           "holdAtEnd locks at T=1");
    ctrl.EndUseVisual();
    a = ctrl.InspectToolMotionForQa();
    Expect(a.Animation < 0.f && !a.Holding, "EndUseVisual clears hold");
  }

  // 5. Easing curve checks.
  {
    Expect(Near(UFpMotionController::SampleEasing(0.f, ItemVisualEasing::Linear),
                0.f),
           "linear 0");
    Expect(Near(UFpMotionController::SampleEasing(0.5f, ItemVisualEasing::Linear),
                0.5f),
           "linear 0.5");
    Expect(
        Near(UFpMotionController::SampleEasing(0.5f, ItemVisualEasing::Smoothstep),
             0.5f),
        "smoothstep 0.5");
    Expect(Near(UFpMotionController::SampleEasing(0.5f, ItemVisualEasing::SinPi),
                1.f),
           "sinpi peak at 0.5");
    Expect(Near(UFpMotionController::SampleEasing(1.f, ItemVisualEasing::SinPi),
                0.f, 1e-4f),
           "sinpi returns to 0 at 1.0");
  }

  // 6. BuildRootMatrix mirror symmetry & swing isolation to right arm.
  {
    UFpMotionController ctrl;
    const glm::mat4 idleR =
        ctrl.BuildRootMatrix(false, false, 0.f, false, nullptr);
    const glm::mat4 idleL =
        ctrl.BuildRootMatrix(true, false, 0.f, false, nullptr);
    Expect(Near(idleR[3].x, -idleL[3].x), "mirrorX negates root translation x");
    Expect(Near(idleR[3].y, idleL[3].y) && Near(idleR[3].z, idleL[3].z),
           "mirrorX preserves root y/z");

    ctrl.NotifySwing(FpSwingKind::Dig, nullptr);
    ctrl.Update(0.08f, 0.f, 0.f, 0.f);
    const glm::mat4 swingR =
        ctrl.BuildRootMatrix(false, false, 0.f, false, nullptr);
    const glm::mat4 swingL =
        ctrl.BuildRootMatrix(true, false, 0.f, false, nullptr);
    Expect(glm::length(glm::vec3(swingR[3]) - glm::vec3(idleR[3])) > 1e-3f,
           "right hand translates during swing");
    Expect(glm::length(glm::vec3(swingL[3]) - glm::vec3(idleL[3])) < 1e-2f,
           "left hand ignores right-hand dig swing");
  }

  // 7. Bow pose weight convergence, key change reset, and ClearHeldVisual.
  {
    UFpMotionController ctrl;
    // First frame with charge > 0 snaps directly to target 1.0.
    const float w0 = ctrl.AdvanceBowPose(true, "bow:1:1:1", 0.5f);
    Expect(Near(w0, 1.f), "first initialized bow draw jumps to target");
    // Same frame repeated call is idempotent.
    const float w0Repeat = ctrl.AdvanceBowPose(true, "bow:1:1:1", 0.f);
    Expect(Near(w0Repeat, 1.f), "AdvanceBowPose advances at most once per Update");
    // New frame with release decays smoothly toward 0.
    ctrl.Update(0.05f, 0.f, 0.f, 0.f);
    const float w1 = ctrl.AdvanceBowPose(true, "bow:1:1:1", 0.f);
    Expect(w1 > 0.1f && w1 < 0.9f, "bow weight blends smoothly on release");
    // Changing bow key resets state immediately.
    ctrl.SetBowSupportPoint({1.f, 2.f, 3.f});
    Expect(ctrl.HasBowSupportPoint(), "bow support recorded");
    const float wKey = ctrl.AdvanceBowPose(true, "bow:2:1:1", 0.f);
    Expect(Near(wKey, 0.f) && !ctrl.HasBowSupportPoint(),
           "bow key change resets weight and support point");
    ctrl.ClearHeldVisual();
    Expect(Near(ctrl.GetBowPoseWeight(), 0.f) && !ctrl.HasBowSupportPoint(),
           "ClearHeldVisual resets bow state");
  }

  std::cout << kTestName << " OK\n";
  return 0;
}
