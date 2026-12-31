#include "App/Input/PlayerBindings.h"
#include "Gui/Core/UiText.h"
#include "Game/Survival/PlayerMovementSafety.h"
#include "Render/Camera/CameraLookSettings.h"
#include <iostream>
#include <limits>

int main()
{
  using namespace cutum;
  using namespace PlayerMovementSafety;
  int failures = 0;
  const auto check = [&](bool ok, const char *description)
  {
    if (!ok)
    {
      std::cerr << "FAIL: " << description << '\n';
      ++failures;
    }
  };
  UiSettings ui;
  check(ui.Language == UiLanguage::English, "English remains the default");
  for (const auto &label : UiText::Labels)
  {
    const std::string_view en(label.english), ru(label.russian);
    check(!en.empty() && !ru.empty() && en != ru &&
              UiText::Translate(UiLanguage::English, label.english) == en &&
              UiText::Translate(UiLanguage::Russian, label.english) == ru,
          "both language columns are complete");
    for (const auto &other : UiText::Labels)
      check(&label == &other || en != other.english, "unique translation key");
  }
  for (const auto &binding : PlayerBindings::Bindings)
    check(std::string_view(UiText::Translate(UiLanguage::Russian, binding.label)) !=
              binding.label,
          "each configurable action has a Russian name");
  check(std::string_view(UiText::Translate(UiLanguage::Russian, "unlisted")) ==
            "unlisted",
        "unknown labels fall back to their original text");
  check(!PlayerBindings::Validate(ui), "default key map");
  ui.DropKey = "R";
  check(PlayerBindings::Validate(ui), "case-insensitive duplicate key");
  ui.DropKey = "w";
  check(PlayerBindings::Validate(ui), "movement keys are reserved");
  ui.DropKey = "1";
  check(PlayerBindings::Validate(ui), "number keys are reserved");
  ui.DropKey = "'";
  check(!PlayerBindings::Validate(ui) && PlayerBindings::KeyCode(ui.DropKey) == 39,
        "non-letter key");
  check(PlayerBindings::KeyCode("grave") == 96 &&
            PlayerBindings::KeyCode("shift") == -1 &&
            PlayerBindings::KeyCode("") == -1,
        "legacy grave and invalid bindings");

  CameraLook::Apply({2.f, true, 110.f, false});
  check(CameraLook::EffectiveSensitivityScale() == 2.f &&
            CameraLook::EffectiveInvertY() &&
            CameraLook::EffectiveFovDegrees() == 110.f,
        "player look overrides");
  CameraLook::ReferenceLock() = true;
  check(CameraLook::EffectiveSensitivityScale() == 1.f &&
            !CameraLook::EffectiveInvertY() &&
            CameraLook::EffectiveFovDegrees() == 90.f,
        "reference camera stays fixed");
  CameraLook::ReferenceLock() = false;
  CameraLook::Apply({0.f, false, std::numeric_limits<float>::quiet_NaN(), true});
  check(CameraLook::EffectiveFovDegrees() == 90.f &&
            CameraLook::EffectiveSensitivityScale() == CameraLook::kMinSensitivityScale,
        "clamp invalid look values");

  constexpr auto survival = WorldGameMode::Survival;
  check(ProtectEdge(survival, true, true, false, false) &&
            ProtectEdge(WorldGameMode::Creative, true, true, false, false) &&
            !ProtectEdge(survival, false, true, false, false) &&
            !ProtectEdge(survival, true, false, false, false) &&
            !ProtectEdge(survival, true, true, true, false) &&
            !ProtectEdge(survival, true, true, false, true),
        "crouched walking on foot triggers the edge guard in survival and creative");
  Settings().SneakEdgeProtection = false;
  check(!ProtectEdge(survival, true, true, false, false), "disabled edge guard");
  const auto supported = [](glm::vec3 eye) { return eye.x < 1.f; };
  const glm::vec3 start(.99f, 4.f, 0.f);
  check(KeepSupport(start, {1.02f, 4.f, .02f}, supported) ==
            glm::vec3(.99f, 4.f, .02f),
        "slide along the edge");
  check(KeepSupport(start, {1.02f, 4.f, 0.f}, supported) == start,
        "stop before stepping off a cliff");
  check(KeepSupport(start, {.98f, 4.f, .02f}, supported) ==
            glm::vec3(.98f, 4.f, .02f),
        "walking on safe terrain is unchanged");

  FallTracker fall;
  check(fall.Step(20.f, 10.f, true, true) == 0.f, "spawn landing is safe");
  check(fall.Step(10.f, 11.f, false, true) == 0.f &&
            fall.Step(11.f, 10.f, true, true) == 0.f, "ordinary jump is safe");
  check(fall.Step(10.f, 7.f, true, true) == 0.f, "three-block grace height");
  check(fall.Step(7.f, 5.f, false, true) == 0.f &&
            fall.Step(5.f, 2.f, false, true) == 0.f &&
            fall.Step(2.f, 1.f, true, true) == 15.f &&
            fall.Step(1.f, 1.f, true, true) == 0.f,
        "damage once on landing, independent of substep count");
  fall.Step(1.f, -5.f, false, true);
  fall.Reset();
  check(fall.Step(-5.f, -10.f, true, true) == 0.f, "teleport resets a fall");
  fall.Step(-10.f, -16.f, false, true);
  check(fall.Step(-16.f, -18.f, false, false) == 0.f &&
            fall.Step(-18.f, -20.f, true, true) == 0.f,
        "swimming or disabling fall damage cancels previous descent");
  return failures ? 1 : 0;
}
