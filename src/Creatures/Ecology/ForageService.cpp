#include "Creatures/Ecology/ForageService.h"
#include <algorithm>

namespace cutum
{

namespace
{
/// Without an edit the next try is this far away: sight and light tests of
/// waiting plants are not free either.
constexpr float kRetrySec = 0.5f;
constexpr std::size_t kRegrowthChecksPerTry = 4;
} // namespace

void UForageService::Bite(const ForageSpot &spot, BlockId leaves,
                          float chewSec)
{
  if (Bites.size() < kMaxBites && !IsTaken(spot.cell))
  {
    Bites.push_back({spot, leaves, chewSec, 0.f});
  }
}

bool UForageService::IsTaken(const glm::ivec3 &cell) const
{
  return std::any_of(Bites.begin(), Bites.end(), [&](const PendingBite &bite)
                     { return bite.spot.cell == cell; });
}

void UForageService::Tick(IUForageGround &ground, float dt, bool calmFrame,
                          std::mt19937 &rng)
{
  for (PendingBite &bite : Bites)
  {
    bite.chewSec -= dt;
    bite.ageSec += dt;
  }
  while (!Bites.empty() && Bites.front().ageSec > kBiteLifetimeSec)
  {
    Bites.pop_front();
  }
  for (Regrowth &regrowth : Regrowing)
  {
    regrowth.sec -= dt;
  }
  CooldownSec -= dt;
  if (CooldownSec > 0.f || !calmFrame)
  {
    return;
  }
  CooldownSec =
      EatOne(ground, rng) || RegrowOne(ground) ? kEditIntervalSec : kRetrySec;
}

bool UForageService::EatOne(IUForageGround &ground, std::mt19937 &rng)
{
  const auto it =
      std::find_if(Bites.begin(), Bites.end(), [](const PendingBite &bite)
                   { return bite.chewSec <= 0.f; });
  // A full list means the plant could not come back: leave it standing.
  if (it == Bites.end() || Regrowing.size() >= kMaxRegrowing ||
      !ground.Ready(it->spot.cell))
  {
    return false;
  }
  const PendingBite bite = *it;
  Bites.erase(it);
  if (ground.BlockAt(bite.spot.cell) != bite.spot.block ||
      !ground.Replace(bite.spot.cell, bite.leaves))
  {
    return false;
  }
  ++Eaten;
  Regrowing.push_back(
      {bite.spot.cell, bite.spot.block, bite.leaves,
       ground.BlockAt(bite.spot.cell - glm::ivec3(0, 1, 0)),
       std::uniform_real_distribution<float>(kRegrowMinSec, kRegrowMaxSec)(
           rng)});
  return true;
}

bool UForageService::RegrowOne(IUForageGround &ground)
{
  std::size_t checks = 0;
  for (std::size_t seen = Regrowing.size();
       seen > 0 && !Regrowing.empty() && checks < kRegrowthChecksPerTry; --seen)
  {
    NextRegrowth = NextRegrowth % Regrowing.size();
    const Regrowth at = Regrowing[NextRegrowth];
    if (at.sec > 0.f)
    {
      ++NextRegrowth;
      continue;
    }
    ++checks;
    if (!ground.Ready(at.cell) || ground.InSight(at.cell))
    {
      ++NextRegrowth;
      continue;
    }
    Regrowing.erase(Regrowing.begin() +
                    static_cast<std::ptrdiff_t>(NextRegrowth));
    // Built over, dug up or taken by something else in the meantime.
    if (ground.BlockAt(at.cell) == at.leaves &&
        ground.BlockAt(at.cell - glm::ivec3(0, 1, 0)) == at.ground &&
        ground.Replace(at.cell, at.plant))
    {
      ++Regrown;
      return true;
    }
  }
  return false;
}

void UForageService::RestoreRegrowth(const Regrowth &regrowth)
{
  if (Regrowing.size() < kMaxRegrowing && regrowth.plant != BLOCK_AIR)
  {
    Regrowing.push_back(regrowth);
  }
}

void UForageService::Clear()
{
  *this = UForageService{};
}

} // namespace cutum
