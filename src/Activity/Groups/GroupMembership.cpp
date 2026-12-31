#include "Activity/Groups/GroupMembership.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivitySteering.h"

namespace cutum
{
namespace
{

constexpr float kKinRadius = 16.f;
constexpr float kLeaderReach = 40.f;
constexpr float kLostLimitSec = 15.f;

} // namespace

void MaintainGroup(GroupMemberState &state, const CreatureActivityView &view,
                   const CreatureBehaviorSnapshot &snapshot,
                   IUWorldPerception &perception, IUCreatureActivitySink &sink,
                   float dt)
{
  UCreatureGroupRegistry *groups = sink.Groups();
  if (!groups || snapshot.ecology.groupMax <= 1 || view.tame)
  {
    return;
  }
  if (const CreatureId leader = groups->LeaderToFollow(view.Id))
  {
    const std::optional<glm::vec3> at = perception.GetCreatureBodyOrigin(leader);
    const bool lost =
        !at || glm::distance(*at, view.bodyOrigin) > kLeaderReach;
    state.lostSec = lost ? state.lostSec + dt : 0.f;
    if (state.lostSec > kLostLimitSec)
    {
      groups->Leave(view.Id);
      state = GroupMemberState{};
    }
    return;
  }
  const UCreatureGroupRegistry::Group *own = groups->Find(view.Id);
  if (own && own->members.size() > 1)
  {
    return; // leads a group
  }
  state.searchSec -= dt;
  if (state.searchSec > 0.f)
  {
    return;
  }
  state.searchSec =
      std::uniform_real_distribution<float>(3.f, 6.f)(ActivitySteeringRng());
  const std::size_t limit = static_cast<std::size_t>(snapshot.ecology.groupMax);
  for (const CreatureNeighborView &neighbor :
       perception.QueryCreatureNeighborsInRadius(view.bodyOrigin, kKinRadius,
                                                 view.Id))
  {
    if (const auto *kin = groups->Find(neighbor.Id))
    {
      if (kin->species == view.typeId && kin->members.size() < limit &&
          groups->Join(groups->GroupOf(neighbor.Id), view.Id, view.typeId))
      {
        return;
      }
      continue;
    }
    const auto other = sink.GetCreatureView(neighbor.Id);
    if (other && other->typeId == view.typeId && !other->possessed &&
        !other->tame)
    {
      const auto group = groups->Create(neighbor.Id, view.typeId);
      groups->Join(group, view.Id, view.typeId);
      return;
    }
  }
}

std::optional<GroupLead> LeadFor(CreatureId id, IUCreatureActivitySink &sink)
{
  UCreatureGroupRegistry *groups = sink.Groups();
  const CreatureId leader = groups ? groups->LeaderToFollow(id) : 0;
  const std::optional<glm::vec3> at =
      leader ? sink.LeaderOrigin(leader) : std::nullopt;
  const UCreatureGroupRegistry::Group *group = at ? groups->Find(id) : nullptr;
  if (!group)
  {
    return std::nullopt;
  }
  GroupLead lead;
  lead.pos = *at;
  lead.courseDir = group->course.dir;
  lead.moving = group->course.moving;
  lead.perched = group->course.perched;
  lead.groupSize = group->members.size();
  return lead;
}

} // namespace cutum
