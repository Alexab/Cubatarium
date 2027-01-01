#ifndef BLOCK_BREAK_SERVICE_H
#define BLOCK_BREAK_SERVICE_H

#include "Creatures/Influence/DigSessionState.h"

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <unordered_map>

namespace cutum
{

class UWorld;

/// Owns per-actor dig/break sessions keyed by CreatureId; UWorld delegates
/// both controlled-player and autonomous-bot break APIs here.
class UBlockBreakService
{
public:
  // Actor-generic Multi-Actor API:
  void StartForCreature(uint64_t actorId, glm::ivec3 blockPos,
                        float pendingWearDelta = 0.f,
                        std::string pendingToolId = {});
  void BindSourceForCreature(uint64_t actorId, size_t slot, uint64_t instance);
  void CancelForCreature(uint64_t actorId);
  void TickForCreature(uint64_t actorId, float dt, float durationSeconds);
  bool CompleteForCreature(UWorld &world, uint64_t actorId);
  float GetProgressForCreature(uint64_t actorId) const;
  bool HasSessionForCreature(uint64_t actorId) const;
  std::optional<glm::ivec3> GetBlockPosForCreature(uint64_t actorId) const;

  // Legacy single-controlled-player wrappers (keyed on LegacyOwnerId / 0):
  void Start(glm::ivec3 blockPos, float pendingWearDelta = 0.f,
             std::string pendingToolId = {});
  void BindSource(uint64_t owner, size_t slot, uint64_t instance);
  void Cancel();
  void Tick(float dt, float durationSeconds);
  bool Complete(UWorld &world);

  float GetProgress() const;
  bool HasSession() const;
  std::optional<glm::ivec3> GetBlockPos() const;

private:
  struct SessionEntry
  {
    DigSessionState state;
    uint64_t sourceOwner{0};
    uint64_t sourceInstance{0};
    size_t sourceSlot{0};
  };

  std::unordered_map<uint64_t, SessionEntry> Sessions;
  uint64_t LegacyOwnerKey{0};
};

} // namespace cutum

#endif
