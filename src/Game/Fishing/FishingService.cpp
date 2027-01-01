#include "Game/Fishing/FishingService.h"
#include "Core/PortableHash.h"
#include <algorithm>

namespace cutum
{

std::string UFishingService::RollCatchItemId(uint64_t seed,
                                             const std::string &biomeId,
                                             bool stormy)
{
  const uint64_t h = Fnv1a64(biomeId, seed ^ 0xF154CA7CULL);
  const uint64_t roll = h % 100;
  // Stormy rain boosts fish catch rate from 78% to 88%.
  const uint64_t fishThreshold = stormy ? 88 : 78;
  if (roll < fishThreshold)
    return "raw_fish";
  if (roll < fishThreshold + 10)
    return "cord";
  if (roll < 95)
    return "leather";
  return "coin";
}

bool UFishingService::CastOrReel(CreatureId actorId, const glm::vec3 &bobberPos,
                                 const std::string &biomeId, bool stormy,
                                 uint64_t seed, std::string &outCaughtItemId,
                                 std::string &outStatus)
{
  outCaughtItemId.clear();
  if (actorId == 0)
    return false;

  if (const auto it = Sessions.find(actorId); it != Sessions.end())
  {
    const FishingSession session = it->second;
    Sessions.erase(it);
    if (session.Biting)
    {
      outCaughtItemId =
          RollCatchItemId(session.Seed ^ static_cast<uint64_t>(actorId),
                          session.BiomeId, session.Stormy);
      outStatus = "Caught " + outCaughtItemId;
      return true;
    }
    outStatus = "Reeled in too early";
    return true;
  }

  FishingSession session;
  session.ActorId = actorId;
  session.BobberPos = bobberPos;
  session.BiomeId = biomeId;
  session.Stormy = stormy;
  session.Seed = seed != 0 ? seed : static_cast<uint64_t>(actorId) * 0x9e37ULL;
  const uint64_t h = Fnv1a64(biomeId, session.Seed);
  const float baseWait = 3.0f + static_cast<float>(h % 500ULL) * 0.01f; // 3..8s
  session.BiteAtSec = stormy ? (baseWait * 0.75f) : baseWait;
  session.BiteWindowSec = 3.5f;
  Sessions[actorId] = std::move(session);
  outStatus = "Fishing line cast";
  return true;
}

void UFishingService::Cancel(CreatureId actorId) { Sessions.erase(actorId); }

void UFishingService::Tick(float dt)
{
  if (dt <= 0.f)
    return;
  for (auto it = Sessions.begin(); it != Sessions.end();)
  {
    auto &s = it->second;
    s.ElapsedSec += dt;
    if (!s.Biting && s.ElapsedSec >= s.BiteAtSec)
    {
      s.Biting = true;
    }
    if (s.Biting && s.ElapsedSec >= s.BiteAtSec + s.BiteWindowSec)
    {
      // Missed the bite window; reset wait for the next nibble.
      s.Biting = false;
      s.ElapsedSec = 0.f;
      s.Seed ^= 0x517cc1b727220a95ULL;
    }
    ++it;
  }
}

bool UFishingService::IsCasting(CreatureId actorId) const noexcept
{
  return Sessions.find(actorId) != Sessions.end();
}

bool UFishingService::IsBiting(CreatureId actorId) const noexcept
{
  const auto it = Sessions.find(actorId);
  return it != Sessions.end() && it->second.Biting;
}

const FishingSession *
UFishingService::GetSession(CreatureId actorId) const noexcept
{
  const auto it = Sessions.find(actorId);
  return it == Sessions.end() ? nullptr : &it->second;
}

} // namespace cutum
