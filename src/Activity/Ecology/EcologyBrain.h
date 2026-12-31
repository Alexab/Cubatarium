#ifndef ECOLOGY_BRAIN_H
#define ECOLOGY_BRAIN_H

#include "Activity/Brain/CreatureActivityBlackboard.h"
#include "Activity/IUCreatureActivitySink.h"
#include "Activity/IUWorldPerception.h"
#include <memory>
#include <vector>

namespace cutum
{

/// Everything an action may look at and use on one tick of one animal.
struct EcologyTurn
{
  const CreatureActivityView &view;
  const CreatureBehaviorSnapshot &snapshot;
  UCreatureActivityBlackboard &memory;
  IUWorldPerception &perception;
  IUCreatureActivitySink &sink;
  float dt{0.f};
};

/// One thing an animal can do. Actions keep no state of their own: it lives in
/// the animal's memory, so one object serves the whole species.
class IUEcologyAction
{
public:
  virtual ~IUEcologyAction() = default;
  /// Looks around and says how much it wants this now; 0: not at all. Called
  /// on every tick for every action, so searches run on timers and each action
  /// writes only its own part of the memory.
  virtual float Consider(EcologyTurn &turn) const = 0;
  /// Gives the order. False when it turned out impossible.
  virtual bool Tick(EcologyTurn &turn) const = 0;
};

/// The level above the basic brain, for species with a diet or a temper: does
/// the most wanted action. New behaviour is a new action in the list.
class UEcologyBrain
{
public:
  UEcologyBrain();

  static bool Serves(const CreatureBehaviorSnapshot &snapshot)
  {
    return snapshot.ecology.diet ||
           snapshot.ecology.temper != CreatureTemper::Timid;
  }
  /// It would rather fight its attacker than run.
  static bool StandsUp(const CreatureActivityView &view,
                       const CreatureBehaviorSnapshot &snapshot,
                       const IUCreatureActivitySink &sink);
  /// False when there is nothing to do: the animal roams or rests.
  bool Tick(EcologyTurn turn) const;

private:
  std::vector<std::unique_ptr<IUEcologyAction>> Actions;
};

} // namespace cutum

#endif
