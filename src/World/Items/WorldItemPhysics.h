#ifndef WORLD_ITEM_PHYSICS_H
#define WORLD_ITEM_PHYSICS_H

#include <cstdint>
#include <glm/vec3.hpp>

namespace cutum
{

class UWorld;
class UWorldItemSystem;
struct WorldItem;

struct WorldItemSweepHit
{
  float Time{1.f};
  glm::vec3 Normal{};
  uint64_t Creature{0};
  bool Found{false};
  bool Ready{true};
};

/// Swept collision, held-cargo motion, gravity/impact stepping, and dormant
/// stack coalescing for UWorldItemSystem.
class UWorldItemPhysics
{
public:
  static WorldItemSweepHit Sweep(const UWorldItemSystem &system, UWorld &world,
                                 glm::vec3 position, glm::vec3 delta,
                                 glm::vec3 half, uint64_t skip,
                                 uint64_t exclude, float dt,
                                 uint64_t contact = 0);
  static void Settle(UWorld &world, WorldItem &item);
  static void MoveHeldCargo(const UWorldItemSystem &system, UWorld &world,
                            WorldItem &item, glm::vec3 desired, float dt);
  static void Step(UWorldItemSystem &system, UWorld &world, float dt);
  static void Tick(UWorldItemSystem &system, UWorld &world, float dt);
  static void CoalesceDormant(UWorldItemSystem &system, UWorld &world);
};

} // namespace cutum

#endif
