#pragma once
#include "Audio/AudioEvent.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace cutum
{
// Species calls: one alert when a hunt starts, sparse idle calls otherwise.
// Strikes have their own CreatureAttack event and never restart the alert.
inline std::optional<AudioEventKind>
CreatureCall(CreatureFootstepAudioState &s, std::uint32_t id, bool hunting,
             bool player, float dt)
{
  const auto schedule = [&](float base)
  {
    // Desynchronise calls across a herd without feeding back into simulation
    // RNG.
    const auto seed = (id * 2654435761u) ^ (++s.Calls * 2246822519u);
    s.VoiceDelay = base + float(seed % 2600u) * .01f;
  };
  if (!s.Calls)
    schedule(4.f);
  if (!hunting) // A calm call must not follow the last strike.
    s.VoiceDelay -= dt;
  const bool alert = hunting && !s.WasThreatening;
  s.WasThreatening = hunting;
  if (player)
    return {};
  if (alert)
  {
    schedule(14.f);
    return AudioEventKind::CreatureAlert;
  }
  if (s.VoiceDelay > 0.f || hunting)
    return {};
  schedule(14.f);
  return AudioEventKind::CreatureVoice;
}

// Drowning and starvation drain health every frame. A hit cries at once, a
// drain only each time it has cost a noticeable amount.
inline bool HurtIsAudible(CreatureFootstepAudioState &s, float damage)
{
  constexpr float kHit = .5f, kDrain = 3.f;
  s.SilentDamage += std::max(0.f, damage);
  if (damage < kHit && s.SilentDamage < kDrain)
    return false;
  s.SilentDamage = 0.f;
  return true;
}

// Classify actual motion independently from the camera's animated eye.
// An unsupported swimmer is never allowed to select a surface step.
inline std::optional<AudioEventKind>
MotionSound(const CreatureLocomotionFacts &f, CreatureFootstepAudioState &s,
            float dt)
{
  using K = AudioEventKind;
  const bool entered = s.Seeded && !s.WasWet && f.inWater;
  s.WasWet = f.inWater;
  const bool surfaced = s.Seeded && s.WasHeadWet && !f.headInWater && f.inWater;
  s.WasHeadWet = f.inWater && f.headInWater;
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
  s.SurfaceDelay = std::max(0.f, s.SurfaceDelay - dt);
  if (f.inFluid && !f.inWater)
    return {};
  if (entered)
  {
    s.MotionDelay = .28f;
    return K::Splash;
  }
  if (surfaced && !s.SurfaceDelay)
  {
    // Bobbing at the surface must not repeat the sound.
    s.SurfaceDelay = 1.5f;
    return K::Surface;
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
