#ifndef CREATURE_BONDS_H
#define CREATURE_BONDS_H

#include "Activity/CreatureActivityTypes.h"
#include <cstddef>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cutum
{

class UCreature;
class UWorld;
struct CreatureBond;

/// What passes between the player and animals: feeding by hand, pets, young.
/// The state of each animal is its CreatureBond; this does the deeds. Owned
/// by the world's environment; brains reach it through the sink.
class UCreatureBonds
{
public:
  /// What using the held item on a creature means.
  enum class Offer : uint8_t
  {
    None,
    Feed,
    TellToWait,
    TellToFollow
  };

  void Tick(UWorld &world, float dt);
  /// Accelerated aging for the flight probe uses the same collision checks.
  static void AdvanceGrowth(const UWorld &world, UCreature &creature, float dt);

  Offer WhatUseDoes(const UWorld &world, const UCreature &actor,
                    const UCreature &target) const;
  /// Does it; the answer is for the player to read, empty for Offer::None.
  std::string Use(UWorld &world, UCreature &actor, UCreature &target);

  /// Leaves its pack and grows tougher: a wild wolf falls to one zombie.
  static void MakePet(UWorld &world, UCreature &animal,
                      CreatureId ownerId = 0);

  /// The player nearby holds something this animal eats.
  bool SeesTreat(const UWorld &world, const UCreature &animal) const;
  /// True when a specific actor (player or shepherd bot) holds a treat nearby.
  bool SeesTreatFrom(const UWorld &world, const UCreature &animal,
                     const UCreature &actor) const;
  /// Resolves the live owner of a bonded/tamed creature (ownerId if set, else
  /// legacy fallback to the controlled player).
  static const UCreature *ResolveOwner(const UWorld &world,
                                       const CreatureBond &bond);
  void NoteHurt(UWorld &world, CreatureId attacker, UCreature &victim);
  /// Whom pets drive off: who hurt their owner, or the monster the owner hit.
  CreatureId GuardTarget() const { return GuardSec > 0.f ? Enemy : 0; }
  /// Per-owner guard target for multi-owner pets (player or shepherd bot).
  CreatureId GuardTargetForOwner(CreatureId ownerId) const;
  /// Updates owner bindings across live guard records when a bot restores.
  void RemapOwner(CreatureId oldOwnerId, CreatureId newOwnerId);

  CreatureId FindMate(const UWorld &world, const UCreature &animal) const;
  /// Two that courted have met. The young comes on the next tick: brains, who
  /// report this, are in the middle of a pass over all creatures.
  void NoteMeeting(CreatureId first, CreatureId second);

  void Clear();
  std::size_t BornCount() const { return Born; }

private:
  bool BringPet(UWorld &world, UCreature &pet) const;
  /// False: not now, or no room.
  bool Breed(UWorld &world, UCreature &first, UCreature &second);

  CreatureId Enemy{0};
  float GuardSec{0.f};
  struct OwnerGuardState
  {
    CreatureId Enemy{0};
    float RemainingSec{0.f};
  };
  std::unordered_map<CreatureId, OwnerGuardState> OwnerGuards;
  float SecondSec{0.f};
  std::size_t Born{0};
  std::vector<std::pair<CreatureId, CreatureId>> Meetings;
};

} // namespace cutum

#endif
