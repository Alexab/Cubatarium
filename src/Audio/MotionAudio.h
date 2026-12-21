#pragma once
#include "Audio/AudioEvent.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace cutum
{
// Classify actual motion independently from the camera's animated eye.
// An unsupported swimmer is never allowed to select a surface step.
inline std::optional<AudioEventKind>
MotionSound(const CreatureLocomotionFacts &f, CreatureFootstepAudioState &s,
            float dt)
{
  using K = AudioEventKind;
  const bool entered = s.Seeded && !s.WasWet && f.inWater;
  s.WasWet = f.inWater;
  // The human controller uses swimming physics even with the soles
  // supported. Only a verified solid bottom allows a contact in water.
  const bool bottom = f.inWater && f.onFluidBottom && f.verticalSpeed <= .16f &&
                      f.archetype != LocomotionArchetype::Aquatic;
  auto contact = f;
  if (bottom)
  {
    contact.onGround = true;
    contact.swimming = false;
  }
  const int step = ConsumeFootstepAudio(contact, s);
  const bool moving = f.horizontalSpeed >= .05f;
  s.MotionDelay = std::max(0.f, s.MotionDelay - dt);
  if (f.inFluid && !f.inWater)
    return {};
  if (entered)
  {
    s.MotionDelay = .28f;
    return K::Splash;
  }
  if (f.inWater || f.swimming)
  {
    if (bottom)
    {
      if (step > 0 && moving)
        return f.headInWater ? K::BottomStep : K::Wade;
      return {};
    }
    if (!s.MotionDelay && (moving || std::abs(f.verticalSpeed) > .16f))
    {
      s.MotionDelay = std::clamp(.85f - .08f * f.horizontalSpeed, .38f, .85f);
      return K::Swim;
    }
    return {};
  }
  if (f.state == LocomotionState::Fly || f.state == LocomotionState::Hover)
  {
    if (!s.MotionDelay)
    {
      s.MotionDelay = .46f;
      return K::Flutter;
    }
    return {};
  }
  if (f.mode == CreatureMovementMode::Flying ||
      f.state == LocomotionState::Glide ||
      f.archetype == LocomotionArchetype::Aquatic)
    return {};
  if (f.state == LocomotionState::Slither ||
      f.archetype == LocomotionArchetype::Serpentine)
  {
    if (moving && !s.MotionDelay)
    {
      s.MotionDelay = .52f;
      return K::Slither;
    }
    return {};
  }
  if (step < 0)
    return K::Land;
  if (step > 0)
    return K::Footstep;
  return {};
}
} // namespace cutum
