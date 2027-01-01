#pragma once

#include "Creatures/Core/CreatureCatalogTypes.h"
#include <cstdint>
#include <string>

namespace cutum
{

/// How a live creature is controlled. Remote players use RemotePlayer (never
/// ExternalMotion, which is reserved for carried physical cargo).
enum class ActorControlKind : uint8_t
{
  LocalPlayer = 0,
  RemotePlayer,
  AutonomousBot,
  Wildlife
};

inline const char *ActorControlKindToString(ActorControlKind kind) noexcept
{
  switch (kind)
  {
  case ActorControlKind::LocalPlayer:
    return "local_player";
  case ActorControlKind::RemotePlayer:
    return "remote_player";
  case ActorControlKind::AutonomousBot:
    return "autonomous_bot";
  case ActorControlKind::Wildlife:
  default:
    return "wildlife";
  }
}

/// World-level policy governing voxel edits by autonomous bots
/// (`gameplay.bot_world_edits`).
enum class BotWorldEditPolicy : uint8_t
{
  /// Bots do not place or break world voxels (doors/containers/animations ok).
  Off = 0,
  /// Role-scoped safe edits (farming, campfires, companion-ordered dig/place).
  Role,
  /// Full autonomous gathering, woodcutting, mining, and blueprint building.
  Autonomous
};

inline BotWorldEditPolicy ParseBotWorldEditPolicy(const std::string &value)
{
  if (value == "off" || value == "none" || value == "false")
  {
    return BotWorldEditPolicy::Off;
  }
  if (value == "autonomous" || value == "full")
  {
    return BotWorldEditPolicy::Autonomous;
  }
  return BotWorldEditPolicy::Role;
}

inline const char *BotWorldEditPolicyToString(BotWorldEditPolicy policy) noexcept
{
  switch (policy)
  {
  case BotWorldEditPolicy::Off:
    return "off";
  case BotWorldEditPolicy::Autonomous:
    return "autonomous";
  case BotWorldEditPolicy::Role:
  default:
    return "role";
  }
}

inline bool AllowsBotWorldEdit(BotWorldEditPolicy policy,
                               bool autonomousExpansion) noexcept
{
  if (policy == BotWorldEditPolicy::Off)
  {
    return false;
  }
  if (autonomousExpansion)
  {
    return policy == BotWorldEditPolicy::Autonomous;
  }
  return true;
}

/// Declarative matrix of player-like capabilities enabled on a species or live
/// creature. Any species can opt in via `creature.json` `"capabilities"`, while
/// human/bot roles enable all capabilities by default.
struct CreatureCapabilities
{
  bool canUseInventory{false};
  bool canDig{false};
  bool canPlaceBlocks{false};
  bool canUseTools{false};
  bool canShootRanged{false};
  bool canThrow{false};
  bool canBlockShield{false};
  bool canCraft{false};
  bool canPickupItems{false};
  bool canCarryPhysical{false};
  bool canOpenDoors{false};
  bool canFish{false};
  bool canInteractSocial{false};

  static constexpr CreatureCapabilities AllEnabled() noexcept
  {
    return CreatureCapabilities{true, true, true, true, true, true, true,
                                true, true, true, true, true, true};
  }

  static constexpr CreatureCapabilities DefaultsForRole(
      CreatureRole role) noexcept
  {
    if (role == CreatureRole::ControlledDefault || role == CreatureRole::Bot)
    {
      return AllEnabled();
    }
    return CreatureCapabilities{};
  }
};

} // namespace cutum
