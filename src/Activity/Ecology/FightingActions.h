#ifndef FIGHTING_ACTIONS_H
#define FIGHTING_ACTIONS_H

#include "Activity/Ecology/EcologyBrain.h"

namespace cutum
{

/// Turns on whoever hurt it, or a companion.
class UDefendAction : public IUEcologyAction
{
public:
  float Consider(EcologyTurn &turn) const override;
  bool Tick(EcologyTurn &turn) const override;
};

/// Hungry hunters pick prey nearby and chase it together. A bold species that
/// starves goes for the player if it has the advantage.
class UHuntAction : public IUEcologyAction
{
public:
  float Consider(EcologyTurn &turn) const override;
  bool Tick(EcologyTurn &turn) const override;
};

} // namespace cutum

#endif
