#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/NpcProfile.h"
#include <string>

namespace cutum
{

class UWorld;

/// World-level social NPC interaction coordinator (MP-0 #6: explicit
/// `(playerId, npcId)` entry points, zero reliance on singleton player).
class UNpcInteractionRouter
{
public:
  static constexpr float kInteractReachBlocks = 4.5f;
  static constexpr int kRecruitCostCoins = 10;
  static constexpr int kRecruitMinReputation = 15;

  static bool CanInteract(const UWorld &world, CreatureId playerId,
                          CreatureId npcId);

  /// Generates a short role greeting + directional rumor toward the nearest
  /// registered settlement/POI (village, dock, hunter lodge, or bandit camp).
  static std::string BuildGreetingAndRumor(const UWorld &world,
                                           CreatureId playerId,
                                           CreatureId npcId);

  /// Gives 1 item from `playerId`'s active hotbar slot to `npcId`, increasing
  /// faction reputation when appropriate.
  static bool GiveActiveItemAsGift(UWorld &world, CreatureId playerId,
                                   CreatureId npcId, std::string &outMessage);

  /// Recruits a willing non-hostile villager/hunter/guard as `playerId`'s
  /// companion (requires Friendly reputation >= 15 OR 10 `coin`).
  static bool TryRecruitCompanion(UWorld &world, CreatureId playerId,
                                  CreatureId npcId, std::string &outMessage);

  /// Sets Follow / Stay / GuardHere / ReturnHome on a companion owned by
  /// `playerId`.
  static bool SetCompanionOrder(UWorld &world, CreatureId playerId,
                                CreatureId npcId, CompanionOrder order,
                                std::string &outMessage);

  static bool ToggleCompanionCombatAssist(UWorld &world, CreatureId playerId,
                                          CreatureId npcId,
                                          std::string &outMessage);
};

} // namespace cutum
