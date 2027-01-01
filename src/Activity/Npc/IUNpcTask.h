#pragma once

#include "Activity/Npc/NpcBlackboard.h"
#include "Creatures/Core/CreatureIntent.h"

namespace cutum
{

class IUNpcTask
{
public:
  virtual ~IUNpcTask() = default;
  virtual const char *GetName() const = 0;
  /// Returns priority score (> 0 means eligible; higher wins).
  virtual float EvaluateScore(const NpcTickContext &ctx) const = 0;
  /// Populates `outIntent` for this tick. Returns true if task handled intent.
  virtual bool Execute(const NpcTickContext &ctx,
                       CreatureIntent &outIntent) const = 0;
};

/// Shared navigation + feelers steering helper for all NPC tasks.
glm::vec3 SteerNpcToward(const NpcTickContext &ctx, const glm::vec3 &goal,
                         float arriveRadius = 0.6f, int searchDistance = 32);

float NpcBaseMoveSpeed(const CreatureBehaviorSnapshot &snapshot) noexcept;

} // namespace cutum
