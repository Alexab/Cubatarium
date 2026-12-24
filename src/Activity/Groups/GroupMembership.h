#ifndef GROUP_MEMBERSHIP_H
#define GROUP_MEMBERSHIP_H

#include "Activity/Groups/GroupSteering.h"
#include "Activity/IUCreatureActivitySink.h"
#include "Activity/IUWorldPerception.h"
#include <optional>

namespace cutum
{

struct GroupMemberState
{
  /// Until the next look for kin.
  float searchSec{1.f};
  /// How long the leader has been out of reach.
  float lostSec{0.f};
};

/// Loners of a social species join kin nearby, stragglers give up on a leader
/// they cannot reach. Rare and cheap: one neighbour query every few seconds,
/// and only while alone.
void MaintainGroup(GroupMemberState &state, const CreatureActivityView &view,
                   const CreatureBehaviorSnapshot &snapshot,
                   IUWorldPerception &perception, IUCreatureActivitySink &sink,
                   float dt);

/// Null for loners, leaders and while the leader cannot lead (carried by the
/// player, possessed, gone).
std::optional<GroupLead> LeadFor(CreatureId id, IUCreatureActivitySink &sink);

} // namespace cutum

#endif
