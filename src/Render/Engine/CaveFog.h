#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/glm.hpp>
#include <optional>

namespace cutum
{

/// How far the camera is cut off from the sky, and where the terrain top lies
/// around it. Distance fog borrows the sky colour, which is wrong for rock the
/// sky does not reach: a dark cave used to end in a bright blue haze by day.
/// Under open sky Enclosure is exactly 0 and nothing changes.
struct CaveFogState
{
  static constexpr int Directions = 16;

  float Enclosure{0.0f};
  /// Rise over run from the eye to the terrain top at the fog end.
  std::array<float, Directions> Slopes{};
  bool Settled{false};

  /// 0 from sky light 14 up, 1 at 6 and below.
  static float EnclosureFor(int skyLight)
  {
    return 1.0f - Smoothstep(6.0f, 14.0f, static_cast<float>(skyLight));
  }

  /// Water dims the sky light by itself, so a deep open sea is dark as well.
  /// Under water only a roof counts: `exposure` is SampleSkyExposure01, 1 in
  /// open water and 0 when rock covers everything within six blocks.
  static float EnclosureUnderWater(float exposure)
  {
    return 1.0f - Smoothstep(0.0f, 0.5f, exposure);
  }

  /// CPU twin of the air fog colour in fshader_greedy.glsl.
  static float ColorScale(float sky01, float enclosure)
  {
    const float sky = std::max(Smoothstep(0.0f, 0.35f, sky01), 0.02f);
    return 1.0f + (sky - 1.0f) * enclosure;
  }

  /// `goal` is empty while the light of the eye cell is not known: keep
  /// the last state then. The first known value applies at once.
  void UpdateEnclosure(std::optional<float> goal)
  {
    if (!goal)
    {
      return;
    }
    const float target = *goal;
    Enclosure = Settled ? Enclosure + (target - Enclosure) * 0.1f : target;
    if (std::abs(target - Enclosure) < 0.005f)
    {
      Enclosure = target;
    }
    Settled = true;
  }

  glm::vec2 NextDirection() const
  {
    const float angle = 6.28318530718f * static_cast<float>(Next) / Directions;
    return {std::cos(angle), std::sin(angle)};
  }

  void SetNextSlope(float slope)
  {
    Slopes[Next] = slope;
    Next = (Next + 1) % Directions;
  }

private:
  static float Smoothstep(float from, float to, float value)
  {
    const float t = std::clamp((value - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
  }

  int Next{0};
};

} // namespace cutum
