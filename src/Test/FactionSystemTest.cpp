#include "Creatures/Core/NpcProfile.h"
#include "Creatures/Factions/FactionSystem.h"

#include <iostream>
#include <nlohmann/json.hpp>

namespace
{

void Expect(bool cond, const char *msg, int &failures)
{
  if (!cond)
  {
    std::cerr << "faction_system_test: FAILED: " << msg << '\n';
    ++failures;
  }
}

} // namespace

int main()
{
  using namespace cutum;
  int failures = 0;

  UFactionSystem factions;

  // 1. Default relation matrix
  Expect(factions.GetRelation(FactionId::Player, FactionId::Villagers, 1) ==
             FactionRelation::Friendly,
         "Player friendly to Villagers by default", failures);
  Expect(factions.GetRelation(FactionId::Villagers, FactionId::Traders) ==
             FactionRelation::Allied,
         "Villagers allied with Traders", failures);
  Expect(factions.GetRelation(FactionId::Bandits, FactionId::Player, 1) ==
             FactionRelation::Hostile,
         "Bandits hostile to Player", failures);
  Expect(factions.GetRelation(FactionId::Bandits, FactionId::Villagers) ==
             FactionRelation::Hostile,
         "Bandits hostile to Villagers", failures);
  Expect(factions.GetRelation(FactionId::Bandits, FactionId::Monsters) ==
             FactionRelation::Hostile,
         "Bandits hostile to Monsters", failures);

  // 2. Per-(playerId, faction/settlement) reputation isolation (MP-0 #2)
  factions.AdjustReputation(100, FactionId::Villagers, -30);
  Expect(factions.GetRelation(FactionId::Villagers, FactionId::Player, 100) ==
             FactionRelation::Hostile,
         "Player 100 becomes hostile after -30 rep", failures);
  Expect(factions.GetRelation(FactionId::Villagers, FactionId::Player, 200) ==
             FactionRelation::Friendly,
         "Player 200 remains friendly independently (MP-0 #2)", failures);

  // Settlement-specific reputation overrides combined mood
  factions.AdjustSettlementReputation(200, 42, 30);
  Expect(factions.GetRelation(FactionId::Villagers, FactionId::Player, 200, 42) ==
             FactionRelation::Allied,
         "Player 200 allied in settlement 42", failures);
  Expect(factions.GetRelation(FactionId::Villagers, FactionId::Player, 200, 99) ==
             FactionRelation::Friendly,
         "Player 200 still Friendly in settlement 99", failures);

  // 3. Peaceful safety guard
  Expect(!factions.IsHostile(FactionId::Bandits, FactionId::Player, 1, 0, true,
                             false),
         "Bandits do not aggress Peaceful/Creative player", failures);
  Expect(factions.IsHostile(FactionId::Bandits, FactionId::Player, 1, 0, true,
                            true),
         "Bandits aggress Survival player", failures);

  // 4. Allied alarm radius & expiration
  factions.RaiseAlarm(FactionId::Traders, glm::vec3(10.f, 0.f, 10.f), 555,
                      28.f, 10.f);
  const auto nearbyGuardAlarm =
      factions.FindActiveAlarm(FactionId::Villagers, glm::vec3(25.f, 0.f, 10.f));
  Expect(nearbyGuardAlarm.has_value() && nearbyGuardAlarm->AggressorId == 555,
         "Allied Villagers hear Traders alarm within 28 blocks", failures);
  const auto farGuardAlarm =
      factions.FindActiveAlarm(FactionId::Villagers, glm::vec3(60.f, 0.f, 10.f));
  Expect(!farGuardAlarm.has_value(),
         "Villagers outside alarm radius do not trigger", failures);
  factions.Tick(11.f);
  Expect(!factions.FindActiveAlarm(FactionId::Villagers, glm::vec3(12.f, 0.f, 10.f)).has_value(),
         "Expired alarm clears after duration", failures);

  // 5. Persistence round trip (UFactionSystem + NpcProfile)
  nlohmann::json saved;
  factions.Serialize(saved);
  UFactionSystem restored;
  restored.Deserialize(saved);
  Expect(restored.GetReputation(100, FactionId::Villagers) == -30 &&
             restored.GetSettlementReputation(200, 42) == 30,
         "FactionSystem reputation round trips through JSON", failures);

  NpcProfile profile;
  profile.RoleId = "bandit_archer";
  profile.Faction = FactionId::Bandits;
  profile.DisplayName = GenerateNpcDisplayName("bandit_archer", "male", 77);
  profile.AppearanceSeed = 77;
  profile.SettlementId = 12;
  profile.OwnerId = 0;
  profile.HomePos = glm::vec3(10.f, 64.f, -20.f);
  profile.HasHome = true;
  profile.PatrolRoute = {glm::vec3(10, 64, -20), glm::vec3(20, 64, -20)};
  profile.Order = CompanionOrder::GuardArea;
  nlohmann::json pj = profile;
  const NpcProfile roundTripped = pj.get<NpcProfile>();
  Expect(roundTripped.RoleId == "bandit_archer" &&
             roundTripped.Faction == FactionId::Bandits &&
             roundTripped.DisplayName == profile.DisplayName &&
             roundTripped.HasHome && roundTripped.PatrolRoute.size() == 2 &&
             roundTripped.Order == CompanionOrder::GuardArea,
         "NpcProfile JSON round trip", failures);

  if (failures != 0)
    return 1;
  std::cout << "faction_system_test: OK\n";
  return 0;
}
