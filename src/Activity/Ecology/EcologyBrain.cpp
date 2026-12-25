#include "Activity/Ecology/EcologyBrain.h"
#include "Activity/Ecology/BondActions.h"
#include "Activity/Ecology/FeedingActions.h"
#include "Activity/Ecology/FightingActions.h"

namespace cutum
{

UEcologyBrain::UEcologyBrain()
{
  Actions.push_back(std::make_unique<UDefendAction>());
  Actions.push_back(std::make_unique<UCourtAction>());
  Actions.push_back(std::make_unique<UPetAction>());
  Actions.push_back(std::make_unique<ULureAction>());
  Actions.push_back(std::make_unique<UHuntAction>());
  Actions.push_back(std::make_unique<UGrazeAction>());
  Actions.push_back(std::make_unique<UTrekAction>());
}

bool UEcologyBrain::StandsUp(const CreatureActivityView &view,
                             const CreatureBehaviorSnapshot &snapshot,
                             const IUCreatureActivitySink &sink)
{
  return view.attacker != 0 &&
         snapshot.ecology.temper != CreatureTemper::Timid &&
         sink.EcologyEnabled() && sink.MayFight(view.Id, view.attacker);
}

bool UEcologyBrain::Tick(EcologyTurn turn) const
{
  const IUEcologyAction *best = nullptr;
  float most = 0.f;
  for (const auto &action : Actions)
  {
    if (const float want = action->Consider(turn); want > most)
    {
      most = want;
      best = action.get();
    }
  }
  return best && best->Tick(turn);
}

} // namespace cutum
