#ifndef GROUP_STEERING_H
#define GROUP_STEERING_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <glm/glm.hpp>
#include <optional>

namespace cutum
{

/// What a follower knows about its leader this tick.
struct GroupLead
{
  glm::vec3 pos{0.f};
  glm::vec3 courseDir{0.f};
  bool moving{false};
  bool perched{false};
  std::size_t groupSize{1};
};

struct GroupSteer
{
  glm::vec3 dir{0.f};
  float speedScale{1.f};
};

/// Direction rules of followers. Everything is relative to the leader, so a
/// follower costs one lookup and no neighbour search.
struct GroupSteering
{
  /// A herd spreads with its number and the size of the animals.
  static float HerdRadius(std::size_t groupSize, const glm::vec3 &body)
  {
    return 3.f + 1.2f * std::sqrt(static_cast<float>(groupSize)) *
                     std::max(body.x, body.z);
  }

  /// Land animals: free to wander inside the radius, walk back to the leader
  /// from far outside it. `following` is the hysteresis between the two.
  static std::optional<GroupSteer> Herd(bool &following, const glm::vec3 &pos,
                                        const GroupLead &lead,
                                        const glm::vec3 &body)
  {
    const glm::vec3 to(lead.pos.x - pos.x, 0.f, lead.pos.z - pos.z);
    const float distance = glm::length(to);
    const float radius = HerdRadius(lead.groupSize, body);
    following = distance > (following ? radius * 0.7f : radius * 1.5f);
    if (!following || distance < 1e-3f)
    {
      return std::nullopt;
    }
    return GroupSteer{to / distance,
                      1.f + std::clamp((distance - radius) / 30.f, 0.f, 0.35f)};
  }

  /// Swimmers and flyers keep moving: the leader's course when close, straight
  /// to it when left behind, and a mix in between.
  static GroupSteer School(const glm::vec3 &pos, const glm::vec3 &ownDir,
                           const GroupLead &lead, const glm::vec3 &body)
  {
    const glm::vec3 to = lead.pos - pos;
    const float distance = glm::length(to);
    const float close = 1.5f + std::max(body.x, body.z) *
                                   std::sqrt(static_cast<float>(lead.groupSize));
    const float pull = std::clamp((distance - close) / 8.f, 0.f, 1.f);
    const glm::vec3 course =
        lead.moving && glm::length(lead.courseDir) > 1e-3f ? lead.courseDir
                                                           : ownDir;
    glm::vec3 dir = course * (1.f - pull);
    if (distance > 1e-3f)
    {
      dir += to / distance * pull;
    }
    GroupSteer steer;
    steer.dir = glm::length(dir) > 1e-3f ? glm::normalize(dir) : ownDir;
    // In front of the leader: let it catch up.
    const bool ahead = pull <= 0.f && glm::dot(to, course) < 0.f;
    steer.speedScale =
        ahead ? 0.85f
              : 1.f + std::clamp((distance - close) / 12.f, 0.f, 0.4f);
    return steer;
  }

  /// Pack members come at the target from different sides.
  static glm::vec3 PackApproach(const glm::vec3 &pos, const glm::vec3 &target,
                                std::size_t index)
  {
    const glm::vec3 to(target.x - pos.x, 0.f, target.z - pos.z);
    const float distance = glm::length(to);
    if (index == 0 || distance < 4.f)
    {
      return target;
    }
    const glm::vec3 side = glm::vec3(-to.z, 0.f, to.x) / distance;
    const float sign = index % 2 == 1 ? 1.f : -1.f;
    const float spread = 1.5f + 1.5f * static_cast<float>((index + 1) / 2);
    return target + side * sign * std::min(spread, distance * 0.5f);
  }
};

} // namespace cutum

#endif
