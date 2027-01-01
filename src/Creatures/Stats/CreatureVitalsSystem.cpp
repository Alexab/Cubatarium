#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Audio/AudioApi.h"
#include "Audio/MotionAudio.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Player/User.h"
#include "Game/ModePolicy.h"
#include "Render/Camera/Camera.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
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

// Familiar voxel sandbox pacing: ~41 min idle satiety, ~30 min idle thirst;
// active sprinting/swimming increases consumption moderately.
constexpr float kSatietyDrainPerSec = 0.04f;
constexpr float kThirstDrainPerSec = 0.055f;
constexpr float kExertionSatietyDrainPerSec = 0.05f;
constexpr float kExertionThirstDrainPerSec = 0.07f;
constexpr float kStarveDamagePerSec = 2.0f;
constexpr float kFatigueRecoverPerSec = 5.0f;
constexpr float kFatigueSprintPerSec = 7.5f;
constexpr float kFatigueSwimPerSec = 4.5f;
constexpr float kBreathDrainPerSec = 6.0f;
constexpr float kBreathRecoverPerSec = 20.0f;
constexpr float kPeacefulRegenPerSec = 4.0f;
constexpr float kWellFedRegenPerSec = 1.5f;
constexpr float kWellFedThreshold = 75.0f;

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

bool ReasonBypassesFlatArmor(const char *reason)
{
  if (!reason || !*reason)
  {
    return false;
  }
  return std::strcmp(reason, "influence") == 0 ||
         std::strcmp(reason, "starve") == 0 ||
         std::strcmp(reason, "dehydrate") == 0 ||
         std::strcmp(reason, "drown") == 0 ||
         std::strcmp(reason, "fall") == 0 ||
         std::strcmp(reason, "status") == 0 ||
         std::strcmp(reason, "lava") == 0 ||
         std::strcmp(reason, "fire") == 0 ||
         std::strcmp(reason, "suffocate") == 0 ||
         std::strcmp(reason, "exposure") == 0 ||
         std::strcmp(reason, "command") == 0;
}

bool ReasonIsNonCombatHazard(const char *reason)
{
  if (!reason || !*reason)
  {
    return false;
  }
  return std::strcmp(reason, "starve") == 0 ||
         std::strcmp(reason, "dehydrate") == 0 ||
         std::strcmp(reason, "drown") == 0 ||
         std::strcmp(reason, "fall") == 0 ||
         std::strcmp(reason, "status") == 0 ||
         std::strcmp(reason, "lava") == 0 ||
         std::strcmp(reason, "fire") == 0 ||
         std::strcmp(reason, "suffocate") == 0 ||
         std::strcmp(reason, "exposure") == 0 ||
         std::strcmp(reason, "command") == 0;
}

