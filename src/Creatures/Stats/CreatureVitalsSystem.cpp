#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Audio/AudioApi.h"
#include "Audio/MotionAudio.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Game/ModePolicy.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <vector>

namespace cutum
{

namespace
{

/// Single-threaded world sim RNG; the old floor(dmg*100)%100 roll made the
/// luck shrug deterministic per damage value (audit M9).
std::mt19937 &VitalsRng()
{
  static std::mt19937 rng{static_cast<uint32_t>(0xC0BA7A6DULL)};
  return rng;
}

constexpr float kSatietyDrainPerSec = 0.15f;
constexpr float kThirstDrainPerSec = 0.2f;
constexpr float kStarveDamagePerSec = 2.0f;
constexpr float kFatigueRecoverPerSec = 4.0f;
constexpr float kFatigueSprintPerSec = 8.0f;
constexpr float kFatigueSwimPerSec = 5.0f;
constexpr float kBreathDrainPerSec = 6.0f;
constexpr float kBreathRecoverPerSec = 20.0f;

struct DifficultyVitalsScale
{
  float NeedsDrain{1.f};
  float FatigueGain{1.f};
  float BreathDrain{1.f};
  bool DrownDamage{true};
};

DifficultyVitalsScale ScaleForDifficulty(WorldDifficulty difficulty)
{
  const float needs =
      WorldDifficultyProfileFor(difficulty).NeedsDrainMultiplier;
  return {needs, needs, needs, difficulty != WorldDifficulty::Peaceful};
}

} // namespace

void CreatureVitalsSystem::Tick(UWorld &world, WorldGameMode mode,
                                WorldDifficulty difficulty, float dt)
{
  if (!ModePolicy::AllowsNeedsTick(mode) || dt <= 0.f)
  {
    return;
  }

  const DifficultyVitalsScale scale = ScaleForDifficulty(difficulty);

  std::vector<CreatureId> toRemove;
  world.ForEachCreature(
      [&](UCreature &creature)
      {
        if (!creature.NeedsNeedsTick())
        {
          return;
        }
        CreatureVitals &v = creature.GetVitals();
        const CreatureAttributes &a = creature.GetAttributes();
        const float endMul =
            1.f / std::max(0.5f, 0.5f + static_cast<float>(a.endurance) / 20.f);

        v.satiety = std::max(0.f, v.satiety - kSatietyDrainPerSec *
                                                  scale.NeedsDrain * dt);
        v.thirst = std::max(0.f, v.thirst - kThirstDrainPerSec *
                                                scale.NeedsDrain * dt);

        const bool sprinting =
            creature.GetLocomotionFacts().state == LocomotionState::Run;
        const EnvironmentSample env = ProbeEnvironmentAtMemoized(
            world, creature.GetBodyOrigin(),
            creature.GetBounds().profile.restSizeBlocks);
        float fatigueGain = 0.f;
        if (sprinting)
        {
          fatigueGain += kFatigueSprintPerSec;
        }
        if (env.inWater)
        {
          fatigueGain += kFatigueSwimPerSec;
          // W6.1 (water audit E-4): breath drains only when the head is
          // submerged — wading in waist-deep water must not drown.
          if (env.headInWater)
          {
            if (scale.BreathDrain > 0.f)
            {
              v.breath = std::max(0.f, v.breath - kBreathDrainPerSec *
                                                      scale.BreathDrain * dt);
              if (v.breath <= 0.f && scale.DrownDamage)
              {
                if (ApplyDamage(world, creature, kStarveDamagePerSec * dt,
                                mode))
                {
                  toRemove.push_back(creature.GetId());
                }
              }
            }
            else
            {
              v.breath = v.maxBreath;
            }
          }
          else
          {
            v.breath =
                std::min(v.maxBreath, v.breath + kBreathRecoverPerSec * dt);
          }
        }
        else
        {
          v.breath =
              std::min(v.maxBreath, v.breath + kBreathRecoverPerSec * dt);
        }

        if (fatigueGain > 0.f && scale.FatigueGain > 0.f)
        {
          v.fatigue = std::min(v.maxFatigue, v.fatigue + fatigueGain *
                                                             scale.FatigueGain *
                                                             endMul * dt);
        }
        else if (fatigueGain <= 0.f)
        {
          v.fatigue = std::max(0.f, v.fatigue - kFatigueRecoverPerSec * dt);
        }

        if (scale.NeedsDrain > 0.f && (v.satiety <= 0.f || v.thirst <= 0.f))
        {
          if (ApplyDamage(world, creature, kStarveDamagePerSec * dt, mode))
          {
            toRemove.push_back(creature.GetId());
          }
        }
        v.ClampCurrents();
      });

  for (CreatureId id : toRemove)
  {
    world.RemoveCreature(id);
  }
}

bool CreatureVitalsSystem::ApplyDamage(UWorld &world, UCreature &target,
                                       float amount, WorldGameMode mode,
                                       const char *reason,
                                       CreatureId attackerId)
{
  if (amount <= 0.f)
  {
    return false;
  }
  // Runtime issue 4: Creative immortality belongs to player characters
  // only - creatures stay damageable so player attacks land.
  if (mode == WorldGameMode::Creative && target.IsPlayerCharacter())
  {
    return false;
  }
  CreatureVitals &v = target.GetVitals();
  float mitigated = amount;
  // reason "influence": already group-mitigated (ResolveHitParams). Other
  // reasons (starve/drown/status/null) still use flat armor*0.5.
  const bool pre_mitigated = reason && (std::strcmp(reason, "influence") == 0);
  if (!pre_mitigated)
  {
    mitigated = std::max(0.f, amount - v.armor * 0.5f);
  }
  // Luck: small chance to shrug off a hit.
  if (target.GetAttributes().luck >= 18 && mitigated > 0.f)
  {
    const int roll = std::uniform_int_distribution<int>{0, 99}(VitalsRng());
    if (roll < target.GetAttributes().luck)
    {
      return false;
    }
  }
  v.health = std::max(0.f, v.health - mitigated);
  target.NotifyDamaged(attackerId);
  if (attackerId != 0)
  {
    world.NoteCreatureHurt(attackerId, target);
  }
  if (v.health <= 0.f)
  {
    return HandleLethal(world, target, mode);
  }
  // Hurt cry at the survivor, synced to the damage application.
  if (HurtIsAudible(target.GetFootstepAudioState(), mitigated))
  {
    UAudioEvent audio;
    audio.Kind = AudioEventKind::CreatureHurt;
    audio.SetSubject(target.GetTypeId());
    const glm::vec3 pos = target.GetBodyOrigin();
    audio.X = pos.x;
    audio.Y = pos.y;
    audio.Z = pos.z;
    audio.EntityId = static_cast<std::uint32_t>(target.GetId());
    UAudioApi::Post(audio);
  }
  return false;
}

bool CreatureVitalsSystem::HandleLethal(UWorld &world, UCreature &target,
                                        WorldGameMode mode)
{
  // Runtime issue 4: creative resurrection protects player characters only;
  // creatures die normally so player attacks can finish them.
  if (mode == WorldGameMode::Creative && target.IsPlayerCharacter())
  {
    target.GetVitals().health = target.GetVitals().maxHealth;
    return false;
  }
  CreatureVitals &v = target.GetVitals();
  v.fatalWounds = std::min(v.maxFatalWounds, v.fatalWounds + 1);
  if (v.fatalWounds >= v.maxFatalWounds)
  {
    if (target.IsPlayerCharacter())
    {
      // Permanent death: keep entity, show death UI (Application), low HP.
      v.FillFull();
      v.fatalWounds = v.maxFatalWounds;
      v.health = 1.f;
      v.satiety = 0.f;
      v.thirst = 0.f;
      world.SetPlayerDead(true);
      if (world.GetDifficulty() == WorldDifficulty::Hardcore)
      {
        world.SetHardcoreDead(true);
        world.PersistWorldMetadata();
      }
      return false;
    }
    // True death: the caller removes the body; the cry fires here once.
    {
      UAudioEvent audio;
      audio.Kind = AudioEventKind::CreatureDeath;
      audio.SetSubject(target.GetTypeId());
      const glm::vec3 pos = target.GetBodyOrigin();
      audio.X = pos.x;
      audio.Y = pos.y;
      audio.Z = pos.z;
      audio.EntityId = static_cast<std::uint32_t>(target.GetId());
      UAudioApi::Post(audio);
    }
    return true;
  }
  v.FillFull();
  v.health = v.maxHealth;
  const glm::vec3 spawn = world.GetSpawnPoint();
  target.SetBodyOrigin(
      glm::vec3(spawn.x, spawn.y - target.GetEyeOffset().y, spawn.z));
  return false;
}

} // namespace cutum
