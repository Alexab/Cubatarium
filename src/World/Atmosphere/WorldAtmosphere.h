#pragma once

#include "World/Atmosphere/WorldAtmosphereTypes.h"
#include "World/Environment/EnvironmentConfig.h"
#include "World/Environment/WeatherField.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

class UWorld;

/// Owns sky/orbits, day-night cycle, weather transitions, regional weather
/// front field, and biome-environment climate sampling cache for a world.
class UWorldAtmosphere
{
public:
  using WeatherType = WorldWeatherType;
  using CelestialBodyVisual = WorldCelestialBodyVisual;
  using EnvironmentState = WorldEnvironmentState;

  static std::string WeatherTypeToString(WeatherType value);
  static bool WeatherTypeFromString(const std::string &value, WeatherType &out);

  const EnvironmentState &GetState() const { return State; }
  EnvironmentState &GetStateMutable() { return State; }
  const EnvironmentConfig &GetConfig() const { return Config; }
  EnvironmentConfig &GetConfigMutable() { return Config; }

  void SetTimeOfDayNormalized(float value);
  void AddTimeOfDayNormalized(float delta);
  void SetTimeFrozen(bool frozen) { State.TimeFrozen = frozen; }
  void SetDayLengthMinutes(float minutes);

  void SetWeather(WeatherType weather, float transitionSeconds = 45.0f);
  void SetWeatherByName(const std::string &name,
                        float transitionSeconds = 45.0f);
  void SetWeatherInternal(WeatherType weather, float transitionSeconds,
                          bool manualOverride);

  void ApplyConfig(UWorld &world, const EnvironmentConfig &config,
                   bool resetWeatherRuntime = true);
  void ApplyCelestialBodiesFromConfig();
  void SyncDefaultCelestialBodiesToConfig();
  float GetCelestialHorizonFade() const;

  void SetWeatherAutoEnabled(bool enabled);
  bool IsWeatherAutoEnabled() const;
  bool HasRegionalWeather() const;
  void ClearWeatherManualOverride();
  std::string GetWeatherAutoStatusText() const;
  std::string GetWeatherName() const;
  bool IsNightTime() const;

  void EnsureDefaultCelestialBodies();
  void RefreshSkyVisualStateForRender();
  void UpdateCelestialLightingFactors();
  void ResetCelestialBodies();
  void SetStarVisibility(float value);
  void SetCloudCoverage(float value);

  void Tick(UWorld &world, float dtSeconds);

  std::string DominantBiomeIdAt(const UWorld &world,
                                const glm::vec3 &position) const;
  void ClearBiomeSampleCache() const;
  BiomeEnvironmentSample SampleBiomeEnvironmentAt(const UWorld &world,
                                                  const glm::vec3 &position) const;
  WeatherSample SampleWeatherAt(const UWorld &world,
                                const glm::vec3 &position) const;
  double GetWeatherSimulationTimeSec() const;
  void UpdateChunkWeatherState(UWorld &world, glm::ivec3 chunkCoord,
                               const WeatherSample &weather);

  WeatherCoverageFieldRequest
  MakeWeatherCoverageFieldRequest(uint32_t worldSeed) const;
  void BuildWeatherCoverageField(uint32_t worldSeed, const glm::vec2 &center,
                                 float worldSize, int resolution,
                                 std::vector<uint8_t> &outPixels) const;

private:
  void AdvanceWeatherTransition(float dtSeconds);
  void SyncRegionalWeather(UWorld &world, float dtSeconds);
  void UpdateActiveColumnChunkWeather(UWorld &world);

  EnvironmentState State;
  EnvironmentConfig Config;
  UWeatherFrontField WeatherFrontField;
  double LastChunkWeatherUpdateSec{-1.0};
  bool FixedTimeApplied{false};

  mutable bool CachedBiomeSampleValid{false};
  mutable glm::ivec2 CachedBiomeColumn{0};
  mutable uint32_t CachedBiomeSampleAge{0};
  mutable BiomeEnvironmentSample CachedBiomeSample;
  mutable std::unordered_map<uint64_t, BiomeEnvironmentSample> BiomeSampleCache;
  mutable const void *BiomeCachePackSnapshot{nullptr};
};

} // namespace cutum