const char *DeathCauseLabelForReason(const char *reason)
{
  if (!reason || !*reason)
  {
    return "Fatal wounds";
  }
  if (std::strcmp(reason, "fall") == 0)
    return "Fell from a high place";
  if (std::strcmp(reason, "drown") == 0)
    return "Drowned";
  if (std::strcmp(reason, "starve") == 0)
    return "Starved to death";
  if (std::strcmp(reason, "dehydrate") == 0)
    return "Died of thirst";
  if (std::strcmp(reason, "lava") == 0)
    return "Burned in lava";
  if (std::strcmp(reason, "fire") == 0)
    return "Burned to death";
  if (std::strcmp(reason, "suffocate") == 0)
    return "Suffocated in a wall";
  if (std::strcmp(reason, "influence") == 0)
    return "Slain in combat";
  if (std::strcmp(reason, "status") == 0)
    return "Succumbed to effects";
  if (std::strcmp(reason, "command") == 0)
    return "Killed by command";
  return "Fatal wounds";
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
        if (creature.IsPlayerCharacter() && world.IsPlayerDead())
        {
          return;
        }
        CreatureVitals &v = creature.GetVitals();
        const CreatureAttributes &a = creature.GetAttributes();
        const float endMul =
            1.f / std::max(0.5f, 0.5f + static_cast<float>(a.endurance) / 20.f);

        const bool sprinting =
            creature.GetLocomotionFacts().state == LocomotionState::Run;
        const EnvironmentSample env = ProbeEnvironmentAtMemoized(
            world, creature.GetBodyOrigin(),
            creature.GetBounds().profile.restSizeBlocks);

        if (difficulty == WorldDifficulty::Peaceful)
        {
          v.satiety = std::min(v.maxSatiety, v.satiety + 2.0f * dt);
          v.thirst = std::min(v.maxThirst, v.thirst + 2.0f * dt);
          v.health = std::min(v.maxHealth, v.health + kPeacefulRegenPerSec * dt);
        }
        else
        {
          const float exertion = (sprinting ? 1.0f : 0.0f) +
                                 (env.inWater ? 0.6f : 0.0f);
          v.satiety = std::max(
              0.f, v.satiety - (kSatietyDrainPerSec +
                                exertion * kExertionSatietyDrainPerSec) *
                                   scale.NeedsDrain * dt);
          v.thirst = std::max(
              0.f, v.thirst - (kThirstDrainPerSec +
                               exertion * kExertionThirstDrainPerSec) *
                                  scale.NeedsDrain * dt);
        }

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
                                mode, "drown"))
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

        const bool starving = scale.NeedsDrain > 0.f &&
                              (v.satiety <= 0.f || v.thirst <= 0.f);
        const bool lethalNeeds = TakesLethalNeedDamage(
            creature.IsPlayerCharacter(), creature.IsPossessed());
        if (fatigueGain > 0.f && scale.FatigueGain > 0.f)
        {
          v.fatigue = std::min(v.maxFatigue, v.fatigue + fatigueGain *
                                                             scale.FatigueGain *
                                                             endMul * dt);
        }
        else if (fatigueGain <= 0.f)
        {
          const float floorFatigue =
              (!lethalNeeds && starving)
                  ? v.maxFatigue * kAutonomousStarveFatigueFloorRatio
                  : 0.f;
          v.fatigue = std::max(floorFatigue,
                               v.fatigue - kFatigueRecoverPerSec * dt);
        }

        if (scale.NeedsDrain > 0.f)
        {
          if (v.satiety <= 0.f)
          {
            if (lethalNeeds)
            {
              if (ApplyDamage(world, creature, kStarveDamagePerSec * dt, mode,
                              "starve"))
              {
                toRemove.push_back(creature.GetId());
              }
            }
            else if (v.fatigue <
                     v.maxFatigue * kAutonomousStarveFatigueFloorRatio)
            {
              v.fatigue = std::min(
                  v.maxFatigue * kAutonomousStarveFatigueFloorRatio,
                  v.fatigue + kFatigueRecoverPerSec * dt);
            }
          }
          else if (v.thirst <= 0.f)
          {
            if (lethalNeeds)
            {
              if (ApplyDamage(world, creature, kStarveDamagePerSec * dt, mode,
                              "dehydrate"))
              {
                toRemove.push_back(creature.GetId());
              }
            }
            else if (v.fatigue <
                     v.maxFatigue * kAutonomousStarveFatigueFloorRatio)
            {
              v.fatigue = std::min(
                  v.maxFatigue * kAutonomousStarveFatigueFloorRatio,
                  v.fatigue + kFatigueRecoverPerSec * dt);
            }
          }
          else if (v.health > 0.f && v.health < v.maxHealth &&
                   v.satiety >= kWellFedThreshold &&
                   v.thirst >= kWellFedThreshold)
          {
            // Natural health regeneration when well-fed and hydrated.
            const float heal =
                std::min(v.maxHealth - v.health, kWellFedRegenPerSec * dt);
            v.health += heal;
            v.satiety = std::max(0.f, v.satiety - heal * 0.25f);
            v.thirst = std::max(0.f, v.thirst - heal * 0.20f);
          }
        }
        v.ClampCurrents();
      });

  for (CreatureId id : toRemove)
  {
    if (UCreature *dead = world.GetCreature(id))
    {
      world.NoteCreatureKilled(0, *dead);
    }
    world.RemoveCreature(id);
  }
}

