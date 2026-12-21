#pragma once
#include "Audio/AudioEvent.h"
#include "Audio/MaterialSoundMap.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>

namespace cutum
{
// Independent envelopes let a layer reverse midway without restarting its file.
struct AmbientLevel
{
  float Value = 0.f;
  static constexpr float TransitionSeconds = 3.f;
  float Advance(float target, float seconds)
  {
    const float step = std::max(0.f, seconds) / TransitionSeconds;
    Value += std::clamp(target - Value, -step, step);
    return Value;
  }
};

struct AmbientMix
{
  std::map<std::string, float> Layers;
  float Outside = 0.f;
  /// Gain for one-shot weather and biome details at the listener.
  float Weather = 1.f;
  static constexpr float kIndoorLeak = .22f;
  static constexpr float kSurfaceUnderwater = .3f;
  static bool Cave(const std::string &key)
  {
    return key.find("cave") != std::string::npos || key == "deep_dark";
  }
  void Add(const std::string &name, float weight)
  {
    if (!name.empty() && weight > .001f)
      Layers[name] = std::min(1.f, Layers[name] + weight);
  }
  static AmbientMix From(const AudioAmbienceSnapshot &a,
                         const UMaterialSoundMap &map)
  {
    AmbientMix mix;
    if (!a.Valid || !a.InGame)
      return mix;
    float sum = 0;
    for (const auto &b : a.Biomes)
      sum += b.Weight;
    auto biome = [&](const std::string &id, float weight)
    {
      const auto *def = map.ResolveBiome(id);
      if (!def)
        return;
      mix.Add(def->LoopSet, weight);
      if (!Cave(id))
        mix.Outside += weight;
    };
    if (sum > 0.f)
    {
      for (const auto &b : a.Biomes)
        if (b.Weight > 0)
          biome(b.Id, b.Weight / sum);
    }
    else
      biome(a.BiomeId, 1);
    const float wet = mix.Outside * std::clamp(a.Rain, 0.f, 1.f);
    const float snow = std::clamp(a.Snow, 0.f, 1.f);
    const float wind = std::clamp(a.Wind, 0.f, 1.f);
    // Walls and a roof keep out most of the weather but not all of it.
    const float open = kIndoorLeak + (1.f - kIndoorLeak) *
                                         std::clamp(a.SkyExposure, 0.f, 1.f);
    mix.Add("ambient.wind.loop", mix.Outside * wind * .68f * open);
    auto weather = [&](const char *key, float weight)
    {
      if (auto *def = map.FindWeather(key))
        mix.Add(def->LoopSet, weight);
    };
    weather("rain", wet * (1.f - snow) * open);
    weather("snow", wet * snow * open);
    if (a.Storm)
      weather("storm", std::max(wet, mix.Outside * wind) * open);
    // Drips belong to the cave itself. Its ceiling must not muffle them.
    mix.Weather = 1.f - std::min(1.f, mix.Outside) * (1.f - open);
    if (a.Submerged)
    {
      for (auto &layer : mix.Layers)
        layer.second *= kSurfaceUnderwater;
      mix.Weather *= kSurfaceUnderwater;
      mix.Add("ambient.underwater.loop", 1.f);
    }
    return mix;
  }
};
} // namespace cutum
