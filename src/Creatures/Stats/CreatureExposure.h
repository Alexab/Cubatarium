#ifndef CREATURE_EXPOSURE_H
#define CREATURE_EXPOSURE_H

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include <algorithm>

namespace cutum
{

/// How long a creature lasts outside its element. Pure rules; the reserve is
/// the breath the vitals already carry (and save).
struct CreatureExposure
{
  /// Share of full health lost per second once the reserve is gone.
  static constexpr float kDamageShare = 0.1f;
  static constexpr float kRecoverSec = 5.f;
  /// A land animal at the surface tires more slowly than one held under.
  static constexpr float kSwimmingSlowdown = 4.f;

  static float EnduranceSec(CreatureHabitat habitat,
                            const CreatureEcologyParams &ecology)
  {
    if (ecology.outOfHabitatSec > 0.f)
    {
      return ecology.outOfHabitatSec;
    }
    switch (habitat)
    {
    case CreatureHabitat::Aerial:
      return 8.f;
    case CreatureHabitat::Lava:
      return 30.f;
    default:
      return 15.f;
    }
  }

  static bool Burns(CreatureHabitat habitat,
                    const CreatureEcologyParams &ecology,
                    const CreatureSurroundings &at)
  {
    return at.inLava && habitat != CreatureHabitat::Lava && !ecology.fireproof;
  }

  /// In the wrong element, whether or not it already costs anything.
  static bool IsOutOfHabitat(CreatureHabitat habitat,
                             const CreatureEcologyParams &ecology,
                             const CreatureSurroundings &at)
  {
    if (Burns(habitat, ecology, at))
    {
      return true;
    }
    switch (habitat)
    {
    case CreatureHabitat::Terrestrial:
    case CreatureHabitat::Aerial:
      return at.inWater;
    case CreatureHabitat::Aquatic:
      return !at.inWater;
    case CreatureHabitat::Lava:
      return !at.inLava;
    case CreatureHabitat::Amphibious:
      return false;
    }
    return false;
  }

  /// Share of the reserve used per second; zero lets it recover.
  static float DrainPerSec(CreatureHabitat habitat,
                           const CreatureEcologyParams &ecology,
                           const CreatureSurroundings &at)
  {
    if (Burns(habitat, ecology, at) || !IsOutOfHabitat(habitat, ecology, at))
    {
      return 0.f;
    }
    const float drain = 1.f / EnduranceSec(habitat, ecology);
    if (habitat == CreatureHabitat::Terrestrial && !at.headInWater)
    {
      // Wading costs nothing, swimming tires.
      return at.onGround ? 0.f : drain / kSwimmingSlowdown;
    }
    return drain;
  }

  struct Result
  {
    float breath{0.f};
    float damage{0.f};
  };

  static Result Step(CreatureHabitat habitat,
                     const CreatureEcologyParams &ecology,
                     const CreatureSurroundings &at, float breath,
                     float maxBreath, float maxHealth, float dt)
  {
    const float loss = kDamageShare * maxHealth * dt;
    if (Burns(habitat, ecology, at))
    {
      return {breath, loss};
    }
    const float drain = DrainPerSec(habitat, ecology, at);
    if (drain <= 0.f)
    {
      return {std::min(maxBreath, breath + maxBreath * dt / kRecoverSec), 0.f};
    }
    const float left = std::max(0.f, breath - maxBreath * drain * dt);
    return {left, left <= 0.f ? loss : 0.f};
  }
};

} // namespace cutum

#endif