bool CreatureVitalsSystem::ApplyDamage(UWorld &world, UCreature &target,
                                       float amount, WorldGameMode mode,
                                       const char *reason,
                                       CreatureId attackerId,
                                       bool forceBypassCreative)
{
  if (amount <= 0.f)
  {
    return false;
  }
  // Runtime issue 4: Creative immortality belongs to player characters
  // only - creatures stay damageable so player attacks land.
  if (!forceBypassCreative && mode == WorldGameMode::Creative &&
      target.IsPlayerCharacter())
  {
    return false;
  }
  if (target.IsPlayerCharacter() && world.IsPlayerDead())
  {
    return false;
  }
  CreatureVitals &v = target.GetVitals();
  float mitigated = amount;
  // Combat damage ("influence") is already group-mitigated, and environmental /
  // vitals hazards (starve/drown/fall/lava/fire/suffocate/status/command) must
  // never be zeroed out by flat per-frame armor subtraction (audit S-6).
  if (!ReasonBypassesFlatArmor(reason))
  {
    mitigated = std::max(0.f, amount - v.armor * 0.5f);
  }
  // Luck: small chance to shrug off a combat hit (never non-combat hazards).
  if (!ReasonIsNonCombatHazard(reason) && target.GetAttributes().luck >= 18 &&
      mitigated > 0.f)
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
    return HandleLethal(world, target, mode, reason, forceBypassCreative);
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
                                        WorldGameMode mode, const char *reason,
                                        bool forceBypassCreative)
{
  // Runtime issue 4: creative resurrection protects player characters only;
  // creatures die normally so player attacks can finish them.
  if (!forceBypassCreative && mode == WorldGameMode::Creative &&
      target.IsPlayerCharacter())
  {
    target.GetVitals().health = target.GetVitals().maxHealth;
    return false;
  }
  CreatureVitals &v = target.GetVitals();
  v.fatalWounds = std::min(v.maxFatalWounds, v.fatalWounds + 1);
  if (v.fatalWounds >= v.maxFatalWounds || forceBypassCreative)
  {
    if (target.IsPlayerCharacter())
    {
      world.SetLastDeathCause(DeathCauseLabelForReason(reason));
      // Drop owned inventory at death spot if keepInventory is disabled.
      if (mode == WorldGameMode::Survival && !world.GetKeepInventory())
      {
        const glm::vec3 dropPos = target.GetBodyOrigin() + glm::vec3(0, 0.5f, 0);
        auto dropped = target.GetInventory().ExtractAllOwnedEntries();
        for (auto &entry : dropped)
        {
          world.GetItemSystem().SpawnStack(dropPos, std::move(entry),
                                           InventoryDomain::Survival);
        }
      }
      // Show DeathScreen (Application); keep entity safe until Respawn.
      v.FillFull();
      v.fatalWounds = v.maxFatalWounds;
      v.health = 1.f;
      v.satiety = 0.f;
      v.thirst = 0.f;
      world.SetPlayerDead(true);
      if (world.GetDifficulty() == WorldDifficulty::Hardcore)
      {
        world.SetHardcoreDead(true);
      }
      world.PersistWorldMetadata();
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
  target.GetStatusEffects().clear();
  glm::vec3 spawn = world.GetSpawnPoint();
  if (target.IsPlayerCharacter())
  {
    if (auto user = world.GetCurrentUser(); user && user->GetPersonalSpawnPoint())
    {
      spawn = *user->GetPersonalSpawnPoint();
    }
    if (auto user = world.GetCurrentUser())
    {
      user->SetPosition(spawn);
    }
    if (auto camera = world.GetCurrentUserCamera())
    {
      camera->SetPosition(spawn);
      camera->ResetVerticalPhysics();
      camera->SuspendFallThroughUnloadedChunks();
    }
  }
  target.SetBodyOrigin(
      glm::vec3(spawn.x, spawn.y - target.GetEyeOffset().y, spawn.z));
  return false;
}

} // namespace cutum
