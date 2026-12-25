#ifndef SPAWN_ECOLOGY_H
#define SPAWN_ECOLOGY_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <unordered_map>

namespace cutum
{

/// How food, prey and past killing change what appears where.
struct SpawnEcology
{
  /// Bare ground still feeds a few: it is worth this much of a meadow.
  static constexpr float kBareGround = 0.35f;
  /// This share of sampled columns with food counts as a full meadow.
  static constexpr float kRichShare = 0.12f;
  static constexpr int kPreyPerHunter = 4;

  static float GrazerFactor(int withFood, int samples)
  {
    if (samples <= 0)
    {
      return 1.f;
    }
    const float share =
        static_cast<float>(withFood) / static_cast<float>(samples);
    return kBareGround +
           (1.f - kBareGround) * std::min(1.f, share / kRichShare);
  }

  /// Hunters that still fit: none without a herd, then two for the first four
  /// animals and one more for every further four, so that a pack can form.
  static int HunterRoom(int prey, int hunters)
  {
    return prey < kPreyPerHunter
               ? 0
               : std::max(0, 1 + prey / kPreyPerHunter - hunters);
  }
};

/// Where much was killed, little comes back for a while.
class URegionDepletion
{
public:
  static constexpr int kRegionBlocks = 64;
  static constexpr float kRecoverySec = 1200.f;
  /// Kills after which a region is empty.
  static constexpr float kEmptyAt = 8.f;

  static glm::ivec2 RegionOf(const glm::vec3 &pos)
  {
    return {static_cast<int>(std::floor(pos.x / kRegionBlocks)),
            static_cast<int>(std::floor(pos.z / kRegionBlocks))};
  }

  void NoteKill(const glm::vec3 &pos)
  {
    float &kills = Regions[Key(RegionOf(pos))];
    kills = std::min(kEmptyAt, kills + 1.f);
  }
  /// 1 untouched, 0 emptied.
  float Factor(const glm::vec3 &pos) const
  {
    const auto it = Regions.find(Key(RegionOf(pos)));
    return it == Regions.end() ? 1.f : 1.f - it->second / kEmptyAt;
  }
  void Tick(float dt)
  {
    for (auto it = Regions.begin(); it != Regions.end();)
    {
      it->second -= dt * kEmptyAt / kRecoverySec;
      it = it->second <= 0.f ? Regions.erase(it) : std::next(it);
    }
  }
  void Clear() { Regions.clear(); }

  template <typename Fn> void ForEach(Fn &&fn) const
  {
    for (const auto &[key, kills] : Regions)
    {
      fn(glm::ivec2(static_cast<int32_t>(key >> 32),
                    static_cast<int32_t>(key & 0xFFFFFFFFu)),
         kills);
    }
  }
  void Restore(const glm::ivec2 &region, float kills)
  {
    if (kills > 0.f)
    {
      Regions[Key(region)] = std::min(kEmptyAt, kills);
    }
  }

private:
  static uint64_t Key(const glm::ivec2 &region)
  {
    return (static_cast<uint64_t>(static_cast<uint32_t>(region.x)) << 32) |
           static_cast<uint32_t>(region.y);
  }
  std::unordered_map<uint64_t, float> Regions;
};

} // namespace cutum

#endif
