#ifndef FEEDING_ACTIONS_H
#define FEEDING_ACTIONS_H

#include "Activity/Ecology/EcologyBrain.h"

namespace cutum
{

/// Hungry below, full above.
constexpr float kHungry = 0.5f;
constexpr float kStarving = 0.2f;
constexpr float kFull = 0.95f;

/// Walks to a plant of its diet and eats it.
class UGrazeAction : public IUEcologyAction
{
public:
  float Consider(EcologyTurn &turn) const override;
  bool Tick(EcologyTurn &turn) const override;
};

/// Nothing to eat around: leaves for another place in long straight legs. The
/// herd follows its leader, so only leaders and loners decide this.
class UTrekAction : public IUEcologyAction
{
public:
  float Consider(EcologyTurn &turn) const override;
  bool Tick(EcologyTurn &turn) const override;
};

} // namespace cutum

#endif
