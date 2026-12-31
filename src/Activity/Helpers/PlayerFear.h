#ifndef PLAYER_FEAR_H
#define PLAYER_FEAR_H

#include "Activity/IUCreatureActivitySink.h"
#include "Creatures/Bonds/CreatureBond.h"

namespace cutum
{

/// Distance at which this animal runs from the player as the player moves now.
/// Food in the hand calms it, unless the player comes running.
inline float PlayerFearRadius(const CreatureActivityView &view,
                              const CreatureBehaviorSnapshot &snapshot,
                              const ControlledCreatureInfo &player,
                              const IUCreatureActivitySink &sink)
{
  const float radius = BondRules::FearRadius(snapshot.ecology.wariness,
                                             view.trust, player.gait);
  if (view.tame || radius <= 0.f ||
      (player.gait != PlayerGait::Sprint &&
       view.trust > BondRules::kDistrust && sink.SeesTreat(view.Id)))
  {
    return 0.f;
  }
  return radius;
}

} // namespace cutum

#endif
