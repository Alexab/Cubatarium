#ifndef FORAGE_SERVICE_H
#define FORAGE_SERVICE_H

#include "Creatures/Ecology/PlantFood.h"
#include <cstddef>
#include <deque>
#include <random>
#include <vector>

namespace cutum
{

/// What the service needs from the world.
class IUForageGround
{
public:
  virtual ~IUForageGround() = default;
  virtual BlockId BlockAt(const glm::ivec3 &cell) const = 0;
  /// Loaded, with finished light.
  virtual bool Ready(const glm::ivec3 &cell) const = 0;
  virtual bool InSight(const glm::ivec3 &cell) const = 0;
  virtual bool Replace(const glm::ivec3 &cell, BlockId id) = 0;
};

/// Every block that animals change goes through here, one at a time and never
/// often: an edit costs light and mesh work, however small the plant.
class UForageService
{
public:
  static constexpr float kEditIntervalSec = 2.f;
  static constexpr float kBiteLifetimeSec = 30.f;
  static constexpr float kRegrowMinSec = 300.f;
  static constexpr float kRegrowMaxSec = 600.f;
  static constexpr std::size_t kMaxRegrowing = 256;
  static constexpr std::size_t kMaxBites = 16;

  struct Regrowth
  {
    glm::ivec3 cell{0};
    BlockId plant{BLOCK_AIR};
    BlockId leaves{BLOCK_AIR};
    /// What it grew on; on anything else it does not come back.
    BlockId ground{BLOCK_AIR};
    float sec{0.f};
  };

  /// `chewSec` later the plant disappears, if the frame rate allows. A bite
  /// that waits too long is forgotten: the animal is fed, the plant stays.
  void Bite(const ForageSpot &spot, BlockId leaves, float chewSec);
  bool IsTaken(const glm::ivec3 &cell) const;
  void Tick(IUForageGround &ground, float dt, bool calmFrame,
            std::mt19937 &rng);
  void Clear();

  const std::vector<Regrowth> &GetRegrowing() const { return Regrowing; }
  void RestoreRegrowth(const Regrowth &regrowth);
  std::size_t PendingBites() const { return Bites.size(); }
  std::size_t EatenCount() const { return Eaten; }
  std::size_t RegrownCount() const { return Regrown; }

private:
  struct PendingBite
  {
    ForageSpot spot;
    BlockId leaves{BLOCK_AIR};
    float chewSec{0.f};
    float ageSec{0.f};
  };
  bool EatOne(IUForageGround &ground, std::mt19937 &rng);
  bool RegrowOne(IUForageGround &ground);

  std::deque<PendingBite> Bites;
  std::vector<Regrowth> Regrowing;
  float CooldownSec{0.f};
  std::size_t NextRegrowth{0};
  std::size_t Eaten{0};
  std::size_t Regrown{0};
};

} // namespace cutum

#endif
