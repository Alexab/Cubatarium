#include "Audio/AmbienceMix.h"
#include <iostream>
#include <stdexcept>
using namespace cutum;
static void check(bool result)
{
  if (!result)
    throw std::runtime_error("ambience mix");
}
static int Run()
{
  UMaterialSoundMap map;
  check(map.LoadFromFile("content/audio/material_sounds.json"));
  AudioAmbienceSnapshot a{};
  check(AmbientMix::From(a, map).Layers.empty());
  a.Valid = a.InGame = true;
  a.Biomes[0] = {"forest", .6f};
  a.Biomes[1] = {"plains", .4f};
  a.Wind = .7f;
  auto dry = AmbientMix::From(a, map).Layers;
  check(!dry.count("ambient.rain.loop") && !dry.count("ambient.snow.loop"));
  for (const auto &biome : map.GetBiomes())
  {
    check(!biome.LoopSet.empty() && biome.DayStingers.size() >= 2 &&
          biome.NightStingers.size() >= 2);
    check(map.ResolveBiome(biome.Biome) == &biome);
  }
  check(map.ResolveMaterial("mtg_tree", "cracky") ==
        map.ResolveMaterial("wood", ""));
  check(map.ResolveMaterial("anvil", "choppy") ==
        map.ResolveMaterial("iron_block", ""));
  a.Rain = .8f;
  a.Snow = .25f;
  auto layers = AmbientMix::From(a, map).Layers;
  check(std::abs(layers.at("ambient.rain.loop") - .6f) < .001f);
  check(std::abs(layers.at("ambient.snow.loop") - .2f) < .001f);
  check(layers.at("ambient.forest.loop") == .6f);
  const float rain = layers.at("ambient.rain.loop");
  check(!layers.count("ambient.storm.loop") &&
        !layers.count("ambient.underwater.loop"));
  a.SkyExposure = 0.f;
  auto indoors = AmbientMix::From(a, map);
  check(indoors.Layers.at("ambient.rain.loop") < .3f * rain &&
        indoors.Layers.at("ambient.forest.loop") == .6f &&
        indoors.Weather < .3f);
  a.SkyExposure = 1.f;
  a.Storm = true;
  check(AmbientMix::From(a, map).Layers.count("ambient.storm.loop"));
  a.Submerged = true;
  auto dive = AmbientMix::From(a, map).Layers;
  check(dive.at("ambient.underwater.loop") == 1.f &&
        dive.at("ambient.rain.loop") < .4f * rain);
  a.Storm = a.Submerged = false;
  a.Biomes[0] = {"beach", .5f};
  a.Biomes[1] = {"ocean", .5f};
  check(AmbientMix::From(a, map).Layers.at("ambient.ocean.loop") == 1.f);
  a.Biomes[0] = {"deep_dark", 1.f};
  a.Biomes[1] = {};
  a.SkyExposure = 0.f;
  check(AmbientMix::From(a, map).Layers.size() == 1 &&
        AmbientMix::From(a, map).Weather == 1.f);
  for (int hz : {10, 50, 240, 1000})
  {
    AmbientLevel e;
    for (int i = 0; i < 3 * hz; ++i)
      e.Advance(1, 1.f / hz);
    check(std::abs(e.Value - 1) < .001f);
    for (int i = 0; i < hz; ++i)
      e.Advance(0, 1.f / hz);
    auto mid = e.Value;
    e.Advance(1, 1.f / hz);
    check(std::abs(mid - 2.f / 3) < .001f && e.Value > mid &&
          e.Value - mid < .04f);
  }
  std::cout << "Ambience checks passed\n";
  return 0;
}
int main()
{
  try
  {
    return Run();
  }
  catch (const std::exception &e)
  {
    std::cerr << "FAILED: " << e.what() << '\n';
    return 1;
  }
}
