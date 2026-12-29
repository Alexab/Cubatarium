#ifndef WORLD_ITEM_ACTIONS_H
#define WORLD_ITEM_ACTIONS_H

#include <cstdint>
#include <glm/vec3.hpp>
#include <string>

namespace cutum
{

class UCreature;
class UWorld;
class UWorldItemSystem;
struct InventoryEntryRef;
struct PlayerAimRay;

/// Actor-initiated physical item actions (drop, grab, throw, release, arrow
/// shot) decoupled from UWorldItemSystem storage and simulation stepping.
class UWorldItemActions
{
public:
  static void ReleaseCarrier(UWorldItemSystem &system, UWorld &world,
                             uint64_t carrier);
  static bool DropFromActor(UWorldItemSystem &system, UWorld &world,
                            UCreature &actor, const InventoryEntryRef &entry,
                            std::string &reason);
  static bool Grab(UWorldItemSystem &system, UWorld &world, UCreature &actor,
                   glm::vec3 eye, glm::vec3 direction, std::string &reason);
  static bool Grab(UWorldItemSystem &system, UWorld &world, UCreature &actor,
                   const PlayerAimRay &ray, std::string &reason);
  static bool CanThrow(UWorld &world, const InventoryEntryRef &entry,
                       std::string &reason);
  static bool BeginThrow(UWorldItemSystem &system, UWorld &world,
                         UCreature &actor, std::string &reason);
  static void SetThrowCharge(UWorldItemSystem &system, UCreature &actor,
                             float charge);
  static void CancelCharge(UWorldItemSystem &system, UCreature &actor);
  static bool Release(UWorldItemSystem &system, UWorld &world, UCreature &actor,
                      glm::vec3 direction, bool gentle = false);
  static bool FireArrow(UWorldItemSystem &system, UWorld &world,
                        UCreature &actor, glm::vec3 eye, glm::vec3 direction,
                        float charge);
};

} // namespace cutum

#endif
