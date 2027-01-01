#include "Activity/CreatureActivityRegistry.h"
#include "Activity/Agents/BotPlayerActivityAgent.h"
#include "Activity/Agents/FleeActivityAgent.h"
#include "Activity/Agents/MeleeAttackActivityAgent.h"
#include "Activity/Agents/NpcRoleActivityAgent.h"
#include "Activity/Agents/WanderActivityAgent.h"
#include "Activity/CreatureActivityDirector.h"
#include <memory>

namespace cutum
{

void RegisterDefaultCreatureActivityAgents(UCreatureActivityDirector &director)
{
  // Peaceful roamers run from whoever hurt them; shy ones also from the player.
  director.RegisterAgent(
      std::make_unique<UFleeActivityAgent>("wander", SimpleFsmMode::Panic));
  director.RegisterAgent(
      std::make_unique<UFleeActivityAgent>("flee", SimpleFsmMode::Flee));
  director.RegisterAgent(std::make_unique<UMeleeAttackActivityAgent>());
  director.RegisterAgent(std::make_unique<UBotPlayerActivityAgent>());
  director.RegisterAgent(std::make_unique<UNpcRoleActivityAgent>());
}

} // namespace cutum
