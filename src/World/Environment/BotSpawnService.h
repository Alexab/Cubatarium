#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Core/NpcProfile.h"
#include "Creatures/Factions/FactionTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

namespace cutum
{

class UWorld;
class UCreature;

struct BotSpawnSpec
{
  std::string RoleId{"companion"};
  glm::vec3 BodyOrigin{0.f};
  uint64_t Seed{0};
  std::optional<FactionId> FactionOverride;
  CreatureId OwnerId{0};
  uint64_t SettlementId{0};
  std::optional<glm::vec3> HomePos;
  std::optional<glm::vec3> WorkPos;
  std::optional<glm::vec3> BedPos;
  std::vector<glm::vec3> PatrolRoute;
  CreatureSpawnSource Source{CreatureSpawnSource::CreativeManual};
};

class UBotSpawnService
{
public:
  /// Equips realistic role-specific tools, weapons, armor, and rations in
  /// `creature`'s real UCreatureInventory.
  static void ApplyRoleStarterKit(UWorld &world, UCreature &creature,
                                  const std::string &roleId);

  /// Configures an existing creature as a scenario NPC role (appearance,
  /// NpcProfile, starter kit, `"npc_role"` activity binding).
  static bool ApplyRoleToCreature(
      UWorld &world, UCreature &creature, const std::string &roleId,
      uint64_t seed = 0,
      std::optional<FactionId> factionOverride = std::nullopt,
      bool grantStarterKit = true);

  /// Spawns a fully configured modular role bot at `spec.BodyOrigin`.
  static CreatureId SpawnRoleBot(UWorld &world, const BotSpawnSpec &spec);
};

} // namespace cutum
