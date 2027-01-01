#ifndef CREATUREACTIVITYTYPES_H
#define CREATUREACTIVITYTYPES_H

#include <cstdint>
#include <glm/glm.hpp>
#include <string>

namespace cutum
{

using CreatureId = uint64_t;

/// How the player moves, as far as animals care.
enum class PlayerGait : uint8_t
{
  Still,
  Crouch,
  Walk,
  Sprint
};

struct ControlledCreatureInfo
{
  CreatureId Id{0};
  glm::vec3 eyePosition{0.0f};
  /// Feet / body origin for navigation stand-nodes (not eye).
  glm::vec3 bodyOrigin{0.0f};
  PlayerGait gait{PlayerGait::Walk};
};

struct CreatureActivityView
{
  CreatureId Id{0};
  glm::vec3 bodyOrigin{0.0f};
  std::string typeId;
  std::string behaviorId;
  bool possessed{false};
  bool onGround{false};
  bool isPlayerCharacter{false};
  /// 1 full, 0 starving.
  float satiety{1.0f};
  /// 1 hydrated, 0 dehydrated.
  float thirst{1.0f};
  /// Who hurt it in the last seconds, 0 when nobody did.
  CreatureId attacker{0};
  /// Its bond with the player, see CreatureBond.
  float trust{0.0f};
  bool tame{false};
  bool waiting{false};
  bool courting{false};
};

struct CreatureSurroundings
{
  bool inWater{false};
  bool headInWater{false};
  bool inLava{false};
  bool onGround{false};
};

/// Top of the first solid block or fluid below a point.
struct CreatureSurfaceBelow
{
  float y{0.f};
  bool fluid{false};
};

struct CreatureNeighborView
{
  CreatureId Id{0};
  glm::vec3 bodyOrigin{0.0f};
};

} // namespace cutum

#endif
