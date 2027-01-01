#pragma once

#include "Activity/CreatureActivityTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <unordered_map>

namespace cutum
{

struct FishingSession
{
  CreatureId ActorId{0};
  glm::vec3 BobberPos{0.f};
  float ElapsedSec{0.f};
  float BiteAtSec{5.f};
  float BiteWindowSec{3.5f};
  bool Biting{false};
  std::string BiomeId;
  bool Stormy{false};
  uint64_t Seed{0};
};

/// World-owned fishing service shared by both players and fisherman bots
/// (MP-0 #1 & #6: explicit `CreatureId` sessions, zero global singleton).
class UFishingService
{
public:
  static std::string RollCatchItemId(uint64_t seed, const std::string &biomeId,
                                     bool stormy);

  /// Casts a line if idle; if already casting and biting, reels in and fills
  /// `outCaughtItemId`; if casting and not yet biting, cancels the cast.
  /// Returns true on any state transition (cast, catch, or cancel).
  bool CastOrReel(CreatureId actorId, const glm::vec3 &bobberPos,
                  const std::string &biomeId, bool stormy, uint64_t seed,
                  std::string &outCaughtItemId, std::string &outStatus);

  void Cancel(CreatureId actorId);
  void Tick(float dt);
  void Clear() { Sessions.clear(); }

  bool IsCasting(CreatureId actorId) const noexcept;
  bool IsBiting(CreatureId actorId) const noexcept;
  const FishingSession *GetSession(CreatureId actorId) const noexcept;
  size_t ActiveCount() const noexcept { return Sessions.size(); }

private:
  std::unordered_map<CreatureId, FishingSession> Sessions;
};

} // namespace cutum
