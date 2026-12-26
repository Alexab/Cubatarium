#ifndef CREATURE_GROUP_REGISTRY_H
#define CREATURE_GROUP_REGISTRY_H

#include "Activity/CreatureActivityTypes.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

/// Herds, schools, flocks and packs: who belongs together, who leads, and what
/// one member tells the others. Nothing here moves anybody; brains read it.
class UCreatureGroupRegistry
{
public:
  using GroupId = uint64_t;

  struct SavedMember
  {
    GroupId group;
    CreatureId id;
    std::string species;
    uint64_t order{UINT64_MAX};
  };

  struct Course
  {
    glm::vec3 dir{0.f};
    bool moving{false};
    bool perched{false};
  };

  struct Group
  {
    std::string species;
    /// In the order of joining; the first one leads.
    std::vector<CreatureId> members;
    Course course;
    /// Fright: something hurt or scared a member.
    CreatureId alarmBy{0};
    glm::vec3 alarmAt{0.f};
    float alarmSec{0.f};
    /// Prey or enemy the group goes for together.
    CreatureId target{0};
    float targetSec{0.f};

    CreatureId Leader() const { return members.empty() ? 0 : members.front(); }
  };

  GroupId Create(CreatureId first, const std::string &species);
  /// Leaves the old group first. False when the group is gone or of another
  /// species.
  bool Join(GroupId group, CreatureId id, const std::string &species);
  /// A saved membership: creates the group under its old number if needed.
  void Restore(GroupId group, CreatureId id, const std::string &species);
  /// Older saves omitted the join order. Break ties deterministically by ID.
  void RestoreMembers(std::vector<SavedMember> members);
  void Leave(CreatureId id);
  void Clear();

  GroupId GroupOf(CreatureId id) const;
  /// Null for a loner; a group may also hold one member that waits for kin.
  const Group *Find(CreatureId id) const;
  /// Whom to follow; 0 for a loner and for the leader itself.
  CreatureId LeaderToFollow(CreatureId id) const;
  /// Position in the group, 0 for the leader and for loners.
  std::size_t IndexOf(CreatureId id) const;

  /// Only the leader's word counts.
  void PublishCourse(CreatureId id, const Course &course);
  void RaiseAlarm(CreatureId id, CreatureId threat, const glm::vec3 &at,
                  float sec);
  void ShareTarget(CreatureId id, CreatureId target, float sec);
  void Tick(float dt);

  std::size_t GroupCount() const { return Groups.size(); }
  /// Creatures that have at least one companion.
  std::size_t CompanionCount() const;

private:
  Group *FindMutable(CreatureId id);

  std::unordered_map<GroupId, Group> Groups;
  std::unordered_map<CreatureId, GroupId> Membership;
  GroupId NextId{1};
};

} // namespace cutum

#endif
