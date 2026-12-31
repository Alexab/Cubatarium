#ifndef WORLD_ATMOSPHERE_TYPES_H
#define WORLD_ATMOSPHERE_TYPES_H

#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace cutum
{

enum class WorldWeatherType
{
  Clear = 0,
  Cloudy = 1,
  Rain = 2,
  Storm = 3,
  Snow = 4,
};

inline std::string WorldWeatherTypeToString(WorldWeatherType value)
{
  switch (value)
  {
  case WorldWeatherType::Cloudy:
    return "cloudy";
  case WorldWeatherType::Rain:
    return "rain";
  case WorldWeatherType::Storm:
    return "storm";
  case WorldWeatherType::Snow:
    return "snow";
  case WorldWeatherType::Clear:
  default:
    return "clear";
  }
}

enum class WorldCelestialBodyType
{
  Sun = 0,
  Moon = 1,
};

struct WorldCelestialBodyVisual
{
  std::string Id{"sun"};
  WorldCelestialBodyType Type{WorldCelestialBodyType::Sun};
  glm::vec3 Color{1.0f, 0.95f, 0.82f};
  float Intensity{1.0f};
  float AngularSizeDeg{0.53f};
  float OrbitInclinationDeg{23.0f};
  float OrbitPeriodDays{1.0f};
  float OrbitPhase{0.0f};
  float OrbitLongitudeDeg{0.0f};
  glm::vec3 DirectionWorld{0.0f, 1.0f, 0.0f};
};

struct WorldEnvironmentState
{
  float TimeOfDayNormalized{0.08f};
  float DayLengthMinutes{20.0f};
  uint64_t DayCount{0};
  bool TimeFrozen{false};
  WorldWeatherType Weather{WorldWeatherType::Clear};
  WorldWeatherType TargetWeather{WorldWeatherType::Clear};
  float WeatherTransitionSec{0.0f};
  float WeatherTransitionDurationSec{45.0f};
  float Cloudiness{0.0f};
  float PrecipitationIntensity{0.0f};
  float WindStrength{0.2f};
  glm::vec2 WindDirection{1.0f, 0.0f};
  float WeatherFogMultiplier{1.0f};
  float WeatherSkyAttenuation{1.0f};
  float DayNightFactor{1.0f};
  float MoonNightFactor{0.0f};
  float SurfaceWetness{0.0f};
  float StarVisibility{0.0f};
  float CloudCoverage{0.2f};
  float StarVisibilityOverride{-1.0f};
  float CloudCoverageOverride{-1.0f};
  // Rigid star sphere orbit (same frame laws as celestial bodies).
  float StarOrbitInclinationDeg{23.0f};
  float StarOrbitPeriodDays{0.997f};
  float StarOrbitPhase{0.25f};
  float StarOrbitLongitudeDeg{0.0f};
  glm::mat3 StarCelestialInv{1.0f}; // world -> star rest-frame
  std::vector<WorldCelestialBodyVisual> CelestialBodies;
};

struct WorldLightingSettings
{
  bool DebugEnabled{false};
  uint8_t DebugMode{0};
  float MinAmbient{0.12f};
  bool WeatherOverlayEnabled{true};
  bool WeatherParticlesEnabled{true};
  uint8_t WeatherDebugMode{0};
};

/// Snapshot of everything the (expensive) cloud-coverage field needs, so it
/// can be computed off the render thread with ComputeWeatherCoverageField.
struct WeatherCoverageFieldRequest
{
  bool uniform{false};
  uint8_t uniform_value{0};
  uint32_t seed{0};
  double simulation_time_sec{0.0};
};

void ComputeWeatherCoverageField(const WeatherCoverageFieldRequest &request,
                                 const glm::vec2 &center, float world_size,
                                 int resolution,
                                 std::vector<uint8_t> &out_pixels);

} // namespace cutum

#endif
