#ifndef BOND_ACTIONS_H
#define BOND_ACTIONS_H

#include "Activity/Ecology/EcologyBrain.h"

namespace cutum
{

/// Comes to the player who holds its food.
class ULureAction : public IUEcologyAction
{
public:
  float Consider(EcologyTurn &turn) const override;
  bool Tick(EcologyTurn &turn) const override;
};

/// Fed by hand: goes to another one that was, and they have young.
class UCourtAction : public IUEcologyAction
{
public:
  float Consider(EcologyTurn &turn) const override;
  bool Tick(EcologyTurn &turn) const override;
};

/// A pet keeps to its owner, or stays where it was told to.
class UPetAction : public IUEcologyAction
{
public:
  float Consider(EcologyTurn &turn) const override;
  bool Tick(EcologyTurn &turn) const override;
};

} // namespace cutum

#endif
