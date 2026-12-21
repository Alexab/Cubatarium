#pragma once
#include "Audio/AudioEvent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace cutum
{

/// Finds the nearest sounding blocks (running water, lava, fire) around the
/// listener. One vertical slice is read per step, so a frame never pays for
/// the whole volume. The result is replaced only after a complete pass.
class UWorldEmitterScan
{
public:
  static constexpr int RadiusXZ = 10;
  static constexpr int RadiusY = 6;
  static constexpr int ClusterBlocks = 6;
  static constexpr std::size_t MaxPerKind = 3;
  using Result = std::array<AudioWorldEmitter, AudioAmbienceSnapshot::MaxEmitters>;

  void Reset()
  {
    Slice = 0;
    Clusters.clear();
    Published = {};
  }

  /// @p classify returns the kind of the block at (x, y, z), None for silence.
  template <class Classify> void Step(int x, int y, int z, Classify classify)
  {
    if (Slice == 0)
    {
      Center = {x, y, z};
      Clusters.clear();
    }
    const int dx = Slice - RadiusXZ;
    for (int dz = -RadiusXZ; dz <= RadiusXZ; ++dz)
      for (int dy = -RadiusY; dy <= RadiusY; ++dy)
      {
        const int bx = Center[0] + dx, by = Center[1] + dy, bz = Center[2] + dz;
        const AudioEmitterKind kind = classify(bx, by, bz);
        if (kind != AudioEmitterKind::None)
          Add(kind, bx, by, bz, float(dx * dx + dy * dy + dz * dz));
      }
    if (++Slice <= 2 * RadiusXZ)
      return;
    Slice = 0;
    Publish();
  }

  const Result &Get() const { return Published; }

private:
  struct Cluster
  {
    AudioWorldEmitter Emitter;
    float DistanceSq;
    int Blocks;
  };

  static int Cell(int v)
  {
    return v >= 0 ? v / ClusterBlocks : -((-v + ClusterBlocks - 1) / ClusterBlocks);
  }

  // The id is tied to the world grid, so one stream keeps one voice while the
  // player walks along it.
  static std::uint32_t MakeId(AudioEmitterKind kind, int x, int y, int z)
  {
    std::uint32_t h = 2166136261u;
    for (const int v : {int(kind), Cell(x), Cell(y), Cell(z)})
      h = (h ^ std::uint32_t(v)) * 16777619u;
    return h ? h : 1u;
  }

  void Add(AudioEmitterKind kind, int x, int y, int z, float distanceSq)
  {
    const auto id = MakeId(kind, x, y, z);
    auto it = std::find_if(Clusters.begin(), Clusters.end(),
                           [&](const Cluster &c) { return c.Emitter.Id == id; });
    if (it == Clusters.end())
    {
      Clusters.push_back({{id, kind, float(x), float(y), float(z), 0.f}, distanceSq, 1});
      return;
    }
    ++it->Blocks;
    if (distanceSq < it->DistanceSq)
    {
      it->DistanceSq = distanceSq;
      it->Emitter.X = float(x);
      it->Emitter.Y = float(y);
      it->Emitter.Z = float(z);
    }
  }

  void Publish()
  {
    std::sort(Clusters.begin(), Clusters.end(),
              [](const Cluster &a, const Cluster &b)
              {
                return a.DistanceSq != b.DistanceSq ? a.DistanceSq < b.DistanceSq
                                                    : a.Emitter.Id < b.Emitter.Id;
              });
    Published = {};
    std::array<std::size_t, 4> used{};
    std::size_t n = 0;
    for (auto &c : Clusters)
    {
      auto &count = used[std::size_t(c.Emitter.Kind)];
      if (n == Published.size())
        break;
      if (count == MaxPerKind)
        continue;
      ++count;
      // One torch is quieter than a wall of fire. Eight blocks saturate.
      c.Emitter.Weight = std::min(1.f, .55f + .45f * std::sqrt(float(c.Blocks - 1) / 7.f));
      Published[n++] = c.Emitter;
    }
  }

  int Slice{0};
  std::array<int, 3> Center{};
  std::vector<Cluster> Clusters;
  Result Published{};
};

} // namespace cutum
