#include "Activity/Groups/CreatureGroupRegistry.h"
#include <algorithm>
#include <tuple>

namespace cutum
{

UCreatureGroupRegistry::GroupId
UCreatureGroupRegistry::Create(CreatureId first, const std::string &species)
{
  if (first == 0)
  {
    return 0;
  }
  Leave(first);
  // An old world may already use high or sparse group numbers.
  while (NextId == 0 || Groups.count(NextId))
  {
    ++NextId;
  }
  const GroupId group = NextId++;
  Groups[group].species = species;
  Groups[group].members.push_back(first);
  Membership[first] = group;
  return group;
}

bool UCreatureGroupRegistry::Join(GroupId group, CreatureId id,
                                  const std::string &species)
{
  if (id == 0 || Groups.count(group) == 0 ||
      Groups[group].species != species)
  {
    return false;
  }
  if (GroupOf(id) == group)
  {
    return true;
  }
  Leave(id);
  // Leaving can only remove the creature's own old group, never this one.
  Groups[group].members.push_back(id);
  Membership[id] = group;
  return true;
}

void UCreatureGroupRegistry::Restore(GroupId group, CreatureId id,
                                     const std::string &species)
{
  if (group == 0 || id == 0)
  {
    return;
  }
  NextId = std::max(NextId, group + 1);
  if (Groups.count(group) == 0)
  {
    Groups[group].species = species;
  }
  Join(group, id, species);
  if (Groups[group].members.empty())
  {
    Groups.erase(group);
  }
}

void UCreatureGroupRegistry::RestoreMembers(std::vector<SavedMember> members)
{
  std::sort(members.begin(), members.end(),
            [](const SavedMember &a, const SavedMember &b)
            {
              return std::tie(a.group, a.order, a.id) <
                     std::tie(b.group, b.order, b.id);
            });
  for (const auto &member : members)
  {
    Restore(member.group, member.id, member.species);
  }
}

void UCreatureGroupRegistry::Leave(CreatureId id)
{
  const auto own = Membership.find(id);
  if (own == Membership.end())
  {
    return;
  }
  const auto it = Groups.find(own->second);
  Membership.erase(own);
  if (it == Groups.end())
  {
    return;
  }
  Group &group = it->second;
  const bool led = group.Leader() == id;
  group.members.erase(
      std::remove(group.members.begin(), group.members.end(), id),
      group.members.end());
  if (group.members.empty())
  {
    Groups.erase(it);
  }
  else if (led)
  {
    // The old leader may have been sitting or heading off a cliff edge.
    group.course = Course{};
  }
}

void UCreatureGroupRegistry::Clear()
{
  Groups.clear();
  Membership.clear();
  NextId = 1;
}

UCreatureGroupRegistry::GroupId
UCreatureGroupRegistry::GroupOf(CreatureId id) const
{
  const auto it = Membership.find(id);
  return it != Membership.end() ? it->second : 0;
}

const UCreatureGroupRegistry::Group *
UCreatureGroupRegistry::Find(CreatureId id) const
{
  const auto it = Groups.find(GroupOf(id));
  return it != Groups.end() ? &it->second : nullptr;
}

UCreatureGroupRegistry::Group *
UCreatureGroupRegistry::FindMutable(CreatureId id)
{
  const auto it = Groups.find(GroupOf(id));
  return it != Groups.end() ? &it->second : nullptr;
}

CreatureId UCreatureGroupRegistry::LeaderToFollow(CreatureId id) const
{
  const Group *group = Find(id);
  return group && group->Leader() != id ? group->Leader() : 0;
}

std::size_t UCreatureGroupRegistry::IndexOf(CreatureId id) const
{
  const Group *group = Find(id);
  if (!group)
  {
    return 0;
  }
  return static_cast<std::size_t>(
      std::find(group->members.begin(), group->members.end(), id) -
      group->members.begin());
}

void UCreatureGroupRegistry::PublishCourse(CreatureId id, const Course &course)
{
  if (Group *group = FindMutable(id); group && group->Leader() == id)
  {
    group->course = course;
  }
}

void UCreatureGroupRegistry::RaiseAlarm(CreatureId id, CreatureId threat,
                                        const glm::vec3 &at, float sec)
{
  if (Group *group = FindMutable(id))
  {
    group->alarmBy = threat;
    group->alarmAt = at;
    group->alarmSec = std::max(group->alarmSec, sec);
  }
}

void UCreatureGroupRegistry::ShareTarget(CreatureId id, CreatureId target,
                                         float sec)
{
  if (Group *group = FindMutable(id))
  {
    group->target = target;
    group->targetSec = sec;
  }
}

void UCreatureGroupRegistry::Tick(float dt)
{
  for (auto &[id, group] : Groups)
  {
    group.alarmSec = std::max(0.f, group.alarmSec - dt);
    group.targetSec = std::max(0.f, group.targetSec - dt);
    if (group.targetSec <= 0.f)
    {
      group.target = 0;
    }
  }
}

std::size_t UCreatureGroupRegistry::CompanionCount() const
{
  std::size_t count = 0;
  for (const auto &[id, group] : Groups)
  {
    count += group.members.size() > 1 ? group.members.size() : 0;
  }
  return count;
}

} // namespace cutum
